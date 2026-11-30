import assert from 'node:assert/strict';
import { test } from 'node:test';

import { LocalHost, sqliteStore } from '../local/host.js';
import { BOSS_IDS, BOSS_TELEMETRY_SCHEMA } from '../src/boss_telemetry.js';
import { PAGE_SIZE, PENDING_MS, RANKING_TTL_MS, periodOf, readQuery } from '../src/leaderboards.js';
import { Lobby } from '../src/lobby.js';
import { makeLobby } from './harness.js';

const GAME = { version: '1.6.0', platform: 'Windows', online_protocol: 1, integrity_flags: 0 };
let serial = 0;
const hex = (n) => (++serial).toString(16).padStart(n, '0');

const win = (fields = {}) => ({
  id: hex(32), kind: 'attempt', format: 1, attempt: hex(32), run: null, run_position: null, boss: 'harpy', class: 'fighter',
  level: 20, difficulty: 'normal', mode: 'solo', humans: 1, npcs: 0, role: 'none', encounter: null, outcome: 'win', timing: 1,
  fight_ticks: 3600, fight_ms: 60000, wall_ms: 61000, integrity: 0, attempt_flags: 0, eligible: true, ineligible: [],
  age_ms: 50, version: '1.6.0', share: false, publish: true, frames_per_tick: 1, ...fields,
});

const run = (fields = {}) => ({
  id: hex(32), kind: 'run', format: 1, run: hex(32), outcome: 'clear', cleared: 20, combat_ms: 1_200_000, timing: 1,
  class: 'elf', level: 40, difficulty: 'hard', mode: 'solo', humans: 1, npcs: 0, role: 'none', integrity: 0, attempt_flags: 0,
  eligible: true, ineligible: [], age_ms: 10, version: '1.6.0', share: false, publish: true, frames_per_tick: 1, ...fields,
});

function player(env, name, fields = {}) {
  const client = env.connect(`198.51.100.${(env.ips = (env.ips ?? 0) + 1)}`);
  const reply = client.hello({ ...GAME, name, ...fields });
  assert.equal(reply.code, 'ok');
  client.friendCode = reply.friend_code;
  return client;
}

function report(client, events) {
  const reply = client.call('boss.report', { events });
  assert.equal(reply.code, 'ok');
  return reply.results;
}

function befriend(a, b) {
  assert.equal(a.call('friends.add', { code: b.friendCode }).state, 'pending');
  assert.equal(b.call('friends.accept', { account: a.account }).code, 'ok');
}

const board = (client, query) => {
  const reply = client.call('leaderboards.rankings', { period: 'all', ...query });
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  return reply;
};
const names = (reply) => reply.rows.map((r) => r.name);
// Rankings are cached a short while; tests that read, report and read again move past the cache.
const later = (env) => env.advance(RANKING_TTL_MS + 1);

test('hello advertises leaderboards; every read needs a sign-in', () => {
  const env = makeLobby();
  const bare = env.connect();
  assert.equal(bare.call('leaderboards.summary').code, 'no_session');
  assert.equal(bare.call('leaderboards.rankings', { board: 'most_wins' }).code, 'no_session');
  const client = env.connect();
  assert.equal(client.hello(GAME).capabilities.leaderboards, 5);
});

test('empty boards answer with no rows, not an error, and the summary counts zero', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const reply = board(a, { board: 'most_wins' });
  assert.deepEqual([reply.total, reply.rows.length, reply.page, reply.pages, reply.me], [0, 0, 0, 1, null]);
  const summary = a.call('leaderboards.summary');
  assert.equal(summary.code, 'ok');
  assert.deepEqual([summary.bosses_defeated, summary.ranked_players, summary.online_players], [0, 0, 1]);
});

test('Statistics On and Online Play Off: shared for statistics only, never ranked', () => {
  const env = makeLobby();
  const a = player(env, 'Alice', { presence: false });
  report(a, [win({ share: true, publish: false })]);
  assert.equal(env.lobby.bossSummary().telemetry.periods.all.wins, 1);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_boss').n, 0);
  assert.equal(board(a, { board: 'most_wins' }).total, 0);
});

