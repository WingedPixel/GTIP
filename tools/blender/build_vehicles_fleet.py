# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Complete Blender 5.3.1 Full-PBR Vehicle & Wheel Fleet Generator for GTIP
# Generates all 11 remaining vehicles + wheels (alongside sports_car.glb = 12/12 vehicles):
#   car_wheel, truck_wheel, sedan, muscle_car, suv, pickup_truck, box_truck,
#   police_car, ambulance, speedboat, patrol_boat
# Each asset:
#   - Uses shared 1024x1024 4x4 square-tile 3-map PBR atlas (Albedo/ORM/Sobel Normal)
#   - Exports glTF 2.0 (.glb) oriented strictly -Y Blender -> +Z GTIP forward
#   - Saves packed .blend source under assets/vehicles/source/<name>.blend
#   - Renders a 4-angle EEVEE studio contact sheet under build/validation/blender_sheets/<name>_4view.png

import bpy
import bmesh
import math
import mathutils
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else r"c:\Projects\GTIP\tools\blender"
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import pbr_kit as pk
from pbr_kit import PbrKit, clamp, smoothstep, gauss

VEH_DIR   = os.path.join(pk.REPO_ROOT, "assets", "vehicles")
SRC_DIR   = os.path.join(VEH_DIR, "source")
CAR_W_GLB = os.path.join(VEH_DIR, "car_wheel.glb")
TRK_W_GLB = os.path.join(VEH_DIR, "truck_wheel.glb")

# ---------------------------------------------------------------------------
# 1 & 2. Showroom Forged Car Wheel (R=0.35m) & Heavy-Duty Truck Wheel (R=0.46m)
#        Centered at (0,0,0), rolling axis = X, outer face = +X!
# ---------------------------------------------------------------------------
def build_wheel(name, radius, width, is_truck=False):
    k = PbrKit()
    half_w = width * 0.5
    rim_r  = radius * (0.62 if is_truck else 0.72)
    segs   = 36

    # A. Sculpted Tire Carcass (hollow torus-profiled sidewall + tread crown)
    bm = bmesh.new()
    prof = [
        ( half_w * 0.80, rim_r * 0.98),
        ( half_w * 0.98, rim_r + (radius - rim_r) * 0.30),
        ( half_w * 1.00, rim_r + (radius - rim_r) * 0.72),
        ( half_w * 0.88, radius * 0.995),
        ( half_w * 0.45, radius),
        (-half_w * 0.45, radius),
        (-half_w * 0.88, radius * 0.995),
        (-half_w * 1.00, rim_r + (radius - rim_r) * 0.72),
        (-half_w * 0.98, rim_r + (radius - rim_r) * 0.30),
        (-half_w * 0.80, rim_r * 0.98),
    ]
    rings = []
    for s in range(segs):
        ang = 2.0 * math.pi * s / segs
        ca, sa = math.cos(ang), math.sin(ang)
        rings.append([bm.verts.new((px, pr * ca, pr * sa)) for (px, pr) in prof])
    np_ = len(prof)
    for s in range(segs):
        sn = (s + 1) % segs
        for j in range(np_):
            jn = (j + 1) % np_
            bm.faces.new((rings[s][j], rings[sn][j], rings[sn][jn], rings[s][jn]))
    k.finalize("Tire_Carcass", bm, "rubber", uv_scale=4.0, smooth=True, sharp_deg=55.0)

    # B. Sculpted 3D Tread Lugs around circumference
    n_lugs = 28 if is_truck else 32
    for i in range(n_lugs):
        ang = 2.0 * math.pi * i / n_lugs
        ca, sa = math.cos(ang), math.sin(ang)
        lug_h = 0.016 if is_truck else 0.008
        lug_w = width * (0.38 if is_truck else 0.32)
        lug_l = (2.0 * math.pi * radius / n_lugs) * (0.58 if is_truck else 0.48)
        for sx in (-1.0, 1.0):
            ang2 = ang + (0.5 * 2.0 * math.pi / n_lugs if sx < 0 else 0.0)
            c2, s2 = math.cos(ang2), math.sin(ang2)
            r_lug = radius + lug_h * 0.35
            k.box(f"Tread_{i}_{int(sx)}", sx * width * 0.24, r_lug * c2, r_lug * s2,
                  lug_w, lug_l, lug_h, "rubber", bevel=0.002,
                  rot=(ang2 - math.pi * 0.5, 0.0, sx * (0.18 if not is_truck else 0.08)))

    # C. Hollow Concave Alloy Rim Barrel
    bm_r = bmesh.new()
    r_prof = [
        ( half_w * 0.84, rim_r * 1.01),
        ( half_w * 0.86, rim_r * 0.92),
        ( half_w * 0.40, rim_r * 0.88),
        (-half_w * 0.78, rim_r * 0.88),
        (-half_w * 0.82, rim_r * 1.01),
    ]
    rr = []
    for s in range(segs):
        ang = 2.0 * math.pi * s / segs
        ca, sa = math.cos(ang), math.sin(ang)
        rr.append([bm_r.verts.new((px, pr * ca, pr * sa)) for (px, pr) in r_prof])
    nr = len(r_prof)
    for s in range(segs):
        sn = (s + 1) % segs
        for j in range(nr):
            jn = (j + 1) % nr
            bm_r.faces.new((rr[s][j], rr[sn][j], rr[sn][jn], rr[s][jn]))
    k.finalize("Alloy_Rim_Barrel", bm_r, "chrome", uv_scale=3.0, smooth=True, sharp_deg=42.0)

    # D. Spokes (Forged 5-twin-spoke sports alloy OR heavy 8-spoke truck rim)
    n_spokes = 8 if is_truck else 5
    for s in range(n_spokes):
        base_a = 2.0 * math.pi * s / n_spokes
        offsets = (0.0,) if is_truck else (-0.11, +0.11)
        for oi, da in enumerate(offsets):
            a = base_a + da
            r0 = rim_r * 0.24
            r1 = rim_r * 0.93
            p0 = (half_w * 0.36, r0 * math.cos(a), r0 * math.sin(a))
            p1 = (half_w * 0.74, r1 * math.cos(a), r1 * math.sin(a))
            rad_s = 0.024 if is_truck else 0.015
            k.cyl(f"Spoke_{s}_{oi}", p0, p1, rad_s, rad_s * 0.85, 10, "chrome")

    # E. Center Hub & Lug Nuts
    k.cyl("Center_Hub", (-half_w * 0.25, 0, 0), (half_w * 0.50, 0, 0), rim_r * 0.28, rim_r * 0.24, 18, "chrome")
    k.cyl("Center_Cap", (half_w * 0.48, 0, 0),  (half_w * 0.56, 0, 0), rim_r * 0.14, rim_r * 0.13, 16, "black")
    n_lugs_hub = 8 if is_truck else 5
    for li in range(n_lugs_hub):
        a = 2.0 * math.pi * li / n_lugs_hub
        rl = rim_r * 0.195
        k.cyl(f"LugNut_{li}", (half_w * 0.42, rl * math.cos(a), rl * math.sin(a)),
              (half_w * 0.55, rl * math.cos(a), rl * math.sin(a)), 0.013, 0.012, 6, "gunmetal")

    # F. Ventilated Brake Rotor & Red Performance Caliper (visible cleanly through spokes!)
    k.cyl("Brake_Rotor", (-half_w * 0.08, 0, 0), (half_w * 0.08, 0, 0), rim_r * 0.76, rim_r * 0.76, 28, "gunmetal")
    k.box("Brake_Caliper", half_w * 0.12, -rim_r * 0.56, rim_r * 0.20,
          half_w * 0.34, rim_r * 0.26, rim_r * 0.48, "red" if not is_truck else "gunmetal", bevel=0.012)

    return k.export_and_verify(
        name,
        os.path.join(VEH_DIR, f"{name}.glb"),
        os.path.join(SRC_DIR, f"{name}.blend"),
        preview_wheels=None,
        render_sheet=True,
    )

