<#
.SYNOPSIS
Collects the Android development package's diagnostics from a connected device into build\logs\android\android_NNN.

.DESCRIPTION
Read-only on the device: never installs, starts, stops or uninstalls anything, never clears logcat, needs no root.
Collected for each installed development package (io.github.dragonscrownpropc.dev and .dev.x86_64):
  - every numbered session log (files/logs/dcp_android_NNN.log, read with run-as: debug packages only);
  - the package's own logcat (all of its processes, including restarted ones, selected by its uid);
  - crash-buffer entries (tombstones) and system and event lines that name the package;
  - the system's record of the package's process exits (dumpsys activity exit-info: crashes, ANRs, kills).
Nothing else: no other application's logs, no files outside the package's logs directory, no serial number; other
packages named inside system lines are redacted.
Each run writes a new numbered directory and an archive of it next to it (android_NNN.zip), never replacing either,
and prints the paths it wrote.

.PARAMETER Serial
The device to read when several are connected (as listed by adb devices).

.PARAMETER Emulator
Read the single connected emulator (Android Emulator, BlueStacks or another adb-over-TCP device).

.PARAMETER Package
Only this package instead of every installed development package.

.EXAMPLE
.\tools\android-logs.ps1
.EXAMPLE
.\tools\android-logs.ps1 -Emulator
.EXAMPLE
.\tools\android-logs.ps1 -Serial emulator-5554
#>
param(
    [string]$Serial,
    [switch]$Emulator,
    [string]$Package
)

. (Join-Path $PSScriptRoot '_common.ps1')
. (Join-Path $PSScriptRoot '_android_logs.ps1')

$AdbTimeoutSeconds = 60
$Utf8 = New-Object System.Text.UTF8Encoding($false)

