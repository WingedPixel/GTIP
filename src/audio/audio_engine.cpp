// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
//
// GTIP AAA 3D Spatial Audio Engine powered by miniaudio (WASAPI) + AI-Generated SFX Banks:
//   - Native low-latency WASAPI mixing, true 3D listener spatialization, distance rolloff & Doppler shift
//   - Preloaded in-memory multi-variation WAV banks (assets/audio/audio.cfg) with zero-stutter playback
//   - Custom real-time stereo Schroeder Reverb + Downtown Canyon Slapback + Underwater LPF + Limiter DSP node
//   - Real-time Outdoor Ambience Occlusion LPF (muffles exterior rain/traffic smoothly when indoors or underwater)
//   - Multi-RPM crossfaded vehicle engine loops + 8 crossfading biome/weather stereo ambient beds

#include "audio/audio_engine.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_FLAC
#define MA_NO_MP3
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "third_party/miniaudio.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace gtip {

namespace {

constexpr size_t kMaxOneShotVoices = 36;
constexpr size_t kNumCombFilters   = 4;
constexpr size_t kNumAllpass       = 2;
constexpr float  kPi               = 3.14159265358979323846f;

inline float clampAudio(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float softLimit(float x) {
    const float cx = clampAudio(x, -2.5f, 2.5f);
    const float x2 = cx * cx;
    return cx * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float rand01(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<float>(s & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

inline std::string trimStr(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// ============================================================================
// Custom Real-Time Stereo Acoustic DSP Node (Schroeder Reverb + Canyon Slapback + Underwater LPF)
// ============================================================================
struct AcousticDspNode {
    ma_node_base base{};
    uint32_t sampleRate = 48000;

    // Lock-free acoustic targets written by main thread
    std::atomic<float> targetWet{0.08f};
    std::atomic<float> targetDecay{0.42f};
    std::atomic<float> targetSlap{0.0f};
    std::atomic<float> targetLpfAlpha{1.0f}; // 1.0 = full bandwidth, ~0.06 = underwater 450Hz

    // Audio-thread smoothed parameters
    float smWet   = 0.08f;
    float smDecay = 0.42f;
    float smSlap  = 0.0f;
    float smAlpha = 1.0f;

    // Stereo Schroeder comb buffers + damping states
    std::array<std::vector<float>, kNumCombFilters> combL;
    std::array<std::vector<float>, kNumCombFilters> combR;
    std::array<size_t, kNumCombFilters> combIdxL{};
    std::array<size_t, kNumCombFilters> combIdxR{};
    std::array<float, kNumCombFilters> combDampL{};
    std::array<float, kNumCombFilters> combDampR{};

    // Stereo allpass diffusers
    std::array<std::vector<float>, kNumAllpass> apL;
    std::array<std::vector<float>, kNumAllpass> apR;
    std::array<size_t, kNumAllpass> apIdxL{};
    std::array<size_t, kNumAllpass> apIdxR{};

    // Urban canyon slapback delay line (~115ms L / ~132ms R)
    std::vector<float> slapL;
    std::vector<float> slapR;
    size_t slapIdxL = 0;
    size_t slapIdxR = 0;

    // 2-pole cascaded underwater / occlusion LPF state
    float lp1L = 0.0f, lp2L = 0.0f;
    float lp1R = 0.0f, lp2R = 0.0f;

    void allocate(uint32_t sr) {
        sampleRate = (sr > 8000u) ? sr : 48000u;
        const float scale = static_cast<float>(sampleRate) / 44100.0f;
        constexpr uint32_t kCombBase[kNumCombFilters] = {1557, 1617, 1491, 1422};
        constexpr uint32_t kApBase[kNumAllpass]       = {225, 556};
        for (size_t i = 0; i < kNumCombFilters; ++i) {
            combL[i].assign(static_cast<size_t>(kCombBase[i] * scale) + 1u, 0.0f);
            combR[i].assign(static_cast<size_t>((kCombBase[i] + 23u) * scale) + 1u, 0.0f);
            combIdxL[i] = combIdxR[i] = 0;
            combDampL[i] = combDampR[i] = 0.0f;
        }
        for (size_t i = 0; i < kNumAllpass; ++i) {
            apL[i].assign(static_cast<size_t>(kApBase[i] * scale) + 1u, 0.0f);
            apR[i].assign(static_cast<size_t>((kApBase[i] + 17u) * scale) + 1u, 0.0f);
            apIdxL[i] = apIdxR[i] = 0;
        }
        slapL.assign(static_cast<size_t>(0.112f * sampleRate) + 1u, 0.0f);
        slapR.assign(static_cast<size_t>(0.131f * sampleRate) + 1u, 0.0f);
        slapIdxL = slapIdxR = 0;
    }
};

void acousticDspProcess(ma_node* pNode, const float** ppFramesIn, ma_uint32* pFrameCountIn,
                        float** ppFramesOut, ma_uint32* pFrameCountOut) {
    auto* dsp = reinterpret_cast<AcousticDspNode*>(pNode);
    const ma_uint32 frames = *pFrameCountOut;
    const float* in = (ppFramesIn && ppFramesIn[0]) ? ppFramesIn[0] : nullptr;
    float* out = ppFramesOut[0];
    if (pFrameCountIn) {
        *pFrameCountIn = frames;
    }

    const float tWet   = dsp->targetWet.load(std::memory_order_relaxed);
    const float tDecay = dsp->targetDecay.load(std::memory_order_relaxed);
    const float tSlap  = dsp->targetSlap.load(std::memory_order_relaxed);
    const float tAlpha = dsp->targetLpfAlpha.load(std::memory_order_relaxed);
    constexpr float kSmooth = 0.0012f;

    for (ma_uint32 f = 0; f < frames; ++f) {
        dsp->smWet   += (tWet   - dsp->smWet)   * kSmooth;
        dsp->smDecay += (tDecay - dsp->smDecay) * kSmooth;
        dsp->smSlap  += (tSlap  - dsp->smSlap)  * kSmooth;
        dsp->smAlpha += (tAlpha - dsp->smAlpha) * kSmooth;

        const float dryL = in ? in[f * 2 + 0] : 0.0f;
        const float dryR = in ? in[f * 2 + 1] : 0.0f;
        const float monoIn = 0.5f * (dryL + dryR);

        // 4 parallel stereo damped comb filters
        float revL = 0.0f;
        float revR = 0.0f;
        const float fb = clampAudio(dsp->smDecay, 0.15f, 0.88f);
        constexpr float damp = 0.32f;
        for (size_t i = 0; i < kNumCombFilters; ++i) {
            auto& bL = dsp->combL[i];
            auto& bR = dsp->combR[i];
            const size_t iL = dsp->combIdxL[i];
            const size_t iR = dsp->combIdxR[i];
            const float yL = bL[iL];
            const float yR = bR[iR];
            dsp->combDampL[i] = yL * (1.0f - damp) + dsp->combDampL[i] * damp;
            dsp->combDampR[i] = yR * (1.0f - damp) + dsp->combDampR[i] * damp;
            bL[iL] = monoIn * 0.28f + dsp->combDampL[i] * fb;
            bR[iR] = monoIn * 0.28f + dsp->combDampR[i] * fb;
            dsp->combIdxL[i] = (iL + 1u < bL.size()) ? (iL + 1u) : 0u;
            dsp->combIdxR[i] = (iR + 1u < bR.size()) ? (iR + 1u) : 0u;
            revL += yL;
            revR += yR;
        }

        // 2 cascaded allpass diffusers
        for (size_t i = 0; i < kNumAllpass; ++i) {
            auto& aL = dsp->apL[i];
            auto& aR = dsp->apR[i];
            const size_t iL = dsp->apIdxL[i];
            const size_t iR = dsp->apIdxR[i];
            const float bufL = aL[iL];
            const float bufR = aR[iR];
            const float outL = -revL + bufL;
            const float outR = -revR + bufR;
            aL[iL] = revL + bufL * 0.5f;
            aR[iR] = revR + bufR * 0.5f;
            dsp->apIdxL[i] = (iL + 1u < aL.size()) ? (iL + 1u) : 0u;
            dsp->apIdxR[i] = (iR + 1u < aR.size()) ? (iR + 1u) : 0u;
            revL = outL;
            revR = outR;
        }

        // Downtown skyscraper canyon slapback echo
        const float slL = dsp->slapL[dsp->slapIdxL];
        const float slR = dsp->slapR[dsp->slapIdxR];
        dsp->slapL[dsp->slapIdxL] = dryR * 0.45f + slL * 0.22f;
        dsp->slapR[dsp->slapIdxR] = dryL * 0.45f + slR * 0.22f;
        dsp->slapIdxL = (dsp->slapIdxL + 1u < dsp->slapL.size()) ? (dsp->slapIdxL + 1u) : 0u;
        dsp->slapIdxR = (dsp->slapIdxR + 1u < dsp->slapR.size()) ? (dsp->slapIdxR + 1u) : 0u;

        float mixL = dryL + revL * dsp->smWet + slL * dsp->smSlap;
        float mixR = dryR + revR * dsp->smWet + slR * dsp->smSlap;

        // Smooth 2-pole underwater low-pass filter (bypassed when smAlpha >= 0.995)
        if (dsp->smAlpha < 0.995f) {
            const float a = clampAudio(dsp->smAlpha, 0.03f, 1.0f);
            dsp->lp1L += (mixL - dsp->lp1L) * a;
            dsp->lp2L += (dsp->lp1L - dsp->lp2L) * a;
            dsp->lp1R += (mixR - dsp->lp1R) * a;
            dsp->lp2R += (dsp->lp1R - dsp->lp2R) * a;
            mixL = dsp->lp2L;
            mixR = dsp->lp2R;
        } else {
            dsp->lp1L = dsp->lp2L = mixL;
            dsp->lp1R = dsp->lp2R = mixR;
        }

        out[f * 2 + 0] = softLimit(mixL);
        out[f * 2 + 1] = softLimit(mixR);
    }
}

ma_node_vtable g_acousticDspVtable = {
    acousticDspProcess,
    nullptr,
    1, // 1 stereo input bus
    1, // 1 stereo output bus
    MA_NODE_FLAG_ALLOW_NULL_INPUT
};

// ============================================================================
// Preloaded In-Memory PCM Sample & Bank Structures
// ============================================================================
struct SampleAsset {
    std::vector<float> pcm;
    ma_uint32 channels   = 1;
    ma_uint32 sampleRate = 48000;
    ma_uint64 frameCount = 0;
};

struct SoundBank {
    std::vector<std::unique_ptr<SampleAsset>> variations;
    int lastPlayedIdx = -1;
};

struct LoopingVoice {
    bool initialized = false;
    ma_audio_buffer buf{};
    ma_sound sound{};
    float currentVol = 0.0f;
    float currentPitch = 1.0f;
};

struct OneShotVoice {
    bool initialized = false;
    uint64_t stamp = 0;
    ma_audio_buffer buf{};
    ma_sound sound{};
};

std::filesystem::path findAudioDirectory() {
    namespace fs = std::filesystem;
    const std::vector<fs::path> candidates = {
        fs::path("assets/audio"),
        fs::path("../../../assets/audio"),
        fs::path("../../assets/audio"),
        fs::path("../assets/audio")
    };
    for (const auto& c : candidates) {
        if (fs::exists(c / "audio.cfg")) return c;
    }
    char exePath[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) > 0) {
        fs::path base = fs::path(exePath).parent_path();
        for (int up = 0; up < 5; ++up) {
            if (fs::exists(base / "assets/audio/audio.cfg")) {
                return base / "assets/audio";
            }
            if (!base.has_parent_path()) break;
            base = base.parent_path();
        }
    }
    return fs::path("assets/audio");
}

} // namespace

// ============================================================================
// AudioEngine::Impl
// ============================================================================
struct AudioEngine::Impl {
    bool initialized = false;
    ma_engine engine{};
    ma_sound_group sfxGroup{};
    ma_sound_group outdoorAmbGroup{};
    ma_sound_group indoorAmbGroup{};
    ma_lpf_node outdoorLpf{};
    bool outdoorLpfInit = false;
    AcousticDspNode acousticDsp{};
    bool acousticDspInit = false;

    uint32_t sampleRate = 48000;
    uint32_t rng = 0x7A4C9135u;
    uint64_t voiceStamp = 0;
    AcousticZone currentZone = AcousticZone::OpenOutdoor;
    float lastOutdoorCutoff = 20000.0f;

    std::unordered_map<std::string, SoundBank> banks;
    uint32_t totalLoadedSamples = 0;

    // Continuous looping voices (engines, sirens, screech, bees, 8 biome/weather beds)
    LoopingVoice loopV8Idle;
    LoopingVoice loopV8High;
    LoopingVoice loopBoat;
    LoopingVoice loopTank;
    LoopingVoice loopJet;
    LoopingVoice loopHeli;
    LoopingVoice loopSiren;
    LoopingVoice loopScreech;
    LoopingVoice loopBees;

    LoopingVoice loopAmbDowntown;
    LoopingVoice loopAmbForest;
    LoopingVoice loopAmbOcean;
    LoopingVoice loopAmbRain;
    LoopingVoice loopAmbCasino;
    LoopingVoice loopAmbAmusement;
    LoopingVoice loopAmbGraveyard;
    LoopingVoice loopAmbCave;

    float screechHoldTimer = 0.0f;
    float screechTargetVol = 0.0f;
    AmbientMixState currentAmbMix{};

    // Pre-allocated pool of one-shot 3D/2D voices
    std::array<OneShotVoice, kMaxOneShotVoices> oneShots{};

    std::unique_ptr<SampleAsset> decodeWavToMemory(const std::filesystem::path& filePath) {
        ma_decoder_config decCfg = ma_decoder_config_init(ma_format_f32, 0, sampleRate);
        ma_decoder dec{};
        if (ma_decoder_init_file(filePath.string().c_str(), &decCfg, &dec) != MA_SUCCESS) {
            return nullptr;
        }
        auto asset = std::make_unique<SampleAsset>();
        asset->channels   = dec.outputChannels;
        asset->sampleRate = dec.outputSampleRate;

        constexpr ma_uint64 kChunkFrames = 4096;
        std::vector<float> chunk(static_cast<size_t>(kChunkFrames * asset->channels));
        while (true) {
            ma_uint64 framesRead = 0;
            ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), kChunkFrames, &framesRead);
            if (framesRead > 0) {
                asset->pcm.insert(asset->pcm.end(), chunk.begin(),
                                  chunk.begin() + static_cast<size_t>(framesRead * asset->channels));
                asset->frameCount += framesRead;
            }
            if (r != MA_SUCCESS || framesRead < kChunkFrames) {
                break;
            }
        }
        ma_decoder_uninit(&dec);
        if (asset->frameCount == 0) {
            return nullptr;
        }
        return asset;
    }

    void loadAllBanks() {
        const auto audioDir = findAudioDirectory();
        const auto cfgPath  = audioDir / "audio.cfg";
        std::ifstream ifs(cfgPath);
        if (!ifs.is_open()) {
            return;
        }
        std::string line;
        while (std::getline(ifs, line)) {
            const auto hash = line.find('#');
            if (hash != std::string::npos) line = line.substr(0, hash);
            line = trimStr(line);
            if (line.empty()) continue;
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string bankName = trimStr(line.substr(0, eq));
            const std::string fileList = trimStr(line.substr(eq + 1));
            if (bankName.empty() || fileList.empty()) continue;

            SoundBank& bank = banks[bankName];
            std::stringstream ss(fileList);
            std::string item;
            while (std::getline(ss, item, ',')) {
                const std::string fn = trimStr(item);
                if (fn.empty()) continue;
                auto sample = decodeWavToMemory(audioDir / fn);
                if (sample) {
                    bank.variations.push_back(std::move(sample));
                    ++totalLoadedSamples;
                }
            }
        }
    }

    bool initLoopVoice(LoopingVoice& lv, const char* bankName, ma_sound_group* group, bool spatial) {
        auto it = banks.find(bankName);
        if (it == banks.end() || it->second.variations.empty()) {
            return false;
        }
        const SampleAsset& asset = *it->second.variations[0];
        ma_audio_buffer_config bcfg = ma_audio_buffer_config_init(
            ma_format_f32, asset.channels, asset.frameCount, asset.pcm.data(), nullptr);
        bcfg.sampleRate = asset.sampleRate;
        if (ma_audio_buffer_init(&bcfg, &lv.buf) != MA_SUCCESS) {
            return false;
        }
        ma_uint32 flags = spatial ? 0u : MA_SOUND_FLAG_NO_SPATIALIZATION;
        if (ma_sound_init_from_data_source(&engine, &lv.buf, flags, group, &lv.sound) != MA_SUCCESS) {
            ma_audio_buffer_uninit(&lv.buf);
            return false;
        }
        ma_sound_set_looping(&lv.sound, MA_TRUE);
        ma_sound_set_volume(&lv.sound, 0.0f);
        if (spatial) {
            ma_sound_set_min_distance(&lv.sound, 4.5f);
            ma_sound_set_max_distance(&lv.sound, 160.0f);
            ma_sound_set_rolloff(&lv.sound, 1.15f);
            ma_sound_set_doppler_factor(&lv.sound, 1.0f);
        }
        ma_sound_start(&lv.sound);
        lv.initialized = true;
        return true;
    }

    void uninitLoopVoice(LoopingVoice& lv) {
        if (!lv.initialized) return;
        ma_sound_uninit(&lv.sound);
        ma_audio_buffer_uninit(&lv.buf);
        lv.initialized = false;
    }

    void setLoopVolumePitch(LoopingVoice& lv, float targetVol, float targetPitch, float smooth = 0.22f) {
        if (!lv.initialized) return;
        lv.currentVol   += (clampAudio(targetVol, 0.0f, 1.5f) - lv.currentVol) * smooth;
        lv.currentPitch += (clampAudio(targetPitch, 0.35f, 2.25f) - lv.currentPitch) * smooth;
        ma_sound_set_volume(&lv.sound, lv.currentVol);
        ma_sound_set_pitch(&lv.sound, lv.currentPitch);
    }

    void playBankOneShot(const char* bankName, float volume, float pitchCenter, float pitchJitter,
                         const Vec3& pos, bool spatial, float minDist = 4.0f, float maxDist = 140.0f,
                         bool routeToIndoorClean = false) {
        if (!initialized) return;
        auto it = banks.find(bankName);
        if (it == banks.end() || it->second.variations.empty()) return;

        SoundBank& bank = it->second;
        int chosenIdx = 0;
        if (bank.variations.size() > 1) {
            chosenIdx = static_cast<int>(rand01(rng) * static_cast<float>(bank.variations.size())) %
                        static_cast<int>(bank.variations.size());
            if (chosenIdx == bank.lastPlayedIdx) {
                chosenIdx = (chosenIdx + 1) % static_cast<int>(bank.variations.size());
            }
        }
        bank.lastPlayedIdx = chosenIdx;
        const SampleAsset& asset = *bank.variations[static_cast<size_t>(chosenIdx)];

        // Pick a finished slot, or steal the oldest playing voice
        size_t slot = 0;
        uint64_t oldestStamp = UINT64_MAX;
        for (size_t i = 0; i < kMaxOneShotVoices; ++i) {
            if (!oneShots[i].initialized || !ma_sound_is_playing(&oneShots[i].sound)) {
                slot = i;
                break;
            }
            if (oneShots[i].stamp < oldestStamp) {
                oldestStamp = oneShots[i].stamp;
                slot = i;
            }
        }

        OneShotVoice& v = oneShots[slot];
        if (v.initialized) {
            ma_sound_uninit(&v.sound);
            ma_audio_buffer_uninit(&v.buf);
            v.initialized = false;
        }

        ma_audio_buffer_config bcfg = ma_audio_buffer_config_init(
            ma_format_f32, asset.channels, asset.frameCount, asset.pcm.data(), nullptr);
        bcfg.sampleRate = asset.sampleRate;
        if (ma_audio_buffer_init(&bcfg, &v.buf) != MA_SUCCESS) {
            return;
        }

        ma_uint32 flags = spatial ? 0u : MA_SOUND_FLAG_NO_SPATIALIZATION;
        ma_sound_group* grp = routeToIndoorClean ? &indoorAmbGroup : &sfxGroup;
        if (ma_sound_init_from_data_source(&engine, &v.buf, flags, grp, &v.sound) != MA_SUCCESS) {
            ma_audio_buffer_uninit(&v.buf);
            return;
        }

        const float gainJit = 1.0f + (rand01(rng) - 0.5f) * 0.12f;
        const float pitJit  = 1.0f + (rand01(rng) - 0.5f) * 2.0f * pitchJitter;
        ma_sound_set_volume(&v.sound, clampAudio(volume * gainJit, 0.01f, 1.8f));
        ma_sound_set_pitch(&v.sound, clampAudio(pitchCenter * pitJit, 0.45f, 2.0f));

        if (spatial) {
            ma_sound_set_position(&v.sound, pos.x, pos.y, pos.z);
            ma_sound_set_min_distance(&v.sound, minDist);
            ma_sound_set_max_distance(&v.sound, maxDist);
            ma_sound_set_rolloff(&v.sound, 1.05f);
            ma_sound_set_doppler_factor(&v.sound, 0.65f);
        }

        ma_sound_start(&v.sound);
        v.stamp = ++voiceStamp;
        v.initialized = true;
    }

    void updateOutdoorFilterForZone(AcousticZone zone) {
        if (!outdoorLpfInit) return;
        float targetCutoff = 20000.0f;
        float outdoorGain  = 1.0f;
        switch (zone) {
            case AcousticZone::OpenOutdoor:
                targetCutoff = 20000.0f; outdoorGain = 1.00f;
                acousticDsp.targetWet.store(0.06f, std::memory_order_relaxed);
                acousticDsp.targetDecay.store(0.36f, std::memory_order_relaxed);
                acousticDsp.targetSlap.store(0.00f, std::memory_order_relaxed);
                acousticDsp.targetLpfAlpha.store(1.00f, std::memory_order_relaxed);
                break;
            case AcousticZone::DowntownCanyon:
                targetCutoff = 20000.0f; outdoorGain = 1.00f;
                acousticDsp.targetWet.store(0.14f, std::memory_order_relaxed);
                acousticDsp.targetDecay.store(0.54f, std::memory_order_relaxed);
                acousticDsp.targetSlap.store(0.18f, std::memory_order_relaxed);
                acousticDsp.targetLpfAlpha.store(1.00f, std::memory_order_relaxed);
                break;
            case AcousticZone::IndoorRoom:
                targetCutoff = 760.0f; outdoorGain = 0.42f;
                acousticDsp.targetWet.store(0.24f, std::memory_order_relaxed);
                acousticDsp.targetDecay.store(0.58f, std::memory_order_relaxed);
                acousticDsp.targetSlap.store(0.04f, std::memory_order_relaxed);
                acousticDsp.targetLpfAlpha.store(1.00f, std::memory_order_relaxed);
                break;
            case AcousticZone::SeaCave:
                targetCutoff = 520.0f; outdoorGain = 0.34f;
                acousticDsp.targetWet.store(0.46f, std::memory_order_relaxed);
                acousticDsp.targetDecay.store(0.80f, std::memory_order_relaxed);
                acousticDsp.targetSlap.store(0.22f, std::memory_order_relaxed);
                acousticDsp.targetLpfAlpha.store(1.00f, std::memory_order_relaxed);
                break;
            case AcousticZone::Underground:
                targetCutoff = 320.0f; outdoorGain = 0.16f;
                acousticDsp.targetWet.store(0.34f, std::memory_order_relaxed);
                acousticDsp.targetDecay.store(0.70f, std::memory_order_relaxed);
                acousticDsp.targetSlap.store(0.12f, std::memory_order_relaxed);
                acousticDsp.targetLpfAlpha.store(1.00f, std::memory_order_relaxed);
                break;
            case AcousticZone::Underwater:
                targetCutoff = 360.0f; outdoorGain = 0.38f;
                acousticDsp.targetWet.store(0.32f, std::memory_order_relaxed);
                acousticDsp.targetDecay.store(0.68f, std::memory_order_relaxed);
                acousticDsp.targetSlap.store(0.00f, std::memory_order_relaxed);
                acousticDsp.targetLpfAlpha.store(0.075f, std::memory_order_relaxed);
                break;
        }
        ma_sound_group_set_volume(&outdoorAmbGroup, outdoorGain);
        if (std::abs(targetCutoff - lastOutdoorCutoff) > 25.0f) {
            ma_lpf_config lcfg = ma_lpf_config_init(ma_format_f32, 2, sampleRate, targetCutoff, 2);
            ma_lpf_node_reinit(&lcfg, &outdoorLpf);
            lastOutdoorCutoff = targetCutoff;
        }
    }
};

// ============================================================================
// Public AudioEngine Implementation
// ============================================================================
AudioEngine::AudioEngine() : m_impl(new Impl()) {}

AudioEngine::~AudioEngine() {
    shutdown();
    delete m_impl;
    m_impl = nullptr;
}

bool AudioEngine::init() {
    if (!m_impl) return false;
    if (m_impl->initialized) return true;

    ma_engine_config ecfg = ma_engine_config_init();
    ecfg.channels = 2;
    ecfg.listenerCount = 1;
    if (ma_engine_init(&ecfg, &m_impl->engine) != MA_SUCCESS) {
        return false;
    }

    m_impl->sampleRate = ma_engine_get_sample_rate(&m_impl->engine);
    ma_node_graph* graph = ma_engine_get_node_graph(&m_impl->engine);
    ma_node* endpoint    = ma_engine_get_endpoint(&m_impl->engine);

    // 1. Custom stereo Reverb + Slapback + Underwater LPF DSP node -> Engine Endpoint
    m_impl->acousticDsp.allocate(m_impl->sampleRate);
    const ma_uint32 ch2 = 2;
    ma_node_config ncfg = ma_node_config_init();
    ncfg.vtable          = &g_acousticDspVtable;
    ncfg.pInputChannels  = &ch2;
    ncfg.pOutputChannels = &ch2;
    if (ma_node_init(graph, &ncfg, nullptr, &m_impl->acousticDsp.base) == MA_SUCCESS) {
        ma_node_attach_output_bus(&m_impl->acousticDsp.base, 0, endpoint, 0);
        m_impl->acousticDspInit = true;
    }

    // 2. Outdoor Ambience Occlusion LPF node -> Engine Endpoint
    ma_lpf_node_config lcfg = ma_lpf_node_config_init(2, m_impl->sampleRate, 20000.0, 2);
    if (ma_lpf_node_init(graph, &lcfg, nullptr, &m_impl->outdoorLpf) == MA_SUCCESS) {
        ma_node_attach_output_bus(&m_impl->outdoorLpf, 0, endpoint, 0);
        m_impl->outdoorLpfInit = true;
    }

    // 3. Sound Groups (SFX -> Acoustic DSP, Outdoor Ambience -> Occlusion LPF, Indoor Ambience -> Endpoint)
    ma_sound_group_init(&m_impl->engine, 0, nullptr, &m_impl->sfxGroup);
    if (m_impl->acousticDspInit) {
        ma_node_attach_output_bus(&m_impl->sfxGroup, 0, &m_impl->acousticDsp.base, 0);
    }
    ma_sound_group_init(&m_impl->engine, 0, nullptr, &m_impl->outdoorAmbGroup);
    if (m_impl->outdoorLpfInit) {
        ma_node_attach_output_bus(&m_impl->outdoorAmbGroup, 0, &m_impl->outdoorLpf, 0);
    }
    ma_sound_group_init(&m_impl->engine, 0, nullptr, &m_impl->indoorAmbGroup);

    // 4. Load all AI-generated WAV sample banks into RAM
    m_impl->loadAllBanks();

    // 5. Start seamless continuous looping beds (volume 0 until driven by GameWorld)
    m_impl->initLoopVoice(m_impl->loopV8Idle,       "engine_v8_idle", &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopV8High,       "engine_v8_high", &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopBoat,         "engine_boat",    &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopTank,         "engine_tank",    &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopJet,          "engine_jet",     &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopHeli,         "engine_heli",    &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopSiren,        "siren_police",   &m_impl->sfxGroup, true);
    m_impl->initLoopVoice(m_impl->loopScreech,      "tire_screech",   &m_impl->sfxGroup, false);
    m_impl->initLoopVoice(m_impl->loopBees,         "amb_bees",       &m_impl->sfxGroup, true);

    m_impl->initLoopVoice(m_impl->loopAmbDowntown,  "amb_downtown",   &m_impl->outdoorAmbGroup, false);
    m_impl->initLoopVoice(m_impl->loopAmbForest,    "amb_forest",     &m_impl->outdoorAmbGroup, false);
    m_impl->initLoopVoice(m_impl->loopAmbOcean,     "amb_ocean",      &m_impl->outdoorAmbGroup, false);
    m_impl->initLoopVoice(m_impl->loopAmbRain,      "amb_rain",       &m_impl->outdoorAmbGroup, false);
    m_impl->initLoopVoice(m_impl->loopAmbAmusement, "amb_amusement",  &m_impl->outdoorAmbGroup, false);
    m_impl->initLoopVoice(m_impl->loopAmbGraveyard, "amb_graveyard",  &m_impl->outdoorAmbGroup, false);
    m_impl->initLoopVoice(m_impl->loopAmbCasino,    "amb_casino",     &m_impl->indoorAmbGroup,  false);
    m_impl->initLoopVoice(m_impl->loopAmbCave,      "amb_cave",       &m_impl->indoorAmbGroup,  false);

    ma_engine_set_volume(&m_impl->engine, 0.88f);
    m_impl->initialized = true;
    return true;
}

void AudioEngine::shutdown() {
    if (!m_impl || !m_impl->initialized) return;

    for (auto& v : m_impl->oneShots) {
        if (v.initialized) {
            ma_sound_uninit(&v.sound);
            ma_audio_buffer_uninit(&v.buf);
            v.initialized = false;
        }
    }

    m_impl->uninitLoopVoice(m_impl->loopV8Idle);
    m_impl->uninitLoopVoice(m_impl->loopV8High);
    m_impl->uninitLoopVoice(m_impl->loopBoat);
    m_impl->uninitLoopVoice(m_impl->loopTank);
    m_impl->uninitLoopVoice(m_impl->loopJet);
    m_impl->uninitLoopVoice(m_impl->loopHeli);
    m_impl->uninitLoopVoice(m_impl->loopSiren);
    m_impl->uninitLoopVoice(m_impl->loopScreech);
    m_impl->uninitLoopVoice(m_impl->loopBees);
    m_impl->uninitLoopVoice(m_impl->loopAmbDowntown);
    m_impl->uninitLoopVoice(m_impl->loopAmbForest);
    m_impl->uninitLoopVoice(m_impl->loopAmbOcean);
    m_impl->uninitLoopVoice(m_impl->loopAmbRain);
    m_impl->uninitLoopVoice(m_impl->loopAmbCasino);
    m_impl->uninitLoopVoice(m_impl->loopAmbAmusement);
    m_impl->uninitLoopVoice(m_impl->loopAmbGraveyard);
    m_impl->uninitLoopVoice(m_impl->loopAmbCave);

    ma_sound_group_uninit(&m_impl->sfxGroup);
    ma_sound_group_uninit(&m_impl->outdoorAmbGroup);
    ma_sound_group_uninit(&m_impl->indoorAmbGroup);

    if (m_impl->outdoorLpfInit) {
        ma_lpf_node_uninit(&m_impl->outdoorLpf, nullptr);
        m_impl->outdoorLpfInit = false;
    }
    if (m_impl->acousticDspInit) {
        ma_node_uninit(&m_impl->acousticDsp.base, nullptr);
        m_impl->acousticDspInit = false;
    }

    ma_engine_uninit(&m_impl->engine);
    m_impl->banks.clear();
    m_impl->totalLoadedSamples = 0;
    m_impl->initialized = false;
}

uint32_t AudioEngine::loadedBankCount() const {
    return m_impl ? static_cast<uint32_t>(m_impl->banks.size()) : 0u;
}

uint32_t AudioEngine::loadedSampleCount() const {
    return m_impl ? m_impl->totalLoadedSamples : 0u;
}

void AudioEngine::updateListener(const Vec3& pos, const Vec3& forward, const Vec3& up,
                                 const Vec3& velocity, AcousticZone zone) {
    if (!m_impl || !m_impl->initialized) return;

    ma_engine_listener_set_position(&m_impl->engine, 0, pos.x, pos.y, pos.z);
    ma_engine_listener_set_direction(&m_impl->engine, 0, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&m_impl->engine, 0, up.x, up.y, up.z);
    ma_engine_listener_set_velocity(&m_impl->engine, 0, velocity.x, velocity.y, velocity.z);

    if (zone != m_impl->currentZone) {
        m_impl->currentZone = zone;
        m_impl->updateOutdoorFilterForZone(zone);
    }

    // Decay transient tire screech smoothly
    if (m_impl->screechHoldTimer > 0.0f) {
        m_impl->screechHoldTimer -= 0.016f;
    } else {
        m_impl->screechTargetVol = 0.0f;
    }
    m_impl->setLoopVolumePitch(m_impl->loopScreech, m_impl->screechTargetVol,
                               0.92f + m_impl->screechTargetVol * 0.28f, 0.25f);
}

void AudioEngine::setAmbientMix(const AmbientMixState& mix) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->currentAmbMix = mix;
    m_impl->setLoopVolumePitch(m_impl->loopAmbDowntown,  mix.downtown  * 0.34f, 1.0f, 0.08f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbForest,    mix.forest    * 0.42f, 1.0f, 0.08f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbOcean,     mix.ocean     * 0.48f, 1.0f, 0.08f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbRain,      mix.rain      * 0.56f, 1.0f, 0.08f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbCasino,    mix.casino    * 0.46f, 1.0f, 0.10f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbAmusement, mix.amusement * 0.40f, 1.0f, 0.08f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbGraveyard, mix.graveyard * 0.42f, 1.0f, 0.08f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbCave,      mix.cave      * 0.52f, 1.0f, 0.10f);
}

void AudioEngine::setEngineState(bool active, float rpmNorm, bool isBoat, float speedNorm, int engineMode) {
    if (!m_impl || !m_impl->initialized) return;
    const float rpm = clampAudio(rpmNorm, 0.0f, 1.3f);
    const float spd = clampAudio(speedNorm, 0.0f, 1.4f);
    const int mode  = isBoat ? 1 : engineMode;

    float vIdle = 0.0f, vHigh = 0.0f, vBoat = 0.0f, vTank = 0.0f, vJet = 0.0f, vHeli = 0.0f;
    if (active) {
        if (mode == 0) {
            // Smooth multi-RPM V8 crossfade: idle rumble -> aggressive high-RPM exotic roar!
            const float highBlend = clampAudio((rpm - 0.24f) / 0.65f, 0.0f, 1.0f);
            vIdle = (1.0f - highBlend * 0.68f) * 0.46f;
            vHigh = highBlend * (0.36f + spd * 0.24f);
        } else if (mode == 1) {
            vBoat = 0.34f + rpm * 0.32f;
        } else if (mode == 2) {
            vTank = 0.42f + rpm * 0.34f;
        } else if (mode == 3) {
            vJet  = 0.34f + rpm * 0.42f;
        } else if (mode == 4) {
            vHeli = 0.44f + rpm * 0.30f;
        }
    }

    m_impl->setLoopVolumePitch(m_impl->loopV8Idle, vIdle, 0.80f + rpm * 0.55f, 0.16f);
    m_impl->setLoopVolumePitch(m_impl->loopV8High, vHigh, 0.72f + rpm * 0.68f, 0.16f);
    m_impl->setLoopVolumePitch(m_impl->loopBoat,   vBoat, 0.78f + rpm * 0.65f, 0.16f);
    m_impl->setLoopVolumePitch(m_impl->loopTank,   vTank, 0.76f + rpm * 0.48f, 0.14f);
    m_impl->setLoopVolumePitch(m_impl->loopJet,    vJet,  0.75f + rpm * 0.72f, 0.14f);
    m_impl->setLoopVolumePitch(m_impl->loopHeli,   vHeli, 0.86f + rpm * 0.26f, 0.14f);
}

void AudioEngine::setSirenState(bool active, float proximity01, const Vec3& sourcePos,
                                const Vec3& sourceVel, bool hasPos) {
    if (!m_impl || !m_impl->initialized || !m_impl->loopSiren.initialized) return;
    if (hasPos) {
        ma_sound_set_spatialization_enabled(&m_impl->loopSiren.sound, MA_TRUE);
        ma_sound_set_position(&m_impl->loopSiren.sound, sourcePos.x, sourcePos.y, sourcePos.z);
        ma_sound_set_velocity(&m_impl->loopSiren.sound, sourceVel.x, sourceVel.y, sourceVel.z);
        m_impl->setLoopVolumePitch(m_impl->loopSiren, active ? 0.68f : 0.0f, 1.0f, 0.15f);
    } else {
        ma_sound_set_spatialization_enabled(&m_impl->loopSiren.sound, MA_FALSE);
        m_impl->setLoopVolumePitch(m_impl->loopSiren, active ? clampAudio(proximity01, 0.0f, 1.0f) * 0.48f : 0.0f, 1.0f, 0.15f);
    }
}

void AudioEngine::setOceanState(float proximity01) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->currentAmbMix.ocean = clampAudio(proximity01, 0.0f, 1.0f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbOcean, m_impl->currentAmbMix.ocean * 0.48f, 1.0f, 0.08f);
}

