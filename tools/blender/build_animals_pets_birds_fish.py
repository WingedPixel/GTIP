# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Sculpted Full-PBR Companion Pets, Birds, Cave Bat & Tropical Reef Fish for GTIP (Blender 5.3.1):
#   1. animal_dog     (Companion Dog — fur shader + fleet coat tint + red collar & gold tag + floppy ears)
#   2. animal_cat     (House Cat — velvet fur shader + fleet coat tint + emerald eyes + pink ears/nose)
#   3. animal_penguin (Emperor Penguin — waterproof plumage + golden neck collar + flippers + webbed feet)
#   4. bird_pigeon    (Urban Rock Pigeon — iridescent neck + cambered double-sided wings w/ dark wing bars)
#   5. bird_gull      (Coastal Seagull — sleek white plumage + 1.34m gull-cambered soaring wings)
#   6. cave_bat       (Nocturnal Cave Bat — furry dark body + scalloped leathery wings + amber eyes)
#   7. fish           (Tropical Reef Fish — iridescent scales + forked tail + dorsal/pectoral fins)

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
# 1. Companion Dog (height ~0.72m, length ~1.08m, tintable fur + untinted collar/eyes/nose)
# ---------------------------------------------------------------------------
def build_dog():
    k = AnimalKit()
    # Sculpted athletic dog torso (broad chest -> tucked waist -> rounded hindquarters + fluffy chest ruff)
    k.skin_tube("Body_Torso", [
        (0.0, -0.34, 0.44, 0.125, 0.145, 0.08, 0.06),
        (0.0, -0.14, 0.43, 0.158, 0.162, 0.12, 0.08),
        (0.0,  0.08, 0.42, 0.136, 0.138, 0.22, 0.04),
        (0.0,  0.26, 0.43, 0.145, 0.148, 0.12, 0.08),
        (0.0,  0.38, 0.40, 0.095, 0.100, 0.08, 0.04),
    ], "fur_white", segs=18, sub_steps=3, uv_repeat_v=1.5)
    k.ellipsoid("Body_ChestRuff", (0.0, -0.29, 0.39), (0.128, 0.115, 0.122), "fur_cream", 12, 8, lump=0.05, seed=91)
    k.skin_tube("Body_Belly", [
        (0.0, -0.20, 0.32, 0.105, 0.072),
        (0.0,  0.16, 0.33, 0.095, 0.064),
    ], "fur_cream", segs=12, sub_steps=1)

    # 4 Articulated canine legs with padded paws
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.108, -0.22, 0.38),
            (sx * 0.106, -0.20, 0.20),
            (sx * 0.104, -0.23, 0.03),
        ], [0.052, 0.036, 0.028], "fur_white", segs=10, foot_mat="fur_cream", foot_type="paw", foot_scale=1.18)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.110,  0.23, 0.38),
            (sx * 0.108,  0.20, 0.21),
            (sx * 0.106,  0.27, 0.10),
            (sx * 0.104,  0.24, 0.03),
        ], [0.062, 0.042, 0.030, 0.027], "fur_white", segs=10, foot_mat="fur_cream", foot_type="paw", foot_scale=1.16)

    # Arched canine neck + proud bright red leather collar & shiny metallic gold ID tag!
    k.skin_tube("Neck_Main", [
        (0.0, -0.25, 0.45, 0.098, 0.102),
        (0.0, -0.34, 0.56, 0.086, 0.090),
    ], "fur_white", segs=14, sub_steps=2)
    k.skin_tube("Collar_Band", [
        (0.0, -0.270, 0.474, 0.116, 0.120),
        (0.0, -0.312, 0.520, 0.110, 0.114),
    ], "collar_red", segs=16, sub_steps=1, cap_start=False, cap_end=False)
    k.ellipsoid("Collar_Tag", (0.0, -0.408, 0.448), (0.022, 0.010, 0.025), "tag_gold", 10, 8)

    # Friendly sculpted dog head with natural forehead stop, fuller muzzle, wet black nose & floppy ears
    k.ellipsoid("Head_Cranium", (0.0, -0.365, 0.605), (0.106, 0.114, 0.104), "fur_white", 16, 12)
    k.skin_tube("Head_Snout", [
        (0.0, -0.435, 0.578, 0.068, 0.062),
        (0.0, -0.515, 0.568, 0.056, 0.052),
        (0.0, -0.565, 0.562, 0.046, 0.044),
    ], "fur_white", segs=14, sub_steps=2)
    k.ellipsoid("Head_Nose", (0.0, -0.592, 0.570), (0.030, 0.022, 0.024), "nose_black", 10, 8)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.058, -0.455, 0.625), (0.017, 0.015, 0.017), "eye_black", 8, 6)
        k.skin_tube(f"Ear_{sx>0}", [
            (sx * 0.088, -0.34, 0.665, 0.032, 0.036),
            (sx * 0.122, -0.34, 0.610, 0.026, 0.044),
            (sx * 0.126, -0.35, 0.530, 0.016, 0.034),
        ], "fur_cream", segs=10, sub_steps=2)

    # Happy curved upright feathered wagging tail
    k.skin_tube("Tail_Plume", [
        (0.0, 0.36, 0.45, 0.034, 0.034),
        (0.0, 0.48, 0.58, 0.032, 0.040),
        (0.0, 0.45, 0.70, 0.018, 0.024),
    ], "fur_cream", segs=10, sub_steps=2, lump_amp=0.05, lump_seed=92)

    return k.export_and_verify("animal_dog", os.path.join(OUT_GLB, "animal_dog.glb"),
                               os.path.join(OUT_BLEND, "animal_dog.blend"))


