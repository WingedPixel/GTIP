# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Sculpted Full-PBR Zoo, Forest & City Mammals for GTIP (Blender 5.3.1):
#   1. animal_lion     (African Male Lion — sculpted feline anatomy + layered 3D shaggy mane + PBR fur)
#   2. animal_bear     (Grizzly Bear — muscular shoulder hump + thick frosted fur + clawed paws)
#   3. animal_elephant (African Elephant — wrinkled pachyderm hide + fanned ears + S-trunk + ivory tusks)
#   4. animal_giraffe  (Reticulated Giraffe — Voronoi spotted velvet coat + towering neck + ossicones)
#   5. animal_zebra    (Plains Zebra — contoured equine body + wavy fur stripes + upright brush mane)
#   6. animal_deer     (White-Tailed Stag — slender russet body + branching multi-tine antlers + white tail)
#   7. animal_sloth    (Three-Toed Sloth — long shaggy clumps + cream face mask + 3 curved ivory claws)
#   8. animal_squirrel (Tree Squirrel — agile russet body + giant bushy S-curved plumed fur tail)
#
# Coordinate convention: -Y = nose (+Z GTIP forward), +Y = tail (-Z GTIP), +Z = up (+Y GTIP), Z_min = 0.0.
# Node naming: Body_*, Leg_FL*, Leg_FR*, Leg_BL*, Leg_BR*, Head_*/Neck_*/Mane_*/Ear_*/Antler_*/Trunk_*/Tusk_*, Tail_*.

import math
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from animal_kit import AnimalKit, REPO_ROOT

OUT_GLB   = os.path.join(REPO_ROOT, "assets", "models")
OUT_BLEND = os.path.join(REPO_ROOT, "assets", "models", "source")


