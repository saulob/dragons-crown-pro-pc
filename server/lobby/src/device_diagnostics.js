// Android device diagnostics that players chose to share (Share Device Diagnostics): one report per finished game run,
// with the device, the graphics driver, bounded performance figures and how the run ended. A report belongs to no
// account: the signed-in socket only pays the rate limits. Rows keep the day, never the time, and nothing that names a
// device, a player or an address; RAM is kept as a capacity group. Rows are kept ROW_RETENTION_DAYS.
import { metricsDay } from './metrics.js';

export const DEVICE_DIAGNOSTICS_FORMAT = 1;
export const REPORT_BATCH_MAX = 10;
// Clients keep an undelivered report at most 13 days; an older one is refused, so the dedupe table always covers it.
export const REPORT_MAX_AGE_MS = 14 * 24 * 3600 * 1000;
export const DEDUPE_RETENTION_MS = 30 * 24 * 3600 * 1000;
export const ROW_RETENTION_DAYS = 90;
export const ROWS_PER_DAY_MAX = 5000;
// Averages, percentiles and rates of a group with fewer runs than this are withheld: too few to compare devices.
export const MIN_SAMPLE = 5;
export const SUMMARY_MAX_DAYS = ROW_RETENTION_DAYS;
// Frame-time histogram bucket upper bounds in ms (gpu/shim/dcp_frame_histogram.h); one more bucket holds the rest.
export const FRAME_BUCKETS_MS = [8.4, 11.2, 16.8, 20.1, 25.1, 33.4, 41.8, 50.1, 66.8, 100.1, 250, 500, 1000];
export const FRAME_BUCKETS = FRAME_BUCKETS_MS.length + 1;
// A frame over 250 ms is a severe stall: the first bucket past 250 ms.
export const SEVERE_BUCKET = FRAME_BUCKETS_MS.indexOf(250) + 1;
export const OUTCOMES = ['normal', 'user_closed', 'native_crash', 'java_crash', 'anr', 'freeze', 'graphics_failed',
  'low_memory', 'killed', 'unknown'];
export const NORMAL_OUTCOMES = new Set(['normal', 'user_closed']);
export const CRASH_OUTCOMES = new Set(['native_crash', 'java_crash', 'anr']);
export const DRIVERS = ['turnip', 'system'];
export const DRIVER_CHOICES = ['auto', 'turnip', 'system'];
export const SIGNALS = { 4: 'sigill', 5: 'sigtrap', 6: 'sigabrt', 7: 'sigbus', 8: 'sigfpe', 11: 'sigsegv' };
export const RAM_GROUPS = [['under_3_gb', 3 * 1024], ['3_4_gb', 4 * 1024], ['4_6_gb', 6 * 1024], ['6_8_gb', 8 * 1024],
  ['8_12_gb', 12 * 1024], ['12_gb_or_more', Infinity]];
export const DURATIONS = [['under_1m', 60], ['1_5m', 300], ['5_15m', 900], ['15_60m', 3600], ['over_1h', Infinity]];
export const UNAVAILABLE = 'unavailable';
export const FILTERS = ['version', 'android', 'gpu', 'driver', 'model'];
const HEALTH_DAYS = 30;
const PRUNE_ROWS = 500;
const LIST_ROWS = 25;
const OPTION_ROWS = 50;
const HEX32 = /^[0-9a-f]{32}$/;
const VERSION = /^[0-9A-Za-z][0-9A-Za-z.+-]{0,15}$/;
const TEXT = /^[\x20-\x7e]{1,64}$/;
const DAY_MS = 24 * 3600 * 1000;
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const isInt = (v, lo, hi) => Number.isInteger(v) && v >= lo && v <= hi;
const absent = (v) => v === null || v === undefined;

class Refused extends Error {}
const refuse = (reason) => {
  throw new Refused(reason);
};

// Optional printable text, trimmed: '' when absent, refused when not text or too long.
function text(v) {
  if (absent(v)) return '';
  if (typeof v !== 'string') refuse('malformed');
  const trimmed = v.trim();
  if (trimmed === '') return '';
  if (!TEXT.test(trimmed)) refuse('malformed');
  return trimmed;
}

