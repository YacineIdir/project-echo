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

const getState = async (srv, token) =>
  (await fetch(`${srv.base}/api/state`, token ? { headers: { Authorization: `Bearer ${token}` } } : {})).json();
const ANSWERS = ['target_frequency_hz', 'target_tone_db', 'target_speed'];

// Ouvre un tableau de bord ; avec un jeton, il s'authentifie comme maître du jeu.
async function openDashboard(srv, token) {
  const dash = new WebSocket(`${srv.wsBase}/ws`);
  const closed = once(dash, 'close'); // écouté dès le début : la fermeture peut être très rapide
  closed.catch(() => {});
  const msgs = [];
  dash.on('message', (d) => msgs.push(JSON.parse(d.toString())));
  await once(dash, 'open');
  await waitFor(() => msgs.some((m) => m.type === 'snapshot'));
  if (token) {
    dash.send(JSON.stringify({ type: 'auth', token }));
    await waitFor(() => msgs.some((m) => m.type === 'auth'));
  }
  return { dash, msgs, closed };
}

test('aucune donnée avant que la radio se connecte', withServer(async (srv) => {
  assert.deepStrictEqual(await getState(srv), { online: false, last_seen_ms_ago: null, radio: null });
}));

test('page web et santé servies', withServer(async (srv) => {
  const page = await fetch(`${srv.base}/`);
  assert.strictEqual(page.status, 200);
  assert.match(await page.text(), /Project Echo/);
  assert.deepStrictEqual(await (await fetch(`${srv.base}/api/health`)).json(), { ok: true });
}));

test("l'état envoyé par la radio est rendu par GET /api/state (réponses avec le jeton seulement)", withServer(async (srv) => {
  const dev = await connectDevice(srv);
  dev.send(JSON.stringify(sampleState));
  await waitFor(async () => (await getState(srv)).radio !== null);
  const { type, ...expected } = sampleState;

  const gm = await getState(srv, config.adminToken);
  assert.strictEqual(gm.online, true);
  assert.deepStrictEqual(gm.radio, expected);

  const pub = await getState(srv);
  for (const f of ANSWERS) assert.ok(!(f in pub.radio), `${f} ne doit pas être public`);
  assert.strictEqual(pub.radio.frequency_hz, sampleState.frequency_hz);
  const wrong = await getState(srv, 'mauvais-jeton');
  assert.ok(!ANSWERS.some((f) => f in wrong.radio));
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

test('le maître du jeu reçoit en direct : en ligne, état complet, commande, ack', withServer(async (srv) => {
  const { dash, msgs } = await openDashboard(srv, config.adminToken);
  assert.deepStrictEqual(msgs.find((m) => m.type === 'auth'), { type: 'auth', ok: true });

  const dev = await connectDevice(srv, {
    onCommand: (msg, ws) => ws.send(JSON.stringify({ type: 'ack', id: msg.id, ok: true })),
  });
  dev.send(JSON.stringify(sampleState));
  await postCommand(srv, { name: 'hint' });
  await waitFor(() => msgs.some((m) => m.type === 'ack') && msgs.some((m) => m.type === 'state'));

  const types = msgs.map((m) => m.type);
  assert.deepStrictEqual(msgs.find((m) => m.type === 'device'), { type: 'device', online: true });
  assert.strictEqual(msgs.find((m) => m.type === 'state').radio.target_frequency_hz, sampleState.target_frequency_hz);
  assert.ok(types.indexOf('command') < types.indexOf('ack'));
  dash.close();
}));

test('une page de joueur ne reçoit ni les réponses, ni les commandes, ni les acks', withServer(async (srv) => {
  const { dash, msgs } = await openDashboard(srv);
  const dev = await connectDevice(srv, {
    onCommand: (msg, ws) => ws.send(JSON.stringify({ type: 'ack', id: msg.id, ok: true })),
  });
  dev.send(JSON.stringify(sampleState));
  await postCommand(srv, { name: 'hint' });
  await waitFor(() => msgs.some((m) => m.type === 'state'));
  await new Promise((r) => setTimeout(r, 50));

  const state = msgs.find((m) => m.type === 'state');
  for (const f of ANSWERS) assert.ok(!(f in state.radio), `${f} ne doit pas être envoyé aux joueurs`);
  assert.ok(!msgs.some((m) => m.type === 'command' || m.type === 'ack'));
  dash.close();
}));

test('un mauvais jeton sur le flux du tableau de bord ferme la connexion', withServer(async (srv) => {
  const { msgs, closed } = await openDashboard(srv, 'pas-le-bon-jeton');
  assert.deepStrictEqual(msgs.find((m) => m.type === 'auth'), { type: 'auth', ok: false });
  const [code] = await closed;
  assert.strictEqual(code, 1008);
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
    // L'état public de la vraie partie ne contient pas les réponses non plus.
    const pub = await getState(srv);
    assert.ok(!ANSWERS.some((f) => f in pub.radio));
  } finally {
    sim.kill();
  }
}));
