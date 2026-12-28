# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Blender 5.3.1 Asset Generator: Ancient Bioluminescent Sea-Titan Kaiju Egg
#   Exports:
#     - assets/models/kaiju_egg.glb
#     - assets/models/source/kaiju_egg.blend
#     - build/validation/blender_sheets/kaiju_egg_4view.png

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
    REPO_ROOT, SHEET_DIR, TEX_CACHE,
    write_png_rgba8, read_png_as_f32_top_down, clean_scene
)

OUT_GLB   = os.path.join(REPO_ROOT, "assets", "models")
OUT_BLEND = os.path.join(REPO_ROOT, "assets", "models", "source")


def _load_packed_img(name, path, colorspace):
    im = bpy.data.images.load(path, check_existing=False)
    im.name = name
    im.colorspace_settings.name = colorspace
    im.pack()
    return im


def _make_pbr_mat(mat_name, alb_p, orm_p, nrm_p, emi_p=None, emi_str=0.0):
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

    if emi_p is not None and emi_str > 0.0 and "Emission Color" in bsdf.inputs:
        im_e = _load_packed_img(f"{mat_name}_Emi", emi_p, "sRGB")
        te = nt.nodes.new("ShaderNodeTexImage"); te.image = im_e
        nt.links.new(te.outputs["Color"], bsdf.inputs["Emission Color"])
        if "Emission Strength" in bsdf.inputs:
            bsdf.inputs["Emission Strength"].default_value = emi_str

    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def _build_egg_shell_textures():
    """Synthesize 1024x1024 armored obsidian-jade Kaiju egg shell with glowing electric-cyan veins!"""
    sz = 1024
    yy, xx = np.mgrid[0:sz, 0:sz].astype(np.float32) / float(sz)
    u = xx * 2.0 * math.pi
    v = yy * math.pi

    # Overlapping hexagonal/diamond reptilian egg scales
    sx = xx * 14.0
    sy = yy * 18.0
    row = np.floor(sy)
    sx_off = sx + (row % 2.0) * 0.5
    fx = sx_off - np.floor(sx_off) - 0.5
    fy = sy - np.floor(sy) - 0.5
    d_scale = np.sqrt(fx * fx * 1.15 + fy * fy * 0.95)
    scale_h = np.clip(1.0 - (d_scale / 0.58) ** 2.2, 0.0, 1.0)

    # Organic branching bioluminescent cyan energy veins wrapping up the egg!
    v_wave1 = np.abs(np.sin(u * 3.0 + np.sin(v * 5.0) * 1.15 + np.cos(u * 2.0 - v * 3.0) * 0.45))
    v_wave2 = np.abs(np.sin(u * 5.0 - v * 4.0 + np.sin(u * 4.0 + v * 6.0) * 0.75))
    vein1 = np.exp(-((v_wave1 * 14.0) ** 2))
    vein2 = np.exp(-((v_wave2 * 18.0) ** 2)) * 0.75
    crevice_glow = np.clip((1.0 - scale_h) * 1.35 - 0.55, 0.0, 1.0)
    vein_mask = np.clip((vein1 + vein2 * 0.85) * (0.45 + 0.85 * crevice_glow) + crevice_glow * 0.25, 0.0, 1.0)
    # Stronger glowing veins toward equatorial belly & apex, slightly weathered near base nest
    lat_env = np.clip(np.sin(v) ** 0.55 * 1.15, 0.15, 1.0)
    vein_mask = np.clip(vein_mask * lat_env, 0.0, 1.0)

    # Micro crystalline grain
    grain = 0.5 + 0.5 * np.sin(xx * 180.0 + np.sin(yy * 140.0) * 2.5) * np.cos(yy * 165.0)

    # Base deep abyssal obsidian-jade armored shell transitioning to luminous electric-cyan plasma veins!
    base_r = 0.05 + 0.08 * scale_h + 0.03 * grain
    base_g = 0.11 + 0.16 * scale_h + 0.04 * grain
    base_b = 0.14 + 0.20 * scale_h + 0.04 * grain

    glow_r = 0.12
    glow_g = 0.92
    glow_b = 1.00

    alb = np.zeros((sz, sz, 4), dtype=np.float32)
    alb[:, :, 0] = np.clip(base_r * (1.0 - vein_mask) + glow_r * vein_mask, 0.0, 1.0)
    alb[:, :, 1] = np.clip(base_g * (1.0 - vein_mask) + glow_g * vein_mask, 0.0, 1.0)
    alb[:, :, 2] = np.clip(base_b * (1.0 - vein_mask) + glow_b * vein_mask, 0.0, 1.0)
    alb[:, :, 3] = 1.0

    emi = np.zeros((sz, sz, 4), dtype=np.float32)
    emi[:, :, 0] = glow_r * (vein_mask ** 1.3)
    emi[:, :, 1] = glow_g * (vein_mask ** 1.3)
    emi[:, :, 2] = glow_b * (vein_mask ** 1.3)
    emi[:, :, 3] = 1.0

    # ORM: wet glossy chitin/jade shell scales (rough 0.24..0.52), faint iridescent metallic luster
    orm = np.zeros((sz, sz, 4), dtype=np.float32)
    orm[:, :, 0] = np.clip(0.55 + 0.45 * scale_h + 0.35 * vein_mask, 0.40, 1.0)
    orm[:, :, 1] = np.clip(0.42 - 0.18 * scale_h - 0.14 * vein_mask, 0.12, 0.65)
    orm[:, :, 2] = np.clip(0.18 + 0.22 * scale_h, 0.08, 0.45)
    orm[:, :, 3] = 1.0

    h_map = scale_h * 0.80 + grain * 0.10 - vein_mask * 0.22
    gx = np.roll(h_map, -1, axis=1) - np.roll(h_map, 1, axis=1)
    gy = np.roll(h_map, -1, axis=0) - np.roll(h_map, 1, axis=0)
    nx = -gx * 4.5; ny = -gy * 4.5; nz = np.ones_like(h_map)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((sz, sz, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, "kaiju_egg_shell_alb.png")
    op = os.path.join(TEX_CACHE, "kaiju_egg_shell_orm.png")
    np_ = os.path.join(TEX_CACHE, "kaiju_egg_shell_nrm.png")
    ep = os.path.join(TEX_CACHE, "kaiju_egg_shell_emi.png")
    write_png_rgba8(ap, alb)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    write_png_rgba8(ep, emi)
    return ap, op, np_, ep


def _build_nest_textures():
    """Synthesize 512x512 barnacle-encrusted ancient sea-stone & pirate driftwood altar nest PBR maps."""
    sz = 512
    yy, xx = np.mgrid[0:sz, 0:sz].astype(np.float32) / float(sz)
    n1 = 0.5 + 0.5 * np.sin(xx * 38.0 + np.cos(yy * 29.0) * 1.8) * np.cos(yy * 43.0)
    n2 = 0.5 + 0.5 * np.sin(xx * 95.0 - yy * 82.0)
    stone = np.clip(0.65 * n1 + 0.35 * n2, 0.0, 1.0)

    alb = np.zeros((sz, sz, 4), dtype=np.float32)
    alb[:, :, 0] = np.clip(0.20 + 0.14 * stone, 0.0, 1.0)
    alb[:, :, 1] = np.clip(0.18 + 0.13 * stone, 0.0, 1.0)
    alb[:, :, 2] = np.clip(0.15 + 0.11 * stone, 0.0, 1.0)
    alb[:, :, 3] = 1.0

    orm = np.zeros((sz, sz, 4), dtype=np.float32)
    orm[:, :, 0] = np.clip(0.62 + 0.38 * stone, 0.45, 1.0)
    orm[:, :, 1] = np.clip(0.76 - 0.16 * stone, 0.52, 0.90)
    orm[:, :, 2] = 0.04
    orm[:, :, 3] = 1.0

    gx = np.roll(stone, -1, axis=1) - np.roll(stone, 1, axis=1)
    gy = np.roll(stone, -1, axis=0) - np.roll(stone, 1, axis=0)
    nx = -gx * 3.6; ny = -gy * 3.6; nz = np.ones_like(stone)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((sz, sz, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    ap = os.path.join(TEX_CACHE, "kaiju_egg_nest_alb.png")
    op = os.path.join(TEX_CACHE, "kaiju_egg_nest_orm.png")
    np_ = os.path.join(TEX_CACHE, "kaiju_egg_nest_nrm.png")
    write_png_rgba8(ap, alb)
    write_png_rgba8(op, orm)
    write_png_rgba8(np_, nrm)
    return ap, op, np_


def build_kaiju_egg():
    clean_scene()
    os.makedirs(OUT_GLB, exist_ok=True)
    os.makedirs(OUT_BLEND, exist_ok=True)

    shell_ap, shell_op, shell_np, shell_ep = _build_egg_shell_textures()
    nest_ap,  nest_op,  nest_np            = _build_nest_textures()

    mat_shell = _make_pbr_mat("KaijuEgg_Shell", shell_ap, shell_op, shell_np, emi_p=shell_ep, emi_str=2.2)
    mat_nest  = _make_pbr_mat("KaijuEgg_Nest",  nest_ap,  nest_op,  nest_np)

    # 1. Sculpted 1.38m tall Armored Kaiju Egg with subtle organic overlapping dorsal plate ribs!
    bm = bmesh.new()
    uv = bm.loops.layers.uv.verify()
    segs = 40
    rings = 32
    grid = []
    egg_h = 1.32
    egg_z0 = 0.22  # Nestled snugly inside the ancient sea-stone & pirate coral cradle!

    for ri in range(rings + 1):
        t = float(ri) / float(rings)  # 0 bottom -> 1 pointed apex
        phi = t * math.pi
        # Classic heroic dragon/kaiju egg ovoid silhouette (broader base, gently tapering dramatic apex)
        r_base = math.sin(phi) * (0.48 * (1.0 - 0.26 * (t ** 1.35)) + 0.04 * math.sin(t * math.pi * 2.0))
        z = egg_z0 + (1.0 - math.cos(phi)) * 0.5 * egg_h
        row = []
        for si in range(segs):
            th = 2.0 * math.pi * float(si) / float(segs)
            # Subtle 7-lobe organic armored scale-rib ridges spiraling up the egg!
            rib = 1.0 + 0.042 * math.sin(th * 7.0 + t * 5.0) * (math.sin(phi) ** 1.3)
            plate = 1.0 + 0.018 * math.cos(t * 28.0 + math.sin(th * 7.0) * 0.8) * (math.sin(phi) ** 1.2)
            r = max(0.001, r_base * rib * plate)
            # Slight heroic tilt (+6 deg) so it rests organically in the pirate nest
            vx = r * math.cos(th)
            vy = r * math.sin(th)
            vz = z
            v = bm.verts.new((vx, vy, vz))
            row.append((v, float(si) / float(segs), t))
        grid.append(row)

    for ri in range(rings):
        for si in range(segs):
            sn = (si + 1) % segs
            a = grid[ri][si];     b = grid[ri][sn]
            c = grid[ri + 1][sn]; d = grid[ri + 1][si]
            u_b = 1.0 if sn == 0 else b[1]
            u_c = 1.0 if sn == 0 else c[1]
            for tri, uvs in (
                ((a[0], b[0], c[0]), ((a[1], a[2]), (u_b, b[2]), (u_c, c[2]))),
                ((a[0], c[0], d[0]), ((a[1], a[2]), (u_c, c[2]), (d[1], d[2]))),
            ):
                try:
                    f = bm.faces.new(tri)
                    f.smooth = True
                    f.material_index = 0
                    for lp, uvc in zip(f.loops, uvs):
                        lp[uv].uv = uvc
                except ValueError:
                    pass

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me_egg = bpy.data.meshes.new("KaijuEgg_ShellMesh")
    bm.to_mesh(me_egg)
    bm.free()
    obj_egg = bpy.data.objects.new("KaijuEgg_Shell", me_egg)
    bpy.context.collection.objects.link(obj_egg)
    obj_egg.data.materials.append(mat_shell)

    # 2. Ancient Barnacle-Encrusted Sea-Rock & Coral Cradle Nest holding the Kaiju Egg at Z=0
    nbm = bmesh.new()
    nuv = nbm.loops.layers.uv.verify()
    ring_n = 14
    for i in range(ring_n):
        ang = 2.0 * math.pi * float(i) / float(ring_n)
        rad_p = 0.50 + 0.08 * math.sin(i * 2.3)
        rx = math.cos(ang) * rad_p
        ry = math.sin(ang) * rad_p
        rz = 0.16 + 0.05 * math.cos(i * 1.7)
        sx = 0.24 + 0.06 * math.sin(i * 3.1)
        sy = 0.18 + 0.05 * math.cos(i * 2.7)
        sz_r = 0.20 + 0.07 * math.sin(i * 1.9)
        ret = bmesh.ops.create_icosphere(nbm, subdivisions=2, radius=1.0)
        for v in ret["verts"]:
            p = v.co
            n_bump = 1.0 + 0.18 * math.sin(p.x * 5.0 + i) * math.cos(p.y * 5.0 - p.z * 4.0)
            p = mathutils.Vector((p.x * sx * n_bump, p.y * sy * n_bump, p.z * sz_r * n_bump))
            p = mathutils.Matrix.Rotation(ang + 0.4, 3, 'Z') @ p
            v.co = p + mathutils.Vector((rx, ry, max(0.02, rz)))
    # Center stone base pad so the nest sits grounded flush on the cave floor (Z=0)
    ret_base = bmesh.ops.create_cone(
        nbm, cap_ends=True, cap_tris=True, segments=18,
        radius1=0.70, radius2=0.52, depth=0.22
    )
    for v in ret_base["verts"]:
        v.co.z += 0.11
    for f in nbm.faces:
        f.smooth = True
        f.material_index = 0
        for lp in f.loops:
            p = lp.vert.co
            lp[nuv].uv = (p.x * 0.7 + 0.5, p.y * 0.7 + 0.5)
    bmesh.ops.recalc_face_normals(nbm, faces=nbm.faces)
    me_nest = bpy.data.meshes.new("KaijuEgg_NestMesh")
    nbm.to_mesh(me_nest)
    nbm.free()
    obj_nest = bpy.data.objects.new("KaijuEgg_Nest", me_nest)
    bpy.context.collection.objects.link(obj_nest)
    obj_nest.data.materials.append(mat_nest)

    # Export multi-material GLB
    glb_path = os.path.join(OUT_GLB, "kaiju_egg.glb")
    bpy.ops.object.select_all(action='DESELECT')
    obj_egg.select_set(True)
    obj_nest.select_set(True)
    bpy.context.view_layer.objects.active = obj_egg
    bpy.ops.export_scene.gltf(
        filepath=glb_path, export_format='GLB', use_selection=True,
        export_yup=True, export_apply=True, export_texcoords=True,
        export_normals=True, export_tangents=True, export_materials='EXPORT',
        export_image_format='AUTO', export_extras=False,
    )

    # Render 4-view EEVEE studio contact sheet
    world = bpy.context.scene.world or bpy.data.worlds.new("W")
    bpy.context.scene.world = world; world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.12, 0.16, 0.22, 1.0)
        bg.inputs["Strength"].default_value = 0.85

    ctr = mathutils.Vector((0.0, 0.0, 0.78))
    for nm, loc, en, col in (
        ("Key",  (2.2, -2.5, 2.4), 95.0, (0.95, 0.98, 1.0)),
        ("Fill", (-2.4, -1.6, 1.5), 40.0, (0.55, 0.85, 1.0)),
        ("Rim",  (0.0,  2.6, 2.2), 75.0, (0.40, 0.95, 1.0)),
    ):
        ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en; ld.size = 1.6; ld.color = col
        lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (ctr - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

    cd = bpy.data.cameras.new("C"); cd.lens = 50.0
    co = bpy.data.objects.new("C", cd); bpy.context.collection.objects.link(co)
    bpy.context.scene.camera = co
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    sc.render.resolution_x = 512; sc.render.resolution_y = 512
    sc.render.image_settings.file_format = 'PNG'

    views = [
        ("f34", ( 1.85, -2.25, 1.35)),
        ("side", ( 2.65,  0.00, 0.95)),
        ("back", (-1.85,  2.25, 1.35)),
        ("top",  ( 1.25, -1.55, 2.65)),
    ]
    tiles = []
    for vn, loc in views:
        co.location = loc
        co.rotation_euler = (ctr - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
        tp = os.path.join(TEX_CACHE, f"_egg_{vn}.png")
        sc.render.filepath = tp
        bpy.ops.render.render(write_still=True)
        tiles.append(read_png_as_f32_top_down(tp))

    sheet_path = os.path.join(SHEET_DIR, "kaiju_egg_4view.png")
    sheet = np.zeros((1024, 1024, 4), dtype=np.float32)
    sheet[0:512, 0:512] = tiles[0]; sheet[0:512, 512:1024] = tiles[1]
    sheet[512:1024, 0:512] = tiles[2]; sheet[512:1024, 512:1024] = tiles[3]
    sheet[511:513, :, :3] = 0.08; sheet[:, 511:513, :3] = 0.08; sheet[:, :, 3] = 1.0
    write_png_rgba8(sheet_path, sheet[::-1])

    blend_path = os.path.join(OUT_BLEND, "kaiju_egg.blend")
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)
    for fn in os.listdir(OUT_BLEND):
        if fn.endswith(".blend1"):
            try: os.remove(os.path.join(OUT_BLEND, fn))
            except OSError: pass

    return {
        "glb": glb_path,
        "glb_bytes": os.path.getsize(glb_path),
        "tris": len(obj_egg.data.polygons) + len(obj_nest.data.polygons),
        "sheet": sheet_path,
    }
