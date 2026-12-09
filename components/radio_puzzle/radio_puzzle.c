#include "radio_puzzle.h"

#include <math.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_random.h"

#define RAW_MAX 4095.0f

// --- Inversion (potentiomètre = clé) ---
#define CARRIER_MIN_HZ          PUZZLE_CARRIER_MIN_HZ
#define CARRIER_MAX_HZ          PUZZLE_CARRIER_MAX_HZ
#define F_CLE_MARGIN_HZ         80.0f // marge gardée aux bords pour que la cible ne tombe pas trop près du bout
#define F_CLE_TOLERANCE_HZ      40.0f // élargi pour être plus clément
#define F_CLE_DEADZONE_HZ       60.0f // exclu autour de la position actuelle du potentiomètre au boot
#define F_CLE_FEEDBACK_RANGE_HZ ((CARRIER_MAX_HZ - CARRIER_MIN_HZ) / 2.0f)

// --- Tonalité (joystick X) ---
#define TONALITE_DB_MIN            -20.0f
#define TONALITE_DB_MAX             20.0f
#define TONALITE_DB_MARGIN          6.0f
#define TONALITE_TOLERANCE_DB       4.0f
#define TONALITE_DB_DEADZONE        10.0f
#define TONALITE_FEEDBACK_RANGE_DB  ((TONALITE_DB_MAX - TONALITE_DB_MIN) / 2.0f)

// --- Vitesse (joystick Y) ---
#define PLAYBACK_RATE_MIN            0.5f
#define PLAYBACK_RATE_MAX            1.5f
#define PLAYBACK_RATE_MARGIN         0.1f
#define PLAYBACK_RATE_TOLERANCE      0.06f
#define PLAYBACK_RATE_DEADZONE       0.15f
#define PLAYBACK_RATE_FEEDBACK_RANGE ((PLAYBACK_RATE_MAX - PLAYBACK_RATE_MIN) / 2.0f)

#define CTRL_SMOOTH_ALPHA 0.05f
// Il faut rester dans la tolérance pendant ce nombre de lectures consécutives (~10 ms chacune) avant
// que ça verrouille -> évite qu'un bruit ADC ou un passage transitoire verrouille par accident. ~0,8 s.
#define OK_STREAK_REQUIRED 80

static const char *TAG = "[PUZZLE]";

static float map_carrier(float norm) { return CARRIER_MIN_HZ + norm * (CARRIER_MAX_HZ - CARRIER_MIN_HZ); }
static float map_tonalite(float norm) { return TONALITE_DB_MIN + norm * (TONALITE_DB_MAX - TONALITE_DB_MIN); }
static float map_rate(float norm) { return PLAYBACK_RATE_MIN + norm * (PLAYBACK_RATE_MAX - PLAYBACK_RATE_MIN); }

static float random_float_range(float min, float max)
{
    float frac = (float)esp_random() / (float)UINT32_MAX; // 0..1
    return min + frac * (max - min);
}

// Comme random_float_range, mais exclut une zone autour de "centre" (± deadzone) : sans ça, la cible
// aurait une chance non négligeable de tomber près de la position de repos et de "se déverrouiller seule".
static float random_float_excluding_zone(float min, float max, float centre, float deadzone)
{
    float lo_lo = min, lo_hi = centre - deadzone;
    float hi_lo = centre + deadzone, hi_hi = max;
    float span_lo = (lo_hi > lo_lo) ? (lo_hi - lo_lo) : 0.0f;
    float span_hi = (hi_hi > hi_lo) ? (hi_hi - hi_lo) : 0.0f;
    float total = span_lo + span_hi;
    if (total <= 0.0f) {
        return random_float_range(min, max); // la zone interdite mange toute la plage, tant pis
    }
    float pick = random_float_range(0.0f, total);
    return (pick < span_lo) ? (lo_lo + pick) : (hi_lo + (pick - span_lo));
}