test('Online Play On and Statistics Off: ranked, and no private statistic grows', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ share: false, publish: true })]);
  const all = env.lobby.bossSummary().telemetry.periods.all;
  assert.deepEqual([all.attempts, all.wins, all.players.unique], [0, 0, 0]);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_totals').n, 0);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_players').n, 0);
  assert.deepEqual(board(a, { board: 'most_wins' }).rows.map((r) => [r.name, r.wins, r.me]), [['Alice', 1, true]]);
});

test('both On: one event feeds the statistics and the rankings once', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const event = win({ share: true, publish: true });
  report(a, [event]);
  assert.deepEqual(report(a, [event]), [{ id: event.id, status: 'duplicate' }]);
  assert.equal(env.lobby.bossSummary().telemetry.periods.all.wins, 1);
  assert.equal(board(a, { board: 'most_wins' }).rows[0].wins, 1);
});

test('both Off: an event without consent is refused and stores nothing', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const [result] = report(a, [win({ share: false, publish: false })]);
  assert.deepEqual([result.status, result.reason], ['rejected', 'no_consent']);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_events').n, 0);
});

test('results from before publication (Lote 2 clients, no publish field) never rank afterwards', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const old = win();
  delete old.share;
  delete old.publish;
  delete old.frames_per_tick;
  report(a, [old]);
  assert.equal(env.lobby.bossSummary().telemetry.periods.all.wins, 1);
  assert.equal(env.host.sql.get('SELECT publish, stats FROM boss_events').publish, 0);
  assert.equal(board(a, { board: 'most_wins' }).total, 0);
});

test('cheats, Editor changes and unknown integrity keep a win off every board, with a reason the player can read', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ integrity: 1, eligible: false, ineligible: ['save_cheats'] }),
    win({ integrity: 2, eligible: false, ineligible: ['save_editor'] }), win({ integrity: null }),
    win({ attempt_flags: 2, eligible: false, ineligible: ['cheat_used'] }),
    win({ attempt_flags: 1, eligible: false, ineligible: ['cheat_active'] })]);
  assert.equal(board(a, { board: 'most_wins' }).total, 0);
  const me = a.call('leaderboards.me');
  assert.deepEqual([me.notes.cheats, me.notes.editor, me.notes.integrity_unknown], [3, 1, 1]);
  assert.equal(me.wins, 0);
});

test('a cosmetic-only save (integrity 0) ranks; a cheat that was on and turned off before the win still blocks it', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ attempt_flags: 1, eligible: false, ineligible: ['cheat_active'] }), win()]);
  assert.equal(board(a, { board: 'most_wins' }).rows[0].wins, 1);
});

