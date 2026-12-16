// The lobby: accounts, friends, presence, rooms and the endpoint exchange (docs/ONLINE.md). Game traffic passes through
// it only as relay frames (relay.js). State lives in SQL tables and in each socket's attachment, so a hibernated
// Durable Object resumes as if it had never stopped; the same class runs in the local development server
// (local/server.js).
import { PROTECTION, RateLimiter } from './abuse.js';
import { ipGroup } from './edge.js';
import { DUMP_FRAME, INCIDENT, INCIDENT_LIMITED, IncidentDesk, isMinidump, readClaim, readClaims, readFeedback, readIncident } from './incidents.js';
import { CAPABILITIES, Relay } from './relay.js';
import { DIFFICULTIES, difficultyCategory } from './difficulty.js';
import { parsePartyReport } from './party.js';
import { CommsUsage, commsSummary, parseCommsReport } from './comms_usage.js';
import { Metrics, PROJECT_IDS, PROJECT_NAMES, ROOM_CLASSES, clientBit, clientVersionValue, countryCode, integrityCategory,
  platformBit, platformCategory, projectOf, reportedClient, reportedPlatform, reportedVersion, roomClass, sampleBucket,
  versionCategory, SAMPLE_MS } from './metrics.js';
import { SharedOnline } from './shared_online.js';
import { sha256Hex, toHex } from './sha256.js';
import { BOSS_STATE_ATTR, BossUsage } from './boss_usage.js';
import { BATCH_MAX as BOSS_REPORT_MAX, BossTelemetry, HARDEST_MIN_SAMPLE, PERIODS as BOSS_PERIODS, TELEMETRY_FORMAT, TIMING_VERSION }
  from './boss_telemetry.js';
import { STORY_ROLES, STORY_SEEN_PER_ROOM, StoryUsage, storyRole } from './story_usage.js';
import { DEVICE_DIAGNOSTICS_FORMAT, DeviceDiagnostics, REPORT_BATCH_MAX as DEVICE_REPORT_MAX } from './device_diagnostics.js';
import { COMMUNITY_TTL_MS, LEADERBOARDS_FORMAT, Leaderboards, NOT_PARTICIPATING, TROPHY_SET } from './leaderboards.js';

export const PROTOCOL = 1;

const LIFETIME_TTL_MS = 10 * 60_000;
const MONTH_TTL_MS = 10 * 60_000;

export const LIMITS = {
  frameBytes: 32 * 1024,
  nameChars: 16,
  gameChars: 32,
  binAttrBytes: 0x100,
  binAttrsPerArray: 16,
  intAttrsPerRoom: 32,
  filters: 16,
  searchMax: 20,
  lanCandidates: 4,
  endpointMinPort: 1024,
  presenceDataBytes: 0x80,
  presenceStatusBytes: 0xc0,
  chatChars: 120,
  friends: 200,
  pendingOut: 50,
  pendingIn: 50,
  requestDays: 14,
  registrationsPerIpPerDay: 20,
  socketsPerIp: 16,
  heldEvents: 32,
  graceMs: 30000,
  versionChars: 16,
  platformChars: 16,
  clientChars: 16,
  lobbyPlayers: 100,
  // Three missed keepalives (LobbyLink::Options::keepalive_ms) and a margin.
  lobbyStaleMs: 75000,
  appearanceBytes: 128,
};

const BUCKETS = {
  any: { burst: 60, perSecond: 20 },
  room: { burst: 30, perSecond: 1 },
  chat: { burst: 5, perSecond: 1 },
};
// Each kind is shared by a socket (kept in its attachment, so hibernation does not refill it), an account (a reconnect
// does not refill it) and an address group (every account behind it).
const WRITE_BUDGETS = {
  state: { socket: 'wstate', account: 'stateWriteAccount', address: 'stateWriteAddress' },
  friend: { socket: 'wfriend', account: 'friendWriteAccount', address: 'friendWriteAddress' },
};
const ROOM_OPS = new Set(['room.create', 'room.join', 'room.leave', 'room.search', 'room.resume']);
// A receipt is the whole proof for these, so looking up a report never involves an account.
const NO_SESSION_OPS = new Set(['hello', 'incident.status', 'incident.read', 'incident.feedback', 'incident.dump', 'incident.dump_end']);
// Operations after which the live counts can have grown.
const GROWING_OPS = new Set(['hello', 'room.create', 'room.join', 'room.resume']);

export const FLAG_CLOSED = 0x40000000;
export const FLAG_FULL = 0x20000000;
export const FLAG_HIDDEN = 0x10000000;
export const STORY_SESSION_ATTR = 0x7f01;
// A Boss Battle room: 1 taking players, 2 in a fight. Only clients that declared boss_battle_session host or join one,
// whatever their Boss Battle setting; a search or join from the Boss Battle page (boss_battle) finds no other room.
export const BOSS_BATTLE_ATTR = 0x7f03;
export const BOSS_BATTLE_OPEN = 1;
const COMBAT_STATE_ATTR = 0x7f05;

const CODE_ALPHABET = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
const DAY_MS = 24 * 3600 * 1000;
const MEMBER_IDS = [0x10, 0x20, 0x30, 0x40];
const FIRST_ROOM_ID = 4096;
// What net::online_name produces: the public list shows no text a real launcher could not have sent.
const LOBBY_NAME = /^[A-Za-z0-9_-]{1,16}$/;
const LOBBY_PLAYER = /^[0-9a-f]{32}$/;
const LOBBY_REV = /^[0-9a-f]{16}$/;
const LOBBY_RANK = { incoming: 0, pending: 1, friend: 2, none: 3 };
const CLIENTS_FORMAT = 2;
const HELLO_FLAGS = [['story_session', 'story_session'], ['boss_battle_session', 'boss_battle_session'],
  ['appearance', 'appearance_sync'], ['combat_room', 'combat_room']];
const DEFAULT_NAME = 'Player';
// Character integrity (docs/ONLINE.md): bit 0 gameplay cheats, bit 1 gameplay Editor changes, of the characters a client
// plays. While clean online is required these refuse creating or joining a room; a sign-in, made before any character is
// chosen, is never refused for them.
export const INTEGRITY_FLAGS_MAX = 3;
export const SAVE_INTEGRITY_UNKNOWN = 'save_integrity_unknown';
export const SAVE_INTEGRITY_MARKED = 'save_integrity_marked';
const UNKNOWN_OP = 'unknown op';

export class LobbyError extends Error {
  constructor(code, detail = '', body = {}) {
    super(detail || code);
    this.code = code;
    this.body = body;
  }
}

const fail = (code, detail, body) => {
  throw new LobbyError(code, detail, body);
};

const SCHEMA = [
  `CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v TEXT NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS accounts (account TEXT PRIMARY KEY, secret_hash TEXT NOT NULL, code TEXT NOT NULL UNIQUE,
     name TEXT NOT NULL, created INTEGER NOT NULL, seen INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS friends (account TEXT NOT NULL, friend TEXT NOT NULL, since INTEGER NOT NULL,
     PRIMARY KEY (account, friend))`,
  `CREATE TABLE IF NOT EXISTS friend_requests (sender TEXT NOT NULL, target TEXT NOT NULL, ms INTEGER NOT NULL,
     PRIMARY KEY (sender, target))`,
  `CREATE TABLE IF NOT EXISTS registrations (ip TEXT NOT NULL, ms INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS rooms (id INTEGER PRIMARY KEY, game TEXT NOT NULL, world INTEGER NOT NULL,
     slots INTEGER NOT NULL, flags INTEGER NOT NULL, owner INTEGER NOT NULL, code TEXT NOT NULL UNIQUE,
     key TEXT NOT NULL, ints TEXT NOT NULL, bin_int TEXT NOT NULL, bin_ext TEXT NOT NULL, created INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS members (room INTEGER NOT NULL, member INTEGER NOT NULL, account TEXT NOT NULL,
     name TEXT NOT NULL, joined INTEGER NOT NULL, bin TEXT NOT NULL, conn TEXT, ip TEXT NOT NULL DEFAULT '',
     port INTEGER NOT NULL DEFAULT 0, lan TEXT NOT NULL DEFAULT '[]', grace_until INTEGER,
     held TEXT NOT NULL DEFAULT '[]', PRIMARY KEY (room, member))`,
];

// Applied once each, in order; meta 'schema' counts the ones done.
const MIGRATIONS = [
  [`ALTER TABLE rooms ADD COLUMN online_protocol INTEGER NOT NULL DEFAULT 0`,
    `ALTER TABLE members ADD COLUMN version TEXT NOT NULL DEFAULT ''`,
    `ALTER TABLE members ADD COLUMN platform TEXT NOT NULL DEFAULT ''`],
  [`ALTER TABLE accounts ADD COLUMN session INTEGER NOT NULL DEFAULT 0`],
  [`ALTER TABLE rooms ADD COLUMN peak_members INTEGER NOT NULL DEFAULT 0`,
    `ALTER TABLE rooms ADD COLUMN relayed INTEGER NOT NULL DEFAULT 0`],
  [`ALTER TABLE members ADD COLUMN public_ip TEXT NOT NULL DEFAULT ''`],
  [`ALTER TABLE rooms ADD COLUMN platforms INTEGER NOT NULL DEFAULT 0`],
  [`ALTER TABLE rooms ADD COLUMN story_seen TEXT NOT NULL DEFAULT '[]'`],
  [`ALTER TABLE members ADD COLUMN appearance TEXT NOT NULL DEFAULT ''`],
  [`ALTER TABLE rooms ADD COLUMN difficulty TEXT NOT NULL DEFAULT ''`],
  [`ALTER TABLE members ADD COLUMN client TEXT NOT NULL DEFAULT ''`],
  [`ALTER TABLE rooms ADD COLUMN clients INTEGER NOT NULL DEFAULT 0`,
    `ALTER TABLE rooms ADD COLUMN party_report TEXT NOT NULL DEFAULT ''`],
];

// ---- input validation ----
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const isInt = (v, lo, hi) => Number.isInteger(v) && v >= lo && v <= hi;

// null when the client did not report it (an older client): unknown, which is not clean.
function integrityFlags(msg) {
  if (!Object.hasOwn(msg, 'integrity_flags')) return null;
  if (!isInt(msg.integrity_flags, 0, INTEGRITY_FLAGS_MAX)) fail('bad_request', 'integrity_flags');
  return msg.integrity_flags;
}
const uint32 = (v) => (isInt(v, 0, 0xffffffff) ? v : fail('bad_request', 'uint32 expected'));

function decimalId(v) {
  if (typeof v !== 'string' || !/^[1-9][0-9]{0,19}$/.test(v) || BigInt(v) > 0xffffffffffffffffn) {
    fail('bad_request', 'id expected');
  }
  return v;
}

export function cleanText(v, maxChars) {
  if (typeof v !== 'string') fail('bad_request', 'text expected');
  // eslint-disable-next-line no-control-regex
  return Array.from(v.replace(/[\u0000-\u001f\u007f-\u009f]/g, '').trim()).slice(0, maxChars).join('');
}

function hexBytes(v, maxBytes) {
  if (typeof v !== 'string' || v.length % 2 || v.length > maxBytes * 2 || !/^[0-9a-fA-F]*$/.test(v)) {
    fail('bad_request', 'hex expected');
  }
  return v.toLowerCase();
}

// [[id, hex], ...]: binary attributes, merged by id.
function binAttrs(v) {
  if (v === undefined) return [];
  if (!Array.isArray(v) || v.length > LIMITS.binAttrsPerArray) fail('bad_request', 'attributes expected');
  return v.map((e) => {
    if (!Array.isArray(e) || e.length !== 2 || !isInt(e[0], 0, 0xffff)) fail('bad_request', 'attribute expected');
    return [e[0], hexBytes(e[1], LIMITS.binAttrBytes)];
  });
}

function withoutCombatState(attrs) {
  return attrs.filter(([id]) => id !== COMBAT_STATE_ATTR);
}

function intAttrs(v) {
  if (v === undefined) return [];
  if (!Array.isArray(v) || v.length > LIMITS.intAttrsPerRoom) fail('bad_request', 'attributes expected');
  return v.map((e) => {
    if (!Array.isArray(e) || e.length !== 2 || !isInt(e[0], 0, 0xffff)) fail('bad_request', 'attribute expected');
    return [e[0], uint32(e[1])];
  });
}

function merge(old, changes, cap) {
  const byId = new Map(old);
  for (const [id, value] of changes) byId.set(id, value);
  if (byId.size > cap) fail('limit', 'too many attributes');
  return [...byId.entries()].sort((a, b) => a[0] - b[0]);
}

// What a connection's hello said, as the dashboard lists it. Attachments made by older code may lack any field: a missing
// one reads as not stated, never as a guess.
function clientRow(att) {
  const text = (v) => (typeof v === 'string' ? v : '');
  const kind = att.presence === false ? 'background' : att.relay === true ? 'game'
    : att.presence === true && att.launcher === true ? 'launcher' : 'not stated';
  const flags = HELLO_FLAGS.filter(([key]) => att[key] === true).map(([, label]) => label);
  if (Number.isInteger(att.integrity_flags)) flags.push('integrity_flags');
  return { client: text(att.client), project: projectOf(att.client), version: text(att.version), platform: text(att.platform),
    online_protocol: Number.isInteger(att.online_protocol) ? att.online_protocol : null, game: text(att.game), kind,
    listed: Boolean(att.lobby), in_room: Number.isInteger(att.room) && att.room > 0, flags };
}

// The client, version and platform a client reported, for players to read: each empty when not in a form shown.
function clientOf(v) {
  return { client: reportedClient(v?.client), version: reportedVersion(v?.version, v?.client, v?.platform),
    platform: reportedPlatform(v?.platform) };
}

const SHOWN_ROOMS = 50;

// A lobby row's client: a version that was sent but is not in an official form is flagged, never shown or rewritten.
function lobbyClientOf(att) {
  const client = clientOf(att);
  return att.version && !client.version ? { ...client, version_unrecognized: true } : client;
}

// Only the online protocol decides who plays together; a client that sent none has 0.
function compatible(att, room) {
  return (att.online_protocol ?? 0) === room.online_protocol;
}

// A story session room carries STORY_SESSION_ATTR > 0; only clients that declared story_session may host or join one.
function isStorySession(ints) {
  return ints.some(([id, value]) => id === STORY_SESSION_ATTR && value > 0);
}

const roomIsStory = (room) => isStorySession(JSON.parse(room.ints));

const bossBattleOf = (ints) => ints.find(([id]) => id === BOSS_BATTLE_ATTR)?.[1] ?? 0;
const roomBossBattle = (room) => bossBattleOf(JSON.parse(room.ints));

// A member's custom look, opaque here: the clients validate and draw it. Kept as hex; the first byte is its schema.
function appearanceData(v) {
  if (v === null) return '';
  if (!isObject(v) || !isInt(v.schema, 1, 0xff)) fail('bad_request', 'appearance');
  const data = hexBytes(v.data, LIMITS.appearanceBytes);
  if (data.length < 2 || parseInt(data.slice(0, 2), 16) !== v.schema) fail('bad_request', 'appearance');
  return data;
}

