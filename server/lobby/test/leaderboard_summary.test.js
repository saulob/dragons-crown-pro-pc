import assert from 'node:assert/strict';
import { test } from 'node:test';

import { compoundTerms, LocalHost, MAX_COMPOUND_SELECT, sqliteStore } from '../local/host.js';
import { Lobby } from '../src/lobby.js';
import { Client, makeLobby } from './harness.js';

const GAME = { version: '1.6.0', platform: 'Windows', online_protocol: 1, integrity_flags: 0 };
const NP = 'NPWR12345_00';

function player(env, name, hello = {}) {
  const client = env.connect(`198.51.100.${(env.ips = (env.ips ?? 0) + 1)}`);
  const reply = client.hello({ ...GAME, name, ...hello });
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  return client;
}
const ok = (reply) => {
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  return reply;
};
const character = (n, fields = {}) => ({ id: n.toString(16).padStart(32, 'c'), name: `Hero${n}`, class: 'elf', level: 10,
  difficulty: 'normal', integrity: 0, ...fields });

// The format 3 lobby's leaderboard tables, as production had them before characters and Gold Held.
const FORMAT_3_SCHEMA = [
  `CREATE TABLE lb_player (period TEXT NOT NULL, account TEXT NOT NULL, class INTEGER NOT NULL, played INTEGER NOT NULL,
     cleared INTEGER NOT NULL, best_level INTEGER NOT NULL, level_at INTEGER NOT NULL, cleared_at INTEGER NOT NULL,
     last_at INTEGER NOT NULL, PRIMARY KEY (period, class, account))`,
  `CREATE TABLE lb_trophy_sync (np TEXT NOT NULL, account TEXT NOT NULL, total INTEGER NOT NULL, mask TEXT NOT NULL,
     count INTEGER NOT NULL, platinum INTEGER NOT NULL, gold INTEGER NOT NULL, silver INTEGER NOT NULL, bronze INTEGER NOT NULL,
     times TEXT NOT NULL, integrity INTEGER, reached INTEGER NOT NULL, synced INTEGER NOT NULL, PRIMARY KEY (np, account))`,
  `CREATE TABLE lb_participation (account TEXT PRIMARY KEY, visible INTEGER NOT NULL, changed INTEGER NOT NULL)`,
];

test('the local SQLite holds every query to the Durable Object limit of 5 compound terms, as workerd does', () => {
  assert.equal(MAX_COMPOUND_SELECT, 5);
  const store = sqliteStore();
  const query = (n) => Array.from({ length: n }, (_, i) => `SELECT ${i} AS x`).join(' UNION ');
  assert.equal(compoundTerms(query(5)), 5);
  assert.equal(store.all(query(5)).length, 5);
  assert.throws(() => store.all(query(6)), /too many terms in compound SELECT/);
});

test('summary and community answer on a format 3 database with old and new records, without changing them', () => {
  const sql = sqliteStore();
  for (const statement of FORMAT_3_SCHEMA) sql.run(statement);
  sql.run(`INSERT INTO lb_player VALUES ('all', '111', 2, 7, 5, 31, 1, 1, 1)`);
  sql.run(`INSERT INTO lb_trophy_sync VALUES (?, '111', 49, ?, 5, 0, 1, 1, 3, '[]', NULL, 1, 1)`, NP, '0'.repeat(30) + '1f');
  sql.run(`INSERT INTO lb_participation VALUES ('222', 0, 1)`);
  const now = 1_700_000_000_000;
  const host = new LocalHost(sql, { now: () => now, log: (text) => { throw new Error(text); } });
  const lobby = new Lobby(host, {});
  assert.equal(lobby.leaderboards.rankedPlayers(), 1);
  const env = { lobby, host, connect: (ip) => new Client(lobby, host, ip) };
  const a = player(env, 'Alice');
  const summary = ok(a.call('leaderboards.summary'));
  assert.deepEqual([summary.ranked_players, summary.stages_cleared, summary.trophies_earned, summary.ranked_characters],
    [1, 5, 5, 0]);
  assert.equal(summary.online_players, 1);
  const community = ok(a.call('leaderboards.community'));
  assert.deepEqual(community.classes_of, { characters: [], stages: [{ class: 'elf', n: 7 }], total_characters: 0,
    ranked_characters: 0, most_played_class: 'elf' });
  assert.equal(sql.get(`SELECT played FROM lb_player WHERE account = '111'`).played, 7);
  assert.equal(sql.get('SELECT COUNT(*) AS n FROM lb_trophy_sync').n, 1);
});

