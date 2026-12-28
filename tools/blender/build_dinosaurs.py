# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Blender 5.3.1 Full-PBR Sculpted Dinosaurs for GTIP's Back-Forest Dinosaur Sanctuary:
#   1. dino_trex.glb        (Tyrannosaurus Rex — apex bipedal predator w/ sculpted jaw, teeth, ridges & counterbalanced tail)
#   2. dino_triceratops.glb (Triceratops — armored ceratopsian w/ scalloped bony frill, 3 curved ivory horns & beak)
#   3. dino_brachio.glb     (Brachiosaurus — towering sauropod w/ sweeping sky-high neck, crested head & pillar legs)
#
# Uses a dedicated 1024x1024 4x4 Prehistoric Reptile Scale / Horn / Eye PBR Atlas (Albedo, ORM, Sobel Normal),
# saves packed .blend sources under assets/models/source/, and renders 4-angle EEVEE verification contact sheets.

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
from animal_kit import AnimalKit, _catmull_rom

OUT_GLB   = os.path.join(REPO_ROOT, "assets", "models")
OUT_BLEND = os.path.join(REPO_ROOT, "assets", "models", "source")


# ---------------------------------------------------------------------------
# Dedicated 1024x1024 4x4 Prehistoric Dinosaur Reptile Scale / Horn / Eye Atlas
# ---------------------------------------------------------------------------
def _periodic_scale_voronoi(T, cells_n, seed_off=0):
    """Strictly periodic pebbled dinosaur scales (F1 dome height + F2-F1 interstitial skin creases)."""
    yy, xx = np.mgrid[0:T, 0:T].astype(np.float32)
    u, v = xx / float(T), yy / float(T)
    r = np.random.default_rng(202685 + seed_off)
    px = r.uniform(0.18, 0.82, (cells_n, cells_n)).astype(np.float32)
    py = r.uniform(0.18, 0.82, (cells_n, cells_n)).astype(np.float32)
    fx, fy = u * cells_n, v * cells_n
    ix, iy = np.floor(fx).astype(np.int32), np.floor(fy).astype(np.int32)
    d1 = np.full((T, T), 9.0, dtype=np.float32)
    d2 = np.full((T, T), 9.0, dtype=np.float32)
    for oy in (-1, 0, 1):
        ny = (iy + oy) % cells_n
        for ox in (-1, 0, 1):
            nx = (ix + ox) % cells_n
            dx = (ix + ox + px[ny, nx]) - fx
            dy = (iy + oy + py[ny, nx]) - fy
            dist = np.sqrt(dx * dx + dy * dy)
            m = dist < d1
            d2 = np.where(m, d1, np.minimum(d2, dist))
            d1 = np.where(m, dist, d1)
    edge = np.clip((d2 - d1) * 4.5, 0.0, 1.0)
    dome = np.clip(1.0 - d1 * 1.15, 0.0, 1.0) * edge
    return dome, edge