# ---------------------------------------------------------------------------
# Shared Multi-Part Closed-Cabin Car Coachwork Helper
# (Used cleanly by Sedan, Muscle Car, SUV & Police Cruiser with bespoke styling!)
# ---------------------------------------------------------------------------
def build_passenger_car(cfg):
    k = PbrKit(preview_paint_rgb=cfg.get("preview_rgb", (0.14, 0.32, 0.65)))
    L      = cfg["length"]
    hL     = L * 0.5
    W_max  = cfg["half_width"]
    z_bot  = cfg["z_sill"]
    z_belt = cfg["z_belt"]
    z_roof = cfg["z_roof"]
    y_hood_end = cfg["y_cowl"]       # Front base of windshield
    y_ws_top   = cfg["y_ws_top"]     # Front of roof
    y_rf_end   = cfg["y_rf_end"]     # Rear of roof
    y_rw_bot   = cfg["y_rw_bot"]     # Rear base of rear window
    body_mat   = cfg.get("body_mat", "paint")
    hood_mat   = cfg.get("hood_mat", "hood")
    roof_mat   = cfg.get("roof_mat", body_mat)
    wheel_hubs = cfg["wheel_hubs"]
    arch_r     = cfg["arch_r"]
    w_scale    = cfg.get("wheel_scale", 1.0)
    w_glb      = cfg.get("wheel_glb", CAR_W_GLB)

    def hw_y(y):
        nt = smoothstep(-hL, -hL + 0.55, y)
        tt = smoothstep( hL,  hL - 0.45, y)
        w = W_max * (0.80 + 0.20 * (nt ** 0.55)) * (0.90 + 0.10 * (tt ** 0.65))
        if cfg.get("muscle_haunch", False):
            w += 0.055 * gauss(y, 1.38, 0.50) - 0.035 * gauss(y, -0.10, 0.48)
        return w

    def z_sh(y):
        t = clamp((y + hL) / L, 0.0, 1.0)
        z = z_belt - 0.08 * (1.0 - smoothstep(-hL, -hL + 0.90, y))
        z += cfg.get("belt_slope", 0.06) * t
        if cfg.get("muscle_haunch", False):
            z += 0.065 * gauss(y, 1.35, 0.48)
        if y > y_rw_bot:
            z -= cfg.get("trunk_drop", 0.04) * smoothstep(y_rw_bot, hL, y)
        return z

    def hood_hw(y):
        t = clamp((y - (-hL + 0.16)) / (y_hood_end - (-hL + 0.16)), 0.0, 1.0)
        return W_max * (0.64 + 0.14 * t)

    def z_hood(x, y):
        t = clamp((y - (-hL + 0.16)) / (y_hood_end - (-hL + 0.16)), 0.0, 1.0)
        u = clamp(abs(x) / max(hood_hw(y), 0.1), 0.0, 1.0)
        z0 = z_sh(-hL + 0.16) + 0.02
        z1 = z_sh(y_hood_end) + 0.03
        z = z0 + (z1 - z0) * (t ** 0.85) + 0.028 * (1.0 - u * u) + 0.015 * math.sin(t * math.pi)
        return z

    def cab_hw(y):
        if y < y_ws_top:
            t = clamp((y - y_hood_end) / (y_ws_top - y_hood_end), 0.0, 1.0)
            return W_max * (0.87 - 0.16 * t)
        elif y <= y_rf_end:
            return W_max * 0.71
        else:
            t = clamp((y - y_rf_end) / (y_rw_bot - y_rf_end), 0.0, 1.0)
            return W_max * (0.71 + 0.14 * t)

    def z_canopy(y):
        if y <= y_ws_top:
            t = clamp((y - y_hood_end) / (y_ws_top - y_hood_end), 0.0, 1.0)
            return z_sh(y_hood_end) + (z_roof - z_sh(y_hood_end)) * (1.0 - (1.0 - t) ** 1.35)
        elif y <= y_rf_end:
            t = clamp((y - y_ws_top) / (y_rf_end - y_ws_top), 0.0, 1.0)
            return z_roof + 0.018 * math.sin(t * math.pi)
        else:
            t = clamp((y - y_rf_end) / (y_rw_bot - y_rf_end), 0.0, 1.0)
            z_end = z_sh(y_rw_bot) + 0.02
            return z_roof - (z_roof - z_end) * (t ** 1.15)

    # A. Lower Sculpted Coachwork Shell (Body_Chassis) with recessed hood bay & Boolean circular wheel arches
    ys = sorted(set(
        [round(-hL + 0.04 + (L - 0.08) * i / 64, 4) for i in range(65)] +
        [round(y_hood_end, 4), round(y_rw_bot, 4), round(-hL + 0.16, 4), round(hL - 0.12, 4)]
    ))
    NH = 21
    def ring_pt(y, idx, side):
        W = hw_y(y); zs = z_sh(y)
        zb = z_bot + 0.05 * smoothstep(hL - 0.65, hL, y)
        if idx <= 3:
            t = idx / 3.0
            return (side * W * 0.86 * t, y, zb)
        elif idx <= 13:
            t = (idx - 4) / 9.0
            bulge = math.sin(t * math.pi * 0.88) * 0.09 * W
            xa = W * (0.86 + 0.14 * (t ** 0.55)) + bulge * 0.45 - W * 0.05 * (t ** 3.0)
            z = zb + (zs - zb) * (t ** 0.90)
            return (side * xa, y, z)
        else:
            t = (idx - 13) / 7.0
            xa = W * 0.95 * (1.0 - t)
            z = zs + 0.022 * (1.0 - (1.0 - t) ** 2)
            # Recess hood bay for true separate Hood_Bonnet object!
            ih = smoothstep(-hL + 0.13, -hL + 0.20, y) * smoothstep(y_hood_end + 0.02, y_hood_end - 0.04, y)
            ih *= smoothstep(hood_hw(y) + 0.02, hood_hw(y) - 0.015, xa)
            if ih > 0.001:
                z = z * (1.0 - ih) + (z_hood(xa, y) - 0.032) * ih
            # Recess cabin cockpit well
            ic = smoothstep(y_hood_end - 0.04, y_hood_end + 0.06, y) * smoothstep(y_rw_bot + 0.04, y_rw_bot - 0.06, y)
            ic *= smoothstep(cab_hw(y) + 0.02, cab_hw(y) - 0.04, xa)
            if ic > 0.001:
                z = z * (1.0 - ic) + (z_belt - 0.22) * ic
            return (side * xa, y, z)

    bm = bmesh.new()
    rings = []
    for y in ys:
        rv = [bm.verts.new(ring_pt(y, j, +1.0)) for j in range(NH)] + \
             [bm.verts.new(ring_pt(y, j, -1.0)) for j in range(NH - 2, 0, -1)]
        rings.append(rv)
    m = len(rings[0])
    for i in range(len(rings) - 1):
        for j in range(m):
            jn = (j + 1) % m
            bm.faces.new((rings[i][j], rings[i][jn], rings[i + 1][jn], rings[i + 1][j]))
    nc = bm.verts.new((0.0, -hL, 0.5 * (z_bot + z_sh(-hL))))
    tc = bm.verts.new((0.0,  hL, 0.5 * (z_bot + z_sh( hL))))
    for j in range(m):
        jn = (j + 1) % m
        bm.faces.new((nc, rings[0][jn], rings[0][j]))
        bm.faces.new((tc, rings[-1][j], rings[-1][jn]))

    body = k.finalize("Body_Chassis", bm, body_mat, uv_scale=0.8, smooth=True, sharp_deg=180.0, triangulate=False)
    k.cut_wheel_arches(body, body_mat, wheel_hubs, arch_r, cut_depth=0.76, low_cut_z=z_bot - 0.10)
    k.add_wheel_wells(wheel_hubs, arch_r, W_max * 0.94, W_max * 0.56, min_z=z_bot + 0.02)

    # B. True Separate Hood_Bonnet + Dark Recessed Shut-Line Backing!
    h_pts = []
    for i in range(16):
        ty = i / 15.0
        y = (-hL + 0.17) + (y_hood_end - 0.02 - (-hL + 0.17)) * ty
        hw = hood_hw(y) - 0.010
        row = []
        for j in range(15):
            tx = -1.0 + 2.0 * j / 14.0
            x = tx * hw
            z = z_hood(x, y) + 0.008
            if cfg.get("shaker_scoop", False):
                z += 0.065 * smoothstep(-hL + 0.45, -hL + 0.72, y) * smoothstep(y_hood_end - 0.10, y_hood_end - 0.35, y) * smoothstep(0.32, 0.18, abs(x))
            row.append((x, y, z))
        h_pts.append(row)
    k.grid("Hood_Bonnet", h_pts, hood_mat, uv_scale=1.0, thickness=-0.018, smooth=True)
    # Curved recessed shut-line backing matching z_hood(x,y) exactly so it NEVER pokes through the sloped nose!
    hb_pts = []
    for i in range(10):
        ty = i / 9.0
        y = (-hL + 0.16) + (y_hood_end - (-hL + 0.16)) * ty
        hw = hood_hw(y) + 0.008
        hb_pts.append([(tx * hw, y, z_hood(tx * hw, y) - 0.016) for tx in (-1.0, -0.5, 0.0, 0.5, 1.0)])
    k.grid("Hood_Shutline_Bed", hb_pts, "rubber", uv_scale=1.5, thickness=-0.012, smooth=True)

    if cfg.get("shaker_scoop", False):
        k.box("Shaker_Scoop_Mouth", 0.0, -hL + 0.62, z_hood(0.0, -hL + 0.62) + 0.055, 0.34, 0.08, 0.065, "grille", bevel=0.004, uv_scale=4.0)
        k.box("Shaker_Scoop_Bezel", 0.0, -hL + 0.66, z_hood(0.0, -hL + 0.66) + 0.065, 0.38, 0.14, 0.085, "chrome", bevel=0.006)

    # C. Separate Trunk / Tailgate Panel Line Accent
    if y_rw_bot < hL - 0.25:
        ty0, ty1 = y_rw_bot + 0.04, hL - 0.08
        tw = W_max * 0.72
        k.box("Trunk_Lid", 0.0, 0.5 * (ty0 + ty1), z_sh(0.5 * (ty0 + ty1)) + 0.020,
              tw * 2.0, ty1 - ty0, 0.030, body_mat, bevel=0.008)
        k.box("Trunk_Shutline", 0.0, 0.5 * (ty0 + ty1), z_sh(0.5 * (ty0 + ty1)) + 0.006,
              tw * 2.0 + 0.022, (ty1 - ty0) + 0.022, 0.018, "rubber", bevel=0.002)

    # D. Airtight Coons-Patch Greenhouse (Windshield, Roof, Rear Glass, Side Windows & Pillars!)
    def ap_edge(tz, side):
        y = y_hood_end + (y_ws_top - y_hood_end) * tz
        return mathutils.Vector((side * (cab_hw(y) - 0.01), y + 0.04 * (1.0 - 0.4 * tz), z_canopy(y) - 0.032))

    def cp_edge(tz, side):
        y = y_rw_bot + (y_rf_end - y_rw_bot) * tz
        return mathutils.Vector((side * (cab_hw(y) - 0.01), y - 0.03 * (1.0 - 0.4 * tz), z_canopy(y) - 0.032))

    def rf_edge(tu, side):
        p0, p1 = ap_edge(1.0, side), cp_edge(1.0, side)
        y = p0.y + (p1.y - p0.y) * tu
        return mathutils.Vector((side * (cab_hw(y) - 0.01), y, z_canopy(y) - 0.032))

    def bl_edge(tu, side):
        p0, p1 = ap_edge(0.0, side), cp_edge(0.0, side)
        y = p0.y + (p1.y - p0.y) * tu
        return mathutils.Vector((side * (hw_y(y) * 0.90), y, z_sh(y) - 0.008))

    # Front Windshield
    k.coons_patch("Windshield_Front",
                  lambda u: ap_edge(0.0, -1.0).lerp(ap_edge(0.0, +1.0), u) + mathutils.Vector((0, -0.04 * math.sin(u * math.pi), 0.015 * math.sin(u * math.pi))),
                  lambda u: ap_edge(1.0, -1.0).lerp(ap_edge(1.0, +1.0), u) + mathutils.Vector((0, -0.025 * math.sin(u * math.pi), 0.025 * math.sin(u * math.pi))),
                  lambda v: ap_edge(v, -1.0), lambda v: ap_edge(v, +1.0),
                  "glass", ni=14, nj=10, crown_vec=(0, -0.02, 0.015))
    # Rear Windshield
    k.coons_patch("Rear_Windshield",
                  lambda u: cp_edge(0.0, -1.0).lerp(cp_edge(0.0, +1.0), u) + mathutils.Vector((0, 0.03 * math.sin(u * math.pi), 0.015 * math.sin(u * math.pi))),
                  lambda u: cp_edge(1.0, -1.0).lerp(cp_edge(1.0, +1.0), u) + mathutils.Vector((0, 0.02 * math.sin(u * math.pi), 0.022 * math.sin(u * math.pi))),
                  lambda v: cp_edge(v, -1.0), lambda v: cp_edge(v, +1.0),
                  "glass", ni=14, nj=10, crown_vec=(0, 0.02, 0.012))
    # Roof Panel
    k.coons_patch("Roof_Panel",
                  lambda u: ap_edge(1.0, -1.0).lerp(ap_edge(1.0, +1.0), u) + mathutils.Vector((0, -0.025 * math.sin(u * math.pi), 0.025 * math.sin(u * math.pi))),
                  lambda u: cp_edge(1.0, -1.0).lerp(cp_edge(1.0, +1.0), u) + mathutils.Vector((0,  0.020 * math.sin(u * math.pi), 0.022 * math.sin(u * math.pi))),
                  lambda v: rf_edge(v, -1.0), lambda v: rf_edge(v, +1.0),
                  roof_mat, ni=14, nj=12, crown_vec=(0, 0, 0.028), thickness=-0.024)

    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        # Airtight Side Windows
        k.coons_patch(f"Side_Window_{tag}",
                      lambda u, s=side: bl_edge(u, s), lambda u, s=side: rf_edge(u, s),
                      lambda v, s=side: ap_edge(v, s), lambda v, s=side: cp_edge(v, s),
                      "glass", ni=14, nj=10, crown_vec=(side * 0.016, 0, 0))
        # A-Pillar, B-Pillar, C-Pillar & Roof Rail
        k.cyl(f"APillar_{tag}", ap_edge(0.0, side), ap_edge(1.0, side), 0.032, 0.028, 10, roof_mat)
        k.cyl(f"CPillar_{tag}", cp_edge(0.0, side), cp_edge(1.0, side), 0.052, 0.040, 10, body_mat)
        k.cyl(f"BPillar_{tag}", bl_edge(0.46, side), rf_edge(0.46, side), 0.034, 0.028, 10, "black")
        k.cyl(f"RoofRail_{tag}", ap_edge(1.0, side), cp_edge(1.0, side), 0.026, 0.026, 10, roof_mat)
        if cfg.get("d_pillar", False):
            k.cyl(f"DPillar_{tag}", bl_edge(0.76, side), rf_edge(0.76, side), 0.030, 0.026, 10, "black")
        # Door Window Sill Weatherstrip & Wing Mirror
        k.cyl(f"WindowSill_{tag}", bl_edge(0.0, side), bl_edge(1.0, side), 0.016, 0.016, 8, "rubber")
        mp = bl_edge(0.10, side)
        k.cyl(f"MirrorStalk_{tag}", mp, mp + mathutils.Vector((side * 0.18, 0.04, 0.05)), 0.016, 0.012, 8, "black")
        k.box(f"MirrorCap_{tag}", mp.x + side * 0.21, mp.y + 0.05, mp.z + 0.06, 0.14, 0.10, 0.08, roof_mat, bevel=0.022)
        # Door Handles
        k.box(f"DoorHandleF_{tag}", side * (hw_y(0.0) * 0.98), -0.05, z_belt - 0.10, 0.03, 0.14, 0.028, "chrome", bevel=0.006)
        if not cfg.get("two_door", False):
            k.box(f"DoorHandleR_{tag}", side * (hw_y(0.8) * 0.98), 0.72, z_belt - 0.08, 0.03, 0.14, 0.028, "chrome", bevel=0.006)
        # Police White Doors Livery Panels!
        if cfg.get("police_white_doors", False):
            k.box(f"PoliceDoorPanel_{tag}", side * (hw_y(0.1) * 0.995), 0.15, 0.5 * (z_bot + z_belt) + 0.02,
                  0.028, 1.82, (z_belt - z_bot) * 0.86, "white", bevel=0.006)

    # Interior dark tub (tucked strictly inside greenhouse)
    k.box("Cabin_Interior", 0.0, 0.5 * (y_ws_top + y_rf_end), z_belt - 0.05, W_max * 1.15, abs(y_rf_end - y_ws_top) * 0.85, 0.34, "rubber", bevel=0.04)

    # E. Front Fascia: Honeycomb Grille, Chrome Surround, Bumpers & LED Headlights
    z_gr = z_bot + (z_sh(-hL) - z_bot) * 0.54
    h_gr = (z_sh(-hL) - z_bot) * 0.44
    k.box("Front_Grille_Mesh",   0.0, -hL + 0.01, z_gr, W_max * 1.18, 0.06, h_gr, "grille", bevel=0.006, uv_scale=4.2)
    k.box("Front_Grille_Chrome", 0.0, -hL - 0.005, z_gr + h_gr * 0.46, W_max * 1.22, 0.04, 0.026, "chrome", bevel=0.006)
    k.box("Front_Grille_ChromeB",0.0, -hL - 0.005, z_gr - h_gr * 0.46, W_max * 1.22, 0.04, 0.026, "chrome", bevel=0.006)
    k.box("Front_Lower_Bumper",  0.0, -hL + 0.04, z_bot + 0.07, W_max * 1.84, 0.18, 0.13, "rubber", bevel=0.02)
    k.box("Rear_Lower_Bumper",   0.0,  hL - 0.04, z_bot + 0.09, W_max * 1.84, 0.18, 0.14, "rubber", bevel=0.02)
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        k.box(f"Headlight_Bezel_{tag}", side * W_max * 0.72, -hL + 0.04, z_gr + 0.04, 0.34, 0.10, 0.13, "black", bevel=0.015)
        k.box(f"Headlight_LED_{tag}",   side * W_max * 0.72, -hL + 0.01, z_gr + 0.04, 0.28, 0.06, 0.08, "head_led", bevel=0.01)
        k.box(f"Taillight_Bezel_{tag}", side * W_max * 0.72,  hL - 0.03, z_sh(hL) - 0.12, 0.38, 0.09, 0.14, "black", bevel=0.015)
        k.box(f"Taillight_LED_{tag}",   side * W_max * 0.72,  hL - 0.005, z_sh(hL) - 0.12, 0.32, 0.05, 0.085, "tail_led", bevel=0.008)
        k.cyl(f"Exhaust_{tag}", (side * 0.56, hL - 0.16, z_bot + 0.07), (side * 0.56, hL + 0.04, z_bot + 0.07), 0.042, 0.042, 14, "chrome")
        k.box(f"SideSkirt_{tag}", side * (W_max * 0.94), 0.0, z_bot + 0.03, 0.12, 1.86, 0.06, "rubber", bevel=0.008)

    # F. Special Venue Equipment (SUV Roof Rails / Muscle Wing / Police Push-Bar & LED Lightbar!)
    if cfg.get("roof_rails", False):
        for side in (-1.0, +1.0):
            tag = "R" if side > 0 else "L"
            k.cyl(f"RoofRack_{tag}", (side * W_max * 0.58, y_ws_top + 0.15, z_roof + 0.055),
                  (side * W_max * 0.58, y_rf_end - 0.10, z_roof + 0.055), 0.022, 0.022, 10, "chrome")
            for py in (y_ws_top + 0.22, 0.5 * (y_ws_top + y_rf_end), y_rf_end - 0.16):
                k.cyl(f"RackFoot_{tag}_{py:.1f}", (side * W_max * 0.58, py, z_roof - 0.01),
                      (side * W_max * 0.58, py, z_roof + 0.055), 0.018, 0.016, 8, "black")
        for side in (-1.0, +1.0):
            k.box(f"RunningBoard_{int(side)}", side * (W_max * 1.03), 0.0, z_bot + 0.01, 0.18, 1.92, 0.045, "chrome", bevel=0.008)

    if cfg.get("muscle_wing", False):
        k.box("Rear_Lip_Spoiler", 0.0, hL - 0.06, z_sh(hL) + 0.06, W_max * 1.72, 0.18, 0.045, "carbon", bevel=0.008, rot=(-0.14, 0, 0))
        for side in (-1.0, +1.0):
            k.cyl(f"Exhaust2_{int(side)}", (side * 0.67, hL - 0.16, z_bot + 0.07), (side * 0.67, hL + 0.04, z_bot + 0.07), 0.040, 0.040, 14, "chrome")

    if cfg.get("police_gear", False):
        # Heavy Steel RAM Push-Bumper Bar
        for side in (-1.0, +1.0):
            k.box(f"PushBar_Post_{int(side)}", side * 0.44, -hL - 0.09, z_gr + 0.02, 0.065, 0.16, 0.46, "rubber", bevel=0.010)
        k.cyl("PushBar_Top", (-0.50, -hL - 0.15, z_gr + 0.18), (0.50, -hL - 0.15, z_gr + 0.18), 0.028, 0.028, 12, "gunmetal")
        k.cyl("PushBar_Bot", (-0.50, -hL - 0.15, z_gr - 0.08), (0.50, -hL - 0.15, z_gr - 0.08), 0.028, 0.028, 12, "gunmetal")
        # Aerodynamic Rooftop Red/White/Blue Glowing LED Police Lightbar!
        ylb = 0.5 * (y_ws_top + y_rf_end) - 0.15
        zlb = z_roof + 0.085
        k.box("Lightbar_Base",    0.0,   ylb, zlb - 0.04, 1.18, 0.24, 0.04, "black", bevel=0.006)
        k.box("Lightbar_Red_L",  -0.36,  ylb, zlb,        0.44, 0.20, 0.085, "tail_led", bevel=0.012)
        k.box("Lightbar_White_C", 0.0,   ylb, zlb,        0.26, 0.20, 0.085, "head_led", bevel=0.012)
        k.box("Lightbar_Blue_R",  0.36,  ylb, zlb,        0.44, 0.20, 0.085, "blue_led", bevel=0.012)
        # Twin Chrome A-Pillar Spotlights + Whip Antenna
        for side in (-1.0, +1.0):
            sp = ap_edge(0.18, side)
            k.cyl(f"Spotlight_{int(side)}", sp + mathutils.Vector((side * 0.06, -0.02, 0.0)),
                  sp + mathutils.Vector((side * 0.06, -0.12, 0.0)), 0.065, 0.055, 14, "chrome")
        k.cyl("Police_Antenna", (0.45, hL - 0.35, z_sh(hL - 0.35)), (0.45, hL - 0.35, z_roof + 0.55), 0.008, 0.004, 6, "black")

    p_wheels = [(w_glb, wx, wy, wz, w_scale) for (wx, wy, wz) in wheel_hubs]
    return k.export_and_verify(
        cfg["name"],
        os.path.join(VEH_DIR, f"{cfg['name']}.glb"),
        os.path.join(SRC_DIR, f"{cfg['name']}.blend"),
        preview_wheels=p_wheels,
        render_sheet=True,
    )

