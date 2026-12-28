# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Showroom-Grade Multi-Object, Multi-Material Parametric Exotic Supercar Generator
# Blender 5.3.1 -> GTIP glTF 2.0 (sports_car.glb, ZERO attached wheels -> 4 spinning car_wheel.glb)
# Also saves the packed Blender source project to assets/vehicles/source/sports_car.blend.
#
# Coordinate system (Blender Z-up -> glTF Y-up via export_yup=True: (x,y,z) -> (x,z,-y)):
#   -Y = Front / Nose (GTIP +Z forward), y = -2.30m
#   +Y = Rear  / Tail (GTIP -Z rear),    y = +2.30m
#   +Z = Up           (GTIP +Y up),      lowest splitter z = 0.14m (vehicles.cfg y_offset = 0.14)
#   GTIP live spinning & steering wheel hubs: x = +-0.88, y = +-1.35, z = 0.35, R = 0.35m

import bpy
import bmesh
import math
import mathutils
import numpy as np
import os
import struct
import tempfile
import zlib

REPO_ROOT   = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")) if "__file__" in globals() else r"c:\Projects\GTIP"
EXPORT_PATH = os.path.join(REPO_ROOT, "assets", "vehicles", "sports_car.glb")
BLEND_PATH  = os.path.join(REPO_ROOT, "assets", "vehicles", "source", "sports_car.blend")
WHEEL_GLB   = os.path.join(REPO_ROOT, "assets", "vehicles", "car_wheel.glb")
TEX_DIR     = os.path.join(tempfile.gettempdir(), "gtip_supercar_tex")
RENDER_DIR  = os.path.join(REPO_ROOT, "build", "validation")
os.makedirs(TEX_DIR, exist_ok=True)
os.makedirs(os.path.dirname(BLEND_PATH), exist_ok=True)
os.makedirs(RENDER_DIR, exist_ok=True)

# ---------------------------------------------------------------------------
# 1. Clean Scene Safely (NEVER call read_factory_settings — preserves MCP!)
# ---------------------------------------------------------------------------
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
# 2. High-Detail 1024x1024 Shared 3-Map PBR Atlas (4x2 Tile Grid, Zero Bleed)
# ---------------------------------------------------------------------------
W, H = 1024, 1024
alb = np.zeros((H, W, 4), dtype=np.float32)
orm = np.zeros((H, W, 4), dtype=np.float32)  # R=AO, G=Roughness, B=Metallic, A=1
hgt = np.zeros((H, W), dtype=np.float32)
alb[:, :, 3] = 1.0
orm[:, :, 3] = 1.0

def tile_slice(c, r):
    return slice(r * 512, (r + 1) * 512), slice(c * 256, (c + 1) * 256)

def tile_uv(c, r, u, v):
    u0, u1 = c * 0.25 + 0.018, (c + 1) * 0.25 - 0.018
    v0, v1 = r * 0.50 + 0.018, (r + 1) * 0.50 - 0.018
    return (u0 + (u1 - u0) * max(0.0, min(1.0, u)),
            v0 + (v1 - v0) * max(0.0, min(1.0, v)))

rng = np.random.default_rng(2026)

# Tile (0, 0): CarPaint_Clearcoat & HoodPaint_Clearcoat (Mirror-smooth automotive clearcoat!)
sy, sx = tile_slice(0, 0)
flake = rng.normal(0.0, 1.0, (512, 256)).astype(np.float32)
alb[sy, sx, 0] = np.clip(0.96 + flake * 0.006, 0.93, 0.99)
alb[sy, sx, 1] = np.clip(0.97 + flake * 0.006, 0.94, 0.99)
alb[sy, sx, 2] = np.clip(0.98 + flake * 0.006, 0.95, 1.00)
orm[sy, sx, 0] = 0.99
orm[sy, sx, 1] = np.clip(0.11 + flake * 0.006, 0.08, 0.14)
orm[sy, sx, 2] = 0.54
hgt[sy, sx]    = 0.50  # Mirror-smooth liquid clearcoat (zero orange-peel!)

# Tile (1, 0): Glass_Tinted (Deep glossy mirror-black/navy automotive glass)
sy, sx = tile_slice(1, 0)
alb[sy, sx, 0] = 0.035
alb[sy, sx, 1] = 0.052
alb[sy, sx, 2] = 0.078
orm[sy, sx, 0] = 1.00
orm[sy, sx, 1] = 0.042
orm[sy, sx, 2] = 0.16
hgt[sy, sx]    = 0.50

# Tile (2, 0): Grille_Honeycomb (True equilateral 3D hexagonal mesh!)
sy, sx = tile_slice(2, 0)
yy, xx = np.mgrid[0:512, 0:256].astype(np.float32)
scale_hex = 10.0
hx = xx / scale_hex
hy = yy / scale_hex
s3 = math.sqrt(3.0)
rx  = np.mod(hx, 1.0) - 0.5
ry  = np.mod(hy, s3) - 0.5 * s3
rx2 = np.mod(hx + 0.5, 1.0) - 0.5
ry2 = np.mod(hy + 0.5 * s3, s3) - 0.5 * s3
d1 = np.maximum(np.abs(rx),  0.5 * np.abs(rx)  + 0.5 * s3 * np.abs(ry))
d2 = np.maximum(np.abs(rx2), 0.5 * np.abs(rx2) + 0.5 * s3 * np.abs(ry2))
dhex = np.minimum(d1, d2)
strut = np.clip((dhex - 0.36) / 0.08, 0.0, 1.0)
alb[sy, sx, 0] = 0.018 + 0.185 * strut
alb[sy, sx, 1] = 0.020 + 0.195 * strut
alb[sy, sx, 2] = 0.024 + 0.210 * strut
orm[sy, sx, 0] = 0.18 + 0.78 * strut
orm[sy, sx, 1] = 0.92 - 0.45 * strut
orm[sy, sx, 2] = 0.04 + 0.38 * strut
hgt[sy, sx]    = 0.30 + 0.38 * strut

# Tile (3, 0): CarbonFiber_Weave (Fine authentic 2x2 satin motorsport carbon twill!)
sy, sx = tile_slice(3, 0)
yy, xx = np.mgrid[0:512, 0:256].astype(np.float32)
cell = 3.0
cx = np.floor(xx / cell).astype(np.int32)
cy = np.floor(yy / cell).astype(np.int32)
fx = (xx / cell) - cx
fy = (yy / cell) - cy
twill = ((cx + cy) % 4 < 2).astype(np.float32)
tow_h = twill * np.sin(fy * math.pi) + (1.0 - twill) * np.sin(fx * math.pi)
alb[sy, sx, 0] = 0.048 + 0.048 * twill * (0.65 + 0.35 * tow_h)
alb[sy, sx, 1] = 0.052 + 0.050 * twill * (0.65 + 0.35 * tow_h)
alb[sy, sx, 2] = 0.058 + 0.054 * twill * (0.65 + 0.35 * tow_h)
orm[sy, sx, 0] = 0.88 + 0.10 * tow_h
orm[sy, sx, 1] = 0.28 - 0.07 * twill
orm[sy, sx, 2] = 0.14 + 0.06 * twill
hgt[sy, sx]    = 0.47 + 0.06 * tow_h

# Tile (0, 1): Chrome_Brushed
sy, sx = tile_slice(0, 1)
brush = rng.normal(0.0, 1.0, (512, 1)).astype(np.float32) * np.ones((1, 256), dtype=np.float32)
alb[sy, sx, 0] = np.clip(0.90 + brush * 0.02, 0.84, 0.96)
alb[sy, sx, 1] = np.clip(0.92 + brush * 0.02, 0.86, 0.97)
alb[sy, sx, 2] = np.clip(0.95 + brush * 0.02, 0.88, 0.99)
orm[sy, sx, 0] = 0.98
orm[sy, sx, 1] = np.clip(0.10 + brush * 0.02, 0.06, 0.15)
orm[sy, sx, 2] = 0.97
hgt[sy, sx]    = 0.50 + brush * 0.03

# Tile (1, 1): Matte_WheelWell / Shut-Lines / Housings / Interior
sy, sx = tile_slice(1, 1)
pebble = rng.normal(0.0, 1.0, (512, 256)).astype(np.float32)
alb[sy, sx, 0] = np.clip(0.036 + pebble * 0.006, 0.020, 0.060)
alb[sy, sx, 1] = np.clip(0.038 + pebble * 0.006, 0.022, 0.062)
alb[sy, sx, 2] = np.clip(0.042 + pebble * 0.006, 0.025, 0.068)
orm[sy, sx, 0] = 0.70
orm[sy, sx, 1] = 0.89
orm[sy, sx, 2] = 0.02
hgt[sy, sx]    = 0.50 + pebble * 0.06

