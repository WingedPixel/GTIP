# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Blender 5.3.1 Finalizer for Hunyuan3D-2 Photo-Modeled Real Wildlife Assets:
#   1. Imports Hunyuan3D-2 AI-painted photographic .glb mesh
#   2. Auto-aligns longitudinal axis to GTIP forward (-Y Blender = +Z GTIP), grounds feet at Z=0,
#      and scales to true real-world physical meters
#   3. Synthesizes high-detail PBR Normal & ORM maps directly from the real photographic albedo
#      (extracting crisp hair/wrinkle micro-relief & matte fur roughness vs glossy eye highlights)
#   4. Generates real 3D groomed silhouette fur-tuft fin geometry directly on furry coats (Lion mane,
#      Grizzly bear shoulders/flanks, Dog feathered chest/tail, Cat plush coat, Squirrel bushy tail,
#      Sloth shaggy coat) sampling exact photographic vertex UVs so every 3D fur lock matches the photo!
#   5. Segments triangles into anatomical glTF nodes (Body, Head, Tail, Leg_FL/FR/BL/BR, Wing_L/R)
#      for automatic GPU skeletal animation in GlbLoader
#   6. Exports clean .glb, saves packed .blend source under assets/models/source/, and renders
#      a 4-angle EEVEE studio verification contact sheet.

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


def _extract_image_f32(img, max_dim=1024):
    w, h = img.size[0], img.size[1]
    buf = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(buf)
    px = buf.reshape((h, w, 4))  # Bottom-up (OpenGL UV convention)
    # Fast 2x2 box-filter downsample to <= 1024x1024 (matches GTIP 1024x1024 GPU texture array)
    while px.shape[0] > max_dim and px.shape[1] > max_dim and (px.shape[0] % 2 == 0) and (px.shape[1] % 2 == 0):
        px = 0.25 * (px[0::2, 0::2] + px[0::2, 1::2] + px[1::2, 0::2] + px[1::2, 1::2])
    return px


def _build_photo_pbr_maps(asset_name, alb_img, is_furry=True, base_rough=0.86, relief_gain=3.4):
    """Derive photographic Normal & ORM maps directly from Hunyuan3D-Paint real-photo albedo."""
    px = _extract_image_f32(alb_img)  # (H, W, 4), linear or sRGB in [0..1]
    h, w, _ = px.shape
    lum = 0.299 * px[:, :, 0] + 0.587 * px[:, :, 1] + 0.114 * px[:, :, 2]

    # High-pass photographic hair/wrinkle micro-detail (subtract 9x9 box blur via fast roll average)
    blur = np.zeros_like(lum)
    for dy in (-2, 0, 2):
        for dx in (-2, 0, 2):
            blur += np.roll(np.roll(lum, dy, axis=0), dx, axis=1)
    blur /= 9.0
    detail = lum - blur

    # Photographic AO: preserve micro-crevices between hair locks & hide wrinkles
    ao = np.clip(0.84 + detail * 1.45 + (lum - 0.35) * 0.14, 0.42, 1.0)

    # Roughness: matte furry coats stay >= 0.78 (so GTIP 24-shell volumetric fur triggers cleanly!),
    # while tiny ultra-dark shiny spots (eyes / wet noses) drop smoothly in roughness.
    if is_furry:
        rough = np.clip(base_rough - detail * 0.32, 0.74, 0.96)
        dark_gloss = np.clip((0.055 - lum) / 0.04, 0.0, 1.0)
        rough = rough * (1.0 - 0.72 * dark_gloss) + 0.18 * (0.72 * dark_gloss)
    else:
        rough = np.clip(base_rough - detail * 0.40, 0.42, 0.92)

    orm = np.zeros((h, w, 4), dtype=np.float32)
    orm[:, :, 0] = ao
    orm[:, :, 1] = rough
    orm[:, :, 2] = 0.0
    orm[:, :, 3] = 1.0

    # Photographic Sobel relief normal map from hair/hide luminance
    gx = np.roll(lum, -1, axis=1) - np.roll(lum, 1, axis=1)
    gy = np.roll(lum, -1, axis=0) - np.roll(lum, 1, axis=0)
    nx = -gx * relief_gain
    ny = -gy * relief_gain
    nz = np.ones_like(lum)
    inv_l = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.zeros((h, w, 4), dtype=np.float32)
    nrm[:, :, 0] = nx * inv_l * 0.5 + 0.5
    nrm[:, :, 1] = ny * inv_l * 0.5 + 0.5
    nrm[:, :, 2] = nz * inv_l * 0.5 + 0.5
    nrm[:, :, 3] = 1.0

    alb_p = os.path.join(TEX_CACHE, f"photo_{asset_name}_albedo.png")
    orm_p = os.path.join(TEX_CACHE, f"photo_{asset_name}_orm.png")
    nrm_p = os.path.join(TEX_CACHE, f"photo_{asset_name}_normal.png")
    write_png_rgba8(alb_p, px)
    write_png_rgba8(orm_p, orm)
    write_png_rgba8(nrm_p, nrm)
    return alb_p, orm_p, nrm_p


