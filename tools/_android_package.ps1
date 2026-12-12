# The dependency rules of the Android package validator (tools\build-android.ps1); dot-sourced by it and by its tests.

# Libraries the Android system provides at the minimum API level (the NDK's public sysroot stubs of API 30).
$script:AndroidSystemLibraries = @('libaaudio.so', 'libandroid.so', 'libEGL.so', 'libGLESv3.so', 'libjnigraphics.so', 'liblog.so', 'libdl.so', 'libm.so', 'libc.so', 'libz.so')

# NEEDED names that neither the system nor the APK provides; the APK's entries are its zip paths.
function Get-UnpackagedNeededLibraries([string[]]$Needed, [string[]]$Entries, [string]$Abi) {
    @($Needed | Where-Object { $_ -notin $script:AndroidSystemLibraries -and $Entries -notcontains "lib/$Abi/$_" })
}

# Allowlisted system libraries with no stub in the sysroot directory for the minimum API level.
function Get-MissingSystemStubs([string]$StubDirectory) {
    @($script:AndroidSystemLibraries | Where-Object { -not (Test-Path -LiteralPath (Join-Path $StubDirectory $_) -PathType Leaf) })
}

# Unique per build: its UTC time, the commit and whether tracked files had local changes. The Java code
# (BuildConfig.DCP_BUILD_FINGERPRINT) and the native library (dcp_build_fingerprint.h) both carry it.
function New-BuildFingerprint([datetime]$Utc, [string]$Commit, [bool]$LocalChanges) {
    $c = if ($Commit -match '^[0-9a-f]{7,40}$') { $Commit } else { 'nocommit' }
    '{0}-{1}{2}' -f $Utc.ToString('yyyyMMdd-HHmmss', [Globalization.CultureInfo]::InvariantCulture), $c, $(if ($LocalChanges) { '+local' } else { '' })
}

function Get-FingerprintHeader([string]$Fingerprint) {
    if ($Fingerprint -notmatch '^[A-Za-z0-9._+-]+$') { throw "unexpected characters in the build fingerprint: $Fingerprint" }
    "// Written by tools/build-android.ps1 before each build.`n#define DCP_BUILD_FINGERPRINT `"$Fingerprint`"`n"
}

# Stable capability identity embedded in gpu/shim/dcpgpu.cpp (.rodata); absent from CPU-only builds.
$script:AndroidVideoCoreCapability = 'DCP_CAPABILITY:VIDEO_CORE=vulkan-shadps4-v1'

# Whether an ASCII string is embedded in a library or a dex file.
function Test-BytesContain([byte[]]$Bytes, [string]$Text) {
    if (-not $Text) { return $false }
    return [Text.Encoding]::GetEncoding(28591).GetString($Bytes).Contains($Text)
}

# Validates whether the packaged native library matches the requested video core mode (-Gpu vs CPU-only).
# Returns $null when valid, or an error description when invalid.
function Test-VideoCorePackage([byte[]]$NativeBytes, [bool]$GpuRequested) {
    $hasVideoCore = Test-BytesContain $NativeBytes $script:AndroidVideoCoreCapability
    if ($GpuRequested) {
        if (-not $hasVideoCore) {
            return "libdcp_android.so was built without the video core (missing capability identity $($script:AndroidVideoCoreCapability))"
        }
    } elseif ($hasVideoCore) {
        return 'libdcp_android.so holds the video core although -Gpu was not given (a stale native library)'
    }
    return $null
}

$script:AdrenotoolsHooks = @('libhook_impl.so', 'libmain_hook.so')

