// Boss Battle results that players chose to share (Share Boss Battle Statistics) or publish (Leaderboards), solo or
// multiplayer: shared ones feed the private dashboard and community statistics, published ones the leaderboards. An event belongs to the account that signed in on its socket; nothing in the
// payload names a player. Events are kept EVENT_RETENTION_MS for period figures and deduplication; all-time figures are
// incremental totals that outlive them.
import { BOSS_NAMES } from './boss_usage.js';
import { DIFFICULTIES } from './difficulty.js';
import { PARTY_CLASSES } from './party.js';

export const BOSS_IDS = ['harpy', 'wyvern', 'doom_beetle', 'golem', 'gazer', 'pirates', 'minotaur', 'vampire', 'warlock',
  'medusa', 'wraith', 'killer_rabbit', 'kraken', 'cyclops', 'chimera', 'gargoyle_gate', 'red_dragon', 'arch_demon',
  'ancient_dragon', 'demon_king'];
export const CLASS_IDS = PARTY_CLASSES.map((name) => name.toLowerCase());
export const MODES = ['unknown', 'solo', 'solo_npc', 'local_coop', 'online_coop'];
export const ROLES = ['none', 'host', 'guest'];
export const ATTEMPT_OUTCOMES = ['win', 'death', 'quit', 'interrupted', 'unknown'];
export const RUN_OUTCOMES = ['clear', 'death', 'quit', 'interrupted', 'unknown'];
// Leaderboards-only events on the same report (leaderboards.js): a campaign stage's end, a trophy the game just earned,
// and the trophy set a player takes part with. They need `publish` and never enter the statistics.
export const GAME_KINDS = { stage: 2, trophy: 3, trophy_set: 4 };
export const STAGE_OUTCOMES = ['clear', 'fail', 'left'];
export const TROPHY_GRADES = ['unknown', 'platinum', 'gold', 'silver', 'bronze'];
const TROPHY_SET_ID = /^NPWR\d{5}_\d{2}$/;
const MAX_TROPHIES = 128;
export const INTEGRITY_UNKNOWN = 4;
export const INTEGRITY_NAMES = ['clean', 'cheat', 'editor', 'both', 'unknown'];
// Why a result can never rank. Bits, stored with the event; a reason a newer client sends that this lobby does not know
// becomes `other`, which is ineligible too.
export const REASONS = ['save_cheats', 'save_editor', 'integrity_unknown', 'cheat_active', 'cheat_used', 'timing_unknown',
  'timing_implausible', 'other'];
const REASON_BIT = Object.fromEntries(REASONS.map((name, i) => [name, 1 << i]));

export const TELEMETRY_FORMAT = 1;
// Simulation ticks of the engine's fixed step (60 per second as counted), from Playable to the outcome: the same for every
// frame rate. A result of another timing version is never compared with this one.
export const TIMING_VERSION = 1;
export const BATCH_MAX = 20;
export const EVENT_RETENTION_MS = 90 * 24 * 3600 * 1000;
// Clients keep an undelivered result at most this long; an older one is refused, so retention always covers its id.
export const EVENT_MAX_AGE_MS = 14 * 24 * 3600 * 1000;
export const LATE_MS = 15 * 60 * 1000;
// Hardest Bosses lists a boss only with at least this many concluded results (wins + deaths).
export const HARDEST_MIN_SAMPLE = 20;
export const PERIODS = { day: 24 * 3600 * 1000, week: 7 * 24 * 3600 * 1000, month: 30 * 24 * 3600 * 1000, all: null };
const FIGHT_MS_MAX = 6 * 3600 * 1000;
const CLOCK_SLACK_MS = 2000;
const HEALTH_DAYS = 30;
const PRUNE_ROWS = 500;

