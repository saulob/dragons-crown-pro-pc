# tools\build-android-device.ps1 without a device, a build or a key: signing preflight, adb discovery, device choice, APK
# validation and the transfer against a simulated device, all inside the empty scratch directory given as the argument.
param([Parameter(Mandatory = $true)][string]$Scratch)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$tools = Join-Path $PSScriptRoot '..\..\tools'
. (Join-Path $tools '_common.ps1')
. (Join-Path $tools '_android_package.ps1')
. (Join-Path $tools '_android_signing.ps1')
. (Join-Path $tools '_android_logs.ps1')
. (Join-Path $tools '_android_adb.ps1')
. (Join-Path $tools '_android_device.ps1')

$Scratch = [IO.Path]::GetFullPath($Scratch)
if (-not (Test-Path -LiteralPath $Scratch -PathType Container) -or @(Get-ChildItem -LiteralPath $Scratch -Force).Count) {
    Write-Output "FAIL  the scratch directory must exist and be empty: $Scratch"
    exit 2
}

$script:Failures = 0
function Test-Case([bool]$Ok, [string]$Name) {
    if ($Ok) { Write-Output "PASS  $Name" } else { Write-Output "FAIL  $Name"; $script:Failures++ }
}
function New-Directory([string]$Name) {
    $path = Join-Path $Scratch $Name
    New-Item -ItemType Directory -Force -Path $path | Out-Null
    return $path
}

$windows = $env:OS -eq 'Windows_NT'
$repo = $script:RepoRoot
# Only this test process changes; the caller's environment is not touched.
foreach ($name in $script:ReleaseSigningNames) { Remove-Item "env:ORG_GRADLE_PROJECT_$name" -ErrorAction SilentlyContinue }
$env:GRADLE_USER_HOME = New-Directory 'gradle-home'

# --- signing configuration
$storePass = 'S3cret-store-Zq'
$keyPass = 'S3cret-key-Xv'
$keystore = Join-Path (New-Directory 'keys') 'release.jks'
[IO.File]::WriteAllText($keystore, 'not a real keystore')
$fakeRepo = New-Directory 'repo'
$certificate = [Text.Encoding]::ASCII.GetBytes('release certificate')
$pin = Get-BytesSha256 $certificate
New-Directory 'repo\android' | Out-Null
[IO.File]::WriteAllText((Join-Path $fakeRepo 'android\release-certificate.txt'), "$pin`n")
$properties = Get-GradleUserPropertiesPath
function Set-Properties([string[]]$Lines) { [IO.File]::WriteAllText($properties, (($Lines -join "`n") + "`n")) }
function Get-SigningError { Get-ReleaseSigningError (Get-ReleaseSigningSettings $properties) $fakeRepo }
$complete = @("dcpReleaseStoreFile=$($keystore -replace '\\', '/')", "dcpReleaseStorePassword=$storePass",
    'dcpReleaseKeyAlias=release', "dcpReleaseKeyPassword=$keyPass")

Test-Case ($properties -eq (Join-Path $env:GRADLE_USER_HOME 'gradle.properties')) 'signing: GRADLE_USER_HOME selects the user gradle.properties'
Test-Case ((Get-SigningError) -match 'not configured; missing: dcpReleaseStoreFile, dcpReleaseStorePassword, dcpReleaseKeyAlias, dcpReleaseKeyPassword') 'signing: no configuration names all four properties'
Set-Properties $complete
Test-Case ($null -eq (Get-SigningError)) 'signing: a complete configuration with an existing keystore passes'
Set-Properties $complete[0..1]
$partial = Get-SigningError
Test-Case ($partial -match 'partly configured; missing: dcpReleaseKeyAlias, dcpReleaseKeyPassword' -and $partial -notmatch [regex]::Escape($storePass)) 'signing: a partial configuration lists what is missing and no value'
Set-Properties (@("dcpReleaseStoreFile=$($keystore -replace '\\', '/').absent") + $complete[1..3])
Test-Case ((Get-SigningError) -match 'does not name an existing keystore') 'signing: a missing keystore is refused'
Set-Properties (@('dcpReleaseStoreFile=release.jks') + $complete[1..3])
Test-Case ((Get-SigningError) -match 'absolute path') 'signing: a relative keystore path is refused'
$inside = Join-Path $fakeRepo 'release.jks'
[IO.File]::WriteAllText($inside, 'x')
Set-Properties (@("dcpReleaseStoreFile=$($inside -replace '\\', '/')") + $complete[1..3])
Test-Case ((Get-SigningError) -match 'outside the repository') 'signing: a keystore inside the repository is refused'
[IO.File]::WriteAllText($properties, ($complete -join "`n"), (New-Object Text.UTF8Encoding($true)))
Test-Case ((Get-SigningError) -match 'byte order mark') 'signing: a byte order mark that hides the first property is explained'

$parsed = ConvertFrom-GradleProperties "# comment`n! other`n  a = one two `nb:C\:\\keys\\x.jks`nc value`nd=first \`n    second`ne=p\u0041ss=#!`nf="
Test-Case ($parsed['a'] -ceq 'one two ' -and $parsed['b'] -ceq 'C:\keys\x.jks' -and $parsed['c'] -ceq 'value' -and
    $parsed['d'] -ceq 'first second' -and $parsed['e'] -ceq 'pAss=#!' -and $parsed['f'] -ceq '') 'signing: gradle.properties is read with the Java properties rules'

Set-Properties $complete
$env:ORG_GRADLE_PROJECT_dcpReleaseKeyAlias = 'from-environment'
$settings = Get-ReleaseSigningSettings $properties
Test-Case ($settings.Values['dcpReleaseKeyAlias'] -eq 'from-environment' -and $settings.Sources['dcpReleaseKeyAlias'] -eq 'environment' -and
    $settings.Sources['dcpReleaseStoreFile'] -eq 'user gradle.properties') 'signing: an ORG_GRADLE_PROJECT_ variable overrides the file, as in Gradle'
