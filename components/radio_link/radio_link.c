#include "radio_link.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "cJSON.h"

#include "radio_commands.h"
#include "radio_player.h"
#include "radio_puzzle.h"
#include "link_wifi.h"

#define WS_OPCODE_TEXT     0x1
#define SEND_TIMEOUT_MS    200 // court : un serveur lent ne doit pas retarder l'envoi des acks
#define MAX_MESSAGE_LEN    256 // une commande fait ~60 octets ; au-delà, c'est suspect
#define LINK_TASK_PRIO     3
#define LINK_TASK_STACK    4096
#define WS_TASK_PRIO       4
#define WS_TASK_STACK      4096

static const char *TAG = "[LINK]";

static radio_link_config_t s_cfg;
static esp_websocket_client_handle_t s_client;
static char s_auth_header[160];
static char s_json[640]; // utilisé seulement par link_task

// --- Envoi (depuis link_task uniquement) ---

static bool ws_connected(void)
{
    return s_client != NULL && esp_websocket_client_is_connected(s_client);
}

static void ws_send(int len)
{
    if (len <= 0 || len >= (int)sizeof(s_json) || !ws_connected()) {
        return; // hors ligne : le message est simplement perdu, la radio continue
    }
    esp_websocket_client_send_text(s_client, s_json, len, pdMS_TO_TICKS(SEND_TIMEOUT_MS));
}

static const char *json_bool(bool b)
{
    return b ? "true" : "false";
}

static void send_state(void)
{
    puzzle_snapshot_t s;
    puzzle_get_snapshot(&s);
    if (!s.valid) {
        return;
    }
    int len = snprintf(s_json, sizeof(s_json),
                       "{\"type\":\"state\","
                       "\"frequency_hz\":%.1f,\"target_frequency_hz\":%.1f,"
                       "\"frequency_min_hz\":%.0f,\"frequency_max_hz\":%.0f,"
                       "\"tone_db\":%.1f,\"target_tone_db\":%.1f,"
                       "\"speed\":%.3f,\"target_speed\":%.3f,"
                       "\"locked\":{\"frequency\":%s,\"tone\":%s,\"speed\":%s},"
                       "\"on_target\":{\"frequency\":%s,\"tone\":%s,\"speed\":%s},"
                       "\"solved\":%s,\"volume\":%u,\"paused\":%s,\"uptime_ms\":%llu}",
                       s.current.carrier_hz, s.target.carrier_hz,
                       PUZZLE_CARRIER_MIN_HZ, PUZZLE_CARRIER_MAX_HZ,
                       s.current.tonalite_db, s.target.tonalite_db,
                       s.current.playback_rate, s.target.playback_rate,
                       json_bool(s.latched.cle), json_bool(s.latched.tonalite), json_bool(s.latched.vitesse),
                       json_bool(s.ok.cle), json_bool(s.ok.tonalite), json_bool(s.ok.vitesse),
                       json_bool(s.solved), (unsigned)radio_player_volume(), json_bool(radio_player_paused()),
                       (unsigned long long)(esp_timer_get_time() / 1000));
    ws_send(len);
}

static void send_ack(const radio_cmd_result_t *r)
{
    int len;
    if (r->status == RADIO_CMD_OK) {
        len = snprintf(s_json, sizeof(s_json), "{\"type\":\"ack\",\"id\":%lu,\"ok\":true}", (unsigned long)r->id);
    } else {
        len = snprintf(s_json, sizeof(s_json), "{\"type\":\"ack\",\"id\":%lu,\"ok\":false,\"error\":\"%s\"}",
                       (unsigned long)r->id, radio_cmd_status_name(r->status));
    }
    ws_send(len);
    ESP_LOGI(TAG, "Ack #%lu %s -> %s", (unsigned long)r->id, radio_cmd_name(r->type), radio_cmd_status_name(r->status));
}

// --- Réception (tâche du client WebSocket) ---

// Lit {"type":"command","id":12,"name":"set_volume","value":20} et dépose la commande. On ne fait
// qu'analyser et déposer dans une file : rien de lent ici. Une commande refusée d'emblée passe
// quand même par la file des résultats, pour que son ack parte comme les autres.
static void on_server_message(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, (size_t)len);
    if (root == NULL) {
        ESP_LOGW(TAG, "Message illisible ignore");
        return;
    }
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(root, "type");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(root, "id");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(root, "name");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, "value");

    // Sans id valide, impossible de répondre : on ignore.
    if (!cJSON_IsString(type) || strcmp(type->valuestring, "command") != 0 || !cJSON_IsNumber(id)
        || id->valuedouble < 1 || id->valuedouble > (double)INT32_MAX || floor(id->valuedouble) != id->valuedouble) {
        ESP_LOGW(TAG, "Message inconnu ignore");
        cJSON_Delete(root);
        return;
    }

    radio_cmd_t cmd = { .id = (uint32_t)id->valuedouble, .type = RADIO_CMD_COUNT, .value = 0 };
    radio_cmd_status_t status = RADIO_CMD_OK;
    if (!cJSON_IsString(name) || !radio_cmd_from_name(name->valuestring, &cmd.type)) {
        status = RADIO_CMD_ERR_UNKNOWN;
    } else if (cmd.type == RADIO_CMD_SET_VOLUME) {
        if (!cJSON_IsNumber(value) || value->valuedouble < 0 || value->valuedouble > RADIO_VOLUME_MAX
            || floor(value->valuedouble) != value->valuedouble) {
            status = RADIO_CMD_ERR_BAD_VALUE;
        } else {
            cmd.value = (int)value->valuedouble;
        }
    }
    cJSON_Delete(root);

    if (status == RADIO_CMD_OK) {
        ESP_LOGI(TAG, "Commande #%lu %s recue", (unsigned long)cmd.id, radio_cmd_name(cmd.type));
        status = radio_commands_post(&cmd);
    }
    if (status != RADIO_CMD_OK) {
        radio_commands_done(&cmd, status);
    }
}