const appearanceView = (data) => (data ? { schema: parseInt(data.slice(0, 2), 16), data } : null);

const IPV4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/;

export function ipv4Kind(ip) {
  const m = typeof ip === 'string' ? IPV4.exec(ip) : null;
  if (!m) return 'invalid';
  const o = m.slice(1).map(Number);
  if (o.some((x) => x > 255)) return 'invalid';
  if (o[0] === 127) return 'loopback';
  if (o[0] === 10 || (o[0] === 172 && o[1] >= 16 && o[1] < 32) || (o[0] === 192 && o[1] === 168)) return 'private';
  if (o[0] === 169 && o[1] === 254) return 'link';
  if (o[0] === 100 && o[1] >= 64 && o[1] < 128) return 'cgnat';
  if (o[0] === 0 || o[0] >= 224) return 'reserved';
  return 'public';
}

const isLocalAddress = (ip) => ip === '::1' || ipv4Kind(ip) === 'loopback';
const memberEndpoint = (att) => ({ ip: '', public_ip: '', port: 0, lan: [], ...att.udp });

export function formatFriendCode(code) {
  return `${code.slice(0, 4)}-${code.slice(4)}`;
}

export function normalizeFriendCode(text) {
  if (typeof text !== 'string') fail('bad_request', 'code expected');
  const code = text.toUpperCase().replace(/[\s-]/g, '');
  if (code.length !== 8 || [...code].some((c) => !CODE_ALPHABET.includes(c))) fail('bad_request', 'malformed code');
  return code;
}

function takeToken(bucket, spec, now) {
  const [tokens, last] = bucket ?? [spec.burst, now];
  const refilled = Math.min(spec.burst, tokens + ((now - last) / 1000) * spec.perSecond);
  if (refilled < 1) return null;
  return [refilled - 1, now];
}

export class Lobby {
  // host: { sql: { all(q, ...a), get(q, ...a), run(q, ...a), transaction(work) }, sockets(): Conn[], now(): ms, setAlarm(ms), log(text) }
  // Conn: { send(text), close(code, reason), attachment(), setAttachment(object), keepaliveAt(): ms }
  constructor(host, options = {}) {
    this.host = host;
    this.local = Boolean(options.local);
    this.cleanOnlineRequired = options.cleanOnlineRequired === true;
    for (const statement of SCHEMA) host.sql.run(statement);
    for (let done = Number(this.meta('schema') ?? 0); done < MIGRATIONS.length; done++) {
      for (const statement of MIGRATIONS[done]) host.sql.run(statement);
      this.setMeta('schema', done + 1);
    }
    if (!this.meta('salt')) this.setMeta('salt', this.randomHex(16));
    this.salt = this.meta('salt');
    this.metrics = new Metrics(host.sql, () => host.now());
    this.sharedOnline = new SharedOnline(host.sql, () => host.now(), this.salt);
    if (!this.meta('shared_online_since')) this.setMeta('shared_online_since', host.now());
    this.story = new StoryUsage(host.sql, () => host.now());
    if (!this.meta('story_since')) this.setMeta('story_since', host.now());
    this.boss = new BossUsage(host.sql);
    if (!this.meta('boss_since')) this.setMeta('boss_since', host.now());
    this.leaderboards = new Leaderboards(host.sql, () => host.now(), {
      nameOf: (account) => this.displayName(account, cleanText(this.accountRow(account)?.name ?? '', LIMITS.nameChars) || DEFAULT_NAME),
      friendsOf: (account) => this.friendsOf(account),
      search: (text) => this.searchAccounts(text),
    });
    this.bossTelemetry = new BossTelemetry(host.sql, () => host.now(), this.leaderboards);
    if (!this.meta('boss_telemetry_since')) this.setMeta('boss_telemetry_since', host.now());
    if (!this.meta('leaderboards_since')) this.setMeta('leaderboards_since', host.now());
    this.deviceDiagnostics = new DeviceDiagnostics(host.sql, () => host.now());
    if (!this.meta('device_diagnostics_since')) this.setMeta('device_diagnostics_since', host.now());
    this.trackFailures = 0;
    this.comms = new CommsUsage(host.sql);
    if (!this.meta('comms_since')) this.setMeta('comms_since', host.now());
    this.incidents = new IncidentDesk(host.sql, this.meta('salt'));
    this.alarmAt = options.alarmAt ?? null;
    this.guards = {
      hello: new RateLimiter(PROTECTION.hello),
      roomCreateAccount: new RateLimiter(PROTECTION.roomCreateAccount),
      roomCreateAddress: new RateLimiter(PROTECTION.roomCreateAddress),
      roomJoinAccount: new RateLimiter(PROTECTION.roomJoinAccount),
      publicEndpoint: new RateLimiter(PROTECTION.publicEndpoint),
      publicEndpointAccount: new RateLimiter(PROTECTION.publicEndpointAccount),
      publicEndpointTarget: new RateLimiter(PROTECTION.publicEndpointTarget),
      partyReportAll: new RateLimiter(PROTECTION.partyReportAll),
      bossReportAll: new RateLimiter(PROTECTION.bossReportAll),
      bossReportAccount: new RateLimiter(PROTECTION.bossReportAccount),
      bossReportAddress: new RateLimiter(PROTECTION.bossReportAddress),
      deviceReportAll: new RateLimiter(PROTECTION.deviceReportAll),
      deviceReportAccount: new RateLimiter(PROTECTION.deviceReportAccount),
      deviceReportAddress: new RateLimiter(PROTECTION.deviceReportAddress),
      leaderboardAll: new RateLimiter(PROTECTION.leaderboardAll),
      leaderboardAccount: new RateLimiter(PROTECTION.leaderboardAccount),
      leaderboardAddress: new RateLimiter(PROTECTION.leaderboardAddress),
      partyReportAccount: new RateLimiter(PROTECTION.partyReportAccount),
      partyReportAddress: new RateLimiter(PROTECTION.partyReportAddress),
      commsReportAll: new RateLimiter(PROTECTION.commsReportAll),
      commsReportAccount: new RateLimiter(PROTECTION.commsReportAccount),
      commsReportAddress: new RateLimiter(PROTECTION.commsReportAddress),
      incidentAll: new RateLimiter(PROTECTION.incidentAll),
      incidentAccount: new RateLimiter(PROTECTION.incidentAccount),
      incidentAddress: new RateLimiter(PROTECTION.incidentAddress),
      incidentLookupAll: new RateLimiter(PROTECTION.incidentLookupAll),
      incidentStatusAddress: new RateLimiter(PROTECTION.incidentStatusAddress),
      incidentReadAddress: new RateLimiter(PROTECTION.incidentReadAddress),
      incidentFeedbackAddress: new RateLimiter(PROTECTION.incidentFeedbackAddress),
      incidentDumpAddress: new RateLimiter(PROTECTION.incidentDumpAddress),
      lobbyPublishAccount: new RateLimiter(PROTECTION.lobbyPublishAccount),
      lobbyListAccount: new RateLimiter(PROTECTION.lobbyListAccount),
      lobbyListAddress: new RateLimiter(PROTECTION.lobbyListAddress),
      lobbyRequestAccount: new RateLimiter(PROTECTION.lobbyRequestAccount),
      stateWriteAccount: new RateLimiter(PROTECTION.stateWriteAccount),
      stateWriteAddress: new RateLimiter(PROTECTION.stateWriteAddress),
      friendWriteAccount: new RateLimiter(PROTECTION.friendWriteAccount),
      friendWriteAddress: new RateLimiter(PROTECTION.friendWriteAddress),
      appearanceAccount: new RateLimiter(PROTECTION.appearanceAccount),
      appearanceAddress: new RateLimiter(PROTECTION.appearanceAddress),
      rejects: new RateLimiter({ burst: 1, perSecond: 1000 / PROTECTION.rejectWindowMs }),
    };
    this.relays = new Relay(this);
    this.reconcileSeats();
  }

  // Seats whose socket is gone (the object or the server restarted) get the usual grace instead of staying occupied.
  reconcileSeats() {
    const live = new Set(this.host.sockets().map((c) => c.attachment()?.cid).filter(Boolean));
    const until = this.host.now() + LIMITS.graceMs;
    for (const m of this.host.sql.all('SELECT room, member, conn FROM members WHERE conn IS NOT NULL')) {
      if (!live.has(m.conn)) {
        this.host.sql.run('UPDATE members SET conn = NULL, grace_until = ? WHERE room = ? AND member = ?', until, m.room, m.member);
      }
    }
    this.scheduleAlarm();
  }

  // A fresh development server has no sockets: rooms of the previous process are only ghosts.
  clearRooms() {
    const rooms = this.host.sql.get('SELECT COUNT(*) AS n FROM rooms').n;
    this.host.sql.run('DELETE FROM members');
    this.host.sql.run('DELETE FROM rooms');
    return rooms;
  }

  stats() {
    return {
      accounts: this.host.sql.get('SELECT COUNT(*) AS n FROM accounts').n,
      friendships: this.host.sql.get('SELECT COUNT(*) AS n FROM friends').n / 2,
      requests: this.host.sql.get('SELECT COUNT(*) AS n FROM friend_requests').n,
    };
  }

  registerAccount(account, hash, name, session = 0) {
    let code;
    do code = this.randomCode(8);
    while (this.host.sql.get('SELECT 1 AS x FROM accounts WHERE code = ?', code));
    const now = this.host.now();
    this.host.sql.run(`INSERT INTO accounts (account, secret_hash, code, name, created, seen, session)
      VALUES (?, ?, ?, ?, ?, ?, ?)`, account, hash, code, name, now, now, session ? now : 0);
    return this.accountRow(account);
  }

  // Development only (local/server.js --seed-friends): makes two identities friends, registering them if needed.
  seedFriends(a, b) {
    for (const id of [a, b]) {
      const hash = sha256Hex(id.secret);
      const row = this.accountRow(id.account);
      if (!row) this.registerAccount(id.account, hash, id.name);
      else if (row.secret_hash !== hash) fail('unauthorized', `account ${id.account} belongs to another secret`);
    }
    this.makeFriends(a.account, b.account);
  }

  // ---- connection lifecycle ----
  // Refuses a socket over the per-address limit; else returns its first attachment. `country` is the edge's, never the
  // client's.
  admit(ip, country = '') {
    const group = ipGroup(ip);
    if (!(this.local && isLocalAddress(ip))) {
      const open = this.host.sockets().filter((c) => ipGroup(c.attachment()?.ip) === group).length;
      if (open >= LIMITS.socketsPerIp) {
        this.diagnose('ws_upgrade_ip_cap');
        return null;
      }
    }
    this.diagnose('ws_upgrade_accepted');
    return { cid: this.randomHex(8), ip, opened: this.host.now(), country: countryCode(country) };
  }

  // Upgrades the Worker refused before they reached this object.
  edgeLimited(count) {
    if (count > 0) this.diagnose('ws_upgrade_limited', count);
  }

  message(conn, text) {
    const att = conn.attachment();
    if (!att || att.abusive) return;
    this.diagnose('ws_text_messages');
    if (!att.hello && !this.beforeHello(conn, att)) return;
    if (att.hello) this.tally('client_traffic', `${att.project ?? 'unknown'}|text`);
    let seq = null;
    this.current = att;
    try {
      if (typeof text !== 'string') fail('bad_request', 'text frames only');
      if (text.length > INCIDENT.frameChars) fail('too_large');
      let msg;
      try {
        msg = JSON.parse(text);
      } catch {
        fail('bad_request', 'invalid JSON');
      }
      if (!isObject(msg) || typeof msg.op !== 'string' || !isInt(msg.seq, 0, 0x7fffffff)) fail('bad_request', 'envelope');
      seq = msg.seq;
      if (text.length > LIMITS.frameBytes && msg.op !== 'incident.file') fail('too_large');
      const now = this.host.now();
      const any = takeToken(att.ra, BUCKETS.any, now);
      if (!any) this.slowDown();
      att.ra = any;
      if (att.lobby) att.lobby.seen = now;
      if (ROOM_OPS.has(msg.op)) {
        const room = takeToken(att.rr, BUCKETS.room, now);
        if (!room) this.slowDown();
        att.rr = room;
      }
      if (!Object.hasOwn(HANDLERS, msg.op)) fail('bad_request', UNKNOWN_OP);
      if (!NO_SESSION_OPS.has(msg.op) && !att.hello) fail('no_session');
      this.index = null;
      const body = HANDLERS[msg.op].call(this, att, msg, conn, text) ?? {};
      conn.setAttachment(att);
      conn.send(JSON.stringify({ re: seq, code: 'ok', ...body }));
      this.runDeferred();
      if (GROWING_OPS.has(msg.op)) this.observe();
    } catch (error) {
      this.deferred = null;
      const abusive = error instanceof LobbyError && this.strike(att, error, seq);
      conn.setAttachment(att);
      if (!(error instanceof LobbyError)) {
        this.host.log(`lobby: internal error in request ${seq}: ${error?.stack ?? error}`);
        conn.send(JSON.stringify({ re: seq, code: 'internal' }));
      } else {
        conn.send(JSON.stringify({ re: seq, code: error.code, ...error.body }));
      }
      if (abusive) this.closeAbusive(conn, att);
    } finally {
      this.current = null;
      this.index = null;
    }
  }

  // One binary message: crash dump bytes of the report this socket announced, else a relay frame (relay.js).
  binary(conn, bytes) {
    if (bytes.length >= 2 && bytes[0] === DUMP_FRAME.magic[0] && bytes[1] === DUMP_FRAME.magic[1]) this.dumpFrame(conn, bytes);
    else this.relay(conn, bytes);
  }

  // One binary message: a relay frame, forwarded to a member of the sender's own room (relay.js).
  relay(conn, bytes) {
    this.relays.frame(conn, bytes);
  }

  // A dump chunk goes only where the socket's own `incident.dump` said it would: no report is named in the frame, so a
  // frame cannot reach another report. Anything else is a client that is not ours.
  dumpFrame(conn, bytes) {
    const att = conn.attachment();
    if (!att || att.abusive) return;
    const up = att.up;
    const payload = bytes.length - DUMP_FRAME.headerBytes;
    const valid = up && !up.refused && bytes[2] === DUMP_FRAME.version && bytes[3] === DUMP_FRAME.chunk && payload > 0
      && payload <= INCIDENT.dumpChunkBytes && up.at + payload <= up.total;
    if (!valid) {
      if (up?.refused) return;
      this.closeAbusive(conn, att);
      return;
    }
    const data = bytes.subarray(DUMP_FRAME.headerBytes);
    if (up.at === 0 && !isMinidump(data)) {
      up.refused = 'not_minidump';
    } else {
      try {
        this.incidents.appendDump(up.ticket, up.at, data);
        up.at += payload;
      } catch {
        att.up = null;
        this.closeAbusive(conn, att);
        return;
      }
    }
    conn.setAttachment(att);
  }

  slowDown() {
    this.diagnose('ws_control_limited');
    fail('limit', 'slow down');
  }

