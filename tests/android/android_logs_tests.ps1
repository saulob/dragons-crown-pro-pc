# tools\android-logs.ps1 without a device: device choice, session log names, uid and package parsing, crash-buffer
# selection and the numbered collection directories (in the empty scratch directory given as the only argument).
param([Parameter(Mandatory = $true)][string]$Scratch)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\tools\_common.ps1')
. (Join-Path $PSScriptRoot '..\..\tools\_android_logs.ps1')

$Scratch = [IO.Path]::GetFullPath($Scratch)
if (-not (Test-Path -LiteralPath $Scratch -PathType Container) -or @(Get-ChildItem -LiteralPath $Scratch -Force).Count) {
    Write-Output "FAIL  the scratch directory must exist and be empty: $Scratch"
    exit 2
}

$script:Failures = 0
function Test-Case([bool]$Ok, [string]$Name) {
    if ($Ok) { Write-Output "PASS  $Name" } else { Write-Output "FAIL  $Name"; $script:Failures++ }
}

$listing = @'
List of devices attached
PHYSICAL01             device usb:1-1 product:RMX3630 model:RMX3630 device:RE5895 transport_id:3
emulator-5554          device product:sdk_gphone64_x86_64 model:sdk_gphone64_x86_64 device:emu64xa transport_id:1
127.0.0.1:5555         device product:SM-S908E model:SM_S908E device:star transport_id:2
LOCKED02               unauthorized usb:1-2 transport_id:4

'@
$devices = @(ConvertFrom-AdbDevices $listing)
Test-Case ($devices.Count -eq 4) 'adb devices -l: four entries, header skipped'
Test-Case ((@($devices | ForEach-Object { $_.Virtual }) -join ',') -eq 'False,True,True,False') 'emulator-* and host:port serials are virtual'
Test-Case ($devices[3].State -eq 'unauthorized') 'the unauthorized state is kept'

$c = Select-AdbDevice $devices '' $false
Test-Case ($c.Device -and $c.Device.Serial -eq 'PHYSICAL01' -and -not $c.Note) 'default: the only physical device, even with emulators connected'
$c = Select-AdbDevice $devices '' $true
Test-Case (-not $c.Device -and $c.Error -like '2 emulators*') '-Emulator with two emulators asks for -Serial'
$c = Select-AdbDevice $devices 'emulator-5554' $false
Test-Case ($c.Device -and $c.Device.Serial -eq 'emulator-5554') '-Serial selects that device'
$c = Select-AdbDevice $devices 'LOCKED02' $false
Test-Case (-not $c.Device -and $c.Error -like 'no ready device*') '-Serial refuses an unauthorized device'
$c = Select-AdbDevice @($devices[1]) '' $false
Test-Case ($c.Device -and $c.Device.Serial -eq 'emulator-5554' -and $c.Note) 'no physical device: the only connected one, with a note'
$c = Select-AdbDevice @($devices[1]) '' $true
Test-Case ($c.Device -and -not $c.Note) '-Emulator with one emulator'
$second = [pscustomobject]@{ Serial = 'PHYSICAL03'; State = 'device'; Virtual = $false; Line = 'PHYSICAL03 device' }
$c = Select-AdbDevice @($devices[0], $second) '' $false
Test-Case (-not $c.Device -and $c.Error -like '2 physical devices*') 'two physical devices are never guessed'
$c = Select-AdbDevice @($devices[3]) '' $false
Test-Case (-not $c.Device -and $c.Error -like 'no device*') 'only an unauthorized device: nothing is read'
$c = Select-AdbDevice @() '' $false
Test-Case (-not $c.Device) 'no devices: nothing is read'

$names = @(Get-SessionLogNames "dcp_android_002.log`ndcp_android_001.log`r`nnotes.txt`n../dcp_android_003.log`ndcp_android_*.log`ndcp_android_004.log.tmp`n/sdcard/dcp_android_005.log`ndcp_android_12345.log`n")
Test-Case (($names -join ',') -eq 'dcp_android_001.log,dcp_android_002.log,dcp_android_12345.log') 'session logs: exact names only (no paths, patterns or other files), sorted'
Test-Case (@(Get-SessionLogNames "run-as: package not debuggable: io.github.dragonscrownpropc.dev`n").Count -eq 0) 'session logs: a run-as error lists none'

