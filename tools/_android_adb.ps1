# Finding and running adb, shared by the Android tools. Dot-sourced after _common.ps1.

function Get-Adb {
    $sdk = Get-AndroidSdk
    foreach ($name in @('adb.exe', 'adb')) {
        if ($sdk) {
            $candidate = Join-Path (Join-Path $sdk 'platform-tools') $name
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
    }
    foreach ($name in @('adb.exe', 'adb')) {
        $onPath = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($onPath) { return $onPath.Source }
    }
    return $null
}

function ConvertTo-Argument([string]$Value) {
    if ($Value -match '[\s"]') { return '"' + ($Value -replace '"', '\"') + '"' }
    return $Value
}

# Runs adb with a time limit; stdout is kept as bytes (session logs are copied unchanged).
function Invoke-Adb([string[]]$Arguments) {
    $all = @()
    if ($script:DeviceSerial) { $all += @('-s', $script:DeviceSerial) }
    $all += $Arguments
    $info = New-Object System.Diagnostics.ProcessStartInfo($script:Adb)
    $info.Arguments = ($all | ForEach-Object { ConvertTo-Argument $_ }) -join ' '
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($info)
    $stdout = New-Object System.IO.MemoryStream
    $copy = $process.StandardOutput.BaseStream.CopyToAsync($stdout)
    $stderr = $process.StandardError.ReadToEndAsync()
    $timedOut = -not $process.WaitForExit($AdbTimeoutSeconds * 1000)
    if ($timedOut) {
        try { $process.Kill() } catch { }
        [void]$process.WaitForExit(5000)
    }
    [void]$copy.Wait(5000)
    [void]$stderr.Wait(5000)
    $result = [pscustomobject]@{
        Code     = if ($timedOut) { -1 } else { $process.ExitCode }
        Bytes    = $stdout.ToArray()
        Error    = if ($timedOut) { "timed out after $AdbTimeoutSeconds s" } elseif ($stderr.IsCompleted) { $stderr.Result.Trim() } else { '' }
    }
    $process.Dispose()
    return $result
}
