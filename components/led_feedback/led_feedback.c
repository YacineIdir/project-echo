#include "led_feedback.h"

#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led.h"
#include "radio_puzzle.h"

#define LED_BLINK_FAST_MS 80
#define LED_BLINK_SLOW_MS 600
#define LED_UPDATE_MS     200

typedef struct {
    led_t led;
    bool on_solid;
    int interval_ms; // 0 = pas encore démarré
} guide_led_t;

static guide_led_t s_pot, s_joy;

// Fixe si verrouillé, sinon clignote d'autant plus vite que l'erreur (0..1) est petite.
static void guide_led_update(guide_led_t *g, bool latched, float error)
{
    if (latched) {
        if (!g->on_solid) {
            led_stop_blinking(&g->led);
            led_set(&g->led, true);
            g->on_solid = true;
        }
        return;
    }
    int new_interval_ms = LED_BLINK_FAST_MS + (int)(error * (LED_BLINK_SLOW_MS - LED_BLINK_FAST_MS));
    // Déverrouillé alors que la LED était fixe : nouvelle partie lancée par le maître du jeu.
    bool restart = g->on_solid;
    g->on_solid = false;
    if (restart || g->interval_ms == 0 || abs(new_interval_ms - g->interval_ms) > 20) {
        g->interval_ms = new_interval_ms;
        led_start_blinking(&g->led, g->interval_ms);
    }
}

static void led_task(void *arg)
{
    (void)arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(LED_UPDATE_MS));
        puzzle_snapshot_t s;
        puzzle_get_snapshot(&s);
        if (!s.valid) {
            continue;
        }
        guide_led_update(&s_pot, s.latched.cle, puzzle_error_cle(&s));
        guide_led_update(&s_joy, s.latched.tonalite && s.latched.vitesse, puzzle_error_joystick(&s));
    }
}

esp_err_t led_feedback_start(const led_feedback_config_t *cfg)
{
    s_pot.led = led_init(cfg->pot_gpio);
    s_joy.led = led_init(cfg->joystick_gpio);
    if (xTaskCreatePinnedToCore(led_task, "led_task", 3072, NULL, 2, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