void AudioEngine::setWeatherState(float rainIntensity01) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->currentAmbMix.rain = clampAudio(rainIntensity01, 0.0f, 1.0f);
    m_impl->setLoopVolumePitch(m_impl->loopAmbRain, m_impl->currentAmbMix.rain * 0.56f, 1.0f, 0.08f);
}

void AudioEngine::setBeeBuzzState(float intensity01, const Vec3& sourcePos, bool hasPos) {
    if (!m_impl || !m_impl->initialized || !m_impl->loopBees.initialized) return;
    if (hasPos) {
        ma_sound_set_spatialization_enabled(&m_impl->loopBees.sound, MA_TRUE);
        ma_sound_set_position(&m_impl->loopBees.sound, sourcePos.x, sourcePos.y, sourcePos.z);
        m_impl->setLoopVolumePitch(m_impl->loopBees, (intensity01 > 0.02f) ? 0.62f : 0.0f, 1.0f, 0.18f);
    } else {
        ma_sound_set_spatialization_enabled(&m_impl->loopBees.sound, MA_FALSE);
        m_impl->setLoopVolumePitch(m_impl->loopBees, clampAudio(intensity01, 0.0f, 1.0f) * 0.48f, 1.0f, 0.18f);
    }
}

void AudioEngine::playGunshot(int weaponType, const Vec3& pos, bool spatial) {
    if (!m_impl || !m_impl->initialized) return;
    const char* bank = "wpn_rifle";
    float vol = 0.92f;
    float maxD = 160.0f;
    switch (weaponType) {
        case 0: bank = "wpn_pistol";  vol = 0.85f; maxD = 120.0f; break;
        case 1: bank = "wpn_rifle";   vol = 0.92f; maxD = 155.0f; break;
        case 2: bank = "wpn_shotgun"; vol = 1.05f; maxD = 165.0f; break;
        case 3: bank = "wpn_rocket";  vol = 1.08f; maxD = 200.0f; break;
        case 4: bank = "wpn_tank";    vol = 1.20f; maxD = 260.0f; break;
        case 5: bank = "wpn_missile"; vol = 1.05f; maxD = 220.0f; break;
        case 6: bank = "wpn_bomb";    vol = 0.85f; maxD = 200.0f; break;
        case 7: bank = "wpn_laser";   vol = 0.88f; maxD = 135.0f; break;
        default: break;
    }
    m_impl->playBankOneShot(bank, vol, 1.0f, 0.06f, pos, spatial, 8.0f, maxD);
}

