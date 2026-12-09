const test = require('node:test');
const assert = require('node:assert');
const path = require('path');
const { spawn } = require('child_process');
const { once } = require('events');
const WebSocket = require('ws');
const { config, sampleState, startServer, connectDevice, waitFor, postCommand } = require('./helpers');

// Démarre un serveur pour un test et l'arrête à la fin, même si le test échoue.
function withServer(fn, hubOptions) {
  return async () => {
    const srv = await startServer(hubOptions);
    try {
      await fn(srv);
    } finally {
      await srv.close();
    }
  };
}

const getState = async (srv) => (await fetch(`${srv.base}/api/state`)).json();

test('aucune donnée avant que la radio se connecte', withServer(async (srv) => {
  assert.deepStrictEqual(await getState(srv), { online: false, last_seen_ms_ago: null, radio: null });
}));

test('page web et santé servies', withServer(async (srv) => {
  const page = await fetch(`${srv.base}/`);
  assert.strictEqual(page.status, 200);
  assert.match(await page.text(), /Project Echo/);
  assert.deepStrictEqual(await (await fetch(`${srv.base}/api/health`)).json(), { ok: true });
}));

test("l'état envoyé par la radio est rendu par GET /api/state", withServer(async (srv) => {
  const dev = await connectDevice(srv);
  dev.send(JSON.stringify(sampleState));
  await waitFor(async () => (await getState(srv)).radio !== null);
  const body = await getState(srv);
  assert.strictEqual(body.online, true);
  const { type, ...expected } = sampleState;
  assert.deepStrictEqual(body.radio, expected);
  dev.close();
}));

test('une connexion radio sans le bon jeton est refusée', withServer(async (srv) => {
  const ws = new WebSocket(`${srv.wsBase}/device`, { headers: { Authorization: 'Bearer mauvais-jeton-xxxxxxxx' } });
  const [err] = await once(ws, 'error');
  assert.match(err.message, /401/);
}));

test('commande -> la radio reçoit un id -> son ack revient au maître du jeu', withServer(async (srv) => {
  const received = [];
  await connectDevice(srv, {
    onCommand: (msg, ws) => {
      received.push(msg);
      ws.send(JSON.stringify({ type: 'ack', id: msg.id, ok: true }));
    },
  });
  const res = await postCommand(srv, { name: 'set_volume', value: 18 });
  assert.strictEqual(res.status, 200);
  const ack = await res.json();
  assert.strictEqual(received.length, 1);
  assert.deepStrictEqual(received[0], { type: 'command', id: received[0].id, name: 'set_volume', value: 18 });
  assert.deepStrictEqual(ack, { id: received[0].id, name: 'set_volume', ok: true });
}));

test('un refus de la radio est rendu avec son code d\'erreur', withServer(async (srv) => {
  await connectDevice(srv, {
    onCommand: (msg, ws) => ws.send(JSON.stringify({ type: 'ack', id: msg.id, ok: false, error: 'already_solved' })),
  });
  const res = await postCommand(srv, { name: 'hint' });
  assert.strictEqual(res.status, 200);
  const ack = await res.json();
  assert.strictEqual(ack.ok, false);
  assert.strictEqual(ack.error, 'already_solved');
}));

test('chaque commande a son propre id, même envoyées en même temps', withServer(async (srv) => {
  // La radio répond dans le désordre : chaque ack doit retrouver sa commande.
  const queue = [];
  await connectDevice(srv, {
    onCommand: (msg, ws) => {
      queue.push(msg);
      if (queue.length === 2) {
        for (const m of queue.reverse()) ws.send(JSON.stringify({ type: 'ack', id: m.id, ok: true }));
      }
    },
  });
  const [a, b] = await Promise.all([postCommand(srv, { name: 'pause' }), postCommand(srv, { name: 'resume' })]);
  const [ackA, ackB] = [await a.json(), await b.json()];
  assert.strictEqual(ackA.name, 'pause');
  assert.strictEqual(ackB.name, 'resume');
  assert.notStrictEqual(ackA.id, ackB.id);
}));

test('sans ack : "pas de réponse" (504) après le délai', withServer(async (srv) => {
  await connectDevice(srv, { onCommand: () => {} });
  const start = Date.now();
  const res = await postCommand(srv, { name: 'new_game' });
  assert.strictEqual(res.status, 504);
  assert.strictEqual((await res.json()).code, 'timeout');
  assert.ok(Date.now() - start >= 250);
}, { ackTimeoutMs: 300 }));

