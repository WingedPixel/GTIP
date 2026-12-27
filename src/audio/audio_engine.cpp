// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "audio/audio_engine.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>

namespace gtip {

namespace {

constexpr uint32_t kSampleRate = 44100;
constexpr uint32_t kChannels = 2;
constexpr uint32_t kBufferFrames = 1024;
constexpr uint32_t kNumBuffers = 3;
constexpr size_t kMaxVoices = 24;
constexpr size_t kEventQueueSize = 64; // power of two
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kInvSampleRate = 1.0f / static_cast<float>(kSampleRate);

enum class SoundKind : uint8_t {
    Pistol = 0,
    Rifle = 1,
    Shotgun = 2,
    Impact = 3,
    Explosion = 4,
    Thunder = 5,
    RocketLaunch = 6,
    TankCannon = 7,
    MissileLaunch = 8,
    BuildingCollapse = 9,
    BombDrop = 10,
    LaserZap = 11,
    SlidingDoorOpen = 12,
    SlidingDoorClose = 13
};

struct SoundEvent {
    SoundKind kind = SoundKind::Pistol;
    float intensity = 1.0f;
};

struct Voice {
    bool active = false;
    SoundKind kind = SoundKind::Pistol;
    float time = 0.0f;
    float duration = 0.25f;
    float intensity = 1.0f;
    float phaseA = 0.0f;
    float phaseB = 0.0f;
    float lpState = 0.0f;
    float bpLow = 0.0f;
    float bpBand = 0.0f;
    float pan = 0.0f; // -1..+1
};

inline float clampfAudio(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float softClip(float x) {
    const float cx = clampfAudio(x, -3.0f, 3.0f);
    const float x2 = cx * cx;
    return cx * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float nextWhiteNoise(uint32_t& rng) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
}

} // namespace

struct AudioEngine::Impl {
    // Win32 waveOut resources
    HWAVEOUT hWaveOut = nullptr;
    HANDLE hEvent = nullptr;
    std::array<WAVEHDR, kNumBuffers> headers{};
    std::array<std::array<int16_t, kBufferFrames * kChannels>, kNumBuffers> buffers{};
    std::array<bool, kNumBuffers> headerPrepared{};
    std::atomic<bool> running{false};
    bool deviceOpen = false;
    std::thread workerThread;

    // Lock-free continuous parameters written by main thread, read by audio thread
    std::atomic<bool> engineActive{false};
    std::atomic<float> engineRpm{0.0f};
    std::atomic<bool> engineIsBoat{false};
    std::atomic<float> engineSpeed{0.0f};
    std::atomic<int> engineMode{0};

    std::atomic<bool> sirenActive{false};
    std::atomic<float> sirenProximity{0.0f};

    std::atomic<float> oceanProximity{0.0f};
    std::atomic<float> rainIntensity{0.0f};
    std::atomic<float> beeBuzzIntensity{0.0f};

    std::atomic<float> screechIntensity{0.0f};
    std::atomic<uint32_t> screechTriggerStamp{0};

    // Lock-free SPSC queue for one-shot sound events
    std::array<SoundEvent, kEventQueueSize> eventQueue{};
    std::atomic<uint32_t> eventWrite{0};
    std::atomic<uint32_t> eventRead{0};

    // Audio-thread exclusive DSP state
    uint32_t rng = 0x9E3779B9u;
    std::array<Voice, kMaxVoices> voices{};

    // Smoothed continuous parameters
    float smEngineAmp = 0.0f;
    float smEngineRpm = 0.0f;
    float smBoatMix = 0.0f;
    float smEngineSpeed = 0.0f;
    float smSirenAmp = 0.0f;
    float smOceanAmp = 0.0f;
    float smRainAmp = 0.0f;
    float smBeeBuzzAmp = 0.0f;
    double beePhaseA = 0.0;
    double beePhaseB = 0.0;
    double beePhaseC = 0.0;
    double beeLfo = 0.0;
    float smScreechAmp = 0.0f;
    float screechHoldTimer = 0.0f;
    uint32_t lastScreechStamp = 0;

    // Engine oscillators & filters
    double engPhase = 0.0;
    double engSubPhase = 0.0;
    double rotorPhase = 0.0;
    double turbinePhase = 0.0;
    float engNoiseLp = 0.0f;
    float engSprayLp = 0.0f;
    float engWindLp = 0.0f;

    // Siren oscillators
    double sirenPhase = 0.0;
    double sirenLfoTime = 0.0;

    // Ocean pink-noise state (L/R slightly decorrelated) & control-rate LFO cache
    float pinkL0 = 0.0f, pinkL1 = 0.0f, pinkL2 = 0.0f;
    float pinkR0 = 0.0f, pinkR1 = 0.0f, pinkR2 = 0.0f;
    float oceanLpL = 0.0f, oceanLpR = 0.0f;
    float rainLpL = 0.0f, rainLpR = 0.0f;
    float rainHpL = 0.0f, rainHpR = 0.0f;
    double oceanTime = 0.0;
    float oceanSwellL = 0.5f;
    float oceanSwellR = 0.5f;
    float oceanCutL = 0.055f;
    float oceanCutR = 0.055f;

    // Tire screech dual-resonant state-variable filter & control-rate coefficients
    float screechLow1 = 0.0f, screechBand1 = 0.0f;
    float screechLow2 = 0.0f, screechBand2 = 0.0f;
    double screechFmPhase = 0.0;
    float screechF1 = 0.1295f;
    float screechF2 = 0.2076f;

