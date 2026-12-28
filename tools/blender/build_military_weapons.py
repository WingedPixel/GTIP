# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Blender 5.3.1 Full-PBR Military, Aircraft & Hero Weapons Generator for GTIP
# Generates 8 multi-part PBR models with exact native GTIP pivots & orientation (-Y Blender -> +Z GTIP):
#   tank_hull, tank_turret, fighter_jet, helicopter_body, helicopter_rotor,
#   weapon_rifle, weapon_rocket_launcher, weapon_laser_gun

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
from pbr_kit import PbrKit

MOD_DIR = os.path.join(pk.REPO_ROOT, "assets", "models")
SRC_DIR = os.path.join(MOD_DIR, "source")

# ---------------------------------------------------------------------------
# 1. M1A2 Main Battle Tank Hull (Grounded z=0.0, Turret Ring z=1.65, Nose -Y)
# ---------------------------------------------------------------------------
def build_tank_hull():
    k = PbrKit()
    # Main composite armored lower & upper hull tub
    k.box("Hull_Core",       0.0,  0.25, 0.98, 2.44, 6.10, 1.12, "olive", bevel=0.06)
    k.box("Front_Glacis",    0.0, -3.10, 0.92, 2.40, 1.25, 0.72, "olive", bevel=0.08, rot=(-0.44, 0, 0))
    k.box("Lower_Glacis",    0.0, -3.38, 0.62, 2.38, 0.72, 0.44, "olive", bevel=0.05, rot=(0.55, 0, 0))
    # Rear Engine Deck Louver Grilles + Exhaust Vents
    k.box("Engine_Grille_L", -0.62, 2.15, 1.56, 0.96, 1.65, 0.06, "grille", bevel=0.01, uv_scale=3.0)
    k.box("Engine_Grille_R",  0.62, 2.15, 1.56, 0.96, 1.65, 0.06, "grille", bevel=0.01, uv_scale=3.0)
    k.box("Rear_Exhaust",     0.0,  3.32, 1.08, 1.80, 0.14, 0.42, "grille", bevel=0.02, uv_scale=3.5)
    # Armored Turret Ring Collar at (0, 0, 1.60)
    k.cyl("Turret_Ring", (0, 0, 1.50), (0, 0, 1.65), 1.18, 1.14, 28, "gunmetal")
    # Driver Periscope Hood & Dual Armored Headlights + Rear Taillights
    k.box("Driver_Hatch",    0.0, -2.18, 1.58, 0.56, 0.52, 0.12, "gunmetal", bevel=0.02)
    k.box("Driver_Optic",    0.0, -2.44, 1.60, 0.36, 0.06, 0.08, "glass", bevel=0.01)

    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        tx = side * 1.48
        # Continuous Armored Track Belt (grounded cleanly at z = 0.00!)
        k.box(f"Track_Bottom_{tag}", tx, 0.05, 0.08, 0.56, 5.40, 0.16, "rubber", bevel=0.02)
        k.box(f"Track_Top_{tag}",    tx, 0.00, 0.92, 0.56, 6.25, 0.14, "rubber", bevel=0.02)
        k.box(f"Track_Front_{tag}",  tx, -3.02, 0.48, 0.56, 0.95, 0.16, "rubber", bevel=0.02, rot=(0.78, 0, 0))
        k.box(f"Track_Rear_{tag}",   tx,  3.02, 0.48, 0.56, 0.85, 0.16, "rubber", bevel=0.02, rot=(-0.82, 0, 0))
        # 7 Heavy Steel Road Wheels + Front Idler + Rear Drive Sprocket
        for wi in range(7):
            wy = -2.28 + wi * 0.78
            k.cyl(f"RoadWheel_{tag}_{wi}", (tx - 0.24, wy, 0.40), (tx + 0.24, wy, 0.40), 0.34, 0.34, 16, "gunmetal")
            k.cyl(f"RoadHub_{tag}_{wi}",   (tx - 0.26, wy, 0.40), (tx + 0.26, wy, 0.40), 0.13, 0.13, 12, "olive")
        k.cyl(f"Idler_{tag}",    (tx - 0.24, -3.22, 0.68), (tx + 0.24, -3.22, 0.68), 0.30, 0.30, 14, "gunmetal")
        k.cyl(f"Sprocket_{tag}", (tx - 0.24,  3.18, 0.68), (tx + 0.24,  3.18, 0.68), 0.31, 0.31, 14, "gunmetal")
        # Reactive Side Armor Skirt Plates (7 segmented panels!)
        for si in range(7):
            sy = -2.65 + si * 0.90
            k.box(f"Skirt_{tag}_{si}", side * 1.78, sy, 0.96, 0.08, 0.84, 0.62, "olive", bevel=0.015)
        # Front Armored Headlight & Rear Brake Light
        k.box(f"Tank_Headlight_{tag}", side * 1.28, -3.50, 1.18, 0.22, 0.16, 0.16, "head_led", bevel=0.02)
        k.box(f"Tank_Taillight_{tag}", side * 1.38,  3.34, 1.22, 0.20, 0.10, 0.14, "tail_led", bevel=0.015)

    return k.export_and_verify("tank_hull", os.path.join(MOD_DIR, "tank_hull.glb"),
                               os.path.join(SRC_DIR, "tank_hull.blend"), render_sheet=True)