Remove-Item env:ORG_GRADLE_PROJECT_dcpReleaseKeyAlias

# --- keystore check through a simulated keytool
$pem = @('-----BEGIN CERTIFICATE-----', [Convert]::ToBase64String($certificate), '-----END CERTIFICATE-----')
$script:KeytoolCalls = @()
$script:KeytoolFailure = @{}
$keytool = {
    param($arguments)
    $script:KeytoolCalls += , @{ Arguments = @($arguments); Store = $env:DCP_KEYTOOL_STOREPASS; Key = $env:DCP_KEYTOOL_KEYPASS }
    $command = $arguments | Where-Object { $_ -in '-exportcert', '-certreq' } | Select-Object -First 1
    if ($script:KeytoolFailure.ContainsKey($command)) { return [pscustomobject]@{ TimedOut = $false; ExitCode = 1; Lines = @($script:KeytoolFailure[$command]) } }
    [pscustomobject]@{ TimedOut = $false; ExitCode = 0; Lines = $pem }
}
Set-Properties $complete
$output = @(Test-ReleaseSigning $fakeRepo '' $keytool *>&1)
$check = @($output | Where-Object { $_ -is [pscustomobject] })[0]
Test-Case (-not $check.Error -and $check.Sources -eq 'user gradle.properties') 'signing: keystore with the pinned certificate and a working key passes'
$calls = @($script:KeytoolCalls)
$argumentText = (@($calls | ForEach-Object { $_.Arguments }) -join ' ')
Test-Case ($calls.Count -eq 2 -and $calls[0].Store -ceq $storePass -and $calls[1].Key -ceq $keyPass -and
    -not $argumentText.Contains($storePass) -and -not $argumentText.Contains($keyPass)) 'signing: passwords reach keytool through the environment, never the command line'
Test-Case (-not $env:DCP_KEYTOOL_STOREPASS -and -not $env:DCP_KEYTOOL_KEYPASS) 'signing: the password variables are removed afterwards'
$messages = @()
foreach ($failure in @(@{ '-exportcert' = "keytool error: java.io.IOException: keystore password was incorrect $storePass" },
        @{ '-exportcert' = 'keytool error: java.lang.Exception: Alias <release> does not exist' },
        @{ '-certreq' = "keytool error: java.security.UnrecoverableKeyException: Cannot recover key $keyPass" })) {
    $script:KeytoolFailure = $failure
    $messages += (Test-ReleaseSigning $fakeRepo '' $keytool).Error
}
$script:KeytoolFailure = @{}
Test-Case ($messages[0] -match 'StorePassword does not open' -and $messages[1] -match 'no entry named' -and $messages[2] -match 'KeyPassword does not open') 'signing: wrong store password, alias and key password are told apart'
$everything = ($messages + @($output | ForEach-Object { "$_" })) -join "`n"
Test-Case (-not $everything.Contains($storePass) -and -not $everything.Contains($keyPass)) 'signing: no password appears in any message or output'
[IO.File]::WriteAllText((Join-Path $fakeRepo 'android\release-certificate.txt'), "$('ab' * 32)`n")
Test-Case ((Test-ReleaseSigning $fakeRepo '' $keytool).Error -match 'not the pinned release certificate') 'signing: a keystore with another certificate is refused'

# --- build-android.ps1 -RequireSigned and -NoDist
$buildText = Get-Content -LiteralPath (Join-Path $tools 'build-android.ps1') -Raw
Test-Case ($buildText.IndexOf('$signing = Test-ReleaseSigning $root $java') -gt 0 -and
    $buildText.IndexOf('$signing = Test-ReleaseSigning $root $java') -lt $buildText.IndexOf("Start-BuildLog 'dragons_crown_pro_android'")) '-RequireSigned: the preflight runs before anything is built'
Test-Case ($buildText.Contains("if (`$RequireSigned -and -not `$releaseSigned) { Stop-Tool") -and
    $buildText.Contains('Get-ReleaseSignatureError $signerExit $signerOutput')) '-RequireSigned: an unsigned or differently signed APK stops the build'

$publicBlock = [regex]::Match($buildText, "(?s)\nif \(\`$Configuration -eq 'Release' -and \`$NoDist\) \{.*?(?=\r?\n\r?\nWrite-Host '')").Value
function Invoke-PublicBlock([bool]$NoDistValue) {
    $root = New-Directory "public-$NoDistValue"
    New-Directory "public-$NoDistValue\dist" | Out-Null
    New-Directory "public-$NoDistValue\android" | Out-Null
    $official = Join-Path $root 'dist\DragonsCrownProPC-v2.0.0-android-arm64.apk'
    [IO.File]::WriteAllText($official, 'official')
    [IO.File]::WriteAllText("$official.sha256", 'official-hash')
    $Configuration = 'Release'; $NoDist = $NoDistValue; $portVersion = '2.0.0'; $Abi = 'arm64-v8a'
    $Fex = $true; $Gpu = $true; $signerExit = 1; $signerOutput = ''; $apk = ''; $apkSha256 = ''
    Invoke-Expression $publicBlock 6>$null
    return (Test-Path -LiteralPath $official) -and (Test-Path -LiteralPath "$official.sha256") -and [IO.File]::ReadAllText($official) -eq 'official'
}
Test-Case ($publicBlock -and (Invoke-PublicBlock $true)) '-NoDist: the official APK and its SHA-256 in dist are left as they were'
Test-Case ($publicBlock -and (Invoke-PublicBlock $false)) 'a release that cannot be public keeps the earlier official APK and SHA-256'

