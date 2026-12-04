/**
 * Entrées analogiques de la radio, toutes sur l'ADC1 :
 *   - l'audio brouillé qui sort du DFPlayer,
 *   - le potentiomètre (clé de l'inversion),
 *   - le joystick X (tonalité) et Y (vitesse).
 *
 * Deux phases :
 *   1. Au boot, en "oneshot" : adc_input_measure_rest() mesure où sont RÉELLEMENT les contrôles,
 *      pour que la cible aléatoire ne tombe pas pile là où un contrôle se trouve déjà.
 *   2. adc_input_start() libère le oneshot et passe en ADC continu (DMA) : les 4 voies tournent
 *      en boucle, chacune échantillonnée à sample_rate_hz. L'audio va dans une file (FIFO), les
 *      contrôles gardent seulement leur dernière valeur.
 *
 * (adc_oneshot_read prenait ~40 µs par lecture et plafonnait la boucle audio à ~21,9 kHz, d'où le
 * passage en continu.)
 *
 * Utilisation par une seule tâche (la tâche audio) une fois démarré : pas de verrou.
 */
#ifndef ADC_INPUT_H
#define ADC_INPUT_H

#include <stdint.h>
#include "esp_err.h"

typedef enum {
    ADC_IN_AUDIO = 0,
    ADC_IN_POT,
    ADC_IN_JOY_X,
    ADC_IN_JOY_Y,
    ADC_IN_COUNT,
} adc_input_id_t;

typedef struct {
    int gpio[ADC_IN_COUNT];  // GPIO de chaque entrée (doivent toutes être sur l'ADC1)
    uint32_t sample_rate_hz; // taux par voie en mode continu
} adc_input_config_t;

#define ADC_INPUT_MAX_RAW 4095

// File entre l'ADC et la boucle de sortie. Les horloges ADC et esp_timer dérivent un peu l'une par
// rapport à l'autre : on garde le niveau entre 0 et ADC_INPUT_FIFO_HIGH, sinon on jette l'excédent.
#define ADC_INPUT_FIFO_LEN    2048 // puissance de 2
#define ADC_INPUT_FIFO_REFILL 128  // on relit l'ADC quand la file descend sous ce niveau
#define ADC_INPUT_FIFO_HIGH   1024 // au-delà (~23 ms de latence), on revient à ADC_INPUT_FIFO_REFILL

// Phase 1 (oneshot)
esp_err_t adc_input_init(const adc_input_config_t *cfg);
float adc_input_measure_rest(adc_input_id_t id, int samples); // moyenne brute 0..4095

// Phase 2 (continu). À appeler depuis le cœur 0 : l'interruption DMA tourne alors sur le cœur 0 et
// ne perturbe pas la boucle audio (cœur 1).
esp_err_t adc_input_start(void);

void adc_input_reset(void);                // vide la file et oublie les dernières valeurs
void adc_input_drain(void);                // jette les trames en attente dans le driver + la file
void adc_input_pump(uint32_t timeout_ms);  // lit une trame (si dispo) et la répartit
uint32_t adc_input_level(void);            // nb d'échantillons audio dans la file
uint16_t adc_input_pop(void);              // un échantillon audio (répète le dernier si vide)
int adc_input_control_raw(adc_input_id_t id); // dernière valeur d'un contrôle, -1 si aucune

// Compteurs pour les stats
uint32_t adc_input_audio_received(void);
void adc_input_take_counters(uint32_t *underruns, uint32_t *overruns); // lit et remet à zéro

#endif // ADC_INPUT_H
