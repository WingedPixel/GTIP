# Copyright 2026 Andrew Ellem (WingedPixel)
# SPDX-License-Identifier: Apache-2.0
#
# GTIP Local AI Sound Effects & Ambience Generator (TangoFlux 44.1 kHz Stereo)
# Generates studio-mastered, trimmed one-shot SFX & seamlessly crossfaded loops
# directly into assets/audio/ + writes assets/audio/audio.cfg manifest.

import argparse
import math
import os
import sys
import time
from pathlib import Path

import numpy as np
import scipy.signal as sig
import soundfile as sf
import torch

REPO_ROOT = Path(__file__).resolve().parents[2]
AUDIO_OUT = REPO_ROOT / "assets" / "audio"
CACHE_DIR = REPO_ROOT / "tools" / "audio_gen" / "cache" / "huggingface"

# Format: (filename, bank_name, prompt, duration_s, is_loop, stereo, target_db, max_trim_s)
SFX_CATALOG = [
    # ---- Seamless Looping Multi-RPM Engines & Sirens ----
    ("engine_v8_idle.wav",   "engine_v8_idle",  "Deep throaty American V8 sports car engine idling steadily, close exhaust rumble, clean continuous loop", 7.0, True, False, -6.0, 4.5),
    ("engine_v8_high.wav",   "engine_v8_high",  "Aggressive high RPM exotic sports car V8 engine roaring steadily at highway speed, loud continuous exhaust note", 7.0, True, False, -5.0, 4.5),
    ("engine_boat.wav",      "engine_boat",     "Twin marine speedboat outboard engine roaring steadily over rushing ocean water spray, continuous loop", 7.0, True, False, -6.0, 4.5),
    ("engine_tank.wav",      "engine_tank",     "Heavy armored military tank diesel engine rumbling loudly with rhythmic steel caterpillar track clanking", 7.0, True, False, -5.0, 4.5),
    ("engine_jet.wav",       "engine_jet",      "Military fighter jet afterburner turbine engine roaring powerfully in flight, continuous jet thrust sound", 7.0, True, False, -5.0, 4.5),
    ("engine_heli.wav",      "engine_heli",     "Helicopter hovering overhead with rhythmic heavy main rotor blade slap chop and turbine whine, steady loop", 7.0, True, False, -5.5, 4.5),
    ("siren_police.wav",     "siren_police",    "Loud American police patrol car electronic wail siren cycling up and down continuously outdoors", 6.0, True, False, -5.0, 4.0),
    ("sfx_tire_screech.wav", "tire_screech",    "Loud car rubber tires screeching and squealing intensely while drifting on asphalt pavement", 5.0, True, False, -6.0, 3.0),
    ("amb_bees.wav",         "amb_bees",        "Angry swarm of honey bees buzzing intensely and continuously in the air", 6.0, True, False, -7.0, 4.0),

    # ---- Seamless Stereo Biome & Weather Ambient Beds ----
    ("amb_downtown.wav",     "amb_downtown",    "Steady distant metropolis city traffic hum and urban street ambience, soft continuous background", 9.0, True, True, -12.0, 6.0),
    ("amb_forest.wav",       "amb_forest",      "Gentle wind rustling through tall pine forest trees with peaceful woodland birds chirping", 9.0, True, True, -11.0, 6.0),
    ("amb_ocean.wav",        "amb_ocean",       "Ocean surf waves washing steadily onto sandy beach shoreline with gentle coastal breeze", 9.0, True, True, -10.0, 6.0),
    ("amb_rain.wav",         "amb_rain",        "Steady heavy rain falling onto paved city streets and rooftops, rich continuous rainfall", 9.0, True, True, -10.0, 6.0),
    ("amb_casino.wav",       "amb_casino",      "Luxury hotel casino floor ambience with soft slot machine chimes, chips clinking, and warm crowd murmur", 9.0, True, True, -11.0, 6.0),
    ("amb_amusement.wav",    "amb_amusement",   "Lively seaside amusement park fairground ambience with cheerful carnival organ music and happy crowd", 9.0, True, True, -11.0, 6.0),
    ("amb_graveyard.wav",    "amb_graveyard",   "Eerie cold midnight wind howling softly through an empty stone graveyard with distant owl", 9.0, True, True, -12.0, 6.0),
    ("amb_cave.wav",         "amb_cave",        "Deep underground sea cavern ambience with slow echoing water drops and hollow subterranean rumble", 9.0, True, True, -11.0, 6.0),

    # ---- Weapons & Combat (Multi-Variation Punchy One-Shots) ----
    ("wpn_pistol_01.wav",    "wpn_pistol",      "Single sharp loud 9mm semi-automatic pistol gunshot crack outdoors with crisp metallic slide", 2.5, False, False, -1.5, 1.4),
    ("wpn_pistol_02.wav",    "wpn_pistol",      "Single punchy handgun gunshot fired outdoors with short echoing crack tail", 2.5, False, False, -1.5, 1.4),
    ("wpn_rifle_01.wav",     "wpn_rifle",       "Single loud tactical assault rifle gunshot blast with sharp supersonic crack and bolt snap", 2.5, False, False, -1.5, 1.4),
    ("wpn_rifle_02.wav",     "wpn_rifle",       "Single powerful automatic rifle shot fired in city street with crisp mechanical punch", 2.5, False, False, -1.5, 1.4),
    ("wpn_shotgun_01.wav",   "wpn_shotgun",     "Single massive booming 12-gauge shotgun blast with deep low punch and crisp echo", 3.0, False, False, -1.0, 1.8),
    ("wpn_shotgun_02.wav",   "wpn_shotgun",     "Single thunderous pump-action shotgun gunshot followed by metallic pump rack", 3.0, False, False, -1.0, 1.9),
    ("wpn_rocket.wav",       "wpn_rocket",      "RPG rocket launcher firing with explosive propellant ignition whoosh and roaring tail", 3.5, False, False, -1.5, 2.4),
    ("wpn_tank.wav",         "wpn_tank",        "Massive military main battle tank cannon firing a deafening deep bass boom with heavy recoil", 4.0, False, False, -1.0, 3.0),
    ("wpn_missile.wav",      "wpn_missile",     "Fighter jet air-to-ground missile launching with sharp high-speed supersonic whoosh", 3.0, False, False, -1.5, 2.2),
    ("wpn_bomb.wav",         "wpn_bomb",        "Falling aerial bomb whistling downward rapidly in pitch through the air", 3.0, False, False, -3.0, 2.2),
    ("wpn_laser.wav",        "wpn_laser",       "Futuristic high-energy plasma laser rifle firing a sharp sci-fi electric beam zap", 2.5, False, False, -2.0, 1.3),
    ("sfx_explosion_01.wav", "sfx_explosion",   "Massive cinematic fiery explosion detonation with deep sub-bass shockwave and flying debris", 4.5, False, False, -1.0, 3.6),
    ("sfx_explosion_02.wav", "sfx_explosion",   "Huge car bomb explosion blast with cracking fireball roar and echoing thunder rumble", 4.5, False, False, -1.0, 3.6),
    ("sfx_collapse.wav",     "sfx_collapse",    "Large concrete skyscraper building collapsing and crashing down with shattering debris and rubble", 5.0, False, False, -1.5, 4.2),
    ("sfx_thunder_01.wav",   "sfx_thunder",     "Dramatic sharp lightning bolt crack followed by deep rolling thunderstorm rumble", 6.0, False, True, -2.0, 5.2),
    ("sfx_thunder_02.wav",   "sfx_thunder",     "Loud distant rolling thunder booming across stormy sky", 6.0, False, True, -2.5, 5.2),

    # ---- Interactive World & Vehicle Foley ----
    ("sfx_impact_metal.wav", "sfx_impact",      "Heavy automobile car crash metallic crunch impact with shattering glass", 2.5, False, False, -2.0, 1.5),
    ("sfx_wood_smash.wav",   "sfx_wood_smash",  "Heavy wooden fence smashing and splintering apart cleanly", 2.5, False, False, -2.5, 1.4),
    ("sfx_car_horn.wav",     "sfx_car_horn",    "Short loud realistic dual-tone city automobile car horn honk", 2.0, False, False, -3.0, 1.0),
    ("sfx_car_door.wav",     "sfx_car_door",    "Single solid heavy car door closing shut with clean mechanical latch thud", 2.0, False, False, -3.0, 0.9),
    ("sfx_sliding_open.wav", "sfx_door_open",   "Commercial electric automatic glass sliding store door gliding smoothly open on aluminum track", 2.5, False, False, -5.0, 1.5),
    ("sfx_sliding_close.wav","sfx_door_close",  "Commercial electric automatic glass sliding store door gliding smoothly shut with soft rubber seal", 2.5, False, False, -5.0, 1.5),
    ("sfx_elevator_ding.wav","sfx_elevator",    "Clean bright metallic elevator arrival bell ding chime", 2.0, False, False, -4.0, 1.2),
    ("sfx_casino_win.wav",   "sfx_casino_win",  "Bright celebratory casino slot machine jackpot winning chime with pouring metal coins", 3.5, False, False, -3.0, 2.8),
    ("sfx_fireball.wav",     "sfx_fireball",    "Huge roaring dragon flame breath fireball blast shooting through the air", 3.5, False, False, -1.5, 2.5),
    ("sfx_splash.wav",       "sfx_splash",      "Person splashing vigorously into ocean water", 2.5, False, False, -3.0, 1.5),

    # ---- Surface-Aware Footsteps ----
    ("step_asphalt_01.wav",  "step_asphalt",    "Single short crisp sneaker shoe footstep on dry concrete pavement sidewalk", 1.5, False, False, -6.0, 0.45),
    ("step_asphalt_02.wav",  "step_asphalt",    "Single brief boot footstep tapping cleanly on asphalt road", 1.5, False, False, -6.0, 0.45),
    ("step_grass_01.wav",    "step_grass",      "Single brief footstep crunching on grass and forest dirt path", 1.5, False, False, -6.0, 0.45),
    ("step_sand.wav",        "step_sand",       "Single soft footstep crunching on dry beach sand", 1.5, False, False, -6.0, 0.45),
    ("step_marble.wav",      "step_marble",     "Single crisp shoe footstep on indoor polished marble floor", 1.5, False, False, -6.0, 0.45),
    ("step_water.wav",       "step_water",      "Single quick footstep splashing in shallow water puddle", 1.5, False, False, -5.5, 0.55),

    # ---- Wildlife, Dinosaurs & Crowd Vocalizations ----
    ("ani_lion.wav",         "ani_lion",        "Deep powerful realistic African male lion roaring fiercely outdoors", 4.0, False, False, -2.0, 3.2),
    ("ani_bear.wav",         "ani_bear",        "Ferocious large grizzly bear deep guttural growl and snarl", 3.5, False, False, -2.5, 2.6),
    ("ani_elephant.wav",     "ani_elephant",    "Loud realistic African elephant trumpeting call outdoors", 3.5, False, False, -2.5, 2.8),
    ("ani_dog.wav",          "ani_dog",         "Realistic golden retriever dog barking sharply twice outdoors", 2.5, False, False, -3.5, 1.6),
    ("ani_cat.wav",          "ani_cat",         "Clear realistic domestic tabby cat meow vocalization", 2.5, False, False, -4.5, 1.4),
    ("ani_gull.wav",         "ani_gull",        "Coastal seagull squawking crying loudly by the ocean", 3.0, False, False, -4.0, 2.0),
    ("ani_pigeon.wav",       "ani_pigeon",      "City rock pigeon soft cooing vocalization with brief wing flutter", 2.5, False, False, -5.0, 1.8),
    ("ani_bat.wav",          "ani_bat",         "Cave bat high-pitched rapid screeching squeaks and leather wing flutter", 2.5, False, False, -4.5, 1.8),
    ("ani_trex.wav",         "ani_trex",        "Colossal monstrous Tyrannosaurus Rex dinosaur thundering cinematic roar with deep sub-bass rumble", 4.5, False, False, -1.0, 3.6),
    ("ani_dino_call.wav",    "ani_dino_call",   "Deep resonant giant prehistoric dinosaur herbivore trumpeting bellow", 4.0, False, False, -2.0, 3.2),
    ("ani_dragon.wav",       "ani_dragon",      "Giant fire-breathing dragon monstrous roar with heavy leathery wing beat", 4.5, False, False, -1.5, 3.6),
    ("ped_scream.wav",       "ped_scream",      "Startled panicked adult shouting in alarm on a city street", 2.5, False, False, -3.5, 1.5),
]