    void pushEvent(SoundKind kind, float intensity) {
        const uint32_t w = eventWrite.load(std::memory_order_relaxed);
        const uint32_t r = eventRead.load(std::memory_order_acquire);
        if ((w - r) >= kEventQueueSize) {
            return; // queue full, drop oldest/newest safely
        }
        eventQueue[w & (kEventQueueSize - 1)] = SoundEvent{kind, clampfAudio(intensity, 0.05f, 2.0f)};
        eventWrite.store(w + 1, std::memory_order_release);
    }

    void drainEvents() {
        uint32_t r = eventRead.load(std::memory_order_relaxed);
        const uint32_t w = eventWrite.load(std::memory_order_acquire);
        while (r != w) {
            const SoundEvent ev = eventQueue[r & (kEventQueueSize - 1)];
            spawnVoice(ev);
            ++r;
        }
        eventRead.store(r, std::memory_order_release);
    }

    void spawnVoice(const SoundEvent& ev) {
        // Find free slot, or steal oldest voice
        size_t chosen = 0;
        float oldestAge = -1.0f;
        bool foundFree = false;
        for (size_t i = 0; i < kMaxVoices; ++i) {
            if (!voices[i].active) {
                chosen = i;
                foundFree = true;
                break;
            }
            const float progress = voices[i].time / std::max(voices[i].duration, 0.01f);
            if (progress > oldestAge) {
                oldestAge = progress;
                chosen = i;
            }
        }
        (void)foundFree;

        Voice& v = voices[chosen];
        v = Voice{};
        v.active = true;
        v.kind = ev.kind;
        v.intensity = ev.intensity;
        v.pan = nextWhiteNoise(rng) * 0.22f;

        switch (ev.kind) {
            case SoundKind::Pistol:
                v.duration = 0.26f;
                break;
            case SoundKind::Rifle:
                v.duration = 0.22f;
                break;
            case SoundKind::Shotgun:
                v.duration = 0.52f;
                break;
            case SoundKind::Impact:
                v.duration = 0.17f;
                v.pan = nextWhiteNoise(rng) * 0.45f;
                break;
            case SoundKind::Explosion:
                v.duration = 1.65f;
                v.pan = nextWhiteNoise(rng) * 0.15f;
                break;
            case SoundKind::Thunder:
                v.duration = 2.85f;
                v.pan = nextWhiteNoise(rng) * 0.30f;
                break;
            case SoundKind::RocketLaunch:
                v.duration = 0.95f;
                break;
            case SoundKind::TankCannon:
                v.duration = 1.45f;
                break;
            case SoundKind::MissileLaunch:
                v.duration = 0.72f;
                break;
            case SoundKind::BuildingCollapse:
                v.duration = 2.90f;
                v.pan = nextWhiteNoise(rng) * 0.12f;
                break;
            case SoundKind::BombDrop:
                v.duration = 1.15f;
                break;
            case SoundKind::LaserZap:
                v.duration = 0.24f;
                break;
            case SoundKind::SlidingDoorOpen:
                v.duration = 0.42f;
                break;
            case SoundKind::SlidingDoorClose:
                v.duration = 0.34f;
                break;
        }
    }

    void mixVoice(Voice& v, float& outL, float& outR) {
        const float t = v.time;
        v.time += kInvSampleRate;
        if (v.time >= v.duration) {
            v.active = false;
            return;
        }

        const float n = nextWhiteNoise(rng);
        float s = 0.0f;

        switch (v.kind) {
            case SoundKind::Pistol: {
                // Crisp crack + punchy low-mid pop + brief tail
                const float transient = std::exp(-t * 320.0f) * n * 1.15f;
                const float freq = 62.0f + 220.0f * std::exp(-t * 48.0f);
                v.phaseA += freq * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float punch = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 36.0f) * 0.75f;

                v.lpState += 0.38f * (n - v.lpState);
                const float crack = (n - v.lpState * 0.55f) * std::exp(-t * 21.0f) * 0.72f;
                s = softClip((transient + punch + crack) * 1.35f) * 0.52f;
                break;
            }
            case SoundKind::Rifle: {
                // Aggressive sharp bark with mid-range punch
                const float transient = std::exp(-t * 280.0f) * n * 1.3f;
                const float freq = 55.0f + 165.0f * std::exp(-t * 40.0f);
                v.phaseA += freq * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float body = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 28.0f) * 0.85f;

                // Resonant bark bandpass around ~1200 Hz
                const float f = 0.17f;
                const float q = 0.65f;
                v.bpLow += f * v.bpBand;
                const float high = n - v.bpLow - q * v.bpBand;
                v.bpBand += f * high;
                const float bark = (v.bpBand * 1.15f + n * 0.35f) * std::exp(-t * 24.0f);
                s = softClip((transient + body + bark) * 1.45f) * 0.50f;
                break;
            }
            case SoundKind::Shotgun: {
                // Thunderous low-end boom + wide roar + street echo slap
                const float freq = 34.0f + 115.0f * std::exp(-t * 16.0f);
                v.phaseA += freq * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float boom = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 11.5f) * 1.25f;

                const float cutoff = clampfAudio(0.45f * std::exp(-t * 6.0f) + 0.06f, 0.04f, 0.6f);
                v.lpState += cutoff * (n - v.lpState);
                const float blast = (v.lpState * 1.35f + n * 0.45f * std::exp(-t * 22.0f)) * std::exp(-t * 9.5f);

                // Short urban echo tail around 95ms
                float echo = 0.0f;
                if (t > 0.085f) {
                    const float te = t - 0.085f;
                    echo = v.lpState * std::exp(-te * 10.0f) * 0.35f;
                }
                s = softClip((boom + blast + echo) * 1.5f) * 0.68f;
                break;
            }
            case SoundKind::Impact: {
                // Metallic ricochet chirp + concrete thud
                const float fChirp = 780.0f + 1900.0f * std::exp(-t * 28.0f);
                v.phaseA += fChirp * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float chirp = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 32.0f) * 0.32f;

