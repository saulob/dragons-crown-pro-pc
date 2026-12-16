<#
.SYNOPSIS
  Builds the experimental Android package (android\, libdcp_android.so + development launcher) with Gradle and the NDK.
.DESCRIPTION
  Incremental: Gradle and CMake reuse what is current. Everything is discovered or read from android\gradle.properties:
  the Android SDK (ANDROID_HOME, ANDROID_SDK_ROOT or %LOCALAPPDATA%\Android\Sdk), its SDK Manager, a JDK 17 or newer and
  Gradle 8.9 (a cached wrapper distribution or PATH). Missing Android SDK components (NDK, CMake, platform, build-tools,
  platform-tools) are installed with the SDK Manager during a build, only what is missing, without administrator rights;
  the SDK licenses are shown by sdkmanager and accepted only by you, at its prompt. -Check installs nothing. No
  environment setting is changed.
  The APK is copied to build\android\apk\dragons-crown-pro-pc-android-<abi>-<debug|release|release-unsigned>.apk, and its
  16 KiB alignment (zip entries and ELF segments) and the machine of every packaged library are verified. Each build
  gets a fingerprint (UTC time, commit, +local for local changes) that the Java code and libdcp_android.so both carry and
  that the APK must contain; the previous APK is removed before Gradle runs and the new one gets the final name only
  after validation, next to a .build.txt with the fingerprint and the APK's SHA-256.
  arm64-v8a builds use build\android\gradle and build\android\cxx; x86_64 builds use build\android\gradle-x86_64 and
  build\android\cxx-x86_64, so switching ABIs never rebuilds the other one.
  OpenSSL's libcrypto (launcher\crypto_openssl.cpp, the Linux backend) and libssl (TLS for online play, as on Linux) are
  fetched at the pinned release and built once per ABI into build\android\openssl by tools\build-openssl-android.sh in an MSYS2 login shell; a build installs whichever
  of its packages (shell utilities, perl, make) is missing with MSYS2's pacman.
  Each run writes one log, build\logs\build\build_NNN.log, shared with tools\build.ps1's numbering.
  Nothing reaches a device: for a test on one, run tools\build-android-device.ps1.
.PARAMETER Configuration
  Debug: application ID io.github.dragonscrownpropc.dev, signed with the SDK's local debug keystore, never published.
  Release: application ID io.github.dragonscrownpropc. It is signed only when the four dcpRelease* Gradle properties
  name the release keystore from outside the repository (docs\ANDROID_BUILD.md); otherwise it stays unsigned. Only an
  arm64-v8a -Fex -Gpu Release signed by the certificate pinned in android\release-certificate.txt is copied to
  dist\DragonsCrownProPC-v<version>-android-arm64.apk (with its .sha256); nothing is published.
.PARAMETER Abi
  arm64-v8a (the target) or x86_64 (development package for x86-64 Android systems such as BlueStacks or the Android
  Emulator: the native x86-64 guest backend, never FEXCore; application ID io.github.dragonscrownpropc.dev.x86_64, so
  it installs beside the ARM64 package).
.PARAMETER Fex
  arm64-v8a only: fetches FEX at the pinned commit with android\fex\patches into build\android\fex and builds FEXCore
  for the package. Without it the package reports that FEXCore is not built in.
.PARAMETER Gpu
  arm64-v8a only: builds the desktop video core (gpu\) for Android and links it into libdcp_android.so. Fetches the
  pinned sources of gpu\deps.txt and stages header-only dependencies and glslang from the MSYS2 CLANG64 toolchain.
  Also builds libadrenotools and bundles the Vulkan drivers of android\drivers\*.txt, downloaded once into cache\deps
  and verified against their pinned SHA-256.
.PARAMETER Clean
  Deletes the selected ABI's Gradle and CMake output first (the FEX checkout and build are kept).
.PARAMETER Check
  Only reports the prerequisites.
.PARAMETER RequireSigned
  arm64-v8a Release only: fails before compiling unless the four signing properties are set, the keystore exists and
  its certificate is the pinned one, and fails afterwards unless apksigner verifies that certificate on the APK.
.PARAMETER NoDist
  Leaves dist\ untouched: no public APK is written or removed.
.EXAMPLE
  .\tools\build-android.ps1 -Check
  .\tools\build-android.ps1
  .\tools\build-android.ps1 -Fex
  .\tools\build-android.ps1 -Fex -Gpu
  .\tools\build-android.ps1 -Abi x86_64
  .\tools\build-android.ps1 -Configuration Release -Fex -Gpu -RequireSigned -NoDist
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [ValidateSet('arm64-v8a', 'x86_64')][string]$Abi = 'arm64-v8a',
    [switch]$Fex,
    [switch]$Gpu,
    [switch]$Clean,
    [switch]$Check,
    [switch]$RequireSigned,
    [switch]$NoDist
)

. (Join-Path $PSScriptRoot '_common.ps1')
. (Join-Path $PSScriptRoot '_android_package.ps1')
. (Join-Path $PSScriptRoot '_android_signing.ps1')

$showVerbose = [bool]($PSBoundParameters.ContainsKey('Verbose') -and $PSBoundParameters['Verbose'])
$VerbosePreference = 'SilentlyContinue'
# sdkmanager's license prompts need the console, which a captured build does not have.
$sdk = Get-AndroidSdk
$licensePrompt = $sdk -and -not [Console]::IsInputRedirected -and -not (Test-Path -LiteralPath (Join-Path $sdk 'licenses\android-sdk-license'))
if (-not ($env:DCP_VALIDATION_CHILD -or $env:CI -or $showVerbose -or $Check -or $licensePrompt)) {
    . (Join-Path $PSScriptRoot '_validation.ps1')
    . (Join-Path $PSScriptRoot '_validation_project.ps1')
    exit (Invoke-CompactAndroidBuild $PSCommandPath $PSBoundParameters)
}
if (-not ($env:DCP_BUILD_GUARD -or $Check)) { Invoke-GuardedBuild $PSCommandPath $PSBoundParameters; exit $LASTEXITCODE }

if ($RequireSigned -and ($Configuration -ne 'Release' -or $Abi -ne 'arm64-v8a')) {
    Stop-Tool '-RequireSigned applies to -Configuration Release, arm64-v8a'
}

$NdkVersion = Get-GradleProperty 'dcp.ndkVersion'
$CmakeVersion = Get-GradleProperty 'dcp.cmakeVersion'
$Platform = "android-$(Get-GradleProperty 'dcp.compileSdk')"
$BuildTools = Get-GradleProperty 'dcp.buildToolsVersion'
$GradleVersion = '8.9'
$FexCommit = $script:FexCommit
$FexSubmodules = @('External/fmt', 'External/xxhash', 'External/range-v3', 'External/unordered_dense', 'External/rpmalloc',
    'External/jemalloc_glibc', 'External/vixl', 'External/zydis', 'Source/Common/cpp-optparse')
$FexApi = 30
$FexTuneArch = 'armv8-a'
$FexDataDirectory = '/nonexistent/fex-emu'
$AdrenotoolsCommit = '8fae8ce254dfc1344527e05301e43f37dea2df80'
$LinkernsbypassCommit = 'aa3975893d83ef1bc84c321ec60c65fbf1287887'
$OpensslVersion = '3.5.7'
$OpensslTag = "openssl-$OpensslVersion"
$OpensslCommit = '8cf17aaeb4599f8af87fefd810b5b5fee90fe69e'
$OpensslApi = 30
$Workers = 4

$root = $script:RepoRoot
$androidOut = Join-Path $root 'build\android'
$fexRoot = Join-Path $androidOut 'fex'
$fexSrc = Join-Path $fexRoot 'src'
$adrenotoolsRoot = Join-Path $androidOut 'adrenotools'
$adrenotoolsSrc = Join-Path $adrenotoolsRoot 'src'
$opensslRoot = Join-Path $androidOut 'openssl'
$withAdrenotools = $Gpu -and $Abi -eq 'arm64-v8a'
$abiSuffix = if ($Abi -eq 'arm64-v8a') { '' } else { "-$Abi" }
$gradleOut = Join-Path $androidOut "gradle$abiSuffix"
$cxxOut = Join-Path $androidOut "cxx$abiSuffix"
$applicationId = if ($Abi -eq 'x86_64') { 'io.github.dragonscrownpropc.dev.x86_64' }
    elseif ($Configuration -eq 'Debug') { 'io.github.dragonscrownpropc.dev' } else { 'io.github.dragonscrownpropc' }
$elfMachine = @{ 'arm64-v8a' = 'AArch64'; 'x86_64' = 'Advanced Micro Devices X86-64' }[$Abi]

function Get-SdkManager([string]$Sdk) {
    $candidates = @()
    if ($Sdk) {
        $candidates += Join-Path $Sdk 'cmdline-tools\latest\bin\sdkmanager.bat'
        $versions = Join-Path $Sdk 'cmdline-tools'
        if (Test-Path -LiteralPath $versions) {
            $candidates += @(Get-ChildItem -LiteralPath $versions -Directory | Sort-Object Name -Descending |
                ForEach-Object { Join-Path $_.FullName 'bin\sdkmanager.bat' })
        }
        $candidates += Join-Path $Sdk 'tools\bin\sdkmanager.bat'
    }
    $onPath = Get-Command sdkmanager.bat -ErrorAction SilentlyContinue
    if ($onPath) { $candidates += $onPath.Source }
    foreach ($candidate in $candidates) { if (Test-Path -LiteralPath $candidate) { return $candidate } }
    return $null
}

