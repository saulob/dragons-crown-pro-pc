# Static link-closure test for tools\test.ps1: every executable target in CMakeLists.txt that compiles a source calling
# a shared service (startup phase, guest thread wait tracking) must also compile or link its definition. Reads text only.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$cmake = Get-Content -Raw -LiteralPath (Join-Path $root 'CMakeLists.txt')

$services = @(
    @{ Name = 'startup phase'; Call = '\bdcp_startup_(phase|milestone)\w*\s*\('; Define = 'src/startup_phase.c'
       Libs = 'dcp_startup_phase', 'dcp_launcher_core', 'dcp_launcher', 'dcpgpu' },
    @{ Name = 'guest thread waits'; Call = '\bruntime_thread_(wait_begin|wait_end|track_waits|report_waits)\s*\('; Define = 'src/runtime_thread.c'; Libs = @() }
)

$runtime = [regex]::Match($cmake, 'set\(DCP_RUNTIME_SOURCES(.*?)\)', 'Singleline').Groups[1].Value
$runtimeSources = @([regex]::Matches($runtime, 'src/[\w/]+\.(?:c|cpp)') | ForEach-Object { $_.Value })

$sourceCache = @{}
function Get-SourceText([string]$Relative) {
    if (-not $sourceCache.ContainsKey($Relative)) {
        $path = Join-Path $root $Relative
        $sourceCache[$Relative] = if (Test-Path -LiteralPath $path) { Get-Content -Raw -LiteralPath $path } else { '' }
    }
    $sourceCache[$Relative]
}

$failures = 0
$checked = 0
foreach ($m in [regex]::Matches($cmake, 'add_executable\((?<name>\S+)(?<body>.*?)\)\s*\n', 'Singleline')) {
    $name = $m.Groups['name'].Value
    $body = $m.Groups['body'].Value.Replace('${DCP_RUNTIME_SOURCES}', ($runtimeSources -join ' '))
    $sources = @([regex]::Matches($body, '(?:src|tests|launcher|gpu)/[\w/]+\.(?:c|cpp)') | ForEach-Object { $_.Value })
    foreach ($extra in [regex]::Matches($cmake, "target_sources\($([regex]::Escape($name))\s+PRIVATE\s+([^\)]*)\)")) {
        $sources += @([regex]::Matches($extra.Groups[1].Value, 'src/[\w/]+\.(?:c|cpp)') | ForEach-Object { $_.Value })
    }
    $withIncluded = @($sources)
    foreach ($s in $sources) {
        foreach ($inc in [regex]::Matches((Get-SourceText $s), '#include\s+"(?:\.\./src/)?([\w/]+\.(?:c|cpp))"')) {
            $withIncluded += "src/$($inc.Groups[1].Value)"
        }
    }
    $links = ''
    foreach ($l in [regex]::Matches($cmake, "target_link_libraries\($([regex]::Escape($name))\s([^\)]*)\)")) { $links += ' ' + $l.Groups[1].Value }
    foreach ($service in $services) {
        $callers = @($withIncluded | Where-Object { (Get-SourceText $_) -match $service.Call } | Select-Object -Unique)
        if ($callers.Count -eq 0 -or $callers -eq $service.Define) { continue }
        $checked++
        $defined = $withIncluded -contains $service.Define
        foreach ($lib in $service.Libs) { if ($links -match "\b$lib\b") { $defined = $true } }
        if (-not $defined) {
            Write-Host "FAIL: $name compiles $($callers -join ', ') (calls $($service.Name)) but not $($service.Define)" -ForegroundColor Red
            $failures++
        }
    }
}
if ($checked -eq 0) { Write-Host 'FAIL: no target using a shared service was found; update this test'; $failures++ }
if ($failures -gt 0) { exit 1 }
Write-Host "link closure: $checked target/service pairs resolved"