                const float fThud = 52.0f + 140.0f * std::exp(-t * 42.0f);
                v.phaseB += fThud * kInvSampleRate;
                if (v.phaseB >= 1.0f) v.phaseB -= 1.0f;
                const float thud = std::sin(v.phaseB * kTwoPi) * std::exp(-t * 35.0f) * 0.55f;

                v.lpState += 0.25f * (n - v.lpState);
                const float grit = v.lpState * std::exp(-t * 30.0f) * 0.55f;
                s = softClip((chirp + thud + grit) * 1.3f) * 0.40f;
                break;
            }
            case SoundKind::Explosion: {
                // Deep cinematic sub-boom + filtered roar + debris crackle
                const float subFreq = 24.0f + 78.0f * std::exp(-t * 5.2f);
                v.phaseA += subFreq * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float sub = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 2.6f) * 1.35f;

                const float cutoff = clampfAudio(0.32f * std::exp(-t * 3.0f) + 0.025f, 0.02f, 0.45f);
                v.lpState += cutoff * (n - v.lpState);
                const float roar = v.lpState * std::exp(-t * 2.1f) * 1.65f;

                // Sharp initial shockwave crack
                const float shock = n * std::exp(-t * 42.0f) * 1.1f;

                // Debris crackle impulses during tail
                float crackle = 0.0f;
                if (t > 0.12f && t < 1.25f && std::abs(n) > 0.965f) {
                    crackle = n * std::exp(-(t - 0.12f) * 2.4f) * 0.85f;
                }

