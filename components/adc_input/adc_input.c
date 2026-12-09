#include "adc_input.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_continuous.h"

#define ADC_FRAME_RESULTS 256 // 64 échantillons audio par trame (~1,45 ms à 44,1 kHz)
#define ADC_FRAME_BYTES   (ADC_FRAME_RESULTS * SOC_ADC_DIGI_RESULT_BYTES)
#define ADC_POOL_BYTES    (16 * 1024) // ~46 ms de marge si la tâche audio est retardée

static const char *TAG = "[ADC_INPUT]";

typedef struct {
    adc_input_config_t cfg;
    adc_oneshot_unit_handle_t oneshot; // seulement pour la mesure au boot, libéré ensuite
    adc_continuous_handle_t cont;
    adc_channel_t channel[ADC_IN_COUNT];

    uint8_t raw[ADC_FRAME_BYTES];
    adc_continuous_data_t parsed[ADC_FRAME_RESULTS];
    uint16_t fifo[ADC_INPUT_FIFO_LEN];
    uint32_t head, tail; // niveau = head - tail
    uint16_t last_audio;
    int control_raw[ADC_IN_COUNT]; // -1 tant qu'aucune valeur reçue
    uint32_t audio_received;
    uint32_t underruns, overruns;
} adc_input_t;

static adc_input_t s_in;

esp_err_t adc_input_init(const adc_input_config_t *cfg)
{
    s_in.cfg = *cfg;

    adc_unit_t unit_audio;
    adc_oneshot_io_to_channel(cfg->gpio[ADC_IN_AUDIO], &unit_audio, &s_in.channel[ADC_IN_AUDIO]);

    // Toutes les entrées doivent être sur la même unité ADC1 : une seule instance oneshot.
    adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = unit_audio,
    };
    esp_err_t err = adc_oneshot_new_unit(&unit_config, &s_in.oneshot);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t channel_config = {
        .bitwidth = ADC_BITWIDTH_12,
        .atten = ADC_ATTEN_DB_12,
    };
    for (int i = 0; i < ADC_IN_COUNT; i++) {
        adc_unit_t unit;
        adc_oneshot_io_to_channel(cfg->gpio[i], &unit, &s_in.channel[i]);
        if (unit != unit_audio) {
            ESP_LOGE(TAG, "GPIO%d n'est pas sur la meme unite ADC que l'audio", cfg->gpio[i]);
            return ESP_ERR_INVALID_ARG;
        }
        err = adc_oneshot_config_channel(s_in.oneshot, s_in.channel[i], &channel_config);
        if (err != ESP_OK) {
            return err;
        }
    }
    adc_input_reset();
    return ESP_OK;
}

float adc_input_measure_rest(adc_input_id_t id, int samples)
{
    int64_t sum = 0;
    for (int i = 0; i < samples; i++) {
        int raw = 0;
        adc_oneshot_read(s_in.oneshot, s_in.channel[id], &raw);
        sum += raw;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return (float)sum / (float)samples;
}

esp_err_t adc_input_start(void)
{
    // L'ADC1 ne peut pas être en oneshot et en continu à la fois : on libère le oneshot.
    esp_err_t err = adc_oneshot_del_unit(s_in.oneshot);
    if (err != ESP_OK) {
        return err;
    }
    s_in.oneshot = NULL;

    adc_continuous_handle_cfg_t cont_cfg = {
        .max_store_buf_size = ADC_POOL_BYTES,
        .conv_frame_size = ADC_FRAME_BYTES,
        .flags.flush_pool = 1, // si le pool déborde, on jette le vieux plutôt que de bloquer
    };
    err = adc_continuous_new_handle(&cont_cfg, &s_in.cont);
    if (err != ESP_OK) {
        return err;
    }

    adc_digi_pattern_config_t pattern[ADC_IN_COUNT];
    for (int i = 0; i < ADC_IN_COUNT; i++) {
        pattern[i].atten = ADC_ATTEN_DB_12;
        pattern[i].channel = s_in.channel[i];
        pattern[i].unit = ADC_UNIT_1;
        pattern[i].bit_width = ADC_BITWIDTH_12;
    }
    adc_continuous_config_t dig_cfg = {
        .pattern_num = ADC_IN_COUNT,
        .adc_pattern = pattern,
        .sample_freq_hz = s_in.cfg.sample_rate_hz * ADC_IN_COUNT,
        .conv_mode = ADC_CONV_SINGLE_UNIT_1,
    };
    err = adc_continuous_config(s_in.cont, &dig_cfg);
    if (err == ESP_OK) {
        err = adc_continuous_start(s_in.cont);
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "ADC continu demarre: %d voies x %u Hz", ADC_IN_COUNT, (unsigned)s_in.cfg.sample_rate_hz);
    }
    return err;
}

