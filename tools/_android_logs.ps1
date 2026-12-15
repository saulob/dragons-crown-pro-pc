# tools\android-logs.ps1 apart from running adb: its decisions and the collection of one package, which reads the device
# only through the caller's Invoke-Adb. Dot-sourced after _common.ps1 by the script and by its tests.

$script:AndroidNamespace = 'io.github.dragonscrownpropc'
# The application IDs of android/app/build.gradle: release, debug, and the x86-64 package.
$script:AndroidPackages = @('io.github.dragonscrownpropc', 'io.github.dragonscrownpropc.dev',
    'io.github.dragonscrownpropc.dev.x86_64')

$Utf8 = New-Object System.Text.UTF8Encoding($false)

function Get-TextLines([string]$Text) { @($Text -split "`r?`n" | Where-Object { $_ -ne '' }) }

# adb devices -l output -> serial, state, whether it is an emulator or an adb-over-TCP device.
function ConvertFrom-AdbDevices([string]$Text) {
    $devices = @()
    foreach ($line in Get-TextLines $Text) {
        if ($line -match '^List of devices' -or $line -match '^\*') { continue }
        $fields = @($line -split '\s+')
        if ($fields.Count -lt 2) { continue }
        $serial = $fields[0]
        $virtual = $serial -like 'emulator-*' -or $serial -match ':\d+$' -or $line -match '\bmodel:sdk_'
        $devices += [pscustomobject]@{ Serial = $serial; State = $fields[1]; Virtual = [bool]$virtual; Line = $line }
    }
    return $devices
}

# The device to read: the named one; otherwise the only physical device (or with -Emulator the only virtual one);
# the only connected device when no physical one is. Device is $null with the reason in Error otherwise.
function Select-AdbDevice($Devices, [string]$Serial, [bool]$Emulator) {
    $all = @($Devices)
    $ready = @($all | Where-Object { $_.State -eq 'device' })
    $result = [pscustomobject]@{ Device = $null; Error = ''; Note = '' }
    if ($Serial) {
        $match = @($ready | Where-Object { $_.Serial -eq $Serial })
        if ($match.Count) { $result.Device = $match[0] }
        else { $result.Error = "no ready device $Serial" }
        return $result
    }
    if (-not $ready.Count) {
        $result.Error = 'no device is connected and authorized'
        return $result
    }
    $pool = @($ready | Where-Object { $_.Virtual -eq $Emulator })
    if ($pool.Count -eq 1) {
        $result.Device = $pool[0]
    }
    elseif (-not $Emulator -and $pool.Count -eq 0 -and $ready.Count -eq 1) {
        $result.Device = $ready[0]
        $result.Note = 'no physical USB device; reading the only connected device'
    }
    else {
        $kind = if ($Emulator) { 'emulators' } else { 'physical devices' }
        $result.Error = "$($pool.Count) $kind connected; choose one with -Serial"
    }
    return $result
}

# Session log names from `ls -1 files/logs`: exact names only, never a path or a pattern.
function Get-SessionLogNames([string]$Listing) {
    @(Get-TextLines $Listing | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '^dcp_android_\d{3,5}\.log$' } |
        Sort-Object)
}

# Bounded diagnostic PNG names from `ls -1 files/logs/diag`: app-generated names of the newest boot session only,
# so images an earlier boot left behind are never taken for the current one.
function Get-DiagImageNames([string]$Listing, [int]$Limit = 32) {
    $tagged = @(Get-TextLines $Listing | ForEach-Object { $_.Trim() } |
        Where-Object { $_ -match '^dcp_diag_(\d{3,8})_s\d+_[a-z_]+\.png$' } |
        ForEach-Object { [pscustomobject]@{ Name = $_; Session = [long]($_ -replace '^dcp_diag_(\d+)_.*$', '$1') } })
    if (-not $tagged.Count) { return @() }
    $newest = ($tagged | Measure-Object -Property Session -Maximum).Maximum
    @($tagged | Where-Object { $_.Session -eq $newest } | ForEach-Object { $_.Name } |
        Sort-Object | Select-Object -First $Limit)
}

function Get-DriverStateNames([string]$Listing) {
    @(Get-TextLines $Listing | ForEach-Object { $_.Trim() } |
        Where-Object { @('selection', 'health', 'attempt', 'gpu-identity') -ccontains $_ } | Sort-Object)
}

# `dumpsys dropbox --print` output -> the entries of this package's processes only.
function Select-DropboxEntries([string[]]$Lines, [string]$Name) {
    $entries = New-Object System.Collections.Generic.List[object]
    $entry = $null
    foreach ($line in @($Lines)) {
        if ($line -match '^={20,}$') {
            $entry = New-Object System.Collections.Generic.List[string]
            $entries.Add($entry)
        }
        if ($null -ne $entry) { $entry.Add($line) }
    }
    $own = "^Process: $([regex]::Escape($Name))(:\S+)?\s*$"
    foreach ($candidate in $entries) {
        if (@($candidate | Where-Object { $_ -cmatch $own }).Count) { $candidate.ToArray() }
    }
}

function Get-PackageUid([string]$Listing, [string]$Name) {
    foreach ($line in Get-TextLines $Listing) {
        if ($line -match "^package:$([regex]::Escape($Name))\s+uid:(\d+)\s*$") { return $Matches[1] }
    }
    return $null
}