# ---------------------------------------------------------------------------
# 2. M1A2 Tank Rotating Turret (Pivot (0,0,0), 120mm Cannon along -Y)
# ---------------------------------------------------------------------------
def build_tank_turret():
    k = PbrKit()
    # Angular Composite Chobham Turret Core + Sloped Front Wedge Cheeks + Bustle Rack
    k.box("Turret_Main",    0.0,  0.35, 0.44, 2.75, 3.60, 0.86, "olive", bevel=0.08)
    k.box("Turret_Cheek_L", -0.82, -1.52, 0.42, 1.12, 0.95, 0.78, "olive", bevel=0.06, rot=(0.0, 0.0,  0.32))
    k.box("Turret_Cheek_R",  0.82, -1.52, 0.42, 1.12, 0.95, 0.78, "olive", bevel=0.06, rot=(0.0, 0.0, -0.32))
    k.box("Turret_Bustle",   0.0,  2.48, 0.52, 2.28, 0.65, 0.52, "gunmetal", bevel=0.03)
    # Heavy Gun Mantlet + 120mm Smoothbore Barrel + Bore Evacuator + Muzzle Reference Sensor
    k.box("Gun_Mantlet",     0.0, -1.72, 0.44, 0.84, 0.65, 0.56, "gunmetal", bevel=0.04)
    k.cyl("Cannon_Barrel",   (0.0, -1.85, 0.44), (0.0, -6.05, 0.44), 0.145, 0.115, 20, "gunmetal")
    k.cyl("Bore_Evacuator",  (0.0, -3.15, 0.44), (0.0, -4.05, 0.44), 0.205, 0.195, 20, "olive")
    k.cyl("Muzzle_Collar",   (0.0, -5.88, 0.44), (0.0, -6.08, 0.44), 0.148, 0.148, 18, "black")
    # Commander Cupola, Thermal Sight Housing, .50-cal Roof MG, Smoke Launchers & Twin Whip Antennas
    k.cyl("Cmdr_Cupola",     ( 0.58, 0.35, 0.84), ( 0.58, 0.35, 1.12), 0.42, 0.38, 16, "gunmetal")
    k.cyl("Loader_Hatch",    (-0.56, 0.25, 0.84), (-0.56, 0.25, 1.02), 0.34, 0.32, 16, "gunmetal")
    k.box("CITV_Optic",      (-0.62,-0.65, 1.06), 0.34, 0.38, 0.36, "gunmetal", bevel=0.03) if False else None
    k.box("CITV_Pod",        -0.62, -0.65, 1.04, 0.34, 0.38, 0.34, "gunmetal", bevel=0.03)
    k.box("CITV_Lens",       -0.62, -0.85, 1.04, 0.22, 0.04, 0.18, "gold_glass", bevel=0.01)
    k.box("Roof_MG_Body",     0.56,  0.02, 1.24, 0.20, 0.78, 0.20, "black", bevel=0.02)
    k.cyl("Roof_MG_Barrel",  (0.56, -0.36, 1.26), (0.56, -1.16, 1.26), 0.032, 0.024, 10, "gunmetal")
    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        for ti in range(4):
            k.cyl(f"SmokeTube_{tag}_{ti}", (side * 1.32, -0.85 - ti*0.09, 0.52),
                  (side * 1.48, -1.08 - ti*0.09, 0.72), 0.042, 0.042, 8, "gunmetal")
        k.cyl(f"Radio_Antenna_{tag}", (side * 0.96, 1.75, 0.84), (side * 1.04, 1.88, 2.75), 0.018, 0.008, 8, "black")

    return k.export_and_verify("tank_turret", os.path.join(MOD_DIR, "tank_turret.glb"),
                               os.path.join(SRC_DIR, "tank_turret.blend"), render_sheet=True)

