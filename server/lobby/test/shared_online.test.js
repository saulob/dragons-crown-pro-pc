import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

import { DRAGON_CLIENT, PROJECT_IDS, SAMPLE_MS, SHARED_DIMENSIONS, clientBit, clientsOfMask, metricsDay, projectOf,
  reportedClient, reportedPlatform, reportedVersion, roomClass } from '../src/metrics.js';
import { ADMIN_CSS, ADMIN_JS } from '../src/admin_page.js';
import { SAVE_INTEGRITY_UNKNOWN } from '../src/lobby.js';
import { ROOM, makeLobby as makeLoggedLobby } from './harness.js';

const makeLobby = (options = {}) => makeLoggedLobby({ log: () => {}, ...options });

const GAME = 'DragonsCrownPro';
const DRAGON = { game: GAME, online_protocol: 1, version: '2.1.0', platform: 'Windows', relay: true, client: DRAGON_CLIENT };
// Exactly what OpenCrown v1.4 sends (saulob_dialect.cpp hello_body): no lobby, story, boss, appearance or integrity fields.
const OPENCROWN = { game: GAME, online_protocol: 1, version: 'OpenCrown 1.4', platform: 'Steam Deck', relay: true,
  client: 'OpenCrown' };
const OPENCROWN_ANDROID = { ...OPENCROWN, version: 'OpenCrown 1.9.6', platform: 'Android' };
const LEGACY = { game: GAME, online_protocol: 1, version: '2.0.0', platform: 'Linux', relay: true };
// As the Nintendo Switch port sends it: no client, its own platform name and version.
const SWITCH = { game: GAME, online_protocol: 1, version: '18.4', platform: 'NSW', relay: true };

let address = 0;
function greeted(env, fields) {
  address += 1;
  const client = env.connect(`198.51.${Math.floor(address / 250)}.${(address % 250) + 1}`);
  const reply = client.hello(fields);
  assert.equal(reply.code, 'ok');
  client.friendCode = reply.friend_code;
  return client;
}

function hosted(env, fields) {
  const host = greeted(env, fields);
  const created = host.call('room.create', ROOM);
  assert.equal(created.code, 'ok');
  host.room = created.room;
  return host;
}

function joined(env, host, fields) {
  const guest = greeted(env, fields);
  const reply = guest.call('room.join', { code: host.room.code });
  assert.equal(reply.code, 'ok');
  guest.room = reply.room;
  return guest;
}

function befriend(a, b) {
  assert.equal(a.call('friends.add', { code: b.friendCode }).state, 'pending');
  assert.equal(b.call('friends.accept', { account: a.account }).code, 'ok');
}

const dimension = (env, name, day = metricsDay(env.clock.now)) => Object.fromEntries(env.host.sql.all(
  'SELECT value, count FROM metrics_daily_dimensions WHERE day = ? AND dimension = ?', day, name).map((r) => [r.value, r.count]));

test('the registry names four projects; a client is only ever what its hello said, folded, never guessed', () => {
  assert.deepEqual(PROJECT_IDS, ['dragon', 'opencrown', 'other', 'unknown']);
  for (const [client, project] of [[DRAGON_CLIENT, 'dragon'], ['dcp pc', 'dragon'], ['OpenCrown', 'opencrown'],
    ['opencrown', 'opencrown'], ['Open_Crown', 'opencrown'], ['SomeFork', 'other'], ['<b>x</b>', 'other'], ['', 'unknown'],
    [undefined, 'unknown'], [7, 'unknown'], [null, 'unknown']]) {
    assert.equal(projectOf(client), project, String(client));
  }
  for (const bad of ['<script>', '.hidden', 'Crowné', 'A'.repeat(17), ' x', 7, null]) assert.equal(reportedClient(bad), '');
});

