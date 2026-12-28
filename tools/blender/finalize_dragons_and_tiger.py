# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Blender 5.3.1 Finalizer for AI-Modeled Multi-Material Dragons & Royal Bengal Tiger:
#   - Fire Dragon (dragon_fire.glb + dragon_fire_membranes.glb + source/dragon_fire.blend)
#   - Water Dragon (dragon_water.glb + dragon_water_membranes.glb + source/dragon_water.blend)
#   - Royal Bengal Tiger (animal_tiger.glb + source/animal_tiger.blend)
#
# Multi-Material Dragon PBR Pipeline:
#   1. Dragon_Skin         : Photorealistic Hunyuan3D-Paint scales + Sobel scale relief Normal + satin ORM
#   2. Dragon_Eye          : Wet-gloss reptilian slit-pupil iris (rough=0.04, fiery amber / electric cyan)
#   3. Dragon_Tooth        : Glossy curved ivory enamel fangs (rough=0.14)
#   4. Dragon_Claw         : Dark curved keratin talons (rough=0.26, metal=0.18)
#   5. Dragon_WingMembrane : Separate aligned translucent veined wing membrane mesh (alpha-blended backlit SSS!)

import bpy
import bmesh
import math
import mathutils
from mathutils.bvhtree import BVHTree
import numpy as np
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from pbr_kit import (
    REPO_ROOT, SHEET_DIR, TEX_CACHE, clamp,
    write_png_rgba8, read_png_as_f32_top_down, clean_scene
)
from finalize_photo_animals import (
    _extract_image_f32, finalize_one_animal, OUT_GLB, OUT_BLEND
)


def _load_packed_img(name, path, colorspace):
    im = bpy.data.images.load(path, check_existing=False)
    im.name = name
    im.colorspace_settings.name = colorspace
    im.pack()
    return im