function Get-InstalledPackages([string]$Listing) {
    @(Get-TextLines $Listing | ForEach-Object { ($_ -replace '^package:', '').Trim() } |
        Where-Object { $script:AndroidPackages -ccontains $_ })
}

# The named package; otherwise the only installed one, or the one $Choose picks by its label (a negative index: all).
function Get-CollectionTargets([string[]]$Installed, [string]$Package, [scriptblock]$Choose, [string[]]$Labels) {
    if ($Package) { return @($Package) }
    $all = @($Installed)
    if ($all.Count -lt 2 -or -not $Choose) { return $all }
    $shown = if ($Labels) { $Labels } else { $all }
    $index = & $Choose $shown
    if ($null -ne $index -and $index -ge 0 -and $index -lt $all.Count) { return @($all[$index]) }
    return $all
}

function ConvertFrom-ChoiceText([string]$Text, [int]$Count) {
    $number = 0
    if ([int]::TryParse($Text.Trim(), [ref]$number) -and $number -ge 1 -and $number -le $Count) { return $number - 1 }
    return -1
}

# `dumpsys package <name>` and `ps -A -o PID,NAME` -> what tells the installed variants apart. Debuggable is $null
# when the system printed no flags.
function Get-PackageInfo([string]$Name, [string]$Dump, [string]$Processes) {
    $info = [pscustomobject]@{ Name = $Name; Version = ''; Debuggable = $null; Abi = ''; Pids = @() }
    foreach ($line in Get-TextLines $Dump) {
        if (-not $info.Version -and $line -match '^\s*versionName=(.+?)\s*$') { $info.Version = $Matches[1] }
        elseif (-not $info.Abi -and $line -match '^\s*primaryCpuAbi=(\S+)' -and $Matches[1] -ne 'null') { $info.Abi = $Matches[1] }
        elseif ($line -match '^\s*(pkgFlags|flags)=\[(.*)\]') { $info.Debuggable = [bool]($info.Debuggable -or $Matches[2] -cmatch '\bDEBUGGABLE\b') }
    }
    $own = "^\s*(\d+)\s+$([regex]::Escape($Name))(:\w+)?\s*$"
    $info.Pids = @(Get-TextLines $Processes | Where-Object { $_ -cmatch $own } | ForEach-Object { ($_.Trim() -split '\s+')[0] })
    return $info
}

function Get-ConfigurationName($Debuggable) {
    if ($null -eq $Debuggable) { return 'unknown configuration' }
    if ($Debuggable) { return 'Debug' }
    return 'Release'
}

function Get-PackageLabel($Info) {
    $version = if ($Info.Version) { $Info.Version } else { 'unknown' }
    $abi = if ($Info.Abi) { ", $($Info.Abi)" } else { '' }
    $running = if (@($Info.Pids).Count) { "running, pid $(@($Info.Pids) -join ' ')" } else { 'not running' }
    return "$($Info.Name) - $(Get-ConfigurationName $Info.Debuggable), version $version$abi, $running"
}

# Whether a line names exactly this package: not a longer application ID or a class inside the namespace.
function Test-NamesPackage([string]$Line, [string]$Name) {
    return $Line -cmatch "(?<![\w.])$([regex]::Escape($Name))(?!\w|\.\w)"
}

# Credentials never belong in a log; should one appear, it does not leave the device's copy of the line.
function Protect-Secrets([string]$Text) {
    $Text = [regex]::Replace($Text, '(?s)-----BEGIN [A-Z ]*PRIVATE KEY-----.*?(-----END [A-Z ]*PRIVATE KEY-----|\z)', '<redacted key>')
    $Text = [regex]::Replace($Text, '(?i)\b(Bearer|Basic)\s+[A-Za-z0-9._~+/=-]{8,}', '$1 <redacted>')
    return [regex]::Replace($Text,
        '(?i)\b(pass(?:word|wd)|secret|client_secret|(?:access_|refresh_|auth_)?token|api[_-]?key)(["'']?\s*[=:]\s*["'']?)(?!<redacted>)[^\s"''&,;]+',
        '$1$2<redacted>')
}

# Bytes stay as the device sent them unless something had to be redacted.
function Protect-LogBytes([byte[]]$Bytes) {
    $text = $Utf8.GetString($Bytes)
    $safe = Protect-Secrets $text
    if ($safe -ceq $text) { return , $Bytes }
    return , $Utf8.GetBytes($safe)
}

# The launcher's "Export diagnostic log" files in Download, by the names the system's file picker gives them.
function Get-ExportPaths([string]$Listing) {
    @(Get-TextLines $Listing | ForEach-Object { $_.Trim() } |
        Where-Object { $_ -cmatch '^/sdcard/Download/dcp-android-diagnostics( \(\d{1,3}\))?\.txt$' })
}

function Test-ExportOfPackage([string]$Text, [string]$Name) {
    return $Text.StartsWith("== Dragon's Crown Pro PC Android diagnostics ==") -and
        $Text -cmatch "(?m)^package: $([regex]::Escape($Name))\r?$"
}