test('versions keep each project\'s form, lose a leading v or the client\'s own name, and are never made up', () => {
  const cases = [
    ['OpenCrown', '1.4', '1.4'], ['OpenCrown', '1.4.0', '1.4.0'], ['OpenCrown', 'v1.4', '1.4'],
    ['OpenCrown', '1.9.6-beta', '1.9.6-beta'], ['OpenCrown', 'v1.9.6-beta', '1.9.6-beta'],
    ['OpenCrown', 'OpenCrown 1.4', '1.4'], ['OpenCrown', 'OpenCrown 1.9.6', '1.9.6'], ['OpenCrown', 'OC 1.9.6-beta', '1.9.6-beta'],
    ['OpenCrown', 'vv1.4', ''], ['OpenCrown', '1', ''], ['OpenCrown', '1.4.', ''], ['OpenCrown', '1.4 beta', ''],
    ['OpenCrown', '<b>1.4</b>', ''], ['OpenCrown', '1.2.3.4.5', ''], ['OpenCrown', 'x'.repeat(40), ''],
    [DRAGON_CLIENT, '2.0.0', '2.0.0'], [DRAGON_CLIENT, '2.1.0', '2.1.0'], [DRAGON_CLIENT, '7.1', ''], [DRAGON_CLIENT, 'v2.0.0', ''],
    ['', '2.0.0', '2.0.0'], ['', '7.4', ''], ['', 'v1.7.0', ''], ['SomeFork', 'SomeFork 0.3', '0.3'], ['SomeFork', '0.3-rc.1', '0.3-rc.1'],
  ];
  for (const [client, version, shown] of cases) assert.equal(reportedVersion(version, client), shown, `${client} ${version}`);
  for (const [text, shown] of [['Windows', 'Windows'], ['win64', 'Windows'], ['LINUX', 'Linux'], ['steam deck', 'Steam Deck'],
    ['Steam_Deck', 'Steam Deck'], ['SteamDeck', 'Steam Deck'], ['android', 'Android'], ['FreeBSD', ''], ['macOS', ''], ['', '']]) {
    assert.equal(reportedPlatform(text), shown, text);
  }
});

test('the Nintendo Switch port is shown with its platform and version and stays an unidentified client', () => {
  for (const platform of ['NSW', 'nsw', 'Switch', 'Nintendo Switch']) assert.equal(reportedPlatform(platform), 'Nintendo Switch');
  for (const [version, shown] of [['5.8', '5.8'], ['7.0', '7.0'], ['18.4', '18.4'], ['2.90', '2.90'], ['18', ''], ['v18.4', ''],
    ['18.4-beta', '']]) {
    assert.equal(reportedVersion(version, '', 'NSW'), shown, version);
  }
  assert.equal(reportedVersion('18.4', '', 'Windows'), '');
  assert.equal(reportedVersion('18.4', ''), '');
  assert.equal(reportedVersion('18.4', DRAGON_CLIENT, 'NSW'), '');
  assert.deepEqual(clientsOfMask(clientBit('', 'NSW')), [{ project: 'unknown', platform: 'Other' }]);
  const env = makeLobby();
  const viewer = greeted(env, { ...DRAGON, name: 'Viewer', lobby: true });
  greeted(env, { ...SWITCH, name: 'NX_Switch', lobby: true });
  greeted(env, { ...SWITCH, name: 'NX_Unknown', platform: 'Other', lobby: true });
  const rows = Object.fromEntries(viewer.call('lobby.list').players.map((p) => [p.name,
    [p.client, p.version, p.platform, p.version_unrecognized === true]]));
  assert.deepEqual(rows, { NX_Switch: ['', '18.4', 'Nintendo Switch', false], NX_Unknown: ['', '', '', true] });
  const member = hosted(env, SWITCH).room.members[0];
  assert.deepEqual([member.client, member.version, member.platform], ['', '18.4', 'Nintendo Switch']);
});

test('OpenCrown\'s hello as sent is accepted and shown as OpenCrown, its version and its platform in rooms and friends', () => {
  const env = makeLobby();
  const host = hosted(env, OPENCROWN);
  assert.deepEqual(host.room.members.map((m) => [m.client, m.version, m.platform]), [['OpenCrown', '1.4', 'Steam Deck']]);
  const guest = greeted(env, DRAGON);
  const [brief] = guest.call('room.search', { world: 1 }).rooms;
  assert.deepEqual([brief.client, brief.version, brief.platform], ['OpenCrown', '1.4', 'Steam Deck']);
  const reply = guest.call('room.join', { code: host.room.code });
  assert.deepEqual(reply.room.members.map((m) => [m.client, m.version, m.platform]),
    [['OpenCrown', '1.4', 'Steam Deck'], [DRAGON_CLIENT, '2.1.0', 'Windows']]);
  const [event] = host.events('room.member_joined');
  assert.deepEqual([event.member.client, event.member.version], [DRAGON_CLIENT, '2.1.0']);
  befriend(host, guest);
  const [friend] = guest.call('friends.list').friends;
  assert.deepEqual([friend.client, friend.version, friend.platform], ['OpenCrown', '1.4', 'Steam Deck']);
  const android = greeted(env, OPENCROWN_ANDROID);
  befriend(android, guest);
  const shown = guest.call('friends.list').friends.find((f) => f.account === android.account);
  assert.deepEqual([shown.client, shown.version, shown.platform], ['OpenCrown', '1.9.6', 'Android']);
});

