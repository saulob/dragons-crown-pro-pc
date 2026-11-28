import assert from 'node:assert/strict';
import { test } from 'node:test';

import { makeLobby } from './harness.js';

const GAME = { version: '1.6.0', platform: 'Windows', online_protocol: 1, integrity_flags: 0 };
const NP = 'NPWR12345_00';
let serial = 0;
const hex32 = () => (++serial).toString(16).padStart(32, 'a');

const common = (fields) => ({ id: hex32(), format: 1, age_ms: 10, version: '1.6.0', share: false, publish: true, integrity: 0,
  attempt_flags: 0, eligible: true, ineligible: [], ...fields });
const stage = (fields = {}) => common({ kind: 'stage', round: 3, outcome: 'clear', class: 'elf', level: 20, mode: 'solo', ...fields });
const trophy = (fields = {}) => common({ kind: 'trophy', np: NP, trophy: 5, grade: 'bronze', ...fields });
const joined = (fields = {}) => common({ kind: 'trophy_set', np: NP, trophies: 49, ...fields });

function player(env, name) {
  const client = env.connect(`198.51.100.${(env.ips = (env.ips ?? 0) + 1)}`);
  const reply = client.hello({ ...GAME, name });
  assert.equal(reply.code, 'ok');
  client.friendCode = reply.friend_code;
  return client;
}

const report = (client, events) => {
  const reply = client.call('boss.report', { events });
  assert.equal(reply.code, 'ok');
  return reply.results;
};
const board = (client, query) => {
  const reply = client.call('leaderboards.rankings', { period: 'all', ...query });
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  return reply;
};

test('stages: cleared, played and highest level rank clean published stage ends', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(a, [stage(), stage({ outcome: 'fail', level: 22 }), stage({ outcome: 'left' })]);
  report(b, [stage({ class: 'dwarf', level: 30 }), stage({ class: 'dwarf' })]);
  assert.deepEqual(board(a, { board: 'stages_cleared' }).rows.map((r) => [r.name, r.count]), [['Bob', 2], ['Alice', 1]]);
  assert.deepEqual(board(a, { board: 'stages_played' }).rows.map((r) => [r.name, r.count]), [['Alice', 3], ['Bob', 2]]);
  assert.deepEqual(board(a, { board: 'highest_level' }).rows.map((r) => [r.name, r.level, r.class]),
    [['Bob', 30, 'dwarf'], ['Alice', 22, 'elf']]);
  assert.deepEqual(board(a, { board: 'stages_cleared', class: 'elf' }).rows.map((r) => r.name), ['Alice']);
  const me = a.call('leaderboards.me');
  assert.deepEqual(me.players, { stages_played: 3, stages_cleared: 1, best_level: 22, classes: ['elf'], favorite: 'elf',
    rank: 2 });
});

test('stage ends are never statistics only: without publish they are refused and stored nowhere', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const [result] = report(a, [stage({ publish: false, share: true })]);
  assert.deepEqual([result.status, result.reason], ['rejected', 'no_consent']);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_player').n, 0);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_events').n, 0);
});

test('a stage with cheats, Editor changes or unknown integrity never ranks and leaves a note', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [stage({ integrity: 1, eligible: false, ineligible: ['save_cheats'] }), stage({ integrity: null }),
    stage({ attempt_flags: 2, eligible: false, ineligible: ['cheat_used'] })]);
  assert.equal(board(a, { board: 'stages_played' }).total, 0);
  const notes = a.call('leaderboards.me').notes;
  assert.deepEqual([notes.cheats, notes.integrity_unknown], [2, 1]);
});

test('a resent stage or trophy counts once; a trophy reported twice by new events still counts once', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const event = stage();
  report(a, [event]);
  assert.equal(report(a, [event])[0].status, 'duplicate');
  report(a, [trophy(), trophy()]);
  assert.equal(board(a, { board: 'stages_cleared' }).rows[0].count, 1);
  assert.equal(board(a, { board: 'trophy_hunters', np: NP }).rows[0].total, 1);
});