# ---------------------------------------------------------------------------
# 7. Crew-Cab 4x4 Pickup Truck (5.50m, TRUE Open Cargo Bed + Separate Hood!)
# ---------------------------------------------------------------------------
def build_pickup_truck():
    k = PbrKit(preview_paint_rgb=(0.14, 0.38, 0.22))
    L, hL = 5.50, 2.75
    W = 1.03
    z_bot, z_belt, z_roof = 0.36, 1.24, 1.94
    hubs = [(0.98, -1.68, 0.46), (-0.98, -1.68, 0.46), (0.98, 1.68, 0.46), (-0.98, 1.68, 0.46)]
    arch_r = 0.525

    # Front Engine Bay & Cab Lower Body (y in [-2.70, +0.42]) + Hollow Open Bed Walls (y in [+0.45, +2.72])
    body_bm = bmesh.new()
    bmesh.ops.create_cube(body_bm, size=1.0)
    bmesh.ops.scale(body_bm, vec=(W * 2.0, 5.42, z_belt - z_bot), verts=body_bm.verts)
    bmesh.ops.bevel(body_bm, geom=list(body_bm.edges), offset=0.05, segments=2, affect='EDGES', clamp_overlap=True)
    bmesh.ops.translate(body_bm, vec=(0.0, 0.01, 0.5 * (z_bot + z_belt)), verts=body_bm.verts)
    body = k.finalize("Body_Chassis", body_bm, "paint", uv_scale=0.8, smooth=True, sharp_deg=180.0, triangulate=False)

    # Boolean-carve the OPEN CARGO BED (y in [0.58, 2.58], x in [-0.84, +0.84], z in [0.76, 1.40])!
    bed_cut = bmesh.new()
    bmesh.ops.create_cube(bed_cut, size=1.0)
    bmesh.ops.scale(bed_cut, vec=(1.68, 2.02, 0.65), verts=bed_cut.verts)
    bmesh.ops.translate(bed_cut, vec=(0.0, 1.59, 1.08), verts=bed_cut.verts)
    cm = bpy.data.meshes.new("_BedCut"); bed_cut.to_mesh(cm); bed_cut.free()
    co = bpy.data.objects.new("_BedCut", cm); bpy.context.collection.objects.link(co)
    bpy.context.view_layer.objects.active = body
    md = body.modifiers.new("BedBool", 'BOOLEAN'); md.operation = 'DIFFERENCE'; md.solver = 'EXACT'; md.object = co
    bpy.ops.object.modifier_apply(modifier=md.name)
    bpy.data.objects.remove(co, do_unlink=True); bpy.data.meshes.remove(cm)

    k.cut_wheel_arches(body, "paint", hubs, arch_r, cut_depth=0.82, low_cut_z=0.10)
    k.add_wheel_wells(hubs, arch_r, W * 0.96, 0.58, min_z=0.38)

    # Spray-in Matte Rubber Bedliner Floor & Ribbed Bed Deck + Separate Tailgate
    k.box("Bedliner_Floor", 0.0, 1.59, 0.77, 1.66, 2.00, 0.04, "rubber", bevel=0.005)
    for rx in (-0.65, -0.39, -0.13, 0.13, 0.39, 0.65):
        k.box(f"BedRib_{rx:+.2f}", rx, 1.59, 0.795, 0.06, 1.94, 0.022, "rubber", bevel=0.003)
    k.box("Tailgate_Panel", 0.0, 2.68, 1.00, 1.76, 0.10, 0.48, "paint", bevel=0.012)
    k.box("Tailgate_Handle", 0.0, 2.74, 1.15, 0.24, 0.03, 0.05, "chrome", bevel=0.006)

    # Separate Sculpted Hood_Bonnet + Dark Shut-Line!
    k.box("Hood_Shutline", 0.0, -1.94, z_belt - 0.01, 1.64, 1.48, 0.04, "rubber", bevel=0.005)
    k.box("Hood_Bonnet",   0.0, -1.94, z_belt + 0.03, 1.58, 1.44, 0.065, "hood", bevel=0.025)
    k.box("Hood_Bulge",    0.0, -1.90, z_belt + 0.07, 0.74, 1.12, 0.045, "hood", bevel=0.018)

    # Crew Cab Greenhouse (y in [-1.18, +0.44]) with Coons Glass & Roof
    def ap(tz, s): return mathutils.Vector((s * (0.94 - 0.12 * tz), -1.16 + 0.44 * tz, z_belt + (z_roof - z_belt) * tz))
    def bp(tz, s): return mathutils.Vector((s * (0.94 - 0.12 * tz),  0.42 - 0.06 * tz, z_belt + (z_roof - z_belt) * tz))
    def rf(tu, s): return ap(1.0, s).lerp(bp(1.0, s), tu)
    def bl(tu, s): return ap(0.0, s).lerp(bp(0.0, s), tu)

    k.coons_patch("Windshield_Front", lambda u: ap(0,-1).lerp(ap(0,1),u), lambda u: ap(1,-1).lerp(ap(1,1),u),
                  lambda v: ap(v,-1), lambda v: ap(v,1), "glass", crown_vec=(0,-0.03,0.01))
    k.coons_patch("Cab_Rear_Glass",   lambda u: bp(0,-1).lerp(bp(0,1),u), lambda u: bp(1,-1).lerp(bp(1,1),u),
                  lambda v: bp(v,-1), lambda v: bp(v,1), "glass", crown_vec=(0,0.01,0))
    k.coons_patch("Roof_Panel",       lambda u: ap(1,-1).lerp(ap(1,1),u), lambda u: bp(1,-1).lerp(bp(1,1),u),
                  lambda v: rf(v,-1), lambda v: rf(v,1), "paint", crown_vec=(0,0,0.025), thickness=-0.026)
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        k.coons_patch(f"Side_Win_{tag}", lambda u,s=side: bl(u,s), lambda u,s=side: rf(u,s),
                      lambda v,s=side: ap(v,s), lambda v,s=side: bp(v,s), "glass", crown_vec=(side*0.015,0,0))
        k.cyl(f"APillar_{tag}", ap(0,side), ap(1,side), 0.038, 0.032, 10, "paint")
        k.cyl(f"CPillar_{tag}", bp(0,side), bp(1,side), 0.055, 0.045, 10, "paint")
        k.cyl(f"BPillar_{tag}", bl(0.50,side), rf(0.50,side), 0.038, 0.032, 10, "black")
        k.cyl(f"RoofRail_{tag}", ap(1,side), bp(1,side), 0.030, 0.030, 10, "paint")
        k.box(f"SideStep_{tag}", side * 1.07, -0.35, z_bot + 0.02, 0.16, 1.95, 0.045, "chrome", bevel=0.008)
        k.box(f"Mirror_{tag}", side * 1.15, -0.92, z_belt + 0.14, 0.16, 0.12, 0.18, "black", bevel=0.018)
        k.cyl(f"MirrorArm_{tag}", (side*0.95, -0.95, z_belt+0.10), (side*1.12, -0.92, z_belt+0.14), 0.016, 0.014, 8, "black")
        k.box(f"Headlight_{tag}", side * 0.78, -2.72, 0.96, 0.34, 0.08, 0.24, "head_led", bevel=0.012)
        k.box(f"Taillight_{tag}", side * 0.90,  2.73, 1.02, 0.18, 0.08, 0.34, "tail_led", bevel=0.012)

    # Heavy Chrome Truck Grille, Front Bull-Bar & Chrome Bumpers
    k.box("Truck_Grille_Mesh", 0.0, -2.72, 0.94, 1.24, 0.08, 0.44, "grille", bevel=0.01, uv_scale=3.8)
    for bz in (0.76, 0.94, 1.12):
        k.box(f"GrilleBar_{bz:.2f}", 0.0, -2.74, bz, 1.28, 0.05, 0.035, "chrome", bevel=0.006)
    k.box("Front_Bumper_Chrome", 0.0, -2.74, 0.56, 2.04, 0.18, 0.22, "chrome", bevel=0.025)
    k.box("Rear_Bumper_Chrome",  0.0,  2.74, 0.56, 2.04, 0.18, 0.20, "chrome", bevel=0.025)
    k.cyl("BullBar_Top", (-0.58, -2.84, 1.08), (0.58, -2.84, 1.08), 0.032, 0.032, 12, "chrome")
    for side in (-1.0, +1.0):
        k.cyl(f"BullBar_Leg_{int(side)}", (side*0.52, -2.82, 0.58), (side*0.56, -2.84, 1.08), 0.032, 0.032, 12, "chrome")
    k.box("Cab_Interior", 0.0, -0.35, z_belt + 0.10, 1.48, 1.24, 0.48, "rubber", bevel=0.04)

    return k.export_and_verify(
        "pickup_truck", os.path.join(VEH_DIR, "pickup_truck.glb"), os.path.join(SRC_DIR, "pickup_truck.blend"),
        preview_wheels=[(TRK_W_GLB, wx, wy, wz, 1.0) for (wx, wy, wz) in hubs], render_sheet=True
    )

