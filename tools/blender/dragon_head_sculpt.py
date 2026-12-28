# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Blender 5.3.1 Precision Dragon Polish Helpers:
#   1. paint_seamless_fire_belly(): 3D object-space rasterized burnished-gold chevron belly
#      scutes baked directly onto the 1024x1024 albedo texture -> 100% eliminates Hunyuan3D-Paint
#      UV mirroring/chart seam artifacts on the Fire Dragon's chest & belly!
#   2. graft_ai_fire_dragon_head(): Grafts our dedicated 8,000-tri high-resolution Hunyuan3D-2
#      Crimson & Gold Elder Dragon Head bust seamlessly onto the Fire Dragon's neck collar with
#      dedicated Dragon_Head PBR maps, pixel-aligned glossy Dragon_Eye & ivory Dragon_Tooth!

import bpy
import bmesh
import math
import mathutils
import numpy as np


def _smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / np.maximum(edge1 - edge0, 1e-6), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def paint_seamless_fire_belly(bm, uv_layer, alb_px):
    """
    Erase UV mirroring/seam artifacts on the Fire Dragon's throat, chest, and belly by baking
    100% continuous, symmetric 3D object-space burnished-gold overlapping chevron belly plates
    directly into alb_px (before Sobel normal & ORM synthesis!).
    """
    h, w, _ = alb_px.shape
    out = alb_px.copy()

    # Rasterize every front-facing torso/chest triangle into UV texels via exact 3D barycentric coords
    for f in bm.faces:
        if len(f.verts) != 3:
            continue
        c = f.calc_center_median()
        if c.y > -0.60 or c.z < 1.05 or c.z > 5.85 or abs(c.x) > 1.35:
            continue
        n = f.normal.normalized()
        if n.y > 0.15:  # Back-facing
            continue

        p0 = np.array([f.verts[0].co.x, f.verts[0].co.y, f.verts[0].co.z], dtype=np.float32)
        p1 = np.array([f.verts[1].co.x, f.verts[1].co.y, f.verts[1].co.z], dtype=np.float32)
        p2 = np.array([f.verts[2].co.x, f.verts[2].co.y, f.verts[2].co.z], dtype=np.float32)

        uv0 = f.loops[0][uv_layer].uv
        uv1 = f.loops[1][uv_layer].uv
        uv2 = f.loops[2][uv_layer].uv

        x0, y0 = (uv0[0] % 1.0) * w, (uv0[1] % 1.0) * h
        x1, y1 = (uv1[0] % 1.0) * w, (uv1[1] % 1.0) * h
        x2, y2 = (uv2[0] % 1.0) * w, (uv2[1] % 1.0) * h

        min_x = max(0, int(math.floor(min(x0, x1, x2))) - 1)
        max_x = min(w - 1, int(math.ceil(max(x0, x1, x2))) + 1)
        min_y = max(0, int(math.floor(min(y0, y1, y2))) - 1)
        max_y = min(h - 1, int(math.ceil(max(y0, y1, y2))) + 1)
        if max_x < min_x or max_y < min_y or (max_x - min_x) > 220 or (max_y - min_y) > 220:
            continue

        denom = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if abs(denom) < 1e-6:
            continue
        inv_d = 1.0 / denom

        gy, gx = np.mgrid[min_y:max_y + 1, min_x:max_x + 1]
        px_c = gx.astype(np.float32) + 0.5
        py_c = gy.astype(np.float32) + 0.5

        w0 = ((y1 - y2) * (px_c - x2) + (x2 - x1) * (py_c - y2)) * inv_d
        w1 = ((y2 - y0) * (px_c - x2) + (x0 - x2) * (py_c - y2)) * inv_d
        w2 = 1.0 - w0 - w1

        inside = (w0 >= -0.06) & (w1 >= -0.06) & (w2 >= -0.06)
        if not np.any(inside):
            continue

        iw0 = w0[inside]; iw1 = w1[inside]; iw2 = w2[inside]
        wx = iw0 * p0[0] + iw1 * p1[0] + iw2 * p2[0]
        wy = iw0 * p0[1] + iw1 * p1[1] + iw2 * p2[1]
        wz = iw0 * p0[2] + iw1 * p1[2] + iw2 * p2[2]

        # Belly width tapers gracefully: wider across muscular chest (z~3.0), narrower up throat (z~5.2)
        chest_t = np.clip((wz - 1.4) / 4.2, 0.0, 1.0)
        half_w = 0.42 + 0.34 * np.sin(chest_t * math.pi)
        mask_x = 1.0 - _smoothstep(half_w * 0.62, half_w * 1.08, np.abs(wx))
        mask_z = _smoothstep(1.25, 1.80, wz) * (1.0 - _smoothstep(5.15, 5.75, wz))
        mask_f = _smoothstep(-0.08, -0.45, float(n.y))
        mask_y = _smoothstep(-0.85, -1.65, wy)
        blend = np.clip(mask_x * mask_z * mask_f * mask_y, 0.0, 1.0)
        if np.max(blend) < 0.01:
            continue

        # Continuous symmetric 3D overlapping burnished-gold chevron belly scutes!
        chevron_z = wz + 0.22 * (wx * wx)
        plate_phase = (chevron_z / 0.26) % 1.0
        crevice = _smoothstep(0.0, 0.14, plate_phase) * (1.0 - 0.35 * _smoothstep(0.86, 1.0, plate_phase))
        center_rib = 0.94 + 0.08 * np.exp(-((wx * 3.8) ** 2))
        grain = 0.96 + 0.04 * np.sin(wx * 42.0 + wz * 18.0) * np.cos(wz * 37.0 - wx * 21.0)
        edge_ao = 0.72 + 0.28 * mask_x

        gold_hi  = np.array([0.84, 0.68, 0.42], dtype=np.float32)
        gold_mid = np.array([0.66, 0.49, 0.27], dtype=np.float32)
        gold_crv = np.array([0.24, 0.14, 0.08], dtype=np.float32)

        plate_rgb = (
            gold_crv[None, :] * (1.0 - np.clip(crevice, 0.0, 1.0))[:, None]
            + (gold_mid[None, :] * (1.0 - plate_phase[:, None] * 0.55) + gold_hi[None, :] * (plate_phase[:, None] * 0.55))
            * np.clip(crevice, 0.0, 1.0)[:, None]
        ) * (center_rib * grain * edge_ao)[:, None]
        plate_rgb = np.clip(plate_rgb, 0.0, 1.0)

        iy = gy[inside]; ix = gx[inside]
        cur = out[iy, ix, :3]
        b = blend[:, None]
        out[iy, ix, :3] = cur * (1.0 - b) + plate_rgb * b

    return out


