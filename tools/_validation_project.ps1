# The Android and whole-project validation runs of tools\test.ps1 -AndroidAll and -All. Dot-sourced after _common.ps1 and
# _validation.ps1. Nothing is copied to a device, installed or started.

. (Join-Path $PSScriptRoot '_android_package.ps1')
. (Join-Path $PSScriptRoot '_android_signing.ps1')
. (Join-Path $PSScriptRoot '_android_logs.ps1')
. (Join-Path $PSScriptRoot '_android_device.ps1')

$script:AndroidApplicationId = 'io.github.dragonscrownpropc'
$script:AndroidReleaseVariant = 'arm64-v8a-release'
$script:ToolTimeoutSeconds = 120

function Get-AndroidBuildConfigurations {
    @(
        @{ Name = 'ARM64 Debug'; Arguments = @(); LogName = 'android-arm64-debug.log'; Variant = 'arm64-v8a-debug' }
        @{ Name = 'ARM64 Debug + FEX'; Arguments = @('-Fex'); LogName = 'android-arm64-fex.log'; Variant = 'arm64-v8a-debug' }
        @{ Name = 'ARM64 Debug + FEX + GPU'; Arguments = @('-Fex', '-Gpu'); LogName = 'android-arm64-fex-gpu.log'; Variant = 'arm64-v8a-debug' }
        @{ Name = 'x86_64 Debug'; Arguments = @('-Abi', 'x86_64'); LogName = 'android-x86_64-debug.log'; Variant = 'x86_64-debug' }
        @{ Name = 'ARM64 Release + FEX + GPU signed'; Arguments = @('-Configuration', 'Release', '-Fex', '-Gpu', '-RequireSigned', '-NoDist')
           LogName = 'android-arm64-release.log'; Variant = $script:AndroidReleaseVariant }
    )
}

function Get-AndroidConfigurationText([string[]]$Arguments) {
    $configuration = if ($Arguments -contains 'Release') { 'Release' } else { 'Debug' }
    $abi = if ($Arguments -contains 'x86_64') { 'x86_64' } else { 'arm64-v8a' }
    return "Configuration $configuration | ABI $abi | FEX $(if ($Arguments -contains '-Fex') { 'on' } else { 'off' }) | GPU $(if ($Arguments -contains '-Gpu') { 'on' } else { 'off' })"
}

# The APK a build that just passed must have written: from this build, matching its own record.
function Test-AndroidBuildOutput([string]$ApkDir, [string]$Variant, [DateTime]$NotBefore) {
    $apk = Join-Path $ApkDir "dragons-crown-pro-pc-android-$Variant.apk"
    $recordPath = $apk -replace '\.apk$', '.build.txt'
    $result = @{ Error = ''; Info = @() }
    if (-not (Test-Path -LiteralPath $apk -PathType Leaf)) { $result.Error = "the build left no APK at $apk"; return $result }
    if (-not (Test-Path -LiteralPath $recordPath -PathType Leaf)) { $result.Error = "$recordPath is missing: the APK was not validated"; return $result }
    $record = Read-BuildRecord ([IO.File]::ReadAllText($recordPath))
    $sha256 = Get-FileSha256 $apk
    if ($sha256 -ne $record['sha256']) { $result.Error = 'the APK does not have the SHA-256 of its build record'; return $result }
    $built = Get-FingerprintTime "$($record['fingerprint'])"
    $started = $NotBefore.ToUniversalTime()
    if ($null -eq $built -or $built -lt $started.AddTicks(-($started.Ticks % [TimeSpan]::TicksPerSecond))) {
        $result.Error = "the APK is from an earlier build ($($record['fingerprint'])), not from this one"
        return $result
    }
    $result.Info = @("Build $($record['fingerprint'])", "APK $apk", "SHA-256 $sha256")
    return $result
}

