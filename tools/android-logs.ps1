<#
.SYNOPSIS
Collects the Android package's diagnostics (Release or Debug) from a connected device into build\logs\android\android_NNN.

.DESCRIPTION
Read-only on the device: never installs, starts, stops or uninstalls anything, never clears logcat, needs no root, and
works whether or not the game is running. Collected for the installed package (a numbered choice when several are):
  - numbered session logs: with run-as (Debug), or from the adb-readable copy under Android/data (Release);
  - diagnostic logs the player exported to Download with "Export diagnostic log";
  - the package's own logcat (all of its processes, selected by its uid), crash-buffer entries (tombstones) and system
    and event lines that name the package;
  - the system's process exit history (dumpsys activity exit-info) and kept crash reports (dumpsys dropbox);
  - Debug only: the GPU driver records (files/vulkan-driver) and diagnostic images.
No other application's logs and no serial number; credentials and other packages named in system lines are redacted.
Each run writes a new numbered directory and an archive of it (android_NNN.zip), never replacing either.

.PARAMETER Serial
The device to read when several are connected (as listed by adb devices).

.PARAMETER Emulator
Read the single connected emulator (Android Emulator, BlueStacks or another adb-over-TCP device).

.PARAMETER Package
Read this application ID without asking.

.EXAMPLE
.\tools\android-logs.ps1
.EXAMPLE
.\tools\android-logs.ps1 -Package io.github.dragonscrownpropc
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
. (Join-Path $PSScriptRoot '_android_adb.ps1')

$AdbTimeoutSeconds = 60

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

$header = @("device: $deviceText", "soc: $socText", "android: $androidText")
$choose = {
    param($labels)
    Write-Host 'Several packages are installed:'
    for ($i = 0; $i -lt $labels.Count; $i++) { Write-Host "  $($i + 1). $($labels[$i])" }
    try { ConvertFrom-ChoiceText (Read-Host "Package (1-$($labels.Count), Enter for all)") $labels.Count }
    catch {
        Write-Warn 'no interactive input: collecting all of them (-Package picks one)'
        -1
    }
}
exit (Invoke-LogCollection $Package $choose $header).Code
