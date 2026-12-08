# tools\build-android.ps1's package rules without a build: system libraries, packaged libraries, the strict rejection of
# everything else, the API-level stub check, the build fingerprint and which earlier outputs may be removed (in the empty
# scratch directory given as the only argument).
param([Parameter(Mandatory = $true)][string]$Scratch)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\tools\_common.ps1')
. (Join-Path $PSScriptRoot '..\..\tools\_android_package.ps1')

$Scratch = [IO.Path]::GetFullPath($Scratch)
if (-not (Test-Path -LiteralPath $Scratch -PathType Container) -or @(Get-ChildItem -LiteralPath $Scratch -Force).Count) {
    Write-Output "FAIL  the scratch directory must exist and be empty: $Scratch"
    exit 2
}

$script:Failures = 0
function Test-Case([bool]$Ok, [string]$Name) {
    if ($Ok) { Write-Output "PASS  $Name" } else { Write-Output "FAIL  $Name"; $script:Failures++ }
}

$arm = 'arm64-v8a'
$packaged = @("lib/$arm/libdcp_android.so", "lib/$arm/libc++_shared.so")

function Get-Unpackaged([string[]]$Needed, [string[]]$Entries) {
    @(Get-UnpackagedNeededLibraries -Needed $Needed -Entries $Entries -Abi $arm)
}

$unpackaged = @(Get-Unpackaged @('libz.so', 'libc.so', 'libdl.so', 'libm.so', 'liblog.so', 'libandroid.so') $packaged)
Test-Case ($unpackaged.Count -eq 0) 'the zlib and Android system libraries need no APK entry'
Test-Case (@(Get-Unpackaged @('libz.so') @()).Count -eq 0) 'libz.so is accepted without being bundled'
Test-Case (@(Get-Unpackaged @('libc++_shared.so') $packaged).Count -eq 0) 'a packaged library is accepted'
Test-Case (((Get-Unpackaged @('libc++_shared.so') @()) -join ',') -eq 'libc++_shared.so') 'a library the APK lacks is reported'
Test-Case (((Get-Unpackaged @('libvulkan.so') $packaged) -join ',') -eq 'libvulkan.so') 'an unlisted system library is reported'
Test-Case (((Get-Unpackaged @('libz.so.1') @()) -join ',') -eq 'libz.so.1') 'only the exact libz.so name is allowed'
Test-Case (((Get-Unpackaged @('libfoo.so') @('lib/x86_64/libfoo.so')) -join ',') -eq 'libfoo.so') 'a library packaged for another ABI does not count'
Test-Case (((Get-Unpackaged @('libz.so', 'libfoo.so', 'libbar.so') @()) -join ',') -eq 'libfoo.so,libbar.so') 'every unknown library is reported, system ones are not'
Test-Case (@(Get-Unpackaged @() @()).Count -eq 0) 'no NEEDED entries is valid'

$stubs = Join-Path $Scratch 'api30'
New-Item -ItemType Directory -Path $stubs | Out-Null
$allStubs = @('libandroid.so', 'libjnigraphics.so', 'liblog.so', 'libdl.so', 'libm.so', 'libc.so', 'libz.so')
Test-Case (@(Get-MissingSystemStubs $stubs).Count -eq $allStubs.Count) 'an empty stub directory lacks every system library'
foreach ($name in $allStubs) { Set-Content -LiteralPath (Join-Path $stubs $name) -Value 'stub' -NoNewline }
Test-Case (@(Get-MissingSystemStubs $stubs).Count -eq 0) 'a complete API 30 stub directory passes'
Remove-Item -LiteralPath (Join-Path $stubs 'libz.so') -Force
Test-Case (((Get-MissingSystemStubs $stubs) -join ',') -eq 'libz.so') 'a missing libz.so stub is reported'
Test-Case (@(Get-MissingSystemStubs (Join-Path $Scratch 'absent')).Count -eq $allStubs.Count) 'a missing directory is reported, not treated as present'