                s = softClip((sub + roar + shock + crackle) * 1.45f) * 0.85f;
                break;
            }
            case SoundKind::Thunder: {
                const float swell = clampfAudio(t * 2.4f, 0.0f, 1.0f);
                const float rumbleEnv = swell * std::exp(-t * 0.92f) * (0.72f + 0.28f * std::sin(t * 7.2f));
                const float crackEnv = std::exp(-t * 6.5f);
                v.phaseA += (30.0f + 18.0f * crackEnv) * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float sub = std::sin(v.phaseA * kTwoPi) * rumbleEnv * 0.56f;
                v.lpState += (0.018f + 0.055f * crackEnv) * (n - v.lpState);
                s = softClip((sub + v.lpState * rumbleEnv * 1.95f) * 0.95f) * 0.56f;
                break;
            }
            case SoundKind::RocketLaunch: {
                // RPG ignition thump + pressurized rocket whoosh tail
                const float thump = std::sin(t * 95.0f * kTwoPi) * std::exp(-t * 18.0f) * 0.95f;
                const float cutoff = clampfAudio(0.08f + 0.28f * std::exp(-t * 2.2f), 0.04f, 0.38f);
                v.lpState += cutoff * (n - v.lpState);
                const float whoosh = (v.lpState * 1.5f + n * 0.28f) * clampfAudio(t * 18.0f, 0.0f, 1.0f) * std::exp(-t * 2.6f);
                s = softClip((thump + whoosh) * 1.35f) * 0.68f;
                break;
            }
            case SoundKind::TankCannon: {
                // Massive 120mm smoothbore concussive boom + metallic breech ring
                const float fSub = 28.0f + 110.0f * std::exp(-t * 9.5f);
                v.phaseA += fSub * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float boom = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 3.4f) * 1.55f;
                const float crack = n * std::exp(-t * 52.0f) * 1.35f;
                v.lpState += (0.28f * std::exp(-t * 3.2f) + 0.03f) * (n - v.lpState);
                const float blast = v.lpState * std::exp(-t * 2.4f) * 1.55f;
                s = softClip((boom + crack + blast) * 1.45f) * 0.88f;
                break;
            }
            case SoundKind::MissileLaunch: {
                // Sharp rail-launch hiss + high-velocity rocket ignition whoosh
                const float fWhine = 920.0f + 680.0f * std::exp(-t * 6.0f);
                v.phaseA += fWhine * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float whine = std::sin(v.phaseA * kTwoPi) * std::exp(-t * 9.0f) * 0.24f;
                v.lpState += 0.26f * (n - v.lpState);
                const float hiss = (n * 0.55f + v.lpState * 1.25f) * std::exp(-t * 3.6f);
                s = softClip((whine + hiss) * 1.30f) * 0.62f;
                break;
            }
            case SoundKind::BuildingCollapse: {
                // Massive seismic concrete demolition roar + cascading rubble crashes
                const float env = clampfAudio(t * 4.0f, 0.0f, 1.0f) * std::exp(-t * 0.82f);
                v.phaseA += (22.0f + 16.0f * std::sin(t * 5.0f)) * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float rumble = std::sin(v.phaseA * kTwoPi) * env * 1.15f;
                v.lpState += 0.055f * (n - v.lpState);
                const float roar = v.lpState * env * 2.25f;
                float crash = (std::abs(n) > 0.94f) ? (n * env * 0.95f) : 0.0f;
                s = softClip((rumble + roar + crash) * 1.25f) * 0.85f;
                break;
            }
            case SoundKind::BombDrop: {
                // Metallic pylon release clunk + classic descending aerial bomb whistle!
                const float clunk = std::sin(t * 165.0f * kTwoPi) * std::exp(-t * 48.0f) * 0.65f;
                const float fWhistle = 760.0f * std::exp(-t * 0.95f) + 190.0f;
                v.phaseA += fWhistle * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                const float env = clampfAudio(t * 10.0f, 0.0f, 1.0f) * std::exp(-t * 1.45f);
                const float whistle = (std::sin(v.phaseA * kTwoPi) + 0.18f * std::sin(v.phaseA * kTwoPi * 2.0f)) * env * 0.28f;
                s = softClip((clunk + whistle) * 1.25f) * 0.58f;
                break;
            }
            case SoundKind::LaserZap: {
                // Classic crisp sci-fi plasma laser zap: rapid exponential downward frequency sweep + electric shimmer!
                const float freq = 195.0f + 2150.0f * std::exp(-t * 24.0f);
                v.phaseA += freq * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                v.phaseB += (freq * 1.503f) * kInvSampleRate;
                if (v.phaseB >= 1.0f) v.phaseB -= 1.0f;
                const float env = clampfAudio(t * 260.0f, 0.0f, 1.0f) * std::exp(-t * 15.5f);
                const float core = std::sin(v.phaseA * kTwoPi) * 0.72f + std::sin(v.phaseB * kTwoPi) * 0.34f;
                const float crack = n * std::exp(-t * 95.0f) * 0.42f;
                s = softClip((core * env + crack) * 1.35f) * 0.54f;
                break;
            }
            case SoundKind::SlidingDoorOpen: {
                // Smooth commercial automatic glass door pneumatic rail glide + gentle subtle chime
                const float env = clampfAudio(t * 16.0f, 0.0f, 1.0f) * std::exp(-std::max(0.0f, t - 0.14f) * 8.5f);
                const float fc = 0.055f + 0.045f * clampfAudio(t / 0.35f, 0.0f, 1.0f);
                v.bpLow  += fc * v.bpBand;
                const float hp = n - v.bpLow - 0.42f * v.bpBand;
                v.bpBand += fc * hp;
                // Gentle electric track hum + soft retail chime ping
                v.phaseA += 145.0f * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                v.phaseB += ((t < 0.09f) ? 880.0f : 1174.66f) * kInvSampleRate;
                if (v.phaseB >= 1.0f) v.phaseB -= 1.0f;
                const float chimeEnv = std::exp(-t * 14.0f) * 0.11f;
                const float glide = (v.bpBand * 0.48f + std::sin(v.phaseA * kTwoPi) * 0.09f) * env;
                s = (glide + std::sin(v.phaseB * kTwoPi) * chimeEnv) * 0.42f;
                break;
            }
            case SoundKind::SlidingDoorClose: {
                // Quiet damped pneumatic rail closing glide (no chime)
                const float env = clampfAudio(t * 14.0f, 0.0f, 1.0f) * std::exp(-std::max(0.0f, t - 0.10f) * 9.5f);
                const float fc = 0.080f - 0.035f * clampfAudio(t / 0.32f, 0.0f, 1.0f);
                v.bpLow  += fc * v.bpBand;
                const float hp = n - v.bpLow - 0.45f * v.bpBand;
                v.bpBand += fc * hp;
                v.phaseA += 120.0f * kInvSampleRate;
                if (v.phaseA >= 1.0f) v.phaseA -= 1.0f;
                s = (v.bpBand * 0.42f + std::sin(v.phaseA * kTwoPi) * 0.07f) * env * 0.36f;
                break;
            }
        }

        s *= v.intensity;
        const float gainL = 1.0f - std::max(0.0f, v.pan);
        const float gainR = 1.0f + std::min(0.0f, v.pan);
        outL += s * gainL;
        outR += s * gainR;
    }

    void synthesizeBlock(int16_t* dst, uint32_t frames) {
        drainEvents();

        // Snapshot atomics once per block
        const float targetEngAmp = engineActive.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        const float targetRpm = clampfAudio(engineRpm.load(std::memory_order_relaxed), 0.0f, 1.25f);
        const float targetBoat = engineIsBoat.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        const float targetSpeed = clampfAudio(engineSpeed.load(std::memory_order_relaxed), 0.0f, 1.5f);
        const int curEngMode = engineMode.load(std::memory_order_relaxed);

        const float targetSiren = sirenActive.load(std::memory_order_relaxed)
            ? clampfAudio(sirenProximity.load(std::memory_order_relaxed), 0.0f, 1.0f)
            : 0.0f;
        const float targetOcean = clampfAudio(oceanProximity.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const float targetRain  = clampfAudio(rainIntensity.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const float targetBee   = clampfAudio(beeBuzzIntensity.load(std::memory_order_relaxed), 0.0f, 1.0f);

        const uint32_t stamp = screechTriggerStamp.load(std::memory_order_acquire);
        if (stamp != lastScreechStamp) {
            lastScreechStamp = stamp;
            screechHoldTimer = 0.14f;
        }
        const float rawScreech = (screechHoldTimer > 0.0f)
            ? clampfAudio(screechIntensity.load(std::memory_order_relaxed), 0.0f, 1.0f)
            : 0.0f;

        const float smoothFast = 0.0018f;
        const float smoothMed = 0.0008f;

        for (uint32_t i = 0; i < frames; ++i) {
            // Smooth continuous targets to eliminate zipper noise / clicks
            smEngineAmp += smoothFast * (targetEngAmp - smEngineAmp);
            smEngineRpm += smoothFast * (targetRpm - smEngineRpm);
            smBoatMix += smoothMed * (targetBoat - smBoatMix);
            smEngineSpeed += smoothMed * (targetSpeed - smEngineSpeed);
            smSirenAmp += smoothFast * (targetSiren - smSirenAmp);
            smOceanAmp += smoothMed * (targetOcean - smOceanAmp);
            smRainAmp  += smoothMed * (targetRain  - smRainAmp);
            smBeeBuzzAmp += smoothFast * (targetBee - smBeeBuzzAmp);

            if (screechHoldTimer > 0.0f) {
                screechHoldTimer = std::max(0.0f, screechHoldTimer - kInvSampleRate);
            }
            const float targetScreech = (screechHoldTimer > 0.0f) ? rawScreech : 0.0f;
            smScreechAmp += 0.0045f * (targetScreech - smScreechAmp);

            float outL = 0.0f;
            float outR = 0.0f;

            const float wNoise = nextWhiteNoise(rng);

            // 1. Continuous Vehicle / Boat / Tank / Jet / Helicopter Engine Synthesizer
            if (smEngineAmp > 0.001f) {
                engNoiseLp += 0.08f * (wNoise - engNoiseLp);

                float engTotal = 0.0f;
                if (curEngMode == 4) {
                    // Attack Helicopter 4-blade rhythmic main rotor chop-chop + turboshaft turbine hum
                    const float bladeFreq = 11.5f + smEngineRpm * 6.5f;
                    rotorPhase += static_cast<double>(bladeFreq) * static_cast<double>(kInvSampleRate);
                    if (rotorPhase >= 1.0) rotorPhase -= 1.0;
                    const float rp = static_cast<float>(rotorPhase) * kTwoPi;
                    const float halfSin = 0.5f + 0.5f * std::sin(rp);
                    const float bladePulse = halfSin * halfSin * halfSin;

                    const float shaftFreq = 140.0f + smEngineRpm * 420.0f;
                    turbinePhase += static_cast<double>(shaftFreq) * static_cast<double>(kInvSampleRate);
                    if (turbinePhase >= 1.0) turbinePhase -= 1.0;

                    engWindLp += (0.045f + 0.085f * bladePulse) * (wNoise - engWindLp);
                    const float chop = engWindLp * (0.65f + 2.35f * bladePulse);
                    const float subThump = std::sin(rp * 2.0f) * 0.22f * bladePulse;
                    const float turb = std::sin(static_cast<float>(turbinePhase) * kTwoPi) * 0.06f;
                    engTotal = softClip((chop + subThump + turb) * 1.35f) * 0.34f * smEngineAmp;
                } else if (curEngMode == 3) {
                    // Supersonic Fighter Jet turbine whine + roaring afterburner jetwash
                    const float turbFreq = 420.0f + smEngineRpm * 980.0f;
                    turbinePhase += static_cast<double>(turbFreq) * static_cast<double>(kInvSampleRate);
                    if (turbinePhase >= 1.0) turbinePhase -= 1.0;
                    const float whine = std::sin(static_cast<float>(turbinePhase) * kTwoPi) * (0.08f + 0.10f * smEngineRpm);
                    engWindLp += (0.07f + 0.18f * smEngineRpm) * (wNoise - engWindLp);
                    const float jetRoar = softClip(engWindLp * (1.8f + smEngineRpm * 2.4f) + wNoise * 0.18f * smEngineRpm) * 0.34f;
                    engTotal = (whine + jetRoar) * smEngineAmp;
                } else if (curEngMode == 2) {
                    // Heavy Main Battle Tank turbine-diesel rumble + armored track clatter
                    const float tankFreq = 36.0f + smEngineRpm * 158.0f;
                    engPhase += static_cast<double>(tankFreq) * static_cast<double>(kInvSampleRate);
                    if (engPhase >= 1.0) engPhase -= 1.0;
                    engSubPhase += static_cast<double>(tankFreq * 0.5f) * static_cast<double>(kInvSampleRate);
                    if (engSubPhase >= 1.0) engSubPhase -= 1.0;
                    const float p = static_cast<float>(engPhase) * kTwoPi;
                    const float ps = static_cast<float>(engSubPhase) * kTwoPi;
                    const float tankBase = std::sin(ps * 0.65f) * 0.58f + std::sin(p * 0.72f) * 0.36f;
                    const float trackClack = (std::sin(p * 3.5f) > 0.75f ? 0.14f : 0.0f) * clampfAudio(smEngineSpeed * 2.0f, 0.0f, 1.0f);
                    engTotal = (softClip((tankBase + engNoiseLp * 0.42f) * 1.55f) * 0.28f + trackClack) * smEngineAmp;
                } else {
                    const float carFreq = 36.0f + smEngineRpm * 158.0f;
                    const float boatFreq = 26.0f + smEngineRpm * 92.0f;
                    const float baseFreq = carFreq * (1.0f - smBoatMix) + boatFreq * smBoatMix;

                    engPhase += static_cast<double>(baseFreq) * static_cast<double>(kInvSampleRate);
                    if (engPhase >= 1.0) engPhase -= 1.0;
                    engSubPhase += static_cast<double>(baseFreq * 0.5f) * static_cast<double>(kInvSampleRate);
                    if (engSubPhase >= 1.0) engSubPhase -= 1.0;

                    const float p = static_cast<float>(engPhase) * kTwoPi;
                    const float ps = static_cast<float>(engSubPhase) * kTwoPi;

                    float carSig = 0.0f;
                    if (smBoatMix < 0.999f) {
                        // Car V8 harmonic stack + exhaust grit + tire/wind rush
                        const float carSub = std::sin(ps) * 0.36f;
                        const float carH1 = std::sin(p) * 0.42f;
                        const float carH2 = std::sin(p * 2.0f + 0.3f) * (0.24f + 0.16f * smEngineRpm);
                        const float carH3 = std::sin(p * 3.0f) * (0.12f + 0.18f * smEngineRpm);
                        const float carH4 = std::sin(p * 4.0f) * (0.04f + 0.14f * smEngineRpm * smEngineRpm);
                        const float carExhaust = softClip((carSub + carH1 + carH2 + carH3 + carH4) * (1.25f + smEngineRpm * 0.7f) + engNoiseLp * 0.25f);
                        engWindLp += 0.05f * (wNoise - engWindLp);
                        const float carWind = engWindLp * smEngineSpeed * 0.16f;
                        carSig = carExhaust * 0.24f + carWind;
                    }

                    float boatSig = 0.0f;
                    if (smBoatMix > 0.001f) {
                        // Boat outboard/marine burble + hull water spray
                        const float boatSub = std::sin(ps) * 0.52f;
                        const float boatH1 = std::sin(p) * 0.35f;
                        const float boatH2 = std::sin(p * 2.0f) * 0.18f;
                        const float burbleMod = 0.72f + 0.28f * std::sin(ps * 0.5f + engNoiseLp * 3.0f);
                        const float boatMotor = softClip((boatSub + boatH1 + boatH2) * burbleMod * 1.55f) * 0.25f;
                        engSprayLp += (0.04f + 0.12f * smEngineSpeed) * (wNoise - engSprayLp);
                        const float boatSpray = engSprayLp * (0.06f + 0.28f * smEngineSpeed);
                        boatSig = boatMotor + boatSpray;
                    }

                    engTotal = (carSig * (1.0f - smBoatMix) + boatSig * smBoatMix) * smEngineAmp;
                }
                // Subtle stereo width
                outL += engTotal * 0.96f + engNoiseLp * 0.015f * smEngineAmp;
                outR += engTotal * 1.04f - engNoiseLp * 0.015f * smEngineAmp;
            }

            // 2. Continuous Police Siren Synthesizer (classic dual-mode Wail + Yelp)
            if (smSirenAmp > 0.001f) {
                sirenLfoTime += static_cast<double>(kInvSampleRate);
                const float cycle = static_cast<float>(std::fmod(sirenLfoTime, 8.0));
                float mod01 = 0.0f;
                if (cycle < 5.0f) {
                    // Classic Wail
                    mod01 = 0.5f - 0.5f * std::cos(cycle * kTwoPi * 0.22f);
                } else {
                    // Urgent Yelp
                    mod01 = 0.5f - 0.5f * std::cos((cycle - 5.0f) * kTwoPi * 1.95f);
                }
                const float sirenFreq = 640.0f + mod01 * 840.0f;
                sirenPhase += static_cast<double>(sirenFreq) * static_cast<double>(kInvSampleRate);
                if (sirenPhase >= 1.0) sirenPhase -= 1.0;

                const float sp = static_cast<float>(sirenPhase) * kTwoPi;
                const float horn = softClip((std::sin(sp) + 0.28f * std::sin(sp * 2.0f) + 0.14f * std::sin(sp * 3.0f)) * 1.25f);
                const float sirenGain = smSirenAmp * smSirenAmp * 0.22f;
                // Slight stereo pan sweep so siren feels alive
                const float panMod = 0.14f * std::sin(static_cast<float>(sirenLfoTime) * 1.1f);
                outL += horn * sirenGain * (1.0f - panMod);
                outR += horn * sirenGain * (1.0f + panMod);
            }

            // 3. Continuous Ocean Waves Ambient (filtered pink noise + control-rate wave swell LFOs)
            if (smOceanAmp > 0.001f) {
                oceanTime += static_cast<double>(kInvSampleRate);
                const float nL = nextWhiteNoise(rng);
                const float nR = nextWhiteNoise(rng);

                // Lightweight 3-pole pinking approximation
                pinkL0 = 0.99765f * pinkL0 + nL * 0.0990460f;
                pinkL1 = 0.96300f * pinkL1 + nL * 0.2965164f;
                pinkL2 = 0.57000f * pinkL2 + nL * 1.0526913f;
                const float pinkL = (pinkL0 + pinkL1 + pinkL2 + nL * 0.1848f) * 0.14f;

                pinkR0 = 0.99765f * pinkR0 + nR * 0.0990460f;
                pinkR1 = 0.96300f * pinkR1 + nR * 0.2965164f;
                pinkR2 = 0.57000f * pinkR2 + nR * 1.0526913f;
                const float pinkR = (pinkR0 + pinkR1 + pinkR2 + nR * 0.1848f) * 0.14f;

                if ((i & 31u) == 0u) {
                    const float ot = static_cast<float>(oceanTime);
                    oceanSwellL = 0.5f + 0.5f * std::sin(ot * 0.85f);
                    oceanSwellR = 0.5f + 0.5f * std::sin(ot * 0.85f + 1.1f);
                    const float surf = 0.5f + 0.5f * std::sin(ot * 0.42f + 0.4f);
                    oceanCutL = 0.028f + 0.11f * oceanSwellL * surf;
                    oceanCutR = 0.028f + 0.11f * oceanSwellR * surf;
                }

                oceanLpL += oceanCutL * (pinkL - oceanLpL);
                oceanLpR += oceanCutR * (pinkR - oceanLpR);

                const float oceanGain = smOceanAmp * 0.30f;
                outL += oceanLpL * oceanGain * (0.65f + 0.55f * oceanSwellL);
                outR += oceanLpR * oceanGain * (0.65f + 0.55f * oceanSwellR);
            }

            // 3b. Continuous Stereo Rain Ambience (band-passed patter + crisp droplet hiss)
            if (smRainAmp > 0.002f) {
                const float rL = nextWhiteNoise(rng);
                const float rR = nextWhiteNoise(rng);
                rainLpL += 0.24f * (rL - rainLpL);
                rainLpR += 0.24f * (rR - rainLpR);
                rainHpL += 0.035f * (rainLpL - rainHpL);
                rainHpR += 0.035f * (rainLpR - rainHpR);
                const float patL = rainLpL - rainHpL * 0.72f;
                const float patR = rainLpR - rainHpR * 0.72f;
                const float rainGain = smRainAmp * 0.20f;
                outL += (patL * 0.85f + rL * 0.08f) * rainGain;
                outR += (patR * 0.85f + rR * 0.08f) * rainGain;
            }

            // 4. Tire Screech (dual high-Q resonant bandpass noise, control-rate SVF coefficients)
            if (smScreechAmp > 0.002f) {
                screechFmPhase += 19.0 * static_cast<double>(kInvSampleRate);
                if (screechFmPhase >= 1.0) screechFmPhase -= 1.0;

                if ((i & 31u) == 0u) {
                    const float wob = std::sin(static_cast<float>(screechFmPhase) * kTwoPi);
                    screechF1 = 2.0f * std::sin(3.14159265f * (910.0f + wob * 45.0f) * kInvSampleRate);
                    screechF2 = 2.0f * std::sin(3.14159265f * (1460.0f - wob * 60.0f) * kInvSampleRate);
                }
                const float q = 0.095f;

                screechLow1 += screechF1 * screechBand1;
                const float h1 = wNoise - screechLow1 - q * screechBand1;
                screechBand1 += screechF1 * h1;

                screechLow2 += screechF2 * screechBand2;
                const float h2 = wNoise - screechLow2 - q * screechBand2;
                screechBand2 += screechF2 * h2;

                const float squeal = softClip((screechBand1 * 0.7f + screechBand2 * 0.55f) * 0.85f) * smScreechAmp * 0.24f;
                outL += squeal * 0.95f;
                outR += squeal * 1.05f;
            }

            // 4b. Angry Bee Swarm Buzz (3 detuned stereo buzzing sawtooth-harmonics around 185-245 Hz!)
            if (smBeeBuzzAmp > 0.003f) {
                beeLfo += 5.4 * static_cast<double>(kInvSampleRate);
                if (beeLfo >= 1.0) beeLfo -= 1.0;
                const float fm = std::sin(static_cast<float>(beeLfo) * kTwoPi);
                beePhaseA += (192.0 + fm * 14.0) * static_cast<double>(kInvSampleRate);
                beePhaseB += (214.0 - fm * 11.0) * static_cast<double>(kInvSampleRate);
                beePhaseC += (238.0 + fm * 18.0) * static_cast<double>(kInvSampleRate);
                if (beePhaseA >= 1.0) beePhaseA -= 1.0;
                if (beePhaseB >= 1.0) beePhaseB -= 1.0;
                if (beePhaseC >= 1.0) beePhaseC -= 1.0;
                const float sawA = static_cast<float>(beePhaseA) * 2.0f - 1.0f;
                const float sawB = static_cast<float>(beePhaseB) * 2.0f - 1.0f;
                const float sawC = static_cast<float>(beePhaseC) * 2.0f - 1.0f;
                const float buzzL = softClip((sawA * 0.65f + sawB * 0.55f + sawC * 0.35f) * 1.25f) * smBeeBuzzAmp * 0.16f;
                const float buzzR = softClip((sawB * 0.65f + sawC * 0.55f + sawA * 0.35f) * 1.25f) * smBeeBuzzAmp * 0.16f;
                outL += buzzL;
                outR += buzzR;
            }

            // 5. Polyphonic One-Shot Sound Voices
            for (auto& v : voices) {
                if (v.active) {
                    mixVoice(v, outL, outR);
                }
            }

            // Master soft-clipping limiter -> 16-bit signed PCM
            const float masterL = softClip(outL * 0.90f);
            const float masterR = softClip(outR * 0.90f);

            dst[i * 2 + 0] = static_cast<int16_t>(clampfAudio(masterL * 32767.0f, -32767.0f, 32767.0f));
            dst[i * 2 + 1] = static_cast<int16_t>(clampfAudio(masterR * 32767.0f, -32767.0f, 32767.0f));
        }
    }

    void workerLoop() {
        while (running.load(std::memory_order_acquire)) {
            bool queuedAny = false;
            for (uint32_t i = 0; i < kNumBuffers; ++i) {
                if (!running.load(std::memory_order_acquire)) {
                    break;
                }
                if ((headers[i].dwFlags & WHDR_INQUEUE) == 0) {
                    synthesizeBlock(buffers[i].data(), kBufferFrames);
                    if (waveOutWrite(hWaveOut, &headers[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                        queuedAny = true;
                    }
                }
            }
            if (!queuedAny) {
                WaitForSingleObject(hEvent, 15);
            }
        }
    }
};

AudioEngine::AudioEngine() : m_impl(new Impl()) {}

AudioEngine::~AudioEngine() {
    shutdown();
    delete m_impl;
    m_impl = nullptr;
}

bool AudioEngine::init() {
    if (!m_impl) {
        return false;
    }
    if (m_impl->deviceOpen) {
        return true;
    }

    // Gracefully handle headless / sandboxed machines with no audio device
    if (waveOutGetNumDevs() == 0) {
        return false;
    }

    m_impl->hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_impl->hEvent) {
        return false;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = static_cast<WORD>(kChannels);
    wfx.nSamplesPerSec = kSampleRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = static_cast<WORD>((wfx.nChannels * wfx.wBitsPerSample) / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    wfx.cbSize = 0;

    MMRESULT res = waveOutOpen(
        &m_impl->hWaveOut,
        WAVE_MAPPER,
        &wfx,
        reinterpret_cast<DWORD_PTR>(m_impl->hEvent),
        0,
        CALLBACK_EVENT
    );

    if (res != MMSYSERR_NOERROR || !m_impl->hWaveOut) {
        CloseHandle(m_impl->hEvent);
        m_impl->hEvent = nullptr;
        m_impl->hWaveOut = nullptr;
        return false;
    }

    for (uint32_t i = 0; i < kNumBuffers; ++i) {
        std::memset(m_impl->buffers[i].data(), 0, m_impl->buffers[i].size() * sizeof(int16_t));
        WAVEHDR& hdr = m_impl->headers[i];
        std::memset(&hdr, 0, sizeof(WAVEHDR));
        hdr.lpData = reinterpret_cast<LPSTR>(m_impl->buffers[i].data());
        hdr.dwBufferLength = static_cast<DWORD>(m_impl->buffers[i].size() * sizeof(int16_t));
        if (waveOutPrepareHeader(m_impl->hWaveOut, &hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
            m_impl->headerPrepared[i] = true;
        } else {
            m_impl->headerPrepared[i] = false;
            shutdown();
            return false;
        }
    }

    m_impl->deviceOpen = true;
    m_impl->running.store(true, std::memory_order_release);
    m_impl->workerThread = std::thread([this]() {
        m_impl->workerLoop();
    });
    return true;
}

void AudioEngine::shutdown() {
    if (!m_impl) {
        return;
    }

    m_impl->running.store(false, std::memory_order_release);
    if (m_impl->hEvent) {
        SetEvent(m_impl->hEvent);
    }

    if (m_impl->workerThread.joinable()) {
        m_impl->workerThread.join();
    }

    if (m_impl->hWaveOut) {
        waveOutReset(m_impl->hWaveOut);
        for (uint32_t i = 0; i < kNumBuffers; ++i) {
            if (m_impl->headerPrepared[i]) {
                waveOutUnprepareHeader(m_impl->hWaveOut, &m_impl->headers[i], sizeof(WAVEHDR));
                m_impl->headerPrepared[i] = false;
            }
        }
        waveOutClose(m_impl->hWaveOut);
        m_impl->hWaveOut = nullptr;
    }

    if (m_impl->hEvent) {
        CloseHandle(m_impl->hEvent);
        m_impl->hEvent = nullptr;
    }

    m_impl->deviceOpen = false;
}

void AudioEngine::setEngineState(bool active, float rpmNorm, bool isBoat, float speedNorm, int engineMode) {
    if (!m_impl) return;
    m_impl->engineActive.store(active, std::memory_order_relaxed);
    m_impl->engineRpm.store(clampfAudio(rpmNorm, 0.0f, 1.25f), std::memory_order_relaxed);
    m_impl->engineIsBoat.store(isBoat, std::memory_order_relaxed);
    m_impl->engineSpeed.store(clampfAudio(speedNorm, 0.0f, 1.5f), std::memory_order_relaxed);
    m_impl->engineMode.store(engineMode, std::memory_order_relaxed);
}

void AudioEngine::setSirenState(bool active, float proximity01) {
    if (!m_impl) return;
    m_impl->sirenActive.store(active, std::memory_order_relaxed);
    m_impl->sirenProximity.store(clampfAudio(proximity01, 0.0f, 1.0f), std::memory_order_relaxed);
}

void AudioEngine::setOceanState(float proximity01) {
    if (!m_impl) return;
    m_impl->oceanProximity.store(clampfAudio(proximity01, 0.0f, 1.0f), std::memory_order_relaxed);
}

void AudioEngine::setWeatherState(float rainIntensity01) {
    if (!m_impl) return;
    m_impl->rainIntensity.store(clampfAudio(rainIntensity01, 0.0f, 1.0f), std::memory_order_relaxed);
}

void AudioEngine::setBeeBuzzState(float intensity01) {
    if (!m_impl) return;
    m_impl->beeBuzzIntensity.store(clampfAudio(intensity01, 0.0f, 1.0f), std::memory_order_relaxed);
}

void AudioEngine::playGunshot(int weaponType) {
    if (!m_impl || !m_impl->deviceOpen) return;
    SoundKind kind = SoundKind::Rifle;
    if (weaponType == 0) kind = SoundKind::Pistol;
    else if (weaponType == 2) kind = SoundKind::Shotgun;
    else if (weaponType == 3) kind = SoundKind::RocketLaunch;
    else if (weaponType == 4) kind = SoundKind::TankCannon;
    else if (weaponType == 5) kind = SoundKind::MissileLaunch;
    else if (weaponType == 6) kind = SoundKind::BombDrop;
    else if (weaponType == 7) kind = SoundKind::LaserZap;
    m_impl->pushEvent(kind, 1.0f);
}

void AudioEngine::playImpact(float intensity) {
    if (!m_impl || !m_impl->deviceOpen) return;
    m_impl->pushEvent(SoundKind::Impact, intensity);
}

void AudioEngine::playExplosion() {
    if (!m_impl || !m_impl->deviceOpen) return;
    m_impl->pushEvent(SoundKind::Explosion, 1.15f);
}

void AudioEngine::playBuildingCollapse() {
    if (!m_impl || !m_impl->deviceOpen) return;
    m_impl->pushEvent(SoundKind::BuildingCollapse, 1.25f);
}

void AudioEngine::playTireScreech(float intensity) {
    if (!m_impl || !m_impl->deviceOpen) return;
    m_impl->screechIntensity.store(clampfAudio(intensity, 0.0f, 1.0f), std::memory_order_relaxed);
    m_impl->screechTriggerStamp.fetch_add(1, std::memory_order_release);
}

void AudioEngine::playThunder(float intensity) {
    if (!m_impl || !m_impl->deviceOpen) return;
    m_impl->pushEvent(SoundKind::Thunder, intensity);
}

void AudioEngine::playSlidingDoor(bool opening) {
    if (!m_impl || !m_impl->deviceOpen) return;
    m_impl->pushEvent(opening ? SoundKind::SlidingDoorOpen : SoundKind::SlidingDoorClose, opening ? 0.85f : 0.72f);
}

} // namespace gtip
