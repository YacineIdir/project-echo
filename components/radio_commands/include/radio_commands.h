/**
 * La boîte aux lettres des commandes du maître du jeu.
 *
 * Le réseau (radio_link, cœur 0) dépose une commande ; celui qui en est propriétaire l'applique
 * quand ça l'arrange, puis rend le résultat, que le réseau renvoie au serveur comme accusé de
 * réception (ack) :
 *
 *   radio_link --post--> [file énigme]   --> audio_engine (cœur 1) : new_game, hint, force_solve
 *              --post--> [file lecteur]  --> radio_player (cœur 0) : set_volume, pause, resume
 *   radio_link <--take_result-- [file résultats] <--done-- audio_engine / radio_player
 *
 * Toutes les fonctions appelées par la tâche audio sont NON BLOQUANTES (attente 0) : la boucle à
 * 44,1 kHz ne doit jamais attendre le réseau. Si une file est pleine, la commande est refusée
 * (RADIO_CMD_ERR_BUSY) au lieu d'attendre.
 */
#ifndef RADIO_COMMANDS_H
#define RADIO_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef enum {
    RADIO_CMD_NEW_GAME,    // nouvelles cibles aléatoires, verrous remis à zéro
    RADIO_CMD_HINT,        // déverrouille le prochain réglage pas encore trouvé
    RADIO_CMD_FORCE_SOLVE, // message en clair
    RADIO_CMD_SET_VOLUME,  // volume du DFPlayer (value = 0..30)
    RADIO_CMD_PAUSE,       // coupe le son
    RADIO_CMD_RESUME,      // reprend le son
    RADIO_CMD_COUNT,
} radio_cmd_type_t;

// Résultat d'une commande. Les noms (radio_cmd_status_name) sont ceux du protocole (README).
typedef enum {
    RADIO_CMD_OK = 0,
    RADIO_CMD_ERR_UNKNOWN,        // "unknown_command"
    RADIO_CMD_ERR_BAD_VALUE,      // "bad_value"
    RADIO_CMD_ERR_ALREADY_SOLVED, // "already_solved"
    RADIO_CMD_ERR_BUSY,           // "busy" : file pleine
    RADIO_CMD_ERR_PLAYER,         // "player_error" : le DFPlayer n'a pas pris la commande
} radio_cmd_status_t;

#define RADIO_VOLUME_MAX 30

typedef struct {
    uint32_t id; // donné par le serveur, renvoyé tel quel dans l'ack
    radio_cmd_type_t type;
    int value; // seulement pour RADIO_CMD_SET_VOLUME
} radio_cmd_t;

typedef struct {
    uint32_t id;
    radio_cmd_type_t type;
    radio_cmd_status_t status;
} radio_cmd_result_t;

// Crée les files. À appeler une fois au démarrage, avant les autres fonctions.
esp_err_t radio_commands_init(void);

// Nom du protocole <-> type. false si le nom est inconnu.
bool radio_cmd_from_name(const char *name, radio_cmd_type_t *out);
const char *radio_cmd_name(radio_cmd_type_t type);
const char *radio_cmd_status_name(radio_cmd_status_t status);

// Réseau : dépose la commande dans la file de son propriétaire. Non bloquant ; retourne
// RADIO_CMD_OK, ou RADIO_CMD_ERR_BUSY si la file est pleine.
radio_cmd_status_t radio_commands_post(const radio_cmd_t *cmd);

// Tâche audio : prochaine commande de l'énigme, s'il y en a une. Non bloquant.
bool radio_commands_take_puzzle(radio_cmd_t *out);

// Lecteur : prochaine commande du DFPlayer, attend au plus "wait".
bool radio_commands_take_player(radio_cmd_t *out, TickType_t wait);

// Propriétaire de la commande (ou réseau, pour une commande refusée d'emblée) : rend le résultat.
// Non bloquant : si la file des résultats est pleine, l'ack est perdu et le serveur affichera
// "pas de réponse".
void radio_commands_done(const radio_cmd_t *cmd, radio_cmd_status_t status);

// Réseau : prochain résultat à renvoyer au serveur, attend au plus "wait".
bool radio_commands_take_result(radio_cmd_result_t *out, TickType_t wait);

#endif // RADIO_COMMANDS_H