# libadrenotools (Turnip loading) is linked and its hooks packaged exactly when an arm64 -Gpu build asks for it.
function Test-AdrenotoolsPackage([byte[]]$NativeBytes, [string[]]$Entries, [string]$Abi, [bool]$Expected) {
    $linked = Test-BytesContain $NativeBytes 'adrenotools-libvulkan'
    $hooks = @($script:AdrenotoolsHooks | Where-Object { $Entries -contains "lib/$Abi/$_" })
    if ($Expected) {
        if (-not $linked) { return 'libdcp_android.so was built without libadrenotools (Turnip loading)' }
        $missing = @($script:AdrenotoolsHooks | Where-Object { $hooks -notcontains $_ })
        if ($missing.Count) { return "the APK lacks the libadrenotools hooks: $($missing -join ', ')" }
    } elseif ($linked -or $hooks.Count) {
        return 'the package holds libadrenotools although this build does not use it (a stale native library or hook)'
    }
    return $null
}

# android\turnip-driver.txt: the Turnip package an arm64 -Gpu build bundles.
function Read-TurnipPin([string]$Descriptor) {
    $pin = @{ Needs = @() }
    foreach ($line in Get-Content -LiteralPath $Descriptor) {
        if ($line -match '^\s*(#|$)') { continue }
        $key, $value = $line.Trim() -split '\s+', 2
        if ($key -eq 'needs') { $pin.Needs += $value } else { $pin[$key] = $value }
    }
    foreach ($key in 'version', 'tag', 'package', 'url', 'sha256', 'library', 'library-sha256', 'min-api', 'generations') {
        if (-not $pin[$key]) { throw "$Descriptor has no $key" }
    }
    foreach ($key in 'package', 'library') {
        if ($pin[$key] -notmatch '^[A-Za-z0-9_][A-Za-z0-9._-]*$') { throw "${Descriptor}: $key is not a plain file name" }
    }
    return $pin
}

# $null for an ELF64 little-endian AArch64 shared object whose LOAD segments are 16 KiB-aligned, else why not.
function Test-AndroidDriverElf([byte[]]$Bytes) {
    if ($Bytes.Length -lt 64 -or $Bytes[0] -ne 0x7f -or $Bytes[1] -ne 0x45 -or $Bytes[2] -ne 0x4c -or $Bytes[3] -ne 0x46) { return 'not an ELF file' }
    if ($Bytes[4] -ne 2 -or $Bytes[5] -ne 1) { return 'not a 64-bit little-endian ELF file' }
    if ([BitConverter]::ToUInt16($Bytes, 18) -ne 183) { return 'not an AArch64 library' }
    if ([BitConverter]::ToUInt16($Bytes, 16) -ne 3) { return 'not a shared library' }
    $table = [BitConverter]::ToUInt64($Bytes, 32)
    $size = [BitConverter]::ToUInt16($Bytes, 54)
    $count = [BitConverter]::ToUInt16($Bytes, 56)
    if ($size -lt 56 -or $table -lt 64 -or $table + $size * $count -gt $Bytes.Length) { return 'damaged ELF program headers' }
    $loads = 0
    for ($i = 0; $i -lt $count; $i++) {
        $header = [int]($table + $i * $size)
        if ([BitConverter]::ToUInt32($Bytes, $header) -ne 1) { continue }
        $loads++
        if ([BitConverter]::ToUInt64($Bytes, $header + 48) -lt 0x4000) { return 'LOAD segments are not 16 KiB-aligned' }
    }
    if (-not $loads) { return 'no LOAD segment' }
    return $null
}

function Read-ZipEntryBytes($Zip, [string]$Name) {
    $entry = $Zip.GetEntry($Name)
    if (-not $entry) { return $null }
    $buffer = New-Object IO.MemoryStream
    $stream = $entry.Open()
    try { $stream.CopyTo($buffer) } finally { $stream.Dispose() }
    return ,$buffer.ToArray()
}

function Get-BytesSha256([byte[]]$Bytes) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash($Bytes)) -replace '-', '').ToLowerInvariant() }
    finally { $sha.Dispose() }
}

