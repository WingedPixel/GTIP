# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# Blender 5.3.1 Full-PBR Urban Street Props & Venue Decor Generator for GTIP
# Generates 10 multi-part PBR props with exact native GTIP heights & ground alignment (z=0):
#   fire_hydrant, mailbox, bench_prop, trash_bin, bus_stop, tombstone,
#   slot_machine, casino_table, delivery_package, beach_umbrella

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

def build_fire_hydrant():
    k = PbrKit()
    k.cyl("Base_Flange",  (0, 0, 0.00), (0, 0, 0.07), 0.20, 0.19, 20, "red")
    k.cyl("Barrel_Main",  (0, 0, 0.07), (0, 0, 0.64), 0.145, 0.135, 22, "red")
    k.cyl("Collar_Ring",  (0, 0, 0.60), (0, 0, 0.66), 0.175, 0.170, 22, "red")
    k.cyl("Bonnet_Dome",  (0, 0, 0.66), (0, 0, 0.78), 0.155, 0.085, 22, "red")
    k.cyl("Top_PentNut",  (0, 0, 0.78), (0, 0, 0.86), 0.042, 0.036,  6, "chrome")
    # 8 Cast Base Bolts
    for i in range(8):
        a = 2.0 * math.pi * i / 8.0
        k.cyl(f"Bolt_{i}", (0.165*math.cos(a), 0.165*math.sin(a), 0.06),
              (0.165*math.cos(a), 0.165*math.sin(a), 0.095), 0.016, 0.016, 6, "chrome")
    # Twin Side Hose Nozzles (+X/-X) & Large Front Steamer Nozzle (-Y)
    for sx in (-1.0, 1.0):
        k.cyl(f"SideNozzle_{int(sx)}", (sx*0.12, 0, 0.44), (sx*0.22, 0, 0.44), 0.058, 0.055, 14, "red")
        k.cyl(f"SideCap_{int(sx)}",    (sx*0.21, 0, 0.44), (sx*0.25, 0, 0.44), 0.064, 0.058,  8, "chrome")
    k.cyl("Steamer_Nozzle", (0, -0.12, 0.42), (0, -0.24, 0.42), 0.082, 0.078, 16, "red")
    k.cyl("Steamer_Cap",    (0, -0.23, 0.42), (0, -0.27, 0.42), 0.088, 0.080,  8, "chrome")
    return k.export_and_verify("fire_hydrant", os.path.join(MOD_DIR, "fire_hydrant.glb"),
                               os.path.join(SRC_DIR, "fire_hydrant.blend"), render_sheet=True)

def build_mailbox():
    k = PbrKit()
    # 4 Sturdy Cast Legs Grounded at z = 0.0
    for sx in (-0.21, 0.21):
        for sy in (-0.21, 0.21):
            k.box(f"Leg_{sx:+.2f}_{sy:+.2f}", sx, sy, 0.13, 0.055, 0.055, 0.26, "iron", bevel=0.006)
    # Main USPS Postal Blue Steel Body + Curved Arched Roof + Front Drop Chute (-Y forward!)
    k.box("Mailbox_Body",  0.0, 0.0, 0.64, 0.50, 0.50, 0.78, "blue", bevel=0.025)
    k.cyl("Mailbox_Arch", (-0.25, 0.0, 1.02), (0.25, 0.0, 1.02), 0.25, 0.25, 20, "blue")
    k.box("Drop_Chute",    0.0, -0.27, 0.90, 0.38, 0.10, 0.18, "blue", bevel=0.015, rot=(0.26, 0, 0))
    k.cyl("Chute_Handle", (-0.12, -0.34, 0.94), (0.12, -0.34, 0.94), 0.014, 0.014, 10, "chrome")
    k.box("Schedule_Card", 0.0, -0.255, 0.58, 0.28, 0.015, 0.20, "white", bevel=0.003)
    k.box("Stripe_Accent", 0.0, -0.254, 0.34, 0.48, 0.012, 0.06, "red", bevel=0.002)
    return k.export_and_verify("mailbox", os.path.join(MOD_DIR, "mailbox.glb"),
                               os.path.join(SRC_DIR, "mailbox.blend"), render_sheet=True)