$utc = [DateTime]::new(2026, 12, 7, 15, 4, 5, [DateTimeKind]::Utc)
Test-Case ((New-BuildFingerprint $utc '4c4915a1' $true) -eq '20261207-150405-4c4915a1+local') 'fingerprint: UTC time, commit and local changes'
Test-Case ((New-BuildFingerprint $utc '4c4915a1' $false) -eq '20261207-150405-4c4915a1') 'fingerprint: a clean tree has no +local'
Test-Case ((New-BuildFingerprint $utc '' $false) -eq '20261207-150405-nocommit') 'fingerprint: without git'
Test-Case ((New-BuildFingerprint $utc 'not a hash; rm' $false) -eq '20261207-150405-nocommit') 'fingerprint: a malformed commit is not embedded'
$header = Get-FingerprintHeader '20261207-150405-4c4915a1+local'
Test-Case ($header.Contains('#define DCP_BUILD_FINGERPRINT "20261207-150405-4c4915a1+local"') -and -not $header.Contains("`r")) 'fingerprint header: one define, LF'
$threw = $false
try { Get-FingerprintHeader 'bad"value' | Out-Null } catch { $threw = $true }
Test-Case $threw 'fingerprint header: a quote is refused'
$bytes = [byte[]](0, 1, 2) + [Text.Encoding]::ASCII.GetBytes('xx20261207-150405-4c4915a1+localyy') + [byte[]](0xff, 0)
Test-Case (Test-BytesContain $bytes '20261207-150405-4c4915a1+local') 'embedded fingerprint: found among binary bytes'
Test-Case (-not (Test-BytesContain $bytes '20261207-150405-4c4915a1+other')) 'embedded fingerprint: another build is not found'
Test-Case (-not (Test-BytesContain $bytes '')) 'embedded fingerprint: an empty one is never found'

