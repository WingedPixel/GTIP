// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "core/math.h"
#include <cstdint>

namespace gtip {

enum class SurfaceAudioType : uint8_t {
    Asphalt = 0,
    Grass   = 1,
    Sand    = 2,
    Marble  = 3,
    Water   = 4
};

enum class AcousticZone : uint8_t {
    OpenOutdoor    = 0,
    DowntownCanyon = 1,
    IndoorRoom     = 2,
    SeaCave        = 3,
    Underground    = 4,
    Underwater     = 5
};

struct AmbientMixState {
    float downtown  = 0.0f;
    float forest    = 0.0f;
    float ocean     = 0.0f;
    float rain      = 0.0f;
    float casino    = 0.0f;
    float amusement = 0.0f;
    float graveyard = 0.0f;
    float cave      = 0.0f;
};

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

    uint32_t loadedBankCount() const;
    uint32_t loadedSampleCount() const;

    // Per-frame 3D listener, acoustic zone (reverb / indoor occlusion / underwater LPF) & biome ambient mix
    void updateListener(const Vec3& pos, const Vec3& forward, const Vec3& up, const Vec3& velocity, AcousticZone zone);
    void setAmbientMix(const AmbientMixState& mix);

    // Real-time continuous synthesis / looping sample controls
    // engineMode: 0=car V8, 1=boat outboard, 2=heavy tank diesel, 3=fighter jet turbine, 4=helicopter rotor chop
    void setEngineState(bool active, float rpmNorm, bool isBoat, float speedNorm, int engineMode = 0);
    void setSirenState(bool active, float proximity01, const Vec3& sourcePos = {}, const Vec3& sourceVel = {}, bool hasPos = false);
    void setOceanState(float proximity01);
    void setWeatherState(float rainIntensity01);
    void setBeeBuzzState(float intensity01, const Vec3& sourcePos = {}, bool hasPos = false);

    // 3D spatialized & 2D one-shot sound triggers
    void playGunshot(int weaponType, const Vec3& pos = {}, bool spatial = false);
    void playImpact(float intensity = 1.0f, const Vec3& pos = {}, bool spatial = false);
    void playWoodSmash(float intensity = 1.0f, const Vec3& pos = {}, bool spatial = false);
    void playExplosion(const Vec3& pos = {}, bool spatial = false);
    void playBuildingCollapse(const Vec3& pos = {}, bool spatial = false);
    void playTireScreech(float intensity);
    void playThunder(float intensity = 1.0f);
    void playSlidingDoor(bool opening, const Vec3& pos = {}, bool spatial = false);

    // Rich living-world foley, vehicle & wildlife audio triggers
    void playFootstep(SurfaceAudioType surface, const Vec3& pos, bool sprinting = false);
    void playSplash(const Vec3& pos, float intensity = 1.0f);
    void playCarHorn(const Vec3& pos, float intensity = 0.85f);
    void playCarDoor(const Vec3& pos);
    void playElevatorDing(const Vec3& pos);
    void playCasinoWin(const Vec3& pos);
    void playFireball(const Vec3& pos);
    // speciesIdx: 0=Lion, 1=Bear, 2=Elephant, 3=Dog, 4=Cat, 5=Gull, 6=Pigeon, 7=Bat, 8=TRex, 9=DinoHerbivore, 10=Dragon
    void playAnimalCall(int speciesIdx, const Vec3& pos, float intensity = 0.85f);
    void playPedScream(const Vec3& pos, float intensity = 0.72f);

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace gtip
