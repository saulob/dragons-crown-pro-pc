# One validation run: a numbered folder under build\logs\validation, each process writing its log as it runs, one progress
# area, and summary.txt and summary.json (copied to latest\). Works in Windows PowerShell 5.1 and PowerShell 7.

if (-not (Get-Command ConvertTo-ArgumentString -ErrorAction SilentlyContinue)) { . (Join-Path $PSScriptRoot '_test_runner.ps1') }

$script:Validation = $null
$script:ValidationBad = 'failed', 'crashed', 'timeout', 'blocked', 'interrupted'
$script:ValidationRepo = Split-Path $PSScriptRoot -Parent

# A captured child writes UTF-8, which is how its parent reads it.
if ($env:DCP_VALIDATION_CHILD) { try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding($false) } catch { $null = $_ } }

function Test-ValidationTerminal {
    switch ($env:DCP_PROGRESS) { '1' { return $true } '0' { return $false } }
    try { return -not [Console]::IsOutputRedirected -and [bool]$Host.UI.SupportsVirtualTerminal } catch { return $false }
}

function Get-ValidationSecrets {
    $values = New-Object System.Collections.Generic.List[string]
    foreach ($item in @(Get-ChildItem Env:)) {
        if ($item.Name -match 'PASSWORD|PASSWD|SECRET|TOKEN|STOREPASS|KEYPASS') { $values.Add("$($item.Value)") }
    }
    $gradle = $env:GRADLE_USER_HOME
    if (-not $gradle) {
        $base = if ($env:USERPROFILE) { $env:USERPROFILE } else { $env:HOME }
        if ($base) { $gradle = Join-Path $base '.gradle' }
    }
    $file = if ($gradle) { Join-Path $gradle 'gradle.properties' } else { '' }
    if ($file -and (Test-Path -LiteralPath $file -PathType Leaf)) {
        foreach ($line in [IO.File]::ReadAllLines($file)) {
            if ($line -match '^\s*[\w.]*(password|secret|token)[\w.]*\s*[=:\s]\s*(.+?)\s*$') {
                $values.Add($Matches[2])
                $values.Add(($Matches[2] -replace '\\(.)', '$1'))
            }
        }
    }
    return @($values | Where-Object { $_ -and $_.Length -ge 3 } | Select-Object -Unique | Sort-Object -Property Length -Descending)
}

function Protect-ValidationText([string]$Text, [string[]]$Secrets) {
    foreach ($secret in $Secrets) { if ($Text.Contains($secret)) { $Text = $Text.Replace($secret, '***') } }
    return $Text -replace '\b(\w*(?:password|passwd|secret|token|storepass|keypass)\w*["'']?\s*[=:]\s*)("[^"]*"|''[^'']*''|[^\s,;]+)', '$1***'
}

function Open-ValidationLog([string]$Path) {
    $stream = New-Object IO.FileStream($Path, [IO.FileMode]::Append, [IO.FileAccess]::Write, [IO.FileShare]::ReadWrite)
    $writer = New-Object IO.StreamWriter($stream, (New-Object Text.UTF8Encoding($false)))
    $writer.AutoFlush = $true
    return $writer
}

# The logs are read while they are still being written.
function Read-ValidationText([string]$Path) {
    $stream = New-Object IO.FileStream($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    $reader = New-Object IO.StreamReader($stream, [Text.Encoding]::UTF8)
    try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
}

function New-ValidationRunDirectory([string]$Root) {
    New-Item -ItemType Directory -Force -Path $Root, (Join-Path $Root 'latest') | Out-Null
    $last = 0
    foreach ($directory in @(Get-ChildItem -LiteralPath $Root -Directory -Filter 'run_*')) {
        if ($directory.Name -match '^run_(\d+)$') { $last = [Math]::Max($last, [int]$Matches[1]) }
    }
    for ($number = $last + 1; $number -lt $last + 1000; $number++) {
        $path = Join-Path $Root ('run_{0:D3}' -f $number)
        try {
            New-Item -ItemType Directory -Path $path -ErrorAction Stop | Out-Null
            return $path
        } catch { if (-not (Test-Path -LiteralPath $path)) { throw } }
    }
    throw "no free run folder under $Root"
}

function Get-ValidationCommit {
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) { return 'unknown' }
    try {
        $commit = "$(& git -C $script:ValidationRepo rev-parse --short=8 HEAD 2>$null)".Trim()
        if (& git -C $script:ValidationRepo status --porcelain --untracked-files=no 2>$null) { $commit += ' with local changes' }
        return $commit
    } catch { return 'unknown' }
}

