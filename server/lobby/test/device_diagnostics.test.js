import assert from 'node:assert/strict';
import { test } from 'node:test';

import { PROTECTION } from '../src/abuse.js';
import { handleAdmin, internalMetricsRoute } from '../src/admin.js';
import { DEVICE_DIAGNOSTICS_TABLES, FRAME_BUCKETS, MIN_SAMPLE, OUTCOMES, REPORT_BATCH_MAX, REPORT_MAX_AGE_MS,
  ROWS_PER_DAY_MAX, percentile, readDeviceReport, readSummaryQuery } from '../src/device_diagnostics.js';
import { makeLobby } from './harness.js';

const TOKEN = 'dashboard-token-for-tests-0123456789';
const ENV = { DCP_DASHBOARD_TOKEN: TOKEN };
const STATS_ONLY = { presence: false, version: '1.7.0', platform: 'Android', online_protocol: 1 };
let serial = 0;
const hex32 = () => (++serial).toString(16).padStart(32, '0');

// 60 FPS for 600 s of foreground play: every frame in the 16.8 ms bucket, three frames over 250 ms.
const smooth = () => {
  const hist = new Array(FRAME_BUCKETS).fill(0);
  hist[2] = 35997;
  hist[11] = 3;
  return hist;
};

const report = (fields = {}, session = {}, device = {}, graphics = {}) => ({
  id: hex32(), format: 1, age_ms: 1000, version: '1.7.0', share: true,
  device: { android: '14', api: 34, manufacturer: 'realme', model: 'RMX3630', soc_manufacturer: 'Mediatek', soc_model: 'MT6833',
    abi: 'arm64-v8a', cores: 8, ram_mib: 5630, gpu_hardware: null, display_width: 2400, display_height: 1080, refresh_hz: 90,
    ...device },
  graphics: { vulkan_device: 'Mali-G57 MC2', driver: 'system', driver_configured: 'auto', driver_version: 'v1.r38p1',
    vulkan_version: '1.1.177', profile: 'vulkan11', render_width: 1920, render_height: 1080, backend: 'vulkan', ...graphics },
  game: { title: 'CUSA10454', update: '01.00', fingerprint: '20261209-120000-abcdef12', fex: 'f2b679f' },
  session: { outcome: 'normal', duration_s: 660, foreground_s: 600, frames: 36000, frame_ms: smooth(), freezes: 0,
    memory_pressure: 1, rss_peak_mib: 2803, rss_avg_mib: 2600, pss_peak_mib: 2698, pss_avg_mib: 2500, online: false,
    graphics_failed: false, ...session },
  ...fields,
});

function reporter(env, ip) {
  const client = env.connect(ip ?? `198.51.100.${(env.ips = (env.ips ?? 0) + 1)}`);
  assert.equal(client.hello(STATS_ONLY).code, 'ok');
  return client;
}

const send = (client, reports) => client.call('device.report', { reports });
const summary = (env, query = {}) => env.lobby.androidSummary({ days: 30, filters: {}, ...query });

function adminSource(env) {
  return {
    summary: async () => env.lobby.metricsSummary(),
    history: async (days) => env.lobby.metricsHistory(days),
    android: async (query) => env.lobby.androidSummary(readSummaryQuery(new URLSearchParams(query))),
  };
}

const adminGet = (env, path, token = TOKEN) => handleAdmin(new Request(`https://dcp-lobby.example${path}`,
  { headers: token ? { Authorization: `Bearer ${token}` } : {} }), ENV, adminSource(env));

