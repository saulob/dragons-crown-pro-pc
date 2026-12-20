<#
.SYNOPSIS
  Static test of tools\build.ps1: dragons_crown_pro.exe is a Windows-subsystem program, so every call-operator run of
  the loader must be piped, or the script moves on while that process is still alive and its own duplicate check
  reports it as already running. Static test of tools\test.ps1: it refreshes the dependencies before building, or a changed
  gpu\patches set is compiled against the stale checkout.
#>
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$script = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path 'tools\build.ps1'
$tokens = $null
$errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($script, [ref]$tokens, [ref]$errors)
$failures = 0
if ($errors.Count -gt 0) {
    Write-Host "FAIL: build.ps1 does not parse ($($errors.Count) errors)"
    $failures++
}

$calls = $ast.FindAll({
        param($node)
        $node -is [Management.Automation.Language.PipelineAst] -and
        $node.PipelineElements[0] -is [Management.Automation.Language.CommandAst] -and
        $node.PipelineElements[0].InvocationOperator -eq [Management.Automation.Language.TokenKind]::Ampersand -and
        $node.PipelineElements[0].CommandElements[0].Extent.Text -eq '$loader'
    }, $true)

if (@($calls).Count -eq 0) {
    Write-Host 'FAIL: build.ps1 no longer runs the loader with the call operator; update this test'
    $failures++
}
foreach ($call in $calls) {
    if ($call.PipelineElements.Count -lt 2) {
        Write-Host "FAIL: the loader is run without a pipe, so PowerShell does not wait for it: $($call.Extent.Text)"
        $failures++
    }
}
$prepare = @($calls | Where-Object { $_.Extent.Text -match '--prepare-image' })
if ($prepare.Count -ne 1) {
    Write-Host 'FAIL: expected exactly one --prepare-image call'
    $failures++
}

$buildCommands = @($ast.FindAll({ param($node) $node -is [Management.Automation.Language.CommandAst] }, $true))
$logStart = @($buildCommands | Where-Object { $_.GetCommandName() -eq 'Start-BuildLog' })
$logStop = @($buildCommands | Where-Object { $_.GetCommandName() -eq 'Stop-BuildLog' })
if ($logStart.Count -ne 1 -or $logStop.Count -lt 1) {
    Write-Host 'FAIL: build.ps1 must start exactly one numbered build log and stop it when the build ends'
    $failures++
}
$logged = @($buildCommands | Where-Object { $_.GetCommandName() -eq 'Invoke-Logged' } | ForEach-Object { $_.CommandElements[1].Extent.Text })
foreach ($tool in "'cmake'", "'ninja'") {
    if ($logged -notcontains $tool) {
        Write-Host "FAIL: build.ps1 must run $tool through Invoke-Logged so its output reaches the build log"
        $failures++
    }
}
$commonText = Get-Content -Raw -LiteralPath (Join-Path (Split-Path $script -Parent) '_common.ps1')
if ($commonText -notmatch 'CreateNew' -or $commonText -notmatch 'build\\logs\\build') {
    Write-Host 'FAIL: _common.ps1 must reserve each build log with CreateNew under build\logs\build'
    $failures++
}

if ($commonText -notmatch "'build_\{0:D3\}\.log'" -or $commonText -match '(?m)^\s*(?!#).*dragons_crown_pro_') {
    Write-Host 'FAIL: the build log must be build_NNN.log; dragons_crown_pro_NNN.log is the loader run log, so one build -Run must not allocate two'
    $failures++
}
$buildText = Get-Content -Raw -LiteralPath $script
if ($buildText -match '(?m)^\s*(?!#)[^#\r\n]*--logs?\b') {
    Write-Host 'FAIL: build.ps1 must leave the run log to the loader (no --log or --logs argument)'
    $failures++
}