# ---------------------------------------------------------------------------
# 3. F-22 Stealth Strike Fighter Jet (Length 15.5m, Span 12.7m, Gear at z=0)
# ---------------------------------------------------------------------------
def build_fighter_jet():
    k = PbrKit()
    # Sculpted Chined Stealth Central Fuselage & Sharp Radome Nose (-Y forward!)
    k.box("Fuselage_Core", 0.0, 1.65, 1.58, 2.28, 8.20, 0.96, "gunmetal", bevel=0.14)
    k.cyl("Forward_Chine", (0.0, -2.40, 1.56), (0.0, -5.75, 1.52), 1.04, 0.56, 18, "gunmetal")
    k.cyl("Stealth_Radome",(0.0, -5.75, 1.52), (0.0, -8.35, 1.48), 0.56, 0.02, 18, "black")

    # Gold-Iridescent Tinted Stealth Bubble Canopy!
    k.cyl("Canopy_Rear",  (0.0, -1.20, 2.02), (0.0, -3.25, 2.22), 0.64, 0.54, 20, "gold_glass")
    k.cyl("Canopy_Front", (0.0, -3.25, 2.22), (0.0, -5.05, 1.84), 0.54, 0.10, 20, "gold_glass")
    k.box("Pilot_EjectSeat", 0.0, -2.75, 1.98, 0.44, 0.55, 0.62, "black", bevel=0.05)

    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        # Side Caret Air Intakes + Engine Nacelles + 2D Thrust-Vectoring Exhaust Nozzles
        k.box(f"Intake_{tag}",   side * 1.24, 1.60, 1.54, 0.72, 7.80, 0.80, "gunmetal", bevel=0.08)
        k.box(f"IntakeMouth_{tag}", side * 1.24, -2.32, 1.54, 0.62, 0.12, 0.68, "black", bevel=0.02)
        k.box(f"Nozzle_{tag}",   side * 0.66, 6.45, 1.56, 0.92, 1.45, 0.68, "iron", bevel=0.06)
        k.box(f"Afterburner_{tag}", side * 0.66, 7.12, 1.56, 0.68, 0.14, 0.44, "amber_led", bevel=0.03)

        # Swept Stealth Trapezoidal Delta Main Wings (exact F-22 planform!)
        w_pts = [
            [(side * 1.42, -1.45, 1.58), (side * 1.42,  3.55, 1.54)],
            [(side * 6.35,  2.10, 1.44), (side * 6.35,  3.75, 1.44)],
        ]
        k.grid(f"MainWing_{tag}", w_pts, "gunmetal", uv_scale=0.35, thickness=-0.16, smooth=False)

        # Canted Twin Stealth Vertical Tail Stabilizers
        v_pts = [
            [(side * 1.12, 3.55, 1.96), (side * 1.12, 6.15, 1.94)],
            [(side * 2.04, 5.05, 4.08), (side * 2.04, 6.45, 3.98)],
        ]
        k.grid(f"VertTail_{tag}", v_pts, "gunmetal", uv_scale=0.4, thickness=-0.12, smooth=False)

        # Swept Rear Horizontal Stabilators
        h_pts = [
            [(side * 1.25, 4.35, 1.52), (side * 1.25, 6.55, 1.50)],
            [(side * 3.65, 5.55, 1.44), (side * 3.65, 6.75, 1.44)],
        ]
        k.grid(f"HorizStab_{tag}", h_pts, "gunmetal", uv_scale=0.4, thickness=-0.10, smooth=False)

        # Twin Underwing Missile Pylons + Slung White/Red AGM Missiles!
        for mi, mx in enumerate((2.95, 4.45)):
            wx = side * mx
            my = 1.25 if mi == 0 else 2.15
            k.box(f"Pylon_{tag}_{mi}", wx, my, 1.25, 0.11, 1.38, 0.34, "black", bevel=0.015)
            k.cyl(f"MissileBody_{tag}_{mi}", (wx, my + 1.05, 0.98), (wx, my - 0.95, 0.98), 0.085, 0.085, 12, "white")
            k.cyl(f"MissileNose_{tag}_{mi}", (wx, my - 0.95, 0.98), (wx, my - 1.34, 0.98), 0.085, 0.012, 12, "red")

        # Retracted-Style Main Landing Gear Touching z = 0.0
        k.cyl(f"MainGearStrut_{tag}", (side * 1.38, 1.65, 0.34), (side * 1.38, 1.65, 1.20), 0.07, 0.08, 10, "chrome")
        k.cyl(f"MainGearTire_{tag}",  (side * 1.38 - 0.14, 1.65, 0.34), (side * 1.38 + 0.14, 1.65, 0.34), 0.34, 0.34, 18, "rubber")

    # Front Nose Landing Gear Touching z = 0.0
    k.cyl("NoseGearStrut", (0.0, -4.35, 0.28), (0.0, -4.35, 1.16), 0.065, 0.075, 10, "chrome")
    k.cyl("NoseGearTire",  (-0.12, -4.35, 0.28), (0.12, -4.35, 0.28), 0.28, 0.28, 18, "rubber")

    return k.export_and_verify("fighter_jet", os.path.join(MOD_DIR, "fighter_jet.glb"),
                               os.path.join(SRC_DIR, "fighter_jet.blend"), render_sheet=True)

