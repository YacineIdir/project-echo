#include "radio_player.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "dfplayer_mini.h"
#include "radio_commands.h"

#define TRACK_FOLDER       1
#define TRACK_NUMBER       1
#define POLL_MS            100
#define SILENCE_RESTART_MS 4000
#define HEARTBEAT_MS       3000

static const char *TAG = "[SPEAKER]";

// État du lecteur, lu par le réseau pour le tableau de bord (écrit seulement par ce module).
static volatile uint8_t s_volume;
static volatile bool s_paused;

uint8_t radio_player_volume(void)
{
    return s_volume;
}

bool radio_player_paused(void)
{
    return s_paused;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void df_event_cb(const dfplayer_mini_event_t *event, void *ctx)
{
    (void)ctx;
    switch (event->type) {
        case DFPLAYER_MINI_EVT_DEVICE_ONLINE:
            ESP_LOGI(TAG, "EVT device online, mask=0x%04X", event->param);
            break;
        case DFPLAYER_MINI_EVT_DEVICE_OFFLINE:
            ESP_LOGW(TAG, "EVT device offline, mask=0x%04X", event->param);
            break;
        case DFPLAYER_MINI_EVT_TF_TRACK_DONE:
            ESP_LOGI(TAG, "EVT TF track done, track=%d", event->param);
            break;
        case DFPLAYER_MINI_EVT_INIT_DONE:
            ESP_LOGI(TAG, "EVT init done, mask=0x%04X", event->param);
            break;
        case DFPLAYER_MINI_EVT_ERROR:
            ESP_LOGE(TAG, "EVT ERROR code=0x%04X", event->param);
            break;
        case DFPLAYER_MINI_EVT_ACK:
            ESP_LOGI(TAG, "EVT ACK");
            break;
        default:
            ESP_LOGI(TAG, "EVT type=0x%02X param=0x%04X", event->type, event->param);
            break;
    }
}

// Joue la piste et demande au DFPlayer de boucler lui-même dessus (CMD 0x19). Avant, on attendait
// l'événement "piste terminée" (0x3D) pour relancer, mais sur ce montage il n'arrive jamais (la
// liaison DFPlayer TX -> ESP32 est peu fiable) -> la lecture s'arrêtait à la fin de la piste (~32 s).
static void play_looping(dfplayer_mini_handle_t mp3)
{
    dfplayer_mini_play_folder_track(mp3, TRACK_FOLDER, TRACK_NUMBER);
    vTaskDelay(pdMS_TO_TICKS(200));
    dfplayer_mini_loop_current(mp3, true);
}

// Applique une commande du maître du jeu (volume, pause, reprise) et rend le résultat.
static void apply_player_command(dfplayer_mini_handle_t mp3, const radio_cmd_t *cmd)
{
    esp_err_t err = ESP_OK;
    radio_cmd_status_t status = RADIO_CMD_OK;
    switch (cmd->type) {
        case RADIO_CMD_SET_VOLUME:
            if (cmd->value < 0 || cmd->value > RADIO_VOLUME_MAX) {
                status = RADIO_CMD_ERR_BAD_VALUE;
                break;
            }
            err = dfplayer_mini_set_volume(mp3, (uint8_t)cmd->value);
            if (err == ESP_OK) {
                s_volume = (uint8_t)cmd->value;
            }
            break;
        case RADIO_CMD_PAUSE:
            err = dfplayer_mini_pause(mp3);
            if (err == ESP_OK) {
                s_paused = true;
            }
            break;
        case RADIO_CMD_RESUME:
            err = dfplayer_mini_play(mp3); // reprend là où la pause s'était arrêtée
            if (err == ESP_OK) {
                s_paused = false;
            }
            break;
        default:
            status = RADIO_CMD_ERR_UNKNOWN; // pas une commande du lecteur
            break;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Commande %s refusee par le DFPlayer: %s", radio_cmd_name(cmd->type), esp_err_to_name(err));
        status = RADIO_CMD_ERR_PLAYER;
    } else if (status == RADIO_CMD_OK) {
        ESP_LOGI(TAG, "Commande %s appliquee (volume=%u, pause=%d)", radio_cmd_name(cmd->type), s_volume, s_paused);
    }
    radio_commands_done(cmd, status);
}

void radio_player_run(const radio_player_config_t *cfg)
{
    s_volume = cfg->volume;
    dfplayer_mini_config_t df_cfg = DFPLAYER_MINI_CONFIG_DEFAULT();
    df_cfg.tx_gpio = cfg->tx_gpio;
    df_cfg.rx_gpio = cfg->rx_gpio;
    df_cfg.busy_gpio = cfg->busy_gpio;
    df_cfg.cmd_gap_ms = 150;
    df_cfg.event_cb = df_event_cb;

    dfplayer_mini_handle_t mp3;
    ESP_ERROR_CHECK(dfplayer_mini_create(&df_cfg, &mp3));
    ESP_LOGI(TAG, "ESP GPIO%d -> DFPlayer RX, DFPlayer TX -> ESP GPIO%d", cfg->tx_gpio, cfg->rx_gpio);

    ESP_LOGI(TAG, "begin(): wait for real 0x3F init event (up to 3000ms)...");
    esp_err_t err = dfplayer_mini_begin(mp3, cfg->volume, 3000);
    ESP_LOGI(TAG, "begin() returned: %s", esp_err_to_name(err));

    uint16_t file_count = 0;
    err = dfplayer_mini_query_tf_file_count(mp3, &file_count, 2000);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "SD detectee: %d fichier(s)", file_count);
    } else {
        ESP_LOGE(TAG, "query_tf_file_count a echoue: %s (pas de reponse du module — verifier GND commun / cablage UART)",
                 esp_err_to_name(err));
    }

    uint16_t status = 0;
    err = dfplayer_mini_query_status(mp3, &status, 1000);
    ESP_LOGI(TAG, "query_status: %s, status=0x%04X", esp_err_to_name(err), status);

    ESP_LOGI(TAG, "play folder %02d track %03d", TRACK_FOLDER, TRACK_NUMBER);
    ESP_ERROR_CHECK(dfplayer_mini_play_folder_track(mp3, TRACK_FOLDER, TRACK_NUMBER));
    vTaskDelay(pdMS_TO_TICKS(200));
    dfplayer_mini_loop_current(mp3, true);

    // Filet de sécurité : si l'entrée audio reste silencieuse plus de SILENCE_RESTART_MS, on relance.
    // La broche BUSY n'est pas utilisable ici : elle indique "arrêté" même pendant la lecture.
    int restart_count = 0;
    int heartbeat_ms = 0;
    uint32_t last_restart_ms = now_ms(); // laisse le temps au module de démarrer
    while (1) {
        dfplayer_mini_event_t ev;
        if (dfplayer_mini_wait_event(mp3, &ev, POLL_MS) == ESP_OK && ev.type == DFPLAYER_MINI_EVT_TF_TRACK_DONE) {
            dfplayer_mini_play_folder_track(mp3, TRACK_FOLDER, TRACK_NUMBER);
            dfplayer_mini_loop_current(mp3, true);
        }

        // Commande du maître du jeu (déposée par le réseau) ?
        radio_cmd_t cmd;
        if (radio_commands_take_player(&cmd, 0)) {
            bool was_paused = s_paused;
            apply_player_command(mp3, &cmd);
            if (was_paused && !s_paused) {
                last_restart_ms = now_ms(); // laisse au son le temps de revenir avant de surveiller
            }
        }

        uint32_t last_sound_ms = cfg->last_loud_ms();
        if ((int32_t)(last_restart_ms - last_sound_ms) > 0) {
            last_sound_ms = last_restart_ms;
        }
        uint32_t silent_ms = now_ms() - last_sound_ms;
        // En pause, le silence est voulu : surtout ne pas relancer la piste.
        if (!s_paused && silent_ms >= SILENCE_RESTART_MS) {
            restart_count++;
            ESP_LOGW(TAG, "Aucun son du DFPlayer depuis %u ms -> relance de la piste (relance #%d)",
                     (unsigned)silent_ms, restart_count);
            play_looping(mp3);
            last_restart_ms = now_ms();
        }

        heartbeat_ms += POLL_MS;
        if (heartbeat_ms >= HEARTBEAT_MS) {
            heartbeat_ms = 0;
            ESP_LOGI(TAG, "listening for audio... silence=%ums relances=%d volume=%u%s", (unsigned)silent_ms,
                     restart_count, s_volume, s_paused ? " (pause)" : "");
        }
    }
}
