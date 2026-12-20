# tools\build-android.ps1's package rules without a build: system libraries, packaged libraries, the strict rejection of
# everything else, the API-level stub check, the build fingerprint, which earlier outputs may be removed, the MSYS2
# packages and shell environment of the OpenSSL build, its cache and pinned version (in the empty scratch directory given
# as the only argument). The shell preflight, the syntax check of the C sources and the small video core fixture run only with
# the pinned NDK.
param([Parameter(Mandatory = $true)][string]$Scratch)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\tools\_common.ps1')
. (Join-Path $PSScriptRoot '..\..\tools\_android_package.ps1')

$Scratch = [IO.Path]::GetFullPath($Scratch)
if (-not (Test-Path -LiteralPath $Scratch -PathType Container) -or @(Get-ChildItem -LiteralPath $Scratch -Force).Count) {
    Write-Output "FAIL  the scratch directory must exist and be empty: $Scratch"
    exit 2
}

$script:Failures = 0
function Test-Case([bool]$Ok, [string]$Name) {
    if ($Ok) { Write-Output "PASS  $Name" } else { Write-Output "FAIL  $Name"; $script:Failures++ }
}

$arm = 'arm64-v8a'
$packaged = @("lib/$arm/libdcp_android.so", "lib/$arm/libc++_shared.so")

function Get-Unpackaged([string[]]$Needed, [string[]]$Entries) {
    @(Get-UnpackagedNeededLibraries -Needed $Needed -Entries $Entries -Abi $arm)
}

$unpackaged = @(Get-Unpackaged @('libz.so', 'libc.so', 'libdl.so', 'libm.so', 'liblog.so', 'libandroid.so') $packaged)
Test-Case ($unpackaged.Count -eq 0) 'the zlib and Android system libraries need no APK entry'
Test-Case (@(Get-Unpackaged @('libz.so') @()).Count -eq 0) 'libz.so is accepted without being bundled'
Test-Case (@(Get-Unpackaged @('libc++_shared.so') $packaged).Count -eq 0) 'a packaged library is accepted'
Test-Case (((Get-Unpackaged @('libc++_shared.so') @()) -join ',') -eq 'libc++_shared.so') 'a library the APK lacks is reported'
Test-Case (((Get-Unpackaged @('libvulkan.so') $packaged) -join ',') -eq 'libvulkan.so') 'an unlisted system library is reported'
Test-Case (((Get-Unpackaged @('libz.so.1') @()) -join ',') -eq 'libz.so.1') 'only the exact libz.so name is allowed'
Test-Case (((Get-Unpackaged @('libfoo.so') @('lib/x86_64/libfoo.so')) -join ',') -eq 'libfoo.so') 'a library packaged for another ABI does not count'
Test-Case (((Get-Unpackaged @('libz.so', 'libfoo.so', 'libbar.so') @()) -join ',') -eq 'libfoo.so,libbar.so') 'every unknown library is reported, system ones are not'
Test-Case (@(Get-Unpackaged @() @()).Count -eq 0) 'no NEEDED entries is valid'

Test-Case (@(Get-Unpackaged @('libaaudio.so') @()).Count -eq 0) 'libaaudio.so (NDK API 26) is accepted without being bundled'
Test-Case (@(Get-Unpackaged @('libaaudio.so') $packaged).Count -eq 0) 'libaaudio.so stays accepted next to the packaged libraries'
Test-Case (((Get-Unpackaged @('libaaudio.so', 'libvulkan.so', 'libOpenSLES.so') $packaged) -join ',') -eq 'libvulkan.so,libOpenSLES.so') 'other system libraries are still reported beside libaaudio.so'
Test-Case (((Get-Unpackaged @('libaaudio.so.1') @()) -join ',') -eq 'libaaudio.so.1') 'only the exact libaaudio.so name is allowed'
Test-Case (((Get-Unpackaged @('libaaudio_extra.so', 'libmediandk.so', 'libnativewindow.so') @()) -join ',') -eq 'libaaudio_extra.so,libmediandk.so,libnativewindow.so') 'lookalike and unlisted NDK libraries are reported'
Test-Case (((Get-Unpackaged @('libaaudio.so') @()) -join ',') -eq '' -and ((Get-Unpackaged @('libaaudio.so') @('lib/x86_64/libaaudio.so')) -join ',') -eq '') 'libaaudio.so is a system library for every ABI, never an APK entry'
$expectedSystem = 'libaaudio.so,libandroid.so,libc.so,libdl.so,libEGL.so,libGLESv3.so,libjnigraphics.so,liblog.so,libm.so,libz.so'
Test-Case ((($script:AndroidSystemLibraries | Sort-Object) -join ',') -eq $expectedSystem) 'the system library allowlist is exactly the audited set'

$stubs = Join-Path $Scratch 'api30'
New-Item -ItemType Directory -Path $stubs | Out-Null
$allStubs = @('libaaudio.so', 'libandroid.so', 'libEGL.so', 'libGLESv3.so', 'libjnigraphics.so', 'liblog.so', 'libdl.so', 'libm.so', 'libc.so', 'libz.so')
Test-Case (@(Get-MissingSystemStubs $stubs).Count -eq $allStubs.Count) 'an empty stub directory lacks every system library'
foreach ($name in $allStubs) { Set-Content -LiteralPath (Join-Path $stubs $name) -Value 'stub' -NoNewline }
Test-Case (@(Get-MissingSystemStubs $stubs).Count -eq 0) 'a complete API 30 stub directory passes'
Remove-Item -LiteralPath (Join-Path $stubs 'libz.so') -Force
Test-Case (((Get-MissingSystemStubs $stubs) -join ',') -eq 'libz.so') 'a missing libz.so stub is reported'
Test-Case (@(Get-MissingSystemStubs (Join-Path $Scratch 'absent')).Count -eq $allStubs.Count) 'a missing directory is reported, not treated as present'
Set-Content -LiteralPath (Join-Path $stubs 'libz.so') -Value 'stub' -NoNewline
Remove-Item -LiteralPath (Join-Path $stubs 'libaaudio.so') -Force
Test-Case (((Get-MissingSystemStubs $stubs) -join ',') -eq 'libaaudio.so') 'a stub directory below API 26 without libaaudio.so is reported'
Set-Content -LiteralPath (Join-Path $stubs 'libaaudio.so') -Value 'stub' -NoNewline

$packageSource = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\..\tools\build-android.ps1') -Raw
$gradleSource = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\..\android\app\build.gradle') -Raw
Test-Case ($gradleSource -match 'minSdk 30\b' -and $packageSource -match '(?m)^\$FexApi = 30\b') 'minimum API 30 and the API 30 stub directory stay in step (libaaudio.so needs API 26)'
Test-Case ($packageSource.Contains('Get-UnpackagedNeededLibraries $needed $entryNames $Abi') -and $packageSource.Contains('Get-MissingSystemStubs $stubDirectory')) 'the validator still checks NEEDED entries and the stub directory'
Test-Case ($packageSource.Contains('the APK holds native libraries for another ABI than')) 'the ABI check of the package is still enforced'
$helperSource = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\..\tools\_android_package.ps1') -Raw
Test-Case ($packageSource.Contains('Test-AdrenotoolsPackage') -and $packageSource.Contains('OpenSSL $OpensslVersion') -and $packageSource.Contains('zipalign -P 16 check failed') -and $helperSource.Contains('$elf = Test-AndroidDriverElf $library')) 'OpenSSL, Turnip, zip and ELF alignment validation are still wired in'

$utc = [DateTime]::new(2026, 12, 7, 15, 4, 5, [DateTimeKind]::Utc)
Test-Case ((New-BuildFingerprint $utc '4c4915a1' $true) -eq '20261207-150405-4c4915a1+local') 'fingerprint: UTC time, commit and local changes'
Test-Case ((New-BuildFingerprint $utc '4c4915a1' $false) -eq '20261207-150405-4c4915a1') 'fingerprint: a clean tree has no +local'
Test-Case ((New-BuildFingerprint $utc '' $false) -eq '20261207-150405-nocommit') 'fingerprint: without git'
Test-Case ((New-BuildFingerprint $utc 'not a hash; rm' $false) -eq '20261207-150405-nocommit') 'fingerprint: a malformed commit is not embedded'
$header = Get-FingerprintHeader '20261207-150405-4c4915a1+local'
Test-Case ($header.Contains('#define DCP_BUILD_FINGERPRINT "20261207-150405-4c4915a1+local"') -and -not $header.Contains("`r")) 'fingerprint header: one define, LF'
$threw = $false
try { Get-FingerprintHeader 'bad"value' | Out-Null } catch { $threw = $true }
Test-Case $threw 'fingerprint header: a quote is refused'
$bytes = [byte[]](0, 1, 2) + [Text.Encoding]::ASCII.GetBytes('xx20261207-150405-4c4915a1+localyy') + [byte[]](0xff, 0)
Test-Case (Test-BytesContain $bytes '20261207-150405-4c4915a1+local') 'embedded fingerprint: found among binary bytes'
Test-Case (-not (Test-BytesContain $bytes '20261207-150405-4c4915a1+other')) 'embedded fingerprint: another build is not found'
Test-Case (-not (Test-BytesContain $bytes '')) 'embedded fingerprint: an empty one is never found'