function Invoke-AndroidBuildStep([hashtable]$Context, [hashtable]$Configuration) {
    $command = & $Context.Command 'android-build' $Configuration.Arguments
    $variant = $Configuration.Variant
    $apkDir = $Context.ApkDir
    $text = Get-AndroidConfigurationText $Configuration.Arguments
    $notBefore = [DateTime]::UtcNow
    $judge = {
        param($step, $status)
        $step.Info.Insert(0, $text)
        if ($status -ne 'passed') { return }
        $output = Test-AndroidBuildOutput $apkDir $variant $notBefore
        if ($output.Error) { return @{ Status = 'failed'; Detail = $output.Error } }
        return @{ Info = $output.Info }
    }
    return Invoke-ValidationStep $Configuration.Name 'ANDROID' $command.File $command.Arguments 14400 $Configuration.LogName $judge
}

# Every check of a signed release APK before it could leave this computer; nothing is copied.
function Test-AndroidReleaseApk([string]$Root, [string]$Apk, [DateTime]$NotBefore) {
    $java = Get-Java
    if (-not $java) { return @{ Error = 'a JDK 17 or newer is needed'; Info = @() } }
    $sdk = Get-AndroidSdk
    if (-not $sdk) { return @{ Error = 'no Android SDK is installed'; Info = @() } }
    $verifiers = New-ApkVerifiers $java (Join-Path $sdk "build-tools\$(Get-GradleProperty 'dcp.buildToolsVersion')") $script:ToolTimeoutSeconds
    $pin = Read-ReleaseCertificatePin (Join-Path $Root 'android\release-certificate.txt')
    $checked = Test-DeviceApk $Apk $script:AndroidApplicationId 'arm64-v8a' $pin $verifiers.Signer $verifiers.Badging $NotBefore
    if ($checked.Error) { return @{ Error = $checked.Error; Info = @() } }
    return @{ Error = ''; Info = @("Signed by the pinned certificate, $script:AndroidApplicationId $($checked.Version)", "Build $($checked.Fingerprint)", "SHA-256 $($checked.Sha256)") }
}

function Get-ProjectStepCommand([hashtable]$Context, [string]$Id, [string[]]$Arguments) {
    $scripts = @{ 'android-build' = 'build-android.ps1'; 'windows-build' = 'build.ps1'; 'tests' = 'test.ps1' }
    $extra = @($Arguments | Where-Object { $_ })
    if ($Id -eq 'tests') { $extra += @(if ($Context.StrictRegional) { '-StrictRegional' }) + @(if ($Context.SkipLinux) { '-SkipLinux' }) }
    return @{ File = (Get-Process -Id $PID).Path
              Arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $Context.Root "tools\$($scripts[$Id])")) + $extra }
}

# The scriptblocks run below the functions that receive $Context, and read it from there. Command(id, arguments) gives a
# step's File and Arguments; Signing returns Error and Sources; FinalCheck(apk, notBefore) returns Error and Info;
# LinuxDistro a distribution name and repository path, or $null.
function New-ProjectValidationContext([string]$Root, [bool]$StrictRegional, [bool]$SkipLinux) {
    return @{
        Root = $Root; StrictRegional = $StrictRegional; SkipLinux = $SkipLinux; ApkDir = (Join-Path $Root 'build\android\apk'); ValidationRoot = ''
        Command     = { param($id, $arguments) Get-ProjectStepCommand $Context $id $arguments }
        Signing     = { Test-ReleaseSigning $Context.Root (Get-Java) }
        FinalCheck  = { param($apk, $notBefore) Test-AndroidReleaseApk $Context.Root $apk $notBefore }
        LinuxDistro = {
            $distro = Find-LinuxDistro
            if (-not $distro) { return $null }
            return @{ Name = $distro; Root = (& wsl.exe -d $distro --exec wslpath -u $Context.Root | Select-Object -First 1).Trim() }
        }
    }
}