def _ensure_dino_atlas_pngs():
    alb_p = os.path.join(TEX_CACHE, "gtip_dino_pbr_16_albedo_v1.png")
    orm_p = os.path.join(TEX_CACHE, "gtip_dino_pbr_16_orm_v1.png")
    nrm_p = os.path.join(TEX_CACHE, "gtip_dino_pbr_16_normal_v1.png")
    if os.path.exists(alb_p) and os.path.exists(orm_p) and os.path.exists(nrm_p):
        return alb_p, orm_p, nrm_p

    W = H = 1024
    T = 256
    alb = np.zeros((H, W, 4), dtype=np.float32)
    orm = np.zeros((H, W, 4), dtype=np.float32)
    hgt = np.full((H, W), 0.5, dtype=np.float32)
    alb[:, :, 3] = 1.0
    orm[:, :, 3] = 1.0

    def sl(c, r):
        return slice(r * T, (r + 1) * T), slice(c * T, (c + 1) * T)

    yy, xx = np.mgrid[0:T, 0:T].astype(np.float32)
    u, v = xx / float(T), yy / float(T)

    def paint_scales(c, r, base_rgb, stripe_rgb, rough=0.66, cells=22, seed=1, stripe_freq=4.0, relief=0.34):
        sy, sx = sl(c, r)
        dome, edge = _periodic_scale_voronoi(T, cells, seed)
        # Organic mottled dorsal tiger-stripe / dappled reptile camouflage
        mottle = 0.5 + 0.30 * np.sin(v * 2.0 * math.pi * stripe_freq + np.sin(u * 2.0 * math.pi * 2.0) * 1.4) \
                     + 0.20 * np.cos(u * 2.0 * math.pi * 3.0 - v * 2.0 * math.pi * 2.0)
        mottle = np.clip((mottle - 0.32) * 2.4, 0.0, 1.0)
        for ch in range(3):
            col = base_rgb[ch] + (stripe_rgb[ch] - base_rgb[ch]) * mottle
            # Darker crevices between scales, slightly brighter crown on each pebble scale
            alb[sy, sx, ch] = np.clip(col * (0.74 + 0.36 * dome), 0.02, 0.96)
        orm[sy, sx, 0] = np.clip(0.58 + 0.42 * edge, 0.40, 1.0)
        orm[sy, sx, 1] = np.clip(rough - 0.14 * dome, 0.46, 0.88)
        orm[sy, sx, 2] = 0.02
        hgt[sy, sx]    = 0.50 + (dome - 0.45) * relief

    # Row 0: T-Rex Scales (Olive/Bronze Predator Back, Tiger Stripes, Pale Belly, Jaw Interior)
    paint_scales(0, 0, (0.24, 0.28, 0.14), (0.11, 0.12, 0.07), rough=0.64, cells=24, seed=10, stripe_freq=5.0, relief=0.38)  # trex_back
    paint_scales(1, 0, (0.42, 0.36, 0.22), (0.28, 0.26, 0.15), rough=0.68, cells=20, seed=11, stripe_freq=3.0, relief=0.30)  # trex_flank
    paint_scales(2, 0, (0.64, 0.56, 0.40), (0.50, 0.43, 0.30), rough=0.72, cells=18, seed=12, stripe_freq=2.0, relief=0.22)  # trex_belly
    paint_scales(3, 0, (0.48, 0.14, 0.14), (0.34, 0.08, 0.09), rough=0.30, cells=14, seed=13, stripe_freq=1.0, relief=0.14)  # mouth_gum

    # Row 1: Triceratops Armor (Terracotta/Slate Hide, Ornate Frill Pattern, Pale Belly, Keratin Beak)
    paint_scales(0, 1, (0.34, 0.24, 0.17), (0.18, 0.14, 0.11), rough=0.72, cells=20, seed=20, stripe_freq=4.0, relief=0.40)  # trike_body
    paint_scales(1, 1, (0.52, 0.26, 0.14), (0.20, 0.12, 0.08), rough=0.68, cells=16, seed=21, stripe_freq=6.0, relief=0.42)  # trike_frill
    paint_scales(2, 1, (0.56, 0.48, 0.36), (0.44, 0.36, 0.26), rough=0.74, cells=18, seed=22, stripe_freq=2.0, relief=0.24)  # trike_belly
    paint_scales(3, 1, (0.26, 0.22, 0.18), (0.16, 0.13, 0.10), rough=0.58, cells=14, seed=23, stripe_freq=2.0, relief=0.26)  # beak_dark

    # Row 2: Brachiosaurus Scales (Emerald-Sage Canopy Back, Dappled Gold Flank, Warm Cream Underbelly, Crest)
    paint_scales(0, 2, (0.18, 0.32, 0.22), (0.10, 0.19, 0.14), rough=0.66, cells=24, seed=30, stripe_freq=4.0, relief=0.34)  # brach_back
    paint_scales(1, 2, (0.34, 0.46, 0.28), (0.58, 0.54, 0.30), rough=0.68, cells=22, seed=31, stripe_freq=5.0, relief=0.30)  # brach_flank
    paint_scales(2, 2, (0.68, 0.64, 0.46), (0.54, 0.50, 0.36), rough=0.72, cells=20, seed=32, stripe_freq=2.0, relief=0.20)  # brach_belly
    paint_scales(3, 2, (0.42, 0.26, 0.16), (0.64, 0.40, 0.18), rough=0.62, cells=18, seed=33, stripe_freq=3.0, relief=0.28)  # dorsal_spine

    # Row 3: Ivory Horns/Teeth, Dark Claws, Golden Predator Eye, Amber Herbivore Eye
    # (0,3) ivory — Curved horns & serrated teeth (slight warm bone grain)
    sy, sx = sl(0, 3)
    ridge = 0.5 + 0.5 * np.sin(v * 2.0 * math.pi * 16.0)
    alb[sy, sx, 0] = np.clip(0.84 + 0.10 * ridge, 0.0, 1.0)
    alb[sy, sx, 1] = np.clip(0.79 + 0.10 * ridge, 0.0, 1.0)
    alb[sy, sx, 2] = np.clip(0.66 + 0.08 * ridge, 0.0, 1.0)
    orm[sy, sx, 0] = 0.88 + 0.10 * ridge; orm[sy, sx, 1] = 0.34; orm[sy, sx, 2] = 0.0
    hgt[sy, sx]    = 0.50 + (ridge - 0.5) * 0.14

    # (1,3) claw — Dark glossy talon keratin
    sy, sx = sl(1, 3)
    alb[sy, sx, 0] = 0.14; alb[sy, sx, 1] = 0.12; alb[sy, sx, 2] = 0.10
    orm[sy, sx, 0] = 0.86; orm[sy, sx, 1] = 0.28; orm[sy, sx, 2] = 0.04

    # (2,3) eye_predator — Fierce golden reptile iris with dark vertical slit pupil
    sy, sx = sl(2, 3)
    du = u - 0.5; dv = v - 0.5
    slit = ((np.abs(du) < 0.07) & (np.abs(dv) < 0.34)).astype(np.float32)
    alb[sy, sx, 0] = np.where(slit > 0.5, 0.02, 0.96)
    alb[sy, sx, 1] = np.where(slit > 0.5, 0.02, 0.70)
    alb[sy, sx, 2] = np.where(slit > 0.5, 0.02, 0.08)
    orm[sy, sx, 0] = 1.0; orm[sy, sx, 1] = 0.08; orm[sy, sx, 2] = 0.0

    # (3,3) eye_herbivore — Warm dark-amber glossy eye
    sy, sx = sl(3, 3)
    pupil = (np.sqrt(du * du + dv * dv) < 0.22).astype(np.float32)
    alb[sy, sx, 0] = np.where(pupil > 0.5, 0.03, 0.55)
    alb[sy, sx, 1] = np.where(pupil > 0.5, 0.03, 0.34)
    alb[sy, sx, 2] = np.where(pupil > 0.5, 0.03, 0.10)
    orm[sy, sx, 0] = 1.0; orm[sy, sx, 1] = 0.08; orm[sy, sx, 2] = 0.0

    # Sobel normal map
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