# ---------------------------------------------------------------------------
# 2. House Cat (height ~0.41m, length ~0.62m, velvet tintable fur + pink ears/nose + emerald eyes)
# ---------------------------------------------------------------------------
def build_cat():
    k = AnimalKit()
    # Slender graceful lithe feline body
    k.skin_tube("Body_Torso", [
        (0.0, -0.19, 0.23, 0.064, 0.070),
        (0.0, -0.07, 0.225, 0.078, 0.080, 0.10, 0.06),
        (0.0,  0.06, 0.220, 0.070, 0.072, 0.18, 0.06),
        (0.0,  0.17, 0.230, 0.076, 0.078, 0.10, 0.08),
        (0.0,  0.23, 0.220, 0.050, 0.052),
    ], "fur_white", segs=16, sub_steps=3, uv_repeat_v=1.4)

    # 4 Slender graceful feline legs & dainty paws
    for sx, tag in [(-1.0, "Leg_FL"), (1.0, "Leg_FR")]:
        k.limb_chain(tag, [
            (sx * 0.054, -0.14, 0.20),
            (sx * 0.052, -0.13, 0.10),
            (sx * 0.050, -0.15, 0.015),
        ], [0.025, 0.018, 0.014], "fur_white", segs=10, foot_mat="fur_white", foot_type="paw", foot_scale=1.12)
    for sx, tag in [(-1.0, "Leg_BL"), (1.0, "Leg_BR")]:
        k.limb_chain(tag, [
            (sx * 0.056,  0.14, 0.20),
            (sx * 0.054,  0.12, 0.11),
            (sx * 0.052,  0.17, 0.055),
            (sx * 0.050,  0.15, 0.015),
        ], [0.031, 0.021, 0.015, 0.014], "fur_white", segs=10, foot_mat="fur_white", foot_type="paw", foot_scale=1.10)

    # Short arched neck, round sculpted feline head, cheek puffs, pink nose, emerald eyes & crisp pointed ears
    k.skin_tube("Neck_Main", [
        (0.0, -0.17, 0.24, 0.048, 0.050),
        (0.0, -0.22, 0.30, 0.044, 0.046),
    ], "fur_white", segs=12, sub_steps=1)
    k.ellipsoid("Head_Cranium", (0.0, -0.245, 0.312), (0.072, 0.070, 0.066), "fur_white", 16, 12)
    k.ellipsoid("Head_Muzzle", (0.0, -0.305, 0.292), (0.036, 0.030, 0.026), "fur_white", 10, 8)
    k.ellipsoid("Head_Nose", (0.0, -0.334, 0.298), (0.013, 0.009, 0.010), "nose_pink", 8, 6)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.034, -0.292, 0.324), (0.013, 0.011, 0.014), "eye_emerald", 8, 6)
        k.ellipsoid(f"Head_Pupil_{sx>0}", (sx * 0.035, -0.301, 0.324), (0.004, 0.004, 0.010), "eye_black", 6, 6)
        k.skin_tube(f"Ear_Outer_{sx>0}", [
            (sx * 0.042, -0.232, 0.355, 0.026, 0.018),
            (sx * 0.054, -0.230, 0.392, 0.016, 0.012),
            (sx * 0.060, -0.228, 0.415, 0.004, 0.004),
        ], "fur_white", segs=8, sub_steps=1)
        k.skin_tube(f"Ear_Inner_{sx>0}", [
            (sx * 0.043, -0.242, 0.358, 0.015, 0.009),
            (sx * 0.054, -0.237, 0.402, 0.004, 0.003),
        ], "ear_pink", segs=6, sub_steps=1)

    # Tall gracefully S-curved upright feline tail
    k.skin_tube("Tail_Plume", [
        (0.0, 0.22, 0.23, 0.019, 0.019),
        (0.0, 0.30, 0.34, 0.016, 0.016),
        (0.0, 0.31, 0.46, 0.014, 0.014),
        (0.0, 0.25, 0.52, 0.010, 0.010),
    ], "fur_white", segs=10, sub_steps=3)

    return k.export_and_verify("animal_cat", os.path.join(OUT_GLB, "animal_cat.glb"),
                               os.path.join(OUT_BLEND, "animal_cat.blend"))