void adc_input_reset(void)
{
    s_in.head = s_in.tail = 0;
    s_in.last_audio = 2048;
    for (int i = 0; i < ADC_IN_COUNT; i++) {
        s_in.control_raw[i] = -1;
    }
    s_in.audio_received = 0;
    s_in.underruns = s_in.overruns = 0;
}

void adc_input_pump(uint32_t timeout_ms)
{
    uint32_t len = 0;
    if (adc_continuous_read(s_in.cont, s_in.raw, ADC_FRAME_BYTES, &len, timeout_ms) != ESP_OK || len == 0) {
        return;
    }
    uint32_t n = 0;
    if (adc_continuous_parse_data(s_in.cont, s_in.raw, len, s_in.parsed, &n) != ESP_OK) {
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const adc_continuous_data_t *d = &s_in.parsed[i];
        if (!d->valid) {
            continue;
        }
        if (d->channel == s_in.channel[ADC_IN_AUDIO]) {
            if (s_in.head - s_in.tail >= ADC_INPUT_FIFO_LEN) {
                s_in.tail++; // file pleine : on jette le plus vieux
                s_in.overruns++;
            }
            s_in.fifo[s_in.head & (ADC_INPUT_FIFO_LEN - 1)] = (uint16_t)d->raw_data;
            s_in.head++;
            s_in.audio_received++;
        } else {
            for (int c = ADC_IN_POT; c < ADC_IN_COUNT; c++) {
                if (d->channel == s_in.channel[c]) {
                    s_in.control_raw[c] = (int)d->raw_data;
                    break;
                }
            }
        }
    }
}

// Vide les trames en attente dans le pool du driver (adc_continuous_flush_pool refuse de le faire
// pendant que l'ADC tourne), puis repart d'une file vide.
void adc_input_drain(void)
{
    uint32_t len = 0;
    while (adc_continuous_read(s_in.cont, s_in.raw, ADC_FRAME_BYTES, &len, 0) == ESP_OK && len > 0) {
    }
    s_in.head = s_in.tail = 0;
}

uint32_t adc_input_level(void)
{
    return s_in.head - s_in.tail;
}

uint16_t adc_input_pop(void)
{
    uint32_t level = s_in.head - s_in.tail;
    if (level > ADC_INPUT_FIFO_HIGH) {
        // L'ADC va un peu plus vite que la sortie : on rattrape d'un coup plutôt que de laisser la
        // latence grimper.
        s_in.tail = s_in.head - ADC_INPUT_FIFO_REFILL;
        s_in.overruns++;
    } else if (level == 0) {
        s_in.underruns++; // l'ADC est en retard : on répète le dernier échantillon
        return s_in.last_audio;
    }
    s_in.last_audio = s_in.fifo[s_in.tail & (ADC_INPUT_FIFO_LEN - 1)];
    s_in.tail++;
    return s_in.last_audio;
}

int adc_input_control_raw(adc_input_id_t id)
{
    return s_in.control_raw[id];
}

uint32_t adc_input_audio_received(void)
{
    return s_in.audio_received;
}

void adc_input_take_counters(uint32_t *underruns, uint32_t *overruns)
{
    *underruns = s_in.underruns;
    *overruns = s_in.overruns;
    s_in.underruns = 0;
    s_in.overruns = 0;
}