$apkDir = Join-Path $Scratch 'apk'
New-Item -ItemType Directory -Path (Join-Path $apkDir 'sub') | Out-Null
$old = Join-Path $apkDir 'dragons-crown-pro-pc-android-arm64-v8a-debug.apk'
Set-Content -LiteralPath $old -Value 'old' -NoNewline
Test-Case (Test-RemovableOutput $old $apkDir) 'removable: a file directly in the output directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $apkDir 'sub') $apkDir)) 'removable: never a directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $apkDir 'sub\x.apk') $apkDir)) 'removable: never deeper than the output directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $Scratch 'x.apk') $apkDir)) 'removable: never outside the output directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $apkDir '..\x.apk') $apkDir)) 'removable: a parent path is resolved and refused'
Test-Case (-not (Test-RemovableOutput $apkDir $apkDir)) 'removable: never the output directory itself'
Test-Case (-not (Test-RemovableOutput '' $apkDir) -and -not (Test-RemovableOutput $old '')) 'removable: never with an empty path'
Test-Case (-not (Test-RemovableOutput 'C:\x.apk' 'C:\')) 'removable: never a drive root'

# The Android video core compiles every source the desktop one names; only the desktop-only ones are left out.
$root = Join-Path $PSScriptRoot '..\..'
$desktop = Get-Content -LiteralPath (Join-Path $root 'gpu\CMakeLists.txt') -Raw
$android = Get-Content -LiteralPath (Join-Path $root 'android\native\gpu.cmake') -Raw
$common = [regex]::Match($desktop, '(?s)set\(COMMON\s(.*?)\)').Groups[1].Value
$library = [regex]::Match($desktop, '(?s)add_library\(dcpgpu STATIC(.*?)\)').Groups[1].Value
$sources = @([regex]::Matches("$common $library", '[\w./]+\.cpp') | ForEach-Object { $_.Value })
$loop = @([regex]::Match($android, '(?s)foreach \(name\s(.*?)\)').Groups[1].Value -split '\s+' | Where-Object { $_ })
$desktopOnly = @('decoder.cpp', 'imgui_impl_opengl3.cpp')
$absent = @($sources | Where-Object {
        $leaf = Split-Path $_ -Leaf
        $desktopOnly -notcontains $leaf -and -not $android.Contains($_) -and $loop -notcontains ($leaf -replace '\.cpp$', '')
    })
Test-Case ($sources.Count -ge 15 -and $absent.Count -eq 0) "video core: every desktop source is built on Android $($absent -join ', ')"

# Every installer and service the desktop loader's main() calls is run by game_patches_android.c or listed there as not
# ported or desktop-only with a reason: a desktop feature cannot drop out of the Android boot silently.
$loader = Get-Content -LiteralPath (Join-Path $root 'src\loader.c') -Raw
$loaderMain = $loader.Substring($loader.IndexOf('int main(int argc'))
$installerPattern = '\b([a-z][a-z0-9_]*_install[a-z_]*|[a-z][a-z0-9_]*_apply[a-z_]*|install_[a-z_]+|[a-z][a-z0-9_]*_service_start|discord_presence_start)\s*\('
$desktopCalls = @([regex]::Matches($loaderMain, $installerPattern) | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
$patchesSource = Get-Content -LiteralPath (Join-Path $root 'android\native\game_patches_android.c') -Raw
$tableStart = $patchesSource.IndexOf('static const DcpAndroidFeature kFeatures[]')
$tableEnd = $patchesSource.IndexOf('};', $tableStart)
$tableText = $patchesSource.Substring($tableStart, $tableEnd - $tableStart)
$patchesBody = $patchesSource.Remove($tableStart, $tableEnd - $tableStart)
$entries = @([regex]::Matches($tableText, '(?s)\b(SHARED|NOT_PORTED|DESKTOP_ONLY)\(\s*"(\w+)",\s*"[^"]*"\s*(?:,\s*([^)]*?))?\s*\),') |
    ForEach-Object { [pscustomobject]@{ Status = $_.Groups[1].Value; Installer = $_.Groups[2].Value; Reason = $_.Groups[3].Value.Trim() } })
$listed = @($entries | ForEach-Object { $_.Installer })
$unlisted = @($desktopCalls | Where-Object { $listed -notcontains $_ })
$stale = @($listed | Where-Object { $desktopCalls -notcontains $_ })
Test-Case ($desktopCalls.Count -ge 30) "Android parity: the desktop loader's installers are found ($($desktopCalls.Count))"
Test-Case ($unlisted.Count -eq 0) "Android parity: every desktop installer and service is classified for Android $($unlisted -join ', ')"
Test-Case ($stale.Count -eq 0) "Android parity: every classified installer is still a desktop one $($stale -join ', ')"
$withoutOne = @($listed | Where-Object { $_ -ne 'exit_game_hook_install_located' })
Test-Case (@($desktopCalls | Where-Object { $withoutOne -notcontains $_ }).Count -eq 1) 'Android parity: a desktop installer dropped from the table is detected'
$noReason = @($entries | Where-Object { $_.Status -ne 'SHARED' -and $_.Reason -notmatch '\S' } | ForEach-Object { $_.Installer })
Test-Case ($noReason.Count -eq 0) "Android parity: every feature Android lacks says why $($noReason -join ', ')"
# The callbacks, observers and settings the desktop loader hands to shared features: a hook that is installed but never
# given its callback does half its work without saying so.
$withoutComments = { param($text) [regex]::Replace($text, '(?s)/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"', ' ') }
$wiringPattern = '\b([a-z][a-z0-9_]*_(?:set|configure|observe|register|bind|wire)(?:_[a-z0-9_]+)?)\s*\('
$androidCode = & $withoutComments ((Get-ChildItem -LiteralPath (Join-Path $root 'android\native') -File |
            Where-Object { $_.Extension -in '.c', '.cpp' } | ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }) -join "`n")
$desktopWiring = @([regex]::Matches((& $withoutComments $loader), $wiringPattern) | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
$desktopWiringOnly = [ordered]@{
    character_highlight_set_forward = 'feeds Discord presence'
    dcpgpu_set_fatal_stop = 'the desktop log and minidump; the Android boot reports its own stops'
    runtime_log_set_detailed = 'the desktop log file; LauncherActivity keeps or discards the Android logs'
    runtime_log_set_fatal_reporter = 'Windows minidumps'
    runtime_pad_set_nintendo_controls = 'runtime_pad_android.c reads dcpgpu_nintendo_controls'
    skip_intro_observe_title = 'headless desktop boots'
}
$androidWiring = @([regex]::Matches($androidCode, $wiringPattern) | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
$unwired = @($desktopWiring | Where-Object { $androidWiring -notcontains $_ -and -not $desktopWiringOnly.Contains($_) })
$staleWiring = @($desktopWiringOnly.Keys | Where-Object { $desktopWiring -notcontains $_ -or $androidWiring -contains $_ })
Test-Case ($desktopWiring.Count -ge 40 -and $unwired.Count -eq 0) "Android parity: every callback the desktop loader registers is registered on Android or has a reason $($unwired -join ', ')"
Test-Case ($staleWiring.Count -eq 0) "Android parity: every callback listed as desktop-only still is $($staleWiring -join ', ')"
$withoutResolver = @($androidWiring | Where-Object { $_ -ne 'character_highlight_set_look_resolver' })
Test-Case (@($desktopWiring | Where-Object { $withoutResolver -notcontains $_ -and -not $desktopWiringOnly.Contains($_) }).Count -eq 1) 'Android parity: a callback the Android boot stops registering is detected'
$androidLists = (Get-Content -LiteralPath (Join-Path $root 'android\native\CMakeLists.txt') -Raw) + $android
$sharedSources = @('src', 'launcher' | ForEach-Object {
        $folder = $_
        Get-ChildItem -LiteralPath (Join-Path $root $folder) -File | Where-Object { $_.Extension -in '.c', '.cpp' } |
            ForEach-Object { [pscustomobject]@{ FullName = $_.FullName; Path = "$folder/$($_.Name)" } }
    })
$notCalled = New-Object System.Collections.Generic.List[string]
$notLinked = New-Object System.Collections.Generic.List[string]
foreach ($entry in @($entries | Where-Object { $_.Status -eq 'SHARED' })) {
    $name = [regex]::Escape($entry.Installer)
    if (-not [regex]::IsMatch($patchesBody, "\b$name\s*\(")) { $notCalled.Add($entry.Installer); continue }
    if ([regex]::IsMatch($patchesBody, "(?m)^static [^;\n]*\b$name\s*\(")) { continue }
    $definer = @($sharedSources | Where-Object {
            [regex]::IsMatch((Get-Content -LiteralPath $_.FullName -Raw), "(?m)^(?:extern `"C`" )?[A-Za-z_][\w \*]*\b$name\s*\([^;]*?\)\s*\{")
        } | Select-Object -First 1)
    if (-not $definer -or -not $androidLists.Contains($definer[0].Path)) { $notLinked.Add($entry.Installer) }
}
Test-Case ($notCalled.Count -eq 0) "Android parity: every shared installer is called by the Android boot $($notCalled -join ', ')"
Test-Case ($notLinked.Count -eq 0) "Android parity: every shared installer's source is built for Android $($notLinked -join ', ')"
$nativeSources = (Get-ChildItem -LiteralPath (Join-Path $root 'android\native') -File | Where-Object { $_.Extension -in '.c', '.cpp' } |
    ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }) -join "`n"
$nativeDefinitions = @([regex]::Matches($nativeSources, '(?m)^[A-Za-z_][\w \*]*\b((?:runtime_cheats?|ai_cooking|runtime_online|combat_statistics|boss_battle_telemetry|early_story|comms|party_hook|system_type_hook)_\w+)\s*\([^;]*?\)\s*\{') |
    ForEach-Object { $_.Groups[1].Value })
Test-Case ($nativeDefinitions.Count -eq 0) "Android parity: cheats, AI Cooking, online play and the statistics are the shared code, not stubs $($nativeDefinitions -join ', ')"
# Online play is the desktop network stack: dcp_net with its POSIX WebSocket and OpenSSL's libssl, runtime_online and the
# launcher models the statistics services read, in the package with the video core (the only one that starts a game).
$nativeCmakeText = Get-Content -LiteralPath (Join-Path $root 'android\native\CMakeLists.txt') -Raw
$services = [regex]::Match($nativeCmakeText, '(?s)set\(dcp_android_game_services(.*?\.cpp)\)\s*\n').Groups[1].Value
$desktopNet = [regex]::Match((Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw), '(?s)add_library\(dcp_net STATIC(.*?)\)\s*\n').Groups[1].Value
$netSources = @([regex]::Matches($desktopNet, 'src/net/\w+\.cpp') | ForEach-Object { $_.Value } | Where-Object { $_ -ne 'src/net/websocket_win.cpp' } | Sort-Object -Unique)
$netAbsent = @($netSources | Where-Object { -not $services.Contains('${root}/' + $_) -and -not $nativeCmakeText.Contains('${root}/' + $_) })
Test-Case ($netSources.Count -ge 14 -and $netAbsent.Count -eq 0) "Android online: every dcp_net source is built $($netAbsent -join ', ')"
$serviceRequired = @('src/runtime_online.cpp', 'src/runtime_matching2.cpp', 'src/runtime_rudp.cpp', 'src/comms_session.cpp',
    'src/comms_bridge.cpp', 'src/early_story_online.c', 'src/early_story_session.c', 'src/boss_battle_telemetry_service.cpp',
    'src/boss_battle_telemetry_sender.cpp', 'src/combat_hooks.cpp', 'src/runtime_integrity.c', 'src/party_hook.cpp',
    'src/party_pass_guard.c', 'src/system_type_hook.c', 'launcher/settings.cpp', 'launcher/online_settings.cpp',
    'launcher/character_integrity.cpp', 'launcher/combat_records.cpp', 'launcher/save_discovery.cpp')
$serviceAbsent = @($serviceRequired | Where-Object { -not $services.Contains('${root}/' + $_) })
Test-Case ($serviceAbsent.Count -eq 0) "Android online: runtime_online and the statistics services are built $($serviceAbsent -join ', ')"
Test-Case ($android.Contains('target_sources(dcp_android PRIVATE ${dcp_android_game_services})')) 'Android online: the services are linked into the package with the video core'
Test-Case ($nativeCmakeText -match 'target_link_libraries\(dcp_android PRIVATE dcp_openssl_ssl dcp_openssl_crypto') 'Android online: libssl is linked before libcrypto'
$manifestText = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\AndroidManifest.xml') -Raw
Test-Case ($manifestText.Contains('android.permission.INTERNET')) 'Android online: the package may open network sockets'
$bootText = Get-Content -LiteralPath (Join-Path $root 'android\native\game_boot.c') -Raw
Test-Case ($patchesBody.Contains('runtime_online_configure(settings_file, user_dir, known ? plan->build_key : NULL);') -and
    $patchesBody.Contains('runtime_online_check_imports(') -and $bootText.Contains('dcp_android_check_online_imports(&b);')) 'Android online: settings are read and the online imports checked before binding, as the desktop loader'
Test-Case ($patchesBody.Contains('runtime_cheats_set_benefit_sink(cheat_benefit)') -and $patchesBody.Contains('runtime_online_set_integrity_source(combat_statistics_party_integrity')) 'Android online: cheat restrictions and Save Integrity use the desktop sinks'
# Controller Rumble: scePadSetVibration reaches the gamepad's vibrators, as SDL_RumbleGamepad on the desktop.
$padText = Get-Content -LiteralPath (Join-Path $root 'android\native\runtime_pad_android.c') -Raw
$soundHeader = Get-Content -LiteralPath (Join-Path $root 'src\trophies\trophy_sound.h') -Raw
$launcherActivity = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\LauncherActivity.java') -Raw
Test-Case ([regex]::IsMatch($soundHeader, '#ifdef __ANDROID__\s+#include "trophies/trophy_sound_android.h"') -and
    $launcherActivity.Contains('NativeBridge.nativeAudioForeground(false)')) 'Android parity: the trophy chime plays through AAudio and pauses with the launcher'
Test-Case ([regex]::IsMatch($bootText, '(?s)case STOP_GUEST_FAULT:.*?runtime_kraken_crash_context\(.*?case STOP_GUEST_EXIT:')) 'Android parity: a guest fault reports the Kraken context as the desktop does'
$rumbleJava = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\PadRumble.java') -Raw
$gameActivity = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\GameActivity.java') -Raw
Test-Case ($padText.Contains('{"scePadSetVibration", pad_vibration}') -and $padText.Contains('dcpgpu_controller_rumble() ?') -and
    $rumbleJava.Contains('PULSE_MS = 1000') -and $gameActivity.Contains('rumble.update(player, NativeBridge.nativePadRumble(player), NativeBridge.nativePadDevice(player), now)') -and
    $manifestText.Contains('android.permission.VIBRATE')) 'Android parity: game vibration drives each player''s gamepad while Controller Rumble is on'
# Local multiplayer: the desktop's controller ownership table and UserService login, per Android input device.
$nativeCmake = Get-Content -LiteralPath (Join-Path $root 'android\native\CMakeLists.txt') -Raw
Test-Case ($nativeCmake.Contains('${root}/src/dcp_pad_owner.c') -and $padText.Contains('dcp_pad_owners_assign(&owners, devices, count, assigned, MAX_PADS)') -and
    $padText.Contains('runtime_user_login(assigned[i].slot + 1)') -and $padText.Contains('out->connected = (uint8_t)slot_connected(slot);') -and
    $gameActivity.Contains('NativeBridge.nativePadDevices(ids, identities, numbers)') -and $gameActivity.Contains('NativeBridge.nativePadKey(event.getDeviceId(), code,') -and
    $gameActivity.Contains('NativeBridge.nativePadAxes(event.getDeviceId(),')) 'Android parity: each gamepad takes a player (local multiplayer) through the desktop ownership table'
$bootSource = Get-Content -LiteralPath (Join-Path $root 'android\native\game_boot.c') -Raw
$padSource = Get-Content -LiteralPath (Join-Path $root 'android\native\runtime_pad_android.c') -Raw
Test-Case ($bootSource.Contains('guest_hooks_set_guest_call(guest_call)') -and $bootSource.Contains('guest_hooks_set_handler_address(guest_host_function)')) 'Android parity: hooks reach host handlers and game functions through FEX'
Test-Case ($patchesBody.Contains('exit_game_set_handler(dcp_game_boot_request_exit)') -and $padSource.Contains('exit_game_filter_accept(')) 'Android parity: Exit Game stops the boot after saves and hides its accept press'
# AND-29: Triangle opens the Network Menu as on the desktop; the overlay's corner panels keep inside the safe area.
Test-Case ($padSource.Contains('network_shortcut_pad_filter((d->buttons & BTN_TRIANGLE) != 0)') -and $padSource.Contains('network_menu_pad_hold(d->buttons != 0)') -and
    $nativeCmake.Contains('${root}/src/network_access.c')) 'Android parity: the Network Menu shortcut filters Triangle as the desktop pad does'
$jniBridge = Get-Content -LiteralPath (Join-Path $root 'android\native\jni_bridge.cpp') -Raw
Test-Case ($gameActivity.Contains('NativeBridge.nativeGameSafeArea(area.left, area.top, area.right, area.bottom, width, height);') -and
    $jniBridge.Contains('NativeBridge_nativeGameSafeArea(') -and $jniBridge.Contains('dcp_game_set_safe_area(left, top, right, bottom, width, height);')) 'Android display: the cutout and rounded corners reach the overlay'

# Settings access: an Options row hidden on Android is either a platform difference or a named port gap.
$optionsHeader = Get-Content -LiteralPath (Join-Path $root 'gpu\shim\dcp_options_menu.h') -Raw
$platformBody = [regex]::Match($optionsHeader, '(?s)constexpr bool OnPlatform\(Id id\) \{\s*#ifdef __ANDROID__(.*?)#else').Groups[1].Value
$hiddenRows = @([regex]::Matches($platformBody, 'case Id::(\w+):') | ForEach-Object { $_.Groups[1].Value })
$hiddenAllowed = [ordered]@{
    DisplayMode = 'platform: Android owns the window, always full screen'
    FrameRateInTitle = 'platform: no window title bar'
    ResolutionInTitle = 'platform: no window title bar'
    MouseControls = 'platform: touch and pads drive the pointer (Direct Touch)'
    MousePointerMode = 'platform: touch and pads drive the pointer (Direct Touch)'
    MouseSensitivity = 'platform: the touch overlay has its own cursor sensitivity'
}
$unexplained = @($hiddenRows | Where-Object { -not $hiddenAllowed.Contains($_) })
Test-Case ($hiddenRows.Count -ge 1 -and $unexplained.Count -eq 0) "Android parity: every Options row hidden on Android has a stated reason $($unexplained -join ', ')"
Test-Case (-not [regex]::IsMatch($platformBody, 'case Id::(EnableBossBattle|AiCompanionCooking|RenderResolution|AspectRatio|Camera\w+|FrameRate|SkipIntro|Trophy\w+)\b')) 'Android parity: shared feature rows are never hidden by platform'

# Feature registration: the flags the desktop loader gives the video core are given by the Android boot, or named.
$loaderFlags = @([regex]::Matches($loaderMain, 'DCP_GPU_FEATURE_[A-Z0-9_]+') | ForEach-Object { $_.Value } | Sort-Object -Unique)
$androidNative = (Get-ChildItem -LiteralPath (Join-Path $root 'android\native') -File | Where-Object { $_.Extension -in '.c', '.cpp' } |
    ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }) -join "`n"
$flagGaps = @{ DCP_GPU_FEATURE_VOICE_LANGUAGE = 'voice_hooks_install' }
$unregistered = New-Object System.Collections.Generic.List[string]
foreach ($flag in $loaderFlags) {
    if ($androidNative.Contains($flag)) { continue }
    $gap = if ($flagGaps.Contains($flag)) { $flagGaps[$flag] } else { '' }
    if (-not $gap -or -not @($entries | Where-Object { $_.Installer -eq $gap -and $_.Status -eq 'NOT_PORTED' }).Count) { $unregistered.Add($flag) }
}
Test-Case ($loaderFlags.Count -ge 5 -and $unregistered.Count -eq 0) "Android parity: every desktop video core feature flag is registered or a named gap $($unregistered -join ', ')"

# Boss Battle is the shared code under FEX: no stubs, and every game call goes through the guest-call adapter.
$runtimeStub = Get-Content -LiteralPath (Join-Path $root 'android\native\runtime_android.c') -Raw
$jniSource = Get-Content -LiteralPath (Join-Path $root 'android\native\jni_bridge.cpp') -Raw
Test-Case (-not [regex]::IsMatch($nativeSources, '(?m)^[A-Za-z_][\w \*]*\bboss_battle_\w+\s*\([^;]*?\)\s*\{') -and -not $runtimeStub.Contains('boss_battle_session_active')) 'Android parity: Boss Battle is the shared code, not stubs'
$bossHook = (Get-Content -LiteralPath (Join-Path $root 'src\boss_battle_hook.c') -Raw) -replace '(?m)^#define .*$', ''
$directTable = @([regex]::Matches($bossHook, '\b(screen|inn|level|save|pause|fade)_functions\.(\w+)\s*\(') |
    Where-Object { $_.Groups[2].Value -ne 'row_frame' } | ForEach-Object { $_.Value })
$directVirtual = [regex]::Matches($bossHook, '\bVIRTUAL\((?:[^()]|\([^()]*\))*\)\s*\(').Count
Test-Case ($directTable.Count -eq 0 -and $directVirtual -eq 0) "Android parity: Boss Battle calls game functions through GUEST_CALL $($directTable -join ', ')"
Test-Case ([regex]::IsMatch($bossHook, '(?s)guest_hook_translated\(\)\)\s*guest_hook_call_xmm\(\(uintptr_t\)screen_functions\.row_frame')) 'Android parity: the float row frame call passes xmm0 under a translator'
Test-Case ($bootSource.Contains('guest_hooks_set_guest_call_xmm(guest_call_xmm)')) 'Android parity: float arguments reach game functions through FEX'

# Link closure of the package without the video core (no -Gpu, always so for x86_64): nothing its sources use may be
# defined only by the sources gpu.cmake adds. A static reading of both source lists and their preprocessor blocks.
function Get-ActiveSource([string]$Text, [hashtable]$Macros, [switch]$KeepIncludes) {
    if ($KeepIncludes) { $Text = $Text -replace '(?m)^(\s*#\s*include\s*)"([^"\r\n]+)"', '$1<$2>' }
    $code = [regex]::Replace($Text, '(?s)/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|''(?:\\.|[^''\\\n])*''', ' ')
    $active = New-Object System.Text.StringBuilder
    $blocks = New-Object System.Collections.Generic.Stack[object]
    $on = $true
    $value = {
        param($kind, $expression)
        if ($kind -eq 'ifdef' -or $kind -eq 'ifndef') { $expression = "defined($($expression.Trim()))" }
        foreach ($name in $Macros.Keys) { $expression = $expression -replace "defined\s*(\(\s*$name\s*\)|\s$name\b)", [string][int]$Macros[$name] }
        if ($expression -notmatch '^[\s01!&|()]+$') { return $null }
        $result = [bool](Invoke-Expression ($expression -replace '1', '$$true' -replace '0', '$$false' -replace '&&', ' -and ' -replace '\|\|', ' -or ' -replace '!', ' -not '))
        if ($kind -eq 'ifndef') { return -not $result }
        return $result
    }
    foreach ($line in $code -split "`r?`n") {
        if ($line -match '^\s*#\s*(ifdef|ifndef|if)\b(.*)$') {
            $condition = & $value $Matches[1] $Matches[2]
            $blocks.Push(@{ Outer = $on; Known = $condition })
            $on = $on -and $condition -ne $false
        } elseif ($line -match '^\s*#\s*elif\b(.*)$') {
            $block = $blocks.Peek()
            $condition = & $value 'if' $Matches[1]
            $on = $block.Outer -and $block.Known -ne $true -and $condition -ne $false
            if ($condition -eq $true) { $block.Known = $true }
        } elseif ($line -match '^\s*#\s*else\b') {
            $block = $blocks.Peek()
            $on = $block.Outer -and $block.Known -ne $true
        } elseif ($line -match '^\s*#\s*endif\b') {
            $on = $blocks.Pop().Outer
        } elseif ($on -and ($line -notmatch '^\s*#' -or ($KeepIncludes -and $line -match '^\s*#\s*(include|define)\b'))) { [void]$active.AppendLine($line) }
    }
    return $active.ToString()
}
function Get-CFunctions([string]$Code, [bool]$Static) {
    @([regex]::Matches($Code, '(?m)^(?<head>[A-Za-z_][\w \t\*]*?)\b(?<name>[a-z][a-z0-9]*_[a-z0-9_]+)\s*\([^;{}]*\)\s*\{') |
        Where-Object { ($_.Groups['head'].Value -match '\bstatic\b') -eq $Static } | ForEach-Object { $_.Groups['name'].Value })
}
# A call from another file needs a header declaration, which leaves out macro-made and file-local names.
function Get-LinkGaps([string[]]$Sources, [string[]]$OtherSources, [string]$Headers) {
    $elsewhere = New-Object System.Collections.Generic.HashSet[string]
    foreach ($text in $OtherSources) {
        foreach ($name in Get-CFunctions $text $false) { if ($Headers -match "\b$name\s*\(") { [void]$elsewhere.Add($name) } }
    }
    foreach ($text in $Sources) { foreach ($name in Get-CFunctions $text $false) { [void]$elsewhere.Remove($name) } }
    $gaps = @{}
    foreach ($text in $Sources) {
        $own = @(Get-CFunctions $text $true) +
            @([regex]::Matches($text, '(?m)^static\b[^;(){}=]*?\b([a-z][a-z0-9]*_[a-z0-9_]+)\s*[=;\[]') | ForEach-Object { $_.Groups[1].Value })
        $uses = [regex]::Replace($text, '(?m)^[A-Za-z_][\w \t\*]*\([^;{}]*\)\s*;', ' ')
        foreach ($m in [regex]::Matches($uses, '(?<![.\w>:])[a-z][a-z0-9]*_[a-z0-9_]+\b')) {
            if ($elsewhere.Contains($m.Value) -and $own -notcontains $m.Value) { $gaps[$m.Value] = $true }
        }
    }
    @($gaps.Keys | Sort-Object)
}
$fixtureCaller = "void caller(void) {`n#ifdef DCP_ANDROID_GPU`n    video_only_call();`n#else`n    other_video_call();`n#endif`n}`n"
$fixtureVideo = "int video_only_call(void) {`n    return 0;`n}`nint other_video_call(void) {`n    return 0;`n}`n"
Test-Case ((@(Get-LinkGaps @(Get-ActiveSource $fixtureCaller @{ DCP_ANDROID_GPU = $false }) @($fixtureVideo) $fixtureVideo) -join ',') -eq 'other_video_call') 'Android link: the closure check reports an unguarded call and skips a guarded one'

$cmakeCode = $nativeCmakeText -replace '(?m)#.*$', ''
$baseList = [regex]::Match($cmakeCode, '(?s)add_library\(dcp_android SHARED(.*?)\)').Groups[1].Value
$videoList = [regex]::Match($cmakeCode, '(?s)set\(dcp_android_game_services(.*?\.cpp)\)').Groups[1].Value + ($android -replace '(?m)#.*$', '')
function Resolve-NativeSources([string]$List) {
    @([regex]::Matches($List, '(?<![\w}/.-])(\$\{root\}/)?([\w/-]+\.(?:cpp|c))\b') | ForEach-Object {
            $path = if ($_.Groups[1].Success) { $_.Groups[2].Value } else { "android/native/$($_.Groups[2].Value)" }
            if (Test-Path -LiteralPath (Join-Path $root $path) -PathType Leaf) { $path }
        } | Sort-Object -Unique)
}
$basePaths = @(Resolve-NativeSources $baseList)
$videoPaths = @(Resolve-NativeSources $videoList) + @(Get-ChildItem -LiteralPath (Join-Path $root 'gpu\shim') -Filter *.cpp -Recurse |
    ForEach-Object { $_.FullName })
function Read-NativeSource([string]$Path, [hashtable]$Macros) {
    if (-not [IO.Path]::IsPathRooted($Path)) { $Path = Join-Path $root $Path }
    Get-ActiveSource (Get-Content -LiteralPath $Path -Raw) $Macros
}
$videoMacros = @{ DCP_ANDROID_GPU = $true; __ANDROID__ = $true; _WIN32 = $false }
$cpuMacros = @{ DCP_ANDROID_GPU = $false; __ANDROID__ = $true; _WIN32 = $false }
$videoText = @($videoPaths | ForEach-Object { Read-NativeSource $_ $videoMacros })
$headerText = (@('src', 'android\native', 'gpu\shim', 'launcher') | ForEach-Object {
        Get-ChildItem -LiteralPath (Join-Path $root $_) -Filter *.h -Recurse | ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }
    }) -join "`n"
Test-Case ($basePaths.Count -ge 90 -and $basePaths -contains 'src/runtime.c' -and $videoPaths -contains 'src/runtime_online.cpp' -and
    $videoPaths -contains 'src/boss_battle_telemetry_sender.cpp') "Android link: both source lists are read ($($basePaths.Count) without the video core)"
$baseText = @($basePaths | ForEach-Object { Read-NativeSource $_ $cpuMacros })
foreach ($guest in 'src/guest_cpu_none.c', 'src/guest_cpu_fex.cpp', 'src/guest_cpu_native.c') {
    $gaps = @(Get-LinkGaps ($baseText + (Read-NativeSource $guest $cpuMacros)) $videoText $headerText)
    Test-Case ($gaps.Count -eq 0) "Android link: without the video core, with $(Split-Path $guest -Leaf), nothing needs a video-core source $($gaps -join ', ')"
}
foreach ($use in @(@('src/runtime.c', 'runtime_online_resolve'), @('android/native/game_boot.c', 'runtime_online_active'),
        @('android/native/game_patches_android.c', 'boss_battle_telemetry_set_frames_per_tick'))) {
    Test-Case ((Read-NativeSource $use[0] $videoMacros) -match "\b$($use[1])\(" -and (Read-NativeSource $use[0] $cpuMacros) -notmatch "\b$($use[1])\(") "Android link: $($use[1]) is used by the package with the video core only"
}
Test-Case ((Read-NativeSource 'src/runtime.c' @{ __ANDROID__ = $false; DCP_ANDROID_GPU = $false }) -match '\bruntime_online_resolve\(') 'Android link: the desktop loader still resolves online imports'
Test-Case ($nativeCmakeText.Contains('-Wl,--no-undefined')) 'Android link: undefined symbols stay a link error'

# Compile closure of each configuration: a function a C source calls is declared by a header it includes there. Reads the
# sources, so it needs no NDK; the compile below checks the same with the compiler.
$script:HeaderNames = @{}
$script:HeaderIncludes = @{}
function Read-Header([string]$Path, [hashtable]$Macros, [string]$Key) {
    $id = "$Key|$Path"
    if ($script:HeaderNames.ContainsKey($id)) { return $id }
    $code = Get-ActiveSource (Get-Content -LiteralPath $Path -Raw) $Macros -KeepIncludes
    $names = New-Object System.Collections.Generic.HashSet[string]
    foreach ($m in [regex]::Matches($code, '\b([a-z][a-z0-9]*_[a-z0-9_]+)\s*\(')) { [void]$names.Add($m.Groups[1].Value) }
    $script:HeaderNames[$id] = $names
    $script:HeaderIncludes[$id] = @(Get-IncludedHeaders $code $Path)
    return $id
}
function Get-IncludedHeaders([string]$Code, [string]$From) {
    foreach ($m in [regex]::Matches($Code, '(?m)^\s*#\s*include\s*<([^>]+)>')) {
        foreach ($folder in @(Split-Path -Parent $From) + $script:NativeIncludes) {
            $path = Join-Path $folder $m.Groups[1].Value
            if (Test-Path -LiteralPath $path -PathType Leaf) { (Resolve-Path -LiteralPath $path).ProviderPath; break }
        }
    }
}
function Get-UndeclaredCalls([string]$Path, [hashtable]$Macros, [string]$Key, $Declared) {
    $code = Get-ActiveSource (Get-Content -LiteralPath $Path -Raw) $Macros -KeepIncludes
    $visible = New-Object System.Collections.Generic.HashSet[string]
    $seen = New-Object System.Collections.Generic.HashSet[string]
    $queue = New-Object System.Collections.Generic.Queue[string]
    foreach ($header in Get-IncludedHeaders $code $Path) { $queue.Enqueue($header) }
    while ($queue.Count) {
        $header = $queue.Dequeue()
        if (-not $seen.Add($header)) { continue }
        $id = Read-Header $header $Macros $Key
        $visible.UnionWith($script:HeaderNames[$id])
        foreach ($next in $script:HeaderIncludes[$id]) { $queue.Enqueue($next) }
    }
    foreach ($pattern in '(?m)^[A-Za-z_][\w \t\*]*?\b([a-z][a-z0-9]*_[a-z0-9_]+)\s*\([^;{}]*\)\s*[;{]', '\(\s*\*\s*([a-z]\w*)\s*\)\s*\(',
        '(?m)^\s*#\s*define\s+([a-z]\w*)\(', '(?m)^static\b[^;(){}=]*?\b([a-z]\w*)\s*[=;\[]') {
        foreach ($m in [regex]::Matches($code, $pattern)) { [void]$visible.Add($m.Groups[1].Value) }
    }
    $gaps = @{}
    foreach ($m in [regex]::Matches($code, '(?<![\w.>])([a-z][a-z0-9]*_[a-z0-9_]+)\s*\(')) {
        $name = $m.Groups[1].Value
        if ($Declared.Contains($name) -and -not $visible.Contains($name)) { $gaps[$name] = $true }
    }
    @($gaps.Keys | Sort-Object)
}
$script:NativeIncludes = @('android\native', 'src', 'launcher', 'gpu\shim', 'gpu') | ForEach-Object { Join-Path $root $_ }
$declaredAnywhere = New-Object System.Collections.Generic.HashSet[string]
foreach ($m in [regex]::Matches($headerText, '(?m)^[A-Za-z_][\w \t\*]*?\b([a-z][a-z0-9]*_[a-z0-9_]+)\s*\([^;{}]*\)\s*[;{]')) { [void]$declaredAnywhere.Add($m.Groups[1].Value) }

$fixtureFolder = Join-Path $Scratch 'compile-closure'
New-Item -ItemType Directory -Path $fixtureFolder | Out-Null
[IO.File]::WriteAllText((Join-Path $fixtureFolder 'screen.h'), "int screen_wait(int ms);`n")
[IO.File]::WriteAllText((Join-Path $fixtureFolder 'outer.h'), "#include `"screen.h`"`n")
$fixtureDeclared = New-Object System.Collections.Generic.HashSet[string]
[void]$fixtureDeclared.Add('screen_wait')
foreach ($case in @(
        @{ Name = 'guarded'; Text = "#ifdef DCP_ANDROID_GPU`n#include `"screen.h`"`n#endif`nint boot_plan(void) { return screen_wait(1); }`n"; Cpu = 'screen_wait'; Video = '' }
        @{ Name = 'both'; Text = "#include `"outer.h`"`nint boot_plan(void) { return screen_wait(1); }`n"; Cpu = ''; Video = '' }
        @{ Name = 'call-guarded'; Text = "#ifdef DCP_ANDROID_GPU`n#include `"screen.h`"`nint boot_plan(void) { return screen_wait(1); }`n#endif`n"; Cpu = ''; Video = '' })) {
    $fixture = Join-Path $fixtureFolder "$($case.Name).c"
    [IO.File]::WriteAllText($fixture, $case.Text)
    $cpu = @(Get-UndeclaredCalls $fixture $cpuMacros 'cpu' $fixtureDeclared) -join ','
    $video = @(Get-UndeclaredCalls $fixture $videoMacros 'video' $fixtureDeclared) -join ','
    Test-Case ($cpu -eq $case.Cpu -and $video -eq $case.Video) "Android compile closure: fixture $($case.Name) (without the video core '$cpu', with it '$video')"
}
$cSources = @($basePaths | Where-Object { $_ -like '*.c' })
$undeclared = @(foreach ($path in $cSources) {
        $text = Get-Content -LiteralPath (Join-Path $root $path) -Raw
        foreach ($name in Get-UndeclaredCalls (Join-Path $root $path) $cpuMacros 'cpu' $declaredAnywhere) { "$path without the video core: $name" }
        if ($text -notmatch 'DCP_ANDROID_GPU') { continue }
        foreach ($name in Get-UndeclaredCalls (Join-Path $root $path) $videoMacros 'video' $declaredAnywhere) { "$path with the video core: $name" }
    })
Test-Case ($cSources.Count -ge 50 -and $cSources -contains 'android/native/screen_aspect.c' -and $undeclared.Count -eq 0) "Android compile closure: every call of $($cSources.Count) C sources is declared in each configuration $($undeclared -join '; ')"

# What the validator looks for in the library, per configuration: a source compiled in that configuration must hold it.
function Get-MarkerGaps([string[]]$Paths, [string[]]$Markers) {
    $text = @($Paths | ForEach-Object {
            $path = if ([IO.Path]::IsPathRooted($_)) { $_ } else { Join-Path $root $_ }
            Get-Content -LiteralPath $path -Raw
        }) -join "`n"
    @($Markers | Where-Object { -not $text.Contains($_) })
}
$versionMarker = '"DCP_PORT_VERSION=" DCP_PORT_VERSION'
foreach ($case in @(
        @{ Name = 'arm64 without FEX or video core'; Guest = 'src/guest_cpu_none.c'; Gpu = $false; Markers = @() },
        @{ Name = 'arm64 with FEX'; Guest = 'src/guest_cpu_fex.cpp'; Gpu = $false; Markers = @('FEXCore JIT (ARM64)') },
        @{ Name = 'arm64 with FEX and the video core'; Guest = 'src/guest_cpu_fex.cpp'; Gpu = $true; Markers = @('FEXCore JIT (ARM64)', $script:AndroidVideoCoreCapability) },
        @{ Name = 'x86_64'; Guest = 'src/guest_cpu_native.c'; Gpu = $false; Markers = @('native x86-64') })) {
    $paths = @($basePaths) + $case.Guest
    if ($case.Gpu) { $paths += $videoPaths }
    $gaps = @(Get-MarkerGaps $paths (@($versionMarker, 'DCP_BUILD_FINGERPRINT', 'dcp::net::port_version()') + $case.Markers))
    Test-Case ($gaps.Count -eq 0) "Android identity ($($case.Name)): the package compiles what the validator reads $($gaps -join ', ')"
}
$jniText = Get-Content -LiteralPath (Join-Path $root 'android\native\jni_bridge.cpp') -Raw
Test-Case ($basePaths -contains 'src/net/online_version.cpp' -and $videoPaths -notcontains 'src/net/online_version.cpp' -and
    $nativeCmakeText.Contains('DCP_PORT_VERSION="${PROJECT_VERSION}"') -and -not ($nativeCmakeText + $jniText).Contains('DCP_ANDROID_VERSION') -and
    $jniText -notmatch '"\d+\.\d+\.\d+"') 'Android identity: one version source for every configuration, the project VERSION'

# Options on Android: the overlay takes the touch overlay's menu key, its fingers and the game's text requests.
$windowSource = Get-Content -LiteralPath (Join-Path $root 'android\native\gpu_window_android.cpp') -Raw
$activitySource = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\GameActivity.java') -Raw
Test-Case ($windowSource.Contains('DcpOverlay::HandleEvent') -and $windowSource.Contains('dcp_game_ui_finger') -and $windowSource.Contains('dcp_game_text_request')) 'Android parity: the shared Options overlay receives Android pad, touch and text input'
Test-Case ($jniSource.Contains('nativeGameMenuKey') -and $jniSource.Contains('nativeTextInputRequest') -and $activitySource.Contains('nativeGameMenuKey(NativeBridge.UI_KEY_OPTIONS)')) 'Android parity: the game menu opens Options and the software keyboard answers text requests'

# The launcher is the desktop one on Android: every page and model source the desktop launcher builds is built for the
# package with the video core, except the SDL host (launcher_host_android.cpp) and the updater's miniz (the video core's).
$launcherCmake = Get-Content -LiteralPath (Join-Path $root 'launcher\CMakeLists.txt') -Raw
$launcherLibs = @([regex]::Matches($launcherCmake, '(?s)add_library\((?:dcp_launcher_core|dcp_launcher) STATIC(.*?)\)\s*\n') | ForEach-Object { $_.Groups[1].Value }) -join ' '
$launcherSources = @([regex]::Matches($launcherLibs, '(?<![}\w/.])([A-Za-z_][\w/]*\.(?:cpp|c))\b') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
$launcherHostOnly = @('host.cpp', 'launcher_input.cpp', 'updater/third_party/miniz/miniz.c', 'controller_assignment.cpp')
$pageNames = @([regex]::Match($android, '(?s)set\(launcher_pages(.*?)\)').Groups[1].Value -split '\s+' | Where-Object { $_ })
$updaterNames = @([regex]::Match($android, '(?s)set\(launcher_updater(.*?)\)').Groups[1].Value -split '\s+' | Where-Object { $_ })
$launcherAbsent = @($launcherSources | Where-Object {
        $source = $_
        $updater = if ($source -match '^updater/(\w+)\.cpp$') { $Matches[1] } else { '' }
        $launcherHostOnly -notcontains $source -and -not $androidLists.Contains('${root}/launcher/' + $source) -and
        -not ($source -notmatch '/' -and $pageNames -contains ($source -replace '\.cpp$', '')) -and
        -not ($updater -and $updaterNames -contains $updater)
    })
Test-Case ($launcherSources.Count -ge 60 -and $launcherAbsent.Count -eq 0) "Android launcher: every desktop launcher page and model is built $($launcherAbsent -join ', ')"
$pagesMissing = @($pageNames | Where-Object { -not (Test-Path -LiteralPath (Join-Path $root "launcher\$_.cpp")) })
$updaterMissing = @($updaterNames | Where-Object { -not (Test-Path -LiteralPath (Join-Path $root "launcher\updater\$_.cpp")) })
Test-Case ($pageNames.Count -ge 50 -and $pagesMissing.Count -eq 0 -and $updaterMissing.Count -eq 0) "Android launcher: every listed source exists $($pagesMissing + $updaterMissing -join ', ')"
foreach ($page in @('home_page', 'online_page', 'leaderboard_page', 'trophy_page', 'editor_page', 'editor_inventory', 'save_page', 'incident_page', 'my_reports', 'game_install_ui', 'mobile_dialog', 'android_driver_page', 'package_browser', 'update_config', 'launcher')) {
    Test-Case ($pageNames -contains $page) "Android launcher: the $page page is the desktop one"
}
$launcherHost = Get-Content -LiteralPath (Join-Path $root 'android\native\launcher_host_android.cpp') -Raw
$devLauncher = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\DevLauncherActivity.java') -Raw
Test-Case ($android.Contains('launcher_host_android.cpp http_android.cpp') -and $launcherHost.Contains('dcp_launcher_run(&config)') -and
    $launcherHost.Contains('Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherRun')) 'Android launcher: the shared launcher runs on the GLES host with the HTTPS backend'
Test-Case ([regex]::IsMatch($manifestText, '(?s)android:name="\.LauncherActivity".*?android:process=":launcher"') -and
    $devLauncher.Contains('BuildConfig.DCP_ANDROID_GPU && !getIntent().getBooleanExtra(EXTRA_SETUP, false)') -and $devLauncher.Contains('new Intent(this, LauncherActivity.class)')) 'Android launcher: the launcher opens first, in its own process; Android setup stays reachable'
$nativeCmakeFull = Get-Content -LiteralPath (Join-Path $root 'android\native\CMakeLists.txt') -Raw
Test-Case ($nativeCmakeFull.Contains('platform.cpp ${root}/third_party/trg-launcher/src/settings.cpp') -and $nativeCmakeFull.Contains('COMPILE_OPTIONS -std=c++17') -and
    $android.Contains('headers.cpp') -and $android.Contains('COMPILE_OPTIONS -std=c++17') -and $android -notmatch 'trg-launcher[^\n]*\n[^\n]*Wno-deprecated') 'Android launcher: TRG sources build as C++17, as on the desktop, without a deprecation suppression'
Test-Case ($android -match '(?s)target_include_directories\(dcp_android SYSTEM PRIVATE \$\{DCP_ANDROID_GPU_HEADERS\}\)') 'Android launcher: the launcher sources see the staged SDL3 headers'
Test-Case ($launcherHost.Contains('setenv(dcp::kGameLockVariable,') -and $jniSource.Contains('const dcp::GameLock running(') -and
    (Get-Content -LiteralPath (Join-Path $root 'launcher\game_process.cpp') -Raw).Contains('flock(fd, LOCK_EX | LOCK_NB)')) 'Android launcher: a running game is seen through its boot-scoped lock'
$launcherActivity = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\LauncherActivity.java') -Raw
Test-Case ($launcherActivity.Contains('margins(surface, cutout.left, cutout.top, cutout.right, cutout.bottom)') -and
    $launcherActivity -notmatch 'ime\.bottom\s*\+' -and $launcherActivity.Contains('NativeBridge.nativeLauncherLayout(keyboardCovers,') -and
    $launcherHost.Contains('Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherLayout') -and $launcherHost.Contains('Platform_SetImeDataFn = KeepImeData') -and
    $launcherHost.Contains('draw->DisplayPos.y += gl.pan')) 'Android launcher: the keyboard never resizes the launcher surface; the edited line is panned above it'
Test-Case ($launcherHost.Contains('if (gl.density > 0.0f) return gl.density;') -and $launcherHost.Contains('FontScaleMain = std::clamp(font_scale, kLeastFontScale, kMostFontScale)') -and
    $launcherActivity.Contains('getResources().getConfiguration().fontScale') -and $launcherActivity.Contains('onConfigurationChanged(')) 'Android launcher: one unit is one dp and the system font size applies once'
Test-Case ([regex]::IsMatch($manifestText, '(?s)android:name="\.LauncherActivity"[^>]*android:screenOrientation="fullUser"[^>]*android:configChanges="orientation\|screenSize\|smallestScreenSize\|screenLayout\|density\|fontScale\|') -and
    [regex]::IsMatch($manifestText, '(?s)android:name="\.GameActivity"[^>]*android:screenOrientation="sensorLandscape"')) 'Android launcher: portrait and landscape without recreation; the game stays landscape'
Test-Case ($launcherActivity.Contains('String gameLog = openGameLog();') -and $launcherActivity.Contains('getHistoricalProcessExitReasons(') -and
    $launcherActivity.Contains('SessionOutcome.format(') -and $launcherActivity.Contains('recoverOutcomes()')) 'Android logs: each game run gets its own log and an outcome from the system exit record'
Test-Case ((Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\TouchSettings.java') -Raw).Contains('DEFAULT_OPACITY = 0.6f')) 'Android touch: controls default to 60% opacity'
$touchJava = Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc'
$onScreenGame = Get-Content -LiteralPath (Join-Path $touchJava 'GameActivity.java') -Raw
$onScreenMenu = Get-Content -LiteralPath (Join-Path $touchJava 'TouchMenu.java') -Raw
$padScan = [regex]::Match($onScreenGame, '(?s)private void updatePads\(\) \{.*?\r?\n    \}').Value
Test-Case ($padScan.Contains('nativePadDevices(') -and $padScan -notmatch 'applyTouchSettings|nativePadVirtualEnabled|onScreen' -and
    $onScreenGame.Contains('boolean shown = touchSettings.onScreenController;') -and $onScreenGame.Contains('NativeBridge.nativePadVirtualEnabled(shown);') -and
    $onScreenGame.Contains('if (touchSettings.upgradedFromAuto) {') -and $onScreenMenu.Contains('{t.t("Off"), t.t("On")}') -and
    $onScreenMenu -notmatch '"Auto"') 'Android touch: the on-screen controller follows only the Off | On choice, never the gamepads'

# DCP-LH2J25: Show Settings Button hides the menu button and its touch area, whatever the controller, and never the way back.
$onScreenOverlay = Get-Content -LiteralPath (Join-Path $touchJava 'TouchControllerOverlay.java') -Raw
$onScreenLayout = Get-Content -LiteralPath (Join-Path $touchJava 'TouchLayout.java') -Raw
$backScan = [regex]::Match($onScreenGame, '(?s)public void onBackPressed\(\) \{.*?\r?\n    \}').Value
$padSource = Get-Content -LiteralPath (Join-Path $root 'src\runtime_pad.c') -Raw
$launcherController = Get-Content -LiteralPath (Join-Path $root 'launcher\on_screen_controller.h') -Raw
Test-Case ($onScreenGame.Contains('touch.apply(shown, touchSettings.settingsButton);') -and $padScan -notmatch 'settingsButton' -and
    $onScreenOverlay.Contains('} else if (layout.menuButtonShown()) {') -and
    $onScreenLayout.Contains('if (menuButton && distance(x, y, menuX(), MENU_Y) < MENU_RADIUS + 10) {') -and
    $onScreenMenu.Contains('t.t("Show Settings Button")') -and $onScreenMenu.Contains('settings.settingsButton = on;')) 'Android touch: the settings button follows its own Off | On choice, drawn and touchable only while On, never the gamepads'
Test-Case ($backScan.Contains('else showMenu();') -and $backScan.Contains('NativeBridge.nativeGameMenuKey(NativeBridge.UI_KEY_BACK)') -and
    $padSource.Contains('L3 and R3 together belong to the Options menu') -and
    $launcherController.Contains('kSettingsButtonName[] = "Show Settings Button"') -and $launcherController.Contains('"settings_button"') -and
    (Get-Content -LiteralPath (Join-Path $root 'launcher\launcher.cpp') -Raw).Contains('dcp::SettingsButtonRow(ui, *on_screen_controller_);')) 'Android touch: with the settings button Off the menu opens with Android Back, Options with L3 + R3, and the launcher turns the button on again'

# DCP-LH2J25: the game screen hides the system bars with the platform's insets controller only, again at every event that can
# bring them back, dialogs included, and never touches the safe area, the cutout mode or the insets the overlay reads.
$immersiveSource = Get-Content -LiteralPath (Join-Path $touchJava 'ImmersiveBars.java') -Raw
$focusScan = [regex]::Match($onScreenGame, '(?s)public void onWindowFocusChanged\(boolean focus\) \{.*?\r?\n    \}').Value
Test-Case ($focusScan.Contains('ImmersiveBars.Event.FOCUS_GAINED') -and $focusScan.Contains('ImmersiveBars.Event.FOCUS_LOST') -and
    $onScreenGame.Contains('immersive(ImmersiveBars.Event.CREATE);') -and $onScreenGame.Contains('immersive(ImmersiveBars.Event.RESUME);') -and
    $onScreenGame.Contains('immersive(ImmersiveBars.Event.SURFACE);') -and $onScreenGame.Contains('immersive(ImmersiveBars.Event.ORIENTATION);') -and
    ([regex]::Matches($onScreenGame, 'immersive\(ImmersiveBars\.Event\.CONTROLLER\);')).Count -eq 2 -and
    $onScreenGame.Contains('bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);') -and
    $onScreenGame.Contains('bars.hide(WindowInsets.Type.systemBars());') -and $onScreenGame -notmatch 'SYSTEM_UI_FLAG|setSystemUiVisibility|BEHAVIOR_DEFAULT') 'Android immersive: bars hidden by the insets controller at creation, focus, resume, surface, rotation and controller changes, a swipe still reveals them'
Test-Case ($onScreenGame.Contains('handler.removeCallbacks(recheckBars);') -and $onScreenGame.Contains('barState.insets(visible)') -and
    $onScreenGame.Contains('NativeWorkerService.mark(log, "game screen: the system bars stayed visible; hidden again (') -and
    $onScreenGame.Contains('navigation " + navigationMode()') -and $immersiveSource -notmatch 'import android') 'Android immersive: a bar that stays visible is hidden again and logged, with the navigation mode, by a policy free of Android types'
Test-Case ($onScreenGame.Contains('LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES') -and $onScreenGame.Contains('safeArea = safeAreaOf(insets);') -and
    $onScreenGame.Contains('sendSafeArea(view.getWidth(), view.getHeight());') -and $onScreenGame -notmatch 'consumeSystemWindowInsets|setDecorFitsSystemWindows\(true\)' -and
    $onScreenOverlay.Contains('return super.onApplyWindowInsets(insets);') -and
    $onScreenMenu -notmatch '\.show\(\)' -and $onScreenOverlay -notmatch '\.show\(\)' -and $onScreenMenu.Contains('GameActivity.showImmersive(dialog);') -and
    $onScreenGame.Contains('showImmersive(textEntry);')) 'Android immersive: the safe area and cutout mode are unchanged and every game dialog hides the bars of its own window'


# Source choices are one modal on Android only: the desktop keeps its popup menus.
$mobileHeader = Get-Content -LiteralPath (Join-Path $root 'launcher\mobile_dialog.h') -Raw
$launcherSource = Get-Content -LiteralPath (Join-Path $root 'launcher\launcher.cpp') -Raw
$saveSource = Get-Content -LiteralPath (Join-Path $root 'launcher\save_page.cpp') -Raw
Test-Case ($mobileHeader -match '(?s)#ifdef __ANDROID__\s+inline constexpr bool kMobileDialogs = true;\s+#else\s+inline constexpr bool kMobileDialogs = false;' -and
    ([regex]::Matches($launcherSource, 'InstallSourceMenu\(clicked, PackageKind::k\w+, kMobileDialogs \? &dialog : nullptr\)')).Count -eq 2 -and
    $saveSource.Contains('if (kMobileDialogs) {') -and $launcherHost.Contains('float AndroidDisplayDensity()')) 'Android launcher: Install, Reinstall, Install update and the save imports use the mobile modal; the desktop keeps its popups'

# The game menu has Exit Game only; external links go through the activity, never xdg-open.
$javaDir = Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc'
$touchMenu = Get-Content -LiteralPath (Join-Path $javaDir 'TouchMenu.java') -Raw
$gameActivityText = Get-Content -LiteralPath (Join-Path $javaDir 'GameActivity.java') -Raw
Test-Case ($touchMenu -notmatch 'stopGame|Stop game' -and $gameActivityText -notmatch 'stopGame\(\)' -and $touchMenu.Contains('host.exitGame()') -and
    $gameActivityText.Contains('NativeBridge.UI_KEY_EXIT_GAME') -and $gameActivityText.Contains('nativeGameExitRequested()')) 'Android game menu: Stop game is gone, Exit Game stays the one way out'
$externalLink = Get-Content -LiteralPath (Join-Path $javaDir 'ExternalLink.java') -Raw
Test-Case ($launcherHost.Contains('void trg::OpenUrl(const std::string& url)') -and $launcherHost.Contains('Java_io_github_dragonscrownpropc_NativeBridge_nativeLauncherTakeLink') -and
    (Get-Content -LiteralPath (Join-Path $javaDir 'NativeBridge.java') -Raw).Contains('static native String nativeLauncherTakeLink()') -and $nativeCmakeFull.Contains('OpenUrl=OpenUrlWithXdgOpen') -and
    $launcherActivity.Contains('NativeBridge.nativeLauncherTakeLink()') -and $launcherActivity.Contains('ExternalLink.open(this,') -and
    $externalLink.Contains('Intent.ACTION_VIEW') -and $externalLink.Contains('ActivityNotFoundException') -and $externalLink.Contains('"Copy link"') -and
    $externalLink.Contains('LinkTarget.isWebLink(target)')) 'Android launcher: every trg::OpenUrl link reaches the activity, opens with ACTION_VIEW and shows a copyable error when no app takes it'

# Share Device Diagnostics: opt-in, one report per recorded outcome, sent by the launcher's process.
$nativeBridge = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\NativeBridge.java') -Raw
foreach ($method in @('nativeGameSnapshot', 'nativeActiveGame')) {
    Test-Case ($nativeBridge.Contains(" $method(") -and $jniSource.Contains("NativeBridge_$method(")) "Android diagnostics: $method is declared and exported"
}
foreach ($method in @('nativeShareDeviceDiagnostics', 'nativeSendDeviceReports')) {
    Test-Case ($nativeBridge.Contains(" $method(") -and $launcherHost.Contains("NativeBridge_$method(")) "Android diagnostics: $method is declared and exported"
}
Test-Case ($pageNames -contains 'device_reports' -and $launcherHost.Contains('dcp::device_reports::StartDelivery(')) 'Android diagnostics: the launcher sends queued run reports'
Test-Case ([regex]::IsMatch($launcherActivity, '(?s)if \(writeOutcome\(game, SessionOutcome\.format\([^;]*\)\)\)\s*\{\s*queueReport\(') -and
    [regex]::IsMatch($launcherActivity, '(?s)if \(writeOutcome\(game, SessionOutcome\.format\([^;]*\)\)\)\s*queueReport\(') -and
    $launcherActivity.Contains('if (DiagnosticLog.hasOutcome(DiagnosticLog.tail(game))) return false;')) 'Android diagnostics: a run is reported only by the call that records its outcome'
Test-Case ($launcherActivity.Contains('!NativeBridge.nativeShareDeviceDiagnostics(gamePath())) {') -and $launcherActivity.Contains('skipped (Share Device Diagnostics is off)') -and
    $activitySource.Contains('!NativeBridge.nativeShareDeviceDiagnostics(game)) return;')) 'Android diagnostics: nothing is measured or queued with sharing off'
Test-Case ($activitySource.Contains('stats.freeze();') -and $activitySource.Contains('stats.pressure();') -and $activitySource.Contains('SessionStats.write(statsFile, stats)')) 'Android diagnostics: the game screen keeps the run summary'

# Matching2 callbacks are guest code: under FEX a direct host call is SIGILL (DCP-5JY3GN).
$matching2 = Get-Content -LiteralPath (Join-Path $root 'src\runtime_matching2.cpp') -Raw
Test-Case (-not [regex]::IsMatch($matching2, '\{\s*cb\(') -and ([regex]::Matches($matching2, 'guest_hook_invoke\(cb,')).Count -ge 6) 'Android online: every Matching2 game callback is entered through guest_hook_invoke'

# AND-28: Android setup is gone from the header, the keyboard hides without losing text.
# ANDROID-GPU-DRIVERS-7C4E91: the Display page's GPU Driver section; the app process is the only writer of the choice,
# a failed driver is skipped at the next start without rewriting the choice, and the first frame confirms a driver.
$java = Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc'
$launcherCpp = Get-Content -LiteralPath (Join-Path $root 'launcher\launcher.cpp') -Raw
$driverStore = Get-Content -LiteralPath (Join-Path $java 'VulkanDriverStore.java') -Raw
$gameActivity = Get-Content -LiteralPath (Join-Path $java 'GameActivity.java') -Raw
$nativeDriver = Get-Content -LiteralPath (Join-Path $root 'android\native\vulkan_driver.cpp') -Raw
$driverPage = Get-Content -LiteralPath (Join-Path $root 'launcher\android_driver_page.cpp') -Raw
Test-Case (-not $launcherCpp.Contains('AndroidGraphicsRows') -and $launcherCpp.Contains('GpuDriverRows(ui);') -and
    $driverPage.Contains('Command("import")') -and $driverPage.Contains('Command("select auto")') -and
    $driverPage.Contains('Command("select system")') -and $driverPage.Contains('Command("remove " + entry.id)') -and
    $driverPage.Contains('Command("retry " + failure.key)') -and $driverPage.Contains('kImportDriverQuestion') -and
    -not $driverStore.Contains('resetManualSelection')) 'Android display: the GPU Driver section imports, chooses, removes and restores drivers'
# ANDROID-DRIVER-UX: the driver comes first on Display, Play links to it, and only one choice exists.
function Get-LauncherBody([string]$Signature) {
    $from = $launcherCpp.IndexOf($Signature)
    if ($from -lt 0) { return '' }
    $rest = $launcherCpp.Substring($from)
    $end = [regex]::Match($rest, '\r?\n    \}\r?\n')
    if ($end.Success) { $rest.Substring(0, $end.Index) } else { '' }
}
function Get-DriverBody([string]$Signature) {
    $from = $driverPage.IndexOf($Signature)
    if ($from -lt 0) { return '' }
    $rest = $driverPage.Substring($from)
    $end = [regex]::Match($rest, '\r?\n\}\r?\n')
    if ($end.Success) { $rest.Substring(0, $end.Index) } else { '' }
}
$androidOnly = [regex]::Match($launcherCpp, '(?s)#ifdef __ANDROID__\s+static std::string ReadText\(.*?#else\s+void DetectGraphics\(\)').Value
$driverRows = Get-DriverBody 'void AndroidDriverPage::Rows(trg::Ui& ui) {'
$shortcut = Get-DriverBody 'void AndroidDriverPage::Shortcut('
Test-Case ([regex]::IsMatch($driverRows, 'Selector\(ui\);\s+MemoryMode\(ui\);') -and
    ([regex]::Matches($driverPage, 'MemoryMode\(ui\)')).Count -eq 1) 'Android drivers: GPU Memory Mode sits directly below the driver selection, outside the information dialog'
Test-Case ([regex]::IsMatch($launcherCpp, 'void PageDisplay\(trg::Ui& ui\) \{\s*const DcpAspectRatio[^\r\n]*\s*#ifdef __ANDROID__[^\r\n]*\s*GpuDriverRows\(ui\);') -and
    ([regex]::Matches($launcherCpp, 'GpuDriverRows\(ui\);')).Count -eq 1 -and $androidOnly.Contains('void GpuDriverRows(') -and
    $androidOnly.Contains('void GpuDriverShortcut(')) 'Android display: GPU Driver is the first section of Display, on Android only'
$shortcutWrapper = Get-LauncherBody 'void GpuDriverShortcut(trg::Ui& ui) {'
Test-Case ([regex]::IsMatch($launcherCpp, '#ifdef __ANDROID__\s+GpuDriverShortcut\(ui\);\s+#endif\s+ui\.Row\("Game files"\);') -and
    $shortcutWrapper.Contains('GoTo(PageId::kDisplay)') -and $shortcutWrapper.Contains('driver_.FocusSelector();') -and
    $shortcut.Contains('ChoiceLabel()') -and $shortcut.Contains('PredictedDriver(catalog, next)') -and
    -not $shortcut.Contains('Command(') -and $driverRows.Contains('std::exchange(focus_, false)') -and
    [regex]::IsMatch($launcherCpp, '#ifdef __ANDROID__\s+PollAndroidPick\(\);\s+PollDriverAnswer\(\);')) 'Android play: the GPU Driver shortcut opens the Display section and keeps one choice'
$driverInfo = Get-DriverBody 'void AndroidDriverPage::Info(trg::Ui& ui) {'
Test-Case ($driverInfo.Contains('InfoButton("##gpu_driver_info"') -and $driverInfo.Contains('MobileTopicDialog(') -and
    @(@('kAutomaticTopic', 'kSystemTopic', 'kTurnipTopic', 'kPanVkTopic', 'kCompatibilityTopic', 'kImportTopic',
            'kRecoveryTopic', 'kDiagnosticsTopic', 'Requirements()', 'LastVulkanVersion()', 'DriverList(', 'Recovery(', 'LastStart(') |
            Where-Object { -not $driverInfo.Contains($_) }).Count -eq 0 -and
    -not $driverRows.Contains('ui.Paragraph(') -and -not $driverRows.Contains('Manage Drivers')) 'Android display: the explanations and the driver management open from the info button'
Test-Case ($driverRows.Contains('"Last used driver"') -and $driverRows.Contains('"Your GPU"') -and $driverRows.Contains('"Your Android"') -and
    $driverRows.Contains('"Changes apply on the next game launch"') -and -not $driverRows.Contains('Vulkan version') -and
    -not [regex]::IsMatch($driverPage, '"(Selected driver|Next game start|Driver in use)"') -and
    (Get-DriverBody 'std::string AndroidDriverPage::LastUsedLabel() const {').Contains('android_gpu::LastUsed(record)') -and
    (Get-DriverBody 'std::string AndroidDriverPage::LastVulkanVersion() const {').Contains('LastUsedLabel()')) 'Android display: last used, phone GPU and Android are shown; Vulkan stays with the driver that reported it'
$driverCombo = Get-DriverBody 'void AndroidDriverPage::Selector(trg::Ui& ui) {'
$driverNames = @(Get-ChildItem -LiteralPath (Join-Path $root 'android\drivers') -Filter '*.txt' |
        ForEach-Object { [regex]::Match((Get-Content -LiteralPath $_.FullName -Raw), '(?m)^name +([^\r\n]+?) *\r?$').Groups[1].Value } | Sort-Object)
Test-Case ($driverCombo.Contains('DriverChoiceLabel(catalog, entry)') -and -not $driverCombo.Contains('Android API') -and -not $driverCombo.Contains('Experimental') -and
    ($driverNames -join '|') -eq 'PanVK Faux123|PanVK JimVulkan|PanVK Kbase|Stable Turnip v2|Turnip (Mesa)|Turnip Faux123|Turnip Legacy (Mesa)') 'Android drivers: the list shows names and versions only'
Test-Case ($driverCombo.Contains('DriversByName(catalog)') -and $driverCombo.IndexOf('"Automatic (Recommended)"') -lt $driverCombo.IndexOf('DriversByName(catalog)') -and
    $driverCombo.IndexOf('"System Driver"') -lt $driverCombo.IndexOf('DriversByName(catalog)')) 'Android drivers: Automatic and System stay first, the rest are listed by name'
Test-Case ((Get-DriverBody 'void AndroidDriverPage::ImportedDialog(trg::Ui& ui) {').Contains('Select(*imported)') -and
    $launcherActivity.Contains('DriverCatalog.withImport(') -and $launcherActivity.Contains('pkg.id());')) 'Android drivers: an import is named and offered for selection'
$gameBoot = Get-Content -LiteralPath (Join-Path $root 'android\native\game_boot.c') -Raw
Test-Case ($driverPage.Contains('Command("diagnose")') -and $driverStore.Contains('case "diagnose":') -and
    $gameBoot.Contains('dcp_vulkan_driver_take_diagnostics_request()') -and $nativeDriver.Contains('int dcp_vulkan_driver_take_diagnostics_request(')) 'Android drivers: graphics diagnostics can be asked for one game start'
$importBody = $driverStore.Substring($driverStore.IndexOf('static DriverPackage.Installed importPackage('))
$importBody = $importBody.Substring(0, $importBody.IndexOf('static String remove('))
Test-Case ($driverStore.Contains('DriverHealth.blocked(root)') -and $importBody.Contains('DriverPackage.install(in, packagesDir(context), device())') -and
    -not $importBody.Contains('DriverSelection(')) 'Android drivers: an import never becomes the choice by itself'
Test-Case (-not $importBody.Contains('DriverHealth.')) 'Android drivers: importing a package again keeps its failures, rating and history'
Test-Case ($launcherActivity.Contains('settleDriver(new DriverHealth.Ending(pid, !clean') -and $launcherActivity.Contains('settleDriver(null);') -and
    $gameActivity.Contains('if (frames > 0) confirmDriver();') -and $gameActivity.Contains('DriverHealth.succeeded(VulkanDriverStore.root(this), Process.myPid()') -and
    $nativeDriver.Contains('WriteAttempt(s, "loading", "")') -and $nativeDriver.Contains('WriteAttempt(s, "failed", s.error)') -and
    $nativeDriver.Contains('if (s.request != Request::Auto && !s.choice.recovery) return;')) 'Android drivers: a failed start is recorded, settled by the launcher and confirmed by the first frame; an explicit choice never falls back silently'
Test-Case (-not $launcherActivity.Contains('Android setup') -and -not $launcherActivity.Contains('openSetup') -and
    $launcherCpp.Contains('RequestAndroidAction(AndroidAction::kRecovery)') -and
    $devLauncher.Contains('if (BuildConfig.DCP_ANDROID_GPU) {') -and $devLauncher.Contains('recoveryControls(column)')) 'Android launcher: the recovery tools are reached from the launcher pages'
# AND-29: Install, Reinstall and Install update use the system picker from the Game files row, without All files access.
$recovery = $devLauncher.Substring($devLauncher.IndexOf('private void recoveryControls('), $devLauncher.IndexOf('private void developmentControls(') - $devLauncher.IndexOf('private void recoveryControls('))
Test-Case (-not $launcherCpp.Contains('AndroidPickerRow') -and -not $launcherCpp.Contains('"Android file picker"') -and
    [regex]::IsMatch($launcherCpp, '(?s)#ifdef __ANDROID__\s*if \(CopyingPickedFolder\(\) \|\| GameStorageBusy\(\) \|\| storage_->offering\(\) \|\| removing_build_\) \{[^}]*return;\s*\}\s*if \(!GameStorageUsable\(\) && !\(reinstall_elsewhere_ && kind == PackageKind::kBase\)\) \{[^}]*return;\s*\}\s*RequestAndroidPick\(source, kind\);\s*return;\s*#endif') -and
    $launcherCpp.Contains('InstallPackageDescriptor(descriptor->fd, Utf8(source), roots, hooks)') -and
    $launcherCpp.Contains('StartInstall(replace_source_, PackageKind::kUpdate, true, replace_descriptor_);') -and
    $launcherActivity.Contains('new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQUEST_PICK_FOLDER') -and
    $launcherActivity.Contains('NativeBridge.nativeLauncherPickPackage(document.detachFd());') -and
    -not $launcherActivity.Contains('askAllFilesAccess') -and -not $launcherActivity.Contains('ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION') -and
    -not $launcherActivity.Contains('DevLauncherActivity.ACTION_IMPORT') -and -not $devLauncher.Contains('EXTRA_ACTION') -and
    -not $recovery.Contains('pickPackage') -and -not $recovery.Contains('pickFolder')) 'Android launcher: every Game files install uses the system picker; the recovery tools install nothing'
$logCopy = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\LogCopy.java') -Raw
$service = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\NativeWorkerService.java') -Raw
# Files.copy keeps the private log's owner-only mode, which adb cannot read.
Test-Case ($logCopy.Contains('file.setReadable(true, false)') -and -not $logCopy.Contains('Files.copy(') -and
    $service.Contains('LogCopies.follow(context, log)') -and $launcherHost.Contains('dcp::ScrubText(')) 'Android log copies: readable by adb, filtered, followed in every native process'
function Get-MethodBody([string]$Text, [string]$Signature) {
    [regex]::Match($Text, '(?s)' + [regex]::Escape($Signature) + '.*?\r?\n    }\r?\n').Value
}
# Issue #111: a picked source is only read until the player confirms a destination.
$pollPick = Get-MethodBody $launcherCpp 'void PollAndroidPick() {'
$readOnly = (Get-MethodBody $launcherCpp 'void AnalyzePick(') + (Get-MethodBody $launcherCpp 'void FinishAnalysis() {')
Test-Case ($pollPick.Contains('AnalyzePick(std::make_shared<PickedDescriptor>(pick.fd)') -and $pollPick.Contains('AnalyzePick(nullptr, pick.sfo') -and
    $readOnly.Contains('storage_->Offer(offer);') -and
    -not [regex]::IsMatch($readOnly, 'StartInstall\(|BeginInstall|CopyAndroidFolder\(Utf8|InstallPackage|InstallGame')) 'Android storage: a picked source is only read until the player confirms'
$confirm = Get-MethodBody $launcherCpp 'void ConfirmOffer('
Test-Case ([regex]::IsMatch($confirm, '(?s)StorageDecision::kCancel\) \{.*?return;.*?!BeginInstallTarget\(volume_id\)\) \{\s*DropOffer\(\);\s*return;\s*\}.*?CopyAndroidFolder\(Utf8\(folder_root_\)\);\s*return;.*?StartInstall\(') -and
    [regex]::Matches($launcherCpp, 'CopyAndroidFolder\(Utf8\(').Count -eq 1) 'Android storage: nothing is copied or installed before the destination is confirmed and accepted'
$beginTarget = Get-MethodBody $launcherCpp 'bool BeginInstallTarget('
$endTarget = Get-MethodBody $launcherCpp 'void EndInstallTarget('
Test-Case ([regex]::IsMatch($beginTarget, '(?s)android::storage::BeginInstall\(GameDir\(\), volumes, \*volume, error\);\s*if \(!target\) \{.*?return false;') -and
    [regex]::IsMatch($endTarget, '(?s)if \(installed && android::storage::CommitInstall\(.*?\} else \{.*?android::storage::AbortInstall\(') -and
    [regex]::Matches($launcherCpp, 'storage::CommitInstall\(').Count -eq 1 -and $launcherCpp.Contains('EndInstallTarget(outcome_ && outcome_->ok());') -and
    $launcherCpp.Contains('roots = InstallRoots()')) 'Android storage: the destination is validated and becomes active only with a completed install'
$importer = Get-Content -LiteralPath (Join-Path $java 'GameImporter.java') -Raw
$folderImport = Get-MethodBody $importer 'String installFolder('
$installSession = Get-Content -LiteralPath (Join-Path $root 'android\native\install_session.cpp') -Raw
Test-Case ([regex]::IsMatch($folderImport, '(?s)File storageDir = storageRoot\(\);\s*if \(storageDir == null\) \{\s*return .*?privateChild\(storageDir, TOOLS_SOURCE_COPY\)') -and
    $importer.Contains('NativeBridge.nativeGameStorageRoot(') -and $installSession.Contains('const GameRoots roots = RootsOf(game_dir);')) 'Android storage: the recovery tools import on the active location or not at all'
foreach ($method in @('nativeLauncherHideKeyboard', 'nativeLauncherAndroidAction', 'nativeLauncherPickPackage', 'nativeLauncherPickFolder',
                      'nativeLauncherPickProgress', 'nativeLauncherPickEnded', 'nativeLauncherPickCancelRequested')) {
    Test-Case ($nativeBridge.Contains(" $method(") -and $launcherHost.Contains("NativeBridge_$method(")) "Android launcher: $method is declared and exported"
}
Test-Case ([regex]::IsMatch($launcherActivity, '(?s)if \(keyboardShown\) dismissKeyboard\(\);\s*else NativeBridge\.nativeLauncherBack\(\);') -and
    $launcherHost.Contains('ImGui::ClearActiveID()') -and $launcherActivity.Contains('t("Hide keyboard")')) 'Android launcher: Back and Hide keyboard end the edit without Escape, keeping the text'
Test-Case ($launcherHost.Contains('if (in.first && gl.finger.down)') -and $launcherActivity.Contains('action == MotionEvent.ACTION_DOWN ? 4')) 'Android launcher: a first finger releases one whose lift never arrived'
$androidText = Get-Content -LiteralPath (Join-Path $java 'AndroidText.java') -Raw
$keys = @{}
foreach ($m in [regex]::Matches($androidText, 'm\.put\("((?:[^"\\]|\\.)*)",')) { $keys[$m.Groups[1].Value] = $true }
$missing = @()
foreach ($name in @('TouchMenu.java', 'TouchControllerOverlay.java', 'GameActivity.java', 'LauncherActivity.java', 'DevLauncherActivity.java', 'InstallProgress.java', 'NativeOperation.java')) {
    $source = Get-Content -LiteralPath (Join-Path $java $name) -Raw
    foreach ($m in [regex]::Matches($source, '\bt\("((?:[^"\\]|\\.)*)"\)')) {
        if (-not $keys.ContainsKey($m.Groups[1].Value)) { $missing += "$name`: $($m.Groups[1].Value)" }
    }
}
Test-Case ($missing.Count -eq 0) "Android text: every localized Android string has a Portuguese (Brazil) row$(if ($missing) { ' (missing: ' + ($missing -join '; ') + ')' })"

# Launcher settings: a launcher row hidden on Android is a platform difference with a stated reason, never a shared one.
$launcherText = Get-Content -LiteralPath (Join-Path $root 'launcher\launcher.cpp') -Raw
$launcherGated = @([regex]::Matches($launcherText, '(?s)#ifndef __ANDROID__ //[^\n]*\n(.*?)#endif') | ForEach-Object { $_.Groups[1].Value }) -join "`n"
$gatedRows = @([regex]::Matches($launcherGated, 'ui\.(?!Help\b|SetStatus\b)\w+\(\s*"([^"]+)"') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
$launcherHiddenAllowed = @('Display mode', 'Window size', 'Monitor', 'Graphics card', 'Keyboard', 'Keyboard Player', 'Controller Assignment', 'Keyboard defaults', 'Keyboard controls', 'Mouse', 'Touchscreen', 'Port hotkeys', 'Frame rate in title', 'Render resolution in title')
$unexplainedRows = @($gatedRows | Where-Object { $launcherHiddenAllowed -notcontains $_ })
Test-Case ($gatedRows.Count -ge 5 -and $unexplainedRows.Count -eq 0) "Android launcher: every launcher row hidden on Android is a platform difference $($unexplainedRows -join ', ')"
Test-Case (-not [regex]::IsMatch($launcherGated, 'Online|Trophies|Boss Battle|Cooking|Ultrawide|CameraRows|VSync|Controller shortcuts|Comms|Leaderboard|Language')) 'Android launcher: Online Play and the shared settings are never hidden'
$debugResidue = @(Get-ChildItem -LiteralPath (Join-Path $root 'android') -Recurse -File |
        Where-Object { ($_.Extension -in '.java', '.c', '.cpp', '.h', '.cmake', '.gradle', '.xml' -or $_.Name -eq 'CMakeLists.txt') -and
            $_.FullName -notmatch '\\(build|\.cxx|\.gradle)\\' -and (Select-String -LiteralPath $_.FullName -Pattern 'DEBUG_SAULO|debug_saulo|debugSaulo' -Quiet) } | ForEach-Object { $_.Name })
Test-Case ($debugResidue.Count -eq 0) "Android sources: no temporary DEBUG_SAULO diagnostics $($debugResidue -join ', ')"

# Public identity and release signing: the release keeps one application ID and one certificate for every update.
$gradleText = Get-Content -LiteralPath (Join-Path $root 'android\app\build.gradle') -Raw
$debugType = [regex]::Match($gradleText, '(?s)\n        debug \{.*?\n        \}').Value
$releaseType = [regex]::Match($gradleText, '(?s)\n        release \{\r?\n            minifyEnabled.*?\n        \}').Value
Test-Case ($gradleText.Contains("x86Development ? 'io.github.dragonscrownpropc.dev.x86_64' : 'io.github.dragonscrownpropc'") -and
    $gradleText.Contains("x86Development ? `"Dragon's Crown Pro PC (Android dev x86-64)`" : `"Dragon's Crown Pro PC`"")) 'Android identity: the release is io.github.dragonscrownpropc, labelled Dragon''s Crown Pro PC'
Test-Case ($gradleText.Contains('versionCode projectVersion.code') -and $gradleText.Contains('versionName x86Development ? "${projectVersion.name}-android-dev" : projectVersion.name') -and
    $gradleText.Contains("code: match.group(1).toInteger() * 10000 + match.group(2).toInteger() * 100 + match.group(3).toInteger()")) 'Android identity: versionName and versionCode come from the CMakeLists.txt VERSION (2.0.0 -> 20000)'
Test-Case ($debugType.Contains("applicationIdSuffix '.dev'") -and $debugType.Contains("versionNameSuffix '-android-dev'") -and
    $debugType.Contains("(Android dev)")) 'Android identity: Debug keeps the development ID io.github.dragonscrownpropc.dev beside the release'
Test-Case ($releaseType -and $releaseType.Contains('if (releaseSigned) signingConfig signingConfigs.release') -and -not $releaseType.Contains('signingConfigs.debug') -and
    -not $gradleText.Contains('signingConfigs.debug')) 'Android signing: the release is never signed with the debug key'
Test-Case ($gradleText.Contains('def releaseSigned = !x86Development && releaseSigningSet.size() == releaseSigningNames.size()') -and
    -not $gradleText.Contains("GradleException('the x86_64 development package")) 'Android identity: configured signing leaves the x86_64 package unsigned instead of stopping its build'
Test-Case ($gradleText -match "prop\('dcpReleaseStorePassword', ''\)" -and $gradleText -notmatch '(?i)(storePassword|keyPassword)\s+[''"]' -and
    $gradleText.Contains('the release keystore must be kept outside the repository')) 'Android signing: credentials come from outside the repository, never literals'
$gitignoreText = Get-Content -LiteralPath (Join-Path $root '.gitignore') -Raw
$unignored = @(@('*.jks', '*.keystore', 'keystore.properties', 'signing.properties') | Where-Object { $gitignoreText -notmatch "(?m)^$([regex]::Escape($_))\s*$" })
Test-Case ($unignored.Count -eq 0) ".gitignore: keystores and signing properties are never tracked $($unignored -join ', ')"
$trackedSigning = @(& git -C $root ls-files -- '*.jks' '*.keystore' '*.p12' 'keystore.properties' 'signing.properties' 2>$null)
Test-Case ($trackedSigning.Count -eq 0) "repository: no keystore or signing file is tracked $($trackedSigning -join ', ')"
$cmakeVersion = [regex]::Match((Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw), '(?m)^project\(dragons_crown_pro_pc VERSION (\d+)\.(\d+)\.(\d+)')
Test-Case ($cmakeVersion.Success -and ([int]$cmakeVersion.Groups[1].Value * 10000 + [int]$cmakeVersion.Groups[2].Value * 100 + [int]$cmakeVersion.Groups[3].Value) -gt 10700) 'Android identity: the versionCode is above every development build of 1.7.0 (10700)'

$pinned = 'ab' * 32
$debugSigner = "Verified using v1 scheme (JAR signing): false`nVerified using v2 scheme (APK Signature Scheme v2): true`nVerified using v3 scheme (APK Signature Scheme v3): true`nNumber of signers: 1`nSigner #1 certificate DN: C=US, O=Android, CN=Android Debug`nSigner #1 certificate SHA-256 digest: $('cd' * 32)`n"
$releaseSigner = $debugSigner.Replace('C=US, O=Android, CN=Android Debug', 'CN=Dragon''s Crown Pro PC, O=saulob').Replace('cd' * 32, $pinned)
Test-Case ($null -eq (Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 $releaseSigner $pinned)) 'public APK: a Release signed once by the pinned release certificate is accepted'
$releaseSignerV3Only = $releaseSigner -replace 'v2 scheme \(APK Signature Scheme v2\): true', 'v2 scheme (APK Signature Scheme v2): false'
Test-Case ($releaseSignerV3Only -ne $releaseSigner -and $null -eq (Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 $releaseSignerV3Only $pinned)) 'public APK: a v3-only signature is accepted (minSdk 30: AGP omits v2 when v3 covers every supported Android)'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $true $true 1 '' $pinned) -match 'not signed') 'public APK: an unsigned APK is refused'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 $debugSigner $pinned) -match 'debug key') 'public APK: an APK signed by the Android debug key is refused'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 $releaseSigner ('ef' * 32)) -match 'not the pinned release certificate') 'public APK: another release certificate is refused (Android would not update)'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 $releaseSigner $null) -match 'no release certificate is pinned') 'public APK: without a pinned certificate nothing is public'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 ($releaseSigner -replace 'v2\): true', 'v2): false' -replace 'v3\): true', 'v3): false') $pinned) -match 'v2 or v3') 'public APK: a v1-only signature is refused'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $true $true 0 ($releaseSigner + "Signer #2 certificate DN: CN=Other`nSigner #2 certificate SHA-256 digest: $('01' * 32)`n") $pinned) -match 'exactly one') 'public APK: a second signer is refused'
Test-Case ((Get-PublicApkError 'Debug' 'arm64-v8a' $true $true 0 $releaseSigner $pinned) -match 'Debug') 'public APK: a Debug build is refused'
Test-Case ((Get-PublicApkError 'Release' 'x86_64' $true $true 0 $releaseSigner $pinned) -match 'development package') 'public APK: the x86_64 development package is refused'
Test-Case ((Get-PublicApkError 'Release' 'arm64-v8a' $false $true 0 $releaseSigner $pinned) -match '-Fex and -Gpu') 'public APK: a package without FEXCore or the video core is refused'
$pinFile = Join-Path $Scratch 'release-certificate.txt'
Test-Case ($null -eq (Read-ReleaseCertificatePin $pinFile)) 'certificate pin: a missing file pins nothing'
[IO.File]::WriteAllText($pinFile, "# release certificate`n$($pinned.ToUpperInvariant())`n")
Test-Case ((Read-ReleaseCertificatePin $pinFile) -eq $pinned) 'certificate pin: one digest, comments ignored, case folded'
[IO.File]::WriteAllText($pinFile, "not-a-digest`n")
$pinThrew = $false
try { Read-ReleaseCertificatePin $pinFile | Out-Null } catch { $pinThrew = $true }
Test-Case $pinThrew 'certificate pin: a malformed file stops the build'
Remove-Item -LiteralPath $pinFile -Force
$buildScript = Get-Content -LiteralPath (Join-Path $root 'tools\build-android.ps1') -Raw
Test-Case ($buildScript.Contains('Get-PublicApkError $Configuration $Abi ([bool]$Fex) ([bool]$Gpu) $signerExit $signerOutput $pin') -and
    $buildScript.Contains('DragonsCrownProPC-v$portVersion-android-arm64.apk') -and
    ([regex]::Matches($buildScript, 'Publish-PublicApk \$apk \$apkSha256 \$publicApk').Count -eq 1) -and
    $buildScript.IndexOf('Publish-PublicApk $apk') -gt $buildScript.IndexOf('Get-PublicApkError $Configuration') -and
    $buildScript -notmatch 'Remove-Item[^\r\n]*\$public') 'build-android.ps1: the public APK is written only after the signature check'

# Pixel diagnostics stall the GPU and write PNGs: off on every platform unless explicitly requested.
$pixelDiagSource = Get-Content -LiteralPath (Join-Path $root 'gpu\shadps4\video_core\renderer_vulkan\vk_pixel_diag.cpp') -Raw
$pixelEnabled = [regex]::Match($pixelDiagSource, '(?s)\nbool Enabled\(\) \{.*?\n\}').Value
Test-Case ($pixelEnabled -and -not $pixelEnabled.Contains('__ANDROID__') -and -not $pixelEnabled.Contains('return true') -and
    $pixelEnabled.Contains('EnabledByValue(std::getenv(DcpPixelDiag::kEnableVariable))')) 'pixel diagnostics: one environment gate on every platform, never on by default on Android'
$bootSource = Get-Content -LiteralPath (Join-Path $root 'android\native\game_boot.c') -Raw
$diagBlock = [regex]::Match($bootSource, '(?s)if \(\(once \|\| pixel_diagnostics_requested\(settings\)\) && log_file && log_file\[0\]\) \{.*?\n    \}').Value
Test-Case ($diagBlock -and $diagBlock.Contains('setenv("DCP_PIXEL_DIAG", "1", 1)') -and $diagBlock.Contains('dcpgpu_set_diag_dir(') -and
    ([regex]::Matches($bootSource, 'DCP_PIXEL_DIAG').Count -eq 1) -and ([regex]::Matches($bootSource, 'dcpgpu_set_diag_dir\(').Count -eq 1)) 'pixel diagnostics: Android sets the variable and the PNG folder only when dcp.ini or a one-start request asks'
Test-Case ($bootSource -match 'strcmp\(key, "pixel_diagnostics"\) == 0\) \*\(int \*\)user = value\[0\] == ''1''') 'pixel diagnostics: only pixel_diagnostics = 1 turns them on'

# Install cancellation: only InstallCancel.begin clears the native request, under the lock a cancel takes.
$installEntry = [regex]::Match($jniSource, '(?s)NativeBridge_nativeInstallGame\(.*?\n\}').Value
$importerSource = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\GameImporter.java') -Raw
Test-Case ($installEntry -and -not $installEntry.Contains('g_install_cancel = false') -and
    $jniSource -match '(?s)NativeBridge_nativeBeginInstall\(JNIEnv\*, jclass\) \{\s*g_install_cancel = false;\s*\}') 'install cancel: the native installer never clears a cancel itself'
Test-Case ($importerSource.Contains('new InstallCancel(NativeBridge::nativeBeginInstall, NativeBridge::nativeCancelInstall)') -and
    $importerSource.IndexOf('if (!cancel.begin())') -ge 0 -and $importerSource.IndexOf('if (!cancel.begin())') -lt $importerSource.IndexOf('NativeBridge.nativeInstallGame(') -and
    -not $importerSource.Contains('volatile boolean cancelled')) 'install cancel: GameImporter starts the native installer only through InstallCancel.begin'

# 16 KiB-page kernels: FEXCore assumes 4 KiB pages, so the boot refuses them before any guest mapping or Vulkan work.
$fexSource = Get-Content -LiteralPath (Join-Path $root 'src\guest_cpu_fex.cpp') -Raw
$fexInit = [regex]::Match($fexSource, '(?s)int guest_cpu_init\(char\* error, size_t error_size\) \{.*?\n\}').Value
Test-Case ($fexInit -and $fexInit -match '(?s)const long page = sysconf\(_SC_PAGESIZE\);\s*if \(page != 4096\) \{\s*std::snprintf\(g_init_error, sizeof\(g_init_error\), "FEXCore needs 4 KiB pages' -and
    $fexInit.IndexOf('page != 4096') -lt $fexInit.IndexOf('InitializeConfigs')) '16 KiB pages: FEXCore init refuses a non-4 KiB kernel before touching FEX'
$cpuInit = $bootSource.IndexOf('guest_cpu_init(cpu_error, sizeof(cpu_error))')
Test-Case ($cpuInit -gt 0 -and $bootSource.Contains('say(o, "STOP: guest CPU backend (%s) unavailable: %s\n"') -and
    $cpuInit -lt $bootSource.IndexOf('runtime_memory_reserve();') -and $cpuInit -lt $bootSource.IndexOf('runtime_low_map(') -and
    $cpuInit -lt $bootSource.IndexOf('if (start_video_core(')) '16 KiB pages: the boot stops with the reason before guest memory, the image or the video core'
# FEX pops its call-return prediction stack on every guest ret; host entries must leave it balanced.
$jniSource = Get-Content -LiteralPath (Join-Path $root 'android\native\jni_bridge.cpp') -Raw
Test-Case ($fexSource -match 'mmap\(nullptr, kCallRetSize \+ 2 \* kCallRetGuard, PROT_NONE' -and $fexSource -match 'mprotect\(stack, kCallRetSize, PROT_READ \| PROT_WRITE\)' -and
    $fexSource -match '(?s)if \(!t\.callret && !\(t\.callret = MapCallRetStack\(\)\)\) return false;\s*t\.fex = g_context->CreateThread') 'FEX: the call-return stack has a PROT_NONE guard page on each side and exists before the FEX thread'
Test-Case ($fexSource -match '(?s)uint64_t CallOutermost\(.*?state\.callret_sp = PushEmptyCallRet\(CallRetHome\(t\)\);.*?ExecuteThread.*?if \(NoteGuestStop\(t, rsp \+ 8\) && !t\.left_early && state\.callret_sp != CallRetHome\(t\)\)\s*g_callret_unbalanced' -and
    $fexSource -match '(?s)saved_callret_sp = state\.callret_sp;.*?HandleCallback\(t\.fex, entry\);.*?if \(state\.callret_sp != saved_callret_sp\) g_callret_unbalanced.*?state\.callret_sp = saved_callret_sp;') 'FEX: an outermost entry pushes the empty entry its final ret pops, nested entries are restored, imbalances are counted'
Test-Case ($fexSource -match '(?s)sig == SIGSEGV && InCallRetGuard\(t, reinterpret_cast<uintptr_t>\(info->si_addr\)\) &&\s*g_context->IsAddressInCodeBuffer\(t\.fex, pc\) && IsCallRetAccess\(\*reinterpret_cast<const uint32_t\*>\(pc\)\)\) \{\s*context->uc_mcontext\.regs\[kCallRetSpRegister\] = CallRetHome\(t\);\s*g_callret_recentred\.fetch_add' -and
    $fexSource.Contains('return (instruction & 0xfc000000u) == 0xa8000000u && ((instruction >> 5) & 31u) == kCallRetSpRegister;') -and
    $jniSource -match 'OnFault\(int sig, siginfo_t\* info, void\* context\) \{\s*if \(guest_cpu_signal\(sig, info, context\)\) return;') 'FEX: only a JIT LDP/STP through x25 into a guard page re-centres the call-return stack, before the fatal handler'
Test-Case ($fexSource -match '(?s)if \(t\.fex\) \{\s*g_context->DestroyThread\(t\.fex\);\s*g_contexts_destroyed\.fetch_add' -and $fexSource -match 'UnmapCallRetStack\(t\.callret\);' -and
    (Get-Content -LiteralPath (Join-Path $root 'src\guest_selftest.c') -Raw).Contains('test_host_entries(&r);')) 'FEX: thread contexts are counted and released once; the guest self-test checks balanced entries and per-thread release'
$probeSource = Get-Content -LiteralPath (Join-Path $root 'android\native\device_probe.c') -Raw
Test-Case ($probeSource -match '(?s)if \(f->page_size != 4096\) \{.*?FEXCore runs only on 4 KiB-page kernels.*?\+\+blockers;') '16 KiB pages: the device report lists the page size as a blocker'

# Launcher icon: the dragon head, from the preserved source, as adaptive, round and legacy icons in every density.
function Get-PngSize([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 24 -or [BitConverter]::ToString($bytes, 0, 8) -ne '89-50-4E-47-0D-0A-1A-0A') { return $null }
    @(([int]$bytes[18] * 256 + $bytes[19]), ([int]$bytes[22] * 256 + $bytes[23]))
}
$resDir = Join-Path $root 'android\app\src\main\res'
$iconSource = Join-Path $root 'android\app\branding\android-dragon-icon.png'
$iconSourceSize = if (Test-Path -LiteralPath $iconSource) { Get-PngSize $iconSource } else { $null }
Test-Case ($iconSourceSize -and $iconSourceSize[0] -eq 460 -and $iconSourceSize[1] -eq 460) 'Android icon: the 460x460 source image is kept under android\app\branding'
Test-Case (-not (Test-Path -LiteralPath (Join-Path $root 'android-dragon-icon.png'))) 'Android icon: no copy of the source image stays in the repository root'
$iconDensities = [ordered]@{ mdpi = 1.0; hdpi = 1.5; xhdpi = 2.0; xxhdpi = 3.0; xxxhdpi = 4.0 }
$iconBad = @()
foreach ($density in $iconDensities.Keys) {
    $scale = $iconDensities[$density]
    foreach ($entry in @(@('ic_launcher_foreground.png', 108), @('ic_launcher.png', 48), @('ic_launcher_round.png', 48))) {
        $path = Join-Path $resDir "mipmap-$density\$($entry[0])"
        $size = if (Test-Path -LiteralPath $path) { Get-PngSize $path } else { $null }
        $expected = [int]($entry[1] * $scale)
        if (-not $size -or $size[0] -ne $expected -or $size[1] -ne $expected) { $iconBad += "$density/$($entry[0])" }
    }
}
Test-Case ($iconBad.Count -eq 0) "Android icon: foreground (108 dp), legacy and round (48 dp) PNGs exist at every density with the right size $($iconBad -join ', ')"
foreach ($adaptiveName in 'ic_launcher.xml', 'ic_launcher_round.xml') {
    $adaptivePath = Join-Path $resDir "mipmap-anydpi-v26\$adaptiveName"
    $adaptiveText = if (Test-Path -LiteralPath $adaptivePath) { Get-Content -LiteralPath $adaptivePath -Raw } else { '' }
    Test-Case ($adaptiveText.Contains('<adaptive-icon') -and $adaptiveText.Contains('@color/ic_launcher_background') -and
        $adaptiveText.Contains('@mipmap/ic_launcher_foreground')) "Android icon: $adaptiveName is an adaptive icon with a background and a foreground"
}
$backgroundPath = Join-Path $resDir 'values\ic_launcher_background.xml'
Test-Case ((Test-Path -LiteralPath $backgroundPath) -and (Get-Content -LiteralPath $backgroundPath -Raw) -match 'name="ic_launcher_background">#[0-9A-Fa-f]{6}<') 'Android icon: the adaptive background color is defined'
Test-Case ($manifestText.Contains('android:icon="@mipmap/ic_launcher"') -and $manifestText.Contains('android:roundIcon="@mipmap/ic_launcher_round"')) 'Android icon: the manifest names the icon and the round icon'
$appGradle = Get-Content -LiteralPath (Join-Path $root 'android\app\build.gradle') -Raw
$iconBuildTypes = [regex]::Match($appGradle, '(?s)buildTypes\s*\{.*?\n    \}')
Test-Case ($iconBuildTypes.Success -and -not $iconBuildTypes.Value.Contains('icon') -and -not $appGradle.Contains('app_icon') -and -not $manifestText.Contains('@drawable/app_icon')) 'Android icon: debug and release use the same icon and the desktop icon is no longer copied in'
$desktopIcons = @('packaging\icons\app-icon.ico', 'packaging\icons\app-icon-256.png', 'packaging\icons\app-icon.svg', 'assets\launcher\header-art.png')
$desktopMissing = @($desktopIcons | Where-Object { -not (Test-Path -LiteralPath (Join-Path $root $_)) })
$desktopSame = @($desktopIcons | Where-Object { $_ -match '\.png$' -and (Test-Path -LiteralPath (Join-Path $root $_)) -and
    (Get-FileHash -LiteralPath (Join-Path $root $_)).Hash -eq (Get-FileHash -LiteralPath $iconSource).Hash })
Test-Case ($desktopMissing.Count -eq 0 -and $desktopSame.Count -eq 0) "Android icon: the desktop icons and launcher art are present and are not the Android icon $($desktopMissing -join ', ')"

# Project icons of the Online lists: the launcher's own embedding, the official artwork, nothing fetched.
$desktopLauncherCmake = Get-Content -LiteralPath (Join-Path $root 'launcher\CMakeLists.txt') -Raw
$openCrownIconPath = Join-Path $root 'assets\launcher\icons\opencrown.svg'
Test-Case ($android.Contains('dcp_android_embed(kPageIconFiles page_icons assets/launcher/icons/*.svg packaging/icons/app-icon.svg)') -and
    $desktopLauncherCmake.Contains('${PROJECT_SOURCE_DIR}/packaging/icons/app-icon.svg') -and (Test-Path -LiteralPath $openCrownIconPath) -and
    -not (Test-Path -LiteralPath (Join-Path $root ('assets\launcher\icons\client' + '-crown.svg'))) -and
    (Get-FileHash -LiteralPath $openCrownIconPath -Algorithm SHA256).Hash -eq 'BEE4189797715B9D92C16FDAF9D66FE7C4BF9D021003A3C1F574C6A7A2F82DEE') 'Android launcher: the project icons are the official artwork, embedded like the page icons and never fetched'

# libpng: the desktop's release, pinned, fetched, built and licensed with the video core.
$depsText = Get-Content -LiteralPath (Join-Path $root 'android\deps.txt') -Raw
$noticesText = Get-Content -LiteralPath (Join-Path $root 'android\THIRD_PARTY_NOTICES.md') -Raw
Test-Case ($depsText -match '(?m)^\.\./third_party/libpng\s+https://github\.com/pnggroup/libpng\.git\s+[0-9a-f]{40}\s*$' -and $depsText.Contains('libpng 1.6.58') -and $noticesText.Contains('| libpng 1.6.58 ')) 'libpng: pinned to a full commit of the desktop''s release and listed in the notices'
Test-Case ($android.Contains('target_link_libraries(dcp_android PRIVATE png_static)') -and $android.Contains('message(FATAL_ERROR "third_party/libpng is missing') -and
    (Get-Content -LiteralPath (Join-Path $root '.gitignore') -Raw).Contains('/third_party/libpng/')) 'libpng: built from the fetched tree, never silently skipped'
Test-Case ($packageSource.Contains("Join-Path `$root 'third_party\libpng\LICENSE'") -and $packageSource.Contains("'assets/licenses/libpng/LICENSE'") -and
    $gradleSource.Contains("build/android/notices/libpng")) 'libpng: its license is packaged and required with -Gpu'

# Character appearance: the desktop installers under FEX.
foreach ($installer in @('install_custom_appearance', 'install_character_overrides')) {
    Test-Case (@($entries | Where-Object { $_.Installer -eq $installer -and $_.Status -eq 'SHARED' }).Count -eq 1) "Android parity: $installer is shared"
}
$appearanceHooks = Get-Content -LiteralPath (Join-Path $root 'src\appearance_hooks.c') -Raw
Test-Case ($appearanceHooks.Contains('GUEST_CALL(const char *, weapon_names[weapon],') -and $pageNames -contains 'wizard_hood' -and $pageNames -contains 'appearance_runtime') 'Android parity: appearance hooks call the game through FEX and the appearance runtime is built'

# Game functions and game virtuals called from shared handlers are x86-64 code: under FEX a plain call is SIGILL
# (the appearance_unit_weapon crash). Every one of them goes through GUEST_CALL or guest_hook_call.
$guestCallSites = [ordered]@{
    'src\appearance_hooks.c'   = '\bgame_of\s*\('
    'src\hp_override_hooks.c'  = '\bgame_of\s*\('
    'src\early_story_online.c' = '\b(select|room_wish)\s*\('
    'src\network_hint.c'       = 'functions\.(create|text|hide|refresh)\s*\(|\)\)\s*\(\s*window\b'
    'src\system_type_hook.c'   = '\bset_text\s*\('
    'src\voice_hooks.c'        = '\bacquire\s*\('
    'src\comms_bridge.cpp'     = '\bg\.show\s*\('
}
$directGuestCalls = [System.Collections.Generic.List[string]]::new()
foreach ($site in $guestCallSites.GetEnumerator()) {
    $source = (Get-Content -LiteralPath (Join-Path $root $site.Key) -Raw) -replace '(?s)/\*.*?\*/|//[^\n]*', '' -replace 'GUEST_CALL\([^,]+,\s*', ''
    foreach ($match in [regex]::Matches($source, $site.Value)) { $directGuestCalls.Add("$($site.Key): $($match.Value)") }
}
Test-Case ($directGuestCalls.Count -eq 0) "Android parity: shared handlers call game functions through the guest-call adapter $($directGuestCalls -join '; ')"

# Shortcuts: the Comms Wheel and Exit Game from a gamepad and from the touch menu, through the desktop actions.
$touchMenu = Get-Content -LiteralPath (Join-Path $root 'android\app\src\main\java\io\github\dragonscrownpropc\TouchMenu.java') -Raw
$androidPadSource = Get-Content -LiteralPath (Join-Path $root 'android\native\runtime_pad_android.c') -Raw
Test-Case ($androidPadSource.Contains('dcpgpu_comms_wheel_step(&in, &wheel)') -and $androidPadSource.Contains('comms_session_send(wheel.send)') -and
    (Get-Content -LiteralPath (Join-Path $root 'src\dcp_comms.h') -Raw).Contains('in.open_request')) 'Android shortcuts: player 1''s pad steps the shared Comms Wheel'
Test-Case ($windowSource.Contains('dcp_exit_chord_update(&exit_chord,') -and $windowSource.Contains('DcpSettings::Get().controller_exit_shortcut') -and
    $windowSource.Contains('if (dcpgpu_request_close()) NoteExit(DCP_EXIT_EVENT_CONTROLLER_USED, held_ms);')) 'Android shortcuts: the controller exit chord is the desktop rule'
Test-Case ($touchMenu.Contains('"Comms Wheel') -and $touchMenu.Contains('"Exit Game"') -and $activitySource.Contains('NativeBridge.UI_KEY_COMMS_WHEEL') -and
    $activitySource.Contains('NativeBridge.UI_KEY_EXIT_GAME') -and $windowSource.Contains('runtime_pad_android_comms_open();')) 'Android shortcuts: the touch menu opens the Comms Wheel and exits the game'

# The save journal commits only after the save files are on disk, and the launcher recovers a stopped save first.
$savedataText = Get-Content -LiteralPath (Join-Path $root 'src\runtime_savedata.c') -Raw
Test-Case ($savedataText.Contains('#include "save_journal.h"') -and [regex]::IsMatch($savedataText, 'runtime_file_sync_saves\(\);\s*save_journal_clear\(slots\[slot\]\.meta\);') -and
    $launcherText.Contains('RecoverStoppedSaves(') -and (Get-Content -LiteralPath (Join-Path $root 'launcher\save_page_model.cpp') -Raw).Contains('save_journal_recover(')) 'Android saves: the journal commits after a sync and the launcher recovers through the same code'

# Video core capability identity: independent of diagnostic wording, present in stripped GPU ELF, absent in CPU-only.
$elfHeader = [byte[]](0x7f, 0x45, 0x4c, 0x46, 0x02, 0x01, 0x01, 0x00, 0x00, 0xff, 0xfe)
$gpuNative = $elfHeader + [Text.Encoding]::ASCII.GetBytes("renamed milestone: first game flip`0$($script:AndroidVideoCoreCapability)`020261207-231634-4c4915a1+local`0") + [byte[]](0x00, 0xaa)
$cpuNative = $elfHeader + [Text.Encoding]::ASCII.GetBytes("FEXCore JIT (ARM64)`0GPU milestone: first guest flip presented`020261207-231634-4c4915a1+local`0") + [byte[]](0x00, 0xbb)
$staleNative = $elfHeader + [Text.Encoding]::ASCII.GetBytes("$($script:AndroidVideoCoreCapability)`020261207-210155-4c4915a1+local`0")
$dexMatch = [Text.Encoding]::ASCII.GetBytes("dex`020261207-231634-4c4915a1+local`0")
$dexStale = [Text.Encoding]::ASCII.GetBytes("dex`020261207-210155-4c4915a1+local`0")

Test-Case ($null -eq (Test-VideoCorePackage -NativeBytes $gpuNative -GpuRequested $true)) 'video core capability: GPU-enabled stripped library accepted even when diagnostic text changed'
Test-Case ($null -eq (Test-VideoCorePackage -NativeBytes $cpuNative -GpuRequested $false)) 'video core capability: CPU-only library accepted in CPU-only mode'
Test-Case ($null -ne (Test-VideoCorePackage -NativeBytes $cpuNative -GpuRequested $true)) 'video core capability: CPU-only library rejected when -Gpu is requested (even with old milestone text)'
Test-Case ($null -ne (Test-VideoCorePackage -NativeBytes $gpuNative -GpuRequested $false)) 'video core capability: stale GPU library rejected when -Gpu is not requested'
Test-Case ($null -ne (Test-VideoCorePackage -NativeBytes $elfHeader -GpuRequested $true)) 'video core capability: missing identity rejected when -Gpu is requested'

$adrenoNative = [Text.Encoding]::ASCII.GetBytes("ELF`0adrenotools-libvulkan`0")
$hookEntries = $packaged + @("lib/$arm/libhook_impl.so", "lib/$arm/libmain_hook.so")
Test-Case ($null -eq (Test-AdrenotoolsPackage -NativeBytes $adrenoNative -Entries $hookEntries -Abi $arm -Expected $true)) 'libadrenotools: linked library with both hooks accepted'
Test-Case ($null -ne (Test-AdrenotoolsPackage -NativeBytes $adrenoNative -Entries ($packaged + @("lib/$arm/libhook_impl.so")) -Abi $arm -Expected $true)) 'libadrenotools: a missing hook is rejected'
Test-Case ($null -ne (Test-AdrenotoolsPackage -NativeBytes $cpuNative -Entries $hookEntries -Abi $arm -Expected $true)) 'libadrenotools: a library built without it is rejected'
Test-Case ($null -eq (Test-AdrenotoolsPackage -NativeBytes $cpuNative -Entries $packaged -Abi 'x86_64' -Expected $false)) 'libadrenotools: absent from a build that does not use it'
Test-Case ($null -ne (Test-AdrenotoolsPackage -NativeBytes $cpuNative -Entries $hookEntries -Abi $arm -Expected $false)) 'libadrenotools: stale hooks rejected when it is not used'

Test-Case ($null -eq (Test-PackageFingerprints -NativeBytes $gpuNative -DexBuffers @(,$dexMatch) -BuildFingerprint '20261207-231634-4c4915a1+local')) 'fingerprint check: matching Java and native fingerprints accepted'
Test-Case ($null -ne (Test-PackageFingerprints -NativeBytes $staleNative -DexBuffers @(,$dexMatch) -BuildFingerprint '20261207-231634-4c4915a1+local')) 'fingerprint check: stale native library rejected'
Test-Case ($null -ne (Test-PackageFingerprints -NativeBytes $gpuNative -DexBuffers @(,$dexStale) -BuildFingerprint '20261207-231634-4c4915a1+local')) 'fingerprint check: Java/native build fingerprint mismatch rejected'

$marked = { param([string]$Text) $elfHeader + [Text.Encoding]::ASCII.GetBytes($Text) }
Test-Case ($null -eq (Test-PortVersionMarker (& $marked "x`0DCP_PORT_VERSION=1.7.0`0y") '1.7.0' 'lib')) 'port version: the CMake version accepted'
Test-Case ($null -eq (Test-PortVersionMarker (& $marked "-DDCP_PORT_VERSION=`"1.6.0`"`0DCP_PORT_VERSION=1.7.0`0") '1.7.0' 'lib')) 'port version: a compile-line define in debug text is not the marker'
Test-Case ($null -ne (Test-PortVersionMarker (& $marked "DCP_PORT_VERSION=1.6.1`0") '1.7.0' 'lib')) 'port version: a stale version rejected'
foreach ($odd in @('7.1', '7.4', '5.8')) {
    Test-Case ($null -ne (Test-PortVersionMarker (& $marked "DCP_PORT_VERSION=$odd`0") '1.7.0' 'lib')) "port version: $odd rejected"
}
Test-Case ($null -ne (Test-PortVersionMarker (& $marked "DCP_PORT_VERSION=1.7.0`0DCP_PORT_VERSION=1.6.1`0") '1.7.0' 'lib')) 'port version: two versions in one binary rejected'
Test-Case ($null -ne (Test-PortVersionMarker $elfHeader '1.7.0' 'lib')) 'port version: a binary without the marker rejected'
$versionSource = Get-Content -LiteralPath (Join-Path $root 'src\net\online_version.cpp') -Raw
Test-Case ($versionSource.Contains('kPortVersionMarker[] = "DCP_PORT_VERSION=" DCP_PORT_VERSION;') -and
    $versionSource.Contains('const char* volatile marker = kPortVersionMarker;')) 'port version: hello reads the marker the packages check'
Test-Case ((Get-Content -LiteralPath (Join-Path $root 'tools\build-android.ps1') -Raw).Contains("Test-PortVersionMarker `$nativeBytes")) 'port version: checked on the packaged Android library'
Test-Case ((Get-Content -LiteralPath (Join-Path $root 'tools\package.ps1') -Raw).Contains("Test-PortVersionMarker ([IO.File]::ReadAllBytes((Join-Path `$stage 'dragons_crown_pro.exe')))")) 'port version: checked on the packaged Windows executable'
Test-Case ((Get-Content -LiteralPath (Join-Path $root 'tools\package-linux.sh') -Raw).Contains("grep -aoP 'DCP_PORT_VERSION=[0-9A-Za-z.+-]+(?=\x00)' `"`$appdir/usr/bin/dragons_crown_pro`"")) 'port version: checked on the packaged Linux executable'

$dcpgpuSource = Get-Content -LiteralPath (Join-Path $root 'gpu\shim\dcpgpu.cpp') -Raw
$jniSource = Get-Content -LiteralPath (Join-Path $root 'android\native\jni_bridge.cpp') -Raw
$runtimeStub = Get-Content -LiteralPath (Join-Path $root 'android\native\runtime_android.c') -Raw
Test-Case ($dcpgpuSource.Contains($script:AndroidVideoCoreCapability)) 'video core capability: defined in gpu/shim/dcpgpu.cpp'
Test-Case (-not $jniSource.Contains($script:AndroidVideoCoreCapability) -and -not $runtimeStub.Contains($script:AndroidVideoCoreCapability)) 'video core capability: absent from CPU-only Android sources'

# The bundled drivers: the real descriptors, then synthetic packages served from the scratch directory.
$driverPins = Read-DriverCatalog (Join-Path $root 'android\drivers')
$byId = @{}
foreach ($p in $driverPins) { $byId[$p.id] = $p }
$mandatory = @{
    'turnip'          = @('bundled', 'turnip', '34', '16384', 'a5f5b7b3e053eae38a5609d7ea2f8d98a89eec62fa2c0997e9084f4ebf696601', '1598dca8e9c1078927a366c48e58abd6994ac552bbf2e3726c3144740cfb0cd8')
    'turnip-legacy'   = @('legacy', 'turnip', '29', '16384', '82304941a888888f2795c61fb1162d5833b4a12a071db7fda88d18b2612c500c', '95b68b3c3b4002de7ce50a910cf2e40116434994e3dc7a63e5554a0f32788e2e')
    'turnip-faux123'  = @('extra', 'turnip', '30', '16384', 'b1c473f9ed922e3ceaa58f05ec242310bdf3dc759dbe0d210ffbcc2218157180', 'c82ca60b1f4e112bde8a0f933fbcc606fe9e028b3cd45df152b480d5781600e2')
    'panvk-faux123'   = @('extra', 'panvk', '29', '4096', '8f22191c20683d75e83bcd975a9263e1d24467a8ae8cc29df7d6b946ef425f1b', '31fdc15e5a8becd21e813bcd363eec4fcb50efc7f9df957149b696e72a6b15ba')
    'panvk-jimvulkan' = @('extra', 'panvk', '31', '16384', '7e97db4d79d81ec9461d1e0676b62a865561cb56e21c151693aa25ffbe749f1c', '80acd461bdf07f5fb99af5c7f516e272103340b6775c22dcd347a6d418c7ac0d')
    'panvk-kbase'     = @('extra', 'panvk', '29', '16384', '7e2e9987bbebefb06f52b2570e61e6208503d4d3a10a395b97aea9b6e1fad9e4', '62c2b3f98ca987d5ab50b6f01e2d2c1c5b3ee995fe93666aa5da9415f65c3348')
    'turnip-stable-v2' = @('extra', 'turnip', '34', '16384', '426846964f9b9c3f182b9298a805e85c1f062a590f622cf4ddc9b0b5934a581e', 'c2dc3ff00a1016bfc96e1513a7b0e21b92ea79d33fc8076b34e5fa70b0af8e9e')
}
Test-Case ((@($byId.Keys | Sort-Object) -join ',') -eq (@($mandatory.Keys | Sort-Object) -join ',')) 'driver catalog: exactly the seven mandatory drivers are bundled'
foreach ($id in $mandatory.Keys) {
    $p = $byId[$id]
    if (-not $p) { Test-Case $false "driver catalog: $id is bundled"; continue }
    $want = $mandatory[$id]
    Test-Case ($p.role -eq $want[0] -and $p.family -eq $want[1] -and $p['min-api'] -eq $want[2] -and $p['page-size'] -eq $want[3]) "driver catalog: $id role, family, minimum API and page size"
    Test-Case ($p.sha256 -eq $want[4] -and $p['library-sha256'] -eq $want[5]) "driver catalog: $id package and library SHA-256 are the audited ones"
    Test-Case ($p.url.StartsWith('https://github.com/') -and $p.url.EndsWith("/$($p.tag)/$($p.package)") -and $p['corresponding-source'].StartsWith('https://')) "driver catalog: $id is a pinned HTTPS release asset with its corresponding source"
    Test-Case (Test-Path -LiteralPath (Join-Path $root "android\licenses\drivers\$($p.license)") -PathType Leaf) "driver catalog: $id license notice present"
    Test-Case (($p.family -eq 'panvk' -or $id -eq 'turnip-stable-v2') -eq ($p.experimental -eq 'yes')) "driver catalog: $id is experimental exactly when it is PanVK or the community Turnip"
    Test-Case (-not @($p.Needs | Where-Object { $_ -match '^(libc\.so\.\d|ld-linux|libpthread|libkgsl|libadreno|libgsl)' }).Count) "driver catalog: $id needs only Bionic and platform libraries, no glibc or KGSL"
}
Test-Case ($byId['panvk-kbase'].package -match 'Android' -and $byId['panvk-kbase'].package -notmatch 'glibc|linux') 'driver catalog: PanVK Kbase is the Android/Bionic build'
Test-Case ($byId['turnip'].generations -eq '6 7' -and $byId['turnip-legacy'].generations -eq '6 7' -and $byId['turnip-faux123'].generations -eq '6 7 8' -and $byId['turnip-stable-v2'].generations -eq '6 7 8') 'driver catalog: Adreno generations of each Turnip'
Test-Case (-not @('turnip', 'turnip-legacy', 'turnip-faux123', 'turnip-stable-v2' | Where-Object { $byId[$_]['memory-modes'] -ne 'sysmem gmem' }).Count -and -not @($driverPins | Where-Object { $_.family -eq 'panvk' -and $_['memory-modes'] }).Count) 'driver catalog: the GPU memory modes are declared by every bundled Turnip and no PanVK'
$stable = $byId['turnip-stable-v2']
Test-Case ($stable.name -eq 'Stable Turnip v2' -and $stable.version -eq '26.2.3' -and $stable.author -eq 'whitebelyash' -and $stable.tag -eq 'stu_v2' -and $stable.package -ceq 'stable-turnip-V2.zip' -and $stable['mesa-commit'].StartsWith('fbc44a3bcc')) 'driver catalog: Stable Turnip v2 is the plain stu_v2 build, not the sync variant'
Test-Case ($stable['package-min-api'] -eq '28' -and $stable['sysmem-gpus'] -eq '710 720 722 830' -and $stable['experimental-gpus'] -eq '710 720 722 812' -and $stable['suggest-gpus'] -eq '830') 'driver catalog: Stable Turnip v2 keeps its real minimum API and its SYSMEM, experimental and suggested GPUs'
Test-Case (-not @($driverPins | Where-Object { $_.id -ne 'turnip-stable-v2' -and ($_['sysmem-gpus'] -or $_['suggest-gpus'] -or $_['package-min-api']) }).Count) 'driver catalog: no other driver is forced into SYSMEM or suggested'
Test-Case ($stable['auto-gpus'] -eq '830' -and $stable['min-api'] -eq '34' -and $stable.version -eq '26.2.3' -and $stable.sha256 -eq '426846964f9b9c3f182b9298a805e85c1f062a590f622cf4ddc9b0b5934a581e' -and $stable['library-sha256'] -eq 'c2dc3ff00a1016bfc96e1513a7b0e21b92ea79d33fc8076b34e5fa70b0af8e9e') 'driver catalog: Automatic loads Stable Turnip v2 on Adreno 830 only, from Android API 34, and its hashes are the verified ones'
Test-Case (-not @($driverPins | Where-Object { $_.id -ne 'turnip-stable-v2' -and $_['auto-gpus'] }).Count) 'driver catalog: no other driver is loaded by Automatic on a GPU model'
Test-Case (@($driverPins | Where-Object { $_.id -eq 'turnip-stable-v2' }).Count -eq 1 -and @($driverPins | Where-Object { $_['library-sha256'] -eq $stable['library-sha256'] -or $_.sha256 -eq $stable.sha256 }).Count -eq 1) 'driver catalog: Stable Turnip v2 is bundled once, not duplicated under another id'
Test-Case ($byId['panvk-faux123'].models -eq 'G57 G77 G610 G615 G710' -and $byId['panvk-kbase'].models -eq 'G72 G52 G57 G78 G710 G615 G715 G720 G925 G1-Ultra' -and $byId['panvk-jimvulkan'].models -eq 'G31 G51 G52 G71 G72 G76 G57 G68 G77 G78 G610 G615 G710 G715 G720 G925 G1-Ultra') 'driver catalog: Mali models each PanVK upstream declares'
Test-Case (-not $byId['panvk-faux123'].models.Contains('G715') -and $byId['panvk-faux123']['page-size'] -eq '4096') 'driver catalog: PanVK faux123 declares no G715 and needs 4 KiB pages'
$turnipPin = $byId['turnip']

$descriptors = Join-Path $Scratch 'descriptors'
New-Item -ItemType Directory -Path $descriptors | Out-Null
$validDescriptor = (Get-Content -LiteralPath (Join-Path $root 'android\drivers\panvk-kbase.txt') -Raw) -replace "`r", ''
function Test-DescriptorRejected([string]$Name, [string]$Text) {
    $file = Join-Path $descriptors "$Name.txt"
    [IO.File]::WriteAllText($file, $Text)
    try { $null = Read-DriverPin $file; return $false } catch { return $true }
}
Test-Case (-not (Test-DescriptorRejected 'panvk-kbase' $validDescriptor)) 'driver pin: a copy of a real descriptor is accepted'
Test-Case (Test-DescriptorRejected 'other-name' $validDescriptor) 'driver pin: the id must be the file name'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^role\s+extra', 'role bundled')) 'driver pin: Automatic never loads PanVK'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^sha256\s+\w+', 'sha256 ABC')) 'driver pin: a malformed SHA-256 is rejected'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^needs.*\n', '')) 'driver pin: the library dependencies are required'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^library\s+\S+', 'library ../libvulkan.so')) 'driver pin: the library is a plain file name'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^page-size\s+\d+', 'page-size 8192')) 'driver pin: only 4 KiB and 16 KiB pages'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^family\s+panvk', "family turnip")) 'driver pin: a Turnip descriptor needs generations'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^models.*\n', '')) 'driver pin: a PanVK descriptor needs its Mali models'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor -replace '(?m)^models\s+.*', 'models Mali-G57, G610')) 'driver pin: Mali models are plain G tokens'
Test-Case (Test-DescriptorRejected 'panvk-kbase' ($validDescriptor + "memory-modes sysmem`n")) 'driver pin: a PanVK driver takes no TU_DEBUG memory mode'
$stableDescriptor = (Get-Content -LiteralPath (Join-Path $root 'android\drivers\turnip-stable-v2.txt') -Raw) -replace "`r", ''
Test-Case (-not (Test-DescriptorRejected 'turnip-stable-v2' $stableDescriptor)) 'driver pin: the Stable Turnip v2 descriptor is accepted'
Test-Case (Test-DescriptorRejected 'turnip-stable-v2' ($stableDescriptor -replace '(?m)^package-min-api\s+\d+', 'package-min-api 35')) 'driver pin: the package minimum API cannot exceed the real one'
Test-Case (Test-DescriptorRejected 'turnip-stable-v2' ($stableDescriptor -replace '(?m)^memory-modes\s+.*', 'memory-modes sysmem all')) 'driver pin: only the sysmem and gmem memory modes'
Test-Case (Test-DescriptorRejected 'turnip-stable-v2' ($stableDescriptor -replace '(?m)^memory-modes\s+.*', 'memory-modes gmem')) 'driver pin: SYSMEM GPUs need the sysmem mode'
Test-Case (Test-DescriptorRejected 'turnip-stable-v2' ($stableDescriptor -replace '(?m)^sysmem-gpus\s+.*', 'sysmem-gpus A830')) 'driver pin: Adreno models are plain numbers'
$catalogDir = Join-Path $Scratch 'catalog'
New-Item -ItemType Directory -Path $catalogDir | Out-Null
foreach ($id in 'turnip', 'turnip-legacy') { Copy-Item -LiteralPath (Join-Path $root "android\drivers\$id.txt") -Destination $catalogDir }
Test-Case ((Read-DriverCatalog $catalogDir).Count -eq 2) 'driver catalog: Turnip and Turnip Legacy alone form a catalog'
Remove-Item -LiteralPath (Join-Path $catalogDir 'turnip-legacy.txt') -Force
$threw = $false
try { $null = Read-DriverCatalog $catalogDir } catch { $threw = $true }
Test-Case $threw 'driver catalog: a catalog without Turnip Legacy is rejected'
[IO.File]::WriteAllText((Join-Path $catalogDir 'turnip-legacy.txt'), ((Get-Content -LiteralPath (Join-Path $root 'android\drivers\turnip-legacy.txt') -Raw) -replace '(?m)^package\s+\S+', "package $($turnipPin.package)"))
$threw = $false
try { $null = Read-DriverCatalog $catalogDir } catch { $threw = $true }
Test-Case $threw 'driver catalog: the same package bundled twice is rejected'

function New-DriverElf([int]$Machine, [int]$Alignment) {
    $bytes = New-Object byte[] 256
    $bytes[0] = 0x7f; $bytes[1] = 0x45; $bytes[2] = 0x4c; $bytes[3] = 0x46; $bytes[4] = 2; $bytes[5] = 1
    $bytes[16] = 3; $bytes[18] = $Machine; $bytes[32] = 64; $bytes[54] = 56; $bytes[56] = 1; $bytes[64] = 1
    [BitConverter]::GetBytes([uint64]$Alignment).CopyTo($bytes, 64 + 48)
    return ,$bytes
}
Test-Case ($null -eq (Test-AndroidDriverElf (New-DriverElf 183 0x4000))) 'driver elf: 16 KiB-aligned AArch64 accepted'
Test-Case ($null -ne (Test-AndroidDriverElf (New-DriverElf 183 0x1000))) 'driver elf: 4 KiB alignment rejected for 16 KiB pages'
Test-Case ($null -eq (Test-AndroidDriverElf (New-DriverElf 183 0x1000) 0x1000)) 'driver elf: 4 KiB alignment accepted for a 4 KiB-page driver'
Test-Case ($null -ne (Test-AndroidDriverElf (New-DriverElf 62 0x4000))) 'driver elf: x86-64 rejected'

function New-AndroidNote([int]$Api) {
    $bytes = New-Object byte[] 96
    [BitConverter]::GetBytes([uint32]8).CopyTo($bytes, 40)
    [BitConverter]::GetBytes([uint32]84).CopyTo($bytes, 44)
    [BitConverter]::GetBytes([uint32]1).CopyTo($bytes, 48)
    [Text.Encoding]::ASCII.GetBytes("Android`0").CopyTo($bytes, 52)
    [BitConverter]::GetBytes([uint32]$Api).CopyTo($bytes, 60)
    return ,$bytes
}
Test-Case ((Get-AndroidNoteApi (New-AndroidNote 29)) -eq 29 -and (Get-AndroidNoteApi (New-AndroidNote 34)) -eq 34) 'driver note: the API level the library was compiled for'
Test-Case ((Get-AndroidNoteApi (New-Object byte[] 96)) -eq 0) 'driver note: a library without the note reports none'
$libPin = @{ library = 'libvulkan_panfrost.so'; 'min-api' = '29'; Needs = @('libc.so', 'libm.so', 'libdl.so') }
Test-Case ($null -eq (Test-DriverLibrary $libPin @('libc.so', 'libm.so') @('LIBC', 'LIBC_N', 'LIBC_P', 'LIBC_Q') 29)) 'driver library: Bionic symbols up to the declared API accepted'
Test-Case ($null -ne (Test-DriverLibrary $libPin @('libc.so') @('LIBC_R') 29)) 'driver library: LIBC_R (C11 threads, API 30) under a minimum of 29 rejected'
Test-Case ($null -ne (Test-DriverLibrary $libPin @('libc.so') @('LIBC') 33)) 'driver library: compiled for a newer API than declared rejected'
Test-Case ($null -ne (Test-DriverLibrary $libPin @('libc.so', 'libc.so.6') @('LIBC') 29)) 'driver library: an undeclared dependency (glibc) rejected'
Test-Case ($null -ne (Test-DriverLibrary $libPin @() @() 29)) 'driver library: no dependencies at all is not a driver'
Test-Case ($null -ne (Test-DriverLibrary $libPin @('libc.so') @('GLIBC_2.17') 29)) 'driver library: an unknown symbol version rejected'

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
function New-DriverZip([string]$Path, [hashtable]$Files) {
    $zip = [IO.Compression.ZipFile]::Open($Path, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($name in $Files.Keys) {
            $stream = $zip.CreateEntry($name).Open()
            try { $stream.Write([byte[]]$Files[$name], 0, $Files[$name].Length) } finally { $stream.Dispose() }
        }
    } finally { $zip.Dispose() }
}
$driver = New-DriverElf 183 0x4000
$meta = [Text.Encoding]::UTF8.GetBytes('{"name":"Turnip","libraryName":"vulkan.turnip.so","minApi":34}')
$published = Join-Path $Scratch 'published.zip'
New-DriverZip $published @{ 'meta.json' = $meta; 'vulkan.turnip.so' = $driver }
$pin = @{ id = 'turnip'; name = 'Mesa Turnip'; version = '26.3.1'; family = 'turnip'; package = 'turnip.zip'; library = 'vulkan.turnip.so'; 'min-api' = '34'; 'page-size' = '16384'
    license = 'turnip-LICENSE.txt'; 'library-sha256' = (Get-BytesSha256 $driver); sha256 = (Get-FileSha256 $published) }
Test-Case ($null -eq (Test-DriverPackage $published $pin)) 'driver package: matching archive accepted'
$other = $pin.Clone(); $other['library-sha256'] = '0' * 64
Test-Case ($null -ne (Test-DriverPackage $published $other)) 'driver package: wrong library hash rejected'
$other = $pin.Clone(); $other['min-api'] = '29'
Test-Case ($null -ne (Test-DriverPackage $published $other)) 'driver package: a descriptor minimum other than the package''s rejected'
$other = $pin.Clone(); $other['family'] = 'panvk'
Test-Case ($null -ne (Test-DriverPackage $published $other)) 'driver package: a package of another family than its descriptor rejected'
$other = $pin.Clone(); $other['min-api'] = '35'; $other['package-min-api'] = '34'
Test-Case ($null -eq (Test-DriverPackage $published $other)) 'driver package: a declared package minimum is compared with meta.json'
$other['package-min-api'] = '28'
Test-Case ($null -ne (Test-DriverPackage $published $other)) 'driver package: a package minimum other than meta.json''s rejected'
$nested = Join-Path $Scratch 'nested.zip'
New-DriverZip $nested @{ 'meta.json' = $meta; '../vulkan.turnip.so' = $driver }
Test-Case ($null -ne (Test-DriverPackage $nested $pin)) 'driver package: an entry outside the root rejected'
$extraLib = Join-Path $Scratch 'extra-library.zip'
New-DriverZip $extraLib @{ 'meta.json' = $meta; 'vulkan.turnip.so' = $driver; 'libunpinned.so' = $driver }
Test-Case ($null -ne (Test-DriverPackage $extraLib $pin)) 'driver package: a library the descriptor does not pin rejected'
$smallPage = Join-Path $Scratch 'small-page.zip'
$panvkElf = New-DriverElf 183 0x1000
$panvkMeta = [Text.Encoding]::UTF8.GetBytes('{"name":"PanVK","libraryName":"libvulkan_panfrost.so","minApi":29}')
New-DriverZip $smallPage @{ 'meta.json' = $panvkMeta; 'libvulkan_panfrost.so' = $panvkElf }
$panvkPin = @{ id = 'panvk-faux123'; name = 'PanVK faux123'; version = '2.0.0'; family = 'panvk'; package = 'p.zip'; library = 'libvulkan_panfrost.so'; 'min-api' = '29'; 'page-size' = '4096'
    license = 'panvk-faux123-LICENSE.txt'; 'library-sha256' = (Get-BytesSha256 $panvkElf); sha256 = (Get-FileSha256 $smallPage) }
Test-Case ($null -eq (Test-DriverPackage $smallPage $panvkPin)) 'driver package: a 4 KiB-page PanVK declared as such accepted'
$other = $panvkPin.Clone(); $other['page-size'] = '16384'
Test-Case ($null -ne (Test-DriverPackage $smallPage $other)) 'driver package: a 4 KiB-page library declared for 16 KiB pages rejected'

$url = ([Uri]$published).AbsoluteUri
$cached = Join-Path $Scratch 'cached.zip'
$null = Get-PinnedDownload $url $pin.sha256 $cached 'test driver'
Test-Case (Test-Sha256 $cached $pin.sha256) 'driver download: fetched automatically and verified'
$null = Get-PinnedDownload 'file:///nonexistent/turnip.zip' $pin.sha256 $cached 'test driver'
Test-Case (Test-Sha256 $cached $pin.sha256) 'driver download: a verified cache needs no network'
$rejected = Join-Path $Scratch 'rejected.zip'
$failure = ''
try { $null = Get-PinnedDownload $url ('0' * 64) $rejected 'test driver' } catch { $failure = $_.Exception.Message }
Test-Case ($failure -match 'does not match its pinned SHA-256' -and -not (Test-Path -LiteralPath $rejected) -and -not (Test-Path -LiteralPath "$rejected.part")) 'driver download: a wrong hash stops the build and keeps nothing'

$assetPins = @($pin, $panvkPin)
$assetSha = @{ 'turnip' = $pin.sha256; 'panvk-faux123' = $panvkPin.sha256 }
$driverEntries = @('assets/drivers/turnip/driver.txt', 'assets/drivers/turnip/turnip.zip', 'assets/licenses/drivers/turnip-LICENSE.txt',
    'assets/drivers/panvk-faux123/driver.txt', 'assets/drivers/panvk-faux123/p.zip', 'assets/licenses/drivers/panvk-faux123-LICENSE.txt')
Test-Case ($null -eq (Test-DriverAssets -Entries $driverEntries -PackageSha256 $assetSha -Pins $assetPins -Expected $true)) 'driver assets: every bundled package accepted'
Test-Case ($null -ne (Test-DriverAssets -Entries ($driverEntries | Where-Object { $_ -notlike '*panvk-faux123-LICENSE*' }) -PackageSha256 $assetSha -Pins $assetPins -Expected $true)) 'driver assets: a missing license notice rejected'
Test-Case ($null -ne (Test-DriverAssets -Entries ($driverEntries | Where-Object { $_ -ne 'assets/drivers/panvk-faux123/p.zip' }) -PackageSha256 $assetSha -Pins $assetPins -Expected $true)) 'driver assets: a mandatory driver missing from the APK rejected'
$wrongSha = $assetSha.Clone(); $wrongSha['panvk-faux123'] = '0' * 64
Test-Case ($null -ne (Test-DriverAssets -Entries $driverEntries -PackageSha256 $wrongSha -Pins $assetPins -Expected $true)) 'driver assets: a wrong packaged hash rejected'
Test-Case ($null -ne (Test-DriverAssets -Entries ($driverEntries + 'assets/turnip/turnip.zip') -PackageSha256 $assetSha -Pins $assetPins -Expected $true)) 'driver assets: the 2.0.0 Turnip asset layout is stale'
Test-Case ($null -ne (Test-DriverAssets -Entries ($driverEntries + 'assets/drivers/panvk-faux123/copy.zip') -PackageSha256 $assetSha -Pins $assetPins -Expected $true)) 'driver assets: a duplicate driver binary rejected'
Test-Case ($null -eq (Test-DriverAssets -Entries $packaged -PackageSha256 @{} -Pins @() -Expected $false)) 'driver assets: a CPU-only APK holds no driver'
Test-Case ($null -ne (Test-DriverAssets -Entries $driverEntries -PackageSha256 @{} -Pins @() -Expected $false)) 'driver assets: a stale driver in a CPU-only APK rejected'

Test-Case ($packageSource.Contains("Read-DriverCatalog (Join-Path `$root 'android\drivers')") -and $packageSource.Contains('Test-DriverPackage') -and
    $packageSource.Contains('Test-DriverLibrary') -and $packageSource.Contains('Test-DriverAssets')) 'driver build: every descriptor is downloaded, validated and checked in the APK'
Test-Case ($gradleSource.Contains("prop('dcp.driverAssets'") -and $gradleSource.Contains('licenses/drivers')) 'driver build: Gradle packages the staged drivers and their licenses'

$msys = Join-Path $Scratch 'msys64'
$msysBin = Join-Path $msys 'usr\bin'
New-Item -ItemType Directory -Path $msysBin | Out-Null
$allPackages = @($script:OpensslMsysPackages.Keys)
Test-Case ((@(Get-MissingMsysPackages $msys) -join ',') -eq ($allPackages -join ',')) 'msys2: every package of an empty installation is reported at once'
Test-Case ((@(Get-MissingMsysPackages '') -join ',') -eq ($allPackages -join ',')) 'msys2: no MSYS2 root means every package'
foreach ($tool in @($script:OpensslMsysPackages.Values | ForEach-Object { $_ })) { Set-Content -LiteralPath (Join-Path $msysBin "$tool.exe") -Value '' -NoNewline }
Test-Case (@(Get-MissingMsysPackages $msys).Count -eq 0) 'msys2: a complete installation needs nothing'
foreach ($case in @(@('head', 'coreutils'), @('make', 'make'), @('perl', 'perl'))) {
    $file = Join-Path $msysBin "$($case[0]).exe"
    Remove-Item -LiteralPath $file -Force
    Test-Case ((@(Get-MissingMsysPackages $msys) -join ',') -eq $case[1]) "msys2: a missing $($case[0]) installs only $($case[1])"
    New-Item -ItemType Directory -Path $file | Out-Null
    Test-Case ((@(Get-MissingMsysPackages $msys) -join ',') -eq $case[1]) "msys2: a directory is not the tool $($case[0])"
    Remove-Item -LiteralPath $file -Force
    Set-Content -LiteralPath $file -Value '' -NoNewline
}

$opensslScript = Join-Path $script:RepoRoot 'tools\build-openssl-android.sh'
$required = [regex]::Match((Get-Content -LiteralPath $opensslScript -Raw), '(?s)\nrequired=\(([^)]*)\)').Groups[1].Value -split '\s+' | Where-Object { $_ }
$provided = @($script:OpensslMsysPackages.Values | ForEach-Object { $_ }) | Where-Object { $_ -ne 'cygpath' }
Test-Case ((@($required | Sort-Object) -join ',') -eq (@($provided | Sort-Object) -join ',')) 'msys2: every tool the build script requires has a package, and no other'

$tree = Join-Path $Scratch 'openssl-tree'
New-Item -ItemType Directory -Path $tree | Out-Null
$inputs = @('ndk=1', 'openssl=abc', 'api=30')
Test-Case (-not (Test-OpensslCurrent $tree $inputs)) 'openssl cache: an empty tree is built'
Set-Content -LiteralPath (Join-Path $tree 'libcrypto.a') -Value 'a'
Set-Content -LiteralPath (Join-Path $tree 'libssl.a') -Value 'a'
Test-Case (-not (Test-OpensslCurrent $tree $inputs)) 'openssl cache: a library without its stamp is built again'
[IO.File]::WriteAllText((Join-Path $tree 'dcp-openssl-build.txt'), ($inputs -join "`n"))
Test-Case (Test-OpensslCurrent $tree $inputs) 'openssl cache: the same inputs reuse libcrypto.a and libssl.a'
Remove-Item -LiteralPath (Join-Path $tree 'libssl.a')
Test-Case (-not (Test-OpensslCurrent $tree $inputs)) 'openssl cache: a tree built before libssl.a is built again'
Set-Content -LiteralPath (Join-Path $tree 'libssl.a') -Value 'a'
Test-Case ((@($script:OpensslLibraries) -join ',') -eq 'libcrypto.a,libssl.a') 'openssl cache: both static libraries are required'
$opensslText = Get-Content -LiteralPath $opensslScript -Raw
Test-Case ($opensslText -match '(?m)^make -j"\$jobs" CC="\$cc" libcrypto\.a libssl\.a$') 'openssl build: the script makes libcrypto.a and libssl.a'
Test-Case ($opensslText -match 'for library in libcrypto\.a libssl\.a; do \[ -f "\$library" \] \|\| die') 'openssl build: the script fails when either library is missing'
Test-Case ($opensslText -notmatch '\bno-(ssl|tls|sock)\b') 'openssl build: TLS and sockets stay enabled'
Test-Case ($opensslText -notmatch 'Configure[^\n]*-D__ANDROID_API__' -and $opensslText.Contains("grep -q '__ANDROID_API__' Makefile")) 'openssl build: the API level is the compiler target only, never a -D that redefines the NDK macro'
$nativeCmake = Get-Content -LiteralPath (Join-Path $script:RepoRoot 'android\native\CMakeLists.txt') -Raw
Test-Case ($nativeCmake -match 'IMPORTED_LOCATION "\$\{DCP_OPENSSL_DIR\}/libssl\.a"') 'openssl build: the native library imports libssl.a'
Test-Case (-not (Test-OpensslCurrent $tree @('ndk=2', 'openssl=abc', 'api=30'))) 'openssl cache: another NDK rebuilds'

# -Check against an MSYS2 root that only has pacman.exe: it reports, installs nothing and writes nothing there.
$bare = Join-Path $Scratch 'bare-msys'
New-Item -ItemType Directory -Path (Join-Path $bare 'usr\bin') | Out-Null
Set-Content -LiteralPath (Join-Path $bare 'usr\bin\pacman.exe') -Value '' -NoNewline
$savedRoot = $env:MSYS2_ROOT
try {
    $env:MSYS2_ROOT = $bare
    $shell = (Get-Process -Id $PID).Path
    $report = @(& $shell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File (Join-Path $script:RepoRoot 'tools\build-android.ps1') -Check 2>&1 | ForEach-Object { "$_" })
    $reportCode = $LASTEXITCODE
} finally {
    if ($null -eq $savedRoot) { Remove-Item env:MSYS2_ROOT -ErrorAction SilentlyContinue } else { $env:MSYS2_ROOT = $savedRoot }
}
Test-Case ($reportCode -eq 1 -and ($report -join "`n") -match 'MSYS2 .*coreutils.*installed by the build') '-Check: missing MSYS2 packages are reported and fail'
Test-Case (($report -join "`n") -notmatch 'installing|Build log:' -and @(Get-ChildItem -LiteralPath $bare -Recurse -Force).Count -eq 3) '-Check: nothing installed, logged or written'

# The build's own shell invocation in preflight mode (no compilation).
$realMsys = Get-Msys2Root
$sdk = Get-AndroidSdk
$ndkVersion = (Get-Content -LiteralPath (Join-Path $script:RepoRoot 'android\gradle.properties') | Where-Object { $_ -match '^dcp\.ndkVersion=' }) -replace '^.*=', ''
$ndk = if ($sdk) { Join-Path $sdk "ndk\$ndkVersion" } else { '' }
if (-not $realMsys -or -not $ndk -or -not (Test-Path -LiteralPath $ndk) -or @(Get-MissingMsysPackages $realMsys).Count) {
    Write-Output 'SKIP  shell preflight: MSYS2 with the OpenSSL packages and the pinned NDK are needed'
} else {
    $saved = @{ PATH = $env:PATH; CC = $env:CC; MSYSTEM = $env:MSYSTEM; CHERE_INVOKING = $env:CHERE_INVOKING }
    try {
        $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
        $env:CC = 'gcc'
        $preflight = @('--preflight', ($ndk -replace '\\', '/'), 'android-arm64', '30')
        $ErrorActionPreference = 'Continue'
        $old = @(& (Join-Path $realMsys 'usr\bin\bash.exe') --noprofile --norc ($opensslScript -replace '\\', '/') @preflight 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $oldCode = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        $new = @(Invoke-MsysScript $realMsys $opensslScript $preflight 6>&1 | ForEach-Object { "$_" })
        $text = $new -join "`n"
        $pathAfter = $env:PATH
    } finally {
        $ErrorActionPreference = 'Stop'
        foreach ($name in $saved.Keys) {
            if ($null -eq $saved[$name]) { Remove-Item "env:$name" -ErrorAction SilentlyContinue } else { Set-Item "env:$name" $saved[$name] }
        }
    }
    Test-Case ($oldCode -ne 0 -and $old -match 'head \(not found\)' -and $old -match 'perl \(not found\)' -and $old -match 'make \(not found\)') 'preflight: a shell without usr/bin on PATH reports every missing tool at once'
    Test-Case ($new[-1] -eq '0' -and $text -match 'preflight: passed') 'preflight: the build invocation works with only System32 on the Windows PATH'
    Test-Case ($text -match 'preflight: PATH=/usr/local/bin:/usr/bin:') 'preflight: the login shell puts /usr/bin first'
    Test-Case ($pathAfter -eq "$env:SystemRoot\System32;$env:SystemRoot") 'preflight: the Windows process PATH is not changed'
    Test-Case ($text -match 'preflight: compiler \S+/toolchains/llvm/prebuilt/[^/ ]+/bin/clang --target=aarch64-linux-android30;') 'preflight: the NDK clang is used even with CC=gcc'
}

function New-VersionFile([string]$Name, [string]$Patch, [string]$PreRelease = '') {
    $path = Join-Path $Scratch $Name
    [IO.File]::WriteAllText($path, "MAJOR=3`nMINOR=5`nPATCH=$Patch`nPRE_RELEASE_TAG=$PreRelease`nBUILD_METADATA=`nRELEASE_DATE=`"1 Jan 2026`"`nSHLIB_VERSION=3`n")
    return $path
}
Test-Case ($null -eq (Test-OpensslVersion (New-VersionFile 'VERSION-ok.dat' '7') '3.5.7')) 'openssl: the pinned release is accepted'
Test-Case ($null -ne (Test-OpensslVersion (New-VersionFile 'VERSION-old.dat' '6') '3.5.7')) 'openssl: another release is rejected'
Test-Case ($null -ne (Test-OpensslVersion (New-VersionFile 'VERSION-pre.dat' '7' 'alpha1') '3.5.7')) 'openssl: a pre-release is rejected'
Test-Case ($null -ne (Test-OpensslVersion (Join-Path $Scratch 'absent.dat') '3.5.7')) 'openssl: a tree without VERSION.dat is rejected'

# The C sources of each package configuration through the NDK's own compiler: nothing is written and nothing is linked.
$ndkClang = if ($ndk) { Get-ChildItem -Path (Join-Path $ndk 'toolchains\llvm\prebuilt\*\bin\clang.exe') -ErrorAction SilentlyContinue | Select-Object -First 1 }
function Get-SyntaxArguments([string]$Target, [bool]$Gpu) {
    $fonts = (Join-Path $root 'third_party\fonts') -replace '\\', '/'
    @("--target=$Target-linux-android30", '-std=gnu11', '-fsyntax-only', '-fPIC', '-Wall', '-Wextra', '-DANDROID', '-DDCP_NO_SDL=1', '-DDCP_AUDIO_AAUDIO=1',
        "-DDCP_NOTO_SANS_PATH=`"$fonts/NotoSans-Regular.ttf`"", "-DDCP_NOTO_SANS_TC_PATH=`"$fonts/NotoSansTC-Regular.otf`"", "-DDCP_NOTO_SANS_KR_PATH=`"$fonts/NotoSansKR-Regular.otf`"") +
    @($(if ($Gpu) { '-DDCP_ANDROID_GPU=1' })) + @(@('third_party\freetype\include', 'third_party\trg-launcher\include') + $script:NativeIncludes |
        ForEach-Object { if ([IO.Path]::IsPathRooted($_)) { "-I$_" } else { "-I$(Join-Path $root $_)" } })
}
if (-not $ndkClang -or -not (Test-Path -LiteralPath (Join-Path $root 'third_party\freetype\include\ft2build.h'))) {
    Write-Output 'SKIP  C sources per configuration: the pinned NDK and third_party\freetype are needed'
} else {
    $variantSources = @($cSources | Where-Object { $_ -like 'android/*' -or (Get-Content -LiteralPath (Join-Path $root $_) -Raw) -match 'DCP_ANDROID_GPU|__x86_64__|__aarch64__' })
    foreach ($variant in @(@{ Name = 'ARM64 without the video core'; Target = 'aarch64'; Gpu = $false; Sources = $cSources },
            @{ Name = 'ARM64 with the video core'; Target = 'aarch64'; Gpu = $true; Sources = $variantSources },
            @{ Name = 'x86_64 without the video core'; Target = 'x86_64'; Gpu = $false; Sources = $variantSources })) {
        $files = @($variant.Sources | ForEach-Object { Join-Path $root $_ })
        $run = Invoke-BoundedProcess $ndkClang.FullName (@(Get-SyntaxArguments $variant.Target $variant.Gpu) + $files) 120
        $told = @($run.Lines | Where-Object { $_ -match '(warning|error):' } | Select-Object -First 5)
        Test-Case (-not $run.TimedOut -and $run.ExitCode -eq 0 -and $told.Count -eq 0) "Android C sources, $($variant.Name): $($files.Count) compile without a warning $($told -join '; ')"
    }
}

# The identity must survive optimization, gc-sections and strip: a small fixture built like the release library.
Test-Case ($dcpgpuSource -match 'dcpgpu_init\(const DcpGpuConfig\* config\) \{\s*std::printf\("GPU: %s\\n", kVideoCoreCapabilityIdentity\);' -and $dcpgpuSource -notmatch 'identity_anchor') 'video core capability: dcpgpu_init uses the identity, no write-only anchor the optimizer can drop'
$fixtureClang = if ($ndk) { Get-ChildItem -Path (Join-Path $ndk 'toolchains\llvm\prebuilt\*\bin\clang++.exe') -ErrorAction SilentlyContinue | Select-Object -First 1 }
if (-not $fixtureClang) {
    Write-Output 'SKIP  video core capability fixture: the pinned NDK is needed'
} else {
    $fixtureSource = Join-Path $PSScriptRoot 'fixtures\video_core_identity.cpp'
    function Build-IdentityFixture([string]$Name, [string[]]$Extra) {
        $output = Join-Path $Scratch "$Name.so"
        $arguments = @('--target=aarch64-linux-android30', '-O2', '-ffunction-sections', '-fdata-sections', '-fvisibility=hidden',
            '-shared', '-fuse-ld=lld', '-Wl,--gc-sections,--exclude-libs,ALL', '-s', "-DFIXTURE_IDENTITY=`"$($script:AndroidVideoCoreCapability)`"") + $Extra + @($fixtureSource, '-o', $output)
        $run = Invoke-BoundedProcess $fixtureClang.FullName $arguments 120
        if ($run.TimedOut -or $run.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $output)) { return $null }
        return [IO.File]::ReadAllBytes($output)
    }
    $kept = Build-IdentityFixture 'identity-used' @()
    $dropped = Build-IdentityFixture 'identity-write-only' @('-DFIXTURE_WRITE_ONLY_ANCHOR')
    Test-Case ($null -ne $kept -and $null -eq (Test-VideoCorePackage -NativeBytes $kept -GpuRequested $true)) 'video core capability fixture: kept by an optimized, gc-sections, stripped library'
    Test-Case ($null -ne $dropped -and $null -ne (Test-VideoCorePackage -NativeBytes $dropped -GpuRequested $true)) 'video core capability fixture: a write-only anchor is dropped and the package check rejects the library'
}

# ANDROID-MALI-COMPATIBILITY-A9E4C7: a GPU assertion before the first frame (Realme 10, Kbase swapchain, EXIT_SELF 23)
# blocks the loaded package; a kill from outside alone does not; a first frame is not a confirmed picture.
$assertSource = Get-Content -Raw -LiteralPath (Join-Path $root 'gpu\shim\common\assert.cpp')
$fatalAt = $assertSource.IndexOf('dcp_vulkan_driver_fatal_stop("GPU library assertion failed", counts.shown);')
$drainAt = $assertSource.IndexOf('dcp_log_block("");')
$exitAt = $assertSource.IndexOf('std::_Exit(23);')
Test-Case ($fatalAt -gt 0 -and $assertSource.IndexOf('dcpgpu_present_counts(&counts);') -lt $fatalAt -and $fatalAt -lt $drainAt -and $drainAt -lt $exitAt) 'fatal GPU stop: the start record is written with the presented frame count before the log drains and the process ends'
$nativeDriverText = Get-Content -Raw -LiteralPath (Join-Path $root 'android\native\vulkan_driver.cpp')
$fatalHook = [regex]::Match($nativeDriverText, '(?s)extern "C" void dcp_vulkan_driver_fatal_stop\(.*?\n\}').Value
Test-Case ($fatalHook.Contains('std::try_to_lock') -and $fatalHook.Contains('frames_shown > 0') -and $fatalHook.Contains('s.choice.Custom()') -and $fatalHook.Contains('WriteAttempt(s, "fatal", Text(what));')) 'fatal GPU stop: only a loaded package before any presented frame becomes stage=fatal, without waiting for the driver lock'
$healthSource = Get-Content -Raw -LiteralPath (Join-Path $java 'DriverHealth.java')
Test-Case ($healthSource -match 'case "fatal":\s*return what \+ " stopped the game with a fatal GPU error before the first frame' -and $healthSource.Contains('killedOnly(attempt, ending)')) 'fatal GPU stop: DriverHealth blocks stage=fatal and ignores a kill without a driver sign'
$launcherJava = Get-Content -Raw -LiteralPath (Join-Path $java 'LauncherActivity.java')
Test-Case ([regex]::Matches($launcherJava, 'SessionOutcome\.killed\(exit\)').Count -eq 2) 'driver recovery: both outcome paths tell a kill from outside apart'
Test-Case ($healthSource.Contains('"last_presented\t"') -and -not $healthSource.Contains('append("last_good')) 'driver health: the record names a presented frame, not a good picture'
Test-Case ($driverStore.Contains('AUTO.equals(selected.request) ? DriverRecommendation.find(') -and $driverStore.Contains('custom, extra, recommendation, selected.memory)')) 'device recommendation: only Automatic passes one to the native policy'
$jniDriver = [regex]::Match($jniSource, '(?s)NativeBridge_nativeVulkanDriver\(.*?\n\}').Value
Test-Case ($jniDriver.Contains('jstring recommendation') -and $jniDriver.Contains('recommended.c_str(), memory.c_str()}')) 'device recommendation: the JNI selection carries it'
$turnipLoad = [regex]::Match($nativeDriverText, '(?s)void\* LoadPackage\(State& s\) \{.*?\n\}').Value
$loadHeader = Get-Content -Raw -LiteralPath (Join-Path $root 'android\native\vulkan_driver_load.h')
Test-Case ([regex]::Matches($turnipLoad, 'adrenotools_open_libvulkan\(').Count -eq 1 -and $turnipLoad.Contains('LoadWithMemoryMode<void*>(environment, s.memory.mode, announce, open, verify)') -and $turnipLoad.IndexOf('const auto open') -lt $turnipLoad.IndexOf('adrenotools_open_libvulkan(') -and $turnipLoad.IndexOf('adrenotools_open_libvulkan(') -lt $turnipLoad.IndexOf('LoadWithMemoryMode<void*>('))  'GPU memory mode: the package library opens only inside the load sequence that sets TU_DEBUG first (the order itself is driven by dcp-android-host-model-tests)'
Test-Case (-not $nativeDriverText.Contains('setenv("TU_DEBUG"') -and [regex]::Matches($nativeDriverText, 'setenv\(name, value\.c_str\(\), 1\)').Count -eq 1 -and -not $loadHeader.Contains('setenv') -and -not $loadHeader.Contains('getenv')) 'GPU memory mode: the load sequence reaches the environment only through the Environment interface a test can replace'

Test-Case ($driverStore.Contains('String autoGpus = pin == null ? "" : pin.autoGpus;') -and [regex]::Matches($driverStore, 'experimentalGpus, autoGpus\}').Count -eq 2 -and $driverStore.Contains('NativeBridge.nativeAdrenoModel(root.getAbsolutePath())), pins)')) 'Adreno auto selection: the driver fields carry auto-gpus and the native Adreno model reaches the recommendation'
Test-Case ($jniSource.Contains('static constexpr jsize kFields = 16;') -and $jniSource.Contains('f[14].c_str(), f[15].c_str()}') -and $jniSource.Contains('NativeBridge_nativeAdrenoModel(JNIEnv* env, jclass,') -and (Get-Content -Raw -LiteralPath (Join-Path $java 'NativeBridge.java')).Contains('static native int nativeAdrenoModel(String healthDir);')) 'Adreno auto selection: the JNI bridge has 16 package fields and the Adreno model query'
$driverHeader = Get-Content -Raw -LiteralPath (Join-Path $root 'android\native\vulkan_driver.h')
Test-Case ($driverHeader.Contains('const char *auto_gpus;') -and $driverHeader.Contains('int dcp_vulkan_driver_adreno_model(const char *health_dir);') -and $nativeDriverText.Contains('package.auto_gpus = Text(in.auto_gpus);') -and $nativeDriverText.Contains('extern "C" int dcp_vulkan_driver_adreno_model(const char* health_dir)')) 'Adreno auto selection: the native package carries auto-gpus and exports the Adreno model query'
$bootSource = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '..\..\android\native\game_boot.c')
Test-Case ($bootSource -match 'const DcpGpuConfig config = \{[^;]*features, 0\};') 'the Android video core config sets every field (headless is 0: a window and a real renderer), no -Wmissing-field-initializers'
$shellPath = (Get-Process -Id $PID).Path
$quick = Invoke-BoundedProcess $shellPath @('-NoProfile', '-NonInteractive', '-Command', '"on stdout"; [Console]::Error.WriteLine("on stderr"); exit 3') 60
Test-Case (-not $quick.TimedOut -and $quick.ExitCode -eq 3 -and ($quick.Lines -contains 'on stdout') -and ($quick.Lines -contains 'on stderr')) 'a bounded program that ends returns its exit code and both output streams'
$slow = Invoke-BoundedProcess $shellPath @('-NoProfile', '-NonInteractive', '-Command', 'Start-Sleep -Seconds 120') 2
Test-Case ($slow.TimedOut -and $null -eq $slow.ExitCode -and $slow.Seconds -lt 30) 'a bounded program that does not end is reported as timed out within its limit'
Test-Case ($null -eq (Get-Process -Id $slow.ProcessId -ErrorAction SilentlyContinue)) 'and the process that timed out is stopped'
$probeText = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '..\..\tools\build-android.ps1')
Test-Case ($probeText.Contains('Invoke-BoundedProcess $clang') -and $probeText.Contains('$FexProbeTimeoutSeconds = 180')) 'the FEX toolchain probes run under the finite limit'
Test-Case ($probeText.Contains("'vulkan-memory-allocator\LICENSE.txt'") -and $probeText.Contains("'VulkanMemoryAllocator\LICENSE'")) 'toolchain licenses: both MSYS2 VulkanMemoryAllocator folders are accepted'