  // A refused or malformed request costs its sender nothing, so a socket that keeps producing them loses its connection.
  // True when this one was the last it gets.
  strike(att, error, seq) {
    if (error.quiet) return false;
    const counted = error.code === 'limit' || error.code === 'too_large' || seq === null || error.message === UNKNOWN_OP;
    if (!counted) return false;
    const left = takeToken(att.strikes, PROTECTION.refusedRequests, this.host.now());
    if (left) att.strikes = left;
    return !left;
  }

  // Counted in the attachment, so a socket that never signs in cannot outlast the limit through hibernation. True while
  // the frame may be handled.
  beforeHello(conn, att) {
    att.early = (att.early ?? 0) + 1;
    if (att.early > PROTECTION.preHelloFrames) {
      this.closeAbusive(conn, att, 'ws_preauth_closed', 'sign in first');
      return false;
    }
    conn.setAttachment(att);
    return true;
  }

  // Nothing the socket sends afterwards is handled, even what the runtime still delivers.
  closeAbusive(conn, att, diagnostic = 'lobby_abuse_closed', reason = 'too many refused requests') {
    att.abusive = true;
    conn.setAttachment(att);
    this.diagnose(diagnostic);
    try {
      conn.close(1008, reason);
    } catch {
      // Already closing.
    }
  }

  // Work queued while handling a message runs after its answer went out (events follow the response).
  runDeferred() {
    while (this.deferred?.length) {
      const batch = this.deferred;
      this.deferred = null;
      for (const fn of batch) fn();
    }
  }

  // A socket closed: a seat is held for the grace period; presence ends with the account's last present socket.
  closed(conn) {
    const att = conn.attachment();
    if (att) this.relays.forgetConnection(att.cid);
    if (!att?.hello) return;
    this.index = null;
    if (att.room) {
      const member = this.memberRow(att.room, att.member);
      if (member && member.conn === att.cid) {
        const until = this.host.now() + LIMITS.graceMs;
        this.host.sql.run('UPDATE members SET conn = NULL, grace_until = ? WHERE room = ? AND member = ?', until, att.room,
          att.member);
        this.scheduleAlarm();
      }
    }
    if (att.presence && !this.presentSockets(att.account, att.cid).length) {
      this.notifyFriends(att.account, { ev: 'friend.offline', account: att.account });
    }
    att.room = 0;
    att.hello = false;
    conn.setAttachment(att);
    this.runDeferred();
    this.index = null;
  }

  alarm() {
    this.index = null;
    this.alarmAt = null;
    const now = this.host.now();
    for (const m of this.host.sql.all('SELECT room, member FROM members WHERE grace_until IS NOT NULL AND grace_until <= ?', now)) {
      this.removeMember(m.room, m.member, 'disconnect');
    }
    this.runDeferred();
    this.index = null;
    this.track(() => this.metrics.flushDiagnostics());
    this.pruneBossTelemetry(now);
    this.observe();
  }

  // At most once an hour, on an alarm that runs anyway: a few hundred old rows per pass.
  pruneBossTelemetry(now) {
    if (this.bossPrunedAt && now - this.bossPrunedAt < 3600 * 1000) return;
    this.bossPrunedAt = now;
    this.track(() => this.bossTelemetry.prune());
    this.track(() => this.leaderboards.prune());
    this.track(() => this.deviceDiagnostics.prune());
    this.track(() => this.sharedOnline.prune());
  }

  // The next seat grace to end, and while anyone is connected the next usage sample.
  scheduleAlarm() {
    const grace = this.host.sql.get('SELECT MIN(grace_until) AS t FROM members WHERE grace_until IS NOT NULL')?.t ?? null;
    const sample = this.sockets().length || this.metrics.pending.size || this.metrics.tallies.size ? sampleBucket(this.host.now()) + SAMPLE_MS : null;
    const at = grace && sample ? Math.min(grace, sample) : grace ?? sample;
    if (at && at !== this.alarmAt) {
      this.alarmAt = at;
      this.host.setAlarm(at);
    }
  }

  // ---- metrics ----
  // What is online now, from the open sockets and the room tables: a player with several connections counts once.
  // Each online account once, by its first presence connection: what the live figures and their breakdowns count.
  countedPlayers() {
    this.index = null;
    const players = new Map();
    for (const { att } of this.sockets()) if (att.presence && !players.has(att.account)) players.set(att.account, att);
    return players;
  }

  liveMetrics() {
    const players = this.countedPlayers();
    const tally = (pick) => {
      const counts = new Map();
      for (const att of players.values()) counts.set(pick(att), (counts.get(pick(att)) ?? 0) + 1);
      return counts;
    };
    return {
      online: players.size,
      in_rooms: this.host.sql.get('SELECT COUNT(DISTINCT account) AS n FROM members WHERE conn IS NOT NULL').n,
      rooms: this.host.sql.get('SELECT COUNT(*) AS n FROM rooms').n,
      platform: tally((att) => platformCategory(att.platform)),
      version: tally((att) => versionCategory(att.version)),
      country: tally((att) => countryCode(att.country)),
      integrity: tally((att) => integrityCategory(att.integrity_flags)),
    };
  }

  // Metrics never fail a lobby operation.
  track(fn) {
    try {
      fn();
    } catch (error) {
      this.trackFailures += 1;
      this.host.log(`lobby: metrics error: ${error?.stack ?? error}`);
      try {
        this.metrics.diagnose('stats_write_failed');
      } catch {
        // The counter itself could not be kept; the log line stays.
      }
    }
  }

  diagnose(name, amount = 1) {
    if (!this.metrics.diagnose(name, amount)) return;
    this.scheduleAlarm();
    this.index = null;
  }

  tally(dimension, value, amount = 1) {
    let first = false;
    this.track(() => {
      first = this.metrics.tally(dimension, value, amount);
    });
    if (!first) return;
    this.scheduleAlarm();
    this.index = null;
  }

  // One rejection per reason and key per window: a reconnect loop must not write on every turn.
  countReject(reason, key) {
    if (this.guards.rejects.take(`${reason}|${key}`, this.host.now())) this.track(() => this.metrics.reject(reason));
  }

  markRelayed(roomId) {
    this.track(() => this.host.sql.run('UPDATE rooms SET relayed = 1 WHERE id = ? AND relayed = 0', roomId));
  }

  exempt(att) {
    return this.local && isLocalAddress(att.ip);
  }

  observe() {
    this.track(() => this.metrics.observe(this.liveMetrics()));
    this.track(() => this.sharedOnline.observe(this.onlineByProject()));
    this.scheduleAlarm();
  }

  onlineByProject() {
    const counts = new Map(PROJECT_IDS.map((p) => [p, 0]));
    for (const att of this.countedPlayers().values()) counts.set(att.project ?? 'unknown', counts.get(att.project ?? 'unknown') + 1);
    return counts;
  }

  metricsSummary() {
    return { ...this.metrics.summary(this.liveMetrics()), clients: this.clientsReport(), story: this.storySummary(),
      boss: this.bossSummary(), comms: this.commsSummary(), shared_online: this.sharedOnlineReport(),
      clean_online_required: this.cleanOnlineRequired };
  }

  sharedOnlineReport() {
    try {
      return this.sharedOnlineSummary();
    } catch (error) {
      this.host.log(`lobby: shared online summary failed: ${error?.stack ?? error}`);
      return { error: String(error?.message ?? error) };
    }
  }

  // Live Shared Online figures: what each project's connections reported, and which projects share the rooms. Each
  // client's project is what its own hello named; nothing here names an account, a player, an address or a room code.
  sharedOnlineSummary() {
    const counted = new Set(this.countedPlayers().values());
    const projects = new Map(PROJECT_IDS.map((id) => [id, { id, name: PROJECT_NAMES[id], online: 0, accounts: new Set(),
      connections: 0, kinds: new Map(), platforms: new Map(), versions: new Map() }]));
    const add = (map, key) => map.set(key, (map.get(key) ?? 0) + 1);
    for (const { att } of this.sockets()) {
      const p = projects.get(att.project ?? 'unknown') ?? projects.get('unknown');
      p.connections += 1;
      p.accounts.add(att.account);
      add(p.kinds, clientRow(att).kind);
      if (!counted.has(att)) continue;
      p.online += 1;
      add(p.platforms, reportedPlatform(att.platform) || 'Other');
      add(p.versions, clientVersionValue(att).split('|')[1]);
    }
    const listed = (map) => [...map].map(([value, count]) => ({ value, count }))
      .sort((a, b) => b.count - a.count || a.value.localeCompare(b.value));
    const rooms = this.activeRooms();
    const classes = Object.fromEntries(ROOM_CLASSES.map((c) => [c, 0]));
    const hosts = new Map();
    for (const room of rooms) {
      classes[room.class] += 1;
      add(hosts, room.host_project);
    }
    return {
      since: Number(this.meta('shared_online_since')),
      projects: [...projects.values()].map(({ accounts, kinds, platforms, versions, ...p }) => ({ ...p, accounts: accounts.size,
        kinds: listed(kinds), platforms: listed(platforms), versions: listed(versions) })),
      rooms: { total: rooms.length, classes, hosts: listed(hosts), shown: rooms.slice(0, SHOWN_ROOMS) },
    };
  }

  // Every room with its members' projects and platforms, newest first; no id, code, name or address.
  activeRooms() {
    const now = this.host.now();
    const rows = this.host.sql.all('SELECT id, owner, slots, created, relayed, ints FROM rooms ORDER BY created DESC, id DESC');
    const members = new Map();
    for (const m of this.host.sql.all('SELECT room, member, client, platform, conn FROM members')) {
      if (!members.has(m.room)) members.set(m.room, []);
      members.get(m.room).push(m);
    }
    return rows.map((room) => {
      const seats = members.get(room.id) ?? [];
      const projects = seats.map((m) => projectOf(m.client));
      const ints = JSON.parse(room.ints);
      return {
        age_ms: Math.max(0, now - room.created), slots: room.slots, members: seats.length,
        connected: seats.filter((m) => m.conn).length, class: roomClass(projects),
        host_project: projectOf(seats.find((m) => m.member === room.owner)?.client),
        projects: [...new Set(projects)].sort(), platforms: [...new Set(seats.map((m) => reportedPlatform(m.platform) || 'Other'))].sort(),
        relayed: room.relayed === 1,
        kind: isStorySession(ints) ? 'story' : bossBattleOf(ints) > 0 ? 'boss_battle' : 'normal',
      };
    });
  }

  // A failure is reported as such: an empty list must only ever mean that nobody is connected.
  clientsReport() {
    try {
      return this.clientBreakdown();
    } catch (error) {
      this.host.log(`lobby: client breakdown failed: ${error?.stack ?? error}`);
      return { format: CLIENTS_FORMAT, error: String(error?.message ?? error) };
    }
  }

  // Signed-in connections grouped by what their hello said, verbatim: the hello flags tell which release line a client
  // was built from whatever version text it reports. `online` counts the accounts this row adds to the live figures, so
  // the rows of a version add up to its Port version count. No account, name or address leaves this method.
  clientBreakdown() {
    const counted = new Set(this.countedPlayers().values());
    const groups = new Map();
    for (const { att } of this.sockets()) {
      const client = clientRow(att);
      const key = JSON.stringify(client);
      const group = groups.get(key) ?? { ...client, connections: 0, accounts: new Set(), online: new Set() };
      group.connections += 1;
      group.accounts.add(att.account);
      if (counted.has(att)) group.online.add(att.account);
      groups.set(key, group);
    }
    const rows = [...groups.values()].map(({ accounts, online, ...group }) => ({ ...group, accounts: accounts.size,
      online: online.size })).sort((a, b) => b.online - a.online || b.connections - a.connections ||
      a.version.localeCompare(b.version));
    const all = this.sockets();
    return { format: CLIENTS_FORMAT, connections: all.length, accounts: new Set(all.map((s) => s.att.account)).size,
      online: counted.size, rows };
  }

  attempt(read) {
    try {
      return read();
    } catch (error) {
      this.host.log(`lobby: statistics read failed: ${error?.stack ?? error}`);
      return null;
    }
  }

  // Totals since tracking began; they change slowly, so a complete answer is kept for LIFETIME_TTL_MS.
  lifetime() {
    const now = this.host.now();
    if (this.lifetimeMemo && now - this.lifetimeMemo.at < LIFETIME_TTL_MS) return this.lifetimeMemo.value;
    const history = this.attempt(() => this.metrics.showcaseLifetime());
    const value = { sessions: history?.sessions ?? null, since: history?.since ?? null,
      players: this.attempt(() => this.host.sql.get('SELECT COUNT(*) AS n FROM accounts').n) };
    if (value.sessions !== null && value.players !== null) this.lifetimeMemo = { at: now, value };
    return value;
  }

  // Reads every dimension row of 30 days, so a complete answer is kept for MONTH_TTL_MS.
  month() {
    const now = this.host.now();
    if (this.monthMemo && now - this.monthMemo.at < MONTH_TTL_MS) return this.monthMemo.value;
    const month = this.metrics.showcaseMonth();
    const value = { ...month, classes: this.attempt(() => this.metrics.classUsage(month.first, month.last)) };
    if (value.classes !== null) this.monthMemo = { at: now, value };
    return value;
  }

  // The public statistics: a section, or an optional value in one, that cannot be read is null, never zero.
  showcase() {
    return {
      generated: this.host.now(),
      live: this.attempt(() => {
        const live = this.liveMetrics();
        return { online: live.online, lobby: this.lobbyEntries().length, in_rooms: live.in_rooms, open_rooms: live.rooms,
          peak_today: this.attempt(() => Math.max(this.metrics.todayRow().peak_online, live.online)) };
      }),
      today: this.attempt(() => this.metrics.showcaseToday()),
      last_30_days: this.attempt(() => this.month()),
      lifetime: this.lifetime(),
    };
  }

  // Early Story Online as the dashboard shows it: rooms and seats from the live tables, history from the counters.
  storySummary() {
    const now = this.host.now();
    const seats = new Map();
    for (const m of this.host.sql.all('SELECT room, member, account, name FROM members WHERE conn IS NOT NULL')) {
      if (!seats.has(m.room)) seats.set(m.room, []);
      seats.get(m.room).push(m);
    }
    const live = { rooms: 0, parties: 0, waiting: 0, players: 0 };
    const active = new Map();
    for (const room of this.host.sql.all('SELECT id, owner, ints, created FROM rooms')) {
      if (!roomIsStory(room)) continue;
      const connected = seats.get(room.id) ?? [];
      live.rooms += 1;
      live.players += connected.length;
      if (connected.length > 1) live.parties += 1;
      else if (connected.length === 1) live.waiting += 1;
      for (const m of connected) {
        active.set(m.account, { role: m.member === room.owner ? 'Host' : 'Guest', members: connected.length,
          age_ms: Math.max(0, now - room.created) });
      }
    }
    const used = this.story.totals();
    const counted = this.metrics.storyTotals();
    return {
      since: Number(this.meta('story_since')),
      live,
      totals: { rooms_created: counted.rooms_created, guest_joins: counted.guest_joins, sessions: used.sessions,
        users: used.users },
      users: this.story.users(active.keys()).map((u) => ({ name: u.name, account: u.account, role: storyRole(u),
        sessions: u.hosted + u.guested, last_used: u.last_used, active: active.get(u.account) ?? null })),
    };
  }