static void on_ws_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    const esp_websocket_event_data_t *d = (const esp_websocket_event_data_t *)data;
    switch (id) {
        case WEBSOCKET_EVENT_CONNECTED:
            ESP_LOGI(TAG, "Connecte au serveur %s", s_cfg.server_uri);
            break;
        case WEBSOCKET_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "Deconnecte du serveur (reconnexion automatique)");
            break;
        case WEBSOCKET_EVENT_DATA:
            // Seulement les messages texte complets, en une seule trame (les commandes sont courtes).
            if (d->op_code == WS_OPCODE_TEXT && d->payload_offset == 0 && d->data_len > 0
                && d->data_len == d->payload_len && d->data_len <= MAX_MESSAGE_LEN) {
                on_server_message(d->data_ptr, d->data_len);
            }
            break;
        default:
            break;
    }
}

static esp_err_t ws_start(void)
{
    snprintf(s_auth_header, sizeof(s_auth_header), "Authorization: Bearer %s\r\n", s_cfg.device_token);
    const esp_websocket_client_config_t ws_cfg = {
        .uri = s_cfg.server_uri,
        .headers = s_auth_header,
        .reconnect_timeout_ms = 3000,
        .network_timeout_ms = 5000,
        .buffer_size = 1024,
        .task_stack = WS_TASK_STACK,
        .task_prio = WS_TASK_PRIO,
        .task_core_id_set = true, // le cœur 1 est réservé à la boucle audio
        .task_core_id = 0,
        .ping_interval_sec = 5,
        .pingpong_timeout_sec = 10, // serveur muet -> on coupe et on se reconnecte
    };
    s_client = esp_websocket_client_init(&ws_cfg);
    if (s_client == NULL) {
        return ESP_FAIL;
    }
    esp_websocket_register_events(s_client, WEBSOCKET_EVENT_ANY, on_ws_event, NULL);
    return esp_websocket_client_start(s_client);
}

// --- Tâche principale du lien (cœur 0) ---

static void link_task(void *arg)
{
    (void)arg;
    if (link_wifi_start(s_cfg.wifi_ssid, s_cfg.wifi_password) != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi indisponible : la radio continue hors ligne");
        vTaskDelete(NULL);
        return;
    }
    link_wifi_wait_connected();
    if (ws_start() != ESP_OK) {
        ESP_LOGE(TAG, "Client WebSocket indisponible : la radio continue hors ligne");
        vTaskDelete(NULL);
        return;
    }

    const TickType_t period = pdMS_TO_TICKS(s_cfg.interval_ms);
    TickType_t next_state = xTaskGetTickCount();
    while (1) {
        // On attend un résultat de commande, au plus jusqu'au prochain envoi de l'état.
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = ((int32_t)(next_state - now) > 0) ? (next_state - now) : 0;

        radio_cmd_result_t r;
        if (radio_commands_take_result(&r, wait)) {
            send_ack(&r);
            if (r.status == RADIO_CMD_OK) {
                if (r.type == RADIO_CMD_NEW_GAME) {
                    puzzle_snapshot_t s;
                    puzzle_get_snapshot(&s);
                    puzzle_log_answers(&s.target);
                }
                send_state(); // le tableau de bord voit l'effet tout de suite
            }
            continue;
        }

        send_state();
        next_state += period;
        if ((int32_t)(xTaskGetTickCount() - next_state) > 0) {
            next_state = xTaskGetTickCount() + period; // on a pris du retard : on repart d'ici
        }
    }
}

esp_err_t radio_link_start(const radio_link_config_t *cfg)
{
    if (cfg->wifi_ssid == NULL || cfg->wifi_ssid[0] == '\0' || cfg->server_uri == NULL || cfg->server_uri[0] == '\0'
        || cfg->device_token == NULL || cfg->device_token[0] == '\0') {
        ESP_LOGW(TAG, "Wi-Fi, adresse du serveur ou jeton non configure (main/secrets.h) -> radio hors ligne");
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(cfg->device_token) > sizeof(s_auth_header) - 32) {
        ESP_LOGE(TAG, "Jeton trop long");
        return ESP_ERR_INVALID_ARG;
    }
    s_cfg = *cfg;
    if (s_cfg.interval_ms == 0) {
        s_cfg.interval_ms = 500;
    }
    // Cœur 0, priorité basse : le cœur 1 est réservé à la boucle audio.
    if (xTaskCreatePinnedToCore(link_task, "radio_link", LINK_TASK_STACK, NULL, LINK_TASK_PRIO, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