# threadtime lines (date time pid tid level tag: message) of every process that wrote a line naming $Needle's package.
function Select-ProcessGroups([string[]]$Lines, [string]$Needle) {
    $pids = @{}
    foreach ($line in @($Lines)) {
        if ((Test-NamesPackage $line $Needle) -and $line -match '^\S+\s+\S+\s+(\d+)\s') { $pids[$Matches[1]] = $true }
    }
    @(@($Lines) | Where-Object { $_ -match '^\S+\s+\S+\s+(\d+)\s' -and $pids.ContainsKey($Matches[1]) })
}

# System and event lines keep this project's names and Android's own; other packages and components named in them
# become <other-package>, and overlong entries are cut.
function Protect-SystemLine([string]$Line, [int]$MaxLength = 1000) {
    $evaluator = [System.Text.RegularExpressions.MatchEvaluator] {
        param($m)
        if ($m.Value.StartsWith($script:AndroidNamespace) -or $m.Value -match '^(android|com\.android|java|javax|dalvik)\.') {
            return $m.Value
        }
        return '<other-package>'
    }
    $kept = [regex]::Replace($Line, '\b[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z0-9_]+){2,}', $evaluator)
    if ($kept.Length -gt $MaxLength) { $kept = $kept.Substring(0, $MaxLength) + ' <cut>' }
    return $kept
}

# The build a session log records: the launcher's "build:" line and the worker's check that the Java code and the native
# library carry the same fingerprint (the last of each).
function Get-LoggedBuild([string[]]$Lines) {
    $result = [pscustomobject]@{ Launcher = ''; Check = '' }
    foreach ($line in @($Lines)) {
        if ($line -match '\[launcher\] build: (\S+)\s*$') { $result.Launcher = $Matches[1] }
        elseif ($line -match '(\[native\]|\bDCP\s*:) native library: .*, build (\S+), pid \d+\s*$') { $result.Launcher = $Matches[2] }
        elseif ($line -match '^build: (\S+)\s*$') { $result.Launcher = $Matches[1] }
        elseif ($line -match '\[session\] .*\bbuild (\S+?),') { $result.Launcher = $Matches[1] }
        elseif ($line -match '\[worker \d+\] (build (MISMATCH: .+|\S+: Java code and native library are from the same build|fingerprint unknown.*))\s*$') {
            $result.Check = $Matches[1]
        }
    }
    return $result
}

# `pm path` output -> the base APK's path on the device, or ''.
function Get-BaseApkPath([string]$Text) {
    foreach ($line in Get-TextLines $Text) {
        if ($line.Trim() -match '^package:(/\S+/base\.apk)$') { return $Matches[1] }
    }
    return ''
}

# `sha256sum` output -> the lower-case hash, or ''.
function Get-Sha256Field([string]$Text) {
    if ($Text -match '^\s*([0-9a-fA-F]{64})\s') { return $Matches[1].ToLowerInvariant() }
    return ''
}

# build\android\apk\*.build.txt (key=value lines) -> hashtable.
function Read-BuildRecord([string]$Text) {
    $record = @{}
    foreach ($line in Get-TextLines $Text) {
        if ($line -match '^([a-z0-9]+)=(.*)$') { $record[$Matches[1]] = $Matches[2].Trim() }
    }
    return $record
}

function Get-BuildComparison([string]$InstalledSha, $Record) {
    if (-not $Record -or -not $Record.ContainsKey('sha256')) { return 'local APK: no build record in build\android\apk to compare with' }
    $local = "local APK: build $($Record['fingerprint'])"
    if (-not $InstalledSha) { return "$local; the installed APK's SHA-256 could not be read" }
    if ($InstalledSha -eq $Record['sha256'].ToLowerInvariant()) { return "$local, SHA-256 matches the installed APK" }
    return "$local, SHA-256 $($Record['sha256']) DIFFERS from the installed APK (the device runs another build)"
}

# The kind of a failed device read, for the summary.
function Get-ProblemKind([string]$Text) {
    if ($Text -match 'not debuggable|Permission denied|permission') { return 'permission denied' }
    if ($Text -match 'No such file|not found|does not exist') { return 'missing' }
    return 'collection failed'
}

# $Base\android_NNN, created exclusively: a run never writes into an earlier collection or its archive.
function New-NumberedCollection([string]$Base) {
    New-Item -ItemType Directory -Force -Path $Base | Out-Null
    $last = 0
    foreach ($item in @(Get-ChildItem -LiteralPath $Base -Filter 'android_*')) {
        if ($item.Name -match '^android_(\d+)(\.zip)?$') { $last = [Math]::Max($last, [int]$Matches[1]) }
    }
    for ($number = $last + 1; $number -lt $last + 1000; $number++) {
        $candidate = Join-Path $Base ('android_{0:D3}' -f $number)
        if ((Test-Path -LiteralPath $candidate) -or (Test-Path -LiteralPath "$candidate.zip")) { continue }
        try {
            New-Item -ItemType Directory -Path $candidate -ErrorAction Stop | Out-Null
            return $candidate
        }
        catch { continue }
    }
    return $null
}

