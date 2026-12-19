import assert from 'node:assert/strict';
import { test } from 'node:test';

import { periodOf } from '../src/leaderboards.js';
import { Client, makeLobby } from './harness.js';

const day = 86_400_000;
const hex = (n) => n.toString(16).padStart(32, '0');
const character = (n, name = `Hero${n}`, klass = 'fighter', integrity = 0) =>
  ({ id: hex(n), name, class: klass, level: 10, integrity });
const entry = (c, damage = '20') => ({ id: c.id, class: c.class, damage_taken: damage });
const combat = (id, characters, fields = {}) =>
  ({ id: hex(id), format: 1, publish: true, integrity: 0, attempt_flags: 0, characters, ...fields });

function player(env, name = 'Player') {
  const client = env.connect(`198.51.${(env.ips = (env.ips ?? 0) + 1)}.10`);
  assert.equal(client.hello({ name, version: '1.5.0' }).code, 'ok');
  return client;
}
function sync(client, characters) {
  assert.equal(client.call('leaderboards.characters', { format: 1, characters }).code, 'ok');
}
function report(client, ...events) {
  const answer = client.call('leaderboards.combat', { events });
  assert.equal(answer.code, 'ok', JSON.stringify(answer));
  return answer.results;
}
function board(client, fields = {}) {
  const answer = client.call('leaderboards.rankings', { board: 'damage_taken', ...fields });
  assert.equal(answer.code, 'ok', JSON.stringify(answer));
  return answer;
}

test('lineage snapshots archive legacy records and retain levels, difficulty and batch receipts by stable ID', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const old = character(1, 'Same name');
  sync(a, [{ ...old, level: 99, difficulty: 'ultimate' }]);
  const legacyBatch = combat(100, [entry(old, '55')]);
  assert.equal(report(a, legacyBatch)[0].status, 'accepted');

  const stable = { ...old, id: `l${hex(1)}`, level: 30, difficulty: 'hard' };
  const other = { ...stable, id: `l${hex(2)}`, level: 11, difficulty: 'normal' };
  const snapshot = (characters) => a.call('leaderboards.characters', { format: 2, characters });
  assert.equal(snapshot([stable, other]).code, 'ok');
  assert.equal(snapshot([stable, other]).changed, false);
  assert.equal(a.call('leaderboards.characters', { format: 1, characters: [old] }).code, 'bad_request');
  assert.equal(report(a, legacyBatch)[0].status, 'duplicate');
  assert.equal(report(a, combat(101, [entry(old)]))[0].status, 'retry');
  assert.equal(report(a, combat(102, [entry(stable, '7')]))[0].status, 'accepted');
  assert.equal(report(a, combat(102, [entry(stable, '7')]))[0].status, 'duplicate');
  assert.equal(snapshot([{ ...stable, name: 'Renamed', level: 80, difficulty: 'ultimate', integrity: 2 }, other]).code, 'ok');
  env.advance(6000);
  const mine = a.call('leaderboards.me');
  assert.deepEqual(mine.characters.map((c) => [c.name, c.ranked_level]), [['Renamed', 30], ['Same name', 11]]);
  assert.deepEqual(a.call('leaderboards.rankings', { board: 'character_level', difficulty: 'hard' }).rows.map((r) => r.level), [30]);
  assert.equal(mine.combat[0].id, stable.id);
  assert.equal(mine.combat[0].damage_taken, '7');
  assert.deepEqual(env.host.sql.get('SELECT active, clean_level, clean_difficulty FROM lb_characters WHERE account = ? AND id = ?',
    a.account, old.id), { active: 0, clean_level: 99, clean_difficulty: 3 });
  assert.equal(snapshot([other]).code, 'ok');
  assert.equal(snapshot([{ ...stable, level: 29 }, other]).code, 'ok');
  assert.equal(a.call('leaderboards.me').characters[0].ranked_level, 30);
});

