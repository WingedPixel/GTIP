#include "game/game_world.h"
#include "renderer/gpu_types.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace gtip {

namespace {

constexpr size_t kMaxParticles = 2048;
constexpr float kGravity = 21.5f;
constexpr float kEvadeDuration = 18.0f;
constexpr float kInteractRadius = 6.5f;
constexpr float kWorldOuterLimit = CityWorld::CITY_HALF_EXTENT + 260.0f;

struct WeaponSpec {
    const char* name;
    int magSize;
    float fireInterval;
    float damage;
    int pellets;
    float hipSpread;
    float adsSpread;
    float recoilKick;
    float reloadTime;
    float range;
    bool fullAuto;
};

constexpr WeaponSpec kWeapons[3] = {
    // 0: Pistol
    {"9mm Pistol", 15, 0.21f, 34.0f, 1, 0.009f, 0.0025f, 0.026f, 1.20f, 130.0f, false},
    // 1: Assault Rifle
    {"M4 Carbine", 30, 0.092f, 25.0f, 1, 0.017f, 0.0045f, 0.018f, 1.85f, 175.0f, true},
    // 2: Shotgun
    {"Combat Shotgun", 8, 0.72f, 22.0f, 7, 0.072f, 0.0440f, 0.068f, 2.25f, 65.0f, false}
};

struct ExplosionLight {
    Vec3 pos;
    float timer = 0.0f;
    float maxTimer = 0.7f;
};

struct WorldAuxState {
    uint32_t rng = 0x2026CAFEu;
    uint32_t nextEntityId = 1;
    Vec3 lastThreatPos{0.0f, 0.0f, 0.0f};
    float threatTimer = 0.0f;
    float camCurrentDist = 4.8f;
    float camManualLookCooldown = 0.0f;
    bool playerSwimming = false;
    bool playerBraking = false;
    bool playerBoosting = false;
    bool prevMouse0 = false;
    float boatSprayAccum = 0.0f;
    float tireSmokeAccum = 0.0f;
    float wreckSmokeAccum = 0.0f;
    std::vector<ExplosionLight> explosionLights;

    void reset() {
        rng = 0x2026CAFEu;
        nextEntityId = 1;
        lastThreatPos = {0.0f, 0.0f, 0.0f};
        threatTimer = 0.0f;
        camCurrentDist = 4.8f;
        camManualLookCooldown = 0.0f;
        playerSwimming = false;
        playerBraking = false;
        playerBoosting = false;
        prevMouse0 = false;
        boatSprayAccum = 0.0f;
        tireSmokeAccum = 0.0f;
        wreckSmokeAccum = 0.0f;
        explosionLights.clear();
    }
};

WorldAuxState g_aux;

inline float rand01() {
    uint32_t& s = g_aux.rng;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<float>(s & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

inline float randRange(float lo, float hi) {
    return lo + (hi - lo) * rand01();
}

inline int randInt(int lo, int hiInclusive) {
    if (hiInclusive <= lo) return lo;
    return lo + static_cast<int>(rand01() * static_cast<float>(hiInclusive - lo + 1)) % (hiInclusive - lo + 1);
}

inline Vec3 forwardFromYaw(float yaw) {
    return {std::sin(yaw), 0.0f, std::cos(yaw)};
}

// Local +X after rotateY(yaw) is (cos(yaw), 0, -sin(yaw)) = LEFT;
// Right vector cross(forward, up) is (-cos(yaw), 0, sin(yaw)).
inline Vec3 leftFromYaw(float yaw) {
    return {std::cos(yaw), 0.0f, -std::sin(yaw)};
}

inline Vec3 rightFromYaw(float yaw) {
    return {-std::cos(yaw), 0.0f, std::sin(yaw)};
}

inline float wrapAngle(float a) {
    while (a > PI) a -= TWO_PI;
    while (a < -PI) a += TWO_PI;
    return a;
}

inline float approachAngle(float current, float target, float maxDelta) {
    float diff = wrapAngle(target - current);
    if (std::abs(diff) <= maxDelta) return target;
    return wrapAngle(current + (diff > 0.0f ? maxDelta : -maxDelta));
}

inline float yawFromDirXZ(float dx, float dz) {
    return std::atan2(dx, dz);
}

// Ray-sphere intersection returning earliest positive hit distance
bool raySphereHit(const Vec3& orig, const Vec3& dir, const Vec3& center, float radius, float maxDist, float& outT) {
    Vec3 oc = orig - center;
    float b = dot(oc, dir);
    float c = dot(oc, oc) - radius * radius;
    float disc = b * b - c;
    if (disc < 0.0f) return false;
    float sqrtD = std::sqrt(disc);
    float t = -b - sqrtD;
    if (t < 0.0f) t = -b + sqrtD;
    if (t >= 0.0f && t <= maxDist) {
        outT = t;
        return true;
    }
    return false;
}

// Ray-cylinder (vertical capsule approx) for pedestrians & vehicles
bool rayCylinderHit(const Vec3& orig, const Vec3& dir, const Vec3& basePos, float radius, float height, float maxDist, float& outT) {
    Vec3 center = basePos + Vec3{0.0f, height * 0.5f, 0.0f};
    float sphereR = std::sqrt(radius * radius + (height * 0.5f) * (height * 0.5f));
    float tSphere = 0.0f;
    if (!raySphereHit(orig, dir, center, sphereR, maxDist, tSphere)) {
        return false;
    }

    // Refine in XZ plane
    float ox = orig.x - basePos.x;
    float oz = orig.z - basePos.z;
    float a = dir.x * dir.x + dir.z * dir.z;
    if (a < 1e-6f) {
        if (ox * ox + oz * oz <= radius * radius) {
            float ty = (basePos.y + height * 0.5f - orig.y) / (std::abs(dir.y) > 1e-5f ? dir.y : 1e-5f);
            if (ty >= 0.0f && ty <= maxDist) {
                outT = ty;
                return true;
            }
        }
        return false;
    }
    float b = 2.0f * (ox * dir.x + oz * dir.z);
    float c = ox * ox + oz * oz - radius * radius;
    float disc = b * b - 4.0f * a * c;
    if (disc < 0.0f) return false;
    float sqrtD = std::sqrt(disc);
    float t = (-b - sqrtD) / (2.0f * a);
    if (t < 0.0f) t = (-b + sqrtD) / (2.0f * a);
    if (t < 0.0f || t > maxDist) return false;

    float hitY = orig.y + dir.y * t;
    if (hitY >= basePos.y - 0.15f && hitY <= basePos.y + height + 0.15f) {
        outT = t;
        return true;
    }
    return false;
}

const std::array<Vec3, 12> kCarPalette = {{
    {0.84f, 0.11f, 0.12f}, // Crimson metallic
    {0.10f, 0.28f, 0.68f}, // Deep sapphire blue
    {0.88f, 0.89f, 0.92f}, // Pearl silver-white
    {0.16f, 0.17f, 0.20f}, // Obsidian charcoal
    {0.76f, 0.56f, 0.16f}, // Champagne gold
    {0.09f, 0.45f, 0.30f}, // British racing green
    {0.90f, 0.38f, 0.08f}, // Sunset orange
    {0.46f, 0.49f, 0.54f}, // Gunmetal gray
    {0.52f, 0.08f, 0.18f}, // Burgundy wine
    {0.12f, 0.54f, 0.72f}, // Coastal teal
    {0.92f, 0.78f, 0.14f}, // Taxi / coupe yellow
    {0.32f, 0.35f, 0.42f}  // Slate blue-gray
}};

const std::array<Vec3, 10> kShirtPalette = {{
    {0.72f, 0.22f, 0.20f},
    {0.20f, 0.42f, 0.70f},
    {0.24f, 0.58f, 0.34f},
    {0.80f, 0.68f, 0.26f},
    {0.78f, 0.78f, 0.80f},
    {0.22f, 0.22f, 0.26f},
    {0.66f, 0.34f, 0.58f},
    {0.76f, 0.46f, 0.22f},
    {0.28f, 0.56f, 0.62f},
    {0.52f, 0.44f, 0.36f}
}};

const std::array<Vec3, 5> kBoatPalette = {{
    {0.92f, 0.94f, 0.96f}, // Marine white
    {0.85f, 0.16f, 0.14f}, // Racing red
    {0.10f, 0.50f, 0.76f}, // Riviera teal
    {0.94f, 0.74f, 0.14f}, // Sunburst yellow
    {0.16f, 0.24f, 0.48f}  // Navy hull
}};

} // namespace

// ============================================================================
// GameWorld::init
// ============================================================================
void GameWorld::init(const CityWorld* city, AudioEngine* audio) {
    m_city = city;
    m_audio = audio;
    g_aux.reset();

    m_simTime = 0.0f;
    m_activeVehicleIdx = -1;
    m_playerGrounded = true;
    m_playerVel = {0.0f, 0.0f, 0.0f};
    m_playerWalkPhase = 0.0f;

    // Weapon defaults
    m_weapon = WeaponType::AssaultRifle;
    m_magAmmo[0] = kWeapons[0].magSize;
    m_magAmmo[1] = kWeapons[1].magSize;
    m_magAmmo[2] = kWeapons[2].magSize;
    m_reserveAmmo[0] = 120;
    m_reserveAmmo[1] = 240;
    m_reserveAmmo[2] = 48;
    m_fireTimer = 0.0f;
    m_reloadTimer = 0.0f;
    m_recoilPitch = 0.0f;
    m_muzzleFlashTimer = 0.0f;

    // Wanted defaults
    m_wantedLevel = 0;
    m_wantedHeat = 0.0f;
    m_timeSinceSeenByPolice = 0.0f;
    m_policeSpawnTimer = 0.0f;
    m_bannerTimer = 5.0f;

    // HUD defaults
    m_hud = HUDState{};
    m_hud.health = 100.0f;
    m_hud.maxHealth = 100.0f;
    m_hud.armor = 100.0f;
    m_hud.weapon = m_weapon;
    m_hud.ammoInMag = m_magAmmo[static_cast<int>(m_weapon)];
    m_hud.ammoReserve = m_reserveAmmo[static_cast<int>(m_weapon)];
    m_hud.statusBanner = "WELCOME TO GRAND THEFT IP  |  [F] DRIVE / BOAT  |  [1-3] WEAPONS";

    // Clear & reserve containers
    m_vehicles.clear();
    m_peds.clear();
    m_projectiles.clear();
    m_particles.clear();
    m_dynamicInstances.clear();
    m_dynamicLights.clear();
    m_particleVertices.clear();

    m_vehicles.reserve(96);
    m_peds.reserve(128);
    m_projectiles.reserve(128);
    m_particles.reserve(kMaxParticles);
    m_dynamicInstances.reserve(512);
    m_dynamicLights.reserve(MAX_DYNAMIC_LIGHTS);
    m_particleVertices.reserve(kMaxParticles);

    spawnInitialWorldEntities();

    // Initialize camera facing skyline behind player
    m_camera = CameraState{};
    m_camera.yaw = m_playerYaw;
    m_camera.pitch = -0.14f;
    m_camera.firstPerson = false;
    m_camera.fovY = 62.0f * DEG2RAD;

    const Vec3 fwd = normalize(Vec3{
        std::sin(m_camera.yaw) * std::cos(m_camera.pitch),
        std::sin(m_camera.pitch),
        std::cos(m_camera.yaw) * std::cos(m_camera.pitch)
    });
    m_camera.forward = fwd;
    m_camera.right = normalize(cross(fwd, Vec3{0.0f, 1.0f, 0.0f}));
    m_camera.up = cross(m_camera.right, fwd);
    m_camera.position = m_playerPos + Vec3{0.0f, 2.2f, 0.0f} - fwd * 4.8f;

    GraphicsSettings defaultGfx{};
    buildRenderOutputs(defaultGfx);
}

// ============================================================================
// GameWorld::spawnInitialWorldEntities
// ============================================================================
void GameWorld::spawnInitialWorldEntities() {
    // 1. Place player on a clear Downtown avenue near (0, GROUND_LEVEL, 12) facing skyline (-Z)
    Vec2 playerXZ{0.0f, 12.0f};
    if (m_city) {
        m_city->resolveCircleCollision(playerXZ, 0.8f, CityWorld::GROUND_LEVEL, 1.8f);
        // Ensure player isn't spawned in water
        if (m_city->isWater(playerXZ.x, playerXZ.y) && !m_city->roadNodes().empty()) {
            playerXZ = m_city->roadNodes()[0].pos;
        }
    }
    const float playerGroundY = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(playerXZ.x, playerXZ.y))
                                       : CityWorld::GROUND_LEVEL;
    m_playerPos = {playerXZ.x, playerGroundY, playerXZ.y};
    m_playerPrevPos = m_playerPos;
    m_playerYaw = PI; // Facing -Z toward the Downtown core skyline

    auto isSpotClear = [&](float x, float z, float minDist) -> bool {
        if (distanceXZ(Vec3{x, 0.0f, z}, m_playerPos) < minDist * 0.7f) return false;
        for (const auto& v : m_vehicles) {
            if (distanceXZ(v.pos, Vec3{x, 0.0f, z}) < minDist) return false;
        }
        return true;
    };

    // 2. Hero Sports Car parked ~11m from player so player can jump right in with [F]!
    {
        Vec2 heroXZ{playerXZ.x + 5.0f, playerXZ.y - 10.5f};
        if (m_city) {
            m_city->resolveCircleCollision(heroXZ, 2.5f, playerGroundY, 1.6f);
        }
        const float gy = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(heroXZ.x, heroXZ.y))
                                : CityWorld::GROUND_LEVEL;
        Vehicle hero{};
        hero.id = g_aux.nextEntityId++;
        hero.pos = {heroXZ.x, gy, heroXZ.y};
        hero.prevPos = hero.pos;
        hero.yaw = PI + 0.18f;
        hero.prevYaw = hero.yaw;
        hero.bodyColor = {0.90f, 0.10f, 0.12f}; // Metallic Ferrari crimson
        hero.bodyMesh = MeshID::SportsCarBody;
        hero.health = 140.0f;
        hero.occupiedByAI = false;
        hero.playerControlled = false;
        m_vehicles.push_back(hero);
    }

    // 3. Spawn 50+ AI civilian traffic cars & 8 patrolling Police Cruisers on city roadNodes()
    const auto& nodes = m_city ? m_city->roadNodes() : std::vector<RoadNode>{};
    if (!nodes.empty()) {
        // Build list of valid directed edges for clean road placement
        struct RoadEdge { int a; int b; };
        std::vector<RoadEdge> edges;
        edges.reserve(nodes.size() * 4);
        for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
            for (int d = 0; d < 4; ++d) {
                int nb = nodes[static_cast<size_t>(i)].neighbors[d];
                if (nb >= 0 && nb < static_cast<int>(nodes.size())) {
                    edges.push_back({i, nb});
                }
            }
        }

        // Deterministic shuffle of edges
        for (size_t i = edges.size(); i > 1; --i) {
            size_t j = static_cast<size_t>(randInt(0, static_cast<int>(i - 1)));
            std::swap(edges[i - 1], edges[j]);
        }

