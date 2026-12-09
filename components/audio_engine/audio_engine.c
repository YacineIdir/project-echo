#include "audio_engine.h"

#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "esp_heap_caps.h"
#include "driver/dac_oneshot.h"

#include "adc_input.h"
#include "biquad.h"
#include "carrier.h"
#include "radio_commands.h"

#define FS_HZ AUDIO_FS_HZ

// --- Filtre passe-bande de l'inversion (comme l'encodeur : butter(8,[300,3000],bandpass),
// approximé ici par un passe-haut 300 Hz 4e ordre + passe-bas 3000 Hz 4e ordre en cascade) ---
#define BANDPASS_HP_FC_HZ 300.0f
#define BANDPASS_LP_FC_HZ 3000.0f
#define BIQUAD_Q1         0.5412f
#define BIQUAD_Q2         1.3066f

// --- Tonalité : shelf RBJ, mêmes fréquences que l'encodeur ---
#define SHELF_BAS_FC_HZ  600.0f
#define SHELF_HAUT_FC_HZ 1500.0f

// --- Vitesse : relecture à débit variable dans un tampon circulaire. ---
// Backlog max avant que le tampon ne boucle : 65536 échantillons = ~1,5 s à 44,1 kHz (128 Ko).
// Découpé en 4 blocs de 32 Ko, car un seul bloc de 128 Ko ne tient pas dans le plus grand morceau
// libre de la RAM de l'ESP32. Longueur en puissance de 2 -> bouclage par masque.
#define SPEED_CHUNK_SHIFT 14
#define SPEED_CHUNK_LEN   (1 << SPEED_CHUNK_SHIFT)
#define SPEED_NUM_CHUNKS  4
#define SPEED_BUF_LEN     (SPEED_CHUNK_LEN * SPEED_NUM_CHUNKS)
#define SPEED_AT(chunks, i) ((chunks)[(i) >> SPEED_CHUNK_SHIFT][(i) & (SPEED_CHUNK_LEN - 1)])

// --- Lissages / gains ---
#define CENTER_TRACK_ALPHA (8.0f / (float)FS_HZ) // constante de temps ~125 ms, quel que soit FS_HZ
#define OUTPUT_GAIN        1.0f // Trop haut (ex: 3.0) sature le DAC en permanence -> bruit d'écrêtage
// Une fois l'énigme résolue, le volume monte de 30 %. Transition progressive (~50 ms) pour ne pas
// faire de "pop" au moment du déverrouillage.
#define SOLVED_VOLUME_BOOST 1.3f
#define GAIN_RAMP_ALPHA     (1.0f / (0.05f * (float)FS_HZ))

// Bruit de fond mesuré à l'arrêt ~0,008, la voix ~0,2-0,3.
#define AUDIO_LOUD_THRESHOLD 0.04f

#define CTRL_EVERY_N_SAMPLES    (FS_HZ / 100) // ~10 ms
#define PUBLISH_EVERY_N_SAMPLES (FS_HZ / 5)   // ~200 ms
#define REPORT_PERIOD_US        500000

static const char *TAG = "[AUDIO]";

typedef struct {
    dac_oneshot_handle_t dac;
    puzzle_t *puzzle;
    int16_t *speed_buf[SPEED_NUM_CHUNKS];
} audio_engine_t;

static audio_engine_t s_eng;
static volatile uint32_t s_last_loud_ms;

// --- Stats affichées par une tâche séparée (cœur 0) : l'affichage série prend plusieurs ms et
// bloquerait la boucle audio s'il était fait dedans. ---
typedef struct {
    puzzle_values_t values;
    puzzle_flags_t ok, latched;
    float input_peak, output_peak;
    uint32_t clip_count, delay_count, underruns, overruns, max_late_us;
    int fs_out, fs_adc;
    bool ready;
} audio_stats_t;

static audio_stats_t s_stats;
static portMUX_TYPE s_stats_mux = portMUX_INITIALIZER_UNLOCKED;

