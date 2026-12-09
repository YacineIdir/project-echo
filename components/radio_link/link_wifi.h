// Interne à radio_link : connexion Wi-Fi (station) avec reconnexion automatique.
#ifndef LINK_WIFI_H
#define LINK_WIFI_H

#include "esp_err.h"

esp_err_t link_wifi_start(const char *ssid, const char *password);

// Bloque jusqu'à ce que la radio ait une adresse IP.
void link_wifi_wait_connected(void);

#endif // LINK_WIFI_H
