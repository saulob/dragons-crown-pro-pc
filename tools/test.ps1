<#
.SYNOPSIS
  Builds and runs the current development focus; with -Full, every suite and the supported-build parity summary, the gate to pass before
  committing parity work: no window, no game launch, no production network (a development lobby on loopback at most).
.PARAMETER SkipLinux
  Does not run the Linux tests through WSL.
.PARAMETER AndroidAll
  The whole Android validation, one step after another: prerequisites, the Android tests, the four Debug packages (ARM64,
  ARM64 + FEX, ARM64 + FEX + GPU, x86_64), the signed ARM64 Release and its final APK checks. A failed step does not stop
  the independent ones. No device, install or launch.
.PARAMETER All
  The incremental Windows build, the incremental Linux build through WSL, the -Full tests on both and the Android builds
  of -AndroidAll, with one report.
.PARAMETER ValidationReport
  Only the tests of the validation reports, in this PowerShell, in Windows PowerShell 5.1 and in WSL. Nothing is compiled.
.PARAMETER FullValidationFix
  Only the suites of the A7C9E4 regression fix: the launcher static gate (TRG patch chain), the Character Integrity tests, the
  ANGLE dependency tests, the bug report tests (log scrubber privacy), the test runner tests (failure accounting) and the
  validation report tests. Builds only the two C++ test executables. No game, no window, no Android build.
.PARAMETER AndroidTests
  The Android test groups on their own (part of -AndroidAll).
.PARAMETER Verbose
  Prints every build and test line in the terminal. Without it the terminal shows one progress area and a report; the
  complete output is under build\logs\validation (latest\summary.txt, latest\validation.log).
.PARAMETER Full
  Runs the complete release and parity test matrix across all registered suites (for CODE REVIEW FINAL), with every group the
  focused selectors require on Windows and on Linux. Exit code 3 (INCOMPLETE) means that nothing failed but a required part
  did not run; it is never a pass. Without -Full or a
  specific focused switch, tools\test.ps1 runs only the current default development focus. The Character Editor release
  groups and the Linux groups run beside the other Windows groups. The Linux scripts all use one UbuntuBuild build
  (dcp/test), so they take turns.
.PARAMETER FullSequential
  The same groups as -Full, strictly one after another and with the Character Editor groups in one process: the diagnostic
  fallback when a failure could come from groups running side by side.
.PARAMETER BossBattleOnline
  Builds and runs only the Boss Battle Online focused suites (visitor lifecycle, handoff, Early Story handoff, Boss Battle Online, Boss Battle, Boss
  Battle menu, Early Story, feature locators, build parity) and reports their result alone.
.PARAMETER BossBattleTelemetry
  Builds and runs only the Share Boss Battle Statistics suites (telemetry events, per-attempt integrity, delivery queue and
  retries; the Boss Battle, Boss Battle Online, record and menu suites it touches; the launcher setting) and the Worker
  suites of the Boss Battle counters, results, dashboard and sessions, and reports their result alone.
.PARAMETER Leaderboards
  Builds and runs only the Leaderboards suites (the page's boards, filters, answers, local records and answer cache; the
  Statistics and Leaderboards consents of the result queue; the launcher page in headless frames; the Combat Statistics
  attribution and the host's remote totals for a guest, including the private room attribute) and the Worker suites of
  the leaderboards and shared results, and reports their result alone.
.PARAMETER EarlyStorySession
  Builds and runs only the DCP-7G8RZV Early Story transition and session regression (the early-story-session group of
  dcp-net-tests) and the Early Story Online tests, and reports their result alone.
.PARAMETER LauncherRenderer
  Builds and runs only the DCP-RFWKVY launcher renderer regression (the renderer group of dcp-launcher-tests: Direct3D 11
  with the issue #45 module pins, software fallback, present stall telemetry, frame cap) and the issue #109 interrupted
  renderer start (the startup group of dcp-launcher-tests and dcp-launcher-startup-tests), and reports their result alone.
  The normal run includes the same groups.
.PARAMETER RecompLauncher
  Builds and runs the headless launcher, updater and manifest tests on Windows and, through WSL, tools/build.sh --recomplauncher. Requires Python and the official schema (DCP_RECOMPLAUNCHER_SCHEMA or cache\recomplauncher\recomplauncher.schema.json).
.PARAMETER RecompLauncherBuildDir
  Use an existing Ninja build directory for the RecompLauncher tests.
.PARAMETER HeadlessCli
  Builds and runs only the headless command interface (the headless-cli group of dcp-launcher-tests: --install and --check-game
  parsing, reports and read-only guarantees on synthetic folders, the no-window contract, and the saved Controller prompts and
  Arachnophobia Safe Mode of a skipped launcher) and, through WSL, the syntax-only Linux compile of the portable launcher
  sources. No game, no window and no real game data. The normal run includes the same group.
.PARAMETER LauncherLobby
  Builds and runs only the unified Lobby launcher tests (the lobby command of dcp-launcher-tests: client identification, the three
  filters and their counts, project icons, Friends rows, display scales and phone layouts) and, through WSL, tools/build.sh
  --launcher. No game, no window and no network. The normal run includes the same groups.
.PARAMETER DriverPage
  Builds and runs only the Android Drivers page launcher tests (the driver-page command of dcp-launcher-tests: driver selection,
  the GPU Memory Mode list in portrait and landscape by touch and controller) and, through WSL, tools/build.sh --launcher. No
  game, no window and no device. The normal run includes the same tests.
.PARAMETER CharacterHighlight
  Builds and runs only the Character Highlight tests on Windows and, through WSL, tools/build.sh --character-highlight. No game,
  no window and no GPU. The -Full run includes the same tests.
.PARAMETER GameInstall
  Builds and runs the headless installation and version management tests on Windows and on a configured Linux build in WSL.
  The tests use synthetic installations in isolated temporary directories.
.PARAMETER EditorTranslation
  Builds and runs only the Character Editor + translation overlay regression (the appearance-translation group of
  dcp-save-editor-tests: custom looks composed on the translated DRACRO.CPK for every supported build and language) and
  reports its result alone. The normal run includes the same group and folds it into the release matrix.
.PARAMETER EditorRelease
  Builds and runs only the Character Editor release gate on Windows (the release groups of dcp-save-editor-tests, the runtime file
  overlay suite and the online appearance suite) and, through WSL, the same groups on Linux (tools/build.sh --editor, which
  builds only those test targets, never the game), then prints the Windows/Linux Editor parity. The normal run includes the
  same groups on both platforms.
.PARAMETER SavePage
  Builds and runs the Save page tests (PS3 layout versions 36 and 38, RPCS3 decrypted saves without PARAM.PFD, encrypted
  imports, folders, ZIPs and single files of any .DAT name, conversion mutation tests, backup and restore safety, the full
  backup list of every region with its filters, Import backup and restore across regions, the Windows and Linux chooser
  filters and UI text), the Character Editor quick groups, the Inventory Editor tests, the character stat override tests,
  the save-data tests, the Character Integrity tests, the launcher language tests and the supported-build parity
  contract on Windows and through WSL (tools/build.sh --save-page). Every PS3 and backup group must report PASS on both
  platforms. No game build, no window, no file chooser. The full run includes the same coverage.
.PARAMETER AppearancePoses
  Builds and runs the issue #107 appearance regression on Windows and through WSL (tools/build.sh --appearance-poses): the
  effect, Teleport and thrown weapon hooks on synthetic and local boot images (missing, repeated, cut and foreign
  signatures too), the part tables, pieces shared by several parts (synthetic), part ownership in the poses of the real
  atlases of the six classes, in every native palette and with the looks of the reports (the Fighter's motion blurs
  included), the effects of every atlas, the cache renewal, the thrown weapon textures, weapons that outlive their player
  online, the online appearance tests and the supported-build parity tests. -EditorRelease and -Full include the same groups.
.PARAMETER AppearanceStore
  Builds and runs the appearance store regression (the editor-appearance-store group of dcp-save-editor-tests: a synthetic
  version 3 store in the Summer Collection launchers' layout (tests\appearance_store_fixture.h, encoded apart from the
  launcher) read whole and written back byte for byte, missing, empty, unreadable, newer, truncated and garbled stores,
  records left out one by one, the copy kept before a recovery and its failure, read and write failures, Apply / Discard /
  reopen and every Appearance action of the six classes, rollback byte for byte and the file state both stores re-read
  after it (recovered, unreadable and missing files), the game process reading what it can; the save-page-appearance group of dcp-save-page-tests: the Appearance Editor after Import PS4, PS3, RPCS3 layouts
  36 and 38, Import backup across regions and Restore backup), the Character Editor quick groups, the Inventory Editor,
  character stat override, Character Integrity, online appearance and runtime overlay suites, the launcher language
  group and the supported-build parity contract on Windows and through WSL (tools/build.sh --appearance-store). No game
  build, no window, no real appearance file: the user folder is never read or written.
.PARAMETER WizardHoodStyle
  Builds the focused Appearance Editor, online appearance, integrity and overlay suites and the changed production objects.
  Runs the suites in an isolated temporary directory. Use -WizardHoodBuildDir to select an existing Ninja configuration.
.PARAMETER CharacterIntegrity
  Builds and runs only the Character Integrity tests (dcp-character-integrity-tests: online_integrity.dat, bits, save keys,
  Editor Apply classification, the Appearance Editor never marking, character_overrides.dat backfill, hello field), the stat
  override tests (an override belongs to its character's identity), the save-data tests (the campaign save a cheat
  marks, Boss Battle isolation), the cheat tests (cheat use signal, Online Play lock), the Inventory Editor tests, the
  Leaderboards and Boss Battle telemetry tests (character snapshot, DATA slot copies, stage eligibility), the Boss Battle
  tests (the campaign in memory), the Worker tests (integrity_flags, clean_online_required, dashboard), the production
  sources compiled without a warning, and the same suites on Linux (WSL), and reports their result alone. No game, no
  window. -SkipLinux leaves the Linux part out. The normal run includes the suites.
.PARAMETER InventoryEditor
  Builds and runs only the Inventory Editor tests (dcp-inventory-editor-tests: item records, catalog, edits and their safety
  checks, Apply / Discard, navigation, page structure and Portuguese text, on synthetic saves and read-only copies of local
  saves) and the quick groups of dcp-save-editor-tests, and reports their result alone. No game, no window.
  The normal run includes both.
.PARAMETER VulkanCompatibility
  Builds and runs only the Vulkan compatibility and unified Renderer regression (dcp-vulkan-compat-tests: profiles, API
  negotiation, extension equivalents, fallback selection, synchronization2 conversion, render pass emulation, probe and
  Renderer row on synthetic devices; dcp-vulkan-compat-gpu-tests: headless execution of the render pass, legacy barrier
  and descriptor set fallbacks, rect and quad lists through the generated tessellation shaders and the float
  controls query and the menu overlay's draw sequences in every vertex input mode against computed pixels on this
  machine's GPU, SKIPPED without one; dcp-vertex-input-tests: the renderer's vertex input selection, pipeline key,
  prepared draws, cache entries and Vulkan calls; dcp-issue84-tests: Adreno routes and draw diagnostics;
  dcp-renderer-selection-tests: every Renderer choice, Auto, migration of the retired vulkan_compatibility key; the GPU
  compatibility, pipeline cache, launcher startup, Options menu, launcher and bug report suites), builds the video core,
  compiles the renderer sources behind Issue #84 without a warning, repeats the renderer part on Linux (WSL) and reports
  their result alone. No game, no window. -SkipLinux leaves the Linux part out (INCOMPLETE). The normal run includes the
  suites.
.PARAMETER StartupBoots
  Builds the loader and runs only the DCP-YE8YUH headless boots of the local builds (JP 1.02 with Skip Intro on and off, JP 1.00
  and 1.03, USA 1.00 control). They are part of -Full and are not in the default run: the JP 1.02 boot with Skip Intro off alone
  takes about 100 seconds. No window, no audio.
.PARAMETER GamescopePacing
  Builds and runs only the DCP-F8K2Q7 Gamescope black screen and frame pacing regression (dcp-present-tests: swap queue backlog,
  flip gate, swapchain and presenter lifecycle; dcp-frame-pacing-tests: repeat cadence, limiter, repeat and flip timing simulation,
  SlotBelongsToNextTick) and reports their result alone. No game, no window, no GPU. The normal run includes both.
.PARAMETER NativeHighRefreshRate
  Builds and runs only the HFR9K3 native high refresh rate tests (dcp-native-frames-tests: transform interpolation, the
  frames per tick, a simulated main thread, render thread and workers over ten minutes of ticks, restore of what a frame
  changes, NP callbacks and draw list resets once per tick, identities, cuts, fallbacks, the adaptive frame budget under
  synthetic presentation backpressure, spikes, stalls and live VSync changes, the sites in synthetic and local
  boot images, all-or-nothing install, the 5-second telemetry with no variable; dcp-frame-pacing-tests: frames per tick,
  the native presentation and the always-on summaries; present,
  Options menu, launcher and build parity) and, through WSL, tools/build.sh --native-frames, and reports their result
  alone. No game, no window, no GPU. The normal run includes them.
.PARAMETER TouchscreenMode
  Builds and runs only the DCP-T7M4KC touchscreen mode regression (dcp-touch-absolute-tests: the mode setting, the option-read
  sites in every local boot image, local two-player isolation, the screen-to-surface mapping, wiring and refusals; the
  touchscreen group of dcp-launcher-tests: default, saved values, reset, Controls page and Portuguese text; the touchscreen
  group of dcp-build-parity-tests: every feature installed together on each local executable; the SteamOS touchscreen (the
  Gamescope pointer-emulation route, DCP-NW4MRP), Steam Deck trackpad, mouse, pad runtime, Android pad, SDL compat and Options
  menu suites), compiles the changed production sources with the build's own flags
  (tests\touchscreen_compile_tests.ps1) and reports their result alone. A build without a local executable is reported
  NO_FIXTURE (the parity contract covers it). No game, no window, no GPU, no link of the game. The normal run includes the same tests.
.PARAMETER KeyboardPlayer
  Builds and runs only the ISSUE108 Keyboard Player and Controller Assignment regressions (dcp-pad-runtime-tests issue108: the real
  runtime_pad.c on fake SDL gamepads: keyboard alone, one to four gamepads, identical gamepads, Auto and Player 1 to 4 and Disabled,
  shared player when every player is taken, hotplug, no held button after a disconnection, mouse, touchscreen, Nintendo Controls and
  Japanese Menu Buttons untouched; and a virtual gamepad ahead of a DualShock 4 in either detection order, every assignment, a
  disabled virtual gamepad, conflicts, identical gamepads, four players, reconnection, new instance ids and paths, old
  configurations; dcp-android-pad-tests: Android never reserves or requests a player; the keyboard-player and controller-assignment
  groups of dcp-launcher-tests: defaults, migration, invalid values, persistence, Controls page, Portuguese text and real frames at
  100%, 150% and 225%; the mouse, Steam Deck trackpad and Options menu suites) and reports their result alone. No game, no window,
  no GPU. The -Full run includes the same tests.
.PARAMETER BuildParity
  Builds and runs only the supported-build parity gate. dcp-build-parity-tests runs the automated contract: every build-dependent
  feature of all eight builds, through the production locators and installers, on synthetic executables planted from the
  production tables and shapes (installs, refuses wrong, missing, duplicated and cut-off code and unknown builds, overlaps
  nothing, offline and online) and the audit of the launcher's active-build references. The gate also checks the capability
  contract and uses the build's real executable and prepared folder when available. The other suites add every locator, the
  site maps of the reported CUSA10209 1.02 and CUSA10487 1.03
  executables, the feature suites, the build identities, packages, languages, resolutions and archive patches (the
  build-profiles group of dcp-launcher-tests), the headless Online page and session integrity hello, the Editor's English and
  Portuguese sheets, a compile of the changed production sources and the online-instance build table. No game file is
  needed. No game, no window, no link of the game.
.PARAMETER Cooking
  Builds and runs only the cooking validation: dcp-cooking-timer-tests with every research image required (Stop Cooking
  Timer's held decrement on the camp's own timer only, the camp observer, resume, other timers, tutorials and a finished
  countdown, local multiplayer, Online Play and remote refusal, assistance, the site and fingerprints on the six real
  executables and relocated fixtures for Asia/Hong Kong 1.02 and Europe 1.03, hook overlap), dcp-ai-cooking-tests, dcp-options-menu-tests, the eight-build parity contract, a compile of the production
  sources and the same lane on Linux (WSL: tools/build.sh --cooking). The test executables are rebuilt first. No game, no
  window, no link of the game.
.PARAMETER AiCooking
  Builds and runs only the AI Companion Cooking validation: dcp-ai-cooking-tests with every research image required (the
  production planner, executor and hook handlers on simulated camps A, B and C with one to three companions, the native camp
  lifecycle, register use, Online Play and assistance, the locator, installer and refusals on the six real executables and on
  relocated fixtures for Asia/Hong Kong 1.02 and Europe 1.03), the recipe catalog against the local image, the eight-build
  parity contract, a compile of the production sources with the build's flags and the same lane on Linux (WSL:
  tools/build.sh --ai-cooking). The test executables are rebuilt first, never reused. Prints one row per build. No game,
  no window, no link of the game.
.PARAMETER AspectRatio
  Builds and runs only the aspect ratio validation: dcp-true-aspect-tests with every research image and the real stage data
  required (targets of 16:10, 4:3 and 5:4 screens, shapes, scene kinds, Advanced Camera and zooms, scenery layers, water,
  four-player indicators, cursor and touch conversion, overlays, multiplayer, 16:9, 21:9 and 32:9 unchanged), the True
  Ultrawide, Advanced Camera, presentation, cursor, mouse and touchscreen suites, the launcher, Options menu and Android
  parts, the eight-build parity contract, a compile of the production sources and the same lane on Linux (WSL:
  tools/build.sh --aspect-ratio). The test executables are rebuilt first and a group that prints nothing fails the run. No
  game, no window, no link of the game.
.PARAMETER VoiceLanguage
  Builds and runs the DCP-EBJ9GG combat and cooking regression, the feature locators, the supported-build parity suite
  and the build diagnostics. The same suites run under -Full. No game is started or linked.
.DESCRIPTION
  The default run is the current branch's work: Shared Online with OpenCrown (PR #112) and the unified Lobby. It runs
  the launcher tests (project icons, Online page, mobile Lobby), the online tests (client identification, peer
  transport, reserved DN packet types, Comms Wheel, relay), the online HLE and online appearance tests, the Comms Wheel
  tests, the Worker suites for Shared Online, the Android package validator (icon embedding), the link closure and,
  through WSL, the Linux network tests and tools/build.sh --launcher. The headless boots are the -StartupBoots
  selector; every other group stays under -Full, which includes all of them.
  A build that is not installed is staged from the local PKGs by the launcher's headless installer into
  build\test-runtime\staged.

  Needs the build configured once by tools\build.ps1. The dependencies in gpu\deps.txt are refreshed as in build.ps1 when
  their pin or patches changed. The tests are not part of the default build; only the focused test targets are built,
  incrementally.

  Progress: every line shows the finished groups, the running group and its time, the total time since this script started,
  the ETA and the finish time. The ETA is the sum of what each remaining group took in its recent passing runs
  (build\test-history\timings.json, local and disposable); it is marked as low confidence while that history is missing.
  DCP_TEST_JOBS sets how many Character Editor units run at a time (default: a quarter of the processors, at most 8).

  -StrictRegional (DCP_STRICT_REGIONAL=1 for tools/build.sh) requires real Helmet/Horns files for all eight builds; without it
  the reference build must be real, every other build with real files is tested on them, and the rest print
  REAL DATA UNAVAILABLE (HORNS_COVERAGE rows).

  Every test runs even after one fails; the exit code is non-zero when any of them failed. The whole output of every
  failed group is kept in build\test-history\failures\<group>.log, and the Linux gate (tools/build.sh --test-only) goes on
  after a failed group and lists every failed one at its end. The tests that decide the
  supported-build parity contract (the profile and capability matrix, update archives and languages, render size, True
  Ultrawide, LZCNT, System type, Skip Offers, startup save and cheat mappings, Online Play structure, unknown builds) are
  marked in the summary: if one fails, no build is reported as passing. The release matrix prints one row per supported
  build and platform (Character Editor hooks and save profile, Quick Chat balloon bridge, Online Play, patch fingerprints
  and overlap) from the same executable on Windows and, through the Linux gate, on Linux, and fails when the two differ. Every supported build must offer every GLOBAL
  feature of CUSA10454 1.00; the global feature summary counts the builds that do.

  Every supported build must pass the automated parity contract, which needs no game file. Local boot images (build\image,
  then build\research\image for a build the launcher has not prepared) and prepared folders (game\prepared) are read only and
  add real-executable evidence: a build whose real executable is here and fails it fails the run, and a build without one
  passes on the contract, which the summary says.

  Online relay: the net tests (frame codec, direct regression, automatic fallback, mixed rooms, failure paths, timeouts,
  compatibility, Connection test) run against loopback sockets and an in-process stand-in for the lobby; with Node.js
  22.13 or later a development lobby is started on loopback for the real WebSocket tests, the Worker relay tests run
  through node --test, and with WSL the same net tests run on Linux (POSIX WebSocket). Whatever is skipped is named, with
  the reason. Structural build parity (same code path, no build-specific relay code) is reported apart from runtime
  validation, which needs the local boot images; no game is ever started.

  Launcher UI: dcp-launcher-tests is relinked on every run, so an executable from an older tree can never be the one that
  runs, and it reports each launcher group (SVG icons, icon and NanoSVG licenses, header art, DPI layout, scrollbar gutter,
  separators and row spacing, sidebar in English and Portuguese, page navigation, DCP-RFWKVY renderer, shared source) as GROUP|launcher-*|PASS or
  FAIL. tests\launcher_gate_tests.ps1 adds the static groups: source hygiene (with git diff --check), the TRG patch chain
  applied to a scratch clone of the pinned revision and compared with the checkout the tests read, a syntax-only compile of
  the launcher sources with the build's own warning flags (zero warnings); the step "Linux launcher syntax" compiles the
  portable ones in WSL. A group that prints nothing is a FAIL; only a missing WSL reports SKIPPED. The checks are geometric and structural: no
  window, no screenshots, no pixel comparison. How the launcher looks stays a manual check.

  Public endpoint: dcp-online-hle-tests also runs the game's endpoint report against that lobby acting as a public one, which
  observes a chosen global IPv6 or public IPv4 address, with a loopback stand-in for STUN. Its sockets are bound to
  loopback, so it needs no firewall rule and nothing is sent to the addresses it reports. A required Worker test that is
  missing fails the run like one that fails.
#>
[CmdletBinding()]
param([switch]$SkipLinux, [switch]$StrictRegional, [switch]$Full, [switch]$FullSequential, [switch]$BossBattleOnline, [switch]$BossBattleTelemetry, [switch]$Leaderboards, [switch]$EarlyStorySession, [switch]$LauncherRenderer, [switch]$HeadlessCli, [switch]$LauncherLobby, [switch]$DriverPage, [switch]$CharacterHighlight, [switch]$GameInstall, [switch]$EditorTranslation, [switch]$EditorRelease, [switch]$SavePage, [switch]$AppearanceStore, [switch]$AppearancePoses, [switch]$CharacterIntegrity, [switch]$InventoryEditor, [switch]$GamescopePacing, [switch]$NativeHighRefreshRate, [switch]$VulkanCompatibility, [switch]$TouchscreenMode, [switch]$KeyboardPlayer, [switch]$BuildParity, [switch]$AiCooking, [switch]$Cooking, [switch]$AspectRatio, [switch]$VoiceLanguage, [switch]$StartupBoots, [switch]$WizardHoodStyle, [string]$WizardHoodBuildDir,
      [switch]$RecompLauncher, [string]$RecompLauncherBuildDir, [switch]$AndroidAll, [switch]$All, [switch]$AndroidTests, [switch]$ValidationReport, [switch]$FullValidationFix)

$script:Clock = [Diagnostics.Stopwatch]::StartNew()
$script:StartClock = [datetime]::Now
. (Join-Path $PSScriptRoot '_common.ps1')
. (Join-Path $PSScriptRoot '_test_history.ps1')
. (Join-Path $PSScriptRoot '_progress.ps1')
. (Join-Path $PSScriptRoot '_test_runner.ps1')
. (Join-Path $PSScriptRoot '_headless_helpers.ps1')
. (Join-Path $PSScriptRoot '_validation.ps1')
$showVerbose = [bool]($PSBoundParameters.ContainsKey('Verbose') -and $PSBoundParameters['Verbose'])
$VerbosePreference = 'SilentlyContinue'
if ($ValidationReport) {
    if (@($PSBoundParameters.Keys | Where-Object { $_ -notin 'ValidationReport', 'SkipLinux', 'Verbose' }).Count) { Stop-Tool '-ValidationReport runs alone (with -SkipLinux or -Verbose)' }
    . (Join-Path $PSScriptRoot '_validation_project.ps1')
    exit (Invoke-ValidationReportTests (New-ProjectValidationContext $script:RepoRoot $false ([bool]$SkipLinux)) $showVerbose)
}
if ($AndroidAll -or $All) {
    $other = @($PSBoundParameters.Keys | Where-Object { $_ -notin 'AndroidAll', 'All', 'SkipLinux', 'StrictRegional', 'Verbose' })
    if (($AndroidAll -and $All) -or $other.Count) { Stop-Tool '-AndroidAll and -All run alone (with -SkipLinux, -StrictRegional or -Verbose)' }
    . (Join-Path $PSScriptRoot '_validation_project.ps1')
    $context = New-ProjectValidationContext $script:RepoRoot ([bool]$StrictRegional) ([bool]$SkipLinux)
    exit (Invoke-ProjectValidation $context ([bool]$All) $showVerbose)
}
if (-not ($env:DCP_VALIDATION_CHILD -or $env:CI -or $showVerbose)) {
    exit (Invoke-CompactScript $PSCommandPath $PSBoundParameters 'Tests' 'Tests' 'WINDOWS' 'tests.log' -Judge ${function:Get-IncompleteVerdict})
}
# Only this run reports to the validation run: a test that starts its own test runner does not.
if ($env:DCP_VALIDATION_SUITES) {
    Enable-ValidationMarkers $env:DCP_VALIDATION_SUITES
    Remove-Item Env:\DCP_VALIDATION_SUITES
    $env:DCP_TEST_ANIMATE = '0'
}
if ($FullSequential) { $Full = $true }
$tc = Resolve-Toolchain 'auto'
$env:PATH = "$($tc.Bin);$env:PATH"
$buildDir = Join-Path $script:RepoRoot 'build\cmake\clang64'
if ($WizardHoodStyle -and $WizardHoodBuildDir) { $buildDir = (Resolve-Path -LiteralPath $WizardHoodBuildDir).ProviderPath }
if ($RecompLauncher -and $RecompLauncherBuildDir) { $buildDir = (Resolve-Path -LiteralPath $RecompLauncherBuildDir).ProviderPath }
if (-not (Test-Path -LiteralPath (Join-Path $buildDir 'build.ninja'))) { Stop-Tool 'Run tools\build.ps1 first: it configures the build.' }

