import assert from 'node:assert/strict';
import { test } from 'node:test';

import { PROTECTION } from '../src/abuse.js';
import { BOSS_STATE_ATTR } from '../src/boss_usage.js';
import { BATCH_MAX, BOSS_IDS, EVENT_MAX_AGE_MS, EVENT_RETENTION_MS, HARDEST_MIN_SAMPLE, LATE_MS, readBossEvent, reasonNames }
  from '../src/boss_telemetry.js';
import { BOSS_BATTLE_ATTR } from '../src/lobby.js';
import { LocalHost, sqliteStore } from '../local/host.js';
import { Lobby } from '../src/lobby.js';
import { ROOM, makeLobby } from './harness.js';

const STATS_ONLY = { presence: false, version: '1.6.0', platform: 'Windows', online_protocol: 1 };
let serial = 0;
const hex32 = () => (++serial).toString(16).padStart(32, '0');

const attempt = (fields = {}) => ({
  id: hex32(), kind: 'attempt', format: 1, attempt: hex32(), run: null, run_position: null, boss: 'harpy', class: 'fighter',
  level: 12, difficulty: 'normal', mode: 'solo', humans: 1, npcs: 0, role: 'none', encounter: null, outcome: 'win', timing: 1,
  fight_ticks: 3600, fight_ms: 60000, wall_ms: 61000, integrity: 0, attempt_flags: 0, eligible: true, ineligible: [],
  age_ms: 50, version: '1.6.0', ...fields,
});

const run = (fields = {}) => ({
  id: hex32(), kind: 'run', format: 1, run: hex32(), outcome: 'clear', cleared: 20, combat_ms: 1_200_000, timing: 1,
  class: 'elf', level: 40, difficulty: 'hard', mode: 'solo', humans: 1, npcs: 0, role: 'none', integrity: 0, attempt_flags: 0,
  eligible: true, ineligible: [], age_ms: 10, version: '1.6.0', ...fields,
});

function statsClient(env, ip) {
  const client = env.connect(ip ?? `198.51.100.${(env.ips = (env.ips ?? 0) + 1)}`);
  assert.equal(client.hello(STATS_ONLY).code, 'ok');
  return client;
}

const report = (client, events) => client.call('boss.report', { events });
const periods = (env) => env.lobby.bossSummary().telemetry.periods;

test('a Boss Battle player with Online Play off reports over a statistics-only connection that shows nobody online', () => {
  const env = makeLobby();
  const client = env.connect();
  const hello = client.hello(STATS_ONLY);
  assert.equal(hello.capabilities.boss_telemetry, 1);
  const event = attempt();
  const reply = report(client, [event]);
  assert.equal(reply.code, 'ok');
  assert.deepEqual(reply.results, [{ id: event.id, status: 'accepted' }]);
  assert.equal(env.lobby.liveMetrics().online, 0);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM rooms').n, 0);
  assert.equal(env.lobby.metricsSummary().today.sessions, 0);
  const all = periods(env).all;
  assert.equal(all.attempts, 1);
  assert.equal(all.wins, 1);
  assert.deepEqual(all.players, { unique: 1, solo: 1, multi: 0 });
  assert.equal(env.host.sql.get('SELECT account FROM boss_events').account, client.account);
});

test('the account is always the signed-in one; payload names and ids are ignored', () => {
  const env = makeLobby();
  const client = statsClient(env);
  assert.equal(report(client, [attempt({ account: '424242', name: 'Mallory' })]).code, 'ok');
  const row = env.host.sql.get('SELECT * FROM boss_events');
  assert.equal(row.account, client.account);
  assert.ok(!JSON.stringify(row).includes('Mallory'));
  assert.ok(!JSON.stringify(env.host.sql.all('SELECT * FROM boss_events')).includes(client.ip));
});

test('a report needs a sign-in, and an empty or oversized batch is refused', () => {
  const env = makeLobby();
  const bare = env.connect();
  assert.equal(bare.call('boss.report', { events: [attempt()] }).code, 'no_session');
  const client = statsClient(env);
  assert.equal(report(client, []).code, 'bad_request');
  assert.equal(report(client, Array.from({ length: BATCH_MAX + 1 }, () => attempt())).code, 'bad_request');
  assert.equal(client.call('boss.report', {}).code, 'bad_request');
  assert.equal(periods(env).all.attempts, 0);
});