# <collection>.zip next to the collection directory, with that directory's files only. Never replaces a file:
# returns $null when the archive name is taken.
function New-DiagnosticsArchive([string]$Directory) {
    $full = [IO.Path]::GetFullPath($Directory).TrimEnd('\', '/')
    if (-not (Test-Path -LiteralPath $full -PathType Container)) { throw "not a directory: $full" }
    $zip = "$full.zip"
    if (Test-Path -LiteralPath $zip) { return $null }
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    try {
        [IO.Compression.ZipFile]::CreateFromDirectory($full, $zip, [IO.Compression.CompressionLevel]::Optimal, $false)
    }
    catch [System.IO.IOException] {
        if (Test-Path -LiteralPath $zip) { return $null }
        throw
    }
    return $zip
}

function Get-AdbText([string[]]$Arguments) {
    $r = Invoke-Adb $Arguments
    return [pscustomobject]@{ Code = $r.Code; Text = $Utf8.GetString($r.Bytes); Error = $r.Error }
}

$script:Written = New-Object System.Collections.Generic.List[string]
$script:Problems = New-Object System.Collections.Generic.List[string]
$script:Notes = New-Object System.Collections.Generic.List[string]
$script:Recovered = New-Object System.Collections.Generic.List[string]
$script:Unavailable = New-Object System.Collections.Generic.List[string]

# Kinds: permission denied, missing (a required file), collection failed (adb or the device refused the read).
function Add-Problem([string]$Kind, [string]$Text) {
    $script:Problems.Add("${Kind}: $Text")
    Write-Warn "${Kind}: $Text"
}

function Add-Note([string]$Text) { $script:Notes.Add($Text) }

function Add-Source([string]$Name, [string]$Unavailable) {
    if ($Unavailable) { $script:Unavailable.Add("${Name}: $Unavailable") } else { $script:Recovered.Add($Name) }
}

function Save-Bytes([string]$Path, [byte[]]$Bytes) {
    [IO.File]::WriteAllBytes($Path, $Bytes)
    $script:Written.Add($Path)
}

# An empty result of a successful read is normal (no crash, no exit recorded): a note, not a problem.
function Save-Text([string]$Path, [string[]]$Lines, [string]$EmptyNote) {
    $Lines = @($Lines | Where-Object { $null -ne $_ })
    $text = if ($Lines.Count) { Protect-Secrets (($Lines -join "`n") + "`n") } else { '' }
    Save-Bytes $Path $Utf8.GetBytes($text)
    if (-not $Lines.Count -and $EmptyNote) { Add-Note $EmptyNote }
}

# exec-out keeps a file's bytes but drops the remote exit code and mixes stderr into stdout (adb shell keeps both, but
# rewrites line endings on Windows), so the code travels as a last line.
function Invoke-DeviceCommand([string]$Command) {
    $r = Invoke-Adb @('exec-out', "$Command; echo :dcp-exit:`$?")
    $bytes = [byte[]]$r.Bytes
    $length = [Math]::Min($bytes.Length, 24)
    $tail = [Text.Encoding]::ASCII.GetString($bytes, $bytes.Length - $length, $length)
    if ($r.Code -eq 0 -and $tail -match ':dcp-exit:(\d{1,3})\r?\n$') {
        $code = [int]$Matches[1]
        $content = New-Object byte[] ($bytes.Length - $Matches[0].Length)
        [Array]::Copy($bytes, $content, $content.Length)
        return [pscustomobject]@{ Code = $code; Bytes = $content; Error = '' }
    }
    $why = if ($r.Error) { $r.Error } else { "adb ended before the command did (exit $($r.Code))" }
    return [pscustomobject]@{ Code = -1; Bytes = $bytes; Error = $why }
}

# Output that is only what a device tool says when it fails: never the content of a log.
function Test-ToolError([string]$Text) {
    $lines = @(Get-TextLines $Text)
    if (-not $lines.Count -or $lines.Count -gt 5) { return $false }
    $message = '^(adb: error: .*|(/system/bin/)?(cat|ls|stat|run-as|sh|adb)(: | ).*(Permission denied|No such file or directory|not debuggable|unknown package|Not a directory|inaccessible or not found|I/O error).*)$'
    return @($lines | Where-Object { $_ -notmatch $message }).Count -eq 0
}

function Get-FirstLine([string]$Text) {
    $lines = @(Get-TextLines $Text)
    if ($lines.Count) { return $lines[0].Trim() }
    return ''
}

# A device file: Bytes when it was read whole, otherwise Error, with Partial when some of its content did arrive.
function Read-DeviceFile([string]$Path, [string]$RunAs) {
    $as = if ($RunAs) { "run-as $RunAs " } else { '' }
    $size = Invoke-DeviceCommand "${as}stat -c %s '$Path'"
    $expected = -1
    if ($size.Code -eq 0 -and $Utf8.GetString($size.Bytes).Trim() -match '^\d+$') { $expected = [long]$Matches[0] }
    $read = Invoke-DeviceCommand "${as}cat '$Path'"
    $result = [pscustomobject]@{ Bytes = $null; Partial = $null; Error = '' }
    $head = $Utf8.GetString($read.Bytes, 0, [Math]::Min($read.Bytes.Length, 4096))
    $onlyError = $read.Bytes.Length -le 4096 -and (Test-ToolError $head)
    if ($read.Code -ne 0 -or $onlyError) {
        $result.Error = if ($onlyError) { Get-FirstLine $head } elseif ($read.Error) { $read.Error } else { "cat exit $($read.Code)" }
        if (-not $onlyError -and $read.Bytes.Length) { $result.Partial = $read.Bytes }
    }
    elseif ($expected -ge 0 -and $read.Bytes.Length -lt $expected) {
        $result.Error = "only $($read.Bytes.Length) of $expected bytes arrived"
        $result.Partial = $read.Bytes
    }
    else { $result.Bytes = $read.Bytes }
    return $result
}

# The names in a device folder; Error says why it could not be listed.
function Get-DeviceListing([string]$Directory, [string]$RunAs) {
    $as = if ($RunAs) { "run-as $RunAs " } else { '' }
    $r = Invoke-DeviceCommand "${as}ls -1 '$Directory'"
    $text = $Utf8.GetString($r.Bytes)
    $failed = $r.Code -ne 0 -or (Test-ToolError $text)
    $why = ''
    if ($failed) {
        $why = if ($r.Code -lt 0) { $r.Error } else { Get-FirstLine $text }
        if (-not $why) { $why = "ls exit $($r.Code)" }
    }
    return [pscustomobject]@{ Text = $(if ($failed) { '' } else { $text }); Error = $why }
}

# Session logs in a listing: name and the file holding it. Download's copies may carry the " (2)" MediaStore adds to a
# name that is taken; the highest one is the latest.
function Get-SessionFiles([string]$Listing) {
    $files = @{}
    foreach ($line in Get-TextLines $Listing) {
        if ($line.Trim() -cnotmatch '^(dcp_android_\d{3,5})( \((\d{1,3})\))?\.log$') { continue }
        $name = "$($Matches[1]).log"
        $number = [int]("0" + $Matches[3])
        if (-not $files.ContainsKey($name) -or $number -gt $files[$name].Number) {
            $files[$name] = [pscustomobject]@{ Name = $name; File = $line.Trim(); Number = $number }
        }
    }
    @($files.Keys | Sort-Object | ForEach-Object { $files[$_] })
}

# The copy the app keeps in Download when the player turns it on: one folder per installation, the newest is read.
function Get-DownloadCopyFolder([string]$Name) {
    $root = "/sdcard/Download/DragonsCrownProPC/Logs/$Name"
    $listing = Get-DeviceListing $root ''
    $installs = @(Get-TextLines $listing.Text | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '^\d{1,12}$' } |
        Sort-Object { [long]$_ })
    if ($installs.Count) { return "$root/$($installs[-1])" }
    return ''
}