# Tile (2, 1): LED Optics (Shared by Headlight_LED & Taillight_LED via base_tint!)
sy, sx = tile_slice(2, 1)
yy, xx = np.mgrid[0:512, 0:256].astype(np.float32)
prism = 0.5 + 0.5 * np.sin(xx * 0.45) * np.sin(yy * 0.45)
alb[sy, sx, 0] = 0.96 + 0.04 * prism
alb[sy, sx, 1] = 0.96 + 0.04 * prism
alb[sy, sx, 2] = 0.96 + 0.04 * prism
orm[sy, sx, 0] = 1.00
orm[sy, sx, 1] = 0.08
orm[sy, sx, 2] = 0.05
hgt[sy, sx]    = 0.45 + 0.12 * prism

# Tile (3, 1): Engine_RedCrackle (Ferrari Rosso crinkle V8 intake plenum!)
sy, sx = tile_slice(3, 1)
crink = rng.normal(0.0, 1.0, (512, 256)).astype(np.float32)
alb[sy, sx, 0] = np.clip(0.78 + crink * 0.04, 0.65, 0.88)
alb[sy, sx, 1] = np.clip(0.07 + crink * 0.015, 0.04, 0.11)
alb[sy, sx, 2] = np.clip(0.06 + crink * 0.015, 0.03, 0.10)
orm[sy, sx, 0] = 0.92
orm[sy, sx, 1] = np.clip(0.55 + crink * 0.05, 0.45, 0.68)
orm[sy, sx, 2] = 0.14
hgt[sy, sx]    = 0.50 + crink * 0.12

# Tangent-space Sobel normal map
gx = np.roll(hgt, -1, axis=1) - np.roll(hgt, 1, axis=1)
gy = np.roll(hgt, -1, axis=0) - np.roll(hgt, 1, axis=0)
for x_b in (0, 1, 255, 256, 511, 512, 767, 768, 1022, 1023):
    gx[:, x_b] = 0.0; gy[:, x_b] = 0.0
for y_b in (0, 1, 511, 512, 1022, 1023):
    gx[y_b, :] = 0.0; gy[y_b, :] = 0.0
nx = -gx * 2.5
ny = -gy * 2.5
nz = np.ones_like(hgt)
inv_len = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
nrm = np.zeros((H, W, 4), dtype=np.float32)
nrm[:, :, 0] = nx * inv_len * 0.5 + 0.5
nrm[:, :, 1] = ny * inv_len * 0.5 + 0.5
nrm[:, :, 2] = nz * inv_len * 0.5 + 0.5
nrm[:, :, 3] = 1.0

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

def make_blender_image(name, arr, colorspace, filepath):
    write_png_rgba8(filepath, arr)
    img = bpy.data.images.load(filepath, check_existing=False)
    img.name = name
    img.colorspace_settings.name = colorspace
    img.pack()
    return img

img_alb = make_blender_image("Supercar_Albedo", alb, "sRGB",      os.path.join(TEX_DIR, "supercar_albedo.png"))
img_orm = make_blender_image("Supercar_ORM",    orm, "Non-Color", os.path.join(TEX_DIR, "supercar_orm.png"))
img_nrm = make_blender_image("Supercar_Normal", nrm, "Non-Color", os.path.join(TEX_DIR, "supercar_normal.png"))

# ---------------------------------------------------------------------------
# 3. 10 Distinct Physical PBR Materials (Using EXACT Blender 5.3 RGBA sockets!)
# ---------------------------------------------------------------------------
def make_pbr_mat(name, base_tint=(1.0, 1.0, 1.0), coat=0.02, coat_rough=0.04,
                 emit_col=(0.0, 0.0, 0.0), emit_str=0.0, double_sided=False):
    mat = bpy.data.materials.new(name=name)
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
        bsdf.inputs["Coat Roughness"].default_value = coat_rough
    if emit_str > 0.0 and "Emission Color" in bsdf.inputs:
        bsdf.inputs["Emission Color"].default_value = (emit_col[0], emit_col[1], emit_col[2], 1.0)
        bsdf.inputs["Emission Strength"].default_value = emit_str

    tex_alb = nt.nodes.new("ShaderNodeTexImage")
    tex_alb.image = img_alb
    if base_tint != (1.0, 1.0, 1.0):
        mix = nt.nodes.new("ShaderNodeMix")
        mix.data_type = 'RGBA'
        mix.blend_type = 'MULTIPLY'
        mix.inputs[0].default_value = 1.0                                      # Factor
        mix.inputs[7].default_value = (base_tint[0], base_tint[1], base_tint[2], 1.0)  # Color B
        nt.links.new(tex_alb.outputs["Color"], mix.inputs[6])                  # Color A
        nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])                # RGBA Result
    else:
        nt.links.new(tex_alb.outputs["Color"], bsdf.inputs["Base Color"])

    tex_orm = nt.nodes.new("ShaderNodeTexImage")
    tex_orm.image = img_orm
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(tex_orm.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
    nt.links.new(sep.outputs["Blue"],  bsdf.inputs["Metallic"])

    gltf_ao = nt.nodes.new("ShaderNodeGroup")
    ao_tree = bpy.data.node_groups.get("glTF Material Output")
    if ao_tree is None:
        ao_tree = bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
        ao_tree.interface.new_socket(name="Occlusion", in_out='INPUT', socket_type='NodeSocketFloat')
    gltf_ao.node_tree = ao_tree
    nt.links.new(sep.outputs["Red"], gltf_ao.inputs["Occlusion"])

    tex_nrm = nt.nodes.new("ShaderNodeTexImage")
    tex_nrm.image = img_nrm
    nrm_node = nt.nodes.new("ShaderNodeNormalMap")
    nrm_node.inputs["Strength"].default_value = 1.0
    nt.links.new(tex_nrm.outputs["Color"], nrm_node.inputs["Color"])
    nt.links.new(nrm_node.outputs["Normal"], bsdf.inputs["Normal"])

    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat

MAT_PAINT    = make_pbr_mat("CarPaint_Clearcoat",  base_tint=(1.0, 1.0, 1.0),   coat=0.92, coat_rough=0.03)
MAT_HOOD     = make_pbr_mat("HoodPaint_Clearcoat", base_tint=(1.0, 1.0, 1.0),   coat=0.92, coat_rough=0.03)
MAT_GLASS    = make_pbr_mat("Glass_Tinted",        base_tint=(1.0, 1.0, 1.0),   coat=0.65, coat_rough=0.02)
MAT_GRILLE   = make_pbr_mat("Grille_Honeycomb",    base_tint=(1.0, 1.0, 1.0),   coat=0.02, coat_rough=0.60)
MAT_CARBON   = make_pbr_mat("CarbonFiber_Weave",   base_tint=(1.0, 1.0, 1.0),   coat=0.45, coat_rough=0.14)
MAT_CHROME   = make_pbr_mat("Chrome_Brushed",      base_tint=(1.0, 1.0, 1.0),   coat=0.20, coat_rough=0.08)
MAT_MATTE    = make_pbr_mat("Matte_WheelWell",     base_tint=(1.0, 1.0, 1.0),   coat=0.02, coat_rough=0.70, double_sided=True)
MAT_HEAD_LED = make_pbr_mat("Headlight_LED",       base_tint=(0.94, 0.98, 1.0), coat=0.55, emit_col=(0.92, 0.97, 1.0), emit_str=8.0)
MAT_TAIL_LED = make_pbr_mat("Taillight_LED",       base_tint=(1.0, 0.08, 0.05), coat=0.55, emit_col=(1.0, 0.07, 0.04), emit_str=7.0)
MAT_ENGINE   = make_pbr_mat("Engine_RedCrackle",   base_tint=(1.0, 1.0, 1.0),   coat=0.12, coat_rough=0.35)

MAT_TILE = {
    MAT_PAINT:    (0, 0),
    MAT_HOOD:     (0, 0),
    MAT_GLASS:    (1, 0),
    MAT_GRILLE:   (2, 0),
    MAT_CARBON:   (3, 0),
    MAT_CHROME:   (0, 1),
    MAT_MATTE:    (1, 1),
    MAT_HEAD_LED: (2, 1),
    MAT_TAIL_LED: (2, 1),
    MAT_ENGINE:   (3, 1),
}

# ---------------------------------------------------------------------------
# 4. C2-Smooth Exotic Supercar Surface Design Functions
# ---------------------------------------------------------------------------
def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)