        auto spawnOnEdge = [&](const RoadEdge& e, bool isPolice, bool isSports) -> bool {
            const Vec2& pA = nodes[static_cast<size_t>(e.a)].pos;
            const Vec2& pB = nodes[static_cast<size_t>(e.b)].pos;
            Vec2 delta = pB - pA;
            float len = delta.length();
            if (len < 12.0f) return false;
            Vec2 dir = delta / len;
            Vec2 rightXZ{-dir.y, dir.x}; // Right-hand lane

            float t = randRange(0.22f, 0.78f);
            Vec2 posXZ = pA + delta * t + rightXZ * 3.6f;
            if (m_city && m_city->isWater(posXZ.x, posXZ.y)) return false;
            if (!isSpotClear(posXZ.x, posXZ.y, 11.5f)) return false;

            float gy = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(posXZ.x, posXZ.y))
                              : CityWorld::GROUND_LEVEL;
            Vehicle v{};
            v.id = g_aux.nextEntityId++;
            v.pos = {posXZ.x, gy, posXZ.y};
            v.prevPos = v.pos;
            v.yaw = yawFromDirXZ(dir.x, dir.y);
            v.prevYaw = v.yaw;
            v.currentNode = e.a;
            v.targetNode = e.b;
            v.occupiedByAI = true;
            v.playerControlled = false;
            v.isPolice = isPolice;
            if (isPolice) {
                v.bodyMesh = MeshID::PoliceCarBody;
                v.bodyColor = {0.92f, 0.94f, 0.98f};
                v.health = 150.0f;
                v.aiDesiredSpeed = randRange(16.0f, 21.0f);
            } else {
                v.bodyMesh = isSports ? MeshID::SportsCarBody : MeshID::SedanBody;
                v.bodyColor = kCarPalette[static_cast<size_t>(randInt(0, static_cast<int>(kCarPalette.size()) - 1))];
                v.health = isSports ? 120.0f : 100.0f;
                v.aiDesiredSpeed = isSports ? randRange(17.5f, 23.0f) : randRange(12.5f, 18.0f);
            }
            v.speed = v.aiDesiredSpeed * 0.5f;
            v.vel = forwardFromYaw(v.yaw) * v.speed;
            m_vehicles.push_back(v);
            return true;
        };

        int spawnedCiv = 0;
        int spawnedCop = 0;
        size_t edgeIdx = 0;
        // First spawn 8 patrolling Police Cruisers spread across the city
        while (spawnedCop < 8 && edgeIdx < edges.size()) {
            if (spawnOnEdge(edges[edgeIdx], true, false)) {
                ++spawnedCop;
            }
            ++edgeIdx;
        }
        // Then spawn 52 civilian traffic cars (mix of Sedans & Sports Cars)
        while (spawnedCiv < 52 && edgeIdx < edges.size()) {
            bool isSports = (rand01() < 0.30f);
            if (spawnOnEdge(edges[edgeIdx], false, isSports)) {
                ++spawnedCiv;
            }
            ++edgeIdx;
        }
    }

    // 4. Spawn 6+ parked roadside cars
    {
        int parkedSpawned = 0;
        if (m_city && !m_city->parkedCarSpawns().empty()) {
            const auto& spots = m_city->parkedCarSpawns();
            for (size_t i = 0; i < spots.size() && parkedSpawned < 8; ++i) {
                const Vec3& sp = spots[i];
                if (m_city->isWater(sp.x, sp.z)) continue;
                if (!isSpotClear(sp.x, sp.z, 8.0f)) continue;
                Vehicle v{};
                v.id = g_aux.nextEntityId++;
                v.pos = {sp.x, std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(sp.x, sp.z)), sp.z};
                v.prevPos = v.pos;
                v.yaw = (i % 2 == 0) ? 0.0f : HALF_PI;
                v.prevYaw = v.yaw;
                bool isSports = (i % 3 == 0);
                v.bodyMesh = isSports ? MeshID::SportsCarBody : MeshID::SedanBody;
                v.bodyColor = kCarPalette[i % kCarPalette.size()];
                v.health = 110.0f;
                v.occupiedByAI = false;
                m_vehicles.push_back(v);
                ++parkedSpawned;
            }
        }
        // Fallback roadside parked cars if city had fewer than 6 parked spots
        for (int k = parkedSpawned; k < 6 && !nodes.empty(); ++k) {
            const auto& rn = nodes[(static_cast<size_t>(k) * 7 + 3) % nodes.size()];
            Vec2 pxz = rn.pos + Vec2{11.0f, 6.0f};
            if (m_city) m_city->resolveCircleCollision(pxz, 2.4f, CityWorld::GROUND_LEVEL, 1.6f);
            if (m_city && m_city->isWater(pxz.x, pxz.y)) continue;
            if (!isSpotClear(pxz.x, pxz.y, 7.5f)) continue;
            Vehicle v{};
            v.id = g_aux.nextEntityId++;
            v.pos = {pxz.x, m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(pxz.x, pxz.y)) : CityWorld::GROUND_LEVEL, pxz.y};
            v.prevPos = v.pos;
            v.yaw = 0.0f;
            v.prevYaw = 0.0f;
            v.bodyMesh = (k % 2 == 0) ? MeshID::SportsCarBody : MeshID::SedanBody;
            v.bodyColor = kCarPalette[static_cast<size_t>(k) % kCarPalette.size()];
            v.occupiedByAI = false;
            m_vehicles.push_back(v);
        }
    }

    // 5. Spawn 6 Speedboats & 3 Harbor Police Patrol Boats at dockSpawns() and harbor water
    {
        int speedboatsSpawned = 0;
        int patrolBoatsSpawned = 0;

        if (m_city && !m_city->dockSpawns().empty()) {
            const auto& docks = m_city->dockSpawns();
            for (size_t i = 0; i < docks.size() && speedboatsSpawned < 5; ++i) {
                const DockSpawn& ds = docks[i];
                float waveY = sampleOceanWaveHeight(ds.boatPos.x, ds.boatPos.z, m_simTime);
                Vehicle b{};
                b.id = g_aux.nextEntityId++;
                b.pos = {ds.boatPos.x, waveY + 0.12f, ds.boatPos.z};
                b.prevPos = b.pos;
                b.yaw = ds.boatYaw;
                b.prevYaw = b.yaw;
                b.isBoat = true;
                b.isPolice = false;
                b.occupiedByAI = false; // Docked and ready for player to board!
                b.bodyMesh = MeshID::SpeedBoatHull;
                b.bodyColor = kBoatPalette[static_cast<size_t>(speedboatsSpawned) % kBoatPalette.size()];
                b.health = 150.0f;
                m_vehicles.push_back(b);
                ++speedboatsSpawned;
            }
        }

        // Helper to find open deep water in the harbor / ocean
        auto findOpenWater = [&](float minR, float maxR, Vec2& outXZ) -> bool {
            for (int tries = 0; tries < 90; ++tries) {
                float angle = randRange(0.0f, TWO_PI);
                float dist = randRange(minR, maxR);
                float x = std::cos(angle) * dist;
                float z = std::sin(angle) * dist;
                if (m_city && m_city->isWater(x, z) && m_city->getWaterDepth(x, z) > 2.2f) {
                    if (isSpotClear(x, z, 24.0f)) {
                        outXZ = {x, z};
                        return true;
                    }
                }
            }
            return false;
        };

        // Remaining Speedboats cruising the harbor
        while (speedboatsSpawned < 6) {
            Vec2 wxz{};
            if (!findOpenWater(180.0f, 620.0f, wxz)) {
                wxz = {360.0f + speedboatsSpawned * 35.0f, 380.0f};
            }
            Vehicle b{};
            b.id = g_aux.nextEntityId++;
            b.pos = {wxz.x, sampleOceanWaveHeight(wxz.x, wxz.y, m_simTime) + 0.12f, wxz.y};
            b.prevPos = b.pos;
            b.yaw = randRange(-PI, PI);
            b.prevYaw = b.yaw;
            b.isBoat = true;
            b.occupiedByAI = true;
            b.aiDesiredSpeed = randRange(11.0f, 16.0f);
            b.bodyMesh = MeshID::SpeedBoatHull;
            b.bodyColor = kBoatPalette[static_cast<size_t>(speedboatsSpawned) % kBoatPalette.size()];
            b.health = 150.0f;
            m_vehicles.push_back(b);
            ++speedboatsSpawned;
        }

        // 3 Harbor Police Patrol Boats patrolling water
        while (patrolBoatsSpawned < 3) {
            Vec2 wxz{};
            if (!findOpenWater(190.0f, 580.0f, wxz)) {
                wxz = {-320.0f + patrolBoatsSpawned * 80.0f, 440.0f};
            }
            Vehicle pb{};
            pb.id = g_aux.nextEntityId++;
            pb.pos = {wxz.x, sampleOceanWaveHeight(wxz.x, wxz.y, m_simTime) + 0.15f, wxz.y};
            pb.prevPos = pb.pos;
            pb.yaw = randRange(-PI, PI);
            pb.prevYaw = pb.yaw;
            pb.isBoat = true;
            pb.isPolice = true;
            pb.occupiedByAI = true;
            pb.aiDesiredSpeed = 14.0f;
            pb.bodyMesh = MeshID::PatrolBoatHull;
            pb.bodyColor = {0.90f, 0.93f, 0.98f};
            pb.health = 220.0f;
            m_vehicles.push_back(pb);
            ++patrolBoatsSpawned;
        }
    }

    // 6. Spawn 85+ Pedestrians on city->pedSpawnPoints() (+ 4 foot patrol officers)
    {
        const auto& pedPts = m_city ? m_city->pedSpawnPoints() : std::vector<Vec3>{};
        constexpr int kTargetCivPeds = 86;
        constexpr int kTargetBeatCops = 4;

        auto makePed = [&](const Vec3& pt, bool isCop) {
            Vec2 pxz{pt.x, pt.z};
            if (m_city) {
                m_city->resolveCircleCollision(pxz, 0.55f, pt.y, 1.8f);
                if (m_city->isWater(pxz.x, pxz.y)) return;
            }
            float gy = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(pxz.x, pxz.y))
                              : CityWorld::GROUND_LEVEL;
            Pedestrian p{};
            p.id = g_aux.nextEntityId++;
            p.pos = {pxz.x, gy, pxz.y};
            p.prevPos = p.pos;
            p.yaw = randRange(-PI, PI);
            p.walkPhase = randRange(0.0f, TWO_PI);
            p.health = isCop ? 110.0f : 65.0f;
            p.isCop = isCop;
            p.alive = true;
            p.shirtColor = isCop
                ? Vec3{0.10f, 0.18f, 0.38f}
                : kShirtPalette[static_cast<size_t>(randInt(0, static_cast<int>(kShirtPalette.size()) - 1))];
            p.stateTimer = randRange(3.0f, 10.0f);
            float ang = randRange(-PI, PI);
            p.patrolTarget = {pxz.x + std::sin(ang) * 28.0f, pxz.y + std::cos(ang) * 28.0f};
            m_peds.push_back(p);
        };

        if (!pedPts.empty()) {
            for (int i = 0; i < kTargetCivPeds; ++i) {
                size_t idx = (static_cast<size_t>(i) * 13 + static_cast<size_t>(randInt(0, 7))) % pedPts.size();
                Vec3 pt = pedPts[idx];
                pt.x += randRange(-1.4f, 1.4f);
                pt.z += randRange(-1.4f, 1.4f);
                makePed(pt, false);
            }
            for (int i = 0; i < kTargetBeatCops; ++i) {
                size_t idx = (static_cast<size_t>(i) * 29 + 5) % pedPts.size();
                makePed(pedPts[idx], true);
            }
        } else if (!nodes.empty()) {
            for (int i = 0; i < kTargetCivPeds + kTargetBeatCops; ++i) {
                const auto& rn = nodes[static_cast<size_t>(i) % nodes.size()];
                Vec3 pt{rn.pos.x + randRange(-12.0f, 12.0f), CityWorld::GROUND_LEVEL, rn.pos.y + randRange(-12.0f, 12.0f)};
                makePed(pt, i >= kTargetCivPeds);
            }
        }
    }
}

// ============================================================================
// GameWorld::update
// ============================================================================
void GameWorld::update(float dt, const InputState& input, GraphicsSettings& gfx) {
    dt = clampf(dt, 0.0001f, 0.05f);
    m_simTime += dt;

    // Save previous positions/yaws for accurate TAA motion vectors
    m_playerPrevPos = m_playerPos;
    for (auto& v : m_vehicles) {
        v.prevPos = v.pos;
        v.prevYaw = v.yaw;
    }
    for (auto& p : m_peds) {
        p.prevPos = p.pos;
    }

    // Decay HUD timers & threat timer
    if (m_hud.hitMarkerTimer > 0.0f) m_hud.hitMarkerTimer = std::max(0.0f, m_hud.hitMarkerTimer - dt);
    if (m_hud.damageFlashTimer > 0.0f) m_hud.damageFlashTimer = std::max(0.0f, m_hud.damageFlashTimer - dt);
    if (m_bannerTimer > 0.0f) {
        m_bannerTimer = std::max(0.0f, m_bannerTimer - dt);
        if (m_bannerTimer <= 0.0f) {
            m_hud.statusBanner.clear();
        }
    }
    if (g_aux.threatTimer > 0.0f) {
        g_aux.threatTimer = std::max(0.0f, g_aux.threatTimer - dt);
    }

    // Update explosion flash lights
    for (size_t i = 0; i < g_aux.explosionLights.size(); ) {
        g_aux.explosionLights[i].timer -= dt;
        if (g_aux.explosionLights[i].timer <= 0.0f) {
            g_aux.explosionLights[i] = g_aux.explosionLights.back();
            g_aux.explosionLights.pop_back();
        } else {
            ++i;
        }
    }

    // ---- Time-of-Day & AAA Graphics Feature Controls ----
    auto toggleFlag = [&](uint32_t vk, bool& flag, const char* label) {
        if (input.wasPressed(vk)) {
            flag = !flag;
            m_hud.statusBanner = std::string(label) + (flag ? ": ON" : ": OFF");
            m_bannerTimer = 2.2f;
        }
    };

    toggleFlag(VK_F1,  gfx.showDebugOverlay,       "Debug Telemetry Overlay");
    toggleFlag(VK_F2,  gfx.enableDynamicGI,        "Dynamic GI Probes");
    toggleFlag(VK_F3,  gfx.enableCSM,              "Cascaded Shadow Maps (CSM)");
    toggleFlag(VK_F4,  gfx.enableSSSS,             "Screen-Space Contact Shadows");
    toggleFlag(VK_F5,  gfx.enableSSAO,             "GTAO Ambient Occlusion");
    toggleFlag(VK_F6,  gfx.enableSSR,              "Screen-Space Reflections (SSR)");
    toggleFlag(VK_F7,  gfx.enableTAA,              "Temporal Anti-Aliasing (TAA)");
    toggleFlag(VK_F8,  gfx.enableVolumetricClouds, "Volumetric Clouds");
    toggleFlag(VK_F9,  gfx.enableVolumetricFog,    "Volumetric Fog & God Rays");
    toggleFlag(VK_F10, gfx.enableWater,            "Simulated Gerstner Water");
    toggleFlag(VK_F11, gfx.enableLensFlare,        "Anamorphic Lens Flare & Glare");
    toggleFlag('T',    gfx.autoCycleTime,          "Auto Time-of-Day Cycle");

    if (input.isDown(VK_OEM_4)) { // '[' scrub time backward
        gfx.timeOfDay = std::fmod(gfx.timeOfDay - 3.0f * dt + 24.0f, 24.0f);
    }
    if (input.isDown(VK_OEM_6)) { // ']' scrub time forward
        gfx.timeOfDay = std::fmod(gfx.timeOfDay + 3.0f * dt, 24.0f);
    }
    if (gfx.autoCycleTime) {
        gfx.timeOfDay = std::fmod(gfx.timeOfDay + 0.045f * dt, 24.0f);
    }

    // Camera perspective toggle
    if (input.wasPressed('V')) {
        m_camera.firstPerson = !m_camera.firstPerson;
        m_hud.statusBanner = m_camera.firstPerson ? "Camera: FIRST PERSON" : "Camera: THIRD PERSON";
        m_bannerTimer = 1.8f;
    }

    // Enter / Exit nearest vehicle or boat
    if (input.wasPressed('F')) {
        tryEnterOrExitVehicle();
    }

    // ---- Player Movement / Vehicle / Boat Control ----
    g_aux.playerBraking = false;
    g_aux.playerBoosting = false;

    if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        Vehicle& veh = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        if (veh.wrecked) {
            tryEnterOrExitVehicle();
        } else {
            float throttle = 0.0f;
            if (input.isDown('W')) throttle += 1.0f;
            if (input.isDown('S')) throttle -= 1.0f;
            float steer = 0.0f;
            if (input.isDown('A')) steer -= 1.0f;
            if (input.isDown('D')) steer += 1.0f;
            const bool handbrake = input.isDown(VK_SPACE);
            const bool boost = input.isDown(VK_SHIFT);

            if (veh.isBoat) {
                updateBoatPhysics(veh, dt, throttle, steer);
            } else {
                g_aux.playerBraking = (throttle < -0.1f && veh.speed > 1.5f) || handbrake;
                g_aux.playerBoosting = boost && (throttle > 0.2f);
                updateVehiclePhysics(veh, dt, throttle, steer, handbrake, boost);
            }

            // Keep player anchored to vehicle seat
            m_playerPos = veh.pos + Vec3{0.0f, veh.isBoat ? 0.85f : 0.75f, 0.0f};
            m_playerVel = veh.vel;
            m_playerYaw = veh.yaw;
            g_aux.playerSwimming = false;
        }
    } else {
        updatePlayerOnFoot(dt, input);
    }

    // ---- City AI, Pedestrians, Police Chase, Gunplay & Particles ----
    updateTrafficAI(dt);
    updatePedestrians(dt);
    updatePoliceSystem(dt);
    updateWeaponsAndProjectiles(dt, input);
    updateParticles(dt);

    // Check player respawn if health depleted
    if (m_hud.health <= 0.0f) {
        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].playerControlled = false;
            m_activeVehicleIdx = -1;
        }
        Vec2 spawnXZ{0.0f, 12.0f};
        if (m_city) m_city->resolveCircleCollision(spawnXZ, 0.8f, CityWorld::GROUND_LEVEL, 1.8f);
        m_playerPos = {spawnXZ.x, m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(spawnXZ.x, spawnXZ.y)) : CityWorld::GROUND_LEVEL, spawnXZ.y};
        m_playerPrevPos = m_playerPos;
        m_playerVel = {0.0f, 0.0f, 0.0f};
        m_hud.health = m_hud.maxHealth;
        m_hud.armor = 50.0f;
        m_wantedLevel = 0;
        m_wantedHeat = 0.0f;
        m_timeSinceSeenByPolice = 0.0f;
        for (auto& v : m_vehicles) {
            if (v.isPolice) v.sirenOn = false;
        }
        m_hud.statusBanner = "WASTED  -  RESPAWNED AT DOWNTOWN MEDICAL";
        m_bannerTimer = 4.0f;
    }

    // ---- Camera Update ----
    updateCamera(dt, input);

    // ---- Real-time Procedural Audio Update ----
    if (m_audio) {
        // Engine audio
        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            float maxSpd = v.isBoat ? 32.0f : (v.bodyMesh == MeshID::SportsCarBody ? 54.0f : 44.0f);
            float spdNorm = clampf(std::abs(v.speed) / maxSpd, 0.0f, 1.25f);
            // Multi-gear simulated RPM curve for cars, linear prop RPM for boats
            float rpmNorm = 0.14f;
            if (v.isBoat) {
                rpmNorm = clampf(0.15f + spdNorm * 0.85f + (input.isDown('W') ? 0.12f : 0.0f), 0.12f, 1.1f);
            } else {
                float gearSaw = fractf(spdNorm * 3.8f);
                float baseRpm = 0.12f + spdNorm * 0.45f + gearSaw * 0.42f;
                if (g_aux.playerBoosting) baseRpm += 0.22f;
                if (input.isDown('W')) baseRpm += 0.10f;
                rpmNorm = clampf(baseRpm, 0.12f, 1.15f);
            }
            m_audio->setEngineState(true, rpmNorm, v.isBoat, spdNorm);
        } else {
            m_audio->setEngineState(false, 0.0f, false, 0.0f);
        }

        // Nearest active police siren
        float bestSirenProx = 0.0f;
        for (const auto& v : m_vehicles) {
            if (v.isPolice && v.sirenOn && !v.wrecked) {
                float d = distance(v.pos, m_playerPos);
                float prox = clampf(1.0f - d / 150.0f, 0.0f, 1.0f);
                if (prox > bestSirenProx) bestSirenProx = prox;
            }
        }
        m_audio->setSirenState(bestSirenProx > 0.01f, bestSirenProx);

        // Ocean wave proximity
        float oceanProx = 0.0f;
        if (m_city) {
            if (m_city->isWater(m_playerPos.x, m_playerPos.z)) {
                oceanProx = 1.0f;
            } else {
                // Sample 8 radial probes out to 130m to gauge distance to shoreline/harbor
                float nearestWater = 135.0f;
                for (int k = 0; k < 8; ++k) {
                    float ang = static_cast<float>(k) * (TWO_PI / 8.0f);
                    float cx = std::cos(ang), cz = std::sin(ang);
                    for (float r = 18.0f; r <= 126.0f; r += 27.0f) {
                        if (m_city->isWater(m_playerPos.x + cx * r, m_playerPos.z + cz * r)) {
                            nearestWater = std::min(nearestWater, r);
                            break;
                        }
                    }
                }
                oceanProx = clampf(1.0f - nearestWater / 130.0f, 0.0f, 1.0f);
            }
        }
        m_audio->setOceanState(oceanProx);
    }

    // ---- Update Interact Prompt & Boat Wake Data ----
    m_hud.interactPrompt.clear();
    if (m_activeVehicleIdx < 0) {
        float bestDist = kInteractRadius;
        int bestIdx = -1;
        for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(i)];
            if (v.wrecked) continue;
            float d = distanceXZ(v.pos, m_playerPos);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
            }
        }
        if (bestIdx >= 0) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(bestIdx)];
            if (v.isBoat) {
                m_hud.interactPrompt = v.isPolice
                    ? "Press [F] to Board Harbor Patrol Boat"
                    : "Press [F] to Board Speedboat";
            } else if (v.isPolice) {
                m_hud.interactPrompt = "Press [F] to Hijack Police Cruiser";
            } else if (v.bodyMesh == MeshID::SportsCarBody) {
                m_hud.interactPrompt = "Press [F] to Drive Sports Car";
            } else {
                m_hud.interactPrompt = "Press [F] to Drive Sedan";
            }
        }
    }

    // Boat wake data for GPU water shader (xy = boat/player XZ, zw = velocity XZ)
    m_boatWakeData = {0.0f, 0.0f, 0.0f, 0.0f};
    if (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat) {
        const Vehicle& b = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_boatWakeData = {b.pos.x, b.pos.z, b.vel.x, b.vel.z};
    } else if (g_aux.playerSwimming) {
        m_boatWakeData = {m_playerPos.x, m_playerPos.z, m_playerVel.x, m_playerVel.z};
    } else {
        // Otherwise use nearest moving boat so harbor boats leave real wakes
        float bestBoatDist = 260.0f;
        for (const auto& v : m_vehicles) {
            if (v.isBoat && !v.wrecked && std::abs(v.speed) > 2.0f) {
                float d = distanceXZ(v.pos, m_playerPos);
                if (d < bestBoatDist) {
                    bestBoatDist = d;
                    m_boatWakeData = {v.pos.x, v.pos.z, v.vel.x, v.vel.z};
                }
            }
        }
    }

    // ---- Build Render Outputs (Instances, Dynamic Lights, Particles, HUD + Minimap) ----
    buildRenderOutputs(gfx);
}