def build_bench_prop():
    k = PbrKit()
    # Sculpted Cast-Iron Side Frames, Legs & Curved Armrests (Width 1.78m, open facing -Y)
    for sx in (-0.78, 0.78):
        tag = "R" if sx > 0 else "L"
        k.box(f"LegF_{tag}",    sx, -0.26, 0.22, 0.055, 0.065, 0.44, "iron", bevel=0.008)
        k.box(f"LegR_{tag}",    sx,  0.26, 0.22, 0.055, 0.065, 0.44, "iron", bevel=0.008)
        k.box(f"SeatBar_{tag}", sx,  0.00, 0.42, 0.055, 0.58,  0.055, "iron", bevel=0.008)
        k.box(f"BackBar_{tag}", sx,  0.30, 0.65, 0.055, 0.055, 0.48, "iron", bevel=0.008, rot=(-0.18, 0, 0))
        k.box(f"Armrest_{tag}", sx,  0.02, 0.62, 0.060, 0.54,  0.045, "iron", bevel=0.010)
        k.box(f"ArmPost_{tag}", sx, -0.24, 0.52, 0.045, 0.045, 0.22, "iron", bevel=0.006)
    # 4 Varnished Teak Hardwood Seat Slats & 3 Backrest Slats
    for i, sy in enumerate((-0.22, -0.08, 0.06, 0.20)):
        k.box(f"SeatSlat_{i}", 0.0, sy, 0.46, 1.78, 0.11, 0.036, "wood", bevel=0.008, uv_scale=1.6)
    for i, (sy, sz) in enumerate(((0.27, 0.58), (0.30, 0.72), (0.33, 0.86))):
        k.box(f"BackSlat_{i}", 0.0, sy, sz, 1.78, 0.036, 0.11, "wood", bevel=0.008, uv_scale=1.6, rot=(-0.18, 0, 0))
    return k.export_and_verify("bench_prop", os.path.join(MOD_DIR, "bench_prop.glb"),
                               os.path.join(SRC_DIR, "bench_prop.blend"), render_sheet=True)

def build_trash_bin():
    k = PbrKit()
    # Municipal Fluted Cast-Iron & Brushed-Steel Sidewalk Litter Bin (Height 1.04m)
    k.cyl("Bin_Base",  (0, 0, 0.00), (0, 0, 0.08), 0.28, 0.27, 22, "iron")
    k.cyl("Bin_Drum",  (0, 0, 0.08), (0, 0, 0.76), 0.25, 0.26, 22, "gunmetal")
    for i in range(12):
        a = 2.0 * math.pi * i / 12.0
        k.box(f"Flute_{i}", 0.262*math.cos(a), 0.262*math.sin(a), 0.42, 0.024, 0.024, 0.62, "iron", bevel=0.004, rot=(0, 0, a))
    k.cyl("Rim_Collar", (0, 0, 0.74), (0, 0, 0.80), 0.28, 0.28, 22, "chrome")
    # Domed Rain Hood on Twin Side Posts
    for sx in (-0.23, 0.23):
        k.cyl(f"HoodPost_{int(sx*10)}", (sx, 0, 0.78), (sx, 0, 0.96), 0.022, 0.022, 10, "chrome")
    k.cyl("Bin_Hood",   (0, 0, 0.94), (0, 0, 1.05), 0.29, 0.16, 22, "iron")
    return k.export_and_verify("trash_bin", os.path.join(MOD_DIR, "trash_bin.glb"),
                               os.path.join(SRC_DIR, "trash_bin.blend"), render_sheet=True)

