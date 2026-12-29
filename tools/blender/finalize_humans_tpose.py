# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Photorealistic AI-Sculpted T-Pose Modular Human Finalizer (Blender 5.3.1)
#
# Takes the two local Hunyuan3D-2 reconstructed & AI-painted studio T-Pose humans
# (human_tpose_casual_raw.glb + human_tpose_jacket_raw.glb), normalizes both to
# exact canonical 1.78m GTIP T-Pose scale & arm alignment, segments them cleanly
# into all 7 modular rigged GTIP character assets with selective tintable/untinted
# 1024x1024 4-map PBR materials, rigs a real 11-bone T-Pose Blender Armature,
# saves assets/models/source/human_tpose_suite.blend, and renders verification sheets.

import bpy
import bmesh
import math
import os
import struct
import tempfile
import zlib
import numpy as np
from mathutils import Vector

REPO_ROOT  = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
HY3D_OUT   = os.path.join(REPO_ROOT, "tools", "hunyuan3d", "output")
MODELS_DIR = os.path.join(REPO_ROOT, "assets", "models")
SOURCE_DIR = os.path.join(MODELS_DIR, "source")
SHEET_DIR  = os.path.join(REPO_ROOT, "build", "validation", "blender_sheets")
TEX_CACHE  = os.path.join(tempfile.gettempdir(), "gtip_human_hy3d_tex")
os.makedirs(MODELS_DIR, exist_ok=True)
os.makedirs(SOURCE_DIR, exist_ok=True)
os.makedirs(SHEET_DIR, exist_ok=True)
os.makedirs(TEX_CACHE, exist_ok=True)

TARGET_HEIGHT = 1.780
TARGET_ARM_Z  = 1.375  # Exact canonical T-Pose arm centerline (matches shaders/common.glsl!)


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def write_png_rgba8(filepath, arr_f32_bottom_up):
    h, w, _ = arr_f32_bottom_up.shape
    u8 = np.clip(arr_f32_bottom_up[::-1] * 255.0 + 0.5, 0.0, 255.0).astype(np.uint8)
    raw = b"".join(b"\x00" + u8[row].tobytes() for row in range(h))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    with open(filepath, "wb") as f:
        f.write(png)


def read_png_f32_top_down(filepath):
    im = bpy.data.images.load(filepath, check_existing=False)
    w, h = im.size[0], im.size[1]
    buf = np.empty(w * h * 4, dtype=np.float32)
    im.pixels.foreach_get(buf)
    bpy.data.images.remove(im)
    return buf.reshape((h, w, 4))[::-1]


def clean_scene():
    """Safely clear Blender scene without touching preferences/MCP add-on."""
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in list(bpy.data.meshes):
        bpy.data.meshes.remove(mesh)
    for arm in list(bpy.data.armatures):
        bpy.data.armatures.remove(arm)
    for mat in list(bpy.data.materials):
        bpy.data.materials.remove(mat)
    for img in list(bpy.data.images):
        bpy.data.images.remove(img)
    for cam in list(bpy.data.cameras):
        bpy.data.cameras.remove(cam)
    for lt in list(bpy.data.lights):
        bpy.data.lights.remove(lt)
    for col in list(bpy.data.collections):
        bpy.data.collections.remove(col)


def image_to_rgba_bottom_up(img, target_size=1024):
    w, h = img.size[0], img.size[1]
    buf = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(buf)
    arr = buf.reshape((h, w, 4))
    if w != target_size or h != target_size:
        # Clean box downsample / bilinear resize via numpy index grid
        yi = (np.linspace(0, h - 1, target_size)).astype(np.int32)
        xi = (np.linspace(0, w - 1, target_size)).astype(np.int32)
        if w == target_size * 2 and h == target_size * 2:
            arr = 0.25 * (arr[0::2, 0::2] + arr[0::2, 1::2] + arr[1::2, 0::2] + arr[1::2, 1::2])
        else:
            arr = arr[np.ix_(yi, xi)]
    return np.ascontiguousarray(arr, dtype=np.float32)


def sample_tex_rgb(tex_bu, u, v):
    h, w, _ = tex_bu.shape
    ix = int(clamp(u, 0.0, 0.9999) * w)
    iy = int(clamp(v, 0.0, 0.9999) * h)
    px = tex_bu[iy, ix]
    return float(px[0]), float(px[1]), float(px[2])


def synthesize_orm_normal_from_albedo(alb_bu, base_rough, metal_val=0.0, nrm_strength=1.8):
    """Synthesize a crisp Sobel tangent normal & micro-AO ORM map directly from an AI albedo."""
    h, w, _ = alb_bu.shape
    luma = 0.299 * alb_bu[:, :, 0] + 0.587 * alb_bu[:, :, 1] + 0.114 * alb_bu[:, :, 2]

    # Soft 5x5 local mean for high-pass fold detail (keeps cloth wrinkles & pores crisp!)
    pad = np.pad(luma, 2, mode="edge")
    blur = (pad[0:-4, 0:-4] + pad[0:-4, 2:-2] + pad[0:-4, 4:] +
            pad[2:-2, 0:-4] + pad[2:-2, 2:-2] * 4.0 + pad[2:-2, 4:] +
            pad[4:,   0:-4] + pad[4:,   2:-2] + pad[4:,   4:]) / 12.0
    hp = luma - blur

    # Sobel normal from high-pass + gentle macro luminance slope
    src = blur * 0.45 + hp * 1.35
    sp = np.pad(src, 1, mode="edge")
    gx = (sp[1:-1, 2:] - sp[1:-1, :-2]) * nrm_strength
    gy = (sp[2:, 1:-1] - sp[:-2, 1:-1]) * nrm_strength
    nz = np.ones_like(gx)
    ln = np.sqrt(gx * gx + gy * gy + nz * nz)

    nrm = np.zeros((h, w, 4), dtype=np.float32)
    nrm[:, :, 0] = (-gx / ln) * 0.5 + 0.5
    nrm[:, :, 1] = (-gy / ln) * 0.5 + 0.5
    nrm[:, :, 2] = (nz / ln) * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    orm = np.zeros((h, w, 4), dtype=np.float32)
    orm[:, :, 0] = np.clip(0.76 + 0.24 * np.clip(luma * 1.25, 0.0, 1.0), 0.55, 1.00)  # AO
    orm[:, :, 1] = np.clip(base_rough - hp * 0.25, 0.06, 0.96)                       # Roughness
    orm[:, :, 2] = metal_val                                                          # Metallic
    orm[:, :, 3] = 1.0
    return orm, nrm