DINO_TILES = {
    "trex_back":   (0, 0), "trex_flank": (1, 0), "trex_belly":  (2, 0), "mouth_gum":    (3, 0),
    "trike_body":  (0, 1), "trike_frill":(1, 1), "trike_belly": (2, 1), "beak_dark":    (3, 1),
    "brach_back":  (0, 2), "brach_flank":(1, 2), "brach_belly": (2, 2), "dorsal_spine": (3, 2),
    "ivory":       (0, 3), "claw":       (1, 3), "eye_pred":    (2, 3), "eye_herb":     (3, 3),
}


class DinoKit(AnimalKit):
    """Subclass of AnimalKit using the dedicated 1024x1024 Prehistoric Reptile Scale PBR Atlas."""
    def __init__(self):
        clean_scene()
        self.export_objects = []
        alb_p, orm_p, nrm_p = _ensure_dino_atlas_pngs()
        self.img_alb = self._load_img("GTIP_Dino_Albedo", alb_p, "sRGB")
        self.img_orm = self._load_img("GTIP_Dino_ORM",    orm_p, "Non-Color")
        self.img_nrm = self._load_img("GTIP_Dino_Normal", nrm_p, "Non-Color")
        self.mats = {}
        self.tiles = {}
        for key, tile in DINO_TILES.items():
            self._reg(key, tile, sheen=0.05)

    def add_ellipsoid(self, name, center, radii, mat_key, rot=(0, 0, 0), segs=12, rings=8):
        return self.ellipsoid(name, center, radii, mat_key, u_segs=segs, v_segs=rings, rot=rot)

    def limb_tube(self, name, sections, mat_key, segs=10):
        return self.skin_tube(name, sections, mat_key, segs=segs, sub_steps=2, uv_repeat_v=1.8)

    def export_dino(self, asset_name):
        os.makedirs(OUT_GLB, exist_ok=True)
        os.makedirs(OUT_BLEND, exist_ok=True)
        return self.export_and_verify(
            asset_name,
            os.path.join(OUT_GLB, f"{asset_name}.glb"),
            os.path.join(OUT_BLEND, f"{asset_name}.blend"),
            render_sheet=True,
            ground_z0=True,
        )