test('radio hors ligne : 503 tout de suite', withServer(async (srv) => {
  const res = await postCommand(srv, { name: 'hint' });
  assert.strictEqual(res.status, 503);
  assert.strictEqual((await res.json()).code, 'offline');
}));

test('commande invalide : 400, rien n\'est envoyé à la radio', withServer(async (srv) => {
  let count = 0;
  await connectDevice(srv, { onCommand: () => count++ });
  for (const body of [{ name: 'reset' }, { name: 'set_volume', value: 99 }, { name: 'set_volume' }]) {
    assert.strictEqual((await postCommand(srv, body)).status, 400, JSON.stringify(body));
  }
  assert.strictEqual(count, 0);
}));

test('commande sans le jeton du maître du jeu : 401', withServer(async (srv) => {
  await connectDevice(srv);
  assert.strictEqual((await postCommand(srv, { name: 'force_solve' }, 'mauvais')).status, 401);
  assert.strictEqual((await postCommand(srv, { name: 'force_solve' }, config.deviceToken)).status, 401);
}));

test('la radio qui se tait passe hors ligne', withServer(async (srv) => {
  await connectDevice(srv);
  assert.strictEqual((await getState(srv)).online, true);
  await waitFor(async () => (await getState(srv)).online === false);
}, { deviceSilenceMs: 200 }));

test('la radio qui se déconnecte en pleine commande donne 503', withServer(async (srv) => {
  await connectDevice(srv, { onCommand: (msg, ws) => ws.close() });
  const res = await postCommand(srv, { name: 'hint' });
  assert.strictEqual(res.status, 503);
}));

test('le tableau de bord reçoit en direct : en ligne, état, commande, ack', withServer(async (srv) => {
  const dash = new WebSocket(`${srv.wsBase}/ws`);
  const msgs = [];
  dash.on('message', (d) => msgs.push(JSON.parse(d.toString())));
  await once(dash, 'open');
  await waitFor(() => msgs.some((m) => m.type === 'snapshot'));

  const dev = await connectDevice(srv, {
    onCommand: (msg, ws) => ws.send(JSON.stringify({ type: 'ack', id: msg.id, ok: true })),
  });
  dev.send(JSON.stringify(sampleState));
  await postCommand(srv, { name: 'hint' });
  await waitFor(() => msgs.some((m) => m.type === 'ack'));

  const types = msgs.map((m) => m.type);
  assert.deepStrictEqual(msgs.find((m) => m.type === 'device'), { type: 'device', online: true });
  assert.ok(types.includes('state'));
  assert.ok(types.indexOf('command') < types.indexOf('ack'));
  dash.close();
}));

test("un tableau de bord d'un autre site est refusé", withServer(async (srv) => {
  const ws = new WebSocket(`${srv.wsBase}/ws`, { headers: { Origin: 'http://pirate.example' } });
  const [err] = await once(ws, 'error');
  assert.match(err.message, /403/);
}));

test('simulate-device.js parle le même protocole (bout en bout)', withServer(async (srv) => {
  const sim = spawn(process.execPath, [path.join(__dirname, '..', 'tools', 'simulate-device.js'), `${srv.wsBase}/device`], {
    env: { ...process.env, DEVICE_TOKEN: config.deviceToken, ADMIN_TOKEN: config.adminToken, PORT: '0' },
    stdio: 'ignore',
  });
  try {
    await waitFor(async () => (await getState(srv)).radio !== null, 5000);

    const ackVolume = await (await postCommand(srv, { name: 'set_volume', value: 12 })).json();
    assert.strictEqual(ackVolume.ok, true);
    await waitFor(async () => (await getState(srv)).radio.volume === 12);

    assert.strictEqual((await (await postCommand(srv, { name: 'pause' })).json()).ok, true);
    await waitFor(async () => (await getState(srv)).radio.paused === true);

    assert.strictEqual((await (await postCommand(srv, { name: 'force_solve' })).json()).ok, true);
    await waitFor(async () => (await getState(srv)).radio.solved === true);
    const again = await (await postCommand(srv, { name: 'hint' })).json();
    assert.deepStrictEqual([again.ok, again.error], [false, 'already_solved']);

    assert.strictEqual((await (await postCommand(srv, { name: 'new_game' })).json()).ok, true);
    await waitFor(async () => (await getState(srv)).radio.solved === false);
  } finally {
    sim.kill();
  }
}));