# ---------------------------------------------------------------------------
# 1. African Male Lion (shoulder ~1.22m, length ~2.25m + sweeping tufted tail)
# ---------------------------------------------------------------------------
def build_lion():
    k = AnimalKit()
    # Sculpted muscular feline torso (deep ribcage -> athletic tucked waist -> powerful haunches)
    k.skin_tube("Body_Torso", [
        (0.0, -0.72, 1.00, 0.25, 0.28, 0.08, 0.08),
        (0.0, -0.45, 1.02, 0.34, 0.36, 0.10, 0.14),
        (0.0, -0.10, 0.99, 0.30, 0.31, 0.18, 0.08),
        (0.0,  0.30, 0.97, 0.26, 0.26, 0.24, 0.06),
        (0.0,  0.66, 0.99, 0.31, 0.31, 0.14, 0.10),
        (0.0,  0.90, 0.93, 0.21, 0.22, 0.08, 0.04),
    ], "fur_tawny", segs=20, sub_steps=3, uv_repeat_v=1.8)
    # Soft cream belly underside
    k.skin_tube("Body_Belly", [
        (0.0, -0.52, 0.78, 0.21, 0.14),
        (0.0,  0.00, 0.76, 0.20, 0.12),
        (0.0,  0.54, 0.78, 0.19, 0.12),
    ], "fur_cream", segs=14, sub_steps=2)

    # 4 Muscular feline legs with bent elbows/hocks & broad padded paws
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.25, -0.52, 0.92),
            (sx * 0.24, -0.46, 0.56),
            (sx * 0.23, -0.52, 0.24),
            (sx * 0.23, -0.54, 0.06),
        ], [(0.135, 0.155), (0.095, 0.105), (0.072, 0.078), (0.068, 0.072)],
        "fur_tawny", foot_mat="fur_tawny_lt", foot_type="paw", foot_scale=1.18)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.25,  0.60, 0.92),
            (sx * 0.24,  0.54, 0.54),
            (sx * 0.23,  0.68, 0.26),
            (sx * 0.23,  0.64, 0.06),
        ], [(0.155, 0.180), (0.100, 0.115), (0.072, 0.080), (0.066, 0.072)],
        "fur_tawny", foot_mat="fur_tawny_lt", foot_type="paw", foot_scale=1.15)

    # Layered Regal Sculptural Lion Mane (thick shaggy cape over shoulders, chest bib, crown ruff & side cheek ruffs — ZERO spikes!)
    k.skin_tube("Mane_Cape", [
        (0.0, -0.32, 1.04, 0.36, 0.38, 0.04, 0.14),
        (0.0, -0.58, 1.11, 0.44, 0.48, 0.02, 0.16),
        (0.0, -0.82, 1.14, 0.42, 0.46, 0.0,  0.14),
        (0.0, -0.98, 1.13, 0.31, 0.35, 0.0,  0.08),
    ], "fur_mane", segs=22, sub_steps=3, lump_amp=0.075, lump_seed=11)
    k.ellipsoid("Mane_ChestBib", (0.0, -0.68, 0.80), (0.31, 0.36, 0.28), "fur_mane", 16, 12, lump=0.07, seed=12)
    k.ellipsoid("Mane_CrownRuff", (0.0, -0.84, 1.38), (0.28, 0.26, 0.20), "fur_mane_mid", 14, 10, lump=0.08, seed=13)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Mane_CheekRuff_{sx>0}", (sx * 0.26, -0.86, 1.08), (0.18, 0.26, 0.28), "fur_mane_mid", 14, 10, lump=0.08, seed=14)
        k.ellipsoid(f"Mane_ShoulderRuff_{sx>0}", (sx * 0.28, -0.54, 1.02), (0.19, 0.28, 0.26), "fur_mane", 14, 10, lump=0.08, seed=15)

    # Sculpted regal feline skull, broad brow/cheeks, strong feline muzzle, whisker pads, nose & amber eyes
    k.skin_tube("Head_Skull", [
        (0.0, -0.86, 1.14, 0.23, 0.23),
        (0.0, -1.04, 1.13, 0.22, 0.21, 0.06, 0.06),
        (0.0, -1.18, 1.07, 0.16, 0.14, 0.08, 0.04),
        (0.0, -1.30, 1.04, 0.115, 0.105, 0.05, 0.0),
    ], "fur_tawny_lt", segs=18, sub_steps=2)
    # Lower jaw & pale cream chin + whisker pads
    k.ellipsoid("Head_Chin", (0.0, -1.23, 0.96), (0.085, 0.110, 0.052), "fur_cream", 12, 8)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Whisker_{sx>0}", (sx * 0.062, -1.28, 1.01), (0.058, 0.058, 0.050), "fur_cream", 10, 8)
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.118, -1.165, 1.165), (0.032, 0.028, 0.028), "eye_amber", 10, 8)
        k.ellipsoid(f"Head_Pupil_{sx>0}", (sx * 0.128, -1.186, 1.168), (0.014, 0.012, 0.016), "eye_black", 8, 6)
        k.ellipsoid(f"Ear_{sx>0}", (sx * 0.195, -0.96, 1.325), (0.068, 0.042, 0.078), "fur_tawny", 10, 8, rot=(0.15, sx * 0.22, -sx * 0.25))
        k.ellipsoid(f"Ear_Back_{sx>0}", (sx * 0.195, -0.935, 1.325), (0.054, 0.022, 0.062), "fur_mane", 8, 6, rot=(0.15, sx * 0.22, -sx * 0.25))
    k.ellipsoid("Head_Nose", (0.0, -1.365, 1.065), (0.054, 0.034, 0.036), "nose_black", 10, 8)

    # Sweeping feline S-curved tail with shaggy dark tuft
    k.skin_tube("Tail_Stem", [
        (0.0, 0.88, 0.96, 0.046, 0.046),
        (0.0, 1.18, 0.74, 0.034, 0.034),
        (0.0, 1.48, 0.56, 0.028, 0.028),
        (0.0, 1.68, 0.62, 0.026, 0.026),
    ], "fur_tawny", segs=10, sub_steps=2)
    k.skin_tube("Tail_Tuft", [
        (0.0, 1.64, 0.61, 0.048, 0.052),
        (0.0, 1.76, 0.64, 0.088, 0.095),
        (0.0, 1.90, 0.66, 0.032, 0.035),
    ], "fur_mane", segs=12, sub_steps=2, lump_amp=0.10, lump_seed=7)

    return k.export_and_verify("animal_lion", os.path.join(OUT_GLB, "animal_lion.glb"),
                               os.path.join(OUT_BLEND, "animal_lion.blend"))


