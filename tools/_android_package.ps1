# The dependency rules of the Android package validator (tools\build-android.ps1); dot-sourced by it and by its tests.

$script:FexCommit = 'f2b679f6028ce1c38875233aecfcf5d3f8ebecec'

function Get-GradleProperty([string]$Name) {
    $line = Get-Content -LiteralPath (Join-Path $script:RepoRoot 'android\gradle.properties') |
        Where-Object { $_ -match "^\s*$([regex]::Escape($Name))\s*=" } | Select-Object -First 1
    if (-not $line) { Stop-Tool "android\gradle.properties has no $Name" }
    return ($line -split '=', 2)[1].Trim()
}

function Test-FexCorePackage([byte[]]$NativeBytes) {
    if ((Test-BytesContain $NativeBytes 'FEXCore JIT (ARM64)') -and (Test-BytesContain $NativeBytes $script:FexCommit)) { return $null }
    return 'libdcp_android.so was built without the FEXCore backend, or not from the pinned commit'
}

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

# android\drivers\<id>.txt: one Vulkan driver package an arm64 -Gpu build bundles.
function Read-DriverPin([string]$Descriptor) {
    $pin = @{ Needs = @() }
    foreach ($line in Get-Content -LiteralPath $Descriptor) {
        if ($line -match '^\s*(#|$)') { continue }
        $key, $value = $line.Trim() -split '\s+', 2
        if ($key -eq 'needs') { $pin.Needs += $value } else { $pin[$key] = $value }
    }
    foreach ($key in 'id', 'role', 'name', 'version', 'family', 'experimental', 'gpus', 'source', 'corresponding-source',
        'tag', 'package', 'url', 'sha256', 'library', 'library-sha256', 'min-api', 'page-size', 'license') {
        if (-not $pin[$key]) { throw "$Descriptor has no $key" }
    }
    if ($pin.id -cnotmatch '^[a-z0-9][a-z0-9-]*$' -or [IO.Path]::GetFileNameWithoutExtension($Descriptor) -cne $pin.id) {
        throw "${Descriptor}: id '$($pin.id)' must be the file name, in lowercase letters, digits and dashes"
    }
    if ($pin.role -cnotin 'bundled', 'legacy', 'extra') { throw "${Descriptor}: role must be bundled, legacy or extra" }
    if ($pin.family -cnotin 'turnip', 'panvk') { throw "${Descriptor}: family must be turnip or panvk" }
    if ($pin.experimental -cnotin 'yes', 'no') { throw "${Descriptor}: experimental must be yes or no" }
    if ($pin['page-size'] -notin '4096', '16384') { throw "${Descriptor}: page-size must be 4096 or 16384" }
    if ($pin.family -eq 'turnip' -and $pin.generations -notmatch '^[678]( [678])*$') { throw "${Descriptor}: a Turnip package needs Adreno generations" }
    if ($pin.family -eq 'panvk' -and $pin.models -cnotmatch '^G\d+(-Ultra|-Premium|-Pro)?( G\d+(-Ultra|-Premium|-Pro)?)*$') { throw "${Descriptor}: a PanVK package needs its upstream's Mali models (G57 G610 ...)" }
    if ($pin.role -ne 'extra' -and $pin.family -ne 'turnip') { throw "${Descriptor}: only Turnip is chosen automatically" }
    if ($pin['min-api'] -notmatch '^\d+$') { throw "${Descriptor}: min-api is not a number" }
    # A package whose meta.json understates the API its library needs: min-api stays the real requirement.
    if ($pin['package-min-api'] -and ($pin['package-min-api'] -notmatch '^\d+$' -or [int]$pin['package-min-api'] -gt [int]$pin['min-api'])) {
        throw "${Descriptor}: package-min-api must be a number no newer than min-api"
    }
    if ($pin['memory-modes'] -and ($pin.family -ne 'turnip' -or $pin['memory-modes'] -cnotmatch '^(sysmem|gmem)( (sysmem|gmem))?$')) {
        throw "${Descriptor}: memory-modes are sysmem and gmem, for Turnip only"
    }
    foreach ($key in 'sysmem-gpus', 'experimental-gpus', 'suggest-gpus', 'auto-gpus') {
        if ($pin[$key] -and $pin[$key] -notmatch '^\d{3}( \d{3})*$') { throw "${Descriptor}: $key lists Adreno models (830 ...)" }
    }
    if ($pin['sysmem-gpus'] -and $pin['memory-modes'] -cnotmatch '\bsysmem\b') { throw "${Descriptor}: sysmem-gpus needs the sysmem memory mode" }
    if ($pin['auto-gpus']) {
        if ($pin.role -ne 'extra' -or $pin.family -ne 'turnip') { throw "${Descriptor}: only a Turnip driver chosen by hand can be loaded by Automatic on named GPUs" }
        foreach ($model in $pin['auto-gpus'] -split ' ') {
            if (@($pin['suggest-gpus'] -split ' ') -notcontains $model) { throw "${Descriptor}: auto-gpus names Adreno $model, which suggest-gpus does not" }
            if (@($pin['experimental-gpus'] -split ' ') -contains $model) { throw "${Descriptor}: auto-gpus names Adreno $model, which the driver calls experimental" }
        }
    }
    foreach ($key in 'sha256', 'library-sha256') {
        if ($pin[$key] -cnotmatch '^[0-9a-f]{64}$') { throw "${Descriptor}: $key is not a lowercase SHA-256" }
    }
    foreach ($key in 'package', 'library', 'license') {
        if ($pin[$key] -notmatch '^[A-Za-z0-9_][A-Za-z0-9._-]*$') { throw "${Descriptor}: $key is not a plain file name" }
    }
    if (-not $pin.Needs.Count) { throw "${Descriptor}: no needs lines (the library's DT_NEEDED)" }
    return $pin
}