function int(v, lo, hi) {
  if (absent(v)) return -1;
  if (!isInt(v, lo, hi)) refuse('malformed');
  return v;
}

export const ramGroup = (mib) => (mib > 0 ? RAM_GROUPS.find(([, limit]) => mib < limit)[0] : UNAVAILABLE);
export const durationGroup = (seconds) => DURATIONS.find(([, limit]) => seconds < limit)[0];

// The bucket upper bound (ms) where `p` of the frames are reached; 1001 stands for over a second, null for no frames.
export function percentile(hist, p) {
  const total = hist.reduce((a, b) => a + b, 0);
  if (!(total > 0)) return null;
  let seen = 0;
  for (let i = 0; i < hist.length; i++) {
    seen += hist[i];
    if (seen >= p * total) return i < FRAME_BUCKETS_MS.length ? FRAME_BUCKETS_MS[i] : 1001;
  }
  return 1001;
}

// One report of a `device.report`, checked field by field: a row to store, or the reason it is refused.
export function readDeviceReport(raw, now) {
  if (!isObject(raw)) refuse('malformed');
  if (typeof raw.id !== 'string' || !HEX32.test(raw.id)) refuse('bad_id');
  if (raw.format !== DEVICE_DIAGNOSTICS_FORMAT) refuse('format');
  if (!isInt(raw.age_ms, 0, Number.MAX_SAFE_INTEGER)) refuse('malformed');
  if (raw.age_ms > REPORT_MAX_AGE_MS) refuse('expired');
  if (typeof raw.version !== 'string' || !VERSION.test(raw.version)) refuse('malformed');
  if (raw.share !== true) refuse('no_consent');
  const device = raw.device ?? {};
  const graphics = raw.graphics ?? {};
  const game = raw.game ?? {};
  const session = raw.session;
  if (!isObject(device) || !isObject(graphics) || !isObject(game) || !isObject(session)) refuse('malformed');

  const outcome = OUTCOMES.indexOf(session.outcome);
  if (outcome < 0) refuse('malformed');
  const driver = text(graphics.driver);
  const configured = text(graphics.driver_configured);
  if (driver !== '' && !DRIVERS.includes(driver)) refuse('malformed');
  if (configured !== '' && !DRIVER_CHOICES.includes(configured)) refuse('malformed');
  const hist = session.frame_ms ?? [];
  if (!Array.isArray(hist) || (hist.length !== 0 && hist.length !== FRAME_BUCKETS)
    || !hist.every((n) => isInt(n, 0, 1e9))) refuse('malformed');
  const duration = int(session.duration_s, 0, 7 * 24 * 3600);
  const foreground = int(session.foreground_s, 0, 7 * 24 * 3600);
  if (duration < 0) refuse('malformed');
  if (foreground > duration) refuse('malformed');
  const frames = int(session.frames, 0, 1e9);
  const signal = int(session.signal, 1, 64);
  const ram = int(device.ram_mib, 1, 1 << 22);
  const memory = ['rss_peak_mib', 'rss_avg_mib', 'pss_peak_mib', 'pss_avg_mib'].map((k) => int(session[k], 0, 1 << 20));
  if (!['online', 'graphics_failed'].every((k) => absent(session[k]) || typeof session[k] === 'boolean')) refuse('malformed');
  const width = int(device.display_width, 1, 16384);
  const height = int(device.display_height, 1, 16384);
  const renderWidth = int(graphics.render_width, 1, 16384);
  const renderHeight = int(graphics.render_height, 1, 16384);
  const outcomeName = OUTCOMES[outcome];
  const gpu = text(device.gpu_hardware);
  const vulkanDevice = text(graphics.vulkan_device);
  const driverVersion = text(graphics.driver_version);
  const socParts = [text(device.soc_manufacturer), text(device.soc_model)].filter(Boolean);
  return {
    id: raw.id,
    row: {
      day: metricsDay(now - raw.age_ms), version: raw.version, title: text(game.title), game_update: text(game.update),
      fingerprint: text(game.fingerprint), fex: text(game.fex),
      android: text(device.android), api: int(device.api, 1, 99), manufacturer: text(device.manufacturer),
      model: text(device.model), soc: socParts.join(' '), abi: text(device.abi), cores: int(device.cores, 1, 256),
      ram_group: ramGroup(ram), display: width > 0 && height > 0 ? `${width}x${height}` : '',
      refresh: int(device.refresh_hz, 1, 1000), gpu, vulkan_device: vulkanDevice,
      gpu_label: gpu || vulkanDevice, driver, driver_configured: configured, driver_version: driverVersion,
      driver_label: driver ? `${driver === 'turnip' ? 'Turnip' : 'System'}${driverVersion ? ` ${driverVersion}` : ''}` : '',
      vulkan: text(graphics.vulkan_version), profile: text(graphics.profile),
      render: renderWidth > 0 && renderHeight > 0 ? `${renderWidth}x${renderHeight}` : '',
      backend: text(graphics.backend), online: session.online === true ? 1 : 0, outcome,
      signal: outcomeName === 'native_crash' ? signal : -1,
      crash: outcomeName === 'native_crash' ? (signal > 0 ? SIGNALS[signal] ?? 'other' : UNAVAILABLE) : '',
      graphics_failed: session.graphics_failed === true || outcomeName === 'graphics_failed' ? 1 : 0,
      duration_s: duration, foreground_s: Math.max(0, foreground), frames,
      freezes: Math.max(0, int(session.freezes, 0, 1e6)), pressure: Math.max(0, int(session.memory_pressure, 0, 1e6)),
      rss_peak: memory[0], rss_avg: memory[1], pss_peak: memory[2], pss_avg: memory[3],
      ...Object.fromEntries(Array.from({ length: FRAME_BUCKETS }, (_, i) => [`h${i}`, hist[i] ?? 0])),
    },
  };
}