def _make_pbr_mat(mat_name, alb_p, orm_p, nrm_p, alpha=1.0, transmission=0.0, emission_col=None, emission_str=0.0):
    im_a = _load_packed_img(f"{mat_name}_Alb", alb_p, "sRGB")
    im_o = _load_packed_img(f"{mat_name}_ORM", orm_p, "Non-Color")
    im_n = _load_packed_img(f"{mat_name}_Nrm", nrm_p, "Non-Color")

    mat = bpy.data.materials.new(mat_name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out  = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = 1.0
    bsdf.inputs["Metallic"].default_value  = 1.0
    if "Sheen Weight" in bsdf.inputs:
        bsdf.inputs["Sheen Weight"].default_value = 0.0
    if "Alpha" in bsdf.inputs:
        bsdf.inputs["Alpha"].default_value = alpha
    if transmission > 0.0 and "Transmission Weight" in bsdf.inputs:
        bsdf.inputs["Transmission Weight"].default_value = transmission
    if emission_col is not None and emission_str > 0.0:
        if "Emission Color" in bsdf.inputs:
            bsdf.inputs["Emission Color"].default_value = (*emission_col, 1.0)
        if "Emission Strength" in bsdf.inputs:
            bsdf.inputs["Emission Strength"].default_value = emission_str

    ta = nt.nodes.new("ShaderNodeTexImage"); ta.image = im_a
    nt.links.new(ta.outputs["Color"], bsdf.inputs["Base Color"])

    to = nt.nodes.new("ShaderNodeTexImage"); to.image = im_o
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(to.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
    nt.links.new(sep.outputs["Blue"],  bsdf.inputs["Metallic"])

    ao_tree = bpy.data.node_groups.get("glTF Material Output")
    if ao_tree is None:
        ao_tree = bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
        ao_tree.interface.new_socket(name="Occlusion", in_out='INPUT', socket_type='NodeSocketFloat')
    g_ao = nt.nodes.new("ShaderNodeGroup"); g_ao.node_tree = ao_tree
    nt.links.new(sep.outputs["Red"], g_ao.inputs["Occlusion"])

    tn = nt.nodes.new("ShaderNodeTexImage"); tn.image = im_n
    nn = nt.nodes.new("ShaderNodeNormalMap"); nn.inputs["Strength"].default_value = 1.0
    nt.links.new(tn.outputs["Color"], nn.inputs["Color"])
    nt.links.new(nn.outputs["Normal"], bsdf.inputs["Normal"])
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    if alpha < 0.99:
        mat.blend_method = 'BLEND' if hasattr(mat, 'blend_method') else mat.blend_method
        mat.use_backface_culling = False
    return mat


def _build_skin_pbr_maps(tag, alb_px, is_water=False):
    """Build crisp scaly dragon skin PBR maps from Hunyuan3D-Paint albedo."""
    h, w, _ = alb_px.shape
    lum = 0.299 * alb_px[:, :, 0] + 0.587 * alb_px[:, :, 1] + 0.114 * alb_px[:, :, 2]

    blur = np.zeros_like(lum)
    for dy in (-2, 0, 2):
        for dx in (-2, 0, 2):
            blur += np.roll(np.roll(lum, dy, axis=0), dx, axis=1)
    blur /= 9.0
    detail = lum - blur

    ao = np.clip(0.82 + detail * 1.65 + (lum - 0.30) * 0.16, 0.36, 1.0)
    if is_water:
        # Wet iridescent aquatic scales: sleek satin sheen (0.34..0.58) with subtle metallic pearl luster!
        rough = np.clip(0.46 - detail * 0.45, 0.30, 0.68)
        metal = np.clip(0.14 + np.maximum(detail, 0.0) * 0.45, 0.06, 0.32)
    else:
        # Volcanic armored fire dragon scales: leathery satin plates (0.48..0.74) with faint bronze sheen
        rough = np.clip(0.62 - detail * 0.48, 0.42, 0.80)
        metal = np.clip(0.08 + np.maximum(detail, 0.0) * 0.35, 0.02, 0.22)

    orm = np.zeros((h, w, 4), dtype=np.float32)
    orm[:, :, 0] = ao
    orm[:, :, 1] = rough
    orm[:, :, 2] = metal
    orm[:, :, 3] = 1.0

    gx = np.roll(lum, -1, axis=1) - np.roll(lum, 1, axis=1)
    gy = np.roll(lum, -1, axis=0) - np.roll(lum, 1, axis=0)
    gain = 4.6
    nx = -gx * gain
    ny = -gy * gain
    nz = np.ones_like(lum)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((h, w, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, f"{tag}_skin_alb.png")
    op = os.path.join(TEX_CACHE, f"{tag}_skin_orm.png")
    np_ = os.path.join(TEX_CACHE, f"{tag}_skin_nrm.png")
    write_png_rgba8(ap, alb_px)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    return ap, op, np_


def _build_eye_pbr_maps(tag, is_water=False):
    """Build 512x512 photorealistic reptilian slit-pupil dragon iris (wet gloss rough=0.045!)."""
    sz = 512
    yy, xx = np.mgrid[0:sz, 0:sz].astype(np.float32) / float(sz)
    u = (xx - 0.5) * 2.0
    v = (yy - 0.5) * 2.0
    r = np.sqrt(u * u + v * v)
    ang = np.arctan2(v, u)

    # Radial fibrous iris striations + subtle mottling
    fibers = 0.5 + 0.5 * np.sin(ang * 42.0 + np.sin(r * 18.0) * 1.4)
    fibers2 = 0.5 + 0.5 * np.cos(ang * 23.0 - r * 14.0)
    iris_tex = 0.65 + 0.35 * (0.6 * fibers + 0.4 * fibers2)

    # Sharp vertical reptilian slit pupil
    slit_w = 0.13 * np.clip(1.0 - (v * 1.35) ** 2, 0.0, 1.0)
    pupil = np.clip((np.abs(u) - slit_w) / 0.035, 0.0, 1.0)
    pupil = np.where(np.abs(v) > 0.72, 1.0, pupil)

    # Dark limbal outer ring
    limbal = np.clip((0.92 - r) / 0.16, 0.0, 1.0)

    alb = np.zeros((sz, sz, 4), dtype=np.float32)
    if is_water:
        # Luminous electric cyan / sapphire-aquamarine iris
        inner_c = np.array([0.55, 1.00, 1.00], dtype=np.float32)
        outer_c = np.array([0.04, 0.52, 0.88], dtype=np.float32)
    else:
        # Molten fiery amber-gold / volcanic crimson-orange iris
        inner_c = np.array([1.00, 0.88, 0.18], dtype=np.float32)
        outer_c = np.array([0.92, 0.24, 0.03], dtype=np.float32)

    t_rad = np.clip(r / 0.88, 0.0, 1.0)[:, :, None]
    iris_col = (inner_c * (1.0 - t_rad) + outer_c * t_rad) * iris_tex[:, :, None]
    iris_col *= (0.18 + 0.82 * limbal[:, :, None])
    iris_col *= (0.02 + 0.98 * pupil[:, :, None])

    alb[:, :, :3] = np.clip(iris_col, 0.0, 1.0)
    alb[:, :, 3] = 1.0

    # Ultra-gloss wet cornea (rough=0.045 -> triggers glossy eye highlight & subtle eye-glow in GTIP!)
    orm = np.zeros((sz, sz, 4), dtype=np.float32)
    orm[:, :, 0] = 0.96
    orm[:, :, 1] = 0.045
    orm[:, :, 2] = 0.02
    orm[:, :, 3] = 1.0

    # Smooth convex cornea normal
    nrm = np.zeros((sz, sz, 4), dtype=np.float32)
    nrm[:, :, 0] = 0.5
    nrm[:, :, 1] = 0.5
    nrm[:, :, 2] = 1.0
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, f"{tag}_eye_alb.png")
    op = os.path.join(TEX_CACHE, f"{tag}_eye_orm.png")
    np_ = os.path.join(TEX_CACHE, f"{tag}_eye_nrm.png")
    write_png_rgba8(ap, alb)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    return ap, op, np_


def _build_tooth_pbr_maps(tag):
    """Build 512x512 glossy curved ivory enamel fang textures (rough=0.14)."""
    sz = 512
    yy, xx = np.mgrid[0:sz, 0:sz].astype(np.float32) / float(sz)
    # yy=0 root (warm stained dentin) -> yy=1 sharp ivory enamel tip
    striation = 0.5 + 0.5 * np.sin(xx * 90.0 + np.sin(yy * 12.0) * 0.8)
    root_c = np.array([0.74, 0.64, 0.46], dtype=np.float32)
    tip_c  = np.array([0.97, 0.95, 0.88], dtype=np.float32)
    t = np.clip((yy - 0.08) / 0.72, 0.0, 1.0)[:, :, None]

    alb = np.zeros((sz, sz, 4), dtype=np.float32)
    alb[:, :, :3] = np.clip((root_c * (1.0 - t) + tip_c * t) * (0.95 + 0.05 * striation[:, :, None]), 0.0, 1.0)
    alb[:, :, 3] = 1.0

    orm = np.zeros((sz, sz, 4), dtype=np.float32)
    orm[:, :, 0] = 0.85 + 0.15 * t[:, :, 0]
    orm[:, :, 1] = 0.24 - 0.11 * t[:, :, 0]  # 0.13 glossy enamel tip, 0.24 gumline
    orm[:, :, 2] = 0.02
    orm[:, :, 3] = 1.0

    gx = np.cos(xx * 90.0) * 0.08
    nrm = np.zeros((sz, sz, 4), dtype=np.float32)
    nrm[:, :, 0] = np.clip(gx * 0.5 + 0.5, 0.0, 1.0)
    nrm[:, :, 1] = 0.5
    nrm[:, :, 2] = 1.0
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, f"{tag}_tooth_alb.png")
    op = os.path.join(TEX_CACHE, f"{tag}_tooth_orm.png")
    np_ = os.path.join(TEX_CACHE, f"{tag}_tooth_nrm.png")
    write_png_rgba8(ap, alb)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    return ap, op, np_


def _build_claw_pbr_maps(tag, is_water=False):
    """Build 512x512 dark curved keratin talon textures (rough=0.26, metal=0.16)."""
    sz = 512
    yy, xx = np.mgrid[0:sz, 0:sz].astype(np.float32) / float(sz)
    ridge = 0.5 + 0.5 * np.sin(yy * 56.0 + np.sin(xx * 14.0) * 0.6)
    groove = 0.5 + 0.5 * np.cos(xx * 44.0)

    if is_water:
        base_c = np.array([0.16, 0.22, 0.28], dtype=np.float32)
        tip_c  = np.array([0.05, 0.07, 0.10], dtype=np.float32)
    else:
        base_c = np.array([0.24, 0.18, 0.14], dtype=np.float32)
        tip_c  = np.array([0.06, 0.05, 0.05], dtype=np.float32)

    t = np.clip(yy, 0.0, 1.0)[:, :, None]
    alb = np.zeros((sz, sz, 4), dtype=np.float32)
    alb[:, :, :3] = np.clip((base_c * (1.0 - t) + tip_c * t) * (0.86 + 0.14 * ridge[:, :, None]), 0.0, 1.0)
    alb[:, :, 3] = 1.0

    orm = np.zeros((sz, sz, 4), dtype=np.float32)
    orm[:, :, 0] = 0.78 + 0.20 * groove
    orm[:, :, 1] = 0.34 - 0.14 * t[:, :, 0]  # Sharp honed tips are glossy (0.20)
    orm[:, :, 2] = 0.16
    orm[:, :, 3] = 1.0

    gx = np.sin(xx * 44.0) * 0.20
    gy = np.cos(yy * 56.0) * 0.24
    nrm = np.zeros((sz, sz, 4), dtype=np.float32)
    nrm[:, :, 0] = np.clip(gx * 0.5 + 0.5, 0.0, 1.0)
    nrm[:, :, 1] = np.clip(gy * 0.5 + 0.5, 0.0, 1.0)
    nrm[:, :, 2] = 0.96
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, f"{tag}_claw_alb.png")
    op = os.path.join(TEX_CACHE, f"{tag}_claw_orm.png")
    np_ = os.path.join(TEX_CACHE, f"{tag}_claw_nrm.png")
    write_png_rgba8(ap, alb)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    return ap, op, np_