def _sample_px_rgb(px, uv):
    h, w, _ = px.shape
    ix = int(max(0.0, min(0.9999, uv[0] % 1.0)) * w)
    iy = int(max(0.0, min(0.9999, uv[1] % 1.0)) * h)
    return px[iy, ix, :3]


def graft_ai_fire_dragon_head(
    bm,
    uv_layer,
    head_glb_path,
    extract_img_fn,
    mat_idx_head=1,
    mat_idx_eye=2,
    mat_idx_tooth=3,
    yaw_deg=30.0,
    pitch_deg=-6.0,
    head_height=2.85,
):
    """
    Replace the low-res blobby Hunyuan3D-2 Fire Dragon skull above the neck collar with our
    dedicated 8,000-tri high-resolution Hunyuan3D-2 Crimson & Gold Elder Dragon Head bust!

    Returns:
      head_alb_px (H x W x 4 float32 RGBA) ready for Dragon_Head + Dragon_Eye PBR map synthesis.
    """
    # 1. Measure exact neck-top collar on the Fire Dragon body mesh
    neck_pts = [
        (v.co.x, v.co.y, v.co.z) for v in bm.verts
        if abs(v.co.x) < 1.35 and v.co.y < -0.9 and 4.35 <= v.co.z <= 5.05
    ]
    if len(neck_pts) > 12:
        na = np.array(neck_pts, dtype=np.float64)
        collar_x = float(np.median(na[:, 0])) * 0.25  # Keep crisp center symmetry
        collar_y = float(np.median(na[:, 1]))
        collar_rx = float(np.percentile(np.abs(na[:, 0] - collar_x), 85))
        collar_ry = float(np.percentile(np.abs(na[:, 1] - collar_y), 85))
        collar_z = 5.08
    else:
        collar_x, collar_y, collar_z = 0.0, -2.20, 5.08
        collar_rx, collar_ry = 0.56, 0.58

    # Delete ALL old blobby Hunyuan3D-2 head & snout faces cleanly above z > 5.02!
    old_head_faces = []
    for f in bm.faces:
        c = f.calc_center_median()
        if abs(c.x) < 2.35 and c.y < -1.05 and c.z > 5.02:
            old_head_faces.append(f)
    if old_head_faces:
        bmesh.ops.delete(bm, geom=old_head_faces, context='FACES')
    # Gently pull the top rim of the body neck (z > 4.65) inward so it nests cleanly INSIDE the new neck!
    for v in bm.verts:
        if abs(v.co.x) < 1.35 and v.co.y < -1.05 and v.co.z > 4.65:
            t_in = max(0.0, min(1.0, (v.co.z - 4.65) / 0.45))
            s_in = 1.0 - 0.28 * (t_in * t_in)
            v.co.x = collar_x + (v.co.x - collar_x) * s_in
            v.co.y = collar_y + (v.co.y - collar_y) * s_in

    # 2. Import high-resolution AI-sculpted head bust into Blender temporarily
    before_objs = set(bpy.context.scene.objects)
    bpy.ops.import_scene.gltf(filepath=head_glb_path)
    new_objs = [o for o in bpy.context.scene.objects if o not in before_objs and o.type == 'MESH']
    if not new_objs:
        raise RuntimeError(f"No mesh objects in {head_glb_path}")

    bpy.ops.object.select_all(action='DESELECT')
    for o in new_objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = new_objs[0]
    if len(new_objs) > 1:
        bpy.ops.object.join()
    hobj = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

    # Extract AI-painted head albedo texture
    head_alb_img = None
    for mat in hobj.data.materials:
        if mat and mat.use_nodes:
            for nd in mat.node_tree.nodes:
                if nd.type == 'TEX_IMAGE' and nd.image is not None:
                    head_alb_img = nd.image
                    break
        if head_alb_img:
            break
    if head_alb_img is None:
        raise RuntimeError(f"No albedo texture found in {head_glb_path}")
    head_alb_px = extract_img_fn(head_alb_img, max_dim=1024)

    # Color-match head crimson & gold smoothly to the Fire Dragon body's warm ruby-terracotta scales!
    # (Eliminates cool plum/magenta cast on back of neck while keeping golden throat & ivory teeth crisp!)
    r_c = head_alb_px[:, :, 0]; g_c = head_alb_px[:, :, 1]; b_c = head_alb_px[:, :, 2]
    is_red_scale = (r_c > b_c * 1.05) & (r_c > g_c * 1.25)
    head_alb_px[:, :, 0] = np.where(is_red_scale, np.clip(r_c * 1.12 + 0.03, 0.0, 1.0), r_c)
    head_alb_px[:, :, 1] = np.where(is_red_scale, np.clip(g_c * 1.06 + 0.015, 0.0, 1.0), g_c)
    head_alb_px[:, :, 2] = np.where(is_red_scale, np.clip(b_c * 0.80, 0.0, 1.0), b_c)

    # 3. Orient, scale, and smoothly taper the neck base of the AI head bust into the Fire Dragon collar!
    rot_m = mathutils.Matrix.Rotation(math.radians(yaw_deg), 4, 'Z') @ mathutils.Matrix.Rotation(math.radians(pitch_deg), 4, 'X')
    hobj.data.transform(rot_m)

    hbm = bmesh.new()
    hbm.from_mesh(hobj.data)
    bmesh.ops.remove_doubles(hbm, verts=hbm.verts[:], dist=0.001)
    bmesh.ops.triangulate(hbm, faces=hbm.faces[:])
    huv = hbm.loops.layers.uv.verify()

    h_pts = np.array([[v.co.x, v.co.y, v.co.z] for v in hbm.verts], dtype=np.float64)
    h_mn = h_pts.min(axis=0); h_mx = h_pts.max(axis=0)
    h_cur_z = max(float(h_mx[2] - h_mn[2]), 1e-4)
    scale = float(head_height) / h_cur_z

    # Measure neck-column center (z in 15..38% of bust height) so neck aligns dead-center on body neck!
    neck_slice = h_pts[(h_pts[:, 2] >= h_mn[2] + h_cur_z * 0.14) & (h_pts[:, 2] <= h_mn[2] + h_cur_z * 0.36)]
    if len(neck_slice) > 20:
        hx0 = float(np.median(neck_slice[:, 0]))
        hy0 = float(np.median(neck_slice[:, 1]))
    else:
        hx0 = 0.5 * (h_mn[0] + h_mx[0])
        hy0 = 0.5 * (h_mn[1] + h_mx[1])
    hz0 = float(h_mn[2])

    # Seat neck base cleanly onto the muscular body collar
    target_x = collar_x
    target_y = collar_y - 0.02
    target_z = collar_z - 0.58

    # Smoothly contour the flared bottom bust skirt (bottom 38%) into the body's neck cylinder
    # AND pull the slanted back cut slightly downward so the back neck flows straight into the spine!
    for v in hbm.verts:
        tz = (v.co.z - hz0) / h_cur_z  # 0 at bottom of bust -> 1 at horn tips
        lx = (v.co.x - hx0) * scale
        ly = (v.co.y - hy0) * scale
        lz = (v.co.z - hz0) * scale
        if tz < 0.38:
            u = (0.38 - tz) / 0.38
            s_w = u * u * (3.0 - 2.0 * u)
            # Pull slanted back-of-neck cut down smoothly to meet the back of the shoulders!
            if ly > 0.0:
                lz -= min(ly, 0.95) * 0.42 * s_w
            # Smoothly fit radial cross-section into the body's muscular neck cylinder!
            rx_lim = collar_rx * 0.92
            ry_lim = collar_ry * 0.94
            rad_e = math.hypot(lx / max(rx_lim, 0.42), ly / max(ry_lim, 0.44))
            if rad_e > 1.0:
                new_r = 1.0 + (rad_e - 1.0) * (1.0 - 0.92 * s_w)
                k = new_r / max(rad_e, 1e-4)
                lx *= k
                ly *= k
            # Extra gentle inward tuck right at bottom rim (tz < 0.16) so ZERO sharp step shows!
            if tz < 0.16:
                u2 = (0.16 - tz) / 0.16
                tuck = 1.0 - 0.22 * (u2 * u2)
                lx *= tuck
                ly *= tuck
        v.co = mathutils.Vector((target_x + lx, target_y + ly, target_z + lz))

    hbm.verts.ensure_lookup_table()
    hbm.faces.ensure_lookup_table()

    # Compute local bounds of the transformed head for accurate Eye & Tooth material classification
    t_pts = np.array([[v.co.x, v.co.y, v.co.z] for v in hbm.verts], dtype=np.float64)
    t_mn = t_pts.min(axis=0); t_mx = t_pts.max(axis=0)
    t_sy = max(float(t_mx[1] - t_mn[1]), 1e-4)
    t_sz = max(float(t_mx[2] - t_mn[2]), 1e-4)

    # 4. Copy all AI head triangles into main body bmesh with multi-material classification:
    #    - Dragon_Head  (mat_idx_head): crimson scales, horns, nostrils, golden throat plates
    #    - Dragon_Eye   (mat_idx_eye):  bright golden-yellow irises inside the upper eye sockets (wet-gloss + glow!)
    #    - Dragon_Tooth (mat_idx_tooth): bright ivory fangs inside the open front jaws (glossy enamel!)
    vmap = {}
    eye_tris = 0
    tooth_tris = 0
    for f in hbm.faces:
        # Remove ALL flat/slanted dark-red underside bust cap triangles (bottom 34% pointing downward)!
        c = f.calc_center_median()
        n = f.normal.normalized()
        nz = (c.z - t_mn[2]) / t_sz
        ny = (c.y - t_mn[1]) / t_sy
        if nz < 0.34 and n.z < -0.42:
            continue

        u_avg = sum(lp[huv].uv[0] for lp in f.loops) / len(f.loops)
        v_avg = sum(lp[huv].uv[1] for lp in f.loops) / len(f.loops)
        rgb = _sample_px_rgb(head_alb_px, (u_avg, v_avg))
        r, g, b = float(rgb[0]), float(rgb[1]), float(rgb[2])
        lum = 0.299 * r + 0.587 * g + 0.114 * b

        # Classify real sculpted eyes vs real sculpted ivory fangs strictly by 3D region + painted color!
        mat_i = mat_idx_head
        # Golden glowing slit eyes: upper-front mid-skull (nz 0.48..0.68, ny 0.12..0.54, lateral |x| 0.16..0.68)
        if (0.48 <= nz <= 0.68) and (0.12 <= ny <= 0.54) and (0.16 <= abs(c.x - target_x) <= 0.68):
            if r > 0.44 and g > 0.36 and b < 0.34 and (g - b) > 0.12:
                mat_i = mat_idx_eye
                eye_tris += 1
        # Ivory fangs: strictly front open mouth cleft (nz 0.24..0.46, ny < 0.36, narrow inner jaw |x| < 0.42)
        if mat_i == mat_idx_head and (0.24 <= nz <= 0.46) and (ny < 0.36) and (abs(c.x - target_x) < 0.42):
            # Clean bright ivory/white enamel (excludes cheek horn tips outside |x|>=0.42!)
            if lum > 0.56 and b > 0.44 and (r - b) < 0.22:
                mat_i = mat_idx_tooth
                tooth_tris += 1

        nverts = []
        for v in f.verts:
            nv = vmap.get(v.index)
            if nv is None:
                nv = bm.verts.new(v.co)
                vmap[v.index] = nv
            nverts.append(nv)
        try:
            nf = bm.faces.new(nverts)
            nf.smooth = True
            nf.material_index = mat_i
            for src_lp, dst_lp in zip(f.loops, nf.loops):
                dst_lp[uv_layer].uv = src_lp[huv].uv
        except ValueError:
            pass

    hbm.free()
    # Clean up temporary imported head mesh object
    new_names = [o.name for o in new_objs if o is not None]
    for nm in new_names:
        o = bpy.data.objects.get(nm)
        if o is not None:
            bpy.data.objects.remove(o, do_unlink=True)

    print(f"[GTIP][FireHeadGraft] Grafted AI head ({len(vmap)} verts, eye_tris={eye_tris}, tooth_tris={tooth_tris}) at collar=({target_x:.2f},{target_y:.2f},{target_z:.2f})")
    return head_alb_px