def smoothstep(e0, e1, x):
    t = clamp((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)

def gauss(x, mu, sig):
    d = (x - mu) / sig
    return math.exp(-0.5 * d * d)

def half_width(y):
    nose_t = smoothstep(-2.26, -1.55, y)
    tail_t = smoothstep( 2.26,  1.86, y)
    w = 0.66 + 0.36 * (nose_t ** 0.56) * (0.88 + 0.12 * (tail_t ** 0.7))
    w += 0.050 * gauss(y, -1.35, 0.34)   # Front wheel arch flare
    w -= 0.068 * gauss(y, -0.15, 0.45)   # Coke-bottle door waist
    w += 0.088 * gauss(y,  1.28, 0.48)   # Muscular rear haunch
    w -= 0.050 * smoothstep(1.90, 2.26, y)
    return w

def z_sill(y):
    z = 0.158
    z += 0.022 * smoothstep(-2.00, -2.26, y)
    z += 0.185 * (smoothstep(1.66, 2.25, y) ** 1.35)
    return z

def z_shoulder(y):
    t = clamp((y + 2.26) / 4.52, 0.0, 1.0)
    z = 0.42 + 0.44 * (t ** 0.55)
    z += 0.165 * gauss(y, -1.35, 0.40)   # Sculpted muscular front fender arch over front wheel!
    z -= 0.045 * gauss(y, -0.22, 0.40)
    z += 0.118 * gauss(y,  1.26, 0.48)   # Wide muscular rear haunch!
    z -= 0.025 * smoothstep(1.85, 2.26, y)
    return z

def z_center_deck(y):
    sh = z_shoulder(y)
    hood_drop = 0.065 * gauss(y, -1.52, 0.48) * smoothstep(-2.26, -1.90, y)
    return sh - hood_drop

def hood_half_width(y):
    t = clamp((y - (-2.08)) / ((-0.84) - (-2.08)), 0.0, 1.0)
    return 0.42 + 0.21 * (t ** 0.74)

def z_hood_surface(x, y):
    hw = max(hood_half_width(y), 0.1)
    u = clamp(abs(x) / hw, 0.0, 1.0)
    t = clamp((y - (-2.08)) / ((-0.84) - (-2.08)), 0.0, 1.0)
    base_z = 0.525 + 0.220 * (t ** 0.88) + 0.036 * math.sin(t * math.pi)
    crown = 0.022 * (1.0 - u * u) + 0.010 * math.exp(-((u - 0.58) / 0.16) ** 2) * math.sin(t * math.pi)
    edge_roll = -0.008 * (u ** 6)
    return base_z + crown + edge_roll

def cabin_half_width(y):
    """Exact teardrop greenhouse width matching the sculpted door beltline at windshield base (-0.85)!"""
    if y < -0.13:
        t = clamp((y - (-0.85)) / ((-0.13) - (-0.85)), 0.0, 1.0)
        # Widens cleanly to 0.825m at windshield cowl so A-pillar lands squarely on the door beltline!
        return 0.825 - 0.215 * (t ** 0.92)
    elif y <= 0.55:
        t = clamp((y - (-0.13)) / (0.55 - (-0.13)), 0.0, 1.0)
        return 0.610 - 0.032 * t
    else:
        t = clamp((y - 0.55) / (1.94 - 0.55), 0.0, 1.0)
        return 0.578 - 0.118 * (t ** 1.1)

def z_canopy_top(y):
    if y <= -0.14:
        t = clamp((y - (-0.84)) / ((-0.14) - (-0.84)), 0.0, 1.0)
        return 0.745 + 0.415 * (1.0 - (1.0 - t) ** 1.42)
    elif y <= 0.54:
        t = clamp((y - (-0.14)) / (0.54 - (-0.14)), 0.0, 1.0)
        return 1.160 + 0.022 * math.sin(t * math.pi) - 0.014 * t
    else:
        t = clamp((y - 0.54) / (1.92 - 0.54), 0.0, 1.0)
        return 1.146 - 0.268 * (t ** 1.15)

WHEEL_Y = (-1.35, +1.35)
WHEEL_Z = 0.35
ARCH_R  = 0.406

# ---------------------------------------------------------------------------
# 5. Clean Mesh Builder Helpers (Always Triangulate N-gons -> Zero glTF Warnings!)
# ---------------------------------------------------------------------------
EXPORT_OBJECTS = []

def apply_tile_uvs(bm, mat, uv_scale=1.0):
    uv_layer = bm.loops.layers.uv.verify()
    tc, tr = MAT_TILE[mat]
    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
            co = loop.vert.co
            if az >= ax and az >= ay:
                u_raw, v_raw = co.x * uv_scale, co.y * uv_scale
            elif ax >= ay:
                u_raw, v_raw = co.y * uv_scale, co.z * uv_scale
            else:
                u_raw, v_raw = co.x * uv_scale, co.z * uv_scale
            # Account for 1:2 tile aspect ratio (256px wide x 512px tall) so patterns stay square!
            u_w = abs(((u_raw * 0.5) % 2.0) - 1.0)
            v_w = abs(((v_raw * 0.25) % 2.0) - 1.0)
            loop[uv_layer].uv = tile_uv(tc, tr, u_w, v_w)

def finalize_mesh(name, bm, mat, auto_uv_scale=1.0, smooth=True, sharp_angle_deg=44.0,
                  triangulate=False, add_to_export=True):
    if triangulate:
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    for f in bm.faces:
        f.smooth = smooth
    apply_tile_uvs(bm, mat, auto_uv_scale)

    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat)

    if smooth and sharp_angle_deg < 179.0:
        es = obj.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
        es.split_angle = math.radians(sharp_angle_deg)
        es.use_edge_angle = True

    if add_to_export:
        EXPORT_OBJECTS.append(obj)
    return obj

def make_grid_surface(name, grid_pts, mat, uv_scale=1.0, thickness=0.0, smooth=True, sharp_deg=48.0):
    bm = bmesh.new()
    ni = len(grid_pts)
    nj = len(grid_pts[0])
    verts = [[bm.verts.new(grid_pts[i][j]) for j in range(nj)] for i in range(ni)]
    for i in range(ni - 1):
        for j in range(nj - 1):
            try:
                bm.faces.new((verts[i][j], verts[i + 1][j], verts[i + 1][j + 1], verts[i][j + 1]))
            except ValueError:
                pass
    obj = finalize_mesh(name, bm, mat, auto_uv_scale=uv_scale, smooth=smooth, sharp_angle_deg=sharp_deg)
    if abs(thickness) > 1e-4:
        sol = obj.modifiers.new("Solidify", 'SOLIDIFY')
        sol.thickness = abs(thickness)
        sol.offset = -1.0 if thickness < 0 else 1.0
        sol.use_rim = True
    return obj

def make_box(name, cx, cy, cz, sx, sy, sz, mat, bevel=0.008, uv_scale=1.2, rot_euler=(0,0,0)):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(sx, sy, sz), verts=bm.verts)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=min(bevel, min(sx, sy, sz) * 0.35),
                        segments=2, affect='EDGES', clamp_overlap=True)
    if any(abs(a) > 1e-5 for a in rot_euler):
        bmesh.ops.rotate(bm, matrix=mathutils.Euler(rot_euler, 'XYZ').to_matrix(), verts=bm.verts)
    bmesh.ops.translate(bm, vec=(cx, cy, cz), verts=bm.verts)
    return finalize_mesh(name, bm, mat, auto_uv_scale=uv_scale, smooth=True, sharp_angle_deg=40.0)

def make_cylinder(name, p0, p1, r0, r1, segs, mat, uv_scale=1.5, cap=True):
    bm = bmesh.new()
    v0 = mathutils.Vector(p0)
    v1 = mathutils.Vector(p1)
    axis = v1 - v0
    length = axis.length
    if length < 1e-5:
        return None
    bmesh.ops.create_cone(bm, cap_ends=cap, cap_tris=True, segments=segs,
                          radius1=r0, radius2=r1, depth=length)
    rot_q = mathutils.Vector((0, 0, 1)).rotation_difference(axis.normalized())
    bmesh.ops.rotate(bm, matrix=rot_q.to_matrix(), verts=bm.verts)
    bmesh.ops.translate(bm, vec=(v0 + v1) * 0.5, verts=bm.verts)
    return finalize_mesh(name, bm, mat, auto_uv_scale=uv_scale, smooth=True, sharp_angle_deg=45.0, triangulate=True)