# ---------------------------------------------------------------------------
# 2. North American Grizzly Bear (shoulder hump ~1.68m, length ~2.65m)
# ---------------------------------------------------------------------------
def build_bear():
    k = AnimalKit()
    # Heavy powerful grizzly torso with prominent muscular shoulder hump & thick fur clumps
    k.skin_tube("Body_Torso", [
        (0.0, -0.92, 1.18, 0.36, 0.38, 0.06, 0.08),
        (0.0, -0.48, 1.28, 0.52, 0.54, 0.08, 0.24),  # Iconic grizzly shoulder hump!
        (0.0,  0.04, 1.16, 0.56, 0.52, 0.12, 0.08),
        (0.0,  0.58, 1.14, 0.52, 0.50, 0.10, 0.06),
        (0.0,  0.98, 1.06, 0.36, 0.36, 0.08, 0.04),
    ], "fur_grizzly", segs=22, sub_steps=3, uv_repeat_v=2.0, lump_amp=0.045, lump_seed=21)
    # Smooth thick grizzly shoulder ruff blending seamlessly into neck
    k.ellipsoid("Body_ShoulderHump", (0.0, -0.52, 1.48), (0.44, 0.44, 0.30), "fur_grizzly", 16, 12, lump=0.04, seed=22)

    # 4 Thick muscular bear limbs with broad dark clawed paws
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.36, -0.58, 0.98),
            (sx * 0.35, -0.56, 0.54),
            (sx * 0.34, -0.60, 0.22),
            (sx * 0.34, -0.62, 0.06),
        ], [(0.22, 0.24), (0.17, 0.18), (0.145, 0.155), (0.14, 0.15)],
        "fur_grizzly", foot_mat="fur_grizzly_dk", foot_type="claws", foot_scale=1.08)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.36,  0.64, 0.96),
            (sx * 0.36,  0.62, 0.52),
            (sx * 0.35,  0.72, 0.22),
            (sx * 0.35,  0.68, 0.06),
        ], [(0.24, 0.26), (0.175, 0.185), (0.145, 0.155), (0.14, 0.15)],
        "fur_grizzly", foot_mat="fur_grizzly_dk", foot_type="claws", foot_scale=1.08)

    # Broad sculpted grizzly skull, dish-faced forehead, tapered tan snout, wet black nose & rounded ears
    k.skin_tube("Head_Skull", [
        (0.0, -0.84, 1.24, 0.34, 0.34),
        (0.0, -1.12, 1.25, 0.33, 0.31, 0.06, 0.06),
        (0.0, -1.34, 1.18, 0.20, 0.18),
    ], "fur_grizzly", segs=18, sub_steps=2, lump_amp=0.03, lump_seed=23)
    k.skin_tube("Head_Snout", [
        (0.0, -1.26, 1.17, 0.185, 0.165),
        (0.0, -1.48, 1.13, 0.135, 0.125),
        (0.0, -1.64, 1.11, 0.095, 0.088),
    ], "fur_snout_tan", segs=14, sub_steps=2)
    k.ellipsoid("Head_Nose", (0.0, -1.685, 1.13), (0.064, 0.044, 0.048), "nose_black", 10, 8)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.165, -1.32, 1.29), (0.032, 0.028, 0.028), "eye_black", 8, 6)
        k.ellipsoid(f"Ear_{sx>0}", (sx * 0.25, -1.04, 1.52), (0.095, 0.055, 0.105), "fur_grizzly_dk", 10, 8, rot=(0.0, sx * 0.28, -sx * 0.20))

    # Stubby fuzzy bear tail
    k.ellipsoid("Tail_Stub", (0.0, 1.08, 1.06), (0.11, 0.12, 0.11), "fur_grizzly_dk", 10, 8, lump=0.06, seed=24)

    return k.export_and_verify("animal_bear", os.path.join(OUT_GLB, "animal_bear.glb"),
                               os.path.join(OUT_BLEND, "animal_bear.blend"))


