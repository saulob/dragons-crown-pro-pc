import assert from 'node:assert/strict';
import { test } from 'node:test';

import { Leaderboards, LEADERBOARDS_FORMAT } from '../src/leaderboards.js';
import { makeLobby } from './harness.js';

const GAME = { version: '1.6.0', platform: 'Windows', online_protocol: 1, integrity_flags: 0 };
const NP = 'NPWR12345_00';
let serial = 0;
const hex32 = () => (++serial).toString(16).padStart(32, 'a');
const charId = (n) => n.toString(16).padStart(32, 'c');

const common = (fields) => ({ id: hex32(), format: 1, age_ms: 10, version: '1.6.0', share: false, publish: true, integrity: 0,
  attempt_flags: 0, eligible: true, ineligible: [], ...fields });
const stage = (fields = {}) => common({ kind: 'stage', round: 3, outcome: 'clear', class: 'elf', level: 20, mode: 'solo', ...fields });

function player(env, name, hello = {}) {
  const client = env.connect(`198.51.100.${(env.ips = (env.ips ?? 0) + 1)}`);
  const reply = client.hello({ ...GAME, name, ...hello });
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  client.friendCode = reply.friend_code;
  return client;
}

const character = (n, fields = {}) => ({ id: charId(n), name: `Hero${n}`, class: 'fighter', level: 10, difficulty: 'normal',
  integrity: 0, ...fields });
const sync = (client, characters, gold = null) => {
  const reply = client.call('leaderboards.characters', { format: 1, characters, gold });
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  return reply;
};
const board = (client, query) => {
  const reply = client.call('leaderboards.rankings', { period: 'all', ...query });
  assert.equal(reply.code, 'ok', JSON.stringify(reply));
  return reply;
};
const report = (client, events) => {
  const reply = client.call('boss.report', { events });
  assert.equal(reply.code, 'ok');
  return reply.results;
};

test('the lobby advertises the current Leaderboards format on every greeting, a reconnect included', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  assert.equal(LEADERBOARDS_FORMAT, 6);
  a.drop();
  const again = env.connect('198.51.100.77');
  Object.assign(again, { account: a.account, secret: a.secret });
  assert.equal(again.hello({ ...GAME, name: 'Alice' }).capabilities.leaderboards, LEADERBOARDS_FORMAT);
  const restarted = new (env.lobby.constructor)(env.host, {});
  assert.equal(typeof restarted.leaderboards.syncCharacters, 'function');
  for (const table of ['lb_characters', 'lb_gold']) {
    assert.ok(env.host.sql.get(`SELECT name FROM sqlite_master WHERE type = 'table' AND name = ?`, table), table);
  }
});

test('characters rank one by one: several per account, all classes, class and difficulty filters', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  sync(a, [character(1, { class: 'elf', level: 40, name: 'Lia' }), character(2, { class: 'dwarf', level: 25, name: 'Grum' })]);
  sync(b, [character(3, { class: 'sorceress', level: 60, name: 'Mira', difficulty: 'infernal' }),
    character(4, { class: 'wizard', level: 5, difficulty: null })]);
  const all = board(a, { board: 'character_level' });
  assert.deepEqual(all.rows.map((r) => [r.character, r.name, r.class, r.level, r.difficulty]), [
    ['Mira', 'Bob', 'sorceress', 60, 'infernal'], ['Lia', 'Alice', 'elf', 40, 'normal'], ['Grum', 'Alice', 'dwarf', 25, 'normal'],
    ['Hero4', 'Bob', 'wizard', 5, null]]);
  assert.deepEqual(all.me, { rank: 2, page: 0 });
  assert.deepEqual(board(a, { board: 'character_level', class: 'dwarf' }).rows.map((r) => r.character), ['Grum']);
  assert.deepEqual(board(a, { board: 'character_level', difficulty: 'infernal' }).rows.map((r) => r.character), ['Mira']);
  assert.deepEqual(board(a, { board: 'character_level', search: 'gru' }).rows.map((r) => [r.rank, r.character]), [[3, 'Grum']]);
  assert.deepEqual(board(a, { board: 'character_level', search: 'bob' }).rows.map((r) => r.character), ['Mira', 'Hero4']);
  assert.equal(a.call('leaderboards.rankings', { board: 'character_level', period: 'week' }).code, 'bad_request');
});

