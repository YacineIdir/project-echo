/**
 * Protocole entre la radio (ESP32) et le serveur, sur WebSocket. Décrit dans le README.
 *
 *   radio   -> serveur  {"type":"state", ...}                 état de la radio, toutes les 500 ms
 *   serveur -> radio    {"type":"command","id":12,"name":"hint"}   (+ "value" pour set_volume)
 *   radio   -> serveur  {"type":"ack","id":12,"ok":true}       ou {"ok":false,"error":"already_solved"}
 *
 * Tout ce qui vient de la radio est validé ici, champ par champ : seuls les champs connus sont
 * gardés, le reste est jeté. Un message invalide donne null.
 */

// Commandes du maître du jeu. "value" n'existe que pour set_volume.
const COMMANDS = {
  new_game: null,
  hint: null,
  force_solve: null,
  set_volume: { min: 0, max: 30 },
  pause: null,
  resume: null,
};
const COMMAND_NAMES = Object.keys(COMMANDS);

// Codes d'erreur que la radio peut renvoyer dans un ack (voir radio_commands.h).
const ACK_ERRORS = ['unknown_command', 'bad_value', 'already_solved', 'busy', 'player_error'];

const MAX_DEVICE_MESSAGE_BYTES = 1024;
const MAX_COMMAND_ID = 2 ** 31 - 1;

const NUMBER_FIELDS = {
  frequency_hz: [0, 20000],
  target_frequency_hz: [0, 20000],
  frequency_min_hz: [0, 20000],
  frequency_max_hz: [0, 20000],
  tone_db: [-60, 60],
  target_tone_db: [-60, 60],
  speed: [0, 4],
  target_speed: [0, 4],
};
const FLAG_GROUPS = ['locked', 'on_target'];
const FLAG_NAMES = ['frequency', 'tone', 'speed'];

const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const isNum = (v, min, max) => typeof v === 'number' && Number.isFinite(v) && v >= min && v <= max;
const isInt = (v, min, max) => Number.isInteger(v) && v >= min && v <= max;

// Vérifie une commande demandée par le tableau de bord. Retourne { name, value? } ou un message
// d'erreur (string).
function validateCommand(name, value) {
  if (typeof name !== 'string' || !Object.hasOwn(COMMANDS, name)) {
    return `commande inconnue (attendu : ${COMMAND_NAMES.join(', ')})`;
  }
  const range = COMMANDS[name];
  if (range === null) {
    return { name };
  }
  if (!isInt(value, range.min, range.max)) {
    return `"value" doit être un entier de ${range.min} à ${range.max}`;
  }
  return { name, value };
}

function encodeCommand(id, command) {
  const msg = { type: 'command', id, name: command.name };
  if (command.value !== undefined) msg.value = command.value;
  return JSON.stringify(msg);
}

function parseState(m) {
  for (const [f, [min, max]] of Object.entries(NUMBER_FIELDS)) {
    if (!isNum(m[f], min, max)) return null;
  }
  for (const g of FLAG_GROUPS) {
    if (!isObj(m[g]) || !FLAG_NAMES.every((n) => typeof m[g][n] === 'boolean')) return null;
  }
  if (typeof m.solved !== 'boolean' || typeof m.paused !== 'boolean') return null;
  if (!isInt(m.volume, 0, 30) || !isInt(m.uptime_ms, 0, Number.MAX_SAFE_INTEGER)) return null;

  const radio = {};
  for (const f of Object.keys(NUMBER_FIELDS)) radio[f] = m[f];
  for (const g of FLAG_GROUPS) {
    radio[g] = {};
    for (const n of FLAG_NAMES) radio[g][n] = m[g][n];
  }
  radio.solved = m.solved;
  radio.volume = m.volume;
  radio.paused = m.paused;
  radio.uptime_ms = m.uptime_ms;
  return { type: 'state', radio };
}

function parseAck(m) {
  if (!isInt(m.id, 1, MAX_COMMAND_ID) || typeof m.ok !== 'boolean') return null;
  if (m.ok) return { type: 'ack', id: m.id, ok: true };
  if (!ACK_ERRORS.includes(m.error)) return null;
  return { type: 'ack', id: m.id, ok: false, error: m.error };
}

// Message texte de la radio -> objet validé, ou null.
function parseDeviceMessage(text) {
  let m;
  try {
    m = JSON.parse(text);
  } catch {
    return null;
  }
  if (!isObj(m)) return null;
  if (m.type === 'state') return parseState(m);
  if (m.type === 'ack') return parseAck(m);
  return null;
}

module.exports = {
  COMMANDS,
  COMMAND_NAMES,
  ACK_ERRORS,
  MAX_DEVICE_MESSAGE_BYTES,
  MAX_COMMAND_ID,
  validateCommand,
  encodeCommand,
  parseDeviceMessage,
};
