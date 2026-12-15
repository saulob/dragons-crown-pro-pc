# Shared helpers, dot-sourced by the other tools. Works in Windows PowerShell 5.1 and PowerShell 7.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$script:RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

# ANDROID_HOME, ANDROID_SDK_ROOT, then the Android Studio default; $null when none holds an SDK.
# A WSL distribution that can build the Linux side, or $null.
function Find-LinuxDistro {
    if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { return $null }
    foreach ($name in @(& wsl.exe -l -q 2>$null | ForEach-Object { ($_ -replace "`0", '').Trim() } | Where-Object { $_ })) {
        & wsl.exe -d $name --exec bash -c 'command -v g++ >/dev/null && test -f /usr/include/openssl/ssl.h' 2>$null
        if ($LASTEXITCODE -eq 0) { return $name }
    }
    return $null
}

# Ctrl+C skips Stop-Transcript, which would keep recording the caller's terminal into the build log: an unwrapped build
# script runs itself once inside this guard.
function Invoke-GuardedBuild([string]$Script, $Bound) {
    $env:DCP_BUILD_GUARD = '1'
    $env:DCP_BUILD_TRANSCRIPT = ''
    try { & $Script @Bound }
    finally {
        if ($env:DCP_BUILD_TRANSCRIPT) { try { Stop-Transcript | Out-Null } catch { $null = $_ } }
        Remove-Item env:DCP_BUILD_GUARD, env:DCP_BUILD_TRANSCRIPT -ErrorAction SilentlyContinue
    }
}

function Get-AndroidSdk {
    $markers = @('cmdline-tools', 'platform-tools', 'platforms', 'ndk', 'build-tools')
    $defaults = @()
    if ($env:LOCALAPPDATA) { $defaults += Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
    if ($env:HOME) { $defaults += Join-Path (Join-Path $env:HOME 'Android') 'Sdk' }
    foreach ($candidate in @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT) + $defaults) {
        if (-not $candidate -or -not (Test-Path -LiteralPath $candidate)) { continue }
        if (@($markers | Where-Object { Test-Path -LiteralPath (Join-Path $candidate $_) }).Count) { return $candidate }
    }
    return $null
}

function Write-Step([string]$Text) { Write-Host "==> $Text" -ForegroundColor Cyan }
function Write-Ok([string]$Text)   { Write-Host "  [ok]   $Text" -ForegroundColor Green }
function Write-Warn([string]$Text) { Write-Host "  [warn] $Text" -ForegroundColor Yellow }
function Write-Bad([string]$Text)  { Write-Host "  [miss] $Text" -ForegroundColor Red }

function Stop-Tool([string]$Text) {
    Write-Host "error: $Text" -ForegroundColor Red
    Stop-BuildLog 1
    exit 1
}

$script:BuildLogPath = $null

# build\logs\build\build_NNN.log, reserved with CreateNew; dragons_crown_pro_NNN is the loader's run log.
function Start-BuildLog([string]$Project, [string]$Configuration, [string]$Mode) {
    $dir = Join-Path $script:RepoRoot 'build\logs\build'
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $last = 0
    foreach ($file in @(Get-ChildItem -LiteralPath $dir -Filter 'build_*.log')) {
        if ($file.Name -match '^build_(\d+)\.log$') { $last = [Math]::Max($last, [int]$Matches[1]) }
    }
    $path = $null
    for ($number = $last + 1; $number -lt $last + 1000; $number++) {
        $candidate = Join-Path $dir ('build_{0:D3}.log' -f $number)
        try {
            [IO.File]::Open($candidate, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read).Dispose()
            $path = $candidate
            break
        }
        catch [IO.IOException] { }
    }
    if (-not $path) { Write-Warn 'No free build log number; this run is not logged.'; return }
    try { Start-Transcript -LiteralPath $path -Append -Force | Out-Null }
    catch { Write-Warn "Build log unavailable: $($_.Exception.Message)"; return }
    $script:BuildLogPath = $path
    if ($env:DCP_BUILD_GUARD) { $env:DCP_BUILD_TRANSCRIPT = $path }
    Write-Host "Build log:     $path"
    Write-Host "Project:       $Project"
    Write-Host "Configuration: $Configuration"
    Write-Host "Mode:          $Mode"
    Write-Host "Started:       $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))"
}