$dist = New-Directory 'publish\dist'
$public = Join-Path $dist 'DragonsCrownProPC-v2.0.0-android-arm64.apk'
[IO.File]::WriteAllText($public, 'official')
[IO.File]::WriteAllText("$public.sha256", 'official-hash')
$fresh = Join-Path (Split-Path $dist -Parent) 'fresh.apk'
[IO.File]::WriteAllText($fresh, 'new build')
$publishError = Publish-PublicApk $fresh ('0' * 64) $public
Test-Case ($publishError -match 'differs' -and [IO.File]::ReadAllText($public) -eq 'official' -and
    [IO.File]::ReadAllText("$public.sha256") -eq 'official-hash' -and @(Get-ChildItem -LiteralPath $dist).Count -eq 2) 'publish: a bad copy leaves the earlier official files and no partial file'
$threw = $false
try { $null = Publish-PublicApk (Join-Path $dist 'absent.apk') ('0' * 64) $public } catch { $threw = $true }
Test-Case ($threw -and [IO.File]::ReadAllText($public) -eq 'official') 'publish: a missing APK leaves the earlier official APK'
$sha = Get-FileSha256 $fresh
Test-Case ($null -eq (Publish-PublicApk $fresh $sha $public) -and [IO.File]::ReadAllText($public) -eq 'new build' -and
    [IO.File]::ReadAllText("$public.sha256").StartsWith($sha) -and @(Get-ChildItem -LiteralPath $dist).Count -eq 2) 'publish: a verified APK replaces the pair'

if (-not $windows) {
    Write-Output 'SKIP  build-android.ps1 -RequireSigned run: the Android build script is Windows only'
} else {
    Remove-Item -LiteralPath $properties -Force
    $shell = (Get-Process -Id $PID).Path
    $script = Join-Path $tools 'build-android.ps1'
    $debug = Invoke-BoundedProcess $shell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $script, '-RequireSigned', '-Check') 60
    Test-Case (-not $debug.TimedOut -and $debug.ExitCode -eq 1 -and ($debug.Lines -join ' ') -match 'applies to -Configuration Release') '-RequireSigned: a Debug build is refused'
    $unsigned = Invoke-BoundedProcess $shell @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $script,
        '-Configuration', 'Release', '-RequireSigned', '-Check') 90
    $text = $unsigned.Lines -join "`n"
    if ($text -match 'Missing prerequisites') { Write-Output 'SKIP  -RequireSigned without configuration: the Android prerequisites are not installed' }
    else {
        Test-Case (-not $unsigned.TimedOut -and $unsigned.ExitCode -eq 1 -and $text -match 'release signing is not configured' -and $text -notmatch 'Build log:') '-RequireSigned without configuration fails before any build, with a non-zero exit code'
    }
}

# --- adb discovery
$savedEnvironment = @{}
foreach ($name in 'ANDROID_HOME', 'ANDROID_SDK_ROOT', 'LOCALAPPDATA', 'HOME', 'PATH') { $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name) }
$adbName = if ($windows) { 'adb.exe' } else { 'adb' }
$sdkDir = New-Directory 'sdk\platform-tools'
$pathDir = New-Directory 'on-path'
foreach ($file in (Join-Path $sdkDir $adbName), (Join-Path $pathDir $adbName)) {
    [IO.File]::WriteAllText($file, '')
    if (-not $windows) { & chmod +x $file }
}
$empty = New-Directory 'empty'
try {
    $env:ANDROID_SDK_ROOT = $empty; $env:LOCALAPPDATA = $empty; $env:HOME = $empty
    $env:ANDROID_HOME = Join-Path $Scratch 'sdk'; $env:PATH = $pathDir
    Test-Case ((Get-Adb) -eq (Join-Path $sdkDir $adbName)) 'adb: the SDK copy is used first'
    $env:ANDROID_HOME = $empty
    Test-Case ((Get-Adb) -eq (Join-Path $pathDir $adbName)) 'adb: found on PATH without an SDK'
    $env:PATH = $empty
    Test-Case ($null -eq (Get-Adb)) 'adb: unavailable is reported as none'
} finally {
    foreach ($name in $savedEnvironment.Keys) {
        if ($null -eq $savedEnvironment[$name]) { Remove-Item "env:$name" -ErrorAction SilentlyContinue } else { Set-Item "env:$name" $savedEnvironment[$name] }
    }
}

# --- destination
$accepted = @('/sdcard/Download/DragonsCrownProPC-test.apk', '/sdcard/x.apk', '/sdcard/Download/sub_dir/a-1.APK')
$rejected = @('', 'x.apk', '/data/local/tmp/x.apk', '/sdcard/../data/x.apk', '/sdcard/Download/../x.apk', '/sdcard/./x.apk', '/sdcard//x.apk',
    '/sdcard/Download/', '/sdcard/Download/x.txt', '/sdcard/My Folder/x.apk', "/sdcard/x.apk; rm -rf /sdcard", '/sdcard/$(reboot).apk',
    "/sdcard/'x'.apk", "/sdcard/x.apk`n", '/sdcard/-x.apk', '/sdcard/Android/data/io.github.dragonscrownpropc/x.apk', '/sdcard/android/x.apk', 'C:\x.apk')
Test-Case (@($accepted | Where-Object { Get-DestinationError $_ }).Count -eq 0) 'destination: plain .apk paths under /sdcard are accepted'
$leaked = @($rejected | Where-Object { -not (Get-DestinationError $_) })
Test-Case ($leaked.Count -eq 0) "destination: traversal, shell characters, app data and other paths are refused $($leaked -join ' | ')"