export const BOSS_TELEMETRY_SCHEMA = [
  `CREATE TABLE IF NOT EXISTS boss_events (id TEXT PRIMARY KEY, account TEXT NOT NULL, received INTEGER NOT NULL,
     kind INTEGER NOT NULL, boss INTEGER NOT NULL, class INTEGER NOT NULL, difficulty INTEGER NOT NULL, mode INTEGER NOT NULL,
     humans INTEGER NOT NULL, role INTEGER NOT NULL, outcome INTEGER NOT NULL, fight_ms INTEGER NOT NULL,
     timing INTEGER NOT NULL, integrity INTEGER NOT NULL, eligible INTEGER NOT NULL, reasons INTEGER NOT NULL,
     run TEXT NOT NULL, run_position INTEGER NOT NULL, cleared INTEGER NOT NULL, encounter TEXT NOT NULL,
     late INTEGER NOT NULL, version TEXT NOT NULL)`,
  `CREATE INDEX IF NOT EXISTS boss_events_received ON boss_events (received)`,
  `CREATE INDEX IF NOT EXISTS boss_events_account ON boss_events (account, received)`,
  `CREATE INDEX IF NOT EXISTS boss_events_rank ON boss_events (kind, boss, eligible, outcome, timing, fight_ms)`,
  `CREATE TABLE IF NOT EXISTS boss_totals (kind INTEGER NOT NULL, boss INTEGER NOT NULL, class INTEGER NOT NULL,
     difficulty INTEGER NOT NULL, mode INTEGER NOT NULL, integrity INTEGER NOT NULL, eligible INTEGER NOT NULL,
     outcome INTEGER NOT NULL, n INTEGER NOT NULL, progress INTEGER NOT NULL DEFAULT 0, best_progress INTEGER NOT NULL DEFAULT 0,
     PRIMARY KEY (kind, boss, class, difficulty, mode, integrity, eligible, outcome))`,
  `CREATE TABLE IF NOT EXISTS boss_players (account TEXT PRIMARY KEY, first INTEGER NOT NULL, last INTEGER NOT NULL,
     solo INTEGER NOT NULL DEFAULT 0, multi INTEGER NOT NULL DEFAULT 0)`,
  `CREATE TABLE IF NOT EXISTS boss_player_bosses (account TEXT NOT NULL, boss INTEGER NOT NULL, PRIMARY KEY (account, boss))`,
  `CREATE TABLE IF NOT EXISTS boss_encounters (key TEXT PRIMARY KEY, boss INTEGER NOT NULL, received INTEGER NOT NULL,
     humans INTEGER NOT NULL, won INTEGER NOT NULL DEFAULT 0, reporters INTEGER NOT NULL DEFAULT 0)`,
  `CREATE INDEX IF NOT EXISTS boss_encounters_received ON boss_encounters (received)`,
  `CREATE TABLE IF NOT EXISTS boss_encounter_members (key TEXT NOT NULL, account TEXT NOT NULL, eligible INTEGER NOT NULL,
     PRIMARY KEY (key, account))`,
  `CREATE TABLE IF NOT EXISTS boss_encounter_totals (boss INTEGER PRIMARY KEY, started INTEGER NOT NULL DEFAULT 0,
     won INTEGER NOT NULL DEFAULT 0)`,
  `CREATE TABLE IF NOT EXISTS boss_records (account TEXT NOT NULL, boss INTEGER NOT NULL, scope INTEGER NOT NULL,
     class INTEGER NOT NULL, difficulty INTEGER NOT NULL, timing INTEGER NOT NULL, best_ms INTEGER NOT NULL,
     best_at INTEGER NOT NULL, wins INTEGER NOT NULL, PRIMARY KEY (account, boss, scope, class, difficulty, timing))`,
  `CREATE INDEX IF NOT EXISTS boss_records_rank ON boss_records (boss, scope, timing, best_ms)`,
  `CREATE TABLE IF NOT EXISTS boss_run_records (account TEXT NOT NULL, scope INTEGER NOT NULL, class INTEGER NOT NULL,
     difficulty INTEGER NOT NULL, timing INTEGER NOT NULL, best_cleared INTEGER NOT NULL, best_clear_ms INTEGER NOT NULL,
     clears INTEGER NOT NULL, PRIMARY KEY (account, scope, class, difficulty, timing))`,
  `CREATE INDEX IF NOT EXISTS boss_run_records_rank ON boss_run_records (timing, best_clear_ms)`,
  `CREATE TABLE IF NOT EXISTS boss_reason_totals (reason INTEGER PRIMARY KEY, n INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS boss_telemetry_health (day TEXT NOT NULL, key TEXT NOT NULL, n INTEGER NOT NULL,
     PRIMARY KEY (day, key))`,
];

// Tables that hold shared results per account (the dashboard and community statistics); no name, address or save.
export const BOSS_TELEMETRY_TABLES = ['boss_encounter_members', 'boss_encounter_totals', 'boss_encounters', 'boss_events',
  'boss_player_bosses', 'boss_players', 'boss_reason_totals', 'boss_records', 'boss_run_records', 'boss_telemetry_health',
  'boss_totals'];

const HEX32 = /^[0-9a-f]{32}$/;
const ENCOUNTER = /^[0-9a-f]{24}$/;
const VERSION = /^[0-9A-Za-z][0-9A-Za-z.+-]{0,15}$/;
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const isInt = (v, lo, hi) => Number.isInteger(v) && v >= lo && v <= hi;
const optional = (v, check) => v === null || v === undefined || check(v);
const indexOf = (list, v) => (v === null || v === undefined ? -1 : list.indexOf(v));

