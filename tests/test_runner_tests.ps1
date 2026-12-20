# Checks of tools\_test_runner.ps1 with synthetic steps: small console programs that meet through files in a temporary folder,
# so what may overlap and what may not is proven without relying on how long anything takes.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '..\tools\_test_history.ps1')
. (Join-Path $PSScriptRoot '..\tools\_progress.ps1')
. (Join-Path $PSScriptRoot '..\tools\_test_runner.ps1')
. (Join-Path $PSScriptRoot '..\tools\_headless_helpers.ps1')
$failures = 0
$checks = 0
$output = New-Object System.Collections.Generic.List[string]

function Check([bool]$condition, [string]$what) {
    $script:checks++
    if (-not $condition) { $script:failures++; Write-Output "FAIL $what" }
}

# What the runner prints is kept, and part of what is checked.
function Write-Host($Object = '', $ForegroundColor = $null, [switch]$NoNewline) {
    $script:output.Add("$Object")
    if ("$Object" -like '    waiting for *') { [IO.File]::WriteAllText((Join-Path $work 'main-waits.mark'), 'x') }
}
function Write-Step([string]$Text) { $script:output.Add("==> $Text") }

$work = Join-Path ([IO.Path]::GetTempPath()) "dcp-test-runner-$PID"
New-Item -ItemType Directory -Force -Path $work | Out-Null
$buildDir = $work
$shell = (Get-Process -Id $PID).Path

# A step that runs PowerShell code in the temporary folder: Enter/Leave hold a named resource nobody else may hold.
function New-Synthetic([string]$Key, [string]$Code, [string]$Lane = 'main', [switch]$Timing, [switch]$Final, [switch]$Parity, $Nominal = $null) {
    $file = Join-Path $work ("$Key.ps1" -replace ' ', '_')
    $prelude = @'
$ErrorActionPreference = 'Stop'
function Enter([string]$Name) { [IO.File]::Open((Join-Path $PSScriptRoot "$Name.lock"), 'CreateNew', 'Write', 'None') }
function Leave($Stream, [string]$Name) { $Stream.Dispose(); Remove-Item -LiteralPath (Join-Path $PSScriptRoot "$Name.lock") }
function Mark([string]$Name) { [IO.File]::WriteAllText((Join-Path $PSScriptRoot "$Name.mark"), 'x') }
function Seen([string]$Name) { Test-Path -LiteralPath (Join-Path $PSScriptRoot "$Name.mark") }
function Await([string]$Name) { $until = [DateTime]::UtcNow.AddSeconds(20); while (-not (Seen $Name)) { if ([DateTime]::UtcNow -gt $until) { throw "$Name never happened" }; [Threading.Thread]::Sleep(20) } }
'@
    [IO.File]::WriteAllText($file, "$prelude`n$Code`nexit 0`n")
    $command = { [pscustomobject]@{ Skip = ''; File = $shell; Arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $file) } }.GetNewClosure()
    Test-Step "synthetic $Key" -Command $command -Key $Key -Lane $Lane -Timing:$Timing -Final:$Final -Parity:$Parity -Nominal $Nominal
}

function Start-Run($Tests, [bool]$Parallel) {
    Get-ChildItem -LiteralPath $work -File | Where-Object { $_.Extension -in '.lock', '.mark' } | Remove-Item -Force
    $script:output.Clear()
    $script:captured = @{}
    $script:skipped = @{}
    $script:exitCodes = @{}
    $script:failed = New-Object System.Collections.Generic.List[string]
    $script:parityFailed = New-Object System.Collections.Generic.List[string]
    $script:Lanes.Clear()
    $script:FinishedRuns.Clear()
    $script:mode = 'synthetic'
    $script:BuildSeconds = 0
    $script:Clock = [Diagnostics.Stopwatch]::StartNew()
    $script:History = New-TestHistory (Join-Path $work 'history\timings.json')
    $groups = @($Tests | ForEach-Object { New-ProgressGroup (Get-TestName $_) $_.Platform $(if ($Parallel) { $_.Lane } else { 'main' }) ([int]($Parallel -and ($_.Timing -or $_.Final))) $_.Nominal })
    $script:Progress = New-ProgressReporter $groups 0 $false { param([string]$Text, [bool]$NoNewline) Write-Host $Text } 3600
    Invoke-TestList $Tests $Parallel
}

function State([string]$Name) { (Get-ProgressGroup $script:Progress $Name).State }