// ============================================================================
// GameWorld::updatePlayerOnFoot
// ============================================================================
void GameWorld::updatePlayerOnFoot(float dt, const InputState& input) {
    Vec3 camFwdXZ{std::sin(m_camera.yaw), 0.0f, std::cos(m_camera.yaw)};
    Vec3 camRightXZ = rightFromYaw(m_camera.yaw);

    Vec3 moveDir{0.0f, 0.0f, 0.0f};
    if (input.isDown('W')) moveDir += camFwdXZ;
    if (input.isDown('S')) moveDir -= camFwdXZ;
    if (input.isDown('D')) moveDir += camRightXZ;
    if (input.isDown('A')) moveDir -= camRightXZ;

    const bool hasMove = moveDir.lengthSq() > 1e-4f;
    if (hasMove) {
        moveDir = normalize(moveDir);
    }

    const bool aiming = input.mouseDown(1);
    const bool sprinting = input.isDown(VK_SHIFT) && !aiming;
    const float waveH = sampleOceanWaveHeight(m_playerPos.x, m_playerPos.z, m_simTime);
    const float groundH = m_city ? m_city->getGroundHeight(m_playerPos.x, m_playerPos.z) : CityWorld::GROUND_LEVEL;
    const bool inDeepWater = m_city && m_city->isWater(m_playerPos.x, m_playerPos.z) && (groundH < waveH - 0.55f);

    if (inDeepWater && m_playerPos.y <= waveH - 0.25f) {
        g_aux.playerSwimming = true;
    } else if (!inDeepWater && m_playerPos.y >= groundH - 0.1f) {
        g_aux.playerSwimming = false;
    }

    if (g_aux.playerSwimming) {
        const float swimSpeed = sprinting ? 6.0f : 4.2f;
        Vec3 desiredVel = moveDir * swimSpeed;
        m_playerVel.x = lerpf(m_playerVel.x, desiredVel.x, clampf(dt * 6.0f, 0.0f, 1.0f));
        m_playerVel.z = lerpf(m_playerVel.z, desiredVel.z, clampf(dt * 6.0f, 0.0f, 1.0f));

        const float targetY = waveH - 0.45f;
        m_playerVel.y = (targetY - m_playerPos.y) * 7.5f;
        m_playerGrounded = false;

        // Climb onto nearby dock/pier or shoreline when pressing Space
        if (input.wasPressed(VK_SPACE)) {
            bool climbed = false;
            if (m_city) {
                // Check dock standing positions
                for (const auto& ds : m_city->dockSpawns()) {
                    if (distanceXZ(ds.dockStandingPos, m_playerPos) < 4.5f) {
                        m_playerPos = ds.dockStandingPos;
                        m_playerVel = {0.0f, 2.0f, 0.0f};
                        g_aux.playerSwimming = false;
                        climbed = true;
                        break;
                    }
                }
                // Or probe 2.5m forward for land/pier
                if (!climbed) {
                    Vec3 probe = m_playerPos + camFwdXZ * 2.4f;
                    float probeG = m_city->getGroundHeight(probe.x, probe.z);
                    if (!m_city->isWater(probe.x, probe.z) || probeG > waveH + 0.1f) {
                        m_playerPos.x = probe.x;
                        m_playerPos.z = probe.z;
                        m_playerPos.y = std::max(probeG, CityWorld::GROUND_LEVEL) + 0.15f;
                        m_playerVel = {0.0f, 3.0f, 0.0f};
                        g_aux.playerSwimming = false;
                    }
                }
            }
        }

        // Swim splash particles
        if (hasMove && rand01() < dt * 14.0f) {
            spawnParticle(
                {m_playerPos.x + randRange(-0.4f, 0.4f), waveH + 0.08f, m_playerPos.z + randRange(-0.4f, 0.4f)},
                {randRange(-1.0f, 1.0f), randRange(0.7f, 1.8f), randRange(-1.0f, 1.0f)},
                {0.88f, 0.95f, 1.0f, 0.65f},
                randRange(0.25f, 0.55f),
                0.55f,
                0.0f
            );
        }
    } else {
        const float moveSpeed = aiming ? 3.4f : (sprinting ? 8.8f : 5.2f);
        Vec3 desiredVel = moveDir * moveSpeed;
        const float accel = m_playerGrounded ? 14.0f : 4.5f;
        m_playerVel.x = lerpf(m_playerVel.x, desiredVel.x, clampf(dt * accel, 0.0f, 1.0f));
        m_playerVel.z = lerpf(m_playerVel.z, desiredVel.z, clampf(dt * accel, 0.0f, 1.0f));

        if (m_playerGrounded && input.wasPressed(VK_SPACE)) {
            m_playerVel.y = 7.6f;
            m_playerGrounded = false;
        }
        m_playerVel.y -= kGravity * dt;
    }

    m_playerPos += m_playerVel * dt;

    // Building collision
    Vec2 pxz{m_playerPos.x, m_playerPos.z};
    if (m_city) {
        m_city->resolveCircleCollision(pxz, 0.48f, m_playerPos.y, 1.8f);
    }

    // Soft separation from vehicles on foot
    for (const auto& v : m_vehicles) {
        if (v.isBoat && !g_aux.playerSwimming) continue;
        float minR = v.isBoat ? 2.1f : 1.95f;
        float dx = pxz.x - v.pos.x;
        float dz = pxz.y - v.pos.z;
        float dSq = dx * dx + dz * dz;
        if (dSq < minR * minR && dSq > 1e-5f && std::abs(m_playerPos.y - v.pos.y) < 1.8f) {
            float d = std::sqrt(dSq);
            float push = (minR - d);
            pxz.x += (dx / d) * push;
            pxz.y += (dz / d) * push;
        }
    }

    pxz.x = clampf(pxz.x, -kWorldOuterLimit, kWorldOuterLimit);
    pxz.y = clampf(pxz.y, -kWorldOuterLimit, kWorldOuterLimit);
    m_playerPos.x = pxz.x;
    m_playerPos.z = pxz.y;

    // Ground & pier landing check
    if (!g_aux.playerSwimming) {
        float newGround = m_city ? m_city->getGroundHeight(m_playerPos.x, m_playerPos.z) : CityWorld::GROUND_LEVEL;
        if (m_city && !m_city->isWater(m_playerPos.x, m_playerPos.z)) {
            if (m_playerPos.y <= newGround) {
                m_playerPos.y = newGround;
                m_playerVel.y = 0.0f;
                m_playerGrounded = true;
            } else {
                m_playerGrounded = false;
            }
        } else {
            // Over water (might be on a pier or falling into water)
            float pierTop = -100.0f;
            if (m_city) {
                for (const auto& col : m_city->colliders()) {
                    if (col.isPier && col.box.containsXZ(m_playerPos.x, m_playerPos.z)) {
                        pierTop = std::max(pierTop, col.box.max.y);
                    }
                }
            }
            if (pierTop > -50.0f && m_playerPos.y <= pierTop + 0.15f && m_playerPos.y >= pierTop - 0.8f) {
                m_playerPos.y = pierTop;
                m_playerVel.y = 0.0f;
                m_playerGrounded = true;
            } else if (m_playerPos.y <= waveH - 0.35f) {
                g_aux.playerSwimming = true;
                m_playerGrounded = false;
            }
        }
    }

    // Character facing & walk cycle animation
    const float horizSpeed = std::sqrt(m_playerVel.x * m_playerVel.x + m_playerVel.z * m_playerVel.z);
    if (aiming || m_muzzleFlashTimer > 0.0f || m_camera.firstPerson) {
        m_playerYaw = approachAngle(m_playerYaw, m_camera.yaw, 14.0f * dt);
    } else if (hasMove && horizSpeed > 0.3f) {
        float targetYaw = yawFromDirXZ(moveDir.x, moveDir.z);
        m_playerYaw = approachAngle(m_playerYaw, targetYaw, 10.5f * dt);
    }

    if (horizSpeed > 0.25f) {
        m_playerWalkPhase += horizSpeed * dt * 2.2f;
    }
}

// ============================================================================
// GameWorld::updateVehiclePhysics
// ============================================================================
void GameWorld::updateVehiclePhysics(Vehicle& v, float dt, float throttle, float steer, bool handbrake, bool boost) {
    if (v.wrecked) {
        v.vel *= std::max(0.0f, 1.0f - 3.0f * dt);
        v.speed = v.vel.length();
        return;
    }

    const bool isSports = (v.bodyMesh == MeshID::SportsCarBody);
    const bool isCop = v.isPolice;

    float maxFwdSpeed = isSports ? 54.0f : (isCop ? 50.0f : 39.0f);
    float maxRevSpeed = 14.0f;
    float engineAccel = isSports ? 24.5f : (isCop ? 22.0f : 16.5f);
    float brakeDecel = 34.0f;

    if (boost && throttle > 0.1f) {
        maxFwdSpeed *= 1.24f;
        engineAccel *= 1.55f;
    }

    Vec3 fwd = forwardFromYaw(v.yaw);
    Vec3 right = rightFromYaw(v.yaw);

    float fwdSpeed = dot(v.vel, fwd);
    float latSpeed = dot(v.vel, right);

    // Steering angle (speed-sensitive for smooth high-speed handling)
    const float speedFactor = clampf(std::abs(fwdSpeed) / 38.0f, 0.0f, 1.0f);
    const float maxSteer = lerpf(0.60f, 0.26f, speedFactor);
    const float targetSteer = clampf(steer, -1.0f, 1.0f) * maxSteer;
    v.steerAngle = lerpf(v.steerAngle, targetSteer, clampf(dt * 11.0f, 0.0f, 1.0f));

    // Longitudinal acceleration & braking
    float longAccel = 0.0f;
    if (throttle > 0.05f) {
        if (fwdSpeed < -1.0f) {
            longAccel = brakeDecel;
        } else {
            float topRatio = clampf(fwdSpeed / maxFwdSpeed, 0.0f, 1.0f);
            longAccel = engineAccel * throttle * (1.0f - 0.55f * topRatio * topRatio);
        }
    } else if (throttle < -0.05f) {
        if (fwdSpeed > 1.0f) {
            longAccel = -brakeDecel * std::abs(throttle);
        } else {
            float revRatio = clampf(-fwdSpeed / maxRevSpeed, 0.0f, 1.0f);
            longAccel = -engineAccel * 0.58f * std::abs(throttle) * (1.0f - revRatio);
        }
    } else {
        // Rolling resistance & engine braking
        longAccel = -fwdSpeed * 0.65f;
        if (std::abs(fwdSpeed) < 0.25f) fwdSpeed = 0.0f;
    }

    if (handbrake) {
        longAccel -= fwdSpeed * 2.4f;
    }

    fwdSpeed = clampf(fwdSpeed + longAccel * dt, -maxRevSpeed, maxFwdSpeed);

    // Yaw rate from steering (reverses cleanly when backing up)
    const float moveAuthority = clampf(std::abs(fwdSpeed) / 3.8f, 0.0f, 1.0f);
    const float dirSign = (fwdSpeed >= -0.05f) ? 1.0f : -1.0f;
    const float driftBonus = handbrake ? 1.48f : 1.0f;
    // Note: steer > 0 (D / right) -> yaw decreases (turning right)
    const float yawRate = -v.steerAngle * 3.15f * moveAuthority * dirSign * driftBonus;
    v.yaw = wrapAngle(v.yaw + yawRate * dt);

    // Recompute basis after yaw update
    fwd = forwardFromYaw(v.yaw);
    right = rightFromYaw(v.yaw);

    // Lateral grip vs handbrake drift
    const float lateralGrip = handbrake ? 2.15f : (isSports ? 10.5f : 8.5f);
    if (handbrake && std::abs(fwdSpeed) > 6.0f && std::abs(steer) > 0.1f) {
        // Kick tail out naturally into drift
        latSpeed += -steer * std::abs(fwdSpeed) * 0.22f * dt * 6.0f;
    }
    latSpeed *= std::exp(-lateralGrip * dt);

    // Reconstruct world velocity
    v.vel = fwd * fwdSpeed + right * latSpeed;
    v.speed = fwdSpeed;

    // Spin wheels (CarWheel mesh radius = 0.35m)
    v.wheelSpin += fwdSpeed * dt / 0.35f;
    if (v.wheelSpin > TWO_PI * 100.0f) v.wheelSpin -= TWO_PI * 100.0f;
    if (v.wheelSpin < -TWO_PI * 100.0f) v.wheelSpin += TWO_PI * 100.0f;

    // Body suspension lean (pitch on accel/brake, roll on cornering)
    // Negative pitch raises nose (+Z), negative roll leans outward left (+X goes down) on right turn
    const float targetPitch = clampf(-longAccel * 0.0024f, -0.065f, 0.075f);
    const float targetRoll = clampf(yawRate * std::abs(fwdSpeed) * 0.0032f, -0.095f, 0.095f);
    v.pitch = lerpf(v.pitch, targetPitch, clampf(dt * 8.0f, 0.0f, 1.0f));
    v.roll = lerpf(v.roll, targetRoll, clampf(dt * 8.0f, 0.0f, 1.0f));

    // Integrate position
    v.pos += v.vel * dt;

    // Building collision (bounce + slide)
    Vec2 posXZ{v.pos.x, v.pos.z};
    if (m_city) {
        Vec2 hitNormal{0.0f, 0.0f};
        if (m_city->resolveCircleCollision(posXZ, 2.15f, v.pos.y, 1.6f, &hitNormal)) {
            Vec3 n3{hitNormal.x, 0.0f, hitNormal.y};
            float vn = dot(v.vel, n3);
            if (vn < 0.0f) {
                float impactSpd = -vn;
                // Reflect lightly & slide along tangent
                v.vel -= n3 * (vn * 1.32f);
                v.vel *= 0.80f;
                v.speed = dot(v.vel, fwd);
                if (impactSpd > 7.5f) {
                    v.health -= impactSpd * 0.85f;
                    Vec3 sparkPos = v.pos - n3 * 1.8f + Vec3{0.0f, 0.7f, 0.0f};
                    for (int s = 0; s < 8; ++s) {
                        spawnParticle(
                            sparkPos,
                            n3 * randRange(2.0f, 7.0f) + Vec3{randRange(-3.0f, 3.0f), randRange(1.5f, 5.0f), randRange(-3.0f, 3.0f)},
                            {4.5f, 2.8f, 0.7f, 1.0f},
                            randRange(0.10f, 0.22f),
                            randRange(0.18f, 0.42f),
                            1.0f
                        );
                    }
                    if (v.playerControlled && m_audio) {
                        m_audio->playImpact(clampf(impactSpd / 25.0f, 0.3f, 1.2f));
                    }
                }
            }
        }
    }

    // Clamp to city/coast bounds
    posXZ.x = clampf(posXZ.x, -CityWorld::CITY_HALF_EXTENT - 40.0f, CityWorld::CITY_HALF_EXTENT + 40.0f);
    posXZ.y = clampf(posXZ.y, -CityWorld::CITY_HALF_EXTENT - 40.0f, CityWorld::CITY_HALF_EXTENT + 40.0f);
    v.pos.x = posXZ.x;
    v.pos.z = posXZ.y;

    // Ground height & water hazard check
    if (m_city) {
        if (m_city->isWater(v.pos.x, v.pos.z) && m_city->getWaterDepth(v.pos.x, v.pos.z) > 1.2f) {
            // Check if on a bridge/pier collider first
            float deckY = -100.0f;
            for (const auto& col : m_city->colliders()) {
                if (col.isPier && col.box.containsXZ(v.pos.x, v.pos.z)) {
                    deckY = std::max(deckY, col.box.max.y);
                }
            }
            if (deckY > -50.0f) {
                v.pos.y = deckY;
            } else {
                // Car plunged into deep harbor water -> stall & eject player into swim mode
                v.vel *= std::max(0.0f, 1.0f - 4.0f * dt);
                v.pos.y = lerpf(v.pos.y, -1.2f, clampf(dt * 1.5f, 0.0f, 1.0f));
                if (v.playerControlled && v.pos.y < -0.35f) {
                    tryEnterOrExitVehicle();
                    m_hud.statusBanner = "VEHICLE FLOODED - SWIM TO SHORE OR BOARD A BOAT!";
                    m_bannerTimer = 3.0f;
                }
            }
        } else {
            float gy = m_city->getGroundHeight(v.pos.x, v.pos.z);
            v.pos.y = lerpf(v.pos.y, std::max(CityWorld::GROUND_LEVEL, gy), clampf(dt * 16.0f, 0.0f, 1.0f));
        }
    }

    // Player-only drift tire smoke, screech audio & nitro boost exhaust flames
    if (v.playerControlled) {
        const float slipMag = std::abs(latSpeed) + (handbrake ? std::abs(fwdSpeed) * 0.25f : 0.0f);
        if (slipMag > 4.2f && std::abs(fwdSpeed) > 5.0f) {
            float intensity = clampf((slipMag - 4.0f) / 10.0f, 0.15f, 1.0f);
            if (m_audio) {
                m_audio->playTireScreech(intensity);
            }
            g_aux.tireSmokeAccum += dt * (18.0f + 24.0f * intensity);
            while (g_aux.tireSmokeAccum >= 1.0f) {
                g_aux.tireSmokeAccum -= 1.0f;
                for (float side : {-0.9f, 0.9f}) {
                    Vec3 wheelPos = v.pos - fwd * 1.38f + right * side + Vec3{0.0f, 0.18f, 0.0f};
                    spawnParticle(
                        wheelPos,
                        Vec3{randRange(-0.9f, 0.9f), randRange(0.6f, 1.6f), randRange(-0.9f, 0.9f)} - fwd * 1.2f,
                        {0.82f, 0.83f, 0.86f, 0.42f * intensity},
                        randRange(0.45f, 0.95f),
                        randRange(0.45f, 0.85f),
                        0.0f
                    );
                }
            }
        }

        // Nitro boost exhaust flame
        if (boost && throttle > 0.2f && fwdSpeed > 4.0f && rand01() < dt * 45.0f) {
            for (float side : {-0.45f, 0.45f}) {
                Vec3 tailPos = v.pos - fwd * 2.25f + right * side + Vec3{0.0f, 0.38f, 0.0f};
                spawnParticle(
                    tailPos,
                    -fwd * randRange(6.0f, 11.0f) + Vec3{randRange(-0.5f, 0.5f), randRange(-0.2f, 0.4f), randRange(-0.5f, 0.5f)},
                    {2.6f, 3.8f, 8.5f, 0.95f}, // Electric blue-white nitro flame
                    randRange(0.22f, 0.40f),
                    0.12f,
                    1.0f
                );
            }
        }
    }

    // Vehicle-to-vehicle collisions
    for (auto& other : m_vehicles) {
        if (&other == &v || other.isBoat) continue;
        float dx = v.pos.x - other.pos.x;
        float dz = v.pos.z - other.pos.z;
        float distSq = dx * dx + dz * dz;
        constexpr float kCarRadiusSum = 3.55f;
        if (distSq < kCarRadiusSum * kCarRadiusSum && distSq > 1e-5f) {
            float dist = std::sqrt(distSq);
            Vec3 n{dx / dist, 0.0f, dz / dist};
            float overlap = kCarRadiusSum - dist;
            v.pos += n * (overlap * 0.52f);
            other.pos -= n * (overlap * 0.52f);

            Vec3 relVel = v.vel - other.vel;
            float sepVel = dot(relVel, n);
            if (sepVel < 0.0f) {
                float imp = -sepVel * 0.72f;
                v.vel += n * imp;
                other.vel -= n * imp;
                v.speed = dot(v.vel, fwd);
                other.speed = dot(other.vel, forwardFromYaw(other.yaw));

                if (-sepVel > 7.0f) {
                    float dmg = (-sepVel) * 0.9f;
                    v.health -= dmg * 0.65f;
                    other.health -= dmg;
                    Vec3 hitP = (v.pos + other.pos) * 0.5f + Vec3{0.0f, 0.75f, 0.0f};
                    for (int s = 0; s < 6; ++s) {
                        spawnParticle(
                            hitP,
                            {randRange(-4.5f, 4.5f), randRange(1.5f, 5.5f), randRange(-4.5f, 4.5f)},
                            {5.0f, 3.0f, 0.8f, 1.0f},
                            randRange(0.10f, 0.20f),
                            0.30f,
                            1.0f
                        );
                    }
                    if (v.playerControlled) {
                        if (m_audio) m_audio->playImpact(clampf((-sepVel) / 22.0f, 0.35f, 1.2f));
                        if (other.isPolice) {
                            addWantedHeat(0.55f, "RAMMED POLICE CRUISER");
                        } else if (-sepVel > 13.0f) {
                            addWantedHeat(0.28f, "RECKLESS COLLISION");
                        }
                    }
                    if (other.health <= 0.0f && !other.wrecked) {
                        other.wrecked = true;
                        other.occupiedByAI = false;
                        other.sirenOn = false;
                        spawnExplosion(other.pos + Vec3{0.0f, 0.9f, 0.0f});
                    }
                }
            }
        }
    }

    // Check vehicle hitting pedestrians at speed
    if (std::abs(v.speed) > 5.5f) {
        for (auto& ped : m_peds) {
            if (!ped.alive) continue;
            if (distanceXZ(ped.pos, v.pos) < 2.25f && std::abs(ped.pos.y - v.pos.y) < 1.8f) {
                ped.health -= std::abs(v.speed) * 4.5f;
                ped.vel = normalize(ped.pos - v.pos) * std::min(14.0f, std::abs(v.speed) * 0.7f);
                ped.panicked = true;
                if (ped.health <= 0.0f) {
                    ped.alive = false;
                    if (v.playerControlled) {
                        m_hud.score += ped.isCop ? 100 : 25;
                        addWantedHeat(ped.isCop ? 0.90f : 0.45f, ped.isCop ? "OFFICER DOWN" : "HIT AND RUN");
                    }
                } else if (v.playerControlled) {
                    addWantedHeat(ped.isCop ? 0.55f : 0.25f, "RECKLESS DRIVING");
                }
            }
        }
    }

    // Smoke when damaged; explode at 0 HP
    if (v.health < 42.0f && !v.wrecked && rand01() < dt * 10.0f) {
        Vec3 hood = v.pos + fwd * 1.45f + Vec3{0.0f, 1.05f, 0.0f};
        spawnParticle(
            hood,
            {randRange(-0.6f, 0.6f), randRange(1.5f, 2.8f), randRange(-0.6f, 0.6f)},
            {0.25f, 0.25f, 0.27f, 0.55f},
            randRange(0.45f, 0.85f),
            0.9f,
            0.0f
        );
    }
    if (v.health <= 0.0f && !v.wrecked) {
        v.wrecked = true;
        v.occupiedByAI = false;
        v.sirenOn = false;
        spawnExplosion(v.pos + Vec3{0.0f, 0.9f, 0.0f});
    }
}