# ---------------------------------------------------------------------------
# 8. 6-Wheel Cab-Over Commercial Box Truck (7.40m, 6x truck_wheel.glb!)
# ---------------------------------------------------------------------------
def build_box_truck():
    k = PbrKit(preview_paint_rgb=(0.18, 0.36, 0.62))
    hubs = [
        (1.08, -2.35, 0.48), (-1.08, -2.35, 0.48),
        (1.08,  1.45, 0.48), (-1.08,  1.45, 0.48),
        (1.08,  2.55, 0.48), (-1.08,  2.55, 0.48),
    ]

    # Heavy Steel Chassis Frame Rails spanning full length (z_min = 0.40m -> vehicles.cfg y_offset = 0.40!)
    for side in (-1.0, +1.0):
        k.box(f"FrameRail_{int(side)}", side * 0.48, 0.05, 0.62, 0.14, 6.80, 0.24, "gunmetal", bevel=0.01)
        k.cyl(f"FuelTank_{int(side)}", (side * 0.88, -0.80, 0.68), (side * 0.88, 0.25, 0.68), 0.24, 0.24, 16, "chrome")

    # Cab-Over Forward Cabin (y in [-3.68, -1.68], fleet-tinted clearcoat paint!)
    cab_bm = bmesh.new()
    bmesh.ops.create_cube(cab_bm, size=1.0)
    bmesh.ops.scale(cab_bm, vec=(2.28, 1.96, 1.88), verts=cab_bm.verts)
    bmesh.ops.bevel(cab_bm, geom=list(cab_bm.edges), offset=0.08, segments=2, affect='EDGES', clamp_overlap=True)
    bmesh.ops.translate(cab_bm, vec=(0.0, -2.68, 1.56), verts=cab_bm.verts)
    cab = k.finalize("Truck_Cab", cab_bm, "paint", uv_scale=0.8, smooth=True, sharp_deg=180.0, triangulate=False)
    k.cut_wheel_arches(cab, "paint", hubs[:2], 0.56, cut_depth=0.84, low_cut_z=0.10)
    k.add_wheel_wells(hubs[:2], 0.56, 1.08, 0.62, min_z=0.44)

    # Cab Glass, Aerodynamic Roof Wind Deflector, Grille, Bumper, Headlights & Tall Mirrors
    k.box("Cab_Windshield", 0.0, -3.65, 1.96, 2.02, 0.06, 0.78, "glass", bevel=0.015, rot=(0.08, 0, 0))
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        k.box(f"Cab_SideWin_{tag}", side * 1.13, -2.58, 1.96, 0.05, 1.18, 0.74, "glass", bevel=0.01)
        k.box(f"Cab_Mirror_{tag}",  side * 1.32, -3.38, 1.95, 0.14, 0.10, 0.42, "black", bevel=0.015)
        k.cyl(f"Cab_MirrorArm_{tag}", (side*1.12, -3.42, 2.10), (side*1.30, -3.38, 2.10), 0.016, 0.016, 8, "chrome")
        k.cyl(f"Cab_MirrorArmB_{tag}",(side*1.12, -3.42, 1.78), (side*1.30, -3.38, 1.78), 0.016, 0.016, 8, "chrome")
        k.box(f"Cab_Headlight_{tag}", side * 0.86, -3.67, 1.02, 0.34, 0.06, 0.22, "head_led", bevel=0.01)
    k.box("Cab_Grille",  0.0, -3.67, 1.16, 1.48, 0.06, 0.46, "grille", bevel=0.01, uv_scale=4.0)
    k.box("Cab_Bumper",  0.0, -3.68, 0.66, 2.34, 0.20, 0.26, "rubber", bevel=0.025)
    # Sleek Aerodynamic Wedge Wind Deflector Fairing rising smoothly from front cab roof to cargo box top!
    f_pts = []
    for i in range(8):
        t = i / 7.0
        y = -3.45 + 1.92 * t
        z = 2.48 + 0.84 * (t ** 0.78)
        w = 1.06 + 0.12 * t
        f_pts.append([(-w, y, 2.46), (-w, y, z), (0.0, y, z + 0.04), (w, y, z), (w, y, 2.46)])
    k.grid("Roof_Fairing", f_pts, "white", uv_scale=1.0, thickness=-0.04, smooth=True)

    # Ribbed Commercial Insulated Aluminum Cargo Box (y in [-1.52, +3.68], z in [1.04, 3.35])
    k.box("Cargo_Box_Main", 0.0, 1.08, 2.18, 2.48, 5.18, 2.28, "white", bevel=0.04)
    # Exterior vertical aluminum panel ribs + chrome corner extrusions
    for ry in (-1.20, -0.45, 0.30, 1.05, 1.80, 2.55, 3.30):
        for side in (-1.0, +1.0):
            k.box(f"BoxRib_{int(side)}_{ry:.1f}", side * 1.245, ry, 2.18, 0.025, 0.045, 2.20, "chrome", bevel=0.004)
    # Rear Roll-Up Shutter Door, ICC Steel Underride Bumper, Taillights & Clearance Markers
    k.box("Rear_Shutter_Door", 0.0, 3.68, 2.14, 2.16, 0.04, 2.02, "chrome", bevel=0.01)
    k.box("Rear_ICC_Bumper",   0.0, 3.65, 0.56, 2.32, 0.14, 0.14, "gunmetal", bevel=0.01)
    for side in (-1.0, +1.0):
        k.box(f"ICC_Post_{int(side)}",  side * 0.85, 3.62, 0.82, 0.10, 0.12, 0.44, "gunmetal", bevel=0.008)
        k.box(f"Rear_Tail_{int(side)}", side * 0.98, 3.69, 1.12, 0.32, 0.05, 0.14, "tail_led", bevel=0.008)
        k.box(f"Amber_Top_{int(side)}", side * 1.12, -1.52, 3.24, 0.14, 0.06, 0.07, "amber_led", bevel=0.008)
        k.box(f"Mudflap_{int(side)}",   side * 1.08, 3.16, 0.62, 0.42, 0.03, 0.44, "rubber", bevel=0.004)

    return k.export_and_verify(
        "box_truck", os.path.join(VEH_DIR, "box_truck.glb"), os.path.join(SRC_DIR, "box_truck.blend"),
        preview_wheels=[(TRK_W_GLB, wx, wy, wz, 1.05) for (wx, wy, wz) in hubs], render_sheet=True
    )

