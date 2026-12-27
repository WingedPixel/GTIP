// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <atomic>
#include <cstdint>

namespace gtip {

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;
    AudioEngine(AudioEngine&&) = delete;
    AudioEngine& operator=(AudioEngine&&) = delete;

    bool init();
    void shutdown();

    // Real-time continuous synthesis parameters
    // engineMode: 0=car V8, 1=boat outboard, 2=heavy tank diesel, 3=fighter jet turbine, 4=helicopter rotor chop
    void setEngineState(bool active, float rpmNorm, bool isBoat, float speedNorm, int engineMode = 0);
    void setSirenState(bool active, float proximity01);
    void setOceanState(float proximity01);
    void setWeatherState(float rainIntensity01);
    void setBeeBuzzState(float intensity01);

    // One-shot sound triggers
    void playGunshot(int weaponType); // 0=pistol, 1=rifle, 2=shotgun, 3=rocket launcher, 4=tank cannon, 5=jet missile, 6=bomb whistle/drop
    void playImpact(float intensity = 1.0f);
    void playExplosion();
    void playBuildingCollapse();
    void playTireScreech(float intensity);
    void playThunder(float intensity = 1.0f);
    void playSlidingDoor(bool opening);

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace gtip
