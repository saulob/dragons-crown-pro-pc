// Shared Online (docs/ONLINE.md): daily unique accounts and peak concurrent accounts per client project, for the private
// dashboard only. An account is kept as a salted digest for the days it is counted in, never with a name, an address or
// a room; projects come from PROJECT_IDS, never from client text.
import { PROJECT_IDS, metricsDay } from './metrics.js';
import { sha256Hex } from './sha256.js';

export const SHARED_ONLINE_TABLES = ['client_days', 'client_peaks'];
export const SHARED_ONLINE_SCHEMA = [
  `CREATE TABLE IF NOT EXISTS client_days (day TEXT NOT NULL, project TEXT NOT NULL, account_key TEXT NOT NULL,
     PRIMARY KEY (day, project, account_key))`,
  `CREATE TABLE IF NOT EXISTS client_peaks (day TEXT NOT NULL, project TEXT NOT NULL, peak INTEGER NOT NULL,
     PRIMARY KEY (day, project))`,
];
export const SHARED_ONLINE_DAYS = 90;
const PRUNE_ROWS = 500;

function dayBefore(day, n) {
  const [y, m, d] = day.split('-').map(Number);
  return new Date(Date.UTC(y, m - 1, d - n)).toISOString().slice(0, 10);
}

export class SharedOnline {
  constructor(sql, now, salt) {
    this.sql = sql;
    this.now = now;
    this.salt = salt;
    for (const statement of SHARED_ONLINE_SCHEMA) sql.run(statement);
    this.seen = { day: '', keys: new Set() };
    this.peaks = { day: '', values: new Map() };
  }

  // One signed-in account of `project` today; a repeat the same day writes nothing.
  account(project, account) {
    if (!PROJECT_IDS.includes(project)) throw new Error(`unknown project ${project}`);
    const day = metricsDay(this.now());
    if (this.seen.day !== day) this.seen = { day, keys: new Set() };
    const key = sha256Hex(`${this.salt}\n${account}`).slice(0, 32);
    const id = `${project}|${key}`;
    if (this.seen.keys.has(id)) return;
    this.sql.run('INSERT OR IGNORE INTO client_days (day, project, account_key) VALUES (?, ?, ?)', day, project, key);
    this.seen.keys.add(id);
  }

  // Raises today's peak of each project to `live` (Map of project to accounts online now); writes only what grew.
  observe(live) {
    const day = metricsDay(this.now());
    if (this.peaks.day !== day) {
      this.peaks = { day, values: new Map(this.sql.all('SELECT project, peak FROM client_peaks WHERE day = ?', day)
        .map((r) => [r.project, r.peak])) };
    }
    for (const [project, count] of live) {
      if (!PROJECT_IDS.includes(project) || count <= (this.peaks.values.get(project) ?? 0)) continue;
      this.sql.run(`INSERT INTO client_peaks (day, project, peak) VALUES (?, ?, ?)
        ON CONFLICT(day, project) DO UPDATE SET peak = MAX(peak, excluded.peak)`, day, project, count);
      this.peaks.values.set(project, count);
    }
  }

  prune() {
    const oldest = dayBefore(metricsDay(this.now()), SHARED_ONLINE_DAYS);
    for (const table of SHARED_ONLINE_TABLES) {
      this.sql.run(`DELETE FROM ${table} WHERE rowid IN (SELECT rowid FROM ${table} WHERE day < ? LIMIT ?)`, oldest, PRUNE_ROWS);
    }
  }

  history(first, last) {
    return {
      accounts: this.sql.all(`SELECT day, project, COUNT(*) AS accounts FROM client_days WHERE day >= ? AND day <= ?
        GROUP BY day, project ORDER BY day, project`, first, last),
      unique: this.sql.all(`SELECT project, COUNT(DISTINCT account_key) AS accounts FROM client_days WHERE day >= ? AND day <= ?
        GROUP BY project ORDER BY project`, first, last),
      peaks: this.sql.all(`SELECT day, project, peak FROM client_peaks WHERE day >= ? AND day <= ? ORDER BY day, project`,
        first, last),
    };
  }
}