test('combat batches wait for character sync and count once across periods, reconnects and Worker restarts', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const c = character(1, 'Archer', 'elf');
  const batch = combat(100, [entry(c, '55')], { age_ms: 13 * day, at: 1 });
  assert.equal(env.connect('192.0.2.1').call('leaderboards.combat', { events: [batch] }).code, 'no_session');
  assert.equal(report(a, batch)[0].status, 'retry');
  sync(a, [c]);
  assert.equal(report(a, batch)[0].status, 'accepted');
  assert.equal(report(a, batch)[0].status, 'duplicate');
  assert.deepEqual(board(a, { period: 'week' }).rows.map((r) => [r.character, r.class, r.damage_taken]), [['Archer', 'elf', '55']]);
  assert.equal(board(a, { class: 'wizard' }).total, 0);
  assert.equal(board(a, { search: 'arc' }).rows[0].me, true);
  assert.equal(board(a, { search: 'alice' }).rows[0].me, true);
  assert.deepEqual(a.call('leaderboards.me').combat, [{ id: c.id, name: 'Archer', class: 'elf', damage_taken: '55', total_damage: null,
    highest_hit: null, enemies_defeated: null, critical_hits: null }]);
  assert.equal(a.call('leaderboards.rankings', { board: 'character_level' }).rows[0].character, 'Archer');
  assert.equal(a.call('leaderboards.rankings', { board: 'most_wins' }).code, 'ok');
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_combat').n, 3);

  a.drop();
  env.advance(45 * day);
  const restarted = new (env.lobby.constructor)(env.host, {});
  const again = new Client(restarted, env.host, '192.0.2.55');
  Object.assign(again, { account: a.account, secret: a.secret });
  assert.equal(again.hello().capabilities.leaderboards, 6);
  assert.equal(report(again, batch)[0].status, 'duplicate');
  assert.equal(board(again, { period: 'week' }).total, 0);
  assert.equal(board(again).rows[0].damage_taken, '55');
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_combat WHERE period = ?', periodOf('week', env.clock.now).key).n, 0);
});

test('copies joined under one id leave one active character, and another character\'s cheat blocks nobody', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const id = (n) => `l${hex(n)}`;
  const known = (n, name, integrity) => ({ id: id(n), name, class: 'wizard', level: 10, ...(integrity === undefined ? {} : { integrity }) });
  const snapshot = (...characters) => assert.equal(a.call('leaderboards.characters', { format: 2, characters }).code, 'ok');
  const of = (n) => ({ id: id(n), class: 'wizard', damage_taken: '9' });
  snapshot(known(1, 'Cheater', 1), known(2, 'Clean'), known(3, 'Cheater'), known(4, 'Clean'));
  assert.deepEqual(report(a, combat(300, [of(2)]))[0], { id: hex(300), status: 'rejected', reason: 'integrity' });

  snapshot(known(1, 'Cheater', 1), known(2, 'Clean', 0));
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_characters WHERE account = ? AND active = 1', a.account).n, 2);
  assert.equal(report(a, combat(301, [of(2)]))[0].status, 'accepted');
  assert.equal(report(a, combat(302, [of(4)]))[0].status, 'retry');
  assert.equal(report(a, combat(303, [of(1)]))[0].reason, 'integrity');
  assert.deepEqual(board(a).rows.map((r) => [r.character, r.damage_taken]), [['Clean', '9']]);
});

test('each Tower of Mirages floor counts once when its batch is sent again after a failed character sync', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const hero = { id: `l${hex(1)}`, name: 'Climber', class: 'fighter', level: 99, difficulty: 'ultimate', integrity: 0 };
  const of = (damage) => ({ id: hero.id, class: 'fighter', damage_taken: damage });
  const floors = [combat(400, [of('40')]), combat(401, [of('2')])];
  assert.deepEqual(report(a, ...floors).map((r) => r.status), ['retry', 'retry']);
  assert.equal(a.call('leaderboards.characters', { format: 2, characters: [{ ...hero, level: 0 }] }).code, 'bad_request');
  assert.deepEqual(report(a, ...floors).map((r) => r.status), ['retry', 'retry']);
  assert.equal(a.call('leaderboards.characters', { format: 2, characters: [hero] }).code, 'ok');
  assert.deepEqual(report(a, ...floors).map((r) => r.status), ['accepted', 'accepted']);
  assert.deepEqual(report(a, ...floors).map((r) => r.status), ['duplicate', 'duplicate']);
  assert.deepEqual(board(a).rows.map((r) => [r.character, r.damage_taken]), [['Climber', '42']]);
});

