# One headless boot of a real game build (dragons_crown_pro.exe --headless): Null renderer, no window, audio or
# controllers, a throwaway user folder with no keys.json and no save unless -SeedSave gives one to copy. Passes only when
# the boot reports the title with the system font, the save data check and SYSTEMMSG read, a second of frames after the
# title, no failed read, and the process ended by itself. Game files and the seed save are only read. A failed boot keeps
# its log in build\test-runtime\headless-failures.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Name,
    [Parameter(Mandatory)][string]$Exe,
    [Parameter(Mandatory)][string]$Image,
    [Parameter(Mandatory)][string]$App0,
    [ValidateSet('default', 'english', 'japanese')][string]$Voice = 'default',
    [ValidateSet(0, 1)][int]$SkipIntro = 1,
    [string]$Resolution = 'native',
    [switch]$OriginalArchives,
    # A savedata\1\<title id> folder copied into the throwaway user folder; the boot must mount it as existing.
    [string]$SeedSave = '',
    # Where stage/Interface.ftx is stored in DRACRO.CPK as served (hex offset, bytes): its first read must fall inside.
    [string]$InterfaceOffset = '',
    [uint64]$InterfaceBytes = 0,
    # The native opening (Skip Intro off) reaches the title after about 100 s.
    [ValidateRange(10, 150)][int]$TimeoutSeconds = 90
)

$ErrorActionPreference = 'Stop'
$script:failures = 0
$script:reasons = New-Object System.Collections.Generic.List[string]
function Check([bool]$Passed, [string]$What) {
    if (-not $Passed) {
        $script:failures++
        $script:reasons.Add($What)
        Write-Host "FAIL: $Name`: $What"
    }
}

foreach ($path in $Exe, (Join-Path $Image 'boot.bin'), $App0) {
    if (-not (Test-Path -LiteralPath $path)) { Write-Host "FAIL: $Name`: $path does not exist"; exit 1 }
}
if ($SeedSave -and -not (Test-Path -LiteralPath (Join-Path $SeedSave 'SAVEDATA00'))) {
    Write-Host "FAIL: $Name`: the seed save $SeedSave has no SAVEDATA00"
    exit 1
}

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$work = [IO.Path]::GetFullPath((Join-Path $tempRoot ("dcp-headless-boot-" + [guid]::NewGuid().ToString('N'))))
if (-not $work.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -or $work.Length -le $tempRoot.Length + 18) {
    Write-Host "FAIL: $Name`: the work folder $work is not inside $tempRoot"
    exit 1
}
$user = Join-Path $work 'user'
$logs = Join-Path $work 'logs'
$log = Join-Path $logs 'headless.log'
New-Item -ItemType Directory -Force -Path $user, $logs | Out-Null
if ($SeedSave) {
    $saves = Join-Path $user 'savedata\1'
    New-Item -ItemType Directory -Force -Path $saves | Out-Null
    Copy-Item -LiteralPath $SeedSave -Destination $saves -Recurse
}
@(
    '# headless boot test',
    "render_resolution = $Resolution",
    "voice_language = $Voice",
    "skip_intro = $SkipIntro",
    'online_enabled = 0',
    'show_launcher = 0'
) | Set-Content -LiteralPath (Join-Path $user 'dcp.ini') -Encoding ascii

$arguments = @((Join-Path $Image 'boot.bin'), '--app0', $App0, '--user', $user, '--logs', $logs, '--log', $log,
               '--headless', '--timeout', "$TimeoutSeconds")