void AudioEngine::playImpact(float intensity, const Vec3& pos, bool spatial) {
    if (!m_impl || !m_impl->initialized) return;
    const float vol = clampAudio(intensity, 0.15f, 1.4f) * 0.82f;
    m_impl->playBankOneShot("sfx_impact", vol, 1.0f, 0.09f, pos, spatial, 5.0f, 95.0f);
}

void AudioEngine::playWoodSmash(float intensity, const Vec3& pos, bool spatial) {
    if (!m_impl || !m_impl->initialized) return;
    const float vol = clampAudio(intensity, 0.20f, 1.4f) * 0.85f;
    m_impl->playBankOneShot("sfx_wood_smash", vol, 1.0f, 0.10f, pos, spatial, 5.0f, 85.0f);
}

void AudioEngine::playExplosion(const Vec3& pos, bool spatial) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_explosion", 1.25f, 1.0f, 0.08f, pos, spatial, 18.0f, 320.0f);
}

void AudioEngine::playBuildingCollapse(const Vec3& pos, bool spatial) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_collapse", 1.22f, 1.0f, 0.05f, pos, spatial, 22.0f, 340.0f);
}

void AudioEngine::playTireScreech(float intensity) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->screechTargetVol = clampAudio(intensity, 0.0f, 1.0f) * 0.42f;
    m_impl->screechHoldTimer = 0.14f;
}

