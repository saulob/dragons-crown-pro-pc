// Public Boss Battle leaderboards (docs/ONLINE.md, Leaderboards): built only from results their players published, that is
// results recorded with Online Play on after the Leaderboards notice was confirmed. Statistics shared for the community
// pages never enter these tables, so nothing collected for private statistics is ever published afterwards.
import { BOSS_IDS, CLASS_IDS, EVENT_RETENTION_MS, GAME_KINDS, MODES, REASONS, STAGE_OUTCOMES, TIMING_VERSION, TROPHY_GRADES }
  from './boss_telemetry.js';
import { DIFFICULTIES } from './difficulty.js';
import { LINEAGE_ID, readSnapshot, SNAPSHOT_FORMAT } from './character_snapshot.js';
import { idsMask, maskIds, readCollection, unionMask } from './trophy_collection.js';

// 2: Players (stages and level) and Trophies boards, trophy statistics and player search. 3: Leaderboard Participation and
// the shared trophy collection. 4: characters, Gold Held, Favorite Class and the class breakdowns of Community.
export const LEADERBOARDS_FORMAT = 6;
export const NOT_PARTICIPATING = 'not_participating';
export const SEARCH_CHARS = 16;
export const TROPHY_SET = /^NPWR\d{5}_\d{2}$/;
export const PAGE_SIZE = 20;
export const MAX_PAGES = 1000;
// An online co-op result waits this long for every member of its fight to report; unconfirmed, it never ranks.
export const PENDING_MS = 7 * 24 * 3600 * 1000;
export const RANKING_TTL_MS = 60_000;
export const RANKING_FRESH_MS = 5_000;
export const RANKING_CACHE_KEYS = 64;
export const SUMMARY_TTL_MS = 30_000;
export const COMMUNITY_TTL_MS = 60_000;
// Engine ticks drawn per displayed frame whose fight timing was measured in the game: only these rank by time. Native
// High Refresh Rate (2 or more) still counts wins until its timing is confirmed in a real fight.
export const VERIFIED_FRAMES_PER_TICK = [1];
const WEEK_RETENTION = 12;
const MONTH_RETENTION = 13;
const ENCOUNTER_RETENTION_MS = 30 * 24 * 3600 * 1000;
const PRUNE_ROWS = 500;
const DAY_MS = 24 * 3600 * 1000;

export const PERIOD_NAMES = ['week', 'month', 'all'];
export const RANKED_MODES = ['solo', 'solo_npc', 'local_coop', 'online_coop'];
export const SCOPES = ['global', 'friends'];
export const BOARDS = {
  most_wins: { table: 'lb_boss', boss: 'optional' },
  fastest: { table: 'lb_boss', boss: 'required', exact: true },
  mastery: { table: 'lb_boss', boss: 'none' },
  fa_fastest: { table: 'lb_run', boss: 'none', exact: true },
  fa_clears: { table: 'lb_run', boss: 'none' },
  fa_progress: { table: 'lb_run', boss: 'none' },
  stages_cleared: { table: 'lb_player', boss: 'none' },
  stages_played: { table: 'lb_player', boss: 'none' },
  highest_level: { table: 'lb_player', boss: 'none' },
  trophy_hunters: { table: 'lb_trophy_hunters', boss: 'none' },
  trophy_collection: { table: 'lb_trophy_sync', boss: 'none' },
  gold_held: { table: 'lb_gold', boss: 'none', snapshot: true },
  character_level: { table: 'lb_characters', boss: 'none', snapshot: true },
  total_damage: { table: 'lb_combat_stats', boss: 'none' },
  highest_hit: { table: 'lb_combat_stats', boss: 'none' },
  enemies_defeated: { table: 'lb_combat_stats', boss: 'none' },
  critical_hits: { table: 'lb_combat_stats', boss: 'none' },
  damage_taken: { table: 'lb_combat', boss: 'none' },
};
// Combat Statistics kept per character: the sums, and Highest Hit as the largest single hit.
export const COMBAT_STATS = ['total_damage', 'highest_hit', 'enemies_defeated', 'critical_hits'];
export const COMBAT_METRICS = [...COMBAT_STATS, 'damage_taken'];
const COMBAT_TABLES = new Set(['lb_combat', 'lb_combat_stats']);
// Boards whose rows also name each player's Favorite Class.
const PLAYER_BOARDS = new Set(['stages_cleared', 'stages_played', 'highest_level', 'gold_held']);
// What a player is told about a result that did not rank, or ranked without its time.
export const NOTES = ['cheats', 'editor', 'integrity_unknown', 'party', 'other', 'time_version', 'time_unverified',
  'time_implausible'];

const BIT = Object.fromEntries(REASONS.map((name, i) => [name, 1 << i]));
const TIME_BITS = BIT.timing_unknown | BIT.timing_implausible;
const ONLINE_COOP = MODES.indexOf('online_coop');

export const LEADERBOARDS_SCHEMA = [
  `CREATE TABLE IF NOT EXISTS lb_boss (period TEXT NOT NULL, account TEXT NOT NULL, boss INTEGER NOT NULL,
     class INTEGER NOT NULL, difficulty INTEGER NOT NULL, mode INTEGER NOT NULL, wins INTEGER NOT NULL,
     first_at INTEGER NOT NULL, last_at INTEGER NOT NULL, best_ms INTEGER, best_at INTEGER, best_level INTEGER,
     PRIMARY KEY (period, boss, class, difficulty, mode, account))`,
  `CREATE INDEX IF NOT EXISTS lb_boss_account ON lb_boss (account, period)`,
  `CREATE TABLE IF NOT EXISTS lb_run (period TEXT NOT NULL, account TEXT NOT NULL, class INTEGER NOT NULL,
     difficulty INTEGER NOT NULL, mode INTEGER NOT NULL, clears INTEGER NOT NULL, last_clear_at INTEGER,
     best_ms INTEGER, best_at INTEGER, best_level INTEGER, best_progress INTEGER NOT NULL, progress_at INTEGER NOT NULL,
     PRIMARY KEY (period, class, difficulty, mode, account))`,
  `CREATE INDEX IF NOT EXISTS lb_run_account ON lb_run (account, period)`,
  `CREATE TABLE IF NOT EXISTS lb_encounters (key TEXT PRIMARY KEY, humans INTEGER NOT NULL, reporters INTEGER NOT NULL,
     bad INTEGER NOT NULL, received INTEGER NOT NULL)`,
  `CREATE INDEX IF NOT EXISTS lb_encounters_received ON lb_encounters (received)`,
  `CREATE TABLE IF NOT EXISTS lb_encounter_members (key TEXT NOT NULL, account TEXT NOT NULL, PRIMARY KEY (key, account))`,
  `CREATE TABLE IF NOT EXISTS lb_pending (id TEXT PRIMARY KEY, account TEXT NOT NULL, kind INTEGER NOT NULL,
     key TEXT NOT NULL, run TEXT NOT NULL, received INTEGER NOT NULL, row TEXT NOT NULL)`,
  `CREATE INDEX IF NOT EXISTS lb_pending_key ON lb_pending (key)`,
  `CREATE INDEX IF NOT EXISTS lb_pending_account ON lb_pending (account, received)`,
  `CREATE TABLE IF NOT EXISTS lb_notes (account TEXT NOT NULL, note INTEGER NOT NULL, n INTEGER NOT NULL,
     last_at INTEGER NOT NULL, PRIMARY KEY (account, note))`,
  `CREATE TABLE IF NOT EXISTS lb_events (id TEXT PRIMARY KEY, account TEXT NOT NULL, received INTEGER NOT NULL)`,
  `CREATE INDEX IF NOT EXISTS lb_events_received ON lb_events (received)`,
  `CREATE TABLE IF NOT EXISTS lb_player (period TEXT NOT NULL, account TEXT NOT NULL, class INTEGER NOT NULL,
     played INTEGER NOT NULL, cleared INTEGER NOT NULL, best_level INTEGER NOT NULL, level_at INTEGER NOT NULL,
     cleared_at INTEGER NOT NULL, last_at INTEGER NOT NULL, PRIMARY KEY (period, class, account))`,
  `CREATE INDEX IF NOT EXISTS lb_player_account ON lb_player (account, period)`,
  `CREATE TABLE IF NOT EXISTS lb_trophy_sync (np TEXT NOT NULL, account TEXT NOT NULL, total INTEGER NOT NULL, mask TEXT NOT NULL,
     count INTEGER NOT NULL, platinum INTEGER NOT NULL, gold INTEGER NOT NULL, silver INTEGER NOT NULL, bronze INTEGER NOT NULL,
     times TEXT NOT NULL, integrity INTEGER, reached INTEGER NOT NULL, synced INTEGER NOT NULL, PRIMARY KEY (np, account))`,
  `CREATE TABLE IF NOT EXISTS lb_trophy_grades (np TEXT NOT NULL, trophy INTEGER NOT NULL, grade INTEGER NOT NULL,
     PRIMARY KEY (np, trophy))`,
  `CREATE TABLE IF NOT EXISTS lb_trophies (np TEXT NOT NULL, account TEXT NOT NULL, trophy INTEGER NOT NULL,
     grade INTEGER NOT NULL, at INTEGER NOT NULL, PRIMARY KEY (np, account, trophy))`,
  `CREATE TABLE IF NOT EXISTS lb_trophy_hunters (period TEXT NOT NULL, np TEXT NOT NULL, account TEXT NOT NULL,
     platinum INTEGER NOT NULL, gold INTEGER NOT NULL, silver INTEGER NOT NULL, bronze INTEGER NOT NULL,
     total INTEGER NOT NULL, last_at INTEGER NOT NULL, PRIMARY KEY (period, np, account))`,
  `CREATE INDEX IF NOT EXISTS lb_trophy_hunters_account ON lb_trophy_hunters (account, period)`,
  `CREATE TABLE IF NOT EXISTS lb_participation (account TEXT PRIMARY KEY, visible INTEGER NOT NULL, changed INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS lb_characters (account TEXT NOT NULL, id TEXT NOT NULL, name TEXT NOT NULL, class INTEGER NOT NULL,
     level INTEGER NOT NULL, difficulty INTEGER NOT NULL, integrity INTEGER, clean_level INTEGER NOT NULL,
     clean_at INTEGER NOT NULL, clean_difficulty INTEGER NOT NULL DEFAULT -1, synced INTEGER NOT NULL,
     active INTEGER NOT NULL DEFAULT 1, PRIMARY KEY (account, id))`,
  `CREATE TABLE IF NOT EXISTS lb_character_formats (account TEXT PRIMARY KEY)`,
  `CREATE INDEX IF NOT EXISTS lb_characters_clean ON lb_characters (clean_level)`,
  `CREATE TABLE IF NOT EXISTS lb_gold (account TEXT PRIMARY KEY, amount INTEGER NOT NULL, integrity INTEGER,
     reached INTEGER NOT NULL, synced INTEGER NOT NULL, present INTEGER NOT NULL DEFAULT 1)`,
  `CREATE TABLE IF NOT EXISTS lb_combat (period TEXT NOT NULL, account TEXT NOT NULL, id TEXT NOT NULL,
     class INTEGER NOT NULL, damage_taken INTEGER NOT NULL CHECK (typeof(damage_taken) = 'integer' AND damage_taken > 0),
     reached INTEGER NOT NULL, PRIMARY KEY (period, account, id))`,
  `CREATE INDEX IF NOT EXISTS lb_combat_class ON lb_combat (period, class)`,
  `CREATE TABLE IF NOT EXISTS lb_combat_receipts (account TEXT NOT NULL, id TEXT NOT NULL,
     PRIMARY KEY (account, id)) WITHOUT ROWID`,
  `CREATE TABLE IF NOT EXISTS lb_combat_stats (period TEXT NOT NULL, account TEXT NOT NULL, id TEXT NOT NULL,
     class INTEGER NOT NULL,
     total_damage INTEGER NOT NULL CHECK (typeof(total_damage) = 'integer' AND total_damage >= 0),
     highest_hit INTEGER NOT NULL CHECK (typeof(highest_hit) = 'integer' AND highest_hit >= 0),
     enemies_defeated INTEGER NOT NULL CHECK (typeof(enemies_defeated) = 'integer' AND enemies_defeated >= 0),
     critical_hits INTEGER NOT NULL CHECK (typeof(critical_hits) = 'integer' AND critical_hits >= 0),
     reached INTEGER NOT NULL, PRIMARY KEY (period, account, id))`,
  `CREATE INDEX IF NOT EXISTS lb_combat_stats_class ON lb_combat_stats (period, class)`,
];