# --- a simulated APK, signer and device
$appId = 'io.github.dragonscrownpropc'
$apkDir = New-Directory 'apk'
$apk = Join-Path $apkDir 'dragons-crown-pro-pc-android-arm64-v8a-release.apk'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
function New-FakeApk([string]$Fingerprint, [hashtable]$Record = @{}, [string[]]$Without = @(), [string[]]$Extra = @()) {
    if (Test-Path -LiteralPath $apk) { Remove-Item -LiteralPath $apk -Force }
    $native = @('FEXCore JIT (ARM64)', $script:FexCommit, $script:AndroidVideoCoreCapability, $Fingerprint) | Where-Object { $Without -notcontains $_ }
    $entries = [ordered]@{ 'lib/arm64-v8a/libdcp_android.so' = ($native -join "`0"); 'lib/arm64-v8a/libc++_shared.so' = 'c++'; 'classes.dex' = $Fingerprint }
    foreach ($name in $Extra) { $entries[$name] = 'x' }
    $zip = [IO.Compression.ZipFile]::Open($apk, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($name in $entries.Keys) {
            $writer = New-Object IO.StreamWriter($zip.CreateEntry($name).Open())
            try { $writer.Write($entries[$name]) } finally { $writer.Dispose() }
        }
    } finally { $zip.Dispose() }
    $values = @{ fingerprint = $Fingerprint; sha256 = (Get-FileSha256 $apk); abi = 'arm64-v8a'; configuration = 'Release'; application = $appId }
    foreach ($key in $Record.Keys) { $values[$key] = $Record[$key] }
    [IO.File]::WriteAllText(($apk -replace '\.apk$', '.build.txt'), ((@($values.Keys | ForEach-Object { "$_=$($values[$_])" }) -join "`n") + "`n"))
}
function New-CurrentFingerprint { New-BuildFingerprint ([DateTime]::UtcNow) 'abcdef12' $false }

$releaseOutput = "Verified using v3 scheme (APK Signature Scheme v3): true`nSigner #1 certificate DN: CN=Dragon's Crown Pro PC`nSigner #1 certificate SHA-256 digest: $pin`n"
$script:SignerResult = @{ ExitCode = 0; Output = $releaseOutput }
$script:OfficialResult = $null
$signer = {
    param($file)
    $answer = if ($script:OfficialResult -and $file -like '*official*') { $script:OfficialResult } else { $script:SignerResult }
    [pscustomobject]$answer
}
$script:BadgingText = "package: name='$appId' versionCode='20000' versionName='2.0.0'"
$badging = { param($file) $script:BadgingText }
function Test-Apk($NotBefore) { (Test-DeviceApk $apk $appId 'arm64-v8a' $pin $signer $badging $NotBefore).Error }

$old = '20260101-000000-abcdef12'
New-FakeApk $old
Test-Case (-not (Test-Apk $null)) 'apk: a signed release APK with its record passes'
Test-Case ((Test-Apk ([DateTime]::UtcNow)) -match 'earlier build') 'apk: an old APK is never taken as the result of a new build'
New-FakeApk $old -Record @{ sha256 = ('0' * 64) }
Test-Case ((Test-Apk $null) -match 'SHA-256') 'apk: a hash that differs from the build record is refused'
foreach ($case in @(@{ configuration = 'Debug' }, @{ abi = 'x86_64' }, @{ application = "$appId.dev" })) {
    New-FakeApk $old -Record $case
    Test-Case ([bool](Test-Apk $null)) "apk: refused when the record says $($case.Values)"
}
New-FakeApk $old -Without @('FEXCore JIT (ARM64)')
Test-Case ((Test-Apk $null) -match 'FEXCore') 'apk: without FEXCore is refused'
New-FakeApk $old -Without @($script:AndroidVideoCoreCapability)
Test-Case ((Test-Apk $null) -match 'video core') 'apk: without the GPU backend is refused'
New-FakeApk $old -Extra @('lib/x86_64/libdcp_android.so')
Test-Case ((Test-Apk $null) -match 'another ABI') 'apk: a library of another ABI is refused'
New-FakeApk $old
$script:SignerResult = @{ ExitCode = 1; Output = 'DOES NOT VERIFY' }
Test-Case ((Test-Apk $null) -match 'not signed') 'apk: an unsigned APK is refused'
$script:SignerResult = @{ ExitCode = 0; Output = ($releaseOutput -replace $pin, ('cd' * 32)) }
Test-Case ((Test-Apk $null) -match 'not the pinned') 'apk: another certificate is refused'
$script:SignerResult = @{ ExitCode = 0; Output = ($releaseOutput -replace 'CN=Dragon''s Crown Pro PC', 'CN=Android Debug') }
Test-Case ((Test-Apk $null) -match 'debug key') 'apk: the debug key is refused'
$script:SignerResult = @{ ExitCode = 0; Output = $releaseOutput }
$script:BadgingText = "package: name='$appId.dev' versionCode='20000' versionName='2.0.0'"
Test-Case ((Test-Apk $null) -match 'not io\.github') 'apk: another application ID is refused'
$script:BadgingText = "package: name='$appId' versionCode='20000' versionName='2.0.0'`napplication-debuggable"
Test-Case ((Test-Apk $null) -match 'debuggable') 'apk: a debuggable package is refused'
$script:BadgingText = "package: name='$appId' versionCode='20000' versionName='2.0.0'"
Remove-Item -LiteralPath $apk
[IO.File]::WriteAllText(($apk -replace '\.apk$', '-unsigned.apk'), 'unsigned')
Test-Case ((Test-Apk $null) -match 'unsigned APK is never copied') 'apk: only an unsigned APK present is refused by name'

$destination = '/sdcard/Download/DragonsCrownProPC-test.apk'
$usbLine = 'PHONE01 device product:p model:Test_Phone device:d transport_id:1'
$getprop = @('[ro.product.manufacturer]: [Maker]', '[ro.product.model]: [Test Phone]', '[ro.build.version.release]: [14]',
    '[ro.build.version.sdk]: [34]', '[ro.product.cpu.abilist]: [arm64-v8a,armeabi-v7a]', '[ro.serialno]: [HW1]',
    '[ro.build.fingerprint]: [maker/phone:14]') -join "`n"