const HIST_COLUMNS = Array.from({ length: FRAME_BUCKETS }, (_, i) => `h${i}`);
const ROW_COLUMNS = ['day', 'version', 'title', 'game_update', 'fingerprint', 'fex', 'android', 'api', 'manufacturer', 'model',
  'soc', 'abi', 'cores', 'ram_group', 'display', 'refresh', 'gpu', 'vulkan_device', 'gpu_label', 'driver', 'driver_configured',
  'driver_version', 'driver_label', 'vulkan', 'profile', 'render', 'backend', 'online', 'outcome', 'signal', 'crash',
  'graphics_failed', 'duration_s', 'foreground_s', 'frames', 'freezes', 'pressure', 'rss_peak', 'rss_avg', 'pss_peak',
  'pss_avg', ...HIST_COLUMNS];
const TEXT_COLUMNS = new Set(['day', 'version', 'title', 'game_update', 'fingerprint', 'fex', 'android', 'manufacturer',
  'model', 'soc', 'abi', 'ram_group', 'display', 'gpu', 'vulkan_device', 'gpu_label', 'driver', 'driver_configured',
  'driver_version', 'driver_label', 'vulkan', 'profile', 'render', 'backend', 'crash']);

export const DEVICE_DIAGNOSTICS_SCHEMA = [
  `CREATE TABLE IF NOT EXISTS device_sessions (${ROW_COLUMNS.map((c) => `${c} ${TEXT_COLUMNS.has(c) ? 'TEXT' : 'INTEGER'} NOT NULL`)
    .join(', ')})`,
  'CREATE INDEX IF NOT EXISTS device_sessions_day ON device_sessions (day)',
  'CREATE TABLE IF NOT EXISTS device_reports (id TEXT PRIMARY KEY, received INTEGER NOT NULL)',
  'CREATE INDEX IF NOT EXISTS device_reports_received ON device_reports (received)',
  `CREATE TABLE IF NOT EXISTS device_diagnostics_health (day TEXT NOT NULL, key TEXT NOT NULL, n INTEGER NOT NULL,
     PRIMARY KEY (day, key))`,
];

export const DEVICE_DIAGNOSTICS_TABLES = ['device_reports', 'device_sessions', 'device_diagnostics_health'];

