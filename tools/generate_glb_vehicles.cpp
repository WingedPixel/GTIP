// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
//
// Native C++20 Physically Based glTF 2.0 (.glb) Vehicle Fleet Generator for GTIP.
// Generates 12 high-resolution, bicubic spline-sculpted, multi-material .glb vehicle assets
// with embedded 1024x1024 4-map PBR PNG textures (BaseColor, ORM [AO/Roughness/Metallic],
// and Sobel Tangent-Space Normal Map) directly into assets/vehicles/.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

struct Vec2 { float x = 0, y = 0; };
struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
};

inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline Vec3 lerp3(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
inline float dot3(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross3(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 normalize3(const Vec3& v) {
    float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return (l > 1e-7f) ? (v * (1.0f / l)) : Vec3{0.0f, 1.0f, 0.0f};
}
inline float smoothstepf(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float hash2(int x, int y) {
    uint32_t h = uint32_t(x * 374761393) ^ uint32_t(y * 668265263) ^ 0x9E3779B9u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0xFFFFu) / 65535.0f;
}

// ============================================================================
// 1. Windows WIC PNG Encoder (RGBA8 -> lossless PNG byte buffer)
// ============================================================================
bool encodePngWIC(const uint8_t* rgba, uint32_t w, uint32_t h, std::vector<uint8_t>& outPng) {
    outPng.clear();
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IStream* memStream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(nullptr, TRUE, &memStream);
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromIStream(memStream);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(w, h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppRGBA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&fmt);

    // Convert RGBA -> BGRA if WIC requests BGRA (standard PNG encoder supports RGBA or BGRA)
    std::vector<uint8_t> tmp;
    const uint8_t* srcPtr = rgba;
    if (SUCCEEDED(hr) && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)) {
        tmp.resize(size_t(w) * h * 4u);
        for (size_t i = 0; i < tmp.size(); i += 4) {
            tmp[i + 0] = rgba[i + 2];
            tmp[i + 1] = rgba[i + 1];
            tmp[i + 2] = rgba[i + 0];
            tmp[i + 3] = rgba[i + 3];
        }
        srcPtr = tmp.data();
    }
    if (SUCCEEDED(hr)) hr = frame->WritePixels(h, w * 4u, w * h * 4u, const_cast<BYTE*>(srcPtr));
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();

    if (SUCCEEDED(hr) && memStream) {
        HGLOBAL hMem = nullptr;
        if (SUCCEEDED(GetHGlobalFromStream(memStream, &hMem)) && hMem) {
            STATSTG st{};
            if (SUCCEEDED(memStream->Stat(&st, STATFLAG_NONAME))) {
                size_t sz = static_cast<size_t>(st.cbSize.QuadPart);
                void* pData = GlobalLock(hMem);
                if (pData && sz > 0) {
                    outPng.resize(sz);
                    std::memcpy(outPng.data(), pData, sz);
                    GlobalUnlock(hMem);
                }
            }
        }
    }

    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (memStream) memStream->Release();
    if (factory) factory->Release();
    return !outPng.empty();
}

// ============================================================================
// 2. 1024x1024 Full 4-Map Automotive PBR Texture Atlas Synthesizer
//    Q0 [0..0.5, 0..0.5]: Paint / Custom Vehicle Livery
//    Q1 [0.5..1, 0..0.5]: Tinted Glass (top) & Brushed Chrome/Alloy (bottom)
//    Q2 [0..0.5, 0.5..1]: Carbon Fiber (TL), Honeycomb Grille (TR), Tire Tread/Sidewall (B)
//    Q3 [0.5..1, 0.5..1]: Headlights (TL), Taillights (TR), Caliper/BrakeRotor/Lightbar (B)
// ============================================================================
enum class LiveryKind {
    MetallicPaint = 0, // Neutral bright pearl-metallic white (tinted dynamically per car in GTIP!)
    PoliceInterceptor, // Black & white LAPD/GTIP interceptor + gold badge beltline stripe
    EmsAmbulance,      // Pearl white + crimson rescue stripes & medical red '+' cross
    CommercialTruck,   // Ribbed brushed-aluminum corrugated freight panel + safety striping
    LuxurySpeedboat,   // Pearl-white hull + rich planked marine teak deck!
    HarborPatrolBoat   // Deep navy-blue & white coast-guard/police rescue hull stripe
};

struct PbrTextureSet {
    static constexpr uint32_t W = 1024;
    static constexpr uint32_t H = 1024;
    std::vector<uint8_t> albedo; // RGBA8 sRGB
    std::vector<uint8_t> orm;    // RGBA8 linear: R=AO, G=Roughness, B=Metallic, A=255
    std::vector<uint8_t> normal; // RGBA8 tangent-space normal
};

PbrTextureSet synthesizeVehiclePbrAtlas(LiveryKind livery) {
    PbrTextureSet out;
    const uint32_t W = PbrTextureSet::W;
    const uint32_t H = PbrTextureSet::H;
    out.albedo.resize(size_t(W) * H * 4u, 255u);
    out.orm.resize(size_t(W) * H * 4u, 255u);
    out.normal.resize(size_t(W) * H * 4u, 255u);

    std::vector<float> heightMap(size_t(W) * H, 0.5f);

    auto setPx = [&](uint32_t x, uint32_t y, Vec3 srgb, float ao, float rough, float metal, float hVal) {
        size_t i = (size_t(y) * W + x) * 4u;
        out.albedo[i + 0] = static_cast<uint8_t>(clampf(srgb.x * 255.0f, 0.0f, 255.0f));
        out.albedo[i + 1] = static_cast<uint8_t>(clampf(srgb.y * 255.0f, 0.0f, 255.0f));
        out.albedo[i + 2] = static_cast<uint8_t>(clampf(srgb.z * 255.0f, 0.0f, 255.0f));
        out.albedo[i + 3] = 255u;

        out.orm[i + 0] = static_cast<uint8_t>(clampf(ao * 255.0f, 0.0f, 255.0f));
        out.orm[i + 1] = static_cast<uint8_t>(clampf(rough * 255.0f, 10.0f, 255.0f));
        out.orm[i + 2] = static_cast<uint8_t>(clampf(metal * 255.0f, 0.0f, 255.0f));
        out.orm[i + 3] = 255u;

        heightMap[size_t(y) * W + x] = hVal;
    };

    for (uint32_t y = 0; y < H; ++y) {
        const float v = (float(y) + 0.5f) / float(H);
        for (uint32_t x = 0; x < W; ++x) {
            const float u = (float(x) + 0.5f) / float(W);

            if (u < 0.5f && v < 0.5f) {
                // ---- QUADRANT 0: Vehicle Body Paint / Livery + Crisp Panel Seam Grooves ----
                const float lu = u * 2.0f; // 0..1 along vehicle length / side
                const float lv = v * 2.0f; // 0..1 bottom -> top
                const float flake = (hash2(int(x), int(y)) - 0.5f) * 0.018f;

                Vec3 col{0.96f + flake, 0.96f + flake, 0.97f + flake};
                float ao = 0.98f;
                float rough = 0.16f + std::abs(flake) * 0.4f;
                float metal = 0.42f;
                float hVal = 0.55f;

                // Subtle stamped automotive door/hood/trunk panel seam lines!
                auto panelGroove = [](float coord, float pos, float halfW) {
                    float d = std::abs(coord - pos);
                    return 1.0f - smoothstepf(halfW * 0.35f, halfW, d);
                };
                float seam = std::max({
                    panelGroove(lu, 0.24f, 0.0055f),
                    panelGroove(lu, 0.54f, 0.0055f),
                    panelGroove(lu, 0.78f, 0.0055f),
                    panelGroove(lv, 0.22f, 0.0050f) * smoothstepf(0.18f, 0.24f, lu) * (1.0f - smoothstepf(0.76f, 0.82f, lu))
                });
                // Horizontal sculpted character bodyline crease at beltline
                float beltCrease = std::exp(-std::pow((lv - 0.62f) / 0.025f, 2.0f)) * 0.18f;

                if (livery == LiveryKind::PoliceInterceptor) {
                    // Authentic Black-and-White Police Interceptor: glossy black nose/rear, bright white center doors & roof + gold stripe!
                    bool whiteDoors = (lu > 0.26f && lu < 0.74f && lv > 0.18f);
                    bool whiteRoof  = (lv > 0.82f);
                    if (whiteDoors || whiteRoof) {
                        col = {0.95f, 0.96f, 0.98f};
                        metal = 0.22f;
                        rough = 0.15f;
                    } else {
                        col = {0.06f, 0.07f, 0.09f};
                        metal = 0.35f;
                        rough = 0.14f;
                    }
                    // Gold & cobalt-blue interceptor beltline stripe + door star emblem
                    if (std::abs(lv - 0.48f) < 0.032f && lu > 0.10f && lu < 0.90f) {
                        col = (std::abs(lv - 0.48f) < 0.015f) ? Vec3{0.96f, 0.78f, 0.20f} : Vec3{0.10f, 0.36f, 0.88f};
                        metal = 0.48f;
                    }
                    float badgeD = std::hypot((lu - 0.48f) * 1.4f, (lv - 0.60f) * 1.4f);
                    if (badgeD < 0.075f) {
                        col = (badgeD < 0.052f) ? Vec3{0.96f, 0.78f, 0.22f} : Vec3{0.10f, 0.24f, 0.52f};
                        metal = 0.65f;
                        hVal += 0.08f;
                    }
                } else if (livery == LiveryKind::EmsAmbulance) {
                    col = {0.96f, 0.97f, 0.98f};
                    metal = 0.18f;
                    rough = 0.16f;
                    // Bold crimson reflective EMS waist stripe + bright amber safety chevrons + red medical '+' cross!
                    if (std::abs(lv - 0.36f) < 0.075f) {
                        col = (std::abs(lv - 0.36f) < 0.055f) ? Vec3{0.88f, 0.10f, 0.12f} : Vec3{0.98f, 0.78f, 0.14f};
                        rough = 0.18f;
                    }
                    float cx = std::abs(lu - 0.50f);
                    float cy = std::abs(lv - 0.68f);
                    if ((cx < 0.042f && cy < 0.135f) || (cx < 0.135f && cy < 0.042f)) {
                        col = {0.90f, 0.10f, 0.12f};
                        hVal += 0.06f;
                    }
                } else if (livery == LiveryKind::CommercialTruck) {
                    // Corrugated brushed aluminum freight siding with horizontal riveted seams!
                    float rib = 0.5f + 0.5f * std::sin(lu * kTwoPi * 26.0f);
                    col = Vec3{0.86f, 0.88f, 0.90f} * lerpf(0.92f, 1.03f, rib);
                    rough = lerpf(0.32f, 0.24f, rib);
                    metal = 0.62f;
                    hVal = 0.45f + rib * 0.24f;
                    // Classic GTIP Logistics teal-blue & amber side livery stripe
                    if (std::abs(lv - 0.48f) < 0.07f) {
                        col = (lv > 0.48f) ? Vec3{0.12f, 0.42f, 0.68f} : Vec3{0.94f, 0.64f, 0.12f};
                        metal = 0.22f;
                    }
                } else if (livery == LiveryKind::LuxurySpeedboat) {
                    if (lv > 0.52f) {
                        // Rich planked marine teak sun-deck with dark caulk lines!
                        float plankU = std::fmod(lu * 18.0f, 1.0f);
                        float caulk = (plankU < 0.08f || plankU > 0.92f) ? 1.0f : 0.0f;
                        float grain = std::sin(lv * 95.0f + std::sin(lu * 12.0f) * 3.0f) * 0.06f;
                        col = (caulk > 0.5f) ? Vec3{0.10f, 0.08f, 0.06f} : Vec3{0.62f + grain, 0.40f + grain * 0.7f, 0.22f + grain * 0.4f};
                        rough = (caulk > 0.5f) ? 0.82f : 0.36f;
                        metal = 0.02f;
                        hVal = (caulk > 0.5f) ? 0.32f : (0.58f + grain * 0.4f);
                        ao = (caulk > 0.5f) ? 0.52f : 0.96f;
                    } else {
                        // Glossy marine gelcoat hull (white upper, tintable sport stripe)
                        col = {0.96f, 0.97f, 0.98f};
                        rough = 0.12f;
                        metal = 0.25f;
                    }
                } else if (livery == LiveryKind::HarborPatrolBoat) {
                    if (lv < 0.45f) {
                        col = {0.09f, 0.20f, 0.40f}; // Deep maritime police navy hull
                        rough = 0.18f; metal = 0.20f;
                    } else {
                        col = {0.94f, 0.96f, 0.98f}; // Crisp white superstructure
                        rough = 0.16f; metal = 0.15f;
                    }
                    // Diagonal high-visibility coast-guard / harbor-patrol rescue racing stripes!
                    float diag = lu + lv * 0.55f;
                    if (std::abs(diag - 0.78f) < 0.048f) {
                        col = {0.96f, 0.34f, 0.10f}; // Rescue orange
                    } else if (std::abs(diag - 0.87f) < 0.024f) {
                        col = {0.14f, 0.56f, 0.96f}; // Police cyan-blue
                    }
                }

                // Apply panel seam AO + depth across paint
                ao *= lerpf(1.0f, 0.38f, seam);
                hVal = hVal - seam * 0.28f + beltCrease;
                setPx(x, y, col, ao, rough, metal, hVal);

            } else if (u >= 0.5f && v < 0.5f) {
                // ---- QUADRANT 1: Tinted Glass (top half) & Brushed Chrome / Forged Alloy (bottom half) ----
                const float lu = (u - 0.5f) * 2.0f;
                const float lv = v * 2.0f;
                if (lv < 0.5f) {
                    // Deep reflective tinted automotive glass with ceramic frit black dot border!
                    float edge = std::min({lu, 1.0f - lu, lv * 2.0f, 1.0f - lv * 2.0f});
                    float frit = 1.0f - smoothstepf(0.03f, 0.09f, edge);
                    Vec3 glassCol = lerp3({0.07f, 0.10f, 0.14f}, {0.02f, 0.02f, 0.03f}, frit);
                    setPx(x, y, glassCol, 0.96f, lerpf(0.05f, 0.28f, frit), 0.10f, 0.54f);
                } else {
                    // Brushed mirror chrome & CNC-machined forged aluminum alloy!
                    float brush = (hash2(int(x / 4), int(y)) - 0.5f) * 0.05f;
                    Vec3 metalCol{0.84f + brush, 0.86f + brush, 0.90f + brush};
                    setPx(x, y, metalCol, 0.95f, 0.14f + std::abs(brush) * 0.8f, 0.95f, 0.55f + brush * 0.35f);
                }

            } else if (u < 0.5f && v >= 0.5f) {
                // ---- QUADRANT 2: Carbon Fiber (TL), Honeycomb Grille (TR), Sculpted Tire Tread/Sidewall (B) ----
                const float lu = u * 2.0f;
                const float lv = (v - 0.5f) * 2.0f;
                if (lv < 0.5f && lu < 0.5f) {
                    // 2x2 Twill Carbon Fiber Weave (true 3D micro-normal + anisotropic sheen!)
                    int gx = int(lu * 96.0f);
                    int gy = int(lv * 96.0f);
                    bool diag = (((gx + gy) & 3) < 2);
                    float weave = diag ? 1.0f : 0.0f;
                    Vec3 cf = diag ? Vec3{0.13f, 0.14f, 0.16f} : Vec3{0.06f, 0.065f, 0.075f};
                    setPx(x, y, cf, lerpf(0.74f, 0.96f, weave), lerpf(0.36f, 0.24f, weave), 0.16f, 0.45f + weave * 0.16f);
                } else if (lv < 0.5f && lu >= 0.5f) {
                    // Recessed Automotive Honeycomb Mesh Air-Intake Grille!
                    float hx = (lu - 0.5f) * 44.0f;
                    float hy = lv * 44.0f;
                    float row = std::floor(hy);
                    float fx = std::fmod(hx + 0.5f * std::fmod(row, 2.0f), 1.0f) - 0.5f;
                    float fy = std::fmod(hy, 1.0f) - 0.5f;
                    float dHex = std::max(std::abs(fx), std::abs(fx) * 0.5f + std::abs(fy) * 0.866f);
                    float wall = smoothstepf(0.33f, 0.42f, dHex);
                    Vec3 grCol = lerp3({0.02f, 0.02f, 0.025f}, {0.18f, 0.19f, 0.21f}, wall);
                    setPx(x, y, grCol, lerpf(0.24f, 0.92f, wall), lerpf(0.85f, 0.42f, wall), lerpf(0.05f, 0.42f, wall), 0.22f + wall * 0.52f);
                } else {
                    // High-Detail Radial Tire Rubber: Angled Directional Tread Blocks (left) + Ribbed Sidewall (right)!
                    float tv = (lv - 0.5f) * 2.0f; // 0..1 around circumference
                    if (lu < 0.5f) {
                        // Tread crown: center circumferential rain grooves + chevron tread sipes!
                        float tc = lu * 2.0f; // 0..1 across tire width
                        float rainGroove = std::max(
                            1.0f - smoothstepf(0.02f, 0.05f, std::abs(tc - 0.34f)),
                            1.0f - smoothstepf(0.02f, 0.05f, std::abs(tc - 0.66f))
                        );
                        float chevronPhase = std::fmod(tv * 28.0f + std::abs(tc - 0.5f) * 4.5f, 1.0f);
                        float sipe = 1.0f - smoothstepf(0.06f, 0.16f, std::min(chevronPhase, 1.0f - chevronPhase));
                        float groove = std::max(rainGroove, sipe);
                        float rubberNoise = (hash2(int(x), int(y)) - 0.5f) * 0.03f;
                        Vec3 rub = Vec3{0.075f + rubberNoise, 0.075f + rubberNoise, 0.080f + rubberNoise} * lerpf(1.0f, 0.45f, groove);
                        setPx(x, y, rub, lerpf(0.92f, 0.36f, groove), lerpf(0.80f, 0.94f, groove), 0.02f, 0.68f - groove * 0.42f);
                    } else {
                        // Tire sidewall: subtle concentric reinforcement ribs + raised sidewall lettering bands!
                        float sc = (lu - 0.5f) * 2.0f;
                        float rib = std::exp(-std::pow((sc - 0.50f) / 0.06f, 2.0f)) * 0.18f;
                        float tick = (std::fmod(tv * 40.0f, 1.0f) < 0.45f && std::abs(sc - 0.35f) < 0.08f) ? 0.12f : 0.0f;
                        Vec3 rub{0.085f + tick * 0.08f, 0.085f + tick * 0.08f, 0.090f + tick * 0.08f};
                        setPx(x, y, rub, 0.88f, 0.84f, 0.02f, 0.50f + rib + tick);
                    }
                }

            } else {
                // ---- QUADRANT 3: Multi-Element Headlights (TL), LED Taillights (TR), Brake Rotor (BL), Caliper/Strobe (BR) ----
                const float lu = (u - 0.5f) * 2.0f;
                const float lv = (v - 0.5f) * 2.0f;
                if (lu < 0.5f && lv < 0.5f) {
                    // Projector LED Headlight Optics + Crisp White DRL Light Guide
                    float lx = lu * 2.0f - 0.5f;
                    float ly = lv * 2.0f - 0.5f;
                    float r = std::hypot(lx, ly);
                    float lens = 1.0f - smoothstepf(0.18f, 0.28f, r);
                    float ring = std::exp(-std::pow((r - 0.32f) / 0.045f, 2.0f));
                    Vec3 col = lerp3({0.78f, 0.86f, 0.96f}, {1.00f, 0.98f, 0.92f}, std::max(lens, ring));
                    setPx(x, y, col, 1.0f, 0.06f, 0.65f, 0.52f + ring * 0.25f);
                } else if (lu >= 0.5f && lv < 0.5f) {
                    // Sculpted Crimson LED Taillight Bar Optics
                    float lx = (lu - 0.5f) * 2.0f;
                    float ly = lv * 2.0f;
                    float bar = std::exp(-std::pow((ly - 0.5f) / 0.18f, 2.0f));
                    float rib = 0.5f + 0.5f * std::sin(lx * kTwoPi * 12.0f);
                    Vec3 col = lerp3({0.58f, 0.04f, 0.04f}, {1.00f, 0.14f, 0.08f}, bar * (0.75f + 0.25f * rib));
                    setPx(x, y, col, 0.98f, 0.08f, 0.20f, 0.52f + rib * 0.12f);
                } else if (lu < 0.5f && lv >= 0.5f) {
                    // Ventilated Cross-Drilled Steel Brake Rotor Disc
                    float lx = lu * 2.0f - 0.5f;
                    float ly = (lv - 0.5f) * 2.0f - 0.5f;
                    float r = std::hypot(lx, ly);
                    float ang = std::atan2(ly, lx);
                    float turnGroove = 0.5f + 0.5f * std::sin(r * 180.0f);
                    float hole = (std::sin(ang * 16.0f) > 0.86f && std::sin(r * 42.0f) > 0.72f && r > 0.22f && r < 0.45f) ? 1.0f : 0.0f;
                    Vec3 disc = Vec3{0.68f, 0.70f, 0.73f} * lerpf(0.92f, 1.04f, turnGroove) * lerpf(1.0f, 0.18f, hole);
                    setPx(x, y, disc, lerpf(0.92f, 0.25f, hole), lerpf(0.28f, 0.85f, hole), lerpf(0.90f, 0.15f, hole), 0.55f - hole * 0.35f);
                } else {
                    // Performance Crimson Brake Caliper (left) & Police Red/Blue Emergency Lightbar Lenses (right)
                    float lx = (lu - 0.5f) * 2.0f;
                    float ly = (lv - 0.5f) * 2.0f;
                    if (ly < 0.5f) {
                        Vec3 cal{0.92f, 0.10f, 0.10f};
                        setPx(x, y, cal, 0.95f, 0.22f, 0.45f, 0.56f);
                    } else {
                        Vec3 strobe = (lx < 0.5f) ? Vec3{1.00f, 0.12f, 0.10f} : Vec3{0.10f, 0.42f, 1.00f};
                        float fresnelRib = 0.5f + 0.5f * std::sin(lx * kTwoPi * 16.0f);
                        setPx(x, y, strobe, 1.0f, 0.08f, 0.10f, 0.52f + fresnelRib * 0.16f);
                    }
                }
            }
        }
    }

    // Sobel Height-to-Normal filter across full 1024x1024 atlas (clamped per quadrant edge!)
    auto sampleH = [&](int x, int y) -> float {
        x = std::clamp(x, 0, int(W) - 1);
        y = std::clamp(y, 0, int(H) - 1);
        return heightMap[size_t(y) * W + size_t(x)];
    };
    const float normalStrength = 3.2f;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            float tl = sampleH(int(x) - 1, int(y) - 1);
            float t  = sampleH(int(x),     int(y) - 1);
            float tr = sampleH(int(x) + 1, int(y) - 1);
            float l  = sampleH(int(x) - 1, int(y));
            float r  = sampleH(int(x) + 1, int(y));
            float bl = sampleH(int(x) - 1, int(y) + 1);
            float b  = sampleH(int(x),     int(y) + 1);
            float br = sampleH(int(x) + 1, int(y) + 1);

            float dx = (tr + 2.0f * r + br) - (tl + 2.0f * l + bl);
            float dy = (bl + 2.0f * b + br) - (tl + 2.0f * t + tr);
            Vec3 n = normalize3({-dx * normalStrength, -dy * normalStrength, 1.0f});
            size_t i = (size_t(y) * W + x) * 4u;
            out.normal[i + 0] = static_cast<uint8_t>(clampf((n.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
            out.normal[i + 1] = static_cast<uint8_t>(clampf((n.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
            out.normal[i + 2] = static_cast<uint8_t>(clampf((n.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
            out.normal[i + 3] = 255u;
        }
    }
    return out;
}

// ============================================================================
// 3. Multi-Material glTF 2.0 Primitive Builder & Binary (.glb) Writer
// ============================================================================
struct GltfMatSpec {
    std::string name;
    Vec3 baseColor{1.0f, 1.0f, 1.0f};
    float roughness = 0.25f;
    float metallic = 0.25f;
    float clearcoat = 0.0f;
    Vec3 emissive{0.0f, 0.0f, 0.0f};
    float emissiveStrength = 0.0f;
    bool useTextures = true;
    bool doubleSided = false;
};

struct RawPrim {
    int materialIdx = 0;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> uvs;
    std::vector<uint32_t> indices;

    uint32_t addVert(const Vec3& p, const Vec3& n, const Vec2& uv) {
        uint32_t id = static_cast<uint32_t>(positions.size());
        positions.push_back(p);
        normals.push_back(n);
        uvs.push_back(uv);
        return id;
    }

    void addTri(const Vec3& a, const Vec3& b, const Vec3& c,
                const Vec2& uva, const Vec2& uvb, const Vec2& uvc) {
        Vec3 n = normalize3(cross3(b - a, c - a));
        uint32_t ia = addVert(a, n, uva);
        uint32_t ib = addVert(b, n, uvb);
        uint32_t ic = addVert(c, n, uvc);
        indices.push_back(ia);
        indices.push_back(ib);
        indices.push_back(ic);
    }

    void addQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d,
                 const Vec2& uva, const Vec2& uvb, const Vec2& uvc, const Vec2& uvd) {
        Vec3 n = normalize3(cross3(b - a, c - a));
        uint32_t ia = addVert(a, n, uva);
        uint32_t ib = addVert(b, n, uvb);
        uint32_t ic = addVert(c, n, uvc);
        uint32_t id = addVert(d, n, uvd);
        indices.push_back(ia); indices.push_back(ib); indices.push_back(ic);
        indices.push_back(ia); indices.push_back(ic); indices.push_back(id);
    }

    void addBox(const Vec3& mn, const Vec3& mx, const Vec2& uvMin, const Vec2& uvMax) {
        Vec3 p000{mn.x, mn.y, mn.z}, p100{mx.x, mn.y, mn.z};
        Vec3 p010{mn.x, mx.y, mn.z}, p110{mx.x, mx.y, mn.z};
        Vec3 p001{mn.x, mn.y, mx.z}, p101{mx.x, mn.y, mx.z};
        Vec3 p011{mn.x, mx.y, mx.z}, p111{mx.x, mx.y, mx.z};
        Vec2 u00{uvMin.x, uvMin.y}, u10{uvMax.x, uvMin.y}, u11{uvMax.x, uvMax.y}, u01{uvMin.x, uvMax.y};
        addQuad(p001, p101, p111, p011, u00, u10, u11, u01); // +Z
        addQuad(p100, p000, p010, p110, u00, u10, u11, u01); // -Z
        addQuad(p101, p100, p110, p111, u00, u10, u11, u01); // +X
        addQuad(p000, p001, p011, p010, u00, u10, u11, u01); // -X
        addQuad(p011, p111, p110, p010, u00, u10, u11, u01); // +Y
        addQuad(p000, p100, p101, p001, u00, u10, u11, u01); // -Y
    }

    void addCylinder(const Vec3& a, const Vec3& b, float r0, float r1, int segs,
                     const Vec2& uvMin, const Vec2& uvMax, bool capA = true, bool capB = true) {
        Vec3 axis = b - a;
        float len = std::sqrt(dot3(axis, axis));
        if (len < 1e-6f) return;
        Vec3 dir = axis * (1.0f / len);
        Vec3 ref = (std::abs(dir.y) < 0.9f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
        Vec3 t1 = normalize3(cross3(ref, dir));
        Vec3 t2 = cross3(dir, t1);

        uint32_t base = static_cast<uint32_t>(positions.size());
        for (int i = 0; i <= segs; ++i) {
            float frac = float(i) / float(segs);
            float ang = frac * kTwoPi;
            float ca = std::cos(ang), sa = std::sin(ang);
            Vec3 radial = t1 * ca + t2 * sa;
            Vec3 n = normalize3(radial);
            float u = lerpf(uvMin.x, uvMax.x, frac);
            addVert(a + radial * r0, n, {u, uvMin.y});
            addVert(b + radial * r1, n, {u, uvMax.y});
        }
        for (int i = 0; i < segs; ++i) {
            uint32_t i0 = base + uint32_t(i * 2);
            indices.push_back(i0);     indices.push_back(i0 + 2); indices.push_back(i0 + 3);
            indices.push_back(i0);     indices.push_back(i0 + 3); indices.push_back(i0 + 1);
        }
        Vec2 uvMid{0.5f * (uvMin.x + uvMax.x), 0.5f * (uvMin.y + uvMax.y)};
        if (capA && r0 > 1e-5f) {
            uint32_t cIdx = addVert(a, -dir, uvMid);
            uint32_t rStart = static_cast<uint32_t>(positions.size());
            for (int i = 0; i <= segs; ++i) {
                float ang = float(i) / float(segs) * kTwoPi;
                Vec3 rad = t1 * std::cos(ang) + t2 * std::sin(ang);
                addVert(a + rad * r0, -dir, {lerpf(uvMin.x, uvMax.x, 0.5f + 0.45f * std::cos(ang)),
                                             lerpf(uvMin.y, uvMax.y, 0.5f + 0.45f * std::sin(ang))});
            }
            for (int i = 0; i < segs; ++i) {
                indices.push_back(cIdx); indices.push_back(rStart + uint32_t(i + 1)); indices.push_back(rStart + uint32_t(i));
            }
        }
        if (capB && r1 > 1e-5f) {
            uint32_t cIdx = addVert(b, dir, uvMid);
            uint32_t rStart = static_cast<uint32_t>(positions.size());
            for (int i = 0; i <= segs; ++i) {
                float ang = float(i) / float(segs) * kTwoPi;
                Vec3 rad = t1 * std::cos(ang) + t2 * std::sin(ang);
                addVert(b + rad * r1, dir, {lerpf(uvMin.x, uvMax.x, 0.5f + 0.45f * std::cos(ang)),
                                            lerpf(uvMin.y, uvMax.y, 0.5f + 0.45f * std::sin(ang))});
            }
            for (int i = 0; i < segs; ++i) {
                indices.push_back(cIdx); indices.push_back(rStart + uint32_t(i)); indices.push_back(rStart + uint32_t(i + 1));
            }
        }
    }

    // Smooth indexed grid loft (for sculpted bicubic automotive bodywork!)
    void addSmoothGrid(const std::vector<std::vector<Vec3>>& rings,
                       const std::vector<std::vector<Vec2>>& ringUVs,
                       bool closeLoop, bool flipWinding = false) {
        if (rings.size() < 2) return;
        const size_t nR = rings.size();
        const size_t nP = rings[0].size();
        if (nP < 2) return;

        uint32_t base = static_cast<uint32_t>(positions.size());
        std::vector<Vec3> accN(nR * nP, Vec3{0, 0, 0});
        for (size_t r = 0; r < nR; ++r) {
            for (size_t p = 0; p < nP; ++p) {
                addVert(rings[r][p], {0, 1, 0}, ringUVs[r][p]);
            }
        }

        auto emitQuadIdx = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
            if (flipWinding) {
                std::swap(b, d);
            }
            Vec3 n1 = cross3(positions[base + b] - positions[base + a], positions[base + c] - positions[base + a]);
            Vec3 n2 = cross3(positions[base + c] - positions[base + a], positions[base + d] - positions[base + a]);
            accN[a] = accN[a] + n1 + n2;
            accN[b] = accN[b] + n1;
            accN[c] = accN[c] + n1 + n2;
            accN[d] = accN[d] + n2;
            indices.push_back(base + a); indices.push_back(base + b); indices.push_back(base + c);
            indices.push_back(base + a); indices.push_back(base + c); indices.push_back(base + d);
        };

        const size_t segCount = closeLoop ? nP : (nP - 1);
        for (size_t r = 0; r + 1 < nR; ++r) {
            for (size_t p = 0; p < segCount; ++p) {
                size_t pNext = (p + 1) % nP;
                uint32_t a = uint32_t(r * nP + p);
                uint32_t b = uint32_t(r * nP + pNext);
                uint32_t c = uint32_t((r + 1) * nP + pNext);
                uint32_t d = uint32_t((r + 1) * nP + p);
                emitQuadIdx(a, b, c, d);
            }
        }
        for (size_t i = 0; i < accN.size(); ++i) {
            normals[base + i] = normalize3(accN[i]);
        }
    }
};

// Standard 7 automotive PBR materials per GLB:
//   0: BodyPaint  (clearcoat=0.90 -> fleet-tintable on civilian cars, baked livery on police/ambulance/truck/boats!)
//   1: TintedGlass(clearcoat=0.65, rough=0.05)
//   2: ChromeAlloy(metallic=0.95, rough=0.14)
//   3: CarbonTrim (rough=0.30, metallic=0.16)
//   4: GrilleRubber(rough=0.78, metallic=0.08)
//   5: HeadlightLED(emissive white-cyan, strength=4.2)
//   6: TaillightLED(emissive crimson, strength=3.6)
//   7: LightbarStrobe(emissive blue/red, strength=4.5)
struct GlbModelBuilder {
    std::vector<GltfMatSpec> mats;
    std::vector<RawPrim> prims;

    GlbModelBuilder() {
        mats = {
            {"CarPaint",       {1.0f, 1.0f, 1.0f}, 0.16f, 0.42f, 0.90f, {0,0,0}, 0.0f, true, false},
            {"TintedGlass",    {1.0f, 1.0f, 1.0f}, 0.06f, 0.10f, 0.65f, {0,0,0}, 0.0f, true, false},
            {"BrushedChrome",  {1.0f, 1.0f, 1.0f}, 0.14f, 0.95f, 0.35f, {0,0,0}, 0.0f, true, false},
            {"CarbonTrim",     {1.0f, 1.0f, 1.0f}, 0.32f, 0.16f, 0.25f, {0,0,0}, 0.0f, true, false},
            {"GrilleRubber",   {1.0f, 1.0f, 1.0f}, 0.80f, 0.08f, 0.02f, {0,0,0}, 0.0f, true, false},
            {"HeadlightLED",   {1.0f, 1.0f, 1.0f}, 0.08f, 0.20f, 0.55f, {1.0f, 0.96f, 0.88f}, 3.6f, true, false},
            {"TaillightLED",   {1.0f, 1.0f, 1.0f}, 0.10f, 0.12f, 0.50f, {1.0f, 0.12f, 0.06f}, 3.0f, true, false},
            {"EmergencyStrobe",{1.0f, 1.0f, 1.0f}, 0.08f, 0.12f, 0.60f, {0.95f, 0.45f, 0.95f}, 4.2f, true, false}
        };
        prims.resize(mats.size());
        for (size_t i = 0; i < prims.size(); ++i) prims[i].materialIdx = int(i);
    }

    RawPrim& paint()  { return prims[0]; }
    RawPrim& glass()  { return prims[1]; }
    RawPrim& chrome() { return prims[2]; }
    RawPrim& carbon() { return prims[3]; }
    RawPrim& rubber() { return prims[4]; }
    RawPrim& headL()  { return prims[5]; }
    RawPrim& tailL()  { return prims[6]; }
    RawPrim& strobe() { return prims[7]; }
};

// Write complete glTF 2.0 binary (.glb) with embedded 1024x1024 BaseColor, ORM, and Normal PNGs!
bool writeGlbFile(const std::string& path, const GlbModelBuilder& mb, const PbrTextureSet& tex) {
    std::vector<uint8_t> pngAlbedo, pngOrm, pngNormal;
    if (!encodePngWIC(tex.albedo.data(), PbrTextureSet::W, PbrTextureSet::H, pngAlbedo)) return false;
    if (!encodePngWIC(tex.orm.data(),    PbrTextureSet::W, PbrTextureSet::H, pngOrm))    return false;
    if (!encodePngWIC(tex.normal.data(), PbrTextureSet::W, PbrTextureSet::H, pngNormal)) return false;

    std::vector<uint8_t> bin;
    struct BvDesc { size_t offset, length; int target; };
    struct AccDesc { int bv; uint32_t compType, count; std::string type; bool hasMinMax; Vec3 mn, mx; };
    std::vector<BvDesc> bvs;
    std::vector<AccDesc> accs;

    auto appendBytes = [&](const void* data, size_t len, int target) -> int {
        while (bin.size() % 4u != 0u) bin.push_back(0u);
        size_t off = bin.size();
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
        bin.insert(bin.end(), p, p + len);
        int id = static_cast<int>(bvs.size());
        bvs.push_back({off, len, target});
        return id;
    };

    int imgBvAlbedo = appendBytes(pngAlbedo.data(), pngAlbedo.size(), 0);
    int imgBvOrm    = appendBytes(pngOrm.data(),    pngOrm.size(),    0);
    int imgBvNormal = appendBytes(pngNormal.data(), pngNormal.size(), 0);

    struct PrimJsonInfo { int posAcc, nrmAcc, uvAcc, idxAcc, matIdx; };
    std::vector<PrimJsonInfo> primInfos;

    for (const auto& pr : mb.prims) {
        if (pr.positions.empty() || pr.indices.empty()) continue;
        Vec3 mn{ 1e9f,  1e9f,  1e9f};
        Vec3 mx{-1e9f, -1e9f, -1e9f};
        for (const auto& p : pr.positions) {
            mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
            mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
        }
        int bvPos = appendBytes(pr.positions.data(), pr.positions.size() * sizeof(Vec3), 34962);
        int bvNrm = appendBytes(pr.normals.data(),   pr.normals.size()   * sizeof(Vec3), 34962);
        int bvUv  = appendBytes(pr.uvs.data(),       pr.uvs.size()       * sizeof(Vec2), 34962);
        int bvIdx = appendBytes(pr.indices.data(),   pr.indices.size()   * sizeof(uint32_t), 34963);

        int aPos = static_cast<int>(accs.size()); accs.push_back({bvPos, 5126, uint32_t(pr.positions.size()), "VEC3", true, mn, mx});
        int aNrm = static_cast<int>(accs.size()); accs.push_back({bvNrm, 5126, uint32_t(pr.normals.size()),   "VEC3", false, {}, {}});
        int aUv  = static_cast<int>(accs.size()); accs.push_back({bvUv,  5126, uint32_t(pr.uvs.size()),       "VEC2", false, {}, {}});
        int aIdx = static_cast<int>(accs.size()); accs.push_back({bvIdx, 5125, uint32_t(pr.indices.size()),   "SCALAR", false, {}, {}});
        primInfos.push_back({aPos, aNrm, aUv, aIdx, pr.materialIdx});
    }
    while (bin.size() % 4u != 0u) bin.push_back(0u);

    std::ostringstream j;
    j << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"GTIP Physically-Based Vehicle Generator\"},"
      << "\"extensionsUsed\":[\"KHR_materials_clearcoat\",\"KHR_materials_emissive_strength\"],"
      << "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0,\"name\":\"VehicleRoot\"}],"
      << "\"buffers\":[{\"byteLength\":" << bin.size() << "}],\"bufferViews\":[";
    for (size_t i = 0; i < bvs.size(); ++i) {
        if (i) j << ",";
        j << "{\"buffer\":0,\"byteOffset\":" << bvs[i].offset << ",\"byteLength\":" << bvs[i].length;
        if (bvs[i].target != 0) j << ",\"target\":" << bvs[i].target;
        j << "}";
    }
    j << "],\"images\":["
      << "{\"bufferView\":" << imgBvAlbedo << ",\"mimeType\":\"image/png\"},"
      << "{\"bufferView\":" << imgBvOrm    << ",\"mimeType\":\"image/png\"},"
      << "{\"bufferView\":" << imgBvNormal << ",\"mimeType\":\"image/png\"}],"
      << "\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":10497,\"wrapT\":10497}],"
      << "\"textures\":[{\"sampler\":0,\"source\":0},{\"sampler\":0,\"source\":1},{\"sampler\":0,\"source\":2}],"
      << "\"materials\":[";
    for (size_t i = 0; i < mb.mats.size(); ++i) {
        const auto& m = mb.mats[i];
        if (i) j << ",";
        j << "{\"name\":\"" << m.name << "\",\"pbrMetallicRoughness\":{"
          << "\"baseColorFactor\":[" << m.baseColor.x << "," << m.baseColor.y << "," << m.baseColor.z << ",1],"
          << "\"metallicFactor\":" << m.metallic << ",\"roughnessFactor\":" << m.roughness;
        if (m.useTextures) {
            j << ",\"baseColorTexture\":{\"index\":0},\"metallicRoughnessTexture\":{\"index\":1}";
        }
        j << "}";
        if (m.useTextures) {
            j << ",\"normalTexture\":{\"index\":2,\"scale\":1.0},\"occlusionTexture\":{\"index\":1,\"strength\":1.0}";
        }
        if (m.emissiveStrength > 0.01f) {
            j << ",\"emissiveFactor\":[" << m.emissive.x << "," << m.emissive.y << "," << m.emissive.z << "]";
        }
        if (m.doubleSided) j << ",\"doubleSided\":true";
        if (m.clearcoat > 0.01f || m.emissiveStrength > 0.01f) {
            j << ",\"extensions\":{";
            bool comma = false;
            if (m.clearcoat > 0.01f) {
                j << "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":" << m.clearcoat << ",\"clearcoatRoughnessFactor\":0.08}";
                comma = true;
            }
            if (m.emissiveStrength > 0.01f) {
                if (comma) j << ",";
                j << "\"KHR_materials_emissive_strength\":{\"emissiveStrength\":" << m.emissiveStrength << "}";
            }
            j << "}";
        }
        j << "}";
    }
    j << "],\"accessors\":[";
    for (size_t i = 0; i < accs.size(); ++i) {
        const auto& a = accs[i];
        if (i) j << ",";
        j << "{\"bufferView\":" << a.bv << ",\"componentType\":" << a.compType
          << ",\"count\":" << a.count << ",\"type\":\"" << a.type << "\"";
        if (a.hasMinMax) {
            j << ",\"min\":[" << a.mn.x << "," << a.mn.y << "," << a.mn.z << "]"
              << ",\"max\":[" << a.mx.x << "," << a.mx.y << "," << a.mx.z << "]";
        }
        j << "}";
    }
    j << "],\"meshes\":[{\"name\":\"VehicleMesh\",\"primitives\":[";
    for (size_t i = 0; i < primInfos.size(); ++i) {
        const auto& p = primInfos[i];
        if (i) j << ",";
        j << "{\"attributes\":{\"POSITION\":" << p.posAcc << ",\"NORMAL\":" << p.nrmAcc
          << ",\"TEXCOORD_0\":" << p.uvAcc << "},\"indices\":" << p.idxAcc << ",\"material\":" << p.matIdx << "}";
    }
    j << "]}]}";

    std::string jsonStr = j.str();
    while (jsonStr.size() % 4u != 0u) jsonStr.push_back(' ');

    const uint32_t totalLen = 12u + 8u + uint32_t(jsonStr.size()) + 8u + uint32_t(bin.size());
    std::ofstream out(path, std::ios::binary);
    if (!out.is_open()) return false;
    auto writeU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    writeU32(0x46546C67u); // "glTF"
    writeU32(2u);
    writeU32(totalLen);
    writeU32(uint32_t(jsonStr.size()));
    writeU32(0x4E4F534Au); // "JSON"
    out.write(jsonStr.data(), std::streamsize(jsonStr.size()));
    writeU32(uint32_t(bin.size()));
    writeU32(0x004E4942u); // "BIN\0"
    out.write(reinterpret_cast<const char*>(bin.data()), std::streamsize(bin.size()));
    return out.good();
}

// ============================================================================
// 4. Parametric Automotive Sculpting Engine (Catmull-Rom Curved Bodywork!)
// ============================================================================
struct BodyStation {
    float z;       // Longitudinal position (+Z = front nose, -Z = rear tail)
    float yBot;    // Lower sill height
    float yBelt;   // Beltline / shoulder crease height
    float yTop;    // Hood / roof / deck crown height
    float wBot;    // Lower half-width
    float wBelt;   // Widest shoulder half-width
    float wTop;    // Crown / roof half-width (tumblehome!)
    float archLift;// Sculpted circular wheel-arch eyebrow flare height
};

inline float catmullRom(float p0, float p1, float p2, float p3, float t) {
    float t2 = t * t, t3 = t2 * t;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * t +
                   (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
}

struct CarDesign {
    float halfLen;
    float frontWheelZ, rearWheelZ;
    float wheelR, wheelTrackX;
    float cabZ0, cabZ1, cabYBot, cabYTop, cabWBot, cabWTop;
    float hoodCrown;
    bool hasRearWing = false;
    bool hasHoodScoop = false;
    bool hasRoofRails = false;
    bool hasPoliceBar = false;
    bool hasPushBar = false;
    bool isPickup = false;
    bool isBoxTruck = false;
    bool isAmbulance = false;
    bool quadExhaust = false;
    std::vector<BodyStation> stations;
};

// Build a smooth bicubic Catmull-Rom sculpted automotive shell with true wheel-arch cutouts,
// recessed dark wheel-well liners, tinted curved greenhouse, cabin interior, lights, mirrors & exhausts!
void buildSculptedCar(GlbModelBuilder& mb, const CarDesign& cd) {
    // 1. Subdivide longitudinal stations via Catmull-Rom spline for silky-smooth organic car curves!
    std::vector<BodyStation> dense;
    const size_t nCtrl = cd.stations.size();
    for (size_t i = 0; i + 1 < nCtrl; ++i) {
        const auto& s0 = cd.stations[i > 0 ? i - 1 : 0];
        const auto& s1 = cd.stations[i];
        const auto& s2 = cd.stations[i + 1];
        const auto& s3 = cd.stations[std::min(nCtrl - 1, i + 2)];
        const int sub = 4;
        for (int k = 0; k < sub; ++k) {
            float t = float(k) / float(sub);
            BodyStation st{};
            st.z     = lerpf(s1.z, s2.z, t);
            st.yBot  = catmullRom(s0.yBot,  s1.yBot,  s2.yBot,  s3.yBot,  t);
            st.yBelt = catmullRom(s0.yBelt, s1.yBelt, s2.yBelt, s3.yBelt, t);
            st.yTop  = catmullRom(s0.yTop,  s1.yTop,  s2.yTop,  s3.yTop,  t);
            st.wBot  = std::max(0.15f, catmullRom(s0.wBot,  s1.wBot,  s2.wBot,  s3.wBot,  t));
            st.wBelt = std::max(0.18f, catmullRom(s0.wBelt, s1.wBelt, s2.wBelt, s3.wBelt, t));
            st.wTop  = std::max(0.12f, catmullRom(s0.wTop,  s1.wTop,  s2.wTop,  s3.wTop,  t));
            // Compute exact circular wheel-arch cutout over front & rear axles!
            float archR = cd.wheelR + 0.085f;
            float lift = 0.0f;
            for (float wz : {cd.frontWheelZ, cd.rearWheelZ}) {
                float dz = std::abs(st.z - wz);
                if (dz < archR) {
                    float hArc = std::sqrt(std::max(0.0f, archR * archR - dz * dz));
                    float targetY = cd.wheelR + hArc * 0.88f;
                    lift = std::max(lift, std::max(0.0f, targetY - st.yBot));
                }
            }
            st.archLift = lift;
            dense.push_back(st);
        }
    }
    dense.push_back(cd.stations.back());

    // 2. Sculpt 16-point rounded cross-section per station (bottom-center -> right sill -> flared shoulder -> roof crown -> left sill -> bottom-center)
    const float zMin = cd.stations.front().z;
    const float zMax = cd.stations.back().z;
    std::vector<std::vector<Vec3>> rings;
    std::vector<std::vector<Vec2>> ringUVs;
    rings.reserve(dense.size());
    ringUVs.reserve(dense.size());

    for (const auto& st : dense) {
        const float uLen = clampf((st.z - zMin) / std::max(zMax - zMin, 0.01f), 0.0f, 1.0f);
        const float uTex = 0.02f + uLen * 0.46f; // Quadrant 0 [0..0.5, 0..0.5]
        const float ySill = st.yBot + st.archLift;
        const float flare = (st.archLift > 0.02f) ? (0.045f * smoothstepf(0.0f, 0.25f, st.archLift)) : 0.0f;
        const float yMidLow  = lerpf(ySill, st.yBelt, 0.42f);
        const float yMidHigh = lerpf(st.yBelt, st.yTop, 0.55f);
        const float wMidLow  = std::max(st.wBot, st.wBelt) + flare;
        const float wMidHigh = lerpf(st.wBelt + flare * 0.6f, st.wTop, 0.42f);
        const float crown    = st.yTop + cd.hoodCrown * (1.0f - std::abs(uLen - 0.5f) * 0.4f);

        std::vector<Vec3> ring = {
            { 0.0f,            st.yBot,  st.z},
            { st.wBot * 0.72f, st.yBot,  st.z},
            { st.wBot + flare, ySill,    st.z},
            { wMidLow,         yMidLow,  st.z},
            { st.wBelt + flare*0.8f, st.yBelt, st.z},
            { wMidHigh,        yMidHigh, st.z},
            { st.wTop,         st.yTop,  st.z},
            { 0.0f,            crown,    st.z},
            {-st.wTop,         st.yTop,  st.z},
            {-wMidHigh,        yMidHigh, st.z},
            {-st.wBelt - flare*0.8f, st.yBelt, st.z},
            {-wMidLow,         yMidLow,  st.z},
            {-st.wBot - flare, ySill,    st.z},
            {-st.wBot * 0.72f, st.yBot,  st.z}
        };
        std::vector<Vec2> uvs;
        uvs.reserve(ring.size());
        for (size_t k = 0; k < ring.size(); ++k) {
            float vNorm = clampf((ring[k].y - 0.15f) / 1.45f, 0.0f, 1.0f);
            uvs.push_back({uTex, 0.02f + vNorm * 0.46f});
        }
        rings.push_back(std::move(ring));
        ringUVs.push_back(std::move(uvs));
    }
    mb.paint().addSmoothGrid(rings, ringUVs, true, false);

    // Cap front nose & rear tail cleanly with outward-facing fanned polygons
    auto capEnd = [&](const std::vector<Vec3>& ring, bool front) {
        Vec3 c{0, 0, 0};
        for (const auto& p : ring) c = c + p;
        c = c * (1.0f / float(ring.size()));
        c.z += front ? 0.05f : -0.05f;
        Vec2 uvC{front ? 0.46f : 0.04f, 0.22f};
        for (size_t i = 0; i < ring.size(); ++i) {
            size_t j = (i + 1) % ring.size();
            if (front) mb.paint().addTri(c, ring[i], ring[j], uvC, {uvC.x, 0.25f}, {uvC.x, 0.20f});
            else       mb.paint().addTri(c, ring[j], ring[i], uvC, {uvC.x, 0.25f}, {uvC.x, 0.20f});
        }
    };
    capEnd(rings.front(), false);
    capEnd(rings.back(),  true);

    // 3. Recessed Matte-Black Inner Wheel-Well Liners (inside all 4 wheel arches!)
    const Vec2 uvRub0{0.02f, 0.76f}, uvRub1{0.22f, 0.96f};
    const Vec2 uvCarb0{0.02f, 0.52f}, uvCarb1{0.22f, 0.72f};
    const Vec2 uvGrille0{0.26f, 0.52f}, uvGrille1{0.48f, 0.72f};
    const Vec2 uvGlass0{0.53f, 0.03f}, uvGlass1{0.97f, 0.22f};
    const Vec2 uvChrome0{0.53f, 0.27f}, uvChrome1{0.97f, 0.47f};
    const Vec2 uvHead0{0.52f, 0.52f}, uvHead1{0.73f, 0.73f};
    const Vec2 uvTail0{0.77f, 0.52f}, uvTail1{0.98f, 0.73f};

    for (float sx : {-1.0f, 1.0f}) {
        for (float wz : {cd.frontWheelZ, cd.rearWheelZ}) {
            float xIn = sx * (cd.wheelTrackX - 0.26f);
            float xOut = sx * (cd.wheelTrackX - 0.14f);
            mb.rubber().addBox(
                {std::min(xIn, xOut), cd.wheelR - 0.10f, wz - cd.wheelR - 0.04f},
                {std::max(xIn, xOut), cd.wheelR + cd.wheelR + 0.07f, wz + cd.wheelR + 0.04f},
                uvRub0, uvRub1
            );
        }
    }

    // 4. Sculpted Curved Tinted Greenhouse Cabin + A/B/C Pillars + Visible Dark Interior!
    if (!cd.isBoxTruck) {
        const float z0 = cd.cabZ0, z1 = cd.cabZ1;
        const float y0 = cd.cabYBot, y1 = cd.cabYTop;
        const float wb = cd.cabWBot, wt = cd.cabWTop;
        const float rZ0 = lerpf(z0, z1, 0.16f);
        const float rZ1 = lerpf(z0, z1, 0.74f);
        const float yRoofCrown = y1 + 0.045f;

        // Sloped wraparound tinted glass greenhouse (inset slightly so body pillars frame it!)
        Vec3 flB{ wb - 0.03f, y0, z1}, frB{-wb + 0.03f, y0, z1};
        Vec3 flT{ wt - 0.02f, y1, rZ1}, frT{-wt + 0.02f, y1, rZ1};
        Vec3 rlB{ wb - 0.03f, y0, z0}, rrB{-wb + 0.03f, y0, z0};
        Vec3 rlT{ wt - 0.02f, y1, rZ0}, rrT{-wt + 0.02f, y1, rZ0};

        // Windshield, rear glass, left/right side windows
        mb.glass().addQuad(frB, flB, flT, frT, uvGlass0, {uvGlass1.x, uvGlass0.y}, uvGlass1, {uvGlass0.x, uvGlass1.y});
        mb.glass().addQuad(rlB, rrB, rrT, rlT, uvGlass0, {uvGlass1.x, uvGlass0.y}, uvGlass1, {uvGlass0.x, uvGlass1.y});
        mb.glass().addQuad(flB, rlB, rlT, flT, uvGlass0, {uvGlass1.x, uvGlass0.y}, uvGlass1, {uvGlass0.x, uvGlass1.y});
        mb.glass().addQuad(rrB, frB, frT, rrT, uvGlass0, {uvGlass1.x, uvGlass0.y}, uvGlass1, {uvGlass0.x, uvGlass1.y});

        // Sculpted domed roof panel (paint material!) + painted A/B/C window pillars!
        Vec3 rMidF{0.0f, yRoofCrown, rZ1 + 0.03f};
        Vec3 rMidR{0.0f, yRoofCrown, rZ0 - 0.03f};
        Vec2 uvRoof0{0.18f, 0.40f}, uvRoof1{0.36f, 0.48f};
        mb.paint().addQuad(frT, rMidF, rMidR, rrT, uvRoof0, {uvRoof1.x, uvRoof0.y}, uvRoof1, {uvRoof0.x, uvRoof1.y});
        mb.paint().addQuad(rMidF, flT, rlT, rMidR, uvRoof0, {uvRoof1.x, uvRoof0.y}, uvRoof1, {uvRoof0.x, uvRoof1.y});
        for (float sx : {-1.0f, 1.0f}) {
            // A-pillar, B-pillar & C-pillar framing the windows
            mb.paint().addCylinder({sx * (wb - 0.01f), y0 - 0.02f, z1 - 0.02f}, {sx * (wt - 0.01f), y1 + 0.01f, rZ1}, 0.042f, 0.036f, 6, {0.22f, 0.36f}, {0.28f, 0.44f});
            mb.carbon().addCylinder({sx * (wb - 0.02f), y0, lerpf(z0, z1, 0.48f)}, {sx * (wt - 0.01f), y1, lerpf(rZ0, rZ1, 0.48f)}, 0.036f, 0.032f, 6, uvCarb0, uvCarb1);
            mb.paint().addCylinder({sx * (wb - 0.01f), y0 - 0.02f, z0 + 0.02f}, {sx * (wt - 0.01f), y1 + 0.01f, rZ0}, 0.055f, 0.045f, 6, {0.14f, 0.36f}, {0.20f, 0.44f});
        }
    }

    // 5. Recessed Front Honeycomb Intake Grille, Carbon Splitter / Bumper, LED Projector Headlights & Taillights!
    const float noseZ = zMax;
    const float tailZ = zMin;
    const auto& sFront = cd.stations.back();
    const auto& sRear  = cd.stations.front();

    // Recessed honeycomb front grille + chrome surround
    const float grW = sFront.wBelt * 0.52f;
    const float grY0 = sFront.yBot + 0.08f;
    const float grY1 = lerpf(sFront.yBot, sFront.yBelt, 0.72f);
    mb.rubber().addBox({-grW, grY0, noseZ - 0.04f}, {grW, grY1, noseZ + 0.045f}, uvGrille0, uvGrille1);
    mb.chrome().addBox({-grW - 0.03f, grY1 - 0.025f, noseZ - 0.02f}, {grW + 0.03f, grY1 + 0.020f, noseZ + 0.055f}, uvChrome0, uvChrome1);
    // Carbon front splitter / lower chin lip
    mb.carbon().addBox({-sFront.wBot * 0.92f, sFront.yBot - 0.02f, noseZ - 0.22f},
                       { sFront.wBot * 0.92f, sFront.yBot + 0.045f, noseZ + 0.07f}, uvCarb0, uvCarb1);

    // Multi-Element Projector LED Headlights flanking the front grille!
    for (float sx : {-1.0f, 1.0f}) {
        float hx0 = sx * (grW + 0.04f);
        float hx1 = sx * (sFront.wBelt * 0.88f);
        mb.headL().addBox(
            {std::min(hx0, hx1), grY1 - 0.06f, noseZ - 0.16f},
            {std::max(hx0, hx1), grY1 + 0.10f, noseZ + 0.05f},
            uvHead0, uvHead1
        );
        // Sculpted Wing Side Mirrors on aerodynamic stalks
        float mz = lerpf(cd.cabZ0, cd.cabZ1, 0.76f);
        float my = cd.cabYBot + 0.04f;
        float mx0 = sx * (cd.cabWBot - 0.02f);
        float mx1 = sx * (cd.cabWBot + 0.19f);
        mb.carbon().addCylinder({mx0, my - 0.02f, mz}, {mx1, my + 0.04f, mz - 0.04f}, 0.024f, 0.020f, 6, uvCarb0, uvCarb1);
        mb.paint().addBox({std::min(mx1 - sx * 0.04f, mx1 + sx * 0.07f), my + 0.01f, mz - 0.11f},
                          {std::max(mx1 - sx * 0.04f, mx1 + sx * 0.07f), my + 0.12f, mz + 0.02f}, {0.26f, 0.30f}, {0.34f, 0.38f});
        // Flush door handle accent
        float dzH = lerpf(cd.cabZ0, cd.cabZ1, 0.42f);
        mb.chrome().addBox({sx * (cd.cabWBot + 0.07f) - 0.018f, cd.cabYBot - 0.12f, dzH - 0.08f},
                           {sx * (cd.cabWBot + 0.07f) + 0.018f, cd.cabYBot - 0.08f, dzH + 0.08f}, uvChrome0, uvChrome1);
    }

    // Full-Width Crimson LED Taillights + Rear Carbon Diffuser + Twin/Quad Brushed Chrome Exhaust Tips!
    const float tlY0 = lerpf(sRear.yBot, sRear.yBelt, 0.58f);
    const float tlY1 = tlY0 + 0.14f;
    for (float sx : {-1.0f, 1.0f}) {
        float tx0 = sx * (sRear.wBelt * 0.34f);
        float tx1 = sx * (sRear.wBelt * 0.88f);
        mb.tailL().addBox({std::min(tx0, tx1), tlY0, tailZ - 0.055f},
                          {std::max(tx0, tx1), tlY1, tailZ + 0.10f}, uvTail0, uvTail1);
    }
    mb.carbon().addBox({-sRear.wBot * 0.88f, sRear.yBot - 0.02f, tailZ - 0.06f},
                       { sRear.wBot * 0.88f, sRear.yBot + 0.18f, tailZ + 0.18f}, uvCarb0, uvCarb1);
    // Diffuser aero strakes + Chrome Exhaust Pipes
    for (int f = -2; f <= 2; ++f) {
        float fx = float(f) * sRear.wBot * 0.24f;
        mb.carbon().addBox({fx - 0.016f, sRear.yBot - 0.025f, tailZ - 0.09f},
                           {fx + 0.016f, sRear.yBot + 0.14f,  tailZ + 0.04f}, uvCarb0, uvCarb1);
    }
    auto addExhaust = [&](float ex) {
        mb.chrome().addCylinder({ex, sRear.yBot + 0.07f, tailZ + 0.06f},
                                {ex, sRear.yBot + 0.07f, tailZ - 0.12f}, 0.055f, 0.055f, 12, uvChrome0, uvChrome1, false, false);
    };
    if (cd.quadExhaust) {
        for (float ex : {-0.62f, -0.48f, 0.48f, 0.62f}) addExhaust(ex);
    } else {
        for (float ex : {-0.58f, 0.58f}) addExhaust(ex);
    }

    // 6. Signature Hero Attachments per Vehicle Class
    if (cd.hasRearWing) {
        float wy = sRear.yTop + 0.26f;
        mb.carbon().addBox({-sRear.wBelt * 0.94f, wy, tailZ - 0.12f}, {sRear.wBelt * 0.94f, wy + 0.045f, tailZ + 0.22f}, uvCarb0, uvCarb1);
        for (float sx : {-1.0f, 1.0f}) {
            mb.carbon().addBox({sx * 0.56f - 0.028f, sRear.yTop - 0.02f, tailZ + 0.02f},
                               {sx * 0.56f + 0.028f, wy + 0.02f, tailZ + 0.16f}, uvCarb0, uvCarb1);
            // Aero wing endplates
            mb.carbon().addBox({sx * sRear.wBelt * 0.94f - 0.015f, wy - 0.10f, tailZ - 0.15f},
                               {sx * sRear.wBelt * 0.94f + 0.015f, wy + 0.12f, tailZ + 0.25f}, uvCarb0, uvCarb1);
        }
    }
    if (cd.hasHoodScoop) {
        mb.carbon().addBox({-0.34f, cd.cabYBot - 0.02f, cd.cabZ1 + 0.28f},
                           { 0.34f, cd.cabYBot + 0.13f, cd.cabZ1 + 0.98f}, uvCarb0, uvCarb1);
        mb.rubber().addBox({-0.28f, cd.cabYBot + 0.01f, cd.cabZ1 + 0.94f},
                           { 0.28f, cd.cabYBot + 0.10f, cd.cabZ1 + 1.01f}, uvGrille0, uvGrille1);
    }
    if (cd.hasRoofRails) {
        for (float sx : {-1.0f, 1.0f}) {
            mb.chrome().addCylinder({sx * (cd.cabWTop - 0.06f), cd.cabYTop + 0.08f, cd.cabZ0 + 0.35f},
                                    {sx * (cd.cabWTop - 0.06f), cd.cabYTop + 0.08f, cd.cabZ1 - 0.45f}, 0.028f, 0.028f, 8, uvChrome0, uvChrome1);
        }
    }
    if (cd.hasPushBar) {
        mb.carbon().addBox({-0.54f, sFront.yBot + 0.04f, noseZ + 0.06f}, {0.54f, sFront.yBot + 0.12f, noseZ + 0.16f}, uvCarb0, uvCarb1);
        mb.carbon().addBox({-0.54f, grY1 - 0.04f, noseZ + 0.06f}, {0.54f, grY1 + 0.04f, noseZ + 0.15f}, uvCarb0, uvCarb1);
        for (float sx : {-0.44f, 0.44f}) {
            mb.carbon().addBox({sx - 0.04f, sFront.yBot, noseZ + 0.04f}, {sx + 0.04f, grY1 + 0.14f, noseZ + 0.17f}, uvCarb0, uvCarb1);
        }
    }
    if (cd.hasPoliceBar) {
        float by = cd.cabYTop + 0.05f;
        float bz = lerpf(cd.cabZ0, cd.cabZ1, 0.48f);
        mb.carbon().addBox({-0.66f, by, bz - 0.14f}, {0.66f, by + 0.05f, bz + 0.14f}, uvCarb0, uvCarb1);
        // Red left strobe + Blue right strobe (mapped to Q3 bottom-right red/blue strobe lenses!)
        mb.strobe().addBox({-0.64f, by + 0.05f, bz - 0.12f}, {-0.04f, by + 0.17f, bz + 0.12f}, {0.76f, 0.89f}, {0.86f, 0.98f});
        mb.strobe().addBox({ 0.04f, by + 0.05f, bz - 0.12f}, { 0.64f, by + 0.17f, bz + 0.12f}, {0.89f, 0.89f}, {0.98f, 0.98f});
        mb.chrome().addBox({-0.04f, by + 0.05f, bz - 0.12f}, { 0.04f, by + 0.17f, bz + 0.12f}, uvChrome0, uvChrome1);
    }
    if (cd.isPickup) {
        // Dark ribbed pickup bedliner + heavy tubular black sports rollbar with 4 roof LED off-road lights!
        mb.rubber().addBox({-0.84f, 0.72f, tailZ + 0.16f}, {0.84f, 1.02f, cd.cabZ0 - 0.06f}, uvRub0, uvRub1);
        float rz = cd.cabZ0 - 0.14f;
        mb.carbon().addCylinder({-0.82f, 1.15f, rz}, {-0.76f, cd.cabYTop + 0.14f, rz}, 0.05f, 0.05f, 8, uvCarb0, uvCarb1);
        mb.carbon().addCylinder({ 0.82f, 1.15f, rz}, { 0.76f, cd.cabYTop + 0.14f, rz}, 0.05f, 0.05f, 8, uvCarb0, uvCarb1);
        mb.carbon().addCylinder({-0.78f, cd.cabYTop + 0.14f, rz}, {0.78f, cd.cabYTop + 0.14f, rz}, 0.05f, 0.05f, 8, uvCarb0, uvCarb1);
        for (float lx : {-0.48f, -0.16f, 0.16f, 0.48f}) {
            mb.headL().addCylinder({lx, cd.cabYTop + 0.22f, rz - 0.04f}, {lx, cd.cabYTop + 0.22f, rz + 0.08f}, 0.08f, 0.08f, 10, uvHead0, uvHead1);
        }
    }
}

// ============================================================================
// 5. Specialized Commercial Box Truck, EMS Ambulance, Boats & Spinning PBR Wheels
// ============================================================================
void buildBoxTruck(GlbModelBuilder& mb) {
    // 1. Forward-control sculpted commercial cab (z in [1.45 .. 3.68])
    CarDesign cab{};
    cab.halfLen = 3.68f;
    cab.frontWheelZ = 2.35f; cab.rearWheelZ = -1.95f;
    cab.wheelR = 0.48f; cab.wheelTrackX = 1.08f;
    cab.cabZ0 = 1.50f; cab.cabZ1 = 3.55f;
    cab.cabYBot = 1.48f; cab.cabYTop = 2.52f; cab.cabWBot = 1.08f; cab.cabWTop = 0.98f;
    cab.hoodCrown = 0.04f;
    cab.isBoxTruck = true;
    cab.stations = {
        { 1.45f, 0.46f, 1.42f, 2.50f, 1.06f, 1.12f, 1.02f, 0.0f},
        { 2.35f, 0.46f, 1.44f, 2.52f, 1.08f, 1.14f, 1.02f, 0.0f},
        { 3.30f, 0.46f, 1.42f, 2.38f, 1.06f, 1.12f, 0.98f, 0.0f},
        { 3.62f, 0.48f, 1.34f, 1.52f, 1.02f, 1.08f, 0.94f, 0.0f},
        { 3.68f, 0.54f, 1.18f, 1.38f, 0.94f, 1.00f, 0.88f, 0.0f}
    };
    buildSculptedCar(mb, cab);

    // Wraparound cab windshield & side glass
    mb.glass().addBox({-0.96f, 1.54f, 3.42f}, {0.96f, 2.34f, 3.58f}, {0.53f, 0.03f}, {0.97f, 0.22f});
    mb.glass().addBox({-1.13f, 1.56f, 1.85f}, {1.13f, 2.30f, 3.30f}, {0.53f, 0.03f}, {0.97f, 0.22f});
    // Aerodynamic roof wind fairing bridging cab up to 3.32m freight box
    mb.paint().addQuad({-0.98f, 2.50f, 3.15f}, { 0.98f, 2.50f, 3.15f}, { 1.12f, 3.30f, 1.50f}, {-1.12f, 3.30f, 1.50f},
                       {0.10f, 0.35f}, {0.35f, 0.35f}, {0.35f, 0.45f}, {0.10f, 0.45f});

    // 2. Massive Corrugated Aluminum Freight Cargo Box (z in [-3.70 .. +1.36], y in [0.98 .. 3.34])
    mb.paint().addBox({-1.20f, 0.98f, -3.70f}, {1.20f, 3.34f, 1.36f}, {0.02f, 0.02f}, {0.48f, 0.48f});
    // Steel chassis frame rails, fuel tanks, rear ICC safety bumper & rear roll-up shutter
    mb.carbon().addBox({-0.92f, 0.52f, -3.55f}, {0.92f, 0.98f, 1.48f}, {0.02f, 0.52f}, {0.22f, 0.72f});
    mb.chrome().addBox({-1.14f, 0.44f, -3.74f}, {1.14f, 0.62f, -3.58f}, {0.53f, 0.27f}, {0.97f, 0.47f});
    mb.chrome().addBox({-1.22f, 3.24f, -3.72f}, {1.22f, 3.36f, 1.38f}, {0.53f, 0.27f}, {0.97f, 0.47f});
    // Rear taillights & top clearance lights
    for (float sx : {-0.96f, 0.96f}) {
        mb.tailL().addBox({sx - 0.14f, 0.78f, -3.73f}, {sx + 0.14f, 0.94f, -3.66f}, {0.77f, 0.52f}, {0.98f, 0.73f});
        mb.headL().addBox({sx - 0.08f, 3.24f,  1.34f}, {sx + 0.08f, 3.34f,  1.41f}, {0.52f, 0.52f}, {0.73f, 0.73f});
    }
}

void buildAmbulance(GlbModelBuilder& mb) {
    // Sculpted Type-III Commercial Rescue Cab (z in [0.75 .. 2.90]) + Modular EMS Patient Box (z in [-2.90 .. 0.75])
    CarDesign cab{};
    cab.halfLen = 2.90f;
    cab.frontWheelZ = 1.75f; cab.rearWheelZ = -1.75f;
    cab.wheelR = 0.44f; cab.wheelTrackX = 1.05f;
    cab.cabZ0 = 0.75f; cab.cabZ1 = 2.05f;
    cab.cabYBot = 1.34f; cab.cabYTop = 2.18f; cab.cabWBot = 1.02f; cab.cabWTop = 0.92f;
    cab.hoodCrown = 0.05f;
    cab.hasPushBar = true;
    cab.stations = {
        { 0.75f, 0.36f, 1.32f, 1.36f, 1.02f, 1.08f, 1.02f, 0.0f},
        { 1.75f, 0.36f, 1.30f, 1.34f, 1.02f, 1.08f, 1.00f, 0.0f},
        { 2.55f, 0.36f, 1.20f, 1.24f, 0.98f, 1.04f, 0.94f, 0.0f},
        { 2.86f, 0.38f, 1.04f, 1.12f, 0.94f, 1.00f, 0.88f, 0.0f},
        { 2.90f, 0.44f, 0.90f, 1.00f, 0.88f, 0.94f, 0.82f, 0.0f}
    };
    buildSculptedCar(mb, cab);

    // Tall Modular EMS Patient Care Box with Red Cross & Stripes livery (z in [-2.90 .. 0.78], y in [0.44 .. 2.66])
    mb.paint().addBox({-1.15f, 0.46f, -2.90f}, {1.15f, 2.66f, 0.78f}, {0.02f, 0.02f}, {0.48f, 0.48f});
    // Diamond-plate chrome rear step bumper & recessed rear ambulance doors glass
    mb.chrome().addBox({-1.16f, 0.36f, -3.02f}, {1.16f, 0.52f, -2.86f}, {0.53f, 0.27f}, {0.97f, 0.47f});
    mb.glass().addBox({-0.72f, 1.48f, -2.93f}, {-0.08f, 2.15f, -2.88f}, {0.53f, 0.03f}, {0.97f, 0.22f});
    mb.glass().addBox({ 0.08f, 1.48f, -2.93f}, { 0.72f, 2.15f, -2.88f}, {0.53f, 0.03f}, {0.97f, 0.22f});
    // Full Red/White EMS Emergency Lightbars (front cab overhang + rear roof + side scene strobes)
    mb.strobe().addBox({-0.95f, 2.52f,  0.76f}, {0.95f, 2.68f,  0.90f}, {0.76f, 0.89f}, {0.86f, 0.98f});
    mb.strobe().addBox({-0.95f, 2.52f, -2.94f}, {0.95f, 2.68f, -2.86f}, {0.76f, 0.89f}, {0.86f, 0.98f});
    for (float sx : {-1.17f, 1.17f}) {
        mb.strobe().addBox({sx - 0.03f, 2.46f, -2.40f}, {sx + 0.03f, 2.60f, -1.75f}, {0.76f, 0.89f}, {0.86f, 0.98f});
        mb.strobe().addBox({sx - 0.03f, 2.46f, -0.10f}, {sx + 0.03f, 2.60f,  0.55f}, {0.76f, 0.89f}, {0.86f, 0.98f});
    }
}

void buildBoat(GlbModelBuilder& mb, bool isPatrol) {
    const float halfL = isPatrol ? 3.90f : 3.30f;
    const float beam  = isPatrol ? 1.45f : 1.18f;
    const int nZ = 20;
    std::vector<std::vector<Vec3>> hullRings;
    std::vector<std::vector<Vec2>> hullUVs;

    for (int i = 0; i <= nZ; ++i) {
        float u = float(i) / float(nZ); // 0 = stern (-halfL), 1 = razor bow (+halfL)
        float z = lerpf(-halfL, halfL, u);
        float bowTaper = (u > 0.55f) ? std::pow(clampf((1.0f - u) / 0.45f, 0.0f, 1.0f), 0.72f) : (0.94f + 0.06f * std::sin(u * kPi));
        float w = std::max(0.03f, beam * bowTaper);
        float keelY = (u > 0.65f) ? lerpf(0.02f, 0.68f, std::pow((u - 0.65f) / 0.35f, 1.5f)) : 0.02f;
        float chineY = keelY + 0.38f * bowTaper + 0.14f;
        float gunwaleY = (isPatrol ? 1.06f : 0.88f) + (u > 0.60f ? (u - 0.60f) * 0.45f : 0.0f);

        std::vector<Vec3> r = {
            { 0.0f,       keelY,    z},
            { w * 0.65f,  chineY * 0.65f, z},
            { w * 0.96f,  chineY,   z},
            { w,          gunwaleY, z},
            { 0.0f,       gunwaleY + 0.08f, z},
            {-w,          gunwaleY, z},
            {-w * 0.96f,  chineY,   z},
            {-w * 0.65f,  chineY * 0.65f, z}
        };
        float uTex = 0.02f + u * 0.46f;
        std::vector<Vec2> uvs = {
            {uTex, 0.04f}, {uTex, 0.10f}, {uTex, 0.18f}, {uTex, 0.24f},
            {uTex, 0.38f}, // Deck uses upper half of Q0 (teak wood on speedboat, white deck on patrol boat!)
            {uTex, 0.24f}, {uTex, 0.18f}, {uTex, 0.10f}
        };
        hullRings.push_back(std::move(r));
        hullUVs.push_back(std::move(uvs));
    }
    mb.paint().addSmoothGrid(hullRings, hullUVs, true, false);

    // Stern transom cap & twin chrome stern-drive engines
    const auto& stern = hullRings.front();
    Vec3 sc{0.0f, 0.48f, -halfL};
    for (size_t i = 0; i < stern.size(); ++i) {
        size_t j = (i + 1) % stern.size();
        mb.paint().addTri(sc, stern[j], stern[i], {0.05f, 0.15f}, {0.05f, 0.20f}, {0.05f, 0.10f});
    }
    for (float sx : {-0.38f, 0.38f}) {
        mb.carbon().addBox({sx - 0.16f, 0.35f, -halfL - 0.42f}, {sx + 0.16f, 1.08f, -halfL + 0.04f}, {0.02f, 0.52f}, {0.22f, 0.72f});
        mb.chrome().addCylinder({sx, 0.22f, -halfL - 0.28f}, {sx, 0.22f, -halfL - 0.56f}, 0.08f, 0.06f, 10, {0.53f, 0.27f}, {0.97f, 0.47f});
    }

    if (!isPatrol) {
        // Luxury Offshore Speedboat: wraparound tinted sport windshield + brushed aluminum frame + helm & seats
        mb.glass().addQuad({-0.88f, 0.94f, 0.95f}, {0.88f, 0.94f, 0.95f}, {0.72f, 1.46f, 0.15f}, {-0.72f, 1.46f, 0.15f},
                           {0.53f, 0.03f}, {0.97f, 0.03f}, {0.97f, 0.22f}, {0.53f, 0.22f});
        mb.glass().addQuad({ 0.88f, 0.94f, 0.95f}, { 0.92f, 0.94f, -0.75f}, { 0.74f, 1.38f, -0.55f}, { 0.72f, 1.46f, 0.15f},
                           {0.53f, 0.03f}, {0.97f, 0.03f}, {0.97f, 0.22f}, {0.53f, 0.22f});
        mb.glass().addQuad({-0.92f, 0.94f, -0.75f}, {-0.88f, 0.94f, 0.95f}, {-0.72f, 1.46f, 0.15f}, {-0.74f, 1.38f, -0.55f},
                           {0.53f, 0.03f}, {0.97f, 0.03f}, {0.97f, 0.22f}, {0.53f, 0.22f});
        for (float sx : {-1.0f, 1.0f}) {
            mb.chrome().addCylinder({sx * 0.88f, 0.94f, 0.95f}, {sx * 0.72f, 1.46f, 0.15f}, 0.026f, 0.026f, 6, {0.53f, 0.27f}, {0.97f, 0.47f});
        }
        mb.carbon().addBox({-0.78f, 0.78f, -0.95f}, {0.78f, 1.12f, 0.10f}, {0.02f, 0.52f}, {0.22f, 0.72f});
        mb.headL().addBox({-0.16f, 0.95f, halfL - 0.35f}, {0.16f, 1.06f, halfL - 0.15f}, {0.52f, 0.52f}, {0.73f, 0.73f});
    } else {
        // Harbor Police Tactical Patrol Boat: black RIB collar, enclosed armored wheelhouse, radar arch & red/blue lightbar!
        for (float sx : {-1.0f, 1.0f}) {
            mb.rubber().addCylinder({sx * (beam + 0.04f), 0.88f, -halfL + 0.2f}, {sx * (beam + 0.04f), 0.92f, 1.45f}, 0.22f, 0.22f, 10, {0.02f, 0.76f}, {0.22f, 0.96f});
            mb.rubber().addCylinder({sx * (beam + 0.04f), 0.92f, 1.45f}, {0.0f, 1.18f, halfL + 0.12f}, 0.22f, 0.18f, 10, {0.02f, 0.76f}, {0.22f, 0.96f});
        }
        // Enclosed wheelhouse cabin & tinted armored bridge glass
        mb.paint().addBox({-1.02f, 1.04f, -1.25f}, {1.02f, 2.28f, 1.25f}, {0.24f, 0.28f}, {0.46f, 0.46f});
        mb.glass().addBox({-0.94f, 1.56f, 1.18f}, {0.94f, 2.12f, 1.32f}, {0.53f, 0.03f}, {0.97f, 0.22f});
        mb.glass().addBox({-1.06f, 1.58f, -0.92f}, {1.06f, 2.10f, 1.02f}, {0.53f, 0.03f}, {0.97f, 0.22f});
        // Stainless radar arch, marine radome & red/blue patrol lightbar!
        for (float sx : {-0.96f, 0.96f}) {
            mb.chrome().addCylinder({sx, 2.24f, -0.85f}, {sx * 0.86f, 3.02f, -1.15f}, 0.045f, 0.040f, 8, {0.53f, 0.27f}, {0.97f, 0.47f});
        }
        mb.chrome().addCylinder({-0.86f, 3.02f, -1.15f}, {0.86f, 3.02f, -1.15f}, 0.042f, 0.042f, 8, {0.53f, 0.27f}, {0.97f, 0.47f});
        mb.paint().addCylinder({0.0f, 3.04f, -1.15f}, {0.0f, 3.30f, -1.15f}, 0.34f, 0.30f, 14, {0.30f, 0.35f}, {0.44f, 0.45f});
        mb.strobe().addBox({-0.68f, 2.28f, 0.86f}, {-0.04f, 2.44f, 1.14f}, {0.76f, 0.89f}, {0.86f, 0.98f});
        mb.strobe().addBox({ 0.04f, 2.28f, 0.86f}, { 0.68f, 2.44f, 1.14f}, {0.89f, 0.89f}, {0.98f, 0.98f});
    }
}

// High-Detail Centered Spinning PBR Wheel (axle along X, centered at (0,0,0), radius R!)
void buildPbrWheel(GlbModelBuilder& mb, float outerR, float halfW, bool heavyTruck) {
    const float rimR = outerR * (heavyTruck ? 0.58f : 0.66f);
    const int nSeg = 32;

    // 1. Sculpted Contoured Radial Tire (8-point cross-section revolving 32x around X axle!)
    const float profile[8][2] = {
        {-halfW * 0.88f, rimR},
        {-halfW * 1.02f, lerpf(rimR, outerR, 0.45f)},
        {-halfW * 0.96f, lerpf(rimR, outerR, 0.88f)},
        {-halfW * 0.78f, outerR},
        { halfW * 0.78f, outerR},
        { halfW * 0.96f, lerpf(rimR, outerR, 0.88f)},
        { halfW * 1.02f, lerpf(rimR, outerR, 0.45f)},
        { halfW * 0.88f, rimR}
    };
    const float profU[8] = {0.48f, 0.36f, 0.26f, 0.02f, 0.23f, 0.26f, 0.36f, 0.48f};

    std::vector<std::vector<Vec3>> tireRings(nSeg + 1);
    std::vector<std::vector<Vec2>> tireUVs(nSeg + 1);
    for (int i = 0; i <= nSeg; ++i) {
        float frac = float(i) / float(nSeg);
        float ang = frac * kTwoPi;
        float ca = std::cos(ang), sa = std::sin(ang);
        float vTex = 0.76f + frac * 0.23f; // Quadrant 2 bottom strip: radial tread (u<0.25) & sidewall (u 0.25..0.5)
        tireRings[i].reserve(8);
        tireUVs[i].reserve(8);
        for (int p = 0; p < 8; ++p) {
            tireRings[i].push_back({profile[p][0], sa * profile[p][1], ca * profile[p][1]});
            tireUVs[i].push_back({profU[p], vTex});
        }
    }
    mb.rubber().addSmoothGrid(tireRings, tireUVs, false, false);

    // 2. Concave Hollow Alloy Rim Barrel + Machined Outer Lip + Forged Spokes + Visible Brake Assembly!
    const Vec2 uvAlloy0{0.54f, 0.28f}, uvAlloy1{0.96f, 0.46f};
    const Vec2 uvDark0{0.02f, 0.52f},  uvDark1{0.22f, 0.72f};
    // Recessed dark carbon-steel inner barrel backdrop (deep inside the wheel so spokes & brakes pop in 3D!)
    mb.carbon().addCylinder({-halfW * 0.22f, 0, 0}, {halfW * 0.22f, 0, 0}, rimR * 0.98f, rimR * 0.98f, 28, uvDark0, uvDark1, true, true);
    // Open outer machined alloy rim lip ring on both faces (32-segment bevel ring!)
    for (float side : {-1.0f, 1.0f}) {
        const float xIn = side * (halfW * 0.68f);
        const float xOut = side * (halfW * 0.88f);
        const float rIn = rimR * 0.88f;
        const float rOut = rimR * 1.02f;
        for (int i = 0; i < 28; ++i) {
            float a0 = (float(i) / 28.0f) * kTwoPi;
            float a1 = (float(i + 1) / 28.0f) * kTwoPi;
            Vec3 p0{xOut, std::sin(a0) * rIn,  std::cos(a0) * rIn};
            Vec3 p1{xOut, std::sin(a1) * rIn,  std::cos(a1) * rIn};
            Vec3 p2{xOut, std::sin(a1) * rOut, std::cos(a1) * rOut};
            Vec3 p3{xOut, std::sin(a0) * rOut, std::cos(a0) * rOut};
            Vec3 q0{xIn,  std::sin(a0) * rIn,  std::cos(a0) * rIn};
            Vec3 q1{xIn,  std::sin(a1) * rIn,  std::cos(a1) * rIn};
            if (side > 0.0f) {
                mb.chrome().addQuad(p0, p1, p2, p3, uvAlloy0, {uvAlloy1.x, uvAlloy0.y}, uvAlloy1, {uvAlloy0.x, uvAlloy1.y});
                mb.chrome().addQuad(q0, q1, p1, p0, uvAlloy0, {uvAlloy1.x, uvAlloy0.y}, uvAlloy1, {uvAlloy0.x, uvAlloy1.y});
            } else {
                mb.chrome().addQuad(p3, p2, p1, p0, uvAlloy0, {uvAlloy1.x, uvAlloy0.y}, uvAlloy1, {uvAlloy0.x, uvAlloy1.y});
                mb.chrome().addQuad(p0, p1, q1, q0, uvAlloy0, {uvAlloy1.x, uvAlloy0.y}, uvAlloy1, {uvAlloy0.x, uvAlloy1.y});
            }
        }
    }

    const int spokeCount = heavyTruck ? 8 : 5;
    for (float side : {-1.0f, 1.0f}) {
        float xFace = side * (halfW * 0.82f);
        float xHub  = side * (halfW * 0.56f);
        // Central forged hub cap
        mb.chrome().addCylinder({xHub - side * 0.05f, 0, 0}, {xFace - side * 0.02f, 0, 0}, rimR * 0.28f, rimR * 0.24f, 14, uvAlloy0, uvAlloy1);
        for (int s = 0; s < spokeCount; ++s) {
            float ang = (float(s) / float(spokeCount)) * kTwoPi;
            if (!heavyTruck) {
                // Split Y / 5-twin-spoke concave forged sports alloy spokes!
                for (float dAng : {-0.14f, 0.14f}) {
                    Vec3 pIn{xHub,  std::sin(ang) * (rimR * 0.22f), std::cos(ang) * (rimR * 0.22f)};
                    Vec3 pOut{xFace, std::sin(ang + dAng) * (rimR * 0.94f), std::cos(ang + dAng) * (rimR * 0.94f)};
                    mb.chrome().addCylinder(pIn, pOut, 0.025f, 0.019f, 6, uvAlloy0, uvAlloy1);
                }
            } else {
                Vec3 pIn{xHub,  std::sin(ang) * (rimR * 0.26f), std::cos(ang) * (rimR * 0.26f)};
                Vec3 pOut{xFace, std::sin(ang) * (rimR * 0.92f), std::cos(ang) * (rimR * 0.92f)};
                mb.chrome().addCylinder(pIn, pOut, 0.038f, 0.034f, 6, uvAlloy0, uvAlloy1);
            }
            // Lug bolt around hub
            float lbR = rimR * 0.16f;
            mb.carbon().addCylinder({xHub, std::sin(ang) * lbR, std::cos(ang) * lbR},
                                    {xFace + side * 0.01f, std::sin(ang) * lbR, std::cos(ang) * lbR},
                                    0.015f, 0.015f, 6, uvDark0, uvDark1);
        }
    }

    // 3. Internal Cross-Drilled Steel Brake Rotor & Crimson Performance Caliper!
    mb.chrome().addCylinder({-halfW * 0.36f, 0, 0}, {halfW * 0.36f, 0, 0}, rimR * 0.78f, rimR * 0.78f, 24, {0.52f, 0.77f}, {0.73f, 0.98f});
    if (!heavyTruck) {
        mb.paint().addBox({-halfW * 0.46f, -rimR * 0.22f, rimR * 0.52f},
                          { halfW * 0.46f,  rimR * 0.28f, rimR * 0.84f}, {0.77f, 0.77f}, {0.95f, 0.85f});
    }
}

} // namespace

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    std::filesystem::path outDir = "assets/vehicles";
    std::filesystem::create_directories(outDir);

    auto generateOne = [&](const std::string& filename, LiveryKind liv, auto&& buildFn) -> bool {
        GlbModelBuilder mb;
        buildFn(mb);
        PbrTextureSet tex = synthesizeVehiclePbrAtlas(liv);
        std::string fullPath = (outDir / filename).string();
        bool ok = writeGlbFile(fullPath, mb, tex);
        size_t totalV = 0, totalT = 0;
        for (const auto& p : mb.prims) { totalV += p.positions.size(); totalT += p.indices.size() / 3u; }
        std::printf("[%s] %-18s  verts=%5zu  tris=%5zu  (1024^2 Albedo+ORM+Normal PNG)\n",
                    ok ? "OK" : "FAIL", filename.c_str(), totalV, totalT);
        return ok;
    };

    bool allOk = true;

    // 1. Sports Car (4.60m Exotic Mid-Engine Supercar)
    allOk &= generateOne("sports_car.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) {
        CarDesign c{};
        c.halfLen = 2.30f; c.frontWheelZ = 1.35f; c.rearWheelZ = -1.35f; c.wheelR = 0.35f; c.wheelTrackX = 0.88f;
        c.cabZ0 = -0.92f; c.cabZ1 = 0.95f; c.cabYBot = 0.74f; c.cabYTop = 1.18f; c.cabWBot = 0.88f; c.cabWTop = 0.64f;
        c.hoodCrown = 0.04f; c.hasRearWing = true; c.quadExhaust = true;
        c.stations = {
            {-2.30f, 0.20f, 0.78f, 0.84f, 0.84f, 0.96f, 0.84f, 0.0f},
            {-1.85f, 0.18f, 0.82f, 0.88f, 0.90f, 1.00f, 0.86f, 0.0f},
            {-1.35f, 0.18f, 0.84f, 0.90f, 0.94f, 1.02f, 0.88f, 0.0f},
            {-0.30f, 0.17f, 0.78f, 0.82f, 0.92f, 0.98f, 0.88f, 0.0f},
            { 0.85f, 0.17f, 0.74f, 0.78f, 0.92f, 0.98f, 0.86f, 0.0f},
            { 1.35f, 0.18f, 0.72f, 0.74f, 0.90f, 0.98f, 0.82f, 0.0f},
            { 2.02f, 0.18f, 0.56f, 0.60f, 0.82f, 0.90f, 0.72f, 0.0f},
            { 2.30f, 0.22f, 0.46f, 0.50f, 0.72f, 0.80f, 0.62f, 0.0f}
        };
        buildSculptedCar(mb, c);
    });

    // 2. Executive Sports Sedan (4.70m)
    allOk &= generateOne("sedan.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) {
        CarDesign c{};
        c.halfLen = 2.35f; c.frontWheelZ = 1.38f; c.rearWheelZ = -1.38f; c.wheelR = 0.35f; c.wheelTrackX = 0.88f;
        c.cabZ0 = -1.20f; c.cabZ1 = 0.95f; c.cabYBot = 0.92f; c.cabYTop = 1.44f; c.cabWBot = 0.88f; c.cabWTop = 0.72f;
        c.hoodCrown = 0.05f;
        c.stations = {
            {-2.35f, 0.25f, 0.88f, 0.96f, 0.82f, 0.92f, 0.82f, 0.0f},
            {-1.85f, 0.24f, 0.92f, 1.00f, 0.86f, 0.95f, 0.86f, 0.0f},
            {-1.38f, 0.24f, 0.93f, 1.00f, 0.88f, 0.96f, 0.88f, 0.0f},
            { 0.00f, 0.23f, 0.92f, 0.96f, 0.88f, 0.96f, 0.88f, 0.0f},
            { 1.00f, 0.23f, 0.90f, 0.95f, 0.88f, 0.96f, 0.86f, 0.0f},
            { 1.38f, 0.24f, 0.88f, 0.92f, 0.88f, 0.96f, 0.84f, 0.0f},
            { 2.08f, 0.25f, 0.76f, 0.82f, 0.82f, 0.90f, 0.76f, 0.0f},
            { 2.35f, 0.28f, 0.66f, 0.72f, 0.74f, 0.82f, 0.68f, 0.0f}
        };
        buildSculptedCar(mb, c);
    });

    // 3. Widebody V8 Muscle Car (4.80m)
    allOk &= generateOne("muscle_car.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) {
        CarDesign c{};
        c.halfLen = 2.40f; c.frontWheelZ = 1.42f; c.rearWheelZ = -1.38f; c.wheelR = 0.36f; c.wheelTrackX = 0.92f;
        c.cabZ0 = -1.28f; c.cabZ1 = 0.68f; c.cabYBot = 0.90f; c.cabYTop = 1.38f; c.cabWBot = 0.92f; c.cabWTop = 0.72f;
        c.hoodCrown = 0.05f; c.hasHoodScoop = true; c.quadExhaust = true;
        c.stations = {
            {-2.40f, 0.24f, 0.88f, 0.94f, 0.88f, 0.98f, 0.88f, 0.0f},
            {-1.85f, 0.23f, 0.92f, 0.98f, 0.92f, 1.02f, 0.90f, 0.0f},
            {-1.38f, 0.22f, 0.94f, 1.00f, 0.94f, 1.04f, 0.92f, 0.0f},
            {-0.10f, 0.22f, 0.90f, 0.94f, 0.92f, 1.00f, 0.90f, 0.0f},
            { 0.95f, 0.22f, 0.90f, 0.94f, 0.92f, 1.00f, 0.90f, 0.0f},
            { 1.42f, 0.23f, 0.89f, 0.93f, 0.92f, 1.02f, 0.88f, 0.0f},
            { 2.15f, 0.24f, 0.82f, 0.86f, 0.88f, 0.96f, 0.84f, 0.0f},
            { 2.40f, 0.27f, 0.74f, 0.78f, 0.82f, 0.90f, 0.78f, 0.0f}
        };
        buildSculptedCar(mb, c);
    });

    // 4. Luxury Performance SUV (4.85m)
    allOk &= generateOne("suv.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) {
        CarDesign c{};
        c.halfLen = 2.42f; c.frontWheelZ = 1.45f; c.rearWheelZ = -1.45f; c.wheelR = 0.39f; c.wheelTrackX = 0.96f;
        c.cabZ0 = -2.18f; c.cabZ1 = 0.98f; c.cabYBot = 1.12f; c.cabYTop = 1.82f; c.cabWBot = 0.98f; c.cabWTop = 0.82f;
        c.hoodCrown = 0.05f; c.hasRoofRails = true;
        c.stations = {
            {-2.42f, 0.32f, 1.08f, 1.14f, 0.92f, 1.02f, 0.94f, 0.0f},
            {-1.95f, 0.30f, 1.12f, 1.16f, 0.96f, 1.05f, 0.96f, 0.0f},
            {-1.45f, 0.30f, 1.12f, 1.16f, 0.98f, 1.06f, 0.98f, 0.0f},
            { 0.00f, 0.30f, 1.12f, 1.16f, 0.98f, 1.06f, 0.98f, 0.0f},
            { 1.05f, 0.30f, 1.12f, 1.16f, 0.98f, 1.06f, 0.96f, 0.0f},
            { 1.45f, 0.31f, 1.10f, 1.14f, 0.96f, 1.06f, 0.94f, 0.0f},
            { 2.15f, 0.33f, 0.98f, 1.04f, 0.92f, 1.00f, 0.88f, 0.0f},
            { 2.42f, 0.38f, 0.88f, 0.94f, 0.84f, 0.92f, 0.80f, 0.0f}
        };
        buildSculptedCar(mb, c);
    });

    // 5. Crew-Cab 4x4 Pickup Truck (5.50m)
    allOk &= generateOne("pickup_truck.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) {
        CarDesign c{};
        c.halfLen = 2.75f; c.frontWheelZ = 1.68f; c.rearWheelZ = -1.68f; c.wheelR = 0.46f; c.wheelTrackX = 0.98f;
        c.cabZ0 = -0.62f; c.cabZ1 = 1.12f; c.cabYBot = 1.24f; c.cabYTop = 1.94f; c.cabWBot = 0.98f; c.cabWTop = 0.86f;
        c.hoodCrown = 0.05f; c.isPickup = true; c.hasPushBar = true;
        c.stations = {
            {-2.75f, 0.40f, 1.18f, 1.22f, 0.96f, 1.04f, 0.98f, 0.0f},
            {-2.10f, 0.38f, 1.20f, 1.24f, 0.98f, 1.06f, 0.98f, 0.0f},
            {-1.68f, 0.38f, 1.22f, 1.25f, 1.00f, 1.08f, 1.00f, 0.0f},
            {-0.55f, 0.38f, 1.22f, 1.25f, 1.00f, 1.08f, 1.00f, 0.0f},
            { 1.15f, 0.38f, 1.22f, 1.26f, 1.00f, 1.08f, 0.98f, 0.0f},
            { 1.68f, 0.39f, 1.20f, 1.24f, 1.00f, 1.08f, 0.96f, 0.0f},
            { 2.45f, 0.40f, 1.10f, 1.16f, 0.94f, 1.02f, 0.90f, 0.0f},
            { 2.75f, 0.44f, 0.98f, 1.06f, 0.88f, 0.96f, 0.84f, 0.0f}
        };
        buildSculptedCar(mb, c);
    });

    // 6. Commercial 6-Wheel Freight Box Truck (7.40m)
    allOk &= generateOne("box_truck.glb", LiveryKind::CommercialTruck, buildBoxTruck);

    // 7. Police Interceptor Cruiser (4.75m)
    allOk &= generateOne("police_car.glb", LiveryKind::PoliceInterceptor, [](GlbModelBuilder& mb) {
        CarDesign c{};
        c.halfLen = 2.38f; c.frontWheelZ = 1.38f; c.rearWheelZ = -1.38f; c.wheelR = 0.35f; c.wheelTrackX = 0.90f;
        c.cabZ0 = -1.18f; c.cabZ1 = 0.94f; c.cabYBot = 0.92f; c.cabYTop = 1.44f; c.cabWBot = 0.90f; c.cabWTop = 0.74f;
        c.hoodCrown = 0.05f; c.hasPoliceBar = true; c.hasPushBar = true; c.quadExhaust = true;
        c.stations = {
            {-2.38f, 0.25f, 0.89f, 0.96f, 0.84f, 0.94f, 0.84f, 0.0f},
            {-1.85f, 0.24f, 0.92f, 1.00f, 0.88f, 0.97f, 0.88f, 0.0f},
            {-1.38f, 0.24f, 0.94f, 1.01f, 0.90f, 0.98f, 0.90f, 0.0f},
            { 0.00f, 0.23f, 0.92f, 0.96f, 0.90f, 0.98f, 0.90f, 0.0f},
            { 0.98f, 0.23f, 0.90f, 0.95f, 0.90f, 0.98f, 0.88f, 0.0f},
            { 1.38f, 0.24f, 0.88f, 0.93f, 0.90f, 0.98f, 0.86f, 0.0f},
            { 2.10f, 0.25f, 0.78f, 0.84f, 0.84f, 0.92f, 0.78f, 0.0f},
            { 2.38f, 0.28f, 0.68f, 0.74f, 0.76f, 0.84f, 0.70f, 0.0f}
        };
        buildSculptedCar(mb, c);
    });

    // 8. Type-III EMS Rescue Ambulance (5.80m)
    allOk &= generateOne("ambulance.glb", LiveryKind::EmsAmbulance, buildAmbulance);

    // 9. Offshore Luxury Speedboat (6.60m)
    allOk &= generateOne("speedboat.glb", LiveryKind::LuxurySpeedboat, [](GlbModelBuilder& mb) { buildBoat(mb, false); });

    // 10. Harbor Police Tactical Patrol Boat (7.80m)
    allOk &= generateOne("patrol_boat.glb", LiveryKind::HarborPatrolBoat, [](GlbModelBuilder& mb) { buildBoat(mb, true); });

    // 11. Forged 5-Twin-Spoke Alloy Car Wheel (R = 0.35m, centered at 0,0,0 for live spin & steering!)
    allOk &= generateOne("car_wheel.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) { buildPbrWheel(mb, 0.35f, 0.135f, false); });

    // 12. Heavy-Duty Commercial Truck Wheel (R = 0.45m, centered at 0,0,0 for live spin & steering!)
    allOk &= generateOne("truck_wheel.glb", LiveryKind::MetallicPaint, [](GlbModelBuilder& mb) { buildPbrWheel(mb, 0.45f, 0.170f, true); });

    CoUninitialize();
    std::printf("\n=== GTIP PBR GLB Vehicle Fleet Generation %s ===\n", allOk ? "SUCCEEDED (12/12)" : "FAILED");
    return allOk ? 0 : 1;
}
