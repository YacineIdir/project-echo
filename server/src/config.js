/**
 * Configuration du serveur, lue dans server/.env (ignoré par git).
 * Si le fichier ou un jeton manque, on le complète avec des jetons aléatoires au démarrage.
 */
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const ENV_PATH = path.join(__dirname, '..', '.env');
const MIN_TOKEN_LENGTH = 16;

const newToken = () => crypto.randomBytes(24).toString('base64url');

function ensureEnvFile() {
  const text = fs.existsSync(ENV_PATH) ? fs.readFileSync(ENV_PATH, 'utf8') : '';
  // Une valeur déjà fournie par l'environnement (tests, CI) n'a pas besoin d'être écrite.
  const has = (name) => Boolean(process.env[name]) || new RegExp(`^${name}=.`, 'm').test(text);
  const missing = [];
  if (!has('PORT')) missing.push('PORT=3000');
  if (!has('DEVICE_TOKEN')) missing.push(`DEVICE_TOKEN=${newToken()}`);
  if (!has('ADMIN_TOKEN')) missing.push(`ADMIN_TOKEN=${newToken()}`);
  if (missing.length === 0) return;
  const sep = text.length > 0 && !text.endsWith('\n') ? '\n' : '';
  fs.writeFileSync(ENV_PATH, text + sep + missing.join('\n') + '\n', { mode: 0o600 });
  console.log(`[config] ${ENV_PATH} complété (${missing.map((l) => l.split('=')[0]).join(', ')}).`);
  console.log('[config] Recopier DEVICE_TOKEN dans main/secrets.h (ECHO_DEVICE_TOKEN).');
}

function loadConfig() {
  ensureEnvFile();
  process.loadEnvFile(ENV_PATH); // ne remplace pas les variables déjà définies dans l'environnement
  const config = {
    port: Number(process.env.PORT ?? 3000),
    host: process.env.HOST || '0.0.0.0',
    deviceToken: process.env.DEVICE_TOKEN ?? '',
    adminToken: process.env.ADMIN_TOKEN ?? '',
  };
  for (const name of ['deviceToken', 'adminToken']) {
    if (config[name].length < MIN_TOKEN_LENGTH) {
      throw new Error(`${name} trop court (min ${MIN_TOKEN_LENGTH} caractères) dans server/.env`);
    }
  }
  if (config.deviceToken === config.adminToken) {
    throw new Error('DEVICE_TOKEN et ADMIN_TOKEN doivent être différents');
  }
  if (!Number.isInteger(config.port) || config.port < 0 || config.port > 65535) {
    throw new Error('PORT invalide dans server/.env');
  }
  return config;
}

module.exports = { loadConfig };