$resolved = '/storage/emulated/0/Download/DragonsCrownProPC-test.apk'
# A file written by adb starts pending in the media index, as observed on Android 14.
function New-Device([string[]]$Lines = @($usbLine)) {
    @{ Lines = $Lines; Props = $getprop; Files = @{ $destination = 'previous' }; FreeKb = 10000000; Push = 'ok'
        Log = New-Object System.Collections.Generic.List[string]; Listings = 0; LaterLines = $null; LaterProps = $null
        Builds = 0; SigningChecks = 0; BuildCode = 0; BuildMakesApk = $true; SigningError = ''; Choice = 0
        User = '0'; Storage = '/storage/emulated/0'; Media = @{}; Rename = 'ok'; Final = 'ok'; Scan = 'ok'; Update = 'ok'; Query = 'ok' }
}
function Set-Published($Device, [string]$Path) {
    $Device.Media[$Path] = @{ Size = "$((Get-Item -LiteralPath $apk).Length)"; Pending = '0'; Owner = 'com.android.shell' }
}
$adb = {
    param($arguments)
    $d = $script:Device
    $text = @($arguments) -join ' '
    $d.Log.Add($text)
    $code = 0
    $out = ''
    $toResolved = { param($path) $d.Storage + $path.Substring('/sdcard'.Length) }
    $isFinal = { param($path) $path -eq $destination -and $d.Files.ContainsKey($destination) -and $d.Files[$destination] -ne 'previous' }
    if ($text -eq 'devices -l') {
        $d.Listings++
        $lines = if ($d.Listings -gt 1 -and $null -ne $d.LaterLines) { $d.LaterLines } else { $d.Lines }
        $out = (@('List of devices attached') + $lines) -join "`n"
    } elseif ($text -match '^-s \S+ shell getprop$') {
        $out = if ($d.Listings -gt 1 -and $d.LaterProps) { $d.LaterProps } else { $d.Props }
    } elseif ($text -match ' shell am get-current-user$') { $out = "$($d.User)`n" }
    elseif ($text -match ' shell readlink -f /sdcard$') { $out = "$($d.Storage)`n" }
    elseif ($text -match ' shell readlink -f (\S+)$') { $out = & $toResolved $Matches[1]; if ($d.Final -eq 'resolved') { $out = "$($d.Storage)/Other/x.apk" } }
    elseif ($text -match ' shell test -d ') { $code = 1 }
    elseif ($text -match ' shell test -e (\S+)$') { if (-not $d.Files.ContainsKey($Matches[1])) { $code = 1 } }
    elseif ($text -match ' shell df -k /sdcard/$') { $out = "Filesystem 1K-blocks Used Available Use% Mounted on`n/dev/fuse 20000000 1 $($d.FreeKb) 1% /storage/emulated" }
    elseif ($text -match ' shell stat -c %s:%F (\S+)$') {
        $path = $Matches[1]
        if (-not $d.Files.ContainsKey($path)) { $code = 1 }
        else {
            $length = (Get-Item -LiteralPath $apk).Length
            if ($d.Final -eq 'short' -and (& $isFinal $path)) { $length-- }
            $out = if ($d.Final -eq 'type' -and (& $isFinal $path)) { "${length}:directory" } else { "${length}:regular file`n" }
        }
    } elseif ($text -match ' shell sha256sum (\S+)$') {
        $path = $Matches[1]
        if (-not $d.Files.ContainsKey($path)) { $code = 1 }
        else {
            $hash = $d.Files[$path]
            if ($d.Final -eq 'hash' -and (& $isFinal $path)) { $hash = 'e' * 64 }
            if ($d.Final -eq 'exit' -and (& $isFinal $path)) { $code = 1 }
            $out = "$hash  $path"
        }
    } elseif ($text -match ' shell mv -f (\S+) (\S+)$') {
        $from = $Matches[1]; $to = $Matches[2]
        if ($d.Rename -eq 'fail' -and $from -match '\.apk\.part$') { $code = 1 }
        else {
            if ($d.Rename -eq 'elsewhere' -and $from -match '\.apk\.part$') { $to = '/sdcard/Download/elsewhere.apk' }
            $d.Files[$to] = $d.Files[$from]; $d.Files.Remove($from)
            if ($from -match '\.apk\.part$') { $d.Media[(& $toResolved $to)] = @{ Size = 'NULL'; Pending = '1'; Owner = 'com.android.shell' } }
        }
    } elseif ($text -match ' shell rm -f (\S+)$') { $d.Files.Remove($Matches[1]) }
    elseif ($text -match " shell content query --user (\d+) --uri content://media/external/file --projection \S+ --where _data=\\'(\S+)\\'$") {
        $path = $Matches[2]
        if ($d.Query -ne 'ok') { $code = 1 }
        elseif (-not $d.Media.ContainsKey($path)) { $out = 'No result found.' }
        else { $row = $d.Media[$path]; $out = "Row: 0 _id=42, _size=$($row.Size), is_pending=$($row.Pending), owner_package_name=$($row.Owner)" }
    } elseif ($text -match ' shell am broadcast --user \d+ -a android\.intent\.action\.MEDIA_SCANNER_SCAN_FILE -d file://(\S+)$') {
        if ($d.Scan -eq 'ok') { Set-Published $d $Matches[1] }
    } elseif ($text -match ' shell content update --user \d+ --uri content://media/external/file/42 --bind is_pending:i:0$') {
        if ($d.Update -eq 'ok') { foreach ($path in @($d.Media.Keys)) { Set-Published $d $path } }
    } else { $code = 127 }
    [pscustomobject]@{ Code = $code; Text = $out; Error = '' }
}
$push = {
    param($serial, $local, $remote)
    $d = $script:Device
    $d.Log.Add("-s $serial push $local $remote")
    $d.Files[$remote] = if ($d.Push -eq 'corrupt') { 'f' * 64 } else { Get-FileSha256 $local }
    if ($d.Push -eq 'fail') { return 1 }
    if ($d.Push -eq 'interrupt') { throw 'the transfer was interrupted' }
    return 0
}
function Invoke-Deploy([hashtable]$Device, [switch]$CopyOnly, [string]$Serial, [string]$Official) {
    $script:Device = $Device
    $all = @(Invoke-AndroidDeviceDeploy @{
            Serial = $Serial; CopyOnly = [bool]$CopyOnly; Destination = $destination; ApplicationId = $appId; Abi = 'arm64-v8a'; MinSdk = 30
            Apk = $apk; OfficialApk = $Official; PinnedDigest = $pin; Adb = $adb; Push = $push; Signer = $signer; Badging = $badging
            Pause = { }
            Choose = { param($devices) $script:Device.Choice }
            Signing = { $script:Device.SigningChecks++; [pscustomobject]@{ Error = $script:Device.SigningError; Sources = 'environment' } }
            Build = {
                $script:Device.Builds++
                if ($script:Device.BuildMakesApk) { New-FakeApk (New-CurrentFingerprint) }
                $script:Device.BuildCode
            }
        } 6>&1)
    return @($all | Where-Object { $_ -is [pscustomobject] -and $_.PSObject.Properties['Stage'] })[0]
}
function Test-Untouched($Device) {
    $Device.Files[$destination] -eq 'previous' -and @($Device.Files.Keys).Count -eq 1
}

