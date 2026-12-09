/**
 * Copie ce fichier en "secrets.h" (même dossier) et mets tes vraies valeurs.
 * secrets.h est dans le .gitignore : ton mot de passe Wi-Fi et le jeton ne finissent pas sur GitHub.
 *
 * Sans secrets.h, la radio marche quand même, hors ligne (pas de tableau de bord, pas de commandes).
 */
#ifndef SECRETS_H
#define SECRETS_H

#define ECHO_WIFI_SSID     "MonReseauWifi"
#define ECHO_WIFI_PASSWORD "MonMotDePasse"

// Adresse WebSocket du serveur (server/). Au démarrage, le serveur affiche l'adresse exacte à mettre ici.
#define ECHO_SERVER_WS_URI "ws://192.168.1.42:3000/device"

// Jeton de la radio : la valeur de DEVICE_TOKEN dans server/.env (créé au premier "npm start").
#define ECHO_DEVICE_TOKEN "colle-ici-DEVICE_TOKEN"

// Fréquence d'envoi de l'état
#define ECHO_REPORT_INTERVAL_MS 500

#endif // SECRETS_H
