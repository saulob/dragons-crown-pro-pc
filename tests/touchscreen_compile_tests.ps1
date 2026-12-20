# Compiles the production sources of Touchscreen Mode (or of another -Group) into throwaway
# objects with the build's own commands: zero warnings, nothing linked, the build directory untouched. The release
# group is every source of the other groups, once. Prints
# GROUP|<group>-compile|PASS or FAIL.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$BuildDir, [ValidateSet('touchscreen', 'launcher-language', 'build-parity', 'ai-cooking', 'character-integrity', 'vulkan-renderer', 'aspect-ratio', 'release')][string]$Group = 'touchscreen')

$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $root 'tools\_common.ps1')
$ErrorActionPreference = 'Continue'
Set-StrictMode -Off

$languageUnits = @(
    @{ Source = 'launcher/launcher.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'launcher/settings.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/game_profile.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/game_translation.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/character_art.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/item_catalog.cpp'; Target = 'dcp_launcher_core' }
)
$parityUnits = @(
    @{ Source = 'src/loader.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/boss_battle_hook.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/item_attack_cap.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/kraken_fix.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'launcher/game_profile.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/launcher.cpp'; Target = 'dcp_launcher' }
)
$cookingUnits = @(
    @{ Source = 'src/ai_cooking.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/ai_cooking_hooks.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/ai_cooking_recipes.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/cooking_timer.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/loader.c'; Target = 'dragons_crown_pro' }
)
$integrityUnits = @(
    @{ Source = 'src/boss_battle_telemetry_service.cpp'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/boss_battle_telemetry.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/boss_battle_campaign.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/boss_battle_hook.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/runtime_integrity.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/runtime_cheats.cpp'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/cheat_hooks.cpp'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/cooking_timer.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/loader.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/combat_hooks.cpp'; Target = 'dragons_crown_pro' }
    @{ Source = 'launcher/character_sync.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/character_integrity.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/combat_records.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/launcher.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'src/boss_battle_telemetry_sender.cpp'; Target = 'dragons_crown_pro' }
    @{ Source = 'launcher/incident_report.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/integrity_badge.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'launcher/save_page.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'launcher/editor_page.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'launcher/online_page.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'launcher/leaderboard_page.cpp'; Target = 'dcp_launcher' }
)
$vulkan = 'gpu/shadps4/video_core/renderer_vulkan'
$rendererUnits = @(
    @{ Source = "$vulkan/vk_vertex_input_state.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_graphics_pipeline_key.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_graphics_pipeline.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_instance.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_pipeline_cache.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_pipeline_serialization.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_rasterizer.cpp"; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_draw_prep.cpp"; Target = 'dcpgpu' }
    @{ Source = 'gpu/shadps4/shader_recompiler/frontend/fetch_shader.cpp'; Target = 'dcpgpu' }
    @{ Source = 'launcher/incident_report.cpp'; Target = 'dcp_launcher_core' }
)
$aspectUnits = @(
    @{ Source = 'src/advanced_camera.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/pass_points.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/ultrawide_hooks.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/loader.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/dcp_touchscreen.c'; Target = 'dcp_keys' }
    @{ Source = 'launcher/resolution.c'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/settings.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/launcher.cpp'; Target = 'dcp_launcher' }
    @{ Source = 'gpu/shim/window.cpp'; Target = 'dcpgpu' }
    @{ Source = 'gpu/shim/dcp_settings.cpp'; Target = 'dcpgpu' }
    @{ Source = 'gpu/shim/dcp_options_menu.cpp'; Target = 'dcpgpu' }
    @{ Source = "$vulkan/vk_presenter.cpp"; Target = 'dcpgpu' }
    @{ Source = 'gpu/shadps4/video_core/renderer_opengl/gl_presenter.cpp'; Target = 'dcpgpu' }
)
$units = @(
    @{ Source = 'src/loader.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/runtime_pad.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/touch_absolute.c'; Target = 'dragons_crown_pro' }
    @{ Source = 'src/dcp_touchscreen.c'; Target = 'dcp_keys' }
    @{ Source = 'launcher/settings.cpp'; Target = 'dcp_launcher_core' }
    @{ Source = 'launcher/launcher.cpp'; Target = 'dcp_launcher' }
)
if ($Group -eq 'launcher-language') { $units = $languageUnits }
if ($Group -eq 'build-parity') { $units = $parityUnits }
if ($Group -eq 'ai-cooking') { $units = $cookingUnits }
if ($Group -eq 'character-integrity') { $units = $integrityUnits }
if ($Group -eq 'vulkan-renderer') { $units = $rendererUnits }
if ($Group -eq 'aspect-ratio') { $units = $aspectUnits }
if ($Group -eq 'release') {
    $units = @($units + $languageUnits + $parityUnits + $cookingUnits + $integrityUnits + $rendererUnits + $aspectUnits |
            Group-Object { "$($_.Source)|$($_.Target)" } | ForEach-Object { $_.Group[0] })
}

$failures = 0
$json = (& ninja -C $BuildDir -t compdb 2>$null | Out-String)
$entries = if ($LASTEXITCODE -eq 0 -and $json) { @($json | ConvertFrom-Json) } else { @() }
$work = Join-Path ([IO.Path]::GetTempPath()) "dcp-touchscreen-compile-$PID"
New-Item -ItemType Directory -Force -Path $work | Out-Null
try {
    $running = New-Object System.Collections.Generic.List[object]
    $jobs = @(for ($i = 0; $i -lt $units.Count; $i++) {
            $unit = $units[$i]
            $entry = $entries | Where-Object { ($_.file -replace '\\', '/').EndsWith("/$($unit.Source)") -and
                ($_.output -replace '\\', '/') -match "(^|/)$([regex]::Escape($unit.Target))\.dir/" } | Select-Object -First 1
            if (-not $entry) {
                Write-Host "FAIL: $($unit.Source) is not a source of $($unit.Target) in the configured build"
                $failures++
                continue
            }
            $object = Join-Path $work "unit$i.obj"
            $line = $entry.command -replace ' -MD ', ' ' -replace ' -MT \S+', ' ' -replace ' -MF \S+', ' ' -replace ' -o \S+', " -o `"$object`""
            $script = Join-Path $work "unit$i.cmd"
            [IO.File]::WriteAllText($script, "@echo off`r`ncd /d `"$($entry.directory)`"`r`n$line`r`n")
            while (@($running | Where-Object { -not $_.HasExited }).Count -ge 4) { Start-Sleep -Milliseconds 50 }
            $process = Start-Process -FilePath cmd.exe -ArgumentList @('/d', '/c', "`"$script`"") -WindowStyle Hidden -PassThru `
                -RedirectStandardOutput (Join-Path $work "unit$i.out") -RedirectStandardError (Join-Path $work "unit$i.err")
            $running.Add($process)
            $null = $process.Handle # without it ExitCode reads null once the process is gone
            [pscustomobject]@{ Unit = $unit; Process = $process; Object = $object; Index = $i; Command = $line }
        })
    foreach ($job in $jobs) {
        $job.Process.WaitForExit()
        $lines = @(Get-Content -LiteralPath (Join-Path $work "unit$($job.Index).out"), (Join-Path $work "unit$($job.Index).err") -ErrorAction SilentlyContinue)
        $diagnostics = @($lines | Where-Object { $_ -match '(warning|error):' })
        # The video core builds with the compiler's default warnings.
        $warningPolicy = $job.Unit.Target -eq 'dcpgpu' -or ($job.Command -match ' -Wall ' -and $job.Command -match ' -Wextra ')
        $compiled = $job.Process.ExitCode -eq 0 -and (Test-Path -LiteralPath $job.Object) -and (Get-Item -LiteralPath $job.Object).Length -gt 0
        if ($compiled -and $diagnostics.Count -eq 0 -and $warningPolicy) {
            Write-Host "COMPILE|$($job.Unit.Source)|$($job.Unit.Target)|PASS"
            continue
        }
        $failures++
        Write-Host "COMPILE|$($job.Unit.Source)|$($job.Unit.Target)|FAIL"
        if (-not $warningPolicy) { Write-Host '  the build command carries no -Wall -Wextra' }
        $lines | Select-Object -First 20 | ForEach-Object { Write-Host "  $_" }
    }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
if ($entries.Count -eq 0) { $failures++; Write-Host 'FAIL: ninja -t compdb gave no compile commands' }
Write-Host "GROUP|$Group-compile|$(if ($failures) { 'FAIL' } else { 'PASS' })"
exit $(if ($failures) { 1 } else { 0 })