class Refused extends Error {}
const refuse = (reason) => {
  throw new Refused(reason);
};

const multiplayer = (mode) => mode === MODES.indexOf('local_coop') || mode === MODES.indexOf('online_coop');

// One event of a `boss.report`, checked field by field: a row to store, or the reason it is refused. `now` is the lobby's
// clock; the client's own time never decides anything but `age_ms`, which only marks a delivery late or too old.
export function readBossEvent(raw) {
  if (!isObject(raw)) refuse('malformed');
  if (typeof raw.id !== 'string' || !HEX32.test(raw.id)) refuse('bad_id');
  if (raw.format !== TELEMETRY_FORMAT) refuse('format');
  const kind = ['attempt', 'run'].indexOf(raw.kind);
  if (kind < 0) refuse('malformed');
  if (!isInt(raw.age_ms, 0, Number.MAX_SAFE_INTEGER)) refuse('malformed');
  if (raw.age_ms > EVENT_MAX_AGE_MS) refuse('expired');
  const boss = kind === 0 ? BOSS_IDS.indexOf(raw.boss) : -1;
  if (kind === 0 && boss < 0) refuse('unknown_boss');
  const outcome = (kind === 0 ? ATTEMPT_OUTCOMES : RUN_OUTCOMES).indexOf(raw.outcome);
  const mode = MODES.indexOf(raw.mode ?? 'unknown');
  const role = ROLES.indexOf(raw.role ?? 'none');
  const classIndex = indexOf(CLASS_IDS, raw.class);
  const difficulty = indexOf(DIFFICULTIES, raw.difficulty);
  if (outcome < 0 || mode < 0 || role < 0) refuse('malformed');
  if (!optional(raw.class, (v) => classIndex >= 0 && typeof v === 'string')) refuse('malformed');
  if (!optional(raw.difficulty, () => difficulty >= 0)) refuse('malformed');
  if (!optional(raw.level, (v) => isInt(v, 1, 99))) refuse('malformed');
  if (!optional(raw.humans, (v) => isInt(v, 1, 4)) || !optional(raw.npcs, (v) => isInt(v, 0, 3))) refuse('malformed');
  if (!optional(raw.integrity, (v) => isInt(v, 0, 3))) refuse('malformed');
  if (!isInt(raw.attempt_flags ?? 0, 0, 0xff)) refuse('malformed');
  if (typeof raw.eligible !== 'boolean' || !Array.isArray(raw.ineligible) || raw.ineligible.length > REASONS.length * 2
    || !raw.ineligible.every((r) => typeof r === 'string' && r.length <= 32)) refuse('malformed');
  if (!optional(raw.run, (v) => typeof v === 'string' && HEX32.test(v))) refuse('malformed');
  if (!optional(raw.run_position, (v) => isInt(v, 0, BOSS_IDS.length - 1))) refuse('malformed');
  if (!optional(raw.cleared, (v) => isInt(v, 0, BOSS_IDS.length))) refuse('malformed');
  if (!optional(raw.encounter, (v) => typeof v === 'string' && ENCOUNTER.test(v))) refuse('malformed');
  if (raw.timing !== undefined && raw.timing !== null && !isInt(raw.timing, 1, 0xffff)) refuse('malformed');
  for (const field of ['fight_ms', 'fight_ticks', 'wall_ms', 'combat_ms']) {
    if (!optional(raw[field], (v) => isInt(v, 0, FIGHT_MS_MAX * (field === 'combat_ms' ? BOSS_IDS.length : 1)))) refuse('malformed');
  }
  if (kind === 1 && (raw.run === null || raw.run === undefined)) refuse('malformed');
  if (!optional(raw.share, (v) => typeof v === 'boolean') || !optional(raw.publish, (v) => typeof v === 'boolean')) refuse('malformed');
  if (!optional(raw.frames_per_tick, (v) => isInt(v, 1, 8))) refuse('malformed');
  const share = raw.share ?? true;
  const publish = raw.publish ?? false;
  if (!share && !publish) refuse('no_consent');
  if (typeof raw.version !== 'string' || !VERSION.test(raw.version)) refuse('malformed');

  let reasons = 0;
  for (const name of raw.ineligible) reasons |= REASON_BIT[name] ?? REASON_BIT.other;
  const integrity = raw.integrity ?? INTEGRITY_UNKNOWN;
  if (integrity === INTEGRITY_UNKNOWN) reasons |= REASON_BIT.integrity_unknown;
  if (integrity & 1) reasons |= REASON_BIT.save_cheats;
  if (integrity & 2) reasons |= REASON_BIT.save_editor;
  if ((raw.attempt_flags ?? 0) !== 0 && !(reasons & (REASON_BIT.cheat_active | REASON_BIT.cheat_used))) reasons |= REASON_BIT.other;
  const won = outcome === 0;
  const fightMs = kind === 0 ? raw.fight_ms ?? -1 : raw.combat_ms ?? -1;
  const timing = raw.timing ?? 0;
  if (won && (fightMs < 0 || timing !== TIMING_VERSION)) reasons |= REASON_BIT.timing_unknown;
  if (kind === 0 && won && fightMs >= 0 && raw.wall_ms !== null && raw.wall_ms !== undefined
    && fightMs > raw.wall_ms * 1.05 + CLOCK_SLACK_MS) reasons |= REASON_BIT.timing_implausible;
  if (!raw.eligible && reasons === 0) reasons |= REASON_BIT.other;
  return {
    id: raw.id, age: raw.age_ms,
    row: {
      kind, boss, class: classIndex, difficulty, mode, humans: raw.humans ?? 0, role, outcome, fight_ms: fightMs,
      timing, integrity, eligible: reasons === 0 ? 1 : 0, reasons, run: raw.run ?? '', run_position: raw.run_position ?? -1,
      cleared: raw.cleared ?? -1, encounter: mode === MODES.indexOf('online_coop') ? raw.encounter ?? '' : '',
      late: raw.age_ms > LATE_MS ? 1 : 0, version: raw.version, level: raw.level ?? 0, share: share ? 1 : 0,
      publish: publish ? 1 : 0, frames: raw.frames_per_tick ?? 0,
    },
  };
}