test('a win at Native High Refresh Rate counts, but its time stays off the time boards until verified', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ frames_per_tick: 2, fight_ms: 1000 })]);
  assert.equal(board(a, { board: 'most_wins' }).rows[0].wins, 1);
  assert.equal(board(a, { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' }).total, 0);
  assert.equal(a.call('leaderboards.me').notes.time_unverified, 1);
  const b = player(env, 'Bob');
  report(b, [win({ frames_per_tick: undefined })]);
  later(env);
  assert.equal(board(b, { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' }).total, 0);
});

test('an implausible fight time ranks the win without the time', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ fight_ms: 600000, wall_ms: 1000 })]);
  assert.equal(board(a, { board: 'most_wins' }).rows[0].wins, 1);
  assert.equal(board(a, { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' }).total, 0);
  assert.equal(a.call('leaderboards.me').notes.time_implausible, 1);
});

test('Fastest Boss Kill compares one boss, difficulty and mode; the best time per player with its class, level and date', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(a, [win({ fight_ms: 50000, class: 'elf', level: 30 }), win({ fight_ms: 45000, class: 'wizard', level: 31 }),
    win({ fight_ms: 10000, boss: 'wyvern' }), win({ fight_ms: 1000, difficulty: 'hard' }), win({ fight_ms: 2000, mode: 'solo_npc' })]);
  report(b, [win({ fight_ms: 47000 })]);
  const reply = board(a, { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' });
  assert.deepEqual(reply.rows.map((r) => [r.rank, r.name, r.ms, r.class, r.level]), [[1, 'Alice', 45000, 'wizard', 31],
    [2, 'Bob', 47000, 'fighter', 20]]);
  assert.equal(typeof reply.rows[0].at, 'number');
  assert.equal(board(a, { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo', class: 'elf' }).rows[0].ms, 50000);
  for (const missing of [{ boss: 'all' }, { difficulty: 'all' }, { mode: 'all' }]) {
    const query = { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo', period: 'all', ...missing };
    assert.equal(a.call('leaderboards.rankings', query).code, 'bad_request');
  }
});

test('Most Bosses Defeated sums wins across classes without naming one class for a mixed row', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(a, [win({ class: 'elf' }), win({ class: 'dwarf', boss: 'golem' })]);
  report(b, [win({ class: 'amazon' })]);
  const reply = board(a, { board: 'most_wins' });
  assert.deepEqual(reply.rows.map((r) => [r.name, r.wins, r.class]), [['Alice', 2, null], ['Bob', 1, 'amazon']]);
  assert.deepEqual(names(board(a, { board: 'most_wins', class: 'dwarf' })), ['Alice']);
  assert.deepEqual(names(board(a, { board: 'most_wins', boss: 'golem' })), ['Alice']);
});

test('Boss Mastery counts different bosses out of 20', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, BOSS_IDS.slice(0, 5).map((boss) => win({ boss })).concat([win({ boss: 'harpy' })]));
  const reply = board(a, { board: 'mastery' });
  assert.equal(reply.rows[0].bosses, 5);
  const me = a.call('leaderboards.me');
  assert.deepEqual([me.mastery, me.bosses_total, me.wins], [5, 20, 6]);
});

test('ties are deterministic: the earlier result ranks first, and the order never changes between reads', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(b, [win({ fight_ms: 40000 })]);
  env.advance(1000);
  report(a, [win({ fight_ms: 40000 })]);
  const query = { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' };
  assert.deepEqual(names(board(a, query)), ['Bob', 'Alice']);
  later(env);
  assert.deepEqual(names(board(a, query)), ['Bob', 'Alice']);
  assert.deepEqual(names(board(a, { board: 'most_wins' })), ['Bob', 'Alice']);
});

test('pages hold PAGE_SIZE rows; Find Me opens the page with the player, also far down', () => {
  const env = makeLobby({ local: true });
  const players = [];
  for (let i = 0; i < PAGE_SIZE * 2 + 5; i++) {
    const p = player(env, `P${i}`);
    report(p, [win({ fight_ms: 10000 + i * 100 })]);
    players.push(p);
  }
  const last = players.at(-1);
  const query = { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' };
  const first = board(last, query);
  assert.deepEqual([first.total, first.pages, first.rows.length, first.me.rank, first.me.page], [PAGE_SIZE * 2 + 5, 3, PAGE_SIZE, PAGE_SIZE * 2 + 5, 2]);
  const found = board(last, { ...query, find_me: true });
  assert.equal(found.page, 2);
  assert.ok(found.rows.find((r) => r.me && r.rank === PAGE_SIZE * 2 + 5));
  const beyond = board(last, { ...query, page: 99 });
  assert.equal(beyond.page, 2);
  assert.equal(last.call('leaderboards.rankings', { ...query, page: -1 }).code, 'bad_request');
});

test('Friends ranks the player among friends only; an empty friends board is not an error', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const c = player(env, 'Carol');
  report(b, [win(), win()]);
  report(c, [win(), win(), win()]);
  assert.equal(board(a, { board: 'most_wins', scope: 'friends' }).total, 0);
  befriend(a, b);
  report(a, [win()]);
  later(env);
  const reply = board(a, { board: 'most_wins', scope: 'friends' });
  assert.deepEqual(reply.rows.map((r) => [r.rank, r.name, r.friend, r.me]), [[1, 'Bob', true, false], [2, 'Alice', false, true]]);
  assert.equal(a.call('leaderboards.me').friends_rank, 2);
  assert.equal(a.call('leaderboards.me').global_rank, 3);
});

test('This Week and This Month start at UTC boundaries from the lobby clock; All Time keeps everything', () => {
  assert.equal(periodOf('week', Date.UTC(2026, 10, 29, 23, 59)).key, 'w2026-11-23');
  assert.equal(periodOf('week', Date.UTC(2026, 10, 30, 0, 0)).key, 'w2026-11-30');
  assert.deepEqual(periodOf('month', Date.UTC(2026, 11, 31, 12)), { key: 'm2026-12', start: Date.UTC(2026, 11, 1),
    end: Date.UTC(2027, 0, 1) });
  const env = makeLobby();
  env.clock.now = Date.UTC(2026, 10, 29, 23, 0);
  const a = player(env, 'Alice');
  report(a, [win({ age_ms: 3 * 24 * 3600 * 1000 })]);
  env.clock.now = Date.UTC(2026, 10, 30, 1, 0);
  report(a, [win()]);
  assert.equal(board(a, { board: 'most_wins', period: 'week' }).rows[0].wins, 1);
  assert.equal(board(a, { board: 'most_wins', period: 'month' }).rows[0].wins, 2);
  assert.equal(board(a, { board: 'most_wins', period: 'all' }).rows[0].wins, 2);
  env.clock.now = Date.UTC(2027, 5, 1);
  for (let i = 0; i < 4; i++) env.lobby.leaderboards.prune();
  assert.equal(board(a, { board: 'most_wins', period: 'week' }).total, 0);
  assert.equal(board(a, { board: 'most_wins', period: 'all' }).rows[0].wins, 2);
});

test('All Time survives the expiry of the raw events', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win()]);
  env.advance(100 * 24 * 3600 * 1000);
  for (let i = 0; i < 3; i++) env.lobby.bossTelemetry.prune();
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_events').n, 0);
  assert.equal(board(a, { board: 'most_wins' }).rows[0].wins, 1);
});

test('online co-op ranks only when every member reported a clean fight; until then the win waits', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const encounter = hex(24);
  const coop = (fields) => win({ mode: 'online_coop', humans: 2, npcs: 0, encounter, ...fields });
  report(a, [coop({ role: 'host' })]);
  assert.equal(board(a, { board: 'most_wins' }).total, 0);
  assert.equal(a.call('leaderboards.me').pending, 1);
  report(b, [coop({ role: 'guest', share: true, publish: false, outcome: 'death' })]);
  later(env);
  assert.deepEqual(names(board(a, { board: 'most_wins' })), ['Alice']);
  assert.equal(a.call('leaderboards.me').pending, 0);
});