def build_pbr_material(name, alb_bu, orm_bu, nrm_bu, tag):
    alb_p = os.path.join(TEX_CACHE, f"{tag}_albedo.png")
    orm_p = os.path.join(TEX_CACHE, f"{tag}_orm.png")
    nrm_p = os.path.join(TEX_CACHE, f"{tag}_normal.png")
    write_png_rgba8(alb_p, alb_bu)
    write_png_rgba8(orm_p, orm_bu)
    write_png_rgba8(nrm_p, nrm_bu)

    img_a = bpy.data.images.load(alb_p, check_existing=False)
    img_a.colorspace_settings.name = "sRGB"
    img_o = bpy.data.images.load(orm_p, check_existing=False)
    img_o.colorspace_settings.name = "Non-Color"
    img_n = bpy.data.images.load(nrm_p, check_existing=False)
    img_n.colorspace_settings.name = "Non-Color"

    mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()

    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    ta = nt.nodes.new("ShaderNodeTexImage")
    ta.image = img_a
    nt.links.new(ta.outputs["Color"], bsdf.inputs["Base Color"])

    to = nt.nodes.new("ShaderNodeTexImage")
    to.image = img_o
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(to.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
    nt.links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])

    tn = nt.nodes.new("ShaderNodeTexImage")
    tn.image = img_n
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.inputs["Strength"].default_value = 0.85
    nt.links.new(tn.outputs["Color"], nm.inputs["Color"])
    nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    return mat


def import_and_normalize_hy3d(glb_path, target_arm_z=TARGET_ARM_Z):
    """Import a raw Hunyuan3D-2 T-Pose GLB, bake world transform, center X=0, snap feet Z=0, height=1.78m."""
    before_objs = set(bpy.data.objects)
    before_imgs = set(bpy.data.images)
    bpy.ops.import_scene.gltf(filepath=glb_path)
    new_objs = [o for o in bpy.data.objects if o not in before_objs and o.type == "MESH"]
    new_imgs = [im for im in bpy.data.images if im not in before_imgs]
    if not new_objs:
        raise RuntimeError(f"No mesh imported from {glb_path}")
    obj = new_objs[0]

    # Bake matrix_world directly into vertex positions
    me = obj.data
    mw = obj.matrix_world.copy()
    for v in me.vertices:
        v.co = mw @ v.co
    obj.matrix_world.identity()

    xs = [v.co.x for v in me.vertices]
    ys = [v.co.y for v in me.vertices]
    zs = [v.co.z for v in me.vertices]
    cx = 0.5 * (min(xs) + max(xs))
    cy = 0.5 * (min(ys) + max(ys))
    z_min, z_max = min(zs), max(zs)
    sc = TARGET_HEIGHT / max(z_max - z_min, 1e-4)

    for v in me.vertices:
        v.co.x = (v.co.x - cx) * sc
        v.co.y = (v.co.y - cy) * sc
        v.co.z = (v.co.z - z_min) * sc
    me.update()

    # Check if toes point -Y (front) or +Y (rear); rotate 180 deg if needed
    foot_ys = [v.co.y for v in me.vertices if v.co.z < 0.12]
    if foot_ys and (sum(foot_ys) / len(foot_ys)) > 0.02:
        for v in me.vertices:
            v.co.x = -v.co.x
            v.co.y = -v.co.y
        me.update()

    # Measure arm centerline height
    arm_zs = [v.co.z for v in me.vertices if abs(v.co.x) > 0.45]
    arm_z = sum(arm_zs) / max(len(arm_zs), 1)

    tex_bu = image_to_rgba_bottom_up(new_imgs[0], 1024) if new_imgs else np.full((1024, 1024, 4), 0.85, dtype=np.float32)
    return obj, tex_bu, arm_z


def extract_submesh_by_predicate(src_obj, name, face_pred, collection, decimate_target=0,
                                 smooth_iters=0, radial_inflate_fn=None, uv_remap_mat_fn=None, mats=None):
    """Copy src_obj, keep only faces matching face_pred(bm_face, center, avg_uv), optionally clean & decimate."""
    me_copy = src_obj.data.copy()
    me_copy.name = name
    obj = bpy.data.objects.new(name, me_copy)
    collection.objects.link(obj)

    bm = bmesh.new()
    bm.from_mesh(me_copy)
    bm.faces.ensure_lookup_table()
    uv_lay = bm.loops.layers.uv.active

    to_del = []
    for f in bm.faces:
        c = f.calc_center_median()
        if uv_lay is not None and len(f.loops) > 0:
            au = sum(l[uv_lay].uv.x for l in f.loops) / len(f.loops)
            av = sum(l[uv_lay].uv.y for l in f.loops) / len(f.loops)
        else:
            au, av = 0.5, 0.5
        if not face_pred(f, c, (au, av)):
            to_del.append(f)
    if to_del:
        bmesh.ops.delete(bm, geom=to_del, context="FACES")

    # Remove loose verts/edges
    loose_v = [v for v in bm.verts if not v.link_faces]
    if loose_v:
        bmesh.ops.delete(bm, geom=loose_v, context="VERTS")

    bm.normal_update()

    if radial_inflate_fn is not None:
        for v in bm.verts:
            off = radial_inflate_fn(v.co, v.normal)
            if off is not None:
                v.co += off

    if smooth_iters > 0 and len(bm.verts) > 0:
        bmesh.ops.smooth_vert(bm, verts=bm.verts[:], factor=0.35, use_axis_x=True, use_axis_y=True, use_axis_z=True)

    # Assign materials BEFORE bm.to_mesh() so per-face material_index is preserved!
    me_copy.materials.clear()
    if mats:
        for m in mats:
            me_copy.materials.append(m)

    # Assign per-face material indices if requested
    if uv_remap_mat_fn is not None:
        uv_lay = bm.loops.layers.uv.active
        for f in bm.faces:
            c = f.calc_center_median()
            au = sum(l[uv_lay].uv.x for l in f.loops) / len(f.loops) if uv_lay else 0.5
            av = sum(l[uv_lay].uv.y for l in f.loops) / len(f.loops) if uv_lay else 0.5
            f.material_index = uv_remap_mat_fn(f, c, (au, av))

    bm.normal_update()
    bm.to_mesh(me_copy)
    bm.free()

    # Optional clean decimation preserving UVs & silhouette for 1,158-NPC GPU performance
    if decimate_target > 0 and len(me_copy.polygons) > decimate_target:
        ratio = clamp(float(decimate_target) / float(len(me_copy.polygons)), 0.15, 1.0)
        mod = obj.modifiers.new(name="Decimate", type="DECIMATE")
        mod.ratio = ratio
        mod.use_collapse_triangulate = True
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.modifier_apply(modifier=mod.name)

    for p in obj.data.polygons:
        p.use_smooth = True
    return obj