$testScript = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path 'tools\test.ps1'
$testAst = [Management.Automation.Language.Parser]::ParseFile($testScript, [ref]$tokens, [ref]$errors)
if ($errors.Count -gt 0) {
    Write-Host "FAIL: test.ps1 does not parse ($($errors.Count) errors)"
    $failures++
}
$commands = @($testAst.FindAll({ param($node) $node -is [Management.Automation.Language.CommandAst] }, $true))
$sync = @($commands | Where-Object { $_.GetCommandName() -eq 'Sync-GpuDependencies' })
$ninja = @($commands | Where-Object { $_.GetCommandName() -eq 'ninja' })
if ($sync.Count -ne 1 -or $ninja.Count -eq 0 -or $sync[0].Extent.StartOffset -gt $ninja[0].Extent.StartOffset) {
    Write-Host 'FAIL: test.ps1 must call Sync-GpuDependencies once, before ninja'
    $failures++
}

$selectorTargets = @($commands | Where-Object { $_.GetCommandName() -eq 'ninja' } | ForEach-Object { $_.CommandElements } |
        Where-Object { $_ -is [Management.Automation.Language.VariableExpressionAst] -and $_.Splatted })
$expectedSelectors = 'bossBattleOnlineSuites', 'bossBattleTelemetrySuites', 'earlyStorySessionSuites', 'launcherRendererSuites', 'editorTranslationSuites', 'editorReleaseSuites', 'gamescopePacingSuites', 'touchscreenModeSuites', 'gameInstallBuildTargets', 'startupBootsBuildTargets', 'characterHighlightSuites', 'aspectRatioSuites'
foreach ($name in $expectedSelectors) {
    if (@($selectorTargets | Where-Object { $_.VariablePath.UserPath -eq $name }).Count -eq 0) {
        Write-Host "FAIL: a focused selector no longer hands `$$name to ninja; update this test"
        $failures++
    }
}
foreach ($target in $selectorTargets) {
    $name = $target.VariablePath.UserPath
    $assignments = @($testAst.FindAll({
                param($node)
                $node -is [Management.Automation.Language.AssignmentStatementAst] -and
                $node.Left -is [Management.Automation.Language.VariableExpressionAst] -and
                $node.Left.VariablePath.UserPath -eq $name
            }, $true))
    $isList = $assignments.Count -gt 0
    foreach ($assignment in $assignments) {
        $value = $assignment.Right.Expression
        $isList = $isList -and ($value -is [Management.Automation.Language.ArrayExpressionAst] -or $value -is [Management.Automation.Language.ArrayLiteralAst])
    }
    if (-not $isList) {
        Write-Host "FAIL: `$$name is splatted into ninja but is not a list, so PowerShell passes it one character at a time"
        $failures++
    }
}

$normalNinja = @($commands | Where-Object { $_.GetCommandName() -eq 'ninja' } |
        Where-Object { @($_.CommandElements | Where-Object { $_ -is [Management.Automation.Language.VariableExpressionAst] -and $_.Splatted }).Count -eq 0 })
$normalTargets = @($normalNinja | ForEach-Object { $_.CommandElements | Select-Object -Skip 1 } |
        Where-Object { $_ -is [Management.Automation.Language.StringConstantExpressionAst] -and $_.Value -like 'dcp-*' } | ForEach-Object { $_.Value })
if ($normalNinja.Count -ne 1 -or $normalTargets.Count -eq 0) {
    Write-Host 'FAIL: test.ps1 must have exactly one normal ninja target list'
    $failures++
}
foreach ($target in $normalTargets) {
    if ($target -notmatch '^dcp-[a-z0-9]+(-[a-z0-9]+)*-tests$' -or ($target -split '-tests').Count -gt 2 -or $target -match 'tests-?dcp') {
        Write-Host "FAIL: ninja target '$target' is not one test target; adjacent names were concatenated"
        $failures++
    }
}
if (@($normalTargets | Select-Object -Unique).Count -ne $normalTargets.Count) {
    Write-Host 'FAIL: the normal ninja target list repeats a target'
    $failures++
}
$stepExecutables = @($commands | Where-Object { $_.GetCommandName() -eq 'Test-Step' } | ForEach-Object {
        $positional = @($_.CommandElements | Select-Object -Skip 1 | Where-Object { $_ -is [Management.Automation.Language.StringConstantExpressionAst] })
        if ($positional.Count -ge 2 -and $positional[1].Value -cmatch '^dcp-[a-z0-9]+(-[a-z0-9]+)*-tests$') { $positional[1].Value }
    } | Select-Object -Unique)