# tools\build-android.ps1 run by hand: one build, checked against the APK it must have written.
function Invoke-CompactAndroidBuild([string]$Script, $Bound, [string]$Root = '') {
    $arguments = @(ConvertTo-ScriptArguments $Bound)
    $configuration = if ($arguments -contains 'Release') { 'Release' } else { 'Debug' }
    $abi = if ($arguments -contains 'x86_64') { 'x86_64' } else { 'arm64-v8a' }
    $text = Get-AndroidConfigurationText $arguments
    $apkDir = Join-Path (Split-Path (Split-Path $Script -Parent) -Parent) 'build\android\apk'
    $variant = "$abi-$($configuration.ToLowerInvariant())"
    $notBefore = [DateTime]::UtcNow
    $judge = {
        param($step, $status)
        $step.Info.Insert(0, $text)
        if ($status -ne 'passed') { return }
        # An unsigned release build has its own APK name and is not an error of the build.
        if ($configuration -eq 'Release' -and -not (Test-Path -LiteralPath (Join-Path $apkDir "dragons-crown-pro-pc-android-$variant.apk"))) {
            return @{ Detail = 'built an unsigned release APK: it cannot be installed' }
        }
        $output = Test-AndroidBuildOutput $apkDir $variant $notBefore
        if ($output.Error) { return @{ Status = 'failed'; Detail = $output.Error } }
        return @{ Info = $output.Info }
    }
    $name = "Android $abi $configuration$(if ($arguments -contains '-Fex') { ' + FEX' })$(if ($arguments -contains '-Gpu') { ' + GPU' })"
    $log = "android-$($abi -replace 'arm64-v8a', 'arm64')-$($configuration.ToLowerInvariant()).log"
    return Invoke-CompactScript $Script $Bound "Android build ($text)" $name 'ANDROID' $log $false $false $judge $Root
}

function Invoke-LinuxBuildStep([hashtable]$Context) {
    $name = 'Linux build (WSL)'
    if ($Context.SkipLinux) { Add-ValidationSkip $name 'LINUX' 'skipped' 'skipped with -SkipLinux' 'linux-build.log'; return }
    $linux = & $Context.LinuxDistro
    if (-not $linux) { Add-ValidationSkip $name 'LINUX' 'blocked' 'the WSL distribution UbuntuBuild is not registered' 'linux-build.log'; return }
    $null = Invoke-ValidationStep $name 'LINUX' 'wsl.exe' @('-d', $linux.Name, '--exec', 'bash', '-c',
        "cd '$($linux.Root)' && DCP_VALIDATION_CHILD=1 bash tools/build.sh 2>&1") 7200 'linux-build.log'
}

# Asked before anything is built: only the maintainer can supply the key, and the answer takes a second.
function Invoke-SigningStep([hashtable]$Context) {
    return Invoke-ValidationBlock 'Release signing' 'ANDROID' {
        $checked = & $Context.Signing
        if ($checked.Error) { throw $checked.Error }
        "release signing configured ($($checked.Sources)); the keystore holds the pinned certificate"
    } 'android-signing.log'
}

function Invoke-AndroidSteps([hashtable]$Context, [bool]$WithTests, $Signing) {
    $command = & $Context.Command 'android-build' @('-Fex', '-Gpu', '-Check')
    # -Check also reports components the build installs itself; only what it cannot install blocks the builds.
    $judge = {
        param($step, $status)
        if ($status -ne 'failed') { return }
        $text = Read-ValidationText $step.Log
        if ($text -notmatch 'does not install|(?m)^error:') { return @{ Status = 'passed'; Detail = 'missing components are installed by the builds' } }
    }
    $prerequisites = Invoke-ValidationStep 'Android prerequisites' 'ANDROID' $command.File $command.Arguments 900 'android-prerequisites.log' $judge

    if ($WithTests) {
        $command = & $Context.Command 'tests' @('-AndroidTests')
        $null = Invoke-ValidationStep 'Android tests' 'ANDROID' $command.File $command.Arguments 7200 'android-tests.log'
    }

    $configurations = @(Get-AndroidBuildConfigurations)
    $release = $configurations[-1]
    $blocked = if ($prerequisites.Status -ne 'passed') { 'the Android prerequisites are missing (see android-prerequisites.log)' } else { '' }
    foreach ($configuration in $configurations[0..($configurations.Count - 2)]) {
        if ($blocked) { Add-ValidationSkip $configuration.Name 'ANDROID' 'blocked' $blocked $configuration.LogName }
        else { $null = Invoke-AndroidBuildStep $Context $configuration }
    }

    $releaseStarted = [DateTime]::UtcNow
    $built = $null
    if ($blocked) { Add-ValidationSkip $release.Name 'ANDROID' 'blocked' $blocked $release.LogName }
    elseif ($Signing.Status -ne 'passed') { Add-ValidationSkip $release.Name 'ANDROID' 'blocked' "release signing: $($Signing.Detail)" $release.LogName }
    else { $built = Invoke-AndroidBuildStep $Context $release }

    $final = 'Final APK validation'
    if (-not $built -or $built.Status -ne 'passed') {
        Add-ValidationSkip $final 'ANDROID' 'blocked' 'there is no release APK from this run' 'android-apk-validation.log'
        return
    }
    $apk = Join-Path $Context.ApkDir "dragons-crown-pro-pc-android-$($release.Variant).apk"
    $null = Invoke-ValidationBlock $final 'ANDROID' {
        param($step)
        $checked = & $Context.FinalCheck $apk $releaseStarted
        if ($checked.Error) { throw $checked.Error }
        foreach ($line in $checked.Info) { $step.Info.Add($line); $line }
    } 'android-apk-validation.log'
}