# Where the app's diagnostics can be read from, most direct first. run-as works in debuggable packages only.
function Get-LogPlaces($Info) {
    $name = $Info.Name
    if ($Info.Debuggable -ne $false) {
        [pscustomobject]@{ Label = 'run-as'; RunAs = $name; Root = 'files/logs'; Records = 'files/vulkan-driver' }
    }
    $copy = "/sdcard/Android/data/$name/files/logs"
    [pscustomobject]@{ Label = 'Android/data copy'; RunAs = ''; Root = $copy; Records = "$copy/driver" }
    $download = Get-DownloadCopyFolder $name
    if ($download) { [pscustomobject]@{ Label = 'Download copy'; RunAs = ''; Root = $download; Records = "$download/driver" } }
}

# Writes a device file only when it arrived whole; what arrived of a broken read is kept apart. Returns '' or why not.
function Save-DeviceFile([string]$Path, [string]$RunAs, [string]$Target, [switch]$RequireContent) {
    $file = Read-DeviceFile $Path $RunAs
    if ($file.Error) {
        if ($null -ne $file.Partial) { Save-Bytes "$Target.partial" (Protect-LogBytes $file.Partial) }
        return $file.Error
    }
    if ($RequireContent -and -not $file.Bytes.Length) { return 'the file is empty' }
    Save-Bytes $Target (Protect-LogBytes $file.Bytes)
    return ''
}

# Each session log from the first place that yields it whole.
function Save-SessionLogs([string]$Name, $Places, [string]$Dir) {
    $saved = @{}
    $from = @()
    $failures = @()
    foreach ($place in @($Places)) {
        $listing = Get-DeviceListing $place.Root $place.RunAs
        if ($listing.Error) {
            if ($listing.Error -notmatch 'No such file') {
                $failures += [pscustomobject]@{ Place = $place.Label; Sessions = @(); Text = $listing.Error }
            }
            continue
        }
        $count = 0
        $refused = @()
        $why = ''
        $files = @(Get-SessionFiles $listing.Text)
        foreach ($session in $files) {
            if ($saved.ContainsKey($session.Name)) { continue }
            $problem = Save-DeviceFile "$($place.Root)/$($session.File)" $place.RunAs (Join-Path $Dir $session.Name) -RequireContent
            if ($problem) {
                $refused += $session.Name
                if (-not $why) { $why = $problem }
                continue
            }
            $saved[$session.Name] = $true
            $count++
        }
        if ($count) { $from += "$count from $($place.Label)" }
        if ($refused.Count) {
            $failures += [pscustomobject]@{ Place = $place.Label; Sessions = $refused
                Text = "$($refused.Count) of $($files.Count) session logs not read ($why)"
            }
        }
    }
    $lost = @()
    foreach ($failure in $failures) {
        $missing = @($failure.Sessions | Where-Object { -not $saved.ContainsKey($_) })
        $text = "$($failure.Place): $($failure.Text)"
        if ($saved.Count -and -not $missing.Count) { Add-Note "$Name $text" }
        else {
            $lost += $text
            Add-Problem (Get-ProblemKind $failure.Text) "$Name $text"
        }
    }
    $names = @($saved.Keys | Sort-Object)
    return [pscustomobject]@{ Saved = $names; From = $from -join ', '; Lost = $lost -join '; ' }
}

