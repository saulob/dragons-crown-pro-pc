#!/usr/bin/env bash
# tools/build.sh's own test-run functions (run_test, finish_tests, stop_editor), cut out of the script and run with synthetic
# commands in an isolated temporary folder: a failing group does not hide the groups after it, the run still fails and names
# it, and an editor run stopped early shows its output and says it did not finish. Nothing is built; no test binary is used.
set -u
root=${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
script=$root/tools/build.sh
[[ -f $script ]] || { echo "FAIL: $script is missing"; exit 2; }

work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-build-sh-tests-XXXXXX")
cleanup() {
    case $work in "${TMPDIR:-/tmp}"/dcp-build-sh-tests-?*) rm -rf -- "$work" ;; esac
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
lacks() { ! grep -qF -- "$2" "$1"; }

functions=$work/functions.sh
{
    echo "step() { printf '\\n==> %s\\n' \"\$*\"; }"
    echo 'now_ms() { echo 0; }'
    awk '/^keep_going=0$/ { on = 1 } on { print } on && /^finish_tests\(\) \{/ { in_finish = 1 } in_finish && /^\}$/ { exit }' "$script"
    awk '/^stop_editor\(\) \{/ { on = 1 } on { print } on && /^\}$/ { exit }' "$script"
} > "$functions"
check grep -q '^run_test()' "$functions"
check grep -q '^finish_tests()' "$functions"
check grep -q '^stop_editor()' "$functions"

run_case() {
    local name=$1 body=$2
    printf 'set -euo pipefail\neditor_pid= editor_log=\n. %q\n%s\n' "$functions" "$body" > "$work/$name.sh"
    timeout 30 bash "$work/$name.sh" > "$work/$name.out" 2> "$work/$name.err"
    echo $? > "$work/$name.rc"
}
rc() { cat "$work/$1.rc"; }

# A failing group among passing ones with keep_going: every group runs, the failure is named, the run exits 1 at the end.
run_case keep 'keep_going=1
run_test "first" bash -c "echo first-ran"
run_test "broken" bash -c "echo broken-output; exit 7"
run_test "last" bash -c "echo last-ran"
echo reached-the-summary
finish_tests
echo never-printed'
check test "$(rc keep)" = 1
check contains "$work/keep.out" first-ran
check contains "$work/keep.out" broken-output
check contains "$work/keep.out" last-ran
check contains "$work/keep.out" reached-the-summary
check lacks "$work/keep.out" never-printed
check contains "$work/keep.out" 'LINUX-STEP|bash|FAIL|exit=7|'
check contains "$work/keep.err" 'LINUX-GATE|FAIL|1 test group(s) failed'
check contains "$work/keep.err" 'bash (exit code 7)'

# Two failures are both named.
run_case two 'keep_going=1
run_test "" bash -c "exit 3"
run_test "" bash -c "exit 4"
finish_tests'
check test "$(rc two)" = 1
check contains "$work/two.err" '2 test group(s) failed'
check contains "$work/two.err" '(exit code 3)'
check contains "$work/two.err" '(exit code 4)'

# Without keep_going (the single-purpose modes) the first failure still ends the run with its own exit code.
run_case stop 'run_test "broken" bash -c "exit 9"
echo never-printed'
check test "$(rc stop)" = 9
check lacks "$work/stop.out" never-printed
check contains "$work/stop.out" 'LINUX-STEP|bash|FAIL|exit=9|'

# Everything passing: no failure line, exit 0, and the step lines of every group.
run_case pass 'keep_going=1
run_test "one" bash -c "true"
run_test "two" bash -c "true"
finish_tests'
check test "$(rc pass)" = 0
check test "$(grep -c '^LINUX-STEP|bash|ms=' "$work/pass.out")" = 2
check lacks "$work/pass.out" '|FAIL|'
check test ! -s "$work/pass.err"

# A failing command that is not a program (a shell function, as the Android suites are) is recorded the same way.
run_case function 'keep_going=1
broken_function() { echo inside-function; return 5; }
run_test "function" broken_function
run_test "after" bash -c "echo after-ran"
finish_tests'
check test "$(rc function)" = 1
check contains "$work/function.out" after-ran
check contains "$work/function.err" 'broken_function (exit code 5)'

# A failed group's output is kept for reading afterwards, a passing group leaves none, and the exit status survives.
run_case logs 'keep_going=1
failure_logs=$(dirname "$0")/failures
mkdir "$failure_logs"
run_test "broken" bash -c "echo kept-stdout; echo kept-stderr >&2; exit 7"
run_test "fine" bash -c "echo gone"
finish_tests'
check test "$(rc logs)" = 1
check contains "$work/logs.out" 'LINUX-STEP|bash|FAIL|exit=7|'
check contains "$work/logs.out" kept-stdout
check contains "$work/failures/linux-1-bash.log" kept-stdout
check contains "$work/failures/linux-1-bash.log" kept-stderr
check test ! -e "$work/failures/linux-2-bash.log"
check contains "$work/logs.err" 'linux-1-bash.log'

# An editor run stopped before it finished: its output is shown, the message says it did not finish, and its group is gone.
run_case editor 'editor_log=$(mktemp "$(dirname "$0")/editor-XXXXXX.log")
printf "@@dcp-progress checks=1 detail=x\nGROUP|editor-save-parse|PASS|checks=3\nFAIL line 12: something\n" > "$editor_log"
set -m
sleep 60 &
editor_pid=$!
set +m
echo "$editor_pid" > "$(dirname "$0")/editor.pid"
stop_editor
sleep 0.3
if kill -0 "$editor_pid" 2>/dev/null; then echo group-still-running; kill "$editor_pid"; fi
test ! -e "$editor_log" && echo log-removed'
check test "$(rc editor)" = 0
check contains "$work/editor.err" 'stopped unfinished'
check contains "$work/editor.err" 'GROUP|editor-save-parse|PASS|checks=3'
check contains "$work/editor.err" 'FAIL line 12: something'
check lacks "$work/editor.err" '@@dcp-progress'
check lacks "$work/editor.out" group-still-running
check contains "$work/editor.out" log-removed

# Nothing started, nothing said.
run_case idle 'stop_editor'
check test "$(rc idle)" = 0
check test ! -s "$work/idle.err"

# The manifest tests: exit 0 is not enough, the group line must start a line of the output (Python 3.8 once printed it
# behind an unfinished unittest line, and the Linux gate then looked as if it had never reported the group).
{
    echo 'cc=cc cxx=c++ root=/nowhere'
    awk '/^run_manifest_tests\(\) \{/ { on = 1 } on { print } on && /^\}$/ { exit }' "$script"
} > "$work/manifest.sh"
check grep -q '^run_manifest_tests()' "$work/manifest.sh"
manifest_case() {
    local name=$1 body=$2
    printf '#!/usr/bin/env bash\n%s\n' "$body" > "$work/python-$name"
    chmod +x "$work/python-$name"
    printf 'set -euo pipefail\n. %q\nDCP_RECOMPLAUNCHER_PYTHON=%q run_manifest_tests\n' "$work/manifest.sh" "$work/python-$name" > "$work/$name.sh"
    timeout 30 bash "$work/$name.sh" > "$work/$name.out" 2> "$work/$name.err"
    echo $? > "$work/$name.rc"
}
manifest_case m-ok 'echo "test_a ... ok" >&2; echo "GROUP|recomplauncher-manifest|PASS|tests=10"'
check test "$(rc m-ok)" = 0
manifest_case m-none 'echo OK >&2'
check test "$(rc m-none)" = 1
check contains "$work/m-none.out" 'exited 0 without printing GROUP|recomplauncher-manifest|PASS'
manifest_case m-glued 'printf "test_x ... "; echo "GROUP|recomplauncher-manifest|PASS|tests=10"'
check test "$(rc m-glued)" = 1
manifest_case m-failed 'echo "GROUP|recomplauncher-manifest|FAIL|tests=10"; exit 1'
check test "$(rc m-failed)" = 1
check lacks "$work/m-failed.out" 'exited 0 without printing'

if ((failures)); then
    echo "build.sh test-run function tests: $checks checks, $failures failed"
    exit 1
fi
echo "build.sh test-run function tests: $checks checks, 0 failed"