# Each argument reaches the program as written: empty, spaces, quotes, backslashes and shell characters.
$echoScript = Join-Path $Scratch 'echo arguments (1).ps1'
Set-Content -LiteralPath $echoScript -Value '$args | ForEach-Object { "<$_>" }'
$sent = @('plain', '', 'with space', 'say "hi"', 'ends\', 'ends with space\', 'back\"quote', 'C:\dir (x)\[1] & ^ % ; $env ''q''.txt', "tab`there")
$echo = Invoke-BoundedProcess $shellPath (@('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $echoScript) + $sent) 60
$expected = @($sent | ForEach-Object { "<$_>" })
Test-Case ($echo.ExitCode -eq 0 -and ($echo.Lines -join "`n") -ceq ($expected -join "`n")) "bounded process: every argument arrives as written ($($echo.Lines -join ' '))"

# The tree of the timed out program is stopped, and nothing else.
function Start-Sleeper([int]$Seconds) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $shellPath
    $info.Arguments = "-NoProfile -NonInteractive -Command Start-Sleep -Seconds $Seconds"
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    [Diagnostics.Process]::Start($info)
}
$childIdFile = Join-Path $Scratch 'child.id'
$startChild = "`$c = Start-Process -FilePath '$shellPath' -ArgumentList '-NoProfile', '-NonInteractive', '-Command', 'Start-Sleep -Seconds 40' -NoNewWindow -PassThru; Set-Content -LiteralPath '$childIdFile' -Value `$c.Id"
function Get-ChildOfTest {
    if (Test-Path -LiteralPath $childIdFile) { Get-Process -Id ([int](Get-Content -LiteralPath $childIdFile)) -ErrorAction SilentlyContinue }
}
$bystander = Start-Sleeper 60
try {
    $tree = Invoke-BoundedProcess $shellPath @('-NoProfile', '-NonInteractive', '-Command', "$startChild; Start-Sleep -Seconds 40") 12
    Start-Sleep -Milliseconds 500
    Test-Case ($tree.TimedOut -and (Test-Path -LiteralPath $childIdFile) -and $null -eq (Get-ChildOfTest)) 'bounded process: a timeout stops what the program started'
    Test-Case (-not $bystander.HasExited) 'bounded process: an unrelated process is left running'

    Remove-Item -LiteralPath $childIdFile -Force -ErrorAction SilentlyContinue
    $held = Invoke-BoundedProcess $shellPath @('-NoProfile', '-NonInteractive', '-Command', $startChild) 30
    Test-Case (-not $held.TimedOut -and $held.ExitCode -eq 0 -and $held.Seconds -lt 30) 'bounded process: a pipe left open by a child does not outlast the limit'
} finally {
    $left = Get-ChildOfTest
    if ($left) { $left.Kill() }
    if (-not $bystander.HasExited) { $bystander.Kill() }
    $bystander.Dispose()
}

$helper = [regex]::Match((Get-Content -LiteralPath (Join-Path $root 'tools\_android_package.ps1') -Raw), '(?s)function Invoke-BoundedProcess\(.*?\n\}').Value
Test-Case ($helper -and -not $helper.Contains('ArgumentList.Add') -and $helper.Contains('if (-not $process.HasExited)') -and
    $helper.Contains('/PID $processId /T /F') -and $helper -notmatch '/IM |Stop-Process' -and $helper.Contains('$process.Dispose()')) 'bounded process: Windows PowerShell 5.1 compatible, and only its own tree is stopped'

# SoftFloat-3e notices: the terms are the source banners, and the FEX build file beside them is not a source.
$banner = @('/*============================================================================', '',
    'This C source file is part of the SoftFloat IEEE Floating-Point Arithmetic', 'Package, Release 3e, by John R. Hauser.', '',
    'Copyright 2011, 2012, 2013, 2014 The Regents of the University of California.', 'All rights reserved.', '',
    '=============================================================================*/') -join "`n"
$variant = $banner -replace '2011, 2012, 2013, 2014', '2017'
$softFloatFixture = Join-Path $Scratch 'softfloat'
New-Item -ItemType Directory -Path (Join-Path $softFloatFixture 'include'), (Join-Path $softFloatFixture 'src') | Out-Null
[IO.File]::WriteAllText((Join-Path $softFloatFixture 'CMakeLists.txt'), "add_library(softfloat_3e STATIC src/a.c)`n")
[IO.File]::WriteAllText((Join-Path $softFloatFixture 'README.txt'), "no banner`n")
[IO.File]::WriteAllText((Join-Path $softFloatFixture 'include\a.h'), ($banner -replace "`n", "`r`n") + "`r`n")
[IO.File]::WriteAllText((Join-Path $softFloatFixture 'src\a.c'), "$banner`n#include <stdint.h>`n")
[IO.File]::WriteAllText((Join-Path $softFloatFixture 'src\b.c'), "`n$variant`n")
function Get-HeaderFailure([string]$Directory) {
    try { $null = Get-SourceLicenseHeaders $Directory; return '' } catch { return $_.Exception.Message }
}
$collected = @()
try { $collected = @(Get-SourceLicenseHeaders $softFloatFixture) } catch { Write-Output $_.Exception.Message }
Test-Case ($collected.Count -eq 2 -and $collected[0] -ceq $banner -and $collected[1] -ceq $variant) 'FEX notices: SoftFloat-3e terms are the distinct source banners, CRLF or LF, and CMakeLists.txt is not a source'
$windowsPowerShell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$helperScript = (Join-Path $root 'tools\_android_package.ps1') -replace "'", "''"
$probe = "`$ErrorActionPreference = 'Stop'; Set-StrictMode -Version Latest; . '$helperScript'; " +
    "@(Get-SourceLicenseHeaders '$($softFloatFixture -replace "'", "''")').Count"
