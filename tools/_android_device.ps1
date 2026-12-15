# Build, validate and copy a signed release APK to a USB device. Dot-sourced after _common.ps1, _android_package.ps1 and
# _android_logs.ps1. adb, the build and the APK tools are reached only through the scriptblocks of the caller.

$script:DeviceSpaceMargin = 64MB

# The destination reaches the device's shell, so only plain path characters under shared storage are accepted.
function Get-DestinationError([string]$Destination) {
    if ($Destination -cnotmatch '\A/sdcard(/[A-Za-z0-9_][A-Za-z0-9._-]*)+\z') {
        return "the destination must be a file under /sdcard/ made of letters, digits, '.', '_' and '-' (no spaces, no '.' or '..' segments)"
    }
    if ($Destination -notmatch '\.apk\z') { return 'the destination must end in .apk' }
    if ($Destination -match '\A/sdcard/Android(/|\z)') { return 'the destination must not be inside /sdcard/Android (application data)' }
    return $null
}

function Get-AdbTransport($Device) {
    if ($Device.Serial -like 'emulator-*' -or $Device.Line -match '\bmodel:sdk_') { return 'emulator' }
    if ($Device.Serial -match ':\d+$' -or $Device.Serial -match '\._adb(-tls-connect|-tls-pairing)?\._tcp') { return 'network' }
    return 'usb'
}

function Get-DeviceStateHint([string]$State) {
    if ($State -eq 'unauthorized') { return 'unauthorized: unlock the device and accept the USB debugging prompt' }
    if ($State -eq 'offline') { return 'offline: reconnect the USB cable' }
    return $State
}

function Get-DeviceLabel($Device) {
    $model = [regex]::Match($Device.Line, '\bmodel:(\S+)').Groups[1].Value -replace '_', ' '
    return ('{0}  {1}' -f $Device.Serial, $model).TrimEnd()
}

# The named USB device, or the only authorized one, or the one $Choose picks from several (a 0-based index; -1 cancels).
function Select-UsbDevice($Devices, [string]$Serial, [scriptblock]$Choose) {
    $result = [pscustomobject]@{ Device = $null; Error = ''; Notes = @() }
    $all = @($Devices)
    $usb = @()
    foreach ($d in $all) {
        $transport = Get-AdbTransport $d
        if ($transport -eq 'usb') { $usb += $d } else { $result.Notes += "ignored $($d.Serial) ($transport)" }
    }
    if ($Serial) {
        $match = @($all | Where-Object { $_.Serial -ceq $Serial })
        if (-not $match.Count) { $result.Error = "adb lists no device $Serial" }
        elseif ((Get-AdbTransport $match[0]) -ne 'usb') { $result.Error = "$Serial is a $(Get-AdbTransport $match[0]) connection; only USB devices are supported" }
        elseif ($match[0].State -ne 'device') { $result.Error = "${Serial} is $(Get-DeviceStateHint $match[0].State)" }
        else { $result.Device = $match[0] }
        return $result
    }
    $ready = @($usb | Where-Object { $_.State -eq 'device' })
    foreach ($d in @($usb | Where-Object { $_.State -ne 'device' })) { $result.Notes += "$($d.Serial) is $(Get-DeviceStateHint $d.State)" }
    if (-not $ready.Count) {
        $result.Error = 'no authorized Android device is connected over USB (enable USB debugging, connect the cable, accept the prompt)'
    } elseif ($ready.Count -eq 1) {
        $result.Device = $ready[0]
    } else {
        $index = if ($Choose) { & $Choose $ready } else { -1 }
        if ($null -eq $index -or $index -lt 0 -or $index -ge $ready.Count) {
            $result.Error = "cancelled: $($ready.Count) USB devices are connected and none was chosen (-Serial selects one)"
        } else { $result.Device = $ready[$index] }
    }
    return $result
}