# Runs a native tool with stdout and stderr merged into the host output, which the build log records;
# a native tool's own console output is not transcribed. Returns the tool's exit code.
function Invoke-Logged([string]$Exe, [string[]]$Arguments) {
    $ErrorActionPreference = 'Continue'
    & $Exe @Arguments 2>&1 | ForEach-Object { Write-Host "$_" }
    return $LASTEXITCODE
}

function Stop-BuildLog([int]$ExitCode) {
    if (-not $script:BuildLogPath) { return }
    $path = $script:BuildLogPath
    $script:BuildLogPath = $null
    Write-Host "Finished:      $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))"
    Write-Host "Result:        $(if ($ExitCode -eq 0) { 'success' } else { 'failure' }), exit code $ExitCode"
    try { Stop-Transcript | Out-Null } catch { }
    if ($env:DCP_BUILD_GUARD) { $env:DCP_BUILD_TRANSCRIPT = '' }
    Write-Host "Build log: $path"
}

function Get-VenvPython {
    $path = Join-Path $script:RepoRoot '.venv\Scripts\python.exe'
    if (Test-Path -LiteralPath $path) { return $path }
    return $null
}

# Interpreter for the scripts: the project venv, else the py launcher, else the first python on PATH.
function Get-Python {
    $venv = Get-VenvPython
    if ($venv) { return @{ Exe = $venv; Args = @() } }
    $launcher = Get-Command py -ErrorAction SilentlyContinue
    if ($launcher) { return @{ Exe = $launcher.Source; Args = @('-3') } }
    $python = Get-Command python -ErrorAction SilentlyContinue
    if ($python) { return @{ Exe = $python.Source; Args = @() } }
    return $null
}

# Runs scripts/<name> with isolated-mode Python so nothing next to the data is imported.
function Invoke-Script([string]$Name, [string[]]$Arguments = @()) {
    $python = Get-Python
    if (-not $python) { Stop-Tool 'Python 3 not found. Run tools\setup.ps1.' }
    $script = Join-Path $script:RepoRoot "scripts\$Name"
    & $python.Exe @($python.Args) '-I' $script @Arguments | Out-Host
    return $LASTEXITCODE
}

function Test-PythonModule([string]$Module) {
    $python = Get-Python
    if (-not $python) { return $false }
    & $python.Exe @($python.Args) '-I' '-c' "import $Module" 2>$null
    return ($LASTEXITCODE -eq 0)
}

function Get-Msys2Root {
    $candidates = @($env:MSYS2_ROOT, 'C:\msys64', 'D:\msys64') | Where-Object { $_ }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $candidate 'usr\bin\pacman.exe')) { return $candidate }
    }
    return $null
}

# The only supported toolchain: MSYS2 CLANG64, as in the reference ports (the video core needs it).
$script:Toolchains = [ordered]@{
    clang64 = @{ Dir = 'clang64'; Compiler = 'clang.exe'; Package = 'mingw-w64-clang-x86_64' }
}
# Needed to build the loader, runtime and video core.
$script:BuildTools = @('clang.exe', 'cmake.exe', 'ninja.exe', 'pkgconf.exe', 'SDL3.dll', 'glslang.exe', 'vulkan-1.dll', 'libfreetype-6.dll')
$script:Clang64Packages = 'mingw-w64-clang-x86_64-{toolchain,cmake,ninja,pkgconf,sdl3,freetype} ' +
    'mingw-w64-clang-x86_64-{vulkan-headers,vulkan-loader,vulkan-memory-allocator,glslang} ' +
    'mingw-w64-clang-x86_64-{fmt,boost,robin-map,xxhash,libpng,zydis,spirv-tools,spirv-headers,spirv-cross}'

function Get-ToolchainStatus([string]$Name) {
    $info = $script:Toolchains[$Name]
    $root = Get-Msys2Root
    $status = @{ Name = $Name; Ready = $false; Bin = $null; Missing = @() }
    if (-not $root) { $status.Missing = @('MSYS2'); return $status }
    $bin = Join-Path $root "$($info.Dir)\bin"
    $status.Bin = $bin
    foreach ($tool in $script:BuildTools) {
        if (-not (Test-Path -LiteralPath (Join-Path $bin $tool))) { $status.Missing += $tool }
    }
    $status.Ready = ($status.Missing.Count -eq 0)
    return $status
}

