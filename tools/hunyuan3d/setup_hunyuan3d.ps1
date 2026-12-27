# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
<#
.SYNOPSIS
  Sets up Tencent Hunyuan3D-2 locally inside tools/hunyuan3d/ for Windows + RTX 3060 (12 GB VRAM).
#>
$ErrorActionPreference = "Stop"

$Root = $PSScriptRoot
$RepoDir = Join-Path $Root "Hunyuan3D-2"
$VenvDir = Join-Path $Root ".venv"
$VenvPy  = Join-Path $VenvDir "Scripts\python.exe"
$VenvPip = Join-Path $VenvDir "Scripts\pip.exe"

# 1. Locate Python 3.11
$Py311Candidates = @(
    "$env:LOCALAPPDATA\Programs\Python\Python311\python.exe",
    "C:\Program Files\Python311\python.exe",
    "C:\Python311\python.exe"
)
$Py311 = $Py311Candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $Py311) {
    throw "Python 3.11 not found. Install via: winget install -e --id Python.Python.311"
}
Write-Host "=== Using Python 3.11: $Py311 ==="

# 2. Clone Tencent-Hunyuan/Hunyuan3D-2
if (-not (Test-Path $RepoDir)) {
    Write-Host "=== Cloning Tencent-Hunyuan/Hunyuan3D-2 ==="
    git clone --depth 1 https://github.com/Tencent-Hunyuan/Hunyuan3D-2.git $RepoDir
} else {
    Write-Host "=== Hunyuan3D-2 repo already present at $RepoDir ==="
}

# 3. Create Python 3.11 virtual environment
if (-not (Test-Path $VenvPy)) {
    Write-Host "=== Creating Python 3.11 virtual environment ==="
    & $Py311 -m venv $VenvDir
}
& $VenvPy -m pip install --upgrade pip setuptools wheel

# 4. Install PyTorch 2.5.1 + CUDA 12.4 (matches prebuilt Windows custom_rasterizer wheel!)
Write-Host "=== Installing PyTorch 2.5.1 + CUDA 12.4 ==="
& $VenvPip install torch==2.5.1 torchvision==0.20.1 torchaudio==2.5.1 --index-url https://download.pytorch.org/whl/cu124

# 5. Install Hunyuan3D-2 core requirements + pin diffusers/transformers compatible with torch 2.5.1+cu124
Write-Host "=== Installing Hunyuan3D-2 Python dependencies ==="
& $VenvPip install --extra-index-url https://download.pytorch.org/whl/cu124 -r (Join-Path $RepoDir "requirements.txt")
& $VenvPip install "diffusers==0.32.2" "transformers==4.49.0" "huggingface-hub==0.28.1" "accelerate==1.3.0"
& $VenvPip install --no-deps -e $RepoDir

# 6. Install prebuilt Windows cp311+torch251+cu124 custom_rasterizer wheel
$WheelName = "custom_rasterizer-0.1.0+torch251.cuda124-cp311-cp311-win_amd64.whl"
$WheelPath = Join-Path $Root $WheelName
if (-not (Test-Path $WheelPath)) {
    Write-Host "=== Downloading prebuilt Windows custom_rasterizer wheel (cp311 / torch 2.5.1 / cu124) ==="
    $WheelUrl = "https://huggingface.co/doang/ComfyUI-Wheels/resolve/main/$WheelName"
    Invoke-WebRequest -Uri $WheelUrl -OutFile $WheelPath
}
& $VenvPip install --force-reinstall $WheelPath

# 7. Compile differentiable_renderer (mesh_processor) directly with Visual Studio 2026/2022 C++
$DiffDir = Join-Path $RepoDir "hy3dgen\texgen\differentiable_renderer"
Write-Host "=== Compiling differentiable_renderer (mesh_processor) with MSVC ==="
$VsBat = "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $VsBat)) {
    $VsBat = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
}
if (Test-Path $VsBat) {
    $PyInc = & $VenvPy -c "import sysconfig; print(sysconfig.get_path('include'))"
    $PyBind = & $VenvPy -c "import pybind11; print(pybind11.get_include())"
    $PyLib = & $VenvPy -c "import sysconfig, os; print(os.path.join(sysconfig.get_config_var('installed_base'), 'libs'))"
    $ExtSuf = & $VenvPy -c "import sysconfig; print(sysconfig.get_config_var('EXT_SUFFIX'))"
    cmd /c "call `"$VsBat`" >nul && cd /d `"$DiffDir`" && cl /O2 /std:c++17 /EHsc /LD /MD /DWIN32_LEAN_AND_MEAN /bigobj /I`"$PyInc`" /I`"$PyBind`" mesh_processor.cpp /Fe:mesh_processor$ExtSuf /link /LIBPATH:`"$PyLib`" python311.lib"
} else {
    Write-Warning "Visual Studio vcvars64.bat not found; skipping mesh_processor compilation."
}

# 8. Verify CUDA + Hunyuan3D-2 imports
Write-Host "=== Verifying Hunyuan3D-2 environment ==="
& $VenvPy -c "import torch, trimesh, hy3dgen, custom_rasterizer; print('PyTorch:', torch.__version__, 'CUDA:', torch.cuda.is_available(), torch.cuda.get_device_name(0) if torch.cuda.is_available() else 'CPU'); from hy3dgen.texgen.differentiable_renderer import mesh_processor; print('mesh_processor OK!')"
Write-Host "=== GTIP Hunyuan3D-2 Setup Complete ==="