# What the archive holds must be what the descriptor and the in-app installer expect; nothing in it is executed.
function Test-TurnipPackage([string]$Archive, $Pin) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        $nested = @($zip.Entries | Where-Object { $_.FullName -match '[/\\:]' })
        if ($nested.Count) { return "the Turnip package has an entry outside its root: $($nested[0].FullName)" }
        $metaBytes = Read-ZipEntryBytes $zip 'meta.json'
        if ($null -eq $metaBytes) { return 'the Turnip package has no meta.json' }
        try { $meta = [Text.Encoding]::UTF8.GetString($metaBytes) | ConvertFrom-Json }
        catch { return 'the Turnip package meta.json is not valid JSON' }
        $declared = @{}
        foreach ($property in $meta.PSObject.Properties) { $declared[$property.Name] = "$($property.Value)" }
        if ($declared['libraryName'] -cne $Pin['library']) { return "the Turnip package names '$($declared['libraryName'])', not $($Pin['library'])" }
        if ($declared['minApi'] -ne $Pin['min-api']) { return "the Turnip package needs API '$($declared['minApi'])', the descriptor says $($Pin['min-api'])" }
        $library = Read-ZipEntryBytes $zip $Pin['library']
        if ($null -eq $library) { return "the Turnip package lacks $($Pin['library'])" }
        if ((Get-BytesSha256 $library) -ne $Pin['library-sha256']) { return "$($Pin['library']) does not match its pinned SHA-256" }
        $elf = Test-AndroidDriverElf $library
        if ($elf) { return "$($Pin['library']): $elf" }
        return $null
    } finally { $zip.Dispose() }
}

# The APK carries the verified package and its descriptor exactly when the build loads Turnip.
function Test-TurnipAssets([string[]]$Entries, [string]$PackageSha256, $Pin, [bool]$Expected) {
    $assets = @($Entries | Where-Object { $_ -like 'assets/turnip/*' })
    if (-not $Expected) {
        if ($assets.Count) { return "the package holds a Turnip driver although this build cannot load it: $($assets -join ', ')" }
        return $null
    }
    foreach ($name in 'assets/turnip/turnip-driver.txt', "assets/turnip/$($Pin['package'])", 'assets/licenses/turnip/Mesa-Turnip-LICENSE.txt') {
        if ($Entries -notcontains $name) { return "the APK lacks $name" }
    }
    if ($assets.Count -ne 2) { return "unexpected files in assets/turnip: $($assets -join ', ')" }
    if ($PackageSha256 -ne $Pin['sha256']) { return 'the Turnip package in the APK does not match its pinned SHA-256' }
    return $null
}

# Validates that both libdcp_android.so and at least one classes*.dex carry the current build fingerprint.
# Returns $null when valid, or an error description when stale/mismatched.
function Test-PackageFingerprints([byte[]]$NativeBytes, [object[]]$DexBuffers, [string]$BuildFingerprint) {
    if (-not (Test-BytesContain $NativeBytes $BuildFingerprint)) {
        return "libdcp_android.so does not carry this build's fingerprint $BuildFingerprint (a stale native library was packaged)"
    }
    $dexCarries = $false
    foreach ($dex in @($DexBuffers)) {
        if ($dex -and (Test-BytesContain ([byte[]]$dex) $BuildFingerprint)) {
            $dexCarries = $true
            break
        }
    }
    if (-not $dexCarries) {
        return "the Java code does not carry this build's fingerprint $BuildFingerprint (stale classes were packaged)"
    }
    return $null
}

# The MSYS2 tools tools/build-openssl-android.sh requires, by the pacman package that provides them.
$script:OpensslMsysPackages = [ordered]@{
    'bash' = @('bash', 'sh'); 'coreutils' = @('head', 'tail', 'sort', 'uniq', 'cut', 'tr', 'uname', 'dirname', 'basename',
        'mkdir', 'rmdir', 'cp', 'mv', 'rm', 'cat', 'ln', 'chmod', 'ls', 'echo', 'printf', 'touch')
    'sed' = @('sed'); 'grep' = @('grep'); 'gawk' = @('awk'); 'findutils' = @('find', 'xargs'); 'diffutils' = @('cmp')
    'perl' = @('perl'); 'make' = @('make'); 'msys2-runtime' = @('cygpath')
}

