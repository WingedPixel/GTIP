# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
param(
    [string]$Config = "Release",
    [int]$Frames = 30,
    [int]$Width = 1280,
    [int]$Height = 720,
    [switch]$CaptureAll
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$ExePath = Join-Path $RepoRoot "build\bin\$Config\GTIP.exe"
$OutDir = Join-Path $RepoRoot "build\validation"

if (-not (Test-Path $ExePath)) {
    Write-Error "Executable not found: $ExePath. Run build.ps1 first."
    exit 1
}

# Auto-detect Vulkan SDK layer path if VK_LAYER_PATH is not already set
if (-not $env:VK_LAYER_PATH) {
    $sdkBins = @(
        "$env:VULKAN_SDK\Bin",
        "D:\VulkanSDK\1.4.370.0\Bin",
        "C:\VulkanSDK\1.4.370.0\Bin"
    )
    foreach ($b in $sdkBins) {
        if ($b -and (Test-Path (Join-Path $b "VkLayer_khronos_validation.json"))) {
            $env:VK_LAYER_PATH = $b
            break
        }
    }
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$scenarios = @(
    @{ Name = "city_clear";    Args = @("--headless", "--validate", "--frames", "$Frames", "--width", "$Width", "--height", "$Height", "--camera", "city",  "--weather", "clear", "--no-hud", "--capture", (Join-Path $OutDir "city_clear.png")) },
    @{ Name = "ocean_waves";   Args = @("--headless", "--validate", "--frames", "$Frames", "--width", "$Width", "--height", "$Height", "--camera", "ocean", "--weather", "clear", "--no-hud", "--capture", (Join-Path $OutDir "ocean_waves.png")) }
)

if ($CaptureAll) {
    $scenarios += @(
        @{ Name = "rainy_city";     Args = @("--headless", "--validate", "--frames", "$Frames", "--width", "$Width", "--height", "$Height", "--camera", "city",   "--weather", "rainy", "--no-hud", "--capture", (Join-Path $OutDir "rainy_city.png")) },
        @{ Name = "wire_overlay";   Args = @("--headless", "--validate", "--frames", "$Frames", "--width", "$Width", "--height", "$Height", "--camera", "ocean",  "--wireframe", "overlay", "--no-hud", "--capture", (Join-Path $OutDir "wire_overlay.png")) },
        @{ Name = "rvt_pages";      Args = @("--headless", "--validate", "--frames", "$Frames", "--width", "$Width", "--height", "$Height", "--camera", "city",   "--debug-view", "18", "--no-hud", "--capture", (Join-Path $OutDir "rvt_pages.png")) },
        @{ Name = "debug_dropdown"; Args = @("--headless", "--validate", "--frames", "$Frames", "--width", "$Width", "--height", "$Height", "--camera", "city",   "--debug-view", "18", "--debug-menu", "--capture", (Join-Path $OutDir "debug_dropdown.png")) }
    )
}

Write-Host "=== GTIP Headless Offscreen Vulkan Validation Suite ($Config, ${Width}x${Height}, $Frames frames/case) ==="
$failed = 0
foreach ($sc in $scenarios) {
    Write-Host "`n--- Running headless scenario: $($sc.Name) ---"
    $p = Start-Process -FilePath $ExePath -ArgumentList $sc.Args -WorkingDirectory $RepoRoot -PassThru -Wait
    $log = Get-Content (Join-Path $RepoRoot "gtip_runtime.log") -ErrorAction SilentlyContinue
    $summary = $log | Where-Object { $_ -match "HEADLESS VALIDATION|Frame Sanity|VALIDATION ERROR|Captured headless|FAILED|CRASH" }
    $summary | ForEach-Object { Write-Host $_ }
    if ($p.ExitCode -ne 0) {
        Write-Host "FAIL: Scenario '$($sc.Name)' exited with code $($p.ExitCode)" -ForegroundColor Red
        $failed++
    } else {
        Write-Host "PASS: Scenario '$($sc.Name)' (ExitCode=0)" -ForegroundColor Green
    }
}

if ($failed -gt 0) {
    Write-Host "`n=== HEADLESS VALIDATION FAILED ($failed scenario(s)) ===" -ForegroundColor Red
    exit 1
}
Write-Host "`n=== ALL HEADLESS OFFSCREEN VALIDATION SCENARIOS PASSED ===" -ForegroundColor Green
Write-Host "Captured PNGs saved in: $OutDir"
