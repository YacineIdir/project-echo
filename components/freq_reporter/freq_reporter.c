#include "freq_reporter.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_client.h"
#include "nvs_flash.h"

#include "radio_puzzle.h"

#define WIFI_CONNECTED_BIT BIT0
#define HTTP_TIMEOUT_MS    1500
#define RETRY_DELAY_MS     2000

static const char *TAG = "[FREQ_REPORTER]";

static freq_reporter_config_t s_cfg;
static EventGroupHandle_t s_wifi_events;

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);
        ESP_LOGW(TAG, "Wi-Fi deconnecte, nouvelle tentative...");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Wi-Fi connecte, IP de la radio: " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

static esp_err_t wifi_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_RETURN_ON_FALSE(err == ESP_OK, err, TAG, "nvs_flash_init");

    s_wifi_events = xEventGroupCreate();
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "esp_netif_init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "esp_event_loop_create_default");
    ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_sta() != NULL, ESP_FAIL, TAG, "netif");

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_cfg), TAG, "esp_wifi_init");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL), TAG, "esp_event_handler_instance_register");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL), TAG, "esp_event_handler_instance_register");

    wifi_config_t wifi_cfg = {0};
    strlcpy((char *)wifi_cfg.sta.ssid, s_cfg.wifi_ssid, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, s_cfg.wifi_password, sizeof(wifi_cfg.sta.password));
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "esp_wifi_set_mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg), TAG, "esp_wifi_set_config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "esp_wifi_start");
    ESP_LOGI(TAG, "Connexion au Wi-Fi \"%s\"...", s_cfg.wifi_ssid);
    return ESP_OK;
}

static int format_json(char *buf, size_t len, const puzzle_snapshot_t *s)
{
    return snprintf(buf, len,
                    "{\"frequency_hz\":%.1f,\"target_frequency_hz\":%.1f,"
                    "\"frequency_min_hz\":%.0f,\"frequency_max_hz\":%.0f,"
                    "\"tone_db\":%.1f,\"target_tone_db\":%.1f,"
                    "\"speed\":%.3f,\"target_speed\":%.3f,"
                    "\"locked\":{\"frequency\":%s,\"tone\":%s,\"speed\":%s},"
                    "\"on_target\":{\"frequency\":%s,\"tone\":%s,\"speed\":%s},"
                    "\"solved\":%s,\"uptime_ms\":%llu}",
                    s->current.carrier_hz, s->target.carrier_hz,
                    PUZZLE_CARRIER_MIN_HZ, PUZZLE_CARRIER_MAX_HZ,
                    s->current.tonalite_db, s->target.tonalite_db,
                    s->current.playback_rate, s->target.playback_rate,
                    s->latched.cle ? "true" : "false", s->latched.tonalite ? "true" : "false",
                    s->latched.vitesse ? "true" : "false",
                    s->ok.cle ? "true" : "false", s->ok.tonalite ? "true" : "false",
                    s->ok.vitesse ? "true" : "false",
                    s->solved ? "true" : "false",
                    (unsigned long long)(esp_timer_get_time() / 1000));
}

static void reporter_task(void *arg)
{
    (void)arg;
    char body[512];
    esp_http_client_handle_t client = NULL;
    bool last_ok = false;

    while (1) {
        xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);

        puzzle_snapshot_t snap;
        puzzle_get_snapshot(&snap);
        if (!snap.valid) {
            vTaskDelay(pdMS_TO_TICKS(s_cfg.interval_ms));
            continue;
        }
        int len = format_json(body, sizeof(body), &snap);

        if (client == NULL) {
            esp_http_client_config_t http_cfg = {
                .url = s_cfg.server_url,
                .method = HTTP_METHOD_POST,
                .timeout_ms = HTTP_TIMEOUT_MS,
                .keep_alive_enable = true,
            };
            client = esp_http_client_init(&http_cfg);
            esp_http_client_set_header(client, "Content-Type", "application/json");
        }
        esp_http_client_set_post_field(client, body, len);
        esp_err_t err = esp_http_client_perform(client);
        int status = (err == ESP_OK) ? esp_http_client_get_status_code(client) : 0;

        if (err == ESP_OK && status >= 200 && status < 300) {
            if (!last_ok) {
                ESP_LOGI(TAG, "Service de frequence joint: %s", s_cfg.server_url);
            }
            last_ok = true;
            vTaskDelay(pdMS_TO_TICKS(s_cfg.interval_ms));
        } else {
            if (last_ok || err != ESP_OK) {
                ESP_LOGW(TAG, "Envoi a %s impossible (%s, HTTP %d)", s_cfg.server_url, esp_err_to_name(err), status);
            }
            last_ok = false;
            // On repart d'une connexion propre au prochain essai.
            esp_http_client_cleanup(client);
            client = NULL;
            vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
        }
    }
}

esp_err_t freq_reporter_start(const freq_reporter_config_t *cfg)
{
    if (cfg->wifi_ssid == NULL || cfg->wifi_ssid[0] == '\0' || cfg->server_url == NULL || cfg->server_url[0] == '\0') {
        ESP_LOGW(TAG, "Wi-Fi ou URL du serveur non configure (main/secrets.h) -> pas d'envoi de la frequence");
        return ESP_ERR_INVALID_ARG;
    }
    s_cfg = *cfg;
    if (s_cfg.interval_ms == 0) {
        s_cfg.interval_ms = 500;
    }
    esp_err_t err = wifi_start();
    if (err != ESP_OK) {
        return err;
    }
    if (xTaskCreatePinnedToCore(reporter_task, "freq_reporter", 4096, NULL, 1, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
