/**
 * Câblage de la radio (ESP32 DevKit). Tout le brochage est ici, nulle part ailleurs.
 */
#ifndef BOARD_H
#define BOARD_H

#include "driver/gpio.h"
#include "driver/dac_types.h"

// --- DFPlayer Mini (UART) ---
#define BOARD_DFPLAYER_TX_GPIO   17 // ESP32 -> RX du DFPlayer
#define BOARD_DFPLAYER_RX_GPIO   16 // TX du DFPlayer -> ESP32
#define BOARD_DFPLAYER_BUSY_GPIO 23
#define BOARD_DFPLAYER_VOLUME    30 // 0..30

// --- Entrées analogiques (toutes sur l'ADC1 : l'ADC2 est pris par le Wi-Fi) ---
#define BOARD_AUDIO_IN_GPIO   35 // DAC_R du DFPlayer -> entrée à décoder (ADC1_CH7)
#define BOARD_POT_GPIO        34 // Potentiomètre : clé de l'inversion (ADC1_CH6)
#define BOARD_JOYSTICK_X_GPIO 32 // Joystick VRX : tonalité (ADC1_CH4)
#define BOARD_JOYSTICK_Y_GPIO 33 // Joystick VRY : vitesse (ADC1_CH5)

// --- Sortie audio ---
#define BOARD_AUDIO_OUT_DAC DAC_CHAN_0 // GPIO25 -> 1k -> condensateur -> entrée R du PAM8403

// --- LED de guidage ---
#define BOARD_LED_POT_GPIO      GPIO_NUM_0  // guide/verrouille sur le potentiomètre (clé)
#define BOARD_LED_JOYSTICK_GPIO GPIO_NUM_15 // guide/verrouille sur le joystick (tonalité+vitesse)

#endif // BOARD_H