uint32_t audio_engine_last_loud_ms(void)
{
    return s_last_loud_ms;
}

static const char *etat(bool latched, bool ok)
{
    // Une fois verrouillé, l'état reste "LOCK" pour toujours (pas de retour en arrière visuel).
    return latched ? "LOCK" : (ok ? "OK" : "--");
}

static void log_task(void *arg)
{
    (void)arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(500));
        audio_stats_t st;
        taskENTER_CRITICAL(&s_stats_mux);
        st = s_stats;
        s_stats.ready = false;
        taskEXIT_CRITICAL(&s_stats_mux);
        if (!st.ready) {
            continue;
        }
        ESP_LOGI(TAG,
                 "porteuse=%.1fHz(%s)  tonalite=%.1fdB(%s)  vitesse=%.3fx(%s)  "
                 "crete_in=%.3f  crete_out=%.3f  ecretages=%u  retards=%u  "
                 "retard_max=%uus  fs_reel=%dHz  fs_adc=%dHz  manques=%u  surplus=%u",
                 st.values.carrier_hz, etat(st.latched.cle, st.ok.cle),
                 st.values.tonalite_db, etat(st.latched.tonalite, st.ok.tonalite),
                 st.values.playback_rate, etat(st.latched.vitesse, st.ok.vitesse),
                 st.input_peak, st.output_peak, (unsigned)st.clip_count, (unsigned)st.delay_count,
                 (unsigned)st.max_late_us, st.fs_out, st.fs_adc, (unsigned)st.underruns, (unsigned)st.overruns);
    }
}

// Applique une commande du maître du jeu à l'énigme. Appelé dans la boucle audio, au point de
// contrôle (~10 ms) : ce ne sont que quelques affectations, sans log ni attente. L'instantané est
// republié tout de suite pour que le réseau (cœur 0) envoie l'état à jour avec l'ack.
static void apply_puzzle_command(puzzle_t *puzzle, const radio_cmd_t *cmd)
{
    radio_cmd_status_t status = RADIO_CMD_OK;
    switch (cmd->type) {
        case RADIO_CMD_NEW_GAME:
            puzzle_new_game(puzzle);
            break;
        case RADIO_CMD_HINT:
            status = puzzle_hint(puzzle) ? RADIO_CMD_OK : RADIO_CMD_ERR_ALREADY_SOLVED;
            break;
        case RADIO_CMD_FORCE_SOLVE:
            status = puzzle_force_solve(puzzle) ? RADIO_CMD_OK : RADIO_CMD_ERR_ALREADY_SOLVED;
            break;
        default:
            status = RADIO_CMD_ERR_UNKNOWN; // pas une commande de l'énigme
            break;
    }
    puzzle_publish(puzzle);
    radio_commands_done(cmd, status); // non bloquant
}

// Attend que les 3 contrôles aient une valeur, puis mesure le centre (niveau de repos) de l'entrée
// audio, et pré-remplit la file pour démarrer avec une marge.
static float audio_prepare_input(puzzle_t *puzzle)
{
    adc_input_reset();
    adc_input_drain();
    while (adc_input_control_raw(ADC_IN_POT) < 0 || adc_input_control_raw(ADC_IN_JOY_X) < 0 ||
           adc_input_control_raw(ADC_IN_JOY_Y) < 0) {
        adc_input_pump(100);
    }
    puzzle_start(puzzle, adc_input_control_raw(ADC_IN_POT), adc_input_control_raw(ADC_IN_JOY_X),
                 adc_input_control_raw(ADC_IN_JOY_Y));

    ESP_LOGI(TAG, "Mesure du centre de l'entree audio (2000 echantillons)...");
    int64_t sum = 0;
    int count = 0;
    while (count < 2000) {
        if (adc_input_level() == 0) {
            adc_input_pump(100);
            continue;
        }
        sum += adc_input_pop();
        count++;
    }
    float center = (float)sum / (float)count;
    ESP_LOGI(TAG, "Centre audio mesure: %.1f", center);

    adc_input_drain();
    adc_input_reset();
    while (adc_input_level() < ADC_INPUT_FIFO_REFILL * 2) {
        adc_input_pump(100);
    }
    return center;
}