test('participation hides combat records and remains off after reconnect', () => {
  const env = makeLobby();
  const a = player(env);
  const viewer = player(env, 'Viewer');
  const c = character(1);
  const batch = combat(200, [entry(c)]);
  sync(a, [c]);
  assert.equal(report(a, batch)[0].status, 'accepted');
  assert.equal(board(viewer).total, 1);
  assert.equal(a.call('leaderboards.participation', { visible: false }).visible, false);
  assert.equal(board(viewer).total, 0);
  a.drop();
  const again = env.connect('192.0.2.56');
  Object.assign(again, { account: a.account, secret: a.secret });
  assert.equal(again.hello().code, 'ok');
  assert.equal(again.call('leaderboards.combat', { events: [combat(201, [entry(c)])] }).code, 'not_participating');
  assert.deepEqual(again.call('leaderboards.me').combat, []);
  assert.equal(board(viewer).total, 0);
});

test('malformed, ineligible and overflowing combat payloads leave the adventure unchanged', () => {
  const env = makeLobby();
  const a = player(env);
  const clean = character(1);
  const other = character(2);
  const edited = character(3, 'Edited', 'dwarf', 2);
  sync(a, [clean, other, edited]);
  const refused = [
    combat(1, [entry(clean)], { publish: false, share: true }),
    combat(2, [entry(clean)], { integrity: null }),
    combat(3, [entry(clean)], { attempt_flags: 2 }),
    combat(4, [entry(clean), entry(clean)]),
    combat(5, [entry(clean), entry(edited)]),
    ...[0, '0', '2e5', '-3', '9999999999', '9223372036854775808'].map((value, i) => combat(6 + i, [entry(clean, value)])),
    combat(20, [entry({ ...clean, class: 'wizard' })]),
  ];
  assert.equal(a.call('leaderboards.combat', { events: [] }).code, 'bad_request');
  assert.ok(report(a, ...refused).every((r) => r.status === 'rejected'));
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_combat').n, 0);
  assert.equal(report(a, combat(21, [entry(clean)]))[0].status, 'accepted');
  env.host.sql.run("UPDATE lb_combat SET damage_taken = 9223372036854775806 WHERE period = 'all'");
  const overflow = report(a, combat(22, [entry(other), entry(clean, '2')]))[0];
  assert.deepEqual(overflow, { id: hex(22), status: 'rejected', reason: 'overflow' });
  assert.equal(report(a, combat(22, [entry(clean, '1')]))[0].status, 'accepted');
  assert.equal(report(a, combat(23, [entry(other)]))[0].status, 'accepted');
  assert.deepEqual(board(a).rows.map((r) => r.damage_taken), ['9223372036854775807', '20']);
});

test('combat preserves exact 64-bit ordering, search ranks, pagination and Show Me', () => {
  const env = makeLobby();
  const a = player(env, 'Broad');
  const b = player(env, 'Exact');
  const list = Array.from({ length: 21 }, (_, i) => character(i + 1));
  sync(a, list);
  for (let i = 0; i < list.length; i += 4) assert.equal(report(a, combat(100 + i, list.slice(i, i + 4).map((c) => entry(c))))[0].status, 'accepted');
  const c = character(23, 'Last', 'elf');
  sync(b, [c]);
  assert.equal(report(b, combat(200, [entry(c, '1')]))[0].status, 'accepted');
  env.host.sql.run("UPDATE lb_combat SET damage_taken = 9007199254740992 WHERE period = 'all' AND account = ? AND id = ?", a.account, list[0].id);
  env.host.sql.run("UPDATE lb_combat SET damage_taken = 9007199254740993 WHERE period = 'all' AND account = ? AND id = ?", a.account, list[1].id);
  const top = board(b);
  assert.deepEqual(top.rows.slice(0, 2).map((r) => [r.character, r.damage_taken]),
    [['Hero2', '9007199254740993'], ['Hero1', '9007199254740992']]);
  assert.deepEqual([top.total, top.pages, top.me.rank, top.me.page], [22, 2, 22, 1]);
  assert.equal(board(b, { find_me: true }).rows.find((r) => r.me).rank, 22);
  assert.equal(board(b, { search: 'Last' }).rows[0].rank, 22);
});

const stats = (c, fields = {}) => ({ id: c.id, class: c.class, total_damage: '100', highest_hit: '40', enemies_defeated: '3',
  critical_hits: '2', damage_taken: '0', ...fields });
const combat2 = (id, characters, fields = {}) => combat(id, characters, { format: 2, ...fields });
const rows = (client, name, fields = {}) => {
  const answer = client.call('leaderboards.rankings', { board: name, ...fields });
  assert.equal(answer.code, 'ok', JSON.stringify(answer));
  return answer;
};

