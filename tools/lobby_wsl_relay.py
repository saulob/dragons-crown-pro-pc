#!/usr/bin/env python3
"""Linux side of the development lobby bridge: a loopback listener whose connections travel over stdin/stdout.

tools/lobby_wsl_bridge.js starts it through wsl.exe and carries every connection to the development lobby on Windows.
Frames: type (1 byte), connection (4 bytes), length (4 bytes), payload; types 1 open, 2 data, 3 close.
"""
import os
import selectors
import socket
import struct
import sys
import time

OPEN, DATA, CLOSE = 1, 2, 3
HEADER = struct.Struct(">BII")
MAX_PAYLOAD = 1 << 20
MAX_CONNECTIONS = 16
LIFETIME_SECONDS = 9 * 60 * 60


def write_all(data):
    view = memoryview(data)
    while view:
        view = view[os.write(1, view):]


def send(kind, connection, payload=b""):
    write_all(HEADER.pack(kind, connection, len(payload)) + payload)


def main():
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.bind(("127.0.0.1", 0))
    listener.listen(MAX_CONNECTIONS)
    listener.setblocking(False)
    write_all(("DCP-RELAY-READY port=%d\n" % listener.getsockname()[1]).encode())

    selector = selectors.DefaultSelector()
    selector.register(listener, selectors.EVENT_READ, "listen")
    selector.register(0, selectors.EVENT_READ, "bridge")
    sockets = {}
    inbound = b""
    next_id = 1
    deadline = time.monotonic() + LIFETIME_SECONDS

    def drop(connection, notify):
        sock = sockets.pop(connection, None)
        if sock is None:
            return
        selector.unregister(sock)
        sock.close()
        if notify:
            send(CLOSE, connection)

    while time.monotonic() < deadline:
        for key, _ in selector.select(timeout=1.0):
            if key.data == "listen":
                client, _address = listener.accept()
                if len(sockets) >= MAX_CONNECTIONS:
                    client.close()
                    continue
                client.settimeout(10)
                connection, next_id = next_id, next_id + 1
                sockets[connection] = client
                selector.register(client, selectors.EVENT_READ, connection)
                send(OPEN, connection)
            elif key.data == "bridge":
                chunk = os.read(0, 65536)
                if not chunk:
                    return 0
                inbound += chunk
                while len(inbound) >= HEADER.size:
                    kind, connection, size = HEADER.unpack_from(inbound)
                    if size > MAX_PAYLOAD:
                        return 3
                    if len(inbound) < HEADER.size + size:
                        break
                    payload = inbound[HEADER.size:HEADER.size + size]
                    inbound = inbound[HEADER.size + size:]
                    sock = sockets.get(connection)
                    if sock is None:
                        continue
                    if kind == DATA:
                        try:
                            sock.sendall(payload)
                        except OSError:
                            drop(connection, True)
                    elif kind == CLOSE:
                        drop(connection, False)
            else:
                connection = key.data
                try:
                    data = key.fileobj.recv(65536)
                except OSError:
                    data = b""
                if not data:
                    drop(connection, True)
                    continue
                for start in range(0, len(data), MAX_PAYLOAD):
                    send(DATA, connection, data[start:start + MAX_PAYLOAD])
    return 2


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (BrokenPipeError, KeyboardInterrupt):
        sys.exit(0)
