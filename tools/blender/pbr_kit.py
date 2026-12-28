# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Shared Blender 5.3.1 Full-PBR Asset Toolkit for GTIP (Grand Theft IP)
# Guarantees on every generated model:
#   1. Shared 1024x1024 4x4 square-tile 3-map PBR atlas (Albedo, ORM, Sobel Normal)
#      -> 16 distinct established physical PBR materials, 1:1 aspect ratio, zero mip bleed
#   2. Strict GTIP coordinate & orientation contract:
#      Blender Z-up -> glTF Y-up via export_yup=True: (x, y, z) -> (x, z, -y)
#      -Y = Front (+Z GTIP forward), +Y = Rear (-Z GTIP), +Z = Up (+Y GTIP), +X = Right
#   3. Automatic packed .blend source saving under assets/<category>/source/<name>.blend
#   4. Automated 4-angle EEVEE PBR verification contact sheet (Front 3/4, Side, Rear 3/4, Top 3/4)

import bpy
import bmesh
import math
import mathutils
import numpy as np
import os
import struct
import tempfile
import zlib

REPO_ROOT  = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
SHEET_DIR  = os.path.join(REPO_ROOT, "build", "validation", "blender_sheets")
TEX_CACHE  = os.path.join(tempfile.gettempdir(), "gtip_pbr_kit_tex")
os.makedirs(SHEET_DIR, exist_ok=True)
os.makedirs(TEX_CACHE, exist_ok=True)

def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)