def _create_photo_material(asset_name, alb_p, orm_p, nrm_p, is_furry=True):
    def load_im(nm, p, cs):
        im = bpy.data.images.load(p, check_existing=False)
        im.name = nm
        im.colorspace_settings.name = cs
        im.pack()
        return im

    im_a = load_im(f"Photo_{asset_name}_Alb", alb_p, "sRGB")
    im_o = load_im(f"Photo_{asset_name}_ORM", orm_p, "Non-Color")
    im_n = load_im(f"Photo_{asset_name}_Nrm", nrm_p, "Non-Color")

    mat = bpy.data.materials.new(f"PBR_Photo_{asset_name}")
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
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def _add_groomed_fur_tuft_fins(bm, uv_layer, bbox_min, bbox_max, fur_spec, seed=42):
    """
    Generate real 3D groomed silhouette fur-tuft lock fins directly on furry animal surfaces!
    Each tuft is a sleek 2-triangle diamond/wedge lock extruded outward along normal + rear/downward
    groom flow, inheriting the exact photographic UV of its root face so every 3D hair lock matches
    the real photograph's coat pattern, stripes, or mane gradient!
    """
    if not fur_spec or fur_spec.get("tuft_count", 0) <= 0:
        return

    rng = np.random.default_rng(seed)
    span_x = max(bbox_max.x - bbox_min.x, 1e-4)
    span_y = max(bbox_max.y - bbox_min.y, 1e-4)
    span_z = max(bbox_max.z - bbox_min.z, 1e-4)

    base_len   = float(fur_spec.get("tuft_len", 0.08))
    base_wid   = float(fur_spec.get("tuft_width", 0.045))
    mane_boost = float(fur_spec.get("mane_boost", 1.0))
    tail_boost = float(fur_spec.get("tail_boost", 1.0))
    leg_cut_z  = float(fur_spec.get("leg_cut_z", 0.30))
    tuft_count = int(fur_spec.get("tuft_count", 420))

    # Candidate faces weighted by area & anatomical fluffiness (mane/chest/back/shoulders/tail)
    bm.faces.ensure_lookup_table()
    cand_faces = []
    cand_weights = []
    for f in bm.faces:
        if len(f.verts) < 3:
            continue
        c = f.calc_center_median()
        ny = (c.y - bbox_min.y) / span_y  # 0 = nose (-Y), 1 = tail (+Y)
        nz = (c.z - bbox_min.z) / span_z  # 0 = feet, 1 = top
        # Skip bottom paws/hooves & very front face muzzle/eyes so face stays crisp & expressive!
        if nz < leg_cut_z * 0.52:
            continue
        if ny < 0.09 and nz > 0.45:
            continue
        area = max(f.calc_area(), 1e-6)
        w = area
        if mane_boost > 1.05 and (0.10 <= ny <= 0.42 and nz >= 0.38):
            w *= (mane_boost * 2.4)
        if tail_boost > 1.05 and (ny >= 0.72):
            w *= (tail_boost * 2.6)
        cand_faces.append(f)
        cand_weights.append(w)

    if not cand_faces:
        return
    probs = np.array(cand_weights, dtype=np.float64)
    probs /= probs.sum()
    chosen_idxs = rng.choice(len(cand_faces), size=min(tuft_count, len(cand_faces) * 3), replace=True, p=probs)

    for idx in chosen_idxs:
        f = cand_faces[int(idx)]
        n = f.normal.normalized()
        if n.length < 1e-4:
            continue
        # Sample random barycentric point inside face
        r1 = float(rng.uniform(0.08, 0.92))
        r2 = float(rng.uniform(0.08, 0.92))
        if r1 + r2 > 1.0:
            r1 = 1.0 - r1; r2 = 1.0 - r2
        r0 = 1.0 - r1 - r2
        v0, v1, v2 = f.verts[0].co, f.verts[1].co, f.verts[2].co
        root = v0 * r0 + v1 * r1 + v2 * r2
        uv0 = f.loops[0][uv_layer].uv
        uv1 = f.loops[1][uv_layer].uv
        uv2 = f.loops[2][uv_layer].uv
        root_uv = (uv0[0] * r0 + uv1[0] * r1 + uv2[0] * r2,
                   uv0[1] * r0 + uv1[1] * r1 + uv2[1] * r2)

        ny = (root.y - bbox_min.y) / span_y
        nz = (root.z - bbox_min.z) / span_z

        # Anatomical length scaling (dramatic shaggy Lion mane, thick Bear shoulders, huge Squirrel tail!)
        l_scale = float(rng.uniform(0.72, 1.32))
        if mane_boost > 1.05 and (0.10 <= ny <= 0.42 and nz >= 0.34):
            l_scale *= mane_boost
        elif tail_boost > 1.05 and (ny >= 0.70):
            l_scale *= tail_boost
        elif nz < leg_cut_z:
            l_scale *= 0.58

        t_len = base_len * l_scale
        t_wid = base_wid * (0.70 + 0.42 * l_scale)

        # Groomed hair flow direction: outward normal + sweep toward tail (+Y) + gravity droop (-Z)!
        groom = (n * 0.62 + mathutils.Vector((0.0, 0.46, -0.52))).normalized()
        # Cross-card tangent perpendicular to groom
        side = groom.cross(n)
        if side.length < 1e-4:
            side = groom.cross(mathutils.Vector((1.0, 0.0, 0.0)))
        if side.length < 1e-4:
            side = mathutils.Vector((0.0, 1.0, 0.0))
        side.normalize()
        # Slight random twist so neighboring tufts look organically tousled
        ang = float(rng.uniform(-0.45, 0.45))
        side2 = (side * math.cos(ang) + n * math.sin(ang)).normalized()

        # Sink root slightly below skin so zero floating gaps ever appear!
        p_base = root - n * (t_len * 0.14)
        p_left = p_base - side2 * (t_wid * 0.5)
        p_rght = p_base + side2 * (t_wid * 0.5)
        p_mid  = p_base + n * (t_wid * 0.42) + groom * (t_len * 0.22)
        p_tip  = p_base + groom * t_len - mathutils.Vector((0.0, 0.0, t_len * 0.16))

        # Watertight 3D tapered hair lock tetrahedron -> outward normals & solid silhouette from ALL angles!
        bv_l = bm.verts.new(p_left)
        bv_r = bm.verts.new(p_rght)
        bv_m = bm.verts.new(p_mid)
        bv_t = bm.verts.new(p_tip)

        for tri in ((bv_l, bv_m, bv_t), (bv_m, bv_r, bv_t), (bv_r, bv_l, bv_t), (bv_l, bv_r, bv_m)):
            try:
                nf = bm.faces.new(tri)
                nf.smooth = True
                for lp in nf.loops:
                    lp[uv_layer].uv = root_uv
            except ValueError:
                pass