foreach ($required in @('dcp-test-progress-tests', 'dcp-runtime-overlay-tests') + $stepExecutables) {
    if ($normalTargets -notcontains $required) {
        Write-Host "FAIL: the normal ninja target list lacks $required as its own target"
        $failures++
    }
}

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$cmakeText = @(Get-ChildItem -LiteralPath $repo -Recurse -Filter 'CMakeLists.txt' -File | Where-Object {
        $_.FullName -notmatch '\\third_party\\' -and $_.FullName -notmatch '\\(build|dist|android)\\' } |
        ForEach-Object { Get-Content -Raw -LiteralPath $_.FullName }) -join "`n"
foreach ($variable in 'CMAKE_C_IMPLICIT_INCLUDE_DIRECTORIES', 'CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES',
    'CMAKE_C_STANDARD_INCLUDE_DIRECTORIES', 'CMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES') {
    if ($cmakeText.Contains($variable)) {
        Write-Host "FAIL: project CMake passes $variable as an include path; Clang must own its standard-header order"
        $failures++
    }
}
foreach ($module in [regex]::Matches($cmakeText, 'pkg_check_modules\(\s*(\w+)\b[^)]*\bIMPORTED_TARGET\b')) {
    $target = "PkgConfig::$($module.Groups[1].Value)"
    $cleared = 'set_target_properties\(\s*' + [regex]::Escape($target) + '\s+PROPERTIES\s+INTERFACE_INCLUDE_DIRECTORIES\s+""\s*\)'
    if ($cmakeText -notmatch $cleared) {
        Write-Host "FAIL: $target keeps pkg-config's prefix include dir in the compile line; that leading -isystem hides libc++'s C headers"
        $failures++
    }
}

foreach ($helper in 'tools\_progress.ps1', 'tools\_test_history.ps1', 'tools\_test_runner.ps1', 'tests\progress_script_tests.ps1', 'tests\test_runner_tests.ps1') {
    $null = [Management.Automation.Language.Parser]::ParseFile((Join-Path $repo $helper), [ref]$tokens, [ref]$errors)
    if ($errors.Count -gt 0) {
        Write-Host "FAIL: $helper does not parse ($($errors.Count) errors)"
        $failures++
    }
}

# Full: which groups leave the main list, and that its clock and history cannot miss the build or land in the source tree.
$testText = Get-Content -Raw -LiteralPath $testScript
$laneSteps = @($commands | Where-Object { $_.GetCommandName() -eq 'Test-Step' -and $_.Extent.Text -match "-Lane '([a-z]+)'" } |
        ForEach-Object { if ($_.Extent.Text -match "-Key '([^']+)'") { $key = $Matches[1] } else { $key = '?' }; if ($_.Extent.Text -match "-Lane '([a-z]+)'") { "$($Matches[1]): $key" } })
$expectedLanes = 'headless: DCP-YE8YUH JP boot reaches title', 'headless: DCP-YE8YUH JP boot reaches title, Skip Intro off',
    'headless: headless boot JP 1.00 original archive', 'headless: headless boot JP 1.03 installed archive', 'headless: headless boot USA 1.00 control',
    'editor: dcp-save-editor-tests release', 'linux: Linux launcher syntax (WSL)', 'linux: Linux network tests (WSL)', 'linux: Linux gate (WSL)',
    'linux: Linux Save page tests (WSL)', 'linux: Linux appearance store tests (WSL)', 'linux: Linux appearance poses tests (WSL)',
    'linux: Linux native high refresh rate tests (WSL)', 'linux: Linux AI Companion Cooking tests (WSL)',
    'linux: Linux Character Highlight tests (WSL)', 'linux: Linux cooking tests (WSL)', 'linux: Linux aspect ratio tests (WSL)',
    'linux: Linux character integrity tests (WSL)', 'linux: Linux Vulkan compatibility tests (WSL)'
