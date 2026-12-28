# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
"""
GTIP Batched Local Hunyuan3D-2 Photo-to-3D Animal Pipeline (RTX 3060 12GB Low-VRAM)

Loads Hunyuan3D-DiT ONCE to sculpt all animal photographs into crisp anatomical 3D meshes,
flushes VRAM, then loads Hunyuan3D-Paint ONCE to synthesize multi-view photographic PBR
textures onto every animal mesh.

Usage:
  tools\\hunyuan3d\\.venv\\Scripts\\python.exe tools\\hunyuan3d\\batch_generate_animals.py \\
      --manifest tools\\hunyuan3d\\output\\animals_manifest.json --steps 20 --octree-res 320
"""

import argparse
import gc
import json
import os
import sys
import time
from pathlib import Path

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


def load_clean_rgba(rembg, image_path: Path):
    from PIL import Image
    img = Image.open(image_path).convert("RGBA")
    alpha = img.getchannel("A")
    extrema = alpha.getextrema()
    if extrema and extrema[0] < 245:
        return img
    if rembg is not None:
        return rembg(img.convert("RGB"))
    return img.convert("RGB")


def main():
    parser = argparse.ArgumentParser(description="GTIP Batched Hunyuan3D-2 Animal Generator")
    parser.add_argument("--manifest", required=True, help="JSON list of {name, image, faces, out_dir}")
    parser.add_argument("--model", default="tencent/Hunyuan3D-2")
    parser.add_argument("--subfolder", default="hunyuan3d-dit-v2-0")
    parser.add_argument("--steps", type=int, default=20)
    parser.add_argument("--octree-res", type=int, default=320)
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()

    t_all = time.time()
    manifest_path = Path(args.manifest).resolve()
    jobs = json.loads(manifest_path.read_text(encoding="utf-8"))
    if not jobs:
        print("[GTIP][Hy3D-Batch] Empty manifest.")
        return

    import torch
    import trimesh

    device = "cuda" if torch.cuda.is_available() else "cpu"
    if device == "cuda":
        print(f"[GTIP][Hy3D-Batch] GPU: {torch.cuda.get_device_name(0)} | {len(jobs)} animals queued")

    # -------------------------------------------------------------------------
    # STAGE 0: Remove studio backgrounds once for all images
    # -------------------------------------------------------------------------
    from hy3dgen.rembg import BackgroundRemover
    rembg = BackgroundRemover()
    images = {}
    for job in jobs:
        name = job["name"]
        out_dir = Path(job["out_dir"]).resolve()
        out_dir.mkdir(parents=True, exist_ok=True)
        tex_path = out_dir / f"{name}_textured.glb"
        if tex_path.is_file() and not args.force:
            continue
        img_path = Path(job["image"]).resolve()
        print(f"[GTIP][Hy3D-Batch] Preparing RGBA cutout for {name} ({img_path.name})...")
        images[name] = load_clean_rgba(rembg, img_path)
    del rembg
    flush_vram()

    # -------------------------------------------------------------------------
    # STAGE 1: Load Shape DiT ONCE & generate all missing shapes
    # -------------------------------------------------------------------------
    need_shapes = []
    for job in jobs:
        name = job["name"]
        out_dir = Path(job["out_dir"]).resolve()
        shape_path = out_dir / f"{name}_shape.glb"
        tex_path = out_dir / f"{name}_textured.glb"
        if (not shape_path.is_file() and not tex_path.is_file()) or args.force:
            need_shapes.append(job)

    if need_shapes:
        from hy3dgen.shapegen import (
            DegenerateFaceRemover,
            FaceReducer,
            FloaterRemover,
            Hunyuan3DDiTFlowMatchingPipeline,
        )
        print(f"[GTIP][Hy3D-Batch] Loading Shape DiT ONCE for {len(need_shapes)} animals...")
        shape_pipe = Hunyuan3DDiTFlowMatchingPipeline.from_pretrained(
            args.model,
            subfolder=args.subfolder,
            use_safetensors=True,
            device=device,
        )
        floater_rm = FloaterRemover()
        degen_rm = DegenerateFaceRemover()
        reducer = FaceReducer()

        for idx, job in enumerate(need_shapes):
            t0 = time.time()
            name = job["name"]
            faces = int(job.get("faces", 5500))
            out_dir = Path(job["out_dir"]).resolve()
            shape_path = out_dir / f"{name}_shape.glb"
            gen = torch.Generator(device=device).manual_seed(args.seed + idx * 17)
            print(f"[GTIP][Hy3D-Batch] [{idx+1}/{len(need_shapes)}] Sculpting {name} ({args.steps} steps, octree={args.octree_res})...")
            mesh = shape_pipe(
                image=images[name],
                num_inference_steps=args.steps,
                octree_resolution=args.octree_res,
                num_chunks=20000,
                generator=gen,
                output_type="trimesh",
            )[0]
            mesh = floater_rm(mesh)
            mesh = degen_rm(mesh)
            if faces > 0 and len(mesh.faces) > faces:
                mesh = reducer(mesh, max_facenum=faces)
            mesh.export(str(shape_path))
            print(f"[GTIP][Hy3D-Batch]   -> {shape_path.name}: {len(mesh.vertices)} verts, {len(mesh.faces)} tris ({time.time()-t0:.1f}s)")
            flush_vram()

        del shape_pipe, floater_rm, degen_rm, reducer
        flush_vram()

    # -------------------------------------------------------------------------
    # STAGE 2: Load Hunyuan3D-Paint ONCE & synthesize photographic textures for all
    # -------------------------------------------------------------------------
    need_paint = []
    for job in jobs:
        name = job["name"]
        out_dir = Path(job["out_dir"]).resolve()
        tex_path = out_dir / f"{name}_textured.glb"
        if not tex_path.is_file() or args.force:
            need_paint.append(job)

    if need_paint:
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
        print(f"[GTIP][Hy3D-Batch] Loading Hunyuan3D-Paint ONCE for {len(need_paint)} animals...")
        paint_pipe = Hunyuan3DPaintPipeline.from_pretrained(args.model)
        if hasattr(paint_pipe, "enable_model_cpu_offload"):
            paint_pipe.enable_model_cpu_offload()

        for idx, job in enumerate(need_paint):
            t0 = time.time()
            name = job["name"]
            out_dir = Path(job["out_dir"]).resolve()
            shape_path = out_dir / f"{name}_shape.glb"
            tex_path = out_dir / f"{name}_textured.glb"
            print(f"[GTIP][Hy3D-Batch] [{idx+1}/{len(need_paint)}] AI-painting photographic textures onto {name}...")
            mesh = trimesh.load(str(shape_path), force="mesh")
            mesh = paint_pipe(mesh, image=images[name])
            mesh.export(str(tex_path))
            print(f"[GTIP][Hy3D-Batch]   -> {tex_path.name}: {tex_path.stat().st_size/1024.0:.1f} KB ({time.time()-t0:.1f}s)")
            flush_vram()

        del paint_pipe
        flush_vram()

    print(f"[GTIP][Hy3D-Batch] ALL {len(jobs)} ANIMALS COMPLETE in {time.time()-t_all:.1f}s!")


if __name__ == "__main__":
    main()