def build_bus_stop():
    k = PbrKit()
    # Modern Brushed-Steel & Tempered-Glass Transit Shelter (Open toward -Y = GTIP +Z road!)
    for px in (-1.92, 0.0, 1.92):
        k.cyl(f"BackPost_{px:+.1f}", (px, 0.68, 0.0), (px, 0.68, 2.52), 0.055, 0.052, 14, "gunmetal")
    for px in (-1.92, 1.92):
        k.cyl(f"FrontPost_{px:+.1f}", (px, -0.58, 0.0), (px, -0.58, 2.48), 0.048, 0.045, 14, "gunmetal")
    # Tempered Tinted Glass Windscreens (Back & Left Side)
    k.box("BackGlass_L", -0.96, 0.68, 1.32, 1.82, 0.03, 2.10, "glass", bevel=0.006)
    k.box("BackGlass_R",  0.96, 0.68, 1.32, 1.82, 0.03, 2.10, "glass", bevel=0.006)
    k.box("SideGlass_L", -1.92, 0.05, 1.32, 0.03, 1.18, 2.10, "glass", bevel=0.006)
    # Illuminated Side Transit Advertising Lightbox (+X side)
    k.box("AdBox_Frame",  1.92, 0.05, 1.28, 0.16, 1.24, 2.16, "gunmetal", bevel=0.018)
    k.box("AdBox_Glow",   1.92, 0.05, 1.28, 0.18, 1.06, 1.84, "amber_led", bevel=0.008)
    # Sleek Cantilevered Curved Aluminum & Glass Roof Canopy
    k.box("Canopy_Frame", 0.0, 0.02, 2.56, 4.18, 1.72, 0.10, "chrome", bevel=0.020)
    k.box("Canopy_Glass", 0.0, 0.02, 2.57, 3.88, 1.44, 0.06, "glass", bevel=0.010)
    # Integrated Teak Waiting Bench
    k.box("Stop_Bench_Seat", -0.25, 0.34, 0.46, 2.45, 0.42, 0.05, "wood", bevel=0.010, uv_scale=1.6)
    for bx in (-1.20, 0.70):
        k.box(f"Stop_Bench_Leg_{bx:+.1f}", bx, 0.34, 0.23, 0.06, 0.36, 0.46, "iron", bevel=0.006)
    return k.export_and_verify("bus_stop", os.path.join(MOD_DIR, "bus_stop.glb"),
                               os.path.join(SRC_DIR, "bus_stop.blend"), render_sheet=True)

def build_tombstone():
    k = PbrKit()
    # Stepped Carved Speckled Granite Gothic Headstone (Height 1.45m, grounded z=0)
    k.box("Plinth_Base", 0.0, 0.0, 0.09, 0.96, 0.44, 0.18, "stone", bevel=0.018, uv_scale=1.6)
    k.box("Plinth_Step", 0.0, 0.0, 0.24, 0.84, 0.34, 0.14, "stone", bevel=0.014, uv_scale=1.6)
    k.box("Tablet_Body", 0.0, 0.0, 0.76, 0.72, 0.20, 0.92, "stone", bevel=0.022, uv_scale=1.5)
    k.cyl("Tablet_Arch", (0.0, -0.10, 1.18), (0.0, 0.10, 1.18), 0.36, 0.36, 24, "stone", uv_scale=1.5)
    # Recessed Dark Engraved Plaque + Carved Cross Emblem
    k.box("Epitaph_Plaque", 0.0, -0.102, 0.78, 0.50, 0.018, 0.58, "iron", bevel=0.005)
    k.box("Cross_V", 0.0, -0.112, 1.22, 0.06, 0.02, 0.24, "stone", bevel=0.005)
    k.box("Cross_H", 0.0, -0.112, 1.26, 0.18, 0.02, 0.055, "stone", bevel=0.005)
    return k.export_and_verify("tombstone", os.path.join(MOD_DIR, "tombstone.glb"),
                               os.path.join(SRC_DIR, "tombstone.blend"), render_sheet=True)

