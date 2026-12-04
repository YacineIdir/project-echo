/**
 * Envoie l'état de la radio (fréquence, tonalité, vitesse, verrous) au service de fréquence qui
 * tourne sur l'ordinateur (dossier server/ du projet, en Express.js).
 *
 * L'ESP32 se connecte au Wi-Fi, puis fait un POST JSON sur server_url toutes les interval_ms.
 * Tout tourne dans une tâche à basse priorité sur le cœur 0 : si le Wi-Fi ou le serveur tombe, le
 * jeu continue normalement, on réessaie simplement plus tard.
 */
#ifndef FREQ_REPORTER_H
#define FREQ_REPORTER_H

#include <stdint.h>
#include "esp_err.h"

typedef struct {
    const char *wifi_ssid;
    const char *wifi_password;
    const char *server_url;   // ex. "http://192.168.1.42:3000/api/frequency"
    uint32_t interval_ms;     // ex. 500
} freq_reporter_config_t;

// Les chaînes doivent rester valides (littéraux / static).
esp_err_t freq_reporter_start(const freq_reporter_config_t *cfg);

#endif // FREQ_REPORTER_H