// ============================================================================
// GameWorld::updateBoatPhysics
// ============================================================================
void GameWorld::updateBoatPhysics(Vehicle& b, float dt, float throttle, float steer) {
    if (b.wrecked) {
        b.vel *= std::max(0.0f, 1.0f - 2.0f * dt);
        b.pos.y -= 0.4f * dt;
        return;
    }

    const float maxFwdSpeed = b.isPolice ? 29.0f : 33.5f;
    const float maxRevSpeed = 9.0f;
    const float thrustAccel = b.isPolice ? 15.0f : 17.5f;

    Vec3 fwd = forwardFromYaw(b.yaw);
    Vec3 left = leftFromYaw(b.yaw);
    Vec3 right = -left;

    float fwdSpeed = dot(b.vel, fwd);
    float latSpeed = dot(b.vel, right);

    // Smooth rudder turning (effective both planing and maneuvering near docks)
    const float targetSteer = clampf(steer, -1.0f, 1.0f) * 0.65f;
    b.steerAngle = lerpf(b.steerAngle, targetSteer, clampf(dt * 6.5f, 0.0f, 1.0f));

    const float rudderAuth = clampf(0.35f + std::abs(fwdSpeed) / 10.0f, 0.35f, 1.25f);
    const float dirSign = (fwdSpeed >= -0.4f) ? 1.0f : -1.0f;
    const float yawRate = -b.steerAngle * 2.15f * rudderAuth * dirSign;
    b.yaw = wrapAngle(b.yaw + yawRate * dt);

    fwd = forwardFromYaw(b.yaw);
    left = leftFromYaw(b.yaw);
    right = -left;

    // Hydrodynamic thrust & drag
    float accel = 0.0f;
    if (throttle > 0.05f) {
        float ratio = clampf(fwdSpeed / maxFwdSpeed, 0.0f, 1.0f);
        accel = thrustAccel * throttle * (1.0f - 0.62f * ratio * ratio);
    } else if (throttle < -0.05f) {
        if (fwdSpeed > 1.5f) {
            accel = -18.0f * std::abs(throttle);
        } else {
            accel = -9.5f * std::abs(throttle);
        }
    } else {
        // Water hull drag
        accel = -fwdSpeed * 0.85f;
        if (std::abs(fwdSpeed) < 0.15f) fwdSpeed = 0.0f;
    }

    fwdSpeed = clampf(fwdSpeed + accel * dt, -maxRevSpeed, maxFwdSpeed);
    // Lateral keel drag allows carving turns across waves
    latSpeed *= std::exp(-3.4f * dt);

    b.vel = fwd * fwdSpeed + right * latSpeed;
    b.speed = fwdSpeed;

    // Proposed horizontal step & prevent grounding onto solid land or piers
    Vec2 nextXZ{b.pos.x + b.vel.x * dt, b.pos.z + b.vel.z * dt};
    nextXZ.x = clampf(nextXZ.x, -kWorldOuterLimit, kWorldOuterLimit);
    nextXZ.y = clampf(nextXZ.y, -kWorldOuterLimit, kWorldOuterLimit);

    bool blockedByLand = false;
    if (m_city) {
        if (!m_city->isWater(nextXZ.x, nextXZ.y) || m_city->getWaterDepth(nextXZ.x, nextXZ.y) < 0.75f) {
            blockedByLand = true;
        }
        Vec2 colNormal{0.0f, 0.0f};
        if (m_city->resolveCircleCollision(nextXZ, 2.5f, 0.5f, 2.2f, &colNormal)) {
            Vec3 n3{colNormal.x, 0.0f, colNormal.y};
            float vn = dot(b.vel, n3);
            if (vn < 0.0f) {
                b.vel -= n3 * (vn * 1.4f);
                b.vel *= 0.65f;
            }
        }
    }

    if (blockedByLand) {
        // Estimate shoreline gradient toward deeper water and slide cleanly away
        float dRight = m_city->getWaterDepth(b.pos.x + 2.5f, b.pos.z) - m_city->getWaterDepth(b.pos.x - 2.5f, b.pos.z);
        float dFwd = m_city->getWaterDepth(b.pos.x, b.pos.z + 2.5f) - m_city->getWaterDepth(b.pos.x, b.pos.z - 2.5f);
        Vec3 deepDir = normalize(Vec3{dRight, 0.0f, dFwd});
        if (deepDir.lengthSq() < 0.1f) deepDir = -fwd;
        float vn = dot(b.vel, deepDir);
        if (vn < 0.0f) {
            b.vel -= deepDir * (vn * 1.45f);
        }
        b.vel *= 0.65f;
        b.pos.x += deepDir.x * 0.45f;
        b.pos.z += deepDir.z * 0.45f;
    } else {
        b.pos.x = nextXZ.x;
        b.pos.z = nextXZ.y;
    }

    // ---- Multi-Point Gerstner Wave Buoyancy (Bow, Stern, Port, Starboard) ----
    const Vec3 pBow   = b.pos + fwd * 2.9f;
    const Vec3 pStern = b.pos - fwd * 2.9f;
    const Vec3 pPort  = b.pos + left * 1.25f;
    const Vec3 pStbd  = b.pos - left * 1.25f;

    const float hBow   = sampleOceanWaveHeight(pBow.x,   pBow.z,   m_simTime);
    const float hStern = sampleOceanWaveHeight(pStern.x, pStern.z, m_simTime);
    const float hPort  = sampleOceanWaveHeight(pPort.x,  pPort.z,  m_simTime);
    const float hStbd  = sampleOceanWaveHeight(pStbd.x,  pStbd.z,  m_simTime);

    const float avgWaveH = 0.25f * (hBow + hStern + hPort + hStbd);
    const float speedNorm = clampf(std::abs(fwdSpeed) / maxFwdSpeed, 0.0f, 1.0f);
    const float planingLift = 0.26f * speedNorm;
    const float targetY = avgWaveH + 0.12f + planingLift;

    b.pos.y = lerpf(b.pos.y, targetY, clampf(dt * 9.5f, 0.0f, 1.0f));

    // Wave pitch & roll + planing bow-up trim + inward carve bank!
    // Negative pitch raises bow (+Z); positive roll raises port (+X)
    const float wavePitch = -std::atan2(hBow - hStern, 5.8f);
    const float planingPitch = -0.095f * speedNorm - clampf(throttle, 0.0f, 1.0f) * 0.035f;
    const float waveRoll = std::atan2(hPort - hStbd, 2.5f);
    // Turning right (steer > 0, yawRate < 0) leans starboard (-X) down / port (+X) up -> positive roll!
    const float carveRoll = -yawRate * speedNorm * 0.22f;

    b.pitch = lerpf(b.pitch, clampf(wavePitch + planingPitch, -0.35f, 0.35f), clampf(dt * 7.5f, 0.0f, 1.0f));
    b.roll  = lerpf(b.roll,  clampf(waveRoll + carveRoll, -0.40f, 0.40f), clampf(dt * 7.5f, 0.0f, 1.0f));

    // ---- Continuous White Bow Spray & Stern Wake Foam Particles ----
    if (std::abs(fwdSpeed) > 3.2f && distanceXZ(b.pos, m_playerPos) < 220.0f) {
        const float rate = b.playerControlled ? (24.0f + 38.0f * speedNorm) : (8.0f + 12.0f * speedNorm);
        g_aux.boatSprayAccum += dt * rate;
        while (g_aux.boatSprayAccum >= 1.0f) {
            g_aux.boatSprayAccum -= 1.0f;
            // Bow chine spray arching left & right
            for (float side : {-1.0f, 1.0f}) {
                Vec3 sprayPos = b.pos + fwd * 1.85f + left * (side * 1.05f);
                sprayPos.y = sampleOceanWaveHeight(sprayPos.x, sprayPos.z, m_simTime) + 0.15f;
                Vec3 sprayVel = left * (side * randRange(2.2f, 5.2f) * (0.4f + speedNorm))
                              - fwd * randRange(1.0f, 3.0f)
                              + Vec3{0.0f, randRange(1.4f, 3.4f) * (0.4f + speedNorm), 0.0f};
                spawnParticle(
                    sprayPos,
                    sprayVel,
                    {0.92f, 0.97f, 1.0f, 0.72f},
                    randRange(0.28f, 0.65f),
                    randRange(0.40f, 0.78f),
                    0.0f
                );
            }
            // Churning white stern prop wake foam directly behind outboard propellers
            const float sternDist = b.isPolice ? 4.45f : 3.65f;
            Vec3 wakePos = b.pos - fwd * sternDist + left * randRange(-0.75f, 0.75f);
            wakePos.y = sampleOceanWaveHeight(wakePos.x, wakePos.z, m_simTime) + 0.08f;
            spawnParticle(
                wakePos,
                -fwd * randRange(1.5f, 4.0f) + Vec3{randRange(-0.8f, 0.8f), randRange(0.2f, 0.8f), randRange(-0.8f, 0.8f)},
                {0.94f, 0.98f, 1.0f, 0.65f},
                randRange(0.55f, 1.25f),
                randRange(0.75f, 1.35f),
                0.0f
            );
        }
    }
}

// ============================================================================
// GameWorld::updateTrafficAI
// ============================================================================
void GameWorld::updateTrafficAI(float dt) {
    const auto& nodes = m_city ? m_city->roadNodes() : std::vector<RoadNode>{};

    for (auto& v : m_vehicles) {
        if (v.playerControlled || v.wrecked) {
            // Wrecked cars still emit occasional dark smoke
            if (v.wrecked && distanceXZ(v.pos, m_playerPos) < 120.0f && rand01() < dt * 4.5f) {
                spawnParticle(
                    v.pos + Vec3{randRange(-0.6f, 0.6f), 0.9f, randRange(-0.6f, 0.6f)},
                    {randRange(-0.4f, 0.4f), randRange(1.4f, 2.6f), randRange(-0.4f, 0.4f)},
                    {0.14f, 0.14f, 0.16f, 0.55f},
                    randRange(0.55f, 1.15f),
                    1.3f,
                    0.0f
                );
            }
            continue;
        }

        // Unoccupied parked cars / boats simply settle gently
        if (!v.occupiedByAI) {
            if (v.isBoat) {
                updateBoatPhysics(v, dt, 0.0f, 0.0f);
            } else {
                v.vel *= std::max(0.0f, 1.0f - 4.0f * dt);
                v.speed = dot(v.vel, forwardFromYaw(v.yaw));
            }
            continue;
        }

        // Active police vehicles during a chase are steered in updatePoliceSystem()
        if (v.isPolice && m_wantedLevel > 0) {
            continue;
        }

        // AI Cruising Boats (Harbor civilian + patrolling harbor police when wanted == 0)
        if (v.isBoat) {
            // Cruise smoothly along harbor circle / avoid land
            Vec3 fwd = forwardFromYaw(v.yaw);
            float lookAhead = 28.0f;
            Vec3 ahead = v.pos + fwd * lookAhead;
            float steer = 0.0f;
            bool needTurn = false;
            if (m_city) {
                if (!m_city->isWater(ahead.x, ahead.z) || m_city->getWaterDepth(ahead.x, ahead.z) < 2.2f) {
                    needTurn = true;
                }
            }
            if (std::abs(ahead.x) > kWorldOuterLimit - 60.0f || std::abs(ahead.z) > kWorldOuterLimit - 60.0f) {
                needTurn = true;
            }
            if (needTurn) {
                // Probe left vs right depth
                Vec3 leftP = v.pos + leftFromYaw(v.yaw) * 24.0f;
                Vec3 rightP = v.pos + rightFromYaw(v.yaw) * 24.0f;
                float dL = m_city ? m_city->getWaterDepth(leftP.x, leftP.z) : 5.0f;
                float dR = m_city ? m_city->getWaterDepth(rightP.x, rightP.z) : 5.0f;
                steer = (dL > dR) ? -0.85f : 0.85f;
            } else {
                steer = std::sin(m_simTime * 0.35f + static_cast<float>(v.id) * 1.7f) * 0.14f;
            }
            float throttle = (v.speed < v.aiDesiredSpeed) ? 0.62f : 0.15f;
            updateBoatPhysics(v, dt, throttle, steer);
            continue;
        }

        // AI Road Traffic Cars
        if (nodes.empty()) continue;

        // Ensure valid current/target node
        if (v.targetNode < 0 || v.targetNode >= static_cast<int>(nodes.size())) {
            int best = 0;
            float bestD = 1e30f;
            for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
                float d = (nodes[static_cast<size_t>(i)].pos - Vec2{v.pos.x, v.pos.z}).lengthSq();
                if (d < bestD) { bestD = d; best = i; }
            }
            v.currentNode = best;
            v.targetNode = best;
            for (int d = 0; d < 4; ++d) {
                int nb = nodes[static_cast<size_t>(best)].neighbors[d];
                if (nb >= 0 && nb < static_cast<int>(nodes.size())) {
                    v.targetNode = nb;
                    break;
                }
            }
        }

        const RoadNode& tgtNode = nodes[static_cast<size_t>(v.targetNode)];
        Vec2 curPos2 = (v.currentNode >= 0 && v.currentNode < static_cast<int>(nodes.size()))
            ? nodes[static_cast<size_t>(v.currentNode)].pos
            : Vec2{v.pos.x, v.pos.z};
        Vec2 edgeDir = tgtNode.pos - curPos2;
        float edgeLen = edgeDir.length();
        if (edgeLen > 1e-3f) edgeDir = edgeDir / edgeLen;
        else edgeDir = {std::sin(v.yaw), std::cos(v.yaw)};

        Vec2 rightLane{-edgeDir.y, edgeDir.x};
        Vec2 targetXZ = tgtNode.pos + rightLane * 3.6f;

        Vec2 toTarget = targetXZ - Vec2{v.pos.x, v.pos.z};
        float distToTarget = toTarget.length();

        // Advance to next intersection node when close
        if (distToTarget < 6.5f) {
            int prev = v.currentNode;
            v.currentNode = v.targetNode;
            const RoadNode& here = nodes[static_cast<size_t>(v.currentNode)];
            int candidates[4];
            int straightCandidate = -1;
            int candCount = 0;
            for (int d = 0; d < 4; ++d) {
                int nb = here.neighbors[d];
                if (nb < 0 || nb >= static_cast<int>(nodes.size())) continue;
                if (nb == prev) continue; // avoid U-turn if possible
                candidates[candCount++] = nb;
                Vec2 nd = nodes[static_cast<size_t>(nb)].pos - here.pos;
                float nlen = nd.length();
                if (nlen > 1e-3f && dot(nd / nlen, edgeDir) > 0.7f) {
                    straightCandidate = nb;
                }
            }
            if (candCount > 0) {
                if (straightCandidate >= 0 && rand01() < 0.62f) {
                    v.targetNode = straightCandidate;
                } else {
                    v.targetNode = candidates[randInt(0, candCount - 1)];
                }
            } else if (prev >= 0) {
                v.targetNode = prev; // dead end U-turn
            }
        }

        // Steering toward lane waypoint
        float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.y);
        float yawErr = wrapAngle(desiredYaw - v.yaw);
        // Remember: steer > 0 turns right (decreases yaw), steer < 0 turns left (increases yaw)
        float steer = clampf(-yawErr * 1.75f, -1.0f, 1.0f);

        // Panic check if gunfire/explosion happened nearby
        const bool panicked = (g_aux.threatTimer > 0.0f && distanceXZ(v.pos, g_aux.lastThreatPos) < 48.0f);
        float desiredSpeed = panicked ? (v.aiDesiredSpeed * 1.45f) : v.aiDesiredSpeed;

        // Traffic light obedience (unless panicked!)
        bool mustStop = false;
        if (!panicked && m_city && tgtNode.hasTrafficLight && distToTarget > 8.5f && distToTarget < 18.5f) {
            bool movingAlongX = std::abs(edgeDir.x) > std::abs(edgeDir.y);
            bool greenX = m_city->isTrafficGreenX(v.targetNode, m_simTime);
            if ((movingAlongX && !greenX) || (!movingAlongX && greenX)) {
                mustStop = true;
            }
        }

        // Forward obstacle sensing (other vehicles & on-foot player)
        Vec3 fwd = forwardFromYaw(v.yaw);
        Vec3 right = rightFromYaw(v.yaw);
        float closestObstacle = 999.0f;
        for (const auto& other : m_vehicles) {
            if (&other == &v || other.isBoat) continue;
            Vec3 rel = other.pos - v.pos;
            float fDist = dot(rel, fwd);
            if (fDist > 1.5f && fDist < 19.0f) {
                float rDist = std::abs(dot(rel, right));
                if (rDist < 2.6f && fDist < closestObstacle) {
                    closestObstacle = fDist;
                }
            }
        }
        // Brake for on-foot player if standing in road
        if (m_activeVehicleIdx < 0 && !panicked) {
            Vec3 relP = m_playerPos - v.pos;
            float fDist = dot(relP, fwd);
            if (fDist > 1.0f && fDist < 14.0f && std::abs(dot(relP, right)) < 2.2f) {
                closestObstacle = std::min(closestObstacle, fDist);
            }
        }

        if (closestObstacle < 8.5f) {
            mustStop = true;
        } else if (closestObstacle < 18.0f) {
            desiredSpeed *= clampf((closestObstacle - 8.5f) / 9.5f, 0.1f, 1.0f);
        }

        // Slow slightly for sharp turns
        if (std::abs(yawErr) > 0.45f) {
            desiredSpeed = std::min(desiredSpeed, 9.5f);
        }

        float throttle = 0.0f;
        if (mustStop) {
            throttle = (v.speed > 0.6f) ? -0.95f : 0.0f;
        } else if (v.speed < desiredSpeed - 0.5f) {
            throttle = clampf((desiredSpeed - v.speed) * 0.20f, 0.2f, 0.92f);
        } else if (v.speed > desiredSpeed + 2.5f) {
            throttle = -0.45f;
        }

        updateVehiclePhysics(v, dt, throttle, steer, false, false);
    }
}