# The driver choice, its crash recovery record and the GPU the last game start reported.
function Save-DriverRecords([string]$Name, $Places, [string]$Dir) {
    $saved = @{}
    foreach ($place in @($Places)) {
        $listing = Get-DeviceListing $place.Records $place.RunAs
        foreach ($record in @(Get-DriverStateNames $listing.Text)) {
            if ($saved.ContainsKey($record)) { continue }
            $folder = Join-Path $Dir 'driver'
            New-Item -ItemType Directory -Force -Path $folder | Out-Null
            $problem = Save-DeviceFile "$($place.Records)/$record" $place.RunAs (Join-Path $folder $record)
            if ($problem) { Add-Problem (Get-ProblemKind $problem) "$Name driver record $record ($($place.Label)): $problem" }
            else { $saved[$record] = $true }
        }
    }
    return @($saved.Keys | Sort-Object)
}

# Diagnostic images stay private: they are pictures of the game, so only run-as reads them.
function Save-DiagImages([string]$Name, [string]$Dir) {
    $listing = Get-DeviceListing 'files/logs/diag' $Name
    $count = 0
    $images = @(Get-DiagImageNames $listing.Text)
    if ($images.Count) { New-Item -ItemType Directory -Path (Join-Path $Dir 'diag') | Out-Null }
    foreach ($image in $images) {
        $problem = Save-DeviceFile "files/logs/diag/$image" $Name (Join-Path (Join-Path $Dir 'diag') $image) -RequireContent
        if ($problem) { Add-Note "$Name/diag/$image could not be read: $problem" }
        else { $count++ }
    }
    return $count
}

function Save-Exports([string]$Name, [string]$Dir) {
    $listing = Get-AdbText @('shell', 'ls', '-1', '/sdcard/Download/dcp-android-diagnostics*')
    $saved = @()
    foreach ($path in @(Get-ExportPaths $listing.Text)) {
        $file = Read-DeviceFile $path ''
        if ($file.Error) {
            Add-Problem (Get-ProblemKind $file.Error) "$Name export $path could not be read: $($file.Error)"
            continue
        }
        if (-not (Test-ExportOfPackage $Utf8.GetString($file.Bytes) $Name)) { continue }
        $target = Join-Path $Dir ('export_{0:D3}.txt' -f ($saved.Count + 1))
        Save-Bytes $target (Protect-LogBytes $file.Bytes)
        $saved += $target
    }
    return $saved
}

