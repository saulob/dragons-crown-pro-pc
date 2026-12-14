# tools\android-logs.ps1 apart from running adb: its decisions and the collection of one package, which reads the device
# only through the caller's Invoke-Adb. Dot-sourced after _common.ps1 by the script and by its tests.

$script:AndroidNamespace = 'io.github.dragonscrownpropc'
$script:AndroidDevPackages = @('io.github.dragonscrownpropc.dev', 'io.github.dragonscrownpropc.dev.x86_64')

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

function Get-InstalledDevPackages([string]$Listing) {
    @(Get-TextLines $Listing | ForEach-Object { ($_ -replace '^package:', '').Trim() } |
        Where-Object { $script:AndroidDevPackages -contains $_ })
}

# The packages to collect: the named one, otherwise every installed development package.
function Get-CollectionTargets([string[]]$Installed, [string]$Package) {
    if ($Package) { return @($Package) }
    return @($Installed)
}

# threadtime lines (date time pid tid level tag: message) of every process that wrote a line naming $Needle.
function Select-ProcessGroups([string[]]$Lines, [string]$Needle) {
    $pids = @{}
    foreach ($line in @($Lines)) {
        if ($line.Contains($Needle) -and $line -match '^\S+\s+\S+\s+(\d+)\s') { $pids[$Matches[1]] = $true }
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
        elseif ($line -match '\[native\] native library: .*, build (\S+), pid \d+\s*$') { $result.Launcher = $Matches[1] }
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

# Kinds: permission denied, missing (a required file), collection failed (adb or the device refused the read).
function Add-Problem([string]$Kind, [string]$Text) {
    $script:Problems.Add("${Kind}: $Text")
    Write-Warn "${Kind}: $Text"
}

function Add-Note([string]$Text) { $script:Notes.Add($Text) }

function Save-Bytes([string]$Path, [byte[]]$Bytes) {
    [IO.File]::WriteAllBytes($Path, $Bytes)
    $script:Written.Add($Path)
}

# An empty result of a successful read is normal (no crash, no exit recorded): a note, not a problem.
function Save-Text([string]$Path, [string[]]$Lines, [string]$EmptyNote) {
    $Lines = @($Lines | Where-Object { $null -ne $_ })
    $text = if ($Lines.Count) { ($Lines -join "`n") + "`n" } else { '' }
    Save-Bytes $Path $Utf8.GetBytes($text)
    if (-not $Lines.Count -and $EmptyNote) { Add-Note $EmptyNote }
}

function Save-Package([string]$Name, [string]$Out) {
    $dir = Join-Path $Out $Name
    New-Item -ItemType Directory -Path $dir | Out-Null
    $summary = @("package: $Name")

    $versionLines = @(Get-TextLines (Get-AdbText @('shell', 'dumpsys', 'package', $Name)).Text |
        Where-Object { $_ -match '^\s*versionName=' } | Select-Object -First 1)
    if ($versionLines.Count) { $summary += "version: $($versionLines[0].Trim() -replace '^versionName=', '')" }

    $listing = Get-AdbText @('exec-out', 'run-as', $Name, 'ls', '-1', 'files/logs')
    $sessions = @(Get-SessionLogNames $listing.Text)
    if ($listing.Code -ne 0 -or $listing.Text -match 'not debuggable|Permission denied|No such file') {
        $reason = @(Get-TextLines ($listing.Text + "`n" + $listing.Error))
        $text = if ($reason.Count) { $reason[0] } else { "exit $($listing.Code)" }
        Add-Problem (Get-ProblemKind $text) "$Name session logs not readable with run-as: $text"
    }
    foreach ($session in $sessions) {
        $file = Invoke-Adb @('exec-out', 'run-as', $Name, 'cat', "files/logs/$session")
        if ($file.Code -ne 0) {
            Add-Problem (Get-ProblemKind $file.Error) "$Name/$session could not be read: $($file.Error)"
            continue
        }
        Save-Bytes (Join-Path $dir $session) $file.Bytes
        if ($file.Bytes.Length -eq 0) { Add-Problem 'missing' "$Name/$session is empty" }
    }
    $summary += "session logs: $($sessions.Count) ($($sessions -join ', '))"

    $diagListing = Get-AdbText @('exec-out', 'run-as', $Name, 'ls', '-1', 'files/logs/diag')
    $diagImages = @()
    if ($diagListing.Code -eq 0 -and $diagListing.Text -notmatch 'No such file|Permission denied') {
        $diagImages = @(Get-DiagImageNames $diagListing.Text)
    }
    if ($diagImages.Count) {
        $diagDir = Join-Path $dir 'diag'
        New-Item -ItemType Directory -Path $diagDir | Out-Null
        foreach ($img in $diagImages) {
            $imgFile = Invoke-Adb @('exec-out', 'run-as', $Name, 'cat', "files/logs/diag/$img")
            if ($imgFile.Code -eq 0 -and $imgFile.Bytes.Length -gt 0) {
                Save-Bytes (Join-Path $diagDir $img) $imgFile.Bytes
            }
            else {
                Add-Note "$Name/diag/$img could not be read"
            }
        }
    }
    $summary += "diagnostic images: $($diagImages.Count)"

    # The driver choice, its crash recovery record and the GPU the last game start reported.
    $stateListing = Get-AdbText @('exec-out', 'run-as', $Name, 'ls', '-1', 'files/vulkan-driver')
    $stateFiles = @()
    if ($stateListing.Code -eq 0 -and $stateListing.Text -notmatch 'No such file|Permission denied') {
        $stateFiles = @(Get-DriverStateNames $stateListing.Text)
    }
    if ($stateFiles.Count) {
        $driverDir = Join-Path $dir 'driver'
        New-Item -ItemType Directory -Path $driverDir | Out-Null
        foreach ($stateFile in $stateFiles) {
            $file = Invoke-Adb @('exec-out', 'run-as', $Name, 'cat', "files/vulkan-driver/$stateFile")
            if ($file.Code -eq 0) { Save-Bytes (Join-Path $driverDir $stateFile) $file.Bytes }
            else { Add-Problem (Get-ProblemKind $file.Error) "$Name driver state $stateFile could not be read: $($file.Error)" }
        }
    }
    $summary += "driver state files: $($stateFiles.Count) ($($stateFiles -join ', '))"

    $newest = @($sessions | ForEach-Object { Join-Path $dir $_ } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -Last 1)
    if ($newest.Count) {
        $logged = Get-LoggedBuild @(Get-TextLines ([IO.File]::ReadAllText($newest[0], $Utf8)))
        $launcherBuild = if ($logged.Launcher) { $logged.Launcher } else { 'none (an APK built before build fingerprints)' }
        $summary += "build in the newest session log: $launcherBuild"
        if ($logged.Check) { $summary += "build check in the newest session log: $($logged.Check)" }
    }
    $installedSha = ''
    $apkPath = Get-BaseApkPath (Get-AdbText @('shell', 'pm', 'path', $Name)).Text
    if ($apkPath) { $installedSha = Get-Sha256Field (Get-AdbText @('shell', 'sha256sum', $apkPath)).Text }
    if ($installedSha) { $summary += "installed APK SHA-256: $installedSha" }
    else { Add-Note "${Name}: the installed APK's SHA-256 could not be read" }
    $abi = if ($Name.EndsWith('.x86_64')) { 'x86_64' } else { 'arm64-v8a' }
    $recordPath = Join-Path $script:RepoRoot "build\android\apk\dragons-crown-pro-pc-android-$abi-debug.build.txt"
    $record = if (Test-Path -LiteralPath $recordPath -PathType Leaf) { Read-BuildRecord ([IO.File]::ReadAllText($recordPath)) } else { $null }
    $summary += Get-BuildComparison $installedSha $record

    $uid = Get-PackageUid (Get-AdbText @('shell', 'pm', 'list', 'packages', '-U', $Name)).Text $Name
    if ($uid) {
        $logcat = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'main', '-b', 'system', '-b', 'crash', "--uid=$uid")
        if ($logcat.Code -eq 0) {
            $lines = @(Get-TextLines $logcat.Text)
            Save-Text (Join-Path $dir 'logcat_app.txt') $lines "$Name logcat: no lines in the buffers"
            $summary += "logcat (uid $uid, all processes): $($lines.Count) lines"
        }
        else { Add-Problem 'collection failed' "$Name logcat --uid: $($logcat.Error)" }
    }
    else { Add-Problem 'collection failed' "$Name uid not found; its logcat was not collected" }

    # Tombstones are written by crash_dump, not under the app's uid: keep the dump processes that name the package.
    $crash = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'crash')
    if ($crash.Code -eq 0) {
        $crashLines = @(Select-ProcessGroups @(Get-TextLines $crash.Text) $Name)
        Save-Text (Join-Path $dir 'logcat_crash.txt') $crashLines "$Name crash buffer: no crash entries found"
        $summary += "crash buffer: $($crashLines.Count) lines"
    }
    else { Add-Problem 'collection failed' "$Name crash buffer: $($crash.Error)" }
    $system = Get-AdbText @('logcat', '-d', '-v', 'threadtime', '-b', 'system', '-b', 'events')
    if ($system.Code -eq 0) {
        $systemLines = @(Get-TextLines $system.Text | Where-Object { $_.Contains($Name) } |
            ForEach-Object { Protect-SystemLine $_ })
        Save-Text (Join-Path $dir 'logcat_system.txt') $systemLines "$Name system and event lines: none name the package"
        $summary += "system and event lines naming the package: $($systemLines.Count) (other packages redacted)"
    }
    else { Add-Problem 'collection failed' "$Name system and event buffers: $($system.Error)" }

    # Crash reports the system keeps after logcat has rotated them out.
    $kept = @()
    foreach ($tag in @('data_app_native_crash', 'data_app_crash')) {
        $dropbox = Get-AdbText @('shell', 'dumpsys', 'dropbox', '--print', $tag)
        if ($dropbox.Code -eq 0) { $kept += @(Select-DropboxEntries @(Get-TextLines $dropbox.Text) $Name) }
        else { Add-Problem 'collection failed' "$Name dropbox ${tag}: $($dropbox.Error)" }
    }
    Save-Text (Join-Path $dir 'dropbox_crashes.txt') $kept "$Name dropbox: no crash report kept"

    $exits = Get-AdbText @('shell', 'dumpsys', 'activity', 'exit-info', $Name)
    if ($exits.Code -eq 0) {
        Save-Text (Join-Path $dir 'exit_info.txt') @(Get-TextLines $exits.Text) "$Name exit-info: no recorded exits"
    }
    else { Add-Problem 'collection failed' "$Name exit-info: $($exits.Error)" }
    return $summary
}