$uids = "package:io.github.dragonscrownpropc.dev.x86_64 uid:10400`npackage:io.github.dragonscrownpropc.dev uid:10345`n"
Test-Case ((Get-PackageUid $uids 'io.github.dragonscrownpropc.dev') -eq '10345') 'uid of the ARM64 package (not the x86-64 one sharing its prefix)'
Test-Case ((Get-PackageUid $uids 'io.github.dragonscrownpropc.dev.x86_64') -eq '10400') 'uid of the x86-64 package'
Test-Case ($null -eq (Get-PackageUid $uids 'io.github.other')) 'uid of a missing package'

$installed = @(Get-InstalledDevPackages "package:io.github.dragonscrownpropc.dev`npackage:io.github.dragonscrownpropc.devtools`npackage:io.github.dragonscrownpropc.dev.x86_64`n")
Test-Case (($installed -join ',') -eq 'io.github.dragonscrownpropc.dev,io.github.dragonscrownpropc.dev.x86_64') 'installed packages: the two development packages only'

$crash = @(
    '12-06 17:36:40.200  4810  4810 F libc    : Fatal signal 11 (SIGSEGV) in tid 4810 (pool-2-thread-1)',
    '12-06 17:36:40.300  4900  4900 F DEBUG   : Cmdline: io.github.dragonscrownpropc.dev:native',
    '12-06 17:36:40.301  4900  4900 F DEBUG   : backtrace:',
    '12-06 17:36:41.000  5000  5000 F DEBUG   : Cmdline: com.example.other',
    '12-06 17:36:41.001  5000  5000 F DEBUG   : backtrace:')
$selected = @(Select-ProcessGroups $crash 'io.github.dragonscrownpropc.dev')
Test-Case ($selected.Count -eq 2 -and $selected[1] -like '*4900*backtrace:') 'crash buffer: only the dump that names the package'
Test-Case (@(Select-ProcessGroups @() 'x').Count -eq 0) 'crash buffer: empty input'

$base = Join-Path $Scratch 'logs\android'
$first = New-NumberedCollection $base
Test-Case ($first -and (Split-Path $first -Leaf) -eq 'android_001') 'collection: first directory is android_001'
New-Item -ItemType Directory -Path (Join-Path $base 'android_005'), (Join-Path $base 'android_notes') | Out-Null
$marker = Join-Path $base 'android_005\dcp_android_001.log'
[IO.File]::WriteAllText($marker, 'earlier session')
$next = New-NumberedCollection $base
Test-Case ($next -and (Split-Path $next -Leaf) -eq 'android_006') 'collection: after the highest number, other names ignored'
Test-Case ([IO.File]::ReadAllText($marker) -eq 'earlier session' -and @(Get-ChildItem -LiteralPath $next).Count -eq 0) 'collection: an earlier collection is never reused or changed'
$third = New-NumberedCollection $base
Test-Case ($third -and (Split-Path $third -Leaf) -eq 'android_007') 'collection: every run gets a new directory'

# Scalar versus array: a pipeline that yields zero or one object must still expose .Count under StrictMode.
function Test-CountAccess([scriptblock]$Produce, [int]$Expected) {
    try {
        $items = @(& $Produce)
        return ($items.Count -eq $Expected)
    }
    catch { return $false }
}

$noDevices = @(ConvertFrom-AdbDevices "List of devices attached`n`n")
Test-Case (Test-CountAccess { ConvertFrom-AdbDevices "List of devices attached`n`n" } 0) 'zero connected devices: the list is empty and countable'
$c = Select-AdbDevice $noDevices '' $false
Test-Case (-not $c.Device -and $c.Error -like 'no device is connected*') 'zero connected devices: reported, nothing read'
$c = Select-AdbDevice $noDevices 'PHYSICAL01' $false
Test-Case (-not $c.Device -and $c.Error -like 'no ready device*') 'zero connected devices with -Serial: reported, nothing read'

$oneDevice = @(ConvertFrom-AdbDevices "List of devices attached`nPHYSICAL01 device usb:1-1 model:RMX3630`n")
Test-Case (Test-CountAccess { ConvertFrom-AdbDevices "PHYSICAL01 device usb:1-1`n" } 1) 'one connected device: the list has exactly one entry'
$c = Select-AdbDevice $oneDevice '' $false
Test-Case ($c.Device.Serial -eq 'PHYSICAL01' -and -not $c.Note) 'one connected device: selected without a note'

