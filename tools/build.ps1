<#
.SYNOPSIS
  Builds dragons_crown_pro.exe and, on Windows, trg-updater.exe incrementally (MSYS2 CLANG64, CMake + Ninja). -Run launches it.
.DESCRIPTION
  Reuses what is current and updates only what is stale: the video core dependencies (gpu\deps.txt), the pinned ANGLE
  runtime (gpu\angle-runtime.txt, cached in cache\deps), the CMake configuration and, once the game is installed, its boot
  image (build\image\v1.03). Every DLL the game loads ends up beside it.
  The game is installed from the launcher (Play page, Install game...), as in a release.
  Each run writes one consolidated log, build\logs\build\build_NNN.log (next number, never reused): the
  configuration, incremental or complete mode, start and end, every tool's output and the result.
  The terminal shows one progress area and a report; the full output also goes to build\logs\validation\latest
  (summary.txt, validation.log).
.PARAMETER Verbose
  Prints every tool's output in the terminal, as -Run does.
.PARAMETER Run
  Launches the loader that was just built and stays attached until the game is closed. The launcher opens first
  when its rules say so (docs\LAUNCHER.md). Logs to build\logs\dragons_crown_pro_NNN.log.
.PARAMETER Clean
  Deletes build\cmake first (the installed game, the boot image and the logs are kept).
.PARAMETER Configuration
  RelWithDebInfo for development or Release for packaging.
.PARAMETER KeepImage
  Leaves the prepared boot image alone.
.PARAMETER CheckImports
  Diagnostic: with -Run, lists the PS4 imports the runtime lacks instead of running the game.
.PARAMETER TimeoutSeconds
  Diagnostic for automated tests only: with -Run, kills the loader after this many seconds (and skips the launcher).
.PARAMETER LoaderArgs
  Extra arguments for dragons_crown_pro.exe (with -Run).
.EXAMPLE
  .\tools\build.ps1
  .\tools\build.ps1 -Run
#>
[CmdletBinding()]
param(
    [switch]$Run,
    [switch]$Clean,
    [ValidateSet('RelWithDebInfo', 'Release')][string]$Configuration = 'RelWithDebInfo',
    [switch]$KeepImage,
    [switch]$CheckImports,
    [int]$TimeoutSeconds = 0,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$LoaderArgs = @()
)

. (Join-Path $PSScriptRoot '_common.ps1')
$showVerbose = [bool]($PSBoundParameters.ContainsKey('Verbose') -and $PSBoundParameters['Verbose'])
$VerbosePreference = 'SilentlyContinue'
if (-not ($env:DCP_VALIDATION_CHILD -or $env:CI -or $showVerbose -or $Run -or $CheckImports)) {
    . (Join-Path $PSScriptRoot '_validation.ps1')
    exit (Invoke-CompactScript $PSCommandPath $PSBoundParameters "Windows build ($Configuration)" 'Windows build' 'WINDOWS' 'windows-build.log' $false $true)
}
if (-not $env:DCP_BUILD_GUARD) { Invoke-GuardedBuild $PSCommandPath $PSBoundParameters; exit $LASTEXITCODE }
$version = '1.03'
$config = $Configuration
$root = $script:RepoRoot
$buildDir = Join-Path $root 'build\cmake\clang64'
$loader = Join-Path $buildDir 'bin\dragons_crown_pro.exe'
$view = Join-Path $root "game\prepared\v$version"
$marker = Join-Path $view '.dcp_view.json'
$image = Join-Path $root "build\image\v$version"
$loadExecExit = 30 # dragons_crown_pro: sceSystemServiceLoadExec ended the process

# Rebuilt when the game was installed again or the boot image builder changed.
function Test-ImageCurrent {
    $newest = (Get-Item -LiteralPath $marker).LastWriteTime
    foreach ($source in 'launcher\boot_image.cpp', 'launcher\game_profile.h', 'launcher\atlas_signatures.cpp', 'src\character_highlight_core.h') {
        $time = (Get-Item -LiteralPath (Join-Path $root $source)).LastWriteTime
        if ($time -gt $newest) { $newest = $time }
    }
    foreach ($name in 'boot.bin', 'content.bin', 'image.json', 'atlas-signatures.txt') {
        if ($name -eq 'atlas-signatures.txt' -and -not (Test-Path -LiteralPath (Join-Path $view 'DRACRO.CPK'))) { continue }
        $file = Join-Path $image $name
        if (-not (Test-Path -LiteralPath $file) -or (Get-Item -LiteralPath $file).LastWriteTime -lt $newest) { return $false }
    }
    return $true
}

