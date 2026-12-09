#include "radio_commands.h"

#include <string.h>
#include "freertos/queue.h"

// Le maître du jeu clique à la main : quelques places suffisent largement.
#define CMD_QUEUE_LEN    4
#define RESULT_QUEUE_LEN 8

static QueueHandle_t s_puzzle_q;
static QueueHandle_t s_player_q;
static QueueHandle_t s_result_q;

static const char *const CMD_NAMES[RADIO_CMD_COUNT] = {
    [RADIO_CMD_NEW_GAME] = "new_game",
    [RADIO_CMD_HINT] = "hint",
    [RADIO_CMD_FORCE_SOLVE] = "force_solve",
    [RADIO_CMD_SET_VOLUME] = "set_volume",
    [RADIO_CMD_PAUSE] = "pause",
    [RADIO_CMD_RESUME] = "resume",
};

esp_err_t radio_commands_init(void)
{
    s_puzzle_q = xQueueCreate(CMD_QUEUE_LEN, sizeof(radio_cmd_t));
    s_player_q = xQueueCreate(CMD_QUEUE_LEN, sizeof(radio_cmd_t));
    s_result_q = xQueueCreate(RESULT_QUEUE_LEN, sizeof(radio_cmd_result_t));
    if (s_puzzle_q == NULL || s_player_q == NULL || s_result_q == NULL) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool radio_cmd_from_name(const char *name, radio_cmd_type_t *out)
{
    for (int i = 0; i < RADIO_CMD_COUNT; i++) {
        if (strcmp(name, CMD_NAMES[i]) == 0) {
            *out = (radio_cmd_type_t)i;
            return true;
        }
    }
    return false;
}

const char *radio_cmd_name(radio_cmd_type_t type)
{
    return (type < RADIO_CMD_COUNT) ? CMD_NAMES[type] : "?";
}

const char *radio_cmd_status_name(radio_cmd_status_t status)
{
    switch (status) {
        case RADIO_CMD_OK: return "ok";
        case RADIO_CMD_ERR_UNKNOWN: return "unknown_command";
        case RADIO_CMD_ERR_BAD_VALUE: return "bad_value";
        case RADIO_CMD_ERR_ALREADY_SOLVED: return "already_solved";
        case RADIO_CMD_ERR_BUSY: return "busy";
        case RADIO_CMD_ERR_PLAYER: return "player_error";
    }
    return "?";
}

static bool is_player_command(radio_cmd_type_t type)
{
    return type == RADIO_CMD_SET_VOLUME || type == RADIO_CMD_PAUSE || type == RADIO_CMD_RESUME;
}

radio_cmd_status_t radio_commands_post(const radio_cmd_t *cmd)
{
    if (cmd->type >= RADIO_CMD_COUNT) {
        return RADIO_CMD_ERR_UNKNOWN;
    }
    QueueHandle_t q = is_player_command(cmd->type) ? s_player_q : s_puzzle_q;
    return (xQueueSend(q, cmd, 0) == pdTRUE) ? RADIO_CMD_OK : RADIO_CMD_ERR_BUSY;
}

bool radio_commands_take_puzzle(radio_cmd_t *out)
{
    return xQueueReceive(s_puzzle_q, out, 0) == pdTRUE;
}

bool radio_commands_take_player(radio_cmd_t *out, TickType_t wait)
{
    return xQueueReceive(s_player_q, out, wait) == pdTRUE;
}

void radio_commands_done(const radio_cmd_t *cmd, radio_cmd_status_t status)
{
    const radio_cmd_result_t r = { .id = cmd->id, .type = cmd->type, .status = status };
    (void)xQueueSend(s_result_q, &r, 0);
}

bool radio_commands_take_result(radio_cmd_result_t *out, TickType_t wait)
{
    return xQueueReceive(s_result_q, out, wait) == pdTRUE;
}