# ---------------------------------------------------------------------------
# 6. Build Smooth Continuous Sculpted Body_Chassis + EXACT Boolean Circular
#    Wheel Arches, Front Air-Dam Mouth & Rear Fascia Recess (ZERO ZIGZAGS!)
# ---------------------------------------------------------------------------
def build_body_chassis():
    ys = sorted(set(
        [round(-2.24 + 4.46 * i / 76, 4) for i in range(77)] +
        [-2.24, -2.14, -2.08, -1.80, -1.35, -0.84, -0.50, 0.0, 0.54, 1.35, 1.90, 2.12, 2.22]
    ))
    N_HALF = 23

    def eval_ring_point(y, k, side):
        W  = half_width(y)
        zb = z_sill(y)
        zs = z_shoulder(y)
        zm = z_center_deck(y)

        if k <= 3:
            t = k / 3.0
            return (side * (W * 0.85 * t), y, zb)
        elif k <= 14:
            t = (k - 4) / 10.0
            bulge = math.sin(t * math.pi * 0.85) * 0.14 * W
            # Smooth sculpted flank curve with subtle side aero undercut ahead of rear haunch
            intake_sculpt = 0.052 * gauss(y, 0.52, 0.36) * math.sin(t * math.pi)
            x_abs = W * (0.85 + 0.15 * (t ** 0.55)) + bulge * 0.34 - intake_sculpt
            x_abs -= W * 0.055 * (t ** 3.2)
            # Crisp sporty fender crease above the beltline
            x_abs += 0.014 * math.exp(-((t - 0.65) / 0.10) ** 2) * smoothstep(-1.1, -0.5, y) * smoothstep(1.3, 0.7, y)
            z = zb + (zs - zb) * (t ** 0.88)
            return (side * x_abs, y, z)
        else:
            t = (k - 14) / 8.0
            x_sh = W * 0.945
            x_abs = x_sh * (1.0 - t)
            z_base = zs + (zm - zs) * (t ** 1.15)
            z_base += 0.022 * math.exp(-((t - 0.16) / 0.14) ** 2) * (gauss(y, -1.35, 0.45) + gauss(y, 1.25, 0.52))

            # Clean hood bay recess (y in [-2.08, -0.84]) so Hood_Bonnet is a true separate part!
            in_hood_y = smoothstep(-2.11, -2.04, y) * smoothstep(-0.81, -0.87, y)
            hw = hood_half_width(y)
            in_hood_x = smoothstep(hw + 0.03, hw - 0.015, x_abs)
            hood_recess = in_hood_y * in_hood_x

            # Cabin cockpit well
            in_cab_y = smoothstep(-0.86, -0.76, y) * smoothstep(0.60, 0.50, y)
            cw = cabin_half_width(y)
            in_cab_x = smoothstep(cw + 0.04, cw - 0.03, x_abs)
            cab_recess = in_cab_y * in_cab_x

            # Rear engine bay valley under Rear_Engine_Glass
            in_eng_y = smoothstep(0.52, 0.62, y) * smoothstep(1.94, 1.82, y)
            ew = 0.51 - 0.06 * clamp((y - 0.54) / 1.38, 0.0, 1.0)
            in_eng_x = smoothstep(ew + 0.06, ew - 0.04, x_abs)
            eng_recess = in_eng_y * in_eng_x

            z = z_base
            if hood_recess > 0.001:
                z = z * (1.0 - hood_recess) + (z_hood_surface(x_abs, y) - 0.036) * hood_recess
            if cab_recess > 0.001:
                z = z * (1.0 - cab_recess) + 0.50 * cab_recess
            if eng_recess > 0.001:
                z = z * (1.0 - eng_recess) + 0.58 * eng_recess
            return (side * x_abs, y, z)

    bm = bmesh.new()
    rings = []
    for y in ys:
        rv = []
        for k in range(N_HALF):
            rv.append(bm.verts.new(eval_ring_point(y, k, +1.0)))
        for k in range(N_HALF - 2, 0, -1):
            rv.append(bm.verts.new(eval_ring_point(y, k, -1.0)))
        rings.append(rv)

    m = len(rings[0])
    for i in range(len(rings) - 1):
        r0, r1 = rings[i], rings[i + 1]
        for j in range(m):
            jn = (j + 1) % m
            bm.faces.new((r0[j], r0[jn], r1[jn], r1[j]))

    # Close front & rear manifold caps cleanly
    nose_c = bm.verts.new((0.0, -2.27, 0.33))
    for j in range(m):
        jn = (j + 1) % m
        bm.faces.new((nose_c, rings[0][jn], rings[0][j]))

    tail_c = bm.verts.new((0.0, 2.24, 0.58))
    for j in range(m):
        jn = (j + 1) % m
        bm.faces.new((tail_c, rings[-1][j], rings[-1][jn]))

    body = finalize_mesh("Body_Chassis", bm, MAT_PAINT, auto_uv_scale=0.8, smooth=True, sharp_angle_deg=180.0)

    # ---- BOOLEAN CUT 1: 4 Razor-Sharp Circular Wheel Arches (36-seg cylinders!) ----
    cutters = []
    for side in (-1.0, +1.0):
        for wy in WHEEL_Y:
            cbm = bmesh.new()
            bmesh.ops.create_cone(cbm, cap_ends=True, cap_tris=True, segments=36,
                                  radius1=ARCH_R, radius2=ARCH_R, depth=0.72)
            bmesh.ops.rotate(cbm, matrix=mathutils.Euler((0.0, math.pi * 0.5, 0.0), 'XYZ').to_matrix(), verts=cbm.verts)
            bmesh.ops.translate(cbm, vec=(side * 0.96, wy, WHEEL_Z), verts=cbm.verts)
            cmesh = bpy.data.meshes.new("_ArchCutter")
            cbm.to_mesh(cmesh)
            cbm.free()
            cobj = bpy.data.objects.new("_ArchCutter", cmesh)
            bpy.context.collection.objects.link(cobj)
            cutters.append(cobj)

            # Lower arch drop-box so bottom of wheel arch opens cleanly to sill!
            lbm = bmesh.new()
            bmesh.ops.create_cube(lbm, size=1.0)
            bmesh.ops.scale(lbm, vec=(0.72, ARCH_R * 2.0, 0.32), verts=lbm.verts)
            bmesh.ops.translate(lbm, vec=(side * 0.96, wy, 0.19), verts=lbm.verts)
            lmesh = bpy.data.meshes.new("_ArchLower")
            lbm.to_mesh(lmesh)
            lbm.free()
            lobj = bpy.data.objects.new("_ArchLower", lmesh)
            bpy.context.collection.objects.link(lobj)
            cutters.append(lobj)

    # ---- BOOLEAN CUT 2: Sculpted Recessed Front Air-Dam Mouth ----
    fbm = bmesh.new()
    bmesh.ops.create_cube(fbm, size=1.0)
    bmesh.ops.scale(fbm, vec=(1.44, 0.34, 0.26), verts=fbm.verts)
    bmesh.ops.bevel(fbm, geom=list(fbm.edges), offset=0.04, segments=2, affect='EDGES', clamp_overlap=True)
    bmesh.ops.translate(fbm, vec=(0.0, -2.23, 0.27), verts=fbm.verts)
    fmesh = bpy.data.meshes.new("_FrontMouth")
    fbm.to_mesh(fmesh)
    fbm.free()
    fobj = bpy.data.objects.new("_FrontMouth", fmesh)
    bpy.context.collection.objects.link(fobj)
    cutters.append(fobj)

    # ---- BOOLEAN CUT 3: Sculpted Recessed Rear Fascia Vent & Taillight Pocket ----
    rbm = bmesh.new()
    bmesh.ops.create_cube(rbm, size=1.0)
    bmesh.ops.scale(rbm, vec=(1.68, 0.28, 0.34), verts=rbm.verts)
    bmesh.ops.bevel(rbm, geom=list(rbm.edges), offset=0.04, segments=2, affect='EDGES', clamp_overlap=True)
    bmesh.ops.translate(rbm, vec=(0.0, 2.23, 0.62), verts=rbm.verts)
    rmesh = bpy.data.meshes.new("_RearPocket")
    rbm.to_mesh(rmesh)
    rbm.free()
    robj = bpy.data.objects.new("_RearPocket", rmesh)
    bpy.context.collection.objects.link(robj)
    cutters.append(robj)

    # Apply all Boolean cuts cleanly FIRST (no EdgeSplit above them!), then delete temporary cutters!
    bpy.context.view_layer.objects.active = body
    for idx, cobj in enumerate(cutters):
        bm_mod = body.modifiers.new(f"Bool_{idx}", 'BOOLEAN')
        bm_mod.operation = 'DIFFERENCE'
        bm_mod.solver = 'EXACT'
        bm_mod.object = cobj
        bpy.ops.object.modifier_apply(modifier=bm_mod.name)
        c_mesh = cobj.data
        bpy.data.objects.remove(cobj, do_unlink=True)
        bpy.data.meshes.remove(c_mesh)

    # Clean up Boolean mesh, triangulate, validate, smooth shade, and apply crisp EdgeSplit AFTER Booleans!
    bm_fix = bmesh.new()
    bm_fix.from_mesh(body.data)
    bmesh.ops.remove_doubles(bm_fix, verts=bm_fix.verts[:], dist=0.0005)
    bmesh.ops.triangulate(bm_fix, faces=bm_fix.faces[:])
    bmesh.ops.recalc_face_normals(bm_fix, faces=bm_fix.faces)
    for f in bm_fix.faces:
        f.smooth = True
    apply_tile_uvs(bm_fix, MAT_PAINT, 0.8)
    bm_fix.to_mesh(body.data)
    bm_fix.free()
    body.data.validate(clean_customdata=True)
    es = body.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
    es.split_angle = math.radians(44.0)
    es.use_edge_angle = True
    return body

body_obj = build_body_chassis()