def build_slot_machine():
    k = PbrKit()
    # Opulent Vegas Black-and-Gold Casino Slot Machine Cabinet (Facing -Y, Height 1.88m)
    k.box("Cabinet_Base",   0.0,  0.04, 0.42, 0.78, 0.62, 0.84, "black", bevel=0.022)
    k.box("Cabinet_Upper",  0.0,  0.08, 1.22, 0.76, 0.54, 0.82, "black", bevel=0.025)
    k.box("Chrome_Trim_L", -0.39, 0.05, 0.96, 0.04, 0.58, 1.56, "chrome", bevel=0.010)
    k.box("Chrome_Trim_R",  0.39, 0.05, 0.96, 0.04, 0.58, 1.56, "chrome", bevel=0.010)
    # Recessed 3-Reel Illuminated Display Window + Backlit Button Deck + Coin Tray
    k.box("Reel_Window",    0.0, -0.195, 1.26, 0.60, 0.04, 0.34, "glass", bevel=0.010)
    for rx in (-0.18, 0.0, 0.18):
        k.cyl(f"Reel_{rx:+.2f}", (rx - 0.065, -0.15, 1.26), (rx + 0.065, -0.15, 1.26), 0.11, 0.11, 16, "white")
    k.box("Button_Deck",    0.0, -0.26, 0.86, 0.74, 0.24, 0.12, "black", bevel=0.016, rot=(0.24, 0, 0))
    for bx, bmat in ((-0.22, "tail_led"), (-0.07, "amber_led"), (0.08, "cyan_led"), (0.23, "head_led")):
        k.box(f"Btn_{bx:+.2f}", bx, -0.31, 0.91, 0.09, 0.07, 0.03, bmat, bevel=0.005, rot=(0.24, 0, 0))
    k.box("Coin_Tray",      0.0, -0.28, 0.52, 0.62, 0.18, 0.12, "chrome", bevel=0.012)
    # Glowing Amber Jackpot Topper Crown
    k.cyl("Jackpot_Crown", (0.0, 0.08, 1.66), (0.0, 0.08, 1.88), 0.28, 0.22, 20, "amber_led")
    # Classic Right-Side Chrome One-Armed Bandit Pull Lever + Red Knob!
    k.cyl("Lever_Pivot",   (0.39, -0.02, 0.96), (0.48, -0.02, 0.96), 0.055, 0.048, 12, "chrome")
    k.cyl("Lever_Shaft",   (0.46, -0.02, 0.96), (0.48, -0.14, 1.44), 0.018, 0.015, 10, "chrome")
    k.cyl("Lever_Ball",    (0.48, -0.14, 1.42), (0.48, -0.14, 1.52), 0.048, 0.048, 16, "red")
    return k.export_and_verify("slot_machine", os.path.join(MOD_DIR, "slot_machine.glb"),
                               os.path.join(SRC_DIR, "slot_machine.blend"), render_sheet=True)

def build_casino_table():
    k = PbrKit()
    # Luxury Blackjack / Roulette Casino Gaming Table (Width 2.15m, Height 0.88m)
    for sx in (-0.58, 0.58):
        k.cyl(f"Pedestal_{int(sx*10)}", (sx, 0.0, 0.0), (sx, 0.0, 0.78), 0.14, 0.11, 16, "wood")
        k.cyl(f"PedFoot_{int(sx*10)}",  (sx, 0.0, 0.0), (sx, 0.0, 0.08), 0.30, 0.24, 16, "chrome")
    # Mahogany Frame Base, Emerald/Olive Baize Felt Tabletop & Padded Black Leather Armrest Rail
    k.box("Table_Under",  0.0, 0.0, 0.79, 2.08, 1.18, 0.10, "wood", bevel=0.04)
    k.box("Table_Felt",   0.0, 0.0, 0.85, 1.88, 0.98, 0.05, "olive", bevel=0.02)
    k.box("Rail_Front",   0.0, -0.56, 0.87, 2.12, 0.14, 0.09, "black", bevel=0.04)
    k.box("Rail_Back",    0.0,  0.56, 0.87, 2.12, 0.12, 0.08, "wood",  bevel=0.03)
    for sx in (-1.02, 1.02):
        k.box(f"Rail_Side_{int(sx)}", sx, 0.0, 0.87, 0.14, 1.22, 0.09, "black", bevel=0.04)
    # Brushed Chrome Dealer Chip Tray & Stack of Chips
    k.box("Chip_Tray",    0.0, 0.36, 0.88, 0.56, 0.22, 0.05, "chrome", bevel=0.01)
    for cx, cmat in ((-0.18, "red"), (-0.06, "blue"), (0.06, "white"), (0.18, "black")):
        k.cyl(f"Chips_{cx:+.2f}", (cx, 0.36, 0.89), (cx, 0.36, 0.94), 0.032, 0.032, 12, cmat)
    return k.export_and_verify("casino_table", os.path.join(MOD_DIR, "casino_table.glb"),
                               os.path.join(SRC_DIR, "casino_table.blend"), render_sheet=True)

