# Project Echo — radio d'escape game

Une radio de guerre (ESP32) qui joue un message brouillé. Les joueurs le décodent avec :

- le **potentiomètre** → la fréquence de la porteuse (clé de l'inversion, en Hz),
- le **joystick X** → la tonalité (dB),
- le **joystick Y** → la vitesse de lecture.

Deux LED clignotent plus vite quand on se rapproche et restent allumées quand c'est trouvé. Quand les
3 réglages sont trouvés, le message passe en clair (et 30 % plus fort).

La radio envoie aussi son état en Wi-Fi à un **service de fréquence** qui tourne sur l'ordinateur
(Express.js) et qui l'affiche sur une page web.

```
ESP32 (radio) ──Wi-Fi, POST JSON toutes les 500 ms──▶  server/ (Express, ton ordi)  ──▶  page web
```

## Organisation

```
main/
  main.c              branche les composants ensemble, rien d'autre
  board.h             tout le brochage (GPIO)
  secrets.example.h   modèle pour le Wi-Fi + l'URL du serveur (copier en secrets.h)
components/
  adc_input/          entrées analogiques : audio + potentiomètre + joystick (ADC1 en continu/DMA)
  radio_puzzle/       règles de l'énigme : cibles aléatoires, tolérances, verrous, état partagé
  audio_engine/       décodage audio en temps réel (cœur 1) : vitesse → inversion → tonalité → DAC
  dsp/                filtres biquad + table de la porteuse
  led/                pilote d'une LED en PWM avec fondu
  led_feedback/       les 2 LED de guidage
  radio_player/       DFPlayer Mini : lecture en boucle + relance si silence
  freq_reporter/      Wi-Fi + envoi de l'état au service de fréquence
server/               service de fréquence (Express.js) + page web
examples/freenove-tutorials/   anciens tests des tutoriels Freenove (pas compilés)
```

Les tâches lentes (log série, LED, Wi-Fi) tournent sur le cœur 0. La boucle audio est seule sur le
cœur 1 et lit l'état des contrôles sans jamais attendre le réseau : si le Wi-Fi tombe, le jeu
continue.

## 1. Lancer le service de fréquence (sur l'ordinateur)

Il faut Node.js 18 ou plus.

```bash
cd server
npm install
npm start
```

Au démarrage, le serveur affiche l'URL à copier dans `main/secrets.h`, par exemple :

```
URL a mettre dans main/secrets.h (ECHO_SERVER_URL) :
  http://192.168.1.42:3000/api/frequency
```

- Page web : <http://localhost:3000/>
- Vue maître du jeu (avec les réponses) : <http://localhost:3000/?gm=1>
- Autre port : `PORT=4000 npm start`

L'ordinateur et l'ESP32 doivent être sur le même réseau Wi-Fi. Si rien n'arrive, vérifier que le
pare-feu de l'ordinateur laisse passer le port 3000.

### API

| Méthode | Route            | Rôle |
|---------|------------------|------|
| POST    | `/api/frequency` | utilisé par l'ESP32 pour envoyer son état |
| GET     | `/api/frequency` | dernier état reçu + `online` (reçu il y a moins de 3 s) |
| GET     | `/api/health`    | `{ "ok": true }` si le service tourne |

Exemple de réponse de `GET /api/frequency` :

```json
{
  "online": true,
  "last_seen_ms_ago": 212,
  "radio": {
    "frequency_hz": 3312.4,
    "target_frequency_hz": 3420.1,
    "frequency_min_hz": 2800,
    "frequency_max_hz": 3800,
    "tone_db": -3.2,
    "target_tone_db": 8.5,
    "speed": 1.02,
    "target_speed": 0.74,
    "locked": { "frequency": true, "tone": false, "speed": false },
    "on_target": { "frequency": true, "tone": false, "speed": false },
    "solved": false,
    "uptime_ms": 123456
  }
}
```

Tests : `cd server && npm test`

## 2. Configurer et flasher la radio

```bash
cp main/secrets.example.h main/secrets.h   # puis mettre le Wi-Fi et l'URL du serveur
idf.py build flash monitor
```

`main/secrets.h` est dans le `.gitignore`, le mot de passe Wi-Fi ne part pas sur GitHub. Sans ce
fichier, la radio marche quand même, elle n'envoie juste pas la fréquence.

Au démarrage, le moniteur série affiche les réponses de la partie (`=== REPONSES ===`) et
`[FREQ_REPORTER] Service de frequence joint` quand l'envoi marche.