test('one ineligible member keeps the whole online fight off the boards for everyone', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const encounter = hex(24);
  const coop = (fields) => win({ mode: 'online_coop', humans: 2, encounter, ...fields });
  report(a, [coop({ role: 'host' })]);
  report(b, [coop({ role: 'guest', integrity: 2, eligible: false, ineligible: ['save_editor'] })]);
  assert.equal(board(a, { board: 'most_wins' }).total, 0);
  assert.equal(a.call('leaderboards.me').notes.party, 1);
  const late = coop({ role: 'host' });
  report(a, [{ ...late, encounter }]);
  assert.equal(a.call('leaderboards.me').notes.party, 2);
});

test('an unconfirmed online result expires as a party note instead of ranking', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ mode: 'online_coop', humans: 3, encounter: hex(24) })]);
  env.advance(PENDING_MS + 1);
  env.lobby.leaderboards.prune();
  const me = a.call('leaderboards.me');
  assert.deepEqual([me.pending, me.notes.party, me.wins], [0, 1, 0]);
});

test('Fight All: Fastest Clear needs a full clean clear, Most Clears counts them, Best Progress takes any outcome', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(a, [run({ combat_ms: 1_000_000 }), run({ combat_ms: 900_000 }), run({ outcome: 'death', cleared: 12, combat_ms: 5 })]);
  report(b, [run({ outcome: 'death', cleared: 19 }), run({ combat_ms: 800_000, frames_per_tick: 2 })]);
  const fastest = board(a, { board: 'fa_fastest', difficulty: 'hard', mode: 'solo' });
  assert.deepEqual(fastest.rows.map((r) => [r.name, r.ms]), [['Alice', 900_000]]);
  assert.deepEqual(board(a, { board: 'fa_clears' }).rows.map((r) => [r.name, r.clears]), [['Alice', 2], ['Bob', 1]]);
  assert.deepEqual(board(a, { board: 'fa_progress' }).rows.map((r) => [r.name, r.progress]), [['Alice', 20], ['Bob', 20]]);
  const me = a.call('leaderboards.me');
  assert.deepEqual(me.fight_all, { clears: 2, best_ms: 900_000, best_progress: 20 });
});

