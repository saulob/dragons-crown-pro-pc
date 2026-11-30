import assert from 'node:assert/strict';
import { test } from 'node:test';

import { SAVE_INTEGRITY_MARKED, SAVE_INTEGRITY_UNKNOWN } from '../src/lobby.js';
import { integrityCategory } from '../src/metrics.js';
import { ROOM, makeLobby } from './harness.js';

const CURRENT = { online_protocol: 1, version: '1.5.1', platform: 'Windows' };
const accounts = (env) => env.host.sql.get('SELECT COUNT(*) AS n FROM accounts').n;

test('hello keeps integrity_flags 0 to 3 on the attachment and a missing field as unknown, not 0', () => {
  const env = makeLobby();
  for (const flags of [0, 1, 2, 3]) {
    const client = env.connect();
    const reply = client.hello({ ...CURRENT, integrity_flags: flags });
    assert.equal(reply.code, 'ok');
    assert.equal(client.conn.attachment().integrity_flags, flags);
  }
  const old = env.connect();
  assert.equal(old.hello(CURRENT).code, 'ok');
  assert.equal(old.conn.attachment().integrity_flags, null);
  assert.equal(integrityCategory(null), 'unknown');
  assert.equal(integrityCategory(undefined), 'unknown');
  assert.deepEqual([0, 1, 2, 3].map(integrityCategory), ['clean', 'cheat', 'editor', 'both']);
});

test('hello refuses integrity_flags outside 0 to 3 before anything is written', () => {
  const env = makeLobby();
  for (const flags of [-1, 4, 1.5, '0', '1', null, true, [], {}]) {
    const client = env.connect();
    const reply = client.hello({ ...CURRENT, integrity_flags: flags });
    assert.equal(reply.code, 'bad_request', JSON.stringify(flags));
    assert.equal(client.conn.attachment().hello, undefined);
  }
  assert.equal(accounts(env), 0);
});

test('the hello answer announces save_integrity and the clean online policy', () => {
  const open = makeLobby();
  const relaxed = open.connect().hello({ ...CURRENT, integrity_flags: 3 });
  assert.equal(relaxed.code, 'ok');
  assert.equal(relaxed.capabilities.save_integrity, true);
  assert.equal(relaxed.capabilities.clean_online_required, false);
  for (const name of ['relay_supported', 'story_session', 'boss_battle_session', 'appearance', 'udp_endpoint']) {
    assert.ok(name in relaxed.capabilities, name);
  }
  const strict = makeLobby({ cleanOnlineRequired: true });
  const clean = strict.connect().hello({ ...CURRENT, integrity_flags: 0 });
  assert.equal(clean.code, 'ok');
  assert.equal(clean.capabilities.clean_online_required, true);
});

// A sign-in comes before any character is chosen: the save's other characters never keep a player offline.
test('clean online required: every sign-in is accepted; 1 2 3 and a missing field refuse a room, 0 creates one', () => {
  const env = makeLobby({ cleanOnlineRequired: true, log: () => {} });
  const clean = env.connect();
  assert.equal(clean.hello({ ...CURRENT, integrity_flags: 0 }).code, 'ok');
  assert.equal(clean.call('room.create', ROOM).code, 'ok');
  for (const flags of [1, 2, 3]) {
    const client = env.connect();
    assert.equal(client.hello({ ...CURRENT, integrity_flags: flags }).code, 'ok');
    assert.equal(client.call('room.create', ROOM).code, SAVE_INTEGRITY_MARKED);
    assert.equal(client.conn.attachment().room, 0);
  }
  const old = env.connect();
  assert.equal(old.hello(CURRENT).code, 'ok');
  assert.equal(old.call('room.create', ROOM).code, SAVE_INTEGRITY_UNKNOWN);
  assert.equal(accounts(env), 5);
  const reasons = env.lobby.metricsHistory(7).dimensions.reject.map((r) => r.value);
  assert.ok(reasons.includes(SAVE_INTEGRITY_MARKED) && reasons.includes(SAVE_INTEGRITY_UNKNOWN));
});

test('clean online required: a presence false Connection test without the field still signs in and reads capabilities', () => {
  const env = makeLobby({ cleanOnlineRequired: true });
  const test = env.connect();
  const reply = test.hello({ ...CURRENT, presence: false });
  assert.equal(reply.code, 'ok');
  assert.equal(reply.capabilities.clean_online_required, true);
  assert.equal(reply.capabilities.save_integrity, true);
  assert.equal(env.lobby.liveMetrics().online, 0);
});

test('clean online required: clean clients keep story, boss battle, appearance, relay and rooms unchanged', () => {
  const env = makeLobby({ cleanOnlineRequired: true, log: () => {} });
  const fields = { ...CURRENT, integrity_flags: 0, relay: true, story_session: true, boss_battle_session: true, appearance: true };
  const host = env.connect();
  const hello = host.hello(fields);
  assert.equal(hello.code, 'ok');
  assert.equal(hello.capabilities.relay_supported, true);
  const created = host.call('room.create', ROOM);
  assert.equal(created.code, 'ok');
  const guest = env.connect('198.51.100.4');
  assert.equal(guest.hello(fields).code, 'ok');
  assert.equal(guest.call('room.join', { room: created.room.id }).code, 'ok');
  const att = guest.conn.attachment();
  assert.deepEqual([att.relay, att.story_session, att.boss_battle_session, att.appearance], [true, true, true, true]);
});