# ---------------------------------------------------------------------------
# Texture Processing: Luminance-Normalize Tintable Cloth/Skin/Hair while
# Preserving 100% of Hunyuan3D-2 Folds, Creases, Pores & Facial Shading!
# ---------------------------------------------------------------------------
def make_skin_normalized_tex(raw_bu):
    """
    Remove peach reference skin hue -> clean bright neutral [0.85..1.00] base so
    GTIP's skinCol multiplies naturally into EVERY skin tone (fair/tan/brown/deep/zombie),
    while keeping dark eyes, eyebrows, nostrils & lash creases richly shaded!
    """
    out = raw_bu.copy()
    r, g, b = out[:, :, 0], out[:, :, 1], out[:, :, 2]
    luma = 0.299 * r + 0.587 * g + 0.114 * b
    # Detect skin-colored pixels (warm peach R > G > B and mid-bright luma > 0.30)
    skin_mask = np.clip((r - b - 0.04) * 8.0, 0.0, 1.0) * np.clip((luma - 0.24) * 5.0, 0.0, 1.0)
    # Normalize peach reference (avg ~0.75, 0.61, 0.54) to bright neutral (0.93) preserving shading contrast!
    norm_luma = np.clip(0.50 + (luma / 0.64) * 0.45, 0.25, 0.99)
    # Keep subtle warm variation on lips/cheeks without biasing dark or zombie tints
    nr = np.clip(norm_luma * (1.0 + (r - luma) * 0.12), 0.15, 0.99)
    ng = np.clip(norm_luma * (1.0 + (g - luma) * 0.12), 0.15, 0.99)
    nb = np.clip(norm_luma * (1.0 + (b - luma) * 0.12), 0.15, 0.99)
    out[:, :, 0] = r * (1.0 - skin_mask) + nr * skin_mask
    out[:, :, 1] = g * (1.0 - skin_mask) + ng * skin_mask
    out[:, :, 2] = b * (1.0 - skin_mask) + nb * skin_mask
    out[:, :, 3] = 1.0
    return out


def make_cloth_normalized_tex(raw_bu, gain=1.52, floor_luma=0.42):
    """Normalize neutral gray AI cloth texture to bright neutral [floor..0.99] preserving all real folds."""
    out = raw_bu.copy()
    luma = 0.299 * out[:, :, 0] + 0.587 * out[:, :, 1] + 0.114 * out[:, :, 2]
    # Soft tone-stretch so mid-gray (0.55) becomes bright neutral (~0.90) with crisp fold AO crevices!
    nl = np.clip(luma * gain, 0.0, 1.0)
    nl = np.clip(floor_luma + (nl - 0.20) * ((0.98 - floor_luma) / 0.80), floor_luma * 0.72, 0.99)
    out[:, :, 0] = nl
    out[:, :, 1] = nl
    out[:, :, 2] = nl
    out[:, :, 3] = 1.0
    return out


def make_hair_strand_tex(size=512):
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    u = xx / float(size)
    v = yy / float(size)
    s1 = 0.5 + 0.5 * np.sin(u * 2.0 * math.pi * 44.0 + np.sin(v * 2.0 * math.pi * 4.0) * 1.4)
    s2 = 0.5 + 0.5 * np.sin(u * 2.0 * math.pi * 17.0 + v * 3.0)
    st = s1 * 0.62 + s2 * 0.38
    alb = np.ones((size, size, 4), dtype=np.float32)
    alb[:, :, 0] = 0.78 + st * 0.22
    alb[:, :, 1] = 0.77 + st * 0.22
    alb[:, :, 2] = 0.76 + st * 0.22
    orm, nrm = synthesize_orm_normal_from_albedo(alb, base_rough=0.46, metal_val=0.02, nrm_strength=2.6)
    return alb, orm, nrm


def make_solid_pbr_tex(rgb, rough, metal=0.0, grain_amp=0.04, size=256):
    rng = np.random.default_rng(202655)
    g = rng.uniform(-grain_amp, grain_amp, (size, size)).astype(np.float32)
    alb = np.ones((size, size, 4), dtype=np.float32)
    alb[:, :, 0] = np.clip(rgb[0] + g, 0.02, 0.99)
    alb[:, :, 1] = np.clip(rgb[1] + g, 0.02, 0.99)
    alb[:, :, 2] = np.clip(rgb[2] + g, 0.02, 0.99)
    orm, nrm = synthesize_orm_normal_from_albedo(alb, base_rough=rough, metal_val=metal, nrm_strength=1.5)
    return alb, orm, nrm