trap {
    Write-Host "error: $($_.Exception.Message)" -ForegroundColor Red
    Stop-BuildLog 1
    break
}
Start-BuildLog 'dragons_crown_pro' $config $(if ($Clean) { 'complete (clean)' } else { 'incremental' })

$tc = Resolve-Toolchain 'auto'
$env:PATH = "$($tc.Bin);$env:PATH"
Write-Step "Toolchain clang64 ($($tc.Bin)), $config"

Sync-GpuDependencies
$angleRuntime = Sync-AngleRuntime $tc.Bin

if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    Write-Step 'Cleaning build\cmake'
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}
$cache = Join-Path $buildDir 'CMakeCache.txt'
$configured = (Test-Path -LiteralPath (Join-Path $buildDir 'build.ninja')) -and (Test-Path -LiteralPath $cache) -and
    (Select-String -Path $cache -SimpleMatch "CMAKE_BUILD_TYPE:STRING=$config" -Quiet)
if (-not $configured) {
    Write-Step 'Configuring'
    $code = Invoke-Logged 'cmake' @('-S', $root, '-B', $buildDir, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$config", '-DCMAKE_C_COMPILER=clang')
    if ($code -ne 0) { Stop-Tool 'CMake configuration failed' }
}
Write-Step 'Building'
$code = Invoke-Logged 'ninja' @('-C', $buildDir, 'dragons_crown_pro', 'trg-updater')
if ($code -ne 0) { Stop-Tool 'Build failed' }
if (-not (Test-Path -LiteralPath $loader)) { Stop-Tool "Missing $loader" }
$buildIdFile = Join-Path $buildDir 'generated\dcp_build_id.txt'
if (Test-Path -LiteralPath $buildIdFile) { Get-Content -LiteralPath $buildIdFile | ForEach-Object { Write-Host $_ } }
Install-GameRuntime $loader $angleRuntime $tc.Bin

if (-not $KeepImage -and -not (Test-Path -LiteralPath $marker)) {
    Write-Warn 'The game is not installed yet: start the game and use Install game... on the launcher''s Play page.'
}
elseif (-not $KeepImage -and -not (Test-ImageCurrent)) {
    Write-Step 'Updating the boot image'
    # The call operator waits for a Windows-subsystem program only when its output is piped.
    & $loader --prepare-image $view $image | ForEach-Object { Write-Host "$_" }
    if ($LASTEXITCODE -ne 0) { Stop-Tool 'Boot image build failed' }
}
Write-Host ''
Write-Host "Built $loader" -ForegroundColor Green
Stop-BuildLog 0
if (-not $Run) { exit 0 }

$running = @(Get-Process dragons_crown_pro -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $loader })
if ($running.Count -gt 0) {
    Write-Warn "dragons_crown_pro.exe is already running (PID $($running.Id -join ', ')); not launching another copy."
    exit 0
}
# The loader finds the game, the boot image, user\ and build\logs by itself in this tree.
$arguments = @()
if ($CheckImports) { $arguments += '--check-imports' }
if ($TimeoutSeconds -gt 0) { $arguments += '--dcp-skip-launcher' }
$arguments += $LoaderArgs
Push-Location (Split-Path $loader -Parent)
try {
    if ($TimeoutSeconds -gt 0) {
        $process = Start-Process -FilePath $loader -ArgumentList $arguments -NoNewWindow -PassThru
        $null = $process.Handle # keeps the exit code readable after the process ends
        if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
            Write-Warn "Stopping dragons_crown_pro.exe after $TimeoutSeconds seconds"
            $process.Kill()
            $process.WaitForExit()
        }
        $code = $process.ExitCode
    }
    else {
        # A Windows-subsystem program is not waited for by the call operator.
        $start = @{ FilePath = $loader; NoNewWindow = $true; Wait = $true; PassThru = $true }
        if ($arguments.Count -gt 0) { $start.ArgumentList = $arguments }
        $code = (Start-Process @start).ExitCode
    }
}
finally {
    Pop-Location
}
Write-Host "dragons_crown_pro.exe exit code $code"
if ($code -eq $loadExecExit) { Write-Host 'The game requested sceSystemServiceLoadExec (see the LoadExec lines above).' }
exit $code
