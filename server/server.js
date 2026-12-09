/**
 * Serveur de la radio Project Echo : tableau de bord web + lien WebSocket bidirectionnel avec
 * l'ESP32 (voir src/app.js et le protocole dans le README).
 *
 *   GET  /           page web qui affiche l'état en direct
 *   GET  /?gm=1      vue du maître du jeu : réponses + boutons de commande
 *
 * Lancer :  cd server && npm install && npm start
 * Configuration : server/.env (PORT, HOST, DEVICE_TOKEN, ADMIN_TOKEN), créé au premier démarrage.
 */
const os = require('os');
const { loadConfig } = require('./src/config');
const { createServer } = require('./src/app');

function lanAddresses() {
  return Object.values(os.networkInterfaces())
    .flat()
    .filter((a) => a && a.family === 'IPv4' && !a.internal)
    .map((a) => a.address);
}

async function main() {
  const config = loadConfig();
  const srv = createServer(config);
  const port = await srv.listen();
  console.log(`Serveur Project Echo sur le port ${port}`);
  console.log(`  Page web : http://localhost:${port}/  (maitre du jeu : /?gm=1, jeton ADMIN_TOKEN de server/.env)`);
  const ips = lanAddresses();
  if (ips.length) {
    console.log('  Adresse a mettre dans main/secrets.h (ECHO_SERVER_WS_URI) :');
    for (const ip of ips) console.log(`    ws://${ip}:${port}/device`);
  }
  process.on('SIGINT', async () => {
    await srv.close();
    process.exit(0);
  });
}

if (require.main === module) {
  main().catch((err) => {
    console.error(err.message);
    process.exit(1);
  });
}