# ---------------------------------------------------------------------------
# 9. Type-I Heavy-Duty EMS Rescue Ambulance (5.80m, 4x truck_wheel.glb!)
# ---------------------------------------------------------------------------
def build_ambulance():
    k = PbrKit(preview_paint_rgb=(0.95, 0.96, 0.98))
    hubs = [(1.05, -1.75, 0.44), (-1.05, -1.75, 0.44), (1.05, 1.75, 0.44), (-1.05, 1.75, 0.44)]

    # Heavy Truck Cab (y in [-2.88, -0.82], gloss white with separate hood!)
    cbm = bmesh.new()
    bmesh.ops.create_cube(cbm, size=1.0)
    bmesh.ops.scale(cbm, vec=(2.14, 2.04, 1.02), verts=cbm.verts)
    bmesh.ops.bevel(cbm, geom=list(cbm.edges), offset=0.06, segments=2, affect='EDGES', clamp_overlap=True)
    bmesh.ops.translate(cbm, vec=(0.0, -1.86, 0.88), verts=cbm.verts)
    cab = k.finalize("EMS_Cab_Lower", cbm, "white", uv_scale=0.8, smooth=True, sharp_deg=180.0, triangulate=False)
    k.cut_wheel_arches(cab, "white", hubs[:2], 0.51, cut_depth=0.82, low_cut_z=0.10)
    k.add_wheel_wells(hubs[:2], 0.51, 1.04, 0.60, min_z=0.38)

    # Separate EMS Hood, Cab Greenhouse, Chrome Grille & Heavy Front Bumper
    k.box("Hood_Shutline", 0.0, -2.26, 1.38, 1.62, 1.18, 0.04, "rubber", bevel=0.004)
    k.box("Hood_Bonnet",   0.0, -2.26, 1.42, 1.56, 1.14, 0.06, "white", bevel=0.025)
    k.box("Cab_Roof",      0.0, -1.24, 2.04, 1.94, 0.92, 0.08, "white", bevel=0.025)
    k.box("Cab_Windshield",0.0, -1.68, 1.72, 1.84, 0.06, 0.66, "glass", bevel=0.012, rot=(0.30, 0, 0))
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        k.box(f"Cab_SideWin_{tag}", side * 0.98, -1.26, 1.72, 0.06, 0.78, 0.58, "glass", bevel=0.01)
        k.cyl(f"Cab_APillar_{tag}", (side*0.95, -1.78, 1.38), (side*0.92, -1.58, 2.02), 0.04, 0.036, 10, "white")
        k.box(f"Cab_Mirror_{tag}",  side * 1.18, -1.62, 1.62, 0.14, 0.10, 0.26, "black", bevel=0.015)
        k.box(f"Headlight_{tag}",   side * 0.80, -2.87, 1.00, 0.34, 0.06, 0.22, "head_led", bevel=0.01)
    k.box("EMS_Grille", 0.0, -2.87, 1.00, 1.22, 0.06, 0.44, "grille", bevel=0.01, uv_scale=4.0)
    k.box("EMS_Front_Bumper", 0.0, -2.89, 0.56, 2.18, 0.18, 0.22, "chrome", bevel=0.025)

    # Modular Medical Rescue Box (y in [-0.82, +2.86], z in [0.46, 2.58]) with rear wheel arches!
    mbm = bmesh.new()
    bmesh.ops.create_cube(mbm, size=1.0)
    bmesh.ops.scale(mbm, vec=(2.36, 3.68, 2.12), verts=mbm.verts)
    bmesh.ops.bevel(mbm, geom=list(mbm.edges), offset=0.05, segments=2, affect='EDGES', clamp_overlap=True)
    bmesh.ops.translate(mbm, vec=(0.0, 1.02, 1.52), verts=mbm.verts)
    mbox = k.finalize("EMS_Medical_Box", mbm, "white", uv_scale=0.8, smooth=True, sharp_deg=180.0, triangulate=False)
    k.cut_wheel_arches(mbox, "white", hubs[2:], 0.51, cut_depth=0.88, low_cut_z=0.10)
    k.add_wheel_wells(hubs[2:], 0.51, 1.15, 0.65, min_z=0.38)

    # Bold Crimson EMS Livery Stripes, Side Medical Crosses, Rear Medical Doors & Wrap-Around LED Strobes!
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        k.box(f"EMS_Stripe_{tag}", side * 1.185, 1.02, 1.24, 0.025, 3.62, 0.24, "red", bevel=0.004)
        k.box(f"EMS_CrossH_{tag}", side * 1.19,  0.55, 1.92, 0.025, 0.66, 0.20, "red", bevel=0.004)
        k.box(f"EMS_CrossV_{tag}", side * 1.19,  0.55, 1.92, 0.025, 0.20, 0.66, "red", bevel=0.004)
        k.box(f"Side_Strobe_{tag}", side * 1.19, 1.02, 2.46, 0.04, 1.80, 0.11, "tail_led", bevel=0.01)
        k.box(f"Rear_DoorWin_{tag}", side * 0.44, 2.87, 1.82, 0.62, 0.04, 0.68, "glass", bevel=0.01)
        k.box(f"Rear_Tail_{tag}",    side * 0.96, 2.87, 0.98, 0.22, 0.05, 0.34, "tail_led", bevel=0.01)
    k.box("Rear_DoorSeam", 0.0, 2.87, 1.48, 0.03, 0.04, 1.84, "rubber", bevel=0.003)
    k.box("Rear_StepBumper", 0.0, 2.90, 0.52, 2.26, 0.22, 0.14, "chrome", bevel=0.015)
    # Front Box-Overhang Wrap-Around Red/White LED Emergency Lightbar + Rear Roof Lightbar!
    k.box("Front_EMS_Bar_L", -0.68, -0.85, 2.44, 0.62, 0.12, 0.16, "tail_led", bevel=0.015)
    k.box("Front_EMS_Bar_C",  0.00, -0.85, 2.44, 0.58, 0.12, 0.16, "head_led", bevel=0.015)
    k.box("Front_EMS_Bar_R",  0.68, -0.85, 2.44, 0.62, 0.12, 0.16, "tail_led", bevel=0.015)
    k.box("Rear_EMS_Bar",     0.00,  2.87, 2.46, 2.02, 0.10, 0.14, "tail_led", bevel=0.012)

    return k.export_and_verify(
        "ambulance", os.path.join(VEH_DIR, "ambulance.glb"), os.path.join(SRC_DIR, "ambulance.blend"),
        preview_wheels=[(TRK_W_GLB, wx, wy, wz, 0.96) for (wx, wy, wz) in hubs], render_sheet=True
    )

