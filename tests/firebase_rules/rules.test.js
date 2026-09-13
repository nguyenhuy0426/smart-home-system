const fs = require('fs');
const { initializeTestEnvironment } = require('@firebase/rules-unit-testing');
const { ref, set, update, get } = require('firebase/database');

const OWNER = 'ownerUid001';
const GATEWAY = 'gatewayUid002';      // AOSP gateway signs in as an ordinary user
const OUTSIDER = 'outsiderUid003';
const HOME = 'home_MabcDEF12345';
const ROOM = 'room_9f2c4a1b7d';
const CODE = 'AB3D5F7H';

// Exact payload HomeManagementRepository.createHome() sends (members = bare string).
const mobileHome = {
  name: 'Penthouse', owner: OWNER, members: { [OWNER]: 'admin' }, rooms: {},
};
// Exact payload Repositories.kt createHome() sends (members = map).
const aospHome = {
  homeId: HOME, name: 'Penthouse', displayName: 'Penthouse', type: 'apartment',
  address: '', owner: OWNER, ownerUid: OWNER, createdAtEpochMs: 1756000000000,
  members: { [OWNER]: { role: 'device_admin', r: 'admin' } },
};
const provisionRequest = {
  status: 'pending', qrPayload: 'SH1:RFID:node01:MFRGGZDF', ssid: 'PenthouseWifi',
  password: 'redacted-in-test', roomId: ROOM, requestedBy: OWNER, createdAtEpochMs: 1756000000001,
};

async function probe(fn) {
  try { await fn(); return 'ALLOW'; }
  catch (e) { return /permission|PERMISSION_DENIED/i.test(String(e.message)) ? 'DENY' : 'ERR:' + e.message; }
}

// Seeded state used by every scenario that is not itself the home-creation test.
async function seed(env) {
  await env.withSecurityRulesDisabled(async (ctx) => {
    const db = ctx.database();
    await update(ref(db), {
      [`homes/${HOME}`]: { ...aospHome,
        members: { [OWNER]: { role: 'device_admin', r: 'admin' }, [GATEWAY]: { r: 'member' } },
        rooms: { [ROOM]: 'Living Room' } },
      [`userHomes/${OWNER}/${HOME}`]: 'Penthouse',
      [`homeInvites/${CODE}`]: { h: HOME, r: 'home_member', e: 1900000000000, n: 'Penthouse' },
    });
  });
}