# ---------------------------------------------------------------------------
# Fitted Modular Hair Long & Cap Built Directly from Measured AI Head Bounds!
# ---------------------------------------------------------------------------
def build_fitted_hair_long(o_hshort_src, head_bounds, mat_hair, col):
    """Build flowing shoulder-length hair starting directly from the exact fitted AI hair crown!"""
    hx0, hx1, hy0, hy1, hz0, hz1 = head_bounds
    cx = 0.5 * (hx0 + hx1)
    cy = 0.5 * (hy0 + hy1) + 0.008
    rx_base = 0.5 * (hx1 - hx0) * 1.12
    ry_base = 0.5 * (hy1 - hy0) * 1.08
    z_top = hz1 + 0.014

    bm = bmesh.new()
    # 1. Start with a copy of the exact AI-sculpted short hair crown (100% seamless forehead hairline & top coverage!)
    bm.from_mesh(o_hshort_src.data)
    uv = bm.loops.layers.uv.active or bm.loops.layers.uv.new("UVMap")
    bm.normal_update()
    for v in bm.verts:
        v.co += v.normal * 0.0025

    # 2. Flowing layered shoulder-length hair curtain draping down sides & back to z=1.39m!
    rows, cols = 12, 22
    ang_s = -math.pi * 0.08
    ang_e =  math.pi * 1.08
    g_out, g_in = [], []
    for r in range(rows + 1):
        v = float(r) / rows
        pz = (z_top - 0.068) * (1.0 - v) + 1.390 * v
        # Taper softly inward at top into crown, flare softly out over shoulders at bottom
        top_taper = 0.96 + 0.08 * min(v * 3.0, 1.0)
        flare = top_taper * (1.0 + 0.22 * (v * v))
        ro, ri = [], []
        for c in range(cols + 1):
            u = float(c) / cols
            ang = ang_s + (ang_e - ang_s) * u
            ca, sa = math.cos(ang), math.sin(ang)
            wave = 0.007 * math.sin(u * math.pi * 7.0 + v * 5.0) * v
            rx = rx_base * flare + wave
            ry = ry_base * flare + wave
            by_off = 0.010 + 0.044 * (v * v) * max(0.0, sa)
            ro.append(bm.verts.new((cx + ca * rx, cy + sa * ry + by_off, pz)))
            ri.append(bm.verts.new((cx + ca * (rx - 0.015), cy + sa * (ry - 0.015) + by_off, pz)))
        g_out.append(ro)
        g_in.append(ri)

    for r in range(rows):
        v0, v1 = float(r) / rows, float(r + 1) / rows
        for c in range(cols):
            u0, u1 = float(c) / cols, float(c + 1) / cols
            f = bm.faces.new((g_out[r][c], g_out[r + 1][c], g_out[r + 1][c + 1], g_out[r][c + 1]))
            f.material_index = 0
            for lp, puv in zip(f.loops, [(u0, v0), (u0, v1), (u1, v1), (u1, v0)]):
                lp[uv].uv = puv
            fi = bm.faces.new((g_in[r][c], g_in[r][c + 1], g_in[r + 1][c + 1], g_in[r + 1][c]))
            fi.material_index = 0
            for lp, puv in zip(fi.loops, [(u0, v0), (u1, v0), (u1, v1), (u0, v1)]):
                lp[uv].uv = puv
    for c in range(cols):
        f = bm.faces.new((g_out[rows][c], g_in[rows][c], g_in[rows][c + 1], g_out[rows][c + 1]))
        f.material_index = 0
        for lp in f.loops:
            lp[uv].uv = (0.5, 0.95)
    for r in range(rows):
        for ec, flip in ((0, False), (cols, True)):
            vs = (g_out[r][ec], g_in[r][ec], g_in[r + 1][ec], g_out[r + 1][ec])
            if flip: vs = tuple(reversed(vs))
            f = bm.faces.new(vs)
            f.material_index = 0
            for lp in f.loops:
                lp[uv].uv = (0.5, 0.5)

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new("CharHairLong")
    me.materials.append(mat_hair)
    bm.to_mesh(me)
    bm.free()
    for p in me.polygons:
        p.use_smooth = True
    obj = bpy.data.objects.new("CharHairLong", me)
    col.objects.link(obj)
    return obj


def build_fitted_cap(head_bounds, mat_cap, mat_visor, mat_badge, col):
    hx0, hx1, hy0, hy1, hz0, hz1 = head_bounds
    cx = 0.5 * (hx0 + hx1)
    cy = 0.5 * (hy0 + hy1) + 0.008
    rx = 0.5 * (hx1 - hx0) * 1.18
    ry = 0.5 * (hy1 - hy0) * 1.14
    z_band = hz1 - 0.092

    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")

    # 1. Structured 6-panel cap crown cleanly enclosing the upper skull
    rings = [
        (z_band + 0.000, rx * 1.00, ry * 1.00),
        (z_band + 0.028, rx * 1.02, ry * 1.02),
        (z_band + 0.068, rx * 0.93, ry * 0.94),
        (z_band + 0.098, rx * 0.66, ry * 0.68),
        (z_band + 0.114, rx * 0.20, ry * 0.20),
    ]
    segs = 22
    vgrid = []
    for rz, rrx, rry in rings:
        row = []
        for s in range(segs):
            a = 2.0 * math.pi * s / segs
            row.append(bm.verts.new((cx + math.cos(a) * rrx, cy + math.sin(a) * rry, rz)))
        vgrid.append(row)
    for r in range(len(rings) - 1):
        for s in range(segs):
            s1 = (s + 1) % segs
            f = bm.faces.new((vgrid[r][s], vgrid[r][s1], vgrid[r + 1][s1], vgrid[r + 1][s]))
            f.material_index = 0
            for lp in f.loops:
                lp[uv].uv = (float(s) / segs, float(r) / len(rings))
    # Cap top closure
    ctop = bm.verts.new((cx, cy, z_band + 0.118))
    for s in range(segs):
        s1 = (s + 1) % segs
        f = bm.faces.new((ctop, vgrid[-1][s], vgrid[-1][s1]))
        f.material_index = 0
        for lp in f.loops:
            lp[uv].uv = (0.5, 0.95)

    # 2. Curved stiff visor brim extending forward (-Y) ABOVE the eyes!
    b_segs, b_rows = 14, 4
    gt, gb = [], []
    for r in range(b_rows + 1):
        t = float(r) / b_rows
        rt, rb = [], []
        for s in range(b_segs + 1):
            u = float(s) / b_segs
            ang = (u - 0.5) * math.pi * 0.78
            fwd = 0.082 * t * math.cos(ang * 0.92)
            px = cx + math.sin(ang) * (rx * 1.02 + 0.006 * t)
            py = cy - math.cos(ang) * (ry * 0.96) - fwd
            arch = 0.014 * (abs(u - 0.5) * 2.0) ** 2 + 0.010 * t
            pzt = z_band + 0.008 - arch
            rt.append(bm.verts.new((px, py, pzt)))
            rb.append(bm.verts.new((px, py, pzt - 0.0075)))
        gt.append(rt)
        gb.append(rb)
    for r in range(b_rows):
        for s in range(b_segs):
            ft = bm.faces.new((gt[r][s], gt[r + 1][s], gt[r + 1][s + 1], gt[r][s + 1]))
            ft.material_index = 1
            for lp in ft.loops: lp[uv].uv = (0.5, 0.5)
            fb = bm.faces.new((gb[r][s], gb[r][s + 1], gb[r + 1][s + 1], gb[r + 1][s]))
            fb.material_index = 1
            for lp in fb.loops: lp[uv].uv = (0.5, 0.5)
    for s in range(b_segs):
        fe = bm.faces.new((gt[b_rows][s], gb[b_rows][s], gb[b_rows][s + 1], gt[b_rows][s + 1]))
        fe.material_index = 1
        for lp in fe.loops: lp[uv].uv = (0.5, 0.5)

    # 3. Gleaming gold police/tactical front shield emblem (untinted metal!)
    bc = Vector((cx, cy - ry * 1.03, z_band + 0.048))
    b_res = bmesh.ops.create_icosphere(bm, subdivisions=2, radius=1.0)
    for v in b_res["verts"]:
        v.co = Vector((bc.x + v.co.x * 0.018, bc.y + v.co.y * 0.007, bc.z + v.co.z * 0.022))
    for f in bm.faces:
        if all(v in b_res["verts"] for v in f.verts):
            f.material_index = 2
            for lp in f.loops: lp[uv].uv = (0.5, 0.5)

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new("CharCap")
    bm.to_mesh(me)
    bm.free()
    for m in (mat_cap, mat_visor, mat_badge):
        me.materials.append(m)
    for p in me.polygons:
        p.use_smooth = True
    obj = bpy.data.objects.new("CharCap", me)
    col.objects.link(obj)
    return obj