export const LEADERBOARDS_TABLES = ['lb_boss', 'lb_characters', 'lb_character_formats', 'lb_encounter_members', 'lb_encounters', 'lb_events', 'lb_gold',
  'lb_notes', 'lb_participation', 'lb_pending', 'lb_player', 'lb_run', 'lb_trophies', 'lb_trophy_grades', 'lb_trophy_hunters',
  'lb_trophy_sync', 'lb_combat', 'lb_combat_receipts', 'lb_combat_stats'];
const HIDDEN = 'SELECT account FROM lb_participation WHERE visible = 0';
const RANKED_ACCOUNTS = [
  `SELECT DISTINCT account FROM lb_boss WHERE period = 'all'`,
  `SELECT DISTINCT account FROM lb_run WHERE period = 'all'`,
  `SELECT DISTINCT account FROM lb_player WHERE period = 'all'`,
  `SELECT DISTINCT account FROM lb_trophy_hunters WHERE period = 'all'`,
  'SELECT DISTINCT account FROM lb_trophy_sync',
  'SELECT account FROM lb_gold WHERE present = 1 AND integrity = 0 AND amount > 0',
  'SELECT DISTINCT account FROM lb_characters WHERE active = 1 AND clean_level > 0',
  `SELECT DISTINCT s.account FROM lb_combat s JOIN lb_characters c
     ON c.account = s.account AND c.id = s.id AND c.class = s.class WHERE s.period = 'all' AND c.active = 1 AND c.clean_level > 0`,
  `SELECT DISTINCT s.account FROM lb_combat_stats s JOIN lb_characters c
     ON c.account = s.account AND c.id = s.id AND c.class = s.class WHERE s.period = 'all' AND c.active = 1 AND c.clean_level > 0`,
];
const PERIOD_TABLES = ['lb_boss', 'lb_run', 'lb_player', 'lb_trophy_hunters', 'lb_combat', 'lb_combat_stats'];

const isoDay = (ms) => new Date(ms).toISOString().slice(0, 10);

// Weeks start on Monday 00:00 UTC and months on the 1st at 00:00 UTC, by the lobby's clock when the result arrived.
export function periodOf(name, ms) {
  const d = new Date(ms);
  if (name === 'week') {
    const start = Date.UTC(d.getUTCFullYear(), d.getUTCMonth(), d.getUTCDate() - ((d.getUTCDay() + 6) % 7));
    return { key: `w${isoDay(start)}`, start, end: start + 7 * DAY_MS };
  }
  if (name === 'month') {
    const start = Date.UTC(d.getUTCFullYear(), d.getUTCMonth(), 1);
    return { key: `m${isoDay(start).slice(0, 7)}`, start, end: Date.UTC(d.getUTCFullYear(), d.getUTCMonth() + 1, 1) };
  }
  return { key: 'all', start: null, end: null };
}

const periodKeys = (ms) => PERIOD_NAMES.map((name) => periodOf(name, ms).key);

class Refused extends Error {
  constructor(detail) {
    super(detail);
    this.code = 'bad_request';
  }
}

const pick = (value, list, fallback = 'all') => {
  const v = value ?? fallback;
  if (v === 'all') return -1;
  const index = list.indexOf(v);
  if (index < 0) throw new Refused('filters');
  return index;
};

// A rankings request, checked field by field. Filters that a board cannot compare fairly are refused rather than guessed.
export function readQuery(msg) {
  const board = BOARDS[msg.board];
  if (typeof msg.board !== 'string' || !board) throw new Refused('board');
  if (!PERIOD_NAMES.includes(msg.period ?? 'all')) throw new Refused('filters');
  const scope = msg.scope ?? 'global';
  if (!SCOPES.includes(scope)) throw new Refused('filters');
  const page = msg.page ?? 0;
  if (!Number.isInteger(page) || page < 0 || page >= MAX_PAGES) throw new Refused('page');
  if (msg.find_me !== undefined && typeof msg.find_me !== 'boolean') throw new Refused('find_me');
  if (msg.search !== undefined && (typeof msg.search !== 'string' || Array.from(msg.search).length > SEARCH_CHARS)) {
    throw new Refused('search');
  }
  const trophies = board.table === 'lb_trophy_hunters' || board.table === 'lb_trophy_sync';
  if (trophies && (typeof msg.np !== 'string' || !TROPHY_SET.test(msg.np))) throw new Refused('np');
  const q = {
    board: msg.board, period: msg.period ?? 'all', scope, page, findMe: msg.find_me === true,
    klass: pick(msg.class, CLASS_IDS),
    difficulty: pick(msg.difficulty, DIFFICULTIES),
    mode: (() => {
      const mode = pick(msg.mode, RANKED_MODES);
      return mode < 0 ? -1 : MODES.indexOf(RANKED_MODES[mode]);
    })(),
    boss: board.boss === 'none' ? -1 : pick(msg.boss, BOSS_IDS),
  };
  if (board.boss === 'required' && q.boss < 0) throw new Refused('filters');
  if (board.exact && (q.difficulty < 0 || q.mode < 0)) throw new Refused('filters');
  if (board.snapshot && q.period !== 'all') throw new Refused('filters');
  const combat = COMBAT_TABLES.has(board.table);
  if (board.table === 'lb_player' || board.table === 'lb_characters' || combat || trophies) q.mode = -1;
  if (board.table === 'lb_player' || combat || trophies) q.difficulty = -1;
  if (board.table === 'lb_gold') q.klass = q.difficulty = q.mode = -1;
  if (trophies) {
    q.klass = -1;
    q.np = msg.np;
  }
  q.search = (msg.search ?? '').replace(/[\u0000-\u001f\u007f]/g, '').trim();
  return q;
}

const queryKey = (q, period) => [q.board, period, q.klass, q.difficulty, q.mode, q.boss, q.np ?? ''].join('|');

// A character's cheat and Editor flags, once reported, are never taken back by a later snapshot (a lost or reset local
// integrity file, a restore): they only grow. Unknown or clean otherwise follows the latest snapshot.
const keptIntegrity = (before, now) => (before > 0 ? before | (now > 0 ? now : 0) : now);

// Ties: the earlier result ranks first, then the account, so the order never changes between two reads.
const byAccount = (a, b) => (a.account < b.account ? -1 : a.account > b.account ? 1 : 0);
const byCharacter = (a, b) => byAccount(a, b) || (a.id < b.id ? -1 : a.id > b.id ? 1 : 0);
const descendingDecimal = (a, b) => b.length - a.length || (a > b ? -1 : a < b ? 1 : 0);
const RANKINGS = {
  most_wins: (a, b) => b.wins - a.wins || a.reached - b.reached || byAccount(a, b),
  fastest: (a, b) => a.ms - b.ms || a.at - b.at || byAccount(a, b),
  mastery: (a, b) => b.bosses - a.bosses || a.reached - b.reached || byAccount(a, b),
  fa_fastest: (a, b) => a.ms - b.ms || a.at - b.at || byAccount(a, b),
  fa_clears: (a, b) => b.clears - a.clears || a.reached - b.reached || byAccount(a, b),
  fa_progress: (a, b) => b.progress - a.progress || a.reached - b.reached || byAccount(a, b),
  stages_cleared: (a, b) => b.count - a.count || a.reached - b.reached || byAccount(a, b),
  stages_played: (a, b) => b.count - a.count || a.reached - b.reached || byAccount(a, b),
  highest_level: (a, b) => b.level - a.level || a.reached - b.reached || byAccount(a, b),
  trophy_hunters: (a, b) => b.total - a.total || b.platinum - a.platinum || b.gold - a.gold || b.silver - a.silver
    || a.reached - b.reached || byAccount(a, b),
  trophy_collection: (a, b) => b.total - a.total || b.platinum - a.platinum || b.gold - a.gold || b.silver - a.silver
    || a.reached - b.reached || byAccount(a, b),
  gold_held: (a, b) => b.amount - a.amount || a.reached - b.reached || byAccount(a, b),
  character_level: (a, b) => b.level - a.level || a.reached - b.reached || byCharacter(a, b),
  ...Object.fromEntries(COMBAT_METRICS.map((metric) => [metric,
    (a, b) => descendingDecimal(a.value, b.value) || a.reached - b.reached || byCharacter(a, b)])),
};

