# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
"""
GTIP Local Hunyuan3D-2 Image-to-3D Asset Generator (RTX 3060 12GB Low-VRAM Pipeline)

Generates clean, game-ready glTF 2.0 (.glb) models from concept images using
Tencent Hunyuan3D-2 in sequential low-VRAM mode (Shape DiT -> VRAM flush ->
Mesh Cleanup/Decimation -> Paint Texture -> Orientation/Scale Normalization -> .glb).

Usage:
  tools\\hunyuan3d\\.venv\\Scripts\\python.exe tools\\hunyuan3d\\generate_asset.py ^
      --input tools\\hunyuan3d\\concepts\\sports_car.png ^
      --output assets\\vehicles\\sports_car.glb ^
      --faces 22000 --target-length 4.60
"""

import argparse
import gc
import math
import os
import sys
import time
from pathlib import Path

# Keep HuggingFace weights neatly inside tools/hunyuan3d/cache unless user overrides HF_HOME
SCRIPT_DIR = Path(__file__).resolve().parent
HY3D_REPO = SCRIPT_DIR / "Hunyuan3D-2"
if str(HY3D_REPO) not in sys.path:
    sys.path.insert(0, str(HY3D_REPO))

os.environ.setdefault("HF_HOME", str(SCRIPT_DIR / "cache" / "huggingface"))
os.environ.setdefault("TORCH_HOME", str(SCRIPT_DIR / "cache" / "torch"))
os.environ.setdefault("U2NET_HOME", str(SCRIPT_DIR / "cache" / "u2net"))


def flush_vram():
    import torch
    gc.collect()
    if torch.cuda.is_available():
        torch.cuda.empty_cache()
        torch.cuda.ipc_collect()


def prepare_image(image_path: Path, skip_rembg: bool):
    from PIL import Image
    img = Image.open(image_path).convert("RGBA")
    if skip_rembg:
        return img
    # Check if image already has meaningful alpha transparency
    alpha = img.getchannel("A")
    extrema = alpha.getextrema()
    if extrema and extrema[0] < 245:
        print("[GTIP][Hy3D] Input image already has alpha mask; skipping background removal.")
        return img

    print("[GTIP][Hy3D] Removing studio background...")
    try:
        from hy3dgen.rembg import BackgroundRemover
        rembg = BackgroundRemover()
        out = rembg(img.convert("RGB"))
        del rembg
        flush_vram()
        return out
    except Exception as exc:
        print(f"[GTIP][Hy3D] BackgroundRemover fallback (using raw RGB): {exc}")
        return img.convert("RGB")


def normalize_mesh_for_gtip(mesh, target_length: float, yaw_deg: float, ground_snap: bool):
    import numpy as np
    import trimesh

    if isinstance(mesh, trimesh.Scene):
        mesh = mesh.dump(concatenate=True)

    # Optional Y-axis rotation to align nose to +Z (GTIP vehicle/prop forward convention)
    if abs(yaw_deg) > 1e-4:
        rot = trimesh.transformations.rotation_matrix(math.radians(yaw_deg), [0.0, 1.0, 0.0])
        mesh.apply_transform(rot)

    bounds = mesh.bounds
    size = bounds[1] - bounds[0]
    center = (bounds[0] + bounds[1]) * 0.5

    # Center X and Z; optionally snap minY to 0.0 so vehicles/props sit cleanly on ground
    tx = -center[0]
    tz = -center[2]
    ty = -bounds[0][1] if ground_snap else -center[1]
    mesh.apply_translation([tx, ty, tz])

    if target_length > 0.0:
        # Scale based on longest horizontal axis (usually Z length for vehicles)
        horiz_span = max(float(size[2]), float(size[0]), 1e-4)
        scale = target_length / horiz_span
        mesh.apply_scale(scale)
        # Re-snap minY exactly to 0 after scaling
        if ground_snap:
            b2 = mesh.bounds
            mesh.apply_translation([0.0, -b2[0][1], 0.0])

    return mesh