# ---------------------------------------------------------------------------
# 3. African Savanna Elephant (back ~3.15m for rider, length ~4.8m w/ trunk/tusks)
# ---------------------------------------------------------------------------
def build_elephant():
    k = AnimalKit()
    # Massive wrinkled pachyderm torso (tall broad shoulders -> dip -> rounded sloped rump)
    k.skin_tube("Body_Torso", [
        (0.0, -1.24, 2.38, 0.78, 0.80, 0.08, 0.10),
        (0.0, -0.68, 2.42, 0.94, 0.96, 0.08, 0.12),
        (0.0,  0.08, 2.26, 0.98, 0.96, 0.06, 0.06),
        (0.0,  0.86, 2.16, 0.86, 0.86, 0.10, 0.08),
        (0.0,  1.42, 1.98, 0.56, 0.58, 0.12, 0.04),
    ], "hide_elephant", segs=24, sub_steps=3, uv_repeat_v=2.4, lump_amp=0.025, lump_seed=31)

    # 4 Massive pillar legs with padded rounded feet & ivory toenails
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.58, -0.84, 1.78),
            (sx * 0.56, -0.86, 1.02),
            (sx * 0.56, -0.86, 0.30),
            (sx * 0.56, -0.86, 0.08),
        ], [0.38, 0.31, 0.28, 0.29], "hide_elephant", segs=16, foot_mat="hide_elephant_dk", foot_type="elephant")
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.56,  0.94, 1.72),
            (sx * 0.56,  0.96, 0.98),
            (sx * 0.55,  0.94, 0.30),
            (sx * 0.55,  0.94, 0.08),
        ], [0.37, 0.30, 0.27, 0.28], "hide_elephant", segs=16, foot_mat="hide_elephant_dk", foot_type="elephant")

    # Domed elephant cranium, twin forehead bosses, cheeks, lower lip & glossy eyes
    k.skin_tube("Head_Cranium", [
        (0.0, -1.18, 2.46, 0.62, 0.66),
        (0.0, -1.62, 2.54, 0.66, 0.72, 0.06, 0.14),
        (0.0, -2.02, 2.40, 0.46, 0.52, 0.10, 0.08),
    ], "hide_elephant", segs=20, sub_steps=2, lump_amp=0.02, lump_seed=32)
    k.ellipsoid("Head_Boss", (0.0, -1.56, 2.98), (0.50, 0.44, 0.32), "hide_elephant", 14, 10)
    k.ellipsoid("Head_LowerLip", (0.0, -2.04, 1.98), (0.24, 0.22, 0.16), "hide_elephant_dk", 10, 8)

    # S-Curved Prehensile Wrinkled Trunk tapering to nimble 2-lip tip
    k.skin_tube("Trunk_Main", [
        (0.0, -2.02, 2.30, 0.28, 0.28),
        (0.0, -2.42, 1.88, 0.22, 0.22),
        (0.0, -2.68, 1.32, 0.17, 0.17),
        (0.0, -2.62, 0.76, 0.13, 0.13),
        (0.0, -2.84, 0.54, 0.09, 0.085),
    ], "hide_elephant", segs=14, sub_steps=3, uv_repeat_v=3.2)

    for sx in (-1.0, 1.0):
        # Sweeping fanned African elephant ears (sculpted arched sheet + soft pinkish inner fold!)
        k.ellipsoid(f"Ear_Outer_{sx>0}", (sx * 0.96, -1.34, 2.50), (0.58, 0.12, 0.74), "hide_elephant_dk", 14, 10, rot=(0.08, -sx * 0.12, -sx * 0.34), lump=0.03, seed=33)
        k.ellipsoid(f"Ear_Inner_{sx>0}", (sx * 0.92, -1.40, 2.44), (0.44, 0.07, 0.54), "hide_ear_inner",   12, 8,  rot=(0.08, -sx * 0.12, -sx * 0.34))
        # Sweeping curved ivory tusks!
        k.skin_tube(f"Tusk_{sx>0}", [
            (sx * 0.28, -2.02, 2.04, 0.088, 0.088),
            (sx * 0.38, -2.52, 1.76, 0.066, 0.066),
            (sx * 0.42, -2.96, 1.74, 0.044, 0.044),
            (sx * 0.36, -3.26, 1.94, 0.014, 0.014),
        ], "ivory", segs=12, sub_steps=2)
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.56, -1.94, 2.48), (0.056, 0.056, 0.056), "eye_black", 8, 6)

    # Swishing tufted elephant tail
    k.skin_tube("Tail_Stem", [
        (0.0, 1.38, 2.12, 0.068, 0.068),
        (0.0, 1.66, 1.66, 0.046, 0.046),
        (0.0, 1.78, 1.22, 0.036, 0.036),
    ], "hide_elephant_dk", segs=10, sub_steps=2)
    k.ellipsoid("Tail_Tuft", (0.0, 1.82, 1.10), (0.065, 0.070, 0.18), "fur_dark", 10, 8, lump=0.08, seed=34)

    return k.export_and_verify("animal_elephant", os.path.join(OUT_GLB, "animal_elephant.glb"),
                               os.path.join(OUT_BLEND, "animal_elephant.blend"))