test('Top Trophy Hunters: totals per grade, ties by platinum then gold, then the earlier hunter', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const c = player(env, 'Carol');
  report(a, [trophy({ trophy: 1, grade: 'gold' }), trophy({ trophy: 2, grade: 'bronze' })]);
  report(b, [trophy({ trophy: 0, grade: 'platinum' }), trophy({ trophy: 2, grade: 'bronze' })]);
  env.advance(1000);
  report(c, [trophy({ trophy: 0, grade: 'platinum' }), trophy({ trophy: 3, grade: 'bronze' })]);
  const rows = board(a, { board: 'trophy_hunters', np: NP }).rows;
  assert.deepEqual(rows.map((r) => [r.name, r.platinum, r.gold, r.bronze, r.total]),
    [['Bob', 1, 0, 1, 2], ['Carol', 1, 0, 1, 2], ['Alice', 0, 1, 1, 2]]);
  assert.equal(a.call('leaderboards.rankings', { board: 'trophy_hunters' }).code, 'bad_request');
  assert.equal(a.call('leaderboards.rankings', { board: 'trophy_hunters', np: 'NPWR1' }).code, 'bad_request');
});

test('player search finds matches with their real ranks, Unicode-safe, without exposing accounts', () => {
  const env = makeLobby();
  const names = ['Zed', 'Alice', 'Alicia', 'Bob'];
  const clients = names.map((n) => player(env, n));
  clients.forEach((c, i) => report(c, Array.from({ length: 4 - i }, () => stage())));
  const found = board(clients[0], { board: 'stages_cleared', search: 'ali' });
  assert.deepEqual(found.rows.map((r) => [r.rank, r.name]), [[2, 'Alice'], [3, 'Alicia']]);
  assert.equal(found.total, 2);
  assert.equal(board(clients[0], { board: 'stages_cleared', search: '100%_' }).total, 0);
  assert.equal(board(clients[0], { board: 'stages_cleared', search: 'ção' }).total, 0);
  assert.equal(clients[0].call('leaderboards.rankings', { board: 'stages_cleared', search: 'x'.repeat(17) }).code, 'bad_request');
  assert.ok(!JSON.stringify(found).includes(clients[1].account));
});

test('a busy reader is told to wait but is never closed as abusive', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  let limited = 0;
  for (let i = 0; i < 55; i++) if (a.call('leaderboards.summary').code === 'limit') limited += 1;
  assert.ok(limited >= 10);
  assert.equal(a.call('leaderboards.summary').retry_ms, 1000);
  assert.equal(a.closedWith, null);
  assert.equal(a.call('friends.list').code, 'ok');
});

test('the summary counts ranked players across boards and names ranked boss wins apart', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(a, [stage()]);
  report(b, [trophy()]);
  const s = a.call('leaderboards.summary');
  assert.deepEqual([s.ranked_players, s.stages_cleared, s.clean_trophy_unlocks, s.ranked_boss_wins], [2, 1, 1, 0]);
  const c = a.call('leaderboards.community');
  assert.deepEqual(c.ranked_classes, [{ class: 'elf', players: 1 }]);
  assert.ok(Array.isArray(c.difficulties));
});

test('This Week keeps stage counts apart from All Time', () => {
  const env = makeLobby();
  env.clock.now = Date.UTC(2026, 10, 29, 12);
  const a = player(env, 'Alice');
  report(a, [stage()]);
  env.clock.now = Date.UTC(2026, 10, 30, 12);
  report(a, [stage()]);
  assert.equal(board(a, { board: 'stages_cleared', period: 'week' }).rows[0].count, 1);
  assert.equal(board(a, { board: 'stages_cleared', period: 'all' }).rows[0].count, 2);
});