const COMBAT_ID = /^[0-9a-f]{32}$/;
const COMBAT_AMOUNT = /^(0|[1-9][0-9]{0,9})$/;
const COMBAT_MAX_BATCH_AMOUNT = 1_000_000_000n;
const MAX_SQL_INTEGER = 9223372036854775807n;

// A decimal string of 0..1,000,000,000: one adventure's amount, compared as BigInt so no digit is lost.
function combatAmount(value) {
  if (typeof value !== 'string' || !COMBAT_AMOUNT.test(value) || BigInt(value) > COMBAT_MAX_BATCH_AMOUNT) {
    throw new Refused('character');
  }
  return BigInt(value);
}

// Format 1 carries Damage Taken alone; format 2 every metric, where Highest Hit is one of the hits Total Damage sums.
function readCombatBatch(event) {
  if ((event?.format !== 1 && event?.format !== 2) || event.integrity !== 0 || event.attempt_flags !== 0 ||
      event.publish !== true || !COMBAT_ID.test(typeof event.id === 'string' ? event.id : '') ||
      !Array.isArray(event.characters) || event.characters.length < 1 || event.characters.length > 4) {
    throw new Refused('batch');
  }
  const ids = new Set();
  return event.characters.map((entry) => {
    const id = entry?.id;
    const klass = CLASS_IDS.indexOf(entry?.class);
    if (typeof id !== 'string' || !(COMBAT_ID.test(id) || LINEAGE_ID.test(id)) || ids.has(id) || klass < 0) throw new Refused('character');
    ids.add(id);
    const taken = combatAmount(entry.damage_taken);
    if (event.format === 1) {
      if (taken === 0n) throw new Refused('character');
      return { id, klass, taken, stats: null };
    }
    const stats = Object.fromEntries(COMBAT_STATS.map((metric) => [metric, combatAmount(entry[metric])]));
    if (stats.highest_hit > stats.total_damage || (stats.total_damage > 0n) !== (stats.highest_hit > 0n) ||
        (taken === 0n && COMBAT_STATS.every((metric) => stats[metric] === 0n))) {
      throw new Refused('character');
    }
    return { id, klass, taken, stats };
  });
}

// A result's reasons that keep it off every board; the timing reasons only keep its time off.
export const resultBits = (reasons) => reasons & ~TIME_BITS;

function noteOf(bits) {
  if (bits & (BIT.save_cheats | BIT.cheat_active | BIT.cheat_used)) return 'cheats';
  if (bits & BIT.save_editor) return 'editor';
  if (bits & BIT.integrity_unknown) return 'integrity_unknown';
  return 'other';
}

export function timeNote(row) {
  if (row.reasons & BIT.timing_unknown || row.timing !== TIMING_VERSION) return 'time_version';
  if (row.reasons & BIT.timing_implausible) return 'time_implausible';
  if (!VERIFIED_FRAMES_PER_TICK.includes(row.frames)) return 'time_unverified';
  return null;
}

export class Leaderboards {
  // people: { nameOf(account): string, friendsOf(account): string[], search(text): string[] (accounts whose name holds it) }
  constructor(sql, now, people) {
    this.sql = sql;
    this.now = now;
    this.people = people;
    this.version = 0;
    this.cache = new Map();
    this.memo = new Map();
    for (const statement of LEADERBOARDS_SCHEMA) sql.run(statement);
    const columns = new Set(sql.all('PRAGMA table_info(lb_characters)').map((column) => column.name));
    if (!columns.has('active')) sql.run('ALTER TABLE lb_characters ADD COLUMN active INTEGER NOT NULL DEFAULT 1');
    if (!columns.has('clean_difficulty')) {
      sql.transaction(() => {
        sql.run('ALTER TABLE lb_characters ADD COLUMN clean_difficulty INTEGER NOT NULL DEFAULT -1');
        sql.run('UPDATE lb_characters SET clean_difficulty = difficulty WHERE integrity = 0 AND level = clean_level');
      });
    }
    const goldColumns = new Set(sql.all('PRAGMA table_info(lb_gold)').map((column) => column.name));
    if (!goldColumns.has('present')) sql.run('ALTER TABLE lb_gold ADD COLUMN present INTEGER NOT NULL DEFAULT 1');
  }

  reportCombat(account, events, now, transaction) {
    if (!Array.isArray(events) || events.length < 1 || events.length > 20) throw new Refused('events');
    const periods = periodKeys(now);
    const results = events.map((event) => {
      const id = typeof event?.id === 'string' && COMBAT_ID.test(event.id) ? event.id : '';
      try {
        const entries = readCombatBatch(event);
        const status = transaction(() => {
          if (this.sql.get('SELECT 1 AS seen FROM lb_combat_receipts WHERE account = ? AND id = ?', account, id))
            return 'duplicate';
          for (const entry of entries) {
            const known = this.sql.get('SELECT class, integrity FROM lb_characters WHERE account = ? AND id = ? AND active = 1', account, entry.id);
            if (!known) return 'retry';
            if (known.class !== entry.klass) throw new Refused('class');
            // The character's integrity now, as its last sync reported it: a level reached while clean does not vouch for it.
            if (known.integrity !== 0) throw new Refused('integrity');
          }
          for (const entry of entries) this.checkCombat(account, entry);
          for (const entry of entries) {
            for (const period of periods) this.addCombat(account, period, entry, now);
          }
          this.sql.run('INSERT INTO lb_combat_receipts(account, id) VALUES (?, ?)', account, id);
          return 'accepted';
        });
        if (status === 'accepted') this.version += 1;
        return { id, status };
      } catch (error) {
        if (!(error instanceof Refused)) throw error;
        return { id, status: 'rejected', reason: error.message };
      }
    });
    return { results };
  }

  // The 'all' rows are the largest of a character's rows, so a sum that fits there fits in every period.
  checkCombat(account, entry) {
    const taken = this.sql.get(`SELECT class, CAST(damage_taken AS TEXT) AS damage_taken FROM lb_combat
      WHERE period = 'all' AND account = ? AND id = ?`, account, entry.id);
    const stats = this.sql.get(`SELECT class, CAST(total_damage AS TEXT) AS total_damage,
      CAST(enemies_defeated AS TEXT) AS enemies_defeated, CAST(critical_hits AS TEXT) AS critical_hits
      FROM lb_combat_stats WHERE period = 'all' AND account = ? AND id = ?`, account, entry.id);
    for (const previous of [taken, stats]) if (previous && previous.class !== entry.klass) throw new Refused('class');
    const fits = (before, add) => !before || BigInt(before) + add <= MAX_SQL_INTEGER;
    if (!fits(taken?.damage_taken, entry.taken)) throw new Refused('overflow');
    if (entry.stats && ['total_damage', 'enemies_defeated', 'critical_hits'].some((m) => !fits(stats?.[m], entry.stats[m]))) {
      throw new Refused('overflow');
    }
  }

  addCombat(account, period, entry, now) {
    if (entry.taken > 0n) {
      this.sql.run(`INSERT INTO lb_combat(period, account, id, class, damage_taken, reached)
        VALUES (?, ?, ?, ?, CAST(? AS INTEGER), ?)
        ON CONFLICT(period, account, id) DO UPDATE SET
        damage_taken = lb_combat.damage_taken + excluded.damage_taken, reached = excluded.reached`,
      period, account, entry.id, entry.klass, entry.taken.toString(), now);
    }
    if (!entry.stats) return;
    const s = entry.stats;
    this.sql.run(`INSERT INTO lb_combat_stats(period, account, id, class, total_damage, highest_hit, enemies_defeated,
      critical_hits, reached) VALUES (?, ?, ?, ?, CAST(? AS INTEGER), CAST(? AS INTEGER), CAST(? AS INTEGER),
      CAST(? AS INTEGER), ?)
      ON CONFLICT(period, account, id) DO UPDATE SET total_damage = lb_combat_stats.total_damage + excluded.total_damage,
      highest_hit = MAX(lb_combat_stats.highest_hit, excluded.highest_hit),
      enemies_defeated = lb_combat_stats.enemies_defeated + excluded.enemies_defeated,
      critical_hits = lb_combat_stats.critical_hits + excluded.critical_hits, reached = excluded.reached`,
    period, account, entry.id, entry.klass, s.total_damage.toString(), s.highest_hit.toString(),
    s.enemies_defeated.toString(), s.critical_hits.toString(), now);
  }

  // Every stored Boss Battle event passes here, inside its store transaction. Fight membership is kept for every event,
  // shared or published, so one member's private report still vouches for the others; only published results rank.
  note(account, row, now) {
    if (row.kind === 0 && row.encounter) this.noteMember(account, row, now);
    if (row.kind === 0 && row.run) this.recheckRuns(account, now);
    if (!row.publish || !this.participating(account)) return;
    const bits = resultBits(row.reasons);
    if (row.kind === 0 && row.outcome !== 0) return;
    if (bits) {
      this.addNote(account, noteOf(bits), now);
      return;
    }
    if (row.kind === 1) {
      this.noteRun(account, row, now);
      return;
    }
    if (row.mode !== ONLINE_COOP) {
      this.rankWin(account, row, now);
      return;
    }
    const state = row.encounter ? this.encounterState(row.encounter) : 'bad';
    if (state === 'eligible') this.rankWin(account, row, now);
    else if (state === 'bad') this.addNote(account, 'party', now);
    else this.hold(account, row, now);
  }