# A later build of the same variant writes over an APK: its step keeps the hash, but the path no longer holds that file.
function Update-ValidationArtifacts {
    $current = @{}
    foreach ($result in $script:Validation.Results) {
        $sha = $result.Info | Where-Object { $_ -match '^SHA-256 ' } | Select-Object -First 1
        if (-not $sha) { continue }
        for ($index = 0; $index -lt $result.Info.Count; $index++) {
            if ($result.Info[$index] -notmatch '^APK (?!replaced)(.+)$') { continue }
            $path = $Matches[1]
            if (-not $current.ContainsKey($path)) {
                $current[$path] = if (Test-Path -LiteralPath $path -PathType Leaf) { Get-FileSha256 $path } else { '' }
            }
            if ($sha -ne "SHA-256 $($current[$path])") { $result.Info[$index] = "APK replaced after this step, no longer available (was $path)" }
        }
    }
}

# $Plan names the top-level steps: what never ran is listed as pending.
function Start-Validation([string]$Title, [string]$Command, [string[]]$Plan, [bool]$ShowVerbose = $false, [string]$Root = '') {
    if (-not $Root) { $Root = Join-Path $script:ValidationRepo 'build\logs\validation' }
    $directory = New-ValidationRunDirectory $Root
    New-Item -ItemType Directory -Force -Path (Join-Path $directory 'suites') | Out-Null
    $encoding = [Console]::OutputEncoding
    try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding($false) } catch { $null = $_ }
    $script:Validation = @{
        Title = $Title; Command = $Command; Plan = @($Plan); Directory = $directory; Latest = (Join-Path $Root 'latest')
        Clock = [Diagnostics.Stopwatch]::StartNew(); Results = (New-Object System.Collections.Generic.List[object])
        Current = $null; Job = $null; Group = ''; Verbose = $ShowVerbose; Interactive = (-not $ShowVerbose -and (Test-ValidationTerminal))
        Drawn = 0; LastDraw = 0.0; Closed = $false; Encoding = $encoding; Secrets = @(Get-ValidationSecrets); Commit = (Get-ValidationCommit)
        Log = (Open-ValidationLog (Join-Path $directory 'validation.log'))
    }
    $script:Validation.Log.WriteLine("$Title | $Command | started $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz') | commit $($script:Validation.Commit)")
    [Console]::WriteLine("$Title - logs: $directory")
    Write-ValidationFiles 'RUNNING'
}

function ConvertTo-ValidationFileName([string]$Name) { return ($Name -replace '[^A-Za-z0-9._-]+', '_').Trim('_') }

