#!/usr/bin/env bash
# The development lobby a Linux test run starts (tools/_dev_lobby.sh) and the WSL relay (tools/lobby_wsl_relay.py): each one
# ends with its run, however that ends, and no other process is touched. Loopback and one temporary folder only. Without
# Node.js a small stand-in takes the server's place; the server's own side is in server/lobby/test/dev_lobby.test.js.
set -u
root=${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
[[ -f $root/tools/_dev_lobby.sh ]] || { echo "FAIL: $root/tools/_dev_lobby.sh is missing"; exit 2; }
command -v python3 >/dev/null && command -v curl >/dev/null || { echo 'BLOCKED: these tests need python3 and curl'; exit 3; }

work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-dev-lobby-tests-XXXXXX")
helpers=()
cleanup() {
    local pid
    for pid in "${helpers[@]}"; do kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; done
    case $work in "${TMPDIR:-/tmp}"/dcp-dev-lobby-tests-?*) [[ -d $work && ! -L $work ]] && rm -rf -- "$work" ;; esac
}
trap cleanup EXIT

failures=0 checks=0
check() {
    checks=$((checks + 1))
    if ! "$@"; then
        failures=$((failures + 1))
        echo "FAIL check $checks: $*"
    fi
}
contains() { grep -qF -- "$2" "$1"; }
gone() { local turn; for turn in $(seq 1 50); do kill -0 "$1" 2>/dev/null || return 0; sleep 0.1; done; return 1; }
unused() { python3 -c 'import socket,sys; sys.exit(socket.socket().connect_ex(("127.0.0.1", int(sys.argv[1]))) == 0)' "$1"; }
eventually() { local turn; for turn in $(seq 1 100); do "$@" && return 0; sleep 0.05; done; return 1; }
free() { eventually unused "$1"; }

cat > "$work/node" <<'PYTHON'
#!/usr/bin/env python3
import json, os, signal, socket, sys, time
from http.server import BaseHTTPRequestHandler, HTTPServer
if sys.argv[1] == '-e':
    if 'listen' in sys.argv[2]:
        s = socket.socket()
        s.bind(('127.0.0.1', 0))
        print(s.getsockname()[1])
    sys.exit(0)
how = os.environ.get('STANDIN', '')
if how == 'dies':
    sys.exit('the stand-in broke at startup')
if how == 'stubborn':
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
if how == 'silent':
    time.sleep(60)
class Health(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({'service': 'dcp-lobby (local)', 'pid': os.getpid(), 'sockets': 0}, separators=(',', ':')).encode()
        self.send_response(200)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *unused):
        pass
HTTPServer.allow_reuse_address = False
HTTPServer(('127.0.0.1', int(sys.argv[sys.argv.index('--port') + 1])), Health).serve_forever()
PYTHON
chmod +x "$work/node"

# Each case is its own shell, as build.sh is. It writes "<pid> <port>" once the lobby is up.
run_case() {
    local name=$1 body=$2
    printf 'set -euo pipefail\nroot=%q work=%q\n. "$root/tools/_dev_lobby.sh"\ndev_lobby_node=%q\nup() { port=${dev_lobby_url##*:}; echo "$dev_lobby_pid ${port%%/} $dev_lobby_log" > "$work/%s.up"; }\n%s\n' \
        "$root" "$work" "${node:-$work/node}" "$name" "$body" > "$work/$name.sh"
}
finish_case() { timeout 40 bash "$work/$1.sh" > "$work/$1.out" 2>&1; echo $? > "$work/$1.rc"; }
rc() { cat "$work/$1.rc"; }
field() { cut -d' ' -f"$2" < "$work/$1.up"; }
ended() {
    check gone "$(field "$1" 1)"
    check free "$(field "$1" 2)"
    check test ! -e "$(field "$1" 3)"
}

run_case normal 'start_dev_lobby "$root"; up; curl -fs "http://127.0.0.1:$port/" | grep -q dcp-lobby; stop_dev_lobby; ! kill -0 "$(cut -d" " -f1 < "$work/normal.up")" 2>/dev/null; echo done'
finish_case normal
check test "$(rc normal)" = 0
check contains "$work/normal.out" done
ended normal

run_case failure 'start_dev_lobby "$root"; up; (exit 9); echo never'
finish_case failure
check test "$(rc failure)" = 9
ended failure

for signal in TERM INT HUP; do
    run_case "on$signal" 'trap "exit 130" INT TERM HUP; echo $$ > "$work/shell"; start_dev_lobby "$root"; up; while :; do sleep 0.1; done'
    (trap - INT; exec timeout 40 python3 -c 'import os,signal,sys; signal.signal(signal.SIGINT, signal.SIG_DFL); os.execvp("bash", ["bash", sys.argv[1]])' "$work/on$signal.sh") > "$work/on$signal.out" 2>&1 &
    shell=$!
    check eventually test -s "$work/on$signal.up"
    kill -"$signal" "$(cat "$work/shell")"
    wait "$shell"; check test $? = 130
    ended "on$signal"
