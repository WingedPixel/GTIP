#include "city.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace gtip {

namespace {

constexpr float PIER_DECK_Y   = 1.75f;
constexpr float BRIDGE_DECK_Y = CityWorld::GROUND_LEVEL + 6.8f; // 9.2m -> ~7.5m+ clearance above ocean waves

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
    float offsetX;   // Offset from block center
    float offsetZ;
    float facingYaw; // Direction front entrance (+Z local) faces
    float width;
    float height;
    float depth;
    int maxLoot;
    int wantedStars;
    Vec3 buildingTint;
    Vec3 neonColor;
};

// 12 Iconic Robbable Stores: 3 Grand Banks, 3 Luxury Jewelry Stores, 6 Neighborhood Corner Stores!
// Notice Bank #1, Jewelry #1 & Corner Store #1 sit within ~75-88m of Player Spawn (0, 0)!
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

} // namespace

// ============================================================================
// Terrain, Water & District Queries
// ============================================================================
bool CityWorld::isWater(float x, float z) const {
    if (pointOnPier(x, z)) return false;
    return evaluateSolidLandSignedDist(x, z) < 0.0f;
}

float CityWorld::getGroundHeight(float x, float z) const {
    float pierH = 0.0f;
    if (pointOnPier(x, z, &pierH)) {
        return pierH;
    }

    float sd = evaluateSolidLandSignedDist(x, z);
    if (sd < 0.0f) {
        float distOut = -sd;
        float harborDepth = -lerpf(1.2f, 6.5f, smoothstep(0.0f, 18.0f, distOut));
        float oceanExtra  = -lerpf(0.0f, 9.5f, smoothstep(45.0f, 260.0f, distOut));
        return harborDepth + oceanExtra;
    }

    bool nearOuterShore = (x < -535.0f || x > 535.0f || z < -535.0f || z > 498.0f);
    if (nearOuterShore && sd < 24.0f) {
        return lerpf(0.08f, GROUND_LEVEL, smoothstep(0.0f, 24.0f, sd));
    }

    return GROUND_LEVEL;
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
// Working 12s Traffic Signal Cycle:
//   0 = X Green / Z Red   [0.0 .. 4.5s)
//   1 = X Yellow / Z Red  [4.5 .. 6.0s)
//   2 = X Red / Z Green   [6.0 .. 10.5s)
//   3 = X Red / Z Yellow  [10.5 .. 12.0s)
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
// Procedural Coastal Metropolis Generation ("Iron Port") — AAA Overhaul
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
    m_spatialGrid.assign(size_t(GRID_DIM) * GRID_DIM, {});

    m_staticInstances.reserve(9200);
    m_colliders.reserve(1600);
    m_pedSpawnPoints.reserve(360);
    m_trafficSignals.reserve(240);

    Rng rng(seed);

    // ------------------------------------------------------------------------
    // 1. Deep Ocean Floor Seabed Slab
    // ------------------------------------------------------------------------
    m_staticInstances.push_back(makeStaticInst(
        MeshID::GroundQuad,
        Mat4::trs({0.0f, -11.5f, 0.0f}, 0.0f, 0.0f, 0.0f, {2800.0f, 2.0f, 2800.0f}),
        {0.10f, 0.19f, 0.23f}, MaterialType::Concrete, 0.95f, 0.0f, 0.0f, false
    ));

    // ------------------------------------------------------------------------
    // 2. Road Intersection Graph (m_roadNodes on 72m grid, [-7..+7])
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
    // 3. Continuous Asphalt Roadways, Working Traffic Light Gantries, Lamps & Roadside Decor
    // ------------------------------------------------------------------------
    constexpr float ROAD_Y = GROUND_LEVEL + 0.08f;
    constexpr float SW_TOP = GROUND_LEVEL + 0.22f;

    // Helper: Mounts a cantilever TrafficLight pole + registers exact world bulb positions!
    auto placeTrafficGantry = [&](int nodeIdx, const Vec3& polePos, float yaw, bool controlsXAxis) {
        Mat4 m = Mat4::trs(polePos, yaw, 0.0f, 0.0f, Vec3(1.0f));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TrafficLight, m,
            {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
        ));
        // Twin suspended 3-lens housings at local z = 2.60 and z = 4.40 (Red=5.82, Yellow=5.55, Green=5.28)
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

    for (size_t i = 0; i < m_roadNodes.size(); ++i) {
        const auto& n = m_roadNodes[i];
        int gx = int(std::round(n.pos.x / BLOCK_SIZE));
        int gz = int(std::round(n.pos.y / BLOCK_SIZE));

        // Intersection asphalt pad
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({n.pos.x, ROAD_Y, n.pos.y}, 0.0f, 0.0f, 0.0f, {ROAD_WIDTH, 1.0f, ROAD_WIDTH}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.78f, 0.0f, 0.0f, false
        ));

        // Count connected road arms
        int deg = 0;
        for (int d = 0; d < 4; ++d) {
            if (n.neighbors[d] >= 0) ++deg;
        }

        // Working Traffic Light Gantries on opposing corners at all major Downtown & Midtown intersections!
        bool inSignalCore = (std::abs(gx) <= 3 && std::abs(gz) <= 2) ||
                            (std::abs(gx) <= 4 && std::abs(gz) <= 3 && ((gx + gz) & 1) == 0);
        if (n.hasTrafficLight && deg >= 3 && inSignalCore) {
            float off = ROAD_WIDTH * 0.5f + 1.35f;
            // Corner (+X,+Z) yaw=PI -> arm reaches -Z across X-axis traffic (controlsXAxis = true)
            if (evaluateSolidLandSignedDist(n.pos.x + off, n.pos.y + off) > 3.0f) {
                placeTrafficGantry(static_cast<int>(i), {n.pos.x + off, SW_TOP, n.pos.y + off}, PI, true);
            }
            // Opposing Corner (-X,-Z) yaw=HALF_PI -> arm reaches +X across Z-axis traffic (controlsXAxis = false)
            if (evaluateSolidLandSignedDist(n.pos.x - off, n.pos.y - off) > 3.0f) {
                placeTrafficGantry(static_cast<int>(i), {n.pos.x - off, SW_TOP, n.pos.y - off}, HALF_PI, false);
            }
        }

        // Roadside Fire Hydrant (crimson red) & Classic Blue Mailbox near urban intersection curbs!
        if (std::abs(gx) <= 4 && std::abs(gz) <= 3 && deg >= 3) {
            float curbOff = ROAD_WIDTH * 0.5f + 0.95f;
            float hx = n.pos.x - curbOff;
            float hz = n.pos.y + curbOff + 3.2f;
            if (evaluateSolidLandSignedDist(hx, hz) > 4.0f) {
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::FireHydrant,
                    Mat4::trs({hx, SW_TOP, hz}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.88f, 0.14f, 0.10f}, MaterialType::CarPaint, 0.24f, 0.45f, 0.0f, true
                ));
            }
            if (((gx + gz) & 1) == 0) {
                float mx = n.pos.x + curbOff + 0.6f;
                float mz = n.pos.y - curbOff - 3.6f;
                if (evaluateSolidLandSignedDist(mx, mz) > 4.0f) {
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::Mailbox,
                        Mat4::trs({mx, SW_TOP, mz}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.14f, 0.30f, 0.66f}, MaterialType::CarPaint, 0.26f, 0.42f, 0.0f, true
                    ));
                }
            }
            // Trash bin at corner crosswalk
            if (((gx * 3 + gz) & 1) == 0) {
                float tx = n.pos.x + curbOff + 0.5f;
                float tz = n.pos.y + curbOff + 3.4f;
                if (evaluateSolidLandSignedDist(tx, tz) > 4.0f) {
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::TrashBin,
                        Mat4::trs({tx, SW_TOP, tz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                    ));
                }
            }
        }

        // +X Road segment (dir 0)
        int nbX = n.neighbors[0];
        if (nbX >= 0) {
            const auto& m = m_roadNodes[size_t(nbX)];
            float midX = (n.pos.x + m.pos.x) * 0.5f;
            float segLen = (m.pos.x - n.pos.x) - ROAD_WIDTH - 0.06f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::RoadSegment,
                Mat4::trs({midX, ROAD_Y, n.pos.y}, HALF_PI, 0.0f, 0.0f, {ROAD_WIDTH, 1.0f, segLen}),
                {1.0f, 1.0f, 1.0f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, false
            ));

            bool placeLamp = (std::abs(n.pos.x) <= 440.0f && std::abs(n.pos.y) <= 440.0f) && ((gz & 1) == 0);
            if (placeLamp) {
                float lz = n.pos.y - (ROAD_WIDTH * 0.5f + 1.25f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::StreetLamp,
                    Mat4::trs({midX, SW_TOP, lz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
                ));
                m_streetLamps.push_back(StreetLampInfo{{midX, GROUND_LEVEL + 7.35f, lz + 2.15f}, 0.0f});
            }

            // Boulevard curbside greenery, palms (near harbor/coast) & benches along E-W avenues
            if (std::abs(gx) <= 4 && std::abs(gz) <= 3) {
                float swZ = n.pos.y - (ROAD_WIDTH * 0.5f + 1.85f);
                bool coastalAv = (gz >= 2 || std::abs(gx) >= 4);
                for (float dxOff : {-14.0f, 14.0f}) {
                    float tx = midX + dxOff;
                    if (evaluateSolidLandSignedDist(tx, swZ) > 5.0f) {
                        if (coastalAv) {
                            Mat4 pm = Mat4::trs({tx, SW_TOP, swZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.88f, 1.08f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, pm, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, pm, {0.88f, 1.00f, 0.84f}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
                        } else if (((gx + gz) & 1) == 0) {
                            Mat4 tm = Mat4::trs({tx, SW_TOP, swZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.76f, 0.94f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeTrunk, tm, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeCanopy, tm, {0.88f, 1.00f, 0.86f}, MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true));
                        }
                        m_staticInstances.push_back(makeStaticInst(
                            MeshID::BushCluster,
                            Mat4::trs({tx, SW_TOP, swZ}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(0.72f)),
                            {0.86f, 0.98f, 0.84f}, MaterialType::Foliage, 0.78f, 0.0f, 0.0f, false
                        ));
                    }
                }
            }

            // Glass-and-steel Bus Stop shelter along prime E-W boulevards!
            if (std::abs(gx) <= 3 && (gz == 0 || gz == 2 || gz == -2) && ((gx & 1) == 0)) {
                float bsz = n.pos.y + (ROAD_WIDTH * 0.5f + 2.1f);
                if (evaluateSolidLandSignedDist(midX + 6.0f, bsz) > 4.0f) {
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::BusStop,
                        Mat4::trs({midX + 6.0f, SW_TOP, bsz}, PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.94f, 0.96f, 0.98f}, MaterialType::WoodMetal, 0.34f, 0.65f, 0.0f, true
                    ));
                    // Trash bin beside bus stop + waiting pedestrian spawns!
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::TrashBin,
                        Mat4::trs({midX + 8.9f, SW_TOP, bsz}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                    ));
                    m_pedSpawnPoints.push_back({midX + 5.2f, SW_TOP, bsz - 1.0f});
                    m_pedSpawnPoints.push_back({midX + 7.0f, SW_TOP, bsz - 1.0f});
                }
            }

            if (std::abs(n.pos.x) <= 360.0f && std::abs(n.pos.y) <= 220.0f && m_parkedCarSpawns.size() < 56) {
                if (rng.next01() < 0.40f || (std::abs(n.pos.x) <= 72.0f && std::abs(n.pos.y) <= 72.0f)) {
                    m_parkedCarSpawns.push_back({midX - 10.0f, GROUND_LEVEL, n.pos.y + 5.6f});
                }
            }
        }

        // +Z Road segment (dir 2)
        int nbZ = n.neighbors[2];
        if (nbZ >= 0) {
            const auto& m = m_roadNodes[size_t(nbZ)];
            float midZ = (n.pos.y + m.pos.y) * 0.5f;
            float segLen = (m.pos.y - n.pos.y) - ROAD_WIDTH - 0.06f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::RoadSegment,
                Mat4::trs({n.pos.x, ROAD_Y, midZ}, 0.0f, 0.0f, 0.0f, {ROAD_WIDTH, 1.0f, segLen}),
                {1.0f, 1.0f, 1.0f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, false
            ));

            bool placeLamp = (std::abs(n.pos.x) <= 440.0f && std::abs(n.pos.y) <= 440.0f) && ((gx & 1) == 0);
            if (placeLamp) {
                float lx = n.pos.x - (ROAD_WIDTH * 0.5f + 1.25f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::StreetLamp,
                    Mat4::trs({lx, SW_TOP, midZ}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
                ));
                m_streetLamps.push_back(StreetLampInfo{{lx + 2.15f, GROUND_LEVEL + 7.35f, midZ}, HALF_PI});
            }

            // Boulevard curbside palms/trees & benches along N-S avenues (especially Grand Avenue x=0!)
            if (std::abs(gx) <= 4 && std::abs(gz) <= 3) {
                float swX = n.pos.x - (ROAD_WIDTH * 0.5f + 1.85f);
                bool coastalAv = (gz >= 1 || std::abs(gx) >= 4);
                for (float dzOff : {-14.0f, 14.0f}) {
                    float tz = midZ + dzOff;
                    if (evaluateSolidLandSignedDist(swX, tz) > 5.0f) {
                        if (coastalAv || gx == 0) {
                            Mat4 pm = Mat4::trs({swX, SW_TOP, tz}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.88f, 1.08f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmTrunk, pm, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::PalmFronds, pm, {0.88f, 1.00f, 0.84f}, MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true));
                        } else if (((gx + gz) & 1) == 1) {
                            Mat4 tm = Mat4::trs({swX, SW_TOP, tz}, rng.range(0.0f, TWO_PI), 0.0f, 0.0f, Vec3(rng.range(0.78f, 0.96f)));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeTrunk, tm, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true));
                            m_staticInstances.push_back(makeStaticInst(MeshID::TreeCanopy, tm, {0.88f, 1.00f, 0.86f}, MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true));
                        }
                        if (gx == 0 || ((gx + gz) & 1) == 0) {
                            m_staticInstances.push_back(makeStaticInst(
                                MeshID::BenchProp,
                                Mat4::trs({swX - 0.5f, SW_TOP, midZ}, HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                                {0.86f, 0.68f, 0.48f}, MaterialType::WoodMetal, 0.68f, 0.15f, 0.0f, true
                            ));
                        }
                    }
                }
            }

            // Glass-and-steel Bus Stop shelter along Grand N-S avenues!
            if (std::abs(gz) <= 2 && (gx == 0 || gx == -2 || gx == 2) && ((gz & 1) == 0)) {
                float bsx = n.pos.x + (ROAD_WIDTH * 0.5f + 2.1f);
                if (evaluateSolidLandSignedDist(bsx, midZ - 6.0f) > 4.0f) {
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::BusStop,
                        Mat4::trs({bsx, SW_TOP, midZ - 6.0f}, -HALF_PI, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.94f, 0.96f, 0.98f}, MaterialType::WoodMetal, 0.34f, 0.65f, 0.0f, true
                    ));
                    m_pedSpawnPoints.push_back({bsx - 1.0f, SW_TOP, midZ - 6.0f});
                }
            }

            if (std::abs(n.pos.x) <= 360.0f && std::abs(n.pos.y) <= 220.0f && m_parkedCarSpawns.size() < 56) {
                if (rng.next01() < 0.38f || (std::abs(n.pos.x) <= 72.0f && std::abs(n.pos.y) <= 72.0f)) {
                    m_parkedCarSpawns.push_back({n.pos.x + 5.6f, GROUND_LEVEL, midZ + 8.0f});
                }
            }
        }
    }

    // Ensure prominent parked cars right around Downtown spawn (0, 0)
    m_parkedCarSpawns.insert(m_parkedCarSpawns.begin(), {
        {  5.6f, GROUND_LEVEL,  26.0f },
        { -5.6f, GROUND_LEVEL, -28.0f },
        { 28.0f, GROUND_LEVEL,   5.6f },
        {-30.0f, GROUND_LEVEL,  -5.6f }
    });

    // ------------------------------------------------------------------------
    // 4. Island Land Foundation Slabs, Raised Sidewalks, Stores, Vegetation & Architecture
    // ------------------------------------------------------------------------
    const std::array<Vec3, 6> glassTints = {{
        {0.80f, 0.90f, 0.98f},
        {0.74f, 0.85f, 0.95f},
        {0.86f, 0.91f, 0.96f},
        {0.70f, 0.84f, 0.90f},
        {0.88f, 0.90f, 0.94f},
        {0.78f, 0.87f, 0.93f}
    }};
    const std::array<Vec3, 6> towerTints = {{
        {0.93f, 0.91f, 0.88f},
        {0.85f, 0.87f, 0.91f},
        {0.89f, 0.85f, 0.81f},
        {0.80f, 0.84f, 0.88f},
        {0.94f, 0.92f, 0.90f},
        {0.83f, 0.81f, 0.79f}
    }};
    const std::array<Vec3, 6> midriseTints = {{
        {0.92f, 0.84f, 0.78f},
        {0.88f, 0.85f, 0.80f},
        {0.82f, 0.84f, 0.88f},
        {0.94f, 0.88f, 0.80f},
        {0.86f, 0.76f, 0.72f},
        {0.90f, 0.90f, 0.88f}
    }};
    const std::array<Vec3, 5> villaTints = {{
        {0.96f, 0.92f, 0.84f},
        {0.94f, 0.86f, 0.78f},
        {0.92f, 0.90f, 0.86f},
        {0.90f, 0.84f, 0.74f},
        {0.96f, 0.94f, 0.90f}
    }};
    const std::array<Vec3, 6> containerColors = {{
        {0.76f, 0.18f, 0.16f},
        {0.16f, 0.44f, 0.68f},
        {0.86f, 0.46f, 0.12f},
        {0.18f, 0.46f, 0.28f},
        {0.84f, 0.68f, 0.16f},
        {0.24f, 0.30f, 0.44f}
    }};

    auto placeTree = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 4.0f) return;
        float yaw = rng.range(0.0f, TWO_PI);
        Mat4 m = Mat4::trs({tx, SW_TOP, tz}, yaw, 0.0f, 0.0f, Vec3(scale));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TreeTrunk, m, {0.92f, 0.84f, 0.76f}, MaterialType::WoodMetal, 0.90f, 0.0f, 0.0f, true
        ));
        float gVar = rng.range(0.88f, 1.14f);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::TreeCanopy, m, {0.88f * gVar, 1.00f * gVar, 0.86f * gVar},
            MaterialType::Foliage, 0.76f, 0.0f, 0.0f, true
        ));
        addCollider(AABB{{tx - 0.36f * scale, GROUND_LEVEL, tz - 0.36f * scale},
                         {tx + 0.36f * scale, GROUND_LEVEL + 3.4f * scale, tz + 0.36f * scale}},
                    getDistrict(tx, tz), false);
    };

    auto placePalm = [&](float tx, float tz, float scale, float yaw) {
        if (evaluateSolidLandSignedDist(tx, tz) < 2.5f) return;
        Mat4 m = Mat4::trs({tx, SW_TOP, tz}, yaw, 0.0f, 0.0f, Vec3(scale));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::PalmTrunk, m, {0.92f, 0.84f, 0.74f}, MaterialType::WoodMetal, 0.88f, 0.0f, 0.0f, true
        ));
        float gVar = rng.range(0.90f, 1.12f);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::PalmFronds, m, {0.86f * gVar, 1.00f * gVar, 0.82f * gVar},
            MaterialType::Foliage, 0.74f, 0.0f, 0.0f, true
        ));
        addCollider(AABB{{tx - 0.30f * scale, GROUND_LEVEL, tz - 0.30f * scale},
                         {tx + 0.30f * scale, GROUND_LEVEL + 4.5f * scale, tz + 0.30f * scale}},
                    getDistrict(tx, tz), false);
    };

    auto placeBush = [&](float tx, float tz, float scale) {
        if (evaluateSolidLandSignedDist(tx, tz) < 3.0f) return;
        float yaw = rng.range(0.0f, TWO_PI);
        float gVar = rng.range(0.86f, 1.14f);
        m_staticInstances.push_back(makeStaticInst(
            MeshID::BushCluster,
            Mat4::trs({tx, SW_TOP, tz}, yaw, 0.0f, 0.0f, Vec3(scale)),
            {0.88f * gVar, 1.00f * gVar, 0.86f * gVar}, MaterialType::Foliage, 0.78f, 0.0f, 0.0f, false
        ));
    };

    auto placeBench = [&](float bx, float bz, float yaw) {
        if (evaluateSolidLandSignedDist(bx, bz) < 3.0f) return;
        m_staticInstances.push_back(makeStaticInst(
            MeshID::BenchProp,
            Mat4::trs({bx, SW_TOP, bz}, yaw, 0.0f, 0.0f, Vec3(1.0f)),
            {0.86f, 0.68f, 0.48f}, MaterialType::WoodMetal, 0.68f, 0.15f, 0.0f, true
        ));
    };

    // Helper: Look up whether a block (bx, bz) hosts one of the 12 iconic robbable stores
    auto findStoreBlueprint = [](int bx, int bz) -> const StoreBlueprint* {
        for (const auto& bp : kStoreBlueprints) {
            if (bp.bx == bx && bp.bz == bz) return &bp;
        }
        return nullptr;
    };

    // Iterate over every 72m city block cell in [-8..+7] x [-8..+7]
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

            Vec3 groundTint = (dist == DistrictType::BeachCoast)
                                  ? Vec3{0.86f, 0.80f, 0.64f}
                                  : (dist == DistrictType::ResidentialHills)
                                        ? Vec3{0.46f, 0.58f, 0.38f}
                                        : Vec3{0.66f, 0.67f, 0.68f};
            MaterialType groundMat = (dist == DistrictType::ResidentialHills)
                                         ? MaterialType::TerrainGrass
                                         : MaterialType::Concrete;

            m_staticInstances.push_back(makeStaticInst(
                MeshID::GroundQuad,
                Mat4::trs({slabCX, GROUND_LEVEL, slabCZ}, 0.0f, 0.0f, 0.0f, {slabW, 7.5f, slabD}),
                groundTint, groundMat, 0.88f, 0.0f, 0.0f, false
            ));

            bool insideRoadGrid = (bx >= -7 && bx <= 6 && bz >= -7 && bz <= 6);
            if (!insideRoadGrid) {
                // Lush coastal palm groves along the sandy beach rim & deciduous trees on outer hills!
                if (evaluateSolidLandSignedDist(slabCX, slabCZ) > 12.0f) {
                    if (dist == DistrictType::BeachCoast) {
                        placePalm(slabCX + rng.range(-14.0f, 14.0f), slabCZ + rng.range(-14.0f, 14.0f),
                                  rng.range(0.95f, 1.30f), rng.range(0.0f, TWO_PI));
                        if (rng.next01() < 0.65f) {
                            placePalm(slabCX + rng.range(-16.0f, 16.0f), slabCZ + rng.range(-16.0f, 16.0f),
                                      rng.range(0.85f, 1.20f), rng.range(0.0f, TWO_PI));
                        }
                    } else if (rng.next01() < 0.70f) {
                        placeTree(slabCX + rng.range(-12.0f, 12.0f), slabCZ + rng.range(-12.0f, 12.0f), rng.range(0.9f, 1.35f));
                    }
                }
                continue;
            }

            // Harborfront Quay Promenade (z = 144..182, x in [-112..+188]): Palm-lined boardwalk + benches!
            if (bz == 2 && bx >= -2 && bx <= 2) {
                float promMinX = std::max(minX + 8.0f, -110.0f);
                float promMaxX = std::min(maxX - 8.0f, 186.0f);
                if (promMaxX > promMinX + 6.0f) {
                    float pw = promMaxX - promMinX;
                    float pd = 181.5f - 152.5f;
                    float px = (promMinX + promMaxX) * 0.5f;
                    float pz = (152.5f + 181.5f) * 0.5f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::SidewalkBlock,
                        Mat4::trs({px, GROUND_LEVEL, pz}, 0.0f, 0.0f, 0.0f, {pw, 0.22f, pd}),
                        {0.84f, 0.82f, 0.78f}, MaterialType::Concrete, 0.82f, 0.0f, 0.0f, false
                    ));
                    // Waterfront promenade lamps
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::StreetLamp,
                        Mat4::trs({px, SW_TOP, 179.0f}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.92f, 0.94f, 0.96f}, MaterialType::WoodMetal, 0.36f, 0.78f, 0.0f, true
                    ));
                    m_streetLamps.push_back(StreetLampInfo{{px, GROUND_LEVEL + 7.35f, 181.1f}, 0.0f});

                    // Iconic Coastal Palm Trees lining Harborfront Boulevard!
                    placePalm(px - 16.0f, 158.0f, rng.range(0.98f, 1.18f), rng.range(0.0f, TWO_PI));
                    placePalm(px + 14.0f, 158.0f, rng.range(0.95f, 1.16f), rng.range(0.0f, TWO_PI));
                    placePalm(px - 6.0f,  176.5f, rng.range(0.92f, 1.12f), rng.range(0.0f, TWO_PI));
                    // Harborfront benches, ornamental bushes & trash bins overlooking the bay!
                    placeBench(px + 5.0f,  176.0f, 0.0f);
                    placeBench(px - 18.0f, 176.0f, 0.0f);
                    placeBush(px - 12.0f,  158.0f, 1.05f);
                    placeBush(px + 18.0f,  158.0f, 1.00f);
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::TrashBin,
                        Mat4::trs({px + 8.5f, SW_TOP, 176.0f}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                        {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                    ));

                    // Bustling waterfront promenade pedestrian spawn points
                    m_pedSpawnPoints.push_back({px - 10.0f, SW_TOP, 166.0f});
                    m_pedSpawnPoints.push_back({px,         SW_TOP, 169.0f});
                    m_pedSpawnPoints.push_back({px + 12.0f, SW_TOP, 173.0f});
                    m_pedSpawnPoints.push_back({px - 2.0f,  SW_TOP, 160.0f});
                }
                continue;
            }

            if (slabW < 42.0f || slabD < 42.0f) continue;

            // Raised Sidewalk Block inset cleanly 0.08m from road curb edges (zero coplanar curb Z-fighting!)
            float swW = BLOCK_SIZE - ROAD_WIDTH - 0.08f; // 55.92m
            float swD = BLOCK_SIZE - ROAD_WIDTH - 0.08f;
            m_staticInstances.push_back(makeStaticInst(
                MeshID::SidewalkBlock,
                Mat4::trs({cx, GROUND_LEVEL, cz}, 0.0f, 0.0f, 0.0f, {swW, 0.22f, swD}),
                {0.86f, 0.85f, 0.83f}, MaterialType::Concrete, 0.84f, 0.0f, 0.0f, false
            ));

            // Dense Pedestrian Spawn Points on EVERY urban block sidewalk (target 260-340+!)
            float pedOff = swW * 0.5f - 1.8f;
            if (dist == DistrictType::Downtown || dist == DistrictType::Midtown || dist == DistrictType::HarborMarina) {
                m_pedSpawnPoints.push_back({cx - pedOff, SW_TOP, cz + rng.range(-18.0f, 18.0f)});
                m_pedSpawnPoints.push_back({cx + pedOff, SW_TOP, cz + rng.range(-18.0f, 18.0f)});
                if (dist == DistrictType::Downtown || ((bx + bz) & 1) == 0) {
                    m_pedSpawnPoints.push_back({cx + rng.range(-18.0f, 18.0f), SW_TOP, cz - pedOff});
                    m_pedSpawnPoints.push_back({cx + rng.range(-18.0f, 18.0f), SW_TOP, cz + pedOff});
                }
            } else if (((bx + bz) & 1) == 0) {
                m_pedSpawnPoints.push_back({cx - pedOff, SW_TOP, cz});
            }

            // ----------------------------------------------------------------
            // Dedicated Robbable Store Lots (Banks, Jewelry Stores & Corner Stores!)
            // ----------------------------------------------------------------
            if (const StoreBlueprint* bp = findStoreBlueprint(bx, bz)) {
                Vec3 bPos{cx + bp->offsetX, SW_TOP, cz + bp->offsetZ};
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

                m_staticInstances.push_back(makeStaticInst(
                    storeMesh,
                    Mat4::trs(bPos, bp->facingYaw, 0.0f, 0.0f, {bp->width, bp->height, bp->depth}),
                    bp->buildingTint, storeMat,
                    bp->type == StoreType::GeneralStore ? 0.55f : 0.24f,
                    bp->type == StoreType::GeneralStore ? 0.05f : 0.14f,
                    0.85f, true
                ));

                // Glowing HDR Neon / Gold Architectural Storefront Signage Strip (proud of fascia & awning!)
                float signOut = (bp->type == StoreType::JewelryStore) ? (bp->depth * 0.5f + 0.36f)
                                                                      : (bp->depth * 0.5f + 0.24f);
                float signY = (bp->type == StoreType::Bank) ? (bp->height * 0.80f) : (bp->height * 0.72f);
                Vec3 signPos = bPos + fwd * signOut + Vec3(0.0f, signY, 0.0f);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::GroundQuad,
                    Mat4::trs(signPos, bp->facingYaw, 0.0f, 0.0f, {bp->width * 0.70f, 0.52f, 0.18f}),
                    bp->neonColor, MaterialType::EmissiveNeon, 0.20f, 0.10f, 3.2f, false
                ));

                // Accurate rotated building AABB collider
                float ca = std::abs(std::cos(bp->facingYaw));
                float sa = std::abs(std::sin(bp->facingYaw));
                float hw = (ca * bp->width + sa * bp->depth) * 0.485f;
                float hd = (sa * bp->width + ca * bp->depth) * 0.485f;
                addCollider(AABB{{bPos.x - hw, GROUND_LEVEL, bPos.z - hd},
                                 {bPos.x + hw, GROUND_LEVEL + bp->height, bPos.z + hd}}, dist, false);

                // Register StoreLocation with exact clear sidewalk entrancePos & elevated alarmPos!
                StoreLocation loc;
                loc.id               = static_cast<uint32_t>(m_stores.size() + 1);
                loc.name             = bp->name;
                loc.type             = bp->type;
                loc.buildingPos      = bPos;
                loc.entrancePos      = bPos + fwd * (bp->depth * 0.5f + 2.85f);
                loc.entrancePos.y    = SW_TOP;
                loc.alarmPos         = bPos + fwd * (bp->depth * 0.5f + 0.42f) + Vec3(0.0f, bp->height * 0.78f, 0.0f);
                loc.facingYaw        = bp->facingYaw;
                loc.maxLoot          = bp->maxLoot;
                loc.wantedStarsOnRob = bp->wantedStars;
                m_stores.push_back(loc);

                // Populate lively storefront sidewalk decor: ornamental hedges, benches, trash bin & shoppers!
                Vec3 sideBase = bPos + fwd * (bp->depth * 0.5f + 1.4f);
                placeBush(sideBase.x + right.x * (bp->width * 0.42f), sideBase.z + right.z * (bp->width * 0.42f), 0.92f);
                placeBush(sideBase.x - right.x * (bp->width * 0.42f), sideBase.z - right.z * (bp->width * 0.42f), 0.92f);
                placeBench(sideBase.x + right.x * (bp->width * 0.26f) + fwd.x * 1.4f,
                           sideBase.z + right.z * (bp->width * 0.26f) + fwd.z * 1.4f, bp->facingYaw);
                m_staticInstances.push_back(makeStaticInst(
                    MeshID::TrashBin,
                    Mat4::trs({sideBase.x - right.x * (bp->width * 0.30f) + fwd.x * 1.3f, SW_TOP,
                               sideBase.z - right.z * (bp->width * 0.30f) + fwd.z * 1.3f}, 0.0f, 0.0f, 0.0f, Vec3(1.0f)),
                    {0.24f, 0.36f, 0.30f}, MaterialType::WoodMetal, 0.52f, 0.48f, 0.0f, true
                ));
                m_pedSpawnPoints.push_back(loc.entrancePos + right * 2.5f);
                m_pedSpawnPoints.push_back(loc.entrancePos - right * 2.5f);

                // Companion skyscraper / office tower cleanly positioned behind the storefront on the back half of the block!
                Vec3 backPos = Vec3(cx, SW_TOP, cz) - fwd * 14.5f;
                float compW = 22.0f, compD = 20.0f;
                float compH = (dist == DistrictType::Downtown) ? rng.range(52.0f, 84.0f) : rng.range(24.0f, 40.0f);
                bool glassComp = (dist == DistrictType::Downtown);
                m_staticInstances.push_back(makeStaticInst(
                    glassComp ? MeshID::SkyscraperGlass : MeshID::MidriseBuilding,
                    Mat4::trs(backPos, 0.0f, 0.0f, 0.0f, {compW, compH, compD}),
                    glassComp ? glassTints[rng.nextU32() % glassTints.size()] : midriseTints[rng.nextU32() % midriseTints.size()],
                    glassComp ? MaterialType::GlassFacade : MaterialType::BrickFacade,
                    glassComp ? 0.16f : 0.72f, glassComp ? 0.40f : 0.06f, 1.0f, true
                ));
                addCollider(AABB{{backPos.x - compW * 0.48f, GROUND_LEVEL, backPos.z - compD * 0.48f},
                                 {backPos.x + compW * 0.48f, GROUND_LEVEL + compH, backPos.z + compD * 0.48f}}, dist, false);
                continue;
            }

            // ----------------------------------------------------------------
            // District-Specific Architectural Population
            // ----------------------------------------------------------------
            if (dist == DistrictType::Downtown) {
                float distFromCenter = std::sqrt(cx * cx + cz * cz);
                float heightBoost = lerpf(1.38f, 0.78f, clampf(distFromCenter / 270.0f, 0.0f, 1.0f));

                bool isSignature = (bx >= -1 && bx <= 0 && bz >= -1 && bz <= 0);
                if (isSignature) {
                    bool glass = ((bx + bz) & 1) == 0;
                    float w = 36.0f, d = 36.0f;
                    float h = glass ? (134.0f + float((bx + 2) * 8)) : (112.0f + float((bz + 2) * 7));
                    Vec3 tint = glass ? glassTints[size_t((bx + 4) % 6)] : towerTints[size_t((bz + 4) % 6)];
                    m_staticInstances.push_back(makeStaticInst(
                        glass ? MeshID::SkyscraperGlass : MeshID::SkyscraperTower,
                        Mat4::trs({cx, SW_TOP, cz}, 0.0f, 0.0f, 0.0f, {w, h, d}),
                        tint, MaterialType::GlassFacade, glass ? 0.14f : 0.28f, glass ? 0.42f : 0.25f, 1.0f, true
                    ));
                    addCollider(AABB{{cx - w * 0.48f, GROUND_LEVEL, cz - d * 0.48f},
                                     {cx + w * 0.48f, GROUND_LEVEL + h, cz + d * 0.48f}}, dist, false);
                    // Lush landscaped plaza corners around signature towers
                    placeTree(cx - 22.5f, cz - 22.5f, 1.05f);
                    placeTree(cx + 22.5f, cz + 22.5f, 1.05f);
                    placeBush(cx - 21.5f, cz + 21.5f, 1.00f);
                    placeBush(cx + 21.5f, cz - 21.5f, 1.00f);
                    placeBench(cx, cz - 23.0f, PI);
                    placeBench(cx, cz + 23.0f, 0.0f);
                } else {
                    int subCount = (rng.next01() < 0.65f) ? 2 : 1;
                    if (subCount == 1) {
                        bool glass = rng.next01() < 0.58f;
                        float w = rng.range(30.0f, 40.0f);
                        float d = rng.range(30.0f, 40.0f);
                        float h = rng.range(64.0f, 108.0f) * heightBoost;
                        Vec3 tint = glass ? glassTints[rng.nextU32() % glassTints.size()]
                                          : towerTints[rng.nextU32() % towerTints.size()];
                        m_staticInstances.push_back(makeStaticInst(
                            glass ? MeshID::SkyscraperGlass : MeshID::SkyscraperTower,
                            Mat4::trs({cx, SW_TOP, cz}, (rng.nextU32() & 1) ? HALF_PI : 0.0f, 0.0f, 0.0f, {w, h, d}),
                            tint, MaterialType::GlassFacade, glass ? 0.16f : 0.30f, glass ? 0.40f : 0.22f, 1.0f, true
                        ));
                        addCollider(AABB{{cx - w * 0.48f, GROUND_LEVEL, cz - d * 0.48f},
                                         {cx + w * 0.48f, GROUND_LEVEL + h, cz + d * 0.48f}}, dist, false);
                        placeTree(cx + 22.0f, cz - 22.0f, rng.range(0.92f, 1.15f));
                        placeBush(cx - 22.0f, cz + 22.0f, 0.95f);
                    } else {
                        bool splitX = ((bx + bz) & 1) == 0;
                        for (int s : {-1, 1}) {
                            bool glass = rng.next01() < 0.55f;
                            float ox = splitX ? float(s) * 12.5f : 0.0f;
                            float oz = splitX ? 0.0f : float(s) * 12.5f;
                            float w = splitX ? rng.range(19.0f, 22.0f) : rng.range(32.0f, 42.0f);
                            float d = splitX ? rng.range(32.0f, 42.0f) : rng.range(19.0f, 22.0f);
                            float h = rng.range(48.0f, 92.0f) * heightBoost;
                            Vec3 tint = glass ? glassTints[rng.nextU32() % glassTints.size()]
                                              : towerTints[rng.nextU32() % towerTints.size()];
                            m_staticInstances.push_back(makeStaticInst(
                                glass ? MeshID::SkyscraperGlass : MeshID::SkyscraperTower,
                                Mat4::trs({cx + ox, SW_TOP, cz + oz}, 0.0f, 0.0f, 0.0f, {w, h, d}),
                                tint, MaterialType::GlassFacade, glass ? 0.16f : 0.30f, glass ? 0.38f : 0.22f, 1.0f, true
                            ));
                            addCollider(AABB{{cx + ox - w * 0.48f, GROUND_LEVEL, cz + oz - d * 0.48f},
                                             {cx + ox + w * 0.48f, GROUND_LEVEL + h, cz + oz + d * 0.48f}}, dist, false);
                        }
                    }
                }
            } else if (dist == DistrictType::Midtown || dist == DistrictType::HarborMarina) {
                bool isParkBlock = (bx == 3 && bz == -1) || (bx == -4 && bz == 0) || (bx == -2 && bz == 1);
                if (isParkBlock) {
                    // Lush urban green pocket park with trees, hedges, benches & strolling pedestrians!
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::GroundQuad,
                        Mat4::trs({cx, GROUND_LEVEL + 0.30f, cz}, 0.0f, 0.0f, 0.0f, {44.0f, 0.25f, 44.0f}),
                        {0.36f, 0.58f, 0.30f}, MaterialType::TerrainGrass, 0.90f, 0.0f, 0.0f, false
                    ));
                    for (float tx : {-15.0f, 0.0f, 15.0f}) {
                        for (float tz : {-15.0f, 15.0f}) {
                            if (dist == DistrictType::HarborMarina) {
                                placePalm(cx + tx + rng.range(-2.0f, 2.0f), cz + tz + rng.range(-2.0f, 2.0f),
                                          rng.range(0.95f, 1.25f), rng.range(0.0f, TWO_PI));
                            } else {
                                placeTree(cx + tx + rng.range(-2.5f, 2.5f), cz + tz + rng.range(-2.5f, 2.5f), rng.range(1.0f, 1.35f));
                            }
                        }
                    }
                    for (float b : {-18.0f, 18.0f}) {
                        placeBush(cx + b, cz, 1.15f);
                        placeBush(cx, cz + b, 1.15f);
                        placeBench(cx + b * 0.45f, cz - 7.0f, 0.0f);
                        placeBench(cx + b * 0.45f, cz + 7.0f, PI);
                    }
                    m_pedSpawnPoints.push_back({cx - 5.0f, SW_TOP, cz});
                    m_pedSpawnPoints.push_back({cx + 5.0f, SW_TOP, cz});
                } else {
                    for (int sx : {-1, 1}) {
                        for (int sz : {-1, 1}) {
                            if (rng.next01() < 0.16f) {
                                if (dist == DistrictType::HarborMarina) {
                                    placePalm(cx + float(sx) * 13.0f, cz + float(sz) * 13.0f, rng.range(0.95f, 1.2f), rng.range(0.0f, TWO_PI));
                                } else {
                                    placeTree(cx + float(sx) * 13.0f, cz + float(sz) * 13.0f, rng.range(0.95f, 1.25f));
                                }
                                placeBush(cx + float(sx) * 16.5f, cz + float(sz) * 13.0f, 0.95f);
                                continue;
                            }
                            float ox = float(sx) * 12.8f;
                            float oz = float(sz) * 12.8f;
                            float w = rng.range(17.5f, 21.5f);
                            float d = rng.range(17.5f, 21.5f);
                            float h = rng.range(18.0f, 42.0f);
                            bool modernGlass = rng.next01() < 0.35f;
                            Vec3 tint = modernGlass ? glassTints[rng.nextU32() % glassTints.size()]
                                                    : midriseTints[rng.nextU32() % midriseTints.size()];
                            m_staticInstances.push_back(makeStaticInst(
                                MeshID::MidriseBuilding,
                                Mat4::trs({cx + ox, SW_TOP, cz + oz}, float(rng.nextU32() & 3) * HALF_PI, 0.0f, 0.0f, {w, h, d}),
                                tint, modernGlass ? MaterialType::GlassFacade : MaterialType::BrickFacade,
                                modernGlass ? 0.22f : 0.78f, modernGlass ? 0.28f : 0.04f,
                                modernGlass ? 0.85f : 0.60f, true
                            ));
                            addCollider(AABB{{cx + ox - w * 0.48f, GROUND_LEVEL, cz + oz - d * 0.48f},
                                             {cx + ox + w * 0.48f, GROUND_LEVEL + h, cz + oz + d * 0.48f}}, dist, false);
                        }
                    }
                }
            } else if (dist == DistrictType::IndustrialDocks) {
                bool containerYard = ((bx + bz) & 1) == 0;
                if (containerYard) {
                    for (int row : {-1, 1}) {
                        for (int col = -1; col <= 1; ++col) {
                            float px = cx + float(col) * 13.5f;
                            float pz = cz + float(row) * 11.5f;
                            int stackH = 1 + int(rng.nextU32() % 2);
                            for (int st = 0; st < stackH; ++st) {
                                Vec3 colTint = containerColors[rng.nextU32() % containerColors.size()];
                                float cw = 3.2f, ch = 2.9f, cl = 8.4f;
                                m_staticInstances.push_back(makeStaticInst(
                                    MeshID::CrateProp,
                                    Mat4::trs({px, SW_TOP + float(st) * ch, pz}, HALF_PI, 0.0f, 0.0f, {cw, ch, cl}),
                                    colTint, MaterialType::WoodMetal, 0.56f, 0.55f, 0.0f, true
                                ));
                            }
                            addCollider(AABB{{px - 4.3f, GROUND_LEVEL, pz - 1.7f},
                                             {px + 4.3f, GROUND_LEVEL + float(stackH) * 2.95f, pz + 1.7f}}, dist, false);
                        }
                    }
                } else {
                    float w = rng.range(34.0f, 42.0f);
                    float d = rng.range(24.0f, 34.0f);
                    float h = rng.range(12.0f, 17.5f);
                    float yaw = (rng.nextU32() & 1) ? HALF_PI : 0.0f;
                    m_staticInstances.push_back(makeStaticInst(
                        MeshID::WarehouseBuilding,
                        Mat4::trs({cx, SW_TOP, cz}, yaw, 0.0f, 0.0f, {w, h, d}),
                        {0.78f, 0.80f, 0.82f}, MaterialType::WoodMetal, 0.62f, 0.44f, 0.0f, true
                    ));
                    float hw = (yaw > 0.5f ? d : w) * 0.49f;
                    float hd = (yaw > 0.5f ? w : d) * 0.49f;
                    addCollider(AABB{{cx - hw, GROUND_LEVEL, cz - hd},
                                     {cx + hw, GROUND_LEVEL + h, cz + hd}}, dist, false);
                }
            } else {
                // Residential Hills & Sunny Beach Coast: coastal villas, palms, deciduous trees & garden hedges!
                for (int sx : {-1, 1}) {
                    for (int sz : {-1, 1}) {
                        float ox = float(sx) * 13.0f;
                        float oz = float(sz) * 13.0f;
                        if (rng.next01() < 0.22f) {
                            if (dist == DistrictType::BeachCoast) {
                                placePalm(cx + ox, cz + oz, rng.range(0.95f, 1.32f), rng.range(0.0f, TWO_PI));
                            } else {
                                placeTree(cx + ox, cz + oz, rng.range(1.0f, 1.4f));
                            }
                            placeBush(cx + ox + 2.5f, cz + oz - 2.0f, 1.0f);
                            continue;
                        }
                        float w = rng.range(12.5f, 16.5f);
                        float d = rng.range(12.5f, 16.5f);
                        float h = rng.range(8.5f, 12.5f);
                        float yaw = float(rng.nextU32() & 3) * HALF_PI;
                        Vec3 tint = villaTints[rng.nextU32() % villaTints.size()];
                        m_staticInstances.push_back(makeStaticInst(
                            MeshID::VillaBuilding,
                            Mat4::trs({cx + ox, SW_TOP, cz + oz}, yaw, 0.0f, 0.0f, {w, h, d}),
                            tint, MaterialType::BrickFacade, 0.80f, 0.0f, 0.40f, true
                        ));
                        addCollider(AABB{{cx + ox - w * 0.46f, GROUND_LEVEL, cz + oz - d * 0.46f},
                                         {cx + ox + w * 0.46f, GROUND_LEVEL + h, cz + oz + d * 0.46f}}, dist, false);
                        if (rng.next01() < 0.55f) {
                            if (dist == DistrictType::BeachCoast) {
                                placePalm(cx + ox + float(sx) * 8.5f, cz + oz - float(sz) * 7.5f, rng.range(0.90f, 1.22f), rng.range(0.0f, TWO_PI));
                            } else {
                                placeTree(cx + ox + float(sx) * 8.5f, cz + oz - float(sz) * 7.5f, rng.range(0.85f, 1.15f));
                            }
                            placeBush(cx + ox - float(sx) * 7.5f, cz + oz + float(sz) * 6.5f, 0.90f);
                        }
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // 5. Harbor Marina & Industrial Wooden Piers + 8 Navigable Boat Dock Spawns!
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
    // 6. Iconic Twin Iron Port Coastal Arch Bridges spanning East Harbor Channel!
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
        float rampRise = BRIDGE_DECK_Y - GROUND_LEVEL;
        float rampPitch = std::atan2(rampRise, rampLen);
        float rampY = (GROUND_LEVEL + BRIDGE_DECK_Y) * 0.5f;

        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({bridgeX, rampY, 211.0f}, 0.0f, -rampPitch, 0.0f, {ROAD_WIDTH + 2.0f, 1.0f, rampLen + 2.0f}),
            {0.84f, 0.84f, 0.86f}, MaterialType::Asphalt, 0.76f, 0.0f, 0.0f, true
        ));
        m_staticInstances.push_back(makeStaticInst(
            MeshID::RoadSegment,
            Mat4::trs({bridgeX, rampY, 365.0f}, 0.0f, rampPitch, 0.0f, {ROAD_WIDTH + 2.0f, 1.0f, rampLen + 2.0f}),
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