test('the client field is optional, a non-string is ignored, and unsafe text is stored cleaned but never shown', () => {
  const env = makeLobby();
  const legacy = hosted(env, LEGACY);
  assert.deepEqual([legacy.room.members[0].client, legacy.room.members[0].version], ['', '2.0.0']);
  assert.equal(hosted(env, { ...LEGACY, client: 7 }).room.members[0].client, '');
  const show = (client) => hosted(env, { ...LEGACY, client }).room.members[0].client;
  assert.equal(show('  Open\u0007Crown 1_4.b-  '), 'OpenCrown 1_4.b-');
  assert.equal(show('C'.repeat(40)), 'C'.repeat(16));
  assert.equal(show('<img src=x onerror=1>'), '');
  assert.equal(show('Crowné'), '');
  const stored = env.host.sql.all('SELECT client FROM members ORDER BY room').map((r) => r.client);
  assert.deepEqual(stored, ['', '', 'OpenCrown 1_4.b-', 'C'.repeat(16), '<img src=x onerr', 'Crowné']);
  assert.equal(env.lobby.metricsSummary().shared_online.projects.find((p) => p.id === 'other').connections, 4);
});

test('Public Lobby rows carry the client so every project is listed together', () => {
  const env = makeLobby();
  const viewer = greeted(env, { ...DRAGON, name: 'Viewer', lobby: true });
  greeted(env, { ...OPENCROWN, name: 'Crowned', lobby: true });
  greeted(env, { ...LEGACY, name: 'Legacy', lobby: true });
  const rows = Object.fromEntries(viewer.call('lobby.list').players.map((p) => [p.name, [p.client, p.version, p.platform]]));
  assert.deepEqual(rows, { Crowned: ['OpenCrown', '1.4', 'Steam Deck'], Legacy: ['', '2.0.0', 'Linux'] });
});

test('a client name is no authorization: claiming Dragon\'s Crown Pro changes nothing for integrity', () => {
  const env = makeLobby({ cleanOnlineRequired: true });
  for (const fields of [OPENCROWN, { ...OPENCROWN, client: DRAGON_CLIENT }, { ...LEGACY, client: DRAGON_CLIENT }]) {
    const client = greeted(env, fields);
    assert.equal(client.call('room.create', ROOM).code, SAVE_INTEGRITY_UNKNOWN, fields.client);
  }
  const live = env.lobby.metricsSummary().live.integrity;
  assert.deepEqual(live, [{ value: 'unknown', count: 3 }]);
});

test('room composition: each pair of project and platform sits in one bit, and rooms are classed by projects', () => {
  const mask = clientBit('OpenCrown', 'Android') | clientBit(DRAGON_CLIENT, 'Windows') | clientBit('', 'PlayStation');
  assert.deepEqual(clientsOfMask(mask), [{ project: 'dragon', platform: 'Windows' }, { project: 'opencrown', platform: 'Android' },
    { project: 'unknown', platform: 'Other' }]);
  assert.ok(clientBit('', 'Nope') < 2 ** 31);
  assert.equal(roomClass(['dragon', 'dragon']), 'dragon_only');
  assert.equal(roomClass(['opencrown']), 'opencrown_only');
  assert.equal(roomClass(['dragon', 'opencrown']), 'mixed');
  assert.equal(roomClass(['dragon', 'unknown']), 'mixed');
  assert.equal(roomClass(['unknown']), 'other');
  assert.equal(roomClass(['other', 'other']), 'other');
});

