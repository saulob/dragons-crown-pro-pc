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

$installed = @(Get-InstalledPackages "package:io.github.dragonscrownpropc.dev`npackage:io.github.dragonscrownpropc.devtools`npackage:io.github.dragonscrownpropc.dev.x86_64`n")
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
Test-Case (Test-CountAccess { Get-InstalledPackages '' } 0) 'no installed packages listed: empty and countable'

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
# adb as a device answers it: exec-out exits 0 whatever happens and carries stderr in its output, so the remote exit code
# is only in the marker. Answers are keyed by the adb command without the marker and the quotes.
$script:Calls = $null
function New-AdbResult([int]$Code, $Content, [string]$ErrorText) {
    [byte[]]$bytes = @()
    if ($Content -is [byte[]]) { $bytes = $Content } else { $bytes = $Utf8.GetBytes([string]$Content) }
    return [pscustomobject]@{ Code = $Code; Bytes = $bytes; Error = $ErrorText }
}
function Invoke-Adb([string[]]$Arguments) {
    $answers = $script:Device.Answers
    $key = $Arguments -join ' '
    $remote = 0
    $verb = ''
    if ($Arguments.Count -eq 2 -and $Arguments[0] -eq 'exec-out') {
        if ($Arguments[1] -notmatch "^(?:run-as (\S+) )?(stat -c %s|cat|ls -1) '(.*)'; echo :dcp-exit:\`$\?$") { throw "unexpected device command: $($Arguments[1])" }
        $prefix = if ($Matches[1]) { "exec-out run-as $($Matches[1])" } else { 'exec-out' }
        $verb = $Matches[2]
        $path = $Matches[3]
        $key = "$prefix $(if ($verb -eq 'ls -1') { 'ls -1' } else { 'cat' }) $path"
        if ($null -ne $script:Calls) { $script:Calls.Add("$prefix $verb $path") }
    }
    elseif ($null -ne $script:Calls) { $script:Calls.Add($key) }
    if ($verb -eq 'stat -c %s') {
        $length = if ($answers.ContainsKey("stat $path")) { $answers["stat $path"] } elseif ($answers.ContainsKey($key)) { (New-AdbResult 0 $answers[$key] '').Bytes.Length } else { 0 }
        return New-AdbResult 0 "$length`n:dcp-exit:0`n" ''
    }
    if ($answers.ContainsKey("adb $key")) { return New-AdbResult 1 '' $answers["adb $key"] }
    $content = ''
    if ($answers.ContainsKey($key)) { $content = $answers[$key] }
    if ($script:Device.Fail -contains $key) {
        if (-not $verb) { return New-AdbResult 1 '' 'Permission denied' }
        $content = "$($verb.Split(' ')[0]): ${path}: Permission denied`n"
        $remote = 1
    }
    elseif ($answers.ContainsKey("code $key")) { $remote = $answers["code $key"] }
    if (-not $verb -or $answers.ContainsKey("cut $key")) { return New-AdbResult 0 $content '' }
    $bytes = New-Object System.Collections.Generic.List[byte]
    $bytes.AddRange((New-AdbResult 0 $content '').Bytes)
    $bytes.AddRange([Text.Encoding]::ASCII.GetBytes(":dcp-exit:$remote`n"))
    return New-AdbResult 0 $bytes.ToArray() ''
}