$twoDevices = @(ConvertFrom-AdbDevices "PHYSICAL01 device usb:1-1`nPHYSICAL03 device usb:1-3`n")
Test-Case (Test-CountAccess { ConvertFrom-AdbDevices "PHYSICAL01 device`nPHYSICAL03 device`n" } 2) 'multiple connected devices: two entries'
$c = Select-AdbDevice $twoDevices '' $false
Test-Case (-not $c.Device -and $c.Error -like '2 physical devices*') 'multiple connected devices: no guess without -Serial'
$c = Select-AdbDevice $twoDevices 'PHYSICAL03' $false
Test-Case ($c.Device.Serial -eq 'PHYSICAL03') 'multiple connected devices: -Serial picks one'

Test-Case (Test-CountAccess { Get-CollectionTargets @() $null } 0) 'zero installed target packages: empty and countable'
$one = @(Get-CollectionTargets @('io.github.dragonscrownpropc.dev') $null)
Test-Case ($one.Count -eq 1 -and $one[0] -eq 'io.github.dragonscrownpropc.dev') 'one installed target package: collected alone'
Test-Case (Test-CountAccess { Get-CollectionTargets @('io.github.dragonscrownpropc.dev') $null } 1) 'one installed target package: .Count is 1'
$both = @(Get-CollectionTargets @('io.github.dragonscrownpropc.dev', 'io.github.dragonscrownpropc.dev.x86_64') $null)
Test-Case ($both.Count -eq 2) 'multiple installed target packages: all collected'
$named = @(Get-CollectionTargets @('io.github.dragonscrownpropc.dev', 'io.github.dragonscrownpropc.dev.x86_64') 'io.github.dragonscrownpropc.dev.x86_64')
Test-Case ($named.Count -eq 1 -and $named[0] -eq 'io.github.dragonscrownpropc.dev.x86_64') '-Package limits the collection to that package'

Test-Case (Test-CountAccess { Get-SessionLogNames '' } 0) 'no session logs: empty and countable'
Test-Case (Test-CountAccess { Get-SessionLogNames "dcp_android_001.log`n" } 1) 'one session log: .Count is 1'
Test-Case (Test-CountAccess { Get-SessionLogNames "dcp_android_001.log`ndcp_android_002.log`n" } 2) 'multiple session logs: .Count is 2'
$sessionsText = "dcp_android_002.log`ndcp_android_001.log`n"
$sessions = @(Get-SessionLogNames $sessionsText)
Test-Case (($sessions -join ', ') -eq 'dcp_android_001.log, dcp_android_002.log') 'multiple session logs: joined in order'

$diagListing = "dcp_diag_015_s1_videoout_src.png`n../secret.png`nphoto.jpg`ndcp_diag_015_s0_swapchain_final.png`n"
$diagFiles = @(Get-DiagImageNames $diagListing)
Test-Case (($diagFiles -join ', ') -eq 'dcp_diag_015_s0_swapchain_final.png, dcp_diag_015_s1_videoout_src.png') 'diag images: strict allowlist excludes traversal and unrelated files'
$staleListing = "dcp_diag_s0_guest_rt.png`ndcp_diag_999_s0_guest_rt.png`ndcp_diag_1000_s0_guest_rt.png`ndcp_diag_1000_s3_swapchain_final.png`n"
$newestFiles = @(Get-DiagImageNames $staleListing)
Test-Case (($newestFiles -join ', ') -eq 'dcp_diag_1000_s0_guest_rt.png, dcp_diag_1000_s3_swapchain_final.png') 'diag images: only the newest session (numeric order), untagged images left out'
Test-Case (Test-CountAccess { Get-DiagImageNames '' } 0) 'diag images: empty listing is countable'

Test-Case (Test-CountAccess { Select-ProcessGroups @() 'io.github.dragonscrownpropc.dev' } 0) 'no crash-buffer lines: empty and countable'
Test-Case (Test-CountAccess { Select-ProcessGroups @('12-06 17:36:40.300  4900  4900 F DEBUG   : Cmdline: io.github.dragonscrownpropc.dev') 'io.github.dragonscrownpropc.dev' } 1) 'one crash-buffer line naming the package: .Count is 1'
Test-Case (Test-CountAccess { Get-InstalledDevPackages '' } 0) 'no installed packages listed: empty and countable'