test('hello advertises device diagnostics; an Android report is stored with no account, address or report id', () => {
  const env = makeLobby();
  const client = env.connect('203.0.113.50');
  assert.equal(client.hello(STATS_ONLY).capabilities.device_diagnostics, 1);
  const sent = report();
  const reply = send(client, [sent]);
  assert.equal(reply.code, 'ok');
  assert.deepEqual(reply.results, [{ id: sent.id, status: 'accepted' }]);
  const columns = env.host.sql.all('PRAGMA table_info(device_sessions)').map((c) => c.name);
  assert.ok(!columns.some((c) => /account|^ip|address|serial|imei|android_id|advertising|phone|token|secret|key|^id$|received/.test(c)),
    columns.join());
  const stored = JSON.stringify(env.host.sql.all('SELECT * FROM device_sessions'));
  for (const secret of [client.account, '203.0.113.50', sent.id, client.secret]) assert.ok(!stored.includes(secret), secret);
  assert.equal(env.host.sql.get('SELECT ram_group FROM device_sessions').ram_group, '4_6_gb');
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_sessions').n, 1);
  assert.equal(env.lobby.liveMetrics().online, 0);
});

test('a report as the Android client writes it (DeviceReport.java) and sends it (device_reports.cpp) is accepted', () => {
  const env = makeLobby();
  const client = reporter(env);
  // DeviceReport.json, then WireReport: created_ms becomes age_ms; version and the consent stamp are the sender's.
  const queued = JSON.parse('{"id":"9f86d081884c7d659a2feaa0c55ad015","format":1,"created_ms":1765300000000,'
    + '"device":{"android":"14","api":34,"manufacturer":"motorola","model":"motorola edge 30","soc_manufacturer":"QTI",'
    + '"soc_model":"SM7325","abi":"arm64-v8a","cores":8,"ram_mib":7680,"gpu_hardware":"Adreno642v2","display_width":2400,'
    + '"display_height":1080,"refresh_hz":144},"graphics":{"vulkan_device":"Turnip Adreno (TM) 642L","driver":"turnip",'
    + '"driver_version":"26.3.1","vulkan_version":"1.3.335","profile":"modern","backend":"vulkan","driver_configured":"auto",'
    + '"render_width":1920,"render_height":1080},"game":{"title":"CUSA10454","update":"1.00",'
    + '"fingerprint":"20261209-120000-abcdef12","fex":"f2b679f"},"session":{"outcome":"native_crash","duration_s":905,'
    + '"foreground_s":880,"frames":52000,"frame_ms":[0,10,51000,700,200,50,20,10,5,3,2,0,0,0],"freezes":0,'
    + '"memory_pressure":0,"rss_peak_mib":3100,"rss_avg_mib":2900,"pss_peak_mib":2950,"pss_avg_mib":2800,"online":true,'
    + '"signal":11,"graphics_failed":false}}');
  const { created_ms: created, ...rest } = queued;
  const wire = { id: rest.id, format: 1, age_ms: 2500, version: '1.7.0', share: true, device: rest.device,
    graphics: rest.graphics, game: rest.game, session: rest.session };
  assert.ok(created > 0);
  assert.deepEqual(send(client, [wire]).results, [{ id: wire.id, status: 'accepted' }]);
  const row = env.host.sql.get('SELECT * FROM device_sessions');
  assert.equal(row.gpu_label, 'Adreno642v2');
  assert.equal(row.vulkan_device, 'Turnip Adreno (TM) 642L');
  assert.equal(row.driver_label, 'Turnip 26.3.1');
  assert.equal(row.driver_configured, 'auto');
  assert.equal(row.crash, 'sigsegv');
  assert.equal(row.online, 1);
  assert.equal(row.render, '1920x1080');
  assert.equal(row.ram_group, '6_8_gb');
});

test('the same report is counted once however often it is delivered', () => {
  const env = makeLobby();
  const client = reporter(env);
  const sent = report({}, { outcome: 'native_crash', signal: 4 });
  assert.equal(send(client, [sent]).results[0].status, 'accepted');
  assert.equal(send(client, [sent, { ...sent }]).results.map((r) => r.status).join(), 'duplicate,duplicate');
  const s = summary(env);
  assert.equal(s.totals.runs, 1);
  assert.equal(s.totals.crashes, 1);
  assert.deepEqual(s.distributions.crash, [{ value: 'sigill', count: 1 }]);
  assert.equal(s.health.accepted, 1);
  assert.equal(s.health.duplicates, 2);
});

