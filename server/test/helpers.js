// Outils partagés par les tests : un serveur sur un port libre et une fausse radio minimale.
const WebSocket = require('ws');
const { once } = require('events');
const { createServer } = require('../src/app');

const config = {
  port: 0,
  host: '127.0.0.1',
  deviceToken: 'jeton-de-la-radio-pour-les-tests',
  adminToken: 'jeton-du-maitre-du-jeu-pour-tests',
};

const sampleState = {
  type: 'state',
  frequency_hz: 3312.4, target_frequency_hz: 3420.1, frequency_min_hz: 2800, frequency_max_hz: 3800,
  tone_db: -3.2, target_tone_db: 8.5, speed: 1.02, target_speed: 0.74,
  locked: { frequency: true, tone: false, speed: false },
  on_target: { frequency: true, tone: false, speed: false },
  solved: false, volume: 30, paused: false, uptime_ms: 12345,
};

async function startServer(hubOptions) {
  const srv = createServer(config, hubOptions);
  const port = await srv.listen(0, '127.0.0.1');
  return { ...srv, base: `http://127.0.0.1:${port}`, wsBase: `ws://127.0.0.1:${port}` };
}

// Ouvre une connexion "radio". onCommand(msg, ws) décide de la réponse.
async function connectDevice(srv, { token = config.deviceToken, onCommand } = {}) {
  const ws = new WebSocket(`${srv.wsBase}/device`, { headers: { Authorization: `Bearer ${token}` } });
  ws.on('message', (data) => {
    const msg = JSON.parse(data.toString());
    if (msg.type === 'command' && onCommand) onCommand(msg, ws);
  });
  await once(ws, 'open');
  return ws;
}

// Attend que la condition devienne vraie (petites boucles de 20 ms, 2 s max).
async function waitFor(cond, timeoutMs = 2000) {
  const start = Date.now();
  while (!(await cond())) {
    if (Date.now() - start > timeoutMs) throw new Error('condition jamais remplie');
    await new Promise((r) => setTimeout(r, 20));
  }
}

function postCommand(srv, body, token = config.adminToken) {
  return fetch(`${srv.base}/api/command`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', Authorization: `Bearer ${token}` },
    body: JSON.stringify(body),
  });
}

module.exports = { config, sampleState, startServer, connectDevice, waitFor, postCommand };
