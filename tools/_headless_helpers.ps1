# Local game builds and the headless boot commands of tools\test.ps1. Dot-sourced by test.ps1 and tests\test_runner_tests.ps1:
# needs $script:RepoRoot, $buildDir and Skipped (tools\_test_runner.ps1).

# The boot image (build\image, then build\research\image) and prepared /app0 folder (game\prepared, same folder name) of a
# local build such as CUSA07001-1.02; nothing when it is not here.
function Find-LocalGameBuild([string]$Build) {
    foreach ($images in (Join-Path $script:RepoRoot 'build\image'), (Join-Path $script:RepoRoot 'build\research\image')) {
        foreach ($dir in @(Get-ChildItem -LiteralPath $images -Directory -ErrorAction SilentlyContinue)) {
            $json = Join-Path $dir.FullName 'image.json'
            $app0 = Join-Path $script:RepoRoot "game\prepared\$($dir.Name)"
            if (-not (Test-Path -LiteralPath (Join-Path $dir.FullName 'boot.bin')) -or -not (Test-Path -LiteralPath $json) -or
                -not (Test-Path -LiteralPath (Join-Path $app0 'DRACRO.CPK'))) { continue }
            $meta = Get-Content -LiteralPath $json -Raw | ConvertFrom-Json
            if ("$($meta.title_id)-$($meta.app_ver -replace '^0', '')" -eq $Build) {
                return [pscustomobject]@{ Image = $dir.FullName; App0 = $app0 }
            }
        }
    }
}

function Get-BigEndian32([byte[]]$Bytes, [int]$At) {
    [uint32](([uint32]$Bytes[$At] -shl 24) -bor ([uint32]$Bytes[$At + 1] -shl 16) -bor ([uint32]$Bytes[$At + 2] -shl 8) -bor [uint32]$Bytes[$At + 3])
}

# Title id, version and category (gd: game, gp: update) of a PS4 PKG, from its param.sfo entry (stored unencrypted).
function Read-PkgIdentity([string]$Path) {
    $stream = $null
    try {
        $stream = [IO.File]::OpenRead($Path)
        $head = New-Object byte[] 0x20
        if ($stream.Read($head, 0, $head.Length) -ne $head.Length -or (Get-BigEndian32 $head 0) -ne 0x7F434E54) { return $null }
        $count = Get-BigEndian32 $head 0x10
        if ($count -gt 4096) { return $null }
        $table = New-Object byte[] ($count * 32)
        $stream.Position = Get-BigEndian32 $head 0x18
        if ($stream.Read($table, 0, $table.Length) -ne $table.Length) { return $null }
        for ($i = 0; $i -lt $count; $i++) {
            if ((Get-BigEndian32 $table ($i * 32)) -ne 0x1000) { continue }
            $size = Get-BigEndian32 $table ($i * 32 + 20)
            if ($size -lt 20 -or $size -gt 65536) { return $null }
            $sfo = New-Object byte[] $size
            $stream.Position = Get-BigEndian32 $table ($i * 32 + 16)
            if ($stream.Read($sfo, 0, $size) -ne $size -or [BitConverter]::ToUInt32($sfo, 0) -ne 0x46535000) { return $null }
            $keys = [BitConverter]::ToUInt32($sfo, 8); $data = [BitConverter]::ToUInt32($sfo, 12)
            $values = @{}
            for ($k = 0; $k -lt [BitConverter]::ToUInt32($sfo, 16) -and 20 + $k * 16 + 16 -le $size; $k++) {
                $entry = 20 + $k * 16
                $keyAt = $keys + [BitConverter]::ToUInt16($sfo, $entry)
                $keyEnd = [Array]::IndexOf($sfo, [byte]0, [int]$keyAt)
                $valueAt = $data + [BitConverter]::ToUInt32($sfo, $entry + 12)
                $length = [BitConverter]::ToUInt32($sfo, $entry + 4)
                if ($keyEnd -lt 0 -or $valueAt + $length -gt $size) { continue }
                $values[[Text.Encoding]::ASCII.GetString($sfo, $keyAt, $keyEnd - $keyAt)] = [Text.Encoding]::ASCII.GetString($sfo, $valueAt, $length).TrimEnd([char]0)
            }
            if (-not $values.TITLE_ID -or -not $values.APP_VER) { return $null }
            return [pscustomobject]@{ Path = $Path; TitleId = $values.TITLE_ID; Category = $values.CATEGORY
                                      Build = "$($values.TITLE_ID)-$($values.APP_VER -replace '^0', '')" }
        }
    } catch {
        return $null
    } finally {
        if ($stream) { $stream.Dispose() }
    }
}