# ---------------------------------------------------------------------------
# 3. Emperor Penguin (height ~1.06m, hydrodynamic tuxedo plumage + golden collar)
# ---------------------------------------------------------------------------
def build_penguin():
    k = AnimalKit()
    # Sleek vertical teardrop torso (slate-black dorsal + gleaming white belly sitting cleanly proud on front!)
    k.skin_tube("Body_Back", [
        (0.0,  0.03, 0.10, 0.155, 0.135),
        (0.0,  0.03, 0.36, 0.228, 0.190),
        (0.0,  0.02, 0.64, 0.200, 0.172),
        (0.0,  0.00, 0.80, 0.140, 0.130),
    ], "feather_peng_blk", segs=22, sub_steps=3)
    k.skin_tube("Body_Belly", [
        (0.0, -0.055, 0.13, 0.138, 0.128),
        (0.0, -0.088, 0.38, 0.195, 0.155),
        (0.0, -0.078, 0.64, 0.168, 0.138),
        (0.0, -0.055, 0.76, 0.125, 0.105),
    ], "feather_white", segs=18, sub_steps=2)
    k.skin_tube("Body_Tail", [
        (0.0, 0.16, 0.18, 0.068, 0.045),
        (0.0, 0.31, 0.09, 0.016, 0.012),
    ], "feather_peng_blk", segs=8, sub_steps=1)

    # Golden Emperor ear-collar, sculpted tuxedo head, eyes & slender curved orange beak
    k.ellipsoid("Head_GoldCollar", (0.0, -0.055, 0.76), (0.148, 0.138, 0.085), "feather_peng_gld", 14, 10)
    k.ellipsoid("Head_Cranium", (0.0, -0.03, 0.90), (0.142, 0.156, 0.148), "feather_peng_blk", 16, 12)
    k.skin_tube("Head_Beak", [
        (0.0, -0.16, 0.89, 0.042, 0.038),
        (0.0, -0.28, 0.865, 0.024, 0.022),
        (0.0, -0.37, 0.835, 0.006, 0.006),
    ], "beak_orange", segs=10, sub_steps=2)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_EarPatch_{sx>0}", (sx * 0.128, -0.04, 0.865), (0.026, 0.056, 0.052), "feather_peng_gld", 10, 8)
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.105, -0.125, 0.925), (0.020, 0.018, 0.018), "eye_black", 8, 6)

    # Swept hydrodynamic flippers (Flip_L -> part 1, Flip_R -> part 2) & webbed orange feet (Foot_L/R -> 3/4)
    for sx, tag in [(-1.0, "Flip_L"), (1.0, "Flip_R")]:
        k.skin_tube(tag, [
            (sx * 0.215,  0.00, 0.67, 0.042, 0.075),
            (sx * 0.265,  0.01, 0.48, 0.032, 0.088),
            (sx * 0.255,  0.03, 0.26, 0.020, 0.056),
            (sx * 0.230,  0.04, 0.16, 0.008, 0.022),
        ], "feather_peng_blk", segs=12, sub_steps=2)
    for sx, tag in [(-1.0, "Foot_L"), (1.0, "Foot_R")]:
        k.ellipsoid(tag, (sx * 0.105, -0.08, 0.032), (0.074, 0.125, 0.032), "beak_orange", 10, 8, rot=(0, 0, -sx * 0.18))

    return k.export_and_verify("animal_penguin", os.path.join(OUT_GLB, "animal_penguin.glb"),
                               os.path.join(OUT_BLEND, "animal_penguin.blend"))