test('a resent event (retry, reconnect, lost answer) is acknowledged as a duplicate and counted once', () => {
  const env = makeLobby();
  const client = statsClient(env);
  const event = attempt();
  assert.equal(report(client, [event]).results[0].status, 'accepted');
  assert.equal(report(client, [event]).results[0].status, 'duplicate');
  client.drop();
  const again = env.connect();
  again.account = client.account;
  assert.equal(again.hello(STATS_ONLY).code, 'ok');
  assert.equal(report(again, [event]).results[0].status, 'duplicate');
  assert.equal(periods(env).all.attempts, 1);
  const health = env.lobby.bossSummary().telemetry.health;
  assert.equal(health.accepted, 1);
  assert.equal(health.duplicates, 2);
  assert.equal(health.received, 3);
});

test('deduplication survives a Durable Object restart over the same storage', () => {
  const env = makeLobby();
  const client = statsClient(env);
  const event = attempt();
  report(client, [event]);
  const restarted = new Lobby(env.host);
  assert.equal(restarted.bossTelemetry.report(client.account, [event])[0].status, 'duplicate');
  assert.equal(restarted.bossTelemetrySummary().periods.all.attempts, 1);
  assert.equal(restarted.bossSummary().telemetry.since, env.lobby.bossSummary().telemetry.since);
});

test('invalid events are refused one by one with a reason and never stored; good ones in the batch still count', () => {
  const env = makeLobby();
  const client = statsClient(env);
  const bad = [
    { ...attempt(), id: 'xyz' }, { ...attempt(), format: 2 }, { ...attempt(), boss: 'dragon_of_doom' },
    { ...attempt(), outcome: 'victory' }, { ...attempt(), level: 500 }, { ...attempt(), age_ms: EVENT_MAX_AGE_MS + 1 },
    { ...attempt(), fight_ms: -5 }, { ...attempt(), class: 'bard' }, { ...attempt(), integrity: 7 }, 'text', null,
    { ...attempt(), encounter: 'not-hex' }, { ...attempt(), version: 'x'.repeat(40) },
  ];
  const good = attempt();
  const reply = report(client, [...bad, good]);
  assert.equal(reply.code, 'ok');
  const statuses = reply.results.map((r) => r.status);
  assert.deepEqual(statuses, [...bad.map(() => 'rejected'), 'accepted']);
  assert.deepEqual(reply.results.slice(0, 6).map((r) => r.reason), ['bad_id', 'format', 'unknown_boss', 'malformed', 'malformed', 'expired']);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_events').n, 1);
  const health = env.lobby.bossSummary().telemetry.health;
  assert.equal(health.rejected, bad.length);
  assert.equal(health.reasons.malformed > 0, true);
});

test('reports are rate limited per account without a write per refused request', () => {
  const env = makeLobby();
  const client = statsClient(env);
  let limited = 0;
  for (let i = 0; i < PROTECTION.bossReportAccount.burst + 5; i++) if (report(client, [attempt()]).code === 'limit') limited++;
  assert.equal(limited, 5);
  assert.equal(env.lobby.bossSummary().telemetry.health.reasons.rate_limited, 1);
  env.advance(60 * 60 * 1000);
  assert.equal(report(client, [attempt()]).code, 'ok');
});

test('integrity 0, 1, 2, 3 and unknown: only clean, untouched results are eligible', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ integrity: 0 }), attempt({ integrity: 1 }), attempt({ integrity: 2 }), attempt({ integrity: 3 }),
    attempt({ integrity: null })]);
  const rows = env.host.sql.all('SELECT integrity, eligible, reasons FROM boss_events ORDER BY rowid');
  assert.deepEqual(rows.map((r) => [r.integrity, r.eligible]), [[0, 1], [1, 0], [2, 0], [3, 0], [4, 0]]);
  assert.deepEqual(reasonNames(rows[1].reasons), ['save_cheats']);
  assert.deepEqual(reasonNames(rows[2].reasons), ['save_editor']);
  assert.deepEqual(reasonNames(rows[3].reasons), ['save_cheats', 'save_editor']);
  assert.deepEqual(reasonNames(rows[4].reasons), ['integrity_unknown']);
  const all = periods(env).all;
  assert.deepEqual(all.integrity, { clean: 1, cheat: 1, editor: 1, both: 1, unknown: 1 });
  assert.equal(all.eligible, 1);
  assert.equal(all.ineligible, 4);
  for (const name of ['all', 'month']) {
    const { reasons } = periods(env)[name];
    assert.deepEqual([reasons.save_cheats, reasons.save_editor, reasons.integrity_unknown, reasons.cheat_used], [2, 2, 1, 0], name);
  }
});