# The packages to install for the tools missing under an MSYS2 root.
function Get-MissingMsysPackages([string]$Msys) {
    @($script:OpensslMsysPackages.Keys | Where-Object {
        @($script:OpensslMsysPackages[$_] | Where-Object { -not $Msys -or -not (Test-Path -LiteralPath (Join-Path $Msys "usr/bin/$_.exe") -PathType Leaf) }).Count
    })
}

# Runs a script in an MSYS2 login shell, as the other ports do: /etc/profile puts /usr/bin first in this process's PATH.
# The Windows environment is restored; returns the exit code.
function Invoke-MsysScript([string]$Msys, [string]$Script, [string[]]$Arguments) {
    $saved = @{ MSYSTEM = $env:MSYSTEM; CHERE_INVOKING = $env:CHERE_INVOKING }
    $env:MSYSTEM = 'MSYS'
    $env:CHERE_INVOKING = '1'
    try { return Invoke-Logged (Join-Path $Msys 'usr\bin\bash.exe') (@('-l', ($Script -replace '\\', '/')) + $Arguments) }
    finally {
        foreach ($name in $saved.Keys) {
            if ($null -eq $saved[$name]) { Remove-Item "env:$name" -ErrorAction SilentlyContinue } else { Set-Item "env:$name" $saved[$name] }
        }
    }
}

# The static OpenSSL libraries the native library links: libcrypto for the launcher's crypto, libssl for TLS online.
$script:OpensslLibraries = @('libcrypto.a', 'libssl.a')

# An OpenSSL tree is reused only when it holds every library and was built from the same inputs.
function Test-OpensslCurrent([string]$Tree, [string[]]$InputLines) {
    $stamp = Join-Path $Tree 'dcp-openssl-build.txt'
    foreach ($library in $script:OpensslLibraries) {
        if (-not (Test-Path -LiteralPath (Join-Path $Tree $library) -PathType Leaf)) { return $false }
    }
    return (Test-Path -LiteralPath $stamp -PathType Leaf) -and
        "$(Get-Content -LiteralPath $stamp -Raw)".Trim() -eq ($InputLines -join "`n")
}

# Whether an OpenSSL source tree's VERSION.dat is the pinned final release. Returns $null when it is, or the reason.
function Test-OpensslVersion([string]$VersionFile, [string]$Version) {
    if (-not (Test-Path -LiteralPath $VersionFile -PathType Leaf)) { return "no VERSION.dat in the OpenSSL tree" }
    $fields = @{}
    foreach ($line in Get-Content -LiteralPath $VersionFile) {
        if ($line -match '^\s*([A-Z_]+)\s*=\s*"?([^"]*)"?\s*$') { $fields[$Matches[1]] = $Matches[2] }
    }
    $found = '{0}.{1}.{2}' -f $fields['MAJOR'], $fields['MINOR'], $fields['PATCH']
    if ($found -ne $Version) { return "the OpenSSL tree is version $found, not the pinned $Version" }
    if ($fields['PRE_RELEASE_TAG']) { return "the OpenSSL tree is a pre-release ($($fields['PRE_RELEASE_TAG']))" }
    return $null
}