# ===========================================================================
# 1. TYRANNOSAURUS REX (dino_trex.glb) — ~4.0m tall, ~8.2m long, -Y forward!
# ===========================================================================
def build_dino_trex():
    b = DinoKit()

    # Muscular counterbalanced horizontal predator torso (pelvis at Y=0.4, chest at Y=-1.15)
    b.skin_tube("Body_Torso", [
        (0.0,  0.95, 2.25, 0.52, 0.56, 0.15, 0.18),  # Pelvis/tail base
        (0.0,  0.30, 2.40, 0.72, 0.80, 0.12, 0.15),  # Powerful hip/thigh socket
        (0.0, -0.45, 2.52, 0.76, 0.86, 0.10, 0.12),  # Deep barrel ribcage
        (0.0, -1.20, 2.68, 0.64, 0.74, 0.14, 0.16),  # Muscular chest/shoulders
        (0.0, -1.68, 2.86, 0.44, 0.50, 0.10, 0.10),  # Thick neck base
    ], "trex_back", segs=14, sub_steps=2, uv_repeat_v=2.2, lump_amp=0.04, lump_seed=1.1)

    # Lighter pale underbelly keel
    b.skin_tube("Body_Belly", [
        (0.0,  0.55, 1.88, 0.40, 0.32, 0.25, 0.0),
        (0.0, -0.35, 1.84, 0.54, 0.40, 0.20, 0.0),
        (0.0, -1.15, 2.08, 0.44, 0.34, 0.22, 0.0),
    ], "trex_belly", segs=10, sub_steps=2, uv_repeat_v=1.8)

    # Massive sweeping counterbalanced tail (+Y rear, 4.1m long — matching trex_back scales!)
    b.skin_tube("Tail_Main", [
        (0.0, 0.75, 2.28, 0.54, 0.56, 0.12, 0.16),
        (0.0, 1.75, 2.24, 0.38, 0.42, 0.10, 0.14),
        (0.0, 2.85, 2.22, 0.25, 0.28, 0.08, 0.12),
        (0.0, 3.85, 2.26, 0.14, 0.16, 0.05, 0.08),
        (0.0, 4.65, 2.34, 0.06, 0.07, 0.0,  0.0),
    ], "trex_back", segs=12, sub_steps=2, uv_repeat_v=3.2)

    # S-curved muscular neck + massive boxy predator skull + hinged lower jaw!
    b.skin_tube("Head_Neck", [
        (0.0, -1.52, 2.80, 0.45, 0.52, 0.08, 0.12),
        (0.0, -1.96, 3.16, 0.40, 0.46, 0.06, 0.10),
        (0.0, -2.35, 3.52, 0.38, 0.42, 0.05, 0.08),
    ], "trex_back", segs=12, sub_steps=2, uv_repeat_v=1.6)

    # Upper cranium & broad snout (iconic T-Rex skull!)
    b.skin_tube("Head_Skull", [
        (0.0, -2.28, 3.68, 0.44, 0.44, 0.08, 0.22),  # Wide skull back
        (0.0, -2.72, 3.74, 0.40, 0.42, 0.12, 0.26),  # Brow ridges
        (0.0, -3.22, 3.66, 0.30, 0.32, 0.22, 0.18),  # Mid snout
        (0.0, -3.62, 3.56, 0.22, 0.22, 0.28, 0.10),  # Rounded nose tip
    ], "trex_back", segs=12, sub_steps=2, uv_repeat_v=1.4, lump_amp=0.03)

    # Slight open snarling lower jaw revealing ivory serrated teeth!
    b.skin_tube("Head_LowerJaw", [
        (0.0, -2.36, 3.30, 0.34, 0.20, 0.10, 0.0),
        (0.0, -2.86, 3.18, 0.26, 0.16, 0.10, 0.0),
        (0.0, -3.44, 3.12, 0.18, 0.12, 0.12, 0.0),
    ], "trex_belly", segs=10, sub_steps=2, uv_repeat_v=1.2)

    # Red inner mouth palate
    b.add_ellipsoid("Head_Mouth", (0.0, -2.88, 3.38), (0.20, 0.42, 0.12), "mouth_gum", segs=8, rings=6)

    # Upper & lower rows of curved ivory predator fangs!
    for side in (-1.0, 1.0):
        for k in range(5):
            ty = -2.76 - k * 0.16
            tx = side * (0.26 - k * 0.025)
            b.skin_tube(f"Head_ToothU_{int(side+2)}_{k}", [
                (tx, ty, 3.44, 0.032, 0.032),
                (tx, ty - 0.02, 3.24, 0.008, 0.008),
            ], "ivory", segs=6, sub_steps=1)
        for k in range(4):
            ty = -2.82 - k * 0.15
            tx = side * (0.21 - k * 0.02)
            b.skin_tube(f"Head_ToothL_{int(side+2)}_{k}", [
                (tx, ty, 3.20, 0.026, 0.026),
                (tx, ty - 0.01, 3.34, 0.007, 0.007),
            ], "ivory", segs=6, sub_steps=1)

    # Fierce brow crests & golden slit predator eyes
    for side, tag in ((-1.0, "L"), (1.0, "R")):
        b.add_ellipsoid(f"Head_Brow_{tag}", (side * 0.34, -2.68, 3.92), (0.14, 0.22, 0.10), "dorsal_spine",
                        rot=(0.15, side * -0.25, 0.0), segs=8, rings=6)
        b.add_ellipsoid(f"Head_Eye_{tag}",  (side * 0.37, -2.72, 3.76), (0.08, 0.09, 0.09), "eye_pred", segs=8, rings=6)

    # Dorsal osteoderm ridge spines embedded snugly along back & upper tail!
    spine_pts = [
        (-1.40, 3.18, 0.12), (-0.85, 3.30, 0.14), (-0.30, 3.32, 0.14),
        ( 0.25, 3.16, 0.13), ( 0.85, 2.82, 0.11), ( 1.45, 2.66, 0.10),
        ( 2.05, 2.54, 0.09), ( 2.65, 2.46, 0.08), ( 3.25, 2.40, 0.07),
    ]
    for k, (sy, sz, sh) in enumerate(spine_pts):
        nm_pref = "Tail_Spine" if sy > 0.7 else "Body_Spine"
        b.add_ellipsoid(f"{nm_pref}_{k}", (0.0, sy, sz), (0.07, 0.18, sh), "dorsal_spine", segs=6, rings=5)

    # Iconic tiny 2-clawed T-Rex forelimbs (Leg_FL / Leg_FR for subtle sway)
    for side, nm in ((-1.0, "Leg_FL"), (1.0, "Leg_FR")):
        b.limb_tube(f"{nm}_Arm", [
            (side * 0.56, -1.28, 2.38, 0.14, 0.16),
            (side * 0.62, -1.46, 1.98, 0.10, 0.11),
            (side * 0.56, -1.78, 1.88, 0.07, 0.08),
        ], "trex_flank", segs=8)
        for c_off in (-0.04, 0.04):
            b.skin_tube(f"{nm}_Claw_{int(c_off*100)}", [
                (side * 0.56 + c_off, -1.78, 1.88, 0.025, 0.025),
                (side * 0.56 + c_off, -1.94, 1.78, 0.008, 0.008),
            ], "claw", segs=6, sub_steps=1)

    # Massive muscular digitigrade bipedal hind legs (Leg_BL = part 3, Leg_BR = part 4 -> alternating gait!)
    for side, nm in ((-1.0, "Leg_BL"), (1.0, "Leg_BR")):
        b.limb_tube(f"{nm}_Main", [
            (side * 0.62,  0.22, 2.28, 0.44, 0.56),  # Huge thigh drumstick
            (side * 0.68, -0.05, 1.48, 0.30, 0.34),  # Muscular knee
            (side * 0.66,  0.34, 0.88, 0.22, 0.24),  # Digitigrade ankle/hock
            (side * 0.64,  0.04, 0.16, 0.24, 0.22),  # Broad foot pad
        ], "trex_back", segs=12)
        # 3 giant clawed predator toes per foot
        for toe_ang, toe_len in ((-0.36, 0.46), (0.0, 0.58), (0.36, 0.46)):
            tx0 = side * 0.64 + math.sin(toe_ang) * 0.14
            ty0 = -0.06
            tx1 = tx0 + math.sin(toe_ang) * toe_len
            ty1 = ty0 - math.cos(toe_ang) * toe_len
            b.skin_tube(f"{nm}_Toe_{int(toe_ang*100)}", [
                (tx0, ty0, 0.14, 0.10, 0.10),
                (tx1, ty1, 0.07, 0.06, 0.06),
            ], "trex_flank", segs=8, sub_steps=1)
            b.skin_tube(f"{nm}_Talon_{int(toe_ang*100)}", [
                (tx1, ty1, 0.07, 0.05, 0.05),
                (tx1 + math.sin(toe_ang) * 0.14, ty1 - math.cos(toe_ang) * 0.14, 0.02, 0.012, 0.012),
            ], "claw", segs=6, sub_steps=1)

    return b.export_dino("dino_trex")