test('missing device and graphics facts are stored and shown as unavailable, never guessed', () => {
  const env = makeLobby();
  const client = reporter(env);
  const bare = { id: hex32(), format: 1, age_ms: 0, version: '1.7.0', share: true,
    session: { outcome: 'graphics_failed', duration_s: 12 } };
  assert.equal(send(client, [bare]).results[0].status, 'accepted');
  const row = env.host.sql.get('SELECT * FROM device_sessions');
  assert.equal(row.model, '');
  assert.equal(row.gpu_label, '');
  assert.equal(row.ram_group, 'unavailable');
  assert.equal(row.api, -1);
  assert.equal(row.graphics_failed, 1);
  const s = summary(env);
  assert.deepEqual(s.distributions.gpu, [{ value: 'unavailable', count: 1 }]);
  assert.deepEqual(s.distributions.ram, [{ value: 'unavailable', count: 1 }]);
  assert.equal(s.totals.graphics_failures, 1);
  assert.equal(s.totals.fps, null);
});

test('GPU hardware and the Vulkan device name are kept apart; the GPU label prefers the hardware', () => {
  const env = makeLobby();
  const client = reporter(env);
  send(client, [report({}, {}, { gpu_hardware: 'Adreno642L' }, { vulkan_device: 'Turnip Adreno (TM) 642L', driver: 'turnip',
    driver_version: 'Mesa 26.3.1' })]);
  const row = env.host.sql.get('SELECT gpu, vulkan_device, gpu_label, driver_label FROM device_sessions');
  assert.deepEqual({ ...row }, { gpu: 'Adreno642L', vulkan_device: 'Turnip Adreno (TM) 642L', gpu_label: 'Adreno642L',
    driver_label: 'Turnip Mesa 26.3.1' });
  assert.deepEqual(summary(env).distributions.turnip, [{ value: 'Mesa 26.3.1', count: 1 }]);
});

test('malformed, unconsented, expired and oversized reports are refused one by one', () => {
  const env = makeLobby();
  const client = reporter(env);
  const cases = [
    [report({ id: 'nope' }), 'bad_id'],
    [report({ format: 2 }), 'format'],
    [report({ share: false }), 'no_consent'],
    [report({ share: undefined }), 'no_consent'],
    [report({ age_ms: REPORT_MAX_AGE_MS + 1 }), 'expired'],
    [report({}, { outcome: 'exploded' }), 'malformed'],
    [report({}, { duration_s: undefined }), 'malformed'],
    [report({}, { foreground_s: 700, duration_s: 600 }), 'malformed'],
    [report({}, { frame_ms: [1, 2, 3] }), 'malformed'],
    [report({}, {}, { model: 'x'.repeat(65) }), 'malformed'],
    [report({}, {}, { model: 'bad\nline' }), 'malformed'],
    [report({}, {}, { api: 'thirty' }), 'malformed'],
    [report({}, {}, {}, { driver: 'vendor' }), 'malformed'],
    [report({ version: '../../etc' }), 'malformed'],
    ['text', 'malformed'],
  ];
  for (let i = 0; i < cases.length; i += REPORT_BATCH_MAX) {
    const batch = cases.slice(i, i + REPORT_BATCH_MAX);
    env.advance(120_000);
    const answer = reporter(env).call('device.report', { reports: batch.map(([r]) => r) });
    assert.deepEqual(answer.results.map((r) => r.reason), batch.map(([, reason]) => reason));
  }
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_sessions').n, 0);
  assert.equal(client.call('device.report', { reports: [] }).code, 'bad_request');
  assert.equal(client.call('device.report', { reports: new Array(REPORT_BATCH_MAX + 1).fill(report()) }).code, 'bad_request');
  assert.equal(client.call('device.report', {}).code, 'bad_request');
});

test('reports use their own rate limits; a refusal stores nothing', () => {
  const env = makeLobby({ log: () => {} });
  const client = reporter(env);
  let accepted = 0;
  let limited = 0;
  for (let i = 0; i < PROTECTION.deviceReportAccount.burst + 2; i++) {
    const reply = send(client, [report()]);
    if (reply.code === 'ok') accepted += 1;
    else if (reply.code === 'limit') limited += 1;
  }
  assert.equal(accepted, PROTECTION.deviceReportAccount.burst);
  assert.ok(limited >= 1);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_sessions').n, PROTECTION.deviceReportAccount.burst);
});

