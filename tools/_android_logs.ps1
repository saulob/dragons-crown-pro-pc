# The decisions of tools\android-logs.ps1 that need no device; dot-sourced by it and by its tests.

$script:AndroidNamespace = 'io.github.dragonscrownpropc'
$script:AndroidDevPackages = @('io.github.dragonscrownpropc.dev', 'io.github.dragonscrownpropc.dev.x86_64')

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