// days=N for 1..SUMMARY_MAX_DAYS (30 without one) and the filters, each printable text up to 64 characters; null when
// anything is out of range.
export function readSummaryQuery(params) {
  const daysText = params.get('days');
  let days = 30;
  if (daysText !== null) {
    if (!/^[1-9][0-9]{0,2}$/.test(daysText) || Number(daysText) > SUMMARY_MAX_DAYS) return null;
    days = Number(daysText);
  }
  const filters = {};
  for (const name of FILTERS) {
    const value = params.get(name);
    if (value === null || value === '') continue;
    if (!TEXT.test(value)) return null;
    filters[name] = value;
  }
  return { days, filters };
}

export function summaryQueryString({ days, filters }) {
  const params = new URLSearchParams({ days: String(days) });
  for (const name of FILTERS) if (filters?.[name]) params.set(name, filters[name]);
  return params.toString();
}

const FILTER_COLUMNS = { version: 'version', android: 'android', gpu: 'gpu_label', driver: 'driver_label', model: 'model' };

export class DeviceDiagnostics {
  constructor(sql, now) {
    this.sql = sql;
    this.now = now;
    for (const statement of DEVICE_DIAGNOSTICS_SCHEMA) sql.run(statement);
  }

  // Each report on its own: accepted, a duplicate of one already stored (acknowledged, so the client forgets it), or
  // refused with a reason (the client drops it: it would be refused again).
  report(reports) {
    const now = this.now();
    const results = [];
    const health = new Map([['received', reports.length]]);
    const count = (key) => health.set(key, (health.get(key) ?? 0) + 1);
    for (const raw of reports) {
      let report;
      try {
        report = readDeviceReport(raw, now);
        if (this.sql.get('SELECT 1 AS x FROM device_reports WHERE id = ?', report.id)) {
          results.push({ id: report.id, status: 'duplicate' });
          count('duplicate');
          continue;
        }
        if (this.sql.get('SELECT COUNT(*) AS n FROM device_sessions WHERE day = ?', report.row.day).n >= ROWS_PER_DAY_MAX) {
          refuse('daily_cap');
        }
      } catch (error) {
        if (!(error instanceof Refused)) throw error;
        const id = isObject(raw) && typeof raw.id === 'string' && HEX32.test(raw.id) ? raw.id : null;
        results.push({ id, status: 'rejected', reason: error.message });
        count('rejected');
        count(`reject:${error.message}`);
        continue;
      }
      this.sql.run(`INSERT INTO device_sessions (${ROW_COLUMNS.join(', ')}) VALUES (${ROW_COLUMNS.map(() => '?').join(', ')})`,
        ...ROW_COLUMNS.map((c) => report.row[c]));
      this.sql.run('INSERT INTO device_reports (id, received) VALUES (?, ?)', report.id, now);
      results.push({ id: report.id, status: 'accepted' });
      count('accepted');
      count(`version:${report.row.version}`);
    }
    const day = metricsDay(now);
    for (const [key, n] of health) {
      this.sql.run(`INSERT INTO device_diagnostics_health (day, key, n) VALUES (?, ?, ?)
        ON CONFLICT(day, key) DO UPDATE SET n = n + excluded.n`, day, key, n);
    }
    return results;
  }

  noteRefused(reason) {
    this.sql.run(`INSERT INTO device_diagnostics_health (day, key, n) VALUES (?, ?, 1)
      ON CONFLICT(day, key) DO UPDATE SET n = n + 1`, metricsDay(this.now()), `reject:${reason}`);
  }

  // Old rows go a few hundred at a time, so one call never costs much.
  prune() {
    const now = this.now();
    this.sql.run(`DELETE FROM device_sessions WHERE rowid IN (SELECT rowid FROM device_sessions WHERE day < ? LIMIT ${PRUNE_ROWS})`,
      metricsDay(now - ROW_RETENTION_DAYS * DAY_MS));
    this.sql.run(`DELETE FROM device_reports WHERE rowid IN (SELECT rowid FROM device_reports WHERE received < ? LIMIT ${PRUNE_ROWS})`,
      now - DEDUPE_RETENTION_MS);
    this.sql.run('DELETE FROM device_diagnostics_health WHERE day < ?', metricsDay(now - HEALTH_DAYS * DAY_MS));
  }