// Tire les 3 cibles loin des positions données (en unités : Hz, dB, x). Ne logge rien : appelée
// aussi depuis la tâche audio (nouvelle partie), où un log série ferait un trou dans le son.
static void pick_targets_around(puzzle_t *p, float carrier_hz, float tonalite_db, float playback_rate)
{
    p->target.carrier_hz = random_float_excluding_zone(
        CARRIER_MIN_HZ + F_CLE_MARGIN_HZ, CARRIER_MAX_HZ - F_CLE_MARGIN_HZ,
        carrier_hz, F_CLE_DEADZONE_HZ);
    p->target.tonalite_db = random_float_excluding_zone(
        TONALITE_DB_MIN + TONALITE_DB_MARGIN, TONALITE_DB_MAX - TONALITE_DB_MARGIN,
        tonalite_db, TONALITE_DB_DEADZONE);
    p->target.playback_rate = random_float_excluding_zone(
        PLAYBACK_RATE_MIN + PLAYBACK_RATE_MARGIN, PLAYBACK_RATE_MAX - PLAYBACK_RATE_MARGIN,
        playback_rate, PLAYBACK_RATE_DEADZONE);
}

void puzzle_log_answers(const puzzle_values_t *target)
{
    ESP_LOGI(TAG, "=== REPONSES (a ne pas montrer au joueur) ===");
    ESP_LOGI(TAG, "  potentiometre (porteuse) : %.1f Hz", target->carrier_hz);
    ESP_LOGI(TAG, "  joystick X (tonalite)    : %.1f dB", target->tonalite_db);
    ESP_LOGI(TAG, "  joystick Y (vitesse)     : %.3f x", target->playback_rate);
    ESP_LOGI(TAG, "==============================================");
}

void puzzle_pick_targets(puzzle_t *p, float rest_pot_raw, float rest_joy_x_raw, float rest_joy_y_raw)
{
    float repos_carrier_hz = map_carrier(rest_pot_raw / RAW_MAX);
    float repos_tonalite_db = map_tonalite(rest_joy_x_raw / RAW_MAX);
    float repos_playback_rate = map_rate(rest_joy_y_raw / RAW_MAX);
    ESP_LOGI(TAG, "Repos mesure: potentiometre -> %.1fHz   joystick X -> %.1fdB   joystick Y -> %.3fx",
             repos_carrier_hz, repos_tonalite_db, repos_playback_rate);

    pick_targets_around(p, repos_carrier_hz, repos_tonalite_db, repos_playback_rate);
    puzzle_log_answers(&p->target);
}

void puzzle_start(puzzle_t *p, int pot_raw, int joy_x_raw, int joy_y_raw)
{
    p->pot_smooth = (float)pot_raw / RAW_MAX;
    p->joy_x_smooth = (float)joy_x_raw / RAW_MAX;
    p->joy_y_smooth = (float)joy_y_raw / RAW_MAX;
    p->current.carrier_hz = map_carrier(p->pot_smooth);
    p->current.tonalite_db = map_tonalite(p->joy_x_smooth);
    p->current.playback_rate = map_rate(p->joy_y_smooth);
    p->ok = (puzzle_flags_t){0};
    p->latched = (puzzle_flags_t){0};
    p->cle_streak = p->tonalite_streak = p->vitesse_streak = 0;
}

// Met à jour un réglage : lissage, test de tolérance, compteur de stabilité, verrou.
static void update_one(float raw, float *smooth, float (*map)(float), float target, float tolerance,
                       float *current, bool *ok, int *streak, bool *latched)
{
    *smooth += CTRL_SMOOTH_ALPHA * (raw / RAW_MAX - *smooth);
    *current = map(*smooth);
    *ok = fabsf(*current - target) < tolerance;
    *streak = *ok ? (*streak + 1) : 0;
    if (*streak >= OK_STREAK_REQUIRED) {
        *latched = true;
    }
}

