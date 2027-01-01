// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "city.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gtip {

namespace {

constexpr float PIER_DECK_Y   = 1.75f;
constexpr float BRIDGE_DECK_Y = CityWorld::GROUND_LEVEL + 7.6f; // 10.0m -> ~8.3m+ clearance above ocean waves & coastal road

// 5-band artifact-free terrain biome encoding (matches shaders/rvt_bake_tile.comp & terrain_probe.frag):
//   0.00 = seabed, 0.22 = beach sand, 0.46 = urban concrete, 0.74 = grass/forest floor, 1.00 = forest dirt trail
constexpr float kBiomeSeabed = 0.00f;
constexpr float kBiomeSand   = 0.22f;
constexpr float kBiomeUrban  = 0.46f;
constexpr float kBiomeGrass  = 0.74f;
constexpr float kBiomeDirt   = 1.00f;

// Smooth Catmull-Rom 2D spline evaluation for organic winding outskirt roads & forest dirt trails
inline Vec2 evalCatmullRom2D(const Vec2& p0, const Vec2& p1, const Vec2& p2, const Vec2& p3, float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    Vec2 r;
    r.x = 0.5f * ((2.0f * p1.x) +
                  (-p0.x + p2.x) * t +
                  (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                  (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3);
    r.y = 0.5f * ((2.0f * p1.y) +
                  (-p0.y + p2.y) * t +
                  (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                  (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3);
    return r;
}

inline std::vector<Vec2> sampleSplinePolyline(const std::vector<Vec2>& ctrl, float targetStep) {
    std::vector<Vec2> out;
    if (ctrl.size() < 2) return ctrl;
    out.push_back(ctrl.front());
    for (size_t i = 0; i + 1 < ctrl.size(); ++i) {
        Vec2 p0 = (i == 0) ? (ctrl[0] * 2.0f - ctrl[1]) : ctrl[i - 1];
        Vec2 p1 = ctrl[i];
        Vec2 p2 = ctrl[i + 1];
        Vec2 p3 = (i + 2 >= ctrl.size()) ? (ctrl.back() * 2.0f - ctrl[ctrl.size() - 2]) : ctrl[i + 2];
        float chord = (p2 - p1).length();
        int segs = std::max(2, int(std::round(chord / std::max(targetStep, 4.0f))));
        for (int s = 1; s <= segs; ++s) {
            float t = float(s) / float(segs);
            out.push_back(evalCatmullRom2D(p0, p1, p2, p3, t));
        }
    }
    return out;
}

// IEEE-754 float32 -> float16 conversion for RGBA16F GPU heightmap upload
inline uint16_t floatToHalf(float f) {
    if (!std::isfinite(f)) return 0;
    f = clampf(f, -65000.0f, 65000.0f);
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof(uint32_t));
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t  exp  = int32_t((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = x & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<uint16_t>(sign);
        mant |= 0x00800000u;
        uint32_t shift = static_cast<uint32_t>(14 - exp);
        return static_cast<uint16_t>(sign | (mant >> shift));
    }
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7BFFu);
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

// Lightweight parallel-for helper across hardware CPU cores for instant 4096x4096 generation
template <typename Fn>
void parallelForRows(int totalRows, Fn&& fn) {
    unsigned int numThreads = std::thread::hardware_concurrency();
    if (numThreads < 2u || totalRows < 64) {
        fn(0, totalRows);
        return;
    }
    // Leave 2 hardware threads free so Vulkan init / AssetPack DMA & Audio init never starve during overlapped startup!
    unsigned int budget = (numThreads > 4u) ? (numThreads - 2u) : (numThreads - 1u);
    numThreads = std::min(budget, 10u);
    std::vector<std::thread> workers;
    workers.reserve(numThreads);
    int chunk = (totalRows + int(numThreads) - 1) / int(numThreads);
    for (unsigned int t = 0; t < numThreads; ++t) {
        int r0 = int(t) * chunk;
        int r1 = std::min(totalRows, r0 + chunk);
        if (r0 >= r1) break;
        workers.emplace_back([&, r0, r1]() { fn(r0, r1); });
    }
    for (auto& w : workers) w.join();
}

// Deterministic smooth 2D value noise & multi-octave FBM for rich coastal topography
inline float hash2D(int x, int z, uint32_t seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u
               + static_cast<uint32_t>(z) * 668265263u
               + seed * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0x00FFFFFFu) / float(0x01000000u);
}

inline float valueNoise2D(float x, float z, uint32_t seed) {
    int ix = int(std::floor(x));
    int iz = int(std::floor(z));
    float fx = x - float(ix);
    float fz = z - float(iz);
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uz = fz * fz * (3.0f - 2.0f * fz);
    float a = hash2D(ix,     iz,     seed);
    float b = hash2D(ix + 1, iz,     seed);
    float c = hash2D(ix,     iz + 1, seed);
    float d = hash2D(ix + 1, iz + 1, seed);
    return lerpf(lerpf(a, b, ux), lerpf(c, d, ux), uz);
}

inline float terrainFbm(float x, float z, uint32_t seed, int octaves = 5) {
    float sum = 0.0f;
    float amp = 0.5f;
    float norm = 0.0f;
    float px = x;
    float pz = z;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * valueNoise2D(px, pz, seed + static_cast<uint32_t>(i) * 97u);
        norm += amp;
        float nx = 0.80f * px + 0.60f * pz + 17.3f;
        float nz = -0.60f * px + 0.80f * pz - 11.7f;
        px = nx * 2.02f;
        pz = nz * 2.02f;
        amp *= 0.5f;
    }
    return (norm > 0.0f) ? (sum / norm) : 0.0f;
}

inline float terrainRidgedFbm(float x, float z, uint32_t seed, int octaves = 4) {
    float sum = 0.0f;
    float amp = 0.55f;
    float norm = 0.0f;
    float px = x;
    float pz = z;
    for (int i = 0; i < octaves; ++i) {
        float n = valueNoise2D(px, pz, seed + 511u + static_cast<uint32_t>(i) * 131u);
        float ridge = 1.0f - std::abs(n * 2.0f - 1.0f);
        ridge = ridge * ridge;
        sum += amp * ridge;
        norm += amp;
        float nx = 0.78f * px - 0.62f * pz - 9.1f;
        float nz = 0.62f * px + 0.78f * pz + 23.4f;
        px = nx * 2.05f;
        pz = nz * 2.05f;
        amp *= 0.48f;
    }
    return (norm > 0.0f) ? (sum / norm) : 0.0f;
}

// Complete quadtree level offset: sum_{k=0..level-1} 4^k = (4^level - 1) / 3
inline int quadtreeLevelOffset(int level) {
    return ((1 << (2 * level)) - 1) / 3;
}

inline int quadtreeTotalNodes(int maxLevel) {
    return quadtreeLevelOffset(maxLevel + 1);
}

inline int quadtreeNodeIndex(int level, int x, int z) {
    return quadtreeLevelOffset(level) + (z << level) + x;
}

// Exact C1-continuous Hermite road elevation profile between two flat intersections (zero crest kinks!)
inline float evalRoadHermite(float ha, float hb, float s) {
    s = clampf(s, 0.0f, 1.0f);
    float h = s * s * (3.0f - 2.0f * s);
    return lerpf(ha, hb, h);
}

struct PierSpec {
    float minX, maxX;
    float minZ, maxZ;
    bool alongZ;
    float rampOrigin;
};

constexpr std::array<PierSpec, 6> kPiers = {{
    { -69.2f, -62.8f, 182.0f, 232.0f, true,  182.0f },
    {  -9.2f,  -2.8f, 182.0f, 232.0f, true,  182.0f },
    {  54.8f,  61.2f, 182.0f, 232.0f, true,  182.0f },
    { 118.8f, 125.2f, 182.0f, 232.0f, true,  182.0f },
    {-112.0f, -64.0f, 292.8f, 299.2f, false, -112.0f },
    {-112.0f, -64.0f, 380.8f, 387.2f, false, -112.0f }
}};

inline bool pointOnPier(float x, float z, float* outHeight = nullptr) {
    for (const auto& p : kPiers) {
        if (x >= p.minX && x <= p.maxX && z >= p.minZ && z <= p.maxZ) {
            if (outHeight) {
                float d = p.alongZ ? (z - p.rampOrigin) : (x - p.rampOrigin);
                float t = clampf(d / 6.0f, 0.0f, 1.0f);
                *outHeight = lerpf(CityWorld::GROUND_LEVEL, PIER_DECK_Y, t);
            }
            return true;
        }
    }
    return false;
}

inline float sminPoly(float a, float b, float k) {
    float h = clampf(0.5f + 0.5f * (b - a) / std::max(k, 1e-4f), 0.0f, 1.0f);
    return lerpf(b, a, h) - k * h * (1.0f - h);
}

inline float smaxPoly(float a, float b, float k) {
    return -sminPoly(-a, -b, k);
}

inline float evaluateSolidLandSignedDist(float x, float z) {
    // 1. Natural Curved Organic Coastal Island Envelope (rounded superellipse + sweeping headlands & sandy coves!)
    //    Eliminates boxy 90-degree square island corners while keeping all districts, winding roads,
    //    Amusement Park, School, Zoo, Forest & Graveyard safely inland on dry ground!
    constexpr float cx = 0.0f;
    constexpr float cz = -35.0f;
    constexpr float rx = 742.0f;
    constexpr float rz = 708.0f;
    constexpr float p  = 3.35f;

    const float dx = x - cx;
    const float dz = z - cz;
    const float nx = std::abs(dx) / rx;
    const float nz = std::abs(dz) / rz;
    const float normP = std::pow(std::pow(nx, p) + std::pow(nz, p), 1.0f / p);

    const float ang = std::atan2(dz, dx);
    // Multi-frequency sweeping coastal bays, peninsulas, coves & rocky promontories
    const float bayMod = std::sin(ang * 3.0f + 0.62f) * 32.0f
                       + std::cos(ang * 5.0f - 0.88f) * 22.0f
                       + std::sin(ang * 8.0f + 1.35f) * 13.0f
                       + std::cos(ang * 13.0f + 0.25f) * 6.0f;
    const float shoreNoise = std::sin(x * 0.013f + z * 0.008f) * 13.0f
                           + std::cos(x * 0.009f - z * 0.014f) * 11.0f
                           + std::sin((x - z) * 0.022f) * 4.5f;

    float outerDist = (1.0f - normP) * 685.0f + bayMod + shoreNoise;

    // 2. Naturally Curved Harbor Bay (crisp straight concrete quay right where the 6 working piers attach,
    //    smoothly rounded inner harbor corners, and a gently flaring crescent harbor entrance south of z=415!)
    const float mouthFlare = smoothstep(415.0f, 640.0f, z);
    const float bayWaveW   = std::sin(z * 0.018f + 0.6f) * 9.0f * smoothstep(405.0f, 520.0f, z);
    const float bayWaveE   = std::cos(z * 0.016f - 0.4f) * 10.0f * smoothstep(355.0f, 510.0f, z);
    const float bayMinX    = -112.0f - mouthFlare * 26.0f + bayWaveW;
    const float bayMaxX    =  188.0f + mouthFlare * 28.0f + bayWaveE;
    const float bayMinZ    =  182.0f;

    // Smoothly rounded inner Harbor Bay SDF (24m corner fillets eliminate harsh 90-degree box cutouts!)
    const float inBayX = std::min(x - bayMinX, bayMaxX - x);
    const float inBayZ = z - bayMinZ;
    const float inBay  = sminPoly(inBayX, inBayZ, 24.0f);

    // 3. East Shipping Strait (straight & clean under Twin Arch Bridges x in [245..465],
    //    gently curving & widening into a natural coastal strait east of x > 465!)
    const float eastFlare  = smoothstep(455.0f, 690.0f, x);
    const float chanCurve  = std::sin((x - 455.0f) * 0.014f) * 14.0f * eastFlare;
    const float chanMinZ   = 234.0f - eastFlare * 22.0f + chanCurve;
    const float chanMaxZ   = 342.0f + eastFlare * 24.0f + chanCurve;
    const float inChanX    = x - 180.0f;
    const float inChanZ    = std::min(z - chanMinZ, chanMaxZ - z);
    const float inChannel  = sminPoly(inChanX, inChanZ, 20.0f);

    // Smooth union of Harbor Bay and East Shipping Strait (18m rounded channel mouth!)
    const float carvedWater = smaxPoly(inBay, inChannel, 18.0f);
    const float mainIslandSD = std::min(outerDist, -carvedWater);

    // 4. Offshore Volcanic Island ("Mount GTIP") off the North End of the City (45, -892)!
    //    Separated from the northern Whispering Pines Forest coastline by a ~46m deep ocean strait,
    //    with a jagged craggy basalt shoreline staying safely inside the [-1000, +1000] CDLOD heightmap!
    const float vdx = x - 45.0f;
    const float vdz = z - (-892.0f);
    const float vDist = std::sqrt(vdx * vdx + vdz * vdz);
    const float vAng = std::atan2(vdz, vdx);
    const float vCoastR = 88.0f
                        + std::sin(vAng * 3.0f + 0.45f) * 9.0f
                        + std::cos(vAng * 5.0f - 0.72f) * 6.0f
                        + std::sin(vAng * 9.0f + 1.15f) * 3.2f;
    const float volcanoIslandSD = vCoastR - vDist;

    // 5. Offshore Western Desert Island ("Sun-Cursed Dunes & Haunted Pyramid") at (-892, 120)!
    //    Separated from the western mainland shoreline by a scenic ~72m deep ocean strait,
    //    staying safely inside the [-1000, +1000] CDLOD heightmap!
    const float ddx = x - (-892.0f);
    const float ddz = z - 120.0f;
    const float dDist = std::sqrt(ddx * ddx + ddz * ddz);
    const float dAng = std::atan2(ddz, ddx);
    const float dCoastR = 86.0f
                        + std::sin(dAng * 3.0f - 0.55f) * 7.5f
                        + std::cos(dAng * 5.0f + 0.80f) * 4.5f
                        + std::sin(dAng * 7.0f - 0.30f) * 2.4f;
    const float desertIslandSD = dCoastR - dDist;

    // 6. Larger Offshore Eastern Snow & Ice Island ("Frostpeak Glacier") at (+1015, 95)!
    //    Opposite side of the city from the Western Desert Pyramid Island, larger glacial footprint (r ~ 138m),
    //    separated from the eastern mainland shoreline by a ~90m deep icy ocean strait!
    const float sdx = x - 1015.0f;
    const float sdz = z - 95.0f;
    const float sDist = std::sqrt(sdx * sdx + sdz * sdz);
    const float sAng = std::atan2(sdz, sdx);
    const float sCoastR = 138.0f
                        + std::sin(sAng * 3.0f + 0.72f) * 12.0f
                        + std::cos(sAng * 5.0f - 0.48f) * 8.0f
                        + std::sin(sAng * 8.0f + 1.25f) * 4.2f;
    const float snowIslandSD = sCoastR - sDist;

    // 7. Big Offshore Southern Rainforest Island ("Emerald Monsoon Isle") at (+120, +985)!
    //    Lush 304m-wide tropical jungle island (r ~ 152m) directly South across Harbor Bay,
    //    crowned by the Jungle Palace of the Giant Pink King Tiger and perpetually drenched in monsoon rain!
    const float rdx = x - 120.0f;
    const float rdz = z - 985.0f;
    const float rDist = std::sqrt(rdx * rdx + rdz * rdz);
    const float rAng = std::atan2(rdz, rdx);
    const float rCoastR = 152.0f
                        + std::sin(rAng * 3.0f - 0.85f) * 14.0f
                        + std::cos(rAng * 5.0f + 0.62f) * 9.0f
                        + std::sin(rAng * 8.0f - 1.10f) * 4.8f;
    const float rainforestIslandSD = rCoastR - rDist;

    // 8. Offshore Northern Prehistoric Jungle Island ("Dinosaur Island") at (+308, -896) right near Volcano Island!
    //    Lush tropical prehistoric jungle island (r ~ 132m) separated from Mount GTIP Volcano by a scenic ~43m strait
    //    and from the northern Whispering Pines coastline by a ~74m strait, safely inside [-1200, +1200]!
    const float ndx = x - 308.0f;
    const float ndz = z - (-896.0f);
    const float nDist = std::sqrt(ndx * ndx + ndz * ndz);
    const float nAng = std::atan2(ndz, ndx);
    const float nCoastR = 132.0f
                        + std::sin(nAng * 3.0f + 0.55f) * 12.0f
                        + std::cos(nAng * 5.0f - 0.78f) * 8.0f
                        + std::sin(nAng * 8.0f + 0.92f) * 4.2f;
    const float dinoIslandSD = nCoastR - nDist;

    return std::max(std::max(std::max(std::max(std::max(mainIslandSD, volcanoIslandSD), desertIslandSD), snowIslandSD), rainforestIslandSD), dinoIslandSD);
}

struct Rng {
    uint32_t state;
    explicit Rng(uint32_t s) : state(s ? s : 2026u) {}
    uint32_t nextU32() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float next01() {
        return float(nextU32() & 0x00FFFFFFu) / float(0x01000000u);
    }
    float range(float lo, float hi) {
        return lo + (hi - lo) * next01();
    }
};

RenderInstance makeStaticInst(MeshID mesh, const Mat4& model, const Vec3& tint,
                              MaterialType mat, float rough, float metal, float emissive = 0.0f,
                              bool castShadow = true) {
    RenderInstance inst;
    inst.mesh       = mesh;
    inst.model      = model;
    inst.prevModel  = model;
    inst.albedoTint = Vec4(tint.x, tint.y, tint.z, -1.0f);
    inst.pbrParams  = Vec4(rough, metal, emissive, static_cast<float>(mat));
    inst.animParams = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
    inst.castShadow = castShadow;
    return inst;
}

struct StoreBlueprint {
    int bx;
    int bz;
    const char* name;
    StoreType type;
    float offsetX;
    float offsetZ;
    float facingYaw;
    float width;
    float height;
    float depth;
    int maxLoot;
    int wantedStars;
    Vec3 buildingTint;
    Vec3 neonColor;
};

constexpr std::array<StoreBlueprint, 12> kStoreBlueprints = {{
    {  1,  0, "FEDERAL IP RESERVE BANK", StoreType::Bank,         -11.0f,  0.0f, -HALF_PI, 28.0f, 17.0f, 22.0f, 30000, 4, {0.96f, 0.94f, 0.90f}, {1.00f, 0.80f, 0.28f} },
    { -3,  1, "METRO TRUST BANK",        StoreType::Bank,           0.0f, 11.0f,  0.0f,    28.0f, 16.5f, 22.0f, 26000, 4, {0.94f, 0.93f, 0.90f}, {1.00f, 0.78f, 0.25f} },
    {  2,  1, "HARBOR CAPITAL BANK",     StoreType::Bank,           0.0f, 11.0f,  0.0f,    28.0f, 17.5f, 22.0f, 32000, 4, {0.95f, 0.94f, 0.92f}, {0.96f, 0.82f, 0.34f} },
    { -1,  1, "VANDERBILT DIAMONDS",     StoreType::JewelryStore,   0.0f,-13.0f,  PI,      22.0f, 11.5f, 18.0f, 20000, 3, {0.98f, 0.96f, 0.94f}, {0.35f, 0.86f, 1.00f} },
    {  0, -2, "CROWN JEWELERS",          StoreType::JewelryStore,   0.0f, 13.0f,  0.0f,    22.0f, 11.5f, 18.0f, 18000, 3, {0.96f, 0.94f, 0.92f}, {1.00f, 0.72f, 0.32f} },
    {  2, -1, "APEX LUXURY WATCHES",     StoreType::JewelryStore, -13.0f,  0.0f, -HALF_PI, 22.0f, 12.0f, 18.0f, 22000, 3, {0.95f, 0.95f, 0.96f}, {0.42f, 0.92f, 1.00f} },
    {  0,  1, "DOWNTOWN EXPRESS",        StoreType::GeneralStore, -10.0f,-14.0f,  PI,      16.0f,  8.5f, 15.0f,  4500, 2, {0.96f, 0.90f, 0.84f}, {0.22f, 0.98f, 0.48f} },
    {  1,  1, "PIER MARKET",             StoreType::GeneralStore,   0.0f, 14.0f,  0.0f,    17.0f,  8.5f, 15.0f,  4200, 2, {0.95f, 0.92f, 0.86f}, {0.28f, 0.90f, 1.00f} },
    { -3,  0, "MIDTOWN BODEGA",          StoreType::GeneralStore,   0.0f,-14.0f,  PI,      16.0f,  8.5f, 15.0f,  3800, 2, {0.94f, 0.88f, 0.82f}, {1.00f, 0.56f, 0.18f} },
    { -1, -2, "GRAND AVE CAFE",          StoreType::GeneralStore,   0.0f, 14.0f,  0.0f,    16.0f,  8.5f, 15.0f,  4000, 2, {0.96f, 0.92f, 0.88f}, {1.00f, 0.42f, 0.62f} },
    {  3,  0, "BAYSIDE LIQUOR & DELI",   StoreType::GeneralStore, -14.0f,  0.0f, -HALF_PI, 16.0f,  8.5f, 15.0f,  3600, 2, {0.92f, 0.88f, 0.84f}, {0.96f, 0.84f, 0.24f} },
    {  1, -3, "COASTLINE MART",          StoreType::GeneralStore,   0.0f, 14.0f,  0.0f,    16.0f,  8.5f, 15.0f,  4000, 2, {0.94f, 0.92f, 0.88f}, {0.24f, 0.96f, 0.56f} }
}};

struct PendingBuilding {
    MeshID mesh = MeshID::MidriseBuilding;
    float cx = 0.0f;
    float cz = 0.0f;
    float padY = CityWorld::GROUND_LEVEL;
    float yaw = 0.0f;
    float w = 20.0f;
    float h = 20.0f;
    float d = 20.0f;
    Vec3 tint{1.0f, 1.0f, 1.0f};
    MaterialType mat = MaterialType::Concrete;
    float rough = 0.5f;
    float metal = 0.0f;
    float emissive = 0.0f;
    DistrictType dist = DistrictType::Downtown;
    bool addPlinth = true;
    float colliderScale = 0.48f;
    const StoreBlueprint* storeBp = nullptr;
};

struct PendingCrateStack {
    float px = 0.0f;
    float pz = 0.0f;
    float padY = CityWorld::GROUND_LEVEL;
    int stackH = 1;
    std::array<Vec3, 2> colors{};
    DistrictType dist = DistrictType::IndustrialDocks;
};

struct PendingPark {
    float cx = 0.0f;
    float cz = 0.0f;
    float padY = CityWorld::GROUND_LEVEL;
    DistrictType dist = DistrictType::Midtown;
};

struct PendingProp {
    enum class Kind : uint8_t { Tree, Palm, Pine, Willow, Birch, Cypress, Blossom, Bush, Bench, TrashBin, Boulder };
    Kind kind = Kind::Tree;
    float x = 0.0f;
    float z = 0.0f;
    float scale = 1.0f;
    float yaw = 0.0f;
    float gVar = 1.0f;
    uint8_t colorVariant = 0;
};

struct PendingEnterable {
    const char* name = "VAULT HALL";
    float cx = 0.0f;
    float cz = 0.0f;
    float padY = CityWorld::GROUND_LEVEL;
    float w = 24.0f;
    float h = 10.5f;
    float d = 24.0f;
    int guardCount = 4;
    Vec3 tint{0.92f, 0.90f, 0.86f};
    Vec3 neonColor{1.00f, 0.78f, 0.22f};
};

struct FrustumPlanes {
    std::array<Vec4, 6> p{};
    void fromViewProj(const Mat4& vp) {
        auto row = [&](int r) -> Vec4 {
            return {vp.m[r], vp.m[4 + r], vp.m[8 + r], vp.m[12 + r]};
        };
        Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
        p[0] = r3 + r0; // Left
        p[1] = r3 - r0; // Right
        p[2] = r3 + r1; // Bottom
        p[3] = r3 - r1; // Top
        p[4] = r2;      // Near (Vulkan [0,1] depth)
        p[5] = r3 - r2; // Far
        for (auto& pl : p) {
            float l = std::sqrt(pl.x * pl.x + pl.y * pl.y + pl.z * pl.z);
            if (l > 1e-6f) {
                pl.x /= l; pl.y /= l; pl.z /= l; pl.w /= l;
            }
        }
    }
    bool intersectsAABB(float minX, float minY, float minZ, float maxX, float maxY, float maxZ) const {
        for (const auto& pl : p) {
            float px = (pl.x >= 0.0f) ? maxX : minX;
            float py = (pl.y >= 0.0f) ? maxY : minY;
            float pz = (pl.z >= 0.0f) ? maxZ : minZ;
            if (pl.x * px + pl.y * py + pl.z * pz + pl.w < 0.0f) {
                return false;
            }
        }
        return true;
    }
};

} // namespace

// ============================================================================
// Heightmap Sampling, Terrain Queries & 8-Level Error/Footprint CDLOD Quadtree
// ============================================================================
float CityWorld::sampleHeightGridBilinear(const std::vector<float>& grid, float x, float z) const {
    if (grid.empty()) return GROUND_LEVEL;
    float fx = ((x - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES) - 0.5f;
    float fz = ((z - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES) - 0.5f;
    fx = clampf(fx, 0.0f, float(HEIGHTMAP_RES - 1));
    fz = clampf(fz, 0.0f, float(HEIGHTMAP_RES - 1));

    int x0 = int(std::floor(fx));
    int z0 = int(std::floor(fz));
    int x1 = std::min(x0 + 1, HEIGHTMAP_RES - 1);
    int z1 = std::min(z0 + 1, HEIGHTMAP_RES - 1);
    float tx = fx - float(x0);
    float tz = fz - float(z0);

    float h00 = grid[size_t(z0) * HEIGHTMAP_RES + size_t(x0)];
    float h10 = grid[size_t(z0) * HEIGHTMAP_RES + size_t(x1)];
    float h01 = grid[size_t(z1) * HEIGHTMAP_RES + size_t(x0)];
    float h11 = grid[size_t(z1) * HEIGHTMAP_RES + size_t(x1)];
    return lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);
}

bool CityWorld::sampleExtraPier(float x, float z, float* outHeight) const {
    for (const auto& ep : m_extraPiers) {
        if (x >= ep.minX && x <= ep.maxX && z >= ep.minZ && z <= ep.maxZ) {
            if (outHeight) {
                float t = clampf((z - ep.minZ) / std::max(ep.rampLen, 1.0f), 0.0f, 1.0f);
                *outHeight = lerpf(ep.startY, ep.deckY, t);
            }
            return true;
        }
    }
    return false;
}

bool CityWorld::isWater(float x, float z) const {
    if (pointOnPier(x, z) || sampleExtraPier(x, z)) return false;
    return evaluateSolidLandSignedDist(x, z) < 0.0f;
}

float CityWorld::getGroundHeight(float x, float z) const {
    float pierH = 0.0f;
    if (pointOnPier(x, z, &pierH) || sampleExtraPier(x, z, &pierH)) {
        return pierH;
    }
    if (!m_physHeightmap.empty()) {
        return sampleHeightGridBilinear(m_physHeightmap, x, z);
    }
    if (!m_heightmap.empty()) {
        return sampleHeightGridBilinear(m_heightmap, x, z);
    }

    float sd = evaluateSolidLandSignedDist(x, z);
    if (sd < 0.0f) {
        float distOut = -sd;
        float harborDepth = -lerpf(1.2f, 6.5f, smoothstep(0.0f, 18.0f, distOut));
        float oceanExtra  = -lerpf(0.0f, 9.5f, smoothstep(45.0f, 260.0f, distOut));
        return harborDepth + oceanExtra;
    }
    return GROUND_LEVEL;
}

Vec3 CityWorld::getGroundNormal(float x, float z) const {
    if (pointOnPier(x, z) || sampleExtraPier(x, z)) return {0.0f, 1.0f, 0.0f};
    const auto& grid = !m_physHeightmap.empty() ? m_physHeightmap : m_heightmap;
    if (grid.empty()) return {0.0f, 1.0f, 0.0f};
    constexpr float eps = 1.2f;
    float hL = sampleHeightGridBilinear(grid, x - eps, z);
    float hR = sampleHeightGridBilinear(grid, x + eps, z);
    float hD = sampleHeightGridBilinear(grid, x, z - eps);
    float hU = sampleHeightGridBilinear(grid, x, z + eps);
    Vec3 n{-(hR - hL) / (2.0f * eps), 1.0f, -(hU - hD) / (2.0f * eps)};
    return normalize(n);
}

bool CityWorld::sampleBridgeSurface(float x, float z, float& outY, Vec3* outNormal) const {
    for (const auto& b : m_bridges) {
        const float crossCoord = b.alongX ? z : x;
        const float axisCoord  = b.alongX ? x : z;
        if (std::abs(crossCoord - b.centerX) > b.halfWidth) continue;
        if (axisCoord < b.northStartZ || axisCoord > b.southEndZ) continue;

        if (axisCoord < b.spanMinZ) {
            float rampLen = b.spanMinZ - b.northStartZ;
            float t = clampf((axisCoord - b.northStartZ) / rampLen, 0.0f, 1.0f);
            outY = lerpf(b.hNorth, b.deckY, t);
            if (outNormal) {
                float slope = (b.deckY - b.hNorth) / rampLen;
                *outNormal = b.alongX ? normalize(Vec3{-slope, 1.0f, 0.0f}) : normalize(Vec3{0.0f, 1.0f, -slope});
            }
            return true;
        }
        if (axisCoord <= b.spanMaxZ) {
            outY = b.deckY;
            if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
            return true;
        }
        float rampLen = b.southEndZ - b.spanMaxZ;
        float t = clampf((axisCoord - b.spanMaxZ) / rampLen, 0.0f, 1.0f);
        outY = lerpf(b.deckY, b.hSouth, t);
        if (outNormal) {
            float slope = (b.hSouth - b.deckY) / rampLen;
            *outNormal = b.alongX ? normalize(Vec3{-slope, 1.0f, 0.0f}) : normalize(Vec3{0.0f, 1.0f, -slope});
        }
        return true;
    }
    return false;
}

bool CityWorld::isInsideUndergroundBase(const Vec3& p) const {
    if (!m_undergroundBase.valid) return false;
    const float lx = p.x - m_undergroundBase.baseCenter.x;
    const float lz = p.z - m_undergroundBase.baseCenter.z;
    return (std::abs(lx) <= m_undergroundBase.halfW + 1.2f) &&
           (std::abs(lz) <= m_undergroundBase.halfD + 1.2f) &&
           (p.y < m_undergroundBase.surfaceY - 2.8f) &&
           (p.y >= m_undergroundBase.baseFloorY - 2.5f);
}

bool CityWorld::isInsideCatChamber(const Vec3& p) const {
    if (!m_catTemple.valid) return false;
    const float lx = p.x - m_catTemple.chamberCenter.x;
    const float lz = p.z - m_catTemple.chamberCenter.z;
    return (std::abs(lx) <= m_catTemple.halfW + 1.2f) &&
           (std::abs(lz) <= m_catTemple.halfD + 1.2f) &&
           (p.y < m_catTemple.floorY + m_catTemple.ceilingH + 2.5f) &&
           (p.y >= m_catTemple.floorY - 2.5f);
}

bool CityWorld::isInsideSeaCave(const Vec3& p, const SeaCaveInfo** outCave) const {
    for (const auto& sc : m_seaCaves) {
        const float dx = p.x - sc.center.x;
        const float dz = p.z - sc.center.z;
        const float maxR = sc.halfW + sc.halfD + 3.0f;
        if (dx * dx + dz * dz > maxR * maxR) continue;
        if (p.y < sc.floorY - 2.0f || p.y > sc.floorY + 9.4f) continue;
        const float cY = std::cos(sc.yaw);
        const float sY = std::sin(sc.yaw);
        const float lx =  cY * dx - sY * dz;
        const float lz =  sY * dx + cY * dz;
        // Covers entire walkable cavern interior plus sandy mouth entrance threshold
        if (std::abs(lx) <= sc.halfW * 0.72f && lz >= -sc.halfD * 0.96f && lz <= sc.halfD * 1.12f) {
            if (outCave) *outCave = &sc;
            return true;
        }
    }
    return false;
}

bool CityWorld::sampleSupportSurface(float x, float z, float currentY, float& outY, Vec3* outNormal, bool* outOnBridge) const {
    if (outOnBridge) *outOnBridge = false;

    // Large Underground Secret Base Floor underneath Emerald Central Park!
    if (m_undergroundBase.valid && currentY < m_undergroundBase.surfaceY - 3.5f) {
        const float lx = x - m_undergroundBase.baseCenter.x;
        const float lz = z - m_undergroundBase.baseCenter.z;
        if (std::abs(lx) <= m_undergroundBase.halfW + 0.5f && std::abs(lz) <= m_undergroundBase.halfD + 0.5f) {
            outY = m_undergroundBase.baseFloorY + 0.16f;
            if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
            return true;
        }
    }

    // Deep Underground Evil Kitten Chamber Floor beneath the Cat Temple (-532, -48, 386)!
    if (m_catTemple.valid && currentY < m_catTemple.floorY + m_catTemple.ceilingH + 2.0f) {
        const float clx = x - m_catTemple.chamberCenter.x;
        const float clz = z - m_catTemple.chamberCenter.z;
        if (std::abs(clx) <= m_catTemple.halfW + 0.5f && std::abs(clz) <= m_catTemple.halfD + 0.5f) {
            outY = m_catTemple.floorY + 0.16f;
            if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
            return true;
        }
    }

    // Tall Whispering Pines Forest Radio Tower Observation Deck Platform!
    if (m_radioTower.valid && currentY >= m_radioTower.deckY - 1.8f) {
        const float rtx = x - m_radioTower.deckPos.x;
        const float rtz = z - m_radioTower.deckPos.z;
        if (std::abs(rtx) <= m_radioTower.deckHalfW + 0.25f && std::abs(rtz) <= m_radioTower.deckHalfW + 0.25f) {
            outY = m_radioTower.deckY;
            if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
            return true;
        }
    }

    // Floating Cloud City Walkable Sky-Plaza (high above the Eastern Meadow Field at Y = 168m!)
    if (m_cloudCity.valid && currentY >= m_cloudCity.cloudDeckY - 3.8f) {
        const float cdx = x - m_cloudCity.cloudCityCenter.x;
        const float cdz = z - m_cloudCity.cloudCityCenter.z;
        if (cdx * cdx + cdz * cdz <= (m_cloudCity.cloudCityRadius + 1.0f) * (m_cloudCity.cloudCityRadius + 1.0f)) {
            outY = m_cloudCity.cloudDeckY;
            if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
            return true;
        }
    }

    // Overhanging Coastal Sea Caves: support players & cameras cleanly on the dry sandy cavern floor
    // beneath the cliff bluff without snapping them up onto the 20m hillside overhead!
    const SeaCaveInfo* seaCave = nullptr;
    if (isInsideSeaCave({x, currentY, z}, &seaCave) && seaCave) {
        outY = seaCave->floorY + 0.122f; // Matches 0.009 * 13.5m visual sandy floor slab
        if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
        return true;
    }

    float bridgeY = 0.0f;
    Vec3 bridgeN{0.0f, 1.0f, 0.0f};
    if (sampleBridgeSurface(x, z, bridgeY, outNormal ? &bridgeN : nullptr)) {
        // Snap onto the bridge deck/ramp whenever the entity is near or above the deck,
        // while allowing cars passing East-West under the ramp overpass and boats/swimmers
        // in the channel below to pass cleanly underneath!
        if (currentY >= bridgeY - 2.0f) {
            outY = bridgeY;
            if (outNormal) *outNormal = bridgeN;
            if (outOnBridge) *outOnBridge = true;
            return true;
        }
    }

    // Walkable Grand Royal Hotel & Casino Ground Floor, Staircase & 2nd-Floor Luxury Hotel Suite Deck!
    if (m_hotelCasino.valid) {
        const float lx = x - m_hotelCasino.center.x;
        const float lz = z - m_hotelCasino.center.z;
        if (lx >= -18.70f && lx <= 18.70f && lz >= -13.10f && lz <= 12.85f) {
            const float floor1Y = m_hotelCasino.padY + 0.12f;
            const float floor2Y = m_hotelCasino.padY + 5.664f;
            // East Grand Staircase (x_norm in [+0.354..+0.460] -> lx in [+14.16..+18.40], z_norm in [-0.260..+0.340] -> lz in [-7.28..+9.52])
            if (lx >= 13.7f && lx <= 18.7f && lz >= -7.8f && lz <= 10.2f) {
                const float t = clampf((9.52f - lz) / 16.80f, 0.0f, 1.0f);
                const float stairY = lerpf(floor1Y, floor2Y, t);
                if (currentY >= stairY - 2.2f && currentY <= stairY + 2.6f) {
                    outY = stairY;
                    if (outNormal) *outNormal = normalize(Vec3{0.0f, 1.0f, 0.31f});
                    return true;
                }
            }
            if (currentY >= m_hotelCasino.padY + 3.6f) {
                // 2nd-floor suite deck & top landing (player stays cleanly on Floor 2 while casino ground floor below stays unobstructed!)
                outY = floor2Y;
                if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
                return true;
            }
            if (currentY >= m_hotelCasino.padY - 1.5f) {
                outY = floor1Y;
                if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
                return true;
            }
        }
    }

    float pierH = 0.0f;
    if (pointOnPier(x, z, &pierH) || sampleExtraPier(x, z, &pierH)) {
        outY = pierH;
        if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
        return true;
    }

    const auto& grid = !m_physHeightmap.empty() ? m_physHeightmap : m_heightmap;
    if (grid.empty()) {
        outY = GROUND_LEVEL;
        if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
        return true;
    }

    // Single bilinear lookup in m_physHeightmap (no runtime evaluateSolidLandSignedDist trig calls!)
    constexpr float kCellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);
    constexpr float kInvSpan  = float(HEIGHTMAP_RES) / TERRAIN_SPAN;
    float fx = clampf((x - TERRAIN_MIN) * kInvSpan - 0.5f, 0.0f, float(HEIGHTMAP_RES - 1));
    float fz = clampf((z - TERRAIN_MIN) * kInvSpan - 0.5f, 0.0f, float(HEIGHTMAP_RES - 1));

    int x0 = int(std::floor(fx));
    int z0 = int(std::floor(fz));
    int x1 = std::min(x0 + 1, HEIGHTMAP_RES - 1);
    int z1 = std::min(z0 + 1, HEIGHTMAP_RES - 1);
    float tx = fx - float(x0);
    float tz = fz - float(z0);

    const size_t row0 = size_t(z0) * HEIGHTMAP_RES;
    const size_t row1 = size_t(z1) * HEIGHTMAP_RES;
    float h00 = grid[row0 + size_t(x0)];
    float h10 = grid[row0 + size_t(x1)];
    float h01 = grid[row1 + size_t(x0)];
    float h11 = grid[row1 + size_t(x1)];
    float h = lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);

    if (h < WATER_LEVEL - 1.2f) {
        outY = h;
        if (outNormal) *outNormal = Vec3{0.0f, 1.0f, 0.0f};
        return false;
    }

    outY = std::max(0.05f, h);

    // Elevate smoothly onto exact visual walk-in interior floor slabs (houses, towers, stores, school, caves, beach bar, halls!)
    bool onInteriorFloor = false;
    for (const auto& ib : m_allBuildingInteriors) {
        if (std::abs(x - ib.center.x) > ib.maxRadius || std::abs(z - ib.center.z) > ib.maxRadius) continue;
        if (currentY < ib.floorY - 1.5f || currentY > ib.floorTopY + 1.8f) continue;
        const float dx = x - ib.center.x;
        const float dz = z - ib.center.z;
        const float lx =  ib.cosYaw * dx - ib.sinYaw * dz;
        const float lz =  ib.sinYaw * dx + ib.cosYaw * dz;
        if (std::abs(lx) <= ib.halfW && std::abs(lz) <= ib.halfD) {
            if (ib.floorTopY > outY) {
                outY = ib.floorTopY;
                onInteriorFloor = true;
            }
            break;
        }
    }

    if (outNormal) {
        if (onInteriorFloor) {
            *outNormal = Vec3{0.0f, 1.0f, 0.0f};
        } else {
            // Compute normal directly from surrounding heightmap texels without calling pointOnPier again
            int xm = std::max(x0 - 2, 0);
            int xp = std::min(x1 + 2, HEIGHTMAP_RES - 1);
            int zm = std::max(z0 - 2, 0);
            int zp = std::min(z1 + 2, HEIGHTMAP_RES - 1);
            float dxSpan = std::max(float(xp - xm) * kCellSize, kCellSize);
            float dzSpan = std::max(float(zp - zm) * kCellSize, kCellSize);
            float hL = grid[row0 + size_t(xm)];
            float hR = grid[row0 + size_t(xp)];
            float hD = grid[size_t(zm) * HEIGHTMAP_RES + size_t(x0)];
            float hU = grid[size_t(zp) * HEIGHTMAP_RES + size_t(x0)];
            *outNormal = normalize(Vec3{-(hR - hL) / dxSpan, 1.0f, -(hU - hD) / dzSpan});
        }
    }
    return true;
}

float CityWorld::getWaterDepth(float x, float z) const {
    float h = getGroundHeight(x, z);
    return h < WATER_LEVEL ? (WATER_LEVEL - h) : 0.0f;
}

DistrictType CityWorld::getDistrict(float x, float z) const {
    if (isWater(x, z)) return DistrictType::Ocean;
    if (x >= -364.0f && x <= -150.0f && z >= 462.0f && z <= 622.0f) return DistrictType::AmusementPark;
    if (x >= 0.0f && x <= 72.0f && z >= -216.0f && z <= -144.0f) return DistrictType::Hospital;
    if (x >= -368.0f && x <= -268.0f && z >= -322.0f && z <= -238.0f) return DistrictType::Graveyard;
    if (x >= -216.0f && x <= -72.0f && z >= -144.0f && z <= 0.0f) return DistrictType::CentralPark;
    if (x >= 144.0f && x <= 360.0f && z >= -288.0f && z <= -72.0f) return DistrictType::Zoo;
    if (x > 175.0f && z > 335.0f) return DistrictType::BeachCoast;
    if (x < -645.0f || x > 645.0f || z < -665.0f || z > 580.0f) return DistrictType::BeachCoast;
    if (z < -360.0f || (x < -360.0f && z < 144.0f)) return DistrictType::PineForest;
    if (x >= -128.0f && x <= 252.0f && z >= 136.0f && z <= 242.0f) return DistrictType::HarborMarina;
    if (x < -108.0f && z >= 136.0f) return DistrictType::IndustrialDocks;
    if (x >= -216.0f && x <= 216.0f && z >= -216.0f && z < 136.0f) return DistrictType::Downtown;
    if (z < -252.0f || (x < -288.0f && z < 136.0f)) return DistrictType::ResidentialHills;
    return DistrictType::Midtown;
}

void CityWorld::buildBaseHeightmap(uint32_t seed) {
    const size_t totalTexels = size_t(HEIGHTMAP_RES) * size_t(HEIGHTMAP_RES);
    m_heightmap.assign(totalTexels, GROUND_LEVEL);
    m_biomeMap.assign(totalTexels, kBiomeUrban);
    m_featureMask.assign(totalTexels, 0u);
    m_roadSurfaceMap.assign(totalTexels, 0.0f);
    m_roadWeightMap.assign(totalTexels, 0.0f);

    // Step 1: Evaluate smooth macro topography on a 513x513 coarse grid (~5ms)
    constexpr int COARSE_N = 513;
    std::vector<float> coarseH(size_t(COARSE_N) * COARSE_N, GROUND_LEVEL);
    std::vector<float> coarseBiome(size_t(COARSE_N) * COARSE_N, kBiomeUrban);

    parallelForRows(COARSE_N, [&](int r0, int r1) {
        for (int iz = r0; iz < r1; ++iz) {
            float wz = TERRAIN_MIN + (float(iz) / float(COARSE_N - 1)) * TERRAIN_SPAN;
            for (int ix = 0; ix < COARSE_N; ++ix) {
                float wx = TERRAIN_MIN + (float(ix) / float(COARSE_N - 1)) * TERRAIN_SPAN;
                size_t idx = size_t(iz) * COARSE_N + size_t(ix);

                float sd = evaluateSolidLandSignedDist(wx, wz);
                if (sd < 0.0f) {
                    float distOut = -sd;
                    float harborDepth = -lerpf(1.1f, 6.5f, smoothstep(0.0f, 18.0f, distOut));
                    float oceanExtra  = -lerpf(0.0f, 9.5f, smoothstep(45.0f, 260.0f, distOut));
                    float seabedRipple = (terrainFbm(wx * 0.015f, wz * 0.015f, seed + 17u, 3) - 0.5f) * 1.4f;
                    coarseH[idx] = harborDepth + oceanExtra + seabedRipple * smoothstep(2.0f, 25.0f, distOut);
                    coarseBiome[idx] = 0.0f;
                    continue;
                }

                // Offshore Northern Volcanic Island ("Mount GTIP" at 45, -892):
                // Steep ridged dark-basalt stratovolcano rising to a 114m serrated rim + sunken 86m molten caldera!
                {
                    const float vdx = wx - 45.0f;
                    const float vdz = wz - (-892.0f);
                    const float vDist = std::sqrt(vdx * vdx + vdz * vdz);
                    if (vDist < 112.0f) {
                        const float vAng = std::atan2(vdz, vdx);
                        const float vCoastR = 88.0f
                                            + std::sin(vAng * 3.0f + 0.45f) * 9.0f
                                            + std::cos(vAng * 5.0f - 0.72f) * 6.0f
                                            + std::sin(vAng * 9.0f + 1.15f) * 3.2f;
                        const float vNorm = clampf(vDist / std::max(vCoastR, 1.0f), 0.0f, 1.0f);
                        const float vRidge = terrainRidgedFbm(wx * 0.022f, wz * 0.022f, seed + 911u, 4);
                        const float vCrag  = terrainFbm(wx * 0.055f, wz * 0.055f, seed + 977u, 3);
                        // Steep concave stratovolcano silhouette peaking at rim r = 21m
                        const float rimR = 21.0f;
                        float vh = 0.0f;
                        if (vDist >= rimR) {
                            const float flankT = clampf((vCoastR - vDist) / std::max(vCoastR - rimR, 1.0f), 0.0f, 1.0f);
                            const float coneShape = std::pow(flankT, 1.48f);
                            const float rimSerration = (std::sin(vAng * 5.0f + 0.3f) * 4.2f + std::cos(vAng * 8.0f - 0.9f) * 2.8f)
                                                     * smoothstep(0.55f, 1.0f, flankT);
                            // 3 radial lava gullies carved down the South/SE/SW faces toward the forest & city!
                            float gullyCarve = 0.0f;
                            for (float ga : {1.10f, 1.58f, 2.08f}) {
                                const float da = std::abs(std::atan2(std::sin(vAng - ga), std::cos(vAng - ga)));
                                gullyCarve += std::exp(-(da * da) / 0.018f) * 5.2f * smoothstep(0.18f, 0.85f, flankT);
                            }
                            const float beachBlendV = smoothstep(0.0f, 12.0f, vCoastR - vDist);
                            vh = lerpf(0.08f, 106.0f * coneShape + vRidge * 14.5f * flankT + (vCrag - 0.5f) * 5.0f + rimSerration - gullyCarve, beachBlendV);
                        } else {
                            // Deep sunken volcanic caldera bowl dropping to an 86m glowing magma lake floor!
                            const float rimH = 109.0f + std::sin(vAng * 5.0f + 0.3f) * 4.2f + std::cos(vAng * 8.0f - 0.9f) * 2.8f + vRidge * 6.5f;
                            const float cT = clampf(vDist / rimR, 0.0f, 1.0f);
                            vh = lerpf(85.5f + vCrag * 2.2f, rimH, cT * cT);
                        }
                        coarseH[idx] = clampf(vh, -18.0f, 136.0f);
                        coarseBiome[idx] = (vNorm > 0.86f) ? kBiomeSand : kBiomeDirt;
                        continue;
                    }
                }

                // Offshore Western Desert Island ("Haunted Pyramid Oasis" at -892, 120):
                // Golden rolling Sahara dunes ringing a flat sacred central temple plateau (y = 6.2m) + East approach ramp!
                {
                    const float ddx = wx - (-892.0f);
                    const float ddz = wz - 120.0f;
                    const float dDist = std::sqrt(ddx * ddx + ddz * ddz);
                    if (dDist < 106.0f) {
                        const float dAng = std::atan2(ddz, ddx);
                        const float dCoastR = 86.0f
                                            + std::sin(dAng * 3.0f - 0.55f) * 7.5f
                                            + std::cos(dAng * 5.0f + 0.80f) * 4.5f
                                            + std::sin(dAng * 7.0f - 0.30f) * 2.4f;
                        const float shoreT = smoothstep(0.0f, 22.0f, dCoastR - dDist);
                        // Rolling wind-swept sand dunes peaking gently at 9-12m so the 26m Haunted Pyramid dominates the skyline!
                        const float duneRing = smoothstep(28.0f, 48.0f, dDist) * (1.0f - smoothstep(66.0f, dCoastR - 6.0f, dDist));
                        const float duneWave = 0.5f + 0.5f * std::sin(wx * 0.068f - wz * 0.044f + terrainFbm(wx * 0.025f, wz * 0.025f, seed + 1231u, 3) * 3.8f);
                        const float duneFbm  = terrainFbm(wx * 0.032f, wz * 0.032f, seed + 1307u, 3);
                        float dh = lerpf(0.18f, 6.2f + duneRing * (1.8f + duneWave * 3.4f + duneFbm * 1.6f), shoreT);
                        // Smoothly flatten the central sacred pyramid courtyard (r < 34m) to y = 6.2m
                        const float plateauMask = 1.0f - smoothstep(28.0f, 40.0f, dDist);
                        dh = lerpf(dh, 6.2f, plateauMask);
                        // Gentle walkable East approach causeway (ddx in [18..76], |ddz| < 14) from eastern beach up to the Pyramid door!
                        if (ddx > 16.0f && ddx < dCoastR - 2.0f) {
                            const float pathSide = 1.0f - smoothstep(8.0f, 18.0f, std::abs(ddz));
                            const float pathRamp = lerpf(6.2f, 0.35f, smoothstep(32.0f, dCoastR - 4.0f, ddx));
                            dh = lerpf(dh, pathRamp, pathSide * 0.92f);
                        }
                        coarseH[idx] = clampf(dh, -12.0f, 24.0f);
                        coarseBiome[idx] = kBiomeSand;
                        continue;
                    }
                }

                // Larger Offshore Eastern Snow & Ice Island ("Frostpeak Glacier" at +1015, 95):
                // Sweeping snow-blanketed alpine glacier ridges encircling a flat central valley (y = 7.6m) + West approach!
                {
                    const float sdx = wx - 1015.0f;
                    const float sdz = wz - 95.0f;
                    const float sDist = std::sqrt(sdx * sdx + sdz * sdz);
                    if (sDist < 168.0f) {
                        const float sAng = std::atan2(sdz, sdx);
                        const float sCoastR = 138.0f
                                            + std::sin(sAng * 3.0f + 0.72f) * 12.0f
                                            + std::cos(sAng * 5.0f - 0.48f) * 8.0f
                                            + std::sin(sAng * 8.0f + 1.25f) * 4.2f;
                        const float shoreT = smoothstep(0.0f, 26.0f, sCoastR - sDist);
                        const float ridgeRing = smoothstep(38.0f, 76.0f, sDist) * (1.0f - smoothstep(104.0f, sCoastR - 8.0f, sDist));
                        const float glacierRidge = terrainRidgedFbm(wx * 0.018f, wz * 0.018f, seed + 1777u, 4);
                        const float snowRoll     = terrainFbm(wx * 0.028f, wz * 0.028f, seed + 1889u, 3);
                        float sh = lerpf(0.25f, 7.6f + ridgeRing * (7.5f + glacierRidge * 14.5f + snowRoll * 5.2f), shoreT);
                        // Flatten central glacial cavern courtyard (r < 42m) to y = 7.6m for the Large Icy Cave!
                        const float valleyMask = 1.0f - smoothstep(36.0f, 54.0f, sDist);
                        sh = lerpf(sh, 7.6f, valleyMask);
                        // Gentle walkable West snow approach (sdx in [-132..-22], |sdz| < 18) from west beach into the Ice Cave!
                        if (sdx < -18.0f && sdx > -(sCoastR - 2.0f)) {
                            const float pathSide = 1.0f - smoothstep(10.0f, 22.0f, std::abs(sdz));
                            const float pathRamp = lerpf(7.6f, 0.40f, smoothstep(40.0f, sCoastR - 6.0f, -sdx));
                            sh = lerpf(sh, pathRamp, pathSide * 0.92f);
                        }
                        coarseH[idx] = clampf(sh, -14.0f, 38.0f);
                        coarseBiome[idx] = kBiomeSand;
                        continue;
                    }
                }

                // Big Offshore Southern Rainforest Island ("Emerald Monsoon Isle" at +120, +985):
                // Lush tropical jungle hills ringing a flat elevated Jungle Palace terrace (y = 8.4m) + North landing trail!
                {
                    const float rdx = wx - 120.0f;
                    const float rdz = wz - 985.0f;
                    const float rDist = std::sqrt(rdx * rdx + rdz * rdz);
                    if (rDist < 184.0f) {
                        const float rAng = std::atan2(rdz, rdx);
                        const float rCoastR = 152.0f
                                            + std::sin(rAng * 3.0f - 0.85f) * 14.0f
                                            + std::cos(rAng * 5.0f + 0.62f) * 9.0f
                                            + std::sin(rAng * 8.0f - 1.10f) * 4.8f;
                        const float shoreT = smoothstep(0.0f, 28.0f, rCoastR - rDist);
                        const float hillRing = smoothstep(42.0f, 84.0f, rDist) * (1.0f - smoothstep(116.0f, rCoastR - 10.0f, rDist));
                        const float jungleRidge = terrainRidgedFbm(wx * 0.017f, wz * 0.017f, seed + 2213u, 4);
                        const float canopyRoll  = terrainFbm(wx * 0.026f, wz * 0.026f, seed + 2357u, 3);
                        float rh = lerpf(0.22f, 8.4f + hillRing * (6.8f + jungleRidge * 15.0f + canopyRoll * 5.8f), shoreT);
                        // Flatten central Jungle Palace courtyard (r < 42m around palace at (120, 992)) to y = 8.4m!
                        const float pdx = wx - 120.0f;
                        const float pdz = wz - 992.0f;
                        const float pDist = std::sqrt(pdx * pdx + pdz * pdz);
                        const float palaceFlat = 1.0f - smoothstep(34.0f, 52.0f, pDist);
                        rh = lerpf(rh, 8.4f, palaceFlat);
                        // Gentle walkable North approach trail from the northern sandy harbor beach up to the Jungle Palace!
                        if (rdz < -16.0f && rdz > -(rCoastR - 2.0f)) {
                            const float pathSide = 1.0f - smoothstep(10.0f, 24.0f, std::abs(rdx));
                            const float pathRamp = lerpf(8.4f, 0.38f, smoothstep(36.0f, rCoastR - 6.0f, -rdz));
                            rh = lerpf(rh, pathRamp, pathSide * 0.92f);
                        }
                        coarseH[idx] = clampf(rh, -14.0f, 40.0f);
                        coarseBiome[idx] = (rDist > rCoastR - 14.0f) ? kBiomeSand : kBiomeGrass;
                        continue;
                    }
                }

                // Offshore Northern Prehistoric Jungle Island ("Dinosaur Island" at +308, -896 right beside Volcano Island):
                // Lush terraced jungle ridges ringing a flat sacred central Dino Skull clearing (y = 7.4m) + West & South beach trails!
                {
                    const float ndx = wx - 308.0f;
                    const float ndz = wz - (-896.0f);
                    const float nDist = std::sqrt(ndx * ndx + ndz * ndz);
                    if (nDist < 162.0f) {
                        const float nAng = std::atan2(ndz, ndx);
                        const float nCoastR = 132.0f
                                            + std::sin(nAng * 3.0f + 0.55f) * 12.0f
                                            + std::cos(nAng * 5.0f - 0.78f) * 8.0f
                                            + std::sin(nAng * 8.0f + 0.92f) * 4.2f;
                        const float shoreT = smoothstep(0.0f, 24.0f, nCoastR - nDist);
                        const float hillRing = smoothstep(34.0f, 72.0f, nDist) * (1.0f - smoothstep(100.0f, nCoastR - 8.0f, nDist));
                        const float jungleRidge = terrainRidgedFbm(wx * 0.019f, wz * 0.019f, seed + 2903u, 4);
                        const float canopyRoll  = terrainFbm(wx * 0.028f, wz * 0.028f, seed + 3011u, 3);
                        float nh = lerpf(0.22f, 7.4f + hillRing * (6.2f + jungleRidge * 13.5f + canopyRoll * 4.8f), shoreT);
                        // Flatten central sacred Giant Dino Skull Clearing (r < 32m) cleanly to y = 7.4m!
                        const float skullFlat = 1.0f - smoothstep(26.0f, 40.0f, nDist);
                        nh = lerpf(nh, 7.4f, skullFlat);
                        // Gentle walkable West approach facing Volcano Island (ndx < -16) & South cove landing trail (ndz > 16)!
                        if (ndx < -16.0f && ndx > -(nCoastR - 2.0f)) {
                            const float pathSide = 1.0f - smoothstep(9.0f, 20.0f, std::abs(ndz));
                            const float pathRamp = lerpf(7.4f, 0.35f, smoothstep(32.0f, nCoastR - 6.0f, -ndx));
                            nh = lerpf(nh, pathRamp, pathSide * 0.90f);
                        }
                        if (ndz > 16.0f && ndz < (nCoastR - 2.0f)) {
                            const float pathSide = 1.0f - smoothstep(9.0f, 20.0f, std::abs(ndx));
                            const float pathRamp = lerpf(7.4f, 0.35f, smoothstep(32.0f, nCoastR - 6.0f, ndz));
                            nh = lerpf(nh, pathRamp, pathSide * 0.90f);
                        }
                        coarseH[idx] = clampf(nh, -14.0f, 36.0f);
                        coarseBiome[idx] = (nDist > nCoastR - 13.0f) ? kBiomeSand : kBiomeGrass;
                        continue;
                    }
                }

                float dxHarbor = std::max(0.0f, std::max(-155.0f - wx, wx - 220.0f));
                float dzHarbor = std::max(0.0f, std::max(125.0f - wz, wz - 245.0f));
                float harborMask = 1.0f - smoothstep(0.0f, 75.0f, std::sqrt(dxHarbor * dxHarbor + dzHarbor * dzHarbor));

                float dxIndQuay = std::max(0.0f, std::max(-180.0f - wx, wx - (-96.0f)));
                float dzIndQuay = std::max(0.0f, std::max(175.0f - wz, wz - 420.0f));
                float indQuayMask = 1.0f - smoothstep(0.0f, 65.0f, std::sqrt(dxIndQuay * dxIndQuay + dzIndQuay * dzIndQuay));

                float dxBridge = std::max(0.0f, std::max(245.0f - wx, wx - 475.0f));
                float dzBridge = std::max(0.0f, std::max(175.0f - wz, wz - 405.0f));
                float bridgeMask = 1.0f - smoothstep(0.0f, 60.0f, std::sqrt(dxBridge * dxBridge + dzBridge * dzBridge));

                float quayFlatten = clampf(std::max(harborMask, std::max(indQuayMask, bridgeMask)), 0.0f, 1.0f);

                float macroFbm     = terrainFbm(wx * 0.0028f, wz * 0.0028f, seed, 5);
                float urbanHillFbm = terrainFbm(wx * 0.0052f, wz * 0.0052f, seed + 151u, 4);
                float detailFbm    = terrainFbm(wx * 0.0085f, wz * 0.0085f, seed + 303u, 3);
                float ridgedHill   = terrainRidgedFbm(wx * 0.0036f, wz * 0.0036f, seed + 709u, 4);

                float northRise = smoothstep(170.0f, -490.0f, wz);
                float westRise  = smoothstep(-120.0f, -500.0f, wx) * smoothstep(220.0f, -140.0f, wz);
                float eastRidge = smoothstep(125.0f, 480.0f, wx) * smoothstep(190.0f, -260.0f, wz);

                // San Francisco / Los Santos style bold rolling hills right through Downtown & Midtown!
                float urbanRidge   = ridgedHill * 11.5f * smoothstep(175.0f, -80.0f, wz);
                float downtownRoll = (macroFbm * 15.5f + urbanHillFbm * 14.5f + detailFbm * 3.8f) * (0.58f + 0.42f * northRise)
                                   + urbanRidge;
                float hillZone = clampf(smoothstep(-135.0f, -330.0f, wz) + westRise * 0.90f, 0.0f, 1.0f);
                float hillElevation = hillZone * (22.0f + ridgedHill * 42.0f + macroFbm * 16.0f);
                float terraceElevation = eastRidge * (15.0f + macroFbm * 18.0f + ridgedHill * 14.0f);
                float sePeninsula = smoothstep(170.0f, 340.0f, wx) * smoothstep(325.0f, 460.0f, wz);
                float duneElevation = sePeninsula * (6.0f + macroFbm * 14.0f + urbanHillFbm * 6.0f);

                float inlandElev = GROUND_LEVEL + downtownRoll + hillElevation + terraceElevation + duneElevation;
                inlandElev = lerpf(inlandElev, GROUND_LEVEL + detailFbm * 0.85f, quayFlatten);

                bool nearConcreteQuay = (wx > -126.0f && wx < 200.0f && wz > 164.0f && wz < 412.0f) ||
                                        (wx > 176.0f && wx < 462.0f && wz > 220.0f && wz < 356.0f);
                // Organic curved coastal beach-to-bluff transition (varies naturally along headlands & coves!)
                float bluffVar = 34.0f + detailFbm * 22.0f;
                float beachBlend = nearConcreteQuay ? smoothstep(0.0f, 5.5f, sd) : smoothstep(0.0f, bluffVar, sd);
                float h = nearConcreteQuay
                              ? lerpf(GROUND_LEVEL - 0.15f, inlandElev, beachBlend)
                              : lerpf(0.04f, inlandElev, beachBlend);

                coarseH[idx] = clampf(h, -18.0f, 136.0f);

                // Shoreline-hugging organic biome painting (NO boxy outer sand rectangles!)
                float biome = kBiomeGrass;
                bool inDowntownUrban = (wx >= -224.0f && wx <= 224.0f && wz >= -224.0f && wz <= 185.0f) ||
                                       (wx >= -418.0f && wx <= -105.0f && wz >= 142.0f && wz <= 425.0f);
                bool inParkOrZoo = (wx >= -220.0f && wx <= -68.0f && wz >= -148.0f && wz <= 4.0f) ||
                                   (wx >= 140.0f && wx <= 364.0f && wz >= -292.0f && wz <= -68.0f);
                bool inPineForest = (wz < -355.0f) || (wx < -355.0f && wz < 145.0f);
                float sandBeltWidth = 34.0f + (detailFbm - 0.5f) * 16.0f;
                if (!nearConcreteQuay && (sd < sandBeltWidth || (wx > 175.0f && wz > 335.0f && sd < 68.0f))) {
                    biome = kBiomeSand;
                } else if (inParkOrZoo || inPineForest) {
                    biome = kBiomeGrass;
                } else if (inDowntownUrban) {
                    biome = kBiomeUrban;
                } else {
                    biome = kBiomeGrass;
                }
                coarseBiome[idx] = biome;
            }
        }
    });

    // Step 2: C1-smooth Catmull-Rom bicubic upsampling 513x513 -> 4096x4096 in parallel
    // (Eliminates 3.9m bilinear normal creases across rolling hills and forest dirt trails!)
    const float scaleToCoarse = float(COARSE_N - 1) / float(HEIGHTMAP_RES);
    const float cellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);

    auto catmull1D = [](float p0, float p1, float p2, float p3, float t) -> float {
        float t2 = t * t;
        float t3 = t2 * t;
        return 0.5f * ((2.0f * p1) +
                       (-p0 + p2) * t +
                       (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                       (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
    };

    parallelForRows(HEIGHTMAP_RES, [&](int r0, int r1) {
        for (int iz = r0; iz < r1; ++iz) {
            float fz = clampf((float(iz) + 0.5f) * scaleToCoarse, 0.0f, float(COARSE_N - 1));
            int z1 = std::min(int(std::floor(fz)), COARSE_N - 1);
            int z0 = std::max(z1 - 1, 0);
            int z2 = std::min(z1 + 1, COARSE_N - 1);
            int z3 = std::min(z1 + 2, COARSE_N - 1);
            float tz = fz - float(z1);
            float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;

            const size_t row0 = size_t(z0) * COARSE_N;
            const size_t row1 = size_t(z1) * COARSE_N;
            const size_t row2 = size_t(z2) * COARSE_N;
            const size_t row3 = size_t(z3) * COARSE_N;

            for (int ix = 0; ix < HEIGHTMAP_RES; ++ix) {
                float fx = clampf((float(ix) + 0.5f) * scaleToCoarse, 0.0f, float(COARSE_N - 1));
                int x1 = std::min(int(std::floor(fx)), COARSE_N - 1);
                int x0 = std::max(x1 - 1, 0);
                int x2 = std::min(x1 + 1, COARSE_N - 1);
                int x3 = std::min(x1 + 2, COARSE_N - 1);
                float tx = fx - float(x1);

                float rH0 = catmull1D(coarseH[row0 + x0], coarseH[row0 + x1], coarseH[row0 + x2], coarseH[row0 + x3], tx);
                float rH1 = catmull1D(coarseH[row1 + x0], coarseH[row1 + x1], coarseH[row1 + x2], coarseH[row1 + x3], tx);
                float rH2 = catmull1D(coarseH[row2 + x0], coarseH[row2 + x1], coarseH[row2 + x2], coarseH[row2 + x3], tx);
                float rH3 = catmull1D(coarseH[row3 + x0], coarseH[row3 + x1], coarseH[row3 + x2], coarseH[row3 + x3], tx);
                float h = clampf(catmull1D(rH0, rH1, rH2, rH3, tz), -18.0f, 96.0f);

                // Smooth bilinear biome mask (never overshoots [0,1] into unintended biome bands!)
                float b = lerpf(lerpf(coarseBiome[row1 + x1], coarseBiome[row1 + x2], tx),
                                lerpf(coarseBiome[row2 + x1], coarseBiome[row2 + x2], tx), tz);

                // Subtle 0.14m natural micro-undulation on grassy hills (zero on flat urban quay/water)
                if (b > 0.62f && h > 4.0f) {
                    float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                    float micro = (valueNoise2D(wx * 0.08f, wz * 0.08f, seed + 997u) - 0.5f) * 0.28f;
                    h += micro;
                }

                size_t dst = size_t(iz) * HEIGHTMAP_RES + size_t(ix);
                m_heightmap[dst] = h;
                m_biomeMap[dst]  = b;
            }
        }
    });
}

void CityWorld::smoothRoadCorridorsOnHeightmap() {
    if (m_heightmap.empty() || m_roadNodes.empty()) return;

    const float cellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);
    const float invCell  = 1.0f / cellSize;

    // Precompute smooth elevation at every road node (grid intersection or winding curve waypoint)
    std::vector<float> nodeElev(m_roadNodes.size(), GROUND_LEVEL);
    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const Vec2& p = m_roadNodes[i].pos;
        float rSample = m_roadNodes[i].isGridNode ? 8.0f : 5.5f;
        float sum = sampleHeightGridBilinear(m_heightmap, p.x, p.y) * 2.0f
                  + sampleHeightGridBilinear(m_heightmap, p.x + rSample, p.y)
                  + sampleHeightGridBilinear(m_heightmap, p.x - rSample, p.y)
                  + sampleHeightGridBilinear(m_heightmap, p.x, p.y + rSample)
                  + sampleHeightGridBilinear(m_heightmap, p.x, p.y - rSample);
        nodeElev[i] = std::max(GROUND_LEVEL, sum / 6.0f);
    }

    // Three Laplacian relaxation passes so steep hillside & winding mountain roads have silky-smooth grades
    for (int iter = 0; iter < 3; ++iter) {
        std::vector<float> nextElev = nodeElev;
        for (size_t i = 0; i < m_roadNodes.size(); ++i) {
            float selfW = m_roadNodes[i].isGridNode ? 2.5f : 1.6f;
            float sum = nodeElev[i] * selfW;
            float w = selfW;
            for (int d = 0; d < 4; ++d) {
                int nb = m_roadNodes[i].neighbors[d];
                if (nb >= 0) {
                    sum += nodeElev[size_t(nb)];
                    w += 1.0f;
                }
            }
            nextElev[i] = std::max(GROUND_LEVEL, sum / w);
        }
        nodeElev.swap(nextElev);
    }

    struct PreparedNode {
        Vec2 p;
        float hNode;
        float asphaltHalfW;
        float sidewalkOuter;
        float maxBand;
        bool isGridNode;
        int ix0, ix1, iz0, iz1;
    };
    std::vector<PreparedNode> prepNodes;
    prepNodes.reserve(m_roadNodes.size());
    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const auto& n = m_roadNodes[i];
        PreparedNode pn{};
        pn.p             = n.pos;
        pn.hNode         = nodeElev[i];
        pn.asphaltHalfW  = n.roadHalfWidth + 0.35f;
        pn.sidewalkOuter = n.isGridNode ? (n.roadHalfWidth + SIDEWALK_WIDTH + 0.35f) : (n.roadHalfWidth + 1.2f);
        pn.maxBand       = pn.sidewalkOuter + 5.5f;
        pn.isGridNode    = n.isGridNode;
        pn.ix0 = std::clamp(int(std::floor((pn.p.x - pn.maxBand - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        pn.ix1 = std::clamp(int(std::ceil((pn.p.x + pn.maxBand - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        pn.iz0 = std::clamp(int(std::floor((pn.p.y - pn.maxBand - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        pn.iz1 = std::clamp(int(std::ceil((pn.p.y + pn.maxBand - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        prepNodes.push_back(pn);
    }

    struct PreparedEdge {
        Vec2 a, dir, perp;
        float ha, hb;
        float asphaltHalfW, sidewalkOuter, maxBand;
        float startD, endD, span;
        bool hasSidewalks;
        int ix0, ix1, iz0, iz1;
    };
    std::vector<PreparedEdge> prepEdges;
    prepEdges.reserve(m_roadEdges.size());
    for (const auto& edge : m_roadEdges) {
        if (edge.u < 0 || edge.v < 0) continue;
        Vec2 a = m_roadNodes[size_t(edge.u)].pos;
        Vec2 b = m_roadNodes[size_t(edge.v)].pos;
        Vec2 ab = b - a;
        float totalLen = ab.length();
        if (totalLen <= 2.0f) continue;

        float startD = edge.isGrid ? edge.halfWidth : 0.0f;
        float endD   = edge.isGrid ? (totalLen - edge.halfWidth) : totalLen;
        if (endD <= startD + 0.5f) continue;

        PreparedEdge pe{};
        pe.a             = a;
        pe.dir           = ab / totalLen;
        pe.perp          = {-pe.dir.y, pe.dir.x};
        pe.ha            = nodeElev[size_t(edge.u)];
        pe.hb            = nodeElev[size_t(edge.v)];
        pe.asphaltHalfW  = edge.halfWidth + 0.35f;
        pe.sidewalkOuter = edge.hasSidewalks ? (edge.halfWidth + SIDEWALK_WIDTH + 0.35f) : (edge.halfWidth + 1.15f);
        pe.maxBand       = pe.sidewalkOuter + 5.5f;
        pe.startD        = startD;
        pe.endD          = endD;
        pe.span          = std::max(endD - startD, 1.0f);
        pe.hasSidewalks  = edge.hasSidewalks;

        float minX = std::min(a.x, b.x) - pe.maxBand;
        float maxX = std::max(a.x, b.x) + pe.maxBand;
        float minZ = std::min(a.y, b.y) - pe.maxBand;
        float maxZ = std::max(a.y, b.y) + pe.maxBand;
        pe.ix0 = std::clamp(int(std::floor((minX - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        pe.ix1 = std::clamp(int(std::ceil((maxX - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        pe.iz0 = std::clamp(int(std::floor((minZ - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        pe.iz1 = std::clamp(int(std::ceil((maxZ - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        prepEdges.push_back(pe);
    }

    // Parallel row-band rasterization + grading of road nodes & C1 Hermite road arms (zero data races!)
    parallelForRows(HEIGHTMAP_RES, [&](int r0, int r1) {
        const size_t bandCount = size_t(r1 - r0) * size_t(HEIGHTMAP_RES);
        std::vector<float> accumH(bandCount, 0.0f);
        std::vector<float> accumW(bandCount, 0.0f);
        std::vector<float> roadSumH(bandCount, 0.0f);
        std::vector<float> roadSumW(bandCount, 0.0f);

        // 1. Node Landings
        for (const auto& pn : prepNodes) {
            if (pn.iz1 < r0 || pn.iz0 >= r1) continue;
            int izStart = std::max(pn.iz0, r0);
            int izEnd   = std::min(pn.iz1, r1 - 1);
            for (int iz = izStart; iz <= izEnd; ++iz) {
                float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
                float az = std::abs(wz - pn.p.y);
                size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
                size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
                for (int ix = pn.ix0; ix <= pn.ix1; ++ix) {
                    float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                    float ax = std::abs(wx - pn.p.x);
                    float metric = pn.isGridNode ? std::max(ax, az) : std::sqrt(ax * ax + az * az);
                    if (metric >= pn.maxBand) continue;

                    size_t gIdx = globalRow + size_t(ix);
                    size_t lIdx = localRow  + size_t(ix);
                    if (metric <= pn.asphaltHalfW) {
                        float wCore = pn.isGridNode ? 4.0f : 2.0f;
                        roadSumH[lIdx] += pn.hNode * wCore;
                        roadSumW[lIdx] += wCore;
                        m_roadWeightMap[gIdx]  = 1.0f;
                        m_featureMask[gIdx]   |= 2u; // Road asphalt lock
                    } else {
                        float w = (metric <= pn.sidewalkOuter) ? 1.0f : (1.0f - smoothstep(pn.sidewalkOuter, pn.maxBand, metric));
                        accumH[lIdx] += pn.hNode * w;
                        accumW[lIdx] += w;
                        m_roadWeightMap[gIdx] = std::max(m_roadWeightMap[gIdx], w);
                        if (pn.isGridNode && metric <= pn.sidewalkOuter) m_featureMask[gIdx] |= 4u; // Concrete sidewalk band
                    }
                }
            }
        }

        // 2. Smooth C1 Hermite Road Arms
        for (const auto& pe : prepEdges) {
            if (pe.iz1 < r0 || pe.iz0 >= r1) continue;
            int izStart = std::max(pe.iz0, r0);
            int izEnd   = std::min(pe.iz1, r1 - 1);
            for (int iz = izStart; iz <= izEnd; ++iz) {
                float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
                size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
                size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
                for (int ix = pe.ix0; ix <= pe.ix1; ++ix) {
                    float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                    Vec2 ap{wx - pe.a.x, wz - pe.a.y};
                    float along = dot(ap, pe.dir);
                    if (along < pe.startD - 0.5f || along > pe.endD + 0.5f) continue;
                    float lat = std::abs(dot(ap, pe.perp));
                    if (lat >= pe.maxBand) continue;

                    float s = clampf((along - pe.startD) / pe.span, 0.0f, 1.0f);
                    float targetH = evalRoadHermite(pe.ha, pe.hb, s);

                    size_t gIdx = globalRow + size_t(ix);
                    size_t lIdx = localRow  + size_t(ix);
                    if (lat <= pe.asphaltHalfW && along >= pe.startD && along <= pe.endD) {
                        float wEdge = 1.0f + (1.0f - clampf(lat / pe.asphaltHalfW, 0.0f, 1.0f));
                        roadSumH[lIdx] += targetH * wEdge;
                        roadSumW[lIdx] += wEdge;
                        m_roadWeightMap[gIdx]  = 1.0f;
                        m_featureMask[gIdx]   |= 2u; // Road asphalt lock
                    } else {
                        float w = (lat <= pe.sidewalkOuter) ? 1.0f : (1.0f - smoothstep(pe.sidewalkOuter, pe.maxBand, lat));
                        accumH[lIdx] += targetH * w;
                        accumW[lIdx] += w;
                        m_roadWeightMap[gIdx] = std::max(m_roadWeightMap[gIdx], w);
                        if (pe.hasSidewalks && lat <= pe.sidewalkOuter) m_featureMask[gIdx] |= 4u; // Sidewalk band
                    }
                }
            }
        }

        // Apply paved road corridor grading onto m_heightmap for this row band
        for (int iz = r0; iz < r1; ++iz) {
            size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
            size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
            for (int ix = 0; ix < HEIGHTMAP_RES; ++ix) {
                size_t gIdx = globalRow + size_t(ix);
                if (m_heightmap[gIdx] <= 0.25f) continue; // Keep ocean seabed intact
                size_t lIdx = localRow + size_t(ix);
                if ((m_featureMask[gIdx] & 2u) && roadSumW[lIdx] > 1e-4f) {
                    float rH = roadSumH[lIdx] / roadSumW[lIdx];
                    m_roadSurfaceMap[gIdx] = rH;
                    m_heightmap[gIdx]      = rH;
                } else if (accumW[lIdx] > 1e-4f) {
                    float roadTarget = accumH[lIdx] / accumW[lIdx];
                    float blend = clampf(accumW[lIdx], 0.0f, 1.0f);
                    m_heightmap[gIdx] = lerpf(m_heightmap[gIdx], roadTarget, blend);
                    if (m_featureMask[gIdx] & 4u) {
                        m_roadSurfaceMap[gIdx] = roadTarget;
                    }
                }
            }
        }
    });

    // 3. Smooth Graded Forest Dirt Trails (packed-earth biome 1.00 + gentle hillside flattening + feature bit 8u!)
    if (!m_dirtTrails.empty()) {
        struct PreparedTrail {
            Vec2 a, ab, dir;
            float len, ha, hb;
            float trailHalfW, gradeBand;
            int ix0, ix1, iz0, iz1;
        };
        std::vector<PreparedTrail> prepTrails;
        prepTrails.reserve(m_dirtTrails.size());
        for (const auto& seg : m_dirtTrails) {
            Vec2 ab = seg.b - seg.a;
            float len = ab.length();
            if (len < 0.5f) continue;

            PreparedTrail pt{};
            pt.a          = seg.a;
            pt.ab         = ab;
            pt.dir        = ab / len;
            pt.len        = len;
            pt.ha         = std::max(GROUND_LEVEL + 0.5f, sampleHeightGridBilinear(m_heightmap, seg.a.x, seg.a.y));
            pt.hb         = std::max(GROUND_LEVEL + 0.5f, sampleHeightGridBilinear(m_heightmap, seg.b.x, seg.b.y));
            pt.trailHalfW = seg.halfWidth;
            pt.gradeBand  = seg.halfWidth + 4.4f;

            float minX = std::min(seg.a.x, seg.b.x) - pt.gradeBand;
            float maxX = std::max(seg.a.x, seg.b.x) + pt.gradeBand;
            float minZ = std::min(seg.a.y, seg.b.y) - pt.gradeBand;
            float maxZ = std::max(seg.a.y, seg.b.y) + pt.gradeBand;
            pt.ix0 = std::clamp(int(std::floor((minX - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
            pt.ix1 = std::clamp(int(std::ceil((maxX - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
            pt.iz0 = std::clamp(int(std::floor((minZ - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
            pt.iz1 = std::clamp(int(std::ceil((maxZ - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
            prepTrails.push_back(pt);
        }

        parallelForRows(HEIGHTMAP_RES, [&](int r0, int r1) {
            const size_t bandCount = size_t(r1 - r0) * size_t(HEIGHTMAP_RES);
            std::vector<float> trailSumH(bandCount, 0.0f);
            std::vector<float> trailSumW(bandCount, 0.0f);
            std::vector<float> trailBiomeW(bandCount, 0.0f);

            for (const auto& pt : prepTrails) {
                if (pt.iz1 < r0 || pt.iz0 >= r1) continue;
                int izStart = std::max(pt.iz0, r0);
                int izEnd   = std::min(pt.iz1, r1 - 1);
                for (int iz = izStart; iz <= izEnd; ++iz) {
                    float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
                    size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
                    size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
                    for (int ix = pt.ix0; ix <= pt.ix1; ++ix) {
                        size_t gIdx = globalRow + size_t(ix);
                        if (m_featureMask[gIdx] & (2u | 4u)) continue; // Paved roads take precedence at trail crossings

                        float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                        Vec2 ap{wx - pt.a.x, wz - pt.a.y};
                        float t = clampf(dot(ap, pt.dir) / pt.len, 0.0f, 1.0f);
                        Vec2 closest = pt.a + pt.ab * t;
                        float dist = (Vec2{wx, wz} - closest).length();
                        if (dist >= pt.gradeBand) continue;

                        size_t lIdx = localRow + size_t(ix);
                        float targetH = lerpf(pt.ha, pt.hb, t);
                        float wGrade = (dist <= pt.trailHalfW) ? 0.85f : (0.85f * (1.0f - smoothstep(pt.trailHalfW, pt.gradeBand, dist)));
                        trailSumH[lIdx] += targetH * wGrade;
                        trailSumW[lIdx] += wGrade;

                        // Organic jittered dirt trail border so edges blend naturally into pine needles & grass!
                        float edgeNoise = (valueNoise2D(wx * 0.28f, wz * 0.28f, 4409u) - 0.5f) * 1.15f;
                        float dNoisy = dist + edgeNoise;
                        float wDirt = 1.0f - smoothstep(pt.trailHalfW * 0.72f, pt.trailHalfW + 1.35f, dNoisy);
                        if (wDirt > trailBiomeW[lIdx]) trailBiomeW[lIdx] = wDirt;
                        if (dist <= pt.trailHalfW + 1.8f) {
                            m_featureMask[gIdx] |= 8u; // Forest dirt trail clearance bit (blocks trees/boulders!)
                        }
                    }
                }
            }

            for (int iz = r0; iz < r1; ++iz) {
                size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
                size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
                for (int ix = 0; ix < HEIGHTMAP_RES; ++ix) {
                    size_t gIdx = globalRow + size_t(ix);
                    if (m_heightmap[gIdx] <= 1.2f || (m_featureMask[gIdx] & (2u | 4u))) continue;
                    size_t lIdx = localRow + size_t(ix);
                    if (trailSumW[lIdx] > 1e-4f) {
                        float tH = trailSumH[lIdx] / trailSumW[lIdx];
                        float blend = clampf(trailSumW[lIdx], 0.0f, 0.88f);
                        m_heightmap[gIdx] = lerpf(m_heightmap[gIdx], tH, blend);
                    }
                    if (trailBiomeW[lIdx] > 0.01f && m_biomeMap[gIdx] >= 0.56f) {
                        m_biomeMap[gIdx] = lerpf(m_biomeMap[gIdx], kBiomeDirt, trailBiomeW[lIdx]);
                    }
                }
            }
        });
    }
}

void CityWorld::carveBuildingPadsIntoHeightmap() {
    if (m_heightmap.empty() || m_carvedPads.empty()) return;

    const float cellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);
    const float invCell  = 1.0f / cellSize;

    // Precompute pad transforms & row bounds so row-band threads process overlapping pads in parallel
    struct PreparedPad {
        float cx, cz;
        float c, s;
        float flatHW, flatHD;
        float skirtMargin;
        float targetY;
        float biomeValue;
        int ix0, ix1, iz0, iz1;
    };
    std::vector<PreparedPad> prepPads;
    prepPads.reserve(m_carvedPads.size());
    for (const auto& pad : m_carvedPads) {
        PreparedPad pp{};
        pp.cx          = pad.cx;
        pp.cz          = pad.cz;
        pp.c           = std::cos(pad.yaw);
        pp.s           = std::sin(pad.yaw);
        pp.flatHW      = pad.halfW + 1.15f; // Crisp 1.15m paved architectural apron around building walls
        pp.flatHD      = pad.halfD + 1.15f;
        pp.skirtMargin = pad.skirtMargin;
        pp.targetY     = pad.targetY;
        pp.biomeValue  = pad.biomeValue;

        float extHW  = pp.flatHW + pp.skirtMargin;
        float extHD  = pp.flatHD + pp.skirtMargin;
        float boundX = std::abs(pp.c) * extHW + std::abs(pp.s) * extHD;
        float boundZ = std::abs(pp.s) * extHW + std::abs(pp.c) * extHD;

        pp.ix0 = std::clamp(int(std::floor((pp.cx - boundX - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        pp.ix1 = std::clamp(int(std::ceil((pp.cx + boundX - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        pp.iz0 = std::clamp(int(std::floor((pp.cz - boundZ - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        pp.iz1 = std::clamp(int(std::ceil((pp.cz + boundZ - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        prepPads.push_back(pp);
    }

    // Parallel row-band carving:
    //   - Bit 16u in m_featureMask locks dead-flat building interior pads so adjacent embankment skirts NEVER tilt them!
    //   - Each thread owns rows [r0, r1) exclusively (zero data races).
    parallelForRows(HEIGHTMAP_RES, [&](int r0, int r1) {
        const size_t bandCount = size_t(r1 - r0) * size_t(HEIGHTMAP_RES);
        std::vector<float> skirtSumH(bandCount, 0.0f);
        std::vector<float> skirtSumW(bandCount, 0.0f);

        for (const auto& pp : prepPads) {
            if (pp.iz1 < r0 || pp.iz0 >= r1) continue;
            int izStart = std::max(pp.iz0, r0);
            int izEnd   = std::min(pp.iz1, r1 - 1);

            for (int iz = izStart; iz <= izEnd; ++iz) {
                float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
                float dz = wz - pp.cz;
                size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
                size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
                for (int ix = pp.ix0; ix <= pp.ix1; ++ix) {
                    size_t gIdx = globalRow + size_t(ix);
                    // NEVER allow a building pad or embankment skirt to corrupt road asphalt or forest dirt trails!
                    if (m_featureMask[gIdx] & (2u | 8u)) continue;

                    float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                    float dx = wx - pp.cx;
                    float lx =  pp.c * dx - pp.s * dz;
                    float lz =  pp.s * dx + pp.c * dz;

                    float qx = std::abs(lx) - pp.flatHW;
                    float qz = std::abs(lz) - pp.flatHD;
                    float ox = std::max(qx, 0.0f);
                    float oz = std::max(qz, 0.0f);
                    float distOut = std::sqrt(ox * ox + oz * oz);
                    if (distOut >= pp.skirtMargin) continue;

                    if (qx <= 0.0f && qz <= 0.0f) {
                        // Inside building footprint -> dead-flat locked terrace pad!
                        if (!(m_featureMask[gIdx] & 4u)) {
                            m_heightmap[gIdx] = pp.targetY;
                            m_biomeMap[gIdx]  = pp.biomeValue;
                            m_featureMask[gIdx] |= (1u | 16u); // bit 0 = quadtree LOD flag, bit 4 (16u) = locked flat pad!
                        }
                    } else {
                        // Retaining embankment skirt: smoothly attenuated near sidewalks/roads
                        float roadProtect = 1.0f - clampf(m_roadWeightMap[gIdx], 0.0f, 1.0f);
                        if (m_featureMask[gIdx] & 4u) roadProtect = 0.0f;
                        float w = (1.0f - smoothstep(0.0f, pp.skirtMargin, distOut)) * roadProtect;
                        if (w > 1e-4f) {
                            size_t lIdx = localRow + size_t(ix);
                            skirtSumH[lIdx] += pp.targetY * w;
                            skirtSumW[lIdx] += w;
                            if (distOut < pp.skirtMargin * 0.85f) {
                                m_featureMask[gIdx] |= 1u; // Force high Quadtree LOD along retaining cut slopes too!
                            }
                            if (distOut < 1.5f && m_biomeMap[gIdx] > 0.34f && !(m_featureMask[gIdx] & (8u | 16u))) {
                                m_biomeMap[gIdx] = lerpf(m_biomeMap[gIdx], pp.biomeValue, 1.0f - distOut / 1.5f);
                            }
                        }
                    }
                }
            }
        }

        for (int iz = r0; iz < r1; ++iz) {
            size_t globalRow = size_t(iz) * HEIGHTMAP_RES;
            size_t localRow  = size_t(iz - r0) * HEIGHTMAP_RES;
            for (int ix = 0; ix < HEIGHTMAP_RES; ++ix) {
                size_t gIdx = globalRow + size_t(ix);
                // Skip locked building interior flats (16u), road asphalt (2u), sidewalk curbs (4u) & dirt trails (8u)
                if (m_featureMask[gIdx] & (2u | 4u | 8u | 16u)) continue;
                size_t lIdx = localRow + size_t(ix);
                if (skirtSumW[lIdx] > 1e-4f && m_heightmap[gIdx] > 0.25f) {
                    float avgPadH = skirtSumH[lIdx] / skirtSumW[lIdx];
                    float blend = clampf(skirtSumW[lIdx], 0.0f, 1.0f);
                    m_heightmap[gIdx] = lerpf(m_heightmap[gIdx], avgPadH, blend);
                }
            }
        }
    });
}

void CityWorld::applyRoadbedRecessionAndSyncPhysics() {
    // 1. Exact physical heightmap: flush on top of roads, sidewalks, carved pads & natural hillsides
    m_physHeightmap = m_heightmap;

    // 2. Visual GPU heightmap: recess terrain strictly BELOW asphalt roadbeds (-0.38m) and under
    //    inner sidewalk curbs (-0.18m) so even coarse distant quadtree triangles can NEVER poke through roads!
    parallelForRows(HEIGHTMAP_RES, [&](int r0, int r1) {
        for (int iz = r0; iz < r1; ++iz) {
            size_t row = size_t(iz) * HEIGHTMAP_RES;
            for (int ix = 0; ix < HEIGHTMAP_RES; ++ix) {
                size_t idx = row + size_t(ix);
                uint8_t fm = m_featureMask[idx];
                if (fm & 2u) {
                    // Road asphalt: physics sits flush on roadSurfaceMap, GPU terrain sits 38cm below!
                    float rH = m_roadSurfaceMap[idx];
                    m_physHeightmap[idx] = rH;
                    m_heightmap[idx]     = rH - 0.38f;
                    m_biomeMap[idx]      = kBiomeUrban;
                } else if (fm & 4u) {
                    // Under solid 1.2m-thick concrete sidewalks: recess 18cm below sidewalk base
                    float sH = m_roadSurfaceMap[idx];
                    if (sH > 0.5f) {
                        m_physHeightmap[idx] = sH + 0.14f;
                        m_heightmap[idx]     = sH - 0.18f;
                        m_biomeMap[idx]      = kBiomeUrban;
                    }
                }
            }
        }
    });
}

void CityWorld::bakeHeightmapGpuAndQuadtree() {
    const int N = HEIGHTMAP_RES;
    const float cellSize = TERRAIN_SPAN / float(N);
    const float inv2Cell = 1.0f / (2.0f * cellSize);

    m_heightmapGpuRgba16f.resize(size_t(N) * size_t(N) * 4u);

    // Parallel central-difference normal & IEEE fp16 GPU heightmap packing
    parallelForRows(N, [&](int r0, int r1) {
        for (int iz = r0; iz < r1; ++iz) {
            int zm = std::max(iz - 1, 0);
            int zp = std::min(iz + 1, N - 1);
            size_t row  = size_t(iz) * size_t(N);
            size_t rowM = size_t(zm) * size_t(N);
            size_t rowP = size_t(zp) * size_t(N);
            for (int ix = 0; ix < N; ++ix) {
                int xm = std::max(ix - 1, 0);
                int xp = std::min(ix + 1, N - 1);

                size_t idx = row + size_t(ix);
                float h  = m_heightmap[idx];
                float hL = m_heightmap[row + size_t(xm)];
                float hR = m_heightmap[row + size_t(xp)];
                float hD = m_heightmap[rowM + size_t(ix)];
                float hU = m_heightmap[rowP + size_t(ix)];

                Vec3 n = normalize(Vec3{-(hR - hL) * inv2Cell, 1.0f, -(hU - hD) * inv2Cell});

                size_t dst = idx * 4u;
                m_heightmapGpuRgba16f[dst + 0u] = floatToHalf(h);
                m_heightmapGpuRgba16f[dst + 1u] = floatToHalf(n.x);
                m_heightmapGpuRgba16f[dst + 2u] = floatToHalf(n.z);
                m_heightmapGpuRgba16f[dst + 3u] = floatToHalf(m_biomeMap[idx]);
            }
        }
    });

    // Build complete 8-level Error & Footprint-Aware CDLOD Quadtree (levels 0..7, 21,845 nodes)
    m_quadtreeNodes.assign(static_cast<size_t>(quadtreeTotalNodes(QUADTREE_MAX_LEVEL)), QuadtreeNodeInfo{});

    // Leaf level (level 7 => 128 x 128 leaves, each covering 32 x 32 heightmap texels = 12.5m x 12.5m)
    const int leafGrid = 1 << QUADTREE_MAX_LEVEL; // 128
    const int texelsPerLeaf = N / leafGrid;       // 32

    parallelForRows(leafGrid, [&](int lz0, int lz1) {
        for (int lz = lz0; lz < lz1; ++lz) {
            for (int lx = 0; lx < leafGrid; ++lx) {
                int z0 = lz * texelsPerLeaf;
                int z1 = std::min(z0 + texelsPerLeaf, N - 1);
                int x0 = lx * texelsPerLeaf;
                int x1 = std::min(x0 + texelsPerLeaf, N - 1);

                float h00 = m_heightmap[size_t(z0) * N + size_t(x0)];
                float h10 = m_heightmap[size_t(z0) * N + size_t(x1)];
                float h01 = m_heightmap[size_t(z1) * N + size_t(x0)];
                float h11 = m_heightmap[size_t(z1) * N + size_t(x1)];

                float mn = 1e9f;
                float mx = -1e9f;
                float maxErr = 0.0f;
                uint8_t flags = 0u;

                int zStart = std::max(z0 - 1, 0);
                int zEnd   = std::min(z1 + 1, N - 1);
                int xStart = std::max(x0 - 1, 0);
                int xEnd   = std::min(x1 + 1, N - 1);
                float invSpan = 1.0f / float(texelsPerLeaf);

                for (int iz = zStart; iz <= zEnd; ++iz) {
                    float tz = clampf(float(iz - z0) * invSpan, 0.0f, 1.0f);
                    size_t row = size_t(iz) * N;
                    for (int ix = xStart; ix <= xEnd; ++ix) {
                        size_t idx = row + size_t(ix);
                        float h = m_heightmap[idx];
                        mn = std::min(mn, h);
                        mx = std::max(mx, h);

                        float tx = clampf(float(ix - x0) * invSpan, 0.0f, 1.0f);
                        float approx = lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);
                        maxErr = std::max(maxErr, std::abs(h - approx));

                        uint8_t fm = m_featureMask[idx];
                        if (fm & 1u) flags |= 1u;      // Building footprint or retaining slope!
                        if (fm & (2u | 4u)) flags |= 2u; // Road or sidewalk edge!
                    }
                }

                QuadtreeNodeInfo info;
                info.minY = mn - 2.0f;
                info.maxY = mx + 0.5f;
                info.geometricError = maxErr;
                info.flags = flags;
                m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(QUADTREE_MAX_LEVEL, lx, lz))] = info;
            }
        }
    });

    // Bottom-up reduction (level 6 .. level 0) with true geometric error measurement at each coarse scale
    for (int level = QUADTREE_MAX_LEVEL - 1; level >= 0; --level) {
        int dim = 1 << level;
        int texelsPerNode = N / dim;
        int sampleStep = std::max(1, texelsPerNode / 16);

        for (int z = 0; z < dim; ++z) {
            for (int x = 0; x < dim; ++x) {
                const auto& c00 = m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2,     z * 2))];
                const auto& c10 = m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2 + 1, z * 2))];
                const auto& c01 = m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2,     z * 2 + 1))];
                const auto& c11 = m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2 + 1, z * 2 + 1))];

                QuadtreeNodeInfo info;
                info.minY = std::min(std::min(c00.minY, c10.minY), std::min(c01.minY, c11.minY));
                info.maxY = std::max(std::max(c00.maxY, c10.maxY), std::max(c01.maxY, c11.maxY));
                info.flags = c00.flags | c10.flags | c01.flags | c11.flags;

                // Measure true vertical deviation if rendered at this coarse LOD instead of its 4 children
                int x0 = x * texelsPerNode;
                int x1 = std::min(x0 + texelsPerNode, N - 1);
                int z0 = z * texelsPerNode;
                int z1 = std::min(z0 + texelsPerNode, N - 1);
                float h00 = m_heightmap[size_t(z0) * N + size_t(x0)];
                float h10 = m_heightmap[size_t(z0) * N + size_t(x1)];
                float h01 = m_heightmap[size_t(z1) * N + size_t(x0)];
                float h11 = m_heightmap[size_t(z1) * N + size_t(x1)];
                float invSpan = 1.0f / float(texelsPerNode);

                float coarseErr = std::max(std::max(c00.geometricError, c10.geometricError),
                                           std::max(c01.geometricError, c11.geometricError));
                for (int iz = z0; iz <= z1; iz += sampleStep) {
                    float tz = clampf(float(iz - z0) * invSpan, 0.0f, 1.0f);
                    size_t row = size_t(iz) * N;
                    for (int ix = x0; ix <= x1; ix += sampleStep) {
                        float tx = clampf(float(ix - x0) * invSpan, 0.0f, 1.0f);
                        float approx = lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);
                        coarseErr = std::max(coarseErr, std::abs(m_heightmap[row + size_t(ix)] - approx));
                    }
                }
                info.geometricError = coarseErr;
                m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(level, x, z))] = info;
            }
        }
    }

    // Release temporary CPU build maps to keep runtime RAM footprint lean
    // (Keep m_featureMask [16 MB] resident for O(1) runtime isOnRoad / isOnSidewalk / isOnDirtTrail queries!)
    m_biomeMap.clear();
    m_biomeMap.shrink_to_fit();
    m_roadSurfaceMap.clear();
    m_roadSurfaceMap.shrink_to_fit();
    m_roadWeightMap.clear();
    m_roadWeightMap.shrink_to_fit();
    m_heightmap.clear();
    m_heightmap.shrink_to_fit();
}

void CityWorld::releaseGpuHeightmapCpuCopy() {
    std::vector<uint16_t>().swap(m_heightmapGpuRgba16f);
}

void CityWorld::queryDestructibleProps(float x, float z, float radius, std::vector<uint32_t>& outIndices) const {
    outIndices.clear();
    if (m_propGrid.empty()) return;
    const float rPad = std::max(0.0f, radius) + 2.5f;
    int x0 = std::clamp(int(std::floor((x - rPad - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((x + rPad - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((z - rPad - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((z + rPad - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            const auto& bucket = m_propGrid[static_cast<size_t>(gridIndex(gx, gz))];
            outIndices.insert(outIndices.end(), bucket.begin(), bucket.end());
        }
    }
}

void CityWorld::queryStaticDecals(float x, float z, float radius, std::vector<uint32_t>& outIndices) const {
    outIndices.clear();
    if (m_decalGrid.empty()) return;
    const float rPad = std::max(0.0f, radius) + 25.0f;
    int x0 = std::clamp(int(std::floor((x - rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((x + rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((z - rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((z + rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            const auto& bucket = m_decalGrid[static_cast<size_t>(gz * COARSE_GRID_DIM + gx)];
            outIndices.insert(outIndices.end(), bucket.begin(), bucket.end());
        }
    }
}

void CityWorld::queryStreetLamps(float x, float z, float radius, std::vector<uint32_t>& outIndices) const {
    outIndices.clear();
    if (m_lampGrid.empty()) return;
    const float rPad = std::max(0.0f, radius);
    int x0 = std::clamp(int(std::floor((x - rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((x + rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((z - rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((z + rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            const auto& bucket = m_lampGrid[static_cast<size_t>(gz * COARSE_GRID_DIM + gx)];
            outIndices.insert(outIndices.end(), bucket.begin(), bucket.end());
        }
    }
}

void CityWorld::queryTrafficSignals(float x, float z, float radius, std::vector<uint32_t>& outIndices) const {
    outIndices.clear();
    if (m_signalGrid.empty()) return;
    const float rPad = std::max(0.0f, radius);
    int x0 = std::clamp(int(std::floor((x - rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((x + rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((z - rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((z + rPad - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            const auto& bucket = m_signalGrid[static_cast<size_t>(gz * COARSE_GRID_DIM + gx)];
            outIndices.insert(outIndices.end(), bucket.begin(), bucket.end());
        }
    }
}

bool CityWorld::isUnderRoofOrBridge(float x, float y, float z) const {
    for (const auto& eb : m_enterableBuildings) {
        if (y >= eb.floorY + 10.6f) continue;
        float dx = x - eb.center.x;
        float dz = z - eb.center.z;
        float c = std::cos(eb.facingYaw);
        float s = std::sin(eb.facingYaw);
        float lx =  c * dx - s * dz;
        float lz =  s * dx + c * dz;
        if (std::abs(lx) <= eb.interiorHalfW + 1.0f && std::abs(lz) <= eb.interiorHalfD + 1.0f) {
            return true;
        }
    }
    for (const auto& ib : m_allBuildingInteriors) {
        if (y < ib.floorY - 0.5f || y >= ib.roofY + 0.5f) continue;
        float dx = x - ib.center.x;
        float dz = z - ib.center.z;
        float lx =  ib.cosYaw * dx - ib.sinYaw * dz;
        float lz =  ib.sinYaw * dx + ib.cosYaw * dz;
        if (std::abs(lx) <= ib.halfW && std::abs(lz) <= ib.halfD) {
            return true;
        }
    }
    for (const auto& br : m_bridges) {
        const float crossCoord = br.alongX ? z : x;
        const float axisCoord  = br.alongX ? x : z;
        if (std::abs(crossCoord - br.centerX) <= br.halfWidth + 1.0f &&
            axisCoord >= br.spanMinZ && axisCoord <= br.spanMaxZ &&
            y < br.deckY - 0.5f) {
            return true;
        }
    }
    return false;
}

void CityWorld::markStaticInstanceDirty(uint32_t idx) {
    if (idx >= m_staticInstances.size()) return;
    if (m_dirtyStaticFlags.size() < m_staticInstances.size()) {
        m_dirtyStaticFlags.resize(m_staticInstances.size(), 0u);
    }
    if (m_dirtyStaticFlags[idx] == 0u) {
        m_dirtyStaticFlags[idx] = 1u;
        m_dirtyStaticInstances.push_back(idx);
    }
    ++m_staticGeneration;
}

bool CityWorld::consumeDirtyStaticInstances(std::vector<uint32_t>& outIndices) const {
    outIndices.clear();
    if (m_dirtyStaticInstances.empty()) return false;
    outIndices.swap(m_dirtyStaticInstances);
    for (uint32_t idx : outIndices) {
        if (idx < m_dirtyStaticFlags.size()) {
            m_dirtyStaticFlags[idx] = 0u;
        }
    }
    return true;
}

void CityWorld::selectTerrainNodes(
    const Vec3& camPos,
    const Mat4& viewProj,
    float viewportHeightPx,
    float fovYRad,
    bool frustumCull,
    int maxLodCap,
    std::vector<GpuTerrainNode>& outNodes) const
{
    outNodes.clear();
    if (m_quadtreeNodes.empty()) return;

    const int maxLevel = std::clamp(maxLodCap, 1, QUADTREE_MAX_LEVEL);
    FrustumPlanes frustum;
    if (frustumCull) {
        frustum.fromViewProj(viewProj);
    }

    const float tanHalfFov = std::max(std::tan(fovYRad * 0.5f), 0.1f);
    const float projScaleY = viewportHeightPx / (2.0f * tanHalfFov);
    // Screen-space pixel error threshold: balanced for crisp terrain silhouettes without triangle bloat
    const float pixelErrorThreshold = frustumCull ? 3.4f : 9.0f;

    // Baseline distance ranges per level (Level 0 = 1600m .. Level 7 = 12.5m => 0.39m/quad!)
    constexpr std::array<float, QUADTREE_MAX_LEVEL + 1> kLodRange = {
        3600.0f, // L0 (1600m)
        1800.0f, // L1 (800m)
         940.0f, // L2 (400m)
         490.0f, // L3 (200m)
         255.0f, // L4 (100m)
         135.0f, // L5 (50m)
          72.0f, // L6 (25m)
          38.0f  // L7 (12.5m finest -> 0.39m per rendered quad!)
    };

    auto distToAABB = [&](float minX, float minY, float minZ, float maxX, float maxY, float maxZ) -> float {
        float dx = std::max(0.0f, std::max(minX - camPos.x, camPos.x - maxX));
        float dy = std::max(0.0f, std::max(minY - camPos.y, camPos.y - maxY));
        float dz = std::max(0.0f, std::max(minZ - camPos.z, camPos.z - maxZ));
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    auto emitNode = [&](int level, float minX, float minZ, float size) {
        if (outNodes.size() >= MAX_TERRAIN_NODES) return;
        float range = kLodRange[static_cast<size_t>(level)];
        float morphStart = range * 0.65f;
        float morphEnd   = range * 0.98f;
        float skirtDepth = std::max(0.42f, size * 0.032f);
        GpuTerrainNode node;
        node.originSizeLevel = {minX, minZ, size, float(level)};
        node.morphSkirt      = {morphStart, morphEnd, skirtDepth, 32.0f}; // 32x32 quads per patch!
        outNodes.push_back(node);
    };

    struct StackItem {
        int level;
        int x;
        int z;
    };
    std::array<StackItem, 1024> stack{};
    int sp = 0;
    stack[sp++] = {0, 0, 0};

    while (sp > 0) {
        StackItem it = stack[--sp];
        int dim = 1 << it.level;
        float size = TERRAIN_SPAN / float(dim);
        float minX = TERRAIN_MIN + float(it.x) * size;
        float minZ = TERRAIN_MIN + float(it.z) * size;
        float maxX = minX + size;
        float maxZ = minZ + size;

        const QuadtreeNodeInfo& info = m_quadtreeNodes[static_cast<size_t>(quadtreeNodeIndex(it.level, it.x, it.z))];

        if (frustumCull && !frustum.intersectsAABB(minX, info.minY, minZ, maxX, info.maxY, maxZ)) {
            continue;
        }

        float dist = distToAABB(minX, info.minY, minZ, maxX, info.maxY, maxZ);

        bool wantSubdivide = false;
        if (it.level < maxLevel) {
            // 1. Always split coarse root levels 0..1 for tight frustum culling & coverage
            if (it.level < 2) {
                wantSubdivide = true;
            } else {
                // 2. Baseline distance LOD split
                if (dist < kLodRange[static_cast<size_t>(it.level + 1)]) {
                    wantSubdivide = true;
                }
                // 3. Dynamic Screen-Space Error + Building Footprint & Road Edge Refinement!
                //    Nodes containing carved building pads or road curbs automatically refine to high LOD!
                if (!wantSubdivide) {
                    float effErr = info.geometricError * 0.25f;
                    if (info.flags & 1u) {
                        // Building footprint / retaining cut -> prioritize sharp terrace edges!
                        effErr = std::max(effErr, size * 0.022f) + 0.35f;
                    }
                    if (info.flags & 2u) {
                        // Road / sidewalk curb -> keep terrain cleanly tessellated beneath curbs!
                        effErr = std::max(effErr, size * 0.015f) + 0.20f;
                    }
                    float screenErrPx = (effErr * projScaleY) / std::max(dist, 0.5f);
                    // Cap error-driven subdivision distance cleanly so distant horizon stays fast
                    float maxErrorDist = kLodRange[static_cast<size_t>(it.level + 1)] * 2.15f;
                    if (screenErrPx > pixelErrorThreshold && dist < maxErrorDist) {
                        wantSubdivide = true;
                    }
                }
            }
        }

        if (wantSubdivide && (sp + 4 <= int(stack.size()))) {
            stack[sp++] = {it.level + 1, it.x * 2,     it.z * 2};
            stack[sp++] = {it.level + 1, it.x * 2 + 1, it.z * 2};
            stack[sp++] = {it.level + 1, it.x * 2,     it.z * 2 + 1};
            stack[sp++] = {it.level + 1, it.x * 2 + 1, it.z * 2 + 1};
        } else {
            emitNode(it.level, minX, minZ, size);
        }
    }
}

bool CityWorld::isInDowntownGrid(float x, float z) const {
    if (x < -228.0f || x > 228.0f || z < -228.0f || z > 156.0f) return false;
    // Exclude Central Park interior & Grand Theft City Zoo campus
    if (x > -204.0f && x < -84.0f && z > -132.0f && z < -12.0f) return false;
    if (x > 148.0f && x < 356.0f && z > -284.0f && z < -76.0f) return false;
    return true;
}

bool CityWorld::isOnRoad(float x, float z) const {
    float dummyY = 0.0f;
    if (sampleBridgeSurface(x, z, dummyY)) return true;
    if (m_featureMask.size() == size_t(HEIGHTMAP_RES) * size_t(HEIGHTMAP_RES)) {
        int ix = int(std::floor(((x - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        int iz = int(std::floor(((z - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        if (ix < 0 || ix >= HEIGHTMAP_RES || iz < 0 || iz >= HEIGHTMAP_RES) return false;
        return (m_featureMask[size_t(iz) * HEIGHTMAP_RES + size_t(ix)] & 2u) != 0u;
    }
    return false;
}

bool CityWorld::isOnSidewalk(float x, float z) const {
    if (isOnRoad(x, z)) return false;
    if (m_featureMask.size() == size_t(HEIGHTMAP_RES) * size_t(HEIGHTMAP_RES)) {
        int ix = int(std::floor(((x - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        int iz = int(std::floor(((z - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        if (ix < 0 || ix >= HEIGHTMAP_RES || iz < 0 || iz >= HEIGHTMAP_RES) return false;
        return (m_featureMask[size_t(iz) * HEIGHTMAP_RES + size_t(ix)] & 4u) != 0u;
    }
    return false;
}

bool CityWorld::isOnDirtTrail(float x, float z) const {
    if (m_featureMask.size() == size_t(HEIGHTMAP_RES) * size_t(HEIGHTMAP_RES)) {
        int ix = int(std::floor(((x - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        int iz = int(std::floor(((z - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        if (ix < 0 || ix >= HEIGHTMAP_RES || iz < 0 || iz >= HEIGHTMAP_RES) return false;
        return (m_featureMask[size_t(iz) * HEIGHTMAP_RES + size_t(ix)] & 8u) != 0u;
    }
    return false;
}

// ============================================================================
// Working 12s Traffic Signal Cycle
// ============================================================================
int CityWorld::getTrafficPhase(int nodeIdx, float simTime) const {
    if (nodeIdx < 0 || nodeIdx >= static_cast<int>(m_roadNodes.size())) return 0;
    const auto& node = m_roadNodes[static_cast<size_t>(nodeIdx)];
    if (!node.hasTrafficLight) return 0;
    float cycle = std::fmod(simTime + node.lightPhaseOffset, 12.0f);
    if (cycle < 0.0f) cycle += 12.0f;
    if (cycle < 4.5f)  return 0;
    if (cycle < 6.0f)  return 1;
    if (cycle < 10.5f) return 2;
    return 3;
}

bool CityWorld::isTrafficGreenX(int nodeIdx, float simTime) const {
    return getTrafficPhase(nodeIdx, simTime) == 0;
}

// ============================================================================
// Spatial Grid, Circle Collision & Raycasting
// ============================================================================
void CityWorld::disableCollider(int32_t idx) {
    if (idx >= 0 && static_cast<size_t>(idx) < m_colliders.size()) {
        m_colliders[static_cast<size_t>(idx)].disabled = true;
    }
}

void CityWorld::lowerColliderToRubble(int32_t idx, float rubbleTopY) {
    if (idx >= 0 && static_cast<size_t>(idx) < m_colliders.size()) {
        auto& c = m_colliders[static_cast<size_t>(idx)];
        c.box.max.y = std::min(c.box.max.y, rubbleTopY);
        c.disabled = true; // Allow tanks/cars/jets to drive/fly freely over demolished rubble!
    }
}

void CityWorld::disableTrafficSignal(int32_t baseSignalIdx) {
    if (baseSignalIdx < 0) return;
    for (int k = 0; k < 2; ++k) {
        size_t si = static_cast<size_t>(baseSignalIdx + k);
        if (si < m_trafficSignalDisabled.size()) {
            m_trafficSignalDisabled[si] = true;
        }
    }
}

int32_t CityWorld::addCollider(const AABB& box, DistrictType dist, bool isPier) {
    uint32_t id = static_cast<uint32_t>(m_colliders.size());
    BuildingCollider col{};
    col.box = box;
    col.district = dist;
    col.isPier = isPier;
    col.disabled = false;
    col.isOriented = false;
    m_colliders.push_back(col);
    if (isPier) {
        m_pierBoxes.push_back(box);
    }

    int x0 = std::clamp(int(std::floor((box.min.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((box.max.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((box.min.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((box.max.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            m_spatialGrid[static_cast<size_t>(gridIndex(gx, gz))].push_back(id);
        }
    }
    return static_cast<int32_t>(id);
}

int32_t CityWorld::addOrientedCollider(const Vec2& centerXZ, const Vec2& halfXZ, float minY, float maxY, float yaw, DistrictType dist) {
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    const float extX = std::abs(c) * halfXZ.x + std::abs(s) * halfXZ.y;
    const float extZ = std::abs(s) * halfXZ.x + std::abs(c) * halfXZ.y;

    AABB tightBox;
    tightBox.min = {centerXZ.x - extX, minY, centerXZ.y - extZ};
    tightBox.max = {centerXZ.x + extX, maxY, centerXZ.y + extZ};

    uint32_t id = static_cast<uint32_t>(m_colliders.size());
    BuildingCollider col{};
    col.box        = tightBox;
    col.district   = dist;
    col.isPier     = false;
    col.disabled   = false;
    col.isOriented = true;
    col.centerXZ   = centerXZ;
    col.halfXZ     = halfXZ;
    col.cosYaw     = c;
    col.sinYaw     = s;
    m_colliders.push_back(col);

    int x0 = std::clamp(int(std::floor((tightBox.min.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((tightBox.max.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((tightBox.min.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((tightBox.max.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            m_spatialGrid[static_cast<size_t>(gridIndex(gx, gz))].push_back(id);
        }
    }
    return static_cast<int32_t>(id);
}

void CityWorld::addWalkInBuildingColliders(
    float cx, float cz, float padY, float w, float h, float d, float yaw,
    DistrictType dist, MeshID mesh, int32_t& outFirstIdx, int32_t& outCount)
{
    // Exact normalized exterior outer face & interior room inner face specs matching mesh_generator.cpp 1:1!
    struct BuildingCollisionSpec {
        float extMinX, extMaxX, extMinZ, extMaxZ;
        float inMinX,  inMaxX,  inMinZ,  inMaxZ;
        float doorHalfW;
        float ceilY;
        float doorTopY;
        float floorTopY; // Normalized Y top of interior floor slab
        int   theme;     // 0..5 = addWalkInGroundFloor themes, -1 = custom landmark/cave
    };

    auto makeGroundFloorSpec = [](float ex0, float ex1, float ez0, float ez1,
                                  float gx0, float gx1, float gz0, float gz1,
                                  float ceilY, float doorHW, int theme) -> BuildingCollisionSpec {
        const float gw = gx1 - gx0;
        const float gd = gz1 - gz0;
        const float wt = std::min(0.022f, std::min(gw, gd) * 0.045f);
        const float lintelH = std::min(0.016f, ceilY * 0.12f);
        const float slabT   = std::min(0.0028f, ceilY * 0.020f);
        return BuildingCollisionSpec{
            ex0, ex1, ez0, ez1,
            gx0 + wt, gx1 - wt, gz0 + wt, gz1 - wt,
            doorHW, ceilY, ceilY - lintelH, slabT, theme
        };
    };

    BuildingCollisionSpec sp = makeGroundFloorSpec(-0.50f, 0.50f, -0.50f, 0.50f,
                                                   -0.478f, 0.478f, -0.478f, 0.478f,
                                                   0.085f, 0.15f, 1);
    switch (mesh) {
        case MeshID::SkyscraperTower:
            sp = makeGroundFloorSpec(-0.50f, 0.50f, -0.50f, 0.50f,
                                     -0.478f, 0.478f, -0.478f, 0.478f, 0.085f, 0.15f, 1);
            break;
        case MeshID::SkyscraperGlass:
            sp = makeGroundFloorSpec(-0.50f, 0.50f, -0.50f, 0.50f,
                                     -0.365f, 0.365f, -0.440f, 0.455f, 0.085f, 0.15f, 1);
            sp.doorTopY = 0.076f;
            break;
        case MeshID::MidriseBuilding:
            sp = makeGroundFloorSpec(-0.49f, 0.49f, -0.49f, 0.49f,
                                     -0.468f, 0.468f, -0.468f, 0.468f, 0.160f, 0.15f, 1);
            break;
        case MeshID::VillaBuilding:
            sp = makeGroundFloorSpec(-0.44f, 0.44f, -0.44f, 0.30f,
                                     -0.420f, 0.420f, -0.420f, 0.280f, 0.380f, 0.17f, 0);
            break;
        case MeshID::WarehouseBuilding:
            sp = makeGroundFloorSpec(-0.48f, 0.48f, -0.46f, 0.46f,
                                     -0.460f, 0.460f, -0.440f, 0.440f, 0.420f, 0.24f, 3);
            break;
        case MeshID::BankBuilding:
            sp = makeGroundFloorSpec(-0.46f, 0.46f, -0.45f, 0.26f,
                                     -0.440f, 0.440f, -0.430f, 0.240f, 0.340f, 0.16f, 2);
            break;
        case MeshID::JewelryStore:
            sp = makeGroundFloorSpec(-0.48f, 0.48f, -0.46f, 0.42f,
                                     -0.460f, 0.460f, -0.440f, 0.400f, 0.340f, 0.16f, 2);
            break;
        case MeshID::CornerStore:
            sp = makeGroundFloorSpec(-0.48f, 0.48f, -0.46f, 0.44f,
                                     -0.460f, 0.460f, -0.440f, 0.420f, 0.340f, 0.16f, 2);
            break;
        case MeshID::PoliceStation:
            sp = makeGroundFloorSpec(-0.48f, 0.48f, -0.46f, 0.42f,
                                     -0.460f, 0.460f, -0.440f, 0.400f, 0.300f, 0.15f, 4);
            break;
        case MeshID::Hospital:
            sp = makeGroundFloorSpec(-0.48f, 0.48f, -0.46f, 0.36f,
                                     -0.460f, 0.460f, -0.440f, 0.340f, 0.300f, 0.16f, 5);
            break;
        case MeshID::GraveMausoleum:
            sp = BuildingCollisionSpec{
                -0.46f, 0.46f, -0.46f, 0.42f,
                -0.410f, 0.410f, -0.410f, 0.370f,
                0.22f, 0.580f, 0.564f, 0.012f, -1
            };
            break;
        case MeshID::HotelCasino:
            sp = BuildingCollisionSpec{
                -0.49f, 0.49f, -0.49f, 0.48f,
                -0.466f, 0.466f, -0.466f, 0.456f,
                0.17f, 0.236f, 0.111f, 0.0025f, -1
            };
            break;
        case MeshID::SchoolBuilding:
            sp = BuildingCollisionSpec{
                -0.49f, 0.49f, -0.49f, 0.48f,
                -0.462f, 0.462f, -0.462f, 0.454f,
                0.16f, 0.420f, 0.404f, 0.0075f, -1
            };
            break;
        case MeshID::SeaCave:
            sp = BuildingCollisionSpec{
                -0.54f, 0.54f, -0.54f, 0.50f,
                -0.310f, 0.310f, -0.440f, 0.480f,
                0.310f, 0.620f, 0.580f, 0.009f, -1
            };
            break;
        default:
            break;
    }

    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    const bool axisAligned = (std::abs(yaw) < 1e-4f);

    int32_t firstIdx = -1;
    int32_t count = 0;

    // Emit an exact collider from normalized building-space bounds [nx0..nx1], [nz0..nz1] and world Y [yMin..yMax]
    auto emitLocalWorldY = [&](float nx0, float nx1, float nz0, float nz1, float yMin, float yMax) {
        if (nx1 <= nx0 + 1e-4f || nz1 <= nz0 + 1e-4f || yMax <= yMin + 1e-4f) return;
        const float localCx = 0.5f * (nx0 + nx1) * w;
        const float localCz = 0.5f * (nz0 + nz1) * d;
        const float boxW    = (nx1 - nx0) * w;
        const float boxD    = (nz1 - nz0) * d;
        // Forward local->world rotation matching Mat4::trsYaw: wx = c*lx + s*lz, wz = -s*lx + c*lz
        const float wx = cx + c * localCx + s * localCz;
        const float wz = cz - s * localCx + c * localCz;
        int32_t idx = axisAligned
            ? addCollider(AABB{{wx - boxW * 0.5f, yMin, wz - boxD * 0.5f},
                               {wx + boxW * 0.5f, yMax, wz + boxD * 0.5f}}, dist, false)
            : addOrientedCollider({wx, wz}, {boxW * 0.5f, boxD * 0.5f}, yMin, yMax, yaw, dist);
        if (firstIdx < 0) firstIdx = idx;
        ++count;
    };

    auto emitLocalNorm = [&](float nx0, float nx1, float nz0, float nz1, float ny0, float ny1) {
        emitLocalWorldY(nx0, nx1, nz0, nz1, padY + ny0 * h, padY + ny1 * h);
    };

    const float wallMinY = padY - 8.0f;
    const float wallMaxY = padY + h;
    const float dhw = std::min(sp.doorHalfW, std::min(-sp.inMinX, sp.inMaxX));

    // 1. Back Wall (-Z)
    emitLocalWorldY(sp.extMinX, sp.extMaxX, sp.extMinZ, sp.inMinZ, wallMinY, wallMaxY);
    // 2. Left Wall (-X)
    emitLocalWorldY(sp.extMinX, sp.inMinX, sp.inMinZ, sp.inMaxZ, wallMinY, wallMaxY);
    // 3. Right Wall (+X)
    emitLocalWorldY(sp.inMaxX, sp.extMaxX, sp.inMinZ, sp.inMaxZ, wallMinY, wallMaxY);
    // 4. Front-Left Wall (+Z, left of doorway)
    if (-dhw > sp.extMinX + 0.005f) {
        emitLocalWorldY(sp.extMinX, -dhw, sp.inMaxZ, sp.extMaxZ, wallMinY, wallMaxY);
    }
    // 5. Front-Right Wall (+Z, right of doorway)
    if (dhw < sp.extMaxX - 0.005f) {
        emitLocalWorldY(dhw, sp.extMaxX, sp.inMaxZ, sp.extMaxZ, wallMinY, wallMaxY);
    }
    // 6. Front Doorway Lintel / Upper Stories Seal (prevents walking out 2nd-floor front walls or flying through upper stories!)
    emitLocalWorldY(-dhw, dhw, sp.inMaxZ, sp.extMaxZ, padY + sp.doorTopY * h, wallMaxY);

    // 7. Exact Interior Furniture, Counters, Partitions & Exterior Portico Columns!
    const float fy   = sp.floorTopY;
    const float cy   = sp.ceilY - sp.floorTopY;
    const float rW   = sp.inMaxX - sp.inMinX;
    const float rD   = sp.inMaxZ - sp.inMinZ;
    const float rH   = std::max(0.01f, cy - fy);
    const float rCx  = 0.5f * (sp.inMinX + sp.inMaxX);
    const float rCz  = 0.5f * (sp.inMinZ + sp.inMaxZ);

    if (sp.theme == 0) {
        // Villa / House Living Room & Kitchen (matches addWalkInGroundFloor theme 0)
        emitLocalNorm(sp.inMinX + rW * 0.03f, sp.inMaxX - rW * 0.03f, sp.inMinZ + 0.004f, sp.inMinZ + rD * 0.175f, fy, fy + rH * 0.32f); // Kitchen counter
        emitLocalNorm(sp.inMinX + rW * 0.03f, sp.inMinX + rW * 0.18f, rCz - rD * 0.10f, sp.inMaxZ - rD * 0.16f, fy, fy + rH * 0.30f);    // Sofa left arm
        emitLocalNorm(sp.inMinX + rW * 0.18f, sp.inMinX + rW * 0.34f, rCz - rD * 0.10f, rCz + rD * 0.06f, fy, fy + rH * 0.30f);          // Sofa chaise wing
        emitLocalNorm(sp.inMinX + rW * 0.23f, sp.inMinX + rW * 0.36f, rCz + rD * 0.08f, rCz + rD * 0.26f, fy, fy + rH * 0.16f);          // Coffee table
        emitLocalNorm(sp.inMaxX - rW * 0.14f, sp.inMaxX - rW * 0.02f, rCz + rD * 0.04f, sp.inMaxZ - rD * 0.16f, fy, fy + rH * 0.42f);    // TV credenza
        emitLocalNorm(rCx + rW * 0.10f, sp.inMaxX - rW * 0.08f, sp.inMinZ + rD * 0.24f, rCz - rD * 0.02f, fy, fy + rH * 0.27f);          // Dining table
        // Front porch columns
        emitLocalNorm(-0.382f, -0.318f, 0.418f, 0.482f, 0.0f, 0.44f);
        emitLocalNorm( 0.318f,  0.382f, 0.418f, 0.482f, 0.0f, 0.44f);
    } else if (sp.theme == 1) {
        // Skyscraper / Midrise Marble Lobby (matches theme 1)
        const float rz = rCz - rD * 0.08f;
        emitLocalNorm(rCx - rW * 0.22f, rCx + rW * 0.22f, rz - rD * 0.075f, rz + rD * 0.075f, fy, fy + rH * 0.34f); // Reception desk
        emitLocalNorm(sp.inMinX + rW * 0.035f, sp.inMinX + rW * 0.145f, rCz - rD * 0.12f, rCz + rD * 0.20f, fy, fy + rH * 0.20f); // Left bench
        emitLocalNorm(sp.inMaxX - rW * 0.145f, sp.inMaxX - rW * 0.035f, rCz - rD * 0.12f, rCz + rD * 0.20f, fy, fy + rH * 0.20f); // Right bench
    } else if (sp.theme == 2) {
        // Bank / Jewelry / Corner Store (matches theme 2)
        const float czC = rCz - rD * 0.14f;
        emitLocalNorm(rCx - rW * 0.315f, rCx + rW * 0.315f, czC - rD * 0.07f, czC + rD * 0.07f, fy, fy + rH * 0.35f);            // Teller/service counter
        emitLocalNorm(sp.inMinX + 0.004f, sp.inMinX + rW * 0.13f, sp.inMinZ + rD * 0.05f, sp.inMaxZ - rD * 0.14f, fy, fy + rH * 0.72f); // Left display/shelves
        emitLocalNorm(sp.inMaxX - rW * 0.13f, sp.inMaxX - 0.004f, sp.inMinZ + rD * 0.05f, sp.inMaxZ - rD * 0.14f, fy, fy + rH * 0.72f); // Right display/shelves
        if (mesh == MeshID::BankBuilding) {
            // 6 Classical Front Portico Columns
            for (float colX : {-0.42f, -0.31f, -0.205f, 0.205f, 0.31f, 0.42f}) {
                emitLocalNorm(colX - 0.044f, colX + 0.044f, 0.326f, 0.414f, 0.0f, 0.76f);
            }
        } else if (mesh == MeshID::JewelryStore) {
            // Twin protruding showcase bay windows flanking front entrance
            emitLocalNorm(-0.455f, -0.195f, 0.42f, 0.495f, 0.0f, 0.62f);
            emitLocalNorm( 0.195f,  0.455f, 0.42f, 0.495f, 0.0f, 0.62f);
        }
    } else if (sp.theme == 3) {
        // Warehouse Freight Bay (matches theme 3)
        emitLocalNorm(sp.inMinX + 0.008f, sp.inMinX + rW * 0.19f, sp.inMinZ + rD * 0.08f, sp.inMinZ + rD * 0.76f, fy, fy + rH * 0.82f); // Left racks
        emitLocalNorm(sp.inMaxX - rW * 0.19f, sp.inMaxX - 0.008f, sp.inMinZ + rD * 0.08f, sp.inMinZ + rD * 0.76f, fy, fy + rH * 0.82f); // Right racks
        emitLocalNorm(rCx - rW * 0.305f, rCx + rW * 0.305f, sp.inMinZ + rD * 0.04f, sp.inMinZ + rD * 0.22f, fy, fy + rH * 0.48f);       // Back pallets
    } else if (sp.theme == 4) {
        // Police HQ Precinct Lobby (matches theme 4)
        const float dz = rCz - rD * 0.10f;
        emitLocalNorm(rCx - rW * 0.295f, rCx + rW * 0.295f, dz - rD * 0.075f, dz + rD * 0.075f, fy, fy + rH * 0.40f);             // Booking desk
        emitLocalNorm(sp.inMinX + rW * 0.035f, sp.inMinX + rW * 0.145f, rCz - rD * 0.08f, rCz + rD * 0.22f, fy, fy + rH * 0.20f); // Left bench
        emitLocalNorm(sp.inMaxX - rW * 0.145f, sp.inMaxX - rW * 0.035f, rCz - rD * 0.08f, rCz + rD * 0.22f, fy, fy + rH * 0.20f); // Right bench
        for (float colX : {-0.26f, -0.175f, 0.175f, 0.26f}) {
            emitLocalNorm(colX - 0.024f, colX + 0.024f, 0.451f, 0.499f, 0.0f, 0.54f);
        }
    } else if (sp.theme == 5) {
        // Hospital ER Clinical Lobby (matches theme 5)
        const float nz = sp.inMinZ + rD * 0.24f;
        emitLocalNorm(rCx - rW * 0.24f, rCx + rW * 0.24f, nz - rD * 0.07f, nz + rD * 0.07f, fy, fy + rH * 0.34f);                 // Nurse triage desk
        emitLocalNorm(sp.inMinX + rW * 0.05f, sp.inMinX + rW * 0.24f, rCz - rD * 0.08f, rCz + rD * 0.25f, fy, fy + rH * 0.55f);   // Left gurney bay
        emitLocalNorm(sp.inMaxX - rW * 0.24f, sp.inMaxX - rW * 0.05f, rCz - rD * 0.08f, rCz + rD * 0.25f, fy, fy + rH * 0.55f);   // Right gurney bay
        for (float colX : {-0.315f, 0.315f}) {
            emitLocalNorm(colX - 0.024f, colX + 0.024f, 0.481f, 0.529f, 0.0f, 0.30f);
        }
    } else if (mesh == MeshID::GraveMausoleum) {
        // Central Marble Sarcophagus Bier
        emitLocalNorm(-0.19f, 0.19f, -0.32f, 0.08f, fy, fy + 0.265f);
    } else if (mesh == MeshID::HotelCasino) {
        // Ground-floor Curved Concierge Desk along North wall
        emitLocalNorm(-0.22f, 0.22f, -0.445f, -0.310f, fy, fy + 0.055f);
        // Staircase Inner Balustrade + 2nd-Floor Stairwell Safety Guardrail (blocks clipping sideways through stairs & falling off Floor 2!)
        emitLocalNorm(0.346f, 0.362f, -0.260f, 0.345f, fy, 0.228f);
        // 3 2nd-Floor Suite Partition Walls (strictly on Floor 2: y in [0.118 .. 0.228])
        emitLocalNorm(-0.108f, -0.092f, -0.466f, -0.150f, 0.118f, 0.228f);
        emitLocalNorm(-0.460f, -0.260f, -0.042f, -0.026f, 0.118f, 0.228f);
        emitLocalNorm(-0.088f, -0.072f,  0.140f,  0.456f, 0.118f, 0.228f);
        // 4 2nd-Floor King-Size Hotel Beds (strictly on Floor 2: y in [0.118 .. 0.155])
        emitLocalNorm(-0.316f, -0.244f, -0.404f, -0.276f, 0.118f, 0.155f); // Suite 201
        emitLocalNorm( 0.044f,  0.116f, -0.404f, -0.276f, 0.118f, 0.155f); // Suite 202
        emitLocalNorm(-0.388f, -0.292f,  0.188f,  0.292f, 0.118f, 0.155f); // Suite 203
        emitLocalNorm( 0.064f,  0.136f,  0.196f,  0.324f, 0.118f, 0.155f); // Suite 204
    } else if (mesh == MeshID::SchoolBuilding) {
        // 2 Classroom Teacher Desks + 2x6 Student Desks + 4 Front Portico Columns
        for (float bx : {-0.26f, 0.26f}) {
            emitLocalNorm(bx - 0.06f, bx + 0.06f, -0.382f, -0.312f, fy, fy + 0.065f);
            for (int r = 0; r < 2; ++r) {
                for (int col = -1; col <= 1; ++col) {
                    float dx = bx + float(col) * 0.085f;
                    float dz = -0.202f + float(r) * 0.16f;
                    emitLocalNorm(dx - 0.028f, dx + 0.028f, dz - 0.028f, dz + 0.028f, fy, fy + 0.055f);
                }
            }
        }
        for (float colX : {-0.20f, -0.14f, 0.14f, 0.20f}) {
            emitLocalNorm(colX - 0.020f, colX + 0.020f, 0.520f, 0.560f, 0.0f, 0.44f);
        }
    } else if (mesh == MeshID::SeaCave) {
        // Smuggler Cargo Crates & Brass-Banded Treasure Chest inside the Sea Cave!
        emitLocalNorm(-0.24f, -0.12f, -0.36f, -0.24f, fy, 0.235f);
        emitLocalNorm( 0.10f,  0.22f, -0.38f, -0.29f, fy, 0.140f);
    }

    outFirstIdx = firstIdx;
    outCount    = count;

    // Register exact interior footprint box for rain occlusion & exact floor elevation support!
    const float ibLocalCx = 0.5f * (sp.extMinX + sp.extMaxX) * w;
    const float ibLocalCz = 0.5f * (sp.extMinZ + sp.extMaxZ) * d;
    BuildingInteriorBox ibox;
    ibox.center    = {cx + c * ibLocalCx + s * ibLocalCz, padY, cz - s * ibLocalCx + c * ibLocalCz};
    ibox.floorY    = padY;
    ibox.floorTopY = padY + sp.floorTopY * h;
    ibox.roofY     = padY + h;
    ibox.halfW     = 0.5f * (sp.extMaxX - sp.extMinX) * w;
    ibox.halfD     = 0.5f * (sp.extMaxZ - sp.extMinZ) * d;
    ibox.maxRadius = std::sqrt(ibox.halfW * ibox.halfW + ibox.halfD * ibox.halfD) + 0.5f;
    ibox.cosYaw    = c;
    ibox.sinYaw    = s;
    m_allBuildingInteriors.push_back(ibox);
}

bool CityWorld::resolveCircleCollision(Vec2& posXZ, float radius, float entityY, float entityHeight, Vec2* outNormal) const {
    if (m_spatialGrid.empty()) return false;

    bool hitAny = false;
    Vec2 accumNormal{0.0f, 0.0f};

    // 2-pass iterative resolution prevents squeezing through indoor L-corners or doorway jambs!
    for (int iter = 0; iter < 2; ++iter) {
        bool hitThisPass = false;

        int x0 = std::clamp(int(std::floor((posXZ.x - radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
        int x1 = std::clamp(int(std::floor((posXZ.x + radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
        int z0 = std::clamp(int(std::floor((posXZ.y - radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
        int z1 = std::clamp(int(std::floor((posXZ.y + radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

        auto resolveOne = [&](uint32_t id) {
            const auto& col = m_colliders[id];
            if (col.disabled) return;
            if (col.isPier && entityY >= col.box.max.y - 0.55f) return;
            if (entityY + entityHeight <= col.box.min.y || entityY >= col.box.max.y) return;

            if (col.isOriented) {
                const float c = col.cosYaw;
                const float s = col.sinYaw;
                const float relX = posXZ.x - col.centerXZ.x;
                const float relZ = posXZ.y - col.centerXZ.y;
                // Inverse of Mat4::rotateY(yaw): lx = c*dx - s*dz, lz = s*dx + c*dz
                const float lx =  c * relX - s * relZ;
                const float lz =  s * relX + c * relZ;

                const float clx = clampf(lx, -col.halfXZ.x, col.halfXZ.x);
                const float clz = clampf(lz, -col.halfXZ.y, col.halfXZ.y);
                const float dlx = lx - clx;
                const float dlz = lz - clz;
                const float distSq = dlx * dlx + dlz * dlz;

                if (distSq < radius * radius) {
                    hitAny = true;
                    hitThisPass = true;
                    Vec2 localN{0.0f, 0.0f};
                    float push = 0.0f;
                    if (distSq > 1e-8f) {
                        float dist = std::sqrt(distSq);
                        push = radius - dist;
                        localN = {dlx / dist, dlz / dist};
                    } else {
                        float dL = std::abs(lx + col.halfXZ.x);
                        float dR = std::abs(col.halfXZ.x - lx);
                        float dB = std::abs(lz + col.halfXZ.y);
                        float dT = std::abs(col.halfXZ.y - lz);
                        float m = std::min(std::min(dL, dR), std::min(dB, dT));
                        if (m == dL)      { push = dL + radius; localN = {-1.0f,  0.0f}; }
                        else if (m == dR) { push = dR + radius; localN = { 1.0f,  0.0f}; }
                        else if (m == dB) { push = dB + radius; localN = { 0.0f, -1.0f}; }
                        else              { push = dT + radius; localN = { 0.0f,  1.0f}; }
                    }
                    // Rotate pushout normal back to world space: wx = c*nlx + s*nlz, wz = -s*nlx + c*nlz
                    Vec2 worldN{c * localN.x + s * localN.y, -s * localN.x + c * localN.y};
                    posXZ.x += worldN.x * push;
                    posXZ.y += worldN.y * push;
                    accumNormal += worldN;
                }
                return;
            }

            float cxCol = clampf(posXZ.x, col.box.min.x, col.box.max.x);
            float czCol = clampf(posXZ.y, col.box.min.z, col.box.max.z);
            float dx = posXZ.x - cxCol;
            float dz = posXZ.y - czCol;
            float distSq = dx * dx + dz * dz;

            if (distSq < radius * radius) {
                hitAny = true;
                hitThisPass = true;
                if (distSq > 1e-8f) {
                    float dist = std::sqrt(distSq);
                    float push = radius - dist;
                    Vec2 n{dx / dist, dz / dist};
                    posXZ.x += n.x * push;
                    posXZ.y += n.y * push;
                    accumNormal += n;
                } else {
                    float dL = std::abs(posXZ.x - col.box.min.x);
                    float dR = std::abs(col.box.max.x - posXZ.x);
                    float dB = std::abs(posXZ.y - col.box.min.z);
                    float dT = std::abs(col.box.max.z - posXZ.y);
                    float m = std::min(std::min(dL, dR), std::min(dB, dT));
                    Vec2 n{0.0f, 0.0f};
                    if (m == dL)      { posXZ.x = col.box.min.x - radius; n = {-1.0f,  0.0f}; }
                    else if (m == dR) { posXZ.x = col.box.max.x + radius; n = { 1.0f,  0.0f}; }
                    else if (m == dB) { posXZ.y = col.box.min.z - radius; n = { 0.0f, -1.0f}; }
                    else              { posXZ.y = col.box.max.z + radius; n = { 0.0f,  1.0f}; }
                    accumNormal += n;
                }
            }
        };

        if (x0 == x1 && z0 == z1) {
            const auto& bucket = m_spatialGrid[static_cast<size_t>(gridIndex(x0, z0))];
            for (uint32_t id : bucket) {
                resolveOne(id);
            }
        } else {
            std::array<uint32_t, 128> visited;
            uint32_t visitedCount = 0;

            for (int gz = z0; gz <= z1; ++gz) {
                for (int gx = x0; gx <= x1; ++gx) {
                    const auto& bucket = m_spatialGrid[static_cast<size_t>(gridIndex(gx, gz))];
                    for (uint32_t id : bucket) {
                        bool seen = false;
                        for (uint32_t k = 0; k < visitedCount; ++k) {
                            if (visited[k] == id) { seen = true; break; }
                        }
                        if (seen) continue;
                        if (visitedCount < visited.size()) visited[visitedCount++] = id;
                        resolveOne(id);
                    }
                }
            }
        }

        if (!hitThisPass) break;
    }

    if (hitAny && outNormal) {
        float l = accumNormal.length();
        *outNormal = (l > 1e-5f) ? (accumNormal / l) : Vec2{0.0f, 1.0f};
    }
    return hitAny;
}

bool CityWorld::raycastBuildings(const Vec3& origin, const Vec3& dir, float maxDist, float& outHitDist, Vec3& outNormal) const {
    if (m_spatialGrid.empty() || maxDist <= 0.0f) return false;
    Vec3 d = normalize(dir);
    Vec3 invD{
        std::abs(d.x) > 1e-7f ? (1.0f / d.x) : 1e30f,
        std::abs(d.y) > 1e-7f ? (1.0f / d.y) : 1e30f,
        std::abs(d.z) > 1e-7f ? (1.0f / d.z) : 1e30f
    };

    // Clip ray to 2D spatial grid bounds [GRID_MIN, GRID_MAX]^2 before Amanatides & Woo DDA
    constexpr float kGridMax = GRID_MIN + float(GRID_DIM) * GRID_CELL;
    float tStart = 0.0f;
    float tEnd   = maxDist;

    if (std::abs(d.x) > 1e-7f) {
        float tx0 = (GRID_MIN - origin.x) * invD.x;
        float tx1 = (kGridMax - origin.x) * invD.x;
        tStart = std::max(tStart, std::min(tx0, tx1));
        tEnd   = std::min(tEnd,   std::max(tx0, tx1));
    } else if (origin.x < GRID_MIN || origin.x > kGridMax) {
        return false;
    }

    if (std::abs(d.z) > 1e-7f) {
        float tz0 = (GRID_MIN - origin.z) * invD.z;
        float tz1 = (kGridMax - origin.z) * invD.z;
        tStart = std::max(tStart, std::min(tz0, tz1));
        tEnd   = std::min(tEnd,   std::max(tz0, tz1));
    } else if (origin.z < GRID_MIN || origin.z > kGridMax) {
        return false;
    }

    if (tStart > tEnd) return false;

    float bestT = maxDist;
    Vec3 bestNormal{0.0f, 1.0f, 0.0f};
    bool hit = false;

    auto testCollider = [&](const BuildingCollider& col) {
        if (!col.isOriented) {
            const AABB& b = col.box;
            float tx1 = (b.min.x - origin.x) * invD.x;
            float tx2 = (b.max.x - origin.x) * invD.x;
            float tminX = std::min(tx1, tx2);
            float tmaxX = std::max(tx1, tx2);

            float ty1 = (b.min.y - origin.y) * invD.y;
            float ty2 = (b.max.y - origin.y) * invD.y;
            float tminY = std::min(ty1, ty2);
            float tmaxY = std::max(ty1, ty2);

            float tz1 = (b.min.z - origin.z) * invD.z;
            float tz2 = (b.max.z - origin.z) * invD.z;
            float tminZ = std::min(tz1, tz2);
            float tmaxZ = std::max(tz1, tz2);

            float tEnter = std::max(std::max(tminX, tminY), tminZ);
            float tExit  = std::min(std::min(tmaxX, tmaxY), tmaxZ);

            if (tExit >= std::max(tEnter, 0.001f) && tEnter < bestT) {
                float tHit = (tEnter >= 0.001f) ? tEnter : tExit;
                if (tHit < bestT) {
                    bestT = tHit;
                    hit = true;
                    if (tEnter == tminX)      bestNormal = Vec3(d.x > 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f);
                    else if (tEnter == tminY) bestNormal = Vec3(0.0f, d.y > 0.0f ? -1.0f : 1.0f, 0.0f);
                    else                      bestNormal = Vec3(0.0f, 0.0f, d.z > 0.0f ? -1.0f : 1.0f);
                }
            }
            return;
        }

        // Transform ray origin & direction into OBB local frame (inverse Mat4::rotateY(yaw))
        const float c = col.cosYaw;
        const float s = col.sinYaw;
        const float relX = origin.x - col.centerXZ.x;
        const float relZ = origin.z - col.centerXZ.y;
        const float loX =  c * relX - s * relZ;
        const float loZ =  s * relX + c * relZ;
        const float ldX =  c * d.x  - s * d.z;
        const float ldZ =  s * d.x  + c * d.z;

        float tminX = -1e30f, tmaxX = 1e30f;
        if (std::abs(ldX) > 1e-7f) {
            float invLx = 1.0f / ldX;
            float tx1 = (-col.halfXZ.x - loX) * invLx;
            float tx2 = ( col.halfXZ.x - loX) * invLx;
            tminX = std::min(tx1, tx2);
            tmaxX = std::max(tx1, tx2);
        } else if (loX < -col.halfXZ.x || loX > col.halfXZ.x) {
            return;
        }

        float tminY = -1e30f, tmaxY = 1e30f;
        if (std::abs(d.y) > 1e-7f) {
            float ty1 = (col.box.min.y - origin.y) * invD.y;
            float ty2 = (col.box.max.y - origin.y) * invD.y;
            tminY = std::min(ty1, ty2);
            tmaxY = std::max(ty1, ty2);
        } else if (origin.y < col.box.min.y || origin.y > col.box.max.y) {
            return;
        }

        float tminZ = -1e30f, tmaxZ = 1e30f;
        if (std::abs(ldZ) > 1e-7f) {
            float invLz = 1.0f / ldZ;
            float tz1 = (-col.halfXZ.y - loZ) * invLz;
            float tz2 = ( col.halfXZ.y - loZ) * invLz;
            tminZ = std::min(tz1, tz2);
            tmaxZ = std::max(tz1, tz2);
        } else if (loZ < -col.halfXZ.y || loZ > col.halfXZ.y) {
            return;
        }

        float tEnter = std::max(std::max(tminX, tminY), tminZ);
        float tExit  = std::min(std::min(tmaxX, tmaxY), tmaxZ);

        if (tExit >= std::max(tEnter, 0.001f) && tEnter < bestT) {
            float tHit = (tEnter >= 0.001f) ? tEnter : tExit;
            if (tHit < bestT) {
                bestT = tHit;
                hit = true;
                Vec3 localN{0.0f, 0.0f, 0.0f};
                if (tEnter == tminX)      localN = Vec3(ldX > 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f);
                else if (tEnter == tminY) localN = Vec3(0.0f, d.y > 0.0f ? -1.0f : 1.0f, 0.0f);
                else                      localN = Vec3(0.0f, 0.0f, ldZ > 0.0f ? -1.0f : 1.0f);
                // Rotate hit normal back to world space: wx = c*nx + s*nz, wz = -s*nx + c*nz
                bestNormal = Vec3{
                    c * localN.x + s * localN.z,
                    localN.y,
                    -s * localN.x + c * localN.z
                };
            }
        }
    };

    // Exact 2D Amanatides & Woo grid DDA traversal across m_spatialGrid
    float startX = origin.x + d.x * tStart;
    float startZ = origin.z + d.z * tStart;
    int gx = std::clamp(int(std::floor((startX - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int gz = std::clamp(int(std::floor((startZ - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

    int stepX = (d.x > 1e-7f) ? 1 : (d.x < -1e-7f ? -1 : 0);
    int stepZ = (d.z > 1e-7f) ? 1 : (d.z < -1e-7f ? -1 : 0);
    float tDeltaX = (stepX != 0) ? (GRID_CELL / std::abs(d.x)) : 1e30f;
    float tDeltaZ = (stepZ != 0) ? (GRID_CELL / std::abs(d.z)) : 1e30f;

    float tMaxX = 1e30f;
    if (stepX > 0) {
        tMaxX = std::max(tStart, (GRID_MIN + float(gx + 1) * GRID_CELL - origin.x) * invD.x);
    } else if (stepX < 0) {
        tMaxX = std::max(tStart, (GRID_MIN + float(gx) * GRID_CELL - origin.x) * invD.x);
    }

    float tMaxZ = 1e30f;
    if (stepZ > 0) {
        tMaxZ = std::max(tStart, (GRID_MIN + float(gz + 1) * GRID_CELL - origin.z) * invD.z);
    } else if (stepZ < 0) {
        tMaxZ = std::max(tStart, (GRID_MIN + float(gz) * GRID_CELL - origin.z) * invD.z);
    }

    std::array<uint32_t, 256> visited;
    uint32_t visitedCount = 0;

    float tCellEnter = tStart;
    while (tCellEnter <= bestT && tCellEnter <= tEnd) {
        const auto& bucket = m_spatialGrid[static_cast<size_t>(gridIndex(gx, gz))];
        for (uint32_t id : bucket) {
            bool seen = false;
            for (uint32_t k = 0; k < visitedCount; ++k) {
                if (visited[k] == id) { seen = true; break; }
            }
            if (seen) continue;
            if (visitedCount < visited.size()) visited[visitedCount++] = id;
            if (!m_colliders[id].disabled) testCollider(m_colliders[id]);
        }

        if (tMaxX < tMaxZ) {
            tCellEnter = tMaxX;
            tMaxX += tDeltaX;
            gx += stepX;
            if (gx < 0 || gx >= GRID_DIM) break;
        } else {
            tCellEnter = tMaxZ;
            tMaxZ += tDeltaZ;
            gz += stepZ;
            if (gz < 0 || gz >= GRID_DIM) break;
        }
    }

    if (hit) {
        outHitDist = bestT;
        outNormal  = bestNormal;
    }
    return hit;
}

// ============================================================================
// Procedural Coastal Metropolis Generation (GTIP) — 4096^2 Heightmap & Pads
// ============================================================================
void CityWorld::generate(uint32_t seed) {
    using ProfileClock = std::chrono::steady_clock;
    auto profMs = [](ProfileClock::time_point a, ProfileClock::time_point b) -> double {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    const auto tCityStart = ProfileClock::now();
    m_staticInstances.clear();
    m_colliders.clear();
    m_roadNodes.clear();
    m_roadEdges.clear();
    m_dirtTrails.clear();
    m_streetLamps.clear();
    m_dockSpawns.clear();
    m_parkedCarSpawns.clear();
    m_pedSpawnPoints.clear();
    m_stores.clear();
    m_automaticDoors.clear();
    m_trafficSignals.clear();
    m_trafficSignalDisabled.clear();
    m_destructibleBuildings.clear();
    m_destructibleProps.clear();
    m_staticDecals.clear();
    m_carvedPads.clear();
    m_bridges.clear();
    m_extraPiers.clear();
    m_enterableBuildings.clear();
    m_animalSpawns.clear();
    m_squirrelSpawns.clear();
    m_beeHiveSpawns.clear();
    m_policeStation = PoliceStationInfo{};
    m_amusementPark = AmusementParkInfo{};
    m_hospital = HospitalInfo{};
    m_graveyard = GraveyardInfo{};
    m_beachBar = BeachBarInfo{};
    m_hotelCasino = HotelCasinoInfo{};
    m_deliveryDepot = DeliveryDepotInfo{};
    m_zooRanger = ZooRangerInfo{};
    m_seaCaves.clear();
    m_dragonCave = DragonCaveInfo{};
    m_waterDragonCave = DragonCaveInfo{};
    m_volcano = VolcanoInfo{};
    m_volcano.valid        = true;
    m_volcano.center       = {45.0f, 0.0f, -892.0f};
    m_volcano.craterPos    = {45.0f, 92.0f, -892.0f};
    m_volcano.caveCenter   = {45.0f, 1.85f, -956.0f};
    m_volcano.caveMouthPos = {45.0f, 1.85f, -969.0f};
    m_volcano.gemPos       = {45.0f, 1.97f, -951.5f};
    m_volcano.caveYaw      = PI;
    m_volcano.islandRadius = 92.0f;
    m_volcano.rimHeight    = 114.0f;
    m_volcano.craterRadius = 21.0f;
    m_desertPyramid = DesertPyramidInfo{};
    m_desertPyramid.valid           = true;
    m_desertPyramid.islandCenter    = {-892.0f, 0.0f, 120.0f};
    m_desertPyramid.pyramidCenter   = {-892.0f, 6.2f, 120.0f};
    m_desertPyramid.floorY          = 6.32f;
    m_desertPyramid.doorPos         = {-874.2f, 6.32f, 120.0f};
    m_desertPyramid.interiorCenter  = {-892.0f, 6.32f, 120.0f};
    m_desertPyramid.flamethrowerPos = {-892.0f, 7.65f, 120.0f};
    m_desertPyramid.pyramidYaw      = HALF_PI;
    m_desertPyramid.halfW           = 18.0f;
    m_desertPyramid.halfD           = 18.0f;
    m_desertPyramid.height          = 26.0f;
    m_desertPyramid.islandRadius    = 86.0f;
    m_desertPyramid.doorHalfW       = 2.2f;
    m_desertPyramid.doorHeight      = 4.6f;
    m_desertPyramid.gemNames[0]     = "RUBY OF CENTRAL PARK";
    m_desertPyramid.gemNames[1]     = "EMERALD OF WHISPERING PINES";
    m_desertPyramid.gemNames[2]     = "SAPPHIRE OF CORAL COAST";
    m_desertPyramid.gemNames[3]     = "AMETHYST OF THE GRAVEYARD";
    m_snowIsland = SnowIslandInfo{};
    m_snowIsland.valid         = true;
    m_snowIsland.islandCenter  = {1015.0f, 0.0f, 95.0f};
    m_snowIsland.caveCenter    = {1015.0f, 7.6f, 95.0f};
    m_snowIsland.floorY        = 7.72f;
    m_snowIsland.caveMouthPos  = {993.0f, 7.72f, 95.0f};
    m_snowIsland.diamondPos    = {1007.0f, 8.20f, 95.0f};
    m_snowIsland.frozenYetiPos = {1022.0f, 7.72f, 95.0f};
    m_snowIsland.caveYaw       = -HALF_PI; // West-facing cavern entrance (-X) toward the city!
    m_snowIsland.halfW         = 21.0f;
    m_snowIsland.halfD         = 22.0f;
    m_snowIsland.height        = 24.0f;
    m_snowIsland.islandRadius  = 138.0f;
    m_rainforestIsland = RainforestIslandInfo{};
    m_rainforestIsland.valid          = true;
    m_rainforestIsland.islandCenter   = {120.0f, 0.0f, 985.0f};
    m_rainforestIsland.palaceCenter   = {120.0f, 8.4f, 992.0f};
    m_rainforestIsland.floorY         = 8.54f;
    m_rainforestIsland.doorPos        = {120.0f, 8.54f, 973.0f};
    m_rainforestIsland.interiorCenter = {120.0f, 8.54f, 992.0f};
    m_rainforestIsland.kingTigerPos   = {120.0f, 8.54f, 1002.0f};
    m_rainforestIsland.palaceYaw      = PI; // North-facing grand temple doorway (-Z toward city!)
    m_rainforestIsland.halfW          = 19.0f;
    m_rainforestIsland.halfD          = 19.0f;
    m_rainforestIsland.height         = 22.0f;
    m_rainforestIsland.islandRadius   = 152.0f;
    m_rainforestIsland.doorHalfW      = 2.7f;
    m_rainforestIsland.doorHeight     = 6.2f;
    m_rainforestIsland.doorColliderIdx = -1;
    m_rainforestIsland.leafNames[0]   = "SUNBURST CANOPY LEAF";
    m_rainforestIsland.leafNames[1]   = "MONSOON CLIFF LEAF";
    m_rainforestIsland.leafNames[2]   = "EMERALD LAGOON LEAF";
    m_rainforestIsland.leafNames[3]   = "ANCIENT BANYAN LEAF";
    m_radioTower = RadioTowerInfo{};
    m_radioTower.valid       = true;
    m_radioTower.basePos     = {-228.0f, GROUND_LEVEL, -445.0f};
    m_radioTower.towerHeight = 32.0f;
    m_radioTower.deckHalfW   = 3.8f;
    m_cloudCity = RainbowCloudCityInfo{};
    m_cloudCity.valid             = true;
    m_cloudCity.templePos         = {-560.0f, GROUND_LEVEL, 386.0f}; // Wide-open sunlit Southwest Meadow Field!
    m_cloudCity.teleporterPos     = {-560.0f, GROUND_LEVEL, 400.0f}; // Rainbow Bridge / Sky Teleporter right at (-560, 400)!
    m_cloudCity.cloudCityCenter   = {-560.0f, 620.0f, 476.0f};       // Floating Cloud City high in the unreachable sky realm (y = 620m)!
    m_cloudCity.cloudReturnPadPos = {-560.0f, 620.0f, 438.0f};
    m_cloudCity.cloudDeckY        = 620.0f;
    m_cloudCity.cloudCityRadius   = 46.0f;
    m_catTemple = CatTempleInfo{};
    m_catTemple.valid             = true;
    m_catTemple.templePos         = {-532.0f, GROUND_LEVEL, 386.0f};   // Right beside the Small Rainbow Temple (-560, 386)!
    m_catTemple.chamberCenter     = {-532.0f, -48.0f, 386.0f};         // Deep underground chamber 60m beneath the Cat Temple!
    m_catTemple.returnPortalPos   = {-532.0f, -47.84f, 402.0f};
    m_catTemple.floorY            = -48.0f;
    m_catTemple.halfW             = 21.0f;
    m_catTemple.halfD             = 21.0f;
    m_catTemple.ceilingH          = 10.5f;
    m_dinoBreakoutKiosk = DinoBreakoutKioskInfo{};
    m_dinoBreakoutKiosk.valid     = true;
    m_dinoBreakoutKiosk.kioskPos  = {-14.8f, GROUND_LEVEL, -561.5f};
    m_dinoIsland = DinoIslandInfo{};
    m_dinoIsland.valid                = true;
    m_dinoIsland.islandCenter         = {308.0f, 0.0f, -896.0f};
    m_dinoIsland.skullPos             = {308.0f, 7.4f, -896.0f};
    m_dinoIsland.skeletalDinoSpawnPos = {308.0f, 7.4f, -882.0f};
    m_dinoIsland.islandRadius         = 132.0f;
    m_dinoIsland.boneNames[0]         = "VOLCANO OVERLOOK FEMUR";
    m_dinoIsland.boneNames[1]         = "FERN GROVE RIB BONE";
    m_dinoIsland.boneNames[2]         = "NORTHERN CRAG VERTEBRA";
    m_dinoIsland.boneNames[3]         = "JUNGLE CANOPY CLAW";
    m_dinoIsland.boneNames[4]         = "EASTERN LAGOON TIBIA";
    m_dinoIsland.boneNames[5]         = "SOUTH TRAIL JAWBONE";
    m_coralReefZones.clear();
    m_undergroundBase = UndergroundBaseInfo{};
    m_school = SchoolInfo{};
    m_houses.clear();
    m_beachSpots.clear();
    m_allBuildingInteriors.clear();
    m_pierBoxes.clear();
    m_spatialGrid.assign(size_t(GRID_DIM) * GRID_DIM, {});
    m_propGrid.assign(size_t(GRID_DIM) * GRID_DIM, {});
    m_decalGrid.assign(size_t(COARSE_GRID_DIM) * COARSE_GRID_DIM, {});
    m_lampGrid.assign(size_t(COARSE_GRID_DIM) * COARSE_GRID_DIM, {});
    m_signalGrid.assign(size_t(COARSE_GRID_DIM) * COARSE_GRID_DIM, {});
    m_dirtyStaticInstances.clear();
    m_dirtyStaticFlags.clear();

    m_staticInstances.reserve(30000);
    m_colliders.reserve(6400);
    m_pedSpawnPoints.reserve(1400);
    m_trafficSignals.reserve(320);
    m_carvedPads.reserve(1100);

    std::unordered_map<uint32_t, int32_t> instanceToCollider;
    instanceToCollider.reserve(2048);

    Rng rng(seed);
    const auto tAfterSetup = ProfileClock::now();

    // ------------------------------------------------------------------------
    // PHASE 1: Hybrid Road Network
    //   1A. Central Downtown Grid ONLY (gx in [-3..+3], gz in [-3..+2], 72m blocks)
    //   1B. Organic Winding Outskirts Paved Roads (Catmull-Rom curves: Hills, Coast, Industrial, Bridges)
    //   1C. Only 2 Sparse Winding Mountain Roads through Whispering Pines Forest
    //   1D. 6 Winding Packed-Earth Dirt Trails weaving through Whispering Pines Forest!
    // ------------------------------------------------------------------------
    constexpr int GMIN = -3;
    constexpr int GMAX =  3;
    constexpr int ZMIN = -3;
    constexpr int ZMAX =  2;
    constexpr int GXSPAN = GMAX - GMIN + 1; // 7
    constexpr int GZSPAN = ZMAX - ZMIN + 1; // 6
    std::array<int, GXSPAN * GZSPAN> nodeGrid{};
    nodeGrid.fill(-1);

    auto gridIdx = [&](int gx, int gz) -> int {
        return (gz - ZMIN) * GXSPAN + (gx - GMIN);
    };

    auto edgeIsDryLand = [](const Vec2& a, const Vec2& b, float margin = 6.0f) -> bool {
        for (int s = 1; s <= 5; ++s) {
            float t = float(s) / 6.0f;
            float mx = lerpf(a.x, b.x, t);
            float mz = lerpf(a.y, b.y, t);
            if (evaluateSolidLandSignedDist(mx, mz) < margin) return false;
        }
        return true;
    };

    auto pointInsideParkOrZoo = [](float x, float z) -> bool {
        if (x > -206.0f && x < -82.0f && z > -134.0f && z < -10.0f) return true; // Emerald Central Park
        if (x >  154.0f && x < 350.0f && z > -278.0f && z < -82.0f) return true; // Grand Theft City Zoo
        return false;
    };

    // 1A. Central Downtown Orthogonal Grid ([-216..+216] x [-216..+144])
    for (int gz = ZMIN; gz <= ZMAX; ++gz) {
        for (int gx = GMIN; gx <= GMAX; ++gx) {
            // Keep Central Park interior & Grand Theft City Zoo interior road-free!
            if (gx == -2 && gz == -1) continue;
            if (gx ==  3 && (gz == -3 || gz == -2)) continue;
            float wx = float(gx) * BLOCK_SIZE;
            float wz = float(gz) * BLOCK_SIZE;
            if (evaluateSolidLandSignedDist(wx, wz) > 10.0f) {
                RoadNode node;
                node.pos = Vec2(wx, wz);
                node.hasTrafficLight = (std::abs(gx) <= 3 && std::abs(gz) <= 2);
                node.isGridNode = true;
                node.roadHalfWidth = ROAD_WIDTH * 0.5f; // 8.0m (16m Downtown boulevard)
                node.lightPhaseOffset = float(((gx * 3 + gz * 5) & 7)) * 1.5f;
                int id = static_cast<int>(m_roadNodes.size());
                m_roadNodes.push_back(node);
                nodeGrid[static_cast<size_t>(gridIdx(gx, gz))] = id;
            }
        }
    }

    constexpr int dx4[4] = { 1, -1,  0,  0 };
    constexpr int dz4[4] = { 0,  0,  1, -1 };

    for (int gz = ZMIN; gz <= ZMAX; ++gz) {
        for (int gx = GMIN; gx <= GMAX; ++gx) {
            int u = nodeGrid[static_cast<size_t>(gridIdx(gx, gz))];
            if (u < 0) continue;
            for (int d = 0; d < 4; ++d) {
                int nx = gx + dx4[d];
                int nz = gz + dz4[d];
                if (nx < GMIN || nx > GMAX || nz < ZMIN || nz > ZMAX) continue;
                int v = nodeGrid[static_cast<size_t>(gridIdx(nx, nz))];
                if (v < 0) continue;
                if (edgeIsDryLand(m_roadNodes[size_t(u)].pos, m_roadNodes[size_t(v)].pos)) {
                    m_roadNodes[size_t(u)].neighbors[d] = v;
                    if (d == 0 || d == 2) {
                        m_roadEdges.push_back(RoadEdge{u, v, ROAD_WIDTH * 0.5f, true, true});
                    }
                }
            }
        }
    }

    // Helpers for building smooth Catmull-Rom winding outskirts roads & linking into the graph
    auto findNearestNode = [&](const Vec2& p, float maxDist) -> int {
        int best = -1;
        float bestD2 = maxDist * maxDist;
        for (size_t i = 0; i < m_roadNodes.size(); ++i) {
            float d2 = (m_roadNodes[i].pos - p).lengthSq();
            if (d2 < bestD2) {
                bestD2 = d2;
                best = static_cast<int>(i);
            }
        }
        return best;
    };

    auto connectRoadNodes = [&](int u, int v, float halfW, bool hasSidewalks) -> bool {
        if (u < 0 || v < 0 || u == v) return false;
        auto& nu = m_roadNodes[size_t(u)];
        auto& nv = m_roadNodes[size_t(v)];
        for (int d = 0; d < 4; ++d) {
            if (nu.neighbors[d] == v) return true; // Already connected
        }
        int su = -1, sv = -1;
        for (int d = 0; d < 4; ++d) {
            if (su < 0 && nu.neighbors[d] < 0) su = d;
            if (sv < 0 && nv.neighbors[d] < 0) sv = d;
        }
        if (su < 0 || sv < 0) return false;
        nu.neighbors[su] = v;
        nv.neighbors[sv] = u;
        m_roadEdges.push_back(RoadEdge{u, v, halfW, false, hasSidewalks});
        return true;
    };

    auto addWindingRoad = [&](const std::vector<Vec2>& ctrlPts, float halfW, float stepLen, bool hasSidewalks) {
        std::vector<Vec2> poly = sampleSplinePolyline(ctrlPts, stepLen);
        int prevId = -1;
        for (size_t i = 0; i < poly.size(); ++i) {
            Vec2 pt = poly[i];
            if (evaluateSolidLandSignedDist(pt.x, pt.y) < 10.0f) {
                prevId = -1;
                continue;
            }
            if (pointInsideParkOrZoo(pt.x, pt.y)) {
                prevId = -1;
                continue;
            }
            bool isEndpoint = (i == 0 || i + 1 == poly.size());
            float snapR = isEndpoint ? 18.0f : 9.5f;
            int id = findNearestNode(pt, snapR);
            if (id < 0) {
                RoadNode node;
                node.pos = pt;
                node.hasTrafficLight = false;
                node.isGridNode = false;
                node.roadHalfWidth = halfW;
                node.lightPhaseOffset = 0.0f;
                id = static_cast<int>(m_roadNodes.size());
                m_roadNodes.push_back(node);
            }
            if (prevId >= 0 && prevId != id) {
                if (edgeIsDryLand(m_roadNodes[size_t(prevId)].pos, m_roadNodes[size_t(id)].pos, 5.0f)) {
                    connectRoadNodes(prevId, id, halfW, hasSidewalks);
                }
            }
            prevId = id;
        }
    };

    // 1B. Organic Winding Outskirts Paved Roads (12m silky-smooth 2-lane curves) + Straight Industrial Freight Avenues!
    constexpr float kWindingHalfW = 6.0f;
    // Route 1: West Hills Scenic Parkway (sweeps from Downtown NW through West Hills & SW Coast around Industrial Port)
    addWindingRoad({
        {-216.0f, -216.0f}, {-278.0f, -196.0f}, {-338.0f, -142.0f}, {-392.0f, -62.0f},
        {-448.0f,   24.0f}, {-504.0f,  118.0f}, {-528.0f,  218.0f}, {-488.0f, 326.0f},
        {-408.0f,  416.0f}, {-288.0f,  456.0f}, {-168.0f,  436.0f}
    }, kWindingHalfW, 15.0f, false);

    // Route 2: West Midtown Winding Connector (Downtown West -> West Hills Parkway)
    addWindingRoad({
        {-216.0f, 0.0f}, {-282.0f, 18.0f}, {-356.0f, -6.0f}, {-448.0f, 24.0f}
    }, kWindingHalfW, 15.0f, true);

    // Route 3: Industrial Warehouse & Port District — Clean Straight Freight Avenues & Cross-Streets!
    // (Wide 14m straight logistics avenues serving the cargo piers, open paved yards & proper warehouses!)
    auto addStraightFreightRoad = [&](const std::vector<Vec2>& pts, float halfW) {
        int prevId = -1;
        for (size_t i = 0; i < pts.size(); ++i) {
            Vec2 pt = pts[i];
            if (evaluateSolidLandSignedDist(pt.x, pt.y) < 10.0f) { prevId = -1; continue; }
            int id = findNearestNode(pt, 16.0f);
            if (id < 0) {
                RoadNode node;
                node.pos = pt;
                node.hasTrafficLight = false;
                node.isGridNode = false;
                node.roadHalfWidth = halfW;
                node.lightPhaseOffset = 0.0f;
                id = static_cast<int>(m_roadNodes.size());
                m_roadNodes.push_back(node);
            }
            if (prevId >= 0 && prevId != id && edgeIsDryLand(m_roadNodes[size_t(prevId)].pos, m_roadNodes[size_t(id)].pos, 5.0f)) {
                connectRoadNodes(prevId, id, halfW, false);
            }
            prevId = id;
        }
    };
    constexpr float kFreightHalfW = 7.0f;
    // 3A. Straight Dockside Freight Avenue (x = -144, straight south from Downtown Harbor to both Cargo Piers!)
    addStraightFreightRoad({
        {-144.0f, 144.0f}, {-144.0f, 216.0f}, {-144.0f, 296.0f}, {-144.0f, 384.0f}, {-168.0f, 436.0f}
    }, kFreightHalfW);
    // 3B. Straight Industrial Boulevard (x = -276, parallel freight corridor!)
    addStraightFreightRoad({
        {-216.0f, 144.0f}, {-276.0f, 216.0f}, {-276.0f, 296.0f}, {-276.0f, 384.0f}, {-288.0f, 456.0f}
    }, kFreightHalfW);
    // 3C. Straight Logistics Cross-Streets at z = 216, z = 296 & z = 384 (linking Piers <-> Warehouses <-> West Parkway!)
    addStraightFreightRoad({{-144.0f, 216.0f}, {-276.0f, 216.0f}, {-408.0f, 216.0f}, {-528.0f, 218.0f}}, kFreightHalfW);
    addStraightFreightRoad({{-144.0f, 296.0f}, {-276.0f, 296.0f}, {-408.0f, 296.0f}}, kFreightHalfW);
    addStraightFreightRoad({{-144.0f, 384.0f}, {-276.0f, 384.0f}, {-408.0f, 384.0f}, {-408.0f, 416.0f}}, kFreightHalfW);
    addStraightFreightRoad({{-408.0f, 216.0f}, {-408.0f, 296.0f}, {-408.0f, 384.0f}}, kFreightHalfW);

    // Route 4: East Hills & Coastal Boulevard (Zoo South Entrance -> East Hills -> East Coast -> Twin Arch Bridges -> Downtown SE)
    addWindingRoad({
        {216.0f, -72.0f}, {268.0f, -66.0f}, {348.0f, -62.0f}, {410.0f, -94.0f},
        {458.0f, -168.0f}, {516.0f, -212.0f}, {574.0f, -144.0f}, {594.0f, -42.0f},
        {578.0f,  66.0f}, {532.0f,  146.0f}, {482.0f,  182.0f}, {432.0f, 186.0f},
        {362.0f, 178.0f}, {288.0f,  186.0f}, {236.0f,  172.0f}, {216.0f, 144.0f}
    }, kWindingHalfW, 15.0f, false);

    // Route 5: East Midtown Winding Crossroad (Downtown East -> curving through East Midtown -> East Coastal Blvd)
    addWindingRoad({
        {216.0f, 72.0f}, {288.0f, 52.0f}, {366.0f, 84.0f}, {448.0f, 58.0f}, {524.0f, 92.0f}, {578.0f, 66.0f}
    }, kWindingHalfW, 15.0f, true);

    // Route 6: East Hills Scenic Link (Zoo South East -> East Midtown Crossroad)
    addWindingRoad({
        {348.0f, -62.0f}, {382.0f, 12.0f}, {366.0f, 84.0f}
    }, kWindingHalfW, 15.0f, false);

    // Route 7: South Beach Peninsula Winding Loop (connects West & East Arch Bridge South Ramps along scenic dunes!)
    addWindingRoad({
        {288.0f, 390.0f}, {252.0f, 452.0f}, {292.0f, 516.0f}, {384.0f, 536.0f},
        {482.0f, 508.0f}, {552.0f, 446.0f}, {516.0f, 394.0f}, {432.0f, 390.0f}
    }, kWindingHalfW, 15.0f, false);
    addWindingRoad({
        {288.0f, 390.0f}, {360.0f, 408.0f}, {432.0f, 390.0f}
    }, kWindingHalfW, 15.0f, false);

    // 1C. ONLY 2 Sparse Winding Mountain Roads through Whispering Pines Forest!
    // Mountain Road A: North Mountain Pass (skirts north of Zoo, climbs northern pine ridge, descends western foothills)
    addWindingRoad({
        {  0.0f, -216.0f}, {  44.0f, -286.0f}, { 112.0f, -346.0f}, { 216.0f, -378.0f},
        {334.0f, -388.0f}, { 408.0f, -448.0f}, { 346.0f, -522.0f}, { 206.0f, -552.0f},
        { 52.0f, -522.0f}, {-118.0f, -542.0f}, {-276.0f, -502.0f}, {-418.0f, -442.0f},
        {-496.0f, -334.0f}, {-522.0f, -206.0f}, {-484.0f, -82.0f}, {-448.0f,   24.0f}
    }, 5.5f, 16.0f, false);

    // Mountain Road B: Northwest Timber Spur (Downtown North-West -> joins North Mountain Pass)
    addWindingRoad({
        {-72.0f, -216.0f}, {-122.0f, -294.0f}, {-196.0f, -368.0f}, {-256.0f, -444.0f}, {-276.0f, -502.0f}
    }, 5.5f, 16.0f, false);

    // 1D. 6 Winding Packed-Earth Dirt Trails weaving through Whispering Pines Forest!
    auto addDirtTrail = [&](const std::vector<Vec2>& ctrlPts, float halfW) {
        std::vector<Vec2> poly = sampleSplinePolyline(ctrlPts, 11.0f);
        for (size_t i = 0; i + 1 < poly.size(); ++i) {
            if (evaluateSolidLandSignedDist(poly[i].x, poly[i].y) < 12.0f ||
                evaluateSolidLandSignedDist(poly[i + 1].x, poly[i + 1].y) < 12.0f) {
                continue;
            }
            if (pointInsideParkOrZoo(poly[i].x, poly[i].y) || pointInsideParkOrZoo(poly[i + 1].x, poly[i + 1].y)) {
                continue;
            }
            m_dirtTrails.push_back(DirtTrailSegment{poly[i], poly[i + 1], halfW});
        }
    };

    // Trail 1: Northern Summit Pine Ridge Trail (scenic high-mountain dirt track across north woods)
    addDirtTrail({
        {-512.0f, -488.0f}, {-392.0f, -582.0f}, {-218.0f, -618.0f}, { -28.0f, -606.0f},
        { 158.0f, -622.0f}, { 334.0f, -586.0f}, { 476.0f, -504.0f}
    }, 3.2f);
    // Trail 2: Emerald Central Park -> Whispering Pines Forest Hiking Trail (skirts cleanly around Graveyard!)
    addDirtTrail({
        {-144.0f, -152.0f}, {-186.0f, -224.0f}, {-246.0f, -276.0f}, {-262.0f, -342.0f},
        {-344.0f, -366.0f}, {-394.0f, -424.0f}, {-352.0f, -522.0f}, {-392.0f, -582.0f}
    }, 3.0f);
    // Trail 3: Zoo North Wilderness Loop (starts behind Zoo north border -> eastern pines)
    addDirtTrail({
        {252.0f, -296.0f}, {284.0f, -348.0f}, {366.0f, -366.0f}, {462.0f, -396.0f},
        {534.0f, -456.0f}, {476.0f, -504.0f}
    }, 3.0f);
    // Trail 4: Western Timber Creek Trail (rugged western mountain forest trail)
    addDirtTrail({
        {-566.0f,   62.0f}, {-596.0f,  -48.0f}, {-578.0f, -172.0f}, {-604.0f, -292.0f},
        {-572.0f, -408.0f}, {-512.0f, -488.0f}
    }, 3.1f);
    // Trail 5: Deer Glade Cross-Forest Trail (cuts through wildlife clearings & pine groves)
    addDirtTrail({
        {-412.0f, -342.0f}, {-284.0f, -374.0f}, {-146.0f, -416.0f}, {  16.0f, -428.0f},
        { 168.0f, -454.0f}, { 296.0f, -476.0f}, { 418.0f, -428.0f}
    }, 2.9f);
    // Trail 6: Pine Valley Connector Trail (links North Mountain Pass to Summit Ridge Trail)
    addDirtTrail({
        {-52.0f, -346.0f}, {-14.0f, -428.0f}, {44.0f, -506.0f}, {18.0f, -604.0f}
    }, 2.8f);

    // ------------------------------------------------------------------------
    // PHASE 2: Generate 4096x4096 Base Heightmap & Flat-Intersection Road Corridors
    // ------------------------------------------------------------------------
    const auto tAfterPhase1 = ProfileClock::now();
    buildBaseHeightmap(seed);
    const auto tAfterBaseHm = ProfileClock::now();
    smoothRoadCorridorsOnHeightmap();
    const auto tAfterSmoothRoads = ProfileClock::now();

    // ------------------------------------------------------------------------
    // PHASE 3: Plan All Buildings, Stores, Parks & Register Carved Flat Pads
    // ------------------------------------------------------------------------
    const std::array<Vec3, 6> glassTints = {{
        {0.80f, 0.90f, 0.98f}, {0.74f, 0.85f, 0.95f}, {0.86f, 0.91f, 0.96f},
        {0.70f, 0.84f, 0.90f}, {0.88f, 0.90f, 0.94f}, {0.78f, 0.87f, 0.93f}
    }};
    const std::array<Vec3, 6> towerTints = {{
        {0.93f, 0.91f, 0.88f}, {0.85f, 0.87f, 0.91f}, {0.89f, 0.85f, 0.81f},
        {0.80f, 0.84f, 0.88f}, {0.94f, 0.92f, 0.90f}, {0.83f, 0.81f, 0.79f}
    }};
    const std::array<Vec3, 6> midriseTints = {{
        {0.92f, 0.84f, 0.78f}, {0.88f, 0.85f, 0.80f}, {0.82f, 0.84f, 0.88f},
        {0.94f, 0.88f, 0.80f}, {0.86f, 0.76f, 0.72f}, {0.90f, 0.90f, 0.88f}
    }};
    const std::array<Vec3, 5> villaTints = {{
        {0.96f, 0.92f, 0.84f}, {0.94f, 0.86f, 0.78f}, {0.92f, 0.90f, 0.86f},
        {0.90f, 0.84f, 0.74f}, {0.96f, 0.94f, 0.90f}
    }};
    const std::array<Vec3, 6> containerColors = {{
        {0.76f, 0.18f, 0.16f}, {0.16f, 0.44f, 0.68f}, {0.86f, 0.46f, 0.12f},
        {0.18f, 0.46f, 0.28f}, {0.84f, 0.68f, 0.16f}, {0.24f, 0.30f, 0.44f}
    }};

    std::vector<PendingBuilding> pendingBuildings;
    std::vector<PendingEnterable> pendingEnterables;
    std::vector<PendingCrateStack> pendingCrates;
    std::vector<PendingPark> pendingParks;
    std::vector<PendingProp> pendingProps;
    pendingBuildings.reserve(960);
    pendingEnterables.reserve(8);
    pendingCrates.reserve(160);
    pendingProps.reserve(3200);

    auto queueTree = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 4.0f) return;
        DistrictType d = getDistrict(tx, tz);
        float r = rng.next01();
        PendingProp::Kind k = PendingProp::Kind::Tree;
        if (d == DistrictType::CentralPark || d == DistrictType::Zoo) {
            if (r < 0.24f)      k = PendingProp::Kind::Willow;
            else if (r < 0.48f) k = PendingProp::Kind::Blossom;
            else if (r < 0.70f) k = PendingProp::Kind::Birch;
            else if (r < 0.80f) k = PendingProp::Kind::Cypress;
            else                k = PendingProp::Kind::Tree;
        } else if (d == DistrictType::PineForest) {
            if (r < 0.36f)      k = PendingProp::Kind::Birch;
            else if (r < 0.56f) k = PendingProp::Kind::Blossom; // Autumn crimson/amber forest maple
            else if (r < 0.72f) k = PendingProp::Kind::Willow;
            else                k = PendingProp::Kind::Tree;
        } else if (d == DistrictType::BeachCoast || d == DistrictType::AmusementPark) {
            if (r < 0.48f)      k = PendingProp::Kind::Cypress;
            else if (r < 0.82f) k = PendingProp::Kind::Blossom;
            else                k = PendingProp::Kind::Tree;
        } else {
            if (r < 0.28f)      k = PendingProp::Kind::Cypress;
            else if (r < 0.52f) k = PendingProp::Kind::Blossom;
            else if (r < 0.74f) k = PendingProp::Kind::Birch;
            else                k = PendingProp::Kind::Tree;
        }
        pendingProps.push_back({k, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.88f, 1.14f), uint8_t(rng.nextU32() % 4u)});
    };
    auto queueTreeKind = [&](PendingProp::Kind kind, float tx, float tz, float scale, uint8_t variant = 0) {
        if (evaluateSolidLandSignedDist(tx, tz) < 3.0f) return;
        pendingProps.push_back({kind, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.90f, 1.12f), variant});
    };
    auto queuePalm = [&](float tx, float tz, float scale, float yaw) {
        if (evaluateSolidLandSignedDist(tx, tz) < 2.5f) return;
        pendingProps.push_back({PendingProp::Kind::Palm, tx, tz, scale, yaw, rng.range(0.90f, 1.12f), 0});
    };
    auto queuePine = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 4.0f) return;
        pendingProps.push_back({PendingProp::Kind::Pine, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.84f, 1.16f), 0});
    };
    auto queueBoulder = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 4.0f) return;
        pendingProps.push_back({PendingProp::Kind::Boulder, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.85f, 1.15f), 0});
    };
    auto queueBush = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 3.0f) return;
        pendingProps.push_back({PendingProp::Kind::Bush, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.86f, 1.14f), 0});
    };
    auto queueBench = [&](float bx, float bz, float yaw) {
        if (evaluateSolidLandSignedDist(bx, bz) < 3.0f) return;
        pendingProps.push_back({PendingProp::Kind::Bench, bx, bz, 1.0f, yaw, 1.0f, 0});
    };
    auto queueTrash = [&](float tx, float tz) {
        if (evaluateSolidLandSignedDist(tx, tz) < 3.0f) return;
        pendingProps.push_back({PendingProp::Kind::TrashBin, tx, tz, 1.0f, 0.0f, 1.0f, 0});
    };

    bool centralParkBuilt = false;
    bool zooBuilt = false;
    float centralParkY = GROUND_LEVEL + 4.0f;
    float zooCampusY   = GROUND_LEVEL + 8.0f;

    auto registerBuildingWithPad = [&](PendingBuilding b, float skirtMargin = 5.0f) {
        float baseH = std::max(GROUND_LEVEL + 0.15f, sampleHeightGridBilinear(m_heightmap, b.cx, b.cz));
        if (b.storeBp) {
            Vec3 fwd{std::sin(b.yaw), 0.0f, std::cos(b.yaw)};
            float entH = sampleHeightGridBilinear(m_heightmap,
                                                  b.cx + fwd.x * (b.d * 0.5f + 2.5f),
                                                  b.cz + fwd.z * (b.d * 0.5f + 2.5f));
            baseH = std::max(GROUND_LEVEL + 0.15f, 0.5f * (baseH + entH));
        }
        b.padY = baseH;
        m_carvedPads.push_back(BuildingPad{
            b.cx, b.cz, b.w * 0.5f, b.d * 0.5f, b.yaw, b.padY, skirtMargin, kBiomeUrban
        });
        pendingBuildings.push_back(b);
    };

    auto findStoreBlueprint = [](int bx, int bz) -> const StoreBlueprint* {
        for (const auto& bp : kStoreBlueprints) {
            if (bp.bx == bx && bp.bz == bz) return &bp;
        }
        return nullptr;
    };

    struct PromenadeSpec { float px, pz, pw, pd; };
    std::vector<PromenadeSpec> promenades;

    for (int bz = -10; bz <= 9; ++bz) {
        for (int bx = -10; bx <= 9; ++bx) {
            float cx = (float(bx) + 0.5f) * BLOCK_SIZE;
            float cz = (float(bz) + 0.5f) * BLOCK_SIZE;

            float sdCenter = evaluateSolidLandSignedDist(cx, cz);
            if (sdCenter < -18.0f) continue;

            float minX = float(bx) * BLOCK_SIZE;
            float maxX = float(bx + 1) * BLOCK_SIZE;
            float minZ = float(bz) * BLOCK_SIZE;
            float maxZ = float(bz + 1) * BLOCK_SIZE;

            if (cx > -144.0f && cx < 216.0f && cz > 144.0f && cz < 216.0f) {
                maxZ = std::min(maxZ, 182.0f);
                if (maxZ <= minZ + 4.0f) continue;
            }
            if (cx > -144.0f && cx < 190.0f && minZ >= 180.0f) {
                if (maxX > -112.0f && minX < 188.0f) {
                    if (minX < -112.0f) {
                        maxX = -112.0f;
                    } else if (maxX > 188.0f && cz > 340.0f) {
                        minX = 188.0f;
                    } else {
                        continue;
                    }
                }
            }
            if (minX >= 176.0f && maxZ > 234.0f && minZ < 342.0f) {
                if (cz < 288.0f) maxZ = std::min(maxZ, 234.0f);
                else minZ = std::max(minZ, 342.0f);
                if (maxZ <= minZ + 4.0f) continue;
            }

            float slabW = maxX - minX;
            float slabD = maxZ - minZ;
            float slabCX = (minX + maxX) * 0.5f;
            float slabCZ = (minZ + maxZ) * 0.5f;
            if (evaluateSolidLandSignedDist(slabCX, slabCZ) < 2.0f) continue;

            DistrictType dist = getDistrict(slabCX, slabCZ);
            // Only the Central Downtown Core (+ Central Park, Zoo, Harbor Promenade & east-edge store block (3,0))
            // uses the orthogonal 72m city-block grid! All outskirts & forest use organic winding-road & grove placement.
            bool inDowntownGridBlock = (bx >= -3 && bx <= 2 && bz >= -3 && bz <= 1) || (bx == 3 && bz == 0);
            bool isParkBlockArea     = (bx >= -3 && bx <= -2 && bz >= -2 && bz <= -1);
            bool isZooBlockArea      = (bx >=  2 && bx <=  4 && bz >= -4 && bz <= -2);
            bool isPromenadeArea     = (bz ==  2 && bx >= -2 && bx <=  2);
            if (!inDowntownGridBlock && !isParkBlockArea && !isZooBlockArea && !isPromenadeArea) {
                continue;
            }

            // =================================================================
            // EMERALD CENTRAL PARK (2x2 unified parkland: bx in {-3,-2}, bz in {-2,-1})
            // =================================================================
            if (bx >= -3 && bx <= -2 && bz >= -2 && bz <= -1) {
                if (!centralParkBuilt) {
                    centralParkBuilt = true;
                    float pcx = -144.0f, pcz = -72.0f;
                    centralParkY = std::max(GROUND_LEVEL + 0.5f, sampleHeightGridBilinear(m_heightmap, pcx, pcz));
                    m_carvedPads.push_back(BuildingPad{pcx, pcz, 58.0f, 58.0f, 0.0f, centralParkY, 18.0f, kBiomeGrass});
                    // Concrete Central Park Helipad terrace in SE corner of Central Park (-108, -28)
                    m_carvedPads.push_back(BuildingPad{-108.0f, -28.0f, 11.5f, 11.5f, 0.0f, centralParkY, 3.0f, kBiomeUrban});
                    m_centralParkCenter = {pcx, centralParkY, pcz};

                    // Scatter 42 lush deciduous & pine park trees avoiding helipad (-108,-28) & pond (-166,-92)
                    for (int t = 0; t < 44; ++t) {
                        float tx = pcx + rng.range(-54.0f, 54.0f);
                        float tz = pcz + rng.range(-54.0f, 54.0f);
                        // Keep central cross paths, pond basin, and helipad clearing open!
                        if (std::abs(tx - pcx) < 7.5f || std::abs(tz - pcz) < 7.5f) continue;
                        if (tx > -126.0f && tz > -46.0f) continue; // Helipad clearing
                        if (tx < -144.0f && tx > -188.0f && tz < -74.0f && tz > -110.0f) continue; // Pond clearing
                        if ((t % 3) == 0) queuePine(tx, tz, rng.range(0.95f, 1.40f));
                        else              queueTree(tx, tz, rng.range(1.05f, 1.45f));
                        if (rng.next01() < 0.60f) {
                            queueBush(tx + rng.range(-3.5f, 3.5f), tz + rng.range(-3.5f, 3.5f), rng.range(0.90f, 1.35f));
                        }
                    }
                    // Park benches along the central paved walkways
                    for (float off : {-34.0f, -18.0f, 18.0f, 34.0f}) {
                        queueBench(pcx + off, pcz - 6.2f, 0.0f);
                        queueBench(pcx + off, pcz + 6.2f, PI);
                        queueBench(pcx - 6.2f, pcz + off, HALF_PI);
                        queueBench(pcx + 6.2f, pcz + off, -HALF_PI);
                    }

                    // Reserve Underground Secret Command Base underneath Emerald Central Park + Surface Park Elevator at (-126, -72)!
                    const float baseFloorY = (centralParkY >= 17.5f) ? (centralParkY - 16.5f) : (WATER_LEVEL - 14.5f);
                    m_undergroundBase.valid       = true;
                    m_undergroundBase.elevatorPos = {pcx + 18.0f, centralParkY, pcz}; // (-126.0, centralParkY, -72.0)
                    m_undergroundBase.baseCenter  = {pcx, baseFloorY, pcz};           // (-144.0, baseFloorY, -72.0)
                    m_undergroundBase.surfaceY    = centralParkY;
                    m_undergroundBase.baseFloorY  = baseFloorY;
                    m_undergroundBase.halfW       = 26.2f;
                    m_undergroundBase.halfD       = 21.2f;
                    m_undergroundBase.ceilingH    = 10.2f;
                }
                continue;
            }

            // =================================================================
            // GRAND THEFT CITY ZOO (3x3 unified campus: bx in {2,3,4}, bz in {-4,-3,-2})
            // =================================================================
            if (bx >= 2 && bx <= 4 && bz >= -4 && bz <= -2) {
                if (!zooBuilt) {
                    zooBuilt = true;
                    float zcx = 252.0f, zcz = -180.0f;
                    zooCampusY = std::max(GROUND_LEVEL + 0.5f, sampleHeightGridBilinear(m_heightmap, zcx, zcz));
                    m_carvedPads.push_back(BuildingPad{zcx, zcz, 94.0f, 94.0f, 0.0f, zooCampusY, 24.0f, kBiomeGrass});
                    // Flat entrance pads flanking South Zoo Archway for Ranger Dispatch Kiosk & SUV bay
                    m_carvedPads.push_back(BuildingPad{239.5f, -84.0f, 2.8f, 2.4f, 0.0f, zooCampusY, 3.5f, kBiomeGrass});
                    m_carvedPads.push_back(BuildingPad{264.0f, -82.0f, 3.0f, 3.5f, 0.0f, zooCampusY, 3.5f, kBiomeGrass});
                    m_zooCenter = {zcx, zooCampusY, zcz};

                    // Trees & habitat props inside the 6 Zoo enclosures (placed cleanly around viewing paths)
                    queueTree(182.0f, -246.0f, 1.35f); queueTree(212.0f, -226.0f, 1.25f); // Elephant Savanna
                    queueBoulder(194.0f, -244.0f, 1.9f);
                    queueTree(292.0f, -246.0f, 1.45f); queueTree(322.0f, -226.0f, 1.35f); // Giraffe Acacia
                    queueBush(184.0f, -118.0f, 1.25f); queueBush(210.0f, -132.0f, 1.20f); // Zebra Plains
                    queueTree(182.0f, -134.0f, 1.15f);
                    queueBoulder(306.0f, -124.0f, 2.4f); queueBoulder(314.0f, -118.0f, 1.8f); // Lion Pride Rock
                    queueBoulder(298.0f, -130.0f, 1.6f);
                    queuePine(180.0f, -188.0f, 1.30f); queuePine(210.0f, -172.0f, 1.22f); // Grizzly Timber Ridge
                    queueBoulder(194.0f, -182.0f, 1.7f);
                    queueBoulder(322.0f, -186.0f, 1.5f); queueBoulder(292.0f, -172.0f, 1.4f); // Penguin Cove

                    // Visitor benches along the grand central Zoo promenade
                    for (float dz : {-68.0f, -36.0f, 0.0f, 36.0f, 68.0f}) {
                        queueBench(zcx - 7.5f, zcz + dz, HALF_PI);
                        queueBench(zcx + 7.5f, zcz + dz, -HALF_PI);
                    }
                    for (float dx : {-64.0f, -30.0f, 30.0f, 64.0f}) {
                        queueBench(zcx + dx, zcz - 7.5f, 0.0f);
                        queueBench(zcx + dx, zcz + 7.5f, PI);
                    }
                }
                continue;
            }

            if (bz == 2 && bx >= -2 && bx <= 2) {
                float promMinX = std::max(minX + 8.0f, -110.0f);
                float promMaxX = std::min(maxX - 8.0f, 186.0f);
                if (promMaxX > promMinX + 6.0f) {
                    float pw = promMaxX - promMinX;
                    float pd = 181.5f - 152.5f;
                    float px = (promMinX + promMaxX) * 0.5f;
                    float pz = (152.5f + 181.5f) * 0.5f;
                    promenades.push_back({px, pz, pw, pd});
                    m_carvedPads.push_back(BuildingPad{px, pz, pw * 0.5f, pd * 0.5f, 0.0f, GROUND_LEVEL, 3.5f, kBiomeUrban});
                }
                continue;
            }

            if (slabW < 42.0f || slabD < 42.0f) continue;

            // =================================================================
            // GRAND THEFT CITY POLICE PRECINCT HQ (Downtown Block bx=-2, bz=1!)
            //   Civic limestone & navy precinct, rooftop 'H' Helipad for Police
            //   Attack Chopper, twin glowing blue globe lamps & cruiser bay!
            // =================================================================
            if (bx == -2 && bz == 1) {
                float pW = 34.0f, pH = 15.5f, pD = 26.0f;
                float pCx = cx, pCz = cz - 2.0f;
                // Match surrounding avenue/sidewalk elevation so the Police HQ plaza sits flush with the streets (no sunken pit!)
                float hS = sampleHeightGridBilinear(m_heightmap, cx, cz + 28.0f);
                float hN = sampleHeightGridBilinear(m_heightmap, cx, cz - 28.0f);
                float hW = sampleHeightGridBilinear(m_heightmap, cx - 28.0f, cz);
                float hE = sampleHeightGridBilinear(m_heightmap, cx + 28.0f, cz);
                float pPadY = std::max(GROUND_LEVEL + 0.15f, 0.45f * hS + 0.20f * hW + 0.20f * hE + 0.15f * hN);

                // Carve wide flat concrete precinct plaza & cruiser apron cleanly inside the block sidewalks
                m_carvedPads.push_back(BuildingPad{cx, cz, 23.2f, 23.2f, 0.0f, pPadY, 3.5f, kBiomeUrban});

                PendingBuilding pb;
                pb.mesh = MeshID::PoliceStation;
                pb.cx = pCx; pb.cz = pCz; pb.padY = pPadY;
                pb.yaw = 0.0f; // Faces South (+Z) onto Harbor Promenade Blvd!
                pb.w = pW; pb.h = pH; pb.d = pD;
                pb.tint = {0.96f, 0.97f, 1.00f};
                pb.mat = MaterialType::BrickFacade;
                pb.rough = 0.44f; pb.metal = 0.14f; pb.emissive = 0.45f;
                pb.dist = DistrictType::Downtown;
                pb.colliderScale = 0.485f;
                pendingBuildings.push_back(pb);

                m_policeStation.valid = true;
                m_policeStation.center = {pCx, pPadY, pCz};
                m_policeStation.doorPos = {pCx, pPadY, pCz + pD * 0.5f + 2.4f};
                m_policeStation.helipadPos = {pCx, pPadY + pH + 0.14f, pCz - 0.02f * pD};
                m_policeStation.facingYaw = 0.0f;
                m_policeStation.halfW = pW * 0.5f;
                m_policeStation.halfD = pD * 0.5f;
                m_policeStation.padY = pPadY;
                m_policeStation.cruiserSpawns = {
                    {pCx - 11.5f, pPadY, pCz + pD * 0.5f + 7.5f},
                    {pCx + 11.5f, pPadY, pCz + pD * 0.5f + 7.5f},
                    {pCx,         pPadY, pCz + pD * 0.5f + 9.2f}
                };

                // Framing cypresses, benches & plaza landscaping around Police HQ
                queueTreeKind(PendingProp::Kind::Cypress, pCx - 20.5f, pCz + 13.0f, 0.95f, 0);
                queueTreeKind(PendingProp::Kind::Cypress, pCx + 20.5f, pCz + 13.0f, 0.95f, 0);
                queueBush(pCx - 14.0f, pCz + 14.5f, 0.92f);
                queueBush(pCx + 14.0f, pCz + 14.5f, 0.92f);
                queueBench(pCx - 9.5f, pCz + 16.5f, 0.0f);
                queueBench(pCx + 9.5f, pCz + 16.5f, 0.0f);
                continue;
            }

            // =================================================================
            // GRAND THEFT CITY GENERAL HOSPITAL (Downtown North Ave: bx=0, bz=-3!)
            //   Modern marble & glass emergency medical center, glowing red '+'
            //   neon facade cross, twin ER entrance beacons & ambulance bay!
            // =================================================================
            if (bx == 0 && bz == -3) {
                float hW = 36.0f, hH = 22.0f, hD = 26.0f;
                float hCx = cx, hCz = cz - 2.5f; // (36.0, -182.5)
                float hS = sampleHeightGridBilinear(m_heightmap, cx, cz + 28.0f);
                float hN = sampleHeightGridBilinear(m_heightmap, cx, cz - 28.0f);
                float hW_road = sampleHeightGridBilinear(m_heightmap, cx - 28.0f, cz);
                float hE_road = sampleHeightGridBilinear(m_heightmap, cx + 28.0f, cz);
                float hPadY = std::max(GROUND_LEVEL + 0.15f, 0.45f * hS + 0.20f * hW_road + 0.20f * hE_road + 0.15f * hN);

                // Flat concrete hospital plaza & ambulance bay flush with surrounding avenues
                m_carvedPads.push_back(BuildingPad{cx, cz, 23.2f, 23.2f, 0.0f, hPadY, 3.5f, kBiomeUrban});

                PendingBuilding hb;
                hb.mesh = MeshID::Hospital;
                hb.cx = hCx; hb.cz = hCz; hb.padY = hPadY;
                hb.yaw = 0.0f; // Faces South (+Z) onto Downtown North Ave!
                hb.w = hW; hb.h = hH; hb.d = hD;
                hb.tint = {0.98f, 0.99f, 1.00f};
                hb.mat = MaterialType::MarbleStorefront;
                hb.rough = 0.36f; hb.metal = 0.12f; hb.emissive = 0.45f;
                hb.dist = DistrictType::Hospital;
                hb.colliderScale = 0.485f;
                pendingBuildings.push_back(hb);

                m_hospital.valid = true;
                m_hospital.center = {hCx, hPadY, hCz};
                m_hospital.doorPos = {hCx, hPadY, hCz + hD * 0.5f + 2.4f};
                m_hospital.ambulanceBayPos = {hCx, hPadY, hCz + hD * 0.5f + 8.0f};
                m_hospital.facingYaw = 0.0f;
                m_hospital.halfW = hW * 0.5f;
                m_hospital.halfD = hD * 0.5f;
                m_hospital.padY = hPadY;
                m_hospital.ambulanceSpawns = {
                    {hCx - 10.5f, hPadY, hCz + hD * 0.5f + 7.5f},
                    {hCx + 10.5f, hPadY, hCz + hD * 0.5f + 7.5f}
                };

                // Framing cypresses, bushes & plaza benches outside the ambulance bay
                queueTreeKind(PendingProp::Kind::Cypress, hCx - 20.5f, hCz + 12.0f, 0.95f, 0);
                queueTreeKind(PendingProp::Kind::Cypress, hCx + 20.5f, hCz + 12.0f, 0.95f, 0);
                queueBush(hCx - 16.5f, hCz + 14.0f, 0.92f);
                queueBush(hCx + 16.5f, hCz + 14.0f, 0.92f);
                queueBench(hCx - 15.0f, hCz + 16.5f, 0.0f);
                queueBench(hCx + 15.0f, hCz + 16.5f, 0.0f);
                continue;
            }

            // =================================================================
            // THE GRAND ROYAL HOTEL & CASINO (Downtown North Ave: bx=-1, bz=-3!)
            //   Flagship Art-Deco luxury hotel & walk-in gaming casino floor
            //   with Slot Machines, Blackjack & Roulette tables, neon marquee
            //   canopy & grand red-carpet entrance plaza!
            // =================================================================
            if (bx == -1 && bz == -3) {
                float hcW = 40.0f, hcH = 48.0f, hcD = 28.0f;
                float hcCx = cx, hcCz = cz - 1.5f; // (-36.0, -181.5)
                float hS = sampleHeightGridBilinear(m_heightmap, cx, cz + 28.0f);
                float hN = sampleHeightGridBilinear(m_heightmap, cx, cz - 28.0f);
                float hW_road = sampleHeightGridBilinear(m_heightmap, cx - 28.0f, cz);
                float hE_road = sampleHeightGridBilinear(m_heightmap, cx + 28.0f, cz);
                float hcPadY = std::max(GROUND_LEVEL + 0.15f, 0.45f * hS + 0.20f * hW_road + 0.20f * hE_road + 0.15f * hN);

                // Flat luxury marble/concrete hotel plaza flush with surrounding Downtown avenues
                m_carvedPads.push_back(BuildingPad{cx, cz, 23.5f, 23.5f, 0.0f, hcPadY, 3.5f, kBiomeUrban});

                PendingBuilding hcb;
                hcb.mesh = MeshID::HotelCasino;
                hcb.cx = hcCx; hcb.cz = hcCz; hcb.padY = hcPadY;
                hcb.yaw = 0.0f; // Faces South (+Z) onto Downtown North Ave!
                hcb.w = hcW; hcb.h = hcH; hcb.d = hcD;
                hcb.tint = {0.98f, 0.94f, 0.86f};
                hcb.mat = MaterialType::MarbleStorefront;
                hcb.rough = 0.28f; hcb.metal = 0.24f; hcb.emissive = 0.65f;
                hcb.dist = DistrictType::Downtown;
                hcb.colliderScale = 0.485f;
                pendingBuildings.push_back(hcb);

                m_hotelCasino.valid = true;
                m_hotelCasino.center = {hcCx, hcPadY, hcCz};
                m_hotelCasino.doorPos = {hcCx, hcPadY, hcCz + hcD * 0.5f + 2.2f};
                m_hotelCasino.slotPos = {hcCx - 11.5f, hcPadY + 0.12f, hcCz + 1.0f};
                m_hotelCasino.blackjackPos = {hcCx, hcPadY + 0.12f, hcCz - 1.5f};
                m_hotelCasino.roulettePos = {hcCx + 11.5f, hcPadY + 0.12f, hcCz + 1.0f};
                m_hotelCasino.facingYaw = 0.0f;
                m_hotelCasino.halfW = hcW * 0.5f;
                m_hotelCasino.halfD = hcD * 0.5f;
                m_hotelCasino.padY = hcPadY;
                m_hotelCasino.guestSpawns = {
                    // 6 casino patrons inside the walk-in gaming floor
                    {hcCx - 10.2f, hcPadY + 0.12f, hcCz + 3.2f},
                    {hcCx - 10.2f, hcPadY + 0.12f, hcCz - 1.2f},
                    {hcCx - 2.6f,  hcPadY + 0.12f, hcCz + 1.4f},
                    {hcCx + 2.6f,  hcPadY + 0.12f, hcCz + 1.4f},
                    {hcCx + 8.5f,  hcPadY + 0.12f, hcCz + 2.8f},
                    {hcCx + 8.5f,  hcPadY + 0.12f, hcCz - 1.8f},
                    // 4 VIP guests & valet patrons on the red-carpet entry plaza
                    {hcCx - 6.5f,  hcPadY, hcCz + hcD * 0.5f + 3.8f},
                    {hcCx + 6.5f,  hcPadY, hcCz + hcD * 0.5f + 3.8f},
                    {hcCx - 11.0f, hcPadY, hcCz + hcD * 0.5f + 5.8f},
                    {hcCx + 11.0f, hcPadY, hcCz + hcD * 0.5f + 5.8f}
                };

                // Framing palms, ornamental hedges & marble plaza benches flanking the red-carpet drive
                queuePalm(hcCx - 19.5f, hcCz + 17.5f, 1.02f, 0.35f);
                queuePalm(hcCx + 19.5f, hcCz + 17.5f, 1.02f, 2.45f);
                queueBush(hcCx - 15.0f, hcCz + 16.0f, 0.92f);
                queueBush(hcCx + 15.0f, hcCz + 16.0f, 0.92f);
                queueBench(hcCx - 13.0f, hcCz + 19.5f, 0.0f);
                queueBench(hcCx + 13.0f, hcCz + 19.5f, 0.0f);
                continue;
            }

            // =================================================================
            // 4 WALK-IN ENTERABLE GUARDED BUILDINGS (Open Front Door + Interior Vault + Armed Guards!)
            // =================================================================
            const char* enterableName = nullptr;
            Vec3 enterableNeon{1.00f, 0.80f, 0.24f};
            int enterableGuards = 4;
            if (bx == 1 && bz == -1)      { enterableName = "FIRST NATIONAL VAULT";  enterableNeon = {1.00f, 0.82f, 0.22f}; enterableGuards = 4; }
            else if (bx == -2 && bz == 0) { enterableName = "METRO SECURITY HQ";     enterableNeon = {0.26f, 0.82f, 1.00f}; enterableGuards = 4; }
            else if (bx == 1 && bz == -2) { enterableName = "CROWN DIAMOND HALL";    enterableNeon = {0.98f, 0.42f, 0.84f}; enterableGuards = 3; }
            else if (bx == 2 && bz == 0)  { enterableName = "HARBOR GOLD EXCHANGE";  enterableNeon = {1.00f, 0.68f, 0.18f}; enterableGuards = 4; }

            if (enterableName) {
                PendingEnterable eh;
                eh.name       = enterableName;
                eh.cx         = cx;
                eh.cz         = cz + 7.5f;
                eh.w          = 24.0f;
                eh.h          = 10.5f;
                eh.d          = 24.0f;
                eh.guardCount = enterableGuards;
                eh.neonColor  = enterableNeon;
                float frontH  = sampleHeightGridBilinear(m_heightmap, eh.cx, eh.cz + eh.d * 0.5f + 2.5f);
                float midH    = sampleHeightGridBilinear(m_heightmap, eh.cx, eh.cz);
                eh.padY       = std::max(GROUND_LEVEL + 0.15f, 0.5f * (frontH + midH));
                m_carvedPads.push_back(BuildingPad{eh.cx, eh.cz, eh.w * 0.5f + 2.0f, eh.d * 0.5f + 2.0f, 0.0f, eh.padY, 5.0f, kBiomeUrban});
                pendingEnterables.push_back(eh);

                // Companion tower behind the enterable hall so the city skyline stays dense!
                PendingBuilding cb;
                cb.mesh = MeshID::SkyscraperGlass;
                cb.cx = cx; cb.cz = cz - 15.5f; cb.yaw = 0.0f; cb.w = 24.0f; cb.h = rng.range(64.0f, 92.0f); cb.d = 18.0f;
                cb.tint = glassTints[rng.nextU32() % glassTints.size()];
                cb.mat = MaterialType::GlassFacade;
                cb.rough = 0.16f; cb.metal = 0.40f; cb.emissive = 1.0f; cb.dist = dist;
                registerBuildingWithPad(cb, 4.8f);

                queueBush(eh.cx - 10.5f, eh.cz + 13.8f, 0.95f);
                queueBush(eh.cx + 10.5f, eh.cz + 13.8f, 0.95f);
                queueTree(eh.cx - 18.0f, eh.cz + 8.0f, 1.05f);
                queueTree(eh.cx + 18.0f, eh.cz + 8.0f, 1.05f);
                continue;
            }

            // =================================================================
            // WHISPERING PINES FOREST (Tall Conifers, Mossy Boulders & Wildlife!)
            // =================================================================
            if (dist == DistrictType::PineForest) {
                int pineCount = 6 + int(rng.nextU32() % 5);
                for (int p = 0; p < pineCount; ++p) {
                    float px = cx + rng.range(-23.0f, 23.0f);
                    float pz = cz + rng.range(-23.0f, 23.0f);
                    queuePine(px, pz, rng.range(0.95f, 1.72f));
                    if (rng.next01() < 0.45f) {
                        queueBush(px + rng.range(-3.0f, 3.0f), pz + rng.range(-3.0f, 3.0f), rng.range(0.85f, 1.35f));
                    }
                }
                if (rng.next01() < 0.72f) {
                    queueBoulder(cx + rng.range(-18.0f, 18.0f), cz + rng.range(-18.0f, 18.0f), rng.range(1.2f, 2.6f));
                }
                if (rng.next01() < 0.35f) {
                    queueTree(cx + rng.range(-16.0f, 16.0f), cz + rng.range(-16.0f, 16.0f), rng.range(1.0f, 1.35f));
                }
                continue;
            }

            if (const StoreBlueprint* bp = findStoreBlueprint(bx, bz)) {
                Vec3 fwd{std::sin(bp->facingYaw), 0.0f, std::cos(bp->facingYaw)};
                Vec3 right{std::cos(bp->facingYaw), 0.0f, -std::sin(bp->facingYaw)};
                MeshID storeMesh = (bp->type == StoreType::Bank)
                                       ? MeshID::BankBuilding
                                       : (bp->type == StoreType::JewelryStore)
                                             ? MeshID::JewelryStore
                                             : MeshID::CornerStore;
                MaterialType storeMat = (bp->type == StoreType::GeneralStore)
                                            ? MaterialType::BrickFacade
                                            : MaterialType::MarbleStorefront;

                PendingBuilding sb;
                sb.mesh = storeMesh;
                sb.cx = cx + bp->offsetX;
                sb.cz = cz + bp->offsetZ;
                sb.yaw = bp->facingYaw;
                sb.w = bp->width;
                sb.h = bp->height;
                sb.d = bp->depth;
                sb.tint = bp->buildingTint;
                sb.mat = storeMat;
                sb.rough = (bp->type == StoreType::GeneralStore) ? 0.55f : 0.24f;
                sb.metal = (bp->type == StoreType::GeneralStore) ? 0.05f : 0.14f;
                sb.emissive = 0.85f;
                sb.dist = dist;
                sb.colliderScale = 0.485f;
                sb.storeBp = bp;
                registerBuildingWithPad(sb, 4.8f);

                float bxBack = cx - fwd.x * 14.5f;
                float bzBack = cz - fwd.z * 14.5f;
                float compW = 22.0f, compD = 20.0f;
                float compH = (dist == DistrictType::Downtown) ? rng.range(52.0f, 84.0f) : rng.range(24.0f, 40.0f);
                bool glassComp = (dist == DistrictType::Downtown);
                PendingBuilding cb;
                cb.mesh = glassComp ? MeshID::SkyscraperGlass : MeshID::MidriseBuilding;
                cb.cx = bxBack; cb.cz = bzBack; cb.yaw = 0.0f; cb.w = compW; cb.h = compH; cb.d = compD;
                cb.tint = glassComp ? glassTints[rng.nextU32() % glassTints.size()]
                                    : midriseTints[rng.nextU32() % midriseTints.size()];
                cb.mat = glassComp ? MaterialType::GlassFacade : MaterialType::BrickFacade;
                cb.rough = glassComp ? 0.16f : 0.72f;
                cb.metal = glassComp ? 0.40f : 0.06f;
                cb.emissive = 1.0f;
                cb.dist = dist;
                registerBuildingWithPad(cb, 4.8f);

                Vec3 sideBase = Vec3{sb.cx, 0.0f, sb.cz} + fwd * (bp->depth * 0.5f + 1.4f);
                queueBush(sideBase.x + right.x * (bp->width * 0.42f), sideBase.z + right.z * (bp->width * 0.42f), 0.92f);
                queueBush(sideBase.x - right.x * (bp->width * 0.42f), sideBase.z - right.z * (bp->width * 0.42f), 0.92f);
                queueBench(sideBase.x + right.x * (bp->width * 0.26f) + fwd.x * 1.4f,
                           sideBase.z + right.z * (bp->width * 0.26f) + fwd.z * 1.4f, bp->facingYaw);
                queueTrash(sideBase.x - right.x * (bp->width * 0.30f) + fwd.x * 1.3f,
                           sideBase.z - right.z * (bp->width * 0.30f) + fwd.z * 1.3f);
                continue;
            }

            if (dist == DistrictType::Downtown) {
                float distFromCenter = std::sqrt(cx * cx + cz * cz);
                float heightBoost = lerpf(1.38f, 0.78f, clampf(distFromCenter / 270.0f, 0.0f, 1.0f));
                bool isSignature = (bx >= -1 && bx <= 0 && bz >= -1 && bz <= 0);
                if (isSignature) {
                    bool glass = ((bx + bz) & 1) == 0;
                    float w = 36.0f, d = 36.0f;
                    float h = glass ? (134.0f + float((bx + 2) * 8)) : (112.0f + float((bz + 2) * 7));
                    PendingBuilding b;
                    b.mesh = glass ? MeshID::SkyscraperGlass : MeshID::SkyscraperTower;
                    b.cx = cx; b.cz = cz; b.yaw = 0.0f; b.w = w; b.h = h; b.d = d;
                    b.tint = glass ? glassTints[size_t((bx + 4) % 6)] : towerTints[size_t((bz + 4) % 6)];
                    b.mat = MaterialType::GlassFacade;
                    b.rough = glass ? 0.14f : 0.28f;
                    b.metal = glass ? 0.42f : 0.25f;
                    b.emissive = 1.0f;
                    b.dist = dist;
                    registerBuildingWithPad(b, 5.2f);

                    if (bx == 0 && bz == 0) {
                        // Reserve crisp flat corner plaza apron at (13.8, 14.0) for GTIP Express Delivery Depot Kiosk!
                        float dkY = std::max(GROUND_LEVEL + 0.15f, sampleHeightGridBilinear(m_heightmap, 13.8f, 14.0f));
                        m_carvedPads.push_back(BuildingPad{13.8f, 14.0f, 1.6f, 1.8f, 0.0f, dkY, 1.8f, kBiomeUrban});
                    } else {
                        queueTree(cx - 22.5f, cz - 22.5f, 1.05f);
                    }
                    queueTree(cx + 22.5f, cz + 22.5f, 1.05f);
                    queueBush(cx - 21.5f, cz + 21.5f, 1.00f);
                    queueBush(cx + 21.5f, cz - 21.5f, 1.00f);
                    queueBench(cx, cz - 23.0f, PI);
                    queueBench(cx, cz + 23.0f, 0.0f);
                } else {
                    int subCount = (rng.next01() < 0.65f) ? 2 : 1;
                    if (subCount == 1) {
                        bool glass = rng.next01() < 0.58f;
                        float w = rng.range(30.0f, 40.0f);
                        float d = rng.range(30.0f, 40.0f);
                        float h = rng.range(64.0f, 108.0f) * heightBoost;
                        PendingBuilding b;
                        b.mesh = glass ? MeshID::SkyscraperGlass : MeshID::SkyscraperTower;
                        b.cx = cx; b.cz = cz;
                        b.yaw = (rng.nextU32() & 1) ? HALF_PI : 0.0f;
                        b.w = w; b.h = h; b.d = d;
                        b.tint = glass ? glassTints[rng.nextU32() % glassTints.size()]
                                       : towerTints[rng.nextU32() % towerTints.size()];
                        b.mat = MaterialType::GlassFacade;
                        b.rough = glass ? 0.16f : 0.30f;
                        b.metal = glass ? 0.40f : 0.22f;
                        b.emissive = 1.0f;
                        b.dist = dist;
                        registerBuildingWithPad(b, 5.2f);

                        queueTree(cx + 22.0f, cz - 22.0f, rng.range(0.92f, 1.15f));
                        queueBush(cx - 22.0f, cz + 22.0f, 0.95f);
                    } else {
                        bool splitX = ((bx + bz) & 1) == 0;
                        for (int s : {-1, 1}) {
                            bool glass = rng.next01() < 0.55f;
                            float ox = splitX ? float(s) * 12.5f : 0.0f;
                            float oz = splitX ? 0.0f : float(s) * 12.5f;
                            float w = splitX ? rng.range(19.0f, 22.0f) : rng.range(32.0f, 42.0f);
                            float d = splitX ? rng.range(32.0f, 42.0f) : rng.range(19.0f, 22.0f);
                            float h = rng.range(48.0f, 92.0f) * heightBoost;
                            PendingBuilding b;
                            b.mesh = glass ? MeshID::SkyscraperGlass : MeshID::SkyscraperTower;
                            b.cx = cx + ox; b.cz = cz + oz; b.yaw = 0.0f; b.w = w; b.h = h; b.d = d;
                            b.tint = glass ? glassTints[rng.nextU32() % glassTints.size()]
                                           : towerTints[rng.nextU32() % towerTints.size()];
                            b.mat = MaterialType::GlassFacade;
                            b.rough = glass ? 0.16f : 0.30f;
                            b.metal = glass ? 0.38f : 0.22f;
                            b.emissive = 1.0f;
                            b.dist = dist;
                            registerBuildingWithPad(b, 4.8f);
                        }
                    }
                }
            } else if (dist == DistrictType::Midtown || dist == DistrictType::HarborMarina) {
                bool isParkBlock = (bx == 3 && bz == -1) || (bx == -4 && bz == 0) || (bx == -2 && bz == 1);
                if (isParkBlock) {
                    float parkY = std::max(GROUND_LEVEL + 0.2f, sampleHeightGridBilinear(m_heightmap, cx, cz));
                    m_carvedPads.push_back(BuildingPad{cx, cz, 21.0f, 21.0f, 0.0f, parkY, 5.5f, kBiomeGrass});
                    pendingParks.push_back({cx, cz, parkY, dist});
                    for (float tx : {-15.0f, 0.0f, 15.0f}) {
                        for (float tz : {-15.0f, 15.0f}) {
                            if (dist == DistrictType::HarborMarina) {
                                queuePalm(cx + tx + rng.range(-2.0f, 2.0f), cz + tz + rng.range(-2.0f, 2.0f),
                                          rng.range(0.95f, 1.25f), rng.range(0.0f, TWO_PI));
                            } else {
                                queueTree(cx + tx + rng.range(-2.5f, 2.5f), cz + tz + rng.range(-2.5f, 2.5f), rng.range(1.0f, 1.35f));
                            }
                        }
                    }
                    for (float b : {-18.0f, 18.0f}) {
                        queueBush(cx + b, cz, 1.15f);
                        queueBush(cx, cz + b, 1.15f);
                        queueBench(cx + b * 0.45f, cz - 7.0f, 0.0f);
                        queueBench(cx + b * 0.45f, cz + 7.0f, PI);
                    }
                } else {
                    for (int sx : {-1, 1}) {
                        for (int sz : {-1, 1}) {
                            if (rng.next01() < 0.16f) {
                                if (dist == DistrictType::HarborMarina) {
                                    queuePalm(cx + float(sx) * 13.0f, cz + float(sz) * 13.0f, rng.range(0.95f, 1.2f), rng.range(0.0f, TWO_PI));
                                } else {
                                    queueTree(cx + float(sx) * 13.0f, cz + float(sz) * 13.0f, rng.range(0.95f, 1.25f));
                                }
                                queueBush(cx + float(sx) * 16.5f, cz + float(sz) * 13.0f, 0.95f);
                                continue;
                            }
                            float ox = float(sx) * 12.8f;
                            float oz = float(sz) * 12.8f;
                            float w = rng.range(17.5f, 21.5f);
                            float d = rng.range(17.5f, 21.5f);
                            float h = rng.range(18.0f, 42.0f);
                            bool modernGlass = rng.next01() < 0.35f;
                            PendingBuilding b;
                            b.mesh = MeshID::MidriseBuilding;
                            b.cx = cx + ox; b.cz = cz + oz;
                            b.yaw = float(rng.nextU32() & 3) * HALF_PI;
                            b.w = w; b.h = h; b.d = d;
                            b.tint = modernGlass ? glassTints[rng.nextU32() % glassTints.size()]
                                                 : midriseTints[rng.nextU32() % midriseTints.size()];
                            b.mat = modernGlass ? MaterialType::GlassFacade : MaterialType::BrickFacade;
                            b.rough = modernGlass ? 0.22f : 0.78f;
                            b.metal = modernGlass ? 0.28f : 0.04f;
                            b.emissive = modernGlass ? 0.85f : 0.60f;
                            b.dist = dist;
                            registerBuildingWithPad(b, 4.8f);
                        }
                    }
                }
            } else if (dist == DistrictType::IndustrialDocks) {
                bool containerYard = ((bx + bz) & 1) == 0;
                if (containerYard) {
                    float yardY = std::max(GROUND_LEVEL + 0.1f, sampleHeightGridBilinear(m_heightmap, cx, cz));
                    m_carvedPads.push_back(BuildingPad{cx, cz, 21.0f, 17.5f, 0.0f, yardY, 5.0f, kBiomeUrban});
                    for (int row : {-1, 1}) {
                        for (int col = -1; col <= 1; ++col) {
                            PendingCrateStack cs;
                            cs.px = cx + float(col) * 13.5f;
                            cs.pz = cz + float(row) * 11.5f;
                            cs.padY = yardY;
                            cs.stackH = 1 + int(rng.nextU32() % 2);
                            cs.colors[0] = containerColors[rng.nextU32() % containerColors.size()];
                            cs.colors[1] = containerColors[rng.nextU32() % containerColors.size()];
                            cs.dist = dist;
                            pendingCrates.push_back(cs);
                        }
                    }
                } else {
                    float w = rng.range(34.0f, 42.0f);
                    float d = rng.range(24.0f, 34.0f);
                    float h = rng.range(12.0f, 17.5f);
                    float yaw = (rng.nextU32() & 1) ? HALF_PI : 0.0f;
                    PendingBuilding b;
                    b.mesh = MeshID::WarehouseBuilding;
                    b.cx = cx; b.cz = cz; b.yaw = yaw; b.w = w; b.h = h; b.d = d;
                    b.tint = {0.78f, 0.80f, 0.82f};
                    b.mat = MaterialType::WoodMetal;
                    b.rough = 0.62f; b.metal = 0.44f; b.emissive = 0.0f;
                    b.dist = dist;
                    b.colliderScale = 0.49f;
                    registerBuildingWithPad(b, 5.2f);
                }
            } else {
                for (int sx : {-1, 1}) {
                    for (int sz : {-1, 1}) {
                        float ox = float(sx) * 13.0f;
                        float oz = float(sz) * 13.0f;
                        if (rng.next01() < 0.22f) {
                            if (dist == DistrictType::BeachCoast) {
                                queuePalm(cx + ox, cz + oz, rng.range(0.95f, 1.32f), rng.range(0.0f, TWO_PI));
                            } else {
                                queueTree(cx + ox, cz + oz, rng.range(1.0f, 1.4f));
                            }
                            queueBush(cx + ox + 2.5f, cz + oz - 2.0f, 1.0f);
                            continue;
                        }
                        float w = rng.range(12.5f, 16.5f);
                        float d = rng.range(12.5f, 16.5f);
                        float h = rng.range(8.5f, 12.5f);
                        float yaw = float(rng.nextU32() & 3) * HALF_PI;
                        PendingBuilding b;
                        b.mesh = MeshID::VillaBuilding;
                        b.cx = cx + ox; b.cz = cz + oz; b.yaw = yaw; b.w = w; b.h = h; b.d = d;
                        b.tint = villaTints[rng.nextU32() % villaTints.size()];
                        b.mat = MaterialType::BrickFacade;
                        b.rough = 0.80f; b.metal = 0.0f; b.emissive = 0.40f;
                        b.dist = dist;
                        b.colliderScale = 0.46f;
                        registerBuildingWithPad(b, 6.2f);

                        if (rng.next01() < 0.55f) {
                            if (dist == DistrictType::BeachCoast) {
                                queuePalm(cx + ox + float(sx) * 8.5f, cz + oz - float(sz) * 7.5f, rng.range(0.90f, 1.22f), rng.range(0.0f, TWO_PI));
                            } else {
                                queueTree(cx + ox + float(sx) * 8.5f, cz + oz - float(sz) * 7.5f, rng.range(0.85f, 1.15f));
                            }
                            queueBush(cx + ox - float(sx) * 7.5f, cz + oz + float(sz) * 6.5f, 0.90f);
                        }
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 3A-LANDMARKS: Reserve Carved Pads for Whispering Willows Memorial
    //   Graveyard (-318, -280) & Sunset Tiki Beach Bar (380, 578) BEFORE
    //   outskirt lot placement so zero villas or random trees overlap them!
    // ------------------------------------------------------------------------
    {
        // 1. Whispering Willows Memorial Graveyard (-318, -280)
        const float gyCx = -318.0f;
        const float gyCz = -280.0f;
        const float gPadY = std::max(GROUND_LEVEL + 1.0f, sampleHeightGridBilinear(m_heightmap, gyCx, gyCz));
        m_carvedPads.push_back(BuildingPad{gyCx, gyCz, 46.0f, 38.0f, 0.0f, gPadY, 12.0f, kBiomeGrass});

        m_graveyard.valid   = true;
        m_graveyard.center  = {gyCx, gPadY, gyCz};
        m_graveyard.gatePos = {gyCx, gPadY, -242.0f};
        m_graveyard.halfW   = 46.0f;
        m_graveyard.halfD   = 38.0f;
        m_graveyard.padY    = gPadY;

        // 2 Walk-in Gothic Stone Mausoleums on the North & West terraces (5-wall walk-in colliders!)
        PendingBuilding northMaus;
        northMaus.mesh = MeshID::GraveMausoleum;
        northMaus.cx = gyCx; northMaus.cz = -304.0f; northMaus.padY = gPadY;
        northMaus.yaw = 0.0f; // Faces South (+Z) down the central gravel avenue
        northMaus.w = 10.5f; northMaus.h = 7.2f; northMaus.d = 12.5f;
        northMaus.tint = {0.72f, 0.73f, 0.70f};
        northMaus.mat = MaterialType::Concrete;
        northMaus.rough = 0.86f; northMaus.metal = 0.04f; northMaus.emissive = 0.12f;
        northMaus.dist = DistrictType::Graveyard;
        northMaus.addPlinth = true;
        pendingBuildings.push_back(northMaus);

        PendingBuilding westMaus;
        westMaus.mesh = MeshID::GraveMausoleum;
        westMaus.cx = -348.0f; westMaus.cz = gyCz; westMaus.padY = gPadY;
        westMaus.yaw = HALF_PI; // Faces East (+X) toward the central memorial plaza
        westMaus.w = 10.5f; westMaus.h = 7.2f; westMaus.d = 12.5f;
        westMaus.tint = {0.70f, 0.72f, 0.69f};
        westMaus.mat = MaterialType::Concrete;
        westMaus.rough = 0.86f; westMaus.metal = 0.04f; westMaus.emissive = 0.12f;
        westMaus.dist = DistrictType::Graveyard;
        westMaus.addPlinth = true;
        pendingBuildings.push_back(westMaus);

        // Atmospheric Weeping Willows & dark Mediterranean Cypresses framing the corners & paths
        queueTreeKind(PendingProp::Kind::Willow, -356.0f, -310.0f, 1.28f, 0);
        queueTreeKind(PendingProp::Kind::Willow, -280.0f, -310.0f, 1.32f, 0);
        queueTreeKind(PendingProp::Kind::Willow, -356.0f, -250.0f, 1.22f, 0);
        queueTreeKind(PendingProp::Kind::Willow, -280.0f, -250.0f, 1.26f, 0);
        queueTreeKind(PendingProp::Kind::Willow, -280.0f, -280.0f, 1.18f, 0);

        queueTreeKind(PendingProp::Kind::Cypress, -325.5f, -246.5f, 1.12f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -310.5f, -246.5f, 1.12f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -334.0f, -309.0f, 1.18f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -302.0f, -309.0f, 1.18f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -355.0f, -295.0f, 1.10f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -355.0f, -265.0f, 1.10f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -281.0f, -295.0f, 1.10f, 0);
        queueTreeKind(PendingProp::Kind::Cypress, -281.0f, -265.0f, 1.10f, 0);

        queueBench(gyCx - 4.5f, gyCz - 4.5f,  HALF_PI);
        queueBench(gyCx + 4.5f, gyCz + 4.5f, -HALF_PI);
    }

    {
        // 2. Sunset Tiki Beach Bar placed naturally on the curved golden South Beach shoreline (aligned to local curve!)
        const float barCx = 380.0f;
        float zShore = 632.0f;
        for (float zTest = 510.0f; zTest <= 725.0f; zTest += 1.0f) {
            if (sampleHeightGridBilinear(m_heightmap, barCx, zTest) <= 0.15f) {
                zShore = zTest;
                break;
            }
        }
        const float barCz   = zShore - 15.5f;
        const float natH    = sampleHeightGridBilinear(m_heightmap, barCx, barCz);
        const float barPadY = clampf(natH, 1.85f, 3.60f);
        m_carvedPads.push_back(BuildingPad{barCx, barCz, 14.5f, 10.5f, 0.0f, barPadY, 14.0f, kBiomeSand});

        m_beachBar.valid         = true;
        m_beachBar.center        = {barCx, barPadY, barCz};
        m_beachBar.doorPos       = {barCx, barPadY, barCz + 7.5f};
        m_beachBar.barCounterPos = {barCx, barPadY, barCz - 1.0f};
        m_beachBar.facingYaw     = 0.0f;
        m_beachBar.padY          = barPadY;

        // 4 Framing Coastal Palm Trees around Sunset Tiki Beach Bar
        queuePalm(barCx - 11.2f, barCz - 6.8f, 1.16f, 0.45f);
        queuePalm(barCx + 11.2f, barCz - 6.8f, 1.20f, 2.20f);
        queuePalm(barCx - 11.8f, barCz + 6.8f, 1.10f, 4.10f);
        queuePalm(barCx + 11.8f, barCz + 6.8f, 1.14f, 5.50f);
    }

    {
        // 3. Coastal Sea Caves carved directly into the curved waterfront cliffs along South Beach & West Coast!
        const std::array<float, 4> caveXs = {{318.0f, 434.0f, 486.0f, -386.0f}};
        for (float cxCave : caveXs) {
            float zShore = 632.0f;
            for (float zTest = 505.0f; zTest <= 730.0f; zTest += 1.0f) {
                if (sampleHeightGridBilinear(m_heightmap, cxCave, zTest) <= 0.15f) {
                    zShore = zTest;
                    break;
                }
            }
            // Compute local curved shoreline normal so every cave mouth faces perpendicular to the ocean surf!
            float zL = zShore, zR = zShore;
            for (float zTest = 505.0f; zTest <= 730.0f; zTest += 1.0f) {
                if (sampleHeightGridBilinear(m_heightmap, cxCave - 10.0f, zTest) <= 0.15f) { zL = zTest; break; }
            }
            for (float zTest = 505.0f; zTest <= 730.0f; zTest += 1.0f) {
                if (sampleHeightGridBilinear(m_heightmap, cxCave + 10.0f, zTest) <= 0.15f) { zR = zTest; break; }
            }
            float shoreYaw = clampf(std::atan2(-(zR - zL), 20.0f), -0.45f, 0.45f);
            // Tuck cave chamber deep into the cliff bluff so the natural hillside overhangs its roof/walls,
            // and carve a smooth sandy threshold apron right at the beach mouth (terrain portal cutout opens the interior)!
            const float caveCz   = zShore - 27.5f;
            const float cavePadY = 1.65f;
            const float mouthApronX = cxCave + std::sin(shoreYaw) * 13.2f;
            const float mouthApronZ = caveCz + std::cos(shoreYaw) * 13.2f;
            m_carvedPads.push_back(BuildingPad{mouthApronX, mouthApronZ, 7.4f, 3.8f, shoreYaw, cavePadY + 0.06f, 4.6f, kBiomeSand});
            SeaCaveInfo sc{};
            sc.center   = {cxCave, cavePadY, caveCz};
            sc.mouthPos = {cxCave + std::sin(shoreYaw) * 13.0f, cavePadY, caveCz + std::cos(shoreYaw) * 13.0f};
            sc.floorY   = cavePadY;
            sc.yaw      = shoreYaw;
            sc.halfW    = 12.0f;
            sc.halfD    = 13.0f;
            m_seaCaves.push_back(sc);
        }

        // 3b. Back-of-Volcano Obsidian Magic Gem Cave carved into the Northern flank of Mount GTIP (45, -956)!
        //     Opens straight North (-Z) onto a walkable black-sand beach landing apron with full 3D terrain portal cutout!
        if (m_volcano.valid) {
            const float vcX = m_volcano.caveCenter.x;
            const float vcY = m_volcano.caveCenter.y;
            const float vcZ = m_volcano.caveCenter.z;
            m_carvedPads.push_back(BuildingPad{vcX, vcZ - 14.5f, 8.2f, 5.2f, PI, vcY + 0.06f, 5.5f, kBiomeSand});
            SeaCaveInfo vc{};
            vc.center   = {vcX, vcY, vcZ};
            vc.mouthPos = {vcX, vcY, vcZ - 13.0f};
            vc.floorY   = vcY;
            vc.yaw      = PI; // Mouth opens straight North (-Z) at the back of the volcano!
            vc.halfW    = 12.0f;
            vc.halfD    = 13.0f;
            m_seaCaves.push_back(vc);
        }
    }

    {
        // 4. Grand Theft City Island Academy School in the Heart of the Suburban Island (384, 466)!
        //    Nestled cleanly inside the winding South Beach suburban island loop road across the Twin Arch Bridges!
        const float sW = 38.0f, sH = 16.0f, sD = 24.0f;
        const float sCx = 384.0f, sCz = 466.0f;
        const float natH = sampleHeightGridBilinear(m_heightmap, sCx, sCz);
        const float hRoadS = sampleHeightGridBilinear(m_heightmap, 384.0f, 526.0f);
        const float hRoadN = sampleHeightGridBilinear(m_heightmap, 360.0f, 412.0f);
        const float sPadY = std::max(GROUND_LEVEL + 1.2f, 0.55f * natH + 0.25f * hRoadS + 0.20f * hRoadN);

        // Wide green suburban school campus & paved front courtyard (carved BEFORE Phase 3B outskirt houses!)
        m_carvedPads.push_back(BuildingPad{sCx, sCz + 6.0f, 28.0f, 26.0f, 0.0f, sPadY, 12.0f, kBiomeUrban});

        PendingBuilding scb;
        scb.mesh = MeshID::SchoolBuilding;
        scb.cx = sCx; scb.cz = sCz; scb.padY = sPadY;
        scb.yaw = 0.0f; // Faces South (+Z) toward the suburban island boulevard & ocean!
        scb.w = sW; scb.h = sH; scb.d = sD;
        scb.tint = {0.98f, 0.95f, 0.90f};
        scb.mat = MaterialType::BrickFacade;
        scb.rough = 0.62f; scb.metal = 0.05f; scb.emissive = 0.35f;
        scb.dist = DistrictType::ResidentialHills;
        scb.colliderScale = 0.485f;
        pendingBuildings.push_back(scb);

        m_school.valid = true;
        m_school.center = {sCx, sPadY, sCz};
        m_school.doorPos = {sCx, sPadY, sCz + sD * 0.5f + 2.5f};
        m_school.courtyardPos = {sCx, sPadY, sCz + sD * 0.5f + 8.5f};
        m_school.padY = sPadY;
        m_school.halfW = sW * 0.5f;
        m_school.halfD = sD * 0.5f;
        m_school.kidSpawns = {
            // Inside left & right furnished school classrooms
            {sCx - 10.0f, sPadY, sCz + 1.5f},
            {sCx - 6.0f,  sPadY, sCz - 1.5f},
            {sCx + 6.0f,  sPadY, sCz + 1.5f},
            {sCx + 10.0f, sPadY, sCz - 1.5f},
            {sCx,         sPadY, sCz + 3.5f},
            // Sunny front suburban schoolyard & playground!
            {sCx - 12.0f, sPadY, sCz + 15.5f},
            {sCx - 7.5f,  sPadY, sCz + 17.5f},
            {sCx - 2.5f,  sPadY, sCz + 16.5f},
            {sCx + 3.0f,  sPadY, sCz + 16.5f},
            {sCx + 8.5f,  sPadY, sCz + 17.5f},
            {sCx + 13.0f, sPadY, sCz + 15.5f},
            {sCx - 9.0f,  sPadY, sCz + 20.0f},
            {sCx + 9.0f,  sPadY, sCz + 20.0f}
        };

        // Framing suburban trees, hedges & campus benches around the island schoolyard
        queueTree(sCx - 21.0f, sCz + 17.0f, 1.08f);
        queueTree(sCx + 21.0f, sCz + 17.0f, 1.08f);
        queueTreeKind(PendingProp::Kind::Blossom, sCx - 23.0f, sCz - 10.0f, 1.02f, 0);
        queueTreeKind(PendingProp::Kind::Blossom, sCx + 23.0f, sCz - 10.0f, 1.02f, 0);
        queueBush(sCx - 16.0f, sCz + 13.5f, 0.90f);
        queueBush(sCx + 16.0f, sCz + 13.5f, 0.90f);
        queueBench(sCx - 13.5f, sCz + 20.5f, 0.0f);
        queueBench(sCx + 13.5f, sCz + 20.5f, 0.0f);
    }

    {
        // 5. Forest Edge Dragon's Lair Cave at (-116, -376) on the rocky Southern border of Whispering Pines Forest!
        //    Wide 34m x 19m x 34m cavernous stone grotto opening South (+Z) onto an unobstructed forest takeoff meadow!
        const float dcCx = -116.0f;
        const float dcCz = -376.0f;
        const float natH = sampleHeightGridBilinear(m_heightmap, dcCx, dcCz);
        const float apronH = sampleHeightGridBilinear(m_heightmap, dcCx, dcCz + 32.0f);
        const float dcPadY = std::max(GROUND_LEVEL + 2.5f, 0.55f * natH + 0.45f * apronH);

        // Carve cavern floor pad + clear grassy takeoff clearing directly South of the cave mouth
        m_carvedPads.push_back(BuildingPad{dcCx, dcCz, 17.5f, 17.5f, 0.0f, dcPadY, 14.0f, kBiomeGrass});
        m_carvedPads.push_back(BuildingPad{dcCx, dcCz + 32.0f, 15.0f, 16.0f, 0.0f, dcPadY, 14.0f, kBiomeGrass});

        m_dragonCave.valid          = true;
        m_dragonCave.center         = {dcCx, dcPadY, dcCz};
        m_dragonCave.mouthPos       = {dcCx, dcPadY, dcCz + 17.0f};
        m_dragonCave.dragonSpawnPos = {dcCx, dcPadY + 0.17f, dcCz + 2.5f};
        m_dragonCave.floorY         = dcPadY;
        m_dragonCave.yaw            = 0.0f; // Faces South (+Z) straight out toward the clearing & skyline!
        m_dragonCave.halfW          = 17.0f;
        m_dragonCave.halfD          = 17.0f;
    }

    {
        // 5b. Coastal Water Dragon Sea Grotto right on the South Coast waterfront at x = 248!
        //     Wide 34m x 19m x 34m oceanic cliff grotto opening directly onto the sandy shoreline & open sea!
        const float wdCx = 248.0f;
        float zShore = 626.0f;
        for (float zTest = 490.0f; zTest <= 730.0f; zTest += 1.0f) {
            if (sampleHeightGridBilinear(m_heightmap, wdCx, zTest) <= 0.15f) {
                zShore = zTest;
                break;
            }
        }
        float zL = zShore, zR = zShore;
        for (float zTest = 490.0f; zTest <= 730.0f; zTest += 1.0f) {
            if (sampleHeightGridBilinear(m_heightmap, wdCx - 12.0f, zTest) <= 0.15f) { zL = zTest; break; }
        }
        for (float zTest = 490.0f; zTest <= 730.0f; zTest += 1.0f) {
            if (sampleHeightGridBilinear(m_heightmap, wdCx + 12.0f, zTest) <= 0.15f) { zR = zTest; break; }
        }
        const float wdYaw = clampf(std::atan2(-(zR - zL), 24.0f), -0.42f, 0.42f);
        const float wdCz  = zShore - 23.0f;
        const float wdPadY = 1.90f;

        // Carve wide cavern floor + gently sloping beachfront tide-apron straight into the ocean!
        m_carvedPads.push_back(BuildingPad{wdCx, wdCz, 18.0f, 18.0f, wdYaw, wdPadY, 12.0f, kBiomeSand});
        const float apronX = wdCx + std::sin(wdYaw) * 18.5f;
        const float apronZ = wdCz + std::cos(wdYaw) * 18.5f;
        m_carvedPads.push_back(BuildingPad{apronX, apronZ, 13.5f, 9.0f, wdYaw, 1.05f, 10.0f, kBiomeSand});

        m_waterDragonCave.valid          = true;
        m_waterDragonCave.center         = {wdCx, wdPadY, wdCz};
        m_waterDragonCave.mouthPos       = {wdCx + std::sin(wdYaw) * 17.0f, wdPadY, wdCz + std::cos(wdYaw) * 17.0f};
        m_waterDragonCave.dragonSpawnPos = {wdCx + std::sin(wdYaw) * 3.0f, wdPadY + 0.17f, wdCz + std::cos(wdYaw) * 3.0f};
        m_waterDragonCave.floorY         = wdPadY;
        m_waterDragonCave.yaw            = wdYaw;
        m_waterDragonCave.halfW          = 17.0f;
        m_waterDragonCave.halfD          = 17.0f;
    }

    {
        // 6. Secluded Back-Forest Dinosaur Sanctuary ("DINO ZOO") at (-24, -600) — right at the very back
        //    of Whispering Pines Forest where Northern Summit Trail & Pine Valley Connector meet!
        const float dzCx = -24.0f;
        const float dzCz = -600.0f;
        const float dinoZooY = std::max(GROUND_LEVEL + 4.0f, sampleHeightGridBilinear(m_heightmap, dzCx, dzCz));
        m_carvedPads.push_back(BuildingPad{dzCx, dzCz, 52.0f, 40.0f, 0.0f, dinoZooY, 16.0f, kBiomeGrass});
        m_dinoZooCenter = {dzCx, dinoZooY, dzCz};
    }

    // ------------------------------------------------------------------------
    // PHASE 3B: Organic Winding-Roadside Outskirts Development (ZERO Grid!)
    //   Places hillside villas, coastal homes, curved-frontage midrises & industrial
    //   warehouses organically along the winding outskirt roads facing each curve!
    // ------------------------------------------------------------------------
    auto sampleFeatureMask = [&](float x, float z) -> uint8_t {
        if (m_featureMask.size() != size_t(HEIGHTMAP_RES) * size_t(HEIGHTMAP_RES)) return 0u;
        int ix = int(std::floor(((x - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        int iz = int(std::floor(((z - TERRAIN_MIN) / TERRAIN_SPAN) * float(HEIGHTMAP_RES)));
        if (ix < 0 || ix >= HEIGHTMAP_RES || iz < 0 || iz >= HEIGHTMAP_RES) return 0u;
        return m_featureMask[size_t(iz) * HEIGHTMAP_RES + size_t(ix)];
    };

    auto isClearOfRoadsAndTrails = [&](float cx, float cz, float radius) -> bool {
        if (evaluateSolidLandSignedDist(cx, cz) < radius + 5.0f) return false;
        // Keep Twin Coastal Arch Bridge ramp footprints completely unobstructed
        if (cz >= 168.0f && cz <= 408.0f && (std::abs(cx - 288.0f) < 22.0f + radius || std::abs(cx - 432.0f) < 22.0f + radius)) {
            return false;
        }
        // Check 9 points across footprint against road asphalt (2u), sidewalk (4u), dirt trail (8u)
        const float r = radius + 2.6f;
        const float rDiag = r * 0.72f;
        const std::array<Vec2, 9> pts = {{
            {cx, cz},
            {cx + r, cz}, {cx - r, cz}, {cx, cz + r}, {cx, cz - r},
            {cx + rDiag, cz + rDiag}, {cx - rDiag, cz + rDiag},
            {cx + rDiag, cz - rDiag}, {cx - rDiag, cz - rDiag}
        }};
        for (const auto& pt : pts) {
            if ((sampleFeatureMask(pt.x, pt.y) & (2u | 4u | 8u)) != 0u) return false;
        }
        return true;
    };

    auto isClearForOutskirtLot = [&](float cx, float cz, float halfExtent) -> bool {
        // Stay outside Central Downtown Grid, Emerald Central Park & Grand Theft City Zoo
        if (cx > -226.0f && cx < 226.0f && cz > -226.0f && cz < 186.0f) return false;
        if (cx >  136.0f && cx < 370.0f && cz > -298.0f && cz < -62.0f) return false;
        if (!isClearOfRoadsAndTrails(cx, cz, halfExtent)) return false;
        // Ensure zero overlap with any existing carved building pad
        for (const auto& pad : m_carvedPads) {
            float padR = std::max(pad.halfW, pad.halfD);
            float minSep = padR + halfExtent + 3.2f;
            float dx = cx - pad.cx;
            float dz = cz - pad.cz;
            if (dx * dx + dz * dz < minSep * minSep) return false;
        }
        return true;
    };

    for (size_t ei = 0; ei < m_roadEdges.size(); ++ei) {
        const auto& edge = m_roadEdges[ei];
        if (edge.isGrid) continue;
        Vec2 a = m_roadNodes[size_t(edge.u)].pos;
        Vec2 b = m_roadNodes[size_t(edge.v)].pos;
        Vec2 ab = b - a;
        float len = ab.length();
        if (len < 8.0f) continue;
        Vec2 dir = ab / len;
        Vec2 perp{-dir.y, dir.x};
        float roadYaw = std::atan2(dir.x, dir.y);
        Vec2 mid = (a + b) * 0.5f;

        for (float side : {-1.0f, 1.0f}) {
            float setback = edge.halfWidth + rng.range(13.5f, 20.5f);
            Vec2 lotPos = mid + perp * (side * setback) + dir * rng.range(-4.5f, 4.5f);
            DistrictType dist = getDistrict(lotPos.x, lotPos.y);
            if (dist == DistrictType::Ocean || dist == DistrictType::CentralPark ||
                dist == DistrictType::Zoo || dist == DistrictType::AmusementPark ||
                dist == DistrictType::Graveyard || dist == DistrictType::Hospital) continue;

            // Facing inward toward the winding road curve!
            float faceYaw = roadYaw + (side > 0.0f ? -HALF_PI : HALF_PI) + rng.range(-0.10f, 0.10f);

            if (dist == DistrictType::PineForest) {
                // Keep Whispering Pines Forest 92% wild! Only rare secluded mountain lodges along the 2 forest roads.
                // Use BrickFacade with emissive=0 so walls/roofs stay properly dark at dusk/night while only windows glow!
                if (rng.next01() < 0.08f && isClearForOutskirtLot(lotPos.x, lotPos.y, 10.5f)) {
                    PendingBuilding b;
                    b.mesh = MeshID::VillaBuilding;
                    b.cx = lotPos.x; b.cz = lotPos.y; b.yaw = faceYaw;
                    b.w = rng.range(11.0f, 14.0f); b.d = rng.range(10.0f, 13.0f); b.h = rng.range(7.2f, 9.6f);
                    b.tint = {0.84f, 0.72f, 0.58f}; // Warm rustic timber-stucco lodge
                    b.mat = MaterialType::BrickFacade;
                    b.rough = 0.84f; b.metal = 0.0f; b.emissive = 0.0f;
                    b.dist = dist;
                    b.colliderScale = 0.46f;
                    registerBuildingWithPad(b, 5.5f);
                }
                continue;
            }

            if (dist == DistrictType::IndustrialDocks) {
                // Industrial Warehouse & Port Logistics District is laid out cleanly with large paved yards below!
                continue;
            }

            float distToDowntown = std::sqrt(lotPos.x * lotPos.x + lotPos.y * lotPos.y);
            if (dist == DistrictType::Midtown && distToDowntown < 385.0f && rng.next01() < 0.68f) {
                float w = rng.range(16.0f, 21.0f);
                float d = rng.range(15.0f, 19.0f);
                if (isClearForOutskirtLot(lotPos.x, lotPos.y, std::max(w, d) * 0.58f)) {
                    bool modernGlass = rng.next01() < 0.35f;
                    PendingBuilding b;
                    b.mesh = MeshID::MidriseBuilding;
                    b.cx = lotPos.x; b.cz = lotPos.y; b.yaw = faceYaw;
                    b.w = w; b.d = d; b.h = rng.range(16.0f, 34.0f);
                    b.tint = modernGlass ? glassTints[rng.nextU32() % glassTints.size()]
                                         : midriseTints[rng.nextU32() % midriseTints.size()];
                    b.mat = modernGlass ? MaterialType::GlassFacade : MaterialType::BrickFacade;
                    b.rough = modernGlass ? 0.22f : 0.78f;
                    b.metal = modernGlass ? 0.28f : 0.04f;
                    b.emissive = modernGlass ? 0.82f : 0.58f;
                    b.dist = dist;
                    registerBuildingWithPad(b, 4.8f);
                }
            } else {
                // Scenic winding-roadside Residential Hills & Beach Coast Villas + lush yards!
                float w = rng.range(12.0f, 16.5f);
                float d = rng.range(11.5f, 15.5f);
                if (rng.next01() < 0.74f && isClearForOutskirtLot(lotPos.x, lotPos.y, std::max(w, d) * 0.62f)) {
                    PendingBuilding b;
                    b.mesh = MeshID::VillaBuilding;
                    b.cx = lotPos.x; b.cz = lotPos.y; b.yaw = faceYaw;
                    b.w = w; b.d = d; b.h = rng.range(8.0f, 12.2f);
                    b.tint = villaTints[rng.nextU32() % villaTints.size()];
                    b.mat = MaterialType::BrickFacade;
                    b.rough = 0.80f; b.metal = 0.0f; b.emissive = 0.40f;
                    b.dist = dist;
                    b.colliderScale = 0.46f;
                    registerBuildingWithPad(b, 5.6f);

                    // Yard palms/trees & bushes framing the winding neighborhood road
                    Vec2 yardTree = lotPos + dir * rng.range(-8.5f, 8.5f) - perp * (side * rng.range(6.0f, 8.5f));
                    if (isClearOfRoadsAndTrails(yardTree.x, yardTree.y, 2.2f)) {
                        if (dist == DistrictType::BeachCoast) {
                            queuePalm(yardTree.x, yardTree.y, rng.range(0.92f, 1.25f), rng.range(0.0f, TWO_PI));
                        } else {
                            queueTree(yardTree.x, yardTree.y, rng.range(0.88f, 1.20f));
                        }
                        queueBush(yardTree.x + rng.range(-2.2f, 2.2f), yardTree.y + rng.range(-2.2f, 2.2f), rng.range(0.85f, 1.15f));
                    }
                } else if (isClearOfRoadsAndTrails(lotPos.x, lotPos.y, 2.5f)) {
                    if (dist == DistrictType::BeachCoast) {
                        queuePalm(lotPos.x, lotPos.y, rng.range(0.95f, 1.32f), rng.range(0.0f, TWO_PI));
                    } else {
                        queueTree(lotPos.x, lotPos.y, rng.range(0.95f, 1.35f));
                    }
                    queueBush(lotPos.x + rng.range(-3.0f, 3.0f), lotPos.y + rng.range(-3.0f, 3.0f), 1.0f);
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 3B-IND: Proper Industrial Warehouse & Port Logistics District
    //   Large flat open paved freight yards, 6 full-scale loading-dock warehouses
    //   aligned to the straight freight avenues, and organized shipping container bays!
    // ------------------------------------------------------------------------
    {
        struct IndustrialBlockSpec {
            float cx, cz, yardHalfW, yardHalfD;
            bool isContainerYard;
            float whW, whD, whH, whYaw, whOffX, whOffZ;
            Vec3 tint;
        };
        const std::array<IndustrialBlockSpec, 6> indSpecs = {{
            // East Freight Row (between x=-276 and x=-144, right beside the two Cargo Piers!)
            { -210.0f, 256.0f, 54.0f, 30.0f, false, 48.0f, 26.0f, 14.8f,  0.0f,  -4.0f, -10.0f, {0.82f, 0.84f, 0.86f} },
            { -210.0f, 340.0f, 54.0f, 32.0f, true,   0.0f,  0.0f,  0.0f,  0.0f,   0.0f,   0.0f, {0.80f, 0.82f, 0.84f} },
            { -198.0f, 180.0f, 38.0f, 22.0f, false, 40.0f, 22.0f, 13.5f,  0.0f,   4.0f,  -4.0f, {0.76f, 0.80f, 0.84f} },
            // West Freight Row (between x=-408 and x=-276, large distribution centers + paved truck aprons!)
            { -342.0f, 256.0f, 54.0f, 30.0f, false, 52.0f, 28.0f, 16.0f,  PI,    -6.0f,   8.0f, {0.84f, 0.82f, 0.78f} },
            { -342.0f, 340.0f, 54.0f, 32.0f, false, 50.0f, 26.0f, 15.2f,  0.0f,   4.0f, -10.0f, {0.78f, 0.82f, 0.86f} },
            { -348.0f, 180.0f, 40.0f, 22.0f, true,   0.0f,  0.0f,  0.0f,  0.0f,   0.0f,   0.0f, {0.80f, 0.80f, 0.82f} }
        }};

        for (const auto& sp : indSpecs) {
            if (evaluateSolidLandSignedDist(sp.cx, sp.cz) < 16.0f) continue;
            float yardY = std::max(GROUND_LEVEL + 0.12f, sampleHeightGridBilinear(m_heightmap, sp.cx, sp.cz));
            // Carve a large dead-flat open paved concrete logistics yard (kBiomeUrban!)
            m_carvedPads.push_back(BuildingPad{sp.cx, sp.cz, sp.yardHalfW, sp.yardHalfD, 0.0f, yardY, 6.0f, kBiomeUrban});

            if (sp.isContainerYard) {
                // Organized shipping container stacks leaving wide open paved forklift & truck drive aisles!
                for (float rz : {-14.0f, -3.5f, 14.0f}) {
                    for (float rx : {-32.0f, -16.0f, 16.0f, 32.0f}) {
                        PendingCrateStack cs;
                        cs.px = sp.cx + rx;
                        cs.pz = sp.cz + rz;
                        cs.padY = yardY;
                        cs.stackH = 1 + int(rng.nextU32() % 2);
                        cs.colors[0] = containerColors[rng.nextU32() % containerColors.size()];
                        cs.colors[1] = containerColors[rng.nextU32() % containerColors.size()];
                        cs.dist = DistrictType::IndustrialDocks;
                        pendingCrates.push_back(cs);
                    }
                }
            } else {
                // Large proper industrial warehouse with wide open paved loading apron in front of its bay doors!
                PendingBuilding b;
                b.mesh = MeshID::WarehouseBuilding;
                b.cx = sp.cx + sp.whOffX;
                b.cz = sp.cz + sp.whOffZ;
                b.yaw = sp.whYaw;
                b.w = sp.whW;
                b.h = sp.whH;
                b.d = sp.whD;
                b.tint = sp.tint;
                b.mat = MaterialType::WoodMetal;
                b.rough = 0.56f;
                b.metal = 0.46f;
                b.emissive = 0.0f;
                b.dist = DistrictType::IndustrialDocks;
                b.colliderScale = 0.49f;
                b.padY = yardY;
                pendingBuildings.push_back(b);

                // Couple of freight containers tucked neatly to one side of the open loading yard
                for (float rx : {-sp.yardHalfW + 10.0f, sp.yardHalfW - 10.0f}) {
                    PendingCrateStack cs;
                    cs.px = sp.cx + rx;
                    cs.pz = sp.cz - sp.whOffZ * 1.4f;
                    cs.padY = yardY;
                    cs.stackH = 1 + int(rng.nextU32() % 2);
                    cs.colors[0] = containerColors[rng.nextU32() % containerColors.size()];
                    cs.colors[1] = containerColors[rng.nextU32() % containerColors.size()];
                    cs.dist = DistrictType::IndustrialDocks;
                    pendingCrates.push_back(cs);
                }
            }
        }
        // Additional large coastal warehouse flanking the South Industrial Quay (-210, 412)
        if (evaluateSolidLandSignedDist(-230.0f, 412.0f) > 22.0f) {
            float qy = std::max(GROUND_LEVEL + 0.12f, sampleHeightGridBilinear(m_heightmap, -230.0f, 412.0f));
            m_carvedPads.push_back(BuildingPad{-230.0f, 412.0f, 44.0f, 20.0f, 0.0f, qy, 5.5f, kBiomeUrban});
            PendingBuilding qb;
            qb.mesh = MeshID::WarehouseBuilding;
            qb.cx = -230.0f; qb.cz = 414.0f; qb.yaw = PI;
            qb.w = 54.0f; qb.h = 15.5f; qb.d = 24.0f;
            qb.tint = {0.80f, 0.83f, 0.86f};
            qb.mat = MaterialType::WoodMetal;
            qb.rough = 0.56f; qb.metal = 0.46f; qb.emissive = 0.0f;
            qb.dist = DistrictType::IndustrialDocks;
            qb.colliderScale = 0.49f;
            qb.padY = qy;
            pendingBuildings.push_back(qb);
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 3B-AMUSE: SUNSET PIER BEACHFRONT AMUSEMENT PARK (right by the Beach
    //   directly South of the Warehouse District: x in [-350..-162], z in [468..584]!)
    // ------------------------------------------------------------------------
    {
        const float apCx = -256.0f;
        const float apCz = 526.0f;
        // True low oceanfront boardwalk elevation right at the golden sandy beach edge!
        const float apPadY = GROUND_LEVEL + 1.4f;
        m_carvedPads.push_back(BuildingPad{apCx, apCz, 92.0f, 56.0f, 0.0f, apPadY, 18.0f, kBiomeUrban});
        // Carve a clean gentle beach boardwalk corridor from the Amusement Park South edge straight to the ocean
        // so Sunset Pier sits 100% ABOVE the sand and extends cleanly over the waves (ZERO buried docks!)
        float zSunsetShore = 635.0f;
        for (float zt = 578.0f; zt <= 720.0f; zt += 1.0f) {
            if (sampleHeightGridBilinear(m_heightmap, -256.0f, zt) <= 0.10f) {
                zSunsetShore = zt;
                break;
            }
        }
        const float apprMinZ = 578.0f;
        const float apprMaxZ = std::max(apprMinZ + 10.0f, zSunsetShore - 2.0f);
        m_carvedPads.push_back(BuildingPad{
            -256.0f, 0.5f * (apprMinZ + apprMaxZ),
            10.5f, 0.5f * (apprMaxZ - apprMinZ),
            0.0f, apPadY - 1.15f, 10.0f, kBiomeSand
        });

        m_amusementPark.valid = true;
        m_amusementPark.center = {apCx, apPadY, apCz};
        m_amusementPark.padY = apPadY;
        m_amusementPark.ferrisCenter = {-204.0f, apPadY, 548.0f};
        m_amusementPark.ferrisAxleY  = apPadY + 20.5f;
        m_amusementPark.ferrisRadius = 16.5f;
        m_amusementPark.ferrisYaw    = 0.24f;
        m_amusementPark.carouselCenter = {-296.0f, apPadY, 514.0f};
        m_amusementPark.carouselRadius = 6.6f;
        m_amusementPark.dropTowerCenter = {-328.0f, apPadY, 554.0f};

        // Oceanfront Cyclone Roller Coaster closed 3D Catmull-Rom spline track loop (high ocean-view lift hill + thrilling drop + camelbacks!)
        const std::vector<Vec3> coasterCtrl = {
            {-268.0f, apPadY + 4.4f,  496.0f}, // Station launch
            {-246.0f, apPadY + 10.5f, 488.0f}, // Lift hill climb
            {-220.0f, apPadY + 19.5f, 486.0f}, // Lift crest approach
            {-192.0f, apPadY + 24.5f, 494.0f}, // Peak ocean-view summit!
            {-174.0f, apPadY + 14.5f, 512.0f}, // Steep thrilling first drop!
            {-178.0f, apPadY + 5.6f,  536.0f}, // High-speed valley swoop beside Ferris wheel
            {-204.0f, apPadY + 14.8f, 568.0f}, // Beachfront airtime camelback hill #1
            {-236.0f, apPadY + 6.8f,  574.0f}, // Surfside low-altitude dip
            {-268.0f, apPadY + 13.5f, 566.0f}, // Airtime camelback hill #2
            {-288.0f, apPadY + 7.2f,  548.0f}, // Banked turn around Carousel
            {-286.0f, apPadY + 5.2f,  522.0f}, // Return straightaway
            {-278.0f, apPadY + 4.4f,  504.0f}  // Brake run back into station
        };
        m_amusementPark.coasterTrack.clear();
        const int nCtrl = static_cast<int>(coasterCtrl.size());
        constexpr int kSubSteps = 8; // 96 silky-smooth 3D track points!
        for (int i = 0; i < nCtrl; ++i) {
            const Vec3& p0 = coasterCtrl[size_t((i - 1 + nCtrl) % nCtrl)];
            const Vec3& p1 = coasterCtrl[size_t(i)];
            const Vec3& p2 = coasterCtrl[size_t((i + 1) % nCtrl)];
            const Vec3& p3 = coasterCtrl[size_t((i + 2) % nCtrl)];
            for (int s = 0; s < kSubSteps; ++s) {
                float t = float(s) / float(kSubSteps);
                float t2 = t * t, t3 = t2 * t;
                Vec3 pt = (p1 * 2.0f
                          + (p2 - p0) * t
                          + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2
                          + (-p0 + p1 * 3.0f - p2 * 3.0f + p3) * t3) * 0.5f;
                m_amusementPark.coasterTrack.push_back(pt);
            }
        }

        // Coastal palms, Mediterranean cypresses & pink sakura blossoms framing the amusement park perimeter!
        for (int i = 0; i < 12; ++i) {
            float fx = lerpf(-344.0f, -168.0f, float(i) / 11.0f);
            if (std::abs(fx - (-268.0f)) > 16.0f) {
                queuePalm(fx, 472.0f, rng.range(0.95f, 1.25f), rng.range(0.0f, TWO_PI));
            }
            if (std::abs(fx - (-256.0f)) > 22.0f) {
                queuePalm(fx, 584.0f, rng.range(0.98f, 1.30f), rng.range(0.0f, TWO_PI));
            }
        }
        for (float sz : {490.0f, 514.0f, 538.0f, 562.0f}) {
            queueTreeKind(PendingProp::Kind::Cypress, -344.0f, sz, 1.05f, 0);
            queueTreeKind(PendingProp::Kind::Blossom, -168.0f, sz, 1.02f, 0); // Soft sakura pink!
        }
    }

    // Carve a smooth shared emerald grass meadow pad for the Small Rainbow Temple (-560, 386), Rainbow Bridge (-560, 400) & Cat Temple (-532, 386)!
    if (m_cloudCity.valid) {
        const float rtY = std::max(GROUND_LEVEL + 0.6f, sampleHeightGridBilinear(m_heightmap, -546.0f, 394.0f));
        m_carvedPads.push_back(BuildingPad{-546.0f, 394.0f, 46.0f, 30.0f, 0.0f, rtY, 16.0f, kBiomeGrass});
    }

    // ------------------------------------------------------------------------
    // PHASE 3C: Dense Organic Whispering Pines Forest + Trailside Nature Props
    //   Strictly respects m_featureMask so ZERO trees/boulders block dirt trails or roads!
    // ------------------------------------------------------------------------
    for (int t = 0; t < 2400; ++t) {
        float px = rng.range(-690.0f, 690.0f);
        float pz = rng.range(-710.0f, 610.0f);
        if (evaluateSolidLandSignedDist(px, pz) < 12.0f) continue;
        // Skip Downtown Grid, Central Park, Zoo & Graveyard (already landscaped above)
        if (px > -224.0f && px < 224.0f && pz > -224.0f && pz < 188.0f) continue;
        if (px >  140.0f && px < 364.0f && pz > -292.0f && pz < -68.0f) continue;
        if (px > -374.0f && px < -262.0f && pz > -328.0f && pz < -232.0f) continue;
        if (!isClearOfRoadsAndTrails(px, pz, 2.6f)) continue;

        // Avoid placing trees inside any carved building pad
        bool hitsPad = false;
        for (const auto& pad : m_carvedPads) {
            float pr = std::max(pad.halfW, pad.halfD) + 2.8f;
            float dx = px - pad.cx;
            float dz = pz - pad.cz;
            if (dx * dx + dz * dz < pr * pr) { hitsPad = true; break; }
        }
        if (hitsPad) continue;

        auto inDragonClearing = [&](float xTest, float zTest) -> bool {
            bool nearDragon = m_dragonCave.valid &&
                              std::abs(xTest - m_dragonCave.center.x) < 25.0f &&
                              zTest > (m_dragonCave.center.z - 24.0f) &&
                              zTest < (m_dragonCave.center.z + 56.0f);
            bool nearWaterDragon = m_waterDragonCave.valid &&
                                   distanceSqXZ({xTest, 0.0f, zTest}, m_waterDragonCave.center) < 34.0f * 34.0f;
            bool inDinoZoo = (xTest > -82.0f && xTest < 34.0f && zTest > -646.0f && zTest < -552.0f);
            return nearDragon || nearWaterDragon || inDinoZoo;
        };
        if (inDragonClearing(px, pz)) continue;

        DistrictType dist = getDistrict(px, pz);
        if (dist == DistrictType::PineForest) {
            // Spawn natural dense pine groves (1 hero pine + 1-2 companion pines!) around clearings & dirt trails
            queuePine(px, pz, rng.range(0.98f, 1.82f));
            int companions = 1 + int(rng.nextU32() % 2);
            for (int c = 0; c < companions; ++c) {
                float cx2 = px + rng.range(-9.5f, 9.5f);
                float cz2 = pz + rng.range(-9.5f, 9.5f);
                if (isClearOfRoadsAndTrails(cx2, cz2, 2.2f) && !inDragonClearing(cx2, cz2)) {
                    queuePine(cx2, cz2, rng.range(0.88f, 1.56f));
                }
            }
            if (rng.next01() < 0.48f) {
                float bx = px + rng.range(-4.2f, 4.2f);
                float bz = pz + rng.range(-4.2f, 4.2f);
                if (isClearOfRoadsAndTrails(bx, bz, 1.6f) && !inDragonClearing(bx, bz)) {
                    queueBush(bx, bz, rng.range(0.85f, 1.42f));
                }
            }
            if (rng.next01() < 0.16f) {
                float rx = px + rng.range(-6.5f, 6.5f);
                float rz = pz + rng.range(-6.5f, 6.5f);
                if (isClearOfRoadsAndTrails(rx, rz, 2.4f) && !inDragonClearing(rx, rz)) {
                    queueBoulder(rx, rz, rng.range(1.2f, 2.5f));
                }
            }
        } else if (dist == DistrictType::BeachCoast) {
            if (rng.next01() < 0.42f) {
                queuePalm(px, pz, rng.range(0.90f, 1.32f), rng.range(0.0f, TWO_PI));
            }
        } else if (dist == DistrictType::ResidentialHills || dist == DistrictType::Midtown) {
            if (rng.next01() < 0.36f) {
                if (rng.next01() < 0.28f) queuePine(px, pz, rng.range(0.92f, 1.35f));
                else                      queueTree(px, pz, rng.range(0.92f, 1.38f));
                if (rng.next01() < 0.30f) {
                    queueBush(px + rng.range(-3.2f, 3.2f), pz + rng.range(-3.2f, 3.2f), rng.range(0.85f, 1.25f));
                }
            }
        }
    }

    // Place rustic wooden benches & trailside pine clusters framing the 6 Forest Dirt Trails!
    for (size_t ti = 0; ti < m_dirtTrails.size(); ti += 5) {
        const auto& seg = m_dirtTrails[ti];
        Vec2 ab = seg.b - seg.a;
        float len = ab.length();
        if (len < 2.0f) continue;
        Vec2 dir = ab / len;
        Vec2 perp{-dir.y, dir.x};
        Vec2 mid = (seg.a + seg.b) * 0.5f;
        float trailYaw = std::atan2(dir.x, dir.y);
        float side = ((ti / 5) & 1) ? 1.0f : -1.0f;
        Vec2 benchPos = mid + perp * (side * (seg.halfWidth + 2.4f));
        if (evaluateSolidLandSignedDist(benchPos.x, benchPos.y) > 10.0f &&
            (sampleFeatureMask(benchPos.x, benchPos.y) & (2u | 4u)) == 0u) {
            queueBench(benchPos.x, benchPos.y, trailYaw + (side > 0.0f ? -HALF_PI : HALF_PI));
            if ((ti % 10) == 0) {
                Vec2 rockPos = mid - perp * (side * (seg.halfWidth + 3.4f));
                if (isClearOfRoadsAndTrails(rockPos.x, rockPos.y, 1.4f)) {
                    queueBoulder(rockPos.x, rockPos.y, rng.range(1.0f, 1.8f));
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 4: Carve Building Pads, Recess Roadbeds (-0.38m) & Bake 8-Level Quadtree!
    // ------------------------------------------------------------------------
    const auto tAfterPhase3 = ProfileClock::now();
    carveBuildingPadsIntoHeightmap();
    const auto tAfterCarvePads = ProfileClock::now();
    applyRoadbedRecessionAndSyncPhysics();
    const auto tAfterRecess = ProfileClock::now();
    bakeHeightmapGpuAndQuadtree();
    const auto tAfterBakeHm = ProfileClock::now();

    // ------------------------------------------------------------------------
    // PHASE 5: Emit Zero-Clip Subdivided Hermite Roads (12 strips/arm), Sidewalks & Props
    // ------------------------------------------------------------------------
    auto placeTrafficGantry = [&](int nodeIdx, float px, float pz, float yaw, bool controlsXAxis) {
        float gy = getGroundHeight(px, pz) + 0.06f;
        Mat4 m = Mat4::trs({px, gy, pz}, yaw, 0.0f, 0.0f, Vec3(1.0f));
        uint32_t instIdx = static_cast<uint32_t>(m_staticInstances.size());
        int32_t baseSigIdx = static_cast<int32_t>(m_trafficSignals.size());
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficLight, m,
            {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
        ));
        for (float sz : {2.60f, 4.40f}) {
            TrafficSignalMount mount;
            mount.nodeIndex     = nodeIdx;
            mount.controlsXAxis = controlsXAxis;
            mount.redBulbPos    = m.transformPoint({0.0f, 5.82f, sz});
            mount.yellowBulbPos = m.transformPoint({0.0f, 5.55f, sz});
            mount.greenBulbPos  = m.transformPoint({0.0f, 5.28f, sz});
            m_trafficSignals.push_back(mount);
        }
        DestructibleProp dp;
        dp.staticInstanceIdx = instIdx;
        dp.trafficSignalIdx  = baseSigIdx;
        dp.worldPos          = {px, gy, pz};
        dp.baseModel         = m;
        dp.baseTint          = m_staticInstances[instIdx].albedoTint;
        dp.pbrParams         = m_staticInstances[instIdx].pbrParams;
        dp.mesh              = MeshID::TrafficLight;
        dp.radius            = 0.85f;
        dp.height            = 6.4f;
        dp.health            = 38.0f;
        dp.pointValue        = 250;
        m_destructibleProps.push_back(dp);
    };

    // Subdivided Hermite road arm matching recessed roadbed to <1cm (handles BOTH grid boulevards & curved winding roads!)
    auto emitSlopedRoadArm = [&](Vec2 a, float ha, Vec2 b, float hb, float yaw, float roadWidth, bool isGrid, bool emitSidewalks, float yBias) {
        const int SUBDIV = isGrid ? 12 : 6;
        Vec2 ab = b - a;
        float totalLen = ab.length();
        float halfW = roadWidth * 0.5f;
        if (isGrid && totalLen <= roadWidth + 1.0f) return;
        if (totalLen <= 2.0f) return;
        Vec2 dir = ab / totalLen;
        Vec2 perp{-dir.y, dir.x};

        // For Downtown Grid arms: stop flush at the 16m flat intersection pad.
        // For Winding Outskirts curves: extend +/- 0.36*halfW over the bend vertex so curved turns have ZERO corner gaps!
        float startD = isGrid ? halfW : (-halfW * 0.36f);
        float endD   = isGrid ? (totalLen - halfW) : (totalLen + halfW * 0.36f);
        float span   = endD - startD;
        if (span <= 0.5f) return;
        float step   = span / float(SUBDIV);

        for (int s = 0; s < SUBDIV; ++s) {
            float t0 = float(s) / float(SUBDIV);
            float t1 = float(s + 1) / float(SUBDIV);
            float d0 = startD + t0 * span;
            float d1 = startD + t1 * span;
            Vec2 pm  = a + dir * ((d0 + d1) * 0.5f);

            float s0 = clampf(d0 / totalLen, 0.0f, 1.0f);
            float s1 = clampf(d1 / totalLen, 0.0f, 1.0f);
            float h0 = evalRoadHermite(ha, hb, s0);
            float h1 = evalRoadHermite(ha, hb, s1);
            float hm = 0.5f * (h0 + h1) + yBias;
            float dh = h1 - h0;
            float pitch = -std::atan2(dh, step);
            float len3D = std::sqrt(step * step + dh * dh) + 0.14f;

            m_staticInstances.push_back(makeStaticInst(
                MeshID::RoadSegment,
                Mat4::trs({pm.x, hm, pm.y}, yaw, pitch, 0.0f, {roadWidth, 1.8f, len3D}),
                isGrid ? Vec3{1.0f, 1.0f, 1.0f} : Vec3{0.92f, 0.91f, 0.90f},
                MaterialType::Asphalt, isGrid ? 0.76f : 0.80f, 0.0f, 0.0f, false
            ));

            if (emitSidewalks) {
                float swOff = halfW + SIDEWALK_WIDTH * 0.5f + 0.04f;
                for (float side : {-1.0f, 1.0f}) {
                    Vec2 sp = pm + perp * (side * swOff);
                    if (evaluateSolidLandSignedDist(sp.x, sp.y) < 3.5f) continue;
                    // Avoid placing sidewalk slabs across intersecting asphalt on curved transitions
                    if (!isGrid && (sampleFeatureMask(sp.x, sp.y) & 2u) != 0u) continue;
                    float swH = 2.8f;
                    float swTop = hm + 0.14f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::SidewalkBlock,
                        Mat4::trs({sp.x, swTop - swH, sp.y}, yaw, pitch, 0.0f, {SIDEWALK_WIDTH, swH, len3D}),
                        {0.86f, 0.85f, 0.83f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false
                    ));
                }
            }
        }
    };

    // 5A. Node Intersection Pads, Downtown Signals & Street Furniture
    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const auto& n = m_roadNodes[i];
        float hNode = getGroundHeight(n.pos.x, n.pos.y);

        int deg = 0;
        for (int d = 0; d < 4; ++d) {
            if (n.neighbors[d] >= 0) ++deg;
        }

        if (n.isGridNode) {
            int gx = int(std::round(n.pos.x / BLOCK_SIZE));
            int gz = int(std::round(n.pos.y / BLOCK_SIZE));

            // Dead-flat intersection asphalt pad matching the flat intersection landing at nodeElev[i]!
            m_staticInstances.push_back(makeStaticInst(
                MeshID::RoadSegment,
                Mat4::trs({n.pos.x, hNode + 0.020f, n.pos.y}, 0.0f, 0.0f, 0.0f, {ROAD_WIDTH + 0.18f, 1.0f, ROAD_WIDTH + 0.18f}),
                {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.78f, 0.0f, 0.0f, false
            ));

            if (n.hasTrafficLight && deg >= 3) {
                float off = ROAD_WIDTH * 0.5f + 1.35f;
                if (evaluateSolidLandSignedDist(n.pos.x + off, n.pos.y + off) > 3.0f) {
                    placeTrafficGantry(static_cast<int>(i), n.pos.x + off, n.pos.y + off, PI, true);
                }
                if (evaluateSolidLandSignedDist(n.pos.x - off, n.pos.y - off) > 3.0f) {
                    placeTrafficGantry(static_cast<int>(i), n.pos.x - off, n.pos.y - off, HALF_PI, false);
                }
            }

            if (deg >= 3) {
                float curbOff = ROAD_WIDTH * 0.5f + 0.95f;
                float hx = n.pos.x - curbOff;
                float hz = n.pos.y + curbOff + 3.2f;
                if (evaluateSolidLandSignedDist(hx, hz) > 4.0f) {
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::FireHydrant,
                        Mat4::trs({hx, getGroundHeight(hx, hz) + 0.04f, hz}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.88f, 0.14f, 0.10f}, MaterialType::CarPaint, 0.24f, 0.45f, 0.0f, true
                    ));
                }
                if (((gx + gz) & 1) == 0) {
                    float mx = n.pos.x + curbOff + 0.6f;
                    float mz = n.pos.y - curbOff - 3.6f;
                    if (evaluateSolidLandSignedDist(mx, mz) > 4.0f) {
                        m_staticInstances.push_back(makeStaticInst(
                            MeshID::Mailbox,
                            Mat4::trs({mx, getGroundHeight(mx, mz) + 0.04f, mz}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                            {0.14f, 0.30f, 0.66f}, MaterialType::CarPaint, 0.26f, 0.42f, 0.0f, true
                        ));
                    }
                }
                if (((gx * 3 + gz) & 1) == 0) {
                    float tx = n.pos.x + curbOff + 0.5f;
                    float tz = n.pos.y + curbOff + 3.4f;
                    if (evaluateSolidLandSignedDist(tx, tz) > 4.0f) {
                        m_staticInstances.push_back(makeStaticInst(
                            MeshID::TrashBin,
                            Mat4::trs({tx, getGroundHeight(tx, tz) + 0.04f, tz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                            {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                        ));
                    }
                }
            }
        } else if (deg >= 3) {
            // Winding 3-way T/Y-junction solid asphalt cap aligned to the first incident road arm!
            float jYaw = 0.0f;
            for (int d = 0; d < 4; ++d) {
                if (n.neighbors[d] >= 0) {
                    Vec2 dv = m_roadNodes[size_t(n.neighbors[d])].pos - n.pos;
                    jYaw = std::atan2(dv.x, dv.y);
                    break;
                }
            }
            float padW = n.roadHalfWidth * 2.15f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::RoadSegment,
                Mat4::trs({n.pos.x, hNode + 0.013f, n.pos.y}, jYaw, 0.0f, 0.0f, {padW, 1.2f, padW}),
                {0.86f, 0.85f, 0.86f}, MaterialType::Asphalt, 0.80f, 0.0f, 0.0f, false
            ));
        }
    }

    // 5B. Emit All Road Arms (Downtown Grid Boulevards + Organic Curved Outskirts & Mountain Roads!)
    for (size_t ei = 0; ei < m_roadEdges.size(); ++ei) {
        const auto& edge = m_roadEdges[ei];
        const auto& n = m_roadNodes[size_t(edge.u)];
        const auto& m = m_roadNodes[size_t(edge.v)];
        float hU = getGroundHeight(n.pos.x, n.pos.y);
        float hV = getGroundHeight(m.pos.x, m.pos.y);
        Vec2 ab = m.pos - n.pos;
        float len = ab.length();
        if (len < 2.0f) continue;
        Vec2 dir = ab / len;
        Vec2 perp{-dir.y, dir.x};
        Vec2 mid = (n.pos + m.pos) * 0.5f;
        float armYaw = std::atan2(dir.x, dir.y);
        float roadW = edge.halfWidth * 2.0f;
        // 7mm alternating offset on curved segments prevents any coplanar Z-fighting at bend overlaps!
        float yBias = edge.isGrid ? 0.020f : ((ei & 1u) ? 0.025f : 0.018f);

        emitSlopedRoadArm(n.pos, hU, m.pos, hV, armYaw, roadW, edge.isGrid, edge.hasSidewalks, yBias);

        if (edge.isGrid) {
            int gx = int(std::round(n.pos.x / BLOCK_SIZE));
            int gz = int(std::round(n.pos.y / BLOCK_SIZE));
            bool alongX = std::abs(dir.x) > std::abs(dir.y);

            if ((alongX && ((gz & 1) == 0)) || (!alongX && ((gx & 1) == 0))) {
                Vec2 lampP = mid + (alongX ? Vec2{0.0f, -(ROAD_WIDTH * 0.5f + 1.25f)}
                                           : Vec2{-(ROAD_WIDTH * 0.5f + 1.25f), 0.0f});
                float ly = getGroundHeight(lampP.x, lampP.y) + 0.04f;
                float lYaw = alongX ? 0.0f : HALF_PI;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::StreetLamp,
                    Mat4::trs({lampP.x, ly, lampP.y}, lYaw, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
                ));
                Vec3 bulbOff = alongX ? Vec3{0.0f, 7.15f, 2.15f} : Vec3{2.15f, 7.15f, 0.0f};
                m_streetLamps.push_back(StreetLampInfo{{lampP.x + bulbOff.x, ly + bulbOff.y, lampP.y + bulbOff.z}, lYaw});
            }

            // Downtown sidewalk trees, palms & benches
            bool coastalAv = (gz >= 1);
            for (float dOff : {-14.0f, 14.0f}) {
                Vec2 tp = mid + dir * dOff + (alongX ? Vec2{0.0f, -(ROAD_WIDTH * 0.5f + 1.85f)}
                                                     : Vec2{-(ROAD_WIDTH * 0.5f + 1.85f), 0.0f});
                if (evaluateSolidLandSignedDist(tp.x, tp.y) > 5.0f && (sampleFeatureMask(tp.x, tp.y) & 2u) == 0u &&
                    !(tp.x > -128.0f && tp.x < -88.0f && tp.y > 118.0f && tp.y < 146.0f) &&
                    !(tp.x >   16.0f && tp.x <  56.0f && tp.y > -168.0f && tp.y < -140.0f) &&
                    !(tp.x >  -56.0f && tp.x < -16.0f && tp.y > -168.0f && tp.y < -140.0f)) {
                    float ty = getGroundHeight(tp.x, tp.y) + 0.04f;
                    if (coastalAv || (!alongX && gx == 0)) {
                        Mat4 pm = Mat4::trs({tp.x, ty, tp.y}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.88f, 1.08f)));
                        m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, pm, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
                        m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, pm, {0.88f, 1.00f, 0.84f}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
                    } else if (((gx + gz) & 1) == (alongX ? 0 : 1)) {
                        Mat4 tm = Mat4::trs({tp.x, ty, tp.y}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.76f, 0.94f)));
                        m_staticInstances.push_back(makeStaticInst(MeshID::TreeTrunk, tm, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
                        m_staticInstances.push_back(makeStaticInst(MeshID::TreeCanopy, tm, {0.88f, 1.00f, 0.86f}, MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true));
                    }
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::BushCluster,
                        Mat4::trs({tp.x, ty, tp.y}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(0.72f)),
                        {0.86f, 0.98f, 0.84f}, MaterialType::Foliage, 0.78f, 0.0f, 0.0f, false
                    ));
                }
            }

            if ((alongX && (gz == 0 || gz == 2 || gz == -2) && ((gx & 1) == 0)) ||
                (!alongX && (gx == 0 || gx == -2 || gx == 2) && ((gz & 1) == 0))) {
                Vec2 bsp = alongX ? Vec2{mid.x + 6.0f, n.pos.y + ROAD_WIDTH * 0.5f + 2.1f}
                                  : Vec2{n.pos.x + ROAD_WIDTH * 0.5f + 2.1f, mid.y - 6.0f};
                if (evaluateSolidLandSignedDist(bsp.x, bsp.y) > 4.0f && (sampleFeatureMask(bsp.x, bsp.y) & 2u) == 0u) {
                    float bsy = getGroundHeight(bsp.x, bsp.y) + 0.04f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::BusStop,
                        Mat4::trs({bsp.x, bsy, bsp.y}, alongX ? PI : -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.94f, 0.96f, 0.98f}, MaterialType::WoodMetal, 0.34f, 0.65f, 0.0f, true
                    ));
                    Vec2 pedSpot = alongX ? Vec2{bsp.x, bsp.y - 1.0f} : Vec2{bsp.x - 1.0f, bsp.y};
                    m_pedSpawnPoints.push_back({pedSpot.x, getGroundHeight(pedSpot.x, pedSpot.y), pedSpot.y});
                }
            }

            if (m_parkedCarSpawns.size() < 42 && (rng.next01() < 0.45f || (std::abs(n.pos.x) <= 72.0f && std::abs(n.pos.y) <= 72.0f))) {
                Vec2 cp = mid + perp * 5.6f - dir * 8.0f;
                m_parkedCarSpawns.push_back({cp.x, getGroundHeight(cp.x, cp.y), cp.y});
            }
        } else {
            // Winding Outskirts & Scenic Mountain Roads: spaced roadside lamps, coastal palms & shoulder walkers!
            DistrictType dist = getDistrict(mid.x, mid.y);
            if ((ei % 3u) == 0u && dist != DistrictType::PineForest) {
                Vec2 lp = mid + perp * (edge.halfWidth + 1.45f);
                if (evaluateSolidLandSignedDist(lp.x, lp.y) > 4.0f && (sampleFeatureMask(lp.x, lp.y) & 2u) == 0u) {
                    float ly = getGroundHeight(lp.x, lp.y) + 0.04f;
                    float lYaw = armYaw - HALF_PI;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::StreetLamp,
                        Mat4::trs({lp.x, ly, lp.y}, lYaw, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.90f, 0.92f, 0.95f}, MaterialType::WoodMetal, 0.38f, 0.76f, 0.0f, true
                    ));
                    Vec2 armIn = perp * (-2.0f);
                    m_streetLamps.push_back(StreetLampInfo{{lp.x + armIn.x, ly + 7.15f, lp.y + armIn.y}, lYaw});
                }
            }
            // Add suburban & coastal sidewalk/shoulder ped spawns along winding Midtown, Hills & Beach roads!
            if ((ei % 2u) == 0u && dist != DistrictType::PineForest) {
                float side = (ei & 2u) ? 1.0f : -1.0f;
                Vec2 pp = mid + perp * (side * (edge.halfWidth + 1.85f));
                if (evaluateSolidLandSignedDist(pp.x, pp.y) > 5.0f && (sampleFeatureMask(pp.x, pp.y) & 2u) == 0u) {
                    m_pedSpawnPoints.push_back({pp.x, getGroundHeight(pp.x, pp.y) + 0.04f, pp.y});
                }
            }
            // Occasional parked cars tucked along suburban & beach winding roads
            if (m_parkedCarSpawns.size() < 56 && (ei % 7u) == 0u && dist != DistrictType::PineForest) {
                Vec2 cp = mid + perp * (edge.halfWidth - 1.9f);
                bool inBridgeApproach = (cp.y >= 176.0f && cp.y <= 400.0f) &&
                    (std::abs(cp.x - 288.0f) < 16.0f || std::abs(cp.x - 432.0f) < 16.0f);
                if (!inBridgeApproach && evaluateSolidLandSignedDist(cp.x, cp.y) > 6.0f) {
                    m_parkedCarSpawns.push_back({cp.x, getGroundHeight(cp.x, cp.y), cp.y});
                }
            }
        }
    }

    const std::array<Vec2, 4> heroParkedXZ = {{{5.6f, 26.0f}, {-5.6f, -28.0f}, {28.0f, 5.6f}, {-30.0f, -5.6f}}};
    for (int k = 3; k >= 0; --k) {
        Vec2 p = heroParkedXZ[size_t(k)];
        m_parkedCarSpawns.insert(m_parkedCarSpawns.begin(), {p.x, getGroundHeight(p.x, p.y), p.y});
    }

    // ------------------------------------------------------------------------
    // PHASE 6: Emit Carved-Pad Buildings, Foundation Plinths, Stores, Parks & Props
    // ------------------------------------------------------------------------
    for (const auto& pr : promenades) {
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock,
            Mat4::trs({pr.px, GROUND_LEVEL, pr.pz}, 0.0f, 0.0f, 0.0f, {pr.pw, 0.22f, pr.pd}),
            {0.84f, 0.82f, 0.78f}, MaterialType::Concrete, 0.82f, 0.0f, 0.0f, false
        ));
        float swTop = GROUND_LEVEL + 0.22f;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::StreetLamp,
            Mat4::trs({pr.px, swTop, 179.0f}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
            {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
        ));
        m_streetLamps.push_back(StreetLampInfo{{pr.px, GROUND_LEVEL + 7.35f, 181.1f}, 0.0f});
        queuePalm(pr.px - 16.0f, 158.0f, rng.range(0.98f, 1.18f), rng.range(0.0f, TWO_PI));
        queuePalm(pr.px + 14.0f, 158.0f, rng.range(0.95f, 1.16f), rng.range(0.0f, TWO_PI));
        queuePalm(pr.px - 6.0f,  176.5f, rng.range(0.92f, 1.12f), rng.range(0.0f, TWO_PI));
        queueBench(pr.px + 5.0f,  176.0f, 0.0f);
        queueBench(pr.px - 18.0f, 176.0f, 0.0f);
        queueBush(pr.px - 12.0f,  158.0f, 1.05f);
        queueBush(pr.px + 18.0f,  158.0f, 1.00f);
        queueTrash(pr.px + 8.5f,  176.0f);

        m_pedSpawnPoints.push_back({pr.px - 10.0f, swTop, 166.0f});
        m_pedSpawnPoints.push_back({pr.px,         swTop, 169.0f});
        m_pedSpawnPoints.push_back({pr.px + 12.0f, swTop, 173.0f});
        m_pedSpawnPoints.push_back({pr.px - 2.0f,  swTop, 160.0f});
    }

    // Dense Downtown Grid Sidewalk Ped Spawns (strictly inside Central Downtown Grid blocks!)
    float pedOff = (BLOCK_SIZE - ROAD_WIDTH - 0.08f) * 0.5f - 1.8f;
    for (int bz = -3; bz <= 1; ++bz) {
        for (int bx = -3; bx <= 2; ++bx) {
            float cx = (float(bx) + 0.5f) * BLOCK_SIZE;
            float cz = (float(bz) + 0.5f) * BLOCK_SIZE;
            if (evaluateSolidLandSignedDist(cx, cz) < 20.0f) continue;
            DistrictType dist = getDistrict(cx, cz);
            if (dist == DistrictType::CentralPark || dist == DistrictType::Zoo || dist == DistrictType::PineForest) continue;
            auto pushPed = [&](float px, float pz) {
                if (evaluateSolidLandSignedDist(px, pz) > 4.0f && (sampleFeatureMask(px, pz) & 2u) == 0u) {
                    m_pedSpawnPoints.push_back({px, getGroundHeight(px, pz) + 0.04f, pz});
                }
            };
            pushPed(cx - pedOff, cz - 18.0f);
            pushPed(cx - pedOff, cz -  4.0f);
            pushPed(cx - pedOff, cz + 14.0f);
            pushPed(cx + pedOff, cz - 14.0f);
            pushPed(cx + pedOff, cz +  4.0f);
            pushPed(cx + pedOff, cz + 18.0f);
            pushPed(cx - 16.0f, cz - pedOff);
            pushPed(cx +  2.0f, cz - pedOff);
            pushPed(cx + 18.0f, cz - pedOff);
            pushPed(cx - 18.0f, cz + pedOff);
            pushPed(cx -  2.0f, cz + pedOff);
            pushPed(cx + 16.0f, cz + pedOff);
        }
    }

    // ------------------------------------------------------------------------
    // Emit Emerald Central Park Paths, Pond, Fountain, Helipad & Park Crowds
    // ------------------------------------------------------------------------
    if (centralParkBuilt) {
        float pcx = -144.0f, pcz = -72.0f;
        float py = getGroundHeight(pcx, pcz);
        m_centralParkCenter = {pcx, py, pcz};
        // Cross paved footpaths (E-W & N-S) + central stone plaza
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({pcx, py - 0.14f, pcz}, 0.0f, 0.0f, 0.0f, {116.0f, 0.24f, 6.2f}),
            {0.84f, 0.82f, 0.78f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({pcx, py - 0.14f, pcz}, 0.0f, 0.0f, 0.0f, {6.2f, 0.24f, 116.0f}),
            {0.84f, 0.82f, 0.78f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({pcx, py - 0.10f, pcz}, 0.0f, 0.0f, 0.0f, {18.0f, 0.24f, 18.0f}),
            {0.88f, 0.86f, 0.82f}, MaterialType::MarbleStorefront, 0.55f, 0.05f, 0.0f, false));
        // Central stone fountain basin + pedestal
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({pcx, py + 0.12f, pcz}, 0.0f, 0.0f, 0.0f, {6.4f, 0.65f, 6.4f}),
            {0.86f, 0.85f, 0.83f}, MaterialType::MarbleStorefront, 0.35f, 0.08f, 0.0f, true));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({pcx, py + 0.72f, pcz}, 0.0f, 0.0f, 0.0f, {5.2f, 0.12f, 5.2f}),
            {0.12f, 0.54f, 0.76f}, MaterialType::GlassFacade, 0.06f, 0.15f, 0.12f, false));
        addCollider(AABB{{pcx - 3.3f, py - 1.0f, pcz - 3.3f}, {pcx + 3.3f, py + 1.4f, pcz + 3.3f}}, DistrictType::CentralPark, false);

        // Scenic Central Park Pond (NW quadrant)
        float pondX = -166.0f, pondZ = -92.0f;
        float pondY = getGroundHeight(pondX, pondZ);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({pondX, pondY - 0.06f, pondZ}, 0.0f, 0.0f, 0.0f, {36.0f, 0.22f, 26.0f}),
            {0.76f, 0.75f, 0.72f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({pondX, pondY + 0.22f, pondZ}, 0.0f, 0.0f, 0.0f, {32.0f, 0.12f, 22.0f}),
            {0.08f, 0.38f, 0.54f}, MaterialType::GlassFacade, 0.05f, 0.22f, 0.05f, false));

        // Central Park Helipad (SE corner at -108, -28) with crisp glowing yellow "H"
        float hx = -108.0f, hz = -28.0f;
        float hy = getGroundHeight(hx, hz);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({hx, hy - 0.08f, hz}, 0.0f, 0.0f, 0.0f, {20.0f, 0.24f, 20.0f}),
            {0.34f, 0.36f, 0.38f}, MaterialType::Asphalt, 0.78f, 0.04f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({hx - 2.6f, hy + 0.19f, hz}, 0.0f, 0.0f, 0.0f, {1.1f, 0.05f, 8.6f}),
            {0.98f, 0.80f, 0.10f}, MaterialType::Concrete, 0.55f, 0.02f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({hx + 2.6f, hy + 0.19f, hz}, 0.0f, 0.0f, 0.0f, {1.1f, 0.05f, 8.6f}),
            {0.98f, 0.80f, 0.10f}, MaterialType::Concrete, 0.55f, 0.02f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({hx, hy + 0.19f, hz}, 0.0f, 0.0f, 0.0f, {5.2f, 0.05f, 1.1f}),
            {0.98f, 0.80f, 0.10f}, MaterialType::Concrete, 0.55f, 0.02f, 0.0f, false));

        // Park lamps + 48 strolling park visitor spawns
        for (float lx : {-176.0f, -144.0f, -112.0f}) {
            for (float lz : {-104.0f, -40.0f}) {
                float ly = getGroundHeight(lx, lz);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::StreetLamp, Mat4::trs({lx, ly, lz}, 0.0f, 0.0f, 0.0f, Vec3(0.92f)),
                    {0.26f, 0.34f, 0.28f}, MaterialType::WoodMetal, 0.42f, 0.65f, 0.0f, true));
                m_streetLamps.push_back(StreetLampInfo{{lx, ly + 6.6f, lz + 1.8f}, 0.0f});
            }
        }
        for (int p = 0; p < 48; ++p) {
            float px = pcx + rng.range(-50.0f, 50.0f);
            float pz = pcz + rng.range(-50.0f, 50.0f);
            if (px < -148.0f && px > -184.0f && pz < -78.0f && pz > -106.0f) continue;
            if (px > -120.0f && pz > -40.0f) continue;
            m_pedSpawnPoints.push_back({px, getGroundHeight(px, pz) + 0.04f, pz});
        }
    }

    // ------------------------------------------------------------------------
    // Emit Grand Theft City Zoo Walkways, Fenced Enclosures, Penguin Pool & 68 Animals!
    // ------------------------------------------------------------------------
    if (zooBuilt) {
        float zcx = 252.0f, zcz = -180.0f;
        float zy = getGroundHeight(zcx, zcz);
        m_zooCenter = {zcx, zy, zcz};

        // Grand N-S and E-W visitor promenades
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({zcx, zy - 0.14f, zcz}, 0.0f, 0.0f, 0.0f, {12.0f, 0.24f, 188.0f}),
            {0.86f, 0.83f, 0.77f}, MaterialType::Concrete, 0.82f, 0.0f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({zcx, zy - 0.14f, zcz}, 0.0f, 0.0f, 0.0f, {188.0f, 0.24f, 12.0f}),
            {0.86f, 0.83f, 0.77f}, MaterialType::Concrete, 0.82f, 0.0f, 0.0f, false));
        // Secondary walkways separating the middle & outer enclosures
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({zcx, zy - 0.14f, -206.0f}, 0.0f, 0.0f, 0.0f, {178.0f, 0.24f, 7.0f}),
            {0.84f, 0.81f, 0.75f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({zcx, zy - 0.14f, -154.0f}, 0.0f, 0.0f, 0.0f, {178.0f, 0.24f, 7.0f}),
            {0.84f, 0.81f, 0.75f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false));

        // South Main Zoo Entrance Archway (at z = -88)
        float gateZ = -88.0f;
        float gateY = getGroundHeight(zcx, gateZ);
        for (float sx : {-6.5f, 6.5f}) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::SidewalkBlock, Mat4::trs({zcx + sx, gateY, gateZ}, 0.0f, 0.0f, 0.0f, {1.4f, 6.2f, 1.4f}),
                {0.62f, 0.44f, 0.26f}, MaterialType::WoodMetal, 0.72f, 0.05f, 0.0f, true));
        }
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({zcx, gateY + 6.4f, gateZ}, 0.0f, 0.0f, 0.0f, {15.0f, 1.4f, 0.8f}),
            {0.18f, 0.56f, 0.26f}, MaterialType::WoodMetal, 0.42f, 0.15f, 0.35f, true));

        // Antarctic Penguin Aquatic Pool in the SE-Middle enclosure (308, -180)
        float poolY = getGroundHeight(308.0f, -180.0f);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock, Mat4::trs({308.0f, poolY - 0.06f, -180.0f}, 0.0f, 0.0f, 0.0f, {24.0f, 0.24f, 16.0f}),
            {0.88f, 0.92f, 0.96f}, MaterialType::Concrete, 0.50f, 0.0f, 0.0f, false));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad, Mat4::trs({308.0f, poolY + 0.22f, -180.0f}, 0.0f, 0.0f, 0.0f, {20.0f, 0.12f, 12.0f}),
            {0.14f, 0.62f, 0.86f}, MaterialType::GlassFacade, 0.05f, 0.20f, 0.10f, false));

        // Helper to fence a rectangular habitat with continuous MeshID::ZooFence panels (open 6m gate on center side!)
        auto emitZooEnclosure = [&](float ecx, float ecz, float ew, float ed, AnimalSpecies species, int count, float minScale, float maxScale) {
            float halfW = ew * 0.5f;
            float halfD = ed * 0.5f;
            auto placeFenceSeg = [&](float fx, float fz, float yaw, float segLen) -> uint32_t {
                float fy = getGroundHeight(fx, fz);
                uint32_t instIdx = static_cast<uint32_t>(m_staticInstances.size());
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::ZooFence, Mat4::trs({fx, fy, fz}, yaw, 0.0f, 0.0f, {segLen, 1.0f, 1.0f}),
                    {0.86f, 0.78f, 0.64f}, MaterialType::WoodMetal, 0.68f, 0.22f, 0.0f, true));
                return instIdx;
            };
            // North & South fence walls (+ matching linked solid colliders leaving the 6m South keeper gateway open!)
            int nxSegs = std::max(2, int(std::round(ew / 6.0f)));
            float dxSeg = ew / float(nxSegs);
            for (int s = 0; s < nxSegs; ++s) {
                float fx = ecx - halfW + (float(s) + 0.5f) * dxSeg;
                uint32_t nInst = placeFenceSeg(fx, ecz - halfD, 0.0f, dxSeg);
                float fny = getGroundHeight(fx, ecz - halfD);
                int32_t nCol = addCollider(AABB{{fx - dxSeg * 0.5f, fny - 1.0f, ecz - halfD - 0.22f},
                                                {fx + dxSeg * 0.5f, fny + 2.4f, ecz - halfD + 0.22f}}, DistrictType::Zoo, false);
                instanceToCollider[nInst] = nCol;
                // Leave a clean 6m viewing/keeper gateway on the South side center
                if (std::abs(fx - ecx) > 3.5f) {
                    uint32_t sInst = placeFenceSeg(fx, ecz + halfD, 0.0f, dxSeg);
                    float fsy = getGroundHeight(fx, ecz + halfD);
                    int32_t sCol = addCollider(AABB{{fx - dxSeg * 0.5f, fsy - 1.0f, ecz + halfD - 0.22f},
                                                    {fx + dxSeg * 0.5f, fsy + 2.4f, ecz + halfD + 0.22f}}, DistrictType::Zoo, false);
                    instanceToCollider[sInst] = sCol;
                }
            }
            // West & East fence walls (+ linked solid colliders!)
            int nzSegs = std::max(2, int(std::round(ed / 6.0f)));
            float dzSeg = ed / float(nzSegs);
            for (int s = 0; s < nzSegs; ++s) {
                float fz = ecz - halfD + (float(s) + 0.5f) * dzSeg;
                uint32_t wInst = placeFenceSeg(ecx - halfW, fz, HALF_PI, dzSeg);
                uint32_t eInst = placeFenceSeg(ecx + halfW, fz, HALF_PI, dzSeg);
                float fwy = getGroundHeight(ecx - halfW, fz);
                float fey = getGroundHeight(ecx + halfW, fz);
                int32_t wCol = addCollider(AABB{{ecx - halfW - 0.22f, fwy - 1.0f, fz - dzSeg * 0.5f},
                                                {ecx - halfW + 0.22f, fwy + 2.4f, fz + dzSeg * 0.5f}}, DistrictType::Zoo, false);
                int32_t eCol = addCollider(AABB{{ecx + halfW - 0.22f, fey - 1.0f, fz - dzSeg * 0.5f},
                                                {ecx + halfW + 0.22f, fey + 2.4f, fz + dzSeg * 0.5f}}, DistrictType::Zoo, false);
                instanceToCollider[wInst] = wCol;
                instanceToCollider[eInst] = eCol;
            }
            // Spawn herd / pride of live animated animals inside this habitat!
            float roamR = std::min(halfW, halfD) - 3.8f;
            for (int a = 0; a < count; ++a) {
                float ang = (float(a) / float(std::max(1, count))) * TWO_PI + rng.range(-0.35f, 0.35f);
                float rad = rng.range(2.2f, std::max(3.0f, roamR * 0.80f));
                float ax = ecx + std::cos(ang) * rad;
                float az = ecz + std::sin(ang) * rad;
                m_animalSpawns.push_back(AnimalSpawn{
                    species,
                    {ax, getGroundHeight(ax, az), az},
                    {ecx, getGroundHeight(ecx, ecz), ecz},
                    roamR,
                    rng.range(minScale, maxScale),
                    rng.range(0.0f, TWO_PI)
                });
            }
        };

        // 6 Themed Zoo Habitats = 76 Live Articulated Animals!
        emitZooEnclosure(196.0f, -238.0f, 54.0f, 44.0f, AnimalSpecies::Elephant, 10, 0.92f, 1.20f);
        emitZooEnclosure(308.0f, -238.0f, 54.0f, 44.0f, AnimalSpecies::Giraffe,  12, 0.92f, 1.18f);
        emitZooEnclosure(196.0f, -180.0f, 54.0f, 36.0f, AnimalSpecies::Bear,     10, 0.90f, 1.16f);
        emitZooEnclosure(308.0f, -180.0f, 54.0f, 36.0f, AnimalSpecies::Penguin,  18, 0.88f, 1.18f);
        emitZooEnclosure(196.0f, -122.0f, 54.0f, 44.0f, AnimalSpecies::Zebra,    14, 0.90f, 1.12f);
        emitZooEnclosure(308.0f, -122.0f, 54.0f, 44.0f, AnimalSpecies::Lion,     12, 0.92f, 1.15f);

        // Zoo visitor crowds strolling along the promenades (72 spawn points)
        for (int p = 0; p < 36; ++p) {
            float px = zcx + rng.range(-5.2f, 5.2f);
            float pz = zcz + rng.range(-86.0f, 86.0f);
            m_pedSpawnPoints.push_back({px, getGroundHeight(px, pz) + 0.04f, pz});
        }
        for (int p = 0; p < 36; ++p) {
            float px = zcx + rng.range(-86.0f, 86.0f);
            float pz = zcz + rng.range(-5.2f, 5.2f);
            m_pedSpawnPoints.push_back({px, getGroundHeight(px, pz) + 0.04f, pz});
        }

        // --------------------------------------------------------------------
        // Secluded Back-Forest Dinosaur Sanctuary ("DINO ZOO") at (-24, -600)!
        //   3 Fenced Prehistoric Paddocks with 10 Live Ridable Dinosaurs:
        //   3 T-Rexes, 4 Triceratops & 3 Towering Brachiosauruses!
        // --------------------------------------------------------------------
        {
            const float dcx = -24.0f, dcz = -600.0f;
            const float dzy = getGroundHeight(dcx, dcz);
            m_dinoZooCenter = {dcx, dzy, dcz};

            // Central stone visitor promenade & cross-walkway
            m_staticInstances.push_back(makeStaticInst(
                MeshID::SidewalkBlock, Mat4::trs({dcx, dzy - 0.14f, dcz}, 0.0f, 0.0f, 0.0f, {10.0f, 0.24f, 76.0f}),
                {0.72f, 0.68f, 0.58f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, false));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::SidewalkBlock, Mat4::trs({dcx + 24.0f, dzy - 0.14f, dcz}, 0.0f, 0.0f, 0.0f, {48.0f, 0.24f, 8.0f}),
                {0.72f, 0.68f, 0.58f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, false));

            // Dramatic Jurassic Timber & Stone South Entrance Archway at (-24, -562) with twin glowing flame torches!
            const float dGateZ = -562.0f;
            const float dGateY = getGroundHeight(dcx, dGateZ);
            for (float sx : {-6.2f, 6.2f}) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::SidewalkBlock, Mat4::trs({dcx + sx, dGateY, dGateZ}, 0.0f, 0.0f, 0.0f, {1.8f, 7.6f, 1.8f}),
                    {0.44f, 0.34f, 0.22f}, MaterialType::WoodMetal, 0.78f, 0.06f, 0.0f, true));
                addCollider(AABB{{dcx + sx - 0.95f, dGateY - 1.0f, dGateZ - 0.95f},
                                 {dcx + sx + 0.95f, dGateY + 7.6f, dGateZ + 0.95f}}, DistrictType::PineForest, false);
                // Blazing Jurassic archway flame torches!
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs({dcx + sx, dGateY + 7.9f, dGateZ}, 0.0f, 0.0f, 0.0f, Vec3(3.6f)),
                    {1.00f, 0.54f, 0.12f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.0f, false));
                m_streetLamps.push_back(StreetLampInfo{{dcx + sx, dGateY + 7.9f, dGateZ}, 0.0f});
            }
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad, Mat4::trs({dcx, dGateY + 7.4f, dGateZ}, 0.0f, 0.0f, 0.0f, {15.6f, 1.6f, 1.1f}),
                {0.24f, 0.42f, 0.18f}, MaterialType::WoodMetal, 0.48f, 0.16f, 0.42f, true));

            // Prehistoric watering pond inside Brachiosaurus Grove (2, -622)
            const float pondY = getGroundHeight(2.0f, -622.0f);
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad, Mat4::trs({2.0f, pondY + 0.14f, -622.0f}, 0.0f, 0.0f, 0.0f, {15.0f, 0.12f, 9.0f}),
                {0.10f, 0.48f, 0.52f}, MaterialType::GlassFacade, 0.06f, 0.16f, 0.08f, false));

            // Prehistoric boulders & lush ferns/palms accenting the Dinosaur Sanctuary
            const std::array<Vec3, 5> dinoRocks = {{
                {-60.0f, 0.0f, -616.0f}, {-42.0f, 0.0f, -588.0f},
                { 14.0f, 0.0f, -584.0f}, {-10.0f, 0.0f, -622.0f}, {16.0f, 0.0f, -624.0f}
            }};
            for (const auto& dr : dinoRocks) {
                float ry = getGroundHeight(dr.x, dr.z);
                float rSc = rng.range(0.75f, 1.15f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CliffBoulder,
                    Mat4::trs({dr.x, ry - 0.18f * rSc, dr.z}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, {rSc * 1.15f, rSc * 0.92f, rSc}),
                    {1.0f, 1.0f, 1.0f}, MaterialType::Concrete, 0.90f, 0.02f, 0.0f, true));
                addCollider(AABB{{dr.x - rSc * 1.05f, ry - 1.0f, dr.z - rSc * 1.05f},
                                 {dr.x + rSc * 1.05f, ry + rSc * 1.45f, dr.z + rSc * 1.05f}}, DistrictType::PineForest, false);
            }
            for (const auto& pp : std::array<Vec2, 6>{{
                {-64.0f, -624.0f}, {-64.0f, -582.0f}, {18.0f, -628.0f},
                {18.0f, -574.0f}, {-32.0f, -566.0f}, {-16.0f, -566.0f}
            }}) {
                float py = getGroundHeight(pp.x, pp.y);
                float pSc = rng.range(1.05f, 1.32f);
                float pYaw = rng.range(0.0f, TWO_PI);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmTrunk, Mat4::trs({pp.x, py, pp.y}, pYaw, 0.0f, 0.0f, Vec3(pSc)),
                    {0.62f, 0.50f, 0.36f}, MaterialType::WoodMetal, 0.84f, 0.0f, 0.0f, true));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmFronds, Mat4::trs({pp.x, py, pp.y}, pYaw, 0.0f, 0.0f, Vec3(pSc)),
                    {0.34f, 0.62f, 0.24f}, MaterialType::Foliage, 0.72f, 0.0f, 0.0f, true));
            }

            // Emit the 3 Fenced Prehistoric Paddocks (100% linked destructible ZooFence colliders + 8m open gateways!)
            emitZooEnclosure(-50.0f, -604.0f, 34.0f, 52.0f, AnimalSpecies::DinoTRex,          3, 0.94f, 1.10f);
            emitZooEnclosure(  2.0f, -584.0f, 38.0f, 24.0f, AnimalSpecies::DinoTriceratops,   4, 0.94f, 1.12f);
            emitZooEnclosure(  2.0f, -618.0f, 38.0f, 28.0f, AnimalSpecies::DinoBrachiosaurus, 3, 0.92f, 1.06f);

            // Sanctuary visitors & benches along the viewing promenade
            for (float bz : {-574.0f, -592.0f, -610.0f, -626.0f}) {
                float by = getGroundHeight(dcx - 4.0f, bz);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::BenchProp, Mat4::trs({dcx - 4.0f, by, bz}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.58f, 0.42f, 0.26f}, MaterialType::WoodMetal, 0.72f, 0.12f, 0.0f, true));
            }
            for (int p = 0; p < 10; ++p) {
                float px = dcx + rng.range(-3.6f, 3.6f);
                float pz = dcz + rng.range(-32.0f, 32.0f);
                m_pedSpawnPoints.push_back({px, getGroundHeight(px, pz) + 0.04f, pz});
            }

            // Dino Containment Alert Kiosk right beside the Jurassic South Entrance Archway (-14.8, -561.5)!
            {
                const float kx = -14.8f;
                const float kz = -561.5f;
                const float ky = getGroundHeight(kx, kz);
                m_dinoBreakoutKiosk.valid    = true;
                m_dinoBreakoutKiosk.kioskPos = {kx, ky, kz};
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::RangerKiosk,
                    Mat4::trs({kx, ky, kz}, 0.0f, 0.0f, 0.0f, Vec3(1.08f)),
                    {0.96f, 0.62f, 0.22f}, MaterialType::WoodMetal, 0.42f, 0.22f, 0.0f, true));
                // Glowing amber-red emergency containment beacon mounted on roof of Dino Containment Kiosk
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs({kx, ky + 3.65f, kz}, 0.0f, 0.0f, 0.0f, Vec3(2.4f)),
                    {1.00f, 0.42f, 0.10f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.2f, false));
                addCollider(AABB{{kx - 1.65f, ky - 1.0f, kz - 1.45f},
                                 {kx + 1.65f, ky + 3.4f, kz + 1.45f}}, DistrictType::PineForest, false);

                // Curated Dinosaur Breakout stampede escape spots fanning from Forest -> Suburbs -> North City!
                const std::array<Vec2, 8> breakoutPts = {{
                    { -28.0f, -490.0f}, // Whispering Pines main trail south of Dino Zoo
                    {-148.0f, -460.0f}, // West Whispering Pines clearing
                    {  88.0f, -445.0f}, // East Forest Ridge road
                    {-210.0f, -315.0f}, // West Suburbs / Cemetery Boulevard
                    {  96.0f, -265.0f}, // Midtown North / Zoo approach road
                    { -72.0f, -210.0f}, // Central Park North overlook
                    { -15.0f, -365.0f}, // North Mountain Pass roadway
                    { 175.0f, -385.0f}  // Northeast Pine Trail
                }};
                m_dinoBreakoutKiosk.escapePoints.clear();
                for (const auto& bp : breakoutPts) {
                    const float by = std::max(GROUND_LEVEL, getGroundHeight(bp.x, bp.y));
                    m_dinoBreakoutKiosk.escapePoints.push_back({bp.x, by, bp.y});
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // Whispering Pines Forest Center + 38 Free-Roaming Forest Deer & Bears!
    // ------------------------------------------------------------------------
    m_forestCenter = {-440.0f, getGroundHeight(-440.0f, -440.0f), -440.0f};
    for (int w = 0; w < 38; ++w) {
        bool northWoods = (w < 24);
        float wx = northWoods ? rng.range(-480.0f, 480.0f) : rng.range(-580.0f, -385.0f);
        float wz = northWoods ? rng.range(-580.0f, -385.0f) : rng.range(-360.0f, 95.0f);
        if (evaluateSolidLandSignedDist(wx, wz) < 28.0f) continue;
        if (wx > -374.0f && wx < -262.0f && wz > -328.0f && wz < -232.0f) continue; // Keep Graveyard serene!
        AnimalSpecies sp = (w % 4 == 0) ? AnimalSpecies::Bear : AnimalSpecies::Deer;
        float wy = getGroundHeight(wx, wz);
        m_animalSpawns.push_back(AnimalSpawn{
            sp,
            {wx, wy, wz},
            {wx, wy, wz},
            28.0f,
            (sp == AnimalSpecies::Bear) ? rng.range(0.95f, 1.22f) : rng.range(0.92f, 1.14f),
            rng.range(0.0f, TWO_PI)
        });
    }

    // Spawn 6 Rideable Royal Bengal Tigers prowling Whispering Pines Forest!
    {
        const std::array<Vec2, 6> tigerLairs = {{
            {-168.0f, -392.0f}, // Near Whispering Pines forest trail West of Fire Dragon Cave
            { -62.0f, -424.0f}, // Pine Valley clearing East of Fire Dragon Cave
            {-255.0f, -456.0f}, // Deep Northwest Pine Ridge
            {  84.0f, -438.0f}, // Northeast Whispering Pines Grove
            {-442.0f, -340.0f}, // Western Timberlands Forest
            {-196.0f, -518.0f}  // Northern Summit Forest Trail
        }};
        for (size_t ti = 0; ti < tigerLairs.size(); ++ti) {
            const float tx = tigerLairs[ti].x;
            const float tz = tigerLairs[ti].y;
            if (evaluateSolidLandSignedDist(tx, tz) < 22.0f) continue;
            const float ty = getGroundHeight(tx, tz);
            m_animalSpawns.push_back(AnimalSpawn{
                AnimalSpecies::Tiger,
                {tx, ty, tz},
                {tx, ty, tz},
                32.0f,
                rng.range(1.02f, 1.16f),
                rng.range(0.0f, TWO_PI)
            });
        }
    }

    // ------------------------------------------------------------------------
    // Emit 4 Walk-In Enterable Guarded Buildings (Open Front Door + 5 Wall Colliders + Vault!)
    // ------------------------------------------------------------------------
    for (size_t ei = 0; ei < pendingEnterables.size(); ++ei) {
        const auto& eh = pendingEnterables[ei];
        Vec3 ePos{eh.cx, eh.padY, eh.cz};
        m_staticInstances.push_back(makeStaticInst(
            MeshID::EnterableHall,
            Mat4::trs(ePos, 0.0f, 0.0f, 0.0f, {eh.w, eh.h, eh.d}),
            eh.tint, MaterialType::MarbleStorefront, 0.34f, 0.14f, 0.35f, true
        ));
        // Foundation plinth slightly beneath floor so steep hills never expose undersides
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad,
            Mat4::trs({eh.cx, eh.padY + 0.04f, eh.cz}, 0.0f, 0.0f, 0.0f, {eh.w + 1.6f, 10.0f, eh.d + 1.6f}),
            {0.76f, 0.75f, 0.73f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, false
        ));
        // Glowing neon header sign above the wide front doorway (+Z face)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::GroundQuad,
            Mat4::trs({eh.cx, eh.padY + eh.h * 0.66f, eh.cz + eh.d * 0.5f + 0.25f}, 0.0f, 0.0f, 0.0f, {eh.w * 0.56f, 0.68f, 0.22f}),
            eh.neonColor, MaterialType::EmissiveNeon, 0.20f, 0.10f, 3.4f, false
        ));

        // Exact 6 Split Wall AABBs + Interior Counter & Columns matching buildEnterableHall() 1:1!
        float hw = eh.w * 0.5f;
        float hd = eh.d * 0.5f;
        float wallT = eh.w * 0.070f;     // Exact 0.070 normalized outer masonry wall thickness ([-0.50..-0.43])
        float doorHalfW = eh.w * 0.150f; // Exact 0.150 normalized open front doorway ([-0.15..+0.15])
        // 1. Left wall
        addCollider(AABB{{eh.cx - hw, eh.padY - 4.0f, eh.cz - hd}, {eh.cx - hw + wallT, eh.padY + eh.h, eh.cz + hd}}, DistrictType::Downtown, false);
        // 2. Right wall
        addCollider(AABB{{eh.cx + hw - wallT, eh.padY - 4.0f, eh.cz - hd}, {eh.cx + hw, eh.padY + eh.h, eh.cz + hd}}, DistrictType::Downtown, false);
        // 3. Back wall
        addCollider(AABB{{eh.cx - hw, eh.padY - 4.0f, eh.cz - hd}, {eh.cx + hw, eh.padY + eh.h, eh.cz - hd + wallT}}, DistrictType::Downtown, false);
        // 4. Front-left wall (left of doorway)
        addCollider(AABB{{eh.cx - hw, eh.padY - 4.0f, eh.cz + hd - wallT}, {eh.cx - doorHalfW, eh.padY + eh.h, eh.cz + hd}}, DistrictType::Downtown, false);
        // 5. Front-right wall (right of doorway)
        addCollider(AABB{{eh.cx + doorHalfW, eh.padY - 4.0f, eh.cz + hd - wallT}, {eh.cx + hw, eh.padY + eh.h, eh.cz + hd}}, DistrictType::Downtown, false);
        // 6. Front doorway lintel above y = 0.48*h
        addCollider(AABB{{eh.cx - doorHalfW, eh.padY + eh.h * 0.48f, eh.cz + hd - wallT}, {eh.cx + doorHalfW, eh.padY + eh.h, eh.cz + hd}}, DistrictType::Downtown, false);
        // 7. Interior Teller/Security Counter ([-0.31..+0.31], [-0.19..-0.10], y in [0..0.17])
        addCollider(AABB{{eh.cx - eh.w * 0.31f, eh.padY, eh.cz - eh.d * 0.19f}, {eh.cx + eh.w * 0.31f, eh.padY + eh.h * 0.17f, eh.cz - eh.d * 0.10f}}, DistrictType::Downtown, false);
        // 8. 4 Interior Marble Columns & 4 Exterior Front Portico Columns
        for (float ix : {-0.26f, 0.26f}) {
            for (float iz : {-0.02f, 0.24f}) {
                float r = eh.w * 0.028f;
                addCollider(AABB{{eh.cx + ix * eh.w - r, eh.padY, eh.cz + iz * eh.d - r},
                                 {eh.cx + ix * eh.w + r, eh.padY + eh.h * 0.90f, eh.cz + iz * eh.d + r}}, DistrictType::Downtown, false);
            }
        }
        for (float cxP : {-0.38f, -0.20f, 0.20f, 0.38f}) {
            float r = eh.w * 0.032f;
            addCollider(AABB{{eh.cx + cxP * eh.w - r, eh.padY, eh.cz + eh.d * 0.525f - r},
                             {eh.cx + cxP * eh.w + r, eh.padY + eh.h * 0.90f, eh.cz + eh.d * 0.525f + r}}, DistrictType::Downtown, false);
        }

        const float hallFloorTopY = eh.padY + 0.012f * eh.h;
        m_allBuildingInteriors.push_back(BuildingInteriorBox{
            {eh.cx, eh.padY, eh.cz}, eh.padY, hallFloorTopY, eh.padY + eh.h,
            hw, hd, std::sqrt(hw * hw + hd * hd) + 0.5f, 1.0f, 0.0f
        });

        EnterableBuildingInfo info;
        info.id             = static_cast<uint32_t>(ei + 1);
        info.name           = eh.name;
        info.center         = {eh.cx, hallFloorTopY, eh.cz};
        info.doorPos        = {eh.cx, hallFloorTopY, eh.cz + hd + 1.0f};
        info.vaultPos       = {eh.cx, hallFloorTopY, eh.cz - hd * 0.32f};
        info.interiorHalfW  = hw - wallT - 1.2f;
        info.interiorHalfD  = hd - wallT - 1.2f;
        info.floorY         = hallFloorTopY;
        info.guardCount     = eh.guardCount;
        m_enterableBuildings.push_back(info);

        // Register interior vault as a high-payout robbable target ([E] once you walk inside past the guards!)
        StoreLocation vaultLoc;
        vaultLoc.id               = static_cast<uint32_t>(m_stores.size() + 1);
        vaultLoc.name             = std::string(eh.name) + " (INTERIOR VAULT)";
        vaultLoc.type             = StoreType::Bank;
        vaultLoc.buildingPos      = ePos;
        vaultLoc.entrancePos      = info.vaultPos;
        vaultLoc.alarmPos         = {eh.cx, eh.padY + eh.h * 0.72f, eh.cz + hd + 0.35f};
        vaultLoc.facingYaw        = 0.0f;
        vaultLoc.maxLoot          = 40000;
        vaultLoc.wantedStarsOnRob = 4;
        m_stores.push_back(vaultLoc);

        // Register Grand Automatic Bi-Parting Glass Sliding Doors at the Vault Hall front entrance!
        AutomaticDoorInfo hallDoor{};
        hallDoor.center          = {eh.cx, hallFloorTopY, eh.cz + hd - wallT * 0.5f};
        hallDoor.yaw             = 0.0f;
        hallDoor.halfWidth       = doorHalfW;
        hallDoor.height          = std::max(2.6f, eh.h * 0.48f - (hallFloorTopY - eh.padY));
        hallDoor.thickness       = 0.13f;
        hallDoor.sensorOffsetZ   = wallT * 0.5f + 0.05f;
        hallDoor.frameColor      = {0.88f, 0.74f, 0.34f}; // Brushed bank gold-bronze frame
        hallDoor.destructibleIdx = -1;
        hallDoor.style           = 1;
        m_automaticDoors.push_back(hallDoor);
    }

    for (const auto& b : pendingBuildings) {
        Vec3 bPos{b.cx, b.padY, b.cz};
        uint32_t bInstIdx = static_cast<uint32_t>(m_staticInstances.size());
        m_staticInstances.push_back(makeStaticInst(
            b.mesh,
            Mat4::trs(bPos, b.yaw, 0.0f, 0.0f, {b.w, b.h, b.d}),
            b.tint, b.mat, b.rough, b.metal, b.emissive, true
        ));

        int32_t plinthIdx = -1;
        if (b.addPlinth) {
            plinthIdx = static_cast<int32_t>(m_staticInstances.size());
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + 0.03f, b.cz}, b.yaw, 0.0f, 0.0f, {b.w + 1.4f, 10.0f, b.d + 1.4f}),
                {0.78f, 0.77f, 0.75f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, false
            ));
        }

        int32_t firstCol = -1;
        int32_t colCount = 0;
        addWalkInBuildingColliders(b.cx, b.cz, b.padY, b.w, b.h, b.d, b.yaw, b.dist, b.mesh, firstCol, colCount);

        if (b.mesh == MeshID::VillaBuilding) {
            // VillaBuilding visual interior sits at local z in [-0.42..+0.28] (center local z = -0.07*d, front wall +0.30*d!)
            const float localCenterZ = -0.07f * b.d;
            const float doorLocalZ   =  0.30f * b.d + 1.4f;
            const float villaFloorY  = b.padY + 0.0028f * b.h;
            HouseInfo hi;
            hi.center  = {b.cx + std::sin(b.yaw) * localCenterZ, villaFloorY, b.cz + std::cos(b.yaw) * localCenterZ};
            hi.doorPos = {b.cx + std::sin(b.yaw) * doorLocalZ, b.padY, b.cz + std::cos(b.yaw) * doorLocalZ};
            hi.floorY  = villaFloorY;
            hi.halfW   = b.w * 0.39f;
            hi.halfD   = b.d * 0.32f;
            hi.yaw     = b.yaw;
            m_houses.push_back(hi);
        }

        DestructibleBuilding db;
        db.staticInstanceIdx = bInstIdx;
        db.plinthInstanceIdx = plinthIdx;
        db.colliderIdx       = firstCol;
        db.colliderCount     = colCount;
        db.center            = bPos;
        db.scale             = {b.w, b.h, b.d};
        db.yaw               = b.yaw;
        db.mesh              = b.mesh;
        db.baseTint          = m_staticInstances[bInstIdx].albedoTint;
        db.material          = b.mat;
        if (b.mesh == MeshID::HotelCasino) {
            db.maxHealth  = 1100.0f;
            db.pointValue = 10000;
            m_hotelCasino.destructibleIdx = static_cast<int32_t>(m_destructibleBuildings.size());
        } else if (b.mesh == MeshID::SchoolBuilding) {
            db.maxHealth  = 950.0f;
            db.pointValue = 7000;
            m_school.destructibleIdx = static_cast<int32_t>(m_destructibleBuildings.size());
        } else if (b.mesh == MeshID::Hospital) {
            db.maxHealth  = 950.0f;
            db.pointValue = 8000;
            m_hospital.destructibleIdx = static_cast<int32_t>(m_destructibleBuildings.size());
        } else if (b.mesh == MeshID::PoliceStation) {
            db.maxHealth  = 900.0f;
            db.pointValue = 8000;
            m_policeStation.destructibleIdx = static_cast<int32_t>(m_destructibleBuildings.size());
        } else if (b.mesh == MeshID::SkyscraperTower || b.mesh == MeshID::SkyscraperGlass) {
            db.maxHealth  = 360.0f;
            db.pointValue = 5000;
        } else if (b.mesh == MeshID::GraveMausoleum) {
            db.maxHealth  = 280.0f;
            db.pointValue = 1500;
        } else if (b.mesh == MeshID::MidriseBuilding || b.mesh == MeshID::WarehouseBuilding) {
            db.maxHealth  = 240.0f;
            db.pointValue = 2000;
        } else {
            db.maxHealth  = 160.0f;
            db.pointValue = 1000;
        }
        db.health = db.maxHealth;
        const int32_t thisDestructibleIdx = static_cast<int32_t>(m_destructibleBuildings.size());
        m_destructibleBuildings.push_back(db);

        // Register Automatic Bi-Parting Sliding Glass Doors for ALL Stores, Banks, Towers, Midrises, Warehouses, Landmarks & Homes!
        {
            bool hasAutoDoor = false;
            float extMaxZ = 0.0f, inMaxZ = 0.0f, doorHW = 0.16f, floorTopNorm = 0.0028f, doorTopNorm = 0.32f;
            Vec3 frameCol{0.82f, 0.85f, 0.88f};
            uint8_t doorStyle = 0;

            auto fillGroundDoor = [&](float ez, float gz, float gx0, float gx1, float gz0, float ceilY, float dhw) {
                const float wt = std::min(0.022f, std::min(gx1 - gx0, gz - gz0) * 0.045f);
                const float lintelH = std::min(0.016f, ceilY * 0.12f);
                extMaxZ      = ez;
                inMaxZ       = gz - wt;
                doorHW       = dhw;
                floorTopNorm = std::min(0.0028f, ceilY * 0.020f);
                doorTopNorm  = ceilY - lintelH;
            };

            switch (b.mesh) {
                case MeshID::BankBuilding:
                    fillGroundDoor(0.26f, 0.24f, -0.440f, 0.440f, -0.430f, 0.340f, 0.16f);
                    frameCol = {0.88f, 0.74f, 0.34f}; // Classic bank bronze-gold
                    doorStyle = 1;
                    hasAutoDoor = true;
                    break;
                case MeshID::JewelryStore:
                    fillGroundDoor(0.42f, 0.40f, -0.460f, 0.460f, -0.440f, 0.340f, 0.16f);
                    frameCol = {0.93f, 0.86f, 0.66f}; // Champagne gold luxury boutique
                    doorStyle = 0;
                    hasAutoDoor = true;
                    break;
                case MeshID::CornerStore:
                    fillGroundDoor(0.44f, 0.42f, -0.460f, 0.460f, -0.440f, 0.340f, 0.16f);
                    frameCol = {0.82f, 0.86f, 0.90f}; // Brushed commercial aluminum
                    doorStyle = 0;
                    hasAutoDoor = true;
                    break;
                case MeshID::HotelCasino:
                    extMaxZ = 0.48f; inMaxZ = 0.456f; doorHW = 0.17f;
                    floorTopNorm = 0.0025f; doorTopNorm = 0.111f;
                    frameCol = {0.96f, 0.80f, 0.32f}; // Opulent Art-Deco Hotel gold
                    doorStyle = 2;
                    hasAutoDoor = true;
                    break;
                case MeshID::Hospital:
                    fillGroundDoor(0.36f, 0.34f, -0.460f, 0.460f, -0.440f, 0.300f, 0.16f);
                    frameCol = {0.68f, 0.88f, 0.92f}; // Clinical ER teal-chrome
                    doorStyle = 3;
                    hasAutoDoor = true;
                    break;
                case MeshID::PoliceStation:
                    fillGroundDoor(0.42f, 0.40f, -0.460f, 0.460f, -0.440f, 0.300f, 0.15f);
                    frameCol = {0.42f, 0.48f, 0.56f}; // Dark brushed precinct steel
                    doorStyle = 4;
                    hasAutoDoor = true;
                    break;
                case MeshID::SchoolBuilding:
                    extMaxZ = 0.48f; inMaxZ = 0.454f; doorHW = 0.16f;
                    floorTopNorm = 0.0075f; doorTopNorm = 0.388f;
                    frameCol = {0.78f, 0.82f, 0.86f}; // Architectural aluminum
                    doorStyle = 4;
                    hasAutoDoor = true;
                    break;
                case MeshID::SkyscraperTower:
                    fillGroundDoor(0.50f, 0.478f, -0.478f, 0.478f, -0.478f, 0.085f, 0.15f);
                    frameCol = {0.74f, 0.78f, 0.84f}; // Brushed stainless corporate lobby
                    doorStyle = 1;
                    hasAutoDoor = true;
                    break;
                case MeshID::SkyscraperGlass:
                    extMaxZ = 0.486f; inMaxZ = 0.448f; doorHW = 0.15f;
                    floorTopNorm = 0.0017f; doorTopNorm = 0.0755f;
                    frameCol = {0.38f, 0.46f, 0.56f}; // Dark anodized titanium curtain-wall
                    doorStyle = 2;
                    hasAutoDoor = true;
                    break;
                case MeshID::MidriseBuilding:
                    fillGroundDoor(0.49f, 0.468f, -0.468f, 0.468f, -0.468f, 0.160f, 0.15f);
                    frameCol = {0.68f, 0.62f, 0.54f}; // Warm anodized bronze commercial storefront
                    doorStyle = 0;
                    hasAutoDoor = true;
                    break;
                case MeshID::WarehouseBuilding:
                    fillGroundDoor(0.46f, 0.440f, -0.460f, 0.460f, -0.440f, 0.420f, 0.24f);
                    frameCol = {0.36f, 0.41f, 0.48f}; // Heavy industrial steel sliding bay doors
                    doorStyle = 5;
                    hasAutoDoor = true;
                    break;
                case MeshID::VillaBuilding:
                    fillGroundDoor(0.30f, 0.280f, -0.420f, 0.420f, -0.420f, 0.380f, 0.17f);
                    frameCol = {0.42f, 0.33f, 0.24f}; // Warm dark-bronze residential glass sliders
                    doorStyle = 6;
                    hasAutoDoor = true;
                    break;
                default:
                    break;
            }

            if (hasAutoDoor) {
                const float localDoorZ = 0.5f * (inMaxZ + extMaxZ) * b.d;
                const float c = std::cos(b.yaw);
                const float s = std::sin(b.yaw);
                const float doorFloorY = b.padY + floorTopNorm * b.h;
                const float doorTopY   = b.padY + doorTopNorm * b.h;

                AutomaticDoorInfo ad{};
                ad.center          = {b.cx + s * localDoorZ, doorFloorY, b.cz + c * localDoorZ};
                ad.yaw             = b.yaw;
                ad.halfWidth       = doorHW * b.w;
                ad.height          = std::max(2.3f, doorTopY - doorFloorY);
                ad.thickness       = (doorStyle == 5) ? 0.15f : 0.11f;
                ad.sensorOffsetZ   = (extMaxZ * b.d - localDoorZ) + 0.05f;
                ad.frameColor      = frameCol;
                ad.destructibleIdx = thisDestructibleIdx;
                ad.style           = doorStyle;
                m_automaticDoors.push_back(ad);
            }
        }

        // Helper: attach all lighted neon signs, beacons, lamps & interior props to this DestructibleBuilding
        // so destroying the building cleanly collapses & extinguishes every sign (zero floating lighted signs!)
        auto pushAttachedInst = [&](const RenderInstance& inst) {
            uint32_t idx = static_cast<uint32_t>(m_staticInstances.size());
            m_staticInstances.push_back(inst);
            m_destructibleBuildings.back().attachedInstanceIndices.push_back(idx);
        };

        if (b.mesh == MeshID::Hospital) {
            // Bright glowing red neon '+' cross bars on the front Hospital facade
            const float crossCenterY = b.padY + b.h * 0.74f;
            const float frontZ = b.cz + b.d * 0.5f + 0.25f;
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, crossCenterY + 2.30f, frontZ}, 0.0f, 0.0f, 0.0f, {1.15f, 4.60f, 0.24f}),
                {1.00f, 0.14f, 0.16f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.6f, false
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, crossCenterY + 0.575f, frontZ}, 0.0f, 0.0f, 0.0f, {4.60f, 1.15f, 0.24f}),
                {1.00f, 0.14f, 0.16f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.6f, false
            ));
            // Glowing red EMERGENCY / ER header bar above ambulance portico
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + 5.75f, b.cz + b.d * 0.5f + 0.22f}, 0.0f, 0.0f, 0.0f, {11.0f, 0.62f, 0.22f}),
                {1.00f, 0.18f, 0.20f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.2f, false
            ));
            // Twin glowing red ER entrance beacon lamps flanking the front entrance
            for (float sx : {-1.0f, 1.0f}) {
                Vec3 lampPos{b.cx + sx * 6.8f, b.padY + 2.85f, b.cz + b.d * 0.5f + 1.85f};
                pushAttachedInst(makeStaticInst(
                    MeshID::CoasterPillar,
                    Mat4::trs({lampPos.x, b.padY, lampPos.z}, 0.0f, 0.0f, 0.0f, {0.36f, 2.75f, 0.36f}),
                    {0.84f, 0.86f, 0.90f}, MaterialType::WoodMetal, 0.36f, 0.68f, 0.0f, true
                ));
                pushAttachedInst(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs(lampPos, 0.0f, 0.0f, 0.0f, {2.8f, 2.8f, 2.8f}),
                    {1.00f, 0.20f, 0.22f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.8f, false
                ));
                addCollider(AABB{{lampPos.x - 0.28f, b.padY, lampPos.z - 0.28f},
                                 {lampPos.x + 0.28f, b.padY + 3.1f, lampPos.z + 0.28f}}, b.dist, false);
                ++m_destructibleBuildings.back().colliderCount;
            }
            // Hospital plaza visitor spawns
            m_pedSpawnPoints.push_back({b.cx - 8.5f, b.padY, b.cz + b.d * 0.5f + 3.2f});
            m_pedSpawnPoints.push_back({b.cx + 8.5f, b.padY, b.cz + b.d * 0.5f + 3.2f});
        }

        if (b.mesh == MeshID::HotelCasino) {
            // Luxury gold & magenta neon marquee sign bars across the front canopy & skyline crown
            const float canopyFrontZ = b.cz + b.d * 0.5f + 1.25f;
            const float facadeFrontZ = b.cz + b.d * 0.5f + 0.26f;
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + 7.20f, canopyFrontZ}, 0.0f, 0.0f, 0.0f, {16.5f, 0.65f, 0.24f}),
                {1.00f, 0.82f, 0.24f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.6f, false
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + 7.95f, canopyFrontZ}, 0.0f, 0.0f, 0.0f, {14.0f, 0.42f, 0.22f}),
                {1.00f, 0.18f, 0.72f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.8f, false
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + b.h * 0.88f, facadeFrontZ}, 0.0f, 0.0f, 0.0f, {18.0f, 1.05f, 0.26f}),
                {1.00f, 0.84f, 0.28f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.6f, false
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + b.h * 0.845f, facadeFrontZ}, 0.0f, 0.0f, 0.0f, {15.0f, 0.48f, 0.24f}),
                {1.00f, 0.20f, 0.76f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.4f, false
            ));

            // Twin glowing golden entrance globe pillars flanking the grand red-carpet entry
            for (float sx : {-1.0f, 1.0f}) {
                Vec3 lampPos{b.cx + sx * 7.8f, b.padY + 3.15f, b.cz + b.d * 0.5f + 2.4f};
                pushAttachedInst(makeStaticInst(
                    MeshID::CoasterPillar,
                    Mat4::trs({lampPos.x, b.padY, lampPos.z}, 0.0f, 0.0f, 0.0f, {0.42f, 3.05f, 0.42f}),
                    {0.92f, 0.76f, 0.34f}, MaterialType::WoodMetal, 0.28f, 0.78f, 0.0f, true
                ));
                pushAttachedInst(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs(lampPos, 0.0f, 0.0f, 0.0f, {3.0f, 3.0f, 3.0f}),
                    {1.00f, 0.84f, 0.28f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.8f, false
                ));
                m_streetLamps.push_back(StreetLampInfo{{lampPos.x, lampPos.y + 0.6f, lampPos.z}, 0.0f});
                addCollider(AABB{{lampPos.x - 0.32f, b.padY, lampPos.z - 0.32f},
                                 {lampPos.x + 0.32f, b.padY + 3.5f, lampPos.z + 0.32f}}, b.dist, false);
                ++m_destructibleBuildings.back().colliderCount;
            }

            // Inside Walk-In Casino Floor (flush at b.padY + 0.12f matching HotelCasino fy = 0.0025*48m!):
            //   1) Row of 5 glowing Slot Machines along the West wing (facing East +X)
            for (int s = 0; s < 5; ++s) {
                float sz = b.cz - 4.0f + float(s) * 2.0f;
                pushAttachedInst(makeStaticInst(
                    MeshID::SlotMachine,
                    Mat4::trs({b.cx - 13.5f, b.padY + 0.12f, sz}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.98f, 0.84f, 0.42f}, MaterialType::WoodMetal, 0.28f, 0.45f, 0.85f, true
                ));
                addCollider(AABB{{b.cx - 13.92f, b.padY + 0.12f, sz - 0.48f},
                                 {b.cx - 13.08f, b.padY + 2.08f, sz + 0.48f}}, b.dist, false);
                ++m_destructibleBuildings.back().colliderCount;
            }
            //   2) Blackjack Casino Table at center of walk-in casino floor (facing South +Z, emerald felt)
            pushAttachedInst(makeStaticInst(
                MeshID::CasinoTable,
                Mat4::trs({m_hotelCasino.blackjackPos.x, b.padY + 0.12f, m_hotelCasino.blackjackPos.z}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                {0.14f, 0.72f, 0.34f}, MaterialType::WoodMetal, 0.48f, 0.14f, 0.12f, true
            ));
            addCollider(AABB{{m_hotelCasino.blackjackPos.x - 1.28f, b.padY + 0.12f, m_hotelCasino.blackjackPos.z - 0.60f},
                             {m_hotelCasino.blackjackPos.x + 1.28f, b.padY + 1.08f, m_hotelCasino.blackjackPos.z + 0.62f}}, b.dist, false);
            ++m_destructibleBuildings.back().colliderCount;
            //   3) Roulette Casino Table in East wing of walk-in casino floor (facing West -X, crimson/gold felt)
            pushAttachedInst(makeStaticInst(
                MeshID::CasinoTable,
                Mat4::trs({m_hotelCasino.roulettePos.x, b.padY + 0.12f, m_hotelCasino.roulettePos.z}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                {0.82f, 0.18f, 0.24f}, MaterialType::WoodMetal, 0.48f, 0.14f, 0.12f, true
            ));
            addCollider(AABB{{m_hotelCasino.roulettePos.x - 0.62f, b.padY + 0.12f, m_hotelCasino.roulettePos.z - 1.28f},
                             {m_hotelCasino.roulettePos.x + 0.60f, b.padY + 1.08f, m_hotelCasino.roulettePos.z + 1.28f}}, b.dist, false);
            ++m_destructibleBuildings.back().colliderCount;

            // Hotel & Casino red-carpet plaza guest spawns
            m_pedSpawnPoints.push_back({b.cx - 8.5f, b.padY, b.cz + b.d * 0.5f + 4.2f});
            m_pedSpawnPoints.push_back({b.cx + 8.5f, b.padY, b.cz + b.d * 0.5f + 4.2f});
        }

        if (b.mesh == MeshID::SchoolBuilding) {
            // Bright School-Bus Yellow illuminated facade banner + courtyard flagpole & playground swing-set frame!
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + 7.65f, b.cz + b.d * 0.5f + 1.55f}, 0.0f, 0.0f, 0.0f, {14.5f, 0.58f, 0.22f}),
                {1.00f, 0.84f, 0.12f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 3.8f, false
            ));
            // Outdoor Playground Swing-Set Frame in the sunny west schoolyard!
            const float pgX = b.cx - 11.5f;
            const float pgZ = b.cz + b.d * 0.5f + 5.8f;
            pushAttachedInst(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({pgX - 2.6f, b.padY, pgZ}, 0.0f, 0.0f, 0.0f, {0.22f, 3.2f, 0.22f}),
                {0.96f, 0.22f, 0.18f}, MaterialType::WoodMetal, 0.35f, 0.45f, 0.0f, true
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({pgX + 2.6f, b.padY, pgZ}, 0.0f, 0.0f, 0.0f, {0.22f, 3.2f, 0.22f}),
                {0.96f, 0.22f, 0.18f}, MaterialType::WoodMetal, 0.35f, 0.45f, 0.0f, true
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({pgX, b.padY + 3.18f, pgZ}, 0.0f, 0.0f, 0.0f, {5.5f, 0.20f, 0.22f}),
                {1.00f, 0.80f, 0.14f}, MaterialType::WoodMetal, 0.35f, 0.45f, 0.0f, true
            ));
            addCollider(AABB{{pgX - 2.75f, b.padY, pgZ - 0.20f}, {pgX - 2.45f, b.padY + 3.25f, pgZ + 0.20f}}, b.dist, false);
            addCollider(AABB{{pgX + 2.45f, b.padY, pgZ - 0.20f}, {pgX + 2.75f, b.padY + 3.25f, pgZ + 0.20f}}, b.dist, false);
            // Schoolyard Flagpole on the east courtyard lawn
            pushAttachedInst(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({b.cx + 12.0f, b.padY, b.cz + b.d * 0.5f + 5.5f}, 0.0f, 0.0f, 0.0f, {0.16f, 7.2f, 0.16f}),
                {0.88f, 0.90f, 0.94f}, MaterialType::ChromeMetal, 0.25f, 0.85f, 0.0f, true
            ));
            pushAttachedInst(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({b.cx + 12.0f, b.padY + 7.25f, b.cz + b.d * 0.5f + 5.5f}, 0.0f, 0.0f, 0.0f, Vec3(1.5f)),
                {1.00f, 0.86f, 0.24f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 3.2f, false
            ));
            addCollider(AABB{{b.cx + 11.82f, b.padY, b.cz + b.d * 0.5f + 5.32f},
                             {b.cx + 12.18f, b.padY + 7.25f, b.cz + b.d * 0.5f + 5.68f}}, b.dist, false);
            m_destructibleBuildings.back().colliderCount += 3;
        }

        if (b.mesh == MeshID::PoliceStation) {
            // Iconic twin glowing cobalt-blue Police Precinct globe lamps flanking the grand entrance stairs!
            for (float sx : {-1.0f, 1.0f}) {
                Vec3 lampPos{b.cx + sx * 6.8f, b.padY + 2.85f, b.cz + b.d * 0.5f + 1.85f};
                pushAttachedInst(makeStaticInst(
                    MeshID::CoasterPillar,
                    Mat4::trs({lampPos.x, b.padY, lampPos.z}, 0.0f, 0.0f, 0.0f, {0.36f, 2.75f, 0.36f}),
                    {0.16f, 0.20f, 0.26f}, MaterialType::WoodMetal, 0.38f, 0.72f, 0.0f, true
                ));
                pushAttachedInst(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs(lampPos, 0.0f, 0.0f, 0.0f, {2.8f, 2.8f, 2.8f}),
                    {0.18f, 0.58f, 1.00f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.8f, false
                ));
                addCollider(AABB{{lampPos.x - 0.28f, b.padY, lampPos.z - 0.28f},
                                 {lampPos.x + 0.28f, b.padY + 3.1f, lampPos.z + 0.28f}}, b.dist, false);
                ++m_destructibleBuildings.back().colliderCount;
            }
            // Bright illuminated blue POLICE HQ sign bar above front portico + 4 rooftop helipad corner beacons!
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + b.h * 0.88f, b.cz + b.d * 0.5f - 0.85f}, 0.0f, 0.0f, 0.0f, {14.5f, 0.75f, 0.22f}),
                {0.20f, 0.62f, 1.00f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.2f, false
            ));
            for (float sx : {-1.0f, 1.0f}) {
                for (float sz : {-1.0f, 1.0f}) {
                    pushAttachedInst(makeStaticInst(
                        MeshID::TrafficSignalBulb,
                        Mat4::trs({b.cx + sx * 12.2f, b.padY + b.h + 0.18f, b.cz + sz * 8.6f}, 0.0f, 0.0f, 0.0f, {1.4f, 1.4f, 1.4f}),
                        {0.25f, 0.78f, 1.00f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 3.6f, false
                    ));
                }
            }
        }

        if (b.storeBp) {
            const StoreBlueprint* bp = b.storeBp;
            Vec3 fwd{std::sin(bp->facingYaw), 0.0f, std::cos(bp->facingYaw)};
            Vec3 right{std::cos(bp->facingYaw), 0.0f, -std::sin(bp->facingYaw)};

            float signOut = (bp->type == StoreType::JewelryStore) ? (bp->depth * 0.5f + 0.36f)
                                                                  : (bp->depth * 0.5f + 0.24f);
            float signY = (bp->type == StoreType::Bank) ? (bp->height * 0.80f) : (bp->height * 0.72f);
            Vec3 signPos = bPos + fwd * signOut + Vec3(0.0f, signY, 0.0f);
            pushAttachedInst(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs(signPos, bp->facingYaw, 0.0f, 0.0f, {bp->width * 0.70f, 0.52f, 0.18f}),
                bp->neonColor, MaterialType::EmissiveNeon, 0.20f, 0.10f, 3.2f, false
            ));

            StoreLocation loc;
            loc.id               = static_cast<uint32_t>(m_stores.size() + 1);
            loc.name             = bp->name;
            loc.type             = bp->type;
            loc.buildingPos      = bPos;
            loc.entrancePos      = bPos + fwd * (bp->depth * 0.5f + 2.85f);
            loc.entrancePos.y    = getGroundHeight(loc.entrancePos.x, loc.entrancePos.z);
            loc.alarmPos         = bPos + fwd * (bp->depth * 0.5f + 0.42f) + Vec3(0.0f, bp->height * 0.78f, 0.0f);
            loc.facingYaw        = bp->facingYaw;
            loc.maxLoot          = bp->maxLoot;
            loc.wantedStarsOnRob = bp->wantedStars;
            m_stores.push_back(loc);

            Vec3 pA = loc.entrancePos + right * 2.5f;
            Vec3 pB = loc.entrancePos - right * 2.5f;
            pA.y = getGroundHeight(pA.x, pA.z);
            pB.y = getGroundHeight(pB.x, pB.z);
            m_pedSpawnPoints.push_back(pA);
            m_pedSpawnPoints.push_back(pB);
        }
    }

    for (const auto& cs : pendingCrates) {
        float cw = 3.2f, ch = 2.9f, cl = 8.4f;
        for (int st = 0; st < cs.stackH; ++st) {
            uint32_t crateInstIdx = static_cast<uint32_t>(m_staticInstances.size());
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CrateProp,
                Mat4::trs({cs.px, cs.padY + float(st) * ch, cs.pz}, HALF_PI, 0.0f, 0.0f, {cw, ch, cl}),
                cs.colors[size_t(st)], MaterialType::WoodMetal, 0.56f, 0.55f, 0.0f, true
            ));
            int32_t crateColIdx = static_cast<int32_t>(m_colliders.size());
            float minY = (st == 0) ? (cs.padY - 1.0f) : (cs.padY + float(st) * ch);
            float maxY = cs.padY + float(st + 1) * 2.95f;
            addCollider(AABB{{cs.px - 4.3f, minY, cs.pz - 1.7f},
                             {cs.px + 4.3f, maxY, cs.pz + 1.7f}}, cs.dist, false);
            instanceToCollider[crateInstIdx] = crateColIdx;
        }
    }

    for (const auto& pk : pendingParks) {
        m_pedSpawnPoints.push_back({pk.cx - 5.0f, pk.padY, pk.cz});
        m_pedSpawnPoints.push_back({pk.cx + 5.0f, pk.padY, pk.cz});
    }

    for (const auto& pr : pendingProps) {
        float gy = getGroundHeight(pr.x, pr.z);
        if (gy < 0.35f) continue;
        // Final safety net: NEVER emit trees, pines, bushes, or boulders on paved road asphalt or forest dirt trails!
        if ((sampleFeatureMask(pr.x, pr.z) & (2u | 8u)) != 0u) continue;
        if (pr.kind == PendingProp::Kind::Tree || pr.kind == PendingProp::Kind::Willow ||
            pr.kind == PendingProp::Kind::Birch || pr.kind == PendingProp::Kind::Cypress ||
            pr.kind == PendingProp::Kind::Blossom) {
            Mat4 m = Mat4::trs({pr.x, gy - 0.10f, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(pr.scale));
            MeshID trunkM = MeshID::TreeTrunk, canM = MeshID::TreeCanopy;
            Vec3 trunkTint{0.92f, 0.84f, 0.76f};
            Vec3 canTint{0.88f * pr.gVar, 1.00f * pr.gVar, 0.86f * pr.gVar};
            float colR = 0.36f * pr.scale;
            float trunkH = 3.8f * pr.scale;
            float branchR = 1.65f * pr.scale;

            if (pr.kind == PendingProp::Kind::Willow) {
                trunkM = MeshID::WillowTrunk; canM = MeshID::WillowCanopy;
                trunkTint = {0.86f, 0.82f, 0.76f};
                canTint = {0.82f * pr.gVar, 1.00f * pr.gVar, 0.74f * pr.gVar};
                colR = 0.48f * pr.scale; trunkH = 4.6f * pr.scale; branchR = 2.25f * pr.scale;
            } else if (pr.kind == PendingProp::Kind::Birch) {
                trunkM = MeshID::BirchTrunk; canM = MeshID::BirchCanopy;
                trunkTint = {0.98f, 0.97f, 0.94f};
                // Mix sunlit golden-birch & lush spring-lime birch crowns!
                canTint = (pr.colorVariant & 1u)
                              ? Vec3{1.05f * pr.gVar, 0.94f * pr.gVar, 0.56f * pr.gVar}
                              : Vec3{0.78f * pr.gVar, 0.98f * pr.gVar, 0.58f * pr.gVar};
                colR = 0.28f * pr.scale; trunkH = 5.4f * pr.scale; branchR = 1.45f * pr.scale;
            } else if (pr.kind == PendingProp::Kind::Cypress) {
                trunkM = MeshID::CypressTrunk; canM = MeshID::CypressCanopy;
                trunkTint = {0.84f, 0.78f, 0.70f};
                canTint = {0.72f * pr.gVar, 0.96f * pr.gVar, 0.76f * pr.gVar};
                colR = 0.28f * pr.scale; trunkH = 4.2f * pr.scale; branchR = 0.85f * pr.scale;
            } else if (pr.kind == PendingProp::Kind::Blossom) {
                trunkM = MeshID::BlossomTrunk; canM = MeshID::BlossomCanopy;
                trunkTint = {0.84f, 0.74f, 0.70f};
                // 4 vibrant ornamental species tints: Sakura Pink, Royal Jacaranda Lilac, Autumn Crimson Maple, Golden Amber!
                static constexpr std::array<Vec3, 4> kBlossomPal = {{
                    {1.00f, 0.68f, 0.80f}, // Sakura Cherry Blossom Pink
                    {0.68f, 0.52f, 0.98f}, // Flowering Jacaranda Purple
                    {0.96f, 0.34f, 0.20f}, // Crimson Autumn Maple
                    {0.98f, 0.68f, 0.22f}  // Golden Autumn Maple
                }};
                canTint = kBlossomPal[pr.colorVariant % 4u] * pr.gVar;
                colR = 0.38f * pr.scale; trunkH = 3.6f * pr.scale; branchR = 1.85f * pr.scale;
            }

            uint32_t trunkInstIdx = static_cast<uint32_t>(m_staticInstances.size());
            m_staticInstances.push_back(makeStaticInst(trunkM, m, trunkTint, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(canM,   m, canTint,   MaterialType::Foliage,   0.76f, 0.0f, 0.0f, true));
            int32_t treeColIdx = static_cast<int32_t>(m_colliders.size());
            addCollider(AABB{{pr.x - colR, gy - 1.0f, pr.z - colR},
                             {pr.x + colR, gy + trunkH, pr.z + colR}},
                        getDistrict(pr.x, pr.z), false);
            instanceToCollider[trunkInstIdx] = treeColIdx;

            // Populate Tree Squirrels & Hanging Bee Hives on suitable park, forest, zoo & hillside trees!
            DistrictType td = getDistrict(pr.x, pr.z);
            if (pr.kind != PendingProp::Kind::Cypress &&
                (td == DistrictType::CentralPark || td == DistrictType::PineForest ||
                 td == DistrictType::ResidentialHills || td == DistrictType::Zoo || td == DistrictType::Midtown)) {
                if (m_squirrelSpawns.size() < 78 && rng.next01() < (td == DistrictType::CentralPark ? 0.32f : 0.14f)) {
                    m_squirrelSpawns.push_back(SquirrelSpawn{{pr.x, gy, pr.z}, colR * 0.92f, trunkH * 0.85f, branchR, uint8_t(rng.nextU32() % 3u)});
                }
                if (m_beeHiveSpawns.size() < 46 && rng.next01() < (td == DistrictType::CentralPark ? 0.22f : 0.09f)) {
                    float hAng = rng.range(0.0f, TWO_PI);
                    float hRad = std::max(1.05f, branchR * 0.68f);
                    float hY   = gy + clampf(2.45f * pr.scale, 2.25f, 3.15f);
                    m_beeHiveSpawns.push_back(BeeHiveSpawn{{pr.x + std::cos(hAng) * hRad, hY, pr.z + std::sin(hAng) * hRad}, {pr.x, gy, pr.z}, rng.range(0.95f, 1.22f)});
                }
            }
        } else if (pr.kind == PendingProp::Kind::Palm) {
            Mat4 m = Mat4::trs({pr.x, gy - 0.10f, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(pr.scale));
            uint32_t trunkInstIdx = static_cast<uint32_t>(m_staticInstances.size());
            m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, m, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, m, {0.86f * pr.gVar, 1.00f * pr.gVar, 0.82f * pr.gVar}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
            int32_t treeColIdx = static_cast<int32_t>(m_colliders.size());
            addCollider(AABB{{pr.x - 0.30f * pr.scale, gy - 1.0f, pr.z - 0.30f * pr.scale},
                             {pr.x + 0.30f * pr.scale, gy + 4.5f * pr.scale, pr.z + 0.30f * pr.scale}},
                        getDistrict(pr.x, pr.z), false);
            instanceToCollider[trunkInstIdx] = treeColIdx;
        } else if (pr.kind == PendingProp::Kind::Pine) {
            Mat4 m = Mat4::trs({pr.x, gy - 0.14f, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(pr.scale));
            uint32_t trunkInstIdx = static_cast<uint32_t>(m_staticInstances.size());
            m_staticInstances.push_back(makeStaticInst(MeshID::PineTrunk, m, {0.74f, 0.56f, 0.42f}, MaterialType::WoodMetal, 0.92f, 0.0f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(MeshID::PineCanopy, m, {0.26f * pr.gVar, 0.56f * pr.gVar, 0.30f * pr.gVar}, MaterialType::Foliage, 0.80f, 0.0f, 0.0f, true));
            int32_t treeColIdx = static_cast<int32_t>(m_colliders.size());
            addCollider(AABB{{pr.x - 0.42f * pr.scale, gy - 1.0f, pr.z - 0.42f * pr.scale},
                             {pr.x + 0.42f * pr.scale, gy + 6.5f * pr.scale, pr.z + 0.42f * pr.scale}},
                        getDistrict(pr.x, pr.z), false);
            instanceToCollider[trunkInstIdx] = treeColIdx;
            if (m_squirrelSpawns.size() < 78 && rng.next01() < 0.045f) {
                m_squirrelSpawns.push_back(SquirrelSpawn{{pr.x, gy, pr.z}, 0.34f * pr.scale, 4.8f * pr.scale, 1.55f * pr.scale, uint8_t(rng.nextU32() % 3u)});
            }
            if (m_beeHiveSpawns.size() < 46 && rng.next01() < 0.032f) {
                float hAng = rng.range(0.0f, TWO_PI);
                float hRad = 1.45f * pr.scale;
                m_beeHiveSpawns.push_back(BeeHiveSpawn{{pr.x + std::cos(hAng) * hRad, gy + 2.45f, pr.z + std::sin(hAng) * hRad}, {pr.x, gy, pr.z}, rng.range(0.95f, 1.22f)});
            }
        } else if (pr.kind == PendingProp::Kind::Boulder) {
            float bSc = pr.scale * 0.42f;
            Mat4 m = Mat4::trs({pr.x, gy - 0.14f * bSc, pr.z}, pr.yaw, 0.0f, 0.0f,
                               {bSc * 1.15f, bSc * 0.90f, bSc * 1.05f});
            m_staticInstances.push_back(makeStaticInst(MeshID::CliffBoulder, m, {1.0f, 1.0f, 1.0f}, MaterialType::Concrete, 0.90f, 0.02f, 0.0f, true));
            addCollider(AABB{{pr.x - pr.scale * 0.65f, gy - 1.0f, pr.z - pr.scale * 0.65f},
                             {pr.x + pr.scale * 0.65f, gy + pr.scale * 1.1f, pr.z + pr.scale * 0.65f}},
                        getDistrict(pr.x, pr.z), false);
        } else if (pr.kind == PendingProp::Kind::Bush) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::BushCluster,
                Mat4::trs({pr.x, gy - 0.05f, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(pr.scale)),
                {0.88f * pr.gVar, 1.00f * pr.gVar, 0.86f * pr.gVar}, MaterialType::Foliage, 0.78f, 0.0f, 0.0f, false
            ));
        } else if (pr.kind == PendingProp::Kind::Bench) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::BenchProp,
                Mat4::trs({pr.x, gy, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(1.0f)),
                {0.86f, 0.68f, 0.48f}, MaterialType::WoodMetal, 0.68f, 0.15f, 0.0f, true
            ));
        } else if (pr.kind == PendingProp::Kind::TrashBin) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrashBin,
                Mat4::trs({pr.x, gy, pr.z}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
            ));
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 6B: Emit Beachfront Amusement Park Rides, Roller Coaster Track,
    //   Grand Entrance Arch, Midway Stalls, Boardwalk Pier & Visitor Spawns!
    // ------------------------------------------------------------------------
    if (m_amusementPark.valid) {
        const float apY = m_amusementPark.padY;
        const Vec3& fc = m_amusementPark.ferrisCenter;
        const Vec3& cc = m_amusementPark.carouselCenter;
        const Vec3& dc = m_amusementPark.dropTowerCenter;

        // 1. Giant Ferris Wheel Static A-Frame Tower & Boarding Deck (split A-frame leg footings + raised deck matching mesh!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::FerrisWheelFrame,
            Mat4::trs(fc, m_amusementPark.ferrisYaw, 0.0f, 0.0f, Vec3(1.0f)),
            {0.96f, 0.96f, 0.98f}, MaterialType::WoodMetal, 0.36f, 0.72f, 0.0f, true
        ));
        addCollider(AABB{{fc.x - 11.2f, apY - 1.0f, fc.z - 4.15f}, {fc.x - 8.2f, apY + 12.0f, fc.z + 4.15f}}, DistrictType::AmusementPark, false);
        addCollider(AABB{{fc.x +  8.2f, apY - 1.0f, fc.z - 4.15f}, {fc.x + 11.2f, apY + 12.0f, fc.z + 4.15f}}, DistrictType::AmusementPark, false);
        addCollider(AABB{{fc.x -  6.5f, apY - 1.0f, fc.z - 4.40f}, {fc.x +  6.5f, apY +  1.15f, fc.z + 4.40f}}, DistrictType::AmusementPark, false);

        // 2. Grand Carousel Static Striped Tent Canopy & Platform (exact R=1.95m central column!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::CarouselCanopy,
            Mat4::trs(cc, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
            {1.0f, 1.0f, 1.0f}, MaterialType::WoodMetal, 0.46f, 0.25f, 0.0f, true
        ));
        addCollider(AABB{{cc.x - 1.95f, apY - 1.0f, cc.z - 1.95f}, {cc.x + 1.95f, apY + 9.0f, cc.z + 1.95f}}, DistrictType::AmusementPark, false);

        // 3. Sky-Drop Freefall Tower 35m Mast (base pad + slim R=1.40m mast!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::DropTowerMast,
            Mat4::trs(dc, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
            {1.0f, 1.0f, 1.0f}, MaterialType::WoodMetal, 0.34f, 0.74f, 0.0f, true
        ));
        addCollider(AABB{{dc.x - 4.6f, apY - 1.0f, dc.z - 4.6f}, {dc.x + 4.6f, apY + 0.65f, dc.z + 4.6f}}, DistrictType::AmusementPark, false);
        addCollider(AABB{{dc.x - 1.45f, apY + 0.65f, dc.z - 1.45f}, {dc.x + 1.45f, apY + 35.4f, dc.z + 1.45f}}, DistrictType::AmusementPark, false);
        // Glowing red beacon crown atop Drop Tower
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficSignalBulb,
            Mat4::trs({dc.x, apY + 35.4f, dc.z}, 0.0f, 0.0f, 0.0f, {3.0f, 3.0f, 3.0f}),
            {1.00f, 0.24f, 0.32f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 5.2f, false
        ));

        // 4. Oceanfront Cyclone Roller Coaster Steel Track Rails + Vertical Support Columns!
        const auto& tr = m_amusementPark.coasterTrack;
        const size_t nTr = tr.size();
        for (size_t i = 0; i < nTr; ++i) {
            const Vec3& p0 = tr[i];
            const Vec3& p1 = tr[(i + 1) % nTr];
            Vec3 seg = p1 - p0;
            float segLen = seg.length();
            if (segLen < 0.05f) continue;
            Vec3 fwd = seg / segLen;
            Vec3 right = cross({0.0f, 1.0f, 0.0f}, fwd);
            if (right.lengthSq() < 1e-4f) right = {1.0f, 0.0f, 0.0f};
            else right = normalize(right);
            Vec3 up = normalize(cross(fwd, right));

            // Construct orthonormal basis where +Y aligns along the track segment p0 -> p1!
            auto makeTubeMat = [](const Vec3& a, const Vec3& b, float rad) -> Mat4 {
                Vec3 d = b - a;
                float l = d.length();
                Vec3 yAx = d / std::max(l, 1e-4f);
                Vec3 ref = (std::abs(yAx.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                Vec3 xAx = normalize(cross(ref, yAx));
                Vec3 zAx = normalize(cross(xAx, yAx));
                Mat4 m = Mat4::identity();
                m.m[0] = xAx.x * rad; m.m[1] = xAx.y * rad; m.m[2]  = xAx.z * rad;
                m.m[4] = yAx.x * l;   m.m[5] = yAx.y * l;   m.m[6]  = yAx.z * l;
                m.m[8] = zAx.x * rad; m.m[9] = zAx.y * rad; m.m[10] = zAx.z * rad;
                m.m[12] = a.x;        m.m[13] = a.y;        m.m[14] = a.z;
                return m;
            };

            // Twin bright crimson tubular steel rails + central yellow spine tube!
            Vec3 rL0 = p0 - right * 0.62f, rL1 = p1 - right * 0.62f;
            Vec3 rR0 = p0 + right * 0.62f, rR1 = p1 + right * 0.62f;
            Vec3 sp0 = p0 - up * 0.42f,    sp1 = p1 - up * 0.42f;
            m_staticInstances.push_back(makeStaticInst(MeshID::CoasterPillar, makeTubeMat(rL0, rL1, 0.22f), {0.92f, 0.16f, 0.18f}, MaterialType::WoodMetal, 0.30f, 0.78f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(MeshID::CoasterPillar, makeTubeMat(rR0, rR1, 0.22f), {0.92f, 0.16f, 0.18f}, MaterialType::WoodMetal, 0.30f, 0.78f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(MeshID::CoasterPillar, makeTubeMat(sp0, sp1, 0.30f), {0.96f, 0.78f, 0.16f}, MaterialType::WoodMetal, 0.34f, 0.72f, 0.0f, true));

            // Vertical steel support columns every 3rd track segment grounded cleanly to terrain/pad!
            if ((i % 3u) == 0u) {
                float groundH = std::min(apY, getGroundHeight(sp0.x, sp0.z)) - 0.4f;
                float colH = sp0.y - groundH;
                if (colH > 0.6f) {
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::CoasterPillar,
                        Mat4::trs({sp0.x, groundH, sp0.z}, 0.0f, 0.0f, 0.0f, {0.42f, colH, 0.42f}),
                        {0.86f, 0.88f, 0.92f}, MaterialType::WoodMetal, 0.38f, 0.75f, 0.0f, true
                    ));
                    addCollider(AABB{{sp0.x - 0.35f, groundH, sp0.z - 0.35f}, {sp0.x + 0.35f, sp0.y, sp0.z + 0.35f}}, DistrictType::AmusementPark, false);
                }
            }
        }

        // 5. Grand Illuminated Amusement Park Entrance Archway (facing North toward the Warehouse Road!)
        {
            float archX = -268.0f, archZ = 474.0f;
            for (float sx : {-6.5f, 6.5f}) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CoasterPillar,
                    Mat4::trs({archX + sx, apY, archZ}, 0.0f, 0.0f, 0.0f, {0.95f, 9.2f, 0.95f}),
                    {0.96f, 0.94f, 0.90f}, MaterialType::WoodMetal, 0.40f, 0.35f, 0.0f, true
                ));
                addCollider(AABB{{archX + sx - 0.7f, apY - 1.0f, archZ - 0.7f}, {archX + sx + 0.7f, apY + 9.2f, archZ + 0.7f}}, DistrictType::AmusementPark, false);
            }
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({archX, apY + 8.6f, archZ}, 0.0f, 0.0f, 0.0f, {15.4f, 1.85f, 1.35f}),
                {0.96f, 0.22f, 0.54f}, MaterialType::EmissiveNeon, 0.18f, 0.10f, 3.8f, false
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({archX, apY + 9.75f, archZ}, 0.0f, 0.0f, 0.0f, {12.0f, 0.48f, 0.95f}),
                {0.20f, 0.92f, 1.00f}, MaterialType::EmissiveNeon, 0.18f, 0.10f, 4.4f, false
            ));
        }

        // 6. 6 Colorful Boardwalk Midway Carnival Booths (Tickets, Cotton Candy, Ring Toss, Popcorn, Arcade, Games!)
        struct BoothSpec { float x, z, yaw; Vec3 tint; Vec3 neon; };
        const std::array<BoothSpec, 6> booths = {{
            { -255.0f, 480.0f,  PI,       {1.00f, 0.45f, 0.65f}, {1.00f, 0.35f, 0.72f} },
            { -282.0f, 480.0f,  PI,       {0.35f, 0.85f, 1.00f}, {0.22f, 0.92f, 1.00f} },
            { -252.0f, 524.0f, -HALF_PI,  {1.00f, 0.78f, 0.24f}, {1.00f, 0.82f, 0.24f} },
            { -252.0f, 536.0f, -HALF_PI,  {0.38f, 0.95f, 0.56f}, {0.28f, 1.00f, 0.58f} },
            { -228.0f, 524.0f,  HALF_PI,  {0.98f, 0.32f, 0.32f}, {1.00f, 0.42f, 0.24f} },
            { -228.0f, 536.0f,  HALF_PI,  {0.78f, 0.46f, 1.00f}, {0.82f, 0.40f, 1.00f} }
        }};
        for (const auto& bs : booths) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CarnivalBooth,
                Mat4::trs({bs.x, apY, bs.z}, bs.yaw, 0.0f, 0.0f, Vec3(1.0f)),
                bs.tint, MaterialType::WoodMetal, 0.52f, 0.12f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({bs.x, apY + 3.02f, bs.z}, bs.yaw, 0.0f, 0.0f, {3.8f, 0.26f, 0.26f}),
                bs.neon, MaterialType::EmissiveNeon, 0.15f, 0.0f, 3.6f, false
            ));
            addOrientedCollider({bs.x, bs.z}, {2.35f, 1.65f}, apY - 1.0f, apY + 3.55f, bs.yaw, DistrictType::AmusementPark);
        }

        // 7. Elevated Walkable Sunset Ocean Pier extending cleanly from the Amusement Park boardwalk
        //    STRICTLY ABOVE the beach sand and 46m straight out over the turquoise ocean surf (ZERO buried docks!)
        {
            float zShorePier = 635.0f;
            for (float zt = 578.0f; zt <= 720.0f; zt += 1.0f) {
                if (getGroundHeight(-256.0f, zt) <= 0.15f) {
                    zShorePier = zt;
                    break;
                }
            }
            const float pierStartZ = 581.0f;
            const float pierEndZ   = zShorePier + 46.0f;
            const float totalLen   = std::max(44.0f, pierEndZ - pierStartZ);
            const int   numSegs    = std::max(3, int(std::ceil(totalLen / 20.0f)));
            const float segLen     = totalLen / float(numSegs);
            const float pierDeckY  = apY + 0.04f; // Flush with Amusement Park boardwalk & cleanly above carved sand!
            for (int seg = 0; seg < numSegs; ++seg) {
                float pz = pierStartZ + segLen * (float(seg) + 0.5f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PierWood,
                    Mat4::trs({-256.0f, pierDeckY, pz}, 0.0f, 0.0f, 0.0f, {15.0f, 7.6f, segLen + 0.25f}),
                    {0.82f, 0.68f, 0.52f}, MaterialType::WoodMetal, 0.82f, 0.0f, 0.0f, true
                ));
                m_streetLamps.push_back(StreetLampInfo{{-262.8f, pierDeckY + 6.5f, pz}, 0.0f});
                m_streetLamps.push_back(StreetLampInfo{{-249.2f, pierDeckY + 6.5f, pz}, PI});
            }
            // Register walkable Sunset Ocean Pier surface & solid piling collider!
            m_extraPiers.push_back(ExtraPierRect{-263.5f, -248.5f, pierStartZ, pierEndZ, pierDeckY, pierDeckY, 4.0f});
            addCollider(AABB{{-263.5f, -4.5f, pierStartZ}, {-248.5f, pierDeckY, pierEndZ}}, DistrictType::AmusementPark, true);
        }
        // Festive midway lamps & 36 strolling amusement park visitor spawn points!
        for (float lx : {-315.0f, -270.0f, -240.0f, -205.0f}) {
            for (float lz : {494.0f, 530.0f, 566.0f}) {
                m_streetLamps.push_back(StreetLampInfo{{lx, apY + 7.2f, lz}, 0.0f});
            }
        }
        for (int i = 0; i < 36; ++i) {
            float vx = rng.range(-336.0f, -182.0f);
            float vz = rng.range(478.0f, 578.0f);
            m_pedSpawnPoints.push_back({vx, apY, vz});
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 6C: Whispering Willows Memorial Graveyard (-318, -280)
    //   Stone cross paths, charcoal wrought-iron perimeter fence with 8m South
    //   entrance gap, CemeteryGate, 40 varied Tombstones, 6 iron lanterns & 12 spawns!
    // ------------------------------------------------------------------------
    if (m_graveyard.valid) {
        const float gyCx  = m_graveyard.center.x;
        const float gyCz  = m_graveyard.center.z;
        const float gPadY = m_graveyard.padY;

        // 1. Gravel/stone central cross paths & memorial plaza
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock,
            Mat4::trs({gyCx, gPadY - 0.14f, -270.0f}, 0.0f, 0.0f, 0.0f, {5.2f, 0.22f, 58.0f}),
            {0.62f, 0.63f, 0.60f}, MaterialType::Concrete, 0.88f, 0.0f, 0.0f, false
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock,
            Mat4::trs({-311.0f, gPadY - 0.14f, gyCz}, 0.0f, 0.0f, 0.0f, {64.0f, 0.22f, 4.6f}),
            {0.62f, 0.63f, 0.60f}, MaterialType::Concrete, 0.88f, 0.0f, 0.0f, false
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock,
            Mat4::trs({gyCx, gPadY - 0.11f, gyCz}, 0.0f, 0.0f, 0.0f, {11.0f, 0.22f, 11.0f}),
            {0.66f, 0.67f, 0.64f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, false
        ));

        // 2. Dark wrought-iron perimeter fence around all 4 sides with an open 8m South entrance gap!
        const float fHalfW = 45.0f;
        const float fHalfD = 37.5f;
        const Vec3 ironTint{0.16f, 0.17f, 0.19f};
        auto placeIronFence = [&](float fx, float fz, float yaw, float segLen) -> uint32_t {
            float fy = getGroundHeight(fx, fz);
            uint32_t instIdx = static_cast<uint32_t>(m_staticInstances.size());
            m_staticInstances.push_back(makeStaticInst(
                MeshID::ZooFence,
                Mat4::trs({fx, fy, fz}, yaw, 0.0f, 0.0f, {segLen, 1.0f, 1.0f}),
                ironTint, MaterialType::WoodMetal, 0.44f, 0.76f, 0.0f, true
            ));
            return instIdx;
        };
        // North wall (continuous 90m)
        constexpr int kNorthSegs = 15;
        const float northStep = (fHalfW * 2.0f) / float(kNorthSegs);
        for (int s = 0; s < kNorthSegs; ++s) {
            float fx = (gyCx - fHalfW) + (float(s) + 0.5f) * northStep;
            uint32_t nInst = placeIronFence(fx, gyCz - fHalfD, 0.0f, northStep);
            float fny = getGroundHeight(fx, gyCz - fHalfD);
            int32_t nCol = addCollider(AABB{{fx - northStep * 0.5f, fny - 1.0f, gyCz - fHalfD - 0.22f},
                                            {fx + northStep * 0.5f, fny + 2.4f, gyCz - fHalfD + 0.22f}}, DistrictType::Graveyard, false);
            instanceToCollider[nInst] = nCol;
        }
        // South wall (exact 8.0m entrance gap centered at gyCx: [-322..-314])
        constexpr int kSouthHalfSegs = 7;
        const float southHalfLen = fHalfW - 4.0f; // 41.0m on each side of the 8m gate
        const float southStep = southHalfLen / float(kSouthHalfSegs);
        for (int s = 0; s < kSouthHalfSegs; ++s) {
            float fxW = (gyCx - fHalfW) + (float(s) + 0.5f) * southStep;
            float fxE = (gyCx + 4.0f)   + (float(s) + 0.5f) * southStep;
            uint32_t wInst = placeIronFence(fxW, gyCz + fHalfD, 0.0f, southStep);
            uint32_t eInst = placeIronFence(fxE, gyCz + fHalfD, 0.0f, southStep);
            float fwy = getGroundHeight(fxW, gyCz + fHalfD);
            float fey = getGroundHeight(fxE, gyCz + fHalfD);
            int32_t wCol = addCollider(AABB{{fxW - southStep * 0.5f, fwy - 1.0f, gyCz + fHalfD - 0.22f},
                                            {fxW + southStep * 0.5f, fwy + 2.4f, gyCz + fHalfD + 0.22f}}, DistrictType::Graveyard, false);
            int32_t eCol = addCollider(AABB{{fxE - southStep * 0.5f, fey - 1.0f, gyCz + fHalfD - 0.22f},
                                            {fxE + southStep * 0.5f, fey + 2.4f, gyCz + fHalfD + 0.22f}}, DistrictType::Graveyard, false);
            instanceToCollider[wInst] = wCol;
            instanceToCollider[eInst] = eCol;
        }
        // West & East walls (continuous 75m)
        constexpr int kSideSegs = 12;
        const float sideStep = (fHalfD * 2.0f) / float(kSideSegs);
        for (int s = 0; s < kSideSegs; ++s) {
            float fz = (gyCz - fHalfD) + (float(s) + 0.5f) * sideStep;
            uint32_t wInst = placeIronFence(gyCx - fHalfW, fz, HALF_PI, sideStep);
            uint32_t eInst = placeIronFence(gyCx + fHalfW, fz, HALF_PI, sideStep);
            float fwy = getGroundHeight(gyCx - fHalfW, fz);
            float fey = getGroundHeight(gyCx + fHalfW, fz);
            int32_t wCol = addCollider(AABB{{gyCx - fHalfW - 0.22f, fwy - 1.0f, fz - sideStep * 0.5f},
                                            {gyCx - fHalfW + 0.22f, fwy + 2.4f, fz + sideStep * 0.5f}}, DistrictType::Graveyard, false);
            int32_t eCol = addCollider(AABB{{gyCx + fHalfW - 0.22f, fey - 1.0f, fz - sideStep * 0.5f},
                                            {gyCx + fHalfW + 0.22f, fey + 2.4f, fz + sideStep * 0.5f}}, DistrictType::Graveyard, false);
            instanceToCollider[wInst] = wCol;
            instanceToCollider[eInst] = eCol;
        }

        // 3. Ornate CemeteryGate right at the South entrance (-318, gPadY, -242) + twin stone pillar colliders (5.6m open arch!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::CemeteryGate,
            Mat4::trs({gyCx, gPadY, -242.0f}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
            {0.20f, 0.21f, 0.24f}, MaterialType::WoodMetal, 0.42f, 0.74f, 0.0f, true
        ));
        for (float sx : {-3.40f, 3.40f}) {
            addCollider(AABB{{gyCx + sx - 0.60f, gPadY - 1.0f, -242.60f},
                             {gyCx + sx + 0.60f, gPadY + 4.60f, -241.40f}}, DistrictType::Graveyard, false);
        }

        // 4. 40 Varied Carved Tombstones arranged neatly in 4 atmospheric memorial quadrants
        const std::array<float, 5> westCols = {-349.0f, -343.5f, -338.0f, -332.5f, -327.0f};
        const std::array<float, 5> eastCols = {-309.0f, -303.5f, -298.0f, -292.5f, -287.0f};
        const std::array<float, 2> northRows = {-301.0f, -292.0f};
        const std::array<float, 2> southRows = {-268.0f, -258.0f};
        const std::array<Vec3, 5> graniteTints = {{
            {0.66f, 0.68f, 0.65f}, {0.58f, 0.62f, 0.57f}, {0.73f, 0.72f, 0.68f},
            {0.60f, 0.61f, 0.63f}, {0.64f, 0.67f, 0.60f}
        }};
        auto emitTombstoneQuadrant = [&](const std::array<float, 5>& cols, const std::array<float, 2>& rows) {
            for (float rz : rows) {
                for (float cxT : cols) {
                    float tx = cxT + rng.range(-0.42f, 0.42f);
                    float tz = rz  + rng.range(-0.42f, 0.42f);
                    float ty = getGroundHeight(tx, tz);
                    float yawT   = rng.range(-0.14f, 0.14f);
                    float pitchT = rng.range(-0.07f, 0.07f);
                    float rollT  = rng.range(-0.08f, 0.08f);
                    Vec3 sc{rng.range(0.88f, 1.16f), rng.range(0.86f, 1.24f), rng.range(0.88f, 1.14f)};
                    Vec3 tint = graniteTints[rng.nextU32() % graniteTints.size()];
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::Tombstone,
                        Mat4::trs({tx, ty, tz}, yawT, pitchT, rollT, sc),
                        tint, MaterialType::Concrete, 0.88f, 0.02f, 0.0f, true
                    ));
                    m_graveyard.tombstonePositions.push_back({tx, ty, tz});
                }
            }
        };
        emitTombstoneQuadrant(westCols, northRows);
        emitTombstoneQuadrant(eastCols, northRows);
        emitTombstoneQuadrant(westCols, southRows);
        emitTombstoneQuadrant(eastCols, southRows);

        // 5. 6 Warm Iron Pathway Lanterns illuminating the gravel walkways
        struct GraveLantern { float x, z, yaw; };
        const std::array<GraveLantern, 6> lanterns = {{
            { -321.2f, -248.0f,  HALF_PI },
            { -314.8f, -248.0f, -HALF_PI },
            { -321.2f, -273.5f,  HALF_PI },
            { -314.8f, -286.5f, -HALF_PI },
            { -336.0f, -276.8f,  0.0f    },
            { -296.0f, -283.2f,  PI      }
        }};
        for (const auto& gl : lanterns) {
            float ly = getGroundHeight(gl.x, gl.z);
            m_staticInstances.push_back(makeStaticInst(
                MeshID::StreetLamp,
                Mat4::trs({gl.x, ly, gl.z}, gl.yaw, 0.0f, 0.0f, Vec3(0.78f)),
                {0.18f, 0.19f, 0.21f}, MaterialType::WoodMetal, 0.44f, 0.72f, 0.0f, true
            ));
            Vec3 bulbPos{gl.x + std::sin(gl.yaw) * 1.68f, ly + 5.58f, gl.z + std::cos(gl.yaw) * 1.68f};
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs(bulbPos, 0.0f, 0.0f, 0.0f, Vec3(1.65f)),
                {1.00f, 0.72f, 0.28f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 3.8f, false
            ));
            m_streetLamps.push_back(StreetLampInfo{bulbPos, gl.yaw});
        }

        // 6. 12 Memorial Visitor Spawns along the gravel paths
        m_graveyard.visitorSpawns = {
            { -318.0f, gPadY, -247.0f }, { -316.5f, gPadY, -255.0f },
            { -319.5f, gPadY, -263.0f }, { -317.5f, gPadY, -272.0f },
            { -321.0f, gPadY, -279.0f }, { -315.0f, gPadY, -281.0f },
            { -318.0f, gPadY, -289.0f }, { -319.0f, gPadY, -295.0f },
            { -328.0f, gPadY, -279.5f }, { -338.0f, gPadY, -280.5f },
            { -306.0f, gPadY, -279.5f }, { -292.0f, gPadY, -280.5f }
        };
    }

    // ------------------------------------------------------------------------
    // PHASE 6D: Sunset Tiki Beach Bar (380, 578) & 24 Sunny Beach Umbrella / Swimmer Spots
    // ------------------------------------------------------------------------
    if (m_beachBar.valid) {
        const float barCx   = m_beachBar.center.x;
        const float barCz   = m_beachBar.center.z;
        const float barPadY = m_beachBar.padY;

        m_staticInstances.push_back(makeStaticInst(
            MeshID::BeachBar,
            Mat4::trs({barCx, barPadY, barCz}, 0.0f, 0.0f, 0.0f, {16.0f, 6.2f, 11.5f}),
            {0.98f, 0.94f, 0.86f}, MaterialType::WoodMetal, 0.62f, 0.08f, 0.35f, true
        ));

        // Open-air Tiki Beach Bar exact visual colliders (scaled {16.0, 6.2, 11.5}):
        //   1) 6 Bamboo corner & side support posts (NO phantom walls!)
        for (float px : {-0.44f, 0.44f}) {
            for (float pz : {-0.44f, 0.0f, 0.44f}) {
                float wx = barCx + px * 16.0f;
                float wz = barCz + pz * 11.5f;
                addCollider(AABB{{wx - 0.45f, barPadY - 1.0f, wz - 0.45f},
                                 {wx + 0.45f, barPadY + 3.60f, wz + 0.45f}}, DistrictType::BeachCoast, false);
            }
        }
        //   2) U-Shaped Mahogany & Bamboo Bar Counter (front + left/right U-wings)
        addCollider(AABB{{barCx - 0.31f * 16.0f, barPadY, barCz + 0.08f * 11.5f},
                         {barCx + 0.31f * 16.0f, barPadY + 1.60f, barCz + 0.22f * 11.5f}}, DistrictType::BeachCoast, false);
        addCollider(AABB{{barCx - 0.31f * 16.0f, barPadY, barCz - 0.24f * 11.5f},
                         {barCx - 0.17f * 16.0f, barPadY + 1.60f, barCz + 0.08f * 11.5f}}, DistrictType::BeachCoast, false);
        addCollider(AABB{{barCx + 0.17f * 16.0f, barPadY, barCz - 0.24f * 11.5f},
                         {barCx + 0.31f * 16.0f, barPadY + 1.60f, barCz + 0.08f * 11.5f}}, DistrictType::BeachCoast, false);
        //   3) Back Bottle Display Cabinet
        addCollider(AABB{{barCx - 0.26f * 16.0f, barPadY, barCz - 0.37f * 11.5f},
                         {barCx + 0.26f * 16.0f, barPadY + 2.85f, barCz - 0.29f * 11.5f}}, DistrictType::BeachCoast, false);

        // Keep patrons dry underneath the thatched Tiki Beach Bar roof & standing flush on the 0.124m timber deck!
        m_allBuildingInteriors.push_back(BuildingInteriorBox{
            {barCx, barPadY, barCz}, barPadY, barPadY + 0.124f, barPadY + 6.2f, 7.9f, 5.7f, 10.2f, 1.0f, 0.0f
        });

        // Warm glowing tropical string-light bulbs draped along the front & side eaves
        const std::array<Vec3, 3> tikiBulbColors = {{
            {1.00f, 0.76f, 0.28f}, // Warm amber
            {0.20f, 0.92f, 0.96f}, // Tropical cyan
            {1.00f, 0.40f, 0.36f}  // Sunset coral
        }};
        for (int b = 0; b < 11; ++b) {
            float u = float(b) / 10.0f;
            float bx = lerpf(barCx - 7.5f, barCx + 7.5f, u);
            float sag = std::sin(u * PI) * 0.38f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({bx, barPadY + 3.95f - sag, barCz + 5.65f}, 0.0f, 0.0f, 0.0f, Vec3(1.45f)),
                tikiBulbColors[size_t(b % 3)], MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.4f, false
            ));
        }
        for (int s = 0; s < 4; ++s) {
            float u = float(s + 1) / 5.0f;
            float bz = lerpf(barCz - 4.8f, barCz + 4.8f, u);
            float sag = std::sin(u * PI) * 0.25f;
            for (float side : {-1.0f, 1.0f}) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs({barCx + side * 7.85f, barPadY + 3.85f - sag, bz}, 0.0f, 0.0f, 0.0f, Vec3(1.35f)),
                    tikiBulbColors[size_t((s + (side > 0.0f ? 1 : 0)) % 3)], MaterialType::EmissiveNeon, 0.15f, 0.0f, 4.2f, false
                ));
            }
        }
        m_streetLamps.push_back(StreetLampInfo{{barCx - 4.5f, barPadY + 4.4f, barCz + 3.5f}, 0.0f});
        m_streetLamps.push_back(StreetLampInfo{{barCx + 4.5f, barPadY + 4.4f, barCz + 3.5f}, 0.0f});

        // Beachfront bar patrons
        for (float pxOff : {-5.5f, -2.0f, 2.0f, 5.5f}) {
            m_pedSpawnPoints.push_back({barCx + pxOff, barPadY, barCz + 4.2f});
        }
        m_pedSpawnPoints.push_back({barCx - 3.5f, barPadY, barCz + 8.0f});
        m_pedSpawnPoints.push_back({barCx + 3.5f, barPadY, barCz + 8.0f});
    }

    // Emit the Walk-In Coastal Sea Caves & Back-of-Volcano Obsidian Cave (arched mouths + glowing torches!)
    for (size_t sci = 0; sci < m_seaCaves.size(); ++sci) {
        const auto& sc = m_seaCaves[sci];
        const bool isVolcanoCave = (sc.center.z < -800.0f);
        const float cw = sc.halfW * 2.0f;
        const float ch = 13.5f;
        const float cd = sc.halfD * 2.0f;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SeaCave,
            Mat4::trs({sc.center.x, sc.floorY, sc.center.z}, sc.yaw, 0.0f, 0.0f, {cw, ch, cd}),
            isVolcanoCave ? Vec3{0.28f, 0.25f, 0.27f} : Vec3{1.10f, 1.02f, 0.92f},
            MaterialType::FabricSkin, 0.94f, isVolcanoCave ? 0.06f : 0.02f, 0.0f, true
        ));

        int32_t caveColFirst = -1, caveColCount = 0;
        addWalkInBuildingColliders(sc.center.x, sc.center.z, sc.floorY, cw, ch, cd, sc.yaw,
                                   DistrictType::BeachCoast, MeshID::SeaCave, caveColFirst, caveColCount);

        // Twin glowing torch flames mounted on the inner cavern walls (aligned to curved shoreline yaw!)
        const float scCos = std::cos(sc.yaw), scSin = std::sin(sc.yaw);
        for (float side : {-1.0f, 1.0f}) {
            const float lx = side * (cw * 0.22f);
            const float lz = cd * 0.06f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({sc.center.x + scCos * lx + scSin * lz, sc.floorY + ch * 0.36f, sc.center.z - scSin * lx + scCos * lz},
                          0.0f, 0.0f, 0.0f, Vec3(2.1f)),
                isVolcanoCave ? Vec3{1.00f, 0.28f, 0.08f} : Vec3{1.00f, 0.58f, 0.16f},
                MaterialType::EmissiveNeon, 0.15f, 0.0f, isVolcanoCave ? 7.2f : 5.2f, false
            ));
        }
    }

    // Emit the Western Desert Island Haunted Pyramid, Flanking Obelisks, Cursed Braziers, Palms & Walk-In Chamber!
    if (m_desertPyramid.valid) {
        auto& dp = m_desertPyramid;
        const float baseY = std::max(6.0f, getGroundHeight(dp.pyramidCenter.x, dp.pyramidCenter.z));
        dp.pyramidCenter.y   = baseY;
        dp.floorY            = baseY + 0.12f;
        dp.doorPos           = {dp.pyramidCenter.x + dp.halfW - 0.2f, dp.floorY, dp.pyramidCenter.z};
        dp.interiorCenter    = {dp.pyramidCenter.x, dp.floorY, dp.pyramidCenter.z};
        dp.flamethrowerPos   = {dp.pyramidCenter.x, dp.floorY + 1.38f, dp.pyramidCenter.z};

        // Compute exact surface-snapped world positions for the 4 Hidden Pyramid Gems around the entire open world!
        const Vec2 gemXZ[4] = {
            { -68.0f,  -86.0f}, // 0: Central Park Scenic Shrine
            {-392.0f, -412.0f}, // 1: Whispering Pines Forest Trail Clearing
            { 345.0f,  535.0f}, // 2: Eastern Coastal Beach Promontory
            {-318.0f, -274.0f}  // 3: Haunted Graveyard Mausoleum Plaza
        };
        for (int gi = 0; gi < 4; ++gi) {
            float gy = std::max(GROUND_LEVEL, getGroundHeight(gemXZ[gi].x, gemXZ[gi].y));
            dp.gemPositions[gi] = {gemXZ[gi].x, gy, gemXZ[gi].y};
            // Carved ancient mini-pedestal flush on the ground under each hidden world gem (SidewalkBlock Y in [0..1])!
            m_staticInstances.push_back(makeStaticInst(
                MeshID::SidewalkBlock,
                Mat4::trs({gemXZ[gi].x, gy - 0.10f, gemXZ[gi].y}, 0.0f, 0.0f, 0.0f, {1.45f, 0.72f, 1.45f}),
                {0.78f, 0.64f, 0.40f}, MaterialType::Concrete, 0.86f, 0.04f, 0.0f, true
            ));
        }

        // 1. Monumental Haunted Sandstone Pyramid (36m x 26m x 36m, East-facing carved entrance at yaw = +HALF_PI!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::HauntedPyramid,
            Mat4::trs(dp.pyramidCenter, dp.pyramidYaw, 0.0f, 0.0f, {dp.halfW * 2.0f, dp.height, dp.halfD * 2.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::Concrete, 0.88f, 0.04f, 0.0f, true
        ));

        // Glowing cursed emerald-violet capstone beacon crowning the Pyramid apex (visible across the western sea!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::VolcanoMagicGem,
            Mat4::trs({dp.pyramidCenter.x, baseY + dp.height + 0.25f, dp.pyramidCenter.z}, 0.0f, 0.0f, 0.0f, {2.8f, 2.2f, 2.8f}),
            {0.28f, 1.00f, 0.78f}, MaterialType::EmissiveNeon, 0.12f, 0.15f, 6.8f, false
        ));

        // Exact visual-matched walk-in Pyramid Colliders!
        // Inner burial chamber spans X in [cx - 7.0 .. cx + 7.0], Z in [cz - 7.0 .. cz + 7.0], Y in [floorY .. floorY + 7.6]
        // East doorway corridor spans X in [cx + 7.0 .. cx + 18.0], Z in [cz - 2.2 .. cz + 2.2], Y in [floorY .. floorY + 4.6]
        const float px = dp.pyramidCenter.x;
        const float pz = dp.pyramidCenter.z;
        const float y0 = baseY - 1.5f;
        const float yTop = baseY + dp.height;
        const float yDoorTop = dp.floorY + dp.doorHeight;
        // West solid mass (behind chamber)
        addCollider({{px - dp.halfW, y0, pz - dp.halfD}, {px - 7.0f, yTop, pz + dp.halfD}}, DistrictType::BeachCoast);
        // North solid mass (north of chamber & doorway)
        addCollider({{px - 7.0f, y0, pz - dp.halfD}, {px + dp.halfW, yTop, pz - 7.0f}}, DistrictType::BeachCoast);
        // South solid mass (south of chamber & doorway)
        addCollider({{px - 7.0f, y0, pz + 7.0f}, {px + dp.halfW, yTop, pz + dp.halfD}}, DistrictType::BeachCoast);
        // East Front Wall North Jamb (north of doorway corridor)
        addCollider({{px + 7.0f, y0, pz - 7.0f}, {px + dp.halfW, yTop, pz - dp.doorHalfW}}, DistrictType::BeachCoast);
        // East Front Wall South Jamb (south of doorway corridor)
        addCollider({{px + 7.0f, y0, pz + dp.doorHalfW}, {px + dp.halfW, yTop, pz + 7.0f}}, DistrictType::BeachCoast);
        // Upper Pyramid Lintel & Capstone Mass above doorway + chamber ceiling
        addCollider({{px - 7.0f, yDoorTop, pz - 7.0f}, {px + dp.halfW, yTop, pz + 7.0f}}, DistrictType::BeachCoast);

        // Register interior box so rain & camera collision recognize the burial chamber cleanly!
        BuildingInteriorBox pInt{};
        pInt.center    = dp.interiorCenter;
        pInt.floorY    = baseY;
        pInt.floorTopY = dp.floorY;
        pInt.roofY     = dp.floorY + 7.6f;
        pInt.halfW     = 17.5f;
        pInt.halfD     = 7.0f;
        pInt.maxRadius = 19.5f;
        pInt.cosYaw    = 1.0f;
        pInt.sinYaw    = 0.0f;
        m_allBuildingInteriors.push_back(pInt);

        // 2. Twin Ancient Sandstone Obelisks & Cursed Violet-Emerald Braziers flanking the East Temple Approach!
        for (float side : {-1.0f, 1.0f}) {
            // Pair of obelisks at x = +24m and x = +38m east of pyramid center
            for (float ox : {24.0f, 38.0f}) {
                const float wx = px + ox;
                const float wz = pz + side * 7.8f;
                const float gy = std::max(0.4f, getGroundHeight(wx, wz));
                const float obH = (ox < 30.0f) ? 8.6f : 6.8f;
                // SidewalkBlock spans Y in [0..1] -> embed base 0.6m into the desert sand so obelisks are 100% grounded!
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::SidewalkBlock,
                    Mat4::trs({wx, gy - 0.60f, wz}, 0.0f, 0.0f, 0.0f, {1.85f, obH, 1.85f}),
                    {0.82f, 0.68f, 0.44f}, MaterialType::Concrete, 0.86f, 0.04f, 0.0f, true
                ));
                // Glowing haunted brazier orb resting squarely atop each obelisk!
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs({wx, gy + obH - 0.15f, wz}, 0.0f, 0.0f, 0.0f, Vec3(2.4f)),
                    (ox < 30.0f) ? Vec3{0.24f, 1.00f, 0.72f} : Vec3{0.84f, 0.30f, 1.00f},
                    MaterialType::EmissiveNeon, 0.14f, 0.0f, 7.0f, false
                ));
                addCollider({{wx - 1.0f, gy - 1.0f, wz - 1.0f}, {wx + 1.0f, gy + obH - 0.6f, wz + 1.0f}}, DistrictType::BeachCoast);
            }
            // Inner burial chamber glowing fire sconces!
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({px - 3.5f, dp.floorY + 3.2f, pz + side * 5.6f}, 0.0f, 0.0f, 0.0f, Vec3(1.8f)),
                {1.00f, 0.54f, 0.14f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 6.4f, false
            ));
        }

        // 3. Desert Oasis Palms & Weathered Sandstone Boulders around the Western Desert Island dunes!
        for (int ti = 0; ti < 18; ++ti) {
            const float ang = (TWO_PI * float(ti)) / 18.0f + 0.18f;
            // Keep East approach causeway completely clear!
            if (std::abs(std::atan2(std::sin(ang), std::cos(ang))) < 0.28f) continue;
            const float rad = 42.0f + float(ti % 3) * 11.5f;
            const float tx = px + std::cos(ang) * rad;
            const float tz = pz + std::sin(ang) * rad;
            const float gy = getGroundHeight(tx, tz);
            if (gy < 1.2f) continue;
            if ((ti % 2) == 0) {
                const float sc = 0.85f + 0.28f * float(ti % 4);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmTrunk,
                    Mat4::trs({tx, gy, tz}, ang, 0.0f, 0.0f, Vec3(sc)),
                    {0.62f, 0.48f, 0.34f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmFronds,
                    Mat4::trs({tx, gy, tz}, ang, 0.0f, 0.0f, Vec3(sc)),
                    {0.34f, 0.52f, 0.22f}, MaterialType::Foliage, 0.82f, 0.0f, 0.0f, true
                ));
            } else {
                const float bs = 1.6f + float(ti % 3) * 0.9f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CliffBoulder,
                    Mat4::trs({tx, gy - bs * 0.42f, tz}, ang * 1.7f, 0.0f, 0.0f, {bs * 1.25f, bs * 0.80f, bs}),
                    {0.78f, 0.62f, 0.38f}, MaterialType::Concrete, 0.92f, 0.02f, 0.0f, true
                ));
            }
        }
    }

    // Emit the Larger Eastern Snow & Ice Island ("Frostpeak Glacier"), Large Icy Cave, Frost Pines, Ice Spires & Sea Icebergs!
    if (m_snowIsland.valid) {
        auto& si = m_snowIsland;
        const float baseY = std::max(7.4f, getGroundHeight(si.caveCenter.x, si.caveCenter.z));
        si.caveCenter.y    = baseY;
        si.floorY          = baseY + 0.14f;
        si.caveMouthPos    = {si.caveCenter.x - si.halfD + 0.5f, si.floorY, si.caveCenter.z};
        si.diamondPos      = {si.caveCenter.x - 7.5f, si.floorY + 0.72f, si.caveCenter.z};
        si.frozenYetiPos   = {si.caveCenter.x + 7.2f, si.floorY, si.caveCenter.z};

        // 1. Monumental Walk-In Glacial Ice Cave (42m wide x 24m tall x 44m deep, West-facing entrance at yaw = -HALF_PI!)
        //    Uses FabricSkin material so glacial ice walls render smooth & frosty without concrete tile grid lines!
        m_staticInstances.push_back(makeStaticInst(
            MeshID::IceCave,
            Mat4::trs(si.caveCenter, si.caveYaw, 0.0f, 0.0f, {si.halfW * 2.0f, si.height, si.halfD * 2.0f}),
            {0.92f, 0.97f, 1.00f}, MaterialType::FabricSkin, 0.26f, 0.10f, 0.0f, true
        ));

        // Exact visual-matched walk-in Ice Cave Colliders!
        // Inner icy cavern spans X in [cx - 21 .. cx + 16], Z in [cz - 15 .. cz + 15], West entrance open for Z in [cz - 8.5 .. cz + 8.5], Y < floorY + 13.5
        const float cx = si.caveCenter.x;
        const float cz = si.caveCenter.z;
        const float y0 = baseY - 2.0f;
        const float yTop = baseY + si.height;
        // East back glacial wall
        addCollider({{cx + 15.5f, y0, cz - si.halfW}, {cx + si.halfD, yTop, cz + si.halfW}}, DistrictType::BeachCoast);
        // North glacial wall
        addCollider({{cx - si.halfD, y0, cz - si.halfW}, {cx + 16.0f, yTop, cz - 14.5f}}, DistrictType::BeachCoast);
        // South glacial wall
        addCollider({{cx - si.halfD, y0, cz + 14.5f}, {cx + 16.0f, yTop, cz + si.halfW}}, DistrictType::BeachCoast);
        // West entrance North & South ice pillars (leaving 17m wide arched mouth open!)
        addCollider({{cx - si.halfD, y0, cz - 14.5f}, {cx - 14.5f, yTop, cz - 8.4f}}, DistrictType::BeachCoast);
        addCollider({{cx - si.halfD, y0, cz + 8.4f},  {cx - 14.5f, yTop, cz + 14.5f}}, DistrictType::BeachCoast);
        // Upper Ice Cave Vault Ceiling above 13.5m height
        addCollider({{cx - si.halfD, si.floorY + 13.5f, cz - 15.0f}, {cx + 16.0f, yTop, cz + 15.0f}}, DistrictType::BeachCoast);

        BuildingInteriorBox iceInt{};
        iceInt.center    = si.caveCenter;
        iceInt.floorY    = baseY;
        iceInt.floorTopY = si.floorY;
        iceInt.roofY     = si.floorY + 14.5f;
        iceInt.halfW     = 20.5f;
        iceInt.halfD     = 14.5f;
        iceInt.maxRadius = 26.0f;
        iceInt.cosYaw    = 1.0f;
        iceInt.sinYaw    = 0.0f;
        m_allBuildingInteriors.push_back(iceInt);

        // Glowing Glacial Cyan Ice Lantern Crystals flanking the cavern entrance & interior walls!
        for (float side : {-1.0f, 1.0f}) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({cx - 19.5f, si.floorY + 5.8f, cz + side * 9.8f}, 0.0f, 0.0f, 0.0f, Vec3(2.8f)),
                {0.34f, 0.90f, 1.00f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.8f, false
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({cx + 4.0f, si.floorY + 7.5f, cz + side * 12.8f}, 0.0f, 0.0f, 0.0f, Vec3(2.4f)),
                {0.52f, 0.94f, 1.00f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.4f, false
            ));
        }

        // 2. Snow-Blanketed Alpine Pines & Towering Glacial Ice Spires across the Snow Island!
        for (int ti = 0; ti < 34; ++ti) {
            const float ang = (TWO_PI * float(ti)) / 34.0f + 0.11f;
            // Keep wide West entrance approach corridor completely clear!
            const float westDelta = std::abs(std::atan2(std::sin(ang - PI), std::cos(ang - PI)));
            if (westDelta < 0.38f) continue;
            const float rad = 52.0f + float(ti % 4) * 18.5f;
            const float tx = cx + std::cos(ang) * rad;
            const float tz = cz + std::sin(ang) * rad;
            const float gy = getGroundHeight(tx, tz);
            if (gy < 1.5f) continue;
            if ((ti % 3) != 0) {
                const float sc = 1.05f + 0.32f * float(ti % 4);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PineTrunk,
                    Mat4::trs({tx, gy - 0.35f, tz}, ang, 0.0f, 0.0f, Vec3(sc)),
                    {0.34f, 0.28f, 0.26f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true
                ));
                // Frosted snow-laden pine foliage!
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PineCanopy,
                    Mat4::trs({tx, gy - 0.35f, tz}, ang, 0.0f, 0.0f, Vec3(sc)),
                    {0.78f, 0.90f, 0.98f}, MaterialType::Foliage, 0.72f, 0.0f, 0.0f, true
                ));
            } else {
                // Crystalline blue-white glacial ice spire embedded in the snow ridges (RubbleChunk honors ice-blue tint!)
                const float bs = 2.6f + float(ti % 3) * 1.5f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::RubbleChunk,
                    Mat4::trs({tx, gy + bs * 0.25f, tz}, ang * 1.9f, 0.0f, 0.0f, {bs * 1.15f, bs * 1.65f, bs}),
                    {0.66f, 0.90f, 1.00f}, MaterialType::FabricSkin, 0.22f, 0.12f, 0.0f, true
                ));
            }
        }

        // 3. Floating Glacial Sea Icebergs dotting the icy strait between the Eastern coast and Snow Island!
        const Vec2 bergs[7] = {
            {845.0f,  42.0f}, {862.0f, 148.0f}, {836.0f, 196.0f},
            {905.0f, -68.0f}, {922.0f, 265.0f}, {1165.0f, 35.0f}, {828.0f, -18.0f}
        };
        for (int bi = 0; bi < 7; ++bi) {
            const float bs = 4.6f + float(bi % 3) * 2.4f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::RubbleChunk,
                Mat4::trs({bergs[bi].x, 0.45f, bergs[bi].y}, float(bi) * 1.1f, 0.0f, 0.0f, {bs * 1.75f, bs * 0.85f, bs * 1.45f}),
                {0.84f, 0.95f, 1.00f}, MaterialType::FabricSkin, 0.20f, 0.08f, 0.0f, true
            ));
        }
    }

    // Emit the Big Southern Rainforest Island ("Emerald Monsoon Isle"), Monumental Walk-In Jungle Palace,
    // 4 Mossy Glowing Leaf Shrines, Dense Tropical Rainforest Canopy & 14 Guarding Tiger Patrol Spawns!
    if (m_rainforestIsland.valid) {
        auto& ri = m_rainforestIsland;
        const float px = ri.palaceCenter.x;
        const float pz = ri.palaceCenter.z;
        const float baseY = std::max(8.2f, getGroundHeight(px, pz));
        ri.palaceCenter.y   = baseY;
        ri.floorY           = baseY + 0.14f;
        ri.doorPos          = {px, ri.floorY, pz - ri.halfD}; // North-facing grand palace doorway (-Z)!
        ri.interiorCenter   = {px, ri.floorY, pz};
        ri.kingTigerPos     = {px, ri.floorY + 0.65f, pz + 9.5f};

        // 1. Monumental Walk-In Golden-Jade & Mossy-Sandstone Jungle Palace (38m x 22m x 38m, facing North!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::JunglePalace,
            Mat4::trs(ri.palaceCenter, ri.palaceYaw, 0.0f, 0.0f, {ri.halfW * 2.0f, ri.height, ri.halfD * 2.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::FabricSkin, 0.56f, 0.14f, 0.0f, true
        ));

        // Exact visual-matched walk-in Jungle Palace Colliders!
        // Inner grand throne hall spans X in [px - 15.2 .. px + 15.2], Z in [pz - 16.0 .. pz + 15.2],
        // North doorway open for X in [px - 2.7 .. px + 2.7], Y < floorY + 6.2 once unlocked!
        const float y0 = baseY - 2.0f;
        const float yTop = baseY + ri.height;
        // South back throne wall
        addCollider({{px - ri.halfW, y0, pz + 15.2f}, {px + ri.halfW, yTop, pz + ri.halfD}}, DistrictType::BeachCoast);
        // West palace wall
        addCollider({{px - ri.halfW, y0, pz - ri.halfD}, {px - 15.2f, yTop, pz + ri.halfD}}, DistrictType::BeachCoast);
        // East palace wall
        addCollider({{px + 15.2f, y0, pz - ri.halfD}, {px + ri.halfW, yTop, pz + ri.halfD}}, DistrictType::BeachCoast);
        // North front wall West & East of the 5.4m doorway
        addCollider({{px - ri.halfW, y0, pz - ri.halfD}, {px - ri.doorHalfW, yTop, pz - 15.4f}}, DistrictType::BeachCoast);
        addCollider({{px + ri.doorHalfW, y0, pz - ri.halfD}, {px + ri.halfW, yTop, pz - 15.4f}}, DistrictType::BeachCoast);
        // North lintel above the doorway (Y >= floorY + 6.2)
        addCollider({{px - ri.doorHalfW, ri.floorY + ri.doorHeight, pz - ri.halfD}, {px + ri.doorHalfW, yTop, pz - 15.4f}}, DistrictType::BeachCoast);
        // Vaulted Palace Ceiling above 11.5m interior clearance
        addCollider({{px - 15.2f, ri.floorY + 11.5f, pz - 15.4f}, {px + 15.2f, yTop, pz + 15.2f}}, DistrictType::BeachCoast);
        // Sealed Palace Door Collider (disabled dynamically when player unlocks with 4 Glowing Leaves!)
        ri.doorColliderIdx = addCollider(
            {{px - ri.doorHalfW, y0, pz - ri.halfD - 0.35f}, {px + ri.doorHalfW, ri.floorY + ri.doorHeight, pz - 15.8f}},
            DistrictType::BeachCoast
        );

        BuildingInteriorBox palInt{};
        palInt.center    = ri.palaceCenter;
        palInt.floorY    = baseY;
        palInt.floorTopY = ri.floorY;
        palInt.roofY     = ri.floorY + 12.2f;
        palInt.halfW     = 16.0f;
        palInt.halfD     = 16.0f;
        palInt.maxRadius = 24.0f;
        palInt.cosYaw    = 1.0f;
        palInt.sinYaw    = 0.0f;
        m_allBuildingInteriors.push_back(palInt);

        // Glowing Emerald-Gold Jungle Temple Braziers flanking the grand North entrance & throne room columns!
        for (float side : {-1.0f, 1.0f}) {
            // Outer stone lotus torches flanking grand steps
            const float bx = px + side * 6.8f;
            const float bz = pz - ri.halfD - 5.2f;
            const float bgy = getGroundHeight(bx, bz);
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({bx, bgy, bz}, 0.0f, 0.0f, 0.0f, {1.15f, 3.6f, 1.15f}),
                {0.34f, 0.44f, 0.30f}, MaterialType::Concrete, 0.72f, 0.08f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({bx, bgy + 3.95f, bz}, 0.0f, 0.0f, 0.0f, Vec3(2.8f)),
                {0.22f, 1.00f, 0.56f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 7.2f, false
            ));
            // Inner golden-pink throne hall braziers lighting the Giant Pink King Tiger!
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({px + side * 8.5f, ri.floorY + 5.2f, pz + 4.5f}, 0.0f, 0.0f, 0.0f, Vec3(2.6f)),
                {1.00f, 0.42f, 0.76f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.8f, false
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({px + side * 8.5f, ri.floorY + 5.2f, pz - 7.5f}, 0.0f, 0.0f, 0.0f, Vec3(2.4f)),
                {1.00f, 0.78f, 0.22f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.4f, false
            ));
        }

        // 2. Place the 4 Scenic Mossy Leaf Shrines across the 4 quadrants of the Big Rainforest Island!
        const Vec2 leafOffsets[4] = {
            {-88.0f,  -22.0f}, // 0: Sunburst Canopy Leaf (West jungle ridge)
            { 92.0f,  -16.0f}, // 1: Monsoon Cliff Leaf (East emerald cliff overlook)
            { 18.0f,  106.0f}, // 2: Emerald Lagoon Leaf (South tropical beach promontory)
            {-66.0f,  -84.0f}  // 3: Ancient Banyan Leaf (Northwest misty rainforest grove)
        };
        for (int li = 0; li < 4; ++li) {
            const float lx = ri.islandCenter.x + leafOffsets[li].x;
            const float lz = ri.islandCenter.z + leafOffsets[li].y;
            const float lgy = std::max(1.4f, getGroundHeight(lx, lz));
            ri.leafPositions[li] = {lx, lgy + 1.35f, lz};
            // Mossy carved stone pedestal shrine under each Glowing Leaf
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({lx, lgy - 0.15f, lz}, float(li) * 0.8f, 0.0f, 0.0f, {1.45f, 1.05f, 1.45f}),
                {0.26f, 0.42f, 0.24f}, MaterialType::Concrete, 0.65f, 0.08f, 0.0f, true
            ));
        }

        // 3. Dense Lush Tropical Rainforest Canopy (~105 Trees, Tall Palms, Drooping Willows, Ferns & Mossy Boulders!)
        for (int ti = 0; ti < 108; ++ti) {
            const float ang = (TWO_PI * float(ti)) / 108.0f + float(ti % 7) * 0.041f;
            const float rad = 46.0f + float((ti * 29) % 94); // Dense rings from r=46m all the way to r=140m!
            const float tx = ri.islandCenter.x + std::cos(ang) * rad;
            const float tz = ri.islandCenter.z + std::sin(ang) * rad;
            // Keep Jungle Palace courtyard (r < 40m around palace), North landing trail, and Leaf Shrines clear!
            if (distanceXZ({tx, 0.0f, tz}, ri.palaceCenter) < 40.0f) continue;
            if (tz < ri.palaceCenter.z - 16.0f && std::abs(tx - ri.islandCenter.x) < 16.0f) continue;
            bool nearLeaf = false;
            for (int li = 0; li < 4; ++li) {
                if (distanceXZ({tx, 0.0f, tz}, ri.leafPositions[li]) < 9.5f) { nearLeaf = true; break; }
            }
            if (nearLeaf) continue;

            const float gy = getGroundHeight(tx, tz);
            if (gy < 1.1f) continue;
            const float sc = 1.05f + 0.42f * float(ti % 5);
            const int kind = ti % 5;
            if (kind == 0 || kind == 1) {
                // Towering Tropical Rainforest Palm
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmTrunk,
                    Mat4::trs({tx, gy - 0.25f, tz}, ang * 2.3f, 0.0f, 0.0f, Vec3(sc * 1.12f)),
                    {0.44f, 0.34f, 0.24f}, MaterialType::WoodMetal, 0.65f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmFronds,
                    Mat4::trs({tx, gy - 0.25f, tz}, ang * 2.3f, 0.0f, 0.0f, Vec3(sc * 1.12f)),
                    {0.14f, 0.56f, 0.20f}, MaterialType::Foliage, 0.52f, 0.0f, 0.0f, true
                ));
            } else if (kind == 2) {
                // Lush Drooping Rainforest Banyan / Willow
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::WillowTrunk,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 1.7f, 0.0f, 0.0f, Vec3(sc * 1.15f)),
                    {0.30f, 0.24f, 0.18f}, MaterialType::WoodMetal, 0.70f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::WillowCanopy,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 1.7f, 0.0f, 0.0f, Vec3(sc * 1.15f)),
                    {0.10f, 0.48f, 0.18f}, MaterialType::Foliage, 0.50f, 0.0f, 0.0f, true
                ));
            } else if (kind == 3) {
                // Giant Broad-Leaf Jungle Canopy Tree
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TreeTrunk,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 3.1f, 0.0f, 0.0f, Vec3(sc * 1.25f)),
                    {0.32f, 0.24f, 0.18f}, MaterialType::WoodMetal, 0.68f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TreeCanopy,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 3.1f, 0.0f, 0.0f, Vec3(sc * 1.25f)),
                    {0.12f, 0.52f, 0.16f}, MaterialType::Foliage, 0.48f, 0.0f, 0.0f, true
                ));
            } else {
                // Dense Rainforest Fern Bush + Mossy Wet Jungle Boulder
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::BushCluster,
                    Mat4::trs({tx, gy - 0.10f, tz}, ang, 0.0f, 0.0f, Vec3(sc * 1.35f)),
                    {0.14f, 0.54f, 0.20f}, MaterialType::Foliage, 0.46f, 0.0f, 0.0f, true
                ));
                const float bs = 1.6f + float(ti % 3) * 0.85f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CliffBoulder,
                    Mat4::trs({tx + 2.8f, gy - bs * 0.38f, tz - 2.2f}, ang * 2.1f, 0.0f, 0.0f, {bs * 1.2f, bs * 0.78f, bs}),
                    {0.24f, 0.36f, 0.22f}, MaterialType::Concrete, 0.52f, 0.04f, 0.0f, true
                ));
            }
        }

        // 4. Register 14 Guarding Rainforest Tiger patrol spawns across landing trail, palace steps & all 4 leaf shrines!
        ri.guardianTigerSpawns.clear();
        const Vec2 guardOffsets[14] = {
            {-14.0f, -34.0f}, { 14.0f, -34.0f}, // Flanking Jungle Palace grand entrance steps!
            {-28.0f, -20.0f}, { 28.0f, -20.0f}, // Palace courtyard flanks
            {-12.0f, -72.0f}, { 15.0f, -86.0f}, // Northern jungle beach approach trail
            {-76.0f, -18.0f}, {-96.0f, -30.0f}, // Guarding Sunburst Canopy Leaf
            { 82.0f, -12.0f}, {102.0f, -24.0f}, // Guarding Monsoon Cliff Leaf
            {  8.0f,  96.0f}, { 30.0f, 108.0f}, // Guarding Emerald Lagoon Leaf
            {-58.0f, -76.0f}, {-74.0f, -92.0f}  // Guarding Ancient Banyan Leaf
        };
        for (int gi = 0; gi < 14; ++gi) {
            const float gx = ri.islandCenter.x + guardOffsets[gi].x;
            const float gz = ri.islandCenter.z + guardOffsets[gi].y;
            const float ggy = std::max(1.2f, getGroundHeight(gx, gz));
            ri.guardianTigerSpawns.push_back({gx, ggy, gz});
        }
    }

    // Emit Offshore Northern Prehistoric Jungle Island ("Dinosaur Island" at +308, -896 right beside Volcano Island!):
    //   Monumental Central Giant Dino Skull Altar, 6 Fossil Bone Stone Cairns, Dense Prehistoric Jungle Canopy
    //   & 7 Free-Roaming Wild Prehistoric Dinosaurs!
    if (m_dinoIsland.valid) {
        auto& di = m_dinoIsland;
        const float sx = di.islandCenter.x;
        const float sz = di.islandCenter.z;
        const float baseY = std::max(7.2f, getGroundHeight(sx, sz));
        di.skullPos             = {sx, baseY, sz};
        di.skeletalDinoSpawnPos = {sx, std::max(7.2f, getGroundHeight(sx, sz + 14.5f)), sz + 14.5f};

        // 1. Monumental Giant Fossilized Dinosaur Skull Altar right in the center of Dinosaur Island (facing South +Z!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::DinoSkullAltar,
            Mat4::trs(di.skullPos, 0.0f, 0.0f, 0.0f, Vec3(1.15f)),
            {1.0f, 1.0f, 1.0f}, MaterialType::FabricSkin, 0.64f, 0.08f, 0.0f, true
        ));
        addCollider({{sx - 4.6f, baseY - 1.5f, sz - 4.6f}, {sx + 4.6f, baseY + 8.0f, sz + 4.6f}}, DistrictType::PineForest, false);

        // Glowing Prehistoric Emerald-Amber Torch Pillars framing the central Skull Clearing (leaving South +Z spawn clear!)
        for (int ti = 0; ti < 6; ++ti) {
            const float a = (TWO_PI * float(ti)) / 6.0f;
            const float tx = sx + std::cos(a) * 18.0f;
            const float tz = sz + std::sin(a) * 18.0f;
            const float ty = getGroundHeight(tx, tz);
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({tx, ty - 0.1f, tz}, a, 0.0f, 0.0f, {1.05f, 3.2f, 1.05f}),
                {0.28f, 0.36f, 0.24f}, MaterialType::Concrete, 0.74f, 0.06f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({tx, ty + 3.45f, tz}, 0.0f, 0.0f, 0.0f, Vec3(2.4f)),
                (ti % 2 == 0) ? Vec3{0.24f, 1.00f, 0.52f} : Vec3{1.00f, 0.74f, 0.18f},
                MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.8f, false
            ));
        }

        // 2. Place 6 Scenic Fossil Bone Stone Cairns across all 6 jungle landmarks of Dinosaur Island!
        const Vec2 boneOffsets[6] = {
            {-84.0f,   8.0f}, // 0: Volcano Overlook Femur (West ridge overlooking Mount GTIP!)
            {-64.0f, -66.0f}, // 1: Fern Grove Rib Bone (Northwest mossy fern hollow)
            {  6.0f, -92.0f}, // 2: Northern Crag Vertebra (North volcanic rocky ridge)
            { 74.0f, -58.0f}, // 3: Jungle Canopy Claw (Northeast banyan & palm crest)
            { 88.0f,  24.0f}, // 4: Eastern Lagoon Tibia (East sandy jungle cove)
            {-18.0f,  78.0f}  // 5: South Trail Jawbone (South rainforest landing ridge)
        };
        for (int bi = 0; bi < 6; ++bi) {
            const float bx = sx + boneOffsets[bi].x;
            const float bz = sz + boneOffsets[bi].y;
            const float bgy = std::max(1.4f, getGroundHeight(bx, bz));
            di.bonePositions[bi] = {bx, bgy + 1.45f, bz};
            // Mossy prehistoric fossil cairn pedestal under each glowing Dinosaur Bone
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({bx, bgy - 0.18f, bz}, float(bi) * 0.9f, 0.0f, 0.0f, {1.50f, 0.98f, 1.50f}),
                {0.34f, 0.40f, 0.28f}, MaterialType::Concrete, 0.70f, 0.06f, 0.0f, true
            ));
        }

        // 3. Dense Prehistoric Tropical Jungle Canopy (~96 Towering Palms, Giant Banyans, Broad-Leaf Trees, Ferns & Volcanic Rocks!)
        for (int ti = 0; ti < 96; ++ti) {
            const float ang = (TWO_PI * float(ti)) / 96.0f + float(ti % 7) * 0.037f;
            const float rad = 36.0f + float((ti * 23) % 84); // Lush canopy rings r=36m..120m!
            const float tx = sx + std::cos(ang) * rad;
            const float tz = sz + std::sin(ang) * rad;
            // Keep central Skull Clearing, West/South approach trails, and all 6 Bone Cairns clear!
            if (distanceXZ({tx, 0.0f, tz}, di.skullPos) < 30.0f) continue;
            if (tx < sx - 16.0f && std::abs(tz - sz) < 13.0f) continue;
            if (tz > sz + 16.0f && std::abs(tx - sx) < 13.0f) continue;
            bool nearBone = false;
            for (int bi = 0; bi < 6; ++bi) {
                if (distanceXZ({tx, 0.0f, tz}, di.bonePositions[bi]) < 8.5f) { nearBone = true; break; }
            }
            if (nearBone) continue;

            const float gy = getGroundHeight(tx, tz);
            if (gy < 1.1f) continue;
            const float sc = 1.08f + 0.44f * float(ti % 5);
            const int kind = ti % 5;
            if (kind == 0 || kind == 1) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmTrunk,
                    Mat4::trs({tx, gy - 0.25f, tz}, ang * 2.1f, 0.0f, 0.0f, Vec3(sc * 1.14f)),
                    {0.46f, 0.35f, 0.24f}, MaterialType::WoodMetal, 0.66f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PalmFronds,
                    Mat4::trs({tx, gy - 0.25f, tz}, ang * 2.1f, 0.0f, 0.0f, Vec3(sc * 1.14f)),
                    {0.16f, 0.58f, 0.22f}, MaterialType::Foliage, 0.52f, 0.0f, 0.0f, true
                ));
            } else if (kind == 2) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::WillowTrunk,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 1.6f, 0.0f, 0.0f, Vec3(sc * 1.16f)),
                    {0.32f, 0.25f, 0.18f}, MaterialType::WoodMetal, 0.70f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::WillowCanopy,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 1.6f, 0.0f, 0.0f, Vec3(sc * 1.16f)),
                    {0.12f, 0.50f, 0.18f}, MaterialType::Foliage, 0.50f, 0.0f, 0.0f, true
                ));
            } else if (kind == 3) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TreeTrunk,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 2.9f, 0.0f, 0.0f, Vec3(sc * 1.24f)),
                    {0.34f, 0.25f, 0.18f}, MaterialType::WoodMetal, 0.68f, 0.0f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TreeCanopy,
                    Mat4::trs({tx, gy - 0.30f, tz}, ang * 2.9f, 0.0f, 0.0f, Vec3(sc * 1.24f)),
                    {0.14f, 0.54f, 0.18f}, MaterialType::Foliage, 0.48f, 0.0f, 0.0f, true
                ));
            } else {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::BushCluster,
                    Mat4::trs({tx, gy - 0.10f, tz}, ang, 0.0f, 0.0f, Vec3(sc * 1.38f)),
                    {0.16f, 0.56f, 0.20f}, MaterialType::Foliage, 0.48f, 0.0f, 0.0f, true
                ));
                const float bs = 1.5f + float(ti % 3) * 0.80f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CliffBoulder,
                    Mat4::trs({tx + 2.6f, gy - bs * 0.36f, tz - 2.0f}, ang * 1.9f, 0.0f, 0.0f, {bs * 1.18f, bs * 0.82f, bs}),
                    {0.30f, 0.36f, 0.26f}, MaterialType::Concrete, 0.58f, 0.04f, 0.0f, true
                ));
            }
        }

        // 4. Register 7 Free-Roaming Prehistoric Dinosaurs across Dinosaur Island's lush jungle!
        struct IslandDinoSpec { AnimalSpecies sp; Vec2 off; float sc; };
        const IslandDinoSpec islandDinos[7] = {
            {AnimalSpecies::DinoTRex,          {-46.0f,  34.0f}, 1.08f},
            {AnimalSpecies::DinoTRex,          { 52.0f, -26.0f}, 1.04f},
            {AnimalSpecies::DinoTriceratops,   {-38.0f, -44.0f}, 1.06f},
            {AnimalSpecies::DinoTriceratops,   { 44.0f,  48.0f}, 1.02f},
            {AnimalSpecies::DinoTriceratops,   { 14.0f, -56.0f}, 1.05f},
            {AnimalSpecies::DinoBrachiosaurus, {-56.0f, -12.0f}, 1.06f},
            {AnimalSpecies::DinoBrachiosaurus, { 58.0f,  12.0f}, 1.04f}
        };
        for (const auto& ds : islandDinos) {
            const float dx = sx + ds.off.x;
            const float dz = sz + ds.off.y;
            const float dy = std::max(1.5f, getGroundHeight(dx, dz));
            m_animalSpawns.push_back(AnimalSpawn{
                ds.sp, {dx, dy, dz}, {dx, dy, dz}, 26.0f, ds.sc, false
            });
        }
    }

    // Emit Tall Climbable Whispering Pines Forest Radio Tower & Top-Deck Satellite Dish at (-228, -445)!
    if (m_radioTower.valid) {
        auto& rt = m_radioTower;
        const float rtx = rt.basePos.x;
        const float rtz = rt.basePos.z;
        const float baseY = std::max(GROUND_LEVEL + 2.0f, getGroundHeight(rtx, rtz));
        rt.basePos   = {rtx, baseY, rtz};
        rt.deckY     = baseY + 29.0f;
        rt.deckPos   = {rtx, rt.deckY, rtz};
        rt.ladderPos = {rtx, baseY, rtz + 3.45f};
        rt.dishPos   = {rtx, rt.deckY + 0.35f, rtz - 1.45f};

        // Concrete foundation pad beneath the tower base
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SidewalkBlock,
            Mat4::trs({rtx, baseY + 0.12f, rtz}, 0.0f, 0.0f, 0.0f, {9.2f, 0.35f, 9.2f}),
            {0.62f, 0.64f, 0.66f}, MaterialType::Concrete, 0.85f, 0.04f, 0.0f, true
        ));
        // Tall 32m Red-and-White Steel Lattice Radio Tower with climbable South ladder & top railed observation deck!
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RadioTower,
            Mat4::trs({rtx, baseY, rtz}, 0.0f, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::WoodMetal, 0.42f, 0.72f, 0.0f, true
        ));
        // Glowing red aviation warning beacon atop the tower spire + glowing cyan deck control console beacon!
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficSignalBulb,
            Mat4::trs({rtx, baseY + 32.8f, rtz}, 0.0f, 0.0f, 0.0f, Vec3(2.8f)),
            {1.00f, 0.12f, 0.10f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 8.2f, false
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficSignalBulb,
            Mat4::trs({rtx, rt.deckY + 1.35f, rtz + 1.2f}, 0.0f, 0.0f, 0.0f, Vec3(1.2f)),
            {0.16f, 0.96f, 1.00f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 5.5f, false
        ));
        // Tower corner steel leg colliders (keeps South ladder clear to climb & deck walkable!)
        for (float sx : {-2.6f, 2.6f}) {
            for (float sz : {-2.6f, 2.6f}) {
                addCollider({{rtx + sx - 0.55f, baseY - 1.0f, rtz + sz - 0.55f},
                             {rtx + sx + 0.55f, rt.deckY - 0.4f, rtz + sz + 0.55f}}, DistrictType::PineForest);
            }
        }
    }

    // Emit the Small Rainbow Temple (-560, 386), Rainbow Bridge (-560, 400) & Unreachable Floating Cloud City (-560, 620, 476)!
    if (m_cloudCity.valid) {
        auto& cc = m_cloudCity;
        const float tx = cc.templePos.x;
        const float tz = cc.templePos.z;
        const float tY = std::max(GROUND_LEVEL + 0.5f, getGroundHeight(tx, tz));
        cc.templePos     = {tx, tY, tz};
        cc.gemPos        = {tx, tY + 2.25f, tz};
        cc.teleporterPos = {tx, std::max(GROUND_LEVEL + 0.5f, getGroundHeight(tx, tz + 14.0f)) + 0.15f, tz + 14.0f};

        // 1. Small Open-Colonnade Rainbow Temple in the large grassy field!
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RainbowTemple,
            Mat4::trs({tx, tY - 0.12f, tz}, 0.0f, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::MarbleStorefront, 0.24f, 0.12f, 0.18f, true
        ));
        // 6 glowing rainbow-prism crystal orb finials ringing the temple courtyard
        const Vec3 rbCols[6] = {
            {1.00f, 0.16f, 0.20f}, {1.00f, 0.58f, 0.12f}, {1.00f, 0.94f, 0.18f},
            {0.18f, 0.96f, 0.36f}, {0.14f, 0.88f, 1.00f}, {0.76f, 0.26f, 1.00f}
        };
        for (int i = 0; i < 6; ++i) {
            const float a = (TWO_PI * float(i)) / 6.0f + PI / 6.0f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({tx + std::cos(a) * 4.25f, tY + 6.72f, tz + std::sin(a) * 4.25f}, 0.0f, 0.0f, 0.0f, Vec3(1.1f)),
                rbCols[i], MaterialType::EmissiveNeon, 0.12f, 0.0f, 6.2f, false
            ));
        }

        // 2. Floating Cloud City soaring high in the sky realm at (-560, 620, 476) — unreachable without the teleporter!
        // Uses smooth soft FabricSkin material (ZERO concrete grid lines!) so cumulus puffs look fluffy & pillowy!
        const Vec3 cCenter = cc.cloudCityCenter;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::CloudIsland,
            Mat4::trs(cCenter, 0.0f, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::FabricSkin, 0.92f, 0.0f, 0.24f, true
        ));
        // 4 floating satellite cumulus clouds framing the Cloud City skyline!
        const Vec3 satOff[4] = {{-56.0f, 7.0f, -12.0f}, {58.0f, 9.0f, 8.0f}, {-44.0f, 13.0f, 44.0f}, {48.0f, 5.0f, -34.0f}};
        const float satSc[4] = {0.32f, 0.36f, 0.28f, 0.30f};
        for (int s = 0; s < 4; ++s) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CloudIsland,
                Mat4::trs(cCenter + satOff[s], float(s) * 1.4f, 0.0f, 0.0f, {satSc[s], satSc[s] * 0.85f, satSc[s]}),
                {1.0f, 1.0f, 1.0f}, MaterialType::FabricSkin, 0.94f, 0.0f, 0.28f, false
            ));
        }

        // Grand Celestial Cloud Palace at the northern crown of the Floating Cloud City facing South (-Z) toward the Rainbow Bridge!
        m_staticInstances.push_back(makeStaticInst(
            MeshID::CloudCastle,
            Mat4::trs({cCenter.x, cc.cloudDeckY, cCenter.z + 24.0f}, PI, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::FabricSkin, 0.34f, 0.18f, 0.14f, true
        ));
        // 2 Flanking Mini Rainbow Sky-Pavilions overlooking the Pegasus promenade!
        for (float side : {-26.0f, 26.0f}) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::RainbowTemple,
                Mat4::trs({cCenter.x + side, cc.cloudDeckY, cCenter.z + 2.0f}, 0.0f, 0.0f, 0.0f, {0.62f, 0.62f, 0.62f}),
                {1.0f, 1.0f, 1.0f}, MaterialType::MarbleStorefront, 0.24f, 0.14f, 0.20f, true
            ));
        }
        // 8 Glowing Rainbow Promenade Lanterns lining the arrival walkway from the Rainbow Portal to the Cloud Palace!
        for (int p = 0; p < 4; ++p) {
            const float pz = cCenter.z - 30.0f + float(p) * 12.0f;
            for (float side : {-7.5f, 7.5f}) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CoasterPillar,
                    Mat4::trs({cCenter.x + side, cc.cloudDeckY, pz}, 0.0f, 0.0f, 0.0f, {0.42f, 4.4f, 0.42f}),
                    {0.96f, 0.96f, 0.99f}, MaterialType::MarbleStorefront, 0.24f, 0.15f, 0.0f, true
                ));
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs({cCenter.x + side, cc.cloudDeckY + 4.75f, pz}, 0.0f, 0.0f, 0.0f, Vec3(1.25f)),
                    rbCols[(p + (side > 0.0f ? 2 : 0)) % 6], MaterialType::EmissiveNeon, 0.10f, 0.0f, 6.8f, false
                ));
            }
        }

        // 4 Spacious Pegasus Sky-Promenade Spawn Positions atop the Floating Cloud City!
        cc.pegasusSpawns[0] = {cCenter.x - 13.0f, cc.cloudDeckY, cCenter.z - 10.0f};
        cc.pegasusSpawns[1] = {cCenter.x + 13.0f, cc.cloudDeckY, cCenter.z - 10.0f};
        cc.pegasusSpawns[2] = {cCenter.x - 15.0f, cc.cloudDeckY, cCenter.z +  6.0f};
        cc.pegasusSpawns[3] = {cCenter.x + 15.0f, cc.cloudDeckY, cCenter.z +  6.0f};
    }

    // Emit the Obsidian & Gold Cat Temple right next to the Rainbow Temple (-532, 386)
    // AND its Deep Underground Evil Kitten Chamber at (-532, -48, 386)!
    if (m_catTemple.valid) {
        auto& ct = m_catTemple;
        const float cx = ct.templePos.x;
        const float cz = ct.templePos.z;
        const float cY = std::max(GROUND_LEVEL + 0.5f, getGroundHeight(cx, cz));
        ct.surfaceY        = cY;
        ct.templePos       = {cx, cY, cz};
        ct.portalPos       = {cx, cY + 1.45f, cz};
        ct.chamberCenter   = {cx, ct.floorY, cz};
        ct.returnPortalPos = {cx, ct.floorY + 0.16f, cz + 16.0f};

        // 1. Surface Obsidian & Gold Cat Temple right beside the Rainbow Temple!
        m_staticInstances.push_back(makeStaticInst(
            MeshID::CatTemple,
            Mat4::trs({cx, cY - 0.12f, cz}, 0.0f, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f}),
            {1.0f, 1.0f, 1.0f}, MaterialType::MarbleStorefront, 0.28f, 0.32f, 0.22f, true
        ));
        // Blazing crimson rooftop cat-head eyes & violet corner shrine orbs!
        for (float sx : {-0.82f, 0.82f}) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({cx + sx, cY + 9.26f, cz + 1.98f}, 0.0f, 0.0f, 0.0f, Vec3(1.55f)),
                {1.00f, 0.10f, 0.14f}, MaterialType::EmissiveNeon, 0.10f, 0.0f, 8.5f, false
            ));
        }
        for (float sx : {-3.9f, 3.9f}) {
            for (float sz : {-3.9f, 3.9f}) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrafficSignalBulb,
                    Mat4::trs({cx + sx, cY + 6.72f, cz + sz}, 0.0f, 0.0f, 0.0f, Vec3(1.15f)),
                    {0.84f, 0.16f, 1.00f}, MaterialType::EmissiveNeon, 0.10f, 0.0f, 6.2f, false
                ));
            }
        }

        // 2. Deep Underground Evil Kitten Chamber (44m x 10.5m x 44m at y = -48m)!
        const float cw = 44.0f, ch = ct.ceilingH, cd = 44.0f;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::CatChamber,
            Mat4::trs(ct.chamberCenter, 0.0f, 0.0f, 0.0f, {cw, ch, cd}),
            {0.96f, 0.94f, 1.00f}, MaterialType::Concrete, 0.66f, 0.20f, 0.42f, false
        ));
        // 4 Exact Subterranean Perimeter Wall Colliders (strictly below ground at y = -48m!)
        const float bx0 = ct.chamberCenter.x - cw * 0.478f, bx1 = ct.chamberCenter.x + cw * 0.478f;
        const float bz0 = ct.chamberCenter.z - cd * 0.478f, bz1 = ct.chamberCenter.z + cd * 0.478f;
        addCollider(AABB{{bx0 - 1.5f, ct.floorY - 1.0f, bz0 - 1.5f}, {bx1 + 1.5f, ct.floorY + ch, bz0}}, DistrictType::IndustrialDocks, false);
        addCollider(AABB{{bx0 - 1.5f, ct.floorY - 1.0f, bz1}, {bx1 + 1.5f, ct.floorY + ch, bz1 + 1.5f}}, DistrictType::IndustrialDocks, false);
        addCollider(AABB{{bx0 - 1.5f, ct.floorY - 1.0f, bz0}, {bx0, ct.floorY + ch, bz1}}, DistrictType::IndustrialDocks, false);
        addCollider(AABB{{bx1, ct.floorY - 1.0f, bz0}, {bx1 + 1.5f, ct.floorY + ch, bz1}}, DistrictType::IndustrialDocks, false);
        // 8 Interior Pillar Colliders + North Demon Cat Throne Collider
        for (float px : {-0.30f, 0.30f}) {
            for (float pz : {-0.30f, -0.10f, 0.10f, 0.30f}) {
                const float wx = ct.chamberCenter.x + px * cw;
                const float wz = ct.chamberCenter.z + pz * cd;
                addCollider(AABB{{wx - 1.35f, ct.floorY, wz - 1.35f}, {wx + 1.35f, ct.floorY + ch, wz + 1.35f}}, DistrictType::IndustrialDocks, false);
            }
        }
        addCollider(AABB{{ct.chamberCenter.x - 6.2f, ct.floorY, ct.chamberCenter.z - 20.5f},
                         {ct.chamberCenter.x + 6.2f, ct.floorY + ch, ct.chamberCenter.z - 14.8f}}, DistrictType::IndustrialDocks, false);
        // Keep the Deep Underground Evil Kitten Chamber 100% dry during rainstorms!
        m_allBuildingInteriors.push_back(BuildingInteriorBox{
            ct.chamberCenter, ct.floorY - 1.0f, ct.floorY + 0.16f, ct.floorY + ch + 2.0f,
            cw * 0.50f, cd * 0.50f, std::sqrt(cw * cw + cd * cd) * 0.5f + 1.0f, 1.0f, 0.0f
        });
    }

    // Emit the Dramatic Forest Edge Dragon's Lair Cave at (-116, -376) with glowing volcanic fire braziers!
    if (m_dragonCave.valid) {
        const auto& dc = m_dragonCave;
        const float cw = dc.halfW * 2.0f; // 34.0m wide
        const float ch = 19.0f;           // 19.0m tall (11.0m inner cavern arch clearance!)
        const float cd = dc.halfD * 2.0f; // 34.0m deep
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SeaCave,
            Mat4::trs({dc.center.x, dc.floorY, dc.center.z}, dc.yaw, 0.0f, 0.0f, {cw, ch, cd}),
            {0.58f, 0.56f, 0.60f}, MaterialType::FabricSkin, 0.94f, 0.04f, 0.0f, true
        ));

        int32_t dCaveColFirst = -1, dCaveColCount = 0;
        addWalkInBuildingColliders(dc.center.x, dc.center.z, dc.floorY, cw, ch, cd, dc.yaw,
                                   DistrictType::PineForest, MeshID::SeaCave, dCaveColFirst, dCaveColCount);

        // Twin blazing volcanic fire braziers flanking the Dragon Cave mouth + glowing inner ember torches!
        for (float side : {-1.0f, 1.0f}) {
            // Outer stone brazier pedestals flanking the 21m wide cave mouth (cleanly clear of outer rock boulders!)
            float bx = dc.center.x + side * 10.6f;
            float bz = dc.mouthPos.z + 3.4f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({bx, dc.floorY, bz}, 0.0f, 0.0f, 0.0f, {1.15f, 2.3f, 1.15f}),
                {0.26f, 0.24f, 0.25f}, MaterialType::Concrete, 0.88f, 0.05f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({bx, dc.floorY + 2.65f, bz}, 0.0f, 0.0f, 0.0f, Vec3(4.2f)),
                {1.00f, 0.42f, 0.08f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 6.2f, false
            ));
            addCollider(AABB{{bx - 0.65f, dc.floorY - 1.0f, bz - 0.65f},
                             {bx + 0.65f, dc.floorY + 2.8f, bz + 0.65f}}, DistrictType::PineForest, false);
            // Inner cavern wall torches illuminating the resting Dragon!
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({dc.center.x + side * (cw * 0.22f), dc.floorY + ch * 0.36f, dc.center.z + cd * 0.06f},
                          0.0f, 0.0f, 0.0f, Vec3(2.8f)),
                {1.00f, 0.46f, 0.10f}, MaterialType::EmissiveNeon, 0.15f, 0.0f, 5.8f, false
            ));
        }
    }

    // Emit the Coastal Water Dragon Sea Grotto near the ocean surf with glowing aquamarine crystal beacons!
    if (m_waterDragonCave.valid) {
        const auto& wc = m_waterDragonCave;
        const float cw = wc.halfW * 2.0f; // 34.0m wide
        const float ch = 19.0f;           // 19.0m tall
        const float cd = wc.halfD * 2.0f; // 34.0m deep
        m_staticInstances.push_back(makeStaticInst(
            MeshID::SeaCave,
            Mat4::trs({wc.center.x, wc.floorY, wc.center.z}, wc.yaw, 0.0f, 0.0f, {cw, ch, cd}),
            {0.44f, 0.56f, 0.64f}, MaterialType::FabricSkin, 0.88f, 0.08f, 0.0f, true
        ));

        int32_t wCaveColFirst = -1, wCaveColCount = 0;
        addWalkInBuildingColliders(wc.center.x, wc.center.z, wc.floorY, cw, ch, cd, wc.yaw,
                                   DistrictType::BeachCoast, MeshID::SeaCave, wCaveColFirst, wCaveColCount);

        const float sinY = std::sin(wc.yaw);
        const float cosY = std::cos(wc.yaw);
        for (float side : {-1.0f, 1.0f}) {
            // Glowing electric-cyan coastal crystal pillars flanking the sea grotto mouth
            const float lx = side * 10.6f;
            const float lz = wc.halfD + 3.2f;
            const float bx = wc.center.x + lx * cosY + lz * sinY;
            const float bz = wc.center.z - lx * sinY + lz * cosY;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CoasterPillar,
                Mat4::trs({bx, wc.floorY, bz}, 0.0f, 0.0f, 0.0f, {1.10f, 2.4f, 1.10f}),
                {0.20f, 0.34f, 0.42f}, MaterialType::Concrete, 0.72f, 0.14f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({bx, wc.floorY + 2.75f, bz}, 0.0f, 0.0f, 0.0f, Vec3(4.2f)),
                {0.16f, 0.92f, 1.00f}, MaterialType::EmissiveNeon, 0.12f, 0.0f, 6.4f, false
            ));
            addCollider(AABB{{bx - 0.65f, wc.floorY - 1.0f, bz - 0.65f},
                             {bx + 0.65f, wc.floorY + 2.9f, bz + 0.65f}}, DistrictType::BeachCoast, false);
            // Luminous inner cavern sea-crystal lights illuminating the resting Water Dragon!
            const float ix = side * (cw * 0.22f);
            const float iz = cd * 0.06f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::TrafficSignalBulb,
                Mat4::trs({wc.center.x + ix * cosY + iz * sinY, wc.floorY + ch * 0.36f, wc.center.z - ix * sinY + iz * cosY},
                          0.0f, 0.0f, 0.0f, Vec3(2.8f)),
                {0.18f, 0.88f, 1.00f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 5.8f, false
            ));
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 6D2: Lush Underwater Tropical Coral Reefs (South Beach, West Coast & Harbor Shoals!)
    // ------------------------------------------------------------------------
    {
        struct ReefBelt { float x0, x1, zScanMin, zScanMax; int clusterCount; };
        const std::array<ReefBelt, 3> reefBelts = {{
            { 245.0f,  525.0f, 540.0f, 760.0f, 52 }, // South Beach Coral Reef (follows curved shoreline!)
            {-430.0f, -155.0f, 540.0f, 760.0f, 44 }, // Sunset Pier / West Coast Coral Reef!
            { -75.0f,  140.0f, 198.0f, 340.0f, 30 }  // Harbor Marina Sunlit Shoals (right beside the piers & boats!)
        }};
        const std::array<Vec3, 5> reefTints = {{
            {1.06f, 0.96f, 0.98f}, // Vibrant warm coral
            {0.96f, 1.06f, 1.02f}, // Turquoise-accent reef
            {1.08f, 1.02f, 0.90f}, // Sunlit amber-gold reef
            {1.02f, 0.92f, 1.08f}, // Magenta-violet reef
            {0.98f, 1.04f, 0.96f}  // Lush emerald kelp reef
        }};

        for (size_t bIdx = 0; bIdx < reefBelts.size(); ++bIdx) {
            const auto& belt = reefBelts[bIdx];
            int placed = 0;
            for (int i = 0; i < belt.clusterCount; ++i) {
                float u = (float(i) + rng.range(0.15f, 0.85f)) / float(belt.clusterCount);
                float rx = lerpf(belt.x0, belt.x1, u);
                // Scan seaward to locate crystal-clear shallow reef shelf (-0.85m to -3.60m water depth!)
                float targetDepth = rng.range(-3.20f, -1.05f);
                float bestZ = -1.0f;
                float bestY = -2.0f;
                float bestErr = 1e9f;
                for (float z = belt.zScanMin; z <= belt.zScanMax; z += 1.25f) {
                    float h = getGroundHeight(rx, z);
                    if (h <= -0.75f && h >= -4.85f) {
                        float err = std::abs(h - targetDepth);
                        if (err < bestErr) {
                            bestErr = err;
                            bestZ = z;
                            bestY = h;
                        }
                    }
                }
                if (bestZ < 0.0f) continue;

                float scXY = rng.range(1.15f, 1.95f);
                float scY  = rng.range(1.05f, 1.65f);
                // Keep tallest staghorn coral tips comfortably below the wave troughs (y <= -0.22m)!
                float maxSafeH = std::max(0.40f, (WATER_LEVEL - 0.24f - bestY) / 1.70f);
                scY = std::min(scY, maxSafeH);

                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CoralReefCluster,
                    Mat4::trs({rx, bestY - 0.06f, bestZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, {scXY, scY, scXY}),
                    reefTints[size_t(placed) % reefTints.size()], MaterialType::FabricSkin, 0.78f, 0.02f, 0.06f, false
                ));
                if (placed % 7 == 0) {
                    m_coralReefZones.push_back(CoralReefZone{{rx, bestY, bestZ}, 16.0f, bestY});
                }
                ++placed;
            }
        }
    }

    // Populate 24 Sunny Beach Umbrella & Shallow-Surf Swimmer Spots across BOTH sandy beaches!
    {
        const std::array<Vec3, 7> umbrellaPalette = {{
            {0.96f, 0.28f, 0.24f}, // Coral Red
            {0.14f, 0.84f, 0.82f}, // Turquoise
            {0.98f, 0.82f, 0.16f}, // Sunny Yellow
            {0.18f, 0.46f, 0.96f}, // Cobalt Blue
            {0.98f, 0.52f, 0.14f}, // Tangerine
            {0.18f, 0.80f, 0.44f}, // Emerald
            {0.96f, 0.26f, 0.64f}  // Hot Pink
        }};

        auto addBeachSpotAtX = [&](float bx, float zStart, float zEnd, size_t colorIdx) {
            float bestDryZ = -1.0f;
            float bestDryY = 1.15f;
            float bestDryErr = 1e9f;
            for (float z = zStart; z <= zEnd; z += 1.0f) {
                if ((sampleFeatureMask(bx, z) & (2u | 4u)) != 0u) continue;
                float h = getGroundHeight(bx, z);
                if (h >= 0.55f && h <= 1.85f) {
                    float err = std::abs(h - 1.15f);
                    if (err < bestDryErr) {
                        bestDryErr = err;
                        bestDryZ = z;
                        bestDryY = h;
                    }
                }
            }
            if (bestDryZ < 0.0f) return;

            // Find nearby shallow ocean surf spot (~ -0.65m water depth) directly seaward (+Z)
            float bestSwimZ = bestDryZ + 18.0f;
            float bestSwimErr = 1e9f;
            for (float zs = bestDryZ + 2.0f; zs <= bestDryZ + 48.0f; zs += 1.0f) {
                float hs = getGroundHeight(bx, zs);
                if (hs <= -0.30f && hs >= -1.45f) {
                    float err = std::abs(hs - (-0.65f));
                    if (err < bestSwimErr) {
                        bestSwimErr = err;
                        bestSwimZ = zs;
                    }
                }
            }

            if (m_waterDragonCave.valid &&
                distanceSqXZ({bx, 0.0f, bestDryZ}, m_waterDragonCave.center) < 34.0f * 34.0f) {
                return;
            }
            BeachSpot spot;
            spot.umbrellaPos = {bx, bestDryY, bestDryZ};
            spot.swimPos     = {bx + rng.range(-2.4f, 2.4f), WATER_LEVEL, bestSwimZ};
            spot.yaw         = rng.range(-0.35f, 0.35f);
            spot.color       = umbrellaPalette[colorIdx % umbrellaPalette.size()];
            spot.hasUmbrella = true;
            m_beachSpots.push_back(spot);
        };

        size_t colorIdx = 0;
        // 1. South Beach Oceanfront (15 spots: x from 245 to 497 every 18m — follows curved coastline!)
        for (int i = 0; i < 15; ++i) {
            float bx = 245.0f + float(i) * 18.0f;
            addBeachSpotAtX(bx, 535.0f, 735.0f, colorIdx++);
        }
        // 2. Sunset Pier / Amusement Park Beach (9 spots: x from -340 to -170, clear of Sunset Pier x=-256!)
        const std::array<float, 9> pierBeachXs = {
            -340.0f, -320.0f, -300.0f, -280.0f, -234.0f, -216.0f, -198.0f, -182.0f, -168.0f
        };
        for (float bx : pierBeachXs) {
            addBeachSpotAtX(bx, 535.0f, 735.0f, colorIdx++);
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 6D2b: Stratified Coastal & Inland Cliff-Base Rock Debris & Talus Boulders!
    //   1) Frames every Sea Cave shoulder/base & Sunset Pier beach abutment with natural
    //      stratified coastal boulders & scree while keeping cave mouths 100% open!
    //   2) Dedicated Coastal Cliff-Base Talus Pass (South Beach, West Coast & East Headlands)
    //      + Balanced Inland Hillside Cliff-Base Pass (Zoo cliff, Residential Hills, Forest ridges)!
    // ------------------------------------------------------------------------
    {
        auto isNearClearZone = [&](float rx, float rz) -> bool {
            if ((sampleFeatureMask(rx, rz) & (2u | 8u)) != 0u) return true; // Paved roads & forest dirt trails
            if (pointOnPier(rx, rz) || sampleExtraPier(rx, rz)) return true;
            // Keep Amusement Park, Zoo interior, Central Park, Graveyard, Beach Bar, Sunset Pier & Building interiors clear
            if (rx > -356.0f && rx < -160.0f && rz > 466.0f && rz < 586.0f) return true;
            if (std::abs(rx - (-256.0f)) < 11.5f && rz > 576.0f) return true;
            if (rx >  156.0f && rx <  348.0f && rz > -276.0f && rz <  -82.0f) return true;
            if (rx >  -82.0f && rx <   34.0f && rz > -646.0f && rz < -552.0f) return true; // Back-Forest Dino Zoo!
            if (rx > -210.0f && rx < -78.0f && rz > -138.0f && rz < -6.0f) return true;
            if (rx > -366.0f && rx < -270.0f && rz > -320.0f && rz < -240.0f) return true;
            if (m_beachBar.valid && distanceSqXZ({rx, 0.0f, rz}, m_beachBar.center) < 9.8f * 9.8f) return true;
            for (const auto& ib : m_allBuildingInteriors) {
                float clearR = ib.maxRadius + 1.4f;
                if (distanceSqXZ({rx, 0.0f, rz}, ib.center) < clearR * clearR) return true;
            }
            for (const auto& sc : m_seaCaves) {
                if (distanceSqXZ({rx, 0.0f, rz}, sc.mouthPos) < 13.5f * 13.5f) return true;
                if (distanceSqXZ({rx, 0.0f, rz}, sc.center) < 12.5f * 12.5f) return true;
            }
            if (m_dragonCave.valid) {
                if (distanceSqXZ({rx, 0.0f, rz}, m_dragonCave.mouthPos) < 16.0f * 16.0f) return true;
                if (distanceSqXZ({rx, 0.0f, rz}, m_dragonCave.center) < 18.0f * 18.0f) return true;
            }
            if (m_waterDragonCave.valid) {
                if (distanceSqXZ({rx, 0.0f, rz}, m_waterDragonCave.mouthPos) < 16.0f * 16.0f) return true;
                if (distanceSqXZ({rx, 0.0f, rz}, m_waterDragonCave.center) < 19.0f * 19.0f) return true;
            }
            for (const auto& bs : m_beachSpots) {
                if (distanceSqXZ({rx, 0.0f, rz}, bs.umbrellaPos) < 4.5f * 4.5f) return true;
            }
            return false;
        };

        auto emitRockBoulder = [&](float rx, float rz, float scX, float scY, float scZ, float yaw, bool addCol) {
            float gy = getGroundHeight(rx, rz);
            if (gy < -0.55f) return;
            Vec3 gn = getGroundNormal(rx, rz);
            float pitch = clampf(gn.z * 0.28f + rng.range(-0.10f, 0.10f), -0.32f, 0.32f);
            float roll  = clampf(-gn.x * 0.28f + rng.range(-0.10f, 0.10f), -0.32f, 0.32f);
            float sink  = 0.45f * scY;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CliffBoulder,
                Mat4::trs({rx, gy - sink, rz}, yaw, pitch, roll, {scX, scY, scZ}),
                {1.0f, 1.0f, 1.0f}, MaterialType::Concrete, 0.88f, 0.02f, 0.0f, true
            ));
            if (addCol && scX >= 0.65f) {
                float rCol = std::max(scX, scZ) * 1.15f;
                addCollider(AABB{{rx - rCol, gy - 1.0f, rz - rCol}, {rx + rCol, gy + scY * 1.75f, rz + rCol}},
                            DistrictType::BeachCoast, false);
            }
        };

        auto emitRockDebris = [&](float rx, float rz, float scXZ, float scY, float yaw) {
            float gy = getGroundHeight(rx, rz);
            if (gy < -0.45f) return;
            Vec3 gn = getGroundNormal(rx, rz);
            float pitch = clampf(gn.z * 0.48f, -0.38f, 0.38f);
            float roll  = clampf(-gn.x * 0.48f, -0.38f, 0.38f);
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CliffDebrisCluster,
                Mat4::trs({rx, gy - 0.18f * scY, rz}, yaw, pitch, roll, {scXZ, scY, scXZ}),
                {1.0f, 1.0f, 1.0f}, MaterialType::Concrete, 0.90f, 0.02f, 0.0f, true
            ));
        };

        // 1. Frame all 4 Coastal Sea Cave toes, Beach Bar bluff toe & Sunset Pier wing-walls with natural boulders & scree!
        for (const auto& sc : m_seaCaves) {
            const float cY = std::cos(sc.yaw), sY = std::sin(sc.yaw);
            for (float side : {-1.0f, 1.0f}) {
                for (int k = 0; k < 4; ++k) {
                    float lx = side * (11.2f + float(k) * 3.8f + rng.range(-0.8f, 0.8f));
                    float lz = 10.5f + float(k) * 2.8f + rng.range(-1.0f, 1.0f);
                    float wx = sc.center.x + cY * lx + sY * lz;
                    float wz = sc.center.z - sY * lx + cY * lz;
                    if (getGroundHeight(wx, wz) > sc.floorY + 3.8f) continue; // Keep boulders strictly at cliff base!
                    float scB = (k < 2) ? rng.range(1.05f, 1.45f) : rng.range(0.75f, 1.15f);
                    emitRockBoulder(wx, wz, scB * rng.range(0.95f, 1.25f), scB * rng.range(0.85f, 1.20f), scB,
                                    rng.range(0.0f, TWO_PI), true);
                }
                for (int d = 0; d < 3; ++d) {
                    float lx = side * (10.5f + float(d) * 5.0f + rng.range(-1.2f, 1.2f));
                    float lz = 13.5f + float(d) * 3.2f + rng.range(-1.2f, 1.2f);
                    float wx = sc.center.x + cY * lx + sY * lz;
                    float wz = sc.center.z - sY * lx + cY * lz;
                    if (getGroundHeight(wx, wz) > sc.floorY + 3.5f) continue;
                    emitRockDebris(wx, wz, rng.range(0.85f, 1.35f), rng.range(0.80f, 1.20f), rng.range(0.0f, TWO_PI));
                }
            }
        }
        // Tuck fallen talus rock debris along the steep bluff toe directly behind the Sunset Tiki Beach Bar!
        if (m_beachBar.valid) {
            for (int k = 0; k < 6; ++k) {
                float u = float(k) / 5.0f;
                float wx = lerpf(m_beachBar.center.x - 24.0f, m_beachBar.center.x + 24.0f, u) + rng.range(-1.5f, 1.5f);
                float wz = m_beachBar.center.z - 12.2f + rng.range(-1.2f, 1.2f);
                float gy = getGroundHeight(wx, wz);
                if (gy > m_beachBar.padY - 0.5f && gy < m_beachBar.padY + 4.5f) {
                    emitRockBoulder(wx, wz, rng.range(0.80f, 1.25f), rng.range(0.70f, 1.10f), rng.range(0.80f, 1.20f),
                                    rng.range(0.0f, TWO_PI), true);
                    emitRockDebris(wx + rng.range(-2.2f, 2.2f), wz + 2.4f, rng.range(0.85f, 1.30f),
                                   rng.range(0.75f, 1.15f), rng.range(0.0f, TWO_PI));
                }
            }
        }
        // Natural coastal rock rip-rap revetment boulders flanking the Sunset Pier approach wing-walls!
        for (float side : {-1.0f, 1.0f}) {
            for (int k = 0; k < 4; ++k) {
                float wx = -256.0f + side * (11.8f + float(k) * 3.6f);
                float wz = 585.0f + float(k) * 5.0f + rng.range(-1.2f, 1.2f);
                emitRockBoulder(wx, wz, rng.range(0.75f, 1.20f), rng.range(0.70f, 1.05f), rng.range(0.75f, 1.15f),
                                rng.range(0.0f, TWO_PI), true);
                emitRockDebris(wx + side * 2.5f, wz + 2.8f, rng.range(0.80f, 1.20f), rng.range(0.75f, 1.10f),
                               rng.range(0.0f, TWO_PI));
            }
        }
        // Rugged volcanic basalt boulder ring & scree apron around the offshore Northern Volcanic Island!
        if (m_volcano.valid) {
            for (int k = 0; k < 22; ++k) {
                const float ang = (TWO_PI * float(k)) / 22.0f + rng.range(-0.10f, 0.10f);
                const float coastR = 86.0f
                                   + std::sin(ang * 3.0f + 0.45f) * 9.0f
                                   + std::cos(ang * 5.0f - 0.72f) * 6.0f;
                const float r = coastR - rng.range(4.0f, 16.0f);
                const float wx = m_volcano.center.x + std::cos(ang) * r;
                const float wz = m_volcano.center.z + std::sin(ang) * r;
                if (distanceXZ({wx, 0.0f, wz}, m_volcano.caveMouthPos) < 18.0f ||
                    distanceXZ({wx, 0.0f, wz}, m_volcano.caveCenter) < 18.0f) continue;
                const float gy = getGroundHeight(wx, wz);
                if (gy < 0.2f) continue;
                const float scB = rng.range(1.35f, 2.55f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::CliffBoulder,
                    Mat4::trs({wx, gy - 0.45f * scB, wz}, rng.range(0.0f, TWO_PI), rng.range(-0.2f, 0.2f), rng.range(-0.2f, 0.2f),
                              {scB * rng.range(0.9f, 1.3f), scB * rng.range(0.85f, 1.25f), scB}),
                    {0.24f, 0.22f, 0.23f}, MaterialType::Concrete, 0.90f, 0.04f, 0.0f, true
                ));
            }
        }

        // 2. Balanced Two-Zone Cliff-Base Talus & Rock Debris Scatter (Coastal Cliffs + Inland Hillside Cliffs!)
        int coastBoulders = 0, coastDebris = 0;
        int inlandBoulders = 0, inlandDebris = 0;
        constexpr int kMaxCoastBoulders  = 420, kMaxCoastDebris  = 520;
        constexpr int kMaxInlandBoulders = 200, kMaxInlandDebris = 260;

        auto probeCliffAt = [&](float rx, float rz, bool coastalOnly) {
            bool nearQuay = (rx > -135.0f && rx < 205.0f && rz > 160.0f && rz < 420.0f) ||
                            (rx > 175.0f && rx < 470.0f && rz > 215.0f && rz < 362.0f);
            if (nearQuay) return;

            float sd = evaluateSolidLandSignedDist(rx, rz);
            bool isCoastal = (sd >= -3.0f && sd <= 68.0f);
            if (coastalOnly != isCoastal) return;

            float gy = getGroundHeight(rx, rz);
            if (gy < -0.25f || gy > 62.0f) return;

            Vec3 gn = getGroundNormal(rx, rz);
            float localSlope = std::sqrt(gn.x * gn.x + gn.z * gn.z) / std::max(gn.y, 0.05f);
            if (localSlope > (isCoastal ? 0.78f : 0.56f)) return;

            float maxRise = 0.0f;
            float bestCliffSlope = 0.0f;
            Vec2 bestCliffDir{0.0f, -1.0f};
            for (int dirIdx = 0; dirIdx < 8; ++dirIdx) {
                float a = float(dirIdx) * (TWO_PI / 8.0f);
                float dx = std::cos(a), dz = std::sin(a);
                float hMid = getGroundHeight(rx + dx * 6.5f, rz + dz * 6.5f);
                float hFar = getGroundHeight(rx + dx * 13.5f, rz + dz * 13.5f);
                float rise = std::max(hMid - gy, hFar - gy);
                if (rise > maxRise) {
                    maxRise = rise;
                    Vec3 cn = getGroundNormal(rx + dx * 7.5f, rz + dz * 7.5f);
                    bestCliffSlope = std::sqrt(cn.x * cn.x + cn.z * cn.z) / std::max(cn.y, 0.05f);
                    bestCliffDir = {dx, dz};
                }
            }

            float minRise = isCoastal ? 3.0f : 4.6f;
            float minSlope = isCoastal ? 0.32f : 0.44f;
            if (maxRise < minRise || bestCliffSlope < minSlope) return;
            if (isNearClearZone(rx, rz)) return;

            int& bCnt = isCoastal ? coastBoulders : inlandBoulders;
            int& dCnt = isCoastal ? coastDebris   : inlandDebris;
            int  bCap = isCoastal ? kMaxCoastBoulders : kMaxInlandBoulders;
            int  dCap = isCoastal ? kMaxCoastDebris   : kMaxInlandDebris;

            if (bCnt < bCap && rng.next01() < (isCoastal ? 0.84f : 0.65f)) {
                float bx = rx + bestCliffDir.x * rng.range(1.0f, 3.0f);
                float bz = rz + bestCliffDir.y * rng.range(1.0f, 3.0f);
                if (!isNearClearZone(bx, bz)) {
                    float sc = rng.range(0.75f, 1.55f) * clampf(maxRise / 9.0f, 0.85f, 1.45f);
                    emitRockBoulder(bx, bz, sc * rng.range(0.90f, 1.25f), sc * rng.range(0.85f, 1.25f),
                                    sc * rng.range(0.90f, 1.20f), rng.range(0.0f, TWO_PI), true);
                    ++bCnt;
                }
            }
            if (dCnt < dCap && rng.next01() < (isCoastal ? 0.90f : 0.78f)) {
                float tx = rx - bestCliffDir.x * rng.range(0.5f, 4.8f) + rng.range(-2.2f, 2.2f);
                float tz = rz - bestCliffDir.y * rng.range(0.5f, 4.8f) + rng.range(-2.2f, 2.2f);
                if (!isNearClearZone(tx, tz)) {
                    emitRockDebris(tx, tz, rng.range(0.85f, 1.55f), rng.range(0.80f, 1.30f), rng.range(0.0f, TWO_PI));
                    ++dCnt;
                }
            }
        };

        // Pass A: Coastal Cliffs (South-to-North so South Beach, Sunset Coast, West & East Cliffs get full priority!)
        for (float gz = 685.0f; gz >= -685.0f; gz -= 10.5f) {
            for (float gx = -715.0f; gx <= 715.0f; gx += 10.5f) {
                if (coastBoulders >= kMaxCoastBoulders && coastDebris >= kMaxCoastDebris) break;
                probeCliffAt(gx + rng.range(-3.2f, 3.2f), gz + rng.range(-3.2f, 3.2f), true);
            }
        }
        // Pass B: Inland Hillside Cliffs (Zoo cliff wall, Residential Hills, Northern Forest bluffs)
        for (float gz = 420.0f; gz >= -620.0f; gz -= 14.0f) {
            for (float gx = -620.0f; gx <= 620.0f; gx += 14.0f) {
                if (inlandBoulders >= kMaxInlandBoulders && inlandDebris >= kMaxInlandDebris) break;
                probeCliffAt(gx + rng.range(-4.0f, 4.0f), gz + rng.range(-4.0f, 4.0f), false);
            }
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 6D3: Emerald Central Park Elevator Pavilion & Large Underground Command Base!
    // ------------------------------------------------------------------------
    if (m_undergroundBase.valid) {
        const auto& ub = m_undergroundBase;
        // 1. Glass-and-Steel Surface Elevator Pavilion right along the Central Park East Walkway (-126, centralParkY, -72)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::ParkElevatorPavilion,
            Mat4::trs(ub.elevatorPos, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
            {0.96f, 0.98f, 1.00f}, MaterialType::WoodMetal, 0.30f, 0.65f, 0.45f, true
        ));
        // Exact surface pavilion side/rear walls + roof canopy (front South +Z doorway wide open!)
        addCollider(AABB{{ub.elevatorPos.x - 2.18f, ub.surfaceY - 1.0f, ub.elevatorPos.z - 2.18f},
                         {ub.elevatorPos.x + 2.18f, ub.surfaceY + 4.72f, ub.elevatorPos.z - 1.94f}}, DistrictType::CentralPark, false);
        addCollider(AABB{{ub.elevatorPos.x - 2.18f, ub.surfaceY - 1.0f, ub.elevatorPos.z - 2.05f},
                         {ub.elevatorPos.x - 1.94f, ub.surfaceY + 4.72f, ub.elevatorPos.z + 2.05f}}, DistrictType::CentralPark, false);
        addCollider(AABB{{ub.elevatorPos.x + 1.94f, ub.surfaceY - 1.0f, ub.elevatorPos.z - 2.05f},
                         {ub.elevatorPos.x + 2.18f, ub.surfaceY + 4.72f, ub.elevatorPos.z + 2.05f}}, DistrictType::CentralPark, false);
        addCollider(AABB{{ub.elevatorPos.x - 2.65f, ub.surfaceY + 3.65f, ub.elevatorPos.z - 2.65f},
                         {ub.elevatorPos.x + 2.65f, ub.surfaceY + 4.72f, ub.elevatorPos.z + 2.65f}}, DistrictType::CentralPark, false);
        // Glowing cyan rooftop elevator beacon bulb
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficSignalBulb,
            Mat4::trs({ub.elevatorPos.x, ub.surfaceY + 4.95f, ub.elevatorPos.z}, 0.0f, 0.0f, 0.0f, Vec3(2.4f)),
            {0.16f, 0.96f, 1.00f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 5.2f, false
        ));

        // 2. Massive 54m x 10.2m x 44m Secret Underground Command Base directly underneath Emerald Central Park!
        const float bw = 54.0f, bh = ub.ceilingH, bd = 44.0f;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::UndergroundBase,
            Mat4::trs(ub.baseCenter, 0.0f, 0.0f, 0.0f, {bw, bh, bd}),
            {0.96f, 0.98f, 1.00f}, MaterialType::Concrete, 0.62f, 0.24f, 0.55f, false
        ));
        // 4 Exact Underground Bunker Perimeter Wall Colliders (visual inner walls at +/-0.48, strictly below ground!)
        const float bx0 = ub.baseCenter.x - bw * 0.480f, bx1 = ub.baseCenter.x + bw * 0.480f;
        const float bz0 = ub.baseCenter.z - bd * 0.480f, bz1 = ub.baseCenter.z + bd * 0.480f;
        addCollider(AABB{{bx0 - 1.4f, ub.baseFloorY - 1.0f, bz0 - 1.4f}, {bx1 + 1.4f, ub.baseFloorY + bh, bz0}}, DistrictType::CentralPark, false);
        addCollider(AABB{{bx0 - 1.4f, ub.baseFloorY - 1.0f, bz1}, {bx1 + 1.4f, ub.baseFloorY + bh, bz1 + 1.4f}}, DistrictType::CentralPark, false);
        addCollider(AABB{{bx0 - 1.4f, ub.baseFloorY - 1.0f, bz0}, {bx0, ub.baseFloorY + bh, bz1}}, DistrictType::CentralPark, false);
        addCollider(AABB{{bx1, ub.baseFloorY - 1.0f, bz0}, {bx1 + 1.4f, ub.baseFloorY + bh, bz1}}, DistrictType::CentralPark, false);

        // Exact Underground Trophy Hall Showcase Colliders (14 museum trophy cases matching buildUndergroundBase()!)
        const float kCaseNormX[7] = {-0.40f, -0.29f, -0.18f, -0.07f, 0.04f, 0.15f, 0.26f};
        const float kCaseNormZ[2] = {-0.30f,  0.30f};
        for (float czNorm : kCaseNormZ) {
            for (float cxNorm : kCaseNormX) {
                const float wx = ub.baseCenter.x + cxNorm * bw;
                const float wz = ub.baseCenter.z + czNorm * bd;
                addCollider(AABB{{wx - 1.72f, ub.baseFloorY, wz - 1.76f},
                                 {wx + 1.72f, ub.baseFloorY + 5.35f, wz + 1.76f}}, DistrictType::CentralPark, false);
            }
        }

        // Keep Underground Base 100% dry during rainstorms!
        m_allBuildingInteriors.push_back(BuildingInteriorBox{
            ub.baseCenter, ub.baseFloorY - 1.0f, ub.baseFloorY + 0.16f, ub.baseFloorY + bh + 2.0f,
            bw * 0.50f, bd * 0.50f, std::sqrt(bw * bw + bd * bd) * 0.5f + 1.0f, 1.0f, 0.0f
        });
    }

    // ------------------------------------------------------------------------
    // PHASE 6E: GTIP Express Delivery Depot Kiosk (13.8, 14.0) &
    //           Zoo Ranger Dispatch Kiosk (239.5, -84.0)
    // ------------------------------------------------------------------------
    {
        // 1. GTIP Express Delivery Depot Kiosk on open Downtown corner plaza near Player Spawn (0, 12)
        const float dkX = 13.8f;
        const float dkZ = 14.0f;
        const float ky  = getGroundHeight(dkX, dkZ);
        const float vy  = getGroundHeight(6.2f, 14.0f);

        m_staticInstances.push_back(makeStaticInst(
            MeshID::DeliveryKiosk,
            Mat4::trs({dkX, ky, dkZ}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
            {0.98f, 0.78f, 0.34f}, MaterialType::WoodMetal, 0.44f, 0.24f, 0.28f, true
        ));
        // Compact physical collider on kiosk core (leaves full counter & walkway clear!)
        addCollider(AABB{{dkX - 1.25f, ky - 1.0f, dkZ - 1.25f}, {dkX + 1.25f, ky + 3.2f, dkZ + 1.25f}}, DistrictType::Downtown, false);

        // 2 stacked DeliveryPackage props sitting neatly beside the Delivery Kiosk
        const float pkgY = getGroundHeight(14.2f, 16.0f);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::DeliveryPackage,
            Mat4::trs({14.2f, pkgY, 16.0f}, 0.24f, 0.0f, 0.0f, Vec3(1.0f)),
            {0.88f, 0.72f, 0.48f}, MaterialType::WoodMetal, 0.76f, 0.04f, 0.0f, true
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::DeliveryPackage,
            Mat4::trs({14.15f, pkgY + 0.56f, 16.05f}, -0.32f, 0.0f, 0.0f, Vec3(0.86f)),
            {0.84f, 0.66f, 0.42f}, MaterialType::WoodMetal, 0.76f, 0.04f, 0.0f, true
        ));
        // Glowing warm amber neon beacon bulb above the Delivery Kiosk awning
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficSignalBulb,
            Mat4::trs({dkX, ky + 3.65f, dkZ}, 0.0f, 0.0f, 0.0f, {2.2f, 2.2f, 2.2f}),
            {1.00f, 0.72f, 0.14f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.6f, false
        ));
        m_streetLamps.push_back(StreetLampInfo{{dkX, ky + 3.85f, dkZ}, -HALF_PI});

        m_deliveryDepot.valid       = true;
        m_deliveryDepot.kioskPos    = {dkX, ky, dkZ};
        m_deliveryDepot.vanSpawnPos = {6.2f, vy, 14.0f};
        m_deliveryDepot.vanYaw      = PI;

        auto pushDropPoint = [&](float x, float z, const char* label) {
            float dy = getGroundHeight(x, z);
            m_deliveryDepot.dropPoints.push_back(DeliveryDropPoint{{x, dy, z}, label});
        };
        // 18 Curated City-Wide Delivery Drop Points on verified open curb/plaza coordinates
        pushDropPoint(-108.0f,  131.0f, "Police HQ Front Plaza");
        pushDropPoint(  36.0f, -157.5f, "General Hospital ER Plaza");
        pushDropPoint( -36.0f, -158.0f, "Grand Royal Hotel & Casino");
        pushDropPoint(-144.0f,  -65.5f, "Emerald Central Park Fountain");
        pushDropPoint( 252.0f,  -79.0f, "Grand Theft City Zoo Gate");
        pushDropPoint(-268.0f,  466.0f, "Sunset Pier Amusement Park Entrance");
        pushDropPoint( 380.0f,  588.5f, "Sunset Tiki Beach Bar");
        pushDropPoint(  24.0f,  166.0f, "Harbor Marina Promenade");
        pushDropPoint(-210.0f,  296.0f, "Warehouse District Freight Yard");
        pushDropPoint(-318.0f, -234.0f, "Whispering Willows Graveyard Gate");
        pushDropPoint(  36.0f,  -81.5f, "Crown Jewelers");
        pushDropPoint(  81.5f,   36.0f, "Federal IP Reserve Bank");
        pushDropPoint(-180.0f,  134.0f, "Metro Trust Bank");
        pushDropPoint( 180.0f,  134.0f, "Harbor Capital Bank");
        pushDropPoint( -36.0f,  -82.0f, "Grand Ave Cafe");
        pushDropPoint( 108.0f,  134.0f, "Pier Market");
        pushDropPoint( 432.0f,  396.0f, "East Coastal Bridge South Plaza");
        pushDropPoint(-392.0f,  -62.0f, "West Hills Scenic Overlook");

        // 2. Zoo Ranger Dispatch Kiosk right beside the South Main Zoo Entrance Archway (252, -88)
        const float rkX = 239.5f;
        const float rkZ = -84.0f;
        const float ry  = getGroundHeight(rkX, rkZ);
        const float sy  = getGroundHeight(264.0f, -82.0f);

        m_staticInstances.push_back(makeStaticInst(
            MeshID::RangerKiosk,
            Mat4::trs({rkX, ry, rkZ}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
            {0.94f, 0.98f, 0.90f}, MaterialType::WoodMetal, 0.52f, 0.14f, 0.22f, true
        ));
        addCollider(AABB{{rkX - 1.25f, ry - 1.0f, rkZ - 1.25f}, {rkX + 1.25f, ry + 3.2f, rkZ + 1.25f}}, DistrictType::Zoo, false);

        // Glowing lime-emerald beacon bulb on the Ranger Station roof fascia
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficSignalBulb,
            Mat4::trs({rkX, ry + 3.65f, rkZ + 1.15f}, 0.0f, 0.0f, 0.0f, {2.2f, 2.2f, 2.2f}),
            {0.22f, 1.00f, 0.42f}, MaterialType::EmissiveNeon, 0.14f, 0.0f, 4.8f, false
        ));
        m_streetLamps.push_back(StreetLampInfo{{rkX, ry + 3.85f, rkZ + 1.15f}, 0.0f});

        m_zooRanger.valid       = true;
        m_zooRanger.kioskPos    = {rkX, ry, rkZ};
        m_zooRanger.suvSpawnPos = {264.0f, sy, -82.0f};
        m_zooRanger.suvYaw      = 0.0f;

        // 12 Lively Escaped-Animal Waypoints on verified dry streets, plazas & parks
        const std::array<Vec2, 12> escapeCandidates = {{
            { 216.0f,  -36.0f}, // East Downtown Ave outside SW Zoo
            { 288.0f,   52.0f}, // East Midtown Winding Crossroad
            { 366.0f,   84.0f}, // East Hills / Midtown Junction
            { 348.0f,  -62.0f}, // East Hills Blvd SE of Zoo
            { 144.0f,  -72.0f}, // Downtown East Intersection
            {  72.0f, -144.0f}, // Downtown North Ave by Hospital
            {   0.0f,  -72.0f}, // Main Ave & North Midtown
            { -72.0f,  -72.0f}, // Emerald Central Park East Gate
            {-144.0f,  -50.0f}, // Emerald Central Park South Promenade
            {-144.0f,  -98.0f}, // Emerald Central Park North Lawn
            { -36.0f,   72.0f}, // Downtown South Midtown Blvd
            { 144.0f,   72.0f}  // Downtown East / Harbor Midtown
        }};
        for (const Vec2& ec : escapeCandidates) {
            float ey = getGroundHeight(ec.x, ec.y);
            if (ey > 0.5f) {
                m_zooRanger.escapePoints.push_back({ec.x, ey, ec.y});
            }
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 7: Harbor Marina & Industrial Wooden Piers + 8 Navigable Boat Dock Spawns
    // ------------------------------------------------------------------------
    for (size_t i = 0; i < kPiers.size(); ++i) {
        const auto& p = kPiers[i];
        float cx = (p.minX + p.maxX) * 0.5f;
        float cz = (p.minZ + p.maxZ) * 0.5f;
        float w  = p.maxX - p.minX;
        float d  = p.maxZ - p.minZ;

        if (p.alongZ) {
            float halfD = d * 0.5f;
            for (int seg = 0; seg < 2; ++seg) {
                float sz = p.minZ + halfD * (float(seg) + 0.5f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PierWood,
                    Mat4::trs({cx, PIER_DECK_Y, sz}, 0.0f, 0.0f, 0.0f, {w, 6.2f, halfD + 0.2f}),
                    {0.82f, 0.68f, 0.52f}, MaterialType::WoodMetal, 0.82f, 0.0f, 0.0f, true
                ));
            }
            m_staticInstances.push_back(makeStaticInst(
                MeshID::PierWood,
                Mat4::trs({cx, (GROUND_LEVEL + PIER_DECK_Y) * 0.5f, p.minZ + 3.0f}, 0.0f, 0.108f, 0.0f, {w * 0.94f, 1.5f, 6.2f}),
                {0.78f, 0.64f, 0.48f}, MaterialType::WoodMetal, 0.84f, 0.0f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::StreetLamp,
                Mat4::trs({cx, PIER_DECK_Y, p.maxZ - 2.5f}, PI, 0.0f, 0.0f, Vec3(0.85f)),
                {0.88f, 0.90f, 0.94f}, MaterialType::WoodMetal, 0.38f, 0.75f, 0.0f, true
            ));
            m_streetLamps.push_back(StreetLampInfo{{cx, PIER_DECK_Y + 6.2f, p.maxZ - 4.2f}, PI});
        } else {
            float halfW = w * 0.5f;
            for (int seg = 0; seg < 2; ++seg) {
                float sx = p.minX + halfW * (float(seg) + 0.5f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::PierWood,
                    Mat4::trs({sx, PIER_DECK_Y, cz}, HALF_PI, 0.0f, 0.0f, {d, 6.2f, halfW + 0.2f}),
                    {0.76f, 0.64f, 0.50f}, MaterialType::WoodMetal, 0.84f, 0.0f, 0.0f, true
                ));
            }
            m_staticInstances.push_back(makeStaticInst(
                MeshID::PierWood,
                Mat4::trs({p.minX + 3.0f, (GROUND_LEVEL + PIER_DECK_Y) * 0.5f, cz}, HALF_PI, 0.108f, 0.0f, {d * 0.94f, 1.5f, 6.2f}),
                {0.74f, 0.62f, 0.48f}, MaterialType::WoodMetal, 0.84f, 0.0f, 0.0f, true
            ));
        }

        addCollider(AABB{{p.minX, -4.5f, p.minZ}, {p.maxX, PIER_DECK_Y, p.maxZ}}, DistrictType::HarborMarina, true);
    }

    m_dockSpawns = {
        { Vec3(-57.5f, WATER_LEVEL, 224.0f), 0.0f,    Vec3(-64.2f, PIER_DECK_Y, 224.0f) },
        { Vec3(-14.5f, WATER_LEVEL, 214.0f), 0.0f,    Vec3( -7.8f, PIER_DECK_Y, 214.0f) },
        { Vec3(  2.5f, WATER_LEVEL, 226.0f), 0.0f,    Vec3( -4.2f, PIER_DECK_Y, 226.0f) },
        { Vec3( 49.5f, WATER_LEVEL, 216.0f), 0.0f,    Vec3( 56.2f, PIER_DECK_Y, 216.0f) },
        { Vec3( 66.5f, WATER_LEVEL, 226.0f), 0.0f,    Vec3( 59.8f, PIER_DECK_Y, 226.0f) },
        { Vec3(131.0f, WATER_LEVEL, 224.0f), 0.45f,   Vec3(123.8f, PIER_DECK_Y, 224.0f) },
        { Vec3(-74.0f, WATER_LEVEL, 286.5f), HALF_PI, Vec3(-74.0f, PIER_DECK_Y, 294.2f) },
        { Vec3(-74.0f, WATER_LEVEL, 393.5f), 0.55f,   Vec3(-74.0f, PIER_DECK_Y, 385.8f) }
    };

    // ------------------------------------------------------------------------
    // PHASE 8: Iconic Twin Coastal Arch Bridges spanning East Harbor Channel
    //   Full analytical ramp/deck height profiles, elevated steel guardrails,
    //   concrete ramp parapets, and under-deck channel bank abutments so cars
    //   drive smoothly across while boats still sail freely underneath!
    // ------------------------------------------------------------------------
    for (float bridgeX : {288.0f, 432.0f}) {
        // Exact non-overlapping longitudinal seams:
        //   Main BridgeDeck span: z in [232.0 .. 344.0] (center 288.0, spanLen 112.0)
        //   North approach ramp : z in [186.0 .. 232.0] (flush butt-joint at z = 232.0, ZERO deck overlap!)
        //   South approach ramp : z in [344.0 .. 390.0] (flush butt-joint at z = 344.0, ZERO deck overlap!)
        constexpr float spanLen     = 112.0f;
        constexpr float bridgeW     = 20.0f;
        constexpr float bridgeH     = 18.0f;
        constexpr float channelCZ   = 288.0f;
        constexpr float northStartZ = 186.0f;
        constexpr float spanMinZ    = 232.0f;
        constexpr float spanMaxZ    = 344.0f;
        constexpr float southEndZ   = 390.0f;
        constexpr float rampLen     = 46.0f;

        float hNorth = std::max(GROUND_LEVEL, getGroundHeight(bridgeX, northStartZ));
        float hSouth = std::max(GROUND_LEVEL, getGroundHeight(bridgeX, southEndZ));

        // Register analytical driveable bridge surface for vehicles, player, peds, ragdolls & camera
        BridgeSpec spec;
        spec.centerX     = bridgeX;
        spec.halfWidth   = 9.2f;
        spec.deckY       = BRIDGE_DECK_Y;
        spec.northStartZ = northStartZ;
        spec.spanMinZ    = spanMinZ;
        spec.spanMaxZ    = spanMaxZ;
        spec.southEndZ   = southEndZ;
        spec.hNorth      = hNorth;
        spec.hSouth      = hSouth;
        m_bridges.push_back(spec);

        m_staticInstances.push_back(makeStaticInst(
            MeshID::BridgeDeck,
            Mat4::trs({bridgeX, BRIDGE_DECK_Y, channelCZ}, 0.0f, 0.0f, 0.0f, {bridgeW, bridgeH, spanLen}),
            {0.96f, 0.94f, 0.92f}, MaterialType::WoodMetal, 0.42f, 0.62f, 0.0f, true
        ));

        float dyN = BRIDGE_DECK_Y - hNorth;
        float dyS = BRIDGE_DECK_Y - hSouth;
        float rampPitchN = std::atan2(dyN, rampLen);
        float rampPitchS = std::atan2(dyS, rampLen);
        float hypN = std::hypot(rampLen, dyN);
        float hypS = std::hypot(rampLen, dyS);

        // Flush sloped approach ramps: width 16.6m matches BridgeDeck roadway (x in [-8.3, +8.3]),
        // thickness 1.15 * 0.92 = 1.06m, exact hypotenuse length -> ZERO overlap into BridgeDeck!
        constexpr float rampRoadW = 16.6f;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({bridgeX, (hNorth + BRIDGE_DECK_Y) * 0.5f, (northStartZ + spanMinZ) * 0.5f},
                      0.0f, -rampPitchN, 0.0f, {rampRoadW, 0.92f, hypN}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, true
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({bridgeX, (hSouth + BRIDGE_DECK_Y) * 0.5f, (spanMaxZ + southEndZ) * 0.5f},
                      0.0f, rampPitchS, 0.0f, {rampRoadW, 0.92f, hypS}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, true
        ));

        // Concrete ramp curbs/parapets: width 1.70m at x = +/-9.15 (x in [+/-8.30 .. +/-10.00] -> exact match to BridgeDeck curbs!),
        // height 2.05m from +0.99m top down to -1.06m ramp soffit (ZERO gap and ZERO overlap with BridgeDeck curbs!)
        float nzStart = northStartZ + 5.0f;
        float nzEnd   = spanMinZ - 0.04f;
        float nzMid   = 0.5f * (nzStart + nzEnd);
        float nyMid   = lerpf(hNorth, BRIDGE_DECK_Y, (nzMid - northStartZ) / rampLen);
        float hypParapetN = (nzEnd - nzStart) / std::max(0.5f, std::cos(rampPitchN));

        float szStart = spanMaxZ + 0.04f;
        float szEnd   = southEndZ - 5.0f;
        float szMid   = 0.5f * (szStart + szEnd);
        float syMid   = lerpf(BRIDGE_DECK_Y, hSouth, (szMid - spanMaxZ) / rampLen);
        float hypParapetS = (szEnd - szStart) / std::max(0.5f, std::cos(rampPitchS));

        for (float sx : {-1.0f, 1.0f}) {
            float wallX = bridgeX + sx * 9.15f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({wallX, nyMid + 0.99f, nzMid},
                          0.0f, -rampPitchN, 0.0f, {1.70f, 2.05f, hypParapetN}),
                {0.78f, 0.77f, 0.75f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({wallX, syMid + 0.99f, szMid},
                          0.0f, rampPitchS, 0.0f, {1.70f, 2.05f, hypParapetS}),
                {0.78f, 0.77f, 0.75f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, true
            ));
        }

        // Solid concrete end-abutment piers cleanly OUTSIDE BridgeDeck ([228..232] & [344..348], clear of z=216/360 roads)
        // supporting the ramp-to-deck soffit at y = BRIDGE_DECK_Y - 1.35m (ZERO overlap with BridgeDeck piers at z=239.8/336.2!)
        for (float bankZ : {spanMinZ - 2.0f, spanMaxZ + 2.0f}) {
            float abutTopY = BRIDGE_DECK_Y - 1.35f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({bridgeX, abutTopY, bankZ}, 0.0f, 0.0f, 0.0f, {bridgeW - 0.10f, abutTopY + 5.0f, 3.92f}),
                {0.72f, 0.71f, 0.69f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, true
            ));
            addCollider(AABB{{bridgeX - bridgeW * 0.5f, -4.5f, bankZ - 2.0f},
                             {bridgeX + bridgeW * 0.5f, abutTopY, bankZ + 2.0f}}, DistrictType::HarborMarina, false);
        }

        // Elevated bridge deck steel guardrails (left & right): keeps vehicles/peds on the 16.7m roadway,
        // elevated at y >= 8.6m so boats sail cleanly underneath!
        addCollider(AABB{{bridgeX - 10.2f, BRIDGE_DECK_Y - 0.6f, spanMinZ - 2.0f},
                         {bridgeX -  8.35f, BRIDGE_DECK_Y + 3.2f, spanMaxZ + 2.0f}}, DistrictType::HarborMarina, false);
        addCollider(AABB{{bridgeX +  8.35f, BRIDGE_DECK_Y - 0.6f, spanMinZ - 2.0f},
                         {bridgeX + 10.2f,  BRIDGE_DECK_Y + 3.2f, spanMaxZ + 2.0f}}, DistrictType::HarborMarina, false);

        // Stepped elevated ramp parapet colliders (8x 5m segments per ramp, leaving 6m wide mouth at ramp base
        // and keeping min.y flush with ramp top so East-West traffic including Semi Trucks passes cleanly underneath!)
        constexpr int RAMP_RAIL_SEGS = 8;
        for (int s = 0; s < RAMP_RAIL_SEGS; ++s) {
            float t0 = float(s) / float(RAMP_RAIL_SEGS);
            float t1 = float(s + 1) / float(RAMP_RAIL_SEGS);

            // North ramp guardrails (z: 194 -> 234)
            float nz0 = lerpf(northStartZ + 6.0f, spanMinZ, t0);
            float nz1 = lerpf(northStartZ + 6.0f, spanMinZ, t1);
            float ny0 = lerpf(hNorth, BRIDGE_DECK_Y, (nz0 - northStartZ) / rampLen);
            float ny1 = lerpf(hNorth, BRIDGE_DECK_Y, (nz1 - northStartZ) / rampLen);
            addCollider(AABB{{bridgeX - 9.8f, ny0, nz0}, {bridgeX - 8.35f, ny1 + 1.85f, nz1}}, DistrictType::HarborMarina, false);
            addCollider(AABB{{bridgeX + 8.35f, ny0, nz0}, {bridgeX + 9.8f, ny1 + 1.85f, nz1}}, DistrictType::HarborMarina, false);

            // South ramp guardrails (z: 342 -> 382)
            float sz0 = lerpf(spanMaxZ, southEndZ - 6.0f, t0);
            float sz1 = lerpf(spanMaxZ, southEndZ - 6.0f, t1);
            float sy0 = lerpf(BRIDGE_DECK_Y, hSouth, (sz0 - spanMaxZ) / rampLen);
            float sy1 = lerpf(BRIDGE_DECK_Y, hSouth, (sz1 - spanMaxZ) / rampLen);
            float sMinY = std::min(sy0, sy1);
            float sMaxY = std::max(sy0, sy1);
            addCollider(AABB{{bridgeX - 9.8f, sMinY, sz0}, {bridgeX - 8.35f, sMaxY + 1.85f, sz1}}, DistrictType::HarborMarina, false);
            addCollider(AABB{{bridgeX + 8.35f, sMinY, sz0}, {bridgeX + 9.8f, sMaxY + 1.85f, sz1}}, DistrictType::HarborMarina, false);
        }

        for (float lz : {256.0f, 288.0f, 320.0f}) {
            m_streetLamps.push_back(StreetLampInfo{{bridgeX - 7.5f, BRIDGE_DECK_Y + 6.5f, lz}, HALF_PI});
            m_streetLamps.push_back(StreetLampInfo{{bridgeX + 7.5f, BRIDGE_DECK_Y + 6.5f, lz}, -HALF_PI});
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 8b: Western Desert Island Arch Bridge (East-West along z = 120.0!)
    //   Connects the western mainland shoreline directly across the open ocean
    //   strait to the Desert Island's Haunted Pyramid approach causeway so players
    //   can drive, walk, or ride straight to the Desert Island while boats sail underneath!
    // ------------------------------------------------------------------------
    if (m_desertPyramid.valid) {
        constexpr float bridgeZ    = 120.0f;
        constexpr float westStartX = -854.0f; // Gentle landing right onto the 6.2m Haunted Pyramid approach plateau!
        constexpr float spanMinX   = -800.0f; // West abutment above Desert Island shore
        constexpr float spanMaxX   = -698.0f; // East abutment above Mainland west shore
        constexpr float eastEndX   = -664.0f; // Mainland western bluff landing
        constexpr float spanLen    = spanMaxX - spanMinX; // 102.0m arch span
        constexpr float channelCX  = 0.5f * (spanMinX + spanMaxX); // -749.0m
        constexpr float rampLenW   = spanMinX - westStartX; // 54.0m gentle West ramp!
        constexpr float rampLenE   = eastEndX - spanMaxX;   // 34.0m smooth East ramp!
        constexpr float bridgeW    = 18.0f;
        constexpr float bridgeH    = 16.5f;

        const float hWest = std::max(5.8f, getGroundHeight(westStartX, bridgeZ));
        const float hEast = std::max(GROUND_LEVEL, getGroundHeight(eastEndX, bridgeZ));
        const float deckY = std::max(11.5f, std::max(hWest + 3.5f, hEast + 0.35f));

        BridgeSpec dSpec{};
        dSpec.alongX      = true;
        dSpec.centerX     = bridgeZ;
        dSpec.halfWidth   = 8.4f;
        dSpec.deckY       = deckY;
        dSpec.northStartZ = westStartX;
        dSpec.spanMinZ    = spanMinX;
        dSpec.spanMaxZ    = spanMaxX;
        dSpec.southEndZ   = eastEndX;
        dSpec.hNorth      = hWest;
        dSpec.hSouth      = hEast;
        m_bridges.push_back(dSpec);

        // Main steel-and-sandstone arch bridge span rotated yaw = +HALF_PI (runs West->East along +X!)
        m_staticInstances.push_back(makeStaticInst(
            MeshID::BridgeDeck,
            Mat4::trs({channelCX, deckY, bridgeZ}, HALF_PI, 0.0f, 0.0f, {bridgeW, bridgeH, spanLen}),
            {0.94f, 0.86f, 0.72f}, MaterialType::WoodMetal, 0.48f, 0.52f, 0.0f, true
        ));

        const float dyW = deckY - hWest;
        const float dyE = deckY - hEast;
        const float rampPitchW = std::atan2(dyW, rampLenW);
        const float rampPitchE = std::atan2(dyE, rampLenE);
        const float hypW = std::hypot(rampLenW, dyW);
        const float hypE = std::hypot(rampLenE, dyE);

        // Flush sloped West & East approach roadways matching BridgeDeck width (15.0m asphalt)
        constexpr float rampRoadW = 15.0f;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({0.5f * (westStartX + spanMinX), 0.5f * (hWest + deckY), bridgeZ},
                      HALF_PI, -rampPitchW, 0.0f, {rampRoadW, 0.92f, hypW}),
            {0.84f, 0.80f, 0.72f}, MaterialType::Asphalt, 0.78f, 0.0f, 0.0f, true
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({0.5f * (spanMaxX + eastEndX), 0.5f * (deckY + hEast), bridgeZ},
                      HALF_PI, rampPitchE, 0.0f, {rampRoadW, 0.92f, hypE}),
            {0.84f, 0.80f, 0.72f}, MaterialType::Asphalt, 0.78f, 0.0f, 0.0f, true
        ));

        // Concrete sandstone ramp parapets on both North & South edges (z = bridgeZ +/- 8.25m)
        const float wxStart = westStartX + 4.0f, wxEnd = spanMinX - 0.04f;
        const float wxMid = 0.5f * (wxStart + wxEnd);
        const float wyMid = lerpf(hWest, deckY, (wxMid - westStartX) / rampLenW);
        const float hypParapetW = (wxEnd - wxStart) / std::max(0.5f, std::cos(rampPitchW));

        const float exStart = spanMaxX + 0.04f, exEnd = eastEndX - 4.0f;
        const float exMid = 0.5f * (exStart + exEnd);
        const float eyMid = lerpf(deckY, hEast, (exMid - spanMaxX) / rampLenE);
        const float hypParapetE = (exEnd - exStart) / std::max(0.5f, std::cos(rampPitchE));

        for (float sz : {-1.0f, 1.0f}) {
            const float wallZ = bridgeZ + sz * 8.25f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({wxMid, wyMid + 0.96f, wallZ}, HALF_PI, -rampPitchW, 0.0f, {1.50f, 2.00f, hypParapetW}),
                {0.82f, 0.72f, 0.54f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, true
            ));
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({exMid, eyMid + 0.96f, wallZ}, HALF_PI, rampPitchE, 0.0f, {1.50f, 2.00f, hypParapetE}),
                {0.82f, 0.72f, 0.54f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, true
            ));
        }

        // Solid stone end-abutment piers supporting the span-to-ramp joints (boats sail freely between them!)
        for (float bankX : {spanMinX - 2.0f, spanMaxX + 2.0f}) {
            const float abutTopY = deckY - 1.35f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({bankX, abutTopY, bridgeZ}, HALF_PI, 0.0f, 0.0f, {bridgeW - 0.10f, abutTopY + 5.5f, 3.92f}),
                {0.76f, 0.66f, 0.48f}, MaterialType::Concrete, 0.88f, 0.0f, 0.0f, true
            ));
            addCollider(AABB{{bankX - 2.0f, -5.0f, bridgeZ - bridgeW * 0.5f},
                             {bankX + 2.0f, abutTopY, bridgeZ + bridgeW * 0.5f}}, DistrictType::BeachCoast, false);
        }

        // Elevated bridge deck guardrails (North & South edges — elevated so boats pass cleanly below!)
        addCollider(AABB{{spanMinX - 2.0f, deckY - 0.6f, bridgeZ - 9.2f},
                         {spanMaxX + 2.0f, deckY + 3.0f, bridgeZ - 7.65f}}, DistrictType::BeachCoast, false);
        addCollider(AABB{{spanMinX - 2.0f, deckY - 0.6f, bridgeZ + 7.65f},
                         {spanMaxX + 2.0f, deckY + 3.0f, bridgeZ + 9.2f}}, DistrictType::BeachCoast, false);

        // Stepped ramp parapet guardrails (West & East ramps)
        constexpr int kDesertRampSegs = 6;
        for (int s = 0; s < kDesertRampSegs; ++s) {
            const float t0 = float(s) / float(kDesertRampSegs);
            const float t1 = float(s + 1) / float(kDesertRampSegs);
            const float wx0 = lerpf(westStartX + 4.5f, spanMinX, t0);
            const float wx1 = lerpf(westStartX + 4.5f, spanMinX, t1);
            const float wy0 = lerpf(hWest, deckY, (wx0 - westStartX) / rampLenW);
            const float wy1 = lerpf(hWest, deckY, (wx1 - westStartX) / rampLenW);
            addCollider(AABB{{wx0, std::min(wy0, wy1), bridgeZ - 9.0f}, {wx1, std::max(wy0, wy1) + 1.8f, bridgeZ - 7.65f}}, DistrictType::BeachCoast, false);
            addCollider(AABB{{wx0, std::min(wy0, wy1), bridgeZ + 7.65f}, {wx1, std::max(wy0, wy1) + 1.8f, bridgeZ + 9.0f}}, DistrictType::BeachCoast, false);

            const float ex0 = lerpf(spanMaxX, eastEndX - 4.5f, t0);
            const float ex1 = lerpf(spanMaxX, eastEndX - 4.5f, t1);
            const float ey0 = lerpf(deckY, hEast, (ex0 - spanMaxX) / rampLenE);
            const float ey1 = lerpf(deckY, hEast, (ex1 - spanMaxX) / rampLenE);
            addCollider(AABB{{ex0, std::min(ey0, ey1), bridgeZ - 9.0f}, {ex1, std::max(ey0, ey1) + 1.8f, bridgeZ - 7.65f}}, DistrictType::BeachCoast, false);
            addCollider(AABB{{ex0, std::min(ey0, ey1), bridgeZ + 7.65f}, {ex1, std::max(ey0, ey1) + 1.8f, bridgeZ + 9.0f}}, DistrictType::BeachCoast, false);
        }

        // Warm bridge street lamps illuminating the desert strait crossing at night!
        for (float lx : {-780.0f, -750.0f, -720.0f}) {
            m_streetLamps.push_back(StreetLampInfo{{lx, deckY + 6.5f, bridgeZ - 7.0f}, 0.0f});
            m_streetLamps.push_back(StreetLampInfo{{lx, deckY + 6.5f, bridgeZ + 7.0f}, PI});
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 9: Procedural Deferred G-Buffer Street, Utility & Weathering Decals
    //   Crosswalk zebras, stop bars/arrows, cast-iron manholes, storm drains,
    //   glossy oil/rainwater puddles, asphalt crack patches & contact grime!
    // ------------------------------------------------------------------------
    const auto tAfterPhase5to8 = ProfileClock::now();
    m_staticDecals.reserve(2400);
    auto pushGroundDecal = [&](DecalType type, float wx, float wz, float sizeX, float sizeZ,
                               float yaw, Vec4 colorAlpha, float roughOverride, float normStr, float seedVal) {
        if (m_staticDecals.size() >= 2800u) return;
        float gy = getGroundHeight(wx, wz);
        if (gy < 0.45f) return;
        Vec3 gn = getGroundNormal(wx, wz);
        Vec3 fwdHint{std::sin(yaw), 0.0f, std::cos(yaw)};
        Vec3 rightV = normalize(cross(gn, fwdHint));
        if (rightV.lengthSq() < 1e-4f) rightV = {1.0f, 0.0f, 0.0f};
        Vec3 fwdV = normalize(cross(rightV, gn));

        // Build exact OBB transform where local +Y = surface normal, +X = right, +Z = forward
        Mat4 m;
        m.m[0]  = rightV.x * sizeX; m.m[1]  = rightV.y * sizeX; m.m[2]  = rightV.z * sizeX; m.m[3]  = 0.0f;
        m.m[4]  = gn.x * 1.15f;     m.m[5]  = gn.y * 1.15f;     m.m[6]  = gn.z * 1.15f;     m.m[7]  = 0.0f;
        m.m[8]  = fwdV.x * sizeZ;   m.m[9]  = fwdV.y * sizeZ;   m.m[10] = fwdV.z * sizeZ;   m.m[11] = 0.0f;
        m.m[12] = wx;               m.m[13] = gy + 0.03f;       m.m[14] = wz;               m.m[15] = 1.0f;

        DecalInstance dec;
        dec.model = m;
        dec.invModel = m.inverse();
        dec.colorAlpha = colorAlpha;
        dec.type = type;
        dec.roughnessOverride = roughOverride;
        dec.normalStrength = normStr;
        dec.seed = seedVal;
        m_staticDecals.push_back(dec);
    };

    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const auto& n = m_roadNodes[i];
        if (!n.isGridNode) continue; // Crosswalks, stop-bars & cast-iron manholes belong to the Downtown Grid!
        int gx = int(std::round(n.pos.x / BLOCK_SIZE));
        int gz = int(std::round(n.pos.y / BLOCK_SIZE));

        // 1. Crosswalk Zebra Stripes + Stop Bars & Lane Arrows on all connected Downtown Grid arms
        constexpr float dirX[4] = { 1.0f, -1.0f, 0.0f,  0.0f };
        constexpr float dirZ[4] = { 0.0f,  0.0f, 1.0f, -1.0f };
        constexpr float yawDir[4] = { HALF_PI, -HALF_PI, 0.0f, PI };

        for (int d = 0; d < 4; ++d) {
            int nb = n.neighbors[d];
            if (nb < 0 || !m_roadNodes[size_t(nb)].isGridNode) continue;
            float cxw = n.pos.x + dirX[d] * (ROAD_WIDTH * 0.5f + 2.1f);
            float czw = n.pos.y + dirZ[d] * (ROAD_WIDTH * 0.5f + 2.1f);
            pushGroundDecal(
                DecalType::CrosswalkZebra, cxw, czw,
                ROAD_WIDTH - 2.2f, 3.3f, yawDir[d],
                {0.92f, 0.91f, 0.87f, 0.84f}, 0.54f, 0.25f, float(i * 7 + d)
            );

            float sbx = n.pos.x + dirX[d] * (ROAD_WIDTH * 0.5f + 6.4f);
            float sbz = n.pos.y + dirZ[d] * (ROAD_WIDTH * 0.5f + 6.4f);
            float rx = -dirZ[d] * 3.8f;
            float rz =  dirX[d] * 3.8f;
            pushGroundDecal(
                DecalType::StopLineArrow, sbx + rx, sbz + rz,
                3.6f, 5.2f, yawDir[d] + PI,
                {0.90f, 0.89f, 0.85f, 0.78f}, 0.56f, 0.20f, float(i * 11 + d)
            );
        }

        // 2. Cast-iron Manhole Cover near Downtown intersections
        if (((gx + gz * 3) & 1) == 0) {
            pushGroundDecal(
                DecalType::ManholeCover,
                n.pos.x + rng.range(-3.2f, 3.2f), n.pos.y + rng.range(-3.2f, 3.2f),
                1.35f, 1.35f, rng.range(0.0f, TWO_PI),
                {0.34f, 0.35f, 0.37f, 0.95f}, 0.38f, 0.95f, rng.range(0.0f, 100.0f)
            );
        }
    }

    // 3. Roadside Storm Drains, Glossy Puddles & Asphalt Tar Cracks along ALL Grid & Winding RoadEdges!
    for (size_t ei = 0; ei < m_roadEdges.size(); ++ei) {
        const auto& edge = m_roadEdges[ei];
        Vec2 a = m_roadNodes[size_t(edge.u)].pos;
        Vec2 b = m_roadNodes[size_t(edge.v)].pos;
        Vec2 ab = b - a;
        float len = ab.length();
        if (len < 6.0f) continue;
        Vec2 dir = ab / len;
        Vec2 perp{-dir.y, dir.x};
        Vec2 mid = (a + b) * 0.5f;
        float armYaw = std::atan2(dir.x, dir.y);

        if (edge.isGrid) {
            float side = (ei & 1u) ? 1.0f : -1.0f;
            Vec2 sp = mid + perp * (side * (edge.halfWidth - 0.65f)) + dir * 11.0f;
            pushGroundDecal(
                DecalType::StormDrain, sp.x, sp.y,
                1.05f, 1.85f, armYaw,
                {0.28f, 0.29f, 0.31f, 0.94f}, 0.42f, 0.98f, rng.range(0.0f, 100.0f)
            );
        }

        float alongLim = std::max(2.0f, len * 0.26f);
        float latLim   = std::max(1.8f, edge.halfWidth - 2.2f);
        if (rng.next01() < (edge.isGrid ? 0.62f : 0.32f)) {
            float side = (rng.next01() < 0.5f) ? 1.0f : -1.0f;
            Vec2 pp = mid + dir * rng.range(-alongLim, alongLim) + perp * (side * rng.range(1.4f, latLim));
            pushGroundDecal(
                DecalType::OilPuddle, pp.x, pp.y,
                rng.range(3.0f, 5.8f), rng.range(3.2f, 6.4f), rng.range(0.0f, TWO_PI),
                {0.10f, 0.12f, 0.15f, rng.range(0.68f, 0.88f)}, 0.06f, 0.15f, rng.range(0.0f, 100.0f)
            );
        }

        if (rng.next01() < (edge.isGrid ? 0.58f : 0.38f)) {
            Vec2 cp = mid + dir * rng.range(-alongLim, alongLim) + perp * rng.range(-latLim * 0.7f, latLim * 0.7f);
            pushGroundDecal(
                DecalType::AsphaltCrackPatch, cp.x, cp.y,
                rng.range(3.4f, 6.2f), rng.range(3.4f, 6.2f), rng.range(0.0f, TWO_PI),
                {0.12f, 0.12f, 0.13f, rng.range(0.70f, 0.90f)}, 0.26f, 0.72f, rng.range(0.0f, 100.0f)
            );
        }
    }

    // 4. Subtle Architectural Contact Grime / Dampness Aprons around Downtown, Midtown & Hospital buildings
    for (size_t i = 0; i < pendingBuildings.size(); i += 2) {
        const auto& b = pendingBuildings[i];
        if (b.dist == DistrictType::Downtown || b.dist == DistrictType::Midtown ||
            b.dist == DistrictType::Hospital || b.storeBp != nullptr) {
            pushGroundDecal(
                DecalType::BuildingContactGrime, b.cx, b.cz,
                b.w + 4.4f, b.d + 4.4f, b.yaw,
                {0.18f, 0.19f, 0.17f, 0.52f}, 0.72f, 0.30f, float(i) * 1.37f
            );
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 10: Index All Knock-Over / Smashable Street Props & Signal States
    // ------------------------------------------------------------------------
    m_trafficSignalDisabled.assign(m_trafficSignals.size(), false);
    for (size_t i = 0; i < m_staticInstances.size(); ++i) {
        const auto& inst = m_staticInstances[i];
        DestructibleProp dp;
        dp.staticInstanceIdx = static_cast<uint32_t>(i);
        dp.worldPos          = {inst.model.m[12], inst.model.m[13], inst.model.m[14]};
        dp.baseModel         = inst.model;
        dp.baseTint          = inst.albedoTint;
        dp.pbrParams         = inst.pbrParams;
        dp.mesh              = inst.mesh;

        switch (inst.mesh) {
            case MeshID::StreetLamp:
                dp.radius = 0.65f; dp.height = 7.2f; dp.health = 32.0f; dp.pointValue = 150;
                break;
            case MeshID::FireHydrant:
                dp.radius = 0.55f; dp.height = 1.2f; dp.health = 18.0f; dp.pointValue = 100;
                break;
            case MeshID::Mailbox:
                dp.radius = 0.55f; dp.height = 1.5f; dp.health = 15.0f; dp.pointValue = 50;
                break;
            case MeshID::BusStop:
                dp.radius = 1.45f; dp.height = 2.8f; dp.health = 45.0f; dp.pointValue = 150;
                break;
            case MeshID::BenchProp:
                dp.radius = 0.90f; dp.height = 1.1f; dp.health = 20.0f; dp.pointValue = 50;
                break;
            case MeshID::TrashBin:
                dp.radius = 0.55f; dp.height = 1.2f; dp.health = 12.0f; dp.pointValue = 50;
                break;
            case MeshID::CrateProp:
                dp.radius = 1.95f; dp.height = 2.9f; dp.health = 65.0f; dp.pointValue = 100;
                break;
            case MeshID::TreeTrunk:
                dp.radius = 0.75f; dp.height = 5.5f; dp.health = 55.0f; dp.pointValue = 150;
                if (i + 1 < m_staticInstances.size() && m_staticInstances[i + 1].mesh == MeshID::TreeCanopy) {
                    dp.secondaryInstanceIdx = static_cast<int32_t>(i + 1);
                    dp.secondaryBaseModel   = m_staticInstances[i + 1].model;
                    dp.secondaryTint        = m_staticInstances[i + 1].albedoTint;
                    dp.secondaryPbrParams   = m_staticInstances[i + 1].pbrParams;
                    dp.secondaryMesh        = MeshID::TreeCanopy;
                }
                break;
            case MeshID::PalmTrunk:
                dp.radius = 0.70f; dp.height = 7.0f; dp.health = 50.0f; dp.pointValue = 150;
                if (i + 1 < m_staticInstances.size() && m_staticInstances[i + 1].mesh == MeshID::PalmFronds) {
                    dp.secondaryInstanceIdx = static_cast<int32_t>(i + 1);
                    dp.secondaryBaseModel   = m_staticInstances[i + 1].model;
                    dp.secondaryTint        = m_staticInstances[i + 1].albedoTint;
                    dp.secondaryPbrParams   = m_staticInstances[i + 1].pbrParams;
                    dp.secondaryMesh        = MeshID::PalmFronds;
                }
                break;
            case MeshID::PineTrunk:
                dp.radius = 0.85f; dp.height = 12.0f; dp.health = 75.0f; dp.pointValue = 200;
                if (i + 1 < m_staticInstances.size() && m_staticInstances[i + 1].mesh == MeshID::PineCanopy) {
                    dp.secondaryInstanceIdx = static_cast<int32_t>(i + 1);
                    dp.secondaryBaseModel   = m_staticInstances[i + 1].model;
                    dp.secondaryTint        = m_staticInstances[i + 1].albedoTint;
                    dp.secondaryPbrParams   = m_staticInstances[i + 1].pbrParams;
                    dp.secondaryMesh        = MeshID::PineCanopy;
                }
                break;
            case MeshID::WillowTrunk:
            case MeshID::BirchTrunk:
            case MeshID::CypressTrunk:
            case MeshID::BlossomTrunk: {
                MeshID expectedCan = (inst.mesh == MeshID::WillowTrunk)  ? MeshID::WillowCanopy
                                   : (inst.mesh == MeshID::BirchTrunk)   ? MeshID::BirchCanopy
                                   : (inst.mesh == MeshID::CypressTrunk) ? MeshID::CypressCanopy
                                                                         : MeshID::BlossomCanopy;
                dp.radius = 0.78f; dp.height = 7.5f; dp.health = 60.0f; dp.pointValue = 175;
                if (i + 1 < m_staticInstances.size() && m_staticInstances[i + 1].mesh == expectedCan) {
                    dp.secondaryInstanceIdx = static_cast<int32_t>(i + 1);
                    dp.secondaryBaseModel   = m_staticInstances[i + 1].model;
                    dp.secondaryTint        = m_staticInstances[i + 1].albedoTint;
                    dp.secondaryPbrParams   = m_staticInstances[i + 1].pbrParams;
                    dp.secondaryMesh        = expectedCan;
                }
                break;
            }
            case MeshID::ZooFence: {
                float segLen = std::sqrt(inst.model.m[0] * inst.model.m[0] + inst.model.m[1] * inst.model.m[1] + inst.model.m[2] * inst.model.m[2]);
                dp.radius = std::max(1.60f, segLen * 0.50f); dp.height = 2.4f; dp.health = 35.0f; dp.pointValue = 75;
                break;
            }
            case MeshID::Tombstone:
                dp.radius = 0.55f; dp.height = 1.4f; dp.health = 22.0f; dp.pointValue = 50;
                break;
            default:
                continue;
        }
        auto colIt = instanceToCollider.find(dp.staticInstanceIdx);
        if (colIt != instanceToCollider.end()) {
            dp.colliderIdx = colIt->second;
        }
        m_destructibleProps.push_back(dp);
    }

    // ------------------------------------------------------------------------
    // PHASE 10B: Spawn ~160 Friendly House Pets (Dogs & Cats) across m_houses!
    //   2-3 pets per house inside open living rooms & sunny front yards (NO guards in houses!)
    // ------------------------------------------------------------------------
    if (!m_houses.empty()) {
        constexpr int kTargetHousePets = 160;
        const size_t houseCount = m_houses.size();
        for (int p = 0; p < kTargetHousePets; ++p) {
            const size_t hi = (static_cast<size_t>(p) * houseCount) / static_cast<size_t>(kTargetHousePets);
            const HouseInfo& h = m_houses[hi];
            const bool isDog = (p % 11) < 6; // ~55% Dogs, ~45% Cats
            const AnimalSpecies sp = isDog ? AnimalSpecies::Dog : AnimalSpecies::Cat;

            const Vec3 fwd{std::sin(h.yaw), 0.0f, std::cos(h.yaw)};
            const Vec3 right{std::cos(h.yaw), 0.0f, -std::sin(h.yaw)};
            // Place cats mostly on the open indoor floor, and dogs either indoors or in the front yard
            const bool inFrontYard = isDog && ((p & 1) == 0);
            Vec3 petPos;
            Vec3 homePos;
            if (inFrontYard) {
                petPos = h.doorPos + fwd * rng.range(0.6f, 2.4f) + right * rng.range(-2.2f, 2.2f);
                petPos.y = getGroundHeight(petPos.x, petPos.z);
                homePos = h.doorPos;
            } else {
                const float maxLat = std::max(0.8f, h.halfW - 2.0f);
                const float maxFwd = std::max(0.8f, h.halfD - 2.0f);
                petPos = {h.center.x, h.floorY, h.center.z};
                petPos += right * rng.range(-maxLat * 0.55f, maxLat * 0.55f);
                petPos += fwd   * rng.range(-maxFwd * 0.45f, maxFwd * 0.55f);
                petPos.y = h.floorY;
                homePos = {h.center.x, h.floorY, h.center.z};
            }

            m_animalSpawns.push_back(AnimalSpawn{
                sp,
                petPos,
                homePos,
                7.5f,
                rng.range(0.90f, 1.15f),
                rng.range(0.0f, TWO_PI)
            });
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 11: Build Spatial Grids (Props, Static Decals, Street Lamps, Traffic Signals)
    //           & Initialize Static Instance Dirty-Tracking State
    // ------------------------------------------------------------------------
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_destructibleProps.size()); ++i) {
        const Vec3& p = m_destructibleProps[i].worldPos;
        int gx = std::clamp(int(std::floor((p.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
        int gz = std::clamp(int(std::floor((p.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
        m_propGrid[static_cast<size_t>(gridIndex(gx, gz))].push_back(i);
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(m_staticDecals.size()); ++i) {
        const Mat4& dm = m_staticDecals[i].model;
        int gx = std::clamp(int(std::floor((dm.m[12] - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
        int gz = std::clamp(int(std::floor((dm.m[14] - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
        m_decalGrid[static_cast<size_t>(gz * COARSE_GRID_DIM + gx)].push_back(i);
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(m_streetLamps.size()); ++i) {
        const Vec3& p = m_streetLamps[i].pos;
        int gx = std::clamp(int(std::floor((p.x - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
        int gz = std::clamp(int(std::floor((p.z - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
        m_lampGrid[static_cast<size_t>(gz * COARSE_GRID_DIM + gx)].push_back(i);
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(m_trafficSignals.size()); ++i) {
        const Vec3& p = m_trafficSignals[i].redBulbPos;
        int gx = std::clamp(int(std::floor((p.x - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
        int gz = std::clamp(int(std::floor((p.z - GRID_MIN) / COARSE_GRID_CELL)), 0, COARSE_GRID_DIM - 1);
        m_signalGrid[static_cast<size_t>(gz * COARSE_GRID_DIM + gx)].push_back(i);
    }

    m_dirtyStaticInstances.clear();
    m_dirtyStaticFlags.assign(m_staticInstances.size(), 0u);
    ++m_staticGeneration;

    const auto tCityEnd = ProfileClock::now();
    char cityProf[512];
    std::snprintf(cityProf, sizeof(cityProf),
                  "[GTIP][Profile] CityWorld::generate (ms): Setup=%.1f | Ph1_Roads=%.1f | Ph2a_BaseHM=%.1f | Ph2b_SmoothRoads=%.1f | Ph3_Plan=%.1f | Ph4a_CarvePads=%.1f | Ph4b_Recess=%.1f | Ph4c_BakeGpuQT=%.1f | Ph5_8_Geom=%.1f | Ph9_11_DecalsGrids=%.1f | Total=%.1f",
                  profMs(tCityStart, tAfterSetup),
                  profMs(tAfterSetup, tAfterPhase1),
                  profMs(tAfterPhase1, tAfterBaseHm),
                  profMs(tAfterBaseHm, tAfterSmoothRoads),
                  profMs(tAfterSmoothRoads, tAfterPhase3),
                  profMs(tAfterPhase3, tAfterCarvePads),
                  profMs(tAfterCarvePads, tAfterRecess),
                  profMs(tAfterRecess, tAfterBakeHm),
                  profMs(tAfterBakeHm, tAfterPhase5to8),
                  profMs(tAfterPhase5to8, tCityEnd),
                  profMs(tCityStart, tCityEnd));
    m_lastProfileSummary = cityProf;
}

} // namespace gtip