# Every descriptor of android\drivers, by id: one Turnip for Automatic, one Turnip Legacy, any number chosen by hand.
function Read-DriverCatalog([string]$Directory) {
    $pins = @(Get-ChildItem -LiteralPath $Directory -Filter '*.txt' -File | Sort-Object Name | ForEach-Object { Read-DriverPin $_.FullName })
    foreach ($role in 'bundled', 'legacy') {
        $count = @($pins | Where-Object { $_.role -eq $role }).Count
        if ($count -ne 1) { throw "$Directory has $count drivers with role $role; exactly one is required" }
    }
    foreach ($key in 'package', 'library-sha256') {
        $dup = @($pins | Group-Object { $_[$key] } | Where-Object Count -gt 1)
        if ($dup.Count) { throw "$Directory bundles the same $key twice: $($dup[0].Name)" }
    }
    return ,$pins
}

# $null for an ELF64 little-endian AArch64 shared object whose LOAD segments fit $PageSize-byte pages, else why not.
function Test-AndroidDriverElf([byte[]]$Bytes, [uint64]$PageSize = 0x4000) {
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
        if ([BitConverter]::ToUInt64($Bytes, $header + 48) -lt $PageSize) { return "LOAD segments are not aligned for $PageSize-byte pages" }
    }
    if (-not $loads) { return 'no LOAD segment' }
    return $null
}

# The Android API level the library was compiled for (.note.android.ident), or 0 when it carries no such note.
function Get-AndroidNoteApi([byte[]]$Bytes) {
    $name = [Text.Encoding]::ASCII.GetBytes("Android`0")
    for ($at = 12; $at -le $Bytes.Length - 24; $at += 4) {
        if ($Bytes[$at] -ne 0x41 -or [BitConverter]::ToUInt32($Bytes, $at - 12) -ne 8 -or [BitConverter]::ToUInt32($Bytes, $at - 4) -ne 1) { continue }
        $match = $true
        for ($i = 1; $i -lt 8; $i++) { if ($Bytes[$at + $i] -ne $name[$i]) { $match = $false; break } }
        if ($match -and [BitConverter]::ToUInt32($Bytes, $at - 8) -ge 4) { return [int][BitConverter]::ToUInt32($Bytes, $at + 8) }
    }
    return 0
}

$script:BionicVersionApi = @{ LIBC_N = 24; LIBC_O = 26; LIBC_P = 28; LIBC_Q = 29; LIBC_R = 30; LIBC_S = 31; LIBC_T = 33; LIBC_U = 34; LIBC_V = 35; LIBC_W = 36 }