# ---------------------------------------------------------------------------
# 4. Reticulated Giraffe (back ~2.70m for rider, towering head ~5.25m!)
# ---------------------------------------------------------------------------
def build_giraffe():
    k = AnimalKit()
    # Iconic sloped giraffe torso (tall broad chest sloping cleanly down to lower hindquarters)
    k.skin_tube("Body_Torso", [
        (0.0, -0.78, 2.34, 0.36, 0.44, 0.08, 0.12),
        (0.0, -0.40, 2.32, 0.46, 0.54, 0.10, 0.14),
        (0.0,  0.12, 2.18, 0.44, 0.48, 0.14, 0.08),
        (0.0,  0.62, 2.06, 0.41, 0.44, 0.12, 0.06),
        (0.0,  0.94, 1.98, 0.26, 0.28, 0.08, 0.04),
    ], "fur_giraffe", segs=20, sub_steps=3, uv_repeat_v=1.6, uv_repeat_u=1.4)
    k.skin_tube("Body_Belly", [
        (0.0, -0.45, 1.88, 0.30, 0.18),
        (0.0,  0.10, 1.82, 0.28, 0.16),
        (0.0,  0.55, 1.78, 0.24, 0.14),
    ], "fur_cream", segs=14, sub_steps=2)

    # 4 Towering slender articulated giraffe legs with knees & dark hooves
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.26, -0.64, 2.00),
            (sx * 0.25, -0.66, 1.06),
            (sx * 0.24, -0.68, 0.24),
            (sx * 0.24, -0.68, 0.08),
        ], [0.135, 0.086, 0.064, 0.068], "fur_giraffe", segs=12, foot_mat="hoof_dark", foot_type="hoof", hoof_h=0.11)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.25,  0.66, 1.84),
            (sx * 0.25,  0.62, 1.02),
            (sx * 0.24,  0.74, 0.26),
            (sx * 0.24,  0.70, 0.08),
        ], [0.145, 0.084, 0.062, 0.066], "fur_giraffe", segs=12, foot_mat="hoof_dark", foot_type="hoof", hoof_h=0.11)

    # Graceful towering arched neck + crisp dorsal chestnut brush mane
    k.skin_tube("Neck_Main", [
        (0.0, -0.58, 2.42, 0.27, 0.32),
        (0.0, -0.82, 3.25, 0.21, 0.24),
        (0.0, -1.04, 4.10, 0.16, 0.19),
        (0.0, -1.24, 4.78, 0.125, 0.145),
    ], "fur_giraffe", segs=16, sub_steps=3, uv_repeat_v=2.2)
    k.skin_tube("Neck_Mane", [
        (0.0, -0.34, 2.52, 0.045, 0.095),
        (0.0, -0.64, 3.32, 0.038, 0.085),
        (0.0, -0.90, 4.14, 0.034, 0.075),
        (0.0, -1.12, 4.76, 0.028, 0.060),
    ], "fur_mane", segs=10, sub_steps=2)

    # Delicate sculpted giraffe head, long tapered cream muzzle, eyes, flared ears & twin ossicones!
    k.skin_tube("Head_Skull", [
        (0.0, -1.20, 4.82, 0.165, 0.185),
        (0.0, -1.44, 4.80, 0.140, 0.155),
        (0.0, -1.70, 4.72, 0.095, 0.105),
        (0.0, -1.94, 4.66, 0.074, 0.072),
    ], "fur_giraffe", segs=14, sub_steps=2)
    k.ellipsoid("Head_Muzzle", (0.0, -1.92, 4.66), (0.076, 0.105, 0.074), "fur_cream", 10, 8)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.135, -1.42, 4.88), (0.030, 0.028, 0.028), "eye_black", 8, 6)
        k.skin_tube(f"Ossicone_{sx>0}", [
            (sx * 0.072, -1.24, 4.96, 0.028, 0.028),
            (sx * 0.092, -1.20, 5.26, 0.022, 0.022),
        ], "fur_giraffe", segs=8, sub_steps=1)
        k.ellipsoid(f"Ossicone_Tip_{sx>0}", (sx * 0.094, -1.19, 5.28), (0.035, 0.035, 0.042), "fur_dark", 8, 6)
        k.ellipsoid(f"Ear_{sx>0}", (sx * 0.22, -1.14, 4.90), (0.135, 0.048, 0.056), "fur_giraffe", 10, 8, rot=(0.0, -sx * 0.15, sx * 0.25))

    # Swishing tufted giraffe tail
    k.skin_tube("Tail_Stem", [
        (0.0, 0.92, 2.00, 0.040, 0.040),
        (0.0, 1.08, 1.56, 0.028, 0.028),
        (0.0, 1.15, 1.16, 0.022, 0.022),
    ], "fur_cream", segs=8, sub_steps=2)
    k.ellipsoid("Tail_Tuft", (0.0, 1.16, 1.04), (0.052, 0.054, 0.16), "fur_dark", 10, 8, lump=0.08, seed=41)

    return k.export_and_verify("animal_giraffe", os.path.join(OUT_GLB, "animal_giraffe.glb"),
                               os.path.join(OUT_BLEND, "animal_giraffe.blend"))