# ---------------------------------------------------------------------------
# 7. TRUE SEPARATE HOOD_BONNET OBJECT + Crisp Shut-Line & Carbon Extractor Vent
# ---------------------------------------------------------------------------
def build_separate_hood():
    ni, nj = 24, 21
    pts = []
    for i in range(ni):
        ty = i / (ni - 1)
        y = -2.075 + (-0.855 - (-2.075)) * ty
        hw = hood_half_width(y) - 0.010  # Crisp 10mm shut-line gap
        row = []
        for j in range(nj):
            tx = -1.0 + 2.0 * j / (nj - 1)
            x = tx * hw
            z = z_hood_surface(x, y) + 0.010
            # Central Ferrari/McLaren aerodynamic hood extractor trough
            scoop_y = smoothstep(-1.66, -1.56, y) * smoothstep(-1.20, -1.30, y)
            scoop_x = smoothstep(0.22, 0.15, abs(x))
            z -= 0.022 * scoop_y * scoop_x
            row.append((x, y, z))
        pts.append(row)
    make_grid_surface("Hood_Bonnet", pts, MAT_HOOD, uv_scale=1.0, thickness=-0.018, smooth=True, sharp_deg=44.0)

    # Matte dark recessed shut-line floor right beneath the 10mm hood perimeter gap
    pts_back = []
    for i in range(12):
        ty = i / 11.0
        y = -2.095 + (-0.835 - (-2.095)) * ty
        hw = hood_half_width(y) + 0.006
        row = []
        for j in range(9):
            tx = -1.0 + 2.0 * j / 8.0
            x = tx * hw
            row.append((x, y, z_hood_surface(x, y) - 0.012))
        pts_back.append(row)
    make_grid_surface("Hood_Shutline_Backing", pts_back, MAT_MATTE, uv_scale=1.5, thickness=-0.01, smooth=True)

    # Central Hood Honeycomb Extractor Vent Grille + Carbon Lip
    pts_vent = []
    for i in range(6):
        ty = i / 5.0
        y = -1.58 + 0.32 * ty
        row = []
        for j in range(7):
            tx = -1.0 + 2.0 * j / 6.0
            x = tx * 0.17
            row.append((x, y, z_hood_surface(x, y) - 0.004))
        pts_vent.append(row)
    make_grid_surface("Hood_Extractor_Grille", pts_vent, MAT_GRILLE, uv_scale=4.2, thickness=-0.008, smooth=False)
    make_box("Hood_Vent_Lip_F", 0.0, -1.58, z_hood_surface(0.0, -1.58) + 0.002, 0.36, 0.022, 0.014, MAT_CARBON, bevel=0.004)
    make_box("Hood_Vent_Lip_R", 0.0, -1.26, z_hood_surface(0.0, -1.26) + 0.002, 0.36, 0.022, 0.014, MAT_CARBON, bevel=0.004)

build_separate_hood()

# ---------------------------------------------------------------------------
# 8. Seamless Teardrop Canopy + 100% DENT-FREE Rear Engine Glass & Buttresses
# ---------------------------------------------------------------------------
def build_greenhouse():
    # Shared exact mathematical edge functions so Windshield, A-Pillar, Roof, B-Pillar,
    # Side Door Windows & Door Beltline meet with ZERO gaps (Coons patch exact boundary match!)
    def apillar_edge(tz, side):
        """Exact shared curve of Windshield outer edge / A-Pillar / Side Window front edge."""
        y = -0.85 + (-0.13 - (-0.85)) * tz
        cw = cabin_half_width(y) - 0.012
        zt = z_canopy_top(y)
        y_w = y + 0.056 * (1.0 - 0.35 * tz)
        z_w = zt - 0.042 * (0.45 + 0.55 * tz)
        return mathutils.Vector((side * cw, y_w, z_w))

    def roof_rail_edge(tu, side):
        """Exact shared curve of Roof outer rail / Side Window top edge."""
        y0 = -0.13 + 0.056 * 0.65  # Exact match to apillar_edge(1.0).y!
        y1 = 0.54
        y = y0 + (y1 - y0) * tu
        cw = cabin_half_width(y) - 0.012
        zt = z_canopy_top(y) - 0.042
        return mathutils.Vector((side * cw, y, zt))

    def door_beltline_edge(tu, side):
        """Exact shared curve along the sculpted Body_Chassis door top beltline."""
        p0 = apillar_edge(0.0, side)
        y0 = p0.y
        y1 = 0.66
        y = y0 + (y1 - y0) * tu
        # Blend smoothly from exact A-pillar foot into the sculpted Body_Chassis shoulder curve
        x_body = half_width(y) * 0.895
        x = p0.x * (1.0 - smoothstep(0.0, 0.25, tu)) + (side * x_body) * smoothstep(0.0, 0.25, tu)
        z_body = z_shoulder(y) - 0.016
        z = p0.z * (1.0 - smoothstep(0.0, 0.18, tu)) + z_body * smoothstep(0.0, 0.18, tu)
        return mathutils.Vector((x, y, z))

    def bpillar_edge(tz, side):
        """Exact shared curve of swept B-Pillar / Side Window rear edge."""
        p_bot = door_beltline_edge(1.0, side)
        p_top = roof_rail_edge(1.0, side)
        # Subtle outward tumblehome bow matching real automotive coupe glass
        p = p_bot.lerp(p_top, tz)
        p.x += side * 0.016 * math.sin(tz * math.pi)
        return p

    # A. Panoramic Raked Windshield (matches apillar_edge exactly at tx = +-1!)
    ws_pts = []
    for i in range(18):
        tz = i / 17.0
        y = -0.85 + (-0.13 - (-0.85)) * tz
        cw = cabin_half_width(y) - 0.012
        zt = z_canopy_top(y)
        row = []
        for j in range(17):
            tx = -1.0 + 2.0 * j / 16.0
            x = tx * cw
            y_wrap = y + 0.056 * (tx * tx) * (1.0 - 0.35 * tz)
            z_wrap = zt - 0.042 * (tx * tx) * (0.45 + 0.55 * tz)
            row.append((x, y_wrap, z_wrap))
        ws_pts.append(row)
    make_grid_surface("Windshield_Front", ws_pts, MAT_GLASS, uv_scale=1.0, thickness=-0.012, smooth=True, sharp_deg=60.0)

    # B. Double-Bubble Painted Roof Panel (matches roof_rail_edge exactly at tx = +-1!)
    rf_pts = []
    y_roof_start = -0.13 + 0.056 * 0.65
    for i in range(14):
        tu = i / 13.0
        y = y_roof_start + (0.55 - y_roof_start) * tu
        cw = cabin_half_width(y) - 0.008
        zt = z_canopy_top(y)
        row = []
        for j in range(17):
            tx = -1.0 + 2.0 * j / 16.0
            x = tx * cw
            bubble = 0.010 * math.exp(-((abs(tx) - 0.45) / 0.25) ** 2) * math.sin(tu * math.pi)
            # Curve front roof header seamlessly into the windshield wrap!
            y_cur = y - 0.056 * 0.65 * (1.0 - tx * tx) * (1.0 - tu)
            z = zt - 0.042 * (tx * tx) + bubble
            row.append((x, y_cur, z))
        rf_pts.append(row)
    make_grid_surface("Roof_Panel", rf_pts, MAT_PAINT, uv_scale=1.0, thickness=-0.022, smooth=True, sharp_deg=50.0)

    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        # C. Sculpted Curved A-Pillars hugging apillar_edge flush (ZERO gap to windshield or side window!)
        ap_pts = []
        for i in range(16):
            tz = i / 15.0
            p = apillar_edge(tz, side)
            row = []
            for k in range(5):
                ang = (k / 4.0) * math.pi
                px = p.x + side * (-0.012 + 0.032 * math.sin(ang))
                py = p.y - 0.016 * math.cos(ang)
                pz = p.z + 0.010 * math.sin(ang) - 0.010 * (1.0 - math.sin(ang * 0.5))
                row.append((px, py, pz))
            ap_pts.append(row)
        make_grid_surface(f"APillar_{tag}", ap_pts, MAT_PAINT, uv_scale=1.2, thickness=-0.018, smooth=True, sharp_deg=55.0)

        # D. COONS-PATCH Flush Dark-Tinted Side Door Window — 100% aligned to A-pillar, Roof, B-pillar & Door Beltline!
        sw_pts = []
        P00 = door_beltline_edge(0.0, side)
        P10 = door_beltline_edge(1.0, side)
        P01 = roof_rail_edge(0.0, side)
        P11 = roof_rail_edge(1.0, side)
        for i in range(16):
            tu = i / 15.0
            C_bot = door_beltline_edge(tu, side)
            C_top = roof_rail_edge(tu, side)
            row = []
            for j in range(12):
                tz = j / 11.0
                C_left  = apillar_edge(tz, side)
                C_right = bpillar_edge(tz, side)
                # Exact Coons bilinear-blended boundary patch: matches all 4 edges to 0.000mm!
                L_u = C_left * (1.0 - tu) + C_right * tu
                L_v = C_bot * (1.0 - tz) + C_top * tz
                B_uv = (P00 * (1.0 - tu) * (1.0 - tz) +
                        P10 * tu * (1.0 - tz) +
                        P01 * (1.0 - tu) * tz +
                        P11 * tu * tz)
                pt = L_u + L_v - B_uv
                # Subtle outward coupe glass curvature strictly in interior (0 at all 4 locked edges!)
                pt.x += side * 0.014 * math.sin(tu * math.pi) * math.sin(tz * math.pi)
                # Slight 1.2cm downward tuck at door beltline so glass seats cleanly into door weatherstrip
                pt.z -= 0.014 * (1.0 - tz) * (1.0 - tz)
                row.append((pt.x, pt.y, pt.z))
            sw_pts.append(row)
        make_grid_surface(f"Side_Window_{tag}", sw_pts, MAT_GLASS, uv_scale=1.0, thickness=-0.012, smooth=True, sharp_deg=60.0)

        # D2. Sleek Matte-Black Door Window-Sill Weatherstrip Trim sealing glass cleanly to door top!
        sill_pts = []
        for i in range(14):
            tu = i / 13.0
            pb = door_beltline_edge(tu, side)
            sill_pts.append([
                (pb.x - side * 0.018, pb.y, pb.z - 0.012),
                (pb.x + side * 0.018, pb.y, pb.z - 0.010),
                (pb.x + side * 0.014, pb.y, pb.z + 0.014),
                (pb.x - side * 0.014, pb.y, pb.z + 0.012),
            ])
        make_grid_surface(f"Door_WindowSill_{tag}", sill_pts, MAT_MATTE, uv_scale=2.0, thickness=-0.008, smooth=True)

        # D3. Crisp Triangular Matte-Black A-Pillar Mirror Gusset Sail at lower front corner of door window
        p_ap0 = apillar_edge(0.0, side)
        p_ap1 = apillar_edge(0.22, side)
        p_bl1 = door_beltline_edge(0.16, side)
        gbm = bmesh.new()
        gv0 = gbm.verts.new((p_ap0.x + side * 0.008, p_ap0.y, p_ap0.z - 0.010))
        gv1 = gbm.verts.new((p_ap1.x + side * 0.008, p_ap1.y, p_ap1.z))
        gv2 = gbm.verts.new((p_bl1.x + side * 0.008, p_bl1.y, p_bl1.z - 0.006))
        gbm.faces.new((gv0, gv1, gv2))
        sail_obj = finalize_mesh(f"Mirror_Sail_{tag}", gbm, MAT_MATTE, auto_uv_scale=2.0, smooth=False)
        sol = sail_obj.modifiers.new("Solidify", 'SOLIDIFY')
        sol.thickness = 0.022
        sol.offset = 0.0

        # E. Swept Gloss-Carbon B-Pillar locked seamlessly between side door glass & flying buttress!
        pb0 = bpillar_edge(0.0, side)
        pb1 = bpillar_edge(1.0, side)
        make_cylinder(f"BPillar_{tag}",
                      (pb0.x, pb0.y + 0.012, pb0.z - 0.015),
                      (pb1.x, pb1.y + 0.010, pb1.z + 0.010),
                      0.040, 0.034, 12, MAT_CARBON)

        # F. Sculpted Exotic Flying Buttresses flanking the smooth rear engine glass
        bt_pts = []
        for i in range(18):
            ty = i / 17.0
            y = 0.54 + (2.06 - 0.54) * ty
            z_top = z_canopy_top(y) - 0.028 - 0.022 * (ty ** 1.3)
            z_bot = z_shoulder(y) - 0.025
            x_in  = 0.495 - 0.075 * ty
            x_out = half_width(y) * (0.78 + 0.12 * ty)
            row = [
                (side * x_in,                    y, z_bot),
                (side * (x_in + 0.02),           y, z_top - 0.010),
                (side * (x_in + 0.09),           y, z_top + 0.008),
                (side * (0.5 * (x_in + x_out)),  y, z_top - 0.016),
                (side * x_out,                   y, z_bot + 0.024),
                (side * x_out,                   y, z_bot - 0.020),
            ]
            bt_pts.append(row)
        make_grid_surface(f"Rear_Buttress_{tag}", bt_pts, MAT_PAINT, uv_scale=1.0, thickness=-0.026, smooth=True, sharp_deg=48.0)

    # G. 100% SMOOTH, DENT-FREE Curved Rear Engine Glass!
    rg_pts = []
    for i in range(20):
        ty = i / 19.0
        y = 0.54 + (1.88 - 0.54) * ty
        half_w = 0.490 - 0.075 * ty
        z_center = z_canopy_top(y) - 0.028
        row = []
        for j in range(17):
            tx = -1.0 + 2.0 * j / 16.0
            x = tx * half_w
            z = z_center - 0.018 * (tx * tx)
            row.append((x, y, z))
        rg_pts.append(row)
    make_grid_surface("Rear_Engine_Glass", rg_pts, MAT_GLASS, uv_scale=1.0, thickness=-0.010, smooth=True, sharp_deg=65.0)

    # Rear engine glass trim & carbon heat-extractor louvers
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        make_cylinder(f"RearGlass_Trim_{tag}",
                      (side * 0.485, 0.56, z_canopy_top(0.56) - 0.042),
                      (side * 0.415, 1.86, z_canopy_top(1.86) - 0.042),
                      0.015, 0.013, 10, MAT_MATTE)
        for li in range(4):
            yl = 0.84 + li * 0.24
            zl = z_canopy_top(yl) - 0.042
            xl = side * (0.465 - li * 0.012)
            make_box(f"Engine_Louver_{tag}_{li}", xl, yl, zl, 0.072, 0.14, 0.014, MAT_CARBON, bevel=0.003, rot_euler=(-0.18, 0.0, 0.0))

    # Compact Cabin Interior Tub — strictly tucked INSIDE the greenhouse (NEVER pokes through windshield!)
    make_box("Cabin_Interior_Tub", 0.0, 0.12, 0.66, 1.06, 0.86, 0.28, MAT_MATTE, bevel=0.04)
    make_box("Cabin_Dashboard",    0.0, -0.44, 0.68, 1.06, 0.34, 0.16, MAT_MATTE, bevel=0.03, rot_euler=(0.18, 0.0, 0.0))
    for side in (-1.0, +1.0):
        make_box(f"Seat_Back_{'R' if side > 0 else 'L'}",
                 side * 0.28, 0.26, 0.82, 0.32, 0.12, 0.36, MAT_MATTE, bevel=0.04, rot_euler=(-0.22, 0.0, 0.0))