$legacy = Invoke-BoundedProcess $windowsPowerShell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-Command', $probe) 30
Test-Case (-not $legacy.TimedOut -and $legacy.ExitCode -eq 0 -and ($legacy.Lines -join '|') -eq '2') "FEX notices: Windows PowerShell 5.1 collects the same SoftFloat-3e banners ($($legacy.Lines -join ' '))"
$unlicensed = Join-Path $softFloatFixture 'src\c.c'
[IO.File]::WriteAllText($unlicensed, "#include <stdint.h>`n")
$absent = Get-HeaderFailure $softFloatFixture
[IO.File]::WriteAllText($unlicensed, "/*====`n helpers`n====*/`n")
$decorative = Get-HeaderFailure $softFloatFixture
$sourceless = Join-Path $Scratch 'softfloat-sourceless'
New-Item -ItemType Directory -Path $sourceless | Out-Null
Copy-Item -LiteralPath (Join-Path $softFloatFixture 'CMakeLists.txt') -Destination $sourceless
Test-Case ($absent -like 'c.c has no license header*' -and $decorative -like 'c.c has no license header*' -and
    (Get-HeaderFailure $sourceless) -like 'no source files found*') 'FEX notices: a source without license terms, or a tree without sources, still fails'
$buildText = Get-Content -Raw -LiteralPath (Join-Path $root 'tools\build-android.ps1')
$ignoredFilters = @(Get-ChildItem -LiteralPath (Join-Path $root 'tools') -Filter '*.ps1' |
        Where-Object { (Get-Content -Raw -LiteralPath $_.FullName) -match 'Get-ChildItem[^|\r\n]*\s-(Include|Exclude)\s' } | ForEach-Object { $_.Name })