# --- device choice
$unauthorized = 'LOCKED01 unauthorized transport_id:2'
$offline = 'GONE01 offline transport_id:3'
$emulator = 'emulator-5554 device model:sdk_gphone64 transport_id:4'
$wireless = '192.168.1.20:5555 device model:Test_Phone transport_id:5'
$mdns = 'adb-HW1-abc._adb-tls-connect._tcp device model:Test_Phone transport_id:6'
$second = 'PHONE02 device model:Other_Phone transport_id:7'
function Select-From([string[]]$Lines, [string]$Serial = '', [int]$Pick = -1) {
    Select-UsbDevice @(ConvertFrom-AdbDevices (($Lines) -join "`n")) $Serial { param($devices) $Pick }.GetNewClosure()
}
Test-Case ((Select-From @()).Error -match 'no authorized Android device') 'device: none connected'
Test-Case ((Select-From @($usbLine)).Device.Serial -eq 'PHONE01') 'device: the only USB device is chosen'
Test-Case ((Select-From @($usbLine, $second) '' 1).Device.Serial -eq 'PHONE02') 'device: the numbered choice among several'
Test-Case ((Select-From @($usbLine, $second)).Error -match 'cancelled') 'device: a cancelled choice stops'
Test-Case ((Select-From @($usbLine, $second) 'PHONE02').Device.Serial -eq 'PHONE02') 'device: -Serial selects'
$locked = Select-From @($unauthorized)
Test-Case (-not $locked.Device -and ($locked.Notes -join ' ') -match 'accept the USB debugging prompt') 'device: unauthorized is explained and not used'
$gone = Select-From @($offline)
Test-Case (-not $gone.Device -and ($gone.Notes -join ' ') -match 'offline') 'device: offline is explained and not used'
Test-Case ((Select-From @($emulator, $wireless, $mdns, $usbLine)).Device.Serial -eq 'PHONE01') 'device: emulator and wireless connections are ignored'
Test-Case (-not (Select-From @($emulator, $wireless, $mdns)).Device) 'device: only emulator and wireless means no device'
Test-Case ((Select-From @($wireless) '192.168.1.20:5555').Error -match 'only USB' -and (Select-From @($emulator) 'emulator-5554').Error -match 'only USB') 'device: -Serial does not select a network or emulator connection'
Test-Case ((Select-From @($unauthorized) 'LOCKED01').Error -match 'unauthorized' -and (Select-From @($usbLine) 'ABSENT').Error -match 'no device ABSENT') 'device: -Serial of an unusable or absent device fails'
Test-Case ((Get-FreeBytes "Filesystem 1K-blocks Used Available Use% Mounted on`n/dev/block/very/long/name`n 100 10 90 10% /x") -eq 92160 -and (Get-FreeBytes 'df: not found') -eq -1) 'space: df output, wrapped or unreadable'

# --- the five steps
$device = New-Device
$run = Invoke-Deploy $device
Test-Case ($run.Ok -and $device.Builds -eq 1 -and $device.SigningChecks -eq 1 -and $device.Files[$destination] -eq (Get-FileSha256 $apk) -and
    @($device.Files.Keys).Count -eq 1 -and $run.Report['Transfer verification'] -match 'same size and SHA-256 at the destination') "deploy: built, validated, copied and verified ($($run.Error))"
$commands = $device.Log -join "`n"
Test-Case ($commands -notmatch '(?m)(\binstall\b|\buninstall\b|shell am (?!get-current-user$|broadcast )|\bmonkey\b|shell pm\b|\breboot\b|\broot\b|\bchmod\b)') 'deploy: nothing is installed, started, cleared or rebooted'
Test-Case ($commands -match 'push \S+ /sdcard/Download/\.dcp-transfer-[0-9a-f]{32}\.apk\.part') 'deploy: the transfer goes to a unique temporary file beside the destination'