build_greenhouse()

# ---------------------------------------------------------------------------
# 9. Detailed Red-Crackle Twin-Plenum V8 Engine Under Rear Engine Glass
# ---------------------------------------------------------------------------
def build_v8_engine():
    make_box("V8_Engine_Floor",      0.0,  1.22, 0.62, 0.82, 1.16, 0.06, MAT_MATTE, bevel=0.01)
    make_box("V8_Carbon_Surround_L", -0.42, 1.22, 0.72, 0.07, 1.10, 0.14, MAT_CARBON, bevel=0.01)
    make_box("V8_Carbon_Surround_R",  0.42, 1.22, 0.72, 0.07, 1.10, 0.14, MAT_CARBON, bevel=0.01)
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        make_box(f"V8_Plenum_{tag}", side * 0.18, 1.20, 0.77, 0.20, 0.80, 0.10, MAT_ENGINE, bevel=0.022,
                 rot_euler=(-0.14, side * 0.14, 0.0))
        for k in range(4):
            yr = 0.88 + k * 0.21
            make_cylinder(f"V8_Runner_{tag}_{k}", (side * 0.03, yr, 0.71), (side * 0.18, yr, 0.81 - k * 0.026),
                          0.022, 0.022, 10, MAT_CHROME)
    make_cylinder("V8_Strut_Brace", (-0.40, 0.92, 0.85), (0.40, 0.92, 0.85), 0.015, 0.015, 10, MAT_CARBON)

build_v8_engine()