// ============================================================================
// GameWorld::updatePedestrians
// ============================================================================
void GameWorld::updatePedestrians(float dt) {
    for (auto& p : m_peds) {
        if (!p.alive) continue;

        // Armed cops during active wanted level are driven by updatePoliceSystem()
        if (p.isCop && m_wantedLevel > 0) {
            continue;
        }

        // Check panic trigger from recent gunfire/explosion or fast player car nearby
        bool threatNear = false;
        Vec3 threatPos = g_aux.lastThreatPos;
        if (g_aux.threatTimer > 0.0f && distanceXZ(p.pos, g_aux.lastThreatPos) < 42.0f) {
            threatNear = true;
        } else if (m_activeVehicleIdx >= 0 && distanceXZ(p.pos, m_playerPos) < 11.0f && m_playerVel.length() > 14.0f) {
            threatNear = true;
            threatPos = m_playerPos;
        }

        if (threatNear && !p.isCop) {
            p.panicked = true;
            p.stateTimer = 5.5f;
        }

        p.stateTimer -= dt;
        Vec2 desiredDir{0.0f, 0.0f};
        float moveSpeed = 1.85f;

        if (p.panicked) {
            moveSpeed = 5.6f;
            Vec2 away{p.pos.x - threatPos.x, p.pos.z - threatPos.z};
            if (away.lengthSq() > 1e-4f) {
                desiredDir = away / away.length();
            } else {
                desiredDir = {std::sin(p.yaw), std::cos(p.yaw)};
            }
            if (p.stateTimer <= 0.0f) {
                p.panicked = false;
                p.stateTimer = randRange(4.0f, 9.0f);
            }
        } else {
            Vec2 toTgt{p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
            if (toTgt.lengthSq() < 4.5f || p.stateTimer <= 0.0f) {
                // Pick a new sidewalk-aligned direction (cardinal turns along blocks)
                const float baseAngles[4] = {0.0f, HALF_PI, PI, -HALF_PI};
                float a = baseAngles[randInt(0, 3)] + randRange(-0.2f, 0.2f);
                float dist = randRange(18.0f, 42.0f);
                p.patrolTarget = {p.pos.x + std::sin(a) * dist, p.pos.z + std::cos(a) * dist};
                p.stateTimer = randRange(5.0f, 12.0f);
                toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
            }
            float len = toTgt.length();
            if (len > 1e-3f) desiredDir = toTgt / len;
            moveSpeed = p.isCop ? 2.15f : 1.75f;
        }

        p.vel.x = lerpf(p.vel.x, desiredDir.x * moveSpeed, clampf(dt * 8.0f, 0.0f, 1.0f));
        p.vel.z = lerpf(p.vel.z, desiredDir.y * moveSpeed, clampf(dt * 8.0f, 0.0f, 1.0f));

        Vec2 nextXZ{p.pos.x + p.vel.x * dt, p.pos.z + p.vel.z * dt};
        if (m_city) {
            // Avoid walking into water
            if (m_city->isWater(nextXZ.x, nextXZ.y)) {
                p.patrolTarget = {p.pos.x - desiredDir.x * 20.0f, p.pos.z - desiredDir.y * 20.0f};
                p.vel.x = -p.vel.x;
                p.vel.z = -p.vel.z;
                nextXZ = {p.pos.x, p.pos.z};
            }
            Vec2 colN{0.0f, 0.0f};
            if (m_city->resolveCircleCollision(nextXZ, 0.45f, p.pos.y, 1.8f, &colN)) {
                // Turn cleanly around building corners
                p.patrolTarget = {nextXZ.x + colN.x * 16.0f - colN.y * 16.0f, nextXZ.y + colN.y * 16.0f + colN.x * 16.0f};
            }
            p.pos.y = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
        }

        p.pos.x = clampf(nextXZ.x, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
        p.pos.z = clampf(nextXZ.y, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);

        float spd = std::sqrt(p.vel.x * p.vel.x + p.vel.z * p.vel.z);
        if (spd > 0.2f) {
            p.yaw = approachAngle(p.yaw, yawFromDirXZ(p.vel.x, p.vel.z), 8.0f * dt);
            p.walkPhase += spd * dt * 2.8f;
        }
    }
}

// ============================================================================
// GameWorld::updatePoliceSystem
// ============================================================================
void GameWorld::updatePoliceSystem(float dt) {
    if (m_wantedLevel <= 0) {
        m_hud.evadingPolice = false;
        m_timeSinceSeenByPolice = 0.0f;
        if (m_wantedHeat > 0.0f) {
            m_wantedHeat = std::max(0.0f, m_wantedHeat - dt * 0.05f);
        }
        return;
    }

    const bool playerOnWater = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat)
                            || g_aux.playerSwimming
                            || (m_city && m_city->isWater(m_playerPos.x, m_playerPos.z));

    bool anyPoliceHasLOS = false;
    int activeCruisers = 0;
    int activePatrolBoats = 0;
    int activeFootCops = 0;

    // 1. Update chasing Police Cruisers & Harbor Patrol Boats
    for (auto& v : m_vehicles) {
        if (!v.isPolice || v.wrecked || v.playerControlled || !v.occupiedByAI) continue;

        v.sirenOn = true;
        v.sirenPhase += dt * 8.5f;
        if (v.fireCooldown > 0.0f) v.fireCooldown -= dt;

        const float distToPlayer = distance(v.pos, m_playerPos);

        // LOS check
        if (distToPlayer < 105.0f) {
            Vec3 eyeA = v.pos + Vec3{0.0f, 1.8f, 0.0f};
            Vec3 eyeB = m_playerPos + Vec3{0.0f, 1.4f, 0.0f};
            Vec3 toP = eyeB - eyeA;
            float len = toP.length();
            float hitD = 0.0f;
            Vec3 hitN{};
            bool blocked = (m_city && len > 1.0f)
                ? m_city->raycastBuildings(eyeA, toP / len, len - 0.5f, hitD, hitN)
                : false;
            if (!blocked) {
                anyPoliceHasLOS = true;
            }
        }

        if (v.isBoat) {
            ++activePatrolBoats;
            // Harbor Police Patrol Boat pursues if player is on/near water!
            if (playerOnWater || distToPlayer < 160.0f) {
                Vec3 predicted = m_playerPos + m_playerVel * clampf(distToPlayer / 35.0f, 0.0f, 1.2f);
                Vec3 toTarget = predicted - v.pos;
                float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.z);
                float yawErr = wrapAngle(desiredYaw - v.yaw);
                float steer = clampf(-yawErr * 1.8f, -1.0f, 1.0f);

                // Avoid land/shoreline while pursuing
                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 probe = v.pos + fwd * 22.0f;
                if (m_city && (!m_city->isWater(probe.x, probe.z) || m_city->getWaterDepth(probe.x, probe.z) < 1.5f)) {
                    Vec3 leftP = v.pos + leftFromYaw(v.yaw) * 20.0f;
                    Vec3 rightP = v.pos + rightFromYaw(v.yaw) * 20.0f;
                    steer = (m_city->getWaterDepth(leftP.x, leftP.z) > m_city->getWaterDepth(rightP.x, rightP.z)) ? -1.0f : 1.0f;
                }

                float throttle = (distToPlayer > 18.0f) ? 1.0f : 0.35f;
                updateBoatPhysics(v, dt, throttle, steer);

                // Patrol boat fires bursts at wanted player on water
                if (distToPlayer < 72.0f && m_wantedLevel >= 2 && v.fireCooldown <= 0.0f) {
                    Vec3 muzzle = v.pos + Vec3{0.0f, 1.75f, 0.0f} + fwd * 1.5f;
                    Vec3 aimDir = normalize((m_playerPos + Vec3{0.0f, 0.8f, 0.0f}) - muzzle);
                    fireWeapon(false, muzzle, aimDir, WeaponType::AssaultRifle);
                    v.fireCooldown = lerpf(1.4f, 0.55f, static_cast<float>(m_wantedLevel - 1) / 4.0f);
                }
            } else {
                // Keep patrolling harbor if player is deep inland
                updateBoatPhysics(v, dt, 0.45f, std::sin(m_simTime * 0.4f + static_cast<float>(v.id)) * 0.25f);
            }
            continue;
        }

        // Land Police Cruiser pursuit AI
        ++activeCruisers;

        // Predict player position for high-speed intercept & ramming
        const float leadTime = clampf(distToPlayer / 45.0f, 0.0f, 1.15f);
        Vec3 targetPos = m_playerPos + m_playerVel * leadTime;

        // If player is out on deep water, police cruisers hold along the nearest waterfront/dock!
        if (playerOnWater && m_city && m_city->isWater(targetPos.x, targetPos.z)) {
            targetPos = lerp(v.pos, m_playerPos, 0.5f);
        }

        Vec3 toTarget = targetPos - v.pos;
        float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.z);
        float yawErr = wrapAngle(desiredYaw - v.yaw);
        float steer = clampf(-yawErr * 2.1f, -1.0f, 1.0f);

        // Building & water obstacle avoidance feelers so police cars navigate skyscrapers smoothly!
        Vec3 fwd = forwardFromYaw(v.yaw);
        Vec3 right = rightFromYaw(v.yaw);
        bool blockedAhead = false;
        if (m_city) {
            float hitC = 0.0f, hitL = 0.0f, hitR = 0.0f;
            Vec3 n{};
            Vec3 rayOrig = v.pos + Vec3{0.0f, 1.0f, 0.0f};
            bool bC = m_city->raycastBuildings(rayOrig, fwd, 18.0f, hitC, n);
            Vec3 dirL = normalize(fwd - right * 0.55f);
            Vec3 dirR = normalize(fwd + right * 0.55f);
            bool bL = m_city->raycastBuildings(rayOrig, dirL, 16.0f, hitL, n);
            bool bR = m_city->raycastBuildings(rayOrig, dirR, 16.0f, hitR, n);

            // Also avoid driving into ocean
            Vec3 waterProbe = v.pos + fwd * 14.0f;
            bool waterAhead = m_city->isWater(waterProbe.x, waterProbe.z) && m_city->getWaterDepth(waterProbe.x, waterProbe.z) > 1.0f;

            if (bC || waterAhead) {
                blockedAhead = true;
                if (!bL && bR) steer = -1.0f;
                else if (bL && !bR) steer = 1.0f;
                else steer = (hitL > hitR) ? -1.0f : 1.0f;
            } else if (bL && !bR) {
                steer = std::max(steer, 0.65f);
            } else if (bR && !bL) {
                steer = std::min(steer, -0.65f);
            }
        }

        // Stuck recovery (brief reverse if wedged against building)
        if (v.aiWaitTimer > 0.0f) {
            v.aiWaitTimer -= dt;
            updateVehiclePhysics(v, dt, -0.85f, -steer, false, false);
        } else {
            if (blockedAhead && std::abs(v.speed) < 1.2f && distToPlayer > 12.0f) {
                v.aiWaitTimer = 0.85f;
            }
            float throttle = 1.0f;
            if (distToPlayer < 14.0f && m_activeVehicleIdx < 0) {
                // Slow to block on-foot player and shoot
                throttle = (distToPlayer < 9.5f) ? -0.6f : 0.25f;
            } else if (std::abs(yawErr) > 1.25f && v.speed > 16.0f) {
                throttle = 0.15f;
            }
            const bool boost = (m_wantedLevel >= 3 && distToPlayer > 28.0f && std::abs(yawErr) < 0.35f);
            updateVehiclePhysics(v, dt, throttle, steer, false, boost);
        }

        // Cruisers fire from windows at 2+ stars when close & have LOS
        if (m_wantedLevel >= 2 && distToPlayer < 38.0f && v.fireCooldown <= 0.0f && anyPoliceHasLOS) {
            Vec3 muzzle = v.pos + Vec3{0.0f, 1.45f, 0.0f};
            Vec3 aimDir = normalize((m_playerPos + Vec3{0.0f, 1.0f, 0.0f}) - muzzle);
            fireWeapon(false, muzzle, aimDir, WeaponType::Pistol);
            v.fireCooldown = lerpf(1.65f, 0.65f, static_cast<float>(m_wantedLevel - 1) / 4.0f);
        }
    }

    // 2. Update Armed Cops on Foot
    for (auto& cop : m_peds) {
        if (!cop.alive || !cop.isCop) continue;
        ++activeFootCops;
        if (cop.shootCooldown > 0.0f) cop.shootCooldown -= dt;

        const float dist = distance(cop.pos, m_playerPos);
        Vec3 eyeA = cop.pos + Vec3{0.0f, 1.55f, 0.0f};
        Vec3 eyeB = m_playerPos + Vec3{0.0f, 1.25f, 0.0f};
        Vec3 toP = eyeB - eyeA;
        float len = toP.length();
        float hitD = 0.0f;
        Vec3 hitN{};
        bool hasLOS = (dist < 85.0f) && !(m_city && len > 1.0f && m_city->raycastBuildings(eyeA, toP / len, len - 0.5f, hitD, hitN));
        if (hasLOS) {
            anyPoliceHasLOS = true;
        }

        // Move toward engagement range (16..28m), strafe lightly while engaging
        Vec2 dirXZ{m_playerPos.x - cop.pos.x, m_playerPos.z - cop.pos.z};
        float lenXZ = dirXZ.length();
        Vec2 moveDir{0.0f, 0.0f};
        float speed = 0.0f;
        if (lenXZ > 1e-3f) {
            dirXZ = dirXZ / lenXZ;
            if (dist > 22.0f || !hasLOS) {
                moveDir = dirXZ;
                speed = 5.4f;
            } else if (dist < 10.0f) {
                moveDir = {-dirXZ.x, -dirXZ.y};
                speed = 3.2f;
            } else {
                // Tactical lateral strafe
                float strafeSign = ((cop.id % 2 == 0) ? 1.0f : -1.0f) * std::sin(m_simTime * 0.9f + static_cast<float>(cop.id));
                moveDir = {-dirXZ.y * strafeSign, dirXZ.x * strafeSign};
                speed = 2.6f;
            }
        }

        cop.vel.x = lerpf(cop.vel.x, moveDir.x * speed, clampf(dt * 8.0f, 0.0f, 1.0f));
        cop.vel.z = lerpf(cop.vel.z, moveDir.y * speed, clampf(dt * 8.0f, 0.0f, 1.0f));

        Vec2 nextXZ{cop.pos.x + cop.vel.x * dt, cop.pos.z + cop.vel.z * dt};
        if (m_city) {
            if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
                m_city->resolveCircleCollision(nextXZ, 0.45f, cop.pos.y, 1.8f);
                cop.pos.x = nextXZ.x;
                cop.pos.z = nextXZ.y;
                cop.pos.y = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
            }
        } else {
            cop.pos.x = nextXZ.x;
            cop.pos.z = nextXZ.y;
        }

        cop.yaw = approachAngle(cop.yaw, yawFromDirXZ(m_playerPos.x - cop.pos.x, m_playerPos.z - cop.pos.z), 10.0f * dt);
        float spd = std::sqrt(cop.vel.x * cop.vel.x + cop.vel.z * cop.vel.z);
        if (spd > 0.2f) cop.walkPhase += spd * dt * 2.8f;

        // Open fire if in range with line of sight
        if (hasLOS && dist < 52.0f && cop.shootCooldown <= 0.0f) {
            Vec3 muzzle = cop.pos + Vec3{0.0f, 1.35f, 0.0f} + forwardFromYaw(cop.yaw) * 0.55f;
            Vec3 aimDir = normalize(eyeB - muzzle);
            WeaponType wt = (m_wantedLevel >= 4) ? WeaponType::AssaultRifle : WeaponType::Pistol;
            fireWeapon(false, muzzle, aimDir, wt);
            cop.shootCooldown = lerpf(1.35f, 0.42f, static_cast<float>(m_wantedLevel - 1) / 4.0f) + randRange(0.0f, 0.35f);
        }
    }

    // 3. Escalating Reinforcements based on Wanted Stars (1..5)
    m_policeSpawnTimer -= dt;
    if (m_policeSpawnTimer <= 0.0f) {
        m_policeSpawnTimer = lerpf(5.0f, 2.2f, static_cast<float>(m_wantedLevel - 1) / 4.0f);

        const int desiredCruisers = std::min(10, 2 * m_wantedLevel);
        const int desiredFootCops = (m_wantedLevel >= 2) ? std::min(12, (m_wantedLevel - 1) * 3) : 0;
        const int desiredPatrolBoats = playerOnWater ? std::min(4, 1 + m_wantedLevel) : 3;

        // Count nearby cruisers within 220m (reposition very far ones if needed)
        int nearbyCruisers = 0;
        for (const auto& v : m_vehicles) {
            if (v.isPolice && !v.isBoat && !v.wrecked && !v.playerControlled && distanceXZ(v.pos, m_playerPos) < 220.0f) {
                ++nearbyCruisers;
            }
        }

        // Spawn or relocate police cruiser on a road node 80..170m from player
        if (nearbyCruisers < desiredCruisers && m_city && !m_city->roadNodes().empty() && !playerOnWater) {
            const auto& nodes = m_city->roadNodes();
            int chosenNode = -1;
            for (int tries = 0; tries < 24; ++tries) {
                int idx = randInt(0, static_cast<int>(nodes.size()) - 1);
                float d = (nodes[static_cast<size_t>(idx)].pos - Vec2{m_playerPos.x, m_playerPos.z}).length();
                if (d > 78.0f && d < 175.0f) {
                    chosenNode = idx;
                    break;
                }
            }
            if (chosenNode >= 0) {
                const Vec2& p = nodes[static_cast<size_t>(chosenNode)].pos;
                float gy = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(p.x, p.y));
                if (activeCruisers >= 10) {
                    // Recycle farthest cruiser instead of growing array unbounded
                    int farIdx = -1;
                    float farD = 0.0f;
                    for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
                        const auto& v = m_vehicles[static_cast<size_t>(i)];
                        if (v.isPolice && !v.isBoat && !v.playerControlled && !v.wrecked) {
                            float d = distanceXZ(v.pos, m_playerPos);
                            if (d > farD) { farD = d; farIdx = i; }
                        }
                    }
                    if (farIdx >= 0 && farD > 200.0f) {
                        auto& v = m_vehicles[static_cast<size_t>(farIdx)];
                        v.pos = {p.x, gy, p.y};
                        v.prevPos = v.pos;
                        v.vel = {0.0f, 0.0f, 0.0f};
                        v.yaw = yawFromDirXZ(m_playerPos.x - p.x, m_playerPos.z - p.y);
                        v.prevYaw = v.yaw;
                        v.health = 150.0f;
                    }
                } else {
                    Vehicle pc{};
                    pc.id = g_aux.nextEntityId++;
                    pc.pos = {p.x, gy, p.y};
                    pc.prevPos = pc.pos;
                    pc.yaw = yawFromDirXZ(m_playerPos.x - p.x, m_playerPos.z - p.y);
                    pc.prevYaw = pc.yaw;
                    pc.bodyMesh = MeshID::PoliceCarBody;
                    pc.bodyColor = {0.92f, 0.94f, 0.98f};
                    pc.health = 160.0f;
                    pc.isPolice = true;
                    pc.sirenOn = true;
                    pc.occupiedByAI = true;
                    m_vehicles.push_back(pc);
                }
            }
        }

        // Spawn armed cops on foot at 2+ stars
        if (activeFootCops < desiredFootCops && m_city && !playerOnWater && m_peds.size() < 120) {
            for (int tries = 0; tries < 20; ++tries) {
                float ang = randRange(0.0f, TWO_PI);
                float dist = randRange(42.0f, 82.0f);
                Vec2 sxz{m_playerPos.x + std::cos(ang) * dist, m_playerPos.z + std::sin(ang) * dist};
                if (!m_city->isWater(sxz.x, sxz.y)) {
                    m_city->resolveCircleCollision(sxz, 0.6f, CityWorld::GROUND_LEVEL, 1.8f);
                    Pedestrian cop{};
                    cop.id = g_aux.nextEntityId++;
                    cop.pos = {sxz.x, std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(sxz.x, sxz.y)), sxz.y};
                    cop.prevPos = cop.pos;
                    cop.yaw = yawFromDirXZ(m_playerPos.x - sxz.x, m_playerPos.z - sxz.y);
                    cop.health = 100.0f + static_cast<float>(m_wantedLevel) * 10.0f;
                    cop.shirtColor = {0.09f, 0.16f, 0.36f};
                    cop.isCop = true;
                    cop.alive = true;
                    m_peds.push_back(cop);
                    break;
                }
            }
        }

        // Spawn Harbor Police Patrol Boat if player escapes onto water
        if (playerOnWater && activePatrolBoats < desiredPatrolBoats && m_city && m_vehicles.size() < 92) {
            for (int tries = 0; tries < 24; ++tries) {
                float ang = randRange(0.0f, TWO_PI);
                float dist = randRange(85.0f, 155.0f);
                float x = m_playerPos.x + std::cos(ang) * dist;
                float z = m_playerPos.z + std::sin(ang) * dist;
                if (m_city->isWater(x, z) && m_city->getWaterDepth(x, z) > 2.0f) {
                    Vehicle pb{};
                    pb.id = g_aux.nextEntityId++;
                    pb.pos = {x, sampleOceanWaveHeight(x, z, m_simTime) + 0.15f, z};
                    pb.prevPos = pb.pos;
                    pb.yaw = yawFromDirXZ(m_playerPos.x - x, m_playerPos.z - z);
                    pb.prevYaw = pb.yaw;
                    pb.isBoat = true;
                    pb.isPolice = true;
                    pb.sirenOn = true;
                    pb.occupiedByAI = true;
                    pb.bodyMesh = MeshID::PatrolBoatHull;
                    pb.bodyColor = {0.90f, 0.93f, 0.98f};
                    pb.health = 220.0f;
                    m_vehicles.push_back(pb);
                    break;
                }
            }
        }
    }

    // 4. Line-of-Sight Evasion Timer (~18 seconds out of sight clears Wanted Stars!)
    if (anyPoliceHasLOS) {
        m_timeSinceSeenByPolice = 0.0f;
        m_hud.evadingPolice = false;
    } else {
        m_timeSinceSeenByPolice += dt;
        m_hud.evadingPolice = (m_timeSinceSeenByPolice > 2.5f);
        if (m_timeSinceSeenByPolice >= kEvadeDuration) {
            const int clearedStars = m_wantedLevel;
            m_wantedLevel = 0;
            m_wantedHeat = 0.0f;
            m_timeSinceSeenByPolice = 0.0f;
            m_hud.evadingPolice = false;
            m_hud.score += clearedStars * 250;
            for (auto& v : m_vehicles) {
                if (v.isPolice) v.sirenOn = false;
            }
            m_hud.statusBanner = "POLICE EVADED!  +" + std::to_string(clearedStars * 250) + " SCORE";
            m_bannerTimer = 3.8f;
        }
    }
}