  health() {
    const rows = this.sql.all('SELECT key, SUM(n) AS n FROM device_diagnostics_health GROUP BY key');
    const by = Object.fromEntries(rows.map((r) => [r.key, r.n]));
    const pick = (prefix) => Object.fromEntries(rows.filter((r) => r.key.startsWith(prefix))
      .map((r) => [r.key.slice(prefix.length), r.n]).sort((a, b) => b[1] - a[1]));
    return { days: HEALTH_DAYS, received: by.received ?? 0, accepted: by.accepted ?? 0, duplicates: by.duplicate ?? 0,
      rejected: by.rejected ?? 0, reasons: pick('reject:'), versions: pick('version:') };
  }

  // The dashboard's Android section for the last `days` days under `filters` (FILTERS); option lists ignore the filters.
  summary({ days, filters = {} }) {
    const now = this.now();
    const first = metricsDay(now - (days - 1) * DAY_MS);
    const period = ['day >= ?'];
    const args = [first];
    for (const name of FILTERS) {
      if (!filters[name]) continue;
      period.push(`${FILTER_COLUMNS[name]} = ?`);
      args.push(filters[name]);
    }
    const where = `WHERE ${period.join(' AND ')}`;
    const rows = this.sql.all(`SELECT ${ROW_COLUMNS.join(', ')} FROM device_sessions ${where}`, ...args);
    const options = Object.fromEntries(FILTERS.map((name) => [name, this.sql.all(`SELECT ${FILTER_COLUMNS[name]} AS value,
      COUNT(*) AS count FROM device_sessions WHERE day >= ? AND ${FILTER_COLUMNS[name]} != '' GROUP BY value
      ORDER BY count DESC, value LIMIT ${OPTION_ROWS}`, first)]));
    return { generated: now, days, first, filters, min_sample: MIN_SAMPLE, frame_buckets_ms: FRAME_BUCKETS_MS,
      options, ...aggregate(rows), health: this.health() };
  }
}

const isCrash = (r) => CRASH_OUTCOMES.has(OUTCOMES[r.outcome]);
const isAbnormal = (r) => !NORMAL_OUTCOMES.has(OUTCOMES[r.outcome]);
const rate = (part, whole) => (whole >= MIN_SAMPLE ? Math.round(1000 * part / whole) / 1000 : null);
const average = (values) => (values.length >= MIN_SAMPLE ? Math.round(values.reduce((a, b) => a + b, 0) / values.length) : null);

function counted(rows, key, skipEmpty = false) {
  const counts = new Map();
  for (const r of rows) {
    const value = typeof key === 'function' ? key(r) : r[key];
    const label = value === '' || value === -1 || value === null || value === undefined ? UNAVAILABLE : String(value);
    if (skipEmpty && label === UNAVAILABLE) continue;
    counts.set(label, (counts.get(label) ?? 0) + 1);
  }
  return [...counts].map(([value, count]) => ({ value, count }))
    .sort((a, b) => b.count - a.count || a.value.localeCompare(b.value)).slice(0, LIST_ROWS);
}

// Runs with frames shown in the foreground are the performance sample; FPS is frames over foreground time. Frame times
// and stalls count only those runs that also sent a histogram.
function performance(rows) {
  const measured = rows.filter((r) => r.foreground_s > 0 && r.frames > 0);
  const timed = measured.filter((r) => HIST_COLUMNS.some((c) => r[c] > 0));
  const hist = HIST_COLUMNS.map((c) => timed.reduce((a, r) => a + r[c], 0));
  const frames = measured.reduce((a, r) => a + r.frames, 0);
  const seconds = measured.reduce((a, r) => a + r.foreground_s, 0);
  const timedSeconds = timed.reduce((a, r) => a + r.foreground_s, 0);
  const severe = hist.slice(SEVERE_BUCKET).reduce((a, b) => a + b, 0);
  const enough = timed.length >= MIN_SAMPLE;
  return {
    sample: measured.length,
    frame_sample: timed.length,
    fps: measured.length >= MIN_SAMPLE ? Math.round(10 * frames / seconds) / 10 : null,
    p50_ms: enough ? percentile(hist, 0.5) : null,
    p95_ms: enough ? percentile(hist, 0.95) : null,
    p99_ms: enough ? percentile(hist, 0.99) : null,
    severe_stalls_per_hour: enough ? Math.round(10 * severe * 3600 / timedSeconds) / 10 : null,
  };
}

