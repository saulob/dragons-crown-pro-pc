#!/usr/bin/env bash
# Builds dragons_crown_pro on Linux x86_64 incrementally (Clang, CMake + Ninja): the Linux counterpart of tools/build.ps1.
# Defaults to RelWithDebInfo. The AppImage uses Release.
#
#   tools/build.sh            build build/cmake/linux/bin/dragons_crown_pro (in UbuntuBuild: $UB_WORK/build/cmake/linux-checkout)
#   tools/build.sh --verbose  print every line in the terminal (without it: one progress area and a report, with the
#                              complete output under build/logs/validation, latest/summary.txt)
#   tools/build.sh --validate-all  the incremental build and the headless tests, with the Android checks Linux can run;
#                              the Android packages are built on Windows only (tools\test.ps1 -AndroidAll)
#   tools/build.sh --clean    delete that build tree first
#   tools/build.sh --release  build with the Release configuration
#   tools/build.sh --test     also build and run the focused tests (--keep-image: without updating the boot image)
#   tools/build.sh --test-only build and run the headless release tests without building the game or updating the image
#                              DCP_STRICT_REGIONAL=1 requires real Helmet/Horns files for all eight builds (tools\test.ps1 -StrictRegional)
#   tools/build.sh --image    only update the boot image with the loader that was just built
#   tools/build.sh --editor   build and run only the Character Editor release tests (no game build)
#   tools/build.sh --save-page build and run the Save page (PS3 layouts 36 and 38, RPCS3, backups of every region, Import
#                              backup, chooser filters), Character Editor quick, Inventory Editor, stat override, save-data,
#                              Character Integrity, launcher language and parity tests (no game build)
#   tools/build.sh --appearance-store build and run the appearance store regression (synthetic version 3 store, recovery,
#                              copy kept before replacing, file state after a rollback, the Appearance Editor after every
#                              import and restore) with the Editor, Save page, online appearance, overlay, launcher language
#                              and parity tests (no game build)
#   tools/build.sh --appearance-poses build and run the issue #107 appearance regression (effect, Teleport and
#                              thrown weapon hooks, part ownership in every pose, thrown weapon textures) with the
#                              online appearance tests and the supported-build parity tests (no game build)
#   tools/build.sh --launcher build and run only the launcher tests (no game build)
#   tools/build.sh --android-storage build and run only the Android Game Storage tests: installation and storage, package
#                              unpacking, launcher, Android Java parts and package validator (no game build)
#   tools/build.sh --recomplauncher build and run the headless launcher, updater and manifest tests
#   tools/build.sh --steam-deck-input build and run only the Steam Deck input tests (no game build)
#   tools/build.sh --vulkan-pipeline  build and run only the Vulkan pipeline and presenter tests (no game build)
#   tools/build.sh --vulkan-compatibility build the video core and run the Vulkan compatibility, vertex input, pipeline cache,
#                              renderer selection and bug report tests (no game build)
#   tools/build.sh --native-frames    build and run only the native high refresh rate, frame pacing, present and
#                              supported-build parity tests (no game build)
#   tools/build.sh --character-highlight build and run only the Character Highlight tests (no game build)
#   tools/build.sh --ai-cooking       rebuild and run only the AI Companion Cooking tests with every research image required,
#                              the recipe catalog check and the supported-build parity contract (no game build)
#   tools/build.sh --cooking          rebuild and run only the cooking tests: Stop Cooking Timer, AI Companion Cooking,
#                              the Options menu and the supported-build parity contract (no game build)
#   tools/build.sh --aspect-ratio     rebuild and run only the aspect ratio tests: True Aspect Ratio with every research image
#                              required, True Ultrawide, Advanced Camera, presentation, cursor, mouse, touchscreen, launcher,
#                              Options menu and the supported-build parity contract (no game build)
#   tools/build.sh --character-integrity rebuild and run only the Character Integrity, save-data, cheat, editor identity,
#                              Leaderboards and Boss Battle tests and compile the game side of them (no game build)
#   tools/build.sh --localization     build and run only the localization and text tests (no game build)
#   tools/build.sh --korean-localization build and run only the Korean Menu & Subtitles tests (no game build)
#   tools/build.sh --manual-visual    build and run only the PT-BR manual visual tests (no game build)
#   tools/build.sh --run [args...]   start the loader that was just built (arguments after --run go to it)
#
# Missing tools or libraries are listed; packaging/linux/ci-deps.sh installs them on Ubuntu 20.04 (the release baseline).
set -euo pipefail
[[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project dcp --config test -- bash "$0" "$@"
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
# shellcheck source=_linux_build.sh
. "$root/tools/_linux_build.sh"
build_dir=$(linux_build_dir "$root")
config=RelWithDebInfo
clean=0 test=0 test_only=0 image=0 keep_image=0 editor=0 save_page=0 appearance_store=0 appearance_poses=0 launcher=0 steam_deck_input=0 vulkan_pipeline=0 vulkan_compatibility=0 native_frames=0 ai_cooking=0 cooking=0 aspect_ratio=0 character_integrity=0 localization=0 korean=0 manual_visual=0 run=0 recomp=0 android_storage=0 character_highlight=0
loader_args=()
original_args=("$@") verbose=0 validate_all=0
while (($#)); do
    case $1 in
        --clean) clean=1 ;;
        --verbose) verbose=1 ;;
        --validate-all) validate_all=1 ;;
        --release) config=Release ;;
        --test) test=1 ;;
        --test-only) test=1; test_only=1 ;;
        --image) image=1 ;;
        --keep-image) keep_image=1 ;;
        --editor) editor=1 ;;
        --save-page) save_page=1 ;;
        --appearance-store) appearance_store=1 ;;
        --appearance-poses) appearance_poses=1 ;;
        --launcher) launcher=1 ;;
        --recomplauncher) recomp=1 ;;
        --steam-deck-input) steam_deck_input=1 ;;
        --vulkan-pipeline) vulkan_pipeline=1 ;;
        --vulkan-compatibility) vulkan_compatibility=1 ;;
        --native-frames) native_frames=1 ;;
        --ai-cooking) ai_cooking=1 ;;
        --cooking) cooking=1 ;;
        --aspect-ratio) aspect_ratio=1 ;;
        --character-integrity) character_integrity=1 ;;
        --character-highlight) character_highlight=1 ;;
        --android-storage) android_storage=1 ;;
        --localization) localization=1 ;;
        --korean-localization) korean=1 ;;
        --manual-visual) manual_visual=1 ;;
        --run) run=1; shift; loader_args=("$@"); break ;;
        -h|--help) sed -n '2,51p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

step() { printf '\n==> %s\n' "$*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

if ((test_only && (clean || image || run))); then
    die '--test-only cannot be combined with --clean, --image or --run.'
fi
if ((validate_all && (clean || image || run))); then
    die '--validate-all cannot be combined with --clean, --image or --run.'
fi

# Run by hand, the script runs itself as a captured step and shows progress and a report. CI keeps the plain output.
if [[ -z ${DCP_VALIDATION_CHILD:-} ]] && ((!run)) && { ((validate_all)) || [[ -z ${CI:-} ]]; }; then
    # shellcheck source=_validation.sh
    . "$root/tools/_validation.sh"
    validation_verbose=$verbose
    child_args=()
    for argument in ${original_args[@]+"${original_args[@]}"}; do
        case $argument in --verbose|--validate-all) ;; *) child_args+=("$argument") ;; esac
    done
    command="tools/build.sh${original_args[*]:+ ${original_args[*]}}"
    trap validation_abort EXIT
    trap 'exit 130' INT TERM HUP
    if ((validate_all)); then
        release=()
        [[ $config != Release ]] || release=(--release)
        validation_start 'Linux validation' "$command" 3
        validation_step LINUX 'Linux build' 14400 linux-build.log bash "$root/tools/build.sh" ${release[@]+"${release[@]}"}
        validation_step LINUX 'Linux tests and Android checks' 14400 linux-tests.log bash "$root/tools/build.sh" --test-only ${release[@]+"${release[@]}"}
        validation_skip ANDROID 'Android packages' android-packages.log \
            'tools/build-android.ps1 is Windows only: run .\tools\test.ps1 -AndroidAll on Windows'
    else
        kind=build
        ((!(test || editor || save_page || appearance_store || appearance_poses || launcher || recomp || steam_deck_input ||
            vulkan_pipeline || vulkan_compatibility || native_frames || ai_cooking || cooking || aspect_ratio || character_integrity || localization || korean || manual_visual || android_storage || character_highlight))) || kind=tests
        validation_start "Linux $kind" "$command" 1
        validation_step LINUX "Linux $kind" 14400 "linux-$kind.log" bash "$root/tools/build.sh" ${child_args[@]+"${child_args[@]}"}
    fi
    code=0
    validation_finish || code=$?
    exit "$code"
