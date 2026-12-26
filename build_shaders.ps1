# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
$ErrorActionPreference = "Stop"
$glslc = "D:\VulkanSDK\1.4.370.0\Bin\glslc.exe"
if (-not (Test-Path $glslc)) {
    throw "glslc.exe not found at $glslc"
}

$shaderDir = Join-Path $PSScriptRoot "shaders"
$outDir = Join-Path $PSScriptRoot "build\shaders"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$extensions = @("*.vert", "*.frag", "*.comp")
$files = Get-ChildItem -Path $shaderDir -Include $extensions -Recurse -File
if ($files.Count -eq 0) {
    Write-Host "No shaders found in $shaderDir"
    exit 0
}

$failed = 0
foreach ($f in $files) {
    $outSpv = Join-Path $outDir ($f.Name + ".spv")
    Write-Host "Compiling $($f.Name) -> $($f.Name).spv"
    & $glslc --target-env=vulkan1.3 -O $f.FullName -o $outSpv
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Failed to compile $($f.Name)"
        $failed++
    }
}

if ($failed -gt 0) {
    exit 1
}
Write-Host "Successfully compiled $($files.Count) shaders to $outDir"