$device = New-Device; $device.BuildCode = 1; $device.BuildMakesApk = $false
New-FakeApk $old
$run = Invoke-Deploy $device
Test-Case (-not $run.Ok -and $run.Stage -match '3/5' -and (Test-Untouched $device)) 'deploy: a failed build copies nothing, even with an older APK present'
$device = New-Device; $device.BuildMakesApk = $false
$run = Invoke-Deploy $device
Test-Case (-not $run.Ok -and $run.Stage -match '4/5' -and $run.Error -match 'earlier build' -and (Test-Untouched $device)) 'deploy: an APK of an earlier build is refused after a build'
$device = New-Device; $device.SigningError = 'release signing is not configured'
$run = Invoke-Deploy $device
Test-Case (-not $run.Ok -and $run.Stage -match '2/5' -and $device.Builds -eq 0) 'deploy: without signing configuration nothing is built'
$device = New-Device @($unauthorized)
$run = Invoke-Deploy $device
Test-Case (-not $run.Ok -and $run.Stage -match '1/5' -and $device.Builds -eq 0) 'deploy: without an authorized device nothing is built'
$device = New-Device; $device.Props = $getprop -replace 'arm64-v8a,armeabi-v7a', 'x86_64'
Test-Case ((Invoke-Deploy $device).Error -match 'does not run arm64-v8a' -and $device.Builds -eq 0) 'deploy: an incompatible ABI stops before the build'
$device = New-Device; $device.Props = "$getprop`n[ro.kernel.qemu]: [1]"
Test-Case ((Invoke-Deploy $device).Error -match 'emulator') 'deploy: an emulator that looks like USB is refused'

New-FakeApk $old
$device = New-Device
$run = Invoke-Deploy $device -CopyOnly
Test-Case ($run.Ok -and $device.Builds -eq 0 -and $device.SigningChecks -eq 0 -and $run.Report['Build fingerprint'] -eq $old -and
    $run.Report['Version'] -eq '2.0.0') '-CopyOnly: copies the existing APK with its fingerprint and version, without build or key'
$script:SignerResult = @{ ExitCode = 1; Output = '' }
$device = New-Device
Test-Case (-not (Invoke-Deploy $device -CopyOnly).Ok -and (Test-Untouched $device)) '-CopyOnly: an unsigned APK is not copied'
$script:SignerResult = @{ ExitCode = 0; Output = $releaseOutput }

$official = Join-Path $apkDir 'official.apk'
[IO.File]::WriteAllText($official, 'official')
$run = Invoke-Deploy (New-Device) -CopyOnly -Official $official
Test-Case ($run.Ok -and $run.Report['Release certificate verification'] -match 'official\.apk') 'deploy: compared with the official APK when it exists'
$script:OfficialResult = @{ ExitCode = 0; Output = ($releaseOutput -replace $pin, ('cd' * 32)) }
$device = New-Device
Test-Case ((Invoke-Deploy $device -CopyOnly -Official $official).Error -match 'official official\.apk in dist does not match' -and (Test-Untouched $device)) 'deploy: a differing official certificate stops'
$script:OfficialResult = $null

function Test-CopyFailure([string]$Name, [scriptblock]$Arrange, [string]$Expected) {
    $device = New-Device
    & $Arrange $device
    $run = Invoke-Deploy $device -CopyOnly
    Test-Case (-not $run.Ok -and $run.Stage -match '5/5' -and $run.Error -match $Expected -and (Test-Untouched $device)) "transfer: $Name keeps the previous APK ($($run.Error))"
}
Test-CopyFailure 'too little space' { param($d) $d.FreeKb = 1000 } 'not enough space'
Test-CopyFailure 'a disconnected device' { param($d) $d.LaterLines = @() } 'disconnected'
Test-CopyFailure 'a disconnected device with another one present' { param($d) $d.LaterLines = @($second) } 'disconnected'
Test-CopyFailure 'another device under the same serial' { param($d) $d.LaterProps = $getprop -replace '\[HW1\]', '[HW2]' } 'another device'
Test-CopyFailure 'a failed push' { param($d) $d.Push = 'fail' } 'adb push failed'
Test-CopyFailure 'an interrupted push' { param($d) $d.Push = 'interrupt' } 'interrupted'
Test-CopyFailure 'a different hash on the device' { param($d) $d.Push = 'corrupt' } 'not ' + (Get-FileSha256 $apk)
Test-CopyFailure 'a failed rename' { param($d) $d.Rename = 'fail' } 'renaming the copy failed \(adb exit code 1\)'
Test-CopyFailure 'a final size that differs' { param($d) $d.Final = 'short' } 'not a regular file of'
Test-CopyFailure 'a destination that is not a regular file' { param($d) $d.Final = 'type' } 'not a regular file of'
Test-CopyFailure 'a destination that resolves elsewhere' { param($d) $d.Final = 'resolved' } 'resolves to'
Test-CopyFailure 'a final hash that differs' { param($d) $d.Final = 'hash' } 'has SHA-256'
Test-CopyFailure 'a failing command with plausible output' { param($d) $d.Final = 'exit' } 'adb exit code 1'
Test-CopyFailure 'storage of another Android user' { param($d) $d.User = '10' } 'active Android user is 10'
Test-CopyFailure 'an unreadable active user' { param($d) $d.User = 'Error: unknown command' } 'could not be read'

$device = New-Device; $device.Rename = 'elsewhere'
$run = Invoke-Deploy $device -CopyOnly
Test-Case (-not $run.Ok -and $run.Error -match 'there is no file at' -and $device.Files[$destination] -eq 'previous') 'transfer: a correct temporary hash with no file at the destination is a failure'
$device = New-Device; $device.Files.Clear(); $device.Final = 'hash'
$run = Invoke-Deploy $device -CopyOnly
Test-Case (-not $run.Ok -and $device.Files.Count -eq 0) 'transfer: a first copy that fails the final check is removed'
$device = New-Device
$device.Media[$resolved] = @{ Size = '8'; Pending = '0'; Owner = 'com.example.other' }
$run = Invoke-Deploy $device -CopyOnly
Test-Case (-not $run.Ok -and $run.Error -match 'belongs to the application com\.example\.other' -and (Test-Untouched $device) -and
    ($device.Log -join "`n") -notmatch '\bpush\b') 'transfer: a file of another application is not overwritten'