done

run_case broken 'export STANDIN=dies; start_dev_lobby "$root" || echo "refused: $dev_lobby_error"; echo "left=$dev_lobby_pid$dev_lobby_url$dev_lobby_log"'
finish_case broken
check contains "$work/broken.out" 'the stand-in broke at startup'
check contains "$work/broken.out" 'refused: it did not answer on port'
check grep -qx 'left=' "$work/broken.out"

run_case silent 'export STANDIN=silent; start_dev_lobby "$root" 1 || echo refused; jobs -r; echo "children=$(ps -o pid= --ppid $$ | grep -vc "$BASHPID\|ps\|grep" || true)"'
finish_case silent
check contains "$work/silent.out" refused
check test "$(grep -c Running "$work/silent.out")" = 0

run_case stubborn 'export STANDIN=stubborn; start_dev_lobby "$root"; up; stop_dev_lobby; echo stopped'
finish_case stubborn
check contains "$work/stubborn.out" stopped
ended stubborn

# Another program answers as a lobby on the port the run was given: it is neither used nor stopped.
busy=$(python3 "$work/node" -e listen)
python3 "$work/node" --port "$busy" &
outsider=$!
helpers+=("$outsider")
check eventually curl -fs -o "$work/outsider" "http://127.0.0.1:$busy/"
run_case busy "eval \"real_\$(declare -f dev_lobby_free_port)\"; dev_lobby_free_port() { [[ -e \$work/asked ]] && real_dev_lobby_free_port || { : > \"\$work/asked\"; echo $busy; }; }; start_dev_lobby \"\$root\"; up; stop_dev_lobby"
finish_case busy
check test "$(rc busy)" = 0
check test "$(field busy 2)" != "$busy"
check kill -0 "$outsider"
check contains "$work/outsider" "\"pid\":$outsider,"
ended busy

run_case first 'start_dev_lobby "$root"; up; while [[ ! -e $work/second.up ]]; do sleep 0.1; done; stop_dev_lobby'
run_case second 'start_dev_lobby "$root"; up; while [[ ! -e $work/first.rc ]]; do sleep 0.1; done; curl -fs "http://127.0.0.1:$port/" | grep -q "\"pid\":$dev_lobby_pid,"; echo kept'
finish_case second & second=$!
finish_case first
wait "$second"
check test "$(rc first)$(rc second)" = 00
check contains "$work/second.out" kept
check test "$(field first 2)" != "$(field second 2)"
ended first
ended second

if . "$root/tools/_dev_lobby.sh" && dev_lobby_available; then
    node=$(command -v node) run_case killed 'start_dev_lobby "$root"; up; kill -KILL $$'
    finish_case killed
    check gone "$(field killed 1)"
    check free "$(field killed 2)"
else
    echo 'A killed shell: not run, no Node.js here (server/lobby/test/dev_lobby.test.js runs it)'
fi

# The relay: one pipe pair each, ready on a port of its own.
relay() {
    mkfifo "$work/$1.in"
    timeout 30 python3 -B "$root/tools/lobby_wsl_relay.py" < "$work/$1.in" > "$work/$1.relay" 2> "$work/$1.err" 7>&- 8>&- &
    helpers+=("$!")
}
port_of() { grep -a -o -m1 'READY port=[0-9]*' "$work/$1.relay" | cut -d= -f2; }
relay one; one=$!; exec 7> "$work/one.in"
relay two; two=$!; exec 8> "$work/two.in"
check eventually contains "$work/one.relay" READY
check eventually contains "$work/two.relay" READY
one_port=$(port_of one) two_port=$(port_of two)
check test "$one_port" != "$two_port"
check python3 -c 'import socket,sys; s=socket.create_connection(("127.0.0.1", int(sys.argv[1]))); s.sendall(b"carried")' "$one_port"
check eventually contains "$work/one.relay" carried
exec 7>&-
check gone "$one"
wait "$one"; check test $? = 0
check free "$one_port"
check kill -0 "$two"
kill "$two"; wait "$two" 2>/dev/null
exec 8>&-
check gone "$two"
check free "$two_port"
relay three; three=$!; exec 7> "$work/three.in"
check eventually contains "$work/three.relay" READY
printf '\002\000\000\000\001\377\377\377\377' >&7
wait "$three"; check test $? = 3
exec 7>&-

echo "$checks checks, $failures failed"
((failures == 0))