  commsSummary() {
    return { since: Number(this.meta('comms_since')), ...commsSummary(this.comms.uses()) };
  }

  // Boss Battle Online as the dashboard shows it: a party is two or more connected players in a Boss Battle room.
  bossSummary() {
    return { since: Number(this.meta('boss_since')), live: this.bossLive(), totals: this.boss.totals(), top: this.boss.top(),
      telemetry: this.attempt(() => this.bossTelemetrySummary()), stats_write_failures: this.trackFailures,
      trophies: this.attempt(() => ({ ...this.leaderboards.trophyAdmin(), sync_failures: this.trophySyncFailures() })),
      leaderboard_errors: this.attempt(() => this.leaderboardErrors()),
      combat: this.attempt(() => ({ ...this.leaderboards.combatAdmin(), batches: this.combatBatchHealth() })) };
  }

  // Combat batch answers by day since the counters exist (boss_telemetry_health keeps HEALTH_DAYS days).
  combatBatchHealth() {
    const rows = this.host.sql.all(`SELECT key, SUM(n) AS n, MIN(day) AS first_day FROM boss_telemetry_health
      WHERE key LIKE 'combat:%' GROUP BY key`);
    const sum = (prefix) => rows.filter((r) => r.key === prefix || r.key.startsWith(`${prefix}:`)).reduce((n, r) => n + r.n, 0);
    const since = rows.reduce((first, r) => (first && first < r.first_day ? first : r.first_day), null);
    return {
      since, accepted: sum('combat:accepted'), duplicate: sum('combat:duplicate'), retry: sum('combat:retry'),
      rejected: sum('combat:rejected'), not_participating: sum('combat:not_participating'),
      reasons: rows.filter((r) => r.key.startsWith('combat:rejected:'))
        .map((r) => ({ reason: r.key.slice('combat:rejected:'.length), n: r.n })).sort((a, b) => b.n - a.n),
    };
  }

  trophySyncFailures() {
    return this.host.sql.get(`SELECT COALESCE(SUM(n), 0) AS n FROM boss_telemetry_health WHERE key LIKE 'reject:trophy_sync_%'`).n;
  }

  bossLive() {
    const live = { rooms: 0, parties: 0, waiting: 0, players: 0 };
    const seats = new Map();
    for (const m of this.host.sql.all('SELECT room FROM members WHERE conn IS NOT NULL')) {
      seats.set(m.room, (seats.get(m.room) ?? 0) + 1);
    }
    for (const room of this.host.sql.all('SELECT id, ints FROM rooms')) {
      if (roomBossBattle(room) <= 0) continue;
      const connected = seats.get(room.id) ?? 0;
      live.rooms += 1;
      live.players += connected;
      if (connected > 1) live.parties += 1;
      else if (connected === 1) live.waiting += 1;
    }
    return live;
  }

  bossTelemetrySummary() {
    const periods = {};
    for (const name of Object.keys(BOSS_PERIODS)) periods[name] = this.bossTelemetry.summary(name);
    return { since: Number(this.meta('boss_telemetry_since')), now: this.host.now(), timing: TIMING_VERSION,
      hardest_min_sample: HARDEST_MIN_SAMPLE,
      periods, health: this.bossTelemetry.health() };
  }

  // A Boss Battle room counts as a party once, when it first holds two connected players; later joins, rejoins and
  // republished state never count it again.
  noteBossParty(roomId) {
    this.track(() => {
      const members = this.host.sql.all('SELECT account FROM members WHERE room = ? AND conn IS NOT NULL', roomId);
      const room = this.host.sql.get('SELECT boss_party FROM rooms WHERE id = ?', roomId);
      if (!room || members.length < 2) return;
      if (room.boss_party) {
        for (const m of members) this.boss.noteUser(m.account);
        return;
      }
      this.host.sql.run('UPDATE rooms SET boss_party = 1 WHERE id = ?', roomId);
      this.boss.partyCreated(members.map((m) => m.account));
    });
  }

  // One account's first seat in this story room, as host or guest: counted once however it leaves, returns or resumes.
  noteStoryParticipation(roomId, att, column) {
    this.track(() => {
      const seen = JSON.parse(this.host.sql.get('SELECT story_seen FROM rooms WHERE id = ?', roomId)?.story_seen ?? '[]');
      if (seen.includes(att.account) || seen.length >= STORY_SEEN_PER_ROOM) return;
      this.host.sql.run('UPDATE rooms SET story_seen = ? WHERE id = ?', JSON.stringify([...seen, att.account]), roomId);
      this.story.record(att.account, att.name, column);
    });
  }

  // The dashboard's Android section (device_diagnostics.js); only the token-checked admin route reaches it.
  androidSummary(query) {
    return { since: Number(this.meta('device_diagnostics_since')), ...this.deviceDiagnostics.summary(query) };
  }

  metricsHistory(days) {
    const history = this.metrics.history(days);
    let shared;
    try {
      shared = { since: Number(this.meta('shared_online_since')), ...this.sharedOnline.history(history.first, history.last) };
    } catch (error) {
      this.host.log(`lobby: shared online history failed: ${error?.stack ?? error}`);
      shared = { error: String(error?.message ?? error) };
    }
    return { ...history, shared_online: shared };
  }

  // ---- helpers ----
  meta(key) {
    return this.host.sql.get('SELECT v FROM meta WHERE k = ?', key)?.v ?? null;
  }

  setMeta(key, value) {
    this.host.sql.run('INSERT INTO meta (k, v) VALUES (?, ?) ON CONFLICT(k) DO UPDATE SET v = excluded.v', key, String(value));
  }

  randomHex(bytes) {
    return toHex(crypto.getRandomValues(new Uint8Array(bytes)));
  }

  randomCode(length) {
    const values = crypto.getRandomValues(new Uint8Array(length));
    return Array.from(values, (v) => CODE_ALPHABET[v % CODE_ALPHABET.length]).join('');
  }

  ipKey(ip) {
    return sha256Hex(`${this.meta('salt')}|${ipGroup(ip)}`).slice(0, 32);
  }

  // Greeted sockets; the one whose message is being handled carries its live attachment, not a stored copy.
  sockets() {
    if (!this.index) {
      this.index = [];
      for (const conn of this.host.sockets()) {
        const stored = conn.attachment();
        const att = stored && this.current && stored.cid === this.current.cid ? this.current : stored;
        if (att?.hello) this.index.push({ conn, att });
      }
    }
    return this.index;
  }

  socketByCid(cid) {
    return cid ? this.sockets().find((s) => s.att.cid === cid) ?? null : null;
  }

  presentSockets(account, exceptCid = null) {
    return this.sockets().filter((s) => s.att.account === account && s.att.presence && s.att.cid !== exceptCid);
  }

  send(conn, event) {
    try {
      conn.send(JSON.stringify(event));
    } catch {
      // A socket that is closing; its close handler runs next.
    }
  }

  later(fn) {
    (this.deferred ??= []).push(fn);
  }

  // ---- rooms ----
  roomRow(id) {
    return this.host.sql.get('SELECT * FROM rooms WHERE id = ?', id) ?? null;
  }

  memberRows(room) {
    return this.host.sql.all('SELECT * FROM members WHERE room = ? ORDER BY member', room);
  }

  memberRow(room, member) {
    return this.host.sql.get('SELECT * FROM members WHERE room = ? AND member = ?', room, member) ?? null;
  }

  roomFlags(room, count) {
    return (count >= room.slots ? room.flags | FLAG_FULL : room.flags & ~FLAG_FULL) >>> 0;
  }

  memberView(m) {
    return { id: m.member, account: m.account, name: m.name, joined: m.joined, bin: JSON.parse(m.bin), ...clientOf(m) };
  }

  fullRoom(room, att) {
    const members = this.memberRows(room.id);
    const binInt = JSON.parse(room.bin_int);
    return {
      id: String(room.id), world: room.world, slots: room.slots, flags: this.roomFlags(room, members.length),
      owner: room.owner, code: room.code, key: room.key, members: members.map((m) => this.memberView(m)),
      ints: JSON.parse(room.ints), bin_int: att.combat_room ? binInt : withoutCombatState(binInt), bin_ext: JSON.parse(room.bin_ext),
      online_protocol: room.online_protocol,
    };
  }

  briefRoom(room, members) {
    const owner = members.find((m) => m.member === room.owner) ?? members[0];
    return {
      id: String(room.id), world: room.world, slots: room.slots, count: members.length,
      flags: this.roomFlags(room, members.length), code: room.code, owner_account: owner?.account ?? '0',
      owner_name: owner?.name ?? '', ints: JSON.parse(room.ints), bin_ext: JSON.parse(room.bin_ext),
      online_protocol: room.online_protocol, ...clientOf(owner),
    };
  }

  // Sends to every member of a room; members in their grace period get it later (at most heldEvents, else their seat
  // ends now).
  toRoom(roomId, event, exceptMember = 0, hold = true, legacyEvent = event) {
    for (const m of this.memberRows(roomId)) {
      if (m.member === exceptMember) continue;
      if (m.conn) {
        const s = this.socketByCid(m.conn);
        const outgoing = s?.att.combat_room ? event : legacyEvent;
        if (s && outgoing) this.send(s.conn, outgoing);
      } else if (hold && legacyEvent && m.grace_until !== null) {
        const held = JSON.parse(m.held);
        if (held.length >= LIMITS.heldEvents) {
          this.later(() => this.removeMember(roomId, m.member, 'disconnect'));
          continue;
        }
        held.push(legacyEvent);
        this.host.sql.run('UPDATE members SET held = ? WHERE room = ? AND member = ?', JSON.stringify(held), roomId, m.member);
      }
    }
  }

  // The other members' looks, for a client that declared appearance.
  appearanceSnapshot(att, roomId) {
    if (!att.appearance) return {};
    const appearances = this.memberRows(roomId).filter((m) => m.member !== att.member && m.appearance)
      .map((m) => ({ member: m.member, appearance: appearanceView(m.appearance) }));
    return { appearances };
  }

  toAppearanceMembers(roomId, event, exceptMember) {
    for (const m of this.memberRows(roomId)) {
      if (m.member === exceptMember || !m.conn) continue;
      const s = this.socketByCid(m.conn);
      if (s?.att.appearance) this.send(s.conn, event);
    }
  }

  // The endpoint of `about` as `to` may use it. `ip` is the observed address, which alone decides who gets LAN candidates;
  // `public_ip` is unverified, so it is only ever something to dial.
  peerEvent(roomId, about, to) {
    const event = { ev: 'peer', room: String(roomId), member: about.member, account: about.account,
      ip: about.public_ip || about.ip, port: about.port };
    if (about.ip && about.ip === to.ip) event.lan = JSON.parse(about.lan);
    return event;
  }

  sendPeer(roomId, about, to) {
    if (!about.port || !to.conn) return;
    const s = this.socketByCid(to.conn);
    if (s) this.send(s.conn, this.peerEvent(roomId, about, to));
  }

  removeMember(roomId, memberId, why) {
    const room = this.roomRow(roomId);
    const member = room && this.memberRow(roomId, memberId);
    if (!member) return;
    this.host.sql.run('DELETE FROM members WHERE room = ? AND member = ?', roomId, memberId);
    this.relays.forgetMember(roomId, memberId);
    const rest = this.memberRows(roomId);
    if (!rest.length) {
      this.track(() => this.metrics.roomClosed({ peak: room.peak_members, lifetimeMs: this.host.now() - room.created,
        relayed: room.relayed === 1, platforms: room.platforms, difficulty: room.difficulty, clients: room.clients }));
      this.host.sql.run('DELETE FROM rooms WHERE id = ?', roomId);
      this.relays.forgetRoom(roomId);
      return;
    }
    const id = String(roomId);
    if (room.owner === memberId) {
      const next = (rest.find((m) => m.conn) ?? rest[0]).member;
      // A Boss Battle session belongs to its host: the room the next owner gets is a normal room.
      const ints = JSON.parse(room.ints).filter(([id]) => id !== BOSS_BATTLE_ATTR);
      const binInt = withoutCombatState(JSON.parse(room.bin_int)).filter(([id]) => id !== BOSS_STATE_ATTR);
      this.host.sql.run('UPDATE rooms SET owner = ?, ints = ?, bin_int = ? WHERE id = ?', next, JSON.stringify(ints),
        JSON.stringify(binInt), roomId);
      this.toRoom(roomId, { ev: 'room.owner', room: id, from: memberId, to: next });
    }
    this.toRoom(roomId, { ev: 'peer.gone', room: id, member: memberId });
    this.toRoom(roomId, { ev: 'room.member_left', room: id, member: memberId, why });
  }

  requireRoom(att, roomText) {
    const roomId = Number(decimalId(roomText));
    if (att.room !== roomId) fail('not_found', 'not in that room');
    const room = this.roomRow(roomId);
    if (!room) fail('not_found');
    return room;
  }

  requireOwner(att, room) {
    if (room.owner !== att.member) fail('not_owner');
  }

