# Runs the steps of tools\test.ps1: processes, the lanes that run beside the main list, and their results. The caller owns
# $captured, $skipped, $failed, $parityFailed, $exitCodes, $buildDir, $mode, $script:Clock, $script:Progress and
# $script:History. Works in Windows PowerShell 5.1 and PowerShell 7.

# Lane: groups of one lane run one after another; under -Full the lanes run side by side. Timing: measures real time (loopback
# timeouts, pacing), so it waits for the Character Editor lane. Final: writes what
# other groups read, so it waits for every lane. Nominal: seconds to expect before there is any history. A command's Resource
# names what only one program may use at a time, in any lane.
function Test-Step([string]$Title, [string]$Exe = '', [string]$Script = '', [switch]$Parity, [switch]$Capture,
                   [switch]$Quiet, [switch]$Lobby, [scriptblock]$Block = $null, [scriptblock]$Command = $null, [string]$Key = '', [string[]]$Arguments = @(),
                   [string[]]$Requires = @(), [string[]]$Forbids = @(), [string]$Lane = 'main', [switch]$Timing, [switch]$Final, $Nominal = $null) {
    [pscustomobject]@{ Title = $Title; Exe = $Exe; Script = $Script; Parity = [bool]$Parity; Capture = [bool]$Capture
                       Quiet = [bool]$Quiet; Lobby = [bool]$Lobby; Block = $Block; Command = $Command; Key = $Key; Arguments = $Arguments
                       Requires = $Requires; Forbids = $Forbids; Lane = $Lane; Timing = [bool]$Timing; Final = [bool]$Final; Nominal = $Nominal
                       Platform = $(if ($Key -like 'Linux *') { 'linux' } else { 'windows' }) }
}

function Format-ExitCode([long]$Code) {
    'exit code {0}, 0x{1:X8}' -f $Code, [uint32]($Code -band 0xFFFFFFFFL)
}

# A failed row of a suite's own report is detail of that suite's failure; only a row with no failed owner is a failure of its own.
function Add-FailedRow([System.Collections.Generic.List[string]]$Failed, [System.Collections.Generic.List[string]]$Rows, [string]$Row, [string[]]$Owners) {
    if (@($Owners | Where-Object { $Failed.Contains($_) }).Count -gt 0) { if (-not $Rows.Contains($Row)) { $Rows.Add($Row) } }
    elseif (-not $Failed.Contains($Row)) { $Failed.Add($Row) }
}

function Get-TestName($Test) { if ($Test.Key) { $Test.Key } elseif ($Test.Exe) { $Test.Exe } elseif ($Test.Script) { $Test.Script } else { $Test.Title } }

function Skipped([string]$Reason) { [pscustomobject]@{ Code = 0; Skip = $Reason; Lines = @() } }

# A log line the player's report depends on, missing or present where it must not be.
function Get-LogProblems($Test, [string[]]$Lines) {
    foreach ($text in $Test.Requires) {
        if (-not ($Lines | Where-Object { $_.Contains($text) })) { "missing log line: $text" }
    }
    foreach ($text in $Test.Forbids) {
        if ($Lines | Where-Object { $_.Contains($text) }) { "forbidden log line: $text" }
    }
}