function Get-DeviceIdentity([string]$GetpropText) {
    $props = @{}
    foreach ($line in Get-TextLines $GetpropText) {
        if ($line -match '^\[([^\]]+)\]: \[(.*)\]\s*$') { $props[$Matches[1]] = $Matches[2] }
    }
    $read = { param($name) if ($props.ContainsKey($name)) { $props[$name] } else { '' } }
    return [pscustomobject]@{
        Manufacturer = & $read 'ro.product.manufacturer'
        Model        = & $read 'ro.product.model'
        Release      = & $read 'ro.build.version.release'
        Sdk          = & $read 'ro.build.version.sdk'
        Abis         = & $read 'ro.product.cpu.abilist'
        HardwareId   = & $read 'ro.serialno'
        Build        = & $read 'ro.build.fingerprint'
        Emulator     = (& $read 'ro.kernel.qemu') -eq '1' -or (& $read 'ro.boot.qemu') -eq '1'
    }
}

function Get-DeviceCompatibilityError($Identity, [string]$Abi, [int]$MinSdk) {
    if ($Identity.Emulator) { return 'the device is an emulator' }
    if (@($Identity.Abis -split ',') -notcontains $Abi) { return "the device does not run $Abi applications (it reports '$($Identity.Abis)')" }
    $sdk = 0
    if (-not [int]::TryParse($Identity.Sdk, [ref]$sdk) -or $sdk -lt $MinSdk) { return "the device runs Android API '$($Identity.Sdk)'; the APK needs API $MinSdk or newer" }
    return $null
}

function Test-SameDevice($First, $Second) {
    foreach ($name in 'Manufacturer', 'Model', 'HardwareId', 'Build') {
        if ($First.$name -cne $Second.$name) { return $false }
    }
    return $true
}

# The available bytes of `df -k` output for one directory, or -1.
function Get-FreeBytes([string]$Text) {
    $fields = @((@(Get-TextLines $Text | Select-Object -Skip 1) -join ' ') -split '\s+' | Where-Object { $_ })
    for ($i = 1; $i -lt $fields.Count; $i++) {
        if ($fields[$i] -match '^\d+%$' -and $fields[$i - 1] -match '^\d+$') { return [long]$fields[$i - 1] * 1024 }
    }
    return -1
}

function Invoke-AdbChecked([scriptblock]$Adb, [string[]]$Arguments, [string]$What) {
    $r = & $Adb $Arguments
    if ($r.Code -ne 0) { throw "$What failed (adb exit code $($r.Code)) $($r.Error)".TrimEnd() }
    return $r.Text
}

# The row MediaStore holds for a file of shared storage; State is 'listed', 'absent' or 'unreadable'.
function Get-MediaEntry([scriptblock]$Adb, [string]$Serial, [string]$User, [string]$Path) {
    $r = & $Adb @('-s', $Serial, 'shell', 'content', 'query', '--user', $User, '--uri', 'content://media/external/file',
        '--projection', '_id:_size:is_pending:owner_package_name', '--where', "_data=\'$Path\'")
    $entry = [pscustomobject]@{ State = 'unreadable'; Id = ''; Size = ''; Pending = ''; Owner = '' }
    if ($r.Code -ne 0) { return $entry }
    if ($r.Text -match '(?m)^No result found') { $entry.State = 'absent'; return $entry }
    $row = [regex]::Match($r.Text, '(?m)^Row: \d+ _id=(\d+), _size=(\w+), is_pending=(\d+), owner_package_name=(\S+)\s*$')
    if (-not $row.Success) { return $entry }
    $entry.State = 'listed'
    $entry.Id = $row.Groups[1].Value
    $entry.Size = $row.Groups[2].Value
    $entry.Pending = $row.Groups[3].Value
    $entry.Owner = $row.Groups[4].Value
    return $entry
}

# Asks MediaProvider to read one file. It opens no application.
function Request-MediaScan([scriptblock]$Adb, [string]$Serial, [string]$User, [string]$Path) {
    $null = & $Adb @('-s', $Serial, 'shell', 'am', 'broadcast', '--user', $User, '-a',
        'android.intent.action.MEDIA_SCANNER_SCAN_FILE', '-d', "file://$Path")
}

