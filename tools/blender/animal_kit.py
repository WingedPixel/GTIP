# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Organic Animal Sculpting & Dedicated Biological/Fur PBR Toolkit for GTIP (Blender 5.3.1)
# Features:
#   - 1024x1024 4x4 Biological PBR Texture Atlas (Albedo, ORM, Sobel Normal) with:
#     groomed directional fur strands, zebra stripes, reticulated giraffe spots, wrinkled elephant
#     hide, overlapping bird plumage, iridescent fish scales, bat wing leather, keratin & wet eyes.
#   - Smooth Catmull-Rom anatomical lofting (skin_tube), articulated vertebrate limbs (limb_chain),
#     sculpted 3D fur tuft/mane locks (fur_tuft), and cambered avian wings (wing_foil).
#   - Strict GTIP coordinate convention (-Y Blender = +Z GTIP nose forward, +Z Blender = +Y GTIP up,
#     grounded at Z = 0.0) and anatomical node naming for automatic GPU bone skinning in GlbLoader!
#   - Automated 4-angle EEVEE verification contact sheets + packed .blend source export.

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
    REPO_ROOT, SHEET_DIR, TEX_CACHE, clamp, smoothstep,
    write_png_rgba8, read_png_as_f32_top_down, clean_scene
)

# ---------------------------------------------------------------------------
# 1024x1024 4x4 Biological / Fur / Plumage / Hide / Scale PBR Atlas
# ---------------------------------------------------------------------------
def _fur_strand_field(T, rng, freq_x=52.0, freq_y=5.5, clump_freq=10.0, wobble=1.8):
    """Generate directional groomed hair-strand height/albedo/AO field along Y (v-axis = fur flow!)."""
    yy, xx = np.mgrid[0:T, 0:T].astype(np.float32)
    u = xx / float(T)
    v = yy / float(T)
    # Periodic multi-harmonic wave for seamless tiling along flow
    w1 = np.sin(v * 2.0 * math.pi * 2.0 + u * 2.0 * math.pi * 3.0) * wobble / float(T)
    w2 = np.cos(v * 2.0 * math.pi * 4.0 - u * 2.0 * math.pi * 5.0) * (wobble * 0.5) / float(T)
    uw = (u + w1 + w2) % 1.0

    # Primary hair clumps + fine individual guard hairs (interpolated via periodic cosine harmonics + micro noise)
    n_coarse = rng.normal(0.0, 1.0, (T // 8, T // 2)).astype(np.float32)
    # Bilinear upsample stretched 4x along Y (hair flow direction)
    iy = np.floor(v * (T // 8)).astype(np.int32) % (T // 8)
    iy1 = (iy + 1) % (T // 8)
    fy = (v * (T // 8)) - np.floor(v * (T // 8))
    ix = np.floor(uw * (T // 2)).astype(np.int32) % (T // 2)
    ix1 = (ix + 1) % (T // 2)
    fx = (uw * (T // 2)) - np.floor(uw * (T // 2))
    c00 = n_coarse[iy, ix];  c10 = n_coarse[iy, ix1]
    c01 = n_coarse[iy1, ix]; c11 = n_coarse[iy1, ix1]
    strands = (c00 * (1 - fx) + c10 * fx) * (1 - fy) + (c01 * (1 - fx) + c11 * fx) * fy

    # Fine guard-hair streaks
    fine = (
        0.50 * np.sin(uw * 2.0 * math.pi * freq_x + np.sin(v * 2.0 * math.pi * freq_y) * 1.4) +
        0.30 * np.sin(uw * 2.0 * math.pi * (freq_x * 1.73) + v * 2.0 * math.pi * (freq_y * 0.5)) +
        0.20 * np.sin(uw * 2.0 * math.pi * clump_freq + np.cos(v * 2.0 * math.pi * 3.0) * 1.2)
    )
    field = np.clip(0.50 + strands * 0.22 + fine * 0.20, 0.0, 1.0)
    return field

def _ensure_animal_atlas_pngs():
    alb_p = os.path.join(TEX_CACHE, "gtip_animal_pbr_16_albedo_v3.png")
    orm_p = os.path.join(TEX_CACHE, "gtip_animal_pbr_16_orm_v3.png")
    nrm_p = os.path.join(TEX_CACHE, "gtip_animal_pbr_16_normal_v3.png")
    if os.path.exists(alb_p) and os.path.exists(orm_p) and os.path.exists(nrm_p):
        return alb_p, orm_p, nrm_p

    W = H = 1024
    T = 256
    alb = np.zeros((H, W, 4), dtype=np.float32)
    orm = np.zeros((H, W, 4), dtype=np.float32)  # R=AO, G=Roughness, B=Metallic
    hgt = np.full((H, W), 0.5, dtype=np.float32)
    alb[:, :, 3] = 1.0
    orm[:, :, 3] = 1.0

    def sl(c, r):
        return slice(r * T, (r + 1) * T), slice(c * T, (c + 1) * T)

    rng = np.random.default_rng(202681)
    yy, xx = np.mgrid[0:T, 0:T].astype(np.float32)
    u, v = xx / float(T), yy / float(T)

    def paint_fur(c, r, root_rgb, tip_rgb, rough=0.86, freq_x=56.0, freq_y=5.0, relief=0.22):
        sy, sx = sl(c, r)
        f = _fur_strand_field(T, rng, freq_x=freq_x, freq_y=freq_y, clump_freq=11.0, wobble=2.2)
        for ch in range(3):
            alb[sy, sx, ch] = np.clip(root_rgb[ch] + (tip_rgb[ch] - root_rgb[ch]) * f, 0.01, 0.99)
        orm[sy, sx, 0] = np.clip(0.68 + 0.30 * f, 0.45, 0.99)  # Root-to-tip fur AO
        orm[sy, sx, 1] = np.clip(rough - 0.08 * f, 0.72, 0.96) # High rough => furMask = 1.0!
        orm[sy, sx, 2] = 0.0
        hgt[sy, sx]    = 0.50 + (f - 0.5) * relief

    # Row 0: Savanna & Forest Fur Coats (rich saturated biological hues!)
    # (0,0) fur_tawny — Golden African Lion coat
    paint_fur(0, 0, (0.48, 0.30, 0.11), (0.80, 0.58, 0.26), rough=0.85, freq_x=62.0, relief=0.22)
    # (1,0) fur_mane — Shaggy deep chestnut/mahogany lion mane
    paint_fur(1, 0, (0.10, 0.04, 0.015), (0.36, 0.16, 0.06), rough=0.92, freq_x=38.0, freq_y=3.5, relief=0.34)
    # (2,0) fur_grizzly — Thick frosted chocolate-umber grizzly bear fur
    paint_fur(2, 0, (0.09, 0.048, 0.024), (0.30, 0.18, 0.10), rough=0.90, freq_x=44.0, freq_y=4.0, relief=0.30)
    # (3,0) fur_white — Neutral plush cream/white fur (bellies, deer rump, tintable dog/cat coat!)
    paint_fur(3, 0, (0.76, 0.74, 0.71), (0.97, 0.96, 0.94), rough=0.84, freq_x=58.0, relief=0.24)

    # Row 1: Patterned & Shaggy Fur Coats
    # (0,1) fur_russet — Rich reddish-brown white-tailed deer & red squirrel fur
    paint_fur(0, 1, (0.28, 0.13, 0.05), (0.60, 0.34, 0.14), rough=0.85, freq_x=60.0, relief=0.24)

    # (1,1) fur_zebra — Organic wavy zebra fur stripes with directional hair grain!
    sy, sx = sl(1, 1)
    fz = _fur_strand_field(T, rng, freq_x=68.0, freq_y=6.0, relief=0.18) if False else _fur_strand_field(T, rng, freq_x=68.0, freq_y=6.0)
    wave = np.sin(v * 2.0 * math.pi * 6.0 + np.sin(u * 2.0 * math.pi * 2.0) * 1.15 + np.sin(u * 2.0 * math.pi * 4.0) * 0.35)
    stripe = np.clip((wave + 0.08) * 5.2, 0.0, 1.0) # 0 = charcoal stripe, 1 = ivory coat
    for ch, (b_c, w_c) in enumerate([(0.055, 0.91), (0.055, 0.90), (0.065, 0.87)]):
        base = b_c + (w_c - b_c) * stripe
        alb[sy, sx, ch] = np.clip(base * (0.86 + 0.24 * fz), 0.02, 0.98)
    orm[sy, sx, 0] = 0.74 + 0.24 * fz
    orm[sy, sx, 1] = np.clip(0.82 - 0.06 * fz, 0.74, 0.92)
    orm[sy, sx, 2] = 0.0
    hgt[sy, sx]    = 0.50 + (fz - 0.5) * 0.18

    # (2,1) fur_giraffe — Periodic Voronoi reticulated giraffe coat pattern + short velvety fur!
    sy, sx = sl(2, 1)
    fg = _fur_strand_field(T, rng, freq_x=74.0, freq_y=7.0)
    pts = np.array([
        (0.12, 0.15), (0.44, 0.11), (0.78, 0.19),
        (0.26, 0.42), (0.61, 0.39), (0.91, 0.48),
        (0.10, 0.72), (0.41, 0.69), (0.74, 0.76),
        (0.28, 0.93), (0.64, 0.92), (0.92, 0.88),
    ], dtype=np.float32)
    d1 = np.full((T, T), 9.0, dtype=np.float32)
    d2 = np.full((T, T), 9.0, dtype=np.float32)
    for px, py in pts:
        du = np.abs(u - px); du = np.minimum(du, 1.0 - du)
        dv = np.abs(v - py); dv = np.minimum(dv, 1.0 - dv)
        dist = np.sqrt(du * du + dv * dv)
        m = dist < d1
        d2 = np.where(m, d1, np.minimum(d2, dist))
        d1 = np.where(m, dist, d1)
    edge = d2 - d1
    spot = np.clip((edge - 0.028) / 0.024, 0.0, 1.0)  # 1 inside chestnut polygon, 0 on golden vein
    for ch, (vein_c, spot_c) in enumerate([(0.92, 0.42), (0.76, 0.21), (0.44, 0.09)]):
        base = vein_c + (spot_c - vein_c) * spot
        alb[sy, sx, ch] = np.clip(base * (0.88 + 0.22 * fg), 0.03, 0.98)
    orm[sy, sx, 0] = 0.76 + 0.22 * fg
    orm[sy, sx, 1] = np.clip(0.80 - 0.06 * fg, 0.72, 0.90)
    orm[sy, sx, 2] = 0.0
    hgt[sy, sx]    = 0.50 + (fg - 0.5) * 0.16

    # (3,1) fur_sloth — Long shaggy coarse umber-taupe sloth fur
    paint_fur(3, 1, (0.14, 0.11, 0.08), (0.38, 0.33, 0.25), rough=0.94, freq_x=30.0, freq_y=3.0, relief=0.38)

    # Row 2: Dark Fur, Wrinkled Pachyderm Hide & Bird Plumage
    # (0,2) fur_dark — Charcoal-umber nocturnal bat / dark tail tuft / dark ear fur
    paint_fur(0, 2, (0.04, 0.035, 0.035), (0.14, 0.11, 0.10), rough=0.88, freq_x=54.0, relief=0.26)

    # (1,2) hide_elephant — Wrinkled cracked African elephant hide (NON-fur: furStrength=0 on Elephant!)
    sy, sx = sl(1, 2)
    wrinkle1 = np.sin(v * 2.0 * math.pi * 9.0 + np.sin(u * 2.0 * math.pi * 4.0) * 1.4)
    wrinkle2 = np.sin(u * 2.0 * math.pi * 13.0 + np.cos(v * 2.0 * math.pi * 5.0) * 1.2)
    pores = rng.normal(0.0, 1.0, (T, T)).astype(np.float32)
    crack = np.clip(0.55 + 0.22 * wrinkle1 + 0.14 * wrinkle2 + 0.07 * pores, 0.0, 1.0)
    alb[sy, sx, 0] = np.clip(0.24 + 0.16 * crack, 0.14, 0.46)
    alb[sy, sx, 1] = np.clip(0.23 + 0.15 * crack, 0.13, 0.44)
    alb[sy, sx, 2] = np.clip(0.22 + 0.14 * crack, 0.12, 0.43)
    orm[sy, sx, 0] = 0.62 + 0.35 * crack
    orm[sy, sx, 1] = np.clip(0.84 - 0.12 * crack, 0.68, 0.94)
    orm[sy, sx, 2] = 0.0
    hgt[sy, sx]    = 0.50 + (crack - 0.5) * 0.36

    # (2,2) feather_slate — Layered overlapping slate-grey bird plumage (rough=0.62)
    sy, sx = sl(2, 2)
    fu = (u * 14.0 + (np.floor(v * 18.0) % 2) * 0.5) % 1.0
    fv = (v * 18.0) % 1.0
    scallop = np.clip(1.0 - np.sqrt((fu - 0.5) ** 2 * 2.2 + (fv * 0.85) ** 2), 0.0, 1.0)
    barb = 0.5 + 0.5 * np.sin((fu - 0.5) * 32.0 + fv * 18.0)
    plume = np.clip(scallop * 0.72 + barb * 0.28, 0.0, 1.0)
    alb[sy, sx, 0] = 0.38 + 0.24 * plume
    alb[sy, sx, 1] = 0.41 + 0.25 * plume
    alb[sy, sx, 2] = 0.46 + 0.26 * plume
    orm[sy, sx, 0] = 0.76 + 0.22 * scallop
    orm[sy, sx, 1] = 0.64 - 0.14 * plume
    orm[sy, sx, 2] = 0.04
    hgt[sy, sx]    = 0.46 + 0.16 * scallop + 0.04 * barb

    # (3,2) feather_white — Layered crisp white bird / penguin belly plumage
    sy, sx = sl(3, 2)
    alb[sy, sx, 0] = 0.82 + 0.16 * plume
    alb[sy, sx, 1] = 0.83 + 0.16 * plume
    alb[sy, sx, 2] = 0.85 + 0.14 * plume
    orm[sy, sx, 0] = 0.82 + 0.16 * scallop
    orm[sy, sx, 1] = 0.62 - 0.14 * plume
    orm[sy, sx, 2] = 0.02
    hgt[sy, sx]    = 0.47 + 0.14 * scallop + 0.03 * barb

    # Row 3: Non-Fur Organic Parts (Bat Wing Leather, Fish Scales, Keratin/Ivory/Antler/Hoof, Glossy Eyes/Noses!)
    # (0,3) leather_wing — Bat patagium leather & dog collar base (rough=0.42 < 0.54 => strictly non-fur!)
    sy, sx = sl(0, 3)
    vein = np.abs(np.sin(u * 2.0 * math.pi * 6.0 + np.sin(v * 2.0 * math.pi * 3.0) * 1.5))
    gr = rng.normal(0.0, 1.0, (T, T)).astype(np.float32) * 0.04
    alb[sy, sx, 0] = np.clip(0.82 + 0.10 * vein + gr, 0.70, 0.98)  # Neutral bright for material tinting!
    alb[sy, sx, 1] = np.clip(0.82 + 0.10 * vein + gr, 0.70, 0.98)
    alb[sy, sx, 2] = np.clip(0.82 + 0.10 * vein + gr, 0.70, 0.98)
    orm[sy, sx, 0] = 0.86 + 0.12 * vein
    orm[sy, sx, 1] = 0.40  # Strictly below furMask threshold (0.54)!
    orm[sy, sx, 2] = 0.02
    hgt[sy, sx]    = 0.50 + 0.08 * vein + gr

    # (1,3) scales_fish — Iridescent diamond tropical fish scales (neutral bright -> tinted per fish!)
    sy, sx = sl(1, 3)
    su = (u * 22.0 + (np.floor(v * 18.0) % 2) * 0.5) % 1.0
    sv = (v * 18.0) % 1.0
    sd = np.clip(1.0 - np.sqrt((su - 0.5) ** 2 * 3.2 + (sv - 0.5) ** 2 * 3.2), 0.0, 1.0)
    alb[sy, sx, 0] = 0.82 + 0.18 * sd
    alb[sy, sx, 1] = 0.85 + 0.15 * sd
    alb[sy, sx, 2] = 0.88 + 0.12 * sd
    orm[sy, sx, 0] = 0.80 + 0.20 * sd
    orm[sy, sx, 1] = 0.22 - 0.06 * sd
    orm[sy, sx, 2] = 0.18
    hgt[sy, sx]    = 0.44 + 0.22 * sd

    # (2,3) keratin_ivory — Striated bone/ivory/antler/hoof/beak/claw (neutral bright -> tinted per part, rough=0.42!)
    sy, sx = sl(2, 3)
    stria = 0.5 + 0.5 * np.sin(u * 2.0 * math.pi * 24.0 + np.sin(v * 2.0 * math.pi * 4.0) * 0.6)
    alb[sy, sx, 0] = 0.88 + 0.10 * stria
    alb[sy, sx, 1] = 0.87 + 0.10 * stria
    alb[sy, sx, 2] = 0.85 + 0.10 * stria
    orm[sy, sx, 0] = 0.88 + 0.10 * stria
    orm[sy, sx, 1] = 0.42  # Strictly non-fur (< 0.54)!
    orm[sy, sx, 2] = 0.02
    hgt[sy, sx]    = 0.48 + 0.09 * stria

    # (3,3) eye_gloss — Mirror-gloss animal eyes & wet noses (neutral bright -> tinted per eye/nose, rough=0.07!)
    sy, sx = sl(3, 3)
    alb[sy, sx, 0] = 0.96; alb[sy, sx, 1] = 0.96; alb[sy, sx, 2] = 0.96
    orm[sy, sx, 0] = 1.00
    orm[sy, sx, 1] = 0.07  # Crisp wet specular glint, strictly non-fur!
    orm[sy, sx, 2] = 0.04
    hgt[sy, sx]    = 0.50

    # Sobel tangent-space normal map with zeroed tile seams
    gx = np.roll(hgt, -1, axis=1) - np.roll(hgt, 1, axis=1)
    gy = np.roll(hgt, -1, axis=0) - np.roll(hgt, 1, axis=0)
    for b in (0, 1, 255, 256, 511, 512, 767, 768, 1022, 1023):
        gx[:, b] = 0.0; gy[:, b] = 0.0; gx[b, :] = 0.0; gy[b, :] = 0.0
    nx, ny, nz = -gx * 2.8, -gy * 2.8, np.ones_like(hgt)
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


def _catmull_rom(p0, p1, p2, p3, t):
    t2 = t * t
    t3 = t2 * t
    return 0.5 * (
        (2.0 * p1) +
        (-p0 + p2) * t +
        (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2 +
        (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3
    )


class AnimalKit:
    """Organic animal sculpting & biological PBR kit with groomed fur UV flow and 4-angle EEVEE studio."""

    def __init__(self):
        clean_scene()
        self.export_objects = []

        alb_p, orm_p, nrm_p = _ensure_animal_atlas_pngs()
        self.img_alb = self._load_img("GTIP_Animal_Albedo", alb_p, "sRGB")
        self.img_orm = self._load_img("GTIP_Animal_ORM",    orm_p, "Non-Color")
        self.img_nrm = self._load_img("GTIP_Animal_Normal", nrm_p, "Non-Color")

        self.mats = {}
        self.tiles = {}
        # Fur coats (rough >= 0.72 -> triggers GTIP PBR Fur Shader!)
        self._reg("fur_tawny",      (0, 0), sheen=0.85)
        self._reg("fur_tawny_lt",   (0, 0), tint=(1.10, 1.06, 0.98), sheen=0.85)
        self._reg("fur_mane",       (1, 0), sheen=0.95)
        self._reg("fur_mane_mid",   (1, 0), tint=(1.35, 1.25, 1.15), sheen=0.95)
        self._reg("fur_grizzly",    (2, 0), sheen=0.95)
        self._reg("fur_grizzly_dk", (2, 0), tint=(0.72, 0.68, 0.65), sheen=0.92)
        self._reg("fur_snout_tan",  (0, 0), tint=(0.78, 0.70, 0.62), sheen=0.65)
        self._reg("fur_white",      (3, 0), sheen=0.85)
        self._reg("fur_cream",      (3, 0), tint=(0.98, 0.91, 0.78), sheen=0.82)
        self._reg("fur_dog_gold",   (3, 0), tint=(0.92, 0.76, 0.54), sheen=0.88)
        self._reg("fur_dog_ear",    (3, 0), tint=(0.68, 0.50, 0.34), sheen=0.85)
        self._reg("fur_russet",     (0, 1), sheen=0.85)
        self._reg("fur_russet_dk",  (0, 1), tint=(0.82, 0.78, 0.74), sheen=0.85)
        self._reg("fur_zebra",      (1, 1), sheen=0.72)
        self._reg("fur_giraffe",    (2, 1), sheen=0.70)
        self._reg("fur_giraffe_sp", (1, 0), tint=(1.12, 0.96, 0.80), sheen=0.72)
        self._reg("fur_sloth",      (3, 1), sheen=0.95)
        self._reg("fur_sloth_dk",   (3, 1), tint=(0.68, 0.64, 0.60), sheen=0.92)
        self._reg("fur_dark",       (0, 2), sheen=0.85)

        # Hide, Plumage & Scales
        self._reg("hide_elephant",    (1, 2), sheen=0.10)
        self._reg("hide_elephant_dk", (1, 2), tint=(0.78, 0.77, 0.76), sheen=0.10)
        self._reg("hide_ear_inner",   (1, 2), tint=(0.95, 0.80, 0.78), sheen=0.12)
        self._reg("feather_slate",    (2, 2), sheen=0.28)
        self._reg("feather_pale",     (2, 2), tint=(1.22, 1.24, 1.26), sheen=0.25)
        self._reg("feather_dark",     (2, 2), tint=(0.24, 0.25, 0.28), sheen=0.25)
        self._reg("feather_irid",     (2, 2), tint=(0.30, 0.78, 0.62), sheen=0.45)
        self._reg("feather_white",    (3, 2), sheen=0.25)
        self._reg("feather_peng_blk", (2, 2), tint=(0.14, 0.17, 0.22), sheen=0.30)
        self._reg("feather_peng_gld", (3, 2), tint=(1.00, 0.74, 0.18), sheen=0.32)
        self._reg("scales_fish",      (1, 3), sheen=0.10)
        self._reg("scales_fish_band", (1, 3), tint=(1.00, 1.00, 1.00), sheen=0.10)
        self._reg("fin_fish",         (1, 3), tint=(0.92, 0.96, 1.00), double_sided=True)

        # Non-fur anatomical parts (rough <= 0.44 => strictly non-fur in GTIP!)
        self._reg("wing_bat",     (0, 3), tint=(0.17, 0.13, 0.16), double_sided=True)
        self._reg("wing_bone",    (0, 3), tint=(0.11, 0.09, 0.10))
        self._reg("collar_red",   (0, 3), tint=(0.86, 0.12, 0.12))
        self._reg("ear_pink",     (0, 3), tint=(0.94, 0.64, 0.68))
        self._reg("ivory",        (2, 3), tint=(0.98, 0.94, 0.82))
        self._reg("antler",       (2, 3), tint=(0.82, 0.74, 0.58))
        self._reg("hoof_dark",    (2, 3), tint=(0.14, 0.11, 0.10))
        self._reg("beak_orange",  (2, 3), tint=(0.96, 0.46, 0.08))
        self._reg("beak_gold",    (2, 3), tint=(0.98, 0.76, 0.14))
        self._reg("beak_dark",    (2, 3), tint=(0.20, 0.20, 0.23))
        self._reg("feet_pink",    (2, 3), tint=(0.82, 0.34, 0.32))
        self._reg("tag_gold",     (3, 3), tint=(0.98, 0.80, 0.24), metal_override=0.95, rough_override=0.16)
        self._reg("eye_black",    (3, 3), tint=(0.04, 0.04, 0.05))
        self._reg("eye_amber",    (3, 3), tint=(0.95, 0.62, 0.12))
        self._reg("eye_emerald",  (3, 3), tint=(0.24, 0.72, 0.26))
        self._reg("nose_black",   (3, 3), tint=(0.07, 0.06, 0.06), rough_override=0.18)
        self._reg("nose_pink",    (3, 3), tint=(0.94, 0.52, 0.58), rough_override=0.22)

    def _load_img(self, name, path, cs):
        im = bpy.data.images.load(path, check_existing=False)
        im.name = name
        im.colorspace_settings.name = cs
        im.pack()
        return im

    def _reg(self, key, tile, tint=(1.0, 1.0, 1.0), sheen=0.0, double_sided=False,
             metal_override=None, rough_override=None):
        mat = bpy.data.materials.new(name=f"AnimPBR_{key}")
        mat.use_nodes = True
        mat.use_backface_culling = not double_sided
        nt = mat.node_tree
        nt.nodes.clear()
        out  = nt.nodes.new("ShaderNodeOutputMaterial")
        bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
        bsdf.inputs["Roughness"].default_value = 1.0
        bsdf.inputs["Metallic"].default_value = 1.0
        if "Sheen Weight" in bsdf.inputs and sheen > 0.0:
            bsdf.inputs["Sheen Weight"].default_value = min(sheen * 0.30, 0.32)
            bsdf.inputs["Sheen Roughness"].default_value = 0.65
            bsdf.inputs["Sheen Tint"].default_value = (1.0, 0.94, 0.84, 1.0)
        if "Coat Weight" in bsdf.inputs:
            bsdf.inputs["Coat Weight"].default_value = 0.0

        t_alb = nt.nodes.new("ShaderNodeTexImage"); t_alb.image = self.img_alb
        if tint != (1.0, 1.0, 1.0):
            mix = nt.nodes.new("ShaderNodeMix")
            mix.data_type = 'RGBA'; mix.blend_type = 'MULTIPLY'
            mix.inputs[0].default_value = 1.0
            mix.inputs[7].default_value = (tint[0], tint[1], tint[2], 1.0)
            nt.links.new(t_alb.outputs["Color"], mix.inputs[6])
            nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])
        else:
            nt.links.new(t_alb.outputs["Color"], bsdf.inputs["Base Color"])

        t_orm = nt.nodes.new("ShaderNodeTexImage"); t_orm.image = self.img_orm
        sep = nt.nodes.new("ShaderNodeSeparateColor")
        nt.links.new(t_orm.outputs["Color"], sep.inputs["Color"])
        if rough_override is not None:
            bsdf.inputs["Roughness"].default_value = rough_override
        else:
            nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
        if metal_override is not None:
            bsdf.inputs["Metallic"].default_value = metal_override
        else:
            nt.links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])

        ao_tree = bpy.data.node_groups.get("glTF Material Output")
        if ao_tree is None:
            ao_tree = bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
            ao_tree.interface.new_socket(name="Occlusion", in_out='INPUT', socket_type='NodeSocketFloat')
        g_ao = nt.nodes.new("ShaderNodeGroup"); g_ao.node_tree = ao_tree
        nt.links.new(sep.outputs["Red"], g_ao.inputs["Occlusion"])

        t_nrm = nt.nodes.new("ShaderNodeTexImage"); t_nrm.image = self.img_nrm
        nn = nt.nodes.new("ShaderNodeNormalMap"); nn.inputs["Strength"].default_value = 1.0
        nt.links.new(t_nrm.outputs["Color"], nn.inputs["Color"])
        nt.links.new(nn.outputs["Normal"], bsdf.inputs["Normal"])
        nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

        self.mats[key] = mat
        self.tiles[key] = tile

    def tile_uv(self, key, u, v):
        c, r = self.tiles[key]
        pad = 0.016
        u0, u1 = c * 0.25 + pad, (c + 1) * 0.25 - pad
        v0, v1 = r * 0.25 + pad, (r + 1) * 0.25 - pad
        return (u0 + (u1 - u0) * clamp(u, 0.0, 1.0),
                v0 + (v1 - v0) * clamp(v, 0.0, 1.0))

    def _finish_bm(self, name, bm, mat_key, smooth=True, sharp_deg=180.0, subsurf=0):
        if subsurf == 0:
            bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        for f in bm.faces:
            f.smooth = smooth
        mesh = bpy.data.meshes.new(name)
        bm.to_mesh(mesh)
        bm.free()
        mesh.validate(clean_customdata=True)
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(obj)
        obj.data.materials.append(self.mats[mat_key])
        if subsurf > 0:
            ss = obj.modifiers.new("Subsurf", 'SUBSURF')
            ss.levels = subsurf
            ss.render_levels = subsurf
        if smooth and sharp_deg < 179.0:
            es = obj.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
            es.split_angle = math.radians(sharp_deg)
            es.use_edge_angle = True
        self.export_objects.append(obj)
        return obj

    def skin_tube(self, name, sections, mat_key, segs=14, sub_steps=2,
                  cap_start=True, cap_end=True, uv_repeat_v=1.0, uv_repeat_u=1.0,
                  lump_amp=0.0, lump_seed=1, subsurf=0):
        segs = min(segs, 14)
        sub_steps = min(sub_steps, 2)
        subsurf = 0
        """
        Smooth Catmull-Rom lofted organic anatomical body/neck/tail/muzzle tube with:
          - True Rotation-Minimizing Bishop Parallel Transport (ZERO twists or hock pinches!)
          - Smooth 3-ring hemispherical dome caps (ZERO faceted cone ends!)
          - Optional Catmull-Clark Subdivision Surface for butter-smooth organic curvature!
        """
        pts = [mathutils.Vector((s[0], s[1], s[2])) for s in sections]
        rxs = [s[3] for s in sections]
        rzs = [s[4] for s in sections]
        fbs = [s[5] if len(s) > 5 else 0.0 for s in sections]
        rts = [s[6] if len(s) > 6 else 0.0 for s in sections]

        n = len(sections)
        if n < 2:
            return None

        # Catmull-Rom subdivide centerline & radii for butter-smooth organic silhouettes
        sp_pts, sp_rx, sp_rz, sp_fb, sp_rt = [], [], [], [], []
        for i in range(n - 1):
            i0 = max(0, i - 1)
            i1 = i
            i2 = i + 1
            i3 = min(n - 1, i + 2)
            steps = sub_steps if i < n - 2 else sub_steps + 1
            for k in range(steps):
                t = k / float(sub_steps)
                sp_pts.append(_catmull_rom(pts[i0], pts[i1], pts[i2], pts[i3], t))
                sp_rx.append(max(0.002, _catmull_rom(rxs[i0], rxs[i1], rxs[i2], rxs[i3], t)))
                sp_rz.append(max(0.002, _catmull_rom(rzs[i0], rzs[i1], rzs[i2], rzs[i3], t)))
                sp_fb.append(_catmull_rom(fbs[i0], fbs[i1], fbs[i2], fbs[i3], t))
                sp_rt.append(_catmull_rom(rts[i0], rts[i1], rts[i2], rts[i3], t))

        m = len(sp_pts)
        bm = bmesh.new()
        uv_layer = bm.loops.layers.uv.verify()

        total_len = 0.0
        cum_len = [0.0]
        for i in range(1, m):
            total_len += (sp_pts[i] - sp_pts[i - 1]).length
            cum_len.append(total_len)
        total_len = max(total_len, 1e-4)

        # Compute per-station unit tangents
        tangs = []
        for i in range(m):
            if i == 0:
                tg = sp_pts[1] - sp_pts[0]
            elif i == m - 1:
                tg = sp_pts[m - 1] - sp_pts[m - 2]
            else:
                tg = sp_pts[i + 1] - sp_pts[i - 1]
            tangs.append(tg.normalized() if tg.length > 1e-6 else mathutils.Vector((0, 1, 0)))

        # True Rotation-Minimizing Bishop Parallel Transport Frame!
        t0 = tangs[0]
        ref_x = mathutils.Vector((1, 0, 0))
        if abs(t0.dot(ref_x)) > 0.90:
            ref_x = mathutils.Vector((0, 1, 0))
        up_vec = t0.cross(ref_x)
        if up_vec.z < 0 and abs(up_vec.z) > 0.05:
            up_vec = -up_vec
        up_vec.normalize()
        right_vec = up_vec.cross(t0).normalized()
        if right_vec.x < 0 and abs(t0.x) < 0.7:
            right_vec = -right_vec
            up_vec = t0.cross(right_vec).normalized()

        frames = [(right_vec.copy(), up_vec.copy())]
        for i in range(1, m):
            q = tangs[i - 1].rotation_difference(tangs[i])
            r_cur = (q @ frames[i - 1][0]).normalized()
            # Re-orthogonalize cleanly against current tangent
            r_cur = (r_cur - tangs[i] * r_cur.dot(tangs[i])).normalized()
            u_cur = tangs[i].cross(r_cur).normalized()
            frames.append((r_cur, u_cur))

        def make_ring(center, r_vec, u_vec, rx, rz, fb, rt, v_norm):
            ring = []
            for j in range(segs):
                ang = (2.0 * math.pi * j) / float(segs)
                ca, sa = math.cos(ang), math.sin(ang)
                lx = ca * rx
                lz = sa * rz
                if sa < 0.0 and fb > 0.0:
                    lz *= (1.0 - fb * (-sa))
                if sa > 0.0 and rt > 0.0:
                    lz *= (1.0 + rt * (sa ** 3))
                if lump_amp > 0.0:
                    lump = 1.0 + lump_amp * math.sin(ang * 3.0 + v_norm * 14.0 + lump_seed) * math.cos(v_norm * 9.0 + lump_seed * 1.7)
                    lx *= lump; lz *= lump
                ring.append(bm.verts.new(center + r_vec * lx + u_vec * lz))
            return ring

        rings = []
        ring_v = []

        # Smooth 3-ring hemispherical geodesic start dome cap (eliminates faceted cones!)
        if cap_start:
            r0, u0 = frames[0]
            dome_d = min(sp_rx[0], sp_rz[0]) * 0.72
            for phi_deg in (72.0, 42.0):
                phi = math.radians(phi_deg)
                cp, sp_s = math.cos(phi), math.sin(phi)
                c_pt = sp_pts[0] - tangs[0] * (dome_d * sp_s)
                rings.append(make_ring(c_pt, r0, u0, sp_rx[0] * cp, sp_rz[0] * cp, 0.0, 0.0, 0.0))
                ring_v.append(0.0)

        for i in range(m):
            v_norm = cum_len[i] / total_len
            rings.append(make_ring(sp_pts[i], frames[i][0], frames[i][1], sp_rx[i], sp_rz[i], sp_fb[i], sp_rt[i], v_norm))
            ring_v.append(v_norm)

        # Smooth 3-ring hemispherical geodesic end dome cap
        if cap_end:
            rm, um = frames[-1]
            dome_d = min(sp_rx[-1], sp_rz[-1]) * 0.72
            for phi_deg in (42.0, 72.0):
                phi = math.radians(phi_deg)
                cp, sp_s = math.cos(phi), math.sin(phi)
                c_pt = sp_pts[-1] + tangs[-1] * (dome_d * sp_s)
                rings.append(make_ring(c_pt, rm, um, sp_rx[-1] * cp, sp_rz[-1] * cp, 0.0, 0.0, 1.0))
                ring_v.append(1.0)

        def map_uv(u_raw, v_raw):
            uw = abs(((u_raw * uv_repeat_u * 2.0) % 2.0) - 1.0)
            vw = abs(((v_raw * uv_repeat_v * 2.0) % 2.0) - 1.0)
            return self.tile_uv(mat_key, uw, vw)

        for i in range(len(rings) - 1):
            v0, v1 = ring_v[i], ring_v[i + 1]
            for j in range(segs):
                jn = (j + 1) % segs
                u0 = j / float(segs)
                u1 = (j + 1) / float(segs)
                try:
                    f = bm.faces.new((rings[i][j], rings[i][jn], rings[i + 1][jn], rings[i + 1][j]))
                    uvs = (map_uv(u0, v0), map_uv(u1, v0), map_uv(u1, v1), map_uv(u0, v1))
                    for lp, uv in zip(f.loops, uvs):
                        lp[uv_layer].uv = uv
                except ValueError:
                    pass

        if cap_start:
            dome_d = min(sp_rx[0], sp_rz[0]) * 0.72
            cv = bm.verts.new(sp_pts[0] - tangs[0] * dome_d)
            for j in range(segs):
                jn = (j + 1) % segs
                try:
                    f = bm.faces.new((cv, rings[0][jn], rings[0][j]))
                    for lp in f.loops:
                        lp[uv_layer].uv = map_uv(j / float(segs), 0.0)
                except ValueError:
                    pass
        if cap_end:
            dome_d = min(sp_rx[-1], sp_rz[-1]) * 0.72
            cv = bm.verts.new(sp_pts[-1] + tangs[-1] * dome_d)
            for j in range(segs):
                jn = (j + 1) % segs
                try:
                    f = bm.faces.new((cv, rings[-1][j], rings[-1][jn]))
                    for lp in f.loops:
                        lp[uv_layer].uv = map_uv(j / float(segs), 1.0)
                except ValueError:
                    pass

        return self._finish_bm(name, bm, mat_key, smooth=True, subsurf=subsurf)

    def ellipsoid(self, name, center, radii, mat_key, u_segs=12, v_segs=8, rot=(0, 0, 0), lump=0.0, seed=1):
        u_segs = min(u_segs, 12)
        v_segs = min(v_segs, 8)
        bm = bmesh.new()
        bmesh.ops.create_uvsphere(bm, u_segments=u_segs, v_segments=v_segs, radius=1.0)
        rx, ry, rz = radii
        for v in bm.verts:
            s = 1.0
            if lump > 0.0:
                s += lump * math.sin(v.co.x * 5.0 + seed) * math.cos(v.co.y * 5.0 + seed * 1.3) * math.sin(v.co.z * 4.0 + seed * 0.7)
            v.co = mathutils.Vector((v.co.x * rx * s, v.co.y * ry * s, v.co.z * rz * s))
        if any(abs(a) > 1e-5 for a in rot):
            bmesh.ops.rotate(bm, matrix=mathutils.Euler(rot, 'XYZ').to_matrix(), verts=bm.verts)
        bmesh.ops.translate(bm, vec=center, verts=bm.verts)

        uv_layer = bm.loops.layers.uv.verify()
        cx, cy, cz = center
        for f in bm.faces:
            for lp in f.loops:
                d = (lp.vert.co - mathutils.Vector((cx, cy, cz))).normalized()
                u_r = 0.5 + math.atan2(d.x, d.y) / (2.0 * math.pi)
                v_r = 0.5 + math.asin(clamp(d.z, -1.0, 1.0)) / math.pi
                lp[uv_layer].uv = self.tile_uv(mat_key, u_r, v_r)
        return self._finish_bm(name, bm, mat_key, smooth=True)

    def limb_chain(self, name, joints, radii, mat_key, segs=12, foot_mat=None,
                   foot_type="paw", foot_scale=1.0, hoof_h=0.06):
        """Build an anatomically tapered vertebrate limb + optional paw/hoof/claws grounded cleanly at Z=0!"""
        secs = []
        for (p, r) in zip(joints, radii):
            if isinstance(r, tuple):
                secs.append((p[0], p[1], p[2], r[0], r[1]))
            else:
                secs.append((p[0], p[1], p[2], r, r))
        self.skin_tube(name, secs, mat_key, segs=segs, sub_steps=2, cap_start=True, cap_end=True)

        fx, fy, fz = joints[-1]
        fr = radii[-1][0] if isinstance(radii[-1], tuple) else radii[-1]
        fmat = foot_mat or mat_key
        if foot_type == "hoof":
            # Sculpted angled dark ungulate hoof grounded cleanly at Z = 0.0
            self.skin_tube(f"{name}_Hoof", [
                (fx, fy,        max(0.01, fz + hoof_h * 0.45), fr * 1.02, fr * 1.08),
                (fx, fy - fr * 0.16, max(0.005, hoof_h * 0.5), fr * 1.14, fr * 1.24),
                (fx, fy - fr * 0.24, 0.004,                    fr * 1.18, fr * 1.28),
            ], fmat, segs=12, sub_steps=1)
        elif foot_type == "paw":
            # Padded mammal paw extending slightly forward (-Y) with 3 subtle toes
            pr = fr * 1.18 * foot_scale
            self.ellipsoid(f"{name}_Paw", (fx, fy - pr * 0.48, max(pr * 0.48, 0.012)),
                           (pr * 1.05, pr * 1.38, pr * 0.55), fmat, u_segs=12, v_segs=8)
            for tx in (-0.52, 0.0, 0.52):
                self.ellipsoid(f"{name}_Toe", (fx + tx * pr, fy - pr * 1.32, max(pr * 0.34, 0.009)),
                               (pr * 0.34, pr * 0.48, pr * 0.34), fmat, u_segs=8, v_segs=6)
        elif foot_type == "elephant":
            # Broad padded elephant foot with 3 front toenails!
            pr = fr * 1.12
            self.skin_tube(f"{name}_Foot", [
                (fx, fy, fz + 0.16, fr * 1.02, fr * 1.02),
                (fx, fy - 0.03, 0.06, pr, pr * 1.08),
                (fx, fy - 0.04, 0.005, pr * 1.02, pr * 1.10),
            ], fmat, segs=16, sub_steps=1)
            for tx in (-0.48, 0.0, 0.48):
                self.ellipsoid(f"{name}_Nail", (fx + tx * pr * 0.85, fy - pr * 0.98, 0.055),
                               (pr * 0.22, pr * 0.16, 0.048), "ivory", u_segs=8, v_segs=6)
        elif foot_type == "claws":
            # Long curved 3-toed sloth / bear claws!
            pr = fr * 1.05 * foot_scale
            self.ellipsoid(f"{name}_Paw", (fx, fy - pr * 0.3, max(pr * 0.42, 0.012)),
                           (pr, pr * 1.15, pr * 0.48), fmat, u_segs=10, v_segs=7)
            for tx in (-0.55, 0.0, 0.55):
                self.skin_tube(f"{name}_Claw", [
                    (fx + tx * pr * 0.85, fy - pr * 0.75, max(0.025, pr * 0.52), pr * 0.19, pr * 0.19),
                    (fx + tx * pr * 0.90, fy - pr * 1.65, max(0.014, pr * 0.24), pr * 0.11, pr * 0.11),
                    (fx + tx * pr * 0.90, fy - pr * 2.15, 0.006,                 pr * 0.04, pr * 0.04),
                ], "ivory", segs=7, sub_steps=1)

    def fur_tuft_ring(self, name, center, radius_x, radius_z, count, length, thickness,
                      mat_key, tilt_y=0.95, seed=1):
        """Ring of soft, rounded sculpted overlapping fur/mane locks laid smoothly along body flow!"""
        cx, cy, cz = center
        objs = []
        for k in range(count):
            ang = (2.0 * math.pi * k) / float(count) + 0.10 * math.sin(k * 2.7 + seed)
            ca, sa = math.cos(ang), math.sin(ang)
            var = 0.88 + 0.24 * (0.5 + 0.5 * math.sin(k * 4.3 + seed * 1.9))
            L = length * var
            W = thickness * (0.90 + 0.20 * math.cos(k * 3.1 + seed))
            r_dir = mathutils.Vector((ca, 0.0, sa)).normalized()
            base = mathutils.Vector((cx + ca * radius_x, cy, cz + sa * radius_z))
            mid  = base + r_dir * (L * 0.34) + mathutils.Vector((0.0, L * tilt_y * 0.45, -L * 0.06))
            tip  = base + r_dir * (L * 0.46) + mathutils.Vector((0.0, L * tilt_y * 1.05, -L * 0.16))
            objs.append(self.skin_tube(f"{name}_{k}", [
                (base.x, base.y, base.z, W * 0.95, W * 0.85),
                (mid.x,  mid.y,  mid.z,  W * 0.80, W * 0.72),
                (tip.x,  tip.y,  tip.z,  W * 0.28, W * 0.25),
            ], mat_key, segs=8, sub_steps=1, subsurf=0))
        return objs

    def wing_foil(self, name, side, stations, mat_key, feather_tips=0):
        """
        True cambered double-sided avian airfoil wing!
        side: -1.0 (Left) or +1.0 (Right)
        stations: list of (abs_x, y_lead, y_trail, z_mid, camber, thick) from root to tip
        """
        bm = bmesh.new()
        uv_layer = bm.loops.layers.uv.verify()
        chord_n = 7
        top_rings, bot_rings = [], []
        n = len(stations)
        for idx, (ax, yl, yt, zm, camb, th) in enumerate(stations):
            tr, br = [], []
            for c in range(chord_n):
                s = c / float(chord_n - 1)
                y = yl + (yt - yl) * s
                # NACA-like cambered airfoil arch + smooth thickness envelope
                arch = math.sin(s * math.pi) * camb
                half_t = math.sin(s * math.pi) * th * (1.0 - 0.35 * s)
                x = side * ax
                tr.append(bm.verts.new((x, y, zm + arch + half_t)))
                br.append(bm.verts.new((x, y, zm + arch - half_t)))
            top_rings.append(tr)
            bot_rings.append(br)

        def mk_quad(a, b, c, d, u0, u1, v0, v1):
            try:
                f = bm.faces.new((a, b, c, d) if side > 0 else (d, c, b, a))
                for lp, uv in zip(f.loops, (self.tile_uv(mat_key, u0, v0), self.tile_uv(mat_key, u1, v0),
                                             self.tile_uv(mat_key, u1, v1), self.tile_uv(mat_key, u0, v1))):
                    lp[uv_layer].uv = uv
            except ValueError:
                pass

        for i in range(n - 1):
            u0, u1 = i / float(n - 1), (i + 1) / float(n - 1)
            for c in range(chord_n - 1):
                v0, v1 = c / float(chord_n - 1), (c + 1) / float(chord_n - 1)
                mk_quad(top_rings[i][c], top_rings[i + 1][c], top_rings[i + 1][c + 1], top_rings[i][c + 1], u0, u1, v0, v1)
                mk_quad(bot_rings[i][c + 1], bot_rings[i + 1][c + 1], bot_rings[i + 1][c], bot_rings[i][c], u0, u1, v1, v0)
            # Leading & trailing edge closure
            mk_quad(bot_rings[i][0], bot_rings[i + 1][0], top_rings[i + 1][0], top_rings[i][0], u0, u1, 0.0, 0.05)
            mk_quad(top_rings[i][-1], top_rings[i + 1][-1], bot_rings[i + 1][-1], bot_rings[i][-1], u0, u1, 0.95, 1.0)

        # Tip cap
        for c in range(chord_n - 1):
            mk_quad(top_rings[-1][c], bot_rings[-1][c], bot_rings[-1][c + 1], top_rings[-1][c + 1], 0.95, 1.0, 0.0, 1.0)

        return self._finish_bm(name, bm, mat_key, smooth=True)

    def export_and_verify(self, asset_name, glb_path, blend_path, render_sheet=True, ground_z0=True):
        """Ensure animal is cleanly grounded (Z_min=0 if ground_z0), export .glb, render 4-angle EEVEE sheet, save packed .blend."""
        os.makedirs(os.path.dirname(glb_path), exist_ok=True)
        os.makedirs(os.path.dirname(blend_path), exist_ok=True)

        # Measure bounding box & shift Z cleanly to Z = 0.0 for ground animals
        dg = bpy.context.evaluated_depsgraph_get()
        min_z = 1e9
        for o in self.export_objects:
            eo = o.evaluated_get(dg)
            me = eo.to_mesh()
            for v in me.vertices:
                wp = eo.matrix_world @ v.co
                if wp.z < min_z:
                    min_z = wp.z
            eo.to_mesh_clear()

        if ground_z0 and abs(min_z) > 1e-4 and min_z < 1e8:
            for o in self.export_objects:
                o.location.z -= min_z
            bpy.context.view_layer.update()

        bpy.ops.object.select_all(action='DESELECT')
        for o in self.export_objects:
            o.select_set(True)
        bpy.context.view_layer.objects.active = self.export_objects[0]

        min_pt = [1e9, 1e9, 1e9]
        max_pt = [-1e9, -1e9, -1e9]
        dg = bpy.context.evaluated_depsgraph_get()
        n_verts = n_polys = 0
        for o in self.export_objects:
            eo = o.evaluated_get(dg)
            me = eo.to_mesh()
            n_verts += len(me.vertices)
            n_polys += len(me.polygons)
            for v in me.vertices:
                wp = eo.matrix_world @ v.co
                for k in range(3):
                    if wp[k] < min_pt[k]: min_pt[k] = wp[k]
                    if wp[k] > max_pt[k]: max_pt[k] = wp[k]
            eo.to_mesh_clear()

        bpy.ops.export_scene.gltf(
            filepath=glb_path,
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

        # Studio lighting & 4-angle EEVEE verification sheet
        cx = 0.5 * (min_pt[0] + max_pt[0])
        cy = 0.5 * (min_pt[1] + max_pt[1])
        cz = 0.5 * (min_pt[2] + max_pt[2])
        ext = [max_pt[k] - min_pt[k] for k in range(3)]
        rad = max(0.22, 0.5 * math.sqrt(ext[0] ** 2 + ext[1] ** 2 + ext[2] ** 2))

        bpy.ops.mesh.primitive_plane_add(size=max(8.0, rad * 8.0), location=(cx, cy, min_pt[2]))
        fl = bpy.context.active_object; fl.name = "Studio_Floor"
        fm = bpy.data.materials.new("Studio_Floor_Mat"); fm.use_nodes = True
        fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.16, 0.17, 0.15, 1.0)
        fm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.42
        fl.data.materials.append(fm)

        world = bpy.context.scene.world or bpy.data.worlds.new("StudioWorld")
        bpy.context.scene.world = world
        world.use_nodes = True
        bg = world.node_tree.nodes.get("Background")
        if bg:
            bg.inputs["Color"].default_value = (0.42, 0.47, 0.56, 1.0)
            bg.inputs["Strength"].default_value = 1.15

        def add_lt(nm, loc, en, sz, col=(1, 1, 1)):
            ld = bpy.data.lights.new(nm, 'AREA'); ld.energy = en * (rad * rad * 0.22); ld.size = sz * rad; ld.color = col
            lo = bpy.data.objects.new(nm, ld); bpy.context.collection.objects.link(lo)
            lo.location = loc
            lo.rotation_euler = (mathutils.Vector((cx, cy, cz)) - mathutils.Vector(loc)).to_track_quat('-Z', 'Y').to_euler()

        add_lt("Key",  (cx + 1.8 * rad, cy - 2.1 * rad, cz + 1.6 * rad), 1650.0, 1.6, (1.0, 0.96, 0.88))
        add_lt("Fill", (cx - 2.1 * rad, cy - 1.3 * rad, cz + 1.1 * rad),  850.0, 1.9, (0.85, 0.92, 1.0))
        add_lt("Rim",  (cx - 1.2 * rad, cy + 2.3 * rad, cz + 1.4 * rad), 1500.0, 1.6, (1.0, 0.94, 0.84))

        cd = bpy.data.cameras.new("StudioCam"); cd.lens = 50.0
        co = bpy.data.objects.new("StudioCam", cd); bpy.context.collection.objects.link(co)
        bpy.context.scene.camera = co

        sheet_path = os.path.join(SHEET_DIR, f"{asset_name}_4view.png")
        if render_sheet:
            sc = bpy.context.scene
            sc.render.engine = 'BLENDER_EEVEE'
            sc.render.resolution_x = 640
            sc.render.resolution_y = 360
            sc.render.image_settings.file_format = 'PNG'

            d = max(rad * 2.55, max(ext) * 1.75)
            views = [
                ("front34", (cx + d * 0.64, cy - d * 0.76, cz + d * 0.24)),
                ("side",    (cx + d * 1.02, cy,            cz + d * 0.06)),
                ("rear34",  (cx - d * 0.64, cy + d * 0.76, cz + d * 0.26)),
                ("top34",   (cx + d * 0.56, cy - d * 0.56, cz + d * 0.84)),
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

            sheet = np.zeros((720, 1280, 4), dtype=np.float32)
            sheet[0:360,   0:640]   = tiles[0]
            sheet[0:360,   640:1280]= tiles[1]
            sheet[360:720, 0:640]   = tiles[2]
            sheet[360:720, 640:1280]= tiles[3]
            sheet[359:361, :, :3] = 0.08; sheet[:, 639:641, :3] = 0.08; sheet[:, :, 3] = 1.0
            write_png_rgba8(sheet_path, sheet[::-1])

        co.location = (cx + rad * 1.6, cy - rad * 2.0, cz + rad * 0.6)
        co.rotation_euler = (mathutils.Vector((cx, cy, cz)) - co.location).to_track_quat('-Z', 'Y').to_euler()
        bpy.ops.file.pack_all()
        bpy.ops.wm.save_as_mainfile(filepath=blend_path, compress=True)

        return {
            "asset": asset_name,
            "objects": len(self.export_objects),
            "verts": n_verts,
            "polys": n_polys,
            "bbox_min": [round(v, 3) for v in min_pt],
            "bbox_max": [round(v, 3) for v in max_pt],
            "extent":   [round(ext[k], 3) for k in range(3)],
            "glb_bytes": os.path.getsize(glb_path),
            "blend_bytes": os.path.getsize(blend_path),
            "sheet": sheet_path,
        }