def main():
    parser = argparse.ArgumentParser(description="GTIP Hunyuan3D-2 Local Asset Generator (12GB Low-VRAM)")
    parser.add_argument("--input", required=True, help="Path to concept image (.png/.jpg)")
    parser.add_argument("--output", required=True, help="Output glTF 2.0 (.glb) path")
    parser.add_argument("--paint-mesh", default="", help="Optional existing mesh (.glb/.obj) to skip Stage 1 and only AI-paint textures")
    parser.add_argument("--model", default="tencent/Hunyuan3D-2", help="HuggingFace repo ID for Shape DiT (default: tencent/Hunyuan3D-2)")
    parser.add_argument("--subfolder", default="hunyuan3d-dit-v2-0", help="Model subfolder (e.g. hunyuan3d-dit-v2-0 or hunyuan3d-dit-v2-0-turbo)")
    parser.add_argument("--paint-model", default="tencent/Hunyuan3D-2", help="HuggingFace repo ID for Paint texture stage")
    parser.add_argument("--steps", type=int, default=30, help="Shape diffusion inference steps (default: 30; use 5 for turbo)")
    parser.add_argument("--octree-res", type=int, default=380, help="Marching cubes octree resolution (default: 380)")
    parser.add_argument("--faces", type=int, default=24000, help="Target triangle count after FaceReducer (default: 24000, 0=keep raw)")
    parser.add_argument("--no-texture", action="store_true", help="Export untextured shape mesh only (fast ~6GB VRAM preview)")
    parser.add_argument("--no-rembg", action="store_true", help="Skip background removal")
    parser.add_argument("--target-length", type=float, default=0.0, help="Normalize longest horizontal axis to this length in meters (0=no resize)")
    parser.add_argument("--yaw-deg", type=float, default=0.0, help="Rotate output around +Y in degrees before export")
    parser.add_argument("--center-origin", action="store_true", help="Center Y around 0 (e.g. wheels) instead of snapping minY=0")
    parser.add_argument("--seed", type=int, default=2026, help="Random seed for deterministic generation")
    args = parser.parse_args()

    t0 = time.time()
    input_path = Path(args.input).resolve()
    output_path = Path(args.output).resolve()
    output_path.parent.mkdir(parents=True, exist_ok=True)

    if not input_path.is_file():
        print(f"[GTIP][Hy3D] ERROR: Input image not found: {input_path}", file=sys.stderr)
        sys.exit(1)

    import torch
    import trimesh

    device = "cuda" if torch.cuda.is_available() else "cpu"
    if device == "cuda":
        gpu_name = torch.cuda.get_device_name(0)
        vram_gb = torch.cuda.get_device_properties(0).total_memory / (1024 ** 3)
        print(f"[GTIP][Hy3D] Using GPU: {gpu_name} ({vram_gb:.1f} GB VRAM) | Sequential Low-VRAM Mode")
    else:
        print("[GTIP][Hy3D] WARNING: CUDA not available; running on CPU (very slow).")

    image = prepare_image(input_path, args.no_rembg)

    # -------------------------------------------------------------------------
    # STAGE 1: Shape Generation (Hunyuan3D-DiT)
    # -------------------------------------------------------------------------
    if args.paint_mesh:
        print(f"[GTIP][Hy3D] Loading existing mesh for Stage 2 AI texturing: {args.paint_mesh}")
        mesh = trimesh.load(args.paint_mesh, force="mesh")
    else:
        from hy3dgen.shapegen import (
            DegenerateFaceRemover,
            FaceReducer,
            FloaterRemover,
            Hunyuan3DDiTFlowMatchingPipeline,
        )

        print(f"[GTIP][Hy3D] Stage 1: Loading Shape DiT ({args.model} / {args.subfolder})...")
        shape_pipe = Hunyuan3DDiTFlowMatchingPipeline.from_pretrained(
            args.model,
            subfolder=args.subfolder,
            use_safetensors=True,
            device=device,
        )
        gen = torch.Generator(device=device).manual_seed(args.seed)
        print(f"[GTIP][Hy3D] Stage 1: Sculpting 3D geometry ({args.steps} steps, octree={args.octree_res})...")
        mesh = shape_pipe(
            image=image,
            num_inference_steps=args.steps,
            octree_resolution=args.octree_res,
            num_chunks=20000,
            generator=gen,
            output_type="trimesh",
        )[0]

        # Immediately release Stage 1 VRAM so Stage 2 fits comfortably inside 12 GB!
        del shape_pipe
        flush_vram()

        # Clean floaters / degenerate faces and decimate to crisp game-ready poly budget
        print(f"[GTIP][Hy3D] Cleaning mesh ({len(mesh.faces)} raw tris)...")
        mesh = FloaterRemover()(mesh)
        mesh = DegenerateFaceRemover()(mesh)
        if args.faces > 0 and len(mesh.faces) > args.faces:
            print(f"[GTIP][Hy3D] Reducing triangles to <= {args.faces}...")
            mesh = FaceReducer()(mesh, max_facenum=args.faces)
        print(f"[GTIP][Hy3D] Stage 1 complete: {len(mesh.vertices)} verts, {len(mesh.faces)} tris ({time.time() - t0:.1f}s)")

    # -------------------------------------------------------------------------
    # STAGE 2: Multi-View Texture Synthesis (Hunyuan3D-Paint)
    # -------------------------------------------------------------------------
    if not args.no_texture:
        # Route custom_rasterizer through its bit-exact native C++ CPU kernel so Ampere (RTX 3060 sm_86)
        # never triggers a sticky CUDA 'no kernel image' error from a mismatched prebuilt CUDA wheel!
        import custom_rasterizer
        import custom_rasterizer.render as _cr_render
        import custom_rasterizer_kernel as _cr_kernel

        def _safe_rasterize(pos, tri, resolution, clamp_depth=None, use_depth_prior=0):
            if clamp_depth is None:
                clamp_depth = torch.zeros(0, device=pos.device)
            dev = pos.device
            p_cpu = pos[0].detach().to("cpu", dtype=torch.float32).contiguous()
            t_cpu = tri.detach().to("cpu", dtype=torch.int32).contiguous()
            d_cpu = clamp_depth.detach().to("cpu", dtype=torch.float32).contiguous()
            findices, bary = _cr_kernel.rasterize_image(
                p_cpu, t_cpu, d_cpu, int(resolution[1]), int(resolution[0]), 1e-6, int(use_depth_prior)
            )
            return findices.to(dev), bary.to(dev)

        _cr_render.rasterize = _safe_rasterize
        custom_rasterizer.rasterize = _safe_rasterize

        from hy3dgen.texgen import Hunyuan3DPaintPipeline
        t_tex = time.time()
        print(f"[GTIP][Hy3D] Stage 2: Loading Paint pipeline ({args.paint_model})...")
        paint_pipe = Hunyuan3DPaintPipeline.from_pretrained(args.paint_model)
        if hasattr(paint_pipe, "enable_model_cpu_offload"):
            paint_pipe.enable_model_cpu_offload()
        print("[GTIP][Hy3D] Stage 2: Painting multi-view textures onto mesh...")
        mesh = paint_pipe(mesh, image=image)
        del paint_pipe
        flush_vram()
        print(f"[GTIP][Hy3D] Stage 2 complete ({time.time() - t_tex:.1f}s)")

    # -------------------------------------------------------------------------
    # STAGE 3: Normalize Orientation / Scale & Export glTF 2.0 (.glb)
    # -------------------------------------------------------------------------
    mesh = normalize_mesh_for_gtip(
        mesh,
        target_length=args.target_length,
        yaw_deg=args.yaw_deg,
        ground_snap=(not args.center_origin),
    )
    mesh.export(str(output_path))
    size_kb = output_path.stat().st_size / 1024.0
    print(f"[GTIP][Hy3D] SUCCESS: Exported {output_path} ({size_kb:.1f} KB, total {time.time() - t0:.1f}s)")


if __name__ == "__main__":
    main()