# A file written by adb can stay pending in MediaStore, which hides it from file managers and other applications.
function Update-MediaIndex([scriptblock]$Adb, [string]$Serial, [string]$User, [string]$Path, [long]$Size, [scriptblock]$Pause) {
    $published = { param($entry) $entry.State -eq 'listed' -and $entry.Pending -eq '0' -and $entry.Size -eq "$Size" }
    $wait = {
        for ($i = 0; $i -lt 10; $i++) {
            $entry = Get-MediaEntry $Adb $Serial $User $Path
            if ((& $published $entry) -or $entry.State -eq 'unreadable') { break }
            & $Pause
        }
        $entry
    }
    $entry = Get-MediaEntry $Adb $Serial $User $Path
    if (-not (& $published $entry)) {
        Request-MediaScan $Adb $Serial $User $Path
        $entry = & $wait
    }
    # Publishing is the owner's job: adb's shell clears the flag of its own row only.
    if ($entry.State -eq 'listed' -and $entry.Pending -ne '0' -and $entry.Owner -ceq 'com.android.shell') {
        $null = & $Adb @('-s', $Serial, 'shell', 'content', 'update', '--user', $User, '--uri',
            "content://media/external/file/$($entry.Id)", '--bind', 'is_pending:i:0')
        $entry = & $wait
    }
    $text = if (& $published $entry) { 'listed by the Android media index, not pending' }
    elseif ($entry.State -eq 'listed') { "NOT confirmed: the index holds is_pending=$($entry.Pending), size $($entry.Size)" }
    elseif ($entry.State -eq 'absent') { 'NOT confirmed: the Android media index has no entry for the file' }
    else { 'NOT confirmed: the Android media index could not be read' }
    return [pscustomobject]@{ Listed = [bool](& $published $entry); Text = $text }
}

# What is at $Destination itself: a regular file of this size, path and SHA-256, or the reason it is not.
function Get-DeviceFileError([scriptblock]$Adb, [string]$Serial, [string]$Destination, [string]$Resolved, [long]$Size, [string]$Sha256) {
    $stat = & $Adb @('-s', $Serial, 'shell', 'stat', '-c', '%s:%F', $Destination)
    if ($stat.Code -ne 0) { return "there is no file at $Destination (adb exit code $($stat.Code))" }
    if ($stat.Text.Trim() -cne "${Size}:regular file") { return "$Destination is '$($stat.Text.Trim())' (size:type), not a regular file of $Size bytes" }
    $path = & $Adb @('-s', $Serial, 'shell', 'readlink', '-f', $Destination)
    if ($path.Code -ne 0 -or $path.Text.Trim() -cne $Resolved) { return "$Destination resolves to '$($path.Text.Trim())', not $Resolved" }
    $hash = & $Adb @('-s', $Serial, 'shell', 'sha256sum', $Destination)
    if ($hash.Code -ne 0) { return "hashing $Destination failed (adb exit code $($hash.Code))" }
    if ((Get-Sha256Field $hash.Text) -ne $Sha256) { return "$Destination has SHA-256 '$(Get-Sha256Field $hash.Text)', not $Sha256" }
    return $null
}

