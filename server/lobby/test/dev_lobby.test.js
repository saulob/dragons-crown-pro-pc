// The development lobby and the WSL bridge as the processes tools/test.ps1 and tools/build.sh start: loopback only, in
// memory, ended with the run that started them, and never at the cost of another process.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { connect, createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { after, test } from 'node:test';

const SERVER = join(import.meta.dirname, '../local/server.js');
const BRIDGE = join(import.meta.dirname, '../../../tools/lobby_wsl_bridge.js');
const LIMIT = { timeout: 30000 };
const started = new Set();
const folder = mkdtempSync(join(tmpdir(), 'dcp-dev-lobby-test-'));

after(() => {
  for (const child of started) child.kill('SIGKILL');
  rmSync(folder, { recursive: true, force: true });
});

function run(args) {
  const child = spawn(process.execPath, ['--no-warnings', ...args], { stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
  child.text = '';
  child.ended = once(child, 'exit').then(([code]) => {
    started.delete(child);
    return code;
  });
  child.stdout.on('data', (data) => { child.text += data; });
  child.stderr.on('data', (data) => { child.text += data; });
  started.add(child);
  return child;
}

async function until(done, what) {
  for (const give_up = Date.now() + 15000; Date.now() < give_up;) {
    const value = await done();
    if (value) return value;
    await new Promise((next) => { setTimeout(next, 25); });
  }
  throw new Error(`timed out: ${what}`);
}

const health = (port) => fetch(`http://127.0.0.1:${port}/`).then((answer) => answer.json()).catch(() => null);
const alive = (pid) => {
  try {
    process.kill(pid, 0);
    return true;
  } catch {
    return false;
  }
};
const released = (port) => new Promise((done) => {
  const probe = createServer();
  probe.once('error', () => done(false));
  probe.listen(port, '127.0.0.1', () => probe.close(() => done(true)));
});

async function lobby(...options) {
  const child = run([SERVER, '--host', '127.0.0.1', '--port', '0', '--db', ':memory:', ...options]);
  const port = Number((await until(() => /ws:\/\/127\.0\.0\.1:(\d+)\//.exec(child.text), `lobby: ${child.text}`))[1]);
  assert.equal((await health(port)).pid, child.pid);
  return { child, port };
}

test('a stopped lobby releases its port and leaves another lobby alone', LIMIT, async () => {
  const [first, second] = await Promise.all([lobby(), lobby()]);
  assert.notEqual(first.port, second.port);
  first.child.kill();
  await first.child.ended;
  assert.equal(await health(first.port), null);
  await until(() => released(first.port), 'the port to be free');
  assert.equal((await health(second.port)).pid, second.child.pid);
  second.child.kill();
  await second.child.ended;
});

test('a lobby cannot take a port in use, and says whose answer it is', LIMIT, async () => {
  const owner = await lobby();
  const late = run([SERVER, '--host', '127.0.0.1', '--port', String(owner.port), '--db', ':memory:']);
  assert.notEqual(await late.ended, 0);
  assert.match(late.text, /EADDRINUSE/);
  assert.equal((await health(owner.port)).pid, owner.child.pid);
  owner.child.kill();
  await owner.child.ended;
});

// A run that is killed cannot clean up: what it started notices.
const PARENT = `
const { spawn } = require('node:child_process');
const child = spawn(process.execPath, JSON.parse(process.argv[1]).map((arg) => arg === '@parent' ? String(process.pid) : arg),
                    { stdio: ['ignore', 'inherit', 'inherit'], windowsHide: true, detached: true });
console.log('child=' + child.pid + ';');
setInterval(() => {}, 1000);
`;
const parentOf = (args) => run(['-e', PARENT, JSON.stringify(['--no-warnings', ...args])]);

test('a lobby ends when the run that started it is killed', LIMIT, async () => {
  const parent = parentOf([SERVER, '--host', '127.0.0.1', '--port', '0', '--exit-with-parent', '@parent']);
  const port = Number((await until(() => /ws:\/\/127\.0\.0\.1:(\d+)\//.exec(parent.text), 'lobby'))[1]);
  const pid = Number(/child=(\d+);/.exec(parent.text)[1]);
  assert.equal((await health(port)).pid, pid);
  parent.kill('SIGKILL');
  await parent.ended;
  await until(() => !alive(pid), 'the orphaned lobby to end');
  await until(() => released(port), 'the port to be free');
});

// What tools/lobby_wsl_relay.py does over its stdin and stdout, for one connection.
const RELAY = join(folder, 'relay.cjs');
writeFileSync(RELAY, `
const net = require('node:net');
const frame = (kind, data = Buffer.alloc(0)) => {
  const header = Buffer.alloc(9);
  header.writeUInt8(kind, 0);
  header.writeUInt32BE(1, 1);
  header.writeUInt32BE(data.length, 5);
  process.stdout.write(Buffer.concat([header, data]));
};
if (process.env.DCP_RELAY_FAILS) process.exit(7);
let client = null, rest = Buffer.alloc(0);
net.createServer((socket) => {
  client = socket;
  frame(1);
  socket.on('data', (data) => frame(2, data));
  socket.on('error', () => {});
}).listen(0, '127.0.0.1', function () { process.stdout.write('DCP-RELAY-READY port=' + this.address().port + '\\n'); });
process.stdin.on('data', (data) => {
  rest = Buffer.concat([rest, data]);
  while (rest.length >= 9 && rest.length >= 9 + rest.readUInt32BE(5)) {
    const end = 9 + rest.readUInt32BE(5);
    if (rest.readUInt8(0) === 2) client.write(rest.subarray(9, end));
    else client.end();
    rest = rest.subarray(end);
  }
});
process.stdin.on('end', () => process.exit(0));
`);
const bridge = (port, ...more) => [BRIDGE, '--lobby-port', String(port), '--program', process.execPath, '--script', RELAY, ...more];
const ready = async (child) => Number((await until(() => /READY port=(\d+)/.exec(child.text), `bridge: ${child.text}`))[1]);

test('the bridge carries a connection, survives the lobby and ends with its own relay', LIMIT, async () => {
  const { child, port } = await lobby();
  const carrier = run(bridge(port));
  const linux = await ready(carrier);
  assert.equal((await health(linux)).pid, child.pid);
  child.kill();
  await child.ended;
  const lost = connect({ host: '127.0.0.1', port: linux });
  lost.resume();
  await once(lost, 'close');
  assert.equal(carrier.exitCode, null);
  carrier.kill();
  await carrier.ended;
  await until(() => released(linux), 'the relay to end with the bridge');
});

test('the bridge reports a relay that does not start', LIMIT, async () => {
  process.env.DCP_RELAY_FAILS = '1';
  const failing = run(bridge(1));
  delete process.env.DCP_RELAY_FAILS;
  assert.equal(await failing.ended, 7);
  assert.doesNotMatch(failing.text, /READY/);
  const missing = run([BRIDGE, '--lobby-port', '1', '--program', join(folder, 'no such program'), '--script', RELAY]);
  assert.equal(await missing.ended, 1);
  assert.match(missing.text, /could not start/);
});

test('the bridge and its relay end when the run that started them is killed', LIMIT, async () => {
  const { child, port } = await lobby();
  const parent = parentOf(bridge(port, '--parent', '@parent'));
  const linux = await ready(parent);
  const pid = Number(/child=(\d+);/.exec(parent.text)[1]);
  parent.kill('SIGKILL');
  await parent.ended;
  await until(() => !alive(pid), 'the orphaned bridge to end');
  await until(() => released(linux), 'the orphaned relay to end');
  assert.equal((await health(port)).pid, child.pid);
  child.kill();
  await child.ended;
});
