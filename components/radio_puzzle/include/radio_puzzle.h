/**
 * Règles de l'énigme de la radio.
 *
 * Trois réglages à trouver, chacun avec une cible tirée au hasard au boot :
 *   - la clé de l'inversion (potentiomètre)  -> fréquence de la porteuse, en Hz,
 *   - la tonalité (joystick X)                -> gain des shelf, en dB,
 *   - la vitesse (joystick Y)                 -> débit de relecture, en x.
 *
 * Un réglage se "verrouille" quand le joueur reste dans la tolérance ~0,8 s, et reste verrouillé
 * pour le reste de la partie (comme une porte déverrouillée). Les 3 verrouillés = énigme résolue.
 * Le maître du jeu peut aussi relancer une partie, donner un indice ou forcer la solution.
 *
 * Ce module ne touche pas au matériel : la tâche audio lui donne les valeurs brutes de l'ADC
 * (puzzle_update), et il publie un instantané (puzzle_publish) que les autres tâches (LED, réseau)
 * lisent avec puzzle_get_snapshot, protégé par un verrou court.
 */
#ifndef RADIO_PUZZLE_H
#define RADIO_PUZZLE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float carrier_hz;    // potentiomètre : fréquence de la porteuse
    float tonalite_db;   // joystick X
    float playback_rate; // joystick Y
} puzzle_values_t;

typedef struct {
    bool cle, tonalite, vitesse;
} puzzle_flags_t;

typedef struct {
    puzzle_values_t target;  // les réponses (ne pas montrer au joueur)
    puzzle_values_t current; // position actuelle (lissée) des contrôles
    puzzle_flags_t ok;       // pile dessus en ce moment
    puzzle_flags_t latched;  // déjà trouvé une fois -> reste vrai
    // interne
    float pot_smooth, joy_x_smooth, joy_y_smooth;
    int cle_streak, tonalite_streak, vitesse_streak;
} puzzle_t;

// Ce que voient les autres tâches.
typedef struct {
    puzzle_values_t target;
    puzzle_values_t current;
    puzzle_flags_t ok;
    puzzle_flags_t latched;
    bool solved;
    bool valid; // false tant que la tâche audio n'a rien publié
} puzzle_snapshot_t;

// Plage de la fréquence (utile pour l'affichage côté serveur)
#define PUZZLE_CARRIER_MIN_HZ 2800.0f
#define PUZZLE_CARRIER_MAX_HZ 3800.0f

// Tire les cibles au hasard en excluant une zone autour de la position de repos de chaque contrôle
// (valeurs brutes 0..4095 mesurées au boot). Affiche les réponses dans le log série.
void puzzle_pick_targets(puzzle_t *p, float rest_pot_raw, float rest_joy_x_raw, float rest_joy_y_raw);

// Part de la VRAIE position actuelle des contrôles (pas de 0) : sinon, pendant la première seconde,
// la valeur lissée "balaierait" du minimum vers la vraie position et pourrait traverser la cible.
void puzzle_start(puzzle_t *p, int pot_raw, int joy_x_raw, int joy_y_raw);

// À appeler toutes les ~10 ms avec les dernières valeurs brutes.
void puzzle_update(puzzle_t *p, int pot_raw, int joy_x_raw, int joy_y_raw);

static inline bool puzzle_solved(const puzzle_t *p)
{
    return p->latched.cle && p->latched.tonalite && p->latched.vitesse;
}

// --- Commandes du maître du jeu ---
// Appelées UNIQUEMENT par la tâche audio (propriétaire de puzzle_t), entre deux échantillons :
// rapides, sans log ni attente.

// Nouvelle partie : nouvelles cibles, tirées loin de la position actuelle des contrôles, et verrous
// remis à zéro. Les réponses peuvent ensuite être loggées sur le cœur 0 avec puzzle_log_answers.
void puzzle_new_game(puzzle_t *p);

// Indice : verrouille le prochain réglage pas encore trouvé (clé, puis tonalité, puis vitesse).
// false si tout est déjà trouvé.
bool puzzle_hint(puzzle_t *p);

// Verrouille les 3 réglages : le message passe en clair. false si c'était déjà résolu.
bool puzzle_force_solve(puzzle_t *p);

// Affiche les réponses dans le log série (à ne PAS appeler depuis la tâche audio).
void puzzle_log_answers(const puzzle_values_t *target);

// Instantané partagé
void puzzle_publish(const puzzle_t *p);
void puzzle_get_snapshot(puzzle_snapshot_t *out);

// Écart à la cible normalisé 0..1 (pour la vitesse de clignotement des LED). L'échelle est la
// moitié du parcours total, pas la tolérance -> ça accélère sur tout le tour.
float puzzle_error_cle(const puzzle_snapshot_t *s);
float puzzle_error_joystick(const puzzle_snapshot_t *s); // moyenne tonalité + vitesse

#endif // RADIO_PUZZLE_H