# Pushes to a temporary file, renames it once its SHA-256 matches and verifies the destination itself. An earlier copy
# is kept aside until then and put back after any failure. Returns the resolved path and the media index state.
function Copy-ApkToDevice([scriptblock]$Adb, [scriptblock]$Push, [string]$Serial, $Identity, [string]$Apk, [string]$Sha256,
    [string]$Destination, [scriptblock]$Pause = { Start-Sleep -Milliseconds 500 }) {
    $problem = Get-DestinationError $Destination
    if ($problem) { throw $problem }
    $devices = @(ConvertFrom-AdbDevices (Invoke-AdbChecked $Adb @('devices', '-l') 'adb devices'))
    $current = @($devices | Where-Object { $_.Serial -ceq $Serial })
    if (-not $current.Count) { throw "the device $Serial was disconnected; nothing was copied" }
    if ($current[0].State -ne 'device') { throw "the device $Serial is $(Get-DeviceStateHint $current[0].State); nothing was copied" }
    if ((Get-AdbTransport $current[0]) -ne 'usb') { throw "the device $Serial is no longer connected over USB; nothing was copied" }
    $now = Get-DeviceIdentity (Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'getprop') 'reading the device properties')
    if (-not (Test-SameDevice $Identity $now)) { throw "another device now answers as $Serial; nothing was copied" }
    $user = (Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'am', 'get-current-user') 'reading the active Android user').Trim()
    if ($user -notmatch '\A\d+\z') { throw "the active Android user could not be read ('$user'); nothing was copied" }
    $storage = (Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'readlink', '-f', '/sdcard') 'resolving /sdcard').Trim()
    if ($storage -cne "/storage/emulated/$user") {
        throw "adb writes to '$storage' but the active Android user is $user, who would not see the file; nothing was copied"
    }
    $resolved = $storage + $Destination.Substring('/sdcard'.Length)
    if ((& $Adb @('-s', $Serial, 'shell', 'test', '-d', $Destination)).Code -eq 0) { throw "$Destination is a directory on the device" }
    $exists = (& $Adb @('-s', $Serial, 'shell', 'test', '-e', $Destination)).Code -eq 0
    if ($exists) {
        $owner = (Get-MediaEntry $Adb $Serial $user $resolved).Owner
        if ($owner -and $owner -cne 'NULL' -and $owner -cne 'com.android.shell') {
            throw "$Destination belongs to the application $owner; nothing was copied (-Destination names another file)"
        }
    }
    $size = (Get-Item -LiteralPath $Apk).Length
    $free = Get-FreeBytes (Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'df', '-k', '/sdcard/') 'reading the free space')
    if ($free -lt 0) { throw 'the free space of the shared storage could not be read' }
    if ($free -lt $size + $script:DeviceSpaceMargin) {
        throw ('not enough space on the device: {0:N0} MB free, {1:N0} MB needed' -f ($free / 1MB), (($size + $script:DeviceSpaceMargin) / 1MB))
    }
    $id = [guid]::NewGuid().ToString('N')
    $directory = $Destination.Substring(0, $Destination.LastIndexOf('/'))
    $temporary = "$directory/.dcp-transfer-$id.apk.part"
    $previous = ($Destination -replace '\.apk\z', '') + ".previous-$id.apk"
    $renamed = $false
    $aside = $false
    $verified = $false
    try {
        $code = & $Push $Serial $Apk $temporary
        if ($code -ne 0) { throw "adb push failed with exit code $code" }
        $remote = Get-Sha256Field (Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'sha256sum', $temporary) 'hashing the copy')
        if ($remote -ne $Sha256) { throw "the copy on the device has SHA-256 '$remote', not $Sha256" }
        if ($exists) {
            Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'mv', '-f', $Destination, $previous) 'setting the previous APK aside' | Out-Null
            $aside = $true
        }
        Invoke-AdbChecked $Adb @('-s', $Serial, 'shell', 'mv', '-f', $temporary, $Destination) 'renaming the copy' | Out-Null
        $renamed = $true
        $problem = Get-DeviceFileError $Adb $Serial $Destination $resolved $size $Sha256
        if ($problem) { throw "the copy did not arrive: $problem" }
        $verified = $true
    } finally {
        if (-not $renamed -and $temporary -match '/\.dcp-transfer-[0-9a-f]{32}\.apk\.part\z') {
            $removed = & $Adb @('-s', $Serial, 'shell', 'rm', '-f', $temporary)
            if ($removed.Code -ne 0) { Write-Warn "the temporary file $temporary could not be removed from the device; delete it by hand" }
        }
        if (-not $verified -and $aside) {
            if ((& $Adb @('-s', $Serial, 'shell', 'mv', '-f', $previous, $Destination)).Code -eq 0) {
                Request-MediaScan $Adb $Serial $user $resolved
            } else { Write-Warn "the previous APK could not be put back; it is on the device as $previous" }
        } elseif (-not $verified -and $renamed) {
            if ((& $Adb @('-s', $Serial, 'shell', 'rm', '-f', $Destination)).Code -ne 0) { Write-Warn "do not install $Destination; delete it by hand" }
        }
    }
    if ($aside -and $previous -match '\.previous-[0-9a-f]{32}\.apk\z') {
        if ((& $Adb @('-s', $Serial, 'shell', 'rm', '-f', $previous)).Code -ne 0) { Write-Warn "the replaced APK is still on the device as $previous" }
    }
    $index = Update-MediaIndex $Adb $Serial $user $resolved $size $Pause
    return [pscustomobject]@{ Resolved = $resolved; User = $user; Listed = $index.Listed; Index = $index.Text }
}