# ---------------------------------------------------------------------------
# 10 & 11. Offshore V-Hull Speedboat (6.60m) & Harbor Police Patrol Boat (7.80m)
# ---------------------------------------------------------------------------
def build_boat(name, length, half_w, is_patrol=False):
    k = PbrKit(preview_paint_rgb=(0.82, 0.10, 0.08) if not is_patrol else (0.10, 0.28, 0.58))
    hL = length * 0.5

    # A. Sharp-Chined Deep-V Fiberglass Hull Loft (bow at -hL, stern transom at +hL)
    ys = [-hL + length * i / 36 for i in range(37)]
    def bw(y):
        t = clamp((y + hL) / length, 0.0, 1.0)
        return half_w * (math.sin(min(t * 1.45, 1.0) * math.pi * 0.5) ** 0.72) * (1.0 - 0.10 * smoothstep(0.75, 1.0, t))
    def z_keel(y):
        t = clamp((y + hL) / length, 0.0, 1.0)
        return 0.14 + 0.55 * ((1.0 - smoothstep(0.0, 0.28, t)) ** 1.6)
    def z_gunwale(y):
        t = clamp((y + hL) / length, 0.0, 1.0)
        return (1.28 if is_patrol else 1.06) - 0.18 * (t ** 0.85)

    bm = bmesh.new()
    rings = []
    for y in ys:
        w = max(0.03, bw(y)); zk = z_keel(y); zg = z_gunwale(y)
        zc = zk + (zg - zk) * 0.42
        pts = [
            (0.0, y, zk), (w * 0.62, y, zc), (w, y, zg), (w * 0.86, y, zg + 0.04),
            (-w * 0.86, y, zg + 0.04), (-w, y, zg), (-w * 0.62, y, zc)
        ]
        rings.append([bm.verts.new(p) for p in pts])
    m = len(rings[0])
    for i in range(len(rings) - 1):
        for j in range(m):
            jn = (j + 1) % m
            bm.faces.new((rings[i][j], rings[i][jn], rings[i + 1][jn], rings[i + 1][j]))
    # Close bow & stern transom
    bc = bm.verts.new((0.0, -hL - 0.05, z_gunwale(-hL) - 0.12))
    sc = bm.verts.new((0.0,  hL, 0.5 * (z_keel(hL) + z_gunwale(hL))))
    for j in range(m):
        jn = (j + 1) % m
        bm.faces.new((bc, rings[0][jn], rings[0][j]))
        bm.faces.new((sc, rings[-1][j], rings[-1][jn]))
    k.finalize("Boat_Hull", bm, "white", uv_scale=0.6, smooth=True, sharp_deg=42.0)

    # B. Hull-Conforming Tapered Foredeck, Varnished Teak Cockpit Deck, Side Stripes & Rub-Rails (ZERO overhang!)
    fd_pts = []
    for i in range(12):
        t = i / 11.0
        y = (-hL + 0.10) + ((-0.45) - (-hL + 0.10)) * t
        w = max(0.05, bw(y) * 0.84)
        zg = z_gunwale(y) + 0.02
        fd_pts.append([(-w, y, zg), (-w * 0.5, y, zg + 0.04), (0.0, y, zg + 0.06), (w * 0.5, y, zg + 0.04), (w, y, zg)])
    k.grid("Foredeck_Cap", fd_pts, "blue" if is_patrol else "paint", uv_scale=0.8, thickness=-0.04, smooth=True)

    tk_pts = []
    for i in range(10):
        t = i / 9.0
        y = -0.45 + (hL - 0.25 - (-0.45)) * t
        w = bw(y) * 0.78
        zd = z_gunwale(y) - 0.18
        tk_pts.append([(-w, y, zd), (0.0, y, zd), (w, y, zd)])
    k.grid("Cockpit_Teak_Deck", tk_pts, "wood", uv_scale=1.6, thickness=-0.05, smooth=True)

    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        st_pts = []
        for i in range(16):
            t = i / 15.0
            y = (-hL + 0.35) + (hL - 0.08 - (-hL + 0.35)) * t
            w = bw(y) * 0.995
            zg = z_gunwale(y)
            st_pts.append([(side * w, y, zg - 0.22), (side * (w + 0.02), y, zg - 0.06)])
        k.grid(f"Hull_Stripe_{tag}", st_pts, "blue" if is_patrol else "paint", uv_scale=0.8, thickness=-0.03, smooth=True)
        if is_patrol:
            rr_pts = []
            for i in range(16):
                t = i / 15.0
                y = (-hL + 0.25) + (hL - 0.05 - (-hL + 0.25)) * t
                w = bw(y) * 1.02
                zg = z_gunwale(y)
                rr_pts.append([(side * w, y, zg - 0.05), (side * (w + 0.05), y, zg), (side * w, y, zg + 0.05)])
            k.grid(f"RubRail_{tag}", rr_pts, "rubber", uv_scale=1.5, thickness=-0.04, smooth=True)
        # Brushed Stainless Bow Safety Rails hugging exact hull curve
        k.cyl(f"BowRail_{tag}", (side * 0.12, -hL + 0.30, z_gunwale(-hL) + 0.14),
              (side * bw(-0.40) * 0.80, -0.40, z_gunwale(-0.40) + 0.18), 0.020, 0.020, 8, "chrome")
        k.cyl(f"RailPost1_{tag}", (side * bw(-hL * 0.50) * 0.72, -hL * 0.50, z_gunwale(-hL * 0.50)),
              (side * bw(-hL * 0.50) * 0.72, -hL * 0.50, z_gunwale(-hL * 0.50) + 0.17), 0.015, 0.015, 8, "chrome")
        k.cyl(f"RailPost2_{tag}", (side * bw(-0.40) * 0.80, -0.40, z_gunwale(-0.40)),
              (side * bw(-0.40) * 0.80, -0.40, z_gunwale(-0.40) + 0.18), 0.015, 0.015, 8, "chrome")

    # C. Cockpit Windshield / Patrol Wheelhouse Cabin
    if not is_patrol:
        # Swept Tinted Marine Windshield + Chrome Frame + Twin Helm Bolster Seats + Steering Console
        k.box("Marine_Windshield_F", 0.0, -0.58, 1.32, half_w * 1.50, 0.06, 0.52, "glass", bevel=0.015, rot=(0.58, 0, 0))
        k.box("Windshield_Frame_Top",0.0, -0.44, 1.54, half_w * 1.54, 0.06, 0.045, "chrome", bevel=0.01)
        for side in (-1.0, +1.0):
            k.box(f"Marine_Windshield_S_{int(side)}", side * half_w * 0.75, -0.10, 1.28, 0.05, 0.86, 0.42, "glass", bevel=0.01)
            k.box(f"HelmSeat_{int(side)}", side * 0.42, 0.45, 1.04, 0.46, 0.48, 0.62, "white", bevel=0.06)
            k.box(f"SeatAccent_{int(side)}", side * 0.42, 0.45, 1.28, 0.44, 0.14, 0.24, "red", bevel=0.03)
        k.box("Helm_Console", 0.0, -0.25, 1.05, half_w * 1.36, 0.52, 0.44, "black", bevel=0.04)
        k.cyl("Steering_Wheel", (0.42, -0.02, 1.18), (0.42, 0.08, 1.24), 0.16, 0.16, 16, "chrome")
        k.box("Rear_Sunpad", 0.0, 2.05, 1.02, half_w * 1.46, 1.15, 0.34, "white", bevel=0.06)
    else:
        # Armored Harbor Police Enclosed Wheelhouse Cabin + Strobe Bar + Radar Mast!
        k.box("Wheelhouse_Lower", 0.0, 0.15, 1.42, half_w * 1.48, 2.45, 0.62, "white", bevel=0.04)
        k.box("Wheelhouse_Glass", 0.0, 0.12, 1.98, half_w * 1.40, 2.15, 0.58, "glass", bevel=0.03)
        k.box("Wheelhouse_Roof",  0.0, 0.20, 2.34, half_w * 1.54, 2.65, 0.14, "white", bevel=0.03)
        k.box("Patrol_Stripe_B",  0.0, 0.15, 1.34, half_w * 1.50, 2.46, 0.16, "blue", bevel=0.01)
        # Rooftop Glowing Blue/Red Police Lightbar + Radar Arch & Dome
        k.box("Patrol_Bar_L", -0.45, -0.45, 2.48, 0.55, 0.22, 0.12, "blue_led", bevel=0.015)
        k.box("Patrol_Bar_C",  0.00, -0.45, 2.48, 0.30, 0.22, 0.12, "head_led", bevel=0.015)
        k.box("Patrol_Bar_R",  0.45, -0.45, 2.48, 0.55, 0.22, 0.12, "tail_led", bevel=0.015)
        k.cyl("Radar_Pedestal", (0.0, 0.85, 2.40), (0.0, 0.85, 2.75), 0.12, 0.09, 12, "chrome")
        k.cyl("Radar_Dome",     (0.0, 0.85, 2.75), (0.0, 0.85, 2.98), 0.36, 0.34, 18, "white")
        k.cyl("Mast_Antenna",   (0.55, 1.10, 2.40), (0.55, 1.10, 3.65), 0.016, 0.006, 8, "chrome")

    # D. Twin Rear Outboard V6 Engines with Lower Units & 3-Blade Propellers + Nav Lights!
    for side in (-1.0, +1.0):
        ex = side * 0.44
        k.box(f"Outboard_Cowling_{int(side)}", ex, hL + 0.22, 1.18, 0.36, 0.58, 0.62, "black", bevel=0.06)
        k.box(f"Outboard_Leg_{int(side)}",     ex, hL + 0.16, 0.58, 0.14, 0.28, 0.72, "gunmetal", bevel=0.02)
        k.cyl(f"Prop_Hub_{int(side)}", (ex, hL + 0.08, 0.22), (ex, hL + 0.36, 0.22), 0.06, 0.05, 12, "chrome")
        for bi in range(3):
            ba = 2.0 * math.pi * bi / 3.0
            k.box(f"PropBlade_{int(side)}_{bi}", ex + 0.12 * math.cos(ba), hL + 0.32, 0.22 + 0.12 * math.sin(ba),
                  0.16, 0.03, 0.06, "chrome", bevel=0.004, rot=(0.35, ba, 0))
    # Port (Red) & Starboard (Cyan/Green) Navigation Lights
    k.box("Nav_Port_Red",  -half_w * 0.78, -hL * 0.55, z_gunwale(-hL*0.55) + 0.06, 0.08, 0.14, 0.06, "tail_led", bevel=0.01)
    k.box("Nav_Stbd_Grn",   half_w * 0.78, -hL * 0.55, z_gunwale(-hL*0.55) + 0.06, 0.08, 0.14, 0.06, "cyan_led", bevel=0.01)

    return k.export_and_verify(
        name, os.path.join(VEH_DIR, f"{name}.glb"), os.path.join(SRC_DIR, f"{name}.blend"),
        preview_wheels=None, render_sheet=True
    )

