# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Batch runner for Blender 5.3.1: finalizes all 15 Hunyuan3D-2 real-photo animals into
# oriented, real-world scaled, GPU-rigged, PBR-textured + 3D-fur-tufted GTIP .glb + .blend assets!

import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from pbr_kit import REPO_ROOT
from finalize_photo_animals import finalize_one_animal

SRC_DIR = os.path.join(REPO_ROOT, "tools", "hunyuan3d", "output", "animals")

ANIMAL_SPECS = [
    # Hero Furry Zoo & Savanna Mammals (3D groomed silhouette fur-tuft fins + 24-shell combed volumetric fur!)
    dict(
        asset_name="animal_lion",
        target_size=2.35, size_axis="length", rig_type="quadruped",
        is_furry=True, base_rough=0.88, leg_cut_z=0.38, head_cut_y=0.32, tail_cut_y=0.80,
        fur_spec=dict(tuft_count=620, tuft_len=0.075, tuft_width=0.048, mane_boost=2.25, tail_boost=1.45, leg_cut_z=0.36),
    ),
    dict(
        asset_name="animal_bear",
        target_size=2.30, size_axis="length", rig_type="quadruped", flip_180=True,
        is_furry=True, base_rough=0.90, leg_cut_z=0.35, head_cut_y=0.25, tail_cut_y=0.88,
        fur_spec=dict(tuft_count=680, tuft_len=0.095, tuft_width=0.056, mane_boost=1.35, tail_boost=1.00, leg_cut_z=0.28),
    ),
    dict(
        asset_name="animal_elephant",
        target_size=4.15, size_axis="length", rig_type="quadruped", flip_180=True,
        is_furry=False, base_rough=0.82, leg_cut_z=0.36, head_cut_y=0.34, tail_cut_y=0.86,
        fur_spec=None,
    ),
    dict(
        asset_name="animal_giraffe",
        target_size=4.75, size_axis="height", rig_type="quadruped",
        is_furry=True, base_rough=0.84, leg_cut_z=0.40, head_cut_y=0.34, tail_cut_y=0.82,
        fur_spec=dict(tuft_count=220, tuft_len=0.048, tuft_width=0.032, mane_boost=1.30, tail_boost=1.50, leg_cut_z=0.40),
    ),
    dict(
        asset_name="animal_zebra",
        target_size=2.25, size_axis="length", rig_type="quadruped",
        is_furry=True, base_rough=0.82, leg_cut_z=0.40, head_cut_y=0.28, tail_cut_y=0.82,
        fur_spec=dict(tuft_count=260, tuft_len=0.042, tuft_width=0.028, mane_boost=1.55, tail_boost=1.60, leg_cut_z=0.38),
    ),
    dict(
        asset_name="animal_deer",
        target_size=1.95, size_axis="length", rig_type="quadruped",
        is_furry=True, base_rough=0.84, leg_cut_z=0.40, head_cut_y=0.28, tail_cut_y=0.84,
        fur_spec=dict(tuft_count=340, tuft_len=0.046, tuft_width=0.030, mane_boost=1.18, tail_boost=1.40, leg_cut_z=0.38),
    ),
    dict(
        asset_name="animal_dog",
        target_size=1.08, size_axis="length", rig_type="quadruped",
        is_furry=True, base_rough=0.88, leg_cut_z=0.36, head_cut_y=0.30, tail_cut_y=0.76,
        fur_spec=dict(tuft_count=520, tuft_len=0.052, tuft_width=0.030, mane_boost=1.32, tail_boost=1.65, leg_cut_z=0.32),
    ),
    dict(
        asset_name="animal_cat",
        target_size=0.68, size_axis="length", rig_type="quadruped", flip_180=True,
        is_furry=True, base_rough=0.86, leg_cut_z=0.34, head_cut_y=0.28, tail_cut_y=0.72,
        fur_spec=dict(tuft_count=440, tuft_len=0.034, tuft_width=0.020, mane_boost=1.22, tail_boost=1.55, leg_cut_z=0.30),
    ),
    dict(
        asset_name="animal_squirrel",
        target_size=0.46, size_axis="length", rig_type="quadruped", flip_180=True,
        is_furry=True, base_rough=0.88, leg_cut_z=0.26, head_cut_y=0.28, tail_cut_y=0.58,
        fur_spec=dict(tuft_count=460, tuft_len=0.026, tuft_width=0.016, mane_boost=1.10, tail_boost=2.35, leg_cut_z=0.24),
    ),
    dict(
        asset_name="animal_sloth",
        target_size=0.88, size_axis="length", rig_type="quadruped",
        is_furry=True, base_rough=0.92, leg_cut_z=0.30, head_cut_y=0.28, tail_cut_y=0.88,
        fur_spec=dict(tuft_count=540, tuft_len=0.068, tuft_width=0.036, mane_boost=1.20, tail_boost=1.10, leg_cut_z=0.22),
    ),
    # Plumage, Flyers & Aquatic Wildlife
    dict(
        asset_name="animal_penguin",
        target_size=1.04, size_axis="height", rig_type="penguin",
        is_furry=False, base_rough=0.62,
        fur_spec=None,
    ),
    dict(
        asset_name="bird_pigeon",
        target_size=0.34, size_axis="length", rig_type="quadruped",
        is_furry=False, base_rough=0.64, leg_cut_z=0.22, head_cut_y=0.30, tail_cut_y=0.72,
        fur_spec=None,
    ),
    dict(
        asset_name="bird_gull",
        target_size=1.38, size_axis="wingspan", rig_type="bird", flip_180=True,
        is_furry=False, base_rough=0.60,
        fur_spec=None,
    ),
    dict(
        asset_name="cave_bat",
        target_size=0.92, size_axis="wingspan", rig_type="bird", flip_180=True,
        is_furry=True, base_rough=0.82,
        fur_spec=dict(tuft_count=160, tuft_len=0.024, tuft_width=0.014, mane_boost=1.15, tail_boost=1.0, leg_cut_z=0.10),
    ),
    dict(
        asset_name="fish",
        target_size=0.46, size_axis="length", rig_type="fish",
        is_furry=False, base_rough=0.32,
        fur_spec=None,
    ),
]


def run_all(only_names=None, overrides=None):
    overrides = overrides or {}
    results = []
    for spec in ANIMAL_SPECS:
        nm = spec["asset_name"]
        if only_names and nm not in only_names:
            continue
        src = os.path.join(SRC_DIR, f"{nm}_textured.glb")
        if not os.path.isfile(src):
            results.append({"asset": nm, "error": f"missing {src}"})
            continue
        kw = dict(spec)
        kw.update(overrides.get(nm, {}))
        res = finalize_one_animal(src_glb=src, **kw)
        results.append(res)
    return results