test('the same character from a backup, a reinstall or a repeated sync never counts twice', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1, { level: 30 }), character(1, { level: 30 })]);
  assert.equal(sync(a, [character(1, { level: 30 })]).changed, false);
  assert.equal(board(a, { board: 'character_level' }).total, 1);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_characters').n, 1);
});

test('duplicate copies cannot hide integrity flags', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1, { level: 30 }), character(1, { level: 40, integrity: 2 })]);
  assert.equal(board(a, { board: 'character_level' }).total, 0);
  const [record] = a.call('leaderboards.me').characters;
  assert.deepEqual([record.level, record.integrity, record.ranked_level], [40, 2, null]);
});

test('DCP-65HD6C: a later snapshot never takes back a character\'s reported cheat or Editor flags', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const mine = () => a.call('leaderboards.me').characters.map((c) => [c.name, c.integrity, c.ranked_level]);
  sync(a, [character(1, { name: 'Clean', level: 30 }), character(2, { name: 'Cheat', level: 50, integrity: 1 }),
    character(3, { name: 'Edited', level: 40, integrity: 2 }), character(4, { name: 'Unknown', level: 20, integrity: null })]);
  assert.deepEqual(mine(), [['Cheat', 1, null], ['Edited', 2, null], ['Clean', 0, 30], ['Unknown', null, null]]);
  // A reset local integrity file reports every character clean; a lost one reports them unknown.
  sync(a, [character(1, { name: 'Clean', level: 31 }), character(2, { name: 'Cheat', level: 51 }),
    character(3, { name: 'Edited', level: 41, integrity: null }), character(4, { name: 'Unknown', level: 21, integrity: null })]);
  assert.deepEqual(mine(), [['Cheat', 1, null], ['Edited', 2, null], ['Clean', 0, 31], ['Unknown', null, null]]);
  assert.deepEqual(board(a, { board: 'character_level' }).rows.map((r) => r.character), ['Clean']);
  // Flags only grow; an unknown character proven clean later ranks; the same snapshot again changes nothing.
  sync(a, [character(1, { name: 'Clean', level: 31, integrity: null }), character(2, { name: 'Cheat', level: 51, integrity: 2 }),
    character(3, { name: 'Edited', level: 41, integrity: 0 }), character(4, { name: 'Unknown', level: 21 })]);
  assert.deepEqual(mine(), [['Cheat', 3, null], ['Edited', 2, null], ['Clean', null, 31], ['Unknown', 0, 21]]);
  const rows = env.host.sql.all('SELECT id, synced FROM lb_characters ORDER BY id');
  env.advance(1_000);
  sync(a, [character(1, { name: 'Clean', level: 31, integrity: null }), character(2, { name: 'Cheat', level: 51, integrity: 0 }),
    character(3, { name: 'Edited', level: 41, integrity: 0 }), character(4, { name: 'Unknown', level: 21 })]);
  assert.deepEqual(env.host.sql.all('SELECT id, synced FROM lb_characters ORDER BY id'), rows);
});