# Only an arm64-v8a Release with FEXCore and the video core, signed once by the pinned release certificate, is public.
function Get-PublicApkError([string]$Configuration, [string]$Abi, [bool]$Fex, [bool]$Gpu, [int]$SignerExitCode,
    [string]$SignerOutput, [string]$PinnedDigest) {
    if ($Configuration -ne 'Release') { return 'a Debug APK is never a public artifact' }
    if ($Abi -ne 'arm64-v8a') { return "the $Abi package is a development package, never a public artifact" }
    if (-not $Fex -or -not $Gpu) { return 'a public APK needs -Fex and -Gpu' }
    if ($SignerExitCode -ne 0) { return 'the APK is not signed (apksigner verify failed); an unsigned APK is never a public artifact' }
    if ($SignerOutput -notmatch '(?m)^Verified using v[23] scheme \(APK Signature Scheme v[23]\): true\s*$') {
        return 'the APK has no APK Signature Scheme v2 or v3 signature'
    }
    $subjects = @([regex]::Matches($SignerOutput, '(?m)^Signer #\d+ certificate DN: (.+?)\s*$') | ForEach-Object { $_.Groups[1].Value })
    if ($subjects.Count -ne 1) { return "the APK has $($subjects.Count) signer certificates; a public APK has exactly one" }
    if ($subjects[0] -match '(?i)(^|,\s*)CN=Android Debug(,|$)') { return 'the APK is signed with an Android debug key, not the release key' }
    $digests = @([regex]::Matches($SignerOutput, '(?m)^Signer #\d+ certificate SHA-256 digest: ([0-9a-fA-F]{64})\s*$') | ForEach-Object { $_.Groups[1].Value.ToLowerInvariant() })
    if ($digests.Count -ne 1) { return 'apksigner reported no certificate SHA-256 digest' }
    if (-not $PinnedDigest) { return "no release certificate is pinned in android\release-certificate.txt (this APK's certificate is $($digests[0]))" }
    if ($digests[0] -ne $PinnedDigest.ToLowerInvariant()) {
        return "the APK is signed by certificate $($digests[0]), not the pinned release certificate $PinnedDigest; Android would refuse it as an update"
    }
    return $null
}

# android\release-certificate.txt: the SHA-256 digest of the public release certificate (not a secret), or $null.
function Read-ReleaseCertificatePin([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    $lines = @(Get-Content -LiteralPath $Path | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith('#') })
    if ($lines.Count -eq 1 -and $lines[0] -match '^[0-9a-fA-F]{64}$') { return $lines[0].ToLowerInvariant() }
    if ($lines.Count -eq 0) { return $null }
    throw "$Path must hold one SHA-256 digest (64 hexadecimal characters)"
}

# An earlier build's output may be removed only when it is a file directly inside the output directory.
function Test-RemovableOutput([string]$Path, [string]$Directory) {
    if (-not $Path -or -not $Directory) { return $false }
    $full = [IO.Path]::GetFullPath($Path)
    $dir = [IO.Path]::GetFullPath($Directory).TrimEnd('\', '/')
    if ($dir.Length -le 3) { return $false }
    $parent = [IO.Path]::GetDirectoryName($full)
    return $parent -and $parent.Equals($dir, [StringComparison]::OrdinalIgnoreCase) -and
        [IO.Path]::GetFileName($full) -notin @('', '.', '..') -and -not (Test-Path -LiteralPath $full -PathType Container)
}

# One program with a finite wall-clock limit: its output lines and exit code, or TimedOut with the process (and what it
# started) stopped. Only the process started here is ever stopped.
function Invoke-BoundedProcess([string]$File, [string[]]$Arguments, [int]$TimeoutSeconds) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $File
    foreach ($argument in $Arguments) { $info.ArgumentList.Add($argument) }
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($info)
    $processId = $process.Id
    $out = $process.StandardOutput.ReadToEndAsync()
    $err = $process.StandardError.ReadToEndAsync()
    $finished = $process.WaitForExit($TimeoutSeconds * 1000)
    if (-not $finished) {
        try { $process.Kill($true) } catch { }
        $null = $process.WaitForExit(10000)
    }
    $lines = @(($out.GetAwaiter().GetResult() + "`n" + $err.GetAwaiter().GetResult()) -split "\r?\n" | Where-Object { $_ })
    [pscustomobject]@{ TimedOut = (-not $finished); ExitCode = $(if ($finished) { $process.ExitCode } else { $null }); Lines = $lines
                       Seconds = [Math]::Round($clock.Elapsed.TotalSeconds, 1); ProcessId = $processId }
}