# --- the final path and the media index
$apkHash = Get-FileSha256 $apk
$device = New-Device
$run = Invoke-Deploy $device -CopyOnly
Test-Case ($run.Ok -and $run.Listed -and $device.Files[$destination] -eq $apkHash -and @($device.Files.Keys).Count -eq 1 -and
    $run.Report['Resolved path'] -eq "$resolved (Android user 0)" -and $run.Report['Media index'] -eq 'listed by the Android media index, not pending') "index: a pending copy is scanned and confirmed at the final path ($($run.Error))"
$commands = $device.Log -join "`n"
Test-Case ($commands -match "broadcast --user 0 .*-d file://$resolved" -and $commands -notmatch 'content update') 'index: a media scan of that file is enough when it works'
$run = Invoke-Deploy $device -CopyOnly
Test-Case ($run.Ok -and $run.Listed -and $device.Builds -eq 0 -and @($device.Files.Keys).Count -eq 1) '-CopyOnly: the transfer can be repeated over its own copy'
$device = New-Device; $device.Scan = 'ignored'
$run = Invoke-Deploy $device -CopyOnly
Test-Case ($run.Ok -and $run.Listed -and ($device.Log -join "`n") -match 'content update --user 0 --uri content://media/external/file/42 --bind is_pending:i:0') 'index: a row the scan leaves pending is published by its owner'
foreach ($case in @(@{ Name = 'stays pending'; Query = 'ok'; Text = 'is_pending=1' }, @{ Name = 'cannot be read'; Query = 'fail'; Text = 'could not be read' })) {
    $device = New-Device; $device.Scan = 'ignored'; $device.Update = 'ignored'; $device.Query = $case.Query
    $run = Invoke-Deploy $device -CopyOnly
    $shown = @(Write-DeviceDeployResult $run 6>&1 | ForEach-Object { "$_" }) -join "`n"
    Test-Case ($run.Ok -and -not $run.Listed -and $run.Report['Media index'] -match $case.Text -and $shown -match 'did not confirm' -and
        $shown -notmatch 'copied successfully|Downloads folder') "index: when the entry $($case.Name), visibility is not claimed"
}
$device = New-Device; $device.User = '10'; $device.Storage = '/storage/emulated/10'
$run = Invoke-Deploy $device -CopyOnly
Test-Case ($run.Ok -and $run.Report['Resolved path'] -eq '/storage/emulated/10/Download/DragonsCrownProPC-test.apk (Android user 10)' -and
    ($device.Log -join "`n") -match 'content query --user 10 ') 'index: the active Android user is used, not user 0'

# --- the build child process
$record = Join-Path $Scratch 'build-record.txt'
$fakeBuild = Join-Path (New-Directory 'fake build') 'build.ps1'
[IO.File]::WriteAllText($fakeBuild, "param([string]`$Configuration, [switch]`$Fex, [switch]`$Gpu, [switch]`$RequireSigned, [switch]`$NoDist)`n" +
    "`"`$Configuration `$Fex `$Gpu `$RequireSigned `$NoDist `$(`$env:ORG_GRADLE_PROJECT_dcpReleaseStorePassword -ceq '$storePass') `$(`$PSVersionTable.PSVersion.Major)`" | Set-Content -LiteralPath '$record'`n" +
    "exit 7`n")
$env:ORG_GRADLE_PROJECT_dcpReleaseStorePassword = $storePass
try { $code = Invoke-AndroidBuild (Get-BuildShell) $fakeBuild 90 }
finally { Remove-Item env:ORG_GRADLE_PROJECT_dcpReleaseStorePassword }
Test-Case ($code -eq 7 -and (Get-Content -LiteralPath $record -Raw).Trim() -eq "Release True True True True True $($PSVersionTable.PSVersion.Major)") 'build: Release -Fex -Gpu -RequireSigned -NoDist in the same PowerShell, signing variables inherited, exit code returned'
$timedOut = $false
try { Invoke-ConsoleProcess (Get-BuildShell) @('-NoProfile', '-NonInteractive', '-Command', 'Start-Sleep -Seconds 60') 2 | Out-Null }
catch { $timedOut = $_.Exception.Message -match 'did not finish within 2 s' }
Test-Case $timedOut 'a process that does not end is stopped at its limit'

$scriptText = Get-Content -LiteralPath (Join-Path $tools 'build-android-device.ps1') -Raw

# This file loads every helper itself; a child that loads only the script's own shows one it forgot.
$helpers = @([regex]::Matches($scriptText, "(?m)^\. \(Join-Path \`$PSScriptRoot '([^']+)'\)") | ForEach-Object { ". '$(Join-Path $tools $_.Groups[1].Value)'" })
$probe = Join-Path $Scratch 'own-helpers.ps1'
[IO.File]::WriteAllText($probe, (($helpers + @(
        '$shell = (Get-Process -Id $PID).Path', '$script:Adb = $shell; $script:DeviceSerial = $null; $AdbTimeoutSeconds = 60',
        '$adbRun = Invoke-Adb @(''-NoProfile'', ''-Command'', ''exit 4'')',
        'exit ($adbRun.Code + (Invoke-ConsoleProcess $shell @(''-NoProfile'', ''-Command'', ''exit 3'') 60))')) -join "`n"))
$own = Invoke-BoundedProcess (Get-BuildShell) @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $probe) 90
Test-Case ($helpers.Count -ge 7 -and -not $own.TimedOut -and $own.ExitCode -eq 7) "build-android-device.ps1 loads what its adb and process calls need ($($own.Lines -join ' '))"

Test-Case ($scriptText -notmatch "'(install|uninstall|monkey|reboot|root)'|shell', 'am'" -and $repo) 'build-android-device.ps1 runs no install, launch or device command of its own'

if ($script:Failures) {
    Write-Output "FAIL  $($script:Failures) Android device deploy check(s) failed"
    exit 1
}
Write-Output 'PASS  Android device deploy tests'
exit 0