# ---------------------------------------------------------------------------
# Run Complete Fleet Build (11 Vehicles + Wheels; sports_car.glb already built!)
# ---------------------------------------------------------------------------
def build_all_vehicles():
    summary = []
    # 1-2. Build showroom wheels FIRST so car previews mount our brand-new Blender wheels!
    summary.append(build_wheel("car_wheel",   0.35, 0.26, is_truck=False))
    summary.append(build_wheel("truck_wheel", 0.46, 0.34, is_truck=True))

    # 3. Executive 4-Door Sedan
    summary.append(build_passenger_car({
        "name": "sedan", "length": 4.70, "half_width": 0.96, "z_sill": 0.22, "z_belt": 0.98, "z_roof": 1.46,
        "y_cowl": -0.92, "y_ws_top": -0.22, "y_rf_end": 0.88, "y_rw_bot": 1.56, "belt_slope": 0.06, "trunk_drop": 0.05,
        "wheel_hubs": [(0.88,-1.38,0.35),(-0.88,-1.38,0.35),(0.88,1.38,0.35),(-0.88,1.38,0.35)],
        "arch_r": 0.412, "preview_rgb": (0.14, 0.32, 0.62),
    }))

    # 4. Widebody V8 Muscle Car (Shaker Scoop + Fastback + Lip Wing + Quad Exhausts!)
    summary.append(build_passenger_car({
        "name": "muscle_car", "length": 4.80, "half_width": 1.00, "z_sill": 0.20, "z_belt": 0.94, "z_roof": 1.38,
        "y_cowl": -0.78, "y_ws_top": -0.05, "y_rf_end": 0.78, "y_rw_bot": 1.72, "belt_slope": 0.08, "trunk_drop": 0.04,
        "muscle_haunch": True, "shaker_scoop": True, "muscle_wing": True, "two_door": True,
        "wheel_hubs": [(0.92,-1.42,0.36),(-0.92,-1.42,0.36),(0.92,1.38,0.36),(-0.92,1.38,0.36)],
        "arch_r": 0.425, "wheel_scale": 1.04, "preview_rgb": (0.86, 0.38, 0.06),
    }))

    # 5. Full-Size Luxury Off-Road SUV (3-Row Greenhouse + Roof Rails + Running Boards!)
    summary.append(build_passenger_car({
        "name": "suv", "length": 4.85, "half_width": 1.04, "z_sill": 0.28, "z_belt": 1.16, "z_roof": 1.84,
        "y_cowl": -0.95, "y_ws_top": -0.32, "y_rf_end": 1.88, "y_rw_bot": 2.24, "belt_slope": 0.04, "trunk_drop": 0.02,
        "d_pillar": True, "roof_rails": True,
        "wheel_hubs": [(0.96,-1.45,0.39),(-0.96,-1.45,0.39),(0.96,1.45,0.39),(-0.96,1.45,0.39)],
        "arch_r": 0.455, "wheel_scale": 1.10, "preview_rgb": (0.16, 0.26, 0.22),
    }))

    # 6. Police Interceptor Cruiser (Black & White Livery + RAM Push-Bar + Glowing Red/Blue LED Lightbar!)
    summary.append(build_passenger_car({
        "name": "police_car", "length": 4.75, "half_width": 0.98, "z_sill": 0.22, "z_belt": 0.99, "z_roof": 1.48,
        "y_cowl": -0.92, "y_ws_top": -0.22, "y_rf_end": 0.90, "y_rw_bot": 1.58, "belt_slope": 0.05, "trunk_drop": 0.04,
        "body_mat": "black", "hood_mat": "black", "roof_mat": "white",
        "police_white_doors": True, "police_gear": True,
        "wheel_hubs": [(0.90,-1.38,0.35),(-0.90,-1.38,0.35),(0.90,1.38,0.35),(-0.90,1.38,0.35)],
        "arch_r": 0.415, "preview_rgb": (0.05, 0.05, 0.06),
    }))

    # 7-9. Heavy Trucks & EMS Ambulance
    summary.append(build_pickup_truck())
    summary.append(build_box_truck())
    summary.append(build_ambulance())

    # 10-11. Marine Vessels
    summary.append(build_boat("speedboat",   6.60, 1.24, is_patrol=False))
    summary.append(build_boat("patrol_boat", 7.80, 1.46, is_patrol=True))

    return summary

if __name__ == "__main__":
    result = build_all_vehicles()
