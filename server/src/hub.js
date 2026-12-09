/**
 * Le cœur du serveur : tient la connexion WebSocket de la radio, garde son dernier état, envoie
 * les commandes du maître du jeu et attend leur accusé de réception (ack), puis diffuse tout ça aux
 * tableaux de bord ouverts.
 */
const { encodeCommand, parseDeviceMessage, validateCommand, MAX_COMMAND_ID } = require('./protocol');

const DEFAULTS = {
  ackTimeoutMs: 3000,      // au-delà : "pas de réponse"
  deviceSilenceMs: 3000,   // la radio envoie son état toutes les 500 ms : 3 s sans rien = hors ligne
  maxInvalidMessages: 20,  // au-delà, la radio (ou un imposteur) est déconnectée
};

class CommandError extends Error {
  constructor(code, message) {
    super(message);
    this.code = code; // 'invalid' | 'offline' | 'timeout'
  }
}

class Hub {
  #opts;
  #device = null;
  #watchdog = null;
  #invalid = 0;
  #radio = null;       // dernier état reçu
  #receivedAt = null;  // Date.now() de sa réception
  #pending = new Map(); // id -> { command, resolve, reject, timer }
  #nextId = 1;
  #dashboards = new Set();

  constructor(opts = {}) {
    this.#opts = { ...DEFAULTS, ...opts };
  }

  // --- Radio ---

  attachDevice(ws) {
    if (this.#device) {
      // Une seule radio : la nouvelle connexion (après un redémarrage, par ex.) remplace l'ancienne.
      this.#device.close(4000, 'remplacée par une nouvelle connexion');
      this.#detachDevice(this.#device);
    }
    this.#device = ws;
    this.#invalid = 0;
    this.#armWatchdog(ws);
    this.#broadcast(this.#deviceStatus());

    ws.on('message', (data, isBinary) => {
      if (ws !== this.#device) return;
      this.#armWatchdog(ws);
      const msg = isBinary ? null : parseDeviceMessage(data.toString('utf8'));
      if (!msg) {
        if (++this.#invalid > this.#opts.maxInvalidMessages) ws.close(1008, 'trop de messages invalides');
        return;
      }
      if (msg.type === 'state') this.#onState(msg.radio);
      else this.#onAck(msg);
    });
    ws.on('close', () => this.#detachDevice(ws));
    ws.on('error', () => ws.terminate());
  }

  #armWatchdog(ws) {
    clearTimeout(this.#watchdog);
    this.#watchdog = setTimeout(() => ws.terminate(), this.#opts.deviceSilenceMs);
    this.#watchdog.unref();
  }

  #detachDevice(ws) {
    if (ws !== this.#device) return;
    clearTimeout(this.#watchdog);
    this.#device = null;
    for (const [id, p] of this.#pending) {
      clearTimeout(p.timer);
      this.#pending.delete(id);
      p.reject(new CommandError('offline', "La radio s'est déconnectée avant de répondre"));
    }
    console.log('[radio] hors ligne');
    this.#broadcast(this.#deviceStatus());
  }

  #onState(radio) {
    const wasSolved = this.#radio?.solved;
    this.#radio = radio;
    this.#receivedAt = Date.now();
    if (radio.solved && !wasSolved) console.log('[radio] Enigme resolue !');
    this.#broadcast({ type: 'state', radio });
  }

  #onAck(ack) {
    const p = this.#pending.get(ack.id);
    if (!p) return; // ack en retard (déjà compté comme "pas de réponse") ou inconnu
    clearTimeout(p.timer);
    this.#pending.delete(ack.id);
    const result = { id: ack.id, name: p.command.name, ok: ack.ok };
    if (!ack.ok) result.error = ack.error;
    this.#broadcast({ type: 'ack', ...result });
    p.resolve(result);
  }

  // Envoie une commande ; la promesse est résolue par l'ack de la radio (ok ou erreur), ou rejetée
  // avec une CommandError ('invalid', 'offline', 'timeout').
  sendCommand(name, value) {
    const command = validateCommand(name, value);
    if (typeof command === 'string') {
      return Promise.reject(new CommandError('invalid', command));
    }
    const device = this.#device;
    if (!device || device.readyState !== device.OPEN) {
      return Promise.reject(new CommandError('offline', "La radio n'est pas connectée"));
    }
    const id = this.#nextId;
    this.#nextId = this.#nextId >= MAX_COMMAND_ID ? 1 : this.#nextId + 1;
    console.log(`[commande] #${id} ${command.name}${command.value !== undefined ? ` ${command.value}` : ''}`);
    this.#broadcast({ type: 'command', id, ...command });

    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.#pending.delete(id);
        this.#broadcast({ type: 'ack', id, name: command.name, ok: false, error: 'no_response' });
        reject(new CommandError('timeout', 'Pas de réponse de la radio'));
      }, this.#opts.ackTimeoutMs);
      this.#pending.set(id, { command, resolve, reject, timer });
      device.send(encodeCommand(id, command));
    });
  }

  // --- Tableaux de bord (lecture seule : les commandes passent par l'API REST) ---

  attachDashboard(ws) {
    this.#dashboards.add(ws);
    ws.send(JSON.stringify({ type: 'snapshot', ...this.snapshot() }));
    ws.on('message', () => ws.close(1008, 'lecture seule'));
    ws.on('close', () => this.#dashboards.delete(ws));
    ws.on('error', () => ws.terminate());
  }

  #broadcast(msg) {
    const text = JSON.stringify(msg);
    for (const dash of this.#dashboards) {
      if (dash.readyState === dash.OPEN) dash.send(text);
    }
  }

  #deviceStatus() {
    return { type: 'device', online: this.#device !== null };
  }

  // Même forme que l'ancien GET /api/frequency, pour l'API REST.
  snapshot() {
    return {
      online: this.#device !== null,
      last_seen_ms_ago: this.#receivedAt === null ? null : Date.now() - this.#receivedAt,
      radio: this.#radio,
    };
  }

  close() {
    clearTimeout(this.#watchdog);
    this.#device?.terminate();
    for (const dash of this.#dashboards) dash.terminate();
  }
}

module.exports = { Hub, CommandError };