# ---------------------------------------------------------------------------
# 10. Front Fascia: Recessed Honeycomb Air-Dam Grille, Carbon Splitter &
#     Sharp Flush Boomerang LED Headlights
# ---------------------------------------------------------------------------
def build_front_fascia():
    # Carbon Splitter (z_min = 0.140m -> exact 1:1 match with vehicles.cfg y_offset = 0.14!)
    sp_pts = []
    for i in range(6):
        ty = i / 5.0
        y = -2.30 + 0.34 * ty
        w = 0.68 + 0.30 * (ty ** 0.55)
        row = []
        for j in range(15):
            tx = -1.0 + 2.0 * j / 14.0
            x = tx * w
            y_cur = y + 0.072 * (tx * tx) * (1.0 - ty)
            z = 0.156 + 0.008 * (1.0 - ty) * (1.0 - tx * tx)
            row.append((x, y_cur, z))
        sp_pts.append(row)
    make_grid_surface("Front_Carbon_Splitter", sp_pts, MAT_CARBON, uv_scale=2.4, thickness=-0.018, smooth=True, sharp_deg=35.0)
    for side in (-1.0, +1.0):
        make_box(f"Front_Canard_{'R' if side > 0 else 'L'}", side * 0.91, -1.96, 0.20, 0.022, 0.30, 0.11, MAT_CARBON, bevel=0.005)

    # Recessed Front Honeycomb Grille sitting cleanly inside the Boolean-carved nose mouth!
    gr_pts = []
    for i in range(6):
        tz = i / 5.0
        z = 0.165 + 0.215 * tz
        row = []
        for j in range(15):
            tx = -1.0 + 2.0 * j / 14.0
            x = tx * 0.72
            y = -2.185 + 0.115 * (tx * tx) + 0.03 * (1.0 - tz)
            row.append((x, y, z))
        gr_pts.append(row)
    make_grid_surface("Front_Grille_Mesh", gr_pts, MAT_GRILLE, uv_scale=4.5, thickness=0.020, smooth=False)
    make_box("Front_Grille_Backing",    0.0, -2.09, 0.27, 1.44, 0.05, 0.22, MAT_MATTE, bevel=0.005)
    make_box("Front_Grille_CarbonVane", 0.0, -2.21, 0.265, 1.38, 0.055, 0.018, MAT_CARBON, bevel=0.004)
    # Brushed-chrome nose emblem
    make_box("Front_Emblem_Chrome",     0.0, -2.215, 0.468, 0.064, 0.022, 0.044, MAT_CHROME, bevel=0.004, rot_euler=(0.45, 0.0, 0.0))

    # Sharp Flush Boomerang LED Headlights (clean continuous flush bezel!)
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        hl_pts = []
        for i in range(6):
            ty = i / 5.0
            y = -2.08 + 0.36 * ty
            row = []
            for j in range(6):
                tx = j / 5.0
                x_in  = 0.49 + 0.13 * ty
                x_out = 0.72 + 0.18 * (ty ** 0.7)
                x = side * (x_in + (x_out - x_in) * tx)
                z = z_hood_surface(min(abs(x), hood_half_width(y)), y) + 0.024 + 0.036 * tx + 0.012 * ty
                row.append((x, y, z))
            hl_pts.append(row)
        make_grid_surface(f"Headlight_Housing_{tag}", hl_pts, MAT_MATTE, uv_scale=2.0, thickness=-0.020, smooth=True)
        make_cylinder(f"Headlight_DRL_Outer_{tag}", (side * 0.62, -2.06, 0.525), (side * 0.84, -1.74, 0.668), 0.017, 0.013, 10, MAT_HEAD_LED)
        make_cylinder(f"Headlight_DRL_Inner_{tag}", (side * 0.53, -2.04, 0.532), (side * 0.66, -2.05, 0.522), 0.015, 0.015, 10, MAT_HEAD_LED)
        make_cylinder(f"Headlight_Proj1_{tag}",     (side * 0.65, -1.94, 0.575), (side * 0.66, -1.99, 0.570), 0.028, 0.025, 12, MAT_HEAD_LED)
        make_cylinder(f"Headlight_Proj2_{tag}",     (side * 0.74, -1.82, 0.628), (side * 0.75, -1.87, 0.622), 0.026, 0.023, 12, MAT_HEAD_LED)

build_front_fascia()

# ---------------------------------------------------------------------------
# 11. Side Details: Carbon Side Skirts, Mid-Engine Intakes, Mirrors,
#     Clean Circular Wheel-Well Drums + Sculpted Carbon Fender Arch Lips!
# ---------------------------------------------------------------------------
def build_side_details():
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        make_box(f"Side_Skirt_{tag}", side * 0.93, 0.0, 0.162, 0.14, 1.78, 0.040, MAT_CARBON, bevel=0.008)

        # Sleek Flush Mid-Engine Side Air Intake Scoop tucked smoothly into the rear fender shoulder!
        make_box(f"Side_Intake_Frame_{tag}", side * 0.895, 0.62, 0.52, 0.08, 0.44, 0.28, MAT_CARBON, bevel=0.014,
                 rot_euler=(0.0, 0.0, side * 0.16))
        make_box(f"Side_Intake_Mesh_{tag}",  side * 0.915, 0.61, 0.52, 0.05, 0.36, 0.22, MAT_GRILLE, bevel=0.004,
                 uv_scale=3.8, rot_euler=(0.0, 0.0, side * 0.16))

        # Flush Brushed-Chrome Door Handle
        make_box(f"Door_Handle_{tag}", side * 0.942, 0.22, 0.68, 0.026, 0.14, 0.022, MAT_CHROME, bevel=0.006)

        # Aero Wing Mirror mounted cleanly on the door/A-pillar mirror sail (ZERO floating gap!)
        make_cylinder(f"Mirror_Stalk_{tag}", (side * 0.85, -0.66, 0.745), (side * 1.07, -0.58, 0.825), 0.015, 0.012, 10, MAT_CARBON)
        make_box(f"Mirror_Cap_{tag}",   side * 1.09, -0.57, 0.840, 0.15, 0.10, 0.070, MAT_PAINT, bevel=0.022,
                 rot_euler=(0.0, side * -0.10, side * -0.22))
        make_box(f"Mirror_Glass_{tag}", side * 1.09, -0.525, 0.840, 0.12, 0.012, 0.052, MAT_CHROME, bevel=0.002,
                 rot_euler=(0.0, side * -0.10, side * -0.22))

        # 4 Clean Recessed Matte-Black Inner Wheel-Well Liners (STRICTLY tucked inside the painted fender arches!)
        for wy in WHEEL_Y:
            wtag = f"{tag}_{'F' if wy < 0 else 'R'}"
            segs = 32
            bm = bmesh.new()
            r_in = ARCH_R - 0.004   # Strictly inside the Boolean cut -> NEVER pokes through fender top!
            x_out = side * (half_width(wy) * 0.945)
            x_in  = side * 0.60
            ring_out, ring_in = [], []
            for k in range(segs + 1):
                ang = math.radians(-8.0 + 196.0 * k / segs)
                py = wy + r_in * math.cos(ang)
                pz = max(0.175, WHEEL_Z + r_in * math.sin(ang))
                ring_out.append(bm.verts.new((x_out, py, pz)))
                ring_in.append(bm.verts.new((x_in, py, pz)))
            for k in range(segs):
                bm.faces.new((ring_out[k], ring_out[k + 1], ring_in[k + 1], ring_in[k]))
            c_in = bm.verts.new((x_in, wy, WHEEL_Z))
            for k in range(segs):
                bm.faces.new((c_in, ring_in[k], ring_in[k + 1]))
            finalize_mesh(f"WheelWell_{wtag}", bm, MAT_MATTE, auto_uv_scale=2.0, smooth=True, triangulate=True)

build_side_details()

# ---------------------------------------------------------------------------
# 12. Rear Fascia: Recessed Honeycomb Vent Mesh, Razor Twin-Bar Crimson LED
#     Taillights, 6-Strake Carbon Diffuser, Quad Chrome Exhausts & Carbon Wing
# ---------------------------------------------------------------------------
def build_rear_fascia():
    # Recessed Rear Heat-Extractor Honeycomb Mesh (sitting cleanly inside the Boolean pocket!)
    make_box("Rear_Fascia_Backing", 0.0, 2.13,  0.60, 1.66, 0.05, 0.30, MAT_MATTE, bevel=0.005)
    make_box("Rear_Fascia_Grille",  0.0, 2.185, 0.59, 1.62, 0.032, 0.24, MAT_GRILLE, bevel=0.004, uv_scale=3.0)

    # Smoked Dark Rear Taillight Bezel + Twin Razor-Sharp Glowing Crimson LED Blades!
    make_box("Taillight_Bezel_Full", 0.0, 2.215, 0.725, 1.68, 0.042, 0.092, MAT_MATTE, bevel=0.008)
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        make_box(f"Taillight_Blade_Top_{tag}", side * 0.60, 2.242, 0.742, 0.44, 0.024, 0.022, MAT_TAIL_LED, bevel=0.005)
        make_box(f"Taillight_Blade_Bot_{tag}", side * 0.58, 2.242, 0.704, 0.40, 0.024, 0.018, MAT_TAIL_LED, bevel=0.005)
        make_box(f"Taillight_Hook_{tag}",      side * 0.81, 2.238, 0.723, 0.024, 0.030, 0.060, MAT_TAIL_LED, bevel=0.005)
    make_box("Taillight_Center_Bar", 0.0, 2.240, 0.742, 0.46, 0.020, 0.012, MAT_TAIL_LED, bevel=0.003)

    # Aggressive Multi-Fin Carbon Diffuser + 6 Aerodynamic Strakes
    make_box("Rear_Carbon_Diffuser", 0.0, 2.12, 0.255, 1.66, 0.34, 0.16, MAT_CARBON, bevel=0.012, rot_euler=(0.18, 0.0, 0.0))
    for sx in (-0.68, -0.44, -0.15, 0.15, 0.44, 0.68):
        make_box(f"Diffuser_Strake_{sx:+.2f}", sx, 2.17, 0.245, 0.024, 0.34, 0.19, MAT_CARBON, bevel=0.004, rot_euler=(0.12, 0.0, 0.0))

    # Quad Brushed-Chrome Circular Exhaust Tips with Dark Inner Bores
    for ex in (-0.42, -0.28, 0.28, 0.42):
        make_cylinder(f"Exhaust_Outer_{ex:+.2f}", (ex, 2.10, 0.37), (ex, 2.275, 0.37), 0.048, 0.048, 20, MAT_CHROME)
        make_cylinder(f"Exhaust_Bore_{ex:+.2f}",  (ex, 2.24, 0.37), (ex, 2.280, 0.37), 0.036, 0.036, 18, MAT_MATTE)

    # Swan-Neck Carbon-Fiber Rear Aero Spoiler Wing (trailing edge at y = +2.30m -> exact 4.60m length!)
    wing_pts = []
    for i in range(6):
        ty = i / 5.0
        y = 1.96 + 0.30 * ty
        row = []
        for j in range(17):
            tx = -1.0 + 2.0 * j / 16.0
            x = tx * 0.90
            y_cur = y + 0.040 * (tx * tx) * (1.0 - 0.4 * ty)
            z = 0.985 + 0.022 * math.sin(ty * math.pi) + 0.015 * (tx * tx) + 0.016 * ty
            row.append((x, y_cur, z))
        wing_pts.append(row)
    make_grid_surface("Rear_Carbon_Spoiler", wing_pts, MAT_CARBON, uv_scale=2.4, thickness=-0.024, smooth=True, sharp_deg=35.0)
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        make_box(f"Wing_Endplate_{tag}", side * 0.91, 2.12, 0.985, 0.018, 0.32, 0.11, MAT_CARBON, bevel=0.004)
        make_box(f"Wing_Pylon_{tag}",    side * 0.40, 2.04, 0.905, 0.028, 0.16, 0.18, MAT_CARBON, bevel=0.006, rot_euler=(-0.22, 0.0, 0.0))