test('a cheat used during the attempt keeps it ineligible even when the client says eligible; the lobby never upgrades', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ attempt_flags: 2, ineligible: ['cheat_used'], eligible: false }),
    attempt({ attempt_flags: 1, eligible: true }), attempt({ eligible: false, ineligible: [] }),
    attempt({ ineligible: ['a_reason_from_a_newer_client'], eligible: false })]);
  const rows = env.host.sql.all('SELECT eligible, reasons FROM boss_events ORDER BY rowid');
  assert.ok(rows.every((r) => r.eligible === 0));
  assert.deepEqual(reasonNames(rows[0].reasons), ['cheat_used']);
  assert.deepEqual(reasonNames(rows[3].reasons), ['other']);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_records').n, 0);
});

test('a win faster than the wall clock allows, or without a timing, never ranks', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ fight_ms: 60000, wall_ms: 20000 }), attempt({ fight_ms: null }), attempt({ timing: 2 }),
    attempt({ outcome: 'death', fight_ms: null, wall_ms: null })]);
  const rows = env.host.sql.all('SELECT eligible, reasons FROM boss_events ORDER BY rowid');
  assert.deepEqual(reasonNames(rows[0].reasons), ['timing_implausible']);
  assert.deepEqual(reasonNames(rows[1].reasons), ['timing_unknown']);
  assert.deepEqual(reasonNames(rows[2].reasons), ['timing_unknown']);
  assert.equal(rows[3].eligible, 1);
});

test('four players defeating one boss online: one collective win, four individual wins, four records', () => {
  const env = makeLobby();
  const encounter = 'ab'.repeat(12);
  const players = [0, 1, 2, 3].map(() => statsClient(env));
  players.forEach((p, i) => report(p, [attempt({ mode: 'online_coop', humans: 4, npcs: 0, role: i ? 'guest' : 'host', encounter })]));
  const all = periods(env).all;
  assert.equal(all.wins, 4);
  assert.deepEqual(all.encounters, { online_started: 1, online_won: 1 });
  assert.deepEqual(all.players, { unique: 4, solo: 0, multi: 4 });
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_records WHERE scope = 1').n, 4);
  assert.equal(env.lobby.bossTelemetry.encounterEligible(encounter), true);
  assert.equal(periods(env).day.encounters.online_won, 1);
});

test('an online fight with an ineligible or missing participant is not eligible for a cooperative ranking', () => {
  const env = makeLobby();
  const [a, b, c] = [0, 1, 2].map(() => statsClient(env));
  const tainted = 'cd'.repeat(12);
  report(a, [attempt({ mode: 'online_coop', humans: 2, role: 'host', encounter: tainted })]);
  report(b, [attempt({ mode: 'online_coop', humans: 2, role: 'guest', encounter: tainted, integrity: null })]);
  assert.equal(env.lobby.bossTelemetry.encounterEligible(tainted), false);
  const missing = 'ef'.repeat(12);
  report(c, [attempt({ mode: 'online_coop', humans: 3, role: 'host', encounter: missing })]);
  assert.equal(env.lobby.bossTelemetry.encounterEligible(missing), false);
  assert.deepEqual(periods(env).all.encounters, { online_started: 2, online_won: 2 });
});

test('an encounter key only groups online fights: solo and local results never share one', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ mode: 'local_coop', humans: 2, encounter: '12'.repeat(12) })]);
  assert.equal(env.host.sql.get('SELECT encounter FROM boss_events').encounter, '');
  assert.deepEqual(periods(env).all.encounters, { online_started: 0, online_won: 0 });
  assert.deepEqual(periods(env).all.players, { unique: 1, solo: 0, multi: 1 });
});