void AudioEngine::playThunder(float intensity) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_thunder", clampAudio(intensity, 0.3f, 1.3f) * 0.90f, 1.0f, 0.08f, {}, false);
}

void AudioEngine::playSlidingDoor(bool opening, const Vec3& pos, bool spatial) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot(opening ? "sfx_door_open" : "sfx_door_close",
                            opening ? 0.58f : 0.48f, 1.0f, 0.04f, pos, spatial, 3.0f, 36.0f);
}

void AudioEngine::playFootstep(SurfaceAudioType surface, const Vec3& pos, bool sprinting) {
    if (!m_impl || !m_impl->initialized) return;
    const char* bank = "step_asphalt";
    switch (surface) {
        case SurfaceAudioType::Asphalt: bank = "step_asphalt"; break;
        case SurfaceAudioType::Grass:   bank = "step_grass";   break;
        case SurfaceAudioType::Sand:    bank = "step_sand";    break;
        case SurfaceAudioType::Marble:  bank = "step_marble";  break;
        case SurfaceAudioType::Water:   bank = "step_water";   break;
    }
    const float vol = sprinting ? 0.44f : 0.28f;
    const float pit = sprinting ? 1.07f : 0.98f;
    m_impl->playBankOneShot(bank, vol, pit, 0.10f, pos, true, 2.5f, 26.0f);
}

