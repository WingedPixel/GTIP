#include "city.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace gtip {

namespace {

constexpr float PIER_DECK_Y   = 1.75f;
constexpr float BRIDGE_DECK_Y = CityWorld::GROUND_LEVEL + 6.8f; // 9.2m -> ~7.5m+ clearance above ocean waves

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
        // Irrational rotation breaks axis-aligned grid artifacts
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

struct PierSpec {
    float minX, maxX;
    float minZ, maxZ;
    bool alongZ;      // true = extends +Z from North Quay; false = extends +X from West Industrial Quay
    float rampOrigin; // quay coordinate where ramp starts descending from GROUND_LEVEL to PIER_DECK_Y
};

// 4 Marina Piers along the North Harbor Quay + 2 Industrial Piers along the West Harbor Quay
constexpr std::array<PierSpec, 6> kPiers = {{
    // Marina piers (6.4m wide, 50m long, z = 182..232)
    { -69.2f, -62.8f, 182.0f, 232.0f, true,  182.0f },
    {  -9.2f,  -2.8f, 182.0f, 232.0f, true,  182.0f },
    {  54.8f,  61.2f, 182.0f, 232.0f, true,  182.0f },
    { 118.8f, 125.2f, 182.0f, 232.0f, true,  182.0f },
    // Industrial harbor piers (6.4m wide, 48m long, x = -112..-64)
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

// Signed distance to solid land island boundary (>0 on land, <0 in water)
inline float evaluateSolidLandSignedDist(float x, float z) {
    float coastWave = std::sin(x * 0.011f) * 14.0f + std::cos(z * 0.013f) * 14.0f
                    + std::sin((x + z) * 0.007f) * 10.0f;

    float halfX = 582.0f + coastWave * 0.55f;
    float minZ  = -582.0f - coastWave * 0.55f;
    float maxZ  = 536.0f + coastWave * 0.45f;

    float dWest  = x + halfX;
    float dEast  = halfX - x;
    float dNorth = z - minZ;
    float dSouth = maxZ - z;

    float outerDist = std::min(std::min(dWest, dEast), std::min(dNorth, dSouth));

    // Carve Harbor Marina Bay (x in [-112, +188], z >= +182)
    float bayX = std::min(x - (-112.0f), 188.0f - x);
    float bayZ = z - 182.0f;
    float inBay = std::min(bayX, bayZ);

    // Carve East Harbor Shipping Channel (x >= +180, z in [+234, +342])
    float chanX = x - 180.0f;
    float chanZ = std::min(z - 234.0f, 342.0f - z);
    float inChannel = std::min(chanX, chanZ);

    float carvedWater = std::max(inBay, inChannel);
    if (carvedWater > 0.0f) {
        return std::min(outerDist, -carvedWater);
    }

    float distToBayEdge = 1e6f;
    if (bayX > -120.0f && bayZ > -120.0f) {
        float dx = std::max(0.0f, -bayX);
        float dz = std::max(0.0f, -bayZ);
        distToBayEdge = std::sqrt(dx * dx + dz * dz);
    }
    float distToChanEdge = 1e6f;
    if (chanX > -120.0f && chanZ > -120.0f) {
        float dx = std::max(0.0f, -chanX);
        float dz = std::max(0.0f, -chanZ);
        distToChanEdge = std::sqrt(dx * dx + dz * dz);
    }

    return std::min(outerDist, std::min(distToBayEdge, distToChanEdge));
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

// 12 Iconic Robbable Stores: 3 Grand Banks, 3 Luxury Jewelry Stores, 6 Neighborhood Corner Stores
constexpr std::array<StoreBlueprint, 12> kStoreBlueprints = {{
    // 3 Grand Financial Banks
    {  1,  0, "FEDERAL IP RESERVE BANK", StoreType::Bank,         -11.0f,  0.0f, -HALF_PI, 28.0f, 17.0f, 22.0f, 30000, 4, {0.96f, 0.94f, 0.90f}, {1.00f, 0.80f, 0.28f} },
    { -2, -1, "METRO TRUST BANK",        StoreType::Bank,           0.0f, 11.0f,  0.0f,    28.0f, 16.5f, 22.0f, 26000, 4, {0.94f, 0.93f, 0.90f}, {1.00f, 0.78f, 0.25f} },
    {  2,  1, "HARBOR CAPITAL BANK",     StoreType::Bank,           0.0f, 11.0f,  0.0f,    28.0f, 17.5f, 22.0f, 32000, 4, {0.95f, 0.94f, 0.92f}, {0.96f, 0.82f, 0.34f} },
    // 3 Luxury Jewelry Stores
    { -1,  1, "VANDERBILT DIAMONDS",     StoreType::JewelryStore,   0.0f,-13.0f,  PI,      22.0f, 11.5f, 18.0f, 20000, 3, {0.98f, 0.96f, 0.94f}, {0.35f, 0.86f, 1.00f} },
    {  0, -2, "CROWN JEWELERS",          StoreType::JewelryStore,   0.0f, 13.0f,  0.0f,    22.0f, 11.5f, 18.0f, 18000, 3, {0.96f, 0.94f, 0.92f}, {1.00f, 0.72f, 0.32f} },
    {  2, -1, "APEX LUXURY WATCHES",     StoreType::JewelryStore, -13.0f,  0.0f, -HALF_PI, 22.0f, 12.0f, 18.0f, 22000, 3, {0.95f, 0.95f, 0.96f}, {0.42f, 0.92f, 1.00f} },
    // 6 Lively Corner Stores & Cafes
    {  0,  1, "DOWNTOWN EXPRESS",        StoreType::GeneralStore, -10.0f,-14.0f,  PI,      16.0f,  8.5f, 15.0f,  4500, 2, {0.96f, 0.90f, 0.84f}, {0.22f, 0.98f, 0.48f} },
    {  1,  1, "PIER MARKET",             StoreType::GeneralStore,   0.0f, 14.0f,  0.0f,    17.0f,  8.5f, 15.0f,  4200, 2, {0.95f, 0.92f, 0.86f}, {0.28f, 0.90f, 1.00f} },
    { -3,  0, "MIDTOWN BODEGA",          StoreType::GeneralStore,   0.0f,-14.0f,  PI,      16.0f,  8.5f, 15.0f,  3800, 2, {0.94f, 0.88f, 0.82f}, {1.00f, 0.56f, 0.18f} },
    { -1, -2, "GRAND AVE CAFE",          StoreType::GeneralStore,   0.0f, 14.0f,  0.0f,    16.0f,  8.5f, 15.0f,  4000, 2, {0.96f, 0.92f, 0.88f}, {1.00f, 0.42f, 0.62f} },
    {  3,  0, "BAYSIDE LIQUOR & DELI",   StoreType::GeneralStore, -14.0f,  0.0f, -HALF_PI, 16.0f,  8.5f, 15.0f,  3600, 2, {0.92f, 0.88f, 0.84f}, {0.96f, 0.84f, 0.24f} },
    {  1, -3, "COASTLINE MART",          StoreType::GeneralStore,   0.0f, 14.0f,  0.0f,    16.0f,  8.5f, 15.0f,  4000, 2, {0.94f, 0.92f, 0.88f}, {0.24f, 0.96f, 0.56f} }
}};

// Deferred building placement record (registered before heightmap carving, emitted after carving!)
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
    // Optional store metadata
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
    enum class Kind : uint8_t { Tree, Palm, Bush, Bench, TrashBin };
    Kind kind = Kind::Tree;
    float x = 0.0f;
    float z = 0.0f;
    float scale = 1.0f;
    float yaw = 0.0f;
    float gVar = 1.0f;
};

// Extract 6 normalized frustum planes (a,b,c,d: a*x+b*y+c*z+d >= 0 is inside) from column-major Vulkan VP
struct FrustumPlanes {
    std::array<Vec4, 6> p{};
    void fromViewProj(const Mat4& vp) {
        // Row r of column-major Mat4 is (vp.m[0+r], vp.m[4+r], vp.m[8+r], vp.m[12+r])
        auto row = [&](int r) -> Vec4 {
            return {vp.m[r], vp.m[4 + r], vp.m[8 + r], vp.m[12 + r]};
        };
        Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
        p[0] = r3 + r0; // Left
        p[1] = r3 - r0; // Right
        p[2] = r3 + r1; // Bottom
        p[3] = r3 - r1; // Top
        p[4] = r2;      // Near (Vulkan [0, 1] depth: z >= 0)
        p[5] = r3 - r2; // Far  (z <= w)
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
// Heightmap Sampling, Terrain Queries & Dynamic CDLOD Quadtree
// ============================================================================
float CityWorld::sampleHeightmapBilinear(float x, float z) const {
    if (m_heightmap.empty()) return GROUND_LEVEL;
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

    float h00 = m_heightmap[size_t(z0) * HEIGHTMAP_RES + size_t(x0)];
    float h10 = m_heightmap[size_t(z0) * HEIGHTMAP_RES + size_t(x1)];
    float h01 = m_heightmap[size_t(z1) * HEIGHTMAP_RES + size_t(x0)];
    float h11 = m_heightmap[size_t(z1) * HEIGHTMAP_RES + size_t(x1)];
    return lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);
}

bool CityWorld::isWater(float x, float z) const {
    if (pointOnPier(x, z)) return false;
    return evaluateSolidLandSignedDist(x, z) < 0.0f;
}

float CityWorld::getGroundHeight(float x, float z) const {
    float pierH = 0.0f;
    if (pointOnPier(x, z, &pierH)) {
        return pierH;
    }
    if (!m_heightmap.empty()) {
        return sampleHeightmapBilinear(x, z);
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
    if (pointOnPier(x, z)) return {0.0f, 1.0f, 0.0f};
    constexpr float eps = 1.6f;
    float hL = sampleHeightmapBilinear(x - eps, z);
    float hR = sampleHeightmapBilinear(x + eps, z);
    float hD = sampleHeightmapBilinear(x, z - eps);
    float hU = sampleHeightmapBilinear(x, z + eps);
    Vec3 n{-(hR - hL) / (2.0f * eps), 1.0f, -(hU - hD) / (2.0f * eps)};
    return normalize(n);
}

float CityWorld::getWaterDepth(float x, float z) const {
    float h = getGroundHeight(x, z);
    return h < WATER_LEVEL ? (WATER_LEVEL - h) : 0.0f;
}

DistrictType CityWorld::getDistrict(float x, float z) const {
    if (isWater(x, z)) return DistrictType::Ocean;
    if (x > 175.0f && z > 335.0f) return DistrictType::BeachCoast;
    if (x < -525.0f || x > 525.0f || z < -525.0f || z > 492.0f) return DistrictType::BeachCoast;
    if (x >= -128.0f && x <= 252.0f && z >= 136.0f && z <= 242.0f) return DistrictType::HarborMarina;
    if (x < -108.0f && z >= 136.0f) return DistrictType::IndustrialDocks;
    if (x >= -216.0f && x <= 216.0f && z >= -216.0f && z < 136.0f) return DistrictType::Downtown;
    if (z < -252.0f || (x < -288.0f && z < 136.0f)) return DistrictType::ResidentialHills;
    return DistrictType::Midtown;
}

void CityWorld::buildBaseHeightmap(uint32_t seed) {
    m_heightmap.assign(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, GROUND_LEVEL);
    m_biomeMap.assign(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, 0.66f);

    const float cellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);

    for (int iz = 0; iz < HEIGHTMAP_RES; ++iz) {
        float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
        for (int ix = 0; ix < HEIGHTMAP_RES; ++ix) {
            float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
            size_t idx = size_t(iz) * HEIGHTMAP_RES + size_t(ix);

            float sd = evaluateSolidLandSignedDist(wx, wz);
            if (sd < 0.0f) {
                float distOut = -sd;
                float harborDepth = -lerpf(1.1f, 6.5f, smoothstep(0.0f, 18.0f, distOut));
                float oceanExtra  = -lerpf(0.0f, 9.5f, smoothstep(45.0f, 260.0f, distOut));
                float seabedRipple = (terrainFbm(wx * 0.015f, wz * 0.015f, seed + 17u, 3) - 0.5f) * 1.4f;
                m_heightmap[idx] = harborDepth + oceanExtra + seabedRipple * smoothstep(2.0f, 25.0f, distOut);
                m_biomeMap[idx]  = 0.0f; // Underwater seabed
                continue;
            }

            // Harbor Marina Quay & Industrial Waterfront flat mask (keeps piers, docks & bridges crisp)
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

            // Multi-scale coastal metropolis topography (San Francisco / Los Santos style!)
            float macroFbm   = terrainFbm(wx * 0.0028f, wz * 0.0028f, seed, 5);
            float detailFbm  = terrainFbm(wx * 0.0085f, wz * 0.0085f, seed + 303u, 3);
            float ridgedHill = terrainRidgedFbm(wx * 0.0032f, wz * 0.0032f, seed + 709u, 4);

            // Broad northward climb from Harbor Bay (z=+180) up through Downtown to North Coastal Hills (z=-520)
            float northRise = smoothstep(160.0f, -490.0f, wz);
            // Westward coastal hills climb (x < -180)
            float westRise  = smoothstep(-140.0f, -500.0f, wx) * smoothstep(220.0f, -120.0f, wz);
            // East Midtown scenic ridge (x > 180, z < 150)
            float eastRidge = smoothstep(140.0f, 480.0f, wx) * smoothstep(190.0f, -260.0f, wz);

            // Downtown rolling Nob-Hill-like undulations (gentle enough for avenues, dramatic skyline!)
            float downtownRoll = (macroFbm * 10.5f + detailFbm * 3.0f) * (0.45f + 0.55f * northRise);

            // Residential Hills dramatic peaks (North & Northwest heights: 24m - 54m!)
            float hillZone = clampf(smoothstep(-165.0f, -340.0f, wz) + westRise * 0.85f, 0.0f, 1.0f);
            float hillElevation = hillZone * (14.0f + ridgedHill * 26.0f + macroFbm * 10.0f);

            // Midtown east/west coastal terraces (8m - 22m)
            float terraceElevation = eastRidge * (8.5f + macroFbm * 11.5f + ridgedHill * 6.0f);

            // South-east peninsula gentle coastal dunes
            float sePeninsula = smoothstep(170.0f, 340.0f, wx) * smoothstep(325.0f, 460.0f, wz);
            float duneElevation = sePeninsula * (3.0f + macroFbm * 8.5f);

            float inlandElev = GROUND_LEVEL + downtownRoll + hillElevation + terraceElevation + duneElevation;

            // Keep harbor quay, industrial pier approach & bridge banks anchored smoothly to GROUND_LEVEL
            inlandElev = lerpf(inlandElev, GROUND_LEVEL + detailFbm * 0.85f, quayFlatten);

            // Smooth outer shoreline ramp down to water level (0.0m) along sandy beaches
            bool nearConcreteQuay = (wx > -130.0f && wx < 205.0f && wz > 160.0f && wz < 410.0f) ||
                                    (wx > 170.0f && wz > 218.0f && wz < 358.0f);
            float beachBlend = nearConcreteQuay ? smoothstep(0.0f, 5.5f, sd) : smoothstep(0.0f, 44.0f, sd);
            float h = nearConcreteQuay
                          ? lerpf(GROUND_LEVEL - 0.15f, inlandElev, beachBlend)
                          : lerpf(0.04f, inlandElev, beachBlend);

            // Clamp playable ceiling cleanly
            m_heightmap[idx] = clampf(h, -18.0f, 58.0f);

            // Biome encoding: 0.0=seabed, 0.33=beach sand, 0.66=urban ground, 1.0=lush hillside grass
            float biome = 0.66f;
            if (!nearConcreteQuay && (sd < 34.0f || (wx > 175.0f && wz > 335.0f))) {
                biome = 0.33f; // Coastal beach sand
            } else if (hillZone > 0.28f || wz < -240.0f || (wx < -270.0f && wz < 130.0f) || eastRidge > 0.55f) {
                biome = 1.0f;  // Lush hillside grass & parkland
            } else if (wx < -515.0f || wx > 515.0f || wz < -515.0f || wz > 485.0f) {
                biome = 0.33f;
            }
            m_biomeMap[idx] = biome;
        }
    }
}

void CityWorld::smoothRoadCorridorsOnHeightmap() {
    if (m_heightmap.empty() || m_roadNodes.empty()) return;

    const float cellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);
    const float invCell  = 1.0f / cellSize;

    // Copy original heightmap as reference for smooth centerline sampling
    std::vector<float> orig = m_heightmap;
    auto sampleOrig = [&](float x, float z) -> float {
        float fx = clampf((x - TERRAIN_MIN) * invCell - 0.5f, 0.0f, float(HEIGHTMAP_RES - 1));
        float fz = clampf((z - TERRAIN_MIN) * invCell - 0.5f, 0.0f, float(HEIGHTMAP_RES - 1));
        int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
        int x1 = std::min(x0 + 1, HEIGHTMAP_RES - 1), z1 = std::min(z0 + 1, HEIGHTMAP_RES - 1);
        float tx = fx - float(x0), tz = fz - float(z0);
        float h00 = orig[size_t(z0) * HEIGHTMAP_RES + size_t(x0)];
        float h10 = orig[size_t(z0) * HEIGHTMAP_RES + size_t(x1)];
        float h01 = orig[size_t(z1) * HEIGHTMAP_RES + size_t(x0)];
        float h11 = orig[size_t(z1) * HEIGHTMAP_RES + size_t(x1)];
        return lerpf(lerpf(h00, h10, tx), lerpf(h01, h11, tx), tz);
    };

    // Precompute smooth elevation at every intersection node (average over 16m disk for gentle grades)
    std::vector<float> nodeElev(m_roadNodes.size(), GROUND_LEVEL);
    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const Vec2& p = m_roadNodes[i].pos;
        float sum = sampleOrig(p.x, p.y) * 2.0f
                  + sampleOrig(p.x + 8.0f, p.y) + sampleOrig(p.x - 8.0f, p.y)
                  + sampleOrig(p.x, p.y + 8.0f) + sampleOrig(p.x, p.y - 8.0f);
        nodeElev[i] = std::max(GROUND_LEVEL, sum / 6.0f);
    }

    // Two gentle Laplacian relaxation passes on intersection elevations so steep streets never have abrupt kinks
    for (int iter = 0; iter < 2; ++iter) {
        std::vector<float> nextElev = nodeElev;
        for (size_t i = 0; i < m_roadNodes.size(); ++i) {
            float sum = nodeElev[i] * 2.5f;
            float w = 2.5f;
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

    // Grade every road segment & intersection across road + sidewalk width (halfWidth = 11.5m + 6m shoulder)
    std::vector<float> accumH(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, 0.0f);
    std::vector<float> accumW(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, 0.0f);

    const float roadHalfW = ROAD_WIDTH * 0.5f + SIDEWALK_WIDTH; // 11.5m
    const float shoulder  = 6.5f;
    const float maxBand   = roadHalfW + shoulder;

    auto stampRoadSegment = [&](Vec2 a, float ha, Vec2 b, float hb) {
        float minX = std::min(a.x, b.x) - maxBand;
        float maxX = std::max(a.x, b.x) + maxBand;
        float minZ = std::min(a.y, b.y) - maxBand;
        float maxZ = std::max(a.y, b.y) + maxBand;

        int ix0 = std::clamp(int(std::floor((minX - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        int ix1 = std::clamp(int(std::ceil((maxX - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        int iz0 = std::clamp(int(std::floor((minZ - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        int iz1 = std::clamp(int(std::ceil((maxZ - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);

        Vec2 ab = b - a;
        float abLenSq = std::max(ab.lengthSq(), 1e-4f);

        for (int iz = iz0; iz <= iz1; ++iz) {
            float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
            for (int ix = ix0; ix <= ix1; ++ix) {
                float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                Vec2 ap{wx - a.x, wz - a.y};
                float t = clampf(dot(ap, ab) / abLenSq, 0.0f, 1.0f);
                Vec2 closest = a + ab * t;
                float dist = std::sqrt((wx - closest.x) * (wx - closest.x) + (wz - closest.y) * (wz - closest.y));
                if (dist >= maxBand) continue;

                // Smooth Hermite S-curve along segment length + flat cross-section across road width
                float tSmooth = t * t * (3.0f - 2.0f * t);
                float targetH = lerpf(ha, hb, lerpf(t, tSmooth, 0.35f));
                float w = (dist <= roadHalfW) ? 1.0f : (1.0f - smoothstep(roadHalfW, maxBand, dist));
                size_t idx = size_t(iz) * HEIGHTMAP_RES + size_t(ix);
                accumH[idx] += targetH * w;
                accumW[idx] += w;
            }
        }
    };

    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const auto& n = m_roadNodes[i];
        int nbX = n.neighbors[0];
        if (nbX >= 0) stampRoadSegment(n.pos, nodeElev[i], m_roadNodes[size_t(nbX)].pos, nodeElev[size_t(nbX)]);
        int nbZ = n.neighbors[2];
        if (nbZ >= 0) stampRoadSegment(n.pos, nodeElev[i], m_roadNodes[size_t(nbZ)].pos, nodeElev[size_t(nbZ)]);
    }

    for (size_t idx = 0; idx < m_heightmap.size(); ++idx) {
        if (accumW[idx] > 1e-4f) {
            float roadTarget = accumH[idx] / accumW[idx];
            float blend = clampf(accumW[idx], 0.0f, 1.0f);
            // Never push water below shoreline or lift seabed out of water
            if (m_heightmap[idx] > 0.3f) {
                m_heightmap[idx] = lerpf(m_heightmap[idx], roadTarget, blend);
            }
        }
    }
}

void CityWorld::carveBuildingPadsIntoHeightmap() {
    if (m_heightmap.empty() || m_carvedPads.empty()) return;

    const float cellSize = TERRAIN_SPAN / float(HEIGHTMAP_RES);
    const float invCell  = 1.0f / cellSize;

    // Two-pass pad carving:
    // Pass 1: Smooth graded retaining embankments (0 < d < skirtMargin) accumulated cleanly across neighbors.
    // Pass 2: Hard lock dead-flat horizontal terrace (d <= 0) so every building footprint is 100% level!
    std::vector<float> skirtSumH(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, 0.0f);
    std::vector<float> skirtSumW(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, 0.0f);
    std::vector<uint8_t> lockedFlat(size_t(HEIGHTMAP_RES) * HEIGHTMAP_RES, 0);

    for (const auto& pad : m_carvedPads) {
        float c = std::cos(pad.yaw);
        float s = std::sin(pad.yaw);
        float flatHW = pad.halfW + 1.35f; // Flat architectural terrace apron around walls
        float flatHD = pad.halfD + 1.35f;
        float extHW  = flatHW + pad.skirtMargin;
        float extHD  = flatHD + pad.skirtMargin;

        // World-space conservative AABB of rotated expanded pad
        float boundX = std::abs(c) * extHW + std::abs(s) * extHD;
        float boundZ = std::abs(s) * extHW + std::abs(c) * extHD;

        int ix0 = std::clamp(int(std::floor((pad.cx - boundX - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        int ix1 = std::clamp(int(std::ceil((pad.cx + boundX - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);
        int iz0 = std::clamp(int(std::floor((pad.cz - boundZ - TERRAIN_MIN) * invCell)), 0, HEIGHTMAP_RES - 1);
        int iz1 = std::clamp(int(std::ceil((pad.cz + boundZ - TERRAIN_MIN) * invCell)),  0, HEIGHTMAP_RES - 1);

        for (int iz = iz0; iz <= iz1; ++iz) {
            float wz = TERRAIN_MIN + (float(iz) + 0.5f) * cellSize;
            float dz = wz - pad.cz;
            for (int ix = ix0; ix <= ix1; ++ix) {
                float wx = TERRAIN_MIN + (float(ix) + 0.5f) * cellSize;
                float dx = wx - pad.cx;

                // Transform into building local frame (inverse rotateY(yaw))
                float lx =  c * dx - s * dz;
                float lz =  s * dx + c * dz;

                // Exact Euclidean signed distance to flat rectangle [-flatHW..flatHW] x [-flatHD..flatHD]
                float qx = std::abs(lx) - flatHW;
                float qz = std::abs(lz) - flatHD;
                float ox = std::max(qx, 0.0f);
                float oz = std::max(qz, 0.0f);
                float distOut = std::sqrt(ox * ox + oz * oz);
                if (distOut >= pad.skirtMargin) continue;

                size_t idx = size_t(iz) * HEIGHTMAP_RES + size_t(ix);
                if (qx <= 0.0f && qz <= 0.0f) {
                    // Inside building footprint -> dead-flat carved terrace pad!
                    m_heightmap[idx] = pad.targetY;
                    m_biomeMap[idx]  = pad.biomeValue;
                    lockedFlat[idx]  = 1;
                } else {
                    float w = 1.0f - smoothstep(0.0f, pad.skirtMargin, distOut);
                    skirtSumH[idx] += pad.targetY * w;
                    skirtSumW[idx] += w;
                    if (distOut < 1.8f && m_biomeMap[idx] > 0.4f) {
                        m_biomeMap[idx] = lerpf(m_biomeMap[idx], pad.biomeValue, 1.0f - distOut / 1.8f);
                    }
                }
            }
        }
    }

    // Apply smooth graded embankment slopes around every carved building pad (without breaking locked flat pads!)
    for (size_t idx = 0; idx < m_heightmap.size(); ++idx) {
        if (lockedFlat[idx]) continue;
        if (skirtSumW[idx] > 1e-4f && m_heightmap[idx] > 0.25f) {
            float avgPadH = skirtSumH[idx] / skirtSumW[idx];
            float blend = clampf(skirtSumW[idx], 0.0f, 1.0f);
            m_heightmap[idx] = lerpf(m_heightmap[idx], avgPadH, blend);
        }
    }
}

void CityWorld::bakeHeightmapGpuAndQuadtree() {
    const int N = HEIGHTMAP_RES;
    const float cellSize = TERRAIN_SPAN / float(N);
    const float inv2Cell = 1.0f / (2.0f * cellSize);

    m_heightmapGpuRgba16f.resize(size_t(N) * size_t(N) * 4u);

    for (int iz = 0; iz < N; ++iz) {
        int zm = std::max(iz - 1, 0);
        int zp = std::min(iz + 1, N - 1);
        for (int ix = 0; ix < N; ++ix) {
            int xm = std::max(ix - 1, 0);
            int xp = std::min(ix + 1, N - 1);

            size_t idx = size_t(iz) * size_t(N) + size_t(ix);
            float h  = m_heightmap[idx];
            float hL = m_heightmap[size_t(iz) * size_t(N) + size_t(xm)];
            float hR = m_heightmap[size_t(iz) * size_t(N) + size_t(xp)];
            float hD = m_heightmap[size_t(zm) * size_t(N) + size_t(ix)];
            float hU = m_heightmap[size_t(zp) * size_t(N) + size_t(ix)];

            Vec3 n = normalize(Vec3{-(hR - hL) * inv2Cell, 1.0f, -(hU - hD) * inv2Cell});

            size_t dst = idx * 4u;
            m_heightmapGpuRgba16f[dst + 0u] = floatToHalf(h);
            m_heightmapGpuRgba16f[dst + 1u] = floatToHalf(n.x);
            m_heightmapGpuRgba16f[dst + 2u] = floatToHalf(n.z);
            m_heightmapGpuRgba16f[dst + 3u] = floatToHalf(m_biomeMap[idx]);
        }
    }

    // Build complete 7-level CDLOD Quadtree bounds (levels 0..6, 5,461 nodes total)
    m_quadtreeBounds.assign(static_cast<size_t>(quadtreeTotalNodes(QUADTREE_MAX_LEVEL)), QuadtreeBounds{});

    // Leaf level (level = 6 => 64 x 64 leaves, each covering 16 x 16 heightmap texels = 25m x 25m)
    const int leafGrid = 1 << QUADTREE_MAX_LEVEL; // 64
    const int texelsPerLeaf = N / leafGrid;       // 16

    for (int lz = 0; lz < leafGrid; ++lz) {
        for (int lx = 0; lx < leafGrid; ++lx) {
            float mn = 1e9f;
            float mx = -1e9f;
            int z0 = std::max(lz * texelsPerLeaf - 1, 0);
            int z1 = std::min((lz + 1) * texelsPerLeaf + 1, N - 1);
            int x0 = std::max(lx * texelsPerLeaf - 1, 0);
            int x1 = std::min((lx + 1) * texelsPerLeaf + 1, N - 1);
            for (int iz = z0; iz <= z1; ++iz) {
                for (int ix = x0; ix <= x1; ++ix) {
                    float h = m_heightmap[size_t(iz) * size_t(N) + size_t(ix)];
                    mn = std::min(mn, h);
                    mx = std::max(mx, h);
                }
            }
            // Account for downward edge skirt depth
            m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(QUADTREE_MAX_LEVEL, lx, lz))] = {mn - 2.5f, mx + 0.5f};
        }
    }

    // Bottom-up min/max reduction from level 5 up to root level 0
    for (int level = QUADTREE_MAX_LEVEL - 1; level >= 0; --level) {
        int dim = 1 << level;
        for (int z = 0; z < dim; ++z) {
            for (int x = 0; x < dim; ++x) {
                const auto& c00 = m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2,     z * 2))];
                const auto& c10 = m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2 + 1, z * 2))];
                const auto& c01 = m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2,     z * 2 + 1))];
                const auto& c11 = m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(level + 1, x * 2 + 1, z * 2 + 1))];
                QuadtreeBounds b;
                b.minY = std::min(std::min(c00.minY, c10.minY), std::min(c01.minY, c11.minY));
                b.maxY = std::max(std::max(c00.maxY, c10.maxY), std::max(c01.maxY, c11.maxY));
                m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(level, x, z))] = b;
            }
        }
    }
}

void CityWorld::selectTerrainNodes(
    const Vec3& camPos,
    const Mat4& viewProj,
    bool frustumCull,
    int maxLodCap,
    std::vector<GpuTerrainNode>& outNodes) const
{
    outNodes.clear();
    if (m_quadtreeBounds.empty()) return;

    const int maxLevel = std::clamp(maxLodCap, 1, QUADTREE_MAX_LEVEL);
    FrustumPlanes frustum;
    if (frustumCull) {
        frustum.fromViewProj(viewProj);
    }

    // Distance split thresholds per level (level 0=1600m .. level 6=25m patch with 1.5625m quads)
    // Guarantees finest LOD 6 within ~95m, LOD 5 within ~190m, LOD 4 within ~370m, etc.
    constexpr std::array<float, QUADTREE_MAX_LEVEL + 1> kLodRange = {
        3600.0f, // L0 (1600m)
        1800.0f, // L1 (800m)
         920.0f, // L2 (400m)
         470.0f, // L3 (200m)
         235.0f, // L4 (100m)
         115.0f, // L5 (50m)
          60.0f  // L6 (25m finest)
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
        float morphStart = range * 0.68f;
        float morphEnd   = range * 0.98f;
        float skirtDepth = std::max(0.45f, size * 0.022f);
        GpuTerrainNode node;
        node.originSizeLevel = {minX, minZ, size, float(level)};
        node.morphSkirt      = {morphStart, morphEnd, skirtDepth, 16.0f};
        outNodes.push_back(node);
    };

    // Iterative explicit stack traversal (zero recursion overhead)
    struct StackItem {
        int level;
        int x;
        int z;
    };
    std::array<StackItem, 512> stack{};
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

        const QuadtreeBounds& b = m_quadtreeBounds[static_cast<size_t>(quadtreeNodeIndex(it.level, it.x, it.z))];

        if (frustumCull && !frustum.intersectsAABB(minX, b.minY, minZ, maxX, b.maxY, maxZ)) {
            continue;
        }

        float dist = distToAABB(minX, b.minY, minZ, maxX, b.maxY, maxZ);

        // Subdivide if camera is inside the child LOD range and we haven't reached maxLevel
        bool wantSubdivide = (it.level < maxLevel) && (dist < kLodRange[static_cast<size_t>(it.level + 1)]);
        // Always split root levels 0 & 1 so frustum culling & shadow/probe coverage stay tight
        if (it.level < 2 && it.level < maxLevel) wantSubdivide = true;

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

bool CityWorld::isOnRoad(float x, float z) const {
    if (evaluateSolidLandSignedDist(x, z) < 2.0f) return false;
    if (std::abs(x) > 516.0f || std::abs(z) > 516.0f) return false;

    float gx = std::round(x / BLOCK_SIZE) * BLOCK_SIZE;
    float gz = std::round(z / BLOCK_SIZE) * BLOCK_SIZE;
    float dx = std::abs(x - gx);
    float dz = std::abs(z - gz);
    float halfR = ROAD_WIDTH * 0.5f;

    bool nearRoadX = (dx <= halfR) && (std::abs(gx) <= 504.0f);
    bool nearRoadZ = (dz <= halfR) && (std::abs(gz) <= 504.0f);
    return nearRoadX || nearRoadZ;
}

bool CityWorld::isOnSidewalk(float x, float z) const {
    if (evaluateSolidLandSignedDist(x, z) < 2.0f) return false;
    if (std::abs(x) > 520.0f || std::abs(z) > 520.0f) return false;
    if (isOnRoad(x, z)) return false;

    float gx = std::round(x / BLOCK_SIZE) * BLOCK_SIZE;
    float gz = std::round(z / BLOCK_SIZE) * BLOCK_SIZE;
    float dx = std::abs(x - gx);
    float dz = std::abs(z - gz);
    float outerSW = ROAD_WIDTH * 0.5f + SIDEWALK_WIDTH;

    return (dx <= outerSW && std::abs(gx) <= 504.0f) ||
           (dz <= outerSW && std::abs(gz) <= 504.0f);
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
void CityWorld::addCollider(const AABB& box, DistrictType dist, bool isPier) {
    uint32_t id = static_cast<uint32_t>(m_colliders.size());
    m_colliders.push_back(BuildingCollider{box, dist, isPier});

    int x0 = std::clamp(int(std::floor((box.min.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((box.max.x - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((box.min.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((box.max.z - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            m_spatialGrid[static_cast<size_t>(gridIndex(gx, gz))].push_back(id);
        }
    }
}

bool CityWorld::resolveCircleCollision(Vec2& posXZ, float radius, float entityY, float entityHeight, Vec2* outNormal) const {
    if (m_spatialGrid.empty()) return false;

    int x0 = std::clamp(int(std::floor((posXZ.x - radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int x1 = std::clamp(int(std::floor((posXZ.x + radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z0 = std::clamp(int(std::floor((posXZ.y - radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int z1 = std::clamp(int(std::floor((posXZ.y + radius - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

    bool hitAny = false;
    Vec2 accumNormal{0.0f, 0.0f};
    std::array<uint32_t, 64> visited{};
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

                const auto& col = m_colliders[id];
                if (col.isPier && entityY >= col.box.max.y - 0.55f) continue;
                if (entityY + entityHeight <= col.box.min.y || entityY >= col.box.max.y) continue;

                float cx = clampf(posXZ.x, col.box.min.x, col.box.max.x);
                float cz = clampf(posXZ.y, col.box.min.z, col.box.max.z);
                float dx = posXZ.x - cx;
                float dz = posXZ.y - cz;
                float distSq = dx * dx + dz * dz;

                if (distSq < radius * radius) {
                    hitAny = true;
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
            }
        }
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

    float bestT = maxDist;
    Vec3 bestNormal{0.0f, 1.0f, 0.0f};
    bool hit = false;

    auto testBox = [&](const AABB& b) {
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
    };

    Vec3 endP = origin + d * maxDist;
    int gx0 = std::clamp(int(std::floor((std::min(origin.x, endP.x) - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int gx1 = std::clamp(int(std::floor((std::max(origin.x, endP.x) - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int gz0 = std::clamp(int(std::floor((std::min(origin.z, endP.z) - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);
    int gz1 = std::clamp(int(std::floor((std::max(origin.z, endP.z) - GRID_MIN) / GRID_CELL)), 0, GRID_DIM - 1);

    float rayLenXZ = std::sqrt(d.x * d.x + d.z * d.z) * maxDist;
    int steps = std::max(1, int(std::ceil(rayLenXZ / (GRID_CELL * 0.65f))));
    if (steps <= 96 && (gx1 - gx0 + 1) * (gz1 - gz0 + 1) > steps * 2) {
        int lastCell = -1;
        for (int s = 0; s <= steps; ++s) {
            float t = (float(s) / float(steps)) * std::min(bestT, maxDist);
            float px = origin.x + d.x * t;
            float pz = origin.z + d.z * t;
            int gx = int(std::floor((px - GRID_MIN) / GRID_CELL));
            int gz = int(std::floor((pz - GRID_MIN) / GRID_CELL));
            if (gx < 0 || gx >= GRID_DIM || gz < 0 || gz >= GRID_DIM) continue;
            int cell = gridIndex(gx, gz);
            if (cell == lastCell) continue;
            lastCell = cell;
            for (uint32_t id : m_spatialGrid[static_cast<size_t>(cell)]) {
                testBox(m_colliders[id].box);
            }
        }
    } else {
        for (int gz = gz0; gz <= gz1; ++gz) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                for (uint32_t id : m_spatialGrid[static_cast<size_t>(gridIndex(gx, gz))]) {
                    testBox(m_colliders[id].box);
                }
            }
        }
    }

    if (hit) {
        outHitDist = bestT;
        outNormal  = bestNormal;
    }
    return hit;
}

// ============================================================================
// Procedural Coastal Metropolis Generation (GTIP) — Heightmap + Carved Pads
// ============================================================================
void CityWorld::generate(uint32_t seed) {
    m_staticInstances.clear();
    m_colliders.clear();
    m_roadNodes.clear();
    m_streetLamps.clear();
    m_dockSpawns.clear();
    m_parkedCarSpawns.clear();
    m_pedSpawnPoints.clear();
    m_stores.clear();
    m_trafficSignals.clear();
    m_carvedPads.clear();
    m_spatialGrid.assign(size_t(GRID_DIM) * GRID_DIM, {});

    m_staticInstances.reserve(14000);
    m_colliders.reserve(1800);
    m_pedSpawnPoints.reserve(380);
    m_trafficSignals.reserve(240);
    m_carvedPads.reserve(700);

    Rng rng(seed);

    // ------------------------------------------------------------------------
    // PHASE 1: Road Intersection Graph (m_roadNodes on 72m grid, [-7..+7])
    // ------------------------------------------------------------------------
    constexpr int GMIN = -7;
    constexpr int GMAX =  7;
    constexpr int GSPAN = GMAX - GMIN + 1; // 15
    std::array<int, GSPAN * GSPAN> nodeGrid{};
    nodeGrid.fill(-1);

    auto gridIdx = [&](int gx, int gz) -> int {
        return (gz - GMIN) * GSPAN + (gx - GMIN);
    };

    for (int gz = GMIN; gz <= GMAX; ++gz) {
        for (int gx = GMIN; gx <= GMAX; ++gx) {
            float wx = float(gx) * BLOCK_SIZE;
            float wz = float(gz) * BLOCK_SIZE;
            if (evaluateSolidLandSignedDist(wx, wz) > 10.0f) {
                RoadNode node;
                node.pos = Vec2(wx, wz);
                node.hasTrafficLight = (std::abs(gx) <= 4 && std::abs(gz) <= 3);
                node.lightPhaseOffset = float(((gx * 3 + gz * 5) & 7)) * 1.5f;
                int id = static_cast<int>(m_roadNodes.size());
                m_roadNodes.push_back(node);
                nodeGrid[static_cast<size_t>(gridIdx(gx, gz))] = id;
            }
        }
    }

    auto edgeIsDryLand = [](const Vec2& a, const Vec2& b) -> bool {
        for (int s = 1; s <= 5; ++s) {
            float t = float(s) / 6.0f;
            float mx = lerpf(a.x, b.x, t);
            float mz = lerpf(a.y, b.y, t);
            if (evaluateSolidLandSignedDist(mx, mz) < 6.0f) return false;
        }
        return true;
    };

    constexpr int dx4[4] = { 1, -1,  0,  0 };
    constexpr int dz4[4] = { 0,  0,  1, -1 };

    for (int gz = GMIN; gz <= GMAX; ++gz) {
        for (int gx = GMIN; gx <= GMAX; ++gx) {
            int u = nodeGrid[static_cast<size_t>(gridIdx(gx, gz))];
            if (u < 0) continue;
            for (int d = 0; d < 4; ++d) {
                int nx = gx + dx4[d];
                int nz = gz + dz4[d];
                if (nx < GMIN || nx > GMAX || nz < GMIN || nz > GMAX) continue;
                int v = nodeGrid[static_cast<size_t>(gridIdx(nx, nz))];
                if (v < 0) continue;
                if (edgeIsDryLand(m_roadNodes[size_t(u)].pos, m_roadNodes[size_t(v)].pos)) {
                    m_roadNodes[size_t(u)].neighbors[d] = v;
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // PHASE 2: Generate 1024x1024 Base Heightmap & Smooth Road Corridors
    // ------------------------------------------------------------------------
    buildBaseHeightmap(seed);
    smoothRoadCorridorsOnHeightmap();

    // ------------------------------------------------------------------------
    // PHASE 3: Plan All Buildings, Stores, Parks & Carve Flat Footprints!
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
    std::vector<PendingCrateStack> pendingCrates;
    std::vector<PendingPark> pendingParks;
    std::vector<PendingProp> pendingProps;
    pendingBuildings.reserve(640);
    pendingCrates.reserve(120);
    pendingProps.reserve(1600);

    auto queueTree = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 4.0f) return;
        pendingProps.push_back({PendingProp::Kind::Tree, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.88f, 1.14f)});
    };
    auto queuePalm = [&](float tx, float tz, float scale, float yaw) {
        if (evaluateSolidLandSignedDist(tx, tz) < 2.5f) return;
        pendingProps.push_back({PendingProp::Kind::Palm, tx, tz, scale, yaw, rng.range(0.90f, 1.12f)});
    };
    auto queueBush = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 3.0f) return;
        pendingProps.push_back({PendingProp::Kind::Bush, tx, tz, scale, rng.range(0.0f, TWO_PI), rng.range(0.86f, 1.14f)});
    };
    auto queueBench = [&](float bx, float bz, float yaw) {
        if (evaluateSolidLandSignedDist(bx, bz) < 3.0f) return;
        pendingProps.push_back({PendingProp::Kind::Bench, bx, bz, 1.0f, yaw, 1.0f});
    };
    auto queueTrash = [&](float tx, float tz) {
        if (evaluateSolidLandSignedDist(tx, tz) < 3.0f) return;
        pendingProps.push_back({PendingProp::Kind::TrashBin, tx, tz, 1.0f, 0.0f, 1.0f});
    };

    auto registerBuildingWithPad = [&](PendingBuilding b, float skirtMargin = 6.0f) {
        float baseH = std::max(GROUND_LEVEL + 0.15f, sampleHeightmapBilinear(b.cx, b.cz));
        if (b.storeBp) {
            Vec3 fwd{std::sin(b.yaw), 0.0f, std::cos(b.yaw)};
            float entH = sampleHeightmapBilinear(b.cx + fwd.x * (b.d * 0.5f + 2.5f),
                                                 b.cz + fwd.z * (b.d * 0.5f + 2.5f));
            baseH = std::max(GROUND_LEVEL + 0.15f, 0.5f * (baseH + entH));
        }
        b.padY = baseH;
        m_carvedPads.push_back(BuildingPad{
            b.cx, b.cz, b.w * 0.5f, b.d * 0.5f, b.yaw, b.padY, skirtMargin, 0.66f
        });
        pendingBuildings.push_back(b);
    };

    auto findStoreBlueprint = [](int bx, int bz) -> const StoreBlueprint* {
        for (const auto& bp : kStoreBlueprints) {
            if (bp.bx == bx && bp.bz == bz) return &bp;
        }
        return nullptr;
    };

    // Harborfront promenade blocks recorded for flat quay pad
    struct PromenadeSpec { float px, pz, pw, pd; };
    std::vector<PromenadeSpec> promenades;

    for (int bz = -8; bz <= 7; ++bz) {
        for (int bx = -8; bx <= 7; ++bx) {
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
            bool insideRoadGrid = (bx >= -7 && bx <= 6 && bz >= -7 && bz <= 6);
            if (!insideRoadGrid) {
                if (evaluateSolidLandSignedDist(slabCX, slabCZ) > 12.0f) {
                    if (dist == DistrictType::BeachCoast) {
                        queuePalm(slabCX + rng.range(-14.0f, 14.0f), slabCZ + rng.range(-14.0f, 14.0f),
                                  rng.range(0.95f, 1.30f), rng.range(0.0f, TWO_PI));
                        if (rng.next01() < 0.65f) {
                            queuePalm(slabCX + rng.range(-16.0f, 16.0f), slabCZ + rng.range(-16.0f, 16.0f),
                                      rng.range(0.85f, 1.20f), rng.range(0.0f, TWO_PI));
                        }
                    } else if (rng.next01() < 0.78f) {
                        queueTree(slabCX + rng.range(-12.0f, 12.0f), slabCZ + rng.range(-12.0f, 12.0f), rng.range(0.95f, 1.45f));
                        if (rng.next01() < 0.55f) {
                            queueTree(slabCX + rng.range(-18.0f, 18.0f), slabCZ + rng.range(-18.0f, 18.0f), rng.range(0.85f, 1.35f));
                        }
                    }
                }
                continue;
            }

            // Harborfront Quay Promenade (z = 144..182, x in [-112..+188])
            if (bz == 2 && bx >= -2 && bx <= 2) {
                float promMinX = std::max(minX + 8.0f, -110.0f);
                float promMaxX = std::min(maxX - 8.0f, 186.0f);
                if (promMaxX > promMinX + 6.0f) {
                    float pw = promMaxX - promMinX;
                    float pd = 181.5f - 152.5f;
                    float px = (promMinX + promMaxX) * 0.5f;
                    float pz = (152.5f + 181.5f) * 0.5f;
                    promenades.push_back({px, pz, pw, pd});
                    m_carvedPads.push_back(BuildingPad{px, pz, pw * 0.5f, pd * 0.5f, 0.0f, GROUND_LEVEL, 4.0f, 0.66f});
                }
                continue;
            }

            if (slabW < 42.0f || slabD < 42.0f) continue;

            // Dedicated Robbable Store Lots (Banks, Jewelry Stores & Corner Stores)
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
                registerBuildingWithPad(sb, 5.5f);

                // Companion skyscraper/midrise behind storefront
                float bxBack = cx - fwd.x * 14.5f;
                float bzBack = cz - fwd.z * 14.5f;
                float compW = 22.0f, compD = 20.0f;
                float compH = (dist == DistrictType::Downtown) ? rng.range(52.0f, 84.0f) : rng.range(24.0f, 40.0f);
                bool glassComp = (dist == DistrictType::Downtown);
                PendingBuilding cb;
                cb.mesh = glassComp ? MeshID::SkyscraperGlass : MeshID::MidriseBuilding;
                cb.cx = bxBack;
                cb.cz = bzBack;
                cb.yaw = 0.0f;
                cb.w = compW;
                cb.h = compH;
                cb.d = compD;
                cb.tint = glassComp ? glassTints[rng.nextU32() % glassTints.size()]
                                    : midriseTints[rng.nextU32() % midriseTints.size()];
                cb.mat = glassComp ? MaterialType::GlassFacade : MaterialType::BrickFacade;
                cb.rough = glassComp ? 0.16f : 0.72f;
                cb.metal = glassComp ? 0.40f : 0.06f;
                cb.emissive = 1.0f;
                cb.dist = dist;
                registerBuildingWithPad(cb, 5.5f);

                Vec3 sideBase = Vec3{sb.cx, 0.0f, sb.cz} + fwd * (bp->depth * 0.5f + 1.4f);
                queueBush(sideBase.x + right.x * (bp->width * 0.42f), sideBase.z + right.z * (bp->width * 0.42f), 0.92f);
                queueBush(sideBase.x - right.x * (bp->width * 0.42f), sideBase.z - right.z * (bp->width * 0.42f), 0.92f);
                queueBench(sideBase.x + right.x * (bp->width * 0.26f) + fwd.x * 1.4f,
                           sideBase.z + right.z * (bp->width * 0.26f) + fwd.z * 1.4f, bp->facingYaw);
                queueTrash(sideBase.x - right.x * (bp->width * 0.30f) + fwd.x * 1.3f,
                           sideBase.z - right.z * (bp->width * 0.30f) + fwd.z * 1.3f);
                continue;
            }

            // District-Specific Architectural Population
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
                    registerBuildingWithPad(b, 6.5f);

                    queueTree(cx - 22.5f, cz - 22.5f, 1.05f);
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
                        registerBuildingWithPad(b, 6.5f);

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
                            registerBuildingWithPad(b, 5.5f);
                        }
                    }
                }
            } else if (dist == DistrictType::Midtown || dist == DistrictType::HarborMarina) {
                bool isParkBlock = (bx == 3 && bz == -1) || (bx == -4 && bz == 0) || (bx == -2 && bz == 1);
                if (isParkBlock) {
                    float parkY = std::max(GROUND_LEVEL + 0.2f, sampleHeightmapBilinear(cx, cz));
                    m_carvedPads.push_back(BuildingPad{cx, cz, 22.0f, 22.0f, 0.0f, parkY, 6.5f, 1.0f});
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
                            registerBuildingWithPad(b, 5.5f);
                        }
                    }
                }
            } else if (dist == DistrictType::IndustrialDocks) {
                bool containerYard = ((bx + bz) & 1) == 0;
                if (containerYard) {
                    float yardY = std::max(GROUND_LEVEL + 0.1f, sampleHeightmapBilinear(cx, cz));
                    m_carvedPads.push_back(BuildingPad{cx, cz, 22.0f, 18.0f, 0.0f, yardY, 6.0f, 0.66f});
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
                    registerBuildingWithPad(b, 6.0f);
                }
            } else {
                // Residential Hills & Sunny Beach Coast: hillside villas carve terraced pads into the slopes!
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
                        // Wider graded embankment skirt on dramatic hillsides!
                        registerBuildingWithPad(b, 7.5f);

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
    // PHASE 4: Carve ALL Building Footprints Into Heightmap & Bake Quadtree!
    // ------------------------------------------------------------------------
    carveBuildingPadsIntoHeightmap();
    bakeHeightmapGpuAndQuadtree();

    // ------------------------------------------------------------------------
    // PHASE 5: Emit Terrain-Conforming Subdivided Roads, Sidewalks & Street Props
    // ------------------------------------------------------------------------
    auto placeTrafficGantry = [&](int nodeIdx, float px, float pz, float yaw, bool controlsXAxis) {
        float gy = getGroundHeight(px, pz) + 0.18f;
        Mat4 m = Mat4::trs({px, gy, pz}, yaw, 0.0f, 0.0f, Vec3(1.0f));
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
    };

    // Helper: emits a subdivided pitched asphalt strip + optional left/right raised concrete sidewalks
    auto emitSlopedRoadArm = [&](Vec2 a, Vec2 b, float yaw, bool emitSidewalks) {
        constexpr int SUBDIV = 6;
        Vec2 ab = b - a;
        float totalLen = ab.length();
        if (totalLen <= ROAD_WIDTH + 1.0f) return;
        Vec2 dir = ab / totalLen;
        Vec2 perp{-dir.y, dir.x}; // Right-hand perpendicular in XZ

        float startD = ROAD_WIDTH * 0.5f - 0.15f;
        float endD   = totalLen - ROAD_WIDTH * 0.5f + 0.15f;
        float span   = endD - startD;
        float step   = span / float(SUBDIV);

        for (int s = 0; s < SUBDIV; ++s) {
            float d0 = startD + float(s) * step;
            float d1 = startD + float(s + 1) * step;
            Vec2 p0 = a + dir * d0;
            Vec2 p1 = a + dir * d1;
            Vec2 pm = (p0 + p1) * 0.5f;

            float h0 = getGroundHeight(p0.x, p0.y);
            float h1 = getGroundHeight(p1.x, p1.y);
            float hm = 0.5f * (h0 + h1) + 0.10f;
            float dh = h1 - h0;
            float pitch = -std::atan2(dh, step);
            float len3D = std::sqrt(step * step + dh * dh) + 0.20f;

            m_staticInstances.push_back(makeStaticInst(
                MeshID::RoadSegment,
                Mat4::trs({pm.x, hm, pm.y}, yaw, pitch, 0.0f, {ROAD_WIDTH, 1.0f, len3D}),
                {1.0f, 1.0f, 1.0f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, false
            ));

            if (emitSidewalks) {
                float swOff = ROAD_WIDTH * 0.5f + SIDEWALK_WIDTH * 0.5f + 0.04f;
                for (float side : {-1.0f, 1.0f}) {
                    Vec2 sp = pm + perp * (side * swOff);
                    if (evaluateSolidLandSignedDist(sp.x, sp.y) < 3.5f) continue;
                    // Sidewalk block sits from local y=0..1, so shift down by 1.0m to embed solid concrete curb!
                    float swH = 1.20f;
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

    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const auto& n = m_roadNodes[i];
        int gx = int(std::round(n.pos.x / BLOCK_SIZE));
        int gz = int(std::round(n.pos.y / BLOCK_SIZE));

        // Sloped intersection asphalt pad conforming to local terrain normal
        float hNode = getGroundHeight(n.pos.x, n.pos.y) + 0.09f;
        Vec3 nNode = getGroundNormal(n.pos.x, n.pos.y);
        float slopeZ = -nNode.z / std::max(nNode.y, 0.25f);
        float slopeX = -nNode.x / std::max(nNode.y, 0.25f);
        float nodePitch = -std::atan(slopeZ);
        float nodeRoll  =  std::atan(slopeX);

        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({n.pos.x, hNode, n.pos.y}, 0.0f, nodePitch, nodeRoll, {ROAD_WIDTH + 0.3f, 1.0f, ROAD_WIDTH + 0.3f}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.78f, 0.0f, 0.0f, false
        ));

        int deg = 0;
        for (int d = 0; d < 4; ++d) {
            if (n.neighbors[d] >= 0) ++deg;
        }

        // Traffic Light Gantries at major Downtown & Midtown intersections
        bool inSignalCore = (std::abs(gx) <= 3 && std::abs(gz) <= 2) ||
                            (std::abs(gx) <= 4 && std::abs(gz) <= 3 && ((gx + gz) & 1) == 0);
        if (n.hasTrafficLight && deg >= 3 && inSignalCore) {
            float off = ROAD_WIDTH * 0.5f + 1.35f;
            if (evaluateSolidLandSignedDist(n.pos.x + off, n.pos.y + off) > 3.0f) {
                placeTrafficGantry(static_cast<int>(i), n.pos.x + off, n.pos.y + off, PI, true);
            }
            if (evaluateSolidLandSignedDist(n.pos.x - off, n.pos.y - off) > 3.0f) {
                placeTrafficGantry(static_cast<int>(i), n.pos.x - off, n.pos.y - off, HALF_PI, false);
            }
        }

        // Roadside Fire Hydrant, Blue Mailbox & Trash Bin
        if (std::abs(gx) <= 4 && std::abs(gz) <= 3 && deg >= 3) {
            float curbOff = ROAD_WIDTH * 0.5f + 0.95f;
            float hx = n.pos.x - curbOff;
            float hz = n.pos.y + curbOff + 3.2f;
            if (evaluateSolidLandSignedDist(hx, hz) > 4.0f) {
                float hy = getGroundHeight(hx, hz) + 0.20f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::FireHydrant,
                    Mat4::trs({hx, hy, hz}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.88f, 0.14f, 0.10f}, MaterialType::CarPaint, 0.24f, 0.45f, 0.0f, true
                ));
            }
            if (((gx + gz) & 1) == 0) {
                float mx = n.pos.x + curbOff + 0.6f;
                float mz = n.pos.y - curbOff - 3.6f;
                if (evaluateSolidLandSignedDist(mx, mz) > 4.0f) {
                    float my = getGroundHeight(mx, mz) + 0.20f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::Mailbox,
                        Mat4::trs({mx, my, mz}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.14f, 0.30f, 0.66f}, MaterialType::CarPaint, 0.26f, 0.42f, 0.0f, true
                    ));
                }
            }
            if (((gx * 3 + gz) & 1) == 0) {
                float tx = n.pos.x + curbOff + 0.5f;
                float tz = n.pos.y + curbOff + 3.4f;
                if (evaluateSolidLandSignedDist(tx, tz) > 4.0f) {
                    float ty = getGroundHeight(tx, tz) + 0.20f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::TrashBin,
                        Mat4::trs({tx, ty, tz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                    ));
                }
            }
        }

        // +X Road Arm (dir 0)
        int nbX = n.neighbors[0];
        if (nbX >= 0) {
            const auto& m = m_roadNodes[size_t(nbX)];
            float midX = (n.pos.x + m.pos.x) * 0.5f;
            bool urbanSW = (std::abs(gx) <= 5 && std::abs(gz) <= 5);
            emitSlopedRoadArm(n.pos, m.pos, HALF_PI, urbanSW);

            bool placeLamp = (std::abs(n.pos.x) <= 440.0f && std::abs(n.pos.y) <= 440.0f) && ((gz & 1) == 0);
            if (placeLamp) {
                float lz = n.pos.y - (ROAD_WIDTH * 0.5f + 1.25f);
                float ly = getGroundHeight(midX, lz) + 0.18f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::StreetLamp,
                    Mat4::trs({midX, ly, lz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
                ));
                m_streetLamps.push_back(StreetLampInfo{{midX, ly + 7.15f, lz + 2.15f}, 0.0f});
            }

            if (std::abs(gx) <= 4 && std::abs(gz) <= 3) {
                float swZ = n.pos.y - (ROAD_WIDTH * 0.5f + 1.85f);
                bool coastalAv = (gz >= 2 || std::abs(gx) >= 4);
                for (float dxOff : {-14.0f, 14.0f}) {
                    float tx = midX + dxOff;
                    if (evaluateSolidLandSignedDist(tx, swZ) > 5.0f) {
                        float ty = getGroundHeight(tx, swZ) + 0.18f;
                        if (coastalAv) {
                            Mat4 pm = Mat4::trs({tx, ty, swZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.88f, 1.08f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, pm, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, pm, {0.88f, 1.00f, 0.84f}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
                        } else if (((gx + gz) & 1) == 0) {
                            Mat4 tm = Mat4::trs({tx, ty, swZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.76f, 0.94f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeTrunk, tm, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeCanopy, tm, {0.88f, 1.00f, 0.86f}, MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true));
                        }
                        m_staticInstances.push_back(makeStaticInst(
                            MeshID::BushCluster,
                            Mat4::trs({tx, ty, swZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(0.72f)),
                            {0.86f, 0.98f, 0.84f}, MaterialType::Foliage, 0.78f, 0.0f, 0.0f, false
                        ));
                    }
                }
            }

            // Bus stop along prime E-W boulevards
            if (std::abs(gx) <= 3 && (gz == 0 || gz == 2 || gz == -2) && ((gx & 1) == 0)) {
                float bsz = n.pos.y + (ROAD_WIDTH * 0.5f + 2.1f);
                if (evaluateSolidLandSignedDist(midX + 6.0f, bsz) > 4.0f) {
                    float bsy = getGroundHeight(midX + 6.0f, bsz) + 0.18f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::BusStop,
                        Mat4::trs({midX + 6.0f, bsy, bsz}, PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.94f, 0.96f, 0.98f}, MaterialType::WoodMetal, 0.34f, 0.65f, 0.0f, true
                    ));
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::TrashBin,
                        Mat4::trs({midX + 8.9f, getGroundHeight(midX + 8.9f, bsz) + 0.18f, bsz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                    ));
                    m_pedSpawnPoints.push_back({midX + 5.2f, getGroundHeight(midX + 5.2f, bsz - 1.0f), bsz - 1.0f});
                    m_pedSpawnPoints.push_back({midX + 7.0f, getGroundHeight(midX + 7.0f, bsz - 1.0f), bsz - 1.0f});
                }
            }

            if (std::abs(n.pos.x) <= 360.0f && std::abs(n.pos.y) <= 220.0f && m_parkedCarSpawns.size() < 56) {
                if (rng.next01() < 0.40f || (std::abs(n.pos.x) <= 72.0f && std::abs(n.pos.y) <= 72.0f)) {
                    float cxCar = midX - 10.0f;
                    float czCar = n.pos.y + 5.6f;
                    m_parkedCarSpawns.push_back({cxCar, getGroundHeight(cxCar, czCar), czCar});
                }
            }
        }

        // +Z Road Arm (dir 2)
        int nbZ = n.neighbors[2];
        if (nbZ >= 0) {
            const auto& m = m_roadNodes[size_t(nbZ)];
            float midZ = (n.pos.y + m.pos.y) * 0.5f;
            bool urbanSW = (std::abs(gx) <= 5 && std::abs(gz) <= 5);
            emitSlopedRoadArm(n.pos, m.pos, 0.0f, urbanSW);

            bool placeLamp = (std::abs(n.pos.x) <= 440.0f && std::abs(n.pos.y) <= 440.0f) && ((gx & 1) == 0);
            if (placeLamp) {
                float lx = n.pos.x - (ROAD_WIDTH * 0.5f + 1.25f);
                float ly = getGroundHeight(lx, midZ) + 0.18f;
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::StreetLamp,
                    Mat4::trs({lx, ly, midZ}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
                ));
                m_streetLamps.push_back(StreetLampInfo{{lx + 2.15f, ly + 7.15f, midZ}, HALF_PI});
            }

            if (std::abs(gx) <= 4 && std::abs(gz) <= 3) {
                float swX = n.pos.x - (ROAD_WIDTH * 0.5f + 1.85f);
                bool coastalAv = (gz >= 1 || std::abs(gx) >= 4);
                for (float dzOff : {-14.0f, 14.0f}) {
                    float tz = midZ + dzOff;
                    if (evaluateSolidLandSignedDist(swX, tz) > 5.0f) {
                        float ty = getGroundHeight(swX, tz) + 0.18f;
                        if (coastalAv || gx == 0) {
                            Mat4 pm = Mat4::trs({swX, ty, tz}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.88f, 1.08f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, pm, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, pm, {0.88f, 1.00f, 0.84f}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
                        } else if (((gx + gz) & 1) == 1) {
                            Mat4 tm = Mat4::trs({swX, ty, tz}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.78f, 0.96f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeTrunk, tm, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeCanopy, tm, {0.88f, 1.00f, 0.86f}, MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true));
                        }
                        if (gx == 0 || ((gx + gz) & 1) == 0) {
                            float by = getGroundHeight(swX - 0.5f, midZ) + 0.18f;
                            m_staticInstances.push_back(makeStaticInst(
                                MeshID::BenchProp,
                                Mat4::trs({swX - 0.5f, by, midZ}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                                {0.86f, 0.68f, 0.48f}, MaterialType::WoodMetal, 0.68f, 0.15f, 0.0f, true
                            ));
                        }
                    }
                }
            }

            if (std::abs(gz) <= 2 && (gx == 0 || gx == -2 || gx == 2) && ((gz & 1) == 0)) {
                float bsx = n.pos.x + (ROAD_WIDTH * 0.5f + 2.1f);
                if (evaluateSolidLandSignedDist(bsx, midZ - 6.0f) > 4.0f) {
                    float bsy = getGroundHeight(bsx, midZ - 6.0f) + 0.18f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::BusStop,
                        Mat4::trs({bsx, bsy, midZ - 6.0f}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.94f, 0.96f, 0.98f}, MaterialType::WoodMetal, 0.34f, 0.65f, 0.0f, true
                    ));
                    m_pedSpawnPoints.push_back({bsx - 1.0f, getGroundHeight(bsx - 1.0f, midZ - 6.0f), midZ - 6.0f});
                }
            }

            if (std::abs(n.pos.x) <= 360.0f && std::abs(n.pos.y) <= 220.0f && m_parkedCarSpawns.size() < 56) {
                if (rng.next01() < 0.38f || (std::abs(n.pos.x) <= 72.0f && std::abs(n.pos.y) <= 72.0f)) {
                    float cxCar = n.pos.x + 5.6f;
                    float czCar = midZ + 8.0f;
                    m_parkedCarSpawns.push_back({cxCar, getGroundHeight(cxCar, czCar), czCar});
                }
            }
        }
    }

    // Prominent parked cars right around Downtown spawn (0, 0)
    const std::array<Vec2, 4> heroParkedXZ = {{{5.6f, 26.0f}, {-5.6f, -28.0f}, {28.0f, 5.6f}, {-30.0f, -5.6f}}};
    for (int k = 3; k >= 0; --k) {
        Vec2 p = heroParkedXZ[size_t(k)];
        m_parkedCarSpawns.insert(m_parkedCarSpawns.begin(), {p.x, getGroundHeight(p.x, p.y), p.y});
    }

    // ------------------------------------------------------------------------
    // PHASE 6: Emit Carved-Pad Buildings, Foundation Plinths, Stores, Parks & Props
    // ------------------------------------------------------------------------
    // Harborfront Quay Promenades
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

    // Pedestrian spawns around every urban city block
    float pedOff = (BLOCK_SIZE - ROAD_WIDTH - 0.08f) * 0.5f - 1.8f;
    for (int bz = -7; bz <= 6; ++bz) {
        for (int bx = -7; bx <= 6; ++bx) {
            if (bz == 2 && bx >= -2 && bx <= 2) continue;
            float cx = (float(bx) + 0.5f) * BLOCK_SIZE;
            float cz = (float(bz) + 0.5f) * BLOCK_SIZE;
            if (evaluateSolidLandSignedDist(cx, cz) < 20.0f) continue;
            DistrictType dist = getDistrict(cx, cz);
            auto pushPed = [&](float px, float pz) {
                if (evaluateSolidLandSignedDist(px, pz) > 4.0f) {
                    m_pedSpawnPoints.push_back({px, getGroundHeight(px, pz) + 0.18f, pz});
                }
            };
            if (dist == DistrictType::Downtown || dist == DistrictType::Midtown || dist == DistrictType::HarborMarina) {
                pushPed(cx - pedOff, cz + rng.range(-18.0f, 18.0f));
                pushPed(cx + pedOff, cz + rng.range(-18.0f, 18.0f));
                if (dist == DistrictType::Downtown || ((bx + bz) & 1) == 0) {
                    pushPed(cx + rng.range(-18.0f, 18.0f), cz - pedOff);
                    pushPed(cx + rng.range(-18.0f, 18.0f), cz + pedOff);
                }
            } else if (((bx + bz) & 1) == 0) {
                pushPed(cx - pedOff, cz);
            }
        }
    }

    // Emit every carved-pad building + concrete architectural foundation plinth + elevated AABB collider!
    for (const auto& b : pendingBuildings) {
        Vec3 bPos{b.cx, b.padY, b.cz};
        m_staticInstances.push_back(makeStaticInst(
            b.mesh,
            Mat4::trs(bPos, b.yaw, 0.0f, 0.0f, {b.w, b.h, b.d}),
            b.tint, b.mat, b.rough, b.metal, b.emissive, true
        ));

        // Architectural concrete foundation terrace plinth embedded 3.2m into the carved pad (zero hillside gaps!)
        if (b.addPlinth) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({b.cx, b.padY + 0.03f, b.cz}, b.yaw, 0.0f, 0.0f, {b.w + 1.6f, 3.2f, b.d + 1.6f}),
                {0.78f, 0.77f, 0.75f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, false
            ));
        }

        float ca = std::abs(std::cos(b.yaw));
        float sa = std::abs(std::sin(b.yaw));
        float hw = (ca * b.w + sa * b.d) * b.colliderScale;
        float hd = (sa * b.w + ca * b.d) * b.colliderScale;
        addCollider(AABB{{b.cx - hw, b.padY - 2.0f, b.cz - hd},
                         {b.cx + hw, b.padY + b.h,  b.cz + hd}}, b.dist, false);

        if (b.storeBp) {
            const StoreBlueprint* bp = b.storeBp;
            Vec3 fwd{std::sin(bp->facingYaw), 0.0f, std::cos(bp->facingYaw)};
            Vec3 right{std::cos(bp->facingYaw), 0.0f, -std::sin(bp->facingYaw)};

            float signOut = (bp->type == StoreType::JewelryStore) ? (bp->depth * 0.5f + 0.36f)
                                                                  : (bp->depth * 0.5f + 0.24f);
            float signY = (bp->type == StoreType::Bank) ? (bp->height * 0.80f) : (bp->height * 0.72f);
            Vec3 signPos = bPos + fwd * signOut + Vec3(0.0f, signY, 0.0f);
            m_staticInstances.push_back(makeStaticInst(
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

    // Emit industrial container yard stacks on their carved flat yard pads
    for (const auto& cs : pendingCrates) {
        float cw = 3.2f, ch = 2.9f, cl = 8.4f;
        for (int st = 0; st < cs.stackH; ++st) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::CrateProp,
                Mat4::trs({cs.px, cs.padY + float(st) * ch, cs.pz}, HALF_PI, 0.0f, 0.0f, {cw, ch, cl}),
                cs.colors[size_t(st)], MaterialType::WoodMetal, 0.56f, 0.55f, 0.0f, true
            ));
        }
        addCollider(AABB{{cs.px - 4.3f, cs.padY - 1.0f, cs.pz - 1.7f},
                         {cs.px + 4.3f, cs.padY + float(cs.stackH) * 2.95f, cs.pz + 1.7f}}, cs.dist, false);
    }

    // Emit pocket park pedestrian spawns
    for (const auto& pk : pendingParks) {
        m_pedSpawnPoints.push_back({pk.cx - 5.0f, pk.padY, pk.cz});
        m_pedSpawnPoints.push_back({pk.cx + 5.0f, pk.padY, pk.cz});
    }

    // Emit ALL queued trees, palms, bushes, benches & trash bins at exact final carved heightmap elevation!
    for (const auto& pr : pendingProps) {
        float gy = getGroundHeight(pr.x, pr.z);
        if (gy < 0.35f) continue;
        if (pr.kind == PendingProp::Kind::Tree) {
            Mat4 m = Mat4::trs({pr.x, gy - 0.10f, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(pr.scale));
            m_staticInstances.push_back(makeStaticInst(MeshID::TreeTrunk, m, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(MeshID::TreeCanopy, m, {0.88f * pr.gVar, 1.00f * pr.gVar, 0.86f * pr.gVar}, MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true));
            addCollider(AABB{{pr.x - 0.36f * pr.scale, gy - 1.0f, pr.z - 0.36f * pr.scale},
                             {pr.x + 0.36f * pr.scale, gy + 3.4f * pr.scale, pr.z + 0.36f * pr.scale}},
                        getDistrict(pr.x, pr.z), false);
        } else if (pr.kind == PendingProp::Kind::Palm) {
            Mat4 m = Mat4::trs({pr.x, gy - 0.10f, pr.z}, pr.yaw, 0.0f, 0.0f, Vec3(pr.scale));
            m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, m, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
            m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, m, {0.86f * pr.gVar, 1.00f * pr.gVar, 0.82f * pr.gVar}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
            addCollider(AABB{{pr.x - 0.30f * pr.scale, gy - 1.0f, pr.z - 0.30f * pr.scale},
                             {pr.x + 0.30f * pr.scale, gy + 4.5f * pr.scale, pr.z + 0.30f * pr.scale}},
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
    // ------------------------------------------------------------------------
    for (float bridgeX : {288.0f, 432.0f}) {
        float spanLen   = 112.0f;
        float bridgeW   = 20.0f;
        float bridgeH   = 18.0f;
        float channelCZ = 288.0f;

        m_staticInstances.push_back(makeStaticInst(
            MeshID::BridgeDeck,
            Mat4::trs({bridgeX, BRIDGE_DECK_Y, channelCZ}, 0.0f, 0.0f, 0.0f, {bridgeW, bridgeH, spanLen}),
            {0.96f, 0.94f, 0.92f}, MaterialType::WoodMetal, 0.42f, 0.62f, 0.0f, true
        ));

        float rampLen = 46.0f;
        float hNorth = getGroundHeight(bridgeX, 188.0f);
        float hSouth = getGroundHeight(bridgeX, 388.0f);
        float rampPitchN = std::atan2(BRIDGE_DECK_Y - hNorth, rampLen);
        float rampPitchS = std::atan2(BRIDGE_DECK_Y - hSouth, rampLen);

        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({bridgeX, (hNorth + BRIDGE_DECK_Y) * 0.5f, 211.0f}, 0.0f, -rampPitchN, 0.0f, {ROAD_WIDTH + 2.0f, 1.0f, rampLen + 2.0f}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, true
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({bridgeX, (hSouth + BRIDGE_DECK_Y) * 0.5f, 365.0f}, 0.0f, rampPitchS, 0.0f, {ROAD_WIDTH + 2.0f, 1.0f, rampLen + 2.0f}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, true
        ));

        for (float bankZ : {234.0f, 342.0f}) {
            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({bridgeX, BRIDGE_DECK_Y - 0.3f, bankZ}, 0.0f, 0.0f, 0.0f, {bridgeW, BRIDGE_DECK_Y + 4.0f, 8.0f}),
                {0.72f, 0.71f, 0.69f}, MaterialType::Concrete, 0.86f, 0.0f, 0.0f, true
            ));
            addCollider(AABB{{bridgeX - bridgeW * 0.5f, -4.0f, bankZ - 4.0f},
                             {bridgeX + bridgeW * 0.5f, BRIDGE_DECK_Y, bankZ + 4.0f}}, DistrictType::HarborMarina, false);
        }

        for (float lz : {256.0f, 288.0f, 320.0f}) {
            m_streetLamps.push_back(StreetLampInfo{{bridgeX - 7.5f, BRIDGE_DECK_Y + 6.5f, lz}, HALF_PI});
            m_streetLamps.push_back(StreetLampInfo{{bridgeX + 7.5f, BRIDGE_DECK_Y + 6.5f, lz}, -HALF_PI});
        }
    }
}

} // namespace gtip
