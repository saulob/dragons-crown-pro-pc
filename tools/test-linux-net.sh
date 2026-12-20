#!/usr/bin/env bash
# Compiles the shared online layer with the POSIX WebSocket and runs tests/net_tests.cpp on Linux: no CMake, no game
# code, no window. tools/test.ps1 runs it through WSL; it works on any Linux with a C++20 compiler (CC, CXX, or the
# one tools/_linux_build.sh finds) and the OpenSSL headers.
# Usage: tools/test-linux-net.sh [repository root [test group...]]
set -u
[[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project dcp --config test -- bash "$0" "$@"
root="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
shift $(($# > 0))
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cd "$root" || exit 2
. "$root/tools/_linux_build.sh"
linux_find_compilers || { echo "LINUX-NET|compiler|FAIL"; exit 1; }
ssl_cflags=$(pkg-config --cflags openssl 2>/dev/null) && ssl_libs=$(pkg-config --libs openssl 2>/dev/null) || { ssl_cflags= ssl_libs="-lssl -lcrypto"; }
echo "Compiler: $CXX ($("$CXX" --version | sed -n 1p))"

version="$(sed -n 's/^project(dragons_crown_pro_pc VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
sources="$(sed -n '/^add_library(dcp_net STATIC/,/)/p' CMakeLists.txt | grep -o 'src/net/[a-z_]*\.cpp' | grep -v websocket_win)"
sources="$sources src/net/websocket_posix.cpp"
[ -n "$version" ] && [ -n "$sources" ] || { echo "cannot read the dcp_net sources from CMakeLists.txt"; exit 2; }

pids=""
for file in $sources; do
    "$CXX" -std=c++20 -O1 -Wall -Wextra -DDCP_PORT_VERSION="\"$version\"" -Isrc $ssl_cflags -c "$file" -o "$work/$(basename "$file" .cpp).o" \
        2> "$work/$(basename "$file" .cpp).log" &
    pids="$pids $!"
done
failed=0
for pid in $pids; do wait "$pid" || failed=1; done
cat "$work"/*.log
[ "$failed" = 0 ] || { echo "LINUX-NET|compile|FAIL"; exit 1; }

for file in $(sed -n '/^add_executable(dcp-net-tests/,/)/p' CMakeLists.txt | grep -o 'src/[a-z_]*\.c'); do
    "$CC" -std=c11 -O1 -Wall -Wextra -Werror -Isrc -c "$file" -o "$work/$(basename "$file" .c).c.o" || { echo "LINUX-NET|compile|FAIL"; exit 1; }
done
"$CXX" -std=c++20 -O1 -Wall -Wextra -DDCP_SOURCE_DIR="\"$root\"" -Isrc $ssl_cflags -c tests/net_tests.cpp -o "$work/net_tests.o" 2> "$work/net_tests.log" \
    || { cat "$work/net_tests.log"; echo "LINUX-NET|compile|FAIL"; exit 1; }
cat "$work/net_tests.log"
"$CXX" "$work"/*.o -o "$work/net_tests" $ssl_libs -lpthread || { echo "LINUX-NET|link|FAIL"; exit 1; }
echo "LINUX-NET|compile|PASS"

cd "$work" && ./net_tests "$@"
status=$?
echo "LINUX-NET|run|$([ "$status" = 0 ] && echo PASS || echo FAIL)"
exit "$status"