static void audio_task(void *arg)
{
    (void)arg;
    puzzle_t *puzzle = s_eng.puzzle;
    int16_t **speed_buf = s_eng.speed_buf;

    esp_task_wdt_add(NULL);

    // --- Passe-bande de l'inversion (après le mélange, clé = potentiomètre) ---
    biquad_t bp_hp_1, bp_hp_2, bp_lp_1, bp_lp_2;
    biquad_init_highpass(&bp_hp_1, BANDPASS_HP_FC_HZ, BIQUAD_Q1, FS_HZ);
    biquad_init_highpass(&bp_hp_2, BANDPASS_HP_FC_HZ, BIQUAD_Q2, FS_HZ);
    biquad_init_lowpass(&bp_lp_1, BANDPASS_LP_FC_HZ, BIQUAD_Q1, FS_HZ);
    biquad_init_lowpass(&bp_lp_2, BANDPASS_LP_FC_HZ, BIQUAD_Q2, FS_HZ);

    // --- Même filtre, instance séparée pour le son normal : évite que l'état du filtre de
    // brouillage ne "fuite" dans le son normal (clic) au moment où la porte bascule. Sans AUCUN
    // filtrage ici, le bruit électrique brut de l'ADC ressort strident. ---
    biquad_t clean_hp_1, clean_hp_2, clean_lp_1, clean_lp_2;
    biquad_init_highpass(&clean_hp_1, BANDPASS_HP_FC_HZ, BIQUAD_Q1, FS_HZ);
    biquad_init_highpass(&clean_hp_2, BANDPASS_HP_FC_HZ, BIQUAD_Q2, FS_HZ);
    biquad_init_lowpass(&clean_lp_1, BANDPASS_LP_FC_HZ, BIQUAD_Q1, FS_HZ);
    biquad_init_lowpass(&clean_lp_2, BANDPASS_LP_FC_HZ, BIQUAD_Q2, FS_HZ);

    // --- Shelf de la tonalité (clé = joystick X) ---
    biquad_t shelf_bas, shelf_haut;
    biquad_set_shelf(&shelf_bas, true, SHELF_BAS_FC_HZ, 0.0f, FS_HZ);
    biquad_set_shelf(&shelf_haut, false, SHELF_HAUT_FC_HZ, 0.0f, FS_HZ);

    uint32_t write_index = 0;
    float read_pos = 0.0f;
    carrier_t carrier = {0};

    float center = audio_prepare_input(puzzle);
    uint32_t report_audio_received = adc_input_audio_received();

    float input_peak = 0.0f, output_peak = 0.0f;
    uint32_t delay_count = 0, clip_count = 0, max_late_us = 0;
    float output_gain = OUTPUT_GAIN;

    int64_t schedule_start_us = esp_timer_get_time();
    int64_t schedule_index = 0; // nb d'échantillons depuis schedule_start_us
    int64_t next_sample_us = schedule_start_us;
    int64_t last_report_us = next_sample_us;
    int sample_counter = 0;
    int report_sample_counter = 0;

    while (1) {
        // --- Cadence : on calcule l'échéance de chaque échantillon à partir du compteur, pour que
        // le taux réel soit exactement FS_HZ même si la période n'est pas un nombre entier de µs. ---
        int64_t now_us = esp_timer_get_time();
        if (now_us < next_sample_us) {
            while (esp_timer_get_time() < next_sample_us) {
                // attente active
            }
        } else if (now_us > next_sample_us) {
            delay_count++;
            uint32_t late_us = (uint32_t)(now_us - next_sample_us);
            if (late_us > max_late_us) {
                max_late_us = late_us;
            }
            // Petit retard : on enchaîne sans attendre pour le rattraper. Gros retard (> 20 ms) :
            // on resynchronise.
            if (now_us - next_sample_us > 20000) {
                schedule_start_us = now_us;
                schedule_index = 0;
            }
        }
        schedule_index++;
        next_sample_us = schedule_start_us + (schedule_index * 1000000LL) / FS_HZ;

        if (adc_input_level() < ADC_INPUT_FIFO_REFILL) {
            adc_input_pump(0);
        }

        // --- Contrôles (~10 ms) ---
        if (sample_counter % CTRL_EVERY_N_SAMPLES == 0) {
            // Commande du maître du jeu en attente ? Lecture de la file SANS attendre (0 tick) :
            // s'il n'y a rien, on repart aussitôt. Au plus une commande par point de contrôle.
            radio_cmd_t cmd;
            if (radio_commands_take_puzzle(&cmd)) {
                apply_puzzle_command(puzzle, &cmd);
            }
            puzzle_update(puzzle, adc_input_control_raw(ADC_IN_POT), adc_input_control_raw(ADC_IN_JOY_X),
                          adc_input_control_raw(ADC_IN_JOY_Y));
            biquad_set_shelf(&shelf_bas, true, SHELF_BAS_FC_HZ, -puzzle->current.tonalite_db, FS_HZ);
            biquad_set_shelf(&shelf_haut, false, SHELF_HAUT_FC_HZ, puzzle->current.tonalite_db, FS_HZ);
        }

        // --- Publication pour les LED et le réseau (~200 ms). On publie seulement l'état : les LED
        // sont pilotées sur le cœur 0 (led_start_blinking écrit dans le log série, ~5 ms bloquantes :
        // appelé ici, chaque changement de cadence faisait un trou dans le son). ---
        if (sample_counter % PUBLISH_EVERY_N_SAMPLES == 0) {
            puzzle_publish(puzzle);
        }

        // 1. Lecture brute + centrage
        int raw = adc_input_pop();
        center += CENTER_TRACK_ALPHA * ((float)raw - center);
        float x = ((float)raw - center) / 2048.0f;
        if (fabsf(x) > input_peak) {
            input_peak = fabsf(x);
        }
        if (fabsf(x) > AUDIO_LOUD_THRESHOLD) {
            s_last_loud_ms = (uint32_t)(now_us / 1000);
        }

        // Porte : les 3 verrouillés -> son normal. Sinon -> brouillé.
        bool all_ok = puzzle_solved(puzzle);
        float target_gain = all_ok ? OUTPUT_GAIN * SOLVED_VOLUME_BOOST : OUTPUT_GAIN;
        output_gain += GAIN_RAMP_ALPHA * (target_gain - output_gain);

        float y;
        if (all_ok) {
            y = biquad_process(&clean_hp_1, x);
            y = biquad_process(&clean_hp_2, y);
            y = biquad_process(&clean_lp_1, y);
            y = biquad_process(&clean_lp_2, y);
        } else {
            // 2. Vitesse : on écrit l'échantillon courant, on relit à un débit fractionnaire
            SPEED_AT(speed_buf, write_index) = (int16_t)(x * 32767.0f);
            write_index = (write_index + 1) & (SPEED_BUF_LEN - 1);

            uint32_t idx0 = (uint32_t)read_pos & (SPEED_BUF_LEN - 1);
            uint32_t idx1 = (idx0 + 1) & (SPEED_BUF_LEN - 1);
            float frac = read_pos - (float)(uint32_t)read_pos;
            float x_speed = ((float)SPEED_AT(speed_buf, idx0) / 32767.0f) * (1.0f - frac)
                          + ((float)SPEED_AT(speed_buf, idx1) / 32767.0f) * frac;
            read_pos += puzzle->current.playback_rate;
            if (read_pos >= (float)SPEED_BUF_LEN) {
                read_pos -= (float)SPEED_BUF_LEN;
            }
            if (read_pos < 0.0f) {
                read_pos += (float)SPEED_BUF_LEN;
            }

            // 3. Inversion : mélange par la porteuse, puis passe-bande [300-3000 Hz]
            float mixed = 2.0f * carrier_next(&carrier, puzzle->current.carrier_hz, (float)FS_HZ) * x_speed;
            y = biquad_process(&bp_hp_1, mixed);
            y = biquad_process(&bp_hp_2, y);
            y = biquad_process(&bp_lp_1, y);
            y = biquad_process(&bp_lp_2, y);

            // 4. Tonalité : shelf bas puis shelf haut
            y = biquad_process(&shelf_bas, y);
            y = biquad_process(&shelf_haut, y);
        }

        float v = 128.0f + output_gain * y * 127.0f;
        if (fabsf(y) > output_peak) {
            output_peak = fabsf(y);
        }
        if (v < 0.0f) { v = 0.0f; clip_count++; }
        if (v > 255.0f) { v = 255.0f; clip_count++; }
        dac_oneshot_output_voltage(s_eng.dac, (uint8_t)v);

        sample_counter++;

        // --- Stats (0,5 s) ---
        if (now_us - last_report_us >= REPORT_PERIOD_US) {
            int64_t dt_us = now_us - last_report_us;
            uint32_t underruns, overruns;
            adc_input_take_counters(&underruns, &overruns);
            uint32_t received = adc_input_audio_received();

            taskENTER_CRITICAL(&s_stats_mux);
            s_stats.values = puzzle->current;
            s_stats.ok = puzzle->ok;
            s_stats.latched = puzzle->latched;
            s_stats.input_peak = input_peak;
            s_stats.output_peak = output_peak;
            s_stats.clip_count = clip_count;
            s_stats.delay_count = delay_count;
            s_stats.max_late_us = max_late_us;
            s_stats.underruns = underruns;
            s_stats.overruns = overruns;
            s_stats.fs_out = (int)((int64_t)(sample_counter - report_sample_counter) * 1000000LL / dt_us);
            s_stats.fs_adc = (int)((int64_t)(received - report_audio_received) * 1000000LL / dt_us);
            s_stats.ready = true;
            taskEXIT_CRITICAL(&s_stats_mux);

            report_sample_counter = sample_counter;
            report_audio_received = received;
            max_late_us = 0;
            delay_count = 0; // compté par période de rapport (0,5 s), plus facile à lire
            input_peak = 0.0f;
            output_peak = 0.0f;
            clip_count = 0;
            last_report_us = now_us;
            esp_task_wdt_reset();
        }
    }
}