if ($OriginalArchives) { $arguments += '--headless-original-archives' }
$info = New-Object System.Diagnostics.ProcessStartInfo
$info.FileName = $Exe
$info.Arguments = ($arguments | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join ' '
$info.WorkingDirectory = Split-Path -Parent $Exe
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$process = [System.Diagnostics.Process]::Start($info)
$ended = $process.WaitForExit(($TimeoutSeconds + 20) * 1000)
if (-not $ended) {
    $process.Kill()
    $process.WaitForExit()
}
$code = $process.ExitCode
$process.Dispose()

$lines = if (Test-Path -LiteralPath $log) { @(Get-Content -LiteralPath $log) } else { @() }
function Find([string]$Pattern) { @($lines | Where-Object { $_ -match $Pattern }) }
function Milestone([string]$Which) { (Find "^Headless boot: milestone $Which at \d+ ms").Count -gt 0 }

Check $ended "the process did not end within $($TimeoutSeconds + 20) s and was stopped by this script"
Check ($lines.Count -gt 0) 'no log was written'
Check ((Find '^Renderer: headless, Null renderer').Count -eq 1) 'the Null renderer did not start'
Check ((Find '^Headless boot: trace on').Count -eq 1) 'the boot trace did not start'
if ($OriginalArchives) {
    Check ((Find '^Headless boot: .* served as before its block patch').Count -gt 0 -or
           -not (Test-Path -LiteralPath (Join-Path $App0 'DRACRO.CPK.undo'))) 'the original archive view was not served'
}
if ($SeedSave) {
    Check ((Find "^Runtime: save data 'SAVEDATA00' mounted at /savedata0 \(existing").Count -gt 0) 'the seed save was not mounted as existing'
}
foreach ($which in 'guest_entry', 'system_text_read', 'system_font', 'save_check', 'title') {
    Check (Milestone $which) "the boot did not reach $which"
}
$failuresLine = Find '^Headless boot: files .* read_failures=(\d+)$' | Select-Object -Last 1
Check ($failuresLine -and $failuresLine -match 'read_failures=0$') 'a guest read failed'
$renderer = Find '^Headless boot: renderer flips=(\d+)' | Select-Object -Last 1
Check ($renderer -and [uint64]([regex]::Match($renderer, 'flips=(\d+)').Groups[1].Value) -gt 0) 'no frame was flipped'
if ($Voice -ne 'default') {
    $resources = Find '^Headless boot: (\d+) resources asked for, .* loads in flight (-?\d+)$' | Select-Object -Last 1
    Check ([bool]$resources) 'the resource requests were not observed'
}
if ($InterfaceOffset) {
    $begin = [Convert]::ToUInt64(($InterfaceOffset -replace '^0x', ''), 16)
    $read = Find '^Headless boot: read stage/Interface\.ftx \(/app0/DRACRO\.CPK \+0x([0-9a-f]+)\)' | Select-Object -First 1
    $at = if ($read) { [Convert]::ToUInt64([regex]::Match($read, '\+0x([0-9a-f]+)\)').Groups[1].Value, 16) } else { $null }
    Check ($null -ne $at -and $at -ge $begin -and $at -lt $begin + $InterfaceBytes) `
        "stage/Interface.ftx was not read from its entry at 0x$('{0:x}' -f $begin) ($InterfaceBytes bytes)$(if ($read) { ": $read" })"
}
Check ((Find '^Headless boot: PASS title reached, \d+ frames after it$').Count -eq 1 -and $code -eq 0) "the boot did not end at the title (exit code $code)"

# Why a boot that never reached the title stopped, from what its log shows.
function Get-StopCause {
    if (-not $ended) { return "no exit after $($TimeoutSeconds + 20) s: the in-process watchdog did not end it (script timeout)" }
    if ((Find '^Headless boot: FAIL title created').Count) { return "watchdog timeout after $TimeoutSeconds s: the title was created but the frames stopped" }
    if (-not (Find '^Headless boot: FAIL title not reached').Count) {
        if ($code -eq 0) { return 'the process ended with exit code 0 without a PASS line' }
        return "the process ended early with exit code $code (no watchdog report: a crash or a startup failure, see the log)"
    }
    $cause = "watchdog timeout after $TimeoutSeconds s"
    $noSave = (Find "^Runtime: save data mount 'SAVEDATA00' failed \(error=0x809f0008").Count -gt 0
    $created = (Find "^Runtime: save data 'SAVEDATA00' mounted at /savedata0 \(created\)").Count -gt 0
    if ((Milestone 'save_check') -and $noSave -and -not $created -and -not (Find '^Save data: startup save hook installed').Count) {
        $cause += ": no save, and this build has no startup save hook, so the game stops at its own first-run save step, which waits for the player (give the test a save with -SeedSave)"
    }
    $cause
}

if ($script:failures -gt 0) {
    $reached = @('guest_entry', 'system_font', 'save_check', 'title' | Where-Object { Milestone $_ })
    $last = if ($reached.Count) { $reached[-1] } else { 'none' }
    $kept = $log
    $evidence = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\test-runtime\headless-failures'
    if (Test-Path -LiteralPath $log) {
        New-Item -ItemType Directory -Force -Path $evidence | Out-Null
        $kept = Join-Path $evidence ("{0}-{1}.log" -f ($Name -replace '[^A-Za-z0-9.-]+', '-'), (Get-Date -Format 'yyyyMMdd-HHmmss'))
        Copy-Item -LiteralPath $log -Destination $kept
    }
    Write-Host "$Name`: FAILED"
    Write-Host "  log: $kept"
    Write-Host "  work folder kept: $work"
    Write-Host "  exit code: $code$(if (-not $ended) { ' (stopped by this script)' })"
    Write-Host "  last milestone: $last"
    Write-Host "  cause: $(Get-StopCause)"
    Write-Host '  boot report:'
    $lines | Where-Object { $_ -match '^(Headless boot: (report|milestone|files|last read|\d+ resources|resource requests|renderer|guest threads|thread|FAIL)|Skip Intro|Save data|Runtime: save data|Font|File: read failed|STOP|DCP: game build)' } |
        Select-Object -Last 80 | ForEach-Object { Write-Host "    $_" }
    exit $(if ($code -ne 0) { $code } else { 1 })
}
Remove-Item -LiteralPath $work -Recurse -Force
Write-Host "OK $Name`: title reached ($((Find '^Headless boot: milestone title at').Trim()); $((Find '^Headless boot: PASS').Trim()))"
exit 0
