// The lobby's host for Node: node:sqlite for the tables, plain objects for sockets. Attachments are copied on every
// read and write, as a Durable Object's serialized attachments are, so code that forgets to store one fails here too.
import { DatabaseSync } from 'node:sqlite';

// The Durable Object's SQLite (workerd) refuses a compound SELECT of more than 5 terms; Node's allows 500. Counted over the
// whole query, which is stricter than per compound, so the lobby is held to what production accepts.
export const MAX_COMPOUND_SELECT = 5;
export const compoundTerms = (query) => 1 + (query.match(/\b(UNION|INTERSECT|EXCEPT)\b/gi)?.length ?? 0);

export function sqliteStore(file = ':memory:') {
  const db = new DatabaseSync(file);
  db.exec('PRAGMA journal_mode = WAL');
  const cache = new Map();
  const prepare = (query) => {
    let statement = cache.get(query);
    if (!statement) {
      if (compoundTerms(query) > MAX_COMPOUND_SELECT) throw new Error('too many terms in compound SELECT: SQLITE_ERROR');
      statement = db.prepare(query);
      cache.set(query, statement);
    }
    return statement;
  };
  return {
    all: (query, ...args) => prepare(query).all(...args).map((row) => ({ ...row })),
    get: (query, ...args) => {
      const row = prepare(query).get(...args);
      return row ? { ...row } : undefined;
    },
    run: (query, ...args) => {
      prepare(query).run(...args);
    },
    transaction: (work) => {
      db.exec('BEGIN');
      try {
        const result = work();
        db.exec('COMMIT');
        return result;
      } catch (error) {
        db.exec('ROLLBACK');
        throw error;
      }
    },
    close: () => db.close(),
  };
}

export class LocalHost {
  constructor(sql, { log = () => {}, now = () => Date.now() } = {}) {
    this.sql = sql;
    this.conns = new Set();
    this.log = log;
    this.now = now;
    this.alarmAt = null;
    this.timer = null;
    this.onAlarm = null;
  }

  sockets() {
    return [...this.conns];
  }

  setAlarm(ms) {
    this.alarmAt = ms;
    if (this.timer) clearTimeout(this.timer);
    if (!this.onAlarm) return;
    this.timer = setTimeout(() => {
      this.timer = null;
      this.alarmAt = null;
      this.onAlarm();
    }, Math.max(0, ms - this.now()));
    this.timer.unref?.();
  }

  stopAlarm() {
    clearTimeout(this.timer);
    this.timer = null;
    this.onAlarm = null;
  }
}

// A socket for the lobby: `transport` sends text and closes the real connection.
export class LocalConn {
  constructor(host, transport) {
    this.host = host;
    this.transport = transport;
    this.stored = null;
    this.pinged = 0;
  }

  attachment() {
    return this.stored ? structuredClone(this.stored) : null;
  }

  setAttachment(value) {
    this.stored = structuredClone(value);
  }

  send(text) {
    this.transport.send(text);
  }

  sendBinary(bytes) {
    this.transport.sendBinary(bytes);
  }

  get bufferedAmount() {
    return this.transport.bufferedAmount ?? 0;
  }

  notePing() {
    this.pinged = this.host.now();
  }

  keepaliveAt() {
    return this.pinged;
  }

  close(code, reason) {
    this.transport.close(code, reason);
  }

  destroy() {
    this.transport.destroy();
  }
}