  noteRun(account, row, now) {
    const flagged = this.sql.get(`SELECT reasons FROM boss_events WHERE account = ? AND run = ? AND kind = 0
      AND (reasons & ?) != 0 LIMIT 1`, account, row.run, ~TIME_BITS & 0xffff);
    if (flagged) {
      this.addNote(account, noteOf(flagged.reasons), now);
      return;
    }
    const state = row.mode === ONLINE_COOP ? this.runState(account, row) : 'eligible';
    if (state === 'eligible') this.rankRun(account, row, now);
    else if (state === 'bad') this.addNote(account, 'party', now);
    else this.hold(account, row, now);
  }

  hold(account, row, now) {
    this.sql.run(`INSERT OR IGNORE INTO lb_pending (id, account, kind, key, run, received, row) VALUES (?, ?, ?, ?, ?, ?, ?)`,
      row.id, account, row.kind, row.kind === 0 ? row.encounter : '', row.kind === 1 ? row.run : '', now, JSON.stringify(row));
  }

  noteMember(account, row, now) {
    const key = row.encounter;
    const before = this.encounterState(key);
    if (!this.sql.get('SELECT 1 AS x FROM lb_encounters WHERE key = ?', key)) {
      this.sql.run('INSERT INTO lb_encounters (key, humans, reporters, bad, received) VALUES (?, ?, 0, 0, ?)', key,
        Math.max(row.humans, 0), now);
    }
    this.sql.run('UPDATE lb_encounters SET humans = MAX(humans, ?) WHERE key = ?', Math.max(row.humans, 0), key);
    if (!this.sql.get('SELECT 1 AS x FROM lb_encounter_members WHERE key = ? AND account = ?', key, account)) {
      this.sql.run('INSERT INTO lb_encounter_members (key, account) VALUES (?, ?)', key, account);
      this.sql.run('UPDATE lb_encounters SET reporters = reporters + 1 WHERE key = ?', key);
    }
    if (resultBits(row.reasons)) this.sql.run('UPDATE lb_encounters SET bad = 1 WHERE key = ?', key);
    const after = this.encounterState(key);
    if (after !== before && after !== 'waiting') this.settle(key, now);
  }

  encounterState(key) {
    const fight = this.sql.get('SELECT humans, reporters, bad FROM lb_encounters WHERE key = ?', key);
    if (!fight) return 'waiting';
    if (fight.bad) return 'bad';
    return fight.humans > 1 && fight.reporters >= fight.humans ? 'eligible' : 'waiting';
  }

  // Each won fight of an online run must be confirmed clean by every member; a missing win report keeps it waiting.
  runState(account, row) {
    const wins = this.sql.all(`SELECT encounter FROM boss_events WHERE account = ? AND run = ? AND kind = 0 AND outcome = 0`,
      account, row.run);
    const states = wins.map((w) => (w.encounter ? this.encounterState(w.encounter) : 'bad'));
    if (states.includes('bad')) return 'bad';
    if (wins.length < Math.max(row.cleared, 0) || states.includes('waiting')) return 'waiting';
    return 'eligible';
  }

  // A fight's verdict reached its waiting results: wins rank or are refused, and runs that included it are checked again.
  settle(key, now) {
    const state = this.encounterState(key);
    for (const held of this.sql.all('SELECT id, account, row FROM lb_pending WHERE key = ?', key)) {
      this.sql.run('DELETE FROM lb_pending WHERE id = ?', held.id);
      if (state === 'eligible') this.rankWin(held.account, JSON.parse(held.row), now);
      else this.addNote(held.account, 'party', now);
    }
    for (const { account } of this.sql.all('SELECT account FROM lb_encounter_members WHERE key = ?', key)) {
      this.recheckRuns(account, now);
    }
  }

  recheckRuns(account, now) {
    for (const held of this.sql.all(`SELECT id, row FROM lb_pending WHERE account = ? AND kind = 1`, account)) {
      const row = JSON.parse(held.row);
      const run = this.runState(account, row);
      if (run === 'waiting') continue;
      this.sql.run('DELETE FROM lb_pending WHERE id = ?', held.id);
      if (run === 'eligible') this.rankRun(account, row, now);
      else this.addNote(account, 'party', now);
    }
  }

  addNote(account, note, now) {
    this.sql.run(`INSERT INTO lb_notes (account, note, n, last_at) VALUES (?, ?, 1, ?)
      ON CONFLICT(account, note) DO UPDATE SET n = n + 1, last_at = excluded.last_at`, account, NOTES.indexOf(note), now);
  }

  rankWin(account, row, now) {
    const note = timeNote(row);
    if (note) this.addNote(account, note, now);
    const ms = note ? null : row.fight_ms;
    const level = row.level > 0 ? row.level : null;
    for (const period of periodKeys(now)) {
      this.sql.run(`INSERT INTO lb_boss (period, account, boss, class, difficulty, mode, wins, first_at, last_at, best_ms,
        best_at, best_level) VALUES (?, ?, ?, ?, ?, ?, 1, ?, ?, ?, ?, ?)
        ON CONFLICT(period, boss, class, difficulty, mode, account) DO UPDATE SET wins = wins + 1, last_at = excluded.last_at,
        best_at = CASE WHEN excluded.best_ms IS NOT NULL AND (best_ms IS NULL OR excluded.best_ms < best_ms) THEN excluded.best_at ELSE best_at END,
        best_level = CASE WHEN excluded.best_ms IS NOT NULL AND (best_ms IS NULL OR excluded.best_ms < best_ms) THEN excluded.best_level ELSE best_level END,
        best_ms = CASE WHEN excluded.best_ms IS NOT NULL AND (best_ms IS NULL OR excluded.best_ms < best_ms) THEN excluded.best_ms ELSE best_ms END`,
      period, account, row.boss, row.class, row.difficulty, row.mode, now, now, ms, ms === null ? null : now, ms === null ? null : level);
    }
    this.version += 1;
  }

  rankRun(account, row, now) {
    const clear = row.outcome === 0;
    const note = clear ? timeNote(row) : null;
    if (note) this.addNote(account, note, now);
    const ms = clear && !note ? row.fight_ms : null;
    const level = row.level > 0 ? row.level : null;
    const progress = Math.max(row.cleared, 0);
    for (const period of periodKeys(now)) {
      this.sql.run(`INSERT INTO lb_run (period, account, class, difficulty, mode, clears, last_clear_at, best_ms, best_at,
        best_level, best_progress, progress_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(period, class, difficulty, mode, account) DO UPDATE SET clears = clears + excluded.clears,
        last_clear_at = COALESCE(excluded.last_clear_at, last_clear_at),
        best_at = CASE WHEN excluded.best_ms IS NOT NULL AND (best_ms IS NULL OR excluded.best_ms < best_ms) THEN excluded.best_at ELSE best_at END,
        best_level = CASE WHEN excluded.best_ms IS NOT NULL AND (best_ms IS NULL OR excluded.best_ms < best_ms) THEN excluded.best_level ELSE best_level END,
        best_ms = CASE WHEN excluded.best_ms IS NOT NULL AND (best_ms IS NULL OR excluded.best_ms < best_ms) THEN excluded.best_ms ELSE best_ms END,
        progress_at = CASE WHEN excluded.best_progress > best_progress THEN excluded.progress_at ELSE progress_at END,
        best_progress = MAX(best_progress, excluded.best_progress)`,
      period, account, row.class, row.difficulty, row.mode, clear ? 1 : 0, clear ? now : null, ms, ms === null ? null : now,
      ms === null ? null : level, progress, now);
    }
    this.version += 1;
  }

  // Results that waited too long for their party, old period rows and old fights, a few hundred at a time. All Time rows
  // are never removed.
  prune() {
    const now = this.now();
    for (const held of this.sql.all(`SELECT id, account FROM lb_pending WHERE received < ? LIMIT ${PRUNE_ROWS}`, now - PENDING_MS)) {
      this.sql.run('DELETE FROM lb_pending WHERE id = ?', held.id);
      this.addNote(held.account, 'party', now);
    }
    const oldestWeek = periodOf('week', now - WEEK_RETENTION * 7 * DAY_MS).key;
    const month = new Date(now);
    const oldestMonth = `m${isoDay(Date.UTC(month.getUTCFullYear(), month.getUTCMonth() - MONTH_RETENTION, 1)).slice(0, 7)}`;
    for (const table of PERIOD_TABLES) {
      this.sql.run(`DELETE FROM ${table} WHERE rowid IN (SELECT rowid FROM ${table} WHERE (period LIKE 'w%' AND period < ?)
        OR (period LIKE 'm%' AND period < ?) LIMIT ${PRUNE_ROWS})`, oldestWeek, oldestMonth);
    }
    this.sql.run(`DELETE FROM lb_events WHERE rowid IN (SELECT rowid FROM lb_events WHERE received < ? LIMIT ${PRUNE_ROWS})`,
      now - EVENT_RETENTION_MS);
    for (const { key } of this.sql.all(`SELECT key FROM lb_encounters WHERE received < ? LIMIT ${PRUNE_ROWS}`,
      now - ENCOUNTER_RETENTION_MS)) {
      if (this.sql.get('SELECT 1 AS x FROM lb_pending WHERE key = ?', key)) continue;
      this.sql.run('DELETE FROM lb_encounter_members WHERE key = ?', key);
      this.sql.run('DELETE FROM lb_encounters WHERE key = ?', key);
    }
  }

  // ---- reads ----

  where(q, period, table) {
    const clauses = ['period = ?'];
    const args = [period];
    if (table === 'lb_trophy_sync') return { sql: 'np = ?', args: [q.np] };
    if (table === 'lb_gold') return { sql: 'present = 1 AND integrity = 0 AND amount > 0', args: [] };
    if (table === 'lb_characters') {
      clauses[0] = 'active = 1 AND clean_level > 0';
      args.length = 0;
    }
    const filters = table === 'lb_trophy_hunters' ? [['np', q.np]] : table === 'lb_player' ? [['class', q.klass]]
      : table === 'lb_characters' ? [['class', q.klass], ['clean_difficulty', q.difficulty]]
      : [['class', q.klass], ['difficulty', q.difficulty], ['mode', q.mode]];
    for (const [column, value] of filters) {
      if (typeof value === 'string' || value >= 0) {
        clauses.push(`${column} = ?`);
        args.push(value);
      }
    }
    if (table === 'lb_boss' && q.boss >= 0) {
      clauses.push('boss = ?');
      args.push(q.boss);
    }
    return { sql: clauses.join(' AND '), args };
  }