function Get-FingerprintTime([string]$Fingerprint) {
    $match = [regex]::Match($Fingerprint, '^\d{8}-\d{6}(?=-)')
    if (-not $match.Success) { return $null }
    $styles = [Globalization.DateTimeStyles]'AssumeUniversal, AdjustToUniversal'
    return [DateTime]::ParseExact($match.Value, 'yyyyMMdd-HHmmss', [Globalization.CultureInfo]::InvariantCulture, $styles)
}

# Everything that must hold before an APK leaves this computer. $Signer returns ExitCode and Output of apksigner verify,
# $Badging the lines of aapt2 dump badging. $NotBefore, when set, requires the APK of a build started at that time.
function Test-DeviceApk([string]$Apk, [string]$ApplicationId, [string]$Abi, [string]$PinnedDigest, [scriptblock]$Signer,
    [scriptblock]$Badging, $NotBefore) {
    $result = [pscustomobject]@{ Error = ''; Sha256 = ''; Size = 0; Fingerprint = ''; Version = ''; Modified = $null }
    $fail = { param($text) $result.Error = $text; return $result }
    if (-not (Test-Path -LiteralPath $Apk -PathType Leaf)) {
        $unsigned = $Apk -replace '\.apk$', '-unsigned.apk'
        if (Test-Path -LiteralPath $unsigned -PathType Leaf) { return & $fail "there is no signed release APK, only $(Split-Path $unsigned -Leaf); an unsigned APK is never copied" }
        return & $fail "there is no validated release APK at $Apk"
    }
    $item = Get-Item -LiteralPath $Apk
    if ($item.Length -le 0) { return & $fail "$Apk is empty" }
    $recordPath = $Apk -replace '\.apk$', '.build.txt'
    if (-not (Test-Path -LiteralPath $recordPath -PathType Leaf)) { return & $fail "$recordPath is missing; the APK was not validated by the build" }
    $record = Read-BuildRecord ([IO.File]::ReadAllText($recordPath))
    foreach ($key in 'fingerprint', 'sha256', 'abi', 'configuration', 'application') {
        if (-not $record[$key]) { return & $fail "$(Split-Path $recordPath -Leaf) has no $key" }
    }
    $result.Size = $item.Length
    $result.Modified = $item.LastWriteTime
    $result.Fingerprint = $record['fingerprint']
    $result.Sha256 = Get-FileSha256 $Apk
    if ($result.Sha256 -ne $record['sha256']) { return & $fail 'the APK does not have the SHA-256 of its build record' }
    if ($record['configuration'] -ne 'Release') { return & $fail "the APK is a $($record['configuration']) build, not Release" }
    if ($record['abi'] -ne $Abi) { return & $fail "the APK is for $($record['abi']), not $Abi" }
    if ($record['application'] -cne $ApplicationId) { return & $fail "the build record names $($record['application']), not $ApplicationId" }
    if ($NotBefore) {
        $built = Get-FingerprintTime $record['fingerprint']
        $started = ([DateTime]$NotBefore).ToUniversalTime()
        if ($null -eq $built -or $built -lt $started.AddTicks(-($started.Ticks % [TimeSpan]::TicksPerSecond))) {
            return & $fail "the APK is from an earlier build ($($record['fingerprint'])), not from this one"
        }
    }
    $signature = & $Signer $Apk
    $problem = Get-ReleaseSignatureError $signature.ExitCode $signature.Output $PinnedDigest
    if ($problem) { return & $fail $problem }
    $dump = @(& $Badging $Apk) -join "`n"
    $package = [regex]::Match($dump, "(?m)^package: name='([^']*)' versionCode='[^']*' versionName='([^']*)'")
    if (-not $package.Success) { return & $fail 'aapt2 could not read the package name of the APK' }
    if ($package.Groups[1].Value -cne $ApplicationId) { return & $fail "the APK is $($package.Groups[1].Value), not $ApplicationId" }
    if ($dump -match '(?m)^application-debuggable') { return & $fail 'the APK is debuggable; a Debug package is never copied' }
    $result.Version = $package.Groups[2].Value

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($Apk)
    try {
        $names = @($zip.Entries | ForEach-Object { $_.FullName })
        $foreign = @($names | Where-Object { $_ -like 'lib/*/*.so' -and $_ -notlike "lib/$Abi/*" })
        if ($foreign.Count) { return & $fail "the APK holds native libraries for another ABI than $Abi" }
        foreach ($required in "lib/$Abi/libdcp_android.so", "lib/$Abi/libc++_shared.so") {
            if ($names -notcontains $required) { return & $fail "the APK has no $required" }
        }
        $native = Read-ZipEntryBytes $zip "lib/$Abi/libdcp_android.so"
        $dex = @()
        foreach ($name in @($names | Where-Object { $_ -match '^classes\d*\.dex$' })) { $dex += , (Read-ZipEntryBytes $zip $name) }
    } finally { $zip.Dispose() }
    foreach ($problem in @((Test-FexCorePackage $native), (Test-VideoCorePackage $native $true),
            (Test-PackageFingerprints $native $dex $record['fingerprint']))) {
        if ($problem) { return & $fail $problem }
    }
    return $result
}