test('solo and multiplayer players are deduplicated into one unique count', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ mode: 'solo' }), attempt({ mode: 'solo_npc', npcs: 3 }), attempt({ mode: 'online_coop', humans: 2, encounter: '34'.repeat(12) })]);
  for (const name of ['day', 'week', 'month', 'all']) assert.deepEqual(periods(env)[name].players, { unique: 1, solo: 1, multi: 1 }, name);
  const modes = Object.fromEntries(periods(env).all.modes.map((m) => [m.mode, m.attempts]));
  assert.deepEqual(modes, { unknown: 0, solo: 1, solo_npc: 1, local_coop: 0, online_coop: 1 });
});

test('outcomes stay apart; the win rate is wins over wins and deaths only', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt(), attempt({ outcome: 'death', fight_ms: null }), attempt({ outcome: 'death' }),
    attempt({ outcome: 'quit' }), attempt({ outcome: 'interrupted' }), attempt({ outcome: 'unknown' })]);
  const all = periods(env).all;
  assert.deepEqual([all.attempts, all.wins, all.deaths, all.quits, all.interrupted, all.unknown], [6, 1, 2, 1, 1, 1]);
  assert.equal(all.win_rate, 1 / 3);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_records').n, 1);
});

test('Fight All: runs, clears, deaths, quits, completion and progress, and each boss of a run counts once', () => {
  const env = makeLobby();
  const client = statsClient(env);
  const runId = hex32();
  report(client, [attempt({ run: runId, run_position: 0, boss: 'harpy' }), attempt({ run: runId, run_position: 1, boss: 'wyvern' }),
    attempt({ run: runId, run_position: 2, boss: 'doom_beetle', outcome: 'death' })]);
  report(client, [run({ run: runId, outcome: 'death', cleared: 2 }), run({ cleared: 20 }), run({ outcome: 'quit', cleared: 5 })]);
  const fa = periods(env).all.fight_all;
  assert.deepEqual([fa.runs, fa.clears, fa.deaths, fa.quits], [3, 1, 1, 1]);
  assert.equal(fa.completion_rate, 1 / 3);
  assert.equal(fa.average_progress, 27 / 3);
  assert.equal(fa.best_progress, 20);
  assert.equal(periods(env).day.fight_all.runs, 3);
  assert.equal(periods(env).all.attempts, 3);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_run_records').n, 1);
});

test('Hardest Bosses needs the documented minimum sample of concluded results', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ boss: 'golem', outcome: 'death' }), attempt({ boss: 'golem', outcome: 'death' })]);
  assert.deepEqual(periods(env).all.hardest, []);
  for (let sent = 2; sent < HARDEST_MIN_SAMPLE; sent += 2) {
    env.advance(60 * 60 * 1000);
    report(client, [attempt({ boss: 'golem', outcome: 'death' }), attempt({ boss: 'golem' })]);
  }
  const hardest = periods(env).all.hardest;
  assert.equal(hardest.length, 1);
  assert.equal(hardest[0].boss, 'golem');
  assert.equal(hardest[0].wins + hardest[0].deaths, HARDEST_MIN_SAMPLE);
  assert.equal(periods(env).all.most_played[0].players, 1);
});

test('periods: old events leave the 24-hour, 7-day and 30-day figures but stay in All Time', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt()]);
  env.advance(2 * 24 * 3600 * 1000);
  assert.equal(periods(env).day.attempts, 0);
  assert.equal(periods(env).week.attempts, 1);
  env.advance(30 * 24 * 3600 * 1000);
  assert.equal(periods(env).month.attempts, 0);
  assert.equal(periods(env).all.attempts, 1);
});

test('a delivery long after the fight is marked late but counted at its arrival', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ age_ms: LATE_MS + 1 }), attempt()]);
  assert.deepEqual(env.host.sql.all('SELECT late FROM boss_events ORDER BY rowid').map((r) => r.late), [1, 0]);
  assert.equal(env.lobby.bossSummary().telemetry.health.late, 1);
  assert.equal(env.lobby.bossSummary().telemetry.health.versions['1.6.0'], 2);
});