$app = 'io.github.dragonscrownpropc.dev'
$script:RepoRoot = $Scratch
function Reset-Collection {
    foreach ($list in 'Written', 'Problems', 'Notes', 'Recovered', 'Unavailable') {
        Set-Variable -Scope Script -Name $list -Value (New-Object System.Collections.Generic.List[string])
    }
}
function Invoke-Collection([string]$Case, [hashtable]$Answers, [string[]]$Fail = @()) {
    $script:Device = @{ Answers = $Answers; Fail = $Fail }
    Reset-Collection
    $out = Join-Path $Scratch "collect-$Case"
    New-Item -ItemType Directory -Path $out | Out-Null
    $summary = @(); $threw = ''
    $info = Get-PackageInfo $app "  versionName=2.0.0-android-dev`n  pkgFlags=[ DEBUGGABLE HAS_CODE ]" ''
    try { $summary = @(Save-Package $info $out) } catch { $threw = $_.Exception.Message }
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

# The whole run of tools\android-logs.ps1 after the device choice, over simulated installations.
$release = 'io.github.dragonscrownpropc'
$x86 = 'io.github.dragonscrownpropc.dev.x86_64'
$releaseDump = "  primaryCpuAbi=arm64-v8a`n  versionName=2.0.0`n  flags=[ HAS_CODE ALLOW_CLEAR_USER_DATA ]`n  pkgFlags=[ HAS_CODE ]`n      android.permission.INTERNET: granted=true, flags=[ DEBUGGABLE]"
$debugDump = "  primaryCpuAbi=arm64-v8a`n  versionName=2.0.0-android-dev`n  flags=[ DEBUGGABLE HAS_CODE ]"
$publicLogs = "/sdcard/Android/data/$release/files/logs"

$info = Get-PackageInfo $release $releaseDump "  101 $($release):launcher`n  102 $($release):native`n  103 $app`n  104 $($release)x"
Test-Case ($info.Debuggable -eq $false -and $info.Version -eq '2.0.0' -and $info.Abi -eq 'arm64-v8a' -and ($info.Pids -join ',') -eq '101,102') 'package info: Release, version, ABI and its own processes only'
Test-Case ((Get-PackageLabel $info) -eq "$release - Release, version 2.0.0, arm64-v8a, running, pid 101 102") 'package label'
Test-Case ((Get-PackageLabel (Get-PackageInfo $app $debugDump '')) -like '*- Debug, version 2.0.0-android-dev, arm64-v8a, not running') 'package label: Debug, not running'
Test-Case ($null -eq (Get-PackageInfo $app '' '').Debuggable) 'package info: unknown configuration without flags'
Test-Case ((ConvertFrom-ChoiceText ' 2 ' 3) -eq 1 -and (ConvertFrom-ChoiceText '' 3) -eq -1 -and (ConvertFrom-ChoiceText '4' 3) -eq -1) 'numbered choice'

$mixed = @(
    "12-14 10:00:00.000  10  10 F DEBUG   : Cmdline: $($app):native",
    "12-14 10:00:00.000  11  11 F DEBUG   : Cmdline: $($release):native",
    "12-14 10:00:00.000  12  12 E AndroidRuntime: Process: $release, PID: 9",
    "12-14 10:00:00.000  13  13 I am: $app/$release.GameActivity")
$own = @(Select-ProcessGroups $mixed $release)
Test-Case ($own.Count -eq 2 -and ($own -join "`n") -notmatch '\.dev') 'the Release filter never takes the development package''s lines'

$secret = Protect-Secrets "Authorization: Bearer abcdefgh12345678`npassword=hunter2 ok`n{`"token`": `"a1b2c3`"}`n-----BEGIN PRIVATE KEY-----`nMIIE`n-----END PRIVATE KEY-----"
Test-Case ($secret -notmatch 'abcdefgh|hunter2|a1b2c3|MIIE' -and $secret.Contains(' ok')) 'credentials are redacted'
$plain = [byte[]](0xEF, 0xBB, 0xBF, 0x41, 0x0D, 0x0A)
Test-Case ([Convert]::ToBase64String((Protect-LogBytes $plain)) -eq [Convert]::ToBase64String($plain)) 'a log without credentials keeps its bytes'
Test-Case (@(Get-ExportPaths "/sdcard/Download/dcp-android-diagnostics.txt`n/sdcard/Download/dcp-android-diagnostics (2).txt`n/sdcard/Download/dcp-android-diagnostics'; rm x.txt`n/sdcard/Download/other.txt`nls: /sdcard/Download/dcp-android-diagnostics*: No such file or directory").Count -eq 2) 'exports: the picker''s names only'

function Invoke-Run([string]$Case, [hashtable]$Answers, [string]$Package = '', [scriptblock]$Choose = $null, [string[]]$Fail = @()) {
    $script:Device = @{ Answers = $Answers; Fail = $Fail }
    Reset-Collection
    $script:RepoRoot = Join-Path $Scratch "run-$Case"
    $script:Calls = New-Object System.Collections.Generic.List[string]
    $result = Invoke-LogCollection $Package $Choose @('device: test')
    $summary = if ($result.Out) { [IO.File]::ReadAllText((Join-Path $result.Out 'summary.txt')) } else { '' }
    return [pscustomobject]@{ Result = $result; Summary = $summary; Calls = @($script:Calls) }
}
function Get-Installation([string[]]$Names, [string]$Processes = '') {
    $answers = @{
        'shell pm list packages io.github.dragonscrownpropc' = (($Names | ForEach-Object { "package:$_" }) -join "`n")
        'shell ps -A -o PID,NAME'                            = $Processes
    }
    $uid = 10400
    foreach ($name in $Names) {
        $answers["shell dumpsys package $name"] = if ($name -eq $release) { $releaseDump } else { $debugDump }
        $answers["shell pm list packages -U $name"] = "package:$name uid:$uid"
        $answers["logcat -d -v threadtime -b main -b system -b crash --uid=$uid"] = "12-14 10:00:00.000  7  7 I DCP     : native library: Dragon's Crown Pro PC 2.0.0 (Android arm64-v8a, experimental), build 20261214-1-abcdef0, pid 7"
        $uid++
    }
    return $answers
}
function Test-RunAs($Run) { @($Run.Calls | Where-Object { $_ -like '*run-as*' }).Count -gt 0 }