# ---------------------------------------------------------------------------
# 5. Plains Zebra (back ~1.62m, head ~2.22m, sleek contoured equine stripes)
# ---------------------------------------------------------------------------
def build_zebra():
    k = AnimalKit()
    # Sleek athletic equine barrel torso with continuous wavy black-and-white fur stripes!
    k.skin_tube("Body_Torso", [
        (0.0, -0.76, 1.28, 0.26, 0.30, 0.06, 0.10),
        (0.0, -0.34, 1.28, 0.35, 0.37, 0.08, 0.12),
        (0.0,  0.14, 1.25, 0.35, 0.36, 0.10, 0.06),
        (0.0,  0.58, 1.27, 0.34, 0.35, 0.10, 0.08),
        (0.0,  0.88, 1.24, 0.24, 0.25, 0.08, 0.04),
    ], "fur_zebra", segs=22, sub_steps=3, uv_repeat_v=1.8, uv_repeat_u=1.0)

    # 4 Slender articulated equine legs with fetlocks & black hooves
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.20, -0.54, 1.06),
            (sx * 0.20, -0.56, 0.56),
            (sx * 0.20, -0.56, 0.16),
            (sx * 0.20, -0.58, 0.06),
        ], [0.105, 0.068, 0.052, 0.054], "fur_zebra", segs=12, foot_mat="hoof_dark", foot_type="hoof", hoof_h=0.09)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.21,  0.60, 1.04),
            (sx * 0.21,  0.56, 0.56),
            (sx * 0.20,  0.68, 0.20),
            (sx * 0.20,  0.64, 0.06),
        ], [0.125, 0.072, 0.052, 0.054], "fur_zebra", segs=12, foot_mat="hoof_dark", foot_type="hoof", hoof_h=0.09)

    # Arched equine neck + upright spiky black-and-white brush mane
    k.skin_tube("Neck_Main", [
        (0.0, -0.54, 1.34, 0.22, 0.26),
        (0.0, -0.78, 1.66, 0.18, 0.22),
        (0.0, -1.02, 1.98, 0.145, 0.165),
    ], "fur_zebra", segs=16, sub_steps=3, uv_repeat_v=1.2)
    k.skin_tube("Neck_Mane", [
        (0.0, -0.40, 1.50, 0.042, 0.115),
        (0.0, -0.66, 1.80, 0.040, 0.115),
        (0.0, -0.92, 2.10, 0.036, 0.100),
    ], "fur_dark", segs=10, sub_steps=2, lump_amp=0.08, lump_seed=51)

    # Sculpted equine head, dark velvety muzzle, eyes & pointed upright striped ears
    k.skin_tube("Head_Skull", [
        (0.0, -0.98, 2.02, 0.145, 0.165),
        (0.0, -1.24, 1.96, 0.120, 0.135),
        (0.0, -1.46, 1.88, 0.092, 0.100),
    ], "fur_zebra", segs=14, sub_steps=2)
    k.skin_tube("Head_Muzzle", [
        (0.0, -1.40, 1.90, 0.096, 0.102),
        (0.0, -1.62, 1.82, 0.078, 0.076),
    ], "fur_dark", segs=12, sub_steps=1)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.112, -1.18, 2.04), (0.026, 0.026, 0.024), "eye_black", 8, 6)
        k.ellipsoid(f"Ear_{sx>0}", (sx * 0.105, -0.98, 2.22), (0.042, 0.048, 0.125), "fur_zebra", 10, 8, rot=(-0.15, sx * 0.18, 0.0))

    # Swishing black-tufted equine tail
    k.skin_tube("Tail_Stem", [
        (0.0, 0.86, 1.34, 0.042, 0.042),
        (0.0, 1.02, 1.02, 0.032, 0.032),
        (0.0, 1.08, 0.72, 0.028, 0.028),
    ], "fur_white", segs=8, sub_steps=2)
    k.ellipsoid("Tail_Tuft", (0.0, 1.10, 0.60), (0.068, 0.072, 0.18), "fur_dark", 10, 8, lump=0.08, seed=52)

    return k.export_and_verify("animal_zebra", os.path.join(OUT_GLB, "animal_zebra.glb"),
                               os.path.join(OUT_BLEND, "animal_zebra.blend"))