if ($WizardHoodStyle) {
    $suites = @('dcp-save-editor-tests', 'dcp-appearance-online-tests', 'dcp-character-integrity-tests', 'dcp-runtime-overlay-tests')
    $objects = @('launcher/CMakeFiles/dcp_launcher.dir/editor_page.cpp.obj',
                 'CMakeFiles/dragons_crown_pro.dir/src/appearance_session.cpp.obj',
                 'CMakeFiles/dragons_crown_pro.dir/src/appearance_net.cpp.obj')
    $ninja = Join-Path $tc.Bin 'ninja.exe'
    & $ninja -C $buildDir @suites @objects
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'Wizard Hood Style test build failed' }

    $previousTemp, $previousTmp = $env:TEMP, $env:TMP
    $testRoot = Join-Path ([IO.Path]::GetTempPath()) ("dcp-wizard-hood-tests-" + [guid]::NewGuid().ToString('N'))
    try {
        New-Item -ItemType Directory -Path $testRoot -ErrorAction Stop | Out-Null
        $env:TEMP = $env:TMP = (Resolve-Path -LiteralPath $testRoot).ProviderPath
        $editor = Join-Path $buildDir 'bin\dcp-save-editor-tests.exe'
        $result = @(& $editor wizard-hood)
        $code = $LASTEXITCODE
        $result | Write-Host
        if ($code -ne 0 -or -not ($result -match '^GROUP\|editor-wizard-hood\|PASS\|')) { Stop-Tool 'Wizard Hood Style editor checks failed' }
        foreach ($suite in $suites | Select-Object -Skip 1) {
            & (Join-Path $buildDir "bin\$suite.exe")
            if ($LASTEXITCODE -ne 0) { Stop-Tool "$suite failed" }
        }
    } finally {
        $env:TEMP, $env:TMP = $previousTemp, $previousTmp
    }
    exit 0
}

function Get-Node {
    $node = Get-Command node -ErrorAction SilentlyContinue
    if (-not $node) { return $null }
    $version = [version]((& $node.Source --version).TrimStart('v'))
    if ($version -lt [version]'22.13.0') { return $null }
    return $node.Source
}

$requiredEditorGroups = 'editor-save-crc', 'editor-save-parse', 'editor-save-write', 'editor-isolation', 'editor-apply-discard', 'editor-identity', 'editor-appearance-store', 'editor-wizard-hood', 'editor-looks',
                        'editor-art', 'editor-localization', 'editor-ui-model', 'appearance-translation', 'editor-real-save', 'editor-real-art', 'editor-real-hooks',
                        'editor-real-overlay', 'editor-real-parts', 'editor-real-poses'

# A required GROUP line against what a suite printed: passed, ran with another state, or never printed.
function Test-RequiredGroup($Lines, [string]$Required) {
    $prefix = (($Required -split '\|')[0..1]) -join '|'
    $line = @($Lines) | Where-Object { "$_".Trim().StartsWith("$prefix|") } | Select-Object -First 1
    if (-not $line) { return [pscustomobject]@{ Ok = $false; Message = "did not print $Required" } }
    if ("$line".Trim().StartsWith($Required)) { return [pscustomobject]@{ Ok = $true; Message = '' } }
    $state = ("$line".Trim() -split '\|')[2]
    [pscustomobject]@{ Ok = $false; Message = "printed $prefix|$state (required $Required)" }
}

# One platform's Character Editor output: the GROUP lines of dcp-save-editor-tests, the APPEARANCE_TRANSLATION rows
# (title|version|language|mode|evidence|result) and the check counts of the two suites that run beside it.
function Read-EditorRun([string[]]$Lines) {
    $groups = [ordered]@{}
    $rows = New-Object System.Collections.Generic.List[object]
    $saves = [ordered]@{}
    $counts = @{}
    $horns = [ordered]@{}
    foreach ($line in $Lines) {
        $parts = "$line".Trim().Split('|')
        if ($parts.Count -ge 4 -and $parts[0] -eq 'GROUP' -and ($parts[1] -like 'editor-*' -or $parts[1] -eq 'appearance-translation')) {
            $groups[$parts[1]] = [pscustomobject]@{ State = $parts[2]; Checks = ($parts[3] -replace '^checks=', ''); Detail = ($parts[3..($parts.Count - 1)] -join ' ') }
        } elseif ($parts.Count -eq 4 -and $parts[0] -eq 'HORNS_COVERAGE') {
            $horns[$parts[1]] = [pscustomobject]@{ State = $parts[2]; Evidence = $parts[3] }
        } elseif ($parts.Count -eq 5 -and $parts[0] -eq 'EDITOR_SAVE') {
            $saves["$($parts[1]) $($parts[2])"] = [pscustomobject]@{ Evidence = $parts[3]; Result = $parts[4] }
        } elseif ($parts.Count -eq 7 -and $parts[0] -eq 'APPEARANCE_TRANSLATION') {
            $rows.Add([pscustomobject]@{ Build = "$($parts[1]) $($parts[2])"; Language = $parts[3]; Mode = $parts[4]; Evidence = $parts[5]; Result = $parts[6] })
        } elseif ("$line" -match '^(runtime overlay tests|appearance online tests): (\d+) checks, (\d+) fail') {
            $counts[$Matches[1]] = "$($Matches[2]) checks, $($Matches[3]) failures"
        }
    }
    [pscustomobject]@{ Groups = $groups; Rows = $rows.ToArray(); Saves = $saves; Counts = $counts; Horns = $horns }
}

function Write-EditorRun([string]$Platform, $Run) {
    foreach ($name in $requiredEditorGroups) {
        $group = $Run.Groups[$name]
        $state = if ($group) { $group.State } else { 'MISSING' }
        Write-Host ('  EDITOR_GROUP|{0}|{1}|{2}' -f $Platform, $name, $(if ($group) { "$state|$($group.Detail)" } else { $state })) `
            -ForegroundColor $(if ($state -eq 'PASS') { 'Green' } elseif ($state -eq 'NO_DATA') { 'Yellow' } else { 'Red' })
    }
    foreach ($key in $Run.Saves.Keys) { Write-Host ('  EDITOR_SAVE|{0}|{1}|{2}|{3}' -f $Platform, $key, $Run.Saves[$key].Evidence, $Run.Saves[$key].Result) -ForegroundColor $(if ($Run.Saves[$key].Result -eq 'PASS') { 'Green' } else { 'Red' }) }
    foreach ($key in $Run.Horns.Keys) { Write-Host ('  EDITOR_HORNS|{0}|{1}|{2}|{3}' -f $Platform, $key, $Run.Horns[$key].State, $Run.Horns[$key].Evidence) -ForegroundColor $(if ($Run.Horns[$key].State -eq 'REAL') { 'Green' } else { 'Yellow' }) }
    foreach ($key in $Run.Counts.Keys) { Write-Host ('  EDITOR_SUITE|{0}|{1}|{2}' -f $Platform, $key, $Run.Counts[$key]) -ForegroundColor Green }
}

function Write-EditorTranslation($Run) {
    foreach ($row in $Run.Rows) {
        Write-Host ('  APPEARANCE_TRANSLATION|{0}|{1}|{2}|{3}|{4}' -f $row.Build, $row.Language, $row.Mode, $row.Evidence, $row.Result) `
            -ForegroundColor $(if ($row.Result -eq 'PASS') { 'Green' } else { 'Red' })
    }
}

# What makes one platform's run unusable on its own: a required group missing or not PASS (NO_DATA is shown, never passed
# as PASS), or no composition rows.
function Get-EditorProblems($Run) {
    foreach ($name in $requiredEditorGroups) {
        $group = $Run.Groups[$name]
        if (-not $group) { "group $name missing" }
        elseif ($group.State -eq 'FAIL') { "group $name FAIL" }
    }
    if ($Run.Rows.Count -eq 0) { 'no APPEARANCE_TRANSLATION rows' }
    if ($Run.Saves.Count -eq 0) { 'no EDITOR_SAVE rows' }
    if ($Run.Horns.Count -and $Run.Horns.Count -ne 8) { "HORNS_COVERAGE lists $($Run.Horns.Count) builds, not the eight supported" }
    if ($Run.Horns.Contains('CUSA10454 1.00 USA') -and $Run.Horns['CUSA10454 1.00 USA'].State -ne 'REAL') { 'the reference build CUSA10454 1.00 USA has no real Helmet/Horns data' }
    if ($StrictRegional) { foreach ($name in $Run.Horns.Keys | Where-Object { $Run.Horns[$_].State -ne 'REAL' }) { "strict regional validation: $name has REAL DATA UNAVAILABLE" } }
    foreach ($name in $Run.Saves.Keys | Where-Object { $Run.Saves[$_].Result -ne 'PASS' }) { "save profile $name FAIL" }
    foreach ($row in $Run.Rows | Where-Object { $_.Result -ne 'PASS' }) { "$($row.Build) $($row.Language) $($row.Result)" }
}

# Windows against Linux: the same groups with the same states, and the same composition rows with the same evidence.
function Get-EditorParity($Windows, $Linux) {
    $differences = New-Object System.Collections.Generic.List[string]
    foreach ($name in $requiredEditorGroups) {
        $w = $Windows.Groups[$name]; $l = $Linux.Groups[$name]
        if (-not $l) { $differences.Add("$name missing on Linux") }
        elseif (-not $w) { $differences.Add("$name missing on Windows") }
        elseif ($w.State -ne $l.State) { $differences.Add("$name $($w.State) on Windows, $($l.State) on Linux") }
    }
    $windowsRows = @($Windows.Rows | ForEach-Object { "$($_.Build)|$($_.Language)|$($_.Mode)|$($_.Evidence)|$($_.Result)" })
    $linuxRows = @($Linux.Rows | ForEach-Object { "$($_.Build)|$($_.Language)|$($_.Mode)|$($_.Evidence)|$($_.Result)" })
    if ($windowsRows.Count -ne $linuxRows.Count) { $differences.Add("APPEARANCE_TRANSLATION rows: $($windowsRows.Count) on Windows, $($linuxRows.Count) on Linux") }
    foreach ($diff in @(Compare-Object $windowsRows $linuxRows)) { $differences.Add("row $($diff.InputObject) only on $(if ($diff.SideIndicator -eq '<=') { 'Windows' } else { 'Linux' })") }
    $windowsSaves = @($Windows.Saves.Keys | ForEach-Object { "$_|$($Windows.Saves[$_].Evidence)|$($Windows.Saves[$_].Result)" })
    $linuxSaves = @($Linux.Saves.Keys | ForEach-Object { "$_|$($Linux.Saves[$_].Evidence)|$($Linux.Saves[$_].Result)" })
    foreach ($diff in @(Compare-Object $windowsSaves $linuxSaves)) { $differences.Add("save row $($diff.InputObject) only on $(if ($diff.SideIndicator -eq '<=') { 'Windows' } else { 'Linux' })") }
    $windowsHorns = @($Windows.Horns.Keys | ForEach-Object { "$_|$($Windows.Horns[$_].State)" })
    $linuxHorns = @($Linux.Horns.Keys | ForEach-Object { "$_|$($Linux.Horns[$_].State)" })
    foreach ($diff in @(Compare-Object $windowsHorns $linuxHorns)) { $differences.Add("Helmet/Horns coverage $($diff.InputObject) only on $(if ($diff.SideIndicator -eq '<=') { 'Windows' } else { 'Linux' })") }
    foreach ($key in $Windows.Counts.Keys) {
        if ($Linux.Counts[$key] -ne $Windows.Counts[$key]) { $differences.Add("${key}: '$($Windows.Counts[$key])' on Windows, '$($Linux.Counts[$key])' on Linux") }
    }
    $differences.ToArray()
}

# Prints both platforms' Character Editor results, the composition rows and the parity line; returns the parity text.
function Show-EditorValidation($Windows, $Linux, [string]$LinuxReason, [bool]$WindowsBlocked, [bool]$LinuxBlocked) {
    Write-Host ''
    Write-Host 'Character Editor release groups (the same dcp-save-editor-tests, runtime overlay and online appearance suites on both platforms):' -ForegroundColor Cyan
    Write-EditorRun 'windows' $Windows
    if ($WindowsBlocked) { Write-Host '  windows: BLOCKED (the editor tests did not build)' -ForegroundColor Yellow }
    else { foreach ($problem in @(Get-EditorProblems $Windows)) { Write-Host "  windows: $problem" -ForegroundColor Red; $failed.Add("Character Editor (windows): $problem") } }
    $parity = if ($LinuxBlocked) { "BLOCKED ($LinuxReason)" } else { "SKIPPED ($LinuxReason)" }
    if ($Linux -and -not $LinuxBlocked) {
        Write-EditorRun 'linux' $Linux
        foreach ($problem in @(Get-EditorProblems $Linux)) { Write-Host "  linux: $problem" -ForegroundColor Red; $failed.Add("Character Editor (linux): $problem") }
        $differences = @(if (-not $WindowsBlocked) { Get-EditorParity $Windows $Linux })
        $parity = if ($WindowsBlocked) { 'BLOCKED (no Windows result)' } elseif ($differences.Count) { "FAIL ($($differences -join '; '))" } else {
            "PASS ($($Windows.Groups.Count) groups, $($Windows.Rows.Count) composition rows, $($Windows.Saves.Count) save rows, same states and evidence on both platforms)"
        }
        if ($differences.Count) { $failed.Add('Character Editor: Windows/Linux parity') }
    }
    Write-Host ''
    Write-Host 'Character Editor + translation overlay (custom looks composed on the translated DRACRO.CPK; every supported build and language, Windows):' -ForegroundColor Cyan
    Write-EditorTranslation $Windows
    Write-Host "  EDITOR_PARITY|windows_vs_linux|$parity" -ForegroundColor $(if ($parity -like 'PASS*') { 'Green' } elseif ($parity -like 'FAIL*') { 'Red' } else { 'Yellow' })
    $parity
}

# Loopback only: the repository's development lobby, in memory, on a free port, ended with this script. Ready means its HTTP
# health answer came back with its own process id.
function Start-DevLobby([string]$Name = 'lobby') {
    $node = Get-Node
    if (-not $node) { return [pscustomobject]@{ Url = ''; Process = $null; Skip = 'Node.js 22.13 or later was not found'; Error = ''; Files = @() } }
    $probe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $probe.Start()
    $port = $probe.LocalEndpoint.Port
    $probe.Stop()
    $stem = Join-Path ([IO.Path]::GetTempPath()) "dcp-test-$Name-$PID"
    $files = @("$stem.out", "$stem.err")
    $server = Join-Path $script:RepoRoot 'server\lobby\local\server.js'
    $process = Start-Process -FilePath $node -WindowStyle Hidden -PassThru -RedirectStandardOutput $files[0] -RedirectStandardError $files[1] `
        -ArgumentList @('--no-warnings', "`"$server`"", '--host', '127.0.0.1', '--port', $port, '--db', ':memory:', '--test-observed-address', '--exit-with-parent', $PID)
    $url = "ws://127.0.0.1:$port/"
    $lobby = [pscustomobject]@{ Url = ''; Process = $process; Skip = ''; Error = ''; Files = $files }
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($process.HasExited) {
            $lobby.Error = "the development lobby exited with code $($process.ExitCode): $((Get-Content -LiteralPath $files[1] -ErrorAction SilentlyContinue) -join ' ')"
            return $lobby
        }
        try {
            $health = (Invoke-WebRequest -Uri "http://127.0.0.1:$port/" -UseBasicParsing -TimeoutSec 2).Content | ConvertFrom-Json
            if ("$($health.service)" -like 'dcp-lobby*' -and $health.pid -eq $process.Id) {
                $lobby.Url = $url
                return $lobby
            }
        } catch { Start-Sleep -Milliseconds 100 }
    }
    $lobby.Error = "the development lobby did not answer its health check on port $port within 20 s: $((Get-Content -LiteralPath $files[1] -ErrorAction SilentlyContinue) -join ' ')"
    return $lobby
}

# Lets the Linux tests in WSL reach a loopback lobby on Windows: Node carries the connections of a relay that wsl.exe runs, so
# no Windows port is opened and nothing is installed in the distribution. Ready means the relay reported its Linux port.
function Start-LinuxLobbyBridge($Lobby) {
    $bridge = [pscustomobject]@{ Url = ''; Process = $null; Skip = ''; Error = ''; Files = @() }
    $target = Get-LinuxTarget
    if ($target.Skip) { $bridge.Skip = $target.Skip; return $bridge }
    $node = Get-Node
    if (-not $node) { $bridge.Skip = 'Node.js 22.13 or later was not found'; return $bridge }
    $lobbyPort = ([Uri]$Lobby.Url).Port
    $stem = Join-Path ([IO.Path]::GetTempPath()) "dcp-test-lobby-bridge-$PID"
    $bridge.Files = @("$stem.out", "$stem.err")
    $script = Join-Path $script:RepoRoot 'tools\lobby_wsl_bridge.js'
    $bridge.Process = Start-Process -FilePath $node -WindowStyle Hidden -PassThru -RedirectStandardOutput $bridge.Files[0] -RedirectStandardError $bridge.Files[1] `
        -ArgumentList @('--no-warnings', "`"$script`"", '--lobby-port', $lobbyPort, '--distro', $target.Distro, '--script', "$($target.Root)/tools/lobby_wsl_relay.py", '--parent', $PID)
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while ([DateTime]::UtcNow -lt $deadline) {
        $ready = @(Get-Content -LiteralPath $bridge.Files[0] -ErrorAction SilentlyContinue) | Where-Object { $_ -match '^READY port=(\d+)$' } | Select-Object -First 1
        if ($ready -match '^READY port=(\d+)$') {
            $bridge.Url = "ws://127.0.0.1:$($Matches[1])/"
            return $bridge
        }
        if ($bridge.Process.HasExited) { break }
        Start-Sleep -Milliseconds 100
    }
    $bridge.Error = "the lobby bridge to $($target.Distro) did not become ready: $((Get-Content -LiteralPath $bridge.Files[1] -ErrorAction SilentlyContinue) -join ' ')"
    return $bridge
}

function Stop-LobbyProcess($Started) {
    if (-not $Started -or -not $Started.Process) { return }
    if (-not $Started.Process.HasExited) { & taskkill.exe /PID $Started.Process.Id /T /F 2>&1 | Out-Null }
    $Started.Process.WaitForExit(5000) | Out-Null
    Remove-Item -LiteralPath $Started.Files -Force -ErrorAction SilentlyContinue
}

function Invoke-WorkerTests([string[]]$Suites = @('*')) {
    $node = Get-Node
    if (-not $node) { return Skipped 'Node.js 22.13 or later was not found' }
    $files = @($Suites | ForEach-Object { "test/$_.test.js" })
    Invoke-Native $node (@('--no-warnings', '--test', '--test-reporter=tap') + $files) $true (Join-Path $script:RepoRoot 'server\lobby')
}

# The distribution and the repository's path in it, looked up once per run.
$script:LinuxTarget = $null
$script:LinuxLobbyUrl = ''
$script:MissingImages = @()
function Get-LinuxTarget {
    if ($script:LinuxTarget) { return $script:LinuxTarget }
    $target = [pscustomobject]@{ Distro = ''; Root = ''; Skip = '' }
    if ($SkipLinux) { $target.Skip = 'skipped with -SkipLinux' }
    elseif (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { $target.Skip = 'WSL is not installed' }
    else {
        $target.Distro = Find-LinuxDistro
        if ($target.Distro) { $target.Root = (& wsl.exe -d $target.Distro --exec wslpath -u $script:RepoRoot | Select-Object -First 1).Trim() }
        else { $target.Skip = 'the WSL distribution UbuntuBuild is not registered' }
    }
    $script:LinuxTarget = $target
    return $target
}

# ub-run refuses a second build of one project and configuration, and every Linux test script enters as dcp/test.
$script:LinuxTestBuild = 'the UbuntuBuild dcp/test build'

function Get-LinuxScriptCommand([string]$Script, [string[]]$Options = @()) {
    $target = Get-LinuxTarget
    if ($target.Skip) { return Skipped $target.Skip }
    [pscustomobject]@{ Skip = ''; File = 'wsl.exe'; Arguments = @('-d', $target.Distro, '--exec', 'bash', "$($target.Root)/tools/$Script", $target.Root) + $Options; Resource = $script:LinuxTestBuild }
}

function Get-LinuxBuildCommand([string]$Option) {
    $target = Get-LinuxTarget
    if ($target.Skip) { return Skipped $target.Skip }
    $jobs = $(if ($FullSequential) { 'DCP_TEST_JOBS=1 ' } else { '' }) + $(if ($StrictRegional) { 'DCP_STRICT_REGIONAL=1 ' } else { '' }) +
        $(if ($Option -in '--character-integrity', '--test-only' -and $script:LinuxLobbyUrl) { "DCP_INTEGRITY_LOBBY=$($script:LinuxLobbyUrl) " } else { '' }) +
        $(if ($Full -and -not $script:MissingImages) { 'DCP_REQUIRE_IMAGES=1 ' } else { '' })
    [pscustomobject]@{ Skip = ''; File = 'wsl.exe'; Resource = $script:LinuxTestBuild
                       Arguments = @('-d', $target.Distro, '--exec', 'bash', '-c', "cd '$($target.Root)' && ${jobs}DCP_VALIDATION_CHILD=1 DCP_TEST_PROGRESS=1 bash tools/build.sh $Option 2>&1") }
}

# The Japanese DRACRO.CPK as released keeps stage/Interface.ftx CRILAYLA-compressed past 4 GiB.
$jpInterface = @('-InterfaceOffset', '0x120d5b800', '-InterfaceBytes', '11498668')

if ($RecompLauncher) {
    & (Join-Path $tc.Bin 'ninja.exe') -C $buildDir dcp-update-tests dcp-launcher-tests
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'RecompLauncher test build failed' }
    & (Join-Path $buildDir 'bin\dcp-launcher-tests.exe') headless
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'Headless launcher tests failed' }
    & (Join-Path $buildDir 'bin\dcp-update-tests.exe')
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'Updater tests failed' }
    $python = if ($env:DCP_RECOMPLAUNCHER_PYTHON) { $env:DCP_RECOMPLAUNCHER_PYTHON } else { 'python' }
    if (-not (Get-Command $python -ErrorAction SilentlyContinue)) { Stop-Tool "Manifest tests need Python ($python was not found)" }
    $manifestLines = @(& $python -B (Join-Path $script:RepoRoot 'tests\recomplauncher_manifest_tests.py') 2>&1 | ForEach-Object { Write-Host "$_"; "$_" })
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'Manifest tests failed' }
    $manifestGroup = Test-RequiredGroup $manifestLines 'GROUP|recomplauncher-manifest|PASS'
    if (-not $manifestGroup.Ok) { Stop-Tool "Manifest tests: $($manifestGroup.Message)" }
    $linux = Get-LinuxBuildCommand '--recomplauncher'
    if ($linux.Skip) {
        Write-Host "INCOMPLETE: Linux RecompLauncher tests did not run ($($linux.Skip))" -ForegroundColor Yellow
        exit 3
    }
    & $linux.File @($linux.Arguments)
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'Linux RecompLauncher tests failed (WSL: tools/build.sh --recomplauncher)' }
    Write-Host 'RecompLauncher tests passed on Windows and Linux.' -ForegroundColor Green
    exit 0
}

function Find-ImagingPython {
    $candidates = New-Object System.Collections.Generic.List[string]
    foreach ($cmd in @(Get-Command python -All -ErrorAction SilentlyContinue)) {
        if ($cmd.Source -and -not $candidates.Contains($cmd.Source)) { $candidates.Add($cmd.Source) }
    }
    $pyRoot = Join-Path $env:LOCALAPPDATA 'Programs\Python'
    if (Test-Path -LiteralPath $pyRoot) {
        foreach ($exe in @(Get-ChildItem -LiteralPath $pyRoot -Filter python.exe -Recurse -Depth 2 -ErrorAction SilentlyContinue)) {
            if (-not $candidates.Contains($exe.FullName)) { $candidates.Add($exe.FullName) }
        }
    }
    $prevPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        foreach ($exe in $candidates) {
            & $exe -c "import numpy, PIL" *> $null
            if ($LASTEXITCODE -eq 0) { return $exe }
        }
    } finally {
        $ErrorActionPreference = $prevPref
    }
    return $null
}

function Invoke-PtBrManualVisualChecks {
    $py = Find-ImagingPython
    if (-not $py) { return Skipped 'no Python with numpy and Pillow is installed' }
    $out = New-Object System.Collections.Generic.List[string]
    $checks = @(
        @((Join-Path $script:RepoRoot 'scripts\localization\visual_assets.py'), 'validate', '--manuals-only'),
        @((Join-Path $script:RepoRoot 'scripts\localization\manual_repairs.py'), 'check')
    )
    foreach ($checkArgs in $checks) {
        $r = Invoke-Native $py $checkArgs $true $script:RepoRoot
        foreach ($line in @($r.Lines) + @($r.Hidden)) { $out.Add($line) }
        if ($r.Code -ne 0) { return @{ Code = $r.Code; Lines = @($out); Hidden = @(); Skip = '' } }
    }
    @{ Code = 0; Lines = @($out); Hidden = @(); Skip = '' }
}

function Invoke-ExecutableIdentityParity {
    $py = Get-Command python -ErrorAction SilentlyContinue
    if (-not $py) { return Skipped 'python is not installed' }
    $r = Invoke-Native $py.Source @((Join-Path $script:RepoRoot 'tests\executable_identity_parity_tests.py')) $true $script:RepoRoot
    @{ Code = $r.Code; Lines = @($r.Lines) + @($r.Hidden); Hidden = @(); Skip = '' }
}

# PASS needs every test: the script prints its GROUP line only when none was skipped.
function Invoke-ManifestTests {
    $py = Get-Command $(if ($env:DCP_RECOMPLAUNCHER_PYTHON) { $env:DCP_RECOMPLAUNCHER_PYTHON } else { 'python' }) -ErrorAction SilentlyContinue
    if (-not $py) { return Skipped 'python is not installed' }
    $r = Invoke-Native $py.Source @('-B', (Join-Path $script:RepoRoot 'tests\recomplauncher_manifest_tests.py')) $true $script:RepoRoot
    @{ Code = $r.Code; Lines = @($r.Lines) + @($r.Hidden); Hidden = @(); Skip = '' }
}

# The research images the cooking and aspect ratio suites check real executables with: what is missing here.
function Get-MissingImages {
    $folder = Join-Path $script:RepoRoot 'build\research\archaeology\img'
    return @('us100', 'ru101', 'jp100', 'jp102', 'jp103', 'hk100' | ForEach-Object { "$_.img" } | Where-Object { -not (Test-Path -LiteralPath (Join-Path $folder $_) -PathType Leaf) })
}

function Invoke-CookingRecipeTables {
    $py = Get-Command python -ErrorAction SilentlyContinue
    if (-not $py) { return Skipped 'python is not installed' }
    if (-not (Test-Path -LiteralPath (Join-Path $script:RepoRoot 'build\image\v1.03\boot.bin'))) { return Skipped 'no local CUSA10454 1.00 boot image' }
    $r = Invoke-Native $py.Source @('-I', (Join-Path $script:RepoRoot 'tools\cooking_recipe_catalog.py'), '--check') $true $script:RepoRoot
    @{ Code = $r.Code; Lines = @($r.Lines) + @($r.Hidden); Hidden = @(); Skip = '' }
}