function Get-Adb {
    $sdk = Get-AndroidSdk
    foreach ($name in @('adb.exe', 'adb')) {
        if ($sdk) {
            $candidate = Join-Path (Join-Path $sdk 'platform-tools') $name
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
    }
    foreach ($name in @('adb.exe', 'adb')) {
        $onPath = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($onPath) { return $onPath.Source }
    }
    return $null
}

function ConvertTo-Argument([string]$Value) {
    if ($Value -match '[\s"]') { return '"' + ($Value -replace '"', '\"') + '"' }
    return $Value
}

# Runs adb with a time limit; stdout is kept as bytes (session logs are copied unchanged).
function Invoke-Adb([string[]]$Arguments) {
    $all = @()
    if ($script:DeviceSerial) { $all += @('-s', $script:DeviceSerial) }
    $all += $Arguments
    $info = New-Object System.Diagnostics.ProcessStartInfo($script:Adb)
    $info.Arguments = ($all | ForEach-Object { ConvertTo-Argument $_ }) -join ' '
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($info)
    $stdout = New-Object System.IO.MemoryStream
    $copy = $process.StandardOutput.BaseStream.CopyToAsync($stdout)
    $stderr = $process.StandardError.ReadToEndAsync()
    $timedOut = -not $process.WaitForExit($AdbTimeoutSeconds * 1000)
    if ($timedOut) {
        try { $process.Kill() } catch { }
        [void]$process.WaitForExit(5000)
    }
    [void]$copy.Wait(5000)
    [void]$stderr.Wait(5000)
    $result = [pscustomobject]@{
        Code     = if ($timedOut) { -1 } else { $process.ExitCode }
        Bytes    = $stdout.ToArray()
        Error    = if ($timedOut) { "timed out after $AdbTimeoutSeconds s" } elseif ($stderr.IsCompleted) { $stderr.Result.Trim() } else { '' }
    }
    $process.Dispose()
    return $result
}

function Get-AdbText([string[]]$Arguments) {
    $r = Invoke-Adb $Arguments
    return [pscustomobject]@{ Code = $r.Code; Text = $Utf8.GetString($r.Bytes); Error = $r.Error }
}

$script:Written = New-Object System.Collections.Generic.List[string]
$script:Problems = New-Object System.Collections.Generic.List[string]
$script:Notes = New-Object System.Collections.Generic.List[string]

# Kinds: permission denied, missing (a required file), collection failed (adb or the device refused the read).
function Add-Problem([string]$Kind, [string]$Text) {
    $script:Problems.Add("${Kind}: $Text")
    Write-Warn "${Kind}: $Text"
}

function Add-Note([string]$Text) { $script:Notes.Add($Text) }

function Save-Bytes([string]$Path, [byte[]]$Bytes) {
    [IO.File]::WriteAllBytes($Path, $Bytes)
    $script:Written.Add($Path)
}

# An empty result of a successful read is normal (no crash, no exit recorded): a note, not a problem.
function Save-Text([string]$Path, [string[]]$Lines, [string]$EmptyNote) {
    $Lines = @($Lines | Where-Object { $null -ne $_ })
    $text = if ($Lines.Count) { ($Lines -join "`n") + "`n" } else { '' }
    Save-Bytes $Path $Utf8.GetBytes($text)
    if (-not $Lines.Count -and $EmptyNote) { Add-Note $EmptyNote }
}

function Save-Package([string]$Name, [string]$Out) {
    $dir = Join-Path $Out $Name
    New-Item -ItemType Directory -Path $dir | Out-Null
    $summary = @("package: $Name")

    $versionLines = @(Get-TextLines (Get-AdbText @('shell', 'dumpsys', 'package', $Name)).Text |
        Where-Object { $_ -match '^\s*versionName=' } | Select-Object -First 1)
    if ($versionLines.Count) { $summary += "version: $($versionLines[0].Trim() -replace '^versionName=', '')" }

    $listing = Get-AdbText @('exec-out', 'run-as', $Name, 'ls', '-1', 'files/logs')
    $sessions = @(Get-SessionLogNames $listing.Text)
    if ($listing.Code -ne 0 -or $listing.Text -match 'not debuggable|Permission denied|No such file') {
        $reason = @(Get-TextLines ($listing.Text + "`n" + $listing.Error))
        $text = if ($reason.Count) { $reason[0] } else { "exit $($listing.Code)" }
        Add-Problem (Get-ProblemKind $text) "$Name session logs not readable with run-as: $text"
    }
    foreach ($session in $sessions) {
        $file = Invoke-Adb @('exec-out', 'run-as', $Name, 'cat', "files/logs/$session")
        if ($file.Code -ne 0) {
            Add-Problem (Get-ProblemKind $file.Error) "$Name/$session could not be read: $($file.Error)"
            continue
        }
        Save-Bytes (Join-Path $dir $session) $file.Bytes
        if ($file.Bytes.Length -eq 0) { Add-Problem 'missing' "$Name/$session is empty" }
    }
    $summary += "session logs: $($sessions.Count) ($($sessions -join ', '))"

    $diagListing = Get-AdbText @('exec-out', 'run-as', $Name, 'ls', '-1', 'files/logs/diag')
    $diagImages = if ($diagListing.Code -eq 0 -and $diagListing.Text -notmatch 'No such file|Permission denied') {
        @(Get-DiagImageNames $diagListing.Text)
    } else { @() }
    if ($diagImages.Count) {
        $diagDir = Join-Path $dir 'diag'
        New-Item -ItemType Directory -Path $diagDir | Out-Null
        foreach ($img in $diagImages) {
            $imgFile = Invoke-Adb @('exec-out', 'run-as', $Name, 'cat', "files/logs/diag/$img")
            if ($imgFile.Code -eq 0 -and $imgFile.Bytes.Length -gt 0) {
                Save-Bytes (Join-Path $diagDir $img) $imgFile.Bytes
            }
            else {
                Add-Note "$Name/diag/$img could not be read"
            }
        }
    }
    $summary += "diagnostic images: $($diagImages.Count)"

    $newest = @($sessions | ForEach-Object { Join-Path $dir $_ } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -Last 1)
    if ($newest.Count) {
        $logged = Get-LoggedBuild @(Get-TextLines ([IO.File]::ReadAllText($newest[0], $Utf8)))
        $launcherBuild = if ($logged.Launcher) { $logged.Launcher } else { 'none (an APK built before build fingerprints)' }
        $summary += "build in the newest session log: $launcherBuild"
        if ($logged.Check) { $summary += "build check in the newest session log: $($logged.Check)" }
    }
    $installedSha = ''
    $apkPath = Get-BaseApkPath (Get-AdbText @('shell', 'pm', 'path', $Name)).Text
    if ($apkPath) { $installedSha = Get-Sha256Field (Get-AdbText @('shell', 'sha256sum', $apkPath)).Text }
    if ($installedSha) { $summary += "installed APK SHA-256: $installedSha" }
    else { Add-Note "${Name}: the installed APK's SHA-256 could not be read" }
    $abi = if ($Name.EndsWith('.x86_64')) { 'x86_64' } else { 'arm64-v8a' }
    $recordPath = Join-Path $script:RepoRoot "build\android\apk\dragons-crown-pro-pc-android-$abi-debug.build.txt"
    $record = if (Test-Path -LiteralPath $recordPath -PathType Leaf) { Read-BuildRecord ([IO.File]::ReadAllText($recordPath)) } else { $null }
    $summary += Get-BuildComparison $installedSha $record

    $uid = Get-PackageUid (Get-AdbText @('shell', 'pm', 'list', 'packages', '-U', $Name)).Text $Name
    if ($uid) {
        $logcat = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'main', '-b', 'system', '-b', 'crash', "--uid=$uid")
        if ($logcat.Code -eq 0) {
            $lines = @(Get-TextLines $logcat.Text)
            Save-Text (Join-Path $dir 'logcat_app.txt') $lines "$Name logcat: no lines in the buffers"
            $summary += "logcat (uid $uid, all processes): $($lines.Count) lines"
        }
        else { Add-Problem 'collection failed' "$Name logcat --uid: $($logcat.Error)" }
    }
    else { Add-Problem 'collection failed' "$Name uid not found; its logcat was not collected" }

    # Tombstones are written by crash_dump, not under the app's uid: keep the dump processes that name the package.
    $crash = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'crash')
    if ($crash.Code -eq 0) {
        $crashLines = @(Select-ProcessGroups @(Get-TextLines $crash.Text) $Name)
        Save-Text (Join-Path $dir 'logcat_crash.txt') $crashLines "$Name crash buffer: no crash entries found"
        $summary += "crash buffer: $($crashLines.Count) lines"
    }
    else { Add-Problem 'collection failed' "$Name crash buffer: $($crash.Error)" }
    $system = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'system', '-b', 'events')
    if ($system.Code -eq 0) {
        $systemLines = @(Get-TextLines $system.Text | Where-Object { $_.Contains($Name) } |
            ForEach-Object { Protect-SystemLine $_ })
        Save-Text (Join-Path $dir 'logcat_system.txt') $systemLines "$Name system and event lines: none name the package"
        $summary += "system and event lines naming the package: $($systemLines.Count) (other packages redacted)"
    }
    else { Add-Problem 'collection failed' "$Name system and event buffers: $($system.Error)" }

    $exits = Get-AdbText @('shell', 'dumpsys', 'activity', 'exit-info', $Name)
    if ($exits.Code -eq 0) {
        Save-Text (Join-Path $dir 'exit_info.txt') @(Get-TextLines $exits.Text) "$Name exit-info: no recorded exits"
    }
    else { Add-Problem 'collection failed' "$Name exit-info: $($exits.Error)" }
    return $summary
}

