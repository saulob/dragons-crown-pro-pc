// Windows side of the development lobby bridge: lets a Linux test program inside WSL reach the loopback lobby that
// tools/test.ps1 started, without opening any Windows port. wsl.exe carries the relay's stdin and stdout.
// Usage: node lobby_wsl_bridge.js --lobby-port N --distro NAME --script /wsl/path/lobby_wsl_relay.py
//        node lobby_wsl_bridge.js --lobby-port N --program PATH --script FILE   (tests: a relay without WSL)
// With --parent PID it ends with that process, which started it; the relay ends when its stdin closes.
'use strict';
const net = require('node:net');
const { spawn } = require('node:child_process');

const OPEN = 1, DATA = 2, CLOSE = 3;
const HEADER_SIZE = 9;
const READY = /DCP-RELAY-READY port=(\d+)\r?\n/;

function option(name) {
    const at = process.argv.indexOf(`--${name}`);
    return at >= 0 ? process.argv[at + 1] : '';
}

const lobbyPort = Number(option('lobby-port'));
const distro = option('distro');
const relayPath = option('script');
const program = option('program');
if (!Number.isInteger(lobbyPort) || lobbyPort < 1 || lobbyPort > 65535 || !(distro || program) || !relayPath) {
    console.error('usage: lobby_wsl_bridge.js --lobby-port N --distro NAME --script PATH');
    process.exit(64);
}

const [command, parameters] = program ? [program, [relayPath]] : ['wsl.exe', ['-d', distro, '--exec', 'python3', '-B', relayPath]];
const child = spawn(command, parameters, { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
child.stderr.on('data', (chunk) => process.stderr.write(chunk));
child.stdin.on('error', () => {});
child.on('error', (error) => {
    console.error(`the relay could not start: ${error.message}`);
    process.exit(1);
});
if (option('parent')) {
    import('../server/lobby/local/parent.js').then(({ exitWithParent }) => exitWithParent(Number(option('parent')), () => {
        child.kill();
        process.exit(0);
    }));
}

const sockets = new Map();
let pending = Buffer.alloc(0);
let ready = false;

function frame(kind, connection, payload = Buffer.alloc(0)) {
    const header = Buffer.alloc(HEADER_SIZE);
    header.writeUInt8(kind, 0);
    header.writeUInt32BE(connection, 1);
    header.writeUInt32BE(payload.length, 5);
    child.stdin.write(Buffer.concat([header, payload]));
}

function open(connection) {
    const socket = net.connect({ host: '127.0.0.1', port: lobbyPort });
    sockets.set(connection, socket);
    socket.on('data', (data) => {
        for (let at = 0; at < data.length; at += 1 << 20) frame(DATA, connection, data.subarray(at, at + (1 << 20)));
    });
    const finish = () => {
        if (sockets.get(connection) !== socket) return;
        sockets.delete(connection);
        frame(CLOSE, connection);
    };
    socket.on('close', finish);
    socket.on('error', () => socket.destroy());
}

function handle(kind, connection, payload) {
    if (kind === OPEN) return open(connection);
    const socket = sockets.get(connection);
    if (!socket) return;
    if (kind === DATA) socket.write(payload);
    else if (kind === CLOSE) {
        sockets.delete(connection);
        socket.destroy();
    }
}

child.stdout.on('data', (chunk) => {
    pending = Buffer.concat([pending, chunk]);
    if (!ready) {
        const match = READY.exec(pending.toString('latin1'));
        if (!match) return;
        ready = true;
        pending = pending.subarray(match.index + match[0].length);
        console.log(`READY port=${match[1]}`);
    }
    while (pending.length >= HEADER_SIZE) {
        const size = pending.readUInt32BE(5);
        if (pending.length < HEADER_SIZE + size) break;
        handle(pending.readUInt8(0), pending.readUInt32BE(1), pending.subarray(HEADER_SIZE, HEADER_SIZE + size));
        pending = pending.subarray(HEADER_SIZE + size);
    }
});

child.on('exit', (code) => {
    for (const socket of sockets.values()) socket.destroy();
    process.exit(code ?? 1);
});
setTimeout(() => {
    child.kill();
    process.exit(2);
}, (option('parent') ? 9 * 60 : 25) * 60 * 1000).unref();
