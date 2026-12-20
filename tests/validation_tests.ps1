# tools\_validation.ps1, tools\_validation_project.ps1 and the result lines of tools\_test_runner.ps1 with synthetic
# processes in an isolated temporary folder: no build, no device, no game.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$tools = Join-Path $PSScriptRoot '..\tools'
foreach ($file in '_common', '_test_history', '_progress', '_test_runner', '_headless_helpers', '_validation', '_validation_project') {
    . (Join-Path $tools "$file.ps1")
}

$script:failures = 0
$script:checks = 0
function Check([bool]$Condition, [string]$What) {
    $script:checks++
    if (-not $Condition) { $script:failures++; Write-Output "FAIL $What" }
}

$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\', '/')
$work = Join-Path $temp ('dcp-validation-tests-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$shell = (Get-Process -Id $PID).Path
$previous = @{}
foreach ($name in 'DCP_PROGRESS', 'GRADLE_USER_HOME', 'DCP_FAKE_PASSWORD', 'DCP_VALIDATION_CHILD', 'DCP_VALIDATION_SUITES', 'DCP_FAKE_BREAK', 'DCP_FAKE_TESTS', 'DCP_FAKE_NO_DEVICE') {
    $previous[$name] = [Environment]::GetEnvironmentVariable($name)
}
# The run that started this suite must not steer the simulated ones.
$env:DCP_VALIDATION_SUITES = ''
$env:DCP_FAKE_BREAK = ''
$env:DCP_FAKE_NO_DEVICE = ''
$realApkDir = Join-Path $PSScriptRoot '..\build\android\apk'
function Get-RealApkState {
    if (Test-Path -LiteralPath $realApkDir) { @(Get-ChildItem -LiteralPath $realApkDir -File | ForEach-Object { "$($_.Name)|$($_.Length)|$($_.LastWriteTimeUtc.Ticks)" }) -join "`n" }
}
$realApks = "$(Get-RealApkState)"
$env:DCP_PROGRESS = '0'
$env:GRADLE_USER_HOME = Join-Path $work 'gradle-home'
New-Item -ItemType Directory -Path $env:GRADLE_USER_HOME | Out-Null
[IO.File]::WriteAllText((Join-Path $env:GRADLE_USER_HOME 'gradle.properties'), "dcpReleaseStorePassword=gradle-secret-9x`n")
$env:DCP_FAKE_PASSWORD = 'env-secret-7q'
$console = [Console]::Out

function New-Script([string]$Name, [string]$Code) {
    $path = Join-Path $work "$Name.ps1"
    [IO.File]::WriteAllText($path, $Code, (New-Object Text.UTF8Encoding($true)))
    return $path
}
function Get-ShellArguments([string]$Script, [string[]]$More = @()) {
    return @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $Script) + $More
}
function Invoke-Synthetic([string]$Name, [string]$Code, [int]$Seconds = 120, [string]$Group = 'WINDOWS') {
    $file = New-Script ($Name -replace '[^A-Za-z0-9]+', '_') $Code
    return Invoke-ValidationStep $Name $Group $shell (Get-ShellArguments $file) $Seconds
}
# What the run prints on the terminal is collected instead.
function Start-Capture { $script:terminal = New-Object IO.StringWriter; [Console]::SetOut($script:terminal) }
function Stop-Capture { [Console]::SetOut($console); return $script:terminal.ToString() }
function Read-Text([string]$Path) { return Read-ValidationText $Path }