fi

update_image() {
    local view=$root/game/prepared/v1.03 image=$root/build/image/v1.03 rebuild=0 atlas
    if [[ -f $view/.dcp_view.json ]]; then
        if [[ ! -f $image/boot.bin || $view/.dcp_view.json -nt $image/boot.bin ||
              $root/launcher/boot_image.cpp -nt $image/boot.bin || $root/launcher/game_profile.h -nt $image/boot.bin ||
              $root/launcher/atlas_signatures.cpp -nt $image/boot.bin || $root/src/character_highlight_core.h -nt $image/boot.bin ]]; then
            rebuild=1
        fi
        atlas=$image/atlas-signatures.txt
        if [[ -f $view/DRACRO.CPK && ( ! -f $atlas || $atlas -ot $image/boot.bin ) ]]; then
            rebuild=1
        fi
        if ((rebuild)); then
            step 'Updating the boot image'
            "$build_dir/bin/dragons_crown_pro" --prepare-image "$view" "$image"
        fi
    else
        echo 'The game is not installed yet: start the loader and use Install game... on the launcher'\''s Play page.'
    fi
}

now_ms() { local now=${EPOCHREALTIME/[.,]/}; echo $((now / 1000)); }

# The Android launcher's pure Java parts on a desktop JDK, compiled into an isolated temporary directory.
android_diagnostics_tests() {
    local work src status=0
    work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-android-tests-XXXXXX")
    src=$root/android/app/src/main/java/io/github/dragonscrownpropc
    mkdir "$work/classes" "$work/scratch"
    javac -encoding UTF-8 -d "$work/classes" "$src/DiagnosticLog.java" "$src/LogCopy.java" "$src/ExecutionEnvironment.java" "$src/NativeOperation.java" \
        "$src/InstallProgress.java" "$src/InstallSource.java" "$src/DriverPackage.java" \
        "$src/DriverHealth.java" "$src/DriverSelection.java" "$src/DriverCatalog.java" "$src/DriverRecommendation.java" \
        "$src/TouchLayout.java" "$src/TouchSettings.java" "$src/SessionOutcome.java" "$src/SessionStats.java" \
        "$src/DeviceReport.java" "$src/AndroidText.java" "$src/ControllerPrompts.java" "$src/SafeArea.java" "$src/ImmersiveBars.java" "$src/LinkTarget.java" "$src/InstallCancel.java" "$src/PadAxis.java" "$src/StorageVolumes.java" "$root/tests/android/TouchControlsTests.java" \
        "$root/tests/android/DeviceDiagnosticsTests.java" "$root/tests/android/AndroidTextTests.java" \
        "$root/tests/android/DriverStoreTests.java" "$root/tests/android/GameStorageTests.java" \
        "$root/tests/android/AndroidDiagnosticsTests.java" &&
        timeout 60 java -cp "$work/classes" io.github.dragonscrownpropc.AndroidDiagnosticsTests "$work/scratch" || status=$?
    case $work in "${TMPDIR:-/tmp}"/dcp-android-tests-?*) rm -rf -- "$work" ;; esac
    return "$status"
}

android_sdk_platform() {
    local sdk compile candidate
    compile=$(sed -n 's/^dcp\.compileSdk=//p' "$root/android/gradle.properties" | tr -d '\r')
    for sdk in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Android/Sdk"; do
        candidate=$sdk/platforms/android-$compile/android.jar
        if [[ -n $sdk && -f $candidate ]]; then
            echo "$candidate"
            return 0
        fi
    done
    return 1
}

# Every app source against the SDK's android.jar (javac only, no Gradle).
android_java_compile() {
    local work classpath status=0
    classpath=$(android_sdk_platform) || return 1
    work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-android-javac-XXXXXX")
    mkdir "$work/classes"
    {
        printf 'package io.github.dragonscrownpropc;\npublic final class BuildConfig {\n'
        sed -n "s/.*buildConfigField 'boolean', '\([A-Z_]*\)'.*/    public static final boolean \1 = true;/p
            s/.*buildConfigField 'String', '\([A-Z_]*\)'.*/    public static final String \1 = \"\";/p" "$root/android/app/build.gradle"
        printf '    public static final String VERSION_NAME = "";\n}\n'
    } > "$work/BuildConfig.java"
    find "$root/android/app/src/main/java" -name '*.java' -print0 |
        xargs -0 javac -encoding UTF-8 -proc:none --release 17 -classpath "$classpath" -d "$work/classes" "$work/BuildConfig.java" || status=$?
    case $work in "${TMPDIR:-/tmp}"/dcp-android-javac-?*) rm -rf -- "$work" ;; esac
    return "$status"
}

run_android_java_compile() {
    if command -v javac >/dev/null && android_sdk_platform >/dev/null; then
        run_test 'Android Java compile (every app source against the SDK android.jar)' android_java_compile
    else
        printf 'Android Java compile: SKIPPED (no JDK or Android SDK platform)\n'
    fi
}

# tools/android-logs.ps1's device-free decisions under PowerShell 7, in an isolated temporary directory.
android_logs_tests() {
    local work status=0
    work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-android-logs-tests-XXXXXX")
    timeout 60 pwsh -NoProfile -NonInteractive -File "$root/tests/android/android_logs_tests.ps1" "$work" || status=$?
    case $work in "${TMPDIR:-/tmp}"/dcp-android-logs-tests-?*) rm -rf -- "$work" ;; esac
    return "$status"
}

# tools/build-android.ps1's package dependency rules under PowerShell 7, in an isolated temporary directory.
android_package_tests() {
    local work status=0
    work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-android-package-tests-XXXXXX")
    timeout 60 pwsh -NoProfile -NonInteractive -File "$root/tests/android/android_package_tests.ps1" "$work" || status=$?
    case $work in "${TMPDIR:-/tmp}"/dcp-android-package-tests-?*) rm -rf -- "$work" ;; esac
    return "$status"
}

# tools/build-android-device.ps1's decisions against a simulated device (the script itself is Windows only).
android_device_tests() {
    local work status=0
    work=$(mktemp -d "${TMPDIR:-/tmp}/dcp-android-device-tests-XXXXXX")
    timeout 120 pwsh -NoProfile -NonInteractive -File "$root/tests/android/android_device_tests.ps1" "$work" || status=$?
    case $work in "${TMPDIR:-/tmp}"/dcp-android-device-tests-?*) rm -rf -- "$work" ;; esac
    return "$status"
}