test('the live Shared Online summary counts projects and room classes and holds no account, name, address or code', () => {
  const env = makeLobby();
  const dragonRoom = hosted(env, { ...DRAGON, name: 'SecretAlice' });
  joined(env, dragonRoom, { ...DRAGON, platform: 'Linux' });
  const mixed = hosted(env, { ...OPENCROWN, name: 'HiddenBob' });
  joined(env, mixed, DRAGON);
  hosted(env, OPENCROWN_ANDROID);
  hosted(env, LEGACY);
  greeted(env, { ...DRAGON, presence: false });
  const shared = env.lobby.metricsSummary().shared_online;
  const project = (id) => shared.projects.find((p) => p.id === id);
  assert.deepEqual([project('dragon').online, project('dragon').connections, project('opencrown').online, project('unknown').online],
    [3, 4, 2, 1]);
  assert.deepEqual(project('opencrown').platforms, [{ value: 'Android', count: 1 }, { value: 'Steam Deck', count: 1 }]);
  assert.deepEqual(project('opencrown').versions, [{ value: '1.4', count: 1 }, { value: '1.9.6', count: 1 }]);
  assert.deepEqual(project('dragon').kinds.find((k) => k.value === 'background'), { value: 'background', count: 1 });
  assert.deepEqual(shared.rooms.classes, { dragon_only: 1, opencrown_only: 1, mixed: 1, other: 1 });
  assert.deepEqual(shared.rooms.hosts, [{ value: 'opencrown', count: 2 }, { value: 'dragon', count: 1 }, { value: 'unknown', count: 1 }]);
  const room = shared.rooms.shown.find((r) => r.class === 'mixed');
  assert.deepEqual(Object.keys(room).sort(), ['age_ms', 'class', 'connected', 'host_project', 'kind', 'members', 'platforms',
    'projects', 'relayed', 'slots']);
  assert.deepEqual([room.host_project, room.projects, room.platforms], ['opencrown', ['dragon', 'opencrown'], ['Steam Deck', 'Windows']]);
  const text = JSON.stringify(shared);
  for (const secret of ['SecretAlice', 'HiddenBob', dragonRoom.account, mixed.account, dragonRoom.room.code, mixed.room.code,
    mixed.room.key, '198.51.', env.lobby.meta('salt')]) {
    assert.ok(!text.includes(secret), secret);
  }
});

test('history: sessions, versions, rooms, joins, mixed rooms and platform pairs by project, written as they happen', () => {
  const env = makeLobby();
  const host = hosted(env, OPENCROWN);
  const guest = joined(env, host, DRAGON);
  joined(env, host, OPENCROWN_ANDROID);
  assert.deepEqual(dimension(env, 'client_session'), { opencrown: 2, dragon: 1 });
  assert.deepEqual(dimension(env, 'client_platform'), { 'opencrown|Steam Deck': 1, 'opencrown|Android': 1, 'dragon|Windows': 1 });
  assert.deepEqual(dimension(env, 'client_version'), { 'opencrown|1.4': 1, 'opencrown|1.9.6': 1, 'dragon|2.1.0': 1 });
  assert.deepEqual(dimension(env, 'room_host_project'), { opencrown: 1 });
  assert.deepEqual(dimension(env, 'join_projects'), { 'opencrown>dragon': 1, 'opencrown>opencrown': 1 });
  env.advance(10 * 60_000);
  for (const client of [guest, host]) client.call('room.leave', { room: host.room.id });
  env.lobby.removeMember(Number(host.room.id), 0x30, 'leave');
  assert.deepEqual(dimension(env, 'room_projects'), { 'dragon+opencrown': 1 });
  assert.deepEqual(dimension(env, 'mixed_room_lifetime'), { '5_15m': 1 });
  assert.deepEqual(dimension(env, 'project_platform_mix'), { 'dragon:Windows+opencrown:Steam Deck+opencrown:Android': 1 });
  assert.deepEqual(dimension(env, 'room_projects_relayed'), {});
  const history = env.lobby.metricsHistory(7);
  for (const name of SHARED_DIMENSIONS) assert.ok(Array.isArray(history.dimensions[name]), name);
  assert.deepEqual(history.shared_online.unique, [{ project: 'dragon', accounts: 1 }, { project: 'opencrown', accounts: 2 }]);
});