# One per focused list (LauncherLobby, DriverPage, default); only -Full runs lanes side by side.
$expectedLanes += @('linux: Linux launcher tests (WSL)') * 3
if ($testText -notmatch [regex]::Escape('$parallel = $Full -and -not $FullSequential')) {
    Write-Host 'FAIL: the lanes run side by side only under -Full'
    $failures++
}
if (@(Compare-Object $laneSteps $expectedLanes).Count) {
    Write-Host "FAIL: the groups that run beside the main list are: $($laneSteps -join '; '). A new one needs proof that it shares nothing writable"
    $failures++
}
foreach ($exe in 'dcp-net-tests', 'dcp-online-hle-tests', 'dcp-update-network-tests', 'dcp-frame-pacing-tests', 'dcp-present-tests', 'dcp-copy-pool-tests', 'dcp-thread-lifecycle-tests',
    'dcp-opengl-perf-tests', 'dcp-incident-upload-tests', 'dcp-fatal-stop-tests') {
    $steps = @($commands | Where-Object { $_.GetCommandName() -eq 'Test-Step' -and $_.Extent.Text.Contains("'$exe'") -and -not $_.Extent.Text.Contains('early-story-session') })
    if ($steps.Count -eq 0 -or @($steps | Where-Object { $_.Extent.Text -notmatch '-Timing\b' }).Count) {
        Write-Host "FAIL: $exe measures real time, so its Full step needs -Timing"
        $failures++
    }
}
$clockAt = $testText.IndexOf('$script:Clock = [Diagnostics.Stopwatch]::StartNew()')
if ($clockAt -lt 0 -or $clockAt -gt $testText.IndexOf("'_common.ps1'")) {
    Write-Host 'FAIL: the total time must start before anything else test.ps1 does'
    $failures++
}
if (-not $testText.Contains("'build\test-history\timings.json'")) {
    Write-Host 'FAIL: the timing history belongs in build\test-history, which Git ignores'
    $failures++
}

$buildSh = Get-Content -Raw -LiteralPath (Join-Path $repo 'tools\build.sh')
$gate = $buildSh.Substring($buildSh.IndexOf("((test)) && targets+=("))
$gateTargets = @([regex]::Matches($gate.Substring(0, $gate.IndexOf(')', $gate.IndexOf('targets+=('))), 'dcp-[a-z0-9-]+-tests') | ForEach-Object { $_.Value })
$gateRuns = @([regex]::Matches($gate, '(?m)^ +run_test .*"\$build_dir/bin/(dcp-[a-z0-9-]+-tests)"') | ForEach-Object { $_.Groups[1].Value })
foreach ($target in $gateTargets) {
    $count = @($gateRuns | Where-Object { $_ -eq $target }).Count
    $expected = if ($target -in 'dcp-save-editor-tests', 'dcp-incident-upload-tests') { 0 } else { 1 } # start_editor; needs a lobby
    if ($count -ne $expected) {
        Write-Host "FAIL: build.sh --test runs $target $count times instead of $expected"
        $failures++
    }
}
$start = $gate.IndexOf("`n    start_editor`n")
$wait = $gate.IndexOf("`n    wait_editor`n")
$verdict = $gate.IndexOf("`n    check_editor`n")
if ($start -lt 0 -or $wait -lt $start -or $verdict -lt $gate.LastIndexOf('    run_test ') -or $gateTargets.Count -lt 70) {
    Write-Host 'FAIL: build.sh --test must start the Character Editor groups, wait for them and fail after the last test when they failed'
    $failures++
}
$finish = $gate.IndexOf("`n    finish_tests`n")
if ($gate.IndexOf("`n    keep_going=1`n") -lt 0 -or $finish -lt $verdict -or -not $gate.Contains('bash "$root/tests/build_sh_tests.sh" "$root"')) {
    Write-Host 'FAIL: build.sh --test must keep going after a failing group, run its function tests, and fail with the summary only after the last group'
    $failures++
}
# ub-run refuses a second dcp/test build, so every step that enters it names the one resource the runner hands out.
$linuxResources = @(& {
        function Get-LinuxTarget { [pscustomobject]@{ Distro = 'UbuntuBuild'; Root = '/repo'; Skip = '' } }
        $FullSequential = $StrictRegional = $Full = $false
        $script:LinuxLobbyUrl = ''
        foreach ($part in "(?m)^\`$script:LinuxTestBuild = .+$", '(?ms)^function Get-LinuxScriptCommand\(.+?^}', '(?ms)^function Get-LinuxBuildCommand\(.+?^}') {
            . ([scriptblock]::Create([regex]::Match($testText, $part).Value))
        }
        foreach ($command in (Get-LinuxScriptCommand 'x.sh'), (Get-LinuxScriptCommand 'y.sh' @('--z')), (Get-LinuxBuildCommand '--test-only')) { "$($command.File) $($command.Resource)" }
    })
