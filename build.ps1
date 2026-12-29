# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
param(
    [string]$Config = "Release"
)
$ErrorActionPreference = "Stop"
Write-Host "=== GTIP: Compiling GLSL 460 Shaders to SPIR-V ==="
& (Join-Path $PSScriptRoot "build_shaders.ps1")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== GTIP: Building C++20 Vulkan 1.4 Project with Visual Studio 2026 ==="
$env:PATH = $env:PATH.Replace('/', '\')
$msbuild = "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe"
& $msbuild (Join-Path $PSScriptRoot "GTIP.sln") /p:Configuration=$Config /p:Platform=x64 /p:TrackFileAccess=false /p:MinimalRebuildFromTracking=false /m /nologo /v:minimal
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== GTIP: Build Succeeded ($Config|x64) ==="
$exePath = Join-Path $PSScriptRoot "build\bin\$Config\GTIP.exe"
Write-Host "Executable: $exePath"
Write-Host "=== GTIP: Checking / Baking Pre-Compressed Binary Asset Pack (.gtippack) ==="
$bakeProc = Start-Process -FilePath $exePath -ArgumentList "--bake-assets" -WorkingDirectory $PSScriptRoot -PassThru -Wait
if ($bakeProc.ExitCode -ne 0) {
    Write-Host "WARNING: Asset pack bake exited with code $($bakeProc.ExitCode); runtime will fall back to raw GLB loading."
} else {
    Select-String -Path (Join-Path $PSScriptRoot "gtip_runtime.log") -Pattern "AssetPack" | ForEach-Object { Write-Host $_.Line }
}