# ---------------------------------------------------------------------------
# 4 & 5. AH-64 Attack / Police Helicopter Body & Separate 4-Blade Main Rotor
# ---------------------------------------------------------------------------
def build_helicopter():
    k = PbrKit()
    # Armored Main Fuselage & Sloped Tandem Cockpit Canopy (Nose at -Y, Skids at z=0)
    k.box("Heli_Fuselage", 0.0,  0.20, 1.60, 1.90, 4.30, 1.54, "olive", bevel=0.14)
    k.box("Heli_Canopy",   0.0, -2.35, 1.62, 1.44, 1.85, 1.18, "glass", bevel=0.10, rot=(0.24, 0, 0))
    k.cyl("Heli_NoseCone", (0.0, -3.05, 1.36), (0.0, -4.35, 1.26), 0.68, 0.24, 16, "olive")
    # Nose FLIR Targeting Sensor Turret & 30mm Chain Gun
    k.cyl("FLIR_Turret",   (0.0, -3.15, 0.72), (0.0, -3.15, 1.04), 0.26, 0.26, 14, "gunmetal")
    k.box("FLIR_Lens",      0.0, -3.40, 0.88, 0.20, 0.06, 0.16, "gold_glass", bevel=0.01)
    k.cyl("ChainGun_Barrel",(0.0, -3.35, 0.78), (0.0, -4.75, 0.78), 0.048, 0.040, 10, "black")
    # Main Rotor Mast & Hub (top at y=-0.25, z=3.28 matching game_world.cpp!)
    k.cyl("Rotor_Mast",    (0.0, -0.25, 2.35), (0.0, -0.25, 3.28), 0.22, 0.16, 16, "gunmetal")
    # Tapered Tail Boom, Stabilator, Swept Tail Fin & 4-Blade Tail Rotor
    k.cyl("Tail_Boom",     (0.0, 2.25, 1.82), (0.0, 7.85, 2.02), 0.54, 0.20, 14, "olive")
    k.box("Tail_Stab",      0.0, 6.20, 2.04, 2.90, 0.70, 0.12, "olive", bevel=0.02)
    tf_pts = [
        [(0.0, 6.95, 1.92), (0.0, 7.95, 1.92)],
        [(0.0, 7.55, 3.58), (0.0, 8.35, 3.55)],
    ]
    k.grid("Tail_Fin", tf_pts, "olive", uv_scale=0.5, thickness=-0.18, smooth=False)
    k.cyl("Tail_Rotor_Hub", (0.10, 7.85, 2.95), (0.36, 7.85, 2.95), 0.14, 0.12, 12, "gunmetal")
    k.box("Tail_Blade_A",    0.29, 7.85, 2.95, 0.05, 0.16, 1.62, "carbon", bevel=0.008)
    k.box("Tail_Blade_B",    0.29, 7.85, 2.95, 0.05, 1.62, 0.16, "carbon", bevel=0.008)

    for side in (-1.0, +1.0):
        tag = "R" if side > 0 else "L"
        x = side * 1.18
        # Tubular Landing Skids Grounded at z = 0.0
        k.cyl(f"Skid_{tag}",       (x, -2.45, 0.08), (x, 2.15, 0.08), 0.08, 0.08, 12, "gunmetal")
        k.cyl(f"SkidTip_{tag}",    (x, -2.45, 0.08), (x, -2.85, 0.36), 0.075, 0.065, 10, "gunmetal")
        k.cyl(f"SkidStrutF_{tag}", (x, -1.25, 0.08), (side * 0.72, -1.05, 0.88), 0.065, 0.065, 10, "gunmetal")
        k.cyl(f"SkidStrutR_{tag}", (x,  1.15, 0.08), (side * 0.72,  0.95, 0.88), 0.065, 0.065, 10, "gunmetal")
        # Twin Overhead Turbine Pods & Stub Weapon Wings + Rocket Pods
        k.cyl(f"Turbine_{tag}",    (side * 0.74, 1.85, 2.42), (side * 0.74, -0.95, 2.42), 0.34, 0.30, 16, "gunmetal")
        k.box(f"StubWing_{tag}",   side * 1.90, -0.15, 1.56, 1.90, 1.15, 0.18, "olive", bevel=0.03)
        k.cyl(f"RocketPod_{tag}",  (side * 2.15, 0.45, 1.24), (side * 2.15, -0.78, 1.24), 0.22, 0.22, 14, "gunmetal")
        k.box(f"WingNav_{tag}",    side * 2.86, -0.15, 1.56, 0.08, 0.14, 0.08, "tail_led" if side < 0 else "cyan_led", bevel=0.01)

    r_body = k.export_and_verify("helicopter_body", os.path.join(MOD_DIR, "helicopter_body.glb"),
                                 os.path.join(SRC_DIR, "helicopter_body.blend"), render_sheet=True)

    # Separate Spinning 4-Blade Main Rotor Assembly centered at (0, 0, 0)
    kr = PbrKit()
    kr.cyl("Rotor_Hub_Core", (0, 0, -0.12), (0, 0, 0.20), 0.38, 0.32, 20, "gunmetal")
    kr.cyl("Rotor_Cap",      (0, 0,  0.20), (0, 0, 0.32), 0.26, 0.14, 18, "black")
    for bi in range(4):
        ang = bi * math.pi * 0.5
        ca, sa = math.cos(ang), math.sin(ang)
        kr.box(f"RotorBlade_{bi}", ca * 3.15, sa * 3.15, 0.06, 5.80, 0.36, 0.055, "carbon", bevel=0.012, rot=(0.06, 0.0, ang))
        kr.box(f"BladeTip_{bi}",   ca * 5.95, sa * 5.95, 0.06, 0.36, 0.36, 0.058, "amber_led", bevel=0.008, rot=(0.06, 0.0, ang))
    r_rot = kr.export_and_verify("helicopter_rotor", os.path.join(MOD_DIR, "helicopter_rotor.glb"),
                                 os.path.join(SRC_DIR, "helicopter_rotor.blend"), render_sheet=True)
    return [r_body, r_rot]