test('summary, community and the boards with nothing ranked yet: zeros only where the count is truly zero', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const summary = ok(a.call('leaderboards.summary'));
  assert.deepEqual([summary.ranked_players, summary.stages_cleared, summary.trophies_earned, summary.clean_trophy_unlocks,
    summary.ranked_characters], [0, 0, 0, 0, 0]);
  assert.equal(ok(a.call('leaderboards.community')).classes_of.most_played_class, null);
});

test('summary counts each ranked player once across every board, characters and trophies included', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const c = player(env, 'Cid');
  ok(a.call('leaderboards.characters', { format: 1, characters: [character(1), character(2, { class: 'dwarf' })],
    gold: { amount: 50, integrity: 0 } }));
  ok(b.call('leaderboards.collection', { np: NP, format: 1, total: 49, mask: '0'.repeat(31) + '3' }));
  ok(c.call('leaderboards.characters', { format: 1, characters: [character(3, { integrity: 2 })] }));
  const summary = ok(a.call('leaderboards.summary'));
  assert.deepEqual([summary.ranked_players, summary.ranked_characters, summary.trophies_earned], [2, 2, 2]);
  const community = ok(a.call('leaderboards.community')).classes_of;
  assert.deepEqual([community.total_characters, community.ranked_characters], [3, 2]);
});

test('a part of an answer that fails is left out and logged with its operation; the rest of the answer and other ops go on', () => {
  const logs = [];
  const env = makeLobby({ log: (text) => logs.push(text) });
  const a = player(env, 'Alice');
  env.lobby.leaderboards.classBreakdown = () => {
    throw new Error('boom in classes');
  };
  const community = ok(a.call('leaderboards.community'));
  assert.equal(community.classes_of, null);
  assert.ok(Array.isArray(community.ranked_classes));
  assert.ok(logs.some((line) => line.includes('leaderboards.community.classes_of') && line.includes('boom in classes')));
  ok(a.call('leaderboards.summary'));
  env.lobby.leaderboards.totals = () => {
    throw new Error('boom in totals');
  };
  const summary = ok(a.call('leaderboards.summary'));
  assert.equal(summary.ranked_players, undefined);
  assert.equal(summary.online_players, 1);
  const errors = env.lobby.leaderboardErrors();
  assert.ok(errors.some((e) => e.error.startsWith('leaderboards.summary.totals:boom in totals')));
  assert.ok(errors.some((e) => e.error.startsWith('leaderboards.community.classes_of:boom in classes')));
  ok(a.call('leaderboards.rankings', { board: 'stages_cleared', period: 'all' }));
});

test('a whole read that fails answers unavailable and names its operation in the health keys', () => {
  const logs = [];
  const env = makeLobby({ log: (text) => logs.push(text) });
  const a = player(env, 'Alice');
  env.lobby.leaderboards.mine = () => {
    throw new TypeError('cannot read me');
  };
  assert.equal(a.call('leaderboards.me').code, 'unavailable');
  assert.ok(logs.some((line) => line.startsWith('lobby: leaderboards.me error: TypeError: cannot read me')));
  assert.equal(env.lobby.leaderboardErrors()[0].error, 'leaderboards.me:cannot read me');
  ok(a.call('leaderboards.summary'));
});

test('the boards show the account Online name: a rename shows at once, and nothing is duplicated', () => {
  const env = makeLobby();
  const a = player(env, 'SauloB');
  ok(a.call('leaderboards.characters', { format: 1, characters: [character(1, { name: 'Alberta' })] }));
  const before = ok(a.call('leaderboards.rankings', { board: 'character_level', period: 'all' }));
  assert.deepEqual(before.rows.map((r) => [r.character, r.name]), [['Alberta', 'SauloB']]);
  a.drop();
  const again = env.connect('198.51.100.99');
  Object.assign(again, { account: a.account, secret: a.secret });
  ok(again.hello({ ...GAME, name: 'Saulo2' }));
  env.advance(6_000);
  const after = ok(again.call('leaderboards.rankings', { board: 'character_level', period: 'all' }));
  assert.deepEqual(after.rows.map((r) => [r.character, r.name]), [['Alberta', 'Saulo2']]);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_characters').n, 1);
});

test('a 1.5.1 client that never sent a result appears on no board and in no count', () => {
  const env = makeLobby();
  player(env, 'OldClient', { version: '1.5.1', integrity_flags: undefined });
  const a = player(env, 'Alice');
  for (const board of ['stages_cleared', 'highest_level', 'gold_held', 'character_level', 'most_wins']) {
    assert.equal(ok(a.call('leaderboards.rankings', { board, period: 'all' })).total, 0, board);
  }
  assert.equal(ok(a.call('leaderboards.summary')).ranked_players, 0);
});