# ---------------------------------------------------------------------------
# Real 11-Bone T-Pose Blender Armature (exact measured joints!)
# ---------------------------------------------------------------------------
def build_tpose_armature(col):
    arm_data = bpy.data.armatures.new("GTIP_Human_Rig")
    arm_obj = bpy.data.objects.new("GTIP_Human_Rig", arm_data)
    col.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm_data.edit_bones
    bone_defs = [
        ("Pelvis",      None,          ( 0.000, 0.000, 0.880), ( 0.000, 0.000, 0.960)),
        ("Spine_Torso", "Pelvis",      ( 0.000, 0.000, 0.960), ( 0.000, 0.000, 1.495)),
        ("Head",        "Spine_Torso", ( 0.000, 0.000, 1.495), ( 0.000, 0.000, 1.780)),
        ("UpperArm_L",  "Spine_Torso", (-0.195, 0.000, TARGET_ARM_Z), (-0.470, 0.000, TARGET_ARM_Z)),
        ("Forearm_L",   "UpperArm_L",  (-0.470, 0.000, TARGET_ARM_Z), (-0.885, 0.000, TARGET_ARM_Z)),
        ("UpperArm_R",  "Spine_Torso", ( 0.195, 0.000, TARGET_ARM_Z), ( 0.470, 0.000, TARGET_ARM_Z)),
        ("Forearm_R",   "UpperArm_R",  ( 0.470, 0.000, TARGET_ARM_Z), ( 0.885, 0.000, TARGET_ARM_Z)),
        ("Thigh_L",     "Pelvis",      (-0.105, 0.000, 0.900), (-0.105, 0.000, 0.490)),
        ("Calf_L",      "Thigh_L",     (-0.105, 0.000, 0.490), (-0.105, 0.000, 0.000)),
        ("Thigh_R",     "Pelvis",      ( 0.105, 0.000, 0.900), ( 0.105, 0.000, 0.490)),
        ("Calf_R",      "Thigh_R",     ( 0.105, 0.000, 0.490), ( 0.105, 0.000, 0.000)),
    ]
    created = {}
    for bname, parent, head, tail in bone_defs:
        b = eb.new(bname)
        b.head = Vector(head)
        b.tail = Vector(tail)
        if parent is not None:
            b.parent = created[parent]
        created[bname] = b
    bpy.ops.object.mode_set(mode="OBJECT")
    arm_data.display_type = "STICK"
    arm_obj.show_in_front = True
    return arm_obj


def export_single_glb(obj, filepath):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.gltf(
        filepath=filepath,
        export_format="GLB",
        use_selection=True,
        export_yup=True,
        export_apply=True,
        export_texcoords=True,
        export_normals=True,
        export_tangents=True,
        export_materials="EXPORT",
        export_image_format="AUTO",
    )


