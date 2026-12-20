# The development lobby of a Linux test run: in memory, on a free loopback port, ended with the shell that started it.
# shellcheck shell=bash
dev_lobby_node=node dev_lobby_url='' dev_lobby_pid='' dev_lobby_log='' dev_lobby_error=''

dev_lobby_available() {
    command -v "$dev_lobby_node" >/dev/null && command -v curl >/dev/null &&
        "$dev_lobby_node" -e 'process.exit(process.versions.node.split(".").map(Number).reduce((a, n, i) => a || (n - [22, 13, 0][i]), 0) >= 0 ? 0 : 1)'
}

dev_lobby_free_port() {
    "$dev_lobby_node" -e 'const s = require("net").createServer().listen(0, "127.0.0.1", () => { console.log(s.address().port); s.close(); })'
}

# Only an answer with the process id of our own child counts: another program can hold the port.
dev_lobby_answers() {
    [[ $(curl -fs --max-time 2 "http://127.0.0.1:$1/" 2>/dev/null) == *"\"pid\":$dev_lobby_pid,"* ]]
}

# Sets dev_lobby_url, or dev_lobby_error and returns 1. $1 is the repository, $2 the seconds one start may take.
start_dev_lobby() {
    local root=$1 seconds=${2:-20} attempt port give_up
    dev_lobby_log=$(mktemp) || return 1
    trap stop_dev_lobby EXIT
    for attempt in 1 2 3; do
        port=$(dev_lobby_free_port)
        "$dev_lobby_node" --no-warnings "$root/server/lobby/local/server.js" --host 127.0.0.1 --port "$port" --db :memory: \
            --test-observed-address --exit-with-parent "$BASHPID" > "$dev_lobby_log" 2>&1 < /dev/null &
        dev_lobby_pid=$!
        give_up=$((SECONDS + seconds))
        while kill -0 "$dev_lobby_pid" 2>/dev/null && ((SECONDS < give_up)); do
            if dev_lobby_answers "$port"; then
                dev_lobby_url="ws://127.0.0.1:$port/"
                return 0
            fi
            sleep 0.1
        done
        dev_lobby_error="it did not answer on port $port: $(tail -n 3 "$dev_lobby_log" | tr '\n' ' ')"
        end_dev_lobby_process
    done
    stop_dev_lobby
    return 1
}

# The id is a child this shell has not waited for yet, so it can name no other process.
end_dev_lobby_process() {
    local pid=$dev_lobby_pid turn
    dev_lobby_pid=
    [[ -n $pid ]] || return 0
    kill "$pid" 2>/dev/null || true
    for turn in $(seq 1 50); do
        kill -0 "$pid" 2>/dev/null || break
        ((turn < 50)) || kill -KILL "$pid" 2>/dev/null || true
        sleep 0.1
    done
    wait "$pid" 2>/dev/null || true
}

stop_dev_lobby() {
    trap - EXIT
    end_dev_lobby_process
    [[ -z $dev_lobby_log ]] || rm -f -- "$dev_lobby_log"
    dev_lobby_log='' dev_lobby_url=''
}
