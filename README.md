# Project Echo — radio d'escape game

Une radio de guerre (ESP32) qui joue un message brouillé. Les joueurs le décodent avec :

- le **potentiomètre** → la fréquence de la porteuse (clé de l'inversion, en Hz),
- le **joystick X** → la tonalité (dB),
- le **joystick Y** → la vitesse de lecture.

Deux LED clignotent plus vite quand on se rapproche et restent allumées quand c'est trouvé. Quand les
3 réglages sont trouvés, le message passe en clair (et 30 % plus fort).

La radio parle avec un **serveur** qui tourne sur l'ordinateur (Express.js + WebSocket), dans les
deux sens : elle lui envoie son état, et le maître du jeu lui envoie des commandes depuis la page web
(nouvelle partie, indice, forcer la solution, volume, pause). La radio confirme chaque commande par
un accusé de réception.

```
                      état (500 ms) ──▶
ESP32 (radio)  ◀══ WebSocket /device ══▶  server/ (Express + ws)  ◀══ WebSocket /ws ══▶  page web
                ◀── commande (id)                                  ◀── POST /api/command (maître du jeu)
                      ack (même id) ──▶
```

## Organisation

```
main/
  main.c              branche les composants ensemble, rien d'autre
  board.h             tout le brochage (GPIO)
  secrets.example.h   modèle pour le Wi-Fi, l'adresse du serveur et le jeton (copier en secrets.h)
components/
  adc_input/          entrées analogiques : audio + potentiomètre + joystick (ADC1 en continu/DMA)
  radio_puzzle/       règles de l'énigme : cibles, tolérances, verrous, état partagé,
                      + nouvelle partie / indice / forcer la solution
  audio_engine/       décodage audio en temps réel (cœur 1) : vitesse → inversion → tonalité → DAC
  dsp/                filtres biquad + table de la porteuse
  led/                pilote d'une LED en PWM avec fondu
  led_feedback/       les 2 LED de guidage
  radio_player/       DFPlayer Mini : lecture en boucle + relance si silence, volume, pause
  radio_commands/     boîte aux lettres des commandes (files FreeRTOS réseau -> audio / lecteur -> réseau)
  radio_link/         Wi-Fi + WebSocket avec le serveur : état, commandes, accusés de réception
server/
  server.js           point d'entrée (npm start)
  src/                protocol.js (validation), hub.js (radio + commandes + acks), app.js (Express + ws)
  public/index.html   page web (vue maître du jeu : ?gm=1)
  test/               tests node --test
  tools/simulate-device.js   fausse radio, pour tester sans le montage
examples/freenove-tutorials/   anciens tests des tutoriels Freenove (pas compilés)
```

Les tâches lentes (log série, LED, Wi-Fi, WebSocket, DFPlayer) tournent sur le cœur 0. La boucle
audio est seule sur le cœur 1 et ne touche jamais au réseau : si le Wi-Fi ou le serveur tombe, le
jeu continue, et la radio se reconnecte toute seule.

### Chemin d'une commande, sans jamais bloquer l'audio

```
radio_link (cœur 0)                       audio_engine (cœur 1, 44,1 kHz)
  reçoit {"type":"command","id":7,"name":"hint"}
  -> radio_commands_post()   ──[xQueue]──▶  toutes les ~10 ms, entre deux échantillons :
                                            radio_commands_take_puzzle()  (attente 0)
                                            puzzle_hint() -> radio_commands_done()  (attente 0)
  radio_commands_take_result() ◀──[xQueue]──
  envoie {"type":"ack","id":7,"ok":true} puis l'état à jour
```

`set_volume`, `pause` et `resume` vont dans une autre file, lue par `radio_player` (cœur 0). Pendant
une pause, la relance automatique de la piste sur silence est suspendue.

## 1. Lancer le serveur (sur l'ordinateur)

Il faut Node.js 20.12 ou plus.

```bash
cd server
npm install
npm start
```

Au premier démarrage, `server/.env` est créé avec deux jetons aléatoires (ce fichier n'est pas
commité) :

- `DEVICE_TOKEN` : à recopier dans `main/secrets.h` (`ECHO_DEVICE_TOKEN`), la radio s'en sert pour
  se connecter ;
- `ADMIN_TOKEN` : le jeton du maître du jeu, demandé par la page web pour envoyer une commande.

Le serveur affiche aussi l'adresse à copier dans `main/secrets.h`, par exemple :

```
Adresse a mettre dans main/secrets.h (ECHO_SERVER_WS_URI) :
  ws://192.168.1.42:3000/device
```

- Page web : <http://localhost:3000/>
- Vue maître du jeu (réponses + commandes) : <http://localhost:3000/?gm=1>
- Autre port : `PORT=4000 npm start`

L'ordinateur et l'ESP32 doivent être sur le même réseau Wi-Fi. Si rien n'arrive, vérifier que le
pare-feu de l'ordinateur laisse passer le port 3000.

### Tester sans la radio

```bash
cd server
npm start                              # terminal 1
npm run simulate                       # terminal 2 : fausse radio qui joue et répond aux commandes
node tools/simulate-device.js --sans-ack   # variante qui ne répond jamais ("pas de réponse")
```

Tests : `cd server && npm test` (protocole, API, acks, délai de 3 s, radio hors ligne, jetons, et
un aller-retour complet avec le simulateur).

## 2. Protocole radio ↔ serveur

WebSocket sur `ws://<ordinateur>:3000/device`, avec l'en-tête `Authorization: Bearer <DEVICE_TOKEN>`.
Messages texte JSON, un objet par message. Une seule radio à la fois : une nouvelle connexion
remplace l'ancienne.

### `state` (radio → serveur)

Envoyé toutes les 500 ms, et tout de suite après une commande réussie.

```json
{
  "type": "state",
  "frequency_hz": 3312.4, "target_frequency_hz": 3420.1,
  "frequency_min_hz": 2800, "frequency_max_hz": 3800,
  "tone_db": -3.2, "target_tone_db": 8.5,
  "speed": 1.02, "target_speed": 0.74,
  "locked":    { "frequency": true, "tone": false, "speed": false },
  "on_target": { "frequency": true, "tone": false, "speed": false },
  "solved": false,
  "volume": 30,
  "paused": false,
  "uptime_ms": 123456
}
```

`locked` = réglage trouvé (reste vrai jusqu'à la prochaine partie), `on_target` = pile dessus en ce
moment. Le serveur considère la radio hors ligne si la connexion se ferme ou s'il ne reçoit rien
pendant 3 s.

### `command` (serveur → radio)

```json
{ "type": "command", "id": 7, "name": "set_volume", "value": 20 }
```

`id` : entier de 1 à 2³¹−1 choisi par le serveur, différent pour chaque commande.

| `name`        | `value`  | Effet |
|---------------|----------|-------|
| `new_game`    | —        | nouvelles cibles aléatoires (loin de la position actuelle des contrôles), verrous remis à zéro |
| `hint`        | —        | verrouille le prochain réglage pas encore trouvé (fréquence, puis tonalité, puis vitesse) |
| `force_solve` | —        | verrouille les 3 réglages : le message passe en clair |
| `set_volume`  | 0 à 30   | volume du DFPlayer |
| `pause`       | —        | coupe le son (pause du DFPlayer) |
| `resume`      | —        | reprend le son |

### `ack` (radio → serveur)

Envoyé une fois la commande **appliquée** (pas seulement reçue), avec le même `id` :

```json
{ "type": "ack", "id": 7, "ok": true }
{ "type": "ack", "id": 7, "ok": false, "error": "already_solved" }
```

| `error`           | Cause |
|-------------------|-------|
| `unknown_command` | `name` inconnu |
| `bad_value`       | `value` absente ou hors limites |
| `already_solved`  | `hint` ou `force_solve` alors que tout est déjà trouvé |
| `busy`            | file de commandes pleine, réessayer |
| `player_error`    | le DFPlayer n'a pas pris la commande |

Un message illisible ou sans `id` valide est ignoré (pas d'ack possible). Sans ack au bout de 3 s,
le serveur répond « pas de réponse » au maître du jeu ; un ack qui arrive plus tard est ignoré.

## 3. API REST et tableau de bord

| Méthode | Route          | Rôle |
|---------|----------------|------|
| GET     | `/api/state`   | dernier état reçu + `online` + `last_seen_ms_ago` (les réponses `target_*` seulement avec `Authorization: Bearer <ADMIN_TOKEN>`) |
| GET     | `/api/health`  | `{ "ok": true }` si le serveur tourne |
| POST    | `/api/command` | `{ "name": "hint" }` ou `{ "name": "set_volume", "value": 20 }`, avec `Authorization: Bearer <ADMIN_TOKEN>` |

Réponses de `POST /api/command` :

| Statut | Corps | Cas |
|--------|-------|-----|
| 200 | `{ "id": 7, "name": "hint", "ok": true }` | la radio a confirmé |
| 200 | `{ "id": 7, "name": "hint", "ok": false, "error": "already_solved" }` | la radio a refusé |
| 400 | `{ "error": "...", "code": "invalid" }` | commande ou valeur invalide (rien n'est envoyé) |
| 401 | `{ "error": "..." }` | mauvais jeton du maître du jeu |
| 503 | `{ "error": "...", "code": "offline" }` | radio hors ligne (ou déconnectée avant de répondre) |
| 504 | `{ "error": "...", "code": "timeout" }` | pas de réponse de la radio en 3 s |

Le tableau de bord reçoit tout en direct par `ws://<ordinateur>:3000/ws` (lecture seule) : messages
`snapshot`, `device` (`online`) et `state`. Une page de joueur ne reçoit **jamais les réponses**
(`target_*`). La vue maître du jeu envoie d'abord `{"type":"auth","token":"<ADMIN_TOKEN>"}` : elle
reçoit alors l'état complet, plus les messages `command` et `ack`. Un mauvais jeton ferme la connexion. Dans la vue `?gm=1`, un bouton par
commande, l'ack reçu (ou « pas de réponse » après 3 s), un journal des commandes et l'état en ligne /
hors ligne de la radio.

## 4. Configurer et flasher la radio

```bash
cp main/secrets.example.h main/secrets.h   # Wi-Fi, ECHO_SERVER_WS_URI et ECHO_DEVICE_TOKEN
idf.py build flash monitor
```

`main/secrets.h` est dans le `.gitignore` : le mot de passe Wi-Fi et le jeton ne partent pas sur
GitHub. Sans ce fichier (ou avec un ancien `secrets.h` sans `ECHO_SERVER_WS_URI`), la radio marche
quand même, hors ligne.

Au démarrage, le moniteur série affiche les réponses de la partie (`=== REPONSES ===`, réaffichées à
chaque nouvelle partie), `[LINK] Connecte au serveur` quand le lien marche, puis une ligne
`[LINK] Ack #7 hint -> ok` par commande.