function Get-SdkPackages([string]$Sdk) {
    @(
        @{ Name = "NDK $NdkVersion"; Package = "ndk;$NdkVersion"; Path = (Join-Path $Sdk "ndk\$NdkVersion") },
        @{ Name = "CMake $CmakeVersion"; Package = "cmake;$CmakeVersion"; Path = (Join-Path $Sdk "cmake\$CmakeVersion\bin\cmake.exe") },
        @{ Name = "platform $Platform"; Package = "platforms;$Platform"; Path = (Join-Path $Sdk "platforms\$Platform") },
        @{ Name = "build-tools $BuildTools"; Package = "build-tools;$BuildTools"; Path = (Join-Path $Sdk "build-tools\$BuildTools") },
        @{ Name = 'platform-tools (adb)'; Package = 'platform-tools'; Path = (Join-Path $Sdk 'platform-tools\adb.exe') })
}

function Get-Gradle {
    $onPath = Get-Command gradle -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    $dists = Join-Path $env:USERPROFILE ".gradle\wrapper\dists\gradle-$GradleVersion-bin"
    if (Test-Path -LiteralPath $dists) {
        foreach ($dir in @(Get-ChildItem -LiteralPath $dists -Directory)) {
            $bat = Join-Path $dir.FullName "gradle-$GradleVersion\bin\gradle.bat"
            if (Test-Path -LiteralPath $bat) { return $bat }
        }
    }
    return $null
}

function Invoke-Captured([string]$Exe, [string[]]$Arguments) {
    $ErrorActionPreference = 'Continue'
    $lines = New-Object System.Collections.Generic.List[string]
    $reported = -1
    & $Exe @Arguments 2>&1 | ForEach-Object {
        $line = "$_".TrimEnd()
        if (-not $line) { return }
        $lines.Add($line)
        if ($line -match '^\[[= ]*\]\s+(\d+)%') {
            $percent = [int]$Matches[1]
            if ($percent -lt $reported) { $reported = -1 }
            if ($percent -lt $reported + 10 -and $percent -ne 100) { return }
            $reported = $percent
        }
        Write-Host $line
    }
    return @{ Code = $LASTEXITCODE; Output = $lines.ToArray() }
}

function Request-SdkLicenses([string]$SdkManager, [string]$Sdk) {
    if ([Console]::IsInputRedirected) {
        Stop-Tool "the Android SDK licenses are not accepted and this session cannot ask you. Run once in a terminal: & '$SdkManager' --sdk_root='$Sdk' --licenses"
    }
    Write-Warn 'the Android SDK licenses are not accepted yet: sdkmanager shows them next; answer each prompt yourself (nothing is accepted for you)'
    $ErrorActionPreference = 'Continue'
    & $SdkManager "--sdk_root=$Sdk" '--licenses'
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $Sdk 'licenses\android-sdk-license'))) {
        Stop-Tool 'the Android SDK licenses were not accepted; the missing components cannot be installed without them'
    }
}

function Install-SdkPackages([string]$SdkManager, [string]$Sdk, [object[]]$Packages) {
    $names = ($Packages | ForEach-Object { $_.Package }) -join ', '
    if (-not (Test-Path -LiteralPath (Join-Path $Sdk 'licenses\android-sdk-license'))) { Request-SdkLicenses $SdkManager $Sdk }
    $arguments = @("--sdk_root=$Sdk", '--install') + @($Packages | ForEach-Object { '"' + $_.Package + '"' })
    for ($attempt = 1; $attempt -le 2; $attempt++) {
        Write-Ok "installing $names (only what is missing; large downloads can take several minutes)"
        $result = Invoke-Captured $SdkManager $arguments
        if ($result.Code -eq 0) { return }
        $text = $result.Output -join "`n"
        if ($attempt -eq 1 -and $text -match 'licen[cs]e') { Request-SdkLicenses $SdkManager $Sdk; continue }
        if ($text -match 'UnknownHost|Unknown host|Unable to resolve|timed out|Connection (refused|reset)|SSLHandshake|Failed to (download|fetch)|No route to host') {
            Stop-Tool "sdkmanager could not download ${names}: check the network, proxy or firewall and run the same command again (downloads resume from what is installed)"
        }
        Stop-Tool "sdkmanager failed to install $names (exit code $($result.Code), output above). The SDK folder must be writable without administrator rights"
    }
    Stop-Tool "the Android SDK licenses are still not accepted; ${names} was not installed"
}

function Install-MsysPackages([string]$Msys, [string[]]$Packages) {
    $names = $Packages -join ', '
    Write-Ok "installing MSYS2 $names with pacman (only what is missing)"
    $previousPath = $env:PATH
    $env:PATH = "$(Join-Path $Msys 'usr\bin');$previousPath"
    try { $code = Invoke-Logged (Join-Path $Msys 'usr\bin\pacman.exe') (@('-S', '--needed', '--noconfirm') + $Packages) }
    finally { $env:PATH = $previousPath }
    $still = @(Get-MissingMsysPackages $Msys)
    if ($code -ne 0 -or $still.Count) {
        Stop-Tool "pacman could not install $names (exit code $code, output above): another MSYS2 pacman may hold its database lock, or its package database is out of date"
    }
}

# A directory this script may delete: strictly inside build\android, never the repository or a parent of it.
function Remove-AndroidOutput([string]$Path) {
    if (-not $Path) { Stop-Tool 'refusing to delete an empty path' }
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $full = (Resolve-Path -LiteralPath $Path).Path.TrimEnd('\')
    $base = [IO.Path]::GetFullPath($androidOut).TrimEnd('\')
    if (-not $full.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase) -or $full -match '\\\.(git|claude)(\\|$)') {
        Stop-Tool "refusing to delete $full (outside build\android)"
    }
    Remove-Item -LiteralPath $full -Recurse -Force
}

# Header-only (or headers-only) dependencies of the video core, copied from the desktop toolchain so that no MinGW
# system header reaches the NDK compiler. Copied again only when a version header changes.
function Sync-GpuHeaders([string]$Include, [string]$Destination) {
    $directories = @('boost', 'fmt', 'tsl', 'vulkan', 'vk_video', 'vma', 'SDL3')
    $files = @('xxhash.h')
    $versions = @('boost\version.hpp', 'fmt\base.h', 'vulkan\vulkan_core.h', 'SDL3\SDL_version.h', 'xxhash.h')
    foreach ($item in $directories + $files) {
        if (-not (Test-Path -LiteralPath (Join-Path $Include $item))) {
            Stop-Tool "-Gpu needs $item in $Include. Run tools\setup.ps1 for the MSYS2 CLANG64 packages."
        }
    }
    $stamp = Join-Path $Destination 'dcp-headers.txt'
    $current = Get-Sha256Text (($versions | ForEach-Object { Get-FileSha256 (Join-Path $Include $_) }) -join "`n")
    if ((Test-Path -LiteralPath $stamp) -and (Get-Content -LiteralPath $stamp -Raw).Trim() -eq $current) { return }
    Remove-AndroidOutput $Destination
    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    foreach ($item in $directories) { Copy-Item -LiteralPath (Join-Path $Include $item) -Destination $Destination -Recurse }
    foreach ($item in $files) { Copy-Item -LiteralPath (Join-Path $Include $item) -Destination $Destination }
    [IO.File]::WriteAllText($stamp, $current, [Text.Encoding]::ASCII)
}

# License texts of what -Gpu compiles into libdcp_android.so; Gradle packages them under assets/licenses/gpu.
function Sync-GpuNotices([string]$ToolchainLicenses, [string]$Destination) {
    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    $texts = [ordered]@{
        'shadPS4-LICENSE'        = Join-Path $root 'gpu\shadps4\LICENSE'
        'imgui-LICENSE.txt'      = Join-Path $root 'gpu\third_party\imgui\LICENSE.txt'
        'magic_enum-LICENSE'     = Join-Path $root 'gpu\third_party\magic_enum\LICENSE'
        'miniz-LICENSE'          = Join-Path $root 'gpu\third_party\miniz\LICENSE'
        'sirit-LICENSE.txt'      = Join-Path $root 'gpu\third_party\sirit\LICENSE.txt'
        'SPIRV-Headers-LICENSE'  = Join-Path $root 'gpu\third_party\sirit\externals\SPIRV-Headers\LICENSE'
        'half-LICENSE.txt'       = Join-Path $root 'gpu\third_party\half\LICENSE.txt'
        'DejaVu-LICENSE.txt'     = Join-Path $root 'gpu\third_party\fonts\LICENSE-DejaVu.txt'
        'boost-LICENSE'          = Join-Path $ToolchainLicenses 'boost\LICENSE'
        'fmt-LICENSE'            = Join-Path $ToolchainLicenses 'fmt\LICENSE'
        'robin-map-LICENSE'      = Join-Path $ToolchainLicenses 'robin-map\LICENSE'
        'xxHash-LICENSE'         = Join-Path $ToolchainLicenses 'xxhash\LICENSE'
        # MSYS2 has shipped this license under both package folder names.
        'VMA-LICENSE'            = $(
            $old = Join-Path $ToolchainLicenses 'VulkanMemoryAllocator\LICENSE'
            if (Test-Path -LiteralPath $old) { $old } else { Join-Path $ToolchainLicenses 'vulkan-memory-allocator\LICENSE.txt' }
        )
        'Vulkan-Headers-LICENSE' = Join-Path $ToolchainLicenses 'vulkan-headers\LICENSE'
        'SDL3-LICENSE.txt'       = Join-Path $ToolchainLicenses 'SDL3\LICENSE.txt'
    }
    foreach ($name in $texts.Keys) {
        if (-not (Test-Path -LiteralPath $texts[$name] -PathType Leaf)) { Stop-Tool "license text missing: $($texts[$name])" }
        Copy-Item -LiteralPath $texts[$name] -Destination (Join-Path $Destination $name) -Force
    }
    # The AMD register headers carry their terms in the file header only.
    $amd = [IO.File]::ReadAllText((Join-Path $root 'gpu\third_party\gcn\include\gcn\si_ci_vi_merged_offset.h'))
    $match = [regex]::Match($amd, '(?s)\A\s*/\*.*?\*/')
    if (-not $match.Success) { Stop-Tool 'gpu\third_party\gcn: no license header found' }
    [IO.File]::WriteAllText((Join-Path $Destination 'AMD-registers-LICENSE.txt'), (($match.Value -replace '\r', '') + "`n"), [Text.UTF8Encoding]::new($false))
}

function Get-NdkRevision([string]$Ndk) {
    $file = Join-Path $Ndk 'source.properties'
    if (-not (Test-Path -LiteralPath $file)) { return $null }
    $line = Get-Content -LiteralPath $file | Where-Object { $_ -match '^Pkg\.Revision\s*=' } | Select-Object -First 1
    if ($line) { return ($line -split '=', 2)[1].Trim() }
    return $null
}

# The spelling CMake and clang use for a path (prefix maps are case-sensitive and CMake upper-cases the drive letter).
function ConvertTo-ToolPath([string]$Path) {
    $text = $Path -replace '\\', '/'
    if ($text -match '^[a-z]:') { $text = $text.Substring(0, 1).ToUpperInvariant() + $text.Substring(1) }
    return $text
}

function Get-Sha256Text([string]$Text) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Text))) -replace '-', '').ToLowerInvariant() }
    finally { $sha.Dispose() }
}