  // The whole board for one set of filters, best first, kept a short while: pages and Find Me read it again for free.
  ranking(q, period) {
    const key = queryKey(q, period);
    const now = this.now();
    const kept = this.cache.get(key);
    if (kept && (now - kept.at < RANKING_FRESH_MS || (now - kept.at < RANKING_TTL_MS && kept.version === this.version))) {
      return kept;
    }
    const board = BOARDS[q.board];
    const { sql, args } = this.where(q, period, board.table);
    const best = new Map();
    const keep = (account, entry, better) => {
      const old = best.get(account);
      if (!old || better(entry, old) < 0) best.set(account, entry);
    };
    if (q.board === 'most_wins') {
      for (const r of this.sql.all(`SELECT account, SUM(wins) AS wins, MAX(last_at) AS reached, COUNT(DISTINCT class) AS classes,
        MIN(class) AS class FROM lb_boss WHERE ${sql} GROUP BY account`, ...args)) {
        best.set(r.account, { account: r.account, wins: r.wins, reached: r.reached, class: r.classes === 1 ? r.class : -1 });
      }
    } else if (q.board === 'mastery') {
      for (const r of this.sql.all(`SELECT account, boss, MIN(first_at) AS first FROM lb_boss WHERE ${sql} GROUP BY account, boss`,
        ...args)) {
        const e = best.get(r.account) ?? { account: r.account, bosses: 0, reached: 0 };
        e.bosses += 1;
        e.reached = Math.max(e.reached, r.first);
        best.set(r.account, e);
      }
    } else if (q.board === 'fastest' || q.board === 'fa_fastest') {
      for (const r of this.sql.all(`SELECT account, class, best_ms, best_at, best_level FROM ${board.table} WHERE ${sql}
        AND best_ms IS NOT NULL`, ...args)) {
        keep(r.account, { account: r.account, ms: r.best_ms, at: r.best_at, level: r.best_level, class: r.class },
          RANKINGS.fastest);
      }
    } else if (q.board === 'fa_clears') {
      for (const r of this.sql.all(`SELECT account, SUM(clears) AS clears, MAX(last_clear_at) AS reached, COUNT(DISTINCT class)
        AS classes, MIN(class) AS class FROM lb_run WHERE ${sql} AND clears > 0 GROUP BY account`, ...args)) {
        best.set(r.account, { account: r.account, clears: r.clears, reached: r.reached, class: r.classes === 1 ? r.class : -1 });
      }
    } else if (q.board === 'fa_progress') {
      for (const r of this.sql.all(`SELECT account, class, best_progress, progress_at FROM lb_run WHERE ${sql}`, ...args)) {
        keep(r.account, { account: r.account, progress: r.best_progress, reached: r.progress_at, class: r.class },
          RANKINGS.fa_progress);
      }
    } else if (q.board === 'stages_cleared' || q.board === 'stages_played') {
      const [count, at] = q.board === 'stages_cleared' ? ['cleared', 'cleared_at'] : ['played', 'last_at'];
      for (const r of this.sql.all(`SELECT account, SUM(${count}) AS n, MAX(${at}) AS reached, COUNT(DISTINCT class) AS classes,
        MIN(class) AS class FROM lb_player WHERE ${sql} AND ${count} > 0 GROUP BY account`, ...args)) {
        best.set(r.account, { account: r.account, count: r.n, reached: r.reached, class: r.classes === 1 ? r.class : -1 });
      }
    } else if (q.board === 'highest_level') {
      for (const r of this.sql.all(`SELECT account, class, best_level, level_at FROM lb_player WHERE ${sql} AND best_level > 0`,
        ...args)) {
        keep(r.account, { account: r.account, level: r.best_level, reached: r.level_at, class: r.class }, RANKINGS.highest_level);
      }
    } else if (q.board === 'trophy_collection') {
      for (const r of this.sql.all(`SELECT account, platinum, gold, silver, bronze, count, total, reached FROM lb_trophy_sync
        WHERE ${sql} AND count > 0`, ...args)) {
        best.set(r.account, { account: r.account, platinum: r.platinum, gold: r.gold, silver: r.silver, bronze: r.bronze,
          total: r.count, of: r.total, reached: r.reached });
      }
    } else if (q.board === 'gold_held') {
      for (const r of this.sql.all(`SELECT account, amount, reached FROM lb_gold WHERE ${sql}`, ...args)) {
        best.set(r.account, { account: r.account, amount: r.amount, reached: r.reached });
      }
    } else if (COMBAT_METRICS.includes(q.board)) {
      // The metric name comes from COMBAT_METRICS, never from the request.
      const table = BOARDS[q.board].table;
      for (const r of this.sql.all(`SELECT s.account, s.id, c.name, s.class,
        CAST(s.${q.board} AS TEXT) AS value, s.reached FROM ${table} s JOIN lb_characters c
        ON c.account = s.account AND c.id = s.id AND c.class = s.class
        WHERE s.period = ? AND c.active = 1 AND c.clean_level > 0 AND s.${q.board} > 0 AND (? < 0 OR s.class = ?)`, period, q.klass, q.klass)) {
        best.set(`${r.account}|${r.id}`, { account: r.account, id: r.id, class: r.class, character: r.name, value: r.value,
          reached: r.reached });
      }
    } else if (q.board === 'character_level') {
      // Every character of an account ranks on its own, keyed by the account and the game's character identity.
      for (const r of this.sql.all(`SELECT account, id, name, class, clean_difficulty, clean_level, clean_at FROM lb_characters
        WHERE ${sql}`, ...args)) {
        best.set(`${r.account}|${r.id}`, { account: r.account, id: r.id, character: r.name, class: r.class,
          difficulty: r.clean_difficulty, level: r.clean_level, reached: r.clean_at });
      }
    } else {
      for (const r of this.sql.all(`SELECT account, platinum, gold, silver, bronze, total, last_at FROM lb_trophy_hunters
        WHERE ${sql} AND total > 0`, ...args)) {
        best.set(r.account, { account: r.account, platinum: r.platinum, gold: r.gold, silver: r.silver, bronze: r.bronze,
          total: r.total, reached: r.last_at });
      }
    }
    const list = [...best.values()].sort(RANKINGS[q.board]);
    const entry = { at: now, version: this.version, list };
    this.cache.delete(key);
    this.cache.set(key, entry);
    while (this.cache.size > RANKING_CACHE_KEYS) this.cache.delete(this.cache.keys().next().value);
    return entry;
  }

  // One page of a board for `viewer`. Rows carry a rank, a display name and the result: never an account or address.
  rankings(viewer, msg) {
    const q = readQuery(msg);
    const period = periodOf(q.period, this.now());
    const { at, list } = this.ranking(q, period.key);
    const friends = new Set(this.people.friendsOf(viewer));
    const hidden = this.hidden();
    const shown = list.filter((e) => !hidden.has(e.account) && (q.scope !== 'friends' || e.account === viewer
      || friends.has(e.account)));
    const mine = shown.findIndex((e) => e.account === viewer);
    if (q.search) {
      const wanted = new Set(this.people.search(q.search));
      const text = q.search.toLowerCase();
      const found = [];
      shown.forEach((e, i) => {
        if (wanted.has(e.account) || e.character?.toLowerCase().includes(text)) {
          found.push(this.publicRow(q.board, e, i + 1, viewer, friends));
        }
      });
      return {
        board: q.board, scope: q.scope, period: { name: q.period, start: period.start, end: period.end }, total: found.length,
        page: 0, pages: 1, page_size: PAGE_SIZE, rows: found.slice(0, PAGE_SIZE), search: q.search,
        me: mine >= 0 ? { rank: mine + 1, page: Math.floor(mine / PAGE_SIZE) } : null, updated: at,
      };
    }
    const pages = Math.max(1, Math.ceil(shown.length / PAGE_SIZE));
    const page = Math.min(q.findMe && mine >= 0 ? Math.floor(mine / PAGE_SIZE) : q.page, pages - 1);
    const rows = shown.slice(page * PAGE_SIZE, (page + 1) * PAGE_SIZE).map((e, i) => this.publicRow(q.board, e,
      page * PAGE_SIZE + i + 1, viewer, friends));
    return {
      board: q.board, scope: q.scope, period: { name: q.period, start: period.start, end: period.end }, total: shown.length,
      page, pages, page_size: PAGE_SIZE, rows, me: mine >= 0 ? { rank: mine + 1, page: Math.floor(mine / PAGE_SIZE) } : null,
      updated: at,
    };
  }

  publicRow(board, e, rank, viewer, friends) {
    const row = { rank, name: this.people.nameOf(e.account), me: e.account === viewer, friend: friends.has(e.account) };
    if (e.class !== undefined) row.class = e.class >= 0 ? CLASS_IDS[e.class] ?? null : null;
    if (PLAYER_BOARDS.has(board)) row.favorite = CLASS_IDS[this.favorites().get(e.account)] ?? null;
    if (board === 'most_wins') row.wins = e.wins;
    else if (board === 'mastery') row.bosses = e.bosses;
    else if (board === 'fa_clears') row.clears = e.clears;
    else if (board === 'fa_progress') row.progress = e.progress;
    else if (board === 'stages_cleared' || board === 'stages_played') row.count = e.count;
    else if (board === 'highest_level') row.level = e.level;
    else if (board === 'gold_held') row.amount = e.amount;
    else if (board === 'character_level') {
      Object.assign(row, { character: e.character, level: e.level, difficulty: DIFFICULTIES[e.difficulty] ?? null });
    } else if (COMBAT_METRICS.includes(board)) {
      Object.assign(row, { character: e.character, [board]: e.value });
    } else if (board === 'trophy_hunters' || board === 'trophy_collection') {
      Object.assign(row, { platinum: e.platinum, gold: e.gold, silver: e.silver, bronze: e.bronze, total: e.total });
      if (e.of) row.completion = e.total / e.of;
    } else Object.assign(row, { ms: e.ms, at: e.at, level: e.level ?? null });
    return row;
  }