test('format 2 sums Total Damage, Enemies Defeated and Critical Hits, keeps the largest hit, and stays idempotent', () => {
  const env = makeLobby();
  const a = player(env, 'Alice');
  const b = player(env, 'Bruno');
  const elf = character(1, 'Archer', 'elf');
  const wizard = character(2, 'Mage', 'wizard');
  sync(a, [elf]);
  sync(b, [wizard]);
  const first = combat2(300, [stats(elf, { damage_taken: '7' })]);
  assert.equal(report(a, first)[0].status, 'accepted');
  assert.equal(report(a, first)[0].status, 'duplicate');
  assert.equal(report(a, combat2(301, [stats(elf, { total_damage: '50', highest_hit: '45', enemies_defeated: '0',
    critical_hits: '0' })]))[0].status, 'accepted');
  assert.equal(report(b, combat2(302, [stats(wizard, { total_damage: '1000', highest_hit: '30' })]))[0].status, 'accepted');
  assert.deepEqual(rows(a, 'total_damage').rows.map((r) => [r.character, r.class, r.total_damage]),
    [['Mage', 'wizard', '1000'], ['Archer', 'elf', '150']]);
  assert.deepEqual(rows(a, 'highest_hit').rows.map((r) => [r.character, r.highest_hit]), [['Archer', '45'], ['Mage', '30']]);
  assert.deepEqual(rows(a, 'enemies_defeated').rows.map((r) => r.enemies_defeated), ['3', '3']);
  assert.deepEqual(rows(a, 'critical_hits', { class: 'elf' }).rows.map((r) => [r.character, r.critical_hits]), [['Archer', '2']]);
  assert.deepEqual(rows(a, 'damage_taken').rows.map((r) => [r.character, r.damage_taken]), [['Archer', '7']]);
  assert.deepEqual(rows(a, 'total_damage', { period: 'month' }).rows.map((r) => r.total_damage), ['1000', '150']);
  assert.equal(rows(a, 'total_damage', { search: 'mag' }).rows[0].character, 'Mage');
  assert.deepEqual(a.call('leaderboards.me').combat, [{ id: elf.id, name: 'Archer', class: 'elf', damage_taken: '7', total_damage: '150',
    highest_hit: '45', enemies_defeated: '3', critical_hits: '2' }]);
  assert.deepEqual(b.call('leaderboards.me').combat[0].damage_taken, null);
  assert.deepEqual(a.call('leaderboards.community').combat,
    { total_damage: '1150', enemies_defeated: '6', critical_hits: '4', characters: 2 });
  assert.equal(env.host.sql.get("SELECT COUNT(*) AS n FROM lb_combat_stats WHERE period = 'all'").n, 2);
  assert.equal(b.call('leaderboards.participation', { visible: false }).visible, false);
  assert.equal(rows(a, 'total_damage').total, 1);
  env.advance(31 * day);
  assert.deepEqual(rows(a, 'highest_hit').rows.map((r) => r.highest_hit), ['45']);
  assert.equal(rows(a, 'highest_hit', { period: 'month' }).total, 0);
});

test('format 2 refuses inconsistent, missing and oversized metrics without writing', () => {
  const env = makeLobby();
  const a = player(env);
  const c = character(1);
  sync(a, [c]);
  const refused = [
    { highest_hit: '101' },
    { total_damage: '0', highest_hit: '5' },
    { total_damage: '5', highest_hit: '0' },
    { total_damage: '0', highest_hit: '0', enemies_defeated: '0', critical_hits: '0', damage_taken: '0' },
    { enemies_defeated: undefined },
    { critical_hits: '01' },
    { critical_hits: 2 },
    { total_damage: '1000000001', highest_hit: '1' },
  ].map((fields, i) => combat2(400 + i, [stats(c, fields)]));
  assert.ok(report(a, ...refused).every((r) => r.status === 'rejected'));
  assert.equal(report(a, combat(410, [stats(c)], { format: 3 }))[0].status, 'rejected');
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM lb_combat_stats').n, 0);
  assert.equal(report(a, combat2(420, [stats(c, { total_damage: '1000000000', highest_hit: '1000000000' })]))[0].status,
    'accepted');
  env.host.sql.run("UPDATE lb_combat_stats SET total_damage = 9223372036854775000 WHERE period = 'all'");
  assert.equal(report(a, combat2(421, [stats(c, { total_damage: '1000', highest_hit: '10' })]))[0].reason, 'overflow');
  assert.equal(report(a, combat2(422, [stats(c, { total_damage: '807', highest_hit: '10' })]))[0].status, 'accepted');
  assert.equal(rows(a, 'total_damage').rows[0].total_damage, '9223372036854775807');
});