build_rear_fascia()

# ---------------------------------------------------------------------------
# 13. Export Clean Multi-Object, Multi-Material sports_car.glb (ZERO WHEELS!)
# ---------------------------------------------------------------------------
bpy.ops.object.select_all(action='DESELECT')
for obj in EXPORT_OBJECTS:
    obj.select_set(True)
bpy.context.view_layer.objects.active = EXPORT_OBJECTS[0]

min_pt = [1e9, 1e9, 1e9]
max_pt = [-1e9, -1e9, -1e9]
depsgraph = bpy.context.evaluated_depsgraph_get()
total_verts = 0
total_polys = 0
for obj in EXPORT_OBJECTS:
    eo = obj.evaluated_get(depsgraph)
    me = eo.to_mesh()
    total_verts += len(me.vertices)
    total_polys += len(me.polygons)
    for v in me.vertices:
        wp = eo.matrix_world @ v.co
        for k in range(3):
            if wp[k] < min_pt[k]: min_pt[k] = wp[k]
            if wp[k] > max_pt[k]: max_pt[k] = wp[k]
    eo.to_mesh_clear()

bpy.ops.export_scene.gltf(
    filepath=EXPORT_PATH,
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

# ---------------------------------------------------------------------------
# 14. Real EEVEE PBR Studio Render Preview (ONLY after export — NOT exported!)
#     - Apply Ferrari Rosso Corsa preview tint to CarPaint & HoodPaint using
#       Blender 5.3's EXACT RGBA sockets (inputs[6], inputs[7], outputs[2])!
#     - Mount 4 separate car_wheel.glb wheels at GTIP's exact hubs
#     - Render BOTH Front 3/4 and Rear 3/4 with full EEVEE PBR shaders!
# ---------------------------------------------------------------------------
for m_paint in (MAT_PAINT, MAT_HOOD):
    nt = m_paint.node_tree
    bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
    tex_alb = next(n for n in nt.nodes if n.type == 'TEX_IMAGE' and n.image == img_alb)
    mix = nt.nodes.new("ShaderNodeMix")
    mix.data_type = 'RGBA'
    mix.blend_type = 'MULTIPLY'
    mix.inputs[0].default_value = 1.0
    mix.inputs[7].default_value = (0.76, 0.032, 0.028, 1.0)  # Ferrari Rosso Corsa!
    nt.links.new(tex_alb.outputs["Color"], mix.inputs[6])
    nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])

for sx in (-0.88, +0.88):
    for sy in (-1.35, +1.35):
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=WHEEL_GLB)
        for wo in [o for o in bpy.data.objects if o not in before]:
            if wo.parent is None:
                wo.location = (sx, sy, 0.35)
                if sx < 0:
                    wo.rotation_euler = (0.0, 0.0, math.pi)

# Studio reflective floor
bpy.ops.mesh.primitive_plane_add(size=24.0, location=(0.0, 0.0, 0.0))
floor = bpy.context.active_object
floor.name = "Preview_Studio_Floor"
fmat = bpy.data.materials.new("Preview_Floor_Mat")
fmat.use_nodes = True
fbsdf = fmat.node_tree.nodes["Principled BSDF"]
fbsdf.inputs["Base Color"].default_value = (0.11, 0.12, 0.14, 1.0)
fbsdf.inputs["Roughness"].default_value = 0.25
floor.data.materials.append(fmat)

# Bright studio sky + 3-point softbox lighting
world = bpy.context.scene.world
if world is None:
    world = bpy.data.worlds.new("StudioWorld")
    bpy.context.scene.world = world
world.use_nodes = True
bg = world.node_tree.nodes.get("Background")
if bg:
    bg.inputs["Color"].default_value = (0.36, 0.42, 0.52, 1.0)
    bg.inputs["Strength"].default_value = 1.10

def add_area_light(name, loc, target, energy, size, color=(1.0, 1.0, 1.0)):
    ld = bpy.data.lights.new(name=name, type='AREA')
    ld.energy = energy
    ld.size = size
    ld.color = color
    lo = bpy.data.objects.new(name, ld)
    bpy.context.collection.objects.link(lo)
    lo.location = loc
    lo.rotation_euler = (mathutils.Vector(target) - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

add_area_light("Key_Softbox",  ( 4.2, -5.0, 4.0), (0, 0, 0.55), 1800.0, 4.0, (1.0, 0.97, 0.92))
add_area_light("Fill_Softbox", (-4.8, -3.2, 2.8), (0, 0, 0.55),  850.0, 4.5, (0.85, 0.92, 1.0))
add_area_light("Rim_Softbox",  (-2.8,  5.5, 3.6), (0, 0, 0.65), 1500.0, 4.0, (1.0, 0.95, 0.90))
add_area_light("Top_Strip",    ( 0.0,  0.0, 5.2), (0, 0, 0.60),  900.0, 6.0, (1.0, 1.0, 1.0))

cam_data = bpy.data.cameras.new("HeroCam")
cam_data.lens = 50.0
cam_obj = bpy.data.objects.new("HeroCam", cam_data)
bpy.context.collection.objects.link(cam_obj)
bpy.context.scene.camera = cam_obj

scene = bpy.context.scene
scene.render.engine = 'BLENDER_EEVEE'
scene.render.resolution_x = 1280
scene.render.resolution_y = 720
scene.render.image_settings.file_format = 'PNG'

    # Render Front 3/4 with FULL EEVEE PBR lighting & reflections
cam_obj.location = (3.45, -4.45, 1.48)
cam_obj.rotation_euler = (mathutils.Vector((0.0, -0.05, 0.52)) - cam_obj.location).to_track_quat('-Z', 'Y').to_euler()
front_png = os.path.join(RENDER_DIR, "supercar_v6_front34.png")
scene.render.filepath = front_png
bpy.ops.render.render(write_still=True)

# Render Direct Side Profile to inspect door / side-window / A-pillar / B-pillar / wheel arch alignment!
cam_obj.location = (5.40, 0.0, 0.92)
cam_obj.rotation_euler = (mathutils.Vector((0.0, 0.0, 0.56)) - cam_obj.location).to_track_quat('-Z', 'Y').to_euler()
side_png = os.path.join(RENDER_DIR, "supercar_v6_side.png")
scene.render.filepath = side_png
bpy.ops.render.render(write_still=True)

# Render Rear 3/4 with FULL EEVEE PBR lighting & reflections
cam_obj.location = (-3.55, 4.50, 1.50)
cam_obj.rotation_euler = (mathutils.Vector((0.0, 0.05, 0.54)) - cam_obj.location).to_track_quat('-Z', 'Y').to_euler()
rear_png = os.path.join(RENDER_DIR, "supercar_v6_rear34.png")
scene.render.filepath = rear_png
bpy.ops.render.render(write_still=True)

# Leave viewport on Front 3/4 and save the packed Blender source project (.blend)
cam_obj.location = (3.45, -4.45, 1.48)
cam_obj.rotation_euler = (mathutils.Vector((0.0, -0.05, 0.52)) - cam_obj.location).to_track_quat('-Z', 'Y').to_euler()
bpy.ops.file.pack_all()
bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH, compress=True)

result = {
    "exported_objects": len(EXPORT_OBJECTS),
    "materials": sorted(m.name for m in MAT_TILE.keys()),
    "total_verts": total_verts,
    "total_polys": total_polys,
    "bbox_min": [round(v, 3) for v in min_pt],
    "bbox_max": [round(v, 3) for v in max_pt],
    "extent":   [round(max_pt[i] - min_pt[i], 3) for i in range(3)],
    "glb_bytes": os.path.getsize(EXPORT_PATH),
    "blend_path": BLEND_PATH,
    "blend_bytes": os.path.getsize(BLEND_PATH),
    "front_png": front_png,
    "side_png":  side_png,
    "rear_png":  rear_png,
}