# The minimum Android version a library really needs must not exceed what its descriptor declares: the API it was
# compiled for and the newest Bionic symbol version it imports, and only the libraries the descriptor lists.
function Test-DriverLibrary($Pin, [string[]]$Needed, [string[]]$Versions, [int]$NoteApi) {
    $unexpected = @($Needed | Where-Object { $Pin.Needs -notcontains $_ })
    if (-not $Needed.Count -or $unexpected.Count) { return "$($Pin.library) has unexpected dependencies: $($unexpected -join ', ')" }
    $minApi = [int]$Pin['min-api']
    if ($NoteApi -gt $minApi) { return "$($Pin.library) was compiled for Android API $NoteApi, newer than its descriptor's $minApi" }
    foreach ($version in $Versions) {
        $api = $script:BionicVersionApi[$version]
        if ($null -eq $api -and $version -ne 'LIBC') { return "$($Pin.library) imports the unknown Bionic version $version" }
        if ($api -gt $minApi) { return "$($Pin.library) imports $version symbols (Android API $api), newer than its descriptor's $minApi" }
    }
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
function Test-DriverPackage([string]$Archive, $Pin) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        $nested = @($zip.Entries | Where-Object { $_.FullName -match '[/\\:]' })
        if ($nested.Count) { return "the package has an entry outside its root: $($nested[0].FullName)" }
        $metaBytes = Read-ZipEntryBytes $zip 'meta.json'
        if ($null -eq $metaBytes) { return 'the package has no meta.json' }
        try { $meta = [Text.Encoding]::UTF8.GetString($metaBytes) | ConvertFrom-Json }
        catch { return 'the package meta.json is not valid JSON' }
        $declared = @{}
        foreach ($property in $meta.PSObject.Properties) { $declared[$property.Name] = "$($property.Value)" }
        if ($declared['libraryName'] -cne $Pin['library']) { return "the package names '$($declared['libraryName'])', not $($Pin['library'])" }
        $metaApi = if ($Pin['package-min-api']) { $Pin['package-min-api'] } else { $Pin['min-api'] }
        if ($declared['minApi'] -ne $metaApi) { return "the package needs API '$($declared['minApi'])', the descriptor says $metaApi" }
        $text = "$($declared['name']) $($declared['description']) $($declared['author']) $($declared['backend']) $($Pin['library'])".ToLowerInvariant()
        $family = if ($text -match 'panvk|panfrost|panthor') { 'panvk' } elseif ($text -match 'turnip|freedreno') { 'turnip' } else { 'other' }
        if ($family -ne $Pin.family) { return "the package describes a $family driver, the descriptor says $($Pin.family)" }
        $library = Read-ZipEntryBytes $zip $Pin['library']
        if ($null -eq $library) { return "the package lacks $($Pin['library'])" }
        if ((Get-BytesSha256 $library) -ne $Pin['library-sha256']) { return "$($Pin['library']) does not match its pinned SHA-256" }
        $elf = Test-AndroidDriverElf $library ([uint64]$Pin['page-size'])
        if ($elf) { return "$($Pin['library']): $elf" }
        $others = @($zip.Entries | Where-Object { $_.FullName -like '*.so' -and $_.FullName -cne $Pin['library'] })
        if ($others.Count) { return "the package holds libraries the descriptor does not pin: $($others.FullName -join ', ')" }
        return $null
    } finally { $zip.Dispose() }
}

# The APK carries every pinned package with its descriptor and license exactly when the build loads drivers.
function Test-DriverAssets([string[]]$Entries, [hashtable]$PackageSha256, $Pins, [bool]$Expected) {
    $assets = @($Entries | Where-Object { $_ -like 'assets/drivers/*' -or $_ -like 'assets/turnip/*' -or $_ -like 'assets/turnip-legacy/*' })
    if (-not $Expected) {
        if ($assets.Count) { return "the package holds a GPU driver although this build cannot load it: $($assets -join ', ')" }
        return $null
    }
    $known = @()
    foreach ($pin in $Pins) {
        $descriptor = "assets/drivers/$($pin.id)/driver.txt"
        $archive = "assets/drivers/$($pin.id)/$($pin.package)"
        $license = "assets/licenses/drivers/$($pin.license)"
        foreach ($name in $descriptor, $archive, $license) {
            if ($Entries -notcontains $name) { return "the APK lacks $name ($($pin.name) $($pin.version))" }
        }
        if ($PackageSha256[$pin.id] -ne $pin.sha256) { return "$($pin.name) in the APK does not match its pinned SHA-256" }
        $known += $descriptor, $archive
    }
    $unexpected = @($assets | Where-Object { $known -notcontains $_ })
    if ($unexpected.Count) { return "unexpected driver files in the APK: $($unexpected -join ', ')" }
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
    return Get-ReleaseSignatureError $SignerExitCode $SignerOutput $PinnedDigest
}

