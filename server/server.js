/**
 * Service de fréquence de la radio Project Echo.
 *
 * L'ESP32 envoie son état (POST /api/frequency) toutes les ~500 ms. On garde le dernier reçu en
 * mémoire et on le rend disponible :
 *   GET  /api/frequency   -> dernier état + "online" (reçu il y a moins de 3 s)
 *   GET  /api/health      -> pour vérifier que le service tourne
 *   GET  /                -> page web qui affiche la fréquence en direct
 *   GET  /?gm=1           -> même page, avec les réponses (vue du maître du jeu)
 *
 * Lancer :  cd server && npm install && npm start
 * Port : variable d'environnement PORT (3000 par défaut).
 */
const express = require('express');
const os = require('os');
const path = require('path');

const ONLINE_TIMEOUT_MS = 3000;

let latest = null;      // dernier état reçu de la radio
let receivedAt = null;  // Date.now() de la réception

const NUMBER_FIELDS = [
  'frequency_hz', 'target_frequency_hz', 'frequency_min_hz', 'frequency_max_hz',
  'tone_db', 'target_tone_db', 'speed', 'target_speed',
];
const FLAG_GROUPS = ['locked', 'on_target'];
const FLAG_NAMES = ['frequency', 'tone', 'speed'];

// Vérifie le JSON envoyé par l'ESP32. Retourne un message d'erreur, ou null si c'est bon.
function validate(body) {
  if (!body || typeof body !== 'object') return 'corps JSON manquant';
  for (const f of NUMBER_FIELDS) {
    if (typeof body[f] !== 'number' || !Number.isFinite(body[f])) return `champ "${f}" invalide`;
  }
  for (const g of FLAG_GROUPS) {
    if (!body[g] || typeof body[g] !== 'object') return `champ "${g}" invalide`;
    for (const n of FLAG_NAMES) {
      if (typeof body[g][n] !== 'boolean') return `champ "${g}.${n}" invalide`;
    }
  }
  if (typeof body.solved !== 'boolean') return 'champ "solved" invalide';
  return null;
}

function pick(body) {
  const out = {};
  for (const f of NUMBER_FIELDS) out[f] = body[f];
  for (const g of FLAG_GROUPS) {
    out[g] = {};
    for (const n of FLAG_NAMES) out[g][n] = body[g][n];
  }
  out.solved = body.solved;
  if (typeof body.uptime_ms === 'number') out.uptime_ms = body.uptime_ms;
  return out;
}

function createApp() {
  const app = express();
  app.use(express.json({ limit: '4kb' }));

  app.post('/api/frequency', (req, res) => {
    const error = validate(req.body);
    if (error) return res.status(400).json({ error });
    const wasSolved = latest?.solved;
    latest = pick(req.body);
    receivedAt = Date.now();
    if (latest.solved && !wasSolved) console.log('[radio] Enigme resolue !');
    res.status(204).end();
  });

  app.get('/api/frequency', (req, res) => {
    if (!latest) {
      return res.json({ online: false, last_seen_ms_ago: null, radio: null });
    }
    const ago = Date.now() - receivedAt;
    res.json({ online: ago < ONLINE_TIMEOUT_MS, last_seen_ms_ago: ago, radio: latest });
  });

  app.get('/api/health', (req, res) => res.json({ ok: true }));

  app.use(express.static(path.join(__dirname, 'public')));
  return app;
}

function lanAddresses() {
  return Object.values(os.networkInterfaces())
    .flat()
    .filter((a) => a && a.family === 'IPv4' && !a.internal)
    .map((a) => a.address);
}

if (require.main === module) {
  const port = Number(process.env.PORT) || 3000;
  createApp().listen(port, '0.0.0.0', () => {
    console.log(`Service de frequence Project Echo sur le port ${port}`);
    console.log(`  Page web : http://localhost:${port}/  (maitre du jeu : /?gm=1)`);
    const ips = lanAddresses();
    if (ips.length) {
      console.log('  URL a mettre dans main/secrets.h (ECHO_SERVER_URL) :');
      for (const ip of ips) console.log(`    http://${ip}:${port}/api/frequency`);
    }
  });
}

module.exports = { createApp, validate };