$line = '12-06 17:36:43.327  1500  2100 I ActivityTaskManager: START u0 {cmp=com.coloros.securitypermission/.SecurityCheckActivity} from io.github.dragonscrownpropc.dev/io.github.dragonscrownpropc.VulkanSmokeActivity (android.app.Activity, com.android.server.wm)'
$protected = Protect-SystemLine $line
Test-Case (-not $protected.Contains('coloros') -and $protected.Contains('<other-package>')) 'system lines: other packages are redacted'
Test-Case ($protected.Contains('io.github.dragonscrownpropc.VulkanSmokeActivity') -and $protected.Contains('android.app.Activity') -and $protected.Contains('com.android.server.wm')) 'system lines: this project and Android framework names are kept'
Test-Case ((Protect-SystemLine 'am_proc_died: [0,4900,io.github.dragonscrownpropc.dev:native,0,17]') -eq 'am_proc_died: [0,4900,io.github.dragonscrownpropc.dev:native,0,17]') 'system lines: a line about this package only is unchanged'
$long = Protect-SystemLine ('x' * 3000) 100
Test-Case ($long.Length -lt 120 -and $long.EndsWith('<cut>')) 'system lines: overlong entries are cut'

Test-Case ((Get-ProblemKind 'run-as: package not debuggable: io.github.dragonscrownpropc.dev') -eq 'permission denied') 'problem kind: run-as on a release build is permission denied'
Test-Case ((Get-ProblemKind 'cat: files/logs/dcp_android_001.log: No such file or directory') -eq 'missing') 'problem kind: a missing file'
Test-Case ((Get-ProblemKind 'timed out after 60 s') -eq 'collection failed') 'problem kind: anything else is a failed collection'

$session = @(
    '23:32:12.639 [launcher] launcher started; no native code runs until a button is used',
    '23:32:12.639 [launcher] build: 20261207-120000-4c4915a1+local',
    '23:32:25.119 [worker 1242] END native library load: ok',
    '23:32:25.120 [worker 1242] build 20261207-120000-4c4915a1+local: Java code and native library are from the same build')
$logged = Get-LoggedBuild $session
Test-Case ($logged.Launcher -eq '20261207-120000-4c4915a1+local') 'build: the launcher''s fingerprint line'
Test-Case ($logged.Check -like 'build 20261207-120000-4c4915a1+local: Java code and native library*') 'build: the worker''s Java and native check'
$logged = Get-LoggedBuild @('12:00:00.000 [worker 7] build MISMATCH: Java code 20261207-120000-aaaaaaaa, native library none (a native library older than the fingerprint)')
Test-Case ($logged.Check -like 'build MISMATCH: Java code 20261207-120000-aaaaaaaa*' -and -not $logged.Launcher) 'build: a mismatch is reported'
$logged = Get-LoggedBuild @(
    '20:03:01.504 [worker 3656] BEGIN native library load',
    '20:03:01.516 [native] native library: Dragon''s Crown Pro PC 1.7.0 (Android arm64-v8a, experimental), build 20261209-224754-cf78f120+local, pid 3656',
    '20:03:01.518 [worker 3656] build 20261209-224754-cf78f120+local: Java code and native library are from the same build')
