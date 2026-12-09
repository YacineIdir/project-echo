/**
 * Project Echo — radio d'escape game.
 *
 * Le DFPlayer joue un message brouillé. Les joueurs le décodent avec le potentiomètre (fréquence de
 * la porteuse), et le joystick (tonalité en X, vitesse en Y). Les LED les guident. Une fois les
 * 3 réglages trouvés, le message passe en clair.
 *
 * Ce fichier ne fait que brancher les composants ensemble (voir components/) :
 *   adc_input     -> entrées analogiques (audio + contrôles)
 *   radio_puzzle  -> règles de l'énigme (cibles, verrous) + état partagé
 *   audio_engine  -> décodage audio en temps réel (cœur 1)
 *   led_feedback  -> LED de guidage
 *   radio_commands-> boîte aux lettres des commandes du maître du jeu (réseau -> audio / lecteur)
 *   radio_link    -> Wi-Fi + WebSocket avec le serveur (server/) : état, commandes, accusés
 *   radio_player  -> DFPlayer en boucle (+ volume, pause)
 */
#include "esp_log.h"

#include "board.h"
#include "adc_input.h"
#include "radio_puzzle.h"
#include "audio_engine.h"
#include "led_feedback.h"
#include "radio_commands.h"
#include "radio_link.h"
#include "radio_player.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
// Valeurs par défaut si secrets.h est absent ou ancien : la radio marche alors hors ligne.
#ifndef ECHO_WIFI_SSID
#define ECHO_WIFI_SSID ""
#endif
#ifndef ECHO_WIFI_PASSWORD
#define ECHO_WIFI_PASSWORD ""
#endif
#ifndef ECHO_SERVER_WS_URI
#define ECHO_SERVER_WS_URI ""
#endif
#ifndef ECHO_DEVICE_TOKEN
#define ECHO_DEVICE_TOKEN ""
#endif
#ifndef ECHO_REPORT_INTERVAL_MS
#define ECHO_REPORT_INTERVAL_MS 500
#endif

static const char *TAG = "[MAIN]";

void app_main(void)
{
    ESP_LOGI(TAG, "INIT DU MAIN");

    // 0. Files des commandes du maître du jeu (avant la tâche audio et le réseau, qui s'en servent)
    ESP_ERROR_CHECK(radio_commands_init());

    // 1. Entrées analogiques + mesure de la position de repos des contrôles
    const adc_input_config_t adc_cfg = {
        .gpio = {
            [ADC_IN_AUDIO] = BOARD_AUDIO_IN_GPIO,
            [ADC_IN_POT] = BOARD_POT_GPIO,
            [ADC_IN_JOY_X] = BOARD_JOYSTICK_X_GPIO,
            [ADC_IN_JOY_Y] = BOARD_JOYSTICK_Y_GPIO,
        },
        .sample_rate_hz = AUDIO_FS_HZ,
    };
    ESP_ERROR_CHECK(adc_input_init(&adc_cfg));

    // 2. Cibles de l'énigme, tirées loin de la position actuelle des contrôles
    static puzzle_t puzzle;
    puzzle_pick_targets(&puzzle,
                        adc_input_measure_rest(ADC_IN_POT, 100),
                        adc_input_measure_rest(ADC_IN_JOY_X, 100),
                        adc_input_measure_rest(ADC_IN_JOY_Y, 100));

    // 3. ADC continu (démarré ici, sur le cœur 0) puis moteur audio (cœur 1). Le moteur audio réserve
    //    sa RAM avant le Wi-Fi.
    ESP_ERROR_CHECK(adc_input_start());
    const audio_engine_config_t audio_cfg = {
        .dac_channel = BOARD_AUDIO_OUT_DAC,
        .puzzle = &puzzle,
    };
    ESP_ERROR_CHECK(audio_engine_start(&audio_cfg));

    // 4. LED de guidage
    const led_feedback_config_t led_cfg = {
        .pot_gpio = BOARD_LED_POT_GPIO,
        .joystick_gpio = BOARD_LED_JOYSTICK_GPIO,
    };
    ESP_ERROR_CHECK(led_feedback_start(&led_cfg));

    // 5. Lien avec le serveur : état -> serveur, commandes -> radio, accusés -> serveur
    //    (optionnel : le jeu marche sans)
    const radio_link_config_t link_cfg = {
        .wifi_ssid = ECHO_WIFI_SSID,
        .wifi_password = ECHO_WIFI_PASSWORD,
        .server_uri = ECHO_SERVER_WS_URI,
        .device_token = ECHO_DEVICE_TOKEN,
        .interval_ms = ECHO_REPORT_INTERVAL_MS,
    };
    if (radio_link_start(&link_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "Lien serveur desactive, la radio continue sans reseau");
    }

    // 6. Lecteur MP3 : ne retourne jamais
    const radio_player_config_t player_cfg = {
        .tx_gpio = BOARD_DFPLAYER_TX_GPIO,
        .rx_gpio = BOARD_DFPLAYER_RX_GPIO,
        .busy_gpio = BOARD_DFPLAYER_BUSY_GPIO,
        .volume = BOARD_DFPLAYER_VOLUME,
        .last_loud_ms = audio_engine_last_loud_ms,
    };
    radio_player_run(&player_cfg);
}