test('a Fight All run with a cheat at any step never ranks, even when the run itself reports clean', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const id = hex(32);
  report(a, [win({ run: id, run_position: 0, share: true, attempt_flags: 2, eligible: false, ineligible: ['cheat_used'] }),
    run({ run: id })]);
  assert.equal(board(a, { board: 'fa_clears' }).total, 0);
  assert.equal(a.call('leaderboards.me').notes.cheats, 2);
});

test('an online Fight All run waits for every fight of the run to be confirmed', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const id = hex(32);
  const keys = [hex(24), hex(24)];
  const fight = (key, i, fields = {}) => win({ mode: 'online_coop', humans: 2, encounter: key, run: id, run_position: i,
    boss: BOSS_IDS[i], ...fields });
  report(a, [fight(keys[0], 0), fight(keys[1], 1), run({ run: id, mode: 'online_coop', humans: 2, outcome: 'death', cleared: 2 })]);
  assert.equal(board(a, { board: 'fa_progress' }).total, 0);
  report(b, [fight(keys[0], 0, { run: hex(32) })]);
  later(env);
  assert.equal(board(a, { board: 'fa_progress' }).total, 0);
  report(b, [fight(keys[1], 1, { run: hex(32) })]);
  later(env);
  assert.deepEqual(board(a, { board: 'fa_progress' }).rows.map((r) => [r.name, r.progress]), [['Alice', 2]]);
});

test('filters are validated; unknown boards, bosses, classes and modes are refused', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  for (const bad of [{ board: 'nope' }, { board: 'most_wins', class: 'paladin' }, { board: 'most_wins', boss: 'dragon' },
    { board: 'most_wins', mode: 'unknown' }, { board: 'most_wins', period: 'year' }, { board: 'most_wins', scope: 'world' },
    { board: 'most_wins', find_me: 'yes' }, { board: 'most_wins', page: 1.5 }]) {
    assert.equal(a.call('leaderboards.rankings', bad).code, 'bad_request', JSON.stringify(bad));
  }
  assert.throws(() => readQuery({ board: 'fastest', boss: 'harpy' }));
  assert.equal(readQuery({ board: 'mastery', boss: 'harpy' }).boss, -1);
});

test('public rows carry no account, secret, address or friend code, and the default name is an alias', () => {
  const env = makeLobby();
  const a = player(env, 'Player');
  const b = player(env, 'Bob');
  befriend(a, b);
  report(a, [win()]);
  report(b, [win()]);
  const texts = [JSON.stringify(board(a, { board: 'most_wins' })), JSON.stringify(a.call('leaderboards.me')),
    JSON.stringify(a.call('leaderboards.summary')), JSON.stringify(a.call('leaderboards.community'))];
  for (const text of texts) {
    for (const secret of [a.account, b.account, a.secret, a.ip, b.ip, a.friendCode, b.friendCode]) {
      assert.ok(!text.includes(secret), `${secret} in ${text.slice(0, 80)}`);
    }
  }
  assert.match(board(a, { board: 'most_wins' }).rows.find((r) => r.me).name, /^Player-[0-9A-F]{4}$/);
});