Test-Case ($logged.Launcher -eq '20261209-224754-cf78f120+local' -and $logged.Check -like 'build 20261209-224754-cf78f120+local: Java code*') 'build: the shared launcher''s native library line'
$logged = Get-LoggedBuild @('20:05:15.040 [session] game session 12, build 20261209-224754-cf78f120+local, launcher log dcp_android_011.log')
Test-Case ($logged.Launcher -eq '20261209-224754-cf78f120+local') 'build: a game session header'
$logged = Get-LoggedBuild @('23:32:12.639 [launcher] Dragon''s Crown Pro PC 1.7.0-android-dev (Android arm64-v8a, experimental)')
Test-Case (-not $logged.Launcher -and -not $logged.Check) 'build: a log from before fingerprints records none'
Test-Case ((Get-BaseApkPath "package:/data/app/~~a1==/io.github.dragonscrownpropc.dev-b2==/base.apk`n") -eq '/data/app/~~a1==/io.github.dragonscrownpropc.dev-b2==/base.apk') 'installed APK: the base APK path from pm path'
Test-Case ((Get-BaseApkPath "package:/data/app/x/split_config.arm64_v8a.apk`n") -eq '') 'installed APK: split APKs are not the base'
$hash = 'A' * 64
Test-Case ((Get-Sha256Field "$hash  /data/app/x/base.apk`n") -eq ('a' * 64)) 'installed APK: sha256sum output, lower case'
Test-Case ((Get-Sha256Field 'sha256sum: /data/app/x/base.apk: Permission denied') -eq '') 'installed APK: an error is no hash'
$record = Read-BuildRecord "fingerprint=20261207-120000-4c4915a1+local`nsha256=$('b' * 64)`nabi=arm64-v8a`n"
Test-Case ($record['fingerprint'] -eq '20261207-120000-4c4915a1+local' -and $record['abi'] -eq 'arm64-v8a') 'build record: key=value lines'
Test-Case ((Get-BuildComparison ('b' * 64) $record) -like '*matches the installed APK') 'comparison: the same SHA-256 matches'
Test-Case ((Get-BuildComparison ('c' * 64) $record) -like '*DIFFERS from the installed APK*') 'comparison: another SHA-256 differs'
Test-Case ((Get-BuildComparison '' $record) -like '*could not be read') 'comparison: no installed hash'
Test-Case ((Get-BuildComparison ('b' * 64) $null) -like 'local APK: no build record*') 'comparison: no local record'