function Find-Javac {
    $candidates = @()
    if ($env:JAVA_HOME) { $candidates += Join-Path $env:JAVA_HOME 'bin\javac.exe' }
    $onPath = Get-Command javac -ErrorAction SilentlyContinue
    if ($onPath) { $candidates += $onPath.Source }
    foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ }) {
        foreach ($pattern in @('Microsoft\jdk-*', 'Eclipse Adoptium\jdk-*', 'Java\jdk-*', 'Android\Android Studio\jbr')) {
            $candidates += @(Get-ChildItem -Path (Join-Path $base $pattern) -Directory -ErrorAction SilentlyContinue |
                Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'bin\javac.exe' })
        }
    }
    $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}

# The Android launcher's pure Java parts on a desktop JDK, compiled into an isolated directory under the temp folder.
function Invoke-AndroidDiagnosticsTests {
    $javac = Find-Javac
    if (-not $javac) { return Skipped 'no JDK (javac) is installed' }
    $java = Join-Path (Split-Path $javac -Parent) 'java.exe'
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $work = Join-Path $temp ('dcp-android-tests-' + [guid]::NewGuid().ToString('N'))
    $classes = Join-Path $work 'classes'
    $scratch = Join-Path $work 'scratch'
    New-Item -ItemType Directory -Path $classes, $scratch | Out-Null
    try {
        $src = Join-Path $script:RepoRoot 'android\app\src\main\java\io\github\dragonscrownpropc'
        $r = Invoke-Native $javac @('-encoding', 'UTF-8', '-d', $classes, (Join-Path $src 'DiagnosticLog.java'), (Join-Path $src 'LogCopy.java'),
            (Join-Path $src 'ExecutionEnvironment.java'), (Join-Path $src 'NativeOperation.java'), (Join-Path $src 'InstallProgress.java'), (Join-Path $src 'InstallSource.java'), (Join-Path $src 'DriverPackage.java'), (Join-Path $src 'DriverHealth.java'), (Join-Path $src 'DriverSelection.java'), (Join-Path $src 'DriverCatalog.java'), (Join-Path $src 'DriverRecommendation.java'), (Join-Path $src 'TouchLayout.java'), (Join-Path $src 'TouchSettings.java'), (Join-Path $src 'SessionOutcome.java'), (Join-Path $src 'SessionStats.java'), (Join-Path $src 'DeviceReport.java'), (Join-Path $src 'AndroidText.java'), (Join-Path $src 'ControllerPrompts.java'), (Join-Path $src 'SafeArea.java'), (Join-Path $src 'ImmersiveBars.java'), (Join-Path $src 'LinkTarget.java'), (Join-Path $src 'InstallCancel.java'), (Join-Path $src 'PadAxis.java'), (Join-Path $src 'StorageVolumes.java'),
            (Join-Path $script:RepoRoot 'tests\android\TouchControlsTests.java'), (Join-Path $script:RepoRoot 'tests\android\DeviceDiagnosticsTests.java'), (Join-Path $script:RepoRoot 'tests\android\AndroidTextTests.java'), (Join-Path $script:RepoRoot 'tests\android\DriverStoreTests.java'), (Join-Path $script:RepoRoot 'tests\android\GameStorageTests.java'), (Join-Path $script:RepoRoot 'tests\android\AndroidDiagnosticsTests.java')) $true $script:RepoRoot
        if ($r.Code -eq 0) {
            $r = Invoke-Native $java @('-cp', $classes, 'io.github.dragonscrownpropc.AndroidDiagnosticsTests', $scratch) $true $script:RepoRoot
        }
        @{ Code = $r.Code; Lines = @($r.Lines) + @($r.Hidden); Hidden = @(); Skip = '' }
    } finally {
        $full = [IO.Path]::GetFullPath($work).TrimEnd('\')
        if ($full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path $full -Leaf) -like 'dcp-android-tests-?*') {
            Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

# Every app source against the SDK's android.jar (javac only, no Gradle): the diagnostics tests build the pure Java classes alone.
function Invoke-AndroidJavaCompile {
    $javac = Find-Javac
    if (-not $javac) { return Skipped 'no JDK (javac) is installed' }
    $sdk = Get-AndroidSdk
    if (-not $sdk) { return Skipped 'no Android SDK is installed' }
    $android = Join-Path $script:RepoRoot 'android'
    $properties = ConvertFrom-StringData ((Get-Content -LiteralPath (Join-Path $android 'gradle.properties') | Where-Object { $_ -match '^dcp\.[A-Za-z]+=' }) -join "`n")
    $platform = "android-$($properties['dcp.compileSdk'])"
    $androidJar = Join-Path $sdk "platforms\$platform\android.jar"
    if (-not (Test-Path -LiteralPath $androidJar)) { return Skipped "the SDK has no $platform platform" }
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $work = Join-Path $temp ('dcp-android-javac-' + [guid]::NewGuid().ToString('N'))
    $classes = Join-Path $work 'classes'
    New-Item -ItemType Directory -Path $classes | Out-Null
    try {
        $fields = [regex]::Matches((Get-Content -Raw -LiteralPath (Join-Path $android 'app\build.gradle')), "buildConfigField '(\w+)', '(\w+)'") |
            ForEach-Object { "    public static final $($_.Groups[1].Value) $($_.Groups[2].Value) = $(if ($_.Groups[1].Value -eq 'boolean') { 'true' } else { '`"`"' });" }
        $buildConfig = Join-Path $work 'BuildConfig.java'
        [IO.File]::WriteAllText($buildConfig, (@('package io.github.dragonscrownpropc;', 'public final class BuildConfig {') + $fields +
            @('    public static final String VERSION_NAME = "";', '}')) -join "`n")
        $sources = @(Get-ChildItem -LiteralPath (Join-Path $android 'app\src\main\java') -Recurse -File -Filter '*.java' | ForEach-Object { $_.FullName })
        $r = Invoke-Native $javac (@('-encoding', 'UTF-8', '-proc:none', '--release', '17', '-classpath', $androidJar, '-d', $classes,
            $buildConfig) + $sources) $true $script:RepoRoot
        $lines = @($r.Lines) + @($r.Hidden)
        if ($r.Code -eq 0) { $lines += "Android Java compile: $($sources.Count) app sources against $platform" }
        @{ Code = $r.Code; Lines = $lines; Hidden = @(); Skip = '' }
    } finally {
        $full = [IO.Path]::GetFullPath($work).TrimEnd('\')
        if ($full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path $full -Leaf) -like 'dcp-android-javac-?*') {
            Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Invoke-AndroidLogsTests {
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $shells = @((Get-Process -Id $PID).Path)
    $legacy = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if ($PSVersionTable.PSVersion.Major -ge 6 -and (Test-Path -LiteralPath $legacy)) { $shells += $legacy }
    $lines = @()
    $code = 0
    foreach ($shell in $shells) {
        $work = Join-Path $temp ('dcp-android-logs-tests-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $work | Out-Null
        try {
            $r = Invoke-Native $shell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
                (Join-Path $script:RepoRoot 'tests\android\android_logs_tests.ps1'), $work) $true $script:RepoRoot
            $lines += @("shell: $shell") + @($r.Lines) + @($r.Hidden)
            if ($r.Code -ne 0) { $code = $r.Code }
        } finally {
            $full = [IO.Path]::GetFullPath($work).TrimEnd('\')
            if ($full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path $full -Leaf) -like 'dcp-android-logs-tests-?*') {
                Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
    }
    @{ Code = $code; Lines = $lines; Hidden = @(); Skip = '' }
}

function Invoke-AndroidPackageTests {
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $work = Join-Path $temp ('dcp-android-package-tests-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $work | Out-Null
    try {
        $shell = (Get-Process -Id $PID).Path
        $r = Invoke-Native $shell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
            (Join-Path $script:RepoRoot 'tests\android\android_package_tests.ps1'), $work) $true $script:RepoRoot
        @{ Code = $r.Code; Lines = @($r.Lines) + @($r.Hidden); Hidden = @(); Skip = '' }
    } finally {
        $full = [IO.Path]::GetFullPath($work).TrimEnd('\')
        if ($full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path $full -Leaf) -like 'dcp-android-package-tests-?*') {
            Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

# tools\build-android-device.ps1 against a simulated device, in this PowerShell and, from PowerShell 7, in 5.1 too.
function Invoke-AndroidDeviceTests {
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $shells = @((Get-Process -Id $PID).Path)
    $legacy = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if ($PSVersionTable.PSVersion.Major -ge 6 -and (Test-Path -LiteralPath $legacy)) { $shells += $legacy }
    $lines = @()
    $code = 0
    foreach ($shell in $shells) {
        $work = Join-Path $temp ('dcp-android-device-tests-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $work | Out-Null
        try {
            $r = Invoke-Native $shell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
                (Join-Path $script:RepoRoot 'tests\android\android_device_tests.ps1'), $work) $true $script:RepoRoot
            $lines += @("shell: $shell") + @($r.Lines) + @($r.Hidden)
            if ($r.Code -ne 0) { $code = $r.Code }
        } finally {
            $full = [IO.Path]::GetFullPath($work).TrimEnd('\')
            if ($full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -and (Split-Path $full -Leaf) -like 'dcp-android-device-tests-?*') {
                Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
    }
    @{ Code = $code; Lines = $lines; Hidden = @(); Skip = '' }
}

function Invoke-ValidationScriptTests {
    $shells = @((Get-Process -Id $PID).Path)
    $legacy = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if ($PSVersionTable.PSVersion.Major -ge 6 -and (Test-Path -LiteralPath $legacy)) { $shells += $legacy }
    $lines = @()
    $code = 0
    foreach ($shell in $shells) {
        $r = Invoke-Native $shell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
            (Join-Path $script:RepoRoot 'tests\validation_tests.ps1')) $true $script:RepoRoot
        $lines += @("shell: $shell") + @($r.Lines) + @($r.Hidden)
        if ($r.Code -ne 0) { $code = $r.Code }
    }
    @{ Code = $code; Lines = $lines; Hidden = @(); Skip = '' }
}

function Invoke-PtBrLocalizationChecks {
    $py = Get-Command python -ErrorAction SilentlyContinue
    if (-not $py) { return Skipped 'python is not installed' }
    $script = Join-Path $script:RepoRoot 'scripts\localization\ptbr.py'
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($cmd in @('selftest', 'validate', 'parity')) {
        $r = Invoke-Native $py.Source @($script, $cmd) $true $script:RepoRoot
        foreach ($line in @($r.Lines) + @($r.Hidden)) { $out.Add($line) }
        if ($r.Code -ne 0) { return @{ Code = $r.Code; Lines = @($out); Hidden = @(); Skip = '' } }
    }
    @{ Code = 0; Lines = @($out); Hidden = @(); Skip = '' }
}

$requiredSuites = 'dcp-build-parity-tests', 'dcp-boss-battle-tests', 'dcp-boss-battle-text-tests', 'dcp-boss-battle-menu-tests',
                  'dcp-boss-battle-record-tests', 'dcp-boss-battle-telemetry-tests', 'dcp-boss-battle-online-tests', 'dcp-boss-battle-visitor-lifecycle-tests', 'dcp-boss-battle-handoff-tests', 'dcp-boss-battle-early-story-handoff-tests', 'dcp-skip-intro-tests', 'dcp-character-highlight-tests', 'dcp-gallery-unlock-tests', 'dcp-kraken-fix-tests', 'dcp-party-pass-guard-tests', 'dcp-ai-cooking-tests', 'dcp-native-frames-tests', 'dcp-touch-absolute-tests', 'dcp-endgame-unlocks-tests', 'dcp-thread-lifecycle-tests',
                  'dcp-menu-buttons-tests', 'dcp-skip-offers-tests', 'dcp-exit-game-tests', 'dcp-feature-sites-tests', 'dcp-voice-tests',
                  'dcp-launcher-tests', 'dcp-launcher-startup-tests', 'dcp-korean-localization-tests', 'dcp-issue84-tests', 'dcp-item-attack-cap-tests',
                  'dcp-save-editor-tests', 'dcp-save-page-tests', 'dcp-inventory-editor-tests', 'dcp-character-override-tests',
                  'dcp-character-integrity-tests', 'dcp-true-aspect-tests'
$supportedBuilds = 'CUSA10454 1.00 USA', 'CUSA10454 1.01 USA', 'CUSA07001 1.00 Japan', 'CUSA07001 1.02 Japan', 'CUSA07001 1.03 Japan',
                   'CUSA10209 1.00 Asia/Hong Kong', 'CUSA10209 1.02 Asia/Hong Kong', 'CUSA10487 1.03 Europe'

$linuxLauncherSyntax = Test-Step 'Linux launcher syntax (WSL: syntax-only compile of the portable launcher sources, startup logic run; skipped without WSL)' `
    -Command { Get-LinuxScriptCommand 'test-linux-launcher.sh' } -Key 'Linux launcher syntax (WSL)' -Lane 'linux' -Nominal 60
$tests = @(
    (Test-Step 'Windows memory tests (sparse backing, commitment, aliases, release)' 'dcp-memory-windows-tests'),
    (Test-Step 'launcher tests (profiles, install, update archives, languages, prompts, settings, and the launcher UI groups: icons, licenses, header art, DPI layout, scrollbar gutter, separators, sidebar, navigation, renderer, Online page)' 'dcp-launcher-tests' -Parity -Capture),
    (Test-Step 'launcher startup without Vulkan (G8K2W: renderer fallback, recovery option, Vulkan probe scenarios, graphics card list; issue #109: interrupted renderer start)' 'dcp-launcher-startup-tests'),
    (Test-Step 'launcher static gate (source hygiene, TRG patch chain, compiler warnings, Windows syntax-only compiles)' -Script 'tests\launcher_gate_tests.ps1' -Capture `
        -Arguments @('-BuildDir', $buildDir)),
    (Test-Step 'PT-BR localization checks (ptbr.py selftest, validate, parity)' -Block { Invoke-PtBrLocalizationChecks } -Capture -Key 'PT-BR localization checks'),
    (Test-Step 'PT-BR manual visual checks (visual_assets.py validate --manuals-only, manual_repairs.py check)' -Block { Invoke-PtBrManualVisualChecks } -Capture -Key 'PT-BR manual visual checks'),
    (Test-Step 'RecompLauncher manifest tests (official schema, settings, saves, package layout, the published updaters on both manifests)' -Block { Invoke-ManifestTests } -Capture -Key 'RecompLauncher manifest tests'),
    (Test-Step 'unsupported-build diagnostics tests (direct package analysis, one-shot report, loader validators, edge cases)' 'dcp-build-diagnostics-tests' -Parity),
    (Test-Step 'canonical executable identity tests (SELF/ELF equivalence, mutations, security, installer, cache, headless CLI)' 'dcp-executable-identity-tests' -Parity),
    (Test-Step 'canonical executable identity Python parity (scripts/ps4_module.py fingerprints, profile table)' -Block { Invoke-ExecutableIdentityParity } -Capture -Key 'Executable identity Python parity'),
    (Test-Step 'game installation tests (package gates, complete packages, interrupted recovery, version switching, update removal, headless CLI)' 'dcp-game-install-tests'),
    (Test-Step 'build feature parity tests (contract, update parity, mappings, unknown builds)' 'dcp-build-parity-tests' -Parity -Capture),
    (Test-Step 'feature locator tests (Cheats, Voice Language, True Ultrawide: real and relocated images, synthetic images, known builds only)' 'dcp-feature-sites-tests' -Parity),
    (Test-Step 'trophy tests' 'dcp-trophy-tests'),
    (Test-Step 'trophy notification tests (queue order, FPS-independent timing, layout, settings, chime, headless drawing; no window or audio)' 'dcp-trophy-notice-tests'),
    (Test-Step 'bug report tests (log choice, privacy filter, preview equals request, crash dump pairing and Attach crash report)' 'dcp-incident-tests' -Parity),
    (Test-Step 'bug report crash dump upload tests (one Report ID for a report and its dump, log-only report, unsendable dump, resumed retry, receipt guard, on the loopback lobby)' 'dcp-incident-upload-tests' -Capture -Quiet -Lobby -Timing),
    (Test-Step 'Windows crash dump tests (dump path, session log pairing, collision, headless minidump write; no crash, no dialog)' 'dcp-crash-dump-tests'),
    (Test-Step 'DCP-B6DQLU GPU fatal stop tests (a GPU assertion ends with status 23 after its FATAL line, minidump and drained log; a re-entered stop ends at once; a second stop waits for the first; child processes only)' 'dcp-fatal-stop-tests' -Timing -Nominal 5),
    (Test-Step 'DCP-B6DQLU sampler lifetime tests (no sampler destroyed while a submission the GPU has not finished uses it, also under a lagging or stalled GPU; the texture cache uses the collection)' 'dcp-sampler-lifetime-tests'),
    (Test-Step 'cheat tests' 'dcp-cheats-tests' -Parity),
    (Test-Step 'Kraken crash fix tests (tentacle null mast: faulting sequence in every supported build, patch, null path, refusals)' 'dcp-kraken-fix-tests' -Parity),
    (Test-Step 'Party pass guard tests (DCP-KGKAMF: local seat test sites in every local boot image, patch, missing-seat path, refusals)' 'dcp-party-pass-guard-tests' -Parity),
    (Test-Step 'Touchscreen mode tests (PS4 Touchpad default, PS Vita Direct Touch hook sites in every local boot image, mode, mapping, tap click, refusals)' 'dcp-touch-absolute-tests' -Parity -Capture),
    (Test-Step 'Voice Language tests (DCP-EBJ9GG: six-by-six party matrix, combat bank lifetime and cooking in both languages; issue #69: narrator, NPC and enemy routes)' 'dcp-voice-tests' -Parity -Capture),
    (Test-Step 'online System type hook tests' 'dcp-system-type-tests' -Parity),
    (Test-Step 'online party snapshot tests' 'dcp-party-tests' -Parity),
    (Test-Step 'DCP-YYM3TL online Inn report-adventurers lifecycle (detached ally loader: cancel waits for the worker before its owner is freed)' 'dcp-thread-lifecycle-tests' -Timing),
    (Test-Step 'Comms Wheel tests (message ids, radial layout, hold input, wire body, limits, every language, usage counts, balloon bridge on synthetic and local boot images)' 'dcp-comms-tests' -Parity),
    (Test-Step 'Comms Wheel session tests (rules, telemetry batching, the real send entry point)' 'dcp-comms-session-tests'),
    (Test-Step 'Comms Wheel production send tests (one accepted send, one count)' 'dcp-comms-session-runtime-tests'),
    (Test-Step 'Discord Rich Presence tests (IPC frames, area lookup, activity, no Discord)' 'dcp-discord-tests'),
    (Test-Step 'True Ultrawide hook tests' 'dcp-ultrawide-tests' -Parity),
    (Test-Step 'Advanced Camera tests (settings, fit, easing, set transform, pointer, shared world hooks)' 'dcp-advanced-camera-tests'),
    (Test-Step 'True Aspect Ratio tests (16:10, 4:3 and 5:4: shapes, scenes, camera, layers, indicators, cursor and touch, overlays, real stage data; 16:9 and ultrawide unchanged)' 'dcp-true-aspect-tests' -Parity),
    (Test-Step 'AI Companion Cooking tests (native semantics, profile assignment, the six flows, planner, hook sites and virtual pad, verified builds)' 'dcp-ai-cooking-tests' -Parity),
    (Test-Step 'Stop Cooking Timer tests (held decrement on the camp timer only, camp observer, every build, integrity, online refusal)' 'dcp-cooking-timer-tests' -Parity),
    (Test-Step 'Cooking recipe tables (src/ai_cooking_recipes.c against the local CUSA10454 1.00 image; skipped without Python or the image)' -Block { Invoke-CookingRecipeTables } -Capture -Key 'Cooking recipe tables'),
    (Test-Step 'True Ultrawide side area tests' 'dcp-ultrawide-sides-tests'),
    (Test-Step 'module history tests (crash report)' 'dcp-module-history-tests'),
    (Test-Step 'MOVBE, BMI1 and LZCNT tests' 'dcp-isa-tests' -Parity),
    (Test-Step 'guest CPU self-tests (synthetic x86-64 routines through guest_cpu.h, native backend)' 'dcp-guest-cpu-tests' -Parity),
    (Test-Step 'guest hook call adapter tests (GUEST_CALL native and translated, stack and xmm arguments)' 'dcp-guest-hook-call-tests' -Parity),
    (Test-Step 'Android libSceVideoOut port state tests (handle lifecycle, output mode, buffer attribute)' 'dcp-videoout-tests' -Parity),
    (Test-Step 'portable SRT walker program tests (pointer chains, integer ops, unreadable memory, malformed programs)' 'dcp-srt-program-tests' -Parity),
    (Test-Step 'portable equeue and Android boot runtime tests (equeue user/timer/hrtimer/kqueue/cancel, thread names/counts, filesystem telemetry)' 'dcp-equeue-boot-tests' -Parity),
    (Test-Step 'Android Vulkan smoke model tests (pattern, pixel readback reference, swapchain lifecycle decisions)' 'dcp-vulkan-smoke-model-tests' -Parity),
    (Test-Step 'Android host model tests (game surface ownership, cancellable guest waits, committed buffer arenas, performance hint sessions)' 'dcp-android-host-model-tests' -Parity),
    (Test-Step 'Android pad tests (guest pad handle, on-screen controller without a gamepad, taps, merge with a gamepad)' 'dcp-android-pad-tests' -Parity),
    (Test-Step 'audio frames tests (8-channel mapping, volume, stereo fold, the Android sink ring)' 'dcp-audio-frames-tests' -Parity),
    (Test-Step 'crypto tests (SHA-1, SHA-256, HMAC, AES and RSA known answers on the platform backend)' 'dcp-crypto-tests' -Parity),
    (Test-Step 'Android game installation and Game Storage tests (stages, every build, invalid packages, cancellation, existing install kept, volumes, moves, recovery)' 'dcp-android-install-tests' -Parity),
    (Test-Step 'package unpacking tests (AES-XTS against the earlier algorithm, synthetic fake package, pipelined and sequential extraction, cancellation, failures)' 'dcp-pkg-extract-tests' -Parity),
    (Test-Step 'Android diagnostics tests (numbered session logs, export, execution environment detection, install operations and sources, Turnip driver packages, touch controls)' -Block { Invoke-AndroidDiagnosticsTests } -Capture -Key 'Android diagnostics tests'),
    (Test-Step 'Android Java compile (every app source against the SDK android.jar)' -Block { Invoke-AndroidJavaCompile } -Capture -Key 'Android Java compile'),
    (Test-Step 'Android log collection tests (device choice, session log names, crash buffer selection, numbered collections)' -Block { Invoke-AndroidLogsTests } -Capture -Key 'Android log collection tests'),
    (Test-Step 'Android package validator tests (system libraries, packaged libraries, API 30 stubs)' -Block { Invoke-AndroidPackageTests } -Capture -Key 'Android package validator tests'),
    (Test-Step 'Android device deploy tests (signing preflight, device choice, APK checks, verified transfer)' -Block { Invoke-AndroidDeviceTests } -Capture -Key 'Android device deploy tests'),
    (Test-Step 'text tests (text dialog, system font set)' 'dcp-text-tests'),
    (Test-Step 'cursor visibility tests' 'dcp-cursor-tests'),
    (Test-Step 'mouse input tests (full mouse rebinding, Pointer Control Hold / Always On, Steam Deck trackpad behavior, touchscreen behavior, controller ownership, capture rules, settings, telemetry)' 'dcp-mouse-tests'),
    (Test-Step 'SteamOS touchscreen tests (Gamescope routing, touchpad mapping, synthetic mouse suppression, mouse/trackpad regression)' 'dcp-touchscreen-steamos-tests' -Parity),
    (Test-Step 'Steam Deck trackpad tests (native touchpad, automatic pointer, click routing, mouse/controller/touchscreen regression)' 'dcp-steam-deck-trackpad-tests' -Parity),
    (Test-Step 'window fit tests' 'dcp-window-tests'),
    (Test-Step 'SDL compat tests (Proton/Wine HIDAPI default, Steam Wayland window backend)' 'dcp-sdl-compat-tests'),
    (Test-Step 'Nintendo Controls tests (DCP-AJXDPZ: the face-button swap, applied once and by no device identity, independent of Japanese Menu Buttons and Controller prompts, navigation untouched)' 'dcp-pad-face-tests' -Parity),
    (Test-Step 'Nintendo Controls runtime tests (DCP-AJXDPZ: the real runtime_pad.c on fake SDL gamepads: seven device identities at once, one global setting for every player, identical Steam Virtual Gamepads, hotplug, live change, custom mapping, Japanese Menu Buttons)' 'dcp-pad-runtime-tests' -Parity -Nominal 12),
    (Test-Step 'present tests (swapchain images, present mode, flip pacing)' 'dcp-present-tests' -Timing),
    (Test-Step 'frame pacing tests (Frame rate setting, repeat cadence, limiter)' 'dcp-frame-pacing-tests' -Timing),
    (Test-Step 'native high refresh rate tests (frames per tick, interpolation, restore, once-per-tick NP and resets, ten-minute cadence, sites in every local boot image, telemetry with no variable)' 'dcp-native-frames-tests' -Parity -Capture -Quiet),
    (Test-Step 'copy pool tests (epoch accounting, stale epoch report, callback order)' 'dcp-copy-pool-tests' -Timing),
    (Test-Step 'IRQ controller tests (concurrent first use of every interrupt, handler order, shared instance)' 'dcp-irq-controller-tests'),
    (Test-Step 'Options menu tests (chord, close gate, live and restart settings, dcp.ini, Online Play lock)' 'dcp-options-menu-tests'),
    (Test-Step 'Comms Wheel UI tests (input glue, layout, key binding)' 'dcp-comms-wheel-ui-tests'),
    (Test-Step 'AMD water workaround tests (vendor defaults, no hotkey)' 'dcp-amd-water-tests'),
    (Test-Step 'pipeline cache tests (seal, identity, warm-up mode, recovery, build gate)' 'dcp-pipeline-cache-tests'),
    (Test-Step 'GPU compatibility tests (interpolation route, integer fix, dynamic state, feedback loop, mixed samples)' 'dcp-gpu-compat-tests'),
    (Test-Step 'Vulkan compatibility tests (profiles, API negotiation, extension equivalents, fallbacks, synchronization2 conversion, render pass emulation, probe, launcher row)' 'dcp-vulkan-compat-tests'),
    (Test-Step 'Vulkan compatibility GPU tests (headless render pass, legacy barrier, descriptor set, rect/quad list tessellation fallbacks, quad list interpolation on both quad routes and the menu overlay draw sequences in every vertex input mode on this GPU; SKIPPED without one)' 'dcp-vulkan-compat-gpu-tests'),
    (Test-Step 'vertex input tests (production selection, pipeline key, prepared draws, cache entries, Vulkan commands and draw sequences; no device)' 'dcp-vertex-input-tests'),
    (Test-Step 'Issue #84 Adreno regression tests (feedback snapshot fallback, provoking pass break, static pipeline key audit, cache invalidation, diagnostics, clip distance forwarding, quad list route, vertex input route)' 'dcp-issue84-tests'),
    (Test-Step 'water diagnostics tests (AMD only, deduplication, cap)' 'dcp-water-diag-tests'),
    (Test-Step 'pixel diagnostics tests (pixel stats, format conversion, row pitch, sample cap, pre-rotation)' 'dcp-pixel-diag-tests'),
    (Test-Step 'narrow water reader tests (16:10 skip, 16:9 and ultrawide untouched, signature)' 'dcp-narrow-water-reader-tests'),
    (Test-Step 'save-data tests (mounts, Japanese startup save hook, the campaign save cheat use marks, Boss Battle isolation)' 'dcp-savedata-tests' -Parity),
    (Test-Step 'runtime file overlay tests (borrowed patch data, read observer, swapped data, layered overlays)' 'dcp-runtime-overlay-tests' -Capture -Quiet),
    (Test-Step 'runtime file I/O tests (archive offsets past 4 GiB on a sparse file, an archive served shorter than its file, read, pread and lseek shared by threads)' 'dcp-runtime-file-io-tests'),
    (Test-Step 'DCP-YE8YUH JP boot reaches title (headless: CUSA07001 1.02, native 1080p, Japanese voices, Skip Intro on, original DRACRO.CPK, no save, no keys.json)' `
        -Command { Get-HeadlessBootCommand 'CUSA07001-1.02' (@('-Name', 'DCP-YE8YUH JP 1.02 Skip Intro on', '-Voice', 'japanese', '-SkipIntro', '1', '-OriginalArchives') + $jpInterface) } `
        -Key 'DCP-YE8YUH JP boot reaches title' -Lane 'headless' -Nominal 60),
    (Test-Step 'DCP-YE8YUH JP boot reaches title, Skip Intro off (headless: CUSA07001 1.02, Japanese voices, original DRACRO.CPK, the whole native opening)' `
        -Command { Get-HeadlessBootCommand 'CUSA07001-1.02' (@('-Name', 'DCP-YE8YUH JP 1.02 Skip Intro off', '-Voice', 'japanese', '-SkipIntro', '0', '-OriginalArchives', '-TimeoutSeconds', '140') + $jpInterface) } `
        -Key 'DCP-YE8YUH JP boot reaches title, Skip Intro off' -Lane 'headless' -Nominal 110),
    (Test-Step 'headless boot reaches title (CUSA07001 1.00, Japanese voices, original DRACRO.CPK)' `
        -Command { Get-HeadlessBootCommand 'CUSA07001-1.00' (@('-Name', 'JP 1.00 original archive', '-Voice', 'japanese', '-SkipIntro', '1', '-OriginalArchives') + $jpInterface) } `
        -Key 'headless boot JP 1.00 original archive' -Lane 'headless' -Nominal 60),
    (Test-Step 'headless boot reaches title (CUSA07001 1.03, Game Default voices, DRACRO.CPK as installed)' `
        -Command { Get-HeadlessBootCommand 'CUSA07001-1.03' @('-Name', 'JP 1.03 installed archive', '-Voice', 'default', '-SkipIntro', '1') } `
        -Key 'headless boot JP 1.03 installed archive' -Lane 'headless' -Nominal 30),
    (Test-Step 'headless boot reaches title (CUSA10454 1.00 USA control, Game Default voices, from a copy of the local save: the USA builds ask the player before creating one)' `
        -Command { Get-HeadlessBootCommand 'CUSA10454-1.00' @('-Name', 'USA 1.00 control', '-Voice', 'default', '-SkipIntro', '1') -SeedSave } `
        -Key 'headless boot USA 1.00 control' -Lane 'headless' -Nominal 60),
    (Test-Step 'online appearance tests (recipe, room session, remote textures, seat-aware hooks)' 'dcp-appearance-online-tests' -Capture -Quiet),
    (Test-Step 'Character Editor release groups (save parse and write, isolation, apply and discard, identity, looks, art, UI model, composition with the translation overlay, real archives)' 'dcp-save-editor-tests' -Parity -Capture -Quiet `
        -Key 'dcp-save-editor-tests release' -Arguments @('release') -Lane 'editor' -Nominal 240),
    (Test-Step 'Save page tests (overview, DATA slots, backups, export, import, restore, PS3/Vita detection, Editor invalidation, page routing)' 'dcp-save-page-tests'),
    (Test-Step 'Inventory Editor tests (item records, catalog, edits, safety, Apply and Discard, navigation, page structure, Portuguese text)' 'dcp-inventory-editor-tests'),
    (Test-Step 'F3K8S Character stat override tests (per-field Apply semantics, STR/CON/DEX/INT/MGR/LUC live and status overrides, native fallback for untouched stats, Max HP and anti-Infinite-Health regressions, identity/multiplayer isolation, sidecar compatibility, native CUSA10454 1.00 and CUSA10209 1.00 paths)' 'dcp-character-override-tests'),
    (Test-Step 'Character Integrity tests (online_integrity.dat format, versions, corruption, atomic write, bits never cleared, save key isolation, Editor gameplay vs cosmetic Apply, failed and discarded Apply, character_overrides.dat backfill, hello field for every build)' 'dcp-character-integrity-tests' -Capture),
    (Test-Step 'test progress reporter tests (percentage, bar, ETA, check counts, timing table, redirected output, injected clock)' 'dcp-test-progress-tests'),
    (Test-Step 'test progress runner tests (tools\_progress.ps1 on synthetic time: bar, percentage, ETA, spinner line, redirected output, timing)' -Script 'tests\progress_script_tests.ps1' -Capture),
    (Test-Step 'test runner tests (tools\_test_runner.ps1 and tools\_test_history.ps1: lanes, buffered output, failures, interrupted groups, history file)' -Script 'tests\test_runner_tests.ps1' -Capture -Timing),
    (Test-Step 'validation report tests (tools\_validation.ps1 on synthetic processes: results, logs, progress, interruption, the -AndroidAll plan)' -Block { Invoke-ValidationScriptTests } -Capture -Key 'validation report tests'),
    (Test-Step 'build id tests (embedded constants, Git state, no local paths, same binary same id, a new build a new id)' -Script 'tests\build_id_tests.ps1' -Capture),
    (Test-Step 'tiling tests (GPU tile layouts and addresses)' 'dcp-tiling-tests'),
    (Test-Step 'renderer selection tests (Auto, Vulkan 1.3, 1.2 and 1.1, OpenGL, Direct3D 11, settings migration, requirements)' 'dcp-renderer-selection-tests'),
    (Test-Step 'OpenGL backend tests (detiler, emitted GLSL through glslang, no context)' 'dcp-opengl-backend-tests'),
    (Test-Step 'OpenGL fast path tests (write watch with real faults, state tracker, stream ring, no context)' 'dcp-opengl-perf-tests' -Timing),
    (Test-Step 'ANGLE dependency tests (pin, cache, extraction, DLL staging, package checks, no network)' -Script 'tests\angle_dependency_tests.ps1'),
    (Test-Step 'updater tests' 'dcp-update-tests'),
    (Test-Step 'updater network tests (504, dropped connections, stalls, redirects, retries on a loopback server)' 'dcp-update-network-tests' -Timing),
    (Test-Step 'updater helper tests' 'dcp-update-helper-tests'),
    (Test-Step 'RTC tests (Win32 file time)' 'dcp-rtc-tests'),
    (Test-Step 'Skip Offer tests (synthetic and local boot images)' 'dcp-skip-offers-tests' -Parity),
    (Test-Step 'Item Attack Cap tests (weapon clamp patch: synthetic and local boot images)' 'dcp-item-attack-cap-tests' -Parity),
    (Test-Step 'Skip Intro tests (startup logos, opening movie, first boot, title transition, all builds)' 'dcp-skip-intro-tests' -Parity),
    (Test-Step 'Character Highlight tests (setting, F7 hotkey, atlas signature table, runtime image match, mask outline)' 'dcp-character-highlight-tests' -Parity),
    (Test-Step 'Unlock Gallery tests (view, save safety, synthetic and local boot images)' 'dcp-gallery-unlock-tests' -Parity),
    (Test-Step 'Endgame unlock tests (Stables rule, independent settings, hooks, synthetic and local boot images)' 'dcp-endgame-unlocks-tests' -Parity),
    (Test-Step 'Boss Battle tests (Boss Battle screen on the native Options page, session milestones, native Win signals, Attempt/Win/Death/Quit, result bypass, Inn return and campaign restore, statistics, telemetry caps, local boot images)' 'dcp-boss-battle-tests' -Parity),
    (Test-Step 'Boss Battle text tests (every Menu & Subtitles language: official boss names, labels, Fight All, quit texts, kana Russian)' 'dcp-boss-battle-text-tests'),
    (Test-Step 'Boss Battle record tests (own data file: format, outcomes, attempt invariant, atomic replace)' 'dcp-boss-battle-record-tests'),
    (Test-Step 'Boss Battle telemetry tests (Share Boss Battle Statistics: attempt and Fight All events, modes, per-attempt integrity, frame-rate independent time, delivery queue, retries and limits; no network)' 'dcp-boss-battle-telemetry-tests'),
    (Test-Step 'Leaderboards tests (boards, filters, request bodies, answers, local records, answer cache, Show Me, character snapshots, integrity states, participation rules; no network)' 'dcp-leaderboard-tests'),
    (Test-Step 'Boss Battle menu tests (bosses 01 to 20 on the screen, Return to tavern, F4 quit path, no ImGui selector or Inn-list menu, title menu restored)' 'dcp-boss-battle-menu-tests'),
    (Test-Step 'Boss Battle Online tests (prompt once per visit, Network Status, room isolation, host authority, guest follow, Fight All checkpoint, shared Early Story hooks, follower sessions, text in every language)' 'dcp-boss-battle-online-tests'),
    (Test-Step 'Boss Battle visitor lifecycle tests (own page, Network Menu join, Inn rebuilt into stale Options mode with no menu frame and into its menu act, page back waiting for host, one guest party, host 1 then 2 of 2, first Harpy start followed, second start, Fight All)' 'dcp-boss-battle-visitor-lifecycle-tests'),
    (Test-Step 'Boss Battle handoff tests (Return to tavern keeps the shared room and resets the Boss seats natively, a lone host leaves its room, guest page closes when the host ends, host reenters as host in the same room and starts Harpy, guest becomes visitor again, Hydeland seats one local and one remote player, handoff sites on six builds)' 'dcp-boss-battle-handoff-tests'),
    (Test-Step 'Boss Battle to Early Story handoff tests (real order: host Return to tavern sends its end before the room goes neutral, guest cleanup and Early Story guest role in the Inn before host travel, nothing torn down during travel, scene-departure fallback, Boss reclaim, live characters)' 'dcp-boss-battle-early-story-handoff-tests'),
    (Test-Step 'Early Story Online tests (session rules, shadow record, writer blocks, atomic install, synthetic and local boot images)' 'dcp-early-story-tests' -Parity),
    (Test-Step 'Default message preview tests (records, preview, commit pin, synthetic and local boot images)' 'dcp-default-message-tests' -Parity),
    (Test-Step 'Japanese Menu Buttons tests (synthetic and local boot images)' 'dcp-menu-buttons-tests' -Parity),
    (Test-Step 'Korean localization tests (USA and Europe profiles, corpus, Hangul atlas and glyph table; the local USA folder is read only)' 'dcp-korean-localization-tests'),
    (Test-Step 'Exit Game tests (title text, four-row menu hooks, install checks)' 'dcp-exit-game-tests'),
    (Test-Step 'Title layout tests (four-row art patch, synthetic layouts)' 'dcp-title-layout-tests'),
    (Test-Step 'Simulated crash trigger tests (DCP_SIMULATE_CRASH parsing and wiring; nothing crashes)' 'dcp-simulate-crash-tests'),
    (Test-Step 'online tests (JSON, identity, STUN, peer transport, relay fallback, mixed rooms, failure paths, Connection test; binary WebSocket against a loopback lobby)' 'dcp-net-tests' -Capture -Quiet -Lobby -Timing),
    (Test-Step 'online build tests (every supported build''s online imports, structural relay parity, one lobby game, cheat lock)' 'dcp-online-builds-tests' -Parity -Capture -Quiet -Lobby),
    (Test-Step 'Worker tests (node --test: lobby protocol, relay routing, limits, cleanup, compatibility)' -Block { Invoke-WorkerTests } -Key 'Worker tests (node --test)'),
    $linuxLauncherSyntax,
    (Test-Step 'Linux network tests (WSL: POSIX WebSocket, the same net tests; skipped without WSL)' -Command { Get-LinuxScriptCommand 'test-linux-net.sh' } `
        -Key 'Linux network tests (WSL)' -Lane 'linux' -Nominal 180),
    (Test-Step 'Linux gate (WSL: tools/build.sh --test-only, headless tests; skipped without WSL)' -Command { Get-LinuxBuildCommand '--test-only' } `
        -Key 'Linux gate (WSL)' -Lane 'linux' -Nominal 900),
    (Test-Step 'relay source hygiene (no debug logs, no force option, no build or Windows dependency, protocols unchanged)' -Script 'tests\relay_hygiene_tests.ps1'),
    (Test-Step 'online test instance script tests (-Build, with -WhatIf only)' -Script 'tests\online_instance_tests.ps1'),
    (Test-Step 'build.ps1 waits for every loader run (a Windows-subsystem program needs the pipe)' -Script 'tests\build_script_tests.ps1'),
    (Test-Step 'test target link closure (every executable that compiles a startup phase or thread wait caller also compiles or links its definition)' -Script 'tests\link_closure_tests.ps1' -Key 'link closure'),
    (Test-Step 'touchscreen production sources (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
        -Key 'touchscreen production compile' -Arguments @('-BuildDir', $buildDir) -Nominal 40),
    (Test-Step 'online HLE tests (Matching2, libSceNet and Rudp entry points against the loopback lobby)' 'dcp-online-hle-tests' -Capture -Quiet -Lobby -Timing),
    (Test-Step 'online endpoint path, lobby sees global IPv6 (fallback report, late and early STUN, what peers receive)' 'dcp-online-hle-tests' -Capture -Quiet -Lobby -Timing `
        -Key 'endpoint path IPv6' -Arguments @('--endpoint-scenario', '2001:db8:1::10') `
        -Requires @('it sees 2001:db8:1::10', 'public endpoint unavailable, relay fallback', 'reporting public STUN endpoint 198.51.100.25:41000',
                    'lobby has observed 2001:db8:1::10, public 198.51.100.25:41000', 'lobby has observed 2001:db8:1::10, public 198.51.100.25:41001') `
        -Forbids @('reporting LAN endpoint', 'LAN lobby')),
    (Test-Step 'online endpoint path, lobby sees public IPv4 (no claim, STUN port, what peers receive)' 'dcp-online-hle-tests' -Capture -Quiet -Lobby -Timing `
        -Key 'endpoint path IPv4' -Arguments @('--endpoint-scenario', '203.0.113.9') `
        -Requires @('reporting public STUN endpoint 203.0.113.9:41001', 'lobby has 203.0.113.9:41001') `
        -Forbids @('reporting LAN endpoint', 'LAN lobby', 'lobby has observed')),
    (Test-Step 'online endpoint path, lobby connection through a proxy (issue #75: UDP on another public IPv4, late and early STUN, what peers receive)' 'dcp-online-hle-tests' -Capture -Quiet -Lobby -Timing `
        -Key 'endpoint path issue 75' -Arguments @('--endpoint-scenario', '203.0.113.12', '198.51.100.11') `
        -Requires @('reporting lobby-observed address with the local port 203.0.113.12:', 'the lobby connection and UDP use different public addresses',
                    'reporting public STUN endpoint 198.51.100.11:59547', 'lobby has observed 203.0.113.12, public 198.51.100.11:59547') `
        -Forbids @('reporting LAN endpoint', 'LAN lobby', '203.0.113.12:59547', '203.0.113.12:41000')),
    (Test-Step 'Windows log tests (closed standard streams)' 'dcp-log-tests')
)

# The default run checks the current branch's work only; -Full keeps every other suite.
$defaultFocusName = 'current branch: Shared Online with OpenCrown (PR #112) and the unified Lobby: client identification, project icons, Lobby filter, reserved DN packet types, Comms Wheel, appearance, online HLE and the Worker'
$defaultFocusSuites = @('dcp-launcher-tests', 'dcp-net-tests', 'dcp-online-hle-tests', 'dcp-appearance-online-tests', 'dcp-comms-tests', 'dcp-comms-session-tests')
$defaultFocusKeys = @('Android package validator tests', 'Linux network tests (WSL)')
$sharedOnlineWorkerSuites = @('shared_online', 'metrics', 'dashboard', 'party', 'public_lobby', 'compatibility', 'abuse', 'story_usage', 'write_budget', 'relay', 'lobby')
$androidTestSuites = @('dcp-android-install-tests', 'dcp-pkg-extract-tests', 'dcp-android-host-model-tests', 'dcp-android-pad-tests', 'dcp-videoout-tests',
                       'dcp-equeue-boot-tests', 'dcp-vulkan-smoke-model-tests')
$androidTestKeys = @('Android diagnostics tests', 'Android Java compile', 'Android log collection tests', 'Android package validator tests',
                     'Android device deploy tests', 'validation report tests')
$aiCookingSuites = @('dcp-ai-cooking-tests', 'dcp-build-parity-tests')
$cookingSuites = @('dcp-cooking-timer-tests', 'dcp-ai-cooking-tests', 'dcp-options-menu-tests', 'dcp-build-parity-tests')
$aspectRatioSuites = @('dcp-true-aspect-tests', 'dcp-ultrawide-tests', 'dcp-advanced-camera-tests', 'dcp-ultrawide-sides-tests', 'dcp-options-menu-tests',
                       'dcp-touchscreen-steamos-tests', 'dcp-touch-absolute-tests', 'dcp-steam-deck-trackpad-tests', 'dcp-mouse-tests', 'dcp-cursor-tests',
                       'dcp-present-tests', 'dcp-narrow-water-reader-tests', 'dcp-launcher-tests', 'dcp-build-parity-tests')
$aspectRatioGroups = @('targets', 'shapes', 'off', 'scenes', 'cameras', 'layers', 'motion', 'indicators', 'input', 'overlays', 'presentation',
                       'multiplayer', 'executables', 'stages')
# The result line each focused selector must print: a selector that finds nothing to check (or prints nothing) is a failure.
$defaultFocusGroups = [ordered]@{
    'dcp-launcher-tests' = @('GROUP|launcher-icons|PASS', 'GROUP|launcher-online-page|PASS', 'GROUP|launcher-mobile-ui|PASS')
    'dcp-net-tests' = @('GROUP|foundations|PASS', 'GROUP|direct|PASS', 'GROUP|relay-fallback|PASS', 'GROUP|protocol|PASS', 'GROUP|comms|PASS')
    'dcp-online-hle-tests' = @('GROUP|appearance|PASS')
    'Android package validator tests' = @('PASS  Android launcher: the project icons are the official artwork, embedded like the page icons and never fetched')
}
function Test-SelectorGiven { return [bool]($BossBattleOnline -or $BossBattleTelemetry -or $Leaderboards -or $EarlyStorySession -or $LauncherRenderer -or $HeadlessCli -or $LauncherLobby -or $DriverPage -or $CharacterHighlight -or $GameInstall -or $EditorTranslation -or $EditorRelease -or $SavePage -or $AppearanceStore -or $AppearancePoses -or $CharacterIntegrity -or $InventoryEditor -or $GamescopePacing -or $NativeHighRefreshRate -or $VulkanCompatibility -or $TouchscreenMode -or $KeyboardPlayer -or $BuildParity -or $AiCooking -or $Cooking -or $AspectRatio -or $VoiceLanguage -or $StartupBoots -or $AndroidTests -or $FullValidationFix) }
$useDefaultFocus = -not ($Full -or (Test-SelectorGiven))
$voiceLanguageSuites = @('dcp-voice-tests', 'dcp-feature-sites-tests', 'dcp-build-parity-tests', 'dcp-build-diagnostics-tests')
$bossBattleOnlineSuites = 'dcp-boss-battle-visitor-lifecycle-tests', 'dcp-boss-battle-handoff-tests', 'dcp-boss-battle-early-story-handoff-tests', 'dcp-boss-battle-online-tests', 'dcp-boss-battle-tests',
                          'dcp-boss-battle-menu-tests', 'dcp-early-story-tests', 'dcp-feature-sites-tests', 'dcp-build-parity-tests'
$bossBattleTelemetrySuites = @('dcp-boss-battle-telemetry-tests', 'dcp-boss-battle-tests', 'dcp-boss-battle-online-tests',
                               'dcp-boss-battle-record-tests', 'dcp-boss-battle-menu-tests', 'dcp-options-menu-tests', 'dcp-launcher-tests')
$leaderboardsSuites = @('dcp-leaderboard-tests', 'dcp-boss-battle-telemetry-tests', 'dcp-feature-sites-tests', 'dcp-trophy-tests', 'dcp-launcher-tests')
$earlyStorySessionSuites = 'dcp-net-tests', 'dcp-early-story-tests'
$launcherRendererSuites = @('dcp-launcher-tests', 'dcp-launcher-startup-tests')
$headlessCliSuites = @('dcp-launcher-tests')
$launcherLobbySuites = @('dcp-launcher-tests')
$driverPageSuites = @('dcp-launcher-tests')
$characterHighlightSuites = @('dcp-character-highlight-tests')
$fullValidationFixSuites = @('dcp-character-integrity-tests', 'dcp-incident-tests')
$fullValidationFixTests = @('dcp-character-integrity-tests', 'dcp-incident-tests', 'tests\launcher_gate_tests.ps1', 'tests\angle_dependency_tests.ps1',
                            'Linux launcher syntax (WSL)', 'tests\test_runner_tests.ps1', 'validation report tests')
$startupBootsBuildTargets = @('dragons_crown_pro')
$gameInstallBuildTargets = @('dcp-game-install-tests', 'dcp-executable-identity-tests', 'launcher/CMakeFiles/dcp_launcher.dir/launcher.cpp.obj')
$editorTranslationSuites = @('dcp-save-editor-tests')
$editorReleaseSuites = @('dcp-save-editor-tests', 'dcp-runtime-overlay-tests', 'dcp-appearance-online-tests')
$savePageSuites = @('dcp-save-page-tests', 'dcp-save-editor-tests', 'dcp-inventory-editor-tests', 'dcp-character-override-tests', 'dcp-savedata-tests',
                    'dcp-character-integrity-tests', 'dcp-launcher-tests', 'dcp-build-parity-tests')
# The PS3 import and backup groups -SavePage requires from dcp-save-page-tests on Windows and on Linux: a group that is
# missing fails the run.
$savePageGroups = @('GROUP|save-page-ps3|PASS', 'GROUP|save-page-ps3-plaintext|PASS', 'GROUP|save-page-ps3-layout|PASS',
                    'GROUP|save-page-ps3-layout38|PASS', 'GROUP|save-page-ps3-mutations|PASS', 'GROUP|save-page-ps3-v38-import|PASS',
                    'GROUP|save-page-restore|PASS', 'GROUP|save-page-backup|PASS', 'GROUP|save-page-import|PASS',
                    'GROUP|save-page-archives|PASS', 'GROUP|save-page-backup-list|PASS', 'GROUP|save-page-backup-import|PASS',
                    'GROUP|save-page-choosers|PASS', 'GROUP|save-page-backup-localization|PASS', 'GROUP|save-page-appearance|PASS')
$appearanceStoreSuites = @('dcp-save-editor-tests', 'dcp-save-page-tests', 'dcp-inventory-editor-tests', 'dcp-character-override-tests',
                           'dcp-character-integrity-tests', 'dcp-appearance-online-tests', 'dcp-runtime-overlay-tests', 'dcp-launcher-tests',
                           'dcp-build-parity-tests')
# The groups -AppearanceStore requires on Windows and on Linux: a group that is missing fails the run.
$appearanceStoreGroups = [ordered]@{
    'dcp-save-editor-tests appearance-store' = 'GROUP|editor-appearance-store|PASS'
    'dcp-save-page-tests' = 'GROUP|save-page-appearance|PASS'
    'Linux appearance store tests (WSL)' = 'GROUP|editor-appearance-store|PASS'
}
$appearancePosesSuites = @('dcp-save-editor-tests', 'dcp-appearance-online-tests', 'dcp-build-parity-tests')
# The groups -AppearancePoses requires on Windows and on Linux: a group that is missing fails the run.
$appearancePosesGroups = [ordered]@{
    'dcp-save-editor-tests appearance-poses' = @('GROUP|editor-identity|PASS', 'GROUP|editor-looks|PASS', 'GROUP|editor-real-hooks|PASS', 'GROUP|editor-real-poses|PASS')
    'Linux appearance poses tests (WSL)' = @('GROUP|editor-identity|PASS', 'GROUP|editor-looks|PASS', 'GROUP|editor-real-hooks|PASS', 'GROUP|editor-real-poses|PASS')
}
$inventoryEditorSuites = @('dcp-inventory-editor-tests', 'dcp-save-editor-tests')
$characterIntegritySuites = @('dcp-character-integrity-tests', 'dcp-character-override-tests', 'dcp-savedata-tests', 'dcp-cheats-tests', 'dcp-inventory-editor-tests',
                               'dcp-leaderboard-tests', 'dcp-boss-battle-telemetry-tests', 'dcp-boss-battle-tests', 'dcp-cooking-timer-tests', 'dcp-ai-cooking-tests',
                               'dcp-save-editor-tests')
# Suites the selector runs with its own arguments, so that their groups are captured and required.
$characterIntegrityOwnSuites = @('dcp-character-integrity-tests', 'dcp-cooking-timer-tests', 'dcp-ai-cooking-tests', 'dcp-save-editor-tests')
# Every regression group must report its own result.
$characterIntegrityGroups = @('dcp-65hd6c', 'dcp-n22gtm', 'dcp-5c97ny', 'slot-divergence-c8e4b2', 'final-fix-d9a7e3', 'last-gaps-b4f8c2', 'coverage-e7b4d9', 'rename-f3a8c7', 'tower-model', 'legacy-recovery-e8c4f7', 'migration-safety-c9f3a7')
# The groups the other suites of the selector must print, on Windows and on Linux: a group that is missing fails the run.
$characterIntegritySuiteGroups = [ordered]@{
    'dcp-cheats-tests' = @('GROUP|online-integrity-cheat-use|PASS', 'GROUP|online-integrity-cheat-benefits|PASS')
    'dcp-savedata-tests' = @('GROUP|runtime-integrity-benefits|PASS', 'GROUP|runtime-integrity-threads|PASS')
    'dcp-cooking-timer-tests' = @('GROUP|cooking-timer-integrity|PASS', 'GROUP|cooking-timer|PASS')
    'dcp-save-editor-tests crc' = @('GROUP|editor-save-crc|PASS')
}
# Needs the development lobby: without Node the group prints SKIP and the run reports it as skipped.
$characterIntegrityLobbyGroups = @('tower-worker', 'legacy-recovery-worker', 'migration-safety-worker')
$gamescopePacingSuites = @('dcp-present-tests', 'dcp-frame-pacing-tests')
$nativeHighRefreshRateSuites = @('dcp-native-frames-tests', 'dcp-frame-pacing-tests', 'dcp-present-tests', 'dcp-options-menu-tests',
                                 'dcp-launcher-tests', 'dcp-build-parity-tests')
$vulkanCompatibilitySuites = @('dcp-vulkan-compat-tests', 'dcp-vulkan-compat-gpu-tests', 'dcp-renderer-selection-tests', 'dcp-gpu-compat-tests', 'dcp-pipeline-cache-tests',
                               'dcp-issue84-tests', 'dcp-opengl-backend-tests', 'dcp-launcher-startup-tests', 'dcp-options-menu-tests', 'dcp-launcher-tests', 'dcp-incident-tests', 'dcp-vertex-input-tests')
# The groups each suite must print, on Windows and on Linux: a group that is missing fails the run.
$vulkanCompatibilityGroups = [ordered]@{
    'dcp-vertex-input-tests' = @('selection', 'key', 'prepared-reuse', 'fetch-identity', 'descriptions', 'cache', 'commands', 'sequences' | ForEach-Object { "GROUP|vertex-input-$_|PASS" })
    'dcp-incident-tests' = @('GROUP|vertex-input-report|PASS')
    'dcp-vulkan-compat-tests' = @('profiles', 'negotiation', 'sync', 'render-pass', 'renderer' | ForEach-Object { "GROUP|vulkan-compat-$_|PASS" })
    'dcp-vulkan-compat-gpu-tests' = @('GROUP|vertex-input-gpu|PASS') + @('vulkan12-render-pass-legacy-sync-descriptor-sets', 'vulkan11-render-pass-legacy-sync-descriptor-sets',
        'vulkan12-extensions', 'vulkan11-extensions' | ForEach-Object { "GROUP|vulkan-compat-gpu-$_|PASS" })
}
$touchscreenModeSuites = @('dcp-touch-absolute-tests', 'dcp-touchscreen-steamos-tests', 'dcp-steam-deck-trackpad-tests', 'dcp-mouse-tests',
                           'dcp-pad-runtime-tests', 'dcp-android-pad-tests', 'dcp-sdl-compat-tests',
                           'dcp-launcher-tests', 'dcp-build-parity-tests', 'dcp-options-menu-tests')
$keyboardPlayerSuites = @('dcp-pad-runtime-tests', 'dcp-android-pad-tests', 'dcp-launcher-tests', 'dcp-mouse-tests', 'dcp-steam-deck-trackpad-tests',
                          'dcp-options-menu-tests')
$buildParitySuites = @('dcp-build-parity-tests', 'dcp-feature-sites-tests', 'dcp-boss-battle-tests', 'dcp-item-attack-cap-tests', 'dcp-kraken-fix-tests', 'dcp-party-pass-guard-tests', 'dcp-ai-cooking-tests', 'dcp-cooking-timer-tests',
                       'dcp-skip-intro-tests', 'dcp-skip-offers-tests', 'dcp-gallery-unlock-tests', 'dcp-endgame-unlocks-tests', 'dcp-menu-buttons-tests',
                       'dcp-exit-game-tests', 'dcp-system-type-tests', 'dcp-build-diagnostics-tests', 'dcp-executable-identity-tests', 'dcp-options-menu-tests', 'dcp-launcher-tests',
                       'dcp-inventory-editor-tests', 'dcp-save-editor-tests', 'dcp-character-integrity-tests')
$buildParityGroups = [ordered]@{
    'dcp-build-parity-tests' = 'GROUP|parity-contract|PASS'
    'dcp-launcher-tests build-profiles' = 'GROUP|launcher-build-profiles|PASS'
    'dcp-launcher-tests online-page' = 'GROUP|launcher-online-page|PASS'
    'dcp-character-integrity-tests' = 'GROUP|integrity-hello|PASS'
    'dcp-inventory-editor-tests localization' = 'GROUP|inventory-localization|PASS'
    'dcp-save-editor-tests localization' = 'GROUP|editor-localization|PASS'
    'build parity production compile' = 'GROUP|build-parity-compile|PASS'
}
# What -Full requires on Windows and in the Linux gate, over the selectors' own lists: a group that is missing fails the run.
function Get-FullGroups([bool]$WindowsLobby, [bool]$LinuxLobby) {
    $integrity = @($characterIntegrityGroups + 'hello' | ForEach-Object { "GROUP|integrity-$_|PASS" })
    $worker = @($characterIntegrityLobbyGroups | ForEach-Object { "GROUP|integrity-$_|PASS" })
    $windows = [ordered]@{ 'dcp-character-integrity-tests' = $integrity }
    foreach ($table in $characterIntegritySuiteGroups, $vulkanCompatibilityGroups) {
        foreach ($key in $table.Keys) { if ($key -notlike '* crc') { $windows[$key] = $table[$key] } }
    }
    $windows['dcp-true-aspect-tests'] = @($aspectRatioGroups | ForEach-Object { "GROUP|true-aspect-$_|PASS" })
    $windows['dcp-save-page-tests'] = $savePageGroups
    $windows['dcp-inventory-editor-tests'] = @('GROUP|inventory-localization|PASS')
    $windows['dcp-launcher-tests'] = @('GROUP|launcher-build-profiles|PASS', 'GROUP|launcher-online-page|PASS', 'GROUP|launcher-true-aspect|PASS')
    $windows['dcp-build-parity-tests'] = @('GROUP|parity-contract|PASS')
    $windows['RecompLauncher manifest tests'] = @('GROUP|recomplauncher-manifest|PASS')
    $linux = @($windows.Values | ForEach-Object { $_ })
    if ($WindowsLobby) { $windows['dcp-character-integrity-tests'] = $integrity + $worker }
    $windows['production compile'] = @('GROUP|release-compile|PASS')
    $windows['Linux gate (WSL)'] = $linux + @(if ($LinuxLobby) { $worker })
    return $windows
}
if ($VoiceLanguage) {
    $tests = @(
        ($tests | Where-Object { $voiceLanguageSuites -contains $_.Exe -and $_.Exe -ne 'dcp-build-parity-tests' })
        (Test-Step 'DCP-EBJ9GG build parity (loaded hooks, native cooking cue tables and installed archives)' 'dcp-build-parity-tests' -Capture `
            -Key 'dcp-build-parity-tests voice' -Arguments @('voice'))
    )
    $requiredSuites = $voiceLanguageSuites
} elseif ($BossBattleOnline) {
    $tests = @($tests | Where-Object { $bossBattleOnlineSuites -contains $_.Exe })
    $requiredSuites = $bossBattleOnlineSuites
} elseif ($BossBattleTelemetry) {
    $tests = @(
        ($tests | Where-Object { $bossBattleTelemetrySuites -contains $_.Exe -and $_.Exe -ne 'dcp-launcher-tests' })
        (Test-Step 'launcher settings and Share Boss Battle Statistics (dcp-launcher-tests)' 'dcp-launcher-tests' -Capture)
        (Test-Step 'Boss Battle Worker suites (node --test: counters, shared results, dashboard, sessions; in-process lobby, no network)' `
            -Block { Invoke-WorkerTests @('boss_usage', 'boss_telemetry', 'boss_battle_session', 'dashboard', 'metrics', 'party') } `
            -Key 'Boss Battle Worker suites (node --test)')
    )
    $requiredSuites = $bossBattleTelemetrySuites
} elseif ($Leaderboards) {
    $tests = @(
        ($tests | Where-Object { $leaderboardsSuites -contains $_.Exe -and $_.Exe -notin @('dcp-launcher-tests', 'dcp-feature-sites-tests') })
        (Test-Step 'launcher Leaderboards and Editor field hover, focus and layout in EN and PT-BR at 100%, 150% and 225% (headless)' 'dcp-launcher-tests' -Capture -Arguments @('leaderboards'))
        (Test-Step 'Combat Statistics damage site, signature search and attribution (local boot images, headless)' 'dcp-feature-sites-tests' -Arguments @('combat'))
        (Test-Step 'Leaderboards Worker suites (node --test: rankings, characters, Gold Held, consents, periods, parties, Fight All, privacy, migration; in-process lobby, no network)' `
            -Block { Invoke-WorkerTests @('leaderboards', 'combat_statistics', 'game_records', 'characters', 'leaderboard_summary', 'boss_telemetry', 'boss_battle_session', 'dashboard', 'metrics', 'party', 'relay', 'story_session') } `
            -Key 'Leaderboards Worker suites (node --test)')
    )
    $requiredSuites = $leaderboardsSuites
} elseif ($EarlyStorySession) {
    $tests = @(
        (Test-Step 'DCP-7G8RZV Early Story transition/session regression (dcp-net-tests early-story-session)' 'dcp-net-tests' -Capture `
            -Key 'dcp-net-tests early-story-session' -Arguments @('early-story-session')),
        (Test-Step 'Early Story Online tests (session rules, shadow record, writer blocks, atomic install, synthetic and local boot images)' 'dcp-early-story-tests')
    )
    $requiredSuites = $earlyStorySessionSuites
} elseif ($LauncherRenderer) {
    $tests = @(
        (Test-Step 'DCP-RFWKVY launcher renderer and presentation (dcp-launcher-tests renderer)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests renderer' -Arguments @('renderer')),
        (Test-Step 'issue #109 launcher startup wiring (dcp-launcher-tests startup: recovery record, steps, Android and game renderer untouched)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests startup' -Arguments @('startup')),
        ($tests | Where-Object { $_.Exe -eq 'dcp-launcher-startup-tests' })
    )
    $requiredSuites = $launcherRendererSuites
} elseif ($HeadlessCli) {
    $tests = @(
        (Test-Step 'headless command interface (dcp-launcher-tests headless: --install, --check-game, skipped-launcher patches)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests headless' -Arguments @('headless')),
        $linuxLauncherSyntax
    )
    $requiredSuites = $headlessCliSuites
} elseif ($LauncherLobby) {
    $tests = @(
        (Test-Step 'unified Lobby, Friends and project icons (dcp-launcher-tests lobby: identification, three filters, counts, icon sizes, DPI and phone layouts)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests lobby' -Arguments @('lobby')),
        (Test-Step 'Linux launcher tests (WSL: tools/build.sh --launcher; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--launcher' } `
            -Key 'Linux launcher tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $launcherLobbySuites
} elseif ($DriverPage) {
    $tests = @(
        (Test-Step 'Android Drivers page (dcp-launcher-tests driver-page: selection, GPU Memory Mode by touch and controller)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests driver-page' -Arguments @('driver-page')),
        (Test-Step 'Linux launcher tests (WSL: tools/build.sh --launcher; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--launcher' } `
            -Key 'Linux launcher tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $driverPageSuites
} elseif ($CharacterHighlight) {
    $tests = @(
        ($tests | Where-Object { $characterHighlightSuites -contains $_.Exe })
        (Test-Step 'Linux Character Highlight tests (WSL: tools/build.sh --character-highlight; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--character-highlight' } `
            -Key 'Linux Character Highlight tests (WSL)' -Lane 'linux' -Nominal 120)
    )
    $requiredSuites = $characterHighlightSuites
} elseif ($GameInstall) {
    $tests = @(
        (Test-Step 'game installation tests (ImGui source menus and removal dialogs, packages, recovery, switching, rollback, headless CLI)' 'dcp-game-install-tests'),
        (Test-Step 'extracted partial update installation' 'dcp-executable-identity-tests' -Arguments @('game-install')),
        (Test-Step 'canonical executable identity Python parity' -Block { Invoke-ExecutableIdentityParity } -Capture -Key 'Executable identity Python parity'),
        (Test-Step 'Linux game installation and headless ImGui tests (WSL)' -Command { Get-LinuxScriptCommand 'test-linux-launcher.sh' @('--game-install') })
    )
    $requiredSuites = @('dcp-game-install-tests', 'dcp-executable-identity-tests')
} elseif ($EditorTranslation) {
    $tests = @(
        (Test-Step 'Character Editor + translation overlay tests (custom looks composed on the translated DRACRO.CPK, every supported build and language)' 'dcp-save-editor-tests' -Parity -Capture -Quiet `
            -Key 'dcp-save-editor-tests appearance-translation' -Arguments @('appearance-translation'))
    )
    $requiredSuites = $editorTranslationSuites
} elseif ($SavePage) {
    $tests = @(
        (Test-Step 'Save page tests (PS3 layouts 36 and 38, RPCS3 and encrypted PS3 imports, mutations, PS4/Vita, archives, backups of every region, Import backup, chooser filters, restore and localization)' 'dcp-save-page-tests' -Capture),
        (Test-Step 'Character Editor quick groups (save parse and write, isolation, apply and discard, identity, looks, art, UI model)' 'dcp-save-editor-tests' `
            -Key 'dcp-save-editor-tests quick' -Arguments @('quick')),
        (Test-Step 'Inventory Editor tests (item records, catalog, edits, safety, Apply and Discard, navigation, page structure, Portuguese text)' 'dcp-inventory-editor-tests'),
        (Test-Step 'F3K8S Character stat override tests (per-field Apply semantics, live and status overrides, sidecar compatibility)' 'dcp-character-override-tests'),
        (Test-Step 'save-data tests (mounts, Japanese startup save hook, the campaign save cheat use marks, Boss Battle isolation)' 'dcp-savedata-tests'),
        (Test-Step 'Character Integrity tests (online_integrity.dat, marks kept across imports and restores)' 'dcp-character-integrity-tests'),
        (Test-Step 'Launcher UI language (English and Portuguese (Brazil))' 'dcp-launcher-tests' `
            -Key 'dcp-launcher-tests launcher-language' -Arguments @('launcher-language')),
        (Test-Step 'Supported-build parity contract (eight builds, synthetic executables)' 'dcp-build-parity-tests' -Capture -Quiet `
            -Key 'dcp-build-parity-tests contract' -Arguments @('contract')),
        (Test-Step 'Linux Save page tests (WSL: tools/build.sh --save-page)' -Command { Get-LinuxBuildCommand '--save-page' } `
            -Key 'Linux Save page tests (WSL)' -Lane 'linux' -Nominal 240)
    )
    $requiredSuites = $savePageSuites
} elseif ($AppearanceStore) {
    $tests = @(
        (Test-Step 'Appearance store regression (dcp-save-editor-tests appearance-store: synthetic version 3 store, recovery, copy before replacing, file state after a rollback, read and write failures, every action of the six classes)' 'dcp-save-editor-tests' -Capture `
            -Key 'dcp-save-editor-tests appearance-store' -Arguments @('appearance-store')),
        (Test-Step 'Save page tests (the Appearance Editor after Import PS4, PS3, RPCS3 layouts 36 and 38, Import backup and Restore backup, and every other Save page group)' 'dcp-save-page-tests' -Capture),
        (Test-Step 'Character Editor quick groups (save parse and write, isolation, apply and discard, identity, appearance store, looks, art, UI model)' 'dcp-save-editor-tests' `
            -Key 'dcp-save-editor-tests quick' -Arguments @('quick')),
        (Test-Step 'Inventory Editor tests (item records, catalog, edits, safety, Apply and Discard, navigation, page structure, Portuguese text)' 'dcp-inventory-editor-tests'),
        (Test-Step 'F3K8S Character stat override tests (per-field Apply semantics, live and status overrides, sidecar compatibility)' 'dcp-character-override-tests'),
        (Test-Step 'Character Integrity tests (online_integrity.dat, Editor Apply classification)' 'dcp-character-integrity-tests'),
        (Test-Step 'online appearance tests (recipe, room session, remote textures, seat-aware hooks)' 'dcp-appearance-online-tests'),
        (Test-Step 'runtime file overlay tests (borrowed patch data, read observer, swapped data, layered overlays)' 'dcp-runtime-overlay-tests'),
        (Test-Step 'Launcher UI language (English and Portuguese (Brazil))' 'dcp-launcher-tests' `
            -Key 'dcp-launcher-tests launcher-language' -Arguments @('launcher-language')),
        (Test-Step 'Supported-build parity contract (eight builds, synthetic executables)' 'dcp-build-parity-tests' -Capture -Quiet `
            -Key 'dcp-build-parity-tests contract' -Arguments @('contract')),
        (Test-Step 'Linux appearance store tests (WSL: tools/build.sh --appearance-store)' -Command { Get-LinuxBuildCommand '--appearance-store' } `
            -Key 'Linux appearance store tests (WSL)' -Lane 'linux' -Nominal 240)
    )
    $requiredSuites = $appearanceStoreSuites
} elseif ($AppearancePoses) {
    $tests = @(
        (Test-Step 'Appearance poses (dcp-save-editor-tests appearance-poses: effect, Teleport and thrown weapon hooks on synthetic and local boot images, part tables, part ownership in every pose of the real atlases, thrown weapon textures)' 'dcp-save-editor-tests' -Capture `
            -Key 'dcp-save-editor-tests appearance-poses' -Arguments @('appearance-poses')),
        (Test-Step 'online appearance tests (recipe, room session, remote textures, seat-aware hooks, remote Teleport and thrown weapons)' 'dcp-appearance-online-tests'),
        (Test-Step 'Supported-build parity (patched ranges of every feature on the local boot images, synthetic contract)' 'dcp-build-parity-tests'),
        (Test-Step 'Linux appearance poses tests (WSL: tools/build.sh --appearance-poses)' -Command { Get-LinuxBuildCommand '--appearance-poses' } `
            -Key 'Linux appearance poses tests (WSL)' -Lane 'linux' -Nominal 240)
    )
    $requiredSuites = $appearancePosesSuites
} elseif ($CharacterIntegrity) {
    $tests = @(
        (Test-Step 'Character Integrity tests (marks, DATA slot copies, New Game before its first save, waiting cheats and totals, older saves, Tower of Mirages end to end)' `
            'dcp-character-integrity-tests' -Capture -Lobby)
        ($tests | Where-Object { $characterIntegrityOwnSuites -notcontains $_.Exe -and $characterIntegritySuites -contains $_.Exe } | ForEach-Object { $_.Capture = $true; $_ })
        (Test-Step 'Stop Cooking Timer (held decrement, camp observer, integrity of every benefit, every research image required)' 'dcp-cooking-timer-tests' -Capture `
            -Key 'dcp-cooking-timer-tests' -Arguments @('--require-images'))
        (Test-Step 'AI Companion Cooking (simulated camps, native hooks, every research image required, eight-build matrix)' 'dcp-ai-cooking-tests' -Capture `
            -Key 'dcp-ai-cooking-tests' -Arguments @('--require-images'))
        (Test-Step 'Save checksum (standard vector, block boundaries, misaligned buffers, whole saves of every build, single-byte changes, files)' 'dcp-save-editor-tests' -Capture `
            -Key 'dcp-save-editor-tests crc' -Arguments @('crc'))
        ($tests | Where-Object { $_.Key -eq 'Worker tests (node --test)' })
        (Test-Step 'character integrity production sources compile without a warning' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'character integrity production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'character-integrity') -Nominal 60)
        (Test-Step 'Linux character integrity tests (WSL: tools/build.sh --character-integrity; skipped with -SkipLinux or without WSL)' `
            -Command { Get-LinuxBuildCommand '--character-integrity' } -Key 'Linux character integrity tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $characterIntegritySuites
} elseif ($InventoryEditor) {
    $tests = @(
        (Test-Step 'Inventory Editor tests (item records, catalog, edits, safety, Apply and Discard, navigation, page structure, Portuguese text)' 'dcp-inventory-editor-tests'),
        (Test-Step 'Character Editor quick groups (save parse and write, isolation, apply and discard, identity, looks, art, UI model)' 'dcp-save-editor-tests' `
            -Key 'dcp-save-editor-tests quick' -Arguments @('quick'))
    )
    $requiredSuites = $inventoryEditorSuites
} elseif ($GamescopePacing) {
    $tests = @($tests | Where-Object { $gamescopePacingSuites -contains $_.Exe })
    $requiredSuites = $gamescopePacingSuites
} elseif ($NativeHighRefreshRate) {
    $tests = @(
        ($tests | Where-Object { $nativeHighRefreshRateSuites -contains $_.Exe -and $_.Exe -ne 'dcp-build-parity-tests' -and -not $_.Key })
        (Test-Step 'Supported-build parity contract (eight builds, synthetic executables)' 'dcp-build-parity-tests' -Capture -Quiet `
            -Key 'dcp-build-parity-tests contract' -Arguments @('contract'))
        (Test-Step 'Linux native high refresh rate tests (WSL: tools/build.sh --native-frames; skipped without WSL)' -Command { Get-LinuxBuildCommand '--native-frames' } `
            -Key 'Linux native high refresh rate tests (WSL)' -Lane 'linux' -Nominal 240)
    )
    $requiredSuites = $nativeHighRefreshRateSuites
} elseif ($VulkanCompatibility) {
    $tests = @(
        ($tests | Where-Object { $vulkanCompatibilitySuites -contains $_.Exe -and -not $_.Key } | ForEach-Object { if ($vulkanCompatibilityGroups.Contains($_.Exe)) { $_.Capture = $true }; $_ })
        (Test-Step 'Vulkan renderer production sources (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'Vulkan renderer production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'vulkan-renderer') -Nominal 90)
        (Test-Step 'Linux Vulkan renderer build and tests (WSL: tools/build.sh --vulkan-compatibility; skipped with -SkipLinux or without WSL)' `
            -Command { Get-LinuxBuildCommand '--vulkan-compatibility' } -Key 'Linux Vulkan compatibility tests (WSL)' -Lane 'linux' -Nominal 600)
    )
    $requiredSuites = $vulkanCompatibilitySuites
} elseif ($TouchscreenMode) {
    $tests = @(
        ($tests | Where-Object { $_.Exe -eq 'dcp-touch-absolute-tests' })
        (Test-Step 'touchscreen mode settings, Controls page and Portuguese text (dcp-launcher-tests touchscreen)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests touchscreen' -Arguments @('touchscreen'))
        (Test-Step 'touchscreen hooks beside every other feature on each local executable (dcp-build-parity-tests touchscreen)' 'dcp-build-parity-tests' -Capture `
            -Key 'dcp-build-parity-tests touchscreen' -Arguments @('touchscreen'))
        ($tests | Where-Object { $_.Key -eq 'touchscreen production compile' -or $_.Script -eq 'tests\build_script_tests.ps1' })
        ($tests | Where-Object { $_.Exe -in 'dcp-touchscreen-steamos-tests', 'dcp-steam-deck-trackpad-tests', 'dcp-mouse-tests', 'dcp-options-menu-tests',
                                          'dcp-pad-runtime-tests', 'dcp-android-pad-tests', 'dcp-sdl-compat-tests' })
    )
    $requiredSuites = $touchscreenModeSuites
} elseif ($KeyboardPlayer) {
    $tests = @(
        (Test-Step 'Keyboard Player runtime tests (ISSUE108-F8C294: the real runtime_pad.c on fake SDL gamepads, every setting, hotplug)' 'dcp-pad-runtime-tests' -Capture `
            -Key 'dcp-pad-runtime-tests issue108' -Arguments @('issue108') -Parity)
        (Test-Step 'keyboard-player settings, Controls page, Portuguese text and frames at every scale (dcp-launcher-tests keyboard-player)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests keyboard-player' -Arguments @('keyboard-player'))
        (Test-Step 'controller-assignment settings, Controls rows, Portuguese text and frames at every scale (dcp-launcher-tests controller-assignment)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests controller-assignment' -Arguments @('controller-assignment'))
        ($tests | Where-Object { $_.Exe -in 'dcp-android-pad-tests', 'dcp-mouse-tests', 'dcp-steam-deck-trackpad-tests', 'dcp-options-menu-tests' -and -not $_.Key })
    )
    $requiredSuites = $keyboardPlayerSuites
} elseif ($AiCooking) {
    $tests = @(
        (Test-Step 'AI Companion Cooking (simulated camps, native hooks, every research image required, eight-build matrix)' 'dcp-ai-cooking-tests' -Capture `
            -Key 'dcp-ai-cooking-tests' -Arguments @('--require-images'))
        ($tests | Where-Object { $_.Key -eq 'Cooking recipe tables' })
        (Test-Step 'supported-build parity contract (dcp-build-parity-tests contract: AI Companion Cooking offered and refused on all eight builds)' 'dcp-build-parity-tests' -Capture `
            -Key 'dcp-build-parity-tests contract' -Arguments @('contract') -Nominal 90)
        (Test-Step 'AI Companion Cooking production sources (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'ai cooking production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'ai-cooking') -Nominal 60)
        (Test-Step 'Linux AI Companion Cooking tests (WSL: tools/build.sh --ai-cooking; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--ai-cooking' } `
            -Key 'Linux AI Companion Cooking tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $aiCookingSuites
} elseif ($Cooking) {
    $tests = @(
        (Test-Step 'Stop Cooking Timer (held decrement, camp observer, every research image required)' 'dcp-cooking-timer-tests' -Capture `
            -Key 'dcp-cooking-timer-tests' -Arguments @('--require-images'))
        (Test-Step 'AI Companion Cooking (simulated camps, native hooks, every research image required, eight-build matrix)' 'dcp-ai-cooking-tests' -Capture `
            -Key 'dcp-ai-cooking-tests' -Arguments @('--require-images'))
        (Test-Step 'Options menu tests (F1 rows, launcher defaults, live settings)' 'dcp-options-menu-tests' -Capture -Key 'dcp-options-menu-tests')
        (Test-Step 'supported-build parity contract (dcp-build-parity-tests contract: cooking features offered and refused on all eight builds)' 'dcp-build-parity-tests' -Capture `
            -Key 'dcp-build-parity-tests contract' -Arguments @('contract') -Nominal 90)
        (Test-Step 'cooking production sources (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'cooking production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'ai-cooking') -Nominal 60)
        (Test-Step 'Linux cooking tests (WSL: tools/build.sh --cooking; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--cooking' } `
            -Key 'Linux cooking tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $cookingSuites
} elseif ($AspectRatio) {
    $tests = @(
        (Test-Step 'True Aspect Ratio (production hooks on real target sizes, every research image and the real stage data required)' 'dcp-true-aspect-tests' -Capture `
            -Key 'dcp-true-aspect-tests' -Arguments @('--require-images'))
        ($tests | Where-Object { $aspectRatioSuites -contains $_.Exe -and $_.Exe -notin 'dcp-true-aspect-tests', 'dcp-launcher-tests', 'dcp-build-parity-tests' })
        (Test-Step 'aspect ratio settings, rows, old configurations and Portuguese text (dcp-launcher-tests true-aspect)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests true-aspect' -Arguments @('true-aspect'))
        (Test-Step 'supported-build parity contract (dcp-build-parity-tests contract: the aspect ratio hooks on all eight builds)' 'dcp-build-parity-tests' -Capture `
            -Key 'dcp-build-parity-tests contract' -Arguments @('contract') -Nominal 90)
        ($tests | Where-Object { $_.Key -in 'Android diagnostics tests', 'Android package validator tests', 'Android Java compile', 'link closure' })
        (Test-Step 'aspect ratio production sources (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'aspect ratio production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'aspect-ratio') -Nominal 90)
        (Test-Step 'Linux aspect ratio tests (WSL: tools/build.sh --aspect-ratio; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--aspect-ratio' } `
            -Key 'Linux aspect ratio tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $aspectRatioSuites
} elseif ($BuildParity) {
    $grouped = 'dcp-launcher-tests', 'dcp-inventory-editor-tests', 'dcp-save-editor-tests'
    $tests = @(
        (Test-Step 'build identities, packages, languages, resolutions and Boss Battle availability (dcp-launcher-tests build-profiles)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests build-profiles' -Arguments @('build-profiles'))
        (Test-Step 'Online page structure and save-title routing (dcp-launcher-tests online-page)' 'dcp-launcher-tests' -Capture `
            -Key 'dcp-launcher-tests online-page' -Arguments @('online-page'))
        (Test-Step 'Inventory Editor names and modifiers in the launcher language (dcp-inventory-editor-tests localization)' 'dcp-inventory-editor-tests' -Capture `
            -Key 'dcp-inventory-editor-tests localization' -Arguments @('localization'))
        (Test-Step 'Appearance Editor colour names in the launcher language (dcp-save-editor-tests localization)' 'dcp-save-editor-tests' -Capture `
            -Key 'dcp-save-editor-tests localization' -Arguments @('localization'))
        ($tests | Where-Object { $buildParitySuites -contains $_.Exe -and $grouped -notcontains $_.Exe })
        ($tests | Where-Object { $_.Script -eq 'tests\online_instance_tests.ps1' })
        (Test-Step 'build parity production sources (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'build parity production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'build-parity') -Nominal 60)
    )
    $requiredSuites = $buildParitySuites
} elseif ($EditorRelease) {
    $tests = @($tests | Where-Object { $editorReleaseSuites -contains $_.Exe })
    $tests += Test-Step 'Linux Character Editor release groups (WSL: tools/build.sh --editor, builds only the Editor test targets; skipped without WSL)' -Command { Get-LinuxBuildCommand '--editor' } `
        -Key 'Linux Character Editor release groups (WSL)' -Nominal 400
    $requiredSuites = $editorReleaseSuites
} elseif ($StartupBoots) {
    $tests = @($tests | Where-Object { $_.Key -like 'DCP-YE8YUH*' -or $_.Key -like 'headless boot*' })
    $requiredSuites = @()
} elseif ($FullValidationFix) {
    $tests = @($tests | Where-Object { $fullValidationFixTests -contains (Get-TestName $_) })
    $requiredSuites = $fullValidationFixSuites
} elseif ($AndroidTests) {
    $tests = @(
        ($tests | Where-Object { $androidTestSuites -contains $_.Exe -and -not $_.Key })
        ($tests | Where-Object { $androidTestKeys -contains $_.Key })
        ($tests | Where-Object { $_.Key -eq 'link closure' })
    )
    $requiredSuites = $androidTestSuites
} elseif ($Full) {
    Sync-GpuDependencies
    $script:MissingImages = @(Get-MissingImages)
    $fullGroups = Get-FullGroups $true $true
    foreach ($test in $tests) {
        if ($fullGroups.Contains((Get-TestName $test))) { $test.Capture = $true }
        if ($test.Exe -in 'dcp-ai-cooking-tests', 'dcp-cooking-timer-tests', 'dcp-true-aspect-tests' -and -not $script:MissingImages) { $test.Arguments = @('--require-images') }
    }
    $tests = @($tests | Where-Object { $_.Key -ne 'touchscreen production compile' }) + @(
        Test-Step 'production sources of every focused selector (object compile with the build flags, zero warnings, nothing linked)' -Script 'tests\touchscreen_compile_tests.ps1' -Capture `
            -Key 'production compile' -Arguments @('-BuildDir', $buildDir, '-Group', 'release') -Nominal 240)
} else {
    $tests = @(
        ($tests | Where-Object { $defaultFocusSuites -contains $_.Exe -and -not $_.Key })
        ($tests | Where-Object { $defaultFocusKeys -contains $_.Key })
        ($tests | Where-Object { $_.Key -eq 'link closure' })
        (Test-Step 'Shared Online Worker suites (node --test: client identification, project attribution, Shared Online dashboard, party, Lobby, relay, compatibility; in-process lobby, no network)' `
            -Block { Invoke-WorkerTests $sharedOnlineWorkerSuites } -Key 'Shared Online Worker suites (node --test)')
        (Test-Step 'Linux launcher tests (WSL: tools/build.sh --launcher; skipped with -SkipLinux or without WSL)' -Command { Get-LinuxBuildCommand '--launcher' } `
            -Key 'Linux launcher tests (WSL)' -Lane 'linux' -Nominal 300)
    )
    $requiredSuites = $defaultFocusSuites
}

Write-Step 'Building the focused tests'
# The launcher tests read compiled-in icons and sources: a leftover executable must never be the one that runs.
if ($tests.Exe -contains 'dcp-launcher-tests') {
    Remove-Item -LiteralPath (Join-Path $buildDir 'bin\dcp-launcher-tests.exe') -Force -ErrorAction SilentlyContinue
}
if ($AiCooking) {
    foreach ($suite in $aiCookingSuites) { Remove-Item -LiteralPath (Join-Path $buildDir "bin\$suite.exe") -Force -ErrorAction SilentlyContinue }
}
if ($Cooking) {
    foreach ($suite in $cookingSuites) { Remove-Item -LiteralPath (Join-Path $buildDir "bin\$suite.exe") -Force -ErrorAction SilentlyContinue }
}
if ($AspectRatio) {
    foreach ($suite in $aspectRatioSuites) { Remove-Item -LiteralPath (Join-Path $buildDir "bin\$suite.exe") -Force -ErrorAction SilentlyContinue }
}
if ($CharacterIntegrity) {
    foreach ($suite in $characterIntegritySuites) { Remove-Item -LiteralPath (Join-Path $buildDir "bin\$suite.exe") -Force -ErrorAction SilentlyContinue }
}
if ($VoiceLanguage) { & ninja -C $buildDir @voiceLanguageSuites -k 0 } elseif ($BossBattleOnline) { & ninja -C $buildDir @bossBattleOnlineSuites -k 0 } elseif ($BossBattleTelemetry) { & ninja -C $buildDir @bossBattleTelemetrySuites -k 0 } elseif ($Leaderboards) { & ninja -C $buildDir @leaderboardsSuites -k 0 } elseif ($EarlyStorySession) { & ninja -C $buildDir @earlyStorySessionSuites -k 0 } elseif ($LauncherRenderer) { & ninja -C $buildDir @launcherRendererSuites -k 0 } elseif ($HeadlessCli) { & ninja -C $buildDir @headlessCliSuites -k 0 } elseif ($LauncherLobby) { & ninja -C $buildDir @launcherLobbySuites -k 0 } elseif ($DriverPage) { & ninja -C $buildDir -j 4 @driverPageSuites -k 0 } elseif ($CharacterHighlight) { & ninja -C $buildDir -j 4 @characterHighlightSuites -k 0 } elseif ($GameInstall) { & ninja -C $buildDir @gameInstallBuildTargets -k 0 } elseif ($EditorTranslation) { & ninja -C $buildDir @editorTranslationSuites -k 0 } elseif ($EditorRelease) { & ninja -C $buildDir @editorReleaseSuites -k 0 } elseif ($SavePage) { & ninja -C $buildDir @savePageSuites -k 0 } elseif ($AppearanceStore) { & ninja -C $buildDir @appearanceStoreSuites -k 0 } elseif ($AppearancePoses) { & ninja -C $buildDir -j 4 @appearancePosesSuites -k 0 } elseif ($CharacterIntegrity) { & ninja -C $buildDir -j 4 @characterIntegritySuites -k 0 } elseif ($InventoryEditor) { & ninja -C $buildDir @inventoryEditorSuites -k 0 } elseif ($GamescopePacing) { & ninja -C $buildDir @gamescopePacingSuites -k 0 } elseif ($NativeHighRefreshRate) { & ninja -C $buildDir @nativeHighRefreshRateSuites -k 0 } elseif ($VulkanCompatibility) { & ninja -C $buildDir -j 4 dcpgpu @vulkanCompatibilitySuites -k 0 } elseif ($TouchscreenMode) { & ninja -C $buildDir @touchscreenModeSuites -k 0 } elseif ($KeyboardPlayer) { & ninja -C $buildDir -j 4 @keyboardPlayerSuites -k 0 } elseif ($BuildParity) { & ninja -C $buildDir @buildParitySuites -k 0 } elseif ($AiCooking) { & ninja -C $buildDir -j 4 @aiCookingSuites -k 0 } elseif ($Cooking) { & ninja -C $buildDir -j 4 @cookingSuites -k 0 } elseif ($AspectRatio) { & ninja -C $buildDir -j 4 @aspectRatioSuites -k 0 } elseif ($FullValidationFix) { & ninja -C $buildDir @fullValidationFixSuites -k 0 } elseif ($AndroidTests) { & ninja -C $buildDir @androidTestSuites -k 0 } elseif ($StartupBoots) { & ninja -C $buildDir @startupBootsBuildTargets -k 0 } elseif ($useDefaultFocus) { & ninja -C $buildDir @defaultFocusSuites -k 0 } else {
& ninja -C $buildDir dcp-memory-windows-tests dcp-launcher-tests dcp-launcher-startup-tests dcp-korean-localization-tests dcp-save-editor-tests dcp-save-page-tests dcp-inventory-editor-tests dcp-character-override-tests dcp-character-integrity-tests dcp-test-progress-tests dcp-runtime-overlay-tests dcp-runtime-file-io-tests dragons_crown_pro dcp-appearance-online-tests dcp-discord-tests dcp-build-diagnostics-tests dcp-executable-identity-tests dcp-game-install-tests dcp-build-parity-tests dcp-default-message-tests dcp-feature-sites-tests dcp-trophy-tests dcp-trophy-notice-tests dcp-incident-tests dcp-incident-upload-tests dcp-crash-dump-tests dcp-fatal-stop-tests dcp-sampler-lifetime-tests dcp-cheats-tests dcp-kraken-fix-tests dcp-party-pass-guard-tests dcp-text-tests dcp-tiling-tests dcp-renderer-selection-tests dcp-opengl-backend-tests dcp-opengl-perf-tests dcp-cursor-tests dcp-mouse-tests dcp-touchscreen-steamos-tests dcp-touch-absolute-tests dcp-steam-deck-trackpad-tests dcp-window-tests dcp-sdl-compat-tests dcp-pad-face-tests dcp-pad-runtime-tests dcp-present-tests dcp-frame-pacing-tests dcp-native-frames-tests dcp-copy-pool-tests dcp-irq-controller-tests dcp-options-menu-tests dcp-comms-wheel-ui-tests dcp-amd-water-tests dcp-pipeline-cache-tests dcp-gpu-compat-tests dcp-vulkan-compat-tests dcp-vulkan-compat-gpu-tests dcp-vertex-input-tests dcp-issue84-tests dcp-water-diag-tests dcp-pixel-diag-tests dcp-narrow-water-reader-tests dcp-savedata-tests dcp-voice-tests dcp-system-type-tests dcp-party-tests dcp-thread-lifecycle-tests dcp-comms-tests dcp-comms-session-tests dcp-comms-session-runtime-tests dcp-ultrawide-tests dcp-advanced-camera-tests dcp-true-aspect-tests dcp-ai-cooking-tests dcp-cooking-timer-tests dcp-ultrawide-sides-tests dcp-isa-tests dcp-guest-cpu-tests dcp-guest-hook-call-tests dcp-videoout-tests dcp-srt-program-tests dcp-equeue-boot-tests dcp-vulkan-smoke-model-tests dcp-android-host-model-tests dcp-android-pad-tests dcp-audio-frames-tests dcp-crypto-tests dcp-android-install-tests dcp-pkg-extract-tests dcp-module-history-tests dcp-update-tests dcp-update-network-tests dcp-update-helper-tests dcp-log-tests dcp-net-tests dcp-online-hle-tests dcp-online-builds-tests dcp-skip-offers-tests dcp-item-attack-cap-tests dcp-skip-intro-tests dcp-character-highlight-tests dcp-gallery-unlock-tests dcp-endgame-unlocks-tests dcp-boss-battle-tests dcp-boss-battle-text-tests dcp-boss-battle-record-tests dcp-boss-battle-telemetry-tests dcp-leaderboard-tests dcp-boss-battle-menu-tests dcp-boss-battle-online-tests dcp-boss-battle-visitor-lifecycle-tests dcp-boss-battle-handoff-tests dcp-boss-battle-early-story-handoff-tests dcp-early-story-tests dcp-menu-buttons-tests dcp-exit-game-tests dcp-title-layout-tests dcp-rtc-tests dcp-simulate-crash-tests -k 0
}
$buildFailed = $LASTEXITCODE -ne 0
if ($buildFailed) {
    Write-Host 'Test build failed: the tests of the targets that did not build are blocked.' -ForegroundColor Red
    $script:StaleExecutables = @(Get-StaleTargets $buildDir @($tests | Where-Object { $_.Exe } | ForEach-Object { $_.Exe } | Select-Object -Unique))
}
foreach ($test in $tests) {
    if ($test.Exe -and $script:StaleExecutables -notcontains $test.Exe -and -not (Test-Path -LiteralPath (Join-Path $buildDir "bin\$($test.Exe).exe"))) {
        Stop-Tool "$($test.Exe) is not built: add it to the ninja line above."
    }
}
foreach ($suite in $requiredSuites) {
    if (-not ($tests | Where-Object { $_.Exe -eq $suite })) { Stop-Tool "$suite is a required suite but is not in the test list." }
}

$script:BuildSeconds = $script:Clock.Elapsed.TotalSeconds
$failed = New-Object System.Collections.Generic.List[string]
$parityFailed = New-Object System.Collections.Generic.List[string]
$captured = @{}
$skipped = @{}
$exitCodes = @{}
if ($buildFailed) {
    $failed.Add('test build')
    $exitCodes['test build'] = 1
    # No log of its own: the compiler's lines are already in the log of the step that runs this script.
    Write-Marker "@@dcp-extra|windows|failed|0|test build||ninja did not build every test target"
}
$lobby = $null
$linuxLobby = $null
$linuxBridge = $null
$lobbyProblem = ''
$lobbySkip = ''
$linuxLobbySkip = ''
$groupProblems = $null
$fullTail = $Full -and -not (Test-SelectorGiven)
$finishedRun = $false
$mode = if ($FullSequential) { 'full-sequential' } elseif ($Full) { 'full' } elseif ($useDefaultFocus) { 'default' } else { @($PSBoundParameters.Keys | Where-Object { $_ -notin 'SkipLinux', 'Verbose' -and $PSBoundParameters[$_] })[0] }
$parallel = $Full -and -not $FullSequential
$script:History = New-TestHistory (Join-Path $script:RepoRoot 'build\test-history\timings.json')
$interactive = Test-InteractiveConsole
$groups = @($tests | ForEach-Object {
        $estimate = Get-DurationEstimate $script:History $_.Platform $mode (Get-TestName $_) $_.Nominal
        New-ProgressGroup (Get-TestName $_) $_.Platform $(if ($parallel) { $_.Lane } else { 'main' }) ([int]($parallel -and ($_.Timing -or $_.Final))) $estimate.Seconds $estimate.Known $estimate.Previous
    })
$script:Progress = New-ProgressReporter $groups 0 $interactive {
    param([string]$Text, [bool]$NoNewline)
    if ($NoNewline) { Write-Host $Text -NoNewline } else { Write-Host $Text }
} 0 $script:StartClock
Write-Host $(if ($interactive) { 'Progress: animated line (set DCP_TEST_ANIMATE=0 for plain lines)' } else { 'Progress: plain RUNNING lines every 30 s (set DCP_TEST_ANIMATE=1 to force the animated line)' }) -ForegroundColor DarkGray
$previousJobs = $env:DCP_TEST_JOBS
$previousStrict = $env:DCP_STRICT_REGIONAL
if ($StrictRegional) { $env:DCP_STRICT_REGIONAL = '1' } else { Remove-Item Env:\DCP_STRICT_REGIONAL -ErrorAction SilentlyContinue }
if ($FullSequential) { $env:DCP_TEST_JOBS = '1' }
elseif (-not $env:DCP_TEST_JOBS) { $env:DCP_TEST_JOBS = "$([Math]::Max(1, [Math]::Min(8, [Math]::Floor([Environment]::ProcessorCount / 4))))" }
$previousLobbyUrl = $env:DCP_TEST_LOBBY
Remove-Item Env:\DCP_TEST_LOBBY -ErrorAction SilentlyContinue
try {
    if ($tests | Where-Object { $_.Lobby }) {
        Write-Step 'Starting the loopback development lobby'
        $lobby = Start-DevLobby
        if ($lobby.Url) {
            $env:DCP_TEST_LOBBY = $lobby.Url
            Write-Host "Online tests: Node $(& (Get-Node) --version) via $(Get-Node)"
            Write-Host "Development lobby ready at $($lobby.Url) (pid $($lobby.Process.Id)); DCP_TEST_LOBBY is set for every test below."
        } elseif ($lobby.Error) {
            $lobbyProblem = $lobby.Error
            Write-Host "FAILED: $lobbyProblem" -ForegroundColor Red
            $failed.Add('development lobby')
        } else {
            $lobbySkip = $lobby.Skip
            Write-Host "SKIPPED: the lobby-backed tests need a development lobby ($lobbySkip)." -ForegroundColor Yellow
        }
        if (($CharacterIntegrity -or $Full) -and -not $SkipLinux -and $lobby.Url) {
            $linuxLobby = Start-DevLobby 'lobby-linux'
            if ($linuxLobby.Url) { $linuxBridge = Start-LinuxLobbyBridge $linuxLobby }
            else { $linuxBridge = [pscustomobject]@{ Url = ''; Process = $null; Files = @(); Skip = $linuxLobby.Skip; Error = $linuxLobby.Error } }
            if ($linuxBridge.Url) {
                $script:LinuxLobbyUrl = $linuxBridge.Url
                Write-Host "Linux tests reach their own development lobby through the WSL bridge at $($linuxBridge.Url) (pid $($linuxBridge.Process.Id))."
            } elseif ($linuxBridge.Error) {
                Write-Host "FAILED: $($linuxBridge.Error)" -ForegroundColor Red
                $failed.Add('Linux development lobby bridge')
            } else {
                $linuxLobbySkip = $linuxBridge.Skip
                Write-Host "Linux Worker validation unavailable: $linuxLobbySkip." -ForegroundColor Yellow
            }
        }
    }
    Invoke-TestList $tests $parallel
    $finishedRun = $true
    if ($fullTail) {
        $groupProblems = @(Add-RequiredGroupFailures (Get-FullGroups (-not $lobbySkip) (-not $linuxLobbySkip -and -not $lobbySkip)) $captured $failed $exitCodes $skipped $vulkanCompatibilityGroups['dcp-vulkan-compat-gpu-tests'])
        Sync-ProgressFailures $script:Progress $failed
    }
} finally {
    Stop-LiveNative
    if ($null -ne $previousJobs) { $env:DCP_TEST_JOBS = $previousJobs } else { Remove-Item Env:\DCP_TEST_JOBS -ErrorAction SilentlyContinue }
    if ($null -ne $previousStrict) { $env:DCP_STRICT_REGIONAL = $previousStrict } else { Remove-Item Env:\DCP_STRICT_REGIONAL -ErrorAction SilentlyContinue }
    Clear-ProgressLine $script:Progress
    Write-Host ''
    Write-RunReport $finishedRun
    Stop-LobbyProcess $linuxBridge
    Stop-LobbyProcess $linuxLobby
    if ($lobby -and $lobby.Process) {
        Stop-Process -Id $lobby.Process.Id -Force -ErrorAction SilentlyContinue
        $lobby.Process.WaitForExit(5000) | Out-Null
        Remove-Item -LiteralPath $lobby.Files -Force -ErrorAction SilentlyContinue
    }
    if ($null -ne $previousLobbyUrl) { $env:DCP_TEST_LOBBY = $previousLobbyUrl } else { Remove-Item Env:\DCP_TEST_LOBBY -ErrorAction SilentlyContinue }
}
if ($VoiceLanguage) {
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'DCP-EBJ9GG Voice Language tests passed.' -ForegroundColor Green
    exit 0
}
if ($BossBattleOnline) {
    Write-Host ''
    Write-Host "Boss Battle Online: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Boss Battle Online tests passed.' -ForegroundColor Green
    exit 0
}
if ($BossBattleTelemetry) {
    Write-Host ''
    Write-Host "Boss Battle Telemetry: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Boss Battle Telemetry tests passed.' -ForegroundColor Green
    exit 0
}
if ($Leaderboards) {
    Write-Host ''
    Write-Host "Leaderboards: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Leaderboards tests passed.' -ForegroundColor Green
    exit 0
}
if ($EarlyStorySession) {
    $sessionLine = @($captured['dcp-net-tests early-story-session']) | Where-Object { "$_" -like 'GROUP|early-story-session|*' } | Select-Object -First 1
    $sessionState = if ($sessionLine) { "$sessionLine".Split('|')[2] } else { 'FAIL (no result)' }
    if ($sessionState -ne 'PASS' -and -not $failed.Contains('dcp-net-tests early-story-session')) { $failed.Add('dcp-net-tests early-story-session') }
    Write-Host ''
    Write-Host "DCP-7G8RZV Early Story transition/session regression: $sessionState" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Early Story session tests passed.' -ForegroundColor Green
    exit 0
}
if ($LauncherRenderer) {
    $rendererLine = @($captured['dcp-launcher-tests renderer']) | Where-Object { "$_" -like 'GROUP|launcher-renderer|*' } | Select-Object -First 1
    $rendererState = if ($rendererLine) { "$rendererLine".Split('|')[2] } else { 'FAIL (no result)' }
    if ($rendererState -ne 'PASS' -and -not $failed.Contains('dcp-launcher-tests renderer')) { $failed.Add('dcp-launcher-tests renderer') }
    Write-Host ''
    Write-Host "DCP-RFWKVY launcher renderer and presentation: $rendererState" -ForegroundColor Cyan
    $startupLine = @($captured['dcp-launcher-tests startup']) | Where-Object { "$_" -like 'GROUP|launcher-startup|*' } | Select-Object -First 1
    $startupState = if ($startupLine) { "$startupLine".Split('|')[2] } else { 'FAIL (no result)' }
    if ($startupState -ne 'PASS' -and -not $failed.Contains('dcp-launcher-tests startup')) { $failed.Add('dcp-launcher-tests startup') }
    Write-Host "Issue #109 launcher startup wiring: $startupState" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Launcher renderer tests passed.' -ForegroundColor Green
    exit 0
}
if ($HeadlessCli) {
    $headlessLine = @($captured['dcp-launcher-tests headless']) | Where-Object { "$_" -like 'GROUP|launcher-headless-cli|*' } | Select-Object -First 1
    $headlessState = if ($headlessLine) { "$headlessLine".Split('|')[2] } else { 'FAIL (no result)' }
    if ($headlessState -ne 'PASS' -and -not $failed.Contains('dcp-launcher-tests headless')) { $failed.Add('dcp-launcher-tests headless') }
    Write-Host ''
    Write-Host "Headless command interface: $headlessState" -ForegroundColor Cyan
    $linuxSyntax = $skipped.Keys | Where-Object { $_ -like 'Linux launcher syntax*' } | Select-Object -First 1
    if ($linuxSyntax) { Write-Host "Linux launcher syntax: SKIPPED ($($skipped[$linuxSyntax]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Headless command interface tests passed.' -ForegroundColor Green
    exit 0
}
if ($LauncherLobby) {
    $lobbyLine = @($captured['dcp-launcher-tests lobby']) | Where-Object { "$_" -like 'GROUP|launcher-lobby|*' } | Select-Object -First 1
    $lobbyState = if ($lobbyLine) { "$lobbyLine".Split('|')[2] } else { 'FAIL (no result)' }
    if ($lobbyState -ne 'PASS' -and -not $failed.Contains('dcp-launcher-tests lobby')) { $failed.Add('dcp-launcher-tests lobby') }
    Write-Host ''
    Write-Host "Unified Lobby: $lobbyState" -ForegroundColor Cyan
    foreach ($key in $skipped.Keys) { Write-Host "$key skipped ($($skipped[$key]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Unified Lobby tests passed.' -ForegroundColor Green
    exit 0
}
if ($CharacterHighlight) {
    Write-Host ''
    Write-Host "Character Highlight: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    foreach ($key in $skipped.Keys) { Write-Host "$key skipped ($($skipped[$key]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Character Highlight tests passed.' -ForegroundColor Green
    exit 0
}
if ($DriverPage) {
    $driverLine = @($captured['dcp-launcher-tests driver-page']) | Where-Object { "$_" -like 'GROUP|launcher-driver-page|*' } | Select-Object -First 1
    $driverState = if ($driverLine) { "$driverLine".Split('|')[2] } else { 'FAIL (no result)' }
    if ($driverState -ne 'PASS' -and -not $failed.Contains('dcp-launcher-tests driver-page')) { $failed.Add('dcp-launcher-tests driver-page') }
    Write-Host ''
    Write-Host "Drivers page: $driverState" -ForegroundColor Cyan
    foreach ($key in $skipped.Keys) { Write-Host "$key skipped ($($skipped[$key]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Drivers page tests passed.' -ForegroundColor Green
    exit 0
}
if ($GameInstall) {
    Write-Host ''
    foreach ($key in $skipped.Keys) { Write-Host "$key skipped ($($skipped[$key]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Game installation tests passed.' -ForegroundColor Green
    exit 0
}
if ($SavePage) {
    foreach ($key in @('dcp-save-page-tests', 'Linux Save page tests (WSL)')) {
        if ($skipped.ContainsKey($key)) { continue }
        foreach ($group in $savePageGroups) {
            $verdict = Test-RequiredGroup $captured[$key] $group
            if (-not $verdict.Ok) {
                Write-Host "FAIL: $key $($verdict.Message)" -ForegroundColor Red
                if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
            }
        }
    }
    Write-Host ''
    Write-Host "Save page: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    if ($skipped.Count -eq 0) { Write-Host 'Save page tests passed on Windows and Linux.' -ForegroundColor Green }
    exit 0
}
if ($AppearanceStore) {
    foreach ($key in $appearanceStoreGroups.Keys) {
        if ($skipped.ContainsKey($key)) { continue }
        $verdict = Test-RequiredGroup $captured[$key] $appearanceStoreGroups[$key]
        if (-not $verdict.Ok) {
            Write-Host "FAIL: $key $($verdict.Message)" -ForegroundColor Red
            if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
        }
    }
    Write-Host ''
    Write-Host "Appearance store: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    if ($skipped.Count -eq 0) { Write-Host 'Appearance store tests passed on Windows and Linux.' -ForegroundColor Green }
    exit 0
}
if ($AppearancePoses) {
    foreach ($key in $appearancePosesGroups.Keys) {
        if ($skipped.ContainsKey($key)) { continue }
        foreach ($group in $appearancePosesGroups[$key]) {
            $verdict = Test-RequiredGroup $captured[$key] $group
            if (-not $verdict.Ok) {
                Write-Host "FAIL: $key $($verdict.Message)" -ForegroundColor Red
                if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
            }
        }
    }
    Write-Host ''
    Write-Host "Appearance poses: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    if ($skipped.Count -eq 0) { Write-Host 'Appearance poses tests passed on Windows and Linux.' -ForegroundColor Green }
    exit 0
}
if ($CharacterIntegrity) {
    $integrityGroups = @($characterIntegrityGroups | ForEach-Object { "GROUP|integrity-$_|PASS" })
    $required = [ordered]@{
        'dcp-character-integrity-tests' = $integrityGroups
        'character integrity production compile' = @('GROUP|character-integrity-compile|PASS')
    }
    $incomplete = New-Object System.Collections.Generic.List[string]
    $lobbyGroups = @($characterIntegrityLobbyGroups | ForEach-Object { "GROUP|integrity-$_|PASS" })
    if ($lobbySkip) { $incomplete.Add("Tower of Mirages against the Worker on Windows did not run ($lobbySkip)") }
    else { $required['dcp-character-integrity-tests'] += $lobbyGroups }
    foreach ($key in $characterIntegritySuiteGroups.Keys) { $required[$key] = $characterIntegritySuiteGroups[$key] }
    $linuxKey = 'Linux character integrity tests (WSL)'
    $required[$linuxKey] = $integrityGroups + @($characterIntegritySuiteGroups.Values | ForEach-Object { $_ })
    if ($linuxLobbySkip) { $incomplete.Add("Tower of Mirages against the Worker on Linux did not run ($linuxLobbySkip)") }
    else { $required[$linuxKey] += $lobbyGroups }
    foreach ($key in $skipped.Keys) { if (-not (Test-Blocked $key)) { $incomplete.Add("${key} did not run ($($skipped[$key]))") } }
    foreach ($key in $required.Keys) {
        foreach ($problem in @(Get-GroupProblems $key $required[$key] $captured[$key] $failed $skipped)) {
            Write-Host $problem.Text -ForegroundColor $(if ($problem.Fails) { 'Red' } else { 'Yellow' })
            if ($problem.Fails) { Add-GroupFailure $failed $key $problem.Text }
        }
    }
    $blockedNames = @($tests | ForEach-Object { Get-TestName $_ } | Where-Object { Test-Blocked $_ })
    if ($blockedNames.Count -and -not $failed.Contains('test build')) { $failed.Add('test build'); $exitCodes['test build'] = 1 }
    Write-Host ''
    Write-Host "Character Integrity: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)$(if ($failed.Contains('test build')) { ' (the test build is one of the failures)' })" -ForegroundColor Cyan
    if ($blockedNames.Count) { Write-Host ('BLOCKED by the test build: ' + ($blockedNames -join ', ')) -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    if ($incomplete.Count -gt 0) {
        Write-Host 'INCOMPLETE: required groups did not run, so the Character Integrity result is not complete:' -ForegroundColor Yellow
        foreach ($reason in $incomplete) { Write-Host "  - $reason" -ForegroundColor Yellow }
        exit 3
    }
    Write-Host 'Character Integrity tests passed on Windows and Linux; every required group ran, the Tower of Mirages against the Worker included.' -ForegroundColor Green
    exit 0
}
if ($InventoryEditor) {
    Write-Host ''
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Inventory Editor tests passed.' -ForegroundColor Green
    exit 0
}
if ($TouchscreenMode) {
    $hookLines = @($captured['dcp-touch-absolute-tests'])
    $touchscreenGroups = [ordered]@{
        'dcp-touch-absolute-tests' = 'GROUP|touchscreen-hook|PASS'
        'dcp-launcher-tests touchscreen' = 'GROUP|launcher-touchscreen|PASS'
        'dcp-build-parity-tests touchscreen' = 'GROUP|parity-touchscreen|PASS'
        'touchscreen production compile' = 'GROUP|touchscreen-compile|PASS'
    }
    foreach ($key in $touchscreenGroups.Keys) {
        if (-not (@($captured[$key]) | Where-Object { "$_".StartsWith($touchscreenGroups[$key]) })) {
            Write-Host "FAIL: $key did not print $($touchscreenGroups[$key])" -ForegroundColor Red
            if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
        }
    }
    Write-Host ''
    Write-Host 'Touchscreen locator, real executables (read only):' -ForegroundColor Cyan
    $realRows = @($hookLines | Where-Object { "$_" -like 'TOUCH-REAL|*' } | ForEach-Object { ,"$_".Split('|') })
    foreach ($row in $realRows) {
        $color = if ($row[2] -eq 'PASS') { 'Green' } elseif ($row[2] -eq 'NO_FIXTURE') { 'Gray' } else { 'Red' }
        Write-Host ("  {0}: {1} ({2})" -f $row[1], $row[2], $row[3]) -ForegroundColor $color
        if ($row[2] -eq 'FAIL' -and -not $failed.Contains('dcp-touch-absolute-tests')) { $failed.Add('dcp-touch-absolute-tests') }
    }
    if ($realRows.Count -eq 0) {
        Write-Host '  FAIL: no per-build result was printed' -ForegroundColor Red
        if (-not $failed.Contains('dcp-touch-absolute-tests')) { $failed.Add('dcp-touch-absolute-tests') }
    }
    Write-Host ''
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Touchscreen mode tests passed.' -ForegroundColor Green
    exit 0
}
if ($KeyboardPlayer) {
    $keyboardPlayerGroups = @(
        @('dcp-pad-runtime-tests issue108', 'GROUP|keyboard-player-runtime|PASS'),
        @('dcp-pad-runtime-tests issue108', 'GROUP|controller-assignment-runtime|PASS'),
        @('dcp-launcher-tests keyboard-player', 'GROUP|launcher-keyboard-player|PASS'),
        @('dcp-launcher-tests controller-assignment', 'GROUP|launcher-controller-assignment|PASS')
    )
    foreach ($group in $keyboardPlayerGroups) {
        $key = $group[0]
        $line = $group[1]
        if (-not (@($captured[$key]) | Where-Object { "$_".StartsWith($line) })) {
            Write-Host "FAIL: $key did not print $line" -ForegroundColor Red
            if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
        }
    }
    Write-Host ''
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Keyboard Player and Controller Assignment tests passed.' -ForegroundColor Green
    exit 0
}
if ($BuildParity) {
    foreach ($key in $buildParityGroups.Keys) {
        if (-not (@($captured[$key]) | Where-Object { "$_".StartsWith($buildParityGroups[$key]) })) {
            Write-Host "FAIL: $key did not print $($buildParityGroups[$key])" -ForegroundColor Red
            if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
        }
    }
    Write-Host ''
    Write-Host 'Automated parity contract (all eight builds; a real executable is optional extra evidence):' -ForegroundColor Cyan
    $parityLines = @($captured['dcp-build-parity-tests'])
    $parityRows = @($parityLines | Where-Object { "$_" -like 'PARITY-BUILD|*' } | ForEach-Object { ,"$_".Split('|') })
    foreach ($name in $supportedBuilds) {
        $row = $parityRows | Where-Object { $_[1] -eq $name } | Select-Object -First 1
        $state = if ($row) { $row[2] } else { 'MISSING' }
        Write-Host ("  {0}: {1} ({2})" -f $name, $state, $(if ($row) { $row[3] } else { 'no result' })) -ForegroundColor $(if ($state -eq 'PASS') { 'Green' } else { 'Red' })
        if ($state -ne 'PASS' -and -not $failed.Contains('dcp-build-parity-tests')) { $failed.Add('dcp-build-parity-tests') }
    }
    foreach ($line in @($parityLines | Where-Object { "$_" -like 'CONTRACT-DIFFERENCE|*' -or "$_" -like 'PARITY-FEATURE|*' -or "$_" -like 'contract: *' })) { Write-Host "  $line" }
    Write-Host ''
    Write-Host "Build parity: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Build parity tests passed.' -ForegroundColor Green
    exit 0
}
if ($AiCooking) {
    $aiCookingGroups = [ordered]@{
        'dcp-build-parity-tests contract' = 'GROUP|parity-contract|PASS'
        'ai cooking production compile' = 'GROUP|ai-cooking-compile|PASS'
    }
    foreach ($key in $aiCookingGroups.Keys) {
        if (-not (@($captured[$key]) | Where-Object { "$_".StartsWith($aiCookingGroups[$key]) })) {
            Write-Host "FAIL: $key did not print $($aiCookingGroups[$key])" -ForegroundColor Red
            if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
        }
    }
    $cookingLines = @($captured['dcp-ai-cooking-tests'])
    Write-Host ''
    Write-Host 'AI Companion Cooking, simulated camps (production code on modelled camp states, not gameplay):' -ForegroundColor Cyan
    foreach ($row in @($cookingLines | Where-Object { "$_" -like 'AI-COOKING-SESSION|*' } | ForEach-Object { ,"$_".Split('|') })) {
        Write-Host ("  {0}, {1}: {2} ({3}, {4})" -f $row[1], $row[2], $row[6], $row[3], $row[4]) -ForegroundColor $(if ($row[6] -eq 'PASS') { 'Green' } else { 'Red' })
    }
    Write-Host ''
    Write-Host 'AI Companion Cooking by build (hooks | recipe tables | simulated camp | evidence | signatures | checks | failures):' -ForegroundColor Cyan
    $matrix = @($cookingLines | Where-Object { "$_" -like 'AI-COOKING-MATRIX|CUSA*' } | ForEach-Object { ,"$_".Split('|') })
    foreach ($game in 'CUSA10454-1.00', 'CUSA10454-1.01', 'CUSA07001-1.00', 'CUSA07001-1.02', 'CUSA07001-1.03', 'CUSA10209-1.00', 'CUSA10209-1.02', 'CUSA10487-1.03') {
        $row = $matrix | Where-Object { $_[1] -eq $game } | Select-Object -First 1
        if (-not $row) {
            Write-Host "  ${game}: MISSING (no result)" -ForegroundColor Red
            if (-not $failed.Contains('dcp-ai-cooking-tests')) { $failed.Add('dcp-ai-cooking-tests') }
            continue
        }
        $pass = $row[2] -eq 'PASS' -and $row[3] -eq 'PASS' -and $row[4] -eq 'PASS' -and $row[8] -eq '0'
        Write-Host ("  {0}: {1} | {2} | {3} | {4} | {5} | {6} | {7}" -f $row[1], $row[2], $row[3], $row[4], $row[5], $row[6], $row[7], $row[8]) `
            -ForegroundColor $(if ($pass) { 'Green' } else { 'Red' })
        if (-not $pass -and -not $failed.Contains('dcp-ai-cooking-tests')) { $failed.Add('dcp-ai-cooking-tests') }
    }
    $total = @($cookingLines | Where-Object { "$_" -like 'AI Cooking tests: *' }) | Select-Object -Last 1
    if ($total) { Write-Host "  $total" } else { Write-Host '  FAIL: no check total was printed' -ForegroundColor Red; if (-not $failed.Contains('dcp-ai-cooking-tests')) { $failed.Add('dcp-ai-cooking-tests') } }
    foreach ($name in 'Cooking recipe tables', 'Linux AI Companion Cooking tests (WSL)') {
        if ($skipped.ContainsKey($name)) { Write-Host "  ${name}: SKIPPED ($($skipped[$name]))" -ForegroundColor Yellow }
    }
    Write-Host ''
    Write-Host "AI Companion Cooking: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'AI Companion Cooking tests passed.' -ForegroundColor Green
    exit 0
}
if ($Cooking) {
    $cookingGroups = [ordered]@{
        'dcp-cooking-timer-tests' = 'GROUP|cooking-timer|PASS'
        'dcp-build-parity-tests contract' = 'GROUP|parity-contract|PASS'
        'cooking production compile' = 'GROUP|ai-cooking-compile|PASS'
    }
    foreach ($key in $cookingGroups.Keys) {
        if (-not (@($captured[$key]) | Where-Object { "$_".StartsWith($cookingGroups[$key]) })) {
            Write-Host "FAIL: $key did not print $($cookingGroups[$key])" -ForegroundColor Red
            if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
        }
    }
    Write-Host ''
    Write-Host 'Stop Cooking Timer by build (evidence | site | fingerprint | hook | held decrement):' -ForegroundColor Cyan
    $timerLines = @($captured['dcp-cooking-timer-tests'])
    $matrix = @($timerLines | Where-Object { "$_" -like 'COOKING-TIMER-MATRIX|CUSA*' } | ForEach-Object { ,"$_".Split('|') })
    foreach ($game in 'CUSA10454-1.00', 'CUSA10454-1.01', 'CUSA07001-1.00', 'CUSA07001-1.02', 'CUSA07001-1.03', 'CUSA10209-1.00', 'CUSA10209-1.02', 'CUSA10487-1.03') {
        $row = $matrix | Where-Object { $_[1] -eq $game } | Select-Object -First 1
        if (-not $row) {
            Write-Host "  ${game}: MISSING (no result)" -ForegroundColor Red
            if (-not $failed.Contains('dcp-cooking-timer-tests')) { $failed.Add('dcp-cooking-timer-tests') }
            continue
        }
        $pass = $row[3] -eq 'PASS' -and $row[4] -eq 'PASS' -and $row[5] -eq 'PASS' -and $row[6] -eq 'PASS'
        Write-Host ("  {0}: {1} | {2} | {3} | {4} | {5}" -f $row[1], $row[2], $row[3], $row[4], $row[5], $row[6]) -ForegroundColor $(if ($pass) { 'Green' } else { 'Red' })
        if (-not $pass -and -not $failed.Contains('dcp-cooking-timer-tests')) { $failed.Add('dcp-cooking-timer-tests') }
    }
    $total = @($timerLines | Where-Object { "$_" -like 'Cooking timer tests: *' }) | Select-Object -Last 1
    if ($total) { Write-Host "  $total" } else { Write-Host '  FAIL: no check total was printed' -ForegroundColor Red; if (-not $failed.Contains('dcp-cooking-timer-tests')) { $failed.Add('dcp-cooking-timer-tests') } }
    if ($skipped.ContainsKey('Linux cooking tests (WSL)')) { Write-Host "  Linux cooking tests (WSL): SKIPPED ($($skipped['Linux cooking tests (WSL)']))" -ForegroundColor Yellow }
    Write-Host ''
    Write-Host "Cooking: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Cooking tests passed.' -ForegroundColor Green
    exit 0
}
if ($AspectRatio) {
    $linuxKey = 'Linux aspect ratio tests (WSL)'
    $trueAspectLines = @($aspectRatioGroups | ForEach-Object { "GROUP|true-aspect-$_|PASS" })
    $required = [ordered]@{
        'dcp-true-aspect-tests' = $trueAspectLines
        'dcp-launcher-tests true-aspect' = @('GROUP|launcher-true-aspect|PASS')
        'dcp-build-parity-tests contract' = @('GROUP|parity-contract|PASS')
        'aspect ratio production compile' = @('GROUP|aspect-ratio-compile|PASS')
        $linuxKey = $trueAspectLines + @('GROUP|launcher-true-aspect|PASS', 'GROUP|parity-contract|PASS')
    }
    foreach ($key in $required.Keys) {
        foreach ($problem in @(Get-GroupProblems $key $required[$key] $captured[$key] $failed $skipped)) {
            Write-Host $problem.Text -ForegroundColor $(if ($problem.Fails) { 'Red' } else { 'Yellow' })
            if ($problem.Fails) { Add-GroupFailure $failed $key $problem.Text }
        }
    }
    $blockedNames = @($tests | ForEach-Object { Get-TestName $_ } | Where-Object { Test-Blocked $_ })
    if ($blockedNames.Count -and -not $failed.Contains('test build')) { $failed.Add('test build'); $exitCodes['test build'] = 1 }
    Write-Host ''
    Write-Host 'True Aspect Ratio (production hooks on modelled frames and real stage data, not gameplay):' -ForegroundColor Cyan
    foreach ($line in @($captured['dcp-true-aspect-tests'] | Where-Object { "$_" -match '^(CAMERAS|LOCAL-IMAGE|LOCAL-STAGES)\||^\d+ checks, ' })) { Write-Host "  $line" }
    foreach ($name in 'Android diagnostics tests', 'Android Java compile', $linuxKey) {
        if ($skipped.ContainsKey($name)) { Write-Host "  ${name}: SKIPPED ($($skipped[$name]))" -ForegroundColor Yellow }
    }
    Write-Host ''
    Write-Host "Aspect ratio: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    $incomplete = @($skipped.Keys | Where-Object { -not (Test-Blocked $_) } | ForEach-Object { "$_ did not run ($($skipped[$_]))" })
    if ($incomplete.Count -gt 0) {
        Write-Host 'INCOMPLETE: part of the aspect ratio validation did not run:' -ForegroundColor Yellow
        foreach ($reason in $incomplete) { Write-Host "  - $reason" -ForegroundColor Yellow }
        exit 3
    }
    Write-Host 'Aspect ratio tests passed.' -ForegroundColor Green
    exit 0
}
if ($GamescopePacing) {
    Write-Host ''
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Gamescope pacing tests passed.' -ForegroundColor Green
    exit 0
}
if ($NativeHighRefreshRate) {
    Write-Host ''
    $linuxNative = 'Linux native high refresh rate tests (WSL)'
    if ($skipped.ContainsKey($linuxNative)) { Write-Host "${linuxNative}: SKIPPED ($($skipped[$linuxNative]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Native high refresh rate tests passed.' -ForegroundColor Green
    exit 0
}
if ($VulkanCompatibility) {
    Write-Host ''
    $linuxKey = 'Linux Vulkan compatibility tests (WSL)'
    $gpuSuite = 'dcp-vulkan-compat-gpu-tests'
    $hardware = $vulkanCompatibilityGroups[$gpuSuite]
    $required = [ordered]@{ 'Vulkan renderer production compile' = @('GROUP|vulkan-renderer-compile|PASS') }
    foreach ($key in $vulkanCompatibilityGroups.Keys) { $required[$key] = $vulkanCompatibilityGroups[$key] }
    $required[$linuxKey] = @('GROUP|vulkan-renderer-build|PASS') + @($vulkanCompatibilityGroups.Values | ForEach-Object { $_ })
    $incomplete = New-Object System.Collections.Generic.List[string]
    foreach ($key in $skipped.Keys) { if (-not (Test-Blocked $key)) { $incomplete.Add("${key} did not run ($($skipped[$key]))") } }
    foreach ($key in $required.Keys) {
        foreach ($problem in @(Get-GroupProblems $key $required[$key] $captured[$key] $failed $skipped $hardware)) {
            Write-Host $problem.Text -ForegroundColor $(if ($problem.Fails) { 'Red' } else { 'Yellow' })
            if ($problem.Fails) { Add-GroupFailure $failed $key $problem.Text }
        }
    }
    $blockedNames = @($tests | ForEach-Object { Get-TestName $_ } | Where-Object { Test-Blocked $_ })
    if ($blockedNames.Count -and -not $failed.Contains('test build')) { $failed.Add('test build'); $exitCodes['test build'] = 1 }
    Write-Host "Vulkan compatibility: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
    if ($blockedNames.Count) { Write-Host ('BLOCKED by the test build: ' + ($blockedNames -join ', ')) -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    if (@($captured[$gpuSuite] | Where-Object { "$_".Trim() -eq 'GROUP|vertex-input-gpu|SKIPPED' }).Count) {
        $incomplete.Add('the vertex input scenes were not drawn: no usable Vulkan device on Windows')
    }
    if ($incomplete.Count -gt 0) {
        Write-Host 'INCOMPLETE: part of the Vulkan validation did not run:' -ForegroundColor Yellow
        foreach ($reason in $incomplete) { Write-Host "  - $reason" -ForegroundColor Yellow }
        exit 3
    }
    Write-Host 'Vulkan compatibility tests passed on Windows and Linux.' -ForegroundColor Green
    Write-Host 'The GPU scenes ran on the devices printed above: they are not a visual confirmation on an Adreno X2-45.'
    exit 0
}
if ($EditorTranslation -or $EditorRelease) {
    $windowsLines = if ($EditorRelease) { @($captured['dcp-save-editor-tests release'] + $captured['dcp-runtime-overlay-tests'] + $captured['dcp-appearance-online-tests']) } else { @($captured['dcp-save-editor-tests appearance-translation']) }
    $windowsEditor = Read-EditorRun $windowsLines
    if ($EditorTranslation) {
        Write-Host ''
        Write-EditorTranslation $windowsEditor
        $group = $windowsEditor.Groups['appearance-translation']
        if (-not $group -or $group.State -ne 'PASS' -or $windowsEditor.Rows.Count -eq 0 -or ($windowsEditor.Rows | Where-Object { $_.Result -ne 'PASS' })) { $failed.Add('Character Editor + translation overlay') }
        Write-Host "Character Editor + translation overlay: $(if ($group) { $group.State } else { 'FAIL (no result)' }), $($windowsEditor.Rows.Count) build/language rows" -ForegroundColor Cyan
    } else {
        $linuxName = @($skipped.Keys + $captured.Keys) | Where-Object { $_ -like 'Linux Character Editor*' } | Select-Object -First 1
        $linuxEditor = if ($linuxName -and $captured.ContainsKey($linuxName)) { Read-EditorRun @($captured[$linuxName]) } else { $null }
        $linuxReason = if ($linuxName -and $skipped.ContainsKey($linuxName)) { $skipped[$linuxName] } else { 'the Linux editor gate did not run' }
        $parity = Show-EditorValidation $windowsEditor $linuxEditor $linuxReason
        Write-Host "Character Editor release gate: Windows $($windowsEditor.Groups.Count) groups, $($windowsEditor.Rows.Count) composition rows; parity $parity" -ForegroundColor Cyan
    }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Character Editor tests passed.' -ForegroundColor Green
    exit 0
}
if ($FullValidationFix) {
    Write-Host ''
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Full validation regression tests passed.' -ForegroundColor Green
    exit 0
}
if ($AndroidTests) {
    Write-Host ''
    foreach ($name in $skipped.Keys) { Write-Host "SKIPPED: $name ($($skipped[$name]))" -ForegroundColor Yellow }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'Android tests passed.' -ForegroundColor Green
    exit 0
}
if ($useDefaultFocus) {
    foreach ($key in $defaultFocusGroups.Keys) {
        foreach ($group in $defaultFocusGroups[$key]) {
            $verdict = Test-RequiredGroup $captured[$key] $group
            if (-not $verdict.Ok) {
                Write-Host "FAIL: $key $($verdict.Message)" -ForegroundColor Red
                if (-not $failed.Contains($key)) { Add-GroupFailure $failed $key }
            }
        }
    }
    $linuxFocus = @($skipped.Keys + $captured.Keys) | Where-Object { $_ -like 'Linux *' } | Select-Object -First 1
    Write-Host ''
    Write-Host "Focused development run ($defaultFocusName; pass -Full for the complete release matrix):" -ForegroundColor Cyan
    foreach ($test in $tests) {
        $name = Get-TestName $test
        if ($name -like 'Linux *') { continue }
        $status = if (Test-Blocked $name) { "BLOCKED ($($skipped[$name]))" } elseif ($skipped.ContainsKey($name)) { "SKIPPED ($($skipped[$name]))" } elseif ($failed.Contains($name)) { "FAIL ($(Format-StepFailure $name $exitCodes))" } else { 'PASS' }
        $color = if ($skipped.ContainsKey($name)) { 'Yellow' } elseif ($failed.Contains($name)) { 'Red' } else { 'Green' }
        Write-Host ("  Windows {0}: {1}" -f $name, $status) -ForegroundColor $color
    }
    $focusNames = @($tests | ForEach-Object { Get-TestName $_ } | Where-Object { $_ -notlike 'Linux *' })
    Write-Host "  Windows: $((Get-RunCounts $focusNames $failed $skipped).Text) (a test that did not run is never counted as PASS)"
    if ($linuxFocus -and $skipped.ContainsKey($linuxFocus)) {
        Write-Host "  ${linuxFocus}: SKIPPED ($($skipped[$linuxFocus]))" -ForegroundColor Yellow
    } elseif ($linuxFocus -and $failed.Contains($linuxFocus)) {
        Write-Host "  ${linuxFocus}: FAIL ($(Format-StepFailure $linuxFocus $exitCodes))" -ForegroundColor Red
    } elseif ($linuxFocus) {
        Write-Host "  ${linuxFocus}: PASS" -ForegroundColor Green
    }
    if ($failed.Count -gt 0) {
        Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host "Focused tests ($defaultFocusName) passed." -ForegroundColor Green
    exit 0
}
$gpuGroups = $vulkanCompatibilityGroups['dcp-vulkan-compat-gpu-tests']
Write-Host ''
Write-Host 'Required groups (every focused selector, Windows and Linux):' -ForegroundColor Cyan
$fullGroups = Get-FullGroups (-not $lobbySkip) (-not $linuxLobbySkip -and -not $lobbySkip)
if ($null -eq $groupProblems) { $groupProblems = @(Add-RequiredGroupFailures $fullGroups $captured $failed $exitCodes $skipped $gpuGroups) }
foreach ($problem in $groupProblems) { Write-Host "  $($problem.Text)" -ForegroundColor $(if ($problem.Fails) { 'Red' } else { 'Yellow' }) }
if (-not $groupProblems.Count) { Write-Host "  PASS ($(@($fullGroups.Values | ForEach-Object { $_ }).Count) groups)" -ForegroundColor Green }
$incomplete = New-Object System.Collections.Generic.List[string]
foreach ($name in $skipped.Keys) { if (-not (Test-Blocked $name)) { $incomplete.Add("$name did not run ($($skipped[$name]))") } }
if ($lobbySkip) { $incomplete.Add("the tests against the Worker did not run ($lobbySkip)") }
elseif ($linuxLobbySkip) { $incomplete.Add("the Tower of Mirages against the Worker did not run on Linux ($linuxLobbySkip)") }
if ($script:MissingImages) { $incomplete.Add("real executables not checked, no research image: $($script:MissingImages -join ', ')") }
if (@($captured['dcp-vulkan-compat-gpu-tests'] | Where-Object { "$_".Trim() -eq 'GROUP|vertex-input-gpu|SKIPPED' }).Count) { $incomplete.Add('the GPU scenes were not drawn on Windows: no usable Vulkan device') }

$parityOutput = @($captured['dcp-build-parity-tests'])
# Verdicts whose data never existed: they keep the run from passing without being counted as regressions.
$blockedChecks = New-Object System.Collections.Generic.List[string]
$parityBlocked = Test-Blocked 'dcp-build-parity-tests'

Write-Host ''
Write-Host 'Build parity:' -ForegroundColor Cyan
$rows = @($parityOutput | Where-Object { $_ -like 'PARITY-BUILD|*' } | ForEach-Object { ,$_.Split('|') })
if ($parityBlocked) {
    Write-Host '  BLOCKED: dcp-build-parity-tests did not build' -ForegroundColor Yellow
    $blockedChecks.Add('build parity')
} elseif ($rows.Count -eq 0) {
    Write-Host '  no result from dcp-build-parity-tests' -ForegroundColor Red
    if (-not $failed.Contains('dcp-build-parity-tests')) { $failed.Add('dcp-build-parity-tests') }
}
foreach ($row in $rows) {
    $status = $row[2]
    $good = $status -notlike 'FAIL*' -and $parityFailed.Count -eq 0
    if ($status -notlike 'FAIL*' -and -not $good) { $status = 'FAIL (a shared parity test failed)' }
    Write-Host ('  {0,-34} {1} ({2})' -f $row[1], $status, $row[3]) -ForegroundColor $(if ($good) { 'Green' } else { 'Red' })
}
foreach ($name in @(if (-not $parityBlocked) { $supportedBuilds })) {
    $row = $rows | Where-Object { $_[1] -eq $name } | Select-Object -First 1
    if (-not $row -or $row[2] -ne 'PASS') {
        Write-Host "  $name did not PASS the automated parity contract" -ForegroundColor Red
        $failed.Add("supported build: $name")
    }
}

# One MATRIX line per supported build and platform from dcp-build-parity-tests; Linux comes from the WSL gate's run of
# the same executable.
function Read-Matrix([string[]]$Lines) {
    $table = [ordered]@{}
    foreach ($line in $Lines) {
        $parts = "$line".Trim().Split('|')
        if ($parts.Count -eq 8 -and $parts[0] -eq 'MATRIX') { $table[$parts[1]] = @($parts[1..7] | ForEach-Object { $_ -replace '^[A-Z_]+=', '' }) }
    }
    return $table
}
$matrixBuilds = @($supportedBuilds)
$linuxMatrixName = @($skipped.Keys + $captured.Keys) | Where-Object { $_ -like 'Linux gate*' } | Select-Object -First 1
$matrices = [ordered]@{ windows = Read-Matrix $parityOutput }
if ($linuxMatrixName -and $captured.ContainsKey($linuxMatrixName)) { $matrices['linux'] = Read-Matrix $captured[$linuxMatrixName] }
$windowsEditor = Read-EditorRun @($captured['dcp-save-editor-tests release'] + $captured['dcp-runtime-overlay-tests'] + $captured['dcp-appearance-online-tests'])
$linuxEditor = if ($matrices.Contains('linux')) { Read-EditorRun @($captured[$linuxMatrixName]) } else { $null }
$linuxReason = if ($linuxMatrixName -and $skipped.ContainsKey($linuxMatrixName)) { $skipped[$linuxMatrixName] } else { 'the Linux gate did not run' }
$editorBlocked = Test-Blocked 'dcp-save-editor-tests release', 'dcp-runtime-overlay-tests', 'dcp-appearance-online-tests'
# A gate that failed before printing its tables left nothing to compare.
$linuxGateFailed = $linuxMatrixName -and $failed.Contains($linuxMatrixName)
$linuxEditorBlocked = $linuxGateFailed -and (-not $linuxEditor -or $linuxEditor.Rows.Count -eq 0)
$linuxHooksBlocked = $linuxGateFailed -and (-not $matrices.Contains('linux') -or $matrices['linux'].Count -eq 0)
if ($linuxEditorBlocked -or $linuxHooksBlocked) { $linuxReason = 'the Linux gate failed before it printed its results' }
$editorParity = Show-EditorValidation $windowsEditor $linuxEditor $linuxReason $editorBlocked $linuxEditorBlocked

# Every supported build, with how deep its validation went: PASS_REAL needs the build's executable and archives, PASS_SYNTHETIC
# is the same production code on synthetic executables and fixtures.
$onlineStatic = @{}
foreach ($line in @($captured['dcp-online-builds-tests'])) {
    $parts = "$line".Trim().Split('|')
    if ($parts.Count -ge 4 -and $parts[0] -eq 'ONLINE-BUILD') { $onlineStatic[$parts[2]] = ($parts[3] -replace '^structural=', '') -eq 'PASS' }
}
$commsSuites = 'dcp-comms-tests', 'dcp-comms-session-tests', 'dcp-comms-session-runtime-tests', 'dcp-comms-wheel-ui-tests'
$commsSynthetic = -not @($commsSuites | Where-Object { $failed.Contains($_) -or (Test-Blocked $_) })
$staticBlocked = Test-Blocked 'dcp-online-builds-tests'
function Get-EditorState($Run, [string]$Name) {
    if (-not $Run) { return 'SKIPPED' }
    $own = @($Run.Rows | Where-Object { $Name.StartsWith("$($_.Build) ") })
    if (@(Get-EditorProblems $Run).Count -or $own.Count -eq 0) { return 'FAIL' }
    'PASS'
}
Write-Host ''
Write-Host 'Validation matrix (every supported build; REAL = its executable was checked here, SYNTHETIC = fixtures and the shared code path only):' -ForegroundColor Cyan
Write-Host '  BUILD|WINDOWS_EDITOR|LINUX_EDITOR|TRANSLATION_COMPOSITION|SAVE|QUICK_CHAT|ONLINE|HOOKS|VALIDATION_LEVEL|RESULT'
foreach ($name in $matrixBuilds) {
    $hookRow = $matrices['windows'][$name]
    $hookStates = if ($hookRow) { @($hookRow[2..5]) } else { @('MISSING') }
    $hooks = if (-not ($hookStates | Where-Object { $_ -ne 'PASS' })) { 'PASS_REAL' } elseif (-not ($hookStates | Where-Object { $_ -ne 'PASS' -and $_ -ne 'SYNTHETIC' })) { 'PASS_SYNTHETIC' } else { 'FAIL' }
    $quick = if ($hookRow -and $hookRow[3] -eq 'PASS') { 'PASS_REAL' } elseif ($hookRow -and $hookRow[3] -eq 'SYNTHETIC' -and $commsSynthetic -and $onlineStatic[$name]) { 'PASS_SYNTHETIC' } else { 'FAIL' }
    $online = if ($hookRow -and $hookRow[4] -eq 'PASS') { 'PASS_REAL' } elseif ($hookRow -and $hookRow[4] -eq 'SYNTHETIC' -and $onlineStatic[$name]) { 'PASS_SYNTHETIC' } else { 'FAIL' }
    $own = @($windowsEditor.Rows | Where-Object { $name.StartsWith("$($_.Build) ") })
    $composition = if (-not $own.Count -or ($own | Where-Object { $_.Result -ne 'PASS' })) { 'FAIL' } elseif ($own | Where-Object { $_.Evidence -like 'real*' }) { 'PASS_REAL' } else { 'PASS_SYNTHETIC' }
    $saveKey = @($windowsEditor.Saves.Keys | Where-Object { $name.StartsWith("$_ ") }) | Select-Object -First 1
    $save = if (-not $saveKey -or $windowsEditor.Saves[$saveKey].Result -ne 'PASS') { 'FAIL' } elseif ($windowsEditor.Saves[$saveKey].Evidence -eq 'real') { 'PASS_REAL' } else { 'PASS_SYNTHETIC' }
    $windowsState = Get-EditorState $windowsEditor $name
    $linuxState = Get-EditorState $linuxEditor $name
    if ($editorBlocked) { $windowsState = $composition = $save = 'BLOCKED' }
    if ($linuxEditorBlocked) { $linuxState = 'BLOCKED' }
    if ($parityBlocked) { $hooks = $quick = $online = 'BLOCKED' }
    elseif ($hookRow) {
        if ($hookRow[3] -eq 'SYNTHETIC' -and ($staticBlocked -or (Test-Blocked $commsSuites))) { $quick = 'BLOCKED' }
        if ($hookRow[4] -eq 'SYNTHETIC' -and $staticBlocked) { $online = 'BLOCKED' }
    }
    $cells = @($windowsState, $linuxState, $composition, $save, $quick, $online, $hooks)
    $level = if ($hooks -eq 'BLOCKED') { 'NONE' } elseif ($hooks -eq 'PASS_REAL') { 'REAL' } else { 'SYNTHETIC' }
    $result = if ($cells -contains 'FAIL') { 'FAIL' } elseif ($cells -contains 'BLOCKED') { 'BLOCKED' } else { 'PASS' }
    if ($result -eq 'FAIL') { $failed.Add("validation matrix: $name") }
    if ($result -eq 'BLOCKED') { $blockedChecks.Add("validation matrix: $name") }
    Write-Host ('  ' + (@($name) + $cells + @($level, $result) -join '|')) -ForegroundColor $(if ($result -eq 'PASS') { 'Green' } elseif ($result -eq 'BLOCKED') { 'Yellow' } else { 'Red' })
}
foreach ($name in @($matrices['windows'].Keys | Where-Object { $matrixBuilds -notcontains $_ })) {
    Write-Host "  $name|not in the supported build list" -ForegroundColor Red
    $failed.Add("validation matrix: $name unexpected")
}
$matrixParity = if ($parityBlocked -or $linuxHooksBlocked) {
    'BLOCKED (one platform has no hook table to compare)'
} elseif (-not $matrices.Contains('linux')) {
    "SKIPPED ($linuxReason)"
} else {
    $differences = @($matrixBuilds | Where-Object {
        $w = $matrices['windows'][$_]; $l = $matrices['linux'][$_]
        -not $w -or -not $l -or (($w[2..6] -join '|') -ne ($l[2..6] -join '|'))
    })
    if ($differences.Count) { "FAIL (Windows and Linux differ for: $($differences -join ', '))" } else { "PASS ($($matrixBuilds.Count) builds, same hook states on Windows and Linux)" }
}
Write-Host "  Windows/Linux hook matrix parity: $matrixParity" -ForegroundColor $(if ($matrixParity -like 'PASS*') { 'Green' } elseif ($matrixParity -like 'FAIL*') { 'Red' } else { 'Yellow' })
if ($matrixParity -like 'FAIL*') { $failed.Add('release matrix: Windows/Linux parity') }
if ($matrixParity -like 'BLOCKED*') { $blockedChecks.Add('release matrix: Windows/Linux parity') }
Write-Host ''
Write-Host 'Global feature parity:' -ForegroundColor Cyan
$features = @($parityOutput | Where-Object { $_ -like 'PARITY-FEATURE|*' } | ForEach-Object { ,$_.Split('|') })
if ($parityBlocked) {
    Write-Host '  BLOCKED: dcp-build-parity-tests did not build' -ForegroundColor Yellow
} elseif ($features.Count -eq 0) {
    Write-Host '  no result from dcp-build-parity-tests' -ForegroundColor Red
    if (-not $failed.Contains('dcp-build-parity-tests')) { $failed.Add('dcp-build-parity-tests') }
}
foreach ($row in $features) {
    $status = $row[2]
    $good = $status -notlike 'FAIL*' -and $parityFailed.Count -eq 0
    if ($status -notlike 'FAIL*' -and -not $good) { $status = 'FAIL (a shared parity test failed)' }
    Write-Host ('  {0,-34} {1}' -f $row[1], $status) -ForegroundColor $(if (-not $good) { 'Red' } elseif ($status -like 'PARTIAL*') { 'Yellow' } else { 'Green' })
}
Write-Host ''
Write-Host 'Eight-build online parity (structural = same code path and tables; runtime = local boot image inspected; no game is started):' -ForegroundColor Cyan
$buildRows = @($captured['dcp-online-builds-tests'] | Where-Object { $_ -like 'ONLINE-BUILD|*' } | ForEach-Object { ,$_.Split('|') })
if ($staticBlocked) { Write-Host '  BLOCKED: dcp-online-builds-tests did not build' -ForegroundColor Yellow }
elseif ($buildRows.Count -eq 0 -and -not $failed.Contains('dcp-online-builds-tests')) { $failed.Add('dcp-online-builds-tests') }
foreach ($row in $buildRows) {
    $structural = $row[3] -replace '^structural=', ''
    $runtime = $row[4] -replace '^runtime=', ''
    $color = if ($structural -ne 'PASS' -or $runtime -eq 'FAIL') { 'Red' } elseif ($runtime -eq 'PASS') { 'Green' } else { 'Yellow' }
    $text = if ($structural -eq 'PASS') { 'STATIC PARITY PASS' } else { 'STATIC PARITY FAIL' }
    if ($runtime -ne 'PASS') { $text += "; RUNTIME $($runtime.ToUpper())" } else { $text += '; runtime PASS' }
    Write-Host ('  {0,-16} {1,-34} {2}' -f $row[1], $row[2], $text) -ForegroundColor $color
}

function Group-Status([hashtable]$Table, [string[]]$Names) {
    $states = @($Names | ForEach-Object { if ($Table.ContainsKey($_)) { $Table[$_] } else { 'NOT RUN' } })
    if ($states -contains 'FAIL') { return 'FAIL' }
    if ($states -contains 'NOT RUN') { return 'NOT RUN' }
    if ($states -contains 'SKIPPED') { return 'SKIPPED (a part did not run, see above; the rest PASS)' }
    return 'PASS'
}
function Read-Groups([string[]]$Lines) {
    $table = @{}
    foreach ($line in $Lines) {
        $parts = "$line".Split('|')
        if ($parts.Count -ge 3 -and $parts[0] -eq 'GROUP') { $table[$parts[1]] = $parts[2] }
    }
    return $table
}
$net = Read-Groups $captured['dcp-net-tests']
$netGroups = 'foundations', 'address-classification', 'endpoint-selection', 'stun-mapping', 'connection-test', 'direct', 'relay-codec', 'relay-fallback', 'failure-paths', 'transport-quality', 'session-watch', 'early-story-session', 'protocol', 'linux-parity', 'lobby-binary'
if ($captured.ContainsKey('dcp-net-tests')) {
    foreach ($group in $netGroups | Where-Object { -not $net.ContainsKey($_) }) { $net[$group] = 'FAIL' }
}
if ($lobbyProblem -and $net.ContainsKey('lobby-binary')) { $net['lobby-binary'] = 'FAIL' }
function Block-Name([string]$Prefix) { @($skipped.Keys + $captured.Keys) | Where-Object { $_ -like "$Prefix*" } | Select-Object -First 1 }
function Block-State([string]$Name) {
    if (-not $Name) { return 'NOT RUN' }
    if (Test-Blocked $Name) { return 'BLOCKED' }
    if ($skipped.ContainsKey($Name)) { return 'SKIPPED' }
    if ($failed.Contains($Name)) { return 'FAIL' }
    return 'PASS'
}
# Passing is not enough for these: a required Worker test that was renamed or removed must not go unnoticed.
function Worker-Coverage([string]$Pattern, [int]$Expected) {
    if ($workerState -ne 'PASS' -and $workerState -ne 'FAIL') { return $workerState }
    $results = @($captured[$workerName] | Where-Object { $_ -match "^(not )?ok \d+ - ($Pattern)" })
    if ($results | Where-Object { $_ -like 'not ok*' }) { return 'FAIL' }
    if ($results.Count -lt $Expected) { return "NOT RUN ($($results.Count) of $Expected required tests found)" }
    return "PASS ($($results.Count) tests)"
}
function Endpoint-Path([string]$Key, [string]$Skipped) {
    $paths = Read-Groups $captured[$Key]
    if (-not $captured.ContainsKey($Key)) { return 'NOT RUN' }
    if ($failed.Contains($Key)) { return 'FAIL' }
    if ($lobbySkip) { return "SKIPPED ($lobbySkip)" }
    if ($paths['endpoint-path'] -ne 'PASS') { return "NOT RUN ($Skipped)" }
    return 'PASS'
}
$workerName = Block-Name 'Worker tests'
$linuxName = Block-Name 'Linux network tests'
$workerState = Block-State $workerName
$linuxState = Block-State $linuxName
$linuxGateName = Block-Name 'Linux gate'
$linuxGateState = Block-State $linuxGateName
$linuxNet = Read-Groups $captured[$linuxName]
$linuxWebSocket = if ($linuxState -eq 'SKIPPED') { "SKIPPED ($($skipped[$linuxName]))" }
                  elseif ($linuxNet['lobby-binary'] -eq 'PASS') { 'PASS' }
                  elseif ($linuxNet['lobby-binary'] -eq 'SKIPPED') { 'SKIPPED (WSL runs the net tests without a lobby)' }
                  else { 'NOT RUN' }
$linuxGateSummary = switch ($linuxGateState) {
    'PASS' { 'PASS (tools/build.sh --test exited 0)' }
    'SKIPPED' { "SKIPPED ($($skipped[$linuxGateName]))" }
    'FAIL' { "FAIL ($(Format-StepFailure $linuxGateName $exitCodes))" }
    default { 'NOT RUN' }
}
$runtimeRows = @($buildRows | Where-Object { $_[4] -eq 'runtime=PASS' })
$structuralRows = @($buildRows | Where-Object { $_[3] -eq 'structural=PASS' })
$staticLinux = Group-Status $net @('linux-parity')

$windows = 'NOT RUN'
if ($net.Count -gt 0) {
    $windows = if ($net.Values -contains 'FAIL') { 'FAIL' }
               elseif ($net['lobby-binary'] -eq 'PASS') { 'PASS (net tests built and run; WinHTTP WebSocket round trip against the loopback lobby)' }
               else { "PARTIAL (net tests run; the WinHTTP WebSocket round trip was SKIPPED: $lobbySkip)" }
}
$hleLines = @($captured['dcp-online-hle-tests'])
$hle = if (-not $captured.ContainsKey('dcp-online-hle-tests')) { 'NOT RUN' }
       elseif ($failed.Contains('dcp-online-hle-tests')) { 'FAIL' }
       elseif ($hleLines -match 'skipped') { "SKIPPED ($lobbySkip$lobbyProblem)" }
       else { 'PASS (against the same loopback lobby)' }
$linuxSummary = switch ($linuxState) {
    'PASS' { "PASS (net tests compiled with the POSIX WebSocket and run in WSL; static checks $staticLinux)" }
    'SKIPPED' { "SKIPPED ($($skipped[$linuxName])); static checks $staticLinux" }
    default { 'FAIL or NOT RUN' }
}
$protocolSummary = "$(Group-Status $net @('protocol'))"
if ($workerState -ne 'PASS') { $protocolSummary += " (Worker side: $workerState)" }

$summary = [ordered]@{
    'Direct networking' = Group-Status $net @('foundations', 'direct')
    'Relay transport' = Group-Status $net @('relay-codec', 'lobby-binary')
    'Automatic fallback' = Group-Status $net @('relay-fallback')
    'Worker relay' = $(if ($workerState -eq 'SKIPPED') { "SKIPPED ($($skipped[$workerName]))" } else { $workerState })
    'Protocol compatibility' = $protocolSummary
    'Failure paths' = Group-Status $net @('failure-paths')
    'Link quality and relay migration' = Group-Status $net @('transport-quality')
    'Early Story session telemetry' = Group-Status $net @('session-watch')
    'Early Story transition/session regression (DCP-7G8RZV)' = Group-Status $net @('early-story-session')
    'Connection test' = Group-Status $net @('connection-test')
    'Address classification' = Group-Status $net @('address-classification')
    'Endpoint selection' = Group-Status $net @('endpoint-selection', 'stun-mapping')
    'Endpoint path, global IPv6' = Endpoint-Path 'endpoint path IPv6' 'the lobby did not take the observed address'
    'Endpoint path, public IPv4' = Endpoint-Path 'endpoint path IPv4' 'the lobby did not take the observed address'
    'Endpoint path, issue #75' = Endpoint-Path 'endpoint path issue 75' 'the lobby did not take the observed address'
    'Worker address security' = Worker-Coverage '(advertised endpoint: |LAN candidates: |old clients: |an advertised IPv4 is never|a claimed observed address)' 19
    'Public endpoint budget' = Worker-Coverage '(advertised endpoints spend|repeating an advertised|flipping the LAN list|clients that advertise nothing|repeating an unchanged room or endpoint|udp endpoint budget: )' 12
    'Windows parity' = $windows
    'Online HLE' = $hle
    'Linux net tests (WSL)' = $linuxSummary
    'Linux WebSocket round trip' = $linuxWebSocket
    'Linux gate (build.sh --test-only)' = $linuxGateSummary
    '8-build structural parity' = $(if ($structuralRows.Count -eq 8) { 'PASS' } else { "FAIL ($($structuralRows.Count)/8)" })
    '8-build runtime validation' = $(if ($runtimeRows.Count -eq 8) { 'PASS' } elseif ($runtimeRows.Count -eq 0) { 'DATA UNAVAILABLE (no local boot image: not runtime-tested)' } else { "PARTIAL ($($runtimeRows.Count)/8 inspected)" })
}
Write-Host ''
Write-Host 'Online relay summary:' -ForegroundColor Cyan
$summarySources = @{
    'Worker relay' = $workerName; 'Worker address security' = $workerName; 'Public endpoint budget' = $workerName
    'Endpoint path, global IPv6' = 'endpoint path IPv6'; 'Endpoint path, public IPv4' = 'endpoint path IPv4'; 'Endpoint path, issue #75' = 'endpoint path issue 75'
    'Online HLE' = 'dcp-online-hle-tests'; 'Linux net tests (WSL)' = $linuxName; 'Linux WebSocket round trip' = $linuxName
    'Linux gate (build.sh --test-only)' = $linuxGateName; '8-build structural parity' = 'dcp-online-builds-tests'; '8-build runtime validation' = 'dcp-online-builds-tests'
}
foreach ($entry in @($summary.GetEnumerator())) {
    $value = $entry.Value
    $source = if ($summarySources.ContainsKey($entry.Key)) { $summarySources[$entry.Key] } else { 'dcp-net-tests' }
    if (Test-Blocked $source) { $value = "BLOCKED ($source did not build)" }
    $bad = $value -like 'FAIL*' -or $value -like 'NOT RUN*'
    $color = if ($bad) { 'Red' } elseif ($value -like 'PASS*') { 'Green' } else { 'Yellow' }
    Write-Host ('  {0,-30} {1}' -f ($entry.Key + ':'), $value) -ForegroundColor $color
    if ($value -like 'BLOCKED*') { $blockedChecks.Add("summary: $($entry.Key)") }
    if ($bad) { if (-not $failed.Contains("summary: $($entry.Key)")) { $failed.Add("summary: $($entry.Key)") } }
}
$launcherCore = 'dcp-launcher-tests'
$launcherGate = 'tests\launcher_gate_tests.ps1'
$launcherState = @{}
$launcherReason = @{}
$launcherLinux = 'Linux launcher syntax (WSL)'
foreach ($line in @($captured[$launcherCore]) + @($captured[$launcherGate]) + @($captured[$launcherLinux])) {
    $parts = "$line".Split('|')
    if ($parts.Count -ge 3 -and $parts[0] -eq 'GROUP') {
        $launcherState[$parts[1]] = $parts[2]
        if ($parts.Count -ge 4) { $launcherReason[$parts[1]] = $parts[3] }
    }
}
$failedRows = New-Object System.Collections.Generic.List[string]
$launcherGateGroups = 'launcher-patches', 'launcher-warnings', 'launcher-hygiene', 'launcher-parity-windows'
if ($skipped.ContainsKey($launcherLinux)) { $launcherState['launcher-parity-linux'] = 'SKIPPED'; $launcherReason['launcher-parity-linux'] = $skipped[$launcherLinux] }
# A group that printed nothing is a failure, never "not run": the executable crashed or lost the group.
function Get-LauncherRow([string[]]$Groups) {
    $states = @()
    $reasons = @()
    foreach ($group in $Groups) {
        $owner = if ($group -eq 'launcher-parity-linux') { $launcherLinux } elseif ($launcherGateGroups -contains $group) { $launcherGate } else { $launcherCore }
        if (-not $launcherState.ContainsKey($group) -and (Test-Blocked $owner)) {
            $states += 'BLOCKED'
        } elseif (-not $launcherState.ContainsKey($group)) {
            $states += 'FAIL'
            $code = if ($exitCodes.ContainsKey($owner) -or $script:RequiredGroupFailures.ContainsKey($owner)) { ", $(Format-StepFailure $owner $exitCodes)" } else { '' }
            $reasons += "$group reported nothing from $owner$code"
        } else {
            $states += $launcherState[$group]
            if ($launcherState[$group] -eq 'SKIPPED') { $reasons += "$group skipped: $($launcherReason[$group])" }
        }
    }
    if ($states -contains 'FAIL') { return $(if ($reasons.Count) { "FAIL ($($reasons -join '; '))" } else { 'FAIL' }) }
    if ($states -contains 'BLOCKED') { return 'BLOCKED (the launcher tests did not build)' }
    if ($states -contains 'SKIPPED') { return "PASS (part skipped: $($reasons -join '; '))" }
    return 'PASS'
}
$coreChecks = @($captured[$launcherCore] | Where-Object { $_ -match '^\d+ checks, \d+ failed$' }) | Select-Object -First 1
$coreRow = if (Test-Blocked $launcherCore) { 'BLOCKED (the launcher tests did not build)' }
           elseif ($failed.Contains($launcherCore)) { "FAIL ($(Format-StepFailure $launcherCore $exitCodes))" }
           elseif (-not $coreChecks) { 'FAIL (the launcher test executable printed no result)' }
           else { "PASS ($coreChecks)" }
$launcherSummary = [ordered]@{
    'Core tests' = $coreRow
    'SVG icons' = Get-LauncherRow @('launcher-icons')
    'Icon and NanoSVG licenses' = Get-LauncherRow @('launcher-licenses')
    'Header art' = Get-LauncherRow @('launcher-header-art')
    'DPI/layout' = Get-LauncherRow @('launcher-layout')
    'Scrollbar stability' = Get-LauncherRow @('launcher-scrollbar')
    'Separators/row spacing' = Get-LauncherRow @('launcher-separators')
    'Sidebar EN/PT-BR' = Get-LauncherRow @('launcher-sidebar')
    'Navigation coherence' = Get-LauncherRow @('launcher-navigation')
    'Online page' = Get-LauncherRow @('launcher-online-page')
    'Mobile UI' = Get-LauncherRow @('launcher-mobile-ui')
    'Controller input' = Get-LauncherRow @('launcher-controller-input')
    'Leaderboards page' = Get-LauncherRow @('launcher-leaderboards')
    'DCP-RFWKVY renderer' = Get-LauncherRow @('launcher-renderer')
    'G8K2W startup' = Get-LauncherRow @('launcher-startup')
    'Headless CLI' = Get-LauncherRow @('launcher-headless-cli')
    'TRG patch chain' = Get-LauncherRow @('launcher-patches')
    'Compiler warnings' = Get-LauncherRow @('launcher-warnings')
    'Windows/Linux parity' = Get-LauncherRow @('launcher-parity', 'launcher-parity-windows', 'launcher-parity-linux')
    'Source hygiene' = Get-LauncherRow @('launcher-hygiene')
}
Write-Host ''
Write-Host 'Launcher UI (structural and geometric invariants; the look itself is checked by hand):' -ForegroundColor Cyan
foreach ($entry in $launcherSummary.GetEnumerator()) {
    $color = if ($entry.Value -like 'FAIL*') { 'Red' } elseif ($entry.Value -eq 'PASS' -or $entry.Value -like 'PASS (*checks*') { 'Green' } else { 'Yellow' }
    Write-Host ('  {0,-28} {1}' -f ($entry.Key + ':'), $entry.Value) -ForegroundColor $color
    if ($entry.Value -like 'BLOCKED*') { $blockedChecks.Add("launcher: $($entry.Key)") }
    if ($entry.Value -like 'FAIL*') {
        $row = "launcher: $($entry.Key)"
        Add-FailedRow $failed $failedRows $row @($launcherCore, $launcherGate, $launcherLinux)
    }
}
Write-Host ''
Write-Host "Result: $((Get-RunCounts @($tests | ForEach-Object { Get-TestName $_ }) $failed $skipped).Text)" -ForegroundColor Cyan
foreach ($name in $skipped.Keys) { Write-Host "  $(if (Test-Blocked $name) { 'BLOCKED' } else { 'SKIPPED' }): $name ($($skipped[$name]))" -ForegroundColor Yellow }
if ($blockedChecks.Count -gt 0) { Write-Host ('BLOCKED checks (no data to judge): ' + ($blockedChecks -join ', ')) -ForegroundColor Yellow }
if ($failed.Count -gt 0 -or $blockedChecks.Count -gt 0 -or $script:BlockedGroups.Count -gt 0) {
    Write-Host ('FAILED: ' + ($failed -join ', ')) -ForegroundColor Red
    if ($failedRows.Count -gt 0) { Write-Host ('  Failed rows inside those suites: ' + ($failedRows -join ', ')) -ForegroundColor Red }
    exit 1
}
if ($incomplete.Count -gt 0) {
    Write-Host 'INCOMPLETE: nothing failed, but part of the required validation did not run:' -ForegroundColor Yellow
    foreach ($reason in $incomplete) { Write-Host "  - $reason" -ForegroundColor Yellow }
    exit 3
}
Write-Host 'All tests passed. Every supported build passes the automated parity contract.' -ForegroundColor Green
exit 0