# ---------------------------------------------------------------------------
# 6, 7 & 8. Tactical Assault Rifle, Shoulder Rocket Launcher & Sci-Fi Laser Gun
#           (Exact grip at (0,0,0), muzzle pointing strictly along -Y Blender = +Z GTIP!)
# ---------------------------------------------------------------------------
def build_weapons():
    out = []
    # 6. Tactical Assault Rifle
    k = PbrKit()
    k.box("Buttstock",       0.0,  0.16, -0.01, 0.044, 0.24, 0.088, "black", bevel=0.008)
    k.box("Upper_Receiver",  0.0, -0.09,  0.012, 0.054, 0.26, 0.085, "gunmetal", bevel=0.008)
    k.cyl("Pistol_Grip",    (0.0,  0.01, -0.02), (0.0, 0.05, -0.14), 0.020, 0.022, 12, "rubber")
    k.box("Curved_Mag",      0.0, -0.11, -0.11, 0.032, 0.072, 0.15, "gunmetal", bevel=0.006, rot=(-0.18, 0, 0))
    k.box("Quad_Handguard",  0.0, -0.34,  0.014, 0.050, 0.25, 0.068, "carbon", bevel=0.006)
    k.cyl("Rifle_Barrel",   (0.0, -0.45,  0.014), (0.0, -0.62, 0.014), 0.012, 0.011, 14, "gunmetal")
    k.cyl("Muzzle_Brake",   (0.0, -0.60,  0.014), (0.0, -0.66, 0.014), 0.016, 0.016, 14, "black")
    k.box("Holo_Optic",      0.0, -0.08,  0.080, 0.040, 0.11, 0.052, "black", bevel=0.006)
    k.box("Optic_Lens",      0.0, -0.135, 0.082, 0.028, 0.008, 0.028, "gold_glass", bevel=0.002)
    k.box("Front_Sight",     0.0, -0.44,  0.072, 0.016, 0.030, 0.048, "gunmetal", bevel=0.003)
    out.append(k.export_and_verify("weapon_rifle", os.path.join(MOD_DIR, "weapon_rifle.glb"),
                                   os.path.join(SRC_DIR, "weapon_rifle.blend"), render_sheet=True))

    # 7. Shoulder Rocket Launcher (RPG / AT4)
    k = PbrKit()
    k.cyl("Launch_Tube",    (0.0,  0.54, 0.04), (0.0, -0.56, 0.04), 0.058, 0.058, 20, "olive")
    k.cyl("Venturi_Cone",   (0.0,  0.70, 0.04), (0.0,  0.54, 0.04), 0.092, 0.058, 20, "gunmetal")
    k.cyl("Muzzle_Collar",  (0.0, -0.50, 0.04), (0.0, -0.60, 0.04), 0.068, 0.068, 20, "black")
    k.cyl("Hazard_Band",    (0.0, -0.36, 0.04), (0.0, -0.45, 0.04), 0.062, 0.062, 20, "amber_led")
    k.cyl("Warhead_Base",   (0.0, -0.58, 0.04), (0.0, -0.68, 0.04), 0.054, 0.066, 18, "olive")
    k.cyl("Warhead_Cone",   (0.0, -0.68, 0.04), (0.0, -0.84, 0.04), 0.066, 0.010, 18, "red")
    k.cyl("Launcher_Grip",  (0.0, -0.08, -0.01), (0.0, -0.05, -0.14), 0.022, 0.022, 12, "rubber")
    k.cyl("Fore_Grip",      (0.0, -0.32, -0.01), (0.0, -0.32, -0.13), 0.020, 0.020, 12, "rubber")
    k.box("Flip_Sight",      0.06, -0.16, 0.09, 0.036, 0.09, 0.055, "black", bevel=0.005)
    out.append(k.export_and_verify("weapon_rocket_launcher", os.path.join(MOD_DIR, "weapon_rocket_launcher.glb"),
                                   os.path.join(SRC_DIR, "weapon_rocket_launcher.blend"), render_sheet=True))

    # 8. Prototype Sci-Fi Pulse Laser Gun (Glowing Cyan Plasma Coils & White Ceramic Chassis!)
    k = PbrKit()
    k.box("Laser_Chassis",   0.0, -0.04,  0.01, 0.105, 0.52, 0.110, "white", bevel=0.016)
    k.box("Laser_Stock",     0.0,  0.28, -0.01, 0.082, 0.18, 0.105, "gunmetal", bevel=0.012)
    k.cyl("Laser_Grip",     (0.0,  0.10, -0.04), (0.0, 0.14, -0.18), 0.025, 0.028, 12, "rubber")
    k.box("Energy_Cell",     0.0, -0.13, -0.072, 0.072, 0.19, 0.065, "cyan_led", bevel=0.010)
    k.cyl("Rail_Upper",     (0.0, -0.28,  0.042), (0.0, -0.64, 0.042), 0.018, 0.016, 14, "gunmetal")
    k.cyl("Rail_Lower",     (0.0, -0.28, -0.018), (0.0, -0.64, -0.018), 0.018, 0.016, 14, "gunmetal")
    for ci, cy in enumerate((-0.36, -0.46, -0.56)):
        k.cyl(f"PlasmaCoil_{ci}", (0.0, cy + 0.02, 0.012), (0.0, cy - 0.02, 0.012), 0.046, 0.046, 18, "cyan_led")
        k.cyl(f"CoolingRing_{ci}",(0.0, cy + 0.032, 0.012), (0.0, cy + 0.020, 0.012), 0.050, 0.050, 18, "chrome")
    k.box("Holo_Sight",      0.0, -0.06,  0.092, 0.052, 0.14, 0.052, "black", bevel=0.008)
    k.box("Holo_Reticle",    0.0, -0.13,  0.095, 0.034, 0.008, 0.028, "cyan_led", bevel=0.002)
    out.append(k.export_and_verify("weapon_laser_gun", os.path.join(MOD_DIR, "weapon_laser_gun.glb"),
                                   os.path.join(SRC_DIR, "weapon_laser_gun.blend"), render_sheet=True))
    return out

def build_all():
    res = [build_tank_hull(), build_tank_turret(), build_fighter_jet()]
    res.extend(build_helicopter())
    res.extend(build_weapons())
    return res

if __name__ == "__main__":
    result = {"models": [r["asset"] for r in build_all()]}