test('a day holds a bounded number of rows', () => {
  const env = makeLobby();
  const filler = readDeviceReport(report(), env.clock.now).row;
  const columns = Object.keys(filler);
  for (let i = 0; i < ROWS_PER_DAY_MAX; i++) {
    env.host.sql.run(`INSERT INTO device_sessions (${columns.join(', ')}) VALUES (${columns.map(() => '?').join(', ')})`,
      ...columns.map((c) => filler[c]));
  }
  assert.deepEqual(env.lobby.deviceDiagnostics.report([report()]).map((r) => r.reason), ['daily_cap']);
  assert.equal(env.lobby.deviceDiagnostics.health().reasons.daily_cap, 1);
});

test('performance and stability are aggregated with sample sizes; small groups are not compared', () => {
  const env = makeLobby();
  const many = [];
  for (let i = 0; i < MIN_SAMPLE; i++) many.push(report());
  many.push(report({}, { outcome: 'native_crash', signal: 11 }));
  const few = [report({}, { outcome: 'anr' }, { model: 'Edge30', manufacturer: 'motorola' },
    { vulkan_device: 'Turnip Adreno (TM) 642L', driver: 'turnip', driver_version: 'Mesa 26.3.1' })];
  for (let i = 0; i < many.length; i += 2) {
    env.advance(120_000);
    send(reporter(env), many.slice(i, i + 2));
  }
  env.advance(120_000);
  send(reporter(env), few);
  const s = summary(env);
  assert.equal(s.totals.runs, MIN_SAMPLE + 2);
  assert.equal(s.totals.crashes, 2);
  assert.equal(s.totals.outcomes.anr, 1);
  assert.equal(s.totals.normal, MIN_SAMPLE);
  assert.equal(s.min_sample, MIN_SAMPLE);
  const realme = s.by_model.find((m) => m.value === 'RMX3630');
  assert.equal(realme.runs, MIN_SAMPLE + 1);
  assert.equal(realme.sample, MIN_SAMPLE + 1);
  assert.equal(realme.fps, 60);
  assert.equal(realme.p50_ms, 16.8);
  assert.equal(realme.p99_ms, 16.8);
  assert.equal(realme.severe_stalls_per_hour, 18);
  assert.equal(realme.crash_rate, Math.round(1000 / (MIN_SAMPLE + 1)) / 1000);
  assert.equal(realme.rss_peak_mib, 2803);
  const edge = s.by_model.find((m) => m.value === 'Edge30');
  assert.equal(edge.runs, 1);
  assert.equal(edge.crashes, 1);
  assert.equal(edge.crash_rate, null);
  assert.equal(edge.fps, null);
  assert.equal(edge.rss_peak_mib, null);
  const turnip = s.by_driver.find((d) => d.value === 'Turnip Mesa 26.3.1');
  assert.equal(turnip.crash_rate, null);
  assert.equal(s.by_driver.find((d) => d.value === 'System v1.r38p1').crash_rate, Math.round(1000 / (MIN_SAMPLE + 1)) / 1000);
});

const times = (n, make) => Array.from({ length: n }, make);
const store = (env, reports) => assert.ok(env.lobby.deviceDiagnostics.report(reports).every((r) => r.status === 'accepted'));

test('frame times and stalls count only runs that sent a histogram', () => {
  const env = makeLobby();
  store(env, times(MIN_SAMPLE, () => report()));
  store(env, [report({}, { frame_ms: undefined })]);
  const t = summary(env).totals;
  assert.equal(t.sample, MIN_SAMPLE + 1);
  assert.equal(t.frame_sample, MIN_SAMPLE);
  assert.equal(t.fps, 60);
  assert.equal(t.severe_stalls_per_hour, 18);
});