Test-Case ($buildText.Contains("Get-SourceLicenseHeaders (Join-Path `$fexSrc 'External\SoftFloat-3e')") -and
    $buildText.Contains('catch { Stop-Tool "SoftFloat-3e: ') -and $ignoredFilters.Count -eq 0) "FEX notices: the build stops on missing SoftFloat-3e terms, with no filter Windows PowerShell ignores $($ignoredFilters -join ', ')"

# StrictMode: "$x = if (...) { @(...) } else { @() }" unrolls to $null or a scalar, whose .Count throws (a fresh FEX
# checkout has no patches.applied).
function Get-UnrolledCountVariables([string]$Text) {
    @([regex]::Matches($Text, '(?m)^\s*\$(\w+)\s*=\s*if\s*\(.*\{\s*@\(') | ForEach-Object { $_.Groups[1].Value } |
        Sort-Object -Unique | Where-Object { $Text -match ('\$' + $_ + '\.Count\b') })
}
$unrolled = @('build-android.ps1', '_android_package.ps1', '_android_logs.ps1', 'android-logs.ps1', '_android_adb.ps1',
        '_android_signing.ps1', '_android_device.ps1', 'build-android-device.ps1' | ForEach-Object {
        $name = $_
        Get-UnrolledCountVariables (Get-Content -Raw -LiteralPath (Join-Path $root "tools\$name")) | ForEach-Object { "${name}: `$$_" }
    })