test('a rename shows at once in the rankings; another identity is another player', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win()]);
  assert.equal(board(a, { board: 'most_wins' }).rows[0].name, 'Alice');
  a.drop();
  const renamed = env.connect('198.51.100.90');
  Object.assign(renamed, { account: a.account, secret: a.secret });
  assert.equal(renamed.hello({ ...GAME, name: 'Alicia' }).code, 'ok');
  assert.equal(board(renamed, { board: 'most_wins' }).rows[0].name, 'Alicia');
  const other = player(env, 'Zed');
  const reply = board(other, { board: 'most_wins' });
  assert.deepEqual([reply.me, reply.rows[0].me], [null, false]);
});

test('community statistics separate live activity, individual wins and collective online wins', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const encounter = hex(24);
  report(a, [win({ share: true, publish: false, mode: 'online_coop', humans: 2, encounter, attempt_flags: 2, eligible: false,
    ineligible: ['cheat_used'] })]);
  report(b, [win({ share: true, publish: false, mode: 'online_coop', humans: 2, encounter })]);
  const c = a.call('leaderboards.community');
  assert.equal(c.code, 'ok');
  assert.deepEqual([c.community.individual_wins, c.community.online_fights_won, c.community.players], [2, 1, 2]);
  assert.equal(c.online.players_online, 2);
  assert.equal(c.hardest_min_sample, 20);
  assert.deepEqual(c.most_defeated, [{ boss: 'harpy', wins: 2 }]);
  assert.equal(typeof c.since, 'number');
});

test('My Records classifies no account: the sign-in integrity never reaches it, old or new client', () => {
  const env = makeLobby();
  const a = player(env, 'Alice', { integrity_flags: 2 });
  assert.equal(a.call('leaderboards.me').code, 'ok');
  assert.ok(!('integrity' in a.call('leaderboards.me')));
  const b = env.connect('198.51.100.200');
  b.hello({ version: '1.6.0', name: 'Old' });
  assert.ok(!('integrity' in b.call('leaderboards.me')));
});

test('reads are rate limited per account', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  let refused = 0;
  for (let i = 0; i < 60; i++) if (a.call('leaderboards.summary').code === 'limit') refused += 1;
  assert.ok(refused > 0);
});

test('an existing database gains the new columns; its stored results stay private statistics', () => {
  const store = sqliteStore();
  store.run(BOSS_TELEMETRY_SCHEMA[0]);
  store.run(`INSERT INTO boss_events (id, account, received, kind, boss, class, difficulty, mode, humans, role, outcome, fight_ms,
    timing, integrity, eligible, reasons, run, run_position, cleared, encounter, late, version) VALUES ('${'a'.repeat(32)}', '42', 1,
    0, 0, 0, 0, 1, 1, 0, 0, 50000, 1, 0, 1, 0, '', -1, -1, '', 0, '1.6.0')`);
  const host = new LocalHost(store, { now: () => 1_700_000_000_000, log: (text) => { throw new Error(text); } });
  const lobby = new Lobby(host, {});
  const row = store.get('SELECT stats, publish FROM boss_events');
  assert.deepEqual([row.stats, row.publish], [1, 0]);
  assert.equal(store.get('SELECT COUNT(*) AS n FROM lb_boss').n, 0);
  assert.equal(lobby.bossTelemetry.summary('all').attempts, 0);
  new Lobby(host, {});
  assert.equal(store.all('PRAGMA table_info(boss_events)').filter((c) => c.name === 'stats').length, 1);
});

test('a restarted Durable Object serves the same boards from SQL', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [win({ fight_ms: 30000 })]);
  const restarted = new Lobby(env.host, {});
  const reply = restarted.leaderboards.rankings(a.account, { board: 'fastest', boss: 'harpy', difficulty: 'normal', mode: 'solo' });
  assert.deepEqual(reply.rows.map((r) => [r.name, r.ms, r.me]), [['Alice', 30000, true]]);
});

test('a reconnect resends a waiting result: deduplicated, ranked once', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const event = win();
  report(a, [event]);
  a.drop();
  const again = env.connect('198.51.100.77');
  again.account = a.account;
  again.secret = a.secret;
  assert.equal(again.hello({ ...GAME, name: 'Alice' }).code, 'ok');
  assert.equal(report(again, [event])[0].status, 'duplicate');
  assert.equal(board(again, { board: 'most_wins' }).rows[0].wins, 1);
});