# ---------------------------------------------------------------------------
# 6. White-Tailed Forest Stag (back ~1.38m, antler crown ~2.52m!)
# ---------------------------------------------------------------------------
def build_deer():
    k = AnimalKit()
    # Graceful slender russet cervine torso + cream underbelly + white rump patch
    k.skin_tube("Body_Torso", [
        (0.0, -0.62, 1.12, 0.21, 0.25, 0.08, 0.08),
        (0.0, -0.24, 1.12, 0.28, 0.30, 0.12, 0.10),
        (0.0,  0.22, 1.09, 0.26, 0.28, 0.18, 0.06),
        (0.0,  0.62, 1.11, 0.26, 0.28, 0.12, 0.08),
        (0.0,  0.80, 1.08, 0.17, 0.18, 0.08, 0.04),
    ], "fur_russet", segs=20, sub_steps=3, uv_repeat_v=1.6)
    k.skin_tube("Body_Belly", [
        (0.0, -0.32, 0.90, 0.18, 0.12),
        (0.0,  0.18, 0.90, 0.17, 0.11),
        (0.0,  0.54, 0.92, 0.15, 0.10),
    ], "fur_cream", segs=12, sub_steps=2)
    k.ellipsoid("Body_Rump", (0.0, 0.78, 1.07), (0.16, 0.10, 0.17), "fur_white", 12, 8)

    # 4 Delicate long articulated deer legs with dark cloven hooves
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.17, -0.46, 0.94),
            (sx * 0.17, -0.46, 0.50),
            (sx * 0.17, -0.47, 0.14),
            (sx * 0.17, -0.48, 0.05),
        ], [0.080, 0.048, 0.036, 0.038], "fur_russet", segs=10, foot_mat="hoof_dark", foot_type="hoof", hoof_h=0.08)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.17,  0.54, 0.92),
            (sx * 0.17,  0.50, 0.52),
            (sx * 0.17,  0.60, 0.18),
            (sx * 0.17,  0.56, 0.05),
        ], [0.095, 0.050, 0.036, 0.038], "fur_russet", segs=10, foot_mat="hoof_dark", foot_type="hoof", hoof_h=0.08)

    # Slender upright neck with flush cream throat bib, sculpted stag head, alert cupped ears & branching antlers!
    k.skin_tube("Neck_Main", [
        (0.0, -0.46, 1.18, 0.165, 0.185),
        (0.0, -0.64, 1.46, 0.125, 0.142),
        (0.0, -0.80, 1.74, 0.098, 0.108),
    ], "fur_russet", segs=14, sub_steps=2)
    k.skin_tube("Head_Skull", [
        (0.0, -0.76, 1.78, 0.118, 0.128),
        (0.0, -0.94, 1.76, 0.105, 0.110),
        (0.0, -1.08, 1.71, 0.072, 0.074),
        (0.0, -1.20, 1.67, 0.050, 0.048),
    ], "fur_russet", segs=14, sub_steps=2)
    k.ellipsoid("Head_Nose", (0.0, -1.23, 1.68), (0.034, 0.026, 0.028), "nose_black", 8, 6)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.088, -0.94, 1.80), (0.022, 0.022, 0.022), "eye_black", 8, 6)
        k.ellipsoid(f"Ear_{sx>0}", (sx * 0.145, -0.76, 1.90), (0.095, 0.036, 0.052), "fur_russet", 10, 8, rot=(0.0, -sx * 0.35, sx * 0.25))
        # Majestic branching multi-tine stag antlers (main beam + brow tine + G2 + G3!)
        k.skin_tube(f"Antler_Main_{sx>0}", [
            (sx * 0.058, -0.84, 1.88, 0.024, 0.024),
            (sx * 0.22,  -0.78, 2.12, 0.019, 0.019),
            (sx * 0.36,  -0.84, 2.34, 0.015, 0.015),
            (sx * 0.30,  -1.02, 2.50, 0.007, 0.007),
        ], "antler", segs=8, sub_steps=2)
        k.skin_tube(f"Antler_Brow_{sx>0}", [
            (sx * 0.12, -0.82, 1.98, 0.014, 0.014),
            (sx * 0.15, -0.98, 2.16, 0.006, 0.006),
        ], "antler", segs=6, sub_steps=1)
        k.skin_tube(f"Antler_G2_{sx>0}", [
            (sx * 0.26, -0.79, 2.18, 0.014, 0.014),
            (sx * 0.22, -0.86, 2.48, 0.006, 0.006),
        ], "antler", segs=6, sub_steps=1)
        k.skin_tube(f"Antler_G3_{sx>0}", [
            (sx * 0.34, -0.86, 2.32, 0.012, 0.012),
            (sx * 0.42, -0.94, 2.52, 0.005, 0.005),
        ], "antler", segs=6, sub_steps=1)

    # Fluffy iconic white-tailed deer tail
    k.skin_tube("Tail_Plume", [
        (0.0, 0.80, 1.12, 0.055, 0.065),
        (0.0, 0.92, 1.06, 0.072, 0.088),
        (0.0, 0.96, 0.94, 0.032, 0.038),
    ], "fur_white", segs=10, sub_steps=2, lump_amp=0.06, lump_seed=61)

    return k.export_and_verify("animal_deer", os.path.join(OUT_GLB, "animal_deer.glb"),
                               os.path.join(OUT_BLEND, "animal_deer.blend"))


# ---------------------------------------------------------------------------
# 7. Three-Toed City Sloth (shaggy coarse fur + cream face mask + 3 long claws!)
# ---------------------------------------------------------------------------
def build_sloth():
    k = AnimalKit()
    # Shaggy hunched sloth torso with soft organic fur mantle (no porcupine spikes!)
    k.skin_tube("Body_Torso", [
        (0.0, -0.34, 0.48, 0.18, 0.17),
        (0.0, -0.10, 0.50, 0.26, 0.24, 0.06, 0.14),
        (0.0,  0.18, 0.46, 0.25, 0.23, 0.06, 0.08),
        (0.0,  0.38, 0.42, 0.15, 0.14),
    ], "fur_sloth", segs=18, sub_steps=3, lump_amp=0.055, lump_seed=71)
    k.ellipsoid("Body_ShagHump", (0.0, -0.06, 0.58), (0.21, 0.25, 0.16), "fur_sloth_dk", 14, 10, lump=0.06, seed=72)

    # 4 Long lanky climbing sloth limbs + 3 iconic curved pale ivory claws per paw!
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.21, -0.22, 0.48),
            (sx * 0.28, -0.24, 0.24),
            (sx * 0.26, -0.28, 0.04),
        ], [0.075, 0.062, 0.052], "fur_sloth_dk", segs=10, foot_mat="fur_sloth_dk", foot_type="claws", foot_scale=1.22)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.20,  0.22, 0.44),
            (sx * 0.26,  0.24, 0.22),
            (sx * 0.24,  0.20, 0.04),
        ], [0.076, 0.060, 0.050], "fur_sloth_dk", segs=10, foot_mat="fur_sloth_dk", foot_type="claws", foot_scale=1.18)

    # Cute rounded sloth head, pale cream face mask, iconic dark eye patches & button nose
    k.ellipsoid("Head_Cranium", (0.0, -0.38, 0.55), (0.168, 0.158, 0.152), "fur_sloth", 16, 12, lump=0.04, seed=74)
    k.ellipsoid("Head_FaceMask", (0.0, -0.455, 0.545), (0.132, 0.095, 0.118), "fur_cream", 14, 10)
    k.ellipsoid("Head_Nose", (0.0, -0.548, 0.525), (0.030, 0.024, 0.022), "nose_black", 8, 6)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_EyeBand_{sx>0}", (sx * 0.068, -0.508, 0.562), (0.044, 0.028, 0.028), "fur_dark", 10, 8, rot=(0, -sx * 0.18, 0))
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.066, -0.532, 0.566), (0.017, 0.015, 0.016), "eye_black", 8, 6)

    # Stubby fuzzy tail
    k.ellipsoid("Tail_Stub", (0.0, 0.40, 0.42), (0.068, 0.088, 0.068), "fur_sloth_dk", 10, 8, lump=0.06, seed=75)

    return k.export_and_verify("animal_sloth", os.path.join(OUT_GLB, "animal_sloth.glb"),
                               os.path.join(OUT_BLEND, "animal_sloth.blend"))