test('connections and frames by project are kept in memory and written by the alarm, within the bounds', () => {
  const env = makeLobby();
  const a = greeted(env, OPENCROWN);
  greeted(env, DRAGON);
  for (let i = 0; i < 5; i++) a.call('friends.list');
  assert.deepEqual(dimension(env, 'client_connection'), {});
  assert.deepEqual(dimension(env, 'client_traffic'), {});
  env.advance(SAMPLE_MS);
  assert.deepEqual(dimension(env, 'client_connection'), { 'opencrown|game': 1, 'dragon|game': 1 });
  assert.equal(dimension(env, 'client_traffic')['opencrown|text'], 5);
  assert.equal(env.lobby.metrics.tallies.size, 0);
  assert.throws(() => env.lobby.metrics.tally('platform', 'x'));
});

test('daily unique accounts count each account once a day per project, and peaks follow the live count', () => {
  const env = makeLobby();
  const a = greeted(env, OPENCROWN);
  for (let i = 0; i < 3; i++) {
    const again = env.connect('203.0.113.50');
    Object.assign(again, { account: a.account, secret: a.secret });
    assert.equal(again.hello(OPENCROWN).code, 'ok');
  }
  greeted(env, OPENCROWN_ANDROID);
  env.lobby.observe();
  const day = metricsDay(env.clock.now);
  const rows = env.host.sql.all('SELECT project, account_key FROM client_days WHERE day = ?', day);
  assert.equal(rows.length, 2);
  for (const r of rows) assert.ok(!r.account_key.includes(a.account) && /^[0-9a-f]{32}$/.test(r.account_key));
  assert.deepEqual(env.host.sql.all('SELECT project, peak FROM client_peaks WHERE day = ?', day),
    [{ project: 'opencrown', peak: 2 }]);
  const history = env.lobby.metricsHistory(1);
  assert.deepEqual(history.shared_online.accounts, [{ day, project: 'opencrown', accounts: 2 }]);
  env.advance(100 * 24 * 3600 * 1000);
  env.lobby.sharedOnline.prune();
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM client_days').n, 0);
});

test('a room from before the composition column is never attributed afterwards', () => {
  const env = makeLobby();
  const host = hosted(env, OPENCROWN);
  env.host.sql.run('UPDATE rooms SET clients = 0 WHERE id = ?', Number(host.room.id));
  const guest = joined(env, host, DRAGON);
  assert.equal(env.lobby.roomRow(Number(host.room.id)).clients, 0);
  guest.call('room.leave', { room: host.room.id });
  host.call('room.leave', { room: host.room.id });
  assert.deepEqual(dimension(env, 'room_projects'), {});
  assert.deepEqual(dimension(env, 'project_platform_mix'), {});
});

test('a third-party client cannot grow a dimension beyond the daily bound', () => {
  const env = makeLobby();
  for (let i = 0; i < 80; i++) greeted(env, { ...LEGACY, client: `Fork${i}`, version: `0.${i}` });
  const versions = dimension(env, 'client_version');
  assert.equal(Object.keys(versions).length, 64 + 1);
  assert.equal(versions.Other, 80 - 64);
});

test('a party report from any project is counted once per room, attributed to the sender\'s project and the room\'s mix', () => {
  const env = makeLobby();
  const host = hosted(env, OPENCROWN);
  joined(env, host, DRAGON);
  assert.equal(host.call('party.report', { classes: [0, 4] }).counted, true);
  assert.equal(host.call('party.report', { classes: [4, 0] }).counted, false);
  assert.equal(host.call('party.report', { classes: [0, 4, 5] }).code, 'bad_request');
  assert.deepEqual(dimension(env, 'party_report_project'), { opencrown: 1 });
  assert.deepEqual(dimension(env, 'party_report_room'), { mixed: 1 });
  assert.deepEqual(dimension(env, 'party_composition'), { 'Fighter+Sorceress': 1 });
});

test('the summary and history stay available when the Shared Online tables fail', () => {
  const lines = [];
  const env = makeLobby({ log: (text) => lines.push(text) });
  greeted(env, OPENCROWN);
  env.lobby.sharedOnline.history = () => { throw new Error('broken'); };
  env.lobby.activeRooms = () => { throw new Error('broken rooms'); };
  assert.deepEqual(env.lobby.metricsHistory(7).shared_online, { error: 'broken' });
  const summary = env.lobby.metricsSummary();
  assert.deepEqual(summary.shared_online, { error: 'broken rooms' });
  assert.equal(summary.live.online, 1);
  assert.equal(lines.filter((l) => /shared online|failed/.test(l)).length, 2);
});