$run = Invoke-Run 'release' (Get-Installation @($release))
Test-Case ($run.Result.Code -eq 0 -and ($run.Result.Targets -join ',') -eq $release) 'only Release installed: selected automatically'
Test-Case (-not (Test-RunAs $run)) 'Release: run-as is never used'
Test-Case ($run.Summary.Contains('configuration: Release') -and $run.Summary.Contains('process: not running') -and $run.Summary.Contains('build fingerprint: 20261214-1-abcdef0')) 'Release, app closed: logcat and fingerprint without a pid'
Test-Case ($run.Summary.Contains('persistent session logs: no adb-readable copy') -and $run.Summary.Contains('Log copy for USB (Download)') -and $run.Summary.Contains('  logcat (1 lines)')) 'no persistent log: the reason is given and the rest collected'

$answers = Get-Installation @($release) "  4242 $($release):native"
$answers["exec-out ls -1 $publicLogs"] = "dcp_android_001.log`ndcp_android_002.log`n"
$answers["exec-out cat $publicLogs/dcp_android_001.log"] = "12:00:00.000 [launcher] build: old`n"
$answers["exec-out cat $publicLogs/dcp_android_002.log"] = "12:00:00.000 [launcher] build: 20261214-2-abcdef0`n12:00:01.000 [native] token=abc123def`n"
$run = Invoke-Run 'copy' $answers
$saved = Join-Path $run.Result.Out "$release\dcp_android_002.log"
Test-Case ((Test-Path -LiteralPath $saved) -and $run.Summary.Contains('persistent session logs (2: 2 from Android/data copy)') -and $run.Summary.Contains('running, pid 4242')) 'Release with the adb copy: persistent logs without run-as'
Test-Case ($run.Summary.Contains('build fingerprint: 20261214-2-abcdef0') -and -not [IO.File]::ReadAllText($saved).Contains('abc123def')) 'newest session log gives the fingerprint; no credential is stored'