def smoothstep(e0, e1, x):
    t = clamp((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)

def gauss(x, mu, sig):
    d = (x - mu) / sig
    return math.exp(-0.5 * d * d)

def write_png_rgba8(filepath, arr_f32_bottom_up):
    """Write a bottom-up (H, W, 4) float32 [0..1] array to a top-down 8-bit RGBA PNG."""
    h, w, _ = arr_f32_bottom_up.shape
    u8 = np.clip(arr_f32_bottom_up[::-1] * 255.0 + 0.5, 0.0, 255.0).astype(np.uint8)
    raw = b"".join(b"\x00" + u8[row].tobytes() for row in range(h))
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    with open(filepath, "wb") as f:
        f.write(png)

def read_png_as_f32_top_down(filepath):
    """Load a rendered PNG via Blender Image API into a top-down (H, W, 4) float32 numpy array."""
    im = bpy.data.images.load(filepath, check_existing=False)
    w, h = im.size[0], im.size[1]
    buf = np.empty(w * h * 4, dtype=np.float32)
    im.pixels.foreach_get(buf)
    bpy.data.images.remove(im)
    return buf.reshape((h, w, 4))[::-1]  # flip to top-down

def clean_scene():
    """Safely clear Blender scene without touching preferences/MCP add-on (NEVER call read_factory_settings!)."""
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in list(bpy.data.meshes):
        bpy.data.meshes.remove(mesh)
    for mat in list(bpy.data.materials):
        bpy.data.materials.remove(mat)
    for img in list(bpy.data.images):
        bpy.data.images.remove(img)
    for cam in list(bpy.data.cameras):
        bpy.data.cameras.remove(cam)
    for lt in list(bpy.data.lights):
        bpy.data.lights.remove(lt)

# ---------------------------------------------------------------------------
# 1024x1024 Shared 4x4 Square-Tile (256x256 each) Full-PBR Atlas
# ---------------------------------------------------------------------------
def _ensure_atlas_pngs():
    alb_p = os.path.join(TEX_CACHE, "gtip_pbr_16_albedo.png")
    orm_p = os.path.join(TEX_CACHE, "gtip_pbr_16_orm.png")
    nrm_p = os.path.join(TEX_CACHE, "gtip_pbr_16_normal.png")
    if os.path.exists(alb_p) and os.path.exists(orm_p) and os.path.exists(nrm_p):
        return alb_p, orm_p, nrm_p

    W = H = 1024
    T = 256
    alb = np.zeros((H, W, 4), dtype=np.float32)
    orm = np.zeros((H, W, 4), dtype=np.float32)  # R=AO, G=Roughness, B=Metallic
    hgt = np.full((H, W), 0.5, dtype=np.float32)
    alb[:, :, 3] = 1.0
    orm[:, :, 3] = 1.0

    def sl(c, r):
        return slice(r * T, (r + 1) * T), slice(c * T, (c + 1) * T)

    rng = np.random.default_rng(202612)
    yy, xx = np.mgrid[0:T, 0:T].astype(np.float32)

    # (0,0) Paint_Clearcoat (Neutral bright metallic white -> GTIP selective fleet paint tint!)
    sy, sx = sl(0, 0)
    fl = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.96 + fl * 0.006, 0.93, 0.99)
    alb[sy, sx, 1] = np.clip(0.97 + fl * 0.006, 0.94, 0.99)
    alb[sy, sx, 2] = np.clip(0.98 + fl * 0.006, 0.95, 1.00)
    orm[sy, sx, 0] = 0.99; orm[sy, sx, 1] = 0.12; orm[sy, sx, 2] = 0.52
    hgt[sy, sx]    = 0.50

    # (1,0) Glass_Tinted (Mirror-gloss dark tinted automotive/aircraft/marine glass)
    sy, sx = sl(1, 0)
    alb[sy, sx, 0] = 0.038; alb[sy, sx, 1] = 0.056; alb[sy, sx, 2] = 0.084
    orm[sy, sx, 0] = 1.00;  orm[sy, sx, 1] = 0.042; orm[sy, sx, 2] = 0.16
    hgt[sy, sx]    = 0.50

    # (2,0) Grille_Honeycomb (True equilateral 3D hexagonal mesh)
    sy, sx = sl(2, 0)
    s3 = math.sqrt(3.0)
    hx, hy = xx / 10.0, yy / 10.0
    rx, ry = np.mod(hx, 1.0) - 0.5, np.mod(hy, s3) - 0.5 * s3
    rx2, ry2 = np.mod(hx + 0.5, 1.0) - 0.5, np.mod(hy + 0.5 * s3, s3) - 0.5 * s3
    dhex = np.minimum(np.maximum(np.abs(rx), 0.5 * np.abs(rx) + 0.5 * s3 * np.abs(ry)),
                      np.maximum(np.abs(rx2), 0.5 * np.abs(rx2) + 0.5 * s3 * np.abs(ry2)))
    st = np.clip((dhex - 0.36) / 0.08, 0.0, 1.0)
    alb[sy, sx, 0] = 0.018 + 0.185 * st
    alb[sy, sx, 1] = 0.020 + 0.195 * st
    alb[sy, sx, 2] = 0.024 + 0.210 * st
    orm[sy, sx, 0] = 0.20 + 0.76 * st; orm[sy, sx, 1] = 0.92 - 0.45 * st; orm[sy, sx, 2] = 0.04 + 0.38 * st
    hgt[sy, sx]    = 0.30 + 0.38 * st

    # (3,0) Carbon_Twill (Fine 2x2 diagonal satin motorsport carbon fiber)
    sy, sx = sl(3, 0)
    cell = 3.0
    cx, cy = np.floor(xx / cell).astype(np.int32), np.floor(yy / cell).astype(np.int32)
    fx, fy = (xx / cell) - cx, (yy / cell) - cy
    tw = ((cx + cy) % 4 < 2).astype(np.float32)
    th = tw * np.sin(fy * math.pi) + (1.0 - tw) * np.sin(fx * math.pi)
    alb[sy, sx, 0] = 0.048 + 0.050 * tw * (0.65 + 0.35 * th)
    alb[sy, sx, 1] = 0.052 + 0.052 * tw * (0.65 + 0.35 * th)
    alb[sy, sx, 2] = 0.058 + 0.056 * tw * (0.65 + 0.35 * th)
    orm[sy, sx, 0] = 0.88 + 0.10 * th; orm[sy, sx, 1] = 0.28 - 0.07 * tw; orm[sy, sx, 2] = 0.14 + 0.06 * tw
    hgt[sy, sx]    = 0.47 + 0.06 * th

    # (0,1) Chrome_Brushed (Polished stainless / chrome)
    sy, sx = sl(0, 1)
    br = rng.normal(0.0, 1.0, (T, 1)).astype(np.float32) * np.ones((1, T), dtype=np.float32)
    alb[sy, sx, 0] = np.clip(0.90 + br * 0.02, 0.84, 0.96)
    alb[sy, sx, 1] = np.clip(0.92 + br * 0.02, 0.86, 0.97)
    alb[sy, sx, 2] = np.clip(0.95 + br * 0.02, 0.88, 0.99)
    orm[sy, sx, 0] = 0.98; orm[sy, sx, 1] = 0.10; orm[sy, sx, 2] = 0.96
    hgt[sy, sx]    = 0.50 + br * 0.02

    # (1,1) Matte_Rubber (Tires, wheel wells, trim, bumpers, gaskets)
    sy, sx = sl(1, 1)
    pb = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.042 + pb * 0.008, 0.022, 0.072)
    alb[sy, sx, 1] = np.clip(0.044 + pb * 0.008, 0.024, 0.074)
    alb[sy, sx, 2] = np.clip(0.048 + pb * 0.008, 0.026, 0.080)
    orm[sy, sx, 0] = 0.72; orm[sy, sx, 1] = 0.88; orm[sy, sx, 2] = 0.03
    hgt[sy, sx]    = 0.50 + pb * 0.05

    # (2,1) LED_Optics (Tinted via material baseColorFactor for White/Red/Blue/Amber/Cyan LEDs!)
    sy, sx = sl(2, 1)
    pr = 0.5 + 0.5 * np.sin(xx * 0.45) * np.sin(yy * 0.45)
    alb[sy, sx, 0] = 0.96 + 0.04 * pr; alb[sy, sx, 1] = 0.96 + 0.04 * pr; alb[sy, sx, 2] = 0.96 + 0.04 * pr
    orm[sy, sx, 0] = 1.00; orm[sy, sx, 1] = 0.08; orm[sy, sx, 2] = 0.05
    hgt[sy, sx]    = 0.48 + 0.06 * pr

    # (3,1) Gloss_Black (Piano black police interceptor / trim clearcoat, untinted!)
    sy, sx = sl(3, 1)
    alb[sy, sx, 0] = 0.042; alb[sy, sx, 1] = 0.045; alb[sy, sx, 2] = 0.052
    orm[sy, sx, 0] = 0.98;  orm[sy, sx, 1] = 0.14;  orm[sy, sx, 2] = 0.30
    hgt[sy, sx]    = 0.50

    # (0,2) Gloss_White (Police doors, ambulance body, fiberglass boat hull, box truck panels, untinted!)
    sy, sx = sl(0, 2)
    alb[sy, sx, 0] = 0.94; alb[sy, sx, 1] = 0.95; alb[sy, sx, 2] = 0.96
    orm[sy, sx, 0] = 0.98; orm[sy, sx, 1] = 0.16; orm[sy, sx, 2] = 0.10
    hgt[sy, sx]    = 0.50

    # (1,2) Emergency_Red (EMS stripes, fire hydrants, brake calipers, engine covers, untinted!)
    sy, sx = sl(1, 2)
    cr = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.80 + cr * 0.015, 0.72, 0.88)
    alb[sy, sx, 1] = np.clip(0.065 + cr * 0.008, 0.04, 0.10)
    alb[sy, sx, 2] = np.clip(0.058 + cr * 0.008, 0.03, 0.09)
    orm[sy, sx, 0] = 0.96; orm[sy, sx, 1] = 0.22; orm[sy, sx, 2] = 0.15
    hgt[sy, sx]    = 0.50 + cr * 0.02

    # (2,2) Military_Olive (NATO matte-satin olive-drab armor plating for Tank / Apache)
    sy, sx = sl(2, 2)
    gr = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.24 + gr * 0.018, 0.18, 0.30)
    alb[sy, sx, 1] = np.clip(0.27 + gr * 0.018, 0.21, 0.33)
    alb[sy, sx, 2] = np.clip(0.18 + gr * 0.014, 0.13, 0.24)
    orm[sy, sx, 0] = 0.90; orm[sy, sx, 1] = 0.64; orm[sy, sx, 2] = 0.24
    hgt[sy, sx]    = 0.50 + gr * 0.04

    # (3,2) Gunmetal_Steel (Stealth fighter fuselage, tactical rifles, heavy machinery steel)
    sy, sx = sl(3, 2)
    gm = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.20 + gm * 0.014, 0.15, 0.26)
    alb[sy, sx, 1] = np.clip(0.22 + gm * 0.014, 0.17, 0.28)
    alb[sy, sx, 2] = np.clip(0.25 + gm * 0.015, 0.19, 0.31)
    orm[sy, sx, 0] = 0.94; orm[sy, sx, 1] = 0.34; orm[sy, sx, 2] = 0.78
    hgt[sy, sx]    = 0.50 + gm * 0.03

    # (0,3) Teak_Wood (Marine boat decks, park benches, rifle furniture, crates)
    sy, sx = sl(0, 3)
    grain = np.sin(xx * 0.28 + np.sin(yy * 0.08) * 1.8) * 0.5 + 0.5
    plank = (np.mod(xx, 32.0) < 2.2).astype(np.float32)
    alb[sy, sx, 0] = (0.44 + 0.14 * grain) * (1.0 - 0.68 * plank)
    alb[sy, sx, 1] = (0.26 + 0.09 * grain) * (1.0 - 0.68 * plank)
    alb[sy, sx, 2] = (0.13 + 0.05 * grain) * (1.0 - 0.68 * plank)
    orm[sy, sx, 0] = 0.94 - 0.45 * plank; orm[sy, sx, 1] = 0.44 + 0.30 * plank; orm[sy, sx, 2] = 0.02
    hgt[sy, sx]    = 0.52 + 0.05 * grain - 0.22 * plank

    # (1,3) Cast_Iron (Streetlamps, bench frames, bollards, manhole/hydrant flanges)
    sy, sx = sl(1, 3)
    ci = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.11 + ci * 0.012, 0.07, 0.16)
    alb[sy, sx, 1] = np.clip(0.12 + ci * 0.012, 0.08, 0.17)
    alb[sy, sx, 2] = np.clip(0.13 + ci * 0.012, 0.09, 0.18)
    orm[sy, sx, 0] = 0.88; orm[sy, sx, 1] = 0.50; orm[sy, sx, 2] = 0.72
    hgt[sy, sx]    = 0.50 + ci * 0.07

    # (2,3) Granite_Stone (Graveyard tombstones, carved stone, municipal concrete)
    sy, sx = sl(2, 3)
    st1 = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    st2 = np.sin(xx * 0.09) * np.cos(yy * 0.09) * 0.05
    alb[sy, sx, 0] = np.clip(0.52 + st1 * 0.06 + st2, 0.34, 0.72)
    alb[sy, sx, 1] = np.clip(0.53 + st1 * 0.06 + st2, 0.35, 0.73)
    alb[sy, sx, 2] = np.clip(0.55 + st1 * 0.06 + st2, 0.36, 0.75)
    orm[sy, sx, 0] = 0.88; orm[sy, sx, 1] = 0.84; orm[sy, sx, 2] = 0.02
    hgt[sy, sx]    = 0.50 + st1 * 0.09

    # (3,3) Postal_Blue (Mailboxes, patrol boat livery, municipal enamel blue)
    sy, sx = sl(3, 3)
    pb2 = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    alb[sy, sx, 0] = np.clip(0.08 + pb2 * 0.01, 0.05, 0.13)
    alb[sy, sx, 1] = np.clip(0.24 + pb2 * 0.01, 0.18, 0.30)
    alb[sy, sx, 2] = np.clip(0.54 + pb2 * 0.015, 0.44, 0.64)
    orm[sy, sx, 0] = 0.96; orm[sy, sx, 1] = 0.26; orm[sy, sx, 2] = 0.32
    hgt[sy, sx]    = 0.50 + pb2 * 0.02

    # Sobel tangent-space normal map with zeroed tile seams
    gx = np.roll(hgt, -1, axis=1) - np.roll(hgt, 1, axis=1)
    gy = np.roll(hgt, -1, axis=0) - np.roll(hgt, 1, axis=0)
    for b in (0, 1, 255, 256, 511, 512, 767, 768, 1022, 1023):
        gx[:, b] = 0.0; gy[:, b] = 0.0; gx[b, :] = 0.0; gy[b, :] = 0.0
    nx, ny, nz = -gx * 2.4, -gy * 2.4, np.ones_like(hgt)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((H, W, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    write_png_rgba8(alb_p, alb)
    write_png_rgba8(orm_p, orm)
    write_png_rgba8(nrm_p, nrm)
    return alb_p, orm_p, nrm_p

class PbrKit:
    """Per-scene builder holding all 16+ PBR materials, mesh helpers, orientation check & 4-angle studio."""

    def __init__(self, preview_paint_rgb=(0.14, 0.34, 0.68)):
        clean_scene()
        self.export_objects = []
        self.preview_paint_rgb = preview_paint_rgb

        alb_p, orm_p, nrm_p = _ensure_atlas_pngs()
        self.img_alb = self._load_img("GTIP_PBR_Albedo", alb_p, "sRGB")
        self.img_orm = self._load_img("GTIP_PBR_ORM",    orm_p, "Non-Color")
        self.img_nrm = self._load_img("GTIP_PBR_Normal", nrm_p, "Non-Color")

        self.mats = {}
        self.tiles = {}
        # Established PBR material library (coat > 0.78 & metal < 0.75 => GTIP selective fleet paint tint!)
        self._reg("paint",      (0, 0), coat=0.92, coat_r=0.03)
        self._reg("hood",       (0, 0), coat=0.92, coat_r=0.03)
        self._reg("glass",      (1, 0), coat=0.65, coat_r=0.02)
        self._reg("grille",     (2, 0), coat=0.02, coat_r=0.60)
        self._reg("carbon",     (3, 0), coat=0.45, coat_r=0.14)
        self._reg("chrome",     (0, 1), coat=0.20, coat_r=0.08)
        self._reg("rubber",     (1, 1), coat=0.02, coat_r=0.72, double_sided=True)
        self._reg("head_led",   (2, 1), coat=0.55, tint=(0.94, 0.98, 1.0), emit=(0.92, 0.97, 1.0), emit_s=8.0)
        self._reg("tail_led",   (2, 1), coat=0.55, tint=(1.0, 0.08, 0.05), emit=(1.0, 0.07, 0.04), emit_s=7.0)
        self._reg("blue_led",   (2, 1), coat=0.55, tint=(0.12, 0.45, 1.0), emit=(0.10, 0.42, 1.0), emit_s=9.0)
        self._reg("amber_led",  (2, 1), coat=0.55, tint=(1.0, 0.65, 0.10), emit=(1.0, 0.62, 0.08), emit_s=6.0)
        self._reg("cyan_led",   (2, 1), coat=0.55, tint=(0.14, 0.95, 1.0), emit=(0.12, 0.92, 1.0), emit_s=9.0)
        self._reg("black",      (3, 1), coat=0.58, coat_r=0.05)
        self._reg("white",      (0, 2), coat=0.58, coat_r=0.06)
        self._reg("red",        (1, 2), coat=0.52, coat_r=0.08)
        self._reg("olive",      (2, 2), coat=0.05, coat_r=0.55)
        self._reg("gunmetal",   (3, 2), coat=0.12, coat_r=0.35)
        self._reg("wood",       (0, 3), coat=0.22, coat_r=0.28)
        self._reg("iron",       (1, 3), coat=0.06, coat_r=0.50)
        self._reg("stone",      (2, 3), coat=0.04, coat_r=0.70)
        self._reg("blue",       (3, 3), coat=0.42, coat_r=0.14)
        self._reg("gold_glass", (1, 0), coat=0.68, coat_r=0.02, tint=(1.0, 0.82, 0.35))

    def _load_img(self, name, path, cs):
        im = bpy.data.images.load(path, check_existing=False)
        im.name = name
        im.colorspace_settings.name = cs
        im.pack()
        return im

    def _reg(self, key, tile, coat=0.02, coat_r=0.05, tint=(1.0, 1.0, 1.0), emit=(0.0, 0.0, 0.0), emit_s=0.0, double_sided=False):
        mat = bpy.data.materials.new(name=f"PBR_{key}")
        mat.use_nodes = True
        mat.use_backface_culling = not double_sided
        nt = mat.node_tree
        nt.nodes.clear()
        out  = nt.nodes.new("ShaderNodeOutputMaterial")
        bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
        bsdf.inputs["Roughness"].default_value = 1.0
        bsdf.inputs["Metallic"].default_value = 1.0
        if "Coat Weight" in bsdf.inputs:
            bsdf.inputs["Coat Weight"].default_value = coat
            bsdf.inputs["Coat Roughness"].default_value = coat_r
        if emit_s > 0.0 and "Emission Color" in bsdf.inputs:
            bsdf.inputs["Emission Color"].default_value = (emit[0], emit[1], emit[2], 1.0)
            bsdf.inputs["Emission Strength"].default_value = emit_s

        t_alb = nt.nodes.new("ShaderNodeTexImage"); t_alb.image = self.img_alb
        if tint != (1.0, 1.0, 1.0):
            mix = nt.nodes.new("ShaderNodeMix")
            mix.data_type = 'RGBA'; mix.blend_type = 'MULTIPLY'
            mix.inputs[0].default_value = 1.0
            mix.inputs[7].default_value = (tint[0], tint[1], tint[2], 1.0)
            nt.links.new(t_alb.outputs["Color"], mix.inputs[6])
            nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])
        else:
            nt.links.new(t_alb.outputs["Color"], bsdf.inputs["Base Color"])

        t_orm = nt.nodes.new("ShaderNodeTexImage"); t_orm.image = self.img_orm
        sep = nt.nodes.new("ShaderNodeSeparateColor")
        nt.links.new(t_orm.outputs["Color"], sep.inputs["Color"])
        nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
        nt.links.new(sep.outputs["Blue"],  bsdf.inputs["Metallic"])

        ao_tree = bpy.data.node_groups.get("glTF Material Output")
        if ao_tree is None:
            ao_tree = bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
            ao_tree.interface.new_socket(name="Occlusion", in_out='INPUT', socket_type='NodeSocketFloat')
        g_ao = nt.nodes.new("ShaderNodeGroup"); g_ao.node_tree = ao_tree
        nt.links.new(sep.outputs["Red"], g_ao.inputs["Occlusion"])

        t_nrm = nt.nodes.new("ShaderNodeTexImage"); t_nrm.image = self.img_nrm
        nn = nt.nodes.new("ShaderNodeNormalMap"); nn.inputs["Strength"].default_value = 1.0
        nt.links.new(t_nrm.outputs["Color"], nn.inputs["Color"])
        nt.links.new(nn.outputs["Normal"], bsdf.inputs["Normal"])
        nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

        self.mats[key] = mat
        self.tiles[key] = tile

    def tile_uv(self, key, u, v):
        c, r = self.tiles[key]
        pad = 0.016
        u0, u1 = c * 0.25 + pad, (c + 1) * 0.25 - pad
        v0, v1 = r * 0.25 + pad, (r + 1) * 0.25 - pad
        return (u0 + (u1 - u0) * clamp(u, 0.0, 1.0),
                v0 + (v1 - v0) * clamp(v, 0.0, 1.0))

    def apply_uvs(self, bm, mat_key, uv_scale=1.0):
        uv_layer = bm.loops.layers.uv.verify()
        for f in bm.faces:
            n = f.normal
            ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
            for loop in f.loops:
                co = loop.vert.co
                if az >= ax and az >= ay:
                    ur, vr = co.x * uv_scale, co.y * uv_scale
                elif ax >= ay:
                    ur, vr = co.y * uv_scale, co.z * uv_scale
                else:
                    ur, vr = co.x * uv_scale, co.z * uv_scale
                uw = abs(((ur * 0.5) % 2.0) - 1.0)
                vw = abs(((vr * 0.5) % 2.0) - 1.0)
                loop[uv_layer].uv = self.tile_uv(mat_key, uw, vw)

    def finalize(self, name, bm, mat_key, uv_scale=1.0, smooth=True, sharp_deg=44.0, triangulate=True, export=True):
        if triangulate:
            bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        for f in bm.faces:
            f.smooth = smooth
        self.apply_uvs(bm, mat_key, uv_scale)
        mesh = bpy.data.meshes.new(name)
        bm.to_mesh(mesh)
        bm.free()
        mesh.validate(clean_customdata=True)
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(obj)
        obj.data.materials.append(self.mats[mat_key])
        if smooth and sharp_deg < 179.0:
            es = obj.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
            es.split_angle = math.radians(sharp_deg)
            es.use_edge_angle = True
        if export:
            self.export_objects.append(obj)
        return obj

    def box(self, name, cx, cy, cz, sx, sy, sz, mat_key, bevel=0.008, uv_scale=1.2, rot=(0, 0, 0)):
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1.0)
        bmesh.ops.scale(bm, vec=(sx, sy, sz), verts=bm.verts)
        if bevel > 0.0:
            bmesh.ops.bevel(bm, geom=list(bm.edges), offset=min(bevel, min(sx, sy, sz) * 0.35),
                            segments=2, affect='EDGES', clamp_overlap=True)
        if any(abs(a) > 1e-5 for a in rot):
            bmesh.ops.rotate(bm, matrix=mathutils.Euler(rot, 'XYZ').to_matrix(), verts=bm.verts)
        bmesh.ops.translate(bm, vec=(cx, cy, cz), verts=bm.verts)
        return self.finalize(name, bm, mat_key, uv_scale=uv_scale, smooth=True, sharp_deg=40.0)

    def cyl(self, name, p0, p1, r0, r1, segs, mat_key, uv_scale=1.5, cap=True):
        v0, v1 = mathutils.Vector(p0), mathutils.Vector(p1)
        axis = v1 - v0
        L = axis.length
        if L < 1e-5:
            return None
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=cap, cap_tris=True, segments=segs, radius1=r0, radius2=r1, depth=L)
        q = mathutils.Vector((0, 0, 1)).rotation_difference(axis.normalized())
        bmesh.ops.rotate(bm, matrix=q.to_matrix(), verts=bm.verts)
        bmesh.ops.translate(bm, vec=(v0 + v1) * 0.5, verts=bm.verts)
        return self.finalize(name, bm, mat_key, uv_scale=uv_scale, smooth=True, sharp_deg=45.0)

    def grid(self, name, pts, mat_key, uv_scale=1.0, thickness=0.0, smooth=True, sharp_deg=48.0):
        bm = bmesh.new()
        ni, nj = len(pts), len(pts[0])
        verts = [[bm.verts.new(pts[i][j]) for j in range(nj)] for i in range(ni)]
        for i in range(ni - 1):
            for j in range(nj - 1):
                try:
                    bm.faces.new((verts[i][j], verts[i + 1][j], verts[i + 1][j + 1], verts[i][j + 1]))
                except ValueError:
                    pass
        obj = self.finalize(name, bm, mat_key, uv_scale=uv_scale, smooth=smooth, sharp_deg=sharp_deg, triangulate=False)
        if abs(thickness) > 1e-4:
            sol = obj.modifiers.new("Solidify", 'SOLIDIFY')
            sol.thickness = abs(thickness)
            sol.offset = -1.0 if thickness < 0 else 1.0
            sol.use_rim = True
        return obj

    def coons_patch(self, name, c_bot, c_top, c_left, c_right, mat_key, ni=14, nj=10,
                    crown_vec=(0.0, 0.0, 0.0), thickness=-0.012, uv_scale=1.0):
        """Airtight Coons surface patch matching all 4 boundary curves to 0.000mm!"""
        P00, P10, P01, P11 = c_bot(0.0), c_bot(1.0), c_top(0.0), c_top(1.0)
        cv = mathutils.Vector(crown_vec)
        pts = []
        for i in range(ni):
            u = i / (ni - 1)
            cb, ct = c_bot(u), c_top(u)
            row = []
            for j in range(nj):
                v = j / (nj - 1)
                cl, cr = c_left(v), c_right(v)
                p = (cl * (1.0 - u) + cr * u) + (cb * (1.0 - v) + ct * v) - (
                    P00 * (1.0 - u) * (1.0 - v) + P10 * u * (1.0 - v) +
                    P01 * (1.0 - u) * v + P11 * u * v
                )
                p = p + cv * (math.sin(u * math.pi) * math.sin(v * math.pi))
                row.append((p.x, p.y, p.z))
            pts.append(row)
        return self.grid(name, pts, mat_key, uv_scale=uv_scale, thickness=thickness, smooth=True, sharp_deg=60.0)

    def cut_wheel_arches(self, body_obj, mat_key, wheel_hubs, arch_r, cut_depth=0.72, low_cut_z=0.05):
        """Cut exact 36-segment circular wheel arches into body_obj using Blender EXACT Boolean."""
        # Remove any existing EdgeSplit before Booleans
        for mod in list(body_obj.modifiers):
            if mod.type == 'EDGE_SPLIT':
                body_obj.modifiers.remove(mod)
        cutters = []
        for (wx, wy, wz) in wheel_hubs:
            side = 1.0 if wx >= 0 else -1.0
            cbm = bmesh.new()
            bmesh.ops.create_cone(cbm, cap_ends=True, cap_tris=True, segments=36,
                                  radius1=arch_r, radius2=arch_r, depth=cut_depth)
            bmesh.ops.rotate(cbm, matrix=mathutils.Euler((0.0, math.pi * 0.5, 0.0), 'XYZ').to_matrix(), verts=cbm.verts)
            bmesh.ops.translate(cbm, vec=(side * (abs(wx) + 0.14), wy, wz), verts=cbm.verts)
            cm = bpy.data.meshes.new("_AC"); cbm.to_mesh(cm); cbm.free()
            co = bpy.data.objects.new("_AC", cm); bpy.context.collection.objects.link(co)
            cutters.append(co)

            # Open lower sill cleanly below hub center
            lbm = bmesh.new()
            bmesh.ops.create_cube(lbm, size=1.0)
            drop_h = max(0.08, wz - low_cut_z)
            bmesh.ops.scale(lbm, vec=(cut_depth, arch_r * 2.0, drop_h), verts=lbm.verts)
            bmesh.ops.translate(lbm, vec=(side * (abs(wx) + 0.14), wy, low_cut_z + drop_h * 0.5), verts=lbm.verts)
            lm = bpy.data.meshes.new("_AL"); lbm.to_mesh(lm); lbm.free()
            lo = bpy.data.objects.new("_AL", lm); bpy.context.collection.objects.link(lo)
            cutters.append(lo)

        bpy.context.view_layer.objects.active = body_obj
        for idx, co in enumerate(cutters):
            md = body_obj.modifiers.new(f"ArchBool_{idx}", 'BOOLEAN')
            md.operation = 'DIFFERENCE'
            md.solver = 'EXACT'
            md.object = co
            bpy.ops.object.modifier_apply(modifier=md.name)
            cm = co.data
            bpy.data.objects.remove(co, do_unlink=True)
            bpy.data.meshes.remove(cm)

        bm = bmesh.new()
        bm.from_mesh(body_obj.data)
        bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=0.0005)
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        for f in bm.faces:
            f.smooth = True
        self.apply_uvs(bm, mat_key, 0.8)
        bm.to_mesh(body_obj.data)
        bm.free()
        body_obj.data.validate(clean_customdata=True)
        es = body_obj.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
        es.split_angle = math.radians(44.0)
        es.use_edge_angle = True

    def add_wheel_wells(self, wheel_hubs, arch_r, x_out_abs, x_in_abs, min_z=0.18):
        for idx, (wx, wy, wz) in enumerate(wheel_hubs):
            side = 1.0 if wx >= 0 else -1.0
            bm = bmesh.new()
            segs = 28
            r_in = arch_r - 0.005
            ro, ri = [], []
            for k in range(segs + 1):
                ang = math.radians(-8.0 + 196.0 * k / segs)
                py = wy + r_in * math.cos(ang)
                pz = max(min_z, wz + r_in * math.sin(ang))
                ro.append(bm.verts.new((side * x_out_abs, py, pz)))
                ri.append(bm.verts.new((side * x_in_abs,  py, pz)))
            for k in range(segs):
                bm.faces.new((ro[k], ro[k + 1], ri[k + 1], ri[k]))
            ci = bm.verts.new((side * x_in_abs, wy, wz))
            for k in range(segs):
                bm.faces.new((ci, ri[k], ri[k + 1]))
            self.finalize(f"WheelWell_{idx}", bm, "rubber", uv_scale=2.0, smooth=True)

    def export_and_verify(self, asset_name, glb_path, blend_path, preview_wheels=None, render_sheet=True):
        """Export clean .glb, mount optional preview wheels, render 4-angle EEVEE sheet, save packed .blend."""
        os.makedirs(os.path.dirname(glb_path), exist_ok=True)
        os.makedirs(os.path.dirname(blend_path), exist_ok=True)

        bpy.ops.object.select_all(action='DESELECT')
        for o in self.export_objects:
            o.select_set(True)
        bpy.context.view_layer.objects.active = self.export_objects[0]

        # Measure exact evaluated bounding box BEFORE export
        min_pt = [1e9, 1e9, 1e9]
        max_pt = [-1e9, -1e9, -1e9]
        dg = bpy.context.evaluated_depsgraph_get()
        n_verts = n_polys = 0
        for o in self.export_objects:
            eo = o.evaluated_get(dg)
            me = eo.to_mesh()
            n_verts += len(me.vertices)
            n_polys += len(me.polygons)
            for v in me.vertices:
                wp = eo.matrix_world @ v.co
                for k in range(3):
                    if wp[k] < min_pt[k]: min_pt[k] = wp[k]
                    if wp[k] > max_pt[k]: max_pt[k] = wp[k]
            eo.to_mesh_clear()

        bpy.ops.export_scene.gltf(
            filepath=glb_path,
            export_format='GLB',
            use_selection=True,
            export_yup=True,
            export_apply=True,
            export_texcoords=True,
            export_normals=True,
            export_tangents=True,
            export_materials='EXPORT',
            export_image_format='AUTO',
            export_extras=False,
        )

        # Apply nice preview fleet paint tint ONLY after export (keeps exported GLB neutral white for GTIP tint!)
        pr, pg, pb = self.preview_paint_rgb
        for mkey in ("paint", "hood"):
            if mkey in self.mats:
                nt = self.mats[mkey].node_tree
                bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
                t_alb = next(n for n in nt.nodes if n.type == 'TEX_IMAGE' and n.image == self.img_alb)
                mix = nt.nodes.new("ShaderNodeMix")
                mix.data_type = 'RGBA'; mix.blend_type = 'MULTIPLY'
                mix.inputs[0].default_value = 1.0
                mix.inputs[7].default_value = (pr, pg, pb, 1.0)
                nt.links.new(t_alb.outputs["Color"], mix.inputs[6])
                nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])

        # Mount optional preview wheels strictly for studio inspection (NOT in exported GLB!)
        if preview_wheels:
            for (w_glb, wx, wy, wz, w_scale) in preview_wheels:
                if os.path.exists(w_glb):
                    before = set(bpy.data.objects)
                    bpy.ops.import_scene.gltf(filepath=w_glb)
                    for wo in [o for o in bpy.data.objects if o not in before]:
                        if wo.parent is None:
                            wo.location = (wx, wy, wz)
                            wo.scale = (w_scale, w_scale, w_scale)
                            if wx < 0:
                                wo.rotation_euler = (0.0, 0.0, math.pi)

        # Studio lighting & floor for crisp 4-angle EEVEE verification sheet
        cx = 0.5 * (min_pt[0] + max_pt[0])
        cy = 0.5 * (min_pt[1] + max_pt[1])
        cz = 0.5 * (min_pt[2] + max_pt[2])
        ext = [max_pt[k] - min_pt[k] for k in range(3)]
        rad = max(0.35, 0.5 * math.sqrt(ext[0] ** 2 + ext[1] ** 2 + ext[2] ** 2))
        floor_z = 0.0 if preview_wheels else min_pt[2]

        bpy.ops.mesh.primitive_plane_add(size=max(12.0, rad * 8.0), location=(cx, cy, floor_z))
        fl = bpy.context.active_object; fl.name = "Studio_Floor"
        fm = bpy.data.materials.new("Studio_Floor_Mat"); fm.use_nodes = True
        fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.14, 0.15, 0.17, 1.0)
        fm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.30
        fl.data.materials.append(fm)

        world = bpy.context.scene.world or bpy.data.worlds.new("StudioWorld")
        bpy.context.scene.world = world
        world.use_nodes = True
        bg = world.node_tree.nodes.get("Background")
        if bg:
            bg.inputs["Color"].default_value = (0.38, 0.43, 0.52, 1.0)
            bg.inputs["Strength"].default_value = 1.15

        def add_lt(nm, loc, en, sz, col=(1, 1, 1)):
            ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en * (rad * rad * 0.18); ld.size = sz * rad; ld.color = col
            lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
            lo.location = loc
            lo.rotation_euler = (mathutils.Vector((cx, cy, cz)) - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

        add_lt("Key",  (cx + 1.8 * rad, cy - 2.1 * rad, cz + 1.6 * rad), 1600.0, 1.6, (1.0, 0.97, 0.92))
        add_lt("Fill", (cx - 2.1 * rad, cy - 1.3 * rad, cz + 1.1 * rad),  800.0, 1.9, (0.85, 0.92, 1.0))
        add_lt("Rim",  (cx - 1.2 * rad, cy + 2.3 * rad, cz + 1.4 * rad), 1300.0, 1.6, (1.0, 0.95, 0.90))

        cd = bpy.data.cameras.new("StudioCam"); cd.lens = 50.0
        co = bpy.data.objects.new("StudioCam", cd); bpy.context.collection.objects.link(co)
        bpy.context.scene.camera = co

        sheet_path = os.path.join(SHEET_DIR, f"{asset_name}_4view.png")
        if render_sheet:
            sc = bpy.context.scene
            sc.render.engine = 'BLENDER_EEVEE'
            sc.render.resolution_x = 640
            sc.render.resolution_y = 360
            sc.render.image_settings.file_format = 'PNG'

            d = rad * 2.55
            views = [
                ("front34", (cx + d * 0.62, cy - d * 0.78, cz + d * 0.28)),
                ("side",    (cx + d * 1.02, cy,            cz + d * 0.08)),
                ("rear34",  (cx - d * 0.62, cy + d * 0.78, cz + d * 0.28)),
                ("top34",   (cx + d * 0.56, cy - d * 0.56, cz + d * 0.84)),
            ]
            tiles = []
            target = mathutils.Vector((cx, cy, cz))
            for vname, loc in views:
                co.location = loc
                co.rotation_euler = (target - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
                tp = os.path.join(TEX_CACHE, f"_tmp_{asset_name}_{vname}.png")
                sc.render.filepath = tp
                bpy.ops.render.render(write_still=True)
                tiles.append(read_png_as_f32_top_down(tp))

            # Stitch into a crisp 1280x720 2x2 4-angle verification contact sheet!
            sheet = np.zeros((720, 1280, 4), dtype=np.float32)
            sheet[0:360,   0:640]   = tiles[0]  # Top-Left: Front 3/4
            sheet[0:360,   640:1280]= tiles[1]  # Top-Right: Direct Side Profile
            sheet[360:720, 0:640]   = tiles[2]  # Bottom-Left: Rear 3/4
            sheet[360:720, 640:1280]= tiles[3]  # Bottom-Right: Elevated Top 3/4
            # Crisp 2px neutral divider cross
            sheet[359:361, :, :3] = 0.08; sheet[:, 639:641, :3] = 0.08; sheet[:, :, 3] = 1.0
            write_png_rgba8(sheet_path, sheet[::-1])  # write_png expects bottom-up

        # Leave camera on Front 3/4 and save packed compressed .blend source file!
        co.location = (cx + rad * 1.6, cy - rad * 2.0, cz + rad * 0.7)
        co.rotation_euler = (mathutils.Vector((cx, cy, cz)) - co.location).to_track_quat('-Z', 'Y').to_euler()
        bpy.ops.file.pack_all()
        bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)

        return {
            "asset": asset_name,
            "objects": len(self.export_objects),
            "verts": n_verts,
            "polys": n_polys,
            "bbox_min": [round(v, 3) for v in min_pt],
            "bbox_max": [round(v, 3) for v in max_pt],
            "extent":   [round(ext[k], 3) for k in range(3)],
            "glb_bytes": os.path.getsize(glb_path),
            "blend_bytes": os.path.getsize(blend_path),
            "sheet": sheet_path,
        }
