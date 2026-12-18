#!/usr/bin/env bash
# tools/_linux_build.sh with a fake cmake and compiler in an isolated temporary folder: trees of another toolchain are
# refused untouched, a failed configure is never taken for a good one, and every build.sh selector goes through it.
set -u
root=${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
unset UB_RUN_ID UB_WORK
work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-linux-tree-tests-XXXXXX") || exit 2
work=$(realpath -- "$work")
cleanup() { case $work in */dcp-linux-tree-tests-??????) rm -rf -- "$work" ;; esac; }
trap cleanup EXIT

failures=0 checks=0
check() {
    checks=$((checks + 1))
    "$@" || { failures=$((failures + 1)); echo "FAIL check $checks: $*"; }
}
refute() { ! "$@"; }

fake_tools() { # folder cmake_version clang_version
    mkdir -p "$1"
    cat > "$1/cmake" <<EOF
#!/usr/bin/env bash
self=\$(readlink -f -- "\$0")
[[ \$1 == --version ]] && { echo 'cmake version $2'; exit 0; }
while ((\$#)); do case \$1 in -B) dir=\$2; shift ;; -DCMAKE_BUILD_TYPE=*) type=\${1#*=} ;; esac; shift; done
echo run >> "$work/cmake-runs"
mkdir -p "\$dir/CMakeFiles/$2"
printf 'CMAKE_BUILD_TYPE:STRING=%s\nCMAKE_COMMAND:INTERNAL=%s\n' "\$type" "\$self" > "\$dir/CMakeCache.txt"
echo 'set(CMAKE_C_COMPILER_VERSION "$3")' > "\$dir/CMakeFiles/$2/CMakeCCompiler.cmake"
[[ -z \${FAKE_CMAKE_FAIL:-} ]] || exit 1
echo "  COMMAND = cd \$dir && \$self --regenerate-during-build -S. -B." > "\$dir/build.ninja"
EOF
    printf '#!/usr/bin/env bash\necho "Fake clang version %s (test)"\n' "$3" > "$1/clang"
    chmod +x "$1/cmake" "$1/clang"
}
fake_tools "$work/new" 3.31.8 20.1.8
fake_tools "$work/old" 3.28.3 18.1.3
fake_tools "$work/compiler" 3.31.8 21.0.0
ln -sf "$work/new/cmake" "$work/compiler/cmake"

with() { # tools command...
    local tools=$1
    shift
    PATH=$work/$tools:$PATH timeout 30 bash -c 'set -euo pipefail; . "$1"; shift; "$@"' _ "$root/tools/_linux_build.sh" "$@" \
        > "$work/out" 2>&1
}
configure() { with "$1" linux_configure "$root" "$2" "${3:-RelWithDebInfo}" clang clang++; }
runs() { if [[ -f $work/cmake-runs ]]; then wc -l < "$work/cmake-runs"; else echo 0; fi; }
snapshot() { (cd "$1" && find . -type f -exec sha256sum {} + | sort); }
says() { grep -qF -- "$1" "$work/out"; }

tree=$work/a/build/cmake/linux
check configure new "$tree"
check test "$(runs)" = 1
check configure new "$tree"
check test "$(runs)" = 1
check configure new "$tree" Release
check test "$(runs)" = 2

before=$(snapshot "$tree")
check refute configure old "$tree" Release
check says 'belongs to another toolchain'
check refute configure compiler "$tree" Release
check says 'it was configured with'
check test "$(snapshot "$tree")" = "$before"
check test "$(runs)" = 2

# The reported tree: the cache names this cmake after a failed configure, build.ninja still runs the old one.
stale=$work/b/build/cmake/linux
check configure old "$stale"
cp "$stale/build.ninja" "$work/old.ninja"
rm -f "$stale/.dcp_toolchain" "$stale/.dcp_configured"
check env FAKE_CMAKE_FAIL=1 PATH="$work/new:$PATH" bash -c '! cmake -B "$1" -DCMAKE_BUILD_TYPE=RelWithDebInfo' _ "$stale"
check cmp -s "$stale/build.ninja" "$work/old.ninja"
before=$(snapshot "$stale") count=$(runs)
check refute configure new "$stale"
check says "its build.ninja runs $work/old/cmake"
check refute with new linux_require_tree "$stale" clang
check test "$(snapshot "$stale")" = "$before"
check test "$(runs)" = "$count"

# A configure that fails is repeated, also when an earlier build.ninja is there.
retry=$work/c/build/cmake/linux
check configure new "$retry"
export FAKE_CMAKE_FAIL=1
check refute configure new "$retry" Release
unset FAKE_CMAKE_FAIL
count=$(runs)
check configure new "$retry" Release
check test "$(runs)" = $((count + 1))

# A tree from before the stamps is adopted only with the same CMake and compiler.
rm -f "$retry/.dcp_toolchain" "$retry/.dcp_configured"
check refute configure compiler "$retry" Release
check configure new "$retry" Release

place() { env "${@:2}" bash -c '. "$1"; linux_build_dir "$2"' _ "$root/tools/_linux_build.sh" "$1"; }
check test "$(place "$work/repo")" = "$work/repo/build/cmake/linux"
check test "$(place "$work/repo" UB_RUN_ID=1 UB_WORK="$work/ub")" = "$work/ub/build/cmake/linux-checkout"
check test "$(place "$work/ub" UB_RUN_ID=1 UB_WORK="$work/ub")" = "$work/ub/build/cmake/linux"

mkdir -p "$work/keep"
check refute with new linux_clean_tree "$work/keep"
check test -d "$work/keep"
check with new linux_clean_tree "$stale"
check test ! -e "$stale"
check test -d "$work/b/build/cmake"

# No ninja run in build.sh comes before the tree was checked.
check awk '/^ *#/ { next } /linux_(configure|require_tree) "/ { ok = 1 } /(^|[ ;(])ninja -C/ && !ok { exit 1 }' \
    <(sed '/^run_recomplauncher_tests() {/,/^}/d' "$root/tools/build.sh")
check refute grep -qE 'build_dir=.*build/cmake/linux' "$root/tools/build.sh" "$root/tools/test-linux-launcher.sh"

echo "Linux build tree tests: $checks checks, $failures failed"
((failures == 0))
