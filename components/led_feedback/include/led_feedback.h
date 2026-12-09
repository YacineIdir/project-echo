/**
 * Les 2 LED qui guident le joueur :
 *   - LED du potentiomètre : clignote plus vite en se rapprochant de la clé, fixe une fois verrouillée.
 *   - LED du joystick : pareil, selon la moyenne des écarts tonalité + vitesse, fixe quand les deux
 *     sont verrouillées.
 *
 * Tourne dans sa propre tâche sur le cœur 0 (led_start_blinking écrit dans le log et ne doit pas
 * bloquer la boucle audio). Lit l'instantané publié par radio_puzzle.
 */
#ifndef LED_FEEDBACK_H
#define LED_FEEDBACK_H

#include "esp_err.h"
#include "driver/gpio.h"

typedef struct {
    gpio_num_t pot_gpio;
    gpio_num_t joystick_gpio;
} led_feedback_config_t;

esp_err_t led_feedback_start(const led_feedback_config_t *cfg);

#endif // LED_FEEDBACK_H