  insertMember(att, roomId, memberId, bin) {
    const udp = memberEndpoint(att);
    this.host.sql.run(`INSERT INTO members (room, member, account, name, joined, bin, conn, ip, public_ip, port, lan, version,
      platform, client) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, roomId, memberId, att.account, att.name, this.host.now(),
      JSON.stringify(bin), att.cid, udp.ip, udp.public_ip, udp.port, JSON.stringify(udp.lan), att.version ?? '', att.platform ?? '',
      att.client ?? '');
    att.room = roomId;
    att.member = memberId;
  }

  exchangeEndpoints(roomId, joinerId) {
    const rows = this.memberRows(roomId);
    const joiner = rows.find((m) => m.member === joinerId);
    // A seat can be taken before its first report, and its socket always knows the observed address the LAN rule needs.
    const receiver = { ...joiner, ip: this.socketByCid(joiner.conn)?.att.ip ?? joiner.ip };
    for (const other of rows) {
      if (other.member === joinerId) continue;
      this.sendPeer(roomId, other, receiver);
      this.sendPeer(roomId, joiner, other);
    }
  }

  // ---- friends ----
  accountRow(account) {
    return this.host.sql.get('SELECT * FROM accounts WHERE account = ?', account) ?? null;
  }

  areFriends(a, b) {
    return Boolean(this.host.sql.get('SELECT 1 AS x FROM friends WHERE account = ? AND friend = ?', a, b));
  }

  friendCount(account) {
    return this.host.sql.get('SELECT COUNT(*) AS n FROM friends WHERE account = ?', account).n;
  }

  friendView(account, viewerGame) {
    const row = this.accountRow(account);
    const view = { account, name: row?.name ?? '', online: false, ...this.shownAs(account, row?.name) };
    const present = this.presentSockets(account);
    if (!present.length) return view;
    view.online = true;
    const inRoom = present.find((s) => s.att.room) ?? present[0];
    view.game = inRoom.att.game;
    Object.assign(view, { online_protocol: inRoom.att.online_protocol ?? 0 }, clientOf(inRoom.att));
    if (inRoom.att.room && inRoom.att.game === viewerGame) {
      const room = this.roomRow(inRoom.att.room);
      if (room) {
        view.room = String(room.id);
        view.code = room.code;
      }
    }
    const withData = present.find((s) => s.att.pdata) ?? null;
    if (withData && withData.att.game === viewerGame) {
      view.data = withData.att.pdata;
      if (withData.att.pstatus) view.status = withData.att.pstatus;
    }
    return view;
  }

  friendsOf(account) {
    return this.host.sql.all('SELECT friend FROM friends WHERE account = ? ORDER BY friend', account).map((r) => r.friend);
  }

  notifyAccount(account, event) {
    for (const s of this.sockets()) if (s.att.account === account) this.send(s.conn, event);
  }

  notifyFriends(account, event) {
    for (const friend of this.friendsOf(account)) this.notifyAccount(friend, event);
  }

  expireRequests() {
    this.host.sql.run('DELETE FROM friend_requests WHERE ms < ?', this.host.now() - LIMITS.requestDays * DAY_MS);
  }

  makeFriends(a, b) {
    const now = this.host.now();
    this.host.sql.run('INSERT OR IGNORE INTO friends (account, friend, since) VALUES (?, ?, ?)', a, b, now);
    this.host.sql.run('INSERT OR IGNORE INTO friends (account, friend, since) VALUES (?, ?, ?)', b, a, now);
    this.host.sql.run('DELETE FROM friend_requests WHERE (sender = ? AND target = ?) OR (sender = ? AND target = ?)', a, b, b, a);
  }

  // Counted after the secret matched, so nobody can lock out another account by guessing at it.
  limitHello(att, account, now) {
    if (this.exempt(att) || this.guards.hello.take(account, now)) return;
    this.diagnose('hello_limited');
    fail('limit', 'too many sign-ins');
  }

  // A reconnect rewrites the account only when something changed or the last write is old.
  touchAccount(row, name, now, newSession) {
    if (newSession) {
      this.host.sql.run('UPDATE accounts SET name = ?, seen = ?, session = ? WHERE account = ?', name, now, now, row.account);
    } else if (row.name !== name || now - row.seen >= PROTECTION.seenRefreshMs) {
      this.host.sql.run('UPDATE accounts SET name = ?, seen = ? WHERE account = ?', name, now, row.account);
    }
  }

  limitRoomCreate(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { roomCreateAccount, roomCreateAddress } = this.guards;
    if (!roomCreateAccount.allows(att.account, now) || !roomCreateAddress.allows(address, now)) {
      this.diagnose('room_create_limited');
      fail('limit', 'creating rooms too fast');
    }
    roomCreateAccount.take(att.account, now);
    roomCreateAddress.take(address, now);
  }

  limitRoomJoin(att) {
    if (this.exempt(att) || this.guards.roomJoinAccount.take(att.account, this.host.now())) return;
    this.diagnose('room_join_limited');
    fail('limit', 'joining rooms too fast');
  }

  // Spent only by a request about to change a stored row, once it is valid: the game repeats most of its updates, and those
  // write nothing. A refusal spends nothing and writes nothing.
  limitWrite(att, kind) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const budget = WRITE_BUDGETS[kind];
    const spec = PROTECTION[budget.account];
    const account = this.guards[budget.account];
    const address = this.guards[budget.address];
    const group = ipGroup(att.ip);
    const socket = takeToken(att[budget.socket], spec, now);
    if (!socket || !account.allows(att.account, now) || !address.allows(group, now)) {
      this.diagnose('write_limited');
      fail('limit', 'writing too fast', { retry_ms: Math.ceil(1000 / spec.perSecond) });
    }
    att[budget.socket] = socket;
    account.take(att.account, now);
    address.take(group, now);
  }

  // The endpoint a client asks its peers to dial on another address than the observed one. Clients before `endpoint` name
  // only the address, from IPv6, and `port` is then that address's.
  claimedEndpoint(att, msg) {
    const claim = msg.endpoint === undefined && att.ip.includes(':') ? { ip: msg.public_ip, port: msg.port } : msg.endpoint;
    if (!isObject(claim) || ipv4Kind(claim.ip) !== 'public' || !isInt(claim.port, LIMITS.endpointMinPort, 0xffff)) return null;
    return { ip: claim.ip.split('.').map(Number).join('.'), port: claim.port };
  }

  // Peers send UDP toward a claimed endpoint and nothing can verify it, so a new one spends budget of the observed address,
  // of the account and of the address it names. Past any of them peers are not told it.
  advertisedEndpoint(att, claim, lan) {
    if (!claim) return null;
    const last = att.udp;
    if (last?.public_ip === claim.ip && last.port === claim.port && JSON.stringify(last.lan) === JSON.stringify(lan)) return claim;
    if (this.exempt(att)) return claim;
    const now = this.host.now();
    const { publicEndpoint, publicEndpointAccount, publicEndpointTarget } = this.guards;
    const budgets = [[publicEndpoint, ipGroup(att.ip)], [publicEndpointAccount, att.account], [publicEndpointTarget, claim.ip]];
    if (budgets.every(([guard, key]) => guard.allows(key, now))) {
      for (const [guard, key] of budgets) guard.take(key, now);
      return claim;
    }
    this.diagnose('public_endpoint_limited');
    return null;
  }

  // Party snapshots have their own budget, one lobby-wide and one per account and per address; a refusal spends none of
  // them, and none is shared with room.create or room.join.
  // Its own budget: a join publishes once and a reconnect republishes nothing, so a few updates a minute is plenty.
  limitAppearance(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { appearanceAccount, appearanceAddress } = this.guards;
    if (!appearanceAccount.allows(att.account, now) || !appearanceAddress.allows(address, now)) {
      this.diagnose('appearance_limited');
      fail('limit', 'appearance updates too fast', { retry_ms: Math.ceil(1000 / PROTECTION.appearanceAccount.perSecond) });
    }
    appearanceAccount.take(att.account, now);
    appearanceAddress.take(address, now);
  }

  limitBossReport(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { bossReportAll, bossReportAccount, bossReportAddress } = this.guards;
    if (!bossReportAll.allows('all', now) || !bossReportAccount.allows(att.account, now) ||
        !bossReportAddress.allows(address, now)) {
      this.diagnose('boss_report_limited');
      if (this.guards.rejects.take(`boss_report|${att.account}`, now)) this.track(() => this.bossTelemetry.noteRefused('rate_limited'));
      fail('limit', 'too many Boss Battle reports');
    }
    bossReportAll.take('all', now);
    bossReportAccount.take(att.account, now);
    bossReportAddress.take(address, now);
  }

  limitDeviceReport(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { deviceReportAll, deviceReportAccount, deviceReportAddress } = this.guards;
    if (!deviceReportAll.allows('all', now) || !deviceReportAccount.allows(att.account, now) ||
        !deviceReportAddress.allows(address, now)) {
      this.diagnose('device_report_limited');
      if (this.guards.rejects.take(`device_report|${att.account}`, now)) this.track(() => this.deviceDiagnostics.noteRefused('rate_limited'));
      fail('limit', 'too many device reports');
    }
    deviceReportAll.take('all', now);
    deviceReportAccount.take(att.account, now);
    deviceReportAddress.take(address, now);
  }

  // Reads only, but a ranking can scan many rows: one budget per account and address, and one for the whole lobby.
  limitLeaderboard(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { leaderboardAll, leaderboardAccount, leaderboardAddress } = this.guards;
    if (!leaderboardAll.allows('all', now) || !leaderboardAccount.allows(att.account, now) ||
        !leaderboardAddress.allows(address, now)) {
      this.diagnose('leaderboard_limited');
      // A busy reader is told when to come back; it is not abuse, so the socket and its other features stay up.
      const limited = new LobbyError('limit', 'too many leaderboard requests',
        { retry_ms: Math.ceil(1000 / PROTECTION.leaderboardAccount.perSecond) });
      limited.quiet = true;
      throw limited;
    }
    leaderboardAll.take('all', now);
    leaderboardAccount.take(att.account, now);
    leaderboardAddress.take(address, now);
  }

  // A leaderboard read that fails answers `unavailable` and never touches the rest of the lobby.
  leaderboardRead(att, op, read) {
    this.limitLeaderboard(att);
    try {
      return read();
    } catch (error) {
      if (error instanceof LobbyError) throw error;
      if (error?.code === 'bad_request') fail('bad_request', error.message);
      this.noteLeaderboardError(op, error);
      return fail('unavailable');
    }
  }

  // One part of an answer that can fail alone: it is left out (the client shows it as unknown, never zero) and the rest
  // of the answer still goes.
  leaderboardPart(op, read) {
    try {
      return read();
    } catch (error) {
      if (error instanceof LobbyError) throw error;
      this.noteLeaderboardError(op, error);
      return null;
    }
  }

  // The operation and the exception, in the log and in the dashboard's health keys (`error:<op>:<message>`); no account.
  noteLeaderboardError(op, error) {
    const message = String(error?.message ?? error).replace(/\s+/g, ' ').slice(0, 120);
    this.host.log(`lobby: ${op} error: ${error?.stack ?? error}`);
    this.diagnose('leaderboard_error');
    this.track(() => this.bossTelemetry.noteHealth(`error:${op}:${message}`));
  }

  leaderboardErrors() {
    return this.host.sql.all(`SELECT key, SUM(n) AS n, MAX(day) AS last_day FROM boss_telemetry_health
      WHERE key LIKE 'error:leaderboards%' GROUP BY key ORDER BY last_day DESC, n DESC LIMIT 20`)
      .map((r) => ({ error: r.key.slice('error:'.length), n: r.n, last_day: r.last_day }));
  }

  refuseCollection(reason) {
    this.track(() => this.bossTelemetry.noteRefused(`trophy_sync_${reason}`));
    fail('bad_request', reason);
  }

  // The public boards answer only accounts that take part: turning participation off also closes them to that account.
  requireParticipation(att) {
    if (this.leaderboards.participating(att.account)) return;
    const refused = new LobbyError(NOT_PARTICIPATING, 'Leaderboard Participation is off');
    refused.quiet = true;
    throw refused;
  }

  // Accounts whose saved name holds `text` (case-insensitive for ASCII), for the leaderboards' player search.
  searchAccounts(text) {
    const pattern = `%${text.replace(/[\\%_]/g, (c) => `\\${c}`)}%`;
    return this.host.sql.all(`SELECT account FROM accounts WHERE name LIKE ? ESCAPE '\\' LIMIT 200`, pattern).map((r) => r.account);
  }

  // Boss Battle Online now (rooms and seats) and the shared statistics of all time. Aggregates only.
  community() {
    const memo = this.communityMemo;
    const now = this.host.now();
    if (memo && now - memo.at < COMMUNITY_TTL_MS) return memo.value;
    const live = this.bossLive();
    const all = this.bossTelemetry.summary('all');
    const top = (list, field) => list.slice(0, 5).map((b) => ({ boss: b.boss, [field]: b[field] }));
    const value = {
      since: Number(this.meta('boss_telemetry_since')), hardest_min_sample: HARDEST_MIN_SAMPLE,
      online: { players_online: this.liveMetrics().online, active_parties: live.parties, players_in_boss_battle: live.players,
        waiting_for_players: live.waiting, parties_created: this.boss.totals().parties_created,
        parties_since: Number(this.meta('boss_since')) },
      community: { players: all.players.unique, solo_players: all.players.solo, multiplayer_players: all.players.multi,
        attempts: all.attempts, individual_wins: all.wins, deaths: all.deaths, win_rate: all.win_rate,
        online_fights_won: all.encounters.online_won, fight_all_clears: all.fight_all.clears },
      most_played: top(all.most_played, 'attempts'),
      most_defeated: top(all.most_defeated, 'wins'),
      classes: all.classes.filter((c) => c.attempts > 0).sort((a, b) => b.attempts - a.attempts)
        .map((c) => ({ class: c.class, attempts: c.attempts })),
      hardest: all.hardest.slice(0, 5).map((b) => ({ boss: b.boss, win_rate: b.win_rate, sample: b.wins + b.deaths })),
      ranked_classes: this.leaderboardPart('leaderboards.community.ranked_classes', () => this.leaderboards.classUse()),
      classes_of: this.leaderboardPart('leaderboards.community.classes_of', () => this.leaderboards.classBreakdown()),
      combat: this.leaderboardPart('leaderboards.community.combat', () => this.leaderboards.combatTotals()),
      difficulties: this.host.sql.all(`SELECT difficulty, SUM(n) AS attempts FROM boss_totals WHERE kind = 0 AND difficulty >= 0
        GROUP BY difficulty ORDER BY attempts DESC`).map((r) => ({ difficulty: DIFFICULTIES[r.difficulty], attempts: r.attempts }))
        .filter((r) => r.difficulty),
    };
    if (value.ranked_classes && value.classes_of) this.communityMemo = { at: now, value };
    return value;
  }

  limitPartyReport(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { partyReportAll, partyReportAccount, partyReportAddress } = this.guards;
    if (!partyReportAll.allows('all', now) || !partyReportAccount.allows(att.account, now) ||
        !partyReportAddress.allows(address, now)) {
      this.diagnose('party_report_limited');
      fail('limit', 'too many party reports');
    }
    partyReportAll.take('all', now);
    partyReportAccount.take(att.account, now);
    partyReportAddress.take(address, now);
  }

  limitCommsReport(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { commsReportAll, commsReportAccount, commsReportAddress } = this.guards;
    if (!commsReportAll.allows('all', now) || !commsReportAccount.allows(att.account, now) ||
        !commsReportAddress.allows(address, now)) {
      this.diagnose('comms_report_limited');
      fail('limit', 'too many comms reports');
    }
    commsReportAll.take('all', now);
    commsReportAccount.take(att.account, now);
    commsReportAddress.take(address, now);
  }

  // In memory, so a flood of refused attempts costs no SQL; the quota is counted in SQL because it has to outlive the
  // object's hibernation.
  limitIncidentAttempt(att) {
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { incidentAll, incidentAccount, incidentAddress } = this.guards;
    if (!incidentAll.allows('all', now) || !incidentAccount.allows(att.account, now) || !incidentAddress.allows(address, now)) {
      this.diagnose('incident_limited');
      fail('limit', 'too many report attempts');
    }
    incidentAll.take('all', now);
    incidentAccount.take(att.account, now);
    incidentAddress.take(address, now);
  }

  // Its own budget: a lookup is no report, and no report's quota pays for it.
  limitIncidentLookup(att, guard) {
    const now = this.host.now();
    const address = ipGroup(att.ip);
    if (!this.guards.incidentLookupAll.allows('all', now) || !this.guards[guard].allows(address, now)) fail('limit', 'too many lookups');
    this.guards.incidentLookupAll.take('all', now);
    this.guards[guard].take(address, now);
  }

  // Its own budget as well: a dump upload is no report, and no report's quota pays for it or for a resumed chunk.
  limitIncidentDump(att) {
    const now = this.host.now();
    const address = ipGroup(att.ip);
    if (!this.guards.incidentLookupAll.allows('all', now) || !this.guards.incidentDumpAddress.allows(address, now)) fail('limit', 'too many uploads');
    this.guards.incidentLookupAll.take('all', now);
    this.guards.incidentDumpAddress.take(address, now);
  }

  newTicket() {
    let ticket;
    do ticket = `DCP-${this.randomCode(6)}`;
    while (this.incidents.taken(ticket));
    return ticket;
  }

  incidentList() {
    return this.incidents.list();
  }

  incident(ticket) {
    return this.incidents.get(ticket);
  }

  incidentForAdmin(ticket) {
    const found = this.incident(ticket);
    return found ? { ...found, ...this.incidents.status(ticket), ...this.incidents.dumpSummary(ticket) } : null;
  }

  incidentDump(ticket) {
    const content = this.incidents.dumpContent(ticket);
    return content ? { file: this.incidents.dump(ticket).file, bytes: content } : null;
  }

  setIncidentStatus(ticket, change) {
    return this.incidents.setStatus(ticket, change, this.host.now());
  }

  deleteIncident(ticket) {
    return this.incidents.remove(ticket);
  }

  requireFriendRoom(a, b) {
    if (this.friendCount(a) >= LIMITS.friends || this.friendCount(b) >= LIMITS.friends) fail('limit', 'friend list full');
  }

  // Players who kept the default name stay apart. Salted, so an alias cannot be checked against an account.
  displayName(account, name) {
    if (name !== DEFAULT_NAME) return name;
    return `${DEFAULT_NAME}-${sha256Hex(`${this.salt}|alias|${account}`).slice(0, 4).toUpperCase()}`;
  }

  // Beside `name`, never in place of it: the game matches room members to friends by the real name.
  shownAs(account, name) {
    const shown = this.displayName(account, name);
    return shown === name ? {} : { display_name: shown };
  }

  // ---- public lobby ----
  // Presence is the socket's own attachment, so publishing writes no SQL and it ends with the socket. `player` is random
  // for each publish: it names a row of this list and nothing else.
  showInLobby(att, now) {
    att.lobby = { player: this.randomHex(16), since: now, seen: now };
  }

  hideFromLobby(account) {
    for (const { conn, att } of this.sockets()) {
      if (att.account !== account || !att.lobby) continue;
      delete att.lobby;
      conn.setAttachment(att);
    }
  }

  // Everyone listed now, newest first, one row per account. Keepalives never reach this object, so the host says when
  // the last one passed.
  lobbyEntries() {
    const oldest = this.host.now() - LIMITS.lobbyStaleMs;
    const listed = this.sockets().filter(({ conn, att }) => att.lobby && Math.max(att.lobby.seen, conn.keepaliveAt()) >= oldest);
    listed.sort((a, b) => b.att.lobby.since - a.att.lobby.since || a.att.lobby.player.localeCompare(b.att.lobby.player));
    const entries = new Map();
    for (const s of listed) if (!entries.has(s.att.account)) entries.set(s.att.account, s);
    return [...entries.values()];
  }

  // Selects instead of expireRequests(): reading the list writes nothing.
  lobbyRelations(account) {
    const since = this.host.now() - LIMITS.requestDays * DAY_MS;
    const accounts = (query, key) => new Set(this.host.sql.all(query, account, since).map((r) => r[key]));
    const friends = new Set(this.friendsOf(account));
    const incoming = accounts('SELECT sender FROM friend_requests WHERE target = ? AND ms >= ?', 'sender');
    const outgoing = accounts('SELECT target FROM friend_requests WHERE sender = ? AND ms >= ?', 'target');
    return (other) => {
      if (friends.has(other)) return 'friend';
      if (incoming.has(other)) return 'incoming';
      return outgoing.has(other) ? 'pending' : 'none';
    };
  }

  lobbyRefused(what) {
    this.diagnose('public_lobby_limited');
    fail('limit', what);
  }

  limitLobbyPublish(att) {
    if (this.exempt(att) || this.guards.lobbyPublishAccount.take(att.account, this.host.now())) return;
    this.lobbyRefused('publishing too fast');
  }

  limitLobbyList(att) {
    if (this.exempt(att)) return;
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { lobbyListAccount, lobbyListAddress } = this.guards;
    if (!lobbyListAccount.allows(att.account, now) || !lobbyListAddress.allows(address, now)) this.lobbyRefused('listing too fast');
    lobbyListAccount.take(att.account, now);
    lobbyListAddress.take(address, now);
  }

  // Only someone listed themselves can reach a listed player, and only for as long as that player stays listed.
  lobbyTarget(att, player) {
    if (typeof player !== 'string' || !LOBBY_PLAYER.test(player)) fail('bad_request', 'player');
    if (!att.lobby) fail('not_visible');
    if (!this.exempt(att) && !this.guards.lobbyRequestAccount.take(att.account, this.host.now())) this.lobbyRefused('asking too fast');
    const entry = this.lobbyEntries().find((e) => e.att.lobby.player === player);
    if (!entry) fail('not_found');
    return this.accountRow(entry.att.account);
  }

  // Only characters the official client reports clean may play a room; a client that reports nothing is not assumed clean.
  requireCleanCharacters(account, integrity) {
    if (integrity === 0) return;
    const code = integrity === null ? SAVE_INTEGRITY_UNKNOWN : SAVE_INTEGRITY_MARKED;
    this.countReject(code, account);
    fail(code);
  }

  accountByCode(text) {
    return this.host.sql.get('SELECT * FROM accounts WHERE code = ?', normalizeFriendCode(text)) ?? fail('not_found');
  }
}

const HANDLERS = {
  hello(att, msg) {
    if (att.hello) fail('bad_request', 'already greeted');
    if (msg.proto !== PROTOCOL) {
      if (!att.protoRejected) this.countReject('lobby_protocol', ipGroup(att.ip));
      att.protoRejected = true;
      fail('proto');
    }
    if (typeof msg.game !== 'string' || !/^[A-Za-z0-9._-]{1,32}$/.test(msg.game)) fail('bad_request', 'game');
    const account = decimalId(msg.account);
    if (typeof msg.secret !== 'string' || !/^[0-9a-f]{64}$/.test(msg.secret)) fail('bad_request', 'secret');
    const integrity = integrityFlags(msg);
    const name = cleanText(msg.name ?? '', LIMITS.nameChars) || 'Player';
    const hash = sha256Hex(msg.secret);
    const now = this.host.now();
    const presence = msg.presence !== false;
    let row = this.accountRow(account);
    if (row && row.secret_hash !== hash) fail('unauthorized');
    this.limitHello(att, account, now);
    let newSession = presence;
    if (!row) {
      const ipKey = this.ipKey(att.ip);
      if (!(this.local && isLocalAddress(att.ip))) {
        this.host.sql.run('DELETE FROM registrations WHERE ms < ?', now - DAY_MS);
        const recent = this.host.sql.get('SELECT COUNT(*) AS n FROM registrations WHERE ip = ?', ipKey).n;
        if (recent >= LIMITS.registrationsPerIpPerDay) fail('limit', 'too many new accounts');
      }
      row = this.registerAccount(account, hash, name, presence);
      this.host.sql.run('INSERT INTO registrations (ip, ms) VALUES (?, ?)', ipKey, now);
    } else {
      newSession = presence && now - row.session >= PROTECTION.sessionWindowMs;
      this.touchAccount(row, name, now, newSession);
    }
    const wasOnline = presence && this.presentSockets(account).length > 0;
    const online = isInt(msg.online_protocol, 1, 0xffff) ? msg.online_protocol : 0;
    const version = cleanText(msg.version ?? '', LIMITS.versionChars);
    const platform = cleanText(msg.platform ?? '', LIMITS.platformChars);
    const client = typeof msg.client === 'string' ? cleanText(msg.client, LIMITS.clientChars) : '';
    Object.assign(att, { hello: true, account, name, presence, game: msg.game, room: 0, member: 0, online_protocol: online,
      version, platform, client, project: projectOf(client), relay: msg.relay === true, story_session: msg.story_session === true,
      boss_battle_session: msg.boss_battle_session === true, appearance: msg.appearance === true,
      combat_room: msg.combat_room === true, integrity_flags: integrity,
      launcher: typeof msg.leaderboard_participation === 'boolean' });
    if (att.relay) this.relays.negotiated();
    if (msg.lobby === true && presence && LOBBY_NAME.test(name)) this.showInLobby(att, now);
    if (typeof msg.leaderboard_participation === 'boolean') {
      this.track(() => this.leaderboards.setParticipation(account, msg.leaderboard_participation, now));
    }
    this.index = null;
    if (presence && !wasOnline) this.notifyFriends(account, { ev: 'friend.online', account, name });
    if (newSession) this.track(() => this.metrics.session(att));
    else if (presence) this.diagnose('hello_reconnect_deduped');
    this.diagnose('hello_accepted');
    if (presence) this.track(() => this.sharedOnline.account(att.project, account));
    this.tally('client_connection', `${att.project}|${clientRow(att).kind}`);
    return { account, name, friend_code: formatFriendCode(row.code), ip: att.ip, time: now,
      capabilities: { ...CAPABILITIES, story_session: true, boss_battle_session: true, appearance: true, udp_endpoint: true,
        save_integrity: true, integrity_update: true, clean_online_required: this.cleanOnlineRequired,
        ...(att.combat_room ? { combat_room: true } : {}),
        boss_telemetry: TELEMETRY_FORMAT,
        device_diagnostics: DEVICE_DIAGNOSTICS_FORMAT,
        leaderboards: LEADERBOARDS_FORMAT } };
  },

  worlds(att) {
    const rooms = this.host.sql.all('SELECT id FROM rooms WHERE game = ?', att.game);
    let members = 0;
    for (const r of rooms) members += this.host.sql.get('SELECT COUNT(*) AS n FROM members WHERE room = ?', r.id).n;
    return { worlds: [{ world: 1, rooms: rooms.length, members }] };
  },

  udp(att, msg) {
    if (!isInt(msg.port, 1, 0xffff)) fail('bad_request', 'port');
    const lanIn = msg.lan ?? [];
    if (!Array.isArray(lanIn) || lanIn.length > LIMITS.lanCandidates) fail('bad_request', 'lan');
    const lan = [];
    for (const c of lanIn) {
      if (!isObject(c) || !isInt(c.port, 1, 0xffff)) fail('bad_request', 'lan');
      if (['private', 'loopback', 'link'].includes(ipv4Kind(c.ip))) lan.push({ ip: c.ip, port: c.port });
    }
    const rows = att.room ? this.memberRows(att.room) : [];
    const me = rows.find((m) => m.member === att.member);
    const lanText = JSON.stringify(lan);
    // Without an accepted claim `port` goes with the observed address, never with the claimed one.
    const stored = (claim) => ({ public_ip: claim?.ip ?? '', port: claim?.port ?? msg.port });
    const differs = (to) => me.ip !== att.ip || me.public_ip !== to.public_ip || me.port !== to.port || me.lan !== lanText;
    const claim = this.claimedEndpoint(att, msg);
    if (me && differs(stored(claim))) this.limitWrite(att, 'state');
    const told = stored(this.advertisedEndpoint(att, claim, lan));
    att.udp = { ip: att.ip, ...told, lan };
    if (me) {
      const changed = differs(told);
      if (changed) {
        this.host.sql.run('UPDATE members SET ip = ?, public_ip = ?, port = ?, lan = ? WHERE room = ? AND member = ?', att.ip,
          told.public_ip, told.port, lanText, att.room, att.member);
        Object.assign(me, { ip: att.ip, ...told, lan: lanText });
      }
      if (changed || !told.public_ip) for (const other of rows) if (other.member !== att.member) this.sendPeer(att.room, me, other);
    }
    return { ip: att.ip, port: told.port, ...(told.public_ip && { public_ip: told.public_ip }) };
  },

  'room.create'(att, msg) {
    if (att.room) fail('in_room');
    if (att.presence && this.cleanOnlineRequired) this.requireCleanCharacters(att.account, att.integrity_flags);
    if (!isInt(msg.world, 1, 0xffff) || !isInt(msg.slots, 1, MEMBER_IDS.length)) fail('bad_request', 'room');
    let flags = uint32(msg.flags ?? 0);
    const ints = merge([], intAttrs(msg.ints), LIMITS.intAttrsPerRoom);
    if (isStorySession(ints)) {
      if (!att.story_session) fail('bad_request', 'story_session');
      flags = (flags | FLAG_HIDDEN) >>> 0;
    }
    if (bossBattleOf(ints) > 0 && !att.boss_battle_session) fail('bad_request', 'boss_battle_session');
    const difficulty = difficultyCategory(msg.difficulty);
    if (difficulty === null) fail('bad_request', 'difficulty');
    const binInt = merge([], withoutCombatState(binAttrs(msg.bin_int)), LIMITS.binAttrsPerArray);
    const binExt = merge([], binAttrs(msg.bin_ext), LIMITS.binAttrsPerArray);
    const memberBin = binAttrs(msg.member_bin);
    this.limitRoomCreate(att);
    const last = Number(this.meta('room_id') ?? FIRST_ROOM_ID - 1);
    const id = last + 1;
    this.setMeta('room_id', id);
    let code;
    do code = this.randomCode(6);
    while (this.host.sql.get('SELECT 1 AS x FROM rooms WHERE code = ?', code));
    this.host.sql.run(`INSERT INTO rooms (id, game, world, slots, flags, owner, code, key, ints, bin_int, bin_ext, created,
      online_protocol, peak_members, platforms, difficulty, clients) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?, ?)`, id,
    att.game, msg.world, msg.slots, (flags & ~FLAG_FULL) >>> 0, MEMBER_IDS[0], code, this.randomHex(16), JSON.stringify(ints),
    JSON.stringify(binInt), JSON.stringify(binExt), this.host.now(), att.online_protocol ?? 0, platformBit(att.platform), difficulty,
    clientBit(att.client, att.platform));
    this.insertMember(att, id, MEMBER_IDS[0], memberBin);
    this.track(() => this.metrics.count('rooms_created'));
    this.track(() => this.metrics.shared('room_host_project', projectOf(att.client)));
    if (isStorySession(ints)) {
      this.track(() => this.metrics.count('story_rooms'));
      this.noteStoryParticipation(id, att, STORY_ROLES.host);
    }
    this.diagnose('room_create_accepted');
    return { room: this.fullRoom(this.roomRow(id), att), me: MEMBER_IDS[0], ...this.appearanceSnapshot(att, id) };
  },

  'room.search'(att, msg) {
    const from = isInt(msg.from, 1, 0x7fffffff) ? msg.from : 1;
    const count = isInt(msg.count, 1, LIMITS.searchMax) ? msg.count : LIMITS.searchMax;
    let rooms;
    if (msg.code !== undefined) {
      if (typeof msg.code !== 'string') fail('bad_request', 'code');
      rooms = this.host.sql.all('SELECT * FROM rooms WHERE game = ? AND code = ?', att.game, msg.code.toUpperCase().trim())
        .filter((room) => !(room.flags & FLAG_CLOSED));
    } else {
      if (!isInt(msg.world, 0, 0xffff)) fail('bad_request', 'world');
      const mask = uint32(msg.flag_mask ?? 0);
      const value = uint32(msg.flag_value ?? 0);
      const filters = msg.filters ?? [];
      if (!Array.isArray(filters)) fail('bad_request', 'filters');
      const checks = filters.slice(0, LIMITS.filters).map((f) => {
        if (!Array.isArray(f) || f.length !== 3 || !isInt(f[0], 0, 0xffff) || !isInt(f[1], 1, 6)) fail('bad_request', 'filter');
        return [f[0], f[1], uint32(f[2])];
      });
      rooms = this.host.sql.all('SELECT * FROM rooms WHERE game = ? AND (? = 0 OR world = ?) ORDER BY id', att.game,
        msg.world, msg.world).filter((room) => {
        if (room.flags & (FLAG_CLOSED | FLAG_HIDDEN)) return false;
        if (((room.flags & mask) >>> 0) !== ((value & mask) >>> 0)) return false;
        const ints = new Map(JSON.parse(room.ints));
        return checks.every(([id, op, want]) => {
          const have = ints.get(id) ?? 0;
          return [have === want, have !== want, have < want, have <= want, have > want, have >= want][op - 1];
        });
      });
    }
    const bossSearch = msg.boss_battle === true;
    rooms = rooms.filter((room) => {
      const boss = roomBossBattle(room);
      return bossSearch ? boss === BOSS_BATTLE_OPEN : boss <= 0;
    });
    const open = [];
    let incompatible = 0;
    for (const room of rooms) {
      const members = this.memberRows(room.id);
      if (members.length >= room.slots) continue;
      if (compatible(att, room)) open.push(this.briefRoom(room, members));
      else incompatible++;
    }
    return { total: open.length, from, rooms: open.slice(from - 1, from - 1 + count), incompatible };
  },

  'room.join'(att, msg) {
    if (att.room) fail('in_room');
    if (att.presence && this.cleanOnlineRequired) this.requireCleanCharacters(att.account, att.integrity_flags);
    let room;
    if (msg.code !== undefined) {
      if (typeof msg.code !== 'string') fail('bad_request', 'code');
      room = this.host.sql.get('SELECT * FROM rooms WHERE code = ?', msg.code.toUpperCase().trim()) ?? null;
    } else {
      room = this.roomRow(Number(decimalId(msg.room)));
    }
    if (!room || room.game !== att.game) fail('not_found');
    if (!compatible(att, room)) {
      this.countReject('online_protocol', att.account);
      const owner = this.memberRow(room.id, room.owner);
      fail('incompatible', '', { online_protocol: room.online_protocol, ...clientOf(owner) });
    }
    if (!att.story_session && isStorySession(JSON.parse(room.ints))) {
      this.countReject('story_session', att.account);
      const owner = this.memberRow(room.id, room.owner);
      fail('incompatible', '', { online_protocol: room.online_protocol, story_session_required: true, ...clientOf(owner) });
    }
    const boss = roomBossBattle(room);
    const bossJoin = msg.boss_battle === true;
    if ((boss > 0 && !att.boss_battle_session) || (boss <= 0 && bossJoin)) {
      this.countReject('boss_battle', att.account);
      const owner = this.memberRow(room.id, room.owner);
      fail('incompatible', '', { online_protocol: room.online_protocol, ...(boss > 0 ? { boss_battle_required: true }
        : { boss_battle_only: true }), ...clientOf(owner) });
    }
    if (boss > BOSS_BATTLE_OPEN) fail('closed');
    const members = this.memberRows(room.id);
    if (members.length >= room.slots) fail('full');
    if (room.flags & FLAG_CLOSED) fail('closed');
    const taken = new Set(members.map((m) => m.member));
    const memberId = MEMBER_IDS.slice(0, room.slots).find((id) => !taken.has(id));
    if (!memberId) fail('full');
    const memberBin = binAttrs(msg.member_bin);
    this.limitRoomJoin(att);
    this.insertMember(att, room.id, memberId, memberBin);
    this.host.sql.run('UPDATE rooms SET peak_members = MAX(peak_members, ?) WHERE id = ? AND peak_members > 0', members.length + 1,
      room.id);
    this.host.sql.run('UPDATE rooms SET platforms = platforms | ? WHERE id = ? AND platforms > 0', platformBit(att.platform), room.id);
    this.host.sql.run('UPDATE rooms SET clients = clients | ? WHERE id = ? AND clients > 0', clientBit(att.client, att.platform),
      room.id);
    const hostProject = projectOf(members.find((m) => m.member === room.owner)?.client);
    this.track(() => this.metrics.shared('join_projects', `${hostProject}>${projectOf(att.client)}`));
    const joined = this.memberView(this.memberRow(room.id, memberId));
    this.toRoom(room.id, { ev: 'room.member_joined', room: String(room.id), member: joined }, memberId);
    const roomId = room.id;
    this.later(() => this.exchangeEndpoints(roomId, memberId));
    this.track(() => this.metrics.count('room_joins'));
    if (roomIsStory(room)) {
      this.track(() => this.metrics.count('story_guest_joins'));
      this.noteStoryParticipation(room.id, att, STORY_ROLES.guest);
    }
    if (boss > 0) this.noteBossParty(room.id);
    return { room: this.fullRoom(this.roomRow(room.id), att), me: memberId, ...this.appearanceSnapshot(att, room.id) };
  },

  'room.leave'(att, msg) {
    if (!att.room || Number(decimalId(msg.room)) !== att.room) return {};
    const { room, member } = att;
    att.room = 0;
    att.member = 0;
    this.removeMember(room, member, 'leave');
    return {};
  },

  // Retakes a seat held after a lost connection (LIMITS.graceMs). The events held for it follow the answer, then the
  // endpoints: peer events are not held, so a member who joined meanwhile is known only from here.
  'room.resume'(att, msg, conn) {
    if (att.room) fail('in_room');
    const roomId = Number(decimalId(msg.room));
    if (!isInt(msg.member, 1, 0xffff)) fail('bad_request', 'member');
    const member = this.memberRow(roomId, msg.member);
    if (!member || member.account !== att.account) fail('not_found');
    if (member.grace_until !== null && member.grace_until <= this.host.now()) fail('not_found');
    const found = this.socketByCid(member.conn);
    const old = found && found.att.cid !== att.cid ? found : null;
    if (!old && member.grace_until === null && member.conn !== null) fail('not_found');
    this.relays.forgetMember(roomId, msg.member);
    if (old) {
      this.relays.forgetConnection(old.att.cid);
      old.att.room = 0;
      old.conn.setAttachment(old.att);
      try {
        old.conn.close(4001, 'seat taken by a new connection');
      } catch {
        // Already closing.
      }
    }
    const udp = memberEndpoint(att);
    this.host.sql.run(`UPDATE members SET conn = ?, grace_until = NULL, held = '[]', name = ?, ip = ?, public_ip = ?, port = ?,
      lan = ?, client = ? WHERE room = ? AND member = ?`, att.cid, att.name, udp.ip, udp.public_ip, udp.port, JSON.stringify(udp.lan),
    att.client ?? '', roomId, msg.member);
    this.host.sql.run('UPDATE rooms SET clients = clients | ? WHERE id = ? AND clients > 0', clientBit(att.client, att.platform),
      roomId);
    att.room = roomId;
    att.member = msg.member;
    if (roomBossBattle(this.roomRow(roomId)) > 0) this.noteBossParty(roomId);
    const held = JSON.parse(member.held);
    this.later(() => {
      for (const event of held) {
        if (!att.combat_room && event.ev === 'room.internal') {
          event.bin_int = withoutCombatState(event.bin_int);
        }
        this.send(conn, event);
      }
      this.exchangeEndpoints(roomId, msg.member);
    });
    return { room: this.fullRoom(this.roomRow(roomId), att), me: msg.member, ...this.appearanceSnapshot(att, roomId) };
  },

  // A member's custom look for the other members' renderers: stored with the seat, so a member who joins later gets it in
  // its join answer, and gone with the seat. Sent only to members that declared appearance; never held, never logged.
  'room.appearance'(att, msg) {
    if (!att.appearance) fail('bad_request', 'appearance');
    const room = this.requireRoom(att, msg.room);
    const data = appearanceData(msg.appearance);
    const me = this.memberRow(room.id, att.member);
    if (!me) fail('not_found');
    if (me.appearance === data) return {};
    this.limitAppearance(att);
    this.host.sql.run('UPDATE members SET appearance = ? WHERE room = ? AND member = ?', data, room.id, att.member);
    const event = { ev: 'room.appearance', room: String(room.id), member: att.member, appearance: appearanceView(data) };
    const roomId = room.id;
    this.later(() => this.toAppearanceMembers(roomId, event, att.member));
    return {};
  },

  'room.set_internal'(att, msg) {
    const room = this.requireRoom(att, msg.room);
    this.requireOwner(att, room);
    const mask = uint32(msg.flag_mask ?? 0);
    const value = uint32(msg.flag_value ?? 0);
    const changed = binAttrs(msg.bin_int);
    const legacyAttrs = withoutCombatState(changed);
    for (const [id, data] of changed) {
      if (id !== COMBAT_STATE_ATTR) continue;
      const count = Number.parseInt(data.slice(20, 22), 16);
      if (!att.combat_room || !data.startsWith('01') || !isInt(count, 0, 4) || data.length !== 2 * (11 + count * 36)) {
        fail('bad_request', 'combat room state');
      }
    }
    const binInt = merge(JSON.parse(room.bin_int), changed, LIMITS.binAttrsPerArray);
    let flags = (((room.flags & ~mask) | (value & mask)) & ~FLAG_FULL) >>> 0;
    // The game reopens its room with HIDDEN under the mask; a story room stays out of random search.
    if (roomIsStory(room)) flags = (flags | FLAG_HIDDEN) >>> 0;
    const binIntText = JSON.stringify(binInt);
    if (flags === room.flags && binIntText === room.bin_int) return {};
    this.limitWrite(att, 'state');
    this.host.sql.run('UPDATE rooms SET flags = ?, bin_int = ? WHERE id = ?', flags, binIntText, room.id);
    if (roomBossBattle(room) > 0) {
      const stateOf = (list) => list.find(([id]) => id === BOSS_STATE_ATTR)?.[1];
      this.track(() => this.boss.notePublished(stateOf(JSON.parse(room.bin_int)), stateOf(changed)));
    }
    const count = this.memberRows(room.id).length;
    const event = { ev: 'room.internal', room: String(room.id), flags: this.roomFlags({ ...room, flags }, count), bin_int: changed };
    const legacyEvent = legacyAttrs.length === changed.length ? event
      : legacyAttrs.length || flags !== room.flags ? { ...event, bin_int: legacyAttrs } : null;
    this.toRoom(room.id, event, att.member, true, legacyEvent);
    return {};
  },

  'room.set_external'(att, msg) {
    const room = this.requireRoom(att, msg.room);
    this.requireOwner(att, room);
    const ints = merge(JSON.parse(room.ints), intAttrs(msg.ints), LIMITS.intAttrsPerRoom);
    if (!att.story_session && isStorySession(ints)) fail('bad_request', 'story_session');
    if (!att.boss_battle_session && bossBattleOf(ints) > 0) fail('bad_request', 'boss_battle_session');
    const binExt = merge(JSON.parse(room.bin_ext), binAttrs(msg.bin_ext), LIMITS.binAttrsPerArray);
    const intsText = JSON.stringify(ints);
    const binExtText = JSON.stringify(binExt);
    const flags = isStorySession(ints) ? (room.flags | FLAG_HIDDEN) >>> 0 : room.flags;
    if (intsText === room.ints && binExtText === room.bin_ext && flags === room.flags) return {};
    this.limitWrite(att, 'state');
    this.host.sql.run('UPDATE rooms SET ints = ?, bin_ext = ?, flags = ? WHERE id = ?', intsText, binExtText, flags, room.id);
    if (bossBattleOf(ints) > 0 && roomBossBattle(room) <= 0) this.noteBossParty(room.id);
    return {};
  },

  'room.kick'(att, msg) {
    const room = this.requireRoom(att, msg.room);
    this.requireOwner(att, room);
    if (!isInt(msg.member, 1, 0xffff) || msg.member === att.member) fail('bad_request', 'member');
    const target = this.memberRow(room.id, msg.member);
    if (!target) fail('not_found');
    const s = this.socketByCid(target.conn);
    if (s) {
      s.att.room = 0;
      s.att.member = 0;
      s.conn.setAttachment(s.att);
      this.send(s.conn, { ev: 'room.kicked', room: String(room.id) });
    }
    this.removeMember(room.id, msg.member, 'kicked');
    return {};
  },

  // Room chat: never stored, never held for a seat in its grace period.
  chat(att, msg) {
    if (!att.room) fail('not_found', 'not in a room');
    const bucket = takeToken(att.rc, BUCKETS.chat, this.host.now());
    if (!bucket) fail('limit', 'slow down');
    att.rc = bucket;
    const text = cleanText(msg.text, LIMITS.chatChars);
    if (!text) fail('bad_request', 'empty');
    const roomId = att.room;
    const event = { ev: 'chat', room: String(roomId), member: att.member, account: att.account, name: att.name, text };
    this.later(() => this.toRoom(roomId, event, 0, false));
    return {};
  },

  'presence.set'(att, msg) {
    const data = hexBytes(msg.data ?? '', LIMITS.presenceDataBytes);
    const status = hexBytes(msg.status ?? '', LIMITS.presenceStatusBytes);
    att.pdata = data || undefined;
    att.pstatus = data && status ? status : undefined;
    return {};
  },

  'friends.list'(att) {
    return { friends: this.friendsOf(att.account).map((f) => this.friendView(f, att.game)) };
  },

  'friends.requests'(att) {
    this.expireRequests();
    const named = (rows, key) => rows.map((r) => {
      const name = this.accountRow(r[key])?.name ?? '';
      return { account: r[key], name, ...this.shownAs(r[key], name), ms: r.ms };
    });
    return {
      incoming: named(this.host.sql.all('SELECT sender, ms FROM friend_requests WHERE target = ? ORDER BY ms', att.account), 'sender'),
      outgoing: named(this.host.sql.all('SELECT target, ms FROM friend_requests WHERE sender = ? ORDER BY ms', att.account), 'target'),
    };
  },

  'friends.add'(att, msg) {
    const target = msg.player !== undefined ? this.lobbyTarget(att, msg.player) : this.accountByCode(msg.code);
    if (target.account === att.account) fail('bad_request', 'own code');
    const result = { account: target.account, name: target.name, ...this.shownAs(target.account, target.name) };
    if (this.areFriends(att.account, target.account)) return { ...result, state: 'friends' };
    this.expireRequests();
    if (this.host.sql.get('SELECT 1 AS x FROM friend_requests WHERE sender = ? AND target = ?', target.account, att.account)) {
      this.requireFriendRoom(att.account, target.account);
      this.limitWrite(att, 'friend');
      this.makeFriends(att.account, target.account);
      this.notifyAccount(target.account, { ev: 'friend.added', friend: this.friendView(att.account, att.game) });
      return { ...result, state: 'friends' };
    }
    if (this.host.sql.get('SELECT 1 AS x FROM friend_requests WHERE sender = ? AND target = ?', att.account, target.account)) {
      return { ...result, state: 'pending' };
    }
    const outgoing = this.host.sql.get('SELECT COUNT(*) AS n FROM friend_requests WHERE sender = ?', att.account).n;
    const incoming = this.host.sql.get('SELECT COUNT(*) AS n FROM friend_requests WHERE target = ?', target.account).n;
    if (outgoing >= LIMITS.pendingOut || incoming >= LIMITS.pendingIn) fail('limit', 'too many pending requests');
    this.requireFriendRoom(att.account, target.account);
    this.limitWrite(att, 'friend');
    this.host.sql.run('INSERT INTO friend_requests (sender, target, ms) VALUES (?, ?, ?)', att.account, target.account, this.host.now());
    this.notifyAccount(target.account, { ev: 'friend.request', account: att.account, name: att.name });
    return { ...result, state: 'pending' };
  },

  'friends.accept'(att, msg) {
    const sender = decimalId(msg.account);
    this.expireRequests();
    if (!this.host.sql.get('SELECT 1 AS x FROM friend_requests WHERE sender = ? AND target = ?', sender, att.account)) fail('not_found');
    this.requireFriendRoom(att.account, sender);
    this.limitWrite(att, 'friend');
    this.makeFriends(att.account, sender);
    this.notifyAccount(sender, { ev: 'friend.added', friend: this.friendView(att.account, att.game) });
    return { friend: this.friendView(sender, att.game) };
  },

  'friends.decline'(att, msg) {
    const other = msg.player !== undefined ? this.lobbyTarget(att, msg.player).account : decimalId(msg.account);
    const before = this.host.sql.get(`SELECT COUNT(*) AS n FROM friend_requests WHERE (sender = ? AND target = ?)
      OR (sender = ? AND target = ?)`, other, att.account, att.account, other).n;
    if (!before) fail('not_found');
    this.limitWrite(att, 'friend');
    this.host.sql.run('DELETE FROM friend_requests WHERE (sender = ? AND target = ?) OR (sender = ? AND target = ?)', other,
      att.account, att.account, other);
    return {};
  },

  'friends.remove'(att, msg) {
    const other = decimalId(msg.account);
    const were = this.areFriends(att.account, other);
    const pending = this.host.sql.get(`SELECT 1 AS x FROM friend_requests WHERE (sender = ? AND target = ?)
      OR (sender = ? AND target = ?)`, other, att.account, att.account, other);
    if (!were && !pending) return {};
    this.limitWrite(att, 'friend');
    this.host.sql.run('DELETE FROM friends WHERE (account = ? AND friend = ?) OR (account = ? AND friend = ?)', att.account,
      other, other, att.account);
    this.host.sql.run('DELETE FROM friend_requests WHERE (sender = ? AND target = ?) OR (sender = ? AND target = ?)', other,
      att.account, att.account, other);
    if (were) this.notifyAccount(other, { ev: 'friend.removed', account: att.account });
    return {};
  },

  // Opt-in only. The name and the account are the session's: nothing in the request can set them.
  'lobby.publish'(att, msg) {
    if (typeof msg.visible !== 'boolean') fail('bad_request', 'visible');
    if (!msg.visible) {
      this.hideFromLobby(att.account);
      return { visible: false };
    }
    if (att.lobby) return { visible: true };
    if (!att.presence) fail('not_found', 'no presence');
    if (!LOBBY_NAME.test(att.name)) fail('bad_request', 'name');
    this.limitLobbyPublish(att);
    this.showInLobby(att, this.host.now());
    return { visible: true };
  },

  // Only those listed may read the list. `rev` is what the client holds: an unchanged list is not sent again.
  'lobby.list'(att, msg) {
    if (msg.rev !== undefined && (typeof msg.rev !== 'string' || !LOBBY_REV.test(msg.rev))) fail('bad_request', 'rev');
    if (!att.lobby) fail('not_visible');
    this.limitLobbyList(att);
    const others = this.lobbyEntries().filter((e) => e.att.account !== att.account);
    const relation = this.lobbyRelations(att.account);
    // Ranked before the cap, so a request waiting for an answer is never the row left out.
    const ranked = others.map((e) => ({ e, state: relation(e.att.account) }));
    ranked.sort((a, b) => LOBBY_RANK[a.state] - LOBBY_RANK[b.state]);
    const players = ranked.slice(0, LIMITS.lobbyPlayers).map(({ e, state }) => ({ player: e.att.lobby.player,
      name: this.displayName(e.att.account, e.att.name), ...lobbyClientOf(e.att), state }));
    const rev = sha256Hex(JSON.stringify(players)).slice(0, 16);
    return rev === msg.rev ? { rev, total: others.length, unchanged: true } : { rev, total: others.length, players };
  },

  // Anonymous party statistics (party.js): optional, sent by the room's owner on its own game connection, so a party is
  // counted once. Only class indexes are read; the sender's identity and room are used to check the request and are
  // not kept with the counts. An identical repeat in the same room is not counted again, whichever connection sends it.
  // Shared Boss Battle results (boss_telemetry.js), from a game or a statistics-only (presence false) connection: always
  // the signed-in account's own. A telemetry failure answers `unavailable` and leaves the rest of the lobby untouched.
  'device.report'(att, msg) {
    if (!Array.isArray(msg.reports) || msg.reports.length < 1 || msg.reports.length > DEVICE_REPORT_MAX) fail('bad_request', 'reports');
    this.limitDeviceReport(att);
    try {
      return { results: this.deviceDiagnostics.report(msg.reports) };
    } catch (error) {
      this.trackFailures += 1;
      this.host.log(`lobby: device diagnostics error: ${error?.stack ?? error}`);
      return fail('unavailable');
    }
  },

  'boss.report'(att, msg) {
    if (!Array.isArray(msg.events) || msg.events.length < 1 || msg.events.length > BOSS_REPORT_MAX) fail('bad_request', 'events');
    this.limitBossReport(att);
    try {
      return { results: this.bossTelemetry.report(att.account, msg.events) };
    } catch (error) {
      this.trackFailures += 1;
      this.host.log(`lobby: Boss Battle telemetry error: ${error?.stack ?? error}`);
      return fail('unavailable');
    }
  },

  // Public Boss Battle leaderboards (leaderboards.js), read by a signed-in player. Rows carry ranks, display names and
  // results: no account, address or friend code.
  'leaderboards.summary'(att) {
    return this.leaderboardRead(att, 'leaderboards.summary', () => {
      const live = this.bossLive();
      const totals = this.leaderboardPart('leaderboards.summary.totals', () => this.leaderboards.totals());
      return { online_players: this.liveMetrics().online, boss_battle_parties: live.parties, ...totals,
        since: Number(this.meta('leaderboards_since')), updated: this.host.now() };
    });
  },

  'leaderboards.rankings'(att, msg) {
    return this.leaderboardRead(att, 'leaderboards.rankings', () => {
      this.requireParticipation(att);
      return this.leaderboards.rankings(att.account, msg);
    });
  },

  // Leaderboard Participation of the signed-in account; the hello may carry it too.
  'leaderboards.participation'(att, msg) {
    if (typeof msg.visible !== 'boolean') fail('bad_request', 'visible');
    this.limitLeaderboard(att);
    this.leaderboards.setParticipation(att.account, msg.visible, this.host.now());
    return { visible: this.leaderboards.participating(att.account) };
  },

  // The player's whole trophy collection (trophy_collection.js), merged into what the account already shared.
  'leaderboards.collection'(att, msg) {
    return this.leaderboardRead(att, 'leaderboards.collection', () => {
      this.requireParticipation(att);
      if (typeof msg.np !== 'string' || !TROPHY_SET.test(msg.np)) this.refuseCollection('np');
      try {
        return this.host.sql.transaction(() => this.leaderboards.syncCollection(att.account, msg.np, msg, this.host.now()));
      } catch (error) {
        if (error?.code === 'bad_request') this.refuseCollection(error.message);
        throw error;
      }
    });
  },

  // The player's characters and Gold Held (character_snapshot.js), replacing the account's previous snapshot.
  'leaderboards.characters'(att, msg) {
    return this.leaderboardRead(att, 'leaderboards.characters', () => {
      this.requireParticipation(att);
      try {
        return this.host.sql.transaction(() => this.leaderboards.syncCharacters(att.account, msg, this.host.now()));
      } catch (error) {
        if (error?.code === 'bad_request') {
          this.track(() => this.bossTelemetry.noteRefused(`character_sync_${error.message}`));
          fail('bad_request', error.message);
        }
        throw error;
      }
    });
  },

  // The integrity of the characters the player now plays (character chosen or changed, a local player joined or left).
  // CLEAN_ONLINE_REQUIRED judges it as it judges the hello's.
  'session.integrity'(att, msg) {
    const integrity = integrityFlags(msg);
    att.integrity_flags = integrity;
    if (att.presence && this.cleanOnlineRequired) this.requireCleanCharacters(att.account, integrity);
    return { integrity_flags: integrity };
  },

  'leaderboards.combat'(att, msg) {
    return this.leaderboardRead(att, 'leaderboards.combat', () => {
      if (!this.leaderboards.participating(att.account)) this.track(() => this.bossTelemetry.noteHealth('combat:not_participating'));
      this.requireParticipation(att);
      const answer = this.leaderboards.reportCombat(att.account, msg.events, this.host.now(),
        (write) => this.host.sql.transaction(write));
      for (const r of answer.results) {
        this.track(() => this.bossTelemetry.noteHealth(`combat:${r.status}${r.reason ? `:${r.reason}` : ''}`));
      }
      return answer;
    });
  },

  'leaderboards.community'(att) {
    return this.leaderboardRead(att, 'leaderboards.community', () => ({ ...this.community(), updated: this.host.now() }));
  },

  'leaderboards.trophies'(att, msg) {
    return this.leaderboardRead(att, 'leaderboards.trophies', () => ({ ...(this.requireParticipation(att), this.leaderboards.trophies(msg.np)),
      since: Number(this.meta('leaderboards_since')), updated: this.host.now() }));
  },

  'leaderboards.me'(att, msg) {
    return this.leaderboardRead(att, 'leaderboards.me', () => ({ ...this.leaderboards.mine(att.account, msg.np ?? null),
      since: Number(this.meta('leaderboards_since')), updated: this.host.now() }));
  },

  'party.report'(att, msg, conn, text) {
    const party = parsePartyReport(msg, text);
    if (!party) fail('bad_request', 'party');
    if (att.presence === false || !att.room) fail('not_found', 'not in a room');
    const room = this.roomRow(att.room);
    if (!room) fail('not_found');
    this.requireOwner(att, room);
    const members = this.memberRows(room.id);
    if (party.classes.length > Math.min(room.slots, members.length)) fail('bad_request', 'party');
    // A digest held by the room, so a reconnect or a new owner does not count the same party again; gone with the room.
    const signature = sha256Hex(`${this.salt}\n${room.id}\n${party.classes.join(',')}:${party.host ?? '-'}`).slice(0, 32);
    if (room.party_report === signature) return { counted: false };
    this.limitPartyReport(att);
    const attribution = { project: projectOf(att.client), room: roomClass(members.map((m) => projectOf(m.client))) };
    this.track(() => this.metrics.partyReport(party, attribution));
    this.host.sql.run('UPDATE rooms SET party_report = ? WHERE id = ?', signature, room.id);
    return { counted: true };
  },

  // Comms Wheel statistics (comms_usage.js): how many times each fixed message was sent since the client's last report.
  // Aggregate counts by message id only; the sender is used to check the request and is not kept.
  'comms.report'(att, msg, conn, text) {
    const counts = parseCommsReport(msg, text);
    if (!counts) fail('bad_request', 'counts');
    this.limitCommsReport(att);
    this.track(() => this.host.sql.transaction(() => this.comms.add(counts)));
    return {};
  },

  // A report from the launcher's Bug Report page; only the /admin dashboard reads it back (incidents.js).
  'incident.file'(att, msg) {
    this.limitIncidentAttempt(att);
    const { incident, dump, code, detail } = readIncident(msg);
    if (!incident) fail(code, detail);
    const now = this.host.now();
    const address = ipGroup(att.ip);
    const { refusal, ticket, receipt } = this.host.sql.transaction(() => {
      const limited = this.incidents.refusal(att.account, address, now);
      if (limited) return { refusal: limited };
      const filed = { ticket: this.newTicket(), receipt: this.randomHex(32) };
      this.incidents.file(incident, filed.ticket, att.account, address, now, dump);
      this.incidents.track(filed.ticket, filed.receipt, now);
      return filed;
    });
    if (refusal) {
      this.diagnose(INCIDENT_LIMITED[refusal]);
      fail(refusal, 'report limit');
    }
    this.diagnose('incident_filed');
    return { ticket, receipt, submitted_at: now, ...(dump && { dump: 'expected', dump_chunk_bytes: INCIDENT.dumpChunkBytes }) };
  },

  // Starts or resumes the upload of the dump a report announced. The receipt proves the report is the caller's; the
  // bytes follow as binary messages on this socket, from the first byte not yet stored.
  'incident.dump'(att, msg) {
    this.limitIncidentDump(att);
    const claim = readClaim(msg);
    if (!claim || this.incidents.claimed(claim) === null) fail('not_found');
    const dump = this.incidents.dump(claim.ticket);
    if (!dump) fail('bad_request', 'no crash dump was announced for this report');
    if (dump.complete) {
      att.up = null;
      return { stored: dump.bytes, bytes: dump.bytes, complete: true };
    }
    const stored = this.incidents.dumpStored(claim.ticket);
    att.up = { ticket: claim.ticket, at: stored, total: dump.bytes };
    return { stored, bytes: dump.bytes, complete: false };
  },

  'incident.dump_end'(att, msg) {
    const claim = readClaim(msg);
    if (!claim || this.incidents.claimed(claim) === null) fail('not_found');
    const dump = this.incidents.dump(claim.ticket);
    if (!dump) fail('bad_request', 'no crash dump was announced for this report');
    const up = att.up?.ticket === claim.ticket ? att.up : null;
    att.up = null;
    if (up?.refused) fail('bad_request', 'not a minidump');
    if (!this.incidents.completeDump(claim.ticket)) fail('dump_incomplete', 'the dump is not complete', { stored: this.incidents.dumpStored(claim.ticket) });
    this.diagnose('incident_dump_stored');
    return { stored: dump.bytes, bytes: dump.bytes, complete: true };
  },

  // The launcher's My reports: what became of the reports it holds receipts for.
  'incident.status'(att, msg) {
    this.limitIncidentLookup(att, 'incidentStatusAddress');
    const claims = readClaims(msg);
    if (!claims) fail('bad_request', 'reports');
    return { reports: this.incidents.statuses(claims) };
  },

  'incident.read'(att, msg) {
    this.limitIncidentLookup(att, 'incidentReadAddress');
    const claim = readClaim(msg);
    if (!claim) fail('bad_request', 'receipt');
    const report = this.incidents.report(claim);
    if (!report) fail('not_found');
    return { report };
  },

  // The receipt proves the report is the player's; the revision proves the answer is for the request still open.
  'incident.feedback'(att, msg) {
    this.limitIncidentLookup(att, 'incidentFeedbackAddress');
    const { feedback, detail } = readFeedback(msg);
    if (!feedback) fail('bad_request', detail, { detail });
    const { state, code } = this.host.sql.transaction(() => this.incidents.answer(feedback, this.host.now()));
    if (!state) fail(code);
    return state;
  },
};
