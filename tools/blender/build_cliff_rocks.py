# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Blender 5.3.1 Full-PBR Stratified Cliff Boulder & Coastal Talus Rock Debris for GTIP:
#   1. cliff_boulder.glb        (Angular fractured cliff-base monolith boulder w/ strata & crevices)
#   2. cliff_debris_cluster.glb (Multi-rock fallen talus scree pile: 1 hero slab + 8 angular cobbles/shards)
#
# Uses a dedicated 1024x1024 Full-PBR Stratified Coastal Granite/Sandstone Rock Atlas (Albedo, ORM, Normal),
# saves packed .blend source files under assets/models/source/, and renders 4-angle EEVEE verification sheets.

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

OUT_GLB   = os.path.join(REPO_ROOT, "assets", "models")
OUT_BLEND = os.path.join(REPO_ROOT, "assets", "models", "source")


def _ensure_rock_atlas_pngs():
    alb_p = os.path.join(TEX_CACHE, "gtip_cliff_rock_albedo_v3.png")
    orm_p = os.path.join(TEX_CACHE, "gtip_cliff_rock_orm_v3.png")
    nrm_p = os.path.join(TEX_CACHE, "gtip_cliff_rock_normal_v3.png")
    if os.path.exists(alb_p) and os.path.exists(orm_p) and os.path.exists(nrm_p):
        return alb_p, orm_p, nrm_p

    W = H = 1024
    rng = np.random.default_rng(202685)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    u, v = xx / float(W), yy / float(H)

    # Strictly periodic isotropic Fourier / multi-octave value noise (100% seamless in U & V!)
    def periodic_noise(grid_n, seed_off=0, rot_k=0):
        r2 = np.random.default_rng(202685 + seed_off)
        g = r2.normal(0.0, 1.0, (grid_n, grid_n)).astype(np.float32)
        # Integer lattice shear breaks any horizontal/vertical grid alignment while staying 100% periodic!
        uu = (u + rot_k * v) % 1.0
        vv = (v + (1 if rot_k == 2 else 0) * u) % 1.0
        fx = uu * grid_n; fy = vv * grid_n
        ix = np.floor(fx).astype(np.int32) % grid_n; ix1 = (ix + 1) % grid_n
        iy = np.floor(fy).astype(np.int32) % grid_n; iy1 = (iy + 1) % grid_n
        tx = fx - np.floor(fx); tx = tx * tx * tx * (tx * (tx * 6.0 - 15.0) + 10.0)
        ty = fy - np.floor(fy); ty = ty * ty * ty * (ty * (ty * 6.0 - 15.0) + 10.0)
        c00 = g[iy, ix]; c10 = g[iy, ix1]; c01 = g[iy1, ix]; c11 = g[iy1, ix1]
        return (c00 * (1 - tx) + c10 * tx) * (1 - ty) + (c01 * (1 - tx) + c11 * tx) * ty

    # Strictly periodic 2D Voronoi F2-F1 natural rock fracture cracks (ZERO Cartesian maze lines!)
    def periodic_voronoi_edges(cells_n, seed_off=0):
        r2 = np.random.default_rng(202685 + seed_off)
        pts_x = r2.uniform(0.12, 0.88, (cells_n, cells_n)).astype(np.float32)
        pts_y = r2.uniform(0.12, 0.88, (cells_n, cells_n)).astype(np.float32)
        fx = u * cells_n; fy = v * cells_n
        ix = np.floor(fx).astype(np.int32)
        iy = np.floor(fy).astype(np.int32)
        d1 = np.full((H, W), 10.0, dtype=np.float32)
        d2 = np.full((H, W), 10.0, dtype=np.float32)
        for oy in (-1, 0, 1):
            ny = (iy + oy) % cells_n
            for ox in (-1, 0, 1):
                nx = (ix + ox) % cells_n
                dx = (ix + ox + pts_x[ny, nx]) - fx
                dy = (iy + oy + pts_y[ny, nx]) - fy
                dist = np.sqrt(dx * dx + dy * dy)
                closer1 = dist < d1
                d2 = np.where(closer1, d1, np.minimum(d2, dist))
                d1 = np.where(closer1, dist, d1)
        return np.clip(d2 - d1, 0.0, 1.0)

    n1 = periodic_noise(6,   1, rot_k=0)
    n2 = periodic_noise(14,  2, rot_k=1)
    n3 = periodic_noise(32,  3, rot_k=2)
    n4 = periodic_noise(76,  4, rot_k=1)
    n5 = periodic_noise(160, 5, rot_k=0)
    grain = rng.normal(0.0, 1.0, (H, W)).astype(np.float32)

    # Organic stratified coastal granite & sandstone bands (100% integer-harmonic periodic!)
    strata_v = v * 2.0 * math.pi * 4.0 + n1 * 0.85 + n2 * 0.35
    strata = 0.5 + 0.28 * np.sin(strata_v) + 0.16 * np.sin(strata_v * 2.0 + 1.1)

    # Natural angular polygonal rock fissures from periodic Voronoi cell edges
    edge_macro = periodic_voronoi_edges(7,  31)
    edge_micro = periodic_voronoi_edges(18, 32)
    crack_macro = np.clip(1.0 - edge_macro / 0.085, 0.0, 1.0) ** 2.2
    crack_micro = np.clip(1.0 - edge_micro / 0.070, 0.0, 1.0) ** 2.6
    crevice_mask = np.clip(crack_macro * 0.55 + crack_micro * 0.32, 0.0, 1.0)

    # Natural weathered coastal granite / warm grey-taupe palette (NO harsh dark polka-dots!)
    fbm_rock = 0.44 * n1 + 0.28 * n2 + 0.16 * n3 + 0.08 * n4 + 0.04 * n5
    base_val = np.clip(0.42 + 0.11 * strata + 0.11 * fbm_rock + 0.018 * grain, 0.18, 0.72)
    warmth   = np.clip(0.50 + 0.22 * n1 + 0.14 * strata + 0.12 * n2, 0.0, 1.0)
    speckle  = np.clip(n5 * 0.5 + 0.5, 0.0, 1.0)  # Fine granite feldspar/mica mineral grain
    lichen   = np.clip((periodic_noise(10, 21, rot_k=1) - 0.32) * 1.8, 0.0, 1.0) * 0.18

    alb = np.zeros((H, W, 4), dtype=np.float32)
    mineral = 0.94 + 0.12 * speckle
    alb[:, :, 0] = np.clip(base_val * mineral * (0.96 + 0.12 * warmth) * (1.0 - 0.46 * crevice_mask) - lichen * 0.05, 0.10, 0.84)
    alb[:, :, 1] = np.clip(base_val * mineral * (0.94 + 0.08 * warmth) * (1.0 - 0.46 * crevice_mask) + lichen * 0.04, 0.10, 0.82)
    alb[:, :, 2] = np.clip(base_val * mineral * (0.90 - 0.02 * warmth) * (1.0 - 0.44 * crevice_mask) - lichen * 0.05, 0.09, 0.79)
    alb[:, :, 3] = 1.0

    orm = np.zeros((H, W, 4), dtype=np.float32)
    orm[:, :, 0] = np.clip(0.96 - 0.48 * crevice_mask + 0.06 * (strata - 0.5), 0.35, 1.0)  # AO
    orm[:, :, 1] = np.clip(0.84 + 0.10 * crevice_mask - 0.06 * n4, 0.72, 0.96)              # Roughness
    orm[:, :, 2] = 0.02                                                                      # Metallic
    orm[:, :, 3] = 1.0

    hgt = np.clip(0.52 + 0.14 * strata + 0.15 * fbm_rock + 0.04 * speckle - 0.26 * crevice_mask + 0.015 * grain, 0.0, 1.0)
    gx = np.roll(hgt, -1, axis=1) - np.roll(hgt, 1, axis=1)
    gy = np.roll(hgt, -1, axis=0) - np.roll(hgt, 1, axis=0)
    nx, ny, nz = -gx * 4.2, -gy * 4.2, np.ones_like(hgt)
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