# One program on this console (its progress stays visible), stopped with what it started after $TimeoutSeconds or on
# cancellation. Returns its exit code.
function Invoke-ConsoleProcess([string]$File, [string[]]$Arguments, [int]$TimeoutSeconds) {
    $info = New-Object System.Diagnostics.ProcessStartInfo($File)
    $info.Arguments = (@($Arguments) | ForEach-Object { ConvertTo-Argument $_ }) -join ' '
    $info.UseShellExecute = $false
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($info)
    try {
        while (-not $process.WaitForExit(250)) {
            if ($clock.Elapsed.TotalSeconds -gt $TimeoutSeconds) { throw "$(Split-Path $File -Leaf) did not finish within $TimeoutSeconds s and was stopped" }
        }
        return $process.ExitCode
    } finally {
        if (-not $process.HasExited) {
            try { $process.Kill($true) } catch {
                if (-not $process.HasExited) {
                    try { & (Join-Path $env:SystemRoot 'System32\taskkill.exe') /PID $process.Id /T /F 2>&1 | Out-Null } catch { }
                }
            }
            $null = $process.WaitForExit(10000)
        }
        $process.Dispose()
    }
}

# The PowerShell running now, so that 5.1 stays 5.1 and 7 stays 7; hosts that cannot run a script file fall back.
function Get-BuildShell {
    $current = (Get-Process -Id $PID).Path
    if ((Split-Path $current -Leaf) -match '^(pwsh|powershell)(\.exe)?$') { return $current }
    foreach ($name in 'pwsh', 'powershell') {
        $found = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { return $found.Source }
    }
    throw 'no PowerShell executable found to run the build'
}

function Get-DeviceBuildArguments([string]$BuildScript) {
    return @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $BuildScript,
        '-Configuration', 'Release', '-Fex', '-Gpu', '-RequireSigned', '-NoDist')
}

# The official build in a child process, which inherits this process's environment (the signing variables with it).
function Invoke-AndroidBuild([string]$Shell, [string]$BuildScript, [int]$TimeoutSeconds) {
    return Invoke-ConsoleProcess $Shell (Get-DeviceBuildArguments $BuildScript) $TimeoutSeconds
}

$script:ApkTools = @{ Java = ''; BuildTools = ''; Timeout = 120 }