test('runs without any histogram give no frame time or stall figure, not zero', () => {
  const env = makeLobby();
  store(env, times(MIN_SAMPLE, () => report({}, { frame_ms: [] })));
  const t = summary(env).totals;
  assert.equal(t.fps, 60);
  assert.equal(t.frame_sample, 0);
  assert.equal(t.p95_ms, null);
  assert.equal(t.severe_stalls_per_hour, null);
});

test('runs without telemetry are left out of the memory figures and their sample sizes', () => {
  const env = makeLobby();
  store(env, times(MIN_SAMPLE, () => report()));
  store(env, times(2, () => report({ session: { outcome: 'unknown', duration_s: 12 } })));
  const t = summary(env).totals;
  assert.equal(t.runs, MIN_SAMPLE + 2);
  assert.deepEqual([t.sample, t.frame_sample, t.rss_sample, t.pss_sample, t.pressure_sample], times(5, () => MIN_SAMPLE));
  assert.equal(t.memory_pressure_per_run, 1);
});

test('the PSS sample counts the runs behind the average shown', () => {
  const env = makeLobby();
  store(env, times(MIN_SAMPLE, () => report()));
  store(env, [report({}, { pss_avg_mib: undefined })]);
  assert.equal(summary(env).totals.pss_sample, MIN_SAMPLE);
});

test('every average, session length included, waits for the minimum sample', () => {
  const env = makeLobby();
  store(env, times(MIN_SAMPLE - 1, () => report()));
  const few = summary(env).totals;
  for (const key of ['fps', 'p95_ms', 'severe_stalls_per_hour', 'rss_peak_mib', 'pss_avg_mib', 'memory_pressure_per_run',
    'average_duration_s', 'crash_rate', 'abnormal_rate']) assert.equal(few[key], null, key);
  store(env, [report()]);
  assert.equal(summary(env).totals.average_duration_s, 660);
});

test('only a normal exit and a close by the user count as normal', () => {
  const env = makeLobby();
  store(env, OUTCOMES.map((outcome) => report({}, { outcome })));
  const t = summary(env).totals;
  assert.equal(t.runs, OUTCOMES.length);
  assert.equal(t.normal, 2);
  assert.equal(t.abnormal, OUTCOMES.length - 2);
  assert.equal(t.crashes, 3);
});

test('frame-time percentiles come from the summed histogram; over a second is reported as 1001', () => {
  const hist = new Array(FRAME_BUCKETS).fill(0);
  hist[2] = 90;
  hist[5] = 9;
  hist[13] = 1;
  assert.equal(percentile(hist, 0.5), 16.8);
  assert.equal(percentile(hist, 0.95), 33.4);
  assert.equal(percentile(hist, 0.999), 1001);
  assert.equal(percentile(new Array(FRAME_BUCKETS).fill(0), 0.5), null);
});

test('filters narrow every figure; the option lists keep all values of the period', () => {
  const env = makeLobby();
  send(reporter(env), [report(), report({ version: '1.6.0' }, {}, { android: '13', model: 'RMX3363' })]);
  env.advance(120_000);
  send(reporter(env), [report({}, {}, { model: 'Edge30' }, { driver: 'turnip', driver_version: 'Mesa 26.3.1',
    vulkan_device: 'Turnip Adreno (TM) 642L' })]);
  assert.equal(summary(env).totals.runs, 3);
  assert.equal(summary(env, { filters: { version: '1.6.0' } }).totals.runs, 1);
  assert.equal(summary(env, { filters: { android: '14' } }).totals.runs, 2);
  assert.equal(summary(env, { filters: { model: 'Edge30' } }).totals.runs, 1);
  assert.equal(summary(env, { filters: { driver: 'Turnip Mesa 26.3.1' } }).totals.runs, 1);
  assert.equal(summary(env, { filters: { gpu: 'Mali-G57 MC2' } }).totals.runs, 2);
  assert.equal(summary(env, { filters: { gpu: 'Mali-G57 MC2', model: 'Edge30' } }).totals.runs, 0);
  const narrowed = summary(env, { filters: { model: 'Edge30' } });
  assert.deepEqual(narrowed.options.model.map((o) => o.value).sort(), ['Edge30', 'RMX3363', 'RMX3630']);
  assert.deepEqual(narrowed.options.version.map((o) => o.value).sort(), ['1.6.0', '1.7.0']);
});