$script:Adb = Get-Adb
if (-not $script:Adb) {
    Stop-Tool 'adb not found: install Android SDK platform-tools (.\tools\build-android.ps1 installs them) or put adb on PATH'
}
$script:DeviceSerial = $null
$listing = Get-AdbText @('devices', '-l')
if ($listing.Code -ne 0) { Stop-Tool "adb devices failed: $($listing.Error)" }
$devices = @(ConvertFrom-AdbDevices $listing.Text)
foreach ($d in @($devices | Where-Object { $_.State -ne 'device' })) {
    Write-Warn "$($d.Serial): $($d.State) (unlock the device and accept the USB debugging prompt)"
}
$choice = Select-AdbDevice $devices $Serial ([bool]$Emulator)
if (-not $choice.Device) {
    foreach ($d in $devices) { Write-Host "  $($d.Line)" }
    Stop-Tool "$($choice.Error). Examples: .\tools\android-logs.ps1 -Serial <serial>, .\tools\android-logs.ps1 -Emulator"
}
if ($choice.Note) { Write-Warn "$($choice.Note) ($($choice.Device.Serial))" }
$device = $choice.Device
$script:DeviceSerial = $device.Serial

function Get-Property([string]$Name) { (Get-AdbText @('shell', 'getprop', $Name)).Text.Trim() }
$kind = if ($device.Virtual) { 'emulator' } else { 'physical device' }
$deviceText = "$(Get-Property 'ro.product.manufacturer') $(Get-Property 'ro.product.model') ($kind)"
$androidText = "$(Get-Property 'ro.build.version.release') (API $(Get-Property 'ro.build.version.sdk')), abis $(Get-Property 'ro.product.cpu.abilist')"
Write-Step "Device: $deviceText, Android $androidText"