# ---------------------------------------------------------------------------
# 4. Urban Rock Pigeon (wingspan ~0.78m, iridescent neck + cambered wings + ground walk/peck)
# ---------------------------------------------------------------------------
def build_pigeon():
    k = AnimalKit()
    # Plump dove body & fanned dark-tipped tail
    k.skin_tube("Body_Torso", [
        (0.0, -0.14, 0.20, 0.068, 0.072),
        (0.0, -0.02, 0.19, 0.092, 0.094, 0.08, 0.04),
        (0.0,  0.12, 0.18, 0.074, 0.070),
        (0.0,  0.22, 0.165, 0.036, 0.026),
    ], "feather_slate", segs=16, sub_steps=2)
    k.skin_tube("Body_Tail", [
        (0.0, 0.16, 0.17, 0.050, 0.016),
        (0.0, 0.26, 0.155, 0.072, 0.012),
        (0.0, 0.34, 0.145, 0.085, 0.008),
    ], "feather_dark", segs=10, sub_steps=1)

    # Coral-pink legs & 3-toed feet grounded cleanly at Z = 0
    for sx in (-1.0, 1.0):
        k.skin_tube(f"Body_Leg_{sx>0}", [
            (sx * 0.034, 0.01, 0.125, 0.012, 0.012),
            (sx * 0.034, 0.00, 0.012, 0.009, 0.009),
        ], "feet_pink", segs=8, sub_steps=1)
        k.ellipsoid(f"Body_Foot_{sx>0}", (sx * 0.034, -0.018, 0.008), (0.018, 0.036, 0.008), "feet_pink", 8, 6)

    # Iridescent emerald-teal neck, rounded dove head, eyes, white cere & dark beak
    k.skin_tube("Neck_Irid", [
        (0.0, -0.10, 0.22, 0.062, 0.060),
        (0.0, -0.15, 0.31, 0.044, 0.044),
    ], "feather_irid", segs=14, sub_steps=2)
    k.ellipsoid("Head_Cranium", (0.0, -0.17, 0.34), (0.048, 0.058, 0.048), "feather_slate", 12, 10)
    k.skin_tube("Beak_Main", [
        (0.0, -0.22, 0.334, 0.016, 0.014),
        (0.0, -0.285, 0.314, 0.004, 0.004),
    ], "beak_dark", segs=8, sub_steps=1)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.038, -0.196, 0.350), (0.010, 0.010, 0.010), "eye_amber", 8, 6)

    # True cambered double-sided airfoil wings (Wing_L -> part 1, Wing_R -> part 2)
    for sx, tag in [(-1.0, "Wing_L"), (1.0, "Wing_R")]:
        k.wing_foil(f"{tag}_Inner", sx, [
            (0.055, -0.095,  0.115, 0.215, 0.022, 0.014),
            (0.150, -0.080,  0.110, 0.232, 0.024, 0.012),
            (0.235, -0.055,  0.105, 0.236, 0.020, 0.009),
        ], "feather_pale")
        k.wing_foil(f"{tag}_Outer", sx, [
            (0.225, -0.055,  0.105, 0.236, 0.018, 0.009),
            (0.320, -0.015,  0.125, 0.242, 0.014, 0.006),
            (0.400,  0.045,  0.145, 0.246, 0.008, 0.003),
        ], "feather_dark")

    return k.export_and_verify("bird_pigeon", os.path.join(OUT_GLB, "bird_pigeon.glb"),
                               os.path.join(OUT_BLEND, "bird_pigeon.blend"), ground_z0=True)