$export = "/sdcard/Download/dcp-android-diagnostics.txt"
$answers = Get-Installation @($release)
$answers['shell ls -1 /sdcard/Download/dcp-android-diagnostics*'] = "$export`n/sdcard/Download/dcp-android-diagnostics (1).txt`n"
$answers["exec-out cat $export"] = "== Dragon's Crown Pro PC Android diagnostics ==`nbuild: e1`npackage: $release`n"
$answers["exec-out cat /sdcard/Download/dcp-android-diagnostics (1).txt"] = "== Dragon's Crown Pro PC Android diagnostics ==`nbuild: e2`npackage: $app`n"
$run = Invoke-Run 'export' $answers
$exported = @(Get-ChildItem -LiteralPath (Join-Path $run.Result.Out $release) -Filter 'export_*.txt')
Test-Case ($exported.Count -eq 1 -and $run.Summary.Contains('exported diagnostic logs (1, from Download)')) 'exported log: only the one of this package'

$answers = Get-Installation @($release)
$answers['logcat -d -v threadtime -b crash'] = "12-14 10:00:00.000  50  50 F libc    : Fatal signal 11`n12-14 10:00:00.000  60  60 F DEBUG   : Cmdline: $($release):native`n12-14 10:00:00.000  61  61 F DEBUG   : Cmdline: com.example.other"
$answers['logcat -d -v threadtime -b main -b system -b crash --uid=10400'] = "12-14 09:59:00.000  40  40 I DCP     : before the crash`n12-14 10:00:05.000  41  41 I DCP     : restarted"
$run = Invoke-Run 'crash' $answers
$crash = [IO.File]::ReadAllText((Join-Path $run.Result.Out "$release\logcat_crash.txt"))
$appLog = [IO.File]::ReadAllText((Join-Path $run.Result.Out "$release\logcat_app.txt"))
Test-Case ($crash.Contains("$($release):native") -and -not $crash.Contains('com.example') -and $appLog.Contains('before the crash') -and $appLog.Contains('restarted')) 'after a crash: the crash buffer and both pids, no other app'

$run = Invoke-Run 'debug' (Get-Installation @($app))
Test-Case ($run.Result.Code -eq 0 -and ($run.Result.Targets -join ',') -eq $app -and (Test-RunAs $run) -and $run.Summary.Contains('configuration: Debug')) 'only Debug installed: run-as is used'
$run = Invoke-Run 'x86' (Get-Installation @($x86))
Test-Case (($run.Result.Targets -join ',') -eq $x86) 'only the x86-64 package installed'

$all = Get-Installation @($release, $app, $x86)
$script:Offered = @()
$run = Invoke-Run 'choice' $all '' { param($labels) $script:Offered = @($labels); 1 }
Test-Case (($run.Result.Targets -join ',') -eq $app -and $script:Offered.Count -eq 3 -and $script:Offered[0] -like "$release - Release, version 2.0.0*") 'several packages: a numbered choice with configuration and version'
Test-Case (-not (Test-Path -LiteralPath (Join-Path $run.Result.Out $release))) 'several packages: only the chosen one is read'
$run = Invoke-Run 'every' $all '' { -1 }
Test-Case (@($run.Result.Targets).Count -eq 3) 'several packages: all of them on request'
$run = Invoke-Run 'named' $all $x86 { throw 'must not ask' }
Test-Case (($run.Result.Targets -join ',') -eq $x86) '-Package: no question'
$run = Invoke-Run 'none' (Get-Installation @())
Test-Case ($run.Result.Code -eq 1 -and -not $run.Result.Out) 'no package installed: nothing is written'

$answers = Get-Installation @($release)
$run = Invoke-Run 'partial' $answers '' $null @('logcat -d -v threadtime -b crash')
Test-Case ($run.Result.Code -eq 0 -and $run.Summary.Contains('crash buffer: Permission denied') -and $run.Result.Archive) 'a refused source is named and the rest is still collected'