  remember(name, ttl, read) {
    const now = this.now();
    const kept = this.memo.get(name);
    if (kept && now - kept.at < ttl) return kept.value;
    const value = read();
    this.memo.set(name, { at: now, value });
    return value;
  }

  totals() {
    return this.remember('totals', SUMMARY_TTL_MS, () => {
      const wins = this.sql.get(`SELECT COALESCE(SUM(wins), 0) AS n FROM lb_boss WHERE period = 'all'`).n;
      return {
        bosses_defeated: wins, ranked_boss_wins: wins,
        ranked_players: this.rankedPlayers(),
        ranked_characters: this.sql.get(`SELECT COUNT(*) AS n FROM lb_characters WHERE active = 1 AND clean_level > 0
          AND account NOT IN (${HIDDEN})`).n,
        stages_cleared: this.sql.get(`SELECT COALESCE(SUM(cleared), 0) AS n FROM lb_player WHERE period = 'all'`).n,
        trophies_earned: this.sql.get(`SELECT COALESCE(SUM(count), 0) AS n FROM lb_trophy_sync WHERE account NOT IN (${HIDDEN})`).n,
        clean_trophy_unlocks: this.sql.get('SELECT COUNT(*) AS n FROM lb_trophies').n,
      };
    });
  }

  // A character's competitive combat records; a metric without a record is null, never 0.
  myCombat(viewer) {
    const rows = new Map();
    const of = (r) => {
      if (!rows.has(r.id)) {
        rows.set(r.id, { id: r.id, name: r.name, class: CLASS_IDS[r.class],
          ...Object.fromEntries(COMBAT_METRICS.map((m) => [m, null])) });
      }
      return rows.get(r.id);
    };
    for (const r of this.sql.all(`SELECT s.id, c.name, c.class, CAST(s.damage_taken AS TEXT) AS damage_taken
      FROM lb_combat s JOIN lb_characters c ON c.account = s.account AND c.id = s.id AND c.class = s.class
      WHERE s.period = 'all' AND s.account = ? AND c.active = 1 AND c.clean_level > 0`, viewer)) of(r).damage_taken = r.damage_taken;
    for (const r of this.sql.all(`SELECT s.id, c.name, c.class, CAST(s.total_damage AS TEXT) AS total_damage,
      CAST(s.highest_hit AS TEXT) AS highest_hit, CAST(s.enemies_defeated AS TEXT) AS enemies_defeated,
      CAST(s.critical_hits AS TEXT) AS critical_hits
      FROM lb_combat_stats s JOIN lb_characters c ON c.account = s.account AND c.id = s.id AND c.class = s.class
      WHERE s.period = 'all' AND s.account = ? AND c.active = 1 AND c.clean_level > 0`, viewer)) {
      Object.assign(of(r), Object.fromEntries(COMBAT_STATS.map((m) => [m, r[m]])));
    }
    const key = (row) => BigInt(row.total_damage ?? row.damage_taken ?? '0');
    return [...rows.values()].sort((a, b) => (key(a) > key(b) ? -1 : key(a) < key(b) ? 1 : a.name < b.name ? -1 : 1));
  }

  // What the dashboard shows of Combat Statistics: every stored record, public or not, amounts as decimal strings.
  combatAdmin() {
    const stats = this.sql.get(`SELECT COUNT(*) AS characters, COUNT(DISTINCT account) AS accounts,
      CAST(SUM(total_damage) AS TEXT) AS total_damage, CAST(MAX(highest_hit) AS TEXT) AS highest_hit,
      CAST(SUM(enemies_defeated) AS TEXT) AS enemies_defeated, CAST(SUM(critical_hits) AS TEXT) AS critical_hits,
      MAX(reached) AS last FROM lb_combat_stats WHERE period = 'all'`);
    const taken = this.sql.get(`SELECT COUNT(*) AS characters, CAST(SUM(damage_taken) AS TEXT) AS damage_taken,
      MAX(reached) AS last FROM lb_combat WHERE period = 'all'`);
    const people = this.sql.get(`SELECT COUNT(DISTINCT account) AS accounts, COUNT(*) AS characters FROM (
      SELECT account, id FROM lb_combat_stats WHERE period = 'all' UNION SELECT account, id FROM lb_combat WHERE period = 'all')`);
    const classes = new Map();
    const of = (klass) => {
      if (!classes.has(klass)) {
        classes.set(klass, { class: CLASS_IDS[klass] ?? null, characters: 0, total_damage: null, highest_hit: null,
          enemies_defeated: null, critical_hits: null, damage_taken: null });
      }
      return classes.get(klass);
    };
    for (const r of this.sql.all(`SELECT class, COUNT(*) AS n, CAST(SUM(total_damage) AS TEXT) AS total_damage,
      CAST(MAX(highest_hit) AS TEXT) AS highest_hit, CAST(SUM(enemies_defeated) AS TEXT) AS enemies_defeated,
      CAST(SUM(critical_hits) AS TEXT) AS critical_hits FROM lb_combat_stats WHERE period = 'all' GROUP BY class`)) {
      Object.assign(of(r.class), { characters: r.n, total_damage: r.total_damage, highest_hit: r.highest_hit,
        enemies_defeated: r.enemies_defeated, critical_hits: r.critical_hits });
    }
    for (const r of this.sql.all(`SELECT class, COUNT(*) AS n, CAST(SUM(damage_taken) AS TEXT) AS damage_taken
      FROM lb_combat WHERE period = 'all' GROUP BY class`)) {
      const row = of(r.class);
      row.characters = Math.max(row.characters, r.n);
      row.damage_taken = r.damage_taken;
    }
    const last = Math.max(stats.last ?? 0, taken.last ?? 0);
    return {
      participants: people.accounts, characters: people.characters,
      total_damage: stats.total_damage, highest_hit: stats.highest_hit, enemies_defeated: stats.enemies_defeated,
      critical_hits: stats.critical_hits, damage_taken: taken.damage_taken,
      accepted_batches: this.sql.get('SELECT COUNT(*) AS n FROM lb_combat_receipts').n,
      last_accepted: last > 0 ? last : null,
      classes: [...classes.values()].filter((c) => c.class).sort((a, b) => b.characters - a.characters),
    };
  }

  // The community's clean, public combat totals, as decimal strings.
  combatTotals() {
    return this.remember('combat_totals', SUMMARY_TTL_MS, () => {
      const r = this.sql.get(`SELECT CAST(COALESCE(SUM(s.total_damage), 0) AS TEXT) AS total_damage,
        CAST(COALESCE(SUM(s.enemies_defeated), 0) AS TEXT) AS enemies_defeated,
        CAST(COALESCE(SUM(s.critical_hits), 0) AS TEXT) AS critical_hits, COUNT(*) AS characters
        FROM lb_combat_stats s JOIN lb_characters c ON c.account = s.account AND c.id = s.id AND c.class = s.class
        WHERE s.period = 'all' AND c.active = 1 AND c.clean_level > 0 AND s.account NOT IN (${HIDDEN})`);
      return { total_damage: r.total_damage, enemies_defeated: r.enemies_defeated, critical_hits: r.critical_hits,
        characters: r.characters };
    });
  }

  // Accounts with anything public on a board. One query per board: the Durable Object's SQLite refuses a compound SELECT
  // of more than 5 terms (SQLITE_MAX_COMPOUND_SELECT), which one UNION over every board would exceed.
  rankedPlayers() {
    const hidden = this.hidden();
    const accounts = new Set();
    for (const query of RANKED_ACCOUNTS) {
      for (const { account } of this.sql.all(query)) if (!hidden.has(account)) accounts.add(account);
    }
    return accounts.size;
  }

  // ---- Leaderboard Participation ----

  // No row is the default: taking part. Turning it off hides every published record of the account from the public
  // boards and keeps them for when it is turned on again.
  participating(account) {
    return this.hidden().has(account) === false;
  }

  hidden() {
    return this.remember('hidden', RANKING_TTL_MS, () => new Set(this.sql.all(HIDDEN).map((r) => r.account)));
  }

  setParticipation(account, visible, now) {
    if (this.participating(account) === visible) return false;
    this.sql.run(`INSERT INTO lb_participation (account, visible, changed) VALUES (?, ?, ?)
      ON CONFLICT(account) DO UPDATE SET visible = excluded.visible, changed = excluded.changed`, account, visible ? 1 : 0, now);
    this.memo.clear();
    this.version += 1;
    return true;
  }

  // The player's whole collection as the launcher reads it: merged into what the account already shared, so an older
  // local file never takes a trophy away. An identical collection writes nothing.
  syncCollection(account, np, msg, now) {
    const c = readCollection(msg);
    const old = this.sql.get('SELECT total, mask, times, count FROM lb_trophy_sync WHERE np = ? AND account = ?', np, account);
    const known = () => this.sql.get('SELECT COUNT(*) AS n FROM lb_trophy_grades WHERE np = ?', np).n;
    const gradesBefore = known();
    for (const [trophy, grade] of c.grades) {
      this.sql.run('INSERT OR IGNORE INTO lb_trophy_grades (np, trophy, grade) VALUES (?, ?, ?)', np, trophy, grade);
    }
    const newGrades = known() !== gradesBefore;
    const mask = old && old.total === c.total ? unionMask(old.mask, c.mask) : c.mask;
    const times = new Map(old && old.total === c.total ? JSON.parse(old.times) : []);
    for (const [id, at] of c.times) if (!times.has(id)) times.set(id, at);
    const timesText = JSON.stringify([...times].sort((a, b) => a[0] - b[0]));
    if (old && old.total === c.total && old.mask === mask && old.times === timesText && !newGrades) {
      return { changed: false, count: old.count };
    }
    const count = this.writeCollection(account, np, c.total, mask, timesText, c.integrity, old, now);
    return { changed: true, count };
  }