async function run(rulesPath, projectId) {
  const env = await initializeTestEnvironment({
    projectId,
    database: { rules: fs.readFileSync(rulesPath, 'utf8'), host: '127.0.0.1', port: 9000 },
  });
  const owner = env.authenticatedContext(OWNER).database();
  const gw = env.authenticatedContext(GATEWAY).database();
  const out = env.authenticatedContext(OUTSIDER).database();
  const results = [];
  const check = async (name, expected, fn) => results.push({ name, expected, actual: await probe(fn) });

  // --- the two bugs the user reported ---
  await env.clearDatabase();
  await check('createHome (mobile, multi-path)', 'ALLOW', () => update(ref(owner), {
    [`homes/${HOME}`]: mobileHome, [`userHomes/${OWNER}/${HOME}`]: 'Penthouse' }));
  await env.clearDatabase();
  await check('createHome (AOSP, multi-path)', 'ALLOW', () => update(ref(owner), {
    [`homes/${HOME}`]: aospHome, [`userHomes/${OWNER}/${HOME}`]: 'Penthouse' }));

  await env.clearDatabase(); await seed(env);
  await check('read userHomes/<self>', 'ALLOW', () => get(ref(owner, `userHomes/${OWNER}`)));
  await check('read homes/<home> as member', 'ALLOW', () => get(ref(owner, `homes/${HOME}`)));
  await check('create room', 'ALLOW', () => set(ref(owner, `homes/${HOME}/rooms/room_new01`), 'Bedroom'));
  await check('write provisionRequest (QR submit)', 'ALLOW', () => set(ref(owner, `homes/${HOME}/provisionRequests/req_1`), provisionRequest));
  await check('gateway claims provisionRequest', 'ALLOW', () => update(ref(gw, `homes/${HOME}/provisionRequests/req_1`), { status: 'processing', password: null }));
  await check('create node', 'ALLOW', () => set(ref(owner, `homes/${HOME}/nodes/node_01`), { nodeId: 'node_01', label: 'Lamp', nodeType: 'light', roomId: ROOM, status: 'unpaired', provisioned: false, schemaVersion: 1 }));
  await check('create commandRequest', 'ALLOW', () => set(ref(owner, `homes/${HOME}/commandRequests/cmd_1`), { requestId: 'cmd_1', requestedBy: OWNER, homeId: HOME, nodeId: 'node_01', action: 'toggle', createdAtEpochMs: 1756000000002, status: 'pending' }));
  await check('save roomCamera', 'ALLOW', () => set(ref(owner, `homes/${HOME}/roomCameras/${ROOM}`), { rtspUrl: 'rtsp://cam.local/stream', updatedBy: OWNER, updatedAtEpochMs: 1756000000003 }));
  await check('owner creates invite', 'ALLOW', () => set(ref(owner, 'homeInvites/ZZ9Y8X7W'), { h: HOME, r: 'home_member', e: 1900000000000, n: 'Penthouse' }));
  await check('outsider redeems invite', 'ALLOW', () => update(ref(out), {
    [`homes/${HOME}/members/${OUTSIDER}`]: { r: 'home_member', c: CODE }, [`userHomes/${OUTSIDER}/${HOME}`]: 'Penthouse' }));
  await check('owner deletes home + others userHomes', 'ALLOW', () => update(ref(owner), {
    [`homes/${HOME}`]: null, [`userHomes/${OWNER}/${HOME}`]: null, [`userHomes/${GATEWAY}/${HOME}`]: null }));

  // --- these MUST stay denied ---
  await env.clearDatabase(); await seed(env);
  await check('outsider reads home', 'DENY', () => get(ref(out, `homes/${HOME}`)));
  await check('outsider writes node', 'DENY', () => set(ref(out, `homes/${HOME}/nodes/x`), { nodeId: 'x' }));
  await check('outsider reads someone elses userHomes', 'DENY', () => get(ref(out, `userHomes/${OWNER}`)));
  await check('outsider joins without invite', 'DENY', () => set(ref(out, `homes/${HOME}/members/${OUTSIDER}`), { r: 'admin' }));
  await check('outsider joins with wrong-home invite code', 'DENY', () => set(ref(out, `homes/${HOME}/members/${OUTSIDER}`), { r: 'admin', c: 'NOTACODE' }));
  await check('member steals ownership', 'DENY', () => set(ref(gw, `homes/${HOME}/owner`), GATEWAY));
  await check('member deletes the home', 'DENY', () => set(ref(gw, `homes/${HOME}`), null));
  await check('outsider creates invite for this home', 'DENY', () => set(ref(out, 'homeInvites/QQ1W2E3R'), { h: HOME, r: 'admin', e: 1900000000000 }));
  await check('forge provisionRequest as another user', 'DENY', () => set(ref(owner, `homes/${HOME}/provisionRequests/req_x`), { ...provisionRequest, requestedBy: OUTSIDER }));
  await check('read database root', 'DENY', () => get(ref(owner, '/')));

  await env.cleanup();
  return results;
}

(async () => {
  const before = await run('/home/huynn/smart_home/SmartHomeSystem/config/firebase_database.rules.example.json', 'demo-before');
  const after = await run('/home/huynn/smart_home/database.rules.json', 'demo-after');
  let fails = 0;
  const w = (s, n) => String(s).padEnd(n);
  console.log('\n' + w('scenario', 42) + w('expect', 8) + w('example.json', 14) + 'database.rules.json');
  console.log('-'.repeat(84));
  before.forEach((b, i) => {
    const a = after[i];
    const ok = a.actual === a.expected;
    if (!ok) fails++;
    console.log(w(b.name, 42) + w(b.expected, 8) + w(b.actual, 14) + a.actual + (ok ? '  ok' : '  <-- FAIL'));
  });
  console.log('-'.repeat(84));
  console.log(fails === 0 ? `PASS: ${after.length}/${after.length} scenarios behave as required`
                          : `FAIL: ${fails}/${after.length} scenarios wrong`);
  process.exit(fails === 0 ? 0 : 1);
})().catch((e) => { console.error(e); process.exit(2); });