$first = Invoke-Run 'numbers' (Get-Installation @($release))
$kept = Join-Path $first.Result.Out "$release\logcat_app.txt"
$before = [IO.File]::ReadAllText($kept)
$second = Invoke-Run 'numbers' (Get-Installation @($release))
Test-Case ((Split-Path $first.Result.Out -Leaf) -eq 'android_001' -and (Split-Path $second.Result.Out -Leaf) -eq 'android_002' -and [IO.File]::ReadAllText($kept) -eq $before) 'earlier collections are kept, numbered in order'

# Release log copies: what was read whole is kept, a refused or broken read is never a log.
function Get-Sessions($Run) {
    @(Get-ChildItem -LiteralPath (Join-Path $Run.Result.Out $release) | Where-Object { $_.Name -like 'dcp_android_*' } | ForEach-Object { $_.Name } | Sort-Object) -join ','
}
function Get-CopyAnswers([int]$Count) {
    $answers = Get-Installation @($release)
    $names = @(1..$Count | ForEach-Object { 'dcp_android_{0:D3}.log' -f $_ })
    $answers["exec-out ls -1 $publicLogs"] = ($names -join "`n") + "`n"
    for ($i = 1; $i -le $Count; $i++) { $answers["exec-out cat $publicLogs/$($names[$i - 1])"] = "12:00:00.000 [launcher] log $i`n" }
    return $answers
}
function Set-Denied([hashtable]$Answers, [int]$Number, [int]$Code) {
    $path = "$publicLogs/dcp_android_{0:D3}.log" -f $Number
    $Answers["exec-out cat $path"] = "cat: ${path}: Permission denied`n"
    $Answers["code exec-out cat $path"] = $Code
    $Answers["stat $path"] = 6217
}

# The Motorola Edge 30 (build 719): six copies listed, every cat refused.
foreach ($code in 1, 0) {
    $answers = Get-CopyAnswers 6
    foreach ($n in 1..6) { Set-Denied $answers $n $code }
    $run = Invoke-Run "motorola-$code" $answers
    $folder = Join-Path $run.Result.Out $release
    $held = @(Get-ChildItem -LiteralPath $folder -File | Where-Object { [IO.File]::ReadAllText($_.FullName).Contains('Permission denied') })
    Test-Case ((Get-Sessions $run) -eq '' -and $held.Count -eq 0) "refused copies (remote exit $code): no .log or .partial holds the error"
    Test-Case ($run.Summary.Contains('permission denied: io.github.dragonscrownpropc Android/data copy: 6 of 6 session logs not read (cat: ') -and
        -not $run.Summary.Contains('persistent session logs (') -and -not $run.Summary.Contains('problems: none')) "refused copies (remote exit $code): reported, never counted"
    Test-Case ($run.Result.Code -eq 0 -and (Test-Path -LiteralPath (Join-Path $folder 'logcat_app.txt'))) "refused copies (remote exit $code): the other sources are still collected"
}

$answers = Get-CopyAnswers 3
Set-Denied $answers 2 1
$run = Invoke-Run 'mixed' $answers
Test-Case ((Get-Sessions $run) -eq 'dcp_android_001.log,dcp_android_003.log' -and $run.Summary.Contains('persistent session logs (2: 2 from Android/data copy)') -and
    $run.Summary.Contains('other session logs: Android/data copy: 1 of 3')) 'partial success: the logs that arrived are kept and the refused one is named'

$answers = Get-CopyAnswers 1
$answers["adb exec-out cat $publicLogs/dcp_android_001.log"] = 'error: closed'
$run = Invoke-Run 'stderr' $answers
Test-Case ((Get-Sessions $run) -eq '' -and $run.Summary.Contains('1 of 1 session logs not read (error: closed)')) 'an adb error on stderr is a failure'

$answers = Get-CopyAnswers 1
$answers["cut exec-out cat $publicLogs/dcp_android_001.log"] = $true
$run = Invoke-Run 'cut' $answers
Test-Case ((Get-Sessions $run) -eq 'dcp_android_001.log.partial' -and $run.Summary.Contains('adb ended before the command did')) 'a command that never reported its exit code is a failure'

