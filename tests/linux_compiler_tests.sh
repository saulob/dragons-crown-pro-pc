#!/usr/bin/env bash
# The compiler the Linux scripts use, with fake compilers on a PATH of their own: nothing is compiled. tools/test-linux-net.sh
# and tools/test-linux-launcher.sh run whole on a system that has only clang, and say so on one that has no compiler.
set -u
root=${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
unset CC CXX CMAKE_C_COMPILER CMAKE_CXX_COMPILER
work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-linux-compiler-tests-XXXXXX") || exit 2
work=$(realpath -- "$work")
cleanup() { case $work in */dcp-linux-compiler-tests-??????) rm -rf -- "$work" ;; esac; }
trap cleanup EXIT

failures=0 checks=0
check() {
    checks=$((checks + 1))
    "$@" || { failures=$((failures + 1)); echo "FAIL check $checks: $*"; sed 's/^/    /' "$work/out" 2>/dev/null | tail -n 12; }
}
refute() { ! "$@"; }
says() { grep -qF -- "$1" "$work/out"; }

system=$work/system
mkdir "$system"
for tool in bash sh env sed grep cat rm mktemp basename dirname touch nproc wc find realpath readlink sort head tail chmod; do
    ln -s "$(command -v "$tool")" "$system/$tool"
done

# A compiler that accepts the named standards, records its calls and "links" a program that passes.
compiler() { # folder name standards...
    local folder=$1 name=$2
    shift 2
    mkdir -p "$work/$folder"
    cat > "$work/$folder/$name" <<SCRIPT
#!/usr/bin/env bash
echo "$folder/$name \$*" >> "$work/calls"
[[ \$1 == --version ]] && { echo "Fake $folder/$name 20.1"; exit 0; }
standard= output= object=0
for argument; do
    [[ \$argument == -std=* ]] && standard=\${argument#-std=}
    [[ \$argument == -c ]] && object=1
done
while ((\$#)); do [[ \$1 == -o ]] && output=\$2; shift; done
[[ -z \$standard || " $* " == *" \$standard "* ]] || { echo "unknown standard \$standard" >&2; exit 1; }
[[ -n \$output ]] || exit 0
if ((object)); then : > "\$output"; else printf '#!/usr/bin/env bash\necho fake tests ran\n' > "\$output"; chmod +x "\$output"; fi
SCRIPT
    chmod +x "$work/$folder/$name"
}
mkdir "$work/openssl"
printf '#!/usr/bin/env bash\n[[ $1 == --cflags ]] && echo -I/fake/openssl/include || echo -L/fake/openssl/lib -lssl -lcrypto\n' > "$work/openssl/pkg-config"
chmod +x "$work/openssl/pkg-config"
compiler clang clang c11
compiler clang clang++ c++20
compiler gnu gcc c11
compiler gnu g++ c++20
compiler old gcc c11
compiler old g++ c++17
compiler versioned clang-20 c11
compiler versioned clang++-20 c++20

run() { # folders variables... -- command...
    local path=$system folder
    for folder in $1; do path=$work/$folder:$path; done
    shift
    local variables=()
    while [[ $1 != -- ]]; do variables+=("$1"); shift; done
    shift
    : > "$work/calls"
    timeout 60 env -i PATH="$path" HOME="$work" TMPDIR="$work" UB_RUN_ID=test "${variables[@]}" "$@" > "$work/out" 2>&1
}
find_compilers() { run "$@" -- bash -c '. "$1"; linux_find_compilers && echo "CC=$CC CXX=$CXX"' _ "$root/tools/_linux_build.sh"; }

check find_compilers clang
check says 'CC=clang CXX=clang++'
check find_compilers gnu
check says 'CC=gcc CXX=g++'
check find_compilers 'gnu clang'
check says 'CC=clang CXX=clang++'
check find_compilers 'old clang'
check says 'CC=clang CXX=clang++'
check find_compilers 'gnu clang' CXX=g++
check says 'CC=gcc CXX=g++'
check find_compilers 'gnu clang' CC=gcc
check says 'CC=gcc CXX=g++'
check find_compilers 'versioned gnu' CXX=clang++-20
check says 'CC=clang-20 CXX=clang++-20'
check find_compilers gnu CMAKE_C_COMPILER="$work/versioned/clang-20" CMAKE_CXX_COMPILER="$work/versioned/clang++-20"
check says "CC=$work/versioned/clang-20 CXX=$work/versioned/clang++-20"

check refute find_compilers ''
check says 'no C11 and C++20 compiler here: tried CC=clang, gcc and CXX=clang++, g++'
check refute find_compilers old
check refute find_compilers clang CXX=g++-14
check says 'CXX=g++-14'

net=(bash "$root/tools/test-linux-net.sh" "$root")
launcher=(bash "$root/tools/test-linux-launcher.sh" "$root")
check run clang -- "${net[@]}"
check says 'LINUX-NET|compile|PASS'
check says 'LINUX-NET|run|PASS'
check says 'Compiler: clang++ (Fake clang/clang++ 20.1)'
check grep -q '^clang/clang++ .*src/net/websocket_posix\.cpp' "$work/calls"
check grep -q '^clang/clang .*src/early_story_online\.c' "$work/calls"
check grep -q '^clang/clang++ .*-lssl -lcrypto -lpthread' "$work/calls"
check run 'clang openssl' -- "${net[@]}"
check grep -q '^clang/clang++ .*-I/fake/openssl/include .*websocket_posix\.cpp' "$work/calls"
check grep -q '^clang/clang++ .*-L/fake/openssl/lib -lssl -lcrypto -lpthread' "$work/calls"
check run clang -- "${launcher[@]}"
check says 'LINUX-LAUNCHER|syntax|PASS'
check says 'GROUP|launcher-parity-linux|PASS'
check run 'clang gnu' CXX=g++ -- "${net[@]}"
check refute grep -q '^clang/' "$work/calls"
check refute run '' -- "${net[@]}"
check says 'LINUX-NET|compiler|FAIL'
check says 'no C11 and C++20 compiler here'
check refute run '' -- "${launcher[@]}"
check says 'GROUP|launcher-parity-linux|FAIL'
check refute says 'command not found'

echo "Linux compiler tests: $checks checks, $failures failed"
((failures == 0))