void puzzle_update(puzzle_t *p, int pot_raw, int joy_x_raw, int joy_y_raw)
{
    update_one((float)pot_raw, &p->pot_smooth, map_carrier, p->target.carrier_hz, F_CLE_TOLERANCE_HZ,
               &p->current.carrier_hz, &p->ok.cle, &p->cle_streak, &p->latched.cle);
    update_one((float)joy_x_raw, &p->joy_x_smooth, map_tonalite, p->target.tonalite_db, TONALITE_TOLERANCE_DB,
               &p->current.tonalite_db, &p->ok.tonalite, &p->tonalite_streak, &p->latched.tonalite);
    update_one((float)joy_y_raw, &p->joy_y_smooth, map_rate, p->target.playback_rate, PLAYBACK_RATE_TOLERANCE,
               &p->current.playback_rate, &p->ok.vitesse, &p->vitesse_streak, &p->latched.vitesse);
}

// --- Commandes du maître du jeu (appelées par la tâche audio, entre deux échantillons) ---

void puzzle_new_game(puzzle_t *p)
{
    // Comme au boot, mais autour de la position ACTUELLE des contrôles : le joueur doit chercher.
    pick_targets_around(p, p->current.carrier_hz, p->current.tonalite_db, p->current.playback_rate);
    p->ok = (puzzle_flags_t){0};
    p->latched = (puzzle_flags_t){0};
    p->cle_streak = p->tonalite_streak = p->vitesse_streak = 0;
}

bool puzzle_hint(puzzle_t *p)
{
    // Même ordre que les LED guident le joueur : potentiomètre, puis joystick X, puis Y.
    bool *const ordre[] = { &p->latched.cle, &p->latched.tonalite, &p->latched.vitesse };
    for (size_t i = 0; i < sizeof(ordre) / sizeof(ordre[0]); i++) {
        if (!*ordre[i]) {
            *ordre[i] = true;
            return true;
        }
    }
    return false; // déjà résolu
}

bool puzzle_force_solve(puzzle_t *p)
{
    if (puzzle_solved(p)) {
        return false;
    }
    p->latched = (puzzle_flags_t){ .cle = true, .tonalite = true, .vitesse = true };
    return true;
}

// --- Instantané partagé entre les tâches ---
static portMUX_TYPE s_snapshot_mux = portMUX_INITIALIZER_UNLOCKED;
static puzzle_snapshot_t s_snapshot;

void puzzle_publish(const puzzle_t *p)
{
    taskENTER_CRITICAL(&s_snapshot_mux);
    s_snapshot.target = p->target;
    s_snapshot.current = p->current;
    s_snapshot.ok = p->ok;
    s_snapshot.latched = p->latched;
    s_snapshot.solved = puzzle_solved(p);
    s_snapshot.valid = true;
    taskEXIT_CRITICAL(&s_snapshot_mux);
}

void puzzle_get_snapshot(puzzle_snapshot_t *out)
{
    taskENTER_CRITICAL(&s_snapshot_mux);
    *out = s_snapshot;
    taskEXIT_CRITICAL(&s_snapshot_mux);
}

static float clamp01(float v)
{
    return v > 1.0f ? 1.0f : v;
}

float puzzle_error_cle(const puzzle_snapshot_t *s)
{
    return clamp01(fabsf(s->current.carrier_hz - s->target.carrier_hz) / F_CLE_FEEDBACK_RANGE_HZ);
}

float puzzle_error_joystick(const puzzle_snapshot_t *s)
{
    float err_ton = fabsf(s->current.tonalite_db - s->target.tonalite_db) / TONALITE_FEEDBACK_RANGE_DB;
    float err_vit = fabsf(s->current.playback_rate - s->target.playback_rate) / PLAYBACK_RATE_FEEDBACK_RANGE;
    return clamp01((err_ton + err_vit) / 2.0f);
}