// ============================================================================
// GameWorld::updateWeaponsAndProjectiles
// ============================================================================
void GameWorld::updateWeaponsAndProjectiles(float dt, const InputState& input) {
    if (m_fireTimer > 0.0f) m_fireTimer = std::max(0.0f, m_fireTimer - dt);
    if (m_muzzleFlashTimer > 0.0f) m_muzzleFlashTimer = std::max(0.0f, m_muzzleFlashTimer - dt);
    m_recoilPitch = lerpf(m_recoilPitch, 0.0f, clampf(dt * 11.0f, 0.0f, 1.0f));

    // Weapon switching ('1', '2', '3' or mouse wheel)
    auto selectWeapon = [&](WeaponType wt) {
        if (m_weapon != wt) {
            m_weapon = wt;
            m_reloadTimer = 0.0f;
            m_fireTimer = 0.15f;
            m_hud.statusBanner = std::string("Equipped: ") + kWeapons[static_cast<int>(wt)].name;
            m_bannerTimer = 1.6f;
        }
    };
    if (input.wasPressed('1')) selectWeapon(WeaponType::Pistol);
    if (input.wasPressed('2')) selectWeapon(WeaponType::AssaultRifle);
    if (input.wasPressed('3')) selectWeapon(WeaponType::Shotgun);
    if (std::abs(input.mouseWheel()) > 0.1f) {
        int idx = static_cast<int>(m_weapon);
        idx = (idx + (input.mouseWheel() > 0.0f ? 2 : 1)) % 3;
        selectWeapon(static_cast<WeaponType>(idx));
    }

    const int wIdx = static_cast<int>(m_weapon);
    const WeaponSpec& spec = kWeapons[wIdx];

    // Reload logic
    if (m_reloadTimer > 0.0f) {
        m_reloadTimer -= dt;
        if (m_reloadTimer <= 0.0f) {
            m_reloadTimer = 0.0f;
            int needed = spec.magSize - m_magAmmo[wIdx];
            int take = std::min(needed, m_reserveAmmo[wIdx]);
            m_magAmmo[wIdx] += take;
            m_reserveAmmo[wIdx] -= take;
        }
    } else if (input.wasPressed('R') && m_magAmmo[wIdx] < spec.magSize && m_reserveAmmo[wIdx] > 0) {
        m_reloadTimer = spec.reloadTime;
    }

    // Firing (full gunplay on foot + drive-by pistol/carbine when in vehicle!)
    const bool aiming = (m_activeVehicleIdx < 0) && !g_aux.playerSwimming && input.mouseDown(1);
    m_hud.aiming = aiming;

    const bool triggerDown = input.mouseDown(0);
    const bool triggerPressed = input.mousePressed(0) || (triggerDown && !g_aux.prevMouse0);
    g_aux.prevMouse0 = triggerDown;

    const bool wantsFire = spec.fullAuto ? triggerDown : triggerPressed;
    if (wantsFire && !g_aux.playerSwimming && m_reloadTimer <= 0.0f && m_fireTimer <= 0.0f) {
        if (m_magAmmo[wIdx] <= 0) {
            if (m_reserveAmmo[wIdx] > 0) {
                m_reloadTimer = spec.reloadTime;
            }
        } else {
            // Compute exact crosshair aim target via camera raycast
            Vec3 aimOrigin = m_camera.position + m_camera.forward * (m_camera.firstPerson ? 0.35f : 1.8f);
            float aimDist = spec.range;
            if (m_city) {
                float bd = 0.0f;
                Vec3 bn{};
                if (m_city->raycastBuildings(aimOrigin, m_camera.forward, aimDist, bd, bn)) {
                    aimDist = bd;
                }
            }
            for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
                if (i == m_activeVehicleIdx) continue;
                float t = 0.0f;
                if (rayCylinderHit(aimOrigin, m_camera.forward, m_vehicles[static_cast<size_t>(i)].pos, 2.2f, 1.8f, aimDist, t)) {
                    aimDist = t;
                }
            }
            for (const auto& p : m_peds) {
                if (!p.alive) continue;
                float t = 0.0f;
                if (rayCylinderHit(aimOrigin, m_camera.forward, p.pos, 0.52f, 1.82f, aimDist, t)) {
                    aimDist = t;
                }
            }
            Vec3 aimPoint = aimOrigin + m_camera.forward * aimDist;

            // Compute muzzle world position
            if (m_activeVehicleIdx >= 0) {
                m_muzzleWorldPos = m_playerPos + Vec3{0.0f, 0.65f, 0.0f} + m_camera.forward * 0.9f;
            } else if (m_camera.firstPerson) {
                m_muzzleWorldPos = m_camera.position + m_camera.forward * 0.65f + m_camera.right * 0.16f - m_camera.up * 0.14f;
            } else {
                Vec3 pFwd = forwardFromYaw(m_playerYaw);
                Vec3 pRight = rightFromYaw(m_playerYaw);
                m_muzzleWorldPos = m_playerPos + Vec3{0.0f, 1.34f, 0.0f} + pRight * 0.28f + pFwd * 0.72f;
            }

            Vec3 shotDir = aimPoint - m_muzzleWorldPos;
            if (dot(shotDir, m_camera.forward) < 1.5f) {
                shotDir = m_camera.forward;
            } else {
                shotDir = normalize(shotDir);
            }

            // Fire!
            fireWeapon(true, m_muzzleWorldPos, shotDir, m_weapon);
            --m_magAmmo[wIdx];
            m_fireTimer = spec.fireInterval;
            m_recoilPitch = std::min(0.22f, m_recoilPitch + spec.recoilKick * (aiming ? 0.68f : 1.0f));
            m_muzzleFlashTimer = 0.068f;

            // Auto-reload when last round is fired
            if (m_magAmmo[wIdx] == 0 && m_reserveAmmo[wIdx] > 0) {
                m_reloadTimer = spec.reloadTime;
            }

            // Alert public & add minor wanted heat for discharging firearm in public
            g_aux.lastThreatPos = m_playerPos;
            g_aux.threatTimer = 4.5f;
            addWantedHeat(0.11f, "DISCHARGING FIREARM");
        }
    }

    // ---- Step Active Projectiles (Swept-Segment Hit Detection + Visible Tracers) ----
    for (size_t i = 0; i < m_projectiles.size(); ) {
        Projectile& proj = m_projectiles[i];
        proj.prevPos = proj.pos;
        proj.life -= dt;
        if (proj.life <= 0.0f) {
            m_projectiles[i] = m_projectiles.back();
            m_projectiles.pop_back();
            continue;
        }

        Vec3 step = proj.vel * dt;
        float stepLen = step.length();
        Vec3 stepDir = stepLen > 1e-5f ? (step / stepLen) : Vec3{0.0f, 0.0f, 1.0f};

        float bestT = stepLen;
        int hitKind = 0; // 0=none, 1=building/ground, 2=vehicle, 3=ped, 4=player
        int hitIdx = -1;
        Vec3 hitNormal = -stepDir;

        // 1. Buildings
        if (m_city) {
            float bt = 0.0f;
            Vec3 bn{};
            if (m_city->raycastBuildings(proj.prevPos, stepDir, bestT, bt, bn)) {
                bestT = bt;
                hitKind = 1;
                hitNormal = bn;
            }
        }

        // 2. Ground / Water surface
        float endY = proj.prevPos.y + step.y;
        float groundH = m_city ? m_city->getGroundHeight(proj.prevPos.x + step.x, proj.prevPos.z + step.z) : CityWorld::GROUND_LEVEL;
        float surfH = (m_city && m_city->isWater(proj.prevPos.x + step.x, proj.prevPos.z + step.z))
            ? sampleOceanWaveHeight(proj.prevPos.x + step.x, proj.prevPos.z + step.z, m_simTime)
            : groundH;
        if (endY <= surfH && proj.prevPos.y > surfH) {
            float frac = clampf((proj.prevPos.y - surfH) / std::max(0.001f, proj.prevPos.y - endY), 0.0f, 1.0f);
            if (frac * stepLen < bestT) {
                bestT = frac * stepLen;
                hitKind = 1;
                hitNormal = {0.0f, 1.0f, 0.0f};
            }
        }

        // 3. Vehicles
        for (int vi = 0; vi < static_cast<int>(m_vehicles.size()); ++vi) {
            if (proj.fromPlayer && vi == m_activeVehicleIdx) continue;
            const Vehicle& v = m_vehicles[static_cast<size_t>(vi)];
            float vt = 0.0f;
            float rad = v.isBoat ? 2.4f : 2.15f;
            if (rayCylinderHit(proj.prevPos, stepDir, v.pos, rad, 1.85f, bestT, vt)) {
                bestT = vt;
                hitKind = 2;
                hitIdx = vi;
                hitNormal = normalize((proj.prevPos + stepDir * vt) - (v.pos + Vec3{0.0f, 0.9f, 0.0f}));
            }
        }

        // 4. Pedestrians / Cops
        for (int pi = 0; pi < static_cast<int>(m_peds.size()); ++pi) {
            const Pedestrian& ped = m_peds[static_cast<size_t>(pi)];
            if (!ped.alive) continue;
            if (!proj.fromPlayer && ped.isCop) continue; // Cops don't friendly-fire each other
            float pt = 0.0f;
            if (rayCylinderHit(proj.prevPos, stepDir, ped.pos, 0.54f, 1.85f, bestT, pt)) {
                bestT = pt;
                hitKind = 3;
                hitIdx = pi;
                hitNormal = -stepDir;
            }
        }

        // 5. Player (enemy bullets)
        if (!proj.fromPlayer) {
            float pt = 0.0f;
            if (rayCylinderHit(proj.prevPos, stepDir, m_playerPos, 0.55f, 1.82f, bestT, pt)) {
                bestT = pt;
                hitKind = 4;
                hitNormal = -stepDir;
            }
        }

        if (hitKind != 0) {
            Vec3 hitPos = proj.prevPos + stepDir * bestT;
            if (hitKind == 1) {
                // Building / ground / water splash impact
                bool waterHit = m_city && m_city->isWater(hitPos.x, hitPos.z) && hitPos.y < 1.2f;
                for (int s = 0; s < 5; ++s) {
                    spawnParticle(
                        hitPos + hitNormal * 0.08f,
                        hitNormal * randRange(1.5f, 4.5f) + Vec3{randRange(-2.0f, 2.0f), randRange(0.8f, 3.0f), randRange(-2.0f, 2.0f)},
                        waterHit ? Vec4{0.85f, 0.94f, 1.0f, 0.75f} : Vec4{4.5f, 3.2f, 1.2f, 1.0f},
                        waterHit ? randRange(0.28f, 0.55f) : randRange(0.08f, 0.18f),
                        waterHit ? 0.45f : 0.22f,
                        waterHit ? 0.0f : 1.0f
                    );
                }
                if (proj.fromPlayer && m_audio) {
                    m_audio->playImpact(0.65f);
                }
            } else if (hitKind == 2 && hitIdx >= 0) {
                Vehicle& v = m_vehicles[static_cast<size_t>(hitIdx)];
                v.health -= proj.damage;
                for (int s = 0; s < 6; ++s) {
                    spawnParticle(
                        hitPos,
                        hitNormal * randRange(2.0f, 6.0f) + Vec3{randRange(-2.5f, 2.5f), randRange(1.0f, 4.0f), randRange(-2.5f, 2.5f)},
                        {5.5f, 3.4f, 0.9f, 1.0f},
                        randRange(0.09f, 0.20f),
                        0.28f,
                        1.0f
                    );
                }
                if (proj.fromPlayer) {
                    m_hud.hitMarkerTimer = 0.16f;
                    if (m_audio) m_audio->playImpact(0.95f);
                    if (v.isPolice) addWantedHeat(0.32f, "ATTACKED POLICE VEHICLE");
                    else addWantedHeat(0.16f, "PROPERTY DESTRUCTION");
                }
                if (v.health <= 0.0f && !v.wrecked) {
                    v.wrecked = true;
                    v.occupiedByAI = false;
                    v.sirenOn = false;
                    if (proj.fromPlayer) {
                        m_hud.score += v.isPolice ? 150 : 75;
                        addWantedHeat(v.isPolice ? 0.95f : 0.55f, "VEHICLE DESTROYED");
                    }
                    spawnExplosion(v.pos + Vec3{0.0f, 0.95f, 0.0f});
                }
            } else if (hitKind == 3 && hitIdx >= 0) {
                Pedestrian& ped = m_peds[static_cast<size_t>(hitIdx)];
                ped.health -= proj.damage;
                ped.panicked = true;
                for (int s = 0; s < 4; ++s) {
                    spawnParticle(
                        hitPos,
                        {randRange(-2.0f, 2.0f), randRange(0.8f, 2.5f), randRange(-2.0f, 2.0f)},
                        {1.4f, 0.12f, 0.12f, 0.9f},
                        randRange(0.10f, 0.20f),
                        0.28f,
                        0.0f
                    );
                }
                if (proj.fromPlayer) {
                    m_hud.hitMarkerTimer = 0.18f;
                    if (m_audio) m_audio->playImpact(0.75f);
                    if (ped.health <= 0.0f) {
                        ped.alive = false;
                        m_hud.score += ped.isCop ? 120 : 30;
                        addWantedHeat(ped.isCop ? 0.90f : 0.48f, ped.isCop ? "OFFICER NEUTRALIZED" : "ASSAULT");
                    } else {
                        addWantedHeat(ped.isCop ? 0.45f : 0.24f, ped.isCop ? "SHOT AT POLICE" : "ASSAULT");
                    }
                }
            } else if (hitKind == 4) {
                // Player took bullet damage (armor absorbs 70% first)
                float dmg = proj.damage * 0.45f;
                if (m_hud.armor > 0.0f) {
                    float absorb = std::min(m_hud.armor, dmg * 0.72f);
                    m_hud.armor -= absorb;
                    dmg -= absorb;
                }
                m_hud.health = std::max(0.0f, m_hud.health - dmg);
                m_hud.damageFlashTimer = 0.26f;
                if (m_audio) m_audio->playImpact(0.9f);
            }

            m_projectiles[i] = m_projectiles.back();
            m_projectiles.pop_back();
            continue;
        }

        // Advance projectile and emit glowing tracer particle
        proj.pos += step;
        spawnParticle(
            proj.pos,
            proj.vel * 0.02f,
            proj.fromPlayer ? Vec4{6.5f, 4.6f, 1.4f, 0.95f} : Vec4{6.0f, 1.4f, 0.6f, 0.95f},
            0.14f,
            0.055f,
            1.0f
        );
        ++i;
    }
}