# The PKGs in the folders the installed games came from (the layers of each game\prepared view).
function Find-LocalPackages {
    $folders = @(Get-ChildItem -LiteralPath (Join-Path $script:RepoRoot 'game\prepared') -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            $view = Join-Path $_.FullName '.dcp_view.json'
            if (Test-Path -LiteralPath $view) {
                try { @((Get-Content -LiteralPath $view -Raw | ConvertFrom-Json).layers) | ForEach-Object { Split-Path -Parent $_ } } catch { }
            }
        } | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Sort-Object -Unique)
    foreach ($folder in $folders) {
        foreach ($pkg in @(Get-ChildItem -LiteralPath $folder -Filter '*.pkg' -File -ErrorAction SilentlyContinue)) {
            $identity = Read-PkgIdentity $pkg.FullName
            if ($identity) { $identity }
        }
    }
}

function Test-StagedImageCurrent([string]$Image) {
    $boot = Join-Path $Image 'boot.bin'
    if (-not (Test-Path -LiteralPath $boot)) { return $false }
    $built = (Get-Item -LiteralPath $boot).LastWriteTime
    foreach ($source in 'launcher\boot_image.cpp', 'launcher\game_profile.h', 'launcher\atlas_signatures.cpp', 'src\character_highlight_core.h') {
        if ((Get-Item -LiteralPath (Join-Path $script:RepoRoot $source)).LastWriteTime -gt $built) { return $false }
    }
    $true
}

function Invoke-StagingLoader([string[]]$Arguments, [string]$Data, [int]$Seconds) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = Join-Path $buildDir 'bin\dragons_crown_pro.exe'
    $info.Arguments = ($Arguments | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join ' '
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    if ($Data) {
        $info.EnvironmentVariables['RECOMPLAUNCHER'] = '1'
        $info.EnvironmentVariables['RECOMPLAUNCHER_DATA'] = $Data
    }
    $process = [System.Diagnostics.Process]::Start($info)
    $errors = $process.StandardError.ReadToEndAsync()
    $output = $process.StandardOutput.ReadToEndAsync()
    if (-not $process.WaitForExit($Seconds * 1000)) {
        $process.Kill()
        $process.WaitForExit()
        return [pscustomobject]@{ Code = -1; Text = "stopped after $Seconds s" }
    }
    [pscustomobject]@{ Code = $process.ExitCode; Text = (($output.Result + $errors.Result) -split "`r?`n" | Where-Object { $_ } | Select-Object -Last 3) -join ' | ' }
}

# A build that is not installed here, installed by the launcher's own headless installer (--dcp-prepare) from the local
# PKGs into build\test-runtime\staged\<title id>, an isolated data folder the updates of one title share. The installed
# game is never touched; the staged one is kept for the next runs.
# Every result of Get-StagedGameBuild has the same four properties: Skip and Failed are empty on success.
function New-StagedBuild([string]$Image = '', [string]$App0 = '', [string]$Skip = '', [string]$Failed = '') {
    [pscustomobject]@{ Image = $Image; App0 = $App0; Skip = $Skip; Failed = $Failed }
}