function memory(rows) {
  const known = (key) => rows.map((r) => r[key]).filter((v) => v > 0);
  // A run without a summary stores 0 pressure events: only runs that measured memory can tell.
  const watched = rows.filter((r) => r.rss_peak > 0 || r.pss_peak > 0);
  return { rss_peak_mib: average(known('rss_peak')), rss_avg_mib: average(known('rss_avg')),
    pss_peak_mib: average(known('pss_peak')), pss_avg_mib: average(known('pss_avg')),
    rss_sample: known('rss_peak').length, pss_sample: known('pss_avg').length, pressure_sample: watched.length,
    memory_pressure_per_run: watched.length >= MIN_SAMPLE
      ? Math.round(100 * watched.reduce((a, r) => a + r.pressure, 0) / watched.length) / 100 : null };
}

function stability(rows) {
  const crashes = rows.filter(isCrash).length;
  const abnormal = rows.filter(isAbnormal).length;
  return { runs: rows.length, crashes, abnormal, crash_rate: rate(crashes, rows.length), abnormal_rate: rate(abnormal, rows.length),
    graphics_failures: rows.filter((r) => r.graphics_failed).length };
}

function grouped(rows, key) {
  const groups = new Map();
  for (const r of rows) {
    const value = r[key] === '' ? UNAVAILABLE : r[key];
    if (!groups.has(value)) groups.set(value, []);
    groups.get(value).push(r);
  }
  return [...groups].map(([value, list]) => ({ value, ...stability(list), ...performance(list), ...memory(list) }))
    .sort((a, b) => b.runs - a.runs || String(a.value).localeCompare(String(b.value))).slice(0, LIST_ROWS);
}

export function aggregate(rows) {
  const outcomes = Object.fromEntries(OUTCOMES.map((name) => [name, 0]));
  for (const r of rows) outcomes[OUTCOMES[r.outcome]] += 1;
  const durations = rows.map((r) => r.duration_s);
  return {
    totals: { ...stability(rows), normal: rows.length - rows.filter(isAbnormal).length, outcomes,
      online_runs: rows.filter((r) => r.online).length,
      average_duration_s: average(durations),
      ...performance(rows), ...memory(rows) },
    distributions: {
      model: counted(rows, (r) => [r.manufacturer, r.model].filter(Boolean).join(' ')),
      manufacturer: counted(rows, 'manufacturer'),
      android: counted(rows, 'android'),
      api: counted(rows, 'api'),
      soc: counted(rows, 'soc'),
      gpu: counted(rows, 'gpu'),
      vulkan_device: counted(rows, 'vulkan_device'),
      driver: counted(rows, 'driver'),
      driver_configured: counted(rows, 'driver_configured'),
      turnip: counted(rows.filter((r) => r.driver === 'turnip'), 'driver_version'),
      vulkan: counted(rows, 'vulkan'),
      profile: counted(rows, 'profile'),
      ram: counted(rows, 'ram_group'),
      render: counted(rows, 'render'),
      version: counted(rows, 'version'),
      title: counted(rows, (r) => [r.title, r.game_update].filter(Boolean).join(' ')),
      duration: counted(rows, (r) => durationGroup(r.duration_s)),
      outcome: counted(rows, (r) => OUTCOMES[r.outcome]),
      crash: counted(rows.filter((r) => OUTCOMES[r.outcome] === 'native_crash'), 'crash'),
      mode: counted(rows, (r) => (r.online ? 'online' : 'offline')),
    },
    by_model: grouped(rows, 'model'),
    by_gpu: grouped(rows, 'gpu_label'),
    by_driver: grouped(rows, 'driver_label'),
  };
}
