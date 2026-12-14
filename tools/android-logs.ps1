<#
.SYNOPSIS
Collects the Android development package's diagnostics from a connected device into build\logs\android\android_NNN.

.DESCRIPTION
Read-only on the device: never installs, starts, stops or uninstalls anything, never clears logcat, needs no root.
Collected for each installed development package (io.github.dragonscrownpropc.dev and .dev.x86_64):
  - every numbered session log (files/logs/dcp_android_NNN.log, read with run-as: debug packages only);
  - the package's own logcat (all of its processes, including restarted ones, selected by its uid);
  - crash-buffer entries (tombstones) and system and event lines that name the package;
  - the system's record of the package's process exits (dumpsys activity exit-info: crashes, ANRs, kills) and the
    crash reports it keeps for the package (dumpsys dropbox);
  - the GPU driver choice, crash recovery record and reported GPU (files/vulkan-driver), and diagnostic images.
Nothing else: no other application's logs, no other files of the package, no serial number; other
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
$socText = "$(Get-Property 'ro.soc.manufacturer') $(Get-Property 'ro.soc.model') ($(Get-Property 'ro.board.platform'))".Trim()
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
    "device: $deviceText", "soc: $socText", "android: $androidText", '')
$aborted = $false
foreach ($name in $targets) {
    Write-Step "Collecting $name"
    try { $report += Save-Package $name $out }
    catch {
        # What was already read stays in the summary and the archive.
        $aborted = $true
        Add-Problem 'collection failed' "$name stopped at $($_.InvocationInfo.ScriptName | Split-Path -Leaf):$($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"
    }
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
if ($aborted -or -not $sessionsSaved.Count) { exit 1 }
exit 0