# run_test <title> <executable> [arguments]: announces, runs and times one test. With keep_going (the --test run), a failure
# is recorded and the independent tests after it still run; finish_tests then fails the run. Its output is also kept in
# $failure_logs when that is set, since the summary alone does not say why it failed.
keep_going=0
failed_tests=()
failure_logs=
run_count=0
run_test() {
    local title=$1 begin status=0 log=
    shift
    [[ -n $title ]] && step "Running the $title"
    begin=$(now_ms)
    if ((keep_going)) && [[ -n $failure_logs ]]; then
        run_count=$((run_count + 1))
        log=$failure_logs/linux-$run_count-$(basename "$1").log
        local command=("$@")
        # Line buffered, so a crash does not take the last lines with it.
        [[ -f $1 ]] && command=(stdbuf -oL "$@")
        "${command[@]}" 2>&1 | tee "$log" || status=${PIPESTATUS[0]}
    else
        "$@" || status=$?
    fi
    if ((status)); then
        printf 'LINUX-STEP|%s|FAIL|exit=%s|ms=%s\n' "$(basename "$1")" "$status" "$(($(now_ms) - begin))"
        ((keep_going)) || return "$status"
        failed_tests+=("$(basename "$1") (exit code $status)${log:+, output in $log}")
        return 0
    fi
    [[ -z $log ]] || rm -f -- "$log"
    printf 'LINUX-STEP|%s|ms=%s\n' "$(basename "$1")" "$(($(now_ms) - begin))"
}
finish_tests() {
    ((${#failed_tests[@]})) || return 0
    printf '\nLINUX-GATE|FAIL|%d test group(s) failed; the others ran to their end:\n' "${#failed_tests[@]}" >&2
    printf '  %s\n' "${failed_tests[@]}" >&2
    exit 1
}

# A headless boot of a local build (tests/headless_boot_tests.sh): its boot image in build/image or build/research/image
# and its /app0 folder of the same name in game/prepared, else the copy tools/test.ps1 staged from the local PKGs in
# build/test-runtime/staged. --seed-save-local starts from a copy of the local user's save. SKIPPED, never passed, when
# the build or the save is not here.
headless_boot() {
    local build=$1 dir json key app0='' image='' save
    shift
    for dir in "$root"/build/image/*/ "$root"/build/research/image/*/; do
        json=$dir/image.json
        [[ -f $json && -f $dir/boot.bin && -f $root/game/prepared/$(basename "$dir")/DRACRO.CPK ]] || continue
        key="$(sed -nE 's/.*"title_id": *"([^"]+)".*/\1/p' "$json" | head -n 1)-$(sed -nE 's/.*"app_ver": *"0?([^"]+)".*/\1/p' "$json" | head -n 1)"
        if [[ $key == "$build" ]]; then
            image=${dir%/} app0=$root/game/prepared/$(basename "$dir")
            break
        fi
    done
    dir=$root/build/test-runtime/staged/${build%%-*}/game
    if [[ -z $image && -f $dir/image/$build/boot.bin && -f $dir/prepared/$build/DRACRO.CPK ]]; then
        image=$dir/image/$build app0=$dir/prepared/$build
    fi
    if [[ -z $image ]]; then
        printf 'Headless boot %s: SKIPPED (%s is not installed here and not staged: tools/test.ps1 stages it from the local PKGs)\n' "$build" "$build"
        return
    fi
    local options=()
    for key in "$@"; do
        if [[ $key == --seed-save-local ]]; then
            save=$root/user/savedata/1/${build%%-*}
            if [[ ! -d $save/SAVEDATA00 ]]; then
                printf 'Headless boot %s: SKIPPED (no local %s save in user/savedata/1 to start from: without one the game stops at its own first-run save step, which waits for the player)\n' "$build" "${build%%-*}"
                return
            fi
            options+=(--seed-save "$save")
        else
            options+=("$key")
        fi
    done
    run_test '' bash "$root/tests/headless_boot_tests.sh" --exe "$loader" --image "$image" --app0 "$app0" "${options[@]}"
}

# Processes the Character Editor release groups may use: DCP_TEST_JOBS, else the processors but one, at most 8. The suite
# itself keeps them inside the available memory.
test_jobs() {
    local jobs=${DCP_TEST_JOBS:-}
    if [[ -z $jobs ]]; then
        jobs=$(($(nproc) - 1))
        ((jobs > 8)) && jobs=8
        ((jobs < 1)) && jobs=1
    fi
    echo "$jobs"
}

# The Character Editor release groups beside the tests that follow; wait_editor prints their output whole and check_editor,
# after the last test, fails the run when they failed. With one job they run here and now instead.
editor_pid= editor_log= editor_status=0
start_editor() {
    export DCP_TEST_JOBS
    DCP_TEST_JOBS=$(test_jobs)
    if ((DCP_TEST_JOBS < 2)); then
        run_test 'Character Editor release groups (saves, identity, looks, art, composition with the translation overlay)' "$build_dir/bin/dcp-save-editor-tests" release
        return
    fi
    step "Starting the Character Editor release groups ($DCP_TEST_JOBS processes) beside the next tests"
    editor_log=$(mktemp)
    trap 'stop_editor' EXIT
    set -m # a process group of its own, so stop_editor reaches its units
    keep_going=0 run_test '' "$build_dir/bin/dcp-save-editor-tests" release > "$editor_log" 2>&1 &
    editor_pid=$!
    set +m
}
stop_editor() {
    if [[ -n $editor_pid ]]; then
        kill -- "-$editor_pid" 2>/dev/null
        echo 'Character Editor release groups: stopped unfinished, because the run ended early (not a result of the groups)' >&2
        if [[ -s $editor_log ]]; then
            echo '--- output of the unfinished Character Editor groups ---' >&2
            grep -v '^@@dcp-progress ' "$editor_log" >&2 || true
        fi
    fi
    [[ -n $editor_log ]] && rm -f "$editor_log"
    return 0
}
wait_editor() {
    [[ -n $editor_pid ]] || return 0
    wait "$editor_pid" || editor_status=$?
    editor_pid=
    step 'Character Editor release groups (saves, identity, looks, art, composition with the translation overlay)'
    grep -v '^@@dcp-progress ' "$editor_log" || true
}
check_editor() {
    ((editor_status == 0)) || failed_tests+=("Character Editor release groups (exit code $editor_status, output above)")
}

[[ $(uname -s) == Linux && $(uname -m) == x86_64 ]] || die 'This script builds for Linux x86_64 only (Windows: tools\build.ps1).'

run_manifest_tests() {
    local log status=0
    log=$(mktemp) || return 1
    CC=$cc CXX=$cxx "${DCP_RECOMPLAUNCHER_PYTHON:-python3}" -B "$root/tests/recomplauncher_manifest_tests.py" 2>&1 | tee "$log" || status=${PIPESTATUS[0]}
    if ((status == 0)) && ! grep -q '^GROUP|recomplauncher-manifest|PASS' "$log"; then
        echo 'FAIL: the manifest tests exited 0 without printing GROUP|recomplauncher-manifest|PASS at the start of a line'
        status=1
    fi
    rm -f -- "$log"
    return "$status"
}
run_recomplauncher_tests() {
    ninja -C "$build_dir" dcp-update-tests dcp-launcher-tests
    "$build_dir/bin/dcp-launcher-tests" headless
    "$build_dir/bin/dcp-update-tests"
    run_manifest_tests
}

if ((image)); then
    update_image
    exit 0
fi

cc=${CC:-clang} cxx=${CXX:-clang++}
missing=()
for tool in "$cc" "$cxx" cmake ninja pkg-config git; do
    command -v "$tool" >/dev/null || missing+=("$tool")
done
command -v glslang >/dev/null || command -v glslangValidator >/dev/null || missing+=(glslang)
if command -v pkg-config >/dev/null; then
    for module in sdl3 freetype2 libpng zlib openssl libxxhash vulkan; do
        pkg-config --exists "$module" || missing+=("pkg-config:$module")
    done
fi
if ((${#missing[@]})); then
    echo "Missing: ${missing[*]}" >&2
    echo 'packaging/linux/ci-deps.sh prepares the Ubuntu 20.04 release build environment (docs/LINUX.md).' >&2
    exit 1
fi

step "Toolchain $($cc --version | head -1), $config"

if ((recomp)) && [[ -n ${DCP_RECOMPLAUNCHER_BUILD_DIR:-} ]]; then
    build_dir=$DCP_RECOMPLAUNCHER_BUILD_DIR
    [[ -f $build_dir/build.ninja ]] || die "DCP_RECOMPLAUNCHER_BUILD_DIR has no Ninja build: $build_dir"
    linux_require_tree "$build_dir" "$cc"
    run_recomplauncher_tests
    exit 0
fi

step 'Video core dependencies (gpu/deps.txt)'
patches_of() {
    local LC_ALL=C dir=$1 file
    PATCHES=()
    for file in "$dir"/*.patch; do
        [[ -f $file ]] || continue
        PATCHES+=("$file")
    done
}
patches_fingerprint() {
    local file hash
    (($#)) || return 0
    for file in "$@"; do
        hash=$(sha256sum < "$file" | cut -d' ' -f1)
        printf '%s:%s\n' "$(basename "$file")" "${hash^^}"
    done | sha256sum | cut -d' ' -f1 | tr 'a-f' 'A-F'
}
while read -r path url commit; do
    [[ -z ${path:-} || $path == \#* ]] && continue
    dir=$root/gpu/$path
    patches_of "$root/gpu/patches/$(basename "$path")"
    fingerprint=$(patches_fingerprint "${PATCHES[@]}")
    expected=$commit
    [[ -n $fingerprint ]] && expected=$commit$'\n'$fingerprint
    [[ -f $dir/.dcp_commit && $(<"$dir/.dcp_commit") == "$expected" ]] && continue
    ((test_only == 0)) || die "Dependency $path is missing or its stamp differs. Prepare it with the regular build workflow before testing."
    echo "Fetching $path (${commit:0:7})"
    rm -rf "$dir"
    mkdir -p "$dir"
    git -C "$dir" init --quiet
    git -C "$dir" fetch --quiet --depth 1 "$url" "$commit"
    git -C "$dir" -c advice.detachedHead=false -c core.autocrlf=false checkout --quiet FETCH_HEAD
    [[ -f $dir/.gitmodules ]] && git -C "$dir" submodule update --quiet --init --recursive --depth 1
    for patch in "${PATCHES[@]}"; do
        git -C "$dir" -c core.autocrlf=false apply "$patch"
    done
    printf '%s' "$expected" > "$dir/.dcp_commit"
done < "$root/gpu/deps.txt"

if ((clean)); then
    step "Cleaning $build_dir"
    linux_clean_tree "$build_dir"
fi
linux_configure "$root" "$build_dir" "$config" "$cc" "$cxx"
if ((recomp)); then
    run_recomplauncher_tests
    exit 0
fi
if ((editor)); then
    step 'Building the Character Editor release tests'
    ninja -C "$build_dir" dcp-save-editor-tests dcp-inventory-editor-tests dcp-character-override-tests dcp-runtime-overlay-tests dcp-appearance-online-tests
    step 'Running the runtime file overlay tests (borrowed patch data, read observer, swapped data, layered overlays)'
    "$build_dir/bin/dcp-runtime-overlay-tests"
    step 'Running the online appearance tests (recipe, room session, remote textures, seat-aware hooks)'
    "$build_dir/bin/dcp-appearance-online-tests"
    export DCP_TEST_JOBS
    DCP_TEST_JOBS=$(test_jobs)
    run_test 'Character Editor release groups' "$build_dir/bin/dcp-save-editor-tests" release
    step 'Running the Inventory Editor tests'
    "$build_dir/bin/dcp-inventory-editor-tests"
    step 'Running the F3K8S character stat override tests'
    "$build_dir/bin/dcp-character-override-tests"
    exit 0
fi
if ((save_page)); then
    step 'Building the Save page test targets'
    ninja -C "$build_dir" dcp-save-page-tests dcp-save-editor-tests dcp-inventory-editor-tests dcp-character-override-tests \
        dcp-savedata-tests dcp-character-integrity-tests dcp-launcher-tests dcp-build-parity-tests
    failed=0
    save_page_log=$(mktemp)
    if ! run_test 'Save page tests' "$build_dir/bin/dcp-save-page-tests" | tee "$save_page_log"; then failed=1; fi
    # Every PS3 import group (layouts 36 and 38, RPCS3, mutations, restore) and every backup group (the full list and its
    # filters, Import backup and restore across regions, the chooser filters, their texts) must have run and passed.
    for group in save-page-ps3 save-page-ps3-plaintext save-page-ps3-layout save-page-ps3-layout38 save-page-ps3-mutations \
        save-page-ps3-v38-import save-page-restore save-page-backup save-page-import save-page-archives save-page-backup-list \
        save-page-backup-import save-page-choosers save-page-backup-localization save-page-appearance; do
        grep -q "^GROUP|$group|PASS|" "$save_page_log" || { echo "FAIL: dcp-save-page-tests did not print GROUP|$group|PASS"; failed=1; }
    done
    rm -f "$save_page_log"
    run_test 'Character Editor quick groups' "$build_dir/bin/dcp-save-editor-tests" quick || failed=1
    run_test 'Inventory Editor tests' "$build_dir/bin/dcp-inventory-editor-tests" || failed=1
    run_test 'F3K8S character stat override tests' "$build_dir/bin/dcp-character-override-tests" || failed=1
    run_test 'save-data tests' "$build_dir/bin/dcp-savedata-tests" || failed=1
    run_test 'Character Integrity tests' "$build_dir/bin/dcp-character-integrity-tests" || failed=1
    run_test 'Launcher UI language tests' "$build_dir/bin/dcp-launcher-tests" launcher-language || failed=1
    run_test 'Supported-build parity contract' "$build_dir/bin/dcp-build-parity-tests" contract || failed=1
    exit "$failed"
fi
if ((appearance_store)); then
    step 'Building the appearance store test targets (synthetic store fixture; the user folder is never read)'
    ninja -C "$build_dir" dcp-save-editor-tests dcp-save-page-tests dcp-inventory-editor-tests dcp-character-override-tests         dcp-character-integrity-tests dcp-appearance-online-tests dcp-runtime-overlay-tests dcp-launcher-tests dcp-build-parity-tests
    failed=0
    group_log=$(mktemp)
    # The store regression and the Appearance Editor after every import and restore must have run and passed.
    if ! run_test 'appearance store regression' "$build_dir/bin/dcp-save-editor-tests" appearance-store | tee "$group_log"; then failed=1; fi
    if ! run_test 'Save page tests' "$build_dir/bin/dcp-save-page-tests" | tee -a "$group_log"; then failed=1; fi
    for group in editor-appearance-store save-page-appearance; do
        grep -q "^GROUP|$group|PASS|" "$group_log" || { echo "FAIL: did not print GROUP|$group|PASS"; failed=1; }
    done
    rm -f "$group_log"
    run_test 'Character Editor quick groups' "$build_dir/bin/dcp-save-editor-tests" quick || failed=1
    run_test 'Inventory Editor tests' "$build_dir/bin/dcp-inventory-editor-tests" || failed=1
    run_test 'F3K8S character stat override tests' "$build_dir/bin/dcp-character-override-tests" || failed=1
    run_test 'Character Integrity tests' "$build_dir/bin/dcp-character-integrity-tests" || failed=1
    run_test 'online appearance tests' "$build_dir/bin/dcp-appearance-online-tests" || failed=1
    run_test 'supported-build parity tests' "$build_dir/bin/dcp-build-parity-tests" || failed=1
    run_test 'runtime file overlay tests' "$build_dir/bin/dcp-runtime-overlay-tests" || failed=1
    run_test 'Launcher UI language tests' "$build_dir/bin/dcp-launcher-tests" launcher-language || failed=1
    run_test 'Supported-build parity contract' "$build_dir/bin/dcp-build-parity-tests" contract || failed=1
    exit "$failed"
fi
if ((appearance_poses)); then
    step 'Building the issue #107 appearance test targets'
    ninja -C "$build_dir" -j 4 dcp-save-editor-tests dcp-appearance-online-tests dcp-build-parity-tests
    failed=0
    group_log=$(mktemp)
    if ! run_test 'issue #107 appearance groups' "$build_dir/bin/dcp-save-editor-tests" appearance-poses | tee "$group_log"; then failed=1; fi
    for group in editor-identity editor-looks editor-real-hooks editor-real-poses; do
        grep -q "^GROUP|$group|PASS|" "$group_log" || { echo "FAIL: did not print GROUP|$group|PASS"; failed=1; }
    done
    rm -f "$group_log"
    run_test 'online appearance tests' "$build_dir/bin/dcp-appearance-online-tests" || failed=1
    run_test 'supported-build parity tests' "$build_dir/bin/dcp-build-parity-tests" || failed=1
    exit "$failed"
fi
if ((android_storage)); then
    step 'Building the Android Game Storage tests'
    rm -f "$build_dir/bin/dcp-launcher-tests"
    ninja -C "$build_dir" -j 4 dcp-android-install-tests dcp-pkg-extract-tests dcp-launcher-tests
    keep_going=1
    run_test 'Android game installation and Game Storage tests' "$build_dir/bin/dcp-android-install-tests"
    run_test 'package unpacking tests' "$build_dir/bin/dcp-pkg-extract-tests"
    run_test 'launcher tests' "$build_dir/bin/dcp-launcher-tests"
    if command -v javac >/dev/null && command -v java >/dev/null; then
        run_test 'Android diagnostics tests (storage volumes, installer destinations)' android_diagnostics_tests
    else
        printf 'Android diagnostics tests: SKIPPED (no JDK)\n'
    fi
    run_android_java_compile
    if command -v pwsh >/dev/null; then
        run_test 'Android package validator tests' android_package_tests
    else
        printf 'Android package validator tests: SKIPPED (no PowerShell 7)\n'
    fi
    finish_tests
    exit 0
fi
if ((launcher)); then
    step 'Building the launcher tests'
    ninja -C "$build_dir" dcp-launcher-tests dcp-executable-identity-tests dcp-game-install-tests
    step 'Running the launcher tests'
    "$build_dir/bin/dcp-launcher-tests"
    step 'Running the canonical executable identity tests'
    "$build_dir/bin/dcp-executable-identity-tests"
    step 'Running the game installation tests'
    "$build_dir/bin/dcp-game-install-tests"
    exit 0
fi
if ((steam_deck_input)); then
    step 'Building the Steam Deck input tests'
    ninja -C "$build_dir" dcp-steam-deck-trackpad-tests dcp-mouse-tests dcp-cursor-tests dcp-touchscreen-steamos-tests dcp-sdl-compat-tests dcp-pad-face-tests dcp-pad-runtime-tests
    step 'Running the Steam Deck trackpad tests'
    "$build_dir/bin/dcp-steam-deck-trackpad-tests"
    step 'Running the mouse input tests'
    "$build_dir/bin/dcp-mouse-tests"
    step 'Running the cursor visibility tests'
    "$build_dir/bin/dcp-cursor-tests"
    step 'Running the SteamOS touchscreen tests'
    "$build_dir/bin/dcp-touchscreen-steamos-tests"
    step 'Running the SDL compat tests'
    "$build_dir/bin/dcp-sdl-compat-tests"
    step 'Running the Nintendo Controls tests'
    "$build_dir/bin/dcp-pad-face-tests"
    "$build_dir/bin/dcp-pad-runtime-tests"
    exit 0
fi
if ((vulkan_pipeline)); then
    step 'Building the Vulkan pipeline and presenter tests'
    ninja -C "$build_dir" dcp-gpu-compat-tests dcp-pipeline-cache-tests dcp-present-tests dcp-frame-pacing-tests
    step 'Running the GPU compatibility tests'
    "$build_dir/bin/dcp-gpu-compat-tests"
    step 'Running the pipeline cache tests'
    "$build_dir/bin/dcp-pipeline-cache-tests"
    step 'Running the present tests'
    "$build_dir/bin/dcp-present-tests"
    step 'Running the frame pacing tests'
    "$build_dir/bin/dcp-frame-pacing-tests"
    exit 0
fi
if ((vulkan_compatibility)); then
    failed=0
    vulkan_tests=(dcp-vertex-input-tests dcp-vulkan-compat-tests dcp-vulkan-compat-gpu-tests dcp-gpu-compat-tests dcp-pipeline-cache-tests
                  dcp-issue84-tests dcp-renderer-selection-tests dcp-opengl-backend-tests dcp-incident-tests)
    step 'Building the video core and the Vulkan compatibility tests'
    rm -f "${vulkan_tests[@]/#/$build_dir/bin/}"
    if ! ninja -C "$build_dir" -j 4 dcpgpu; then
        echo 'GROUP|vulkan-renderer-build|FAIL'
        exit 1
    fi
    echo 'GROUP|vulkan-renderer-build|PASS'
    ninja -C "$build_dir" -j 4 "${vulkan_tests[@]}"
    for name in "${vulkan_tests[@]}"; do
        run_test "$name" "$build_dir/bin/$name" || failed=1
    done
    exit "$failed"
fi
if ((native_frames)); then
    step 'Building the native high refresh rate tests'
    ninja -C "$build_dir" dcp-native-frames-tests dcp-frame-pacing-tests dcp-present-tests dcp-build-parity-tests
    failed=0
    run_test 'native high refresh rate tests (adaptive frame budget, VSync changes, interpolation, sites)' "$build_dir/bin/dcp-native-frames-tests" || failed=1
    run_test 'frame pacing tests (Frame rate setting, repeat cadence, limiter, native presentation wiring)' "$build_dir/bin/dcp-frame-pacing-tests" || failed=1
    run_test 'present tests (swapchain images, present mode, flip pacing)' "$build_dir/bin/dcp-present-tests" || failed=1
    run_test 'Supported-build parity contract' "$build_dir/bin/dcp-build-parity-tests" contract || failed=1
    exit "$failed"
fi
if ((character_highlight)); then
    step 'Building the Character Highlight tests'
    ninja -C "$build_dir" dcp-character-highlight-tests
    run_test 'Character Highlight tests (setting, F7 hotkey, atlas signature table, runtime image match, mask outline)' "$build_dir/bin/dcp-character-highlight-tests"
    exit
fi
if ((ai_cooking)); then
    step 'Building the AI Companion Cooking tests'
    rm -f "$build_dir/bin/dcp-ai-cooking-tests" "$build_dir/bin/dcp-build-parity-tests"
    ninja -C "$build_dir" -j 4 dcp-ai-cooking-tests dcp-build-parity-tests
    failed=0
    run_test 'AI Companion Cooking tests (simulated camps, native hooks, research images required, eight-build matrix)'         "$build_dir/bin/dcp-ai-cooking-tests" --require-images || failed=1
    if command -v python3 >/dev/null && [[ -f $root/build/image/v1.03/boot.bin ]]; then
        run_test 'cooking recipe catalog check' python3 -I "$root/tools/cooking_recipe_catalog.py" --check || failed=1
    else
        echo 'Cooking recipe catalog: SKIPPED (no python3 or no local CUSA10454 1.00 boot image)'
    fi
    run_test 'Supported-build parity contract' "$build_dir/bin/dcp-build-parity-tests" contract || failed=1
    exit "$failed"
fi
if ((cooking)); then
    failed=0
    run_test 'Linux build tree tests' bash "$root/tests/linux_build_tree_tests.sh" "$root" || failed=1
    run_test 'Linux compiler tests' bash "$root/tests/linux_compiler_tests.sh" "$root" || failed=1
    step 'Building the cooking tests'
    rm -f "$build_dir/bin/dcp-cooking-timer-tests" "$build_dir/bin/dcp-ai-cooking-tests" "$build_dir/bin/dcp-options-menu-tests" \
        "$build_dir/bin/dcp-build-parity-tests"
    ninja -C "$build_dir" -j 4 dcp-cooking-timer-tests dcp-ai-cooking-tests dcp-options-menu-tests dcp-build-parity-tests
    run_test 'Stop Cooking Timer tests (held decrement, camp observer, every build, integrity, online refusal)' \
        "$build_dir/bin/dcp-cooking-timer-tests" --require-images || failed=1
    run_test 'AI Companion Cooking tests (simulated camps, native hooks, research images required, eight-build matrix)' \
        "$build_dir/bin/dcp-ai-cooking-tests" --require-images || failed=1
    run_test 'Options menu tests' "$build_dir/bin/dcp-options-menu-tests" || failed=1
    run_test 'Supported-build parity contract' "$build_dir/bin/dcp-build-parity-tests" contract || failed=1
    exit "$failed"
fi
if ((aspect_ratio)); then
    failed=0
    aspect_tests=(dcp-true-aspect-tests dcp-ultrawide-tests dcp-advanced-camera-tests dcp-ultrawide-sides-tests dcp-options-menu-tests
                  dcp-touchscreen-steamos-tests dcp-touch-absolute-tests dcp-steam-deck-trackpad-tests dcp-mouse-tests dcp-cursor-tests
                  dcp-present-tests dcp-narrow-water-reader-tests dcp-launcher-tests dcp-build-parity-tests)
    run_test 'Linux build tree tests' bash "$root/tests/linux_build_tree_tests.sh" "$root" || failed=1
    run_test 'Linux compiler tests' bash "$root/tests/linux_compiler_tests.sh" "$root" || failed=1
    step 'Building the aspect ratio tests'
    rm -f "${aspect_tests[@]/#/$build_dir/bin/}"
    ninja -C "$build_dir" -j 4 "${aspect_tests[@]}"
    for name in "${aspect_tests[@]}"; do
        arguments=()
        case $name in
            dcp-true-aspect-tests) arguments=(--require-images) ;;
            dcp-launcher-tests) arguments=(true-aspect) ;;
            dcp-build-parity-tests) arguments=(contract) ;;
        esac
        run_test "$name" "$build_dir/bin/$name" "${arguments[@]}" || failed=1
    done
    exit "$failed"
fi
if ((character_integrity)); then
    failed=0
    integrity_tests=(dcp-character-integrity-tests dcp-character-override-tests dcp-savedata-tests dcp-cheats-tests dcp-inventory-editor-tests
                     dcp-leaderboard-tests dcp-boss-battle-telemetry-tests dcp-boss-battle-tests dcp-cooking-timer-tests dcp-ai-cooking-tests
                     dcp-save-editor-tests)
    run_test 'Linux build tree tests' bash "$root/tests/linux_build_tree_tests.sh" "$root" || failed=1
    run_test 'Linux compiler tests' bash "$root/tests/linux_compiler_tests.sh" "$root" || failed=1
    step 'Building the Character Integrity tests and the game side of them'
    rm -f "${integrity_tests[@]/#/$build_dir/bin/}"
    ninja -C "$build_dir" -j 4 "${integrity_tests[@]}" CMakeFiles/dragons_crown_pro.dir/src/boss_battle_telemetry_service.cpp.o \
        CMakeFiles/dragons_crown_pro.dir/src/boss_battle_hook.c.o CMakeFiles/dragons_crown_pro.dir/src/cheat_hooks.cpp.o
    lobby_url=${DCP_INTEGRITY_LOBBY:-${DCP_TEST_LOBBY:-}}
    run_test 'Development lobby lifecycle tests' bash "$root/tests/dev_lobby_tests.sh" "$root" || failed=1
    # shellcheck source=_dev_lobby.sh
    . "$root/tools/_dev_lobby.sh"
    if [[ -n $lobby_url ]]; then
        echo "Development lobby: $lobby_url (started by tools/test.ps1 and reached through its bridge)"
    elif ! dev_lobby_available; then
        echo 'Development lobby: none (no DCP_TEST_LOBBY and no Node.js 22.13 or later); the Tower of Mirages Worker group will not run'
    elif start_dev_lobby "$root"; then
        lobby_url=$dev_lobby_url
    else
        echo "Development lobby: $dev_lobby_error"
        failed=1
    fi
    for name in "${integrity_tests[@]}"; do
        arguments=()
        case $name in
            dcp-cooking-timer-tests|dcp-ai-cooking-tests) arguments=(--require-images) ;;
            dcp-save-editor-tests) arguments=(crc) ;;
        esac
        if [[ $name == dcp-character-integrity-tests && -n $lobby_url ]]; then
            DCP_TEST_LOBBY=$lobby_url run_test "$name" "$build_dir/bin/$name" || failed=1
        else
            run_test "$name" "$build_dir/bin/$name" "${arguments[@]}" || failed=1
        fi
    done
    stop_dev_lobby
    exit "$failed"
fi
if ((manual_visual)); then
    step 'Building the launcher manual visual tests'
    ninja -C "$build_dir" dcp-launcher-tests
    step 'Running the launcher manual visual tests'
    "$build_dir/bin/dcp-launcher-tests" manual-visual
    exit 0
fi
if ((localization)); then
    step 'Building the localization and text tests'
    ninja -C "$build_dir" dcp-launcher-tests dcp-text-tests
    step 'Running the launcher localization tests'
    "$build_dir/bin/dcp-launcher-tests" localization
    step 'Running the text tests'
    "$build_dir/bin/dcp-text-tests"
    exit 0
fi
if ((korean)); then
    step 'Building the Korean Menu & Subtitles tests'
    ninja -C "$build_dir" dcp-korean-localization-tests dcp-launcher-tests dcp-build-parity-tests dcp-text-tests
    step 'Running the Korean localization tests (profiles, corpus, Hangul atlas and glyph table)'
    "$build_dir/bin/dcp-korean-localization-tests"
    step 'Running the Korean launcher tests (language lists, saved Korean, Europe profile, voice choices)'
    "$build_dir/bin/dcp-launcher-tests" korean
    step 'Running the Korean build parity tests (contract, Europe profile, real USA corpus and glyph table)'
    "$build_dir/bin/dcp-build-parity-tests" korean
    step 'Running the text tests (Noto Sans KR only for the port Korean)'
    "$build_dir/bin/dcp-text-tests"
    exit 0
fi
step 'Building'
targets=()
((test_only)) || targets+=(dragons_crown_pro)
((test)) && targets+=(dcp-launcher-tests dcp-launcher-startup-tests dcp-korean-localization-tests dcp-runtime-overlay-tests dcp-runtime-file-io-tests dcp-appearance-online-tests dcp-save-editor-tests dcp-save-page-tests dcp-inventory-editor-tests dcp-character-override-tests dcp-character-integrity-tests dcp-test-progress-tests dcp-discord-tests dcp-build-diagnostics-tests dcp-executable-identity-tests dcp-game-install-tests dcp-build-parity-tests dcp-default-message-tests dcp-feature-sites-tests dcp-trophy-tests dcp-trophy-notice-tests dcp-incident-tests dcp-incident-upload-tests dcp-cheats-tests dcp-kraken-fix-tests dcp-party-pass-guard-tests dcp-native-frames-tests dcp-touch-absolute-tests dcp-voice-tests dcp-system-type-tests dcp-party-tests dcp-thread-lifecycle-tests dcp-comms-tests dcp-comms-session-tests dcp-comms-session-runtime-tests dcp-comms-wheel-ui-tests dcp-runtime-tests dcp-sigpipe-tests dcp-text-tests dcp-savedata-tests dcp-tiling-tests dcp-renderer-selection-tests dcp-opengl-backend-tests dcp-opengl-perf-tests dcp-cursor-tests dcp-mouse-tests dcp-touchscreen-steamos-tests dcp-steam-deck-trackpad-tests dcp-window-tests dcp-sdl-compat-tests dcp-pad-face-tests dcp-pad-runtime-tests dcp-present-tests dcp-frame-pacing-tests dcp-copy-pool-tests dcp-irq-controller-tests dcp-options-menu-tests dcp-amd-water-tests dcp-pipeline-cache-tests dcp-gpu-compat-tests dcp-vulkan-compat-tests dcp-vulkan-compat-gpu-tests dcp-vertex-input-tests dcp-issue84-tests dcp-water-diag-tests dcp-narrow-water-reader-tests dcp-ultrawide-tests dcp-advanced-camera-tests dcp-true-aspect-tests dcp-ai-cooking-tests dcp-cooking-timer-tests dcp-ultrawide-sides-tests dcp-isa-tests dcp-guest-cpu-tests dcp-guest-hook-call-tests dcp-videoout-tests dcp-srt-program-tests dcp-equeue-boot-tests dcp-vulkan-smoke-model-tests dcp-android-host-model-tests dcp-android-pad-tests dcp-pixel-diag-tests dcp-audio-frames-tests dcp-crypto-tests dcp-android-install-tests dcp-pkg-extract-tests dcp-module-history-tests dcp-update-tests dcp-update-network-tests dcp-net-tests dcp-online-hle-tests dcp-online-builds-tests dcp-skip-offers-tests dcp-item-attack-cap-tests dcp-skip-intro-tests dcp-character-highlight-tests dcp-gallery-unlock-tests dcp-endgame-unlocks-tests dcp-boss-battle-tests dcp-boss-battle-text-tests dcp-boss-battle-record-tests dcp-boss-battle-telemetry-tests dcp-leaderboard-tests dcp-boss-battle-menu-tests dcp-boss-battle-online-tests dcp-boss-battle-visitor-lifecycle-tests dcp-boss-battle-handoff-tests dcp-boss-battle-early-story-handoff-tests dcp-early-story-tests dcp-menu-buttons-tests dcp-exit-game-tests dcp-title-layout-tests dcp-rtc-tests dcp-simulate-crash-tests dcp-fatal-stop-tests dcp-sampler-lifetime-tests)
# A validation reports every compile error of the run, not only the first.
ninja -C "$build_dir" ${DCP_VALIDATION_CHILD:+-k 0} "${targets[@]}"
loader=$build_dir/bin/dragons_crown_pro
if ((!test_only)); then
    [[ -x $loader ]] || die "Missing $loader"
    if [[ -f $build_dir/generated/dcp_build_id.txt ]]; then cat "$build_dir/generated/dcp_build_id.txt"; fi
fi

if ((test)); then
    keep_going=1
    failure_logs=$root/build/test-history/failures
    mkdir -p "$failure_logs"
    rm -f -- "$failure_logs"/linux-*.log
    images=()
    ((${DCP_REQUIRE_IMAGES:-0})) && images=(--require-images)
    start_editor
    run_test 'build.sh test-run function tests (a failing group does not hide the others, the summary, an unfinished editor run)' bash "$root/tests/build_sh_tests.sh" "$root"
    run_test 'Linux build tree tests (toolchain identity, failed configure, every selector)' bash "$root/tests/linux_build_tree_tests.sh" "$root"
    run_test 'Linux compiler tests (discovery, network and launcher scripts without g++, no compiler at all)' bash "$root/tests/linux_compiler_tests.sh" "$root"
    run_test 'development lobby and WSL relay lifecycle tests (normal end, failure, signals, busy port, independent runs)' bash "$root/tests/dev_lobby_tests.sh" "$root"
    run_test 'validation report tests (tools/_validation.sh on synthetic steps: results, logs, redaction, timeout, interruption)' bash "$root/tests/validation_sh_tests.sh" "$root"
    run_test 'launcher tests' "$build_dir/bin/dcp-launcher-tests"
    run_test 'launcher startup without Vulkan tests' "$build_dir/bin/dcp-launcher-startup-tests"
    run_test 'Korean localization tests (USA and Europe profiles, corpus, Hangul atlas and glyph table)' "$build_dir/bin/dcp-korean-localization-tests"
    run_test 'unsupported-build diagnostics tests' "$build_dir/bin/dcp-build-diagnostics-tests"
    run_test 'canonical executable identity tests' "$build_dir/bin/dcp-executable-identity-tests"
    run_test 'RecompLauncher manifest tests' run_manifest_tests
    run_test 'game installation tests' "$build_dir/bin/dcp-game-install-tests"
    run_test 'build feature parity tests (contract, update parity, mappings, unknown builds)' "$build_dir/bin/dcp-build-parity-tests"
    run_test 'feature locator tests (Cheats, Voice Language, True Ultrawide)' "$build_dir/bin/dcp-feature-sites-tests"
    run_test 'trophy tests' "$build_dir/bin/dcp-trophy-tests"
    run_test 'trophy notification tests' "$build_dir/bin/dcp-trophy-notice-tests"
    run_test 'bug report tests' "$build_dir/bin/dcp-incident-tests"
    run_test 'cheat tests' "$build_dir/bin/dcp-cheats-tests"
    run_test 'Kraken crash fix tests' "$build_dir/bin/dcp-kraken-fix-tests"
    run_test 'Party pass guard tests' "$build_dir/bin/dcp-party-pass-guard-tests"
    run_test 'native high refresh rate tests (telemetry with no variable)' "$build_dir/bin/dcp-native-frames-tests"
    run_test 'Touchscreen mode tests' "$build_dir/bin/dcp-touch-absolute-tests"
    run_test 'Voice Language tests (player, resurrected characters, narrator, NPCs, enemies, allies)' "$build_dir/bin/dcp-voice-tests"
    run_test 'online System type hook tests' "$build_dir/bin/dcp-system-type-tests"
    run_test 'online party snapshot tests' "$build_dir/bin/dcp-party-tests"
    run_test 'Comms Wheel tests' "$build_dir/bin/dcp-comms-tests"
    run_test 'Comms Wheel session tests (rules, telemetry batching, the real send entry point)' "$build_dir/bin/dcp-comms-session-tests"
    run_test 'Comms Wheel production send tests (one accepted send, one count)' "$build_dir/bin/dcp-comms-session-runtime-tests"
    run_test 'Comms Wheel UI tests (input glue, layout, key binding)' "$build_dir/bin/dcp-comms-wheel-ui-tests"
    run_test 'Discord Rich Presence tests' "$build_dir/bin/dcp-discord-tests"
    run_test 'runtime tests (memory, fibers)' "$build_dir/bin/dcp-runtime-tests"
    run_test 'text tests (text dialog, system font set)' "$build_dir/bin/dcp-text-tests"
    run_test 'save-data tests (mounts, Japanese startup save hook, online integrity save)' "$build_dir/bin/dcp-savedata-tests"
    run_test 'runtime file overlay tests (borrowed patch data, read observer, swapped data)' "$build_dir/bin/dcp-runtime-overlay-tests"
    run_test 'runtime file I/O tests (offsets past 4 GiB, an archive served shorter than its file, a descriptor shared by threads)' "$build_dir/bin/dcp-runtime-file-io-tests"
    if ((test_only)); then
        printf 'Headless boot tests: SKIPPED (--test-only does not build the game executable)\n'
    else
        jp_interface=(--interface-offset 0x120d5b800 --interface-bytes 11498668)
        step 'Running the DCP-YE8YUH JP boot reaches title tests (headless)'
        headless_boot CUSA07001-1.02 --name 'DCP-YE8YUH JP 1.02 Skip Intro on' --voice japanese --skip-intro 1 --original-archives "${jp_interface[@]}"
        headless_boot CUSA07001-1.02 --name 'DCP-YE8YUH JP 1.02 Skip Intro off' --voice japanese --skip-intro 0 --original-archives --timeout 140 "${jp_interface[@]}"
        headless_boot CUSA07001-1.00 --name 'JP 1.00 original archive' --voice japanese --skip-intro 1 --original-archives "${jp_interface[@]}"
        headless_boot CUSA07001-1.03 --name 'JP 1.03 installed archive' --voice default --skip-intro 1
        headless_boot CUSA10454-1.00 --name 'USA 1.00 control' --voice default --skip-intro 1 --seed-save-local
    fi
    run_test 'online appearance tests (recipe, room session, remote textures, seat-aware hooks)' "$build_dir/bin/dcp-appearance-online-tests"
    run_test 'test progress reporter tests' "$build_dir/bin/dcp-test-progress-tests"
    run_test 'F3K8S character stat override tests' "$build_dir/bin/dcp-character-override-tests"
    if [[ -n ${DCP_INTEGRITY_LOBBY:-} ]]; then
        DCP_TEST_LOBBY=$DCP_INTEGRITY_LOBBY run_test 'Character Integrity tests' "$build_dir/bin/dcp-character-integrity-tests"
    else
        run_test 'Character Integrity tests' "$build_dir/bin/dcp-character-integrity-tests"
    fi
    run_test 'Save page tests' "$build_dir/bin/dcp-save-page-tests"
    run_test 'Inventory Editor tests' "$build_dir/bin/dcp-inventory-editor-tests"
    run_test 'cursor visibility tests' "$build_dir/bin/dcp-cursor-tests"
    run_test 'mouse input tests (full mouse rebinding, Pointer Control Hold / Always On, Steam Deck trackpad behavior, touchscreen behavior, controller ownership)' "$build_dir/bin/dcp-mouse-tests"
    run_test 'SteamOS touchscreen tests (Gamescope routing, touchpad mapping, synthetic mouse suppression, mouse/trackpad regression)' "$build_dir/bin/dcp-touchscreen-steamos-tests"
    run_test 'Steam Deck trackpad tests (native touchpad, automatic pointer, click routing, mouse/controller/touchscreen regression)' "$build_dir/bin/dcp-steam-deck-trackpad-tests"
    run_test 'window fit tests' "$build_dir/bin/dcp-window-tests"
    run_test 'SDL compat tests (Proton/Wine HIDAPI default)' "$build_dir/bin/dcp-sdl-compat-tests"
    run_test 'Nintendo Controls tests (DCP-AJXDPZ: face buttons for every device identity, no double swap)' "$build_dir/bin/dcp-pad-face-tests"
    run_test 'Nintendo Controls runtime tests (DCP-AJXDPZ: the real runtime_pad.c on fake SDL gamepads)' "$build_dir/bin/dcp-pad-runtime-tests"
    run_test 'Options menu tests (chord, close gate, live and restart settings, dcp.ini, Online Play lock)' "$build_dir/bin/dcp-options-menu-tests"
    run_test 'AMD water workaround tests (vendor defaults, no hotkey)' "$build_dir/bin/dcp-amd-water-tests"
    run_test 'pipeline cache tests (seal, identity, warm-up mode, recovery, build gate)' "$build_dir/bin/dcp-pipeline-cache-tests"
    run_test 'GPU compatibility tests (interpolation route, integer fix, dynamic state, feedback loop, mixed samples)' "$build_dir/bin/dcp-gpu-compat-tests"
    run_test 'Vulkan compatibility tests (profiles, API negotiation, extension equivalents, fallbacks, synchronization2 conversion, render pass emulation, probe, launcher row)' "$build_dir/bin/dcp-vulkan-compat-tests"
    run_test 'Vulkan compatibility GPU tests (headless render pass, legacy barrier, descriptor set, rect/quad list tessellation fallbacks, quad list interpolation on both quad routes and the menu overlay draw sequences in every vertex input mode on this GPU; SKIPPED without one)' "$build_dir/bin/dcp-vulkan-compat-gpu-tests"
    run_test 'vertex input tests (production selection, pipeline key, prepared draws, cache entries, Vulkan commands and draw sequences; no device)' "$build_dir/bin/dcp-vertex-input-tests"
    run_test 'Issue #84 Adreno regression tests (feedback snapshot fallback, provoking pass break, static pipeline key audit, cache invalidation, diagnostics, clip distance forwarding, quad list route, vertex input route)' "$build_dir/bin/dcp-issue84-tests"
    run_test 'water diagnostics tests (AMD only, deduplication, cap)' "$build_dir/bin/dcp-water-diag-tests"
    run_test 'narrow water reader tests' "$build_dir/bin/dcp-narrow-water-reader-tests"
    run_test 'True Ultrawide hook tests' "$build_dir/bin/dcp-ultrawide-tests"
    run_test 'Advanced Camera tests' "$build_dir/bin/dcp-advanced-camera-tests"
    run_test 'True Aspect Ratio tests' "$build_dir/bin/dcp-true-aspect-tests" "${images[@]}"
    run_test 'AI Companion Cooking tests' "$build_dir/bin/dcp-ai-cooking-tests" "${images[@]}"
    run_test 'Stop Cooking Timer tests' "$build_dir/bin/dcp-cooking-timer-tests" "${images[@]}"
    run_test 'True Ultrawide side area tests' "$build_dir/bin/dcp-ultrawide-sides-tests"
    run_test 'module history tests (crash report)' "$build_dir/bin/dcp-module-history-tests"
    run_test 'MOVBE, BMI1 and LZCNT tests' "$build_dir/bin/dcp-isa-tests"
    run_test 'guest CPU self-tests (synthetic x86-64 routines through guest_cpu.h, native backend)' "$build_dir/bin/dcp-guest-cpu-tests"
    run_test 'guest hook call adapter tests (GUEST_CALL native and translated, stack and xmm arguments)' "$build_dir/bin/dcp-guest-hook-call-tests"
    run_test 'Android libSceVideoOut port state tests (handle lifecycle, output mode, buffer attribute)' "$build_dir/bin/dcp-videoout-tests"
    run_test 'portable SRT walker program tests (pointer chains, integer ops, unreadable memory, malformed programs)' "$build_dir/bin/dcp-srt-program-tests"
    run_test 'portable equeue and Android boot runtime tests' "$build_dir/bin/dcp-equeue-boot-tests"
    run_test 'Android Vulkan smoke model tests (pattern, pixel readback reference, swapchain lifecycle decisions)' "$build_dir/bin/dcp-vulkan-smoke-model-tests"
    run_test 'Android host model tests (game surface ownership, cancellable guest waits, committed buffer arenas, performance hint sessions)' "$build_dir/bin/dcp-android-host-model-tests"
    run_test 'Android pad tests (guest pad handle, on-screen controller without a gamepad, taps, merge with a gamepad)' "$build_dir/bin/dcp-android-pad-tests"
    run_test 'pixel diagnostics tests (pixel stats, format conversion, row pitch, sample cap, pre-rotation)' "$build_dir/bin/dcp-pixel-diag-tests"
    run_test 'audio frames tests (8-channel mapping, volume, stereo fold, the Android sink ring)' "$build_dir/bin/dcp-audio-frames-tests"
    run_test 'crypto tests (SHA-1, SHA-256, HMAC, AES and RSA known answers on the platform backend)' "$build_dir/bin/dcp-crypto-tests"
    run_test 'Android game installation and Game Storage tests (stages, every build, invalid packages, cancellation, existing install kept, volumes, moves, recovery)' "$build_dir/bin/dcp-android-install-tests"
    run_test 'package unpacking tests (AES-XTS against the earlier algorithm, synthetic fake package, pipelined and sequential extraction, cancellation, failures)' "$build_dir/bin/dcp-pkg-extract-tests"
    if command -v javac >/dev/null && command -v java >/dev/null; then
        run_test 'Android diagnostics tests (numbered session logs, export, execution environment detection)' android_diagnostics_tests
    else
        printf 'Android diagnostics tests: SKIPPED (no JDK)\n'
    fi
    run_android_java_compile
    if command -v pwsh >/dev/null; then
        run_test 'Android log collection tests (device choice, session log names, crash buffer selection, numbered collections)' android_logs_tests
        run_test 'Android package validator tests (system libraries, packaged libraries, API 30 stubs)' android_package_tests
        run_test 'Android device deploy tests (signing preflight, device choice, APK checks, verified transfer)' android_device_tests
    else
        printf 'Android log collection tests: SKIPPED (no PowerShell 7)\n'
    fi
    run_test 'tiling tests (GPU tile layouts and addresses)' "$build_dir/bin/dcp-tiling-tests"
    run_test 'renderer selection tests' "$build_dir/bin/dcp-renderer-selection-tests"
    run_test 'OpenGL backend tests (detiler, emitted GLSL through glslang, no context)' "$build_dir/bin/dcp-opengl-backend-tests"
    run_test 'updater tests (versions, release JSON, SHA-256, ZIP safety, staging and rollback)' "$build_dir/bin/dcp-update-tests"
    run_test 'RTC tests (Win32 file time)' "$build_dir/bin/dcp-rtc-tests"
    run_test 'Skip Offer tests (synthetic and local boot images)' "$build_dir/bin/dcp-skip-offers-tests"
    run_test 'item attack cap tests' "$build_dir/bin/dcp-item-attack-cap-tests"
    run_test 'Skip Intro tests (startup logos, opening movie, first boot, title transition, all builds)' "$build_dir/bin/dcp-skip-intro-tests"
    run_test 'Character Highlight tests (setting, F7 hotkey, atlas signature table, runtime image match)' "$build_dir/bin/dcp-character-highlight-tests"
    run_test 'gallery unlock tests' "$build_dir/bin/dcp-gallery-unlock-tests"
    run_test 'endgame unlocks tests' "$build_dir/bin/dcp-endgame-unlocks-tests"
    run_test 'boss battle tests' "$build_dir/bin/dcp-boss-battle-tests"
    run_test 'boss battle text tests' "$build_dir/bin/dcp-boss-battle-text-tests"
    run_test 'boss battle record tests' "$build_dir/bin/dcp-boss-battle-record-tests"
    run_test 'boss battle telemetry tests' "$build_dir/bin/dcp-boss-battle-telemetry-tests"
    run_test 'leaderboards tests' "$build_dir/bin/dcp-leaderboard-tests"
    run_test 'boss battle menu tests' "$build_dir/bin/dcp-boss-battle-menu-tests"
    run_test 'boss battle online tests' "$build_dir/bin/dcp-boss-battle-online-tests"
    run_test 'boss battle visitor lifecycle tests' "$build_dir/bin/dcp-boss-battle-visitor-lifecycle-tests"
    run_test 'boss battle handoff tests' "$build_dir/bin/dcp-boss-battle-handoff-tests"
    run_test 'boss battle early story handoff tests' "$build_dir/bin/dcp-boss-battle-early-story-handoff-tests"
    run_test 'early story tests' "$build_dir/bin/dcp-early-story-tests"
    run_test 'default message tests' "$build_dir/bin/dcp-default-message-tests"
    run_test 'menu buttons tests' "$build_dir/bin/dcp-menu-buttons-tests"
    run_test 'Exit Game tests' "$build_dir/bin/dcp-exit-game-tests"
    run_test 'title layout tests' "$build_dir/bin/dcp-title-layout-tests"
    run_test 'simulated crash trigger tests' "$build_dir/bin/dcp-simulate-crash-tests"
    run_test 'DCP-B6DQLU sampler lifetime tests (no sampler destroyed while the GPU may still use it)' "$build_dir/bin/dcp-sampler-lifetime-tests"
    run_test "online build tests (every supported build's online imports, one lobby game, cheat lock)" "$build_dir/bin/dcp-online-builds-tests"
    wait_editor
    # These measure real time (timeouts, pacing, signals), so nothing runs beside them.
    run_test 'DCP-YYM3TL online Inn report-adventurers thread lifecycle tests' "$build_dir/bin/dcp-thread-lifecycle-tests"
    run_test 'SIGPIPE tests (a closed peer fails the write, not the process)' "$build_dir/bin/dcp-sigpipe-tests"
    run_test 'DCP-B6DQLU GPU fatal stop tests (status 23 after a drained log; child processes only)' "$build_dir/bin/dcp-fatal-stop-tests"
    run_test 'present tests (swapchain images, present mode, flip pacing)' "$build_dir/bin/dcp-present-tests"
    run_test 'frame pacing tests (Frame rate setting, repeat cadence, limiter)' "$build_dir/bin/dcp-frame-pacing-tests"
    run_test 'copy pool tests' "$build_dir/bin/dcp-copy-pool-tests"
    run_test 'IRQ controller tests (concurrent first use of every interrupt, handler order, shared instance)' "$build_dir/bin/dcp-irq-controller-tests"
    run_test 'OpenGL fast path tests (write watch with real faults, state tracker, stream ring, no context)' "$build_dir/bin/dcp-opengl-perf-tests"
    run_test 'updater network tests (504, dropped connections, stalls, redirects, retries on a loopback server)' "$build_dir/bin/dcp-update-network-tests"
    run_test 'online tests (JSON, identity, STUN, peer transport over loopback)' "$build_dir/bin/dcp-net-tests"
    run_test 'online HLE tests (needs DCP_TEST_LOBBY; skipped without it)' "$build_dir/bin/dcp-online-hle-tests"
    check_editor
    finish_tests
fi

((test_only)) && exit 0
((keep_image)) || update_image
printf '\nBuilt %s\n' "$loader"
((run)) || exit 0
cd -- "$(dirname -- "$loader")"
exec "$loader" "${loader_args[@]}"