try {
    $logs = Join-Path $work 'logs'

    # A full success.
    Start-Capture
    Start-Validation 'Synthetic run' 'test.ps1 -Synthetic' @('one', 'two') $false $logs
    $null = Invoke-Synthetic 'one' "'hello from one'"
    Check ((Get-ValidationPercent) -eq 50) 'progress counts completed steps'
    $null = Invoke-Synthetic 'two' "[Console]::Error.WriteLine('only on stderr')"
    Check ((Get-ValidationPercent) -eq 99) 'progress is never 100 before the run is closed'
    $code = Complete-Validation
    $text = Stop-Capture
    $run = $script:Validation.Directory
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    Check ($code -eq 0 -and $summary.StartsWith('DRAGON VALIDATION PASSED')) 'success exits 0 and says PASSED'
    Check ($run.StartsWith($logs) -and (Split-Path $run -Leaf) -eq 'run_001') 'the run has its own numbered folder'
    Check ((Read-Text (Join-Path $run 'validation.log')).Contains('[one] hello from one')) 'standard output is logged with its step'
    Check ((Read-Text (Join-Path $run 'suites\two.log')).Contains('only on stderr')) 'standard error is logged'
    Check (-not $text.Contains('hello from one') -and -not $text.Contains([string][char]27)) 'the terminal gets no step output and no ANSI codes when redirected'
    $json = (Read-Text (Join-Path $logs 'latest\summary.json')) | ConvertFrom-Json
    Check ($json.result -eq 'PASSED' -and @($json.steps).Count -eq 2) 'summary.json lists the steps'

    # One compile error in several builds (run_087 of 2026-12-20): one cause, named once with every result it stopped.
    $leaf = Split-Path -Leaf $script:ValidationRepo
    Start-Capture
    Start-Validation 'Synthetic cause' 'test.ps1 -Synthetic' @('win', 'lin', 'apk', 'other') $false $logs
    $null = Invoke-Synthetic 'win' "'S:/code/$leaf/launcher/a.cpp:18:31: error: no viable conversion from ''A'' (aka ''x'')'; exit 1"
    $null = Invoke-Synthetic 'lin' "'/mnt/s/code/$leaf/launcher/a.cpp:18:31: error: no viable conversion from ''A'' (aka ''y'')'; exit 1" 120 'LINUX'
    $null = Invoke-Synthetic 'apk' "'C/C++: S:/code/$leaf/launcher/a.cpp:18:31: error: no viable conversion'; 'S:/code/$leaf/native/b.c:5:9: error: undeclared'; exit 1" 120 'ANDROID'
    Add-ValidationSkip 'other' 'WINDOWS' 'blocked' 'blocked: other did not build'
    $null = Complete-Validation
    $null = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    Check ($summary.Contains('Distinct compile errors: 2; 1 blocked results only wait for a build without them')) 'the same place in the source is one cause'
    Check ($summary.Contains("  launcher/a.cpp:18: no viable conversion from 'A'") -and $summary.Contains('      in win, lin, apk') -and $summary.Contains('  native/b.c:5: undeclared')) 'a cause names the results it stopped'
    Check ($summary.Contains('Passed: 0 | Failed: 3 | Crashed: 0 | Timed out: 0 | Skipped: 0 | Blocked: 1')) 'and every result still counts as it ended'
    $json = (Read-Text (Join-Path $logs 'latest\summary.json')) | ConvertFrom-Json
    Check (@($json.compileErrors).Count -eq 2 -and @($json.compileErrors[0].results).Count -eq 3) 'summary.json has the causes'

    # Signing values set only in this window reach a build the validator starts, and stay out of its log.
    $signing = [ordered]@{ ReleaseStoreFile = 'D:/fictitious/key.jks'; ReleaseStorePassword = 'fictitious-store-1'; ReleaseKeyAlias = 'fictitious'; ReleaseKeyPassword = 'fictitious-key-2' }
    $tools = Join-Path $script:ValidationRepo 'tools'
    try {
        foreach ($name in $signing.Keys) { Set-Item "env:ORG_GRADLE_PROJECT_dcp$name" $signing[$name] }
        Start-Capture
        Start-Validation 'Synthetic signing' 'test.ps1 -Synthetic' @('signing') $false $logs
        $step = Invoke-Synthetic 'signing' @"
. '$tools\_android_signing.ps1'
`$found = Get-ReleaseSigningSettings ''
"names=`$(`$found.Values.Count) sources=`$(@(`$found.Sources.Values | Select-Object -Unique) -join ',')"
"values `$(`$found.Values.Values -join ' ')"
"@
        $null = Complete-Validation
        $null = Stop-Capture
    } finally { foreach ($name in $signing.Keys) { Remove-Item "env:ORG_GRADLE_PROJECT_dcp$name" -ErrorAction SilentlyContinue } }
    $log = Read-Text $step.Log
    Check ($step.Status -eq 'passed' -and $log.Contains('names=4 sources=environment')) "a validated build resolves the four signing values: $log"
    Check (-not $log.Contains('fictitious-store-1') -and -not $log.Contains('fictitious-key-2')) 'and the passwords are masked'

    # Independent failures, a crash, a timeout, a blocked step and large output.
    Start-Capture
    Start-Validation 'Synthetic failures' 'test.ps1 -Synthetic' @('flood', 'compile', 'link', 'assert', 'crash', 'slow', 'blocked', 'after') $false $logs
    $flood = Invoke-Synthetic 'flood' @'
[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
foreach ($i in 1..1500) { "making all in crypto/openssl $i"; "> Task :app:merge$i"; "Verifying alignment of entry $i (OK)" }
'UTF-8 ' + [char]0xE7 + [char]0xE3 + 'o'
"password=$env:DCP_FAKE_PASSWORD"
"leaked $env:DCP_FAKE_PASSWORD and gradle-secret-9x"
'@
    $null = Invoke-Synthetic 'compile' "'[1/3] one'; 'src/a.c:12:5: error: unknown type name ''x'''; '   12 |     x y;'; 'src/a.c:12:5: error: unknown type name ''x'''; exit 1"
    $null = Invoke-Synthetic 'link' "'ld.lld: error: undefined symbol: dcp_missing'; '>>> referenced by b.c'; exit 1"
    $null = Invoke-Synthetic 'assert' "'FAIL: seats stay assigned'; 'expected: 2'; 'observed: 1'; exit 1"
    $crash = Invoke-Synthetic 'crash' 'exit -1073741819'
    $slow = Invoke-Synthetic 'slow' "'started'; Start-Sleep 60" 3
    Add-ValidationSkip 'blocked' 'ANDROID' 'blocked' 'its prerequisite failed'
    $after = Invoke-Synthetic 'after' "'still runs'"
    $code = Complete-Validation
    $text = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    $everything = -join @(Get-ChildItem -LiteralPath $script:Validation.Directory -Recurse -File | ForEach-Object { Read-Text $_.FullName })
    Check ($code -eq 1 -and $summary.StartsWith('DRAGON VALIDATION FAILED')) 'failures exit 1'
    Check ($after.Status -eq 'passed') 'a step after failures, a crash and a timeout still runs'
    Check ($crash.Status -eq 'crashed' -and $slow.Status -eq 'timeout') 'a crash and a timeout are told apart'
    Check ($summary.Contains('[blocked] blocked: its prerequisite failed')) 'a blocked step says why and is not passed'
    Check ($summary -match 'error: unknown type name ''x''\s+\(x2\)') 'repeated compiler errors are grouped'
    Check ($summary.Contains('undefined symbol: dcp_missing') -and $summary.Contains('>>> referenced by b.c')) 'a linker error keeps its context'
    Check ($summary.Contains('FAIL: seats stay assigned') -and $summary.Contains('observed: 1')) 'an assertion keeps expected and observed'
    Check ($summary.Contains('Passed: 2 | Failed: 3 | Crashed: 1 | Timed out: 1 | Skipped: 0 | Blocked: 1')) 'the totals count every state'
    Check ($everything.Contains('leaked *** and ***') -and -not $everything.Contains('env-secret-7q') -and -not $everything.Contains('gradle-secret-9x')) 'no credential reaches a log or report'
    Check ($everything.Contains('UTF-8 ' + [char]0xE7 + [char]0xE3 + 'o')) 'UTF-8 is kept'
    Check ((Read-Text $flood.Log).Contains('Verifying alignment of entry 1500')) 'large output is logged whole'
    Check ($text.Length -lt 20000 -and -not $text.Contains('Verifying alignment') -and -not $text.Contains('> Task :app')) 'OpenSSL, Gradle and zipalign floods stay off the terminal'
    Check (Test-Path -LiteralPath (Join-Path $logs 'run_001\summary.txt')) 'earlier runs are kept'
    Check (@(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq $PID }).Count -eq 1) 'the run stops no process but its own'

    # Ctrl+C: the running step is stopped and a partial report remains.
    Start-Capture
    Start-Validation 'Synthetic interruption' 'test.ps1 -Synthetic' @('long', 'never') $false $logs
    $file = New-Script 'long' "'work in progress'; Start-Sleep 60"
    $step = New-ValidationStep 'long' 'WINDOWS'
    $script:Validation.Current = $step
    $script:Validation.Job = Start-ValidationProcess $shell (Get-ShellArguments $file) 120
    $processId = $script:Validation.Job.Process.Id
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-Text $step.Log).Contains('work in progress') -and [DateTime]::UtcNow -lt $deadline) {
        Read-ValidationOutput $script:Validation.Job $step
        Start-Sleep -Milliseconds 100
    }
    Check ((Read-Text $step.Log).Contains('work in progress')) 'a step log is written while the step runs'
    $code = Complete-Validation -Interrupted
    $null = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    Check ($code -eq 1 -and $summary.StartsWith('DRAGON VALIDATION INTERRUPTED') -and $summary.Contains('long: INTERRUPTED')) 'an interruption is recorded, never PASS'
    Check ($summary.Contains('Never started: never')) 'pending steps are listed'
    Check (-not (Get-Process -Id $processId -ErrorAction SilentlyContinue)) 'the interrupted process is stopped'

    # An interactive terminal redraws one area.
    $env:DCP_PROGRESS = '1'
    Start-Capture
    Start-Validation 'Synthetic progress' 'test.ps1 -Synthetic' @('ninja') $false $logs
    $step = New-ValidationStep 'ninja' 'WINDOWS'
    $step.UseNinja = $true
    $script:Validation.Current = $step
    Check ((Get-ValidationPercent) -eq 0) 'no percentage is invented without task counts'
    Add-ValidationLine $step '[134/200] compiling'
    Check ((Get-ValidationPercent) -eq 67) 'ninja task counts give a real percentage'
    Write-ValidationProgress -Force
    Write-ValidationProgress -Force
    $lines = @(Get-ValidationProgressLines)
    Check ($lines[0].EndsWith('67%') -and $lines[2].Contains('ninja 134/200') -and $lines[3] -eq 'Completed: 0/1') 'the area names the stage, step, progress and counts'
    Complete-ValidationStep $step 'passed'
    $script:Validation.Current = $null
    $null = Complete-Validation
    $text = Stop-Capture
    Check ($text.Contains("$([char]27)[6A") -and -not $text.Contains("$([char]27)[2J")) 'the area is redrawn in place without clearing the screen'
    $env:DCP_PROGRESS = '0'

    # Verbose echoes every line and keeps the logs.
    Start-Capture
    Start-Validation 'Synthetic verbose' 'test.ps1 -Verbose' @('loud') $true $logs
    $null = Invoke-Synthetic 'loud' "'a detailed line'"
    $null = Complete-Validation
    $text = Stop-Capture
    Check ($text.Contains('a detailed line') -and (Read-Text (Join-Path $logs 'latest\validation.log')).Contains('a detailed line')) '-Verbose prints and logs every line'

    # One script of the repository run by hand: its arguments, without -Verbose, and its exit code.
    $script = New-Script 'compact' "'compact output'; exit 3"
    Start-Capture
    $code = Invoke-CompactScript $script @{ Verbose = $true; Fex = [switch]$true } 'Compact' 'compact step' 'ANDROID' 'compact.log' $false $false $null $logs
    $text = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    Check ($code -eq 1 -and $summary.Contains('Command:  compact.ps1 -Fex') -and $summary.Contains('exit code 3')) 'a wrapped script reports its own failure'
    Check (-not $text.Contains('-Verbose') -and -not $text.Contains('compact output  ')) 'the wrapped script gets its own arguments'

    # tools\build-android.ps1 run by hand: the APK it leaves is checked against its record.
    $fakeRoot = Join-Path $work 'fakeroot'
    New-Item -ItemType Directory -Path (Join-Path $fakeRoot 'tools'), (Join-Path $fakeRoot 'build\android\apk') | Out-Null
    $fakeBuild = Join-Path $fakeRoot 'tools\build-android.ps1'
    [IO.File]::WriteAllText($fakeBuild, @'
param([string]$Configuration = 'Debug', [switch]$Fex, [switch]$Gpu)
if ($env:DCP_FAKE_BREAK) { exit 0 }
$apk = Join-Path (Split-Path $PSScriptRoot -Parent) "build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-$($Configuration.ToLowerInvariant()).apk"
[IO.File]::WriteAllText($apk, "$Fex $Gpu")
$sha = (Get-FileHash -LiteralPath $apk -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText(($apk -replace '\.apk$', '.build.txt'), "fingerprint=$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss'))-test`nsha256=$sha`n")
'@)
    Start-Capture
    $code = Invoke-CompactAndroidBuild $fakeBuild @{ Fex = [switch]$true; Gpu = [switch]$true } $logs
    $null = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    Check ($code -eq 0 -and $summary.Contains('Android arm64-v8a Debug + FEX + GPU: PASS') -and $summary.Contains('FEX on | GPU on') -and $summary.Contains('SHA-256 ')) 'one Android build reports its configuration and APK'
    $env:DCP_FAKE_BREAK = '1'
    Start-Sleep -Milliseconds 1100
    Start-Capture
    $code = Invoke-CompactAndroidBuild $fakeBuild @{ Fex = [switch]$true } $logs
    $null = Stop-Capture
    Check ($code -eq 1 -and (Read-Text (Join-Path $logs 'latest\summary.txt')).Contains('from an earlier build')) 'a build that leaves the old APK is not a success'
    Remove-Item Env:\DCP_FAKE_BREAK

    # tools\build-android-device.ps1 with a stand-in for the device steps: its plan, logs and exit code.
    $deviceRoot = Join-Path $work 'deviceroot'
    $deviceTools = Join-Path $deviceRoot 'tools'
    New-Item -ItemType Directory -Path $deviceTools, (Join-Path $deviceRoot 'android') | Out-Null
    foreach ($name in 'build-android-device.ps1', '_common.ps1', '_validation.ps1', '_test_runner.ps1') {
        Copy-Item -LiteralPath (Join-Path $tools $name) -Destination (Join-Path $deviceTools $name)
    }
    foreach ($name in '_android_package.ps1', '_android_signing.ps1', '_android_logs.ps1', '_android_adb.ps1') {
        [IO.File]::WriteAllText((Join-Path $deviceTools $name), '')
    }
    [IO.File]::WriteAllText((Join-Path $deviceRoot 'CMakeLists.txt'), "project(dragons_crown_pro_pc VERSION 2.0.0)`n")
    [IO.File]::WriteAllText((Join-Path $deviceTools 'build-android.ps1'), "'fake release build'; if (`$env:DCP_FAKE_BREAK) { 'x.c:1:1: error: fake'; exit 9 }`n")
    [IO.File]::WriteAllText((Join-Path $deviceTools '_android_device.ps1'), @'
function Get-Adb { 'adb-stand-in' }
function Get-Java { 'java-stand-in' }
function Get-AndroidSdk { '' }
function Get-GradleProperty($name) { '1' }
function Read-ReleaseCertificatePin($path) { 'pin' }
function New-ApkVerifiers { @{ Signer = {}; Badging = {} } }
function Get-BuildShell { (Get-Process -Id $PID).Path }
function Get-DeviceBuildArguments($script) { @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $script) }
function Write-DeviceDeployResult($result) { Write-Host "deploy ok=$($result.Ok)" }
function Invoke-AndroidDeviceDeploy($options) {
    $stage = '[3/5] Building Android APK'
    if (-not $options.CopyOnly) {
        $code = & $options.Build
        if ($code -ne 0) { return [pscustomobject]@{ Ok = $false; Stage = $stage; Error = "the build failed with exit code $code"; Report = $null } }
    }
    if ($env:DCP_FAKE_NO_DEVICE) { return [pscustomobject]@{ Ok = $false; Stage = '[1/5] Detecting Android device'; Error = 'no authorized USB device'; Report = $null } }
    $report = [ordered]@{ 'Version' = '2.0.0'; 'Build fingerprint' = 'f'; 'SHA-256' = 's'; 'Destination' = '/sdcard/Download/x.apk'; 'Media index' = 'listed' }
    [pscustomobject]@{ Ok = $true; Stage = '[5/5] Copying APK to device'; Error = ''; Report = $report }
}
'@)
    function Invoke-DeviceScript([string[]]$More = @()) {
        $output = & $shell (Get-ShellArguments (Join-Path $deviceTools 'build-android-device.ps1') $More) 2>&1
        $code = $LASTEXITCODE
        return @{ Code = $code; Output = ($output -join "`n"); Summary = (Read-Text (Join-Path $deviceRoot 'build\logs\validation\latest\summary.txt')) }
    }
    $sent = Invoke-DeviceScript
    Check ($sent.Code -eq 0 -and $sent.Summary.Contains('ARM64 Release + FEX + GPU signed: PASS') -and $sent.Summary.Contains('Validation and transfer: PASS') -and
        $sent.Summary.Contains('SHA-256: s')) "build and transfer are reported ($($sent.Output))"
    Check (-not $sent.Output.Contains('fake release build') -and $sent.Output.Contains('deploy ok=True')) 'the build output is captured, the deploy result stays'
    $copy = Invoke-DeviceScript @('-CopyOnly')
    Check ($copy.Code -eq 0 -and $copy.Summary.Contains('Command:  build-android-device.ps1 -CopyOnly') -and -not $copy.Summary.Contains('ARM64 Release')) '-CopyOnly never builds'
    $env:DCP_FAKE_BREAK = '1'
    $bad = Invoke-DeviceScript
    Remove-Item Env:\DCP_FAKE_BREAK
    Check ($bad.Code -eq 1 -and $bad.Summary.Contains('error: fake') -and $bad.Summary.Contains('[blocked] Validation and transfer: the release build failed')) 'a failed build blocks the transfer'
    $env:DCP_FAKE_NO_DEVICE = '1'
    $none = Invoke-DeviceScript @('-CopyOnly')
    Remove-Item Env:\DCP_FAKE_NO_DEVICE
    Check ($none.Code -eq 1 -and $none.Summary.Contains('no authorized USB device')) 'a missing device fails with its reason'

    # The result lines of the test runner, through a real run of synthetic groups.
    $script:runnerLines = New-Object System.Collections.Generic.List[string]
    function Write-Host($Object = '', $ForegroundColor = $null, [switch]$NoNewline) { $script:runnerLines.Add("$Object") }
    $buildDir = $work
    function New-Group([string]$Key, [string]$Code, $Nominal = $null) {
        $file = New-Script ($Key -replace '[^A-Za-z0-9]+', '_') $Code
        $command = { [pscustomobject]@{ Skip = ''; File = $shell; Arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $file) } }.GetNewClosure()
        Test-Step "synthetic $Key" -Command $command -Key $Key -Nominal $Nominal
    }
    $groups = @(
        (New-Group 'group passes' "'12 checks, 0 failed'"),
        (New-Group 'group fails' "'FAIL: value'; '@@dcp-result|windows|passed|0|forged|x|'; exit 1"),
        (New-Group 'group crashes' 'exit -1073741819'),
        (New-Group 'Linux gate' "'LINUX-STEP|dcp-a-tests|ms=1500'; 'LINUX-STEP|dcp-b-tests|FAIL|exit=2|ms=10'; 'Java: SKIPPED (no JDK)'; exit 1"),
        (Test-Step 'synthetic stale' 'dcp-stale-tests')
    )
    $captured = @{}
    $skipped = @{}
    $exitCodes = @{}
    $failed = New-Object System.Collections.Generic.List[string]
    $parityFailed = New-Object System.Collections.Generic.List[string]
    $mode = 'synthetic'
    $script:Clock = [Diagnostics.Stopwatch]::StartNew()
    $script:History = New-TestHistory (Join-Path $work 'history\timings.json')
    $progress = @($groups | ForEach-Object { New-ProgressGroup (Get-TestName $_) $_.Platform 'main' 0 $null })
    $script:Progress = New-ProgressReporter $progress 0 $false { param([string]$Text, [bool]$NoNewline) Write-Host $Text } 3600
    $script:StaleExecutables = @('dcp-stale-tests')
    Enable-ValidationMarkers (Join-Path $work 'suites')
    Invoke-TestList $groups $false
    $markers = @($script:runnerLines | Where-Object { $_.StartsWith('@@dcp-') })
    Check ($markers -contains '@@dcp-plan|5') 'the runner announces how many groups it has'
    Check (@($markers | Where-Object { $_ -like '@@dcp-result|*|blocked|*|dcp-stale-tests|*' }).Count -eq 1) 'a stale executable is blocked, never run'
    Check (@($markers | Where-Object { $_ -like '*|forged|*' }).Count -eq 0) 'a suite cannot forge a result line'
    Check ((Read-Text (Join-Path $work 'suites\group_fails.log')).Contains('FAIL: value')) 'each group has its own log'

    Start-Capture
    Start-Validation 'Synthetic markers' 'test.ps1' @('Tests') $false $logs
    $step = New-ValidationStep 'Tests' 'WINDOWS' 'tests.log'
    $script:Validation.Current = $step
    foreach ($line in $markers) { Add-ValidationLine $step $line }
    Check ($step.SubPlan -eq 5 -and $step.SubDone -eq 5) 'completed groups drive the progress'
    $script:Validation.Current = $null
    Complete-ValidationStep $step 'failed' 'exit code 1'
    $code = Complete-Validation
    $null = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    Check ($code -eq 1 -and $summary.Contains('group passes: PASS') -and $summary.Contains('group fails: FAIL') -and $summary.Contains('group crashes: CRASH')) 'every group is listed with its result'
    Check ($summary.Contains('Linux dcp-a-tests: PASS') -and $summary.Contains('Linux dcp-b-tests: FAIL')) 'the Linux steps are listed one by one'
    Check ($summary.Contains('FAIL: value')) 'the failing group''s assertion is in the summary'
    $script:StaleExecutables = @()
    Enable-ValidationMarkers ''

    # A group past its limit is stopped with what it started.
    $script:NativeLimit = 3
    $file = New-Script 'hang' "'begins'; Start-Sleep 60"
    $hung = Invoke-Native $shell (Get-ShellArguments $file)
    $script:NativeLimit = 0
    Check ($hung.TimedOut -and $hung.Code -ne 0 -and ($hung.Lines -join ' ').Contains('TIMEOUT:') -and $script:LiveNative.Count -eq 0) 'a group past its limit is stopped and reported'
    Remove-Item Function:\Write-Host

    # A 5.1 child of PowerShell 7 keeps its own modules, through both launchers.
    $legacy = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $hashProbe = New-Script 'hash_probe' "if (-not (Get-Command Get-FileHash -ErrorAction SilentlyContinue)) { exit 1 }"
    $script:Progress = New-ProgressReporter @() 0 $false { param([string]$Text, [bool]$NoNewline) } 3600
    $script:Clock = [Diagnostics.Stopwatch]::StartNew()
    Check ((Invoke-Native $legacy (Get-ShellArguments $hashProbe)).Code -eq 0) 'a test group in Windows PowerShell has Get-FileHash'
    Start-Capture
    Start-Validation 'Synthetic legacy child' 'test.ps1' @('hash') $false $logs
    $hashStep = Invoke-ValidationStep 'hash' 'WINDOWS' $legacy (Get-ShellArguments $hashProbe) 60
    $null = Complete-Validation
    $null = Stop-Capture
    Check ($hashStep.Status -eq 'passed') 'a validation step in Windows PowerShell has Get-FileHash'

    # One build log reference, and an APK that a later build wrote over is not offered as available.
    $sharedApk = Join-Path $work 'shared.apk'
    Start-Capture
    Start-Validation 'Synthetic artifacts' 'test.ps1' @('first', 'second') $false $logs
    foreach ($name in 'first', 'second') {
        $write = New-Script "write_$name" "'Build log: x.log'; 'Build log: x.log'; [IO.File]::WriteAllText('$sharedApk', '$name')"
        $judge = { param($step, $status) return @{ Info = @("APK $sharedApk", "SHA-256 $((Get-FileHash -LiteralPath $sharedApk -Algorithm SHA256).Hash.ToLowerInvariant())") } }
        $null = Invoke-ValidationStep $name 'ANDROID' $shell (Get-ShellArguments $write) 60 '' $judge
    }
    $null = Complete-Validation
    $null = Stop-Capture
    $summary = Read-Text (Join-Path $logs 'latest\summary.txt')
    $json = (Read-Text (Join-Path $logs 'latest\summary.json')) | ConvertFrom-Json
    $first = @($json.steps)[0].info -join "`n"
    $second = @($json.steps)[1].info -join "`n"
    Check (([regex]::Matches($summary, 'Build log: x\.log')).Count -eq 2) 'each step names its build log once'
    Check ($first.Contains('APK replaced after this step') -and $first.Contains('SHA-256 ') -and $second.Contains("APK $sharedApk")) 'an overwritten APK is recorded as history'
    Check ($summary.Contains('a later build of the same variant') -and $summary.Contains('Steps: 2 passed of 2 completed, 2 planned') -and
        $summary.Contains("Passed: $($json.totals.passed) | Failed: $($json.totals.failed)")) 'summary.txt and summary.json agree'

    # Interrupting a step ends what it started in WSL, and nothing else.
    $distro = $null
    if (Get-Command wsl.exe -ErrorAction SilentlyContinue) {
        $listed = Invoke-Wsl @('--list', '--quiet')
        $distro = $listed.Lines | ForEach-Object { $_.Trim() } | Where-Object { $_ -eq 'UbuntuBuild' } |
            Where-Object { (Invoke-Wsl @('-d', $_, '--exec', 'bash', '-c', 'true')).Code -eq 0 } | Select-Object -First 1
    }
    if (-not $distro) { Write-Output 'WSL interruption: SKIPPED (UbuntuBuild is not registered)' }
    else {
        function Test-LinuxAlive([string]$Id) { return (Invoke-Wsl @('-d', $distro, '--exec', 'bash', '-c', "kill -0 $Id")).Code -eq 0 }
        $outside = New-Object System.Diagnostics.ProcessStartInfo('wsl.exe')
        $outside.Arguments = ConvertTo-ArgumentString @('-d', $distro, '--exec', 'bash', '-c', 'echo $$; exec sleep 45')
        $outside.UseShellExecute = $false
        $outside.CreateNoWindow = $true
        $outside.RedirectStandardInput = $true
        $outside.RedirectStandardOutput = $true
        $null = Set-ChildEnvironment $outside 'wsl.exe'
        $unrelated = [Diagnostics.Process]::Start($outside)
        $unrelated.StandardInput.Close()
        $unrelatedId = "$($unrelated.StandardOutput.ReadLine())".Trim()
        $linux = 'setsid sleep 40 & echo PID $!; echo PID $$; sleep 40'
        $nested = New-Script 'nested_wsl' "& wsl.exe -d '$distro' --exec bash -c '$linux'"
        foreach ($case in @(@{ Name = 'direct'; File = 'wsl.exe'; Arguments = @('-d', $distro, '--exec', 'bash', '-c', $linux) },
                            @{ Name = 'nested'; File = $shell; Arguments = (Get-ShellArguments $nested) })) {
            Start-Capture
            Start-Validation 'Synthetic WSL interruption' 'test.ps1' @('wsl') $false $logs
            $step = New-ValidationStep 'wsl' 'LINUX'
            $script:Validation.Current = $step
            $script:Validation.Job = Start-ValidationProcess $case.File $case.Arguments 60
            $deadline = [DateTime]::UtcNow.AddSeconds(30)
            do {
                Read-ValidationOutput $script:Validation.Job $step
                $ids = @([regex]::Matches((Read-Text $step.Log), '(?m)^PID (\d+)') | ForEach-Object { $_.Groups[1].Value })
                Start-Sleep -Milliseconds 100
            } while ($ids.Count -lt 2 -and [DateTime]::UtcNow -lt $deadline)
            $alive = @($ids | Where-Object { Test-LinuxAlive $_ }).Count
            $code = Complete-Validation -Interrupted
            $null = Stop-Capture
            Check ($alive -eq 2) "the $($case.Name) WSL step is running before the interruption"
            Check (@($ids | Where-Object { Test-LinuxAlive $_ }).Count -eq 0) "interrupting a $($case.Name) WSL step leaves no Linux process"
            Check ($code -eq 1 -and (Read-Text (Join-Path $logs 'latest\summary.txt')).StartsWith('DRAGON VALIDATION INTERRUPTED')) "a $($case.Name) WSL interruption is recorded"
        }
        Check ((Test-LinuxAlive $unrelatedId)) 'another run''s Linux process keeps running'
        $null = Invoke-Wsl @('-d', $distro, '--exec', 'bash', '-c', "kill $unrelatedId")
        $null = $unrelated.WaitForExit(10000)
        $unrelated.Dispose()
    }

    # test.ps1 -AndroidAll and -All with synthetic build and test scripts.
    $apkDir = Join-Path $work 'apk'
    New-Item -ItemType Directory -Path $apkDir | Out-Null
    $callLog = Join-Path $work 'calls.log'
    $fake = New-Script 'fake' @"
`$id = `$args[0]
`$rest = @(`$args | Select-Object -Skip 1)
Add-Content -LiteralPath '$callLog' -Value "`$id `$(`$rest -join ' ')"
if (`$id -eq 'tests' -and `$env:DCP_FAKE_TESTS) { '@@dcp-plan|1'; '@@dcp-result|windows|passed|1|synthetic tests|x|'; `$env:DCP_FAKE_TESTS; exit 3 }
if (`$id -eq 'tests') { '@@dcp-plan|1'; '@@dcp-result|windows|passed|1|Android synthetic tests|x|'; exit 0 }
if (`$id -ne 'android-build' -or `$rest -contains '-Check') { "ran `$id"; exit 0 }
`$abi = if (`$rest -contains 'x86_64') { 'x86_64' } else { 'arm64-v8a' }
`$configuration = if (`$rest -contains 'Release') { 'release' } else { 'debug' }
if (`$env:DCP_FAKE_BREAK -and `$rest -contains '-Fex' -and `$rest -notcontains '-Gpu') { 'fex.cpp:3:1: error: broken on purpose'; Start-Sleep -Milliseconds 1100; exit 1 }
if (`$env:DCP_FAKE_BREAK -and `$rest -contains '-Gpu' -and `$configuration -eq 'debug') { exit 0 }
`$apk = Join-Path '$apkDir' "dragons-crown-pro-pc-android-`$abi-`$configuration.apk"
[IO.File]::WriteAllText(`$apk, "`$rest")
`$stamp = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss')
[IO.File]::WriteAllText((`$apk -replace '\.apk`$', '.build.txt'), "fingerprint=`$stamp-test`nsha256=`$((Get-FileHash -LiteralPath `$apk -Algorithm SHA256).Hash.ToLowerInvariant())`n")
exit 0
"@

    function Invoke-Orchestration([bool]$All, [string]$SigningError, [bool]$SkipLinux = $true) {
        Remove-Item -LiteralPath $callLog -Force -ErrorAction SilentlyContinue
        $context = New-ProjectValidationContext $work $false $SkipLinux
        $context.ApkDir = $apkDir
        $context.ValidationRoot = $logs
        $context.Command = { param($id, $arguments) @{ File = $shell; Arguments = (Get-ShellArguments $fake (@($id) + @($arguments | Where-Object { $_ }))) } }
        $context.Signing = { [pscustomobject]@{ Error = $SigningError; Sources = 'synthetic' } }
        $context.FinalCheck = { param($apk, $notBefore) @{ Error = ''; Info = @('synthetic check') } }
        $context.LinuxDistro = { $null }
        Start-Capture
        $code = Invoke-ProjectValidation $context $All $false
        $null = Stop-Capture
        $results = @{}
        foreach ($result in $script:Validation.Results) { $results[$result.Name] = $result.Status }
        return @{ Code = $code; Results = $results; Calls = @(Get-Content -LiteralPath $callLog); Summary = (Read-Text (Join-Path $logs 'latest\summary.txt'))
                  Order = @($script:Validation.Results | Where-Object { -not $_.Parent } | ForEach-Object { $_.Name }) }
    }

    $env:DCP_FAKE_BREAK = '1'
    $broken = Invoke-Orchestration $false ''
    Check (($broken.Order -join '|') -eq ((Get-ProjectValidationPlan $false) -join '|')) 'the steps run one by one in the planned order'
    Check ($broken.Results['ARM64 Debug'] -eq 'passed' -and $broken.Results['ARM64 Debug + FEX'] -eq 'failed' -and
        $broken.Results['x86_64 Debug'] -eq 'passed') 'a broken configuration does not stop the other ones'
    Check ($broken.Results['ARM64 Debug + FEX + GPU'] -eq 'failed' -and $broken.Summary.Contains('from an earlier build')) 'an APK left by an earlier build is rejected'
    Check ($broken.Results['ARM64 Release + FEX + GPU signed'] -eq 'passed' -and $broken.Results['Final APK validation'] -eq 'passed' -and $broken.Code -eq 1) 'the release is still validated and the run fails'
    Check ($broken.Summary.Contains('error: broken on purpose') -and $broken.Summary.Contains('Android synthetic tests: PASS')) 'compile errors and Android test results are in the summary'
    Check (@($broken.Calls | Where-Object { $_ -match 'Release' -and $_ -match '-RequireSigned' -and $_ -match '-NoDist' }).Count -eq 1) 'the release is always signed and leaves dist alone'
    Check (@($broken.Calls | Where-Object { $_ -notmatch '^(android-build|tests)( |$)' -or $_ -match 'adb|install|device' }).Count -eq 0) 'nothing is copied to a device'

    $env:DCP_FAKE_BREAK = ''
    $unsigned = Invoke-Orchestration $false 'release signing is not configured'
    Check ($unsigned.Results['Release signing'] -eq 'failed' -and $unsigned.Results['ARM64 Release + FEX + GPU signed'] -eq 'blocked' -and
        $unsigned.Results['Final APK validation'] -eq 'blocked' -and $unsigned.Code -eq 1) 'without signing the release is blocked and nothing falls back'
    Check (@($unsigned.Calls | Where-Object { $_ -match 'Release' }).Count -eq 0 -and $unsigned.Results['x86_64 Debug'] -eq 'passed') 'the Debug builds still run'
    $clean = Invoke-Orchestration $false ''
    Check ($clean.Code -eq 0 -and $clean.Summary.StartsWith('DRAGON VALIDATION PASSED')) 'every step passing exits 0'
    $all = Invoke-Orchestration $true ''
    Check ($all.Results['Windows build'] -eq 'passed' -and $all.Results['Linux build (WSL)'] -eq 'skipped' -and $all.Results['ARM64 Debug'] -eq 'passed' -and
        @($all.Calls | Where-Object { $_ -match '^tests -Full' }).Count -eq 1 -and -not $all.Results.ContainsKey('Android tests')) '-All runs Windows, the full tests and the Android builds once'
    Check ($all.Code -eq 0 -and $all.Order[0] -eq 'Release signing') 'a whole run with nothing missing passes, and asked for the signing key before it built anything'
    $env:DCP_FAKE_TESTS = 'INCOMPLETE: nothing failed, but part of the required validation did not run:'
    $partial = Invoke-Orchestration $true ''
    Check ($partial.Code -eq 2 -and $partial.Summary.StartsWith('DRAGON VALIDATION INCOMPLETE') -and $partial.Summary.Contains('Full tests (Windows and Linux): INCOMPLETE') -and
        $partial.Results['ARM64 Debug'] -eq 'passed') 'tests that did not all run leave the whole run INCOMPLETE, never passed or failed'
    $env:DCP_FAKE_TESTS = 'an assertion aborted the script'
    $aborted = Invoke-Orchestration $true ''
    Check ($aborted.Code -eq 1 -and $aborted.Results['Full tests (Windows and Linux)'] -eq 'failed') 'exit code 3 without its INCOMPLETE line is a failure'
    $env:DCP_FAKE_TESTS = ''
    $real = Get-ProjectStepCommand (New-ProjectValidationContext $work $true $true) 'tests' @('-Full')
    Check ((($real.Arguments | Select-Object -Skip 4) -join ' ') -match 'tools.test\.ps1 -Full -StrictRegional -SkipLinux$') 'the official test script gets the run''s options'
    $noLinux = Invoke-Orchestration $true '' $false
    Check ($noLinux.Results['Linux build (WSL)'] -eq 'blocked' -and $noLinux.Code -eq 1) 'a required Linux build without WSL is blocked, not passed'
    Check ("$(Get-RealApkState)" -ceq $realApks) 'the real APKs and their records are untouched'

    # After a failed build only the targets that fail on their own are stale. A dry run would name them all.
    function Get-Stale {
        function ninja { $global:LASTEXITCODE = $(if ($args[-1] -eq 'broken') { 1 } else { 0 }); if ($args -contains '-n') { $global:LASTEXITCODE = 0; '[1/2] Re-running CMake...' } }
        . (Join-Path $PSScriptRoot '..\tools\_validation.ps1')
        @(Get-StaleTargets $work @('built', 'broken', 'also-built'))
    }
    $stale = @(Get-Stale)
    Check (($stale -join ',') -eq 'broken') "only the target that does not build is stale: $($stale -join ',')"
} finally {
    [Console]::SetOut($console)
    foreach ($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name, $previous[$name]) }
    $full = [IO.Path]::GetFullPath($work)
    if ($full.StartsWith($temp + [IO.Path]::DirectorySeparatorChar) -and (Split-Path $full -Leaf) -like 'dcp-validation-tests-?*') {
        Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Output "validation tests: $script:checks checks, $script:failures failed"
if ($script:failures) { exit 1 }
exit 0