test('RELEASE200-C8F491: Gold Held keeps reported cheat and Editor flags; unknown never clears them, and only gold is held back', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const u = player(env, 'Una');
  const gold = (client) => client.call('leaderboards.me').gold;
  const ranked = () => board(a, { board: 'gold_held' }).rows.map((r) => [r.name, r.amount]);
  sync(a, [character(1, { level: 30 })], { amount: 900_000, integrity: 2 });
  sync(b, [character(2, { level: 20 })], { amount: 800_000, integrity: 1 });
  sync(u, [character(3)], { amount: 700_000, integrity: null });
  assert.deepEqual(ranked(), []);
  // A lost or reset local integrity file: the client now reports the same balances clean or unknown.
  sync(a, [character(1, { level: 30 })], { amount: 900_000, integrity: 0 });
  sync(b, [character(2, { level: 20 })], { amount: 800_001 });
  assert.deepEqual(gold(a), { amount: 900_000, integrity: 2, rank: null });
  assert.deepEqual(gold(b), { amount: 800_001, integrity: 1, rank: null });
  sync(b, [character(2, { level: 20 })], { amount: 800_002, integrity: 2 });
  assert.equal(gold(b).integrity, 3);
  // Unknown with nothing proven is cleared by a later clean report.
  sync(u, [character(3)], { amount: 700_000, integrity: 0 });
  env.advance(6_000);
  assert.deepEqual(ranked(), [['Una', 700_000]]);
  sync(u, [character(3)], { amount: 700_000, integrity: null });
  env.advance(6_000);
  assert.deepEqual(ranked(), []);
  // The account's clean character still ranks: the gold flags taint the Gold Held record only.
  assert.deepEqual(board(a, { board: 'character_level' }).rows.map((r) => [r.name, r.level]), [['Alice', 30], ['Bob', 20], ['Una', 10]]);
  // A snapshot without gold hides a flagged record and keeps its flags; a clean record is removed as before.
  assert.equal(sync(a, [character(1, { level: 30 })], null).changed, true);
  assert.equal(gold(a), null);
  assert.equal(sync(a, [character(1, { level: 30 })], null).changed, false);
  sync(a, [character(1, { level: 30 })], { amount: 10, integrity: 0 });
  assert.deepEqual(gold(a), { amount: 10, integrity: 2, rank: null });
  sync(u, [character(3)], { amount: 5, integrity: 0 });
  sync(u, [character(3)], null);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_gold WHERE account = ?', u.account).n, 0);
  // The same snapshot again writes nothing.
  const before = env.host.sql.get('SELECT synced FROM lb_gold WHERE account = ?', a.account);
  env.advance(1_000);
  assert.equal(sync(a, [character(1, { level: 30 })], { amount: 10, integrity: 0 }).changed, false);
  assert.deepEqual(env.host.sql.get('SELECT synced FROM lb_gold WHERE account = ?', a.account), before);
  env.advance(6_000);
  assert.deepEqual(ranked(), []);
});

test('RELEASE200-C8F491: a Gold Held table from before the present column is migrated and keeps its rows', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1)], { amount: 1000, integrity: 0 });
  const sql = env.host.sql;
  sql.run('ALTER TABLE lb_gold DROP COLUMN present');
  new Leaderboards(sql, () => env.clock.now, {});
  new Leaderboards(sql, () => env.clock.now, {});
  assert.deepEqual(sql.get('SELECT amount, integrity, present FROM lb_gold WHERE account = ?', a.account),
    { amount: 1000, integrity: 0, present: 1 });
});

test('a reused slot is a new character: the snapshot replaces the old one', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1, { name: 'Old', level: 50 })]);
  sync(a, [character(9, { name: 'New', level: 3 })]);
  assert.deepEqual(board(a, { board: 'character_level' }).rows.map((r) => [r.character, r.level]), [['New', 3]]);
});

test('a copy edited later keeps its earlier clean record; an Editor or unknown save never ranks a new level', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1, { level: 30 }), character(2, { level: 12, integrity: 2 }), character(3, { level: 70, integrity: null })]);
  assert.deepEqual(board(a, { board: 'character_level' }).rows.map((r) => r.level), [30]);
  sync(a, [character(1, { level: 99, integrity: 2, difficulty: 'ultimate' }), character(2, { level: 12, integrity: 2 }), character(3, { level: 70 })]);
  env.advance(6_000);
  assert.deepEqual(board(a, { board: 'character_level' }).rows.map((r) => [r.character, r.level]), [['Hero3', 70], ['Hero1', 30]]);
  assert.deepEqual(board(a, { board: 'character_level', difficulty: 'ultimate' }).rows, []);
  assert.deepEqual(board(a, { board: 'character_level', difficulty: 'normal' }).rows.map((r) => r.level), [70, 30]);
  const mine = a.call('leaderboards.me').characters;
  assert.deepEqual(mine.map((c) => [c.name, c.level, c.integrity, c.ranked_level]),
    [['Hero1', 99, 2, 30], ['Hero3', 70, 0, 70], ['Hero2', 12, 2, null]]);
  assert.equal(mine[0].difficulty, 'ultimate');
});

test('migration keeps old ranked levels and only backfills difficulty from a matching clean snapshot', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1, { level: 30 }), character(2, { level: 40 })]);
  sync(a, [character(1, { level: 30 }), character(2, { level: 80, integrity: 2, difficulty: 'ultimate' })]);
  const sql = env.host.sql;
  sql.run('ALTER TABLE lb_characters DROP COLUMN clean_difficulty');
  new Leaderboards(sql, () => env.clock.now, {});
  new Leaderboards(sql, () => env.clock.now, {});
  const rows = sql.all('SELECT level, clean_level, clean_difficulty FROM lb_characters ORDER BY level');
  assert.deepEqual(rows.map((r) => [r.level, r.clean_level, r.clean_difficulty]), [[30, 30, 0], [80, 40, -1]]);
});