// ============================================================================
// GameWorld::fireWeapon
// ============================================================================
void GameWorld::fireWeapon(bool fromPlayer, const Vec3& origin, const Vec3& dir, WeaponType type) {
    const int wIdx = clampf(static_cast<float>(type), 0.0f, 2.0f) == 0.0f ? 0 : (type == WeaponType::Shotgun ? 2 : 1);
    const WeaponSpec& spec = kWeapons[wIdx];

    if (m_audio) {
        if (fromPlayer || distance(origin, m_playerPos) < 95.0f) {
            m_audio->playGunshot(wIdx);
        }
    }

    // Bright muzzle flash particles
    for (int f = 0; f < (wIdx == 2 ? 6 : 3); ++f) {
        spawnParticle(
            origin + dir * randRange(0.05f, 0.30f),
            dir * randRange(3.0f, 9.0f) + Vec3{randRange(-1.2f, 1.2f), randRange(-0.8f, 1.4f), randRange(-1.2f, 1.2f)},
            {8.0f, 5.2f, 1.4f, 1.0f},
            randRange(0.20f, wIdx == 2 ? 0.52f : 0.34f),
            0.065f,
            1.0f
        );
    }

    // Orthonormal basis for pellet spread
    Vec3 upRef = (std::abs(dir.y) < 0.95f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    Vec3 rightB = normalize(cross(dir, upRef));
    Vec3 upB = cross(rightB, dir);

    const float baseSpread = fromPlayer
        ? (m_hud.aiming ? spec.adsSpread : spec.hipSpread)
        : (0.055f - 0.006f * static_cast<float>(m_wantedLevel)); // Fair enemy accuracy

    const float projSpeed = (wIdx == 2) ? 210.0f : 290.0f;

    for (int p = 0; p < spec.pellets; ++p) {
        float sx = randRange(-baseSpread, baseSpread);
        float sy = randRange(-baseSpread, baseSpread);
        Vec3 shotDir = normalize(dir + rightB * sx + upB * sy);

        Projectile pr{};
        pr.pos = origin;
        pr.prevPos = origin;
        pr.vel = shotDir * projSpeed;
        pr.life = spec.range / projSpeed;
        pr.damage = spec.damage;
        pr.fromPlayer = fromPlayer;
        m_projectiles.push_back(pr);
    }
}

// ============================================================================
// GameWorld::tryEnterOrExitVehicle
// ============================================================================
void GameWorld::tryEnterOrExitVehicle() {
    if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        v.playerControlled = false;
        m_activeVehicleIdx = -1;

        if (v.isBoat) {
            // Check if near a dock to step cleanly onto dry pier
            bool steppedOnDock = false;
            if (m_city) {
                for (const auto& ds : m_city->dockSpawns()) {
                    if (distanceXZ(ds.dockStandingPos, v.pos) < 9.0f) {
                        m_playerPos = ds.dockStandingPos;
                        g_aux.playerSwimming = false;
                        steppedOnDock = true;
                        break;
                    }
                }
            }
            if (!steppedOnDock) {
                Vec3 side = leftFromYaw(v.yaw) * 2.8f;
                m_playerPos = v.pos + side;
                m_playerPos.y = sampleOceanWaveHeight(m_playerPos.x, m_playerPos.z, m_simTime) - 0.35f;
                g_aux.playerSwimming = true;
            }
        } else {
            // Exit car on driver's left side (or right if blocked)
            Vec3 exitPos = v.pos + leftFromYaw(v.yaw) * 2.55f;
            Vec2 exz{exitPos.x, exitPos.z};
            if (m_city) {
                m_city->resolveCircleCollision(exz, 0.6f, v.pos.y, 1.8f);
                exitPos.x = exz.x;
                exitPos.z = exz.y;
                exitPos.y = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(exz.x, exz.y));
            }
            m_playerPos = exitPos;
        }
        m_playerPrevPos = m_playerPos;
        m_playerVel = v.vel * 0.25f;
        return;
    }

    // On foot -> find nearest non-wrecked vehicle or boat within kInteractRadius
    float bestDist = kInteractRadius;
    int bestIdx = -1;
    for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
        const Vehicle& v = m_vehicles[static_cast<size_t>(i)];
        if (v.wrecked) continue;
        float d = distanceXZ(v.pos, m_playerPos);
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }

    if (bestIdx >= 0) {
        Vehicle& v = m_vehicles[static_cast<size_t>(bestIdx)];
        const bool wasOccupied = v.occupiedByAI;
        v.playerControlled = true;
        v.occupiedByAI = false;
        m_activeVehicleIdx = bestIdx;
        g_aux.playerSwimming = false;
        m_reloadTimer = 0.0f;

        if (v.isPolice) {
            v.sirenOn = true;
            addWantedHeat(1.45f, "STOLE POLICE VEHICLE");
        } else if (wasOccupied) {
            addWantedHeat(0.45f, "GRAND THEFT AUTO");
        }

        if (v.isBoat) {
            m_hud.statusBanner = v.isPolice ? "HARBOR PATROL BOAT  |  [W/S] THROTTLE  [A/D] RUDDER"
                                            : "SPEEDBOAT  |  [W/S] THROTTLE  [A/D] RUDDER  [F] EXIT";
        } else {
            m_hud.statusBanner = v.isPolice ? "POLICE CRUISER  |  [SPACE] DRIFT  [SHIFT] BOOST  [F] EXIT"
                                            : "DRIVING  |  [W/A/S/D] DRIVE  [SPACE] DRIFT  [SHIFT] NITRO";
        }
        m_bannerTimer = 3.0f;
    }
}

// ============================================================================
// GameWorld::addWantedHeat
// ============================================================================
void GameWorld::addWantedHeat(float amount, const char* reason) {
    m_wantedHeat = clampf(m_wantedHeat + amount, 0.0f, 6.2f);
    m_timeSinceSeenByPolice = 0.0f;
    m_hud.evadingPolice = false;

    int newLevel = 0;
    if (m_wantedHeat >= 5.2f) newLevel = 5;
    else if (m_wantedHeat >= 3.8f) newLevel = 4;
    else if (m_wantedHeat >= 2.5f) newLevel = 3;
    else if (m_wantedHeat >= 1.35f) newLevel = 2;
    else if (m_wantedHeat >= 0.40f) newLevel = 1;

    if (newLevel > m_wantedLevel) {
        m_wantedLevel = newLevel;
        m_policeSpawnTimer = 0.5f; // Promptly dispatch response units
        m_hud.statusBanner = "WANTED LEVEL " + std::to_string(m_wantedLevel) + " STAR" +
                             (m_wantedLevel > 1 ? "S" : "") + "  -  " + (reason ? reason : "CRIME");
        m_bannerTimer = 3.5f;
    }
}

// ============================================================================
// GameWorld::spawnParticle & updateParticles & spawnExplosion
// ============================================================================
void GameWorld::spawnParticle(const Vec3& pos, const Vec3& vel, const Vec4& color, float size, float life, float type) {
    if (m_particles.size() >= kMaxParticles) {
        // Overwrite oldest particle slot cheaply
        m_particles[static_cast<size_t>(randInt(0, static_cast<int>(kMaxParticles - 1)))] =
            Particle{pos, vel, color, size, life, life, type};
        return;
    }
    m_particles.push_back(Particle{pos, vel, color, size, life, life, type});
}

void GameWorld::updateParticles(float dt) {
    for (size_t i = 0; i < m_particles.size(); ) {
        Particle& p = m_particles[i];
        p.life -= dt;
        if (p.life <= 0.0f) {
            m_particles[i] = m_particles.back();
            m_particles.pop_back();
            continue;
        }
        p.pos += p.vel * dt;
        if (p.type < 0.5f) {
            // Smoke / water spray expands & drags slightly
            p.vel *= std::max(0.0f, 1.0f - 1.4f * dt);
            p.size += dt * 0.45f;
        } else if (p.type < 1.5f) {
            // Sparks experience gravity
            p.vel.y -= 11.5f * dt;
        }
        ++i;
    }
}

void GameWorld::spawnExplosion(const Vec3& pos) {
    if (m_audio) {
        m_audio->playExplosion();
    }

    // Dynamic fiery point light flash
    if (g_aux.explosionLights.size() < 4) {
        g_aux.explosionLights.push_back({pos + Vec3{0.0f, 1.8f, 0.0f}, 0.72f, 0.72f});
    }

    // Trigger traffic & pedestrian panic
    g_aux.lastThreatPos = pos;
    g_aux.threatTimer = 7.0f;

    // Fireball core particles
    for (int i = 0; i < 28; ++i) {
        Vec3 v{randRange(-8.0f, 8.0f), randRange(2.5f, 11.5f), randRange(-8.0f, 8.0f)};
        spawnParticle(
            pos + Vec3{randRange(-1.0f, 1.0f), randRange(0.0f, 1.2f), randRange(-1.0f, 1.0f)},
            v,
            {10.0f, randRange(3.2f, 6.2f), 0.7f, 1.0f},
            randRange(0.9f, 2.2f),
            randRange(0.35f, 0.75f),
            1.0f
        );
    }
    // Hot flying sparks
    for (int i = 0; i < 26; ++i) {
        Vec3 v{randRange(-16.0f, 16.0f), randRange(5.0f, 18.0f), randRange(-16.0f, 16.0f)};
        spawnParticle(
            pos + Vec3{0.0f, 0.6f, 0.0f},
            v,
            {9.0f, 5.5f, 1.5f, 1.0f},
            randRange(0.14f, 0.30f),
            randRange(0.45f, 1.05f),
            1.0f
        );
    }
    // Billowing black smoke plume
    for (int i = 0; i < 22; ++i) {
        Vec3 v{randRange(-3.5f, 3.5f), randRange(2.5f, 6.5f), randRange(-3.5f, 3.5f)};
        spawnParticle(
            pos + Vec3{randRange(-1.5f, 1.5f), randRange(0.4f, 2.0f), randRange(-1.5f, 1.5f)},
            v,
            {0.14f, 0.13f, 0.13f, 0.78f},
            randRange(1.2f, 2.6f),
            randRange(1.2f, 2.4f),
            0.0f
        );
    }

    // Blast splash damage
    constexpr float kBlastRadius = 11.5f;
    for (auto& ped : m_peds) {
        if (!ped.alive) continue;
        float d = distance(ped.pos, pos);
        if (d < kBlastRadius) {
            ped.health -= (1.0f - d / kBlastRadius) * 140.0f;
            ped.panicked = true;
            if (ped.health <= 0.0f) ped.alive = false;
        }
    }
    float playerD = distance(m_playerPos, pos);
    if (playerD < kBlastRadius) {
        float dmg = (1.0f - playerD / kBlastRadius) * 55.0f;
        m_hud.health = std::max(0.0f, m_hud.health - dmg);
        m_hud.damageFlashTimer = 0.35f;
    }
}

// ============================================================================
// GameWorld::updateCamera
// ============================================================================
void GameWorld::updateCamera(float dt, const InputState& input) {
    const float sens = m_hud.aiming ? 0.0017f : 0.0024f;
    const bool allowLook = input.cursorLocked || input.mouseDown(1);
    if (allowLook) {
        if (std::abs(input.mouseDX()) > 0.01f || std::abs(input.mouseDY()) > 0.01f) {
            m_camera.yaw = wrapAngle(m_camera.yaw - input.mouseDX() * sens);
            m_camera.pitch = clampf(m_camera.pitch - input.mouseDY() * sens, -1.15f, 0.92f);
            g_aux.camManualLookCooldown = 1.6f;
        }
    }
    if (g_aux.camManualLookCooldown > 0.0f) {
        g_aux.camManualLookCooldown = std::max(0.0f, g_aux.camManualLookCooldown - dt);
    }

    // Gently auto-align camera behind vehicle/boat when moving and user isn't manually orbiting
    if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        if (g_aux.camManualLookCooldown <= 0.0f && std::abs(v.speed) > 2.5f) {
            float targetCamYaw = (v.speed >= -1.0f) ? v.yaw : wrapAngle(v.yaw + PI);
            m_camera.yaw = approachAngle(m_camera.yaw, targetCamYaw, dt * 2.4f);
            float idealPitch = v.isBoat ? -0.17f : -0.15f;
            m_camera.pitch = lerpf(m_camera.pitch, idealPitch, clampf(dt * 2.2f, 0.0f, 1.0f));
        }
    }

    const float effectivePitch = clampf(m_camera.pitch + m_recoilPitch, -1.25f, 1.15f);
    const Vec3 lookFwd = normalize(Vec3{
        std::sin(m_camera.yaw) * std::cos(effectivePitch),
        std::sin(effectivePitch),
        std::cos(m_camera.yaw) * std::cos(effectivePitch)
    });
    const Vec3 lookRight = normalize(cross(lookFwd, Vec3{0.0f, 1.0f, 0.0f}));
    const Vec3 lookUp = cross(lookRight, lookFwd);

    // Dynamic FOV (ADS tightens, fast driving/boost widens for adrenaline!)
    float targetFovDeg = 62.0f;
    if (m_hud.aiming) {
        targetFovDeg = 44.0f;
    } else if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        float spdFactor = clampf(std::abs(v.speed) / 48.0f, 0.0f, 1.0f);
        targetFovDeg = 63.0f + spdFactor * 11.5f + (g_aux.playerBoosting ? 4.5f : 0.0f);
    }
    m_camera.fovY = lerpf(m_camera.fovY, targetFovDeg * DEG2RAD, clampf(dt * 8.0f, 0.0f, 1.0f));

    if (m_camera.firstPerson) {
        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            m_camera.position = v.pos + Vec3{0.0f, v.isBoat ? 1.55f : 1.28f, 0.0f} + forwardFromYaw(v.yaw) * 0.20f;
        } else {
            m_camera.position = m_playerPos + Vec3{0.0f, 1.62f, 0.0f};
        }
    } else {
        // 3rd-person orbit camera with smooth speed pullback & building collision spring
        Vec3 pivot = m_playerPos + Vec3{0.0f, 1.62f, 0.0f};
        float desiredDist = 4.6f;
        float shoulderOffset = 0.42f;

        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            float spdFactor = clampf(std::abs(v.speed) / 45.0f, 0.0f, 1.0f);
            if (v.isBoat) {
                pivot = v.pos + Vec3{0.0f, 2.05f, 0.0f};
                desiredDist = 9.4f + spdFactor * 3.0f;
                shoulderOffset = 0.0f;
            } else {
                pivot = v.pos + Vec3{0.0f, 1.70f, 0.0f};
                desiredDist = 6.7f + spdFactor * 2.6f;
                shoulderOffset = 0.0f;
            }
        } else if (m_hud.aiming) {
            desiredDist = 2.25f;
            shoulderOffset = 0.62f;
            pivot = m_playerPos + Vec3{0.0f, 1.58f, 0.0f};
        }

        Vec3 desiredPos = pivot - lookFwd * desiredDist + lookRight * shoulderOffset;
        Vec3 rayVec = desiredPos - pivot;
        float rayLen = rayVec.length();
        float safeDist = desiredDist;

        if (m_city && rayLen > 0.1f) {
            float hitD = 0.0f;
            Vec3 hitN{};
            if (m_city->raycastBuildings(pivot, rayVec / rayLen, rayLen + 0.45f, hitD, hitN)) {
                safeDist = std::max(0.85f, hitD - 0.50f);
            }
        }

        // Pull in immediately on wall hit, ease out smoothly when clear
        if (safeDist < g_aux.camCurrentDist) {
            g_aux.camCurrentDist = lerpf(g_aux.camCurrentDist, safeDist, clampf(dt * 24.0f, 0.0f, 1.0f));
        } else {
            g_aux.camCurrentDist = lerpf(g_aux.camCurrentDist, safeDist, clampf(dt * 7.5f, 0.0f, 1.0f));
        }

        Vec3 camPos = pivot - lookFwd * g_aux.camCurrentDist + lookRight * (shoulderOffset * clampf(g_aux.camCurrentDist / desiredDist, 0.2f, 1.0f));

        // Keep camera cleanly above terrain & ocean waves
        float minCamY = sampleOceanWaveHeight(camPos.x, camPos.z, m_simTime) + 0.65f;
        if (m_city && !m_city->isWater(camPos.x, camPos.z)) {
            minCamY = std::max(minCamY, m_city->getGroundHeight(camPos.x, camPos.z) + 0.45f);
        }
        if (camPos.y < minCamY) camPos.y = minCamY;

        m_camera.position = camPos;
    }

    m_camera.forward = lookFwd;
    m_camera.right = lookRight;
    m_camera.up = lookUp;
}