# ---------------------------------------------------------------------------
# 5. Coastal Seagull (wingspan ~1.36m, white plumage + silver mantle + black tips)
# ---------------------------------------------------------------------------
def build_gull():
    k = AnimalKit()
    # Sleek streamlined coastal gull fuselage & fanned white tail
    k.skin_tube("Body_Torso", [
        (0.0, -0.22, 0.23, 0.072, 0.068),
        (0.0, -0.04, 0.22, 0.098, 0.090, 0.06, 0.04),
        (0.0,  0.16, 0.215, 0.070, 0.062),
        (0.0,  0.28, 0.210, 0.036, 0.024),
    ], "feather_white", segs=16, sub_steps=2)
    k.skin_tube("Body_Tail", [
        (0.0, 0.22, 0.212, 0.058, 0.016),
        (0.0, 0.44, 0.208, 0.128, 0.008),
    ], "feather_white", segs=10, sub_steps=1)

    # Streamlined white head, glossy eyes & hooked golden coastal gull beak
    k.ellipsoid("Head_Cranium", (0.0, -0.25, 0.26), (0.062, 0.084, 0.060), "feather_white", 14, 10)
    k.skin_tube("Beak_Main", [
        (0.0, -0.32, 0.252, 0.022, 0.020),
        (0.0, -0.41, 0.238, 0.012, 0.014),
        (0.0, -0.455, 0.222, 0.005, 0.005),
    ], "beak_gold", segs=8, sub_steps=1)
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.046, -0.295, 0.275), (0.011, 0.011, 0.011), "eye_black", 8, 6)

    # Long graceful cambered gull-cranked soaring wings (~1.38m span!)
    for sx, tag in [(-1.0, "Wing_L"), (1.0, "Wing_R")]:
        k.wing_foil(f"{tag}_Mantle", sx, [
            (0.055, -0.125,  0.115, 0.232, 0.024, 0.016),
            (0.220, -0.105,  0.100, 0.272, 0.026, 0.013),
            (0.390, -0.075,  0.095, 0.286, 0.022, 0.010),
        ], "feather_slate")
        k.wing_foil(f"{tag}_Primary", sx, [
            (0.380, -0.075,  0.095, 0.286, 0.020, 0.010),
            (0.550, -0.010,  0.130, 0.262, 0.014, 0.006),
            (0.690,  0.065,  0.165, 0.238, 0.007, 0.003),
        ], "feather_dark")

    return k.export_and_verify("bird_gull", os.path.join(OUT_GLB, "bird_gull.glb"),
                               os.path.join(OUT_BLEND, "bird_gull.blend"), ground_z0=False)


# ---------------------------------------------------------------------------
# 6. Nocturnal Cave Bat (wingspan ~0.94m, furry dark body + scalloped leathery patagium wings!)
# ---------------------------------------------------------------------------
def build_cave_bat():
    k = AnimalKit()
    # Furry nocturnal bat body (fur_dark triggers PBR Fur Shader!) + leathery tail uropatagium
    k.skin_tube("Body_Torso", [
        (0.0, -0.10, 0.185, 0.058, 0.054),
        (0.0,  0.00, 0.180, 0.072, 0.064),
        (0.0,  0.12, 0.168, 0.048, 0.042),
    ], "fur_dark", segs=14, sub_steps=2, lump_amp=0.04, lump_seed=96)
    k.skin_tube("Body_TailWeb", [
        (0.0, 0.10, 0.165, 0.036, 0.008),
        (0.0, 0.22, 0.155, 0.058, 0.005),
    ], "wing_bat", segs=8, sub_steps=1)

    # Furry bat head, tall radar ears, upturned snout & glowing amber nocturnal eyes
    k.ellipsoid("Head_Cranium", (0.0, -0.125, 0.205), (0.054, 0.062, 0.048), "fur_dark", 12, 10)
    k.skin_tube("Head_Snout", [
        (0.0, -0.175, 0.198, 0.024, 0.020),
        (0.0, -0.220, 0.192, 0.011, 0.010),
    ], "fur_dark", segs=8, sub_steps=1)
    for sx in (-1.0, 1.0):
        k.skin_tube(f"Ear_{sx>0}", [
            (sx * 0.032, -0.115, 0.236, 0.019, 0.012),
            (sx * 0.054, -0.128, 0.312, 0.004, 0.004),
        ], "fur_dark", segs=7, sub_steps=1)
        k.ellipsoid(f"Head_Eye_{sx>0}", (sx * 0.028, -0.170, 0.216), (0.012, 0.011, 0.011), "eye_amber", 8, 6)
        k.skin_tube(f"Body_Foot_{sx>0}", [
            (sx * 0.025, 0.12, 0.155, 0.008, 0.008),
            (sx * 0.028, 0.19, 0.135, 0.005, 0.005),
        ], "wing_bone", segs=6, sub_steps=1)

    # Scalloped leathery bat wings (wing_bat rough=0.40 -> strictly non-fur stretched leather!) + finger bone struts!
    for sx, tag in [(-1.0, "Wing_L"), (1.0, "Wing_R")]:
        k.wing_foil(f"{tag}_Membrane", sx, [
            (0.048, -0.055,  0.115, 0.180, 0.012, 0.004),
            (0.160, -0.088,  0.165, 0.215, 0.018, 0.004),
            (0.260, -0.105,  0.145, 0.242, 0.018, 0.003),
            (0.380, -0.062,  0.155, 0.215, 0.012, 0.003),
            (0.470, -0.012,  0.065, 0.198, 0.006, 0.002),
        ], "wing_bat")
        # Wing arm & finger bone struts nestled cleanly inside the patagium trailing edge!
        sh = (sx * 0.050, -0.055, 0.195)
        wr = (sx * 0.248, -0.098, 0.246)
        k.skin_tube(f"{tag}_ArmBone", [(*sh, 0.010, 0.010), (*wr, 0.008, 0.008)], "wing_bone", segs=7, sub_steps=1, subsurf=0)
        for idx_f, tip in enumerate([
            (sx * 0.460, -0.008, 0.200),
            (sx * 0.375,  0.140, 0.214),
            (sx * 0.215,  0.145, 0.228),
        ]):
            k.skin_tube(f"{tag}_Finger_{idx_f}", [(*wr, 0.006, 0.006), (*tip, 0.003, 0.003)], "wing_bone", segs=6, sub_steps=1, subsurf=0)

    return k.export_and_verify("cave_bat", os.path.join(OUT_GLB, "cave_bat.glb"),
                               os.path.join(OUT_BLEND, "cave_bat.blend"), ground_z0=False)