test('Leaderboard Participation off hides every published record, closes the boards to the account, and keeps the records', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  befriend(a, b);
  report(a, [stage(), stage(), trophy()]);
  report(b, [stage()]);
  assert.deepEqual(board(b, { board: 'stages_cleared' }).rows.map((r) => r.name), ['Alice', 'Bob']);
  assert.deepEqual(a.call('leaderboards.participation', { visible: false }).visible, false);
  assert.deepEqual(board(b, { board: 'stages_cleared' }).rows.map((r) => r.name), ['Bob']);
  assert.deepEqual(board(b, { board: 'stages_cleared', scope: 'friends' }).rows.map((r) => r.name), ['Bob']);
  assert.equal(board(b, { board: 'stages_cleared', search: 'Ali' }).total, 0);
  assert.equal(board(b, { board: 'trophy_hunters', np: NP }).total, 0);
  assert.equal(b.call('leaderboards.summary').ranked_players, 1);
  assert.equal(b.call('leaderboards.trophies', { np: NP }).participants, 0);
  // Asking the boards directly is refused, quietly: the socket and the rest of online play stay up.
  for (const query of [{ board: 'stages_cleared' }, { board: 'stages_cleared', find_me: true }, { board: 'trophy_hunters', np: NP }]) {
    assert.equal(a.call('leaderboards.rankings', { period: 'all', ...query }).code, 'not_participating');
  }
  assert.equal(a.call('leaderboards.trophies', { np: NP }).code, 'not_participating');
  assert.equal(a.closedWith, null);
  assert.equal(a.call('friends.list').code, 'ok');
  const me = a.call('leaderboards.me');
  assert.deepEqual([me.code, me.participating, me.players.stages_cleared], ['ok', false, 2]);
  // Results while off are never published, then or later.
  report(a, [stage()]);
  a.call('leaderboards.participation', { visible: true });
  assert.deepEqual(board(b, { board: 'stages_cleared' }).rows.map((r) => [r.name, r.count]), [['Alice', 2], ['Bob', 1]]);
  assert.equal(board(b, { board: 'trophy_hunters', np: NP }).total, 1);
});

test('participation is persisted per account, sent in the hello, and survives a restart and another identity', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [stage()]);
  a.drop();
  const again = env.connect('198.51.100.90');
  Object.assign(again, { account: a.account, secret: a.secret });
  assert.equal(again.hello({ ...GAME, name: 'Alice', leaderboard_participation: false }).code, 'ok');
  const other = player(env, 'Zed');
  assert.equal(board(other, { board: 'stages_cleared' }).total, 0);
  const restarted = new (env.lobby.constructor)(env.host, {});
  assert.equal(restarted.leaderboards.participating(a.account), false);
  assert.equal(restarted.leaderboards.participating(other.account), true);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_player WHERE account = ?', a.account).n > 0, true);
});

function befriend(a, b) {
  assert.equal(a.call('friends.add', { code: b.friendCode }).state, 'pending');
  assert.equal(b.call('friends.accept', { account: a.account }).code, 'ok');
}

const ids = (list) => {
  const digits = new Array(32).fill(0);
  for (const id of list) digits[31 - (id >> 2)] |= 1 << (id & 3);
  return digits.map((d) => d.toString(16)).join('');
};
const GRADES = [[0, 1], [1, 2], [2, 3], [3, 4], [4, 4], [5, 4], [6, 4], [7, 4], [8, 4], [9, 4]];
const sync = (client, list, fields = {}) => client.call('leaderboards.collection', { np: NP, format: 1, total: 49, mask: ids(list),
  grades: GRADES, times: list.map((id) => [id, 1_700_000_000 + id]), integrity: 0, ...fields });

test('a first sync shares the whole collection, old trophies included; an identical one writes nothing', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const first = sync(a, [1, 2, 3, 40]);
  assert.deepEqual([first.code, first.changed, first.count], ['ok', true, 4]);
  const before = env.host.sql.get('SELECT synced FROM lb_trophy_sync').synced;
  env.advance(60_000);
  const again = a.call('leaderboards.collection', { np: NP, format: 1, total: 49, mask: ids([1, 2, 3, 40]),
    times: [[1, 1_700_000_001], [2, 1_700_000_002], [3, 1_700_000_003], [40, 1_700_000_040]] });
  assert.deepEqual([again.changed, again.count], [false, 4]);
  assert.equal(env.host.sql.get('SELECT synced FROM lb_trophy_sync').synced, before);
  const row = board(a, { board: 'trophy_collection', np: NP }).rows[0];
  assert.deepEqual([row.name, row.total, row.gold, row.silver, row.bronze, row.completion], ['Alice', 4, 1, 1, 1, 4 / 49]);
});

test('an older or restored local file never takes a shared trophy away', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [1, 2, 3]);
  const older = sync(a, [1]);
  assert.deepEqual([older.changed, older.count], [false, 3]);
  assert.equal(sync(a, [1, 7]).count, 4);
});

test('empty and complete collections: 0 and 49 trophies, the Platinum counted', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  assert.equal(sync(a, []).count, 0);
  assert.equal(sync(b, Array.from({ length: 49 }, (_, i) => i)).count, 49);
  const stats = a.call('leaderboards.trophies', { np: NP });
  assert.deepEqual([stats.participants, stats.hunters, stats.platinum_players, stats.trophy_count], [2, 1, 1, 49]);
  assert.equal(stats.average_completion, 0.5);
  assert.ok(stats.trophies.every((t) => t.rate === 0.5 && t.players <= stats.participants));
  assert.deepEqual(board(a, { board: 'trophy_collection', np: NP }).rows.map((r) => r.name), ['Bob']);
});