$answers = Get-CopyAnswers 2
$answers["code exec-out cat $publicLogs/dcp_android_001.log"] = 1
$answers["stat $publicLogs/dcp_android_002.log"] = 9000
$run = Invoke-Run 'broken' $answers
Test-Case ((Get-Sessions $run) -eq 'dcp_android_001.log.partial,dcp_android_002.log.partial' -and -not $run.Summary.Contains('persistent session logs (')) 'partial files: a non-zero exit or a short read is kept apart and not counted'

$answers = Get-CopyAnswers 1
$answers["exec-out cat $publicLogs/dcp_android_001.log"] = "12:00:00.000 [native] cat: /x: Permission denied`n"
$run = Invoke-Run 'legit' $answers
Test-Case ((Get-Sessions $run) -eq 'dcp_android_001.log') 'a real log that mentions a refused file is a log'

$downloadRoot = "/sdcard/Download/DragonsCrownProPC/Logs/$release"
$answers = Get-CopyAnswers 2
Set-Denied $answers 1 1
Set-Denied $answers 2 1
$answers["exec-out ls -1 $downloadRoot"] = "1765700000`n999`nnotes`n"
$answers["exec-out ls -1 $downloadRoot/1765700000"] = "dcp_android_001.log`ndcp_android_002.log`ndcp_android_002 (1).log`ndriver`n"
$answers["exec-out cat $downloadRoot/1765700000/dcp_android_001.log"] = "first`n"
$answers["exec-out cat $downloadRoot/1765700000/dcp_android_002.log"] = "stale`n"
$answers["exec-out cat $downloadRoot/1765700000/dcp_android_002 (1).log"] = "latest`n"
$answers["exec-out ls -1 $downloadRoot/1765700000/driver"] = "health`nselection`n"
$answers["exec-out cat $downloadRoot/1765700000/driver/health"] = "ok`n"
$run = Invoke-Run 'download' $answers
$second = Join-Path $run.Result.Out "$release\dcp_android_002.log"
Test-Case ((Get-Sessions $run) -eq 'dcp_android_001.log,dcp_android_002.log' -and [IO.File]::ReadAllText($second) -eq "latest`n" -and
    $run.Summary.Contains('persistent session logs (2: 2 from Download copy)')) 'Android/data refused: the Download copy is read'
Test-Case ($run.Summary.Contains('problems: none') -and $run.Summary.Contains('Android/data copy: 2 of 2 session logs not read')) 'a failure made up for by another source is a note'
Test-Case ($run.Summary.Contains('GPU driver records (2)') -and (Test-Path -LiteralPath (Join-Path $run.Result.Out "$release\driver\health"))) 'Release: driver records come from the copy'
Test-Case ($run.Summary.Contains('diagnostic images: pictures of the game') -and -not (Test-RunAs $run)) 'Release: diagnostic images stay private'

$script:Device = @{ Answers = @{}; Fail = @() }
$binary = [byte[]](0, 13, 10, 10, 255, 58)
$script:Device.Answers['exec-out cat /sdcard/x.bin'] = $binary
$file = Read-DeviceFile '/sdcard/x.bin' ''
Test-Case (-not $file.Error -and [Convert]::ToBase64String($file.Bytes) -eq [Convert]::ToBase64String($binary)) 'a device file keeps its bytes'
Test-Case ((Test-ToolError "run-as: package not debuggable: x`n") -and (Test-ToolError "adb: error: failed to stat`n") -and
    -not (Test-ToolError "12:00:00.000 [native] ls: x: Permission denied`n") -and -not (Test-ToolError '')) 'tool errors are told apart from log lines'

if ($script:Failures) { Write-Output "$($script:Failures) failed"; exit 1 }
Write-Output 'all Android log collection tests passed'
exit 0