test('a lower later snapshot keeps the highest clean level, so a migration never takes a ranking back', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  sync(a, [character(1, { level: 50 })]);
  sync(a, [character(1, { level: 40 })]);
  assert.deepEqual(board(a, { board: 'character_level' }).rows.map((r) => r.level), [50]);
  assert.deepEqual(a.call('leaderboards.me').characters.map((c) => [c.level, c.ranked_level]), [[40, 50]]);
});

test('Gold Held is one balance per account: clean only, never per character, and a lower balance lowers the rank', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  const c = player(env, 'Cid');
  sync(a, [character(1), character(2), character(3)], { amount: 500_000, integrity: 0 });
  sync(b, [character(4)], { amount: 900_000, integrity: 2 });
  sync(c, [character(5)], { amount: 800_000 });
  const gold = board(a, { board: 'gold_held' });
  assert.deepEqual(gold.rows.map((r) => [r.name, r.amount]), [['Alice', 500_000]]);
  sync(c, [character(5)], { amount: 300_000, integrity: 0 });
  env.advance(6_000);
  assert.deepEqual(board(a, { board: 'gold_held' }).rows.map((r) => [r.name, r.amount]), [['Alice', 500_000], ['Cid', 300_000]]);
  sync(a, [character(1), character(2), character(3)], { amount: 100, integrity: 0 });
  env.advance(6_000);
  assert.deepEqual(board(a, { board: 'gold_held' }).rows.map((r) => [r.name, r.amount]), [['Cid', 300_000], ['Alice', 100]]);
  assert.equal(a.call('leaderboards.rankings', { board: 'gold_held', period: 'month' }).code, 'bad_request');
  const mine = a.call('leaderboards.me').gold;
  assert.deepEqual(mine, { amount: 100, integrity: 0, rank: 2 });
  assert.equal(sync(a, [character(1), character(2), character(3)], null).changed, true);
  env.advance(6_000);
  assert.equal(board(a, { board: 'gold_held' }).total, 1);
});

test('a malformed snapshot is refused whole and counted; nothing of it is stored', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const bad = [
    { format: 3, characters: [] },
    { format: 1, characters: [character(1, { id: 'xyz' })] },
    { format: 1, characters: [character(1, { level: 0 })] },
    { format: 1, characters: [character(1, { class: 'ninja' })] },
    { format: 1, characters: [character(1, { name: '' })] },
    { format: 1, characters: [character(1, { integrity: 7 })] },
    { format: 1, characters: [], gold: { amount: 100_000_000 } },
  ];
  for (const body of bad) assert.equal(a.call('leaderboards.characters', body).code, 'bad_request', JSON.stringify(body));
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_characters').n, 0);
  assert.equal(env.host.sql.get(`SELECT SUM(n) AS n FROM boss_telemetry_health WHERE key LIKE 'reject:character_sync_%'`).n,
    bad.length);
});

test('Favorite Class: most stages played, then cleared, then the game order; a player without stages has none', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  report(a, [stage({ class: 'dwarf', outcome: 'fail' }), stage({ class: 'dwarf', outcome: 'fail' }), stage({ class: 'elf' }),
    stage({ class: 'elf' }), stage({ class: 'wizard', level: 80 })]);
  sync(b, [character(1, { level: 99, class: 'amazon' })], { amount: 5, integrity: 0 });
  const rows = board(a, { board: 'stages_played' }).rows;
  assert.deepEqual(rows.map((r) => [r.name, r.favorite]), [['Alice', 'elf']]);
  assert.equal(board(a, { board: 'highest_level' }).rows[0].favorite, 'elf');
  assert.equal(board(b, { board: 'gold_held' }).rows[0].favorite, null);
  assert.equal(a.call('leaderboards.me').players.favorite, 'elf');
  assert.equal(board(a, { board: 'character_level' }).rows[0].favorite, undefined);
});