def _build_membrane_pbr_maps(tag, alb_px, is_water=False):
    """Build 1024x1024 translucent veined dragon wing membrane PBR maps from real Hunyuan3D-Paint albedo."""
    h, w, _ = alb_px.shape
    lum = 0.299 * alb_px[:, :, 0] + 0.587 * alb_px[:, :, 1] + 0.114 * alb_px[:, :, 2]

    # Enhance translucent membrane saturation & warm/aqua subsurface tint
    mem_alb = alb_px.copy()
    if is_water:
        mem_alb[:, :, 0] = np.clip(mem_alb[:, :, 0] * 0.88 + 0.03, 0.0, 1.0)
        mem_alb[:, :, 1] = np.clip(mem_alb[:, :, 1] * 1.16 + 0.06, 0.0, 1.0)
        mem_alb[:, :, 2] = np.clip(mem_alb[:, :, 2] * 1.20 + 0.08, 0.0, 1.0)
    else:
        mem_alb[:, :, 0] = np.clip(mem_alb[:, :, 0] * 1.24 + 0.08, 0.0, 1.0)
        mem_alb[:, :, 1] = np.clip(mem_alb[:, :, 1] * 1.08 + 0.03, 0.0, 1.0)
        mem_alb[:, :, 2] = np.clip(mem_alb[:, :, 2] * 0.84, 0.0, 1.0)

    # Encode membrane thinness / translucency weight in AO + leathery vein roughness (0.38..0.58)
    blur = np.zeros_like(lum)
    for dy in (-2, 0, 2):
        for dx in (-2, 0, 2):
            blur += np.roll(np.roll(lum, dy, axis=0), dx, axis=1)
    blur /= 9.0
    vein = lum - blur

    orm = np.zeros((h, w, 4), dtype=np.float32)
    orm[:, :, 0] = np.clip(0.86 + vein * 1.8, 0.45, 1.0)
    orm[:, :, 1] = np.clip((0.40 if is_water else 0.48) - vein * 0.35, 0.28, 0.66)
    orm[:, :, 2] = 0.04
    orm[:, :, 3] = 1.0

    gx = np.roll(lum, -1, axis=1) - np.roll(lum, 1, axis=1)
    gy = np.roll(lum, -1, axis=0) - np.roll(lum, 1, axis=0)
    nx = -gx * 3.8
    ny = -gy * 3.8
    nz = np.ones_like(lum)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((h, w, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, f"{tag}_mem_alb.png")
    op = os.path.join(TEX_CACHE, f"{tag}_mem_orm.png")
    np_ = os.path.join(TEX_CACHE, f"{tag}_mem_nrm.png")
    write_png_rgba8(ap, mem_alb)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    return ap, op, np_


def _sample_px(px, uv):
    h, w, _ = px.shape
    ix = int(clamp(uv[0] % 1.0, 0.0, 0.9999) * w)
    iy = int(clamp(uv[1] % 1.0, 0.0, 0.9999) * h)
    return px[iy, ix, :3]


def _add_uv_sphere(bm, uv_layer, center, radius, mat_idx, segs=14, rings=10, look_dir=None):
    """Add a smooth UV-mapped eyeball oriented so UV center (0.5,0.5) faces look_dir."""
    verts = []
    # Build orthonormal frame where +Z_local points along look_dir
    z_ax = mathutils.Vector(look_dir).normalized() if look_dir is not None else mathutils.Vector((1.0, 0.0, 0.0))
    up_ref = mathutils.Vector((0.0, 0.0, 1.0))
    if abs(z_ax.dot(up_ref)) > 0.95:
        up_ref = mathutils.Vector((0.0, -1.0, 0.0))
    x_ax = up_ref.cross(z_ax).normalized()
    y_ax = z_ax.cross(x_ax).normalized()

    grid = []
    for r_i in range(rings + 1):
        phi = math.pi * float(r_i) / float(rings)  # 0 at front pole (+z_ax), pi at back
        sp = math.sin(phi); cp = math.cos(phi)
        row = []
        for s_i in range(segs):
            th = 2.0 * math.pi * float(s_i) / float(segs)
            lx = sp * math.cos(th)
            ly = sp * math.sin(th)
            lz = cp
            p = mathutils.Vector(center) + (x_ax * lx + y_ax * ly + z_ax * lz) * radius
            v = bm.verts.new(p)
            row.append((v, 0.5 + lx * 0.48, 0.5 + ly * 0.48))
        grid.append(row)

    for r_i in range(rings):
        for s_i in range(segs):
            s_n = (s_i + 1) % segs
            a = grid[r_i][s_i];     b = grid[r_i][s_n]
            c = grid[r_i + 1][s_n]; d = grid[r_i + 1][s_i]
            for tri in ((a, d, c), (a, c, b)):
                try:
                    f = bm.faces.new((tri[0][0], tri[1][0], tri[2][0]))
                    f.smooth = True
                    f.material_index = mat_idx
                    for lp, item in zip(f.loops, tri):
                        lp[uv_layer].uv = (item[1], item[2])
                except ValueError:
                    pass


def _add_curved_cone(bm, uv_layer, root, axis_dir, bend_dir, length, radius, mat_idx, segs=8, steps=4):
    """Add a curved tapered fang (tooth) or curved keratin talon (claw) with clean UVs (v=0 root -> v=1 tip)."""
    a = mathutils.Vector(axis_dir).normalized()
    b = mathutils.Vector(bend_dir)
    b = (b - a * b.dot(a))
    if b.length < 1e-4:
        b = mathutils.Vector((0.0, 0.0, -1.0))
        b = (b - a * b.dot(a))
    b.normalize()
    s = a.cross(b).normalized()

    rings = []
    for k in range(steps):
        t = float(k) / float(steps)
        rad = radius * ((1.0 - t) ** 0.85)
        center = mathutils.Vector(root) + a * (length * t) + b * (length * 0.24 * t * t)
        row = []
        for i in range(segs):
            ang = 2.0 * math.pi * float(i) / float(segs)
            p = center + (s * math.cos(ang) + b * math.sin(ang)) * rad
            row.append((bm.verts.new(p), float(i) / float(segs), t))
        rings.append(row)

    tip_pos = mathutils.Vector(root) + a * length + b * (length * 0.26)
    v_tip = bm.verts.new(tip_pos)

    for k in range(steps - 1):
        for i in range(segs):
            inext = (i + 1) % segs
            v0 = rings[k][i];     v1 = rings[k][inext]
            v2 = rings[k + 1][inext]; v3 = rings[k + 1][i]
            for tri in ((v0, v1, v2), (v0, v2, v3)):
                try:
                    f = bm.faces.new((tri[0][0], tri[1][0], tri[2][0]))
                    f.smooth = True
                    f.material_index = mat_idx
                    for lp, item in zip(f.loops, tri):
                        lp[uv_layer].uv = (item[1], item[2])
                except ValueError:
                    pass

    last_ring = rings[-1]
    for i in range(segs):
        inext = (i + 1) % segs
        v0 = last_ring[i]; v1 = last_ring[inext]
        try:
            f = bm.faces.new((v0[0], v1[0], v_tip))
            f.smooth = True
            f.material_index = mat_idx
            f.loops[0][uv_layer].uv = (v0[1], v0[2])
            f.loops[1][uv_layer].uv = (v1[1], v1[2])
            f.loops[2][uv_layer].uv = (0.5, 1.0)
        except ValueError:
            pass


def finalize_dragon(
    asset_name,
    mem_asset_name,
    src_glb,
    is_water=False,
    asian_lung=False,
    target_wingspan=13.8,
    yaw_override_deg=None,
    extra_yaw_deg=0.0,
    flip_180=False,
):
    clean_scene()
    os.makedirs(OUT_GLB, exist_ok=True)
    os.makedirs(OUT_BLEND, exist_ok=True)

    bpy.ops.import_scene.gltf(filepath=src_glb)
    mesh_objs = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    if not mesh_objs:
        raise RuntimeError(f"No mesh objects in {src_glb}")

    bpy.ops.object.select_all(action='DESELECT')
    for o in mesh_objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = mesh_objs[0]
    if len(mesh_objs) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

    alb_img = None
    for mat in obj.data.materials:
        if mat and mat.use_nodes:
            for nd in mat.node_tree.nodes:
                if nd.type == 'TEX_IMAGE' and nd.image is not None:
                    alb_img = nd.image
                    break
        if alb_img:
            break
    if alb_img is None:
        raise RuntimeError(f"No painted albedo texture found in {src_glb}")

    # Align axes:
    #   - Winged dragon: wingspan along X, nose-to-tail along Y (-Y = nose = GTIP +Z)
    #   - Wingless Asian Lung: longest horizontal axis is nose-to-tail along Y (-Y = nose = GTIP +Z)!
    verts_np = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
    if yaw_override_deg is not None:
        yaw_rad = math.radians(yaw_override_deg)
    else:
        xy = verts_np[:, :2] - verts_np[:, :2].mean(axis=0)
        cov = np.cov(xy.T)
        evals, evecs = np.linalg.eigh(cov)
        major = evecs[:, np.argmax(evals)]
        if asian_lung:
            # Longest axis -> Y (nose-to-tail)
            yaw_rad = math.atan2(major[0], major[1])
        else:
            # Longest axis -> X (wingspan)
            yaw_rad = -math.atan2(major[1], major[0])
    obj.data.transform(mathutils.Matrix.Rotation(yaw_rad, 4, 'Z'))

    # Auto-detect nose (-Y) vs tail (+Y): central core is taller/heavier at chest+head than tail!
    if yaw_override_deg is None:
        v2 = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
        span_x = max(v2[:, 0].max() - v2[:, 0].min(), 1e-4)
        core = v2 if asian_lung else v2[np.abs(v2[:, 0] - np.median(v2[:, 0])) < span_x * 0.16]
        if len(core) > 40:
            y_mid = 0.5 * (core[:, 1].min() + core[:, 1].max())
            neg_core = core[core[:, 1] < y_mid]
            pos_core = core[core[:, 1] >= y_mid]
            z_neg = float(np.percentile(neg_core[:, 2], 95)) if len(neg_core) > 10 else 0.0
            z_pos = float(np.percentile(pos_core[:, 2], 95)) if len(pos_core) > 10 else 0.0
            if z_pos > z_neg:
                obj.data.transform(mathutils.Matrix.Rotation(math.pi, 4, 'Z'))

    if abs(extra_yaw_deg) > 1e-4:
        obj.data.transform(mathutils.Matrix.Rotation(math.radians(extra_yaw_deg), 4, 'Z'))

    if flip_180:
        obj.data.transform(mathutils.Matrix.Rotation(math.pi, 4, 'Z'))

    # Normalize center X/Y and ground feet at Z=0, scale cleanly to majestic real-world meters!
    v3 = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
    mn = v3.min(axis=0); mx = v3.max(axis=0)
    cur_span = max(float(mx[1] - mn[1]), 1e-4) if asian_lung else max(float(mx[0] - mn[0]), 1e-4)
    scale = float(target_wingspan) / cur_span
    cx0 = 0.5 * (mn[0] + mx[0]); cy0 = 0.5 * (mn[1] + mx[1]); mz0 = mn[2]
    for v in obj.data.vertices:
        v.co.x = (v.co.x - cx0) * scale
        v.co.y = (v.co.y - cy0) * scale
        v.co.z = (v.co.z - mz0) * scale
    obj.data.update()

    # Extract photographic albedo and build all 5 distinct PBR materials!
    alb_px = _extract_image_f32(alb_img, max_dim=1024)
    skin_ap, skin_op, skin_np = _build_skin_pbr_maps(asset_name, alb_px, is_water=is_water)
    eye_ap,  eye_op,  eye_np  = _build_eye_pbr_maps(asset_name, is_water=is_water)
    tth_ap,  tth_op,  tth_np  = _build_tooth_pbr_maps(asset_name)
    clw_ap,  clw_op,  clw_np  = _build_claw_pbr_maps(asset_name, is_water=is_water)
    mem_ap,  mem_op,  mem_np  = _build_membrane_pbr_maps(asset_name, alb_px, is_water=is_water)

    mat_skin = _make_pbr_mat("Dragon_Skin",  skin_ap, skin_op, skin_np)
    mat_eye  = _make_pbr_mat(
        "Dragon_Eye", eye_ap, eye_op, eye_np,
        emission_col=(0.06, 0.72, 0.95) if is_water else (0.95, 0.42, 0.04),
        emission_str=0.45
    )
    mat_tooth = _make_pbr_mat("Dragon_Tooth", tth_ap, tth_op, tth_np)
    mat_claw  = _make_pbr_mat("Dragon_Claw",  clw_ap, clw_op, clw_np)
    mat_mem   = _make_pbr_mat(
        "Dragon_WingMembrane", mem_ap, mem_op, mem_np,
        alpha=0.64, transmission=0.42
    )
    opaque_mats = [mat_skin, mat_eye, mat_tooth, mat_claw]

    # Convert to bmesh + BVHTree for geometric thickness & anatomical surface placement
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.triangulate(bm, faces=bm.faces[:])
    uv_layer = bm.loops.layers.uv.verify()
    bm.faces.ensure_lookup_table()
    bm.verts.ensure_lookup_table()
    for f in bm.faces:
        f.smooth = True
        f.material_index = 0  # Default Dragon_Skin

    bvh = BVHTree.FromBMesh(bm)
    b_min = mathutils.Vector((min(v.co.x for v in bm.verts), min(v.co.y for v in bm.verts), min(v.co.z for v in bm.verts)))
    b_max = mathutils.Vector((max(v.co.x for v in bm.verts), max(v.co.y for v in bm.verts), max(v.co.z for v in bm.verts)))
    sx = max(b_max.x - b_min.x, 1e-4)
    sy = max(b_max.y - b_min.y, 1e-4)
    sz = max(b_max.z - b_min.z, 1e-4)

    # Locate core torso bounds (ignoring spread wings on winged dragons) for exact anatomical cuts!
    core_pts = np.array(
        [[v.co.x, v.co.y, v.co.z] for v in bm.verts if (asian_lung or abs(v.co.x) < sx * 0.14)],
        dtype=np.float64
    )
    core_ymin = float(core_pts[:, 1].min()) if len(core_pts) > 20 else b_min.y
    core_ymax = float(core_pts[:, 1].max()) if len(core_pts) > 20 else b_max.y
    core_sy   = max(core_ymax - core_ymin, 1e-4)

    # 1. Classify Translucent Membrane / Aquatic Fin faces vs Opaque Body + native Claw/Tooth classification!
    membrane_faces = set()
    wing_root_x = sx * 0.125
    head_pts = []
    paw_pts = {"FL": [], "FR": [], "BL": [], "BR": []}

    for f in bm.faces:
        c = f.calc_center_median()
        n = f.normal.normalized()
        ny_core = (c.y - core_ymin) / core_sy
        nz = (c.z - b_min.z) / sz
        u_avg = sum(lp[uv_layer].uv[0] for lp in f.loops) / len(f.loops)
        v_avg = sum(lp[uv_layer].uv[1] for lp in f.loops) / len(f.loops)
        rgb = _sample_px(alb_px, (u_avg, v_avg))
        lum = float(0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2])

        # Record head & paw points for crisp multi-material eye/tooth/claw socket geometry
        head_x_lim = sx * 0.45 if asian_lung else sx * 0.12
        paw_x_lim  = sx * 0.55 if asian_lung else sx * 0.24
        if abs(c.x) < head_x_lim and ny_core < 0.28 and nz > 0.32:
            head_pts.append((c.x, c.y, c.z))
        if abs(c.x) < paw_x_lim and nz < 0.12:
            if ny_core < 0.48:
                paw_pts["FL" if c.x < 0.0 else "FR"].append((c.x, c.y, c.z))
            elif ny_core < 0.82:
                paw_pts["BL" if c.x < 0.0 else "BR"].append((c.x, c.y, c.z))

        if asian_lung:
            # East Asian Sea Lung: extract thin translucent veined dorsal crest fins, limb flare fins & sweeping fan tail!
            # Avoid the head/whiskers/antlers (ny_core < 0.27) so antlers & face stay crisp solid opaque!
            if ny_core > 0.26 and nz > 0.20:
                hit_loc, _, _, hit_dist = bvh.ray_cast(c - n * 0.010, -n, 0.55)
                local_thick = float(hit_dist) if hit_loc is not None else 0.99
                is_pale_fin = (rgb[1] > 0.26 and rgb[2] > 0.28 and lum > 0.24)
                in_tail_fan = (ny_core > 0.78 and nz > 0.34)
                in_dorsal   = (nz > 0.56 and ny_core > 0.32 and ny_core < 0.82)
                if (local_thick < 0.18 and is_pale_fin) or (in_tail_fan and local_thick < 0.26 and is_pale_fin) or (in_dorsal and local_thick < 0.22):
                    membrane_faces.add(f)
                    continue
        else:
            # Winged Dragon: thin stretched wing membrane panels outside torso & elevated above legs!
            if abs(c.x) > wing_root_x and nz > 0.24:
                hit_loc, hit_n, hit_idx, hit_dist = bvh.ray_cast(c - n * 0.012, -n, 0.80)
                local_thick = float(hit_dist) if hit_loc is not None else 0.99
                is_thin_sheet = (local_thick < 0.30)
                if is_water:
                    is_mem_color = (rgb[1] > 0.22 and rgb[2] > 0.26 and lum > 0.20)
                else:
                    is_mem_color = (rgb[0] > 0.24 and (rgb[0] - rgb[2]) > 0.09 and lum > 0.18)

                outer_wing = abs(c.x) > sx * 0.185
                if (is_thin_sheet and is_mem_color) or (outer_wing and local_thick < 0.16) or (outer_wing and is_mem_color and local_thick < 0.42):
                    membrane_faces.add(f)
                    continue

        # Native material classification on opaque body:
        if abs(c.x) < paw_x_lim and nz < 0.048 and ny_core < 0.80:
            f.material_index = 3  # Dragon_Claw
        # Only tag tiny interior mouth teeth, NEVER pale golden chest/belly plates!
        elif abs(c.x) < (sx * 0.10 if asian_lung else sx * 0.055) and ny_core < 0.12 and (0.58 < nz < 0.78) and lum > 0.58:
            f.material_index = 2  # Dragon_Tooth

    # Smooth membrane selection (1-ring majority fill to eliminate stray 1-tri pinholes inside membrane!)
    mem_add = set()
    mem_rem = set()
    for f in bm.faces:
        nbrs = set()
        for e in f.edges:
            for lf in e.link_faces:
                if lf is not f:
                    nbrs.add(lf)
        if not nbrs:
            continue
        in_mem = sum(1 for nf in nbrs if nf in membrane_faces)
        if f not in membrane_faces and in_mem >= max(2, len(nbrs) - 1):
            c = f.calc_center_median()
            ny_c = (c.y - core_ymin) / core_sy
            if asian_lung:
                if ny_c > 0.27 and (c.z - b_min.z) / sz > 0.22:
                    mem_add.add(f)
            elif abs(c.x) > wing_root_x and (c.z - b_min.z) / sz > 0.24:
                mem_add.add(f)
        elif f in membrane_faces and in_mem == 0:
            mem_rem.add(f)
    membrane_faces |= mem_add
    membrane_faces -= mem_rem

    # 2. Seat crisp multi-material 3D Reptilian Eyes (Dragon_Eye), Ivory Fangs (Dragon_Tooth), and Keratin Claws (Dragon_Claw)
    #    using exact UPPER-SKULL & SNOUT vertex slices (ignores tall neck/chest AND wide curling whiskers!) + BVH snapping!
    head_x_bound = sx * 0.30 if asian_lung else sx * 0.13
    head_z_min_frac = 0.50 if (not asian_lung) else 0.46  # Strictly above chest/neck, right on the skull!
    head_verts = [
        (v.co.x, v.co.y, v.co.z) for v in bm.verts
        if abs(v.co.x) < head_x_bound
        and ((v.co.y - core_ymin) / core_sy) < (0.28 if asian_lung else 0.30)
        and ((v.co.z - b_min.z) / sz) > head_z_min_frac
    ]
    if len(head_verts) > 30:
        hp_all = np.array(head_verts, dtype=np.float64)
        # Filter out wide-curling thin Asian whiskers (keep compact skull/snout core within 0.85m of head median X!)
        h_med_x = float(np.median(hp_all[:, 0]))
        hp = hp_all[np.abs(hp_all[:, 0] - h_med_x) < 0.85]
        if len(hp) < 25:
            hp = hp_all
        h_ymin = float(hp[:, 1].min())
        h_ymax = float(hp[:, 1].max())
        h_len  = max(h_ymax - h_ymin, 0.6)

        # A. Eye socket slice: 30%..55% back from snout tip; recessed naturally under the armored brow ridge!
        eye_slice = hp[(hp[:, 1] >= h_ymin + h_len * 0.28) & (hp[:, 1] <= h_ymin + h_len * 0.56)]
        if len(eye_slice) < 12:
            eye_slice = hp
        skull_z_lo = float(np.percentile(eye_slice[:, 2], 14))
        skull_z_hi = float(np.percentile(eye_slice[:, 2], 66))  # Brow line right below horns/antlers!
        skull_h    = max(skull_z_hi - skull_z_lo, 0.50)
        eye_y      = float(np.median(eye_slice[:, 1]))
        eye_z      = skull_z_lo + skull_h * 0.66
        eye_cx     = float(np.median(eye_slice[:, 0]))
        eye_r      = clamp(skull_h * 0.088, 0.075, 0.115)

        band = eye_slice[np.abs(eye_slice[:, 2] - eye_z) < skull_h * 0.26]
        if len(band) < 6:
            band = eye_slice
        for side in (-1.0, 1.0):
            side_pts = band[band[:, 0] < eye_cx] if side < 0 else band[band[:, 0] >= eye_cx]
            if len(side_pts) > 0:
                best_i = int(np.argmin(side_pts[:, 0]) if side < 0 else np.argmax(side_pts[:, 0]))
                surf_p = mathutils.Vector(side_pts[best_i])
            else:
                surf_p = mathutils.Vector((eye_cx + side * 0.28, eye_y, eye_z))
            ray_o = mathutils.Vector((surf_p.x + side * 1.2, surf_p.y, surf_p.z))
            hit_loc, hit_n, _, _ = bvh.ray_cast(ray_o, mathutils.Vector((-side, 0.0, 0.0)), 2.4)
            if hit_loc is not None:
                n_out = hit_n.normalized()
                eye_pos = hit_loc - n_out * (eye_r * 0.52)
                look_v = (n_out * 0.68 + mathutils.Vector((0.0, -0.62, 0.04))).normalized()
            else:
                eye_pos = surf_p - mathutils.Vector((side * eye_r * 0.52, 0.0, 0.0))
                look_v = mathutils.Vector((side * 0.70, -0.70, 0.04)).normalized()
            _add_uv_sphere(bm, uv_layer, eye_pos, eye_r, mat_idx=1, segs=16, rings=12, look_dir=look_v)

        # B. Snout jaw slice: front 5%..34% of skull (strictly excluding curling whiskers!) -> ivory fangs inside mouth!
        snout_slice = hp[(hp[:, 1] >= h_ymin + h_len * 0.04) & (hp[:, 1] <= h_ymin + h_len * 0.34)]
        if len(snout_slice) < 10:
            snout_slice = hp[hp[:, 1] <= h_ymin + h_len * 0.42]
        sn_cx = float(np.median(snout_slice[:, 0]))
        snout_slice = snout_slice[np.abs(snout_slice[:, 0] - sn_cx) < 0.55]
        if len(snout_slice) < 6:
            snout_slice = hp[hp[:, 1] <= h_ymin + h_len * 0.40]
        sn_z_lo = float(np.percentile(snout_slice[:, 2], 14))
        sn_z_hi = float(np.percentile(snout_slice[:, 2], 74))
        sn_mid_z = 0.50 * (sn_z_lo + sn_z_hi)
        sn_h = max(sn_z_hi - sn_z_lo, 0.40)

        for side in (-1.0, 1.0):
            for fi in range(5):
                fy = h_ymin + h_len * (0.07 + fi * 0.052)
                local_band = snout_slice[np.abs(snout_slice[:, 1] - fy) < h_len * 0.08]
                if len(local_band) > 0:
                    loc_cx = float(np.median(local_band[:, 0]))
                    s_pts = local_band[local_band[:, 0] < loc_cx] if side < 0 else local_band[local_band[:, 0] >= loc_cx]
                    outer_x = float(np.percentile(s_pts[:, 0], 38 if side < 0 else 62)) if len(s_pts) > 0 else (loc_cx + side * 0.12)
                    jaw_x   = loc_cx + clamp(outer_x - loc_cx, -0.32, 0.32) * 0.58
                    jaw_z_u = float(np.percentile(local_band[:, 2], 46))
                    jaw_z_l = float(np.percentile(local_band[:, 2], 24))
                else:
                    loc_cx  = sn_cx
                    jaw_x   = sn_cx + side * (0.09 + fi * 0.018)
                    jaw_z_u = sn_mid_z + sn_h * 0.05
                    jaw_z_l = sn_mid_z - sn_h * 0.16

                fang_len = (0.15 if fi <= 1 else 0.10) * clamp(sn_h / 0.85, 0.72, 1.12)
                fang_rad = fang_len * 0.16
                _add_curved_cone(
                    bm, uv_layer,
                    mathutils.Vector((jaw_x, fy, jaw_z_u + 0.03)),
                    mathutils.Vector((-side * 0.15, 0.12, -1.0)),
                    mathutils.Vector((0.0, 1.0, 0.0)),
                    fang_len, fang_rad, mat_idx=2, segs=7, steps=3
                )
                _add_curved_cone(
                    bm, uv_layer,
                    mathutils.Vector((loc_cx + (jaw_x - loc_cx) * 0.85, fy + 0.03, jaw_z_l - 0.02)),
                    mathutils.Vector((-side * 0.10, 0.10, 1.0)),
                    mathutils.Vector((0.0, 1.0, 0.0)),
                    fang_len * 0.72, fang_rad * 0.80, mat_idx=2, segs=7, steps=3
                )

    # Dark curved keratin talons seated cleanly on all 4 dragon feet!
    for pk, pts in paw_pts.items():
        if len(pts) < 6:
            continue
        pa = np.array(pts, dtype=np.float64)
        px_c = float(np.median(pa[:, 0]))
        py_front = float(np.percentile(pa[:, 1], 12))
        pz_g = float(np.percentile(pa[:, 2], 18))
        for ti, dx_off in enumerate((-0.20, 0.0, 0.20)):
            toe_x = px_c + dx_off
            toe_y = py_front + abs(dx_off) * 0.35
            ray_o = mathutils.Vector((toe_x, toe_y - 0.85, pz_g + 0.10))
            hit_c, _, _, _ = bvh.ray_cast(ray_o, mathutils.Vector((0.0, 1.0, 0.0)), 1.5)
            root_p = hit_c if hit_c is not None else mathutils.Vector((toe_x, toe_y, pz_g + 0.08))
            _add_curved_cone(
                bm, uv_layer,
                root_p + mathutils.Vector((0.0, 0.08, 0.04)),
                mathutils.Vector((dx_off * 0.55, -1.0, -0.22)),
                mathutils.Vector((0.0, 0.0, -1.0)),
                0.34 if ti == 1 else 0.28,
                0.062 if ti == 1 else 0.052,
                mat_idx=3, segs=7, steps=4
            )

    # CRITICAL: assign unique indices to all newly added eye/tooth/claw vertices before building part meshes!
    bm.verts.index_update()
    bm.faces.index_update()

    # 3. Segment ALL faces into anatomical nodes for Dragon Tri-Mode GPU Skinning:
    #    Body_Torso, Head_Main, Tail_Main, Leg_FL, Leg_FR, Leg_BL, Leg_BR, Wing_L, Wing_R
    #    Separately into opaque_buckets (dragon_fire.glb) and mem_buckets (dragon_fire_membranes.glb)!
    opaque_buckets = {}
    mem_buckets = {}

    for f in bm.faces:
        c = f.calc_center_median()
        ny_core = (c.y - core_ymin) / core_sy
        nz = (c.z - b_min.z) / sz

        if f in membrane_faces:
            if asian_lung:
                # East Asian Sea Lung: dorsal & tail translucent fins stay on Body_Torso so Mode-8 continuous
                # coordinate-based serpentine wave moves opaque scales & translucent fins bit-identically!
                part = "Body_Torso"
            else:
                part = "Wing_L" if c.x < 0.0 else "Wing_R"
            mem_buckets.setdefault(part, []).append(f)
            continue

        if (not asian_lung) and abs(c.x) > wing_root_x and nz > 0.24:
            part = "Wing_L" if c.x < 0.0 else "Wing_R"
        elif nz < (0.34 if asian_lung else 0.30) and (asian_lung or abs(c.x) < sx * 0.26) and ny_core < 0.82:
            if ny_core < 0.48:
                part = "Leg_FL" if c.x < 0.0 else "Leg_FR"
            else:
                part = "Leg_BL" if c.x < 0.0 else "Leg_BR"
        elif ny_core < (0.28 if asian_lung else 0.26) and (asian_lung or abs(c.x) < sx * 0.16) and nz >= 0.28:
            part = "Head_Main"
        elif (not asian_lung) and ny_core > 0.68 and abs(c.x) < sx * 0.18:
            part = "Tail_Main"
        else:
            part = "Body_Torso"
        opaque_buckets.setdefault(part, []).append(f)

    # Helper to bake a bucket dict into clean Blender mesh objects
    def build_objs(buckets, prefix, materials_list):
        objs = []
        for part_name, flist in buckets.items():
            if not flist:
                continue
            nbm = bmesh.new()
            nuv = nbm.loops.layers.uv.verify()
            vmap = {}
            for f in flist:
                nverts = []
                for v in f.verts:
                    nv = vmap.get(v.index)
                    if nv is None:
                        nv = nbm.verts.new(v.co)
                        vmap[v.index] = nv
                    nverts.append(nv)
                try:
                    nf = nbm.faces.new(nverts)
                    nf.smooth = True
                    nf.material_index = min(f.material_index, len(materials_list) - 1)
                    for src_lp, dst_lp in zip(f.loops, nf.loops):
                        dst_lp[nuv].uv = src_lp[uv_layer].uv
                except ValueError:
                    pass
            bmesh.ops.recalc_face_normals(nbm, faces=nbm.faces)
            me = bpy.data.meshes.new(f"{prefix}_{part_name}")
            nbm.to_mesh(me)
            nbm.free()
            me.validate(clean_customdata=True)
            po = bpy.data.objects.new(part_name, me)
            bpy.context.collection.objects.link(po)
            for m in materials_list:
                po.data.materials.append(m)
            objs.append(po)
        return objs

    bpy.data.objects.remove(obj, do_unlink=True)
    opaque_objs = build_objs(opaque_buckets, asset_name, opaque_mats)
    # Give membrane objects distinct names so they coexist cleanly with opaque Wing_L/Wing_R in the .blend,
    # while still containing "Wing_L" / "Wing_R" for GlbLoader's Dragon rig node-name detection!
    mem_objs = []
    for part_name, flist in mem_buckets.items():
        if not flist:
            continue
        nbm = bmesh.new()
        nuv = nbm.loops.layers.uv.verify()
        vmap = {}
        for f in flist:
            nverts = []
            for v in f.verts:
                nv = vmap.get(v.index)
                if nv is None:
                    nv = nbm.verts.new(v.co)
                    vmap[v.index] = nv
                nverts.append(nv)
            try:
                nf = nbm.faces.new(nverts)
                nf.smooth = True
                nf.material_index = 0
                for src_lp, dst_lp in zip(f.loops, nf.loops):
                    dst_lp[nuv].uv = src_lp[uv_layer].uv
            except ValueError:
                pass
        bmesh.ops.recalc_face_normals(nbm, faces=nbm.faces)
        me = bpy.data.meshes.new(f"{mem_asset_name}_{part_name}")
        nbm.to_mesh(me)
        nbm.free()
        me.validate(clean_customdata=True)
        po = bpy.data.objects.new(f"{part_name}_Membrane", me)
        bpy.context.collection.objects.link(po)
        po.data.materials.append(mat_mem)
        mem_objs.append(po)
    bm.free()

    # Export opaque multi-material dragon (.glb)
    glb_path = os.path.join(OUT_GLB, f"{asset_name}.glb")
    bpy.ops.object.select_all(action='DESELECT')
    for o in opaque_objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = opaque_objs[0]
    bpy.ops.export_scene.gltf(
        filepath=glb_path, export_format='GLB', use_selection=True,
        export_yup=True, export_apply=True, export_texcoords=True,
        export_normals=True, export_tangents=True, export_materials='EXPORT',
        export_image_format='AUTO', export_extras=False,
    )

    # Export aligned translucent wing membranes (.glb)
    mem_glb_path = os.path.join(OUT_GLB, f"{mem_asset_name}.glb")
    if mem_objs:
        bpy.ops.object.select_all(action='DESELECT')
        for o in mem_objs:
            o.select_set(True)
        bpy.context.view_layer.objects.active = mem_objs[0]
        bpy.ops.export_scene.gltf(
            filepath=mem_glb_path, export_format='GLB', use_selection=True,
            export_yup=True, export_apply=True, export_texcoords=True,
            export_normals=True, export_tangents=True, export_materials='EXPORT',
            export_image_format='AUTO', export_extras=False,
        )

    # Render 4-angle EEVEE studio contact sheet with dramatic sun backlight showing translucent wing membranes!
    ext_v = [b_max.x - b_min.x, b_max.y - b_min.y, b_max.z - b_min.z]
    cx = 0.5 * (b_min.x + b_max.x); cy = 0.5 * (b_min.y + b_max.y); cz = 0.5 * (b_min.z + b_max.z)
    rad = max(1.0, 0.5 * math.sqrt(ext_v[0]**2 + ext_v[1]**2 + ext_v[2]**2))

    bpy.ops.mesh.primitive_plane_add(size=max(24.0, rad * 6.0), location=(cx, cy, 0.0))
    fl = bpy.context.active_object; fl.name = "Studio_Floor"
    fm = bpy.data.materials.new("StudioFloor"); fm.use_nodes = True
    fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.38, 0.40, 0.42, 1.0)
    fm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.85
    fl.data.materials.append(fm)

    world = bpy.context.scene.world or bpy.data.worlds.new("StudioWorld")
    bpy.context.scene.world = world; world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.42, 0.50, 0.62, 1.0)
        bg.inputs["Strength"].default_value = 1.05

    def add_lt(nm, loc, en, sz_l, col=(1, 1, 1)):
        ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en * (rad * rad * 0.24); ld.size = sz_l * rad; ld.color = col
        lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (mathutils.Vector((cx, cy, cz)) - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

    add_lt("Key",  (cx + 1.8 * rad, cy - 2.2 * rad, cz + 1.6 * rad), 1900.0, 1.5, (1.0, 0.96, 0.90))
    add_lt("Fill", (cx - 2.1 * rad, cy - 1.3 * rad, cz + 1.1 * rad),  900.0, 1.9, (0.82, 0.90, 1.0))
    add_lt("Rim",  (cx - 0.6 * rad, cy + 2.4 * rad, cz + 1.6 * rad), 2200.0, 1.8, (1.0, 0.92, 0.80))

    cd = bpy.data.cameras.new("StudioCam"); cd.lens = 50.0
    co = bpy.data.objects.new("StudioCam", cd); bpy.context.collection.objects.link(co)
    bpy.context.scene.camera = co

    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    if hasattr(sc.eevee, "taa_render_samples"):
        sc.eevee.taa_render_samples = 16
    sc.render.resolution_x = 640; sc.render.resolution_y = 360
    sc.render.image_settings.file_format = 'PNG'

    d = max(rad * 2.45, max(ext_v) * 1.48)
    views = [
        ("front34", (cx + d * 0.56, cy - d * 0.82, cz + d * 0.24)),
        ("side",    (cx + d * 1.02, cy,            cz + d * 0.14)),
        ("rear34",  (cx - d * 0.56, cy + d * 0.82, cz + d * 0.24)),
        ("top34",   (cx + d * 0.48, cy - d * 0.54, cz + d * 0.88)),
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

    sheet_path = os.path.join(SHEET_DIR, f"photo_{asset_name}_4view.png")
    sheet = np.zeros((720, 1280, 4), dtype=np.float32)
    sheet[0:360, 0:640] = tiles[0]; sheet[0:360, 640:1280] = tiles[1]
    sheet[360:720, 0:640] = tiles[2]; sheet[360:720, 640:1280] = tiles[3]
    sheet[359:361, :, :3] = 0.08; sheet[:, 639:641, :3] = 0.08; sheet[:, :, 3] = 1.0
    write_png_rgba8(sheet_path, sheet[::-1])

    blend_path = os.path.join(OUT_BLEND, f"{asset_name}.blend")
    co.location = (cx + rad * 1.5, cy - rad * 2.1, cz + rad * 0.65)
    co.rotation_euler = (target - co.location).to_track_quat('-Z', 'Y').to_euler()
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)

    return {
        "asset": asset_name,
        "opaque_parts": list(opaque_buckets.keys()),
        "membrane_parts": list(mem_buckets.keys()),
        "opaque_tris": sum(len(o.data.polygons) for o in opaque_objs),
        "membrane_tris": sum(len(o.data.polygons) for o in mem_objs),
        "extent": [round(e, 3) for e in ext_v],
        "glb_bytes": os.path.getsize(glb_path),
        "mem_glb_bytes": os.path.getsize(mem_glb_path) if os.path.isfile(mem_glb_path) else 0,
        "materials": [m.name for m in opaque_mats] + [mat_mem.name],
        "sheet": sheet_path,
    }


def finalize_dragons_v2(fire_extra_yaw=90.0, water_extra_yaw=0.0, fire_flip=False, water_flip=False):
    src_dir = os.path.join(REPO_ROOT, "tools", "hunyuan3d", "output", "dragons_v2")
    res = {}
    res["dragon_fire"] = finalize_dragon(
        "dragon_fire", "dragon_fire_membranes",
        os.path.join(src_dir, "dragon_fire_textured.glb"),
        is_water=False, asian_lung=False, target_wingspan=14.2,
        extra_yaw_deg=fire_extra_yaw, flip_180=fire_flip
    )
    res["dragon_water"] = finalize_dragon(
        "dragon_water", "dragon_water_membranes",
        os.path.join(src_dir, "dragon_water_textured.glb"),
        is_water=True, asian_lung=True, target_wingspan=13.5,
        extra_yaw_deg=water_extra_yaw, flip_180=water_flip
    )
    return res


def finalize_dragons_only(fire_extra_yaw=90.0, water_extra_yaw=90.0):
    src_dir = os.path.join(REPO_ROOT, "tools", "hunyuan3d", "output", "dragons_tiger")
    res = {}
    res["dragon_fire"] = finalize_dragon(
        "dragon_fire", "dragon_fire_membranes",
        os.path.join(src_dir, "dragon_fire_textured.glb"),
        is_water=False, target_wingspan=13.8, extra_yaw_deg=fire_extra_yaw
    )
    res["dragon_water"] = finalize_dragon(
        "dragon_water", "dragon_water_membranes",
        os.path.join(src_dir, "dragon_water_textured.glb"),
        is_water=True, target_wingspan=13.8, extra_yaw_deg=water_extra_yaw
    )
    return res


def finalize_all(fire_flip=False, water_flip=False, tiger_flip=False):
    src_dir = os.path.join(REPO_ROOT, "tools", "hunyuan3d", "output", "dragons_tiger")
    res = {}
    res["dragon_fire"] = finalize_dragon(
        "dragon_fire", "dragon_fire_membranes",
        os.path.join(src_dir, "dragon_fire_textured.glb"),
        is_water=False, target_wingspan=13.8, flip_180=fire_flip
    )
    res["dragon_water"] = finalize_dragon(
        "dragon_water", "dragon_water_membranes",
        os.path.join(src_dir, "dragon_water_textured.glb"),
        is_water=True, target_wingspan=13.8, flip_180=water_flip
    )
    res["animal_tiger"] = finalize_one_animal(
        "animal_tiger",
        os.path.join(src_dir, "animal_tiger_textured.glb"),
        target_size=2.65, size_axis="length",
        flip_180=tiger_flip, rig_type="quadruped",
        is_furry=True, base_rough=0.86,
        leg_cut_z=0.40, head_cut_y=0.25, tail_cut_y=0.78
    )
    return res