test('live integrity counts players once per account and sessions by category; nothing reaches the public statistics', () => {
  const env = makeLobby();
  const states = [0, 0, 1, 2, 3, undefined];
  for (const flags of states) {
    const client = env.connect();
    assert.equal(client.hello(flags === undefined ? CURRENT : { ...CURRENT, integrity_flags: flags }).code, 'ok');
  }
  const live = Object.fromEntries(env.lobby.metricsSummary().live.integrity.map((r) => [r.value, r.count]));
  assert.deepEqual(live, { clean: 2, cheat: 1, editor: 1, both: 1, unknown: 1 });
  const sessions = Object.fromEntries(env.lobby.metricsHistory(7).dimensions.integrity.map((r) => [r.value, r.count]));
  assert.deepEqual(sessions, { clean: 2, cheat: 1, editor: 1, both: 1, unknown: 1 });
  assert.equal(env.lobby.metricsSummary().clean_online_required, false);
  assert.ok(!JSON.stringify(env.lobby.showcase()).includes('integrity'));
});

test('session.integrity replaces the hello flags with the party now played, and CLEAN_ONLINE_REQUIRED judges it', () => {
  const open = makeLobby();
  const player = open.connect();
  assert.equal(player.hello({ ...CURRENT, integrity_flags: 2 }).capabilities.integrity_update, true);
  assert.equal(player.call('session.integrity', { integrity_flags: 0 }).integrity_flags, 0);
  assert.equal(player.conn.attachment().integrity_flags, 0);
  assert.equal(player.call('session.integrity', {}).integrity_flags, null);
  assert.equal(player.call('session.integrity', { integrity_flags: 4 }).code, 'bad_request');
  assert.equal(player.conn.attachment().integrity_flags, null);
  assert.equal(open.connect().call('session.integrity', { integrity_flags: 0 }).code, 'no_session');

  const strict = makeLobby({ cleanOnlineRequired: true });
  const clean = strict.connect();
  assert.equal(clean.hello({ ...CURRENT, integrity_flags: 0 }).code, 'ok');
  assert.equal(clean.call('session.integrity', { integrity_flags: 2 }).code, SAVE_INTEGRITY_MARKED);
  assert.equal(clean.call('session.integrity', {}).code, SAVE_INTEGRITY_UNKNOWN);
  assert.equal(clean.call('session.integrity', { integrity_flags: 0 }).integrity_flags, 0);
});

test('with CLEAN_ONLINE_REQUIRED a party that became edited after the hello cannot create or join a room', () => {
  const env = makeLobby({ cleanOnlineRequired: true });
  const host = env.connect();
  assert.equal(host.hello({ ...CURRENT, integrity_flags: 0 }).code, 'ok');
  assert.equal(host.call('session.integrity', { integrity_flags: 1 }).code, SAVE_INTEGRITY_MARKED);
  assert.equal(host.call('room.create', { ...ROOM }).code, SAVE_INTEGRITY_MARKED);
  assert.equal(host.call('session.integrity', { integrity_flags: 0 }).integrity_flags, 0);
  assert.equal(host.call('room.create', { ...ROOM }).code, 'ok');

  const open = makeLobby();
  const edited = open.connect();
  assert.equal(edited.hello({ ...CURRENT, integrity_flags: 0 }).code, 'ok');
  assert.equal(edited.call('session.integrity', { integrity_flags: 2 }).integrity_flags, 2);
  assert.equal(edited.call('room.create', { ...ROOM }).code, 'ok');
});

test('integrity and Leaderboard Participation Off never keep friends, presence, worlds or room search from a player', () => {
  for (const cleanOnlineRequired of [false, true]) {
    const env = makeLobby({ cleanOnlineRequired, log: () => {} });
    const host = env.connect();
    assert.equal(host.hello({ ...CURRENT, integrity_flags: 0 }).code, 'ok');
    assert.equal(host.call('room.create', ROOM).code, 'ok');
    for (const flags of [2, undefined]) {
      const player = env.connect();
      const fields = { ...CURRENT, leaderboard_participation: false };
      const hello = player.hello(flags === undefined ? fields : { ...fields, integrity_flags: flags });
      assert.equal(hello.code, 'ok');
      assert.equal(hello.capabilities.clean_online_required, cleanOnlineRequired);
      assert.equal(player.call('friends.list', {}).code, 'ok');
      assert.equal(player.call('presence.set', { data: '00' }).code, 'ok');
      assert.equal(player.call('worlds', {}).code, 'ok');
      const search = player.call('room.search', { world: 1, from: 1, count: 20 });
      assert.equal(search.code, 'ok');
      assert.equal(search.total, 1);
      const expected = !cleanOnlineRequired ? 'ok' : flags === undefined ? SAVE_INTEGRITY_UNKNOWN : SAVE_INTEGRITY_MARKED;
      assert.equal(player.call('room.join', { room: String(host.conn.attachment().room) }).code, expected);
    }
  }
});