function Get-StagedGameBuild([string]$Build) {
    $title = $Build.Split('-')[0]
    $stagedRoot = [IO.Path]::GetFullPath((Join-Path $script:RepoRoot 'build\test-runtime\staged'))
    $data = [IO.Path]::GetFullPath((Join-Path $stagedRoot $title))
    if (-not $data.StartsWith($stagedRoot + '\', [StringComparison]::OrdinalIgnoreCase) -or $title -notmatch '^[A-Z]{4}\d{5}$') {
        return New-StagedBuild -Skip "$Build is not a build name"
    }
    $image = Join-Path $data "game\image\$Build"
    $app0 = Join-Path $data "game\prepared\$Build"
    if (-not (Test-Path -LiteralPath (Join-Path $image 'boot.bin')) -or -not (Test-Path -LiteralPath (Join-Path $app0 'DRACRO.CPK'))) {
        $packages = @(Find-LocalPackages)
        $update = $packages | Where-Object { $_.Build -eq $Build } | Select-Object -First 1
        $base = $packages | Where-Object { $_.TitleId -eq $title -and $_.Category -eq 'gd' } | Select-Object -First 1
        if (-not $update) { return New-StagedBuild -Skip "$Build is not installed here and no $Build PKG is next to the installed games' PKGs" }
        if (-not $base) { return New-StagedBuild -Skip "$Build needs the $title base game PKG, which is not next to the installed games' PKGs" }
        New-Item -ItemType Directory -Force -Path $data | Out-Null
        $arguments = @('--dcp-prepare', "--game=$($base.Path)")
        if ($update.Path -ne $base.Path) { $arguments += "--update=$($update.Path)" }
        Write-Host "  staging $Build from $(Split-Path -Leaf $base.Path)$(if ($update.Path -ne $base.Path) { ' + ' + (Split-Path -Leaf $update.Path) }) in $data"
        $run = Invoke-StagingLoader $arguments $data 600
        if ($run.Code -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $image 'boot.bin'))) {
            return New-StagedBuild -Failed "staging $Build with the headless installer failed (exit code $($run.Code)): $($run.Text)"
        }
    } elseif (-not (Test-StagedImageCurrent $image)) {
        $run = Invoke-StagingLoader @('--prepare-image', $app0, $image) '' 120
        if ($run.Code -ne 0) { return New-StagedBuild -Failed "the staged $Build boot image could not be rebuilt (exit code $($run.Code)): $($run.Text)" }
    }
    New-StagedBuild -Image $image -App0 $app0
}

# The save a control boot starts from: the local user's savedata\1\<title id>, copied by the test, never written.
function Find-LocalSeedSave([string]$TitleId) {
    $save = Join-Path $script:RepoRoot "user\savedata\1\$TitleId"
    if (Test-Path -LiteralPath (Join-Path $save 'SAVEDATA00')) { return $save }
}

# A headless boot of a local build (tests\headless_boot_tests.ps1): installed, else staged from the local PKGs; SKIPPED,
# never passed, when neither is possible.
function Get-HeadlessBootCommand([string]$Build, [string[]]$Options, [switch]$SeedSave) {
    $found = Find-LocalGameBuild $Build
    if (-not $found) {
        $staged = Get-StagedGameBuild $Build
        if ($staged.Skip) { return Skipped $staged.Skip }
        if ($staged.Failed) {
            $report = "Write-Host 'FAIL: $($staged.Failed -replace "'", "''")'; exit 1"
            return [pscustomobject]@{ Skip = ''; File = 'powershell'
                                      Arguments = @('-NoProfile', '-NonInteractive', '-EncodedCommand', [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($report))) }
        }
        $found = $staged
    }
    if ($SeedSave) {
        $title = $Build.Split('-')[0]
        $save = Find-LocalSeedSave $title
        if (-not $save) { return Skipped "no local $title save in user\savedata\1 to start from (without one the game stops at its own first-run save step, which waits for the player)" }
        $Options += @('-SeedSave', $save)
    }
    [pscustomobject]@{ Skip = ''; File = 'powershell'
                       Arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
                                     (Join-Path $script:RepoRoot 'tests\headless_boot_tests.ps1'),
                                     '-Exe', (Join-Path $buildDir 'bin\dragons_crown_pro.exe'), '-Image', $found.Image,
                                     '-App0', $found.App0) + $Options }
}
