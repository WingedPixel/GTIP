# GTIP — Grand Theft IP (Intellectual Property)

A native **C++20 / Vulkan 1.4 / Visual Studio 2026 (`v145`)** open-world crime simulator built with zero third-party C++ dependencies by an AI agent swarm to benchmark AI vibe-coded AAA games.

See [PROMPT.md](PROMPT.md) for the complete verbatim prompt archive, swarm timing, and token telemetry.

## Build & Run

### Option 1 — Visual Studio 2026 IDE
1. Compile shaders first (one time or after editing `shaders/*.glsl`):
   ```powershell
   powershell -ExecutionPolicy Bypass -File build_shaders.ps1
   ```
2. Open `GTIP.sln` in **Visual Studio 2026**, select `Release | x64`, and press **F5**.

### Option 2 — Command Line Build
```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Config Release
.\build\bin\Release\GTIP.exe
```

### Automated GPU Smoke Test
```powershell
.\build\bin\Release\GTIP.exe --smoke-test
```

## Controls

| Key / Input | Action |
| --- | --- |
| **W A S D** | Move / Drive / Pilot Boat |
| **Mouse** | Look / Aim Camera |
| **F** | Enter or Exit Nearest Car / Truck / Police Cruiser / Harbor Boat |
| **E** | Rob Bank, Jewelry Store, or Corner Store (look for `$` & diamond icons on minimap!) |
| **Left Click** | Fire Weapon |
| **Right Click** | Aim Down Sights (ADS) |
| **1 / 2 / 3** or **Scroll** | Switch Weapon (Pistol / Assault Rifle / Shotgun) |
| **R** | Reload |
| **Space** | Jump (on foot) / Handbrake Drift (in car) |
| **Shift** | Sprint (on foot) / Nitro Boost (in car) |
| **V** | Toggle 3rd-Person / 1st-Person Camera |
| **[ / ]** | Scrub Time of Day (Dawn / Noon / Golden Hour / Neon Night) |
| **T** | Toggle Auto Day-Night Cycle |
| **ESC** | Release / Lock Mouse Cursor (`Q` while unlocked exits) |

### Live AAA Graphics Feature Toggles
- **F1**: Toggle Benchmark & Telemetry HUD
- **F2**: Dynamic GI (3D L1 Spherical-Harmonics Probe Grid)
- **F3**: 4096×4096 × 4 SDSM Depth-Analyzed Cascaded Shadow Maps (CSM)
- **F5**: 32-Bit Visibility Bitmask Ambient Occlusion (VBAO) + Joint Depth-Normal Bilateral Blur
- **F6**: Dynamic Reflections (SSR + Live Cubemap Probe)
- **F7**: Temporal Anti-Aliasing (TAA)
- **F8**: Raymarched Volumetric Clouds
- **F9**: Volumetric Height Fog & CSM God Rays
- **F10**: Simulated Gerstner Ocean & Harbor Water
- **F11**: Physically Modelled Lens Flare, Anamorphic Glare & Bloom
- **F12** / **Shift+F12**: Cycle 16 Live Offscreen & Post-Processing Buffer Visualizations (G-Buffer Albedo/Normals/PBR/Emissive/Velocity, Depth, SSAO, SSSS, SSR, Dynamic GI/Probe, Bloom, Glare/Flare Isolated, 2×2 CSM Cascades, 2×2 Split-Screen Inspector; **Backspace** resets to Final Output)

## License

This project is licensed under the **Apache License 2.0** — see [LICENSE](LICENSE) for full terms.