function Resolve-Toolchain([string]$Requested) {
    if ($Requested -and $Requested -ne 'auto') {
        $status = Get-ToolchainStatus $Requested
        if (-not $status.Ready) { Stop-Tool "Toolchain '$Requested' is incomplete (missing: $($status.Missing -join ', ')). Run tools\setup.ps1." }
        return $status
    }
    foreach ($name in $script:Toolchains.Keys) {
        $status = Get-ToolchainStatus $name
        if ($status.Ready) { return $status }
    }
    Stop-Tool 'MSYS2 CLANG64 toolchain or libraries missing. Run tools\setup.ps1 for what to install.'
}

# Provided by the graphics driver.
$script:SystemProvidedDlls = @('vulkan-1.dll')

function Get-Imports([string]$Path, [string]$Objdump) {
    $out = & $Objdump -p $Path
    if ($LASTEXITCODE -ne 0) { Stop-Tool "llvm-objdump failed on $Path" }
    foreach ($line in $out) { if ($line -match 'DLL Name:\s*(\S+)') { $Matches[1] } }
}

# The DLLs that $Exe loads from $Dir, directly or through each other; Windows' own DLLs are not in $Dir.
function Get-DllClosure([string]$Exe, [string]$Dir, [string]$Objdump) {
    $found = [ordered]@{}
    $queue = New-Object System.Collections.Generic.Queue[string]
    $queue.Enqueue($Exe)
    while ($queue.Count -gt 0) {
        foreach ($name in Get-Imports $queue.Dequeue() $Objdump) {
            $key = $name.ToLowerInvariant()
            if ($script:SystemProvidedDlls -contains $key -or $found.Contains($key)) { continue }
            $file = Join-Path $Dir $name
            if (Test-Path -LiteralPath $file -PathType Leaf) {
                $found[$key] = (Get-Item -LiteralPath $file).FullName
                $queue.Enqueue($found[$key])
            }
        }
    }
    return $found
}