function New-ValidationStep([string]$Name, [string]$Group, [string]$LogName = '') {
    $v = $script:Validation
    if ($v.Group -ne $Group) {
        $v.Group = $Group
        if (-not $v.Interactive) { [Console]::WriteLine("== $Group") }
    }
    if (-not $LogName) { $LogName = 'suites\' + (ConvertTo-ValidationFileName $Name) + '.log' }
    $log = Join-Path $v.Directory $LogName
    return [pscustomobject]@{
        Name = $Name; Group = $Group; Parent = ''; Status = 'running'; Code = $null; Seconds = 0.0; Detail = ''; Log = $log
        Failures = @(); Info = (New-Object System.Collections.Generic.List[string]); Writer = (Open-ValidationLog $log)
        Clock = [Diagnostics.Stopwatch]::StartNew(); SubPlan = 0; SubDone = 0; Activity = ''; Ninja = ''; NinjaShare = 0.0; UseNinja = $false
    }
}

# A marker of a child test run: @@dcp-result|platform|status|seconds|name|log|detail (dcp-extra does not count toward the plan).
function Read-ValidationMarker($Step, [string]$Line) {
    $parts = $Line.Split('|')
    if ($parts[0] -eq '@@dcp-plan') { $Step.SubPlan = [int]$parts[1]; return }
    if ($parts[0] -eq '@@dcp-running') { $Step.Activity = $parts[1]; return }
    if ($parts[0] -notin '@@dcp-result', '@@dcp-extra' -or $parts.Count -lt 7) { return }
    $v = $script:Validation
    $name = $parts[4]
    $group = if ($Step.Group -eq 'ANDROID' -or $name -match '\bAndroid\b|^dcp-android') { 'ANDROID' } else { $parts[1].ToUpperInvariant() }
    $result = [pscustomobject]@{
        Name = $name; Group = $group; Parent = $Step.Name; Status = $parts[2]; Code = $null; Seconds = [double]$parts[3]
        Detail = ($parts[6..($parts.Count - 1)] -join '|'); Log = $parts[5]; Failures = @(); Info = (New-Object System.Collections.Generic.List[string])
    }
    if (-not $result.Log) { $result.Log = $Step.Log }
    if ($result.Status -in $script:ValidationBad -and $result.Status -ne 'blocked') { $result.Failures = @(Get-ValidationFailures $result.Log) }
    $v.Results.Add($result)
    if ($parts[0] -eq '@@dcp-result') { $Step.SubDone++ }
    $v.Log.WriteLine("[$name] $($result.Status.ToUpperInvariant()) after $($result.Seconds) s $($result.Detail)")
    if (-not $v.Interactive -and -not $v.Verbose -and $result.Status -ne 'passed') { [Console]::WriteLine(('    {0,-8} {1}' -f $result.Status.ToUpperInvariant(), $name)) }
}

function Add-ValidationLine($Step, [string]$Line) {
    $v = $script:Validation
    $Line = $Line -replace "$([char]27)\[[0-9;?]*[A-Za-z]", ''
    if ($Line.StartsWith('@@dcp-')) { Read-ValidationMarker $Step $Line; return }
    $Line = Protect-ValidationText $Line $v.Secrets
    if ($Step.Writer) { $Step.Writer.WriteLine($Line) }
    $v.Log.WriteLine("[$($Step.Name)] $Line")
    if ($v.Verbose) { [Console]::WriteLine($Line) }
    if ($Line -match '^\[(\d+)/(\d+)\] ') {
        $Step.Ninja = "ninja $($Matches[1])/$($Matches[2])"
        $Step.NinjaShare = [double]$Matches[1] / [Math]::Max([int]$Matches[2], 1)
    } elseif ($Line -match '^==> (.+)$') { $Step.Activity = $Matches[1]; $Step.Ninja = '' }
    elseif ($Line -match '^> Task (\S+)') { $Step.Activity = "Gradle $($Matches[1])" }
    elseif ($Line -match '^Build log:\s+(.+)$') {
        $reference = "Build log: $($Matches[1])"
        if (-not $Step.Info.Contains($reference)) { $Step.Info.Add($reference) }
    }
}

# Every failure line with what explains it below, repeats counted.
function Get-ValidationFailures([string]$Path) {
    if (-not $Path -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) { return @() }
    $pattern = '^\s*\|?\s*FAIL(ED)?\b|^not ok\b|\b(error|fatal error):|^ERROR:|^\s*[\w.]*(Error|Exception):|\bundefined (symbol|reference)\b|' +
        '\berror [A-Z]+\d+\b|^CMake Error|^e: |^\* What went wrong:|^FAILURE: |\bAssertion\b.*\bfailed|^> Task .* FAILED|' +
        '^LINUX-GATE\|FAIL|^LINUX-STEP\|.*\|FAIL\||^ninja: (error|build stopped)|^TIMEOUT\b'
    $found = [ordered]@{}
    $last = $null
    $context = 0
    $loose = $false
    $stream = New-Object IO.FileStream($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    $reader = New-Object IO.StreamReader($stream, [Text.Encoding]::UTF8)
    try {
        while ($null -ne ($line = $reader.ReadLine())) {
            if ($line -cmatch $pattern) {
                $last = $line.Trim()
                if ($found.Contains($last)) { $found[$last].Count++; $context = 0; continue }
                if ($found.Count -ge 100) { break }
                $found[$last] = [pscustomobject]@{ Text = $last; Count = 1; Context = @() }
                $loose = $line -cmatch '^\* What went wrong:'
                $context = 5
            } elseif ($context -gt 0 -and $line.Trim() -and ($loose -or $line -cmatch '^\s+\S|^\s*>>>|^(expected|actual|observed|got|value|symbol|location)\b')) {
                $found[$last].Context += $line.TrimEnd()
                $context--
            } else { $context = 0 }
        }
    } finally { $reader.Dispose() }
    return @($found.Values)
}

function Complete-ValidationStep($Step, [string]$Status, [string]$Detail = '', $Code = $null, $Seconds = $null) {
    $v = $script:Validation
    if ($Step.Writer) { $Step.Writer.Dispose(); $Step.Writer = $null }
    $Step.Status = $Status
    $Step.Detail = Protect-ValidationText $Detail $v.Secrets
    $Step.Code = $Code
    $Step.Seconds = if ($null -ne $Seconds) { $Seconds } else { [Math]::Round($Step.Clock.Elapsed.TotalSeconds, 1) }
    if ($Status -in 'failed', 'crashed', 'timeout', 'interrupted') { $Step.Failures = @(Get-ValidationFailures $Step.Log) }
    $v.Results.Add($Step)
    Update-ValidationArtifacts
    $v.Log.WriteLine("[$($Step.Name)] $($Status.ToUpperInvariant()) after $($Step.Seconds) s $($Step.Detail)")
    if (-not $v.Interactive) {
        $note = if ($Status -eq 'passed' -or -not $Step.Detail) { '' } else { " - $($Step.Detail)" }
        $top = @($v.Results | Where-Object { -not $_.Parent }).Count
        [Console]::WriteLine(('[{0}/{1}] {2,-7} {3} ({4} s){5}' -f $top, $v.Plan.Count, $Status.ToUpperInvariant(), $Step.Name, $Step.Seconds, $note))
    }
    Write-ValidationFiles 'RUNNING'
    Write-ValidationProgress -Force
}

# A step that did not execute: blocked (a prerequisite failed), skipped or not run.
function Add-ValidationSkip([string]$Name, [string]$Group, [string]$Status, [string]$Detail, [string]$LogName = '') {
    $step = New-ValidationStep $Name $Group $LogName
    Add-ValidationLine $step "$($Status.ToUpperInvariant()): $Detail"
    Complete-ValidationStep $step $Status $Detail $null 0
}

function Get-ValidationResult([string]$Name) {
    return $script:Validation.Results | Where-Object { $_.Name -eq $Name } | Select-Object -Last 1
}

function Start-ValidationProcess([string]$File, [string[]]$Arguments, [int]$Seconds) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $File
    $info.Arguments = ConvertTo-ArgumentString $Arguments
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = New-Object System.Text.UTF8Encoding($false)
    $info.StandardErrorEncoding = New-Object System.Text.UTF8Encoding($false)
    $info.EnvironmentVariables['DCP_VALIDATION_CHILD'] = '1'
    $info.EnvironmentVariables['DCP_VALIDATION_SUITES'] = Join-Path $script:Validation.Directory 'suites'
    $owner = Set-ChildEnvironment $info $File
    $process = [Diagnostics.Process]::Start($info)
    $process | Add-Member -NotePropertyName DcpOwner -NotePropertyValue $owner
    # A captured step can never be asked anything: a prompt fails at once instead of waiting unseen.
    $process.StandardInput.Close()
    $job = @{ Process = $process; Timeout = $Seconds; TimedOut = $false; Clock = [Diagnostics.Stopwatch]::StartNew(); ExitedAt = $null
              Readers = @($process.StandardOutput, $process.StandardError); Pending = @($null, $null) }
    $job.Pending = @($job.Readers[0].ReadLineAsync(), $job.Readers[1].ReadLineAsync())
    return $job
}

function Read-ValidationOutput($Job, $Step) {
    foreach ($slot in 0, 1) {
        for ($count = 0; $count -lt 500 -and $Job.Pending[$slot] -and $Job.Pending[$slot].IsCompleted; $count++) {
            $line = $Job.Pending[$slot].Result
            if ($null -eq $line) { $Job.Pending[$slot] = $null; break }
            $Job.Pending[$slot] = $Job.Readers[$slot].ReadLineAsync()
            Add-ValidationLine $Step $line
        }
    }
}

# True while the step is still running or has output to read.
function Read-ValidationProcess($Job, $Step) {
    Read-ValidationOutput $Job $Step
    if ($Job.Process.HasExited) {
        if (-not ($Job.Pending[0] -or $Job.Pending[1])) { return $false }
        # A daemon the step left behind can hold its pipes open: the step has ended all the same.
        if ($null -eq $Job.ExitedAt) { $Job.ExitedAt = $Job.Clock.Elapsed.TotalSeconds }
        return $Job.Clock.Elapsed.TotalSeconds - $Job.ExitedAt -lt 10
    }
    if ($Job.Clock.Elapsed.TotalSeconds -ge $Job.Timeout) {
        $Job.TimedOut = $true
        Stop-NativeTree $Job.Process
        $null = $Job.Process.WaitForExit(10000)
        Read-ValidationOutput $Job $Step
        return $false
    }
    return $true
}

# $Judge receives the finished step and its status and may return @{ Status; Detail; Info }.
function Invoke-ValidationStep([string]$Name, [string]$Group, [string]$File, [string[]]$Arguments = @(), [int]$Seconds = 14400,
    [string]$LogName = '', [scriptblock]$Judge = $null, [bool]$UseNinja = $false) {
    $v = $script:Validation
    $step = New-ValidationStep $Name $Group $LogName
    $step.UseNinja = $UseNinja
    Add-ValidationLine $step "> $File $($Arguments -join ' ')"
    $v.Current = $step
    Write-ValidationProgress -Force
    $status = 'failed'
    $detail = ''
    $code = $null
    try { $v.Job = Start-ValidationProcess $File $Arguments $Seconds }
    catch {
        $detail = "could not start ${File}: $($_.Exception.Message)"
        Add-ValidationLine $step "ERROR: $detail"
    }
    if ($v.Job) {
        $job = $v.Job
        while (Read-ValidationProcess $job $step) {
            $active = @($job.Pending | Where-Object { $_ -and -not $_.IsCompleted })
            if ($active.Count) { $null = [Threading.Tasks.Task]::WaitAny([Threading.Tasks.Task[]]$active, 200) }
            else { Start-Sleep -Milliseconds 20 }
            Write-ValidationProgress
        }
        if ($job.TimedOut) {
            $status = 'timeout'
            $detail = "no result within $($job.Timeout) s; the process and what it started were stopped"
            Add-ValidationLine $step "TIMEOUT: $detail"
        } else {
            $job.Process.WaitForExit()
            $code = $job.Process.ExitCode
            $unsigned = [uint32]($code -band 0xFFFFFFFFL)
            $status = if ($code -eq 0) { 'passed' } elseif ($unsigned -ge [uint32]3221225472 -or $unsigned -eq [uint32]2147483651) { 'crashed' } else { 'failed' }
            $detail = Format-ExitCode $code
            $step.Code = $code
        }
        $job.Process.Dispose()
        $v.Job = $null
    }
    if ($Judge) {
        try { $verdict = & $Judge $step $status }
        catch { $verdict = @{ Status = 'failed'; Detail = "the result could not be verified: $($_.Exception.Message)" } }
        if ($verdict) {
            if ($verdict['Status']) { $status = $verdict['Status'] }
            if ($verdict['Detail']) { $detail = $verdict['Detail']; Add-ValidationLine $step $(if ($status -eq 'passed') { $detail } else { "ERROR: $detail" }) }
            foreach ($line in @($verdict['Info'])) { if ($line) { $step.Info.Add($line) } }
        }
    }
    $v.Current = $null
    Complete-ValidationStep $step $status $detail $code
    return $step
}

# An in-process step: everything it prints goes to its log, and a throw fails it.
function Invoke-ValidationBlock([string]$Name, [string]$Group, [scriptblock]$Block, [string]$LogName = '') {
    $v = $script:Validation
    $step = New-ValidationStep $Name $Group $LogName
    $v.Current = $step
    Write-ValidationProgress -Force
    $status = 'passed'
    $detail = ''
    $preference = $ErrorActionPreference
    try {
        if ($PSVersionTable.PSVersion.Major -lt 7) { $ErrorActionPreference = 'Continue' }
        & $Block $step *>&1 | ForEach-Object { Add-ValidationLine $step "$_"; Write-ValidationProgress }
    } catch {
        $status = 'failed'
        $detail = $_.Exception.Message
        Add-ValidationLine $step "ERROR: $detail"
    } finally { $ErrorActionPreference = $preference }
    $v.Current = $null
    Complete-ValidationStep $step $status $detail
    return $step
}

# The targets that do not build: their executables are older than the sources. A dry run cannot tell, ninja stops it at
# the CMake glob check, so each target is built again on its own.
function Get-StaleTargets([string]$BuildDir, [string[]]$Targets) {
    foreach ($target in $Targets) {
        $null = & ninja -C $BuildDir -j 4 $target 2>&1
        if ($LASTEXITCODE -ne 0) { $target }
    }
}

function Format-ValidationTime([double]$Seconds) {
    $span = [TimeSpan]::FromSeconds([Math]::Floor($Seconds))
    if ($span.TotalHours -ge 1) { return '{0}:{1:00}:{2:00}' -f [int][Math]::Floor($span.TotalHours), $span.Minutes, $span.Seconds }
    return '{0:00}:{1:00}' -f $span.Minutes, $span.Seconds
}

# tools\test.ps1 ends with 3 and an INCOMPLETE line when nothing failed but a required part did not run: never a pass.
function Get-IncompleteVerdict($Step, [string]$Status) {
    if ($Status -ne 'failed' -or $Step.Code -ne 3) { return }
    if ((Read-ValidationText $Step.Log) -match '(?m)^INCOMPLETE: ') { return @{ Status = 'incomplete'; Detail = 'required validation did not run; the reasons are at the end of its log' } }
}

# What is counted: every test result, and a step unless its own results already tell how it went.
function Get-ValidationUnits {
    $all = $script:Validation.Results
    foreach ($result in $all) {
        if ($result.Parent) { $result; continue }
        $children = @($all | Where-Object { $_.Parent -eq $result.Name })
        if (-not $children.Count) { $result; continue }
        if ($result.Status -ne 'passed' -and -not @($children | Where-Object { $_.Status -in $script:ValidationBad }).Count) { $result }
    }
}

function Get-ValidationCount($Steps, [string[]]$States) { return @($Steps | Where-Object { $_.Status -in $States }).Count }

# Passed to Blocked count results (test groups, and steps without groups); the step and group totals count each alone.
function Get-ValidationTotals {
    $v = $script:Validation
    $units = @(Get-ValidationUnits)
    $steps = @($v.Results | Where-Object { -not $_.Parent })
    $groups = @($v.Results | Where-Object { $_.Parent })
    return [ordered]@{
        passed = (Get-ValidationCount $units 'passed'); failed = (Get-ValidationCount $units 'failed')
        crashed = (Get-ValidationCount $units 'crashed'); timedOut = (Get-ValidationCount $units 'timeout')
        skipped = (Get-ValidationCount $units 'skipped', 'not run', 'incomplete'); blocked = (Get-ValidationCount $units 'blocked')
        stepsPassed = (Get-ValidationCount $steps 'passed'); stepsCompleted = $steps.Count; stepsPlanned = $v.Plan.Count
        groups = $groups.Count; groupsPassed = (Get-ValidationCount $groups 'passed')
    }
}

function Get-ValidationPercent {
    $v = $script:Validation
    $done = @($v.Results | Where-Object { -not $_.Parent }).Count
    $share = 0.0
    $step = $v.Current
    if ($step -and $step.SubPlan -gt 0) { $share = [Math]::Min(1.0, $step.SubDone / $step.SubPlan) }
    elseif ($step -and $step.UseNinja) { $share = $step.NinjaShare }
    $percent = [int][Math]::Floor(100 * [Math]::Min($done + $share, $v.Plan.Count) / [Math]::Max($v.Plan.Count, 1))
    if (-not $v.Closed) { $percent = [Math]::Min($percent, 99) }
    return $percent
}

function Get-ValidationProgressLines {
    $v = $script:Validation
    $percent = Get-ValidationPercent
    $fill = [int][Math]::Floor($percent * 30 / 100)
    $step = $v.Current
    $running = ''
    $tests = ''
    if ($step) {
        $running = '{0} ({1})' -f $step.Name, (Format-ValidationTime $step.Clock.Elapsed.TotalSeconds)
        foreach ($part in $step.Activity, $step.Ninja) { if ($part) { $running += " - $part" } }
        if ($step.SubPlan) { $tests = " | tests $($step.SubDone)/$($step.SubPlan)" }
    }
    $units = @(Get-ValidationUnits)
    $counts = 'Passed: {0} | Failed: {1}' -f (Get-ValidationCount $units 'passed'), (Get-ValidationCount $units 'failed', 'crashed', 'timeout')
    $blocked = Get-ValidationCount $units 'blocked'
    if ($blocked) { $counts += " | Blocked: $blocked" }
    return @(
        '[{0}{1}] {2}%' -f ('=' * $fill), ('-' * (30 - $fill)), $percent
        "Stage: $($v.Group)"
        "Running: $running"
        "Completed: $(@($v.Results | Where-Object { -not $_.Parent }).Count)/$($v.Plan.Count)$tests"
        $counts
        "Elapsed: $(Format-ValidationTime $v.Clock.Elapsed.TotalSeconds)")
}

# An interactive terminal redraws one area in place; other outputs get one line a minute while a step runs.
function Write-ValidationProgress([switch]$Force) {
    $v = $script:Validation
    if (-not $v -or $v.Verbose) { return }
    $now = $v.Clock.Elapsed.TotalSeconds
    if ($v.Interactive) {
        if (-not $Force -and $now - $v.LastDraw -lt 0.5) { return }
        $width = 120
        try { $width = [Math]::Max(20, [Console]::WindowWidth - 1) } catch { $null = $_ }
        $escape = [char]27
        $text = if ($v.Drawn) { "$escape[$($v.Drawn)A`r" } else { '' }
        $lines = @(Get-ValidationProgressLines)
        foreach ($line in $lines) {
            if ($line.Length -gt $width) { $line = $line.Substring(0, $width - 3) + '...' }
            $text += "$escape[2K$line`n"
        }
        [Console]::Out.Write("$text$escape[0J")
        $v.Drawn = $lines.Count
    } elseif (-not $Force -and $now - $v.LastDraw -ge 60 -and $v.Current) {
        $lines = @(Get-ValidationProgressLines)
        [Console]::WriteLine("   $($lines[2]) | $($lines[5])")
    } else { return }
    $v.LastDraw = $now
}

function Get-ValidationSource([string]$Name) {
    if ($Name -notmatch '^dcp-([a-z0-9-]+?)-tests') { return '' }
    $base = $Matches[1] -replace '-', '_'
    foreach ($candidate in "tests\${base}_tests.cpp", "tests\${base}_tests.c") {
        if (Test-Path -LiteralPath (Join-Path $script:ValidationRepo $candidate) -PathType Leaf) { return $candidate }
    }
    return ''
}

# One compile error fails every build and suite that contains the file: each place in the source once, with who reported it.
function Get-ValidationCompileErrors($Results) {
    $root = [regex]::Escape((Split-Path -Leaf $script:ValidationRepo))
    $found = [ordered]@{}
    foreach ($step in $Results) {
        foreach ($failure in $step.Failures) {
            $match = [regex]::Match($failure.Text, '((?:[A-Za-z]:)?[^\s:]+\.[A-Za-z]+):(\d+):\d+: (?:fatal )?error: (.+)$')
            if (-not $match.Success) { continue }
            $file = $match.Groups[1].Value -replace '\\', '/' -replace "^.*/$root/", ''
            $key = "${file}:$($match.Groups[2].Value)"
            if (-not $found.Contains($key)) { $found[$key] = [pscustomobject]@{ Place = $key; Message = $match.Groups[3].Value; Results = New-Object System.Collections.Generic.List[string] } }
            if (-not $found[$key].Results.Contains($step.Name)) { $found[$key].Results.Add($step.Name) }
        }
    }
    return @($found.Values)
}

function Get-ValidationErrorText($Step, [int]$Shown) {
    if ($Step.Failures.Count) {
        "  Errors: $(($Step.Failures | Measure-Object -Property Count -Sum).Sum) line(s)"
        foreach ($failure in @($Step.Failures | Select-Object -First $Shown)) {
            $repeat = if ($failure.Count -gt 1) { "  (x$($failure.Count))" } else { '' }
            "    $($failure.Text)$repeat"
            foreach ($line in $failure.Context) { "      $($line.Trim())" }
        }
        if ($Step.Failures.Count -gt $Shown) { "    ... $($Step.Failures.Count - $Shown) more distinct lines in summary.txt and the log" }
    } elseif ($Step.Log -and (Test-Path -LiteralPath $Step.Log -PathType Leaf)) {
        '  Last output:'
        Get-Content -LiteralPath $Step.Log -Tail 12 -Encoding UTF8 | ForEach-Object { "    $_" }
    }
}

function Get-ValidationReport([string]$State, [int]$Shown = 100) {
    $v = $script:Validation
    $units = @(Get-ValidationUnits)
    "DRAGON VALIDATION $State"
    ''
    "Command:  $($v.Command)"
    "Commit:   $($v.Commit)"
    "Duration: $(Format-ValidationTime $v.Clock.Elapsed.TotalSeconds)"
    # A step's own results are listed under it; results another group's step reported follow the group's steps.
    $ordered = @(foreach ($step in @($v.Results | Where-Object { -not $_.Parent })) {
            $step
            $v.Results | Where-Object { $_.Parent -eq $step.Name -and $_.Group -eq $step.Group }
        })
    $ordered += @($v.Results | Where-Object { $ordered -notcontains $_ })
    foreach ($group in @($ordered | ForEach-Object { $_.Group } | Select-Object -Unique)) {
        ''
        $group
        $inGroup = @($ordered | Where-Object { $_.Group -eq $group })
        $passedTests = @($inGroup | Where-Object { $_.Parent -and $_.Status -eq 'passed' })
        $collapse = $passedTests.Count -gt 30
        foreach ($result in $inGroup) {
            if ($collapse -and $result.Parent -and $result.Status -eq 'passed') { continue }
            $word = @{ passed = 'PASS'; failed = 'FAIL'; crashed = 'CRASH'; timeout = 'TIMEOUT'; blocked = 'BLOCKED'
                       skipped = 'SKIPPED'; 'not run' = 'NOT RUN'; incomplete = 'INCOMPLETE'; interrupted = 'INTERRUPTED' }[$result.Status]
            $note = if ($result.Status -ne 'passed' -and $result.Detail) { " - $($result.Detail)" } else { '' }
            "  $(if ($result.Parent) { '  ' })$($result.Name): $word ($(Format-ValidationTime $result.Seconds))$note"
            foreach ($line in $result.Info) { "      $line" }
        }
        if ($collapse) { "    $($passedTests.Count) test groups: PASS (each one in validation.log)" }
    }
    ''
    if ($v.Results | Where-Object { $_.Info -match '^APK ' }) {
        'APK paths are the files each step validated; a later build of the same variant writes over them.'
        ''
    }
    'TOTAL'
    $totals = Get-ValidationTotals
    "Steps: $($totals.stepsPassed) passed of $($totals.stepsCompleted) completed, $($totals.stepsPlanned) planned"
    if ($totals.groups) { "Test groups: $($totals.groupsPassed) passed of $($totals.groups)" }
    'Passed: {0} | Failed: {1} | Crashed: {2} | Timed out: {3} | Skipped: {4} | Blocked: {5}' -f $totals.passed, $totals.failed,
        $totals.crashed, $totals.timedOut, $totals.skipped, $totals.blocked
    $compile = @(Get-ValidationCompileErrors $v.Results)
    if ($compile.Count) {
        $unbuilt = @($units | Where-Object { $_.Status -eq 'blocked' -and $_.Detail -match 'did not build$' }).Count
        "Distinct compile errors: $($compile.Count)$(if ($unbuilt) { "; $unbuilt blocked results only wait for a build without them" })"
        foreach ($place in $compile) { "  $($place.Place): $($place.Message)"; "      in $($place.Results -join ', ')" }
    }
    $done = @($v.Results | Where-Object { -not $_.Parent } | ForEach-Object { $_.Name })
    $pending = @($v.Plan | Where-Object { $done -notcontains $_ })
    if ($pending.Count -and $State -ne 'RUNNING') { "Never started: $($pending -join ', ')" }
    elseif ($State -eq 'RUNNING') { "Completed steps: $($done.Count) of $($v.Plan.Count)" }
    $bad = @($units | Where-Object { $_.Status -in 'failed', 'crashed', 'timeout', 'interrupted' })
    if ($bad.Count) {
        ''
        'FAILED STAGES'
        foreach ($step in $bad) {
            ''
            $step.Name
            "  Stage: $($step.Group)$(if ($step.Parent) { " / $($step.Parent)" })"
            "  Result: $($step.Status.ToUpperInvariant())$(if ($step.Detail) { ", $($step.Detail)" })"
            "  Duration: $($step.Seconds) s"
            $source = Get-ValidationSource $step.Name
            if ($source) { "  Source: $source" }
            foreach ($line in $step.Info) { "  $line" }
            Get-ValidationErrorText $step $Shown
            "  Log: $($step.Log)"
        }
    }
    $skipped = @($units | Where-Object { $_.Status -in 'blocked', 'not run', 'skipped' })
    if ($skipped.Count) {
        ''
        'NOT EXECUTED'
        foreach ($step in $skipped) { "  [$($step.Status)] $($step.Name): $($step.Detail)" }
    }
    ''
    "Summary:  $(Join-Path $v.Directory 'summary.txt')"
    "Full log: $(Join-Path $v.Directory 'validation.log')"
}

function Write-ValidationFiles([string]$State) {
    $v = $script:Validation
    $utf8 = New-Object Text.UTF8Encoding($false)
    [IO.File]::WriteAllLines((Join-Path $v.Directory 'summary.txt'), [string[]]@(Get-ValidationReport $State), $utf8)
    $json = [ordered]@{
        title = $v.Title; command = $v.Command; commit = $v.Commit; result = $State; plan = @($v.Plan)
        seconds = [Math]::Round($v.Clock.Elapsed.TotalSeconds, 1); log = (Join-Path $v.Directory 'validation.log')
        totals = (Get-ValidationTotals)
        compileErrors = @(Get-ValidationCompileErrors $v.Results | ForEach-Object { [ordered]@{ place = $_.Place; message = $_.Message; results = @($_.Results) } })
        steps = @($v.Results | ForEach-Object {
            [ordered]@{ name = $_.Name; stage = $_.Group; parent = $_.Parent; status = $_.Status; exitCode = $_.Code; seconds = $_.Seconds
                        detail = $_.Detail; info = @($_.Info); log = $_.Log; failures = @($_.Failures) } })
    }
    [IO.File]::WriteAllText((Join-Path $v.Directory 'summary.json'), (ConvertTo-Json $json -Depth 6), $utf8)
    foreach ($name in 'summary.txt', 'summary.json', 'validation.log') {
        try { [IO.File]::WriteAllText((Join-Path $v.Latest $name), (Read-ValidationText (Join-Path $v.Directory $name)), $utf8) } catch { $null = $_ }
    }
}

# Ends the run, also from a finally block after Ctrl+C: stops only this run's processes and returns 0 passed, 1 failed or
# interrupted, 2 incomplete.
function Complete-Validation([switch]$Interrupted) {
    $v = $script:Validation
    if ($v.Job) {
        Stop-NativeTree $v.Job.Process
        $null = $v.Job.Process.WaitForExit(10000)
        if ($v.Current) { Read-ValidationOutput $v.Job $v.Current }
        $v.Job = $null
    }
    if ($v.Current) {
        $step = $v.Current
        $v.Current = $null
        Complete-ValidationStep $step 'interrupted' 'the run was stopped before it ended'
    }
    $units = @(Get-ValidationUnits)
    $done = @($v.Results | Where-Object { -not $_.Parent } | ForEach-Object { $_.Name })
    $state = if ($Interrupted) { 'INTERRUPTED' }
             elseif (Get-ValidationCount $units $script:ValidationBad) { 'FAILED' }
             elseif (@($v.Plan | Where-Object { $done -notcontains $_ }).Count -or (Get-ValidationCount $units 'not run', 'incomplete')) { 'INCOMPLETE' }
             else { 'PASSED' }
    $v.Closed = $true
    Write-ValidationProgress -Force
    $v.Log.Dispose()
    Write-ValidationFiles $state
    [Console]::WriteLine('')
    foreach ($line in Get-ValidationReport $state 10) { [Console]::WriteLine($line) }
    try { [Console]::OutputEncoding = $v.Encoding } catch { $null = $_ }
    return @{ PASSED = 0; FAILED = 1; INTERRUPTED = 1; INCOMPLETE = 2 }[$state]
}

function ConvertTo-ScriptArguments($Bound) {
    foreach ($key in $Bound.Keys) {
        if ($key -eq 'Verbose') { continue }
        $value = $Bound[$key]
        if ($value -is [switch]) { if ($value) { "-$key" } continue }
        "-$key"
        foreach ($item in @($value)) { "$item" }
    }
}

# Runs a script of this repository as one captured step with its own run folder. Returns the run's exit code.
function Invoke-CompactScript([string]$Script, $Bound, [string]$Title, [string]$Name, [string]$Group, [string]$LogName,
    [bool]$ShowVerbose = $false, [bool]$UseNinja = $false, [scriptblock]$Judge = $null, [string]$Root = '') {
    $shell = (Get-Process -Id $PID).Path
    $arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $Script) + @(ConvertTo-ScriptArguments $Bound)
    $command = ((@(Split-Path $Script -Leaf) + @(ConvertTo-ScriptArguments $Bound)) -join ' ')
    Start-Validation $Title $command @($Name) $ShowVerbose $Root
    try {
        $null = Invoke-ValidationStep $Name $Group $shell $arguments 28800 $LogName $Judge $UseNinja
        return (Complete-Validation)
    } finally {
        if (-not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
    }
}