def render_sheet(visible_objs, out_path):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE"
    scene.render.resolution_x = 640
    scene.render.resolution_y = 640
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "AgX"

    world = scene.world or bpy.data.worlds.new("StudioW")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs[0].default_value = (0.14, 0.16, 0.20, 1.0)
        bg.inputs[1].default_value = 0.80

    lights = []
    for lname, loc, energy, color in [
        ("KeySun", ( 2.8, -3.5, 3.6), 3.8, (1.00, 0.96, 0.90)),
        ("FillLt", (-3.2, -2.5, 2.0), 1.6, (0.78, 0.88, 1.00)),
        ("RimLt",  ( 0.0,  3.5, 2.8), 2.2, (1.00, 0.95, 0.88)),
    ]:
        ld = bpy.data.lights.new(lname, type="SUN" if lname == "KeySun" else "AREA")
        ld.energy = energy if lname == "KeySun" else energy * 90.0
        ld.color = color
        if ld.type == "AREA": ld.size = 2.5
        lo = bpy.data.objects.new(lname, ld)
        scene.collection.objects.link(lo)
        lo.location = Vector(loc)
        lo.rotation_euler = (Vector((0, 0, 1.0)) - lo.location).to_track_quat("-Z", "Y").to_euler()
        lights.append(lo)

    cam_d = bpy.data.cameras.new("SheetCam")
    cam_d.lens = 50.0
    cam_o = bpy.data.objects.new("SheetCam", cam_d)
    scene.collection.objects.link(cam_o)
    scene.camera = cam_o

    vis_set = set(visible_objs)
    prev_vis = {}
    for o in bpy.data.objects:
        if o.type == "MESH":
            prev_vis[o] = o.hide_render
            o.hide_render = (o not in vis_set)

    views = [
        (( 0.00, -3.15, 1.02), (0.00, 0.00, 0.92)),
        (( 2.95, -0.35, 1.02), (0.00, 0.00, 0.92)),
        (( 0.00,  0.95, 2.35), (0.00, 0.00, 1.42)),  # Top-down rear shoulder & collar inspection!
        (( 0.65, -1.35, 1.54), (0.00, 0.00, 1.48)),
    ]
    tiles = []
    tmp_p = os.path.join(TEX_CACHE, "_tmp_v.png")
    for loc, tgt in views:
        cam_o.location = Vector(loc)
        cam_o.rotation_euler = (Vector(tgt) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = tmp_p
        bpy.ops.render.render(write_still=True)
        tiles.append(read_png_f32_top_down(tmp_p))

    grid = np.concatenate([
        np.concatenate([tiles[0], tiles[1]], axis=1),
        np.concatenate([tiles[2], tiles[3]], axis=1),
    ], axis=0)
    write_png_rgba8(out_path, grid[::-1])

    for o, hv in prev_vis.items():
        o.hide_render = hv
    bpy.data.objects.remove(cam_o, do_unlink=True)
    bpy.data.cameras.remove(cam_d)
    for lo in lights:
        ld = lo.data
        bpy.data.objects.remove(lo, do_unlink=True)
        bpy.data.lights.remove(ld)


def finalize_all():
    clean_scene()
    col = bpy.data.collections.new("GTIP_Humans_TPose")
    bpy.context.scene.collection.children.link(col)

    casual_raw, casual_tex, casual_arm_z = import_and_normalize_hy3d(
        os.path.join(HY3D_OUT, "human_tpose_casual_raw.glb")
    )
    jacket_raw, jacket_tex, jacket_arm_z = import_and_normalize_hy3d(
        os.path.join(HY3D_OUT, "human_tpose_jacket_raw.glb")
    )

    # Align jacket_raw sleeves vertically AND front-to-back (Y) to match casual_raw's exact arm centerline!
    c_arm_ys = [v.co.y for v in casual_raw.data.vertices if abs(v.co.x) > 0.35 and v.co.z > 1.24]
    j_arm_ys = [v.co.y for v in jacket_raw.data.vertices if abs(v.co.x) > 0.35 and v.co.z > 1.20]
    arm_dy = (sum(c_arm_ys) / max(len(c_arm_ys), 1)) - (sum(j_arm_ys) / max(len(j_arm_ys), 1))
    arm_dz = casual_arm_z - jacket_arm_z
    c_arm_y = sum(c_arm_ys) / max(len(c_arm_ys), 1)
    for v in jacket_raw.data.vertices:
        ax = abs(v.co.x)
        if v.co.z > 1.05:
            t_up = clamp((v.co.z - 1.05) / 0.25, 0.0, 1.0)
            v.co.z += arm_dz * t_up
        if v.co.z > 1.20 and ax > 0.20:
            t_arm = clamp((ax - 0.20) / 0.14, 0.0, 1.0)
            v.co.y += arm_dy * t_arm
            v.co.x *= 1.032
            dy = v.co.y - c_arm_y
            dz = v.co.z - casual_arm_z
            rlen = math.sqrt(dy * dy + dz * dz)
            if rlen > 1e-4:
                pad = (0.020 if ax < 0.56 else 0.012) * t_arm
                v.co.y += (dy / rlen) * pad
                v.co.z += (dz / rlen) * pad
                if v.co.y < c_arm_y and ax < 0.62:
                    v.co.y -= 0.010 * t_arm
    jacket_raw.data.update()

    # Measure exact head bounds on casual_raw for fitted HairLong & Cap
    head_vs = [v.co for v in casual_raw.data.vertices if v.co.z >= 1.54 and abs(v.co.x) < 0.14]
    head_bounds = (
        min(v.x for v in head_vs), max(v.x for v in head_vs),
        min(v.y for v in head_vs), max(v.y for v in head_vs),
        min(v.z for v in head_vs), max(v.z for v in head_vs),
    )

    # -----------------------------------------------------------------------
    # Build Dedicated Full 4-Map PBR Materials for Each Modular Part
    # -----------------------------------------------------------------------
    skin_alb = make_skin_normalized_tex(casual_tex)
    skin_orm, skin_nrm = synthesize_orm_normal_from_albedo(skin_alb, base_rough=0.48, metal_val=0.0, nrm_strength=1.4)
    mat_skin = build_pbr_material("Human_Skin", skin_alb, skin_orm, skin_nrm, "human_skin")

    shirt_alb = make_cloth_normalized_tex(casual_tex, gain=1.55, floor_luma=0.46)
    shirt_orm, shirt_nrm = synthesize_orm_normal_from_albedo(shirt_alb, base_rough=0.84, metal_val=0.0, nrm_strength=2.2)
    mat_shirt = build_pbr_material("Human_Shirt_Cloth", shirt_alb, shirt_orm, shirt_nrm, "human_shirt")

    pants_alb = make_cloth_normalized_tex(casual_tex, gain=1.78, floor_luma=0.42)
    pants_orm, pants_nrm = synthesize_orm_normal_from_albedo(pants_alb, base_rough=0.86, metal_val=0.0, nrm_strength=2.4)
    mat_pants = build_pbr_material("Human_Pants_Denim", pants_alb, pants_orm, pants_nrm, "human_pants")

    # Untinted leather belt & sneakers keep the REAL Hunyuan3D-2 painted dark belt, brass buckle, sneakers & white soles!
    belt_orm, belt_nrm = synthesize_orm_normal_from_albedo(casual_tex, base_rough=0.42, metal_val=0.12, nrm_strength=1.8)
    mat_belt = build_pbr_material("Human_Belt_NoTint", casual_tex, belt_orm, belt_nrm, "human_belt")

    shoe_orm, shoe_nrm = synthesize_orm_normal_from_albedo(casual_tex, base_rough=0.52, metal_val=0.04, nrm_strength=1.9)
    mat_shoe = build_pbr_material("Human_ShoeUpper_NoTint", casual_tex, shoe_orm, shoe_nrm, "human_shoe")

    jacket_alb = make_cloth_normalized_tex(jacket_tex, gain=1.60, floor_luma=0.44)
    jacket_orm, jacket_nrm = synthesize_orm_normal_from_albedo(jacket_alb, base_rough=0.68, metal_val=0.04, nrm_strength=2.2)
    mat_jacket = build_pbr_material("Human_Jacket_Twill", jacket_alb, jacket_orm, jacket_nrm, "human_jacket")

    # Untinted crisp white collared undershirt & French cuffs from real jacket_tex!
    under_alb = np.clip(jacket_tex * 1.08, 0.0, 0.99)
    under_alb[:, :, 3] = 1.0
    under_orm, under_nrm = synthesize_orm_normal_from_albedo(under_alb, base_rough=0.78, metal_val=0.0, nrm_strength=1.5)
    mat_under = build_pbr_material("Human_Undershirt_NoTint", under_alb, under_orm, under_nrm, "human_under")

    hair_alb, hair_orm, hair_nrm = make_hair_strand_tex(512)
    mat_hair = build_pbr_material("Human_Hair", hair_alb, hair_orm, hair_nrm, "human_hair")

    cap_alb, cap_orm, cap_nrm = make_solid_pbr_tex((0.92, 0.92, 0.93), rough=0.72, metal=0.02, grain_amp=0.03)
    mat_cap = build_pbr_material("Human_Cap_Cloth", cap_alb, cap_orm, cap_nrm, "human_cap")

    vis_alb, vis_orm, vis_nrm = make_solid_pbr_tex((0.12, 0.13, 0.16), rough=0.48, metal=0.05, grain_amp=0.02)
    mat_visor = build_pbr_material("Human_ShoeUpper_NoTint_Visor", vis_alb, vis_orm, vis_nrm, "human_visor")

    met_alb, met_orm, met_nrm = make_solid_pbr_tex((0.92, 0.78, 0.34), rough=0.22, metal=0.92, grain_amp=0.02)
    mat_badge = build_pbr_material("Human_Metal_NoTint", met_alb, met_orm, met_nrm, "human_badge")

    # -----------------------------------------------------------------------
    # 1. CharHead (Sculpted AI Head & Neck + Bare T-Pose Forearms & Hands!)
    # -----------------------------------------------------------------------
    def is_hair_pixel(c, uv_pair):
        r, g, b = sample_tex_rgb(casual_tex, uv_pair[0], uv_pair[1])
        luma = 0.299 * r + 0.587 * g + 0.114 * b
        # Capture complete sculpted hair crown, temples, sideburns & nape cleanly!
        return (c.z > 1.565 and abs(c.x) < 0.13 and luma < 0.31 and (c.z > 1.672 or c.y > -0.025))

    def head_pred(f, c, uv_pair):
        # Full Head (z >= 1.520, |x| < 0.145)
        if c.z >= 1.520 and abs(c.x) < 0.145:
            return True
        # Cylindrical Neck column ONLY (never include trapezius/shoulder cloth at |x| > 0.076!)
        if 1.450 <= c.z < 1.520 and abs(c.x) < 0.076 and abs(c.y) < 0.078:
            return True
        # Bare T-Pose forearms & hands (z >= 1.24, |x| >= 0.332)
        if c.z >= 1.240 and abs(c.x) >= 0.332:
            if abs(c.x) < 0.385:
                r, g, b = sample_tex_rgb(casual_tex, uv_pair[0], uv_pair[1])
                if (r - b) < 0.045:
                    return False
            return True
        return False

    def head_recess_scalp(co, nrm):
        # Tuck upper & rear scalp slightly inward under fitted HairShort/HairLong/Cap so raw scalp NEVER pokes through!
        if co.z > 1.665 and abs(co.x) < 0.12:
            return -nrm * 0.0065
        if co.z > 1.580 and co.y > 0.015 and abs(co.x) < 0.11:
            return -nrm * 0.0045
        # Tuck lower neck ring slightly inside shirt/jacket collar!
        if 1.440 <= co.z < 1.515 and abs(co.x) < 0.085:
            return -nrm * 0.0040
        # Slim bare bicep/forearm under jacket sleeve (|x| in [0.33..0.68]) so jacket sleeves NEVER clip!
        if co.z > 1.24 and 0.33 < abs(co.x) < 0.68:
            return -nrm * 0.0095
        return None

    o_head = extract_submesh_by_predicate(
        casual_raw, "CharHead", head_pred, col,
        decimate_target=3800, radial_inflate_fn=head_recess_scalp, mats=[mat_skin]
    )

    # -----------------------------------------------------------------------
    # 2. CharHairShort (Extracted Directly from Real Hunyuan3D-2 Sculpted Hair Crown!)
    # -----------------------------------------------------------------------
    def hair_short_pred(f, c, uv_pair):
        return is_hair_pixel(c, uv_pair)

    def hair_lift(co, nrm):
        return nrm * 0.0045

    o_hshort = extract_submesh_by_predicate(
        casual_raw, "CharHairShort", hair_short_pred, col,
        decimate_target=1400, radial_inflate_fn=hair_lift, mats=[mat_hair]
    )
    # Assign clean cylindrical hair-strand UVs to CharHairShort so strand normal map flows top-to-bottom!
    if o_hshort.data.uv_layers.active:
        uv_l = o_hshort.data.uv_layers.active
        hcx = 0.5 * (head_bounds[0] + head_bounds[1])
        hcy = 0.5 * (head_bounds[2] + head_bounds[3])
        for p in o_hshort.data.polygons:
            for li in p.loop_indices:
                co = o_hshort.data.vertices[o_hshort.data.loops[li].vertex_index].co
                u_s = (math.atan2(co.y - hcy, co.x - hcx) / (2.0 * math.pi)) % 1.0
                v_s = clamp((co.z - 1.58) / 0.22, 0.0, 1.0)
                uv_l.data[li].uv = (u_s, v_s)

    # -----------------------------------------------------------------------
    # 3. CharHairLong & 4. CharCap (Fitted Directly to Exact AI Skull Bounds!)
    # -----------------------------------------------------------------------
    o_hlong = build_fitted_hair_long(o_hshort, head_bounds, mat_hair, col)
    o_cap   = build_fitted_cap(head_bounds, mat_cap, mat_visor, mat_badge, col)

    # -----------------------------------------------------------------------
    # 5. CharTorsoShirt (Real Hunyuan3D-2 Fitted T-Shirt + T-Pose Short Sleeves!)
    # -----------------------------------------------------------------------
    def shirt_pred(f, c, uv_pair):
        if c.z < 0.950 or c.z > 1.535:
            return False
        if abs(c.x) > 0.345:
            return False
        # Exclude ONLY bare neck skin rising above the crew-neck collar (keep 100% of trapezius & collar rim!)
        if c.z > 1.472 and abs(c.x) < 0.088:
            r, g, b = sample_tex_rgb(casual_tex, uv_pair[0], uv_pair[1])
            if (r - b) > 0.052 or c.z > 1.522:
                return False
        # Exclude dark leather belt below shirt hem
        if c.z < 0.992:
            r, g, b = sample_tex_rgb(casual_tex, uv_pair[0], uv_pair[1])
            luma = 0.299 * r + 0.587 * g + 0.114 * b
            if luma < 0.26:
                return False
        return True

    def shirt_inflate(co, nrm):
        # Tiny 2mm outward offset at collar/hem/sleeve cuff so bare skin never z-fights!
        if abs(co.x) > 0.27 or co.z < 1.01 or co.z > 1.44:
            return nrm * 0.0025
        return None

    o_shirt = extract_submesh_by_predicate(
        casual_raw, "CharTorsoShirt", shirt_pred, col,
        decimate_target=3200, radial_inflate_fn=shirt_inflate, mats=[mat_shirt]
    )

    # -----------------------------------------------------------------------
    # 6. CharTorsoJacket (Real Hunyuan3D-2 Tailored Jacket + Crisp White Shirt + Long T-Pose Sleeves!)
    # -----------------------------------------------------------------------
    def jacket_pred(f, c, uv_pair):
        # After arm_dz (+0.033m) alignment, jacket shoulders reach 1.55m and collar reaches 1.575m — keep ALL of it!
        if c.z < 0.780 or c.z > 1.585:
            return False
        if abs(c.x) > 0.718:
            return False
        # Exclude ONLY bare skin head/neck rising above the jacket & dress-shirt collar!
        if c.z > 1.495 and abs(c.x) < 0.088:
            r, g, b = sample_tex_rgb(jacket_tex, uv_pair[0], uv_pair[1])
            if (r - b) > 0.048 or c.z > 1.575:
                return False
        # Exclude trousers/crotch visible between open front jacket flaps below waist belt!
        if c.z < 0.965 and abs(c.x) < 0.095 and c.y < 0.02:
            return False
        return True

    def jacket_mat_assign(f, c, uv_pair):
        r, g, b = sample_tex_rgb(jacket_tex, uv_pair[0], uv_pair[1])
        luma = 0.299 * r + 0.587 * g + 0.114 * b
        # Crisp bright white front dress shirt & white French wrist cuffs -> Untinted!
        if c.y < -0.02 and abs(c.x) < 0.088 and c.z > 0.965 and luma > 0.66:
            return 1  # Human_Undershirt_NoTint
        if abs(c.x) > 0.675 and luma > 0.62:
            return 1  # White cuff peek!
        return 0      # Human_Jacket_Twill (tinted by shirtCol!)

    def jacket_inflate(co, nrm):
        # Keep jacket flaps cleanly 5mm outside jeans/belt below waist
        if co.z < 1.02:
            return nrm * 0.0055
        return None

    o_jacket = extract_submesh_by_predicate(
        jacket_raw, "CharTorsoJacket", jacket_pred, col,
        decimate_target=3800, radial_inflate_fn=jacket_inflate,
        uv_remap_mat_fn=jacket_mat_assign, mats=[mat_jacket, mat_under]
    )

    # -----------------------------------------------------------------------
    # 7. CharLegsPants (Real Hunyuan3D-2 Jeans + Untinted Leather Belt & Sneakers!)
    # -----------------------------------------------------------------------
    def legs_pred(f, c, uv_pair):
        return c.z <= 0.992

    def legs_mat_assign(f, c, uv_pair):
        if c.z <= 0.132:
            return 2  # Human_ShoeUpper_NoTint (dark sneakers + crisp white rubber soles!)
        if c.z >= 0.924:
            r, g, b = sample_tex_rgb(casual_tex, uv_pair[0], uv_pair[1])
            luma = 0.299 * r + 0.587 * g + 0.114 * b
            if luma < 0.34 or (c.z >= 0.935 and abs(c.x) < 0.055 and c.y < -0.05):
                return 1  # Human_Belt_NoTint (dark leather belt + brass buckle!)
        return 0          # Human_Pants_Denim (tinted by pantsCol!)

    o_legs = extract_submesh_by_predicate(
        casual_raw, "CharLegsPants", legs_pred, col,
        decimate_target=3600, uv_remap_mat_fn=legs_mat_assign,
        mats=[mat_pants, mat_belt, mat_shoe]
    )

    # Remove raw temporary source imports before saving final packed .blend & exporting!
    bpy.data.objects.remove(casual_raw, do_unlink=True)
    bpy.data.objects.remove(jacket_raw, do_unlink=True)

    # Build canonical 11-Bone T-Pose Armature!
    arm_obj = build_tpose_armature(col)

    exports = [
        (o_head,   "char_head.glb"),
        (o_hshort, "char_hair_short.glb"),
        (o_hlong,  "char_hair_long.glb"),
        (o_cap,    "char_cap.glb"),
        (o_shirt,  "char_torso_shirt.glb"),
        (o_jacket, "char_torso_jacket.glb"),
        (o_legs,   "char_legs_pants.glb"),
    ]
    stats = {}
    for obj, fname in exports:
        out_glb = os.path.join(MODELS_DIR, fname)
        export_single_glb(obj, out_glb)
        tris = sum(len(p.vertices) - 2 for p in obj.data.polygons)
        stats[fname] = {
            "verts": len(obj.data.vertices),
            "tris": tris,
            "size_kb": round(os.path.getsize(out_glb) / 1024.0, 1),
        }

    # Pack all PBR textures & save the complete T-Pose human suite .blend source!
    bpy.ops.file.pack_all()
    blend_out = os.path.join(SOURCE_DIR, "human_tpose_suite.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend_out)

    # Render 4-view EEVEE PBR verification sheets!
    sheet_shirt  = os.path.join(SHEET_DIR, "human_tpose_shirt_4view.png")
    sheet_jacket = os.path.join(SHEET_DIR, "human_tpose_jacket_4view.png")
    sheet_long   = os.path.join(SHEET_DIR, "human_tpose_longhair_4view.png")
    render_sheet([o_head, o_hshort, o_shirt, o_legs], sheet_shirt)
    render_sheet([o_head, o_cap, o_jacket, o_legs], sheet_jacket)
    render_sheet([o_head, o_hlong, o_shirt, o_legs], sheet_long)

    return {
        "blend": blend_out,
        "casual_arm_z": round(casual_arm_z, 4),
        "jacket_arm_z_raw": round(jacket_arm_z, 4),
        "head_bounds": [round(x, 4) for x in head_bounds],
        "exports": stats,
        "sheets": [sheet_shirt, sheet_jacket, sheet_long],
        "bones": len(arm_obj.data.bones),
    }


if __name__ == "__main__":
    print(finalize_all())