function Save-Package($Info, [string]$Out) {
    $Name = $Info.Name
    $dir = Join-Path $Out $Name
    New-Item -ItemType Directory -Path $dir | Out-Null
    $configuration = Get-ConfigurationName $Info.Debuggable
    $summary = @("package: $Name", "version: $($Info.Version)", "configuration: $configuration", "abi: $($Info.Abi)",
        "process: $(if (@($Info.Pids).Count) { "running, pid $(@($Info.Pids) -join ' ')" } else { 'not running' })")

    $places = @(Get-LogPlaces $Info)
    $logs = Save-SessionLogs $Name $places $dir
    $sessions = @($logs.Saved)
    $summary += "session logs: $($sessions.Count) ($($sessions -join ', '))"
    if ($sessions.Count) {
        Add-Source "persistent session logs ($($sessions.Count): $($logs.From))" ''
        if ($logs.Lost) { Add-Source 'other session logs' $logs.Lost }
    }
    else {
        $why = if ($logs.Lost) { $logs.Lost } else { 'no adb-readable copy of them on the device' }
        if ($Info.Debuggable -eq $false) {
            $why += '. In the app: launcher Settings, Open recovery tools, turn on "Log copy for USB (Download)", go back to the launcher; or use "Export diagnostic log" there'
        }
        Add-Source 'persistent session logs' $why
        if (-not $logs.Lost) { Add-Problem 'missing' "$Name no persistent session log was recovered" }
    }

    $records = @(Save-DriverRecords $Name $places $dir)
    $summary += "driver records: $($records.Count) ($($records -join ', '))"
    if ($records.Count) { Add-Source "GPU driver records ($($records.Count))" '' }
    else { Add-Source 'GPU driver records' 'none readable (the logs record the driver in use)' }
    if ($Info.Debuggable -ne $false) { $summary += "diagnostic images: $(Save-DiagImages $Name $dir)" }
    else { Add-Source 'diagnostic images' 'pictures of the game, not copied out of a Release package' }

    $exports = @(Save-Exports $Name $dir)
    if ($exports.Count) { Add-Source "exported diagnostic logs ($($exports.Count), from Download)" '' }
    else {
        Add-Source 'exported diagnostic log' 'none in Download for this package'
    }

    $installedSha = ''
    $apkPath = Get-BaseApkPath (Get-AdbText @('shell', 'pm', 'path', $Name)).Text
    if ($apkPath) { $installedSha = Get-Sha256Field (Get-AdbText @('shell', 'sha256sum', $apkPath)).Text }
    if ($installedSha) { $summary += "installed APK SHA-256: $installedSha" }
    else { Add-Note "${Name}: the installed APK's SHA-256 could not be read" }
    $abi = if ($Name.EndsWith('.x86_64')) { 'x86_64' } else { 'arm64-v8a' }
    $variant = if ($Info.Debuggable -eq $false) { 'release' } else { 'debug' }
    $recordPath = Join-Path $script:RepoRoot "build\android\apk\dragons-crown-pro-pc-android-$abi-$variant.build.txt"
    $record = if (Test-Path -LiteralPath $recordPath -PathType Leaf) { Read-BuildRecord ([IO.File]::ReadAllText($recordPath)) } else { $null }
    $summary += Get-BuildComparison $installedSha $record

    $logcatLines = @()
    $uid = Get-PackageUid (Get-AdbText @('shell', 'pm', 'list', 'packages', '-U', $Name)).Text $Name
    if ($uid) {
        $logcat = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'main', '-b', 'system', '-b', 'crash', "--uid=$uid")
        if ($logcat.Code -eq 0) {
            $logcatLines = @(Get-TextLines $logcat.Text)
            Save-Text (Join-Path $dir 'logcat_app.txt') $logcatLines "$Name logcat: no lines in the buffers"
            $summary += "logcat (uid $uid, all processes): $($logcatLines.Count) lines"
            Add-Source "logcat ($($logcatLines.Count) lines)" $(if ($logcatLines.Count) { '' } else { 'the ring buffers no longer hold lines of this app' })
        }
        else {
            Add-Problem 'collection failed' "$Name logcat --uid: $($logcat.Error)"
            Add-Source 'logcat' $logcat.Error
        }
    }
    else {
        Add-Problem 'collection failed' "$Name uid not found; its logcat was not collected"
        Add-Source 'logcat' 'the package uid was not found'
    }

    # Tombstones are written by crash_dump, not under the app's uid: keep the dump processes that name the package.
    $crash = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'crash')
    if ($crash.Code -eq 0) {
        $crashLines = @(Select-ProcessGroups @(Get-TextLines $crash.Text) $Name)
        Save-Text (Join-Path $dir 'logcat_crash.txt') $crashLines "$Name crash buffer: no crash entries found"
        $summary += "crash buffer: $($crashLines.Count) lines"
        Add-Source "crash buffer ($($crashLines.Count) lines)" ''
    }
    else {
        Add-Problem 'collection failed' "$Name crash buffer: $($crash.Error)"
        Add-Source 'crash buffer' $crash.Error
    }
    $system = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'system', '-b', 'events')
    if ($system.Code -eq 0) {
        $systemLines = @(Get-TextLines $system.Text | Where-Object { Test-NamesPackage $_ $Name } |
            ForEach-Object { Protect-SystemLine $_ })
        Save-Text (Join-Path $dir 'logcat_system.txt') $systemLines "$Name system and event lines: none name the package"
        $summary += "system and event lines naming the package: $($systemLines.Count) (other packages redacted)"
    }
    else { Add-Problem 'collection failed' "$Name system and event buffers: $($system.Error)" }

    # Crash reports the system keeps after logcat has rotated them out.
    $kept = @()
    $refused = ''
    foreach ($tag in @('data_app_native_crash', 'data_app_crash')) {
        $dropbox = Get-AdbText @('shell', 'dumpsys', 'dropbox', '--print', $tag)
        if ($dropbox.Code -eq 0) { $kept += @(Select-DropboxEntries @(Get-TextLines $dropbox.Text) $Name) }
        else {
            $refused = $dropbox.Error
            Add-Problem 'collection failed' "$Name dropbox ${tag}: $($dropbox.Error)"
        }
    }
    Save-Text (Join-Path $dir 'dropbox_crashes.txt') $kept "$Name dropbox: no crash report kept"
    Add-Source "system crash reports ($($kept.Count) lines)" $refused

    $exits = Get-AdbText @('shell', 'dumpsys', 'activity', 'exit-info', $Name)
    if ($exits.Code -eq 0) {
        Save-Text (Join-Path $dir 'exit_info.txt') @(Get-TextLines $exits.Text) "$Name exit-info: no recorded exits"
        Add-Source 'process exit history' ''
    }
    else {
        Add-Problem 'collection failed' "$Name exit-info: $($exits.Error)"
        Add-Source 'process exit history' $exits.Error
    }

    # The newest evidence of which build is installed: session log, export, logcat, then a matching local build record.
    $sources = @()
    if ($sessions.Count) { $sources += , @(Get-TextLines ([IO.File]::ReadAllText((Join-Path $dir $sessions[-1]), $Utf8))) }
    if ($logcatLines.Count) { $sources += , $logcatLines }
    $fingerprint = ''
    $check = ''
    foreach ($lines in $sources) {
        $logged = Get-LoggedBuild $lines
        if (-not $fingerprint) { $fingerprint = $logged.Launcher }
        if (-not $check) { $check = $logged.Check }
    }
    if (-not $fingerprint -and $record -and $installedSha -and $record.ContainsKey('sha256') -and
        $record.ContainsKey('fingerprint') -and $record['sha256'].ToLowerInvariant() -eq $installedSha) {
        $fingerprint = $record['fingerprint']
    }
    # An export may predate the installed APK: its header is the last resort.
    if (-not $fingerprint -and $exports.Count) {
        $header = @(Get-TextLines ([IO.File]::ReadAllText($exports[-1], $Utf8)) | Where-Object { $_ -cmatch '^build: \S+' } |
            Select-Object -First 1)
        if ($header.Count) { $fingerprint = (Get-LoggedBuild $header).Launcher }
    }
    $summary += "build fingerprint: $(if ($fingerprint) { $fingerprint } else { 'not recorded in the collected logs' })"
    if ($check) { $summary += "build check: $check" }
    return $summary
}