  writeCollection(account, np, total, mask, times, integrity, old, now) {
    const ids = maskIds(mask);
    const grades = new Map(this.sql.all('SELECT trophy, grade FROM lb_trophy_grades WHERE np = ?', np).map((r) => [r.trophy, r.grade]));
    const by = (grade) => ids.filter((id) => grades.get(id) === TROPHY_GRADES.indexOf(grade)).length;
    const reached = !old || ids.length > old.count ? now : old.reached ?? now;
    this.sql.run(`INSERT INTO lb_trophy_sync (np, account, total, mask, count, platinum, gold, silver, bronze, times, integrity,
      reached, synced) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(np, account) DO UPDATE SET total = excluded.total,
      mask = excluded.mask, count = excluded.count, platinum = excluded.platinum, gold = excluded.gold, silver = excluded.silver,
      bronze = excluded.bronze, times = excluded.times, integrity = excluded.integrity, reached = excluded.reached,
      synced = excluded.synced`, np, account, total, mask, ids.length, by('platinum'), by('gold'), by('silver'), by('bronze'),
    times, integrity, reached, now);
    this.memo.clear();
    this.version += 1;
    return ids.length;
  }

  // A trophy the game just earned joins a collection the launcher already synced; without one it ranks as an unlock only.
  mergeUnlock(account, np, trophy, grade, now) {
    if (grade > 0) this.sql.run('INSERT OR IGNORE INTO lb_trophy_grades (np, trophy, grade) VALUES (?, ?, ?)', np, trophy, grade);
    const old = this.sql.get('SELECT total, mask, times, count, reached FROM lb_trophy_sync WHERE np = ? AND account = ?', np, account);
    if (!old || trophy >= old.total || maskIds(old.mask).includes(trophy)) return;
    const times = JSON.stringify([...JSON.parse(old.times), [trophy, Math.floor(now / 1000)]].sort((a, b) => a[0] - b[0]));
    this.writeCollection(account, np, old.total, unionMask(old.mask, idsMask([trophy])), times, null, old, now);
  }

  // The trophy figures of the admin dashboard: stored and public collections, never a name.
  trophyAdmin() {
    const sets = this.sql.all(`SELECT np, COUNT(*) AS n FROM lb_trophy_sync GROUP BY np ORDER BY n DESC`);
    const main = sets[0]?.np ?? null;
    const stats = main ? this.trophies(main) : null;
    return {
      collections_stored: this.sql.get('SELECT COUNT(*) AS n FROM lb_trophy_sync').n,
      collections_public: this.sql.get(`SELECT COUNT(*) AS n FROM lb_trophy_sync WHERE account NOT IN (${HIDDEN})`).n,
      participating_players: this.sql.get(`SELECT COUNT(DISTINCT account) AS n FROM lb_trophy_sync WHERE account NOT IN (${HIDDEN})`).n,
      shared_trophies: this.sql.get(`SELECT COALESCE(SUM(count), 0) AS n FROM lb_trophy_sync WHERE account NOT IN (${HIDDEN})`).n,
      clean_unlocks: this.sql.get('SELECT COUNT(*) AS n FROM lb_trophies').n,
      last_sync: this.sql.get('SELECT MAX(synced) AS t FROM lb_trophy_sync').t ?? null,
      sets: sets.map((r) => ({ np: r.np, collections: r.n })),
      main: stats && { np: main, participants: stats.participants, platinum_players: stats.platinum_players,
        average_completion: stats.average_completion, top: stats.trophies.slice(0, 10) },
    };
  }

  // The characters of one account as its client read them from its saves: the snapshot replaces the previous one, so a
  // deleted or replaced character leaves. A character ranks with the highest level it had while its save was clean; a
  // later Editor change or cheat freezes that record instead of erasing it. Gold Held is a balance: only a clean save's
  // current value ranks. An identical snapshot writes nothing.
  syncCharacters(account, msg, now) {
    const snap = readSnapshot(msg);
    const modern = snap.format === SNAPSHOT_FORMAT;
    if (!modern && this.sql.get('SELECT 1 FROM lb_character_formats WHERE account = ?', account)) throw new Refused('format');
    const old = new Map(this.sql.all(`SELECT id, name, class, level, difficulty, integrity, clean_level, clean_at, clean_difficulty, active
      FROM lb_characters WHERE account = ?`, account).map((r) => [r.id, r]));
    if (modern) this.sql.run('INSERT OR IGNORE INTO lb_character_formats (account) VALUES (?)', account);
    let changed = false;
    for (const sent of snap.characters) {
      const before = old.get(sent.id);
      if (modern && before && before.class !== sent.class) throw new Refused('class');
      old.delete(sent.id);
      const c = { ...sent, integrity: keptIntegrity(before?.integrity, sent.integrity) };
      const clean = c.integrity === 0;
      const cleanLevel = clean ? Math.max(c.level, before?.clean_level ?? 0) : before?.clean_level ?? 0;
      const cleanAt = !before || cleanLevel !== before.clean_level ? (cleanLevel > 0 ? now : 0) : before.clean_at;
      const cleanDifficulty = clean && c.level === cleanLevel && (c.difficulty >= 0 || cleanLevel !== before?.clean_level)
        ? c.difficulty : before?.clean_difficulty ?? -1;
      if (before && before.name === c.name && before.class === c.class && before.level === c.level
        && before.difficulty === c.difficulty && before.integrity === c.integrity && before.clean_level === cleanLevel
        && before.clean_difficulty === cleanDifficulty && before.active === 1) continue;
      this.sql.run(`INSERT INTO lb_characters (account, id, name, class, level, difficulty, integrity, clean_level, clean_at,
        clean_difficulty, synced) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(account, id) DO UPDATE SET name = excluded.name,
        class = excluded.class, level = excluded.level, difficulty = excluded.difficulty, integrity = excluded.integrity,
        clean_level = excluded.clean_level, clean_at = excluded.clean_at, clean_difficulty = excluded.clean_difficulty,
        synced = excluded.synced, active = 1`, account, c.id, c.name, c.class, c.level, c.difficulty, c.integrity, cleanLevel, cleanAt,
      cleanDifficulty, now);
      changed = true;
    }
    for (const [id, row] of old) {
      if (!row.active) continue;
      if (modern) this.sql.run('UPDATE lb_characters SET active = 0 WHERE account = ? AND id = ?', account, id);
      else this.sql.run('DELETE FROM lb_characters WHERE account = ? AND id = ?', account, id);
      changed = true;
    }
    // The account's one Gold Held record keeps its reported cheat and Editor flags as a character does; without gold in
    // the snapshot a flagged record is only hidden, so its flags come back with the next balance.
    const gold = this.sql.get('SELECT amount, integrity, present FROM lb_gold WHERE account = ?', account);
    if (!snap.gold && gold) {
      if (!(gold.integrity > 0)) this.sql.run('DELETE FROM lb_gold WHERE account = ?', account);
      else if (gold.present) this.sql.run('UPDATE lb_gold SET present = 0, synced = ? WHERE account = ?', now, account);
      changed ||= !(gold.integrity > 0) || gold.present === 1;
    } else if (snap.gold) {
      const integrity = keptIntegrity(gold?.integrity, snap.gold.integrity);
      if (!gold || gold.amount !== snap.gold.amount || gold.integrity !== integrity || !gold.present) {
        this.sql.run(`INSERT INTO lb_gold (account, amount, integrity, reached, synced, present) VALUES (?, ?, ?, ?, ?, 1)
          ON CONFLICT(account) DO UPDATE SET amount = excluded.amount, integrity = excluded.integrity, reached = excluded.reached,
          synced = excluded.synced, present = 1`, account, snap.gold.amount, integrity, now, now);
        changed = true;
      }
    }
    if (changed) {
      this.memo.clear();
      this.version += 1;
    }
    return { changed, characters: snap.characters.length };
  }

  // Each account's most played class: most stages played with it, then most cleared, then the game's class order.
  favorites() {
    return this.remember('favorites', SUMMARY_TTL_MS, () => {
      const out = new Map();
      const best = new Map();
      for (const r of this.sql.all(`SELECT account, class, played, cleared FROM lb_player WHERE period = 'all' AND class >= 0
        AND played > 0`)) {
        const b = best.get(r.account);
        if (!b || r.played > b.played || (r.played === b.played && (r.cleared > b.cleared
          || (r.cleared === b.cleared && r.class < b.class)))) {
          best.set(r.account, r);
          out.set(r.account, r.class);
        }
      }
      return out;
    });
  }

  // Community's class breakdowns, never mixed: characters that exist in synced saves, and stages played per class. Time
  // per class is not measured.
  classBreakdown() {
    return this.remember('class_breakdown', SUMMARY_TTL_MS, () => {
      const per = (rows) => rows.map((r) => ({ class: CLASS_IDS[r.class], n: r.n })).filter((r) => r.class);
      const characters = per(this.sql.all(`SELECT class, COUNT(*) AS n FROM lb_characters WHERE active = 1 AND account NOT IN (${HIDDEN})
        GROUP BY class ORDER BY n DESC, class ASC`));
      const stages = per(this.sql.all(`SELECT class, SUM(played) AS n FROM lb_player WHERE period = 'all' AND class >= 0
        AND played > 0 AND account NOT IN (${HIDDEN}) GROUP BY class ORDER BY n DESC, class ASC`));
      return {
        characters, stages,
        total_characters: characters.reduce((n, r) => n + r.n, 0),
        ranked_characters: this.totals().ranked_characters,
        most_played_class: stages[0]?.class ?? null,
      };
    });
  }

  // Ranked players per class, from their stages.
  classUse() {
    return this.remember('classes', SUMMARY_TTL_MS, () => this.sql.all(`SELECT class, COUNT(DISTINCT account) AS players
      FROM lb_player WHERE period = 'all' AND class >= 0 AND played > 0 AND account NOT IN (${HIDDEN}) GROUP BY class
      ORDER BY players DESC, class ASC`)
      .map((r) => ({ class: CLASS_IDS[r.class], players: r.players })).filter((r) => r.class));
  }

