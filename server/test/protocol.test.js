const test = require('node:test');
const assert = require('node:assert');
const { validateCommand, encodeCommand, parseDeviceMessage, COMMAND_NAMES } = require('../src/protocol');
const { sampleState } = require('./helpers');

test('les 6 commandes du maître du jeu sont connues', () => {
  assert.deepStrictEqual(COMMAND_NAMES, ['new_game', 'hint', 'force_solve', 'set_volume', 'pause', 'resume']);
});

test('validateCommand accepte les commandes sans valeur et ignore une valeur en trop', () => {
  for (const name of ['new_game', 'hint', 'force_solve', 'pause', 'resume']) {
    assert.deepStrictEqual(validateCommand(name, 12), { name });
  }
});

test('validateCommand vérifie le volume (entier 0..30)', () => {
  assert.deepStrictEqual(validateCommand('set_volume', 0), { name: 'set_volume', value: 0 });
  assert.deepStrictEqual(validateCommand('set_volume', 30), { name: 'set_volume', value: 30 });
  for (const bad of [-1, 31, 12.5, '20', undefined, null]) {
    assert.strictEqual(typeof validateCommand('set_volume', bad), 'string', `valeur ${bad}`);
  }
});

test('validateCommand refuse une commande inconnue', () => {
  for (const bad of ['reset', '', undefined, 'constructor', '__proto__']) {
    assert.strictEqual(typeof validateCommand(bad), 'string', `commande ${bad}`);
  }
});

test('encodeCommand produit le message attendu par le firmware', () => {
  assert.deepStrictEqual(JSON.parse(encodeCommand(7, { name: 'hint' })), { type: 'command', id: 7, name: 'hint' });
  assert.deepStrictEqual(JSON.parse(encodeCommand(8, { name: 'set_volume', value: 20 })),
    { type: 'command', id: 8, name: 'set_volume', value: 20 });
});

test('parseDeviceMessage valide un état et ne garde que les champs connus', () => {
  const msg = parseDeviceMessage(JSON.stringify({ ...sampleState, extra: '<script>' }));
  assert.strictEqual(msg.type, 'state');
  const { type, ...expected } = sampleState;
  assert.deepStrictEqual(msg.radio, expected);
});

test('parseDeviceMessage refuse un état incomplet ou hors limites', () => {
  const bads = [
    { ...sampleState, frequency_hz: 'abc' },
    { ...sampleState, volume: 31 },
    { ...sampleState, paused: 'non' },
    { ...sampleState, locked: { frequency: true, tone: false } },
    { ...sampleState, speed: Infinity },
  ];
  for (const bad of bads) assert.strictEqual(parseDeviceMessage(JSON.stringify(bad)), null);
});

test('parseDeviceMessage valide les acks', () => {
  assert.deepStrictEqual(parseDeviceMessage('{"type":"ack","id":3,"ok":true}'), { type: 'ack', id: 3, ok: true });
  assert.deepStrictEqual(parseDeviceMessage('{"type":"ack","id":3,"ok":false,"error":"already_solved"}'),
    { type: 'ack', id: 3, ok: false, error: 'already_solved' });
  for (const bad of [
    '{"type":"ack","id":0,"ok":true}',
    '{"type":"ack","id":"3","ok":true}',
    '{"type":"ack","id":3}',
    '{"type":"ack","id":3,"ok":false,"error":"<b>x</b>"}',
  ]) {
    assert.strictEqual(parseDeviceMessage(bad), null, bad);
  }
});

test('parseDeviceMessage refuse le JSON invalide et les types inconnus', () => {
  for (const bad of ['', 'pas du json', '[]', 'null', '{"type":"command","id":1,"name":"hint"}']) {
    assert.strictEqual(parseDeviceMessage(bad), null, bad);
  }
});