test('popularity: holders over every public synced collection of the set, never above the population', () => {
  const env = makeLobby();
  const [a, b, c, d] = ['Alice', 'Bob', 'Carol', 'Dan'].map((n) => player(env, n));
  sync(a, [1, 2]);
  sync(b, [1]);
  sync(c, []);
  sync(d, [1, 2, 3], { total: 50 });
  const stats = a.call('leaderboards.trophies', { np: NP });
  assert.equal(stats.participants, 3);
  assert.deepEqual(stats.trophies.map((t) => [t.trophy, t.players, t.rate]), [[1, 2, 2 / 3], [2, 1, 1 / 3]]);
  const other = a.call('leaderboards.trophies', { np: 'NPWR99999_00' });
  assert.deepEqual([other.participants, other.trophies.length, other.average_completion], [0, 0, null]);
});

test('a new clean unlock from the game joins the synced collection and ranks apart as a Clean Trophy Unlock', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  sync(a, [1, 2]);
  report(a, [trophy({ trophy: 9, grade: 'bronze' })]);
  report(b, [trophy({ trophy: 0, grade: 'platinum' })]);
  assert.equal(board(a, { board: 'trophy_collection', np: NP }).rows[0].total, 3);
  assert.deepEqual(board(a, { board: 'trophy_hunters', np: NP }).rows.map((r) => [r.name, r.total]), [['Bob', 1], ['Alice', 1]]);
  // Without a synced collection an unlock is a ranked unlock only: the collection population stays the synced players.
  assert.equal(a.call('leaderboards.trophies', { np: NP }).participants, 1);
  // A cheat or an unknown integrity never makes a ranked unlock, and the collection is not punished for it.
  report(a, [trophy({ trophy: 12, integrity: 1, eligible: false, ineligible: ['save_cheats'] })]);
  assert.equal(board(a, { board: 'trophy_collection', np: NP }).rows.find((r) => r.name === 'Alice').total, 3);
});

test('invalid collections are refused and counted as sync failures', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  for (const bad of [{ mask: 'zz' }, { total: 0 }, { total: 129 }, { format: 2 }, { mask: ids([60]) }, { grades: [[1, 9]] },
    { times: [[1, -5]] }, { np: 'NPWR1' }]) {
    assert.equal(sync(a, [1], bad).code, 'bad_request', JSON.stringify(bad));
  }
  assert.ok(env.lobby.trophySyncFailures() >= 7);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_trophy_sync').n, 0);
});

test('participation off removes the collection from the boards and from the percentages; on restores it', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  sync(a, [1, 2]);
  sync(b, [1]);
  a.call('leaderboards.participation', { visible: false });
  assert.equal(sync(a, [1, 2, 3]).code, 'not_participating');
  const hidden = b.call('leaderboards.trophies', { np: NP });
  assert.deepEqual([hidden.participants, hidden.trophies.map((t) => [t.trophy, t.rate])], [1, [[1, 1]]]);
  assert.deepEqual(board(b, { board: 'trophy_collection', np: NP }).rows.map((r) => r.name), ['Bob']);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_trophy_sync').n, 2);
  a.call('leaderboards.participation', { visible: true });
  assert.equal(b.call('leaderboards.trophies', { np: NP }).participants, 2);
  assert.equal(sync(a, [1, 2, 3]).count, 3);
  const admin = env.lobby.bossSummary().trophies;
  assert.deepEqual([admin.collections_stored, admin.collections_public, admin.shared_trophies], [2, 2, 4]);
});

test('another identity never inherits a collection; My Records separates the collection from clean unlocks', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const z = player(env, 'Zed');
  sync(a, [1, 2]);
  assert.equal(z.call('leaderboards.me', { np: NP }).trophies.collection, null);
  const mine = a.call('leaderboards.me', { np: NP }).trophies;
  assert.deepEqual([mine.collection.count, mine.collection.rank, mine.total], [2, 1, 0]);
  assert.ok(!JSON.stringify(board(z, { board: 'trophy_collection', np: NP })).includes(a.account));
});