# apksigner's report of one APK: signed once, with v2 or v3, by the pinned release certificate.
function Get-ReleaseSignatureError([int]$SignerExitCode, [string]$SignerOutput, [string]$PinnedDigest) {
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

# The distinct license banners of sources that ship no license file; every .c and .h must carry one.
function Get-SourceLicenseHeaders([string]$Directory) {
    # Not -Include: Windows PowerShell ignores it with -LiteralPath.
    [string[]]$paths = @(Get-ChildItem -LiteralPath $Directory -Recurse -File |
            Where-Object { $_.Extension -in '.c', '.h' } | ForEach-Object { $_.FullName })
    if (-not $paths.Count) { throw 'no source files found to take the license from' }
    [Array]::Sort($paths, [StringComparer]::Ordinal)
    $headers = [System.Collections.Generic.List[string]]::new()
    foreach ($path in $paths) {
        $match = [regex]::Match([IO.File]::ReadAllText($path), '(?s)/\*=+\r?\n.*?=+\*/')
        if (-not $match.Success -or $match.Value -notmatch 'Copyright') {
            throw "$(Split-Path $path -Leaf) has no license header; check its terms before distributing"
        }
        $text = $match.Value -replace '\r', ''
        if (-not $headers.Contains($text)) { $headers.Add($text) }
    }
    return $headers.ToArray()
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

# The previous public APK and its SHA-256 are replaced only once the new copy is verified. Returns an error or $null.
function Publish-PublicApk([string]$Apk, [string]$Sha256, [string]$PublicApk) {
    $dist = Split-Path $PublicApk -Parent
    $publicSha = "$PublicApk.sha256"
    $newApk = "$PublicApk.new"
    $newSha = "$publicSha.new"
    foreach ($path in $PublicApk, $publicSha, $newApk, $newSha) {
        if (-not (Test-RemovableOutput $path $dist)) { return "refusing to write $path" }
    }
    New-Item -ItemType Directory -Force -Path $dist | Out-Null
    try {
        Copy-Item -LiteralPath $Apk -Destination $newApk -Force
        if ((Get-FileSha256 $newApk) -ne $Sha256) { return 'the copy of the APK in dist differs from the validated APK' }
        [IO.File]::WriteAllText($newSha, "$Sha256  $(Split-Path $PublicApk -Leaf)`n", [Text.UTF8Encoding]::new($false))
        Move-Item -LiteralPath $newApk -Destination $PublicApk -Force
        Move-Item -LiteralPath $newSha -Destination $publicSha -Force
        return $null
    } finally {
        foreach ($path in $newApk, $newSha) { if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path -Force } }
    }
}

# One program with a finite wall-clock limit: its output lines and exit code, or TimedOut with the process (and what it
# started) stopped. Only the process started here is ever stopped.
function Invoke-BoundedProcess([string]$File, [string[]]$Arguments, [int]$TimeoutSeconds) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $File
    # Windows PowerShell has no ArgumentList: one command line, quoted as the C runtime splits it.
    $info.Arguments = (@($Arguments) | ForEach-Object {
            if ($_ -match '[\s"]' -or $_ -eq '') { '"' + ($_ -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"' } else { $_ }
        }) -join ' '
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($info)
    try {
        $processId = $process.Id
        $out = $process.StandardOutput.ReadToEndAsync()
        $err = $process.StandardError.ReadToEndAsync()
        $finished = $process.WaitForExit($TimeoutSeconds * 1000)
        if (-not $finished) {
            # No Kill($true) in Windows PowerShell. taskkill only while ours still runs: the open handle keeps its id.
            try { $process.Kill($true) } catch {
                if (-not $process.HasExited) {
                    try { & (Join-Path $env:SystemRoot 'System32\taskkill.exe') /PID $processId /T /F 2>&1 | Out-Null } catch { }
                }
            }
            $null = $process.WaitForExit(10000)
        }
        # A process left holding a pipe must not turn the limit into an endless read.
        $null = [Threading.Tasks.Task]::WaitAll([Threading.Tasks.Task[]]@($out, $err), 10000)
        $text = foreach ($reader in $out, $err) { if ($reader.IsCompleted) { $reader.Result } }
        $lines = @(($text -join "`n") -split "\r?\n" | Where-Object { $_ })
        [pscustomobject]@{ TimedOut = (-not $finished); ExitCode = $(if ($finished) { $process.ExitCode } else { $null }); Lines = $lines
                           Seconds = [Math]::Round($clock.Elapsed.TotalSeconds, 1); ProcessId = $processId }
    } finally { $process.Dispose() }
}