esp_err_t audio_engine_start(const audio_engine_config_t *cfg)
{
    s_eng.puzzle = cfg->puzzle;

    dac_oneshot_config_t dac_config = {
        .chan_id = cfg->dac_channel,
    };
    esp_err_t err = dac_oneshot_new_channel(&dac_config, &s_eng.dac);
    if (err != ESP_OK) {
        return err;
    }

    carrier_table_init();

    for (int c = 0; c < SPEED_NUM_CHUNKS; c++) {
        s_eng.speed_buf[c] = heap_caps_calloc(SPEED_CHUNK_LEN, sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (s_eng.speed_buf[c] == NULL) {
            ESP_LOGE(TAG, "Pas assez de RAM pour le tampon de vitesse (bloc %d/%d, libre=%u, plus grand bloc=%u)",
                     c + 1, SPEED_NUM_CHUNKS, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
            return ESP_ERR_NO_MEM;
        }
    }
    ESP_LOGI(TAG, "Tampon de vitesse: %d echantillons (%.2f s), RAM libre restante=%u",
             SPEED_BUF_LEN, (float)SPEED_BUF_LEN / FS_HZ, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));

    s_last_loud_ms = (uint32_t)(esp_timer_get_time() / 1000);
    xTaskCreatePinnedToCore(audio_task, "audio_decode_task", 4096, NULL, 10, NULL, 1);
    xTaskCreatePinnedToCore(log_task, "audio_log_task", 3072, NULL, 2, NULL, 0);
    return ESP_OK;
}