test('the summary query accepts days 1 to 90 and short printable filters only', () => {
  const q = (text) => readSummaryQuery(new URLSearchParams(text));
  assert.deepEqual(q(''), { days: 30, filters: {} });
  assert.deepEqual(q('days=7&model=RMX3630&gpu=&other=1'), { days: 7, filters: { model: 'RMX3630' } });
  assert.equal(q('days=0'), null);
  assert.equal(q('days=91'), null);
  assert.equal(q('days=abc'), null);
  assert.equal(q(`model=${'x'.repeat(65)}`), null);
  assert.equal(q('driver=a%0Ab'), null);
  assert.deepEqual(internalMetricsRoute(new Request('https://lobby.internal/metrics/android?days=7&android=14')),
    { kind: 'android', query: { days: 7, filters: { android: '14' } } });
  assert.deepEqual(internalMetricsRoute(new Request('https://lobby.internal/metrics/android?days=500')), { kind: 'bad_request' });
});

test('the Android section is served only to the dashboard token', async () => {
  const env = makeLobby();
  send(reporter(env), [report()]);
  assert.equal((await adminGet(env, '/admin/api/android', null)).status, 401);
  assert.equal((await adminGet(env, '/admin/api/android', 'wrong-token-wrong-token-wrong')).status, 401);
  const unconfigured = await handleAdmin(new Request('https://dcp-lobby.example/admin/api/android',
    { headers: { Authorization: `Bearer ${TOKEN}` } }), {}, adminSource(env));
  assert.equal(unconfigured.status, 503);
  assert.equal((await adminGet(env, '/admin/api/android?days=1000')).status, 400);
  const ok = await adminGet(env, '/admin/api/android?days=7&model=RMX3630');
  assert.equal(ok.status, 200);
  assert.equal(ok.headers.get('Cache-Control'), 'no-store');
  const body = await ok.json();
  assert.equal(body.totals.runs, 1);
  assert.deepEqual(body.filters, { model: 'RMX3630' });
});

test('no public answer carries device diagnostics', () => {
  const env = makeLobby();
  send(reporter(env), [report()]);
  for (const text of [JSON.stringify(env.lobby.showcase()), JSON.stringify(env.lobby.metricsSummary()),
    JSON.stringify(env.lobby.metricsHistory(30))]) {
    for (const secret of ['RMX3630', 'Mali-G57', 'Mediatek', 'device_sessions', 'v1.r38p1']) assert.ok(!text.includes(secret), secret);
  }
});

test('old rows, report ids and health days are pruned in bounded passes', () => {
  const env = makeLobby();
  send(reporter(env), [report()]);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_reports').n, 1);
  env.clock.now += 31 * 24 * 3600 * 1000;
  env.lobby.deviceDiagnostics.prune();
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_reports').n, 0);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_sessions').n, 1);
  env.clock.now += 60 * 24 * 3600 * 1000;
  env.lobby.deviceDiagnostics.prune();
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM device_sessions').n, 0);
  for (const table of DEVICE_DIAGNOSTICS_TABLES) assert.ok(env.host.sql.get(`SELECT COUNT(*) AS n FROM ${table}`).n >= 0);
});

test('desktop clients that never send device reports behave as before and add no rows', () => {
  const env = makeLobby();
  for (const platform of ['Windows', 'Linux', 'Steam Deck', undefined]) {
    const client = env.connect(`198.51.100.${platform ? platform.length : 99}`);
    const fields = { version: '1.5.0', online_protocol: 1 };
    if (platform) fields.platform = platform;
    assert.equal(client.hello(fields).code, 'ok');
  }
  for (const table of DEVICE_DIAGNOSTICS_TABLES) assert.equal(env.host.sql.get(`SELECT COUNT(*) AS n FROM ${table}`).n, 0, table);
  assert.equal(summary(env).totals.runs, 0);
});