// The fields every event shares, then its integrity reasons.
function readCommon(raw) {
  if (!isObject(raw)) refuse('malformed');
  if (typeof raw.id !== 'string' || !HEX32.test(raw.id)) refuse('bad_id');
  if (raw.format !== TELEMETRY_FORMAT) refuse('format');
  if (!isInt(raw.age_ms, 0, Number.MAX_SAFE_INTEGER)) refuse('malformed');
  if (raw.age_ms > EVENT_MAX_AGE_MS) refuse('expired');
  if (typeof raw.version !== 'string' || !VERSION.test(raw.version)) refuse('malformed');
  if (!optional(raw.share, (v) => typeof v === 'boolean') || !optional(raw.publish, (v) => typeof v === 'boolean')) refuse('malformed');
  if (raw.publish !== true) refuse('no_consent');
  if (!optional(raw.integrity, (v) => isInt(v, 0, 3))) refuse('malformed');
  if (!isInt(raw.attempt_flags ?? 0, 0, 0xff)) refuse('malformed');
  if (typeof raw.eligible !== 'boolean' || !Array.isArray(raw.ineligible) || raw.ineligible.length > REASONS.length * 2
    || !raw.ineligible.every((r) => typeof r === 'string' && r.length <= 32)) refuse('malformed');
  let reasons = 0;
  for (const name of raw.ineligible) reasons |= REASON_BIT[name] ?? REASON_BIT.other;
  const integrity = raw.integrity ?? INTEGRITY_UNKNOWN;
  if (integrity === INTEGRITY_UNKNOWN) reasons |= REASON_BIT.integrity_unknown;
  if (integrity & 1) reasons |= REASON_BIT.save_cheats;
  if (integrity & 2) reasons |= REASON_BIT.save_editor;
  if ((raw.attempt_flags ?? 0) !== 0 && !(reasons & (REASON_BIT.cheat_active | REASON_BIT.cheat_used))) reasons |= REASON_BIT.other;
  if (!raw.eligible && reasons === 0) reasons |= REASON_BIT.other;
  return { id: raw.id, age: raw.age_ms, reasons };
}

export function readGameEvent(raw) {
  const kind = GAME_KINDS[raw?.kind];
  if (kind === undefined) refuse('malformed');
  const { id, age, reasons } = readCommon(raw);
  const row = { kind, reasons, late: age > LATE_MS ? 1 : 0, version: raw.version };
  if (kind === GAME_KINDS.stage) {
    const outcome = STAGE_OUTCOMES.indexOf(raw.outcome);
    const classIndex = indexOf(CLASS_IDS, raw.class);
    if (outcome < 0 || !isInt(raw.round, 0, 255) || MODES.indexOf(raw.mode ?? 'unknown') < 0) refuse('malformed');
    if (!optional(raw.class, () => classIndex >= 0) || !optional(raw.level, (v) => isInt(v, 1, 99))) refuse('malformed');
    return { id, age, row: { ...row, outcome, round: raw.round, class: classIndex, level: raw.level ?? 0,
      mode: MODES.indexOf(raw.mode ?? 'unknown') } };
  }
  if (typeof raw.np !== 'string' || !TROPHY_SET_ID.test(raw.np)) refuse('malformed');
  if (kind === GAME_KINDS.trophy_set) {
    if (!isInt(raw.trophies, 1, MAX_TROPHIES)) refuse('malformed');
    return { id, age, row: { ...row, np: raw.np } };
  }
  const grade = TROPHY_GRADES.indexOf(raw.grade ?? 'unknown');
  if (grade < 0 || !isInt(raw.trophy, 0, MAX_TROPHIES - 1)) refuse('malformed');
  return { id, age, row: { ...row, np: raw.np, trophy: raw.trophy, grade } };
}