# ===========================================================================
# 2. TRICERATOPS (dino_triceratops.glb) — ~2.7m tall, ~6.4m long, -Y forward!
# ===========================================================================
def build_dino_triceratops():
    b = DinoKit()

    # Massive armored rhinoceros-like barrel torso
    b.skin_tube("Body_Torso", [
        (0.0,  1.65, 1.50, 0.66, 0.68, 0.14, 0.16),  # Heavy hindquarters
        (0.0,  0.75, 1.72, 0.96, 0.98, 0.14, 0.18),  # Broad arched back
        (0.0, -0.25, 1.66, 0.98, 0.96, 0.16, 0.14),  # Deep armored chest
        (0.0, -1.15, 1.52, 0.80, 0.80, 0.14, 0.12),  # Muscular shoulders
        (0.0, -1.68, 1.48, 0.56, 0.58, 0.10, 0.10),  # Thick short neck
    ], "trike_body", segs=14, sub_steps=2, uv_repeat_v=2.2, lump_amp=0.03)

    b.skin_tube("Body_Belly", [
        (0.0,  1.15, 1.04, 0.58, 0.36, 0.25, 0.0),
        (0.0,  0.10, 0.96, 0.72, 0.42, 0.22, 0.0),
        (0.0, -0.95, 1.04, 0.56, 0.36, 0.22, 0.0),
    ], "trike_belly", segs=10, sub_steps=2, uv_repeat_v=1.8)

    # Sturdy tapering tail (+Y rear)
    b.skin_tube("Tail_Main", [
        (0.0, 1.50, 1.50, 0.56, 0.56, 0.12, 0.10),
        (0.0, 2.35, 1.32, 0.38, 0.38, 0.10, 0.08),
        (0.0, 3.18, 1.10, 0.22, 0.22, 0.06, 0.06),
        (0.0, 3.85, 0.92, 0.09, 0.09, 0.0,  0.0),
    ], "trike_body", segs=10, sub_steps=2, uv_repeat_v=2.2)

    # Iconic wide scalloped bony neck frill (Head_Frill -> moves with head!)
    frill_rot = 0.42
    b.add_ellipsoid("Head_Frill", (0.0, -1.78, 2.02), (1.16, 0.22, 1.02), "trike_frill",
                    rot=(frill_rot, 0.0, 0.0), segs=16, rings=10)
    # Decorative ivory epoccipital hornlets embedded 100% flush into the rotated frill rim!
    for k in range(11):
        ang = math.radians(-82.0 + k * 16.4)
        # Local frill rim point (x, 0, z) rotated around X by +frill_rot: y' = -z*sin(r), z' = z*cos(r)
        lx = math.sin(ang) * 1.12
        lz = math.cos(ang) * 0.98
        fx = lx
        fy = -1.78 - lz * math.sin(frill_rot)
        fz =  2.02 + lz * math.cos(frill_rot)
        b.add_ellipsoid(f"Head_FrillStud_{k}", (fx, fy, fz), (0.09, 0.09, 0.14), "ivory",
                        rot=(frill_rot, -ang * 0.85, 0.0), segs=6, rings=5)

    # Broad horned skull + curved parrot beak
    b.skin_tube("Head_Skull", [
        (0.0, -1.88, 1.56, 0.56, 0.54, 0.10, 0.16),
        (0.0, -2.42, 1.48, 0.44, 0.44, 0.16, 0.14),
        (0.0, -2.92, 1.34, 0.28, 0.30, 0.20, 0.10),
    ], "trike_body", segs=12, sub_steps=2, uv_repeat_v=1.5)
    b.skin_tube("Head_Beak", [
        (0.0, -2.86, 1.30, 0.24, 0.24, 0.15, 0.0),
        (0.0, -3.26, 1.14, 0.12, 0.14, 0.10, 0.0),
    ], "beak_dark", segs=10, sub_steps=1)

    # 2 Giant sweeping curved ivory brow horns + 1 stout nose horn!
    for side, tag in ((-1.0, "L"), (1.0, "R")):
        b.skin_tube(f"Head_BrowHorn_{tag}", [
            (side * 0.34, -2.14, 1.92, 0.15, 0.15),
            (side * 0.44, -2.68, 2.16, 0.11, 0.11),
            (side * 0.42, -3.22, 2.28, 0.06, 0.06),
            (side * 0.38, -3.56, 2.38, 0.015, 0.015),
        ], "ivory", segs=10, sub_steps=2)
        b.add_ellipsoid(f"Head_Eye_{tag}", (side * 0.46, -2.26, 1.62), (0.075, 0.08, 0.08), "eye_herb", segs=8, rings=6)

    b.skin_tube("Head_NoseHorn", [
        (0.0, -2.90, 1.56, 0.12, 0.12),
        (0.0, -3.02, 1.88, 0.07, 0.07),
        (0.0, -3.10, 2.06, 0.016, 0.016),
    ], "ivory", segs=8, sub_steps=1)

    # 4 Stout quadrupedal armored legs with wide hooved toes
    for side, nm in ((-1.0, "Leg_FL"), (1.0, "Leg_FR")):
        b.limb_tube(f"{nm}_Main", [
            (side * 0.78, -0.96, 1.34, 0.32, 0.36),
            (side * 0.88, -0.92, 0.72, 0.24, 0.26),
            (side * 0.84, -0.98, 0.12, 0.26, 0.26),
        ], "trike_body", segs=10)
        b.add_ellipsoid(f"{nm}_Foot", (side * 0.84, -1.04, 0.10), (0.28, 0.30, 0.10), "beak_dark", segs=8, rings=5)

    for side, nm in ((-1.0, "Leg_BL"), (1.0, "Leg_BR")):
        b.limb_tube(f"{nm}_Main", [
            (side * 0.74, 1.18, 1.48, 0.38, 0.44),
            (side * 0.78, 1.24, 0.76, 0.26, 0.28),
            (side * 0.76, 1.16, 0.12, 0.28, 0.28),
        ], "trike_body", segs=10)
        b.add_ellipsoid(f"{nm}_Foot", (side * 0.76, 1.10, 0.10), (0.30, 0.32, 0.10), "beak_dark", segs=8, rings=5)

    return b.export_dino("dino_triceratops")