$apkDir = Join-Path $Scratch 'apk'
New-Item -ItemType Directory -Path (Join-Path $apkDir 'sub') | Out-Null
$old = Join-Path $apkDir 'dragons-crown-pro-pc-android-arm64-v8a-debug.apk'
Set-Content -LiteralPath $old -Value 'old' -NoNewline
Test-Case (Test-RemovableOutput $old $apkDir) 'removable: a file directly in the output directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $apkDir 'sub') $apkDir)) 'removable: never a directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $apkDir 'sub\x.apk') $apkDir)) 'removable: never deeper than the output directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $Scratch 'x.apk') $apkDir)) 'removable: never outside the output directory'
Test-Case (-not (Test-RemovableOutput (Join-Path $apkDir '..\x.apk') $apkDir)) 'removable: a parent path is resolved and refused'
Test-Case (-not (Test-RemovableOutput $apkDir $apkDir)) 'removable: never the output directory itself'
Test-Case (-not (Test-RemovableOutput '' $apkDir) -and -not (Test-RemovableOutput $old '')) 'removable: never with an empty path'
Test-Case (-not (Test-RemovableOutput 'C:\x.apk' 'C:\')) 'removable: never a drive root'

# The Android video core compiles every source the desktop one names; only the desktop-only ones are left out.
$root = Join-Path $PSScriptRoot '..\..'
$desktop = Get-Content -LiteralPath (Join-Path $root 'gpu\CMakeLists.txt') -Raw
$android = Get-Content -LiteralPath (Join-Path $root 'android\native\gpu.cmake') -Raw
$common = [regex]::Match($desktop, '(?s)set\(COMMON\s(.*?)\)').Groups[1].Value
$library = [regex]::Match($desktop, '(?s)add_library\(dcpgpu STATIC(.*?)\)').Groups[1].Value
$sources = @([regex]::Matches("$common $library", '[\w./]+\.cpp') | ForEach-Object { $_.Value })
$loop = @([regex]::Match($android, '(?s)foreach \(name\s(.*?)\)').Groups[1].Value -split '\s+' | Where-Object { $_ })
$desktopOnly = @('decoder.cpp', 'imgui_impl_opengl3.cpp')
$absent = @($sources | Where-Object {
        $leaf = Split-Path $_ -Leaf
        $desktopOnly -notcontains $leaf -and -not $android.Contains($_) -and $loop -notcontains ($leaf -replace '\.cpp$', '')
    })
Test-Case ($sources.Count -ge 15 -and $absent.Count -eq 0) "video core: every desktop source is built on Android $($absent -join ', ')"

# Video core capability identity: independent of diagnostic wording, present in stripped GPU ELF, absent in CPU-only.
$elfHeader = [byte[]](0x7f, 0x45, 0x4c, 0x46, 0x02, 0x01, 0x01, 0x00, 0x00, 0xff, 0xfe)
$gpuNative = $elfHeader + [Text.Encoding]::ASCII.GetBytes("renamed milestone: first game flip`0$($script:AndroidVideoCoreCapability)`020261207-231634-4c4915a1+local`0") + [byte[]](0x00, 0xaa)
$cpuNative = $elfHeader + [Text.Encoding]::ASCII.GetBytes("FEXCore JIT (ARM64)`0GPU milestone: first guest flip presented`020261207-231634-4c4915a1+local`0") + [byte[]](0x00, 0xbb)
$staleNative = $elfHeader + [Text.Encoding]::ASCII.GetBytes("$($script:AndroidVideoCoreCapability)`020261207-210155-4c4915a1+local`0")
$dexMatch = [Text.Encoding]::ASCII.GetBytes("dex`020261207-231634-4c4915a1+local`0")
$dexStale = [Text.Encoding]::ASCII.GetBytes("dex`020261207-210155-4c4915a1+local`0")

Test-Case ($null -eq (Test-VideoCorePackage -NativeBytes $gpuNative -GpuRequested $true)) 'video core capability: GPU-enabled stripped library accepted even when diagnostic text changed'
Test-Case ($null -eq (Test-VideoCorePackage -NativeBytes $cpuNative -GpuRequested $false)) 'video core capability: CPU-only library accepted in CPU-only mode'
Test-Case ($null -ne (Test-VideoCorePackage -NativeBytes $cpuNative -GpuRequested $true)) 'video core capability: CPU-only library rejected when -Gpu is requested (even with old milestone text)'
Test-Case ($null -ne (Test-VideoCorePackage -NativeBytes $gpuNative -GpuRequested $false)) 'video core capability: stale GPU library rejected when -Gpu is not requested'
Test-Case ($null -ne (Test-VideoCorePackage -NativeBytes $elfHeader -GpuRequested $true)) 'video core capability: missing identity rejected when -Gpu is requested'

$adrenoNative = [Text.Encoding]::ASCII.GetBytes("ELF`0adrenotools-libvulkan`0")
$hookEntries = $packaged + @("lib/$arm/libhook_impl.so", "lib/$arm/libmain_hook.so")
Test-Case ($null -eq (Test-AdrenotoolsPackage -NativeBytes $adrenoNative -Entries $hookEntries -Abi $arm -Expected $true)) 'libadrenotools: linked library with both hooks accepted'
Test-Case ($null -ne (Test-AdrenotoolsPackage -NativeBytes $adrenoNative -Entries ($packaged + @("lib/$arm/libhook_impl.so")) -Abi $arm -Expected $true)) 'libadrenotools: a missing hook is rejected'
Test-Case ($null -ne (Test-AdrenotoolsPackage -NativeBytes $cpuNative -Entries $hookEntries -Abi $arm -Expected $true)) 'libadrenotools: a library built without it is rejected'
Test-Case ($null -eq (Test-AdrenotoolsPackage -NativeBytes $cpuNative -Entries $packaged -Abi 'x86_64' -Expected $false)) 'libadrenotools: absent from a build that does not use it'
Test-Case ($null -ne (Test-AdrenotoolsPackage -NativeBytes $cpuNative -Entries $hookEntries -Abi $arm -Expected $false)) 'libadrenotools: stale hooks rejected when it is not used'

Test-Case ($null -eq (Test-PackageFingerprints -NativeBytes $gpuNative -DexBuffers @(,$dexMatch) -BuildFingerprint '20261207-231634-4c4915a1+local')) 'fingerprint check: matching Java and native fingerprints accepted'
Test-Case ($null -ne (Test-PackageFingerprints -NativeBytes $staleNative -DexBuffers @(,$dexMatch) -BuildFingerprint '20261207-231634-4c4915a1+local')) 'fingerprint check: stale native library rejected'
Test-Case ($null -ne (Test-PackageFingerprints -NativeBytes $gpuNative -DexBuffers @(,$dexStale) -BuildFingerprint '20261207-231634-4c4915a1+local')) 'fingerprint check: Java/native build fingerprint mismatch rejected'

$dcpgpuSource = Get-Content -LiteralPath (Join-Path $root 'gpu\shim\dcpgpu.cpp') -Raw
$jniSource = Get-Content -LiteralPath (Join-Path $root 'android\native\jni_bridge.cpp') -Raw
$runtimeStub = Get-Content -LiteralPath (Join-Path $root 'android\native\runtime_android.c') -Raw
Test-Case ($dcpgpuSource.Contains($script:AndroidVideoCoreCapability)) 'video core capability: defined in gpu/shim/dcpgpu.cpp'
Test-Case (-not $jniSource.Contains($script:AndroidVideoCoreCapability) -and -not $runtimeStub.Contains($script:AndroidVideoCoreCapability)) 'video core capability: absent from CPU-only Android sources'

# The bundled Turnip package: the real descriptor, then a synthetic package served from the scratch directory.
$realPin = Read-TurnipPin (Join-Path $root 'android\turnip-driver.txt')
Test-Case ($realPin['url'].StartsWith('https://') -and $realPin['url'].EndsWith("/$($realPin['tag'])/$($realPin['package'])")) 'turnip pin: HTTPS asset of the pinned release tag'
Test-Case ($realPin['sha256'] -match '^[0-9a-f]{64}$' -and $realPin['library-sha256'] -match '^[0-9a-f]{64}$') 'turnip pin: SHA-256 of the archive and the library'
Test-Case (($realPin['generations'] -split ' ') -contains '6') 'turnip pin: enabled for Adreno 6xx'
Test-Case (Test-Path -LiteralPath (Join-Path $root 'android\licenses\Mesa-Turnip-LICENSE.txt')) 'turnip pin: license notice present'

function New-DriverElf([int]$Machine, [int]$Alignment) {
    $bytes = New-Object byte[] 256
    $bytes[0] = 0x7f; $bytes[1] = 0x45; $bytes[2] = 0x4c; $bytes[3] = 0x46; $bytes[4] = 2; $bytes[5] = 1
    $bytes[16] = 3; $bytes[18] = $Machine; $bytes[32] = 64; $bytes[54] = 56; $bytes[56] = 1; $bytes[64] = 1
    [BitConverter]::GetBytes([uint64]$Alignment).CopyTo($bytes, 64 + 48)
    return ,$bytes
}
Test-Case ($null -eq (Test-AndroidDriverElf (New-DriverElf 183 0x4000))) 'turnip elf: 16 KiB-aligned AArch64 accepted'
Test-Case ($null -ne (Test-AndroidDriverElf (New-DriverElf 183 0x1000))) 'turnip elf: 4 KiB alignment rejected'
Test-Case ($null -ne (Test-AndroidDriverElf (New-DriverElf 62 0x4000))) 'turnip elf: x86-64 rejected'

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
function New-DriverZip([string]$Path, [hashtable]$Files) {
    $zip = [IO.Compression.ZipFile]::Open($Path, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($name in $Files.Keys) {
            $stream = $zip.CreateEntry($name).Open()
            try { $stream.Write([byte[]]$Files[$name], 0, $Files[$name].Length) } finally { $stream.Dispose() }
        }
    } finally { $zip.Dispose() }
}
$driver = New-DriverElf 183 0x4000
$meta = [Text.Encoding]::UTF8.GetBytes('{"libraryName":"vulkan.turnip.so","minApi":34}')
$published = Join-Path $Scratch 'published.zip'
New-DriverZip $published @{ 'meta.json' = $meta; 'vulkan.turnip.so' = $driver }
$pin = @{ package = 'turnip.zip'; library = 'vulkan.turnip.so'; 'min-api' = '34'; 'library-sha256' = (Get-BytesSha256 $driver); sha256 = (Get-FileSha256 $published) }
Test-Case ($null -eq (Test-TurnipPackage $published $pin)) 'turnip package: matching archive accepted'
$other = $pin.Clone(); $other['library-sha256'] = '0' * 64
Test-Case ($null -ne (Test-TurnipPackage $published $other)) 'turnip package: wrong library hash rejected'
$nested = Join-Path $Scratch 'nested.zip'
New-DriverZip $nested @{ 'meta.json' = $meta; '../vulkan.turnip.so' = $driver }
Test-Case ($null -ne (Test-TurnipPackage $nested $pin)) 'turnip package: an entry outside the root rejected'

$url = ([Uri]$published).AbsoluteUri
$cached = Join-Path $Scratch 'cached.zip'
$null = Get-PinnedDownload $url $pin.sha256 $cached 'test driver'
Test-Case (Test-Sha256 $cached $pin.sha256) 'turnip download: fetched automatically and verified'
$null = Get-PinnedDownload 'file:///nonexistent/turnip.zip' $pin.sha256 $cached 'test driver'
Test-Case (Test-Sha256 $cached $pin.sha256) 'turnip download: a verified cache needs no network'
$rejected = Join-Path $Scratch 'rejected.zip'
$failure = ''
try { $null = Get-PinnedDownload $url ('0' * 64) $rejected 'test driver' } catch { $failure = $_.Exception.Message }
Test-Case ($failure -match 'does not match its pinned SHA-256' -and -not (Test-Path -LiteralPath $rejected) -and -not (Test-Path -LiteralPath "$rejected.part")) 'turnip download: a wrong hash stops the build and keeps nothing'

$turnipEntries = @('assets/turnip/turnip-driver.txt', 'assets/turnip/turnip.zip', 'assets/licenses/turnip/Mesa-Turnip-LICENSE.txt')
Test-Case ($null -eq (Test-TurnipAssets -Entries $turnipEntries -PackageSha256 $pin.sha256 -Pin $pin -Expected $true)) 'turnip assets: bundled package accepted'
Test-Case ($null -ne (Test-TurnipAssets -Entries $turnipEntries[0..1] -PackageSha256 $pin.sha256 -Pin $pin -Expected $true)) 'turnip assets: a missing license notice rejected'
Test-Case ($null -ne (Test-TurnipAssets -Entries $turnipEntries -PackageSha256 ('0' * 64) -Pin $pin -Expected $true)) 'turnip assets: a wrong packaged hash rejected'
Test-Case ($null -eq (Test-TurnipAssets -Entries $packaged -PackageSha256 '' -Pin $null -Expected $false)) 'turnip assets: a CPU-only APK holds no driver'
Test-Case ($null -ne (Test-TurnipAssets -Entries $turnipEntries -PackageSha256 '' -Pin $null -Expected $false)) 'turnip assets: a stale driver in a CPU-only APK rejected'

if ($script:Failures) {
    Write-Output "FAIL  $($script:Failures) Android package validator check(s) failed"
    exit 1
}
Write-Output 'PASS  Android package validator tests'
exit 0