try {
    # The whole schedule: overlap where it is allowed, and never where it is not.
    $tests = @(
        (New-Synthetic 'm1' "Mark 'm1-runs'; Await 'e1-runs'; Await 'l1-runs'; `$s = Enter 'main'; 'm1 line'; Leave `$s 'main'; Mark 'm1-done'"),
        (New-Synthetic 'e1' "Mark 'e1-runs'; `$s = Enter 'save-editor-folder'; Await 'm1-runs'; Await 'l1-runs'; Await 'm2-done'; foreach (`$i in 1..40) { if (Seen 't1-runs') { throw 't1 did not wait' }; [Threading.Thread]::Sleep(20) }; 'e1 first'; 'GROUP|e1|PASS'; Leave `$s 'save-editor-folder'; Mark 'e1-done'" 'editor'),
        (New-Synthetic 't1' "Mark 't1-runs'; if (-not (Seen 'e1-done')) { throw 'the editor lane was still running' }; if (-not (Seen 'm2-done')) { throw 'before the main list' }; `$s = Enter 'main'; 't1 line'; Leave `$s 'main'; Mark 't1-done'" 'main' -Timing),
        (New-Synthetic 'l1' "Mark 'l1-runs'; `$s = Enter 'wsl'; Await 'm1-runs'; Await 'e1-runs'; 'l1 line'; Leave `$s 'wsl'; Mark 'l1-done'" 'linux'),
        (New-Synthetic 'l2' "if (-not (Seen 'l1-done')) { throw 'l1 and l2 share a lane' }; `$s = Enter 'wsl'; Await 't1-done'; '12 checks, 0 failed'; Leave `$s 'wsl'; Mark 'l2-done'" 'linux'),
        (New-Synthetic 'm2' "if (-not (Seen 'm1-done')) { throw 'the main list is sequential' }; `$s = Enter 'main'; 'm2 line'; Leave `$s 'main'; Mark 'm2-done'"),
        (New-Synthetic 'f1' "foreach (`$n in 'e1', 'l1', 'l2', 't1', 'm2') { if (-not (Seen `"`$n-done`")) { throw `"`$n had not finished`" } }; 'f1 line'" 'main' -Final)
    )
    Start-Run $tests $true
    Check ($failed.Count -eq 0) "every group passes (failed: $($failed -join ', '); $($output -join ' / '))"
    Check (@($script:Progress.Groups | Where-Object { $_.State -ne 'PASS' }).Count -eq 0) 'and is accounted for'
    Check ($script:LiveNative.Count -eq 0) 'no process is left'
    $text = $output -join "`n"
    foreach ($test in $tests) { Check (@($output | Where-Object { $_ -match "^==> (Running the|Finished in the background:) synthetic $($test.Key)`$" }).Count -eq 1) "$($test.Key) is announced once" }
    foreach ($name in 'e1', 'l1', 'l2') {
        $at = $output.IndexOf("==> Finished in the background: synthetic $name")
        Check ($at -ge 0 -and $output.GetRange($at, $output.Count - $at).IndexOf('    PASS') -le 2) "$name's result follows its heading"
    }
    Check ($text.Contains("GROUP|e1|PASS`n    PASS") -and -not $text.Contains('e1 first')) 'a passing background group prints its result lines, whole'
    Check ($captured['e1'] -contains 'e1 first') 'and keeps all of its output'
    $running = @($output | Where-Object { $_ -match '^==> Running the synthetic ' } | ForEach-Object { $_.Split(' ')[-1] }) -join ' '
    Check ($running -eq 'm1 m2 t1 f1') "main list order: $running"
    Check ((Get-ProgressGroup $script:Progress 'l2').Checks -eq 12) 'the check count of a background group'
    Check ((Save-TestHistory $script:History) -and (New-TestHistory $script:History.Path).Groups.Count -eq 7) 'every pass has a duration'
    Check ((New-TestHistory $script:History.Path).Groups.ContainsKey('windows|synthetic|l2')) 'stored under platform, mode and group'

    # A failure in a lane: its whole output, its exit code, and the rest of the lane still runs.
    $tests = @(
        (New-Synthetic 'ok' "Await 'bad-done'; 'ok'"),
        (New-Synthetic 'bad' "'hidden detail'; [Console]::Error.WriteLine('on the error stream'); 'FAIL line 7'; Mark 'bad-done'; exit 3" 'linux' -Parity),
        (New-Synthetic 'next' "'next'" 'linux'),
        (Test-Step 'synthetic skipped' -Command { Skipped 'no such platform' } -Key 'Linux skipped' -Lane 'linux'),
        (Test-Step 'synthetic missing' -Command { [pscustomobject]@{ Skip = ''; File = (Join-Path $work 'no-such-program.exe'); Arguments = @() } } -Key 'missing' -Lane 'linux')
    )
    Remove-Item -LiteralPath (Join-Path $work 'history') -Recurse -Force
    Start-Run $tests $true
    Check (($failed -join ' ') -eq 'bad missing' -and ($parityFailed -join ' ') -eq 'bad' -and $exitCodes['bad'] -eq 3) "only the failures fail ($($failed -join ' '))"
    $at = $output.IndexOf('==> Finished in the background: synthetic bad')
    $block = $output.GetRange($at, [Math]::Min(6, $output.Count - $at)) -join "`n"
    foreach ($part in 'hidden detail', 'on the error stream', 'FAIL line 7', '    FAIL: bad (exit code 3, 0x00000003)') { Check ($block.Contains($part)) "the failed group shows '$part'" }
    Check ((State 'next') -eq 'PASS' -and (State 'Linux skipped') -eq 'SKIPPED' -and (State 'missing') -eq 'FAIL' -and $skipped['Linux skipped'] -eq 'no such platform') 'the lane goes on after a failure'
    Check ($output -contains '    SKIPPED: no such platform') 'a skip names its reason'
    $logs = Join-Path $work 'history\failures'
    $badLog = @(Get-Content -LiteralPath (Join-Path $logs 'bad.log') -ErrorAction SilentlyContinue)
    Check ($badLog.Count -gt 0 -and $badLog[0].StartsWith('# bad (exit code 3, 0x00000003)') -and ($badLog -contains 'hidden detail') -and ($badLog -contains 'FAIL line 7')) 'a failed group keeps its whole output, hidden lines included'
    Check (@(Get-ChildItem -LiteralPath $logs -File).Name -notcontains 'ok.log' -and @(Get-ChildItem -LiteralPath $logs -File).Name -notcontains 'next.log') 'a group that passed leaves no failure log'
    Check (@($output -like '    output kept in *bad.log').Count -eq 1) 'the failure names where its output is kept'
    $null = Save-TestHistory $script:History
    $stored = @((New-TestHistory $script:History.Path).Groups.Keys | Sort-Object) -join ' '
    Check ($stored -eq 'windows|synthetic|next windows|synthetic|ok') "only passes are timed: $stored"

    # The same steps one after another.
    $tests = @(
        (New-Synthetic 'a' "`$s = Enter 'alone'; 'a'; Leave `$s 'alone'" 'linux'),
        (New-Synthetic 'b' "`$s = Enter 'alone'; 'b'; Leave `$s 'alone'" 'editor'),
        (New-Synthetic 'c' "`$s = Enter 'alone'; '@@dcp-progress checks=5 total=10 estimate=1 detail=half'; 'c'; Leave `$s 'alone'" 'main' -Timing)
    )
    Start-Run $tests $false
    Check ($failed.Count -eq 0 -and $script:Lanes.Count -eq 0 -and (@($script:Progress.Groups | ForEach-Object { $_.Start }) -join ' ') -eq (@($script:Progress.Groups | ForEach-Object { $_.Start } | Sort-Object) -join ' ')) 'sequential mode keeps the list order'
    Check ((Get-ProgressGroup $script:Progress 'c').Checks -eq 5 -and -not ($captured['c'] -match 'dcp-progress')) 'progress lines feed the display and stay out of the output'

    # An interrupted run: the running program is stopped, nothing is timed.
    $job = Start-Native $shell @('-NoProfile', '-NonInteractive', '-Command', '[Threading.Thread]::Sleep(600000)') $true '' '' $true
    $id = $job.Process.Id
    $saved = $script:History.NewGroups.Count
    Stop-LiveNative
    Check ($script:LiveNative.Count -eq 0 -and $job.Process.WaitForExit(20000) -and $script:History.NewGroups.Count -eq $saved) "an interrupted group ($id) is stopped and not stored"

    # The run report.
    $output.Clear()
    $script:History = New-TestHistory (Join-Path $work 'history\timings.json')
    Write-RunReport $true
    Check (@($output | Where-Object { $_ -like 'Total execution time: *' }).Count -eq 1 -and @($output | Where-Object { $_ -like 'Groups: 3 PASS, 0 FAIL, 0 SKIPPED, 0 BLOCKED' }).Count -eq 1) 'the report has the total and the counts'
    $output.Clear()
    $script:History = New-TestHistory (Join-Path $work 'history\timings.json')
    Write-RunReport $true
    Check (@($output | Where-Object { $_ -like 'Previous comparable run: *' }).Count -eq 1) 'and compares with the previous run of its mode'
    $script:mode = 'other'
    $output.Clear()
    Write-RunReport $true
    Check (@($output | Where-Object { $_ -like 'Previous comparable run: *' }).Count -eq 0) 'never with another mode'
    [IO.File]::WriteAllText((Join-Path $work 'history\timings.json'), '{ broken')
    $script:History = New-TestHistory (Join-Path $work 'history\timings.json')
    $output.Clear()
    Write-RunReport $false
    Check (@($output | Where-Object { $_ -like 'Timing history: the file was not readable*' }).Count -eq 1 -and $output -contains 'Run interrupted before the last group finished.') 'a damaged history and an interrupted run are named, not fatal'
    # One exclusive resource in two lanes and the main list: never two holders, whatever way the holder ends.
    function New-Exclusive([string]$Key, [string]$Code, [string]$Lane = 'main', $Nominal = $null) {
        $step = New-Synthetic $Key $Code $Lane -Nominal $Nominal
        $inner = $step.Command
        $step.Command = { $command = & $inner; $command | Add-Member -NotePropertyName Resource -NotePropertyValue 'the one build'; $command }.GetNewClosure()
        return $step
    }
    $hold = "`$s = Enter 'build'; "
    $leave = "; Leave `$s 'build'"
    $tests = @(
        (New-Exclusive 'r1' "$hold Mark 'r1-holds'; Await 'free-ran'; Await 'm1-ran'; Await 'main-waits'$leave" 'linux'),
        (New-Exclusive 'r2' "if (-not (Seen 'r3-ran')) { throw 'a lane went before the main list' }; $hold 'r2'$leave" 'linux'),
        (New-Exclusive 'other' "$hold 'other'$leave" 'editor'),
        (New-Synthetic 'free' "Await 'r1-holds'; Mark 'free-ran'" 'headless'),
        (New-Synthetic 'm1' "Await 'r1-holds'; Mark 'm1-ran'"),
        (New-Exclusive 'r3' "$hold Mark 'r3-ran'$leave")
    )
    Start-Run $tests $true
    Check ($failed.Count -eq 0) "steps that share a resource take turns, the others overlap (failed: $($failed -join ', '); $($output -join ' / '))"
    Check (@($output -like '    waiting for the one build, used by *').Count -eq 1) 'a main step that waits says for what and for whom'
    Check ($script:LiveNative.Count -eq 0 -and -not (Test-ResourceBusy 'the one build')) 'nothing holds the resource after the run'

    # The same steps without the resource do meet, so the run above proves the coordination and not a lucky order.
    $tests = @((New-Synthetic 'x1' "$hold Mark 'x1-holds'; Await 'x2-tried'$leave" 'linux'),
               (New-Synthetic 'x2' "Await 'x1-holds'; try { $hold Leave `$s 'build' } finally { Mark 'x2-tried' }"))
    Start-Run $tests $true
    Check (($failed -join ' ') -eq 'x2') "without the resource two holders meet ($($failed -join ' '))"

    # A holder that fails, cannot start, or runs out of time releases it for the next one.
    $realLimit = ${function:Get-TestLimit}
    function Get-TestLimit($Test) { if ((Get-TestName $Test) -eq 'stuck') { 3 } else { 120 } }
    $missing = Test-Step 'synthetic gone' -Key 'gone' -Lane 'linux' -Command { [pscustomobject]@{ Skip = ''; File = (Join-Path $work 'no-such-program.exe'); Arguments = @(); Resource = 'the one build' } }
    $tests = @(
        (New-Exclusive 'fails' 'exit 3' 'linux'), $missing,
        (New-Exclusive 'stuck' "Mark 'stuck-runs'; [Threading.Thread]::Sleep(600000)" 'linux'),
        (New-Exclusive 'last' "'ran'" 'linux'),
        (New-Synthetic 'reached' "Await 'stuck-runs'"),
        (New-Exclusive 'main-last' "'ran'")
    )
    Start-Run $tests $true
    Check ((@($failed | Sort-Object) -join ' ') -eq 'fails gone stuck') "only the broken holders fail ($($failed -join ' '))"
    Check ((State 'last') -eq 'PASS' -and (State 'main-last') -eq 'PASS' -and $captured['stuck'] -match 'TIMEOUT') 'the steps after a timeout get the resource'
    ${function:Get-TestLimit} = $realLimit

    # An interrupted run: the holder is stopped and the resource is free; a second holder was refused, not started.
    $job = Start-Native $shell @('-NoProfile', '-NonInteractive', '-Command', '[Threading.Thread]::Sleep(600000)') $true '' 'holder' $true 0 'the one build'
    $refused = ''
    try { $null = Start-Native $shell @('-NoProfile', '-Command', '1') $true '' 'second' $true 0 'the one build' } catch { $refused = $_.Exception.Message }
    Check ($refused -eq 'the one build is in use by another step' -and $script:LiveNative.Count -eq 1) "two holders are never started: $refused"
    Check (-not (Test-ResourceBusy '') -and -not (Test-ResourceBusy 'another build')) 'other resources and none at all stay free'
    Stop-LiveNative
    Check (-not (Test-ResourceBusy 'the one build') -and $job.Process.WaitForExit(20000)) 'an interruption releases the resource'

    # A step whose command cannot be built, or has no Skip property, fails that step alone: counted, named, never skipped.
    $tests = @(
        (Test-Step 'synthetic throws' -Command { throw 'preparation exploded' } -Key 'throws'),
        (Test-Step 'synthetic no skip' -Command { [pscustomobject]@{ File = 'x'; Arguments = @() } } -Key 'noskip'),
        (Test-Step 'synthetic block throws' -Block { throw 'block exploded' } -Key 'blockthrows'),
        (New-Synthetic 'after' "'after'")
    )
    Start-Run $tests $false
    Check (($failed -join ' ') -eq 'throws noskip blockthrows' -and $skipped.Count -eq 0 -and (State 'after') -eq 'PASS') "build failures fail only their step ($($failed -join ' '))"
    Check (@($output | Where-Object { $_ -like '*throws could not be prepared: preparation exploded*' }).Count -ge 1 -and
           @($output | Where-Object { $_ -like '*noskip could not be prepared:*Skip*' }).Count -ge 1) 'and name the cause'
    $tests = @((Test-Step 'synthetic lane throws' -Command { throw 'lane exploded' } -Key 'lanethrows' -Lane 'linux'), (New-Synthetic 'lanenext' "'x'" 'linux'), (New-Synthetic 'mainstep' "'y'"))
    Start-Run $tests $true
    Check (($failed -join ' ') -eq 'lanethrows' -and (State 'lanenext') -eq 'PASS' -and (State 'mainstep') -eq 'PASS' -and $skipped.Count -eq 0) 'a lane command that cannot be built fails alone and the lane goes on'

    # The real local-build helpers, over a fake repository and staging loader.
    $realRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
    $fake = Join-Path $work 'fake-repo'
    $script:RepoRoot = $fake
    New-Item -ItemType Directory -Force -Path (Join-Path $fake 'game\prepared') | Out-Null
    $staged = Join-Path $fake 'build\test-runtime\staged\CUSA07001'
    function New-FakeStaged([string]$Build) {
        $image = Join-Path $staged "game\image\$Build"
        $app0 = Join-Path $staged "game\prepared\$Build"
        New-Item -ItemType Directory -Force -Path $image, $app0 | Out-Null
        [IO.File]::WriteAllText((Join-Path $image 'boot.bin'), 'x')
        [IO.File]::WriteAllText((Join-Path $app0 'DRACRO.CPK'), 'x')
        foreach ($source in 'launcher\boot_image.cpp', 'launcher\game_profile.h', 'launcher\atlas_signatures.cpp', 'src\character_highlight_core.h') {
            $path = Join-Path $fake $source
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
            [IO.File]::WriteAllText($path, 'x')
            (Get-Item -LiteralPath $path).LastWriteTime = [datetime]::Now.AddDays(-1)
        }
        @{ Image = $image; App0 = $app0 }
    }
    function Check-StagedShape($Result, [string]$What) {
        foreach ($property in 'Image', 'App0', 'Skip', 'Failed') { Check ($null -ne $Result.PSObject.Properties[$property]) "$What has $property" }
    }
    $script:Prepared = New-Object System.Collections.Generic.List[string]
    function Invoke-StagingLoader([string[]]$Arguments, [string]$Data, [int]$Seconds) {
        $script:Prepared.Add($Arguments[0])
        [pscustomobject]@{ Code = $script:LoaderCode; Text = 'loader output' }
    }
    $script:LoaderCode = 0

    $result = Get-StagedGameBuild 'not a build'
    Check-StagedShape $result 'a bad build name'
    Check ($result.Skip -like '*is not a build name' -and -not $result.Failed) 'a bad build name is skipped with its reason'
    $result = Get-StagedGameBuild 'CUSA07001-1.02'
    Check-StagedShape $result 'a build without PKGs'
    Check ($result.Skip -like '*no CUSA07001-1.02 PKG*' -and -not $result.Failed -and -not $result.Image) 'no PKG: skipped'

    $built = New-FakeStaged 'CUSA07001-1.02'
    $result = Get-StagedGameBuild 'CUSA07001-1.02'
    Check-StagedShape $result 'a valid cached image'
    Check (-not $result.Skip -and -not $result.Failed -and $result.Image -eq $built.Image -and $result.App0 -eq $built.App0 -and $script:Prepared.Count -eq 0) 'a valid cached image is used as it is (reading .Skip no longer throws)'
    $command = Get-HeadlessBootCommand 'CUSA07001-1.02' @('-Quick')
    Check (-not $command.Skip -and $command.File -eq 'powershell' -and $command.Arguments -contains $built.Image -and $command.Arguments -contains '-Quick') 'a staged build gives a boot command'

    (Get-Item -LiteralPath (Join-Path $fake 'launcher\game_profile.h')).LastWriteTime = [datetime]::Now.AddDays(1)
    $result = Get-StagedGameBuild 'CUSA07001-1.02'
    Check (-not $result.Skip -and -not $result.Failed -and $script:Prepared -contains '--prepare-image') 'a stale image is rebuilt'
    $script:LoaderCode = 5
    $result = Get-StagedGameBuild 'CUSA07001-1.02'
    Check-StagedShape $result 'a failed image rebuild'
    Check ($result.Failed -like '*could not be rebuilt (exit code 5)*' -and -not $result.Skip) 'a failed image rebuild is a failure'
    $command = Get-HeadlessBootCommand 'CUSA07001-1.02' @()
    $report = [Text.Encoding]::Unicode.GetString([Convert]::FromBase64String($command.Arguments[-1]))
    Check ($command.Skip -eq '' -and $command.Arguments -contains '-EncodedCommand' -and $report -like "*FAIL:*exit 1*") 'and the boot command reports it as a failing step, not a skip'

    Remove-Item -LiteralPath $staged -Recurse -Force
    $command = Get-HeadlessBootCommand 'CUSA07001-1.02' @()
    Check ($command.Skip -like '*no CUSA07001-1.02 PKG*') 'an unavailable regional build is skipped through Skipped'
    $null = New-FakeStaged 'CUSA07001-1.02'
    $command = Get-HeadlessBootCommand 'CUSA07001-1.02' @() -SeedSave
    Check ($command.Skip -like '*no local CUSA07001 save*') 'a missing control save is skipped'
    New-Item -ItemType Directory -Force -Path (Join-Path $fake 'user\savedata\1\CUSA07001\SAVEDATA00') | Out-Null
    $command = Get-HeadlessBootCommand 'CUSA07001-1.02' @() -SeedSave
    Check (-not $command.Skip -and $command.Arguments -contains '-SeedSave') 'a control save is passed to the boot'
    $script:RepoRoot = $realRoot
} finally {
    Stop-LiveNative
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

# A target that did not build (run of 2026-12-16): its groups are blocked, never skipped, failed or passed.
$work = Join-Path ([IO.Path]::GetTempPath()) "dcp-test-runner-blocked-$PID"
New-Item -ItemType Directory -Force -Path $work | Out-Null
try {
    $buildDir = $work
    $script:StaleExecutables = @('dcp-guest-cpu-tests')
    $tests = @(
        (Test-Step 'guest CPU' 'dcp-guest-cpu-tests'),
        (New-Synthetic 'built' "'ran'"),
        (New-Synthetic 'broken' "exit 1")
    )
    Start-Run $tests $false
    $failed.Add('test build')
    $names = @($tests | ForEach-Object { Get-TestName $_ })
    Check ((State 'dcp-guest-cpu-tests') -eq 'BLOCKED') 'the group of a target that did not build is BLOCKED'
    Check (($output -join "`n") -match 'BLOCKED: blocked: dcp-guest-cpu-tests did not build') 'and it is printed as BLOCKED'
    $report = (Format-TimingReport $script:Progress 1 0 $null) -join "`n"
    Check ($report -match 'Groups: 1 PASS, 1 FAIL, 0 SKIPPED, 1 BLOCKED') "the group totals say so: $report"
    foreach ($derived in 'supported build: A', 'supported build: B', 'validation matrix: A', 'summary: Online HLE') { $failed.Add($derived) }
    $counts = Get-RunCounts $names $failed $skipped
    Check ($counts.Text -eq '1 PASS, 2 FAIL, 0 SKIPPED, 1 BLOCKED') "derived verdicts are not counted again and nothing goes negative: $($counts.Text)"
    Check (Test-Blocked 'nothing', 'dcp-guest-cpu-tests') 'a verdict finds its blocked source'

    # Required groups (run of 2026-12-18): a blocked suite was also reported as failed for the groups it could not print.
    $two = @('GROUP|a|PASS', 'GROUP|b|PASS')
    $problems = @(Get-GroupProblems 'dcp-guest-cpu-tests' $two @() $failed $skipped)
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'BLOCKED' -and -not $problems[0].Fails) 'a blocked suite is not failed again for its missing groups'
    $problems = @(Get-GroupProblems 'wsl' $two @('x.cpp:5:1: error: no matching function', 'ninja: build stopped: subcommand failed.') @('wsl') @{})
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'BLOCKED' -and $problems[0].Fails -and $problems[0].Text -like '*2 required*x.cpp:5:1: error:*') 'a step whose own build stopped says so once, with the compile error, and still fails'
    $problems = @(Get-GroupProblems 'suite' $two @('GROUP|a|FAIL') @('suite') @{})
    Check (($problems.State -join ',') -eq 'FAILED,NOT RUN' -and -not @($problems | Where-Object { -not $_.Fails }).Count) 'a group that failed is told from one its failed suite never reached'
    $problems = @(Get-GroupProblems 'suite' $two @('  GROUP|a|PASS|checks=3') @() @{})
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'MISSING' -and $problems[0].Fails) 'a required group a passing suite did not print fails the run'
    $problems = @(Get-GroupProblems 'suite' $two $null @() @{ suite = 'no WSL' })
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'UNAVAILABLE' -and $problems[0].Text -like '*no WSL*') 'a missing dependency is neither a failure nor a pass'
    Check (@(Get-GroupProblems 'suite' $two $two @() @{}).Count -eq 0) 'groups that passed have no problems'
    $noDevice = @('GROUP|a|PASS', 'GROUP|b|SKIPPED')
    $problems = @(Get-GroupProblems 'suite' $two $noDevice @() @{} @('GROUP|b|PASS'))
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'UNAVAILABLE' -and -not $problems[0].Fails) 'a hardware group without its device is unavailable, not failed'
    $problems = @(Get-GroupProblems 'suite' $two $noDevice @() @{})
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'MISSING' -and $problems[0].Fails) 'a group that needs no hardware cannot be skipped'
    $problems = @(Get-GroupProblems 'suite' $two @('GROUP|a|PASS') @() @{} @('GROUP|b|PASS'))
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'MISSING' -and $problems[0].Fails) 'a hardware group that prints nothing still fails the run'
    $problems = @(Get-GroupProblems 'suite' $two @('GROUP|a|PASS', 'GROUP|b|FAIL') @('suite') @{} @('GROUP|b|PASS'))
    Check ($problems.Count -eq 1 -and $problems[0].State -eq 'FAILED' -and $problems[0].Fails) 'a hardware group that failed still fails the run'

    # A whole run: the suite that passed without a required group joins the failures once; a skipped one stays a skip.
    $runFailed = New-Object System.Collections.Generic.List[string]
    $runFailed.Add('failed-suite')
    $runCodes = @{ 'failed-suite' = 5 }
    $required = [ordered]@{ silent = $two; whole = $two; 'failed-suite' = $two; absent = $two; gpu = $two }
    $lines = @{ silent = @('GROUP|a|PASS'); whole = $two; 'failed-suite' = @('GROUP|a|FAIL'); gpu = $noDevice }
    $problems = @(Add-RequiredGroupFailures $required $lines $runFailed $runCodes @{ absent = 'no WSL' } @('GROUP|b|PASS'))
    Check (($runFailed -join ',') -eq 'failed-suite,silent' -and -not $runCodes.ContainsKey('silent') -and $runCodes['failed-suite'] -eq 5) "a suite missing a required group fails the run: $($runFailed -join ',')"
    Check ((@($problems | ForEach-Object { $_.State }) -join ',') -eq 'MISSING,FAILED,NOT RUN,UNAVAILABLE,UNAVAILABLE') "every state is told apart: $(@($problems | ForEach-Object { $_.State }) -join ',')"

    # The Linux gate of 2026-12-20: the manifest tests passed, but Python 3.8 printed their GROUP line behind an unfinished
    # unittest line, so the gate looked as if it had never reported it.
    $marker = 'GROUP|recomplauncher-manifest|PASS'
    $noFailures = New-Object System.Collections.Generic.List[string]
    function Get-Problems([string[]]$Lines, $Failed = $noFailures) { @(Get-GroupProblems 'gate' @($marker) $Lines $Failed @{}) }
    Check (@(Get-Problems @('ok', "$marker|tests=10")).Count -eq 0) 'the marker on its own line is accepted'
    $problem = @(Get-Problems @('test_a ... ok', 'OK'))
    Check ($problem.Count -eq 1 -and $problem[0].State -eq 'MISSING' -and $problem[0].Fails) 'a marker that was never printed is MISSING'
    $problem = @(Get-Problems @('GROUP|recomplauncher-manifest|FAIL|tests=10'))
    Check ($problem.Count -eq 1 -and $problem[0].State -eq 'FAILED' -and $problem[0].Fails) 'a marker printed with FAIL is FAILED'
    $problem = @(Get-Problems @("test_synthetic_package (__main__.RecompLauncherTests) ... $marker|tests=10", 'ok'))
    Check ($problem.Count -eq 1 -and $problem[0].State -eq 'CAPTURE' -and $problem[0].Fails -and $problem[0].Text -like '*start its own line*') 'a marker behind another line is a capture error, not a missing group'
    $broken = New-Object System.Collections.Generic.List[string]
    $broken.Add('gate')
    $problem = @(Get-Problems @('Traceback') $broken)
    Check ($problem.Count -eq 1 -and $problem[0].State -eq 'NOT RUN') 'a process that failed before the marker is NOT RUN'

    # Zero from the process stays zero: the missing group is told apart from an exit code the process never returned.
    $judged = New-Object System.Collections.Generic.List[string]
    $codes = @{}
    $script:RequiredGroupFailures = @{}
    $null = Add-RequiredGroupFailures ([ordered]@{ gate = @($marker) }) @{ gate = @('OK') } $judged $codes @{}
    Check ($judged -contains 'gate' -and -not $codes.ContainsKey('gate')) 'a missing group fails the step without an exit code'
    Check ((Format-StepFailure 'gate' $codes) -like 'the process exited 0; MISSING:*') "and says so: $(Format-StepFailure 'gate' $codes)"
    $codes['real'] = 3
    Check ((Format-StepFailure 'real' $codes) -eq 'exit code 3, 0x00000003') 'a real exit code is reported as it is'

    # The summary counts what the run finally judged: 3 groups, one of them missing its marker after it exited 0.
    $names = 'one', 'gate', 'two'
    $reporter = New-ProgressReporter @($names | ForEach-Object { New-ProgressGroup $_ }) 0 $false { param([string]$Text, [bool]$NoNewline) } 3600
    foreach ($name in $names) { Start-ProgressGroup $reporter $name 1; Complete-ProgressGroup $reporter 'PASS' 2 $null $name }
    $counts = { (@(Format-TimingReport $reporter 3) | Where-Object { $_ -like 'Groups: *' }) -replace '^Groups: ', '' }
    Check ((& $counts) -eq '3 PASS, 0 FAIL, 0 SKIPPED, 0 BLOCKED') 'before the required groups are judged all three passed'
    Sync-ProgressFailures $reporter $judged
    $final = (Get-RunCounts $names $judged @{}).Text
    Check ((& $counts) -eq '2 PASS, 1 FAIL, 0 SKIPPED, 0 BLOCKED' -and (& $counts) -eq $final) "the intermediate and the final count agree: $(& $counts) / $final"

    # Two lanes print the marker at the same time: each capture keeps its own, whole, on a line of its own.
    $emit = "[Console]::Out.WriteLine('start'); [Console]::Out.WriteLine('GROUP|recomplauncher-manifest|PASS|tests=10')"
    $tests = @(
        (New-Synthetic 'lane-a' "Mark 'a-runs'; Await 'b-runs'; $emit" 'linux'),
        (New-Synthetic 'lane-b' "Mark 'b-runs'; Await 'a-runs'; $emit" 'editor'),
        (New-Synthetic 'lane-main' "Await 'a-runs'; Await 'b-runs'; $emit")
    )
    Start-Run $tests $true
    $parallelProblems = @(Add-RequiredGroupFailures ([ordered]@{ 'lane-a' = @($marker); 'lane-b' = @($marker); 'lane-main' = @($marker) }) $captured $failed $exitCodes $skipped)
    Check ($failed.Count -eq 0 -and $parallelProblems.Count -eq 0) "parallel captures keep their markers ($($failed -join ', ') / $(@($parallelProblems | ForEach-Object { $_.Text }) -join '; '))"
    $merged = "[Console]::Out.Write('test_x ... '); [Console]::Out.WriteLine('GROUP|recomplauncher-manifest|PASS|tests=10')"
    Start-Run @((New-Synthetic 'lane-merged' $merged 'linux')) $true
    $problem = @(Add-RequiredGroupFailures ([ordered]@{ 'lane-merged' = @($marker) }) $captured $failed $exitCodes $skipped)
    Check ($problem.Count -eq 1 -and $problem[0].State -eq 'CAPTURE' -and $failed -contains 'lane-merged') 'a marker glued to another line fails the run as a capture error'
} finally {
    Stop-LiveNative
    $script:StaleExecutables = @()
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

# Windows and Linux judge the manifest tests the same way, in the selector, in -Full and in the Linux gate.
$python = Get-Content -Raw -LiteralPath (Join-Path $realRoot 'tests\recomplauncher_manifest_tests.py')
Check ($python -match 'sys\.stderr\.flush\(\)\s+print\(f"GROUP\|recomplauncher-manifest') 'the manifest tests flush the unittest output before the marker, so it starts its own line'
$buildSh = Get-Content -Raw -LiteralPath (Join-Path $realRoot 'tools\build.sh')
Check ($buildSh -match "(?s)run_manifest_tests\(\) \{.*?grep -q '\^GROUP\|recomplauncher-manifest\|PASS'.*?\n\}") 'build.sh fails a manifest run that exited 0 without the marker'
Check ($buildSh -match "(?s)run_recomplauncher_tests\(\) \{.*?run_manifest_tests" -and $buildSh -match "run_test 'RecompLauncher manifest tests' run_manifest_tests") 'the same function runs in --recomplauncher and in --test-only'

# -AspectRatio judges its required groups through the shared helper (run of 2026-12-20: blocked suites were also reported as missing).
$selector = Get-Content -Raw -LiteralPath (Join-Path $realRoot 'tools\test.ps1')
$start = $selector.IndexOf('if ($AspectRatio) {' + "`n" + '    $linuxKey')
$aspectBlock = if ($start -ge 0) { $selector.Substring($start, [Math]::Min(2600, $selector.Length - $start)) } else { '' }
Check ($aspectBlock -match 'Get-GroupProblems \$key' -and $aspectBlock -match "Failed.Add\('test build'\)|\.Add\('test build'\)" -and $aspectBlock -notmatch 'did not print') 'the aspect ratio selector reports required groups through Get-GroupProblems and the test build verdict'

# -Full requires the groups of every focused selector on both platforms: cut out of test.ps1 and run on its own tables.
$tables = $selector.IndexOf('$aspectRatioGroups = @(')
$tablesEnd = $selector.IndexOf("if (`$VoiceLanguage) {`n    `$tests = @(")
Check ($tables -gt 0 -and $tablesEnd -gt $tables) 'the required group tables of test.ps1 are where this test reads them'
function Get-RealFullGroups([bool]$WindowsLobby, [bool]$LinuxLobby) {
    $Full = $true
    . ([scriptblock]::Create($selector.Substring($tables, $tablesEnd - $tables)))
    return Get-FullGroups $WindowsLobby $LinuxLobby
}
$fullGroups = Get-RealFullGroups $true $true
$linuxGroups = @($fullGroups['Linux gate (WSL)'])
$windowsGroups = @($fullGroups.Keys | Where-Object { $_ -ne 'Linux gate (WSL)' } | ForEach-Object { $fullGroups[$_] })
Check (-not @($windowsGroups + $linuxGroups | Where-Object { $_ -notmatch '^GROUP\|[a-z0-9-]+\|PASS$' }).Count) 'every entry is one GROUP line'
Check ((@($windowsGroups | Where-Object { $linuxGroups -notcontains $_ }) -join ',') -eq 'GROUP|release-compile|PASS') 'the Linux gate owes every group Windows owes, but the compile check that its own build replaces'
foreach ($group in 'integrity-migration-safety-c9f3a7', 'integrity-tower-worker', 'runtime-integrity-threads', 'online-integrity-cheat-benefits', 'cooking-timer', 'true-aspect-executables',
    'vertex-input-sequences', 'vertex-input-gpu', 'vertex-input-report', 'vulkan-compat-gpu-vulkan11-extensions', 'launcher-true-aspect', 'launcher-build-profiles', 'parity-contract',
    'recomplauncher-manifest', 'save-page-ps3-v38-import') {
    Check ($linuxGroups -contains "GROUP|$group|PASS" -and $windowsGroups -contains "GROUP|$group|PASS") "-Full requires $group on both platforms"
}
Check (@((Get-RealFullGroups $false $false).Values | ForEach-Object { $_ } | Where-Object { $_ -match 'worker' }).Count -eq 0) 'without a lobby the Worker groups are reported as not run, not as failures'
foreach ($table in [regex]::Matches($selector, '(?m)^\$(\w+Groups) = (?:\[ordered\])?@')) {
    $name = $table.Groups[1].Value
    if ($name -in 'requiredEditorGroups', 'defaultFocusGroups', 'appearanceStoreGroups', 'appearancePosesGroups', 'buildParityGroups') { continue }
    $body = $selector.Substring($tables, $tablesEnd - $tables)
    $body = $body.Substring($body.IndexOf('function Get-FullGroups'))
    Check ($body.Contains("`$$name")) "a selector's table $name also counts in -Full"
}

# The full run of 2026-12-14: 146 suites, three failed, and the TRG patch chain row inside the launcher gate.
$suites = New-Object System.Collections.Generic.List[string]
$rows = New-Object System.Collections.Generic.List[string]
foreach ($name in 'tests\launcher_gate_tests.ps1', 'dcp-character-integrity-tests', 'tests\angle_dependency_tests.ps1') { $suites.Add($name) }
Add-FailedRow $suites $rows 'launcher: TRG patch chain' @('dcp-launcher-tests', 'tests\launcher_gate_tests.ps1')
Add-FailedRow $suites $rows 'launcher: TRG patch chain' @('dcp-launcher-tests', 'tests\launcher_gate_tests.ps1')
Check ($suites.Count -eq 3 -and (146 - $suites.Count) -eq 143) 'a failed row inside a failed suite is not a fourth failure'
Check ($rows.Count -eq 1 -and $rows[0] -eq 'launcher: TRG patch chain') 'the row stays as detail, once'
Add-FailedRow $suites $rows 'launcher: Source hygiene' @('dcp-launcher-tests')
Check ($suites.Count -eq 4 -and $suites.Contains('launcher: Source hygiene')) 'a failed row with no failed owner counts as a failure of its own'
Add-FailedRow $suites $rows 'launcher: Source hygiene' @('dcp-launcher-tests')
Check ($suites.Count -eq 4) 'the same standalone row is counted once'

if ($failures) { Write-Output "$failures of $checks test runner checks failed"; exit 1 }
Write-Output "test runner tests: $checks checks, 0 failed"
exit 0