// ============================================================================
// GameWorld::buildRenderOutputs
// ============================================================================
void GameWorld::buildRenderOutputs(const GraphicsSettings& gfx) {
    m_dynamicInstances.clear();
    m_dynamicLights.clear();
    m_particleVertices.clear();
    m_hud.blips.clear();

    // Compute smooth dusk/night lighting factor (0 = bright daytime, 1 = full night)
    float nightFactor = 0.0f;
    if (gfx.timeOfDay < 6.0f || gfx.timeOfDay > 19.2f) {
        nightFactor = 1.0f;
    } else if (gfx.timeOfDay < 7.5f) {
        nightFactor = 1.0f - smoothstep(6.0f, 7.5f, gfx.timeOfDay);
    } else if (gfx.timeOfDay > 17.2f) {
        nightFactor = smoothstep(17.2f, 19.2f, gfx.timeOfDay);
    }

    // ---- 1. Player & Weapon Dynamic Instances ----
    if (m_activeVehicleIdx < 0) {
        if (!m_camera.firstPerson) {
            const float bobY = g_aux.playerSwimming ? 0.0f : std::abs(std::sin(m_playerWalkPhase)) * 0.07f;
            RenderInstance pInst{};
            pInst.mesh = MeshID::CharacterBody;
            pInst.model = Mat4::trs(m_playerPos + Vec3{0.0f, bobY, 0.0f}, m_playerYaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            pInst.prevModel = Mat4::trs(m_playerPrevPos + Vec3{0.0f, bobY, 0.0f}, m_playerYaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            pInst.albedoTint = {0.16f, 0.18f, 0.22f, -1.0f}; // Sleek dark leather jacket
            pInst.pbrParams = {0.58f, 0.06f, 0.0f, static_cast<float>(MaterialType::SkinCloth)};
            pInst.castShadow = true;
            m_dynamicInstances.push_back(pInst);
        }

        // Equipped Weapon mesh
        if (!g_aux.playerSwimming) {
            Vec3 wScale{1.0f, 1.0f, 1.0f};
            if (m_weapon == WeaponType::Pistol) wScale = {0.72f, 0.72f, 0.52f};
            else if (m_weapon == WeaponType::Shotgun) wScale = {1.12f, 1.05f, 1.18f};

            Vec3 wPos{};
            Vec3 wPrevPos{};
            float wYaw = m_playerYaw;
            float wPitch = 0.0f;
            if (m_camera.firstPerson) {
                wPos = m_camera.position + m_camera.forward * 0.48f + m_camera.right * 0.18f - m_camera.up * 0.18f;
                wPrevPos = wPos;
                wYaw = m_camera.yaw;
                wPitch = -m_camera.pitch;
            } else {
                Vec3 fwd = forwardFromYaw(m_playerYaw);
                Vec3 right = rightFromYaw(m_playerYaw);
                wPos = m_playerPos + Vec3{0.0f, 1.28f, 0.0f} + right * 0.26f + fwd * 0.36f;
                wPrevPos = m_playerPrevPos + Vec3{0.0f, 1.28f, 0.0f} + right * 0.26f + fwd * 0.36f;
                wPitch = m_hud.aiming ? -m_camera.pitch * 0.6f : 0.0f;
            }
            RenderInstance wInst{};
            wInst.mesh = MeshID::WeaponRifle;
            wInst.model = Mat4::trs(wPos, wYaw, wPitch, 0.0f, wScale);
            wInst.prevModel = Mat4::trs(wPrevPos, wYaw, wPitch, 0.0f, wScale);
            wInst.albedoTint = {0.18f, 0.19f, 0.21f, -1.0f};
            wInst.pbrParams = {0.32f, 0.85f, 0.0f, static_cast<float>(MaterialType::ChromeMetal)};
            wInst.castShadow = !m_camera.firstPerson;
            m_dynamicInstances.push_back(wInst);
        }
    }

    // ---- 2. Vehicles (Bodies + 4 Spinning Wheels each) & Boats ----
    int activeTraffic = 0;
    int activePolice = 0;

    // Exact wheel well coordinates matching MeshGenerator::buildSportsCarBody & buildCarWheel (R=0.35m)
    static constexpr Vec3 kWheelOffsets[4] = {
        { 0.88f, 0.35f,  1.35f}, // Front-Left (+X, +Z)
        {-0.88f, 0.35f,  1.35f}, // Front-Right (-X, +Z)
        { 0.88f, 0.35f, -1.35f}, // Rear-Left (+X, -Z)
        {-0.88f, 0.35f, -1.35f}  // Rear-Right (-X, -Z)
    };

    for (const auto& v : m_vehicles) {
        if (!v.wrecked) {
            if (v.isPolice) ++activePolice;
            else if (v.occupiedByAI) ++activeTraffic;
        }

        const float distToCam = distanceXZ(v.pos, m_camera.position);
        if (distToCam < 480.0f) {
            RenderInstance body{};
            body.mesh = v.bodyMesh;
            body.model = Mat4::trs(v.pos, v.yaw, v.pitch, v.roll, {1.0f, 1.0f, 1.0f});
            body.prevModel = Mat4::trs(v.prevPos, v.prevYaw, v.pitch, v.roll, {1.0f, 1.0f, 1.0f});
            if (v.wrecked) {
                body.albedoTint = {0.12f, 0.11f, 0.11f, 0.92f};
                body.pbrParams = {0.92f, 0.15f, 0.0f, static_cast<float>(MaterialType::MetalPainted)};
            } else {
                body.albedoTint = {v.bodyColor.x, v.bodyColor.y, v.bodyColor.z, -1.0f};
                body.pbrParams = {
                    v.isBoat ? 0.22f : 0.16f,
                    v.isBoat ? 0.25f : 0.72f,
                    (v.playerControlled && g_aux.playerBraking) ? 0.35f : 0.0f,
                    static_cast<float>(MaterialType::CarPaint)
                };
            }
            body.castShadow = (distToCam < 220.0f);
            m_dynamicInstances.push_back(body);

            // Render 4 spinning wheels for land vehicles
            if (!v.isBoat && distToCam < 240.0f) {
                const Mat4 carRot = Mat4::rotateY(v.yaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                const Mat4 prevCarRot = Mat4::rotateY(v.prevYaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                for (int w = 0; w < 4; ++w) {
                    const bool isFront = (w < 2);
                    const float steerYaw = isFront ? -v.steerAngle : 0.0f;
                    Vec3 wWorld = v.pos + carRot.transformPoint(kWheelOffsets[w]);
                    Vec3 wPrev = v.prevPos + prevCarRot.transformPoint(kWheelOffsets[w]);

                    RenderInstance wi{};
                    wi.mesh = MeshID::CarWheel;
                    wi.model = Mat4::translate(wWorld) * Mat4::rotateY(v.yaw + steerYaw) * Mat4::rotateX(v.wheelSpin);
                    wi.prevModel = Mat4::translate(wPrev) * Mat4::rotateY(v.prevYaw + steerYaw) * Mat4::rotateX(v.wheelSpin);
                    wi.albedoTint = {0.14f, 0.14f, 0.15f, -1.0f};
                    wi.pbrParams = {0.82f, 0.18f, 0.0f, static_cast<float>(MaterialType::Asphalt)};
                    wi.castShadow = (distToCam < 110.0f);
                    m_dynamicInstances.push_back(wi);
                }
            }

            // Glowing brake light particles when player brakes
            if (v.playerControlled && !v.isBoat && g_aux.playerBraking) {
                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 right = rightFromYaw(v.yaw);
                for (float side : {-0.72f, 0.72f}) {
                    ParticleVertex pv{};
                    pv.pos = v.pos - fwd * 2.18f + right * side + Vec3{0.0f, 0.72f, 0.0f};
                    pv.size = 0.42f;
                    pv.color = {7.5f, 0.35f, 0.15f, 0.95f};
                    pv.type = 2.0f;
                    m_particleVertices.push_back(pv);
                }
            }

            // Police flashing roofbar siren glow particles (aligned to lightbar pods on Cruiser & PatrolBoat)
            if (v.isPolice && v.sirenOn && !v.wrecked && distToCam < 280.0f) {
                const bool redPhase = (std::sin(v.sirenPhase) >= 0.0f);
                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 right = rightFromYaw(v.yaw);
                const float barH = v.isBoat ? 2.52f : 1.62f;
                const float barZ = v.isBoat ? 1.02f : -0.02f;
                ParticleVertex pv{};
                pv.pos = v.pos + fwd * barZ + Vec3{0.0f, barH, 0.0f} + right * (redPhase ? 0.38f : -0.38f);
                pv.size = v.isBoat ? 0.95f : 0.78f;
                pv.color = redPhase ? Vec4{9.5f, 0.35f, 0.25f, 1.0f} : Vec4{0.35f, 1.8f, 10.5f, 1.0f};
                pv.type = 2.0f;
                m_particleVertices.push_back(pv);
            }
        }

        // Minimap blips within 260m
        if (!v.wrecked && !v.playerControlled && distanceXZ(v.pos, m_playerPos) < 260.0f) {
            uint32_t kind = 0;
            if (v.isBoat) kind = v.isPolice ? 3u : 2u;
            else kind = v.isPolice ? 1u : 0u;
            m_hud.blips.push_back({v.pos.x, v.pos.z, kind});
        }
    }

    // ---- 3. Pedestrians & Armed Cops ----
    int activePeds = 0;
    for (const auto& p : m_peds) {
        if (!p.alive) continue;
        if (p.isCop) ++activePolice;
        else ++activePeds;

        const float distToCam = distanceXZ(p.pos, m_camera.position);
        if (distToCam < 220.0f) {
            const float bobY = std::abs(std::sin(p.walkPhase)) * 0.065f;
            RenderInstance inst{};
            inst.mesh = MeshID::CharacterBody;
            inst.model = Mat4::trs(p.pos + Vec3{0.0f, bobY, 0.0f}, p.yaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            inst.prevModel = Mat4::trs(p.prevPos + Vec3{0.0f, bobY, 0.0f}, p.yaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            inst.albedoTint = {p.shirtColor.x, p.shirtColor.y, p.shirtColor.z, -1.0f};
            inst.pbrParams = {0.72f, 0.02f, 0.0f, static_cast<float>(MaterialType::SkinCloth)};
            inst.castShadow = (distToCam < 120.0f);
            m_dynamicInstances.push_back(inst);

            if (p.isCop && distToCam < 140.0f) {
                Vec3 fwd = forwardFromYaw(p.yaw);
                Vec3 right = rightFromYaw(p.yaw);
                RenderInstance gun{};
                gun.mesh = MeshID::WeaponRifle;
                gun.model = Mat4::trs(p.pos + Vec3{0.0f, 1.25f + bobY, 0.0f} + right * 0.24f + fwd * 0.34f, p.yaw, 0.0f, 0.0f, {0.85f, 0.85f, 0.85f});
                gun.prevModel = gun.model;
                gun.albedoTint = {0.16f, 0.17f, 0.19f, -1.0f};
                gun.pbrParams = {0.35f, 0.85f, 0.0f, static_cast<float>(MaterialType::ChromeMetal)};
                gun.castShadow = false;
                m_dynamicInstances.push_back(gun);
            }
        }

        if (distanceXZ(p.pos, m_playerPos) < 160.0f) {
            m_hud.blips.push_back({p.pos.x, p.pos.z, p.isCop ? 1u : 4u});
        }
    }

    // ---- 4. Dynamic Lights (Strict Budget <= MAX_DYNAMIC_LIGHTS = 64) ----
    auto pushLight = [&](const DynamicLight& dl) {
        if (m_dynamicLights.size() < MAX_DYNAMIC_LIGHTS) {
            m_dynamicLights.push_back(dl);
        }
    };

    // Priority 1: Muzzle flash dynamic light
    if (m_muzzleFlashTimer > 0.0f) {
        float fade = m_muzzleFlashTimer / 0.068f;
        pushLight({
            {m_muzzleWorldPos.x, m_muzzleWorldPos.y, m_muzzleWorldPos.z, 18.0f},
            {1.0f, 0.72f, 0.32f, 22.0f * fade},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }

    // Priority 2: Active explosion flash lights
    for (const auto& ex : g_aux.explosionLights) {
        float fade = clampf(ex.timer / std::max(0.01f, ex.maxTimer), 0.0f, 1.0f);
        pushLight({
            {ex.pos.x, ex.pos.y, ex.pos.z, 48.0f},
            {1.0f, 0.45f, 0.10f, 65.0f * fade * fade},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }

    // Priority 3: Flashing Police Sirens (nearest first)
    struct DistIdx { float dSq; size_t idx; };
    std::vector<DistIdx> candidates;
    candidates.reserve(64);
    for (size_t i = 0; i < m_vehicles.size(); ++i) {
        const auto& v = m_vehicles[i];
        if (v.isPolice && v.sirenOn && !v.wrecked) {
            float dSq = (v.pos - m_camera.position).lengthSq();
            if (dSq < 220.0f * 220.0f) {
                candidates.push_back({dSq, i});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const DistIdx& a, const DistIdx& b) { return a.dSq < b.dSq; });
    for (size_t k = 0; k < candidates.size() && k < 12; ++k) {
        const Vehicle& v = m_vehicles[candidates[k].idx];
        const bool redPhase = (std::sin(v.sirenPhase) >= 0.0f);
        const Vec3 fwd = forwardFromYaw(v.yaw);
        const float barH = v.isBoat ? 2.75f : 1.95f;
        const float barZ = v.isBoat ? 1.02f : 0.0f;
        const Vec3 lp = v.pos + fwd * barZ + Vec3{0.0f, barH, 0.0f};
        pushLight({
            {lp.x, lp.y, lp.z, 26.0f},
            redPhase ? Vec4{1.0f, 0.08f, 0.06f, 15.0f} : Vec4{0.10f, 0.38f, 1.0f, 16.0f},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }

    // Priority 4: Vehicle Headlights (player car always at dusk/night, plus nearest traffic cars at night)
    if (nightFactor > 0.05f) {
        auto addHeadlights = [&](const Vehicle& v, float intensityScale) {
            Vec3 fwd = forwardFromYaw(v.yaw);
            Vec3 right = rightFromYaw(v.yaw);
            Vec3 spotDir = normalize(fwd + Vec3{0.0f, -0.14f, 0.0f});
            for (float side : {-0.68f, 0.68f}) {
                Vec3 hp = v.pos + fwd * 2.15f + right * side + Vec3{0.0f, 0.72f, 0.0f};
                pushLight({
                    {hp.x, hp.y, hp.z, 48.0f},
                    {1.0f, 0.94f, 0.80f, 24.0f * nightFactor * intensityScale},
                    {spotDir.x, spotDir.y, spotDir.z, 0.80f}
                });
            }
        };

        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& pv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            if (!pv.wrecked) {
                addHeadlights(pv, 1.15f);
            }
        }

        candidates.clear();
        for (size_t i = 0; i < m_vehicles.size(); ++i) {
            const auto& v = m_vehicles[i];
            if (static_cast<int>(i) == m_activeVehicleIdx || v.wrecked || v.isBoat || !v.occupiedByAI) continue;
            float dSq = (v.pos - m_camera.position).lengthSq();
            if (dSq < 120.0f * 120.0f) {
                candidates.push_back({dSq, i});
            }
        }
        std::sort(candidates.begin(), candidates.end(), [](const DistIdx& a, const DistIdx& b) { return a.dSq < b.dSq; });
        for (size_t k = 0; k < candidates.size() && k < 6 && m_dynamicLights.size() + 2 <= MAX_DYNAMIC_LIGHTS; ++k) {
            addHeadlights(m_vehicles[candidates[k].idx], 0.78f);
        }

        // Priority 5: Nearest City Streetlamps filling remaining dynamic light slots
        if (m_city && !m_city->streetLamps().empty() && m_dynamicLights.size() < MAX_DYNAMIC_LIGHTS) {
            const auto& lamps = m_city->streetLamps();
            candidates.clear();
            candidates.reserve(lamps.size());
            for (size_t i = 0; i < lamps.size(); ++i) {
                float dSq = (lamps[i].pos - m_camera.position).lengthSq();
                if (dSq < 210.0f * 210.0f) {
                    candidates.push_back({dSq, i});
                }
            }
            const size_t remaining = MAX_DYNAMIC_LIGHTS - m_dynamicLights.size();
            if (candidates.size() > remaining) {
                std::nth_element(candidates.begin(), candidates.begin() + static_cast<ptrdiff_t>(remaining), candidates.end(),
                    [](const DistIdx& a, const DistIdx& b) { return a.dSq < b.dSq; });
                candidates.resize(remaining);
            }
            for (const auto& c : candidates) {
                const StreetLampInfo& lamp = lamps[c.idx];
                const Vec3 bulbPos = lamp.pos + forwardFromYaw(lamp.yaw) * 2.30f + Vec3{0.0f, 7.25f, 0.0f};
                pushLight({
                    {bulbPos.x, bulbPos.y, bulbPos.z, 29.0f},
                    {1.0f, 0.76f, 0.44f, 13.5f * nightFactor},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
            }
        }
    }

    // ---- 5. Particle Vertices ----
    for (const auto& p : m_particles) {
        if (m_particleVertices.size() >= kMaxParticles) break;
        float lifeNorm = clampf(p.life / std::max(0.001f, p.maxLife), 0.0f, 1.0f);
        ParticleVertex pv{};
        pv.pos = p.pos;
        pv.size = p.size;
        pv.color = {p.color.x, p.color.y, p.color.z, p.color.w * lifeNorm};
        pv.type = p.type;
        pv.pad[0] = pv.pad[1] = pv.pad[2] = 0.0f;
        m_particleVertices.push_back(pv);
    }

    // ---- 6. Populate HUD State ----
    m_hud.wantedLevel = m_wantedLevel;
    m_hud.wantedHeat = m_hud.evadingPolice
        ? clampf(1.0f - (m_timeSinceSeenByPolice / kEvadeDuration), 0.0f, 1.0f)
        : clampf(m_wantedHeat / 5.5f, 0.0f, 1.0f);
    m_hud.inVehicle = (m_activeVehicleIdx >= 0);
    m_hud.inBoat = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat);
    m_hud.speedKmh = (m_activeVehicleIdx >= 0)
        ? (std::abs(m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].speed) * 3.6f)
        : (std::sqrt(m_playerVel.x * m_playerVel.x + m_playerVel.z * m_playerVel.z) * 3.6f);
    m_hud.weapon = m_weapon;
    m_hud.ammoInMag = m_magAmmo[static_cast<int>(m_weapon)];
    m_hud.ammoReserve = m_reserveAmmo[static_cast<int>(m_weapon)];
    m_hud.reloading = (m_reloadTimer > 0.0f);
    m_hud.activeTrafficCount = activeTraffic;
    m_hud.activePedCount = activePeds;
    m_hud.activePoliceCount = activePolice;
    m_hud.playerPos = m_playerPos;
    m_hud.playerYaw = m_playerYaw;
}

} // namespace gtip