# A probe directory this script may delete: a dcp-probe-* directory strictly inside the system temp directory.
function Remove-ProbeDirectory([string]$Path) {
    if (-not $Path) { Stop-Tool 'refusing to delete an empty path' }
    $temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    if (-not $full.StartsWith($temp + '\', [StringComparison]::OrdinalIgnoreCase) -or (Split-Path $full -Leaf) -notlike 'dcp-probe-*') {
        Stop-Tool "refusing to delete $full (not a probe directory in the temp directory)"
    }
    if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Recurse -Force }
}

# Small compiler probes with the NDK's clang and the FEXCore flags, before any dependency is built: the C++ library and
# CPU baseline capabilities (android\fex\toolchain_probe.cpp) and the real FEXCore headers once they are fetched.
$FexProbeTimeoutSeconds = 180
function Test-FexToolchain([string]$Ndk, [switch]$HeadersOnly) {
    $ErrorActionPreference = 'Continue'
    $llvm = Join-Path $Ndk 'toolchains\llvm\prebuilt\windows-x86_64'
    $clang = Join-Path $llvm 'bin\clang++.exe'
    $common = @("--target=aarch64-none-linux-android$FexApi", "--sysroot=$(Join-Path $llvm 'sysroot')", '-std=gnu++20',
        "-march=$FexTuneArch", '-fno-exceptions', '-fPIC', '-O1', '-DARCHITECTURE_arm64=1')
    $probes = @()
    if (-not $HeadersOnly) {
        $probes += @{ Name = 'C++20 library, compiler and Armv8.0 baseline'; Source = (Join-Path $root 'android\fex\toolchain_probe.cpp'); Args = @('-c') }
    }
    $haveHeaders = Test-Path -LiteralPath (Join-Path $fexSrc 'FEXCore\include\FEXCore\Utils\SpinWaitLock.h')
    $ok = $true
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ('dcp-probe-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    try {
        if ($haveHeaders) {
            $headerProbe = Join-Path $tmp 'fex_headers.cpp'
            Set-Content -LiteralPath $headerProbe -Value "#include <FEXCore/Utils/SpinWaitLock.h>`n#include <FEXCore/Utils/WritePriorityMutex.h>`n#include <FEXCore/Utils/SHMStats.h>`n"
            $include = @('FEXCore\include', 'External\fmt\include', 'FEXHeaderUtils') | ForEach-Object { "-I$(Join-Path $fexSrc $_)" }
            $probes += @{ Name = 'FEXCore headers'; Source = $headerProbe; Args = @('-fsyntax-only') + $include }
        } elseif ($HeadersOnly) { return $true }
        foreach ($probe in $probes) {
            $objectArgs = @()
            if ($probe.Args -contains '-c') { $objectArgs = @('-o', (Join-Path $tmp 'probe.o')) }
            $run = Invoke-BoundedProcess $clang (@($common) + @($probe.Args) + @($objectArgs) + @($probe.Source)) $FexProbeTimeoutSeconds
            $output = @($run.Lines)
            if ($run.TimedOut) {
                $ok = $false
                Write-Bad "probe: $($probe.Name): clang++ did not finish within $FexProbeTimeoutSeconds s and was stopped; run again, and if it repeats check what is scanning or holding $fexSrc"
                continue
            }
            if ($run.ExitCode -eq 0) { Write-Ok "probe: $($probe.Name)"; continue }
            $ok = $false
            $reasons = @($output | Where-Object { $_ -match 'DCP_PROBE: ([^"]+)' } | ForEach-Object { [regex]::Match($_, 'DCP_PROBE: ([^"]+)').Groups[1].Value } | Select-Object -Unique)
            if (-not $reasons.Count) { $reasons = @($output | Where-Object { $_ -match 'error' } | Select-Object -First 2 | ForEach-Object { $_.Replace($fexSrc, 'fex').Replace('\', '/') }) }
            foreach ($reason in $reasons) { Write-Bad "probe: $($probe.Name): $reason" }
        }
        if (-not $haveHeaders) { Write-Warn 'FEX is not fetched yet: the FEXCore header probe runs after the checkout' }
    } finally { Remove-ProbeDirectory $tmp }
    return $ok
}

$sdk = Get-AndroidSdk
$sdkmanager = Get-SdkManager $sdk
if (-not $sdk -and $sdkmanager) { $sdk = Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$java = Get-Java
$gradle = Get-Gradle
$ndk = if ($sdk) { Join-Path $sdk "ndk\$NdkVersion" } else { $null }
$cmakeDir = if ($sdk) { Join-Path $sdk "cmake\$CmakeVersion\bin" } else { $null }
$buildToolsDir = if ($sdk) { Join-Path $sdk "build-tools\$BuildTools" } else { $null }
$sdkPackages = if ($sdk) { @(Get-SdkPackages $sdk) } else { @() }
$sdkMissing = @($sdkPackages | Where-Object { -not (Test-Path -LiteralPath $_.Path) })

function Test-FexNdk {
    $revision = Get-NdkRevision $ndk
    if ($revision -ne $NdkVersion) { Write-Bad "NDK revision is $revision, expected $NdkVersion"; return $false }
    return (Test-FexToolchain $ndk)
}

$missing = @()
Write-Step 'Prerequisites'
if (Get-Command git -ErrorAction SilentlyContinue) { Write-Ok 'git' } else { Write-Bad 'git'; $missing += 'winget install Git.Git' }
if ($sdk) { Write-Ok "Android SDK: $sdk" }
else { Write-Bad 'Android SDK'; $missing += 'No Android SDK found (ANDROID_HOME, ANDROID_SDK_ROOT and %LOCALAPPDATA%\Android\Sdk were checked). Install Android Studio once, or extract the Android command-line tools into %LOCALAPPDATA%\Android\Sdk\cmdline-tools\latest; the script installs everything else.' }
if ($sdkmanager) { Write-Ok "SDK Manager: $sdkmanager" }
elseif ($sdk -and $sdkMissing.Count) { Write-Bad 'SDK Manager'; $missing += "SDK Manager not found under $sdk\cmdline-tools. Install 'Android SDK Command-line Tools (latest)' from Android Studio's SDK Manager, or extract the command-line tools zip from developer.android.com/studio into $sdk\cmdline-tools\latest." }
foreach ($item in $sdkPackages) {
    if ($sdkMissing -contains $item) { Write-Bad "$($item.Name) (installed by the build)" } else { Write-Ok $item.Name }
}
if ($java) { Write-Ok "Java $(Get-JavaMajor $java): $java" } else { Write-Bad 'JDK 17 or newer'; $missing += 'winget install Microsoft.OpenJDK.21   (the script finds it; no environment variable is needed)' }
if ($gradle) { Write-Ok "Gradle: $gradle" } else { Write-Bad "Gradle $GradleVersion"; $missing += "Download https://services.gradle.org/distributions/gradle-$GradleVersion-bin.zip, extract it and add its bin folder to PATH for your user (or open android\ once in Android Studio)" }
$msys = Get-Msys2Root
$msysMissing = @(Get-MissingMsysPackages $msys)
if (-not $msys) { Write-Bad 'MSYS2 (OpenSSL build)'; $missing += 'winget install MSYS2.MSYS2   (the script installs the MSYS2 packages it needs)' }
elseif ($msysMissing.Count) { Write-Bad "MSYS2 $($msysMissing -join ', ') (OpenSSL; installed by the build)" }
else { Write-Ok "MSYS2 shell tools, perl and make (OpenSSL): $msys" }
if ($Fex) {
    if ($Abi -ne 'arm64-v8a') { Stop-Tool '-Fex applies to arm64-v8a only' }
    $python = Get-Python
    if ($python) { Write-Ok "Python: $($python.Exe)" } else { Write-Bad 'Python 3 (FEX code generation)'; $missing += 'winget install Python.Python.3.12' }
}
if ($Gpu -and $Abi -ne 'arm64-v8a') { Stop-Tool '-Gpu applies to arm64-v8a only' }
if ($missing.Count) {
    Write-Host ''
    Write-Host 'Missing prerequisites that the script does not install:' -ForegroundColor Yellow
    $missing | ForEach-Object { Write-Host "  $_" }
    exit 1
}
if ($RequireSigned) {
    $signing = Test-ReleaseSigning $root $java
    if ($signing.Error) { Stop-Tool $signing.Error }
    Write-Ok "release signing: configured ($($signing.Sources)); the keystore holds the pinned certificate"
}
if ($Check) {
    if ($Fex -and -not $sdkMissing.Count -and -not (Test-FexNdk)) { exit 1 }
    if ($sdkMissing.Count) {
        Write-Warn "$($sdkMissing.Count) Android SDK component(s) missing: .\tools\build-android.ps1$(if ($Fex) { ' -Fex' }) installs them (you accept the licenses yourself); -Check installs nothing"
    }
    if ($msysMissing.Count) { Write-Warn "MSYS2 package(s) missing: $($msysMissing -join ', '); the build installs them with MSYS2's pacman; -Check installs nothing" }
    if ($sdkMissing.Count -or $msysMissing.Count) { exit 1 }
    Write-Ok 'All prerequisites found'
    exit 0
}

Start-BuildLog 'dragons_crown_pro_android' "$Configuration $Abi$(if ($Fex) { ' +FEXCore' })$(if ($Gpu) { ' +video core' })" $(if ($Clean) { 'complete (clean)' } else { 'incremental' })
Write-Step 'Android SDK components'
if ($sdkMissing.Count) {
    $previousJavaHome = $env:JAVA_HOME
    $env:JAVA_HOME = Split-Path (Split-Path $java -Parent) -Parent
    try { Install-SdkPackages $sdkmanager $sdk $sdkMissing } finally { $env:JAVA_HOME = $previousJavaHome }
    foreach ($item in $sdkMissing) {
        if (-not (Test-Path -LiteralPath $item.Path)) { Stop-Tool "$($item.Name) is still missing after the installation" }
        Write-Ok "$($item.Name) installed"
    }
} else { Write-Ok 'all required components are installed; nothing downloaded' }
if ($Fex -and -not (Test-FexNdk)) { Stop-Tool "NDK $NdkVersion cannot compile FEXCore (see above)" }
if ($Clean) {
    Write-Step 'Clean'
    Remove-AndroidOutput $gradleOut
    Remove-AndroidOutput $cxxOut
}

$gradleProps = @("-Pdcp.abis=$Abi")
if ($Fex) {
    New-Item -ItemType Directory -Force -Path $fexRoot | Out-Null
    Write-Step "FEX $($FexCommit.Substring(0, 7))"
    if (-not (Test-Path -LiteralPath (Join-Path $fexSrc '.git'))) {
        if ((Invoke-Logged 'git' @('-c', 'core.autocrlf=false', 'clone', '--filter=blob:none', '--no-checkout', 'https://github.com/FEX-Emu/FEX.git', $fexSrc)) -ne 0) { Stop-Tool 'git clone of FEX failed' }
        if ((Invoke-Logged 'git' @('-C', $fexSrc, '-c', 'core.autocrlf=false', 'checkout', '--detach', $FexCommit)) -ne 0) { Stop-Tool "FEX commit $FexCommit not found" }
        if ((Invoke-Logged 'git' @(@('-C', $fexSrc, '-c', 'core.autocrlf=false', 'submodule', 'update', '--init', '--') + $FexSubmodules)) -ne 0) { Stop-Tool 'FEX submodules failed' }
    }
    $head = (& git -C $fexSrc rev-parse HEAD).Trim()
    if ($head -ne $FexCommit) { Stop-Tool "build\android\fex\src is at $head, not the pinned $FexCommit; delete build\android\fex to refetch" }
    $patches = @(Get-ChildItem -LiteralPath (Join-Path $root 'android\fex\patches') -Filter 'fex-*.patch' | Sort-Object Name)
    $stamps = @($patches | ForEach-Object { "$($_.Name) $(Get-FileSha256 $_.FullName)" })
    $marker = Join-Path $fexRoot 'patches.applied'
    $applied = @()
    if (Test-Path -LiteralPath $marker) { $applied = @(Get-Content -LiteralPath $marker | Where-Object { $_.Trim() }) }
    if ($applied.Count -gt $stamps.Count) { Stop-Tool 'build\android\fex holds more patches than android\fex\patches; delete build\android\fex to refetch' }
    for ($i = 0; $i -lt $applied.Count; $i++) {
        if ($applied[$i].Trim() -ne $stamps[$i]) { Stop-Tool "$($patches[$i].Name) differs from the copy applied to build\android\fex; delete build\android\fex to refetch" }
    }
    if ($applied.Count -eq $stamps.Count) { Write-Ok 'patches already applied' }
    for ($i = $applied.Count; $i -lt $patches.Count; $i++) {
        if ((Invoke-Logged 'git' @('-C', $fexSrc, 'apply', '--whitespace=nowarn', $patches[$i].FullName)) -ne 0) { Stop-Tool "$($patches[$i].Name) does not apply" }
        Write-Ok "applied $($patches[$i].Name)"
        Set-Content -LiteralPath $marker -Value ($stamps[0..$i] -join "`n") -NoNewline
    }
    if (-not (Test-FexToolchain $ndk -HeadersOnly)) { Stop-Tool 'the NDK cannot compile the FEXCore headers (see above)' }

    # TUNE_CPU=none and an explicit Armv8.0-A baseline: FEX's default tunes for the build machine (a Cortex-A78 on a
    # non-ARM host), which would emit LSE, dot-product and crypto instructions that older phones lack. FEXCore detects
    # the optional features at run time.
    $fexOptions = @("-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=$FexApi", '-DANDROID_STL=c++_shared',
        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_FEXCONFIG=OFF', '-DBUILD_TESTING=OFF', '-DBUILD_THUNKS=OFF',
        '-DENABLE_JEMALLOC_GLIBC_ALLOC=OFF', '-DENABLE_LTO=OFF', '-DENABLE_OFFLINE_TELEMETRY=OFF', '-DENABLE_CCACHE=OFF',
        '-DTUNE_CPU=none', "-DTUNE_ARCH=$FexTuneArch", "-DDATA_DIRECTORY=$FexDataDirectory",
        '-DBUILD_FEXCORE_ONLY=ON', '-DFEXCORE_SMOKE_SOURCE=')
    $ndkRevision = Get-NdkRevision $ndk
    $clangVersion = (@(& (Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe') --version 2>&1) | Select-Object -First 1).ToString().Trim()
    # The build directory is named by every input that makes object files incompatible; patches are tracked by Ninja
    # through the files they change, and recorded in the fingerprint Gradle checks.
    $toolchainLines = @("ndk=$ndkRevision", "clang=$clangVersion", 'abi=arm64-v8a', "api=$FexApi", 'stl=c++_shared',
        "fex=$FexCommit", "options=$($fexOptions -join ' ')", "flags-include=$(Get-FileSha256 (Join-Path $root 'android\fex\dcp_flags.cmake'))")
    $toolchainKey = (Get-Sha256Text ($toolchainLines -join "`n")).Substring(0, 12)
    $fingerprint = Get-Sha256Text (($toolchainLines + $stamps) -join "`n")
    $fexBuild = Join-Path $fexRoot "build-arm64-$toolchainKey"
    Write-Ok "toolchain: NDK $ndkRevision, $clangVersion"
    Write-Ok "FEX build directory: build\android\fex\build-arm64-$toolchainKey (API $FexApi, -march=$FexTuneArch, c++_shared)"
    if (Test-Path -LiteralPath (Join-Path $fexRoot 'build-arm64')) {
        Write-Warn 'build\android\fex\build-arm64 predates toolchain fingerprinting and is not reused; delete it when it is no longer needed'
    }
    $fingerprintFile = Join-Path $fexBuild 'dcp-fex-build.txt'
    if (Test-Path -LiteralPath $fingerprintFile) {
        $recordedFingerprint = @(Get-Content -LiteralPath $fingerprintFile | Where-Object { $_ -like 'fingerprint=*' } | Select-Object -First 1)
        if ($recordedFingerprint.Count -and $recordedFingerprint[0] -ne "fingerprint=$fingerprint") {
            Write-Ok 'patch set changed since this directory was built: Ninja rebuilds the sources the new patches touch'
        }
    }
    $toolchain = Join-Path $ndk 'build\cmake\android.toolchain.cmake'
    $prefixMaps = @($fexSrc, $fexBuild, $ndk) | ForEach-Object { (ConvertTo-ToolPath $_) + '/' }
    $prefixMapList = "$($prefixMaps[0])=fex/;$($prefixMaps[1])=fex-build/;$($prefixMaps[2])=ndk/"
    $configure = @('-S', $fexSrc, '-B', $fexBuild, '-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$(Join-Path $cmakeDir 'ninja.exe')",
        "-DCMAKE_TOOLCHAIN_FILE=$toolchain") + $fexOptions + @("-DDCP_FILE_PREFIX_MAPS=$prefixMapList",
        "-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=$(ConvertTo-ToolPath (Join-Path $root 'android\fex\dcp_flags.cmake'))",
        "-DPython_EXECUTABLE=$($python.Exe)")
    if (-not (Test-Path -LiteralPath (Join-Path $fexBuild 'CMakeCache.txt'))) {
        if ((Invoke-Logged (Join-Path $cmakeDir 'cmake.exe') $configure) -ne 0) { Stop-Tool 'FEX CMake configuration failed (see above; the Linux/WSL route is in docs\ANDROID_BUILD.md)' }
    }
    if ((Invoke-Logged (Join-Path $cmakeDir 'cmake.exe') @('--build', $fexBuild, '--parallel', "$Workers", '--target', 'FEXCore', 'Common', 'CommonTools', 'JemallocLibs', 'rpmalloc')) -ne 0) { Stop-Tool 'FEXCore build failed' }
    Set-Content -LiteralPath $fingerprintFile -Value ((@("fingerprint=$fingerprint", "toolchain=$toolchainKey") + $toolchainLines + @($stamps | ForEach-Object { "patch=$_" })) -join "`n") -NoNewline
    $notices = Join-Path $androidOut 'notices\fex'
    New-Item -ItemType Directory -Force -Path $notices | Out-Null
    $licenseDirs = @('.') + $FexSubmodules + @('External/tiny-json', 'External/cephes')
    foreach ($dir in $licenseDirs) {
        $from = Join-Path $fexSrc $dir
        $files = @(Get-ChildItem -LiteralPath $from -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^(UN)?(LICEN[CS]E|COPYING|NOTICE)' })
        if (-not $files.Count) { Write-Warn "no license file found in $dir; check it before distributing"; continue }
        $name = if ($dir -eq '.') { 'FEX' } else { ($dir -replace '[/\\]', '_') }
        foreach ($file in $files) { Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $notices "$name-$($file.Name)") -Force }
    }
    # SoftFloat-3e ships no license file in the FEX checkout; its terms are the header comment of each source file.
    try { $headers = @(Get-SourceLicenseHeaders (Join-Path $fexSrc 'External\SoftFloat-3e')) }
    catch { Stop-Tool "SoftFloat-3e: $($_.Exception.Message)" }
    $softFloatNotice = "SoftFloat-3e (John R. Hauser, The Regents of the University of California), as in the FEX checkout.`n" +
        "The checkout has no separate license file; the distinct license headers of its source files follow verbatim.`n`n" +
        ($headers -join "`n`n") + "`n"
    [IO.File]::WriteAllText((Join-Path $notices 'External_SoftFloat-3e-LICENSE.txt'), $softFloatNotice, [Text.UTF8Encoding]::new($false))
    Write-Ok "license files: build\android\notices\fex ($($headers.Count) SoftFloat-3e header variants)"
    $gradleProps += @("-Pdcp.fexSourceDir=$(ConvertTo-ToolPath $fexSrc)", "-Pdcp.fexBuildDir=$(ConvertTo-ToolPath $fexBuild)", "-Pdcp.fexCommit=$FexCommit", "-Pdcp.fexFingerprint=$fingerprint")
}

if ($Gpu) {
    Write-Step 'Video core dependencies'
    $toolchainRoot = Get-Msys2Root
    if (-not $toolchainRoot) { Stop-Tool '-Gpu needs the MSYS2 CLANG64 toolchain (tools\setup.ps1)' }
    $glslang = Join-Path $toolchainRoot 'clang64\bin\glslang.exe'
    if (-not (Test-Path -LiteralPath $glslang)) { Stop-Tool "-Gpu needs $glslang (tools\setup.ps1)" }
    Sync-GpuDependencies
    $gpuHeaders = Join-Path $androidOut 'gpu-deps\include'
    Sync-GpuHeaders (Join-Path $toolchainRoot 'clang64\include') $gpuHeaders
    Write-Ok "headers: build\android\gpu-deps\include; shaders: $glslang"
    Sync-GpuNotices (Join-Path $toolchainRoot 'clang64\share\licenses') (Join-Path $androidOut 'notices\gpu')
    Write-Ok 'license files: build\android\notices\gpu'
    $gradleProps += @("-Pdcp.gpuHeaders=$(ConvertTo-ToolPath $gpuHeaders)", "-Pdcp.glslang=$(ConvertTo-ToolPath $glslang)")
}

# libadrenotools loads a bundled or imported Vulkan driver without root, as in the Android ports that use it; static
# C++ runtime, because its hooks load in a linker namespace that cannot see the APK's libc++_shared.so.
if ($withAdrenotools) {
    New-Item -ItemType Directory -Force -Path $adrenotoolsRoot | Out-Null
    Write-Step "libadrenotools $($AdrenotoolsCommit.Substring(0, 7))"
    if (-not (Test-Path -LiteralPath (Join-Path $adrenotoolsSrc '.git'))) {
        if ((Invoke-Logged 'git' @('-c', 'core.autocrlf=false', 'clone', '--filter=blob:none', '--no-checkout', 'https://github.com/bylaws/libadrenotools.git', $adrenotoolsSrc)) -ne 0) { Stop-Tool 'git clone of libadrenotools failed' }
        if ((Invoke-Logged 'git' @('-C', $adrenotoolsSrc, '-c', 'core.autocrlf=false', 'checkout', '--detach', $AdrenotoolsCommit)) -ne 0) { Stop-Tool "libadrenotools commit $AdrenotoolsCommit not found" }
        if ((Invoke-Logged 'git' @('-C', $adrenotoolsSrc, '-c', 'core.autocrlf=false', 'submodule', 'update', '--init', '--', 'lib/linkernsbypass')) -ne 0) { Stop-Tool 'libadrenotools submodule failed' }
    }
    $head = (& git -C $adrenotoolsSrc rev-parse HEAD).Trim()
    if ($head -ne $AdrenotoolsCommit) { Stop-Tool "build\android\adrenotools\src is at $head, not the pinned $AdrenotoolsCommit; delete build\android\adrenotools to refetch" }
    $nsHead = (& git -C (Join-Path $adrenotoolsSrc 'lib\linkernsbypass') rev-parse HEAD).Trim()
    if ($nsHead -ne $LinkernsbypassCommit) { Stop-Tool "linkernsbypass is at $nsHead, not the pinned $LinkernsbypassCommit; delete build\android\adrenotools to refetch" }
    $adrenotoolsOptions = @('-DANDROID_ABI=arm64-v8a', "-DANDROID_PLATFORM=$FexApi", '-DANDROID_STL=c++_static',
        '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384')
    $ndkRevision = Get-NdkRevision $ndk
    $adrenotoolsLines = @("ndk=$ndkRevision", "adrenotools=$AdrenotoolsCommit", "linkernsbypass=$LinkernsbypassCommit",
        "options=$($adrenotoolsOptions -join ' ')")
    $adrenotoolsBuild = Join-Path $adrenotoolsRoot "build-arm64-$((Get-Sha256Text ($adrenotoolsLines -join "`n")).Substring(0, 12))"
    $prefixMap = "-ffile-prefix-map=$(ConvertTo-ToolPath $adrenotoolsSrc)/=adrenotools/"
    if (-not (Test-Path -LiteralPath (Join-Path $adrenotoolsBuild 'CMakeCache.txt'))) {
        $configure = @('-S', $adrenotoolsSrc, '-B', $adrenotoolsBuild, '-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$(Join-Path $cmakeDir 'ninja.exe')",
            "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $ndk 'build\cmake\android.toolchain.cmake')", "-DCMAKE_C_FLAGS=$prefixMap",
            "-DCMAKE_CXX_FLAGS=$prefixMap") + $adrenotoolsOptions
        if ((Invoke-Logged (Join-Path $cmakeDir 'cmake.exe') $configure) -ne 0) { Stop-Tool 'libadrenotools CMake configuration failed' }
    }
    if ((Invoke-Logged (Join-Path $cmakeDir 'cmake.exe') @('--build', $adrenotoolsBuild, '--parallel', "$Workers", '--target', 'adrenotools', 'hook_impl', 'main_hook')) -ne 0) { Stop-Tool 'libadrenotools build failed' }
    $hookJni = Join-Path $adrenotoolsRoot 'jni'
    $hookAbi = Join-Path $hookJni 'arm64-v8a'
    New-Item -ItemType Directory -Force -Path $hookAbi | Out-Null
    foreach ($hook in $script:AdrenotoolsHooks) {
        Copy-Item -LiteralPath (Join-Path $adrenotoolsBuild "src\hook\$hook") -Destination (Join-Path $hookAbi $hook) -Force
    }
    $adrenotoolsNotices = Join-Path $androidOut 'notices\adrenotools'
    New-Item -ItemType Directory -Force -Path $adrenotoolsNotices | Out-Null
    Copy-Item -LiteralPath (Join-Path $adrenotoolsSrc 'LICENSE') -Destination (Join-Path $adrenotoolsNotices 'libadrenotools-LICENSE') -Force
    Copy-Item -LiteralPath (Join-Path $adrenotoolsSrc 'lib\linkernsbypass\LICENSE') -Destination (Join-Path $adrenotoolsNotices 'linkernsbypass-LICENSE') -Force
    Write-Ok "hooks: $($script:AdrenotoolsHooks -join ', '); license files: build\android\notices\adrenotools"
    $gradleProps += @("-Pdcp.adrenotoolsSourceDir=$(ConvertTo-ToolPath $adrenotoolsSrc)",
        "-Pdcp.adrenotoolsBuildDir=$(ConvertTo-ToolPath $adrenotoolsBuild)", "-Pdcp.adrenotoolsHooks=$(ConvertTo-ToolPath $hookJni)")
}

if ($withAdrenotools) {
    try { $driverPins = Read-DriverCatalog (Join-Path $root 'android\drivers') } catch { Stop-Tool $_.Exception.Message }
    $readelf = Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-readelf.exe'
    $driverAssets = Join-Path $androidOut 'driver-assets'
    $driverVerify = Join-Path $androidOut 'driver-verify'
    Remove-AndroidOutput $driverAssets
    Remove-AndroidOutput $driverVerify
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    foreach ($pin in $driverPins) {
        Write-Step "GPU driver $($pin.id): $($pin.name) $($pin.version) (release $($pin.tag))"
        $cache = Join-Path $root "cache\deps\drivers\$($pin.id)\$($pin.version)"
        New-Item -ItemType Directory -Force -Path $cache | Out-Null
        try { $archive = Get-PinnedDownload $pin.url $pin.sha256 (Join-Path $cache $pin.package) "$($pin.name) $($pin.version)" }
        catch { Stop-Tool $_.Exception.Message }
        $driverError = Test-DriverPackage $archive $pin
        if ($driverError) { Stop-Tool "$($pin.name): $driverError" }
        $verify = Join-Path $driverVerify $pin.id
        New-Item -ItemType Directory -Force -Path $verify | Out-Null
        $library = Join-Path $verify $pin.library
        $zip = [IO.Compression.ZipFile]::OpenRead($archive)
        try { $libraryBytes = Read-ZipEntryBytes $zip $pin.library } finally { $zip.Dispose() }
        [IO.File]::WriteAllBytes($library, $libraryBytes)
        $needed = @(& $readelf -d $library | ForEach-Object { if ($_ -match '\(NEEDED\)\s+Shared library: \[(.+)\]') { $Matches[1] } })
        $versions = @(& $readelf -V $library | ForEach-Object { if ($_ -match 'Name: (LIBC(_[A-Z])?)\b') { $Matches[1] } } | Sort-Object -Unique)
        $driverError = Test-DriverLibrary $pin $needed $versions (Get-AndroidNoteApi $libraryBytes)
        if ($driverError) { Stop-Tool "$($pin.name): $driverError" }
        $stage = Join-Path $driverAssets "drivers\$($pin.id)"
        New-Item -ItemType Directory -Force -Path $stage | Out-Null
        Copy-Item -LiteralPath (Join-Path $root "android\drivers\$($pin.id).txt") -Destination (Join-Path $stage 'driver.txt')
        Copy-Item -LiteralPath $archive -Destination (Join-Path $stage $pin.package)
        if (-not (Test-Path -LiteralPath (Join-Path $root "android\licenses\drivers\$($pin.license)") -PathType Leaf)) {
            Stop-Tool "$($pin.name): android\licenses\drivers\$($pin.license) is missing"
        }
        Write-Ok "$($pin.package): SHA-256 verified, AArch64, $($pin['page-size'])-byte pages, Android API $($pin['min-api']) or newer ($($pin.gpus))"
    }
    $gradleProps += "-Pdcp.driverAssets=$(ConvertTo-ToolPath $driverAssets)"
}

Write-Step 'Pinned sources (android\deps.txt)'
Sync-GpuDependencies (Join-Path $root 'android\deps.txt')
Write-Ok 'FreeType'
$freetypeNotices = Join-Path $androidOut 'notices\freetype'
New-Item -ItemType Directory -Force -Path $freetypeNotices | Out-Null
foreach ($license in @('LICENSE.TXT', 'docs\FTL.TXT')) {
    Copy-Item -LiteralPath (Join-Path $root "third_party\freetype\$license") -Destination (Join-Path $freetypeNotices (Split-Path $license -Leaf)) -Force
}
Write-Ok 'libpng'
$libpngNotices = Join-Path $androidOut 'notices\libpng'
New-Item -ItemType Directory -Force -Path $libpngNotices | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'third_party\libpng\LICENSE') -Destination (Join-Path $libpngNotices 'LICENSE') -Force

Write-Step "OpenSSL $OpensslTag ($Abi)"
$opensslTarget = @{ 'arm64-v8a' = 'android-arm64'; 'x86_64' = 'android-x86_64' }[$Abi]
$opensslScript = Join-Path $root 'tools\build-openssl-android.sh'
$opensslLines = @("ndk=$(Get-NdkRevision $ndk)", "openssl=$OpensslCommit", "target=$opensslTarget", "api=$OpensslApi",
    "script=$(Get-FileSha256 $opensslScript)")
$opensslKey = (Get-Sha256Text ($opensslLines -join "`n")).Substring(0, 12)
$opensslTree = Join-Path $opensslRoot "$Abi-$opensslKey"
$opensslStamp = Join-Path $opensslTree 'dcp-openssl-build.txt'
if (Test-OpensslCurrent $opensslTree $opensslLines) {
    Write-Ok "libcrypto.a and libssl.a are current: build\android\openssl\$Abi-$opensslKey"
} else {
    if (-not (Test-Path -LiteralPath (Join-Path $opensslTree '.git'))) {
        Remove-AndroidOutput $opensslTree
        New-Item -ItemType Directory -Force -Path $opensslTree | Out-Null
        if ((Invoke-Logged 'git' @('-C', $opensslTree, 'init', '--quiet')) -ne 0) { Stop-Tool 'git init for OpenSSL failed' }
        if ((Invoke-Logged 'git' @('-C', $opensslTree, 'fetch', '--quiet', '--depth', '1', 'https://github.com/openssl/openssl.git', $OpensslCommit)) -ne 0) { Stop-Tool "fetching OpenSSL $OpensslCommit failed" }
        # LF checkout: perl and make read these files.
        if ((Invoke-Logged 'git' @('-C', $opensslTree, '-c', 'core.autocrlf=false', '-c', 'core.eol=lf', '-c', 'advice.detachedHead=false', 'checkout', '--quiet', '--detach', 'FETCH_HEAD')) -ne 0) { Stop-Tool 'OpenSSL checkout failed' }
    }
    $head = (& git -C $opensslTree rev-parse HEAD).Trim()
    if ($head -ne $OpensslCommit) { Stop-Tool "build\android\openssl\$Abi-$opensslKey is at $head, not the pinned $OpensslCommit; delete it to refetch" }
    $versionError = Test-OpensslVersion (Join-Path $opensslTree 'VERSION.dat') $OpensslVersion
    if ($versionError) { Stop-Tool $versionError }
    if ($msysMissing.Count) { Install-MsysPackages $msys $msysMissing }
    Write-Ok "configuring and building libcrypto.a and libssl.a ($opensslTarget, API $OpensslApi, $Workers jobs)"
    $opensslExit = Invoke-MsysScript $msys $opensslScript @((ConvertTo-ToolPath $ndk), $opensslTarget, "$OpensslApi", "$Workers",
        (ConvertTo-ToolPath $opensslTree))
    if ($opensslExit -ne 0) { Stop-Tool 'the OpenSSL build failed (see above)' }
    [IO.File]::WriteAllText($opensslStamp, ($opensslLines -join "`n"), [Text.Encoding]::ASCII)
    if (-not (Test-OpensslCurrent $opensslTree $opensslLines)) { Stop-Tool "the OpenSSL build did not produce $($script:OpensslLibraries -join ' and ')" }
    Write-Ok "libcrypto.a and libssl.a: build\android\openssl\$Abi-$opensslKey"
}
$opensslNotices = Join-Path $androidOut 'notices\openssl'
New-Item -ItemType Directory -Force -Path $opensslNotices | Out-Null
Copy-Item -LiteralPath (Join-Path $opensslTree 'LICENSE.txt') -Destination (Join-Path $opensslNotices 'LICENSE.txt') -Force
$gradleProps += "-Pdcp.opensslDir=$(ConvertTo-ToolPath $opensslTree)"

Write-Step 'Build fingerprint'
$variant = $Configuration.ToLowerInvariant()
$apkDir = Join-Path $androidOut 'apk'
$apkBase = "dragons-crown-pro-pc-android-$Abi"
$apkNames = if ($Configuration -eq 'Release') { @("$apkBase-release", "$apkBase-release-unsigned") } else { @("$apkBase-debug") }
$gradleApkDir = Join-Path $gradleOut "app\outputs\apk\$variant"
# A failed or rejected build leaves no APK under the name of a validated one, and no stale Gradle output to pick up.
$staleOutputs = @($apkNames | ForEach-Object { (Join-Path $apkDir "$_.apk"), (Join-Path $apkDir "$_-unverified.apk"), (Join-Path $apkDir "$_.build.txt") })
foreach ($stale in $staleOutputs) {
    if (-not (Test-Path -LiteralPath $stale -PathType Leaf)) { continue }
    if (-not (Test-RemovableOutput $stale $apkDir)) { Stop-Tool "refusing to remove $stale" }
    Remove-Item -LiteralPath $stale -Force
    Write-Ok "removed the previous build\android\apk\$(Split-Path $stale -Leaf)"
}
foreach ($stale in @("app-$variant.apk", "app-$variant-unsigned.apk" | ForEach-Object { Join-Path $gradleApkDir $_ })) {
    if (-not (Test-Path -LiteralPath $stale -PathType Leaf)) { continue }
    if (-not (Test-RemovableOutput $stale $gradleApkDir)) { Stop-Tool "refusing to remove $stale" }
    Remove-Item -LiteralPath $stale -Force
}
$commit = ''
$localChanges = $false
if (Get-Command git -ErrorAction SilentlyContinue) {
    $commit = "$(& git -C $root rev-parse --short=8 HEAD 2>$null)".Trim()
    $localChanges = [bool]"$(& git -C $root status --porcelain --untracked-files=no 2>$null)".Trim()
}
$BuildFingerprint = New-BuildFingerprint ([DateTime]::UtcNow) $commit $localChanges
$fingerprintDir = Join-Path $androidOut "generated\$Abi"
New-Item -ItemType Directory -Force -Path $fingerprintDir | Out-Null
[IO.File]::WriteAllText((Join-Path $fingerprintDir 'dcp_build_fingerprint.h'), (Get-FingerprintHeader $BuildFingerprint), [Text.UTF8Encoding]::new($false))
$gradleProps += "-Pdcp.buildFingerprint=$BuildFingerprint"
Write-Ok "build $BuildFingerprint (Java BuildConfig and libdcp_android.so)"

Write-Step "Gradle assemble$Configuration ($Abi)"
$previousJavaHome = $env:JAVA_HOME
$env:JAVA_HOME = Split-Path (Split-Path $java -Parent) -Parent # this process only
try {
    $code = Invoke-Logged $gradle (@('-p', (Join-Path $root 'android'), '--no-daemon', "--max-workers=$Workers", "assemble$Configuration") + $gradleProps)
} finally {
    $env:JAVA_HOME = $previousJavaHome
}
if ($code -ne 0) { Stop-Tool "Gradle failed with exit code $code; no APK was produced (the previous one was removed)" }

$built = Join-Path $gradleApkDir "app-$variant.apk"
$releaseSigned = $Configuration -eq 'Release' -and (Test-Path -LiteralPath $built -PathType Leaf)
if ($Configuration -eq 'Release' -and -not $releaseSigned) { $built = Join-Path $gradleApkDir "app-$variant-unsigned.apk" }
if (-not (Test-Path -LiteralPath $built)) { Stop-Tool "Gradle reported success but $built is missing" }
if ($RequireSigned -and -not $releaseSigned) { Stop-Tool 'Gradle produced an unsigned release APK although -RequireSigned was given' }
$apkName = if ($Configuration -eq 'Debug') { "$apkBase-debug" } elseif ($releaseSigned) { "$apkBase-release" } else { "$apkBase-release-unsigned" }
$finalApk = Join-Path $apkDir "$apkName.apk"
$apk = Join-Path $apkDir "$apkName-unverified.apk"
$buildInfo = Join-Path $apkDir "$apkName.build.txt"
New-Item -ItemType Directory -Force -Path $apkDir | Out-Null
Copy-Item -LiteralPath $built -Destination $apk -Force
Write-Ok "APK to validate: $apk"

Write-Step 'Verifying 16 KiB alignment'
$zipalign = Join-Path $buildToolsDir 'zipalign.exe'
$code = Invoke-Logged $zipalign @('-c', '-P', '16', '-v', '4', $apk)
if ($code -ne 0) { Stop-Tool 'zipalign -P 16 check failed: uncompressed native libraries are not 16 KiB-aligned' }
Write-Ok 'zip entries: 16 KiB-aligned'
$verify = Join-Path $androidOut 'verify'
Remove-AndroidOutput $verify
New-Item -ItemType Directory -Force -Path $verify | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead($apk)
try {
    foreach ($entry in @($zip.Entries | Where-Object { $_.FullName -like 'lib/*.so' })) {
        $out = Join-Path $verify ($entry.FullName -replace '/', '_')
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $out, $true)
    }
} finally { $zip.Dispose() }
$readelf = Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-readelf.exe'
foreach ($lib in @(Get-ChildItem -LiteralPath $verify -Filter '*.so')) {
    $loads = @(& $readelf -lW $lib.FullName | Where-Object { $_ -match '^\s*LOAD\s' })
    $bad = @($loads | Where-Object { $align = [Convert]::ToInt64(($_ -split '\s+')[-1], 16); $align -lt 0x4000 })
    if (-not $loads.Count -or $bad.Count) { Stop-Tool "$($lib.Name): LOAD segments are not 16 KiB-aligned" }
    $machine = @(& $readelf -hW $lib.FullName | Where-Object { $_ -match '^\s*Machine:' }) -join ''
    if ($machine -notmatch [regex]::Escape($elfMachine)) { Stop-Tool "$($lib.Name) is not a $Abi library ($($machine.Trim()))" }
    Write-Ok "$($lib.Name): $elfMachine, $($loads.Count) LOAD segments, 16 KiB-aligned"
}
$signerOutput = ''
$signerExit = 1
if ($Configuration -eq 'Debug' -or $releaseSigned) {
    $ErrorActionPreference = 'Continue'
    $signerOutput = (& (Join-Path $buildToolsDir 'apksigner.bat') verify --verbose --print-certs $apk 2>&1 | Out-String)
    $signerExit = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    Write-Host $signerOutput
    if ($signerExit -ne 0) { Stop-Tool 'apksigner verify failed' }
}
if ($RequireSigned) {
    $signatureError = Get-ReleaseSignatureError $signerExit $signerOutput (Read-ReleaseCertificatePin (Join-Path $root 'android\release-certificate.txt'))
    if ($signatureError) { Stop-Tool $signatureError }
    Write-Ok 'signed by the pinned release certificate'
}
if ($Configuration -eq 'Debug') {
    Write-Ok 'signed with the local debug keystore (development package, never published)'
} elseif ($releaseSigned) {
    Write-Ok 'signed by the release signing configuration'
} else {
    Write-Warn 'unsigned release APK (no release signing configuration): it cannot be installed and is never a public artifact'
}

Write-Step 'Validating the package contents'
$zip = [IO.Compression.ZipFile]::OpenRead($apk)
try { $entryNames = @($zip.Entries | ForEach-Object { $_.FullName }) } finally { $zip.Dispose() }
if ((Get-Item -LiteralPath $apk).Length -le 0) { Stop-Tool "$apk is empty" }
$abiLibs = @($entryNames | Where-Object { $_ -like 'lib/*/*.so' })
$otherAbis = @($abiLibs | Where-Object { $_ -notlike "lib/$Abi/*" })
if ($otherAbis.Count) { Stop-Tool "the APK holds native libraries for another ABI than $Abi`: $($otherAbis -join ', ')" }
foreach ($required in @("lib/$Abi/libdcp_android.so", "lib/$Abi/libc++_shared.so")) {
    if ($entryNames -notcontains $required) { Stop-Tool "the APK has no $required" }
}
Write-Ok "$Abi only; libdcp_android.so and libc++_shared.so packaged"
$nativeLib = Join-Path $verify "lib_$Abi`_libdcp_android.so"
$nm = Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-nm.exe'
$jniSymbols = @(& $nm -D --defined-only $nativeLib | ForEach-Object { ($_ -split '\s+')[-1] } | Where-Object { $_ -like 'Java_io_github_dragonscrownpropc_NativeBridge_*' })
if (-not $jniSymbols.Count) { Stop-Tool 'libdcp_android.so exports no NativeBridge JNI symbols' }
Write-Ok "$($jniSymbols.Count) JNI symbols exported"
$needed = @(& $readelf -d $nativeLib | ForEach-Object { if ($_ -match '\(NEEDED\)\s+Shared library: \[(.+)\]') { $Matches[1] } })
$unpackaged = @(Get-UnpackagedNeededLibraries $needed $entryNames $Abi)
if ($unpackaged.Count) { Stop-Tool "libdcp_android.so needs libraries that are neither system libraries nor packaged: $($unpackaged -join ', ')" }
$triple = @{ 'arm64-v8a' = 'aarch64-linux-android'; 'x86_64' = 'x86_64-linux-android' }[$Abi]
$stubDirectory = Join-Path $ndk "toolchains\llvm\prebuilt\windows-x86_64\sysroot\usr\lib\$triple\$FexApi"
$missingStubs = @(Get-MissingSystemStubs $stubDirectory)
if ($missingStubs.Count) { Stop-Tool "the NDK has no API $FexApi stub for the system libraries $($missingStubs -join ', ')" }
Write-Ok "dependencies: $($needed -join ', ')"
$nativeBytes = [IO.File]::ReadAllBytes($nativeLib)
$nativeText = [Text.Encoding]::ASCII.GetString($nativeBytes)
if ($Fex -and $Abi -eq 'arm64-v8a') {
    $fexError = Test-FexCorePackage $nativeBytes
    if ($fexError) { Stop-Tool $fexError }
    Write-Ok "FEXCore backend integrated (FEX $($FexCommit.Substring(0, 7)))"
} elseif ($Abi -eq 'x86_64') {
    if (-not $nativeText.Contains('native x86-64')) { Stop-Tool 'libdcp_android.so lacks the native x86-64 guest CPU backend' }
    $fexEntries = @($entryNames | Where-Object { $_ -like 'assets/licenses/fex/*' -or ($_ -like 'lib/*' -and $_ -match '(?i)fex') })
    if ($nativeText.Contains('FEXCore JIT') -or $fexEntries.Count) { Stop-Tool "the x86_64 package contains FEXCore: $($fexEntries -join ', ')" }
    Write-Ok 'native x86-64 guest CPU backend; no FEXCore code or notices'
} else {
    Write-Warn 'built without -Fex: the package starts but reports the guest CPU as unavailable'
}
if (-not $nativeText.Contains("OpenSSL $OpensslVersion ")) { Stop-Tool "libdcp_android.so was not linked with OpenSSL $OpensslVersion" }
Write-Ok "OpenSSL $OpensslVersion libcrypto linked statically"
$videoCoreError = Test-VideoCorePackage -NativeBytes $nativeBytes -GpuRequested ([bool]$Gpu)
if ($videoCoreError) { Stop-Tool $videoCoreError }
if ($Gpu) { Write-Ok 'video core linked into libdcp_android.so (capability identity verified)' }
$adrenotoolsError = Test-AdrenotoolsPackage -NativeBytes $nativeBytes -Entries $entryNames -Abi $Abi -Expected $withAdrenotools
if ($adrenotoolsError) { Stop-Tool $adrenotoolsError }
if ($withAdrenotools) { Write-Ok "libadrenotools $($AdrenotoolsCommit.Substring(0, 7)) linked; hooks packaged" }
$packagedDrivers = @{}
if ($withAdrenotools) {
    $zip = [IO.Compression.ZipFile]::OpenRead($apk)
    try {
        foreach ($pin in $driverPins) {
            $bytes = Read-ZipEntryBytes $zip "assets/drivers/$($pin.id)/$($pin.package)"
            if ($bytes) { $packagedDrivers[$pin.id] = Get-BytesSha256 $bytes }
        }
    } finally { $zip.Dispose() }
}
$driverError = Test-DriverAssets -Entries $entryNames -PackageSha256 $packagedDrivers -Pins $(if ($withAdrenotools) { $driverPins } else { @() }) -Expected $withAdrenotools
if ($driverError) { Stop-Tool $driverError }
if ($withAdrenotools) { Write-Ok "GPU drivers bundled (pinned SHA-256): $(@($driverPins | ForEach-Object { "$($_.name) $($_.version)" }) -join ', ')" }
$requiredNotices = @('assets/licenses/PROJECT-LICENSE.txt', 'assets/licenses/THIRD_PARTY_NOTICES.md',
    'assets/licenses/freetype/FTL.TXT', 'assets/licenses/openssl/LICENSE.txt', 'assets/licenses/fonts/LICENSE-NotoSans.txt')
if ($Gpu) { $requiredNotices += @('assets/licenses/gpu/shadPS4-LICENSE', 'assets/licenses/gpu/imgui-LICENSE.txt', 'assets/licenses/gpu/DejaVu-LICENSE.txt', 'assets/licenses/libpng/LICENSE') }
if ($withAdrenotools) { $requiredNotices += @('assets/licenses/adrenotools/libadrenotools-LICENSE', 'assets/licenses/adrenotools/linkernsbypass-LICENSE') }
if ($Fex -and $Abi -eq 'arm64-v8a') { $requiredNotices += @('assets/licenses/fex/FEX-LICENSE', 'assets/licenses/fex/External_SoftFloat-3e-LICENSE.txt', 'assets/licenses/fex/External_cephes-LICENSE') }
$missingNotices = @($requiredNotices | Where-Object { $entryNames -notcontains $_ })
if ($missingNotices.Count) { Stop-Tool "license notices missing from the APK: $($missingNotices -join ', ')" }
Write-Ok "license notices packaged ($($requiredNotices.Count) required files present)"
$gameData = @($entryNames | Where-Object { $_ -match '(?i)\.(self|elf|pkg|cpk|sprx|sfo|trp|at9|pak|fms)$|eboot|param\.sfo|CUSA\d{5}|DRACRO' })
if ($gameData.Count) { Stop-Tool "the APK contains names that look like game data: $($gameData -join ', ')" }
Write-Ok 'no game data in the package'
$zip = [IO.Compression.ZipFile]::OpenRead($apk)
try {
    $dexBuffers = @()
    foreach ($entry in @($zip.Entries | Where-Object { $_.FullName -match '^classes\d*\.dex$' })) {
        $buffer = New-Object IO.MemoryStream
        $stream = $entry.Open()
        try { $stream.CopyTo($buffer) } finally { $stream.Dispose() }
        $dexBuffers += ,($buffer.ToArray())
    }
} finally { $zip.Dispose() }
$fingerprintError = Test-PackageFingerprints -NativeBytes $nativeBytes -DexBuffers $dexBuffers -BuildFingerprint $BuildFingerprint
if ($fingerprintError) { Stop-Tool $fingerprintError }
Write-Ok "Java code and libdcp_android.so carry build $BuildFingerprint"
$cmakeText = Get-Content -Raw -LiteralPath (Join-Path $root 'CMakeLists.txt')
if ($cmakeText -notmatch '(?m)^project\(dragons_crown_pro_pc VERSION ([0-9]+\.[0-9]+\.[0-9]+)') { Stop-Tool 'project VERSION not found in CMakeLists.txt' }
$portVersion = $Matches[1]
$portVersionError = Test-PortVersionMarker $nativeBytes $portVersion 'libdcp_android.so'
if ($portVersionError) { Stop-Tool $portVersionError }
Write-Ok "libdcp_android.so tells the lobby version $portVersion"
Move-Item -LiteralPath $apk -Destination $finalApk -Force
$apk = $finalApk
$apkSha256 = Get-FileSha256 $apk
[IO.File]::WriteAllText($buildInfo, ((@("fingerprint=$BuildFingerprint", "sha256=$apkSha256", "abi=$Abi",
    "configuration=$Configuration", "application=$applicationId") -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
Write-Ok "validated APK: $apk"
Write-Ok "build fingerprint: $BuildFingerprint"
Write-Ok "APK SHA-256: $apkSha256"

if ($Configuration -eq 'Release' -and $NoDist) {
    Write-Ok 'dist left untouched (-NoDist)'
} elseif ($Configuration -eq 'Release') {
    Write-Step 'Public release APK'
    $dist = Join-Path $root 'dist'
    $publicName = "DragonsCrownProPC-v$portVersion-android-arm64.apk"
    $publicApk = Join-Path $dist $publicName
    $pin = Read-ReleaseCertificatePin (Join-Path $root 'android\release-certificate.txt')
    $publicError = Get-PublicApkError $Configuration $Abi ([bool]$Fex) ([bool]$Gpu) $signerExit $signerOutput $pin
    if ($publicError) {
        Write-Warn "no public APK: $publicError (earlier files in dist are kept)"
    } else {
        $publishError = Publish-PublicApk $apk $apkSha256 $publicApk
        if ($publishError) { Stop-Tool $publishError }
        Write-Ok "public APK (nothing was published): $publicApk"
        Write-Ok "SHA-256: $apkSha256 ($publicName.sha256)"
    }
}

Write-Host ''
if ($Abi -eq 'arm64-v8a') {
    Write-Host 'To test on your device (builds the signed release APK and copies it there):'
    Write-Host '  .\tools\build-android-device.ps1'
} else {
    Write-Host "Install and watch the log (application ID $applicationId; emulator connected over ADB):"
    Write-Host "  adb install -r `"$apk`""
    Write-Host '  adb logcat -s DCP:V AndroidRuntime:E DEBUG:V libc:F'
}
Stop-BuildLog 0
