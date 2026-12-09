/**
 * Serveur HTTP : Express pour la page web et l'API REST, et deux points d'entrée WebSocket sur le
 * même port :
 *   /device  la radio (jeton DEVICE_TOKEN)   -> envoie son état, reçoit les commandes, répond par un ack
 *   /ws      les tableaux de bord (lecture seule) -> reçoivent l'état en direct ; après
 *            {"type":"auth","token":ADMIN_TOKEN}, aussi les réponses, les commandes et les acks
 *
 * API REST :
 *   GET  /api/state     dernier état + "online" (les réponses seulement avec le jeton ADMIN_TOKEN)
 *   GET  /api/health    { ok: true }
 *   POST /api/command   { name, value? } avec "Authorization: Bearer ADMIN_TOKEN" -> ack de la radio
 */
const http = require('http');
const path = require('path');
const crypto = require('crypto');
const express = require('express');
const { WebSocketServer } = require('ws');
const { Hub, CommandError } = require('./hub');
const { MAX_DEVICE_MESSAGE_BYTES } = require('./protocol');

// Comparaison en temps constant (sur les empreintes, pour avoir deux tampons de même taille).
function sameToken(given, expected) {
  const hash = (s) => crypto.createHash('sha256').update(String(s)).digest();
  return crypto.timingSafeEqual(hash(given), hash(expected));
}

function bearerToken(req) {
  const match = /^Bearer (.+)$/.exec(req.headers.authorization ?? '');
  return match ? match[1] : '';
}

// Au plus "max" essais par adresse IP et par fenêtre (contre les essais de jeton à la chaîne).
function createLimiter(max, windowMs) {
  const hits = new Map();
  return (key) => {
    const now = Date.now();
    const recent = (hits.get(key) ?? []).filter((t) => now - t < windowMs);
    const allowed = recent.length < max;
    if (allowed) recent.push(now);
    hits.set(key, recent);
    if (hits.size > 1000) hits.clear();
    return allowed;
  };
}

const COMMAND_ERROR_STATUS = { invalid: 400, offline: 503, timeout: 504 };

function createServer(config, hubOptions = {}) {
  const hub = new Hub(hubOptions);
  const authFailures = createLimiter(10, 60_000);

  const app = express();
  app.disable('x-powered-by');
  app.use(express.json({ limit: '1kb' }));

  app.get('/api/state', (req, res) => {
    const token = bearerToken(req);
    res.json(hub.snapshot({ gm: token !== '' && sameToken(token, config.adminToken) }));
  });
  app.get('/api/health', (req, res) => res.json({ ok: true }));

  app.post('/api/command', async (req, res) => {
    if (!sameToken(bearerToken(req), config.adminToken)) {
      if (!authFailures(req.ip)) return res.status(429).json({ error: "Trop d'essais, réessayer dans une minute" });
      return res.status(401).json({ error: 'Jeton du maître du jeu invalide' });
    }
    try {
      // L'ack (ok ou refus de la radio) est une vraie réponse : 200 dans les deux cas.
      res.json(await hub.sendCommand(req.body?.name, req.body?.value));
    } catch (err) {
      if (!(err instanceof CommandError)) throw err;
      res.status(COMMAND_ERROR_STATUS[err.code]).json({ error: err.message, code: err.code });
    }
  });

  app.use(express.static(path.join(__dirname, '..', 'public')));

  // JSON mal formé, corps trop long...
  app.use((err, req, res, next) => {
    if (res.headersSent) return next(err);
    const status = err.status ?? err.statusCode ?? 500;
    if (status >= 500) console.error('[api]', err);
    res.status(status).json({ error: status >= 500 ? 'Erreur interne' : 'Requête invalide' });
  });

  const server = http.createServer(app);
  const deviceWss = new WebSocketServer({ noServer: true, maxPayload: MAX_DEVICE_MESSAGE_BYTES });
  const dashboardWss = new WebSocketServer({ noServer: true, maxPayload: 256 });

  const refuse = (socket, status) => {
    socket.write(`HTTP/1.1 ${status}\r\nConnection: close\r\n\r\n`);
    socket.destroy();
  };

  server.on('upgrade', (req, socket, head) => {
    const { pathname } = new URL(req.url, 'http://localhost');
    const ip = req.socket.remoteAddress ?? '?';

    if (pathname === '/device') {
      if (!sameToken(bearerToken(req), config.deviceToken)) {
        console.warn(`[radio] connexion refusée (jeton invalide) depuis ${ip}`);
        return refuse(socket, authFailures(ip) ? '401 Unauthorized' : '429 Too Many Requests');
      }
      return deviceWss.handleUpgrade(req, socket, head, (ws) => {
        console.log(`[radio] en ligne (${ip})`);
        hub.attachDevice(ws);
      });
    }
    if (pathname === '/ws') {
      // Un navigateur envoie toujours Origin : on refuse les pages d'un autre site.
      const origin = req.headers.origin;
      if (origin) {
        let host = null;
        try {
          host = new URL(origin).host;
        } catch {
          // Origin illisible -> refusé ci-dessous
        }
        if (host !== req.headers.host) return refuse(socket, '403 Forbidden');
      }
      return dashboardWss.handleUpgrade(req, socket, head, (ws) =>
        hub.attachDashboard(ws, (token) => {
          if (sameToken(token, config.adminToken)) return true;
          authFailures(ip);
          return false;
        }),
      );
    }
    return refuse(socket, '404 Not Found');
  });

  return {
    app,
    hub,
    server,
    listen: (port = config.port, host = config.host) =>
      new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(port, host, () => resolve(server.address().port));
      }),
    close: () =>
      new Promise((resolve) => {
        hub.close();
        server.close(() => resolve());
        server.closeAllConnections();
      }),
  };
}

module.exports = { createServer };
