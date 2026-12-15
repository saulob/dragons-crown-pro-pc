#!/usr/bin/env bash
# tools/_validation.sh with synthetic steps, in a temporary folder: no build, no game, no network.
set -uo pipefail
root=$(cd -- "${1:-$(dirname -- "$0")/..}" && pwd)
# shellcheck source=../tools/_validation.sh
. "$root/tools/_validation.sh"

checks=0 failures=0
check() {
    checks=$((checks + 1))
    if ! eval "$1"; then failures=$((failures + 1)); echo "FAIL $2"; fi
}

work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-validation-tests-XXXXXX")
trap 'case $work in "${TMPDIR:-/tmp}"/dcp-validation-tests-?*) rm -rf -- "$work" ;; esac' EXIT
export DCP_PROGRESS=0

gate_output() {
    printf 'LINUX-STEP|first|ms=1500\n'
    printf 'something.cpp:12: error: expected a semicolon\n'
    printf 'undefined reference to `missing_symbol'\''\n'
    printf 'LINUX-STEP|second|FAIL|exit=3|ms=20\n'
    printf 'LINUX-STEP|third|FAIL|exit=139|ms=20\n'
    printf 'Android Java compile: SKIPPED (no JDK or Android SDK platform)\n'
    printf 'to stderr\n' >&2
    return 1
}
secret_output() {
    printf 'value %s\n' "$DCP_FAKE_TOKEN"
    printf 'keyPassword=hunter2hunter\n'
    printf 'UTF-8 ação\n'
}
crashing() { exit 139; }

(
    export DCP_FAKE_TOKEN=s3cr3t-value-123
    validation_start 'Test run' 'tools/build.sh --synthetic' 4 "$work/logs" >"$work/terminal"
    validation_step LINUX 'gate' 60 gate.log gate_output >>"$work/terminal"
    validation_step LINUX 'secrets' 60 secrets.log secret_output >>"$work/terminal"
    validation_step LINUX 'crash' 60 crash.log crashing >>"$work/terminal"
    validation_step LINUX 'slow' 1 slow.log sleep 30 >>"$work/terminal"
    code=0
    validation_finish >>"$work/terminal" || code=$?
    echo "$code" >"$work/code"
)
summary=$work/logs/latest/summary.txt
full=$work/logs/latest/validation.log

check '[[ $(cat "$work/code") == 1 ]]' 'a failed run exits 1'
check 'grep -q "^DRAGON VALIDATION FAILED" "$summary"' 'the summary states the result'
check 'grep -q "first: PASS" "$summary" && grep -q "second: FAIL" "$summary" && grep -q "third: CRASH" "$summary"' 'each reported test step is listed'
check 'grep -q "slow: TIMEOUT" "$summary" && grep -q "crash: CRASH" "$summary"' 'a timeout and a crash are told apart'
check 'grep -q "error: expected a semicolon" "$summary" && grep -q "undefined reference" "$summary"' 'compile and link errors are extracted'
check 'grep -q "Android Java compile: no JDK" "$summary"' 'a skipped part says why'
check 'grep -q "to stderr" "$work/logs/run_001/gate.log"' 'standard error is captured'
check '! grep -rq -e s3cr3t-value-123 -e hunter2hunter "$work/logs"' 'no secret reaches any log or report'
check 'grep -q "ação" "$full"' 'UTF-8 is kept'
check '! sed "/^DRAGON VALIDATION/q" "$work/terminal" | grep -q -e "expected a semicolon" -e "to stderr"' 'step output is not echoed to the terminal'

(
    validation_start 'Second run' 'tools/build.sh' 2 "$work/logs" >"$work/terminal2"
    validation_step LINUX 'fine' 60 fine.log true >>"$work/terminal2"
    validation_skip ANDROID 'Android packages' android.log 'Windows only' >>"$work/terminal2"
    code=0
    validation_finish >>"$work/terminal2" || code=$?
    echo "$code" >"$work/code2"
)
check '[[ $(cat "$work/code2") == 0 ]] && grep -q "^DRAGON VALIDATION PASSED" "$summary"' 'a run with only unsupported steps skipped passes'
check 'grep -q "\[skipped\] Android packages: Windows only" "$summary"' 'the unsupported step is never reported as passed'
check '[[ -f $work/logs/run_001/summary.txt && -f $work/logs/run_002/summary.txt ]]' 'earlier runs are kept'

(
    validation_start 'Stopped run' 'tools/build.sh' 2 "$work/logs" >"$work/terminal3"
    trap validation_abort EXIT
    partial() { echo 'started work'; kill -USR1 "$1"; sleep 30; }
    trap 'exit 130' USR1
    validation_step LINUX 'long' 60 long.log partial "$BASHPID" >>"$work/terminal3"
)
check 'grep -q "^DRAGON VALIDATION INTERRUPTED" "$summary" && grep -q "long: INTERRUPTED" "$summary"' 'an interrupted run keeps a partial report'
check 'grep -q "started work" "$work/logs/run_003/long.log"' 'the output before the interruption is kept'

echo "validation_sh tests: $checks checks, $failures failed"
((failures == 0))