Test-Case ($unrolled.Count -eq 0) "StrictMode: no Android script counts an if-assigned array $($unrolled -join ', ')"
$fresh = '    $applied = if (Test-Path -LiteralPath $marker) { @(Get-Content -LiteralPath $marker) } else { @() }' + "`n" + '    if ($applied.Count -gt $stamps.Count) { }'
Test-Case (@(Get-UnrolledCountVariables $fresh).Count -eq 1) 'StrictMode: the absent FEX marker form is detected'

$markerScratch = Join-Path $Scratch 'fex-marker'
New-Item -ItemType Directory -Path $markerScratch | Out-Null
$markerBlock = [regex]::Match($probeText, '(?m)^\s*\$applied = @\(\)\r?\n\s*if \(Test-Path -LiteralPath \$marker\).*$').Value
foreach ($case in @(@{ Name = 'absent'; Text = $null; Count = 0 }, @{ Name = 'empty'; Text = ''; Count = 0 },
        @{ Name = 'one line'; Text = 'a'; Count = 1 }, @{ Name = 'two lines'; Text = "a`nb"; Count = 2 })) {
    $marker = Join-Path $markerScratch "$($case.Name).applied"
    if ($null -ne $case.Text) { [IO.File]::WriteAllText($marker, $case.Text) }
    $applied = $null
    $counted = $null
    try { Invoke-Expression $markerBlock; $counted = $applied.Count } catch { $counted = $null }
    Test-Case ($markerBlock -and $counted -eq $case.Count) "FEX patch marker: $($case.Name) is counted under StrictMode"
}

if ($script:Failures) {
    Write-Output "FAIL  $($script:Failures) Android package validator check(s) failed"
    exit 1
}
Write-Output 'PASS  Android package validator tests'
exit 0