def dc_block_highpass(audio: np.ndarray, sr: int, cutoff_hz: float = 28.0) -> np.ndarray:
    sos = sig.butter(2, cutoff_hz, btype="highpass", fs=sr, output="sos")
    return sig.sosfiltfilt(sos, audio, axis=0).astype(np.float32)


def resample_audio(audio: np.ndarray, src_sr: int, dst_sr: int) -> np.ndarray:
    if src_sr == dst_sr:
        return audio
    g = math.gcd(src_sr, dst_sr)
    return sig.resample_poly(audio, dst_sr // g, src_sr // g, axis=0).astype(np.float32)


def normalize_db(audio: np.ndarray, target_peak_db: float) -> np.ndarray:
    peak = float(np.max(np.abs(audio)))
    if peak < 1e-6:
        return audio
    target_lin = 10.0 ** (target_peak_db / 20.0)
    return np.clip(audio * (target_lin / peak), -0.99, 0.99).astype(np.float32)


def make_seamless_loop(audio: np.ndarray, sr: int, target_s: float) -> np.ndarray:
    """Slice cleanest middle section & apply equal-power cos/sin overlap-add loop crossfade."""
    n = audio.shape[0]
    fade_n = min(int(sr * 0.65), n // 5)
    want_n = int(sr * target_s)
    # Trim first 0.35s & last 0.35s where diffusion fade-in/out often sits
    margin = min(int(sr * 0.35), max(0, (n - want_n - fade_n) // 2))
    core = audio[margin : n - margin]
    if core.shape[0] > want_n + fade_n:
        core = core[: want_n + fade_n]
    if core.shape[0] <= fade_n * 2:
        return core
    body_n = core.shape[0] - fade_n
    out = core[:body_n].copy()
    tail = core[body_n:]
    t = np.linspace(0.0, 1.0, fade_n, dtype=np.float32)[:, None]
    w_in = np.sin(0.5 * math.pi * t)
    w_out = np.cos(0.5 * math.pi * t)
    out[:fade_n] = out[:fade_n] * w_in + tail * w_out
    return out


def trim_oneshot(audio: np.ndarray, sr: int, max_len_s: float) -> np.ndarray:
    """Trim leading silence cleanly to the transient attack & apply micro fade-in/fade-out."""
    mono_env = np.max(np.abs(audio), axis=1)
    peak = float(np.max(mono_env))
    if peak < 1e-6:
        return audio
    thresh = peak * 0.045
    hits = np.where(mono_env >= thresh)[0]
    start = max(0, int(hits[0]) - int(sr * 0.008)) if len(hits) > 0 else 0
    end_hits = np.where(mono_env >= peak * 0.008)[0]
    end = min(audio.shape[0], int(end_hits[-1]) + int(sr * 0.06)) if len(end_hits) > 0 else audio.shape[0]
    max_n = int(sr * max_len_s)
    if end - start > max_n:
        end = start + max_n
    if end - start < int(sr * 0.12):
        end = min(audio.shape[0], start + int(sr * 0.25))
    out = audio[start:end].copy()
    # 4ms click-free fade-in & 25ms smooth fade-out
    fi = min(int(sr * 0.004), out.shape[0] // 4)
    fo = min(int(sr * 0.025), out.shape[0] // 3)
    if fi > 1:
        out[:fi] *= np.linspace(0.0, 1.0, fi, dtype=np.float32)[:, None]
    if fo > 1:
        out[-fo:] *= np.linspace(1.0, 0.0, fo, dtype=np.float32)[:, None]
    return out


def write_manifest():
    banks = {}
    for fname, bank, *_ in SFX_CATALOG:
        if (AUDIO_OUT / fname).is_file():
            banks.setdefault(bank, []).append(fname)
    lines = [
        "# GTIP AI-Generated Audio Bank Manifest (auto-generated by tools/audio_gen/generate_sfx.py)",
        "# Format: bank_name = file1.wav, file2.wav, ...",
    ]
    for bank, files in banks.items():
        lines.append(f"{bank} = {', '.join(files)}")
    (AUDIO_OUT / "audio.cfg").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"[GTIP][AudioGen] Wrote manifest {AUDIO_OUT / 'audio.cfg'} ({len(banks)} banks, {sum(len(v) for v in banks.values())} files)")


def main():
    parser = argparse.ArgumentParser(description="GTIP TangoFlux 44.1kHz AI SFX Generator")
    parser.add_argument("--steps", type=int, default=35)
    parser.add_argument("--force", action="store_true")
    parser.add_argument("--only", nargs="*", default=None)
    args = parser.parse_args()

    os.environ.setdefault("HF_HOME", str(CACHE_DIR))
    AUDIO_OUT.mkdir(parents=True, exist_ok=True)
    CACHE_DIR.mkdir(parents=True, exist_ok=True)

    todo = []
    for item in SFX_CATALOG:
        fname = item[0]
        if args.only and fname not in args.only and item[1] not in args.only:
            continue
        if (AUDIO_OUT / fname).is_file() and not args.force:
            continue
        todo.append(item)

    if not todo:
        print("[GTIP][AudioGen] All requested audio assets already exist!")
        write_manifest()
        return

    from tangoflux import TangoFluxInference

    device = "cuda" if torch.cuda.is_available() else "cpu"
    print(f"[GTIP][AudioGen] Loading declare-lab/TangoFlux on {device} ({len(todo)} clips queued)...")
    t0 = time.time()
    model = TangoFluxInference(name="declare-lab/TangoFlux", device=device)
    print(f"[GTIP][AudioGen] Model loaded in {time.time() - t0:.1f}s")

    for idx, (fname, bank, prompt, dur_s, is_loop, is_stereo, target_db, max_len_s) in enumerate(todo, 1):
        ts = time.time()
        torch.manual_seed(202600 + idx * 37)
        with torch.inference_mode():
            wav_t = model.generate(prompt, steps=args.steps, duration=int(math.ceil(dur_s)))
        # wav_t shape: (2, samples) at 44100 Hz
        arr = wav_t.detach().float().cpu().numpy()
        if arr.ndim == 2 and arr.shape[0] <= 2:
            arr = arr.T  # -> (samples, channels)
        elif arr.ndim == 1:
            arr = arr[:, None]

        # Convert to mono for 3D spatial sources (clean HRTF/3D panning), keep stereo for ambient beds!
        if not is_stereo and arr.shape[1] > 1:
            arr = np.mean(arr, axis=1, keepdims=True)
        elif is_stereo and arr.shape[1] == 1:
            arr = np.repeat(arr, 2, axis=1)

        arr = dc_block_highpass(arr, 44100, 28.0)
        if is_loop:
            arr = make_seamless_loop(arr, 44100, max_len_s)
        else:
            arr = trim_oneshot(arr, 44100, max_len_s)

        # Compact high-fidelity sample rates: 32 kHz stereo beds / 24 kHz mono 3D SFX (full audible punch, ~3x smaller repo size!)
        dst_sr = 32000 if is_stereo else 24000
        arr = resample_audio(arr, 44100, dst_sr)
        arr = normalize_db(arr, target_db)

        out_path = AUDIO_OUT / fname
        sf.write(str(out_path), arr, dst_sr, subtype="PCM_16")
        kb = out_path.stat().st_size / 1024.0
        print(f"[GTIP][AudioGen] [{idx}/{len(todo)}] {fname} ({arr.shape[0]/dst_sr:.2f}s, {dst_sr}Hz {'ST' if is_stereo else 'MO'}, {kb:.0f} KB) in {time.time() - ts:.1f}s")

    write_manifest()
    print(f"[GTIP][AudioGen] COMPLETE! All {len(todo)} AI audio assets generated in {time.time() - t0:.1f}s")


if __name__ == "__main__":
    main()