test('the admin page draws the projects\' official icons from fixed artwork, never from client data', () => {
  const official = (path) => readFileSync(new URL(`../../../${path}`, import.meta.url), 'utf8').replace(/\r\n/g, '\n');
  const crown = official('assets/launcher/icons/opencrown.svg');
  const pad = official('packaging/icons/app-icon.svg');
  for (const source of [crown, pad]) {
    const values = [...source.matchAll(/<(?:rect|path|circle|g)\b[^>]*>/g)]
      .flatMap((tag) => [...tag[0].matchAll(/\s(?!style)[a-z-]+="([^"]+)"/g)].map((m) => m[1]));
    assert.ok(values.length >= 4);
    for (const value of values) assert.ok(ADMIN_JS.includes(`'${value}'`), `the admin icon lacks ${value.slice(0, 40)}`);
  }
  for (const fill of [...pad.matchAll(/fill:(#[0-9A-Fa-f]{6})/g)].map((m) => m[1])) assert.ok(ADMIN_JS.includes(`'${fill}'`));
  assert.ok(ADMIN_JS.includes(`box: '${/viewBox="([^"]+)"/.exec(crown)[1]}'`) && ADMIN_JS.includes(`box: '${/viewBox="([^"]+)"/.exec(pad)[1]}'`));
  assert.ok(ADMIN_JS.includes('Object.prototype.hasOwnProperty.call(PROJECT_ART, id)'));
  assert.ok(!/innerHTML|insertAdjacentHTML|DOMParser|data:image|<svg|<img/.test(ADMIN_JS));
  const art = ADMIN_JS.slice(ADMIN_JS.indexOf('var PROJECT_ART'), ADMIN_JS.indexOf('function projectName'));
  assert.ok(art.length > 1000 && !/style/.test(art) && !ADMIN_CSS.includes('data:'));
  assert.ok(!ADMIN_JS.includes('client-crown'));
});

test('the version this port sends is shown as it is, in the strict form, and the platforms it can report are known', () => {
  const cmake = readFileSync(new URL('../../../CMakeLists.txt', import.meta.url), 'utf8');
  const version = /project\(dragons_crown_pro_pc VERSION ([0-9.]+)/.exec(cmake)?.[1];
  assert.match(version, /^\d{1,3}\.\d{1,3}\.\d{1,3}$/);
  assert.equal(reportedVersion(version, DRAGON_CLIENT), version);
  assert.equal(reportedVersion(version, ''), version);
  for (const malformed of ['1.4', 'v2.1.0', '2.1.0-beta', '2.1.0.1', '2.1', '1234.1.1', '<b>2.1.0</b>', ' 2.1.0']) {
    assert.equal(reportedVersion(malformed, DRAGON_CLIENT), '', malformed);
    assert.equal(reportedVersion(malformed, ''), '', malformed);
  }
  for (const platform of ['Windows', 'Linux', 'Steam Deck', 'Android']) assert.equal(reportedPlatform(platform), platform);
});

test('no metrics table, summary or history holds a player address', () => {
  const env = makeLobby();
  const day = metricsDay(env.clock.now);
  const host = hosted(env, { ...OPENCROWN, name: 'HiddenBob' });
  joined(env, host, DRAGON);
  hosted(env, LEGACY);
  env.lobby.observe();
  env.advance(SAMPLE_MS);
  const stored = ['metrics_daily', 'metrics_daily_dimensions', 'metrics_samples', 'client_days', 'client_peaks']
    .map((table) => JSON.stringify(env.host.sql.all(`SELECT * FROM ${table}`))).join('\n');
  const output = JSON.stringify([env.lobby.metricsSummary(), env.lobby.metricsHistory(7)]);
  for (const text of [stored, output]) {
    assert.ok(!/\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b/.test(text), 'a dotted address');
    assert.ok(!text.includes('198.51.') && !text.includes('HiddenBob') && !text.includes(host.account));
  }
});