test('Total Damage ranks exact 64-bit values with pagination and Show Me', () => {
  const env = makeLobby();
  const a = player(env, 'Many');
  const b = player(env, 'Self');
  const list = Array.from({ length: 21 }, (_, i) => character(i + 1));
  sync(a, list);
  for (let i = 0; i < list.length; i += 4) {
    assert.equal(report(a, combat2(500 + i, list.slice(i, i + 4).map((c) => stats(c))))[0].status, 'accepted');
  }
  const self = character(30, 'Mine', 'amazon');
  sync(b, [self]);
  assert.equal(report(b, combat2(600, [stats(self, { total_damage: '1', highest_hit: '1' })]))[0].status, 'accepted');
  env.host.sql.run("UPDATE lb_combat_stats SET total_damage = 9007199254740993 WHERE period = 'all' AND id = ?", list[3].id);
  env.host.sql.run("UPDATE lb_combat_stats SET total_damage = 9007199254740992 WHERE period = 'all' AND id = ?", list[4].id);
  const top = rows(b, 'total_damage');
  assert.deepEqual(top.rows.slice(0, 2).map((r) => r.total_damage), ['9007199254740993', '9007199254740992']);
  assert.deepEqual([top.total, top.pages, top.me.rank, top.me.page], [22, 2, 22, 1]);
  assert.equal(rows(b, 'total_damage', { find_me: true }).rows.find((r) => r.me).character, 'Mine');
});

test('combat batch answers are counted for the dashboard by status and reason', () => {
  const env = makeLobby();
  const a = player(env);
  const edited = character(1, 'Edited', 'dwarf', 2);
  const clean = character(2);
  sync(a, [edited, clean]);
  assert.equal(report(a, combat2(700, [stats(clean)]))[0].status, 'accepted');
  assert.equal(report(a, combat2(700, [stats(clean)]))[0].status, 'duplicate');
  assert.equal(report(a, combat2(701, [stats(edited)]))[0].reason, 'integrity');
  assert.equal(report(a, combat2(702, [stats(character(9))]))[0].status, 'retry');
  assert.equal(a.call('leaderboards.participation', { visible: false }).visible, false);
  assert.equal(a.call('leaderboards.combat', { events: [combat2(703, [stats(clean)])] }).code, 'not_participating');
  const summary = env.lobby.metricsSummary().boss.combat;
  assert.deepEqual([summary.batches.accepted, summary.batches.duplicate, summary.batches.retry, summary.batches.rejected,
    summary.batches.not_participating], [1, 1, 1, 1, 1]);
  assert.deepEqual(summary.batches.reasons, [{ reason: 'integrity', n: 1 }]);
  assert.deepEqual([summary.participants, summary.characters, summary.total_damage, summary.accepted_batches],
    [1, 1, '100', 1]);
  assert.equal(summary.classes[0].class, 'fighter');
  assert.equal(summary.damage_taken, null);
});

test('a character edited after it ranked no longer adds combat records, a clean one beside it still does', () => {
  const env = makeLobby();
  const a = player(env);
  const fighter = character(1, 'Fighter', 'fighter');
  const wizard = character(2, 'Wizard', 'wizard');
  sync(a, [fighter, wizard]);
  assert.equal(report(a, combat2(800, [stats(fighter), stats(wizard)]))[0].status, 'accepted');
  sync(a, [fighter, { ...wizard, integrity: 2 }]);
  assert.equal(report(a, combat2(801, [stats(wizard)]))[0].reason, 'integrity');
  assert.equal(report(a, combat2(802, [stats(fighter)]))[0].status, 'accepted');
  sync(a, [{ ...fighter, integrity: undefined }, { ...wizard, integrity: 2 }]);
  assert.equal(report(a, combat2(803, [stats(fighter)]))[0].reason, 'integrity');
  assert.deepEqual(rows(a, 'total_damage').rows.map((r) => [r.character, r.total_damage]), [['Fighter', '200'], ['Wizard', '100']]);
});