# ---------------------------------------------------------------------------
# 7. Tropical Coral Reef Fish (length ~0.72m, iridescent scales + forked tail + fins)
# ---------------------------------------------------------------------------
def build_fish():
    k = AnimalKit()
    # Sleek laterally-compressed tropical reef fish body (-Y nose -> +Y forked caudal tail)
    k.skin_tube("Body_Fish", [
        (0.0, -0.30, 0.00, 0.024, 0.042),
        (0.0, -0.18, 0.00, 0.072, 0.135),
        (0.0, -0.02, 0.00, 0.088, 0.168, 0.0, 0.08),
        (0.0,  0.15, 0.00, 0.056, 0.112),
        (0.0,  0.28, 0.00, 0.024, 0.042),
    ], "scales_fish", segs=18, sub_steps=3, uv_repeat_v=1.6)
    # Crisp bright tropical reef stripe ring
    k.ellipsoid("Body_Band", (0.0, -0.07, 0.00), (0.091, 0.042, 0.156), "scales_fish_band", 14, 10)

    # Forked V-shaped Caudal Tail Fin (upper & lower lobes)
    for sz, tag in [(1.0, "Tail_Top"), (-1.0, "Tail_Bot")]:
        k.skin_tube(tag, [
            (0.0, 0.26, sz * 0.015, 0.014, 0.024),
            (0.0, 0.36, sz * 0.090, 0.008, 0.042),
            (0.0, 0.45, sz * 0.165, 0.004, 0.018),
        ], "fin_fish", segs=8, sub_steps=2)

    # Swept Dorsal Ridge Fin & Ventral Anal Fin
    k.skin_tube("Fin_Dorsal", [
        (0.0, -0.10, 0.120, 0.012, 0.018),
        (0.0,  0.04, 0.205, 0.008, 0.044),
        (0.0,  0.19, 0.135, 0.005, 0.022),
    ], "fin_fish", segs=8, sub_steps=2)
    k.skin_tube("Fin_Ventral", [
        (0.0,  0.02, -0.115, 0.008, 0.018),
        (0.0,  0.16, -0.152, 0.005, 0.022),
    ], "fin_fish", segs=8, sub_steps=1)

    # Swept Pectoral Side Fins & Glossy Dark Fish Eyes
    for sx in (-1.0, 1.0):
        k.ellipsoid(f"Fin_Pec_{sx>0}", (sx * 0.125, -0.04, -0.045), (0.078, 0.068, 0.010), "fin_fish", 10, 6, rot=(0.25, -sx * 0.35, -sx * 0.45))
        k.ellipsoid(f"Eye_{sx>0}", (sx * 0.054, -0.215, 0.042), (0.018, 0.020, 0.020), "eye_black", 8, 6)

    return k.export_and_verify("fish", os.path.join(OUT_GLB, "fish.glb"),
                               os.path.join(OUT_BLEND, "fish.blend"), ground_z0=False)


def build_all():
    builders = [
        build_dog,
        build_cat,
        build_penguin,
        build_pigeon,
        build_gull,
        build_cave_bat,
        build_fish,
    ]
    return {"models": [fn() for fn in builders]}


if __name__ == "__main__":
    print(build_all())