# Whether the run brought back anything the app or the system wrote about it.
function Test-CollectedLogs([string[]]$Files) {
    foreach ($path in @($Files)) {
        $leaf = Split-Path -Leaf $path
        if (($leaf -match '^(dcp_android_\d+\.log|export_\d+\.txt|logcat_app\.txt|logcat_crash\.txt|dropbox_crashes\.txt)$') -and
            (Get-Item -LiteralPath $path).Length -gt 0) { return $true }
    }
    return $false
}

# Everything after the device choice; the device is reached only through the caller's Invoke-Adb.
function Invoke-LogCollection([string]$Package, [scriptblock]$Choose, [string[]]$Header) {
    $result = [pscustomobject]@{ Code = 1; Out = ''; Archive = $null; Targets = @() }
    $installed = @(Get-InstalledPackages (Get-AdbText @('shell', 'pm', 'list', 'packages', 'io.github.dragonscrownpropc')).Text)
    if (-not $installed.Count -and -not $Package) {
        Write-Warn "no Dragon's Crown Pro PC package is installed ($($script:AndroidPackages -join ', '))"
        return $result
    }
    if ($Package -and $installed -cnotcontains $Package) { Write-Warn "$Package is not listed as installed; trying anyway" }
    $processes = (Get-AdbText @('shell', 'ps', '-A', '-o', 'PID,NAME')).Text
    function Read-PackageInfo([string]$Name) {
        Get-PackageInfo $Name (Get-AdbText @('shell', 'dumpsys', 'package', $Name)).Text $processes
    }
    $infos = @{}
    $names = @(if ($Package) { $Package } else { $installed })
    foreach ($name in $names) { $infos[$name] = Read-PackageInfo $name }
    $labels = @($names | ForEach-Object { Get-PackageLabel $infos[$_] })
    $targets = @(Get-CollectionTargets $names $Package $Choose $labels)

    $out = New-NumberedCollection (Join-Path $script:RepoRoot 'build\logs\android')
    if (-not $out) {
        Write-Warn 'no free collection number under build\logs\android'
        return $result
    }
    $report = @("Dragon's Crown Pro PC Android diagnostics", "collected: $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss zzz'))") +
        @($Header) + ''
    $aborted = $false
    foreach ($name in $targets) {
        Write-Step "Collecting $(Get-PackageLabel $infos[$name])"
        try {
            $summary = @(Save-Package $infos[$name] $out)
            $report += $summary
            foreach ($line in @($summary | Where-Object { $_ -match '^build (fingerprint|check):' })) { Write-Host "  $line" }
        }
        catch {
            # What was already read stays in the summary and the archive.
            $aborted = $true
            Add-Problem 'collection failed' "$name stopped at $($_.InvocationInfo.ScriptName | Split-Path -Leaf):$($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"
        }
        $report += ''
    }
    $collected = Test-CollectedLogs $script:Written.ToArray()
    if (-not $collected) { Add-Problem 'missing' 'no log of the app was collected' }
    $report += @('recovered:') + @($script:Recovered | ForEach-Object { "  $_" })
    if ($script:Unavailable.Count) { $report += @('unavailable:') + @($script:Unavailable | ForEach-Object { "  $_" }) }
    $report += 'files:'
    foreach ($path in $script:Written) {
        $report += ('  {0}  {1} bytes  sha256 {2}' -f $path.Substring($out.Length + 1), (Get-Item -LiteralPath $path).Length,
            (Get-FileSha256 $path))
    }
    if ($script:Notes.Count) { $report += @('', 'notes:') + @($script:Notes | ForEach-Object { "  $_" }) }
    $report += @('', $(if ($script:Problems.Count) { 'problems:' } else { 'problems: none' }))
    if ($script:Problems.Count) { $report += @($script:Problems | ForEach-Object { "  $_" }) }
    $summaryPath = Join-Path $out 'summary.txt'
    [IO.File]::WriteAllText($summaryPath, ((Protect-Secrets ($report -join "`n")) + "`n"), $Utf8)
    $archive = $null
    try { $archive = New-DiagnosticsArchive $out }
    catch { Write-Warn "collection failed: the archive was not written: $($_.Exception.Message)" }
    if (-not $archive) { Write-Warn "no archive written next to $out (the name is taken or archiving failed)" }

    Write-Host ''
    Write-Host 'Recovered:'
    foreach ($line in $script:Recovered) { Write-Host "  $line" }
    if ($script:Unavailable.Count) {
        Write-Host 'Unavailable:'
        foreach ($line in $script:Unavailable) { Write-Host "  $line" }
    }
    Write-Host "Files ($($script:Written.Count)): $out"
    Write-Host "Summary: $summaryPath"
    if ($archive) { Write-Host "Archive: $archive" }
    $result.Code = if ($aborted -or -not $collected) { 1 } else { 0 }
    $result.Out = $out
    $result.Archive = $archive
    $result.Targets = $targets
    return $result
}