# The APK tools are looked up when used: a first build installs them.
function Get-ApkTool([string]$Name) {
    $path = if ($script:ApkTools.BuildTools) { Join-Path $script:ApkTools.BuildTools $Name } else { '' }
    if (-not $path -or -not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "the Android build-tools have no $Name (.\tools\build-android.ps1 installs it)"
    }
    return $path
}

# Signer and Badging of Test-DeviceApk.
function New-ApkVerifiers([string]$Java, [string]$BuildToolsDir, [int]$TimeoutSeconds) {
    $script:ApkTools = @{ Java = $Java; BuildTools = $BuildToolsDir; Timeout = $TimeoutSeconds }
    return @{
        Signer  = {
            param($apk)
            $run = Invoke-BoundedProcess $script:ApkTools.Java @('-jar', (Get-ApkTool 'lib\apksigner.jar'), 'verify', '--verbose', '--print-certs', $apk) $script:ApkTools.Timeout
            [pscustomobject]@{ ExitCode = $(if ($run.TimedOut) { -1 } else { $run.ExitCode }); Output = ($run.Lines -join "`n") }
        }
        Badging = {
            param($apk)
            $run = Invoke-BoundedProcess (Get-ApkTool 'aapt2.exe') @('dump', 'badging', $apk) $script:ApkTools.Timeout
            if ($run.TimedOut -or $run.ExitCode -ne 0) { return @() }
            $run.Lines
        }
    }
}