def _setup_rock_material():
    alb_p, orm_p, nrm_p = _ensure_rock_atlas_pngs()
    def load_im(nm, p, cs):
        im = bpy.data.images.load(p, check_existing=False)
        im.name = nm
        im.colorspace_settings.name = cs
        im.pack()
        return im

    im_a = load_im("GTIP_Rock_Albedo", alb_p, "sRGB")
    im_o = load_im("GTIP_Rock_ORM",    orm_p, "Non-Color")
    im_n = load_im("GTIP_Rock_Normal", nrm_p, "Non-Color")

    mat = bpy.data.materials.new("PBR_CoastalCliffRock")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out  = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = 1.0
    bsdf.inputs["Metallic"].default_value = 1.0
    if "Coat Weight" in bsdf.inputs:
        bsdf.inputs["Coat Weight"].default_value = 0.02

    tc = nt.nodes.new("ShaderNodeTexCoord")
    mp = nt.nodes.new("ShaderNodeMapping")
    mp.inputs["Scale"].default_value = (0.45, 0.45, 0.45)
    nt.links.new(tc.outputs["Object"], mp.inputs["Vector"])

    ta = nt.nodes.new("ShaderNodeTexImage"); ta.image = im_a
    ta.projection = 'BOX'; ta.projection_blend = 0.30
    nt.links.new(mp.outputs["Vector"], ta.inputs["Vector"])
    nt.links.new(ta.outputs["Color"], bsdf.inputs["Base Color"])

    to = nt.nodes.new("ShaderNodeTexImage"); to.image = im_o
    to.projection = 'BOX'; to.projection_blend = 0.30
    nt.links.new(mp.outputs["Vector"], to.inputs["Vector"])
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
    tn.projection = 'BOX'; tn.projection_blend = 0.30
    nt.links.new(mp.outputs["Vector"], tn.inputs["Vector"])
    nn = nt.nodes.new("ShaderNodeNormalMap"); nn.inputs["Strength"].default_value = 0.95
    nt.links.new(tn.outputs["Color"], nn.inputs["Color"])
    nt.links.new(nn.outputs["Normal"], bsdf.inputs["Normal"])
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def _make_fractured_rock(name, center, scale_xyz, rot_xyz, seed, mat, subdiv=3, plane_cuts=7):
    """Create a realistic angular fractured coastal rock with flat cleavage faces & stratified ridges!"""
    rng = np.random.default_rng(seed)
    bm = bmesh.new()
    bmesh.ops.create_icosphere(bm, subdivisions=subdiv, radius=1.0)

    # 1. Generate cleavage fracture planes (real fallen cliff rocks have crisp planar fracture facets!)
    planes = []
    for k in range(plane_cuts):
        d = rng.normal(0.0, 1.0, 3)
        d /= max(np.linalg.norm(d), 1e-5)
        dist = float(rng.uniform(0.58, 0.88))
        planes.append((mathutils.Vector(d), dist))

    # 2. Displace vertices with multi-frequency stratified noise + planar rock cleavage clamping
    p1 = rng.uniform(0, 6.28, 3)
    p2 = rng.uniform(0, 6.28, 3)
    for v in bm.verts:
        p = v.co.copy()
        # Cleavage planes flatten angular rock faces naturally
        for nrm, dist in planes:
            proj = p.dot(nrm)
            if proj > dist:
                p -= nrm * ((proj - dist) * 0.78)
        # Geological horizontal strata ledges + organic rock lumpiness
        strata = 0.065 * math.sin(p.z * 9.5 + p.x * 2.2 + p1[0])
        lump   = 0.11 * math.sin(p.x * 3.1 + p1[1]) * math.cos(p.y * 2.9 + p1[2])
        detail = 0.045 * math.sin(p.x * 7.7 + p2[0]) * math.sin(p.y * 7.3 + p2[1]) * math.cos(p.z * 6.9 + p2[2])
        p *= (1.0 + strata + lump + detail)
        # Slightly flatten underside so rock sits firmly embedded in beach sand/soil
        if p.z < -0.35:
            p.z = -0.35 + (p.z + 0.35) * 0.42
        v.co = mathutils.Vector((p.x * scale_xyz[0], p.y * scale_xyz[1], p.z * scale_xyz[2]))

    bmesh.ops.rotate(bm, matrix=mathutils.Euler(rot_xyz, 'XYZ').to_matrix(), verts=bm.verts)
    bmesh.ops.translate(bm, vec=center, verts=bm.verts)
    bmesh.ops.triangulate(bm, faces=bm.faces[:])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)

    # Smooth continuous seam-free cylindrical/spherical UVs (with branch-cut wrap fix per face!)
    # In GTIP Vulkan, CliffBoulder & CliffDebrisCluster also use World-Space Triplanar Whiteout PBR -> 0% seams!
    uv_layer = bm.loops.layers.uv.verify()
    cx_m = sum(v.co.x for v in bm.verts) / max(len(bm.verts), 1)
    cy_m = sum(v.co.y for v in bm.verts) / max(len(bm.verts), 1)
    cz_m = sum(v.co.z for v in bm.verts) / max(len(bm.verts), 1)
    for f in bm.faces:
        f.smooth = True
        raw_us = []
        raw_vs = []
        for lp in f.loops:
            dx = lp.vert.co.x - cx_m
            dy = lp.vert.co.y - cy_m
            dz = lp.vert.co.z - cz_m
            u_c = (math.atan2(dy, dx) / (2.0 * math.pi)) + 0.5
            v_c = dz * 0.42 + 0.5
            raw_us.append(u_c)
            raw_vs.append(v_c)
        # Unwrap faces straddling the atan2 (-pi/+pi) meridian so zero triangles stretch across [0..1]!
        if max(raw_us) - min(raw_us) > 0.5:
            raw_us = [u_c + 1.0 if u_c < 0.5 else u_c for u_c in raw_us]
        for lp, u_c, v_c in zip(f.loops, raw_us, raw_vs):
            lp[uv_layer].uv = (u_c * 2.0, v_c)

    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.validate(clean_customdata=True)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat)
    return obj