  // ---- game events: stages and trophies ----

  // Dedup and ranking of one stage, trophy or trophy-set event, inside the report's transaction.
  storeGame(account, { id, row }, now) {
    if (this.sql.get('SELECT 1 AS x FROM lb_events WHERE id = ?', id)) return false;
    this.sql.run('INSERT INTO lb_events (id, account, received) VALUES (?, ?, ?)', id, account, now);
    if (!this.participating(account)) return true;
    const bits = resultBits(row.reasons);
    if (row.kind === GAME_KINDS.trophy_set) return true;
    if (bits) {
      this.addNote(account, noteOf(bits), now);
      return true;
    }
    if (row.kind === GAME_KINDS.stage) this.rankStage(account, row, now);
    else this.rankTrophy(account, row, now);
    return true;
  }

  rankStage(account, row, now) {
    const cleared = row.outcome === STAGE_OUTCOMES.indexOf('clear') ? 1 : 0;
    for (const period of periodKeys(now)) {
      this.sql.run(`INSERT INTO lb_player (period, account, class, played, cleared, best_level, level_at, cleared_at, last_at)
        VALUES (?, ?, ?, 1, ?, ?, ?, ?, ?) ON CONFLICT(period, class, account) DO UPDATE SET played = played + 1,
        cleared = cleared + excluded.cleared, cleared_at = CASE WHEN excluded.cleared > 0 THEN excluded.cleared_at ELSE cleared_at END,
        level_at = CASE WHEN excluded.best_level > best_level THEN excluded.level_at ELSE level_at END,
        best_level = MAX(best_level, excluded.best_level), last_at = excluded.last_at`,
      period, account, row.class, cleared, Math.max(row.level, 0), now, cleared ? now : 0, now);
    }
    this.version += 1;
  }

  // A clean unlock counts once per account and trophy set, however many times it is reported.
  rankTrophy(account, row, now) {
    this.mergeUnlock(account, row.np, row.trophy, row.grade, now);
    if (this.sql.get('SELECT 1 AS x FROM lb_trophies WHERE np = ? AND account = ? AND trophy = ?', row.np, account, row.trophy)) return;
    this.sql.run('INSERT INTO lb_trophies (np, account, trophy, grade, at) VALUES (?, ?, ?, ?, ?)', row.np, account, row.trophy,
      row.grade, now);
    const grade = TROPHY_GRADES[row.grade];
    const add = (name) => (grade === name ? 1 : 0);
    for (const period of periodKeys(now)) {
      this.sql.run(`INSERT INTO lb_trophy_hunters (period, np, account, platinum, gold, silver, bronze, total, last_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?) ON CONFLICT(period, np, account) DO UPDATE SET platinum = platinum + excluded.platinum,
        gold = gold + excluded.gold, silver = silver + excluded.silver, bronze = bronze + excluded.bronze, total = total + 1,
        last_at = excluded.last_at`, period, row.np, account, add('platinum'), add('gold'), add('silver'), add('bronze'), now);
    }
    this.memo.clear();
    this.version += 1;
  }

  // Popularity over the public collections of one set: holders of a trophy / collections synced (empty ones included), all
  // of the set's most common size, so a set read with another trophy count never mixes in.
  trophies(np) {
    if (typeof np !== 'string' || !TROPHY_SET.test(np)) throw new Refused('np');
    return this.remember(`trophies|${np}`, SUMMARY_TTL_MS, () => {
      const size = this.sql.get(`SELECT total FROM lb_trophy_sync WHERE np = ? AND account NOT IN (${HIDDEN}) GROUP BY total
        ORDER BY COUNT(*) DESC, total DESC LIMIT 1`, np)?.total ?? null;
      const rows = size === null ? [] : this.sql.all(`SELECT mask, count, platinum FROM lb_trophy_sync WHERE np = ? AND total = ?
        AND account NOT IN (${HIDDEN})`, np, size);
      const holders = new Map();
      for (const r of rows) for (const id of maskIds(r.mask)) holders.set(id, (holders.get(id) ?? 0) + 1);
      const grades = new Map(this.sql.all('SELECT trophy, grade FROM lb_trophy_grades WHERE np = ?', np).map((r) => [r.trophy, r.grade]));
      const ranked = new Map(this.sql.all(`SELECT trophy, COUNT(*) AS n FROM lb_trophies WHERE np = ? AND account NOT IN (${HIDDEN})
        GROUP BY trophy`, np).map((r) => [r.trophy, r.n]));
      const participants = rows.length;
      return {
        np, participants, trophy_count: size,
        hunters: rows.filter((r) => r.count > 0).length,
        platinum_players: rows.filter((r) => r.platinum > 0).length,
        average_completion: participants && size ? rows.reduce((n, r) => n + r.count, 0) / (participants * size) : null,
        trophies: [...holders].sort((a, b) => b[1] - a[1] || a[0] - b[0]).map(([trophy, players]) => ({ trophy,
          grade: TROPHY_GRADES[grades.get(trophy) ?? 0], players, ranked_unlocks: ranked.get(trophy) ?? 0,
          rate: participants > 0 ? Math.min(1, players / participants) : null })),
      };
    });
  }

  // The player's own ranked records, waiting results and notes. No integrity of the account: each character has its own.
  mine(viewer, np = null) {
    const bosses = BOSS_IDS.map((id) => ({ boss: id, wins: 0, ms: null }));
    for (const r of this.sql.all(`SELECT boss, class, difficulty, mode, wins, best_ms, best_at, best_level FROM lb_boss
      WHERE account = ? AND period = 'all'`, viewer)) {
      const b = bosses[r.boss];
      if (!b) continue;
      b.wins += r.wins;
      if (r.best_ms !== null && (b.ms === null || r.best_ms < b.ms)) {
        Object.assign(b, { ms: r.best_ms, at: r.best_at, level: r.best_level, class: CLASS_IDS[r.class] ?? null,
          difficulty: DIFFICULTIES[r.difficulty] ?? null, mode: MODES[r.mode] ?? null });
      }
    }
    const runs = this.sql.get(`SELECT COALESCE(SUM(clears), 0) AS clears, MIN(best_ms) AS best_ms,
      COALESCE(MAX(best_progress), 0) AS progress FROM lb_run WHERE account = ? AND period = 'all'`, viewer);
    const timed = bosses.filter((b) => b.ms !== null).sort((a, b) => a.ms - b.ms);
    const rankOf = (scope) => this.rankings(viewer, { board: 'most_wins', period: 'all', scope }).me?.rank ?? null;
    const notes = Object.fromEntries(NOTES.map((n) => [n, 0]));
    for (const r of this.sql.all('SELECT note, n FROM lb_notes WHERE account = ?', viewer)) {
      if (NOTES[r.note]) notes[NOTES[r.note]] = r.n;
    }
    const stages = this.sql.get(`SELECT COALESCE(SUM(played), 0) AS played, COALESCE(SUM(cleared), 0) AS cleared,
      COALESCE(MAX(best_level), 0) AS level FROM lb_player WHERE account = ? AND period = 'all'`, viewer);
    const classes = this.sql.all(`SELECT class, SUM(played) AS played FROM lb_player WHERE account = ? AND period = 'all'
      AND class >= 0 GROUP BY class ORDER BY played DESC, class ASC`, viewer).map((r) => CLASS_IDS[r.class]).filter(Boolean);
    const rankIn = (board, extra = {}) => this.rankings(viewer, { board, period: 'all', ...extra }).me?.rank ?? null;
    const visible = this.participating(viewer);
    let trophies = null;
    if (typeof np === 'string' && TROPHY_SET.test(np)) {
      const h = this.sql.get(`SELECT platinum, gold, silver, bronze, total FROM lb_trophy_hunters WHERE period = 'all' AND np = ?
        AND account = ?`, np, viewer);
      const c = this.sql.get('SELECT count, total, platinum, gold, silver, bronze, synced FROM lb_trophy_sync WHERE np = ? AND account = ?',
        np, viewer);
      trophies = { ...(h ?? { platinum: 0, gold: 0, silver: 0, bronze: 0, total: 0 }),
        rank: visible ? rankIn('trophy_hunters', { np }) : null,
        collection: c ? { ...c, rank: visible ? rankIn('trophy_collection', { np }) : null } : null };
    }
    const characters = this.sql.all(`SELECT id, name, class, level, difficulty, integrity, clean_level FROM lb_characters
      WHERE account = ? AND active = 1 ORDER BY level DESC, id ASC`, viewer).map((r) => ({ name: r.name, class: CLASS_IDS[r.class] ?? null,
      level: r.level, difficulty: DIFFICULTIES[r.difficulty] ?? null, integrity: r.integrity, ranked_level: r.clean_level || null }));
    const gold = this.sql.get('SELECT amount, integrity FROM lb_gold WHERE account = ? AND present = 1', viewer);
    const combat = visible ? this.myCombat(viewer) : [];
    return {
      name: this.people.nameOf(viewer),
      participating: visible,
      players: { stages_played: stages.played, stages_cleared: stages.cleared, best_level: stages.level, classes,
        favorite: CLASS_IDS[this.favorites().get(viewer)] ?? null, rank: rankIn('stages_cleared') },
      gold: gold ? { amount: gold.amount, integrity: gold.integrity,
        rank: visible && gold.integrity === 0 ? rankIn('gold_held') : null } : null,
      characters,
      combat,
      trophies,
      wins: bosses.reduce((n, b) => n + b.wins, 0), mastery: bosses.filter((b) => b.wins > 0).length, bosses_total: BOSS_IDS.length,
      best_boss: timed.length ? { boss: timed[0].boss, ms: timed[0].ms } : null,
      fight_all: { clears: runs.clears, best_ms: runs.best_ms, best_progress: runs.progress },
      global_rank: rankOf('global'), friends_rank: rankOf('friends'),
      pending: this.sql.get('SELECT COUNT(*) AS n FROM lb_pending WHERE account = ?', viewer).n,
      notes, bosses,
    };
  }
}