$installed = @(Get-InstalledDevPackages (Get-AdbText @('shell', 'pm', 'list', 'packages', 'io.github.dragonscrownpropc')).Text)
$targets = @(Get-CollectionTargets $installed $Package)
if (-not $targets.Count) {
    Stop-Tool "no Dragon's Crown Pro PC development package is installed ($($script:AndroidDevPackages -join ', '))"
}
if ($Package -and $installed -notcontains $Package) { Write-Warn "$Package is not listed as installed; trying anyway" }

$out = New-NumberedCollection (Join-Path $script:RepoRoot 'build\logs\android')
if (-not $out) { Stop-Tool 'no free collection number under build\logs\android' }
$report = @("Dragon's Crown Pro PC Android diagnostics", "collected: $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss zzz'))",
    "device: $deviceText", "android: $androidText", '')
foreach ($name in $targets) {
    Write-Step "Collecting $name"
    $report += Save-Package $name $out
    $report += ''
}
$sessionsSaved = @($script:Written | Where-Object {
        @(Get-SessionLogNames (Split-Path -Leaf $_)).Count -and (Get-Item -LiteralPath $_).Length -gt 0 })
if (-not $sessionsSaved.Count) { Add-Problem 'missing' 'no session log was collected' }
$report += 'files:'
foreach ($path in $script:Written) {
    $report += ('  {0}  {1} bytes  sha256 {2}' -f $path.Substring($out.Length + 1), (Get-Item -LiteralPath $path).Length,
        (Get-FileSha256 $path))
}
if ($script:Notes.Count) { $report += @('', 'notes:') + @($script:Notes | ForEach-Object { "  $_" }) }
$report += @('', $(if ($script:Problems.Count) { 'problems:' } else { 'problems: none' }))
if ($script:Problems.Count) { $report += @($script:Problems | ForEach-Object { "  $_" }) }
$summaryPath = Join-Path $out 'summary.txt'
[IO.File]::WriteAllText($summaryPath, (($report -join "`n") + "`n"), $Utf8)
$archive = $null
try { $archive = New-DiagnosticsArchive $out }
catch { Write-Warn "collection failed: the archive was not written: $($_.Exception.Message)" }
if (-not $archive) { Write-Warn "no archive written next to $out (the name is taken or archiving failed)" }

Write-Host ''
Write-Host 'Collected:'
foreach ($path in @($script:Written) + @($summaryPath)) { Write-Host "  $path" }
if ($archive) { Write-Host "Archive: $archive" }
if (-not $sessionsSaved.Count) { exit 1 }
exit 0
