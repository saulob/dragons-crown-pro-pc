#!/usr/bin/env bash
# The Linux counterpart of tests/headless_boot_tests.ps1: one headless boot of a real game build with a throwaway user
# folder (no save unless --seed-save gives one to copy), passed only when it reports the title with the system font, the
# save data check and SYSTEMMSG read, a second of frames after the title, no failed read, and ends by itself. Game files
# and the seed save are only read. A failed boot keeps its log in build/test-runtime/headless-failures.
#
#   headless_boot_tests.sh --name NAME --exe LOADER --image DIR --app0 DIR [--voice default|english|japanese]
#                          [--skip-intro 0|1] [--original-archives] [--seed-save DIR] [--timeout S]
#                          [--interface-offset HEX --interface-bytes N]
set -uo pipefail

name='' exe='' image='' app0='' voice=default skip_intro=1 original=0 seed='' interface_offset='' interface_bytes=0 timeout_s=90
while (($#)); do
    case $1 in
        --name) name=$2; shift ;;
        --exe) exe=$2; shift ;;
        --image) image=$2; shift ;;
        --app0) app0=$2; shift ;;
        --voice) voice=$2; shift ;;
        --skip-intro) skip_intro=$2; shift ;;
        --original-archives) original=1 ;;
        --seed-save) seed=$2; shift ;;
        --interface-offset) interface_offset=$2; shift ;;
        --interface-bytes) interface_bytes=$2; shift ;;
        --timeout) timeout_s=$2; shift ;;
        *) echo "FAIL: unknown option $1"; exit 1 ;;
    esac
    shift
done
for path in "$exe" "$image/boot.bin" "$app0"; do
    [[ -e $path ]] || { echo "FAIL: $name: $path does not exist"; exit 1; }
done
[[ -z $seed || -d $seed/SAVEDATA00 ]] || { echo "FAIL: $name: the seed save $seed has no SAVEDATA00"; exit 1; }
((timeout_s >= 10 && timeout_s <= 150)) || { echo "FAIL: $name: --timeout must be 10 to 150 s"; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-headless-boot-XXXXXXXX") || { echo "FAIL: $name: no work folder"; exit 1; }
case $work in
    "${TMPDIR:-/tmp}"/dcp-headless-boot-?*) ;;
    *) echo "FAIL: $name: the work folder $work is not a temporary one"; exit 1 ;;
esac
mkdir -p "$work/user" "$work/logs"
if [[ -n $seed ]]; then
    mkdir -p "$work/user/savedata/1"
    cp -R -- "$seed" "$work/user/savedata/1/"
fi
log=$work/logs/headless.log
printf '# headless boot test\nrender_resolution = native\nvoice_language = %s\nskip_intro = %s\nonline_enabled = 0\nshow_launcher = 0\n' \
    "$voice" "$skip_intro" >"$work/user/dcp.ini"

arguments=("$image/boot.bin" --app0 "$app0" --user "$work/user" --logs "$work/logs" --log "$log" --headless --timeout "$timeout_s")
((original)) && arguments+=(--headless-original-archives)
timeout --kill-after=10 "$((timeout_s + 20))" "$exe" "${arguments[@]}" >/dev/null 2>&1
code=$?
stopped=0
((code == 124 || code == 137)) && stopped=1

failures=0
fail() { failures=$((failures + 1)); echo "FAIL: $name: $1"; }
has() { [[ -f $log ]] && grep -Eq "$1" "$log"; }
last() { [[ -f $log ]] && grep -E "$1" "$log" | tail -n 1; }
milestone() { has "^Headless boot: milestone $1 at [0-9]+ ms"; }

((stopped)) && fail "the process did not end within $((timeout_s + 20)) s and was stopped by this script"
[[ -s $log ]] || fail 'no log was written'
has '^Renderer: headless, Null renderer' || fail 'the Null renderer did not start'
has '^Headless boot: trace on' || fail 'the boot trace did not start'
if ((original)) && [[ -f $app0/DRACRO.CPK.undo ]]; then
    has '^Headless boot: .* served as before its block patch' || fail 'the original archive view was not served'
