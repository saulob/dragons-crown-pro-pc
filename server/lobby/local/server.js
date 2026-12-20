#!/usr/bin/env node
// Development lobby: the Worker's lobby (src/lobby.js) over node:http and node:sqlite, without Cloudflare.
//   node server/lobby/local/server.js [--host 127.0.0.1] [--port 8790] [--db <file>|:memory:] [--verbose]
//                                     [--seed-friends <identity.ini> --seed-friends <identity.ini>] [--test-observed-address]
//                                     [--clean-online-required] [--exit-with-parent <pid>]
// Clients use ws://<host>:<port>/. Loopback clients are exempt from the per-address limits. With a --db file, accounts,
// friend codes and friends survive restarts; rooms never do. With --test-observed-address a loopback client may connect to
// /?observed=<address> and be treated as coming from it, which is how the tests stand in for a public network.
import { readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';

import { INCIDENT } from '../src/incidents.js';
import { Lobby, PROTOCOL } from '../src/lobby.js';
import { STATS_PATH, statsHandler } from '../src/stats.js';
import { LocalConn, LocalHost, sqliteStore } from './host.js';
import { exitWithParent } from './parent.js';
import { upgrade } from './ws.js';

const CLOSE_WAIT_MS = 1000;

// What a log line may show of a client message: never the secret.
function describe(text) {
  try {
    const msg = JSON.parse(text);
    if (msg && typeof msg === 'object') {
      if ('secret' in msg) msg.secret = '<hidden>';
      if ('receipt' in msg) msg.receipt = '<hidden>';
      if (Array.isArray(msg.reports)) msg.reports = `<${msg.reports.length} reports>`;
      if (msg.report) msg.report = '<hidden>';
      if (typeof msg.log_text === 'string') msg.log_text = `<${msg.log_text.length} chars>`;
      if (typeof msg.description === 'string') msg.description = `<${msg.description.length} chars>`;
      return JSON.stringify(msg).slice(0, 300);
    }
  } catch {
    // Not JSON: shown as is below.
  }
  return text.slice(0, 120);
}

// A client's online_identity.ini (src/net/identity.cpp): account and secret.
export function readIdentity(file, name) {
  const lines = readFileSync(file, 'utf8').split(/\r?\n/);
  const values = Object.fromEntries(lines.map((line) => line.split('=')).filter((kv) => kv.length === 2));
  if (!/^[1-9][0-9]{0,19}$/.test(values.account ?? '') || !/^[0-9a-f]{64}$/.test(values.secret ?? '')) {
    throw new Error(`${file} is not an online identity`);
  }
  return { account: values.account, secret: values.secret, name };
}

export function startLobbyServer({ host: address = '127.0.0.1', port = 8790, db = ':memory:', verbose = false,
  seedFriends = [], testObservedAddress = false, cleanOnlineRequired = false, log = () => {} } = {}) {
  const host = new LocalHost(sqliteStore(db), { log });
  const lobby = new Lobby(host, { local: true, cleanOnlineRequired });
  host.onAlarm = () => lobby.alarm();
  const ghosts = lobby.clearRooms();
  if (seedFriends.length === 2) {
    lobby.seedFriends(seedFriends[0], seedFriends[1]);
    log('Lobby: test friends seeded');
  }
  if (db !== ':memory:') {
    const stats = lobby.stats();
    log(`Lobby: persistent test state ${db}`);
    log(`Lobby: loaded ${stats.accounts} accounts, ${stats.friendships} friendships, ${stats.requests} pending requests` +
      (ghosts ? `; ${ghosts} rooms of the previous run removed` : ''));
  }

  const stats = statsHandler();
  const server = createServer((req, res) => {
    if (new URL(req.url, 'http://lobby').pathname === STATS_PATH) {
      stats(new Request('http://lobby/stats', { method: req.method }), async () => lobby.showcase()).then(async (answer) => {
        res.writeHead(answer.status, Object.fromEntries(answer.headers));
        res.end(req.method === 'HEAD' ? undefined : await answer.text());
      });
      return;
    }
    res.setHeader('Content-Type', 'application/json');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.end(JSON.stringify({ service: 'dcp-lobby (local)', proto: PROTOCOL, pid: process.pid, sockets: host.conns.size }));
  });

  let stopping = null;
  let drained = () => {};

  server.on('upgrade', (req, socket) => {
    if (stopping) {
      socket.destroy();
      return;
    }
    const remote = req.socket.remoteAddress?.replace(/^::ffff:/, '') ?? '';
    const observed = testObservedAddress && remote === '127.0.0.1' ? new URL(req.url, 'ws://lobby').searchParams.get('observed') : null;
    const ip = observed ?? remote;
    const first = lobby.admit(ip);
    if (!first) {
      socket.end('HTTP/1.1 429 Too Many Requests\r\nConnection: close\r\n\r\n');
      return;
    }
    let conn = null;
    const transport = upgrade(req, socket, {
      maxMessage: INCIDENT.frameChars,
      onText(text) {
        if (text === 'ping') {
          conn.notePing();
          return transport.send('pong');
        }
        if (verbose) log(`<- ${first.cid} ${describe(text)}`);
        lobby.message(conn, text);
      },
      onBinary(bytes) {
        lobby.binary(conn, new Uint8Array(bytes));
      },
      onClose() {
        if (!conn) return;
        try {
          lobby.closed(conn);
        } finally {
          host.conns.delete(conn);
          if (!host.conns.size) drained();
        }
        log(`socket ${first.cid} closed (${host.conns.size} open)`);
      },
    });
    if (!transport) {
      socket.end('HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n');
      return;
    }
    const send = transport.send;
    transport.send = (text) => {
      if (verbose) log(`-> ${first.cid} ${describe(text)}`);
      send(text);
    };
    conn = new LocalConn(host, transport);
    conn.setAttachment(first);
    host.conns.add(conn);
    log(`socket ${first.cid} from ${ip} (${host.conns.size} open)`);
  });

  // Every socket reports its end to the lobby, which writes it down: the database goes last.
  async function stop() {
    host.stopAlarm();
    const refused = new Promise((done) => server.close(done));
    if (host.conns.size) {
      const gone = new Promise((done) => { drained = done; });
      const late = setTimeout(() => host.conns.forEach((conn) => conn.destroy()), CLOSE_WAIT_MS);
      for (const conn of host.conns) conn.close(1001, 'server stopping');
      server.closeAllConnections();
      await gone;
      clearTimeout(late);
    }
    server.closeAllConnections();
    await refused;
    host.sql.close();
  }

  return new Promise((resolve) => {
    server.listen(port, address, () => {
      resolve({
        port: server.address().port,
        lobby,
        host,
        close: () => (stopping ??= stop()),
      });
    });
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { values } = parseArgs({
    options: {
      host: { type: 'string', default: '127.0.0.1' },
      port: { type: 'string', default: '8790' },
      db: { type: 'string', default: ':memory:' },
      verbose: { type: 'boolean', default: false },
      'seed-friends': { type: 'string', multiple: true, default: [] },
      'test-observed-address': { type: 'boolean', default: false },
      'clean-online-required': { type: 'boolean', default: false },
      'exit-with-parent': { type: 'string', default: '' },
    },
  });
  if (values['exit-with-parent']) exitWithParent(Number(values['exit-with-parent']), () => process.exit(0));
  const seeds = values['seed-friends'];
  if (seeds.length !== 0 && seeds.length !== 2) throw new Error('--seed-friends takes two identity files');
  const stamp = () => new Date().toISOString().slice(11, 23);
  const log = (text) => console.log(`${stamp()} ${text}`);
  const started = await startLobbyServer({ host: values.host, port: Number(values.port), db: values.db,
    verbose: values.verbose, testObservedAddress: values['test-observed-address'],
    cleanOnlineRequired: values['clean-online-required'], seedFriends: seeds.map((file, i) => readIdentity(file, `Client${'AB'[i]}`)), log });
  log(`dcp lobby on ws://${values.host}:${started.port}/ (database ${values.db}); Ctrl+C stops it`);
}