$zipBase = Join-Path $Scratch 'zip'
$collection = New-NumberedCollection $zipBase
[IO.File]::WriteAllText((Join-Path $collection 'summary.txt'), 'summary')
New-Item -ItemType Directory -Path (Join-Path $collection 'io.github.dragonscrownpropc.dev') | Out-Null
[IO.File]::WriteAllText((Join-Path $collection 'io.github.dragonscrownpropc.dev\dcp_android_001.log'), 'session')
[IO.File]::WriteAllText((Join-Path $zipBase 'outside.txt'), 'not part of the collection')
$archive = New-DiagnosticsArchive $collection
Test-Case ($archive -and (Split-Path $archive -Leaf) -eq 'android_001.zip' -and (Split-Path $archive -Parent) -eq $zipBase) 'archive: android_NNN.zip next to the collection'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$entries = @()
$reader = [IO.Compression.ZipFile]::OpenRead($archive)
try { $entries = @($reader.Entries | ForEach-Object { $_.FullName.Replace('\', '/') } | Sort-Object) } finally { $reader.Dispose() }
Test-Case (($entries -join ',') -eq 'io.github.dragonscrownpropc.dev/dcp_android_001.log,summary.txt') 'archive: only the collection''s files, without the directory name'
$before = (Get-Item -LiteralPath $archive).Length
[IO.File]::WriteAllText((Join-Path $collection 'later.txt'), 'later')
Test-Case ($null -eq (New-DiagnosticsArchive $collection) -and (Get-Item -LiteralPath $archive).Length -eq $before) 'archive: an existing archive is never replaced'
$removable = [IO.Path]::GetFullPath($collection)
if (-not $removable.StartsWith($Scratch + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    Write-Output "FAIL  refusing to remove a path outside the scratch directory: $removable"
    exit 2
}
Remove-Item -LiteralPath $removable -Recurse -Force
$next = New-NumberedCollection $zipBase
Test-Case ((Split-Path $next -Leaf) -eq 'android_002') 'collection: a number whose archive remains is not reused'

# The whole collection of a package against a device that answers from a table.
function Invoke-Adb([string[]]$Arguments) {
    $key = $Arguments -join ' '
    if ($script:Device.Fail -contains $key) { return [pscustomobject]@{ Code = 1; Bytes = [byte[]]@(); Error = 'Permission denied' } }
    $text = if ($script:Device.Answers.ContainsKey($key)) { $script:Device.Answers[$key] } else { '' }
    return [pscustomobject]@{ Code = 0; Bytes = [byte[]]$Utf8.GetBytes($text); Error = '' }
}

$app = 'io.github.dragonscrownpropc.dev'
$script:RepoRoot = $Scratch
function Invoke-Collection([string]$Case, [hashtable]$Answers, [string[]]$Fail = @()) {
    $script:Device = @{ Answers = $Answers; Fail = $Fail }
    $script:Written = New-Object System.Collections.Generic.List[string]
    $script:Problems = New-Object System.Collections.Generic.List[string]
    $script:Notes = New-Object System.Collections.Generic.List[string]
    $out = Join-Path $Scratch "collect-$Case"
    New-Item -ItemType Directory -Path $out | Out-Null
    $summary = @(); $threw = ''
    try { $summary = @(Save-Package $app $out) } catch { $threw = $_.Exception.Message }
    return [pscustomobject]@{ Dir = Join-Path $out $app; Summary = $summary; Threw = $threw; Problems = @($script:Problems) }
}

$logs = "exec-out run-as $app ls -1 files/logs"
$diag = "exec-out run-as $app ls -1 files/logs/diag"
$state = "exec-out run-as $app ls -1 files/vulkan-driver"
function Get-Answers([string[]]$Images) {
    $answers = @{
        $logs                                                  = "dcp_android_001.log`ndiag`n"
        "exec-out run-as $app cat files/logs/dcp_android_001.log" = "12:00:00.000 [launcher] build: 20261213-1+local`n"
        $diag                                                  = (($Images -join "`n") + "`n")
    }
    foreach ($image in $Images) { $answers["exec-out run-as $app cat files/logs/diag/$image"] = 'png' }
    return $answers
}

$images = @('dcp_diag_001_s0_guest_rt.png', 'dcp_diag_001_s3_swapchain_final.png', 'dcp_diag_001_s4_readback.png')
foreach ($count in 0, 1, 3) {
    $chosen = @($images | Select-Object -First $count)
    $run = Invoke-Collection "images-$count" (Get-Answers $chosen)
    $saved = @(if (Test-Path -LiteralPath (Join-Path $run.Dir 'diag')) { Get-ChildItem -LiteralPath (Join-Path $run.Dir 'diag') })
    Test-Case (-not $run.Threw -and $run.Summary -contains "diagnostic images: $count" -and $saved.Count -eq $count -and
        (Test-Path -LiteralPath (Join-Path $run.Dir 'dcp_android_001.log')) -and (Test-Path -LiteralPath (Join-Path $run.Dir 'exit_info.txt'))) "collection with $count diagnostic images completes"
}

$answers = @{ $logs = 'ls: files/logs: No such file or directory'; $diag = 'ls: files/logs/diag: No such file or directory' }
$run = Invoke-Collection 'no-logs' $answers
Test-Case (-not $run.Threw -and $run.Summary -contains 'session logs: 0 ()' -and $run.Summary -contains 'diagnostic images: 0') 'collection without any log or image still reports'

$answers = Get-Answers @()
$answers[$state] = "attempt`nbundled`ndefault`ngpu-identity`nhealth`nselection`n"
$answers["exec-out run-as $app cat files/vulkan-driver/health"] = "failed`textra:panvk-kbase`t1`tstopped`n"
$dropbox = @('Drop box contents: 2 entries', '========================================',
    '2026-12-13 16:11:26 data_app_native_crash (text, 100 bytes)', "Process: ${app}:native", 'signal 11', '========================================',
    '2026-12-13 16:12:00 data_app_native_crash (text, 100 bytes)', 'Process: com.example.other', 'secret') -join "`n"
$answers['shell dumpsys dropbox --print data_app_native_crash'] = $dropbox
$run = Invoke-Collection 'state' $answers
$driver = @(Get-ChildItem -LiteralPath (Join-Path $run.Dir 'driver') | ForEach-Object { $_.Name } | Sort-Object)
Test-Case (($driver -join ',') -eq 'attempt,gpu-identity,health,selection') 'driver state: the choice, recovery record and GPU identity, no package files'
$crashes = [IO.File]::ReadAllText((Join-Path $run.Dir 'dropbox_crashes.txt'))
Test-Case ($crashes.Contains('signal 11') -and -not $crashes.Contains('com.example.other') -and -not $crashes.Contains('secret')) 'dropbox: only this package''s crash reports'

$run = Invoke-Collection 'denied' (Get-Answers @($images[0])) @("exec-out run-as $app cat files/logs/diag/$($images[0])", 'shell dumpsys dropbox --print data_app_crash')
Test-Case (-not $run.Threw -and @($run.Problems | Where-Object { $_ -like '*dropbox data_app_crash*' }).Count -eq 1 -and
    (Test-Path -LiteralPath (Join-Path $run.Dir 'dcp_android_001.log'))) 'a refused read is reported and the rest is still collected'

if ($script:Failures) { Write-Output "$($script:Failures) failed"; exit 1 }
Write-Output 'all Android log collection tests passed'
exit 0
