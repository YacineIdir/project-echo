/**
 * Fausse radio : parle exactement le même protocole que le firmware (voir le README), pour tester
 * le serveur et le tableau de bord sans le montage.
 *
 *   npm run simulate                         -> ws://localhost:PORT/device, jeton de server/.env
 *   node tools/simulate-device.js ws://192.168.1.42:3000/device
 *   node tools/simulate-device.js --sans-ack -> ne répond jamais (pour voir "pas de réponse")
 *
 * Un "joueur" tourne lentement les contrôles vers la cible, un réglage après l'autre. La radio
 * répond aux commandes comme le vrai firmware (mêmes règles, mêmes codes d'erreur), et se
 * reconnecte toute seule si le serveur tombe.
 */
const WebSocket = require('ws');
const { loadConfig } = require('../src/config');

const RANGE = {
  // min, max, tolérance, zone exclue autour de la position actuelle (comme radio_puzzle.c)
  frequency: [2800, 3800, 40, 60],
  tone: [-20, 20, 4, 10],
  speed: [0.5, 1.5, 0.06, 0.15],
};
const ORDER = ['frequency', 'tone', 'speed']; // même ordre que l'indice du firmware
const STREAK_REQUIRED = 4; // ~0,8 s à 5 Hz
const STATE_PERIOD_MS = 500;

const args = process.argv.slice(2);
const noAck = args.includes('--sans-ack');
const urlArg = args.find((a) => a.startsWith('ws://') || a.startsWith('wss://'));
const config = loadConfig();
const url = urlArg ?? `ws://localhost:${config.port}/device`;

const rand = (min, max) => min + Math.random() * (max - min);
const t0 = Date.now();

const radio = {
  value: { frequency: 2900, tone: 0, speed: 1 },
  target: {},
  latched: {},
  streak: {},
  volume: 30,
  paused: false,
};

function newGame() {
  for (const [k, [min, max, , deadzone]] of Object.entries(RANGE)) {
    const margin = (max - min) * 0.08;
    do {
      radio.target[k] = rand(min + margin, max - margin);
    } while (Math.abs(radio.target[k] - radio.value[k]) < deadzone);
    radio.latched[k] = false;
    radio.streak[k] = 0;
  }
  console.log(`[simulateur] nouvelles cibles : ${ORDER.map((k) => `${k}=${radio.target[k].toFixed(2)}`).join('  ')}`);
}
newGame();

const solved = () => ORDER.every((k) => radio.latched[k]);

// Applique une commande ; retourne null si OK, sinon le code d'erreur (comme le firmware).
function apply(cmd) {
  switch (cmd.name) {
    case 'new_game':
      newGame();
      return null;
    case 'hint': {
      const next = ORDER.find((k) => !radio.latched[k]);
      if (!next) return 'already_solved';
      radio.latched[next] = true;
      return null;
    }
    case 'force_solve':
      if (solved()) return 'already_solved';
      for (const k of ORDER) radio.latched[k] = true;
      return null;
    case 'set_volume':
      if (!Number.isInteger(cmd.value) || cmd.value < 0 || cmd.value > 30) return 'bad_value';
      radio.volume = cmd.value;
      return null;
    case 'pause':
      radio.paused = true;
      return null;
    case 'resume':
      radio.paused = false;
      return null;
    default:
      return 'unknown_command';
  }
}

function step() {
  const current = ORDER.find((k) => !radio.latched[k]);
  for (const k of ORDER) {
    const [, , tol] = RANGE[k];
    if (k === current) {
      radio.value[k] += (radio.target[k] - radio.value[k]) * 0.04 + rand(-1, 1) * tol * 0.2;
    }
    const ok = Math.abs(radio.value[k] - radio.target[k]) < tol;
    radio.streak[k] = ok ? radio.streak[k] + 1 : 0;
    if (radio.streak[k] >= STREAK_REQUIRED) radio.latched[k] = true;
  }
}

function stateMessage() {
  const on = (k) => Math.abs(radio.value[k] - radio.target[k]) < RANGE[k][2];
  return {
    type: 'state',
    frequency_hz: +radio.value.frequency.toFixed(1),
    target_frequency_hz: +radio.target.frequency.toFixed(1),
    frequency_min_hz: RANGE.frequency[0],
    frequency_max_hz: RANGE.frequency[1],
    tone_db: +radio.value.tone.toFixed(1),
    target_tone_db: +radio.target.tone.toFixed(1),
    speed: +radio.value.speed.toFixed(3),
    target_speed: +radio.target.speed.toFixed(3),
    locked: { frequency: radio.latched.frequency, tone: radio.latched.tone, speed: radio.latched.speed },
    on_target: { frequency: on('frequency'), tone: on('tone'), speed: on('speed') },
    solved: solved(),
    volume: radio.volume,
    paused: radio.paused,
    uptime_ms: Date.now() - t0,
  };
}

// La partie continue même sans serveur, comme la vraie radio.
setInterval(step, 200);

function connect() {
  const ws = new WebSocket(url, { headers: { Authorization: `Bearer ${config.deviceToken}` } });
  const send = (obj) => ws.readyState === WebSocket.OPEN && ws.send(JSON.stringify(obj));
  let timer = null;

  ws.on('open', () => {
    console.log(`[simulateur] connecté à ${url}${noAck ? ' (mode --sans-ack)' : ''}`);
    send(stateMessage());
    timer = setInterval(() => send(stateMessage()), STATE_PERIOD_MS);
  });

  ws.on('message', (data, isBinary) => {
    if (isBinary) return;
    let msg;
    try {
      msg = JSON.parse(data.toString('utf8'));
    } catch {
      return;
    }
    if (msg?.type !== 'command' || !Number.isInteger(msg.id)) return;
    console.log(`[simulateur] commande #${msg.id} : ${msg.name}${msg.value !== undefined ? ` ${msg.value}` : ''}`);
    if (noAck) return;
    const error = apply(msg);
    send(error ? { type: 'ack', id: msg.id, ok: false, error } : { type: 'ack', id: msg.id, ok: true });
    send(stateMessage()); // l'état à jour tout de suite, sans attendre les 500 ms
  });

  ws.on('close', (code) => {
    clearInterval(timer);
    console.log(`[simulateur] déconnecté (${code}), nouvel essai dans 3 s`);
    setTimeout(connect, 3000);
  });
  ws.on('error', (err) => console.error(`[simulateur] ${err.message}`));
}

connect();