# ---------------------------------------------------------------------------
# 8. Tree Squirrel (agile russet body + giant bushy S-curved plumed tail!)
# ---------------------------------------------------------------------------
def build_squirrel():
    k = AnimalKit()
    # Arched compact russet body + soft cream belly
    k.skin_tube("Body_Torso", [
        (0.0, -0.18, 0.18, 0.082, 0.084),
        (0.0, -0.04, 0.18, 0.108, 0.106, 0.10, 0.08),
        (0.0,  0.10, 0.16, 0.112, 0.108, 0.08, 0.10),
        (0.0,  0.21, 0.14, 0.072, 0.074),
    ], "fur_russet", segs=16, sub_steps=2, lump_amp=0.03, lump_seed=81)
    k.ellipsoid("Body_Belly", (0.0, -0.01, 0.115), (0.078, 0.145, 0.056), "fur_cream", 12, 8)

    # 4 Quick scampering squirrel limbs
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.075, -0.11, 0.14),
            (sx * 0.078, -0.10, 0.07),
            (sx * 0.076, -0.13, 0.018),
        ], [0.032, 0.022, 0.016], "fur_russet", segs=8, foot_mat="fur_russet_dk", foot_type="paw", foot_scale=1.10)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.084,  0.10, 0.15),
            (sx * 0.088,  0.07, 0.08),
            (sx * 0.082,  0.12, 0.018),
        ], [0.046, 0.028, 0.018], "fur_russet", segs=8, foot_mat="fur_russet_dk", foot_type="paw", foot_scale=1.20)

    # Alert squirrel head, pointed tufted ears, big glossy dark eyes & button nose
    k.skin_tube("Head_Skull", [
        (0.0, -0.15, 0.22, 0.078, 0.074),
        (0.0, -0.24, 0.24, 0.078, 0.072),
        (0.0, -0.32, 0.225, 0.040, 0.036),
    ], "fur_russet", segs=14, sub_steps=2)
    k.ellipsoid("Head_Nose", (0.0, -0.34, 0.228), (0.020, 0.018, 0.016), "nose_black", 8, 6)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.062, -0.262, 0.262), (0.019, 0.018, 0.018), "eye_black", 8, 6)
        k.skin_tube(f"Ear_{sx>0}", [
            (sx * 0.052, -0.18, 0.30, 0.022, 0.018),
            (sx * 0.068, -0.17, 0.37, 0.014, 0.012),
            (sx * 0.072, -0.165, 0.40, 0.004, 0.004),
        ], "fur_russet_dk", segs=8, sub_steps=1)

    # Signature giant bushy S-curved plumed fur tail arching high over its back!
    k.skin_tube("Tail_Plume", [
        (0.0,  0.18, 0.16, 0.042, 0.042),
        (0.0,  0.30, 0.28, 0.084, 0.095),
        (0.0,  0.29, 0.42, 0.105, 0.118),
        (0.0,  0.16, 0.50, 0.090, 0.100),
        (0.0,  0.04, 0.46, 0.048, 0.052),
    ], "fur_russet_dk", segs=16, sub_steps=3, lump_amp=0.08, lump_seed=82)

    return k.export_and_verify("animal_squirrel", os.path.join(OUT_GLB, "animal_squirrel.glb"),
                               os.path.join(OUT_BLEND, "animal_squirrel.blend"))


def build_all():
    builders = [
        build_lion,
        build_bear,
        build_elephant,
        build_giraffe,
        build_zebra,
        build_deer,
        build_sloth,
        build_squirrel,
    ]
    return {"models": [fn() for fn in builders]}


if __name__ == "__main__":
    print(build_all())