# ===========================================================================
# 3. BRACHIOSAURUS (dino_brachio.glb) — ~8.6m tall, ~12.2m long, -Y forward!
# ===========================================================================
def build_dino_brachio():
    b = DinoKit()

    # Towering sloped sauropod body (high arched shoulders, sloping down to hips!)
    b.skin_tube("Body_Torso", [
        (0.0,  2.15, 2.55, 0.88, 0.94, 0.14, 0.14),  # Muscular hips
        (0.0,  0.95, 3.05, 1.28, 1.38, 0.14, 0.16),  # Deep belly/midback
        (0.0, -0.35, 3.45, 1.38, 1.52, 0.14, 0.18),  # Towering shoulder arch!
        (0.0, -1.45, 3.72, 1.08, 1.20, 0.12, 0.14),  # High chest/neck root
    ], "brach_back", segs=14, sub_steps=2, uv_repeat_v=2.6, lump_amp=0.025)

    b.skin_tube("Body_Belly", [
        (0.0,  1.65, 2.02, 0.72, 0.46, 0.24, 0.0),
        (0.0,  0.45, 2.15, 1.00, 0.56, 0.22, 0.0),
        (0.0, -0.85, 2.55, 0.86, 0.52, 0.22, 0.0),
    ], "brach_belly", segs=10, sub_steps=2, uv_repeat_v=2.0)

    # Sweeping 45-degree sky-reaching Brachiosaurus neck + crested head (8.6m tall — matching emerald-sage scales!)
    b.skin_tube("Head_Neck", [
        (0.0, -1.25, 3.72, 0.92, 1.04, 0.08, 0.10),
        (0.0, -2.15, 4.75, 0.68, 0.78, 0.06, 0.08),
        (0.0, -3.10, 5.95, 0.50, 0.58, 0.05, 0.06),
        (0.0, -3.95, 7.20, 0.36, 0.42, 0.04, 0.05),
        (0.0, -4.58, 8.20, 0.28, 0.32, 0.04, 0.04),
    ], "brach_back", segs=12, sub_steps=2, uv_repeat_v=4.2)

    # Graceful domed crested Brachiosaurus head & snout
    b.skin_tube("Head_Skull", [
        (0.0, -4.55, 8.38, 0.32, 0.38, 0.06, 0.28),  # Iconic high nasal crest!
        (0.0, -5.02, 8.32, 0.26, 0.28, 0.12, 0.14),
        (0.0, -5.42, 8.16, 0.20, 0.18, 0.16, 0.04),  # Rounded leaf-eating muzzle
    ], "brach_back", segs=10, sub_steps=2, uv_repeat_v=1.2)
    b.add_ellipsoid("Head_Crest", (0.0, -4.78, 8.66), (0.14, 0.26, 0.22), "dorsal_spine", segs=8, rings=6)
    for side, tag in ((-1.0, "L"), (1.0, "R")):
        b.add_ellipsoid(f"Head_Eye_{tag}", (side * 0.27, -4.78, 8.38), (0.065, 0.075, 0.075), "eye_herb", segs=8, rings=6)

    # Long graceful tapering sauropod tail (+Y rear, 5.2m long — matching emerald-sage scales!)
    b.skin_tube("Tail_Main", [
        (0.0, 2.00, 2.52, 0.78, 0.80, 0.10, 0.08),
        (0.0, 3.35, 2.10, 0.54, 0.56, 0.08, 0.06),
        (0.0, 4.75, 1.65, 0.34, 0.36, 0.06, 0.04),
        (0.0, 6.00, 1.28, 0.18, 0.19, 0.0,  0.0),
        (0.0, 6.95, 1.05, 0.08, 0.08, 0.0,  0.0),
    ], "brach_back", segs=10, sub_steps=2, uv_repeat_v=3.4)

    # 4 Towering pillar legs (front legs taller than rear legs — true Brachiosaurus silhouette!)
    for side, nm in ((-1.0, "Leg_FL"), (1.0, "Leg_FR")):
        b.limb_tube(f"{nm}_Main", [
            (side * 1.02, -0.78, 3.05, 0.52, 0.56),
            (side * 1.04, -0.82, 1.58, 0.40, 0.42),
            (side * 1.02, -0.80, 0.14, 0.44, 0.44),
        ], "brach_back", segs=12)
        b.add_ellipsoid(f"{nm}_Foot", (side * 1.02, -0.82, 0.14), (0.48, 0.48, 0.14), "beak_dark", segs=10, rings=5)

    for side, nm in ((-1.0, "Leg_BL"), (1.0, "Leg_BR")):
        b.limb_tube(f"{nm}_Main", [
            (side * 0.94, 1.72, 2.45, 0.50, 0.54),
            (side * 0.96, 1.78, 1.28, 0.38, 0.40),
            (side * 0.94, 1.72, 0.14, 0.42, 0.42),
        ], "brach_back", segs=12)
        b.add_ellipsoid(f"{nm}_Foot", (side * 0.94, 1.70, 0.14), (0.46, 0.46, 0.14), "beak_dark", segs=10, rings=5)

    return b.export_dino("dino_brachio")


if __name__ == "__main__":
    print(build_dino_trex())
    print(build_dino_triceratops())
    print(build_dino_brachio())
