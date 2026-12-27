# GTIP Local Hunyuan3D-2 + Blender MCP Asset Pipeline

This directory contains GTIP's reproducible local **Image-to-3D** pipeline using **Tencent Hunyuan3D-2** tuned for an **NVIDIA RTX 3060 (12 GB VRAM)** on Windows, paired with the official **Blender Lab MCP** workflow for final cleanup, wheel snapping, decimation, or rigging.

## Directory Layout
- `generate_asset.py` — Sequential low-VRAM CLI (`Shape DiT -> VRAM flush -> FaceReducer -> Paint Texture -> .glb`).
- `setup_hunyuan3d.ps1` — One-shot repeatable Windows setup script (Python 3.11 `.venv`, PyTorch CUDA 12.4, Hunyuan3D-2, prebuilt `custom_rasterizer`, and MSVC-compiled `mesh_processor`).
- Ignored by git (`.gitignore`): `.venv/`, `Hunyuan3D-2/`, `cache/`, `concepts/`, `output/`.

## Quick Usage

Generate a textured `.glb` directly from a studio concept PNG:
```powershell
.\tools\hunyuan3d\.venv\Scripts\python.exe tools\hunyuan3d\generate_asset.py `
    --input tools\hunyuan3d\concepts\sports_car.png `
    --output assets\vehicles\sports_car.glb `
    --faces 22000 `
    --target-length 4.60
```

Fast shape-only preview (~6 GB VRAM):
```powershell
.\tools\hunyuan3d\.venv\Scripts\python.exe tools\hunyuan3d\generate_asset.py `
    --input tools\hunyuan3d\concepts\dragon.png `
    --output tools\hunyuan3d\output\dragon_shape.glb `
    --no-texture
```

AI-paint an existing Blender/GTIP mesh (Stage 2 only):
```powershell
.\tools\hunyuan3d\.venv\Scripts\python.exe tools\hunyuan3d\generate_asset.py `
    --input tools\hunyuan3d\concepts\sports_car.png `
    --paint-mesh assets\vehicles\sports_car.glb `
    --output tools\hunyuan3d\output\sports_car_painted.glb
```

## Connecting Blender MCP
1. Open **Blender** (or install/update from https://www.blender.org/download/).
2. Enable and start the official **Blender Lab MCP** add-on (https://www.blender.org/lab/mcp-server/).
3. Antigravity connects automatically so you can import generated `.glb` assets into Blender, detach/snap wheels, adjust materials or rigs, and re-export directly into `assets/`.