$quietLines = '^(GROUP\||MATRIX\||APPEARANCE_TRANSLATION\||runtime overlay tests:|appearance online tests:|ONLINE-BUILD\||LINUX-NET\||FAIL|OK |FAILED|.*STATIC PARITY|.*RUNTIME DATA|.*skipped|# (tests|pass|fail|skipped))'
function ConvertTo-ArgumentString([string[]]$Arguments) {
    ($Arguments | ForEach-Object { if ($_ -match '[\s"]' -or $_ -eq '') { '"' + ($_ -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"' } else { $_ } }) -join ' '
}

$script:LiveNative = New-Object System.Collections.Generic.List[object]

# Set when tools\test.ps1 runs inside a validation run: every group gets its own log there and reports its result as a
# "@@dcp-" line that the run collects.
$script:SuiteLogDir = ''

function Enable-ValidationMarkers([string]$Directory) {
    $script:SuiteLogDir = $Directory
    if ($Directory) { New-Item -ItemType Directory -Force -Path $Directory | Out-Null }
}

function Get-SuiteLogPath([string]$Name) {
    if (-not $script:SuiteLogDir -or -not $Name) { return '' }
    return Join-Path $script:SuiteLogDir ((($Name -replace '[^A-Za-z0-9._-]+', '_').Trim('_')) + '.log')
}

function Write-Marker([string]$Line) {
    if (-not $script:SuiteLogDir) { return }
    if (Get-Variable Progress -Scope Script -ErrorAction SilentlyContinue) { Clear-ProgressLine $script:Progress }
    Write-Host $Line
}

function Write-ResultMarker([string]$Kind, [string]$Platform, [string]$Status, $Seconds, [string]$Name, [string]$Detail = '') {
    Write-Marker ([string]::Format([Globalization.CultureInfo]::InvariantCulture, '@@dcp-{0}|{1}|{2}|{3:0.#}|{4}|{5}|{6}',
            $Kind, $Platform, $Status, [double]$Seconds, $Name, (Get-SuiteLogPath $Name), ($Detail -replace '[\r\n]+', ' ')))
}

# The steps a Linux gate prints, listed one by one beside the group that ran it.
function Write-LinuxStepMarkers([string]$Group, [string[]]$Lines) {
    foreach ($line in $Lines) {
        if ("$line" -match '^LINUX-STEP\|(.+?)\|(FAIL\|exit=(\d+)\|)?ms=(\d+)$') {
            $status = if ($Matches[2]) { 'failed' } else { 'passed' }
            $detail = if ($Matches[2]) { "exit code $($Matches[3])" } else { '' }
            $seconds = [long]$Matches[4] / 1000
            Write-Marker ([string]::Format([Globalization.CultureInfo]::InvariantCulture, '@@dcp-extra|linux|{0}|{1:0.#}|{2}|{3}|{4}',
                    $status, $seconds, "Linux $($Matches[1])", (Get-SuiteLogPath $Group), $detail))
        }
    }
}

# A group may take four times its expected duration, and never less than half an hour, before it is stopped.
function Get-TestLimit($Test) { [Math]::Max(1800, 4 * [int]$Test.Nominal) }
$script:NativeLimit = 0

# Every child carries its launcher's mark, which WSL processes inherit: killing wsl.exe alone can leave them running.
function Set-ChildEnvironment($Info, [string]$File) {
    # Windows PowerShell 5.1 started with PowerShell 7's module path loses its own modules (Get-FileHash).
    if ($PSVersionTable.PSEdition -eq 'Core' -and [IO.Path]::GetFileNameWithoutExtension($File) -ieq 'powershell') {
        $Info.EnvironmentVariables.Remove('PSModulePath')
    }
    $owner = [guid]::NewGuid().ToString('N')
    $Info.EnvironmentVariables['DCP_RUN_OWNER'] = (@($env:DCP_RUN_OWNER, $owner) | Where-Object { $_ }) -join ','
    if (@("$env:WSLENV".Split(':')) -notcontains 'DCP_RUN_OWNER/u') {
        $Info.EnvironmentVariables['WSLENV'] = (@($env:WSLENV, 'DCP_RUN_OWNER/u') | Where-Object { $_ }) -join ':'
    }
    return $owner
}

function Invoke-Wsl([string[]]$Arguments) {
    $info = New-Object System.Diagnostics.ProcessStartInfo('wsl.exe')
    $info.Arguments = ConvertTo-ArgumentString $Arguments
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.EnvironmentVariables['WSL_UTF8'] = '1'
    $process = [Diagnostics.Process]::Start($info)
    $process.StandardInput.Close()
    $output = $process.StandardOutput.ReadToEndAsync()
    $null = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(20000)) { $process.Kill(); return @{ Code = -1; Lines = @() } }
    return @{ Code = $process.ExitCode; Lines = @($output.Result -split '\r?\n' | Where-Object { $_.Trim() }) }
}

# Ends only the Linux processes marked with $Owner, in UbuntuBuild when it is already running.
function Stop-WslOwned([string]$Owner) {
    if (-not $Owner -or -not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { return }
    $script = 'owner=$1; list() { for f in /proc/[0-9]*/environ; do p=${f%/environ}; p=${p#/proc/}; [ $p = $$ ] && continue; ' +
        'grep -qsz -e ^DCP_RUN_OWNER=.*$owner $f && echo $p; done; }; pids=$(list); [[ -z $pids ]] && exit 0; ' +
        'kill -TERM $pids 2>/dev/null; for i in 1 2 3 4 5 6 7 8 9 10; do pids=$(list); [[ -z $pids ]] && exit 0; sleep 0.2; done; ' +
        'kill -KILL $pids 2>/dev/null; exit 0'
    try {
        $running = Invoke-Wsl @('--list', '--running', '--quiet')
        if ($running.Code -ne 0) { return }
        foreach ($distro in @($running.Lines | ForEach-Object { $_.Trim() } | Where-Object { $_ -eq 'UbuntuBuild' })) { $null = Invoke-Wsl @('-d', $distro, '--exec', 'bash', '-c', $script, 'dcp-stop', $Owner) }
    } catch { Write-Warning "Linux processes of this run could not be stopped: $($_.Exception.Message)" }
}

# Starts a program with stdout and stderr merged. Its visible lines (with Quiet only result lines and a timing table; the rest
# is kept in Hidden for a failure report) are written as they arrive, or kept in Shown for a Buffered program.
# "@@dcp-progress" lines from instrumented suites feed the check count of Group and are not part of Lines.
function Start-Native([string]$File, [string[]]$Arguments = @(), [bool]$Quiet = $false, [string]$WorkingDirectory = '', [string]$Group = '', [bool]$Buffered = $false, [int]$Seconds = 0, [string]$Resource = '') {
    if (Test-ResourceBusy $Resource) { throw "$Resource is in use by another step" }
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $File
    if ($WorkingDirectory) { $info.WorkingDirectory = $WorkingDirectory }
    $info.Arguments = ConvertTo-ArgumentString $Arguments
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.CreateNoWindow = $true
    $info.EnvironmentVariables['DCP_TEST_PROGRESS'] = '1'
    $owner = Set-ChildEnvironment $info $File
    $job = [pscustomobject]@{ Process = $null; Readers = @(); Pending = @($null, $null); InTable = $false; Quiet = $Quiet; Buffered = $Buffered; Group = $Group; Resource = $Resource
                              Lines = (New-Object System.Collections.Generic.List[string]); Hidden = (New-Object System.Collections.Generic.List[string])
                              Shown = (New-Object System.Collections.Generic.List[string])
                              Log = $null; Limit = $Seconds; Clock = [Diagnostics.Stopwatch]::StartNew(); TimedOut = $false; StoppedAt = 0.0 }
    $logPath = Get-SuiteLogPath $Group
    if ($logPath) {
        $stream = New-Object IO.FileStream($logPath, [IO.FileMode]::Append, [IO.FileAccess]::Write, [IO.FileShare]::ReadWrite)
        $job.Log = New-Object IO.StreamWriter($stream, (New-Object Text.UTF8Encoding($false)))
        $job.Log.AutoFlush = $true
    }
    try {
        $job.Process = [System.Diagnostics.Process]::Start($info)
        $job.Process | Add-Member -NotePropertyName DcpOwner -NotePropertyValue $owner
    } catch {
        $job.Lines.Add("could not start ${File}: $($_.Exception.Message)")
        $job.Hidden.Add($job.Lines[0])
        if ($job.Log) { $job.Log.WriteLine($job.Lines[0]); $job.Log.Dispose(); $job.Log = $null }
        return $job
    }
    $job.Readers = @($job.Process.StandardOutput, $job.Process.StandardError)
    $job.Pending = @($job.Readers[0].ReadLineAsync(), $job.Readers[1].ReadLineAsync())
    $script:LiveNative.Add($job)
    return $job
}

function Add-NativeLine($Job, [string]$Line) {
    $child = ConvertFrom-ChildProgress $Line
    if ($child) {
        $null = Set-ProgressChecks $script:Progress $script:Clock.Elapsed.TotalSeconds $child.Checks $child.Expected $child.Estimate $child.Detail $Job.Group
        return
    }
    # A suite's own output is never taken for a result line of this run.
    if ($script:SuiteLogDir -and $Line.StartsWith('@@dcp-')) { $Line = " $Line" }
    if ($Job.Log) { $Job.Log.WriteLine($Line) }
    $Job.Lines.Add($Line)
    if ($Line -cmatch '^.+ timing$') { $Job.InTable = $true } elseif ($Job.InTable -and -not $Line.StartsWith('  ')) { $Job.InTable = $false }
    if ($Job.Quiet -and -not $Job.InTable -and $Line -cnotmatch $quietLines) { $Job.Hidden.Add($Line); return }
    if ($Job.Buffered) { $Job.Shown.Add($Line); return }
    Clear-ProgressLine $script:Progress
    Write-Host $Line
}

# Takes the lines that have arrived; false once both streams have ended.
function Read-Native($Job) {
    foreach ($slot in 0, 1) {
        for ($count = 0; $count -lt 500 -and $Job.Pending[$slot] -and $Job.Pending[$slot].IsCompleted; $count++) {
            $line = $Job.Pending[$slot].Result
            if ($null -eq $line) { $Job.Pending[$slot] = $null; break }
            $Job.Pending[$slot] = $Job.Readers[$slot].ReadLineAsync()
            Add-NativeLine $Job $line
        }
    }
    if ($Job.TimedOut) { return $Job.Clock.Elapsed.TotalSeconds - $Job.StoppedAt -lt 10 -and [bool]($Job.Pending[0] -or $Job.Pending[1]) }
    if ($Job.Limit -gt 0 -and $Job.Process -and $Job.Clock.Elapsed.TotalSeconds -ge $Job.Limit -and ($Job.Pending[0] -or $Job.Pending[1])) {
        $Job.TimedOut = $true
        $Job.StoppedAt = $Job.Clock.Elapsed.TotalSeconds
        Add-NativeLine $Job "TIMEOUT: no result within $($Job.Limit) s; the process and what it started were stopped"
        Stop-NativeTree $Job.Process
    }
    return [bool]($Job.Pending[0] -or $Job.Pending[1])
}

function Stop-NativeTree($Process) {
    try { if (-not $Process.HasExited) { & taskkill.exe /PID $Process.Id /T /F *> $null } } catch { $null = $_ }
    try { if (-not $Process.HasExited) { $Process.Kill() } } catch { $null = $_ }
    if ($Process.PSObject.Properties['DcpOwner']) { Stop-WslOwned $Process.DcpOwner }
}

function Complete-Native($Job) {
    $code = -1
    if ($Job.Process) {
        $Job.Process.WaitForExit()
        $code = $Job.Process.ExitCode
        $Job.Process.Dispose()
        $null = $script:LiveNative.Remove($Job)
    }
    if ($Job.Log) { $Job.Log.Dispose(); $Job.Log = $null }
    if ($Job.TimedOut -and $code -eq 0) { $code = 1 }
    [pscustomobject]@{ Code = $code; Skip = ''; Lines = $Job.Lines.ToArray(); Hidden = $Job.Hidden.ToArray(); Shown = $Job.Shown.ToArray(); Streamed = $true; TimedOut = $Job.TimedOut }
}

# An interrupted run must not leave its test processes behind.
function Stop-LiveNative {
    foreach ($job in $script:LiveNative.ToArray()) {
        Stop-NativeTree $job.Process
        if ($job.Log) { $job.Log.Dispose(); $job.Log = $null }
    }
    $script:LiveNative.Clear()
}

# A live program holds its resource; every way it can end takes it out of LiveNative, which is the release.
function Test-ResourceBusy([string]$Resource) { [bool]($Resource -and @($script:LiveNative.ToArray() | Where-Object { $_.Resource -eq $Resource }).Count) }
function Get-CommandResource($Command) { if ($Command.PSObject.Properties['Resource']) { "$($Command.Resource)" } else { '' } }

# The main list goes before a lane's next step, so it waits for one holder at most, and that one has a time limit.
$script:ForegroundResource = ''
function Wait-Resource([string]$Resource) {
    if (-not (Test-ResourceBusy $Resource)) { return }
    $holder = @($script:LiveNative.ToArray() | Where-Object { $_.Resource -eq $Resource })[0].Group
    Write-Host "    waiting for $Resource, used by $holder"
    $script:ForegroundResource = $Resource
    try {
        while (Test-ResourceBusy $Resource) {
            Start-Sleep -Milliseconds 50
            Step-Lanes
            $null = Update-Progress $script:Progress $script:Clock.Elapsed.TotalSeconds
        }
    } finally { $script:ForegroundResource = '' }
}

function Invoke-Native([string]$File, [string[]]$Arguments = @(), [bool]$Quiet = $false, [string]$WorkingDirectory = '', [string]$Resource = '') {
    Wait-Resource $Resource
    $job = Start-Native $File $Arguments $Quiet $WorkingDirectory $script:Progress.Foreground $false $script:NativeLimit $Resource
    while (Read-Native $job) {
        $active = @($job.Pending | Where-Object { $_ })
        $null = [System.Threading.Tasks.Task]::WaitAny([System.Threading.Tasks.Task[]]$active, 500)
        Step-Lanes
        $null = Update-Progress $script:Progress $script:Clock.Elapsed.TotalSeconds
    }
    return Complete-Native $job
}

# ---- lanes that run beside the main list

$script:Lanes = [ordered]@{}
$script:FinishedRuns = New-Object System.Collections.Generic.Queue[object]
$script:LaneStep = 0.0

# Executables a failed build left behind: an old one must never report for the new sources.
$script:StaleExecutables = @()
# Groups that could not run for that reason: missing validation, neither a skip nor a failure of their own.
$script:BlockedGroups = @{}
# Steps that exited normally but did not report a required group: told apart from a process that failed.
$script:RequiredGroupFailures = @{}

function Test-Blocked([string[]]$Names) { return [bool]@($Names | Where-Object { $_ -and $script:BlockedGroups.ContainsKey($_) }).Count }

function Get-NotRunState($Run) { if ($Run.PSObject.Properties['Blocked'] -and $Run.Blocked) { 'BLOCKED' } else { 'SKIPPED' } }

# Counts test groups only (and the two steps that fail on their own), so verdicts derived from them are never added twice.
function Get-RunCounts([string[]]$Names, $Failed, [hashtable]$Skipped) {
    $blocked = @($Names | Where-Object { Test-Blocked $_ })
    $ran = @($Names | Where-Object { $blocked -notcontains $_ -and -not $Skipped.ContainsKey($_) })
    $independent = @('test build', 'development lobby' | Where-Object { $Failed -contains $_ })
    $counts = [ordered]@{
        Pass = @($ran | Where-Object { $Failed -notcontains $_ }).Count
        Fail = @($ran | Where-Object { $Failed -contains $_ }).Count + $independent.Count
        Skipped = @($Names | Where-Object { $Skipped.ContainsKey($_) -and $blocked -notcontains $_ }).Count
        Blocked = $blocked.Count
    }
    $counts.Text = '{0} PASS, {1} FAIL, {2} SKIPPED, {3} BLOCKED' -f $counts.Pass, $counts.Fail, $counts.Skipped, $counts.Blocked
    return [pscustomobject]$counts
}

# Why required groups of one step did not report PASS. FAILED: the group ran and failed. NOT RUN: its step failed before it.
# BLOCKED: its target, or the step's own build, did not compile. UNAVAILABLE: a dependency is missing. MISSING: the step
# passed without it. `Fails` is false only when the result is already told elsewhere: by the build, or as a skip.
# $Hardware: groups whose suite may report SKIPPED because the machine lacks the device they need.
function Get-GroupProblems([string]$Key, [string[]]$Groups, $Lines, $Failed, [hashtable]$Skipped, [string[]]$Hardware = @()) {
    $problem = { param($State, $Text, $Fails) [pscustomobject]@{ State = $State; Text = "${State}: $Key $Text"; Fails = $Fails } }
    if (Test-Blocked $Key) { return (& $problem 'BLOCKED' "did not build; $($Groups.Count) required group(s) not validated" $false) }
    if ($Skipped.ContainsKey($Key)) { return (& $problem 'UNAVAILABLE' "did not run ($($Skipped[$Key])); $($Groups.Count) required group(s) not validated" $false) }
    $text = @($Lines | ForEach-Object { "$_".Trim() })
    $missing = @($Groups | Where-Object { $group = $_; -not @($text | Where-Object { $_.StartsWith($group) }).Count })
    if (-not $missing.Count) { return }
    $stopped = @($text | Where-Object { $_ -match '^ninja: build stopped' }).Count -gt 0
    if ($stopped -and -not @($text | Where-Object { $_ -like 'GROUP|*' }).Count) {
        $cause = @($text | Where-Object { $_ -match '\berror:' })[0]
        return (& $problem 'BLOCKED' "stopped at a compile error; $($missing.Count) required group(s) not validated$(if ($cause) { ": $cause" })" $true)
    }
    foreach ($group in $missing) {
        $name = $group -replace '\|PASS$', ''
        if ($Hardware -contains $group -and $Failed -notcontains $Key -and @($text | Where-Object { $_ -eq "$name|SKIPPED" }).Count) {
            & $problem 'UNAVAILABLE' "ran without a device that can run $name" $false
        }
        elseif (@($text | Where-Object { $_.StartsWith("$name|FAIL") }).Count) { & $problem 'FAILED' "ran $name and it failed" $true }
        elseif ($Failed -contains $Key) { & $problem 'NOT RUN' "failed without a result for $name" $true }
        elseif (@($text | Where-Object { $_.Contains($group) }).Count) { & $problem 'CAPTURE' "printed $group inside another line: the group line must start its own line" $true }
        else { & $problem 'MISSING' "passed but did not print $group" $true }
    }
}

# Judges the required groups of a whole run: a suite that misses one joins $Failed. Returns every problem found.
# A step that ran to the end but owes a group: it fails the run without inventing an exit code it never returned.
function Add-GroupFailure($Failed, [string]$Key, [string]$Reason = 'a required group was not reported') {
    if (-not $Failed.Contains($Key)) { $Failed.Add($Key) }
    if (-not $script:RequiredGroupFailures.ContainsKey($Key)) { $script:RequiredGroupFailures[$Key] = $Reason }
}

# What to say about a failed step: its real exit code, or that the process exited cleanly and a required group is missing.
function Format-StepFailure([string]$Key, [hashtable]$ExitCodes) {
    if ($ExitCodes.ContainsKey($Key) -and $ExitCodes[$Key]) { return Format-ExitCode $ExitCodes[$Key] }
    if ($script:RequiredGroupFailures.ContainsKey($Key)) { return "the process exited 0; $($script:RequiredGroupFailures[$Key])" }
    return Format-ExitCode ([long]$(if ($ExitCodes.ContainsKey($Key)) { $ExitCodes[$Key] } else { 0 }))
}

# Steps judged after they ended are failures in the group counts too, so the summary never counts them as passed.
function Sync-ProgressFailures($R, $Failed) {
    foreach ($name in @($Failed)) {
        $group = Get-ProgressGroup $R $name
        if ($group -and $group.State -eq 'PASS') { $group.State = 'FAIL' }
    }
}

function Add-RequiredGroupFailures($Required, [hashtable]$Captured, $Failed, [hashtable]$ExitCodes, [hashtable]$Skipped, [string[]]$Hardware = @()) {
    foreach ($key in $Required.Keys) {
        foreach ($problem in @(Get-GroupProblems $key $Required[$key] $Captured[$key] $Failed $Skipped $Hardware)) {
            if ($problem.Fails) { Add-GroupFailure $Failed $key $problem.Text }
            $problem
        }
    }
}

function Get-NativeCommand($Test) {
    if ($Test.Exe -and $script:StaleExecutables -contains $Test.Exe) {
        return [pscustomobject]@{ Code = 0; Skip = "blocked: $($Test.Exe) did not build"; Lines = @(); Blocked = $true }
    }
    if ($Test.Command) { return (& $Test.Command) }
    if ($Test.Script) {
        return [pscustomobject]@{ Skip = ''; File = 'powershell'
                                  Arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $script:RepoRoot $Test.Script)) + $Test.Arguments }
    }
    return [pscustomobject]@{ Skip = ''; File = (Join-Path $buildDir "bin\$($Test.Exe).exe"); Arguments = $Test.Arguments }
}

# A step whose command or block could not be built: a failure of that step alone, never a skip, and the run goes on.
function New-StepFailure($Test, $ErrorRecord) {
    $line = "FAIL: $(Get-TestName $Test) could not be prepared: $($ErrorRecord.Exception.Message)"
    [pscustomobject]@{ Code = 1; Skip = ''; Lines = @($line); Hidden = @($line); Shown = @(); Streamed = $true }
}

function Get-TestQuiet($Test) { [bool]($Test.Command -or ($Test.Capture -and $Test.Quiet)) }

function New-Lane { [pscustomobject]@{ Job = $null; Test = $null; Waiting = $null; Queue = (New-Object System.Collections.Generic.Queue[object]) } }

function Start-LaneNext($Lane) {
    $Lane.Job = $null
    while (-not $Lane.Job -and ($Lane.Waiting -or $Lane.Queue.Count)) {
        $command = $Lane.Waiting
        $Lane.Waiting = $null
        if (-not $command) { $Lane.Test = $Lane.Queue.Dequeue() }
        $name = Get-TestName $Lane.Test
        try { if (-not $command) { $command = Get-NativeCommand $Lane.Test; $null = $command.Skip } } catch {
            $failure = New-StepFailure $Lane.Test $_
            Start-ProgressGroup $script:Progress $name $script:Clock.Elapsed.TotalSeconds -Background
            Complete-Test $Lane.Test $failure
            $script:FinishedRuns.Enqueue([pscustomobject]@{ Test = $Lane.Test; Run = $failure })
            continue
        }
        if ($command.Skip) {
            Write-SkipResult $Lane.Test $command
            $skipped[$name] = $command.Skip
            if ((Get-NotRunState $command) -eq 'BLOCKED') { $script:BlockedGroups[$name] = $command.Skip }
            Start-ProgressGroup $script:Progress $name $script:Clock.Elapsed.TotalSeconds -Background
            Complete-ProgressGroup $script:Progress (Get-NotRunState $command) $script:Clock.Elapsed.TotalSeconds $null $name
            $script:FinishedRuns.Enqueue([pscustomobject]@{ Test = $Lane.Test; Run = $command })
            continue
        }
        $resource = Get-CommandResource $command
        if ($resource -and ($resource -eq $script:ForegroundResource -or (Test-ResourceBusy $resource))) { $Lane.Waiting = $command; return }
        Write-Marker "@@dcp-running|$name"
        Start-ProgressGroup $script:Progress $name $script:Clock.Elapsed.TotalSeconds -Background
        $Lane.Job = Start-Native $command.File $command.Arguments (Get-TestQuiet $Lane.Test) '' $name $true (Get-TestLimit $Lane.Test) $resource
    }
}

function Step-Lanes {
    $now = $script:Clock.Elapsed.TotalSeconds
    if ($now - $script:LaneStep -lt 0.2) { return }
    $script:LaneStep = $now
    foreach ($lane in $script:Lanes.Values) {
        if ($lane.Waiting) { Start-LaneNext $lane; continue }
        if (-not $lane.Job -or (Read-Native $lane.Job)) { continue }
        $run = Complete-Native $lane.Job
        Complete-Test $lane.Test $run
        $script:FinishedRuns.Enqueue([pscustomobject]@{ Test = $lane.Test; Run = $run })
        Start-LaneNext $lane
    }
}

# A background group's output, whole, between two foreground groups: all of it when the group failed.
function Write-FinishedRuns {
    while ($script:FinishedRuns.Count) {
        $finished = $script:FinishedRuns.Dequeue()
        Clear-ProgressLine $script:Progress
        Write-Step "Finished in the background: $($finished.Test.Title)"
        Write-TestResult $finished.Test $finished.Run $true
    }
}

function Wait-Lanes([string[]]$Names) {
    while (@($Names | Where-Object { $script:Lanes.Contains($_) -and ($script:Lanes[$_].Job -or $script:Lanes[$_].Waiting) }).Count) {
        Start-Sleep -Milliseconds 200
        Step-Lanes
        Write-FinishedRuns
        $null = Update-Progress $script:Progress $script:Clock.Elapsed.TotalSeconds
    }
    Write-FinishedRuns
}

# ---- results

# A failed group's whole output, kept beside the timing history for the next investigation (the console may scroll past it).
function Save-FailureLog([string]$Name, $Run) {
    if (-not $script:History -or -not $script:History.Path) { return '' }
    $directory = Join-Path (Split-Path -Parent $script:History.Path) 'failures'
    $file = Join-Path $directory ((($Name -replace '[^A-Za-z0-9._-]+', '_').Trim('_')) + '.log')
    try {
        New-Item -ItemType Directory -Force -Path $directory | Out-Null
        Set-Content -LiteralPath $file -Value (@("# $Name ($(Format-ExitCode $Run.Code)), $((Get-Date).ToString('s'))") + @($Run.Lines)) -Encoding utf8
        return $file
    } catch { return '' }
}

function Write-SkipResult($Test, $Run) {
    $status = if ($Run.PSObject.Properties['Blocked'] -and $Run.Blocked) { 'blocked' } else { 'skipped' }
    Write-ResultMarker 'result' $Test.Platform $status 0 (Get-TestName $Test) $Run.Skip
}

# Records a group that ran: capture, failure lists, progress and, for a pass, its duration.
function Complete-Test($Test, $Run) {
    $name = Get-TestName $Test
    if ($Test.Block -or $Test.Command -or $Test.Capture) { $captured[$name] = $Run.Lines }
    $problems = @(if ($Test.Exe -and $Test.Capture -and $env:DCP_TEST_LOBBY) { Get-LogProblems $Test $Run.Lines })
    if ($problems.Count -and -not $Run.Code) { $Run.Code = 1 }
    $Run | Add-Member -NotePropertyName Problems -NotePropertyValue $problems -Force
    $state = 'PASS'
    if ($Run.Code -ne 0) {
        $state = 'FAIL'
        $failed.Add($name)
        if ($Test.Parity) { $parityFailed.Add($name) }
        $exitCodes[$name] = $Run.Code
        $Run | Add-Member -NotePropertyName LogFile -NotePropertyValue (Save-FailureLog $name $Run) -Force
    }
    $checks = Get-FinalCheckCount @($Run.Lines)
    Complete-ProgressGroup $script:Progress $state $script:Clock.Elapsed.TotalSeconds $checks $name
    $seconds = (Get-ProgressGroup $script:Progress $name).Seconds
    $null = Add-TimingSample $script:History (Get-TimingKey $Test.Platform $mode $name) $state $seconds $checks
    if ($script:SuiteLogDir) {
        $logPath = Get-SuiteLogPath $name
        if (-not (Test-Path -LiteralPath $logPath)) { [IO.File]::WriteAllLines($logPath, [string[]]@($Run.Lines), (New-Object Text.UTF8Encoding($false))) }
        $status = 'passed'
        $detail = ''
        if ($Run.Code -ne 0) {
            $unsigned = [uint32]($Run.Code -band 0xFFFFFFFFL)
            $status = if ($Run.PSObject.Properties['TimedOut'] -and $Run.TimedOut) { 'timeout' }
                      elseif ($unsigned -ge [uint32]3221225472 -or $unsigned -eq [uint32]2147483651) { 'crashed' } else { 'failed' }
            $detail = Format-ExitCode $Run.Code
        }
        Write-ResultMarker 'result' $Test.Platform $status $seconds $name $detail
        Write-LinuxStepMarkers $name @($Run.Lines)
    }
    if ($seconds -ge 30) { $null = Save-TestHistory $script:History }
}

function Write-TestResult($Test, $Run, [bool]$Background) {
    Clear-ProgressLine $script:Progress
    if ($Run.Skip) { Write-Host "    $(Get-NotRunState $Run): $($Run.Skip)" -ForegroundColor Yellow; return }
    $name = Get-TestName $Test
    if ($Background) { foreach ($line in $(if ($Run.Code -ne 0) { $Run.Lines } else { $Run.Shown })) { Write-Host $line } }
    elseif ($Run.Code -ne 0) { foreach ($line in $Run.Hidden) { Write-Host $line } }
    foreach ($problem in $Run.Problems) { Write-Host $problem -ForegroundColor Red }
    if ($Run.Code -ne 0) {
        Write-Host "    FAIL: $name ($(Format-ExitCode $Run.Code))" -ForegroundColor Red
        if ($Run.PSObject.Properties['LogFile'] -and $Run.LogFile) { Write-Host "    output kept in $($Run.LogFile)" -ForegroundColor Red }
    }
    else { Write-Host '    PASS' -ForegroundColor Green }
}

function Invoke-Test($Test) {
    $name = Get-TestName $Test
    Start-ProgressGroup $script:Progress $name $script:Clock.Elapsed.TotalSeconds
    Write-Step "Running the $($Test.Title)"
    Write-Marker "@@dcp-running|$name"
    $script:NativeLimit = Get-TestLimit $Test
    try {
        if ($Test.Block) { $run = & $Test.Block }
        else {
            $command = Get-NativeCommand $Test
            $run = if ($command.Skip) { $command } else { Invoke-Native $command.File $command.Arguments (Get-TestQuiet $Test) '' (Get-CommandResource $command) }
        }
    } catch { $run = New-StepFailure $Test $_ }
    finally { $script:NativeLimit = 0 }
    if ($run -is [hashtable]) { $run = [pscustomobject]$run }
    if ($run.Skip) {
        Write-SkipResult $Test $run
        $skipped[$name] = $run.Skip
        if ((Get-NotRunState $run) -eq 'BLOCKED') { $script:BlockedGroups[$name] = $run.Skip }
        Complete-ProgressGroup $script:Progress (Get-NotRunState $run) $script:Clock.Elapsed.TotalSeconds $null $name
    } else {
        Complete-Test $Test $run
    }
    Write-TestResult $Test $run $false
}

# Runs every step. Parallel: the other lanes start first and the main list goes on beside them; steps that measure real time
# wait for the Character Editor lane, and Final ones for every lane.
function Invoke-TestList($Tests, [bool]$Parallel) {
    Write-Marker "@@dcp-plan|$(@($Tests).Count)"
    if (-not $Parallel) {
        foreach ($test in $Tests) { Invoke-Test $test }
        return
    }
    $background = @($Tests | Where-Object { $_.Lane -ne 'main' })
    foreach ($test in $background) {
        if (-not $script:Lanes.Contains($test.Lane)) { $script:Lanes[$test.Lane] = New-Lane }
        $script:Lanes[$test.Lane].Queue.Enqueue($test)
    }
    if ($background.Count) { Write-Step "In the background: $(@($background | ForEach-Object { Get-TestName $_ }) -join ', ')" }
    foreach ($lane in $script:Lanes.Values) { Start-LaneNext $lane }
    $main = @($Tests | Where-Object { $_.Lane -eq 'main' })
    foreach ($test in $main | Where-Object { -not $_.Timing -and -not $_.Final }) { Invoke-Test $test; Write-FinishedRuns }
    Wait-Lanes @('editor')
    foreach ($test in $main | Where-Object { $_.Timing -and -not $_.Final }) { Invoke-Test $test; Write-FinishedRuns }
    Wait-Lanes @($script:Lanes.Keys)
    foreach ($test in $main | Where-Object { $_.Final }) { Invoke-Test $test }
}

# The shared run report: every group's time, the slowest ones, what changed since the last comparable run.
function Write-RunReport([bool]$Finished) {
    $now = $script:Clock.Elapsed.TotalSeconds
    $runKey = $mode + $(if ($skipped.Count) { '|without ' + (@($skipped.Keys | Sort-Object) -join ', ') } else { '' })
    $blocked = @($captured['dcp-build-parity-tests'] | Where-Object { "$_" -like 'PARITY-BUILD|*|BLOCKED*' }).Count
    $previous = if ($Finished) { Get-PreviousRun $script:History $runKey } else { $null }
    foreach ($line in (Format-TimingReport $script:Progress $now $blocked $previous)) {
        if ($line -like 'WARNING:*') { Write-Host $line -ForegroundColor Yellow } else { Write-Host $line }
    }
    Write-Host "Before the first group (dependencies and Windows build): $(Format-Elapsed $script:BuildSeconds)"
    $linuxSteps = @($captured['Linux gate (WSL)'] | Where-Object { "$_" -match '^LINUX-STEP\|(.+)\|ms=(\d+)$' } | ForEach-Object { [pscustomobject]@{ Name = $Matches[1]; Ms = [long]$Matches[2] } })
    if ($linuxSteps.Count) {
        Write-Host 'Slowest Linux gate steps (the Character Editor groups run beside the others)'
        foreach ($step in @($linuxSteps | Sort-Object -Property Ms -Descending | Select-Object -First 5)) { Write-Host ('    {0,-36} {1,10}' -f $step.Name, (Format-Elapsed ($step.Ms / 1000))) }
    }
    if (-not $Finished) { Write-Host 'Run interrupted before the last group finished.' -ForegroundColor Yellow }
    $complete = $Finished -and $failed.Count -eq 0
    $null = Add-RunSample $script:History $runKey $complete $now ($script:Progress.Total - $skipped.Count)
    $null = Save-TestHistory $script:History
    if ($script:History.SaveProblem) { Write-Host "Timing history: not saved ($($script:History.SaveProblem))" -ForegroundColor Yellow }
    if ($script:History.Problem) { Write-Host "Timing history: the file was $($script:History.Problem), so this run started without it ($($script:History.Path))" -ForegroundColor Yellow }
}