test('Community counts characters and stages per class separately, each with its own total', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  sync(a, [character(1, { class: 'elf' }), character(2, { class: 'elf', integrity: 2 }), character(3, { class: 'fighter' })]);
  sync(b, [character(4, { class: 'wizard' })]);
  report(a, [stage({ class: 'fighter' }), stage({ class: 'fighter' }), stage({ class: 'elf' })]);
  const c = a.call('leaderboards.community').classes_of;
  assert.deepEqual(c.characters, [{ class: 'elf', n: 2 }, { class: 'fighter', n: 1 }, { class: 'wizard', n: 1 }]);
  assert.deepEqual(c.stages, [{ class: 'fighter', n: 2 }, { class: 'elf', n: 1 }]);
  assert.deepEqual([c.total_characters, c.ranked_characters, c.most_played_class], [4, 3, 'fighter']);
});

test('Participation off hides every character and the gold, keeps them, and refuses new snapshots; on restores them', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bob');
  sync(a, [character(1, { level: 40 })], { amount: 1000, integrity: 0 });
  assert.equal(a.call('leaderboards.participation', { visible: false }).visible, false);
  assert.equal(board(b, { board: 'character_level' }).total, 0);
  assert.equal(board(b, { board: 'gold_held' }).total, 0);
  assert.equal(a.call('leaderboards.characters', { format: 1, characters: [character(1, { level: 41 })] }).code,
    'not_participating');
  assert.equal(env.host.sql.get('SELECT level FROM lb_characters WHERE account = ?', a.account).level, 40);
  assert.equal(b.call('leaderboards.community').classes_of.total_characters, 0);
  a.call('leaderboards.participation', { visible: true });
  env.advance(6_000);
  assert.deepEqual(board(b, { board: 'character_level' }).rows.map((r) => [r.name, r.level]), [['Alice', 40]]);
  assert.equal(board(b, { board: 'gold_held' }).rows[0].amount, 1000);
});

test('CLEAN_ONLINE_REQUIRED=false: a cheating or edited save plays and reads the boards, but never ranks competitively', () => {
  const env = makeLobby({ cleanOnlineRequired: false });
  const cheater = player(env, 'Cheater', { integrity_flags: 3 });
  const unknown = player(env, 'Unknown', { integrity_flags: undefined });
  const clean = player(env, 'Clean');
  assert.equal(cheater.call('leaderboards.summary').code, 'ok');
  report(cheater, [stage({ integrity: 3, eligible: false, ineligible: ['save_cheats', 'save_editor'] })]);
  report(unknown, [stage({ integrity: null })]);
  report(clean, [stage()]);
  sync(cheater, [character(1, { level: 99, integrity: 3 })], { amount: 99_999_999, integrity: 3 });
  sync(unknown, [character(2, { level: 98, integrity: null })], { amount: 99_999_998, integrity: null });
  for (const reader of [cheater, unknown, clean]) {
    assert.deepEqual(board(reader, { board: 'stages_cleared' }).rows.map((r) => r.name), ['Clean']);
    assert.equal(board(reader, { board: 'character_level' }).total, 0);
    assert.equal(board(reader, { board: 'gold_held' }).total, 0);
  }
  const collection = cheater.call('leaderboards.collection', { np: NP, format: 1, total: 49, mask: '0'.repeat(31) + '7' });
  assert.equal(collection.code, 'ok');
  assert.deepEqual(board(clean, { board: 'trophy_collection', np: NP }).rows.map((r) => r.name), ['Cheater']);
  assert.equal(board(clean, { board: 'trophy_hunters', np: NP }).total, 0);
});

test('CLEAN_ONLINE_REQUIRED=true never refuses a sign-in for an edited character; the competitive rules are the same', () => {
  const env = makeLobby({ cleanOnlineRequired: true });
  const edited = env.connect('198.51.100.200').hello({ ...GAME, name: 'Edited', integrity_flags: 2 });
  assert.equal(edited.code, 'ok');
  const clean = player(env, 'Clean');
  report(clean, [stage(), stage({ integrity: null })]);
  assert.equal(board(clean, { board: 'stages_cleared' }).rows[0].count, 1);
});

test('existing boards keep their results through the format change', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  report(a, [stage({ level: 33 })]);
  sync(a, [character(1, { level: 50 })], { amount: 10, integrity: 0 });
  assert.equal(board(a, { board: 'stages_cleared' }).rows[0].count, 1);
  assert.equal(board(a, { board: 'highest_level' }).rows[0].level, 33);
  const summary = a.call('leaderboards.summary');
  assert.deepEqual([summary.ranked_players, summary.ranked_characters], [1, 1]);
});