test('retention prunes old events in bounded passes while totals and records stay', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt(), attempt({ mode: 'online_coop', humans: 1, encounter: '56'.repeat(12) })]);
  env.advance(EVENT_RETENTION_MS + 1);
  env.lobby.bossTelemetry.prune();
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_events').n, 0);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_encounters').n, 0);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_encounter_members').n, 0);
  assert.equal(periods(env).all.attempts, 2);
  assert.equal(periods(env).all.encounters.online_won, 1);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_records').n, 2);
});

test('the alarm prunes at most once an hour', () => {
  const env = makeLobby();
  let prunes = 0;
  const prune = env.lobby.bossTelemetry.prune.bind(env.lobby.bossTelemetry);
  env.lobby.bossTelemetry.prune = () => {
    prunes++;
    prune();
  };
  env.lobby.alarm();
  env.lobby.alarm();
  env.clock.now += 3600 * 1000;
  env.lobby.alarm();
  assert.equal(prunes, 2);
});

test('an existing lobby database gains the new tables and keeps every historical Boss Battle counter as it was', () => {
  const store = sqliteStore();
  const clock = { now: 1_700_000_000_000 };
  const host = new LocalHost(store, { now: () => clock.now, log: (t) => { throw new Error(t); } });
  for (const name of ['boss_events', 'boss_totals']) host.sql.run(`DROP TABLE IF EXISTS ${name}`);
  host.sql.run('CREATE TABLE boss_plays (boss INTEGER PRIMARY KEY, plays INTEGER NOT NULL)');
  host.sql.run('CREATE TABLE boss_parties (id INTEGER PRIMARY KEY CHECK (id = 1), created INTEGER NOT NULL)');
  host.sql.run('CREATE TABLE boss_users (account TEXT PRIMARY KEY)');
  host.sql.run('INSERT INTO boss_plays VALUES (0, 9), (18, 4)');
  host.sql.run('INSERT INTO boss_parties VALUES (1, 4)');
  host.sql.run("INSERT INTO boss_users VALUES ('11'), ('22')");
  const lobby = new Lobby(host);
  assert.deepEqual(lobby.bossSummary().totals, { parties_created: 4, plays: 13, users: 2 });
  const telemetry = lobby.bossSummary().telemetry;
  assert.equal(telemetry.periods.all.attempts, 0);
  assert.equal(telemetry.since, clock.now);
  clock.now += 1000;
  const again = new Lobby(host);
  assert.deepEqual(again.bossSummary().totals, { parties_created: 4, plays: 13, users: 2 });
  assert.equal(again.bossSummary().telemetry.since, telemetry.since);
});

test('legacy Boss Battle Online counters move only with room activity, never with shared results', () => {
  const env = makeLobby();
  const client = statsClient(env);
  report(client, [attempt({ mode: 'online_coop', humans: 2, encounter: '78'.repeat(12) })]);
  assert.deepEqual(env.lobby.bossSummary().totals, { parties_created: 0, plays: 0, users: 0 });
});

test('a telemetry storage failure answers unavailable and the lobby keeps serving rooms', () => {
  const logs = [];
  const env = makeLobby({ log: (t) => logs.push(t) });
  const client = statsClient(env);
  env.host.sql.run('DROP TABLE boss_totals');
  assert.equal(report(client, [attempt()]).code, 'unavailable');
  assert.ok(logs.some((l) => l.includes('Boss Battle telemetry error')));
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM boss_events').n, 0);
  const host = env.connect('203.0.113.50');
  assert.equal(host.hello({ online_protocol: 1, boss_battle_session: true }).code, 'ok');
  const created = host.call('room.create', { ...ROOM, ints: [...ROOM.ints, [BOSS_BATTLE_ATTR, 1]] });
  assert.equal(created.code, 'ok');
  assert.equal(host.call('room.set_internal', { room: created.room.id, bin_int: [[BOSS_STATE_ATTR, '0102000001000000']] }).code, 'ok');
  assert.ok(env.lobby.bossSummary().stats_write_failures >= 1);
});

test('an event is readable on its own: ids are hex, bosses are the twenty stable ids', () => {
  assert.equal(BOSS_IDS.length, 20);
  assert.equal(BOSS_IDS[19], 'demon_king');
  const { row } = readBossEvent(attempt({ boss: 'demon_king', class: 'wizard', difficulty: 'ultimate' }));
  assert.deepEqual([row.boss, row.class, row.difficulty], [19, 5, 3]);
});
