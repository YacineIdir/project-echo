/**
 * Moteur audio de la radio : lit l'audio brouillé (adc_input), applique le "décodage" réglé par
 * les contrôles (radio_puzzle) et sort le résultat sur le DAC vers l'ampli.
 *
 * Chaîne tant que l'énigme n'est pas résolue :
 *   vitesse (relecture à débit variable) -> inversion (porteuse + passe-bande) -> tonalité (shelf)
 * Une fois résolue : son normal (juste le passe-bande pour le bruit) et +30 % de volume.
 *
 * La boucle tourne seule sur le cœur 1, cadencée à AUDIO_FS_HZ en attente active. Tout ce qui est
 * lent (log série, LED, réseau) se fait sur le cœur 0, à partir de ce qu'elle publie.
 *
 * Les commandes du maître du jeu (nouvelle partie, indice, forcer) arrivent par la file de
 * radio_commands : la boucle la lit sans attendre toutes les ~10 ms et les applique entre deux
 * échantillons, puis rend le résultat pour l'accusé de réception.
 */
#ifndef AUDIO_ENGINE_H
#define AUDIO_ENGINE_H

#include <stdint.h>
#include "esp_err.h"
#include "driver/dac_types.h"
#include "radio_puzzle.h"

#define AUDIO_FS_HZ 44100

typedef struct {
    dac_channel_t dac_channel; // sortie vers l'ampli (GPIO25 = DAC_CHAN_0)
    puzzle_t *puzzle;          // les cibles doivent déjà être tirées
} audio_engine_config_t;

// Alloue les tampons (AVANT le Wi-Fi, qui prend aussi beaucoup de RAM), puis démarre la tâche audio
// (cœur 1) et la tâche de log des stats (cœur 0). adc_input doit déjà être démarré.
esp_err_t audio_engine_start(const audio_engine_config_t *cfg);

// Dernier instant (ms depuis le boot) où l'entrée audio était forte : sert à détecter que le
// DFPlayer s'est tu.
uint32_t audio_engine_last_loud_ms(void);

#endif // AUDIO_ENGINE_H