function Get-FileSha256([string]$Path) {
    if (Get-Command Get-FileHash -ErrorAction SilentlyContinue) {
        return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    $sha = [Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($Path)
    try { return ([BitConverter]::ToString($sha.ComputeHash($stream)) -replace '-', '').ToLowerInvariant() }
    finally { $stream.Dispose(); $sha.Dispose() }
}

function Test-Sha256([string]$Path, [string]$Expected) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    return (Get-FileSha256 $Path) -ieq $Expected
}

# What differs between a staged folder and the ZIP made from it: every staged file must be an entry under $Name/ with the
# same bytes, and nothing else. Empty only when both hold files and all match.
function Compare-ReleaseStageWithZip([string]$Stage, [string]$ZipPath, [string]$Name) {
    $problems = New-Object System.Collections.Generic.List[string]
    if (-not (Test-Path -LiteralPath $ZipPath -PathType Leaf)) { return @("missing ZIP: $ZipPath") }
    if (-not (Test-Path -LiteralPath $Stage -PathType Container)) { return @("missing stage: $Stage") }
    $base = [IO.Path]::GetFullPath($Stage).TrimEnd('\', '/')
    $staged = New-Object 'System.Collections.Generic.Dictionary[string,string]' ([StringComparer]::Ordinal)
    foreach ($file in Get-ChildItem -LiteralPath $base -Recurse -File -Force) {
        $staged[$file.FullName.Substring($base.Length + 1).Replace('\', '/')] = $file.FullName
    }
    if ($staged.Count -eq 0) { return @("the stage holds no files: $Stage") }
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    $archive = [IO.Compression.ZipFile]::OpenRead($ZipPath)
    try {
        foreach ($entry in $archive.Entries) {
            $full = $entry.FullName
            if ($full -match '^[\\/]|\.\.|:|\\') { $problems.Add("unsafe ZIP entry: $full"); continue }
            if (-not $full.StartsWith("$Name/", [StringComparison]::Ordinal)) { $problems.Add("ZIP entry outside $Name/: $full"); continue }
            $relative = $full.Substring($Name.Length + 1)
            if (-not $seen.Add($relative)) { $problems.Add("duplicate ZIP entry: $relative"); continue }
            if (-not $staged.ContainsKey($relative)) { $problems.Add("not in the stage: $relative"); continue }
            if ($entry.Length -ne (Get-Item -LiteralPath $staged[$relative]).Length) { $problems.Add("size differs: $relative"); continue }
            $stream = $entry.Open()
            $sha = [Security.Cryptography.SHA256]::Create()
            try { $hash = ([BitConverter]::ToString($sha.ComputeHash($stream)) -replace '-', '').ToLowerInvariant() }
            finally { $stream.Dispose(); $sha.Dispose() }
            if ($hash -ne (Get-FileSha256 $staged[$relative])) { $problems.Add("content differs: $relative") }
        }
    } finally { $archive.Dispose() }
    foreach ($relative in $staged.Keys) {
        if (-not $seen.Contains($relative)) { $problems.Add("missing from the ZIP: $relative") }
    }
    return $problems.ToArray()
}

# The version a built binary tells the lobby (src/net/online_version.cpp, kPortVersionMarker) against $Version.
# Returns $null when it is exactly $Version, or an error description.
function Test-PortVersionMarker([byte[]]$Bytes, [string]$Version, [string]$Name) {
    $text = [Text.Encoding]::GetEncoding(28591).GetString($Bytes)
    $found = @([regex]::Matches($text, 'DCP_PORT_VERSION=([0-9A-Za-z.+-]+)\x00') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
    if ($found.Count -eq 0) { return "$Name carries no port version marker (built from older sources?)" }
    if ($found.Count -ne 1 -or $found[0] -ne $Version) {
        return "$Name tells the lobby version $($found -join ', '), CMakeLists.txt says $Version (a stale build was packaged)"
    }
    return $null
}

function Read-AnglePin([string]$Descriptor = (Join-Path $script:RepoRoot 'gpu\angle-runtime.txt')) {
    $pin = @{ Files = @(); Needs = @() }
    foreach ($line in Get-Content -LiteralPath $Descriptor) {
        if ($line -match '^\s*(#|$)') { continue }
        $fields = -split $line
        if ($fields[0] -eq 'file') { $pin.Files += @{ Member = $fields[1]; Name = ($fields[1] -split '/')[-1]; Sha256 = $fields[2] } }
        elseif ($fields[0] -eq 'needs') { $pin.Needs += $fields[1] }
        else { $pin[$fields[0]] = $fields[1] }
    }
    foreach ($key in 'revision', 'version', 'package', 'url', 'sha256') {
        if (-not $pin[$key]) { throw "$Descriptor has no $key" }
    }
    if ($pin.Files.Count -eq 0) { throw "$Descriptor lists no files" }
    return $pin
}

function Get-AngleDlls($Pin) { @($Pin.Files | Where-Object { $_.Name -like '*.dll' }) }

function Test-AngleRuntimeCurrent($Pin, [string]$Runtime) {
    foreach ($file in $Pin.Files) {
        if (-not (Test-Sha256 (Join-Path $Runtime $file.Name) $file.Sha256)) { return $false }
    }
    return $true
}

# A file matching its pinned SHA-256 is the whole answer; anything else is replaced only by a download that matches.
function Get-PinnedDownload([string]$Url, [string]$Sha256, [string]$Path, [string]$Label) {
    if (Test-Sha256 $Path $Sha256) { return $Path }
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Force }
    Write-Step "Fetching $Label"
    $part = "$Path.part"
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $client = New-Object System.Net.WebClient
    try { $client.DownloadFile($Url, $part) }
    catch { throw "$Label could not be downloaded from ${Url}: $($_.Exception.Message)" }
    finally { $client.Dispose() }
    if (-not (Test-Sha256 $part $Sha256)) {
        $actual = Get-FileSha256 $part
        Remove-Item -LiteralPath $part -Force
        throw "$(Split-Path $Path -Leaf) does not match its pinned SHA-256: expected $Sha256, got $actual"
    }
    Move-Item -LiteralPath $part $Path
    return $Path
}

function Get-AngleArchive($Pin, [string]$Dir) {
    return Get-PinnedDownload $Pin.url $Pin.sha256 (Join-Path $Dir $Pin.package) "ANGLE $($Pin.version)"
}

function Expand-AngleArchive($Pin, [string]$Archive, [string]$Dir, [string]$Runtime, [string]$CMake) {
    $temporary = Join-Path $Dir 'extract'
    foreach ($folder in $temporary, $Runtime) {
        if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force }
    }
    New-Item -ItemType Directory -Force -Path $temporary | Out-Null
    Push-Location $temporary
    try {
        & $CMake -E tar xf $Archive @($Pin.Files | ForEach-Object { $_.Member })
        if ($LASTEXITCODE -ne 0) { throw "cmake could not extract $($Pin.package)" }
    }
    finally { Pop-Location }
    New-Item -ItemType Directory -Force -Path $Runtime | Out-Null
    foreach ($file in $Pin.Files) {
        $extracted = Join-Path $temporary $file.Member.Replace('/', '\')
        if (-not (Test-Sha256 $extracted $file.Sha256)) {
            Remove-Item -LiteralPath $Runtime -Recurse -Force
            throw "$($file.Member) in $($Pin.package) does not match its pinned SHA-256"
        }
        Move-Item -LiteralPath $extracted (Join-Path $Runtime $file.Name)
    }
    Remove-Item -LiteralPath $temporary -Recurse -Force
}

# Files that already match their pinned hashes are the whole answer: no network, so an offline rebuild works.
function Update-AngleRuntime([string]$Descriptor = (Join-Path $script:RepoRoot 'gpu\angle-runtime.txt'),
                             [string]$CacheRoot = (Join-Path $script:RepoRoot 'cache\deps'), [string]$CMake = 'cmake') {
    $pin = Read-AnglePin $Descriptor
    $dir = Join-Path $CacheRoot "angle\$($pin.version)"
    $runtime = Join-Path $dir 'runtime'
    if (Test-AngleRuntimeCurrent $pin $runtime) { return $runtime }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    Expand-AngleArchive $pin (Get-AngleArchive $pin $dir) $dir $runtime $CMake | Out-Null
    return $runtime
}

function Sync-AngleRuntime([string]$ToolBin) {
    try { return Update-AngleRuntime -CMake (Join-Path $ToolBin 'cmake.exe') }
    catch { Stop-Tool $_.Exception.Message }
}

function Copy-IfChanged([string]$Source, [string]$TargetDir) {
    $target = Join-Path $TargetDir (Split-Path $Source -Leaf)
    if ((Test-Path -LiteralPath $target) -and
        (Get-FileSha256 $target) -eq (Get-FileSha256 $Source)) { return }
    Copy-Item -LiteralPath $Source $target -Force
}

# What is wrong with ANGLE in $Dir: every import must be a pinned file beside it or part of Windows, so that nothing
# depends on what PATH happens to hold.
function Get-AngleRuntimeProblems([string]$Dir, $Pin, [scriptblock]$Imports) {
    $problems = @()
    $queue = New-Object System.Collections.Generic.Queue[string]
    foreach ($file in Get-AngleDlls $Pin) {
        $path = Join-Path $Dir $file.Name
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { $problems += "missing DLL: $($file.Name)"; continue }
        if (-not (Test-Sha256 $path $file.Sha256)) { $problems += "stale ANGLE file: $($file.Name) differs from gpu\angle-runtime.txt" }
        $queue.Enqueue($path)
    }
    foreach ($name in $Pin.Needs) {
        if (-not (Test-Path -LiteralPath (Join-Path $Dir $name) -PathType Leaf)) { $problems += "missing DLL: $name" }
    }
    $seen = @{}
    while ($queue.Count -gt 0) {
        $path = $queue.Dequeue()
        foreach ($name in & $Imports $path) {
            $key = $name.ToLowerInvariant()
            if ($seen.ContainsKey($key) -or $key -eq (Split-Path $path -Leaf).ToLowerInvariant()) { continue }
            $seen[$key] = $true
            $beside = Join-Path $Dir $name
            if (Test-Path -LiteralPath $beside -PathType Leaf) { $queue.Enqueue($beside); continue }
            if ($key -match '^(api-ms-win-|ext-ms-)' -or (Test-Path -LiteralPath (Join-Path $env:SystemRoot "System32\$name"))) { continue }
            $problems += "missing DLL: $name, needed by $(Split-Path $path -Leaf)"
        }
    }
    return $problems
}

# A development run needs nothing on PATH either: everything the game loads sits beside it, as in a release.
function Install-GameRuntime([string]$Exe, [string]$Runtime, [string]$ToolBin) {
    $objdump = Join-Path $ToolBin 'llvm-objdump.exe'
    $bin = Split-Path $Exe -Parent
    $pin = Read-AnglePin
    foreach ($dll in (Get-DllClosure $Exe $ToolBin $objdump).Values) { Copy-IfChanged $dll $bin }
    foreach ($file in Get-AngleDlls $pin) {
        $dll = Join-Path $Runtime $file.Name
        Copy-IfChanged $dll $bin
        foreach ($needed in (Get-DllClosure $dll $ToolBin $objdump).Values) { Copy-IfChanged $needed $bin }
    }
    $problems = @(Get-AngleRuntimeProblems $bin $pin { param($path) Get-Imports $path $objdump })
    if ($problems.Count -gt 0) { Stop-Tool ($problems -join '; ') }
}

# Content fingerprint of a dependency's patch set: empty when it has none.
function Get-PatchFingerprint($files) {
    if (-not $files -or $files.Count -eq 0) { return '' }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $text = New-Object System.Text.StringBuilder
        foreach ($file in $files) {
            $hex = [System.BitConverter]::ToString($sha.ComputeHash([System.IO.File]::ReadAllBytes($file.FullName))).Replace('-', '')
            [void]$text.Append($file.Name).Append(':').Append($hex).Append("`n")
        }
        $hash = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($text.ToString()))
        return [System.BitConverter]::ToString($hash).Replace('-', '')
    } finally {
        $sha.Dispose()
    }
}

# Fetches the pinned sources in a deps.txt (default gpu\deps.txt; paths are relative to gpu\) that are missing, at another commit or with a different patch set, then
# applies gpu\patches. The stamp holds the commit and, when the dependency is patched, its patch fingerprint.
function Sync-GpuDependencies([string]$Descriptor = (Join-Path $script:RepoRoot 'gpu\deps.txt')) {
    $git = Get-Command git -ErrorAction SilentlyContinue
    if (-not $git) { Stop-Tool 'git is needed to fetch the video core dependencies (gpu\deps.txt).' }
    $gpu = Join-Path $script:RepoRoot 'gpu'
    foreach ($line in Get-Content -LiteralPath $Descriptor) {
        if ($line -match '^\s*(#|$)') { continue }
        $path, $url, $commit = -split $line
        $dir = Join-Path $gpu $path
        $stamp = Join-Path $dir '.dcp_commit'
        $patch_dir = Join-Path $gpu ('patches\' + (Split-Path $path -Leaf))
        $patches = @(Get-ChildItem -LiteralPath $patch_dir -Filter '*.patch' -File -ErrorAction SilentlyContinue |
            Sort-Object Name)
        $fingerprint = Get-PatchFingerprint $patches
        $expected = if ($fingerprint) { "$commit`n$fingerprint" } else { $commit }
        if ((Test-Path -LiteralPath $stamp) -and (Get-Content -LiteralPath $stamp -Raw).Trim() -eq $expected) { continue }
        Write-Step "Fetching $path ($($commit.Substring(0, 7)))"
        if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        & git -C $dir init --quiet
        & git -C $dir fetch --quiet --depth 1 $url $commit
        if ($LASTEXITCODE -ne 0) { Stop-Tool "git fetch failed for $url" }
        & git -C $dir -c advice.detachedHead=false -c core.autocrlf=false checkout --quiet FETCH_HEAD
        if (Test-Path -LiteralPath (Join-Path $dir '.gitmodules')) {
            & git -C $dir submodule update --quiet --init --recursive --depth 1
            if ($LASTEXITCODE -ne 0) { Stop-Tool "submodules of $path failed" }
        }
        foreach ($patch in $patches) {
            & git -C $dir -c core.autocrlf=false apply $patch.FullName
            if ($LASTEXITCODE -ne 0) { Stop-Tool "patch $($patch.Name) does not apply to $path" }
        }
        [System.IO.File]::WriteAllText($stamp, $expected, [System.Text.Encoding]::ASCII)
    }
}