def _export_rock_asset(asset_name, objs):
    os.makedirs(OUT_GLB, exist_ok=True)
    os.makedirs(OUT_BLEND, exist_ok=True)
    glb_path   = os.path.join(OUT_GLB, f"{asset_name}.glb")
    blend_path = os.path.join(OUT_BLEND, f"{asset_name}.blend")

    # Ground bottom neatly to Z = 0.0
    dg = bpy.context.evaluated_depsgraph_get()
    min_z = 1e9
    for o in objs:
        eo = o.evaluated_get(dg)
        me = eo.to_mesh()
        for v in me.vertices:
            wp = eo.matrix_world @ v.co
            if wp.z < min_z:
                min_z = wp.z
        eo.to_mesh_clear()
    for o in objs:
        o.location.z -= min_z
    bpy.context.view_layer.update()

    bpy.ops.object.select_all(action='DESELECT')
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]

    min_pt = [1e9, 1e9, 1e9]; max_pt = [-1e9, -1e9, -1e9]
    n_verts = n_polys = 0
    dg = bpy.context.evaluated_depsgraph_get()
    for o in objs:
        eo = o.evaluated_get(dg)
        me = eo.to_mesh()
        n_verts += len(me.vertices); n_polys += len(me.polygons)
        for v in me.vertices:
            wp = eo.matrix_world @ v.co
            for k in range(3):
                if wp[k] < min_pt[k]: min_pt[k] = wp[k]
                if wp[k] > max_pt[k]: max_pt[k] = wp[k]
        eo.to_mesh_clear()

    bpy.ops.export_scene.gltf(
        filepath=glb_path, export_format='GLB', use_selection=True,
        export_yup=True, export_apply=True, export_texcoords=True,
        export_normals=True, export_tangents=True, export_materials='EXPORT',
        export_image_format='AUTO', export_extras=False,
    )

    # 4-angle EEVEE studio contact sheet
    cx = 0.5 * (min_pt[0] + max_pt[0]); cy = 0.5 * (min_pt[1] + max_pt[1]); cz = 0.5 * (min_pt[2] + max_pt[2])
    ext = [max_pt[k] - min_pt[k] for k in range(3)]
    rad = max(0.5, 0.5 * math.sqrt(ext[0] ** 2 + ext[1] ** 2 + ext[2] ** 2))

    bpy.ops.mesh.primitive_plane_add(size=max(10.0, rad * 8.0), location=(cx, cy, 0.0))
    fl = bpy.context.active_object; fl.name = "Studio_Floor"
    fm = bpy.data.materials.new("Sand_Floor"); fm.use_nodes = True
    fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.48, 0.43, 0.34, 1.0)
    fm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.85
    fl.data.materials.append(fm)

    world = bpy.context.scene.world or bpy.data.worlds.new("StudioWorld")
    bpy.context.scene.world = world; world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.46, 0.54, 0.68, 1.0)
        bg.inputs["Strength"].default_value = 1.05

    def add_lt(nm, loc, en, sz, col=(1, 1, 1)):
        ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en * (rad * rad * 0.22); ld.size = sz * rad; ld.color = col
        lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (mathutils.Vector((cx, cy, cz)) - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

    add_lt("Key",  (cx + 1.8 * rad, cy - 2.1 * rad, cz + 1.6 * rad), 1700.0, 1.5, (1.0, 0.95, 0.86))
    add_lt("Fill", (cx - 2.1 * rad, cy - 1.3 * rad, cz + 1.1 * rad),  800.0, 1.9, (0.80, 0.90, 1.0))
    add_lt("Rim",  (cx - 1.2 * rad, cy + 2.3 * rad, cz + 1.4 * rad), 1200.0, 1.6, (1.0, 0.92, 0.82))

    cd = bpy.data.cameras.new("StudioCam"); cd.lens = 50.0
    co = bpy.data.objects.new("StudioCam", cd); bpy.context.collection.objects.link(co)
    bpy.context.scene.camera = co

    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    sc.render.resolution_x = 640; sc.render.resolution_y = 360
    sc.render.image_settings.file_format = 'PNG'

    d = max(rad * 2.55, max(ext) * 1.65)
    views = [
        ("front34", (cx + d * 0.64, cy - d * 0.76, cz + d * 0.28)),
        ("side",    (cx + d * 1.02, cy,            cz + d * 0.12)),
        ("rear34",  (cx - d * 0.64, cy + d * 0.76, cz + d * 0.28)),
        ("top34",   (cx + d * 0.56, cy - d * 0.56, cz + d * 0.86)),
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

    sheet_path = os.path.join(SHEET_DIR, f"{asset_name}_4view.png")
    sheet = np.zeros((720, 1280, 4), dtype=np.float32)
    sheet[0:360, 0:640] = tiles[0]; sheet[0:360, 640:1280] = tiles[1]
    sheet[360:720, 0:640] = tiles[2]; sheet[360:720, 640:1280] = tiles[3]
    sheet[359:361, :, :3] = 0.08; sheet[:, 639:641, :3] = 0.08; sheet[:, :, 3] = 1.0
    write_png_rgba8(sheet_path, sheet[::-1])

    co.location = (cx + rad * 1.6, cy - rad * 2.0, cz + rad * 0.7)
    co.rotation_euler = (target - co.location).to_track_quat('-Z', 'Y').to_euler()
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)
    return {
        "asset": asset_name, "verts": n_verts, "polys": n_polys,
        "extent": [round(e, 3) for e in ext],
        "glb_bytes": os.path.getsize(glb_path), "sheet": sheet_path,
    }


def build_cliff_boulder():
    clean_scene()
    mat = _setup_rock_material()
    # Main fractured coastal monolith boulder + 2 wedged companion rock chunks at its base!
    objs = [
        _make_fractured_rock("Boulder_Main",  ( 0.00,  0.00, 0.72), (1.35, 1.10, 0.98), (0.08, -0.12, 0.25), 101, mat, subdiv=3, plane_cuts=8),
        _make_fractured_rock("Boulder_Flank", ( 0.92, -0.52, 0.34), (0.58, 0.50, 0.44), (-0.15, 0.22, 1.10), 102, mat, subdiv=2, plane_cuts=6),
        _make_fractured_rock("Boulder_Toe",   (-0.88,  0.48, 0.26), (0.48, 0.42, 0.34), (0.20,  0.14, 2.30), 103, mat, subdiv=2, plane_cuts=6),
    ]
    return _export_rock_asset("cliff_boulder", objs)


def build_cliff_debris_cluster():
    clean_scene()
    mat = _setup_rock_material()
    # Natural cliff-base talus & fallen scree fan: 1 medium split slab + 8 varied angular rocks & cobbles!
    specs = [
        ("Debris_Hero", ( 0.00,  0.05, 0.36), (0.78, 0.62, 0.48), ( 0.14, -0.18, 0.40), 201, 2, 7),
        ("Debris_R1",   ( 0.88, -0.32, 0.24), (0.52, 0.44, 0.34), (-0.22,  0.12, 1.40), 202, 2, 6),
        ("Debris_R2",   (-0.82, -0.45, 0.22), (0.48, 0.40, 0.30), ( 0.18,  0.28, 2.15), 203, 2, 6),
        ("Debris_R3",   (-0.35,  0.86, 0.20), (0.46, 0.36, 0.28), (-0.10, -0.25, 0.90), 204, 2, 6),
        ("Debris_R4",   ( 0.62,  0.74, 0.16), (0.36, 0.32, 0.22), ( 0.30,  0.15, 3.10), 205, 2, 5),
        ("Debris_C1",   ( 1.38,  0.18, 0.13), (0.28, 0.24, 0.18), ( 0.25, -0.30, 1.85), 206, 1, 5),
        ("Debris_C2",   (-1.26,  0.24, 0.14), (0.30, 0.26, 0.19), (-0.18,  0.20, 4.20), 207, 1, 5),
        ("Debris_C3",   ( 0.15, -1.04, 0.12), (0.26, 0.22, 0.16), ( 0.12,  0.32, 5.10), 208, 1, 5),
        ("Debris_C4",   (-0.68, -1.02, 0.10), (0.22, 0.18, 0.14), (-0.28, -0.14, 2.75), 209, 1, 5),
    ]
    objs = [_make_fractured_rock(nm, pos, sc, rot, sd, mat, subdiv=sub, plane_cuts=pc)
            for (nm, pos, sc, rot, sd, sub, pc) in specs]
    return _export_rock_asset("cliff_debris_cluster", objs)


def build_all():
    return {"models": [build_cliff_boulder(), build_cliff_debris_cluster()]}


if __name__ == "__main__":
    print(build_all())