def finalize_one_animal(
    asset_name,
    src_glb,
    target_size,
    size_axis="length",     # "length" (Y), "height" (Z), or "wingspan" (X)
    yaw_override_deg=None,  # Optional exact yaw in degrees (auto PCA + flip if None)
    flip_180=False,
    rig_type="quadruped",   # "quadruped", "bird", "penguin", "fish"
    is_furry=True,
    base_rough=0.86,
    fur_spec=None,
    leg_cut_z=0.38,
    head_cut_y=0.28,
    tail_cut_y=0.80,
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

    # Locate imported Hunyuan3D-Paint albedo image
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

    # Align longitudinal axis to Blender -Y (GTIP +Z nose forward!)
    verts_np = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
    if yaw_override_deg is not None:
        yaw_rad = math.radians(yaw_override_deg)
    else:
        # 2D PCA in XY plane -> align longest horizontal axis to Y (or X for wide-winged flyers!)
        xy = verts_np[:, :2] - verts_np[:, :2].mean(axis=0)
        cov = np.cov(xy.T)
        evals, evecs = np.linalg.eigh(cov)
        major = evecs[:, np.argmax(evals)]
        if rig_type == "bird":
            # Wide-winged flyers (Gull, Bat): longest horizontal axis is wingspan (X)
            angle = math.atan2(major[1], major[0])
            yaw_rad = -angle
        else:
            # Quadrupeds / Fish / Penguin: longest horizontal axis is nose-to-tail (Y)
            angle = math.atan2(major[0], major[1])
            yaw_rad = angle

    rot_m = mathutils.Matrix.Rotation(yaw_rad, 4, 'Z')
    obj.data.transform(rot_m)

    # Auto-check head vs tail end along Y (-Y should be nose/head, which is taller on standing animals!)
    if yaw_override_deg is None and rig_type == "quadruped":
        v2 = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
        y_mid = 0.5 * (v2[:, 1].min() + v2[:, 1].max())
        z_neg = np.percentile(v2[v2[:, 1] < y_mid, 2], 95) if np.any(v2[:, 1] < y_mid) else 0.0
        z_pos = np.percentile(v2[v2[:, 1] >= y_mid, 2], 95) if np.any(v2[:, 1] >= y_mid) else 0.0
        if z_pos > z_neg:
            obj.data.transform(mathutils.Matrix.Rotation(math.pi, 4, 'Z'))

    if flip_180:
        obj.data.transform(mathutils.Matrix.Rotation(math.pi, 4, 'Z'))

    # Center X & Y, ground minZ = 0.0, scale cleanly to real-world meters!
    v3 = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float64)
    mn = v3.min(axis=0); mx = v3.max(axis=0)
    ext = mx - mn
    if size_axis == "height":
        cur_span = max(float(ext[2]), 1e-4)
    elif size_axis == "wingspan":
        cur_span = max(float(ext[0]), 1e-4)
    else:
        cur_span = max(float(ext[1]), 1e-4)
    scale = float(target_size) / cur_span
    cx = 0.5 * (mn[0] + mx[0]); cy = 0.5 * (mn[1] + mx[1]); mz = mn[2]
    for v in obj.data.vertices:
        v.co.x = (v.co.x - cx) * scale
        v.co.y = (v.co.y - cy) * scale
        v.co.z = (v.co.z - mz) * scale
    obj.data.update()

    # Build full photographic PBR material (Albedo + Relief Normal + ORM)
    alb_p, orm_p, nrm_p = _build_photo_pbr_maps(asset_name, alb_img, is_furry=is_furry, base_rough=base_rough)
    mat = _create_photo_material(asset_name, alb_p, orm_p, nrm_p, is_furry=is_furry)

    # Convert to bmesh, smooth normals, optionally add 3D groomed silhouette fur tufts, then split into anatomical nodes!
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.triangulate(bm, faces=bm.faces[:])
    uv_layer = bm.loops.layers.uv.verify()
    for f in bm.faces:
        f.smooth = True

    b_min = mathutils.Vector((min(v.co.x for v in bm.verts), min(v.co.y for v in bm.verts), min(v.co.z for v in bm.verts)))
    b_max = mathutils.Vector((max(v.co.x for v in bm.verts), max(v.co.y for v in bm.verts), max(v.co.z for v in bm.verts)))

    # Smooth real-photo geometry stays 100% clean (zero coarse polygonal spikes);
    # GTIP's 24-shell clumped & combed GPU fur shader extrudes fine volumetric fur directly off this mesh!
    if False and is_furry and fur_spec:
        _add_groomed_fur_tuft_fins(bm, uv_layer, b_min, b_max, fur_spec, seed=abs(hash(asset_name)) % 100000)

    # Segment faces into anatomical bone parts so GTIP GlbLoader rigs every limb/head/tail/wing automatically!
    sx = max(b_max.x - b_min.x, 1e-4)
    sy = max(b_max.y - b_min.y, 1e-4)
    sz = max(b_max.z - b_min.z, 1e-4)

    buckets = {}
    for f in bm.faces:
        c = f.calc_center_median()
        ny = (c.y - b_min.y) / sy  # 0 = nose (-Y), 1 = tail (+Y)
        nz = (c.z - b_min.z) / sz
        if rig_type == "bird":
            if c.x < -sx * 0.14:
                part = "Wing_L"
            elif c.x > sx * 0.14:
                part = "Wing_R"
            elif ny < 0.28:
                part = "Head_Main"
            else:
                part = "Body_Torso"
        elif rig_type == "penguin":
            if nz < 0.16:
                part = "Leg_BL" if c.x < 0.0 else "Leg_BR"
            elif abs(c.x) > sx * 0.30 and nz < 0.72:
                part = "Leg_FL" if c.x < 0.0 else "Leg_FR"
            elif nz > 0.76:
                part = "Head_Main"
            else:
                part = "Body_Torso"
        elif rig_type == "fish":
            if ny > 0.68:
                part = "Tail_Main"
            else:
                part = "Body_Torso"
        else:
            # Quadruped (Lion, Bear, Elephant, Giraffe, Zebra, Deer, Dog, Cat, Squirrel, Sloth)
            if nz < leg_cut_z:
                if ny < 0.50:
                    part = "Leg_FL" if c.x < 0.0 else "Leg_FR"
                else:
                    part = "Leg_BL" if c.x < 0.0 else "Leg_BR"
            elif ny < head_cut_y:
                part = "Head_Main"
            elif ny > tail_cut_y:
                part = "Tail_Main"
            else:
                part = "Body_Torso"
        buckets.setdefault(part, []).append(f)

    # Create clean child mesh objects per anatomical part
    bpy.data.objects.remove(obj, do_unlink=True)
    export_objs = []
    for part_name, flist in buckets.items():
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
                for src_lp, dst_lp in zip(f.loops, nf.loops):
                    dst_lp[nuv].uv = src_lp[uv_layer].uv
            except ValueError:
                pass
        bmesh.ops.recalc_face_normals(nbm, faces=nbm.faces)
        me = bpy.data.meshes.new(f"{asset_name}_{part_name}")
        nbm.to_mesh(me)
        nbm.free()
        me.validate(clean_customdata=True)
        po = bpy.data.objects.new(part_name, me)
        bpy.context.collection.objects.link(po)
        po.data.materials.append(mat)
        export_objs.append(po)
    bm.free()

    bpy.ops.object.select_all(action='DESELECT')
    for o in export_objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = export_objs[0]

    glb_path   = os.path.join(OUT_GLB, f"{asset_name}.glb")
    blend_path = os.path.join(OUT_BLEND, f"{asset_name}.blend")

    bpy.ops.export_scene.gltf(
        filepath=glb_path, export_format='GLB', use_selection=True,
        export_yup=True, export_apply=True, export_texcoords=True,
        export_normals=True, export_tangents=True, export_materials='EXPORT',
        export_image_format='AUTO', export_extras=False,
    )

    # 4-angle EEVEE studio contact sheet for immediate visual orientation & quality verification
    ext_v = [b_max.x - b_min.x, b_max.y - b_min.y, b_max.z - b_min.z]
    cx = 0.5 * (b_min.x + b_max.x); cy = 0.5 * (b_min.y + b_max.y); cz = 0.5 * (b_min.z + b_max.z)
    rad = max(0.35, 0.5 * math.sqrt(ext_v[0]**2 + ext_v[1]**2 + ext_v[2]**2))

    bpy.ops.mesh.primitive_plane_add(size=max(10.0, rad * 8.0), location=(cx, cy, 0.0))
    fl = bpy.context.active_object; fl.name = "Studio_Floor"
    fm = bpy.data.materials.new("StudioFloor"); fm.use_nodes = True
    fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.46, 0.48, 0.44, 1.0)
    fm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.85
    fl.data.materials.append(fm)

    world = bpy.context.scene.world or bpy.data.worlds.new("StudioWorld")
    bpy.context.scene.world = world; world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.50, 0.56, 0.66, 1.0)
        bg.inputs["Strength"].default_value = 1.05

    def add_lt(nm, loc, en, sz_l, col=(1, 1, 1)):
        ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en * (rad * rad * 0.24); ld.size = sz_l * rad; ld.color = col
        lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (mathutils.Vector((cx, cy, cz)) - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

    add_lt("Key",  (cx + 1.8 * rad, cy - 2.2 * rad, cz + 1.6 * rad), 1800.0, 1.5, (1.0, 0.96, 0.90))
    add_lt("Fill", (cx - 2.1 * rad, cy - 1.3 * rad, cz + 1.1 * rad),  850.0, 1.9, (0.82, 0.90, 1.0))
    add_lt("Rim",  (cx - 1.1 * rad, cy + 2.3 * rad, cz + 1.5 * rad), 1300.0, 1.6, (1.0, 0.92, 0.84))

    cd = bpy.data.cameras.new("StudioCam"); cd.lens = 50.0
    co = bpy.data.objects.new("StudioCam", cd); bpy.context.collection.objects.link(co)
    bpy.context.scene.camera = co

    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE'
    if hasattr(sc.eevee, "taa_render_samples"):
        sc.eevee.taa_render_samples = 16
    sc.render.resolution_x = 640; sc.render.resolution_y = 360
    sc.render.image_settings.file_format = 'PNG'

    d = max(rad * 2.55, max(ext_v) * 1.65)
    views = [
        ("front34", (cx + d * 0.64, cy - d * 0.76, cz + d * 0.24)),
        ("side",    (cx + d * 1.02, cy,            cz + d * 0.10)),
        ("rear34",  (cx - d * 0.64, cy + d * 0.76, cz + d * 0.24)),
        ("top34",   (cx + d * 0.56, cy - d * 0.56, cz + d * 0.84)),
    ]
    tiles = []
    target = mathutils.Vector((cx, cy, cz))
    for vname, loc in views:
        co.location = loc
        co.rotation_euler = (target - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
        tp = os.path.join(TEX_CACHE, f"_tmp_photo_{asset_name}_{vname}.png")
        sc.render.filepath = tp
        bpy.ops.render.render(write_still=True)
        tiles.append(read_png_as_f32_top_down(tp))

    sheet_path = os.path.join(SHEET_DIR, f"photo_{asset_name}_4view.png")
    sheet = np.zeros((720, 1280, 4), dtype=np.float32)
    sheet[0:360, 0:640] = tiles[0]; sheet[0:360, 640:1280] = tiles[1]
    sheet[360:720, 0:640] = tiles[2]; sheet[360:720, 640:1280] = tiles[3]
    sheet[359:361, :, :3] = 0.08; sheet[:, 639:641, :3] = 0.08; sheet[:, :, 3] = 1.0
    write_png_rgba8(sheet_path, sheet[::-1])

    co.location = (cx + rad * 1.6, cy - rad * 2.0, cz + rad * 0.7)
    co.rotation_euler = (target - co.location).to_track_quat('-Z', 'Y').to_euler()
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)

    n_tris = sum(len(o.data.polygons) for o in export_objs)
    return {
        "asset": asset_name,
        "parts": list(buckets.keys()),
        "tris": n_tris,
        "extent": [round(e, 3) for e in ext_v],
        "glb_bytes": os.path.getsize(glb_path),
        "sheet": sheet_path,
    }