def build_delivery_package():
    k = PbrKit()
    k.box("Parcel_Box",     0.0, 0.0, 0.22, 0.56, 0.44, 0.44, "wood", bevel=0.012, uv_scale=2.2)
    k.box("Tape_Top",       0.0, 0.0, 0.442, 0.565, 0.075, 0.008, "amber_led", bevel=0.002)
    k.box("Shipping_Label", 0.12, -0.222, 0.26, 0.18, 0.008, 0.14, "white", bevel=0.002)
    k.box("Fragile_Tag",   -0.15, -0.222, 0.32, 0.12, 0.008, 0.06, "red", bevel=0.002)
    return k.export_and_verify("delivery_package", os.path.join(MOD_DIR, "delivery_package.glb"),
                               os.path.join(SRC_DIR, "delivery_package.blend"), render_sheet=True)

def build_beach_umbrella():
    k = PbrKit()
    k.cyl("Umbrella_Pole", (0, 0, 0.0), (0, 0, 2.38), 0.028, 0.024, 14, "chrome")
    k.cyl("Pole_Finial",   (0, 0, 2.38), (0, 0, 2.48), 0.045, 0.012, 12, "chrome")
    # 8-Panel Alternating Red & White Beach Canopy!
    n_seg = 8
    r_out = 1.38
    z_top = 2.38
    z_rim = 1.88
    for i in range(n_seg):
        a0 = 2.0 * math.pi * i / n_seg
        a1 = 2.0 * math.pi * (i + 1) / n_seg
        am = 0.5 * (a0 + a1)
        bm = bmesh.new()
        v0 = bm.verts.new((0.0, 0.0, z_top))
        v1 = bm.verts.new((r_out * 0.55 * math.cos(a0), r_out * 0.55 * math.sin(a0), z_top - 0.18))
        v2 = bm.verts.new((r_out * 0.55 * math.cos(a1), r_out * 0.55 * math.sin(a1), z_top - 0.18))
        v3 = bm.verts.new((r_out * math.cos(a0), r_out * math.sin(a0), z_rim))
        v4 = bm.verts.new((r_out * math.cos(a1), r_out * math.sin(a1), z_rim))
        bm.faces.new((v0, v1, v2))
        bm.faces.new((v1, v3, v4, v2))
        obj = k.finalize(f"Canopy_Panel_{i}", bm, "red" if (i % 2 == 0) else "white", uv_scale=1.2, smooth=False)
        sol = obj.modifiers.new("Solidify", 'SOLIDIFY'); sol.thickness = 0.020; sol.offset = -1.0
        k.cyl(f"Rib_{i}", (0.0, 0.0, z_top - 0.04), (r_out * 0.96 * math.cos(a0), r_out * 0.96 * math.sin(a0), z_rim + 0.01),
              0.010, 0.008, 6, "chrome")
    return k.export_and_verify("beach_umbrella", os.path.join(MOD_DIR, "beach_umbrella.glb"),
                               os.path.join(SRC_DIR, "beach_umbrella.blend"), render_sheet=True)

def build_all():
    return [
        build_fire_hydrant(), build_mailbox(), build_bench_prop(), build_trash_bin(),
        build_bus_stop(), build_tombstone(), build_slot_machine(), build_casino_table(),
        build_delivery_package(), build_beach_umbrella(),
    ]

if __name__ == "__main__":
    result = {"props": [r["asset"] for r in build_all()]}