# The five steps. $Options: Serial, CopyOnly, Destination, ApplicationId, Abi, MinSdk, Apk, OfficialApk, PinnedDigest and
# the scriptblocks Adb, Push, Choose, Signing, Build, Signer, Badging. Returns Ok, Stage, Error and Report.
function Invoke-AndroidDeviceDeploy([hashtable]$Options) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $stage = '[1/5] Detecting Android device'
    try {
        Write-Step $stage
        $problem = Get-DestinationError $Options.Destination
        if ($problem) { throw $problem }
        $devices = @(ConvertFrom-AdbDevices (Invoke-AdbChecked $Options.Adb @('devices', '-l') 'adb devices'))
        $choice = Select-UsbDevice $devices $Options.Serial $Options.Choose
        foreach ($note in $choice.Notes) { Write-Warn $note }
        if (-not $choice.Device) { throw $choice.Error }
        $serial = $choice.Device.Serial
        $identity = Get-DeviceIdentity (Invoke-AdbChecked $Options.Adb @('-s', $serial, 'shell', 'getprop') 'reading the device properties')
        $problem = Get-DeviceCompatibilityError $identity $Options.Abi $Options.MinSdk
        if ($problem) { throw $problem }
        Write-Ok "$($identity.Manufacturer) $($identity.Model), Android $($identity.Release) (API $($identity.Sdk)), USB serial $serial"

        $stage = '[2/5] Checking release signing configuration'
        Write-Step $stage
        if (-not $Options.PinnedDigest) { throw 'no release certificate is pinned in android\release-certificate.txt' }
        if ($Options.CopyOnly) {
            Write-Ok '-CopyOnly: no key is needed; the APK must carry the pinned certificate'
        } else {
            $signing = & $Options.Signing
            if ($signing.Error) { throw $signing.Error }
            Write-Ok "configured ($($signing.Sources)); the keystore holds the pinned certificate"
        }
        $official = ''
        if ($Options.OfficialApk -and (Test-Path -LiteralPath $Options.OfficialApk -PathType Leaf)) {
            $signature = & $Options.Signer $Options.OfficialApk
            $problem = Get-ReleaseSignatureError $signature.ExitCode $signature.Output $Options.PinnedDigest
            if ($problem) { throw "the official $(Split-Path $Options.OfficialApk -Leaf) in dist does not match: $problem" }
            $official = Split-Path $Options.OfficialApk -Leaf
            Write-Ok "$official carries the same pinned certificate"
        } else {
            Write-Warn 'no official release APK in dist to compare with; the pinned certificate is the reference'
        }

        $stage = '[3/5] Building Android APK'
        Write-Step $stage
        $notBefore = $null
        if ($Options.CopyOnly) {
            Write-Ok 'skipped (-CopyOnly): the existing APK is validated and copied'
        } else {
            $notBefore = [DateTime]::UtcNow
            $code = & $Options.Build
            if ($code -ne 0) { throw "the build failed with exit code $code; nothing was copied" }
        }

        $stage = '[4/5] Validating signed APK'
        Write-Step $stage
        $apk = Test-DeviceApk $Options.Apk $Options.ApplicationId $Options.Abi $Options.PinnedDigest $Options.Signer $Options.Badging $notBefore
        if ($apk.Error) { throw $apk.Error }
        Write-Ok "signed by the pinned certificate, $($Options.ApplicationId) $($apk.Version), $($Options.Abi), FEXCore and video core"
        Write-Ok "build $($apk.Fingerprint), APK dated $($apk.Modified.ToString('yyyy-MM-dd HH:mm:ss'))"

        $stage = '[5/5] Copying APK to device'
        Write-Step $stage
        $copy = @{ Adb = $Options.Adb; Push = $Options.Push; Serial = $serial; Identity = $identity; Apk = $Options.Apk
            Sha256 = $apk.Sha256; Destination = $Options.Destination }
        if ($Options['Pause']) { $copy.Pause = $Options.Pause }
        $transfer = Copy-ApkToDevice @copy
        Write-Ok "$($transfer.Resolved): $($apk.Size) bytes, SHA-256 verified on the device"
        if ($transfer.Listed) { Write-Ok $transfer.Index } else { Write-Warn "media index $($transfer.Index)" }

        $report = [ordered]@{
            'Device'                           = $serial
            'Manufacturer'                     = $identity.Manufacturer
            'Model'                            = $identity.Model
            'Android version'                  = "$($identity.Release) (API $($identity.Sdk))"
            'APK'                              = $Options.Apk
            'Application ID'                   = $Options.ApplicationId
            'Version'                          = $apk.Version
            'APK date'                         = $apk.Modified.ToString('yyyy-MM-dd HH:mm:ss')
            'Destination'                      = $Options.Destination
            'Resolved path'                    = "$($transfer.Resolved) (Android user $($transfer.User))"
            'APK size'                         = ('{0:N1} MB ({1} bytes)' -f ($apk.Size / 1MB), $apk.Size)
            'Build fingerprint'                = $apk.Fingerprint
            'Release certificate verification' = "matches the pinned certificate$(if ($official) { " and $official" })"
            'SHA-256'                          = $apk.Sha256
            'Transfer verification'            = 'regular file, same size and SHA-256 at the destination'
            'Media index'                      = $transfer.Index
            'Total elapsed time'               = $clock.Elapsed.ToString('hh\:mm\:ss')
        }
        return [pscustomobject]@{ Ok = $true; Stage = $stage; Error = ''; Report = $report; Listed = $transfer.Listed }
    } catch {
        return [pscustomobject]@{ Ok = $false; Stage = $stage; Error = $_.Exception.Message; Report = $null; Listed = $false }
    }
}

function Write-DeviceDeployResult($Result) {
    Write-Host ''
    if (-not $Result.Ok) {
        Write-Host "error: $($Result.Stage) failed: $($Result.Error)" -ForegroundColor Red
        return
    }
    foreach ($name in $Result.Report.Keys) { Write-Host ('{0,-34} {1}' -f "${name}:", $Result.Report[$name]) }
    Write-Host ''
    $folder = $Result.Report['Destination'] -replace '/[^/]+$', ''
    if (-not $Result.Listed) {
        Write-Host 'APK copied and verified on the device storage' -ForegroundColor Yellow
        Write-Host "Android's media index did not confirm it, so a file manager may not show it in $folder" -ForegroundColor Yellow
        return
    }
    Write-Host 'APK copied successfully' -ForegroundColor Green
    if ($folder -eq '/sdcard/Download') { Write-Host "Install the APK manually from your device's Downloads folder" }
    else { Write-Host "Install the APK manually from $folder on your device" }
}
