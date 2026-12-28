# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Blender 5.3.1 Finalizer: Colossal 48m Deep-Sea Ocean Kaiju Titan
#   Exports:
#     - assets/models/kaiju_titan.glb (48.0m tall, multi-material full-PBR + anatomical Mode-9 bone parts!)
#     - assets/models/source/kaiju_titan.blend
#     - build/validation/blender_sheets/kaiju_titan_4view.png

import bpy
import bmesh
import math
import mathutils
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
from finalize_photo_animals import _extract_image_f32, OUT_GLB, OUT_BLEND
from finalize_dragons_and_tiger import _make_pbr_mat, _make_solid_pbr_mat


def _build_kaiju_pbr_maps(alb_px):
    """Build wet oceanic obsidian-teal armored scale PBR maps + glowing cyan dorsal plasma ORM."""
    h, w, _ = alb_px.shape
    r = alb_px[:, :, 0]; g = alb_px[:, :, 1]; b = alb_px[:, :, 2]
    lum = 0.299 * r + 0.587 * g + 0.114 * b

    # Enhance wet abyssal cyan bioluminescence while preserving deep dark rocky scales
    skin_alb = alb_px.copy()
    is_cyan = (b > 0.24) & (g > 0.20) & ((b - r) > 0.08)
    skin_alb[:, :, 0] = np.where(is_cyan, np.clip(r * 0.85, 0.0, 1.0), np.clip(r * 1.06, 0.0, 1.0))
    skin_alb[:, :, 1] = np.where(is_cyan, np.clip(g * 1.32 + 0.08, 0.0, 1.0), np.clip(g * 1.08, 0.0, 1.0))
    skin_alb[:, :, 2] = np.where(is_cyan, np.clip(b * 1.36 + 0.10, 0.0, 1.0), np.clip(b * 1.10, 0.0, 1.0))

    blur = np.zeros_like(lum)
    for dy in (-2, 0, 2):
        for dx in (-2, 0, 2):
            blur += np.roll(np.roll(lum, dy, axis=0), dx, axis=1)
    blur /= 9.0
    detail = lum - blur

    # Wet ocean sheen on armored scales (rough 0.34..0.62, subtle metallic 0.12..0.28)
    skin_orm = np.zeros((h, w, 4), dtype=np.float32)
    skin_orm[:, :, 0] = np.clip(0.84 + detail * 1.60 + (lum - 0.25) * 0.14, 0.38, 1.0)
    skin_orm[:, :, 1] = np.clip(0.46 - detail * 0.45 - is_cyan.astype(np.float32) * 0.22, 0.16, 0.68)
    skin_orm[:, :, 2] = np.clip(0.14 + np.maximum(detail, 0.0) * 0.35, 0.06, 0.30)
    skin_orm[:, :, 3] = 1.0

    # Glowing bioluminescent dorsal plates ORM (glossy crystalline 0.14 roughness, full AO)
    glow_orm = np.zeros((h, w, 4), dtype=np.float32)
    glow_orm[:, :, 0] = 1.00
    glow_orm[:, :, 1] = 0.14
    glow_orm[:, :, 2] = 0.10
    glow_orm[:, :, 3] = 1.0

    gx = np.roll(lum, -1, axis=1) - np.roll(lum, 1, axis=1)
    gy = np.roll(lum, -1, axis=0) - np.roll(lum, 1, axis=0)
    nx = -gx * 2.8; ny = -gy * 2.8; nz = np.ones_like(lum)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((h, w, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    s_ap = os.path.join(TEX_CACHE, "kaiju_skin_alb.png")
    s_op = os.path.join(TEX_CACHE, "kaiju_skin_orm.png")
    g_op = os.path.join(TEX_CACHE, "kaiju_glow_orm.png")
    s_np = os.path.join(TEX_CACHE, "kaiju_skin_nrm.png")
    write_png_rgba8(s_ap, skin_alb)
    write_png_rgba8(s_op, skin_orm)
    write_png_rgba8(g_op, glow_orm)
    write_png_rgba8(s_np, nrm)
    return s_ap, s_op, g_op, s_np, skin_alb


def _sample_px(px, uv):
    h, w, _ = px.shape
    ix = int(clamp(uv[0] % 1.0, 0.0, 0.9999) * w)
    iy = int(clamp(uv[1] % 1.0, 0.0, 0.9999) * h)
    return px[iy, ix, :3]


def finalize_kaiju(target_height=48.0, yaw_deg=90.0):
    clean_scene()
    os.makedirs(OUT_GLB, exist_ok=True)
    os.makedirs(OUT_BLEND, exist_ok=True)

    src_glb = os.path.join(REPO_ROOT, "tools", "hunyuan3d", "output", "kaiju", "kaiju_titan_textured.glb")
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
        raise RuntimeError(f"No albedo texture in {src_glb}")

    # Rotate +90 deg around Z so roaring jaws & chest face straight -Y (GTIP +Z forward!)
    obj.data.transform(mathutils.Matrix.Rotation(math.radians(yaw_deg), 4, 'Z'))

    # Scale to colossal 48.0m height, ground feet cleanly at Z=0, and center X/Y over the standing legs!
    vs = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
    mn = vs.min(axis=0); mx = vs.max(axis=0)
    cur_h = max(float(mx[2] - mn[2]), 1e-4)
    scale = float(target_height) / cur_h

    # Center horizontally over the bipedal stance (bottom 22% feet) so yaw turns pivot naturally on its feet!
    feet = vs[vs[:, 2] < (mn[2] + cur_h * 0.22)]
    cx0 = float(np.median(feet[:, 0])) if len(feet) > 20 else 0.5 * (mn[0] + mx[0])
    cy0 = float(np.median(feet[:, 1])) if len(feet) > 20 else 0.5 * (mn[1] + mx[1])
    mz0 = float(mn[2])
    for v in obj.data.vertices:
        v.co.x = (v.co.x - cx0) * scale
        v.co.y = (v.co.y - cy0) * scale
        v.co.z = (v.co.z - mz0) * scale
    obj.data.update()

    alb_px = _extract_image_f32(alb_img, max_dim=1024)
    s_ap, s_op, g_op, s_np, skin_alb = _build_kaiju_pbr_maps(alb_px)

    # 3 materials cleanly inside GlbLoader's 2x2 1024x1024 atlas:
    #   Slot 0: Kaiju_ArmorSkin (textured 512x512 wet dark obsidian-teal scales)
    #   Slot 1: Kaiju_DorsalGlow (textured 512x512 luminous electric-cyan crystalline spines, gills & eyes!)
    #   Slot 3 (whiteSlot): Kaiju_Claw (untextured honed dark obsidian talons)
    mat_skin = _make_pbr_mat("Kaiju_ArmorSkin", s_ap, s_op, s_np)
    mat_glow = _make_pbr_mat(
        "Kaiju_DorsalGlow", s_ap, g_op, s_np,
        emission_col=(0.04, 0.78, 1.00), emission_str=1.65
    )
    mat_claw = _make_solid_pbr_mat("Kaiju_Claw", (0.09, 0.08, 0.07), rough=0.22, metal=0.18)
    mats = [mat_skin, mat_glow, mat_claw]

    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=0.01)
    bmesh.ops.triangulate(bm, faces=bm.faces[:])
    uv_layer = bm.loops.layers.uv.verify()
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()

    v_all = np.array([[v.co.x, v.co.y, v.co.z] for v in bm.verts], dtype=np.float64)
    b_min = v_all.min(axis=0); b_max = v_all.max(axis=0)
    sx = max(float(b_max[0] - b_min[0]), 1.0)
    sy = max(float(b_max[1] - b_min[1]), 1.0)
    sz = max(float(b_max[2] - b_min[2]), 1.0)

    # Classify materials & segment into Mode-9 anatomical bone parts:
    #   Leg_BL / Leg_BR = colossal stomping legs
    #   Leg_FL / Leg_FR = muscular clawed arms
    #   Head_Main       = roaring crocodilian head & neck
    #   Tail_Main       = massive sweeping armored whip tail
    #   Body_Torso      = chest, pelvis, shoulders & dorsal plates
    buckets = {}
    glow_cnt = 0
    claw_cnt = 0
    for f in bm.faces:
        f.smooth = True
        c = f.calc_center_median()
        u_avg = sum(lp[uv_layer].uv[0] for lp in f.loops) / len(f.loops)
        v_avg = sum(lp[uv_layer].uv[1] for lp in f.loops) / len(f.loops)
        rgb = _sample_px(skin_alb, (u_avg, v_avg))
        r, g, b = float(rgb[0]), float(rgb[1]), float(rgb[2])
        lum = 0.299 * r + 0.587 * g + 0.114 * b

        # Material classification: strictly vivid cyan crystalline dorsal plates, glowing gills & eyes!
        in_dorsal_ridge = (c.y > -1.2 and abs(c.x) < 6.5 and c.z > 6.0)
        in_eye_or_gill  = (c.z > 32.0 and c.y < -1.0 and abs(c.x) < 6.2)
        is_vivid_cyan   = (b > 0.44 and g > 0.36 and (b - r) > 0.20)
        if is_vivid_cyan and (in_dorsal_ridge or in_eye_or_gill):
            f.material_index = 1  # Kaiju_DorsalGlow (glowing electric-cyan spines, gills & eyes!)
            glow_cnt += 1
        elif c.z < 1.85 and lum < 0.22 and c.y < 5.0:
            f.material_index = 2  # Kaiju_Claw (grounded talons)
            claw_cnt += 1
        else:
            f.material_index = 0  # Kaiju_ArmorSkin

        # Anatomical Mode-9 bone segmentation (matches GlbLoader's quadruped rig + Mode-9 shader!):
        nz = (c.z - b_min[2]) / sz
        if c.y > 7.8:
            part = "Tail_Main"
        elif nz < 0.36 and c.y < 7.8:
            part = "Leg_BL" if c.x < 0.0 else "Leg_BR"
        elif nz > 0.72 and c.y < 1.2 and abs(c.x) < sx * 0.32:
            part = "Head_Main"
        elif 0.38 <= nz <= 0.72 and abs(c.x) > 5.8 and c.y < 3.5:
            part = "Leg_FL" if c.x < 0.0 else "Leg_FR"
        else:
            part = "Body_Torso"
        buckets.setdefault(part, []).append(f)

    bm.verts.index_update()
    bm.faces.index_update()
    bpy.data.objects.remove(obj, do_unlink=True)

    part_objs = []
    for pname, flist in buckets.items():
        if not flist:
            continue
        nbm = bmesh.new()
        nuv = nbm.loops.layers.uv.verify()
        vmap = {}
        for f in flist:
            nvs = []
            for v in f.verts:
                nv = vmap.get(v.index)
                if nv is None:
                    nv = nbm.verts.new(v.co)
                    vmap[v.index] = nv
                nvs.append(nv)
            try:
                nf = nbm.faces.new(nvs)
                nf.smooth = True
                nf.material_index = f.material_index
                for slp, dlp in zip(f.loops, nf.loops):
                    dlp[nuv].uv = slp[uv_layer].uv
            except ValueError:
                pass
        bmesh.ops.recalc_face_normals(nbm, faces=nbm.faces)
        me = bpy.data.meshes.new(f"kaiju_{pname}")
        nbm.to_mesh(me)
        nbm.free()
        me.validate(clean_customdata=True)
        po = bpy.data.objects.new(pname, me)
        bpy.context.collection.objects.link(po)
        for m in mats:
            po.data.materials.append(m)
        part_objs.append(po)
    bm.free()

    # Export GLB
    glb_path = os.path.join(OUT_GLB, "kaiju_titan.glb")
    bpy.ops.object.select_all(action='DESELECT')
    for o in part_objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = part_objs[0]
    bpy.ops.export_scene.gltf(
        filepath=glb_path, export_format='GLB', use_selection=True,
        export_yup=True, export_apply=True, export_texcoords=True,
        export_normals=True, export_tangents=True, export_materials='EXPORT',
        export_image_format='AUTO', export_extras=False,
    )

    # Render 4-view studio sheet
    cx = 0.5 * float(b_min[0] + b_max[0])
    cy = 0.5 * float(b_min[1] + b_max[1])
    cz = 0.5 * float(b_min[2] + b_max[2])
    rad = max(10.0, 0.5 * math.sqrt(sx * sx + sy * sy + sz * sz))

    world = bpy.context.scene.world or bpy.data.worlds.new("W")
    bpy.context.scene.world = world; world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.28, 0.36, 0.46, 1.0)
        bg.inputs["Strength"].default_value = 1.05

    ctr = mathutils.Vector((cx, cy, cz))
    for nm, loc, en, col in (
        ("Key",  (cx + 1.8 * rad, cy - 2.2 * rad, cz + 1.6 * rad), 2400.0 * (rad * rad * 0.22), (1.0, 0.97, 0.94)),
        ("Fill", (cx - 2.0 * rad, cy - 1.2 * rad, cz + 1.1 * rad), 1200.0 * (rad * rad * 0.22), (0.72, 0.88, 1.0)),
        ("Rim",  (cx - 0.5 * rad, cy + 2.4 * rad, cz + 1.5 * rad), 2200.0 * (rad * rad * 0.22), (0.45, 0.95, 1.0)),
    ):
        ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en; ld.size = rad * 1.5; ld.color = col
        lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (ctr - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

    cd = bpy.data.cameras.new("C"); cd.lens = 50.0
    cd.clip_start = 0.5; cd.clip_end = 1000.0
    co = bpy.data.objects.new("C", cd); bpy.context.collection.objects.link(co)
    bpy.context.scene.camera = co
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    sc.render.resolution_x = 640; sc.render.resolution_y = 360
    sc.render.image_settings.file_format = 'PNG'

    d = rad * 2.55
    views = [
        ("f34",  (cx + d * 0.56, cy - d * 0.82, cz + d * 0.16)),
        ("side", (cx + d * 1.02, cy,            cz + d * 0.10)),
        ("r34",  (cx - d * 0.56, cy + d * 0.82, cz + d * 0.16)),
        ("top",  (cx + d * 0.48, cy - d * 0.56, cz + d * 0.84)),
    ]
    tiles = []
    for vn, loc in views:
        co.location = loc
        co.rotation_euler = (ctr - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
        tp = os.path.join(TEX_CACHE, f"_kaiju_fin_{vn}.png")
        sc.render.filepath = tp
        bpy.ops.render.render(write_still=True)
        tiles.append(read_png_as_f32_top_down(tp))

    sheet_path = os.path.join(SHEET_DIR, "kaiju_titan_4view.png")
    sheet = np.zeros((720, 1280, 4), dtype=np.float32)
    sheet[0:360, 0:640] = tiles[0]; sheet[0:360, 640:1280] = tiles[1]
    sheet[360:720, 0:640] = tiles[2]; sheet[360:720, 640:1280] = tiles[3]
    sheet[359:361, :, :3] = 0.08; sheet[:, 639:641, :3] = 0.08; sheet[:, :, 3] = 1.0
    write_png_rgba8(sheet_path, sheet[::-1])

    blend_path = os.path.join(OUT_BLEND, "kaiju_titan.blend")
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)
    for fn in os.listdir(OUT_BLEND):
        if fn.endswith(".blend1"):
            try: os.remove(os.path.join(OUT_BLEND, fn))
            except OSError: pass

    return {
        "glb": glb_path,
        "glb_bytes": os.path.getsize(glb_path),
        "parts": list(buckets.keys()),
        "tris": sum(len(o.data.polygons) for o in part_objs),
        "glow_tris": glow_cnt,
        "claw_tris": claw_cnt,
        "extent_m": [round(sx, 2), round(sy, 2), round(sz, 2)],
        "sheet": sheet_path,
    }
