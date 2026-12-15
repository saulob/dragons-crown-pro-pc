<#
.SYNOPSIS
  Builds the signed arm64 release APK, validates it and copies it to a USB-connected Android device.
.DESCRIPTION
  Runs tools\build-android.ps1 -Configuration Release -Fex -Gpu -RequireSigned -NoDist (incremental; dist\ is untouched),
  checks that the APK is signed by the certificate pinned in android\release-certificate.txt and copies it with adb push.
  The destination is verified on the device (size, SHA-256, resolved path) and listed in Android's media index; an
  earlier copy is put back on failure. Nothing is installed, started or uninstalled: install the APK by hand.
  The signing configuration comes from outside the repository (docs\ANDROID_BUILD.md). One authorized USB device is
  chosen automatically; with several you pick one. Emulators and wireless connections are ignored.
  The build output is captured: the terminal shows its progress and a final report, and the logs are under
  build\logs\validation (latest\summary.txt).
.PARAMETER Serial
  The USB device to use (as listed by adb devices).
.PARAMETER CopyOnly
  Validates and copies the existing signed release APK without building.
.PARAMETER Destination
  The file to write on the device's shared storage, under /sdcard/ and ending in .apk.
.PARAMETER Verbose
  Prints the build output in the terminal.
.EXAMPLE
  .\tools\build-android-device.ps1
.EXAMPLE
  .\tools\build-android-device.ps1 -CopyOnly
.EXAMPLE
  .\tools\build-android-device.ps1 -Serial R5CT0000000
#>
[CmdletBinding()]
param(
    [string]$Serial,
    [switch]$CopyOnly,
    [string]$Destination = '/sdcard/Download/DragonsCrownProPC-test.apk'
)

. (Join-Path $PSScriptRoot '_common.ps1')
. (Join-Path $PSScriptRoot '_android_package.ps1')
. (Join-Path $PSScriptRoot '_android_signing.ps1')
. (Join-Path $PSScriptRoot '_android_logs.ps1')
. (Join-Path $PSScriptRoot '_android_adb.ps1')
. (Join-Path $PSScriptRoot '_android_device.ps1')
. (Join-Path $PSScriptRoot '_validation.ps1')

$showVerbose = [bool]($PSBoundParameters.ContainsKey('Verbose') -and $PSBoundParameters['Verbose'])
$VerbosePreference = 'SilentlyContinue'

$ApplicationId = 'io.github.dragonscrownpropc'
$Abi = 'arm64-v8a'
$MinSdk = 30
$ReleaseApk = Join-Path $script:RepoRoot "build\android\apk\dragons-crown-pro-pc-android-$Abi-release.apk"
$AdbTimeoutSeconds = 120
$PushTimeoutSeconds = 600
$ToolTimeoutSeconds = 120
$BuildTimeoutSeconds = 4 * 3600

$script:DeviceSerial = $null
$script:Adb = Get-Adb
if (-not $script:Adb) { Stop-Tool 'adb not found: install Android SDK platform-tools (.\tools\build-android.ps1 installs them) or put adb on PATH' }
$Java = Get-Java
if (-not $Java) { Stop-Tool 'a JDK 17 or newer is needed (winget install Microsoft.OpenJDK.21)' }
$sdk = Get-AndroidSdk
$buildToolsVersion = Get-GradleProperty 'dcp.buildToolsVersion'
$BuildToolsDir = if ($sdk) { Join-Path $sdk "build-tools\$buildToolsVersion" } else { '' }

$verifiers = New-ApkVerifiers $Java $BuildToolsDir $ToolTimeoutSeconds

$version = [regex]::Match((Get-Content -LiteralPath (Join-Path $script:RepoRoot 'CMakeLists.txt') -Raw),
    '(?m)^project\(dragons_crown_pro_pc VERSION ([0-9]+\.[0-9]+\.[0-9]+)').Groups[1].Value

$plan = @(if (-not $CopyOnly) { 'ARM64 Release + FEX + GPU signed' }) + @('Validation and transfer')
$command = 'build-android-device.ps1' + $(if ($CopyOnly) { ' -CopyOnly' })
Start-Validation 'Android build and device transfer' $command $plan $showVerbose
$exitCode = 1
try {
    $stageLog = Join-Path $script:Validation.Directory 'android-device-transfer.log'
    # A transcript, not a capture: the device question has to appear.
    $null = Start-Transcript -LiteralPath $stageLog
    try {
        $result = Invoke-AndroidDeviceDeploy @{
            Serial        = $Serial
            CopyOnly      = [bool]$CopyOnly
            Destination   = $Destination
            ApplicationId = $ApplicationId
            Abi           = $Abi
            MinSdk        = $MinSdk
            Apk           = $ReleaseApk
            OfficialApk   = Join-Path $script:RepoRoot "dist\DragonsCrownProPC-v$version-android-arm64.apk"
            PinnedDigest  = Read-ReleaseCertificatePin (Join-Path $script:RepoRoot 'android\release-certificate.txt')
            Adb           = { param($arguments) Get-AdbText $arguments }
            Push          = { param($serial, $local, $remote) Invoke-ConsoleProcess $script:Adb @('-s', $serial, 'push', $local, $remote) $PushTimeoutSeconds }
            Choose        = {
                param($devices)
                for ($i = 0; $i -lt $devices.Count; $i++) { Write-Host ('  [{0}] {1}' -f ($i + 1), (Get-DeviceLabel $devices[$i])) }
                if ([Console]::IsInputRedirected) { return -1 }
                $number = 0
                if ([int]::TryParse((Read-Host 'Device number (Enter cancels)'), [ref]$number)) { return $number - 1 }
                return -1
            }
            Signing       = { Test-ReleaseSigning $script:RepoRoot $Java }
            Build         = {
                $step = Invoke-ValidationStep 'ARM64 Release + FEX + GPU signed' 'ANDROID' (Get-BuildShell) `
                    (Get-DeviceBuildArguments (Join-Path $PSScriptRoot 'build-android.ps1')) $BuildTimeoutSeconds 'android-arm64-release.log'
                # Later stage messages must not be overwritten by the progress area.
                $script:Validation.Drawn = 0
                if ($step.Status -eq 'passed') { return 0 }
                if ($step.Code) { return $step.Code }
                return 1
            }
            Signer        = $verifiers.Signer
            Badging       = $verifiers.Badging
        }
    } finally { $null = Stop-Transcript }

    if (-not $CopyOnly -and -not (Get-ValidationResult 'ARM64 Release + FEX + GPU signed')) {
        Add-ValidationSkip 'ARM64 Release + FEX + GPU signed' 'ANDROID' 'not run' "stopped at $($result.Stage)" 'android-arm64-release.log'
    }
    if ($result.Ok) {
        $info = @(foreach ($name in 'Version', 'Build fingerprint', 'SHA-256', 'Destination', 'Media index') { "${name}: $($result.Report[$name])" })
        $null = Invoke-ValidationBlock 'Validation and transfer' 'ANDROID' {
            param($step)
            foreach ($line in $info) { $step.Info.Add($line); $line }
        } 'android-device-result.log'
    } elseif ($result.Stage.StartsWith('[3/5]')) {
        Add-ValidationSkip 'Validation and transfer' 'ANDROID' 'blocked' 'the release build failed' 'android-device-result.log'
    } else {
        $failure = "$($result.Stage) failed: $($result.Error)"
        $null = Invoke-ValidationBlock 'Validation and transfer' 'ANDROID' { throw $failure } 'android-device-result.log'
    }
    $exitCode = Complete-Validation
    Write-DeviceDeployResult $result
} finally {
    if (-not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
}
exit $exitCode