export function reasonNames(bits) {
  return REASONS.filter((_, i) => bits & (1 << i));
}

const day = (ms) => new Date(ms).toISOString().slice(0, 10);

export class BossTelemetry {
  // `leaderboards` (leaderboards.js) sees every stored event; null keeps results out of any ranking.
  constructor(sql, now, leaderboards = null) {
    this.sql = sql;
    this.now = now;
    this.leaderboards = leaderboards;
    for (const statement of BOSS_TELEMETRY_SCHEMA) sql.run(statement);
    // Events stored before Leaderboards were shared statistics and never published.
    const columns = sql.all('PRAGMA table_info(boss_events)').map((c) => c.name);
    if (!columns.includes('stats')) sql.run('ALTER TABLE boss_events ADD COLUMN stats INTEGER NOT NULL DEFAULT 1');
    if (!columns.includes('publish')) sql.run('ALTER TABLE boss_events ADD COLUMN publish INTEGER NOT NULL DEFAULT 0');
  }

  // Each event on its own: accepted, a duplicate of one already stored (acknowledged, so the client forgets it), or
  // refused with a reason (the client drops it: it would be refused again).
  report(account, events) {
    const results = [];
    const health = new Map([['received', events.length]]);
    const count = (key) => health.set(key, (health.get(key) ?? 0) + 1);
    for (const raw of events) {
      let event;
      const game = isObject(raw) && Object.hasOwn(GAME_KINDS, raw.kind);
      try {
        if (game && !this.leaderboards) refuse('malformed');
        event = game ? readGameEvent(raw) : readBossEvent(raw);
      } catch (error) {
        if (!(error instanceof Refused)) throw error;
        const id = isObject(raw) && typeof raw.id === 'string' && HEX32.test(raw.id) ? raw.id : null;
        results.push({ id, status: 'rejected', reason: error.message });
        count('rejected');
        count(`reject:${error.message}`);
        continue;
      }
      const stored = this.sql.transaction(() => (game ? this.leaderboards.storeGame(account, event, this.now())
        : this.store(account, event)));
      results.push({ id: event.id, status: stored ? 'accepted' : 'duplicate' });
      count(stored ? 'accepted' : 'duplicate');
      if (stored) {
        count(`version:${event.row.version}`);
        if (event.row.late) count('late');
      }
    }
    const today = day(this.now());
    for (const [key, n] of health) {
      this.sql.run(`INSERT INTO boss_telemetry_health (day, key, n) VALUES (?, ?, ?)
        ON CONFLICT(day, key) DO UPDATE SET n = n + excluded.n`, today, key, n);
    }
    return results;
  }

  // Refusals of a whole request (rate limits), counted without a row per refused request beyond this one.
  noteRefused(reason) {
    this.noteHealth(`reject:${reason}`);
  }

  noteHealth(key) {
    this.sql.run(`INSERT INTO boss_telemetry_health (day, key, n) VALUES (?, ?, 1)
      ON CONFLICT(day, key) DO UPDATE SET n = n + 1`, day(this.now()), key);
  }