fi
if [[ -n $seed ]]; then
    has "^Runtime: save data 'SAVEDATA00' mounted at /savedata0 \(existing" || fail 'the seed save was not mounted as existing'
fi
for which in guest_entry system_text_read system_font save_check title; do
    milestone "$which" || fail "the boot did not reach $which"
done
[[ $(last '^Headless boot: files .* read_failures=') == *read_failures=0 ]] || fail 'a guest read failed'
flips=$(last '^Headless boot: renderer flips=' | sed -E 's/.*flips=([0-9]+).*/\1/')
[[ -n $flips && $flips -gt 0 ]] || fail 'no frame was flipped'
if [[ $voice != default ]]; then
    has '^Headless boot: [0-9]+ resources asked for, .* loads in flight -?[0-9]+$' || fail 'the resource requests were not observed'
fi
if [[ -n $interface_offset ]]; then
    read_line=$(grep -Ei '^Headless boot: read stage/Interface\.ftx \(/app0/DRACRO\.CPK \+0x[0-9a-f]+\)' "$log" 2>/dev/null | head -n 1)
    at=$(sed -E 's/.*\+0x([0-9a-fA-F]+)\).*/\1/' <<<"$read_line")
    begin=$((interface_offset))
    if [[ -z $read_line ]] || (( 16#$at < begin || 16#$at >= begin + interface_bytes )); then
        fail "stage/Interface.ftx was not read from its entry at $interface_offset ($interface_bytes bytes)${read_line:+: $read_line}"
    fi
fi
{ has '^Headless boot: PASS title reached, [0-9]+ frames after it$' && ((code == 0)); } || fail "the boot did not end at the title (exit code $code)"

stop_cause() {
    if ((stopped)); then echo "no exit after $((timeout_s + 20)) s: the in-process watchdog did not end it (script timeout)"; return; fi
    if has '^Headless boot: FAIL title created'; then echo "watchdog timeout after $timeout_s s: the title was created but the frames stopped"; return; fi
    if ! has '^Headless boot: FAIL title not reached'; then
        if ((code == 0)); then echo 'the process ended with exit code 0 without a PASS line'
        else echo "the process ended early with exit code $code (no watchdog report: a crash or a startup failure, see the log)"; fi
        return
    fi
    local cause="watchdog timeout after $timeout_s s"
    if milestone save_check && has "^Runtime: save data mount 'SAVEDATA00' failed \(error=0x809f0008" &&
        ! has "^Runtime: save data 'SAVEDATA00' mounted at /savedata0 \(created\)" && ! has '^Save data: startup save hook installed'; then
        cause+=": no save, and this build has no startup save hook, so the game stops at its own first-run save step, which waits for the player (give the test a save with --seed-save)"
    fi
    echo "$cause"
}

if ((failures)); then
    reached=none
    for which in guest_entry system_font save_check title; do milestone "$which" && reached=$which; done
    kept=$log
    evidence=$(cd "$(dirname "$0")/.." && pwd)/build/test-runtime/headless-failures
    if [[ -f $log ]] && mkdir -p "$evidence"; then
        kept=$evidence/$(tr -cs 'A-Za-z0-9.-' '-' <<<"$name" | sed 's/-$//')-$(date +%Y%m%d-%H%M%S).log
        cp -- "$log" "$kept"
    fi
    echo "$name: FAILED"
    echo "  log: $kept"
    echo "  work folder kept: $work"
    echo "  exit code: $code$( ((stopped)) && echo ' (stopped by this script)')"
    echo "  last milestone: $reached"
    echo "  cause: $(stop_cause)"
    echo '  boot report:'
    [[ -f $log ]] && grep -E '^(Headless boot: (report|milestone|files|last read|[0-9]+ resources|resource requests|renderer|guest threads|thread|FAIL)|Skip Intro|Save data|Runtime: save data|Font|File: read failed|STOP|DCP: game build)' "$log" |
        tail -n 80 | sed 's/^/    /'
    ((code != 0)) && exit "$code"
    exit 1
fi
rm -rf -- "$work"
echo "OK $name: title reached ($(last '^Headless boot: milestone title at'); $(last '^Headless boot: PASS'))"
