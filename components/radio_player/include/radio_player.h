/**
 * Le lecteur MP3 (DFPlayer Mini) qui joue la piste brouillée en boucle.
 *
 * radio_player_run() démarre la lecture puis surveille : si l'entrée audio reste silencieuse trop
 * longtemps (module qui a redémarré sur une chute d'alimentation, commande perdue...), on relance la
 * piste. Ne retourne jamais.
 *
 * Le maître du jeu peut aussi changer le volume, couper et reprendre le son : la boucle lit ces
 * commandes dans la file de radio_commands. Pendant une pause, le filet de sécurité est suspendu.
 */
#ifndef RADIO_PLAYER_H
#define RADIO_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int tx_gpio;   // ESP32 -> RX du DFPlayer
    int rx_gpio;   // TX du DFPlayer -> ESP32
    int busy_gpio;
    uint8_t volume; // 0..30
    // Dernier instant (ms) où l'entrée audio était forte (fourni par le moteur audio).
    uint32_t (*last_loud_ms)(void);
} radio_player_config_t;

void radio_player_run(const radio_player_config_t *cfg);

// État actuel, pour le tableau de bord (lisible depuis n'importe quelle tâche).
uint8_t radio_player_volume(void);
bool radio_player_paused(void);

#endif // RADIO_PLAYER_H