if ($linuxResources.Count -ne 3 -or @($linuxResources | Select-Object -Unique).Count -ne 1 -or $linuxResources[0] -notlike 'wsl.exe *dcp/test*') {
    Write-Host "FAIL: the Linux steps do not share one resource: $($linuxResources -join '; ')"
    $failures++
}
$ownLinux = @(Get-ChildItem -LiteralPath (Join-Path $repo 'tests') -Filter '*.ps1' -Recurse | Where-Object {
        (Get-Content -Raw -LiteralPath $_.FullName) -match 'wsl\.exe[^\n]*(tools/build|test-linux-)' -and $_.Name -ne 'build_script_tests.ps1' } | ForEach-Object { $_.Name })
if ($ownLinux.Count) {
    Write-Host "FAIL: $($ownLinux -join ', ') starts a Linux build of its own; give it a step with Get-LinuxScriptCommand"
    $failures++
}
$linuxLauncher = Get-Content -Raw -LiteralPath (Join-Path $repo 'tools\test-linux-launcher.sh')
if (-not $linuxLauncher.Contains('((jobs > 4)) && jobs=4')) {
    Write-Host 'FAIL: tools/test-linux-launcher.sh must not compile on more than four processors at once'
    $failures++
}
$stopEditor = $buildSh.Substring($buildSh.IndexOf('stop_editor() {'))
$stopEditor = $stopEditor.Substring(0, $stopEditor.IndexOf("`n}`n"))
if (-not $stopEditor.Contains('kill -- "-$editor_pid"') -or -not $stopEditor.Contains('Character Editor release groups: stopped unfinished')) {
    Write-Host 'FAIL: build.sh must say why the Character Editor groups are missing when an earlier test ends the run'
    $failures++
}
foreach ($target in 'dcp-net-tests', 'dcp-update-network-tests', 'dcp-online-hle-tests', 'dcp-frame-pacing-tests', 'dcp-present-tests', 'dcp-copy-pool-tests', 'dcp-thread-lifecycle-tests',
    'dcp-opengl-perf-tests', 'dcp-sigpipe-tests', 'dcp-fatal-stop-tests') {
    if ($gate.IndexOf("bin/$target`"") -lt $wait) {
        Write-Host "FAIL: build.sh --test runs $target, which measures real time, beside the Character Editor groups"
        $failures++
    }
}

# The Character Editor verdict's classification of Helmet/Horns coverage, taken from tools\test.ps1 itself.
$scriptAst = [System.Management.Automation.Language.Parser]::ParseFile($testScript, [ref]$null, [ref]$null)
foreach ($name in 'Read-EditorRun', 'Get-EditorProblems', 'Get-EditorParity') {
    $definition = $scriptAst.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name }, $true)
    if ($definition) { Invoke-Expression $definition.Extent.Text } else { Write-Host "FAIL: tools\test.ps1 has no $name"; $failures++ }
}
$coverageChecks = 0
$groupsAssignment = $scriptAst.Find({ param($node) $node -is [System.Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -eq '$requiredEditorGroups' }, $true)
if ($groupsAssignment -and (Get-Command Read-EditorRun -ErrorAction SilentlyContinue)) {
    Invoke-Expression $groupsAssignment.Extent.Text
    $StrictRegional = $false
    $hornBuilds = 'CUSA10454 1.00 USA', 'CUSA10454 1.01 USA', 'CUSA07001 1.00 Japan', 'CUSA07001 1.02 Japan', 'CUSA07001 1.03 Japan',
        'CUSA10209 1.00 Asia/Hong Kong', 'CUSA10209 1.02 Asia/Hong Kong', 'CUSA10487 1.03 Europe'
    function New-EditorLines([string[]]$Unavailable = @(), [string[]]$Without = @()) {
        $lines = @($requiredEditorGroups | ForEach-Object { "GROUP|$_|PASS|checks=1|ms=1" })
        $lines += 'APPEARANCE_TRANSLATION|t|v|en|mode|real|PASS', 'EDITOR_SAVE|a|b|real|PASS'
        foreach ($build in $hornBuilds | Where-Object { $_ -notin $Without }) {
            $lines += if ($build -in $Unavailable) { "HORNS_COVERAGE|$build|REAL DATA UNAVAILABLE|DRACRO_X.CPK+DRACRO.CPK" } else { "HORNS_COVERAGE|$build|REAL|DRACRO_X.CPK+DRACRO.CPK" }
        }
        $lines
    }
    $optional = 'CUSA10209 1.02 Asia/Hong Kong', 'CUSA10487 1.03 Europe'
    $run = Read-EditorRun (New-EditorLines $optional)
    $checks = @(
        @{ Ok = ($run.Horns.Count -eq 8 -and $run.Horns['CUSA10209 1.02 Asia/Hong Kong'].State -eq 'REAL DATA UNAVAILABLE'); What = 'the coverage rows are read with their state' },
        @{ Ok = (@(Get-EditorProblems $run).Count -eq 0); What = 'optional regional builds without real files are not a problem' },
        @{ Ok = (@(Get-EditorProblems (Read-EditorRun (New-EditorLines @('CUSA10454 1.00 USA')))) -like '*reference build*').Count -eq 1; What = 'the reference build without real files is a problem' },
        @{ Ok = (@(Get-EditorProblems (Read-EditorRun (New-EditorLines $optional @('CUSA10487 1.03 Europe')))) -like 'HORNS_COVERAGE lists 7*').Count -eq 1; What = 'a missing build row is a problem' },
        @{ Ok = (@(Get-EditorProblems (Read-EditorRun (New-EditorLines $optional @() | Where-Object { $_ -notlike 'GROUP|editor-real-parts|*' }))) -like '*editor-real-parts missing*').Count -eq 1; What = 'a missing group stays a failure' },
        @{ Ok = (@(Get-EditorParity $run (Read-EditorRun (New-EditorLines $optional))).Count -eq 0); What = 'equal coverage on both platforms is parity' },
        @{ Ok = (@(Get-EditorParity $run (Read-EditorRun (New-EditorLines @('CUSA10209 1.00 Asia/Hong Kong') + $optional))) -like 'Helmet/Horns coverage*').Count -ge 1; What = 'different coverage between platforms is reported' }
    )
    $StrictRegional = $true
    $checks += @{ Ok = (@(Get-EditorProblems $run) -like 'strict regional validation*').Count -eq 2; What = 'strict regional validation fails every unavailable build' }
    $StrictRegional = $false
    $coverageChecks = $checks.Count
    foreach ($check in $checks) {
        if (-not $check.Ok) { Write-Host "FAIL: $($check.What)"; $failures++ }
    }
}
$saveEditorSource = Get-Content -Raw -LiteralPath (Join-Path $repo 'tests\save_editor_tests.cpp')
if (-not ($saveEditorSource.Contains('DCP_STRICT_REGIONAL') -and $testText.Contains('$env:DCP_STRICT_REGIONAL') -and $testText.Contains('DCP_STRICT_REGIONAL=1 '))) {
    Write-Host 'FAIL: the strict regional option must reach the editor suite on Windows and, through WSL, on Linux'
    $failures++
}

if ($failures -gt 0) {
    exit 1
}
Write-Host "Helmet/Horns coverage classification: $coverageChecks check(s) from tools\test.ps1; build.ps1 waits for every loader run ($(@($calls).Count) call-operator run(s) checked); test.ps1 refreshes its dependencies first and gives ninja every focused selector's targets as a list ($(@($selectorTargets).Count) checked)"
