const fs = require('fs');
const { initializeTestEnvironment } = require('@firebase/rules-unit-testing');
const { ref, set, update, get } = require('firebase/database');

const OWNER = 'ownerUid001';
const GATEWAY = 'gatewayUid002';      // AOSP gateway signs in as an ordinary user
const OUTSIDER = 'outsiderUid003';
const MEMBER = 'memberUid004';
const ACCESS_ADMIN = 'accessUid005';
const DEVICE_ADMIN = 'deviceUid006';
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
  passwordCiphertext: 'encrypted-test-value',
  encryption: { version: 1, algorithm: 'RSA-OAEP-256', keyId: 'gateway-key-1' },
  roomId: ROOM, requestedBy: OWNER, createdAtEpochMs: 1756000000001,
  expiresAtEpochMs: 1756000120001,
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
        members: {
          [OWNER]: { role: 'device_admin', r: 'admin' },
          [GATEWAY]: { role: 'gateway_service' },
          [MEMBER]: { role: 'home_member' },
          [ACCESS_ADMIN]: { role: 'access_admin' },
          [DEVICE_ADMIN]: { role: 'device_admin' },
        },
        rooms: { [ROOM]: 'Living Room' },
        commandRequests: {
          cmd_existing: { requestId: 'cmd_existing', requestedBy: MEMBER, homeId: HOME, nodeId: 'node_01', action: 'toggle', createdAtEpochMs: 1756000000002, status: 'pending' },
        } },
      [`userHomes/${OWNER}/${HOME}`]: 'Penthouse',
      [`homeInvites/${CODE}`]: { h: HOME, r: 'home_member', e: 1900000000000, n: 'Penthouse' },
      'homeInvites/EXPIRED1': { h: HOME, r: 'home_member', e: 1, n: 'Penthouse' },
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
  const member = env.authenticatedContext(MEMBER).database();
  const accessAdmin = env.authenticatedContext(ACCESS_ADMIN).database();
  const deviceAdmin = env.authenticatedContext(DEVICE_ADMIN).database();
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
  await check('member creates non-access command', 'ALLOW', () => set(ref(member, `homes/${HOME}/commandRequests/cmd_member`), { requestId: 'cmd_member', requestedBy: MEMBER, homeId: HOME, nodeId: 'node_01', action: 'toggle', createdAtEpochMs: 1756000000002, status: 'pending' }));
  await check('access admin creates unlock command', 'ALLOW', () => set(ref(accessAdmin, `homes/${HOME}/commandRequests/cmd_access`), { requestId: 'cmd_access', requestedBy: ACCESS_ADMIN, homeId: HOME, nodeId: 'node_01', action: 'unlock', createdAtEpochMs: 1756000000002, status: 'pending' }));
  await check('device admin creates node', 'ALLOW', () => set(ref(deviceAdmin, `homes/${HOME}/nodes/node_02`), { nodeId: 'node_02' }));
  await check('gateway creates event', 'ALLOW', () => set(ref(gw, `homes/${HOME}/events/event_1`), { type: 'access.denied' }));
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
  await check('invite cannot escalate role', 'DENY', () => set(ref(out, `homes/${HOME}/members/${OUTSIDER}`), { r: 'admin', c: CODE }));
  await check('expired invite cannot be redeemed', 'DENY', () => set(ref(out, `homes/${HOME}/members/${OUTSIDER}`), { r: 'home_member', c: 'EXPIRED1' }));
  await check('member cannot create access command', 'DENY', () => set(ref(member, `homes/${HOME}/commandRequests/cmd_unlock`), { requestId: 'cmd_unlock', requestedBy: MEMBER, homeId: HOME, nodeId: 'node_01', action: 'unlock', createdAtEpochMs: 1756000000002, status: 'pending' }));
  await check('member cannot change command status', 'DENY', () => update(ref(member, `homes/${HOME}/commandRequests/cmd_existing`), { status: 'completed' }));
  await check('member cannot create node', 'DENY', () => set(ref(member, `homes/${HOME}/nodes/member_node`), { nodeId: 'member_node' }));
  await check('member cannot forge gateway event', 'DENY', () => set(ref(member, `homes/${HOME}/events/member_event`), { type: 'security.alarm' }));
  await check('member steals ownership', 'DENY', () => set(ref(gw, `homes/${HOME}/owner`), GATEWAY));
  await check('member deletes the home', 'DENY', () => set(ref(gw, `homes/${HOME}`), null));
  await check('outsider creates invite for this home', 'DENY', () => set(ref(out, 'homeInvites/QQ1W2E3R'), { h: HOME, r: 'admin', e: 1900000000000 }));
  await check('forge provisionRequest as another user', 'DENY', () => set(ref(owner, `homes/${HOME}/provisionRequests/req_x`), { ...provisionRequest, requestedBy: OUTSIDER }));
  await check('read database root', 'DENY', () => get(ref(owner, '/')));

  await env.cleanup();
  return results;
}

(async () => {
  const results = await run(require('path').join(__dirname, '..', '..', 'database.rules.json'), 'demo-smarthome-rules');
  let fails = 0;
  const w = (s, n) => String(s).padEnd(n);
  console.log('\n' + w('scenario', 46) + w('expect', 8) + 'actual');
  console.log('-'.repeat(68));
  results.forEach((result) => {
    const ok = result.actual === result.expected;
    if (!ok) fails++;
    console.log(w(result.name, 46) + w(result.expected, 8) + result.actual + (ok ? '  ok' : '  <-- FAIL'));
  });
  console.log('-'.repeat(68));
  console.log(fails === 0 ? `PASS: ${results.length}/${results.length} scenarios behave as required`
                          : `FAIL: ${fails}/${results.length} scenarios wrong`);
  process.exit(fails === 0 ? 0 : 1);
})().catch((e) => { console.error(e); process.exit(2); });