void AudioEngine::playSplash(const Vec3& pos, float intensity) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_splash", clampAudio(intensity, 0.2f, 1.3f) * 0.72f, 1.0f, 0.09f, pos, true, 4.0f, 55.0f);
}

void AudioEngine::playCarHorn(const Vec3& pos, float intensity) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_car_horn", clampAudio(intensity, 0.2f, 1.2f) * 0.72f, 1.0f, 0.07f, pos, true, 6.0f, 85.0f);
}

void AudioEngine::playCarDoor(const Vec3& pos) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_car_door", 0.72f, 1.0f, 0.05f, pos, true, 3.0f, 32.0f);
}

void AudioEngine::playElevatorDing(const Vec3& pos) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_elevator", 0.78f, 1.0f, 0.02f, pos, true, 4.0f, 40.0f, true);
}

void AudioEngine::playCasinoWin(const Vec3& pos) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_casino_win", 0.82f, 1.0f, 0.04f, pos, true, 4.0f, 38.0f, true);
}

void AudioEngine::playFireball(const Vec3& pos) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("sfx_fireball", 1.10f, 1.0f, 0.07f, pos, true, 12.0f, 220.0f);
}

void AudioEngine::playAnimalCall(int speciesIdx, const Vec3& pos, float intensity) {
    if (!m_impl || !m_impl->initialized) return;
    const char* bank = "ani_lion";
    float minD = 7.0f, maxD = 120.0f;
    switch (speciesIdx) {
        case 0:  bank = "ani_lion";      minD = 10.0f; maxD = 150.0f; break;
        case 1:  bank = "ani_bear";      minD = 8.0f;  maxD = 120.0f; break;
        case 2:  bank = "ani_elephant";  minD = 12.0f; maxD = 165.0f; break;
        case 3:  bank = "ani_dog";       minD = 5.0f;  maxD = 70.0f;  break;
        case 4:  bank = "ani_cat";       minD = 3.5f;  maxD = 42.0f;  break;
        case 5:  bank = "ani_gull";      minD = 10.0f; maxD = 130.0f; break;
        case 6:  bank = "ani_pigeon";    minD = 3.5f;  maxD = 40.0f;  break;
        case 7:  bank = "ani_bat";       minD = 5.0f;  maxD = 65.0f;  break;
        case 8:  bank = "ani_trex";      minD = 18.0f; maxD = 240.0f; break;
        case 9:  bank = "ani_dino_call"; minD = 14.0f; maxD = 200.0f; break;
        case 10: bank = "ani_dragon";    minD = 20.0f; maxD = 260.0f; break;
        default: return;
    }
    m_impl->playBankOneShot(bank, clampAudio(intensity, 0.15f, 1.3f) * 0.78f, 1.0f, 0.08f, pos, true, minD, maxD);
}

void AudioEngine::playPedScream(const Vec3& pos, float intensity) {
    if (!m_impl || !m_impl->initialized) return;
    m_impl->playBankOneShot("ped_scream", clampAudio(intensity, 0.2f, 1.2f) * 0.68f, 1.0f, 0.12f, pos, true, 5.0f, 75.0f);
}

} // namespace gtip
