const test = require('node:test');
const assert = require('node:assert');
const { createApp } = require('./server');

const sample = {
  frequency_hz: 3312.4, target_frequency_hz: 3420.1, frequency_min_hz: 2800, frequency_max_hz: 3800,
  tone_db: -3.2, target_tone_db: 8.5, speed: 1.02, target_speed: 0.74,
  locked: { frequency: true, tone: false, speed: false },
  on_target: { frequency: true, tone: false, speed: false },
  solved: false, uptime_ms: 12345,
};

async function withServer(fn) {
  const server = createApp().listen(0);
  await new Promise((r) => server.once('listening', r));
  const base = `http://127.0.0.1:${server.address().port}`;
  try { await fn(base); } finally { server.close(); }
}

test('aucune donnee avant le premier envoi', () => withServer(async (base) => {
  const body = await (await fetch(`${base}/api/frequency`)).json();
  assert.deepStrictEqual(body, { online: false, last_seen_ms_ago: null, radio: null });
}));

test('POST puis GET rend le dernier etat', () => withServer(async (base) => {
  const post = await fetch(`${base}/api/frequency`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(sample),
  });
  assert.strictEqual(post.status, 204);
  const body = await (await fetch(`${base}/api/frequency`)).json();
  assert.strictEqual(body.online, true);
  assert.deepStrictEqual(body.radio, sample);
}));

test('POST invalide refuse', () => withServer(async (base) => {
  const res = await fetch(`${base}/api/frequency`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ ...sample, frequency_hz: 'abc' }),
  });
  assert.strictEqual(res.status, 400);
}));

test('page web servie', () => withServer(async (base) => {
  const res = await fetch(`${base}/`);
  assert.strictEqual(res.status, 200);
  assert.match(await res.text(), /Project Echo/);
}));