function Get-ProjectValidationPlan([bool]$All) {
    $names = @(Get-AndroidBuildConfigurations | ForEach-Object { $_.Name })
    $android = @('Android prerequisites') + @(if (-not $All) { 'Android tests' }) + $names[0..($names.Count - 2)] +
        @($names[-1], 'Final APK validation')
    if (-not $All) { return @('Release signing') + $android }
    return @('Release signing', 'Windows build', 'Linux build (WSL)', 'Full tests (Windows and Linux)') + $android
}

# The validation infrastructure's own suites, each as a captured step of a run: the nesting -AndroidAll gives them.
function Invoke-ValidationReportTests([hashtable]$Context, [bool]$ShowVerbose) {
    $shells = [ordered]@{ "validation report tests (PowerShell $($PSVersionTable.PSVersion.Major))" = (Get-Process -Id $PID).Path }
    $legacy = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if ($PSVersionTable.PSVersion.Major -ge 6 -and (Test-Path -LiteralPath $legacy)) { $shells['validation report tests (Windows PowerShell 5.1)'] = $legacy }
    $linuxName = 'validation report tests (Linux, WSL)'
    Start-Validation 'Validation report tests' 'test.ps1 -ValidationReport' (@($shells.Keys) + $linuxName) $ShowVerbose $Context.ValidationRoot
    try {
        $suite = Join-Path $Context.Root 'tests\validation_tests.ps1'
        foreach ($name in $shells.Keys) {
            $null = Invoke-ValidationStep $name 'WINDOWS' $shells[$name] @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $suite) 600
        }
        $linux = if ($Context.SkipLinux) { $null } else { & $Context.LinuxDistro }
        if (-not $linux) { Add-ValidationSkip $linuxName 'LINUX' 'skipped' 'the WSL distribution UbuntuBuild is not registered, or -SkipLinux' }
        else {
            $null = Invoke-ValidationStep $linuxName 'LINUX' 'wsl.exe' @('-d', $linux.Name, '--exec', 'bash', '-c',
                "cd '$($linux.Root)' && bash tests/validation_sh_tests.sh . 2>&1") 300
        }
        return (Complete-Validation)
    } finally {
        if (-not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
    }
}

# Returns the run's exit code.
function Invoke-ProjectValidation([hashtable]$Context, [bool]$All, [bool]$ShowVerbose) {
    $name = if ($All) { '-All' } else { '-AndroidAll' }
    $command = "test.ps1 $name$(if ($Context.SkipLinux) { ' -SkipLinux' })"
    Start-Validation $(if ($All) { 'Full validation' } else { 'Android validation' }) $command (Get-ProjectValidationPlan $All) $ShowVerbose $Context.ValidationRoot
    try {
        $signing = Invoke-SigningStep $Context
        if ($All) {
            $build = & $Context.Command 'windows-build' @()
            $null = Invoke-ValidationStep 'Windows build' 'WINDOWS' $build.File $build.Arguments 14400 'windows-build.log' $null $true
            Invoke-LinuxBuildStep $Context
            $tests = & $Context.Command 'tests' @('-Full')
            $null = Invoke-ValidationStep 'Full tests (Windows and Linux)' 'WINDOWS' $tests.File $tests.Arguments 28800 'full-tests.log' ${function:Get-IncompleteVerdict}
        }
        Invoke-AndroidSteps $Context (-not $All) $signing
        return (Complete-Validation)
    } finally {
        if (-not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
    }
}
