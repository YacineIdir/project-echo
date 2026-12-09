/**
 * Copie ce fichier en "secrets.h" (même dossier) et mets tes vraies valeurs.
 * secrets.h est dans le .gitignore : ton mot de passe Wi-Fi ne finit pas sur GitHub.
 *
 * Sans secrets.h, la radio marche quand même, elle n'envoie juste pas la fréquence.
 */
#ifndef SECRETS_H
#define SECRETS_H

#define ECHO_WIFI_SSID     "MonReseauWifi"
#define ECHO_WIFI_PASSWORD "MonMotDePasse"

// Adresse de l'ordinateur qui fait tourner le service (server/). Au démarrage, le serveur affiche
// l'adresse exacte à mettre ici.
#define ECHO_SERVER_URL "http://192.168.1.42:3000/api/frequency"

// Fréquence d'envoi
#define ECHO_REPORT_INTERVAL_MS 500

#endif // SECRETS_H