  // A result shared only for the leaderboards (Share Boss Battle Statistics off) is kept for deduplication and its fight's
  // verdict, and enters none of the statistics.
  store(account, { id, row }) {
    const now = this.now();
    if (this.sql.get('SELECT 1 AS x FROM boss_events WHERE id = ?', id)) return false;
    this.sql.run(`INSERT INTO boss_events (id, account, received, kind, boss, class, difficulty, mode, humans, role, outcome,
      fight_ms, timing, integrity, eligible, reasons, run, run_position, cleared, encounter, late, version, stats, publish)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, id, account, now, row.kind, row.boss, row.class,
    row.difficulty, row.mode, row.humans, row.role, row.outcome, row.fight_ms, row.timing, row.integrity, row.eligible,
    row.reasons, row.run, row.run_position, row.cleared, row.encounter, row.late, row.version, row.share, row.publish);
    if (row.share) this.storeStatistics(account, row, now);
    this.leaderboards?.note(account, { ...row, id }, now);
    return true;
  }

  storeStatistics(account, row, now) {
    const progress = row.kind === 1 ? Math.max(row.cleared, 0) : 0;
    this.sql.run(`INSERT INTO boss_totals (kind, boss, class, difficulty, mode, integrity, eligible, outcome, n, progress,
      best_progress) VALUES (?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?) ON CONFLICT(kind, boss, class, difficulty, mode, integrity,
      eligible, outcome) DO UPDATE SET n = n + 1, progress = progress + excluded.progress,
      best_progress = MAX(best_progress, excluded.best_progress)`, row.kind, row.boss, row.class, row.difficulty, row.mode,
    row.integrity, row.eligible, row.outcome, progress, progress);
    for (let bit = 0; bit < REASONS.length; bit++) {
      if (row.kind === 0 && row.reasons & (1 << bit)) {
        this.sql.run(`INSERT INTO boss_reason_totals (reason, n) VALUES (?, 1)
          ON CONFLICT(reason) DO UPDATE SET n = n + 1`, bit);
      }
    }
    const multi = multiplayer(row.mode) ? 1 : 0;
    const solo = row.mode === MODES.indexOf('solo') || row.mode === MODES.indexOf('solo_npc') ? 1 : 0;
    this.sql.run(`INSERT INTO boss_players (account, first, last, solo, multi) VALUES (?, ?, ?, ?, ?)
      ON CONFLICT(account) DO UPDATE SET last = excluded.last, solo = MAX(solo, excluded.solo),
      multi = MAX(multi, excluded.multi)`, account, now, now, solo, multi);
    if (row.kind === 0) {
      this.sql.run('INSERT OR IGNORE INTO boss_player_bosses (account, boss) VALUES (?, ?)', account, row.boss);
      if (row.encounter) this.noteEncounter(account, row, now);
      if (row.eligible && row.outcome === 0) this.noteRecord(account, row, now, multi);
    } else if (row.eligible && row.outcome === 0) {
      this.sql.run(`INSERT INTO boss_run_records (account, scope, class, difficulty, timing, best_cleared, best_clear_ms, clears)
        VALUES (?, ?, ?, ?, ?, ?, ?, 1) ON CONFLICT(account, scope, class, difficulty, timing) DO UPDATE SET
        best_cleared = MAX(best_cleared, excluded.best_cleared), best_clear_ms = MIN(best_clear_ms, excluded.best_clear_ms),
        clears = clears + 1`, account, multi, row.class, row.difficulty, row.timing, Math.max(row.cleared, 0), row.fight_ms);
    }
  }

  // Every player of an online fight reports it under the same key: the fight counts once, won once, whoever reports.
  noteEncounter(account, row, now) {
    const fresh = !this.sql.get('SELECT 1 AS x FROM boss_encounters WHERE key = ?', row.encounter);
    if (fresh) {
      this.sql.run('INSERT INTO boss_encounters (key, boss, received, humans) VALUES (?, ?, ?, ?)', row.encounter, row.boss, now,
        row.humans);
      this.sql.run(`INSERT INTO boss_encounter_totals (boss, started) VALUES (?, 1)
        ON CONFLICT(boss) DO UPDATE SET started = started + 1`, row.boss);
    }
    const member = this.sql.get('SELECT 1 AS x FROM boss_encounter_members WHERE key = ? AND account = ?', row.encounter, account);
    if (!member) {
      this.sql.run('INSERT INTO boss_encounter_members (key, account, eligible) VALUES (?, ?, ?)', row.encounter, account, row.eligible);
      this.sql.run('UPDATE boss_encounters SET reporters = reporters + 1 WHERE key = ?', row.encounter);
    }
    if (row.outcome === 0 && !this.sql.get('SELECT won FROM boss_encounters WHERE key = ?', row.encounter).won) {
      this.sql.run('UPDATE boss_encounters SET won = 1 WHERE key = ?', row.encounter);
      this.sql.run('UPDATE boss_encounter_totals SET won = won + 1 WHERE boss = ?', row.boss);
    }
  }

  noteRecord(account, row, now, scope) {
    this.sql.run(`INSERT INTO boss_records (account, boss, scope, class, difficulty, timing, best_ms, best_at, wins)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, 1) ON CONFLICT(account, boss, scope, class, difficulty, timing) DO UPDATE SET
      best_at = CASE WHEN excluded.best_ms < best_ms THEN excluded.best_at ELSE best_at END,
      best_ms = MIN(best_ms, excluded.best_ms), wins = wins + 1`, account, row.boss, scope, row.class, row.difficulty, row.timing,
    row.fight_ms, now);
  }

  // A cooperative result can rank only when every player of the fight reported it and every report was eligible: one
  // missing or unknown participant keeps the whole fight out.
  encounterEligible(key) {
    const fight = this.sql.get('SELECT humans, reporters FROM boss_encounters WHERE key = ?', key);
    if (!fight || !fight.humans || fight.reporters < fight.humans) return false;
    return !this.sql.get('SELECT 1 AS x FROM boss_encounter_members WHERE key = ? AND eligible = 0', key);
  }

  // Old events and health rows go a few hundred at a time, so one call never costs much.
  prune() {
    const before = this.now() - EVENT_RETENTION_MS;
    const old = (table, column) => this.sql.run(`DELETE FROM ${table} WHERE rowid IN (SELECT rowid FROM ${table} WHERE ${column} < ?
      LIMIT ${PRUNE_ROWS})`, before);
    old('boss_events', 'received');
    const keys = this.sql.all(`SELECT key FROM boss_encounters WHERE received < ? LIMIT ${PRUNE_ROWS}`, before);
    for (const { key } of keys) {
      this.sql.run('DELETE FROM boss_encounter_members WHERE key = ?', key);
      this.sql.run('DELETE FROM boss_encounters WHERE key = ?', key);
    }
    this.sql.run('DELETE FROM boss_telemetry_health WHERE day < ?', day(this.now() - HEALTH_DAYS * 24 * 3600 * 1000));
  }

  health() {
    const rows = this.sql.all('SELECT key, SUM(n) AS n FROM boss_telemetry_health GROUP BY key');
    const by = Object.fromEntries(rows.map((r) => [r.key, r.n]));
    const pick = (prefix) => Object.fromEntries(rows.filter((r) => r.key.startsWith(prefix))
      .map((r) => [r.key.slice(prefix.length), r.n]).sort((a, b) => b[1] - a[1]));
    const last = this.sql.get('SELECT MAX(received) AS t FROM boss_events').t;
    return { days: HEALTH_DAYS, received: by.received ?? 0, accepted: by.accepted ?? 0, duplicates: by.duplicate ?? 0,
      rejected: by.rejected ?? 0, late: by.late ?? 0, reasons: pick('reject:'), versions: pick('version:'), last_event: last ?? null };
  }

  // The dashboard's figures for one period (PERIODS): from the kept events, or for `all` from the totals.
  summary(period) {
    const span = PERIODS[period];
    if (span === undefined) throw new Error(`unknown period ${period}`);
    return span === null ? this.allTime() : this.recent(this.now() - span);
  }

  recent(since) {
    const attempts = this.sql.all(`SELECT boss, class, difficulty, mode, integrity, eligible, outcome, COUNT(*) AS n,
      COUNT(DISTINCT account) AS players FROM boss_events WHERE kind = 0 AND stats = 1 AND received >= ?
      GROUP BY boss, class, difficulty, mode, integrity, eligible, outcome`, since);
    const runs = this.sql.all(`SELECT outcome, COUNT(*) AS n, SUM(MAX(cleared, 0)) AS progress, MAX(cleared) AS best
      FROM boss_events WHERE kind = 1 AND stats = 1 AND received >= ? GROUP BY outcome`, since);
    const bossPlayers = this.sql.all(`SELECT boss, COUNT(DISTINCT account) AS players FROM boss_events
      WHERE kind = 0 AND stats = 1 AND received >= ? GROUP BY boss`, since);
    const players = this.sql.get(`SELECT COUNT(DISTINCT account) AS unique_players,
      COUNT(DISTINCT CASE WHEN mode IN (1, 2) THEN account END) AS solo,
      COUNT(DISTINCT CASE WHEN mode IN (3, 4) THEN account END) AS multi FROM boss_events WHERE stats = 1 AND received >= ?`, since);
    const encounters = this.sql.get(`SELECT COUNT(*) AS started, COALESCE(SUM(won), 0) AS won FROM boss_encounters
      WHERE received >= ?`, since);
    const startedRuns = this.sql.get(`SELECT COUNT(DISTINCT run) AS n FROM boss_events WHERE kind = 0 AND run != ''
      AND run_position = 0 AND stats = 1 AND received >= ?`, since).n;
    const reasons = this.sql.all(`SELECT reasons, COUNT(*) AS n FROM boss_events WHERE kind = 0 AND reasons != 0
      AND stats = 1 AND received >= ? GROUP BY reasons`, since);
    const byReason = REASONS.map((_, bit) => ({ reason: bit,
      n: reasons.reduce((total, r) => total + (r.reasons & (1 << bit) ? r.n : 0), 0) }));
    return build(attempts, runs, bossPlayers, players, encounters, startedRuns, byReason);
  }

  allTime() {
    const attempts = this.sql.all(`SELECT boss, class, difficulty, mode, integrity, eligible, outcome, SUM(n) AS n
      FROM boss_totals WHERE kind = 0 GROUP BY boss, class, difficulty, mode, integrity, eligible, outcome`);
    const runs = this.sql.all(`SELECT outcome, SUM(n) AS n, SUM(progress) AS progress, MAX(best_progress) AS best
      FROM boss_totals WHERE kind = 1 GROUP BY outcome`);
    const bossPlayers = this.sql.all('SELECT boss, COUNT(*) AS players FROM boss_player_bosses GROUP BY boss');
    const players = this.sql.get(`SELECT COUNT(*) AS unique_players, COALESCE(SUM(solo), 0) AS solo,
      COALESCE(SUM(multi), 0) AS multi FROM boss_players`);
    const encounters = this.sql.get(`SELECT COALESCE(SUM(started), 0) AS started, COALESCE(SUM(won), 0) AS won
      FROM boss_encounter_totals`);
    const reasons = this.sql.all('SELECT reason, n FROM boss_reason_totals');
    return build(attempts, runs, bossPlayers, players, encounters, null, reasons);
  }
}

const rate = (part, whole) => (whole > 0 ? part / whole : null);

// Win rate = wins / (wins + deaths): only concluded fights. Quits, interrupted and unknown results are shown apart.
function build(attempts, runs, bossPlayers, players, encounters, startedRuns, reasons) {
  const outcomes = Object.fromEntries(ATTEMPT_OUTCOMES.map((o) => [o, 0]));
  const integrity = Object.fromEntries(INTEGRITY_NAMES.map((name) => [name, 0]));
  const bosses = BOSS_IDS.map((id, boss) => ({ boss: id, name: BOSS_NAMES[boss], attempts: 0, players: 0, wins: 0, deaths: 0 }));
  const classes = CLASS_IDS.map((id, i) => ({ class: id, name: PARTY_CLASSES[i], attempts: 0 }));
  const modes = MODES.map((mode) => ({ mode, attempts: 0 }));
  let eligible = 0;
  let total = 0;
  for (const r of attempts) {
    total += r.n;
    outcomes[ATTEMPT_OUTCOMES[r.outcome]] += r.n;
    integrity[INTEGRITY_NAMES[r.integrity] ?? 'unknown'] += r.n;
    if (r.eligible) eligible += r.n;
    const b = bosses[r.boss];
    if (b) {
      b.attempts += r.n;
      if (r.outcome === 0) b.wins += r.n;
      if (r.outcome === 1) b.deaths += r.n;
    }
    if (classes[r.class]) classes[r.class].attempts += r.n;
    modes[r.mode].attempts += r.n;
  }
  for (const p of bossPlayers) if (bosses[p.boss]) bosses[p.boss].players = p.players;
  for (const b of bosses) b.win_rate = rate(b.wins, b.wins + b.deaths);
  const run = Object.fromEntries(RUN_OUTCOMES.map((o) => [o, 0]));
  let progress = 0;
  let best = null;
  for (const r of runs) {
    run[RUN_OUTCOMES[r.outcome]] += r.n;
    progress += r.progress ?? 0;
    if (r.best !== null && r.best >= 0) best = Math.max(best ?? 0, r.best);
  }
  const finished = run.clear + run.death + run.quit + run.interrupted + run.unknown;
  const played = bosses.filter((b) => b.attempts > 0);
  return {
    players: { unique: players.unique_players, solo: players.solo, multi: players.multi },
    attempts: total, wins: outcomes.win, deaths: outcomes.death, quits: outcomes.quit, interrupted: outcomes.interrupted,
    unknown: outcomes.unknown, win_rate: rate(outcomes.win, outcomes.win + outcomes.death),
    eligible, ineligible: total - eligible, integrity,
    reasons: Object.fromEntries(REASONS.map((name, bit) => [name, reasons.find((r) => r.reason === bit)?.n ?? 0])),
    encounters: { online_started: encounters.started, online_won: encounters.won },
    fight_all: { runs: Math.max(startedRuns ?? 0, finished), clears: run.clear, deaths: run.death, quits: run.quit,
      interrupted: run.interrupted, completion_rate: rate(run.clear, finished), average_progress: finished ? progress / finished : null,
      best_progress: best },
    most_played: [...played].sort((a, b) => b.attempts - a.attempts || a.name.localeCompare(b.name)).slice(0, 10),
    most_defeated: played.filter((b) => b.wins > 0).sort((a, b) => b.wins - a.wins || a.name.localeCompare(b.name)).slice(0, 10),
    hardest: played.filter((b) => b.wins + b.deaths >= HARDEST_MIN_SAMPLE)
      .sort((a, b) => a.win_rate - b.win_rate || b.deaths - a.deaths).slice(0, 10),
    classes, modes,
  };
}
