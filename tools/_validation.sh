# The validation run of tools/build.sh, sourced by it: the Linux counterpart of tools/_validation.ps1. A numbered folder
# under build/logs/validation, each step writing its log as it runs, one progress area, and summary.txt and summary.json
# (copied to latest/).

# Fields: name|status|seconds|detail|stage|log|parent
validation_results=()
validation_dir='' validation_latest='' validation_title='' validation_command=''
validation_planned=0 validation_drawn=0 validation_closed=1 validation_verbose=0 validation_began=0 validation_sent=0
validation_current='' validation_pid='' validation_log='' validation_stage='' validation_step_begin=0 validation_drawn_at=-1
validation_secrets=()

# validation_start <title> <command> <steps> [log root]. Progress goes to descriptor 3, the caller's own output.
validation_start() {
    local logs=${4:-${root:?}/build/logs/validation} last=0 entry number name
    mkdir -p "$logs/latest"
    for entry in "$logs"/run_*; do
        number=${entry##*/run_}
        [[ $number =~ ^[0-9]+$ ]] && ((10#$number > last)) && last=$((10#$number))
    done
    while :; do
        last=$((last + 1))
        validation_dir=$(printf '%s/run_%03d' "$logs" "$last")
        mkdir "$validation_dir" 2>/dev/null && break
        [[ -d $validation_dir ]] || return 1
    done
    mkdir "$validation_dir/suites"
    validation_latest=$logs/latest validation_title=$1 validation_command=$2 validation_planned=$3
    validation_began=$SECONDS validation_drawn=0 validation_closed=0 validation_results=() validation_stage=''
    validation_secrets=()
    for name in $(compgen -e); do
        [[ ${name^^} =~ PASSWORD|PASSWD|SECRET|TOKEN|STOREPASS|KEYPASS ]] || continue
        entry=${!name}
        # A value that is part of the replacement would be replaced forever.
        ((${#entry} < 3)) || [[ '***' == *"$entry"* ]] || validation_secrets+=("$entry")
    done
    exec 3>&1
    printf '%s | %s | started %s\n' "$1" "$2" "$(date '+%F %T %z')" >"$validation_dir/validation.log"
    printf '%s - logs: %s\n' "$1" "$validation_dir" >&3
    validation_write RUNNING
}

validation_redact() {
    local line secret
    while IFS= read -r line || [[ -n $line ]]; do
        for secret in ${validation_secrets[@]+"${validation_secrets[@]}"}; do line=${line//"$secret"/***}; done
        printf '%s\n' "$line"
    done | sed -u -E 's/([A-Za-z0-9_]*(password|passwd|secret|token|storepass|keypass)[A-Za-z0-9_]*["'\'']?[[:space:]]*[=:][[:space:]]*)("[^"]*"|'\''[^'\'']*'\''|[^[:space:],;]+)/\1***/Ig'
}

validation_is_terminal() {
    case ${DCP_PROGRESS:-} in 1) return 0 ;; 0) return 1 ;; esac
    [[ -t 3 ]]
}

validation_time() {
    if (($1 >= 3600)); then printf '%d:%02d:%02d' $(($1 / 3600)) $(($1 % 3600 / 60)) $(($1 % 60))
    else printf '%02d:%02d' $(($1 / 60)) $(($1 % 60)); fi
}

# Results that are counted: every sub-result, and a step unless its own sub-results already tell how it went.
validation_units() {
    local entry name status seconds detail stage log parent other o_status o_parent rest children bad
    for entry in ${validation_results[@]+"${validation_results[@]}"}; do
        IFS='|' read -r name status seconds detail stage log parent <<<"$entry"
        if [[ -n $parent ]]; then echo "$entry"; continue; fi
        children=0 bad=0
        for other in "${validation_results[@]}"; do
            IFS='|' read -r rest o_status rest rest rest rest o_parent <<<"$other"
            [[ $o_parent == "$name" ]] || continue
            children=1
            case $o_status in failed|crashed|timeout|blocked|interrupted) bad=1 ;; esac
        done
        if ((!children)) || { [[ $status != passed ]] && ((!bad)); }; then echo "$entry"; fi
    done
}

# validation_count <units> <statuses>
validation_count() {
    local name status rest total=0 wanted=" $2 "
    while IFS='|' read -r name status rest; do
        [[ -n $status && $wanted == *" $status "* ]] && total=$((total + 1))
    done <<<"$1"
    echo "$total"
}

validation_completed() {
    local entry total=0
    for entry in ${validation_results[@]+"${validation_results[@]}"}; do
        [[ ${entry##*|} != '' ]] || total=$((total + 1))
    done
    echo "$total"
}

validation_progress_lines() {
    local completed percent fill bar rest units running='' ninja activity finished current='' total=''
    completed=$(validation_completed)
    percent=$((completed * 100))
    if [[ -n $validation_current && -f $validation_log ]]; then
        ninja=$(tail -n 40 "$validation_log" | sed -n 's/^\[\([0-9]*\)\/\([0-9]*\)\] .*/\1 \2/p' | tail -n 1)
        if [[ -n $ninja ]]; then
            read -r current total <<<"$ninja"
            ((total > 0)) && percent=$((percent + current * 100 / total))
        fi
        activity=$(grep -a '^==> ' "$validation_log" | tail -n 1) || true
        running="$validation_current ($(validation_time $((SECONDS - validation_step_begin))))"
        [[ -z $activity ]] || running+=" - ${activity#==> }"
        [[ -z $ninja ]] || running+=" - ninja $current/$total"
        finished=$(grep -ac '^LINUX-STEP|' "$validation_log") || true
        ((!finished)) || running+=" - $finished test steps finished"
    fi
    percent=$((validation_planned > 0 ? percent / validation_planned : 0))
    ((percent <= 100)) || percent=100
    ((validation_closed || percent < 100)) || percent=99
    fill=$((percent * 30 / 100))
    printf -v bar '%*s' "$fill" ''
    printf -v rest '%*s' $((30 - fill)) ''
    units=$(validation_units)
    printf '[%s%s] %d%%\n' "${bar// /=}" "${rest// /-}" "$percent"
    printf 'Stage: %s\nRunning: %s\nCompleted: %d/%d\n' "$validation_stage" "$running" "$completed" "$validation_planned"
    printf 'Passed: %d | Failed: %d\n' "$(validation_count "$units" passed)" "$(validation_count "$units" 'failed crashed timeout')"
    printf 'Elapsed: %s\n' "$(validation_time $((SECONDS - validation_began)))"
}

validation_draw() {
    ((!validation_verbose)) && validation_is_terminal || return 0
    local line width=${COLUMNS:-120}
    ((!validation_drawn)) || printf '\033[%dA\r' "$validation_drawn" >&3
    validation_drawn=0
    while IFS= read -r line; do
        printf '\033[2K%s\n' "${line:0:width-1}" >&3
        validation_drawn=$((validation_drawn + 1))
    done < <(validation_progress_lines)
}

# Copies the step's new lines to the full log. With "all", an unfinished last line too.
validation_drain() {
    local total entry
    [[ -f $validation_log ]] || return 0
    if [[ ${1:-} == all ]]; then total=$(awk 'END { print NR }' "$validation_log"); else total=$(wc -l <"$validation_log"); fi
    ((total > validation_sent)) || return 0
    entry=$(sed -n "$((validation_sent + 1)),${total}p" "$validation_log" | awk -v p="[$validation_current] " '{ print p $0 }')
    printf '%s\n' "$entry" >>"$validation_dir/validation.log"
    ((!validation_verbose)) || sed -n "$((validation_sent + 1)),${total}p" "$validation_log" >&3
    validation_sent=$total
}

# validation_record <name> <status> <seconds> <detail> <log> [parent]
validation_record() {
    local name=${1//|//} detail=${4//|//} parent=${6:-}
    validation_results+=("$name|$2|$3|$detail|$validation_stage|$5|$parent")
    printf '[%s] %s after %ss %s\n' "$name" "${2^^}" "$3" "$detail" >>"$validation_dir/validation.log"
    [[ -z $parent ]] || return 0
    if ! validation_is_terminal && ((!validation_verbose)); then
        printf '[%d/%d] %-7s %s (%ss)%s\n' "$(validation_completed)" "$validation_planned" "${2^^}" "$name" "$3" "${detail:+ - $detail}" >&3
    fi
    validation_write RUNNING
    validation_draw
}

# The test steps a build.sh run reports, listed under the step that ran them.
validation_sub_results() {
    local parent=$1 log=$2 line name status seconds detail
    [[ -f $log ]] || return 0
    while IFS= read -r line; do
        if [[ $line =~ ^LINUX-STEP\|([^|]+)\|FAIL\|exit=([0-9]+)\|ms=([0-9]+) ]]; then
            name=${BASH_REMATCH[1]} status=failed detail="exit code ${BASH_REMATCH[2]}" seconds=$((BASH_REMATCH[3] / 1000))
            ((BASH_REMATCH[2] < 128)) || status=crashed
        elif [[ $line =~ ^LINUX-STEP\|([^|]+)\|ms=([0-9]+) ]]; then
            name=${BASH_REMATCH[1]} status=passed detail='' seconds=$((BASH_REMATCH[2] / 1000))
        elif [[ $line =~ ^(.+):\ SKIPPED\ \((.+)\)$ ]]; then
            name=${BASH_REMATCH[1]} status=skipped detail=${BASH_REMATCH[2]} seconds=0
        else
            continue
        fi
        validation_record "$name" "$status" "$seconds" "$detail" "$log" "$parent"
    done < <(grep -aE '^LINUX-STEP\||: SKIPPED \(' "$log")
}

# Stops a step and everything it started.
validation_kill_tree() {
    local child
    for child in $(ps -o pid= --ppid "$1" 2>/dev/null); do validation_kill_tree "$child"; done
    kill -TERM "$1" 2>/dev/null || true
}

# validation_step <stage> <name> <seconds> <log name> <command...>
validation_step() {
    local stage=$1 name=$2 limit=$3 log=$validation_dir/$4 code=0 timed_out=0 status detail='' seconds
    shift 4
    [[ $validation_stage == "$stage" ]] || { validation_stage=$stage; validation_is_terminal || printf '== %s\n' "$stage" >&3; }
    : >"$log"
    validation_current=$name validation_log=$log validation_sent=0 validation_step_begin=$SECONDS
    (set -o pipefail; DCP_VALIDATION_CHILD=1 "$@" </dev/null 2>&1 | validation_redact >>"$log") 2>/dev/null &
    validation_pid=$!
    while kill -0 "$validation_pid" 2>/dev/null; do
        validation_drain
        if ((SECONDS != validation_drawn_at)); then validation_drawn_at=$SECONDS; validation_draw; fi
        if ((SECONDS - validation_step_begin >= limit)); then
            timed_out=1
            validation_kill_tree "$validation_pid"
            break
        fi
        sleep 0.2
    done
    wait "$validation_pid" 2>/dev/null || code=$?
    validation_drain all
    seconds=$((SECONDS - validation_step_begin))
    validation_current='' validation_pid='' validation_log=''
    if ((timed_out)); then status=timeout detail="no result within $limit s; the process and what it started were stopped"
    elif ((code == 0)); then status=passed
    elif ((code >= 128)); then status=crashed detail="exit code $code"
    else status=failed detail="exit code $code"
    fi
    validation_sub_results "$name" "$log"
    validation_record "$name" "$status" "$seconds" "$detail" "$log"
}

validation_skip() {
    local log=$validation_dir/$3
    validation_stage=$1
    printf 'SKIPPED: %s\n' "$4" >"$log"
    validation_record "$2" skipped 0 "$4" "$log"
}

validation_failure_lines() {
    [[ -f $1 ]] || return 0
    grep -aE '^[[:space:]]*FAIL(ED)?([^A-Za-z]|$)|^not ok|(^|[^A-Za-z])(fatal )?error:|^ERROR:|undefined (reference|symbol)|Assertion .*failed|^CMake Error|^LINUX-GATE\|FAIL|^LINUX-STEP\|.*\|FAIL\||^ninja: (error|build stopped)' "$1" |
        awk '!($0 in count) { order[++n] = $0 } { count[$0]++ }
             END { for (i = 1; i <= n && i <= 100; i++) print "    " order[i] (count[order[i]] > 1 ? "  (x" count[order[i]] ")" : "") }' || true
}

validation_report() {
    local state=$1 entry name status seconds detail stage log parent last='' word units bad=() skipped=() lines
    printf 'DRAGON VALIDATION %s\n\nCommand:  %s\nDuration: %s\n' "$state" "$validation_command" "$(validation_time $((SECONDS - validation_began)))"
    for entry in ${validation_results[@]+"${validation_results[@]}"}; do
        IFS='|' read -r name status seconds detail stage log parent <<<"$entry"
        [[ $stage == "$last" ]] || printf '\n%s\n' "$stage"
        last=$stage
        case $status in passed) word=PASS detail='' ;; failed) word=FAIL ;; crashed) word=CRASH ;; *) word=${status^^} ;; esac
        printf '  %s%s: %s (%s)%s\n' "${parent:+  }" "$name" "$word" "$(validation_time "$seconds")" "${detail:+ - $detail}"
    done
    units=$(validation_units)
    printf '\nTOTAL\nPassed: %d | Failed: %d | Crashed: %d | Timed out: %d | Skipped: %d | Blocked: %d\n' \
        "$(validation_count "$units" passed)" "$(validation_count "$units" failed)" "$(validation_count "$units" crashed)" \
        "$(validation_count "$units" timeout)" "$(validation_count "$units" skipped)" "$(validation_count "$units" blocked)"
    while IFS= read -r entry; do
        IFS='|' read -r name status seconds detail stage log parent <<<"$entry"
        case $status in failed|crashed|timeout|interrupted) bad+=("$entry") ;; blocked|skipped) skipped+=("$entry") ;; esac
    done <<<"$units"
    if ((${#bad[@]})); then
        printf '\nFAILED STAGES\n'
        for entry in "${bad[@]}"; do
            IFS='|' read -r name status seconds detail stage log parent <<<"$entry"
            printf '\n%s\n  Stage: %s%s\n  Result: %s, %s\n  Duration: %s s\n' "$name" "$stage" "${parent:+ / $parent}" "${status^^}" "$detail" "$seconds"
            lines=$(validation_failure_lines "$log")
            if [[ -n $lines ]]; then printf '  Errors:\n%s\n' "$lines"
            elif [[ -s $log ]]; then printf '  Last output:\n'; tail -n 12 "$log" | awk '{ print "    " $0 }'
            fi
            printf '  Log: %s\n' "$log"
        done
    fi
    if ((${#skipped[@]})); then
        printf '\nNOT EXECUTED\n'
        for entry in "${skipped[@]}"; do
            IFS='|' read -r name status seconds detail stage log parent <<<"$entry"
            printf '  [%s] %s: %s\n' "$status" "$name" "$detail"
        done
    fi
    printf '\nSummary:  %s\nFull log: %s\n' "$validation_dir/summary.txt" "$validation_dir/validation.log"
}

validation_json_text() {
    local text=${1//\\/\\\\}
    text=${text//\"/\\\"}
    text=${text//$'\t'/\\t}
    printf '"%s"' "$text"
}

validation_write() {
    local entry name status seconds detail stage log parent separator=''
    validation_report "$1" >"$validation_dir/summary.txt"
    {
        printf '{"result":%s,"command":%s,"plan":%d,"steps":[' "$(validation_json_text "$1")" "$(validation_json_text "$validation_command")" "$validation_planned"
        for entry in ${validation_results[@]+"${validation_results[@]}"}; do
            IFS='|' read -r name status seconds detail stage log parent <<<"$entry"
            printf '%s{"name":%s,"stage":%s,"parent":%s,"status":%s,"seconds":%d,"detail":%s,"log":%s}' "$separator" \
                "$(validation_json_text "$name")" "$(validation_json_text "$stage")" "$(validation_json_text "$parent")" \
                "$(validation_json_text "$status")" "$seconds" "$(validation_json_text "$detail")" "$(validation_json_text "$log")"
            separator=,
        done
        printf ']}\n'
    } >"$validation_dir/summary.json"
    cp -f -- "$validation_dir/summary.txt" "$validation_dir/summary.json" "$validation_dir/validation.log" "$validation_latest/"
}

# Writes the final report and returns 0 passed, 1 failed or interrupted, 2 incomplete.
validation_finish() {
    local state code units
    validation_closed=1
    units=$(validation_units)
    if [[ ${1:-} == interrupted ]]; then state=INTERRUPTED code=1
    elif (($(validation_count "$units" 'failed crashed timeout blocked interrupted'))); then state=FAILED code=1
    elif (($(validation_completed) < validation_planned)); then state=INCOMPLETE code=2
    else state=PASSED code=0
    fi
    validation_draw
    validation_write "$state"
    printf '\n' >&3
    cat "$validation_dir/summary.txt" >&3
    return "$code"
}

# For the EXIT trap: a run that did not finish (Ctrl+C) stops its own step and keeps a partial report.
validation_abort() {
    [[ -n $validation_dir ]] && ((!validation_closed)) || return 0
    if [[ -n $validation_pid ]]; then
        local name=$validation_current log=$validation_log
        validation_kill_tree "$validation_pid"
        wait "$validation_pid" 2>/dev/null || true
        validation_drain all
        validation_current='' validation_pid=''
        validation_record "$name" interrupted $((SECONDS - validation_step_begin)) 'the run was stopped before it ended' "$log"
    fi
    validation_finish interrupted || true
}
