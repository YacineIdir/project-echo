/**
 * Lien bidirectionnel entre la radio et le serveur (dossier server/), par WebSocket sur Wi-Fi.
 *
 *   radio -> serveur : {"type":"state", ...} toutes les interval_ms, et tout de suite après une commande
 *   serveur -> radio : {"type":"command","id":12,"name":"hint"}       (+ "value" pour set_volume)
 *   radio -> serveur : {"type":"ack","id":12,"ok":true}  ou  {"type":"ack","id":12,"ok":false,"error":"..."}
 *
 * Le protocole complet est décrit dans le README. Les commandes reçues sont déposées dans
 * radio_commands ; leur propriétaire (tâche audio ou lecteur) les applique et rend le résultat, que
 * ce module renvoie comme ack.
 *
 * Tout tourne sur le cœur 0, à basse priorité. Si le Wi-Fi ou le serveur tombe, la radio continue
 * de fonctionner seule ; le Wi-Fi et le WebSocket se reconnectent tout seuls.
 */
#ifndef RADIO_LINK_H
#define RADIO_LINK_H

#include <stdint.h>
#include "esp_err.h"

typedef struct {
    const char *wifi_ssid;
    const char *wifi_password;
    const char *server_uri;   // ex. "ws://192.168.1.42:3000/device"
    const char *device_token; // DEVICE_TOKEN de server/.env
    uint32_t interval_ms;     // envoi de l'état, ex. 500
} radio_link_config_t;

// Les chaînes doivent rester valides (littéraux / static). radio_commands_init() doit avoir été
// appelé. Ne bloque pas : la connexion se fait en tâche de fond.
esp_err_t radio_link_start(const radio_link_config_t *cfg);

#endif // RADIO_LINK_H
