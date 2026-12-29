// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "game/game_world.h"
#include "renderer/gpu_types.h"
#include "world/glb_loader.h"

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
constexpr float kEvadeDuration = 11.0f;
constexpr float kInteractRadius = 6.5f;
constexpr float kStoreInteractRadius = 5.5f;
constexpr float kStoreAbortRadius = 7.2f;
constexpr float kStoreCooldownSeconds = 90.0f;
constexpr float kStoreAlarmSeconds = 45.0f;
constexpr float kWorldOuterLimit = 1220.0f;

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

constexpr WeaponSpec kWeapons[6] = {
    // 0: Pistol
    {"9mm Pistol", 15, 0.21f, 34.0f, 1, 0.009f, 0.0025f, 0.026f, 1.20f, 130.0f, false},
    // 1: Assault Rifle
    {"M4 Carbine", 30, 0.092f, 25.0f, 1, 0.017f, 0.0045f, 0.018f, 1.85f, 175.0f, true},
    // 2: Shotgun
    {"Combat Shotgun", 8, 0.72f, 22.0f, 7, 0.072f, 0.0440f, 0.068f, 2.25f, 65.0f, false},
    // 3: Rocket Launcher
    {"AT-4 Rocket Launcher", 1, 1.05f, 220.0f, 1, 0.005f, 0.0015f, 0.140f, 1.45f, 380.0f, false},
    // 4: Sci-Fi Pulse Laser Gun (pinpoint instant cyan-plasma beam!)
    {"Pulse Laser Gun", 50, 0.11f, 52.0f, 1, 0.002f, 0.0005f, 0.008f, 1.35f, 240.0f, true},
    // 5: Ancient Haunted Pyramid Flamethrower (roaring stream of incandescent fire!)
    {"Ancient Flamethrower", 150, 0.045f, 16.0f, 1, 0.045f, 0.024f, 0.004f, 2.00f, 24.0f, true}
};

struct VehicleProfile {
    const char* displayName;
    float maxFwdSpeed;
    float maxRevSpeed;
    float engineAccel;
    float brakeDecel;
    float lateralGrip;
    float steerRate;
    float mass;
    float collisionRadius;
    float bodyHeight;
    float maxHealth;
    float wheelRadius;
    float wheelScale;
    float headlightZ;
    float headlightY;
    float headlightHalfX;
    float taillightZ;
    float taillightY;
    float exhaustZ;
    float hoodSmokeZ;
    float hoodSmokeY;
    float exitOffset;
    float camPivotY;
    float camBaseDist;
    MeshID wheelMesh;
    int wheelCount;
    Vec3 wheelOffsets[6];
};

const VehicleProfile& getVehicleProfile(MeshID mesh) {
    static const VehicleProfile kSports = {
        "Sports Car", 58.0f, 15.0f, 27.5f, 38.0f, 11.2f, 3.35f, 1.00f, 2.10f, 1.35f, 135.0f,
        0.35f, 1.00f, 2.20f, 0.56f, 0.68f, -2.20f, 0.76f, -2.26f, 1.55f, 0.85f, 2.55f, 1.62f, 6.6f,
        MeshID::CarWheel, 4,
        {{ 0.88f, 0.35f,  1.35f}, {-0.88f, 0.35f,  1.35f},
         { 0.88f, 0.35f, -1.35f}, {-0.88f, 0.35f, -1.35f}, {}, {}}
    };
    static const VehicleProfile kSedan = {
        "Sedan", 41.0f, 13.5f, 17.5f, 33.0f, 8.8f, 3.10f, 1.18f, 2.15f, 1.50f, 115.0f,
        0.35f, 1.00f, 2.25f, 0.72f, 0.68f, -2.28f, 0.80f, -2.32f, 1.50f, 1.02f, 2.55f, 1.70f, 6.8f,
        MeshID::CarWheel, 4,
        {{ 0.88f, 0.35f,  1.38f}, {-0.88f, 0.35f,  1.38f},
         { 0.88f, 0.35f, -1.38f}, {-0.88f, 0.35f, -1.38f}, {}, {}}
    };
    static const VehicleProfile kMuscle = {
        "Muscle Car", 52.0f, 14.5f, 25.2f, 34.5f, 7.4f, 3.20f, 1.30f, 2.20f, 1.44f, 145.0f,
        0.36f, 1.04f, 2.34f, 0.68f, 0.72f, -2.32f, 0.78f, -2.38f, 1.62f, 0.96f, 2.60f, 1.68f, 6.8f,
        MeshID::CarWheel, 4,
        {{ 0.92f, 0.36f,  1.42f}, {-0.92f, 0.36f,  1.42f},
         { 0.92f, 0.36f, -1.38f}, {-0.92f, 0.36f, -1.38f}, {}, {}}
    };
    static const VehicleProfile kSUV = {
        "SUV", 42.5f, 13.0f, 16.5f, 31.5f, 9.0f, 2.85f, 1.72f, 2.32f, 1.88f, 180.0f,
        0.39f, 1.10f, 2.32f, 0.86f, 0.74f, -2.35f, 0.96f, -2.38f, 1.55f, 1.24f, 2.70f, 2.02f, 7.5f,
        MeshID::CarWheel, 4,
        {{ 0.96f, 0.39f,  1.45f}, {-0.96f, 0.39f,  1.45f},
         { 0.96f, 0.39f, -1.45f}, {-0.96f, 0.39f, -1.45f}, {}, {}}
    };
    static const VehicleProfile kPickup = {
        "Pickup Truck", 40.5f, 12.5f, 15.8f, 29.5f, 8.4f, 2.70f, 2.15f, 2.55f, 1.98f, 220.0f,
        0.46f, 1.00f, 2.62f, 0.92f, 0.78f, -2.72f, 0.94f, -2.74f, 1.78f, 1.32f, 2.80f, 2.12f, 8.0f,
        MeshID::TruckWheel, 4,
        {{ 0.98f, 0.46f,  1.68f}, {-0.98f, 0.46f,  1.68f},
         { 0.98f, 0.46f, -1.68f}, {-0.98f, 0.46f, -1.68f}, {}, {}}
    };
    static const VehicleProfile kBoxTruck = {
        "Box Truck", 31.5f, 10.0f, 10.5f, 23.5f, 7.6f, 2.15f, 4.40f, 3.25f, 3.35f, 350.0f,
        0.48f, 1.05f, 3.45f, 0.96f, 0.88f, -3.72f, 0.92f, -3.65f, 2.55f, 1.65f, 3.15f, 2.85f, 10.2f,
        MeshID::TruckWheel, 6,
        {{ 1.08f, 0.48f,  2.35f}, {-1.08f, 0.48f,  2.35f},
         { 1.08f, 0.48f, -1.45f}, {-1.08f, 0.48f, -1.45f},
         { 1.08f, 0.48f, -2.55f}, {-1.08f, 0.48f, -2.55f}}
    };
    static const VehicleProfile kPolice = {
        "Police Cruiser", 52.0f, 15.0f, 23.2f, 36.0f, 9.8f, 3.20f, 1.40f, 2.20f, 1.65f, 175.0f,
        0.35f, 1.00f, 2.30f, 0.74f, 0.70f, -2.34f, 0.82f, -2.38f, 1.55f, 1.05f, 2.60f, 1.72f, 6.9f,
        MeshID::CarWheel, 4,
        {{ 0.90f, 0.35f,  1.38f}, {-0.90f, 0.35f,  1.38f},
         { 0.90f, 0.35f, -1.38f}, {-0.90f, 0.35f, -1.38f}, {}, {}}
    };
    static const VehicleProfile kAmbulance = {
        "EMS Ambulance", 35.0f, 12.5f, 17.5f, 32.0f, 9.2f, 2.95f, 2.35f, 2.55f, 2.65f, 220.0f,
        0.44f, 1.00f, 2.75f, 0.92f, 0.80f, -2.80f, 1.05f, -2.82f, 1.85f, 1.38f, 2.85f, 2.38f, 8.2f,
        MeshID::TruckWheel, 4,
        {{ 1.05f, 0.44f,  1.75f}, {-1.05f, 0.44f,  1.75f},
         { 1.05f, 0.44f, -1.75f}, {-1.05f, 0.44f, -1.75f}, {}, {}}
    };
    static const VehicleProfile kTank = {
        "M1A2 Battle Tank", 21.5f, 9.5f, 13.5f, 26.0f, 14.0f, 1.65f, 22.0f, 3.25f, 2.75f, 1200.0f,
        0.42f, 1.00f, 3.55f, 1.44f, 1.32f, -3.45f, 1.10f, -3.45f, 0.0f, 1.65f, 3.65f, 3.15f, 11.4f,
        MeshID::TruckWheel, 0,
        {{}, {}, {}, {}, {}, {}}
    };
    static const VehicleProfile kJet = {
        "F-22 Strike Jet", 108.0f, 12.0f, 44.0f, 32.0f, 6.0f, 2.20f, 8.5f, 5.20f, 3.60f, 750.0f,
        0.34f, 1.00f, 6.20f, 1.50f, 0.0f, -6.90f, 1.55f, -7.10f, 0.0f, 1.80f, 6.80f, 3.00f, 19.5f,
        MeshID::CarWheel, 0,
        {{}, {}, {}, {}, {}, {}}
    };
    static const VehicleProfile kHeli = {
        "AH-64 Attack Chopper", 58.0f, 18.0f, 26.0f, 22.0f, 8.0f, 2.10f, 7.2f, 4.20f, 3.60f, 680.0f,
        0.34f, 1.00f, 4.20f, 1.15f, 0.0f, -5.80f, 1.85f, -5.80f, 0.0f, 2.20f, 4.40f, 3.20f, 15.2f,
        MeshID::CarWheel, 0,
        {{}, {}, {}, {}, {}, {}}
    };
    static const VehicleProfile kDragon = {
        "Fire-Breathing Dragon", 112.0f, 14.0f, 46.0f, 34.0f, 6.0f, 2.35f, 9.5f, 4.40f, 3.80f, 1400.0f,
        0.34f, 1.00f, 5.60f, 2.95f, 0.0f, -6.50f, 1.40f, -6.50f, 0.0f, 2.40f, 4.60f, 3.40f, 18.5f,
        MeshID::CarWheel, 0,
        {{}, {}, {}, {}, {}, {}}
    };

    switch (mesh) {
        case MeshID::SportsCarBody:    return kSports;
        case MeshID::MuscleCarBody:    return kMuscle;
        case MeshID::SUVBody:          return kSUV;
        case MeshID::PickupTruckBody:  return kPickup;
        case MeshID::SemiBoxTruckBody: return kBoxTruck;
        case MeshID::PoliceCarBody:    return kPolice;
        case MeshID::AmbulanceBody:    return kAmbulance;
        case MeshID::TankHull:         return kTank;
        case MeshID::FighterJet:       return kJet;
        case MeshID::HelicopterBody:   return kHeli;
        case MeshID::DragonBody:
        case MeshID::WaterDragonBody:  return kDragon;
        case MeshID::SedanBody:
        default:                       return kSedan;
    }
}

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
    float cachedRainIntensity = 0.0f;
    WeatherType cachedWeather = WeatherType::PartlyCloudy;
    std::string storeInteractPrompt;
    std::string miniGameInteractPrompt;
    std::string rideInteractPrompt;
    std::string kaijuEggPrompt;
    std::string pirateChestPrompt;
    std::string volcanoGemPrompt;
    std::string pyramidPrompt;
    std::string snowDiamondPrompt;
    float camShake = 0.0f;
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
        cachedRainIntensity = 0.0f;
        cachedWeather = WeatherType::PartlyCloudy;
        storeInteractPrompt.clear();
        miniGameInteractPrompt.clear();
        rideInteractPrompt.clear();
        kaijuEggPrompt.clear();
        pirateChestPrompt.clear();
        volcanoGemPrompt.clear();
        pyramidPrompt.clear();
        snowDiamondPrompt.clear();
        camShake = 0.0f;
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

bool raySphereHit(const Vec3& orig, const Vec3& dir, const Vec3& center, float radius, float maxDist, float& outT) {
    Vec3 oc = orig - center;
    float c = dot(oc, oc) - radius * radius;
    if (c <= 0.0f) {
        outT = 0.0f;
        return true;
    }
    float b = dot(oc, dir);
    if (b > 0.0f) return false;
    float disc = b * b - c;
    if (disc < 0.0f) return false;
    float t = -b - std::sqrt(disc);
    if (t >= 0.0f && t <= maxDist) {
        outT = t;
        return true;
    }
    return false;
}

bool rayCylinderHit(const Vec3& orig, const Vec3& dir, const Vec3& basePos, float radius, float height, float maxDist, float& outT) {
    Vec3 center = basePos + Vec3{0.0f, height * 0.5f, 0.0f};
    float sphereR = std::sqrt(radius * radius + (height * 0.5f) * (height * 0.5f));
    float tSphere = 0.0f;
    if (!raySphereHit(orig, dir, center, sphereR, maxDist, tSphere)) {
        return false;
    }

    float ox = orig.x - basePos.x;
    float oz = orig.z - basePos.z;
    const float rSq = radius * radius;
    const float minY = basePos.y - 0.15f;
    const float maxY = basePos.y + height + 0.15f;

    // Immediate hit if ray origin starts already inside the cylinder volume
    if (ox * ox + oz * oz <= rSq && orig.y >= minY && orig.y <= maxY) {
        outT = 0.0f;
        return true;
    }

    float bestT = maxDist + 1.0f;
    bool hit = false;

    float a = dir.x * dir.x + dir.z * dir.z;
    if (a >= 1e-6f) {
        float b = 2.0f * (ox * dir.x + oz * dir.z);
        float c = ox * ox + oz * oz - rSq;
        float disc = b * b - 4.0f * a * c;
        if (disc >= 0.0f) {
            float sqrtD = std::sqrt(disc);
            float t = (-b - sqrtD) / (2.0f * a);
            if (t < 0.0f) t = (-b + sqrtD) / (2.0f * a);
            if (t >= 0.0f && t <= maxDist) {
                float hitY = orig.y + dir.y * t;
                if (hitY >= minY && hitY <= maxY) {
                    bestT = t;
                    hit = true;
                }
            }
        }
    }

    // Top and bottom cap intersections (for steep aerial dives or shooting upward)
    if (std::abs(dir.y) > 1e-5f) {
        const float caps[2] = { minY, maxY };
        for (float capY : caps) {
            float tCap = (capY - orig.y) / dir.y;
            if (tCap >= 0.0f && tCap <= maxDist && tCap < bestT) {
                float hx = ox + dir.x * tCap;
                float hz = oz + dir.z * tCap;
                if (hx * hx + hz * hz <= rSq) {
                    bestT = tCap;
                    hit = true;
                }
            }
        }
    }

    if (hit) {
        outT = bestT;
        return true;
    }
    return false;
}

// ============================================================================
// Realistic Vehicle & Human Appearance Palettes
// ============================================================================
const std::array<Vec3, 6> kSportsCarColors = {{
    {0.86f, 0.09f, 0.11f}, // Metallic crimson
    {0.08f, 0.28f, 0.78f}, // Cobalt blue
    {0.94f, 0.80f, 0.10f}, // Canary yellow
    {0.07f, 0.48f, 0.28f}, // Emerald green
    {0.94f, 0.95f, 0.97f}, // Pearl white
    {0.72f, 0.75f, 0.80f}  // Liquid silver
}};

const std::array<Vec3, 6> kSedanColors = {{
    {0.18f, 0.19f, 0.22f}, // Luxury charcoal
    {0.10f, 0.16f, 0.34f}, // Deep navy
    {0.74f, 0.76f, 0.80f}, // Metallic silver
    {0.46f, 0.09f, 0.15f}, // Burgundy wine
    {0.78f, 0.68f, 0.48f}, // Champagne gold
    {0.94f, 0.74f, 0.08f}  // NYC/Urban Taxi yellow
}};

const std::array<Vec3, 4> kMuscleCarColors = {{
    {0.11f, 0.11f, 0.13f}, // Matte obsidian black
    {0.88f, 0.32f, 0.07f}, // Burnt orange
    {0.10f, 0.32f, 0.74f}, // Racing blue
    {0.09f, 0.30f, 0.18f}  // Dark racing green
}};

const std::array<Vec3, 4> kSUVColors = {{
    {0.12f, 0.13f, 0.15f}, // Gloss black
    {0.92f, 0.93f, 0.94f}, // Alpine white
    {0.14f, 0.29f, 0.20f}, // Forest green
    {0.44f, 0.32f, 0.22f}  // Metallic bronze
}};

const std::array<Vec3, 4> kPickupColors = {{
    {0.72f, 0.13f, 0.12f}, // Rugged red
    {0.14f, 0.34f, 0.58f}, // Metallic blue
    {0.90f, 0.91f, 0.92f}, // Utility white
    {0.30f, 0.35f, 0.22f}  // Olive drab
}};

const std::array<Vec3, 4> kBoxTruckColors = {{
    {0.92f, 0.93f, 0.95f}, // Delivery white
    {0.16f, 0.38f, 0.72f}, // Commercial logistics blue
    {0.78f, 0.16f, 0.14f}, // Freight red
    {0.88f, 0.44f, 0.10f}  // Cargo orange
}};

const std::array<Vec3, 5> kBoatPalette = {{
    {0.92f, 0.94f, 0.96f}, // Marine white
    {0.85f, 0.16f, 0.14f}, // Racing red
    {0.10f, 0.50f, 0.76f}, // Riviera teal
    {0.94f, 0.74f, 0.14f}, // Sunburst yellow
    {0.16f, 0.24f, 0.48f}  // Navy hull
}};

// 6 realistic human skin tones
const std::array<Vec3, 6> kSkinPalette = {{
    {0.93f, 0.78f, 0.67f}, // Fair peach
    {0.87f, 0.70f, 0.57f}, // Light warm
    {0.79f, 0.60f, 0.46f}, // Medium olive / tan
    {0.67f, 0.47f, 0.33f}, // Golden brown
    {0.50f, 0.33f, 0.22f}, // Deep brown
    {0.34f, 0.21f, 0.14f}  // Rich dark brown
}};

// 18 realistic urban wardrobe shirt & jacket colors
const std::array<Vec3, 18> kWardrobePalette = {{
    {0.72f, 0.18f, 0.18f}, // Crimson red
    {0.15f, 0.26f, 0.48f}, // Classic navy
    {0.18f, 0.42f, 0.26f}, // Forest green
    {0.20f, 0.21f, 0.24f}, // Charcoal black
    {0.86f, 0.86f, 0.88f}, // Crisp white
    {0.80f, 0.62f, 0.20f}, // Mustard ochre
    {0.48f, 0.14f, 0.22f}, // Burgundy wine
    {0.34f, 0.48f, 0.64f}, // Slate blue
    {0.36f, 0.40f, 0.24f}, // Olive drab
    {0.78f, 0.40f, 0.18f}, // Terracotta rust
    {0.78f, 0.72f, 0.60f}, // Warm sand beige
    {0.16f, 0.48f, 0.54f}, // Coastal teal
    {0.44f, 0.24f, 0.44f}, // Deep plum
    {0.24f, 0.38f, 0.56f}, // Chambray denim
    {0.36f, 0.24f, 0.17f}, // Espresso leather brown
    {0.80f, 0.44f, 0.42f}, // Muted coral
    {0.44f, 0.54f, 0.44f}, // Sage green
    {0.54f, 0.56f, 0.59f}  // Heather gray
}};

// 8 realistic pants colors (denim, black, khaki, charcoal, navy, olive, etc.)
const std::array<Vec3, 8> kPantsPalette = {{
    {0.16f, 0.26f, 0.44f}, // Classic blue denim
    {0.11f, 0.16f, 0.28f}, // Dark indigo denim
    {0.12f, 0.12f, 0.14f}, // Jet black
    {0.66f, 0.58f, 0.44f}, // Warm khaki chino
    {0.24f, 0.25f, 0.28f}, // Charcoal slack
    {0.12f, 0.18f, 0.32f}, // Navy twill
    {0.28f, 0.32f, 0.22f}, // Olive cargo
    {0.52f, 0.49f, 0.44f}  // Stone gray
}};

// 6 realistic natural hair colors
const std::array<Vec3, 6> kHairPalette = {{
    {0.08f, 0.07f, 0.07f}, // Jet black
    {0.18f, 0.12f, 0.08f}, // Dark espresso brown
    {0.34f, 0.22f, 0.13f}, // Chestnut brown
    {0.50f, 0.23f, 0.12f}, // Auburn copper
    {0.76f, 0.62f, 0.36f}, // Golden blonde
    {0.64f, 0.65f, 0.68f}  // Silver gray
}};

// Realistic urban cap colors when civilian wears hairStyle == 2 (Cap)
const std::array<Vec3, 6> kCapPalette = {{
    {0.12f, 0.13f, 0.16f}, // Black cap
    {0.12f, 0.24f, 0.48f}, // Navy cap
    {0.68f, 0.14f, 0.14f}, // Red cap
    {0.26f, 0.34f, 0.22f}, // Olive cap
    {0.78f, 0.78f, 0.80f}, // White cap
    {0.44f, 0.45f, 0.48f}  // Charcoal cap
}};

// Realistic rain umbrella colors for outdoor pedestrians
const std::array<Vec3, 9> kUmbrellaPalette = {{
    {0.10f, 0.16f, 0.34f}, // Deep navy
    {0.48f, 0.10f, 0.16f}, // Burgundy
    {0.16f, 0.17f, 0.19f}, // Charcoal
    {0.82f, 0.64f, 0.14f}, // Mustard yellow
    {0.12f, 0.34f, 0.18f}, // Forest green
    {0.12f, 0.32f, 0.72f}, // Cobalt
    {0.40f, 0.16f, 0.38f}, // Plum
    {0.72f, 0.12f, 0.14f}, // Crimson
    {0.10f, 0.44f, 0.48f}  // Teal
}};

// Bright summer swimwear / tropical beachwear colors
const std::array<Vec3, 10> kBeachPalette = {{
    {0.95f, 0.32f, 0.30f}, // Coral red
    {0.10f, 0.76f, 0.80f}, // Turquoise
    {0.98f, 0.80f, 0.14f}, // Sunny yellow
    {0.94f, 0.28f, 0.62f}, // Hibiscus pink
    {0.18f, 0.82f, 0.44f}, // Tropical lime
    {0.98f, 0.52f, 0.14f}, // Sunset orange
    {0.22f, 0.56f, 0.96f}, // Ocean blue
    {0.96f, 0.96f, 0.98f}, // Crisp linen white
    {0.68f, 0.38f, 0.92f}, // Coastal lilac
    {0.14f, 0.66f, 0.52f}  // Seafoam teal
}};

MeshID pickCivilianVehicleMesh() {
    float r = rand01();
    if (r < 0.26f) return MeshID::SedanBody;
    if (r < 0.44f) return MeshID::SportsCarBody;
    if (r < 0.60f) return MeshID::MuscleCarBody;
    if (r < 0.78f) return MeshID::SUVBody;
    if (r < 0.91f) return MeshID::PickupTruckBody;
    return MeshID::SemiBoxTruckBody;
}

Vec3 pickVehicleColor(MeshID mesh) {
    switch (mesh) {
        case MeshID::SportsCarBody:
            return kSportsCarColors[static_cast<size_t>(randInt(0, static_cast<int>(kSportsCarColors.size()) - 1))];
        case MeshID::SedanBody:
            return kSedanColors[static_cast<size_t>(randInt(0, static_cast<int>(kSedanColors.size()) - 1))];
        case MeshID::MuscleCarBody:
            return kMuscleCarColors[static_cast<size_t>(randInt(0, static_cast<int>(kMuscleCarColors.size()) - 1))];
        case MeshID::SUVBody:
            return kSUVColors[static_cast<size_t>(randInt(0, static_cast<int>(kSUVColors.size()) - 1))];
        case MeshID::PickupTruckBody:
            return kPickupColors[static_cast<size_t>(randInt(0, static_cast<int>(kPickupColors.size()) - 1))];
        case MeshID::SemiBoxTruckBody:
            return kBoxTruckColors[static_cast<size_t>(randInt(0, static_cast<int>(kBoxTruckColors.size()) - 1))];
        case MeshID::PoliceCarBody:
            return {0.92f, 0.94f, 0.98f};
        case MeshID::AmbulanceBody:
            return {0.98f, 0.99f, 1.00f};
        default:
            return kSedanColors[0];
    }
}

void configurePedAppearance(Pedestrian& p, bool isCop) {
    p.isCop = isCop;
    p.skinColor = kSkinPalette[static_cast<size_t>(randInt(0, static_cast<int>(kSkinPalette.size()) - 1))];
    p.umbrellaColor = kUmbrellaPalette[static_cast<size_t>(randInt(0, static_cast<int>(kUmbrellaPalette.size()) - 1))];
    p.hasUmbrella = true;
    p.umbrellaOpen = 0.0f;
    if (isCop) {
        p.shirtColor = {0.09f, 0.15f, 0.34f}; // Navy police uniform jacket
        p.pantsColor = {0.08f, 0.10f, 0.16f}; // Dark tactical pants
        p.hairColor  = {0.08f, 0.13f, 0.30f}; // Navy peaked police cap
        p.torsoStyle = 1;                     // Jacket
        p.hairStyle  = 2;                     // Police cap
        p.heightScale = randRange(0.98f, 1.05f);
        p.health = 115.0f;
    } else {
        p.shirtColor = kWardrobePalette[static_cast<size_t>(randInt(0, static_cast<int>(kWardrobePalette.size()) - 1))];
        p.pantsColor = kPantsPalette[static_cast<size_t>(randInt(0, static_cast<int>(kPantsPalette.size()) - 1))];
        p.torsoStyle = (rand01() < 0.45f) ? 1u : 0u;
        float hr = rand01();
        if (hr < 0.48f) {
            p.hairStyle = 0; // Short
            p.hairColor = kHairPalette[static_cast<size_t>(randInt(0, static_cast<int>(kHairPalette.size()) - 1))];
        } else if (hr < 0.82f) {
            p.hairStyle = 1; // Long
            p.hairColor = kHairPalette[static_cast<size_t>(randInt(0, static_cast<int>(kHairPalette.size()) - 1))];
        } else {
            p.hairStyle = 2; // Cap
            p.hairColor = kCapPalette[static_cast<size_t>(randInt(0, static_cast<int>(kCapPalette.size()) - 1))];
        }
        p.heightScale = randRange(0.93f, 1.08f);
        p.health = 65.0f;
    }
}

inline bool isHeavyProp(MeshID m) {
    return m == MeshID::CrateProp ||
           m == MeshID::TreeTrunk ||
           m == MeshID::PalmTrunk ||
           m == MeshID::PineTrunk ||
           m == MeshID::WillowTrunk ||
           m == MeshID::BirchTrunk ||
           m == MeshID::CypressTrunk ||
           m == MeshID::BlossomTrunk;
}

// ============================================================================
// Grand Royal Casino & Mini-Game Helpers
// ============================================================================
constexpr std::array<int, 6> kCasinoBets = {50, 100, 250, 500, 1000, 2500};

int pickWeightedSlotSymbol() {
    const float r = rand01();
    if (r < 0.24f) return 0; // CHERRY
    if (r < 0.46f) return 1; // BELL
    if (r < 0.65f) return 2; // STAR
    if (r < 0.80f) return 3; // BAR
    if (r < 0.92f) return 4; // DIAMOND
    return 5;                // SEVEN
}

int rouletteNumberColor(int num) {
    if (num <= 0 || num > 36) return 0; // GREEN
    static constexpr int kRedNums[] = {
        1, 3, 5, 7, 9, 12, 14, 16, 18, 19, 21, 23, 25, 27, 30, 32, 34, 36
    };
    for (int r : kRedNums) {
        if (num == r) return 1; // RED
    }
    return 2; // BLACK
}

void shuffleBjDeck(std::vector<int>& deck) {
    deck.resize(52);
    for (int i = 0; i < 52; ++i) deck[static_cast<size_t>(i)] = i;
    for (int i = 51; i > 0; --i) {
        const int j = randInt(0, i);
        std::swap(deck[static_cast<size_t>(i)], deck[static_cast<size_t>(j)]);
    }
}

int drawBjCard(std::vector<int>& deck) {
    if (deck.empty()) shuffleBjDeck(deck);
    const int card = deck.back();
    deck.pop_back();
    return card;
}

int bjScore(const std::vector<int>& hand) {
    int total = 0;
    int aces = 0;
    for (int card : hand) {
        const int rank = card % 13;
        if (rank == 0) {
            total += 11;
            ++aces;
        } else if (rank >= 9) {
            total += 10;
        } else {
            total += (rank + 1);
        }
    }
    while (total > 21 && aces > 0) {
        total -= 10;
        --aces;
    }
    return total;
}

std::string bjFormatHand(const std::vector<int>& hand, bool hideSecond) {
    static const char* kRanks[13] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
    static const char kSuits[4] = {'S', 'H', 'D', 'C'};
    std::string out;
    for (size_t i = 0; i < hand.size(); ++i) {
        if (i > 0) out += ' ';
        if (hideSecond && i == 1) {
            out += "??";
        } else {
            const int c = hand[i];
            const int rank = std::clamp(c % 13, 0, 12);
            const int suit = std::clamp((c / 13) % 4, 0, 3);
            out += kRanks[rank];
            out += kSuits[suit];
        }
    }
    return out;
}

} // namespace

// ============================================================================
// GameWorld::init
// ============================================================================
void GameWorld::init(CityWorld* city, AudioEngine* audio) {
    m_city = city;
    m_audio = audio;
    g_aux.reset();

    m_simTime = 0.0f;
    m_activeVehicleIdx = -1;
    m_activeAnimalIdx = -1;
    m_animalJumpVel = 0.0f;
    m_animalJumpOffset = 0.0f;
    m_prevAnimalJumpOffset = 0.0f;
    m_animalStompCooldown = 0.0f;
    m_baseLaserCooldown = 0.0f;
    m_debugFlyMode = false;
    m_debugFlySpeed = 36.0f;
    m_playerGrounded = true;
    m_playerVel = {0.0f, 0.0f, 0.0f};
    m_playerWalkPhase = 0.0f;
    m_playerPrevWalkPhase = 0.0f;
    m_playerStrideAmp = 0.0f;
    m_playerPrevStrideAmp = 0.0f;
    m_playerPrevAimPitch = 0.0f;

    // Reset weather, rain & frame throttling state across re-init
    m_lightningCooldown = 5.0f;
    m_lightningTimer = 0.0f;
    m_rainAccum = 0.0f;
    m_splatAccum = 0.0f;
    m_frameCounter = 0;
    m_oceanAudioTimer = 0.0f;
    m_cachedOceanProx = 0.0f;

    // Heist & Robbery defaults
    m_playerCash = 500;
    m_activeRobberyStoreIdx = -1;
    m_robberyProgress = 0.0f;
    const size_t storeCount = m_city ? m_city->stores().size() : 0;
    m_storeCooldowns.assign(storeCount, 0.0f);
    m_storeAlarmTimers.assign(storeCount, 0.0f);

    // Weapon defaults
    m_weapon = WeaponType::AssaultRifle;
    m_magAmmo[0] = kWeapons[0].magSize;
    m_magAmmo[1] = kWeapons[1].magSize;
    m_magAmmo[2] = kWeapons[2].magSize;
    m_magAmmo[3] = kWeapons[3].magSize;
    m_magAmmo[4] = kWeapons[4].magSize;
    m_magAmmo[5] = kWeapons[5].magSize;
    m_reserveAmmo[0] = 120;
    m_reserveAmmo[1] = 240;
    m_reserveAmmo[2] = 48;
    m_reserveAmmo[3] = 24;
    m_reserveAmmo[4] = 500;
    m_reserveAmmo[5] = 450;
    m_hasFlamethrower = false;
    m_flamethrowerAudioCooldown = 0.0f;
    m_flamethrowerLightTimer = 0.0f;
    m_laserBeams.clear();
    m_fireTimer = 0.0f;
    m_reloadTimer = 0.0f;
    m_recoilPitch = 0.0f;
    m_muzzleFlashTimer = 0.0f;
    m_buildingsDestroyed = 0;
    m_propsDestroyed = 0;

    // Wanted defaults
    m_wantedLevel = 0;
    m_wantedHeat = 0.0f;
    m_timeSinceSeenByPolice = 0.0f;
    m_policeSpawnTimer = 0.0f;
    m_bannerTimer = 5.5f;

    // Opt-In Mini-Games & Grand Royal Casino defaults (NEVER auto-started!)
    m_deliveryActive = false;
    m_deliveryDropIdx = 0;
    m_deliveryTotalDrops = 5;
    m_deliveryTimer = 0.0f;
    m_deliveryEarnings = 0;
    m_deliveryRoute.clear();

    m_zooRescueActive = false;
    m_zooRescueTimer = 0.0f;
    m_zooRescueCaptured = 0;
    m_zooRescueEarnings = 0;
    m_escapedAnimals.clear();

    m_casinoActiveGame = 0;
    m_casinoBet = 100;
    m_casinoLastPayout = 0;
    m_casinoPhase = 0;
    m_casinoStatus.clear();

    // Fairground Ride defaults
    m_activeRideType = -1;
    m_activeRideSlot = 0;
    m_activeRideSubSeat = 0;
    m_rideExitPos = {0.0f, 0.0f, 0.0f};
    m_rideFwd = {0.0f, 0.0f, 1.0f};
    m_rideSpeedMs = 0.0f;
    m_rideCheerPhase = 0.0f;
    m_prevRideCheerPhase = 0.0f;

    // Central Park Elevator -> Underground Base defaults
    m_parkElevY = (m_city && m_city->undergroundBase().valid) ? m_city->undergroundBase().surfaceY : CityWorld::GROUND_LEVEL;
    m_prevParkElevY = m_parkElevY;
    m_parkElevState = 0;
    m_parkElevT = 0.0f;
    m_playerInParkElevator = false;
    m_doorStates.assign(m_city ? m_city->automaticDoors().size() : 0u, AutomaticDoorState{});
    m_slotReels[0] = 5; m_slotReels[1] = 5; m_slotReels[2] = 5;
    m_slotFinalReels[0] = 5; m_slotFinalReels[1] = 5; m_slotFinalReels[2] = 5;
    m_slotSpinTimer = 0.0f;
    m_bjDeck.clear();
    m_bjPlayerHand.clear();
    m_bjDealerHand.clear();
    m_bjDoubled = false;
    m_rouletteBetChoice = 0;
    m_rouletteResultNum = 7;
    m_rouletteFinalNum = 7;
    m_rouletteSpinTimer = 0.0f;

    // HUD defaults
    m_hud = HUDState{};
    m_hud.health = 100.0f;
    m_hud.maxHealth = 100.0f;
    m_hud.armor = 100.0f;
    m_hud.cash = m_playerCash;
    m_hud.weapon = m_weapon;
    m_hud.ammoInMag = m_magAmmo[static_cast<int>(m_weapon)];
    m_hud.ammoReserve = m_reserveAmmo[static_cast<int>(m_weapon)];
    m_hud.statusBanner = "GTIP  |  [1-5] RPG/LASER  |  [F] CAR/TANK/JET/HELI  |  [N] FLY  |  [F12] MENU  |  [CTRL+R] RESET";

    // Clear & reserve containers for massive living city scale
    m_vehicles.clear();
    m_peds.clear();
    m_animals.clear();
    m_birds.clear();
    m_caveBats.clear();
    m_zombies.clear();
    m_ghosts.clear();
    m_projectiles.clear();
    m_particles.clear();
    m_fallingProps.clear();
    m_waterGeysers.clear();
    m_dynamicDecals.clear();
    m_decalRingCursor = 0;
    m_dynamicInstances.clear();
    m_dynamicLights.clear();
    m_particleVertices.clear();

    m_vehicles.reserve(165);
    m_peds.reserve(1420);
    m_animals.reserve(440);
    m_birds.reserve(200);
    m_caveBats.reserve(128);
    m_zombies.reserve(24);
    m_ghosts.reserve(16);
    m_projectiles.reserve(160);
    m_particles.reserve(kMaxParticles);
    m_dynamicInstances.reserve(8200);
    m_dynamicLights.reserve(MAX_DYNAMIC_LIGHTS);
    m_particleVertices.reserve(kMaxParticles);
    m_vehGrid.next.reserve(180);
    m_pedGrid.next.reserve(1450);
    m_lightCandidates.reserve(256);
    m_scratchPropIndices.reserve(64);
    m_scratchSignalIndices.reserve(128);
    m_scratchLampIndices.reserve(256);

    spawnInitialWorldEntities();
    rebuildDynamicSpatialGrids();

    // Place the glowing Ancient Sea-Titan Kaiju Egg inside the main Pirate Sea Cave!
    m_kaiju = KaijuState{};
    if (m_city && !m_city->seaCaves().empty()) {
        const auto& pc = m_city->seaCaves()[0];
        const Vec3 caveFwd   = forwardFromYaw(pc.yaw);
        const Vec3 caveRight = rightFromYaw(pc.yaw);
        m_kaiju.eggActive = true;
        m_kaiju.eggTaken  = false;
        m_kaiju.eggPos    = pc.center - caveFwd * 3.8f + caveRight * 0.35f;
        m_kaiju.eggPos.y  = pc.floorY + 0.16f;
        m_kaiju.eggYaw    = pc.yaw;
    }

    // Place the Interactive Cursed Pirate Treasure Chest inside the Fairgrounds Coastal Sea Cave!
    m_ghostRaid = PirateGhostRaidState{};
    if (m_city && !m_city->seaCaves().empty()) {
        size_t bestCaveIdx = m_city->seaCaves().size() - 1;
        if (m_city->amusementPark().valid) {
            float bestD = 1e9f;
            for (size_t ci = 0; ci < m_city->seaCaves().size(); ++ci) {
                const float d = distanceXZ(m_city->seaCaves()[ci].center, m_city->amusementPark().center);
                if (d < bestD) {
                    bestD = d;
                    bestCaveIdx = ci;
                }
            }
        }
        const auto& fc = m_city->seaCaves()[bestCaveIdx];
        const Vec3 caveFwd   = forwardFromYaw(fc.yaw);
        const Vec3 caveRight = rightFromYaw(fc.yaw);
        m_ghostRaid.chestActive = true;
        m_ghostRaid.chestOpened = false;
        m_ghostRaid.chestPos    = fc.center - caveFwd * 3.8f - caveRight * 0.45f;
        m_ghostRaid.chestPos.y  = fc.floorY + 0.122f;
        m_ghostRaid.chestYaw    = fc.yaw;
    }

    // Spawn 4 Majestic Wild Sky Dragons circling high above the city (peaceful unless attacked!)
    m_wildDragons.clear();
    {
        struct SkyDragonSpec {
            bool isWater;
            Vec2 center;
            float radius;
            float alt;
            float startAng;
            float speed;
            float scale;
        };
        const SkyDragonSpec specs[4] = {
            { false, {  10.0f,  -15.0f }, 155.0f, 132.0f, 0.35f,  0.175f, 1.24f }, // Crimson Fire Dragon over Downtown Skyline
            { true,  {  45.0f,  110.0f }, 185.0f, 146.0f, 2.20f, -0.155f, 1.28f }, // Azure Sea Lung circling Harbor & Downtown
            { false, { -55.0f, -130.0f }, 195.0f, 160.0f, 4.10f,  0.145f, 1.32f }, // Elder Fire Dragon high over Central Park & Zoo
            { true,  { -85.0f,   55.0f }, 215.0f, 174.0f, 5.40f, -0.138f, 1.22f }, // Celestial Water Dragon soaring over West Midtown
        };
        m_wildDragons.reserve(4);
        for (int i = 0; i < 4; ++i) {
            const auto& sp = specs[i];
            WildDragon wd{};
            wd.id = g_aux.nextEntityId++;
            wd.isWaterDragon = sp.isWater;
            wd.orbitCenter = sp.center;
            wd.orbitRadius = sp.radius;
            wd.orbitAlt = sp.alt;
            wd.orbitAngle = sp.startAng;
            wd.orbitSpeed = sp.speed;
            wd.scale = sp.scale;
            wd.bobPhase = float(i) * 1.7f;
            wd.wingFlapPhase = float(i) * 1.4f;
            wd.prevWingFlapPhase = wd.wingFlapPhase;
            wd.animAmp = 1.05f;
            wd.prevAnimAmp = 1.05f;
            wd.health = 2200.0f;
            wd.maxHealth = 2200.0f;
            wd.roarTimer = randRange(8.0f, 18.0f);
            wd.pos = {
                sp.center.x + std::cos(sp.startAng) * sp.radius,
                sp.alt,
                sp.center.y + std::sin(sp.startAng) * sp.radius
            };
            wd.prevPos = wd.pos;
            const float dirSign = (sp.speed >= 0.0f) ? 1.0f : -1.0f;
            const float tx = -std::sin(sp.startAng) * dirSign;
            const float tz =  std::cos(sp.startAng) * dirSign;
            wd.yaw = yawFromDirXZ(tx, tz);
            wd.prevYaw = wd.yaw;
            m_wildDragons.push_back(wd);
        }
    }

    // Initialize Northern Volcanic Island ("Mount GTIP") smoke, eruptions & Back-Cave Magic Gem!
    m_volcano = VolcanoState{};
    m_volcano.nextEruptionTimer = 22.0f;

    m_lavaBoss = LavaBossState{};
    if (m_city && m_city->volcano().valid) {
        m_lavaBoss.gemActive = true;
        m_lavaBoss.gemTaken  = false;
        m_lavaBoss.gemPos    = m_city->volcano().gemPos;
    }

    // Initialize Western Desert Island Haunted Pyramid, 4 Hidden World Gems, Magical Mummy & Flamethrower!
    m_pyramid = DesertPyramidState{};
    if (m_city && m_city->desertPyramid().valid) {
        const auto& dp = m_city->desertPyramid();
        for (int gi = 0; gi < 4; ++gi) {
            m_pyramid.gemCollected[gi] = false;
            m_pyramid.gemPos[gi]       = dp.gemPositions[gi];
            m_pyramid.gemName[gi]      = dp.gemNames[gi];
        }
    }

    // Initialize Eastern Snow & Ice Island Icy Cave Magic Diamond & Frozen Abominable Snow Monster!
    m_snowBoss = SnowBossState{};
    if (m_city && m_city->snowIsland().valid) {
        const auto& si = m_city->snowIsland();
        m_snowBoss.diamondActive = true;
        m_snowBoss.diamondTaken  = false;
        m_snowBoss.diamondPos    = si.diamondPos;
        m_snowBoss.frozenInCave  = true;
        m_snowBoss.pos           = si.frozenYetiPos;
        m_snowBoss.prevPos       = si.frozenYetiPos;
        m_snowBoss.yaw           = -HALF_PI; // Facing West (-X) out through the icy cave mouth!
        m_snowBoss.prevYaw       = -HALF_PI;
        m_snowBoss.scale         = 4.2f;
        m_snowBoss.prevScale     = 4.2f;
        m_snowBoss.targetScale   = 4.2f;
    }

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
    // 1. Place player on a clear Downtown avenue near (0, groundH, 12) facing skyline (-Z)
    Vec2 playerXZ{0.0f, 12.0f};
    float initGroundY = m_city ? std::max(0.15f, m_city->getGroundHeight(playerXZ.x, playerXZ.y)) : CityWorld::GROUND_LEVEL;
    if (m_city) {
        m_city->resolveCircleCollision(playerXZ, 0.8f, initGroundY, 1.8f);
        if (m_city->isWater(playerXZ.x, playerXZ.y) && !m_city->roadNodes().empty()) {
            playerXZ = m_city->roadNodes()[0].pos;
        }
    }
    const float playerGroundY = m_city ? std::max(0.15f, m_city->getGroundHeight(playerXZ.x, playerXZ.y))
                                       : CityWorld::GROUND_LEVEL;
    m_playerPos = {playerXZ.x, playerGroundY, playerXZ.y};
    m_playerPrevPos = m_playerPos;
    m_playerYaw = PI; // Facing -Z toward the Downtown core skyline
    m_playerPrevYaw = m_playerYaw;

    auto isSpotClear = [&](float x, float z, float minDist) -> bool {
        if (distanceXZ(Vec3{x, 0.0f, z}, m_playerPos) < minDist * 0.65f) return false;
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
        const float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(heroXZ.x, heroXZ.y))
                                : CityWorld::GROUND_LEVEL;
        Vehicle hero{};
        hero.id = g_aux.nextEntityId++;
        hero.pos = {heroXZ.x, gy, heroXZ.y};
        hero.prevPos = hero.pos;
        hero.yaw = PI + 0.18f;
        hero.prevYaw = hero.yaw;
        hero.bodyColor = kSportsCarColors[0]; // Metallic Ferrari crimson
        hero.bodyMesh = MeshID::SportsCarBody;
        hero.health = getVehicleProfile(hero.bodyMesh).maxHealth;
        hero.occupiedByAI = false;
        hero.playerControlled = false;
        m_vehicles.push_back(hero);
    }

    // 2b. Spawn 2 Drivable Main Battle Tanks (one right across the avenue from spawn!)
    {
        const std::array<Vec3, 2> tankSpots = {{
            {playerXZ.x - 5.2f, PI,       playerXZ.y - 22.0f}, // Right down the street from player spawn!
            {-144.0f,           HALF_PI,  216.0f}              // Industrial Docks staging yard
        }};
        for (const auto& ts : tankSpots) {
            Vec2 txz{ts.x, ts.z};
            float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(txz.x, txz.y)) : CityWorld::GROUND_LEVEL;
            if (m_city) {
                m_city->resolveCircleCollision(txz, 3.6f, gy, 2.8f);
                gy = std::max(0.15f, m_city->getGroundHeight(txz.x, txz.y));
            }
            Vehicle tank{};
            tank.id = g_aux.nextEntityId++;
            tank.pos = {txz.x, gy, txz.y};
            tank.prevPos = tank.pos;
            tank.yaw = ts.y;
            tank.prevYaw = tank.yaw;
            tank.turretYaw = tank.yaw;
            tank.prevTurretYaw = tank.yaw;
            tank.bodyColor = {0.96f, 0.98f, 0.94f};
            tank.bodyMesh = MeshID::TankHull;
            tank.health = getVehicleProfile(MeshID::TankHull).maxHealth;
            tank.isTank = true;
            tank.occupiedByAI = false;
            tank.playerControlled = false;
            m_vehicles.push_back(tank);
        }
    }

    // 2c. Spawn 2 Pilotable Supersonic Fighter Jets on clear wide takeoff avenues/promenade!
    {
        const std::array<Vec3, 2> jetSpots = {{
            {0.0f,    HALF_PI, 144.0f}, // Wide Coastal Harbor Boulevard right south of Downtown spawn!
            {144.0f,  PI,       0.0f}   // Wide East Downtown Runway Avenue facing North skyline!
        }};
        for (const auto& js : jetSpots) {
            Vec2 jxz{js.x, js.z};
            float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(jxz.x, jxz.y)) : CityWorld::GROUND_LEVEL;
            if (m_city) {
                m_city->resolveCircleCollision(jxz, 6.2f, gy, 3.5f);
                gy = std::max(0.15f, m_city->getGroundHeight(jxz.x, jxz.y));
            }
            Vehicle jet{};
            jet.id = g_aux.nextEntityId++;
            jet.pos = {jxz.x, gy, jxz.y};
            jet.prevPos = jet.pos;
            jet.yaw = js.y;
            jet.prevYaw = jet.yaw;
            jet.bodyColor = {0.94f, 0.96f, 1.0f};
            jet.bodyMesh = MeshID::FighterJet;
            jet.health = getVehicleProfile(MeshID::FighterJet).maxHealth;
            jet.isJet = true;
            jet.occupiedByAI = false;
            jet.playerControlled = false;
            m_vehicles.push_back(jet);
        }
    }

    // 2d. Spawn 2 Pilotable Bomb-Dropping Attack Helicopters on Central Park & Harbor Helipads!
    {
        const std::array<Vec3, 2> heliSpots = {{
            {-108.0f, HALF_PI, -28.0f}, // Central Park Helipad (1 block west of Downtown spawn!)
            {  72.0f, PI,      166.0f}  // Harbor Promenade Helipad overlooking the bay!
        }};
        for (const auto& hs : heliSpots) {
            Vec2 hxz{hs.x, hs.z};
            float gy = m_city ? std::max(0.25f, m_city->getGroundHeight(hxz.x, hxz.y)) : CityWorld::GROUND_LEVEL;
            if (m_city) {
                m_city->resolveCircleCollision(hxz, 4.4f, gy, 3.6f);
                gy = std::max(0.25f, m_city->getGroundHeight(hxz.x, hxz.y));
            }
            Vehicle heli{};
            heli.id = g_aux.nextEntityId++;
            heli.pos = {hxz.x, gy + 0.12f, hxz.y};
            heli.prevPos = heli.pos;
            heli.yaw = hs.y;
            heli.prevYaw = heli.yaw;
            heli.bodyColor = {0.92f, 0.94f, 0.90f};
            heli.bodyMesh = MeshID::HelicopterBody;
            heli.health = getVehicleProfile(MeshID::HelicopterBody).maxHealth;
            heli.isHeli = true;
            heli.rotorSpin = randRange(0.0f, TWO_PI);
            heli.occupiedByAI = false;
            heli.playerControlled = false;
            m_vehicles.push_back(heli);
        }
    }

    // 2e. Spawn the Rideable Fire-Breathing Dragon resting inside its Forest Edge Cave!
    if (m_city && m_city->dragonCave().valid) {
        const auto& dc = m_city->dragonCave();
        Vehicle dragon{};
        dragon.id = g_aux.nextEntityId++;
        dragon.pos = dc.dragonSpawnPos;
        dragon.prevPos = dragon.pos;
        dragon.yaw = dc.yaw;
        dragon.prevYaw = dragon.yaw;
        dragon.bodyColor = {1.0f, 1.0f, 1.0f};
        dragon.bodyMesh = MeshID::DragonBody;
        dragon.health = getVehicleProfile(MeshID::DragonBody).maxHealth;
        dragon.isDragon = true;
        dragon.isWaterDragon = false;
        dragon.occupiedByAI = false;
        dragon.playerControlled = false;
        m_vehicles.push_back(dragon);
    }

    // 2f. Spawn the Rideable Lightning-Shooting Water Dragon inside its Coastal Sea Grotto!
    if (m_city && m_city->waterDragonCave().valid) {
        const auto& wc = m_city->waterDragonCave();
        Vehicle wdragon{};
        wdragon.id = g_aux.nextEntityId++;
        wdragon.pos = wc.dragonSpawnPos;
        wdragon.prevPos = wdragon.pos;
        wdragon.yaw = wc.yaw;
        wdragon.prevYaw = wdragon.yaw;
        wdragon.bodyColor = {1.0f, 1.0f, 1.0f};
        wdragon.bodyMesh = MeshID::WaterDragonBody;
        wdragon.health = getVehicleProfile(MeshID::WaterDragonBody).maxHealth;
        wdragon.isDragon = true;
        wdragon.isWaterDragon = true;
        wdragon.occupiedByAI = false;
        wdragon.playerControlled = false;
        m_vehicles.push_back(wdragon);
    }

    // 3. Spawn 56+ AI civilian traffic vehicles (all 6 car/truck types!) + 8 patrolling Police Cruisers
    const auto& nodes = m_city ? m_city->roadNodes() : std::vector<RoadNode>{};
    if (!nodes.empty()) {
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

        auto spawnOnEdge = [&](const RoadEdge& e, bool isPolice, MeshID chosenMesh) -> bool {
            const Vec2& pA = nodes[static_cast<size_t>(e.a)].pos;
            const Vec2& pB = nodes[static_cast<size_t>(e.b)].pos;
            Vec2 delta = pB - pA;
            float len = delta.length();
            if (len < 12.0f) return false;
            Vec2 dir = delta / len;
            Vec2 rightXZ{-dir.y, dir.x}; // Right-hand lane

            float t = randRange(0.20f, 0.80f);
            Vec2 posXZ = pA + delta * t + rightXZ * 3.6f;
            if (m_city && m_city->isWater(posXZ.x, posXZ.y)) return false;

            const bool isTruck = (chosenMesh == MeshID::PickupTruckBody || chosenMesh == MeshID::SemiBoxTruckBody);
            const float clearDist = (chosenMesh == MeshID::SemiBoxTruckBody) ? 14.5f : 11.0f;
            if (!isSpotClear(posXZ.x, posXZ.y, clearDist)) return false;

            float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(posXZ.x, posXZ.y))
                              : CityWorld::GROUND_LEVEL;
            const VehicleProfile& prof = getVehicleProfile(chosenMesh);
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
            v.isTruck = isTruck;
            v.bodyMesh = chosenMesh;
            v.bodyColor = pickVehicleColor(chosenMesh);
            v.health = prof.maxHealth;

            if (isPolice) {
                v.aiDesiredSpeed = randRange(16.0f, 21.0f);
            } else if (chosenMesh == MeshID::SemiBoxTruckBody) {
                v.aiDesiredSpeed = randRange(10.0f, 13.5f);
            } else if (chosenMesh == MeshID::PickupTruckBody || chosenMesh == MeshID::SUVBody) {
                v.aiDesiredSpeed = randRange(12.5f, 16.5f);
            } else if (chosenMesh == MeshID::SportsCarBody || chosenMesh == MeshID::MuscleCarBody) {
                v.aiDesiredSpeed = randRange(17.5f, 23.0f);
            } else {
                v.aiDesiredSpeed = randRange(13.0f, 18.0f);
            }
            v.speed = v.aiDesiredSpeed * 0.5f;
            v.vel = forwardFromYaw(v.yaw) * v.speed;
            m_vehicles.push_back(v);
            return true;
        };

        int spawnedCop = 0;
        int spawnedCiv = 0;
        size_t edgeIdx = 0;

        // First spawn 8 patrolling Police Cruisers spread across the city
        while (spawnedCop < 8 && edgeIdx < edges.size()) {
            if (spawnOnEdge(edges[edgeIdx], true, MeshID::PoliceCarBody)) {
                ++spawnedCop;
            }
            ++edgeIdx;
        }

        // Guarantee strong presence of every vehicle type, then fill to 56 civilian road vehicles
        const std::array<MeshID, 12> guaranteedMix = {{
            MeshID::SportsCarBody, MeshID::MuscleCarBody, MeshID::SUVBody,
            MeshID::PickupTruckBody, MeshID::SemiBoxTruckBody, MeshID::SedanBody,
            MeshID::MuscleCarBody, MeshID::SUVBody, MeshID::PickupTruckBody,
            MeshID::SemiBoxTruckBody, MeshID::SportsCarBody, MeshID::SemiBoxTruckBody
        }};
        while (spawnedCiv < 56 && edgeIdx < edges.size()) {
            MeshID chosen = (spawnedCiv < static_cast<int>(guaranteedMix.size()))
                ? guaranteedMix[static_cast<size_t>(spawnedCiv)]
                : pickCivilianVehicleMesh();
            if (spawnOnEdge(edges[edgeIdx], false, chosen)) {
                ++spawnedCiv;
            }
            ++edgeIdx;
        }
    }

    // 4. Spawn 12 parked roadside cars & trucks across city->parkedCarSpawns()
    {
        int parkedSpawned = 0;
        const std::array<MeshID, 6> parkedCycle = {{
            MeshID::MuscleCarBody, MeshID::SUVBody, MeshID::PickupTruckBody,
            MeshID::SportsCarBody, MeshID::SedanBody, MeshID::SemiBoxTruckBody
        }};
        if (m_city && !m_city->parkedCarSpawns().empty()) {
            const auto& spots = m_city->parkedCarSpawns();
            for (size_t i = 0; i < spots.size() && parkedSpawned < 12; ++i) {
                const Vec3& sp = spots[i];
                if (m_city->isWater(sp.x, sp.z)) continue;
                MeshID mesh = parkedCycle[static_cast<size_t>(parkedSpawned) % parkedCycle.size()];
                const float clearD = (mesh == MeshID::SemiBoxTruckBody) ? 10.5f : 8.0f;
                if (!isSpotClear(sp.x, sp.z, clearD)) continue;

                const VehicleProfile& prof = getVehicleProfile(mesh);
                Vehicle v{};
                v.id = g_aux.nextEntityId++;
                v.pos = {sp.x, std::max(0.15f, m_city->getGroundHeight(sp.x, sp.z)), sp.z};
                v.prevPos = v.pos;
                v.yaw = (i % 2 == 0) ? 0.0f : HALF_PI;
                v.prevYaw = v.yaw;
                v.bodyMesh = mesh;
                v.isTruck = (mesh == MeshID::PickupTruckBody || mesh == MeshID::SemiBoxTruckBody);
                v.bodyColor = pickVehicleColor(mesh);
                v.health = prof.maxHealth;
                v.occupiedByAI = false;
                m_vehicles.push_back(v);
                ++parkedSpawned;
            }
        }
        for (int k = parkedSpawned; k < 8 && !nodes.empty(); ++k) {
            const auto& rn = nodes[(static_cast<size_t>(k) * 7 + 3) % nodes.size()];
            Vec2 pxz = rn.pos + Vec2{11.0f, 6.0f};
            float pgy = m_city ? std::max(0.15f, m_city->getGroundHeight(pxz.x, pxz.y)) : CityWorld::GROUND_LEVEL;
            if (m_city) m_city->resolveCircleCollision(pxz, 2.6f, pgy, 2.0f);
            if (m_city && m_city->isWater(pxz.x, pxz.y)) continue;
            if (!isSpotClear(pxz.x, pxz.y, 8.0f)) continue;
            MeshID mesh = parkedCycle[static_cast<size_t>(k) % parkedCycle.size()];
            const VehicleProfile& prof = getVehicleProfile(mesh);
            Vehicle v{};
            v.id = g_aux.nextEntityId++;
            v.pos = {pxz.x, m_city ? std::max(0.15f, m_city->getGroundHeight(pxz.x, pxz.y)) : CityWorld::GROUND_LEVEL, pxz.y};
            v.prevPos = v.pos;
            v.yaw = 0.0f;
            v.prevYaw = 0.0f;
            v.bodyMesh = mesh;
            v.isTruck = (mesh == MeshID::PickupTruckBody || mesh == MeshID::SemiBoxTruckBody);
            v.bodyColor = pickVehicleColor(mesh);
            v.health = prof.maxHealth;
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
                b.occupiedByAI = false;
                b.bodyMesh = MeshID::SpeedBoatHull;
                b.bodyColor = kBoatPalette[static_cast<size_t>(speedboatsSpawned) % kBoatPalette.size()];
                b.health = 150.0f;
                m_vehicles.push_back(b);
                ++speedboatsSpawned;
            }
        }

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

    // 6. Spawn 780 Diverse Civilian Pedestrians + 22 Beat Cops + Armed Building Guards (~817+ total!)
    {
        const auto& pedPts = m_city ? m_city->pedSpawnPoints() : std::vector<Vec3>{};
        const auto& stores = m_city ? m_city->stores() : std::vector<StoreLocation>{};
        constexpr int kTargetCivPeds = 780;
        constexpr int kTargetBeatCops = 22;

        int civSpawned = 0;
        int copSpawned = 0;

        auto inOpenPedZone = [](float x, float z) -> bool {
            if (x >= -206.0f && x <= -82.0f && z >= -134.0f && z <= -10.0f) return true; // Emerald Central Park
            if (x >=  154.0f && x <= 350.0f && z >= -278.0f && z <= -82.0f) return true; // Grand Theft City Zoo
            if (x >= -112.0f && x <= 188.0f && z >=  152.0f && z <= 182.0f) return true; // Harbor Promenade
            return false;
        };

        auto makePed = [&](const Vec3& pt, bool isCop) -> bool {
            Vec2 pxz{pt.x, pt.z};
            const bool inDowntown = m_city && m_city->isInDowntownGrid(pxz.x, pxz.y);
            if (m_city) {
                // Keep urban Downtown pedestrians spawning strictly ON concrete sidewalks (never mid-road!)
                if (inDowntown && !inOpenPedZone(pxz.x, pxz.y) && m_city->isOnRoad(pxz.x, pxz.y)) {
                    float gx = std::round(pxz.x / CityWorld::BLOCK_SIZE) * CityWorld::BLOCK_SIZE;
                    float gz = std::round(pxz.y / CityWorld::BLOCK_SIZE) * CityWorld::BLOCK_SIZE;
                    float dx = pxz.x - gx;
                    float dz = pxz.y - gz;
                    if (std::abs(dx) < std::abs(dz)) {
                        pxz.x = gx + ((dx >= 0.0f) ? 9.75f : -9.75f);
                    } else {
                        pxz.y = gz + ((dz >= 0.0f) ? 9.75f : -9.75f);
                    }
                } else if (!inDowntown && m_city->isOnRoad(pxz.x, pxz.y)) {
                    return false; // Skip outskirt spawn if it landed on curved winding asphalt
                }
                m_city->resolveCircleCollision(pxz, 0.55f, pt.y, 1.8f);
                if (m_city->isWater(pxz.x, pxz.y)) return false;
            }
            float gy = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(pxz.x, pxz.y))
                              : CityWorld::GROUND_LEVEL;
            Pedestrian p{};
            p.id = g_aux.nextEntityId++;
            p.pos = {pxz.x, gy, pxz.y};
            p.prevPos = p.pos;
            p.yaw = randRange(-PI, PI);
            p.prevYaw = p.yaw;
            p.walkPhase = randRange(0.0f, TWO_PI);
            p.prevWalkPhase = p.walkPhase;
            p.strideAmp = randRange(0.45f, 0.85f);
            p.prevStrideAmp = p.strideAmp;
            p.alive = true;
            configurePedAppearance(p, isCop);
            p.stateTimer = randRange(2.5f, 8.0f);
            // Align initial walking target straight along the Downtown sidewalk corridor (or free stroll in outskirts/parks/zoo!)
            if (!inDowntown || inOpenPedZone(pxz.x, pxz.y)) {
                float ang = randRange(0.0f, TWO_PI);
                float dist = randRange(12.0f, 32.0f);
                p.patrolTarget = {pxz.x + std::sin(ang) * dist, pxz.y + std::cos(ang) * dist};
            } else {
                float gx = std::round(pxz.x / CityWorld::BLOCK_SIZE) * CityWorld::BLOCK_SIZE;
                float gz = std::round(pxz.y / CityWorld::BLOCK_SIZE) * CityWorld::BLOCK_SIZE;
                bool alongZ = (std::abs(pxz.x - gx) < std::abs(pxz.y - gz));
                float dirS = (rand01() < 0.5f) ? 1.0f : -1.0f;
                if (alongZ) {
                    p.patrolTarget = {pxz.x, pxz.y + dirS * randRange(20.0f, 48.0f)};
                } else {
                    p.patrolTarget = {pxz.x + dirS * randRange(20.0f, 48.0f), pxz.y};
                }
            }
            m_peds.push_back(p);
            return true;
        };

        // Populate lively shoppers & security beat cops near Banks, Jewelry Stores & General Stores
        for (size_t s = 0; s < stores.size(); ++s) {
            const StoreLocation& st = stores[s];
            const Vec3 right = rightFromYaw(st.facingYaw);
            const Vec3 fwd = forwardFromYaw(st.facingYaw);
            for (int k = 0; k < 3 && civSpawned < kTargetCivPeds; ++k) {
                Vec3 pt = st.entrancePos + right * randRange(-7.5f, 7.5f) + fwd * randRange(0.5f, 3.0f);
                if (makePed(pt, false)) ++civSpawned;
            }
            if ((st.type == StoreType::Bank || st.type == StoreType::JewelryStore) && copSpawned < 5) {
                Vec3 copPt = st.entrancePos + right * 5.2f + fwd * 1.5f;
                if (makePed(copPt, true)) ++copSpawned;
            }
        }

        // Fill remaining civilians & beat cops across city->pedSpawnPoints() (sidewalks, bus stops, storefronts)
        if (!pedPts.empty()) {
            int attempts = 0;
            while (civSpawned < kTargetCivPeds && attempts < kTargetCivPeds * 3) {
                size_t idx = (static_cast<size_t>(attempts) * 17 + static_cast<size_t>(randInt(0, 11))) % pedPts.size();
                Vec3 pt = pedPts[idx];
                pt.x += randRange(-0.95f, 0.95f);
                pt.z += randRange(-0.95f, 0.95f);
                if (makePed(pt, false)) ++civSpawned;
                ++attempts;
            }
            int copAttempts = 0;
            while (copSpawned < kTargetBeatCops && copAttempts < 64) {
                size_t idx = (static_cast<size_t>(copAttempts) * 23 + 7) % pedPts.size();
                Vec3 pt = pedPts[idx];
                pt.x += randRange(-1.5f, 1.5f);
                pt.z += randRange(-1.5f, 1.5f);
                if (makePed(pt, true)) ++copSpawned;
                ++copAttempts;
            }
        }

        // Fallback sidewalk distribution near roadNodes() if pedSpawnPoints() was sparse
        if (!nodes.empty()) {
            int fb = 0;
            while (civSpawned < kTargetCivPeds && fb < 400) {
                const auto& rn = nodes[static_cast<size_t>(fb) % nodes.size()];
                float sx = (fb % 2 == 0) ? 10.5f : -10.5f;
                float sz = ((fb / 2) % 2 == 0) ? 10.5f : -10.5f;
                Vec3 pt{rn.pos.x + sx + randRange(-3.0f, 3.0f), CityWorld::GROUND_LEVEL, rn.pos.y + sz + randRange(-3.0f, 3.0f)};
                if (makePed(pt, false)) ++civSpawned;
                ++fb;
            }
            while (copSpawned < kTargetBeatCops && fb < 500) {
                const auto& rn = nodes[static_cast<size_t>(fb * 5) % nodes.size()];
                Vec3 pt{rn.pos.x + 10.5f, CityWorld::GROUND_LEVEL, rn.pos.y - 10.5f};
                if (makePed(pt, true)) ++copSpawned;
                ++fb;
            }
        }
    }

    // 7. Spawn Armed Interior Security Guards inside every Walk-In Enterable Hall!
    if (m_city) {
        for (const auto& eb : m_city->enterableBuildings()) {
            const std::array<Vec2, 4> guardOffsets = {{
                {-4.5f,  2.8f},
                { 4.5f,  2.8f},
                {-3.8f, -4.8f},
                { 3.8f, -4.8f}
            }};
            for (int g = 0; g < eb.guardCount && g < 4; ++g) {
                Vec3 gPos{eb.center.x + guardOffsets[static_cast<size_t>(g)].x, eb.floorY, eb.center.z + guardOffsets[static_cast<size_t>(g)].y};
                Pedestrian guard{};
                guard.id = g_aux.nextEntityId++;
                guard.pos = gPos;
                guard.prevPos = gPos;
                guard.yaw = 0.0f; // Facing front doorway (+Z) ready for intruders!
                guard.prevYaw = guard.yaw;
                guard.walkPhase = randRange(0.0f, TWO_PI);
                guard.prevWalkPhase = guard.walkPhase;
                guard.strideAmp = 0.0f;
                guard.prevStrideAmp = 0.0f;
                guard.alive = true;
                configurePedAppearance(guard, true);
                guard.isCop = false; // Interior tactical guard (separate from street patrol cops)
                guard.isGuard = true;
                guard.hasUmbrella = false;
                guard.guardBuildingId = static_cast<int>(eb.id);
                guard.guardHomePos = eb.center;
                guard.shirtColor = {0.14f, 0.16f, 0.20f}; // Tactical dark charcoal-black armor vest
                guard.pantsColor = {0.10f, 0.11f, 0.14f};
                guard.hairColor  = {0.72f, 0.56f, 0.16f}; // Gold-badged security cap
                guard.health = 135.0f;
                guard.stateTimer = randRange(2.0f, 5.0f);
                guard.patrolTarget = {gPos.x, gPos.z};
                m_peds.push_back(guard);
            }
        }
    }

    // 8. Spawn All Live Animated Zoo, Forest Wildlife & House Pet Dogs/Cats!
    if (m_city) {
        static constexpr std::array<Vec3, 4> kDogTints = {{
            {0.96f, 0.78f, 0.48f}, // Golden Retriever
            {0.84f, 0.87f, 0.92f}, // Husky gray-white
            {0.48f, 0.30f, 0.20f}, // Chocolate Lab
            {0.76f, 0.56f, 0.34f}  // German Shepherd tan/black
        }};
        static constexpr std::array<Vec3, 4> kCatTints = {{
            {0.96f, 0.62f, 0.28f}, // Orange Tabby
            {0.26f, 0.27f, 0.30f}, // Tuxedo black/white
            {0.92f, 0.86f, 0.74f}, // Siamese cream
            {0.88f, 0.72f, 0.52f}  // Calico
        }};
        size_t dogIdx = 0;
        size_t catIdx = 0;
        for (const auto& sp : m_city->animalSpawns()) {
            Animal a{};
            a.id = g_aux.nextEntityId++;
            a.species = sp.species;
            a.pos = sp.pos;
            a.prevPos = sp.pos;
            a.homePos = sp.homePos;
            a.roamRadius = sp.roamRadius;
            a.yaw = sp.yaw;
            a.prevYaw = sp.yaw;
            a.scale = sp.scale;
            a.walkPhase = randRange(0.0f, TWO_PI);
            a.prevWalkPhase = a.walkPhase;
            a.stateTimer = randRange(1.5f, 6.0f);
            if (sp.species == AnimalSpecies::Dog) {
                a.isPet = true;
                a.inZoo = false;
                a.tint = kDogTints[dogIdx++ % kDogTints.size()];
            } else if (sp.species == AnimalSpecies::Cat) {
                a.isPet = true;
                a.inZoo = false;
                a.tint = kCatTints[catIdx++ % kCatTints.size()];
            } else {
                a.isPet = false;
                a.inZoo = (sp.species != AnimalSpecies::Deer);
                a.tint = {1.0f, 1.0f, 1.0f};
            }
            float ang = randRange(0.0f, TWO_PI);
            float r = randRange(1.2f, std::max(1.8f, sp.roamRadius * 0.75f));
            a.targetXZ = {sp.homePos.x + std::cos(ang) * r, sp.homePos.z + std::sin(ang) * r};
            m_animals.push_back(a);
        }
    }

    // 9. Spawn 96 Urban City Pigeons (Flocks on Sidewalks, Plazas, Park & Zoo) + 64 Soaring Coastal Seagulls/Skybirds!
    {
        // A. 16 Pigeon Flock Anchors (including right by player spawn, Central Park fountain, Harbor Promenade & Zoo!)
        const std::array<Vec2, 16> pigeonFlocks = {{
            {   9.8f,   8.0f},  // Downtown sidewalk right beside player spawn!
            {  -9.8f, -14.0f},  // Downtown avenue corner
            {  62.0f,  10.0f},  // Downtown Financial Plaza
            { 108.0f, -14.0f},  // First National Vault front steps
            { -62.0f,  12.0f},  // West Downtown sidewalk
            {-144.0f, -64.0f},  // Emerald Central Park Fountain Plaza
            {-152.0f, -78.0f},  // Emerald Central Park Pond shore
            {-128.0f, -54.0f},  // Central Park East path
            {   0.0f, 166.0f},  // Harbor Promenade central pier overlook
            {  56.0f, 168.0f},  // Harbor Promenade east benches
            { -54.0f, 166.0f},  // Harbor Promenade west overlook
            { 252.0f, -172.0f}, // Grand Theft City Zoo central plaza
            { 252.0f, -110.0f}, // Grand Theft City Zoo entrance walkway
            {   9.8f, -72.0f},  // North Downtown corner
            { -72.0f,  62.0f},  // South Midtown plaza
            {  72.0f, -72.0f}   // Northeast Downtown square
        }};
        const std::array<Vec3, 4> pigeonTints = {{
            {0.96f, 0.98f, 1.02f}, // Classic blue-grey rock pigeon
            {0.84f, 0.86f, 0.90f}, // Darker slate pigeon
            {1.05f, 0.96f, 0.88f}, // Warm brownish-grey speckled pigeon
            {1.15f, 1.15f, 1.15f}  // Pale silver-white city dove
        }};
        for (size_t f = 0; f < pigeonFlocks.size(); ++f) {
            const Vec2& anchor = pigeonFlocks[f];
            for (int k = 0; k < 6; ++k) {
                float ang = (float(k) / 6.0f) * TWO_PI + randRange(-0.4f, 0.4f);
                float rad = randRange(0.55f, 3.2f);
                float bx = anchor.x + std::cos(ang) * rad;
                float bz = anchor.y + std::sin(ang) * rad;
                float by = m_city ? std::max(0.20f, m_city->getGroundHeight(bx, bz)) : CityWorld::GROUND_LEVEL;
                Bird b{};
                b.id = g_aux.nextEntityId++;
                b.isPigeon = true;
                b.pos = {bx, by + 0.02f, bz};
                b.prevPos = b.pos;
                b.homePos = b.pos;
                b.targetPos = b.pos;
                b.yaw = randRange(-PI, PI);
                b.prevYaw = b.yaw;
                b.flapPhase = randRange(0.0f, TWO_PI);
                b.prevFlapPhase = b.flapPhase;
                b.flapAmp = 0.0f;
                b.prevFlapAmp = 0.0f;
                b.scale = randRange(0.92f, 1.18f);
                b.stateTimer = randRange(1.2f, 5.5f);
                b.airborne = false;
                b.tint = pigeonTints[static_cast<size_t>(randInt(0, 3))];
                m_birds.push_back(b);
            }
        }

        // B. 64 Soaring Coastal Seagulls & Sky Birds over Harbor, Bridges, Downtown, Park, Zoo & Pine Forest!
        const std::array<Vec3, 12> gullCenters = {{
            {   0.0f, 34.0f,  210.0f}, // Harbor Bay & Marina piers
            { -65.0f, 30.0f,  240.0f}, // West Harbor docks
            { 115.0f, 36.0f,  230.0f}, // East Marina
            { 288.0f, 44.0f,  288.0f}, // West Arch Bridge
            { 432.0f, 48.0f,  288.0f}, // East Arch Bridge
            {   0.0f, 58.0f,    0.0f}, // Downtown Skyline core
            { -72.0f, 52.0f,  -40.0f}, // Downtown-Park skyline
            {-144.0f, 42.0f,  -72.0f}, // Emerald Central Park
            { 252.0f, 54.0f, -180.0f}, // Grand Theft City Zoo
            {-420.0f, 78.0f, -420.0f}, // Whispering Pines Forest NW
            {  80.0f, 74.0f, -440.0f}, // Whispering Pines Forest North
            {  40.0f, 46.0f,  360.0f}  // South Open Ocean bay
        }};
        for (int g = 0; g < 64; ++g) {
            const Vec3& c = gullCenters[static_cast<size_t>(g) % gullCenters.size()];
            float baseGround = m_city ? std::max(0.0f, m_city->getGroundHeight(c.x, c.z)) : 0.0f;
            float orbitR = randRange(24.0f, 68.0f);
            float orbitAng = randRange(0.0f, TWO_PI);
            float alt = std::max(c.y, baseGround + randRange(16.0f, 44.0f)) + randRange(-5.0f, 12.0f);
            float dirSign = (g % 2 == 0) ? 1.0f : -1.0f;
            Vec3 startPos{c.x + std::cos(orbitAng) * orbitR, alt, c.z + std::sin(orbitAng) * orbitR};

            Bird gull{};
            gull.id = g_aux.nextEntityId++;
            gull.isPigeon = false;
            gull.pos = startPos;
            gull.prevPos = startPos;
            gull.homePos = {c.x, alt, c.z};
            gull.orbitRadius = orbitR;
            gull.orbitAlt = alt;
            gull.orbitAngle = orbitAng;
            gull.orbitSpeed = dirSign * randRange(0.24f, 0.44f);
            gull.yaw = wrapAngle(orbitAng + (dirSign > 0.0f ? HALF_PI : -HALF_PI));
            gull.prevYaw = gull.yaw;
            gull.flapPhase = randRange(0.0f, TWO_PI);
            gull.prevFlapPhase = gull.flapPhase;
            gull.flapAmp = 0.45f;
            gull.prevFlapAmp = gull.flapAmp;
            gull.scale = randRange(0.88f, 1.24f);
            gull.airborne = true;
            gull.tint = (g % 5 == 0) ? Vec3{0.92f, 0.90f, 0.86f} : Vec3{1.0f, 1.0f, 1.0f};
            m_birds.push_back(gull);
        }
    }

    // ---- 7. Police Station HQ Cruisers, Precinct Patrol & Rooftop Police Attack Helicopter ----
    m_policeStationAlerted = false;
    m_policeSwarmRemaining = 0;
    m_policeSwarmWaveTimer = 0.0f;
    m_policeSwarmCooldown  = 0.0f;
    m_policeHeliIdx        = -1;
    m_policeHeliRespawnTimer = 0.0f;
    m_policeHeliOrbitAngle = 0.0f;
    m_policeHeliBurstTimer = 0.0f;
    m_policeHeliBurstCooldown = 1.6f;
    m_policeHeliShotTimer  = 0.0f;

    if (m_city && m_city->policeStation().valid) {
        const auto& ps = m_city->policeStation();
        // Parked Police Cruisers ready outside the Precinct front steps
        for (size_t ci = 0; ci < ps.cruiserSpawns.size(); ++ci) {
            Vehicle pc{};
            pc.id = g_aux.nextEntityId++;
            Vec3 sp = ps.cruiserSpawns[ci];
            sp.y = m_city->getGroundHeight(sp.x, sp.z);
            pc.pos = sp;
            pc.prevPos = pc.pos;
            pc.yaw = (ci == 0) ? 0.25f : ((ci == 1) ? -0.25f : HALF_PI);
            pc.prevYaw = pc.yaw;
            pc.bodyMesh = MeshID::PoliceCarBody;
            pc.bodyColor = {0.92f, 0.95f, 1.00f};
            pc.health = getVehicleProfile(MeshID::PoliceCarBody).maxHealth;
            pc.isPolice = true;
            pc.occupiedByAI = false; // Stay parked neatly outside Police HQ until alerted!
            pc.sirenOn = false;
            m_vehicles.push_back(pc);
        }
        // 6 Armed Precinct Officers standing guard around the Police HQ steps & plaza
        for (int g = 0; g < 6; ++g) {
            float ox = (float(g) - 2.5f) * 4.4f;
            float oz = (g % 2 == 0) ? 2.4f : 5.2f;
            Pedestrian cop{};
            cop.id = g_aux.nextEntityId++;
            cop.pos = {ps.doorPos.x + ox, ps.padY, ps.doorPos.z + oz};
            cop.prevPos = cop.pos;
            cop.yaw = randRange(-0.5f, 0.5f);
            cop.prevYaw = cop.yaw;
            cop.alive = true;
            configurePedAppearance(cop, true);
            cop.health = 115.0f;
            m_peds.push_back(cop);
        }
        // Dedicated Unarmed Police Pursuit Helicopter with Tracking Searchlight parked on the Precinct Rooftop Helipad!
        Vehicle pHeli{};
        pHeli.id = g_aux.nextEntityId++;
        pHeli.pos = ps.helipadPos;
        pHeli.prevPos = pHeli.pos;
        pHeli.yaw = 0.35f;
        pHeli.prevYaw = pHeli.yaw;
        pHeli.bodyMesh = MeshID::HelicopterBody;
        pHeli.bodyColor = {0.14f, 0.24f, 0.48f}; // Sleek dark-navy GTC Police Aviation livery!
        pHeli.health = 340.0f;
        pHeli.isPolice = true;
        pHeli.isHeli = true;
        pHeli.occupiedByAI = true;
        pHeli.sirenOn = false;
        pHeli.throttleLevel = 0.20f;
        m_policeHeliIdx = static_cast<int>(m_vehicles.size());
        m_vehicles.push_back(pHeli);
    }

    // ---- 8. Amusement Park Seated Ride Passengers (54 people actively riding all 4 rides!) ----
    m_rideRiders.clear();
    if (m_city && m_city->amusementPark().valid) {
        auto makeRider = [&](uint8_t rideType, uint8_t slotIdx, uint8_t subSeat) {
            Pedestrian tmp{};
            configurePedAppearance(tmp, false);
            RideRider rr{};
            rr.rideType    = rideType;
            rr.slotIndex   = slotIdx;
            rr.subSeat     = subSeat;
            rr.pos         = m_city->amusementPark().center;
            rr.prevPos     = rr.pos;
            rr.cheerPhase  = randRange(0.0f, TWO_PI);
            rr.prevCheerPhase = rr.cheerPhase;
            rr.heightScale = randRange(0.88f, 1.04f);
            rr.skinColor   = tmp.skinColor;
            rr.shirtColor  = tmp.shirtColor;
            rr.pantsColor  = tmp.pantsColor;
            rr.hairColor   = tmp.hairColor;
            rr.hairStyle   = tmp.hairStyle;
            rr.torsoStyle  = tmp.torsoStyle;
            m_rideRiders.push_back(rr);
        };
        // 14 Ferris Wheel Gondolas x 2 riders = 28 riders
        for (uint8_t g = 0; g < 14; ++g) {
            makeRider(0, g, 0);
            makeRider(0, g, 1);
        }
        // 10 Carousel Horses x 1 rider = 10 riders
        for (uint8_t h = 0; h < 10; ++h) {
            makeRider(1, h, 0);
        }
        // 4 Roller Coaster Cars x 2 riders = 8 riders
        for (uint8_t c = 0; c < 4; ++c) {
            makeRider(2, c, 0);
            makeRider(2, c, 1);
        }
        // 8 Sky-Drop Tower seats = 8 riders
        for (uint8_t s = 0; s < 8; ++s) {
            makeRider(3, s, 0);
        }
    }

    // ---- 9. Tree-Climbing Squirrels & Hanging Bee Hives ----
    m_squirrels.clear();
    m_beeHives.clear();
    if (m_city) {
        static constexpr std::array<Vec3, 3> kSqTints = {{
            {1.04f, 0.86f, 0.72f}, // Warm russet-red squirrel
            {0.82f, 0.84f, 0.88f}, // Eastern gray squirrel
            {0.96f, 0.74f, 0.56f}  // Cinnamon fox squirrel
        }};
        for (const auto& sp : m_city->squirrelSpawns()) {
            Squirrel sq{};
            sq.id = g_aux.nextEntityId++;
            sq.treePos = sp.treePos;
            sq.trunkRadius = sp.trunkRadius;
            sq.trunkHeight = sp.trunkHeight;
            sq.branchRadius = sp.branchRadius;
            sq.trunkAngle = randRange(0.0f, TWO_PI);
            sq.climbH = randRange(1.0f, std::max(1.6f, sp.trunkHeight));
            sq.targetH = randRange(1.2f, std::max(1.8f, sp.trunkHeight));
            sq.mode = uint8_t(randInt(0, 1));
            sq.stateTimer = randRange(0.8f, 3.2f);
            sq.walkPhase = randRange(0.0f, TWO_PI);
            sq.prevWalkPhase = sq.walkPhase;
            sq.tint = kSqTints[sp.colorVariant % 3u];
            sq.scale = randRange(1.05f, 1.38f);
            sq.pos = {sp.treePos.x + std::cos(sq.trunkAngle) * (sp.trunkRadius + 0.06f),
                      sp.treePos.y + sq.climbH,
                      sp.treePos.z + std::sin(sq.trunkAngle) * (sp.trunkRadius + 0.06f)};
            sq.prevPos = sq.pos;
            m_squirrels.push_back(sq);
        }

        for (const auto& hs : m_city->beeHiveSpawns()) {
            BeeHiveEntity bh{};
            bh.id = g_aux.nextEntityId++;
            bh.pos = hs.pos;
            bh.hiveCenter = {hs.pos.x, hs.pos.y - 0.45f * hs.scale, hs.pos.z};
            bh.scale = hs.scale;
            bh.swarmPos = bh.hiveCenter;
            m_beeHives.push_back(bh);
        }

        // ---- 9b. Schooling Underwater Tropical Reef Fish (120 Colorful Fish across all 3 Coral Reefs & Marina!) ----
        m_fish.clear();
        const auto& reefZones = m_city->coralReefZones();
        if (!reefZones.empty()) {
            static constexpr std::array<Vec3, 6> kFishPalette = {{
                {1.00f, 0.46f, 0.08f}, // Clownfish bright tangerine-orange
                {0.14f, 0.54f, 1.00f}, // Royal Blue Tang
                {1.00f, 0.88f, 0.12f}, // Lemon Yellow Tang
                {0.12f, 0.94f, 0.86f}, // Turquoise Parrotfish
                {1.00f, 0.32f, 0.62f}, // Coral Pink Anthias
                {0.26f, 0.92f, 0.44f}  // Emerald Reef Wrasse
            }};
            const int kTotalFish = 120;
            m_fish.reserve(kTotalFish);
            for (int f = 0; f < kTotalFish; ++f) {
                const auto& rz = reefZones[static_cast<size_t>(f) % reefZones.size()];
                FishEntity fe{};
                fe.id = g_aux.nextEntityId++;
                fe.schoolCenter = rz.center;
                fe.orbitRadius = randRange(3.5f, rz.radius);
                fe.orbitAngle = randRange(0.0f, TWO_PI);
                fe.orbitSpeed = ((f % 2 == 0) ? 1.0f : -1.0f) * randRange(0.32f, 0.68f);
                fe.depthOffset = randRange(-1.65f, -0.42f);
                fe.bobSeed = randRange(0.0f, TWO_PI);
                fe.swimPhase = randRange(0.0f, TWO_PI);
                fe.prevSwimPhase = fe.swimPhase;
                fe.swimAmp = randRange(0.11f, 0.17f);
                fe.scale = randRange(0.85f, 1.55f);
                fe.tint = kFishPalette[static_cast<size_t>(f / 4) % kFishPalette.size()];
                float fx = fe.schoolCenter.x + std::cos(fe.orbitAngle) * fe.orbitRadius;
                float fz = fe.schoolCenter.z + std::sin(fe.orbitAngle) * fe.orbitRadius;
                float floorH = m_city->getGroundHeight(fx, fz);
                float fy = clampf(CityWorld::WATER_LEVEL + fe.depthOffset, floorH + 0.35f, CityWorld::WATER_LEVEL - 0.30f);
                fe.pos = {fx, fy, fz};
                fe.prevPos = fe.pos;
                fe.yaw = wrapAngle(fe.orbitAngle + (fe.orbitSpeed > 0.0f ? HALF_PI : -HALF_PI));
                fe.prevYaw = fe.yaw;
                m_fish.push_back(fe);
            }
        }
    }

    // ---- 10. EMS Ambulances (2 Parked at Hospital ER + 1 Patrolling Downtown) ----
    if (m_city) {
        const auto& hosp = m_city->hospital();
        const VehicleProfile& ambProf = getVehicleProfile(MeshID::AmbulanceBody);
        const Vec3 bayFallback = hosp.valid ? hosp.ambulanceBayPos : Vec3{36.0f, CityWorld::GROUND_LEVEL, -158.0f};
        const float bayYaw = hosp.valid ? hosp.facingYaw : 0.0f;

        // 2 Parked stand-by Ambulances neatly outside the Hospital ER bay
        for (int aIdx = 0; aIdx < 2; ++aIdx) {
            Vec3 sp{};
            if (hosp.valid && static_cast<size_t>(aIdx) < hosp.ambulanceSpawns.size()) {
                sp = hosp.ambulanceSpawns[static_cast<size_t>(aIdx)];
            } else {
                Vec3 rightB = rightFromYaw(bayYaw);
                sp = bayFallback + rightB * ((aIdx == 0) ? -4.2f : 4.2f);
            }
            sp.y = std::max(0.15f, m_city->getGroundHeight(sp.x, sp.z));
            Vehicle amb{};
            amb.id = g_aux.nextEntityId++;
            amb.pos = sp;
            amb.prevPos = sp;
            amb.yaw = bayYaw;
            amb.prevYaw = amb.yaw;
            amb.bodyMesh = MeshID::AmbulanceBody;
            amb.bodyColor = {0.98f, 0.99f, 1.00f};
            amb.health = ambProf.maxHealth;
            amb.isAmbulance = true;
            amb.occupiedByAI = false; // Stand-by parked neatly outside ER bay until dispatched!
            amb.sirenOn = false;
            amb.emsState = 0;
            amb.emsTargetPedIdx = -1;
            amb.emsTimer = 0.0f;
            amb.emsHomePos = sp;
            amb.emsHomeYaw = amb.yaw;
            amb.currentNode = -1;
            amb.targetNode = -1;
            m_vehicles.push_back(amb);
        }

        // 1 Patrolling Downtown Ambulance on active road network
        {
            Vehicle patAmb{};
            patAmb.id = g_aux.nextEntityId++;
            patAmb.bodyMesh = MeshID::AmbulanceBody;
            patAmb.bodyColor = {0.98f, 0.99f, 1.00f};
            patAmb.health = ambProf.maxHealth;
            patAmb.isAmbulance = true;
            patAmb.occupiedByAI = true;
            patAmb.sirenOn = false;
            patAmb.emsState = 0;
            patAmb.emsTargetPedIdx = -1;
            patAmb.emsTimer = 0.0f;
            patAmb.emsHomePos = bayFallback;
            patAmb.emsHomeYaw = bayYaw;
            patAmb.aiDesiredSpeed = 16.5f;

            bool placedOnRoad = false;
            for (int ni = 0; ni < static_cast<int>(nodes.size()) && !placedOnRoad; ++ni) {
                const auto& rn = nodes[static_cast<size_t>(ni)];
                if (!rn.isGridNode) continue;
                if (std::abs(rn.pos.x) > 160.0f || std::abs(rn.pos.y) > 160.0f) continue;
                for (int d = 0; d < 4; ++d) {
                    int nb = rn.neighbors[d];
                    if (nb < 0 || nb >= static_cast<int>(nodes.size())) continue;
                    Vec2 delta = nodes[static_cast<size_t>(nb)].pos - rn.pos;
                    float len = delta.length();
                    if (len < 16.0f) continue;
                    Vec2 dir = delta / len;
                    Vec2 rLane{-dir.y, dir.x};
                    Vec2 pxz = rn.pos + delta * 0.45f + rLane * 3.6f;
                    if (m_city->isWater(pxz.x, pxz.y)) continue;
                    if (!isSpotClear(pxz.x, pxz.y, 12.0f)) continue;
                    float gy = std::max(0.15f, m_city->getGroundHeight(pxz.x, pxz.y));
                    patAmb.pos = {pxz.x, gy, pxz.y};
                    patAmb.prevPos = patAmb.pos;
                    patAmb.yaw = yawFromDirXZ(dir.x, dir.y);
                    patAmb.prevYaw = patAmb.yaw;
                    patAmb.currentNode = ni;
                    patAmb.targetNode = nb;
                    patAmb.speed = 9.0f;
                    patAmb.vel = forwardFromYaw(patAmb.yaw) * patAmb.speed;
                    placedOnRoad = true;
                    break;
                }
            }
            if (!placedOnRoad) {
                Vec3 fb = bayFallback + Vec3{10.0f, 0.0f, 10.0f};
                fb.y = std::max(0.15f, m_city->getGroundHeight(fb.x, fb.z));
                patAmb.pos = fb;
                patAmb.prevPos = fb;
                patAmb.yaw = 0.0f;
                patAmb.prevYaw = 0.0f;
                patAmb.currentNode = 0;
                patAmb.targetNode = -1;
            }
            m_vehicles.push_back(patAmb);
        }
    }

    // ---- 11. Hospital Doctors & Nurses (6 Staff - NO Weapons / NO Guards!) ----
    if (m_city && m_city->hospital().valid) {
        const auto& hosp = m_city->hospital();
        const Vec3 hFwd = forwardFromYaw(hosp.facingYaw);
        const Vec3 hRight = rightFromYaw(hosp.facingYaw);
        for (int m = 0; m < 6; ++m) {
            const bool insideER = (m < 3);
            const float spreadX = (static_cast<float>(m % 3) - 1.0f) * 3.2f;
            Vec3 mPos = insideER
                ? (hosp.center + hRight * spreadX + hFwd * randRange(-2.5f, 2.5f))
                : (hosp.doorPos + hRight * (spreadX * 1.15f) + hFwd * randRange(1.2f, 3.8f));
            mPos.y = insideER ? hosp.padY : std::max(0.15f, m_city->getGroundHeight(mPos.x, mPos.z));

            Pedestrian med{};
            med.id = g_aux.nextEntityId++;
            med.pos = mPos;
            med.prevPos = mPos;
            med.yaw = wrapAngle(hosp.facingYaw + randRange(-0.8f, 0.8f));
            med.prevYaw = med.yaw;
            med.walkPhase = randRange(0.0f, TWO_PI);
            med.prevWalkPhase = med.walkPhase;
            med.alive = true;
            configurePedAppearance(med, false);
            med.isMedic = true;
            med.isCop = false;
            med.isGuard = false;
            med.guardHomePos = insideER ? hosp.center : hosp.doorPos;
            const bool isDoctor = (m % 2 == 0);
            if (isDoctor) {
                med.shirtColor = {0.94f, 0.96f, 0.98f}; // Crisp white doctor lab coat
                med.pantsColor = {0.16f, 0.22f, 0.32f};
                med.torsoStyle = 1;
            } else {
                med.shirtColor = {0.18f, 0.68f, 0.72f}; // Medical teal scrubs
                med.pantsColor = {0.14f, 0.56f, 0.60f};
                med.torsoStyle = 0;
            }
            if (med.hairStyle == 2) {
                med.hairStyle = 0;
                med.hairColor = kHairPalette[static_cast<size_t>(randInt(0, static_cast<int>(kHairPalette.size()) - 1))];
            }
            med.health = 85.0f;
            med.stateTimer = randRange(2.0f, 5.5f);
            med.patrolTarget = {mPos.x, mPos.z};
            m_peds.push_back(med);
        }
    }

    // ---- 12. Graveyard Solemn Visitors (10 Visitors along Memorial Paths) ----
    if (m_city && m_city->graveyard().valid) {
        const auto& gy = m_city->graveyard();
        static constexpr std::array<Vec3, 4> kSolemnCoats = {{
            {0.14f, 0.15f, 0.17f}, // Charcoal coat
            {0.10f, 0.14f, 0.24f}, // Deep solemn navy
            {0.20f, 0.20f, 0.23f}, // Dark slate
            {0.18f, 0.14f, 0.12f}  // Dark espresso wool
        }};
        for (int vIdx = 0; vIdx < 10; ++vIdx) {
            Vec3 vPos{};
            if (!gy.visitorSpawns.empty()) {
                vPos = gy.visitorSpawns[static_cast<size_t>(vIdx) % gy.visitorSpawns.size()];
                if (static_cast<size_t>(vIdx) >= gy.visitorSpawns.size()) {
                    vPos.x += randRange(-3.5f, 3.5f);
                    vPos.z += randRange(-3.5f, 3.5f);
                }
            } else {
                vPos = {
                    gy.center.x + randRange(-gy.halfW * 0.65f, gy.halfW * 0.65f),
                    gy.padY,
                    gy.center.z + randRange(-gy.halfD * 0.65f, gy.halfD * 0.65f)
                };
            }
            Vec2 vxz{vPos.x, vPos.z};
            m_city->resolveCircleCollision(vxz, 0.55f, gy.padY, 1.8f);
            vPos = {vxz.x, std::max(0.15f, m_city->getGroundHeight(vxz.x, vxz.y)), vxz.y};

            Pedestrian vis{};
            vis.id = g_aux.nextEntityId++;
            vis.pos = vPos;
            vis.prevPos = vPos;
            vis.yaw = randRange(-PI, PI);
            vis.prevYaw = vis.yaw;
            vis.walkPhase = randRange(0.0f, TWO_PI);
            vis.prevWalkPhase = vis.walkPhase;
            vis.alive = true;
            configurePedAppearance(vis, false);
            vis.isCemeteryVisitor = true;
            vis.isCop = false;
            vis.isGuard = false;
            vis.guardHomePos = gy.center;
            vis.shirtColor = kSolemnCoats[static_cast<size_t>(vIdx) % kSolemnCoats.size()];
            vis.pantsColor = {0.11f, 0.11f, 0.13f};
            vis.torsoStyle = 1;
            vis.umbrellaColor = (vIdx % 2 == 0) ? Vec3{0.12f, 0.13f, 0.15f} : Vec3{0.10f, 0.14f, 0.26f};
            vis.stateTimer = randRange(3.0f, 7.5f);
            vis.patrolTarget = {vPos.x, vPos.z};
            m_peds.push_back(vis);
        }
    }

    // ---- 13. Sunset Tiki Beach Bar Staff (1 Bartender + 9 Patrons) ----
    if (m_city && m_city->beachBar().valid) {
        const auto& bb = m_city->beachBar();
        const Vec3 bFwd = forwardFromYaw(bb.facingYaw);
        const Vec3 bRight = rightFromYaw(bb.facingYaw);

        // 1 Bartender right behind the counter
        {
            Vec3 btPos = bb.barCounterPos - bFwd * 1.15f;
            btPos.y = bb.padY;
            Pedestrian bt{};
            bt.id = g_aux.nextEntityId++;
            bt.pos = btPos;
            bt.prevPos = btPos;
            bt.yaw = bb.facingYaw;
            bt.prevYaw = bt.yaw;
            bt.alive = true;
            configurePedAppearance(bt, false);
            bt.isBarPatron = true;
            bt.isCop = false;
            bt.isGuard = false;
            bt.guardHomePos = bb.barCounterPos;
            bt.shirtColor = {0.96f, 0.94f, 0.88f}; // Crisp resort bartender shirt
            bt.pantsColor = {0.14f, 0.16f, 0.22f};
            bt.torsoStyle = 0;
            bt.stateTimer = randRange(2.0f, 5.0f);
            bt.patrolTarget = {btPos.x, btPos.z};
            m_peds.push_back(bt);
        }

        // 9 Tropical Beach Bar Patrons inside & around the tiki deck
        for (int bp = 0; bp < 9; ++bp) {
            const float ang = (TWO_PI * static_cast<float>(bp)) / 9.0f + randRange(-0.25f, 0.25f);
            const float rad = (bp < 4) ? randRange(2.2f, 4.8f) : randRange(5.2f, 9.5f);
            Vec2 pxz{
                bb.center.x + std::cos(ang) * rad + bFwd.x * 1.8f + bRight.x * randRange(-1.0f, 1.0f),
                bb.center.z + std::sin(ang) * rad + bFwd.z * 1.8f + bRight.z * randRange(-1.0f, 1.0f)
            };
            m_city->resolveCircleCollision(pxz, 0.55f, bb.padY, 1.8f);
            if (m_city->isWater(pxz.x, pxz.y)) {
                pxz = {bb.doorPos.x + randRange(-3.0f, 3.0f), bb.doorPos.z + randRange(-2.0f, 2.0f)};
            }
            float gy = std::max(0.15f, m_city->getGroundHeight(pxz.x, pxz.y));
            Pedestrian pat{};
            pat.id = g_aux.nextEntityId++;
            pat.pos = {pxz.x, gy, pxz.y};
            pat.prevPos = pat.pos;
            pat.yaw = yawFromDirXZ(bb.barCounterPos.x - pxz.x, bb.barCounterPos.z - pxz.y);
            pat.prevYaw = pat.yaw;
            pat.walkPhase = randRange(0.0f, TWO_PI);
            pat.prevWalkPhase = pat.walkPhase;
            pat.alive = true;
            configurePedAppearance(pat, false);
            pat.isBarPatron = true;
            pat.isCop = false;
            pat.isGuard = false;
            pat.guardHomePos = bb.center;
            pat.shirtColor = kBeachPalette[static_cast<size_t>(bp) % kBeachPalette.size()];
            pat.pantsColor = (bp % 2 == 0) ? Vec3{0.76f, 0.68f, 0.54f} : Vec3{0.18f, 0.34f, 0.54f};
            pat.torsoStyle = 0;
            pat.stateTimer = randRange(2.5f, 6.5f);
            pat.patrolTarget = {pxz.x, pxz.y};
            m_peds.push_back(pat);
        }
    }

    // ---- 14. Walk-In House Residents (Up to 105 Houses, 2-3 Everyday Civilians each - NEVER Guards!) ----
    if (m_city && !m_city->houses().empty()) {
        const auto& houses = m_city->houses();
        const size_t maxHouses = std::min<size_t>(houses.size(), 105);
        const float stride = (maxHouses > 0) ? (static_cast<float>(houses.size()) / static_cast<float>(maxHouses)) : 1.0f;
        for (size_t hi = 0; hi < maxHouses; ++hi) {
            const size_t houseIdx = std::min(houses.size() - 1, static_cast<size_t>(static_cast<float>(hi) * stride));
            const HouseInfo& h = houses[houseIdx];
            const Vec3 hFwd = forwardFromYaw(h.yaw);
            const Vec3 hRight = rightFromYaw(h.yaw);
            const int resCount = ((hi % 3 == 0) ? 3 : 2); // ~245 lively everyday residents across up to 105 houses

            for (int r = 0; r < resCount; ++r) {
                Vec3 rPos{};
                const bool indoors = (r < 2);
                if (r == 0) {
                    // Inside walk-in living room (left/center side)
                    float lx = randRange(-h.halfW * 0.42f, h.halfW * 0.12f);
                    float lz = randRange(-h.halfD * 0.38f, h.halfD * 0.34f);
                    rPos = h.center + hRight * lx + hFwd * lz;
                    rPos.y = h.floorY;
                } else if (r == 1) {
                    // Inside walk-in house (right/back lounge side)
                    float lx = randRange(-h.halfW * 0.10f, h.halfW * 0.42f);
                    float lz = randRange(-h.halfD * 0.40f, h.halfD * 0.25f);
                    rPos = h.center + hRight * lx + hFwd * lz;
                    rPos.y = h.floorY;
                } else {
                    // Front yard / porch outside front doorway
                    rPos = h.doorPos + hFwd * randRange(1.4f, 3.8f) + hRight * randRange(-2.8f, 2.8f);
                    rPos.y = std::max(0.15f, m_city->getGroundHeight(rPos.x, rPos.z));
                }
                Vec2 rxz{rPos.x, rPos.z};
                m_city->resolveCircleCollision(rxz, 0.50f, rPos.y, 1.8f);
                if (m_city->isWater(rxz.x, rxz.y)) continue;
                rPos.x = rxz.x;
                rPos.z = rxz.y;
                if (!indoors) rPos.y = std::max(0.15f, m_city->getGroundHeight(rPos.x, rPos.z));

                Pedestrian res{};
                res.id = g_aux.nextEntityId++;
                res.pos = rPos;
                res.prevPos = rPos;
                res.yaw = wrapAngle(h.yaw + randRange(-PI, PI));
                res.prevYaw = res.yaw;
                res.walkPhase = randRange(0.0f, TWO_PI);
                res.prevWalkPhase = res.walkPhase;
                res.alive = true;
                configurePedAppearance(res, false);
                res.isHouseResident = true;
                res.isCop = false;
                res.isGuard = false;
                res.guardHomePos = h.center;
                res.stateTimer = randRange(2.5f, 6.5f);
                res.patrolTarget = {rPos.x, rPos.z};
                m_peds.push_back(res);
            }
        }
    }

    // ---- 15. Coastal Beachgoers (28 Total: 14 Ocean Swimmers + 14 Sunbathers/Strollers) ----
    if (m_city && !m_city->beachSpots().empty()) {
        const auto& spots = m_city->beachSpots();
        for (int bIdx = 0; bIdx < 28; ++bIdx) {
            const BeachSpot& spot = spots[static_cast<size_t>(bIdx) % spots.size()];
            const bool swimmer = (bIdx % 2 == 0);
            Vec3 startPos = swimmer ? spot.swimPos : spot.umbrellaPos;
            startPos.x += randRange(-2.4f, 2.4f);
            startPos.z += randRange(-2.4f, 2.4f);
            if (swimmer) {
                float gh = m_city->getGroundHeight(startPos.x, startPos.z);
                float wh = sampleOceanWaveHeight(startPos.x, startPos.z, m_simTime);
                startPos.y = (gh < wh - 0.15f) ? std::max(gh, wh - 1.15f) : std::max(0.05f, gh);
            } else {
                startPos.y = std::max(0.10f, m_city->getGroundHeight(startPos.x, startPos.z));
            }

            Pedestrian bg{};
            bg.id = g_aux.nextEntityId++;
            bg.pos = startPos;
            bg.prevPos = startPos;
            bg.yaw = randRange(-PI, PI);
            bg.prevYaw = bg.yaw;
            bg.walkPhase = randRange(0.0f, TWO_PI);
            bg.prevWalkPhase = bg.walkPhase;
            bg.alive = true;
            configurePedAppearance(bg, false);
            bg.isBeachgoer = true;
            bg.isSwimmer = swimmer;
            bg.isCop = false;
            bg.isGuard = false;
            bg.beachSwimSpot = spot.swimPos;
            bg.beachLoungeSpot = spot.umbrellaPos;
            bg.shirtColor = kBeachPalette[static_cast<size_t>(bIdx) % kBeachPalette.size()];
            bg.pantsColor = kBeachPalette[static_cast<size_t>(bIdx + 3) % kBeachPalette.size()];
            bg.torsoStyle = 0;
            bg.stateTimer = randRange(2.0f, 6.0f);
            bg.patrolTarget = {startPos.x, startPos.z};
            m_peds.push_back(bg);
        }
    }

    // ---- 16. Grand Theft City Academy School Kids (~46 Youthful Kids across School, Central Park, Houses & Zoo!) ----
    {
        static constexpr std::array<Vec3, 8> kKidShirts = {{
            {0.98f, 0.26f, 0.24f}, {0.16f, 0.72f, 0.98f}, {1.00f, 0.84f, 0.14f}, {0.26f, 0.86f, 0.44f},
            {0.98f, 0.42f, 0.74f}, {0.98f, 0.56f, 0.14f}, {0.58f, 0.36f, 0.96f}, {0.18f, 0.88f, 0.78f}
        }};
        auto spawnKidAt = [&](Vec3 pt, Vec3 homePos) {
            Vec2 kxz{pt.x, pt.z};
            if (m_city) {
                m_city->resolveCircleCollision(kxz, 0.45f, pt.y, 1.3f);
                if (m_city->isWater(kxz.x, kxz.y)) return;
                pt.x = kxz.x;
                pt.z = kxz.y;
                if (pt.y <= 0.0f) pt.y = std::max(0.15f, m_city->getGroundHeight(pt.x, pt.z));
            }
            Pedestrian kid{};
            kid.id = g_aux.nextEntityId++;
            kid.pos = pt;
            kid.prevPos = pt;
            kid.yaw = randRange(-PI, PI);
            kid.prevYaw = kid.yaw;
            kid.walkPhase = randRange(0.0f, TWO_PI);
            kid.prevWalkPhase = kid.walkPhase;
            kid.alive = true;
            configurePedAppearance(kid, false);
            kid.isKid = true;
            kid.isCop = false;
            kid.isGuard = false;
            kid.heightScale = randRange(0.62f, 0.74f); // Youthful kid proportions!
            kid.shirtColor = kKidShirts[static_cast<size_t>(kid.id) % kKidShirts.size()];
            kid.pantsColor = (kid.id % 2 == 0) ? Vec3{0.18f, 0.30f, 0.54f} : Vec3{0.26f, 0.24f, 0.28f};
            kid.torsoStyle = (kid.id % 3 == 0) ? 1u : 0u;
            kid.guardHomePos = homePos;
            kid.stateTimer = randRange(2.0f, 5.5f);
            kid.patrolTarget = {pt.x, pt.z};
            m_peds.push_back(kid);
        };

        // 1) 20 Kids right inside the School classrooms & playing in the sunny School courtyard!
        if (m_city && m_city->school().valid) {
            const auto& sc = m_city->school();
            for (int k = 0; k < 20; ++k) {
                Vec3 pt = sc.kidSpawns[static_cast<size_t>(k) % sc.kidSpawns.size()];
                pt.x += randRange(-1.4f, 1.4f);
                pt.z += randRange(-1.4f, 1.4f);
                pt.y = sc.padY;
                spawnKidAt(pt, sc.courtyardPos);
            }
            // Iconic bright Yellow School Bus parked neatly at the School curb!
            Vec3 busPos{sc.courtyardPos.x + 10.5f, sc.padY, sc.courtyardPos.z + 11.5f};
            busPos.y = std::max(0.15f, m_city->getGroundHeight(busPos.x, busPos.z));
            Vehicle bus{};
            bus.id = g_aux.nextEntityId++;
            bus.pos = busPos;
            bus.prevPos = busPos;
            bus.yaw = HALF_PI;
            bus.prevYaw = HALF_PI;
            bus.bodyMesh = MeshID::SemiBoxTruckBody;
            bus.bodyColor = {1.00f, 0.80f, 0.08f}; // School-bus yellow!
            bus.health = getVehicleProfile(bus.bodyMesh).maxHealth;
            bus.isTruck = true;
            bus.occupiedByAI = false;
            m_vehicles.push_back(bus);
        }
        // 2) 12 Kids playing in Emerald Central Park + 14 Kids visiting Zoo, Amusement Park & Residential Houses!
        if (m_city) {
            const Vec3 parkC = m_city->centralParkCenter();
            for (int k = 0; k < 12; ++k) {
                float px = parkC.x + randRange(-26.0f, 26.0f);
                float pz = parkC.z + randRange(-26.0f, 26.0f);
                spawnKidAt({px, std::max(0.15f, m_city->getGroundHeight(px, pz)), pz}, parkC);
            }
            const Vec3 zooC = m_city->zooCenter();
            for (int k = 0; k < 6; ++k) {
                float zx = zooC.x + randRange(-22.0f, 22.0f);
                float zz = zooC.z + randRange(-22.0f, 22.0f);
                spawnKidAt({zx, std::max(0.15f, m_city->getGroundHeight(zx, zz)), zz}, zooC);
            }
            const auto& houses = m_city->houses();
            for (size_t k = 0; k < 8 && k < houses.size(); ++k) {
                const auto& h = houses[(k * 11) % houses.size()];
                Vec3 hp = h.doorPos + forwardFromYaw(h.yaw) * 2.5f;
                hp.y = std::max(0.15f, m_city->getGroundHeight(hp.x, hp.z));
                spawnKidAt(hp, h.center);
            }
        }
    }

    // ---- 17. 6 Underground Secret Base Command Technicians & Scientists ----
    if (m_city && m_city->undergroundBase().valid) {
        const auto& ub = m_city->undergroundBase();
        const std::array<Vec2, 6> staffOffs = {{
            {-8.0f, -6.0f}, { 6.0f, -6.0f}, {-8.0f,  6.0f},
            { 6.0f,  6.0f}, {-16.0f, 0.0f}, {11.0f, -2.0f}
        }};
        for (int s = 0; s < 6; ++s) {
            Vec3 sp{ub.baseCenter.x + staffOffs[static_cast<size_t>(s)].x,
                    ub.baseFloorY + 0.16f,
                    ub.baseCenter.z + staffOffs[static_cast<size_t>(s)].y};
            Pedestrian tech{};
            tech.id = g_aux.nextEntityId++;
            tech.pos = sp;
            tech.prevPos = sp;
            tech.yaw = randRange(-PI, PI);
            tech.prevYaw = tech.yaw;
            tech.walkPhase = randRange(0.0f, TWO_PI);
            tech.prevWalkPhase = tech.walkPhase;
            tech.alive = true;
            configurePedAppearance(tech, false);
            tech.isBaseStaff = true;
            tech.isCop = false;
            tech.isGuard = false;
            tech.shirtColor = (s % 2 == 0) ? Vec3{0.92f, 0.95f, 0.98f} : Vec3{0.14f, 0.24f, 0.34f};
            tech.pantsColor = {0.12f, 0.14f, 0.18f};
            tech.torsoStyle = 1u;
            tech.guardHomePos = ub.baseCenter;
            tech.stateTimer = randRange(2.5f, 6.0f);
            tech.patrolTarget = {sp.x, sp.z};
            m_peds.push_back(tech);
        }
    }

    // ---- 18. 34 Building- & Tree-Climbing City Sloths (Downtown Skyscrapers, Park Trees, School, Zoo & Trails!) ----
    if (m_city) {
        const std::array<Vec2, 14> slothAnchors = {{
            {   8.0f,   22.0f}, // Downtown right near spawn!
            { -22.0f,  -12.0f}, // Downtown Main Ave
            {  26.0f,  -26.0f}, // Downtown Skyscraper Row East
            { -32.0f,   28.0f}, // Downtown Skyscraper Row West
            {  44.0f,  -40.0f}, // Midtown East Plaza
            {-136.0f,  -62.0f}, // Emerald Central Park
            {-152.0f,  -84.0f}, // Emerald Central Park West Lawn
            {-116.0f, -265.0f}, // Whispering Pines Forest Edge Trees
            { 384.0f,  488.0f}, // Suburban Island Academy School Courtyard
            { -36.0f, -152.0f}, // Grand Royal Hotel Plaza
            {  36.0f, -152.0f}, // General Hospital Plaza
            { 228.0f,  -92.0f}, // Zoo South Entrance
            {-245.0f,  515.0f}, // Beachfront Amusement Park
            { -72.0f,   76.0f}  // South Downtown Boulevard
        }};
        const auto& trees = m_city->squirrelSpawns();
        const auto& bldgs = m_city->destructibleBuildings();
        for (int sl = 0; sl < 34; ++sl) {
            const Vec2& anc = slothAnchors[static_cast<size_t>(sl) % slothAnchors.size()];
            Vec2 sxz{anc.x + randRange(-14.0f, 14.0f), anc.y + randRange(-14.0f, 14.0f)};
            float sy = std::max(0.15f, m_city->getGroundHeight(sxz.x, sxz.y));
            m_city->resolveCircleCollision(sxz, 0.65f, sy, 1.0f);
            if (m_city->isWater(sxz.x, sxz.y)) continue;
            sy = std::max(0.15f, m_city->getGroundHeight(sxz.x, sxz.y));

            Animal sloth{};
            sloth.id = g_aux.nextEntityId++;
            sloth.species = AnimalSpecies::Sloth;
            sloth.pos = {sxz.x, sy, sxz.y};
            sloth.prevPos = sloth.pos;
            sloth.homePos = sloth.pos;
            sloth.roamRadius = 48.0f; // Free city-block wandering & climbing range!
            sloth.yaw = randRange(-PI, PI);
            sloth.prevYaw = sloth.yaw;
            sloth.walkPhase = randRange(0.0f, TWO_PI);
            sloth.prevWalkPhase = sloth.walkPhase;
            sloth.scale = randRange(0.95f, 1.25f);
            sloth.tint = (sl % 3 == 0) ? Vec3{1.05f, 0.98f, 0.92f} : ((sl % 3 == 1) ? Vec3{0.92f, 0.90f, 0.88f} : Vec3{1.00f, 0.94f, 0.86f});
            sloth.targetXZ = {sxz.x + randRange(-12.0f, 12.0f), sxz.y + randRange(-12.0f, 12.0f)};
            sloth.stateTimer = randRange(2.0f, 6.0f);
            sloth.climbCooldown = randRange(0.5f, 4.0f);
            sloth.inZoo = false;
            sloth.isPet = false;

            // Start ~60% of city sloths ALREADY climbing a nearby building facade or tree trunk so players spot them right away!
            if (sl % 5 != 0) {
                const bool preferTree = (sl % 2 == 1);
                bool attached = false;
                if (preferTree && !trees.empty()) {
                    float bestD2 = 44.0f * 44.0f;
                    int bestTi = -1;
                    for (size_t ti = 0; ti < trees.size(); ++ti) {
                        const float d2 = distanceSqXZ(sloth.pos, trees[ti].treePos);
                        if (d2 < bestD2 && trees[ti].trunkHeight > 2.2f) {
                            bestD2 = d2;
                            bestTi = static_cast<int>(ti);
                        }
                    }
                    if (bestTi >= 0) {
                        const auto& tr = trees[static_cast<size_t>(bestTi)];
                        const float ang = randRange(0.0f, TWO_PI);
                        sloth.climbState = 1;
                        sloth.climbIsBuilding = false;
                        sloth.climbDestructibleIdx = -1;
                        sloth.climbAnchor = tr.treePos;
                        sloth.climbNormalXZ = {std::cos(ang), std::sin(ang)};
                        sloth.climbRadius = tr.trunkRadius;
                        sloth.climbMaxH = std::max(2.6f, tr.trunkHeight * 0.96f);
                        sloth.climbH = randRange(0.9f, sloth.climbMaxH * 0.72f);
                        sloth.climbTargetH = randRange(sloth.climbMaxH * 0.65f, sloth.climbMaxH);
                        sloth.climbPitch = -HALF_PI * 0.88f;
                        sloth.prevClimbPitch = sloth.climbPitch;
                        const float rad = sloth.climbRadius + 0.22f * sloth.scale;
                        sloth.pos = {tr.treePos.x + sloth.climbNormalXZ.x * rad, tr.treePos.y + sloth.climbH, tr.treePos.z + sloth.climbNormalXZ.y * rad};
                        sloth.prevPos = sloth.pos;
                        sloth.yaw = yawFromDirXZ(-sloth.climbNormalXZ.x, -sloth.climbNormalXZ.y);
                        sloth.prevYaw = sloth.yaw;
                        sloth.homePos = tr.treePos;
                        attached = true;
                    }
                }
                if (!attached && !bldgs.empty()) {
                    float bestD2 = 52.0f * 52.0f;
                    int bestBi = -1;
                    for (size_t bi = 0; bi < bldgs.size(); ++bi) {
                        if (bldgs[bi].state != 0 || bldgs[bi].scale.y < 6.0f) continue;
                        const float d2 = distanceSqXZ(sloth.pos, bldgs[bi].center);
                        if (d2 < bestD2) {
                            bestD2 = d2;
                            bestBi = static_cast<int>(bi);
                        }
                    }
                    if (bestBi >= 0) {
                        const auto& db = bldgs[static_cast<size_t>(bestBi)];
                        const float halfX = db.scale.x * 0.485f;
                        const float halfZ = db.scale.z * 0.485f;
                        const int side = sl & 3;
                        const float along = randRange(-0.52f, 0.52f);
                        float lx = 0.0f, lz = 0.0f, lnx = 0.0f, lnz = 0.0f;
                        if (side == 0)      { lx =  halfX; lz = along * halfZ; lnx =  1.0f; lnz =  0.0f; }
                        else if (side == 1) { lx = -halfX; lz = along * halfZ; lnx = -1.0f; lnz =  0.0f; }
                        else if (side == 2) { lx = along * halfX; lz =  halfZ; lnx =  0.0f; lnz =  1.0f; }
                        else                { lx = along * halfX; lz = -halfZ; lnx =  0.0f; lnz = -1.0f; }
                        const float cY = std::cos(db.yaw), sY = std::sin(db.yaw);
                        const float wx = db.center.x + lx * cY + lz * sY;
                        const float wz = db.center.z - lx * sY + lz * cY;
                        const Vec2 wn{lnx * cY + lnz * sY, -lnx * sY + lnz * cY};
                        sloth.climbState = 1;
                        sloth.climbIsBuilding = true;
                        sloth.climbDestructibleIdx = static_cast<int32_t>(bestBi);
                        sloth.climbAnchor = {wx, db.center.y, wz};
                        sloth.climbNormalXZ = wn;
                        sloth.climbRadius = 0.0f;
                        sloth.climbMaxH = std::min(34.0f, std::max(4.0f, db.scale.y * 0.86f));
                        sloth.climbH = randRange(1.4f, std::min(sloth.climbMaxH * 0.65f, 14.0f));
                        sloth.climbTargetH = randRange(std::max(3.2f, sloth.climbMaxH * 0.55f), sloth.climbMaxH);
                        sloth.climbPitch = -HALF_PI * 0.88f;
                        sloth.prevClimbPitch = sloth.climbPitch;
                        const float wallOff = 0.28f * sloth.scale;
                        sloth.pos = {wx + wn.x * wallOff, db.center.y + sloth.climbH, wz + wn.y * wallOff};
                        sloth.prevPos = sloth.pos;
                        sloth.yaw = yawFromDirXZ(-wn.x, -wn.y);
                        sloth.prevYaw = sloth.yaw;
                        sloth.homePos = sloth.climbAnchor;
                    }
                }
            }
            m_animals.push_back(sloth);
        }
    }

    // ---- 19. Roosting & Swooping Cave Bats in ALL Sea Caves & the Forest Edge Dragon Cave! ----
    if (m_city) {
        auto spawnBatColony = [&](const Vec3& caveCenter, float floorY, float halfW, float halfD, float ceilingClear, int count) {
            for (int bi = 0; bi < count; ++bi) {
                CaveBat bat{};
                bat.id = g_aux.nextEntityId++;
                bat.caveCenter = caveCenter;
                bat.caveHalfW = std::max(3.5f, halfW * 0.72f);
                bat.caveHalfD = std::max(3.5f, halfD * 0.72f);
                bat.caveFloorY = floorY;
                bat.caveCeilingY = floorY + ceilingClear;
                const float rx = randRange(-bat.caveHalfW * 0.75f, bat.caveHalfW * 0.75f);
                const float rz = randRange(-bat.caveHalfD * 0.75f, bat.caveHalfD * 0.75f);
                bat.roostPos = {caveCenter.x + rx, bat.caveCeilingY - randRange(0.25f, 0.95f), caveCenter.z + rz};
                bat.orbitAngle = randRange(0.0f, TWO_PI);
                bat.orbitSpeed = (bi % 2 == 0 ? 1.0f : -1.0f) * randRange(1.25f, 2.35f);
                bat.orbitRadius = randRange(2.0f, std::min(bat.caveHalfW, bat.caveHalfD) * 0.85f);
                bat.heightPhase = randRange(0.0f, TWO_PI);
                bat.scale = randRange(0.78f, 1.18f);
                bat.roosting = (bi % 5 < 2); // 40% hanging upside-down on cave ceiling, 60% actively swooping!
                if (bat.roosting) {
                    bat.pos = bat.roostPos;
                    bat.yaw = randRange(-PI, PI);
                    bat.pitch = 0.0f;
                    bat.roll = PI; // Upside-down roosting posture!
                    bat.flapAmp = 0.0f;
                    bat.stateTimer = randRange(6.0f, 18.0f);
                } else {
                    const float fy = lerpf(floorY + 2.4f, bat.caveCeilingY - 1.2f, rand01());
                    bat.pos = {caveCenter.x + std::cos(bat.orbitAngle) * bat.orbitRadius, fy,
                               caveCenter.z + std::sin(bat.orbitAngle) * bat.orbitRadius};
                    bat.yaw = bat.orbitAngle + (bat.orbitSpeed > 0.0f ? HALF_PI : -HALF_PI);
                    bat.flapAmp = 0.90f;
                    bat.stateTimer = randRange(10.0f, 24.0f);
                }
                bat.prevPos = bat.pos;
                bat.prevYaw = bat.yaw;
                bat.prevPitch = bat.pitch;
                bat.prevRoll = bat.roll;
                bat.flapPhase = randRange(0.0f, TWO_PI);
                bat.prevFlapPhase = bat.flapPhase;
                bat.prevFlapAmp = bat.flapAmp;
                bat.tint = (bi % 3 == 0) ? Vec3{0.92f, 0.88f, 0.95f} : ((bi % 3 == 1) ? Vec3{1.05f, 0.96f, 0.90f} : Vec3{0.82f, 0.84f, 0.90f});
                m_caveBats.push_back(bat);
            }
        };

        for (const auto& sc : m_city->seaCaves()) {
            spawnBatColony(sc.center, sc.floorY, sc.halfW, sc.halfD, 7.2f, 14);
        }
        if (m_city->dragonCave().valid) {
            const auto& dc = m_city->dragonCave();
            spawnBatColony(dc.center, dc.floorY, dc.halfW, dc.halfD, 13.5f, 26);
        }
        if (m_city->waterDragonCave().valid) {
            const auto& wc = m_city->waterDragonCave();
            spawnBatColony(wc.center, wc.floorY, wc.halfW, wc.halfD, 13.5f, 22);
        }
    }

    // ---- 20. Nocturnal Graveyard Zombies (Crawl Out of Tombstones at Night, Burn Away in Daylight!) & Floating Ghosts ----
    if (m_city && m_city->graveyard().valid) {
        const auto& gy = m_city->graveyard();
        const auto& tombs = gy.tombstonePositions;
        const int zombieCount = std::min<int>(20, static_cast<int>(tombs.size()));
        const std::array<Vec3, 4> zombieSkins = {{
            {0.42f, 0.54f, 0.36f}, // Mossy undead olive-green
            {0.48f, 0.52f, 0.44f}, // Pale grave-ashen grey-green
            {0.38f, 0.48f, 0.34f}, // Deep decayed sage
            {0.50f, 0.56f, 0.40f}  // Sickly chartreuse pallor
        }};
        const std::array<Vec3, 4> graveClothes = {{
            {0.18f, 0.20f, 0.19f}, {0.22f, 0.19f, 0.16f}, {0.16f, 0.18f, 0.22f}, {0.24f, 0.22f, 0.20f}
        }};
        for (int zi = 0; zi < zombieCount; ++zi) {
            const size_t tIdx = (static_cast<size_t>(zi) * 2u) % tombs.size();
            const Vec3& tomb = tombs[tIdx];
            // Emerge right in front of each gravestone (+Z South side)
            const Vec3 graveSpot{tomb.x, tomb.y, tomb.z + 0.72f};
            GraveyardZombie z{};
            z.id = g_aux.nextEntityId++;
            z.gravePos = graveSpot;
            z.pos = {graveSpot.x, graveSpot.y - 1.55f, graveSpot.z};
            z.prevPos = z.pos;
            z.targetXZ = {graveSpot.x, graveSpot.z + 2.5f};
            z.yaw = randRange(-0.4f, 0.4f);
            z.prevYaw = z.yaw;
            z.walkPhase = randRange(0.0f, TWO_PI);
            z.prevWalkPhase = z.walkPhase;
            z.emergeDelay = 0.25f + static_cast<float>(zi) * 0.28f;
            z.heightScale = randRange(0.92f, 1.08f);
            z.health = 65.0f;
            z.state = 0; // Dormant underground during day; crawls out at night!
            z.skinColor = zombieSkins[static_cast<size_t>(zi) % zombieSkins.size()];
            z.shirtColor = graveClothes[static_cast<size_t>(zi) % graveClothes.size()];
            z.pantsColor = graveClothes[static_cast<size_t>(zi + 1) % graveClothes.size()] * 0.85f;
            z.hairColor = {0.14f, 0.15f, 0.13f};
            z.hairStyle = static_cast<uint8_t>(zi % 2);
            z.torsoStyle = static_cast<uint8_t>(zi % 2);
            m_zombies.push_back(z);
        }

        // 12 Ethereal Graveyard Ghosts gliding above the tombstones, mausoleums & iron walkways at night!
        for (int gi = 0; gi < 12; ++gi) {
            GraveyardGhost g{};
            g.id = g_aux.nextEntityId++;
            const float ang = (static_cast<float>(gi) / 12.0f) * TWO_PI;
            const float rHome = randRange(4.0f, 26.0f);
            const float hx = gy.center.x + std::cos(ang) * rHome;
            const float hz = gy.center.z + std::sin(ang) * (rHome * 0.82f);
            const float hy = m_city->getGroundHeight(hx, hz);
            g.homePos = {hx, hy, hz};
            g.orbitAngle = randRange(0.0f, TWO_PI);
            g.orbitSpeed = (gi % 2 == 0 ? 1.0f : -1.0f) * randRange(0.24f, 0.48f);
            g.orbitRadius = randRange(5.5f, 14.5f);
            g.hoverBaseY = randRange(1.25f, 3.65f);
            g.bobPhase = randRange(0.0f, TWO_PI);
            g.pos = {hx + std::cos(g.orbitAngle) * g.orbitRadius, hy + g.hoverBaseY, hz + std::sin(g.orbitAngle) * g.orbitRadius};
            g.prevPos = g.pos;
            g.yaw = g.orbitAngle + (g.orbitSpeed > 0.0f ? HALF_PI : -HALF_PI);
            g.prevYaw = g.yaw;
            g.alpha = 0.0f;
            g.prevAlpha = 0.0f;
            g.scale = randRange(0.92f, 1.24f);
            g.tint = (gi % 3 == 0) ? Vec3{0.70f, 0.96f, 1.00f}
                   : ((gi % 3 == 1) ? Vec3{0.62f, 1.00f, 0.88f} : Vec3{0.82f, 0.88f, 1.00f});
            m_ghosts.push_back(g);
        }
    }

    // ---- 16. Opt-In Mini-Game Service Vehicles & Grand Royal Hotel/Casino Staff + Guests ----
    if (m_city && m_city->deliveryDepot().valid) {
        const auto& depot = m_city->deliveryDepot();
        Vec2 vxz{depot.vanSpawnPos.x, depot.vanSpawnPos.z};
        float gy = std::max(0.15f, m_city->getGroundHeight(vxz.x, vxz.y));
        m_city->resolveCircleCollision(vxz, 2.7f, gy, 2.0f);
        gy = std::max(0.15f, m_city->getGroundHeight(vxz.x, vxz.y));

        Vehicle deliveryTruck{};
        deliveryTruck.id = g_aux.nextEntityId++;
        deliveryTruck.pos = {vxz.x, gy, vxz.y};
        deliveryTruck.prevPos = deliveryTruck.pos;
        deliveryTruck.yaw = depot.vanYaw;
        deliveryTruck.prevYaw = deliveryTruck.yaw;
        deliveryTruck.bodyMesh = MeshID::PickupTruckBody;
        deliveryTruck.bodyColor = {0.96f, 0.64f, 0.10f}; // Bright amber Express Delivery pickup!
        deliveryTruck.health = getVehicleProfile(MeshID::PickupTruckBody).maxHealth;
        deliveryTruck.occupiedByAI = false;
        deliveryTruck.playerControlled = false;
        m_vehicles.push_back(deliveryTruck);
    }

    if (m_city && m_city->zooRanger().valid) {
        const auto& ranger = m_city->zooRanger();
        Vec2 sxz{ranger.suvSpawnPos.x, ranger.suvSpawnPos.z};
        float gy = std::max(0.15f, m_city->getGroundHeight(sxz.x, sxz.y));
        m_city->resolveCircleCollision(sxz, 2.5f, gy, 1.9f);
        gy = std::max(0.15f, m_city->getGroundHeight(sxz.x, sxz.y));

        Vehicle rangerSuv{};
        rangerSuv.id = g_aux.nextEntityId++;
        rangerSuv.pos = {sxz.x, gy, sxz.y};
        rangerSuv.prevPos = rangerSuv.pos;
        rangerSuv.yaw = ranger.suvYaw;
        rangerSuv.prevYaw = rangerSuv.yaw;
        rangerSuv.bodyMesh = MeshID::SUVBody;
        rangerSuv.bodyColor = {0.18f, 0.54f, 0.24f}; // Forest green Zoo Ranger SUV!
        rangerSuv.health = getVehicleProfile(MeshID::SUVBody).maxHealth;
        rangerSuv.occupiedByAI = false;
        rangerSuv.playerControlled = false;
        m_vehicles.push_back(rangerSuv);
    }

    if (m_city && m_city->hotelCasino().valid) {
        const auto& hc = m_city->hotelCasino();
        const Vec3 hcFwd = forwardFromYaw(hc.facingYaw);
        const Vec3 hcRight = rightFromYaw(hc.facingYaw);

        // 2 Casino Dealers stationed right behind the Blackjack & Roulette tables
        const std::array<Vec3, 2> tablePositions = {{hc.blackjackPos, hc.roulettePos}};
        for (int d = 0; d < 2; ++d) {
            Vec3 dPos = tablePositions[static_cast<size_t>(d)] - hcFwd * 1.45f;
            Vec2 dxz{dPos.x, dPos.z};
            m_city->resolveCircleCollision(dxz, 0.45f, hc.padY, 1.8f);
            dPos = {dxz.x, hc.padY, dxz.y};

            Pedestrian dealer{};
            dealer.id = g_aux.nextEntityId++;
            dealer.pos = dPos;
            dealer.prevPos = dPos;
            dealer.yaw = hc.facingYaw;
            dealer.prevYaw = dealer.yaw;
            dealer.alive = true;
            configurePedAppearance(dealer, false);
            dealer.isBarPatron = true;
            dealer.isCop = false;
            dealer.isGuard = false;
            dealer.guardHomePos = tablePositions[static_cast<size_t>(d)];
            dealer.shirtColor = (d == 0) ? Vec3{0.10f, 0.10f, 0.12f} : Vec3{0.52f, 0.08f, 0.14f}; // Tuxedo black / crimson dealer vest
            dealer.pantsColor = {0.08f, 0.08f, 0.10f};
            dealer.torsoStyle = 1; // Formal jacket/vest
            dealer.hairStyle = (d == 0) ? 0u : 1u;
            dealer.stateTimer = randRange(2.0f, 5.0f);
            dealer.patrolTarget = {dPos.x, dPos.z};
            m_peds.push_back(dealer);
        }

        // 10 Classy Hotel & Casino Guests in formal dark, gold & crimson evening attire (total 12 with dealers!)
        static constexpr std::array<Vec3, 6> kFormalJacketPalette = {{
            {0.10f, 0.10f, 0.13f}, // Midnight tuxedo black
            {0.58f, 0.10f, 0.16f}, // Velvet crimson
            {0.78f, 0.62f, 0.20f}, // Champagne gold
            {0.12f, 0.16f, 0.30f}, // Royal evening navy
            {0.34f, 0.08f, 0.20f}, // Deep burgundy wine
            {0.20f, 0.18f, 0.16f}  // Charcoal silk
        }};
        for (int g = 0; g < 10; ++g) {
            Vec3 gPos{};
            if (!hc.guestSpawns.empty()) {
                gPos = hc.guestSpawns[static_cast<size_t>(g) % hc.guestSpawns.size()];
                if (static_cast<size_t>(g) >= hc.guestSpawns.size()) {
                    gPos.x += randRange(-1.8f, 1.8f);
                    gPos.z += randRange(-1.8f, 1.8f);
                }
            } else {
                const float ang = (TWO_PI * static_cast<float>(g)) / 10.0f;
                const float rad = randRange(2.8f, 9.5f);
                gPos = hc.center + hcRight * (std::cos(ang) * rad) + hcFwd * (std::sin(ang) * rad * 0.72f);
            }
            Vec2 gxz{gPos.x, gPos.z};
            m_city->resolveCircleCollision(gxz, 0.50f, hc.padY, 1.8f);
            gPos = {gxz.x, hc.padY, gxz.y};

            Pedestrian guest{};
            guest.id = g_aux.nextEntityId++;
            guest.pos = gPos;
            guest.prevPos = gPos;
            guest.yaw = yawFromDirXZ(hc.center.x - gPos.x, hc.center.z - gPos.z);
            guest.prevYaw = guest.yaw;
            guest.walkPhase = randRange(0.0f, TWO_PI);
            guest.prevWalkPhase = guest.walkPhase;
            guest.alive = true;
            configurePedAppearance(guest, false);
            guest.isBarPatron = true;
            guest.isCop = false;
            guest.isGuard = false;
            guest.guardHomePos = hc.center;
            guest.shirtColor = kFormalJacketPalette[static_cast<size_t>(g) % kFormalJacketPalette.size()];
            guest.pantsColor = (g % 3 == 0) ? Vec3{0.14f, 0.12f, 0.10f} : Vec3{0.08f, 0.09f, 0.12f};
            guest.torsoStyle = 1; // Formal jacket/evening wear
            guest.hairStyle = (g % 2 == 0) ? 0u : 1u;
            guest.stateTimer = randRange(2.5f, 6.5f);
            guest.patrolTarget = {gPos.x, gPos.z};
            m_peds.push_back(guest);
        }
    }
}

// ============================================================================
// GameWorld::rebuildDynamicSpatialGrids
// ============================================================================
void GameWorld::rebuildDynamicSpatialGrids() {
    m_vehGrid.clear(m_vehicles.size());
    for (size_t i = 0; i < m_vehicles.size(); ++i) {
        m_vehGrid.insert(static_cast<int32_t>(i), m_vehicles[i].pos.x, m_vehicles[i].pos.z);
    }
    m_pedGrid.clear(m_peds.size());
    for (size_t i = 0; i < m_peds.size(); ++i) {
        const auto& p = m_peds[i];
        if (!p.inAmbulance && (p.alive || p.ragdolled)) {
            m_pedGrid.insert(static_cast<int32_t>(i), p.pos.x, p.pos.z);
        }
    }
}

// ============================================================================
// GameWorld::update
// ============================================================================
void GameWorld::update(float dt, const InputState& input, GraphicsSettings& gfx) {
    dt = clampf(dt, 0.0001f, 0.05f);
    m_simTime += dt;
    ++m_frameCounter;

    // Save previous positions/yaws/animParams for accurate TAA motion vectors
    m_playerPrevPos = m_playerPos;
    m_playerPrevYaw = m_playerYaw;
    m_playerPrevWalkPhase = m_playerWalkPhase;
    m_playerPrevStrideAmp = m_playerStrideAmp;
    for (auto& v : m_vehicles) {
        v.prevPos = v.pos;
        v.prevYaw = v.yaw;
    }
    for (auto& p : m_peds) {
        p.prevPos = p.pos;
        p.prevYaw = p.yaw;
        p.prevWalkPhase = p.walkPhase;
        p.prevStrideAmp = p.strideAmp;
        p.prevRagBlend = p.ragBlend;
        p.prevRagFlailPhase = p.ragFlailPhase;
        p.prevRagFlailAmp = p.ragFlailAmp;
    }
    for (auto& a : m_animals) {
        a.prevPos = a.pos;
        a.prevYaw = a.yaw;
        a.prevWalkPhase = a.walkPhase;
        a.prevStrideAmp = a.strideAmp;
        a.prevGrazePitch = a.grazePitch;
        a.prevClimbPitch = a.climbPitch;
    }
    for (auto& ea : m_escapedAnimals) {
        ea.prevPos = ea.pos;
        ea.prevYaw = ea.yaw;
        ea.prevWalkPhase = ea.walkPhase;
        ea.prevStrideAmp = ea.strideAmp;
    }
    for (auto& b : m_birds) {
        b.prevPos = b.pos;
        b.prevYaw = b.yaw;
        b.prevPitch = b.pitch;
        b.prevRoll = b.roll;
        b.prevFlapPhase = b.flapPhase;
        b.prevFlapAmp = b.flapAmp;
    }
    for (auto& bat : m_caveBats) {
        bat.prevPos = bat.pos;
        bat.prevYaw = bat.yaw;
        bat.prevPitch = bat.pitch;
        bat.prevRoll = bat.roll;
        bat.prevFlapPhase = bat.flapPhase;
        bat.prevFlapAmp = bat.flapAmp;
    }
    for (auto& z : m_zombies) {
        z.prevPos = z.pos;
        z.prevYaw = z.yaw;
        z.prevWalkPhase = z.walkPhase;
        z.prevStrideAmp = z.strideAmp;
    }
    for (auto& g : m_ghosts) {
        g.prevPos = g.pos;
        g.prevYaw = g.yaw;
        g.prevAlpha = g.alpha;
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
    toggleFlag(VK_F3,  gfx.enableCSM,              "4096x4 SDSM Cascaded Shadows");
    toggleFlag(VK_F5,  gfx.enableSSAO,             "32-Bit VBAO Ambient Occlusion");
    toggleFlag(VK_F6,  gfx.enableSSR,              "Screen-Space Reflections (SSR)");
    toggleFlag(VK_F7,  gfx.enableTAA,              "Temporal Anti-Aliasing (TAA)");
    toggleFlag(VK_F8,  gfx.enableVolumetricClouds, "SIGGRAPH Volumetric Clouds");
    toggleFlag(VK_F9,  gfx.enableVolumetricFog,    "Volumetric Fog & God Rays");
    toggleFlag(VK_F10, gfx.enableWater,            "Simulated Gerstner Water");
    toggleFlag(VK_F11, gfx.enableLensFlare,        "Anamorphic Lens Flare & Glare");
    toggleFlag('T',    gfx.autoCycleTime,          "Auto Time-of-Day Cycle");

    // F4 cycles Dynamic Weather Presets (Clear -> Partly Cloudy -> Coastal Fog -> Rainstorm)
    if (input.wasPressed(VK_F4)) {
        const uint32_t count = static_cast<uint32_t>(WeatherType::Count);
        const uint32_t step  = input.isDown(VK_SHIFT) ? (count - 1u) : 1u;
        gfx.weather = static_cast<WeatherType>((static_cast<uint32_t>(gfx.weather) + step) % count);
        static const char* kWeatherBanners[4] = {
            "WEATHER  |  CLEAR SKIES (HIGH-RES CUMULUS & CIRRUS)",
            "WEATHER  |  PARTLY CLOUDY (TOWERING CUMULUS)",
            "WEATHER  |  FOGGY (COASTAL MARINE FOG & MIST)",
            "WEATHER  |  RAINY (STORM CLOUDS, PUDDLES & WETNESS)"
        };
        m_hud.statusBanner = kWeatherBanners[static_cast<uint32_t>(gfx.weather) % 4u];
        m_bannerTimer = 3.2f;
    }

    // Smoothly drive Weather Simulation: clouds, fog density, rain intensity, wind, wetness accumulation & lightning
    {
        float tgtCov = 0.54f, tgtFog = 0.0011f, tgtRain = 0.0f, tgtFogBoost = 0.0f;
        float tgtWet = 0.0f, tgtCloudType = 0.65f, tgtWindX = 8.5f, tgtWindZ = -4.2f;
        switch (gfx.weather) {
        case WeatherType::Clear:
            tgtCov = 0.34f; tgtFog = 0.00070f; tgtRain = 0.0f; tgtFogBoost = 0.0f;
            tgtWet = 0.0f;  tgtCloudType = 0.58f; tgtWindX = 6.0f; tgtWindZ = -3.0f;
            break;
        case WeatherType::PartlyCloudy:
            tgtCov = 0.56f; tgtFog = 0.00115f; tgtRain = 0.0f; tgtFogBoost = 0.0f;
            tgtWet = 0.0f;  tgtCloudType = 0.72f; tgtWindX = 9.0f; tgtWindZ = -4.5f;
            break;
        case WeatherType::Foggy:
            tgtCov = 0.74f; tgtFog = 0.00860f; tgtRain = 0.0f; tgtFogBoost = 1.0f;
            tgtWet = 0.24f; tgtCloudType = 0.22f; tgtWindX = 4.5f; tgtWindZ = -2.0f;
            break;
        case WeatherType::Rainy:
        default:
            tgtCov = 0.90f; tgtFog = 0.00440f; tgtRain = 1.0f; tgtFogBoost = 0.55f;
            tgtWet = 1.0f;  tgtCloudType = 0.92f; tgtWindX = 19.0f; tgtWindZ = -11.5f;
            break;
        }
        const float wRate = clampf(dt * 0.75f, 0.0f, 1.0f);
        gfx.cloudCoverage   = lerpf(gfx.cloudCoverage,   tgtCov,       wRate);
        gfx.fogDensity      = lerpf(gfx.fogDensity,      tgtFog,       wRate);
        gfx.rainIntensity   = lerpf(gfx.rainIntensity,   tgtRain,      clampf(dt * 0.95f, 0.0f, 1.0f));
        gfx.fogWeatherBoost = lerpf(gfx.fogWeatherBoost, tgtFogBoost,  wRate);
        gfx.cloudTypeBias   = lerpf(gfx.cloudTypeBias,   tgtCloudType, wRate);
        gfx.windSpeedX      = lerpf(gfx.windSpeedX,      tgtWindX,     wRate);
        gfx.windSpeedZ      = lerpf(gfx.windSpeedZ,      tgtWindZ,     wRate);

        // Physical surface wetness accumulation (~7.5x slower: ~25s steady rain to soak city, ~2m to dry!)
        const float wetRate = (tgtWet > gfx.wetness) ? (0.020f + 0.020f * gfx.rainIntensity) : 0.008f;
        if (gfx.wetness < tgtWet) {
            gfx.wetness = std::min(tgtWet, gfx.wetness + wetRate * dt);
        } else {
            gfx.wetness = std::max(tgtWet, gfx.wetness - wetRate * dt);
        }

        // Cache live weather & rain intensity for living-city beach & umbrella AI
        g_aux.cachedRainIntensity = gfx.rainIntensity;
        g_aux.cachedWeather = gfx.weather;

        // Periodic Storm Lightning + Distant Rolling Thunder during Rainy weather!
        if (gfx.rainIntensity > 0.65f) {
            m_lightningCooldown -= dt;
            if (m_lightningCooldown <= 0.0f) {
                m_lightningTimer = 0.42f;
                m_lightningCooldown = randRange(7.5f, 16.5f);
                if (m_audio) {
                    m_audio->playThunder(randRange(0.75f, 1.15f));
                }
            }
        }
        if (m_lightningTimer > 0.0f) {
            m_lightningTimer = std::max(0.0f, m_lightningTimer - dt);
            float p = m_lightningTimer / 0.42f;
            // Authentic double-flicker sheet lightning envelope
            float pulseA = std::exp(-std::pow((p - 0.85f) * 9.0f, 2.0f));
            float pulseB = std::exp(-std::pow((p - 0.35f) * 7.0f, 2.0f)) * 0.72f;
            gfx.lightningFlash = clampf((pulseA + pulseB) * gfx.rainIntensity, 0.0f, 1.0f);
        } else {
            gfx.lightningFlash = 0.0f;
        }

        // Spawn dense camera-centered thicker slanted 3D rain streaks & foreground surface splash crowns!
        if (gfx.rainIntensity > 0.05f) {
            m_rainAccum += dt * (540.0f * gfx.rainIntensity);
            int spawnCount = std::min(static_cast<int>(m_rainAccum), 36);
            m_rainAccum -= static_cast<float>(spawnCount);
            const Vec3 rainVel{gfx.windSpeedX * 0.08f, -25.0f, gfx.windSpeedZ * 0.08f};
            for (int r = 0; r < spawnCount; ++r) {
                float ang = randRange(0.0f, TWO_PI);
                float rad = std::sqrt(rand01()) * 27.0f + 1.8f;
                Vec3 rp{
                    m_camera.position.x + std::cos(ang) * rad + m_camera.forward.x * 7.5f,
                    m_camera.position.y + randRange(3.5f, 18.5f),
                    m_camera.position.z + std::sin(ang) * rad + m_camera.forward.z * 7.5f
                };
                if (m_city && (m_city->isUnderRoofOrBridge(rp.x, rp.y, rp.z) ||
                               m_city->isUnderRoofOrBridge(rp.x, m_camera.position.y, rp.z))) {
                    continue;
                }
                spawnParticle(
                    rp,
                    rainVel,
                    {0.84f, 0.91f, 1.00f, randRange(0.36f, 0.62f) * gfx.rainIntensity},
                    randRange(0.50f, 0.85f),
                    randRange(0.55f, 0.95f),
                    3.0f // Type 3: Crisp near-vertical 3D falling rain streak
                );
            }

            // Spawn crisp foreground surface rain splats across streets, sidewalks, bridges & water!
            m_splatAccum += dt * (110.0f * gfx.rainIntensity);
            int splatCount = std::min(static_cast<int>(m_splatAccum), 10);
            m_splatAccum -= static_cast<float>(splatCount);
            for (int s = 0; s < splatCount; ++s) {
                float ang = randRange(0.0f, TWO_PI);
                float rad = std::sqrt(rand01()) * 20.0f + 1.5f;
                float sx = m_camera.position.x + std::cos(ang) * rad + m_camera.forward.x * 7.0f;
                float sz = m_camera.position.z + std::sin(ang) * rad + m_camera.forward.z * 7.0f;
                float sy = CityWorld::GROUND_LEVEL;
                if (m_city) {
                    if (!m_city->sampleSupportSurface(sx, sz, m_camera.position.y + 1.5f, sy)) {
                        sy = sampleOceanWaveHeight(sx, sz, m_simTime);
                    }
                    if (m_city->isUnderRoofOrBridge(sx, sy + 0.15f, sz)) {
                        continue;
                    }
                }
                spawnParticle(
                    {sx, sy + 0.04f, sz},
                    {0.0f, randRange(0.75f, 1.35f), 0.0f},
                    {0.88f, 0.94f, 1.00f, randRange(0.50f, 0.80f) * gfx.rainIntensity},
                    randRange(0.045f, 0.075f),
                    randRange(0.11f, 0.19f),
                    4.0f // Type 4: Small bouncing ground micro-droplet splash!
                );
            }
        }
    }

    // F12 opens/closes the Interactive Debug View Dropdown Menu (mouse click OR Up/Down/Wheel + Enter; Backspace resets)
    const bool debugHeaderVisible = gfx.showDebugOverlay || gfx.debugMenuOpen || gfx.debugViewMode > 0;
    const DebugDropdownLayout ddLayout = DebugDropdownLayout::compute(
        static_cast<float>(std::max(1u, input.viewportWidth)),
        static_cast<float>(std::max(1u, input.viewportHeight)));

    // Global World Reset Hotkey: [Ctrl+R] or [Home] restores the entire open world immediately!
    if ((input.isDown(VK_CONTROL) && input.wasPressed('R')) || input.wasPressed(VK_HOME)) {
        gfx.worldResetRequested = true;
        gfx.debugMenuOpen = false;
        gfx.debugMenuHover = -1;
        gfx.resetButtonHover = false;
    }

    // Track hover & clicks on the top-bar [RESET WORLD] button and the [F12] dropdown menu
    const bool hoverTopReset = debugHeaderVisible && !input.cursorLocked && ddLayout.hitResetBtn(input.mouseX(), input.mouseY());
    const bool hoverMenuReset = gfx.debugMenuOpen && ddLayout.hitMenuResetBtn(input.mouseX(), input.mouseY());
    gfx.resetButtonHover = hoverTopReset || hoverMenuReset;

    if (input.wasPressed(VK_F12)) {
        gfx.debugMenuOpen = !gfx.debugMenuOpen;
        gfx.debugMenuHover = gfx.debugMenuOpen ? gfx.debugViewMode : -1;
    }

    if (gfx.debugMenuOpen) {
        const int hoverRow = ddLayout.hitRowIndex(input.mouseX(), input.mouseY());
        if (hoverRow >= 0) {
            gfx.debugMenuHover = hoverRow;
        } else if (hoverMenuReset) {
            gfx.debugMenuHover = -1;
        }
        // Keyboard Up/Down & Mouse Wheel navigate and live-preview views immediately
        int stepDir = 0;
        if (input.wasPressed(VK_DOWN) || input.mouseWheel() < -0.1f) stepDir = 1;
        else if (input.wasPressed(VK_UP) || input.mouseWheel() > 0.1f) stepDir = -1;
        if (stepDir != 0) {
            gfx.debugViewMode = (gfx.debugViewMode + DEBUG_VIEW_COUNT + stepDir) % DEBUG_VIEW_COUNT;
            gfx.debugMenuHover = gfx.debugViewMode;
        }
        if (input.wasPressed(VK_RETURN)) {
            if (gfx.debugMenuHover >= 0 && gfx.debugMenuHover < DEBUG_VIEW_COUNT) {
                gfx.debugViewMode = gfx.debugMenuHover;
            }
            gfx.debugMenuOpen = false;
            m_hud.statusBanner = std::string("DEBUG VIEW  |  ") + getDebugViewLabel(gfx.debugViewMode);
            m_bannerTimer = 2.6f;
        } else if (input.mousePressed(0)) {
            if (hoverMenuReset || hoverTopReset) {
                gfx.worldResetRequested = true;
                gfx.debugMenuOpen = false;
                gfx.debugMenuHover = -1;
            } else if (hoverRow >= 0) {
                gfx.debugViewMode = hoverRow;
                gfx.debugMenuOpen = false;
                m_hud.statusBanner = std::string("DEBUG VIEW  |  ") + getDebugViewLabel(gfx.debugViewMode);
                m_bannerTimer = 2.6f;
            } else if (ddLayout.hitHeader(input.mouseX(), input.mouseY()) || !ddLayout.hitList(input.mouseX(), input.mouseY())) {
                gfx.debugMenuOpen = false;
            }
        }
    } else {
        gfx.debugMenuHover = -1;
        // When cursor is unlocked (e.g. via Esc), clicking [RESET WORLD] resets immediately, or clicking DEBUG opens the menu
        if (!input.cursorLocked && debugHeaderVisible && input.mousePressed(0)) {
            if (ddLayout.hitResetBtn(input.mouseX(), input.mouseY())) {
                gfx.worldResetRequested = true;
            } else if (ddLayout.hitHeader(input.mouseX(), input.mouseY())) {
                gfx.debugMenuOpen = true;
                gfx.debugMenuHover = gfx.debugViewMode;
            }
        }
    }

    // Z cycles World Wireframe Modes: Off -> Pure Wireframe -> Dark Magenta Overlay
    if (input.wasPressed('Z')) {
        const uint32_t count = static_cast<uint32_t>(WireframeMode::Count);
        const uint32_t step  = input.isDown(VK_SHIFT) ? (count - 1u) : 1u;
        gfx.wireframeMode = static_cast<WireframeMode>((static_cast<uint32_t>(gfx.wireframeMode) + step) % count);
        static const char* kWireBanners[3] = {
            "WIREFRAME  |  OFF (NORMAL SHADED VIEW)",
            "WIREFRAME  |  MODE 1: PURE WIREFRAME WORLD",
            "WIREFRAME  |  MODE 2: DARK MAGENTA OVERLAY"
        };
        m_hud.statusBanner = kWireBanners[static_cast<uint32_t>(gfx.wireframeMode) % 3u];
        m_bannerTimer = 3.0f;
    }

    if (input.wasPressed(VK_BACK) && (gfx.debugViewMode != 0 || gfx.wireframeMode != WireframeMode::Off || gfx.debugMenuOpen)) {
        gfx.debugViewMode = 0;
        gfx.debugMenuOpen = false;
        gfx.debugMenuHover = -1;
        gfx.wireframeMode = WireframeMode::Off;
        m_hud.statusBanner = "VIEW RESET  |  FINAL SHADED OUTPUT";
        m_bannerTimer = 2.0f;
    }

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

    // Debug Fly Mode (Free-Cam / Noclip) toggle on [N] (disabled while seated at a casino table)
    if (m_casinoActiveGame == 0 && input.wasPressed('N')) {
        m_debugFlyMode = !m_debugFlyMode;
        if (m_debugFlyMode) {
            if (m_activeRideType >= 0) {
                m_activeRideType = -1;
                m_rideSpeedMs = 0.0f;
            }
            if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
                m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].playerControlled = false;
                m_activeVehicleIdx = -1;
            }
            m_activeAnimalIdx = -1;
            m_animalJumpVel = 0.0f;
            m_animalJumpOffset = 0.0f;
            m_prevAnimalJumpOffset = 0.0f;
            // Start seamlessly from exact current camera position so the viewpoint never jumps!
            m_playerPos = m_camera.position - Vec3{0.0f, 1.62f, 0.0f};
            m_playerPrevPos = m_playerPos;
            m_playerVel = {0.0f, 0.0f, 0.0f};
            g_aux.playerSwimming = false;
            m_playerGrounded = false;
            m_hud.statusBanner = "DEBUG FLY MODE: ON  |  [WASD] FLY  [SPACE/CTRL] UP/DOWN  [SHIFT/ALT] FAST/SLOW  [WHEEL] SPEED  [N] EXIT";
            m_bannerTimer = 5.0f;
        } else {
            // Safely clamp player above ground/water when exiting noclip so player never falls under terrain
            if (m_city) {
                float surfY = CityWorld::GROUND_LEVEL;
                if (m_city->sampleSupportSurface(m_playerPos.x, m_playerPos.z, m_playerPos.y + 4.0f, surfY)) {
                    if (m_playerPos.y < surfY) m_playerPos.y = surfY + 0.10f;
                } else {
                    float gh = m_city->getGroundHeight(m_playerPos.x, m_playerPos.z);
                    if (m_playerPos.y < gh) m_playerPos.y = gh + 0.10f;
                }
            }
            m_playerPrevPos = m_playerPos;
            m_playerVel = {0.0f, 0.0f, 0.0f};
            m_hud.statusBanner = "DEBUG FLY MODE: OFF";
            m_bannerTimer = 2.2f;
        }
    }

    // Enter / Exit nearest vehicle, boat, rideable Giraffe/Elephant, or fairground ride (disabled while in Debug Fly Mode or seated at a Casino Table)
    bool exitedRideThisFrame = false;
    if (m_casinoActiveGame == 0 && !m_debugFlyMode) {
        if (m_activeRideType >= 0) {
            if (input.wasPressed('F') || input.wasPressed('E')) {
                exitFairgroundRide(true);
                exitedRideThisFrame = true;
            }
        } else if (m_activeAnimalIdx >= 0) {
            if (input.wasPressed('F')) {
                tryMountOrDismountAnimal();
            }
        } else if (input.wasPressed('F')) {
            const int prevVeh = m_activeVehicleIdx;
            tryEnterOrExitVehicle();
            if (prevVeh < 0 && m_activeVehicleIdx < 0) {
                if (!tryMountOrDismountAnimal()) {
                    tryBoardOrExitFairgroundRide();
                }
            }
        }
    }

    // Rebuild per-frame 64x64 flat spatial hash for dynamic vehicles & pedestrians
    rebuildDynamicSpatialGrids();

    // ---- Player Movement / Casino Table Session / Debug Fly / Fairground Ride / Vehicle / Boat Control ----
    g_aux.playerBraking = false;
    g_aux.playerBoosting = false;

    const bool casinoSessionActive = (m_casinoActiveGame != 0);
    if (casinoSessionActive) {
        m_playerVel = {0.0f, 0.0f, 0.0f};
        m_playerStrideAmp = 0.0f;
        updateCasinoSession(dt, gfx.debugMenuOpen ? InputState{} : input);
    } else if (m_debugFlyMode) {
        updateDebugFly(dt, gfx.debugMenuOpen ? InputState{} : input);
    } else if (m_activeRideType >= 0) {
        // Seated safely on an active fairground ride — updateAmusementPark(dt) drives exact seat pose & velocity!
        m_playerStrideAmp = 0.0f;
        g_aux.playerSwimming = false;
    } else if (m_activeAnimalIdx >= 0 && m_activeAnimalIdx < static_cast<int>(m_animals.size())) {
        updateMountedAnimal(dt, gfx.debugMenuOpen ? InputState{} : input);
    } else if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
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
            } else if (veh.isTank) {
                updateTankPhysics(veh, dt, throttle, steer, gfx.debugMenuOpen ? InputState{} : input);
            } else if (veh.isDragon) {
                updateDragonPhysics(veh, dt, gfx.debugMenuOpen ? InputState{} : input);
            } else if (veh.isJet) {
                updateJetPhysics(veh, dt, gfx.debugMenuOpen ? InputState{} : input);
            } else if (veh.isHeli) {
                updateHeliPhysics(veh, dt, gfx.debugMenuOpen ? InputState{} : input);
            } else {
                g_aux.playerBraking = (throttle < -0.1f && veh.speed > 1.5f) || handbrake;
                g_aux.playerBoosting = boost && (throttle > 0.2f);
                updateVehiclePhysics(veh, dt, throttle, steer, handbrake, boost);
            }

            // Keep player anchored to vehicle seat (only if still inside — flooded auto-exit or jet ejection clears m_activeVehicleIdx!)
            if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
                const Vehicle& curVeh = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
                float seatY = curVeh.isDragon ? 3.05f : (curVeh.isHeli ? 1.55f : (curVeh.isJet ? 1.85f : (curVeh.isTank ? 1.95f : (curVeh.isBoat ? 0.85f : (curVeh.bodyMesh == MeshID::SemiBoxTruckBody ? 1.55f : 0.78f)))));
                m_playerPos = curVeh.pos + Vec3{0.0f, seatY, 0.0f};
                m_playerVel = curVeh.vel;
                m_playerYaw = curVeh.isTank ? curVeh.turretYaw : curVeh.yaw;
                m_playerStrideAmp = 0.0f;
                g_aux.playerSwimming = false;
            }
        }
    } else {
        updatePlayerOnFoot(dt, input);
    }

    // ---- Store Heists & Robberies, Opt-In Mini-Games, Fairground Rides, Destructibles, City AI, EMS Ambulances, Pedestrians, Animals, Police Chase, Gunplay & Particles ----
    g_aux.rideInteractPrompt.clear();
    if (casinoSessionActive) {
        InputState emptyInput{};
        updateStoreRobberies(dt, emptyInput);
        g_aux.miniGameInteractPrompt.clear();
    } else if (m_activeRideType >= 0) {
        InputState emptyInput{};
        updateStoreRobberies(dt, emptyInput);
        g_aux.miniGameInteractPrompt.clear();
    } else {
        updateStoreRobberies(dt, gfx.debugMenuOpen ? InputState{} : input);
        updateMiniGames(dt, gfx.debugMenuOpen ? InputState{} : input);
        // Check fairground ride boarding on [E] when on foot and no store/mini-game prompt is active
        if (m_activeVehicleIdx < 0 && !m_debugFlyMode &&
            g_aux.storeInteractPrompt.empty() && g_aux.miniGameInteractPrompt.empty()) {
            Vec3 boardPos{};
            float rideDist = 0.0f;
            const int nearRide = findNearestFairgroundRide(boardPos, rideDist);
            if (nearRide >= 0) {
                static const char* kRideNames[4] = {
                    "GIANT FERRIS WHEEL",
                    "SPINNING GRAND CAROUSEL",
                    "CYCLONE ROLLER COASTER",
                    "SKY-DROP FREEFALL TOWER"
                };
                g_aux.rideInteractPrompt = std::string("[E] / [F] RIDE ") + kRideNames[nearRide];
                if (!exitedRideThisFrame && !gfx.debugMenuOpen && input.wasPressed('E')) {
                    tryBoardOrExitFairgroundRide();
                }
            }
        }
    }
    updateDestructibles(dt);
    updateTrafficAI(dt);
    updateAmbulanceSystem(dt);
    updatePedestrians(dt);
    updateAnimals(dt);
    updateBirds(dt);
    updateCaveBats(dt);
    updateGraveyardSupernatural(dt, gfx.timeOfDay);
    updateSquirrels(dt);
    updateBeeHives(dt);
    updateFish(dt);
    updateParkElevator(dt, (casinoSessionActive || m_debugFlyMode || gfx.debugMenuOpen) ? InputState{} : input);
    updateAutomaticDoors(dt);
    updateAmusementPark(dt);
    updatePirateEggAndKaiju(dt, (casinoSessionActive || m_debugFlyMode || gfx.debugMenuOpen) ? InputState{} : input);
    updatePirateChestAndGhostShip(dt, (casinoSessionActive || m_debugFlyMode || gfx.debugMenuOpen) ? InputState{} : input);
    updateWildDragons(dt);
    updateVolcanoAndEruptions(dt);
    updateVolcanoGemAndLavaMonster(dt, (casinoSessionActive || m_debugFlyMode || gfx.debugMenuOpen) ? InputState{} : input);
    updateDesertPyramidAndMummy(dt, (casinoSessionActive || m_debugFlyMode || gfx.debugMenuOpen) ? InputState{} : input);
    updateSnowIslandAndYeti(dt, (casinoSessionActive || m_debugFlyMode || gfx.debugMenuOpen) ? InputState{} : input);
    updatePoliceSystem(dt);
    rebuildDynamicSpatialGrids();
    if (!casinoSessionActive && m_casinoActiveGame == 0 && m_activeRideType < 0) {
        if (gfx.debugMenuOpen) {
            InputState uiSuppressedInput{};
            uiSuppressedInput.cursorLocked = false;
            updateWeaponsAndProjectiles(dt, uiSuppressedInput);
        } else {
            updateWeaponsAndProjectiles(dt, input);
        }
    }
    updateParticles(dt);

    // Check player respawn if health depleted
    if (m_hud.health <= 0.0f) {
        if (m_casinoActiveGame != 0) closeCasinoGame();
        if (m_activeRideType >= 0) {
            m_activeRideType = -1;
            m_rideSpeedMs = 0.0f;
        }
        if (m_deliveryActive) cancelDeliveryMiniGame(nullptr);
        if (m_zooRescueActive) cancelZooRescueMiniGame(nullptr);
        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].playerControlled = false;
            m_activeVehicleIdx = -1;
        }
        m_activeAnimalIdx = -1;
        m_animalJumpVel = 0.0f;
        m_animalJumpOffset = 0.0f;
        m_prevAnimalJumpOffset = 0.0f;
        m_activeRobberyStoreIdx = -1;
        m_robberyProgress = 0.0f;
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
        m_policeStationAlerted = false;
        m_policeSwarmRemaining = 0;
        for (auto& bh : m_beeHives) { bh.angry = false; bh.swarmTimer = 0.0f; }
        for (auto& v : m_vehicles) {
            if (v.isPolice) v.sirenOn = false;
        }
        m_hud.statusBanner = "WASTED  -  RESPAWNED AT DOWNTOWN MEDICAL";
        m_bannerTimer = 4.0f;
    }

    // ---- Camera Update ----
    updateCamera(dt, input);

    // ---- Real-time 3D Spatial Audio, Acoustic Zones, Biome Beds & Living Wildlife Soundscape ----
    if (m_audio) {
        const float safeDt = std::max(dt, 0.001f);
        Vec3 camVel = (m_prevCamPos.lengthSq() > 1e-4f) ? ((m_camera.position - m_prevCamPos) * (1.0f / safeDt)) : Vec3{0.0f, 0.0f, 0.0f};
        if (camVel.lengthSq() > 160.0f * 160.0f) camVel = {0.0f, 0.0f, 0.0f}; // ignore teleports
        m_prevCamPos = m_camera.position;

        // 1. Determine real-time AcousticZone (Underwater, Underground, SeaCave, IndoorRoom, DowntownCanyon, OpenOutdoor)
        AcousticZone zone = AcousticZone::OpenOutdoor;
        bool inCave = false;
        bool inCasino = false;
        bool inIndoor = false;
        const Vec3 camP = m_camera.position;
        if (m_city) {
            const float waterH = sampleOceanWaveHeight(camP.x, camP.z, m_simTime);
            const bool isWaterCol = m_city->isWater(camP.x, camP.z);
            if (m_city->isInsideUndergroundBase(camP)) {
                zone = AcousticZone::Underground;
                inCave = true;
                inIndoor = true;
            } else if (isWaterCol && camP.y < waterH - 0.15f) {
                zone = AcousticZone::Underwater;
            } else {
                for (const auto& sc : m_city->seaCaves()) {
                    if (distanceXZ(camP, sc.center) < std::max(sc.halfW, sc.halfD) * 0.95f &&
                        camP.y >= sc.floorY - 1.5f && camP.y <= sc.floorY + 11.0f) {
                        inCave = true;
                        inIndoor = true;
                        zone = AcousticZone::SeaCave;
                        break;
                    }
                }
                if (!inIndoor && m_city->hotelCasino().valid) {
                    const auto& hc = m_city->hotelCasino();
                    if (std::abs(camP.x - hc.center.x) < hc.halfW * 0.94f &&
                        std::abs(camP.z - hc.center.z) < hc.halfD * 0.94f &&
                        camP.y >= hc.padY - 0.5f && camP.y <= hc.padY + 12.5f) {
                        inCasino = true;
                        inIndoor = true;
                        zone = AcousticZone::IndoorRoom;
                    }
                }
                if (!inIndoor) {
                    for (const auto& eb : m_city->enterableBuildings()) {
                        if (std::abs(camP.x - eb.center.x) < eb.interiorHalfW + 1.2f &&
                            std::abs(camP.z - eb.center.z) < eb.interiorHalfD + 1.2f &&
                            camP.y >= eb.floorY - 1.0f && camP.y <= eb.floorY + 9.0f) {
                            inIndoor = true;
                            zone = AcousticZone::IndoorRoom;
                            break;
                        }
                    }
                }
                if (!inIndoor) {
                    for (const auto& h : m_city->houses()) {
                        if (distanceXZ(camP, h.center) < std::max(h.halfW, h.halfD) * 0.95f &&
                            camP.y >= h.floorY - 0.8f && camP.y <= h.floorY + 4.5f) {
                            inIndoor = true;
                            zone = AcousticZone::IndoorRoom;
                            break;
                        }
                    }
                }
                if (!inIndoor && m_city->getDistrict(camP.x, camP.z) == DistrictType::Downtown) {
                    zone = AcousticZone::DowntownCanyon;
                }
            }
        }
        m_audio->updateListener(camP, m_camera.forward, m_camera.up, camVel, zone);

        // 2. Multi-RPM Vehicle Engine & [H] Realistic Dual-Tone Horn
        m_hornCooldown = std::max(0.0f, m_hornCooldown - dt);
        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            float maxSpd = v.isBoat ? 32.0f : getVehicleProfile(v.bodyMesh).maxFwdSpeed;
            float spdNorm = clampf(std::abs(v.speed) / maxSpd, 0.0f, 1.25f);
            float rpmNorm = 0.14f;
            int engMode = 0;
            if (v.isHeli) {
                engMode = 4;
                rpmNorm = clampf(0.32f + v.throttleLevel * 0.65f + (input.isDown(VK_SPACE) ? 0.22f : 0.0f), 0.28f, 1.22f);
            } else if (v.isJet || v.isDragon) {
                engMode = 3;
                rpmNorm = clampf(0.22f + v.throttleLevel * 0.78f + (input.isDown(VK_SHIFT) ? 0.25f : 0.0f), 0.18f, 1.25f);
            } else if (v.isTank) {
                engMode = 2;
                rpmNorm = clampf(0.18f + spdNorm * 0.65f + ((input.isDown('W') || input.isDown('S') || input.isDown('A') || input.isDown('D')) ? 0.18f : 0.0f), 0.15f, 1.10f);
            } else if (v.isBoat) {
                engMode = 1;
                rpmNorm = clampf(0.15f + spdNorm * 0.85f + (input.isDown('W') ? 0.12f : 0.0f), 0.12f, 1.1f);
            } else {
                float gears = v.isTruck ? 5.2f : 3.8f;
                float gearSaw = fractf(spdNorm * gears);
                float baseRpm = (v.isTruck ? 0.09f : 0.12f) + spdNorm * 0.44f + gearSaw * 0.40f;
                if (g_aux.playerBoosting) baseRpm += 0.22f;
                if (input.isDown('W')) baseRpm += 0.10f;
                rpmNorm = clampf(baseRpm, 0.10f, 1.15f);
                if (input.wasPressed('H') && m_hornCooldown <= 0.0f) {
                    m_audio->playCarHorn(v.pos, 0.90f);
                    m_hornCooldown = 0.65f;
                }
            }
            m_audio->setEngineState(true, rpmNorm, v.isBoat, spdNorm, engMode);
        } else {
            m_audio->setEngineState(false, 0.0f, false, 0.0f, 0);
        }

        // 3. Nearest active 3D Doppler police/EMS siren or blaring store heist alarm
        float bestSirenProx = 0.0f;
        Vec3 bestSirenPos{};
        Vec3 bestSirenVel{};
        bool hasSirenPos = false;
        for (const auto& v : m_vehicles) {
            if ((v.isPolice || v.isAmbulance) && v.sirenOn && !v.wrecked) {
                float d = distance(v.pos, m_playerPos);
                float prox = clampf(1.0f - d / 160.0f, 0.0f, 1.0f);
                if (prox > bestSirenProx) {
                    bestSirenProx = prox;
                    bestSirenPos = v.pos;
                    bestSirenVel = v.vel;
                    hasSirenPos = true;
                }
            }
        }
        if (m_city) {
            const auto& stores = m_city->stores();
            for (size_t i = 0; i < stores.size() && i < m_storeAlarmTimers.size(); ++i) {
                if (m_storeAlarmTimers[i] > 0.0f) {
                    float d = distance(stores[i].alarmPos, m_playerPos);
                    float prox = clampf(1.0f - d / 95.0f, 0.0f, 1.0f) * 0.85f;
                    if (prox > bestSirenProx) {
                        bestSirenProx = prox;
                        bestSirenPos = stores[i].alarmPos;
                        bestSirenVel = {0.0f, 0.0f, 0.0f};
                        hasSirenPos = true;
                    }
                }
            }
        }
        m_audio->setSirenState(bestSirenProx > 0.01f, bestSirenProx, bestSirenPos, bestSirenVel, hasSirenPos);

        // 4. 3D Angry Bee Swarm Buzz proximity audio
        float bestBeeBuzz = 0.0f;
        Vec3 bestBeePos{};
        bool hasBeePos = false;
        for (const auto& bh : m_beeHives) {
            if (bh.angry) {
                float d = distance(bh.swarmPos, m_playerPos);
                float prox = clampf(1.0f - d / 26.0f, 0.0f, 1.0f);
                if (prox > bestBeeBuzz) { bestBeeBuzz = prox; bestBeePos = bh.swarmPos; hasBeePos = true; }
            } else if (bh.intact) {
                float d = distance(bh.hiveCenter, m_playerPos);
                if (d < 8.0f) {
                    float prox = clampf(1.0f - d / 8.0f, 0.0f, 1.0f) * 0.25f;
                    if (prox > bestBeeBuzz) { bestBeeBuzz = prox; bestBeePos = bh.hiveCenter; hasBeePos = true; }
                }
            }
        }
        m_audio->setBeeBuzzState(bestBeeBuzz, bestBeePos, hasBeePos);

        // 5. Crossfading 8-Biome & Weather Stereo Ambient Beds (throttled proximity query)
        m_oceanAudioTimer -= dt;
        if (m_oceanAudioTimer <= 0.0f) {
            m_oceanAudioTimer = 0.20f;
            float oceanProx = 0.0f;
            if (m_city) {
                if (m_city->isWater(m_playerPos.x, m_playerPos.z)) {
                    oceanProx = 1.0f;
                } else {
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
            m_cachedOceanProx = oceanProx;
        }
        AmbientMixState amb{};
        amb.ocean = m_cachedOceanProx;
        amb.rain  = gfx.rainIntensity;
        if (m_city) {
            const DistrictType d = m_city->getDistrict(m_playerPos.x, m_playerPos.z);
            if (d == DistrictType::Downtown || d == DistrictType::Midtown || d == DistrictType::IndustrialDocks || d == DistrictType::Hospital) {
                amb.downtown = 0.85f;
            } else if (d == DistrictType::ResidentialHills || d == DistrictType::HarborMarina) {
                amb.downtown = 0.35f;
            }
            if (d == DistrictType::PineForest || d == DistrictType::CentralPark || d == DistrictType::Zoo) {
                amb.forest = (d == DistrictType::PineForest) ? 1.0f : 0.72f;
            }
            if (inCasino) {
                amb.casino = 1.0f;
            } else if (m_city->hotelCasino().valid) {
                float dh = distanceXZ(m_playerPos, m_city->hotelCasino().doorPos);
                amb.casino = clampf(1.0f - dh / 24.0f, 0.0f, 1.0f) * 0.45f;
            }
            if (m_city->amusementPark().valid) {
                float da = distanceXZ(m_playerPos, m_city->amusementPark().center);
                amb.amusement = clampf(1.0f - da / 115.0f, 0.0f, 1.0f);
            }
            if (m_city->graveyard().valid) {
                float dg = distanceXZ(m_playerPos, m_city->graveyard().center);
                const bool isNight = (gfx.timeOfDay < 6.0f || gfx.timeOfDay >= 20.0f);
                amb.graveyard = clampf(1.0f - dg / 78.0f, 0.0f, 1.0f) * (isNight ? 1.0f : 0.42f);
            }
            if (inCave) {
                amb.cave = 1.0f;
            }
        }
        m_audio->setAmbientMix(amb);

        // 6. Living 3D Spatial Wildlife, Dinosaur, Bird, Bat & Dragon Vocalizations!
        m_screamCooldown = std::max(0.0f, m_screamCooldown - dt);
        m_wildlifeAudioTimer -= dt;
        if (m_wildlifeAudioTimer <= 0.0f) {
            m_wildlifeAudioTimer = randRange(2.4f, 5.2f);
            int bestSpec = -1;
            Vec3 callPos{};
            float bestScore = 0.0f;
            const auto consider = [&](int sp, const Vec3& p, float maxR, float weight) {
                float d = distance(p, m_camera.position);
                if (d < 3.0f || d > maxR) return;
                float sc = (1.0f - d / maxR) * weight * randRange(0.45f, 1.25f);
                if (sc > bestScore) { bestScore = sc; bestSpec = sp; callPos = p; }
            };
            for (const auto& a : m_animals) {
                switch (a.species) {
                    case AnimalSpecies::Lion:              consider(0, a.pos, 110.0f, 1.15f); break;
                    case AnimalSpecies::Tiger:             consider(0, a.pos, 118.0f, 1.22f); break;
                    case AnimalSpecies::Bear:              consider(1, a.pos,  90.0f, 1.00f); break;
                    case AnimalSpecies::Elephant:          consider(2, a.pos, 125.0f, 1.10f); break;
                    case AnimalSpecies::Dog:               consider(3, a.pos,  52.0f, 0.85f); break;
                    case AnimalSpecies::Cat:               consider(4, a.pos,  34.0f, 0.65f); break;
                    case AnimalSpecies::DinoTRex:          consider(8, a.pos, 185.0f, 1.45f); break;
                    case AnimalSpecies::DinoTriceratops:
                    case AnimalSpecies::DinoBrachiosaurus: consider(9, a.pos, 165.0f, 1.20f); break;
                    default: break;
                }
            }
            for (const auto& b : m_birds) {
                consider(b.isPigeon ? 6 : 5, b.pos, b.isPigeon ? 32.0f : 95.0f, b.isPigeon ? 0.55f : 0.72f);
            }
            for (const auto& cb : m_caveBats) {
                consider(7, cb.pos, 48.0f, 0.95f);
            }
            for (const auto& v : m_vehicles) {
                if (v.isDragon && !v.wrecked) consider(10, v.pos, 180.0f, 1.35f);
            }
            if (bestSpec >= 0) {
                m_audio->playAnimalCall(bestSpec, callPos, clampf(0.55f + bestScore * 0.45f, 0.45f, 1.15f));
            }
        }
    }

    // ---- Update Interact Prompt (Active Ride > Store Robbery > Opt-In Mini-Games/Casino/Animal Capture > Fairground Ride > Vehicle Entry) ----
    m_hud.interactPrompt.clear();
    if (m_casinoActiveGame == 0 && !m_debugFlyMode) {
        if (m_activeRideType >= 0) {
            static const char* kRideNames[4] = {
                "GIANT FERRIS WHEEL",
                "SPINNING GRAND CAROUSEL",
                "CYCLONE ROLLER COASTER",
                "SKY-DROP FREEFALL TOWER"
            };
            std::string suffix;
            if (m_activeRideType == 3) {
                static const char* kDropPhases[5] = {
                    " [BUCKLING IN]", " [HOISTING UP!]", " [APEX HOLD!]", " [FREEFALL!!]", " [MAGNETIC BRAKE]"
                };
                suffix = kDropPhases[m_dropTowerPhase % 5u];
            }
            m_hud.interactPrompt = std::string("RIDING ") + kRideNames[m_activeRideType % 4] + suffix +
                                   "  |  [V] 1ST/3RD POV  |  [E]/[F] EXIT RIDE";
        } else if (m_activeAnimalIdx >= 0 && m_activeAnimalIdx < static_cast<int>(m_animals.size())) {
            const AnimalSpecies sp = m_animals[static_cast<size_t>(m_activeAnimalIdx)].species;
            if (sp == AnimalSpecies::DinoTRex) {
                m_hud.interactPrompt = "RIDING TYRANNOSAURUS REX  |  [SHIFT] PREDATOR SPRINT  |  [SPACE] SEISMIC STOMP  |  [V] POV  |  [F] DISMOUNT";
            } else if (sp == AnimalSpecies::DinoTriceratops) {
                m_hud.interactPrompt = "RIDING TRICERATOPS  |  [SHIFT] ARMORED CHARGE  |  [SPACE] HORN RAM  |  [V] POV  |  [F] DISMOUNT";
            } else if (sp == AnimalSpecies::DinoBrachiosaurus) {
                m_hud.interactPrompt = "RIDING BRACHIOSAURUS  |  [SHIFT] TITAN STRIDE  |  [SPACE] QUAKE STOMP  |  [V] POV  |  [F] DISMOUNT";
            } else if (sp == AnimalSpecies::Elephant) {
                m_hud.interactPrompt = "RIDING GIANT ELEPHANT  |  [SHIFT] STAMPEDE  |  [SPACE] STOMP  |  [V] POV  |  [F] DISMOUNT";
            } else if (sp == AnimalSpecies::Tiger) {
                m_hud.interactPrompt = "RIDING BENGAL TIGER  |  [SHIFT] PREDATOR SPRINT  |  [SPACE] POUNCE LEAP  |  [V] POV  |  [F] DISMOUNT";
            } else if (sp == AnimalSpecies::Sloth) {
                const bool climbing = (m_animals[static_cast<size_t>(m_activeAnimalIdx)].climbState > 0);
                m_hud.interactPrompt = climbing
                    ? "CLIMBING ON SLOTH  |  [W/S] CLIMB UP/DN  |  [A/D] SHIMMY / CIRCLE  |  [SHIFT] FAST  |  [SPACE] RELEASE  |  [F] DISMOUNT"
                    : "RIDING SLOTH  |  [W] WALK INTO BUILDING/TREE TO CLIMB  |  [SPACE] GRAB WALL/TREE  |  [SHIFT] FAST  |  [F] DISMOUNT";
            } else {
                m_hud.interactPrompt = "RIDING TOWERING GIRAFFE  |  [SHIFT] GALLOP  |  [SPACE] HOP  |  [V] POV  |  [F] DISMOUNT";
            }
        } else if (!g_aux.kaijuEggPrompt.empty()) {
            m_hud.interactPrompt = g_aux.kaijuEggPrompt;
        } else if (!g_aux.pirateChestPrompt.empty()) {
            m_hud.interactPrompt = g_aux.pirateChestPrompt;
        } else if (!g_aux.volcanoGemPrompt.empty()) {
            m_hud.interactPrompt = g_aux.volcanoGemPrompt;
        } else if (!g_aux.pyramidPrompt.empty()) {
            m_hud.interactPrompt = g_aux.pyramidPrompt;
        } else if (!g_aux.snowDiamondPrompt.empty()) {
            m_hud.interactPrompt = g_aux.snowDiamondPrompt;
        } else if (m_activeVehicleIdx < 0 && !g_aux.storeInteractPrompt.empty()) {
            m_hud.interactPrompt = g_aux.storeInteractPrompt;
        } else if (!g_aux.miniGameInteractPrompt.empty()) {
            m_hud.interactPrompt = g_aux.miniGameInteractPrompt;
        } else if (m_activeVehicleIdx < 0 && !g_aux.rideInteractPrompt.empty()) {
            m_hud.interactPrompt = g_aux.rideInteractPrompt;
        } else if (m_activeVehicleIdx < 0) {
            float bestDist = kInteractRadius + 4.5f;
            int bestIdx = -1;
            for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
                const Vehicle& v = m_vehicles[static_cast<size_t>(i)];
                if (v.wrecked) continue;
                float maxR = kInteractRadius + ((v.isJet || v.isHeli || v.isDragon) ? 4.8f : (v.isTank ? 2.5f : (v.isTruck ? 1.5f : 0.0f)));
                float d = distanceXZ(v.pos, m_playerPos);
                if (d < maxR && d < bestDist) {
                    bestDist = d;
                    bestIdx = i;
                }
            }
            if (bestIdx >= 0) {
                const Vehicle& v = m_vehicles[static_cast<size_t>(bestIdx)];
                if (v.isDragon) {
                    m_hud.interactPrompt = v.isWaterDragon
                        ? "Press [F] to Mount Sea Water Dragon (Land/Sea/Air + Lightning)"
                        : "Press [F] to Mount Fire Dragon (Land/Sea/Air + Fireballs)";
                } else if (v.isHeli) {
                    m_hud.interactPrompt = "Press [F] to Pilot AH-64 Attack Chopper (Bombs)";
                } else if (v.isJet) {
                    m_hud.interactPrompt = "Press [F] to Pilot F-22 Strike Jet";
                } else if (v.isBoat) {
                    m_hud.interactPrompt = v.isPolice
                        ? "Press [F] to Board Harbor Patrol Boat"
                        : "Press [F] to Board Speedboat";
                } else if (v.isPolice) {
                    m_hud.interactPrompt = "Press [F] to Hijack Police Cruiser";
                } else {
                    const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
                    m_hud.interactPrompt = std::string("Press [F] to Drive ") + prof.displayName;
                }
            } else {
                float aDist = 0.0f;
                const int nearAnimal = findNearestRideableAnimal(aDist);
                if (nearAnimal >= 0) {
                    const AnimalSpecies sp = m_animals[static_cast<size_t>(nearAnimal)].species;
                    if (sp == AnimalSpecies::DinoTRex) {
                        m_hud.interactPrompt = "Press [F] to Ride Tyrannosaurus Rex (Apex Predator)";
                    } else if (sp == AnimalSpecies::DinoTriceratops) {
                        m_hud.interactPrompt = "Press [F] to Ride Triceratops (Armored Horn Charge)";
                    } else if (sp == AnimalSpecies::DinoBrachiosaurus) {
                        m_hud.interactPrompt = "Press [F] to Ride Brachiosaurus (Towering Sauropod)";
                    } else if (sp == AnimalSpecies::Elephant) {
                        m_hud.interactPrompt = "Press [F] to Ride Giant Elephant (Stampede)";
                    } else if (sp == AnimalSpecies::Tiger) {
                        m_hud.interactPrompt = "Press [F] to Ride Bengal Tiger (Forest Predator)";
                    } else if (sp == AnimalSpecies::Sloth) {
                        m_hud.interactPrompt = "Press [F] to Ride Climbing Sloth (Climb Buildings & Trees!)";
                    } else {
                        m_hud.interactPrompt = "Press [F] to Ride Towering Giraffe (Gallop)";
                    }
                }
            }
        }
    }

    // Boat & Swimming Dragon wake data for GPU water shader (xy = XZ, zw = velocity XZ)
    m_boatWakeData = {0.0f, 0.0f, 0.0f, 0.0f};
    if (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat) {
        const Vehicle& b = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_boatWakeData = {b.pos.x, b.pos.z, b.vel.x, b.vel.z};
    } else if (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isDragon &&
               m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].dragonMoveMode == 1) {
        const Vehicle& dr = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_boatWakeData = {dr.pos.x, dr.pos.z, dr.vel.x, dr.vel.z};
    } else if (g_aux.playerSwimming) {
        m_boatWakeData = {m_playerPos.x, m_playerPos.z, m_playerVel.x, m_playerVel.z};
    } else {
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

    // Populate live GPU Ocean Dynamic Height-Field Interactors (boats, swimmer, cars in water, floating ragdolls, splashes/blasts!)
    m_oceanInteractors.clear();
    auto pushInteractor = [&](const Vec3& p, float rad, const Vec3& vel, float strength) {
        if (m_oceanInteractors.size() >= MAX_OCEAN_INTERACTORS) return;
        if (distanceXZ(p, m_camera.position) > 95.0f) return;
        m_oceanInteractors.push_back(GpuOceanInteractor{
            Vec4(p.x, p.y, p.z, rad),
            Vec4(vel.x, vel.y, vel.z, strength)
        });
    };

    // 1. One-frame high-energy water splashes (bullet impacts & explosions in water)
    for (const auto& imp : m_pendingOceanImpulses) {
        if (m_oceanInteractors.size() >= MAX_OCEAN_INTERACTORS) break;
        m_oceanInteractors.push_back(imp);
    }
    m_pendingOceanImpulses.clear();

    // 2. All Boats & Sinking/Splashing Vehicles in Water
    for (const auto& v : m_vehicles) {
        if (v.isBoat && !v.wrecked) {
            float spd = std::sqrt(v.vel.x * v.vel.x + v.vel.z * v.vel.z);
            float str = (spd > 0.45f) ? clampf(0.24f + spd * 0.026f, 0.24f, 0.72f) : 0.18f;
            float rad = v.isPolice ? 2.15f : 1.85f;
            pushInteractor(v.pos, rad, v.vel, str);
        } else if (!v.isBoat && v.pos.y < 0.75f && m_city && m_city->isWater(v.pos.x, v.pos.z)) {
            pushInteractor(v.pos, 1.9f, v.vel, -0.45f);
        }
    }

    // 3. Swimming Player & Colossal Ocean Kaiju Tsunami Displacement!
    if (g_aux.playerSwimming) {
        float spd = std::sqrt(m_playerVel.x * m_playerVel.x + m_playerVel.z * m_playerVel.z);
        pushInteractor(m_playerPos, 0.95f, m_playerVel, (spd > 0.45f) ? 0.38f : 0.18f);
    }
    if (m_kaiju.active && !m_kaiju.defeated && m_kaiju.pos.y < 6.0f) {
        const Vec3 kFwd = forwardFromYaw(m_kaiju.yaw);
        const float kSpd = (m_kaiju.phase == 1) ? 8.0f : 15.0f;
        const Vec3 kVel = kFwd * kSpd;
        if (m_oceanInteractors.size() < MAX_OCEAN_INTERACTORS) {
            m_oceanInteractors.push_back(GpuOceanInteractor{
                Vec4(m_kaiju.pos.x, 0.0f, m_kaiju.pos.z, 18.5f),
                Vec4(kVel.x, -6.5f, kVel.z, (m_kaiju.phase == 1) ? -1.95f : 1.45f)
            });
        }
    }

    // 4. Floating / Splashing Ragdolled Pedestrians, Cops & Playing Beach Swimmers in Ocean Water!
    for (const auto& ped : m_peds) {
        if (ped.inAmbulance) continue;
        if (ped.ragdolled && m_city && m_city->isWater(ped.pos.x, ped.pos.z) && ped.pos.y < 1.2f) {
            pushInteractor(ped.pos, 0.85f, ped.vel, 0.16f);
        } else if (ped.alive && !ped.ragdolled && ped.isSwimmer && m_city && m_city->isWater(ped.pos.x, ped.pos.z)) {
            pushInteractor(ped.pos, 0.80f, ped.vel, 0.22f);
        }
    }

    // ---- Build Render Outputs (Instances, Dynamic Lights, Particles, HUD + Minimap) ----
    buildRenderOutputs(gfx);
}

// ============================================================================
// GameWorld::updateStoreRobberies
// ============================================================================
void GameWorld::updateStoreRobberies(float dt, const InputState& input) {
    g_aux.storeInteractPrompt.clear();
    if (!m_city || m_city->stores().empty()) {
        m_activeRobberyStoreIdx = -1;
        m_robberyProgress = 0.0f;
        return;
    }

    const auto& stores = m_city->stores();
    if (m_storeCooldowns.size() != stores.size()) {
        m_storeCooldowns.assign(stores.size(), 0.0f);
    }
    if (m_storeAlarmTimers.size() != stores.size()) {
        m_storeAlarmTimers.assign(stores.size(), 0.0f);
    }

    // Tick store cooldowns & alarm beacon timers
    for (size_t i = 0; i < stores.size(); ++i) {
        if (m_storeCooldowns[i] > 0.0f) {
            m_storeCooldowns[i] = std::max(0.0f, m_storeCooldowns[i] - dt);
        }
        if (m_storeAlarmTimers[i] > 0.0f) {
            m_storeAlarmTimers[i] = std::max(0.0f, m_storeAlarmTimers[i] - dt);
            // Emit pulsing red alarm glow sparks above storefront
            if (std::sin(m_simTime * 11.5f) > 0.25f && distanceXZ(stores[i].alarmPos, m_camera.position) < 220.0f && rand01() < dt * 16.0f) {
                spawnParticle(
                    stores[i].alarmPos + Vec3{randRange(-0.18f, 0.18f), randRange(-0.12f, 0.18f), randRange(-0.18f, 0.18f)},
                    {randRange(-0.4f, 0.4f), randRange(0.2f, 0.8f), randRange(-0.4f, 0.4f)},
                    {10.0f, 0.35f, 0.22f, 0.95f},
                    randRange(0.55f, 0.95f),
                    0.18f,
                    2.0f
                );
            }
        }
    }

    // Handle active ongoing heist
    if (m_activeRobberyStoreIdx >= 0 && m_activeRobberyStoreIdx < static_cast<int>(stores.size())) {
        const size_t idx = static_cast<size_t>(m_activeRobberyStoreIdx);
        const StoreLocation& st = stores[idx];
        const float dist = distanceXZ(m_playerPos, st.entrancePos);

        if (m_activeVehicleIdx >= 0 || g_aux.playerSwimming || dist > kStoreAbortRadius) {
            m_activeRobberyStoreIdx = -1;
            m_robberyProgress = 0.0f;
            m_hud.statusBanner = "HEIST ABORTED - STAY NEAR " + st.name + " ENTRANCE!";
            m_bannerTimer = 2.6f;
            return;
        }

        float heistDuration = 3.5f;
        if (st.type == StoreType::Bank) heistDuration = 6.0f;
        else if (st.type == StoreType::JewelryStore) heistDuration = 5.0f;

        m_robberyProgress += dt / heistDuration;
        g_aux.lastThreatPos = st.entrancePos;
        g_aux.threatTimer = 6.0f;

        // Subtle loot bag sparkle feedback while cracking vault / cases
        if (rand01() < dt * 14.0f) {
            const bool isJewelry = (st.type == StoreType::JewelryStore);
            spawnParticle(
                st.entrancePos + Vec3{randRange(-0.9f, 0.9f), randRange(0.7f, 1.8f), randRange(-0.9f, 0.9f)},
                {randRange(-1.2f, 1.2f), randRange(1.0f, 2.8f), randRange(-1.2f, 1.2f)},
                isJewelry ? Vec4{4.2f, 6.8f, 9.5f, 0.95f} : Vec4{6.5f, 5.4f, 1.1f, 0.95f},
                randRange(0.14f, 0.28f),
                0.45f,
                1.0f
            );
        }

        const int pct = static_cast<int>(clampf(m_robberyProgress * 100.0f, 0.0f, 100.0f));
        g_aux.storeInteractPrompt = "ROBBING " + st.name + "... " + std::to_string(pct) + "%";

        if (m_robberyProgress >= 1.0f) {
            m_playerCash += st.maxLoot;
            m_hud.score += st.maxLoot / 10;
            m_storeCooldowns[idx] = kStoreCooldownSeconds;
            m_activeRobberyStoreIdx = -1;
            m_robberyProgress = 0.0f;

            // Golden cash & diamond celebration sparkle burst!
            for (int k = 0; k < 36; ++k) {
                const bool diamond = (st.type == StoreType::JewelryStore) && (k % 2 == 0);
                Vec4 col = diamond ? Vec4{4.5f, 7.8f, 10.0f, 1.0f} : Vec4{8.5f, 6.8f, 1.2f, 1.0f};
                spawnParticle(
                    m_playerPos + Vec3{randRange(-0.6f, 0.6f), randRange(0.9f, 1.8f), randRange(-0.6f, 0.6f)},
                    {randRange(-5.5f, 5.5f), randRange(3.2f, 9.5f), randRange(-5.5f, 5.5f)},
                    col,
                    randRange(0.18f, 0.36f),
                    randRange(0.65f, 1.35f),
                    1.0f
                );
            }
            if (m_audio) {
                m_audio->playImpact(1.1f);
            }
            m_hud.statusBanner = "HEIST COMPLETE! +$" + std::to_string(st.maxLoot) + " — ESCAPE THE COPS!";
            m_bannerTimer = 5.0f;
        }
        return;
    }

    // Check if player is on foot near any robbable store entrance
    if (m_activeVehicleIdx >= 0 || g_aux.playerSwimming) {
        return;
    }

    int nearestIdx = -1;
    float nearestDist = kStoreInteractRadius;
    for (size_t i = 0; i < stores.size(); ++i) {
        float d = distanceXZ(m_playerPos, stores[i].entrancePos);
        if (d < nearestDist) {
            nearestDist = d;
            nearestIdx = static_cast<int>(i);
        }
    }

    if (nearestIdx < 0) return;

    const StoreLocation& st = stores[static_cast<size_t>(nearestIdx)];
    if (m_storeCooldowns[static_cast<size_t>(nearestIdx)] > 0.0f) {
        int secs = static_cast<int>(std::ceil(m_storeCooldowns[static_cast<size_t>(nearestIdx)]));
        g_aux.storeInteractPrompt = st.name + " LOCKED DOWN (" + std::to_string(secs) + "s)";
        return;
    }

    g_aux.storeInteractPrompt = "HOLD / PRESS [E] TO ROB " + st.name + " ($" + std::to_string(st.maxLoot) + ")";

    if (input.wasPressed('E') || input.isDown('E')) {
        m_activeRobberyStoreIdx = nearestIdx;
        m_robberyProgress = 0.01f;
        m_storeAlarmTimers[static_cast<size_t>(nearestIdx)] = kStoreAlarmSeconds;

        // Panic nearby pedestrians immediately
        g_aux.lastThreatPos = st.entrancePos;
        g_aux.threatTimer = 10.0f;
        for (auto& ped : m_peds) {
            if (ped.alive && !ped.isCop && distanceXZ(ped.pos, st.entrancePos) < 55.0f) {
                ped.panicked = true;
                ped.stateTimer = randRange(6.0f, 10.0f);
            }
        }

        // Escalate Police Wanted Level to match store.wantedStarsOnRob (Bank=4, Jewelry=3, Store=2)
        static constexpr float kStarTargetHeat[6] = {0.0f, 0.90f, 2.05f, 3.35f, 4.75f, 6.15f};
        const int targetStars = std::clamp(st.wantedStarsOnRob, 1, 5);
        const float targetHeat = kStarTargetHeat[targetStars];
        const char* crimeReason = (st.type == StoreType::Bank)
            ? "ARMED BANK HEIST"
            : (st.type == StoreType::JewelryStore ? "JEWELRY STORE HEIST" : "ARMED ROBBERY");
        float neededHeat = std::max(0.65f, targetHeat - m_wantedHeat);
        addWantedHeat(neededHeat, crimeReason);

        // Only wake up active police pursuit sirens when wanted level reaches 3+ stars!
        if (m_wantedLevel >= 3) {
            m_policeSpawnTimer = 0.80f;
            for (auto& v : m_vehicles) {
                if (v.isPolice && !v.wrecked && !v.playerControlled && v.occupiedByAI) {
                    v.sirenOn = true;
                }
            }
        }
        if (m_audio) {
            m_audio->playImpact(0.85f);
        }
        m_hud.statusBanner = "ALARM TRIGGERED AT " + st.name + "! HOLD POSITION!";
        m_bannerTimer = 3.5f;
    }
}

// ============================================================================
// Opt-In Express Delivery Mini-Game
// ============================================================================
void GameWorld::startDeliveryMiniGame() {
    if (!m_city) return;
    const auto& depot = m_city->deliveryDepot();
    if (depot.dropPoints.empty()) return;

    const int n = static_cast<int>(depot.dropPoints.size());
    std::vector<int> indices(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) indices[static_cast<size_t>(i)] = i;
    for (int i = n - 1; i > 0; --i) {
        const int j = randInt(0, i);
        std::swap(indices[static_cast<size_t>(i)], indices[static_cast<size_t>(j)]);
    }

    m_deliveryTotalDrops = std::min(5, n);
    m_deliveryRoute.assign(indices.begin(), indices.begin() + m_deliveryTotalDrops);
    m_deliveryDropIdx = 0;
    m_deliveryTimer = 65.0f;
    m_deliveryEarnings = 0;
    m_deliveryActive = true;

    const auto& firstDrop = depot.dropPoints[static_cast<size_t>(m_deliveryRoute[0])];
    m_hud.statusBanner = "EXPRESS DELIVERY STARTED! DROP 1/" + std::to_string(m_deliveryTotalDrops) +
                         ": " + firstDrop.label + "  |  [X] CANCEL";
    m_bannerTimer = 4.6f;
    if (m_audio) m_audio->playImpact(0.75f);
}

void GameWorld::cancelDeliveryMiniGame(const char* reason) {
    m_deliveryActive = false;
    m_deliveryDropIdx = 0;
    m_deliveryTimer = 0.0f;
    m_deliveryRoute.clear();
    if (reason && reason[0] != '\0') {
        m_hud.statusBanner = reason;
        m_bannerTimer = 3.5f;
    }
}

// ============================================================================
// Opt-In Escaped Zoo Animal Rescue Mini-Game
// ============================================================================
void GameWorld::startZooRescueMiniGame() {
    if (!m_city) return;
    const auto& ranger = m_city->zooRanger();

    std::vector<Vec3> candidates = ranger.escapePoints;
    if (candidates.size() < 6) {
        // Fallback escape spots around Midtown, Central Park & Zoo avenues if fewer than 6 exist
        const std::array<Vec3, 6> kFallbackSpots = {{
            {180.0f, CityWorld::GROUND_LEVEL, -144.0f},
            {144.0f, CityWorld::GROUND_LEVEL,  -72.0f},
            { 72.0f, CityWorld::GROUND_LEVEL, -108.0f},
            {  0.0f, CityWorld::GROUND_LEVEL,  -72.0f},
            {-72.0f, CityWorld::GROUND_LEVEL,  -36.0f},
            {108.0f, CityWorld::GROUND_LEVEL,   36.0f}
        }};
        for (const auto& fp : kFallbackSpots) {
            if (candidates.size() >= 6) break;
            candidates.push_back(fp);
        }
    }

    const int n = static_cast<int>(candidates.size());
    std::vector<int> idxOrder(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) idxOrder[static_cast<size_t>(i)] = i;
    for (int i = n - 1; i > 0; --i) {
        const int j = randInt(0, i);
        std::swap(idxOrder[static_cast<size_t>(i)], idxOrder[static_cast<size_t>(j)]);
    }

    struct SpeciesSpec {
        AnimalSpecies species;
        const char* label;
        float scale;
        Vec3 tint;
    };
    static constexpr std::array<SpeciesSpec, 6> kEscapeRoster = {{
        {AnimalSpecies::Elephant, "ELEPHANT", 1.08f, {0.96f, 0.96f, 0.98f}},
        {AnimalSpecies::Lion,     "LION",     1.05f, {1.00f, 0.95f, 0.86f}},
        {AnimalSpecies::Giraffe,  "GIRAFFE",  1.04f, {1.00f, 0.96f, 0.88f}},
        {AnimalSpecies::Zebra,    "ZEBRA",    1.05f, {1.00f, 1.00f, 1.00f}},
        {AnimalSpecies::Bear,     "BEAR",     1.06f, {0.94f, 0.90f, 0.86f}},
        {AnimalSpecies::Penguin,  "PENGUIN",  1.22f, {1.00f, 1.00f, 1.00f}}
    }};

    m_escapedAnimals.clear();
    m_escapedAnimals.reserve(6);
    for (int k = 0; k < 6; ++k) {
        const Vec3& rawPos = candidates[static_cast<size_t>(idxOrder[static_cast<size_t>(k % n)])];
        Vec2 xz{rawPos.x, rawPos.z};
        float gy = std::max(0.15f, m_city->getGroundHeight(xz.x, xz.y));
        m_city->resolveCircleCollision(xz, 0.90f, gy, 1.8f);
        if (m_city->isWater(xz.x, xz.y)) {
            xz = {ranger.kioskPos.x + randRange(-25.0f, 25.0f), ranger.kioskPos.z + randRange(-25.0f, 25.0f)};
            m_city->resolveCircleCollision(xz, 0.90f, CityWorld::GROUND_LEVEL, 1.8f);
        }
        gy = std::max(0.15f, m_city->getGroundHeight(xz.x, xz.y));

        const auto& spec = kEscapeRoster[static_cast<size_t>(k)];
        EscapedZooAnimal ea{};
        ea.id = g_aux.nextEntityId++;
        ea.species = spec.species;
        ea.label = spec.label;
        ea.pos = {xz.x, gy, xz.y};
        ea.prevPos = ea.pos;
        ea.yaw = randRange(-PI, PI);
        ea.prevYaw = ea.yaw;
        ea.walkPhase = randRange(0.0f, TWO_PI);
        ea.prevWalkPhase = ea.walkPhase;
        ea.strideAmp = 0.0f;
        ea.prevStrideAmp = 0.0f;
        ea.scale = spec.scale;
        ea.tint = spec.tint;
        ea.targetXZ = {xz.x + std::sin(ea.yaw) * 24.0f, xz.y + std::cos(ea.yaw) * 24.0f};
        ea.stateTimer = randRange(2.0f, 5.0f);
        ea.stunTimer = 0.0f;
        ea.captured = false;
        m_escapedAnimals.push_back(ea);
    }

    m_zooRescueActive = true;
    m_zooRescueTimer = 180.0f; // 3-minute base timer (+45s bonus added after each capture!)
    m_zooRescueCaptured = 0;
    m_zooRescueEarnings = 0;
    m_hud.statusBanner = "ZOO ANIMAL RESCUE! CAPTURE 6 ESCAPED ANIMALS ([E] NET OR TRANQ SHOT)  |  [X] CANCEL";
    m_bannerTimer = 5.0f;
    if (m_audio) m_audio->playImpact(0.75f);
}

void GameWorld::cancelZooRescueMiniGame(const char* reason) {
    m_zooRescueActive = false;
    m_zooRescueTimer = 0.0f;
    m_escapedAnimals.clear();
    if (reason && reason[0] != '\0') {
        m_hud.statusBanner = reason;
        m_bannerTimer = 3.5f;
    }
}

// ============================================================================
// Opt-In Grand Royal Casino Interactive Table Sessions
// ============================================================================
void GameWorld::openCasinoGame(int gameType) {
    m_casinoActiveGame = std::clamp(gameType, 1, 3);
    m_casinoPhase = 0;
    m_casinoLastPayout = 0;
    m_slotSpinTimer = 0.0f;
    m_rouletteSpinTimer = 0.0f;
    m_bjPlayerHand.clear();
    m_bjDealerHand.clear();
    m_bjDoubled = false;
    m_playerVel = {0.0f, 0.0f, 0.0f};
    m_playerStrideAmp = 0.0f;

    // Clamp bet cleanly to an affordable tier (minimum $50)
    int bestBet = kCasinoBets[0];
    for (int b : kCasinoBets) {
        if (b <= m_casinoBet && b <= m_playerCash) bestBet = b;
    }
    m_casinoBet = bestBet;

    if (m_playerCash < 50) {
        m_casinoStatus = "INSUFFICIENT FUNDS - DO DELIVERIES OR ROB A BANK!";
    } else if (m_casinoActiveGame == 1) {
        m_casinoStatus = "LUCKY 777 SLOTS  |  [Q/E] BET  [SPACE] SPIN  [X] LEAVE";
    } else if (m_casinoActiveGame == 2) {
        m_casinoStatus = "BLACKJACK 21  |  [Q/E] BET  [SPACE] DEAL  [X] LEAVE";
    } else {
        m_casinoStatus = "EUROPEAN ROULETTE  |  [1-5] PICK  [Q/E] BET  [SPACE] SPIN";
    }

    if (m_audio) m_audio->playImpact(0.38f);
}

void GameWorld::closeCasinoGame() {
    m_casinoActiveGame = 0;
    m_casinoPhase = 0;
    m_slotSpinTimer = 0.0f;
    m_rouletteSpinTimer = 0.0f;
    m_bjPlayerHand.clear();
    m_bjDealerHand.clear();
    m_bjDoubled = false;
    m_casinoStatus.clear();
    m_hud.statusBanner = "LEFT CASINO TABLE";
    m_bannerTimer = 1.6f;
}

void GameWorld::updateCasinoSession(float dt, const InputState& input) {
    if (m_casinoActiveGame == 0) return;

    // Immediate exit back to world control
    if (input.wasPressed('X') || input.wasPressed(VK_ESCAPE)) {
        closeCasinoGame();
        return;
    }

    // Shared Bet Controls (only when NOT mid-hand / mid-spin)
    if (m_casinoPhase != 1) {
        int tierIdx = 0;
        for (int i = 0; i < static_cast<int>(kCasinoBets.size()); ++i) {
            if (kCasinoBets[static_cast<size_t>(i)] == m_casinoBet) {
                tierIdx = i;
                break;
            }
        }
        if (input.wasPressed('Q')) {
            tierIdx = std::max(0, tierIdx - 1);
            m_casinoBet = kCasinoBets[static_cast<size_t>(tierIdx)];
            if (m_audio) m_audio->playImpact(0.22f);
        } else if (input.wasPressed('E')) {
            if (m_playerCash < 50) {
                m_casinoBet = 50;
                m_casinoStatus = "INSUFFICIENT FUNDS - DO DELIVERIES OR ROB A BANK!";
            } else {
                const int nextIdx = std::min(static_cast<int>(kCasinoBets.size()) - 1, tierIdx + 1);
                if (kCasinoBets[static_cast<size_t>(nextIdx)] <= m_playerCash) {
                    m_casinoBet = kCasinoBets[static_cast<size_t>(nextIdx)];
                } else {
                    int maxAff = kCasinoBets[0];
                    for (int b : kCasinoBets) {
                        if (b <= m_playerCash) maxAff = b;
                    }
                    m_casinoBet = maxAff;
                }
            }
            if (m_audio) m_audio->playImpact(0.24f);
        }
        // Keep bet affordable if player cash dropped after a loss
        if (m_playerCash >= 50 && m_casinoBet > m_playerCash) {
            int maxAff = kCasinoBets[0];
            for (int b : kCasinoBets) {
                if (b <= m_playerCash) maxAff = b;
            }
            m_casinoBet = maxAff;
        }
    }

    auto spawnCasinoWinSparks = [&](int count) {
        const Vec3 basePos = m_playerPos + forwardFromYaw(m_playerYaw) * 1.2f + Vec3{0.0f, 1.35f, 0.0f};
        for (int k = 0; k < count; ++k) {
            spawnParticle(
                basePos + Vec3{randRange(-0.55f, 0.55f), randRange(-0.2f, 0.4f), randRange(-0.55f, 0.55f)},
                {randRange(-2.8f, 2.8f), randRange(1.6f, 5.2f), randRange(-2.8f, 2.8f)},
                {9.5f, 7.6f, 1.4f, 1.0f},
                randRange(0.12f, 0.24f),
                randRange(0.45f, 0.95f),
                1.0f
            );
        }
    };

    const bool triggerPlay = input.wasPressed(VK_SPACE) || input.wasPressed(VK_RETURN);

    // ---- Game 1: Lucky 777 Slots ----
    if (m_casinoActiveGame == 1) {
        if (m_casinoPhase != 1 && triggerPlay) {
            if (m_playerCash < 50 || m_playerCash < m_casinoBet) {
                m_casinoStatus = "INSUFFICIENT FUNDS - DO DELIVERIES OR ROB A BANK!";
                if (m_audio) m_audio->playImpact(0.25f);
                return;
            }
            m_playerCash -= m_casinoBet;
            m_casinoLastPayout = 0;
            m_slotFinalReels[0] = pickWeightedSlotSymbol();
            m_slotFinalReels[1] = pickWeightedSlotSymbol();
            m_slotFinalReels[2] = pickWeightedSlotSymbol();
            m_casinoPhase = 1;
            m_slotSpinTimer = 1.45f;
            m_casinoStatus = "SPINNING REELS...";
            if (m_audio) m_audio->playImpact(0.48f);
        } else if (m_casinoPhase == 1) {
            const float prevTimer = m_slotSpinTimer;
            m_slotSpinTimer = std::max(0.0f, m_slotSpinTimer - dt);

            const int cycleBase = static_cast<int>(m_simTime * 24.0f);
            if (m_slotSpinTimer > 0.90f) {
                m_slotReels[0] = (cycleBase + 0) % 6;
            } else {
                m_slotReels[0] = m_slotFinalReels[0];
                if (prevTimer > 0.90f && m_audio) m_audio->playImpact(0.40f);
            }
            if (m_slotSpinTimer > 0.45f) {
                m_slotReels[1] = (cycleBase + 2) % 6;
            } else {
                m_slotReels[1] = m_slotFinalReels[1];
                if (prevTimer > 0.45f && m_audio) m_audio->playImpact(0.46f);
            }
            if (m_slotSpinTimer > 0.0f) {
                m_slotReels[2] = (cycleBase + 4) % 6;
            } else {
                m_slotReels[2] = m_slotFinalReels[2];
                m_casinoPhase = 2;

                const int r0 = m_slotFinalReels[0];
                const int r1 = m_slotFinalReels[1];
                const int r2 = m_slotFinalReels[2];
                int mult = 0;
                if (r0 == r1 && r1 == r2) {
                    if (r0 == 5) mult = 25;
                    else if (r0 == 4) mult = 12;
                    else if (r0 == 3 || r0 == 2) mult = 8;
                    else mult = 5;
                } else if (r0 == r1 || r1 == r2 || r0 == r2) {
                    mult = 2;
                }

                const int payout = m_casinoBet * mult;
                m_casinoLastPayout = payout;
                if (payout > 0) {
                    m_playerCash += payout;
                    m_hud.score += payout;
                    if (mult == 25) {
                        m_casinoStatus = "JACKPOT 777! 25X WIN +$" + std::to_string(payout) + "!";
                        spawnCasinoWinSparks(34);
                    } else if (mult >= 5) {
                        m_casinoStatus = "TRIPLE MATCH! " + std::to_string(mult) + "X WIN +$" + std::to_string(payout) + "!";
                        spawnCasinoWinSparks(22);
                    } else {
                        m_casinoStatus = "PAIR MATCH! 2X WIN +$" + std::to_string(payout) + "!";
                        spawnCasinoWinSparks(12);
                    }
                    if (m_audio) m_audio->playCasinoWin(m_playerPos);
                } else {
                    m_casinoStatus = "NO MATCH - SPIN AGAIN!";
                    if (m_audio) m_audio->playImpact(0.32f);
                }
            }
        }
        return;
    }

    // ---- Game 2: Blackjack 21 ----
    if (m_casinoActiveGame == 2) {
        auto resolveDealer = [&]() {
            const int pScore = bjScore(m_bjPlayerHand);
            const int wager = m_bjDoubled ? (m_casinoBet * 2) : m_casinoBet;
            if (pScore > 21) {
                m_casinoLastPayout = 0;
                m_casinoStatus = "BUST! DEALER WINS";
                m_casinoPhase = 2;
                if (m_audio) m_audio->playImpact(0.35f);
                return;
            }
            while (bjScore(m_bjDealerHand) < 17) {
                m_bjDealerHand.push_back(drawBjCard(m_bjDeck));
            }
            const int dScore = bjScore(m_bjDealerHand);
            if (dScore > 21 || pScore > dScore) {
                const int payout = wager * 2;
                m_playerCash += payout;
                m_hud.score += payout;
                m_casinoLastPayout = payout;
                m_casinoStatus = (dScore > 21)
                    ? ("DEALER BUST! YOU WIN +$" + std::to_string(payout) + "!")
                    : ("YOU WIN! +$" + std::to_string(payout) + "!");
                spawnCasinoWinSparks(18);
                if (m_audio) m_audio->playCasinoWin(m_playerPos);
            } else if (pScore == dScore) {
                m_playerCash += wager;
                m_casinoLastPayout = wager;
                m_casinoStatus = "PUSH - BET RETURNED";
                if (m_audio) m_audio->playImpact(0.45f);
            } else {
                m_casinoLastPayout = 0;
                m_casinoStatus = "DEALER WINS";
                if (m_audio) m_audio->playImpact(0.35f);
            }
            m_casinoPhase = 2;
        };

        if (m_casinoPhase != 1) {
            if (triggerPlay) {
                if (m_playerCash < 50 || m_playerCash < m_casinoBet) {
                    m_casinoStatus = "INSUFFICIENT FUNDS - DO DELIVERIES OR ROB A BANK!";
                    if (m_audio) m_audio->playImpact(0.25f);
                    return;
                }
                m_playerCash -= m_casinoBet;
                m_casinoLastPayout = 0;
                m_bjDoubled = false;
                if (m_bjDeck.size() < 15) shuffleBjDeck(m_bjDeck);
                m_bjPlayerHand.clear();
                m_bjDealerHand.clear();
                m_bjPlayerHand.push_back(drawBjCard(m_bjDeck));
                m_bjDealerHand.push_back(drawBjCard(m_bjDeck));
                m_bjPlayerHand.push_back(drawBjCard(m_bjDeck));
                m_bjDealerHand.push_back(drawBjCard(m_bjDeck));
                m_casinoPhase = 1;

                if (bjScore(m_bjPlayerHand) == 21) {
                    const int payout = (m_casinoBet * 5) / 2;
                    m_playerCash += payout;
                    m_hud.score += payout;
                    m_casinoLastPayout = payout;
                    m_casinoPhase = 2;
                    m_casinoStatus = "BLACKJACK 21! 3:2 PAYOUT +$" + std::to_string(payout) + "!";
                    spawnCasinoWinSparks(28);
                    if (m_audio) m_audio->playCasinoWin(m_playerPos);
                } else {
                    m_casinoStatus = (m_playerCash >= m_casinoBet)
                        ? "[H] HIT   [S] STAND   [D] DOUBLE DOWN"
                        : "[H] HIT   [S] STAND";
                    if (m_audio) m_audio->playImpact(0.42f);
                }
            }
        } else {
            if (input.wasPressed('H')) {
                m_bjPlayerHand.push_back(drawBjCard(m_bjDeck));
                const int sc = bjScore(m_bjPlayerHand);
                if (sc > 21) {
                    m_casinoLastPayout = 0;
                    m_casinoPhase = 2;
                    m_casinoStatus = "BUST! DEALER WINS";
                    if (m_audio) m_audio->playImpact(0.35f);
                } else if (sc == 21) {
                    resolveDealer();
                } else {
                    m_casinoStatus = "[H] HIT   [S] STAND";
                    if (m_audio) m_audio->playImpact(0.40f);
                }
            } else if (input.wasPressed('D') && m_bjPlayerHand.size() == 2 && m_playerCash >= m_casinoBet) {
                m_playerCash -= m_casinoBet;
                m_bjDoubled = true;
                m_bjPlayerHand.push_back(drawBjCard(m_bjDeck));
                resolveDealer();
            } else if (input.wasPressed('S')) {
                resolveDealer();
            }
        }
        return;
    }

    // ---- Game 3: European Roulette ----
    if (m_casinoActiveGame == 3) {
        if (m_casinoPhase != 1) {
            if (input.wasPressed('1')) {
                m_rouletteBetChoice = 0;
                m_casinoStatus = "PICKED RED (2X) - PRESS [SPACE] TO SPIN";
                if (m_audio) m_audio->playImpact(0.22f);
            } else if (input.wasPressed('2')) {
                m_rouletteBetChoice = 1;
                m_casinoStatus = "PICKED BLACK (2X) - PRESS [SPACE] TO SPIN";
                if (m_audio) m_audio->playImpact(0.22f);
            } else if (input.wasPressed('3')) {
                m_rouletteBetChoice = 2;
                m_casinoStatus = "PICKED EVEN (2X) - PRESS [SPACE] TO SPIN";
                if (m_audio) m_audio->playImpact(0.22f);
            } else if (input.wasPressed('4')) {
                m_rouletteBetChoice = 3;
                m_casinoStatus = "PICKED ODD (2X) - PRESS [SPACE] TO SPIN";
                if (m_audio) m_audio->playImpact(0.22f);
            } else if (input.wasPressed('5')) {
                m_rouletteBetChoice = 4;
                m_casinoStatus = "PICKED LUCKY 0 OR 7 (18X) - PRESS [SPACE] TO SPIN";
                if (m_audio) m_audio->playImpact(0.22f);
            }

            if (triggerPlay) {
                if (m_playerCash < 50 || m_playerCash < m_casinoBet) {
                    m_casinoStatus = "INSUFFICIENT FUNDS - DO DELIVERIES OR ROB A BANK!";
                    if (m_audio) m_audio->playImpact(0.25f);
                    return;
                }
                m_playerCash -= m_casinoBet;
                m_casinoLastPayout = 0;
                m_rouletteFinalNum = randInt(0, 36);
                m_casinoPhase = 1;
                m_rouletteSpinTimer = 1.65f;
                m_casinoStatus = "WHEEL SPINNING...";
                if (m_audio) m_audio->playImpact(0.48f);
            }
        } else {
            m_rouletteSpinTimer = std::max(0.0f, m_rouletteSpinTimer - dt);
            if (m_rouletteSpinTimer > 0.0f) {
                const float tNorm = m_rouletteSpinTimer / 1.65f;
                const int offset = static_cast<int>(tNorm * tNorm * 44.0f);
                m_rouletteResultNum = (m_rouletteFinalNum + offset) % 37;
            } else {
                m_rouletteResultNum = m_rouletteFinalNum;
                m_casinoPhase = 2;

                const int num = m_rouletteFinalNum;
                const int col = rouletteNumberColor(num); // 0=GREEN, 1=RED, 2=BLACK
                int mult = 0;
                switch (m_rouletteBetChoice) {
                    case 0: if (col == 1) mult = 2; break;
                    case 1: if (col == 2) mult = 2; break;
                    case 2: if (num != 0 && (num % 2) == 0) mult = 2; break;
                    case 3: if (num != 0 && (num % 2) == 1) mult = 2; break;
                    case 4: if (num == 0 || num == 7) mult = 18; break;
                    default: break;
                }
                const char* colName = (col == 0) ? "GREEN" : ((col == 1) ? "RED" : "BLACK");
                const int payout = m_casinoBet * mult;
                m_casinoLastPayout = payout;
                if (payout > 0) {
                    m_playerCash += payout;
                    m_hud.score += payout;
                    m_casinoStatus = "LANDED " + std::to_string(num) + " " + colName + "! " +
                                     std::to_string(mult) + "X WIN +$" + std::to_string(payout) + "!";
                    spawnCasinoWinSparks(mult >= 18 ? 32 : 16);
                    if (m_audio) m_audio->playImpact(mult >= 18 ? 1.15f : 0.90f);
                } else {
                    m_casinoStatus = "LANDED " + std::to_string(num) + " " + colName + " - TRY AGAIN!";
                    if (m_audio) m_audio->playImpact(0.32f);
                }
            }
        }
    }
}

// ============================================================================
// Opt-In Mini-Games & Start Kiosks (NEVER auto-starts — player chooses [E]!)
// ============================================================================
void GameWorld::updateMiniGames(float dt, const InputState& input) {
    g_aux.miniGameInteractPrompt.clear();
    if (!m_city || m_casinoActiveGame != 0) return;

    // 1. Check opt-in start kiosks & casino tables ONLY when no mini-game is currently active
    if (!m_deliveryActive && !m_zooRescueActive && !m_debugFlyMode && g_aux.storeInteractPrompt.empty()) {
        if (m_city->deliveryDepot().valid &&
            distanceXZ(m_playerPos, m_city->deliveryDepot().kioskPos) < 7.5f) {
            g_aux.miniGameInteractPrompt = "[E] START EXPRESS DELIVERY RUN (5 DROPS - UP TO $12,000)";
            if (input.wasPressed('E')) {
                startDeliveryMiniGame();
                return;
            }
        } else if (m_city->zooRanger().valid &&
                   distanceXZ(m_playerPos, m_city->zooRanger().kioskPos) < 8.5f) {
            g_aux.miniGameInteractPrompt = "[E] START ZOO ANIMAL RESCUE (CAPTURE 6 ESCAPED ANIMALS - $15,000)";
            if (input.wasPressed('E')) {
                startZooRescueMiniGame();
                return;
            }
        } else if (m_activeVehicleIdx < 0 && m_city->hotelCasino().valid) {
            const auto& hc = m_city->hotelCasino();
            const float dSlot = distanceXZ(m_playerPos, hc.slotPos);
            const float dBj   = distanceXZ(m_playerPos, hc.blackjackPos);
            const float dRoul = distanceXZ(m_playerPos, hc.roulettePos);
            float bestD = 4.2f;
            int bestGame = 0;
            if (dSlot < bestD) { bestD = dSlot; bestGame = 1; }
            if (dBj   < bestD) { bestD = dBj;   bestGame = 2; }
            if (dRoul < bestD) { bestD = dRoul; bestGame = 3; }

            if (bestGame == 1) {
                g_aux.miniGameInteractPrompt = "[E] PLAY LUCKY 777 SLOTS";
                if (input.wasPressed('E')) { openCasinoGame(1); return; }
            } else if (bestGame == 2) {
                g_aux.miniGameInteractPrompt = "[E] PLAY BLACKJACK 21";
                if (input.wasPressed('E')) { openCasinoGame(2); return; }
            } else if (bestGame == 3) {
                g_aux.miniGameInteractPrompt = "[E] PLAY EUROPEAN ROULETTE";
                if (input.wasPressed('E')) { openCasinoGame(3); return; }
            }
        }
        return;
    }

    // 2. Active Express Delivery Mini-Game
    if (m_deliveryActive) {
        if (input.wasPressed('X')) {
            cancelDeliveryMiniGame("DELIVERY RUN CANCELLED");
            return;
        }
        m_deliveryTimer -= dt;
        if (m_deliveryTimer <= 0.0f) {
            cancelDeliveryMiniGame("DELIVERY TIME EXPIRED!");
            return;
        }
        const auto& drops = m_city->deliveryDepot().dropPoints;
        if (m_deliveryDropIdx < 0 || m_deliveryDropIdx >= static_cast<int>(m_deliveryRoute.size())) {
            cancelDeliveryMiniGame(nullptr);
            return;
        }
        const int dropIdx = m_deliveryRoute[static_cast<size_t>(m_deliveryDropIdx)];
        if (dropIdx < 0 || dropIdx >= static_cast<int>(drops.size())) {
            cancelDeliveryMiniGame(nullptr);
            return;
        }
        const DeliveryDropPoint& drop = drops[static_cast<size_t>(dropIdx)];
        if (distanceXZ(m_playerPos, drop.pos) < 7.0f) {
            const int dropPay = 1500 + static_cast<int>(m_deliveryTimer * 15.0f);
            m_playerCash += dropPay;
            m_deliveryEarnings += dropPay;
            m_hud.score += 1000;
            m_deliveryTimer = std::min(95.0f, m_deliveryTimer + 24.0f);

            // Celebratory golden spark burst at delivery point
            for (int k = 0; k < 28; ++k) {
                spawnParticle(
                    drop.pos + Vec3{randRange(-0.8f, 0.8f), randRange(0.8f, 2.2f), randRange(-0.8f, 0.8f)},
                    {randRange(-5.0f, 5.0f), randRange(2.8f, 8.8f), randRange(-5.0f, 5.0f)},
                    {9.5f, 7.2f, 1.2f, 1.0f},
                    randRange(0.16f, 0.34f),
                    randRange(0.55f, 1.20f),
                    1.0f
                );
            }
            if (m_audio) m_audio->playImpact(1.0f);

            ++m_deliveryDropIdx;
            if (m_deliveryDropIdx >= m_deliveryTotalDrops) {
                m_playerCash += 5000;
                m_deliveryEarnings += 5000;
                m_hud.score += 2500;
                m_deliveryActive = false;
                m_deliveryRoute.clear();
                m_hud.statusBanner = "EXPRESS DELIVERY COMPLETE! TOTAL EARNED: $" + std::to_string(m_deliveryEarnings) + "!";
                m_bannerTimer = 5.5f;
            } else {
                const auto& nextDrop = drops[static_cast<size_t>(m_deliveryRoute[static_cast<size_t>(m_deliveryDropIdx)])];
                m_hud.statusBanner = "DROP DELIVERED! +$" + std::to_string(dropPay) + " (+24s)  |  NEXT: " + nextDrop.label;
                m_bannerTimer = 3.8f;
            }
        }
        return;
    }

    // 3. Active Escaped Zoo Animal Rescue Mini-Game
    if (m_zooRescueActive) {
        if (input.wasPressed('X')) {
            cancelZooRescueMiniGame("ZOO RESCUE CANCELLED - ANIMALS RETURNED");
            return;
        }
        m_zooRescueTimer -= dt;
        if (m_zooRescueTimer <= 0.0f) {
            cancelZooRescueMiniGame("ZOO RESCUE TIME EXPIRED - ANIMALS RETURNED");
            return;
        }

        int nearestIdx = -1;
        float nearestDist = 9.0f;

        for (int idx = 0; idx < static_cast<int>(m_escapedAnimals.size()); ++idx) {
            EscapedZooAnimal& ea = m_escapedAnimals[static_cast<size_t>(idx)];
            if (ea.captured) continue;

            const float distToPlayer = distanceXZ(ea.pos, m_playerPos);
            if (distToPlayer < nearestDist) {
                nearestDist = distToPlayer;
                nearestIdx = idx;
            }

            if (ea.stunTimer > 0.0f) {
                ea.stunTimer = std::max(0.0f, ea.stunTimer - dt);
                ea.speed = 0.0f;
                ea.strideAmp = lerpf(ea.strideAmp, 0.0f, clampf(dt * 8.0f, 0.0f, 1.0f));
                if (rand01() < dt * 5.0f) {
                    spawnParticle(
                        ea.pos + Vec3{randRange(-0.4f, 0.4f), 1.4f * ea.scale, randRange(-0.4f, 0.4f)},
                        {randRange(-0.4f, 0.4f), randRange(1.2f, 2.2f), randRange(-0.4f, 0.4f)},
                        {0.25f, 7.5f, 10.0f, 0.95f},
                        randRange(0.12f, 0.22f),
                        0.65f,
                        1.0f
                    );
                }
                continue;
            }

            float baseSpd = 5.4f;
            switch (ea.species) {
                case AnimalSpecies::Elephant: baseSpd = 4.4f; break;
                case AnimalSpecies::Penguin:  baseSpd = 4.2f; break;
                case AnimalSpecies::Bear:     baseSpd = 5.2f; break;
                case AnimalSpecies::Giraffe:  baseSpd = 5.6f; break;
                case AnimalSpecies::Lion:     baseSpd = 6.4f; break;
                case AnimalSpecies::Zebra:    baseSpd = 7.0f; break;
                default: break;
            }

            ea.stateTimer -= dt;
            float runSpd = baseSpd;
            if (distToPlayer < 26.0f) {
                // Playfully flee away from approaching player unless tranquilized!
                Vec2 away{ea.pos.x - m_playerPos.x, ea.pos.z - m_playerPos.z};
                const float aLen = away.length();
                Vec2 fleeDir = (aLen > 1e-3f) ? (away / aLen) : Vec2{std::sin(ea.yaw), std::cos(ea.yaw)};
                const float weave = std::sin(m_simTime * 1.4f + static_cast<float>(ea.id)) * 0.35f;
                const float cs = std::cos(weave), sn = std::sin(weave);
                Vec2 wDir{fleeDir.x * cs - fleeDir.y * sn, fleeDir.x * sn + fleeDir.y * cs};
                ea.targetXZ = {ea.pos.x + wDir.x * 20.0f, ea.pos.z + wDir.y * 20.0f};
                runSpd = std::min(7.0f, baseSpd * 1.15f);
            } else {
                Vec2 toTgt{ea.targetXZ.x - ea.pos.x, ea.targetXZ.y - ea.pos.z};
                if (toTgt.lengthSq() < 6.0f || ea.stateTimer <= 0.0f) {
                    const float ang = randRange(-PI, PI);
                    const float dist = randRange(18.0f, 44.0f);
                    ea.targetXZ = {
                        clampf(ea.pos.x + std::sin(ang) * dist, -740.0f, 740.0f),
                        clampf(ea.pos.z + std::cos(ang) * dist, -740.0f, 740.0f)
                    };
                    ea.stateTimer = randRange(3.5f, 7.5f);
                }
            }

            Vec2 toTgt{ea.targetXZ.x - ea.pos.x, ea.targetXZ.y - ea.pos.z};
            const float distTgt = toTgt.length();
            if (distTgt > 0.45f) {
                const float desiredYaw = yawFromDirXZ(toTgt.x, toTgt.y);
                ea.yaw = approachAngle(ea.yaw, desiredYaw, 5.2f * dt);
                Vec2 nextXZ{
                    clampf(ea.pos.x + std::sin(ea.yaw) * runSpd * dt, -760.0f, 760.0f),
                    clampf(ea.pos.z + std::cos(ea.yaw) * runSpd * dt, -760.0f, 760.0f)
                };
                const bool hitBuilding = m_city->resolveCircleCollision(nextXZ, 0.85f, ea.pos.y, 1.8f);
                const bool hitWater = m_city->isWater(nextXZ.x, nextXZ.y);
                if (hitWater) {
                    ea.yaw = wrapAngle(ea.yaw + ((ea.id & 1u) ? 1.45f : -1.45f));
                    ea.targetXZ = {ea.pos.x + std::sin(ea.yaw) * 26.0f, ea.pos.z + std::cos(ea.yaw) * 26.0f};
                    ea.stateTimer = 2.5f;
                } else {
                    if (hitBuilding) {
                        ea.yaw = wrapAngle(ea.yaw + ((ea.id & 1u) ? 1.15f : -1.15f));
                        ea.targetXZ = {nextXZ.x + std::sin(ea.yaw) * 24.0f, nextXZ.y + std::cos(ea.yaw) * 24.0f};
                        ea.stateTimer = 2.2f;
                    }
                    ea.pos.x = nextXZ.x;
                    ea.pos.z = nextXZ.y;
                    ea.pos.y = std::max(0.15f, m_city->getGroundHeight(ea.pos.x, ea.pos.z));
                }
                ea.speed = runSpd;
                const float phaseRate = (ea.species == AnimalSpecies::Penguin) ? 5.2f : 2.8f;
                ea.walkPhase += runSpd * dt * phaseRate;
                if (ea.walkPhase > TWO_PI * 100.0f) ea.walkPhase -= TWO_PI * 100.0f;
            } else {
                ea.speed = 0.0f;
            }
            const float targetStride = clampf(ea.speed / std::max(1.0f, baseSpd), 0.0f, 1.30f);
            ea.strideAmp = lerpf(ea.strideAmp, targetStride, clampf(dt * 6.5f, 0.0f, 1.0f));
        }

        // Close-range humane net capture (works on foot AND in vehicles!)
        if (nearestIdx >= 0 && !m_debugFlyMode && g_aux.storeInteractPrompt.empty()) {
            EscapedZooAnimal& ea = m_escapedAnimals[static_cast<size_t>(nearestIdx)];
            g_aux.miniGameInteractPrompt = "[E] CAPTURE ESCAPED " + ea.label + " (+$2,000)";
            if (input.wasPressed('E')) {
                ea.captured = true;
                ++m_zooRescueCaptured;
                m_zooRescueTimer += 45.0f;
                m_playerCash += 2000;
                m_zooRescueEarnings += 2000;
                m_hud.score += 1500;

                for (int k = 0; k < 32; ++k) {
                    spawnParticle(
                        ea.pos + Vec3{randRange(-0.8f, 0.8f), randRange(0.6f, 2.0f), randRange(-0.8f, 0.8f)},
                        {randRange(-5.0f, 5.0f), randRange(2.8f, 8.2f), randRange(-5.0f, 5.0f)},
                        {0.9f, 9.5f, 3.8f, 1.0f},
                        randRange(0.16f, 0.34f),
                        randRange(0.55f, 1.20f),
                        1.0f
                    );
                }
                if (m_audio) m_audio->playImpact(1.0f);

                const int totalAnimals = static_cast<int>(m_escapedAnimals.size());
                if (m_zooRescueCaptured >= totalAnimals) {
                    m_playerCash += 3000;
                    m_zooRescueEarnings += 3000;
                    m_hud.score += 3000;
                    m_escapedAnimals.clear();
                    m_zooRescueActive = false;
                    m_hud.statusBanner = "ALL 6 ZOO ANIMALS SAFELY RETURNED! +$15,000 TOTAL!";
                    m_bannerTimer = 5.5f;
                } else {
                    m_hud.statusBanner = "CAPTURED " + ea.label + "! +$2,000  +45s  (" +
                                         std::to_string(m_zooRescueCaptured) + "/" + std::to_string(totalAnimals) + ")";
                    m_bannerTimer = 3.2f;
                }
            }
        }
    }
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
    float supportH = CityWorld::GROUND_LEVEL;
    bool onBridge = false;
    const bool hasSupport = m_city ? m_city->sampleSupportSurface(m_playerPos.x, m_playerPos.z, m_playerPos.y, supportH, nullptr, &onBridge) : true;
    const float groundH = hasSupport ? supportH : (m_city ? m_city->getGroundHeight(m_playerPos.x, m_playerPos.z) : CityWorld::GROUND_LEVEL);
    const bool inUnderground = m_city && m_city->isInsideUndergroundBase(m_playerPos);
    const bool inDeepWater = m_city && !inUnderground && !m_playerInParkElevator && !onBridge && !hasSupport &&
                             m_city->isWater(m_playerPos.x, m_playerPos.z) && (groundH < waveH - 0.55f);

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

        // Float horizontal prone swimmer right at the surface so lifted head breathes cleanly above the waves!
        const float targetY = waveH - 0.88f;
        m_playerVel.y = (targetY - m_playerPos.y) * 7.5f;
        m_playerGrounded = false;

        if (input.wasPressed(VK_SPACE)) {
            bool climbed = false;
            if (m_city) {
                for (const auto& ds : m_city->dockSpawns()) {
                    if (distanceXZ(ds.dockStandingPos, m_playerPos) < 4.5f) {
                        m_playerPos = ds.dockStandingPos;
                        m_playerVel = {0.0f, 2.0f, 0.0f};
                        g_aux.playerSwimming = false;
                        climbed = true;
                        break;
                    }
                }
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

    // Building & closed automatic sliding door collision
    Vec2 pxz{m_playerPos.x, m_playerPos.z};
    if (m_city) {
        m_city->resolveCircleCollision(pxz, 0.48f, m_playerPos.y, 1.8f);
        resolveAutomaticDoorCollision(pxz, 0.48f, m_playerPos.y);
        // Solid sealed Haunted Pyramid stone door barrier while locked!
        if (m_city->desertPyramid().valid && m_pyramid.doorOpenProgress < 0.72f) {
            const auto& dp = m_city->desertPyramid();
            if (m_playerPos.y >= dp.floorY - 1.0f && m_playerPos.y <= dp.floorY + dp.doorHeight &&
                std::abs(pxz.y - dp.doorPos.z) < dp.doorHalfW + 0.55f) {
                const float doorX = dp.doorPos.x;
                if (pxz.x < doorX + 0.85f && pxz.x > doorX - 2.4f) {
                    pxz.x = doorX + 0.85f;
                }
            }
        }
    }

    // Soft separation from vehicles on foot
    for (const auto& v : m_vehicles) {
        if (v.isBoat && !g_aux.playerSwimming) continue;
        float minR = v.isBoat ? 2.1f : (getVehicleProfile(v.bodyMesh).collisionRadius + 0.25f);
        float dx = pxz.x - v.pos.x;
        float dz = pxz.y - v.pos.z;
        float dSq = dx * dx + dz * dz;
        if (dSq < minR * minR && dSq > 1e-5f && std::abs(m_playerPos.y - v.pos.y) < 2.2f) {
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

    // Ground, bridge & pier landing check (with smooth downhill slope snap!)
    if (!g_aux.playerSwimming) {
        float newSupport = CityWorld::GROUND_LEVEL;
        bool onBridgeSurf = false;
        bool hasNewSupport = m_city
            ? m_city->sampleSupportSurface(m_playerPos.x, m_playerPos.z, m_playerPos.y + 0.35f, newSupport, nullptr, &onBridgeSurf)
            : true;
        if (hasNewSupport) {
            if (m_playerPos.y <= newSupport || (m_playerGrounded && m_playerVel.y <= 0.0f && m_playerPos.y - newSupport < 0.65f)) {
                m_playerPos.y = newSupport;
                m_playerVel.y = 0.0f;
                m_playerGrounded = true;
            } else {
                m_playerGrounded = false;
            }
        } else {
            float pierTop = -100.0f;
            if (m_city) {
                for (const auto& box : m_city->pierBoxes()) {
                    if (box.containsXZ(m_playerPos.x, m_playerPos.z)) {
                        pierTop = std::max(pierTop, box.max.y);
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

    // Character facing & GPU skeletal walk/sprint stride animation
    const float horizSpeed = std::sqrt(m_playerVel.x * m_playerVel.x + m_playerVel.z * m_playerVel.z);
    if (aiming || m_muzzleFlashTimer > 0.0f || m_camera.firstPerson) {
        m_playerYaw = approachAngle(m_playerYaw, m_camera.yaw, 14.0f * dt);
    } else if (hasMove && horizSpeed > 0.3f) {
        float targetYaw = yawFromDirXZ(moveDir.x, moveDir.z);
        m_playerYaw = approachAngle(m_playerYaw, targetYaw, 10.5f * dt);
    }

    const float targetStride = g_aux.playerSwimming
        ? clampf(horizSpeed / 3.8f, 0.45f, 1.25f)
        : (m_playerGrounded ? clampf(horizSpeed / 5.2f, 0.0f, 1.35f) : 0.25f);
    m_playerStrideAmp = lerpf(m_playerStrideAmp, targetStride, clampf(dt * 11.0f, 0.0f, 1.0f));
    if (g_aux.playerSwimming) {
        // Continuous rhythmic freestyle arm strokes & flutter kicks in the water (even when gently treading!)
        if (!m_wasSwimming && m_audio) {
            m_audio->playSplash(m_playerPos, 1.0f);
        }
        m_playerWalkPhase += std::max(horizSpeed * 1.45f, 1.80f) * dt * 2.15f;
        if (m_playerWalkPhase - m_footstepPhaseLast >= PI * 1.45f) {
            m_footstepPhaseLast = m_playerWalkPhase;
            if (m_audio && horizSpeed > 0.6f) m_audio->playSplash(m_playerPos, 0.55f);
        }
        if (m_playerWalkPhase > TWO_PI * 100.0f) {
            m_playerWalkPhase -= TWO_PI * 100.0f;
            m_footstepPhaseLast = m_playerWalkPhase;
        }
    } else if (horizSpeed > 0.20f) {
        m_playerWalkPhase += horizSpeed * dt * 2.15f;
        if (m_playerGrounded && (m_playerWalkPhase - m_footstepPhaseLast >= PI)) {
            m_footstepPhaseLast = m_playerWalkPhase;
            if (m_audio) {
                SurfaceAudioType surf = SurfaceAudioType::Asphalt;
                if (m_city) {
                    const DistrictType dist = m_city->getDistrict(m_playerPos.x, m_playerPos.z);
                    if (m_city->isInsideUndergroundBase(m_playerPos) ||
                        (m_city->hotelCasino().valid && distanceXZ(m_playerPos, m_city->hotelCasino().center) < m_city->hotelCasino().halfW)) {
                        surf = SurfaceAudioType::Marble;
                    } else if (dist == DistrictType::BeachCoast) {
                        surf = SurfaceAudioType::Sand;
                    } else if (dist == DistrictType::PineForest || dist == DistrictType::CentralPark ||
                               dist == DistrictType::Zoo || dist == DistrictType::Graveyard) {
                        surf = SurfaceAudioType::Grass;
                    } else if (m_playerPos.y <= sampleOceanWaveHeight(m_playerPos.x, m_playerPos.z, m_simTime) + 0.35f &&
                               m_city->isWater(m_playerPos.x, m_playerPos.z)) {
                        surf = SurfaceAudioType::Water;
                    }
                }
                m_audio->playFootstep(surf, m_playerPos, sprinting);
            }
        }
        if (m_playerWalkPhase > TWO_PI * 100.0f) {
            m_playerWalkPhase -= TWO_PI * 100.0f;
            m_footstepPhaseLast = m_playerWalkPhase;
        }
    }
    m_wasSwimming = g_aux.playerSwimming;
}

// ============================================================================
// GameWorld::updateDebugFly (Noclip 3D Free-Flight Camera for World Inspection)
// ============================================================================
void GameWorld::updateDebugFly(float dt, const InputState& input) {
    // Scroll wheel dynamically scales base fly speed (4 .. 320 m/s)
    const float wheel = input.mouseWheel();
    if (std::abs(wheel) > 0.05f) {
        const float factor = (wheel > 0.0f) ? 1.25f : 0.80f;
        m_debugFlySpeed = clampf(m_debugFlySpeed * factor, 4.0f, 320.0f);
    }

    // Full 3D camera-relative directional vectors
    const Vec3 fwd3D = m_camera.forward;
    const Vec3 right3D = m_camera.right;
    const Vec3 upWorld{0.0f, 1.0f, 0.0f};

    Vec3 moveDir{0.0f, 0.0f, 0.0f};
    if (input.isDown('W')) moveDir += fwd3D;
    if (input.isDown('S')) moveDir -= fwd3D;
    if (input.isDown('D')) moveDir += right3D;
    if (input.isDown('A')) moveDir -= right3D;
    if (input.isDown(VK_SPACE) || input.isDown('E')) moveDir += upWorld;
    if (input.isDown(VK_CONTROL) || input.isDown('C') || input.isDown('Q')) moveDir -= upWorld;

    if (moveDir.lengthSq() > 1e-4f) {
        moveDir = normalize(moveDir);
    }

    float speedMult = 1.0f;
    if (input.isDown(VK_SHIFT)) speedMult = 3.5f;      // Turbo fly across island in seconds
    else if (input.isDown(VK_MENU)) speedMult = 0.25f; // Alt = precision slow inspection

    const Vec3 desiredVel = moveDir * (m_debugFlySpeed * speedMult);
    const float smoothK = clampf(dt * 12.0f, 0.0f, 1.0f);
    m_playerVel = m_playerVel + (desiredVel - m_playerVel) * smoothK;
    m_playerPos += m_playerVel * dt;

    // Wide noclip world bounds (allows underwater ocean floor & high volumetric cloud inspection!)
    constexpr float kFlyLimitXZ = CityWorld::CITY_HALF_EXTENT + 420.0f;
    m_playerPos.x = clampf(m_playerPos.x, -kFlyLimitXZ, kFlyLimitXZ);
    m_playerPos.z = clampf(m_playerPos.z, -kFlyLimitXZ, kFlyLimitXZ);
    m_playerPos.y = clampf(m_playerPos.y, -25.0f, 650.0f);

    m_playerYaw = m_camera.yaw;
    m_playerGrounded = false;
    m_playerStrideAmp = 0.0f;
    g_aux.playerSwimming = false;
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

    const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
    float maxFwdSpeed = prof.maxFwdSpeed;
    float maxRevSpeed = prof.maxRevSpeed;
    float engineAccel = prof.engineAccel;
    float brakeDecel = prof.brakeDecel;

    if (boost && throttle > 0.1f) {
        maxFwdSpeed *= v.isTruck ? 1.18f : 1.24f;
        engineAccel *= v.isTruck ? 1.42f : 1.55f;
    }

    Vec3 fwd = forwardFromYaw(v.yaw);
    Vec3 right = rightFromYaw(v.yaw);

    float fwdSpeed = dot(v.vel, fwd);
    float latSpeed = dot(v.vel, right);

    // Steering angle (speed-sensitive for smooth high-speed handling)
    const float speedFactor = clampf(std::abs(fwdSpeed) / 38.0f, 0.0f, 1.0f);
    const float maxSteer = lerpf(v.isTruck ? 0.52f : 0.60f, v.isTruck ? 0.22f : 0.26f, speedFactor);
    const float targetSteer = clampf(steer, -1.0f, 1.0f) * maxSteer;
    v.steerAngle = lerpf(v.steerAngle, targetSteer, clampf(dt * (v.isTruck ? 8.5f : 11.5f), 0.0f, 1.0f));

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
        longAccel = -fwdSpeed * (v.isTruck ? 0.55f : 0.65f);
        if (std::abs(fwdSpeed) < 0.25f) fwdSpeed = 0.0f;
    }

    if (handbrake) {
        longAccel -= fwdSpeed * (v.isTruck ? 1.85f : 2.4f);
    }

    fwdSpeed = clampf(fwdSpeed + longAccel * dt, -maxRevSpeed, maxFwdSpeed);

    // Yaw rate from steering
    const float moveAuthority = clampf(std::abs(fwdSpeed) / 3.8f, 0.0f, 1.0f);
    const float dirSign = (fwdSpeed >= -0.05f) ? 1.0f : -1.0f;
    const float driftBonus = handbrake ? (v.isTruck ? 1.28f : 1.48f) : 1.0f;
    const float yawRate = -v.steerAngle * prof.steerRate * moveAuthority * dirSign * driftBonus;
    v.yaw = wrapAngle(v.yaw + yawRate * dt);

    fwd = forwardFromYaw(v.yaw);
    right = rightFromYaw(v.yaw);

    // Lateral grip vs handbrake drift
    const float lateralGrip = handbrake ? (v.isTruck ? 2.6f : 2.15f) : prof.lateralGrip;
    if (handbrake && std::abs(fwdSpeed) > 6.0f && std::abs(steer) > 0.1f) {
        latSpeed += -steer * std::abs(fwdSpeed) * (v.isTruck ? 0.14f : 0.22f) * dt * 6.0f;
    }
    latSpeed *= std::exp(-lateralGrip * dt);

    v.vel = fwd * fwdSpeed + right * latSpeed;
    v.speed = fwdSpeed;

    // Spin wheels proportionally to wheel radius
    v.wheelSpin += fwdSpeed * dt / prof.wheelRadius;
    if (v.wheelSpin > TWO_PI * 100.0f) v.wheelSpin -= TWO_PI * 100.0f;
    if (v.wheelSpin < -TWO_PI * 100.0f) v.wheelSpin += TWO_PI * 100.0f;

    // Body suspension lean + terrain slope pitch & roll alignment on hills!
    float terrainPitch = 0.0f;
    float terrainRoll  = 0.0f;
    if (m_city) {
        float surfY = 0.0f;
        Vec3 gn{0.0f, 1.0f, 0.0f};
        if (m_city->sampleSupportSurface(v.pos.x, v.pos.z, v.pos.y, surfY, &gn)) {
            float ny = std::max(gn.y, 0.25f);
            Vec3 localRight{std::cos(v.yaw), 0.0f, -std::sin(v.yaw)};
            float slopeFwd   = -dot(gn, fwd) / ny;
            float slopeRight = -dot(gn, localRight) / ny;
            terrainPitch = clampf(-std::atan(slopeFwd), -0.42f, 0.42f);
            terrainRoll  = clampf( std::atan(slopeRight), -0.35f, 0.35f);
        }
    }
    const float rollGain = (v.bodyMesh == MeshID::SemiBoxTruckBody || v.bodyMesh == MeshID::SUVBody) ? 0.0042f : 0.0032f;
    const float targetPitch = terrainPitch + clampf(-longAccel * 0.0024f, -0.065f, 0.075f);
    const float targetRoll  = terrainRoll  + clampf(yawRate * std::abs(fwdSpeed) * rollGain, -0.105f, 0.105f);
    v.pitch = lerpf(v.pitch, targetPitch, clampf(dt * 10.0f, 0.0f, 1.0f));
    v.roll  = lerpf(v.roll,  targetRoll,  clampf(dt * 10.0f, 0.0f, 1.0f));

    // Integrate position
    v.pos += v.vel * dt;

    // Smash roadside props & Zoo/Graveyard fences BEFORE solid collision so ramming knocks down
    // the fence and disables its collider cleanly in the same frame instead of bouncing off!
    const bool calmAiTraffic = (!v.playerControlled && !v.isPolice && (!v.isAmbulance || v.emsState == 0) && v.occupiedByAI && g_aux.threatTimer <= 0.0f);
    if (!calmAiTraffic && std::abs(v.speed) > 4.5f) {
        smashPropsAlongMotion(v.pos, v.vel, prof.collisionRadius + 0.45f, v.isTruck, v.playerControlled);
    }

    // Building & closed automatic sliding door collision (bounce + slide)
    Vec2 posXZ{v.pos.x, v.pos.z};
    if (m_city) {
        Vec2 hitNormal{0.0f, 0.0f};
        bool hitSolid = m_city->resolveCircleCollision(posXZ, prof.collisionRadius, v.pos.y, prof.bodyHeight, &hitNormal);
        if (resolveAutomaticDoorCollision(posXZ, prof.collisionRadius, v.pos.y, &hitNormal)) hitSolid = true;
        if (hitSolid) {
            Vec3 n3{hitNormal.x, 0.0f, hitNormal.y};
            float vn = dot(v.vel, n3);
            if (vn < 0.0f) {
                float impactSpd = -vn;
                v.vel -= n3 * (vn * 1.32f);
                v.vel *= 0.80f;
                v.speed = dot(v.vel, fwd);
                if (impactSpd > 7.5f) {
                    v.health -= impactSpd * (v.isTruck ? 0.50f : 0.85f);
                    Vec3 sparkPos = v.pos - n3 * (prof.collisionRadius * 0.85f) + Vec3{0.0f, 0.75f, 0.0f};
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

    posXZ.x = clampf(posXZ.x, -CityWorld::CITY_HALF_EXTENT - 40.0f, CityWorld::CITY_HALF_EXTENT + 40.0f);
    posXZ.y = clampf(posXZ.y, -CityWorld::CITY_HALF_EXTENT - 40.0f, CityWorld::CITY_HALF_EXTENT + 40.0f);
    v.pos.x = posXZ.x;
    v.pos.z = posXZ.y;

    // Ground, bridge deck/ramp & water hazard check
    if (m_city) {
        float surfY = 0.0f;
        bool onBridge = false;
        if (m_city->sampleSupportSurface(v.pos.x, v.pos.z, v.pos.y, surfY, nullptr, &onBridge)) {
            // Never let wheels dip below rising bridge ramps or steep terrain even at full nitro speed
            float targetY = std::max(0.05f, surfY);
            float trackedY = lerpf(v.pos.y, targetY, clampf(dt * 24.0f, 0.0f, 1.0f));
            v.pos.y = (targetY > v.pos.y) ? targetY : trackedY;
        } else {
            float deckY = -100.0f;
            for (const auto& box : m_city->pierBoxes()) {
                if (box.containsXZ(v.pos.x, v.pos.z)) {
                    deckY = std::max(deckY, box.max.y);
                }
            }
            if (deckY > -50.0f) {
                v.pos.y = deckY;
            } else {
                v.vel *= std::max(0.0f, 1.0f - 4.0f * dt);
                v.pos.y = lerpf(v.pos.y, -1.2f, clampf(dt * 1.5f, 0.0f, 1.0f));
                if (v.playerControlled && v.pos.y < -0.35f) {
                    tryEnterOrExitVehicle();
                    m_hud.statusBanner = "VEHICLE FLOODED - SWIM TO SHORE OR BOARD A BOAT!";
                    m_bannerTimer = 3.0f;
                }
            }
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
            const float rearZ = prof.wheelOffsets[2].z;
            const float rearX = std::abs(prof.wheelOffsets[2].x);
            while (g_aux.tireSmokeAccum >= 1.0f) {
                g_aux.tireSmokeAccum -= 1.0f;
                for (float side : {-rearX, rearX}) {
                    Vec3 wheelPos = v.pos + fwd * rearZ + right * side + Vec3{0.0f, 0.18f, 0.0f};
                    spawnParticle(
                        wheelPos,
                        Vec3{randRange(-0.9f, 0.9f), randRange(0.6f, 1.6f), randRange(-0.9f, 0.9f)} - fwd * 1.2f,
                        {0.82f, 0.83f, 0.86f, 0.42f * intensity},
                        randRange(0.45f, 0.95f),
                        randRange(0.45f, 0.85f),
                        0.0f
                    );
                    // Lay down rubberized drift tire skidmark decal on asphalt/terrain/bridge!
                    if (m_city) {
                        float skidY = 0.0f;
                        Vec3 gn{0.0f, 1.0f, 0.0f};
                        if (m_city->sampleSupportSurface(wheelPos.x, wheelPos.z, v.pos.y, skidY, &gn)) {
                            Vec3 skidPos{wheelPos.x, skidY + 0.02f, wheelPos.z};
                            Vec3 velDir = v.vel.lengthSq() > 0.25f ? normalize(Vec3{v.vel.x, 0.0f, v.vel.z}) : fwd;
                            spawnDynamicDecal(
                                DecalType::TireSkidmark, skidPos, gn, velDir,
                                v.isTruck ? 0.46f : 0.34f, 0.75f, 1.45f,
                                {0.06f, 0.06f, 0.07f, clampf(0.45f + 0.40f * intensity, 0.35f, 0.85f)},
                                0.38f, 0.22f
                            );
                        }
                    }
                }
            }
        }

        if (boost && throttle > 0.2f && fwdSpeed > 4.0f && rand01() < dt * 45.0f) {
            for (float side : {-0.45f, 0.45f}) {
                Vec3 tailPos = v.pos + fwd * prof.exhaustZ + right * side + Vec3{0.0f, 0.38f, 0.0f};
                spawnParticle(
                    tailPos,
                    -fwd * randRange(6.0f, 11.0f) + Vec3{randRange(-0.5f, 0.5f), randRange(-0.2f, 0.4f), randRange(-0.5f, 0.5f)},
                    {2.6f, 3.8f, 8.5f, 0.95f},
                    randRange(0.22f, 0.40f),
                    0.12f,
                    1.0f
                );
            }
        }
    }

    // Mass-weighted vehicle-to-vehicle collisions via 64x64 flat spatial hash (heavy Box Trucks & Tanks feel unstoppable!)
    {
        const float queryPad = prof.collisionRadius + 6.0f;
        m_vehGrid.query(v.pos.x - queryPad, v.pos.z - queryPad, v.pos.x + queryPad, v.pos.z + queryPad, [&](int32_t otherIdx) {
            if (otherIdx < 0 || static_cast<size_t>(otherIdx) >= m_vehicles.size()) return;
            Vehicle& other = m_vehicles[static_cast<size_t>(otherIdx)];
            if (&other == &v || other.isBoat) return;
            if ((other.isJet || other.isHeli) && std::abs(other.pos.y - v.pos.y) > 4.5f) return;
            const VehicleProfile& otherProf = getVehicleProfile(other.bodyMesh);
            const float radiusSum = (prof.collisionRadius + otherProf.collisionRadius) * 0.86f;
            float dx = v.pos.x - other.pos.x;
            float dz = v.pos.z - other.pos.z;
            float distSq = dx * dx + dz * dz;
            if (distSq < radiusSum * radiusSum && distSq > 1e-5f) {
                float dist = std::sqrt(distSq);
                Vec3 n{dx / dist, 0.0f, dz / dist};
                float overlap = radiusSum - dist;

                const float invMassA = 1.0f / prof.mass;
                const float invMassB = 1.0f / otherProf.mass;
                const float invSum = invMassA + invMassB;
                const float shareA = invMassA / invSum;
                const float shareB = invMassB / invSum;

                v.pos += n * (overlap * shareA * 1.04f);
                other.pos -= n * (overlap * shareB * 1.04f);

                Vec3 relVel = v.vel - other.vel;
                float sepVel = dot(relVel, n);
                if (sepVel < 0.0f) {
                    float imp = -sepVel * 1.42f;
                    v.vel += n * (imp * shareA);
                    other.vel -= n * (imp * shareB);
                    v.speed = dot(v.vel, fwd);
                    other.speed = dot(other.vel, forwardFromYaw(other.yaw));

                    if (-sepVel > 7.0f) {
                        float baseDmg = (-sepVel) * 0.95f;
                        v.health -= baseDmg * shareA * 1.25f;
                        other.health -= baseDmg * shareB * 1.85f;
                        Vec3 hitP = (v.pos + other.pos) * 0.5f + Vec3{0.0f, 0.80f, 0.0f};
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
                                addWantedHeat(0.32f, "RAMMED POLICE CRUISER");
                            } else if (-sepVel > 13.0f) {
                                addWantedHeat(0.12f, "RECKLESS COLLISION");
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
        });
    }

    // Check vehicle hitting pedestrians (or re-impacting fallen ragdoll bodies!) at speed via 64x64 flat spatial hash
    if (std::abs(v.speed) > 4.2f) {
        const float hitR = prof.collisionRadius + 0.30f;
        const float hitRSq = hitR * hitR;
        const float pedPad = hitR + 1.0f;
        const float absSpd = std::abs(v.speed);
        m_pedGrid.query(v.pos.x - pedPad, v.pos.z - pedPad, v.pos.x + pedPad, v.pos.z + pedPad, [&](int32_t pedIdx) {
            if (pedIdx < 0 || static_cast<size_t>(pedIdx) >= m_peds.size()) return;
            Pedestrian& ped = m_peds[static_cast<size_t>(pedIdx)];
            if (ped.inAmbulance || ped.ragImpactCooldown > 0.0f) return;
            if (v.isAmbulance && v.emsState != 0 && pedIdx == v.emsTargetPedIdx) return;
            if (!ped.alive && !ped.ragdolled) return;
            if (distanceSqXZ(ped.pos, v.pos) < hitRSq && std::abs(ped.pos.y - v.pos.y) < 2.2f) {
                Vec3 pushDir = ped.pos - v.pos;
                pushDir.y = 0.0f;
                if (pushDir.lengthSq() < 1e-4f) pushDir = fwd;
                else pushDir = normalize(pushDir);
                // Blend outward radial knock + vehicle forward velocity so cars launch bodies realistically!
                Vec3 vDir = (v.vel.lengthSq() > 0.5f) ? normalize(Vec3{v.vel.x, 0.0f, v.vel.z}) : fwd;
                Vec3 launchDir = normalize(pushDir * 0.55f + vDir * 0.85f);
                float horizSpd = clampf(absSpd * 0.78f + 3.2f, 4.5f, 22.0f);
                float upSpd    = clampf(absSpd * 0.34f + 2.2f, 2.8f, 10.5f);
                Vec3 impulse   = launchDir * horizSpd + Vec3{0.0f, upSpd, 0.0f};

                bool wasAlive = ped.alive;
                if (wasAlive) {
                    ped.health -= absSpd * 4.8f;
                    ped.panicked = true;
                }
                triggerPedRagdoll(ped, impulse, clampf(absSpd * 0.22f, 1.0f, 3.2f), true);
                ped.ragImpactCooldown = 0.35f;

                if (v.playerControlled && m_audio) {
                    m_audio->playImpact(clampf(absSpd / 18.0f, 0.35f, 1.0f));
                }
                if (wasAlive && v.playerControlled) {
                    if (!ped.alive) {
                        m_hud.score += ped.isCop ? 100 : 25;
                        addWantedHeat(ped.isCop ? 0.65f : 0.28f, ped.isCop ? "OFFICER DOWN" : "HIT AND RUN");
                    } else {
                        addWantedHeat(ped.isCop ? 0.30f : 0.12f, "RECKLESS DRIVING");
                    }
                }
            }
        });
    }

    // Smoke when damaged; explode at 0 HP
    if (v.health < prof.maxHealth * 0.35f && !v.wrecked && rand01() < dt * 10.0f) {
        Vec3 hood = v.pos + fwd * prof.hoodSmokeZ + Vec3{0.0f, prof.hoodSmokeY, 0.0f};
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
        spawnExplosion(v.pos + Vec3{0.0f, 0.95f, 0.0f});
    }
}

// ============================================================================
// GameWorld::updateTankPhysics (Drivable M1A2 Battle Tank + Rotating 120mm Turret!)
// ============================================================================
void GameWorld::updateTankPhysics(Vehicle& t, float dt, float throttle, float steer, const InputState& input) {
    t.prevPos = t.pos;
    t.prevYaw = t.yaw;
    t.prevTurretYaw = t.turretYaw;
    if (t.cannonCooldown > 0.0f) t.cannonCooldown = std::max(0.0f, t.cannonCooldown - dt);
    t.recoilOffset = lerpf(t.recoilOffset, 0.0f, clampf(dt * 8.5f, 0.0f, 1.0f));

    if (t.wrecked) {
        t.vel *= std::max(0.0f, 1.0f - 4.0f * dt);
        t.speed = 0.0f;
        return;
    }

    const VehicleProfile& prof = getVehicleProfile(MeshID::TankHull);

    // Neutral-steer heavy track turning even at zero forward speed!
    t.yaw = wrapAngle(t.yaw - steer * prof.steerRate * dt);
    Vec3 fwd = forwardFromYaw(t.yaw);
    Vec3 right = rightFromYaw(t.yaw);

    float fwdSpeed = dot(t.vel, fwd);
    const float targetAccel = (throttle > 0.05f) ? prof.engineAccel : (throttle < -0.05f ? -prof.engineAccel * 0.72f : 0.0f);
    if (std::abs(throttle) > 0.05f) {
        fwdSpeed += targetAccel * dt;
    } else {
        float drag = std::min(std::abs(fwdSpeed), 18.0f * dt);
        fwdSpeed -= (fwdSpeed >= 0.0f ? drag : -drag);
    }
    if (input.isDown(VK_SPACE)) {
        float brk = std::min(std::abs(fwdSpeed), prof.brakeDecel * dt);
        fwdSpeed -= (fwdSpeed >= 0.0f ? brk : -brk);
    }
    fwdSpeed = clampf(fwdSpeed, -prof.maxRevSpeed, prof.maxFwdSpeed);

    // Heavy tracked lateral grip -> zero unwanted sliding on steep hills
    float latSpeed = dot(t.vel, right);
    latSpeed *= std::exp(-prof.lateralGrip * dt);
    t.vel = fwd * fwdSpeed + right * latSpeed;
    t.speed = fwdSpeed;

    Vec2 nextXZ{t.pos.x + t.vel.x * dt, t.pos.z + t.vel.z * dt};
    nextXZ.x = clampf(nextXZ.x, -kWorldOuterLimit + 20.0f, kWorldOuterLimit - 20.0f);
    nextXZ.y = clampf(nextXZ.y, -kWorldOuterLimit + 20.0f, kWorldOuterLimit - 20.0f);

    // Tank effortlessly flattens ALL street props & Zoo/Graveyard fences BEFORE solid collision!
    if (std::abs(t.speed) > 1.2f) {
        smashPropsAlongMotion({nextXZ.x, t.pos.y, nextXZ.y}, t.vel, prof.collisionRadius + 0.85f, true, true);
    }

    if (m_city) {
        Vec2 colN{};
        if (m_city->resolveCircleCollision(nextXZ, prof.collisionRadius, t.pos.y, prof.bodyHeight, &colN)) {
            float vn = t.vel.x * colN.x + t.vel.z * colN.y;
            if (vn < 0.0f) {
                t.vel.x -= colN.x * vn * 1.15f;
                t.vel.z -= colN.y * vn * 1.15f;
                t.speed = dot(t.vel, fwd);
            }
        }
    }

    t.pos.x = nextXZ.x;
    t.pos.z = nextXZ.y;

    float groundY = CityWorld::GROUND_LEVEL;
    Vec3 groundN{0.0f, 1.0f, 0.0f};
    if (m_city) {
        if (m_city->sampleSupportSurface(t.pos.x, t.pos.z, t.pos.y, groundY, &groundN)) {
            t.pos.y = lerpf(t.pos.y, groundY, clampf(dt * 14.0f, 0.0f, 1.0f));
        } else {
            t.pos.y = std::max(0.15f, m_city->getGroundHeight(t.pos.x, t.pos.z));
        }
    }
    float targetPitch = -std::asin(clampf(dot(groundN, fwd), -0.45f, 0.45f));
    float targetRoll  =  std::asin(clampf(dot(groundN, right), -0.35f, 0.35f));
    t.pitch = lerpf(t.pitch, targetPitch, clampf(dt * 7.5f, 0.0f, 1.0f));
    t.roll  = lerpf(t.roll,  targetRoll,  clampf(dt * 7.5f, 0.0f, 1.0f));

    // Independent mouse-aimed turret slew!
    t.turretYaw   = approachAngle(t.turretYaw, m_camera.yaw, dt * 3.8f);
    t.turretPitch = lerpf(t.turretPitch, clampf(-m_camera.pitch, -0.42f, 0.14f), clampf(dt * 6.5f, 0.0f, 1.0f));

    // Fire 120mm High-Explosive Main Cannon on LMB!
    if (input.mouseDown(0) && t.cannonCooldown <= 0.0f) {
        Vec3 aimDir = normalize(Vec3{
            std::sin(t.turretYaw) * std::cos(-t.turretPitch),
            std::sin(-t.turretPitch),
            std::cos(t.turretYaw) * std::cos(-t.turretPitch)
        });
        Vec3 turretPivot = t.pos + Vec3{0.0f, 2.09f, 0.0f};
        Vec3 muzzlePos   = turretPivot + aimDir * 6.25f;

        Projectile shell{};
        shell.pos         = muzzlePos;
        shell.prevPos     = muzzlePos;
        shell.vel         = aimDir * 155.0f;
        shell.life        = 4.0f;
        shell.damage      = 265.0f;
        shell.blastRadius = 18.0f;
        shell.yaw         = t.turretYaw;
        shell.pitch       = t.turretPitch;
        shell.kind        = 2; // 120mm Tank HE Shell
        shell.fromPlayer  = true;
        m_projectiles.push_back(shell);

        t.cannonCooldown = 1.65f;
        t.recoilOffset   = 0.52f;
        t.pitch         -= 0.055f;
        m_recoilPitch    = std::min(0.16f, m_recoilPitch + 0.07f);
        m_muzzleFlashTimer = 0.14f;
        m_muzzleWorldPos   = muzzlePos;

        if (m_audio) m_audio->playGunshot(4);
        // Huge tank muzzle blast fireball & shockwave dust
        for (int s = 0; s < 18; ++s) {
            spawnParticle(
                muzzlePos + aimDir * randRange(0.0f, 1.4f),
                aimDir * randRange(8.0f, 22.0f) + Vec3{randRange(-4.5f, 4.5f), randRange(-2.0f, 4.5f), randRange(-4.5f, 4.5f)},
                (s < 10) ? Vec4{11.0f, 6.2f, 1.4f, 1.0f} : Vec4{0.35f, 0.33f, 0.30f, 0.72f},
                randRange(0.45f, 1.35f),
                (s < 10) ? 0.22f : 0.85f,
                (s < 10) ? 1.0f : 0.0f
            );
        }
        addWantedHeat(0.65f, "TANK CANNON FIRE");
    }

    // Tank crushes & launches civilian/police vehicles on impact via 64x64 flat spatial hash!
    {
        const float queryPad = prof.collisionRadius + 6.0f;
        m_vehGrid.query(t.pos.x - queryPad, t.pos.z - queryPad, t.pos.x + queryPad, t.pos.z + queryPad, [&](int32_t otherIdx) {
            if (otherIdx < 0 || static_cast<size_t>(otherIdx) >= m_vehicles.size()) return;
            Vehicle& other = m_vehicles[static_cast<size_t>(otherIdx)];
            if (&other == &t || other.isBoat || ((other.isJet || other.isHeli) && std::abs(other.pos.y - t.pos.y) > 4.5f)) return;
            const VehicleProfile& op = getVehicleProfile(other.bodyMesh);
            float rSum = (prof.collisionRadius + op.collisionRadius) * 0.88f;
            float dx = other.pos.x - t.pos.x;
            float dz = other.pos.z - t.pos.z;
            float dSq = dx * dx + dz * dz;
            if (dSq < rSum * rSum && dSq > 1e-4f) {
                float d = std::sqrt(dSq);
                Vec3 push{dx / d, 0.0f, dz / d};
                other.pos += push * (rSum - d + 0.25f);
                float ramSpeed = std::max(8.0f, std::abs(t.speed) * 1.45f);
                other.vel = push * ramSpeed + Vec3{0.0f, 3.2f, 0.0f};
                other.speed = dot(other.vel, forwardFromYaw(other.yaw));
                if (!other.isTank && std::abs(t.speed) > 3.0f) {
                    other.health -= 180.0f * dt * 4.0f + std::abs(t.speed) * 7.5f;
                    if (other.health <= 0.0f && !other.wrecked) {
                        other.wrecked = true;
                        other.occupiedByAI = false;
                        other.sirenOn = false;
                        m_hud.score += other.isPolice ? 250 : 125;
                        addWantedHeat(other.isPolice ? 1.0f : 0.45f, "CRUSHED VEHICLE WITH TANK");
                        spawnExplosion(other.pos + Vec3{0.0f, 0.9f, 0.0f}, 1.0f, true);
                    }
                }
            }
        });
    }

    // Ragdoll any pedestrians in the tank's path (with Y-height & cooldown guards via 64x64 spatial hash)
    if (std::abs(t.speed) > 1.8f) {
        const float hitR = prof.collisionRadius + 0.55f;
        const float hitRSq = hitR * hitR;
        const float pedPad = hitR + 1.0f;
        m_pedGrid.query(t.pos.x - pedPad, t.pos.z - pedPad, t.pos.x + pedPad, t.pos.z + pedPad, [&](int32_t pedIdx) {
            if (pedIdx < 0 || static_cast<size_t>(pedIdx) >= m_peds.size()) return;
            Pedestrian& ped = m_peds[static_cast<size_t>(pedIdx)];
            if (ped.inAmbulance || ped.ragImpactCooldown > 0.0f) return;
            if (!ped.alive && !ped.ragdolled) return;
            if (std::abs(ped.pos.y - t.pos.y) > 2.6f) return;
            if (distanceSqXZ(ped.pos, t.pos) < hitRSq) {
                ped.health = 0.0f;
                Vec3 away = normalize(Vec3{ped.pos.x - t.pos.x, 0.0f, ped.pos.z - t.pos.z} + fwd * 0.5f);
                triggerPedRagdoll(ped, away * 12.0f + Vec3{0.0f, 5.5f, 0.0f}, 2.4f, true);
                ped.ragImpactCooldown = 0.35f;
            }
        });
    }
}

// ============================================================================
// GameWorld::updateJetPhysics (Pilotable F-22 Strike Jet + Twin AGM Missiles!)
// ============================================================================
void GameWorld::updateJetPhysics(Vehicle& j, float dt, const InputState& input) {
    j.prevPos = j.pos;
    j.prevYaw = j.yaw;
    if (j.cannonCooldown > 0.0f) j.cannonCooldown = std::max(0.0f, j.cannonCooldown - dt);
    if (j.fireCooldown > 0.0f) j.fireCooldown = std::max(0.0f, j.fireCooldown - dt);

    if (j.wrecked) {
        j.vel.y -= kGravity * dt;
        j.pos += j.vel * dt;
        return;
    }

    const VehicleProfile& prof = getVehicleProfile(MeshID::FighterJet);

    // Throttle control: W accelerates, S airbrakes/slows, Shift engages Afterburner!
    const bool afterburner = input.isDown(VK_SHIFT) && input.isDown('W');
    if (input.isDown('W')) {
        j.throttleLevel = clampf(j.throttleLevel + dt * 0.85f, 0.0f, 1.0f);
    } else if (input.isDown('S')) {
        j.throttleLevel = clampf(j.throttleLevel - dt * 0.95f, 0.0f, 1.0f);
    } else {
        // Gentle cruise hold while airborne
        float groundY0 = m_city ? std::max(0.2f, m_city->getGroundHeight(j.pos.x, j.pos.z)) : CityWorld::GROUND_LEVEL;
        if (j.pos.y > groundY0 + 3.5f) {
            j.throttleLevel = lerpf(j.throttleLevel, 0.45f, clampf(dt * 0.6f, 0.0f, 1.0f));
        } else {
            j.throttleLevel = clampf(j.throttleLevel - dt * 0.45f, 0.0f, 1.0f);
        }
    }

    const float targetSpeed = j.throttleLevel * (afterburner ? prof.maxFwdSpeed * 1.22f : prof.maxFwdSpeed);
    const float accelRate   = (targetSpeed > j.speed) ? (afterburner ? 52.0f : 34.0f) : 26.0f;
    if (j.speed < targetSpeed) j.speed = std::min(targetSpeed, j.speed + accelRate * dt);
    else                       j.speed = std::max(targetSpeed, j.speed - accelRate * dt);

    // Determine ground/sea clearance underneath jet
    float surfY = sampleOceanWaveHeight(j.pos.x, j.pos.z, m_simTime) + 1.4f;
    if (m_city) {
        float gH = 0.0f;
        if (m_city->sampleSupportSurface(j.pos.x, j.pos.z, j.pos.y + 2.0f, gH)) {
            surfY = std::max(surfY, gH);
        }
    }
    const bool airborne = (j.pos.y > surfY + 1.2f) || (j.speed > 32.0f);

    // Intuitive GTA-style hybrid flight controls:
    //   A/D = bank & turn, SPACE = pull nose up / climb, CTRL/C = pitch nose down / dive
    //   Mouse look also gently steers pitch/yaw when cursor is locked so aiming missiles is effortless!
    float turnInput = 0.0f;
    if (input.isDown('A')) turnInput -= 1.0f;
    if (input.isDown('D')) turnInput += 1.0f;

    float pitchInput = 0.0f;
    if (input.isDown(VK_SPACE)) pitchInput += 1.0f;
    if (input.isDown(VK_CONTROL) || input.isDown('C')) pitchInput -= 1.0f;

    if (airborne) {
        // Yaw & crisp banked roll
        float yawRate = 1.65f * clampf(j.speed / 35.0f, 0.45f, 1.25f);
        j.yaw = wrapAngle(j.yaw - turnInput * yawRate * dt);

        // Gently follow camera yaw/pitch when player aims with mouse and isn't overriding with A/D/Space/Ctrl
        if (std::abs(turnInput) < 0.05f && g_aux.camManualLookCooldown > 0.8f) {
            float dYaw = wrapAngle(m_camera.yaw - j.yaw);
            j.yaw = wrapAngle(j.yaw + clampf(dYaw, -1.2f, 1.2f) * dt * 1.8f);
            turnInput = clampf(-dYaw * 0.9f, -0.75f, 0.75f);
        }

        float targetRoll = clampf(-turnInput * 0.95f, -1.02f, 1.02f);
        j.roll = lerpf(j.roll, targetRoll, clampf(dt * 4.8f, 0.0f, 1.0f));

        // Pitch: negative j.pitch tilts +Z nose UP in right-handed Mat4::rotateX(pitch)
        if (std::abs(pitchInput) > 0.05f) {
            j.pitch = clampf(j.pitch - pitchInput * 1.25f * dt, -0.88f, 0.82f);
        } else if (g_aux.camManualLookCooldown > 0.8f) {
            float desiredPitch = clampf(-m_camera.pitch, -0.78f, 0.75f);
            j.pitch = lerpf(j.pitch, desiredPitch, clampf(dt * 2.6f, 0.0f, 1.0f));
        } else {
            // Smooth auto-leveling when hands off stick
            j.pitch = lerpf(j.pitch, -0.02f, clampf(dt * 1.8f, 0.0f, 1.0f));
        }

        // Smooth auto-lift-off when accelerating above 32 m/s on runway!
        if (j.pos.y <= surfY + 1.5f && j.speed > 34.0f && j.pitch > -0.14f && pitchInput >= 0.0f) {
            j.pitch = lerpf(j.pitch, -0.22f, clampf(dt * 3.5f, 0.0f, 1.0f));
        }
    } else {
        // Taxiing smoothly on ground/runway
        float steerRate = 1.45f * clampf(j.speed / 12.0f, 0.25f, 1.0f);
        j.yaw   = wrapAngle(j.yaw - turnInput * steerRate * dt);
        j.roll  = lerpf(j.roll, 0.0f, clampf(dt * 6.0f, 0.0f, 1.0f));
        j.pitch = lerpf(j.pitch, 0.0f, clampf(dt * 6.0f, 0.0f, 1.0f));
    }

    // 3D Flight Velocity along jet nose (+Z rotated by yaw & pitch)
    const float climbAngle = -j.pitch; // positive = climbing up
    Vec3 noseDir = normalize(Vec3{
        std::sin(j.yaw) * std::cos(climbAngle),
        std::sin(climbAngle),
        std::cos(j.yaw) * std::cos(climbAngle)
    });
    Vec3 wingRight = rightFromYaw(j.yaw);

    // Aerodynamic lift & gentle gravity sink if stalling (< 24 m/s airborne)
    Vec3 targetVel = noseDir * j.speed;
    if (airborne && j.speed < 24.0f) {
        float stall = clampf((24.0f - j.speed) / 24.0f, 0.0f, 1.0f);
        targetVel.y -= stall * 9.5f;
    }
    float vBlend = clampf(dt * 5.2f, 0.0f, 1.0f);
    j.vel = j.vel + (targetVel - j.vel) * vBlend;
    j.pos += j.vel * dt;

    // World bounds & sky ceiling (380m) with smooth auto-turnback
    constexpr float kAirLimit = CityWorld::CITY_HALF_EXTENT + 320.0f;
    j.pos.x = clampf(j.pos.x, -kAirLimit, kAirLimit);
    j.pos.z = clampf(j.pos.z, -kAirLimit, kAirLimit);
    j.pos.y = clampf(j.pos.y, surfY, 380.0f);

    // Forgiving touchdown / ground & building deflection
    if (j.pos.y <= surfY + 0.05f) {
        j.pos.y = surfY;
        if (j.vel.y < 0.0f) j.vel.y = 0.0f;
        if (j.pitch > 0.0f) j.pitch = 0.0f;
    }

    // Building collision avoidance/deflection in mid-air (with explosive impact if slamming straight into a skyscraper!)
    if (m_city) {
        Vec2 jxz{j.pos.x, j.pos.z};
        Vec2 colN{};
        if (m_city->resolveCircleCollision(jxz, 4.6f, j.pos.y + 0.5f, 3.0f, &colN)) {
            j.pos.x = jxz.x;
            j.pos.z = jxz.y;
            float impactSpd = -(j.vel.x * colN.x + j.vel.z * colN.y);
            if (impactSpd > 14.0f) {
                j.vel.x += colN.x * impactSpd * 1.45f;
                j.vel.z += colN.y * impactSpd * 1.45f;
                j.speed *= 0.65f;
                j.health -= impactSpd * 1.4f;
                if (m_audio) m_audio->playImpact(1.2f);
                // Knock chunks off skyscraper if jet clips it!
                damageEnvironmentAt(j.pos, 10.0f, impactSpd * 3.0f, true);
                if (j.health <= 0.0f && !j.wrecked) {
                    j.wrecked = true;
                    j.occupiedByAI = false;
                    j.sirenOn = false;
                    if (j.playerControlled) {
                        tryEnterOrExitVehicle();
                        m_hud.statusBanner = "F-22 DESTROYED - EMERGENCY EJECTION!";
                        m_bannerTimer = 3.5f;
                    }
                    spawnExplosion(j.pos, 1.5f, true);
                    return;
                }
            }
        }
    }

    // Twin glowing afterburner exhaust plumes!
    if (j.throttleLevel > 0.25f) {
        for (float sx : {-0.66f, 0.66f}) {
            Vec3 nozzle = j.pos - noseDir * 7.25f + wingRight * sx + Vec3{0.0f, 1.56f, 0.0f};
            spawnParticle(
                nozzle,
                -noseDir * (14.0f + j.speed * 0.3f) + Vec3{randRange(-0.5f, 0.5f), randRange(-0.4f, 0.4f), randRange(-0.5f, 0.5f)},
                afterburner ? Vec4{4.2f, 6.5f, 12.0f, 1.0f} : Vec4{10.5f, 4.8f, 1.2f, 0.95f},
                afterburner ? randRange(0.55f, 0.95f) : randRange(0.32f, 0.55f),
                0.09f,
                1.0f
            );
        }
    }

    // Left Click (LMB): Fire alternating underwing Air-to-Ground Missiles!
    if (input.mouseDown(0) && j.cannonCooldown <= 0.0f) {
        float sideSign = (j.missileSide == 0) ? -1.0f : 1.0f;
        j.missileSide = 1 - j.missileSide;

        // Aim toward crosshair target if pointing forward, else straight along jet nose
        Vec3 missileDir = noseDir;
        if (dot(m_camera.forward, noseDir) > 0.65f) {
            missileDir = normalize(noseDir + (m_camera.forward - noseDir) * 0.65f);
        }

        Vec3 launchPos = j.pos + noseDir * 1.8f + wingRight * (sideSign * 3.4f) + Vec3{0.0f, 0.92f, 0.0f};
        float mYaw   = std::atan2(missileDir.x, missileDir.z);
        float mPitch = -std::asin(clampf(missileDir.y, -0.95f, 0.95f));

        Projectile m{};
        m.pos         = launchPos;
        m.prevPos     = launchPos;
        m.vel         = missileDir * (std::max(j.speed, 30.0f) + 155.0f);
        m.life        = 5.0f;
        m.damage      = 245.0f;
        m.blastRadius = 18.5f;
        m.yaw         = mYaw;
        m.pitch       = mPitch;
        m.kind        = 3; // Jet AGM Missile
        m.fromPlayer  = true;
        m_projectiles.push_back(m);

        j.cannonCooldown = 0.36f;
        if (m_audio) m_audio->playGunshot(5);
        for (int s = 0; s < 8; ++s) {
            spawnParticle(
                launchPos,
                -missileDir * randRange(5.0f, 14.0f) + Vec3{randRange(-1.5f, 1.5f), randRange(-1.2f, 1.2f), randRange(-1.5f, 1.5f)},
                (s < 4) ? Vec4{9.5f, 5.8f, 1.6f, 1.0f} : Vec4{0.82f, 0.84f, 0.86f, 0.72f},
                randRange(0.28f, 0.65f),
                0.35f,
                (s < 4) ? 1.0f : 0.0f
            );
        }
        addWantedHeat(0.45f, "AIR-TO-GROUND MISSILE STRIKE");
    }

    // Right Click (RMB): Rapid 20mm nose autocannon bursts!
    if (input.mouseDown(1) && j.fireCooldown <= 0.0f) {
        Vec3 gunPos = j.pos + noseDir * 8.4f + Vec3{0.0f, 1.48f, 0.0f};
        Vec3 gunDir = (dot(m_camera.forward, noseDir) > 0.70f) ? m_camera.forward : noseDir;
        Projectile br{};
        br.pos        = gunPos;
        br.prevPos    = gunPos;
        br.vel        = gunDir * 340.0f;
        br.life       = 1.6f;
        br.damage     = 42.0f;
        br.fromPlayer = true;
        m_projectiles.push_back(br);
        j.fireCooldown = 0.075f;
        if (m_audio) m_audio->playGunshot(1);
    }

    // Smash ground props if taxiing into them on runway
    if (!airborne && j.speed > 4.0f) {
        smashPropsAlongMotion(j.pos, j.vel, 5.2f, true, true);
    }
}

// ============================================================================
// GameWorld::updateDragonPhysics (Tri-Mode Land / Sea / Air Rideable Fire & Water Dragons!)
//   - LAND MODE (0): Quadruped walk/sprint on terrain & roads, folded wings; [SPACE] launches to Air!
//   - SEA MODE  (1): Serpentine ocean swimming w/ hydrofoil wings & live wave wakes; [SPACE] breaches to Air!
//   - AIR MODE  (2): Full soaring flight w/ deep rhythmic flapping wings; descend to land or splash into Sea!
//   - Fire Dragon:  [LMB] Explosive Fireballs, [RMB] Roaring Flame Breath
//   - Water Dragon: [LMB] Crackling Lightning Bolts, [RMB] Continuous Chain-Lightning Arc Stream!
// ============================================================================
void GameWorld::updateDragonPhysics(Vehicle& d, float dt, const InputState& input) {
    d.prevPos = d.pos;
    d.prevYaw = d.yaw;
    d.prevWingFlapPhase = d.wingFlapPhase;
    d.prevDragonModeBlend = d.dragonModeBlend;
    d.prevDragonAnimAmp = d.dragonAnimAmp;
    if (d.cannonCooldown > 0.0f) d.cannonCooldown = std::max(0.0f, d.cannonCooldown - dt);
    if (d.fireCooldown   > 0.0f) d.fireCooldown   = std::max(0.0f, d.fireCooldown - dt);
    if (d.fireBreathTimer > 0.0f) d.fireBreathTimer = std::max(0.0f, d.fireBreathTimer - dt);

    if (d.wrecked) {
        d.vel.y -= kGravity * dt;
        d.pos += d.vel * dt;
        return;
    }

    const VehicleProfile& prof = getVehicleProfile(d.bodyMesh);
    const bool boostHeld = input.isDown(VK_SHIFT) && input.isDown('W');
    float turnInput = 0.0f;
    if (input.isDown('A')) turnInput -= 1.0f;
    if (input.isDown('D')) turnInput += 1.0f;

    float pitchInput = 0.0f;
    if (input.isDown(VK_SPACE)) pitchInput += 1.0f;
    if (input.isDown(VK_CONTROL) || input.isDown('C')) pitchInput -= 1.0f;

    // Sample ocean wave surface & solid ground/bridge/cave floor underneath
    const float waveY = sampleOceanWaveHeight(d.pos.x, d.pos.z, m_simTime);
    const bool overDeepWater = m_city && m_city->isWater(d.pos.x, d.pos.z) && m_city->getWaterDepth(d.pos.x, d.pos.z) > 0.65f;
    float landY = CityWorld::GROUND_LEVEL;
    bool hasSolidSupport = false;
    if (m_city) {
        if (m_city->sampleSupportSurface(d.pos.x, d.pos.z, d.pos.y + 3.0f, landY)) {
            hasSolidSupport = true;
        } else {
            landY = m_city->getGroundHeight(d.pos.x, d.pos.z);
        }
    }
    const bool inSeaZone = overDeepWater && (!hasSolidSupport || landY < waveY - 0.35f);
    const float surfY = inSeaZone ? (waveY - 0.58f) : std::max(landY, waveY + 0.10f);

    // ---- Tri-Mode Transition Logic (0 = Land, 1 = Sea, 2 = Air) ----
    if (d.dragonMoveMode == 2) {
        // AIR -> LAND / SEA when touching down cleanly or diving onto the surface!
        if (d.pos.y <= surfY + 0.55f && (pitchInput <= 0.0f) && (d.vel.y <= 1.2f || pitchInput < -0.5f)) {
            d.dragonMoveMode = inSeaZone ? 1u : 0u;
            d.pos.y = surfY;
            d.vel.y = 0.0f;
            d.pitch = 0.0f;
            d.roll = 0.0f;
            if (inSeaZone) {
                // Dramatic ocean splashdown spray + thunderous water impact!
                if (m_audio) m_audio->playSplash(d.pos, 1.0f);
                for (int s = 0; s < 26; ++s) {
                    float a = (float(s) / 26.0f) * TWO_PI + randRange(-0.15f, 0.15f);
                    spawnParticle(
                        {d.pos.x + std::cos(a) * 2.2f, waveY + 0.3f, d.pos.z + std::sin(a) * 2.2f},
                        {std::cos(a) * randRange(4.0f, 10.5f), randRange(3.5f, 9.5f), std::sin(a) * randRange(4.0f, 10.5f)},
                        {0.78f, 0.90f, 0.98f, 0.85f},
                        randRange(0.45f, 1.05f),
                        randRange(0.45f, 0.90f),
                        0.0f
                    );
                }
            }
        }
    } else {
        // LAND <-> SEA seamless aquatic transition when wading into/out of the ocean!
        d.dragonMoveMode = inSeaZone ? 1u : 0u;

        // Press [SPACE] on Land or Sea -> Launch / Breach smoothly into AIR FLIGHT!
        if (input.isDown(VK_SPACE)) {
            const bool breachingSea = (d.dragonMoveMode == 1);
            d.dragonMoveMode = 2u;
            d.pitch = breachingSea ? -0.34f : -0.26f;
            d.speed = std::max(std::abs(d.speed), breachingSea ? 26.0f : 22.0f);
            d.throttleLevel = std::max(d.throttleLevel, 0.55f);
            d.vel.y = breachingSea ? 17.0f : 14.5f;
            d.pos.y = std::max(d.pos.y, surfY + 0.85f);
            if (m_audio) {
                if (breachingSea) m_audio->playSplash(d.pos, 1.0f);
                else m_audio->playAnimalCall(10, d.pos, 0.85f);
            }
            if (breachingSea) {
                for (int s = 0; s < 24; ++s) {
                    float a = (float(s) / 24.0f) * TWO_PI;
                    spawnParticle(
                        {d.pos.x + std::cos(a) * 2.4f, waveY + 0.4f, d.pos.z + std::sin(a) * 2.4f},
                        {std::cos(a) * randRange(3.5f, 8.5f), randRange(5.0f, 12.0f), std::sin(a) * randRange(3.5f, 8.5f)},
                        {0.82f, 0.94f, 1.00f, 0.88f},
                        randRange(0.50f, 1.10f),
                        randRange(0.50f, 0.95f),
                        0.0f
                    );
                }
            }
        }
    }

    // ---- Mode-Specific Physics & Locomotion ----
    if (d.dragonMoveMode == 0) {
        // LAND MODE: Grounded Quadruped Walk / Predator Sprint on Terrain, Roads & Caves!
        float walkThrottle = 0.0f;
        if (input.isDown('W')) walkThrottle += 1.0f;
        if (input.isDown('S')) walkThrottle -= 0.45f;
        const float maxLandSpd = boostHeld ? 34.0f : 20.5f;
        const float tgtSpd = walkThrottle * maxLandSpd;
        const float accel = (std::abs(tgtSpd) > std::abs(d.speed)) ? 26.0f : 34.0f;
        if (d.speed < tgtSpd) d.speed = std::min(tgtSpd, d.speed + accel * dt);
        else                  d.speed = std::max(tgtSpd, d.speed - accel * dt);
        d.throttleLevel = clampf(std::abs(d.speed) / maxLandSpd, 0.0f, 1.0f);

        const float turnRate = (std::abs(d.speed) > 1.0f) ? 2.05f : 1.75f;
        const float revSign = (d.speed < -0.5f) ? -1.0f : 1.0f;
        d.yaw = wrapAngle(d.yaw - turnInput * revSign * turnRate * dt);
        d.roll = lerpf(d.roll, clampf(-turnInput * 0.14f * d.throttleLevel, -0.18f, 0.18f), clampf(dt * 6.0f, 0.0f, 1.0f));
        d.pitch = lerpf(d.pitch, 0.0f, clampf(dt * 6.5f, 0.0f, 1.0f));

        Vec3 fwd = forwardFromYaw(d.yaw);
        d.vel = fwd * d.speed;
        d.pos.x += d.vel.x * dt;
        d.pos.z += d.vel.z * dt;
        d.pos.y = lerpf(d.pos.y, surfY, clampf(dt * 12.0f, 0.0f, 1.0f));

        // Grounded quadruped stride phase & amplitude
        const float landFreq = 0.95f + std::abs(d.speed) * 0.44f;
        d.wingFlapPhase = std::fmod(d.wingFlapPhase + dt * landFreq, TWO_PI * 100.0f);
        d.dragonAnimAmp = lerpf(d.dragonAnimAmp, clampf(std::abs(d.speed) / 14.5f, 0.0f, 1.38f), clampf(dt * 8.0f, 0.0f, 1.0f));
    } else if (d.dragonMoveMode == 1) {
        // SEA MODE: Agile Aquatic Serpentine Swimming across FFT Ocean Waves!
        float swimThrottle = 0.0f;
        if (input.isDown('W')) swimThrottle += 1.0f;
        if (input.isDown('S')) swimThrottle -= 0.40f;
        const float hydroBonus = d.isWaterDragon ? 1.28f : 1.0f;
        const float maxSeaSpd = (boostHeld ? 34.0f : 21.5f) * hydroBonus;
        const float tgtSpd = swimThrottle * maxSeaSpd;
        const float accel = (std::abs(tgtSpd) > std::abs(d.speed)) ? 24.0f : 18.0f;
        if (d.speed < tgtSpd) d.speed = std::min(tgtSpd, d.speed + accel * dt);
        else                  d.speed = std::max(tgtSpd, d.speed - accel * dt);
        d.throttleLevel = clampf(std::abs(d.speed) / maxSeaSpd, 0.0f, 1.0f);

        const float turnRate = 1.95f * hydroBonus;
        d.yaw = wrapAngle(d.yaw - turnInput * turnRate * dt);
        d.roll = lerpf(d.roll, clampf(-turnInput * 0.28f * (0.35f + 0.65f * d.throttleLevel), -0.35f, 0.35f), clampf(dt * 5.0f, 0.0f, 1.0f));
        // Gentle buoyant pitch bobbing on ocean swell
        float wavePitch = std::sin(m_simTime * 2.2f + d.pos.x * 0.08f) * 0.06f - d.throttleLevel * 0.05f;
        d.pitch = lerpf(d.pitch, wavePitch, clampf(dt * 5.0f, 0.0f, 1.0f));

        Vec3 fwd = forwardFromYaw(d.yaw);
        d.vel = fwd * d.speed;
        d.pos.x += d.vel.x * dt;
        d.pos.z += d.vel.z * dt;
        d.pos.y = lerpf(d.pos.y, surfY, clampf(dt * 9.0f, 0.0f, 1.0f));

        // Serpentine swimming undulation phase + foamy ocean wake spray!
        const float swimFreq = 2.6f + std::abs(d.speed) * 0.24f;
        d.wingFlapPhase = std::fmod(d.wingFlapPhase + dt * swimFreq, TWO_PI * 100.0f);
        d.dragonAnimAmp = lerpf(d.dragonAnimAmp, clampf(0.45f + std::abs(d.speed) / 20.0f, 0.45f, 1.38f), clampf(dt * 7.0f, 0.0f, 1.0f));

        if (std::abs(d.speed) > 3.0f && rand01() < dt * (boostHeld ? 36.0f : 20.0f)) {
            Vec3 rightV = rightFromYaw(d.yaw);
            float sideS = (rand01() < 0.5f) ? -1.0f : 1.0f;
            Vec3 sprayP = d.pos + rightV * (sideS * randRange(1.2f, 2.4f)) + fwd * randRange(-1.5f, 2.2f);
            sprayP.y = waveY + 0.18f;
            spawnParticle(
                sprayP,
                rightV * (sideS * randRange(2.0f, 5.2f)) - fwd * (d.speed * 0.22f) + Vec3{0.0f, randRange(1.4f, 3.8f), 0.0f},
                d.isWaterDragon ? Vec4{0.68f, 0.94f, 1.00f, 0.82f} : Vec4{0.84f, 0.90f, 0.95f, 0.78f},
                randRange(0.38f, 0.88f),
                randRange(0.32f, 0.65f),
                0.0f
            );
        }
    } else {
        // AIR MODE: Full Soaring Jet-Like Dragon Flight with Deep Rhythmic Flapping Wings!
        if (input.isDown('W')) {
            d.throttleLevel = clampf(d.throttleLevel + dt * 0.90f, 0.0f, 1.0f);
        } else if (input.isDown('S')) {
            d.throttleLevel = clampf(d.throttleLevel - dt * 1.05f, 0.0f, 1.0f);
        } else {
            d.throttleLevel = lerpf(d.throttleLevel, 0.44f, clampf(dt * 0.65f, 0.0f, 1.0f));
        }

        const float targetSpeed = d.throttleLevel * (boostHeld ? prof.maxFwdSpeed * 1.24f : prof.maxFwdSpeed);
        const float accelRate   = (targetSpeed > d.speed) ? (boostHeld ? 56.0f : 38.0f) : 30.0f;
        if (d.speed < targetSpeed) d.speed = std::min(targetSpeed, d.speed + accelRate * dt);
        else                       d.speed = std::max(targetSpeed, d.speed - accelRate * dt);

        float yawRate = 1.85f * clampf(d.speed / 30.0f, 0.55f, 1.30f);
        d.yaw = wrapAngle(d.yaw - turnInput * yawRate * dt);

        if (std::abs(turnInput) < 0.05f && g_aux.camManualLookCooldown > 0.8f) {
            float dYaw = wrapAngle(m_camera.yaw - d.yaw);
            d.yaw = wrapAngle(d.yaw + clampf(dYaw, -1.2f, 1.2f) * dt * 1.9f);
            turnInput = clampf(-dYaw * 0.9f, -0.75f, 0.75f);
        }

        float targetRoll = clampf(-turnInput * 0.92f, -1.00f, 1.00f);
        d.roll = lerpf(d.roll, targetRoll, clampf(dt * 5.0f, 0.0f, 1.0f));

        if (std::abs(pitchInput) > 0.05f) {
            d.pitch = clampf(d.pitch - pitchInput * 1.30f * dt, -0.90f, 0.84f);
        } else if (g_aux.camManualLookCooldown > 0.8f) {
            float desiredPitch = clampf(-m_camera.pitch, -0.80f, 0.76f);
            d.pitch = lerpf(d.pitch, desiredPitch, clampf(dt * 2.8f, 0.0f, 1.0f));
        } else {
            d.pitch = lerpf(d.pitch, -0.02f, clampf(dt * 2.0f, 0.0f, 1.0f));
        }

        const float climbAngle = -d.pitch;
        Vec3 noseDirAir = normalize(Vec3{
            std::sin(d.yaw) * std::cos(climbAngle),
            std::sin(climbAngle),
            std::cos(d.yaw) * std::cos(climbAngle)
        });
        Vec3 targetVel = noseDirAir * d.speed;
        if (pitchInput > 0.5f && d.speed < 28.0f) {
            targetVel.y += 14.0f;
        } else if (pitchInput < -0.5f && d.speed < 22.0f) {
            targetVel.y -= 14.0f;
        }
        d.vel = d.vel + (targetVel - d.vel) * clampf(dt * 5.6f, 0.0f, 1.0f);
        d.pos += d.vel * dt;

        const bool divingFast = (d.pitch > 0.25f) && (d.speed > 45.0f);
        float flapFreq = divingFast
            ? 1.1f
            : (5.4f + d.throttleLevel * 4.0f + (boostHeld ? 2.8f : 0.0f) + (pitchInput > 0.5f ? 2.4f : 0.0f));
        d.wingFlapPhase = std::fmod(d.wingFlapPhase + dt * flapFreq, TWO_PI * 100.0f);
        float targetAirAmp = divingFast ? 0.16f : (0.76f + d.throttleLevel * 0.42f + (boostHeld ? 0.22f : 0.0f));
        d.dragonAnimAmp = lerpf(d.dragonAnimAmp, clampf(targetAirAmp, 0.15f, 1.40f), clampf(dt * 6.0f, 0.0f, 1.0f));
    }

    // Smoothly blend Mode-7 GPU animation state (0=Land, 1=Sea, 2=Air)
    d.dragonModeBlend = lerpf(d.dragonModeBlend, static_cast<float>(d.dragonMoveMode), clampf(dt * 4.5f, 0.0f, 1.0f));

    constexpr float kAirLimit = CityWorld::CITY_HALF_EXTENT + 320.0f;
    d.pos.x = clampf(d.pos.x, -kAirLimit, kAirLimit);
    d.pos.z = clampf(d.pos.z, -kAirLimit, kAirLimit);
    d.pos.y = clampf(d.pos.y, surfY, 400.0f);

    if (d.pos.y <= surfY + 0.05f && d.dragonMoveMode == 2) {
        d.pos.y = surfY;
        if (d.vel.y < 0.0f) d.vel.y = 0.0f;
        if (d.pitch > 0.0f) d.pitch = 0.0f;
    }

    // Forgiving rocky cave / skyscraper collision deflection
    if (m_city) {
        Vec2 dxz{d.pos.x, d.pos.z};
        Vec2 colN{};
        if (m_city->resolveCircleCollision(dxz, 3.4f, d.pos.y + 0.6f, 3.2f, &colN)) {
            d.pos.x = dxz.x;
            d.pos.z = dxz.y;
            float impactSpd = -(d.vel.x * colN.x + d.vel.z * colN.y);
            if (impactSpd > 10.0f) {
                d.vel.x += colN.x * impactSpd * 1.25f;
                d.vel.z += colN.y * impactSpd * 1.25f;
                d.speed *= 0.72f;
                if (m_audio) m_audio->playImpact(0.95f);
                if (impactSpd > 22.0f) {
                    damageEnvironmentAt(d.pos, 9.0f, impactSpd * 2.5f, true);
                }
            }
        }
    }

    const float climbAngle = -d.pitch;
    const Vec3 noseDir = normalize(Vec3{
        std::sin(d.yaw) * std::cos(climbAngle),
        std::sin(climbAngle),
        std::cos(d.yaw) * std::cos(climbAngle)
    });

    // Compute exact world-space Dragon Open Mouth position matching the finalized AI-sculpted jaws!
    //   - Fire Dragon (dragon_fire.glb):  roaring jaws at local (-0.18, 5.66, 3.28)
    //   - Water Dragon (dragon_water.glb): sea-lung jaws at local (0.85, 4.28 - streamlineDip, 6.50)
    const Mat4 dRot = Mat4::rotateY(d.yaw) * Mat4::rotateX(d.pitch) * Mat4::rotateZ(d.roll);
    const Vec3 localMouth = d.isWaterDragon
        ? Vec3{0.85f, 4.28f - 0.35f * clampf(d.dragonModeBlend, 0.0f, 1.0f), 6.50f}
        : Vec3{-0.18f, 5.66f, 3.28f};
    const Vec3 jawPos = d.pos + dRot.transformPoint(localMouth);

    // Helper: spawn crackling jagged multi-segment 3D electric lightning arc from p0 -> p1!
    auto emitLightningArc = [&](const Vec3& p0, const Vec3& p1, int segs, float jitter, float dur) {
        Vec3 delta = p1 - p0;
        float len = delta.length();
        if (len < 0.5f) return;
        Vec3 dir = delta / len;
        Vec3 ref = (std::abs(dir.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        Vec3 rA = normalize(cross(ref, dir));
        Vec3 uA = normalize(cross(dir, rA));
        Vec3 prevP = p0;
        for (int s = 1; s <= segs; ++s) {
            float t = float(s) / float(segs);
            Vec3 curP = p0 + delta * t;
            if (s < segs) {
                float env = std::sin(t * PI);
                curP += rA * randRange(-jitter, jitter) * env + uA * randRange(-jitter, jitter) * env;
            }
            LaserBeamFx seg{};
            seg.start = prevP;
            seg.end = curP;
            seg.timer = dur;
            seg.maxTimer = dur;
            m_laserBeams.push_back(seg);
            // Occasional jagged fork branch!
            if (s > 1 && s < segs && rand01() < 0.45f) {
                Vec3 forkEnd = curP + (dir * 0.65f + rA * randRange(-0.9f, 0.9f) + uA * randRange(-0.9f, 0.9f)) * (len * 0.20f);
                LaserBeamFx br{};
                br.start = curP;
                br.end = forkEnd;
                br.timer = dur * 0.85f;
                br.maxTimer = dur;
                m_laserBeams.push_back(br);
            }
            prevP = curP;
        }
    };

    // Ambient elemental jaw sparks (fiery embers for Fire Dragon, crackling cyan arcs for Water Dragon!)
    if (boostHeld || rand01() < dt * (d.dragonMoveMode == 2 ? 18.0f : 8.0f)) {
        Vec4 sparkCol = d.isWaterDragon
            ? (boostHeld ? Vec4{4.5f, 11.5f, 15.0f, 1.0f} : Vec4{2.4f, 8.8f, 13.5f, 0.95f})
            : (boostHeld ? Vec4{12.0f, 6.4f, 1.4f, 1.0f}  : Vec4{10.0f, 4.2f, 0.8f, 0.95f});
        spawnParticle(
            jawPos,
            d.vel * 0.45f + noseDir * randRange(2.5f, 7.5f) + Vec3{randRange(-0.8f, 0.8f), randRange(-0.4f, 0.9f), randRange(-0.8f, 0.8f)},
            sparkCol,
            boostHeld ? randRange(0.45f, 0.85f) : randRange(0.22f, 0.42f),
            0.22f,
            1.0f
        );
    }

    // Left Click (LMB): Fire Dragon = Blazing Fireballs | Water Dragon = High-Voltage Crackling Lightning Bolts!
    if (input.mouseDown(0) && d.cannonCooldown <= 0.0f) {
        Vec3 fireDir = noseDir;
        if (dot(m_camera.forward, noseDir) > 0.45f) {
            fireDir = normalize(noseDir + (m_camera.forward - noseDir) * 0.78f);
        }

        float fYaw   = std::atan2(fireDir.x, fireDir.z);
        float fPitch = -std::asin(clampf(fireDir.y, -0.95f, 0.95f));

        Projectile bolt{};
        bolt.pos         = jawPos;
        bolt.prevPos     = jawPos;
        bolt.vel         = fireDir * (std::max(d.speed, 32.0f) + (d.isWaterDragon ? 195.0f : 148.0f));
        bolt.life        = 5.2f;
        bolt.damage      = d.isWaterDragon ? 310.0f : 285.0f;
        bolt.blastRadius = d.isWaterDragon ? 22.0f : 20.5f;
        bolt.yaw         = fYaw;
        bolt.pitch       = fPitch;
        bolt.kind        = d.isWaterDragon ? 6 : 5; // 6=Water Dragon Lightning Bolt, 5=Fire Dragon Fireball!
        bolt.fromPlayer  = true;
        m_projectiles.push_back(bolt);

        d.cannonCooldown = d.isWaterDragon ? 0.24f : 0.28f;
        d.fireBreathTimer = 0.38f;
        if (d.isWaterDragon) {
            if (m_audio) m_audio->playThunder(1.05f);
            // Blazing 3D forked lightning spear leaping ahead of the jaws!
            emitLightningArc(jawPos, jawPos + fireDir * 42.0f, 7, 1.95f, 0.16f);
            for (int s = 0; s < 16; ++s) {
                spawnParticle(
                    jawPos,
                    d.vel * 0.35f + fireDir * randRange(10.0f, 26.0f) + Vec3{randRange(-2.6f, 2.6f), randRange(-2.0f, 2.2f), randRange(-2.6f, 2.6f)},
                    (s < 10) ? Vec4{6.5f, 13.0f, 16.0f, 1.0f} : Vec4{1.8f, 7.2f, 14.0f, 0.92f},
                    randRange(0.45f, 1.10f),
                    randRange(0.14f, 0.34f),
                    1.0f
                );
            }
            addWantedHeat(0.45f, "DRAGON LIGHTNING STRIKE");
        } else {
            if (m_audio) m_audio->playFireball(jawPos);
            for (int s = 0; s < 14; ++s) {
                spawnParticle(
                    jawPos,
                    d.vel * 0.35f + fireDir * randRange(8.0f, 22.0f) + Vec3{randRange(-2.2f, 2.2f), randRange(-1.8f, 2.0f), randRange(-2.2f, 2.2f)},
                    (s < 8) ? Vec4{13.0f, 6.2f, 1.2f, 1.0f} : Vec4{8.5f, 2.2f, 0.4f, 0.92f},
                    randRange(0.45f, 1.15f),
                    randRange(0.18f, 0.42f),
                    1.0f
                );
            }
            addWantedHeat(0.45f, "DRAGON FIREBALL BARRAGE");
        }
    }

    // Right Click (RMB): Fire Dragon = Continuous Flame Breath | Water Dragon = Roaring Chain-Lightning Stream!
    if (input.mouseDown(1)) {
        d.fireBreathTimer = 0.28f;
        Vec3 breathDir = (dot(m_camera.forward, noseDir) > 0.45f) ? m_camera.forward : noseDir;
        if (d.isWaterDragon) {
            // Crackling 3D electric chain-lightning arcs + dazzling cyan sparks!
            if (rand01() < dt * 26.0f) {
                Vec3 endPt = jawPos + breathDir * randRange(24.0f, 44.0f) + Vec3{randRange(-3.2f, 3.2f), randRange(-2.4f, 2.4f), randRange(-3.2f, 3.2f)};
                emitLightningArc(jawPos, endPt, 6, 1.65f, 0.11f);
            }
            for (int k = 0; k < 4; ++k) {
                Vec3 spread{randRange(-0.14f, 0.14f), randRange(-0.12f, 0.12f), randRange(-0.14f, 0.14f)};
                Vec3 bDir = normalize(breathDir + spread);
                spawnParticle(
                    jawPos + bDir * randRange(0.4f, 2.0f),
                    d.vel * 0.4f + bDir * randRange(42.0f, 68.0f),
                    (k < 2) ? Vec4{8.0f, 14.5f, 16.0f, 1.0f} : Vec4{1.8f, 8.2f, 14.0f, 0.92f},
                    randRange(0.55f, 1.25f),
                    0.24f,
                    1.0f
                );
            }
            if (d.fireCooldown <= 0.0f) {
                d.fireCooldown = 0.16f;
                Vec3 shockPt = jawPos + breathDir * 22.0f;
                damageEnvironmentAt(shockPt, 14.0f, 75.0f, true);
                smashPropsAlongMotion(jawPos + breathDir * 14.0f, breathDir * 28.0f, 8.5f, true, true);
                float kt = 0.0f;
                bool kWeak = false;
                if (rayHitKaiju(jawPos, breathDir, 72.0f, kt, kWeak)) {
                    damageKaiju(240.0f * (kWeak ? 1.5f : 1.0f), jawPos + breathDir * kt, true);
                }
                float st = 0.0f;
                if (rayHitGhostShip(jawPos, breathDir, 78.0f, st)) {
                    damageGhostShip(260.0f, jawPos + breathDir * st, true);
                }
                float wdt = 0.0f;
                int wdIdx = -1;
                if (rayHitWildDragon(jawPos, breathDir, 84.0f, wdt, wdIdx)) {
                    damageWildDragon(wdIdx, 240.0f, jawPos + breathDir * wdt, true);
                }
                float lbt = 0.0f;
                bool lbWeak = false;
                if (rayHitLavaMonster(jawPos, breathDir, 80.0f, lbt, lbWeak)) {
                    damageLavaMonster(250.0f * (lbWeak ? 1.6f : 1.0f), jawPos + breathDir * lbt, true);
                }
                for (int mi = 0; mi < static_cast<int>(m_lavaBoss.minis.size()); ++mi) {
                    const auto& ml = m_lavaBoss.minis[static_cast<size_t>(mi)];
                    if (!ml.alive) continue;
                    if (distance(ml.pos, shockPt) < 15.0f) damageMiniLavaMonster(mi, 150.0f, ml.pos + Vec3{0.0f, 1.2f, 0.0f}, true);
                }
                for (int gi = 0; gi < static_cast<int>(m_ghostRaid.pirates.size()); ++gi) {
                    const auto& gp = m_ghostRaid.pirates[static_cast<size_t>(gi)];
                    if (!gp.spawned || !gp.alive) continue;
                    if (distance(gp.pos, shockPt) < 15.0f) damageGhostPirate(gi, 140.0f, gp.pos + Vec3{0.0f, 1.0f, 0.0f}, true);
                }
                if (m_audio) m_audio->playThunder(0.68f);
            }
        } else {
            for (int k = 0; k < 4; ++k) {
                Vec3 spread{randRange(-0.14f, 0.14f), randRange(-0.12f, 0.12f), randRange(-0.14f, 0.14f)};
                Vec3 bDir = normalize(breathDir + spread);
                bool hotCore = (k < 2);
                spawnParticle(
                    jawPos + bDir * randRange(0.4f, 1.6f),
                    d.vel * 0.4f + bDir * randRange(34.0f, 52.0f),
                    hotCore ? Vec4{14.0f, 7.2f, 1.6f, 1.0f} : Vec4{9.5f, 2.6f, 0.4f, 0.92f},
                    hotCore ? randRange(0.75f, 1.35f) : randRange(1.25f, 2.20f),
                    hotCore ? 0.34f : 0.52f,
                    1.0f
                );
            }
            if (d.fireCooldown <= 0.0f) {
                d.fireCooldown = 0.16f;
                Vec3 scorchPt = jawPos + breathDir * 16.0f;
                damageEnvironmentAt(scorchPt, 12.0f, 65.0f, true);
                smashPropsAlongMotion(jawPos + breathDir * 12.0f, breathDir * 24.0f, 7.5f, true, true);
                float kt = 0.0f;
                bool kWeak = false;
                if (rayHitKaiju(jawPos, breathDir, 72.0f, kt, kWeak)) {
                    damageKaiju(210.0f * (kWeak ? 1.5f : 1.0f), jawPos + breathDir * kt, true);
                }
                float st = 0.0f;
                if (rayHitGhostShip(jawPos, breathDir, 78.0f, st)) {
                    damageGhostShip(230.0f, jawPos + breathDir * st, true);
                }
                float wdt = 0.0f;
                int wdIdx = -1;
                if (rayHitWildDragon(jawPos, breathDir, 84.0f, wdt, wdIdx)) {
                    damageWildDragon(wdIdx, 220.0f, jawPos + breathDir * wdt, true);
                }
                float lbt = 0.0f;
                bool lbWeak = false;
                if (rayHitLavaMonster(jawPos, breathDir, 80.0f, lbt, lbWeak)) {
                    damageLavaMonster(220.0f * (lbWeak ? 1.6f : 1.0f), jawPos + breathDir * lbt, true);
                }
                for (int mi = 0; mi < static_cast<int>(m_lavaBoss.minis.size()); ++mi) {
                    const auto& ml = m_lavaBoss.minis[static_cast<size_t>(mi)];
                    if (!ml.alive) continue;
                    if (distance(ml.pos, scorchPt) < 14.0f) damageMiniLavaMonster(mi, 130.0f, ml.pos + Vec3{0.0f, 1.2f, 0.0f}, true);
                }
                for (int gi = 0; gi < static_cast<int>(m_ghostRaid.pirates.size()); ++gi) {
                    const auto& gp = m_ghostRaid.pirates[static_cast<size_t>(gi)];
                    if (!gp.spawned || !gp.alive) continue;
                    if (distance(gp.pos, scorchPt) < 13.5f) damageGhostPirate(gi, 130.0f, gp.pos + Vec3{0.0f, 1.0f, 0.0f}, true);
                }
                if (m_audio) m_audio->playImpact(0.55f);
            }
        }
    }

    if (d.dragonMoveMode == 0 && std::abs(d.speed) > 4.0f) {
        smashPropsAlongMotion(d.pos, d.vel, 4.8f, true, true);
    }
}

// ============================================================================
// GameWorld::updateHeliPhysics (Pilotable AH-64 Attack Chopper + Aerial Bombs!)
// ============================================================================
void GameWorld::updateHeliPhysics(Vehicle& h, float dt, const InputState& input) {
    h.prevPos = h.pos;
    h.prevYaw = h.yaw;
    if (h.cannonCooldown > 0.0f) h.cannonCooldown = std::max(0.0f, h.cannonCooldown - dt);
    if (h.fireCooldown > 0.0f) h.fireCooldown = std::max(0.0f, h.fireCooldown - dt);

    if (h.wrecked) {
        h.vel.y -= kGravity * dt;
        h.pos += h.vel * dt;
        return;
    }

    const VehicleProfile& prof = getVehicleProfile(MeshID::HelicopterBody);
    float surfY = sampleOceanWaveHeight(h.pos.x, h.pos.z, m_simTime) + 0.8f;
    if (m_city) {
        float gH = 0.0f;
        if (m_city->sampleSupportSurface(h.pos.x, h.pos.z, h.pos.y + 2.0f, gH)) {
            surfY = std::max(surfY, gH + 0.12f);
        }
    }

    // Collective vertical climb / descend (SPACE = ascend, CTRL / C = descend)
    float collectiveInput = 0.0f;
    if (input.isDown(VK_SPACE)) collectiveInput += 1.0f;
    if (input.isDown(VK_CONTROL) || input.isDown('C')) collectiveInput -= 1.0f;

    float fwdInput = 0.0f;
    if (input.isDown('W')) fwdInput += 1.0f;
    if (input.isDown('S')) fwdInput -= 1.0f;

    float yawInput = 0.0f;
    if (input.isDown('A')) yawInput -= 1.0f;
    if (input.isDown('D')) yawInput += 1.0f;

    const bool boost = input.isDown(VK_SHIFT);
    const bool airborne = (h.pos.y > surfY + 0.45f) || (collectiveInput > 0.1f);

    // Smooth collective throttle & high-speed spinning rotor blades!
    float targetThrottle = airborne ? clampf(0.55f + std::abs(fwdInput) * 0.28f + std::max(0.0f, collectiveInput) * 0.30f, 0.45f, 1.0f) : 0.25f;
    h.throttleLevel = lerpf(h.throttleLevel, targetThrottle, clampf(dt * 3.8f, 0.0f, 1.0f));
    h.rotorSpin = std::fmod(h.rotorSpin + dt * (14.0f + h.throttleLevel * 20.0f), TWO_PI * 100.0f);

    // Responsive helicopter yaw & cyclic pitch/roll tilt!
    h.yaw = wrapAngle(h.yaw - yawInput * prof.steerRate * dt);
    if (airborne && std::abs(yawInput) < 0.05f && g_aux.camManualLookCooldown > 0.8f && std::abs(fwdInput) > 0.1f) {
        float dYaw = wrapAngle(m_camera.yaw - h.yaw);
        h.yaw = wrapAngle(h.yaw + clampf(dYaw, -1.2f, 1.2f) * dt * 2.0f);
    }

    Vec3 fwd = forwardFromYaw(h.yaw);
    Vec3 right = rightFromYaw(h.yaw);

    float maxSpd = boost ? prof.maxFwdSpeed * 1.22f : prof.maxFwdSpeed;
    Vec3 desiredHorizVel = airborne ? (fwd * (fwdInput * maxSpd)) : Vec3{0.0f, 0.0f, 0.0f};
    float horizRate = (std::abs(fwdInput) > 0.05f) ? 2.8f : 2.1f; // Crisp auto-hover brake when releasing W/S!
    h.vel.x = lerpf(h.vel.x, desiredHorizVel.x, clampf(dt * horizRate, 0.0f, 1.0f));
    h.vel.z = lerpf(h.vel.z, desiredHorizVel.z, clampf(dt * horizRate, 0.0f, 1.0f));

    float targetVertVel = collectiveInput * (boost ? 24.0f : 17.5f);
    h.vel.y = lerpf(h.vel.y, targetVertVel, clampf(dt * 4.5f, 0.0f, 1.0f));
    h.speed = std::hypot(h.vel.x, h.vel.z);

    // Authentic helicopter nose-down forward tilt & banked turn roll!
    float targetPitch = airborne ? clampf(fwdInput * 0.28f, -0.26f, 0.30f) : 0.0f;
    float targetRoll  = airborne ? clampf(-yawInput * 0.34f, -0.38f, 0.38f) : 0.0f;
    h.pitch = lerpf(h.pitch, targetPitch, clampf(dt * 4.5f, 0.0f, 1.0f));
    h.roll  = lerpf(h.roll,  targetRoll,  clampf(dt * 4.5f, 0.0f, 1.0f));

    h.pos += h.vel * dt;

    constexpr float kAirLimit = CityWorld::CITY_HALF_EXTENT + 320.0f;
    h.pos.x = clampf(h.pos.x, -kAirLimit, kAirLimit);
    h.pos.z = clampf(h.pos.z, -kAirLimit, kAirLimit);
    h.pos.y = clampf(h.pos.y, surfY, 320.0f);
    if (h.pos.y <= surfY + 0.05f) {
        h.pos.y = surfY;
        if (h.vel.y < 0.0f) h.vel.y = 0.0f;
    }

    // Building collision deflection
    if (m_city) {
        Vec2 hxz{h.pos.x, h.pos.z};
        Vec2 colN{};
        if (m_city->resolveCircleCollision(hxz, 3.8f, h.pos.y + 0.4f, 3.2f, &colN)) {
            h.pos.x = hxz.x;
            h.pos.z = hxz.y;
            float vn = h.vel.x * colN.x + h.vel.z * colN.y;
            if (vn < 0.0f) {
                h.vel.x -= colN.x * vn * 1.45f;
                h.vel.z -= colN.y * vn * 1.45f;
            }
        }
    }

    // Rotor downwash dust ring when hovering low over streets/park!
    float altAboveGround = h.pos.y - surfY;
    if (altAboveGround < 9.5f && h.throttleLevel > 0.35f && rand01() < dt * 26.0f) {
        float ang = randRange(0.0f, TWO_PI);
        float rad = randRange(1.5f, 4.8f);
        Vec3 dPos{h.pos.x + std::cos(ang) * rad, surfY + 0.15f, h.pos.z + std::sin(ang) * rad};
        spawnParticle(
            dPos,
            {std::cos(ang) * randRange(5.0f, 10.0f), randRange(0.5f, 2.2f), std::sin(ang) * randRange(5.0f, 10.0f)},
            {0.62f, 0.60f, 0.56f, 0.35f},
            randRange(0.55f, 1.25f),
            randRange(0.45f, 0.85f),
            0.0f
        );
    }

    // Left Click (LMB): Drop Heavy 500lb Aerial Demolition Bombs from underwing racks (military attack chopper only — Police Helicopter is unarmed!)
    if (!h.isPolice && input.mouseDown(0) && h.cannonCooldown <= 0.0f) {
        float sideSign = (h.missileSide == 0) ? -1.0f : 1.0f;
        h.missileSide = 1 - h.missileSide;

        Vec3 dropPos = h.pos + fwd * 0.45f + right * (sideSign * 1.65f) + Vec3{0.0f, 0.68f, 0.0f};
        Vec3 dropVel = {h.vel.x * 0.85f + fwd.x * 4.5f, std::min(h.vel.y, 0.0f) - 4.0f, h.vel.z * 0.85f + fwd.z * 4.5f};

        Projectile bomb{};
        bomb.pos         = dropPos;
        bomb.prevPos     = dropPos;
        bomb.vel         = dropVel;
        bomb.life        = 9.0f;
        bomb.damage      = 340.0f;
        bomb.blastRadius = 24.0f;
        bomb.yaw         = h.yaw;
        bomb.pitch       = 0.35f; // Tilts nose-down along fall arc!
        bomb.kind        = 4;     // Helicopter Gravity Bomb!
        bomb.fromPlayer  = true;
        m_projectiles.push_back(bomb);

        h.cannonCooldown = 0.44f;
        if (m_audio) m_audio->playGunshot(6); // Descending bomb drop whistle!
        addWantedHeat(0.65f, "AERIAL BOMBING RUN");
    }

    // Right Click (RMB): Rapid 20mm chin autocannon aimed toward camera crosshair (military attack chopper only!)
    if (!h.isPolice && input.mouseDown(1) && h.fireCooldown <= 0.0f) {
        Vec3 gunPos = h.pos + fwd * 3.85f + Vec3{0.0f, 0.96f, 0.0f};
        Vec3 gunDir = (dot(m_camera.forward, fwd) > 0.35f) ? m_camera.forward : normalize(fwd + Vec3{0.0f, -0.22f, 0.0f});
        Projectile br{};
        br.pos        = gunPos;
        br.prevPos    = gunPos;
        br.vel        = gunDir * 310.0f;
        br.life       = 1.6f;
        br.damage     = 40.0f;
        br.fromPlayer = true;
        m_projectiles.push_back(br);
        h.fireCooldown = 0.085f;
        if (m_audio) m_audio->playGunshot(1);
    }
}

// ============================================================================
// GameWorld::updateAnimals (Live Animated Zoo, Forest & House Pet Dogs/Cats!)
// ============================================================================
void GameWorld::updateAnimals(float dt) {
    for (int aIdx = 0; aIdx < static_cast<int>(m_animals.size()); ++aIdx) {
        if (aIdx == m_activeAnimalIdx) continue; // Player is actively riding this Giraffe or Elephant!
        auto& a = m_animals[static_cast<size_t>(aIdx)];
        float baseSpeed = 2.0f;
        switch (a.species) {
            case AnimalSpecies::Elephant: baseSpeed = 1.55f; break;
            case AnimalSpecies::Giraffe:  baseSpeed = 2.15f; break;
            case AnimalSpecies::Lion:     baseSpeed = 2.55f; break;
            case AnimalSpecies::Bear:     baseSpeed = 2.30f; break;
            case AnimalSpecies::Zebra:    baseSpeed = 3.10f; break;
            case AnimalSpecies::Penguin:  baseSpeed = 1.35f; break;
            case AnimalSpecies::Deer:     baseSpeed = 3.40f; break;
            case AnimalSpecies::Dog:      baseSpeed = 2.65f; break;
            case AnimalSpecies::Cat:      baseSpeed = 2.05f; break;
            case AnimalSpecies::Sloth:             baseSpeed = 0.62f; break; // Adorably slow wandering & climbing city sloth!
            case AnimalSpecies::DinoTRex:          baseSpeed = 2.45f; break;
            case AnimalSpecies::DinoTriceratops:   baseSpeed = 1.85f; break;
            case AnimalSpecies::DinoBrachiosaurus: baseSpeed = 1.45f; break;
            case AnimalSpecies::Tiger:             baseSpeed = 3.35f; break;
        }

        // ---- Dedicated Sloth Tree & Building Wall Climbing AI! ----
        if (a.species == AnimalSpecies::Sloth && m_city) {
            a.climbCooldown = std::max(0.0f, a.climbCooldown - dt);
            if (a.climbState > 0) {
                // If climbing a building that was destroyed/collapsed, safely let go and return to ground!
                bool supportLost = false;
                if (a.climbIsBuilding) {
                    const auto& bldgs = m_city->destructibleBuildings();
                    if (a.climbDestructibleIdx < 0 ||
                        static_cast<size_t>(a.climbDestructibleIdx) >= bldgs.size() ||
                        bldgs[static_cast<size_t>(a.climbDestructibleIdx)].state != 0) {
                        supportLost = true;
                    }
                }
                if (supportLost) {
                    a.climbState = 0;
                    a.climbH = 0.0f;
                    a.climbPitch = 0.0f;
                    a.climbDestructibleIdx = -1;
                    a.pos.y = std::max(0.15f, m_city->getGroundHeight(a.pos.x, a.pos.z));
                    a.climbCooldown = 6.0f;
                    a.stateTimer = 4.0f;
                    continue;
                }

                // Spooked sloths climb faster up out of harm's way (or down if already high)!
                if (g_aux.threatTimer > 0.0f && distanceXZ(a.pos, g_aux.lastThreatPos) < 34.0f && a.climbState == 2) {
                    a.climbState = 1;
                    a.climbTargetH = std::min(a.climbMaxH, a.climbH + 4.0f);
                }

                float climbSpd = 0.0f;
                if (a.climbState == 1) {
                    // Climbing UP tree trunk or skyscraper facade!
                    climbSpd = 0.78f;
                    a.climbH += climbSpd * dt;
                    if (a.climbH >= a.climbTargetH) {
                        a.climbH = a.climbTargetH;
                        a.climbState = 2; // Hang & relax perched high up!
                        a.stateTimer = randRange(7.0f, 15.0f);
                    }
                } else if (a.climbState == 2) {
                    // Perched / hanging peacefully on building wall or high tree trunk!
                    a.stateTimer -= dt;
                    if (a.stateTimer <= 0.0f) {
                        if (rand01() < 0.35f && a.climbH < a.climbMaxH - 1.5f) {
                            a.climbState = 1;
                            a.climbTargetH = std::min(a.climbMaxH, a.climbH + randRange(2.5f, 7.5f));
                        } else {
                            a.climbState = 3; // Slowly climb back down
                        }
                    }
                } else if (a.climbState == 3) {
                    // Climbing DOWN back to street/park ground
                    climbSpd = 0.68f;
                    a.climbH -= climbSpd * dt;
                    if (a.climbH <= 0.06f) {
                        a.climbH = 0.0f;
                        a.climbState = 0;
                        a.climbDestructibleIdx = -1;
                        a.climbCooldown = randRange(7.0f, 16.0f);
                        a.stateTimer = randRange(5.0f, 10.0f);
                        a.homePos = a.pos;
                        a.targetXZ = {a.pos.x + a.climbNormalXZ.x * 8.0f + randRange(-6.0f, 6.0f),
                                      a.pos.z + a.climbNormalXZ.y * 8.0f + randRange(-6.0f, 6.0f)};
                    }
                }

                // Gently spiral around tree trunks while climbing; keep crisp vertical climb on building facades
                if (!a.climbIsBuilding && climbSpd > 0.01f) {
                    const float curAng = std::atan2(a.climbNormalXZ.y, a.climbNormalXZ.x);
                    const float dAng = (a.climbState == 1 ? 0.32f : -0.26f) * dt;
                    a.climbNormalXZ = {std::cos(curAng + dAng), std::sin(curAng + dAng)};
                }
                const float standOff = a.climbIsBuilding ? (0.28f * a.scale) : (a.climbRadius + 0.22f * a.scale);
                const float baseGroundY = std::max(a.climbAnchor.y, m_city->getGroundHeight(a.climbAnchor.x + a.climbNormalXZ.x * standOff,
                                                                                            a.climbAnchor.z + a.climbNormalXZ.y * standOff));
                a.pos = {
                    a.climbAnchor.x + a.climbNormalXZ.x * standOff,
                    (a.climbState == 0) ? baseGroundY : (a.climbAnchor.y + a.climbH),
                    a.climbAnchor.z + a.climbNormalXZ.y * standOff
                };
                // Face INTO the building wall or tree trunk while tilted upright vertically!
                const float faceYaw = yawFromDirXZ(-a.climbNormalXZ.x, -a.climbNormalXZ.y);
                a.yaw = approachAngle(a.yaw, faceYaw, 5.0f * dt);
                const float targetPitch = (a.climbState == 0) ? 0.0f : (-HALF_PI * 0.88f);
                a.climbPitch = lerpf(a.climbPitch, targetPitch, clampf(dt * 4.5f, 0.0f, 1.0f));
                a.speed = climbSpd;
                if (climbSpd > 0.05f) {
                    a.walkPhase += climbSpd * dt * 3.1f;
                    if (a.walkPhase > TWO_PI * 100.0f) a.walkPhase -= TWO_PI * 100.0f;
                    a.strideAmp = lerpf(a.strideAmp, 1.05f, clampf(dt * 5.0f, 0.0f, 1.0f));
                } else {
                    a.strideAmp = lerpf(a.strideAmp, 0.08f, clampf(dt * 3.5f, 0.0f, 1.0f));
                }
                a.grazePitch = lerpf(a.grazePitch, 0.14f * std::sin(m_simTime * 1.1f + static_cast<float>(a.id)), clampf(dt * 2.0f, 0.0f, 1.0f));
                continue;
            }

            // Ground-wandering sloth: smoothly return pitch to level and look for nearby trees or buildings to climb!
            a.climbPitch = lerpf(a.climbPitch, 0.0f, clampf(dt * 5.0f, 0.0f, 1.0f));
            if (a.climbCooldown <= 0.0f && !a.panicked) {
                // Check if close enough to latch onto a nearby tree trunk
                const auto& trees = m_city->squirrelSpawns();
                bool latched = false;
                for (const auto& tr : trees) {
                    const float dx = a.pos.x - tr.treePos.x;
                    const float dz = a.pos.z - tr.treePos.z;
                    const float d2 = dx * dx + dz * dz;
                    const float reach = tr.trunkRadius + 1.35f;
                    if (d2 < reach * reach && tr.trunkHeight > 2.2f) {
                        const float d = std::max(0.05f, std::sqrt(d2));
                        a.climbState = 1;
                        a.climbIsBuilding = false;
                        a.climbDestructibleIdx = -1;
                        a.climbAnchor = tr.treePos;
                        a.climbNormalXZ = {dx / d, dz / d};
                        a.climbRadius = tr.trunkRadius;
                        a.climbMaxH = std::max(2.6f, tr.trunkHeight * 0.96f);
                        a.climbH = 0.20f;
                        a.climbTargetH = randRange(a.climbMaxH * 0.65f, a.climbMaxH);
                        latched = true;
                        break;
                    }
                }
                // Otherwise check if right next to an intact building facade to latch & climb!
                if (!latched) {
                    const auto& bldgs = m_city->destructibleBuildings();
                    for (size_t bi = 0; bi < bldgs.size(); ++bi) {
                        const auto& db = bldgs[bi];
                        if (db.state != 0 || db.scale.y < 6.0f) continue;
                        const float dx = a.pos.x - db.center.x;
                        const float dz = a.pos.z - db.center.z;
                        const float maxR = std::max(db.scale.x, db.scale.z) * 0.65f + 2.2f;
                        if (dx * dx + dz * dz > maxR * maxR) continue;
                        // Transform sloth position into building local XZ
                        const float cY = std::cos(db.yaw), sY = std::sin(db.yaw);
                        const float lx =  dx * cY - dz * sY;
                        const float lz =  dx * sY + dz * cY;
                        const float hx = db.scale.x * 0.485f;
                        const float hz = db.scale.z * 0.485f;
                        const float distX = std::abs(lx) - hx;
                        const float distZ = std::abs(lz) - hz;
                        if (distX < 1.4f && distZ < 1.4f && (distX > -1.2f || distZ > -1.2f)) {
                            float clx = lx, clz = lz, lnx = 0.0f, lnz = 0.0f;
                            if (distX > distZ) {
                                lnx = (lx >= 0.0f) ? 1.0f : -1.0f;
                                clx = lnx * hx;
                                clz = clampf(lz, -hz * 0.72f, hz * 0.72f);
                            } else {
                                lnz = (lz >= 0.0f) ? 1.0f : -1.0f;
                                clz = lnz * hz;
                                clx = clampf(lx, -hx * 0.72f, hx * 0.72f);
                            }
                            const float wx = db.center.x + clx * cY + clz * sY;
                            const float wz = db.center.z - clx * sY + clz * cY;
                            const Vec2 wn{lnx * cY + lnz * sY, -lnx * sY + lnz * cY};
                            a.climbState = 1;
                            a.climbIsBuilding = true;
                            a.climbDestructibleIdx = static_cast<int32_t>(bi);
                            a.climbAnchor = {wx, db.center.y, wz};
                            a.climbNormalXZ = wn;
                            a.climbRadius = 0.0f;
                            a.climbMaxH = std::min(34.0f, std::max(4.0f, db.scale.y * 0.86f));
                            a.climbH = 0.20f;
                            a.climbTargetH = randRange(std::max(3.2f, a.climbMaxH * 0.50f), a.climbMaxH);
                            latched = true;
                            break;
                        }
                    }
                }
                if (latched) continue;

                // Actively steer ground sloths toward a nearby tree or building wall when picking a new destination!
                if (a.stateTimer <= 0.1f) {
                    float bestScore = 36.0f * 36.0f;
                    Vec2 bestAim = a.targetXZ;
                    bool foundClimbTarget = false;
                    if ((a.id & 1u) == 0u) {
                        for (const auto& tr : trees) {
                            const float d2 = distanceSqXZ(a.pos, tr.treePos);
                            if (d2 < bestScore && tr.trunkHeight > 2.2f) {
                                bestScore = d2;
                                bestAim = {tr.treePos.x, tr.treePos.z};
                                foundClimbTarget = true;
                            }
                        }
                    }
                    if (!foundClimbTarget) {
                        const auto& bldgs = m_city->destructibleBuildings();
                        for (const auto& db : bldgs) {
                            if (db.state != 0 || db.scale.y < 6.0f) continue;
                            const float d2 = distanceSqXZ(a.pos, db.center);
                            if (d2 < bestScore) {
                                bestScore = d2;
                                bestAim = {db.center.x, db.center.z};
                                foundClimbTarget = true;
                            }
                        }
                    }
                    if (foundClimbTarget) {
                        a.targetXZ = bestAim;
                        a.stateTimer = randRange(8.0f, 16.0f);
                    }
                }
            }
        }

        // Animals get spooked by nearby explosions/gunfire!
        if (g_aux.threatTimer > 0.0f && distanceXZ(a.pos, g_aux.lastThreatPos) < 42.0f) {
            a.panicked = true;
            a.stateTimer = 4.5f;
        }

        a.stateTimer -= dt;
        Vec2 toTarget{a.targetXZ.x - a.pos.x, a.targetXZ.y - a.pos.z};
        float distTgt = toTarget.length();

        if (a.panicked) {
            Vec2 away{a.pos.x - g_aux.lastThreatPos.x, a.pos.z - g_aux.lastThreatPos.z};
            float al = away.length();
            Vec2 dir = (al > 1e-3f) ? (away / al) : Vec2{std::sin(a.yaw), std::cos(a.yaw)};
            Vec2 cand{a.pos.x + dir.x * 12.0f, a.pos.z + dir.y * 12.0f};
            // Keep zoo animals & house pets inside their roam radius
            Vec2 fromHome{cand.x - a.homePos.x, cand.y - a.homePos.z};
            float fhLen = fromHome.length();
            if (fhLen > a.roamRadius) {
                cand = {a.homePos.x + (fromHome.x / fhLen) * a.roamRadius * 0.85f,
                        a.homePos.z + (fromHome.y / fhLen) * a.roamRadius * 0.85f};
            }
            a.targetXZ = cand;
            if (a.stateTimer <= 0.0f) {
                a.panicked = false;
                a.stateTimer = randRange(3.0f, 7.0f);
            }
            toTarget = {a.targetXZ.x - a.pos.x, a.targetXZ.y - a.pos.z};
            distTgt = toTarget.length();
        } else if (distTgt < (a.isPet ? 0.9f : 1.8f) || a.stateTimer <= 0.0f) {
            const float pauseChance = a.isPet ? 0.44f : 0.30f;
            if (rand01() < pauseChance) {
                // Brief natural grazing / pet sit-or-nap pause
                a.targetXZ = {a.pos.x, a.pos.z};
                a.stateTimer = a.isPet ? randRange(2.5f, 6.5f) : randRange(2.0f, 5.0f);
            } else {
                float ang = randRange(0.0f, TWO_PI);
                float minR = a.isPet ? 0.8f : 1.5f;
                float r = randRange(minR, std::max(minR + 0.5f, a.roamRadius * 0.85f));
                a.targetXZ = {a.homePos.x + std::cos(ang) * r, a.homePos.z + std::sin(ang) * r};
                a.stateTimer = a.isPet ? randRange(3.0f, 7.5f) : randRange(4.0f, 9.5f);
            }
            toTarget = {a.targetXZ.x - a.pos.x, a.targetXZ.y - a.pos.z};
            distTgt = toTarget.length();
        }

        float spd = 0.0f;
        if (distTgt > (a.isPet ? 0.45f : 0.65f)) {
            Vec2 dir = toTarget / distTgt;
            spd = a.panicked ? (baseSpeed * 2.15f) : baseSpeed;
            a.yaw = approachAngle(a.yaw, yawFromDirXZ(dir.x, dir.y), (a.panicked ? 6.5f : (a.isPet ? 5.2f : 3.2f)) * dt);
            Vec2 nextXZ{a.pos.x + std::sin(a.yaw) * spd * dt, a.pos.z + std::cos(a.yaw) * spd * dt};
            // Stay gently inside home roam bounds & on dry land (avoiding walls for yard pets)
            Vec2 off{nextXZ.x - a.homePos.x, nextXZ.y - a.homePos.z};
            float offLen = off.length();
            if (offLen > a.roamRadius) {
                nextXZ = {a.homePos.x + (off.x / offLen) * a.roamRadius,
                          a.homePos.z + (off.y / offLen) * a.roamRadius};
            }
            if (m_city && a.isPet) {
                m_city->resolveCircleCollision(nextXZ, 0.35f, a.pos.y, 0.75f);
            }
            if (!m_city || (!m_city->isWater(nextXZ.x, nextXZ.y) && (!a.isPet || !m_city->isOnRoad(nextXZ.x, nextXZ.y)))) {
                a.pos.x = nextXZ.x;
                a.pos.z = nextXZ.y;
                if (m_city) {
                    a.pos.y = std::max(0.10f, m_city->getGroundHeight(a.pos.x, a.pos.z));
                }
            }
            float phaseRate = (a.species == AnimalSpecies::Penguin) ? 5.8f
                            : (a.species == AnimalSpecies::Sloth ? 1.85f : (a.isPet ? 5.2f : 3.0f));
            a.walkPhase += spd * dt * phaseRate;
            if (a.walkPhase > TWO_PI * 100.0f) a.walkPhase -= TWO_PI * 100.0f;
        } else if (a.species == AnimalSpecies::Dog && !a.panicked) {
            // Subtle happy tail-wag rhythm while sitting/resting!
            a.walkPhase += dt * 4.5f;
            if (a.walkPhase > TWO_PI * 100.0f) a.walkPhase -= TWO_PI * 100.0f;
        }
        a.speed = spd;
        const float targetStride = clampf(spd / std::max(0.8f, baseSpeed), 0.0f, 1.35f);
        a.strideAmp = lerpf(a.strideAmp, targetStride, clampf(dt * 6.5f, 0.0f, 1.0f));
        // Grazing / sniffing head-dip when calmly paused
        const bool isGrazing = (spd < 0.15f && !a.panicked && a.species != AnimalSpecies::Penguin);
        const float grazeAmp = a.isPet ? 0.18f : 0.34f;
        const float targetGraze = isGrazing ? (grazeAmp + 0.10f * std::sin(m_simTime * 1.6f + static_cast<float>(a.id))) : 0.0f;
        a.grazePitch = lerpf(a.grazePitch, targetGraze, clampf(dt * 2.6f, 0.0f, 1.0f));
    }
}

// ============================================================================
// GameWorld::updateBirds (City Pigeons with Startle-Flock Takeoffs + Soaring Gulls!)
// ============================================================================
void GameWorld::updateBirds(float dt) {
    for (auto& b : m_birds) {
        if (!b.isPigeon) {
            // ---- Soaring Coastal Seagull / Skybird Thermal Flight ----
            b.orbitAngle = wrapAngle(b.orbitAngle + b.orbitSpeed * dt);
            const float wobbleR = b.orbitRadius + std::sin(m_simTime * 0.45f + static_cast<float>(b.id)) * 7.5f;
            const float targetX = b.homePos.x + std::cos(b.orbitAngle) * wobbleR;
            const float targetZ = b.homePos.z + std::sin(b.orbitAngle) * wobbleR;
            const float targetY = b.orbitAlt  + std::sin(m_simTime * 0.72f + static_cast<float>(b.id) * 1.3f) * 4.2f;

            Vec3 desiredDir = Vec3{targetX - b.pos.x, targetY - b.pos.y, targetZ - b.pos.z};
            float dLen = desiredDir.length();
            if (dLen > 0.1f) desiredDir = desiredDir / dLen;
            else desiredDir = forwardFromYaw(b.yaw);

            const float cruiseSpd = 12.5f + 2.5f * std::sin(m_simTime * 0.6f + static_cast<float>(b.id));
            Vec3 desiredVel = desiredDir * cruiseSpd;
            b.vel = b.vel + (desiredVel - b.vel) * clampf(dt * 3.0f, 0.0f, 1.0f);
            b.pos += b.vel * dt;

            float horizSpd = std::hypot(b.vel.x, b.vel.z);
            if (horizSpd > 0.2f) {
                float targetYaw = std::atan2(b.vel.x, b.vel.z);
                float yawDelta = wrapAngle(targetYaw - b.yaw);
                b.yaw = approachAngle(b.yaw, targetYaw, dt * 4.5f);
                b.roll = lerpf(b.roll, clampf(-yawDelta * 2.2f - b.orbitSpeed * 0.75f, -0.52f, 0.52f), clampf(dt * 4.0f, 0.0f, 1.0f));
                b.pitch = lerpf(b.pitch, clampf(-std::atan2(b.vel.y, horizSpd), -0.35f, 0.35f), clampf(dt * 4.0f, 0.0f, 1.0f));
            }

            // Alternate naturally between slow glides (low wingbeat) & active wing strokes (climbing)!
            const float cycle = std::sin(m_simTime * 0.65f + static_cast<float>(b.id) * 2.1f);
            const bool flapping = (cycle > -0.15f) || (b.vel.y > 0.35f);
            const float targetAmp = flapping ? 0.68f : 0.09f;
            b.flapAmp = lerpf(b.flapAmp, targetAmp, clampf(dt * 4.5f, 0.0f, 1.0f));
            b.flapPhase += dt * (flapping ? 12.5f : 2.5f);
            if (b.flapPhase > TWO_PI * 100.0f) b.flapPhase -= TWO_PI * 100.0f;
            continue;
        }

        // ---- City Pigeon: Sidewalk/Park Pecking & Startle-Flock Takeoff! ----
        bool startled = false;
        Vec3 scareSrc = m_playerPos;
        if (!b.airborne) {
            if (distanceXZ(b.pos, m_playerPos) < 8.5f && std::abs(b.pos.y - m_playerPos.y) < 5.0f) {
                startled = true;
                scareSrc = m_playerPos;
            } else if (g_aux.threatTimer > 0.0f && distanceXZ(b.pos, g_aux.lastThreatPos) < 42.0f) {
                startled = true;
                scareSrc = g_aux.lastThreatPos;
            } else {
                // Fast cars passing right next to sidewalk scatter pigeons (via 64x64 spatial hash)
                m_vehGrid.query(b.pos.x - 10.0f, b.pos.z - 10.0f, b.pos.x + 10.0f, b.pos.z + 10.0f, [&](int32_t vi) {
                    if (startled || vi < 0 || static_cast<size_t>(vi) >= m_vehicles.size()) return;
                    const Vehicle& v = m_vehicles[static_cast<size_t>(vi)];
                    if (std::abs(v.speed) > 4.0f && distanceSqXZ(b.pos, v.pos) < 81.0f) {
                        startled = true;
                        scareSrc = v.pos;
                    }
                });
            }
        }

        if (startled) {
            b.airborne = true;
            Vec3 away = b.pos - scareSrc;
            away.y = 0.0f;
            if (away.lengthSq() < 0.05f) {
                float a = randRange(0.0f, TWO_PI);
                away = {std::sin(a), 0.0f, std::cos(a)};
            } else {
                away = normalize(away);
            }
            float spread = randRange(-0.55f, 0.55f);
            float cs = std::cos(spread), sn = std::sin(spread);
            Vec3 launchDir{away.x * cs - away.z * sn, 0.0f, away.x * sn + away.z * cs};
            b.vel = launchDir * randRange(8.5f, 13.5f) + Vec3{0.0f, randRange(5.5f, 8.8f), 0.0f};
            // Pick a new dry perch/sidewalk landing target 18..48m away (or circle home)
            float destAng = randRange(0.0f, TWO_PI);
            float destR   = randRange(12.0f, 34.0f);
            Vec3 dest{b.homePos.x + std::cos(destAng) * destR, b.homePos.y + randRange(10.0f, 22.0f), b.homePos.z + std::sin(destAng) * destR};
            b.targetPos = dest;
            b.stateTimer = randRange(5.0f, 10.5f);
            b.flapAmp = 0.88f;
        }

        b.stateTimer -= dt;
        if (b.airborne) {
            // Circling & fluttering back down to land cleanly!
            float groundY = m_city ? std::max(0.20f, m_city->getGroundHeight(b.pos.x, b.pos.z)) : CityWorld::GROUND_LEVEL;
            if (b.stateTimer <= 0.0f) {
                // Descent & landing phase toward home plaza/sidewalk
                float landX = b.homePos.x + std::cos(static_cast<float>(b.id)) * 2.5f;
                float landZ = b.homePos.z + std::sin(static_cast<float>(b.id)) * 2.5f;
                float landY = m_city ? std::max(0.20f, m_city->getGroundHeight(landX, landZ)) : CityWorld::GROUND_LEVEL;
                Vec3 toLand{landX - b.pos.x, (landY + 0.04f) - b.pos.y, landZ - b.pos.z};
                float dLand = toLand.length();
                if (dLand < 1.35f || b.pos.y <= groundY + 0.12f) {
                    b.airborne = false;
                    b.pos.y = groundY + 0.02f;
                    b.vel = {0.0f, 0.0f, 0.0f};
                    b.pitch = 0.0f;
                    b.roll = 0.0f;
                    b.flapAmp = 0.0f;
                    b.stateTimer = randRange(3.5f, 9.0f);
                    continue;
                }
                Vec3 desiredVel = (toLand / std::max(0.01f, dLand)) * clampf(dLand * 0.75f, 4.5f, 10.5f);
                b.vel = b.vel + (desiredVel - b.vel) * clampf(dt * 3.8f, 0.0f, 1.0f);
            } else {
                // Lively circular flocking flight above the plaza/park!
                b.orbitAngle = wrapAngle(b.orbitAngle + 1.15f * dt);
                float r = 14.0f + float(b.id % 7) * 2.5f;
                float alt = b.homePos.y + 11.0f + float(b.id % 5) * 2.8f;
                Vec3 goal{b.homePos.x + std::cos(b.orbitAngle) * r, alt, b.homePos.z + std::sin(b.orbitAngle) * r};
                Vec3 toG = goal - b.pos;
                float gl = toG.length();
                Vec3 desiredVel = (gl > 0.1f ? (toG / gl) : forwardFromYaw(b.yaw)) * 12.0f;
                b.vel = b.vel + (desiredVel - b.vel) * clampf(dt * 3.4f, 0.0f, 1.0f);
            }
            b.pos += b.vel * dt;
            if (b.pos.y < groundY + 0.05f) b.pos.y = groundY + 0.05f;
            float hSpd = std::hypot(b.vel.x, b.vel.z);
            if (hSpd > 0.25f) {
                float tYaw = std::atan2(b.vel.x, b.vel.z);
                float dYaw = wrapAngle(tYaw - b.yaw);
                b.yaw = approachAngle(b.yaw, tYaw, dt * 6.5f);
                b.roll = lerpf(b.roll, clampf(-dYaw * 2.4f, -0.58f, 0.58f), clampf(dt * 5.0f, 0.0f, 1.0f));
                b.pitch = lerpf(b.pitch, clampf(-std::atan2(b.vel.y, hSpd), -0.48f, 0.48f), clampf(dt * 5.0f, 0.0f, 1.0f));
            }
            b.flapAmp = lerpf(b.flapAmp, 0.86f, clampf(dt * 6.0f, 0.0f, 1.0f));
            b.flapPhase += dt * 24.0f;
            if (b.flapPhase > TWO_PI * 100.0f) b.flapPhase -= TWO_PI * 100.0f;
        } else {
            // Ground pigeon waddling & pecking crumbs on sidewalks & plazas!
            Vec2 toTgt{b.targetPos.x - b.pos.x, b.targetPos.z - b.pos.z};
            float distT = toTgt.length();
            if (b.stateTimer <= 0.0f) {
                if (rand01() < 0.07f) {
                    // Occasional spontaneous short flutter flight
                    b.airborne = true;
                    b.vel = {randRange(-5.0f, 5.0f), randRange(5.0f, 7.5f), randRange(-5.0f, 5.0f)};
                    b.stateTimer = randRange(3.5f, 6.5f);
                    continue;
                }
                float a = randRange(0.0f, TWO_PI);
                float r = randRange(0.4f, 3.8f);
                b.targetPos = {b.homePos.x + std::cos(a) * r, b.homePos.y, b.homePos.z + std::sin(a) * r};
                b.stateTimer = randRange(1.8f, 5.2f);
                toTgt = {b.targetPos.x - b.pos.x, b.targetPos.z - b.pos.z};
                distT = toTgt.length();
            }
            if (distT > 0.25f) {
                Vec2 d = toTgt / distT;
                float walkSpd = 0.85f;
                b.yaw = approachAngle(b.yaw, std::atan2(d.x, d.y), dt * 6.0f);
                b.pos.x += d.x * walkSpd * dt;
                b.pos.z += d.y * walkSpd * dt;
                if (m_city) b.pos.y = std::max(0.15f, m_city->getGroundHeight(b.pos.x, b.pos.z)) + 0.02f;
                b.flapAmp = 0.85f; // Drives walking head-bob in ground mode!
                b.flapPhase += dt * 11.0f;
            } else {
                b.flapAmp = 0.20f; // Gentle idle pecking rhythm
                b.flapPhase += dt * 4.5f;
            }
            if (b.flapPhase > TWO_PI * 100.0f) b.flapPhase -= TWO_PI * 100.0f;
            b.pitch = 0.0f;
            b.roll  = 0.0f;
        }
    }
}

// ============================================================================
// GameWorld::updateCaveBats (Roosting & Swirling Cave Bat Colonies in All Caves!)
// ============================================================================
void GameWorld::updateCaveBats(float dt) {
    for (auto& bat : m_caveBats) {
        const float distPlayer = distance(bat.pos, m_playerPos);
        const bool threatNear = (g_aux.threatTimer > 0.0f && distance(bat.pos, g_aux.lastThreatPos) < 42.0f);
        const bool disturbed = (distPlayer < 17.0f) || threatNear;

        bat.stateTimer -= dt;
        if (bat.roosting) {
            // Hanging upside-down from cavern ceiling rock; burst into swirling flight if disturbed or timer expires!
            bat.pos = bat.roostPos;
            bat.vel = {0.0f, 0.0f, 0.0f};
            bat.roll = PI;
            bat.pitch = 0.06f * std::sin(m_simTime * 2.2f + static_cast<float>(bat.id));
            bat.flapAmp = 0.0f;
            if (disturbed || bat.stateTimer <= 0.0f) {
                bat.roosting = false;
                bat.startled = disturbed;
                bat.stateTimer = disturbed ? randRange(12.0f, 22.0f) : randRange(10.0f, 20.0f);
                bat.orbitAngle = std::atan2(bat.pos.z - bat.caveCenter.z, bat.pos.x - bat.caveCenter.x);
                bat.vel = {std::cos(bat.orbitAngle + HALF_PI) * 5.0f, -2.4f, std::sin(bat.orbitAngle + HALF_PI) * 5.0f};
                bat.flapAmp = 0.95f;
            }
            continue;
        }

        // Flying bat: if calm and timer expired, swoop smoothly back up to roost upside-down on cave ceiling!
        if (!disturbed && bat.stateTimer <= 0.0f) {
            Vec3 toRoost = bat.roostPos - bat.pos;
            float dRoost = toRoost.length();
            if (dRoost < 0.75f) {
                bat.roosting = true;
                bat.startled = false;
                bat.pos = bat.roostPos;
                bat.vel = {0.0f, 0.0f, 0.0f};
                bat.roll = PI;
                bat.pitch = 0.0f;
                bat.flapAmp = 0.0f;
                bat.stateTimer = randRange(7.0f, 18.0f);
                continue;
            }
            Vec3 desiredVel = (toRoost / std::max(0.05f, dRoost)) * 5.2f;
            bat.vel = bat.vel + (desiredVel - bat.vel) * clampf(dt * 4.5f, 0.0f, 1.0f);
            bat.pos += bat.vel * dt;
        } else {
            // Erratic swirling cavern figure-8 & looping flight inside & right around the cave mouth!
            const float boost = bat.startled ? 1.45f : 1.0f;
            bat.orbitAngle = wrapAngle(bat.orbitAngle + bat.orbitSpeed * boost * dt);
            const float seed = static_cast<float>(bat.id) * 1.37f;
            const float rx = bat.caveHalfW * (0.45f + 0.42f * std::sin(bat.orbitAngle * 1.0f + seed));
            const float rz = bat.caveHalfD * (0.45f + 0.42f * std::cos(bat.orbitAngle * 1.5f + seed * 0.7f));
            const float tgtX = bat.caveCenter.x + std::cos(bat.orbitAngle) * rx;
            const float tgtZ = bat.caveCenter.z + std::sin(bat.orbitAngle) * rz;
            const float minFlyY = bat.caveFloorY + 2.2f;
            const float maxFlyY = std::max(minFlyY + 1.5f, bat.caveCeilingY - 0.85f);
            const float hWave = 0.5f + 0.5f * std::sin(m_simTime * (1.8f * boost) + bat.heightPhase);
            const float tgtY = lerpf(minFlyY, maxFlyY, hWave);

            Vec3 toTgt{tgtX - bat.pos.x, tgtY - bat.pos.y, tgtZ - bat.pos.z};
            float dTgt = toTgt.length();
            Vec3 dir = (dTgt > 0.1f) ? (toTgt / dTgt) : forwardFromYaw(bat.yaw);
            const float speed = (6.8f + 2.4f * std::sin(m_simTime * 2.4f + seed)) * boost;
            Vec3 desiredVel = dir * speed;
            bat.vel = bat.vel + (desiredVel - bat.vel) * clampf(dt * 4.2f, 0.0f, 1.0f);
            bat.pos += bat.vel * dt;
            bat.pos.y = clampf(bat.pos.y, minFlyY - 0.3f, bat.caveCeilingY - 0.35f);
        }

        const float horizSpd = std::hypot(bat.vel.x, bat.vel.z);
        if (horizSpd > 0.15f) {
            const float targetYaw = std::atan2(bat.vel.x, bat.vel.z);
            const float yawDelta = wrapAngle(targetYaw - bat.yaw);
            bat.yaw = approachAngle(bat.yaw, targetYaw, dt * 8.5f);
            bat.roll = lerpf(bat.roll, clampf(-yawDelta * 2.6f, -0.78f, 0.78f), clampf(dt * 6.5f, 0.0f, 1.0f));
            bat.pitch = lerpf(bat.pitch, clampf(-std::atan2(bat.vel.y, horizSpd), -0.45f, 0.45f), clampf(dt * 5.5f, 0.0f, 1.0f));
        }
        // Rapid leathery bat wingbeat!
        const float flapRate = bat.startled ? 23.0f : 18.5f;
        bat.flapAmp = lerpf(bat.flapAmp, 0.94f, clampf(dt * 7.0f, 0.0f, 1.0f));
        bat.flapPhase += dt * flapRate;
        if (bat.flapPhase > TWO_PI * 100.0f) bat.flapPhase -= TWO_PI * 100.0f;
    }
}

// ============================================================================
// GameWorld::updateGraveyardSupernatural
//   At night: Zombies crawl out of gravestones & Ghosts float around the graveyard.
//   At day:   Zombies burst into sunlight flames & burn away; Ghosts fade out!
// ============================================================================
void GameWorld::updateGraveyardSupernatural(float dt, float timeOfDay) {
    if (!m_city || !m_city->graveyard().valid) return;
    const auto& gy = m_city->graveyard();
    const bool isNight = (timeOfDay < 6.0f || timeOfDay >= 19.0f);

    // ---- 1. Graveyard Zombies ----
    for (auto& z : m_zombies) {
        if (z.attackCooldown > 0.0f) z.attackCooldown = std::max(0.0f, z.attackCooldown - dt);

        if (!isNight) {
            // Daylight! Active zombies ignite in sunlight and burn away to ash!
            if (z.state == 1 || z.state == 2) {
                z.state = 3;
                z.burnProgress = 0.0f;
            } else if (z.state == 4) {
                // Killed overnight -> reset dormant underground for next night
                z.state = 0;
                z.health = 65.0f;
                z.emergeProgress = 0.0f;
                z.burnProgress = 0.0f;
                z.pos = {z.gravePos.x, z.gravePos.y - 1.55f, z.gravePos.z};
                z.prevPos = z.pos;
            }
        } else {
            // Nighttime! Dormant buried zombies wait their staggered delay then crawl up out of their gravestones!
            if (z.state == 0) {
                z.emergeDelay -= dt;
                if (z.emergeDelay <= 0.0f) {
                    z.state = 1; // Emerging from grave!
                    z.emergeProgress = 0.0f;
                    z.burnProgress = 0.0f;
                    z.health = 65.0f;
                    z.pos = {z.gravePos.x, z.gravePos.y - 1.55f, z.gravePos.z};
                    z.prevPos = z.pos;
                    z.yaw = randRange(-0.45f, 0.45f);
                    z.prevYaw = z.yaw;
                    z.strideAmp = 0.85f;
                    z.prevStrideAmp = 0.85f;
                    // Burst of disturbed grave soil particles as zombie claws up out of the dirt!
                    if (distanceXZ(z.gravePos, m_camera.position) < 130.0f) {
                        for (int k = 0; k < 8; ++k) {
                            spawnParticle(
                                z.gravePos + Vec3{randRange(-0.35f, 0.35f), 0.12f, randRange(-0.35f, 0.35f)},
                                {randRange(-1.4f, 1.4f), randRange(1.2f, 3.2f), randRange(-1.4f, 1.4f)},
                                {0.22f, 0.18f, 0.13f, 0.92f},
                                randRange(0.14f, 0.28f),
                                randRange(0.55f, 1.15f),
                                0.0f
                            );
                        }
                    }
                }
                continue;
            }
        }

        if (z.state == 1) {
            // Crawling slowly up out of the gravestone earth!
            z.emergeProgress = std::min(1.0f, z.emergeProgress + dt * 0.38f);
            const float smoothE = z.emergeProgress * z.emergeProgress * (3.0f - 2.0f * z.emergeProgress);
            z.pos = {z.gravePos.x, lerpf(z.gravePos.y - 1.55f, z.gravePos.y, smoothE), z.gravePos.z};
            z.walkPhase += dt * 4.2f;
            if (z.walkPhase > TWO_PI * 100.0f) z.walkPhase -= TWO_PI * 100.0f;
            z.strideAmp = 0.85f;
            if (distanceXZ(z.pos, m_camera.position) < 110.0f && rand01() < dt * 7.5f) {
                spawnParticle(
                    z.gravePos + Vec3{randRange(-0.30f, 0.30f), 0.08f, randRange(-0.30f, 0.30f)},
                    {randRange(-1.0f, 1.0f), randRange(0.8f, 2.2f), randRange(-1.0f, 1.0f)},
                    {0.24f, 0.19f, 0.14f, 0.85f},
                    randRange(0.12f, 0.24f),
                    randRange(0.45f, 0.95f),
                    0.0f
                );
            }
            if (z.emergeProgress >= 1.0f) {
                z.state = 2; // Fully risen -> shambling!
                z.stateTimer = randRange(3.0f, 8.0f);
                z.targetXZ = {gy.center.x + randRange(-gy.halfW * 0.78f, gy.halfW * 0.78f),
                              gy.center.z + randRange(-gy.halfD * 0.75f, gy.halfD * 0.75f)};
            }
        } else if (z.state == 2) {
            // Shambling undead wandering cemetery & pursuing nearby player!
            const float distPlayer = distanceXZ(z.pos, m_playerPos);
            const bool chasePlayer = (distPlayer < 36.0f && distanceXZ(m_playerPos, gy.center) < 62.0f && !m_debugFlyMode);
            if (chasePlayer) {
                z.targetXZ = {m_playerPos.x, m_playerPos.z};
            } else {
                z.stateTimer -= dt;
                if (z.stateTimer <= 0.0f || distanceXZ(z.pos, {z.targetXZ.x, z.pos.y, z.targetXZ.y}) < 1.8f) {
                    z.targetXZ = {gy.center.x + randRange(-gy.halfW * 0.80f, gy.halfW * 0.80f),
                                  gy.center.z + randRange(-gy.halfD * 0.78f, gy.halfD * 0.78f)};
                    z.stateTimer = randRange(4.0f, 9.5f);
                }
            }

            Vec2 toTgt{z.targetXZ.x - z.pos.x, z.targetXZ.y - z.pos.z};
            const float dTgt = toTgt.length();
            if (dTgt > 0.65f) {
                Vec2 dir = toTgt / dTgt;
                const float spd = chasePlayer ? 2.25f : 1.35f;
                z.yaw = approachAngle(z.yaw, yawFromDirXZ(dir.x, dir.y), 3.6f * dt);
                Vec2 nextXZ{z.pos.x + std::sin(z.yaw) * spd * dt, z.pos.z + std::cos(z.yaw) * spd * dt};
                // Keep zombies naturally inside the cemetery perimeter!
                nextXZ.x = clampf(nextXZ.x, gy.center.x - gy.halfW + 2.5f, gy.center.x + gy.halfW - 2.5f);
                nextXZ.y = clampf(nextXZ.y, gy.center.z - gy.halfD + 2.5f, gy.center.z + gy.halfD - 2.5f);
                m_city->resolveCircleCollision(nextXZ, 0.42f, z.pos.y, 1.75f);
                z.pos.x = nextXZ.x;
                z.pos.z = nextXZ.y;
                z.pos.y = std::max(0.15f, m_city->getGroundHeight(z.pos.x, z.pos.z));
                z.walkPhase += spd * dt * 2.55f;
                if (z.walkPhase > TWO_PI * 100.0f) z.walkPhase -= TWO_PI * 100.0f;
                z.strideAmp = lerpf(z.strideAmp, chasePlayer ? 0.95f : 0.65f, clampf(dt * 5.0f, 0.0f, 1.0f));
            } else {
                z.strideAmp = lerpf(z.strideAmp, 0.12f, clampf(dt * 4.0f, 0.0f, 1.0f));
            }

            // Close-range zombie swipe against on-foot player
            if (chasePlayer && m_activeVehicleIdx < 0 && distPlayer < 1.45f && z.attackCooldown <= 0.0f) {
                z.attackCooldown = 1.45f;
                if (m_hud.armor > 0.0f) m_hud.armor = std::max(0.0f, m_hud.armor - 8.0f);
                else m_hud.health = std::max(0.0f, m_hud.health - 8.0f);
                m_hud.damageFlashTimer = 0.25f;
                if (m_audio) m_audio->playImpact(0.65f);
            }
        } else if (z.state == 3) {
            // Burning away in daylight (or destroyed by gunfire/explosions)!
            z.burnProgress += dt * 0.38f;
            z.walkPhase += dt * 5.5f;
            z.strideAmp = 0.45f * (1.0f - z.burnProgress);
            if (distanceXZ(z.pos, m_camera.position) < 155.0f) {
                if (rand01() < dt * 26.0f) {
                    // Roaring orange-yellow sunlight flame particles!
                    spawnParticle(
                        z.pos + Vec3{randRange(-0.28f, 0.28f), randRange(0.25f, 1.55f) * (1.0f - 0.55f * z.burnProgress), randRange(-0.28f, 0.28f)},
                        {randRange(-0.6f, 0.6f), randRange(1.8f, 4.2f), randRange(-0.6f, 0.6f)},
                        {10.5f, randRange(3.2f, 6.2f), 0.7f, 1.0f},
                        randRange(0.18f, 0.40f),
                        randRange(0.30f, 0.65f),
                        1.0f
                    );
                }
                if (rand01() < dt * 16.0f) {
                    // Rising dark charcoal ash & smoke plume!
                    spawnParticle(
                        z.pos + Vec3{randRange(-0.25f, 0.25f), randRange(0.5f, 1.6f) * (1.0f - 0.45f * z.burnProgress), randRange(-0.25f, 0.25f)},
                        {randRange(-0.8f, 0.8f), randRange(1.4f, 3.0f), randRange(-0.8f, 0.8f)},
                        {0.08f, 0.08f, 0.09f, 0.78f},
                        randRange(0.22f, 0.50f),
                        randRange(0.65f, 1.35f),
                        0.0f
                    );
                }
            }
            if (z.burnProgress >= 1.0f) {
                z.state = isNight ? 4 : 0; // Stays dead until next night if killed at night; dormant if burned by sun!
                z.emergeProgress = 0.0f;
                z.burnProgress = 0.0f;
                z.emergeDelay = randRange(0.4f, 5.5f);
                z.pos = {z.gravePos.x, z.gravePos.y - 1.55f, z.gravePos.z};
                z.prevPos = z.pos;
            }
        }
    }

    // ---- 2. Floating Graveyard Ghosts (Materialize at Night, Fade Away at Day!) ----
    for (auto& g : m_ghosts) {
        const float targetAlpha = isNight ? 1.0f : 0.0f;
        const float fadeRate = isNight ? 0.52f : 0.42f;
        if (g.alpha < targetAlpha) g.alpha = std::min(targetAlpha, g.alpha + fadeRate * dt);
        else if (g.alpha > targetAlpha) g.alpha = std::max(targetAlpha, g.alpha - fadeRate * dt);

        if (g.alpha <= 0.005f) continue;

        g.orbitAngle = wrapAngle(g.orbitAngle + g.orbitSpeed * dt);
        const float seed = static_cast<float>(g.id) * 1.13f;
        const float radMod = g.orbitRadius * (0.78f + 0.22f * std::sin(m_simTime * 0.45f + seed));
        float gx = g.homePos.x + std::cos(g.orbitAngle) * radMod;
        float gz = g.homePos.z + std::sin(g.orbitAngle) * (radMod * 0.85f);
        gx = clampf(gx, gy.center.x - gy.halfW + 3.0f, gy.center.x + gy.halfW - 3.0f);
        gz = clampf(gz, gy.center.z - gy.halfD + 3.0f, gy.center.z + gy.halfD - 3.0f);
        const float groundY = std::max(0.2f, m_city->getGroundHeight(gx, gz));
        // As dawn fades ghosts out, they gently drift upward dissolving into morning mist!
        const float dawnLift = (1.0f - g.alpha) * 2.4f;
        const float bobY = 0.55f * std::sin(m_simTime * 1.55f + g.bobPhase);
        const Vec3 nextPos{gx, groundY + g.hoverBaseY + bobY + dawnLift, gz};
        const Vec3 delta = nextPos - g.pos;
        g.pos = nextPos;
        if (std::hypot(delta.x, delta.z) > 1e-4f) {
            g.yaw = approachAngle(g.yaw, std::atan2(delta.x, delta.z), 3.2f * dt);
        }

        // Ethereal pale-cyan trailing spectral wisp particles
        if (distanceXZ(g.pos, m_camera.position) < 145.0f && rand01() < dt * (4.5f * g.alpha + (isNight ? 0.0f : 5.0f))) {
            spawnParticle(
                g.pos + Vec3{randRange(-0.35f, 0.35f), randRange(0.2f, 1.4f), randRange(-0.35f, 0.35f)},
                {randRange(-0.4f, 0.4f), randRange(0.45f, 1.25f), randRange(-0.4f, 0.4f)},
                {g.tint.x * 2.8f * g.alpha, g.tint.y * 2.8f * g.alpha, g.tint.z * 2.8f * g.alpha, 0.55f * g.alpha},
                randRange(0.18f, 0.38f),
                randRange(0.55f, 1.25f),
                2.0f
            );
        }
    }
}

// ============================================================================
// Destructible Environment: Collapsing Buildings, Knock-Over Street Props & Rubble!
// ============================================================================
// ============================================================================
// GameWorld::updateSquirrels (Tree-Climbing & Branch-Scurrying Squirrels!)
// ============================================================================
void GameWorld::updateSquirrels(float dt) {
    for (auto& sq : m_squirrels) {
        sq.prevPos = sq.pos;
        sq.prevYaw = sq.yaw;
        sq.prevPitch = sq.pitch;
        sq.prevWalkPhase = sq.walkPhase;
        sq.prevStrideAmp = sq.strideAmp;

        const float distPlayer = distance(sq.pos, m_playerPos);
        const bool startled = (distPlayer < 6.5f) || (g_aux.threatTimer > 0.2f && distance(sq.pos, g_aux.lastThreatPos) < 28.0f);
        if (startled && sq.mode != 2) {
            sq.mode = 2;
            sq.targetH = sq.trunkHeight * 1.15f;
            sq.stateTimer = randRange(1.5f, 3.0f);
        }

        sq.stateTimer -= dt;
        if (sq.stateTimer <= 0.0f) {
            if (sq.mode == 1) {
                sq.mode = 0; // Scurry vertically along the tree trunk!
                sq.targetH = randRange(0.75f, std::max(1.4f, sq.trunkHeight));
                sq.stateTimer = randRange(1.4f, 3.2f);
            } else {
                sq.mode = 1; // Pause & twitch tail perched on a branch!
                sq.stateTimer = randRange(1.2f, 3.6f);
            }
        }

        if (sq.mode == 0 || sq.mode == 2) {
            // Climbing/scurrying vertically up or down the trunk bark!
            float climbSpeed = (sq.mode == 2) ? 4.8f : 2.15f;
            float dh = sq.targetH - sq.climbH;
            float dirY = (dh >= 0.0f) ? 1.0f : -1.0f;
            if (std::abs(dh) > 0.12f) {
                sq.climbH += dirY * std::min(std::abs(dh), climbSpeed * dt);
                sq.trunkAngle = wrapAngle(sq.trunkAngle + dt * (sq.mode == 2 ? 1.9f : 0.72f) * ((sq.id & 1u) ? 1.0f : -1.0f));
                sq.pitch = (dirY > 0.0f) ? -1.35f : 1.35f; // Gripping trunk nose-up or nose-down!
                sq.strideAmp = 1.0f;
                sq.walkPhase += dt * (sq.mode == 2 ? 22.0f : 13.5f);
            } else {
                sq.mode = 1;
                sq.stateTimer = randRange(1.0f, 2.8f);
            }
            sq.branchFrac = lerpf(sq.branchFrac, 0.0f, clampf(dt * 6.0f, 0.0f, 1.0f));
        } else {
            // Perched out on a lower branch looking alert with rapid tail twitch!
            float desiredBranch = clampf(0.45f + 0.35f * std::sin(float(sq.id) * 1.7f), 0.25f, 0.85f);
            sq.branchFrac = lerpf(sq.branchFrac, desiredBranch, clampf(dt * 3.0f, 0.0f, 1.0f));
            sq.pitch = lerpf(sq.pitch, 0.0f, clampf(dt * 8.0f, 0.0f, 1.0f));
            sq.strideAmp = 0.20f;
            sq.walkPhase += dt * 7.5f; // Alert tail-flick rhythm!
        }

        float rad = sq.trunkRadius + 0.08f + sq.branchFrac * (sq.branchRadius * 0.55f);
        sq.pos = {
            sq.treePos.x + std::cos(sq.trunkAngle) * rad,
            sq.treePos.y + sq.climbH,
            sq.treePos.z + std::sin(sq.trunkAngle) * rad
        };
        sq.yaw = wrapAngle(sq.trunkAngle + HALF_PI);
    }
}

// ============================================================================
// GameWorld::updateBeeHives (Hanging Tree Bee Hives + Touch-Triggered Swarm!)
// ============================================================================
void GameWorld::updateBeeHives(float dt) {
    const Vec3 playerChest = m_playerPos + Vec3{0.0f, 1.25f, 0.0f};
    const bool playerInWater = g_aux.playerSwimming ||
        (m_city && m_city->isWater(m_playerPos.x, m_playerPos.z) && m_city->getWaterDepth(m_playerPos.x, m_playerPos.z) > 0.8f);

    for (auto& bh : m_beeHives) {
        if (bh.calmCooldown > 0.0f) bh.calmCooldown = std::max(0.0f, bh.calmCooldown - dt);
        if (bh.shakeTimer > 0.0f) bh.shakeTimer = std::max(0.0f, bh.shakeTimer - dt);

        const float distCam = distance(bh.hiveCenter, m_camera.position);

        // 1. Peaceful ambient bees gently orbiting an intact undisturbed hive
        if (bh.intact && !bh.angry && distCam < 44.0f && rand01() < dt * 11.0f) {
            float a = randRange(0.0f, TWO_PI);
            Vec3 bp = bh.hiveCenter + Vec3{std::cos(a) * randRange(0.35f, 0.85f), randRange(-0.25f, 0.35f), std::sin(a) * randRange(0.35f, 0.85f)};
            spawnParticle(bp, {-std::sin(a) * 1.4f, randRange(-0.3f, 0.4f), std::cos(a) * 1.4f},
                          {4.2f, 3.1f, 0.35f, 0.95f}, randRange(0.07f, 0.11f), randRange(0.28f, 0.55f), 1.0f);
        }

        // 2. Touch / Brush Trigger: touching or walking/flying right into the hive unleashes the bee swarm!
        if (bh.intact && !bh.angry && bh.calmCooldown <= 0.0f) {
            float touchRad = (m_activeVehicleIdx >= 0) ? 3.8f : 2.65f;
            if (distance(playerChest, bh.hiveCenter) < touchRad) {
                bh.angry = true;
                bh.swarmTimer = 18.0f;
                bh.shakeTimer = 2.4f;
                bh.swarmPos = bh.hiveCenter;
                bh.swarmVel = {0.0f, 0.5f, 0.0f};
                bh.stingTimer = 0.25f;
                m_hud.statusBanner = "BEE SWARM! YOU TOUCHED A BEE HIVE - RUN OR JUMP IN WATER!";
                m_bannerTimer = 4.2f;
                if (m_audio) m_audio->playElevatorDing(m_playerPos);
            }
        }

        // 3. Active Angry Bee Swarm Pursuit & Stinging Attack!
        if (bh.angry) {
            bh.swarmTimer -= dt;
            float distToPlayer = distance(bh.swarmPos, playerChest);

            if (bh.swarmTimer <= 0.0f || playerInWater || distToPlayer > 48.0f) {
                bh.angry = false;
                bh.calmCooldown = 6.0f;
                if (playerInWater && distToPlayer < 16.0f) {
                    m_hud.statusBanner = "ESCAPED THE BEE SWARM IN THE WATER!";
                    m_bannerTimer = 2.6f;
                }
                continue;
            }

            // Swarm darts relentlessly toward the player with organic buzzing weave
            Vec3 toP = playerChest - bh.swarmPos;
            float len = std::max(toP.length(), 0.01f);
            Vec3 weave{std::sin(m_simTime * 7.5f + float(bh.id)) * 1.6f,
                       std::cos(m_simTime * 5.8f + float(bh.id)) * 0.65f,
                       std::cos(m_simTime * 6.9f + float(bh.id)) * 1.6f};
            Vec3 desiredVel = (toP / len) * 9.2f + weave;
            bh.swarmVel = lerp(bh.swarmVel, desiredVel, clampf(dt * 4.5f, 0.0f, 1.0f));
            bh.swarmPos += bh.swarmVel * dt;

            // Emit dense swirling cloud of golden-yellow & dark-black buzzing bees around the swarm!
            int beeBurst = (distToPlayer < 22.0f) ? 5 : 2;
            for (int k = 0; k < beeBurst; ++k) {
                float a = randRange(0.0f, TWO_PI);
                float r = randRange(0.18f, 1.35f);
                Vec3 off{std::cos(a) * r, randRange(-0.65f, 0.85f), std::sin(a) * r};
                Vec3 bVel{-std::sin(a) * randRange(3.0f, 6.5f), randRange(-1.4f, 1.8f), std::cos(a) * randRange(3.0f, 6.5f)};
                // Alternate bright golden honeybee yellow and dark black-stripe bees so the swarm reads unmistakably!
                Vec4 beeCol = (k % 3 == 0) ? Vec4{0.10f, 0.08f, 0.04f, 0.96f} : Vec4{4.8f, 3.4f, 0.25f, 0.98f};
                spawnParticle(bh.swarmPos + off, bh.swarmVel * 0.45f + bVel, beeCol, randRange(0.08f, 0.14f), randRange(0.18f, 0.34f), 1.0f);
            }

            // Sting chip damage while swarm envelops the player (protected inside enclosed cars/tanks/jets!)
            const bool insideEnclosedVehicle = (m_activeVehicleIdx >= 0 && !m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat);
            if (!insideEnclosedVehicle && distToPlayer < 2.85f) {
                bh.stingTimer -= dt;
                if (bh.stingTimer <= 0.0f) {
                    bh.stingTimer = 0.55f;
                    m_hud.health = std::max(0.0f, m_hud.health - 2.2f);
                    m_hud.damageFlashTimer = std::max(m_hud.damageFlashTimer, 0.22f);
                }
            }
        }
    }
}

// ============================================================================
// GameWorld::updateFish (120 Schooling Underwater Tropical Reef Fish!)
// ============================================================================
void GameWorld::updateFish(float dt) {
    if (!m_city || m_fish.empty()) return;
    for (auto& fe : m_fish) {
        fe.prevPos = fe.pos;
        fe.prevYaw = fe.yaw;
        fe.prevPitch = fe.pitch;
        fe.prevSwimPhase = fe.swimPhase;

        // Playfully dart faster if swimmer or boat zooms right overhead!
        const float dPlayerSq = distanceSqXZ(fe.pos, m_playerPos);
        if (dPlayerSq < 10.0f * 10.0f) {
            fe.dartBoost = std::min(1.0f, fe.dartBoost + dt * 3.5f);
        } else {
            fe.dartBoost = std::max(0.0f, fe.dartBoost - dt * 1.2f);
        }

        const float speedMult = 1.0f + fe.dartBoost * 1.65f;
        fe.orbitAngle = wrapAngle(fe.orbitAngle + fe.orbitSpeed * speedMult * dt);
        fe.swimPhase += dt * (6.5f + fe.dartBoost * 7.5f);

        // Smooth figure-8 & circular schooling motion over the coral reef
        const float radMod = fe.orbitRadius * (0.85f + 0.18f * std::sin(fe.orbitAngle * 2.0f + fe.bobSeed));
        const float nx = fe.schoolCenter.x + std::cos(fe.orbitAngle) * radMod;
        const float nz = fe.schoolCenter.z + std::sin(fe.orbitAngle) * radMod;
        const float floorH = m_city->getGroundHeight(nx, nz);
        const float waveBob = 0.22f * std::sin(m_simTime * 1.4f + fe.bobSeed);
        const float minY = floorH + 0.35f;
        const float maxY = CityWorld::WATER_LEVEL - 0.30f;
        const float ny = (minY < maxY) ? clampf(CityWorld::WATER_LEVEL + fe.depthOffset + waveBob, minY, maxY) : (maxY - 0.15f);

        const Vec3 delta{nx - fe.pos.x, ny - fe.pos.y, nz - fe.pos.z};
        fe.pos = {nx, ny, nz};
        const float horizLen = std::sqrt(delta.x * delta.x + delta.z * delta.z);
        if (horizLen > 1e-4f) {
            fe.yaw = approachAngle(fe.yaw, yawFromDirXZ(delta.x, delta.z), dt * 8.0f);
            fe.pitch = lerpf(fe.pitch, clampf(-std::atan2(delta.y, horizLen), -0.35f, 0.35f), clampf(dt * 6.0f, 0.0f, 1.0f));
        }
    }
}

// ============================================================================
// GameWorld::updateParkElevator (Central Park Elevator <-> Large Underground Base!)
// ============================================================================
void GameWorld::updateParkElevator(float dt, const InputState& input) {
    if (!m_city || !m_city->undergroundBase().valid) return;
    const auto& ub = m_city->undergroundBase();
    m_prevParkElevY = m_parkElevY;

    const float surfY = ub.surfaceY;
    const float baseY = ub.baseFloorY + 0.08f;

    // Smooth 3.6-second elevator travel animation between Central Park & Underground Base
    if (m_parkElevState == 1 || m_parkElevState == 3) {
        m_parkElevT = std::min(1.0f, m_parkElevT + dt / 3.6f);
        const float ease = m_parkElevT * m_parkElevT * (3.0f - 2.0f * m_parkElevT);
        m_parkElevY = (m_parkElevState == 1) ? lerpf(surfY, baseY, ease) : lerpf(baseY, surfY, ease);

        if (m_playerInParkElevator && m_activeVehicleIdx < 0 && m_activeRideType < 0 && !m_debugFlyMode) {
            m_playerPos.x = lerpf(m_playerPos.x, ub.elevatorPos.x, clampf(dt * 8.0f, 0.0f, 1.0f));
            m_playerPos.z = lerpf(m_playerPos.z, ub.elevatorPos.z, clampf(dt * 8.0f, 0.0f, 1.0f));
            m_playerPos.y = m_parkElevY + 0.14f;
            m_playerVel = {0.0f, 0.0f, 0.0f};
            m_playerGrounded = true;
            g_aux.playerSwimming = false;
        }

        if (m_parkElevT >= 1.0f) {
            const bool arrivedDown = (m_parkElevState == 1);
            m_parkElevState = arrivedDown ? 2 : 0;
            m_parkElevY = arrivedDown ? baseY : surfY;
            if (m_playerInParkElevator) {
                m_playerInParkElevator = false;
                // Step cleanly out onto the arrival platform (west into ops hall underground, south onto park path at surface!)
                m_playerPos = arrivedDown
                    ? Vec3{ub.elevatorPos.x - 3.2f, ub.baseFloorY + 0.16f, ub.elevatorPos.z}
                    : Vec3{ub.elevatorPos.x, ub.surfaceY + 0.10f, ub.elevatorPos.z + 3.6f};
                m_playerPrevPos = m_playerPos;
                m_playerVel = {0.0f, 0.0f, 0.0f};
                m_hud.statusBanner = arrivedDown
                    ? "ARRIVED AT SECRET UNDERGROUND COMMAND BASE!  |  [E] AT ELEVATOR TO RETURN"
                    : "ARRIVED AT EMERALD CENTRAL PARK!";
                m_bannerTimer = 4.2f;
                if (m_audio) m_audio->playElevatorDing(m_playerPos);
            }
        }
        return;
    }

    if (m_baseLaserCooldown > 0.0f) {
        m_baseLaserCooldown = std::max(0.0f, m_baseLaserCooldown - dt);
    }

    // Check if on-foot player is standing at the surface elevator, underground arrival bay, OR Underground Base Prototype Laser Gun Pedestal!
    if (m_activeVehicleIdx < 0 && m_activeAnimalIdx < 0 && m_activeRideType < 0 && m_casinoActiveGame == 0 && !m_debugFlyMode &&
        g_aux.storeInteractPrompt.empty() && g_aux.miniGameInteractPrompt.empty() && g_aux.rideInteractPrompt.empty()) {
        const float distXZ = distanceXZ(m_playerPos, ub.elevatorPos);
        const bool atSurface = (distXZ < 4.8f && std::abs(m_playerPos.y - surfY) < 3.5f);
        const bool atBase    = (distXZ < 5.6f && std::abs(m_playerPos.y - baseY) < 3.5f);

        const Vec3 laserPadPos{ub.baseCenter.x + 5.5f, ub.baseFloorY + 0.16f, ub.baseCenter.z};
        const bool atLaserPedestal = (m_baseLaserCooldown <= 0.0f) &&
                                     (distanceXZ(m_playerPos, laserPadPos) < 3.8f) &&
                                     (std::abs(m_playerPos.y - laserPadPos.y) < 3.5f);

        if (atLaserPedestal) {
            g_aux.miniGameInteractPrompt = "[E] EQUIP PROTOTYPE LASER GUN (+OVERCHARGED PLASMA CELLS)";
            if (input.wasPressed('E')) {
                m_weapon = WeaponType::LaserGun;
                m_magAmmo[4] = kWeapons[4].magSize;
                m_reserveAmmo[4] = std::max(m_reserveAmmo[4] + 250, 750);
                m_reloadTimer = 0.0f;
                m_baseLaserCooldown = 12.0f;
                m_hud.weapon = m_weapon;
                m_hud.ammoInMag = m_magAmmo[4];
                m_hud.ammoReserve = m_reserveAmmo[4];
                m_hud.statusBanner = "PROTOTYPE LASER GUN ACQUIRED! OVERCHARGED PLASMA CELLS (+250)!";
                m_bannerTimer = 4.5f;
                if (m_audio) m_audio->playGunshot(7);
                for (int k = 0; k < 28; ++k) {
                    spawnParticle(
                        laserPadPos + Vec3{randRange(-0.4f, 0.4f), randRange(1.0f, 1.8f), randRange(-0.4f, 0.4f)},
                        {randRange(-4.0f, 4.0f), randRange(1.5f, 5.5f), randRange(-4.0f, 4.0f)},
                        {0.25f, 7.5f, 10.5f, 1.0f},
                        randRange(0.14f, 0.30f),
                        randRange(0.35f, 0.85f),
                        1.0f
                    );
                }
            }
        } else if (atSurface) {
            g_aux.miniGameInteractPrompt = "[E] RIDE PARK ELEVATOR TO SECRET UNDERGROUND BASE";
            if (input.wasPressed('E')) {
                m_parkElevY = surfY;
                m_prevParkElevY = surfY;
                m_parkElevState = 1; // Descending!
                m_parkElevT = 0.0f;
                m_playerInParkElevator = true;
                m_playerPos = {ub.elevatorPos.x, surfY + 0.14f, ub.elevatorPos.z};
                m_playerPrevPos = m_playerPos;
                m_hud.statusBanner = "DESCENDING TO UNDERGROUND COMMAND BASE...";
                m_bannerTimer = 3.6f;
                if (m_audio) m_audio->playImpact(0.60f);
            }
        } else if (atBase) {
            g_aux.miniGameInteractPrompt = "[E] RIDE ELEVATOR UP TO EMERALD CENTRAL PARK";
            if (input.wasPressed('E')) {
                m_parkElevY = baseY;
                m_prevParkElevY = baseY;
                m_parkElevState = 3; // Ascending!
                m_parkElevT = 0.0f;
                m_playerInParkElevator = true;
                m_playerPos = {ub.elevatorPos.x, baseY + 0.14f, ub.elevatorPos.z};
                m_playerPrevPos = m_playerPos;
                m_hud.statusBanner = "ASCENDING TO EMERALD CENTRAL PARK...";
                m_bannerTimer = 3.6f;
                if (m_audio) m_audio->playImpact(0.60f);
            }
        }
    }
}

// ============================================================================
// GameWorld::updateAutomaticDoors (Motion-Sensor Bi-Parting Glass Sliding Doors!)
// ============================================================================
void GameWorld::updateAutomaticDoors(float dt) {
    if (!m_city) return;
    const auto& doors = m_city->automaticDoors();
    if (m_doorStates.size() != doors.size()) {
        m_doorStates.assign(doors.size(), AutomaticDoorState{});
    }
    const auto& destr = m_city->destructibleBuildings();

    const bool playerOnFootOrMount = (m_activeVehicleIdx < 0);
    const float playerSpeedXZ = std::sqrt(m_playerVel.x * m_playerVel.x + m_playerVel.z * m_playerVel.z);
    const float playerTriggerZ = (playerSpeedXZ > 5.0f) ? 6.4f : 5.0f;

    for (size_t i = 0; i < doors.size(); ++i) {
        const auto& door = doors[i];
        auto& st = m_doorStates[i];
        st.prevOpenAmount = st.openAmount;
        st.soundCooldown = std::max(0.0f, st.soundCooldown - dt);

        if (door.destructibleIdx >= 0 &&
            static_cast<size_t>(door.destructibleIdx) < destr.size() &&
            destr[static_cast<size_t>(door.destructibleIdx)].state != 0) {
            st.openAmount = 1.0f;
            st.sensorActive = false;
            continue;
        }

        const float cy = std::cos(door.yaw);
        const float sy = std::sin(door.yaw);

        auto inSensorZone = [&](const Vec3& p, float padX, float maxZ, float maxY) -> bool {
            const float dx = p.x - door.center.x;
            const float dz = p.z - door.center.z;
            const float maxR = door.halfWidth + padX + maxZ;
            if (dx * dx + dz * dz > maxR * maxR) return false;
            if (p.y < door.center.y - 1.4f || p.y > door.center.y + maxY) return false;
            // Inverse of Mat4::trsYaw: localX = c*dx - s*dz, localZ = s*dx + c*dz
            const float lx =  cy * dx - sy * dz;
            const float lz =  sy * dx + cy * dz;
            return (std::abs(lx) <= door.halfWidth + padX) && (std::abs(lz) <= maxZ);
        };

        bool triggered = false;
        if (playerOnFootOrMount && inSensorZone(m_playerPos, 2.2f, playerTriggerZ, door.height + 1.2f)) {
            triggered = true;
        }

        // Warehouse freight bay doors (style == 5) also detect approaching ground vehicles/trucks!
        if (!triggered && door.style == 5) {
            if (!playerOnFootOrMount && m_activeVehicleIdx >= 0 &&
                static_cast<size_t>(m_activeVehicleIdx) < m_vehicles.size()) {
                const auto& pv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
                if (!pv.wrecked && !pv.isBoat && !pv.isJet && !pv.isHeli && !pv.isDragon &&
                    inSensorZone(pv.pos, 2.4f, 10.5f, door.height + 2.5f)) {
                    triggered = true;
                }
            }
            if (!triggered) {
                for (const auto& v : m_vehicles) {
                    if (v.wrecked || v.isBoat || v.isJet || v.isHeli || v.isDragon) continue;
                    if (inSensorZone(v.pos, 1.8f, 8.8f, door.height + 2.0f)) {
                        triggered = true;
                        break;
                    }
                }
            }
        }

        if (!triggered) {
            // m_peds contains all civilians, guards, casino guests, school kids & police officers!
            for (const auto& p : m_peds) {
                if (!p.alive || p.inAmbulance) continue;
                if (inSensorZone(p.pos, 1.25f, 3.6f, door.height + 0.8f)) {
                    triggered = true;
                    break;
                }
            }
        }

        if (!triggered && (door.style == 0 || door.style == 6)) {
            for (const auto& a : m_animals) {
                if (!a.isPet) continue;
                if (inSensorZone(a.pos, 0.9f, 2.5f, door.height)) {
                    triggered = true;
                    break;
                }
            }
        }

        const float playerDistSq = distanceSqXZ(m_playerPos, door.center);
        if (triggered) {
            if (!st.sensorActive && st.openAmount < 0.20f && st.soundCooldown <= 0.0f && playerDistSq < 18.0f * 18.0f) {
                if (m_audio) m_audio->playSlidingDoor(true, door.center, true);
                st.soundCooldown = 0.75f;
            }
            st.sensorActive = true;
            st.holdTimer = (door.style == 5) ? 2.10f : 1.50f;
            st.openAmount = std::min(1.0f, st.openAmount + dt * 3.10f);
        } else {
            st.sensorActive = false;
            if (st.holdTimer > 0.0f) {
                st.holdTimer = std::max(0.0f, st.holdTimer - dt);
                if (st.openAmount > 0.05f && st.openAmount < 1.0f) {
                    st.openAmount = std::min(1.0f, st.openAmount + dt * 3.10f);
                }
            } else {
                if (st.openAmount > 0.88f && st.soundCooldown <= 0.0f && playerDistSq < 16.0f * 16.0f) {
                    if (m_audio) m_audio->playSlidingDoor(false, door.center, true);
                    st.soundCooldown = 0.75f;
                }
                st.openAmount = std::max(0.0f, st.openAmount - dt * 1.50f);
            }
        }
    }
}

bool GameWorld::resolveAutomaticDoorCollision(Vec2& posXZ, float radius, float entityY, Vec2* outNormal) const {
    if (!m_city) return false;
    const auto& doors = m_city->automaticDoors();
    const auto& destr = m_city->destructibleBuildings();
    bool hitAny = false;

    for (size_t i = 0; i < doors.size() && i < m_doorStates.size(); ++i) {
        if (m_doorStates[i].openAmount >= 0.32f) continue; // Open wide enough to pass cleanly
        const auto& door = doors[i];
        if (door.destructibleIdx >= 0 &&
            static_cast<size_t>(door.destructibleIdx) < destr.size() &&
            destr[static_cast<size_t>(door.destructibleIdx)].state != 0) {
            continue;
        }
        if (entityY >= door.center.y + door.height || entityY + 1.8f <= door.center.y) continue;

        const float dx = posXZ.x - door.center.x;
        const float dz = posXZ.y - door.center.z;
        const float maxR = door.halfWidth + radius + 0.5f;
        if (dx * dx + dz * dz > maxR * maxR) continue;

        const float cy = std::cos(door.yaw);
        const float sy = std::sin(door.yaw);
        const float lx =  cy * dx - sy * dz;
        const float lz =  sy * dx + cy * dz;

        const float hx = door.halfWidth;
        const float hz = door.thickness * 0.5f + 0.04f;
        const float cx = clampf(lx, -hx, hx);
        const float cz = clampf(lz, -hz, hz);
        const float rx = lx - cx;
        const float rz = lz - cz;
        const float dSq = rx * rx + rz * rz;
        if (dSq >= radius * radius) continue;

        Vec2 localN{0.0f, (lz >= 0.0f) ? 1.0f : -1.0f};
        float push = radius;
        if (dSq > 1e-6f) {
            const float d = std::sqrt(dSq);
            localN = {rx / d, rz / d};
            push = radius - d;
        } else {
            const float penX = hx - std::abs(lx);
            const float penZ = hz - std::abs(lz);
            if (penX < penZ) {
                localN = {(lx >= 0.0f) ? 1.0f : -1.0f, 0.0f};
                push = penX + radius;
            } else {
                localN = {0.0f, (lz >= 0.0f) ? 1.0f : -1.0f};
                push = penZ + radius;
            }
        }
        const Vec2 worldN{cy * localN.x + sy * localN.y, -sy * localN.x + cy * localN.y};
        posXZ.x += worldN.x * push;
        posXZ.y += worldN.y * push;
        if (outNormal) *outNormal = worldN;
        hitAny = true;
    }
    return hitAny;
}

// ============================================================================
// GameWorld::updateAmusementPark (Ferris Wheel, Carousel, Coaster, Drop Tower + 54 Riders!)
// ============================================================================
void GameWorld::updateAmusementPark(float dt) {
    if (!m_city || !m_city->amusementPark().valid) return;
    const auto& ap = m_city->amusementPark();

    // 1. Ferris Wheel smooth rotation
    m_prevFerrisAngle = m_ferrisAngle;
    m_ferrisAngle = std::fmod(m_ferrisAngle + dt * 0.26f, TWO_PI);

    // 2. Carousel spin
    m_prevCarouselAngle = m_carouselAngle;
    m_carouselAngle = std::fmod(m_carouselAngle + dt * 0.78f, TWO_PI);

    // 3. Roller Coaster energy-conserving physics along 3D closed spline!
    m_prevCoasterProgress = m_coasterProgress;
    const size_t nTr = ap.coasterTrack.size();
    if (nTr >= 4) {
        size_t i0 = static_cast<size_t>(std::floor(m_coasterProgress)) % nTr;
        size_t i1 = (i0 + 1) % nTr;
        float frac = m_coasterProgress - std::floor(m_coasterProgress);
        Vec3 currPt = lerp(ap.coasterTrack[i0], ap.coasterTrack[i1], frac);
        float segLen = std::max(distance(ap.coasterTrack[i0], ap.coasterTrack[i1]), 0.5f);
        // Slower lift-chain climb up the first quarter, thrilling gravity speed on drops & valleys!
        float dropH = std::max(0.0f, (ap.padY + 25.0f) - currPt.y);
        float targetSpeed = (m_coasterProgress < float(nTr) * 0.27f)
            ? 8.5f
            : clampf(std::sqrt(72.0f + 2.0f * 16.5f * dropH), 9.0f, 29.0f);
        m_coasterSpeed = lerpf(m_coasterSpeed, targetSpeed, clampf(dt * 3.0f, 0.0f, 1.0f));
        m_coasterProgress += (m_coasterSpeed * dt) / segLen;
        while (m_coasterProgress >= float(nTr)) m_coasterProgress -= float(nTr);
    }

    // 4. Sky-Drop Freefall Tower state machine
    m_prevDropTowerY = m_dropTowerY;
    m_dropTowerTimer += dt;
    switch (m_dropTowerPhase) {
        case 0: // Boarding at bottom
            m_dropTowerY = 0.75f;
            if (m_dropTowerTimer >= 2.6f) { m_dropTowerPhase = 1; m_dropTowerTimer = 0.0f; }
            break;
        case 1: { // Steady hoist up to 31.2m
            float t = clampf(m_dropTowerTimer / 6.8f, 0.0f, 1.0f);
            m_dropTowerY = lerpf(0.75f, 31.2f, t);
            if (t >= 1.0f) { m_dropTowerPhase = 2; m_dropTowerTimer = 0.0f; }
            break;
        }
        case 2: // Dramatic suspense pause at peak!
            m_dropTowerY = 31.2f;
            if (m_dropTowerTimer >= 2.1f) { m_dropTowerPhase = 3; m_dropTowerTimer = 0.0f; }
            break;
        case 3: { // High-G freefall plunge!
            float t = clampf(m_dropTowerTimer / 1.55f, 0.0f, 1.0f);
            float easeDrop = t * t * t;
            m_dropTowerY = lerpf(31.2f, 2.2f, easeDrop);
            if (t >= 1.0f) { m_dropTowerPhase = 4; m_dropTowerTimer = 0.0f; }
            break;
        }
        case 4: { // Smooth magnetic eddy-current brake cushion back to deck
            float t = clampf(m_dropTowerTimer / 1.25f, 0.0f, 1.0f);
            m_dropTowerY = lerpf(2.2f, 0.75f, t * (2.0f - t));
            if (t >= 1.0f) { m_dropTowerPhase = 0; m_dropTowerTimer = 0.0f; }
            break;
        }
    }

    // 5. Update exact 3D seated positions & orientations of ALL 54 Ride Passengers!
    const Mat4 ferrisRot = Mat4::rotateY(ap.ferrisYaw);
    const Vec3 ferrisAxle{ap.ferrisCenter.x, ap.ferrisAxleY, ap.ferrisCenter.z};
    auto sampleCoasterPose = [&](float prog, Vec3& outPos, Vec3& outFwd, Vec3& outRight, Vec3& outUp) {
        if (nTr < 4) { outPos = ap.center; outFwd = {0,0,1}; outRight = {1,0,0}; outUp = {0,1,0}; return; }
        float p = std::fmod(prog + float(nTr) * 10.0f, float(nTr));
        size_t i0 = static_cast<size_t>(std::floor(p)) % nTr;
        size_t i1 = (i0 + 1) % nTr;
        size_t i2 = (i0 + 2) % nTr;
        float f = p - std::floor(p);
        outPos = lerp(ap.coasterTrack[i0], ap.coasterTrack[i1], f);
        Vec3 tang0 = normalize(ap.coasterTrack[i1] - ap.coasterTrack[i0]);
        Vec3 tang1 = normalize(ap.coasterTrack[i2] - ap.coasterTrack[i1]);
        outFwd = normalize(lerp(tang0, tang1, f));
        outRight = cross({0.0f, 1.0f, 0.0f}, outFwd);
        if (outRight.lengthSq() < 1e-4f) outRight = {1.0f, 0.0f, 0.0f};
        else outRight = normalize(outRight);
        outUp = normalize(cross(outFwd, outRight));
    };

    for (auto& rr : m_rideRiders) {
        rr.prevPos = rr.pos;
        rr.prevYaw = rr.yaw;
        rr.prevCheerPhase = rr.cheerPhase;
        rr.cheerPhase += dt * (rr.rideType == 2 ? 7.5f : 2.6f);

        if (rr.rideType == 0) {
            // Seated inside Ferris Wheel Gondola (hangs 2.22m below rim crossbar!)
            float a = m_ferrisAngle + (TWO_PI * float(rr.slotIndex)) / 14.0f;
            Vec3 localPin{std::cos(a) * ap.ferrisRadius, std::sin(a) * ap.ferrisRadius, 0.0f};
            Vec3 pinWorld = ferrisAxle + ferrisRot.transformPoint(localPin);
            float seatOffZ = (rr.subSeat == 0) ? -0.36f : 0.36f;
            Vec3 seatOff = ferrisRot.transformPoint({0.0f, -2.18f, seatOffZ});
            rr.pos = pinWorld + seatOff;
            rr.yaw = ap.ferrisYaw + ((rr.subSeat == 0) ? 0.0f : PI);
        } else if (rr.rideType == 1) {
            // Seated right on a bobbing Carousel Horse!
            float a = m_carouselAngle + (TWO_PI * float(rr.slotIndex)) / 10.0f;
            float bob = 0.28f * std::sin(m_simTime * 2.8f + float(rr.slotIndex) * 1.25f);
            float rHorse = ap.carouselRadius + ((rr.slotIndex & 1u) ? 0.75f : -0.75f);
            Vec3 hPos{ap.carouselCenter.x + std::cos(a) * rHorse,
                      ap.padY + 0.70f + bob,
                      ap.carouselCenter.z + std::sin(a) * rHorse};
            rr.pos = hPos + Vec3{0.0f, 0.78f, 0.0f};
            rr.yaw = wrapAngle(-a); // Facing tangent direction of carousel horse travel!
        } else if (rr.rideType == 2) {
            // Seated inside banked 4-car Roller Coaster train!
            float carProg = m_coasterProgress - float(rr.slotIndex) * 0.92f;
            Vec3 cPos, cFwd, cRight, cUp;
            sampleCoasterPose(carProg, cPos, cFwd, cRight, cUp);
            float sideOff = (rr.subSeat == 0) ? -0.34f : 0.34f;
            rr.pos = cPos + cUp * 0.08f + cRight * sideOff - cFwd * 0.15f;
            rr.yaw = yawFromDirXZ(cFwd.x, cFwd.z);
        } else {
            // Seated facing outward on Sky-Drop Tower ring!
            float a = (TWO_PI * float(rr.slotIndex)) / 8.0f;
            Vec3 out{std::cos(a), 0.0f, std::sin(a)};
            rr.pos = ap.dropTowerCenter + out * 2.48f + Vec3{0.0f, m_dropTowerY + 0.05f, 0.0f};
            rr.yaw = yawFromDirXZ(out.x, out.z);
        }
    }

    // 6. Sync Player Seat Pose, Orientation & Velocity When Riding Any Fairground Attraction!
    if (m_activeRideType >= 0) {
        m_prevRideCheerPhase = m_rideCheerPhase;
        const bool thrillBoost = (m_activeRideType == 2 && m_coasterSpeed > 16.0f) ||
                                 (m_activeRideType == 3 && m_dropTowerPhase == 3);
        m_rideCheerPhase += dt * (thrillBoost ? 8.5f : 2.6f);

        Vec3 seatPos = m_playerPos;
        float seatYaw = m_playerYaw;
        Vec3 rideFwd = forwardFromYaw(m_playerYaw);
        float rideSpeed = 0.0f;

        if (m_activeRideType == 0) {
            // Giant Ferris Wheel Gondola
            float a = m_ferrisAngle + (TWO_PI * float(m_activeRideSlot)) / 14.0f;
            Vec3 localPin{std::cos(a) * ap.ferrisRadius, std::sin(a) * ap.ferrisRadius, 0.0f};
            Vec3 pinWorld = ferrisAxle + ferrisRot.transformPoint(localPin);
            float seatOffZ = (m_activeRideSubSeat == 0) ? -0.36f : 0.36f;
            seatPos = pinWorld + ferrisRot.transformPoint({0.0f, -2.18f, seatOffZ});
            seatYaw = wrapAngle(ap.ferrisYaw + ((m_activeRideSubSeat == 0) ? 0.0f : PI));
            rideFwd = forwardFromYaw(seatYaw);
            rideSpeed = 0.26f * ap.ferrisRadius;
        } else if (m_activeRideType == 1) {
            // Spinning Grand Carousel Painted Horse
            float a = m_carouselAngle + (TWO_PI * float(m_activeRideSlot)) / 10.0f;
            float bob = 0.28f * std::sin(m_simTime * 2.8f + float(m_activeRideSlot) * 1.25f);
            float rHorse = ap.carouselRadius + ((m_activeRideSlot & 1u) ? 0.75f : -0.75f);
            Vec3 hPos{ap.carouselCenter.x + std::cos(a) * rHorse,
                      ap.padY + 0.70f + bob,
                      ap.carouselCenter.z + std::sin(a) * rHorse};
            seatPos = hPos + Vec3{0.0f, 0.78f, 0.0f};
            seatYaw = wrapAngle(-a);
            rideFwd = forwardFromYaw(seatYaw);
            rideSpeed = 0.78f * rHorse;
        } else if (m_activeRideType == 2) {
            // Oceanfront Cyclone Roller Coaster Front-Row Lead Car!
            float carProg = m_coasterProgress - float(m_activeRideSlot) * 0.92f;
            Vec3 cPos, cFwd, cRight, cUp;
            sampleCoasterPose(carProg, cPos, cFwd, cRight, cUp);
            float sideOff = (m_activeRideSubSeat == 0) ? -0.34f : 0.34f;
            seatPos = cPos + cUp * 0.08f + cRight * sideOff - cFwd * 0.15f;
            seatYaw = yawFromDirXZ(cFwd.x, cFwd.z);
            rideFwd = cFwd;
            rideSpeed = m_coasterSpeed;
        } else if (m_activeRideType == 3) {
            // Sky-Drop Freefall Tower Outward Seat!
            float a = (TWO_PI * float(m_activeRideSlot)) / 8.0f;
            Vec3 out{std::cos(a), 0.0f, std::sin(a)};
            seatPos = ap.dropTowerCenter + out * 2.48f + Vec3{0.0f, m_dropTowerY + 0.05f, 0.0f};
            seatYaw = yawFromDirXZ(out.x, out.z);
            rideFwd = out;
            rideSpeed = std::abs(m_dropTowerY - m_prevDropTowerY) / std::max(dt, 1e-4f);
        }

        m_playerVel = (seatPos - m_playerPrevPos) / std::max(dt, 1e-4f);
        m_playerPos = seatPos;
        m_playerYaw = seatYaw;
        m_rideFwd = rideFwd;
        m_rideSpeedMs = rideSpeed;
        m_playerGrounded = true;
        g_aux.playerSwimming = false;
    }
}

// ============================================================================
// Usable Fairground Rides: Proximity Check, Boarding & Safe Boardwalk Dismount
// ============================================================================
int GameWorld::findNearestFairgroundRide(Vec3& outBoardPos, float& outDist) const {
    outDist = 1e9f;
    if (!m_city || !m_city->amusementPark().valid) return -1;
    const auto& ap = m_city->amusementPark();
    if (distanceXZ(m_playerPos, ap.center) > 130.0f) return -1;

    int bestRide = -1;
    float bestDist = 1e9f;
    Vec3 bestPos = ap.center;

    // 0: Giant Ferris Wheel
    {
        float d = distanceXZ(m_playerPos, ap.ferrisCenter);
        if (d < 16.5f && d < bestDist) {
            bestDist = d;
            bestRide = 0;
            bestPos = ap.ferrisCenter;
        }
    }
    // 1: Spinning Grand Carousel
    {
        float d = distanceXZ(m_playerPos, ap.carouselCenter);
        if (d < 12.5f && d < bestDist) {
            bestDist = d;
            bestRide = 1;
            bestPos = ap.carouselCenter;
        }
    }
    // 2: Oceanfront Cyclone Roller Coaster (boarding station OR any low track straightaway!)
    if (!ap.coasterTrack.empty()) {
        float dStation = distanceXZ(m_playerPos, ap.coasterTrack[0]);
        float bestCoasterD = (dStation < 15.0f) ? dStation : 1e9f;
        Vec3 bestCoasterPt = ap.coasterTrack[0];
        for (const Vec3& pt : ap.coasterTrack) {
            if (pt.y > ap.padY + 7.2f) continue;
            float d = distanceXZ(m_playerPos, pt);
            if (d < 10.5f && d < bestCoasterD) {
                bestCoasterD = d;
                bestCoasterPt = pt;
            }
        }
        if (bestCoasterD < bestDist) {
            bestDist = bestCoasterD;
            bestRide = 2;
            bestPos = bestCoasterPt;
        }
    }
    // 3: Sky-Drop Freefall Tower
    {
        float d = distanceXZ(m_playerPos, ap.dropTowerCenter);
        if (d < 11.5f && d < bestDist) {
            bestDist = d;
            bestRide = 3;
            bestPos = ap.dropTowerCenter;
        }
    }

    outBoardPos = bestPos;
    outDist = bestDist;
    return bestRide;
}

bool GameWorld::tryBoardOrExitFairgroundRide() {
    if (m_activeRideType >= 0) {
        exitFairgroundRide(true);
        return true;
    }
    if (!m_city || !m_city->amusementPark().valid || m_activeVehicleIdx >= 0 || m_casinoActiveGame != 0 || m_debugFlyMode) {
        return false;
    }

    Vec3 boardRef{};
    float boardDist = 0.0f;
    const int rideType = findNearestFairgroundRide(boardRef, boardDist);
    if (rideType < 0) return false;

    const auto& ap = m_city->amusementPark();

    // Save a guaranteed safe dry boardwalk exit spot right where the player boarded
    Vec2 exitXZ{m_playerPos.x, m_playerPos.z};
    m_city->resolveCircleCollision(exitXZ, 0.65f, ap.padY, 1.8f);
    float exitY = std::max(ap.padY, m_city->getGroundHeight(exitXZ.x, exitXZ.y));
    m_rideExitPos = {exitXZ.x, exitY, exitXZ.y};

    m_activeRideType = rideType;
    m_activeRideSlot = 0;
    m_activeRideSubSeat = 0;
    m_rideCheerPhase = 0.0f;
    m_prevRideCheerPhase = 0.0f;
    m_reloadTimer = 0.0f;
    m_playerVel = {0.0f, 0.0f, 0.0f};
    g_aux.playerSwimming = false;

    const Mat4 ferrisRot = Mat4::rotateY(ap.ferrisYaw);
    const Vec3 ferrisAxle{ap.ferrisCenter.x, ap.ferrisAxleY, ap.ferrisCenter.z};
    Vec3 initSeatPos = m_playerPos;
    float initSeatYaw = m_playerYaw;

    if (rideType == 0) {
        // Board whichever Ferris Wheel gondola is currently closest to the ground platform!
        uint8_t lowestSlot = 0;
        float lowestSin = 2.0f;
        for (uint8_t g = 0; g < 14; ++g) {
            float a = m_ferrisAngle + (TWO_PI * float(g)) / 14.0f;
            float s = std::sin(a);
            if (s < lowestSin) { lowestSin = s; lowestSlot = g; }
        }
        m_activeRideSlot = lowestSlot;
        m_activeRideSubSeat = 1; // Ocean-facing bench!
        float a = m_ferrisAngle + (TWO_PI * float(lowestSlot)) / 14.0f;
        Vec3 pinWorld = ferrisAxle + ferrisRot.transformPoint({std::cos(a) * ap.ferrisRadius, std::sin(a) * ap.ferrisRadius, 0.0f});
        initSeatPos = pinWorld + ferrisRot.transformPoint({0.0f, -2.18f, 0.36f});
        initSeatYaw = wrapAngle(ap.ferrisYaw + PI);
        m_hud.statusBanner = "BOARDED GIANT FERRIS WHEEL!  |  [V] 1ST/3RD POV  |  [E]/[F] EXIT";
    } else if (rideType == 1) {
        // Board the painted Carousel Horse closest to the player!
        uint8_t bestHorse = 0;
        float bestD = 1e9f;
        for (uint8_t h = 0; h < 10; ++h) {
            float a = m_carouselAngle + (TWO_PI * float(h)) / 10.0f;
            float rH = ap.carouselRadius + ((h & 1u) ? 0.75f : -0.75f);
            Vec3 hp{ap.carouselCenter.x + std::cos(a) * rH, ap.padY + 1.48f, ap.carouselCenter.z + std::sin(a) * rH};
            float d = distanceXZ(m_playerPos, hp);
            if (d < bestD) { bestD = d; bestHorse = h; }
        }
        m_activeRideSlot = bestHorse;
        m_activeRideSubSeat = 0;
        float a = m_carouselAngle + (TWO_PI * float(bestHorse)) / 10.0f;
        float bob = 0.28f * std::sin(m_simTime * 2.8f + float(bestHorse) * 1.25f);
        float rH = ap.carouselRadius + ((bestHorse & 1u) ? 0.75f : -0.75f);
        initSeatPos = {ap.carouselCenter.x + std::cos(a) * rH, ap.padY + 1.48f + bob, ap.carouselCenter.z + std::sin(a) * rH};
        initSeatYaw = wrapAngle(-a);
        m_hud.statusBanner = "BOARDED SPINNING GRAND CAROUSEL!  |  [V] 1ST/3RD POV  |  [E]/[F] EXIT";
    } else if (rideType == 2) {
        // Front-row lead car seat on the Oceanfront Cyclone Roller Coaster!
        m_activeRideSlot = 0;
        m_activeRideSubSeat = 1;
        const size_t nTr = ap.coasterTrack.size();
        if (nTr >= 4) {
            float p = std::fmod(m_coasterProgress + float(nTr) * 10.0f, float(nTr));
            size_t i0 = static_cast<size_t>(std::floor(p)) % nTr;
            size_t i1 = (i0 + 1) % nTr;
            float f = p - std::floor(p);
            Vec3 cPos = lerp(ap.coasterTrack[i0], ap.coasterTrack[i1], f);
            Vec3 cFwd = normalize(ap.coasterTrack[i1] - ap.coasterTrack[i0]);
            Vec3 cRight = cross({0.0f, 1.0f, 0.0f}, cFwd);
            cRight = (cRight.lengthSq() < 1e-4f) ? Vec3{1.0f, 0.0f, 0.0f} : normalize(cRight);
            Vec3 cUp = normalize(cross(cFwd, cRight));
            initSeatPos = cPos + cUp * 0.08f + cRight * 0.34f - cFwd * 0.15f;
            initSeatYaw = yawFromDirXZ(cFwd.x, cFwd.z);
            m_rideFwd = cFwd;
        }
        m_hud.statusBanner = "BOARDED CYCLONE ROLLER COASTER (FRONT ROW)!  |  [V] 1ST/3RD POV  |  [E]/[F] EXIT";
    } else {
        // Board the closest outward-facing seat on the Sky-Drop Freefall Tower & begin a fresh launch!
        uint8_t bestSeat = 0;
        float bestD = 1e9f;
        for (uint8_t s = 0; s < 8; ++s) {
            float a = (TWO_PI * float(s)) / 8.0f;
            Vec3 sp = ap.dropTowerCenter + Vec3{std::cos(a) * 2.48f, 0.75f, std::sin(a) * 2.48f};
            float d = distanceXZ(m_playerPos, sp);
            if (d < bestD) { bestD = d; bestSeat = s; }
        }
        m_activeRideSlot = bestSeat;
        m_activeRideSubSeat = 0;
        // Start from loading deck with a crisp 1-second harness buckle-in so you get the full 31m hoist + freefall!
        m_dropTowerPhase = 0;
        m_dropTowerTimer = 1.6f;
        m_dropTowerY = 0.75f;
        m_prevDropTowerY = 0.75f;
        float a = (TWO_PI * float(bestSeat)) / 8.0f;
        Vec3 out{std::cos(a), 0.0f, std::sin(a)};
        initSeatPos = ap.dropTowerCenter + out * 2.48f + Vec3{0.0f, m_dropTowerY + 0.05f, 0.0f};
        initSeatYaw = yawFromDirXZ(out.x, out.z);
        m_hud.statusBanner = "BUCKLED INTO SKY-DROP FREEFALL TOWER! HOLD ON!  |  [V] POV  |  [E]/[F] EXIT";
    }

    m_playerPos = initSeatPos;
    m_playerPrevPos = initSeatPos;
    m_playerYaw = initSeatYaw;
    m_playerPrevYaw = initSeatYaw;
    m_camera.yaw = initSeatYaw;
    m_camera.pitch = (rideType == 0) ? -0.10f : -0.06f;
    g_aux.camManualLookCooldown = 0.0f;
    m_bannerTimer = 4.2f;
    if (m_audio) m_audio->playImpact(0.65f);
    return true;
}

void GameWorld::exitFairgroundRide(bool showBanner) {
    if (m_activeRideType < 0) return;
    Vec3 safeExit = m_rideExitPos;
    if (m_city) {
        Vec2 exz{safeExit.x, safeExit.z};
        m_city->resolveCircleCollision(exz, 0.65f, safeExit.y, 1.8f);
        safeExit.x = exz.x;
        safeExit.z = exz.y;
        safeExit.y = std::max(0.15f, m_city->getGroundHeight(exz.x, exz.y));
    }
    m_playerPos = safeExit;
    m_playerPrevPos = safeExit;
    m_playerVel = {0.0f, 0.0f, 0.0f};
    m_playerGrounded = true;
    g_aux.playerSwimming = false;
    m_activeRideType = -1;
    m_rideSpeedMs = 0.0f;
    if (showBanner) {
        m_hud.statusBanner = "EXITED FAIRGROUND RIDE";
        m_bannerTimer = 2.4f;
    }
    if (m_audio) m_audio->playImpact(0.45f);
}

// ============================================================================
// ============================================================================
// Active City Attack Emergency Detection & Police Priority Target Selection
// ============================================================================
bool GameWorld::isCityAttackActive() const {
    if (m_kaiju.active && !m_kaiju.defeated && m_kaiju.phase != 5) return true;
    if (m_lavaBoss.active && !m_lavaBoss.defeated && m_lavaBoss.phase != 3) return true;
    if (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk && m_ghostRaid.shipPhase != 3) return true;
    for (const auto& gp : m_ghostRaid.pirates) {
        if (gp.spawned && gp.alive) return true;
    }
    for (const auto& ml : m_lavaBoss.minis) {
        if (ml.alive) return true;
    }
    if (m_pyramid.mummy.active && !m_pyramid.mummy.defeated && m_pyramid.mummy.phase != 3) return true;
    for (const auto& sk : m_pyramid.skeletons) {
        if (sk.alive) return true;
    }
    if (m_snowBoss.active && !m_snowBoss.defeated && m_snowBoss.phase != 3) return true;
    for (const auto& sm : m_snowBoss.snowmen) {
        if (sm.alive) return true;
    }
    return false;
}

bool GameWorld::getPoliceDefenseTarget(const Vec3& fromPos, bool preferWaterTarget,
                                       Vec3& outMovePos, Vec3& outAimPos,
                                       int& outTargetKind, float& outStandOffDist) const {
    // Priority 1: Colossal Ocean Kaiju Titan — ALL police focus on the Kaiju first!
    if (m_kaiju.active && !m_kaiju.defeated && m_kaiju.phase != 5) {
        outMovePos = m_kaiju.pos;
        outAimPos = m_kaiju.pos + Vec3{0.0f, 22.0f, 0.0f};
        outTargetKind = 1;
        outStandOffDist = preferWaterTarget ? 74.0f : 58.0f;
        return true;
    }
    // Priority 2: Colossal Abominable Snow Monster & Giant Lava Monster rampaging in the city
    if (m_snowBoss.active && !m_snowBoss.defeated && m_snowBoss.phase != 3) {
        outMovePos = m_snowBoss.pos;
        outAimPos = m_snowBoss.pos + Vec3{0.0f, m_snowBoss.scale * 1.15f, 0.0f};
        outTargetKind = 4;
        outStandOffDist = clampf(32.0f + m_snowBoss.scale * 1.25f, 36.0f, 82.0f);
        return true;
    }
    if (m_lavaBoss.active && !m_lavaBoss.defeated && m_lavaBoss.phase != 3) {
        outMovePos = m_lavaBoss.pos;
        outAimPos = m_lavaBoss.pos + Vec3{0.0f, 34.0f, 0.0f};
        outTargetKind = 4;
        outStandOffDist = preferWaterTarget ? 82.0f : 68.0f;
        return true;
    }
    // Priority 3: Pirate Ghost Ship (preferred by Harbor Patrol Boats & Helicopter) & Ghost Pirates
    const bool ghostShipAlive = (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk && m_ghostRaid.shipPhase != 3);
    if (preferWaterTarget && ghostShipAlive) {
        outMovePos = m_ghostRaid.shipPos;
        outAimPos = m_ghostRaid.shipPos + Vec3{0.0f, 6.5f, 0.0f};
        outTargetKind = 3;
        outStandOffDist = 48.0f;
        return true;
    }
    int bestPirate = -1;
    float bestPirateD2 = 1e30f;
    for (int i = 0; i < static_cast<int>(m_ghostRaid.pirates.size()); ++i) {
        const auto& gp = m_ghostRaid.pirates[static_cast<size_t>(i)];
        if (!gp.spawned || !gp.alive) continue;
        float d2 = distanceSqXZ(fromPos, gp.pos);
        if (d2 < bestPirateD2) {
            bestPirateD2 = d2;
            bestPirate = i;
        }
    }
    if (bestPirate >= 0) {
        const auto& gp = m_ghostRaid.pirates[static_cast<size_t>(bestPirate)];
        outMovePos = gp.pos;
        outAimPos = gp.pos + Vec3{0.0f, 1.25f * gp.heightScale, 0.0f};
        outTargetKind = 2;
        outStandOffDist = 20.0f;
        return true;
    }
    if (ghostShipAlive) {
        outMovePos = m_ghostRaid.shipPos;
        outAimPos = m_ghostRaid.shipPos + Vec3{0.0f, 6.5f, 0.0f};
        outTargetKind = 3;
        outStandOffDist = 44.0f;
        return true;
    }
    // Priority 4: Remaining Mini Lava Monsters
    int bestMini = -1;
    float bestMiniD2 = 1e30f;
    for (int i = 0; i < static_cast<int>(m_lavaBoss.minis.size()); ++i) {
        const auto& ml = m_lavaBoss.minis[static_cast<size_t>(i)];
        if (!ml.alive) continue;
        float d2 = distanceSqXZ(fromPos, ml.pos);
        if (d2 < bestMiniD2) {
            bestMiniD2 = d2;
            bestMini = i;
        }
    }
    if (bestMini >= 0) {
        const auto& ml = m_lavaBoss.minis[static_cast<size_t>(bestMini)];
        outMovePos = ml.pos;
        outAimPos = ml.pos + Vec3{0.0f, 1.15f * ml.scale, 0.0f};
        outTargetKind = 5;
        outStandOffDist = 18.0f;
        return true;
    }
    // Priority 5: Magical Pharaoh Mummy & Summoned Undead Skeletons
    if (m_pyramid.mummy.active && !m_pyramid.mummy.defeated && m_pyramid.mummy.phase != 3) {
        outMovePos = m_pyramid.mummy.pos;
        outAimPos = m_pyramid.mummy.pos + Vec3{0.0f, 1.15f * m_pyramid.mummy.scale, 0.0f};
        outTargetKind = 6;
        outStandOffDist = clampf(22.0f + m_pyramid.mummy.scale * 2.4f, 22.0f, 56.0f);
        return true;
    }
    int bestSkel = -1;
    float bestSkelD2 = 1e30f;
    for (int i = 0; i < static_cast<int>(m_pyramid.skeletons.size()); ++i) {
        const auto& sk = m_pyramid.skeletons[static_cast<size_t>(i)];
        if (!sk.alive) continue;
        float d2 = distanceSqXZ(fromPos, sk.pos);
        if (d2 < bestSkelD2) { bestSkelD2 = d2; bestSkel = i; }
    }
    if (bestSkel >= 0) {
        const auto& sk = m_pyramid.skeletons[static_cast<size_t>(bestSkel)];
        outMovePos = sk.pos;
        outAimPos = sk.pos + Vec3{0.0f, 1.25f * sk.scale, 0.0f};
        outTargetKind = 7;
        outStandOffDist = 18.0f;
        return true;
    }
    return false;
}

// ============================================================================
// GameWorld::triggerPoliceStationSwarm (Dozens of Officers Swarm Out + Launch Police Gunship!)
// ============================================================================
void GameWorld::triggerPoliceStationSwarm(const char* reason) {
    if (isCityAttackActive()) return;
    if (!m_city || !m_city->policeStation().valid) return;
    if (m_policeSwarmCooldown > 0.0f && m_policeStationAlerted) return;

    m_policeStationAlerted = true;
    m_policeSwarmCooldown  = 14.0f;
    m_wantedLevel          = 5;
    m_wantedHeat           = 6.0f;
    m_timeSinceSeenByPolice = 0.0f;

    // Queue 36 armed precinct officers to pour out of Police HQ doors & sally-port in relentless waves!
    m_policeSwarmRemaining = std::max(m_policeSwarmRemaining, 36);
    m_policeSwarmWaveTimer = 0.0f;

    // Immediate first wave of 14 armed officers bursting straight out of the Precinct entrance!
    const auto& ps = m_city->policeStation();
    int firstWave = std::min(14, m_policeSwarmRemaining);
    for (int i = 0; i < firstWave && m_peds.size() < 1050; ++i) {
        float spreadX = (float(i % 7) - 3.0f) * 2.4f + randRange(-0.8f, 0.8f);
        float spreadZ = float(i / 7) * 2.8f + randRange(0.5f, 2.5f);
        Vec2 sxz{ps.doorPos.x + spreadX, ps.doorPos.z + spreadZ};
        float gy = std::max(ps.padY, m_city->getGroundHeight(sxz.x, sxz.y));
        Pedestrian cop{};
        cop.id = g_aux.nextEntityId++;
        cop.pos = {sxz.x, gy, sxz.y};
        cop.prevPos = cop.pos;
        cop.yaw = yawFromDirXZ(m_playerPos.x - sxz.x, m_playerPos.z - sxz.y);
        cop.prevYaw = cop.yaw;
        cop.alive = true;
        configurePedAppearance(cop, true);
        cop.health = 135.0f;
        m_peds.push_back(cop);
        --m_policeSwarmRemaining;
    }

    // Activate all Police Cruisers (including HQ parked fleet!) & immediately scramble the Police Attack Helicopter!
    for (auto& v : m_vehicles) {
        if (v.isPolice && !v.wrecked) {
            v.sirenOn = true;
            if (!v.playerControlled) v.occupiedByAI = true;
        }
    }

    m_hud.statusBanner = std::string(reason ? reason : "POLICE HQ UNDER ATTACK!") + "  -  DOZENS OF POLICE SWARMING!";
    m_bannerTimer = 5.0f;
}

// ============================================================================
// GameWorld::updatePoliceHeliAI (Unarmed Police Pursuit Helicopter w/ Tracking Spotlight!)
// ============================================================================
void GameWorld::updatePoliceHeliAI(Vehicle& h, float dt, bool& anyPoliceHasLOS) {
    if (h.wrecked) {
        // Spiraling flaming crash descent!
        h.vel.y -= kGravity * 0.65f * dt;
        h.pos += h.vel * dt;
        h.yaw = wrapAngle(h.yaw + dt * 4.5f);
        h.roll = clampf(h.roll + dt * 0.8f, -1.2f, 1.2f);
        float gH = m_city ? std::max(0.0f, m_city->getGroundHeight(h.pos.x, h.pos.z)) : 0.0f;
        if (h.pos.y <= gH + 0.5f) {
            h.pos.y = gH + 0.35f;
            h.vel = {0.0f, 0.0f, 0.0f};
        } else if (rand01() < dt * 28.0f) {
            spawnParticle(h.pos, {randRange(-2, 2), randRange(1, 4), randRange(-2, 2)},
                          {0.15f, 0.14f, 0.14f, 0.78f}, randRange(1.2f, 2.4f), 0.9f, 0.0f);
        }
        return;
    }

    const bool cityAttack = isCityAttackActive();
    const bool scrambled = cityAttack || (m_wantedLevel >= 4) || m_policeStationAlerted;
    if (!scrambled) {
        // Idle parked cleanly on the Police Station HQ rooftop helipad!
        h.sirenOn = false;
        h.throttleLevel = lerpf(h.throttleLevel, 0.18f, clampf(dt * 2.0f, 0.0f, 1.0f));
        h.rotorSpin = std::fmod(h.rotorSpin + dt * 5.0f, TWO_PI * 100.0f);
        h.pitch = lerpf(h.pitch, 0.0f, clampf(dt * 4.0f, 0.0f, 1.0f));
        h.roll  = lerpf(h.roll,  0.0f, clampf(dt * 4.0f, 0.0f, 1.0f));
        h.vel   = {0.0f, 0.0f, 0.0f};
        if (m_city && m_city->policeStation().valid) {
            h.pos = lerp(h.pos, m_city->policeStation().helipadPos, clampf(dt * 1.5f, 0.0f, 1.0f));
        }
        return;
    }

    // Active airborne Unarmed Police Pursuit Helicopter orbiting with tracking searchlight!
    h.sirenOn = true;
    h.sirenPhase += dt * 11.0f;
    h.throttleLevel = lerpf(h.throttleLevel, 0.92f, clampf(dt * 3.0f, 0.0f, 1.0f));
    h.rotorSpin = std::fmod(h.rotorSpin + dt * 32.0f, TWO_PI * 100.0f);
    m_policeHeliOrbitAngle = wrapAngle(m_policeHeliOrbitAngle + dt * 0.42f);

    Vec3 focusMovePos = m_playerPos;
    Vec3 focusAimPos  = m_playerPos + Vec3{0.0f, 1.0f, 0.0f};
    float orbitRad = 58.0f;
    float minAltAboveTarget = 30.0f;
    float minAltFloor = 42.0f;
    if (cityAttack) {
        int tgtKind = 0;
        float standOff = 60.0f;
        if (getPoliceDefenseTarget(h.pos, true, focusMovePos, focusAimPos, tgtKind, standOff)) {
            if (tgtKind == 1 || tgtKind == 4) {
                orbitRad = 86.0f;
                minAltAboveTarget = 36.0f;
                minAltFloor = 66.0f;
            } else {
                orbitRad = 62.0f;
                minAltAboveTarget = 28.0f;
                minAltFloor = 44.0f;
            }
        }
    }

    Vec3 desiredXZ{
        focusMovePos.x + std::cos(m_policeHeliOrbitAngle) * orbitRad,
        0.0f,
        focusMovePos.z + std::sin(m_policeHeliOrbitAngle) * orbitRad
    };
    float groundUnder = m_city ? std::max(0.0f, m_city->getGroundHeight(h.pos.x, h.pos.z)) : 0.0f;
    float desiredAlt = std::max(std::max(groundUnder + 36.0f, focusAimPos.y + minAltAboveTarget), minAltFloor);
    Vec3 desiredPos{desiredXZ.x, desiredAlt, desiredXZ.z};

    Vec3 toDes = desiredPos - h.pos;
    float distDes = toDes.length();
    Vec3 desiredVel = (distDes > 1.0f) ? (toDes / distDes) * clampf(distDes * 1.15f, 8.0f, 44.0f) : Vec3{0.0f, 0.0f, 0.0f};
    h.vel = lerp(h.vel, desiredVel, clampf(dt * 2.4f, 0.0f, 1.0f));
    h.pos += h.vel * dt;
    h.speed = std::hypot(h.vel.x, h.vel.z);

    // Keep nose & aerial searchlight spotlight aimed smoothly toward the Kaiju/pirates (or player when wanted)!
    Vec3 toTarget = focusAimPos - h.pos;
    float distTarget = toTarget.length();
    float aimYaw = yawFromDirXZ(toTarget.x, toTarget.z);
    h.yaw = approachAngle(h.yaw, aimYaw, dt * 3.4f);

    Vec3 fwd = forwardFromYaw(h.yaw);
    Vec3 right = rightFromYaw(h.yaw);
    float fwdSpd = dot(h.vel, fwd);
    float sideSpd = dot(h.vel, right);
    h.pitch = lerpf(h.pitch, clampf(fwdSpd * 0.011f, -0.24f, 0.28f), clampf(dt * 4.0f, 0.0f, 1.0f));
    h.roll  = lerpf(h.roll,  clampf(-sideSpd * 0.014f, -0.34f, 0.34f), clampf(dt * 4.0f, 0.0f, 1.0f));

    // Line-of-sight Tracking & Sweeping Aerial Searchlight Spotlight (NO weapons — pure pursuit spotlight!)
    if (!cityAttack && distTarget < 125.0f && distTarget > 2.0f) {
        float hitD = 0.0f;
        Vec3 hitN{};
        Vec3 eyeA = h.pos + Vec3{0.0f, 0.4f, 0.0f};
        Vec3 dirP = toTarget / distTarget;
        bool blocked = m_city ? m_city->raycastBuildings(eyeA, dirP, distTarget - 1.5f, hitD, hitN) : false;
        if (!blocked) {
            anyPoliceHasLOS = true;
        }
    }
}

void GameWorld::spawnBuildingRubble(const Vec3& center, const Vec3& bScale, int count, bool permanentMound) {
    const float hw = bScale.x * 0.44f;
    const float hd = bScale.z * 0.44f;
    for (int i = 0; i < count; ++i) {
        if (m_fallingProps.size() >= 320) {
            // Recycle oldest non-permanent debris first
            bool freed = false;
            for (size_t k = 0; k < m_fallingProps.size(); ++k) {
                if (!m_fallingProps[k].isPermanentRubble) {
                    m_fallingProps[k] = m_fallingProps.back();
                    m_fallingProps.pop_back();
                    freed = true;
                    break;
                }
            }
            if (!freed) break;
        }
        FallingProp fp{};
        fp.mesh = MeshID::RubbleChunk;
        fp.albedoTint = {randRange(0.46f, 0.68f), randRange(0.44f, 0.65f), randRange(0.42f, 0.62f), -1.0f};
        fp.pbrParams  = {0.88f, 0.06f, 0.0f, static_cast<float>(MaterialType::Concrete)};
        fp.yaw   = randRange(0.0f, TWO_PI);
        fp.pitch = randRange(-0.8f, 0.8f);
        fp.roll  = randRange(-0.8f, 0.8f);
        fp.prevYaw = fp.yaw; fp.prevPitch = fp.pitch; fp.prevRoll = fp.roll;

        if (permanentMound) {
            float rx = randRange(-hw, hw);
            float rz = randRange(-hd, hd);
            float centerFactor = clampf(1.0f - std::hypot(rx / std::max(1.0f, hw), rz / std::max(1.0f, hd)) * 0.65f, 0.25f, 1.0f);
            float sx = randRange(1.8f, 3.8f);
            float sy = randRange(1.1f, 2.8f) * centerFactor;
            float sz = randRange(1.8f, 3.8f);
            float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(center.x + rx, center.z + rz)) : center.y;
            fp.pos     = {center.x + rx, gy + sy * 0.35f, center.z + rz};
            fp.prevPos = fp.pos;
            fp.scale   = {sx, sy, sz};
            fp.resting = true;
            fp.isPermanentRubble = true;
            fp.maxLife = 99999.0f;
            fp.life    = 99999.0f;
        } else {
            float ang = randRange(0.0f, TWO_PI);
            float rad = randRange(0.25f, 0.95f);
            fp.pos = {
                center.x + std::cos(ang) * hw * rad,
                center.y + randRange(2.0f, std::min(bScale.y * 0.75f, 24.0f)),
                center.z + std::sin(ang) * hd * rad
            };
            fp.prevPos = fp.pos;
            fp.vel = {
                std::cos(ang) * randRange(5.0f, 19.0f),
                randRange(6.0f, 18.0f),
                std::sin(ang) * randRange(5.0f, 19.0f)
            };
            float sc = randRange(0.75f, 2.1f);
            fp.scale = {sc, sc * randRange(0.6f, 1.1f), sc * randRange(0.8f, 1.3f)};
            fp.angVelYaw   = randRange(-4.5f, 4.5f);
            fp.angVelPitch = randRange(-5.5f, 5.5f);
            fp.angVelRoll  = randRange(-5.5f, 5.5f);
            fp.life    = randRange(14.0f, 24.0f);
            fp.maxLife = fp.life;
        }
        m_fallingProps.push_back(fp);
    }
}

void GameWorld::smashPropsAlongMotion(const Vec3& pos, const Vec3& vel, float radius, bool heavyVehicle, bool awardScore) {
    if (!m_city) return;
    auto& props = m_city->destructibleProps();
    auto& statics = m_city->mutableStaticInstances();

    const float spd = std::sqrt(vel.x * vel.x + vel.z * vel.z);
    const auto& colliders = m_city->colliders();
    m_city->queryDestructibleProps(pos.x, pos.z, radius + 3.8f, m_scratchPropIndices);
    for (uint32_t propIdx : m_scratchPropIndices) {
        if (propIdx >= props.size()) continue;
        auto& dp = props[propIdx];
        if (dp.destroyed) continue;
        // Regular cars & bullets bounce off massive shipping crates & all thick trees unless moving fast or driving a tank/truck
        if (!heavyVehicle && isHeavyProp(dp.mesh) && spd < 18.0f) {
            continue;
        }
        float dx = dp.worldPos.x - pos.x;
        float dz = dp.worldPos.z - pos.z;
        if (dp.mesh == MeshID::ZooFence && dp.colliderIdx >= 0 &&
            static_cast<size_t>(dp.colliderIdx) < colliders.size()) {
            // Exact circle-vs-AABB hit test along the full ~6m fence wall panel so hitting any point knocks it down cleanly!
            const AABB& fb = colliders[static_cast<size_t>(dp.colliderIdx)].box;
            float cx = clampf(pos.x, fb.min.x, fb.max.x);
            float cz = clampf(pos.z, fb.min.z, fb.max.z);
            float fdx = pos.x - cx;
            float fdz = pos.z - cz;
            float hitR = radius + 0.35f;
            if (fdx * fdx + fdz * fdz > hitR * hitR) continue;
        } else {
            float hitR = radius + dp.radius;
            if (dx * dx + dz * dz > hitR * hitR) continue;
        }
        if (std::abs(dp.worldPos.y - pos.y) > dp.height + 2.5f) continue;

        dp.destroyed = true;
        // Hide static prop mesh (and paired tree canopy/fronds!), disable solid collider, and mark GPU SSBO slots dirty
        if (dp.staticInstanceIdx < statics.size()) {
            statics[dp.staticInstanceIdx].model = Mat4::scale({0.0f, 0.0f, 0.0f});
            statics[dp.staticInstanceIdx].prevModel = statics[dp.staticInstanceIdx].model;
            m_city->markStaticInstanceDirty(dp.staticInstanceIdx);
        }
        if (dp.secondaryInstanceIdx >= 0 && static_cast<size_t>(dp.secondaryInstanceIdx) < statics.size()) {
            statics[static_cast<size_t>(dp.secondaryInstanceIdx)].model = Mat4::scale({0.0f, 0.0f, 0.0f});
            statics[static_cast<size_t>(dp.secondaryInstanceIdx)].prevModel = statics[static_cast<size_t>(dp.secondaryInstanceIdx)].model;
            m_city->markStaticInstanceDirty(static_cast<uint32_t>(dp.secondaryInstanceIdx));
        }
        if (dp.colliderIdx >= 0) {
            m_city->disableCollider(dp.colliderIdx);
        }
        if (dp.trafficSignalIdx >= 0) {
            m_city->disableTrafficSignal(dp.trafficSignalIdx);
        }

        // Launch live tumbling 3D rigid-body prop!
        if (m_fallingProps.size() < 320) {
            FallingProp fp{};
            fp.pos     = dp.worldPos + Vec3{0.0f, 0.25f, 0.0f};
            fp.prevPos = fp.pos;
            Vec3 launchDir = (spd > 1.0f) ? normalize(Vec3{vel.x, 0.0f, vel.z}) : normalize(Vec3{dx, 0.0f, dz});
            float launchSpd = clampf(spd * 0.95f + 5.5f, 6.0f, 26.0f);
            fp.vel = launchDir * launchSpd + Vec3{randRange(-2.5f, 2.5f), randRange(3.5f, 8.5f), randRange(-2.5f, 2.5f)};
            // Extract uniform scale from column 0 of baseModel
            float sx = std::sqrt(dp.baseModel.m[0] * dp.baseModel.m[0] + dp.baseModel.m[1] * dp.baseModel.m[1] + dp.baseModel.m[2] * dp.baseModel.m[2]);
            float sy = std::sqrt(dp.baseModel.m[4] * dp.baseModel.m[4] + dp.baseModel.m[5] * dp.baseModel.m[5] + dp.baseModel.m[6] * dp.baseModel.m[6]);
            float sz = std::sqrt(dp.baseModel.m[8] * dp.baseModel.m[8] + dp.baseModel.m[9] * dp.baseModel.m[9] + dp.baseModel.m[10] * dp.baseModel.m[10]);
            fp.scale = {std::max(sx, 0.2f), std::max(sy, 0.2f), std::max(sz, 0.2f)};
            fp.yaw   = std::atan2(dp.baseModel.m[8], dp.baseModel.m[10]);
            fp.prevYaw = fp.yaw;
            fp.angVelYaw   = randRange(-3.2f, 3.2f);
            fp.angVelPitch = randRange(3.5f, 7.5f) * (randRange(-1.0f, 1.0f) >= 0.0f ? 1.0f : -1.0f);
            fp.angVelRoll  = randRange(-4.5f, 4.5f);
            fp.mesh       = dp.mesh;
            fp.albedoTint = dp.baseTint;
            fp.pbrParams  = dp.pbrParams;
            if (dp.secondaryInstanceIdx >= 0) {
                fp.hasSecondary      = true;
                fp.secondaryMesh     = dp.secondaryMesh;
                fp.secondaryTint     = dp.secondaryTint;
                fp.secondaryPbrParams = dp.secondaryPbrParams;
            }
            fp.life    = 32.0f;
            fp.maxLife = 32.0f;
            m_fallingProps.push_back(fp);
        }

        // Fire Hydrant bursts into a towering pressurized white water geyser!
        if (dp.mesh == MeshID::FireHydrant && m_waterGeysers.size() < 24) {
            m_waterGeysers.push_back({dp.worldPos + Vec3{0.0f, 0.25f, 0.0f}, 14.0f});
        }

        // Sparks / wood splinters / electric arc burst on smash
        const bool electricProp = (dp.mesh == MeshID::TrafficLight || dp.mesh == MeshID::StreetLamp);
        for (int s = 0; s < 10; ++s) {
            spawnParticle(
                dp.worldPos + Vec3{0.0f, std::min(dp.height * 0.5f, 2.2f), 0.0f},
                {randRange(-6.0f, 6.0f), randRange(2.0f, 8.5f), randRange(-6.0f, 6.0f)},
                electricProp ? Vec4{2.5f, 6.5f, 11.5f, 1.0f} : Vec4{6.5f, 4.2f, 1.2f, 1.0f},
                randRange(0.12f, 0.28f),
                randRange(0.28f, 0.65f),
                1.0f
            );
        }
        if (m_audio) m_audio->playImpact(1.05f);

        if (awardScore) {
            m_hud.score += dp.pointValue;
            ++m_propsDestroyed;
            const char* pName = "PROP SMASHED";
            if (dp.mesh == MeshID::TrafficLight)      pName = "TRAFFIC LIGHT SMASHED";
            else if (dp.mesh == MeshID::StreetLamp)   pName = "STREET LAMP KNOCKED OVER";
            else if (dp.mesh == MeshID::FireHydrant)  pName = "FIRE HYDRANT BUSTED";
            else if (dp.mesh == MeshID::BusStop)      pName = "BUS STOP DEMOLISHED";
            else if (isHeavyProp(dp.mesh) && dp.mesh != MeshID::CrateProp) pName = "TREE KNOCKED DOWN";
            else if (dp.mesh == MeshID::ZooFence)     pName = "FENCE SMASHED";
            else if (dp.mesh == MeshID::Mailbox)      pName = "MAILBOX SMASHED";
            m_hud.statusBanner = std::string(pName) + "  +" + std::to_string(dp.pointValue) + " PTS";
            m_bannerTimer = 2.0f;
            addWantedHeat(0.14f, "DESTRUCTION OF CITY PROPERTY");
        }
    }
}

void GameWorld::damageEnvironmentAt(const Vec3& pos, float radius, float maxDamage, bool fromPlayer) {
    if (!m_city) return;

    // 1. Blast-knock all street props inside explosion radius!
    smashPropsAlongMotion(pos, Vec3{0.0f, 0.0f, 0.0f}, radius * 0.92f, true, fromPlayer);

    // 2. Damage & demolish buildings inside blast radius!
    auto& bldgs = m_city->destructibleBuildings();
    auto& statics = m_city->mutableStaticInstances();

    for (auto& db : bldgs) {
        if (db.state != 0) continue; // already collapsing or destroyed

        // Measure distance from blast to building's bounding volume (not just center!)
        float hw = db.scale.x * 0.52f;
        float hd = db.scale.z * 0.52f;
        float cx = clampf(pos.x, db.center.x - hw, db.center.x + hw);
        float cy = clampf(pos.y, db.center.y,      db.center.y + db.scale.y);
        float cz = clampf(pos.z, db.center.z - hd, db.center.z + hd);
        float distToBldg = distance(pos, Vec3{cx, cy, cz});
        if (distToBldg > radius) continue;

        float falloff = clampf(1.0f - distToBldg / std::max(radius, 1.0f), 0.25f, 1.0f);
        db.health -= maxDamage * falloff;
        db.damageFlash = 1.0f;

        // Spawn concrete chunks & dark soot smoke from impact wall!
        spawnBuildingRubble({cx, std::max(cy, db.center.y + 2.0f), cz}, {6.0f, 8.0f, 6.0f}, 5, false);

        // Trigger massive Police Station HQ Swarm if the player damages or bombs the Police Station!
        if (fromPlayer && m_city->policeStation().valid && db.mesh == MeshID::PoliceStation) {
            triggerPoliceStationSwarm("POLICE HQ ATTACKED!");
        }

        if (db.health <= 0.0f) {
            db.health = 0.0f;
            db.state = 1; // Trigger dramatic multi-stage seismic collapse!
            db.collapseProgress = 0.0f;
            db.collapseTiltYaw  = std::atan2(db.center.x - pos.x, db.center.z - pos.z);
            db.smokeTimer       = 0.0f;
            if (m_audio) m_audio->playBuildingCollapse(db.center, true);

            // Immediate blast chunks & base demolition ring
            spawnBuildingRubble(db.center, db.scale, 18, false);
            for (int r = 0; r < 14; ++r) {
                float a = (TWO_PI * float(r)) / 14.0f;
                Vec3 bp = db.center + Vec3{std::cos(a) * hw * 0.85f, 2.5f, std::sin(a) * hd * 0.85f};
                spawnParticle(bp, {std::cos(a) * 14.0f, randRange(4.0f, 12.0f), std::sin(a) * 14.0f},
                              {11.0f, 5.4f, 1.0f, 1.0f}, randRange(2.2f, 4.4f), randRange(0.55f, 1.15f), 1.0f);
            }

            if (fromPlayer) {
                m_hud.score += db.pointValue;
                ++m_buildingsDestroyed;
                const char* bLabel = "BUILDING DEMOLISHED!";
                if (db.mesh == MeshID::SkyscraperTower || db.mesh == MeshID::SkyscraperGlass) bLabel = "SKYSCRAPER DEMOLISHED!";
                else if (db.mesh == MeshID::BankBuilding) bLabel = "BANK DESTROYED!";
                else if (db.mesh == MeshID::JewelryStore) bLabel = "JEWELRY STORE DESTROYED!";
                else if (db.mesh == MeshID::WarehouseBuilding) bLabel = "WAREHOUSE DEMOLISHED!";
                m_hud.statusBanner = std::string(bLabel) + "  +" + std::to_string(db.pointValue) + " PTS";
                m_bannerTimer = 4.2f;
                m_hud.hitMarkerTimer = 0.35f;
                addWantedHeat(1.85f, "BUILDING DEMOLITION");
            }
        } else {
            // Soot-darken damaged building slightly so progressive damage is visibly obvious!
            float hpFrac = clampf(db.health / std::max(db.maxHealth, 1.0f), 0.0f, 1.0f);
            float soot = lerpf(0.45f, 1.0f, hpFrac);
            if (db.staticInstanceIdx < statics.size()) {
                statics[db.staticInstanceIdx].albedoTint = {
                    db.baseTint.x * soot, db.baseTint.y * soot, db.baseTint.z * soot, db.baseTint.w
                };
                m_city->markStaticInstanceDirty(db.staticInstanceIdx);
            }
            if (fromPlayer) {
                m_hud.hitMarkerTimer = 0.22f;
                int pct = static_cast<int>(std::round((1.0f - hpFrac) * 100.0f));
                m_hud.statusBanner = "BUILDING STRUCTURAL DAMAGE: " + std::to_string(pct) + "%";
                m_bannerTimer = 1.8f;
            }
        }
    }

    // 3. Damage nearby vehicles in the explosion radius too!
    if (fromPlayer && m_city->policeStation().valid && distance(pos, m_city->policeStation().center) < radius + 34.0f) {
        triggerPoliceStationSwarm("EXPLOSION AT POLICE HQ!");
    }
    // Explosions also knock loose & anger any nearby Bee Hives!
    for (auto& bh : m_beeHives) {
        if (bh.intact && distance(pos, bh.hiveCenter) < radius + 4.0f) {
            bh.angry = true;
            bh.swarmTimer = 20.0f;
            bh.shakeTimer = 2.5f;
            bh.swarmPos = bh.hiveCenter;
        }
    }
    for (auto& v : m_vehicles) {
        if (v.wrecked) continue;
        float d = distance(v.pos, pos);
        if (d < radius && d > 0.1f) {
            float falloff = clampf(1.0f - d / radius, 0.15f, 1.0f);
            float mult = v.isTank ? 0.25f : 1.0f;
            v.health -= maxDamage * falloff * mult;
            Vec3 away = normalize(Vec3{v.pos.x - pos.x, 0.0f, v.pos.z - pos.z});
            if (!v.isTank) {
                v.vel += away * (12.0f * falloff) + Vec3{0.0f, 4.5f * falloff, 0.0f};
            }
            if (v.health <= 0.0f) {
                v.wrecked = true;
                v.occupiedByAI = false;
                v.sirenOn = false;
                if (fromPlayer) {
                    m_hud.score += v.isPolice ? 200 : 100;
                }
            }
        }
    }
}

void GameWorld::updateDestructibles(float dt) {
    // 1. Animate collapsing buildings -> hide intact mesh + leave permanent smoking rubble mound!
    if (m_city) {
        auto& bldgs = m_city->destructibleBuildings();
        auto& statics = m_city->mutableStaticInstances();
        for (auto& db : bldgs) {
            if (db.state == 1) {
                db.collapseProgress = std::min(1.0f, db.collapseProgress + dt / 2.65f);
                const float p = db.collapseProgress;
                const float ease = p * p;

                // Violent seismic shake + gradual tilt + sinking cleanly into dust cloud
                float shakeX = std::sin(m_simTime * 48.0f + db.center.x) * (1.0f - p * 0.5f) * 0.65f;
                float shakeZ = std::cos(m_simTime * 53.0f + db.center.z) * (1.0f - p * 0.5f) * 0.65f;
                float sinkY  = ease * db.scale.y * 0.96f;
                float tilt   = ease * 0.22f;

                if (db.staticInstanceIdx < statics.size()) {
                    auto& inst = statics[db.staticInstanceIdx];
                    inst.prevModel = inst.model;
                    inst.model = Mat4::trs(
                        {db.center.x + shakeX, db.center.y - sinkY, db.center.z + shakeZ},
                        db.yaw, tilt * std::cos(db.collapseTiltYaw), tilt * std::sin(db.collapseTiltYaw),
                        {db.scale.x, db.scale.y * std::max(0.08f, 1.0f - ease * 0.35f), db.scale.z}
                    );
                    float soot = lerpf(0.45f, 0.18f, p);
                    inst.albedoTint = {db.baseTint.x * soot, db.baseTint.y * soot, db.baseTint.z * soot, db.baseTint.w};
                    m_city->markStaticInstanceDirty(db.staticInstanceIdx);
                }
                // Collapse & extinguish every attached lighted neon sign, rooftop beacon, lamp & interior fixture!
                const float attachSinkStep = (dt / 2.65f) * (2.0f * p) * db.scale.y * 0.96f;
                for (uint32_t aIdx : db.attachedInstanceIndices) {
                    if (aIdx >= statics.size()) continue;
                    auto& aInst = statics[aIdx];
                    aInst.prevModel = aInst.model;
                    aInst.model.m[13] -= attachSinkStep;
                    aInst.pbrParams.z = 0.0f; // Power cut — neon signs go dark immediately as building collapses!
                    m_city->markStaticInstanceDirty(aIdx);
                }

                // Billowing collapse dust plumes & secondary floor blowouts!
                db.smokeTimer -= dt;
                if (db.smokeTimer <= 0.0f) {
                    db.smokeTimer = 0.085f;
                    float hw = db.scale.x * 0.52f;
                    float hd = db.scale.z * 0.52f;
                    for (int k = 0; k < 5; ++k) {
                        Vec3 dp = db.center + Vec3{randRange(-hw, hw), randRange(1.0f, 6.0f), randRange(-hd, hd)};
                        spawnParticle(dp, {randRange(-6.0f, 6.0f), randRange(2.5f, 8.5f), randRange(-6.0f, 6.0f)},
                                      {0.34f, 0.32f, 0.30f, 0.85f}, randRange(2.6f, 5.4f), randRange(1.8f, 3.4f), 0.0f);
                    }
                    if (rand01() < 0.45f) {
                        Vec3 fp = db.center + Vec3{randRange(-hw * 0.7f, hw * 0.7f), randRange(2.0f, 8.0f), randRange(-hd * 0.7f, hd * 0.7f)};
                        spawnParticle(fp, {randRange(-4.0f, 4.0f), randRange(3.0f, 9.0f), randRange(-4.0f, 4.0f)},
                                      {10.5f, 4.8f, 0.9f, 1.0f}, randRange(1.8f, 3.4f), 0.48f, 1.0f);
                    }
                }

                if (db.collapseProgress >= 1.0f) {
                    db.state = 2; // Fully collapsed!
                    if (db.staticInstanceIdx < statics.size()) {
                        statics[db.staticInstanceIdx].model = Mat4::scale({0.0f, 0.0f, 0.0f});
                        statics[db.staticInstanceIdx].prevModel = statics[db.staticInstanceIdx].model;
                        m_city->markStaticInstanceDirty(db.staticInstanceIdx);
                    }
                    for (uint32_t aIdx : db.attachedInstanceIndices) {
                        if (aIdx >= statics.size()) continue;
                        statics[aIdx].model = Mat4::scale({0.0f, 0.0f, 0.0f});
                        statics[aIdx].prevModel = statics[aIdx].model;
                        statics[aIdx].pbrParams.z = 0.0f;
                        m_city->markStaticInstanceDirty(aIdx);
                    }
                    if (db.colliderIdx >= 0) {
                        const int32_t colCnt = std::max<int32_t>(1, db.colliderCount);
                        for (int32_t c = 0; c < colCnt; ++c) {
                            m_city->lowerColliderToRubble(db.colliderIdx + c, db.center.y + 1.5f);
                        }
                    }
                    // Spawn permanent smoking concrete rubble mound + scorch crater decal!
                    spawnBuildingRubble(db.center, db.scale, 14, true);
                    spawnDynamicDecal(
                        DecalType::ExplosionScorch,
                        db.center + Vec3{0.0f, 0.08f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                        db.scale.x * 1.15f, 2.5f, db.scale.z * 1.15f,
                        {0.06f, 0.06f, 0.065f, 0.92f}, 0.92f, 0.95f
                    );
                }
            } else if (db.state == 2) {
                // Gentle rising embers & residual smoke from demolished building ruins
                db.smokeTimer -= dt;
                if (db.smokeTimer <= 0.0f && distanceXZ(db.center, m_camera.position) < 220.0f) {
                    db.smokeTimer = randRange(0.28f, 0.55f);
                    Vec3 sp = db.center + Vec3{randRange(-db.scale.x * 0.35f, db.scale.x * 0.35f), 1.6f, randRange(-db.scale.z * 0.35f, db.scale.z * 0.35f)};
                    spawnParticle(sp, {randRange(-1.0f, 1.0f), randRange(1.8f, 3.8f), randRange(-1.0f, 1.0f)},
                                  {0.20f, 0.19f, 0.18f, 0.58f}, randRange(1.8f, 3.4f), randRange(2.0f, 3.5f), 0.0f);
                }
            }
        }
    }

    // 2. Step live 3D rigid-body tumbling props & flying demolition rubble chunks
    for (size_t i = 0; i < m_fallingProps.size(); ) {
        FallingProp& fp = m_fallingProps[i];
        fp.prevPos   = fp.pos;
        fp.prevYaw   = fp.yaw;
        fp.prevPitch = fp.pitch;
        fp.prevRoll  = fp.roll;

        if (!fp.isPermanentRubble) {
            fp.life -= dt;
            if (fp.life <= 0.0f) {
                m_fallingProps[i] = m_fallingProps.back();
                m_fallingProps.pop_back();
                continue;
            }
        }

        if (!fp.resting) {
            fp.vel.y -= kGravity * dt;
            fp.pos   += fp.vel * dt;
            fp.yaw   = wrapAngle(fp.yaw   + fp.angVelYaw * dt);
            fp.pitch += fp.angVelPitch * dt;
            fp.roll  += fp.angVelRoll * dt;

            float groundY = CityWorld::GROUND_LEVEL;
            if (m_city) {
                if (!m_city->sampleSupportSurface(fp.pos.x, fp.pos.z, fp.pos.y + 1.0f, groundY)) {
                    groundY = m_city->getGroundHeight(fp.pos.x, fp.pos.z);
                }
            }
            const float floorOffset = (fp.mesh == MeshID::RubbleChunk) ? (fp.scale.y * 0.35f) : 0.28f;
            if (fp.pos.y <= groundY + floorOffset) {
                fp.pos.y = groundY + floorOffset;
                if (fp.vel.y < -2.4f) {
                    fp.vel.y = -fp.vel.y * 0.34f;
                    fp.vel.x *= 0.58f;
                    fp.vel.z *= 0.58f;
                    fp.angVelYaw   *= 0.55f;
                    fp.angVelPitch *= 0.55f;
                    fp.angVelRoll  *= 0.55f;
                } else {
                    fp.vel *= std::max(0.0f, 1.0f - 6.0f * dt);
                    fp.angVelYaw   *= std::max(0.0f, 1.0f - 6.0f * dt);
                    fp.angVelPitch *= std::max(0.0f, 1.0f - 6.0f * dt);
                    fp.angVelRoll  *= std::max(0.0f, 1.0f - 6.0f * dt);
                    if (fp.vel.lengthSq() < 0.08f) {
                        fp.vel = {0.0f, 0.0f, 0.0f};
                        fp.resting = true;
                    }
                }
            }
        }
        ++i;
    }

    // 3. Pressurized white water geysers shooting out of smashed fire hydrants!
    for (size_t i = 0; i < m_waterGeysers.size(); ) {
        auto& wg = m_waterGeysers[i];
        wg.timer -= dt;
        if (wg.timer <= 0.0f) {
            m_waterGeysers[i] = m_waterGeysers.back();
            m_waterGeysers.pop_back();
            continue;
        }
        if (distanceXZ(wg.pos, m_camera.position) < 160.0f) {
            for (int k = 0; k < 2; ++k) {
                spawnParticle(
                    wg.pos,
                    {randRange(-1.1f, 1.1f), randRange(10.5f, 15.0f), randRange(-1.1f, 1.1f)},
                    {0.88f, 0.95f, 1.0f, 0.72f},
                    randRange(0.24f, 0.52f),
                    randRange(0.55f, 0.95f),
                    0.0f
                );
            }
        }
        ++i;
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

    const float targetSteer = clampf(steer, -1.0f, 1.0f) * 0.65f;
    b.steerAngle = lerpf(b.steerAngle, targetSteer, clampf(dt * 6.5f, 0.0f, 1.0f));

    const float rudderAuth = clampf(0.35f + std::abs(fwdSpeed) / 10.0f, 0.35f, 1.25f);
    const float dirSign = (fwdSpeed >= -0.4f) ? 1.0f : -1.0f;
    const float yawRate = -b.steerAngle * 2.15f * rudderAuth * dirSign;
    b.yaw = wrapAngle(b.yaw + yawRate * dt);

    fwd = forwardFromYaw(b.yaw);
    left = leftFromYaw(b.yaw);
    right = -left;

    float accel = 0.0f;
    if (throttle > 0.05f) {
        float ratio = clampf(fwdSpeed / maxFwdSpeed, 0.0f, 1.0f);
        accel = thrustAccel * throttle * (1.0f - 0.62f * ratio * ratio);
    } else if (throttle < -0.05f) {
        accel = (fwdSpeed > 1.5f) ? (-18.0f * std::abs(throttle)) : (-9.5f * std::abs(throttle));
    } else {
        accel = -fwdSpeed * 0.85f;
        if (std::abs(fwdSpeed) < 0.15f) fwdSpeed = 0.0f;
    }

    fwdSpeed = clampf(fwdSpeed + accel * dt, -maxRevSpeed, maxFwdSpeed);
    latSpeed *= std::exp(-3.4f * dt);

    b.vel = fwd * fwdSpeed + right * latSpeed;
    b.speed = fwdSpeed;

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

    // Multi-Point Gerstner Wave Buoyancy (Bow, Stern, Port, Starboard)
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

    const float wavePitch = -std::atan2(hBow - hStern, 5.8f);
    const float planingPitch = -0.095f * speedNorm - clampf(throttle, 0.0f, 1.0f) * 0.035f;
    const float waveRoll = std::atan2(hPort - hStbd, 2.5f);
    const float carveRoll = -yawRate * speedNorm * 0.22f;

    b.pitch = lerpf(b.pitch, clampf(wavePitch + planingPitch, -0.35f, 0.35f), clampf(dt * 7.5f, 0.0f, 1.0f));
    b.roll  = lerpf(b.roll,  clampf(waveRoll + carveRoll, -0.40f, 0.40f), clampf(dt * 7.5f, 0.0f, 1.0f));

    // Continuous White Bow Spray & Stern Wake Foam Particles
    if (std::abs(fwdSpeed) > 3.2f && distanceXZ(b.pos, m_playerPos) < 220.0f) {
        const float rate = b.playerControlled ? (24.0f + 38.0f * speedNorm) : (8.0f + 12.0f * speedNorm);
        g_aux.boatSprayAccum += dt * rate;
        while (g_aux.boatSprayAccum >= 1.0f) {
            g_aux.boatSprayAccum -= 1.0f;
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
            if (v.wrecked) {
                // Wrecked airborne player/civilian aircraft still fall to ground instead of freezing in mid-air
                if ((v.isJet || v.isHeli) && !v.isPolice) {
                    float gH = sampleOceanWaveHeight(v.pos.x, v.pos.z, m_simTime);
                    if (m_city) {
                        float sY = 0.0f;
                        if (m_city->sampleSupportSurface(v.pos.x, v.pos.z, v.pos.y + 1.5f, sY)) {
                            gH = sY;
                        }
                    }
                    if (v.pos.y > gH + 0.35f) {
                        v.vel.y -= kGravity * dt;
                        v.vel.x *= std::exp(-0.4f * dt);
                        v.vel.z *= std::exp(-0.4f * dt);
                        v.pos += v.vel * dt;
                        v.pitch = clampf(v.pitch + dt * 0.5f, -1.2f, 1.1f);
                        v.roll = clampf(v.roll + dt * 0.65f, -1.2f, 1.2f);
                        if (v.pos.y <= gH + 0.35f) {
                            v.pos.y = gH + 0.35f;
                            v.vel = {0.0f, 0.0f, 0.0f};
                            v.speed = 0.0f;
                        }
                    }
                }
                if (distanceSqXZ(v.pos, m_playerPos) < 120.0f * 120.0f && rand01() < dt * 4.5f) {
                    spawnParticle(
                        v.pos + Vec3{randRange(-0.6f, 0.6f), 0.9f, randRange(-0.6f, 0.6f)},
                        {randRange(-0.4f, 0.4f), randRange(1.4f, 2.6f), randRange(-0.4f, 0.4f)},
                        {0.14f, 0.14f, 0.16f, 0.55f},
                        randRange(0.55f, 1.15f),
                        1.3f,
                        0.0f
                    );
                }
            }
            continue;
        }

        if (!v.occupiedByAI) {
            if (v.isBoat) {
                updateBoatPhysics(v, dt, 0.0f, 0.0f);
            } else {
                if (v.isHeli) {
                    v.rotorSpin = std::fmod(v.rotorSpin + dt * 4.5f, TWO_PI * 100.0f);
                } else if (v.isDragon) {
                    v.prevWingFlapPhase = v.wingFlapPhase;
                    v.wingFlapPhase = std::fmod(v.wingFlapPhase + dt * 1.45f, TWO_PI * 100.0f);
                    if (v.fireBreathTimer > 0.0f) v.fireBreathTimer = std::max(0.0f, v.fireBreathTimer - dt);
                    // Occasional glowing ember breath puff while resting inside its Forest Cave!
                    if (distanceSqXZ(v.pos, m_camera.position) < 95.0f * 95.0f && rand01() < dt * 2.2f) {
                        const Mat4 dRot = Mat4::rotateY(v.yaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                        Vec3 jawP = v.pos + dRot.transformPoint({0.0f, 3.08f, 5.65f});
                        spawnParticle(jawP, forwardFromYaw(v.yaw) * randRange(1.2f, 3.2f) + Vec3{randRange(-0.4f, 0.4f), randRange(0.4f, 1.4f), randRange(-0.4f, 0.4f)},
                                      {11.0f, 4.6f, 0.9f, 0.95f}, randRange(0.22f, 0.44f), 0.55f, 1.0f);
                    }
                }
                float surfY = sampleOceanWaveHeight(v.pos.x, v.pos.z, m_simTime);
                bool overWater = true;
                if (m_city) {
                    float gH = 0.0f;
                    if (m_city->sampleSupportSurface(v.pos.x, v.pos.z, v.pos.y + 1.5f, gH)) {
                        surfY = gH + (v.isHeli ? 0.12f : 0.0f);
                        overWater = false;
                    }
                } else {
                    surfY = CityWorld::GROUND_LEVEL;
                    overWater = false;
                }

                if (v.pos.y > surfY + 0.35f) {
                    // Abandoned airborne jet, helicopter, or airborne car: coast & fall under gravity!
                    const float airDrag = std::exp(-0.35f * dt);
                    v.vel.x *= airDrag;
                    v.vel.z *= airDrag;
                    v.vel.y -= kGravity * dt;
                    v.pos += v.vel * dt;
                    v.pos.x = clampf(v.pos.x, -kWorldOuterLimit, kWorldOuterLimit);
                    v.pos.z = clampf(v.pos.z, -kWorldOuterLimit, kWorldOuterLimit);

                    v.pitch = clampf(v.pitch + dt * (v.isJet ? 0.45f : (v.isHeli ? 0.35f : 0.25f)), -1.1f, 0.95f);
                    v.roll  = clampf(v.roll + dt * ((v.id & 1u) ? 0.40f : -0.40f), -1.1f, 1.1f);
                    v.speed = std::hypot(v.vel.x, v.vel.z);

                    float impactSurfY = sampleOceanWaveHeight(v.pos.x, v.pos.z, m_simTime);
                    bool impactWater = true;
                    if (m_city) {
                        float gH = 0.0f;
                        if (m_city->sampleSupportSurface(v.pos.x, v.pos.z, v.pos.y + 1.5f, gH)) {
                            impactSurfY = gH + (v.isHeli ? 0.12f : 0.0f);
                            impactWater = false;
                        }
                    } else {
                        impactSurfY = CityWorld::GROUND_LEVEL;
                        impactWater = false;
                    }

                    if (v.pos.y <= impactSurfY) {
                        const float impactVy = std::abs(v.vel.y);
                        const float impactSpd = v.speed;
                        v.pos.y = impactSurfY;
                        if ((v.isJet || v.isHeli) && (impactVy > 8.0f || impactSpd > 18.0f)) {
                            v.wrecked = true;
                            v.sirenOn = false;
                            v.vel = {0.0f, 0.0f, 0.0f};
                            v.speed = 0.0f;
                            spawnExplosion(v.pos + Vec3{0.0f, 1.0f, 0.0f}, 1.45f, true);
                        } else if (impactWater) {
                            v.vel *= 0.35f;
                            v.pos.y = lerpf(v.pos.y, -1.2f, clampf(dt * 2.0f, 0.0f, 1.0f));
                            v.speed = 0.0f;
                        } else {
                            v.vel.y = 0.0f;
                            v.vel.x *= 0.45f;
                            v.vel.z *= 0.45f;
                            v.pitch = 0.0f;
                            v.roll = 0.0f;
                            v.speed = dot(v.vel, forwardFromYaw(v.yaw));
                        }
                    }
                } else {
                    // Grounded coasting with rolling drag
                    const float drag = std::exp(-3.2f * dt);
                    v.vel.x *= drag;
                    v.vel.z *= drag;
                    v.vel.y = 0.0f;
                    if (v.vel.x * v.vel.x + v.vel.z * v.vel.z > 0.01f) {
                        v.pos.x = clampf(v.pos.x + v.vel.x * dt, -kWorldOuterLimit, kWorldOuterLimit);
                        v.pos.z = clampf(v.pos.z + v.vel.z * dt, -kWorldOuterLimit, kWorldOuterLimit);
                        if (m_city) {
                            Vec2 pxz{v.pos.x, v.pos.z};
                            const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
                            if (m_city->resolveCircleCollision(pxz, prof.collisionRadius, v.pos.y, prof.bodyHeight)) {
                                v.pos.x = pxz.x;
                                v.pos.z = pxz.y;
                                v.vel *= 0.4f;
                            }
                            float gH = 0.0f;
                            if (m_city->sampleSupportSurface(v.pos.x, v.pos.z, v.pos.y + 1.0f, gH)) {
                                v.pos.y = gH + (v.isHeli ? 0.12f : 0.0f);
                            }
                        }
                    } else if (overWater) {
                        v.vel = {0.0f, 0.0f, 0.0f};
                        v.pos.y = lerpf(v.pos.y, -1.2f, clampf(dt * 1.5f, 0.0f, 1.0f));
                    } else {
                        v.vel = {0.0f, 0.0f, 0.0f};
                    }
                    v.speed = dot(v.vel, forwardFromYaw(v.yaw));
                }
            }
            continue;
        }

        if (v.isDragon) {
            // Unmounted idle dragon gently breathes & folds wings cleanly on Land (or floats in Sea!)
            v.prevPos = v.pos;
            v.prevYaw = v.yaw;
            v.prevWingFlapPhase = v.wingFlapPhase;
            v.prevDragonModeBlend = v.dragonModeBlend;
            v.prevDragonAnimAmp = v.dragonAnimAmp;
            const bool overW = m_city && m_city->isWater(v.pos.x, v.pos.z) && m_city->getWaterDepth(v.pos.x, v.pos.z) > 0.65f;
            v.dragonMoveMode = overW ? 1u : 0u;
            v.dragonModeBlend = lerpf(v.dragonModeBlend, float(v.dragonMoveMode), clampf(dt * 3.5f, 0.0f, 1.0f));
            v.dragonAnimAmp = lerpf(v.dragonAnimAmp, overW ? 0.42f : 0.08f, clampf(dt * 3.5f, 0.0f, 1.0f));
            v.wingFlapPhase = std::fmod(v.wingFlapPhase + dt * (overW ? 2.1f : 1.15f), TWO_PI * 100.0f);
            v.pitch = lerpf(v.pitch, 0.0f, clampf(dt * 4.0f, 0.0f, 1.0f));
            v.roll = lerpf(v.roll, 0.0f, clampf(dt * 4.0f, 0.0f, 1.0f));
            if (overW) {
                v.pos.y = lerpf(v.pos.y, sampleOceanWaveHeight(v.pos.x, v.pos.z, m_simTime) - 0.58f, clampf(dt * 5.0f, 0.0f, 1.0f));
            }
            continue;
        }
        if (v.isHeli || v.isJet || v.isTank) {
            continue;
        }

        if (v.isPolice && (m_wantedLevel >= 3 || m_policeStationAlerted || isCityAttackActive())) {
            continue;
        }

        if (v.isAmbulance && v.emsState != 0) {
            continue;
        }

        // AI Cruising Boats
        if (v.isBoat) {
            Vec3 fwd = forwardFromYaw(v.yaw);
            Vec3 ahead = v.pos + fwd * 28.0f;
            float steer = 0.0f;
            bool needTurn = false;
            if (m_city && (!m_city->isWater(ahead.x, ahead.z) || m_city->getWaterDepth(ahead.x, ahead.z) < 2.2f)) {
                needTurn = true;
            }
            if (std::abs(ahead.x) > kWorldOuterLimit - 60.0f || std::abs(ahead.z) > kWorldOuterLimit - 60.0f) {
                needTurn = true;
            }
            if (needTurn) {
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

        // AI Road Traffic Cars & Trucks
        if (nodes.empty()) continue;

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
        const float laneOff = tgtNode.isGridNode ? 3.6f : (tgtNode.roadHalfWidth * 0.45f);
        Vec2 targetXZ = tgtNode.pos + rightLane * laneOff;

        Vec2 toTarget = targetXZ - Vec2{v.pos.x, v.pos.z};
        float distToTarget = toTarget.length();

        // Advance smoothly to next intersection or winding curve waypoint
        const float advanceDist = tgtNode.isGridNode ? 6.8f : 9.5f;
        if (distToTarget < advanceDist) {
            int prev = v.currentNode;
            v.currentNode = v.targetNode;
            const RoadNode& here = nodes[static_cast<size_t>(v.currentNode)];
            int candidates[4];
            int straightCandidate = -1;
            float bestDot = here.isGridNode ? 0.70f : 0.45f;
            int candCount = 0;
            for (int d = 0; d < 4; ++d) {
                int nb = here.neighbors[d];
                if (nb < 0 || nb >= static_cast<int>(nodes.size())) continue;
                if (nb == prev) continue;
                candidates[candCount++] = nb;
                Vec2 nd = nodes[static_cast<size_t>(nb)].pos - here.pos;
                float nlen = nd.length();
                if (nlen > 1e-3f) {
                    float dp = dot(nd / nlen, edgeDir);
                    if (dp > bestDot) {
                        bestDot = dp;
                        straightCandidate = nb;
                    }
                }
            }
            if (candCount > 0) {
                float straightBias = here.isGridNode ? 0.62f : 0.85f;
                if (straightCandidate >= 0 && rand01() < straightBias) {
                    v.targetNode = straightCandidate;
                } else {
                    v.targetNode = candidates[randInt(0, candCount - 1)];
                }
            } else if (prev >= 0) {
                v.targetNode = prev;
            }
        }

        float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.y);
        float yawErr = wrapAngle(desiredYaw - v.yaw);
        float steer = clampf(-yawErr * 1.75f, -1.0f, 1.0f);

        const bool panicked = (g_aux.threatTimer > 0.0f && distanceXZ(v.pos, g_aux.lastThreatPos) < 48.0f);
        float desiredSpeed = panicked ? (v.aiDesiredSpeed * 1.45f) : v.aiDesiredSpeed;

        // Live 3-phase traffic light obedience: stop cleanly on BOTH Red AND Yellow!
        // Phase: 0 = X Green / Z Red, 1 = X Yellow / Z Red, 2 = X Red / Z Green, 3 = X Red / Z Yellow
        bool mustStop = false;
        const float stopNear = v.isTruck ? 9.5f : 8.5f;
        const float stopFar  = v.isTruck ? 21.0f : 19.0f;
        if (!panicked && m_city && tgtNode.hasTrafficLight && distToTarget > stopNear && distToTarget < stopFar) {
            const bool movingAlongX = std::abs(edgeDir.x) > std::abs(edgeDir.y);
            const int phase = m_city->getTrafficPhase(v.targetNode, m_simTime);
            if ((movingAlongX && phase != 0) || (!movingAlongX && phase != 2)) {
                mustStop = true;
            }
        }

        // Forward obstacle sensing via 64x64 flat spatial hash (other vehicles & on-foot player)
        Vec3 fwd = forwardFromYaw(v.yaw);
        Vec3 right = rightFromYaw(v.yaw);
        float closestObstacle = 999.0f;
        const float safeFollow = v.isTruck ? 11.2f : 8.6f;
        const float slowFollow = v.isTruck ? 22.0f : 18.5f;

        {
            const float probeLen = slowFollow + 2.0f;
            const float endX = v.pos.x + fwd.x * probeLen;
            const float endZ = v.pos.z + fwd.z * probeLen;
            const float minX = std::min(v.pos.x, endX) - 5.0f;
            const float maxX = std::max(v.pos.x, endX) + 5.0f;
            const float minZ = std::min(v.pos.z, endZ) - 5.0f;
            const float maxZ = std::max(v.pos.z, endZ) + 5.0f;
            m_vehGrid.query(minX, minZ, maxX, maxZ, [&](int32_t otherIdx) {
                if (otherIdx < 0 || static_cast<size_t>(otherIdx) >= m_vehicles.size()) return;
                const Vehicle& other = m_vehicles[static_cast<size_t>(otherIdx)];
                if (&other == &v || other.isBoat) return;
                Vec3 rel = other.pos - v.pos;
                float fDist = dot(rel, fwd);
                if (fDist > 1.5f && fDist < probeLen) {
                    float rDist = std::abs(dot(rel, right));
                    float laneHalf = (v.isTruck || other.isTruck) ? 2.95f : 2.60f;
                    if (rDist < laneHalf && fDist < closestObstacle) {
                        closestObstacle = fDist;
                    }
                }
            });
        }

        if (m_activeVehicleIdx < 0 && !panicked) {
            Vec3 relP = m_playerPos - v.pos;
            float fDist = dot(relP, fwd);
            if (fDist > 1.0f && fDist < 14.0f && std::abs(dot(relP, right)) < 2.2f) {
                closestObstacle = std::min(closestObstacle, fDist);
            }
        }

        if (closestObstacle < safeFollow) {
            mustStop = true;
        } else if (closestObstacle < slowFollow) {
            desiredSpeed *= clampf((closestObstacle - safeFollow) / std::max(1.0f, slowFollow - safeFollow), 0.1f, 1.0f);
        }

        if (std::abs(yawErr) > 0.45f) {
            desiredSpeed = std::min(desiredSpeed, v.isTruck ? 7.5f : 9.5f);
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
// GameWorld::updateAmbulanceSystem (Live EMS Dispatch, Rescue & Hospital ER!)
// ============================================================================
void GameWorld::updateAmbulanceSystem(float dt) {
    const bool hasHosp = (m_city && m_city->hospital().valid);
    const Vec3 erBayPos = hasHosp ? m_city->hospital().ambulanceBayPos : Vec3{36.0f, CityWorld::GROUND_LEVEL, -158.0f};
    const Vec3 erDoorPos = hasHosp ? m_city->hospital().doorPos : Vec3{36.0f, CityWorld::GROUND_LEVEL, -162.0f};

    auto releasePatient = [&](Vehicle& amb) {
        if (amb.emsTargetPedIdx >= 0 && static_cast<size_t>(amb.emsTargetPedIdx) < m_peds.size()) {
            Pedestrian& pat = m_peds[static_cast<size_t>(amb.emsTargetPedIdx)];
            pat.emsClaimed = false;
            if (pat.inAmbulance) {
                pat.inAmbulance = false;
                Vec3 drop = amb.pos + rightFromYaw(amb.yaw) * 2.8f;
                if (m_city) drop.y = std::max(0.10f, m_city->getGroundHeight(drop.x, drop.z));
                pat.pos = drop;
                pat.prevPos = drop;
            }
        }
        amb.emsTargetPedIdx = -1;
        amb.emsState = 0;
        amb.emsTimer = 0.0f;
        amb.sirenOn = false;
    };

    auto driveTowardGoal = [&](Vehicle& amb, const Vec3& goalPos, float stopDist) {
        Vec3 toGoal = goalPos - amb.pos;
        float distXZ = std::hypot(toGoal.x, toGoal.z);
        float desiredYaw = yawFromDirXZ(toGoal.x, toGoal.z);
        float yawErr = wrapAngle(desiredYaw - amb.yaw);
        float steer = clampf(-yawErr * 2.15f, -1.0f, 1.0f);

        Vec3 fwd = forwardFromYaw(amb.yaw);
        Vec3 right = rightFromYaw(amb.yaw);
        bool blockedAhead = false;

        if (m_city) {
            // Road-aware gentle guidance when far from destination
            if (distXZ > 36.0f && !m_city->roadNodes().empty()) {
                const auto& rNodes = m_city->roadNodes();
                Vec2 goalDir = (distXZ > 1e-3f) ? Vec2{toGoal.x / distXZ, toGoal.z / distXZ} : Vec2{fwd.x, fwd.z};
                float bestScore = -1e9f;
                Vec2 bestWp{};
                bool foundWp = false;
                for (const auto& rn : rNodes) {
                    Vec2 dA = rn.pos - Vec2{amb.pos.x, amb.pos.z};
                    float dSq = dA.lengthSq();
                    if (dSq < 18.0f * 18.0f || dSq > 92.0f * 92.0f) continue;
                    float d = std::sqrt(dSq);
                    float align = dot(dA / d, goalDir);
                    if (align > 0.62f) {
                        float score = align * 40.0f - std::abs(d - 42.0f) * 0.35f;
                        if (score > bestScore) {
                            bestScore = score;
                            bestWp = rn.pos;
                            foundWp = true;
                        }
                    }
                }
                if (foundWp) {
                    Vec2 toWp = bestWp - Vec2{amb.pos.x, amb.pos.z};
                    float wpYaw = yawFromDirXZ(toWp.x, toWp.y);
                    float wpErr = wrapAngle(wpYaw - amb.yaw);
                    steer = lerpf(steer, clampf(-wpErr * 1.95f, -1.0f, 1.0f), 0.45f);
                }
            }

            // Building & water avoidance raycasts
            float hitC = 0.0f, hitL = 0.0f, hitR = 0.0f;
            Vec3 n{};
            Vec3 rayOrig = amb.pos + Vec3{0.0f, 1.15f, 0.0f};
            bool bC = m_city->raycastBuildings(rayOrig, fwd, 18.0f, hitC, n);
            Vec3 dirL = normalize(fwd - right * 0.55f);
            Vec3 dirR = normalize(fwd + right * 0.55f);
            bool bL = m_city->raycastBuildings(rayOrig, dirL, 16.0f, hitL, n);
            bool bR = m_city->raycastBuildings(rayOrig, dirR, 16.0f, hitR, n);

            Vec3 waterProbe = amb.pos + fwd * 14.0f;
            float probeSurfY = 0.0f;
            bool probeHasRoad = m_city->sampleSupportSurface(waterProbe.x, waterProbe.z, amb.pos.y + 1.2f, probeSurfY);
            bool waterAhead = !probeHasRoad && m_city->isWater(waterProbe.x, waterProbe.z) && m_city->getWaterDepth(waterProbe.x, waterProbe.z) > 0.8f;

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

        if (amb.aiWaitTimer > 0.0f) {
            amb.aiWaitTimer -= dt;
            updateVehiclePhysics(amb, dt, -0.82f, -steer, false, false);
        } else {
            if (blockedAhead && std::abs(amb.speed) < 1.4f && distXZ > stopDist + 2.0f) {
                amb.aiWaitTimer = 0.85f;
            }
            float throttle = 0.96f;
            if (distXZ < stopDist + 10.0f) {
                throttle = clampf((distXZ - stopDist) / 10.0f, 0.18f, 0.72f);
            }
            if (std::abs(yawErr) > 1.15f && amb.speed > 13.0f) {
                throttle = 0.12f;
            }
            const bool urgentBoost = (distXZ > 36.0f && std::abs(yawErr) < 0.35f && !blockedAhead);
            updateVehiclePhysics(amb, dt, throttle, steer, false, urgentBoost);
        }
    };

    for (auto& amb : m_vehicles) {
        if (!amb.isAmbulance) continue;

        if (amb.wrecked || amb.playerControlled) {
            if (amb.emsState != 0 || amb.emsTargetPedIdx >= 0) {
                releasePatient(amb);
            }
            if (amb.playerControlled && amb.sirenOn && !amb.wrecked) {
                amb.sirenPhase += dt * 11.0f;
            }
            continue;
        }

        // ---- State 0: Idle / Patrol -> Scan & Dispatch to Closest Injured Civilian ----
        if (amb.emsState == 0) {
            int32_t bestPedIdx = -1;
            float bestDistSq = 480.0f * 480.0f;
            for (size_t pi = 0; pi < m_peds.size(); ++pi) {
                const Pedestrian& p = m_peds[pi];
                if (p.isCop || p.isGuard || p.inAmbulance || p.emsClaimed) continue;
                if (!p.ragdolled && p.alive && p.health >= 55.0f) continue;
                if (m_city && m_city->getGroundHeight(p.pos.x, p.pos.z) <= -0.4f) continue;
                float dSq = distanceSqXZ(amb.pos, p.pos);
                if (dSq < bestDistSq) {
                    bestDistSq = dSq;
                    bestPedIdx = static_cast<int32_t>(pi);
                }
            }
            if (bestPedIdx >= 0) {
                m_peds[static_cast<size_t>(bestPedIdx)].emsClaimed = true;
                amb.emsState = 1;
                amb.emsTargetPedIdx = bestPedIdx;
                amb.emsTimer = 0.0f;
                amb.occupiedByAI = true;
                amb.sirenOn = true;
                amb.aiWaitTimer = 0.0f;
            }
            continue;
        }

        // Validate patient reference across active EMS states 1..4
        if (amb.emsTargetPedIdx < 0 || static_cast<size_t>(amb.emsTargetPedIdx) >= m_peds.size()) {
            releasePatient(amb);
            continue;
        }
        Pedestrian& patient = m_peds[static_cast<size_t>(amb.emsTargetPedIdx)];
        amb.sirenOn = true;
        amb.sirenPhase += dt * 11.0f;

        // ---- State 1: En Route to Patient ----
        if (amb.emsState == 1) {
            const bool patientStillNeedsHelp =
                !patient.inAmbulance &&
                (patient.ragdolled || !patient.alive || patient.health < 75.0f) &&
                (!m_city || m_city->getGroundHeight(patient.pos.x, patient.pos.z) > -0.4f);

            if (!patientStillNeedsHelp) {
                releasePatient(amb);
                if (amb.currentNode < 0) amb.occupiedByAI = false;
                continue;
            }

            // Track stuck timer: recover cleanly if stuck > 14s
            if (std::abs(amb.speed) < 2.4f) {
                amb.emsTimer += dt;
            } else {
                amb.emsTimer = std::max(0.0f, amb.emsTimer - dt * 0.45f);
            }
            if (amb.emsTimer > 14.0f) {
                releasePatient(amb);
                if (amb.currentNode < 0) {
                    amb.occupiedByAI = false;
                } else {
                    amb.targetNode = -1;
                }
                continue;
            }

            const float distToPatient = distanceXZ(amb.pos, patient.pos);
            if (distToPatient <= 10.5f) {
                updateVehiclePhysics(amb, dt, (amb.speed > 0.5f) ? -1.0f : 0.0f, 0.0f, true, false);
                amb.emsState = 2;
                amb.emsTimer = 2.4f;
            } else {
                driveTowardGoal(amb, patient.pos, 10.5f);
            }
            continue;
        }

        // ---- State 2: Loading Patient (2.4s stationary w/ healing cyan/white sparks) ----
        if (amb.emsState == 2) {
            updateVehiclePhysics(amb, dt, 0.0f, 0.0f, true, false);
            if (rand01() < dt * 16.0f && distanceSqXZ(patient.pos, m_camera.position) < 160.0f * 160.0f) {
                spawnParticle(
                    patient.pos + Vec3{randRange(-0.55f, 0.55f), randRange(0.25f, 1.35f), randRange(-0.55f, 0.55f)},
                    {randRange(-0.45f, 0.45f), randRange(0.95f, 2.25f), randRange(-0.45f, 0.45f)},
                    (rand01() < 0.55f) ? Vec4{1.6f, 7.2f, 8.8f, 0.95f} : Vec4{8.8f, 9.4f, 10.0f, 0.95f},
                    randRange(0.12f, 0.24f),
                    randRange(0.35f, 0.65f),
                    1.0f
                );
            }

            amb.emsTimer -= dt;
            if (amb.emsTimer <= 0.0f) {
                patient.inAmbulance = true;
                patient.ragdolled = false;
                patient.alive = true;
                patient.health = 65.0f;
                patient.vel = {0.0f, 0.0f, 0.0f};
                patient.pos = amb.pos;
                patient.prevPos = amb.pos;

                if (distanceXZ(amb.pos, m_playerPos) < 95.0f) {
                    showNotificationBanner("AMBULANCE PICKED UP INJURED CITIZEN - HEADING TO HOSPITAL", 3.6f);
                }
                amb.emsState = 3;
                amb.emsTimer = 0.0f;
            }
            continue;
        }

        // ---- State 3: Transporting Patient to Hospital ER Bay ----
        if (amb.emsState == 3) {
            patient.pos = amb.pos;
            patient.prevPos = amb.prevPos;
            amb.emsTimer += dt;

            const float distBay = distanceXZ(amb.pos, erBayPos);
            if (distBay <= 13.5f || amb.emsTimer > 42.0f) {
                updateVehiclePhysics(amb, dt, (amb.speed > 0.5f) ? -1.0f : 0.0f, 0.0f, true, false);
                amb.emsState = 4;
                amb.emsTimer = 1.8f;
            } else {
                driveTowardGoal(amb, erBayPos, 13.5f);
            }
            continue;
        }

        // ---- State 4: Hospital Drop-Off & Full Recovery ----
        if (amb.emsState == 4) {
            updateVehiclePhysics(amb, dt, 0.0f, 0.0f, true, false);
            patient.pos = amb.pos;
            patient.prevPos = amb.prevPos;

            amb.emsTimer -= dt;
            if (amb.emsTimer <= 0.0f) {
                Vec3 dropPos = erDoorPos + Vec3{randRange(-1.8f, 1.8f), 0.0f, randRange(0.4f, 2.2f)};
                if (m_city) {
                    Vec2 dxz{dropPos.x, dropPos.z};
                    m_city->resolveCircleCollision(dxz, 0.55f, erDoorPos.y, 1.8f);
                    dropPos.x = dxz.x;
                    dropPos.z = dxz.y;
                    dropPos.y = std::max(0.10f, m_city->getGroundHeight(dropPos.x, dropPos.z));
                }
                patient.pos = dropPos;
                patient.prevPos = dropPos;
                patient.vel = {0.0f, 0.0f, 0.0f};
                patient.inAmbulance = false;
                patient.emsClaimed = false;
                patient.alive = true;
                patient.ragdolled = false;
                patient.panicked = false;
                patient.health = 100.0f;
                patient.ragBlend = 0.0f;
                patient.prevRagBlend = 0.0f;
                patient.ragPitch = 0.0f;
                patient.prevRagPitch = 0.0f;
                patient.ragRoll = 0.0f;
                patient.prevRagRoll = 0.0f;
                patient.ragVelYaw = 0.0f;
                patient.ragVelPitch = 0.0f;
                patient.ragVelRoll = 0.0f;
                patient.stateTimer = 2.0f;
                patient.patrolTarget = {dropPos.x + randRange(-8.0f, 8.0f), dropPos.z + randRange(4.0f, 14.0f)};

                // Subtle recovery sparkles as citizen walks out healed!
                for (int s = 0; s < 10; ++s) {
                    spawnParticle(
                        dropPos + Vec3{randRange(-0.5f, 0.5f), randRange(0.5f, 1.6f), randRange(-0.5f, 0.5f)},
                        {randRange(-1.2f, 1.2f), randRange(1.2f, 2.8f), randRange(-1.2f, 1.2f)},
                        {1.8f, 8.2f, 7.2f, 0.95f},
                        randRange(0.12f, 0.24f),
                        0.55f,
                        1.0f
                    );
                }

                if (distanceXZ(amb.pos, m_playerPos) < 95.0f) {
                    showNotificationBanner("PATIENT DELIVERED TO HOSPITAL ER", 3.4f);
                }

                amb.sirenOn = false;
                amb.emsTargetPedIdx = -1;
                amb.emsState = 0;
                amb.emsTimer = 0.0f;
                if (amb.currentNode < 0) {
                    // Stand-by Hospital ER ambulance parks cleanly ready for next dispatch
                    amb.occupiedByAI = false;
                    amb.vel = {0.0f, 0.0f, 0.0f};
                    amb.speed = 0.0f;
                } else {
                    // Patrolling ambulance resumes Downtown road patrol
                    amb.occupiedByAI = true;
                    amb.targetNode = -1;
                }
            }
        }
    }
}

// ============================================================================
// GameWorld::triggerPedRagdoll (3D Rigid-Body + 10-Bone Articulated Ragdoll!)
// ============================================================================
void GameWorld::triggerPedRagdoll(Pedestrian& ped, const Vec3& impulseVel, float spinScale, bool killIfDead) {
    if (!ped.ragdolled) {
        ped.ragPoseSeed = randRange(0.0f, 100.0f);
        ped.ragFlailPhase = randRange(0.0f, TWO_PI);
        ped.prevRagFlailPhase = ped.ragFlailPhase;
        ped.prevRagBlend = ped.ragBlend;
        ped.prevRagFlailAmp = ped.ragFlailAmp;
        ped.prevRagPitch = ped.ragPitch;
        ped.prevRagRoll = ped.ragRoll;
    }
    ped.ragdolled = true;
    ped.ragTimer = 0.0f;
    ped.panicked = true;
    ped.vel = impulseVel;

    // Determine natural forward vs backward pitch tumble from impact direction relative to facing!
    Vec3 pedFwd{std::sin(ped.yaw), 0.0f, std::cos(ped.yaw)};
    Vec3 pedRight{std::cos(ped.yaw), 0.0f, -std::sin(ped.yaw)};
    float fwdDot   = dot(Vec3{impulseVel.x, 0.0f, impulseVel.z}, pedFwd);
    float rightDot = dot(Vec3{impulseVel.x, 0.0f, impulseVel.z}, pedRight);
    float pitchSign = (fwdDot >= 0.0f) ? 1.0f : -1.0f; // Hit from behind -> faceplant (+); hit from front -> backflip (-)

    ped.ragVelPitch = pitchSign * (2.6f + randRange(0.8f, 2.4f) * spinScale);
    ped.ragVelRoll  = clampf(rightDot * 0.25f, -3.5f, 3.5f) + randRange(-1.4f, 1.4f) * spinScale;
    ped.ragVelYaw   = randRange(-2.8f, 2.8f) * spinScale;
    ped.ragFlailAmp = clampf(impulseVel.length() * 0.11f + 0.40f, 0.40f, 1.40f);

    if (killIfDead && ped.health <= 0.0f) {
        ped.alive = false;
    }
}

// ============================================================================
// GameWorld::updatePedestrians (Living AI + Persistent 3D Ragdoll Simulation!)
// ============================================================================
void GameWorld::updatePedestrians(float dt) {
    const float playerSpdSq = m_playerVel.lengthSq();
    const bool isSunnyBeachWeather =
        (g_aux.cachedWeather == WeatherType::Clear || g_aux.cachedWeather == WeatherType::PartlyCloudy) &&
        (g_aux.cachedRainIntensity < 0.08f);

    auto updatePedUmbrella = [&](Pedestrian& p, float stepDt) {
        const bool inDeepSwim = p.isSwimmer && m_city && m_city->isWater(p.pos.x, p.pos.z) && (m_city->getGroundHeight(p.pos.x, p.pos.z) < -0.25f);
        const bool wantUmbrella =
            (g_aux.cachedRainIntensity > 0.12f) &&
            p.hasUmbrella &&
            p.alive &&
            !p.ragdolled &&
            !p.panicked &&
            !p.inAmbulance &&
            !p.isGuard &&
            !(p.isSwimmer && (static_cast<uint32_t>(g_aux.cachedWeather) <= 1u)) &&
            !inDeepSwim &&
            (!p.isCop || m_wantedLevel == 0) &&
            (!m_city || !m_city->isUnderRoofOrBridge(p.pos.x, p.pos.y + 1.0f, p.pos.z));
        p.umbrellaOpen = clampf(p.umbrellaOpen + (wantUmbrella ? stepDt * 3.5f : -stepDt * 4.5f), 0.0f, 1.0f);
    };

    for (auto& p : m_peds) {
        if (p.inAmbulance) {
            p.umbrellaOpen = 0.0f;
            continue;
        }
        if (p.ragImpactCooldown > 0.0f) {
            p.ragImpactCooldown = std::max(0.0f, p.ragImpactCooldown - dt);
        }

        // ---- Active or Settled 3D Ragdoll Physics (both killed bodies & knocked-down survivors!) ----
        if (p.ragdolled) {
            if (p.umbrellaOpen > 0.0f) p.umbrellaOpen = std::max(0.0f, p.umbrellaOpen - dt * 5.0f);
            p.prevRagPitch = p.ragPitch;
            p.prevRagRoll  = p.ragRoll;
            p.ragTimer += dt;

            // Living knockdown recovery after settling on ground for ~1.75s
            const float linSpdSq = p.vel.lengthSq();
            const bool recovering = p.alive && (p.ragTimer > 1.75f) && (linSpdSq < 0.8f);
            if (recovering) {
                p.ragBlend = std::max(0.0f, p.ragBlend - dt * 2.2f);
                p.ragPitch = lerpf(p.ragPitch, 0.0f, clampf(dt * 5.0f, 0.0f, 1.0f));
                p.ragRoll  = lerpf(p.ragRoll,  0.0f, clampf(dt * 5.0f, 0.0f, 1.0f));
                p.ragFlailAmp = std::max(0.0f, p.ragFlailAmp - dt * 3.0f);
                p.vel *= std::exp(-8.0f * dt);
                if (m_city && !m_city->isWater(p.pos.x, p.pos.z)) {
                    float gh = m_city->getGroundHeight(p.pos.x, p.pos.z);
                    float uprightFrac = std::abs(std::cos(p.ragPitch) * std::cos(p.ragRoll));
                    float comAbove = lerpf(0.16f, 0.92f, uprightFrac) * p.heightScale;
                    p.pos.y = lerpf(p.pos.y, gh + (comAbove - 0.92f * p.heightScale), clampf(dt * 10.0f, 0.0f, 1.0f));
                }
                if (p.ragBlend <= 0.02f && std::abs(p.ragPitch) < 0.08f) {
                    p.ragdolled = false;
                    p.ragBlend = 0.0f;
                    p.ragPitch = 0.0f;
                    p.ragRoll = 0.0f;
                    p.ragVelPitch = p.ragVelRoll = p.ragVelYaw = 0.0f;
                    p.stateTimer = 6.0f; // Sprint away panicked!
                }
                continue;
            }

            p.ragBlend = clampf(p.ragBlend + dt * 5.5f, 0.0f, 1.0f);
            p.ragFlailPhase += dt * (7.0f + p.ragFlailAmp * 6.5f);

            // Check support surface (terrain, pier, or bridge deck/ramp) vs open water
            float initSurfY = CityWorld::GROUND_LEVEL;
            const bool initHasSupport = m_city
                ? m_city->sampleSupportSurface(p.pos.x, p.pos.z, p.pos.y + 0.92f * p.heightScale, initSurfY)
                : true;
            const bool inWater = !initHasSupport;

            if (!inWater) {
                p.vel.y -= 19.5f * dt; // Snappy realistic gravity
            } else {
                // Buoyant floating in harbor/ocean water!
                float waveH = sampleOceanWaveHeight(p.pos.x, p.pos.z, m_simTime);
                float targetWaterPosY = waveH - 0.92f * p.heightScale;
                p.vel.y += (targetWaterPosY - p.pos.y) * 9.0f * dt;
                p.vel *= std::exp(-3.2f * dt);
            }

            p.pos += p.vel * dt;
            p.yaw = wrapAngle(p.yaw + p.ragVelYaw * dt);
            p.ragPitch += p.ragVelPitch * dt;
            p.ragRoll  += p.ragVelRoll * dt;

            // Building & bridge guardrail wall collision & bounce
            if (m_city) {
                Vec2 pxz{p.pos.x, p.pos.z};
                Vec2 wallN{0.0f, 0.0f};
                if (m_city->resolveCircleCollision(pxz, 0.44f, p.pos.y + 0.5f * p.heightScale, 0.85f, &wallN)) {
                    p.pos.x = pxz.x;
                    p.pos.z = pxz.y;
                    float vn = p.vel.x * wallN.x + p.vel.z * wallN.y;
                    if (vn < 0.0f) {
                        p.vel.x -= wallN.x * (vn * 1.38f);
                        p.vel.z -= wallN.y * (vn * 1.38f);
                        p.vel.x *= 0.65f;
                        p.vel.z *= 0.65f;
                        p.ragVelYaw += randRange(-3.0f, 3.0f);
                    }
                }
            }

            p.pos.x = clampf(p.pos.x, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
            p.pos.z = clampf(p.pos.z, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);

            // Ground / bridge / hillside landing, bounce, slope sliding & natural flat draping!
            if (!inWater) {
                float newGH = CityWorld::GROUND_LEVEL;
                Vec3 gn{0.0f, 1.0f, 0.0f};
                if (m_city) {
                    m_city->sampleSupportSurface(p.pos.x, p.pos.z, p.pos.y + 0.92f * p.heightScale, newGH, &gn);
                }
                float newUpright = std::abs(std::cos(p.ragPitch) * std::cos(p.ragRoll));
                float newMinY = newGH + (lerpf(0.16f, 0.92f, newUpright) - 0.92f) * p.heightScale;

                if (p.pos.y <= newMinY + 0.02f) {
                    p.pos.y = newMinY;
                    if (p.vel.y < -2.8f) {
                        p.vel.y = -p.vel.y * 0.24f; // Subtle realistic body thud bounce
                        p.vel.x *= 0.62f;
                        p.vel.z *= 0.62f;
                        p.ragVelPitch *= 0.55f;
                        p.ragVelRoll  *= 0.55f;
                        p.ragVelYaw   *= 0.55f;
                        p.ragFlailAmp  = std::max(0.20f, p.ragFlailAmp * 0.62f);
                    } else {
                        p.vel.y = 0.0f;
                        // Hillside / ramp gravity slide + ground friction
                        if (gn.y < 0.94f) {
                            p.vel.x += gn.x * 11.0f * dt;
                            p.vel.z += gn.z * 11.0f * dt;
                        }
                        float fric = std::exp(-7.2f * dt);
                        p.vel.x *= fric;
                        p.vel.z *= fric;

                        // Smoothly settle body flat (+HALF_PI face-down or -HALF_PI face-up) aligned to hill slope!
                        float ny = std::max(gn.y, 0.30f);
                        Vec3 bFwd{std::sin(p.yaw), 0.0f, std::cos(p.yaw)};
                        Vec3 bRight{std::cos(p.yaw), 0.0f, -std::sin(p.yaw)};
                        float slopePitch = clampf(-std::atan(-dot(gn, bFwd) / ny), -0.45f, 0.45f);
                        float slopeRoll  = clampf( std::atan(-dot(gn, bRight) / ny), -0.45f, 0.45f);

                        // Wrap pitch into [-PI, PI] and pick nearest flat target (+HALF_PI or -HALF_PI)
                        float wp = wrapAngle(p.ragPitch);
                        float targetPitch = ((wp >= 0.0f) ? HALF_PI : -HALF_PI) + slopePitch;
                        float settleK = clampf(dt * 8.5f, 0.0f, 1.0f);
                        p.ragPitch = lerpf(wp, targetPitch, settleK);
                        p.ragRoll  = lerpf(wrapAngle(p.ragRoll), slopeRoll, settleK);

                        float angDamp = std::exp(-9.5f * dt);
                        p.ragVelPitch *= angDamp;
                        p.ragVelRoll  *= angDamp;
                        p.ragVelYaw   *= angDamp;
                        p.ragFlailAmp *= std::exp(-5.5f * dt);
                    }
                } else {
                    // In mid-air: mild aerodynamic drag
                    p.ragVelPitch *= std::exp(-0.55f * dt);
                    p.ragVelRoll  *= std::exp(-0.55f * dt);
                    p.ragVelYaw   *= std::exp(-0.55f * dt);
                }
            } else {
                // Floating flat in water
                float wp = wrapAngle(p.ragPitch);
                p.ragPitch = lerpf(wp, (wp >= 0.0f) ? HALF_PI : -HALF_PI, clampf(dt * 3.5f, 0.0f, 1.0f));
                p.ragRoll  = lerpf(wrapAngle(p.ragRoll), 0.0f, clampf(dt * 3.5f, 0.0f, 1.0f));
                p.ragVelPitch *= std::exp(-4.0f * dt);
                p.ragVelRoll  *= std::exp(-4.0f * dt);
                p.ragVelYaw   *= std::exp(-4.0f * dt);
                p.ragFlailAmp *= std::exp(-3.0f * dt);
            }
            continue;
        }

        if (!p.alive) continue;

        if (p.isCop && (m_wantedLevel >= 3 || m_policeStationAlerted || isCityAttackActive())) {
            if (p.umbrellaOpen > 0.0f) p.umbrellaOpen = std::max(0.0f, p.umbrellaOpen - dt * 5.0f);
            continue;
        }

        // ---- Interior Security Guards inside Enterable Buildings (ONLY attack at 3+ stars, NEVER during city attacks!) ----
        if (p.isGuard) {
            if (p.shootCooldown > 0.0f) p.shootCooldown -= dt;
            const float distPlayerToHall = distanceXZ(m_playerPos, p.guardHomePos);
            const float distToPlayer = distance(p.pos, m_playerPos);
            const bool guardHostile = !isCityAttackActive() && (m_wantedLevel >= 3) &&
                                      ((distPlayerToHall < 26.0f) || (distToPlayer < 24.0f));

            Vec2 desiredDir{0.0f, 0.0f};
            float moveSpeed = 1.65f;
            if (guardHostile && distToPlayer < 48.0f) {
                // Engage intruder! Check line of sight & fire tactical rifle bursts!
                Vec3 eyeA = p.pos + Vec3{0.0f, 1.52f, 0.0f};
                Vec3 eyeB = m_playerPos + Vec3{0.0f, 1.25f, 0.0f};
                Vec3 toP = eyeB - eyeA;
                float len = toP.length();
                float hitD = 0.0f;
                Vec3 hitN{};
                bool hasLOS = !(m_city && len > 0.8f && m_city->raycastBuildings(eyeA, toP / len, len - 0.35f, hitD, hitN));

                p.yaw = approachAngle(p.yaw, yawFromDirXZ(m_playerPos.x - p.pos.x, m_playerPos.z - p.pos.z), 10.0f * dt);
                // Tactical strafe inside the building without leaving the guarded hall
                float strafeDir = ((p.id % 2 == 0) ? 1.0f : -1.0f) * std::sin(m_simTime * 1.1f + static_cast<float>(p.id));
                Vec2 toPXZ{m_playerPos.x - p.pos.x, m_playerPos.z - p.pos.z};
                float xzLen = toPXZ.length();
                if (xzLen > 1e-3f) {
                    toPXZ = toPXZ / xzLen;
                    desiredDir = {-toPXZ.y * strafeDir, toPXZ.x * strafeDir};
                    moveSpeed = 2.2f;
                }
                if (hasLOS && p.shootCooldown <= 0.0f && distToPlayer < 38.0f) {
                    Vec3 muzzle = p.pos + Vec3{0.0f, 1.35f, 0.0f} + forwardFromYaw(p.yaw) * 0.55f;
                    fireWeapon(false, muzzle, normalize(eyeB - muzzle), WeaponType::AssaultRifle);
                    p.shootCooldown = randRange(0.55f, 0.95f);
                }
            } else {
                // Patrol calmly inside the guarded hall around guardHomePos
                p.stateTimer -= dt;
                Vec2 toTgt{p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                if (toTgt.lengthSq() < 1.8f || p.stateTimer <= 0.0f) {
                    p.patrolTarget = {p.guardHomePos.x + randRange(-7.2f, 7.2f), p.guardHomePos.z + randRange(-7.2f, 7.2f)};
                    p.stateTimer = randRange(3.0f, 7.0f);
                    toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                }
                float len = toTgt.length();
                if (len > 0.4f) desiredDir = toTgt / len;
                if (desiredDir.lengthSq() > 0.01f) {
                    p.yaw = approachAngle(p.yaw, yawFromDirXZ(desiredDir.x, desiredDir.y), 6.0f * dt);
                }
            }

            p.vel.x = lerpf(p.vel.x, desiredDir.x * moveSpeed, clampf(dt * 7.5f, 0.0f, 1.0f));
            p.vel.z = lerpf(p.vel.z, desiredDir.y * moveSpeed, clampf(dt * 7.5f, 0.0f, 1.0f));
            Vec2 nextXZ{
                clampf(p.pos.x + p.vel.x * dt, p.guardHomePos.x - 8.2f, p.guardHomePos.x + 8.2f),
                clampf(p.pos.z + p.vel.z * dt, p.guardHomePos.z - 8.2f, p.guardHomePos.z + 8.2f)
            };
            if (m_city) {
                m_city->resolveCircleCollision(nextXZ, 0.45f, p.pos.y, 1.8f);
            }
            p.pos.x = nextXZ.x;
            p.pos.z = nextXZ.y;
            p.pos.y = p.guardHomePos.y;
            float spd = std::hypot(p.vel.x, p.vel.z);
            p.strideAmp = lerpf(p.strideAmp, clampf(spd / 2.4f, 0.0f, 1.2f), clampf(dt * 9.0f, 0.0f, 1.0f));
            if (spd > 0.15f) {
                p.walkPhase += spd * dt * 2.55f;
                if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;
            }
            continue;
        }

        // Throttle distant unrendered pedestrians (> 190m from camera) to 1/4 tick rate
        const bool distantPed = (!p.isCop && !p.isGuard && distanceSqXZ(p.pos, m_camera.position) > 190.0f * 190.0f);
        if (distantPed && (((p.id + m_frameCounter) & 3u) != 0u)) {
            continue;
        }
        const float pedDt = distantPed ? (dt * 4.0f) : dt;

        // Smooth rain umbrella open/close for all outdoor pedestrians
        updatePedUmbrella(p, pedDt);

        bool threatNear = false;
        Vec3 threatPos = g_aux.lastThreatPos;
        if (g_aux.threatTimer > 0.0f && distanceSqXZ(p.pos, g_aux.lastThreatPos) < 44.0f * 44.0f) {
            threatNear = true;
        } else if (m_activeVehicleIdx >= 0 && playerSpdSq > 196.0f && distanceSqXZ(p.pos, m_playerPos) < 12.0f * 12.0f) {
            threatNear = true;
            threatPos = m_playerPos;
        }

        if (threatNear && !p.isCop) {
            p.panicked = true;
            p.stateTimer = 5.5f;
        }

        // ---- Weather-Dependent Beachgoers & Ocean Swimmers! ----
        if (p.isBeachgoer && !p.panicked) {
            p.stateTimer -= pedDt;
            if (isSunnyBeachWeather && p.isSwimmer) {
                // Playful swimming & wading in shallow turquoise ocean around beachSwimSpot!
                const float orbitAng = m_simTime * (0.48f + 0.14f * static_cast<float>(p.id % 4)) + static_cast<float>(p.id) * 1.37f;
                const float orbitR = 2.6f + static_cast<float>(p.id % 5) * 0.65f;
                Vec2 goalXZ{
                    p.beachSwimSpot.x + std::cos(orbitAng) * orbitR,
                    p.beachSwimSpot.z + std::sin(orbitAng) * orbitR
                };
                Vec2 toGoal{goalXZ.x - p.pos.x, goalXZ.y - p.pos.z};
                float gLen = toGoal.length();
                Vec2 dir = (gLen > 0.25f) ? (toGoal / gLen) : Vec2{std::sin(p.yaw), std::cos(p.yaw)};
                float swimSpd = (gLen > 6.0f) ? 2.45f : 1.55f;
                p.vel.x = lerpf(p.vel.x, dir.x * swimSpd, clampf(pedDt * 5.0f, 0.0f, 1.0f));
                p.vel.z = lerpf(p.vel.z, dir.y * swimSpd, clampf(pedDt * 5.0f, 0.0f, 1.0f));
                p.pos.x = clampf(p.pos.x + p.vel.x * pedDt, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
                p.pos.z = clampf(p.pos.z + p.vel.z * pedDt, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);

                const float waveH = sampleOceanWaveHeight(p.pos.x, p.pos.z, m_simTime);
                const float groundH = m_city ? m_city->getGroundHeight(p.pos.x, p.pos.z) : -1.0f;
                const bool inWaterNow = (groundH < waveH - 0.30f);
                p.inWaterSwimming = inWaterNow;
                const float targetY = inWaterNow ? std::max(groundH, waveH - 0.88f) : std::max(0.05f, groundH);
                p.pos.y = lerpf(p.pos.y, targetY, clampf(pedDt * 8.0f, 0.0f, 1.0f));

                float spd = std::hypot(p.vel.x, p.vel.z);
                if (spd > 0.15f) {
                    p.yaw = approachAngle(p.yaw, yawFromDirXZ(p.vel.x, p.vel.z), 5.5f * pedDt);
                }
                p.strideAmp = lerpf(p.strideAmp, inWaterNow ? 1.05f : clampf(spd / 2.2f, 0.0f, 1.1f), clampf(pedDt * 7.0f, 0.0f, 1.0f));
                p.walkPhase += pedDt * (inWaterNow ? 4.8f : (spd * 2.5f));
                if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;

                // Occasional bright white water-splash particles around playing swimmers!
                if (inWaterNow && distanceSqXZ(p.pos, m_camera.position) < 115.0f * 115.0f && rand01() < pedDt * 3.8f) {
                    spawnParticle(
                        {p.pos.x + randRange(-0.45f, 0.45f), waveH + 0.08f, p.pos.z + randRange(-0.45f, 0.45f)},
                        {randRange(-1.1f, 1.1f), randRange(0.75f, 1.95f), randRange(-1.1f, 1.1f)},
                        {0.92f, 0.97f, 1.00f, 0.72f},
                        randRange(0.18f, 0.42f),
                        randRange(0.35f, 0.65f),
                        0.0f
                    );
                }
                continue;
            } else {
                p.inWaterSwimming = false;
                // Sunny sunbathers lounge near beachLoungeSpot; in bad weather ALL beachgoers & swimmers move inland +10m!
                Vec2 anchorXZ{p.beachLoungeSpot.x, p.beachLoungeSpot.z};
                if (!isSunnyBeachWeather) {
                    Vec2 inland{p.beachLoungeSpot.x - p.beachSwimSpot.x, p.beachLoungeSpot.z - p.beachSwimSpot.z};
                    float iLen = inland.length();
                    Vec2 inlandDir = (iLen > 0.25f) ? (inland / iLen) : Vec2{0.0f, -1.0f};
                    anchorXZ = anchorXZ + inlandDir * 10.0f;
                }
                Vec2 toTgt{p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                const bool farFromAnchor = (Vec2{p.pos.x - anchorXZ.x, p.pos.z - anchorXZ.y}.lengthSq() > 64.0f);
                if (farFromAnchor) {
                    p.patrolTarget = {anchorXZ.x + randRange(-3.5f, 3.5f), anchorXZ.y + randRange(-3.5f, 3.5f)};
                    p.stateTimer = randRange(3.0f, 6.5f);
                    toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                } else if (toTgt.lengthSq() < 1.6f || p.stateTimer <= 0.0f) {
                    if (rand01() < 0.45f) {
                        p.patrolTarget = {p.pos.x, p.pos.z};
                        p.stateTimer = randRange(2.8f, 6.5f);
                    } else {
                        float a = randRange(0.0f, TWO_PI);
                        float r = randRange(1.2f, 5.2f);
                        p.patrolTarget = {anchorXZ.x + std::cos(a) * r, anchorXZ.y + std::sin(a) * r};
                        p.stateTimer = randRange(3.5f, 7.5f);
                    }
                    toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                }
                float tLen = toTgt.length();
                Vec2 dir = (tLen > 0.35f) ? (toTgt / tLen) : Vec2{0.0f, 0.0f};
                const bool wadingOut = (!isSunnyBeachWeather && m_city && m_city->isWater(p.pos.x, p.pos.z));
                float spdGoal = wadingOut ? 2.65f : (farFromAnchor ? 2.35f : 1.35f);
                p.vel.x = lerpf(p.vel.x, dir.x * spdGoal, clampf(pedDt * 7.0f, 0.0f, 1.0f));
                p.vel.z = lerpf(p.vel.z, dir.y * spdGoal, clampf(pedDt * 7.0f, 0.0f, 1.0f));
                Vec2 nextXZ{p.pos.x + p.vel.x * pedDt, p.pos.z + p.vel.z * pedDt};
                if (m_city) {
                    m_city->resolveCircleCollision(nextXZ, 0.45f, p.pos.y, 1.8f);
                    float gh = m_city->getGroundHeight(nextXZ.x, nextXZ.y);
                    float wh = sampleOceanWaveHeight(nextXZ.x, nextXZ.y, m_simTime);
                    if (!wadingOut && m_city->isWater(nextXZ.x, nextXZ.y) && gh < wh - 0.10f) {
                        nextXZ = {p.pos.x, p.pos.z};
                        p.stateTimer = 0.0f;
                    }
                    float finalG = m_city->getGroundHeight(nextXZ.x, nextXZ.y);
                    p.pos.y = (finalG < wh - 0.15f) ? std::max(finalG, wh - 1.15f) : std::max(0.05f, finalG);
                }
                p.pos.x = clampf(nextXZ.x, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
                p.pos.z = clampf(nextXZ.y, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
                float spd = std::hypot(p.vel.x, p.vel.z);
                p.strideAmp = lerpf(p.strideAmp, clampf(spd / 2.2f, 0.0f, 1.25f), clampf(pedDt * 9.0f, 0.0f, 1.0f));
                if (spd > 0.18f) {
                    p.yaw = approachAngle(p.yaw, yawFromDirXZ(p.vel.x, p.vel.z), 7.5f * pedDt);
                    p.walkPhase += spd * pedDt * 2.55f;
                    if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;
                }
                continue;
            }
        }

        // ---- Local Living-City Roles: Hospital Staff, Graveyard Visitors, Beach Bar Crowds, House Residents, Kids & Underground Base Staff ----
        if (!p.panicked && (p.isMedic || p.isCemeteryVisitor || p.isBarPatron || p.isHouseResident || p.isKid || p.isBaseStaff)) {
            p.stateTimer -= pedDt;

            // Special handling for the Beach Bar Bartender tending the counter
            if (p.isBarPatron && m_city && m_city->beachBar().valid &&
                distanceSqXZ(p.guardHomePos, m_city->beachBar().barCounterPos) < 0.25f) {
                const auto& bb = m_city->beachBar();
                const Vec3 bFwd = forwardFromYaw(bb.facingYaw);
                const Vec3 bRight = rightFromYaw(bb.facingYaw);
                const float sway = std::sin(m_simTime * 0.55f + static_cast<float>(p.id)) * 1.15f;
                Vec3 tgt = bb.barCounterPos - bFwd * 1.15f + bRight * sway;
                p.pos.x = lerpf(p.pos.x, tgt.x, clampf(pedDt * 2.5f, 0.0f, 1.0f));
                p.pos.z = lerpf(p.pos.z, tgt.z, clampf(pedDt * 2.5f, 0.0f, 1.0f));
                p.pos.y = bb.padY;
                p.yaw = approachAngle(p.yaw, bb.facingYaw, 5.0f * pedDt);
                float shiftSpd = std::abs(std::cos(m_simTime * 0.55f + static_cast<float>(p.id))) * 0.55f;
                p.strideAmp = lerpf(p.strideAmp, clampf(shiftSpd, 0.0f, 0.45f), clampf(pedDt * 6.0f, 0.0f, 1.0f));
                p.walkPhase += shiftSpd * pedDt * 2.2f;
                if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;
                continue;
            }

            // Special handling for Grand Royal Casino Dealers tending the Blackjack & Roulette tables
            if (p.isBarPatron && m_city && m_city->hotelCasino().valid &&
                (distanceSqXZ(p.guardHomePos, m_city->hotelCasino().blackjackPos) < 0.25f ||
                 distanceSqXZ(p.guardHomePos, m_city->hotelCasino().roulettePos) < 0.25f)) {
                const auto& hc = m_city->hotelCasino();
                const Vec3 hcFwd = forwardFromYaw(hc.facingYaw);
                const Vec3 hcRight = rightFromYaw(hc.facingYaw);
                const float sway = std::sin(m_simTime * 0.45f + static_cast<float>(p.id)) * 0.65f;
                Vec3 tgt = p.guardHomePos - hcFwd * 1.45f + hcRight * sway;
                p.pos.x = lerpf(p.pos.x, tgt.x, clampf(pedDt * 2.4f, 0.0f, 1.0f));
                p.pos.z = lerpf(p.pos.z, tgt.z, clampf(pedDt * 2.4f, 0.0f, 1.0f));
                p.pos.y = hc.padY;
                p.yaw = approachAngle(p.yaw, hc.facingYaw, 5.0f * pedDt);
                float shiftSpd = std::abs(std::cos(m_simTime * 0.45f + static_cast<float>(p.id))) * 0.35f;
                p.strideAmp = lerpf(p.strideAmp, clampf(shiftSpd, 0.0f, 0.32f), clampf(pedDt * 6.0f, 0.0f, 1.0f));
                p.walkPhase += shiftSpd * pedDt * 2.0f;
                if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;
                continue;
            }

            float roamR = 8.0f;
            float baseSpd = 1.35f;
            float pauseProb = 0.45f;
            if (p.isMedic) {
                roamR = 10.5f;
                baseSpd = 1.65f;
                pauseProb = 0.35f;
            } else if (p.isCemeteryVisitor) {
                roamR = (m_city && m_city->graveyard().valid) ? std::min(m_city->graveyard().halfW, m_city->graveyard().halfD) * 0.80f : 26.0f;
                baseSpd = 1.08f; // Respectful slow memorial pace
                pauseProb = 0.52f;
            } else if (p.isBarPatron) {
                roamR = 10.5f;
                baseSpd = 1.30f;
                pauseProb = 0.55f;
            } else if (p.isHouseResident) {
                roamR = 8.2f;
                baseSpd = 1.35f;
                pauseProb = 0.48f;
            } else if (p.isKid) {
                roamR = 14.0f;
                baseSpd = 2.05f; // Lively kids playing & skipping around schoolyard & parks!
                pauseProb = 0.25f;
            } else if (p.isBaseStaff) {
                roamR = 16.0f;
                baseSpd = 1.45f;
                pauseProb = 0.42f;
            }

            Vec2 toTgt{p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
            if (toTgt.lengthSq() < 1.5f || p.stateTimer <= 0.0f) {
                if (rand01() < pauseProb) {
                    p.patrolTarget = {p.pos.x, p.pos.z};
                    p.stateTimer = randRange(2.5f, 6.8f);
                } else {
                    float a = randRange(0.0f, TWO_PI);
                    float r = randRange(1.2f, roamR);
                    p.patrolTarget = {p.guardHomePos.x + std::cos(a) * r, p.guardHomePos.z + std::sin(a) * r};
                    p.stateTimer = randRange(4.0f, 9.5f);
                }
                toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
            }
            float tLen = toTgt.length();
            Vec2 dir = (tLen > 0.35f) ? (toTgt / tLen) : Vec2{0.0f, 0.0f};
            p.vel.x = lerpf(p.vel.x, dir.x * baseSpd, clampf(pedDt * 7.5f, 0.0f, 1.0f));
            p.vel.z = lerpf(p.vel.z, dir.y * baseSpd, clampf(pedDt * 7.5f, 0.0f, 1.0f));

            Vec2 nextXZ{p.pos.x + p.vel.x * pedDt, p.pos.z + p.vel.z * pedDt};
            if (m_city) {
                if (!p.isBaseStaff && m_city->isOnRoad(nextXZ.x, nextXZ.y)) {
                    nextXZ = {p.pos.x, p.pos.z};
                    p.stateTimer = 0.0f;
                }
                float pedSurfY = CityWorld::GROUND_LEVEL;
                if (!m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, p.pos.y, pedSurfY)) {
                    nextXZ = {p.pos.x, p.pos.z};
                    p.stateTimer = 0.0f;
                    m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, p.pos.y, pedSurfY);
                }
                Vec2 colN{0.0f, 0.0f};
                if (m_city->resolveCircleCollision(nextXZ, 0.45f, p.pos.y, 1.8f, &colN)) {
                    p.patrolTarget = {nextXZ.x + colN.x * 4.0f, nextXZ.y + colN.y * 4.0f};
                    m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, p.pos.y, pedSurfY);
                }
                p.pos.y = std::max(0.05f, pedSurfY);
            }
            p.pos.x = clampf(nextXZ.x, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
            p.pos.z = clampf(nextXZ.y, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
            float spd = std::hypot(p.vel.x, p.vel.z);
            p.strideAmp = lerpf(p.strideAmp, clampf(spd / 2.2f, 0.0f, 1.25f), clampf(pedDt * 9.0f, 0.0f, 1.0f));
            if (spd > 0.18f) {
                p.yaw = approachAngle(p.yaw, yawFromDirXZ(p.vel.x, p.vel.z), 7.5f * pedDt);
                p.walkPhase += spd * pedDt * 2.55f;
                if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;
            }
            continue;
        }

        p.stateTimer -= pedDt;
        Vec2 desiredDir{0.0f, 0.0f};
        float moveSpeed = 1.85f;
        const bool onRoadNow = (m_city && m_city->isOnRoad(p.pos.x, p.pos.z));

        if (p.panicked) {
            p.crossingRoad = false;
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
            // Sidewalk-locked urban navigation inside Central Downtown Grid; organic strolling (with road curb guard!)
            // across winding outskirts, Central Park, Grand Theft City Zoo & Harbor Promenade!
            const bool inOpenZone =
                !(m_city && m_city->isInDowntownGrid(p.pos.x, p.pos.z)) ||
                (p.pos.x >= -206.0f && p.pos.x <= -82.0f && p.pos.z >= -134.0f && p.pos.z <= -10.0f) || // Central Park
                (p.pos.x >=  154.0f && p.pos.x <= 350.0f && p.pos.z >= -278.0f && p.pos.z <= -82.0f) || // City Zoo
                (p.pos.x >= -112.0f && p.pos.x <= 188.0f && p.pos.z >=  152.0f && p.pos.z <= 182.0f);   // Harbor Promenade

            const float kBlock = CityWorld::BLOCK_SIZE;
            const float kSwOff = 9.75f + (static_cast<float>(p.id % 5) - 2.0f) * 0.30f; // Natural spread across 3.5m sidewalk!

            if (!inOpenZone && p.crossingRoad) {
                Vec2 toCross{p.crossGoalXZ.x - p.pos.x, p.crossGoalXZ.y - p.pos.z};
                float cLen = toCross.length();
                if (cLen < 1.6f || p.stateTimer <= 0.0f) {
                    p.crossingRoad = false;
                    p.stateTimer = 0.0f; // Pick fresh sidewalk target on arrival
                } else {
                    desiredDir = toCross / cLen;
                }
                moveSpeed = p.isCop ? 2.35f : (1.85f + 0.35f * p.heightScale);
            } else if (!inOpenZone) {
                // If somehow stranded on road asphalt while calm, immediately step straight onto the nearest sidewalk curb!
                if (onRoadNow) {
                    float gx = std::round(p.pos.x / kBlock) * kBlock;
                    float gz = std::round(p.pos.z / kBlock) * kBlock;
                    float dx = p.pos.x - gx;
                    float dz = p.pos.z - gz;
                    Vec2 curbTarget{p.pos.x, p.pos.z};
                    if (std::abs(dx) < std::abs(dz)) {
                        curbTarget.x = gx + ((dx >= 0.0f) ? kSwOff : -kSwOff);
                    } else {
                        curbTarget.y = gz + ((dz >= 0.0f) ? kSwOff : -kSwOff);
                    }
                    Vec2 toCurb{curbTarget.x - p.pos.x, curbTarget.y - p.pos.z};
                    float len = toCurb.length();
                    if (len > 1e-3f) desiredDir = toCurb / len;
                    moveSpeed = 2.4f;
                } else {
                    Vec2 toTgt{p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                    if (toTgt.lengthSq() < 3.6f || p.stateTimer <= 0.0f) {
                        float gx = std::round(p.pos.x / kBlock) * kBlock;
                        float gz = std::round(p.pos.z / kBlock) * kBlock;
                        float sx = (p.pos.x >= gx) ? 1.0f : -1.0f;
                        float sz = (p.pos.z >= gz) ? 1.0f : -1.0f;
                        float adx = std::abs(p.pos.x - gx);
                        float adz = std::abs(p.pos.z - gz);
                        const bool atCorner = (adx < 13.5f && adz < 13.5f);
                        const float blockWalkSpan = kBlock - 2.0f * kSwOff; // ~52.5m corner-to-corner along same block!

                        if (atCorner && rand01() < 0.22f) {
                            // Deliberate perpendicular zebra crosswalk crossing to opposite sidewalk!
                            p.crossingRoad = true;
                            if (rand01() < 0.5f) {
                                p.crossGoalXZ = {gx - sx * kSwOff, gz + sz * kSwOff};
                            } else {
                                p.crossGoalXZ = {gx + sx * kSwOff, gz - sz * kSwOff};
                            }
                            p.patrolTarget = p.crossGoalXZ;
                            p.stateTimer = 11.0f;
                        } else if (atCorner) {
                            // Turn 90 degrees or continue strictly along a concrete sidewalk around the block (ZERO road entry!)
                            if (rand01() < 0.5f) {
                                p.patrolTarget = {gx + sx * (kBlock - kSwOff), gz + sz * kSwOff};
                            } else {
                                p.patrolTarget = {gx + sx * kSwOff, gz + sz * (kBlock - kSwOff)};
                            }
                            p.stateTimer = randRange(12.0f, 24.0f);
                        } else if (adx < adz) {
                            // Mid-block along Z-running sidewalk (x ~ gx + sx*kSwOff)
                            float dirZ = (rand01() < 0.5f) ? 1.0f : -1.0f;
                            float nextGz = std::round((p.pos.z + dirZ * blockWalkSpan * 0.55f) / kBlock) * kBlock;
                            float tgtZ = nextGz - dirZ * kSwOff;
                            p.patrolTarget = {gx + sx * kSwOff, tgtZ};
                            p.stateTimer = randRange(10.0f, 20.0f);
                        } else {
                            // Mid-block along X-running sidewalk (z ~ gz + sz*kSwOff)
                            float dirX = (rand01() < 0.5f) ? 1.0f : -1.0f;
                            float nextGx = std::round((p.pos.x + dirX * blockWalkSpan * 0.55f) / kBlock) * kBlock;
                            float tgtX = nextGx - dirX * kSwOff;
                            p.patrolTarget = {tgtX, gz + sz * kSwOff};
                            p.stateTimer = randRange(10.0f, 20.0f);
                        }
                        toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                    }
                    float len = toTgt.length();
                    if (len > 1e-3f) desiredDir = toTgt / len;
                    moveSpeed = p.isCop ? 2.15f : (1.55f + 0.40f * p.heightScale);
                }
            } else {
                // Free park / zoo / promenade strolling!
                Vec2 toTgt{p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                if (toTgt.lengthSq() < 4.5f || p.stateTimer <= 0.0f) {
                    float a = randRange(0.0f, TWO_PI);
                    float dist = randRange(12.0f, 34.0f);
                    p.patrolTarget = {p.pos.x + std::sin(a) * dist, p.pos.z + std::cos(a) * dist};
                    p.stateTimer = randRange(5.0f, 11.0f);
                    toTgt = {p.patrolTarget.x - p.pos.x, p.patrolTarget.y - p.pos.z};
                }
                float len = toTgt.length();
                if (len > 1e-3f) desiredDir = toTgt / len;
                moveSpeed = p.isCop ? 2.15f : (1.45f + 0.38f * p.heightScale);
            }
        }

        p.vel.x = lerpf(p.vel.x, desiredDir.x * moveSpeed, clampf(pedDt * 8.0f, 0.0f, 1.0f));
        p.vel.z = lerpf(p.vel.z, desiredDir.y * moveSpeed, clampf(pedDt * 8.0f, 0.0f, 1.0f));

        Vec2 nextXZ{p.pos.x + p.vel.x * pedDt, p.pos.z + p.vel.z * pedDt};
        if (m_city) {
            // Active Sidewalk Curb Guard: prevent calm pedestrians from drifting off the curb into traffic!
            if (!p.panicked && !p.crossingRoad && !onRoadNow && m_city->isOnRoad(nextXZ.x, nextXZ.y)) {
                nextXZ = {p.pos.x, p.pos.z};
                p.stateTimer = 0.0f; // Immediately re-target strictly along the sidewalk
            }
            float pedSurfY = CityWorld::GROUND_LEVEL;
            if (!m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, p.pos.y, pedSurfY)) {
                p.patrolTarget = {p.pos.x - desiredDir.x * 20.0f, p.pos.z - desiredDir.y * 20.0f};
                p.vel.x = -p.vel.x;
                p.vel.z = -p.vel.z;
                nextXZ = {p.pos.x, p.pos.z};
                m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, p.pos.y, pedSurfY);
            }
            Vec2 colN{0.0f, 0.0f};
            if (m_city->resolveCircleCollision(nextXZ, 0.45f, p.pos.y, 1.8f, &colN)) {
                p.patrolTarget = {nextXZ.x + colN.x * 16.0f - colN.y * 16.0f, nextXZ.y + colN.y * 16.0f + colN.x * 16.0f};
                m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, p.pos.y, pedSurfY);
            }
            p.pos.y = std::max(0.05f, pedSurfY);
        }

        p.pos.x = clampf(nextXZ.x, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);
        p.pos.z = clampf(nextXZ.y, -CityWorld::CITY_HALF_EXTENT, CityWorld::CITY_HALF_EXTENT);

        float spd = std::sqrt(p.vel.x * p.vel.x + p.vel.z * p.vel.z);
        float targetStride = clampf(spd / 2.4f, 0.0f, 1.45f);
        p.strideAmp = lerpf(p.strideAmp, targetStride, clampf(pedDt * 9.0f, 0.0f, 1.0f));
        if (spd > 0.2f) {
            p.yaw = approachAngle(p.yaw, yawFromDirXZ(p.vel.x, p.vel.z), 8.0f * pedDt);
            p.walkPhase += spd * pedDt * 2.55f;
            if (p.walkPhase > TWO_PI * 100.0f) p.walkPhase -= TWO_PI * 100.0f;
        }
    }
}

// ============================================================================
// GameWorld::updatePoliceSystem
// ============================================================================
void GameWorld::updatePoliceSystem(float dt) {
    if (m_policeSwarmCooldown > 0.0f) m_policeSwarmCooldown = std::max(0.0f, m_policeSwarmCooldown - dt);

    const bool cityAttack = isCityAttackActive();
    if (cityAttack) {
        // Emergency City Defense Truce: police leave the player alone and focus all units on the Kaiju / Pirates / Lava Monster!
        m_wantedLevel = 0;
        m_wantedHeat = 0.0f;
        m_policeStationAlerted = false;
        m_timeSinceSeenByPolice = 0.0f;
        m_hud.evadingPolice = false;
        m_policeSwarmRemaining = 0;
    }

    // Keep the Police Tactical Helicopter ticking even at Wanted 0 (idling on HQ helipad or spotlighting Kaiju/Pirates!)
    bool heliLOS = false;
    if (m_policeHeliIdx >= 0 && m_policeHeliIdx < static_cast<int>(m_vehicles.size())) {
        Vehicle& ph = m_vehicles[static_cast<size_t>(m_policeHeliIdx)];
        if (!ph.playerControlled) {
            updatePoliceHeliAI(ph, dt, heliLOS);
        }
        if (ph.wrecked && (cityAttack || m_wantedLevel >= 4 || m_policeStationAlerted)) {
            m_policeHeliRespawnTimer += dt;
            if (m_policeHeliRespawnTimer >= 24.0f && m_vehicles.size() < 144) {
                m_policeHeliRespawnTimer = 0.0f;
                Vehicle newH{};
                newH.id = g_aux.nextEntityId++;
                Vec3 respawnAnchor = m_playerPos;
                if (cityAttack) {
                    Vec3 dummyAim{}; int dk = 0; float ds = 0.0f;
                    getPoliceDefenseTarget(m_playerPos, true, respawnAnchor, dummyAim, dk, ds);
                }
                newH.pos = {respawnAnchor.x + 190.0f, std::max(65.0f, respawnAnchor.y + 45.0f), respawnAnchor.z - 160.0f};
                newH.prevPos = newH.pos;
                newH.bodyMesh = MeshID::HelicopterBody;
                newH.bodyColor = {0.14f, 0.24f, 0.48f};
                newH.health = 340.0f;
                newH.isPolice = true;
                newH.isHeli = true;
                newH.occupiedByAI = true;
                newH.sirenOn = true;
                newH.throttleLevel = 0.90f;
                m_policeHeliIdx = static_cast<int>(m_vehicles.size());
                m_vehicles.push_back(newH);
                m_hud.statusBanner = cityAttack
                    ? "POLICE HELICOPTER DISPATCHED TO TRACK CITY THREAT!"
                    : "POLICE PURSUIT HELICOPTER INBOUND WITH SPOTLIGHT!";
                m_bannerTimer = 3.6f;
            }
        }
    }

    // ---- EMERGENCY CITY DEFENSE MODE: Police converge & fire on Kaiju / Ghost Pirates / Ghost Ship / Lava Monster! ----
    if (cityAttack) {
        Vec3 primaryMove{}, primaryAim{};
        int primaryKind = 0;
        float primaryStandOff = 58.0f;
        if (!getPoliceDefenseTarget(m_playerPos, false, primaryMove, primaryAim, primaryKind, primaryStandOff)) {
            return;
        }

        int nearbyCruisers = 0;
        int activeCruisers = 0;
        int activePatrolBoats = 0;
        int nearbyFootCops = 0;

        // 1. Police Cruisers & Harbor Patrol Boats converge on the threat and open fire (low chip damage!)
        for (auto& v : m_vehicles) {
            if (!v.isPolice || v.isHeli || v.wrecked || v.playerControlled || !v.occupiedByAI) continue;

            v.sirenOn = true;
            v.sirenPhase += dt * 8.5f;
            if (v.fireCooldown > 0.0f) v.fireCooldown -= dt;

            Vec3 tgtMove = primaryMove;
            Vec3 tgtAim = primaryAim;
            int tgtKind = primaryKind;
            float standOff = primaryStandOff;
            getPoliceDefenseTarget(v.pos, v.isBoat, tgtMove, tgtAim, tgtKind, standOff);

            const float distToTgt = distanceXZ(v.pos, tgtMove);
            const float fireRange = (tgtKind == 1 || tgtKind == 4 || tgtKind == 3) ? 148.0f : 62.0f;
            const float losSlack  = (tgtKind == 1 || tgtKind == 4) ? 14.0f : ((tgtKind == 3) ? 12.0f : 1.0f);

            bool unitHasLOS = false;
            if (distToTgt < fireRange) {
                Vec3 eyeA = v.pos + Vec3{0.0f, 1.85f, 0.0f};
                Vec3 toT = tgtAim - eyeA;
                float len = toT.length();
                float hitD = 0.0f;
                Vec3 hitN{};
                bool blocked = (m_city && len > losSlack + 1.0f)
                    ? m_city->raycastBuildings(eyeA, toT / len, len - losSlack, hitD, hitN)
                    : false;
                unitHasLOS = !blocked;
            }

            if (v.isBoat) {
                ++activePatrolBoats;
                Vec3 toTarget = tgtMove - v.pos;
                float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.z);
                float yawErr = wrapAngle(desiredYaw - v.yaw);
                float steer = clampf(-yawErr * 1.7f, -1.0f, 1.0f);

                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 probe = v.pos + fwd * 24.0f;
                if (m_city && (!m_city->isWater(probe.x, probe.z) || m_city->getWaterDepth(probe.x, probe.z) < 1.8f)) {
                    Vec3 leftP = v.pos + leftFromYaw(v.yaw) * 22.0f;
                    Vec3 rightP = v.pos + rightFromYaw(v.yaw) * 22.0f;
                    steer = (m_city->getWaterDepth(leftP.x, leftP.z) > m_city->getWaterDepth(rightP.x, rightP.z)) ? -1.0f : 1.0f;
                }
                float throttle = (distToTgt > standOff + 14.0f) ? 0.78f : ((distToTgt < standOff * 0.72f) ? -0.20f : 0.22f);
                updateBoatPhysics(v, dt, throttle, steer);

                if (unitHasLOS && distToTgt < fireRange && v.fireCooldown <= 0.0f) {
                    Vec3 muzzle = v.pos + Vec3{0.0f, 1.85f, 0.0f} + fwd * 1.6f;
                    Vec3 jitter = (tgtKind == 1 || tgtKind == 4)
                        ? Vec3{randRange(-5.5f, 5.5f), randRange(-8.0f, 10.0f), randRange(-5.5f, 5.5f)}
                        : Vec3{randRange(-1.2f, 1.2f), randRange(-0.5f, 1.0f), randRange(-1.2f, 1.2f)};
                    Vec3 aimDir = normalize((tgtAim + jitter) - muzzle);
                    fireWeapon(false, muzzle, aimDir, WeaponType::AssaultRifle, true);
                    v.fireCooldown = randRange(0.75f, 1.35f);
                }
                continue;
            }

            // Land Police Cruiser emergency response toward Kaiju / Ghost Pirates / Ghost Ship / Lava Boss
            ++activeCruisers;
            if (distanceXZ(v.pos, primaryMove) < 195.0f) ++nearbyCruisers;

            Vec3 toTarget = tgtMove - v.pos;
            float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.z);
            float yawErr = wrapAngle(desiredYaw - v.yaw);
            float steer = clampf(-yawErr * 2.0f, -1.0f, 1.0f);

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

                Vec3 waterProbe = v.pos + fwd * 14.0f;
                float probeSurfY = 0.0f;
                bool probeHasRoad = m_city->sampleSupportSurface(waterProbe.x, waterProbe.z, v.pos.y + 1.2f, probeSurfY);
                bool waterAhead = !probeHasRoad && m_city->isWater(waterProbe.x, waterProbe.z) && m_city->getWaterDepth(waterProbe.x, waterProbe.z) > 1.0f;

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

            const float holdDist = standOff + 10.0f;
            if (v.aiWaitTimer > 0.0f) {
                v.aiWaitTimer -= dt;
                updateVehiclePhysics(v, dt, -0.80f, -steer, false, false);
            } else if (distToTgt <= holdDist && unitHasLOS) {
                // Hold tactical firing perimeter around the Kaiju / pirates without driving under its feet!
                float rev = (distToTgt < standOff * 0.68f) ? -0.45f : 0.0f;
                updateVehiclePhysics(v, dt, rev, steer * 0.35f, (rev == 0.0f), false);
            } else {
                if (blockedAhead && std::abs(v.speed) < 1.2f && distToTgt > holdDist) {
                    v.aiWaitTimer = 0.85f;
                }
                float throttle = (distToTgt > holdDist + 24.0f) ? 0.82f : 0.56f;
                if (std::abs(yawErr) > 1.25f && v.speed > 14.0f) throttle = 0.15f;
                updateVehiclePhysics(v, dt, throttle, steer, false, false);
            }

            if (unitHasLOS && distToTgt < fireRange && v.fireCooldown <= 0.0f) {
                Vec3 muzzle = v.pos + Vec3{0.0f, 1.55f, 0.0f};
                Vec3 jitter = (tgtKind == 1 || tgtKind == 4)
                    ? Vec3{randRange(-5.0f, 5.0f), randRange(-7.0f, 11.0f), randRange(-5.0f, 5.0f)}
                    : Vec3{randRange(-0.45f, 0.45f), randRange(-0.25f, 0.35f), randRange(-0.45f, 0.45f)};
                Vec3 aimDir = normalize((tgtAim + jitter) - muzzle);
                fireWeapon(false, muzzle, aimDir, WeaponType::AssaultRifle, true);
                v.fireCooldown = randRange(0.85f, 1.55f);
            }
        }

        // 2. Armed On-Foot Police Officers sprint into standoff perimeter & fire at Kaiju / Pirates / Lava Boss!
        for (auto& cop : m_peds) {
            if (!cop.alive || cop.ragdolled || !cop.isCop) continue;
            if (cop.shootCooldown > 0.0f) cop.shootCooldown -= dt;

            Vec3 tgtMove = primaryMove;
            Vec3 tgtAim = primaryAim;
            int tgtKind = primaryKind;
            float standOff = primaryStandOff;
            getPoliceDefenseTarget(cop.pos, false, tgtMove, tgtAim, tgtKind, standOff);

            if (distanceXZ(cop.pos, primaryMove) < 165.0f) ++nearbyFootCops;

            const float dist = distanceXZ(cop.pos, tgtMove);
            const float fireRange = (tgtKind == 1 || tgtKind == 4 || tgtKind == 3) ? 148.0f : 58.0f;
            const float losSlack  = (tgtKind == 1 || tgtKind == 4) ? 14.0f : ((tgtKind == 3) ? 12.0f : 0.8f);

            Vec3 eyeA = cop.pos + Vec3{0.0f, 1.55f, 0.0f};
            Vec3 toT = tgtAim - eyeA;
            float len = toT.length();
            float hitD = 0.0f;
            Vec3 hitN{};
            bool hasLOS = (dist < fireRange) && !(m_city && len > losSlack + 1.0f && m_city->raycastBuildings(eyeA, toT / len, len - losSlack, hitD, hitN));

            Vec2 dirXZ{tgtMove.x - cop.pos.x, tgtMove.z - cop.pos.z};
            float lenXZ = dirXZ.length();
            Vec2 moveDir{0.0f, 0.0f};
            float speed = 0.0f;
            if (lenXZ > 1e-3f) {
                dirXZ = dirXZ / lenXZ;
                if (dist > standOff + 6.0f || !hasLOS) {
                    moveDir = dirXZ;
                    speed = 4.45f;
                } else if (dist < standOff * 0.62f) {
                    moveDir = {-dirXZ.x, -dirXZ.y};
                    speed = 3.10f;
                } else {
                    float strafeSign = ((cop.id % 2 == 0) ? 1.0f : -1.0f) * std::sin(m_simTime * 0.95f + static_cast<float>(cop.id));
                    moveDir = {-dirXZ.y * strafeSign, dirXZ.x * strafeSign};
                    speed = 2.05f;
                }
            }

            cop.vel.x = lerpf(cop.vel.x, moveDir.x * speed, clampf(dt * 8.0f, 0.0f, 1.0f));
            cop.vel.z = lerpf(cop.vel.z, moveDir.y * speed, clampf(dt * 8.0f, 0.0f, 1.0f));

            Vec2 nextXZ{cop.pos.x + cop.vel.x * dt, cop.pos.z + cop.vel.z * dt};
            if (m_city) {
                float copSurfY = CityWorld::GROUND_LEVEL;
                if (m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, cop.pos.y, copSurfY)) {
                    m_city->resolveCircleCollision(nextXZ, 0.45f, cop.pos.y, 1.8f);
                    cop.pos.x = nextXZ.x;
                    cop.pos.z = nextXZ.y;
                    m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, cop.pos.y, copSurfY);
                    cop.pos.y = std::max(0.05f, copSurfY);
                }
            } else {
                cop.pos.x = nextXZ.x;
                cop.pos.z = nextXZ.y;
            }

            cop.yaw = approachAngle(cop.yaw, yawFromDirXZ(tgtMove.x - cop.pos.x, tgtMove.z - cop.pos.z), 10.0f * dt);
            float spd = std::sqrt(cop.vel.x * cop.vel.x + cop.vel.z * cop.vel.z);
            cop.strideAmp = lerpf(cop.strideAmp, clampf(spd / 2.6f, 0.0f, 1.4f), clampf(dt * 9.0f, 0.0f, 1.0f));
            if (spd > 0.2f) {
                cop.walkPhase += spd * dt * 2.55f;
                if (cop.walkPhase > TWO_PI * 100.0f) cop.walkPhase -= TWO_PI * 100.0f;
            }

            if (hasLOS && dist < fireRange && cop.shootCooldown <= 0.0f) {
                Vec3 muzzle = cop.pos + Vec3{0.0f, 1.38f, 0.0f} + forwardFromYaw(cop.yaw) * 0.55f;
                Vec3 jitter = (tgtKind == 1 || tgtKind == 4)
                    ? Vec3{randRange(-5.5f, 5.5f), randRange(-8.0f, 12.0f), randRange(-5.5f, 5.5f)}
                    : Vec3{randRange(-0.40f, 0.40f), randRange(-0.22f, 0.30f), randRange(-0.40f, 0.40f)};
                Vec3 aimDir = normalize((tgtAim + jitter) - muzzle);
                WeaponType wt = (cop.id % 2 == 0) ? WeaponType::AssaultRifle : WeaponType::Pistol;
                fireWeapon(false, muzzle, aimDir, wt, true);
                cop.shootCooldown = randRange(0.60f, 1.25f);
            }
        }

        // 3. Emergency Police Dispatch: keep squad cars, officers & harbor boats arriving at the attack zone!
        m_policeSpawnTimer -= dt;
        if (m_policeSpawnTimer <= 0.0f) {
            m_policeSpawnTimer = 2.4f;
            const int desiredCruisers = 6;
            const int desiredFootCops = 12;
            const bool needBoats = (primaryKind == 1 || primaryKind == 3 ||
                                    (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk && m_ghostRaid.shipPhase != 3));
            const int desiredBoats = needBoats ? 2 : 0;

            if (nearbyCruisers < desiredCruisers && m_city && !m_city->roadNodes().empty()) {
                const auto& nodes = m_city->roadNodes();
                int chosenNode = -1;
                for (int tries = 0; tries < 28; ++tries) {
                    int idx = randInt(0, static_cast<int>(nodes.size()) - 1);
                    float d = (nodes[static_cast<size_t>(idx)].pos - Vec2{primaryMove.x, primaryMove.z}).length();
                    if (d > 54.0f && d < 155.0f) {
                        chosenNode = idx;
                        break;
                    }
                }
                if (chosenNode >= 0) {
                    const Vec2& p = nodes[static_cast<size_t>(chosenNode)].pos;
                    float gy = std::max(0.10f, m_city->getGroundHeight(p.x, p.y));
                    if (activeCruisers >= 12 || m_vehicles.size() >= 126) {
                        int farIdx = -1;
                        float farD = 0.0f;
                        for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
                            const auto& v = m_vehicles[static_cast<size_t>(i)];
                            if (v.isPolice && !v.isBoat && !v.isHeli && !v.playerControlled && !v.wrecked) {
                                float d = distanceXZ(v.pos, primaryMove);
                                if (d > farD) { farD = d; farIdx = i; }
                            }
                        }
                        if (farIdx >= 0 && farD > 210.0f) {
                            auto& v = m_vehicles[static_cast<size_t>(farIdx)];
                            v.pos = {p.x, gy, p.y};
                            v.prevPos = v.pos;
                            v.vel = {0.0f, 0.0f, 0.0f};
                            v.yaw = yawFromDirXZ(primaryMove.x - p.x, primaryMove.z - p.y);
                            v.prevYaw = v.yaw;
                            v.health = getVehicleProfile(MeshID::PoliceCarBody).maxHealth;
                            v.sirenOn = true;
                        }
                    } else {
                        Vehicle pc{};
                        pc.id = g_aux.nextEntityId++;
                        pc.pos = {p.x, gy, p.y};
                        pc.prevPos = pc.pos;
                        pc.yaw = yawFromDirXZ(primaryMove.x - p.x, primaryMove.z - p.y);
                        pc.prevYaw = pc.yaw;
                        pc.bodyMesh = MeshID::PoliceCarBody;
                        pc.bodyColor = {0.92f, 0.94f, 0.98f};
                        pc.health = getVehicleProfile(MeshID::PoliceCarBody).maxHealth;
                        pc.isPolice = true;
                        pc.sirenOn = true;
                        pc.occupiedByAI = true;
                        m_vehicles.push_back(pc);
                    }
                }
            }

            if (nearbyFootCops < desiredFootCops && m_city && m_peds.size() < 1030) {
                const int spawnBatch = std::min(3, desiredFootCops - nearbyFootCops);
                for (int b = 0; b < spawnBatch; ++b) {
                    for (int tries = 0; tries < 20; ++tries) {
                        float ang = randRange(0.0f, TWO_PI);
                        float r = randRange(std::max(34.0f, primaryStandOff * 0.85f), primaryStandOff + 54.0f);
                        Vec2 sxz{primaryMove.x + std::cos(ang) * r, primaryMove.z + std::sin(ang) * r};
                        if (!m_city->isWater(sxz.x, sxz.y)) {
                            float cgy = std::max(0.10f, m_city->getGroundHeight(sxz.x, sxz.y));
                            m_city->resolveCircleCollision(sxz, 0.6f, cgy, 1.8f);
                            Pedestrian cop{};
                            cop.id = g_aux.nextEntityId++;
                            cop.pos = {sxz.x, std::max(0.10f, m_city->getGroundHeight(sxz.x, sxz.y)), sxz.y};
                            cop.prevPos = cop.pos;
                            cop.yaw = yawFromDirXZ(primaryMove.x - sxz.x, primaryMove.z - sxz.y);
                            cop.prevYaw = cop.yaw;
                            cop.alive = true;
                            configurePedAppearance(cop, true);
                            cop.health = 135.0f;
                            cop.shootCooldown = randRange(0.25f, 0.95f);
                            m_peds.push_back(cop);
                            break;
                        }
                    }
                }
            }

            if (activePatrolBoats < desiredBoats && m_city && m_vehicles.size() < 140) {
                Vec3 boatAnchor = primaryMove;
                if (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk && m_ghostRaid.shipPhase != 3 && primaryKind != 1) {
                    boatAnchor = m_ghostRaid.shipPos;
                }
                for (int tries = 0; tries < 24; ++tries) {
                    float ang = randRange(0.0f, TWO_PI);
                    float dist = randRange(65.0f, 135.0f);
                    float x = boatAnchor.x + std::cos(ang) * dist;
                    float z = boatAnchor.z + std::sin(ang) * dist;
                    if (m_city->isWater(x, z) && m_city->getWaterDepth(x, z) > 2.2f) {
                        Vehicle pb{};
                        pb.id = g_aux.nextEntityId++;
                        pb.pos = {x, sampleOceanWaveHeight(x, z, m_simTime) + 0.15f, z};
                        pb.prevPos = pb.pos;
                        pb.yaw = yawFromDirXZ(boatAnchor.x - x, boatAnchor.z - z);
                        pb.prevYaw = pb.yaw;
                        pb.isBoat = true;
                        pb.isPolice = true;
                        pb.sirenOn = true;
                        pb.occupiedByAI = true;
                        pb.bodyMesh = MeshID::PatrolBoatHull;
                        pb.bodyColor = {0.90f, 0.93f, 0.98f};
                        pb.health = 240.0f;
                        m_vehicles.push_back(pb);
                        break;
                    }
                }
            }
        }
        return;
    }

    // Pour queued Precinct Swarm officers out of Police Station doors in relentless waves!
    if (m_policeSwarmRemaining > 0 && m_city && m_city->policeStation().valid) {
        m_policeSwarmWaveTimer -= dt;
        if (m_policeSwarmWaveTimer <= 0.0f) {
            m_policeSwarmWaveTimer = 0.48f;
            const auto& ps = m_city->policeStation();
            int batch = std::min(4, m_policeSwarmRemaining);
            for (int i = 0; i < batch && m_peds.size() < 1050; ++i) {
                bool fromSide = (i == 3);
                Vec2 sxz = fromSide
                    ? Vec2{ps.center.x + ((m_policeSwarmRemaining & 1) ? ps.halfW + 2.5f : -(ps.halfW + 2.5f)),
                           ps.center.z + randRange(-4.0f, 6.0f)}
                    : Vec2{ps.doorPos.x + randRange(-5.5f, 5.5f), ps.doorPos.z + randRange(0.5f, 3.0f)};
                float gy = std::max(ps.padY, m_city->getGroundHeight(sxz.x, sxz.y));
                Pedestrian cop{};
                cop.id = g_aux.nextEntityId++;
                cop.pos = {sxz.x, gy, sxz.y};
                cop.prevPos = cop.pos;
                cop.yaw = yawFromDirXZ(m_playerPos.x - sxz.x, m_playerPos.z - sxz.y);
                cop.prevYaw = cop.yaw;
                cop.alive = true;
                configurePedAppearance(cop, true);
                cop.health = 135.0f;
                m_peds.push_back(cop);
                --m_policeSwarmRemaining;
            }
        }
    }

    const bool policePursuitActive = (m_wantedLevel >= 3) || m_policeStationAlerted;
    if (!policePursuitActive) {
        m_hud.evadingPolice = false;
        m_timeSinceSeenByPolice = 0.0f;
        m_policeStationAlerted = false;
        // At 0..2 stars, police stay on calm patrol (no sirens/chasing!) and minor heat decays naturally
        for (auto& v : m_vehicles) {
            if (v.isPolice && !v.playerControlled && v.sirenOn) {
                v.sirenOn = false;
            }
        }
        if (m_wantedHeat > 0.0f) {
            m_wantedHeat = std::max(0.0f, m_wantedHeat - dt * 0.16f);
            if (m_wantedHeat < 0.70f) m_wantedLevel = 0;
            else if (m_wantedHeat < 1.80f && m_wantedLevel > 1) m_wantedLevel = 1;
        }
        return;
    }

    float playerSurfY = 0.0f;
    bool playerOnBridge = false;
    const bool playerHasGround = m_city ? m_city->sampleSupportSurface(m_playerPos.x, m_playerPos.z, m_playerPos.y, playerSurfY, nullptr, &playerOnBridge) : true;
    const bool playerOnWater = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat)
                            || g_aux.playerSwimming
                            || (!playerOnBridge && !playerHasGround && m_city && m_city->isWater(m_playerPos.x, m_playerPos.z));

    bool anyPoliceHasLOS = heliLOS;
    int activeCruisers = 0;
    int activePatrolBoats = 0;
    int activeFootCops = 0;

    // 1. Update chasing Police Cruisers & Harbor Patrol Boats
    for (auto& v : m_vehicles) {
        if (!v.isPolice || v.isHeli || v.wrecked || v.playerControlled || !v.occupiedByAI) continue;

        v.sirenOn = true;
        v.sirenPhase += dt * 8.5f;
        if (v.fireCooldown > 0.0f) v.fireCooldown -= dt;

        const float distToPlayer = distance(v.pos, m_playerPos);

        bool unitHasLOS = false;
        if (distToPlayer < 72.0f) {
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
                unitHasLOS = true;
                anyPoliceHasLOS = true;
            }
        }

        if (v.isBoat) {
            ++activePatrolBoats;
            if (playerOnWater || distToPlayer < 160.0f) {
                Vec3 predicted = m_playerPos + m_playerVel * clampf(distToPlayer / 35.0f, 0.0f, 1.2f);
                Vec3 toTarget = predicted - v.pos;
                float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.z);
                float yawErr = wrapAngle(desiredYaw - v.yaw);
                float steer = clampf(-yawErr * 1.8f, -1.0f, 1.0f);

                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 probe = v.pos + fwd * 22.0f;
                if (m_city && (!m_city->isWater(probe.x, probe.z) || m_city->getWaterDepth(probe.x, probe.z) < 1.5f)) {
                    Vec3 leftP = v.pos + leftFromYaw(v.yaw) * 20.0f;
                    Vec3 rightP = v.pos + rightFromYaw(v.yaw) * 20.0f;
                    steer = (m_city->getWaterDepth(leftP.x, leftP.z) > m_city->getWaterDepth(rightP.x, rightP.z)) ? -1.0f : 1.0f;
                }

                float throttle = (distToPlayer > 22.0f) ? 0.78f : 0.30f;
                updateBoatPhysics(v, dt, throttle, steer);

                if (unitHasLOS && distToPlayer < 56.0f && m_wantedLevel >= 4 && v.fireCooldown <= 0.0f) {
                    Vec3 muzzle = v.pos + Vec3{0.0f, 1.75f, 0.0f} + fwd * 1.5f;
                    Vec3 aimDir = normalize((m_playerPos + Vec3{0.0f, 0.8f, 0.0f}) - muzzle);
                    fireWeapon(false, muzzle, aimDir, WeaponType::Pistol, true);
                    v.fireCooldown = lerpf(2.2f, 1.15f, static_cast<float>(m_wantedLevel - 3) / 2.0f);
                }
            } else {
                updateBoatPhysics(v, dt, 0.45f, std::sin(m_simTime * 0.4f + static_cast<float>(v.id)) * 0.25f);
            }
            continue;
        }

        // Land Police Cruiser pursuit AI
        ++activeCruisers;

        const float leadTime = clampf(distToPlayer / 45.0f, 0.0f, 1.15f);
        Vec3 targetPos = m_playerPos + m_playerVel * leadTime;

        if (playerOnWater && m_city && m_city->isWater(targetPos.x, targetPos.z)) {
            targetPos = lerp(v.pos, m_playerPos, 0.5f);
        }

        Vec3 toTarget = targetPos - v.pos;
        float desiredYaw = yawFromDirXZ(toTarget.x, toTarget.z);
        float yawErr = wrapAngle(desiredYaw - v.yaw);
        float steer = clampf(-yawErr * 2.1f, -1.0f, 1.0f);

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

            Vec3 waterProbe = v.pos + fwd * 14.0f;
            float probeSurfY = 0.0f;
            bool probeHasRoad = m_city->sampleSupportSurface(waterProbe.x, waterProbe.z, v.pos.y + 1.2f, probeSurfY);
            bool waterAhead = !probeHasRoad && m_city->isWater(waterProbe.x, waterProbe.z) && m_city->getWaterDepth(waterProbe.x, waterProbe.z) > 1.0f;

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

        if (v.aiWaitTimer > 0.0f) {
            v.aiWaitTimer -= dt;
            updateVehiclePhysics(v, dt, -0.85f, -steer, false, false);
        } else {
            if (blockedAhead && std::abs(v.speed) < 1.2f && distToPlayer > 12.0f) {
                v.aiWaitTimer = 0.85f;
            }
            float throttle = (m_wantedLevel >= 4) ? 0.84f : 0.72f;
            if (distToPlayer < 16.0f && m_activeVehicleIdx < 0) {
                throttle = (distToPlayer < 11.0f) ? -0.45f : 0.20f;
            } else if (std::abs(yawErr) > 1.25f && v.speed > 14.0f) {
                throttle = 0.15f;
            }
            const bool boost = (m_wantedLevel >= 5 && distToPlayer > 38.0f && std::abs(yawErr) < 0.30f);
            updateVehiclePhysics(v, dt, throttle, steer, false, boost);
        }

        if (unitHasLOS && m_wantedLevel >= 4 && distToPlayer < 32.0f && v.fireCooldown <= 0.0f) {
            Vec3 muzzle = v.pos + Vec3{0.0f, 1.45f, 0.0f};
            Vec3 aimDir = normalize((m_playerPos + Vec3{0.0f, 1.0f, 0.0f}) - muzzle);
            fireWeapon(false, muzzle, aimDir, WeaponType::Pistol, true);
            v.fireCooldown = lerpf(2.35f, 1.25f, static_cast<float>(m_wantedLevel - 3) / 2.0f);
        }
    }

    // 2. Update Armed Cops on Foot (measured pursuit & fire rate at 3..5 stars)
    for (auto& cop : m_peds) {
        if (!cop.alive || cop.ragdolled || !cop.isCop) continue;
        ++activeFootCops;
        if (cop.shootCooldown > 0.0f) cop.shootCooldown -= dt;

        const float dist = distance(cop.pos, m_playerPos);
        Vec3 eyeA = cop.pos + Vec3{0.0f, 1.55f, 0.0f};
        Vec3 eyeB = m_playerPos + Vec3{0.0f, 1.25f, 0.0f};
        Vec3 toP = eyeB - eyeA;
        float len = toP.length();
        float hitD = 0.0f;
        Vec3 hitN{};
        bool hasLOS = (dist < 56.0f) && !(m_city && len > 1.0f && m_city->raycastBuildings(eyeA, toP / len, len - 0.5f, hitD, hitN));
        if (hasLOS) {
            anyPoliceHasLOS = true;
        }

        Vec2 dirXZ{m_playerPos.x - cop.pos.x, m_playerPos.z - cop.pos.z};
        float lenXZ = dirXZ.length();
        Vec2 moveDir{0.0f, 0.0f};
        float speed = 0.0f;
        if (lenXZ > 1e-3f) {
            dirXZ = dirXZ / lenXZ;
            if (dist > 24.0f || !hasLOS) {
                moveDir = dirXZ;
                speed = 3.85f;
            } else if (dist < 12.0f) {
                moveDir = {-dirXZ.x, -dirXZ.y};
                speed = 2.4f;
            } else {
                float strafeSign = ((cop.id % 2 == 0) ? 1.0f : -1.0f) * std::sin(m_simTime * 0.9f + static_cast<float>(cop.id));
                moveDir = {-dirXZ.y * strafeSign, dirXZ.x * strafeSign};
                speed = 2.1f;
            }
        }

        cop.vel.x = lerpf(cop.vel.x, moveDir.x * speed, clampf(dt * 8.0f, 0.0f, 1.0f));
        cop.vel.z = lerpf(cop.vel.z, moveDir.y * speed, clampf(dt * 8.0f, 0.0f, 1.0f));

        Vec2 nextXZ{cop.pos.x + cop.vel.x * dt, cop.pos.z + cop.vel.z * dt};
        if (m_city) {
            float copSurfY = CityWorld::GROUND_LEVEL;
            if (m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, cop.pos.y, copSurfY)) {
                m_city->resolveCircleCollision(nextXZ, 0.45f, cop.pos.y, 1.8f);
                cop.pos.x = nextXZ.x;
                cop.pos.z = nextXZ.y;
                m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, cop.pos.y, copSurfY);
                cop.pos.y = std::max(0.05f, copSurfY);
            }
        } else {
            cop.pos.x = nextXZ.x;
            cop.pos.z = nextXZ.y;
        }

        cop.yaw = approachAngle(cop.yaw, yawFromDirXZ(m_playerPos.x - cop.pos.x, m_playerPos.z - cop.pos.z), 10.0f * dt);
        float spd = std::sqrt(cop.vel.x * cop.vel.x + cop.vel.z * cop.vel.z);
        cop.strideAmp = lerpf(cop.strideAmp, clampf(spd / 2.6f, 0.0f, 1.4f), clampf(dt * 9.0f, 0.0f, 1.0f));
        if (spd > 0.2f) {
            cop.walkPhase += spd * dt * 2.55f;
            if (cop.walkPhase > TWO_PI * 100.0f) cop.walkPhase -= TWO_PI * 100.0f;
        }

        if (hasLOS && dist < 42.0f && cop.shootCooldown <= 0.0f) {
            Vec3 muzzle = cop.pos + Vec3{0.0f, 1.35f, 0.0f} + forwardFromYaw(cop.yaw) * 0.55f;
            Vec3 aimDir = normalize(eyeB - muzzle);
            WeaponType wt = (m_wantedLevel >= 5) ? WeaponType::AssaultRifle : WeaponType::Pistol;
            fireWeapon(false, muzzle, aimDir, wt, true);
            cop.shootCooldown = lerpf(2.25f, 1.05f, static_cast<float>(std::max(0, m_wantedLevel - 3)) / 2.0f) + randRange(0.15f, 0.55f);
        }
    }

    // 3. Measured Escalating Reinforcements at 3..5 Stars
    m_policeSpawnTimer -= dt;
    if (m_policeSpawnTimer <= 0.0f) {
        m_policeSpawnTimer = lerpf(8.5f, 4.5f, static_cast<float>(std::max(0, m_wantedLevel - 3)) / 2.0f);

        const int desiredCruisers = std::min(6, std::max(2, (m_wantedLevel - 2) * 2));
        const int desiredFootCops = std::min(8, std::max(3, (m_wantedLevel - 2) * 2 + 1));
        const int desiredPatrolBoats = playerOnWater ? std::min(3, std::max(1, m_wantedLevel - 2)) : 1;

        int nearbyCruisers = 0;
        for (const auto& v : m_vehicles) {
            if (v.isPolice && !v.isBoat && !v.wrecked && !v.playerControlled && distanceXZ(v.pos, m_playerPos) < 220.0f) {
                ++nearbyCruisers;
            }
        }

        if (nearbyCruisers < desiredCruisers && m_city && !m_city->roadNodes().empty() && !playerOnWater) {
            const auto& nodes = m_city->roadNodes();
            int chosenNode = -1;
            for (int tries = 0; tries < 24; ++tries) {
                int idx = randInt(0, static_cast<int>(nodes.size()) - 1);
                float d = (nodes[static_cast<size_t>(idx)].pos - Vec2{m_playerPos.x, m_playerPos.z}).length();
                if (d > 75.0f && d < 175.0f) {
                    chosenNode = idx;
                    break;
                }
            }
            if (chosenNode >= 0) {
                const Vec2& p = nodes[static_cast<size_t>(chosenNode)].pos;
                float gy = std::max(0.10f, m_city->getGroundHeight(p.x, p.y));
                if (activeCruisers >= 12 || m_vehicles.size() >= 118) {
                    int farIdx = -1;
                    float farD = 0.0f;
                    for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
                        const auto& v = m_vehicles[static_cast<size_t>(i)];
                        if (v.isPolice && !v.isBoat && !v.playerControlled && !v.wrecked) {
                            float d = distanceXZ(v.pos, m_playerPos);
                            if (d > farD) { farD = d; farIdx = i; }
                        }
                    }
                    if (farIdx >= 0 && farD > 190.0f) {
                        auto& v = m_vehicles[static_cast<size_t>(farIdx)];
                        v.pos = {p.x, gy, p.y};
                        v.prevPos = v.pos;
                        v.vel = {0.0f, 0.0f, 0.0f};
                        v.yaw = yawFromDirXZ(m_playerPos.x - p.x, m_playerPos.z - p.y);
                        v.prevYaw = v.yaw;
                        v.health = getVehicleProfile(MeshID::PoliceCarBody).maxHealth;
                        v.sirenOn = true;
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
                    pc.health = getVehicleProfile(MeshID::PoliceCarBody).maxHealth;
                    pc.isPolice = true;
                    pc.sirenOn = true;
                    pc.occupiedByAI = true;
                    m_vehicles.push_back(pc);
                }
            }
        }

        if (activeFootCops < desiredFootCops && m_city && !playerOnWater && m_peds.size() < 1020) {
            for (int tries = 0; tries < 20; ++tries) {
                float ang = randRange(0.0f, TWO_PI);
                float dist = randRange(42.0f, 82.0f);
                Vec2 sxz{m_playerPos.x + std::cos(ang) * dist, m_playerPos.z + std::sin(ang) * dist};
                if (!m_city->isWater(sxz.x, sxz.y)) {
                    float cgy = std::max(0.10f, m_city->getGroundHeight(sxz.x, sxz.y));
                    m_city->resolveCircleCollision(sxz, 0.6f, cgy, 1.8f);
                    Pedestrian cop{};
                    cop.id = g_aux.nextEntityId++;
                    cop.pos = {sxz.x, std::max(0.10f, m_city->getGroundHeight(sxz.x, sxz.y)), sxz.y};
                    cop.prevPos = cop.pos;
                    cop.yaw = yawFromDirXZ(m_playerPos.x - sxz.x, m_playerPos.z - sxz.y);
                    cop.prevYaw = cop.yaw;
                    cop.alive = true;
                    configurePedAppearance(cop, true);
                    cop.health = 105.0f + static_cast<float>(m_wantedLevel) * 10.0f;
                    m_peds.push_back(cop);
                    break;
                }
            }
        }

        if (playerOnWater && activePatrolBoats < desiredPatrolBoats && m_city && m_vehicles.size() < 140) {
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

    // 4. Line-of-Sight Evasion Timer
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
    if (m_flamethrowerAudioCooldown > 0.0f) m_flamethrowerAudioCooldown = std::max(0.0f, m_flamethrowerAudioCooldown - dt);
    if (m_flamethrowerLightTimer > 0.0f) m_flamethrowerLightTimer = std::max(0.0f, m_flamethrowerLightTimer - dt);
    m_recoilPitch = lerpf(m_recoilPitch, 0.0f, clampf(dt * 11.0f, 0.0f, 1.0f));

    auto selectWeapon = [&](WeaponType wt) {
        if (m_weapon != wt) {
            m_weapon = wt;
            m_reloadTimer = 0.0f;
            m_fireTimer = 0.15f;
            m_hud.statusBanner = std::string("Equipped: ") + kWeapons[static_cast<int>(wt)].name;
            m_bannerTimer = 1.6f;
        }
    };
    if (!m_debugFlyMode) {
        if (input.wasPressed('1')) selectWeapon(WeaponType::Pistol);
        if (input.wasPressed('2')) selectWeapon(WeaponType::AssaultRifle);
        if (input.wasPressed('3')) selectWeapon(WeaponType::Shotgun);
        if (input.wasPressed('4')) selectWeapon(WeaponType::RocketLauncher);
        if (input.wasPressed('5')) selectWeapon(WeaponType::LaserGun);
        if (input.wasPressed('6')) {
            if (m_hasFlamethrower) {
                selectWeapon(WeaponType::Flamethrower);
            } else {
                m_hud.statusBanner = "FLAMETHROWER LOCKED INSIDE THE HAUNTED PYRAMID (WESTERN DESERT ISLAND)!";
                m_bannerTimer = 3.2f;
            }
        }
        if (std::abs(input.mouseWheel()) > 0.1f) {
            const int numSlots = m_hasFlamethrower ? 6 : 5;
            int idx = static_cast<int>(m_weapon);
            idx = (idx + (input.mouseWheel() > 0.0f ? (numSlots - 1) : 1)) % numSlots;
            selectWeapon(static_cast<WeaponType>(idx));
        }
    }

    // Decay active laser beams
    for (size_t bi = 0; bi < m_laserBeams.size(); ) {
        m_laserBeams[bi].timer -= dt;
        if (m_laserBeams[bi].timer <= 0.0f) {
            m_laserBeams[bi] = m_laserBeams.back();
            m_laserBeams.pop_back();
        } else {
            ++bi;
        }
    }

    const int wIdx = static_cast<int>(m_weapon);
    const WeaponSpec& spec = kWeapons[wIdx];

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

    const bool inHeavyWeaponVeh = (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) &&
        (m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isTank ||
         m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isJet ||
         m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isHeli ||
         m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isDragon);
    const bool aiming = !m_debugFlyMode && (m_activeVehicleIdx < 0) && !g_aux.playerSwimming && input.mouseDown(1);
    m_hud.aiming = aiming;

    const bool triggerDown = input.mouseDown(0);
    const bool triggerPressed = input.mousePressed(0) || (triggerDown && !g_aux.prevMouse0);
    g_aux.prevMouse0 = triggerDown;

    const bool wantsFire = !m_debugFlyMode && !inHeavyWeaponVeh && (spec.fullAuto ? triggerDown : triggerPressed);
    if (wantsFire && !g_aux.playerSwimming && m_reloadTimer <= 0.0f && m_fireTimer <= 0.0f) {
        if (m_magAmmo[wIdx] <= 0) {
            if (m_reserveAmmo[wIdx] > 0) {
                m_reloadTimer = spec.reloadTime;
            }
        } else {
            Vec3 aimOrigin = m_camera.position + m_camera.forward * (m_camera.firstPerson ? 0.35f : 1.8f);
            float aimDist = std::max(spec.range, 320.0f);
            if (m_city) {
                float bd = 0.0f;
                Vec3 bn{};
                if (m_city->raycastBuildings(aimOrigin, m_camera.forward, aimDist, bd, bn)) {
                    aimDist = bd;
                }
            }
            {
                float kt = 0.0f;
                bool kWeak = false;
                if (rayHitKaiju(aimOrigin, m_camera.forward, aimDist, kt, kWeak)) {
                    aimDist = kt;
                }
                float st = 0.0f;
                if (rayHitGhostShip(aimOrigin, m_camera.forward, aimDist, st)) {
                    aimDist = st;
                }
                float wdt = 0.0f;
                int wdIdx = -1;
                if (rayHitWildDragon(aimOrigin, m_camera.forward, aimDist, wdt, wdIdx)) {
                    aimDist = wdt;
                }
                float lbt = 0.0f;
                bool lbWeak = false;
                if (rayHitLavaMonster(aimOrigin, m_camera.forward, aimDist, lbt, lbWeak)) {
                    aimDist = lbt;
                }
                for (const auto& ml : m_lavaBoss.minis) {
                    if (!ml.alive) continue;
                    float mt = 0.0f;
                    if (rayCylinderHit(aimOrigin, m_camera.forward, ml.pos, 0.95f * ml.scale, 1.95f * ml.scale, aimDist, mt)) {
                        aimDist = mt;
                    }
                }
                for (const auto& gp : m_ghostRaid.pirates) {
                    if (!gp.spawned || !gp.alive) continue;
                    float gt = 0.0f;
                    if (rayCylinderHit(aimOrigin, m_camera.forward, gp.pos, 0.65f, 1.95f * gp.heightScale, aimDist, gt)) {
                        aimDist = gt;
                    }
                }
            }
            for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
                if (i == m_activeVehicleIdx) continue;
                const Vehicle& v = m_vehicles[static_cast<size_t>(i)];
                float rad = v.isBoat ? 2.4f : getVehicleProfile(v.bodyMesh).collisionRadius;
                float ht  = v.isBoat ? 1.9f : getVehicleProfile(v.bodyMesh).bodyHeight;
                float t = 0.0f;
                if (rayCylinderHit(aimOrigin, m_camera.forward, v.pos, rad, ht, aimDist, t)) {
                    aimDist = t;
                }
            }
            for (const auto& p : m_peds) {
                if (!p.alive || p.inAmbulance) continue;
                float t = 0.0f;
                if (rayCylinderHit(aimOrigin, m_camera.forward, p.pos, 0.52f, 1.82f * p.heightScale, aimDist, t)) {
                    aimDist = t;
                }
            }
            if (m_zooRescueActive) {
                for (const auto& ea : m_escapedAnimals) {
                    if (ea.captured) continue;
                    float t = 0.0f;
                    if (rayCylinderHit(aimOrigin, m_camera.forward, ea.pos, 2.2f, 2.8f * ea.scale, aimDist, t)) {
                        aimDist = t;
                    }
                }
            }
            Vec3 aimPoint = aimOrigin + m_camera.forward * aimDist;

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

            fireWeapon(true, m_muzzleWorldPos, shotDir, m_weapon);
            --m_magAmmo[wIdx];
            m_fireTimer = spec.fireInterval;
            m_recoilPitch = std::min(0.22f, m_recoilPitch + spec.recoilKick * (aiming ? 0.68f : 1.0f));
            m_muzzleFlashTimer = 0.068f;

            if (m_magAmmo[wIdx] == 0 && m_reserveAmmo[wIdx] > 0) {
                m_reloadTimer = spec.reloadTime;
            }

            g_aux.lastThreatPos = m_playerPos;
            g_aux.threatTimer = 4.5f;
            addWantedHeat(0.05f, "DISCHARGING FIREARM");
        }
    }

    // Step Active Projectiles (Swept-Segment Hit Detection + Visible Tracers)
    const bool cityAttackActive = isCityAttackActive();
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

        if (m_city) {
            float bt = 0.0f;
            Vec3 bn{};
            if (m_city->raycastBuildings(proj.prevPos, stepDir, bestT, bt, bn)) {
                bestT = bt;
                hitKind = 1;
                hitNormal = bn;
            }
        }

        float endY = proj.prevPos.y + step.y;
        float endX = proj.prevPos.x + step.x;
        float endZ = proj.prevPos.z + step.z;
        float surfH = CityWorld::GROUND_LEVEL;
        Vec3 surfN{0.0f, 1.0f, 0.0f};
        if (m_city) {
            if (!m_city->sampleSupportSurface(endX, endZ, proj.prevPos.y, surfH, &surfN)) {
                surfH = sampleOceanWaveHeight(endX, endZ, m_simTime);
                surfN = {0.0f, 1.0f, 0.0f};
            }
        }
        if (endY <= surfH && proj.prevPos.y > surfH) {
            float frac = clampf((proj.prevPos.y - surfH) / std::max(0.001f, proj.prevPos.y - endY), 0.0f, 1.0f);
            if (frac * stepLen < bestT) {
                bestT = frac * stepLen;
                hitKind = 1;
                hitNormal = surfN;
            }
        }

        {
            const float segMinX = std::min(proj.prevPos.x, endX);
            const float segMaxX = std::max(proj.prevPos.x, endX);
            const float segMinZ = std::min(proj.prevPos.z, endZ);
            const float segMaxZ = std::max(proj.prevPos.z, endZ);

            m_vehGrid.query(segMinX - 6.0f, segMinZ - 6.0f, segMaxX + 6.0f, segMaxZ + 6.0f, [&](int32_t vi) {
                if (vi < 0 || static_cast<size_t>(vi) >= m_vehicles.size()) return;
                if (proj.fromPlayer && vi == m_activeVehicleIdx) return;
                const Vehicle& v = m_vehicles[static_cast<size_t>(vi)];
                if (proj.fromPolice && v.isPolice) return;
                if (proj.fromPolice && cityAttackActive && v.playerControlled) return;
                float vt = 0.0f;
                float rad = v.isBoat ? 2.4f : getVehicleProfile(v.bodyMesh).collisionRadius;
                float ht  = v.isBoat ? 1.9f : getVehicleProfile(v.bodyMesh).bodyHeight;
                if (rayCylinderHit(proj.prevPos, stepDir, v.pos, rad, ht, bestT, vt)) {
                    bestT = vt;
                    hitKind = 2;
                    hitIdx = vi;
                    hitNormal = normalize((proj.prevPos + stepDir * vt) - (v.pos + Vec3{0.0f, ht * 0.5f, 0.0f}));
                }
            });

            m_pedGrid.query(segMinX - 1.5f, segMinZ - 1.5f, segMaxX + 1.5f, segMaxZ + 1.5f, [&](int32_t pi) {
                if (pi < 0 || static_cast<size_t>(pi) >= m_peds.size()) return;
                const Pedestrian& ped = m_peds[static_cast<size_t>(pi)];
                if (!ped.alive) return;
                if (!proj.fromPlayer && (ped.isCop || ped.isGuard)) return;
                if (proj.fromPolice && cityAttackActive) return;
                float pt = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, ped.pos, 0.54f, 1.85f * ped.heightScale, bestT, pt)) {
                    bestT = pt;
                    hitKind = 3;
                    hitIdx = pi;
                    hitNormal = -stepDir;
                }
            });
        }

        if (!proj.fromPlayer && !(proj.fromPolice && cityAttackActive)) {
            float pt = 0.0f;
            if (rayCylinderHit(proj.prevPos, stepDir, m_playerPos, 0.55f, 1.82f, bestT, pt)) {
                bestT = pt;
                hitKind = 4;
                hitNormal = -stepDir;
            }
        }

        // Humane Tranq Capture hit detection for Escaped Zoo Animals (never harms them!)
        if (m_zooRescueActive && proj.fromPlayer) {
            for (int eaIdx = 0; eaIdx < static_cast<int>(m_escapedAnimals.size()); ++eaIdx) {
                const EscapedZooAnimal& ea = m_escapedAnimals[static_cast<size_t>(eaIdx)];
                if (ea.captured) continue;
                float eat = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, ea.pos, 2.2f, 2.8f * ea.scale, bestT, eat)) {
                    bestT = eat;
                    hitKind = 5;
                    hitIdx = eaIdx;
                    hitNormal = -stepDir;
                }
            }
        }

        // Combat hit detection against risen Graveyard Zombies!
        if (proj.fromPlayer && !m_zombies.empty()) {
            for (int zi = 0; zi < static_cast<int>(m_zombies.size()); ++zi) {
                const GraveyardZombie& z = m_zombies[static_cast<size_t>(zi)];
                if (z.state != 1 && z.state != 2) continue;
                float zt = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, z.pos, 0.65f, 1.85f * z.heightScale, bestT, zt)) {
                    bestT = zt;
                    hitKind = 6;
                    hitIdx = zi;
                    hitNormal = -stepDir;
                }
            }
        }

        // Boss & Raid combat hit detection (Player full damage + Police tiny chip damage!)
        bool hitKaijuWeakspot = false;
        if (proj.fromPlayer || proj.fromPolice) {
            float kt = 0.0f;
            bool kWeak = false;
            if (rayHitKaiju(proj.prevPos, stepDir, bestT, kt, kWeak)) {
                bestT = kt;
                hitKind = 7;
                hitKaijuWeakspot = kWeak;
                hitNormal = -stepDir;
            }
            for (int gi = 0; gi < static_cast<int>(m_ghostRaid.pirates.size()); ++gi) {
                const GhostPirate& gp = m_ghostRaid.pirates[static_cast<size_t>(gi)];
                if (!gp.spawned || !gp.alive) continue;
                float gt = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, gp.pos, 0.68f, 1.95f * gp.heightScale, bestT, gt)) {
                    bestT = gt;
                    hitKind = 8;
                    hitIdx = gi;
                    hitNormal = -stepDir;
                }
            }
            float st = 0.0f;
            if (rayHitGhostShip(proj.prevPos, stepDir, bestT, st)) {
                bestT = st;
                hitKind = 9;
                hitNormal = -stepDir;
            }
            if (proj.fromPlayer) {
                float wdt = 0.0f;
                int wdIdx = -1;
                if (rayHitWildDragon(proj.prevPos, stepDir, bestT, wdt, wdIdx)) {
                    bestT = wdt;
                    hitKind = 10;
                    hitIdx = wdIdx;
                    hitNormal = -stepDir;
                }
            }
            bool hitLavaWeak = false;
            {
                float lbt = 0.0f;
                bool lbWeak = false;
                if (rayHitLavaMonster(proj.prevPos, stepDir, bestT, lbt, lbWeak)) {
                    bestT = lbt;
                    hitKind = 11;
                    hitLavaWeak = lbWeak;
                    hitNormal = -stepDir;
                }
            }
            for (int mi = 0; mi < static_cast<int>(m_lavaBoss.minis.size()); ++mi) {
                const auto& ml = m_lavaBoss.minis[static_cast<size_t>(mi)];
                if (!ml.alive) continue;
                float mt = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, ml.pos, 0.95f * ml.scale, 1.95f * ml.scale, bestT, mt)) {
                    bestT = mt;
                    hitKind = 12;
                    hitIdx = mi;
                    hitNormal = -stepDir;
                }
            }
            bool hitMummyWeak = false;
            {
                float mumT = 0.0f;
                bool mWeak = false;
                if (rayHitMummy(proj.prevPos, stepDir, bestT, mumT, mWeak)) {
                    bestT = mumT;
                    hitKind = 13;
                    hitMummyWeak = mWeak;
                    hitNormal = -stepDir;
                }
            }
            for (int ski = 0; ski < static_cast<int>(m_pyramid.skeletons.size()); ++ski) {
                const auto& sk = m_pyramid.skeletons[static_cast<size_t>(ski)];
                if (!sk.alive) continue;
                float skt = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, sk.pos, 0.68f * sk.scale, 1.92f * sk.scale, bestT, skt)) {
                    bestT = skt;
                    hitKind = 14;
                    hitIdx = ski;
                    hitNormal = -stepDir;
                }
            }
            bool hitSnowWeak = false;
            {
                float snt = 0.0f;
                bool sWeak = false;
                if (rayHitSnowMonster(proj.prevPos, stepDir, bestT, snt, sWeak)) {
                    bestT = snt;
                    hitKind = 15;
                    hitSnowWeak = sWeak;
                    hitNormal = -stepDir;
                }
            }
            for (int smi = 0; smi < static_cast<int>(m_snowBoss.snowmen.size()); ++smi) {
                const auto& sm = m_snowBoss.snowmen[static_cast<size_t>(smi)];
                if (!sm.alive) continue;
                float smt = 0.0f;
                if (rayCylinderHit(proj.prevPos, stepDir, sm.pos, 0.72f * sm.scale, 2.05f * sm.scale, bestT, smt)) {
                    bestT = smt;
                    hitKind = 16;
                    hitIdx = smi;
                    hitNormal = -stepDir;
                }
            }

            if (hitKind == 15) {
                Vec3 hitPos = proj.prevPos + stepDir * bestT;
                if (proj.fromPlayer) {
                    const bool isExpl = (proj.kind >= 1 && proj.kind <= 6);
                    const float critMul = hitSnowWeak ? 1.55f : 1.0f;
                    // Flamethrower deals extra 1.85x fiery melt damage to the Snow Monster!
                    const float yDmg = (proj.kind == 7)
                        ? (proj.damage * 1.85f)
                        : ((isExpl ? std::max(proj.damage * 2.4f, 480.0f) : std::max(proj.damage * 2.2f, 55.0f)) * critMul);
                    damageSnowMonster(yDmg, hitPos, true);
                    if (isExpl) spawnExplosion(hitPos, 1.25f, true);
                } else {
                    damageSnowMonster(5.0f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 16 && hitIdx >= 0 && hitIdx < static_cast<int>(m_snowBoss.snowmen.size())) {
                Vec3 hitPos = proj.prevPos + stepDir * bestT;
                if (proj.fromPlayer) {
                    const bool isExpl = (proj.kind >= 1 && proj.kind <= 6);
                    const float smDmg = (proj.kind == 7) ? (proj.damage * 1.95f)
                                      : (isExpl ? std::max(proj.damage * 2.0f, 180.0f) : proj.damage * 1.25f);
                    damageEvilSnowman(hitIdx, smDmg, hitPos, true);
                    if (isExpl) spawnExplosion(hitPos, 0.95f, true);
                } else {
                    damageEvilSnowman(hitIdx, 3.5f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }

            if (hitKind == 13) {
                Vec3 hitPos = proj.prevPos + stepDir * bestT;
                if (proj.fromPlayer) {
                    const float critMul = hitMummyWeak ? 1.5f : 1.0f;
                    const float mDmg = (proj.kind == 7)
                        ? (proj.damage * 1.45f)
                        : (((proj.kind >= 1 && proj.kind <= 6) ? std::max(proj.damage * 2.2f, 360.0f) : std::max(proj.damage * 1.8f, 44.0f)) * critMul);
                    damageMummy(mDmg, hitPos, true);
                    if (proj.kind >= 1 && proj.kind <= 6) spawnExplosion(hitPos, 1.15f, true);
                } else {
                    damageMummy(4.5f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 14 && hitIdx >= 0 && hitIdx < static_cast<int>(m_pyramid.skeletons.size())) {
                Vec3 hitPos = proj.prevPos + stepDir * bestT;
                if (proj.fromPlayer) {
                    const float sDmg = (proj.kind == 7) ? (proj.damage * 1.65f)
                                     : ((proj.kind >= 1 && proj.kind <= 6) ? std::max(proj.damage * 1.8f, 150.0f) : proj.damage * 1.25f);
                    damageSkeleton(hitIdx, sDmg, hitPos, true);
                    if (proj.kind >= 1 && proj.kind <= 6) spawnExplosion(hitPos, 0.95f, true);
                } else {
                    damageSkeleton(hitIdx, 3.5f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }

            if (hitKind == 11) {
                Vec3 hitPos = proj.prevPos + stepDir * bestT;
                if (proj.fromPlayer) {
                    const bool isExpl = (proj.kind >= 1 && proj.kind <= 6);
                    const float critMul = hitLavaWeak ? 1.6f : 1.0f;
                    const float lDmg = (isExpl ? std::max(proj.damage * 2.4f, 460.0f) : ((proj.kind == 7) ? proj.damage * 1.4f : std::max(proj.damage * 2.2f, 55.0f))) * critMul;
                    damageLavaMonster(lDmg, hitPos, true);
                    if (isExpl) spawnExplosion(hitPos, 1.25f, true);
                } else {
                    damageLavaMonster(5.0f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 12 && hitIdx >= 0 && hitIdx < static_cast<int>(m_lavaBoss.minis.size())) {
                Vec3 hitPos = proj.prevPos + stepDir * bestT;
                if (proj.fromPlayer) {
                    const bool isExpl = (proj.kind >= 1 && proj.kind <= 6);
                    damageMiniLavaMonster(hitIdx, isExpl ? std::max(proj.damage * 2.0f, 180.0f) : proj.damage * 1.25f, hitPos, true);
                    if (isExpl) spawnExplosion(hitPos, 1.05f, true);
                } else {
                    damageMiniLavaMonster(hitIdx, 3.5f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
        }

        if (hitKind != 0) {
            Vec3 hitPos = proj.prevPos + stepDir * bestT;
            const bool isExpl = (proj.kind >= 1 && proj.kind <= 6);
            if (hitKind == 10 && hitIdx >= 0 && hitIdx < static_cast<int>(m_wildDragons.size())) {
                const float dDmg = isExpl ? std::max(proj.damage * 2.2f, 380.0f) : ((proj.kind == 7) ? proj.damage * 1.3f : std::max(proj.damage * 1.9f, 48.0f));
                damageWildDragon(hitIdx, dDmg, hitPos, true);
                if (isExpl) spawnExplosion(hitPos, 1.20f, true);
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 9) {
                if (proj.fromPlayer) {
                    const float sDmg = isExpl ? std::max(proj.damage * 2.2f, 420.0f) : ((proj.kind == 7) ? proj.damage * 1.4f : std::max(proj.damage * 1.8f, 45.0f));
                    damageGhostShip(sDmg, hitPos, true);
                    if (isExpl) spawnExplosion(hitPos, (proj.kind == 4) ? 1.45f : 1.10f, true);
                } else {
                    damageGhostShip(4.0f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 8 && hitIdx >= 0 && hitIdx < static_cast<int>(m_ghostRaid.pirates.size())) {
                if (proj.fromPlayer) {
                    damageGhostPirate(hitIdx, proj.damage * 1.25f, hitPos, true);
                    if (isExpl) spawnExplosion(hitPos, 1.05f, true);
                } else {
                    damageGhostPirate(hitIdx, 3.5f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 7) {
                if (proj.fromPlayer) {
                    const float critMul = hitKaijuWeakspot ? 1.75f : 1.0f;
                    const float baseDmg = isExpl
                        ? std::max(proj.damage * 2.4f, 480.0f)
                        : ((proj.kind == 7) ? proj.damage * 1.4f : std::max(proj.damage * 2.2f, 55.0f));
                    damageKaiju(baseDmg * critMul, hitPos, true);
                    if (isExpl) {
                        spawnExplosion(hitPos, (proj.kind == 4) ? 1.55f : 1.15f, true);
                    } else {
                        for (int sp = 0; sp < 6; ++sp) {
                            spawnParticle(hitPos, hitNormal * randRange(4.0f, 12.0f) + Vec3{randRange(-3.5f, 3.5f), randRange(1.0f, 6.0f), randRange(-3.5f, 3.5f)},
                                          hitKaijuWeakspot ? Vec4{1.00f, 0.92f, 0.25f, 1.0f} : Vec4{0.18f, 0.94f, 1.00f, 1.0f},
                                          randRange(0.32f, 0.65f), 0.40f, 1.0f);
                        }
                    }
                } else {
                    damageKaiju(5.0f, hitPos, false);
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 6 && hitIdx >= 0 && hitIdx < static_cast<int>(m_zombies.size())) {
                GraveyardZombie& z = m_zombies[static_cast<size_t>(hitIdx)];
                if (z.state == 1 || z.state == 2) {
                    m_hud.hitMarkerTimer = 0.18f;
                    z.health -= proj.damage;
                    for (int k = 0; k < 10; ++k) {
                        spawnParticle(
                            hitPos,
                            {randRange(-3.2f, 3.2f), randRange(1.0f, 4.0f), randRange(-3.2f, 3.2f)},
                            {0.25f, 0.72f, 0.28f, 0.95f},
                            randRange(0.10f, 0.22f),
                            randRange(0.30f, 0.65f),
                            0.0f
                        );
                    }
                    if (z.health <= 0.0f) {
                        z.state = 3; // Ignites & burns away into ash!
                        z.burnProgress = 0.0f;
                        m_playerCash += 150;
                        m_hud.score += 200;
                        m_hud.statusBanner = "UNDEAD BANISHED! +$150";
                        m_bannerTimer = 2.0f;
                    }
                }
            } else if (hitKind == 5 && hitIdx >= 0 && hitIdx < static_cast<int>(m_escapedAnimals.size())) {
                EscapedZooAnimal& ea = m_escapedAnimals[static_cast<size_t>(hitIdx)];
                if (!ea.captured) {
                    m_hud.hitMarkerTimer = 0.18f;
                    if (ea.stunTimer > 0.0f) {
                        // Already tranquilized -> instant humane net capture!
                        ea.captured = true;
                        ++m_zooRescueCaptured;
                        m_zooRescueTimer += 45.0f;
                        m_playerCash += 2000;
                        m_zooRescueEarnings += 2000;
                        m_hud.score += 1500;
                        for (int k = 0; k < 30; ++k) {
                            spawnParticle(
                                ea.pos + Vec3{randRange(-0.8f, 0.8f), randRange(0.6f, 2.0f), randRange(-0.8f, 0.8f)},
                                {randRange(-5.0f, 5.0f), randRange(2.8f, 8.0f), randRange(-5.0f, 5.0f)},
                                {0.9f, 9.5f, 3.8f, 1.0f},
                                randRange(0.16f, 0.34f),
                                randRange(0.55f, 1.20f),
                                1.0f
                            );
                        }
                        if (m_audio) m_audio->playImpact(1.0f);
                        const int totalAnimals = static_cast<int>(m_escapedAnimals.size());
                        if (m_zooRescueCaptured >= totalAnimals) {
                            m_playerCash += 3000;
                            m_zooRescueEarnings += 3000;
                            m_hud.score += 3000;
                            m_escapedAnimals.clear();
                            m_zooRescueActive = false;
                            m_hud.statusBanner = "ALL 6 ZOO ANIMALS SAFELY RETURNED! +$15,000 TOTAL!";
                            m_bannerTimer = 5.5f;
                        } else {
                            m_hud.statusBanner = "CAPTURED " + ea.label + "! +$2,000  +45s  (" +
                                                 std::to_string(m_zooRescueCaptured) + "/" + std::to_string(totalAnimals) + ")";
                            m_bannerTimer = 3.2f;
                        }
                    } else {
                        // Tranquilized & dizzy — zero harm!
                        ea.stunTimer = 12.0f;
                        for (int k = 0; k < 22; ++k) {
                            spawnParticle(
                                ea.pos + Vec3{randRange(-0.7f, 0.7f), randRange(0.7f, 2.0f), randRange(-0.7f, 0.7f)},
                                {randRange(-3.2f, 3.2f), randRange(1.8f, 5.2f), randRange(-3.2f, 3.2f)},
                                {0.25f, 7.5f, 10.0f, 1.0f},
                                randRange(0.14f, 0.28f),
                                randRange(0.45f, 0.95f),
                                1.0f
                            );
                        }
                        if (m_audio) m_audio->playImpact(0.70f);
                        m_hud.statusBanner = "TRANQUILIZED " + ea.label + " - PRESS [E] NEARBY TO CAPTURE!";
                        m_bannerTimer = 3.5f;
                    }
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (isExpl) {
                // Explosive RPG rocket (1), 120mm tank shell (2), jet AGM missile (3), 500lb heli bomb (4), Dragon Fireball (5), or Water Dragon Lightning Bolt (6)!
                float blastScale = (proj.kind == 1) ? 1.30f : ((proj.kind == 2) ? 1.48f : ((proj.kind == 3) ? 1.45f : ((proj.kind == 5 || proj.kind == 6) ? 1.70f : 1.72f)));
                spawnExplosion(hitPos + hitNormal * 0.35f, blastScale, proj.fromPlayer);
                if (proj.kind == 6) {
                    // Electric cyan-white lightning burst & thunderclap on impact!
                    if (m_audio) m_audio->playThunder(1.15f);
                    for (int s = 0; s < 22; ++s) {
                        Vec3 spDir = normalize(Vec3{randRange(-1.0f, 1.0f), randRange(0.1f, 1.2f), randRange(-1.0f, 1.0f)});
                        spawnParticle(
                            hitPos + hitNormal * 0.5f,
                            spDir * randRange(8.0f, 26.0f),
                            Vec4{5.5f, 13.0f, 16.0f, 1.0f},
                            randRange(0.55f, 1.45f),
                            randRange(0.22f, 0.52f),
                            1.0f
                        );
                    }
                }
                if (hitKind == 2 && hitIdx >= 0) {
                    Vehicle& v = m_vehicles[static_cast<size_t>(hitIdx)];
                    v.health -= proj.damage;
                    if (v.health <= 0.0f && !v.wrecked) {
                        v.wrecked = true;
                        v.occupiedByAI = false;
                        v.sirenOn = false;
                        if (proj.fromPlayer) {
                            m_hud.score += v.isPolice ? 250 : 125;
                            addWantedHeat(v.isPolice ? 1.1f : 0.6f, "VEHICLE OBLITERATED");
                        }
                    }
                }
                m_projectiles[i] = m_projectiles.back();
                m_projectiles.pop_back();
                continue;
            }
            if (hitKind == 1) {
                // Bullets can also knock over nearby street props (hydrants, mailboxes, lamps, traffic lights!)
                if (proj.fromPlayer) {
                    smashPropsAlongMotion(hitPos, stepDir * 14.0f, 1.35f, false, true);
                    // Shooting at the Police Station triggers the full Precinct Swarm!
                    if (m_city && m_city->policeStation().valid) {
                        const auto& ps = m_city->policeStation();
                        if (std::abs(hitPos.x - ps.center.x) <= ps.halfW + 3.5f &&
                            std::abs(hitPos.z - ps.center.z) <= ps.halfD + 3.5f &&
                            hitPos.y >= ps.padY - 1.0f && hitPos.y <= ps.padY + 18.0f) {
                            triggerPoliceStationSwarm("SHOTS FIRED AT POLICE HQ!");
                        }
                    }
                    // Shooting near a Bee Hive bursts it into an angry pursuing swarm!
                    for (auto& bh : m_beeHives) {
                        if (bh.intact && distance(hitPos, bh.hiveCenter) < 2.2f) {
                            bh.angry = true;
                            bh.swarmTimer = 20.0f;
                            bh.shakeTimer = 2.5f;
                            bh.swarmPos = bh.hiveCenter;
                            m_hud.statusBanner = "YOU SHOT A BEE HIVE! ANGRY BEES SWARMING!";
                            m_bannerTimer = 3.8f;
                        }
                    }
                }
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
                if (waterHit) {
                    if (m_pendingOceanImpulses.size() < 16) {
                        m_pendingOceanImpulses.push_back(GpuOceanInteractor{
                            Vec4(hitPos.x, hitPos.y, hitPos.z, 1.25f),
                            Vec4(0.0f, -4.0f, 0.0f, -0.55f)
                        });
                    }
                } else {
                    Vec3 upRef = (std::abs(hitNormal.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                    float bSize = randRange(0.26f, 0.40f);
                    spawnDynamicDecal(
                        DecalType::BulletImpact, hitPos, hitNormal, upRef,
                        bSize, 0.55f, bSize,
                        {0.08f, 0.08f, 0.09f, 0.92f}, 0.85f, 0.95f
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
                    if (v.isPolice) {
                        addWantedHeat(0.32f, "ATTACKED POLICE VEHICLE");
                        if (m_city && m_city->policeStation().valid && distance(v.pos, m_city->policeStation().center) < 58.0f) {
                            triggerPoliceStationSwarm("ATTACKED POLICE HQ UNITS!");
                        }
                    } else {
                        addWantedHeat(0.08f, "PROPERTY DESTRUCTION");
                    }
                }
                if (v.health <= 0.0f && !v.wrecked) {
                    v.wrecked = true;
                    v.occupiedByAI = false;
                    v.sirenOn = false;
                    if (proj.fromPlayer) {
                        int bonus = (v.isPolice && v.isHeli) ? 1500 : (v.isPolice ? 150 : 75);
                        m_hud.score += bonus;
                        if (v.isPolice && v.isHeli) {
                            m_hud.statusBanner = "POLICE PURSUIT HELICOPTER SHOT DOWN!  +1500 SCORE";
                            m_bannerTimer = 4.0f;
                        }
                        addWantedHeat(v.isPolice ? 0.95f : 0.55f, "VEHICLE DESTROYED");
                    }
                    spawnExplosion(v.pos + Vec3{0.0f, 0.95f, 0.0f});
                }
            } else if (hitKind == 3 && hitIdx >= 0) {
                Pedestrian& ped = m_peds[static_cast<size_t>(hitIdx)];
                ped.health -= proj.damage;
                ped.panicked = true;
                for (int s = 0; s < 5; ++s) {
                    spawnParticle(
                        hitPos,
                        {randRange(-2.2f, 2.2f), randRange(0.8f, 2.8f), randRange(-2.2f, 2.2f)},
                        {1.4f, 0.10f, 0.10f, 0.92f},
                        randRange(0.10f, 0.22f),
                        0.32f,
                        0.0f
                    );
                }

                // Trigger ragdoll knockdown on lethal shot OR heavy shotgun/rifle hit!
                Vec3 shotDir = stepDir;
                shotDir.y = 0.0f;
                if (shotDir.lengthSq() > 1e-4f) shotDir = normalize(shotDir);
                bool lethalShot = (ped.health <= 0.0f);
                if (lethalShot || proj.damage >= 24.0f) {
                    float kick = lethalShot ? randRange(4.8f, 8.2f) : randRange(3.0f, 5.2f);
                    float upKick = lethalShot ? randRange(2.4f, 4.4f) : randRange(1.4f, 2.4f);
                    triggerPedRagdoll(ped, shotDir * kick + Vec3{0.0f, upKick, 0.0f}, lethalShot ? 1.4f : 0.9f, true);
                }

                if (proj.fromPlayer) {
                    m_hud.hitMarkerTimer = 0.18f;
                    if (m_audio) m_audio->playImpact(0.75f);
                    if (lethalShot) {
                        if (ped.isGuard) {
                            m_hud.score += 150;
                            m_playerCash += 250;
                            m_hud.statusBanner = "SECURITY GUARD NEUTRALIZED  +150 PTS  +$250";
                            m_bannerTimer = 2.0f;
                            addWantedHeat(0.65f, "VAULT GUARD NEUTRALIZED");
                        } else {
                            m_hud.score += ped.isCop ? 120 : 30;
                            addWantedHeat(ped.isCop ? 0.90f : 0.48f, ped.isCop ? "OFFICER NEUTRALIZED" : "ASSAULT");
                        }
                    } else {
                        addWantedHeat(ped.isCop ? 0.45f : (ped.isGuard ? 0.35f : 0.24f), ped.isCop ? "SHOT AT POLICE" : "ASSAULT");
                    }
                    if (ped.isCop && m_city && m_city->policeStation().valid &&
                        distance(ped.pos, m_city->policeStation().center) < 58.0f) {
                        triggerPoliceStationSwarm("OFFICER ATTACKED AT POLICE HQ!");
                    }
                }
            } else if (hitKind == 4) {
                if (!m_debugFlyMode) {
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
            }

            m_projectiles[i] = m_projectiles.back();
            m_projectiles.pop_back();
            continue;
        }

        // Realistic gravity arcs on 120mm tank shells (kind=2) and heavy Helicopter Bombs (kind=4)
        if (proj.kind == 2) {
            proj.vel.y -= 7.5f * dt;
            float spdXZ = std::max(0.01f, std::hypot(proj.vel.x, proj.vel.z));
            proj.pitch = -std::atan2(proj.vel.y, spdXZ);
        } else if (proj.kind == 4) {
            proj.vel.y -= kGravity * 1.15f * dt;
            float spdXZ = std::max(0.01f, std::hypot(proj.vel.x, proj.vel.z));
            proj.yaw   = std::atan2(proj.vel.x, proj.vel.z);
            proj.pitch = -std::atan2(proj.vel.y, spdXZ);
        }
        proj.pos += step;
        if (proj.kind == 6) {
            // Crackling Water Dragon Lightning Bolt: blazing electric blue-white plasma sparks & arc streak!
            spawnParticle(
                proj.pos - stepDir * 0.7f,
                -stepDir * randRange(5.0f, 12.0f) + Vec3{randRange(-2.2f, 2.2f), randRange(-1.6f, 1.8f), randRange(-2.2f, 2.2f)},
                Vec4{6.5f, 13.5f, 16.0f, 1.0f},
                randRange(0.65f, 1.25f),
                0.18f,
                1.0f
            );
            LaserBeamFx trail{};
            trail.start = proj.prevPos;
            trail.end = proj.pos + Vec3{randRange(-0.45f, 0.45f), randRange(-0.45f, 0.45f), randRange(-0.45f, 0.45f)};
            trail.timer = 0.11f;
            trail.maxTimer = 0.11f;
            m_laserBeams.push_back(trail);
        } else if (proj.kind == 5) {
            // Blazing Dragon Fireball: roaring fiery comet tail + glowing ember sparks & dark volcanic smoke!
            spawnParticle(
                proj.pos - stepDir * 0.8f,
                -stepDir * randRange(4.0f, 10.0f) + Vec3{randRange(-1.6f, 1.6f), randRange(-1.0f, 1.8f), randRange(-1.6f, 1.6f)},
                Vec4{14.0f, 6.2f, 1.2f, 1.0f},
                randRange(0.75f, 1.35f),
                0.22f,
                1.0f
            );
            spawnParticle(
                proj.pos - stepDir * 1.6f,
                Vec3{randRange(-1.2f, 1.2f), randRange(0.5f, 2.2f), randRange(-1.2f, 1.2f)},
                Vec4{0.24f, 0.20f, 0.18f, 0.72f},
                randRange(0.85f, 1.45f),
                0.78f,
                0.0f
            );
        } else if (proj.kind == 4) {
            // Subtle aerodynamic vapor slipstream trail behind falling aerial bomb
            if (rand01() < dt * 28.0f) {
                spawnParticle(
                    proj.pos - stepDir * 0.7f,
                    Vec3{randRange(-0.5f, 0.5f), randRange(0.2f, 0.8f), randRange(-0.5f, 0.5f)},
                    Vec4{0.68f, 0.70f, 0.72f, 0.42f},
                    0.38f, 0.45f, 0.0f
                );
            }
        } else if (proj.kind == 7) {
            // Roaring Flamethrower Incandescent Flame Jet + Scorching Ember & Smoke Billow!
            const float age = clampf(1.0f - (proj.life / 0.56f), 0.0f, 1.0f);
            const Vec4 fCol = (age < 0.35f)
                ? Vec4{14.0f, 9.8f, 2.2f, 0.95f}
                : ((age < 0.72f) ? Vec4{12.5f, 4.4f, 0.55f, 0.88f} : Vec4{6.5f, 1.6f, 0.25f, 0.65f});
            spawnParticle(
                proj.pos,
                proj.vel * 0.14f + Vec3{randRange(-1.4f, 1.4f), randRange(0.8f, 3.2f), randRange(-1.4f, 1.4f)},
                fCol,
                lerpf(0.42f, 1.85f, age),
                lerpf(0.16f, 0.32f, age),
                1.0f
            );
            if (age > 0.55f && rand01() < 0.45f) {
                spawnParticle(
                    proj.pos + Vec3{0.0f, 0.45f, 0.0f},
                    Vec3{randRange(-1.2f, 1.2f), randRange(1.8f, 4.2f), randRange(-1.2f, 1.2f)},
                    Vec4{0.18f, 0.16f, 0.15f, 0.46f},
                    randRange(0.95f, 1.85f),
                    0.55f,
                    0.0f
                );
            }
        } else if (proj.kind == 8) {
            // Magical Mummy Cursed Violet-Gold Arcane Bolt!
            spawnParticle(
                proj.pos,
                Vec3{randRange(-1.5f, 1.5f), randRange(-0.8f, 1.8f), randRange(-1.5f, 1.5f)},
                (rand01() < 0.65f) ? Vec4{8.8f, 2.4f, 12.5f, 0.96f} : Vec4{11.0f, 8.6f, 1.8f, 0.96f},
                randRange(0.55f, 1.10f),
                0.22f,
                1.0f
            );
        } else if (proj.kind == 9) {
            // Frost Snowball / Giant Glacier Boulder thrown by Abominable Snow Monster or Evil Snowman!
            const bool giantBall = (proj.damage > 10.0f);
            spawnParticle(
                proj.pos,
                Vec3{randRange(-1.8f, 1.8f), randRange(-0.5f, 1.8f), randRange(-1.8f, 1.8f)},
                (rand01() < 0.65f) ? Vec4{0.92f, 0.97f, 1.00f, 0.94f} : Vec4{0.42f, 0.88f, 1.00f, 0.92f},
                giantBall ? randRange(1.4f, 2.8f) : randRange(0.28f, 0.56f),
                giantBall ? 0.35f : 0.18f,
                0.0f
            );
        } else if (proj.kind >= 1) {
            // Rocket / Tank Shell / Jet Missile glowing motor flame + billowing smoke contrail!
            spawnParticle(
                proj.pos - stepDir * 0.9f,
                -stepDir * randRange(2.0f, 5.5f) + Vec3{randRange(-0.6f, 0.6f), randRange(-0.4f, 0.6f), randRange(-0.6f, 0.6f)},
                Vec4{10.5f, 5.8f, 1.4f, 1.0f},
                (proj.kind == 2) ? 0.34f : 0.48f,
                0.10f,
                1.0f
            );
            spawnParticle(
                proj.pos - stepDir * 1.4f,
                Vec3{randRange(-0.8f, 0.8f), randRange(0.2f, 1.1f), randRange(-0.8f, 0.8f)},
                Vec4{0.78f, 0.78f, 0.80f, 0.68f},
                (proj.kind == 2) ? 0.42f : 0.68f,
                (proj.kind == 2) ? 0.45f : 0.95f,
                0.0f
            );
        } else {
            const bool policeDefenseTracer = (proj.fromPolice && cityAttackActive);
            spawnParticle(
                proj.pos,
                proj.vel * 0.02f,
                proj.fromPlayer ? Vec4{6.5f, 4.6f, 1.4f, 0.95f}
                                : (policeDefenseTracer ? Vec4{9.2f, 6.8f, 2.2f, 0.96f} : Vec4{6.0f, 1.4f, 0.6f, 0.95f}),
                policeDefenseTracer ? 0.20f : 0.14f,
                policeDefenseTracer ? 0.085f : 0.055f,
                1.0f
            );
        }
        ++i;
    }
}

// ============================================================================
// GameWorld::fireWeapon
// ============================================================================
void GameWorld::fireWeapon(bool fromPlayer, const Vec3& origin, const Vec3& dir, WeaponType type, bool fromPolice) {
    const int wIdx = std::clamp(static_cast<int>(type), 0, 5);
    const WeaponSpec& spec = kWeapons[wIdx];

    if (type == WeaponType::Flamethrower) {
        if (fromPlayer) {
            m_flamethrowerLightTimer = 0.14f;
            if (m_audio && m_flamethrowerAudioCooldown <= 0.0f) {
                m_audio->playFireball(origin + dir * 2.0f);
                m_flamethrowerAudioCooldown = 0.18f;
            }
        }
        Vec3 upRef = (std::abs(dir.y) < 0.95f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        Vec3 rightB = normalize(cross(dir, upRef));
        Vec3 upB = cross(rightB, dir);
        // Immediate bright nozzle pilot ignition burst!
        for (int f = 0; f < 3; ++f) {
            spawnParticle(
                origin + dir * randRange(0.25f, 0.75f),
                dir * randRange(12.0f, 22.0f) + rightB * randRange(-1.4f, 1.4f) + upB * randRange(-0.8f, 1.6f),
                {14.0f, 9.2f, 1.8f, 0.96f},
                randRange(0.38f, 0.75f),
                0.15f,
                1.0f
            );
        }
        // Emit 2 overlapping short-range billowing flame stream projectiles!
        for (int k = 0; k < 2; ++k) {
            const float sx = randRange(-0.075f, 0.075f);
            const float sy = randRange(-0.055f, 0.075f);
            const Vec3 shotDir = normalize(dir + rightB * sx + upB * sy);
            Projectile fl{};
            fl.pos         = origin + shotDir * 0.45f;
            fl.prevPos     = fl.pos;
            fl.vel         = shotDir * randRange(36.0f, 44.0f);
            fl.life        = 0.56f; // ~22-24m fiery reach!
            fl.damage      = spec.damage;
            fl.blastRadius = 0.0f;
            fl.yaw         = std::atan2(shotDir.x, shotDir.z);
            fl.pitch       = -std::asin(clampf(shotDir.y, -0.95f, 0.95f));
            fl.kind        = 7; // Flamethrower Flame Stream!
            fl.fromPlayer  = fromPlayer;
            fl.fromPolice  = false;
            m_projectiles.push_back(fl);
        }
        // Ignite nearby buildings/props along close flame cone!
        if (fromPlayer) {
            damageEnvironmentAt(origin + dir * 7.5f, 3.2f, 9.0f, true);
        }
        return;
    }

    if (m_audio) {
        if (fromPlayer || distance(origin, m_playerPos) < 120.0f) {
            m_audio->playGunshot(type == WeaponType::LaserGun ? 7 : wIdx);
        }
    }

    if (type == WeaponType::LaserGun) {
        // Instant speed-of-light blazing cyan-plasma laser beam raycast (320m range for sky targets)!
        float bestT = std::max(spec.range, 320.0f);
        Vec3 hitNormal = -dir;
        int hitKind = 0; // 0=none, 1=world/building, 2=vehicle, 3=ped, 4=escapedAnimal, 5=kaiju
        int hitIdx = -1;

        if (m_city) {
            float bd = 0.0f;
            Vec3 bn{};
            if (m_city->raycastBuildings(origin, dir, bestT, bd, bn)) {
                bestT = bd;
                hitNormal = bn;
                hitKind = 1;
            }
            // Terrain raymarch check so downward shots hit roads/hills cleanly
            for (float t = 4.0f; t < bestT; t += 4.0f) {
                Vec3 p = origin + dir * t;
                float surfY = 0.0f;
                if (m_city->sampleSupportSurface(p.x, p.z, p.y + 1.0f, surfY) && p.y <= surfY) {
                    bestT = t;
                    hitNormal = {0.0f, 1.0f, 0.0f};
                    hitKind = 1;
                    break;
                }
            }
        }
        // Check vehicles
        for (int vi = 0; vi < static_cast<int>(m_vehicles.size()); ++vi) {
            if (fromPlayer && vi == m_activeVehicleIdx) continue;
            const Vehicle& v = m_vehicles[static_cast<size_t>(vi)];
            Vec3 toV = (v.pos + Vec3{0.0f, 1.0f, 0.0f}) - origin;
            float proj = dot(toV, dir);
            if (proj > 0.5f && proj < bestT) {
                float rad = getVehicleProfile(v.bodyMesh).collisionRadius + 0.35f;
                Vec3 perp = toV - dir * proj;
                if (perp.lengthSq() < rad * rad) {
                    bestT = proj;
                    hitNormal = normalize(-dir);
                    hitKind = 2;
                    hitIdx = vi;
                }
            }
        }
        // Check pedestrians
        for (int pi = 0; pi < static_cast<int>(m_peds.size()); ++pi) {
            const Pedestrian& ped = m_peds[static_cast<size_t>(pi)];
            if (!ped.alive || ped.inAmbulance) continue;
            Vec3 toP = (ped.pos + Vec3{0.0f, 0.95f * ped.heightScale, 0.0f}) - origin;
            float proj = dot(toP, dir);
            if (proj > 0.4f && proj < bestT) {
                Vec3 perp = toP - dir * proj;
                if (perp.lengthSq() < 0.72f * 0.72f) {
                    bestT = proj;
                    hitNormal = normalize(-dir);
                    hitKind = 3;
                    hitIdx = pi;
                }
            }
        }
        // Check escaped zoo animals (humane plasma stun / capture!)
        if (m_zooRescueActive && fromPlayer) {
            for (int ei = 0; ei < static_cast<int>(m_escapedAnimals.size()); ++ei) {
                const EscapedZooAnimal& ea = m_escapedAnimals[static_cast<size_t>(ei)];
                if (ea.captured) continue;
                Vec3 toE = (ea.pos + Vec3{0.0f, 0.95f * ea.scale, 0.0f}) - origin;
                float proj = dot(toE, dir);
                if (proj > 0.4f && proj < bestT) {
                    Vec3 perp = toE - dir * proj;
                    float rad = 1.25f * ea.scale;
                    if (perp.lengthSq() < rad * rad) {
                        bestT = proj;
                        hitNormal = normalize(-dir);
                        hitKind = 4;
                        hitIdx = ei;
                    }
                }
            }
        }

        // Check Colossal Ocean Kaiju Titan, Pirate Ghost Ship & Ghost Pirates for Laser Gun!
        bool laserKaijuWeak = false;
        if (fromPlayer) {
            float kt = 0.0f;
            bool kWeak = false;
            if (rayHitKaiju(origin, dir, bestT, kt, kWeak)) {
                bestT = kt;
                hitNormal = normalize(-dir);
                hitKind = 5;
                laserKaijuWeak = kWeak;
            }
            for (int gi = 0; gi < static_cast<int>(m_ghostRaid.pirates.size()); ++gi) {
                const GhostPirate& gp = m_ghostRaid.pirates[static_cast<size_t>(gi)];
                if (!gp.spawned || !gp.alive) continue;
                float gt = 0.0f;
                if (rayCylinderHit(origin, dir, gp.pos, 0.72f, 1.98f * gp.heightScale, bestT, gt)) {
                    bestT = gt;
                    hitNormal = normalize(-dir);
                    hitKind = 6;
                    hitIdx = gi;
                }
            }
            float st = 0.0f;
            if (rayHitGhostShip(origin, dir, bestT, st)) {
                bestT = st;
                hitNormal = normalize(-dir);
                hitKind = 7;
            }
            float wdt = 0.0f;
            int wdIdx = -1;
            if (rayHitWildDragon(origin, dir, bestT, wdt, wdIdx)) {
                bestT = wdt;
                hitNormal = normalize(-dir);
                hitKind = 8;
                hitIdx = wdIdx;
            }
            bool laserLavaWeak = false;
            {
                float lbt = 0.0f;
                bool lbWeak = false;
                if (rayHitLavaMonster(origin, dir, bestT, lbt, lbWeak)) {
                    bestT = lbt;
                    hitNormal = normalize(-dir);
                    hitKind = 9;
                    laserLavaWeak = lbWeak;
                }
            }
            for (int mi = 0; mi < static_cast<int>(m_lavaBoss.minis.size()); ++mi) {
                const auto& ml = m_lavaBoss.minis[static_cast<size_t>(mi)];
                if (!ml.alive) continue;
                float mt = 0.0f;
                if (rayCylinderHit(origin, dir, ml.pos, 1.0f * ml.scale, 2.0f * ml.scale, bestT, mt)) {
                    bestT = mt;
                    hitNormal = normalize(-dir);
                    hitKind = 10;
                    hitIdx = mi;
                }
            }
            {
                float mumT = 0.0f;
                bool mWeak = false;
                if (rayHitMummy(origin, dir, bestT, mumT, mWeak)) {
                    bestT = mumT;
                    hitNormal = normalize(-dir);
                    hitKind = 11;
                }
            }
            for (int ski = 0; ski < static_cast<int>(m_pyramid.skeletons.size()); ++ski) {
                const auto& sk = m_pyramid.skeletons[static_cast<size_t>(ski)];
                if (!sk.alive) continue;
                float skt = 0.0f;
                if (rayCylinderHit(origin, dir, sk.pos, 0.72f * sk.scale, 1.95f * sk.scale, bestT, skt)) {
                    bestT = skt;
                    hitNormal = normalize(-dir);
                    hitKind = 12;
                    hitIdx = ski;
                }
            }
            {
                float snt = 0.0f;
                bool sWeak = false;
                if (rayHitSnowMonster(origin, dir, bestT, snt, sWeak)) {
                    bestT = snt;
                    hitNormal = normalize(-dir);
                    hitKind = 13;
                }
            }
            for (int smi = 0; smi < static_cast<int>(m_snowBoss.snowmen.size()); ++smi) {
                const auto& sm = m_snowBoss.snowmen[static_cast<size_t>(smi)];
                if (!sm.alive) continue;
                float smt = 0.0f;
                if (rayCylinderHit(origin, dir, sm.pos, 0.76f * sm.scale, 2.05f * sm.scale, bestT, smt)) {
                    bestT = smt;
                    hitNormal = normalize(-dir);
                    hitKind = 14;
                    hitIdx = smi;
                }
            }
        }

        const Vec3 hitPos = origin + dir * bestT;
        m_laserBeams.push_back(LaserBeamFx{origin, hitPos, 0.14f, 0.14f, 0.065f});

        // Apply high-energy plasma impact effects!
        if (hitKind == 5) {
            damageKaiju(spec.damage * 3.2f * (laserKaijuWeak ? 1.75f : 1.0f), hitPos, true);
        } else if (hitKind == 6 && hitIdx >= 0 && hitIdx < static_cast<int>(m_ghostRaid.pirates.size())) {
            damageGhostPirate(hitIdx, spec.damage * 1.4f, hitPos, true);
        } else if (hitKind == 7) {
            damageGhostShip(spec.damage * 2.8f, hitPos, true);
        } else if (hitKind == 8 && hitIdx >= 0 && hitIdx < static_cast<int>(m_wildDragons.size())) {
            damageWildDragon(hitIdx, spec.damage * 2.8f, hitPos, true);
        } else if (hitKind == 9) {
            damageLavaMonster(spec.damage * 3.2f, hitPos, true);
        } else if (hitKind == 10 && hitIdx >= 0 && hitIdx < static_cast<int>(m_lavaBoss.minis.size())) {
            damageMiniLavaMonster(hitIdx, spec.damage * 1.6f, hitPos, true);
        } else if (hitKind == 11) {
            damageMummy(spec.damage * 2.4f, hitPos, true);
        } else if (hitKind == 12 && hitIdx >= 0 && hitIdx < static_cast<int>(m_pyramid.skeletons.size())) {
            damageSkeleton(hitIdx, spec.damage * 1.5f, hitPos, true);
        } else if (hitKind == 13) {
            damageSnowMonster(spec.damage * 3.4f, hitPos, true);
        } else if (hitKind == 14 && hitIdx >= 0 && hitIdx < static_cast<int>(m_snowBoss.snowmen.size())) {
            damageEvilSnowman(hitIdx, spec.damage * 1.6f, hitPos, true);
        } else if (hitKind == 2 && hitIdx >= 0 && hitIdx < static_cast<int>(m_vehicles.size())) {
            Vehicle& v = m_vehicles[static_cast<size_t>(hitIdx)];
            v.health -= spec.damage * 1.15f;
            if (fromPlayer) {
                m_hud.hitMarkerTimer = 0.14f;
                if (v.isPolice) addWantedHeat(0.85f, "LASER ATTACK ON POLICE");
                if (v.health <= 0.0f && !v.wrecked) {
                    v.wrecked = true;
                    v.sirenOn = false;
                    spawnExplosion(v.pos + Vec3{0.0f, 1.0f, 0.0f}, 1.15f, true);
                    m_hud.score += 600;
                }
            }
        } else if (hitKind == 3 && hitIdx >= 0 && hitIdx < static_cast<int>(m_peds.size())) {
            Pedestrian& ped = m_peds[static_cast<size_t>(hitIdx)];
            ped.health -= spec.damage;
            if (fromPlayer) m_hud.hitMarkerTimer = 0.14f;
            if (ped.health <= 0.0f) {
                triggerPedRagdoll(ped, dir * 10.5f + Vec3{0.0f, 3.2f, 0.0f}, 1.35f, true);
                if (fromPlayer) {
                    m_hud.score += ped.isCop ? 300 : 120;
                    addWantedHeat(ped.isCop ? 1.15f : 0.45f, ped.isCop ? "POLICE ASSAULT" : "PLASMA WEAPON ASSAULT");
                }
            } else {
                ped.panicked = true;
                ped.stateTimer = 6.0f;
            }
        } else if (hitKind == 4 && hitIdx >= 0 && hitIdx < static_cast<int>(m_escapedAnimals.size())) {
            EscapedZooAnimal& ea = m_escapedAnimals[static_cast<size_t>(hitIdx)];
            ea.stunTimer = 8.0f;
            m_hud.hitMarkerTimer = 0.18f;
            m_hud.statusBanner = "STUNNED ESCAPED " + ea.label + "! APPROACH & PRESS [E] TO CAPTURE!";
            m_bannerTimer = 2.6f;
        } else if (hitKind == 1) {
            damageEnvironmentAt(hitPos, 2.2f, 45.0f, fromPlayer);
            spawnDynamicDecal(
                DecalType::BulletImpact, hitPos + hitNormal * 0.03f, hitNormal,
                {0.0f, 1.0f, 0.0f}, 0.65f, 0.35f, 0.65f, {0.06f, 0.18f, 0.24f, 0.90f}, 0.85f, 0.80f
            );
        }

        // Blazing cyan muzzle plasma glow & impact spark burst!
        for (int k = 0; k < 5; ++k) {
            spawnParticle(
                origin + dir * randRange(0.05f, 0.35f),
                dir * randRange(4.0f, 10.0f) + Vec3{randRange(-1.0f, 1.0f), randRange(-1.0f, 1.0f), randRange(-1.0f, 1.0f)},
                {1.6f, 9.5f, 11.5f, 1.0f},
                randRange(0.18f, 0.36f),
                0.08f,
                1.0f
            );
        }
        if (hitKind > 0) {
            for (int k = 0; k < 14; ++k) {
                spawnParticle(
                    hitPos + hitNormal * 0.08f,
                    hitNormal * randRange(2.5f, 8.5f) + Vec3{randRange(-4.5f, 4.5f), randRange(-2.5f, 5.5f), randRange(-4.5f, 4.5f)},
                    (k & 1) ? Vec4{1.2f, 9.8f, 11.5f, 1.0f} : Vec4{8.5f, 10.5f, 11.5f, 1.0f},
                    randRange(0.12f, 0.28f),
                    randRange(0.18f, 0.42f),
                    1.0f
                );
            }
        }
        return;
    }

    if (type == WeaponType::RocketLauncher) {
        // Shoulder-fired RPG rocket with backblast plume!
        for (int f = 0; f < 10; ++f) {
            spawnParticle(
                origin - dir * randRange(0.4f, 1.1f),
                -dir * randRange(4.0f, 10.0f) + Vec3{randRange(-1.5f, 1.5f), randRange(-0.8f, 1.8f), randRange(-1.5f, 1.5f)},
                (f < 5) ? Vec4{9.5f, 5.2f, 1.4f, 1.0f} : Vec4{0.68f, 0.68f, 0.70f, 0.75f},
                randRange(0.32f, 0.72f),
                (f < 5) ? 0.14f : 0.65f,
                (f < 5) ? 1.0f : 0.0f
            );
        }
        Projectile pr{};
        pr.pos         = origin + dir * 0.45f;
        pr.prevPos     = pr.pos;
        pr.vel         = dir * 92.0f;
        pr.life        = 4.5f;
        pr.damage      = spec.damage;
        pr.blastRadius = 16.0f;
        pr.yaw         = std::atan2(dir.x, dir.z);
        pr.pitch       = -std::asin(clampf(dir.y, -0.95f, 0.95f));
        pr.kind        = 1; // RPG Rocket
        pr.fromPlayer  = fromPlayer;
        pr.fromPolice  = fromPolice;
        m_projectiles.push_back(pr);
        return;
    }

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

    Vec3 upRef = (std::abs(dir.y) < 0.95f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    Vec3 rightB = normalize(cross(dir, upRef));
    Vec3 upB = cross(rightB, dir);

    const float baseSpread = fromPlayer
        ? (m_hud.aiming ? spec.adsSpread : spec.hipSpread)
        : (0.055f - 0.006f * static_cast<float>(m_wantedLevel));

    const float projSpeed = (wIdx == 2) ? 210.0f : 290.0f;

    for (int p = 0; p < spec.pellets; ++p) {
        float sx = randRange(-baseSpread, baseSpread);
        float sy = randRange(-baseSpread, baseSpread);
        Vec3 shotDir = normalize(dir + rightB * sx + upB * sy);

        Projectile pr{};
        pr.pos = origin;
        pr.prevPos = origin;
        pr.vel = shotDir * projSpeed;
        pr.life = (fromPolice ? std::max(spec.range, 175.0f) : spec.range) / projSpeed;
        pr.damage = spec.damage;
        pr.fromPlayer = fromPlayer;
        pr.fromPolice = fromPolice;
        m_projectiles.push_back(pr);
    }
}

// ============================================================================
// Rideable Zoo Giraffes, Elephants & Back-Forest Dinosaurs: Find, Mount & Physics!
// ============================================================================
static bool isRideableAnimalSpecies(AnimalSpecies sp) {
    return sp == AnimalSpecies::Elephant ||
           sp == AnimalSpecies::Giraffe ||
           sp == AnimalSpecies::Tiger ||
           sp == AnimalSpecies::Sloth ||
           sp == AnimalSpecies::DinoTRex ||
           sp == AnimalSpecies::DinoTriceratops ||
           sp == AnimalSpecies::DinoBrachiosaurus;
}

static bool isDinosaurSpecies(AnimalSpecies sp) {
    return sp == AnimalSpecies::DinoTRex ||
           sp == AnimalSpecies::DinoTriceratops ||
           sp == AnimalSpecies::DinoBrachiosaurus;
}

int GameWorld::findNearestRideableAnimal(float& outDist) const {
    int bestIdx = -1;
    float bestD = 7.8f;
    for (int i = 0; i < static_cast<int>(m_animals.size()); ++i) {
        const Animal& a = m_animals[static_cast<size_t>(i)];
        if (!isRideableAnimalSpecies(a.species)) continue;
        const float maxR = isDinosaurSpecies(a.species) ? 7.6f : (a.species == AnimalSpecies::Sloth ? 6.2f : 5.6f);
        const float maxDY = (a.species == AnimalSpecies::Sloth) ? 7.5f : 6.0f;
        const float d = distanceXZ(a.pos, m_playerPos);
        if (d < maxR && d < bestD && std::abs(a.pos.y - m_playerPos.y) < maxDY) {
            bestD = d;
            bestIdx = i;
        }
    }
    outDist = bestD;
    return bestIdx;
}

bool GameWorld::tryMountOrDismountAnimal() {
    auto getSeatOffsets = [](AnimalSpecies sp, float sc, float& outY, float& outFwd) {
        switch (sp) {
            case AnimalSpecies::DinoTRex:          outY = 2.88f * sc; outFwd = -0.15f * sc; break;
            case AnimalSpecies::DinoTriceratops:   outY = 2.15f * sc; outFwd =  0.22f * sc; break;
            case AnimalSpecies::DinoBrachiosaurus: outY = 4.65f * sc; outFwd =  0.35f * sc; break;
            case AnimalSpecies::Elephant:          outY = 2.28f * sc; outFwd =  0.28f * sc; break;
            case AnimalSpecies::Tiger:             outY = 1.18f * sc; outFwd =  0.08f * sc; break;
            case AnimalSpecies::Sloth:             outY = 0.72f * sc; outFwd = -0.10f * sc; break;
            default:                               outY = 2.52f * sc; outFwd =  0.14f * sc; break;
        }
    };

    if (m_activeAnimalIdx >= 0 && m_activeAnimalIdx < static_cast<int>(m_animals.size())) {
        Animal& a = m_animals[static_cast<size_t>(m_activeAnimalIdx)];
        if (a.species == AnimalSpecies::Sloth && a.climbState > 0) {
            // Dismount cleanly outward from the building wall or tree trunk!
            Vec2 exXZ{a.pos.x + a.climbNormalXZ.x * 1.45f, a.pos.z + a.climbNormalXZ.y * 1.45f};
            if (m_city) m_city->resolveCircleCollision(exXZ, 0.50f, a.pos.y, 1.8f);
            float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(exXZ.x, exXZ.y)) : CityWorld::GROUND_LEVEL;
            const float exitY = (a.climbH > 2.2f) ? std::max(gy, a.pos.y) : gy;
            m_playerPos = {exXZ.x, exitY, exXZ.y};
            m_playerPrevPos = m_playerPos;
            m_playerVel = {a.climbNormalXZ.x * 2.2f, (exitY > gy + 0.5f) ? 2.0f : 0.0f, a.climbNormalXZ.y * 2.2f};
            m_playerGrounded = (exitY <= gy + 0.25f);
            g_aux.playerSwimming = false;
            a.stateTimer = 5.0f;
            m_activeAnimalIdx = -1;
            m_animalJumpVel = 0.0f;
            m_animalJumpOffset = 0.0f;
            m_prevAnimalJumpOffset = 0.0f;
            m_hud.statusBanner = "DISMOUNTED CLIMBING SLOTH";
            m_bannerTimer = 2.0f;
            return true;
        }
        const float sideDist = (a.species == AnimalSpecies::DinoBrachiosaurus) ? 3.8f
                             : (isDinosaurSpecies(a.species) ? 3.2f
                             : (a.species == AnimalSpecies::Elephant ? 2.6f
                             : (a.species == AnimalSpecies::Sloth ? 1.5f : 2.1f)));
        Vec3 side = leftFromYaw(a.yaw) * sideDist;
        Vec2 exXZ{a.pos.x + side.x, a.pos.z + side.z};
        if (m_city) {
            m_city->resolveCircleCollision(exXZ, 0.55f, a.pos.y, 1.8f);
        }
        const float gy = m_city ? std::max(0.15f, m_city->getGroundHeight(exXZ.x, exXZ.y)) : CityWorld::GROUND_LEVEL;
        m_playerPos = {exXZ.x, gy, exXZ.y};
        m_playerPrevPos = m_playerPos;
        m_playerVel = {0.0f, 0.0f, 0.0f};
        m_playerGrounded = true;
        g_aux.playerSwimming = false;
        a.homePos = a.pos;
        a.targetXZ = {a.pos.x, a.pos.z};
        a.stateTimer = 4.0f;
        m_activeAnimalIdx = -1;
        m_animalJumpVel = 0.0f;
        m_animalJumpOffset = 0.0f;
        m_prevAnimalJumpOffset = 0.0f;
        if (a.species == AnimalSpecies::DinoTRex)               m_hud.statusBanner = "DISMOUNTED TYRANNOSAURUS REX";
        else if (a.species == AnimalSpecies::DinoTriceratops)   m_hud.statusBanner = "DISMOUNTED TRICERATOPS";
        else if (a.species == AnimalSpecies::DinoBrachiosaurus) m_hud.statusBanner = "DISMOUNTED BRACHIOSAURUS";
        else if (a.species == AnimalSpecies::Elephant)          m_hud.statusBanner = "DISMOUNTED GIANT ELEPHANT";
        else if (a.species == AnimalSpecies::Tiger)             m_hud.statusBanner = "DISMOUNTED ROYAL BENGAL TIGER";
        else if (a.species == AnimalSpecies::Sloth)             m_hud.statusBanner = "DISMOUNTED CLIMBING SLOTH";
        else                                                    m_hud.statusBanner = "DISMOUNTED TOWERING GIRAFFE";
        m_bannerTimer = 2.0f;
        return true;
    }

    float bestD = 0.0f;
    const int bestIdx = findNearestRideableAnimal(bestD);
    if (bestIdx < 0) return false;

    Animal& a = m_animals[static_cast<size_t>(bestIdx)];
    const bool isHeavyMount = (a.species == AnimalSpecies::Elephant || isDinosaurSpecies(a.species));
    m_activeAnimalIdx = bestIdx;
    m_animalJumpVel = 0.0f;
    m_animalJumpOffset = 0.0f;
    m_prevAnimalJumpOffset = 0.0f;
    m_animalStompCooldown = 0.0f;
    a.panicked = false;
    a.inZoo = false; // Free to roam anywhere in the city once mounted!
    if (a.species == AnimalSpecies::Sloth && a.climbState > 0) {
        // Piggyback cleanly on the sloth's outward-facing back while vertical on a building or tree!
        m_playerPos = a.pos + Vec3{a.climbNormalXZ.x * (0.48f * a.scale), 0.14f * a.scale, a.climbNormalXZ.y * (0.48f * a.scale)};
    } else {
        float seatY = 2.5f, seatFwd = 0.2f;
        getSeatOffsets(a.species, a.scale, seatY, seatFwd);
        m_playerPos = a.pos + Vec3{0.0f, seatY, 0.0f} + forwardFromYaw(a.yaw) * seatFwd;
    }
    m_playerPrevPos = m_playerPos;
    m_playerYaw = a.yaw;
    m_playerPrevYaw = a.yaw;
    m_playerVel = {0.0f, 0.0f, 0.0f};
    g_aux.playerSwimming = false;
    if (a.species == AnimalSpecies::DinoTRex) {
        m_hud.statusBanner = "MOUNTED TYRANNOSAURUS REX!  [WASD] MOVE  [SHIFT] PREDATOR SPRINT  [SPACE] SEISMIC STOMP  [F] DISMOUNT";
    } else if (a.species == AnimalSpecies::DinoTriceratops) {
        m_hud.statusBanner = "MOUNTED TRICERATOPS!  [WASD] MOVE  [SHIFT] ARMORED CHARGE  [SPACE] HORN RAM  [F] DISMOUNT";
    } else if (a.species == AnimalSpecies::DinoBrachiosaurus) {
        m_hud.statusBanner = "MOUNTED BRACHIOSAURUS!  [WASD] MOVE  [SHIFT] TITAN STRIDE  [SPACE] QUAKE STOMP  [F] DISMOUNT";
    } else if (a.species == AnimalSpecies::Elephant) {
        m_hud.statusBanner = "MOUNTED GIANT ELEPHANT!  [WASD] MOVE  [SHIFT] STAMPEDE  [SPACE] STOMP  [F] DISMOUNT";
    } else if (a.species == AnimalSpecies::Tiger) {
        m_hud.statusBanner = "MOUNTED ROYAL BENGAL TIGER!  [WASD] PROWL  [SHIFT] PREDATOR SPRINT  [SPACE] POUNCE LEAP  [F] DISMOUNT";
    } else if (a.species == AnimalSpecies::Sloth) {
        m_hud.statusBanner = "MOUNTED SLOTH!  [W/S] WALK / CLIMB BUILDINGS & TREES  [A/D] TURN / SHIMMY  [SPACE] GRAB / RELEASE  [F] DISMOUNT";
    } else {
        m_hud.statusBanner = "MOUNTED TOWERING GIRAFFE!  [WASD] GALLOP  [SHIFT] SPRINT  [SPACE] HOP  [F] DISMOUNT";
    }
    m_bannerTimer = 4.2f;
    if (m_audio) m_audio->playImpact(isHeavyMount ? 1.0f : 0.45f);
    return true;
}

void GameWorld::updateMountedAnimal(float dt, const InputState& input) {
    if (m_activeAnimalIdx < 0 || m_activeAnimalIdx >= static_cast<int>(m_animals.size())) return;
    Animal& a = m_animals[static_cast<size_t>(m_activeAnimalIdx)];

    // ---- Dedicated Player-Controlled Climbing Sloth Physics (Buildings & Trees!) ----
    if (a.species == AnimalSpecies::Sloth) {
        float throttle = 0.0f;
        if (input.isDown('W')) throttle += 1.0f;
        if (input.isDown('S')) throttle -= 1.0f;
        float steer = 0.0f;
        if (input.isDown('A')) steer -= 1.0f;
        if (input.isDown('D')) steer += 1.0f;
        const bool fastClimb = input.isDown(VK_SHIFT);
        const bool spacePressed = input.wasPressed(VK_SPACE);

        auto tryLatchSlothClimb = [&](float extraReach) -> bool {
            if (!m_city) return false;
            // 1. Check nearby tree trunks first
            const auto& trees = m_city->squirrelSpawns();
            for (const auto& tr : trees) {
                const float dx = a.pos.x - tr.treePos.x;
                const float dz = a.pos.z - tr.treePos.z;
                const float d2 = dx * dx + dz * dz;
                const float reach = tr.trunkRadius + 1.35f + extraReach;
                if (d2 < reach * reach && tr.trunkHeight > 2.2f) {
                    const float d = std::max(0.05f, std::sqrt(d2));
                    a.climbState = 1;
                    a.climbIsBuilding = false;
                    a.climbDestructibleIdx = -1;
                    a.climbAnchor = tr.treePos;
                    a.climbNormalXZ = {dx / d, dz / d};
                    a.climbRadius = tr.trunkRadius;
                    a.climbMaxH = std::max(3.0f, tr.trunkHeight * 0.98f);
                    a.climbH = clampf(a.pos.y - tr.treePos.y, 0.25f, a.climbMaxH);
                    m_hud.statusBanner = "SLOTH CLIMBING TREE!  [W/S] UP/DOWN  [A/D] SPIRAL TRUNK  [SPACE] RELEASE";
                    m_bannerTimer = 2.6f;
                    return true;
                }
            }
            // 2. Check nearby intact building facades (skyscrapers, glass towers, midrises, stores, houses!)
            const auto& bldgs = m_city->destructibleBuildings();
            for (size_t bi = 0; bi < bldgs.size(); ++bi) {
                const auto& db = bldgs[bi];
                if (db.state != 0 || db.scale.y < 5.0f) continue;
                const float dx = a.pos.x - db.center.x;
                const float dz = a.pos.z - db.center.z;
                const float maxR = std::max(db.scale.x, db.scale.z) * 0.65f + 2.4f + extraReach;
                if (dx * dx + dz * dz > maxR * maxR) continue;
                const float cY = std::cos(db.yaw), sY = std::sin(db.yaw);
                const float lx =  dx * cY - dz * sY;
                const float lz =  dx * sY + dz * cY;
                const float hx = db.scale.x * 0.485f;
                const float hz = db.scale.z * 0.485f;
                const float distX = std::abs(lx) - hx;
                const float distZ = std::abs(lz) - hz;
                const float grabPad = 1.45f + extraReach;
                if (distX < grabPad && distZ < grabPad && (distX > -1.4f || distZ > -1.4f)) {
                    float clx = lx, clz = lz, lnx = 0.0f, lnz = 0.0f;
                    if (distX > distZ) {
                        lnx = (lx >= 0.0f) ? 1.0f : -1.0f;
                        clx = lnx * hx;
                        clz = clampf(lz, -hz * 0.92f, hz * 0.92f);
                    } else {
                        lnz = (lz >= 0.0f) ? 1.0f : -1.0f;
                        clz = lnz * hz;
                        clx = clampf(lx, -hx * 0.92f, hx * 0.92f);
                    }
                    const float wx = db.center.x + clx * cY + clz * sY;
                    const float wz = db.center.z - clx * sY + clz * cY;
                    const Vec2 wn{lnx * cY + lnz * sY, -lnx * sY + lnz * cY};
                    a.climbState = 1;
                    a.climbIsBuilding = true;
                    a.climbDestructibleIdx = static_cast<int32_t>(bi);
                    a.climbAnchor = {wx, db.center.y, wz};
                    a.climbNormalXZ = wn;
                    a.climbRadius = 0.0f;
                    a.climbMaxH = std::max(4.5f, db.scale.y - 0.85f); // Climb all the way up skyscrapers!
                    a.climbH = clampf(a.pos.y - db.center.y, 0.25f, a.climbMaxH);
                    m_hud.statusBanner = "SLOTH CLIMBING BUILDING!  [W/S] UP/DOWN  [A/D] SHIMMY WALL  [SPACE] RELEASE";
                    m_bannerTimer = 2.6f;
                    return true;
                }
            }
            return false;
        };

        if (a.climbState > 0) {
            // Verify building still stands
            bool supportLost = false;
            if (a.climbIsBuilding && m_city) {
                const auto& bldgs = m_city->destructibleBuildings();
                if (a.climbDestructibleIdx < 0 ||
                    static_cast<size_t>(a.climbDestructibleIdx) >= bldgs.size() ||
                    bldgs[static_cast<size_t>(a.climbDestructibleIdx)].state != 0) {
                    supportLost = true;
                }
            }
            if (supportLost || spacePressed) {
                // Release wall/tree and step out onto ground (or drop safely!)
                const Vec2 outXZ{a.pos.x + a.climbNormalXZ.x * 1.15f, a.pos.z + a.climbNormalXZ.y * 1.15f};
                a.climbState = 0;
                a.climbDestructibleIdx = -1;
                a.climbH = 0.0f;
                a.pos.x = outXZ.x;
                a.pos.z = outXZ.y;
                if (m_city) {
                    a.pos.y = std::max(0.15f, m_city->getGroundHeight(a.pos.x, a.pos.z));
                }
                a.yaw = yawFromDirXZ(a.climbNormalXZ.x, a.climbNormalXZ.y);
                m_animalJumpOffset = 0.0f;
                m_animalJumpVel = 0.0f;
            } else {
                const float climbRate = fastClimb ? 7.4f : 3.8f;
                a.climbH += throttle * climbRate * dt;
                if (a.climbH <= 0.08f && throttle < -0.05f) {
                    // Climbed cleanly down to the sidewalk!
                    a.climbState = 0;
                    a.climbDestructibleIdx = -1;
                    a.climbH = 0.0f;
                    a.pos.x += a.climbNormalXZ.x * 0.95f;
                    a.pos.z += a.climbNormalXZ.y * 0.95f;
                    if (m_city) a.pos.y = std::max(0.15f, m_city->getGroundHeight(a.pos.x, a.pos.z));
                    a.yaw = yawFromDirXZ(a.climbNormalXZ.x, a.climbNormalXZ.y);
                } else {
                    a.climbH = clampf(a.climbH, 0.15f, a.climbMaxH);
                    if (!a.climbIsBuilding) {
                        // Spiral around the tree trunk with [A]/[D]!
                        if (std::abs(steer) > 0.01f) {
                            const float curAng = std::atan2(a.climbNormalXZ.y, a.climbNormalXZ.x);
                            const float newAng = curAng - steer * (fastClimb ? 2.6f : 1.75f) * dt;
                            a.climbNormalXZ = {std::cos(newAng), std::sin(newAng)};
                        }
                    } else if (m_city && std::abs(steer) > 0.01f) {
                        // Shimmy smoothly left/right along the building wall facade!
                        const auto& db = m_city->destructibleBuildings()[static_cast<size_t>(a.climbDestructibleIdx)];
                        // Tangent pointing right when facing INTO the wall (-climbNormalXZ)
                        const Vec2 wallRight{-a.climbNormalXZ.y, a.climbNormalXZ.x};
                        const float shimmySpd = fastClimb ? 5.6f : 3.0f;
                        const float candX = a.climbAnchor.x + wallRight.x * steer * shimmySpd * dt;
                        const float candZ = a.climbAnchor.z + wallRight.y * steer * shimmySpd * dt;
                        // Clamp inside the building facade width
                        const float cY = std::cos(db.yaw), sY = std::sin(db.yaw);
                        const float dx = candX - db.center.x, dz = candZ - db.center.z;
                        const float lx = clampf(dx * cY - dz * sY, -db.scale.x * 0.46f, db.scale.x * 0.46f);
                        const float lz = clampf(dx * sY + dz * cY, -db.scale.z * 0.46f, db.scale.z * 0.46f);
                        a.climbAnchor.x = db.center.x + lx * cY + lz * sY;
                        a.climbAnchor.z = db.center.z - lx * sY + lz * cY;
                    }

                    const float standOff = a.climbIsBuilding ? (0.28f * a.scale) : (a.climbRadius + 0.22f * a.scale);
                    a.pos = {
                        a.climbAnchor.x + a.climbNormalXZ.x * standOff,
                        a.climbAnchor.y + a.climbH,
                        a.climbAnchor.z + a.climbNormalXZ.y * standOff
                    };
                    const float faceYaw = yawFromDirXZ(-a.climbNormalXZ.x, -a.climbNormalXZ.y);
                    a.yaw = approachAngle(a.yaw, faceYaw, 8.0f * dt);
                    a.climbPitch = lerpf(a.climbPitch, -HALF_PI * 0.88f, clampf(dt * 8.0f, 0.0f, 1.0f));

                    const float moveMag = std::abs(throttle) + std::abs(steer) * 0.7f;
                    a.speed = moveMag * climbRate;
                    if (moveMag > 0.05f) {
                        a.walkPhase += moveMag * (fastClimb ? 9.5f : 5.5f) * dt;
                        if (a.walkPhase > TWO_PI * 100.0f) a.walkPhase -= TWO_PI * 100.0f;
                        a.strideAmp = lerpf(a.strideAmp, 1.15f, clampf(dt * 8.0f, 0.0f, 1.0f));
                    } else {
                        a.strideAmp = lerpf(a.strideAmp, 0.08f, clampf(dt * 6.0f, 0.0f, 1.0f));
                    }
                    a.grazePitch = 0.0f;
                    m_playerPos = a.pos + Vec3{a.climbNormalXZ.x * (0.48f * a.scale), 0.14f * a.scale, a.climbNormalXZ.y * (0.48f * a.scale)};
                    m_playerVel = {0.0f, throttle * climbRate, 0.0f};
                    m_playerYaw = a.yaw;
                    m_playerStrideAmp = 0.0f;
                    m_playerGrounded = true;
                    g_aux.playerSwimming = false;
                    g_aux.playerBoosting = fastClimb;
                    return;
                }
            }
        }

        // Ground-crawling sloth controls + auto-latch onto trees/buildings!
        a.climbPitch = lerpf(a.climbPitch, 0.0f, clampf(dt * 8.0f, 0.0f, 1.0f));
        if (std::abs(steer) > 0.01f) {
            const float dirSign = (throttle < -0.1f) ? -1.0f : 1.0f;
            a.yaw = wrapAngle(a.yaw - steer * dirSign * 2.85f * dt);
        }
        const float maxSpd = fastClimb ? 7.0f : 3.8f;
        a.speed = lerpf(a.speed, throttle * maxSpd, clampf(dt * 7.0f, 0.0f, 1.0f));
        if (std::abs(throttle) < 0.05f && std::abs(a.speed) < 0.12f) a.speed = 0.0f;
        const Vec3 fwd = forwardFromYaw(a.yaw);
        Vec2 nextXZ{a.pos.x + fwd.x * a.speed * dt, a.pos.z + fwd.z * a.speed * dt};

        if ((throttle > 0.25f && tryLatchSlothClimb(0.15f)) || (spacePressed && tryLatchSlothClimb(1.25f))) {
            m_playerPos = a.pos + Vec3{a.climbNormalXZ.x * (0.48f * a.scale), 0.14f * a.scale, a.climbNormalXZ.y * (0.48f * a.scale)};
            m_playerYaw = a.yaw;
            return;
        }
        if (m_city) {
            m_city->resolveCircleCollision(nextXZ, 0.52f, a.pos.y, 1.2f);
            if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
                a.pos.x = nextXZ.x;
                a.pos.z = nextXZ.y;
                float surfY = CityWorld::GROUND_LEVEL;
                if (m_city->sampleSupportSurface(a.pos.x, a.pos.z, a.pos.y + 1.5f, surfY)) a.pos.y = surfY;
                else a.pos.y = std::max(0.15f, m_city->getGroundHeight(a.pos.x, a.pos.z));
            } else {
                a.speed *= 0.4f;
            }
        }
        if (spacePressed && m_animalJumpOffset <= 0.02f) {
            m_animalJumpVel = 5.4f;
        }
        m_prevAnimalJumpOffset = m_animalJumpOffset;
        if (m_animalJumpOffset > 0.0f || m_animalJumpVel > 0.0f) {
            m_animalJumpVel -= 18.5f * dt;
            m_animalJumpOffset += m_animalJumpVel * dt;
            if (m_animalJumpOffset <= 0.0f) { m_animalJumpOffset = 0.0f; m_animalJumpVel = 0.0f; }
        }
        a.walkPhase += std::abs(a.speed) * dt * 2.15f;
        if (a.walkPhase > TWO_PI * 100.0f) a.walkPhase -= TWO_PI * 100.0f;
        a.strideAmp = lerpf(a.strideAmp, clampf(std::abs(a.speed) / 4.2f, 0.0f, 1.3f), clampf(dt * 8.0f, 0.0f, 1.0f));
        a.grazePitch = 0.0f;
        const float bob = std::abs(std::sin(a.walkPhase)) * a.strideAmp * 0.045f;
        m_playerPos = a.pos + Vec3{0.0f, 0.72f * a.scale + m_animalJumpOffset + bob, 0.0f} - fwd * (0.10f * a.scale);
        m_playerVel = fwd * a.speed;
        m_playerYaw = a.yaw;
        m_playerStrideAmp = 0.0f;
        m_playerGrounded = (m_animalJumpOffset <= 0.02f);
        g_aux.playerSwimming = false;
        g_aux.playerBoosting = fastClimb;
        return;
    }

    const bool isTRex   = (a.species == AnimalSpecies::DinoTRex);
    const bool isTrike  = (a.species == AnimalSpecies::DinoTriceratops);
    const bool isBrach  = (a.species == AnimalSpecies::DinoBrachiosaurus);
    const bool isTiger  = (a.species == AnimalSpecies::Tiger);
    const bool isDino   = isDinosaurSpecies(a.species);
    const bool isHeavy  = (a.species == AnimalSpecies::Elephant || isDino);

    m_prevAnimalJumpOffset = m_animalJumpOffset;
    if (m_animalStompCooldown > 0.0f) m_animalStompCooldown = std::max(0.0f, m_animalStompCooldown - dt);

    float throttle = 0.0f;
    if (input.isDown('W')) throttle += 1.0f;
    if (input.isDown('S')) throttle -= 0.65f;
    float steer = 0.0f;
    if (input.isDown('A')) steer -= 1.0f;
    if (input.isDown('D')) steer += 1.0f;
    const bool sprinting = input.isDown(VK_SHIFT) && throttle > 0.1f;

    const float turnRate = isBrach ? (sprinting ? 1.35f : 1.70f)
                         : (isTRex ? (sprinting ? 2.15f : 2.60f)
                         : (isTrike ? (sprinting ? 1.90f : 2.35f)
                         : (isTiger ? (sprinting ? 2.75f : 3.25f)
                         : (a.species == AnimalSpecies::Elephant ? (sprinting ? 1.85f : 2.25f)
                                                                 : (sprinting ? 2.35f : 2.85f)))));
    if (std::abs(steer) > 0.01f) {
        const float dirSign = (throttle < -0.1f) ? -1.0f : 1.0f;
        a.yaw = wrapAngle(a.yaw - steer * dirSign * turnRate * dt);
    }

    const float maxSpd = isTRex  ? (sprinting ? 24.5f : 14.5f)
                       : (isTrike ? (sprinting ? 22.0f : 12.8f)
                       : (isBrach ? (sprinting ? 18.5f : 11.0f)
                       : (isTiger ? (sprinting ? 26.5f : 15.8f)
                       : (a.species == AnimalSpecies::Elephant ? (sprinting ? 17.5f : 11.2f)
                                                               : (sprinting ? 21.5f : 14.2f)))));
    const float targetSpd = throttle * maxSpd;
    const float accelRate = (std::abs(targetSpd) > std::abs(a.speed)) ? (isHeavy ? 15.0f : 18.0f) : 22.0f;
    a.speed = lerpf(a.speed, targetSpd, clampf(dt * accelRate * 0.25f, 0.0f, 1.0f));
    if (std::abs(throttle) < 0.05f && std::abs(a.speed) < 0.15f) a.speed = 0.0f;

    Vec3 fwd = forwardFromYaw(a.yaw);
    Vec2 nextXZ{a.pos.x + fwd.x * a.speed * dt, a.pos.z + fwd.z * a.speed * dt};

    // Heavy dinosaurs & charging elephants smash fences & roadside props BEFORE solid collision!
    if (isHeavy && std::abs(a.speed) > (isDino ? 5.0f : 9.5f)) {
        const float smashR = isBrach ? 4.2f : (isDino ? 3.5f : 2.6f);
        smashPropsAlongMotion({nextXZ.x + fwd.x * 1.4f, a.pos.y, nextXZ.y + fwd.z * 1.4f}, fwd * a.speed, smashR, true, true);
    }

    if (m_city) {
        const float colR = isBrach ? 2.15f : (isDino ? 1.65f : (a.species == AnimalSpecies::Elephant ? 1.35f : 0.92f));
        const float colH = isBrach ? 8.2f  : (isTRex ? 4.2f : (isTrike ? 3.0f : (a.species == AnimalSpecies::Elephant ? 3.2f : 4.2f)));
        m_city->resolveCircleCollision(nextXZ, colR, a.pos.y, colH);
        if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
            a.pos.x = nextXZ.x;
            a.pos.z = nextXZ.y;
            float surfY = CityWorld::GROUND_LEVEL;
            if (m_city->sampleSupportSurface(a.pos.x, a.pos.z, a.pos.y + 1.8f, surfY)) {
                a.pos.y = surfY;
            } else {
                a.pos.y = std::max(0.15f, m_city->getGroundHeight(a.pos.x, a.pos.z));
            }
        } else {
            a.speed *= 0.4f;
        }
    } else {
        a.pos.x = nextXZ.x;
        a.pos.z = nextXZ.y;
    }

    // Spacebar: T-Rex Seismic Stomp / Triceratops Armored Horn Ram / Brachiosaurus Quake Stomp / Elephant Stomp / Giraffe Hop!
    if (input.wasPressed(VK_SPACE) && m_animalJumpOffset <= 0.02f && m_animalStompCooldown <= 0.0f) {
        if (isHeavy) {
            m_animalJumpVel = isBrach ? 3.6f : (isTRex ? 5.8f : 4.6f);
            m_animalStompCooldown = 1.10f;
            if (isTrike) {
                a.speed = std::max(a.speed, 24.0f); // Explosive Triceratops battering-ram horn lunge!
            }
            const float stompR = isBrach ? 6.2f : (isTRex ? 5.5f : (isTrike ? 4.8f : 4.2f));
            smashPropsAlongMotion(a.pos + fwd * (isTrike ? 2.6f : 1.0f), fwd * 22.0f, stompR, true, true);
            // Dinosaurs shove nearby cars aside with seismic impact!
            if (isDino) {
                for (auto& v : m_vehicles) {
                    if (v.isBoat || v.isJet || v.isHeli || v.isDragon) continue;
                    float d = distanceXZ(v.pos, a.pos);
                    if (d < stompR + 3.0f && d > 0.1f) {
                        Vec3 push = normalize(Vec3{v.pos.x - a.pos.x, 0.0f, v.pos.z - a.pos.z} + fwd * 0.6f);
                        v.vel += push * (isTrike ? 18.0f : 14.0f) + Vec3{0.0f, 4.2f, 0.0f};
                        v.health -= isTRex ? 45.0f : 35.0f;
                    }
                }
            }
            if (m_audio) m_audio->playImpact(isDino ? 1.25f : 1.0f);
            for (int k = 0; k < 24; ++k) {
                float ang = (static_cast<float>(k) / 24.0f) * TWO_PI;
                spawnParticle(
                    a.pos + Vec3{std::cos(ang) * 1.8f, 0.28f, std::sin(ang) * 1.8f},
                    {std::cos(ang) * randRange(4.0f, 8.8f), randRange(1.4f, 3.8f), std::sin(ang) * randRange(4.0f, 8.8f)},
                    {0.62f, 0.56f, 0.46f, 0.85f},
                    randRange(0.32f, 0.72f),
                    randRange(0.45f, 0.95f),
                    0.0f
                );
            }
        } else if (isTiger) {
            m_animalJumpVel = 8.9f;
            m_animalStompCooldown = 0.68f;
            a.speed = std::max(a.speed, 26.5f); // Explosive Tiger Pounce Leap!
            smashPropsAlongMotion(a.pos + fwd * 1.4f, fwd * 22.0f, 3.0f, true, true);
            if (m_audio) m_audio->playAnimalCall(0, a.pos, 1.05f);
        } else {
            m_animalJumpVel = 7.4f;
            m_animalStompCooldown = 0.75f;
            if (m_audio) m_audio->playImpact(0.45f);
        }
    }
    if (m_animalJumpOffset > 0.0f || m_animalJumpVel > 0.0f) {
        m_animalJumpVel -= 18.5f * dt;
        m_animalJumpOffset += m_animalJumpVel * dt;
        if (m_animalJumpOffset <= 0.0f) {
            m_animalJumpOffset = 0.0f;
            m_animalJumpVel = 0.0f;
            if (isHeavy) {
                const float landR = isBrach ? 6.0f : (isDino ? 4.8f : 3.6f);
                smashPropsAlongMotion(a.pos, fwd * 16.0f, landR, true, true);
                if (m_audio) m_audio->playImpact(isDino ? 1.2f : 0.95f);
            }
        }
    }

    // Charging dinosaurs & stampeding elephants kick up dust plumes & shove cars on impact!
    if (isHeavy && std::abs(a.speed) > (isDino ? 7.5f : 9.5f)) {
        if (isDino) {
            const float ramR = isBrach ? 4.0f : 3.2f;
            for (auto& v : m_vehicles) {
                if (v.isBoat || v.isJet || v.isHeli || v.isDragon) continue;
                if (distanceXZ(v.pos, a.pos + fwd * 1.8f) < ramR) {
                    Vec3 push = normalize(fwd * 0.8f + Vec3{v.pos.x - a.pos.x, 0.0f, v.pos.z - a.pos.z});
                    v.vel = push * std::max(14.0f, std::abs(a.speed) * 1.15f) + Vec3{0.0f, 3.4f, 0.0f};
                    v.health -= 22.0f * dt * 10.0f;
                }
            }
        }
        if (rand01() < dt * 14.0f) {
            spawnParticle(
                a.pos - fwd * 1.1f + Vec3{randRange(-1.1f, 1.1f), 0.20f, randRange(-1.1f, 1.1f)},
                {-fwd.x * 2.5f + randRange(-1.0f, 1.0f), randRange(0.8f, 2.4f), -fwd.z * 2.5f + randRange(-1.0f, 1.0f)},
                {0.58f, 0.52f, 0.42f, 0.72f},
                randRange(0.28f, 0.60f),
                randRange(0.45f, 0.85f),
                0.0f
            );
        }
    }

    // Animate gait & sync player rider seat atop the Giraffe, Elephant, or Dinosaur!
    const float phaseScale = isBrach ? 0.68f : (isTRex ? 0.82f : (isTrike ? 0.96f : (a.species == AnimalSpecies::Elephant ? 1.15f : 1.05f)));
    a.walkPhase += std::abs(a.speed) * dt * phaseScale;
    if (a.walkPhase > TWO_PI * 100.0f) a.walkPhase -= TWO_PI * 100.0f;
    const float tgtStride = clampf(std::abs(a.speed) / (isDino ? 11.0f : (a.species == AnimalSpecies::Elephant ? 8.0f : 10.0f)), 0.0f, 1.45f);
    a.strideAmp = lerpf(a.strideAmp, tgtStride, clampf(dt * 8.0f, 0.0f, 1.0f));
    a.grazePitch = lerpf(a.grazePitch, 0.0f, clampf(dt * 5.0f, 0.0f, 1.0f));

    float seatY = 2.5f, seatFwd = 0.2f;
    switch (a.species) {
        case AnimalSpecies::DinoTRex:          seatY = 2.88f * a.scale; seatFwd = -0.15f * a.scale; break;
        case AnimalSpecies::DinoTriceratops:   seatY = 2.15f * a.scale; seatFwd =  0.22f * a.scale; break;
        case AnimalSpecies::DinoBrachiosaurus: seatY = 4.65f * a.scale; seatFwd =  0.35f * a.scale; break;
        case AnimalSpecies::Elephant:          seatY = 2.28f * a.scale; seatFwd =  0.28f * a.scale; break;
        case AnimalSpecies::Tiger:             seatY = 1.18f * a.scale; seatFwd =  0.08f * a.scale; break;
        default:                               seatY = 2.52f * a.scale; seatFwd =  0.14f * a.scale; break;
    }
    const float bob = std::abs(std::sin(a.walkPhase)) * a.strideAmp * (isDino ? 0.11f : (a.species == AnimalSpecies::Elephant ? 0.07f : 0.085f));
    m_playerPos = a.pos + Vec3{0.0f, seatY + m_animalJumpOffset + bob, 0.0f} + fwd * seatFwd;
    m_playerVel = fwd * a.speed;
    m_playerYaw = a.yaw;
    m_playerStrideAmp = 0.0f;
    m_playerGrounded = (m_animalJumpOffset <= 0.02f);
    g_aux.playerSwimming = false;
    g_aux.playerBoosting = sprinting;
}

// ============================================================================
// GameWorld::tryEnterOrExitVehicle
// ============================================================================
void GameWorld::tryEnterOrExitVehicle() {
    if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        v.playerControlled = false;
        if (v.isAmbulance) {
            v.sirenOn = false;
            v.emsState = 0;
            v.emsTargetPedIdx = -1;
            v.emsTimer = 0.0f;
        }
        m_activeVehicleIdx = -1;

        if (v.isBoat) {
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
        } else if (v.isJet || v.isHeli || v.isDragon) {
            // Safe pilot ejection / dragon dismount!
            Vec3 exitPos = v.pos + leftFromYaw(v.yaw) * 4.2f;
            float surfY = CityWorld::GROUND_LEVEL;
            if (m_city) {
                if (m_city->sampleSupportSurface(exitPos.x, exitPos.z, exitPos.y + 4.0f, surfY)) {
                    exitPos.y = std::max(exitPos.y, surfY + 0.1f);
                }
            }
            m_playerPos = exitPos;
        if (m_audio) m_audio->playCarDoor(v.pos);
            m_playerVel = {v.vel.x * 0.25f, 4.5f, v.vel.z * 0.25f};
            m_playerPrevPos = m_playerPos;
            v.throttleLevel = 0.0f;
            m_hud.statusBanner = v.isDragon
                ? (v.isWaterDragon ? "DISMOUNTED SEA WATER DRAGON!" : "DISMOUNTED FIRE DRAGON!")
                : (v.isHeli ? "EXITED ATTACK CHOPPER!" : "EJECTED FROM STRIKE JET!");
            m_bannerTimer = 2.5f;
            return;
        } else {
            const float exitDist = getVehicleProfile(v.bodyMesh).exitOffset;
            Vec3 exitPos = v.pos + leftFromYaw(v.yaw) * exitDist;
            Vec2 exz{exitPos.x, exitPos.z};
            if (m_city) {
                m_city->resolveCircleCollision(exz, 0.6f, v.pos.y, 1.8f);
                exitPos.x = exz.x;
                exitPos.z = exz.y;
                float exitSurfY = v.pos.y;
                if (m_city->sampleSupportSurface(exz.x, exz.y, v.pos.y, exitSurfY)) {
                    exitPos.y = std::max(0.05f, exitSurfY);
                } else {
                    exitPos.y = std::max(0.05f, m_city->getGroundHeight(exz.x, exz.y));
                }
            }
            m_playerPos = exitPos;
        if (m_audio) m_audio->playCarDoor(v.pos);
        }
        m_playerPrevPos = m_playerPos;
        m_playerVel = v.vel * 0.25f;
        return;
    }

    float bestDist = kInteractRadius + 4.5f;
    int bestIdx = -1;
    for (int i = 0; i < static_cast<int>(m_vehicles.size()); ++i) {
        const Vehicle& v = m_vehicles[static_cast<size_t>(i)];
        if (v.wrecked) continue;
        float maxR = kInteractRadius + ((v.isJet || v.isHeli || v.isDragon) ? 4.8f : (v.isTank ? 2.5f : (v.isTruck ? 1.5f : 0.0f)));
        float d = distanceXZ(v.pos, m_playerPos);
        if (d < maxR && std::abs(v.pos.y - m_playerPos.y) < 4.5f && d < bestDist) {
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
        if (m_audio) {
            if (v.isDragon) m_audio->playAnimalCall(10, v.pos, 1.05f);
            else if (!v.isBoat && !v.isJet && !v.isHeli) m_audio->playCarDoor(v.pos);
        }

        if (v.isAmbulance) {
            // Pause EMS rescue AI cleanly and release any claimed/loaded patient
            if (v.emsTargetPedIdx >= 0 && static_cast<size_t>(v.emsTargetPedIdx) < m_peds.size()) {
                Pedestrian& pat = m_peds[static_cast<size_t>(v.emsTargetPedIdx)];
                pat.emsClaimed = false;
                if (pat.inAmbulance) {
                    pat.inAmbulance = false;
                    Vec3 drop = v.pos + rightFromYaw(v.yaw) * 2.8f;
                    if (m_city) drop.y = std::max(0.10f, m_city->getGroundHeight(drop.x, drop.z));
                    pat.pos = drop;
                    pat.prevPos = drop;
                }
            }
            v.emsState = 0;
            v.emsTargetPedIdx = -1;
            v.emsTimer = 0.0f;
            v.sirenOn = true;
        }

        if (v.isPolice) {
            v.sirenOn = true;
            addWantedHeat(0.95f, "STOLE POLICE VEHICLE");
        } else if (wasOccupied) {
            addWantedHeat(0.25f, "GRAND THEFT AUTO");
        }

        if (v.isDragon) {
            m_hud.statusBanner = v.isWaterDragon
                ? "SEA WATER DRAGON  |  [WASD] WALK/SWIM/FLY  [SPACE] LAUNCH/CLIMB  [LMB] LIGHTNING BOLT  [RMB] CHAIN LIGHTNING"
                : "FIRE DRAGON  |  [WASD] WALK/SWIM/FLY  [SPACE] LAUNCH/CLIMB  [LMB] FIREBALLS  [RMB] FLAME BREATH";
            m_bannerTimer = 6.0f;
        } else if (v.isHeli) {
            m_hud.statusBanner = "AH-64 ATTACK CHOPPER  |  [SPACE/CTRL] ALT  [W/S] FLY  [A/D] TURN  [LMB] DROP BOMBS  [RMB] 20MM";
            m_bannerTimer = 5.5f;
        } else if (v.isJet) {
            m_hud.statusBanner = "F-22 STRIKE JET  |  [W/SHIFT] AFTERBURNER  [A/D] BANK  [SPACE/CTRL] PITCH  [LMB] MISSILES  [RMB] 20MM";
            m_bannerTimer = 5.5f;
        } else if (v.isTank) {
            m_hud.statusBanner = "M1A2 BATTLE TANK  |  [W/A/S/D] TRACKS  [MOUSE] AIM TURRET  [LMB] 120MM CANNON  [F] EXIT";
            m_bannerTimer = 5.0f;
        } else if (v.isBoat) {
            m_hud.statusBanner = v.isPolice ? "HARBOR PATROL BOAT  |  [W/S] THROTTLE  [A/D] RUDDER"
                                            : "SPEEDBOAT  |  [W/S] THROTTLE  [A/D] RUDDER  [F] EXIT";
            m_bannerTimer = 3.0f;
        } else {
            const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
            m_hud.statusBanner = std::string(prof.displayName) + "  |  [W/A/S/D] DRIVE  [SPACE] DRIFT  [SHIFT] NITRO  [F] EXIT";
            m_bannerTimer = 3.0f;
        }
    }
}

// ============================================================================
// GameWorld::addWantedHeat
// ============================================================================
void GameWorld::addWantedHeat(float amount, const char* reason) {
    if (isCityAttackActive()) {
        return;
    }
    m_wantedHeat = clampf(m_wantedHeat + amount, 0.0f, 6.8f);
    m_timeSinceSeenByPolice = 0.0f;
    m_hud.evadingPolice = false;

    int newLevel = 0;
    if (m_wantedHeat >= 6.00f) newLevel = 5;
    else if (m_wantedHeat >= 4.60f) newLevel = 4;
    else if (m_wantedHeat >= 3.20f) newLevel = 3;
    else if (m_wantedHeat >= 1.90f) newLevel = 2;
    else if (m_wantedHeat >= 0.80f) newLevel = 1;

    if (newLevel > m_wantedLevel) {
        m_wantedLevel = newLevel;
        if (m_wantedLevel >= 3) {
            m_policeSpawnTimer = 1.2f;
            m_hud.statusBanner = "WANTED LEVEL " + std::to_string(m_wantedLevel) + " STARS  -  POLICE PURSUIT (" +
                                 (reason ? reason : "CRIME") + ")";
        } else {
            m_hud.statusBanner = "WANTED " + std::to_string(m_wantedLevel) + (m_wantedLevel == 1 ? " STAR" : " STARS") +
                                 " (CAUTION - POLICE NOT PURSUING)  -  " + (reason ? reason : "CRIME");
        }
        m_bannerTimer = 3.5f;
    }
}

// ============================================================================
// GameWorld::spawnParticle & updateParticles & spawnExplosion
// ============================================================================
void GameWorld::spawnParticle(const Vec3& pos, const Vec3& vel, const Vec4& color, float size, float life, float type) {
    if (m_particles.size() >= kMaxParticles) {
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
            p.vel *= std::max(0.0f, 1.0f - 1.4f * dt);
            p.size += dt * 0.45f;
        } else if (p.type < 1.5f) {
            p.vel.y -= 11.5f * dt;
        } else if (p.type > 3.5f) {
            // Type 4: Tiny micro-droplet splash hops up briefly under gravity without blowing up into a big circle
            p.size += dt * 0.22f;
            p.vel.y -= 9.5f * dt;
        } else if (p.type > 2.5f && m_city) {
            // Type 3: Falling rain streak — skip terrain query while high above camera, cull under roofs/bridges, splash on impact
            if (p.pos.y <= m_camera.position.y + 4.0f) {
                if (m_city->isUnderRoofOrBridge(p.pos.x, p.pos.y, p.pos.z)) {
                    m_particles[i] = m_particles.back();
                    m_particles.pop_back();
                    continue;
                }
                float surfY = CityWorld::GROUND_LEVEL;
                if (!m_city->sampleSupportSurface(p.pos.x, p.pos.z, p.pos.y + 1.5f, surfY)) {
                    surfY = sampleOceanWaveHeight(p.pos.x, p.pos.z, m_simTime);
                }
                if (p.pos.y <= surfY + 0.15f) {
                    p.pos.y = surfY + 0.04f;
                    p.vel = {0.0f, randRange(0.70f, 1.25f), 0.0f};
                    p.type = 4.0f;
                    p.size = randRange(0.045f, 0.072f);
                    p.life = randRange(0.10f, 0.17f);
                    p.maxLife = p.life;
                    p.color = {0.88f, 0.94f, 1.00f, clampf(p.color.w * 1.15f, 0.45f, 0.85f)};
                }
            }
        }
        ++i;
    }
}

void GameWorld::spawnDynamicDecal(
    DecalType type, const Vec3& pos, const Vec3& normal, const Vec3& forwardHint,
    float sizeX, float depthY, float sizeZ, const Vec4& colorAlpha,
    float roughOverride, float normStr)
{
    constexpr uint32_t MAX_DYNAMIC_DECALS = 1024;
    Vec3 up = normal.lengthSq() > 1e-4f ? normalize(normal) : Vec3{0.0f, 1.0f, 0.0f};
    Vec3 fwd = forwardHint - up * dot(forwardHint, up);
    if (fwd.lengthSq() < 1e-4f) {
        Vec3 alt = (std::abs(up.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
        fwd = alt - up * dot(alt, up);
    }
    fwd = normalize(fwd);
    Vec3 rightV = normalize(cross(up, fwd));
    fwd = normalize(cross(rightV, up));

    Mat4 m;
    m.m[0]  = rightV.x * sizeX; m.m[1]  = rightV.y * sizeX; m.m[2]  = rightV.z * sizeX; m.m[3]  = 0.0f;
    m.m[4]  = up.x * depthY;    m.m[5]  = up.y * depthY;    m.m[6]  = up.z * depthY;    m.m[7]  = 0.0f;
    m.m[8]  = fwd.x * sizeZ;    m.m[9]  = fwd.y * sizeZ;    m.m[10] = fwd.z * sizeZ;    m.m[11] = 0.0f;
    m.m[12] = pos.x;            m.m[13] = pos.y;            m.m[14] = pos.z;            m.m[15] = 1.0f;

    DecalInstance dec;
    dec.model = m;
    dec.invModel = m.inverse();
    dec.colorAlpha = colorAlpha;
    dec.type = type;
    dec.roughnessOverride = roughOverride;
    dec.normalStrength = normStr;
    dec.seed = randRange(0.0f, 256.0f);

    if (m_dynamicDecals.size() < MAX_DYNAMIC_DECALS) {
        m_dynamicDecals.push_back(dec);
    } else {
        m_dynamicDecals[m_decalRingCursor % MAX_DYNAMIC_DECALS] = dec;
        m_decalRingCursor = (m_decalRingCursor + 1u) % MAX_DYNAMIC_DECALS;
    }
}

void GameWorld::spawnExplosion(const Vec3& pos, float scale, bool fromPlayer) {
    if (m_audio) {
        m_audio->playExplosion(pos, true);
        if (m_screamCooldown <= 0.0f) {
            for (const auto& p : m_peds) {
                if (p.alive && distanceXZ(p.pos, pos) < 38.0f) {
                    m_audio->playPedScream(p.pos, 0.80f);
                    m_screamCooldown = 3.5f;
                    break;
                }
            }
        }
    }
    if (m_city) {
        float craterY = 0.0f;
        Vec3 gn{0.0f, 1.0f, 0.0f};
        if (m_city->sampleSupportSurface(pos.x, pos.z, pos.y, craterY, &gn)) {
            Vec3 craterPos{pos.x, craterY + 0.04f, pos.z};
            float ang = randRange(0.0f, TWO_PI);
            float sz = randRange(4.8f, 6.4f) * scale;
            spawnDynamicDecal(
                DecalType::ExplosionScorch, craterPos, gn, {std::sin(ang), 0.0f, std::cos(ang)},
                sz, 1.6f * scale, sz, {0.05f, 0.05f, 0.055f, 0.94f}, 0.90f, 0.95f
            );
        } else if (m_pendingOceanImpulses.size() < 16) {
            // Massive expanding ocean shockwave crater from water explosion!
            m_pendingOceanImpulses.push_back(GpuOceanInteractor{
                Vec4(pos.x, pos.y, pos.z, 6.5f * scale),
                Vec4(0.0f, -12.0f * scale, 0.0f, -1.85f * scale)
            });
        }
    }

    if (g_aux.explosionLights.size() < 4) {
        g_aux.explosionLights.push_back({pos + Vec3{0.0f, 2.0f * scale, 0.0f}, 0.80f, 0.80f});
    }

    g_aux.lastThreatPos = pos;
    g_aux.threatTimer = 7.0f;

    // Splash damage against the Colossal Ocean Kaiju Titan from player rockets/tank/jet/dragon blasts!
    if (fromPlayer && m_kaiju.active && !m_kaiju.defeated && m_kaiju.phase != 5) {
        const float dK = distanceXZ(pos, m_kaiju.pos);
        if (dK < 34.0f * clampf(scale, 0.8f, 1.8f) && pos.y >= m_kaiju.pos.y - 10.0f && pos.y <= m_kaiju.pos.y + 58.0f) {
            damageKaiju(360.0f * scale, pos, true);
        }
    }
    // Splash damage against the Spectral Pirate Ghost Ship & Ghost Pirates!
    if (fromPlayer && m_ghostRaid.shipActive && !m_ghostRaid.shipSunk && m_ghostRaid.shipPhase != 3) {
        const float dS = distanceXZ(pos, m_ghostRaid.shipPos);
        if (dS < 32.0f * clampf(scale, 0.8f, 1.8f) && pos.y >= m_ghostRaid.shipPos.y - 6.0f && pos.y <= m_ghostRaid.shipPos.y + 34.0f) {
            damageGhostShip(340.0f * scale, pos, true);
        }
    }
    if (fromPlayer && !m_ghostRaid.pirates.empty()) {
        for (int gi = 0; gi < static_cast<int>(m_ghostRaid.pirates.size()); ++gi) {
            const auto& gp = m_ghostRaid.pirates[static_cast<size_t>(gi)];
            if (!gp.spawned || !gp.alive) continue;
            const float dG = distance(gp.pos, pos);
            if (dG < 12.5f * scale) {
                const float falloff = clampf(1.0f - dG / (12.5f * scale), 0.25f, 1.0f);
                damageGhostPirate(gi, 180.0f * scale * falloff, gp.pos + Vec3{0.0f, 1.0f, 0.0f}, true);
            }
        }
    }
    // Splash damage against Wild Sky Dragons (provokes them if hit!)
    if (fromPlayer && !m_wildDragons.empty()) {
        for (int wi = 0; wi < static_cast<int>(m_wildDragons.size()); ++wi) {
            const auto& wd = m_wildDragons[static_cast<size_t>(wi)];
            if (!wd.alive) continue;
            const float dW = distance(wd.pos, pos);
            if (dW < 22.0f * clampf(scale, 0.8f, 1.8f)) {
                damageWildDragon(wi, 320.0f * scale, pos, true);
            }
        }
    }
    // Splash damage against the Colossal 68.5m Giant Lava Monster & Mini Lava Monsters!
    if (fromPlayer && m_lavaBoss.active && !m_lavaBoss.defeated && m_lavaBoss.phase != 3) {
        const float dL = distanceXZ(pos, m_lavaBoss.pos);
        if (dL < 48.0f * clampf(scale, 0.8f, 1.8f) && pos.y >= m_lavaBoss.pos.y - 12.0f && pos.y <= m_lavaBoss.pos.y + 80.0f) {
            damageLavaMonster(350.0f * scale, pos, true);
        }
    }
    if (fromPlayer && !m_lavaBoss.minis.empty()) {
        for (int mi = 0; mi < static_cast<int>(m_lavaBoss.minis.size()); ++mi) {
            const auto& ml = m_lavaBoss.minis[static_cast<size_t>(mi)];
            if (!ml.alive) continue;
            const float dM = distance(ml.pos, pos);
            if (dM < 13.0f * scale) {
                const float falloff = clampf(1.0f - dM / (13.0f * scale), 0.25f, 1.0f);
                damageMiniLavaMonster(mi, 190.0f * scale * falloff, ml.pos + Vec3{0.0f, 1.2f, 0.0f}, true);
            }
        }
    }
    // Splash damage against the Growing Magical Mummy & Undead Skeletons!
    if (fromPlayer && m_pyramid.mummy.active && !m_pyramid.mummy.defeated && m_pyramid.mummy.phase != 3) {
        const float ms = m_pyramid.mummy.scale;
        const float dM = distanceXZ(pos, m_pyramid.mummy.pos);
        if (dM < (10.0f + ms * 1.6f) * clampf(scale, 0.8f, 1.8f) &&
            pos.y >= m_pyramid.mummy.pos.y - 4.0f && pos.y <= m_pyramid.mummy.pos.y + ms * 2.4f + 6.0f) {
            damageMummy(280.0f * scale, pos, true);
        }
    }
    if (fromPlayer && !m_pyramid.skeletons.empty()) {
        for (int ski = 0; ski < static_cast<int>(m_pyramid.skeletons.size()); ++ski) {
            const auto& sk = m_pyramid.skeletons[static_cast<size_t>(ski)];
            if (!sk.alive) continue;
            const float dS = distance(sk.pos, pos);
            if (dS < 12.0f * scale) {
                const float falloff = clampf(1.0f - dS / (12.0f * scale), 0.25f, 1.0f);
                damageSkeleton(ski, 175.0f * scale * falloff, sk.pos + Vec3{0.0f, 1.1f, 0.0f}, true);
            }
        }
    }
    // Splash damage against the Colossal Abominable Snow Monster & Evil Snowmen!
    if (fromPlayer && m_snowBoss.active && !m_snowBoss.defeated && m_snowBoss.phase != 3) {
        const float ys = m_snowBoss.scale;
        const float dY = distanceXZ(pos, m_snowBoss.pos);
        if (dY < (14.0f + ys * 1.35f) * clampf(scale, 0.8f, 1.8f) &&
            pos.y >= m_snowBoss.pos.y - 10.0f && pos.y <= m_snowBoss.pos.y + ys * 2.2f + 10.0f) {
            damageSnowMonster(380.0f * scale, pos, true);
        }
    }
    if (fromPlayer && !m_snowBoss.snowmen.empty()) {
        for (int smi = 0; smi < static_cast<int>(m_snowBoss.snowmen.size()); ++smi) {
            const auto& sm = m_snowBoss.snowmen[static_cast<size_t>(smi)];
            if (!sm.alive) continue;
            const float dS = distance(sm.pos, pos);
            if (dS < 13.0f * scale) {
                const float falloff = clampf(1.0f - dS / (13.0f * scale), 0.25f, 1.0f);
                damageEvilSnowman(smi, 185.0f * scale * falloff, sm.pos + Vec3{0.0f, 1.1f, 0.0f}, true);
            }
        }
    }

    const int fireCnt = static_cast<int>(28.0f * clampf(scale, 0.8f, 1.6f));
    for (int i = 0; i < fireCnt; ++i) {
        Vec3 v{randRange(-8.0f, 8.0f) * scale, randRange(2.5f, 11.5f) * scale, randRange(-8.0f, 8.0f) * scale};
        spawnParticle(
            pos + Vec3{randRange(-1.0f, 1.0f) * scale, randRange(0.0f, 1.2f) * scale, randRange(-1.0f, 1.0f) * scale},
            v,
            {10.5f, randRange(3.2f, 6.2f), 0.7f, 1.0f},
            randRange(0.95f, 2.3f) * scale,
            randRange(0.35f, 0.80f),
            1.0f
        );
    }
    for (int i = 0; i < 26; ++i) {
        Vec3 v{randRange(-16.0f, 16.0f) * scale, randRange(5.0f, 18.0f) * scale, randRange(-16.0f, 16.0f) * scale};
        spawnParticle(
            pos + Vec3{0.0f, 0.6f, 0.0f},
            v,
            {9.0f, 5.5f, 1.5f, 1.0f},
            randRange(0.14f, 0.30f) * scale,
            randRange(0.45f, 1.05f),
            1.0f
        );
    }
    for (int i = 0; i < 22; ++i) {
        Vec3 v{randRange(-3.5f, 3.5f) * scale, randRange(2.5f, 6.5f) * scale, randRange(-3.5f, 3.5f) * scale};
        spawnParticle(
            pos + Vec3{randRange(-1.5f, 1.5f) * scale, randRange(0.4f, 2.0f) * scale, randRange(-1.5f, 1.5f) * scale},
            v,
            {0.14f, 0.13f, 0.13f, 0.78f},
            randRange(1.2f, 2.6f) * scale,
            randRange(1.2f, 2.5f),
            0.0f
        );
    }

    const float kBlastRadius = 11.5f * scale;
    for (auto& ped : m_peds) {
        if (ped.inAmbulance || (!ped.alive && !ped.ragdolled)) continue;
        float d = distance(ped.pos, pos);
        if (d < kBlastRadius) {
            float falloff = clampf(1.0f - d / kBlastRadius, 0.15f, 1.0f);
            if (ped.alive) {
                ped.health -= falloff * 140.0f * scale;
            }
            Vec3 away = ped.pos - pos;
            away.y = 0.0f;
            if (away.lengthSq() < 1e-4f) away = {1.0f, 0.0f, 0.0f};
            else away = normalize(away);
            Vec3 blastVel = away * (6.0f + 14.0f * falloff) + Vec3{0.0f, 4.5f + 8.5f * falloff, 0.0f};
            triggerPedRagdoll(ped, blastVel, 2.6f * falloff + 0.8f, true);
        }
    }
    float playerD = distance(m_playerPos, pos);
    bool inTankArmor = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isTank);
    if (playerD < kBlastRadius && !inTankArmor && !m_debugFlyMode) {
        float dmg = (1.0f - playerD / kBlastRadius) * 48.0f;
        m_hud.health = std::max(0.0f, m_hud.health - dmg);
        m_hud.damageFlashTimer = 0.35f;
    }

    // Damage & collapse nearby destructible buildings, props & vehicles!
    damageEnvironmentAt(pos, 13.5f * scale, 185.0f * scale, fromPlayer);
}

void GameWorld::setValidationCamera(const Vec3& pos, float yaw, float pitch) {
    m_validationCamActive = true;
    m_validationCamPos = pos;
    m_validationCamYaw = yaw;
    m_validationCamPitch = clampf(pitch, -1.35f, 1.35f);
    m_camera.position = pos;
    m_camera.yaw = yaw;
    m_camera.pitch = m_validationCamPitch;
    const Vec3 fwd = normalize(Vec3{
        std::sin(yaw) * std::cos(m_validationCamPitch),
        std::sin(m_validationCamPitch),
        std::cos(yaw) * std::cos(m_validationCamPitch)
    });
    m_camera.forward = fwd;
    m_camera.right = normalize(cross(fwd, Vec3{0.0f, 1.0f, 0.0f}));
    m_camera.up = normalize(cross(m_camera.right, fwd));
}

void GameWorld::clearValidationCamera() {
    m_validationCamActive = false;
}

// ============================================================================
// GameWorld::updateCamera
// ============================================================================
void GameWorld::updateCamera(float dt, const InputState& input) {
    if (m_validationCamActive) {
        m_camera.position = m_validationCamPos;
        m_camera.yaw = m_validationCamYaw;
        m_camera.pitch = m_validationCamPitch;
        const Vec3 fwd = normalize(Vec3{
            std::sin(m_validationCamYaw) * std::cos(m_validationCamPitch),
            std::sin(m_validationCamPitch),
            std::cos(m_validationCamYaw) * std::cos(m_validationCamPitch)
        });
        m_camera.forward = fwd;
        m_camera.right = normalize(cross(fwd, Vec3{0.0f, 1.0f, 0.0f}));
        m_camera.up = normalize(cross(m_camera.right, fwd));
        return;
    }
    const float sens = m_hud.aiming ? 0.0017f : 0.0024f;
    const bool allowLook = input.cursorLocked || input.mouseDown(1);
    const float pitchMin = m_debugFlyMode ? -1.48f : -1.15f;
    const float pitchMax = m_debugFlyMode ?  1.48f :  0.92f;
    if (allowLook) {
        if (std::abs(input.mouseDX()) > 0.01f || std::abs(input.mouseDY()) > 0.01f) {
            m_camera.yaw = wrapAngle(m_camera.yaw - input.mouseDX() * sens);
            m_camera.pitch = clampf(m_camera.pitch - input.mouseDY() * sens, pitchMin, pitchMax);
            g_aux.camManualLookCooldown = 1.6f;
        }
    }
    if (g_aux.camManualLookCooldown > 0.0f) {
        g_aux.camManualLookCooldown = std::max(0.0f, g_aux.camManualLookCooldown - dt);
    }

    if (m_activeRideType >= 0) {
        if (m_activeRideType == 2 && g_aux.camManualLookCooldown <= 0.15f) {
            // Smooth front-row Roller Coaster 3D climb/dive orientation tracking!
            float trackYaw = yawFromDirXZ(m_rideFwd.x, m_rideFwd.z);
            float trackPitch = clampf(std::asin(clampf(m_rideFwd.y, -0.78f, 0.78f)) - (m_camera.firstPerson ? 0.04f : 0.12f), -0.95f, 0.85f);
            m_camera.yaw = approachAngle(m_camera.yaw, trackYaw, dt * 4.8f);
            m_camera.pitch = lerpf(m_camera.pitch, trackPitch, clampf(dt * 4.5f, 0.0f, 1.0f));
        } else if (m_activeRideType == 1 && g_aux.camManualLookCooldown <= 0.15f) {
            // Gentle carousel forward sweep
            m_camera.yaw = approachAngle(m_camera.yaw, m_playerYaw, dt * 2.8f);
        }
    } else if (m_activeAnimalIdx >= 0 && m_activeAnimalIdx < static_cast<int>(m_animals.size())) {
        const Animal& a = m_animals[static_cast<size_t>(m_activeAnimalIdx)];
        if (g_aux.camManualLookCooldown <= 0.0f && std::abs(a.speed) > 1.5f &&
            !(a.species == AnimalSpecies::Sloth && a.climbState > 0)) {
            m_camera.yaw = approachAngle(m_camera.yaw, a.yaw, dt * 2.6f);
            m_camera.pitch = lerpf(m_camera.pitch, -0.16f, clampf(dt * 2.4f, 0.0f, 1.0f));
        }
    } else if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        if (v.isJet || v.isHeli || v.isDragon) {
            if (g_aux.camManualLookCooldown <= 0.35f) {
                m_camera.yaw = approachAngle(m_camera.yaw, v.yaw, dt * (v.isHeli ? 3.2f : 4.2f));
                float idealPitch = v.isHeli ? -0.26f : clampf(-v.pitch - 0.14f, -0.85f, 0.72f);
                m_camera.pitch = lerpf(m_camera.pitch, idealPitch, clampf(dt * 3.6f, 0.0f, 1.0f));
            }
        } else if (!v.isTank && g_aux.camManualLookCooldown <= 0.0f && std::abs(v.speed) > 2.5f) {
            float targetCamYaw = (v.speed >= -1.0f) ? v.yaw : wrapAngle(v.yaw + PI);
            m_camera.yaw = approachAngle(m_camera.yaw, targetCamYaw, dt * 2.4f);
            float idealPitch = v.isBoat ? -0.17f : (v.bodyMesh == MeshID::SemiBoxTruckBody ? -0.20f : -0.15f);
            m_camera.pitch = lerpf(m_camera.pitch, idealPitch, clampf(dt * 2.2f, 0.0f, 1.0f));
        }
    }

    const float effectivePitch = m_debugFlyMode
        ? clampf(m_camera.pitch, -1.48f, 1.48f)
        : clampf(m_camera.pitch + m_recoilPitch, -1.25f, 1.15f);
    const Vec3 lookFwd = normalize(Vec3{
        std::sin(m_camera.yaw) * std::cos(effectivePitch),
        std::sin(effectivePitch),
        std::cos(m_camera.yaw) * std::cos(effectivePitch)
    });
    const Vec3 lookRight = normalize(cross(lookFwd, Vec3{0.0f, 1.0f, 0.0f}));
    const Vec3 lookUp = cross(lookRight, lookFwd);

    float targetFovDeg = 62.0f;
    if (m_hud.aiming) {
        targetFovDeg = 44.0f;
    } else if (m_activeRideType >= 0) {
        // Exhilarating speed-driven FOV expansion on Cyclone Coaster drops & Sky-Drop freefall!
        float thrillFactor = clampf(m_rideSpeedMs / 30.0f, 0.0f, 1.0f);
        targetFovDeg = (m_activeRideType == 2 || m_activeRideType == 3)
            ? (64.0f + thrillFactor * 15.0f)
            : 64.0f;
    } else if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        float spdFactor = clampf(std::abs(v.speed) / 48.0f, 0.0f, 1.0f);
        targetFovDeg = 63.0f + spdFactor * 11.5f + (g_aux.playerBoosting ? 4.5f : 0.0f);
    }
    m_camera.fovY = lerpf(m_camera.fovY, targetFovDeg * DEG2RAD, clampf(dt * 8.0f, 0.0f, 1.0f));

    if (m_debugFlyMode) {
        // Pure unobstructed noclip free-camera (no wall pushback or ground clamp!)
        m_camera.position = m_playerPos + Vec3{0.0f, 1.62f, 0.0f};
    } else if (m_camera.firstPerson) {
        if (m_activeRideType >= 0) {
            // Unobstructed seated on-ride 1st-person POV!
            m_camera.position = m_playerPos + Vec3{0.0f, 1.12f, 0.0f};
        } else if (m_activeAnimalIdx >= 0 && m_activeAnimalIdx < static_cast<int>(m_animals.size())) {
            // Towering 1st-person Giraffe / Elephant rider POV!
            m_camera.position = m_playerPos + Vec3{0.0f, 1.38f, 0.0f};
        } else if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            if (v.isDragon) {
                m_camera.position = v.pos + Vec3{0.0f, 3.85f, 0.0f} + forwardFromYaw(v.yaw) * 1.45f;
            } else if (v.isHeli) {
                m_camera.position = v.pos + Vec3{0.0f, 2.20f, 0.0f} + forwardFromYaw(v.yaw) * 2.15f;
            } else if (v.isJet) {
                m_camera.position = v.pos + Vec3{0.0f, 2.55f, 0.0f} + forwardFromYaw(v.yaw) * 3.10f;
            } else if (v.isTank) {
                m_camera.position = v.pos + Vec3{0.0f, 2.95f, 0.0f} + forwardFromYaw(v.turretYaw) * 0.65f;
            } else {
                float fpY = v.isBoat ? 1.55f : (v.bodyMesh == MeshID::SemiBoxTruckBody ? 2.15f : 1.28f);
                float fpZ = (v.bodyMesh == MeshID::SemiBoxTruckBody) ? 2.20f : 0.20f;
                m_camera.position = v.pos + Vec3{0.0f, fpY, 0.0f} + forwardFromYaw(v.yaw) * fpZ;
            }
        } else {
            m_camera.position = m_playerPos + Vec3{0.0f, 1.62f, 0.0f};
        }
    } else {
        Vec3 pivot = m_playerPos + Vec3{0.0f, 1.62f, 0.0f};
        float desiredDist = 4.6f;
        float shoulderOffset = 0.42f;

        if (m_activeRideType >= 0) {
            pivot = m_playerPos + Vec3{0.0f, 0.95f, 0.0f};
            desiredDist = (m_activeRideType == 0) ? 7.8f : ((m_activeRideType == 3) ? 8.4f : 5.8f);
            shoulderOffset = 0.0f;
        } else if (m_activeAnimalIdx >= 0 && m_activeAnimalIdx < static_cast<int>(m_animals.size())) {
            const AnimalSpecies sp = m_animals[static_cast<size_t>(m_activeAnimalIdx)].species;
            pivot = m_playerPos + Vec3{0.0f, (sp == AnimalSpecies::DinoBrachiosaurus) ? 1.6f : (sp == AnimalSpecies::Sloth ? 0.85f : 1.05f), 0.0f};
            desiredDist = (sp == AnimalSpecies::DinoBrachiosaurus) ? 15.5f
                        : (sp == AnimalSpecies::DinoTRex)          ? 11.4f
                        : (sp == AnimalSpecies::DinoTriceratops)   ? 10.2f
                        : (sp == AnimalSpecies::Tiger)             ?  6.0f
                        : (sp == AnimalSpecies::Sloth)             ?  4.8f
                        : (sp == AnimalSpecies::Elephant)          ?  7.8f : 7.4f;
            shoulderOffset = 0.0f;
        } else if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& v = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            float spdFactor = clampf(std::abs(v.speed) / 45.0f, 0.0f, 1.0f);
            if (v.isBoat) {
                pivot = v.pos + Vec3{0.0f, 2.05f, 0.0f};
                desiredDist = 9.4f + spdFactor * 3.0f;
                shoulderOffset = 0.0f;
            } else {
                const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
                pivot = v.pos + Vec3{0.0f, prof.camPivotY, 0.0f};
                desiredDist = prof.camBaseDist + spdFactor * 2.6f;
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

        const bool inUnderground = m_city && m_city->isInsideUndergroundBase(pivot);
        if (m_city && rayLen > 0.1f && m_activeRideType < 0 && !m_playerInParkElevator && !inUnderground) {
            float hitD = 0.0f;
            Vec3 hitN{};
            if (m_city->raycastBuildings(pivot, rayVec / rayLen, rayLen + 0.45f, hitD, hitN)) {
                safeDist = std::max(0.85f, hitD - 0.50f);
            }
        }

        if (safeDist < g_aux.camCurrentDist) {
            g_aux.camCurrentDist = lerpf(g_aux.camCurrentDist, safeDist, clampf(dt * 24.0f, 0.0f, 1.0f));
        } else {
            g_aux.camCurrentDist = lerpf(g_aux.camCurrentDist, safeDist, clampf(dt * 7.5f, 0.0f, 1.0f));
        }

        Vec3 camPos = pivot - lookFwd * g_aux.camCurrentDist + lookRight * (shoulderOffset * clampf(g_aux.camCurrentDist / desiredDist, 0.2f, 1.0f));

        const SeaCaveInfo* camSeaCave = nullptr;
        const bool inSeaCave = m_city && m_city->isInsideSeaCave(pivot, &camSeaCave);
        if (inUnderground && m_city) {
            const auto& ub = m_city->undergroundBase();
            camPos.x = clampf(camPos.x, ub.baseCenter.x - ub.halfW + 0.6f, ub.baseCenter.x + ub.halfW - 0.6f);
            camPos.z = clampf(camPos.z, ub.baseCenter.z - ub.halfD + 0.6f, ub.baseCenter.z + ub.halfD - 0.6f);
            camPos.y = clampf(camPos.y, ub.baseFloorY + 0.55f, ub.baseFloorY + ub.ceilingH - 0.85f);
        } else if (!m_playerInParkElevator) {
            float minCamY = sampleOceanWaveHeight(camPos.x, camPos.z, m_simTime) + 0.65f;
            if (m_city) {
                float camSurfY = 0.0f;
                if (m_city->sampleSupportSurface(camPos.x, camPos.z, pivot.y, camSurfY)) {
                    minCamY = std::max(minCamY, camSurfY + 0.45f);
                }
            }
            if (camPos.y < minCamY) camPos.y = minCamY;
            if (inSeaCave && camSeaCave) {
                camPos.y = std::min(camPos.y, camSeaCave->floorY + 7.2f);
            }
        }

        m_camera.position = camPos;
    }

    // Seismic camera shake (Kaiju stomps, roars & emergence — suppressed during static validation captures!)
    if (!m_validationCamActive && g_aux.camShake > 0.001f) {
        g_aux.camShake = std::max(0.0f, g_aux.camShake - dt * 1.45f);
        const float amp = g_aux.camShake * 0.42f;
        m_camera.position.x += std::sin(m_simTime * 41.0f) * amp;
        m_camera.position.y += std::cos(m_simTime * 53.0f) * amp * 0.85f;
        m_camera.position.z += std::sin(m_simTime * 47.0f + 1.3f) * amp;
    }

    m_camera.forward = lookFwd;
    m_camera.right = lookRight;
    m_camera.up = lookUp;
}

// ============================================================================
// Pirate Sea Cave Ancient Kaiju Egg & Colossal 48m Ocean Kaiju City Rampage!
// ============================================================================
void GameWorld::triggerKaijuDemo(const std::string& mode) {
    if (mode == "city") {
        awakenOceanKaiju(true);
    } else if (mode == "ocean") {
        awakenOceanKaiju(false);
        // Advance immediately to dramatic mid-emergence towering half out of the crashing ocean surf!
        m_kaiju.phase = 1;
        m_kaiju.phaseTimer = 5.4f;
        m_kaiju.pos.y = -4.2f;
        m_kaiju.prevPos = m_kaiju.pos;
        m_kaiju.roarAmp = 1.25f;
        m_kaiju.prevRoarAmp = 1.25f;
    }
}

void GameWorld::awakenOceanKaiju(bool instantCityRampage) {
    if (m_kaiju.active && !m_kaiju.defeated) return;

    m_kaiju.eggActive = false;
    m_kaiju.eggTaken  = true;
    m_kaiju.active    = true;
    m_kaiju.defeated  = false;
    m_kaiju.health    = m_kaiju.maxHealth;
    m_kaiju.damageFlash = 0.0f;
    m_kaiju.walkPhase = 0.0f;
    m_kaiju.prevWalkPhase = 0.0f;
    m_kaiju.strideAmp = 0.25f;
    m_kaiju.prevStrideAmp = 0.25f;
    m_kaiju.roarAmp = 1.10f;
    m_kaiju.prevRoarAmp = 1.10f;
    m_kaiju.pitch = 0.0f; m_kaiju.prevPitch = 0.0f;
    m_kaiju.roll  = 0.0f; m_kaiju.prevRoll  = 0.0f;
    m_kaiju.phaseTimer = 0.0f;
    m_kaiju.stepTimer = 0.0f;
    m_kaiju.breathCooldown = 6.5f;
    m_kaiju.breathTimer = 0.0f;
    m_kaiju.beamActive = 0.0f;
    m_kaiju.roarAudioTimer = 0.0f;
    m_kaiju.collapseProgress = 0.0f;
    m_kaiju.buildingsSmashed = 0;
    m_kaiju.targetBldgIdx = -1;

    if (instantCityRampage) {
        // Place towering 48m Kaiju straight in Downtown charging an electric-cyan Atomic Breath at skyscrapers!
        const float kx = -28.0f, kz = 48.0f;
        const float ky = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(kx, kz)) : CityWorld::GROUND_LEVEL;
        m_kaiju.pos = {kx, ky, kz};
        m_kaiju.prevPos = m_kaiju.pos;
        m_kaiju.yaw = 3.14159f; // Facing North (-Z) straight into Downtown skyline!
        m_kaiju.prevYaw = m_kaiju.yaw;
        m_kaiju.phase = 4; // Atomic Breath showcase right into Downtown!
        m_kaiju.breathTimer = 2.4f;
        m_kaiju.beamActive = 1.0f;
        m_kaiju.roarAmp = 1.30f;
        m_kaiju.prevRoarAmp = 1.30f;
        m_kaiju.targetPos = {-12.0f, ky + 34.0f, -62.0f};
        m_kaiju.beamEndPos = m_kaiju.targetPos;
    } else {
        // Spawn deep offshore directly in front of the Pirate Sea Cave mouth facing North toward the city!
        Vec3 spawnXZ{318.0f, 0.0f, 755.0f};
        float spawnYaw = 3.14159f; // North (-Z) toward South Beach & Downtown skyline!
        if (m_city && !m_city->seaCaves().empty()) {
            const auto& pc = m_city->seaCaves()[0];
            const Vec3 seaOut = forwardFromYaw(pc.yaw);
            spawnXZ = pc.mouthPos + seaOut * 138.0f;
            spawnYaw = std::atan2(-seaOut.x, -seaOut.z); // Facing directly back toward the Pirate Cave & City!
        }
        m_kaiju.pos = {spawnXZ.x, -44.0f, spawnXZ.z};
        m_kaiju.prevPos = m_kaiju.pos;
        m_kaiju.yaw = spawnYaw;
        m_kaiju.prevYaw = spawnYaw;
        m_kaiju.phase = 1; // Colossal Ocean Emergence!
    }

    m_playerCash += 5000;
    m_hud.score  += 2500;
    g_aux.camShake = 1.65f;
    m_hud.statusBanner = "YOU TOOK THE KAIJU EGG! (+$5000)  A GINORMOUS KAIJU IS RISING FROM THE OCEAN!!";
    m_bannerTimer = 6.8f;

    if (m_audio) {
        m_audio->playThunder(1.40f);
        m_audio->playAnimalCall(10, m_kaiju.pos + Vec3{0.0f, 38.0f, 0.0f}, 1.40f);
    }
    if (m_pendingOceanImpulses.size() < 16) {
        m_pendingOceanImpulses.push_back(GpuOceanInteractor{
            Vec4(m_kaiju.pos.x, 0.0f, m_kaiju.pos.z, 26.0f),
            Vec4(0.0f, -18.0f, 0.0f, -2.5f)
        });
    }
}

bool GameWorld::rayHitKaiju(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const {
    if (!m_kaiju.active || m_kaiju.defeated || m_kaiju.phase == 5) return false;

    const Vec3 kFwd = forwardFromYaw(m_kaiju.yaw);
    struct KaijuSphere {
        Vec3 center;
        float radius;
        bool weakspot;
    };
    const KaijuSphere spheres[5] = {
        { m_kaiju.pos + kFwd * 10.5f + Vec3{0.0f, 39.5f, 0.0f}, 11.5f, true  }, // Head & glowing jaws (1.75x crit!)
        { m_kaiju.pos + kFwd *  2.5f + Vec3{0.0f, 27.5f, 0.0f}, 16.0f, false }, // Upper chest, dorsal spines & arms
        { m_kaiju.pos                + Vec3{0.0f, 12.0f, 0.0f}, 15.0f, false }, // Lower torso, pelvis & legs
        { m_kaiju.pos - kFwd * 17.5f + Vec3{0.0f, 10.5f, 0.0f}, 12.5f, false }, // Thick tail base
        { m_kaiju.pos - kFwd * 30.0f + Vec3{0.0f,  8.5f, 0.0f},  9.0f, false }, // Whipping tail mid/tip
    };

    bool hit = false;
    float bestT = maxDist;
    bool bestWeak = false;
    for (const auto& s : spheres) {
        float t = 0.0f;
        if (raySphereHit(orig, dir, s.center, s.radius, bestT, t)) {
            bestT = t;
            bestWeak = s.weakspot;
            hit = true;
        }
    }
    if (hit) {
        outT = bestT;
        outWeakspot = bestWeak;
        return true;
    }
    return false;
}

void GameWorld::damageKaiju(float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (!m_kaiju.active || m_kaiju.defeated || m_kaiju.phase == 5) return;
    const float prevFlash = m_kaiju.damageFlash;
    m_kaiju.health = std::max(0.0f, m_kaiju.health - dmg);
    m_kaiju.damageFlash = fromPlayer ? 1.0f : std::max(m_kaiju.damageFlash, 0.22f);
    if (fromPlayer) {
        m_hud.hitMarkerTimer = 0.22f;
        if (m_audio && prevFlash < 0.72f) {
            m_audio->playImpact(0.95f, hitPos, true);
        }
    }
    const int sparkCount = fromPlayer ? 7 : 2;
    for (int k = 0; k < sparkCount; ++k) {
        spawnParticle(hitPos, {randRange(-10.0f, 10.0f), randRange(2.5f, 12.0f), randRange(-10.0f, 10.0f)},
                      (k < 2) ? Vec4{1.00f, 0.92f, 0.35f, 1.0f} : Vec4{0.16f, 0.94f, 1.00f, 1.0f},
                      fromPlayer ? randRange(0.55f, 1.35f) : randRange(0.32f, 0.72f),
                      fromPlayer ? randRange(0.32f, 0.68f) : randRange(0.22f, 0.42f), 1.0f);
    }
    if (m_kaiju.health <= 0.0f) {
        m_kaiju.phase = 5; // Colossal Meltdown Collapse!
        m_kaiju.phaseTimer = 0.0f;
        m_kaiju.beamActive = 0.0f;
        m_kaiju.collapseProgress = 0.0f;
        m_playerCash += 50000;
        m_hud.score  += 25000;
        g_aux.camShake = 2.0f;
        m_hud.statusBanner = "OCEAN KAIJU TITAN DEFEATED!!  +$50,000 BOUNTY  +25,000 PTS!";
        m_bannerTimer = 7.5f;
        if (m_audio) {
            m_audio->playBuildingCollapse(m_kaiju.pos, true);
            m_audio->playThunder(1.50f);
        }
        spawnExplosion(m_kaiju.pos + Vec3{0.0f, 24.0f, 0.0f}, 2.4f, false);
    }
}

void GameWorld::updatePirateEggAndKaiju(float dt, const InputState& input) {
    g_aux.kaijuEggPrompt.clear();

    // 1. Pirate Sea Cave Bioluminescent Ancient Kaiju Egg Interaction!
    if (m_kaiju.eggActive) {
        m_kaiju.eggPulsePhase += dt * 2.8f;
        const float distToPlayer = distance(m_playerPos, m_kaiju.eggPos);
        if (distToPlayer < 46.0f && rand01() < dt * 7.5f) {
            spawnParticle(
                m_kaiju.eggPos + Vec3{randRange(-0.55f, 0.55f), randRange(0.25f, 1.35f), randRange(-0.55f, 0.55f)},
                {randRange(-0.3f, 0.3f), randRange(0.6f, 1.5f), randRange(-0.3f, 0.3f)},
                {0.14f, 0.94f, 1.00f, 0.92f}, randRange(0.10f, 0.22f), randRange(0.75f, 1.45f), 1.0f
            );
        }
        if (distToPlayer < 6.4f) {
            g_aux.kaijuEggPrompt = "PRESS [E] TO TAKE THE ANCIENT KAIJU EGG";
            if (input.wasPressed('E')) {
                awakenOceanKaiju(false);
            }
        }
    }

    // Sync HUD Boss State
    m_hud.hasKaijuEgg = m_kaiju.eggTaken;
    if (!m_kaiju.active || m_kaiju.defeated) {
        m_hud.kaijuActive = false;
        m_hud.kaijuHealth = 0.0f;
        m_hud.kaijuStatusText.clear();
        return;
    }

    m_hud.kaijuActive    = true;
    m_hud.kaijuHealth    = m_kaiju.health;
    m_hud.kaijuMaxHealth = m_kaiju.maxHealth;

    // Save previous-frame transform & skinning state for razor-sharp TAA motion vectors!
    m_kaiju.prevPos       = m_kaiju.pos;
    m_kaiju.prevYaw       = m_kaiju.yaw;
    m_kaiju.prevPitch     = m_kaiju.pitch;
    m_kaiju.prevRoll      = m_kaiju.roll;
    m_kaiju.prevWalkPhase = m_kaiju.walkPhase;
    m_kaiju.prevStrideAmp = m_kaiju.strideAmp;
    m_kaiju.prevRoarAmp   = m_kaiju.roarAmp;
    m_kaiju.damageFlash   = std::max(0.0f, m_kaiju.damageFlash - dt * 3.5f);
    m_kaiju.phaseTimer   += dt;
    m_kaiju.roarAudioTimer = std::max(0.0f, m_kaiju.roarAudioTimer - dt);

    auto pickNextCityBuilding = [&]() -> int {
        if (!m_city) return -1;
        const auto& bldgs = m_city->destructibleBuildings();
        int bestIdx = -1;
        float bestScore = 1e9f;
        for (int bi = 0; bi < static_cast<int>(bldgs.size()); ++bi) {
            const auto& db = bldgs[static_cast<size_t>(bi)];
            if (db.state != 0) continue;
            // Prioritize towering Downtown skyscrapers & city buildings over tiny sheds!
            const float d = distanceXZ(m_kaiju.pos, db.center);
            const float heightBonus = (db.scale.y >= 24.0f) ? 0.58f : ((db.scale.y >= 12.0f) ? 0.80f : 1.15f);
            const float score = d * heightBonus;
            if (score < bestScore) {
                bestScore = score;
                bestIdx = bi;
            }
        }
        return bestIdx;
    };

    auto triggerSeismicStomp = [&](bool inWater) {
        const float distCam = distanceXZ(m_kaiju.pos, m_camera.position);
        if (distCam < 440.0f) {
            const float prox = clampf(1.0f - distCam / 440.0f, 0.0f, 1.0f);
            g_aux.camShake = std::max(g_aux.camShake, 0.28f + 1.15f * prox * prox);
        }
        if (m_audio && distCam < 520.0f) {
            if (inWater) m_audio->playSplash(m_kaiju.pos, 1.35f);
            else         m_audio->playImpact(1.40f, m_kaiju.pos, true);
        }
        // Shockwave dust or ocean spray ring around the colossal stomping foot!
        for (int k = 0; k < 14; ++k) {
            const float a = (TWO_PI * float(k)) / 14.0f;
            const Vec3 p = m_kaiju.pos + Vec3{std::cos(a) * 10.5f, inWater ? 1.5f : 1.2f, std::sin(a) * 10.5f};
            const Vec4 col = inWater ? Vec4{0.82f, 0.94f, 1.00f, 0.88f} : Vec4{0.46f, 0.42f, 0.36f, 0.78f};
            spawnParticle(p, {std::cos(a) * 14.0f, randRange(4.0f, 12.0f), std::sin(a) * 14.0f},
                          col, randRange(2.4f, 4.8f), randRange(1.0f, 1.9f), 0.0f);
        }
        // Smash street props & fling nearby vehicles spinning!
        smashPropsAlongMotion(m_kaiju.pos, forwardFromYaw(m_kaiju.yaw) * 16.0f, 19.0f, true, false);
        for (auto& v : m_vehicles) {
            if (v.wrecked || v.isDragon) continue;
            const float dv = distanceXZ(v.pos, m_kaiju.pos);
            if (dv < 21.0f && dv > 0.1f) {
                const Vec3 away = normalize(Vec3{v.pos.x - m_kaiju.pos.x, 0.0f, v.pos.z - m_kaiju.pos.z});
                v.vel += away * 24.0f + Vec3{0.0f, 11.5f, 0.0f};
                v.health -= 55.0f;
                if (v.health <= 0.0f) {
                    v.wrecked = true;
                    v.occupiedByAI = false;
                    spawnExplosion(v.pos + Vec3{0.0f, 1.2f, 0.0f}, 1.0f, false);
                }
            }
        }
        // Panic city crowds within 190m!
        g_aux.lastThreatPos = m_kaiju.pos;
        g_aux.threatTimer = 10.0f;
        for (auto& ped : m_peds) {
            if (ped.alive && !ped.isCop && distanceXZ(ped.pos, m_kaiju.pos) < 190.0f) {
                ped.panicked = true;
                ped.stateTimer = randRange(7.0f, 12.0f);
            }
        }
    };

    // ---- PHASE 1: Colossal Emergence Straight Out of the Ocean! ----
    if (m_kaiju.phase == 1) {
        m_hud.kaijuStatusText = "OCEAN KAIJU TITAN  -  RISING FROM THE ABYSS!";
        const float t01 = clampf(m_kaiju.phaseTimer / 7.2f, 0.0f, 1.0f);
        const float ease = t01 * t01 * (3.0f - 2.0f * t01);
        m_kaiju.pos.y = lerpf(-44.0f, -4.5f, ease);
        m_kaiju.walkPhase += dt * 1.4f;
        m_kaiju.strideAmp = lerpf(m_kaiju.strideAmp, 0.35f, clampf(dt * 2.5f, 0.0f, 1.0f));
        m_kaiju.roarAmp   = lerpf(m_kaiju.roarAmp, (t01 > 0.58f) ? 1.35f : 0.45f, clampf(dt * 3.0f, 0.0f, 1.0f));

        // Colossal boiling ocean spray plumes & bioluminescent plasma mist!
        for (int k = 0; k < 4; ++k) {
            const float a = randRange(0.0f, TWO_PI);
            const float r = randRange(6.0f, 22.0f);
            spawnParticle(
                {m_kaiju.pos.x + std::cos(a) * r, randRange(0.4f, 4.5f), m_kaiju.pos.z + std::sin(a) * r},
                {std::cos(a) * randRange(5.0f, 14.0f), randRange(12.0f, 28.0f), std::sin(a) * randRange(5.0f, 14.0f)},
                (k == 0) ? Vec4{0.18f, 0.94f, 1.00f, 0.95f} : Vec4{0.86f, 0.95f, 1.00f, 0.85f},
                randRange(3.2f, 6.8f), randRange(1.1f, 2.2f), (k == 0) ? 1.0f : 0.0f
            );
        }
        if (m_kaiju.phaseTimer > 4.4f && m_kaiju.roarAudioTimer <= 0.0f) {
            m_kaiju.roarAudioTimer = 5.0f;
            g_aux.camShake = 1.55f;
            if (m_audio) {
                m_audio->playThunder(1.45f);
                m_audio->playAnimalCall(10, m_kaiju.pos + Vec3{0.0f, 40.0f, 0.0f}, 1.45f);
            }
        }
        if (t01 >= 1.0f) {
            m_kaiju.phase = 2; // Wading Ashore!
            m_kaiju.phaseTimer = 0.0f;
            m_hud.statusBanner = "THE OCEAN KAIJU IS WADING ASHORE TOWARD DOWNTOWN!!";
            m_bannerTimer = 5.5f;
        }
        return;
    }

    // ---- PHASE 5: Colossal Meltdown Collapse ----
    if (m_kaiju.phase == 5) {
        m_hud.kaijuStatusText = "OCEAN KAIJU TITAN  -  COLLAPSING!";
        m_kaiju.collapseProgress = std::min(1.0f, m_kaiju.collapseProgress + dt / 5.5f);
        const float e = m_kaiju.collapseProgress * m_kaiju.collapseProgress;
        m_kaiju.pitch = e * 1.38f;
        m_kaiju.roll  = e * 0.45f;
        m_kaiju.pos.y -= dt * 3.8f;
        m_kaiju.strideAmp = 0.0f;
        m_kaiju.roarAmp = (1.0f - m_kaiju.collapseProgress) * 1.1f;
        if (rand01() < dt * 8.0f) {
            spawnExplosion(m_kaiju.pos + Vec3{randRange(-12.0f, 12.0f), randRange(4.0f, 28.0f), randRange(-12.0f, 12.0f)}, 1.4f, false);
        }
        if (m_kaiju.collapseProgress >= 1.0f) {
            m_kaiju.defeated = true;
            m_kaiju.active = false;
        }
        return;
    }

    // ---- PHASE 4: Blazing 150m Electric-Cyan Atomic Plasma Breath Attack! ----
    if (m_kaiju.phase == 4) {
        m_hud.kaijuStatusText = "OCEAN KAIJU TITAN  -  ATOMIC PLASMA BREATH!!";
        m_kaiju.breathTimer -= dt;
        m_kaiju.walkPhase += dt * 0.8f;
        m_kaiju.strideAmp = lerpf(m_kaiju.strideAmp, 0.12f, clampf(dt * 4.0f, 0.0f, 1.0f));
        m_kaiju.roarAmp   = lerpf(m_kaiju.roarAmp, 1.40f, clampf(dt * 5.0f, 0.0f, 1.0f));

        // Rotate smoothly toward target building
        const Vec3 toT = m_kaiju.targetPos - m_kaiju.pos;
        const float desYaw = std::atan2(toT.x, toT.z);
        const float dYaw = wrapAngle(desYaw - m_kaiju.yaw);
        m_kaiju.yaw = wrapAngle(m_kaiju.yaw + clampf(dYaw, -0.75f * dt, 0.75f * dt));

        const Vec3 kFwd = forwardFromYaw(m_kaiju.yaw);
        const Vec3 mouthPos = m_kaiju.pos + kFwd * 11.5f + Vec3{0.0f, 40.5f, 0.0f};
        m_kaiju.beamActive = 1.0f;

        // Sweep beam slightly across the target skyscraper facade!
        const Vec3 rightV = rightFromYaw(m_kaiju.yaw);
        const float sweep = std::sin(m_simTime * 2.6f) * 8.5f;
        m_kaiju.beamEndPos = m_kaiju.targetPos + rightV * sweep;

        // Emit blazing thick 2.15m-radius electric-cyan plasma beam + inner white-hot core!
        m_laserBeams.push_back(LaserBeamFx{mouthPos, m_kaiju.beamEndPos, 0.10f, 0.10f, 2.15f});
        m_laserBeams.push_back(LaserBeamFx{mouthPos, m_kaiju.beamEndPos, 0.08f, 0.08f, 0.85f});

        // Continuous plasma firestorm & building demolition at beam impact!
        m_kaiju.stepTimer -= dt;
        if (m_kaiju.stepTimer <= 0.0f) {
            m_kaiju.stepTimer = 0.24f;
            damageEnvironmentAt(m_kaiju.beamEndPos, 28.0f, 460.0f, false);
            spawnExplosion(m_kaiju.beamEndPos, 1.65f, false);
            g_aux.camShake = std::max(g_aux.camShake, 0.85f);
        }
        for (int k = 0; k < 5; ++k) {
            spawnParticle(
                m_kaiju.beamEndPos + Vec3{randRange(-5.0f, 5.0f), randRange(-4.0f, 6.0f), randRange(-5.0f, 5.0f)},
                {randRange(-18.0f, 18.0f), randRange(6.0f, 24.0f), randRange(-18.0f, 18.0f)},
                {0.18f, 0.96f, 1.00f, 1.0f}, randRange(1.8f, 4.2f), randRange(0.35f, 0.75f), 1.0f
            );
        }

        if (m_kaiju.breathTimer <= 0.0f) {
            m_kaiju.beamActive = 0.0f;
            m_kaiju.phase = 3;
            m_kaiju.phaseTimer = 0.0f;
            m_kaiju.breathCooldown = randRange(8.5f, 12.5f);
            m_kaiju.targetBldgIdx = -1;
        }
        return;
    }

    // ---- PHASE 2 (Wading Ashore) & PHASE 3 (Full City Destruction Rampage!) ----
    m_kaiju.beamActive = 0.0f;
    m_kaiju.breathCooldown = std::max(0.0f, m_kaiju.breathCooldown - dt);
    m_kaiju.roarAmp = lerpf(m_kaiju.roarAmp, 0.15f, clampf(dt * 2.2f, 0.0f, 1.0f));

    const bool inWater = (m_city && m_city->isWater(m_kaiju.pos.x, m_kaiju.pos.z));
    if (m_kaiju.phase == 2 && !inWater) {
        m_kaiju.phase = 3;
        m_kaiju.phaseTimer = 0.0f;
        m_hud.statusBanner = "EMERGENCY ALERT: OCEAN KAIJU REACHED THE CITY — BUILDINGS UNDER ATTACK!!";
        m_bannerTimer = 5.5f;
    }
    m_hud.kaijuStatusText = (m_kaiju.phase == 2)
        ? "OCEAN KAIJU TITAN  -  WADING ASHORE!"
        : ("OCEAN KAIJU TITAN  -  ATTACKING CITY! (" + std::to_string(m_kaiju.buildingsSmashed) + " BUILDINGS SMASHED)");

    // Select or refresh nearest intact destructible city building!
    if (m_city) {
        const auto& bldgs = m_city->destructibleBuildings();
        if (m_kaiju.targetBldgIdx < 0 || m_kaiju.targetBldgIdx >= static_cast<int>(bldgs.size()) ||
            bldgs[static_cast<size_t>(m_kaiju.targetBldgIdx)].state != 0) {
            m_kaiju.targetBldgIdx = pickNextCityBuilding();
        }
        if (m_kaiju.targetBldgIdx >= 0) {
            const auto& db = bldgs[static_cast<size_t>(m_kaiju.targetBldgIdx)];
            m_kaiju.targetPos = db.center + Vec3{0.0f, std::min(db.scale.y * 0.55f, 36.0f), 0.0f};
        } else {
            // Patrol Downtown core if city already flattened!
            m_kaiju.targetPos = {std::sin(m_simTime * 0.15f) * 140.0f, 12.0f, std::cos(m_simTime * 0.15f) * 140.0f};
        }
    }

    // Steer & march colossally toward target!
    const Vec3 toGoal = m_kaiju.targetPos - m_kaiju.pos;
    const float distGoal = std::sqrt(toGoal.x * toGoal.x + toGoal.z * toGoal.z);
    const float desYaw = std::atan2(toGoal.x, toGoal.z);
    const float dYaw = wrapAngle(desYaw - m_kaiju.yaw);
    m_kaiju.yaw = wrapAngle(m_kaiju.yaw + clampf(dYaw, -0.62f * dt, 0.62f * dt));

    const float marchSpeed = inWater ? 10.0f : 11.0f;
    const Vec3 fwd = forwardFromYaw(m_kaiju.yaw);
    m_kaiju.pos.x += fwd.x * marchSpeed * dt;
    m_kaiju.pos.z += fwd.z * marchSpeed * dt;

    float targetY = -3.8f;
    if (m_city) {
        const float gh = m_city->getGroundHeight(m_kaiju.pos.x, m_kaiju.pos.z);
        targetY = inWater ? std::max(gh, -4.5f) : std::max(CityWorld::GROUND_LEVEL, gh);
    }
    m_kaiju.pos.y = lerpf(m_kaiju.pos.y, targetY, clampf(dt * 3.8f, 0.0f, 1.0f));

    // Step colossal bipedal stride cycle & trigger seismic stomps on every footplant!
    const float prevSin = std::sin(m_kaiju.walkPhase);
    m_kaiju.walkPhase += dt * (inWater ? 1.35f : 1.55f);
    m_kaiju.strideAmp = lerpf(m_kaiju.strideAmp, 1.10f, clampf(dt * 3.0f, 0.0f, 1.0f));
    const float curSin = std::sin(m_kaiju.walkPhase);
    if ((prevSin < 0.0f && curSin >= 0.0f) || (prevSin > 0.0f && curSin <= 0.0f)) {
        triggerSeismicStomp(inWater);
    }

    // Smash buildings on contact!
    if (m_kaiju.targetBldgIdx >= 0 && distGoal < 34.0f) {
        m_kaiju.roarAmp = 1.30f;
        const Vec3 smashPos = m_kaiju.targetPos;
        damageEnvironmentAt(smashPos, 30.0f, 680.0f, false);
        spawnExplosion(smashPos, 1.85f, false);
        ++m_kaiju.buildingsSmashed;
        g_aux.camShake = std::max(g_aux.camShake, 1.25f);
        if (m_audio && m_kaiju.roarAudioTimer <= 0.0f) {
            m_kaiju.roarAudioTimer = 4.2f;
            m_audio->playAnimalCall(10, m_kaiju.pos + Vec3{0.0f, 40.0f, 0.0f}, 1.35f);
        }
    }

    // Trigger Electric-Cyan Atomic Plasma Breath against tall city buildings ahead!
    if (m_kaiju.phase == 3 && m_kaiju.breathCooldown <= 0.0f && m_kaiju.targetBldgIdx >= 0 &&
        distGoal > 36.0f && distGoal < 155.0f && std::abs(dYaw) < 0.42f) {
        m_kaiju.phase = 4;
        m_kaiju.phaseTimer = 0.0f;
        m_kaiju.breathTimer = 3.1f;
        m_kaiju.stepTimer = 0.05f;
        if (m_audio) {
            m_audio->playThunder(1.40f);
            m_audio->playAnimalCall(10, m_kaiju.pos + Vec3{0.0f, 42.0f, 0.0f}, 1.45f);
        }
    }
}

// ============================================================================
// Fairgrounds Cave Cursed Pirate Treasure Chest -> Arriving Ghost Ship & Ghost Pirate Raid!
// ============================================================================
void GameWorld::triggerGhostShipDemo(const std::string& mode) {
    if (mode == "chest") {
        m_ghostRaid.chestOpened = true;
        m_ghostRaid.chestOpenProgress = 1.0f;
        m_ghostRaid.prevChestOpenProgress = 1.0f;
    } else if (mode == "cave") {
        summonPirateGhostShip(false);
    } else if (mode == "port" || mode == "raid") {
        summonPirateGhostShip(mode == "raid");
        if (mode == "port") {
            const float wy = sampleOceanWaveHeight(26.0f, 318.0f, m_simTime);
            m_ghostRaid.shipPos = {26.0f, wy, 318.0f};
            m_ghostRaid.prevShipPos = m_ghostRaid.shipPos;
            m_ghostRaid.shipYaw = PI;
            m_ghostRaid.prevShipYaw = PI;
            m_ghostRaid.shipWaypointIdx = 3;
            m_ghostRaid.shipVoyageTimer = 10.0f;
        }
    }
}

void GameWorld::summonPirateGhostShip(bool instantDockedRaid) {
    m_ghostRaid.chestOpened = true;
    m_ghostRaid.shipActive = true;
    m_ghostRaid.shipSunk = false;
    m_ghostRaid.raidCompleted = false;
    m_ghostRaid.shipHealth = m_ghostRaid.shipMaxHealth;
    m_ghostRaid.shipDamageFlash = 0.0f;
    m_ghostRaid.sinkProgress = 0.0f;
    m_ghostRaid.cannonTimer = 2.6f;
    m_ghostRaid.hornTimer = 0.0f;
    m_ghostRaid.shipWaypointIdx = 0;
    m_ghostRaid.shipVoyageTimer = 0.0f;
    m_ghostRaid.piratesLanded = false;
    m_ghostRaid.pirates.clear();

    if (instantDockedRaid) {
        const float waveY = sampleOceanWaveHeight(26.0f, 260.0f, m_simTime);
        m_ghostRaid.shipPhase = 2; // Docked at Harbor Port & raiding the city!
        m_ghostRaid.shipPos = {26.0f, waveY, 260.0f};
        m_ghostRaid.prevShipPos = m_ghostRaid.shipPos;
        m_ghostRaid.shipYaw = 2.18f;
        m_ghostRaid.prevShipYaw = m_ghostRaid.shipYaw;
        m_ghostRaid.chestOpenProgress = 1.0f;
        m_ghostRaid.prevChestOpenProgress = 1.0f;
    } else {
        // Spawn right outside the Fairgrounds Treasure Cave mouth in deep open water, then sail along the coast into Port!
        Vec2 spawnXZ{-385.0f, 718.0f};
        if (m_ghostRaid.chestActive) {
            const Vec3 caveFwd = forwardFromYaw(m_ghostRaid.chestYaw);
            spawnXZ = {m_ghostRaid.chestPos.x + caveFwd.x * 84.0f,
                       m_ghostRaid.chestPos.z + caveFwd.z * 84.0f};
            if (m_city) {
                // Ensure deep open water clearance well offshore of the sandy cave beach & surf line
                for (int step = 0; step < 16; ++step) {
                    const bool deepEnough = m_city->isWater(spawnXZ.x, spawnXZ.y) &&
                                            m_city->getWaterDepth(spawnXZ.x, spawnXZ.y) >= 3.5f &&
                                            m_city->isWater(spawnXZ.x - 18.0f, spawnXZ.y - 16.0f) &&
                                            m_city->isWater(spawnXZ.x + 18.0f, spawnXZ.y - 16.0f);
                    if (deepEnough) break;
                    spawnXZ.x += caveFwd.x * 8.0f;
                    spawnXZ.y += caveFwd.z * 8.0f;
                }
            }
        }
        const float waveY = sampleOceanWaveHeight(spawnXZ.x, spawnXZ.y, m_simTime);
        m_ghostRaid.shipPhase = 1; // Materialized outside the Fairgrounds Treasure Cave -> sailing to Harbor Port!
        m_ghostRaid.shipPos = {spawnXZ.x, waveY, spawnXZ.y};
        m_ghostRaid.prevShipPos = m_ghostRaid.shipPos;
        // Orient initially East-Southeast in full dramatic profile looking straight out of the treasure cave mouth!
        m_ghostRaid.shipYaw = yawFromDirXZ(1.0f, 0.22f);
        m_ghostRaid.prevShipYaw = m_ghostRaid.shipYaw;
        m_ghostRaid.shipWaypointIdx = 0;
        m_ghostRaid.shipVoyageTimer = 0.0f;

        // Materialize in a towering ring of cursed emerald sea mist right outside the treasure cave!
        for (int k = 0; k < 24; ++k) {
            const float a = (TWO_PI * float(k)) / 24.0f;
            const float r = randRange(8.0f, 22.0f);
            spawnParticle(
                m_ghostRaid.shipPos + Vec3{std::cos(a) * r, randRange(0.5f, 8.5f), std::sin(a) * r},
                {std::cos(a) * randRange(2.0f, 6.0f), randRange(2.5f, 7.5f), std::sin(a) * randRange(2.0f, 6.0f)},
                {0.16f, 0.96f, 0.68f, 0.85f}, randRange(2.8f, 6.2f), randRange(1.4f, 2.8f), 1.0f
            );
        }
    }

    // Spawn 24 Spectral Ghost Pirates (4 towering Cursed Captains + 20 cutlass/flintlock raiders!)
    static const Vec2 kPortLandingPts[8] = {
        { -6.0f, 224.0f}, { 58.0f, 224.0f}, { -6.0f, 200.0f}, { 58.0f, 200.0f},
        { 14.0f, 178.0f}, { 38.0f, 178.0f}, {-66.0f, 218.0f}, {122.0f, 218.0f}
    };
    static const Vec2 kCityRaidWaypoints[10] = {
        { 24.0f, 150.0f}, {-24.0f, 146.0f}, { 80.0f, 146.0f}, {  0.0f,  96.0f}, { 56.0f,  96.0f},
        {-54.0f,  96.0f}, {  0.0f,  36.0f}, { 64.0f,  36.0f}, {-64.0f,  36.0f}, { 16.0f, -24.0f}
    };
    m_ghostRaid.pirates.reserve(24);
    for (int i = 0; i < 24; ++i) {
        GhostPirate gp{};
        gp.id = g_aux.nextEntityId++;
        const Vec2 lp = kPortLandingPts[i % 8];
        const float ox = randRange(-2.6f, 2.6f);
        const float oz = randRange(-2.6f, 2.6f);
        float py = CityWorld::GROUND_LEVEL;
        if (m_city) {
            if (!m_city->sampleSupportSurface(lp.x + ox, lp.y + oz, 4.0f, py)) {
                py = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(lp.x + ox, lp.y + oz));
            }
        }
        gp.isCaptain = (i % 6 == 0);
        gp.heightScale = gp.isCaptain ? 1.14f : randRange(0.96f, 1.06f);
        gp.health = gp.isCaptain ? 175.0f : 95.0f;
        gp.pos = {lp.x + ox, py, lp.y + oz};
        gp.prevPos = gp.pos;
        gp.yaw = PI + randRange(-0.45f, 0.45f);
        gp.prevYaw = gp.yaw;
        gp.walkPhase = randRange(0.0f, TWO_PI);
        gp.prevWalkPhase = gp.walkPhase;
        gp.targetXZ = kCityRaidWaypoints[i % 10] + Vec2{randRange(-14.0f, 14.0f), randRange(-14.0f, 14.0f)};
        gp.stateTimer = randRange(4.0f, 9.0f);
        gp.shotCooldown = randRange(1.2f, 3.2f);
        gp.spawnDelay = instantDockedRaid ? 0.0f : (0.35f * float(i));
        gp.spawned = instantDockedRaid;
        if (instantDockedRaid) {
            // Spread pirates visually right across the Harbor piers & Harbor Promenade for instant raid showcases!
            const Vec2 spreadPos = (i < 8)
                ? (lp + Vec2{ox, oz})
                : (kCityRaidWaypoints[i % 6] + Vec2{randRange(-12.0f, 12.0f), randRange(-8.0f, 8.0f)});
            float sy = CityWorld::GROUND_LEVEL;
            if (m_city && !m_city->sampleSupportSurface(spreadPos.x, spreadPos.y, 4.0f, sy)) {
                sy = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(spreadPos.x, spreadPos.y));
            }
            gp.pos = {spreadPos.x, sy, spreadPos.y};
            gp.prevPos = gp.pos;
        }
        m_ghostRaid.pirates.push_back(gp);
    }
    if (instantDockedRaid) m_ghostRaid.piratesLanded = true;

    m_playerCash += 10000;
    m_hud.score  += 2000;
    g_aux.camShake = 1.15f;
    m_hud.statusBanner = instantDockedRaid
        ? "THE PIRATE GHOST SHIP HAS ARRIVED AT THE PORT — GHOST PIRATES ARE ATTACKING THE CITY!!"
        : "CURSED TREASURE UNLOCKED! (+$10,000)  A PIRATE GHOST SHIP APPEARED OUTSIDE THE CAVE & IS SAILING TO PORT!!";
    m_bannerTimer = 7.0f;

    // Erupt cursed emerald mist & golden treasure sparks from the opened chest!
    for (int k = 0; k < 28; ++k) {
        const bool isGold = (k % 2 == 0);
        spawnParticle(
            m_ghostRaid.chestPos + Vec3{randRange(-0.6f, 0.6f), randRange(0.5f, 1.0f), randRange(-0.4f, 0.4f)},
            {randRange(-2.5f, 2.5f), randRange(2.2f, 6.4f), randRange(-2.5f, 2.5f)},
            isGold ? Vec4{1.00f, 0.84f, 0.18f, 1.0f} : Vec4{0.14f, 0.98f, 0.68f, 0.96f},
            randRange(0.18f, 0.46f), randRange(0.85f, 1.75f), 1.0f
        );
    }
    if (m_audio) {
        m_audio->playThunder(1.35f);
        m_audio->playCasinoWin(m_ghostRaid.chestPos);
    }
    if (m_pendingOceanImpulses.size() < 16) {
        m_pendingOceanImpulses.push_back(GpuOceanInteractor{
            Vec4(m_ghostRaid.shipPos.x, 0.0f, m_ghostRaid.shipPos.z, 22.0f),
            Vec4(0.0f, -12.0f, 0.0f, -2.0f)
        });
    }
}

bool GameWorld::rayHitGhostShip(const Vec3& orig, const Vec3& dir, float maxDist, float& outT) const {
    if (!m_ghostRaid.shipActive || m_ghostRaid.shipSunk || m_ghostRaid.shipPhase == 3) return false;
    const Vec3 fwd = forwardFromYaw(m_ghostRaid.shipYaw);
    const Vec3 centers[3] = {
        m_ghostRaid.shipPos + fwd * 12.0f + Vec3{0.0f, 7.5f, 0.0f},  // Bow & foremast
        m_ghostRaid.shipPos               + Vec3{0.0f, 11.5f, 0.0f}, // Midships & mainmast
        m_ghostRaid.shipPos - fwd * 13.0f + Vec3{0.0f, 9.0f, 0.0f},  // Stern quarterdeck & mizzen
    };
    const float radii[3] = { 10.5f, 13.5f, 11.0f };
    bool hit = false;
    float bestT = maxDist;
    for (int i = 0; i < 3; ++i) {
        float t = 0.0f;
        if (raySphereHit(orig, dir, centers[i], radii[i], bestT, t)) {
            bestT = t;
            hit = true;
        }
    }
    if (hit) {
        outT = bestT;
        return true;
    }
    return false;
}

void GameWorld::damageGhostShip(float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (!m_ghostRaid.shipActive || m_ghostRaid.shipSunk || m_ghostRaid.shipPhase == 3) return;
    const float prevFlash = m_ghostRaid.shipDamageFlash;
    m_ghostRaid.shipHealth = std::max(0.0f, m_ghostRaid.shipHealth - dmg);
    m_ghostRaid.shipDamageFlash = fromPlayer ? 1.0f : std::max(m_ghostRaid.shipDamageFlash, 0.22f);
    if (fromPlayer) {
        m_hud.hitMarkerTimer = 0.22f;
        if (m_audio && prevFlash < 0.72f) m_audio->playImpact(0.90f, hitPos, true);
    }
    const int sparkCount = fromPlayer ? 7 : 2;
    for (int k = 0; k < sparkCount; ++k) {
        spawnParticle(hitPos, {randRange(-9.0f, 9.0f), randRange(2.0f, 10.0f), randRange(-9.0f, 9.0f)},
                      {0.18f, 0.98f, 0.68f, 1.0f},
                      fromPlayer ? randRange(0.45f, 1.15f) : randRange(0.28f, 0.65f),
                      fromPlayer ? randRange(0.35f, 0.75f) : randRange(0.22f, 0.45f), 1.0f);
    }
    if (m_ghostRaid.shipHealth <= 0.0f) {
        m_ghostRaid.shipPhase = 3; // Sinking into the abyss!
        m_ghostRaid.sinkProgress = 0.0f;
        m_playerCash += 15000;
        m_hud.score  += 10000;
        g_aux.camShake = 1.65f;
        m_hud.statusBanner = "PIRATE GHOST SHIP SUNK!!  +$15,000 BOUNTY!  FINISH OFF ANY REMAINING GHOST PIRATES!";
        m_bannerTimer = 6.5f;
        if (m_audio) {
            m_audio->playThunder(1.40f);
            m_audio->playSplash(m_ghostRaid.shipPos, 1.45f);
        }
        spawnExplosion(m_ghostRaid.shipPos + Vec3{0.0f, 9.0f, 0.0f}, 2.0f, false);
    }
}

void GameWorld::damageGhostPirate(int pirateIdx, float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (pirateIdx < 0 || pirateIdx >= static_cast<int>(m_ghostRaid.pirates.size())) return;
    GhostPirate& gp = m_ghostRaid.pirates[static_cast<size_t>(pirateIdx)];
    if (!gp.spawned || !gp.alive) return;
    gp.health -= dmg;
    if (fromPlayer) m_hud.hitMarkerTimer = 0.18f;
    const int sparkCount = fromPlayer ? 8 : 3;
    for (int k = 0; k < sparkCount; ++k) {
        spawnParticle(hitPos, {randRange(-3.5f, 3.5f), randRange(1.2f, 4.8f), randRange(-3.5f, 3.5f)},
                      {0.18f, 0.98f, 0.68f, 0.96f}, randRange(0.14f, 0.34f), randRange(0.32f, 0.70f), 1.0f);
    }
    if (gp.health <= 0.0f) {
        gp.alive = false;
        gp.dissolving = true;
        gp.dissolveProgress = 0.0f;
        const int reward = gp.isCaptain ? 500 : 250;
        if (fromPlayer) {
            m_playerCash += reward;
            m_hud.score  += gp.isCaptain ? 650 : 350;
            m_hud.statusBanner = gp.isCaptain
                ? "GHOST PIRATE CAPTAIN BANISHED! +$500"
                : "GHOST PIRATE BANISHED! +$250";
            m_bannerTimer = 2.0f;
            if (m_audio) m_audio->playImpact(0.70f, hitPos, true);
        }
        for (int k = 0; k < 16; ++k) {
            spawnParticle(gp.pos + Vec3{randRange(-0.4f, 0.4f), randRange(0.3f, 1.7f), randRange(-0.4f, 0.4f)},
                          {randRange(-3.2f, 3.2f), randRange(2.0f, 6.5f), randRange(-3.2f, 3.2f)},
                          (k < 6) ? Vec4{1.00f, 0.86f, 0.24f, 1.0f} : Vec4{0.16f, 0.98f, 0.68f, 0.98f},
                          randRange(0.18f, 0.45f), randRange(0.45f, 0.95f), 1.0f);
        }
    }
}

void GameWorld::updatePirateChestAndGhostShip(float dt, const InputState& input) {
    g_aux.pirateChestPrompt.clear();

    // 1. Fairgrounds Sea Cave Interactive Cursed Pirate Treasure Chest!
    if (m_ghostRaid.chestActive) {
        m_ghostRaid.chestPulsePhase += dt * 3.1f;
        m_ghostRaid.prevChestOpenProgress = m_ghostRaid.chestOpenProgress;
        if (m_ghostRaid.chestOpened) {
            m_ghostRaid.chestOpenProgress = std::min(1.0f, m_ghostRaid.chestOpenProgress + dt * 1.65f);
        }
        const float distChest = distance(m_playerPos, m_ghostRaid.chestPos);
        if (distChest < 52.0f && rand01() < dt * (m_ghostRaid.chestOpened ? 5.0f : 9.0f)) {
            const bool goldSpark = (rand01() < 0.55f);
            spawnParticle(
                m_ghostRaid.chestPos + Vec3{randRange(-0.75f, 0.75f), randRange(0.45f, 1.15f), randRange(-0.45f, 0.45f)},
                {randRange(-0.35f, 0.35f), randRange(0.65f, 1.75f), randRange(-0.35f, 0.35f)},
                goldSpark ? Vec4{1.00f, 0.84f, 0.20f, 0.96f} : Vec4{0.16f, 0.98f, 0.68f, 0.92f},
                randRange(0.10f, 0.24f), randRange(0.65f, 1.35f), 1.0f
            );
        }
        if (!m_ghostRaid.chestOpened && distChest < 6.4f) {
            g_aux.pirateChestPrompt = "PRESS [E] TO OPEN THE CURSED PIRATE TREASURE CHEST";
            if (input.wasPressed('E')) {
                summonPirateGhostShip(false);
            }
        }
    }

    // Count living / remaining Ghost Pirates
    int piratesRemaining = 0;
    for (const auto& gp : m_ghostRaid.pirates) {
        if (gp.alive) ++piratesRemaining;
    }

    const bool raidRunning = m_ghostRaid.shipActive || piratesRemaining > 0;
    if (!raidRunning) {
        m_hud.ghostRaidActive = false;
        m_hud.ghostShipHealth = 0.0f;
        m_hud.ghostPiratesRemaining = 0;
        m_hud.ghostPiratesTotal = 0;
        m_hud.ghostRaidStatusText.clear();
        return;
    }

    // 2. Spectral Pirate Ghost Ship Navigation, Wave Buoyancy & Harbor Bombardment!
    if (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk) {
        m_ghostRaid.prevShipPos   = m_ghostRaid.shipPos;
        m_ghostRaid.prevShipYaw   = m_ghostRaid.shipYaw;
        m_ghostRaid.prevShipPitch = m_ghostRaid.shipPitch;
        m_ghostRaid.prevShipRoll  = m_ghostRaid.shipRoll;
        m_ghostRaid.shipDamageFlash = std::max(0.0f, m_ghostRaid.shipDamageFlash - dt * 3.2f);

        const float waveY = sampleOceanWaveHeight(m_ghostRaid.shipPos.x, m_ghostRaid.shipPos.z, m_simTime);
        const float wavePitch = 0.032f * std::sin(m_simTime * 1.35f + 0.4f);
        const float waveRoll  = 0.048f * std::cos(m_simTime * 1.05f);

        if (m_ghostRaid.shipPhase == 1) {
            // Sailing from right outside the Fairgrounds Treasure Cave -> around the southern headland -> straight into Harbor Port!
            static const Vec2 kGhostShipRoute[4] = {
                {-210.0f, 755.0f}, // 0: Sail East past the Fairgrounds cliffs & Sunset Pier Amusement Park in deep water
                {  26.0f, 710.0f}, // 1: Sweep around the southern headland into the wide Harbor Bay entrance
                {  26.0f, 445.0f}, // 2: Turn North into the open Harbor Port shipping channel
                {  26.0f, 260.0f}  // 3: Glide into the Harbor Port berth!
            };
            m_ghostRaid.shipVoyageTimer += dt;
            const int wpIdx = std::clamp(m_ghostRaid.shipWaypointIdx, 0, 3);
            const Vec2 wp = kGhostShipRoute[wpIdx];
            const Vec2 toWp{wp.x - m_ghostRaid.shipPos.x, wp.y - m_ghostRaid.shipPos.z};
            const float distWp = toWp.length();

            // Dramatic sail-unfurl acceleration right outside the cave (lets player step out and watch it set sail!),
            // then steady 22 m/s coastal voyage slowing gently to 12.5 m/s on final Harbor berth approach.
            const float unfurlRamp = smoothstep(0.4f, 4.0f, m_ghostRaid.shipVoyageTimer);
            float cruiseSpd = lerpf(3.0f, 22.0f, unfurlRamp);
            if (wpIdx == 3) {
                cruiseSpd = lerpf(11.5f, 22.0f, clampf(distWp / 85.0f, 0.0f, 1.0f));
            }

            float targetYaw = m_ghostRaid.shipYaw;
            if (distWp > 1.5f) {
                targetYaw = yawFromDirXZ(toWp.x, toWp.y);
            }
            // Begin smoothly swinging broadside as we glide into the final Harbor Port berth!
            if (wpIdx == 3 && distWp < 58.0f) {
                const float berthBlend = clampf((58.0f - distWp) / 58.0f, 0.0f, 1.0f);
                const float berthSmooth = berthBlend * berthBlend * (3.0f - 2.0f * berthBlend);
                const float dBerth = wrapAngle(2.18f - targetYaw);
                targetYaw = wrapAngle(targetYaw + dBerth * berthSmooth);
            }
            const float yawErr = wrapAngle(targetYaw - m_ghostRaid.shipYaw);
            const float maxTurn = 0.62f * dt;
            m_ghostRaid.shipYaw = wrapAngle(m_ghostRaid.shipYaw + clampf(yawErr, -maxTurn, maxTurn));

            // Advance along the heading (or directly toward the final berth once swinging broadside)
            Vec2 moveDir = (wpIdx == 3 && distWp < 58.0f && distWp > 0.1f)
                ? (toWp / distWp)
                : Vec2{std::sin(m_ghostRaid.shipYaw), std::cos(m_ghostRaid.shipYaw)};
            const float stepDist = (wpIdx == 3) ? std::min(distWp, cruiseSpd * dt) : (cruiseSpd * dt);
            Vec2 nextXZ{m_ghostRaid.shipPos.x + moveDir.x * stepDist, m_ghostRaid.shipPos.z + moveDir.y * stepDist};
            if (m_city && wpIdx < 3) {
                // Keep deep-water hull clearance away from southern coastal headlands
                const Vec2 probeXZ{nextXZ.x + moveDir.x * 16.0f, nextXZ.y + moveDir.y * 16.0f};
                if (!m_city->isWater(probeXZ.x, probeXZ.y) || m_city->getWaterDepth(probeXZ.x, probeXZ.y) < 2.2f) {
                    nextXZ.y += 10.0f * dt;
                }
            }
            m_ghostRaid.shipPos.x = nextXZ.x;
            m_ghostRaid.shipPos.z = nextXZ.y;
            m_ghostRaid.shipPos.y = sampleOceanWaveHeight(m_ghostRaid.shipPos.x, m_ghostRaid.shipPos.z, m_simTime);
            m_ghostRaid.shipPitch = wavePitch - 0.022f * unfurlRamp;
            m_ghostRaid.shipRoll  = waveRoll + clampf(yawErr * 0.14f, -0.09f, 0.09f);

            // Giant GPU ocean wake impulse + eerie emerald sea mist pouring from bow!
            if (rand01() < dt * 12.0f && m_pendingOceanImpulses.size() < 16) {
                const Vec3 sFwd = forwardFromYaw(m_ghostRaid.shipYaw);
                const Vec3 bow = m_ghostRaid.shipPos + sFwd * 19.0f;
                m_pendingOceanImpulses.push_back(GpuOceanInteractor{
                    Vec4(bow.x, 0.0f, bow.z, 16.0f),
                    Vec4(sFwd.x * 12.0f, -8.5f, sFwd.z * 12.0f, -1.6f)
                });
            }

            const float newDistWp = Vec2{wp.x - m_ghostRaid.shipPos.x, wp.y - m_ghostRaid.shipPos.z}.length();
            if (wpIdx < 3 && newDistWp < 38.0f) {
                m_ghostRaid.shipWaypointIdx = wpIdx + 1;
            } else if (wpIdx == 3 && newDistWp <= 2.5f) {
                m_ghostRaid.shipPhase = 2; // Arrived at Port! Unleash Ghost Pirates!
                m_ghostRaid.piratesLanded = true;
                g_aux.camShake = std::max(g_aux.camShake, 0.95f);
                m_hud.statusBanner = "THE PIRATE GHOST SHIP HAS ARRIVED AT THE PORT — GHOST PIRATES ARE ATTACKING THE CITY!!";
                m_bannerTimer = 7.0f;
                if (m_audio) {
                    m_audio->playThunder(1.40f);
                    m_audio->playSplash(m_ghostRaid.shipPos, 1.30f);
                }
            }
        } else if (m_ghostRaid.shipPhase == 2) {
            // Berthed ominously at Harbor Port, bobbing on waves & firing cursed emerald broadside cannonballs!
            m_ghostRaid.shipPos.y = waveY;
            m_ghostRaid.shipYaw   = approachAngle(m_ghostRaid.shipYaw, 2.18f, dt * 0.65f);
            m_ghostRaid.shipPitch = wavePitch;
            m_ghostRaid.shipRoll  = waveRoll;

            m_ghostRaid.cannonTimer -= dt;
            if (m_ghostRaid.cannonTimer <= 0.0f) {
                m_ghostRaid.cannonTimer = randRange(3.8f, 5.8f);
                // Fire a blazing emerald-green spectral cannonball toward the waterfront or player!
                const Vec3 sFwd = forwardFromYaw(m_ghostRaid.shipYaw);
                const Vec3 sRight = rightFromYaw(m_ghostRaid.shipYaw);
                const Vec3 gunPos = m_ghostRaid.shipPos + sRight * 7.4f + sFwd * randRange(-7.0f, 7.0f) + Vec3{0.0f, 3.8f, 0.0f};
                Vec3 tgt = (distanceXZ(m_playerPos, m_ghostRaid.shipPos) < 220.0f && !m_debugFlyMode)
                    ? (m_playerPos + Vec3{randRange(-8.0f, 8.0f), 0.5f, randRange(-8.0f, 8.0f)})
                    : Vec3{randRange(-48.0f, 96.0f), 1.5f, randRange(90.0f, 178.0f)};
                Vec3 toTgt = tgt - gunPos;
                const float horizD = std::max(12.0f, std::sqrt(toTgt.x * toTgt.x + toTgt.z * toTgt.z));
                const float flightT = clampf(horizD / 62.0f, 0.45f, 2.8f);
                Vec3 cVel{toTgt.x / flightT, (toTgt.y + 0.5f * kGravity * flightT * flightT) / flightT, toTgt.z / flightT};

                Projectile cb{};
                cb.pos = gunPos;
                cb.prevPos = gunPos;
                cb.vel = cVel;
                cb.life = flightT + 0.35f;
                cb.damage = 75.0f;
                cb.blastRadius = 11.0f;
                cb.kind = 1; // Explosive cannonball arc
                cb.fromPlayer = false;
                m_projectiles.push_back(cb);

                if (m_audio && distanceXZ(m_ghostRaid.shipPos, m_camera.position) < 420.0f) {
                    m_audio->playGunshot(4);
                }
                for (int s = 0; s < 10; ++s) {
                    spawnParticle(gunPos, sRight * randRange(6.0f, 16.0f) + Vec3{randRange(-2.5f, 2.5f), randRange(1.0f, 5.0f), randRange(-2.5f, 2.5f)},
                                  {0.18f, 0.98f, 0.68f, 1.0f}, randRange(0.55f, 1.35f), randRange(0.35f, 0.75f), 1.0f);
                }
            }
        } else if (m_ghostRaid.shipPhase == 3) {
            // Sinking beneath the harbor waves in swirling spectral green fire!
            m_ghostRaid.sinkProgress = std::min(1.0f, m_ghostRaid.sinkProgress + dt / 6.5f);
            const float e = m_ghostRaid.sinkProgress * m_ghostRaid.sinkProgress;
            m_ghostRaid.shipPos.y = waveY - e * 28.0f;
            m_ghostRaid.shipPitch = e * 0.58f;
            m_ghostRaid.shipRoll  = e * 0.65f;
            if (rand01() < dt * 10.0f) {
                spawnParticle(
                    m_ghostRaid.shipPos + Vec3{randRange(-12.0f, 12.0f), randRange(1.0f, 14.0f), randRange(-16.0f, 16.0f)},
                    {randRange(-5.0f, 5.0f), randRange(6.0f, 16.0f), randRange(-5.0f, 5.0f)},
                    {0.18f, 0.98f, 0.68f, 0.96f}, randRange(1.4f, 3.4f), randRange(0.75f, 1.55f), 1.0f
                );
            }
            if (m_ghostRaid.sinkProgress >= 1.0f) {
                m_ghostRaid.shipSunk = true;
                m_ghostRaid.shipActive = false;
            }
        }

        // Ambient eerie emerald ghost-ship sea mist & lantern embers rising around the hull
        if (distanceXZ(m_ghostRaid.shipPos, m_camera.position) < 420.0f && rand01() < dt * 14.0f) {
            spawnParticle(
                m_ghostRaid.shipPos + Vec3{randRange(-14.0f, 14.0f), randRange(0.4f, 5.5f), randRange(-18.0f, 18.0f)},
                {randRange(-1.8f, 1.8f), randRange(0.8f, 2.8f), randRange(-1.8f, 1.8f)},
                {0.16f, 0.94f, 0.68f, 0.52f}, randRange(2.4f, 5.2f), randRange(1.4f, 2.8f), 0.0f
            );
        }
    }

    // 3. 24 Spectral Ghost Pirates Swarming Ashore & Attacking the City + Player!
    if (m_ghostRaid.piratesLanded) {
        for (auto& gp : m_ghostRaid.pirates) {
            gp.prevPos = gp.pos;
            gp.prevYaw = gp.yaw;
            gp.prevWalkPhase = gp.walkPhase;
            gp.prevStrideAmp = gp.strideAmp;
            gp.prevSwingPhase = gp.swingPhase;

            if (!gp.spawned) {
                gp.spawnDelay -= dt;
                if (gp.spawnDelay <= 0.0f) {
                    gp.spawned = true;
                    // Materialize in a flash of emerald spectral fog right on the Port piers!
                    if (distanceXZ(gp.pos, m_camera.position) < 220.0f) {
                        for (int k = 0; k < 8; ++k) {
                            spawnParticle(gp.pos + Vec3{randRange(-0.5f, 0.5f), randRange(0.2f, 1.6f), randRange(-0.5f, 0.5f)},
                                          {randRange(-1.6f, 1.6f), randRange(1.5f, 4.2f), randRange(-1.6f, 1.6f)},
                                          {0.18f, 0.98f, 0.68f, 0.95f}, randRange(0.22f, 0.52f), randRange(0.45f, 0.95f), 1.0f);
                        }
                    }
                }
                continue;
            }
            if (!gp.alive) {
                if (gp.dissolving) {
                    gp.dissolveProgress = std::min(1.0f, gp.dissolveProgress + dt * 1.4f);
                    if (gp.dissolveProgress >= 1.0f) gp.dissolving = false;
                }
                continue;
            }

            if (gp.attackCooldown > 0.0f) gp.attackCooldown = std::max(0.0f, gp.attackCooldown - dt);
            if (gp.shotCooldown   > 0.0f) gp.shotCooldown   = std::max(0.0f, gp.shotCooldown   - dt);
            if (gp.swingPhase     > 0.0f) gp.swingPhase     = std::max(0.0f, gp.swingPhase - dt * 3.8f);

            const float distPlayer = distanceXZ(gp.pos, m_playerPos);
            // Spectral Ghost Pirates are ALWAYS drawn toward the cursed treasure thief (the player!) from anywhere in the world!
            const bool chasePlayer = !m_debugFlyMode;

            // Slash civilians/cops directly in their path (< 6m) without abandoning the hunt for the player!
            int targetPedIdx = -1;
            float bestPedD = 6.0f;
            if (distPlayer > 12.0f) {
                m_pedGrid.query(gp.pos.x - 6.5f, gp.pos.z - 6.5f, gp.pos.x + 6.5f, gp.pos.z + 6.5f, [&](int32_t pi) {
                    if (pi < 0 || static_cast<size_t>(pi) >= m_peds.size()) return;
                    const Pedestrian& p = m_peds[static_cast<size_t>(pi)];
                    if (!p.alive || p.inAmbulance) return;
                    const float d = distanceXZ(gp.pos, p.pos);
                    if (d < bestPedD) {
                        bestPedD = d;
                        targetPedIdx = pi;
                    }
                });
            }

            Vec2 desiredXZ = gp.targetXZ;
            if (chasePlayer) {
                // Slight unique flanking spread when converging from afar so pirates surround the player organically
                const float flankAng = static_cast<float>(gp.id) * 2.39996f;
                const float flankR = (distPlayer > 28.0f) ? 11.0f : ((distPlayer > 10.0f) ? 3.5f : 0.0f);
                desiredXZ = {
                    m_playerPos.x + std::cos(flankAng) * flankR,
                    m_playerPos.z + std::sin(flankAng) * flankR
                };
            } else {
                gp.stateTimer -= dt;
                if (gp.stateTimer <= 0.0f || distanceXZ(gp.pos, {gp.targetXZ.x, gp.pos.y, gp.targetXZ.y}) < 4.5f) {
                    gp.targetXZ = {randRange(-95.0f, 135.0f), randRange(-65.0f, 168.0f)};
                    gp.stateTimer = randRange(5.0f, 11.0f);
                }
            }

            Vec2 toTgt{desiredXZ.x - gp.pos.x, desiredXZ.y - gp.pos.z};
            const float dTgt = toTgt.length();
            if (dTgt > 1.25f) {
                const Vec2 dir = toTgt / dTgt;
                // Brisk spectral surge when far from the player so stragglers always catch up quickly!
                const float farBoost = smoothstep(55.0f, 180.0f, distPlayer);
                const float baseSpd = gp.isCaptain ? 5.2f : 4.6f;
                const float spd = chasePlayer ? lerpf(baseSpd, baseSpd + 4.4f, farBoost) : 3.2f;
                gp.yaw = approachAngle(gp.yaw, yawFromDirXZ(dir.x, dir.y), 5.6f * dt);
                const Vec2 stepXZ{std::sin(gp.yaw) * spd * dt, std::cos(gp.yaw) * spd * dt};
                Vec2 nextXZ{gp.pos.x + stepXZ.x, gp.pos.z + stepXZ.y};
                if (m_city) {
                    const Vec2 preCol = nextXZ;
                    // Distant spectral pirates gently phase past outer building corners so they NEVER get permanently stuck!
                    if (distPlayer < 48.0f) {
                        m_city->resolveCircleCollision(nextXZ, 0.44f, gp.pos.y, 1.85f);
                        const float pushed = (nextXZ - preCol).length();
                        if (pushed > 0.01f) {
                            // Slide tangentially around building corners toward the player
                            const float sideSign = ((gp.id & 1u) == 0u) ? 1.0f : -1.0f;
                            nextXZ.x += (-dir.y * sideSign) * spd * 0.55f * dt;
                            nextXZ.y += ( dir.x * sideSign) * spd * 0.55f * dt;
                            m_city->resolveCircleCollision(nextXZ, 0.44f, gp.pos.y, 1.85f);
                        }
                    }
                    float surfY = gp.pos.y;
                    if (m_city->sampleSupportSurface(nextXZ.x, nextXZ.y, gp.pos.y + 1.5f, surfY)) {
                        gp.pos.x = nextXZ.x;
                        gp.pos.z = nextXZ.y;
                        gp.pos.y = surfY;
                    } else if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
                        gp.pos.x = nextXZ.x;
                        gp.pos.z = nextXZ.y;
                        gp.pos.y = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
                    } else {
                        // Ghost Pirates glide spectrally over harbor water to reach the player on any shore or island!
                        const float waveHover = sampleOceanWaveHeight(nextXZ.x, nextXZ.y, m_simTime)
                                              + 0.75f + 0.25f * std::sin(m_simTime * 3.2f + static_cast<float>(gp.id));
                        gp.pos.x = nextXZ.x;
                        gp.pos.z = nextXZ.y;
                        gp.pos.y = lerpf(gp.pos.y, waveHover, clampf(dt * 6.0f, 0.0f, 1.0f));
                    }
                }
                gp.walkPhase += spd * dt * 2.45f;
                if (gp.walkPhase > TWO_PI * 100.0f) gp.walkPhase -= TWO_PI * 100.0f;
                gp.strideAmp = lerpf(gp.strideAmp, 1.05f, clampf(dt * 6.0f, 0.0f, 1.0f));
            } else {
                gp.strideAmp = lerpf(gp.strideAmp, 0.15f, clampf(dt * 5.0f, 0.0f, 1.0f));
            }

            // Cutlass Melee Slash & Cursed Flintlock Bolt against Player!
            if (chasePlayer && m_activeVehicleIdx < 0 && distPlayer < 2.25f && gp.attackCooldown <= 0.0f) {
                gp.attackCooldown = 1.15f;
                gp.swingPhase = 1.0f;
                const float dmg = gp.isCaptain ? 14.0f : 9.0f;
                if (m_hud.armor > 0.0f) m_hud.armor = std::max(0.0f, m_hud.armor - dmg);
                else m_hud.health = std::max(0.0f, m_hud.health - dmg);
                m_hud.damageFlashTimer = 0.28f;
                if (m_audio) m_audio->playImpact(0.75f, m_playerPos, true);
            } else if (chasePlayer && distPlayer > 8.0f && distPlayer < 46.0f && gp.shotCooldown <= 0.0f) {
                gp.shotCooldown = gp.isCaptain ? randRange(1.8f, 2.8f) : randRange(2.8f, 4.4f);
                const Vec3 muzzle = gp.pos + Vec3{0.0f, 1.38f * gp.heightScale, 0.0f};
                const Vec3 aim = normalize((m_playerPos + Vec3{randRange(-0.9f, 0.9f), 1.1f, randRange(-0.9f, 0.9f)}) - muzzle);
                Projectile bolt{};
                bolt.pos = muzzle;
                bolt.prevPos = muzzle;
                bolt.vel = aim * 88.0f;
                bolt.life = 1.4f;
                bolt.damage = gp.isCaptain ? 11.0f : 7.0f;
                bolt.fromPlayer = false;
                m_projectiles.push_back(bolt);
                if (m_audio && distPlayer < 95.0f) m_audio->playGunshot(0);
            }

            // Cutlass Attack on City Civilians & Police + Street Panic!
            if (targetPedIdx >= 0 && targetPedIdx < static_cast<int>(m_peds.size())) {
                Pedestrian& tp = m_peds[static_cast<size_t>(targetPedIdx)];
                if (bestPedD < 18.0f) {
                    tp.panicked = true;
                    tp.stateTimer = 6.0f;
                }
                if (bestPedD < 2.1f && gp.attackCooldown <= 0.0f) {
                    gp.attackCooldown = 1.25f;
                    gp.swingPhase = 1.0f;
                    tp.health -= 42.0f;
                    if (tp.health <= 0.0f) {
                        const Vec3 slashFwd = forwardFromYaw(gp.yaw);
                        triggerPedRagdoll(tp, slashFwd * 6.5f + Vec3{0.0f, 2.5f, 0.0f}, 1.4f, true);
                    }
                }
            }

            // Rising spectral emerald ectoplasm trail wisps around active raiders
            if (distanceXZ(gp.pos, m_camera.position) < 95.0f && rand01() < dt * 4.5f) {
                spawnParticle(gp.pos + Vec3{randRange(-0.32f, 0.32f), randRange(0.3f, 1.7f), randRange(-0.32f, 0.32f)},
                              {randRange(-0.35f, 0.35f), randRange(0.7f, 1.8f), randRange(-0.35f, 0.35f)},
                              {0.18f, 0.98f, 0.68f, 0.72f}, randRange(0.12f, 0.26f), randRange(0.40f, 0.85f), 1.0f);
            }
        }
    }

    // Check full raid victory (Ghost Ship sunk AND all 24 Ghost Pirates banished!)
    if (m_ghostRaid.shipSunk && piratesRemaining == 0 && !m_ghostRaid.raidCompleted) {
        m_ghostRaid.raidCompleted = true;
        m_playerCash += 25000;
        m_hud.score  += 15000;
        m_hud.statusBanner = "PIRATE CURSE BROKEN!! GHOST SHIP & CREW BANISHED!  +$25,000 BOUNTY!";
        m_bannerTimer = 7.5f;
        if (m_audio) m_audio->playCasinoWin(m_playerPos);
    }

    // Sync Ghost Ship Raid HUD fields
    m_hud.ghostRaidActive       = true;
    m_hud.ghostShipHealth       = m_ghostRaid.shipSunk ? 0.0f : m_ghostRaid.shipHealth;
    m_hud.ghostShipMaxHealth    = m_ghostRaid.shipMaxHealth;
    m_hud.ghostPiratesRemaining = piratesRemaining;
    m_hud.ghostPiratesTotal     = static_cast<int>(m_ghostRaid.pirates.size());
    if (m_ghostRaid.shipPhase == 1) {
        m_hud.ghostRaidStatusText = (m_ghostRaid.shipWaypointIdx < 2)
            ? "PIRATE GHOST SHIP  -  SAILING FROM TREASURE CAVE TO PORT!"
            : "PIRATE GHOST SHIP  -  SAILING INTO HARBOR PORT!!";
    } else if (m_ghostRaid.shipPhase == 3) {
        m_hud.ghostRaidStatusText = "PIRATE GHOST SHIP SINKING!  (" + std::to_string(piratesRemaining) + " GHOST PIRATES LEFT)";
    } else if (m_ghostRaid.shipSunk) {
        m_hud.ghostRaidStatusText = "GHOST PIRATES RAIDING CITY!  (" + std::to_string(piratesRemaining) + " PIRATES LEFT)";
    } else {
        m_hud.ghostRaidStatusText = "PIRATE GHOST SHIP AT PORT  -  " + std::to_string(piratesRemaining) + " GHOST PIRATES ATTACKING CITY!";
    }
}

// ============================================================================
// Wild Sky Dragons Circling High Over the City (Peaceful Until Attacked!)
// ============================================================================
void GameWorld::triggerSkyAndSlothDemo(const std::string& mode) {
    if (mode == "dragons" && m_wildDragons.size() >= 4) {
        // Position all 4 wild sky dragons soaring cleanly ABOVE Downtown skyscraper rooftops!
        m_wildDragons[0].pos = { -28.0f, 126.0f, -15.0f }; m_wildDragons[0].prevPos = m_wildDragons[0].pos; m_wildDragons[0].yaw =  0.75f; m_wildDragons[0].prevYaw =  0.75f; m_wildDragons[0].roll =  0.22f;
        m_wildDragons[1].pos = {  16.0f, 134.0f, -45.0f }; m_wildDragons[1].prevPos = m_wildDragons[1].pos; m_wildDragons[1].yaw = -0.55f; m_wildDragons[1].prevYaw = -0.55f; m_wildDragons[1].roll = -0.18f;
        m_wildDragons[2].pos = { -12.0f, 144.0f, -85.0f }; m_wildDragons[2].prevPos = m_wildDragons[2].pos; m_wildDragons[2].yaw =  1.15f; m_wildDragons[2].prevYaw =  1.15f; m_wildDragons[2].roll =  0.16f;
        m_wildDragons[3].pos = {  48.0f, 130.0f, -25.0f }; m_wildDragons[3].prevPos = m_wildDragons[3].pos; m_wildDragons[3].yaw = -1.25f; m_wildDragons[3].prevYaw = -1.25f; m_wildDragons[3].roll = -0.20f;
    } else if (mode == "sloth") {
        // Mount the first building-climbing Downtown sloth so we can verify rider-on-climbing-sloth visually!
        for (int i = 0; i < static_cast<int>(m_animals.size()); ++i) {
            auto& a = m_animals[static_cast<size_t>(i)];
            if (a.species == AnimalSpecies::Sloth && a.climbState > 0 && a.climbIsBuilding) {
                m_activeAnimalIdx = i;
                a.climbH = std::max(a.climbH, 7.5f);
                const float standOff = 0.28f * a.scale;
                a.pos = {a.climbAnchor.x + a.climbNormalXZ.x * standOff, a.climbAnchor.y + a.climbH, a.climbAnchor.z + a.climbNormalXZ.y * standOff};
                a.prevPos = a.pos;
                a.yaw = yawFromDirXZ(-a.climbNormalXZ.x, -a.climbNormalXZ.y);
                a.prevYaw = a.yaw;
                a.climbPitch = -HALF_PI * 0.88f;
                a.prevClimbPitch = a.climbPitch;
                m_playerPos = a.pos + Vec3{a.climbNormalXZ.x * (0.48f * a.scale), 0.14f * a.scale, a.climbNormalXZ.y * (0.48f * a.scale)};
                m_playerPrevPos = m_playerPos;
                m_playerYaw = a.yaw;
                m_playerPrevYaw = a.yaw;
                // Position validation camera cleanly behind & beside the climbing sloth + rider!
                const Vec3 side{-a.climbNormalXZ.y, 0.0f, a.climbNormalXZ.x};
                const Vec3 camP = a.pos + Vec3{a.climbNormalXZ.x * 5.2f, 1.4f, a.climbNormalXZ.y * 5.2f} + side * 2.4f;
                const Vec3 toSloth = normalize((a.pos + Vec3{0.0f, 0.45f, 0.0f}) - camP);
                setValidationCamera(camP, yawFromDirXZ(toSloth.x, toSloth.z), std::asin(clampf(toSloth.y, -0.9f, 0.9f)));
                break;
            }
        }
    }
}

bool GameWorld::rayHitWildDragon(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, int& outIdx) const {
    bool hit = false;
    float bestT = maxDist;
    int bestIdx = -1;
    for (int i = 0; i < static_cast<int>(m_wildDragons.size()); ++i) {
        const auto& wd = m_wildDragons[static_cast<size_t>(i)];
        if (!wd.alive) continue;
        const Vec3 fwd = forwardFromYaw(wd.yaw);
        const float sc = wd.scale;
        const Vec3 centers[3] = {
            wd.pos + fwd * (4.6f * sc) + Vec3{0.0f, 1.2f * sc, 0.0f}, // Head & neck
            wd.pos                     + Vec3{0.0f, 1.8f * sc, 0.0f}, // Torso & wing roots
            wd.pos - fwd * (4.8f * sc) + Vec3{0.0f, 1.4f * sc, 0.0f}, // Tail
        };
        const float radii[3] = { 3.2f * sc, 4.8f * sc, 3.0f * sc };
        for (int k = 0; k < 3; ++k) {
            float t = 0.0f;
            if (raySphereHit(orig, dir, centers[k], radii[k], bestT, t)) {
                bestT = t;
                bestIdx = i;
                hit = true;
            }
        }
    }
    if (hit) {
        outT = bestT;
        outIdx = bestIdx;
        return true;
    }
    return false;
}

void GameWorld::damageWildDragon(int idx, float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (idx < 0 || idx >= static_cast<int>(m_wildDragons.size())) return;
    WildDragon& wd = m_wildDragons[static_cast<size_t>(idx)];
    if (!wd.alive) return;

    const float prevFlash = wd.damageFlash;
    wd.health = std::max(0.0f, wd.health - dmg);
    wd.damageFlash = 1.0f;
    if (fromPlayer) {
        m_hud.hitMarkerTimer = 0.22f;
        if (!wd.provoked) {
            wd.provoked = true;
            wd.attackCooldown = 1.6f;
            m_hud.statusBanner = wd.isWaterDragon
                ? "YOU PROVOKED A WILD WATER DRAGON!! IT IS DIVING TO ATTACK!!"
                : "YOU PROVOKED A WILD FIRE DRAGON!! IT IS DIVING TO ATTACK!!";
            m_bannerTimer = 4.8f;
            if (m_audio) m_audio->playAnimalCall(10, wd.pos, 1.35f);
        } else if (m_audio && prevFlash < 0.65f) {
            m_audio->playImpact(0.85f, hitPos, true);
        }
        wd.aggroTimer = 45.0f; // Stays hostile for 45s after last attack
    }

    const Vec4 sparkCol = wd.isWaterDragon ? Vec4{0.25f, 0.92f, 1.00f, 1.0f} : Vec4{1.00f, 0.56f, 0.14f, 1.0f};
    for (int k = 0; k < 8; ++k) {
        spawnParticle(hitPos, {randRange(-9.0f, 9.0f), randRange(-2.0f, 9.0f), randRange(-9.0f, 9.0f)},
                      sparkCol, randRange(0.45f, 1.05f), randRange(0.30f, 0.65f), 1.0f);
    }

    if (wd.health <= 0.0f) {
        wd.alive = false;
        wd.provoked = false;
        wd.fallTimer = 0.0f;
        wd.vel = forwardFromYaw(wd.yaw) * 18.0f + Vec3{0.0f, -6.0f, 0.0f};
        if (fromPlayer) {
            m_playerCash += 8000;
            m_hud.score  += 5000;
            m_hud.statusBanner = wd.isWaterDragon
                ? "WILD WATER DRAGON SLAIN!!  +$8,000 BOUNTY  +5,000 PTS!"
                : "WILD FIRE DRAGON SLAIN!!  +$8,000 BOUNTY  +5,000 PTS!";
            m_bannerTimer = 5.5f;
        }
        if (m_audio) {
            m_audio->playAnimalCall(10, wd.pos, 1.40f);
            m_audio->playExplosion(wd.pos, true);
        }
        spawnExplosion(wd.pos, 1.65f, false);
    }
}

void GameWorld::updateWildDragons(float dt) {
    for (auto& wd : m_wildDragons) {
        wd.prevPos = wd.pos;
        wd.prevYaw = wd.yaw;
        wd.prevPitch = wd.pitch;
        wd.prevRoll = wd.roll;
        wd.prevWingFlapPhase = wd.wingFlapPhase;
        wd.prevAnimAmp = wd.animAmp;

        wd.damageFlash = std::max(0.0f, wd.damageFlash - dt * 3.0f);
        wd.breathTimer = std::max(0.0f, wd.breathTimer - dt);

        // Dramatic crashing fall when slain
        if (!wd.alive) {
            if (wd.fallTimer < 5.5f) {
                wd.fallTimer += dt;
                wd.vel.y -= 14.5f * dt;
                wd.pos += wd.vel * dt;
                wd.pitch = clampf(wd.pitch + dt * 0.55f, -0.6f, 1.1f);
                wd.roll  = wrapAngle(wd.roll + dt * 2.2f);
                wd.wingFlapPhase += dt * 2.2f;
                const float gH = m_city ? std::max(0.0f, m_city->getGroundHeight(wd.pos.x, wd.pos.z)) : 0.0f;
                if (wd.pos.y <= gH + 1.5f) {
                    wd.pos.y = gH + 1.5f;
                    spawnExplosion(wd.pos, 2.0f, false);
                    wd.fallTimer = 6.0f; // Finished crash
                } else if (rand01() < dt * 16.0f) {
                    spawnParticle(wd.pos, {randRange(-4.0f, 4.0f), randRange(1.0f, 5.0f), randRange(-4.0f, 4.0f)},
                                  wd.isWaterDragon ? Vec4{0.25f, 0.90f, 1.00f, 0.92f} : Vec4{1.00f, 0.45f, 0.10f, 0.92f},
                                  randRange(0.9f, 2.2f), randRange(0.45f, 0.95f), 1.0f);
                }
            }
            continue;
        }

        wd.bobPhase += dt;
        const float flapSpeed = wd.provoked ? (wd.isWaterDragon ? 5.6f : 5.2f) : (wd.isWaterDragon ? 4.0f : 3.5f);
        wd.wingFlapPhase += dt * flapSpeed;
        if (wd.wingFlapPhase > TWO_PI * 100.0f) wd.wingFlapPhase -= TWO_PI * 100.0f;
        wd.animAmp = lerpf(wd.animAmp, wd.provoked ? 1.25f : 0.92f, clampf(dt * 3.5f, 0.0f, 1.0f));

        // Peaceful distant sky calls
        wd.roarTimer -= dt;
        if (wd.roarTimer <= 0.0f) {
            wd.roarTimer = wd.provoked ? randRange(5.0f, 8.5f) : randRange(16.0f, 28.0f);
            if (m_audio && distance(wd.pos, m_camera.position) < 280.0f) {
                m_audio->playAnimalCall(10, wd.pos, wd.provoked ? 1.15f : 0.48f);
            }
        }

        if (wd.provoked && !m_debugFlyMode) {
            // Hostile dive & strafe combat against the player who attacked it!
            wd.aggroTimer -= dt;
            if (wd.aggroTimer <= 0.0f) {
                // Calms back down and returns to high sky patrol if player evades long enough
                wd.provoked = false;
                continue;
            }
            const float hoverAlt = std::max(m_playerPos.y + 26.0f, 36.0f);
            const float strafeAng = m_simTime * 0.58f + static_cast<float>(wd.id) * 1.4f;
            const Vec3 targetPt{
                m_playerPos.x + std::cos(strafeAng) * 58.0f,
                hoverAlt + std::sin(wd.bobPhase * 1.3f) * 6.5f,
                m_playerPos.z + std::sin(strafeAng) * 58.0f
            };
            Vec3 toT = targetPt - wd.pos;
            const float distT = toT.length();
            if (distT > 0.5f) {
                Vec3 dirT = toT / distT;
                const float desYaw = yawFromDirXZ(dirT.x, dirT.z);
                const float dYaw = wrapAngle(desYaw - wd.yaw);
                wd.yaw = wrapAngle(wd.yaw + clampf(dYaw, -1.65f * dt, 1.65f * dt));
                const float desPitch = clampf(-std::asin(clampf(dirT.y, -0.7f, 0.7f)), -0.55f, 0.55f);
                wd.pitch = lerpf(wd.pitch, desPitch, clampf(dt * 3.0f, 0.0f, 1.0f));
                wd.roll  = lerpf(wd.roll, clampf(-dYaw * 0.85f, -0.62f, 0.62f), clampf(dt * 3.5f, 0.0f, 1.0f));
                const float spd = 34.0f;
                const Vec3 fwd3 = normalize(Vec3{
                    std::sin(wd.yaw) * std::cos(-wd.pitch),
                    std::sin(-wd.pitch),
                    std::cos(wd.yaw) * std::cos(-wd.pitch)
                });
                wd.vel = fwd3 * spd;
                wd.pos += wd.vel * dt;
            }

            // Breathe Fireball or Lightning Bolt at the player when lined up!
            wd.attackCooldown -= dt;
            const Vec3 toPlayer = m_playerPos - wd.pos;
            const float dPlayer = toPlayer.length();
            if (wd.attackCooldown <= 0.0f && dPlayer < 165.0f && dPlayer > 14.0f) {
                wd.attackCooldown = wd.isWaterDragon ? randRange(2.4f, 3.6f) : randRange(2.8f, 4.2f);
                wd.breathTimer = 0.75f;
                const Vec3 fwd = forwardFromYaw(wd.yaw);
                const Vec3 jawPos = wd.pos + fwd * (5.8f * wd.scale) + Vec3{0.0f, 1.4f * wd.scale, 0.0f};
                const Vec3 aimDir = normalize((m_playerPos + Vec3{randRange(-2.5f, 2.5f), 1.0f, randRange(-2.5f, 2.5f)}) - jawPos);

                Projectile shot{};
                shot.pos = jawPos;
                shot.prevPos = jawPos;
                shot.vel = aimDir * (wd.isWaterDragon ? 95.0f : 78.0f);
                shot.life = 3.2f;
                shot.damage = 55.0f;
                shot.blastRadius = 10.0f;
                shot.yaw = yawFromDirXZ(aimDir.x, aimDir.z);
                shot.pitch = -std::asin(clampf(aimDir.y, -0.95f, 0.95f));
                shot.kind = wd.isWaterDragon ? 6 : 5; // 6=Lightning Bolt, 5=Fireball!
                shot.fromPlayer = false;
                m_projectiles.push_back(shot);

                if (m_audio) {
                    if (wd.isWaterDragon) m_audio->playThunder(1.05f);
                    else                  m_audio->playFireball(jawPos);
                }
            }
        } else {
            // Peaceful majestic high-altitude soaring circle over the city!
            wd.orbitAngle = wrapAngle(wd.orbitAngle + wd.orbitSpeed * dt);
            const float waveR = wd.orbitRadius + std::sin(wd.bobPhase * 0.35f) * 18.0f;
            const Vec3 targetPos{
                wd.orbitCenter.x + std::cos(wd.orbitAngle) * waveR,
                wd.orbitAlt + std::sin(wd.bobPhase * 0.65f) * 9.5f,
                wd.orbitCenter.y + std::sin(wd.orbitAngle) * waveR
            };
            Vec3 toT = targetPos - wd.pos;
            const float distT = toT.length();
            if (distT > 0.25f) {
                Vec3 dirT = toT / distT;
                const float desYaw = yawFromDirXZ(dirT.x, dirT.z);
                const float dYaw = wrapAngle(desYaw - wd.yaw);
                wd.yaw = wrapAngle(wd.yaw + clampf(dYaw, -1.2f * dt, 1.2f * dt));
                const float desPitch = clampf(-std::asin(clampf(dirT.y, -0.45f, 0.45f)), -0.35f, 0.35f);
                wd.pitch = lerpf(wd.pitch, desPitch, clampf(dt * 2.2f, 0.0f, 1.0f));
                const float bankDir = (wd.orbitSpeed >= 0.0f) ? 0.24f : -0.24f;
                wd.roll  = lerpf(wd.roll, bankDir, clampf(dt * 2.0f, 0.0f, 1.0f));
                const float cruiseSpd = std::min(36.0f, std::max(24.0f, distT * 1.4f));
                wd.vel = dirT * cruiseSpd;
                wd.pos += wd.vel * dt;
            }
        }
    }
}

// ============================================================================
// Offshore Northern Volcanic Island ("Mount GTIP"): Continuous Smoke & Eruptions
//   Hurling Giant Ballistic Lava Fireballs into Whispering Pines Forest!
// ============================================================================
void GameWorld::triggerVolcanoDemo() {
    if (!m_city || !m_city->volcano().valid) return;
    const auto& vol = m_city->volcano();
    m_volcano.erupting = true;
    m_volcano.eruptionTimer = 10.5f;
    m_volcano.eruptionIntensity = 1.0f;
    m_volcano.fireballCooldown = 0.25f;
    m_volcano.fireballs.clear();

    // Pre-populate a towering volcanic smoke & glowing ash plume above the caldera!
    for (int i = 0; i < 42; ++i) {
        const float h = float(i) * 4.2f;
        const float driftZ = h * 0.28f;
        const float spread = 6.0f + h * 0.14f;
        const bool hotAsh = (i < 10);
        spawnParticle(
            vol.craterPos + Vec3{randRange(-spread, spread), 6.0f + h, driftZ + randRange(-spread, spread)},
            {randRange(-2.5f, 2.5f), randRange(9.0f, 16.0f), randRange(3.0f, 6.5f)},
            hotAsh ? Vec4{11.5f, 3.8f, 0.45f, 0.96f} : Vec4{0.16f, 0.15f, 0.16f, 0.84f},
            hotAsh ? randRange(5.5f, 10.5f) : (9.5f + h * 0.11f),
            randRange(5.5f, 10.0f),
            hotAsh ? 1.0f : 0.0f
        );
    }

    // Pre-seed 7 giant molten volcanic fireballs mid-arc flying from the crater straight into Whispering Pines Forest!
    constexpr float kVolcGrav = 24.0f;
    const Vec2 demoForestTargets[7] = {
        { -45.0f, -640.0f }, {  20.0f, -590.0f }, {  95.0f, -620.0f },
        { -115.0f, -540.0f }, {  55.0f, -510.0f }, { -20.0f, -470.0f }, { 145.0f, -560.0f }
    };
    const float progressT[7] = { 0.14f, 0.26f, 0.36f, 0.48f, 0.58f, 0.70f, 0.82f };
    for (int i = 0; i < 7; ++i) {
        const Vec2& tgtXZ = demoForestTargets[i];
        const float tgtY = m_city->getGroundHeight(tgtXZ.x, tgtXZ.y);
        const Vec3 startP = vol.craterPos + Vec3{randRange(-7.0f, 7.0f), 8.0f, randRange(-7.0f, 7.0f)};
        const float flightT = 5.6f + float(i % 3) * 0.65f;
        const Vec3 v0{
            (tgtXZ.x - startP.x) / flightT,
            (tgtY - startP.y + 0.5f * kVolcGrav * flightT * flightT) / flightT,
            (tgtXZ.y - startP.z) / flightT
        };
        const float tNow = progressT[i] * flightT;
        VolcanoFireball fb{};
        fb.pos = startP + v0 * tNow + Vec3{0.0f, -0.5f * kVolcGrav * tNow * tNow, 0.0f};
        fb.prevPos = fb.pos;
        fb.vel = v0 + Vec3{0.0f, -kVolcGrav * tNow, 0.0f};
        fb.scale = 3.1f + 0.25f * float(i % 3);
        fb.life = (flightT - tNow) + 1.5f;
        fb.spinPhase = float(i) * 1.1f;
        fb.prevSpinPhase = fb.spinPhase;
        m_volcano.fireballs.push_back(fb);

        // Seed blazing smoke + molten ember comet trail behind each mid-arc fireball!
        for (int tr = 1; tr <= 6; ++tr) {
            const float tPrev = std::max(0.0f, tNow - float(tr) * 0.16f);
            const Vec3 tp = startP + v0 * tPrev + Vec3{0.0f, -0.5f * kVolcGrav * tPrev * tPrev, 0.0f};
            spawnParticle(tp, {randRange(-2.0f, 2.0f), randRange(1.0f, 4.0f), randRange(-2.0f, 2.0f)},
                          (tr <= 2) ? Vec4{13.0f, 4.8f, 0.6f, 0.98f} : Vec4{0.18f, 0.16f, 0.16f, 0.78f},
                          (tr <= 2) ? 3.8f : (4.5f + float(tr) * 0.8f), 2.8f, (tr <= 2) ? 1.0f : 0.0f);
        }
    }
}

void GameWorld::updateVolcanoAndEruptions(float dt) {
    if (!m_city || !m_city->volcano().valid) return;
    const auto& vol = m_city->volcano();
    constexpr float kVolcGrav = 24.0f;

    // 1. Eruption Cycle State Machine (smokes continuously; periodically erupts for ~11.5s!)
    if (!m_volcano.erupting) {
        m_volcano.eruptionIntensity = std::max(0.0f, m_volcano.eruptionIntensity - dt * 0.45f);
        m_volcano.nextEruptionTimer -= dt;
        if (m_volcano.nextEruptionTimer <= 0.0f) {
            m_volcano.erupting = true;
            m_volcano.eruptionTimer = randRange(10.5f, 13.5f);
            m_volcano.fireballCooldown = 0.25f;
            const float distCam = distanceXZ(vol.center, m_camera.position);
            if (distCam < 920.0f) {
                const float prox = clampf(1.0f - distCam / 920.0f, 0.0f, 1.0f);
                g_aux.camShake = std::max(g_aux.camShake, 0.35f + 1.10f * prox * prox);
                if (m_audio) m_audio->playThunder(1.35f);
            }
            if (distCam < 820.0f && m_bannerTimer <= 0.2f) {
                m_hud.statusBanner = "VOLCANO ISLAND IS ERUPTING!! GIANT FIREBALLS RAINING INTO THE FOREST!!";
                m_bannerTimer = 5.5f;
            }
        }
    } else {
        m_volcano.eruptionTimer -= dt;
        m_volcano.eruptionIntensity = std::min(1.0f, m_volcano.eruptionIntensity + dt * 1.4f);
        if (m_volcano.eruptionTimer <= 0.0f) {
            m_volcano.erupting = false;
            m_volcano.nextEruptionTimer = randRange(36.0f, 54.0f);
        }
    }

    // 2. Continuous Towering Volcanic Smoke Plume + Eruption Magma Fountain!
    const float smokeRate = m_volcano.erupting ? 20.0f : 6.5f;
    m_volcano.smokeAccum += dt * smokeRate;
    while (m_volcano.smokeAccum >= 1.0f) {
        m_volcano.smokeAccum -= 1.0f;
        const Vec3 mouth = vol.craterPos + Vec3{randRange(-11.0f, 11.0f), randRange(4.0f, 10.0f), randRange(-11.0f, 11.0f)};
        const bool glowingAsh = m_volcano.erupting ? (rand01() < 0.42f) : (rand01() < 0.14f);
        if (glowingAsh) {
            spawnParticle(
                mouth,
                {randRange(-8.0f, 8.0f), randRange(m_volcano.erupting ? 26.0f : 10.0f, m_volcano.erupting ? 56.0f : 20.0f), randRange(-5.0f, 10.0f)},
                Vec4{12.5f, randRange(3.2f, 6.2f), 0.55f, 0.98f},
                m_volcano.erupting ? randRange(3.2f, 7.2f) : randRange(1.8f, 3.6f),
                m_volcano.erupting ? randRange(2.4f, 4.4f) : randRange(1.6f, 3.0f),
                1.0f
            );
        } else {
            // Thick billowing dark charcoal volcanic smoke column drifting gently South over the sea!
            spawnParticle(
                mouth,
                {randRange(-3.2f, 3.2f), randRange(m_volcano.erupting ? 18.0f : 9.5f, m_volcano.erupting ? 32.0f : 16.5f), randRange(2.8f, 6.5f)},
                {0.15f, 0.14f, 0.15f, m_volcano.erupting ? 0.88f : 0.74f},
                m_volcano.erupting ? randRange(11.0f, 22.0f) : randRange(8.5f, 16.5f),
                randRange(6.5f, 11.5f),
                0.0f
            );
        }
    }

    // 3. Launch Giant Ballistic Molten Lava Fireballs Straight Into Whispering Pines Forest During Eruptions!
    if (m_volcano.erupting) {
        m_volcano.fireballCooldown -= dt;
        if (m_volcano.fireballCooldown <= 0.0f && m_volcano.fireballs.size() < 16) {
            m_volcano.fireballCooldown = randRange(0.75f, 1.25f);
            // Pick a dramatic target right inside Whispering Pines Forest (z in [-680, -390], x in [-260, +230])!
            float tx = randRange(-255.0f, 225.0f);
            float tz = randRange(-680.0f, -390.0f);
            // Make sure the landing spot is dry forest ground (not ocean)
            for (int tries = 0; tries < 5 && m_city->isWater(tx, tz); ++tries) {
                tx = randRange(-220.0f, 180.0f);
                tz = randRange(-650.0f, -400.0f);
            }
            const float ty = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(tx, tz));
            const Vec3 launchPos = vol.craterPos + Vec3{randRange(-8.0f, 8.0f), 9.5f, randRange(-8.0f, 8.0f)};
            const float horizD = std::sqrt((tx - launchPos.x) * (tx - launchPos.x) + (tz - launchPos.z) * (tz - launchPos.z));
            const float flightT = clampf(horizD / 64.0f, 4.2f, 7.6f);

            VolcanoFireball fb{};
            fb.pos = launchPos;
            fb.prevPos = launchPos;
            fb.vel = {
                (tx - launchPos.x) / flightT,
                (ty - launchPos.y + 0.5f * kVolcGrav * flightT * flightT) / flightT,
                (tz - launchPos.z) / flightT
            };
            fb.scale = randRange(2.6f, 3.8f);
            fb.life = flightT + 2.0f;
            fb.spinPhase = randRange(0.0f, TWO_PI);
            fb.prevSpinPhase = fb.spinPhase;
            m_volcano.fireballs.push_back(fb);

            if (m_audio && distanceXZ(vol.center, m_camera.position) < 750.0f) {
                m_audio->playFireball(launchPos);
            }
        }
    }

    // 4. Step Flying Giant Volcanic Fireballs & Detonate Fiery Impacts in the Forest!
    for (size_t i = 0; i < m_volcano.fireballs.size(); ) {
        auto& fb = m_volcano.fireballs[i];
        fb.prevPos = fb.pos;
        fb.prevSpinPhase = fb.spinPhase;
        fb.life -= dt;
        fb.vel.y -= kVolcGrav * dt;
        fb.pos += fb.vel * dt;
        fb.spinPhase = wrapAngle(fb.spinPhase + dt * 3.8f);

        // Blazing comet trail of molten magma embers + thick volcanic smoke!
        if (rand01() < dt * 26.0f) {
            const bool isEmber = (rand01() < 0.55f);
            spawnParticle(
                fb.pos + Vec3{randRange(-1.4f, 1.4f), randRange(-1.4f, 1.4f), randRange(-1.4f, 1.4f)},
                -fb.vel * 0.08f + Vec3{randRange(-3.0f, 3.0f), randRange(1.5f, 5.5f), randRange(-3.0f, 3.0f)},
                isEmber ? Vec4{14.0f, randRange(3.8f, 6.8f), 0.6f, 1.0f} : Vec4{0.16f, 0.15f, 0.16f, 0.80f},
                isEmber ? randRange(1.6f, 3.4f) : randRange(3.2f, 6.2f),
                isEmber ? randRange(0.45f, 0.95f) : randRange(1.6f, 3.2f),
                isEmber ? 1.0f : 0.0f
            );
        }

        const float surfY = m_city->isWater(fb.pos.x, fb.pos.z)
            ? sampleOceanWaveHeight(fb.pos.x, fb.pos.z, m_simTime)
            : m_city->getGroundHeight(fb.pos.x, fb.pos.z);

        bool hitBuilding = false;
        Vec3 bldgHitPos = fb.pos;
        if (m_city) {
            const Vec3 seg = fb.pos - fb.prevPos;
            const float segLen = seg.length();
            if (segLen > 0.01f) {
                float bt = 0.0f;
                Vec3 bn{};
                if (m_city->raycastBuildings(fb.prevPos, seg / segLen, segLen + 1.2f, bt, bn)) {
                    hitBuilding = true;
                    bldgHitPos = fb.prevPos + (seg / segLen) * bt + bn * 0.4f;
                }
            }
        }

        if (hitBuilding || fb.pos.y <= surfY + 1.2f || fb.life <= 0.0f) {
            const Vec3 impPos = hitBuilding ? bldgHitPos : Vec3{fb.pos.x, surfY + 0.6f, fb.pos.z};
            const bool hitWater = !hitBuilding && m_city->isWater(fb.pos.x, fb.pos.z);
            if (hitWater) {
                if (m_audio && distanceXZ(impPos, m_camera.position) < 420.0f) m_audio->playSplash(impPos, 1.4f);
                for (int s = 0; s < 20; ++s) {
                    const float a = (TWO_PI * float(s)) / 20.0f;
                    spawnParticle(impPos, {std::cos(a) * randRange(8.0f, 18.0f), randRange(10.0f, 26.0f), std::sin(a) * randRange(8.0f, 18.0f)},
                                  {0.85f, 0.92f, 0.96f, 0.88f}, randRange(2.2f, 4.8f), randRange(1.0f, 2.0f), 0.0f);
                }
            } else {
                // Cataclysmic exploding magma fireball impact in Whispering Pines Forest or Downtown!
                const float blastScale = clampf(fb.scale * 0.78f, 2.15f, 2.95f);
                spawnExplosion(impPos, blastScale, false);
                const float dCam = distanceXZ(impPos, m_camera.position);
                if (dCam < 440.0f) {
                    const float prox = clampf(1.0f - dCam / 440.0f, 0.0f, 1.0f);
                    g_aux.camShake = std::max(g_aux.camShake, 0.30f + 1.15f * prox * prox);
                }
                for (int s = 0; s < 18; ++s) {
                    spawnParticle(impPos + Vec3{0.0f, 1.2f, 0.0f},
                                  {randRange(-16.0f, 16.0f), randRange(8.0f, 26.0f), randRange(-16.0f, 16.0f)},
                                  Vec4{14.0f, randRange(3.0f, 6.2f), 0.5f, 1.0f},
                                  randRange(1.4f, 3.2f), randRange(0.75f, 1.75f), 1.0f);
                }
            }
            m_volcano.fireballs[i] = m_volcano.fireballs.back();
            m_volcano.fireballs.pop_back();
            continue;
        }
        ++i;
    }
}

// ============================================================================
// Back-of-Volcano Cave Magic Gem -> Giant 34m Lava Monster Boss & Spawning Mini Lava Monsters!
// ============================================================================
void GameWorld::triggerLavaBossDemo(const std::string& mode) {
    if (mode == "cave" && m_city && m_city->volcano().valid) {
        const auto& vol = m_city->volcano();
        // Position validation camera right at the open north mouth looking straight into the obsidian cave at the glowing Magic Gem!
        const Vec3 camP{vol.caveMouthPos.x, vol.caveMouthPos.y + 3.0f, vol.caveMouthPos.z - 2.0f};
        const Vec3 toGem = normalize((vol.gemPos + Vec3{0.0f, 1.15f, 0.0f}) - camP);
        setValidationCamera(camP, yawFromDirXZ(toGem.x, toGem.z), std::asin(clampf(toGem.y, -0.9f, 0.9f)));
    } else if (mode == "city") {
        awakenLavaMonster(true);
        // Simulate taking damage right away so Mini Lava Monsters are visibly swarming around the 68.5m Titan's feet!
        damageLavaMonster(1400.0f, m_lavaBoss.pos + Vec3{6.0f, 28.0f, 8.0f}, true);
        spawnMiniLavaMonsters(m_lavaBoss.pos + Vec3{0.0f, 5.0f, 18.0f}, 4);
        for (size_t i = 0; i < m_lavaBoss.minis.size(); ++i) {
            auto& ml = m_lavaBoss.minis[i];
            const float a = (TWO_PI * float(i)) / std::max<size_t>(1, m_lavaBoss.minis.size()) + 0.4f;
            const float r = 20.0f + float(i % 2) * 7.0f;
            ml.pos.x = m_lavaBoss.pos.x + std::cos(a) * r;
            ml.pos.z = m_lavaBoss.pos.z + std::sin(a) * r;
            ml.pos.y = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(ml.pos.x, ml.pos.z)) : CityWorld::GROUND_LEVEL;
            ml.prevPos = ml.pos;
            ml.airborne = false;
            ml.vel = {0.0f, 0.0f, 0.0f};
            ml.yaw = 0.0f;
            ml.prevYaw = 0.0f;
        }
        // Trigger an immediate thrown exploding fireball volley right out of the Giant Titan's fists!
        m_lavaBoss.boulderCooldown = 0.05f;
    }
}

void GameWorld::awakenLavaMonster(bool instantCityRampage) {
    if (m_lavaBoss.active && !m_lavaBoss.defeated) return;

    m_lavaBoss.gemActive = false;
    m_lavaBoss.gemTaken  = true;
    m_lavaBoss.active    = true;
    m_lavaBoss.defeated  = false;
    m_lavaBoss.health    = m_lavaBoss.maxHealth;
    m_lavaBoss.damageFlash = 0.0f;
    m_lavaBoss.walkPhase = 0.0f;
    m_lavaBoss.prevWalkPhase = 0.0f;
    m_lavaBoss.strideAmp = 0.5f;
    m_lavaBoss.prevStrideAmp = 0.5f;
    m_lavaBoss.pitch = 0.0f; m_lavaBoss.prevPitch = 0.0f;
    m_lavaBoss.roll  = 0.0f; m_lavaBoss.prevRoll  = 0.0f;
    m_lavaBoss.phaseTimer = 0.0f;
    m_lavaBoss.boulderCooldown = 3.5f;
    m_lavaBoss.damageSinceMiniSpawn = 0.0f;
    m_lavaBoss.miniSpawnCooldown = 0.0f;
    m_lavaBoss.collapseProgress = 0.0f;
    m_lavaBoss.targetBldgIdx = -1;
    m_lavaBoss.buildingsSmashed = 0;
    m_lavaBoss.miniAlertShown = false;
    m_lavaBoss.minis.clear();

    // Immediately trigger a cataclysmic 18-second Volcano Super-Eruption!
    m_volcano.erupting = true;
    m_volcano.eruptionTimer = 18.0f;
    m_volcano.eruptionIntensity = 1.0f;
    m_volcano.fireballCooldown = 0.15f;

    if (instantCityRampage) {
        const float lx = 14.0f, lz = -32.0f;
        const float ly = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(lx, lz)) : CityWorld::GROUND_LEVEL;
        m_lavaBoss.pos = {lx, ly, lz};
        m_lavaBoss.prevPos = m_lavaBoss.pos;
        m_lavaBoss.yaw = 0.15f; // Facing South (+Z) straight down Downtown Avenue!
        m_lavaBoss.prevYaw = m_lavaBoss.yaw;
        m_lavaBoss.phase = 2; // Active City Destruction Rampage!
    } else {
        const Vec3 cPos = (m_city && m_city->volcano().valid) ? m_city->volcano().craterPos : Vec3{45.0f, 92.0f, -892.0f};
        m_lavaBoss.pos = {cPos.x, cPos.y - 24.0f, cPos.z};
        m_lavaBoss.prevPos = m_lavaBoss.pos;
        m_lavaBoss.yaw = 0.0f; // Facing South (+Z) straight toward Whispering Pines Forest & Downtown!
        m_lavaBoss.prevYaw = 0.0f;
        m_lavaBoss.phase = 1; // Emerging straight out of the erupting Volcano Summit Caldera!
    }

    m_playerCash += 10000;
    m_hud.score  += 2500;
    g_aux.camShake = 1.85f;
    m_hud.statusBanner = "YOU TOOK THE VOLCANIC MAGIC GEM! (+$10,000)  THE VOLCANO ERUPTS — A GIANT LAVA MONSTER EMERGES!!";
    m_bannerTimer = 7.2f;
    if (m_audio) {
        m_audio->playThunder(1.50f);
        m_audio->playCasinoWin(m_lavaBoss.gemPos);
        m_audio->playAnimalCall(10, m_lavaBoss.pos + Vec3{0.0f, 28.0f, 0.0f}, 1.45f);
    }
    for (int k = 0; k < 24; ++k) {
        spawnParticle(m_lavaBoss.gemPos + Vec3{randRange(-0.8f, 0.8f), randRange(0.5f, 1.8f), randRange(-0.8f, 0.8f)},
                      {randRange(-4.0f, 4.0f), randRange(2.0f, 8.0f), randRange(-4.0f, 4.0f)},
                      (k % 2 == 0) ? Vec4{1.00f, 0.28f, 0.68f, 1.0f} : Vec4{1.00f, 0.62f, 0.14f, 1.0f},
                      randRange(0.25f, 0.65f), randRange(0.75f, 1.65f), 1.0f);
    }
}

bool GameWorld::rayHitLavaMonster(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const {
    if (!m_lavaBoss.active || m_lavaBoss.defeated || m_lavaBoss.phase == 3) return false;
    // Colossal 2x Giant Lava Monster is 37.0x canonical 1.85m humanoid = 68.5m tall!
    const Vec3 centers[3] = {
        m_lavaBoss.pos + Vec3{0.0f, 61.5f, 0.0f}, // Horned fiery head (1.6x crit!)
        m_lavaBoss.pos + Vec3{0.0f, 43.0f, 0.0f}, // Massive molten chest & shoulders
        m_lavaBoss.pos + Vec3{0.0f, 19.0f, 0.0f}, // Colossal volcanic legs & waist
    };
    const float radii[3] = { 12.4f, 20.5f, 18.0f };
    bool hit = false;
    float bestT = maxDist;
    bool bestWeak = false;
    for (int i = 0; i < 3; ++i) {
        float t = 0.0f;
        if (raySphereHit(orig, dir, centers[i], radii[i], bestT, t)) {
            bestT = t;
            bestWeak = (i == 0);
            hit = true;
        }
    }
    if (hit) {
        outT = bestT;
        outWeakspot = bestWeak;
        return true;
    }
    return false;
}

void GameWorld::spawnMiniLavaMonsters(const Vec3& spawnOrigin, int count) {
    // Count currently alive Mini Lava Monsters (cap at 20 active to keep framerate super smooth!)
    int aliveCnt = 0;
    for (const auto& ml : m_lavaBoss.minis) {
        if (ml.alive) ++aliveCnt;
    }
    const int canSpawn = std::min(count, std::max(0, 20 - aliveCnt));
    if (canSpawn <= 0) return;

    for (int i = 0; i < canSpawn; ++i) {
        MiniLavaMonster ml{};
        ml.id = g_aux.nextEntityId++;
        const float ang = randRange(0.0f, TWO_PI);
        ml.scale = randRange(1.25f, 1.50f);
        ml.health = 135.0f;
        ml.pos = spawnOrigin + Vec3{std::cos(ang) * 2.5f, randRange(1.5f, 5.0f), std::sin(ang) * 2.5f};
        ml.prevPos = ml.pos;
        // Launch glowing molten chunk outward in a dramatic fiery arc!
        ml.vel = {std::cos(ang) * randRange(9.0f, 18.0f), randRange(9.5f, 15.5f), std::sin(ang) * randRange(9.0f, 18.0f)};
        ml.yaw = yawFromDirXZ(ml.vel.x, ml.vel.z);
        ml.prevYaw = ml.yaw;
        ml.walkPhase = randRange(0.0f, TWO_PI);
        ml.prevWalkPhase = ml.walkPhase;
        ml.airborne = true;
        ml.alive = true;
        ml.shotCooldown = randRange(1.5f, 3.2f);
        ml.targetXZ = {m_playerPos.x, m_playerPos.z};
        m_lavaBoss.minis.push_back(ml);

        for (int s = 0; s < 6; ++s) {
            spawnParticle(ml.pos, {randRange(-5.0f, 5.0f), randRange(2.0f, 9.0f), randRange(-5.0f, 5.0f)},
                          {13.0f, 4.8f, 0.6f, 1.0f}, randRange(0.45f, 1.05f), randRange(0.35f, 0.75f), 1.0f);
        }
    }
    if (!m_lavaBoss.miniAlertShown) {
        m_lavaBoss.miniAlertShown = true;
        m_hud.statusBanner = "MOLTEN CHUNKS SPLIT OFF THE LAVA MONSTER — MINI LAVA MONSTERS SPAWNED!!";
        m_bannerTimer = 4.8f;
    }
}

void GameWorld::damageLavaMonster(float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (!m_lavaBoss.active || m_lavaBoss.defeated || m_lavaBoss.phase == 3) return;
    const float prevFlash = m_lavaBoss.damageFlash;
    m_lavaBoss.health = std::max(0.0f, m_lavaBoss.health - dmg);
    m_lavaBoss.damageFlash = fromPlayer ? 1.0f : std::max(m_lavaBoss.damageFlash, 0.22f);
    if (fromPlayer) {
        m_lavaBoss.damageSinceMiniSpawn += dmg;
        m_hud.hitMarkerTimer = 0.22f;
        if (m_audio && prevFlash < 0.70f) m_audio->playImpact(0.95f, hitPos, true);
    }
    const int sparkCount = fromPlayer ? 8 : 2;
    for (int k = 0; k < sparkCount; ++k) {
        spawnParticle(hitPos, {randRange(-11.0f, 11.0f), randRange(3.0f, 13.0f), randRange(-11.0f, 11.0f)},
                      (k < 3) ? Vec4{14.0f, 8.2f, 1.6f, 1.0f} : Vec4{12.0f, 3.4f, 0.4f, 1.0f},
                      fromPlayer ? randRange(0.65f, 1.50f) : randRange(0.36f, 0.80f),
                      fromPlayer ? randRange(0.35f, 0.75f) : randRange(0.22f, 0.45f), 1.0f);
    }

    // Core Mechanic: When damaged by the player, the Giant Lava Monster calves off & spawns smaller Mini Lava Monsters!
    if (fromPlayer && m_lavaBoss.health > 0.0f && m_lavaBoss.miniSpawnCooldown <= 0.0f &&
        (m_lavaBoss.damageSinceMiniSpawn >= 480.0f || m_lavaBoss.minis.empty())) {
        m_lavaBoss.damageSinceMiniSpawn = 0.0f;
        m_lavaBoss.miniSpawnCooldown = 1.65f;
        const int spawnCnt = (dmg >= 380.0f) ? 3 : 2;
        spawnMiniLavaMonsters(hitPos, spawnCnt);
    }

    if (m_lavaBoss.health <= 0.0f) {
        m_lavaBoss.phase = 3; // Cataclysmic Obsidian Meltdown Collapse!
        m_lavaBoss.collapseProgress = 0.0f;
        m_playerCash += 40000;
        m_hud.score  += 20000;
        g_aux.camShake = 2.0f;
        m_hud.statusBanner = "GIANT LAVA MONSTER SHATTERED!!  +$40,000 BOUNTY  +20,000 PTS!";
        m_bannerTimer = 7.5f;
        if (m_audio) {
            m_audio->playBuildingCollapse(m_lavaBoss.pos, true);
            m_audio->playThunder(1.50f);
        }
        spawnExplosion(m_lavaBoss.pos + Vec3{0.0f, 36.0f, 0.0f}, 3.0f, false);
    }
}

void GameWorld::damageMiniLavaMonster(int idx, float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (idx < 0 || idx >= static_cast<int>(m_lavaBoss.minis.size())) return;
    auto& ml = m_lavaBoss.minis[static_cast<size_t>(idx)];
    if (!ml.alive) return;
    ml.health -= dmg;
    ml.damageFlash = fromPlayer ? 1.0f : std::max(ml.damageFlash, 0.25f);
    if (fromPlayer) m_hud.hitMarkerTimer = 0.18f;
    const int sparkCount = fromPlayer ? 6 : 2;
    for (int k = 0; k < sparkCount; ++k) {
        spawnParticle(hitPos, {randRange(-4.5f, 4.5f), randRange(1.5f, 6.0f), randRange(-4.5f, 4.5f)},
                      {13.0f, 4.8f, 0.6f, 1.0f}, randRange(0.22f, 0.50f), randRange(0.30f, 0.65f), 1.0f);
    }
    if (ml.health <= 0.0f) {
        ml.alive = false;
        if (fromPlayer) {
            m_playerCash += 300;
            m_hud.score  += 400;
            if (m_audio) m_audio->playImpact(0.75f, hitPos, true);
        }
        for (int k = 0; k < 14; ++k) {
            spawnParticle(ml.pos + Vec3{randRange(-0.5f, 0.5f), randRange(0.4f, 2.0f), randRange(-0.5f, 0.5f)},
                          {randRange(-6.0f, 6.0f), randRange(3.0f, 9.5f), randRange(-6.0f, 6.0f)},
                          {14.0f, 5.2f, 0.6f, 1.0f}, randRange(0.30f, 0.68f), randRange(0.40f, 0.90f), 1.0f);
        }
    }
}

void GameWorld::updateVolcanoGemAndLavaMonster(float dt, const InputState& input) {
    g_aux.volcanoGemPrompt.clear();

    // 1. Back-of-Volcano Obsidian Cave Arcane Magic Gem Interaction!
    if (m_lavaBoss.gemActive) {
        m_lavaBoss.prevGemSpinPhase = m_lavaBoss.gemSpinPhase;
        m_lavaBoss.gemSpinPhase = wrapAngle(m_lavaBoss.gemSpinPhase + dt * 1.85f);
        const float distGem = distance(m_playerPos, m_lavaBoss.gemPos);
        if (distGem < 55.0f && rand01() < dt * 9.0f) {
            spawnParticle(
                m_lavaBoss.gemPos + Vec3{randRange(-0.65f, 0.65f), randRange(0.55f, 2.05f), randRange(-0.65f, 0.65f)},
                {randRange(-0.4f, 0.4f), randRange(0.8f, 2.2f), randRange(-0.4f, 0.4f)},
                (rand01() < 0.55f) ? Vec4{1.00f, 0.24f, 0.68f, 0.96f} : Vec4{1.00f, 0.72f, 0.16f, 0.96f},
                randRange(0.10f, 0.26f), randRange(0.75f, 1.45f), 1.0f
            );
        }
        if (distGem < 6.4f) {
            g_aux.volcanoGemPrompt = "PRESS [E] TO TAKE THE VOLCANIC MAGIC GEM";
            if (input.wasPressed('E')) {
                awakenLavaMonster(false);
            }
        }
    }

    // Count active Mini Lava Monsters
    int miniAlive = 0;
    for (const auto& ml : m_lavaBoss.minis) {
        if (ml.alive) ++miniAlive;
    }

    m_hud.hasVolcanoGem = m_lavaBoss.gemTaken;
    if ((!m_lavaBoss.active || m_lavaBoss.defeated) && miniAlive == 0) {
        m_hud.lavaBossActive = false;
        m_hud.lavaBossHealth = 0.0f;
        m_hud.miniLavaCount = 0;
        m_hud.lavaBossStatusText.clear();
        return;
    }

    // 2. Giant 34m Lava Monster Titan AI & City Destruction Rampage!
    if (m_lavaBoss.active && !m_lavaBoss.defeated) {
        m_lavaBoss.prevPos = m_lavaBoss.pos;
        m_lavaBoss.prevYaw = m_lavaBoss.yaw;
        m_lavaBoss.prevPitch = m_lavaBoss.pitch;
        m_lavaBoss.prevRoll = m_lavaBoss.roll;
        m_lavaBoss.prevWalkPhase = m_lavaBoss.walkPhase;
        m_lavaBoss.prevStrideAmp = m_lavaBoss.strideAmp;
        m_lavaBoss.damageFlash = std::max(0.0f, m_lavaBoss.damageFlash - dt * 3.2f);
        m_lavaBoss.miniSpawnCooldown = std::max(0.0f, m_lavaBoss.miniSpawnCooldown - dt);
        m_lavaBoss.phaseTimer += dt;

        if (m_lavaBoss.phase == 1) {
            // Phase 1: Rising Colossally Out of the Erupting Volcano Caldera (5.8s)!
            const Vec3 cPos = (m_city && m_city->volcano().valid) ? m_city->volcano().craterPos : Vec3{45.0f, 92.0f, -892.0f};
            const float t01 = clampf(m_lavaBoss.phaseTimer / 5.8f, 0.0f, 1.0f);
            const float ease = t01 * t01 * (3.0f - 2.0f * t01);
            m_lavaBoss.pos = {cPos.x, lerpf(cPos.y - 24.0f, cPos.y + 18.0f, ease), cPos.z};
            m_lavaBoss.walkPhase += dt * 1.6f;
            m_lavaBoss.strideAmp = 0.35f;
            if (rand01() < dt * 18.0f) {
                spawnParticle(m_lavaBoss.pos + Vec3{randRange(-9.0f, 9.0f), randRange(2.0f, 22.0f), randRange(-9.0f, 9.0f)},
                              {randRange(-7.0f, 7.0f), randRange(12.0f, 28.0f), randRange(-7.0f, 7.0f)},
                              {13.0f, 4.4f, 0.5f, 0.96f}, randRange(2.4f, 5.2f), randRange(0.9f, 1.8f), 1.0f);
            }
            if (t01 >= 1.0f) {
                m_lavaBoss.phase = 2; // Marching South off the volcano into Forest & City!
                m_lavaBoss.phaseTimer = 0.0f;
                m_hud.statusBanner = "THE GIANT LAVA MONSTER IS MARCHING TOWARD THE CITY TO DESTROY IT!!";
                m_bannerTimer = 5.8f;
            }
        } else if (m_lavaBoss.phase == 3) {
            // Phase 3: Cataclysmic Magma Meltdown Collapse!
            m_lavaBoss.collapseProgress = std::min(1.0f, m_lavaBoss.collapseProgress + dt / 5.2f);
            const float e = m_lavaBoss.collapseProgress * m_lavaBoss.collapseProgress;
            m_lavaBoss.pitch = e * 1.42f;
            m_lavaBoss.roll  = e * 0.42f;
            m_lavaBoss.pos.y -= dt * 3.6f;
            m_lavaBoss.strideAmp = 0.0f;
            if (rand01() < dt * 9.0f) {
                spawnExplosion(m_lavaBoss.pos + Vec3{randRange(-10.0f, 10.0f), randRange(4.0f, 24.0f), randRange(-10.0f, 10.0f)}, 1.45f, false);
            }
            if (m_lavaBoss.collapseProgress >= 1.0f) {
                m_lavaBoss.defeated = true;
                m_lavaBoss.active = false;
            }
        } else if (m_lavaBoss.phase == 2) {
            // Phase 2: Marching South into Downtown, Smashing Skyscrapers & Hurling Molten Lava Boulders!
            if (m_city) {
                const auto& bldgs = m_city->destructibleBuildings();
                if (m_lavaBoss.targetBldgIdx < 0 || m_lavaBoss.targetBldgIdx >= static_cast<int>(bldgs.size()) ||
                    bldgs[static_cast<size_t>(m_lavaBoss.targetBldgIdx)].state != 0) {
                    int bestIdx = -1;
                    float bestScore = 1e9f;
                    for (int bi = 0; bi < static_cast<int>(bldgs.size()); ++bi) {
                        const auto& db = bldgs[static_cast<size_t>(bi)];
                        if (db.state != 0) continue;
                        const float d = distanceXZ(m_lavaBoss.pos, db.center);
                        const float tallBonus = (db.scale.y >= 24.0f) ? 0.55f : 0.90f;
                        const float score = d * tallBonus;
                        if (score < bestScore) { bestScore = score; bestIdx = bi; }
                    }
                    m_lavaBoss.targetBldgIdx = bestIdx;
                }
                if (m_lavaBoss.targetBldgIdx >= 0) {
                    const auto& db = bldgs[static_cast<size_t>(m_lavaBoss.targetBldgIdx)];
                    m_lavaBoss.targetPos = db.center + Vec3{0.0f, std::min(db.scale.y * 0.5f, 28.0f), 0.0f};
                } else {
                    m_lavaBoss.targetPos = {std::cos(m_simTime * 0.14f) * 120.0f, 10.0f, std::sin(m_simTime * 0.14f) * 120.0f};
                }
            }

            const Vec3 toGoal = m_lavaBoss.targetPos - m_lavaBoss.pos;
            const float distGoal = std::sqrt(toGoal.x * toGoal.x + toGoal.z * toGoal.z);
            const float desYaw = yawFromDirXZ(toGoal.x, toGoal.z);
            const float dYaw = wrapAngle(desYaw - m_lavaBoss.yaw);
            m_lavaBoss.yaw = wrapAngle(m_lavaBoss.yaw + clampf(dYaw, -0.68f * dt, 0.68f * dt));

            const Vec3 fwd = forwardFromYaw(m_lavaBoss.yaw);
            const float marchSpd = (m_lavaBoss.pos.z < -360.0f) ? 14.5f : 9.5f; // Heavy colossal molten titan stride!
            m_lavaBoss.pos.x += fwd.x * marchSpd * dt;
            m_lavaBoss.pos.z += fwd.z * marchSpd * dt;

            float tgtY = CityWorld::GROUND_LEVEL;
            if (m_city) {
                const bool inWater = m_city->isWater(m_lavaBoss.pos.x, m_lavaBoss.pos.z);
                const float gh = m_city->getGroundHeight(m_lavaBoss.pos.x, m_lavaBoss.pos.z);
                tgtY = inWater ? std::max(gh, -3.5f) : std::max(CityWorld::GROUND_LEVEL, gh);
            }
            m_lavaBoss.pos.y = lerpf(m_lavaBoss.pos.y, tgtY, clampf(dt * 4.5f, 0.0f, 1.0f));

            // Heavy articulated bipedal titan stomp cycle + fiery magma footsteps!
            const float prevSin = std::sin(m_lavaBoss.walkPhase);
            m_lavaBoss.walkPhase += dt * 1.65f;
            if (m_lavaBoss.walkPhase > TWO_PI * 100.0f) m_lavaBoss.walkPhase -= TWO_PI * 100.0f;
            m_lavaBoss.strideAmp = lerpf(m_lavaBoss.strideAmp, 1.15f, clampf(dt * 3.5f, 0.0f, 1.0f));
            const float curSin = std::sin(m_lavaBoss.walkPhase);
            if ((prevSin < 0.0f && curSin >= 0.0f) || (prevSin > 0.0f && curSin <= 0.0f)) {
                const float dCam = distanceXZ(m_lavaBoss.pos, m_camera.position);
                if (dCam < 400.0f) {
                    const float prox = clampf(1.0f - dCam / 400.0f, 0.0f, 1.0f);
                    g_aux.camShake = std::max(g_aux.camShake, 0.25f + 1.0f * prox * prox);
                    if (m_audio) m_audio->playImpact(1.35f, m_lavaBoss.pos, true);
                }
                smashPropsAlongMotion(m_lavaBoss.pos, fwd * 22.0f, 28.0f, true, false);
                for (int k = 0; k < 14; ++k) {
                    const float a = (TWO_PI * float(k)) / 14.0f;
                    spawnParticle(m_lavaBoss.pos + Vec3{std::cos(a) * 15.5f, 1.8f, std::sin(a) * 15.5f},
                                  {std::cos(a) * 16.0f, randRange(5.0f, 15.0f), std::sin(a) * 16.0f},
                                  {13.0f, 4.4f, 0.5f, 0.96f}, randRange(2.4f, 4.8f), randRange(0.85f, 1.65f), 1.0f);
                }
            }

            // Smash buildings with giant molten boulder fists!
            if (m_lavaBoss.targetBldgIdx >= 0 && distGoal < 44.0f) {
                const Vec3 smashPos = m_lavaBoss.targetPos;
                damageEnvironmentAt(smashPos, 38.0f, 820.0f, false);
                spawnExplosion(smashPos, 2.35f, false);
                ++m_lavaBoss.buildingsSmashed;
                g_aux.camShake = std::max(g_aux.camShake, 1.45f);
            }

            // Frequently hurl twin giant exploding fireballs from both molten fists at buildings & the player!
            m_lavaBoss.boulderCooldown -= dt;
            if (m_lavaBoss.boulderCooldown <= 0.0f && m_volcano.fireballs.size() < 18) {
                m_lavaBoss.boulderCooldown = randRange(2.2f, 3.4f);
                const Vec3 right = rightFromYaw(m_lavaBoss.yaw);
                const int volleyCount = 2;
                for (int v = 0; v < volleyCount; ++v) {
                    const float side = (v == 0) ? 1.0f : -1.0f;
                    const Vec3 handPos = m_lavaBoss.pos + fwd * 14.5f + right * (side * 13.5f) + Vec3{0.0f, 46.0f, 0.0f};
                    Vec3 tgt{};
                    if (v == 0 && distanceXZ(m_playerPos, m_lavaBoss.pos) < 260.0f && !m_debugFlyMode) {
                        tgt = m_playerPos + Vec3{randRange(-6.0f, 6.0f), 0.5f, randRange(-6.0f, 6.0f)};
                    } else {
                        tgt = m_lavaBoss.targetPos + Vec3{randRange(-26.0f, 26.0f), 0.0f, randRange(-26.0f, 26.0f)};
                    }
                    const float horizD = std::max(28.0f, distanceXZ(handPos, tgt));
                    const float flightT = clampf(horizD / 62.0f, 0.95f, 3.8f);
                    VolcanoFireball fb{};
                    fb.pos = handPos;
                    fb.prevPos = handPos;
                    fb.vel = {
                        (tgt.x - handPos.x) / flightT,
                        (tgt.y - handPos.y + 0.5f * 24.0f * flightT * flightT) / flightT,
                        (tgt.z - handPos.z) / flightT
                    };
                    fb.scale = randRange(3.2f, 4.2f);
                    fb.life = flightT + 1.4f;
                    fb.spinPhase = randRange(0.0f, TWO_PI);
                    fb.prevSpinPhase = fb.spinPhase;
                    m_volcano.fireballs.push_back(fb);

                    // Blazing throw muzzle burst from the Giant Magma Titan's fist!
                    for (int s = 0; s < 8; ++s) {
                        spawnParticle(handPos,
                                      fb.vel * 0.22f + Vec3{randRange(-8.0f, 8.0f), randRange(-4.0f, 9.0f), randRange(-8.0f, 8.0f)},
                                      {14.0f, randRange(4.0f, 7.5f), 0.6f, 1.0f},
                                      randRange(1.8f, 3.8f), randRange(0.45f, 0.95f), 1.0f);
                    }
                }
                if (m_audio && distanceXZ(m_lavaBoss.pos, m_camera.position) < 520.0f) {
                    m_audio->playFireball(m_lavaBoss.pos + Vec3{0.0f, 46.0f, 0.0f});
                }
            }
        }
    }

    // 3. Smaller Mini Lava Monsters Swarming & Attacking Player + City!
    for (auto& ml : m_lavaBoss.minis) {
        if (!ml.alive) continue;
        ml.prevPos = ml.pos;
        ml.prevYaw = ml.yaw;
        ml.prevWalkPhase = ml.walkPhase;
        ml.prevStrideAmp = ml.strideAmp;
        ml.damageFlash = std::max(0.0f, ml.damageFlash - dt * 4.0f);
        if (ml.attackCooldown > 0.0f) ml.attackCooldown = std::max(0.0f, ml.attackCooldown - dt);
        if (ml.shotCooldown   > 0.0f) ml.shotCooldown   = std::max(0.0f, ml.shotCooldown   - dt);

        if (ml.airborne) {
            ml.vel.y -= 24.0f * dt;
            ml.pos += ml.vel * dt;
            const float gH = m_city ? std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(ml.pos.x, ml.pos.z)) : CityWorld::GROUND_LEVEL;
            if (ml.pos.y <= gH) {
                ml.pos.y = gH;
                ml.vel = {0.0f, 0.0f, 0.0f};
                ml.airborne = false;
                for (int s = 0; s < 8; ++s) {
                    spawnParticle(ml.pos + Vec3{0.0f, 0.4f, 0.0f},
                                  {randRange(-5.0f, 5.0f), randRange(2.0f, 7.0f), randRange(-5.0f, 5.0f)},
                                  {13.0f, 4.5f, 0.5f, 0.96f}, randRange(0.35f, 0.75f), 0.55f, 1.0f);
                }
            }
            continue;
        }

        const float distPlayer = distanceXZ(ml.pos, m_playerPos);
        const bool chasePlayer = (!m_debugFlyMode && distPlayer < 95.0f);
        Vec2 desiredXZ = chasePlayer ? Vec2{m_playerPos.x, m_playerPos.z} : ml.targetXZ;
        if (!chasePlayer) {
            ml.stateTimer -= dt;
            if (ml.stateTimer <= 0.0f || distanceXZ(ml.pos, {ml.targetXZ.x, ml.pos.y, ml.targetXZ.y}) < 4.0f) {
                ml.targetXZ = {m_lavaBoss.pos.x + randRange(-55.0f, 55.0f), m_lavaBoss.pos.z + randRange(-55.0f, 55.0f)};
                ml.stateTimer = randRange(3.5f, 7.0f);
            }
        }
        Vec2 toT{desiredXZ.x - ml.pos.x, desiredXZ.y - ml.pos.z};
        const float dT = toT.length();
        if (dT > 1.8f) {
            const Vec2 dir = toT / dT;
            const float spd = chasePlayer ? 5.8f : 4.2f;
            ml.yaw = approachAngle(ml.yaw, yawFromDirXZ(dir.x, dir.y), 6.2f * dt);
            Vec2 nextXZ{ml.pos.x + std::sin(ml.yaw) * spd * dt, ml.pos.z + std::cos(ml.yaw) * spd * dt};
            if (m_city) {
                m_city->resolveCircleCollision(nextXZ, 0.75f * ml.scale, ml.pos.y, 1.9f * ml.scale);
                if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
                    ml.pos.x = nextXZ.x;
                    ml.pos.z = nextXZ.y;
                    float surfY = CityWorld::GROUND_LEVEL;
                    if (m_city->sampleSupportSurface(ml.pos.x, ml.pos.z, ml.pos.y + 1.5f, surfY)) ml.pos.y = surfY;
                    else ml.pos.y = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(ml.pos.x, ml.pos.z));
                }
            }
            ml.walkPhase += spd * dt * 2.15f;
            if (ml.walkPhase > TWO_PI * 100.0f) ml.walkPhase -= TWO_PI * 100.0f;
            ml.strideAmp = lerpf(ml.strideAmp, 1.15f, clampf(dt * 6.0f, 0.0f, 1.0f));
        } else {
            ml.strideAmp = lerpf(ml.strideAmp, 0.15f, clampf(dt * 5.0f, 0.0f, 1.0f));
        }

        // Fiery melee slam & thrown magma bolt against player!
        if (chasePlayer && m_activeVehicleIdx < 0 && distPlayer < 2.65f && ml.attackCooldown <= 0.0f) {
            ml.attackCooldown = 1.25f;
            if (m_hud.armor > 0.0f) m_hud.armor = std::max(0.0f, m_hud.armor - 12.0f);
            else m_hud.health = std::max(0.0f, m_hud.health - 12.0f);
            m_hud.damageFlashTimer = 0.30f;
            if (m_audio) m_audio->playImpact(0.80f, m_playerPos, true);
        } else if (chasePlayer && distPlayer > 10.0f && distPlayer < 45.0f && ml.shotCooldown <= 0.0f) {
            ml.shotCooldown = randRange(2.6f, 4.2f);
            const Vec3 muzzle = ml.pos + Vec3{0.0f, 1.6f * ml.scale, 0.0f};
            const Vec3 aim = normalize((m_playerPos + Vec3{randRange(-1.0f, 1.0f), 1.0f, randRange(-1.0f, 1.0f)}) - muzzle);
            Projectile shot{};
            shot.pos = muzzle;
            shot.prevPos = muzzle;
            shot.vel = aim * 72.0f;
            shot.life = 1.6f;
            shot.damage = 14.0f;
            shot.fromPlayer = false;
            m_projectiles.push_back(shot);
            if (m_audio && distPlayer < 120.0f) m_audio->playFireball(muzzle);
        }

        // Rising magma embers around active Mini Lava Monsters
        if (distanceXZ(ml.pos, m_camera.position) < 120.0f && rand01() < dt * 5.5f) {
            spawnParticle(ml.pos + Vec3{randRange(-0.5f, 0.5f), randRange(0.4f, 2.0f), randRange(-0.5f, 0.5f)},
                          {randRange(-0.6f, 0.6f), randRange(1.2f, 3.2f), randRange(-0.6f, 0.6f)},
                          {13.0f, 4.6f, 0.5f, 0.88f}, randRange(0.14f, 0.32f), randRange(0.35f, 0.75f), 1.0f);
        }
    }

    // Sync Giant Lava Monster HUD Boss Bar
    m_hud.lavaBossActive    = m_lavaBoss.active && !m_lavaBoss.defeated;
    m_hud.lavaBossHealth    = m_lavaBoss.health;
    m_hud.lavaBossMaxHealth = m_lavaBoss.maxHealth;
    m_hud.miniLavaCount     = miniAlive;
    if (m_lavaBoss.phase == 1) {
        m_hud.lavaBossStatusText = "GIANT LAVA MONSTER  -  EMERGING FROM VOLCANO!!";
    } else if (m_lavaBoss.phase == 3) {
        m_hud.lavaBossStatusText = "GIANT LAVA MONSTER  -  SHATTERING INTO MAGMA!";
    } else {
        m_hud.lavaBossStatusText = "GIANT LAVA MONSTER  -  DESTROYING CITY! (" + std::to_string(m_lavaBoss.buildingsSmashed) + " BUILDINGS SMASHED)";
    }
}

// ============================================================================
// Western Desert Island Haunted Pyramid, 4-Gem Compass Hunt, Growing Water-Flying
// Magical Pharaoh Mummy, Summoned Undead Skeletons & Inner-Sanctum Flamethrower!
// ============================================================================
static const Vec4 kPyramidGemColors[4] = {
    {1.00f, 0.18f, 0.28f, 1.0f}, // 0: Ruby of Central Park
    {0.14f, 0.98f, 0.44f, 1.0f}, // 1: Emerald of Whispering Pines
    {0.18f, 0.64f, 1.00f, 1.0f}, // 2: Sapphire of Coral Coast
    {0.82f, 0.26f, 1.00f, 1.0f}  // 3: Amethyst of the Graveyard
};

void GameWorld::triggerPyramidDemo(const std::string& mode) {
    if (!m_city || !m_city->desertPyramid().valid) return;
    const auto& dp = m_city->desertPyramid();
    if (mode == "island") {
        m_pyramid.questActive = true;
        m_pyramid.doorUnlocked = false;
        m_pyramid.doorOpenProgress = 0.0f;
        m_pyramid.prevDoorOpenProgress = 0.0f;
        m_playerPos = dp.doorPos + Vec3{14.0f, 0.0f, 0.0f};
        m_playerPos.y = std::max(dp.floorY, m_city->getGroundHeight(m_playerPos.x, m_playerPos.z));
        m_playerPrevPos = m_playerPos;
        m_playerYaw = -HALF_PI;
        m_playerPrevYaw = m_playerYaw;
        m_hud.statusBanner = "HAUNTED PYRAMID SEALED! FOLLOW THE COMPASS TO FIND THE 4 ANCIENT GEMS!";
        m_bannerTimer = 6.0f;
    } else if (mode == "mummy") {
        m_pyramid.questActive = true;
        for (int gi = 0; gi < 4; ++gi) m_pyramid.gemCollected[gi] = true;
        m_pyramid.doorUnlocked = true;
        m_pyramid.doorOpenProgress = 1.0f;
        m_pyramid.prevDoorOpenProgress = 1.0f;
        m_hasFlamethrower = true;
        m_weapon = WeaponType::Flamethrower;
        m_magAmmo[5] = kWeapons[5].magSize;
        m_reserveAmmo[5] = 450;
        m_playerPos = dp.doorPos + Vec3{26.0f, 0.0f, 6.0f};
        m_playerPos.y = std::max(0.5f, m_city->getGroundHeight(m_playerPos.x, m_playerPos.z));
        m_playerPrevPos = m_playerPos;
        m_playerYaw = -HALF_PI;
        m_playerPrevYaw = m_playerYaw;
        awakenMagicalMummy(true);
    }
}

void GameWorld::awakenMagicalMummy(bool demoGrown) {
    if (!m_city || !m_city->desertPyramid().valid) return;
    if (m_pyramid.mummy.active && !m_pyramid.mummy.defeated) return;
    const auto& dp = m_city->desertPyramid();

    auto& m = m_pyramid.mummy;
    m = MummyBossState{};
    m.active = true;
    m.defeated = false;
    m.phase = demoGrown ? 2 : 1;
    m.pos = dp.doorPos + Vec3{demoGrown ? 10.5f : 3.2f, 0.0f, 0.0f};
    m.pos.y = std::max(dp.floorY, m_city->getGroundHeight(m.pos.x, m.pos.z));
    m.prevPos = m.pos;
    m.yaw = HALF_PI;
    m.prevYaw = m.yaw;
    m.scale = demoGrown ? 4.4f : 1.35f;
    m.prevScale = m.scale;
    m.targetScale = m.scale;
    m.health = demoGrown ? 4650.0f : m.maxHealth;
    m.magicCooldown = 2.4f;
    m.skeletonSpawnTimer = 3.5f;
    m.wanderTarget = m_playerPos;
    m.wanderTimer = 4.0f;

    g_aux.camShake = 1.65f;
    m_hud.statusBanner = "THE HAUNTED PYRAMID UNLOCKS!! A MAGICAL PHARAOH MUMMY AWAKENS — IT GROWS EVERY TIME YOU HURT IT!";
    m_bannerTimer = 7.5f;
    if (m_audio) {
        m_audio->playThunder(1.45f);
        m_audio->playBuildingCollapse(dp.doorPos, true);
    }
    for (int k = 0; k < 28; ++k) {
        spawnParticle(dp.doorPos + Vec3{randRange(-2.5f, 2.5f), randRange(0.4f, 4.4f), randRange(-2.5f, 2.5f)},
                      {randRange(-6.0f, 6.0f), randRange(2.0f, 9.0f), randRange(-6.0f, 6.0f)},
                      (k % 2 == 0) ? Vec4{8.8f, 2.6f, 12.0f, 0.96f} : Vec4{10.5f, 8.2f, 2.0f, 0.96f},
                      randRange(0.55f, 1.45f), randRange(0.65f, 1.40f), 1.0f);
    }
    spawnPyramidSkeletons(m.pos + Vec3{4.0f, 0.0f, 0.0f}, demoGrown ? 5 : 3);
}

bool GameWorld::rayHitMummy(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const {
    const auto& m = m_pyramid.mummy;
    if (!m.active || m.defeated || m.phase == 3) return false;
    const float sc = m.scale;
    const Vec3 centers[3] = {
        m.pos + Vec3{0.0f, 1.68f * sc, 0.0f},
        m.pos + Vec3{0.0f, 1.18f * sc, 0.0f},
        m.pos + Vec3{0.0f, 0.52f * sc, 0.0f},
    };
    const float radii[3] = {0.36f * sc, 0.58f * sc, 0.48f * sc};
    bool hit = false;
    float bestT = maxDist;
    bool bestWeak = false;
    for (int i = 0; i < 3; ++i) {
        float t = 0.0f;
        if (raySphereHit(orig, dir, centers[i], radii[i], bestT, t)) {
            bestT = t;
            bestWeak = (i == 0);
            hit = true;
        }
    }
    if (hit) {
        outT = bestT;
        outWeakspot = bestWeak;
    }
    return hit;
}

void GameWorld::spawnPyramidSkeletons(const Vec3& spawnOrigin, int count) {
    if (!m_city) return;
    int aliveCnt = 0;
    for (const auto& sk : m_pyramid.skeletons) {
        if (sk.alive) ++aliveCnt;
    }
    for (int s = 0; s < count && aliveCnt < 14; ++s) {
        const float ang = randRange(0.0f, TWO_PI);
        const float rad = randRange(4.5f, 12.5f);
        Vec2 sxz{spawnOrigin.x + std::cos(ang) * rad, spawnOrigin.z + std::sin(ang) * rad};
        if (m_city->isWater(sxz.x, sxz.y)) continue;
        float sy = std::max(0.25f, m_city->getGroundHeight(sxz.x, sxz.y));
        m_city->resolveCircleCollision(sxz, 0.55f, sy, 1.85f);

        PyramidSkeleton sk{};
        sk.id = g_aux.nextEntityId++;
        sk.pos = {sxz.x, std::max(0.25f, m_city->getGroundHeight(sxz.x, sxz.y)), sxz.y};
        sk.prevPos = sk.pos;
        sk.yaw = yawFromDirXZ(m_playerPos.x - sk.pos.x, m_playerPos.z - sk.pos.z);
        sk.prevYaw = sk.yaw;
        sk.scale = randRange(0.96f, 1.12f);
        sk.health = 75.0f;
        sk.attackCooldown = randRange(0.6f, 1.3f);
        sk.alive = true;

        bool reused = false;
        for (auto& existing : m_pyramid.skeletons) {
            if (!existing.alive) {
                existing = sk;
                reused = true;
                break;
            }
        }
        if (!reused) m_pyramid.skeletons.push_back(sk);
        ++aliveCnt;

        for (int k = 0; k < 10; ++k) {
            spawnParticle(sk.pos + Vec3{randRange(-0.6f, 0.6f), randRange(0.1f, 1.6f), randRange(-0.6f, 0.6f)},
                          {randRange(-2.5f, 2.5f), randRange(1.5f, 5.5f), randRange(-2.5f, 2.5f)},
                          (k & 1) ? Vec4{7.8f, 2.2f, 11.5f, 0.96f} : Vec4{0.84f, 0.72f, 0.42f, 0.92f},
                          randRange(0.24f, 0.55f), randRange(0.45f, 0.95f), (k & 1) ? 1.0f : 0.0f);
        }
    }
}

void GameWorld::damageMummy(float dmg, const Vec3& hitPos, bool fromPlayer) {
    auto& m = m_pyramid.mummy;
    if (!m.active || m.defeated || m.phase == 3) return;
    const float prevFlash = m.damageFlash;
    m.health = std::max(0.0f, m.health - dmg);
    m.damageFlash = fromPlayer ? 1.0f : std::max(m.damageFlash, 0.22f);

    // Core Mechanic: EVERY TIME YOU HURT THE MAGICAL MUMMY, IT GROWS LARGER!!
    if (m.health > 0.0f) {
        ++m.hitCount;
        const float growStep = fromPlayer
            ? clampf(0.18f + dmg * 0.0022f, 0.16f, 0.85f)
            : 0.025f;
        m.targetScale = std::min(16.0f, m.targetScale + growStep);
    }

    if (fromPlayer) {
        m_hud.hitMarkerTimer = 0.20f;
        if (m_audio && prevFlash < 0.70f) m_audio->playImpact(0.90f, hitPos, true);
    }
    const int sparkCnt = fromPlayer ? 8 : 2;
    for (int k = 0; k < sparkCnt; ++k) {
        spawnParticle(hitPos, {randRange(-6.0f, 6.0f), randRange(2.0f, 9.0f), randRange(-6.0f, 6.0f)},
                      (k < 3) ? Vec4{10.5f, 8.2f, 2.0f, 1.0f} : Vec4{8.4f, 2.2f, 12.2f, 1.0f},
                      fromPlayer ? randRange(0.32f, 0.85f) : randRange(0.22f, 0.45f),
                      fromPlayer ? randRange(0.32f, 0.68f) : 0.25f, 1.0f);
    }

    if (m.health <= 0.0f) {
        m.phase = 3;
        m.collapseProgress = 0.0f;
        m_playerCash += 35000;
        m_hud.score  += 18000;
        g_aux.camShake = 1.9f;
        m_hud.statusBanner = "MAGICAL PHARAOH MUMMY BANISHED!!  +$35,000 BOUNTY  +18,000 PTS!";
        m_bannerTimer = 7.5f;
        if (m_audio) {
            m_audio->playThunder(1.45f);
            m_audio->playBuildingCollapse(m.pos, true);
        }
        spawnExplosion(m.pos + Vec3{0.0f, m.scale * 1.1f, 0.0f}, clampf(1.2f + m.scale * 0.12f, 1.4f, 2.8f), false);
        for (auto& sk : m_pyramid.skeletons) sk.alive = false;
    }
}

void GameWorld::damageSkeleton(int idx, float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (idx < 0 || idx >= static_cast<int>(m_pyramid.skeletons.size())) return;
    auto& sk = m_pyramid.skeletons[static_cast<size_t>(idx)];
    if (!sk.alive) return;
    sk.health -= dmg;
    sk.damageFlash = fromPlayer ? 1.0f : std::max(sk.damageFlash, 0.25f);
    if (fromPlayer) m_hud.hitMarkerTimer = 0.16f;
    const int sp = fromPlayer ? 6 : 2;
    for (int k = 0; k < sp; ++k) {
        spawnParticle(hitPos, {randRange(-4.0f, 4.0f), randRange(1.5f, 6.0f), randRange(-4.0f, 4.0f)},
                      (k & 1) ? Vec4{0.92f, 0.88f, 0.76f, 0.96f} : Vec4{8.0f, 2.2f, 11.5f, 0.96f},
                      randRange(0.14f, 0.34f), randRange(0.28f, 0.58f), (k & 1) ? 0.0f : 1.0f);
    }
    if (sk.health <= 0.0f) {
        sk.alive = false;
        if (fromPlayer) {
            m_playerCash += 200;
            m_hud.score  += 250;
            if (m_audio) m_audio->playWoodSmash(0.85f, hitPos, true);
        }
        for (int k = 0; k < 14; ++k) {
            spawnParticle(sk.pos + Vec3{randRange(-0.4f, 0.4f), randRange(0.3f, 1.6f), randRange(-0.4f, 0.4f)},
                          {randRange(-5.0f, 5.0f), randRange(2.5f, 8.0f), randRange(-5.0f, 5.0f)},
                          (k < 8) ? Vec4{0.92f, 0.88f, 0.74f, 0.96f} : Vec4{8.2f, 2.2f, 12.0f, 0.96f},
                          randRange(0.18f, 0.42f), randRange(0.40f, 0.85f), (k < 8) ? 0.0f : 1.0f);
        }
    }
}

void GameWorld::updateDesertPyramidAndMummy(float dt, const InputState& input) {
    g_aux.pyramidPrompt.clear();
    if (!m_city || !m_city->desertPyramid().valid) return;
    const auto& dp = m_city->desertPyramid();

    m_pyramid.prevGemSpinPhase = m_pyramid.gemSpinPhase;
    m_pyramid.gemSpinPhase = wrapAngle(m_pyramid.gemSpinPhase + dt * 2.15f);
    m_pyramid.prevDoorOpenProgress = m_pyramid.doorOpenProgress;
    m_pyramid.prevFlamethrowerSpin = m_pyramid.flamethrowerSpin;
    m_pyramid.flamethrowerSpin = wrapAngle(m_pyramid.flamethrowerSpin + dt * 1.45f);

    if (m_pyramid.doorUnlocked && m_pyramid.doorOpenProgress < 1.0f) {
        m_pyramid.doorOpenProgress = std::min(1.0f, m_pyramid.doorOpenProgress + dt * 0.65f);
    }

    int gemsFound = 0;
    for (int gi = 0; gi < 4; ++gi) {
        if (m_pyramid.gemCollected[gi]) ++gemsFound;
    }

    // 1. Sealed Haunted Pyramid Door Interaction -> Opt-In 4-Gem Hunt & Manual Unlock + Mummy Awakening!
    const float distDoor = distance(m_playerPos, dp.doorPos);
    if (!m_pyramid.doorUnlocked && distDoor < 6.8f) {
        if (gemsFound >= 4) {
            g_aux.pyramidPrompt = "PRESS [E] TO PLACE THE 4 GEMS & OPEN THE HAUNTED PYRAMID DOOR!";
            if (input.wasPressed('E')) {
                m_pyramid.doorUnlocked = true;
                awakenMagicalMummy(false);
            }
        } else if (!m_pyramid.questActive) {
            g_aux.pyramidPrompt = "PRESS [E] TO TRY OPENING THE HAUNTED PYRAMID DOOR";
            if (input.wasPressed('E')) {
                m_pyramid.questActive = true;
                g_aux.camShake = 0.65f;
                if (m_audio) m_audio->playImpact(1.10f, dp.doorPos, true);
                for (int k = 0; k < 18; ++k) {
                    spawnParticle(dp.doorPos + Vec3{0.6f, randRange(0.4f, 4.2f), randRange(-2.0f, 2.0f)},
                                  {randRange(1.0f, 5.0f), randRange(0.5f, 3.5f), randRange(-3.0f, 3.0f)},
                                  {8.2f, 2.4f, 11.8f, 0.92f}, randRange(0.28f, 0.72f), randRange(0.5f, 1.1f), 1.0f);
                }
                m_hud.statusBanner = "PYRAMID SEALED! GATHER THE 4 ANCIENT GEMS HIDDEN AROUND THE WORLD (FOLLOW THE COMPASS)!";
                m_bannerTimer = 6.5f;
            }
        } else {
            g_aux.pyramidPrompt = "HAUNTED PYRAMID SEALED (" + std::to_string(gemsFound) + "/4 GEMS FOUND) — FOLLOW THE COMPASS!";
        }
    }

    // 2. 4 Hidden World Gems (Ambient Sparkles, Pickup Detection & Automatic Unlock on 4/4!)
    int closestGemIdx = -1;
    float closestGemDist = 1e30f;
    for (int gi = 0; gi < 4; ++gi) {
        if (m_pyramid.gemCollected[gi]) continue;
        const Vec3& gp = m_pyramid.gemPos[gi];
        const float dP = distance(m_playerPos, gp);
        if (dP < closestGemDist) {
            closestGemDist = dP;
            closestGemIdx = gi;
        }
        if (distanceXZ(gp, m_camera.position) < 160.0f && rand01() < dt * (m_pyramid.questActive ? 7.0f : 3.0f)) {
            const Vec4& gc = kPyramidGemColors[gi];
            spawnParticle(gp + Vec3{randRange(-0.55f, 0.55f), randRange(0.6f, 2.2f), randRange(-0.55f, 0.55f)},
                          {randRange(-0.35f, 0.35f), randRange(1.2f, 3.4f), randRange(-0.35f, 0.35f)},
                          {gc.x * 9.5f, gc.y * 9.5f, gc.z * 9.5f, 0.96f},
                          randRange(0.14f, 0.32f), randRange(0.55f, 1.15f), 1.0f);
        }
        if (dP < 7.2f && g_aux.pyramidPrompt.empty()) {
            g_aux.pyramidPrompt = "PRESS [E] TO COLLECT " + m_pyramid.gemName[gi] + " (" + std::to_string(gemsFound) + "/4)";
        }
        if (dP < 4.8f || (dP < 7.2f && input.wasPressed('E'))) {
            m_pyramid.gemCollected[gi] = true;
            m_pyramid.questActive = true;
            ++gemsFound;
            m_playerCash += 2500;
            m_hud.score  += 1000;
            if (m_audio) m_audio->playCasinoWin(gp);
            const Vec4& gc = kPyramidGemColors[gi];
            for (int k = 0; k < 24; ++k) {
                spawnParticle(gp + Vec3{randRange(-0.6f, 0.6f), randRange(0.6f, 2.0f), randRange(-0.6f, 0.6f)},
                              {randRange(-4.5f, 4.5f), randRange(2.5f, 8.5f), randRange(-4.5f, 4.5f)},
                              {gc.x * 10.5f, gc.y * 10.5f, gc.z * 10.5f, 1.0f},
                              randRange(0.18f, 0.44f), randRange(0.55f, 1.25f), 1.0f);
            }
            if (gemsFound >= 4) {
                // Do NOT unlock or spawn the Mummy yet — player returns to the Haunted Pyramid and opens the door manually with [E]!
                m_hud.statusBanner = "ALL 4 PYRAMID GEMS FOUND!! RETURN TO THE HAUNTED PYRAMID & PRESS [E] TO OPEN THE DOOR!  +$2,500";
                m_bannerTimer = 6.5f;
            } else {
                m_hud.statusBanner = "FOUND " + m_pyramid.gemName[gi] + "!  (" + std::to_string(gemsFound) + "/4 GEMS)  +$2,500";
                m_bannerTimer = 4.2f;
            }
        }
    }

    // 3. Inside the Unlocked Haunted Pyramid: Ancient Flamethrower Altar Pickup!
    if (m_pyramid.doorUnlocked && !m_pyramid.flamethrowerTaken) {
        const float dFt = distance(m_playerPos, dp.flamethrowerPos);
        if (distanceXZ(dp.flamethrowerPos, m_camera.position) < 90.0f && rand01() < dt * 9.0f) {
            spawnParticle(dp.flamethrowerPos + Vec3{randRange(-0.45f, 0.45f), randRange(-0.15f, 0.45f), randRange(-0.45f, 0.45f)},
                          {randRange(-0.4f, 0.4f), randRange(1.0f, 2.8f), randRange(-0.4f, 0.4f)},
                          {13.0f, 6.2f, 1.2f, 0.96f}, randRange(0.14f, 0.30f), randRange(0.45f, 0.90f), 1.0f);
        }
        if (dFt < 5.5f) {
            g_aux.pyramidPrompt = "PRESS [E] TO TAKE THE ANCIENT PYRAMID FLAMETHROWER";
            if (dFt < 2.8f || input.wasPressed('E')) {
                m_pyramid.flamethrowerTaken = true;
                m_hasFlamethrower = true;
                m_weapon = WeaponType::Flamethrower;
                m_magAmmo[5] = kWeapons[5].magSize;
                m_reserveAmmo[5] = std::max(m_reserveAmmo[5], 450);
                m_reloadTimer = 0.0f;
                if (m_audio) m_audio->playCasinoWin(dp.flamethrowerPos);
                for (int k = 0; k < 26; ++k) {
                    spawnParticle(dp.flamethrowerPos, {randRange(-5.0f, 5.0f), randRange(2.0f, 7.5f), randRange(-5.0f, 5.0f)},
                                  {13.5f, 6.5f, 1.2f, 1.0f}, randRange(0.20f, 0.48f), randRange(0.45f, 0.95f), 1.0f);
                }
                m_hud.statusBanner = "ACQUIRED ANCIENT FLAMETHROWER!!  [6] EQUIP  |  HOLD [LMB] TO UNLEASH FIRE!";
                m_bannerTimer = 6.0f;
            }
        }
    }

    // 4. Update On-Screen Compass HUD (Points to Closest Uncollected Gem -> Pyramid Door once 4/4 -> Flamethrower once open!)
    m_hud.hasFlamethrower    = m_hasFlamethrower;
    m_hud.pyramidQuestActive = m_pyramid.questActive;
    m_hud.pyramidGemsFound   = gemsFound;
    if (m_pyramid.questActive && (!m_pyramid.doorUnlocked || !m_pyramid.flamethrowerTaken)) {
        Vec3 targetPos{};
        Vec4 targetCol{1.0f, 0.82f, 0.22f, 1.0f};
        std::string targetName;
        if (gemsFound < 4 && closestGemIdx >= 0) {
            targetPos  = m_pyramid.gemPos[closestGemIdx];
            targetCol  = kPyramidGemColors[closestGemIdx];
            targetName = "CLOSEST GEM (" + std::to_string(gemsFound) + "/4): " + m_pyramid.gemName[closestGemIdx];
        } else if (!m_pyramid.doorUnlocked) {
            targetPos  = dp.doorPos;
            targetCol  = {1.00f, 0.86f, 0.24f, 1.0f};
            targetName = "ALL 4 GEMS FOUND! RETURN TO PYRAMID DOOR [E]";
        } else {
            targetPos  = dp.flamethrowerPos;
            targetCol  = {1.00f, 0.54f, 0.14f, 1.0f};
            targetName = "PYRAMID UNLOCKED! CLAIM FLAMETHROWER INSIDE";
        }
        const Vec2 toTgt{targetPos.x - m_playerPos.x, targetPos.z - m_playerPos.z};
        const float distM = toTgt.length();
        const float targetBearing = std::atan2(toTgt.x, -toTgt.y);
        const float camBearing    = std::atan2(m_camera.forward.x, -m_camera.forward.z);
        m_hud.compassActive       = true;
        m_hud.compassWorldBearing = camBearing;
        m_hud.compassRelAngle     = wrapAngle(targetBearing - camBearing);
        m_hud.compassTargetDistM  = distM;
        m_hud.compassColor        = targetCol;
        m_hud.compassLabel        = targetName + "  (" + std::to_string(static_cast<int>(std::round(distM))) + "M)";
    } else {
        m_hud.compassActive = false;
        m_hud.compassLabel.clear();
    }

    // 5. Haunted Pyramid Ambient Spectral Mist around Capstone & Braziers
    if (distanceXZ(dp.pyramidCenter, m_camera.position) < 260.0f && rand01() < dt * 8.0f) {
        spawnParticle(dp.pyramidCenter + Vec3{randRange(-5.0f, 5.0f), dp.height + randRange(-0.5f, 1.8f), randRange(-5.0f, 5.0f)},
                      {randRange(-1.2f, 1.2f), randRange(1.5f, 4.2f), randRange(-1.2f, 1.2f)},
                      (rand01() < 0.55f) ? Vec4{0.20f, 1.00f, 0.72f, 0.72f} : Vec4{0.76f, 0.24f, 1.00f, 0.72f},
                      randRange(1.2f, 2.8f), randRange(0.85f, 1.75f), 0.0f);
    }

    // 6. Magical Pharaoh Mummy Boss AI (Grows on Damage, Spawns Skeletons as It Wanders, Flies Over Water!)
    auto& m = m_pyramid.mummy;
    if (m.active && !m.defeated) {
        m.prevPos       = m.pos;
        m.prevYaw       = m.yaw;
        m.prevPitch     = m.pitch;
        m.prevWalkPhase = m.walkPhase;
        m.prevStrideAmp = m.strideAmp;
        m.prevScale     = m.scale;
        if (m.damageFlash > 0.0f) m.damageFlash = std::max(0.0f, m.damageFlash - dt * 3.0f);
        if (m.magicCooldown > 0.0f) m.magicCooldown -= dt;
        if (m.meleeCooldown > 0.0f) m.meleeCooldown -= dt;

        if (m.scale < m.targetScale) {
            m.scale = lerpf(m.scale, m.targetScale, clampf(dt * 4.5f, 0.0f, 1.0f));
            if (m.targetScale - m.scale > 0.06f && rand01() < dt * 16.0f) {
                const float r = m.scale * 0.75f;
                const float a = randRange(0.0f, TWO_PI);
                spawnParticle(m.pos + Vec3{std::cos(a) * r, randRange(0.2f, m.scale * 1.8f), std::sin(a) * r},
                              {std::cos(a) * 2.5f, randRange(2.0f, 6.0f), std::sin(a) * 2.5f},
                              {10.0f, 8.0f, 2.0f, 0.96f}, randRange(0.28f, 0.65f), 0.48f, 1.0f);
            }
        }

        if (m.phase == 3) {
            m.collapseProgress = std::min(1.0f, m.collapseProgress + dt / 4.2f);
            m.pitch = m.collapseProgress * 1.45f;
            m.pos.y -= dt * 1.5f;
            if (rand01() < dt * 12.0f) {
                spawnParticle(m.pos + Vec3{randRange(-m.scale, m.scale), randRange(0.4f, m.scale * 1.6f), randRange(-m.scale, m.scale)},
                              {randRange(-4.0f, 4.0f), randRange(3.0f, 9.0f), randRange(-4.0f, 4.0f)},
                              {8.8f, 2.4f, 12.2f, 0.95f}, randRange(0.6f, 1.6f), 0.95f, 1.0f);
            }
            if (m.collapseProgress >= 1.0f) {
                m.defeated = true;
                m.active = false;
            }
        } else {
            if (m.phase == 1) {
                m.pos.x += dt * 4.5f;
                m.yaw = HALF_PI;
                m.strideAmp = 1.0f;
                m.walkPhase += dt * 6.5f;
                if (m.pos.x >= dp.doorPos.x + 8.5f) {
                    m.phase = 2;
                }
            } else {
                const float distToPlayer = distanceXZ(m.pos, m_playerPos);
                Vec3 goalPos = m_playerPos;
                if (m_debugFlyMode || distToPlayer > 1400.0f) {
                    m.wanderTimer -= dt;
                    if (m.wanderTimer <= 0.0f || distanceXZ(m.pos, m.wanderTarget) < 10.0f) {
                        m.wanderTimer = randRange(6.0f, 11.0f);
                        const float ang = randRange(0.0f, TWO_PI);
                        const float r = randRange(22.0f, 65.0f);
                        m.wanderTarget = {dp.islandCenter.x + std::cos(ang) * r, 6.2f, dp.islandCenter.z + std::sin(ang) * r};
                    }
                    goalPos = m.wanderTarget;
                }

                const Vec2 toGoal{goalPos.x - m.pos.x, goalPos.z - m.pos.z};
                const float goalDist = toGoal.length();
                if (goalDist > 1.0f) {
                    const float desiredYaw = yawFromDirXZ(toGoal.x, toGoal.y);
                    m.yaw = approachAngle(m.yaw, desiredYaw, dt * 2.1f);
                }
                const Vec3 fwd = forwardFromYaw(m.yaw);

                const bool hereWater  = m_city->isWater(m.pos.x, m.pos.z) && m_city->getWaterDepth(m.pos.x, m.pos.z) > 0.30f;
                const bool aheadWater = m_city->isWater(m.pos.x + fwd.x * 10.0f, m.pos.z + fwd.z * 10.0f)
                                     && m_city->getWaterDepth(m.pos.x + fwd.x * 10.0f, m.pos.z + fwd.z * 10.0f) > 0.30f;
                m.flying = hereWater || (aheadWater && goalDist > 18.0f);
                m.flyBlend = lerpf(m.flyBlend, m.flying ? 1.0f : 0.0f, clampf(dt * 3.2f, 0.0f, 1.0f));

                const float stopDist = 3.2f + m.scale * 1.15f;
                const float moveSpd = m.flying
                    ? clampf(13.5f + m.scale * 0.40f, 13.5f, 19.0f)
                    : clampf(5.2f + m.scale * 0.25f, 5.2f, 9.0f);

                if (goalDist > stopDist) {
                    Vec2 nextXZ{m.pos.x + fwd.x * moveSpd * dt, m.pos.z + fwd.z * moveSpd * dt};
                    if (!m.flying && m.scale < 5.0f) {
                        m_city->resolveCircleCollision(nextXZ, 0.55f * m.scale, m.pos.y, 1.85f * m.scale);
                    }
                    m.pos.x = clampf(nextXZ.x, -kWorldOuterLimit + 20.0f, kWorldOuterLimit - 20.0f);
                    m.pos.z = clampf(nextXZ.y, -kWorldOuterLimit + 20.0f, kWorldOuterLimit - 20.0f);
                }

                const float waveY = sampleOceanWaveHeight(m.pos.x, m.pos.z, m_simTime);
                const float landY = std::max(0.20f, m_city->getGroundHeight(m.pos.x, m.pos.z));
                const float flyHoverY = std::max(waveY, landY) + 5.2f + m.scale * 1.15f + std::sin(m_simTime * 2.6f) * 1.2f;
                const float targetY = lerpf(landY, flyHoverY, m.flyBlend);
                m.pos.y = lerpf(m.pos.y, targetY, clampf(dt * 4.5f, 0.0f, 1.0f));
                m.pitch = lerpf(m.pitch, m.flying ? 0.28f : 0.0f, clampf(dt * 4.0f, 0.0f, 1.0f));
                m.strideAmp = lerpf(m.strideAmp, (goalDist > stopDist && !m.flying) ? 1.15f : 0.25f, clampf(dt * 6.0f, 0.0f, 1.0f));
                m.walkPhase += dt * (m.flying ? 2.0f : (4.2f / std::max(1.0f, std::sqrt(m.scale))));
                if (m.walkPhase > TWO_PI * 100.0f) m.walkPhase -= TWO_PI * 100.0f;

                if (m.flyBlend > 0.20f && distanceXZ(m.pos, m_camera.position) < 340.0f && rand01() < dt * 22.0f) {
                    const float a = m_simTime * 5.0f + randRange(0.0f, TWO_PI);
                    const float vr = 1.2f + m.scale * 0.55f;
                    spawnParticle(m.pos + Vec3{std::cos(a) * vr, randRange(-1.2f, 0.6f), std::sin(a) * vr},
                                  {-std::sin(a) * 3.5f, randRange(-2.5f, 0.5f), std::cos(a) * 3.5f},
                                  (rand01() < 0.6f) ? Vec4{8.4f, 2.2f, 12.2f, 0.94f} : Vec4{10.5f, 8.2f, 2.2f, 0.94f},
                                  randRange(0.45f, 1.15f) * clampf(m.scale * 0.35f, 0.8f, 2.8f), 0.55f, 1.0f);
                }

                m.skeletonSpawnTimer -= dt;
                if (m.skeletonSpawnTimer <= 0.0f) {
                    m.skeletonSpawnTimer = randRange(5.5f, 7.8f);
                    Vec3 spawnAnchor = m.flying ? m_playerPos : m.pos;
                    if (!m_city->isWater(spawnAnchor.x, spawnAnchor.z)) {
                        spawnPyramidSkeletons(spawnAnchor, (m.scale >= 4.0f) ? 2 : 1);
                    }
                }

                if (!m_debugFlyMode && distToPlayer < 165.0f && m.magicCooldown <= 0.0f) {
                    m.magicCooldown = randRange(2.4f, 3.6f);
                    const Vec3 castPos = m.pos + Vec3{0.0f, m.scale * 1.42f, 0.0f} + fwd * (0.7f * m.scale);
                    const Vec3 aimDir = normalize((m_playerPos + Vec3{0.0f, 1.1f, 0.0f}) - castPos);
                    Projectile bolt{};
                    bolt.pos         = castPos;
                    bolt.prevPos     = castPos;
                    bolt.vel         = aimDir * 52.0f;
                    bolt.life        = 4.0f;
                    bolt.damage      = clampf(14.0f + m.scale * 1.8f, 14.0f, 36.0f);
                    bolt.blastRadius = 0.0f;
                    bolt.kind        = 8;
                    bolt.fromPlayer  = false;
                    bolt.fromPolice  = false;
                    m_projectiles.push_back(bolt);
                    if (m_audio && distanceXZ(m.pos, m_camera.position) < 240.0f) {
                        m_audio->playFireball(castPos);
                    }
                    for (int k = 0; k < 8; ++k) {
                        spawnParticle(castPos, aimDir * randRange(4.0f, 10.0f) + Vec3{randRange(-2,2), randRange(-1,2), randRange(-2,2)},
                                      {8.8f, 2.4f, 12.4f, 1.0f}, randRange(0.35f, 0.85f), 0.32f, 1.0f);
                    }
                }
                if (!m_debugFlyMode && distToPlayer < (3.4f + m.scale * 1.30f) && m.meleeCooldown <= 0.0f) {
                    m.meleeCooldown = 1.45f;
                    const float slamDmg = clampf(10.0f + m.scale * 1.2f, 10.0f, 28.0f);
                    m_hud.health = std::max(0.0f, m_hud.health - slamDmg);
                    m_hud.damageFlashTimer = 0.40f;
                    g_aux.camShake = std::max(g_aux.camShake, 0.85f);
                    if (m_audio) m_audio->playImpact(1.1f, m_playerPos, true);
                }
            }
        }
    }

    // 7. Update Summoned Undead Skeleton Warriors!
    int aliveSkeletons = 0;
    for (auto& sk : m_pyramid.skeletons) {
        if (!sk.alive) continue;
        ++aliveSkeletons;
        sk.prevPos       = sk.pos;
        sk.prevYaw       = sk.yaw;
        sk.prevWalkPhase = sk.walkPhase;
        sk.prevStrideAmp = sk.strideAmp;
        if (sk.damageFlash > 0.0f) sk.damageFlash = std::max(0.0f, sk.damageFlash - dt * 4.0f);
        if (sk.attackCooldown > 0.0f) sk.attackCooldown -= dt;

        const float distP = distanceXZ(sk.pos, m_playerPos);
        const Vec2 toP{m_playerPos.x - sk.pos.x, m_playerPos.z - sk.pos.z};
        if (distP > 1.0f) {
            sk.yaw = approachAngle(sk.yaw, yawFromDirXZ(toP.x, toP.y), dt * 6.5f);
        }
        const Vec3 fwd = forwardFromYaw(sk.yaw);
        if (distP > 2.2f && distP < 280.0f) {
            Vec2 nextXZ{sk.pos.x + fwd.x * 5.2f * dt, sk.pos.z + fwd.z * 5.2f * dt};
            if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
                float sy = std::max(0.20f, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
                m_city->resolveCircleCollision(nextXZ, 0.45f, sy, 1.85f);
                sk.pos.x = nextXZ.x;
                sk.pos.z = nextXZ.y;
                sk.pos.y = std::max(0.20f, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
                sk.strideAmp = lerpf(sk.strideAmp, 1.15f, clampf(dt * 8.0f, 0.0f, 1.0f));
                sk.walkPhase += dt * 7.8f;
                if (sk.walkPhase > TWO_PI * 100.0f) sk.walkPhase -= TWO_PI * 100.0f;
            } else {
                sk.strideAmp = lerpf(sk.strideAmp, 0.0f, clampf(dt * 8.0f, 0.0f, 1.0f));
            }
        } else {
            sk.strideAmp = lerpf(sk.strideAmp, 0.15f, clampf(dt * 8.0f, 0.0f, 1.0f));
            if (!m_debugFlyMode && distP <= 2.6f && sk.attackCooldown <= 0.0f) {
                sk.attackCooldown = 1.25f;
                m_hud.health = std::max(0.0f, m_hud.health - 7.5f);
                m_hud.damageFlashTimer = 0.25f;
                if (m_audio) m_audio->playImpact(0.65f, m_playerPos, true);
            }
        }
    }

    m_hud.mummyActive    = m.active && !m.defeated;
    m_hud.mummyHealth    = m.health;
    m_hud.mummyMaxHealth = m.maxHealth;
    m_hud.mummyHeightM   = m.scale * 1.85f;
    m_hud.skeletonCount  = aliveSkeletons;
    if (m.phase == 3) {
        m_hud.mummyStatusText = "MAGICAL PHARAOH MUMMY  -  BANISHED TO DUST!";
    } else if (m.flying) {
        m_hud.mummyStatusText = "MAGICAL PHARAOH MUMMY  -  FLYING ACROSS THE WATER!!";
    } else {
        m_hud.mummyStatusText = "MAGICAL PHARAOH MUMMY  -  GROWS EVERY TIME YOU HURT IT!";
    }
}

// ============================================================================
// Eastern Snow & Ice Island: Large Icy Cave Magic Diamond, Colossal 85m
// Shrinking Abominable Snow Monster (Largest Monster!) & Evil Snowmen!
// ============================================================================
void GameWorld::triggerSnowDemo(const std::string& mode) {
    if (!m_city || !m_city->snowIsland().valid) return;
    const auto& si = m_city->snowIsland();
    if (mode == "cave") {
        // Place player right outside the Large Icy Cave mouth looking straight at the Magic Diamond & Frozen Yeti!
        m_playerPos = si.caveMouthPos + Vec3{-16.0f, 0.0f, 0.0f};
        m_playerPos.y = std::max(si.floorY, m_city->getGroundHeight(m_playerPos.x, m_playerPos.z));
        m_playerPrevPos = m_playerPos;
        m_playerYaw = HALF_PI;
        m_playerPrevYaw = m_playerYaw;
    } else if (mode == "city") {
        awakenSnowMonster(true);
        // Simulate a couple player hits so Evil Snowmen are also visibly swarming around the 85m Snow Monster!
        damageSnowMonster(1800.0f, m_snowBoss.pos + Vec3{6.0f, 32.0f, 10.0f}, true);
        spawnEvilSnowmen(m_snowBoss.pos + Vec3{0.0f, 4.0f, 22.0f}, 5);
    }
}

void GameWorld::awakenSnowMonster(bool instantCityRampage) {
    if (!m_city || !m_city->snowIsland().valid) return;
    if (m_snowBoss.active && !m_snowBoss.defeated) return;
    const auto& si = m_city->snowIsland();

    m_snowBoss.diamondActive = false;
    m_snowBoss.diamondTaken  = true;
    m_snowBoss.frozenInCave  = false;
    m_snowBoss.active        = true;
    m_snowBoss.defeated      = false;
    m_snowBoss.health        = m_snowBoss.maxHealth;
    m_snowBoss.damageFlash   = 0.0f;
    m_snowBoss.phaseTimer    = 0.0f;
    m_snowBoss.throwCooldown = 3.2f;
    m_snowBoss.meleeCooldown = 0.0f;
    m_snowBoss.snowmanSpawnCooldown = 0.0f;
    m_snowBoss.collapseProgress = 0.0f;
    m_snowBoss.targetBldgIdx = -1;
    m_snowBoss.buildingsSmashed = 0;
    m_snowBoss.snowmen.clear();

    if (instantCityRampage) {
        const float yx = 36.0f, yz = 22.0f;
        const float yy = std::max(CityWorld::GROUND_LEVEL, m_city->getGroundHeight(yx, yz));
        m_snowBoss.pos         = {yx, yy, yz};
        m_snowBoss.prevPos     = m_snowBoss.pos;
        m_snowBoss.yaw         = -HALF_PI;
        m_snowBoss.prevYaw     = -HALF_PI;
        m_snowBoss.scale       = 46.0f; // 46.0x * 1.85m = 85.1m TALL — LARGEST MONSTER IN GTIP!
        m_snowBoss.prevScale   = 46.0f;
        m_snowBoss.targetScale = 46.0f;
        m_snowBoss.phase       = 2;
    } else {
        m_snowBoss.pos         = si.frozenYetiPos;
        m_snowBoss.prevPos     = si.frozenYetiPos;
        m_snowBoss.yaw         = -HALF_PI; // Bursting West (-X) out of the Ice Cave straight toward Downtown!
        m_snowBoss.prevYaw     = -HALF_PI;
        m_snowBoss.scale       = 4.2f;
        m_snowBoss.prevScale   = 4.2f;
        m_snowBoss.targetScale = 46.0f; // Grows enormously into an 85.1m colossal snow titan!
        m_snowBoss.phase       = 1;
    }

    m_playerCash += 15000;
    m_hud.score  += 3500;
    g_aux.camShake = 2.0f;
    m_hud.statusBanner = "YOU TOOK THE MAGIC DIAMOND! (+$15,000)  THE ABOMINABLE SNOW MONSTER AWAKENS & GROWS TO COLOSSAL SIZE!!";
    m_bannerTimer = 7.8f;
    if (m_audio) {
        m_audio->playThunder(1.50f);
        m_audio->playCasinoWin(si.diamondPos);
        m_audio->playBuildingCollapse(si.frozenYetiPos, true);
    }
    // Massive glacial ice prison shatter burst!
    for (int k = 0; k < 36; ++k) {
        spawnParticle(si.frozenYetiPos + Vec3{randRange(-5.0f, 5.0f), randRange(0.8f, 9.0f), randRange(-5.0f, 5.0f)},
                      {randRange(-12.0f, 12.0f), randRange(4.0f, 16.0f), randRange(-12.0f, 12.0f)},
                      (k & 1) ? Vec4{0.86f, 0.96f, 1.00f, 0.98f} : Vec4{0.34f, 0.90f, 1.00f, 0.98f},
                      randRange(0.65f, 1.85f), randRange(0.75f, 1.65f), (k & 1) ? 0.0f : 1.0f);
    }
}

bool GameWorld::rayHitSnowMonster(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const {
    if (!m_snowBoss.active || m_snowBoss.defeated || m_snowBoss.phase == 3) return false;
    const float sc = m_snowBoss.scale;
    const Vec3 centers[3] = {
        m_snowBoss.pos + Vec3{0.0f, 1.72f * sc, 0.0f}, // Horned Snow Monster Head (1.55x crit!)
        m_snowBoss.pos + Vec3{0.0f, 1.22f * sc, 0.0f}, // Massive Shaggy Chest & Shoulders
        m_snowBoss.pos + Vec3{0.0f, 0.56f * sc, 0.0f}, // Colossal Yeti Legs & Waist
    };
    const float radii[3] = {0.36f * sc, 0.58f * sc, 0.52f * sc};
    bool hit = false;
    float bestT = maxDist;
    bool bestWeak = false;
    for (int i = 0; i < 3; ++i) {
        float t = 0.0f;
        if (raySphereHit(orig, dir, centers[i], radii[i], bestT, t)) {
            bestT = t;
            bestWeak = (i == 0);
            hit = true;
        }
    }
    if (hit) {
        outT = bestT;
        outWeakspot = bestWeak;
    }
    return hit;
}

void GameWorld::spawnEvilSnowmen(const Vec3& spawnOrigin, int count) {
    if (!m_city) return;
    int aliveCnt = 0;
    for (const auto& sm : m_snowBoss.snowmen) {
        if (sm.alive) ++aliveCnt;
    }
    for (int s = 0; s < count && aliveCnt < 18; ++s) {
        const float ang = randRange(0.0f, TWO_PI);
        const float rad = randRange(6.0f, 18.0f);
        Vec2 sxz{spawnOrigin.x + std::cos(ang) * rad, spawnOrigin.z + std::sin(ang) * rad};
        if (m_city->isWater(sxz.x, sxz.y)) {
            // Spawn near the player on dry ground if the giant Yeti was wading across the strait!
            sxz = {m_playerPos.x + std::cos(ang) * 14.0f, m_playerPos.z + std::sin(ang) * 14.0f};
            if (m_city->isWater(sxz.x, sxz.y)) continue;
        }
        float sy = std::max(0.25f, m_city->getGroundHeight(sxz.x, sxz.y));
        m_city->resolveCircleCollision(sxz, 0.60f, sy, 2.0f);

        EvilSnowman sm{};
        sm.id = g_aux.nextEntityId++;
        sm.pos = {sxz.x, std::max(0.25f, m_city->getGroundHeight(sxz.x, sxz.y)), sxz.y};
        sm.prevPos = sm.pos;
        sm.yaw = yawFromDirXZ(m_playerPos.x - sm.pos.x, m_playerPos.z - sm.pos.z);
        sm.prevYaw = sm.yaw;
        sm.scale = randRange(1.02f, 1.24f);
        sm.health = 85.0f;
        sm.throwCooldown = randRange(1.4f, 2.8f);
        sm.meleeCooldown = 0.6f;
        sm.alive = true;

        bool reused = false;
        for (auto& existing : m_snowBoss.snowmen) {
            if (!existing.alive) {
                existing = sm;
                reused = true;
                break;
            }
        }
        if (!reused) m_snowBoss.snowmen.push_back(sm);
        ++aliveCnt;

        for (int k = 0; k < 10; ++k) {
            spawnParticle(sm.pos + Vec3{randRange(-0.7f, 0.7f), randRange(0.2f, 1.8f), randRange(-0.7f, 0.7f)},
                          {randRange(-3.5f, 3.5f), randRange(2.0f, 6.5f), randRange(-3.5f, 3.5f)},
                          (k & 1) ? Vec4{0.94f, 0.98f, 1.00f, 0.96f} : Vec4{0.38f, 0.88f, 1.00f, 0.94f},
                          randRange(0.26f, 0.62f), randRange(0.45f, 0.95f), 0.0f);
        }
    }
}

void GameWorld::damageSnowMonster(float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (!m_snowBoss.active || m_snowBoss.defeated || m_snowBoss.phase == 3) return;
    const float prevFlash = m_snowBoss.damageFlash;
    m_snowBoss.health = std::max(0.0f, m_snowBoss.health - dmg);
    m_snowBoss.damageFlash = fromPlayer ? 1.0f : std::max(m_snowBoss.damageFlash, 0.22f);

    if (fromPlayer) {
        m_hud.hitMarkerTimer = 0.22f;
        if (m_audio && prevFlash < 0.70f) m_audio->playImpact(0.92f, hitPos, true);

        // Core Mechanic #1: When hit, the Abominable Snow Monster SHRINKS A BIT (from 46x = 85.1m down to 7.5x = 13.9m)!
        if (m_snowBoss.phase == 2 && m_snowBoss.health > 0.0f) {
            const float hpFrac = clampf(m_snowBoss.health / std::max(1.0f, m_snowBoss.maxHealth), 0.0f, 1.0f);
            const float hpMappedScale = lerpf(7.5f, 46.0f, hpFrac);
            const float hitShrink = clampf(0.24f + dmg * 0.0018f, 0.22f, 1.15f);
            m_snowBoss.targetScale = std::max(7.5f, std::min(m_snowBoss.targetScale - hitShrink, hpMappedScale + 1.5f));
        }

        // Core Mechanic #2: When hit, the Abominable Snow Monster SPAWNS EVIL SNOWMEN!
        if (m_snowBoss.health > 0.0f && m_snowBoss.snowmanSpawnCooldown <= 0.0f) {
            m_snowBoss.snowmanSpawnCooldown = 0.90f;
            const int cnt = (dmg >= 280.0f) ? 2 : 1;
            spawnEvilSnowmen(Vec3{hitPos.x, m_snowBoss.pos.y, hitPos.z}, cnt);
        }
    }

    const int sparkCnt = fromPlayer ? 9 : 2;
    for (int k = 0; k < sparkCnt; ++k) {
        spawnParticle(hitPos, {randRange(-10.0f, 10.0f), randRange(2.5f, 12.0f), randRange(-10.0f, 10.0f)},
                      (k < 4) ? Vec4{0.94f, 0.98f, 1.00f, 0.98f} : Vec4{0.36f, 0.90f, 1.00f, 0.98f},
                      fromPlayer ? randRange(0.65f, 1.60f) : randRange(0.32f, 0.72f),
                      fromPlayer ? randRange(0.38f, 0.80f) : 0.25f, (k & 1) ? 0.0f : 1.0f);
    }

    if (m_snowBoss.health <= 0.0f) {
        m_snowBoss.phase = 3;
        m_snowBoss.collapseProgress = 0.0f;
        m_playerCash += 60000;
        m_hud.score  += 30000;
        g_aux.camShake = 2.0f;
        m_hud.statusBanner = "ABOMINABLE SNOW MONSTER MELTED & DEFEATED!!  +$60,000 BOUNTY  +30,000 PTS!";
        m_bannerTimer = 8.0f;
        if (m_audio) {
            m_audio->playBuildingCollapse(m_snowBoss.pos, true);
            m_audio->playThunder(1.45f);
        }
        spawnExplosion(m_snowBoss.pos + Vec3{0.0f, m_snowBoss.scale * 1.1f, 0.0f}, 2.4f, false);
        for (auto& sm : m_snowBoss.snowmen) sm.alive = false;
    }
}

void GameWorld::damageEvilSnowman(int idx, float dmg, const Vec3& hitPos, bool fromPlayer) {
    if (idx < 0 || idx >= static_cast<int>(m_snowBoss.snowmen.size())) return;
    auto& sm = m_snowBoss.snowmen[static_cast<size_t>(idx)];
    if (!sm.alive) return;
    sm.health -= dmg;
    sm.damageFlash = fromPlayer ? 1.0f : std::max(sm.damageFlash, 0.25f);
    if (fromPlayer) m_hud.hitMarkerTimer = 0.16f;
    const int sp = fromPlayer ? 6 : 2;
    for (int k = 0; k < sp; ++k) {
        spawnParticle(hitPos, {randRange(-4.5f, 4.5f), randRange(1.5f, 6.0f), randRange(-4.5f, 4.5f)},
                      (k & 1) ? Vec4{0.96f, 0.99f, 1.00f, 0.96f} : Vec4{0.42f, 0.90f, 1.00f, 0.94f},
                      randRange(0.18f, 0.42f), randRange(0.32f, 0.65f), 0.0f);
    }
    if (sm.health <= 0.0f) {
        sm.alive = false;
        if (fromPlayer) {
            m_playerCash += 250;
            m_hud.score  += 300;
            if (m_audio) m_audio->playImpact(0.70f, hitPos, true);
        }
        for (int k = 0; k < 16; ++k) {
            spawnParticle(sm.pos + Vec3{randRange(-0.5f, 0.5f), randRange(0.3f, 1.8f), randRange(-0.5f, 0.5f)},
                          {randRange(-5.5f, 5.5f), randRange(2.5f, 8.5f), randRange(-5.5f, 5.5f)},
                          (k == 0) ? Vec4{1.00f, 0.48f, 0.06f, 1.0f} : Vec4{0.95f, 0.98f, 1.00f, 0.96f},
                          randRange(0.22f, 0.50f), randRange(0.42f, 0.90f), 0.0f);
        }
    }
}

void GameWorld::updateSnowIslandAndYeti(float dt, const InputState& input) {
    g_aux.snowDiamondPrompt.clear();
    if (!m_city || !m_city->snowIsland().valid) return;
    const auto& si = m_city->snowIsland();

    // 1. Magic Diamond inside the Large Icy Cave!
    if (m_snowBoss.diamondActive) {
        m_snowBoss.prevDiamondSpin = m_snowBoss.diamondSpin;
        m_snowBoss.diamondSpin = wrapAngle(m_snowBoss.diamondSpin + dt * 2.0f);
        const float dDiam = distance(m_playerPos, m_snowBoss.diamondPos);
        if (dDiam < 60.0f && rand01() < dt * 10.0f) {
            spawnParticle(m_snowBoss.diamondPos + Vec3{randRange(-0.7f, 0.7f), randRange(0.5f, 2.1f), randRange(-0.7f, 0.7f)},
                          {randRange(-0.4f, 0.4f), randRange(0.8f, 2.4f), randRange(-0.4f, 0.4f)},
                          (rand01() < 0.55f) ? Vec4{9.5f, 10.0f, 11.5f, 0.98f} : Vec4{3.2f, 9.2f, 11.5f, 0.96f},
                          randRange(0.12f, 0.28f), randRange(0.55f, 1.20f), 1.0f);
        }
        if (dDiam < 6.8f) {
            g_aux.snowDiamondPrompt = "PRESS [E] TO TAKE THE MAGIC DIAMOND";
            if (input.wasPressed('E')) {
                awakenSnowMonster(false);
            }
        }
    }

    // Ambient falling frost crystals inside & around the Eastern Snow Island
    if (distanceXZ(si.islandCenter, m_camera.position) < 260.0f && rand01() < dt * 14.0f) {
        spawnParticle(m_camera.position + Vec3{randRange(-32.0f, 32.0f), randRange(6.0f, 22.0f), randRange(-32.0f, 32.0f)},
                      {randRange(-1.5f, 1.5f), randRange(-2.6f, -1.2f), randRange(-1.5f, 1.5f)},
                      {0.92f, 0.97f, 1.00f, 0.78f}, randRange(0.16f, 0.34f), randRange(2.0f, 3.8f), 0.0f);
    }

    m_hud.hasIceDiamond = m_snowBoss.diamondTaken;
    if (!m_snowBoss.active || m_snowBoss.defeated) {
        m_hud.snowBossActive = false;
        m_hud.evilSnowmanCount = 0;
        return;
    }

    // 2. Colossal Shrinking Abominable Snow Monster AI!
    auto& sb = m_snowBoss;
    sb.prevPos       = sb.pos;
    sb.prevYaw       = sb.yaw;
    sb.prevPitch     = sb.pitch;
    sb.prevWalkPhase = sb.walkPhase;
    sb.prevStrideAmp = sb.strideAmp;
    sb.prevScale     = sb.scale;
    if (sb.damageFlash > 0.0f) sb.damageFlash = std::max(0.0f, sb.damageFlash - dt * 2.8f);
    if (sb.snowmanSpawnCooldown > 0.0f) sb.snowmanSpawnCooldown = std::max(0.0f, sb.snowmanSpawnCooldown - dt);
    if (sb.throwCooldown > 0.0f) sb.throwCooldown -= dt;
    if (sb.meleeCooldown > 0.0f) sb.meleeCooldown -= dt;

    // Smooth scale animation (grows hugely in Phase 1 -> shrinks bit-by-bit as player hits it in Phase 2!)
    sb.scale = lerpf(sb.scale, sb.targetScale, clampf(dt * (sb.phase == 1 ? 1.15f : 3.6f), 0.0f, 1.0f));

    if (sb.phase == 1) {
        sb.phaseTimer += dt;
        // Stride West out of the Icy Cave while swelling to 85.1m tall!
        sb.pos.x -= dt * 6.5f;
        sb.pos.y = std::max(0.5f, m_city->getGroundHeight(sb.pos.x, sb.pos.z));
        sb.yaw = -HALF_PI;
        sb.strideAmp = 0.85f;
        sb.walkPhase += dt * 1.85f;
        if (rand01() < dt * 22.0f) {
            spawnParticle(sb.pos + Vec3{randRange(-sb.scale * 0.4f, sb.scale * 0.4f), randRange(2.0f, sb.scale * 1.5f), randRange(-sb.scale * 0.4f, sb.scale * 0.4f)},
                          {randRange(-6.0f, 6.0f), randRange(3.0f, 11.0f), randRange(-6.0f, 6.0f)},
                          {0.82f, 0.96f, 1.00f, 0.86f}, randRange(1.2f, 3.6f), 1.1f, 0.0f);
        }
        if (sb.phaseTimer >= 4.2f) {
            sb.phase = 2;
            sb.scale = sb.targetScale;
            sb.prevScale = sb.scale;
            m_hud.statusBanner = "THE 85M ABOMINABLE SNOW MONSTER IS ATTACKING THE CITY!! HIT IT TO SHRINK IT!";
            m_bannerTimer = 6.5f;
        }
    } else if (sb.phase == 3) {
        sb.collapseProgress = std::min(1.0f, sb.collapseProgress + dt / 5.2f);
        sb.pitch = sb.collapseProgress * 1.48f;
        sb.pos.y -= dt * 2.4f;
        if (rand01() < dt * 16.0f) {
            spawnParticle(sb.pos + Vec3{randRange(-12.0f, 12.0f), randRange(2.0f, 22.0f), randRange(-12.0f, 12.0f)},
                          {randRange(-6.0f, 6.0f), randRange(4.0f, 12.0f), randRange(-6.0f, 6.0f)},
                          {0.86f, 0.96f, 1.00f, 0.90f}, randRange(1.6f, 4.2f), 1.2f, 0.0f);
        }
        if (sb.collapseProgress >= 1.0f) {
            sb.defeated = true;
            sb.active = false;
        }
    } else {
        // Phase 2: Colossal Snow Monster marches from the Eastern Snow Island straight into Downtown!
        auto& bldgs = m_city->destructibleBuildings();
        if (sb.targetBldgIdx < 0 || sb.targetBldgIdx >= static_cast<int>(bldgs.size()) || bldgs[static_cast<size_t>(sb.targetBldgIdx)].state != 0) {
            sb.targetBldgIdx = -1;
            float bestD = 1e30f;
            for (int bi = 0; bi < static_cast<int>(bldgs.size()); ++bi) {
                const auto& db = bldgs[static_cast<size_t>(bi)];
                if (db.state != 0) continue;
                const float d = distanceXZ(sb.pos, db.center);
                if (d < bestD && std::abs(db.center.x) < 260.0f && std::abs(db.center.z) < 260.0f) {
                    bestD = d;
                    sb.targetBldgIdx = bi;
                    sb.targetPos = db.center;
                }
            }
            if (sb.targetBldgIdx < 0) sb.targetPos = {0.0f, CityWorld::GROUND_LEVEL, 0.0f};
        }

        const Vec2 toGoal{sb.targetPos.x - sb.pos.x, sb.targetPos.z - sb.pos.z};
        const float goalDist = toGoal.length();
        if (goalDist > 4.0f) {
            sb.yaw = approachAngle(sb.yaw, yawFromDirXZ(toGoal.x, toGoal.y), dt * 0.62f);
        }
        const Vec3 fwd = forwardFromYaw(sb.yaw);
        const float marchSpd = (sb.pos.x > 420.0f) ? 12.5f : clampf(5.2f + sb.scale * 0.06f, 5.6f, 8.0f);
        sb.pos.x += fwd.x * marchSpd * dt;
        sb.pos.z += fwd.z * marchSpd * dt;

        const bool inWater = m_city->isWater(sb.pos.x, sb.pos.z);
        const float gh = m_city->getGroundHeight(sb.pos.x, sb.pos.z);
        const float tgtY = inWater ? std::max(-4.5f, gh) : std::max(CityWorld::GROUND_LEVEL, gh);
        sb.pos.y = lerpf(sb.pos.y, tgtY, clampf(dt * 4.5f, 0.0f, 1.0f));
        sb.strideAmp = 1.05f;
        const float prevStep = std::floor(sb.walkPhase / PI);
        sb.walkPhase += dt * (1.55f / std::max(1.0f, std::sqrt(sb.scale / 22.0f)));
        if (std::floor(sb.walkPhase / PI) > prevStep) {
            const float dCam = distanceXZ(sb.pos, m_camera.position);
            if (dCam < 380.0f) {
                g_aux.camShake = std::max(g_aux.camShake, clampf(1.25f - dCam / 360.0f, 0.18f, 1.05f));
                if (m_audio) m_audio->playImpact(1.25f, sb.pos, true);
            }
            const float stompR = 6.0f + sb.scale * 0.55f;
            smashPropsAlongMotion(sb.pos, fwd * 18.0f, stompR, true, false);
            for (int k = 0; k < 10; ++k) {
                const float a = (TWO_PI * float(k)) / 10.0f;
                spawnParticle(sb.pos + Vec3{std::cos(a) * stompR * 0.45f, 1.6f, std::sin(a) * stompR * 0.45f},
                              {std::cos(a) * 10.0f, randRange(2.5f, 7.5f), std::sin(a) * 10.0f},
                              {0.88f, 0.96f, 1.00f, 0.78f}, randRange(1.2f, 2.8f), 0.95f, 0.0f);
            }
        }

        // Smash target skyscraper once within scaled reach!
        if (sb.targetBldgIdx >= 0 && goalDist < (12.0f + sb.scale * 0.85f)) {
            auto& db = bldgs[static_cast<size_t>(sb.targetBldgIdx)];
            if (db.state == 0) {
                db.health = 0.0f;
                db.state = 1;
                db.collapseTiltYaw = sb.yaw;
                ++sb.buildingsSmashed;
                ++m_buildingsDestroyed;
                if (m_audio) m_audio->playBuildingCollapse(db.center, true);
                spawnBuildingRubble(db.center, db.scale, 18, false);
            }
            sb.targetBldgIdx = -1;
        }

        // Moderate-Damage Giant Frost Snowball Boulder Throw toward Player!
        const float distPlayer = distanceXZ(sb.pos, m_playerPos);
        if (!m_debugFlyMode && distPlayer < 290.0f && sb.throwCooldown <= 0.0f) {
            sb.throwCooldown = randRange(3.2f, 4.6f);
            const Vec3 handPos = sb.pos + fwd * (0.40f * sb.scale) + Vec3{0.0f, 1.32f * sb.scale, 0.0f};
            const Vec3 aimDir = normalize((m_playerPos + Vec3{randRange(-3.5f, 3.5f), 1.2f, randRange(-3.5f, 3.5f)}) - handPos);
            Projectile ball{};
            ball.pos         = handPos;
            ball.prevPos     = handPos;
            ball.vel         = aimDir * 58.0f;
            ball.life        = 5.2f;
            ball.damage      = 14.0f; // Moderate damage as requested!
            ball.blastRadius = 0.0f;
            ball.kind        = 9; // Giant Frost Snowball Boulder!
            ball.fromPlayer  = false;
            ball.fromPolice  = false;
            m_projectiles.push_back(ball);
            if (m_audio && distPlayer < 320.0f) m_audio->playImpact(0.95f, handPos, true);
        }

        // Moderate-Damage Close Frost Stomp!
        if (!m_debugFlyMode && distPlayer < (5.5f + sb.scale * 0.65f) && sb.meleeCooldown <= 0.0f) {
            sb.meleeCooldown = 1.85f;
            m_hud.health = std::max(0.0f, m_hud.health - 13.0f);
            m_hud.damageFlashTimer = 0.35f;
            g_aux.camShake = std::max(g_aux.camShake, 0.85f);
            if (m_audio) m_audio->playImpact(1.0f, m_playerPos, true);
        }
    }

    // 3. Update Spawned Evil Snowmen!
    int aliveSnowmen = 0;
    for (auto& sm : sb.snowmen) {
        if (!sm.alive) continue;
        ++aliveSnowmen;
        sm.prevPos       = sm.pos;
        sm.prevYaw       = sm.yaw;
        sm.prevWalkPhase = sm.walkPhase;
        sm.prevStrideAmp = sm.strideAmp;
        if (sm.damageFlash > 0.0f) sm.damageFlash = std::max(0.0f, sm.damageFlash - dt * 4.0f);
        if (sm.throwCooldown > 0.0f) sm.throwCooldown -= dt;
        if (sm.meleeCooldown > 0.0f) sm.meleeCooldown -= dt;

        const float distP = distanceXZ(sm.pos, m_playerPos);
        const Vec2 toP{m_playerPos.x - sm.pos.x, m_playerPos.z - sm.pos.z};
        if (distP > 1.0f) sm.yaw = approachAngle(sm.yaw, yawFromDirXZ(toP.x, toP.y), dt * 6.0f);
        const Vec3 fwd = forwardFromYaw(sm.yaw);
        if (distP > 3.2f && distP < 280.0f) {
            Vec2 nextXZ{sm.pos.x + fwd.x * 4.8f * dt, sm.pos.z + fwd.z * 4.8f * dt};
            if (!m_city->isWater(nextXZ.x, nextXZ.y)) {
                float sy = std::max(0.20f, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
                m_city->resolveCircleCollision(nextXZ, 0.52f, sy, 2.0f);
                sm.pos.x = nextXZ.x;
                sm.pos.z = nextXZ.y;
                sm.pos.y = std::max(0.20f, m_city->getGroundHeight(nextXZ.x, nextXZ.y));
                sm.strideAmp = lerpf(sm.strideAmp, 1.05f, clampf(dt * 8.0f, 0.0f, 1.0f));
                sm.walkPhase += dt * 7.2f;
                if (sm.walkPhase > TWO_PI * 100.0f) sm.walkPhase -= TWO_PI * 100.0f;
            }
        } else {
            sm.strideAmp = lerpf(sm.strideAmp, 0.15f, clampf(dt * 8.0f, 0.0f, 1.0f));
        }

        // Evil Snowman throws frosty snowballs at mid-range or slashes up close!
        if (!m_debugFlyMode && distP <= 2.8f && sm.meleeCooldown <= 0.0f) {
            sm.meleeCooldown = 1.35f;
            m_hud.health = std::max(0.0f, m_hud.health - 7.0f);
            m_hud.damageFlashTimer = 0.22f;
            if (m_audio) m_audio->playImpact(0.60f, m_playerPos, true);
        } else if (!m_debugFlyMode && distP > 6.0f && distP < 48.0f && sm.throwCooldown <= 0.0f) {
            sm.throwCooldown = randRange(2.4f, 3.8f);
            const Vec3 hand = sm.pos + Vec3{0.0f, 1.45f * sm.scale, 0.0f};
            const Vec3 aim = normalize((m_playerPos + Vec3{randRange(-0.8f, 0.8f), 1.0f, randRange(-0.8f, 0.8f)}) - hand);
            Projectile sbBall{};
            sbBall.pos = hand;
            sbBall.prevPos = hand;
            sbBall.vel = aim * 44.0f;
            sbBall.life = 1.8f;
            sbBall.damage = 6.0f;
            sbBall.kind = 9;
            sbBall.fromPlayer = false;
            sbBall.fromPolice = false;
            m_projectiles.push_back(sbBall);
        }
    }

    // Sync Abominable Snow Monster Boss Bar HUD!
    m_hud.snowBossActive    = sb.active && !sb.defeated;
    m_hud.snowBossHealth    = sb.health;
    m_hud.snowBossMaxHealth = sb.maxHealth;
    m_hud.snowBossHeightM   = sb.scale * 1.85f;
    m_hud.evilSnowmanCount  = aliveSnowmen;
    if (sb.phase == 1) {
        m_hud.snowBossStatusText = "ABOMINABLE SNOW MONSTER  -  AWAKENING & GROWING GIANT!!";
    } else if (sb.phase == 3) {
        m_hud.snowBossStatusText = "ABOMINABLE SNOW MONSTER  -  MELTING AWAY!";
    } else {
        m_hud.snowBossStatusText = "ABOMINABLE SNOW MONSTER  -  HIT IT TO SHRINK IT! (" + std::to_string(sb.buildingsSmashed) + " SMASHED)";
    }
}

// ============================================================================
// GameWorld::appendCharacterInstances (Modular 4-part GPU-Skinned Humanoid + Ragdoll!)
// ============================================================================
void GameWorld::appendCharacterInstances(
    const Vec3& pos, const Vec3& prevPos, float yaw, float prevYaw,
    float walkPhase, float prevWalkPhase, float strideAmp, float prevStrideAmp,
    float aimPitch, float prevAimPitch, float heightScale,
    const Vec3& skinCol, const Vec3& shirtCol, const Vec3& pantsCol, const Vec3& hairCol,
    uint8_t hairStyle, uint8_t torsoStyle, bool drawWeapon,
    bool ragdolled, float ragPitch, float ragRoll,
    float prevRagPitch, float prevRagRoll,
    float ragBlend, float prevRagBlend,
    float ragFlailPhase, float prevRagFlailPhase,
    float ragFlailAmp, float prevRagFlailAmp, float ragPoseSeed,
    bool isSwimming,
    float spectralEmissive)
{
    const Vec3 scaleVec{heightScale, heightScale, heightScale};
    Mat4 model;
    Mat4 prevModel;
    Vec4 skinAnim;
    Vec4 prevSkinAnim;
    if (ragdolled) {
        // Rotate cleanly around the character's local pelvis (0, 0.92, 0) so tumbling & ground draping never pivot around feet!
        const Mat4 pivUp   = Mat4::translate({0.0f,  0.92f, 0.0f});
        const Mat4 pivDown = Mat4::translate({0.0f, -0.92f, 0.0f});
        const Mat4 currLocalRot = pivUp * Mat4::rotateX(ragPitch) * Mat4::rotateZ(ragRoll) * pivDown;
        const Mat4 prevLocalRot = pivUp * Mat4::rotateX(prevRagPitch) * Mat4::rotateZ(prevRagRoll) * pivDown;
        model     = Mat4::translate(pos)     * Mat4::rotateY(yaw)     * Mat4::scale(scaleVec) * currLocalRot;
        prevModel = Mat4::translate(prevPos) * Mat4::rotateY(prevYaw) * Mat4::scale(scaleVec) * prevLocalRot;
        // animParams.w > 1.45 triggers articulated 10-bone GPU ragdoll limb sprawl & flail in shaders/common.glsl!
        skinAnim     = {ragFlailPhase,     ragFlailAmp,     ragPoseSeed, 1.5f + clampf(ragBlend, 0.0f, 1.0f)};
        prevSkinAnim = {prevRagFlailPhase, prevRagFlailAmp, ragPoseSeed, 1.5f + clampf(prevRagBlend, 0.0f, 1.0f)};
    } else if (isSwimming) {
        model     = Mat4::trsYaw(pos, yaw, scaleVec);
        prevModel = Mat4::trsYaw(prevPos, prevYaw, scaleVec);
        // animParams.w = 6.0f triggers Mode 6 prone human freestyle swimming + flutter kick in shaders/common.glsl!
        skinAnim     = {walkPhase,     clampf(strideAmp, 0.35f, 1.30f), 0.0f, 6.0f};
        prevSkinAnim = {prevWalkPhase, clampf(prevStrideAmp, 0.35f, 1.30f), 0.0f, 6.0f};
    } else {
        model     = Mat4::trsYaw(pos, yaw, scaleVec);
        prevModel = Mat4::trsYaw(prevPos, prevYaw, scaleVec);
        // animParams.w = 1.0f enables normal 10-bone GPU skeletal walk skinning
        skinAnim     = {walkPhase,     strideAmp,     aimPitch,     1.0f};
        prevSkinAnim = {prevWalkPhase, prevStrideAmp, prevAimPitch, 1.0f};
    }
    const float distToCamSq = distanceSqXZ(pos, m_camera.position);
    const bool castShad = (distToCamSq < 95.0f * 95.0f);

    // 1. Head (skin tone)
    {
        RenderInstance head{};
        head.mesh = MeshID::CharHead;
        head.model = model;
        head.prevModel = prevModel;
        head.albedoTint = {skinCol.x, skinCol.y, skinCol.z, -1.0f};
        head.pbrParams = {0.56f, 0.0f, spectralEmissive, static_cast<float>(MaterialType::FabricSkin)};
        head.animParams = skinAnim;
        head.prevAnimParams = prevSkinAnim;
        head.castShadow = castShad && (spectralEmissive <= 0.01f);
        m_dynamicInstances.push_back(head);
    }

    // 2. Hair / Police Cap (0=Short, 1=Long, 2=Cap, 255=Skip for Tricorn Hat)
    if (hairStyle != 255) {
        RenderInstance hair{};
        if (hairStyle == 1) hair.mesh = MeshID::CharHairLong;
        else if (hairStyle == 2) hair.mesh = MeshID::CharCap;
        else hair.mesh = MeshID::CharHairShort;
        hair.model = model;
        hair.prevModel = prevModel;
        hair.albedoTint = {hairCol.x, hairCol.y, hairCol.z, -1.0f};
        hair.pbrParams = {hairStyle == 2 ? 0.66f : 0.72f, 0.0f, spectralEmissive, static_cast<float>(MaterialType::FabricSkin)};
        hair.animParams = skinAnim;
        hair.prevAnimParams = prevSkinAnim;
        hair.castShadow = castShad && (spectralEmissive <= 0.01f);
        m_dynamicInstances.push_back(hair);
    }

    // 3. Torso (0=Shirt, 1=Jacket)
    {
        RenderInstance torso{};
        torso.mesh = (torsoStyle == 1) ? MeshID::CharTorsoJacket : MeshID::CharTorsoShirt;
        torso.model = model;
        torso.prevModel = prevModel;
        torso.albedoTint = {shirtCol.x, shirtCol.y, shirtCol.z, -1.0f};
        torso.pbrParams = {torsoStyle == 1 ? 0.54f : 0.78f, torsoStyle == 1 ? 0.06f : 0.0f, spectralEmissive, static_cast<float>(MaterialType::FabricSkin)};
        torso.animParams = skinAnim;
        torso.prevAnimParams = prevSkinAnim;
        torso.castShadow = castShad && (spectralEmissive <= 0.01f);
        m_dynamicInstances.push_back(torso);
    }

    // 4. Legs & Pants
    {
        RenderInstance legs{};
        legs.mesh = MeshID::CharLegsPants;
        legs.model = model;
        legs.prevModel = prevModel;
        legs.albedoTint = {pantsCol.x, pantsCol.y, pantsCol.z, -1.0f};
        legs.pbrParams = {0.82f, 0.0f, spectralEmissive, static_cast<float>(MaterialType::FabricSkin)};
        legs.animParams = skinAnim;
        legs.prevAnimParams = prevSkinAnim;
        legs.castShadow = castShad && (spectralEmissive <= 0.01f);
        m_dynamicInstances.push_back(legs);
    }

    // 5. Optional Carried Rifle / Sidearm (for Cops & 3rd-person Player)
    if (drawWeapon && distToCamSq < 135.0f * 135.0f) {
        const Vec3 fwd = forwardFromYaw(yaw);
        const Vec3 right = rightFromYaw(yaw);
        const Vec3 prevFwd = forwardFromYaw(prevYaw);
        const Vec3 prevRight = rightFromYaw(prevYaw);
        const float bobY = std::abs(std::sin(walkPhase)) * 0.035f * clampf(strideAmp, 0.0f, 1.2f);
        const float prevBobY = std::abs(std::sin(prevWalkPhase)) * 0.035f * clampf(prevStrideAmp, 0.0f, 1.2f);
        const Vec3 wPos = pos + Vec3{0.0f, (1.24f + bobY) * heightScale, 0.0f} + right * (0.24f * heightScale) + fwd * (0.34f * heightScale);
        const Vec3 wPrevPos = prevPos + Vec3{0.0f, (1.24f + prevBobY) * heightScale, 0.0f} + prevRight * (0.24f * heightScale) + prevFwd * (0.34f * heightScale);
        const float wScale = 0.92f * heightScale;

        RenderInstance gun{};
        gun.mesh = MeshID::WeaponRifle;
        gun.model = Mat4::trs(wPos, yaw, -aimPitch * 0.55f, 0.0f, {wScale, wScale, wScale});
        gun.prevModel = Mat4::trs(wPrevPos, prevYaw, -prevAimPitch * 0.55f, 0.0f, {wScale, wScale, wScale});
        gun.albedoTint = {0.16f, 0.17f, 0.19f, -1.0f};
        gun.pbrParams = {0.32f, 0.86f, 0.0f, static_cast<float>(MaterialType::ChromeMetal)};
        gun.animParams = {walkPhase, strideAmp, aimPitch, 0.0f};
        gun.prevAnimParams = {prevWalkPhase, prevStrideAmp, prevAimPitch, 0.0f};
        gun.castShadow = false;
        m_dynamicInstances.push_back(gun);
    }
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

    // ---- 1. Player Modular GPU-Skinned Character & Equipped Weapon ----
    if (m_activeVehicleIdx < 0 && !m_debugFlyMode) {
        const bool ridingAttraction = (m_activeRideType >= 0);
        const bool ridingAnimal = (m_activeAnimalIdx >= 0);
        const bool seatedPose = ridingAttraction || ridingAnimal;
        const float playerAimPitch = (!ridingAttraction && (m_hud.aiming || m_muzzleFlashTimer > 0.0f))
            ? clampf(m_camera.pitch, -0.75f, 0.75f)
            : (ridingAttraction ? 0.15f : 0.0f);
        if (!m_camera.firstPerson) {
            const bool useDefaultRifle = (!ridingAttraction && !g_aux.playerSwimming && m_weapon == WeaponType::AssaultRifle);
            const Vec3 renderPos = seatedPose ? (m_playerPos + Vec3{0.0f, -0.42f, 0.0f}) : m_playerPos;
            const Vec3 renderPrevPos = seatedPose ? (m_playerPrevPos + Vec3{0.0f, -0.42f, 0.0f}) : m_playerPrevPos;
            const float rideAmp = (m_activeRideType == 2 || (m_activeRideType == 3 && m_dropTowerPhase == 3)) ? 0.48f : 0.16f;
            appendCharacterInstances(
                renderPos, renderPrevPos, m_playerYaw, m_playerPrevYaw,
                ridingAttraction ? m_rideCheerPhase : m_playerWalkPhase,
                ridingAttraction ? m_prevRideCheerPhase : m_playerPrevWalkPhase,
                ridingAttraction ? rideAmp : (ridingAnimal ? 0.08f : m_playerStrideAmp),
                ridingAttraction ? rideAmp : (ridingAnimal ? 0.08f : m_playerPrevStrideAmp),
                playerAimPitch, m_playerPrevAimPitch, 1.02f,
                Vec3{0.86f, 0.69f, 0.56f}, // Natural warm skin tone
                Vec3{0.14f, 0.15f, 0.18f}, // Sleek dark leather jacket
                Vec3{0.14f, 0.21f, 0.36f}, // Classic dark indigo jeans
                Vec3{0.10f, 0.08f, 0.07f}, // Styled dark hair
                0u,                        // Short styled hair
                1u,                        // Leather jacket
                useDefaultRifle,
                false, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                (!ridingAttraction && g_aux.playerSwimming)
            );
        }
        m_playerPrevAimPitch = playerAimPitch;

        // First-person weapon OR Pistol/Shotgun/RocketLauncher/LaserGun in 3rd-person (stowed while riding fairground attractions!)
        if (!ridingAttraction && !g_aux.playerSwimming && (m_camera.firstPerson || m_weapon != WeaponType::AssaultRifle)) {
            Vec3 wScale{1.0f, 1.0f, 1.0f};
            if (m_weapon == WeaponType::Pistol) wScale = {0.72f, 0.72f, 0.52f};
            else if (m_weapon == WeaponType::Shotgun) wScale = {1.12f, 1.05f, 1.18f};
            else if (m_weapon == WeaponType::RocketLauncher) wScale = {1.08f, 1.08f, 1.08f};
            else if (m_weapon == WeaponType::LaserGun) wScale = {1.02f, 1.02f, 1.02f};
            else if (m_weapon == WeaponType::Flamethrower) wScale = {1.06f, 1.06f, 1.06f};

            Vec3 wPos{};
            Vec3 wPrevPos{};
            float wYaw = m_playerYaw;
            float wPrevYaw = m_playerPrevYaw;
            float wPitch = 0.0f;
            const bool isRpg   = (m_weapon == WeaponType::RocketLauncher);
            const bool isLaser = (m_weapon == WeaponType::LaserGun);
            const bool isFlame = (m_weapon == WeaponType::Flamethrower);
            if (m_camera.firstPerson) {
                wPos = m_camera.position + m_camera.forward * (isRpg ? 0.38f : 0.48f) + m_camera.right * (isRpg ? 0.26f : 0.18f) - m_camera.up * (isRpg ? 0.14f : 0.18f);
                wPrevPos = wPos;
                wYaw = m_camera.yaw;
                wPrevYaw = m_camera.yaw;
                wPitch = -m_camera.pitch;
            } else {
                Vec3 fwd = forwardFromYaw(m_playerYaw);
                Vec3 right = rightFromYaw(m_playerYaw);
                Vec3 prevFwd = forwardFromYaw(m_playerPrevYaw);
                Vec3 prevRight = rightFromYaw(m_playerPrevYaw);
                float hOff = isRpg ? 1.50f : 1.28f;
                float fOff = isRpg ? 0.18f : 0.36f;
                wPos = m_playerPos + Vec3{0.0f, hOff, 0.0f} + right * (isRpg ? 0.30f : 0.26f) + fwd * fOff;
                wPrevPos = m_playerPrevPos + Vec3{0.0f, hOff, 0.0f} + prevRight * (isRpg ? 0.30f : 0.26f) + prevFwd * fOff;
                wPitch = (m_hud.aiming || isRpg || isLaser || isFlame) ? -m_camera.pitch * 0.72f : 0.0f;
            }
            RenderInstance wInst{};
            wInst.mesh = isRpg ? MeshID::WeaponRocketLauncher
                       : (isLaser ? MeshID::WeaponLaserGun
                                  : (isFlame ? MeshID::WeaponFlamethrower : MeshID::WeaponRifle));
            wInst.model = Mat4::trs(wPos, wYaw, wPitch, 0.0f, wScale);
            wInst.prevModel = Mat4::trs(wPrevPos, wPrevYaw, wPitch, 0.0f, wScale);
            wInst.albedoTint = isFlame ? Vec4{0.98f, 0.96f, 0.92f, -1.0f}
                                       : (isLaser ? Vec4{0.96f, 0.99f, 1.00f, -1.0f}
                                                  : (isRpg ? Vec4{0.92f, 0.94f, 0.90f, -1.0f} : Vec4{0.18f, 0.19f, 0.21f, -1.0f}));
            wInst.pbrParams = isFlame
                ? Vec4{0.34f, 0.52f, 0.65f, static_cast<float>(MaterialType::WoodMetal)}
                : (isLaser ? Vec4{0.24f, 0.62f, 1.45f, static_cast<float>(MaterialType::WoodMetal)}
                           : (isRpg ? Vec4{0.54f, 0.45f, 0.0f, static_cast<float>(MaterialType::WoodMetal)}
                                    : Vec4{0.32f, 0.85f, 0.0f, static_cast<float>(MaterialType::ChromeMetal)}));
            wInst.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
            wInst.prevAnimParams = wInst.animParams;
            wInst.castShadow = !m_camera.firstPerson;
            m_dynamicInstances.push_back(wInst);
        }
    }

    // ---- 2. Live Working 3D Traffic Signal Bulbs & Store Alarm Beacons ----
    if (m_city) {
        const auto& signals = m_city->trafficSignals();
        m_city->queryTrafficSignals(m_camera.position.x, m_camera.position.z, 260.0f, m_scratchSignalIndices);
        for (uint32_t sigIdx : m_scratchSignalIndices) {
            if (sigIdx >= signals.size() || m_city->isTrafficSignalDisabled(sigIdx)) continue;
            const auto& sig = signals[sigIdx];
            if (distanceSqXZ(sig.redBulbPos, m_camera.position) > 260.0f * 260.0f) continue;
            // Phase: 0 = X Green / Z Red, 1 = X Yellow / Z Red, 2 = X Red / Z Green, 3 = X Red / Z Yellow
            const int phase = m_city->getTrafficPhase(sig.nodeIndex, m_simTime);
            Vec3 bulbPos = sig.redBulbPos;
            Vec3 bulbCol{1.00f, 0.12f, 0.08f}; // Red
            if (sig.controlsXAxis) {
                if (phase == 0) {
                    bulbPos = sig.greenBulbPos;
                    bulbCol = {0.12f, 1.00f, 0.32f}; // Green
                } else if (phase == 1) {
                    bulbPos = sig.yellowBulbPos;
                    bulbCol = {1.00f, 0.78f, 0.08f}; // Yellow
                }
            } else {
                if (phase == 2) {
                    bulbPos = sig.greenBulbPos;
                    bulbCol = {0.12f, 1.00f, 0.32f}; // Green
                } else if (phase == 3) {
                    bulbPos = sig.yellowBulbPos;
                    bulbCol = {1.00f, 0.78f, 0.08f}; // Yellow
                }
            }

            RenderInstance bulb{};
            bulb.mesh = MeshID::TrafficSignalBulb;
            bulb.model = Mat4::translate(bulbPos);
            bulb.prevModel = bulb.model;
            bulb.albedoTint = {bulbCol.x, bulbCol.y, bulbCol.z, -1.0f};
            bulb.pbrParams = {0.15f, 0.0f, 8.0f, static_cast<float>(MaterialType::EmissiveNeon)};
            bulb.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
            bulb.prevAnimParams = bulb.animParams;
            bulb.castShadow = false;
            m_dynamicInstances.push_back(bulb);
        }

        // Storefront flashing red alarm beacons + heist Minimap Blips
        const auto& stores = m_city->stores();
        for (size_t i = 0; i < stores.size(); ++i) {
            const StoreLocation& st = stores[i];
            const bool alarmOn = (i < m_storeAlarmTimers.size() && m_storeAlarmTimers[i] > 0.0f);
            if (alarmOn && std::sin(m_simTime * 11.5f) > 0.0f && distanceSqXZ(st.alarmPos, m_camera.position) < 280.0f * 280.0f) {
                RenderInstance beacon{};
                beacon.mesh = MeshID::TrafficSignalBulb;
                beacon.model = Mat4::trsYaw(st.alarmPos, 0.0f, {1.6f, 1.6f, 1.6f});
                beacon.prevModel = beacon.model;
                beacon.albedoTint = {1.0f, 0.10f, 0.08f, -1.0f};
                beacon.pbrParams = {0.12f, 0.0f, 12.0f, static_cast<float>(MaterialType::EmissiveNeon)};
                beacon.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                beacon.prevAnimParams = beacon.animParams;
                beacon.castShadow = false;
                m_dynamicInstances.push_back(beacon);
            }

            // Always show Banks (5), Jewelry Stores (6), and Corner Stores (7) on Minimap radar!
            uint32_t blipKind = 7u;
            if (st.type == StoreType::Bank) blipKind = 5u;
            else if (st.type == StoreType::JewelryStore) blipKind = 6u;
            m_hud.blips.push_back({st.entrancePos.x, st.entrancePos.z, blipKind});
        }

        // Always show Grand Theft City Zoo (11), Emerald Central Park (12), Enterable Halls (13), Police HQ (14) & Amusement Park (15)!
        m_hud.blips.push_back({m_city->zooCenter().x, m_city->zooCenter().z, 11u});
        m_hud.blips.push_back({m_city->dinoZooCenter().x, m_city->dinoZooCenter().z, 30u});
        m_hud.blips.push_back({m_city->centralParkCenter().x, m_city->centralParkCenter().z, 12u});
        for (const auto& eb : m_city->enterableBuildings()) {
            m_hud.blips.push_back({eb.doorPos.x, eb.doorPos.z, 13u});
        }
        if (m_city->policeStation().valid) {
            m_hud.blips.push_back({m_city->policeStation().center.x, m_city->policeStation().center.z, 14u});
        }
        if (m_city->amusementPark().valid) {
            m_hud.blips.push_back({m_city->amusementPark().center.x, m_city->amusementPark().center.z, 15u});
        }
        if (m_city->hospital().valid) {
            m_hud.blips.push_back({m_city->hospital().center.x, m_city->hospital().center.z, 17u});
        }
        if (m_city->graveyard().valid) {
            m_hud.blips.push_back({m_city->graveyard().center.x, m_city->graveyard().center.z, 18u});
        }
        if (m_city->beachBar().valid) {
            m_hud.blips.push_back({m_city->beachBar().center.x, m_city->beachBar().center.z, 19u});
        }
        // Static Opt-In Mini-Game & Casino Landmark Blips (21=HotelCasino, 22=DeliveryDepot, 23=ZooRanger)
        if (m_city->hotelCasino().valid) {
            m_hud.blips.push_back({m_city->hotelCasino().center.x, m_city->hotelCasino().center.z, 21u});
        }
        if (m_city->deliveryDepot().valid) {
            m_hud.blips.push_back({m_city->deliveryDepot().kioskPos.x, m_city->deliveryDepot().kioskPos.z, 22u});
        }
        if (m_city->zooRanger().valid) {
            m_hud.blips.push_back({m_city->zooRanger().kioskPos.x, m_city->zooRanger().kioskPos.z, 23u});
        }
        // Coastal Cliff Sea Cave Landmark Blips (25 = Sea Cave)
        for (const auto& sc : m_city->seaCaves()) {
            m_hud.blips.push_back({sc.center.x, sc.center.z, 25u});
        }
        // Central Park Underground Base Elevator (26) & Grand Theft City Academy School (27)
        if (m_city->undergroundBase().valid) {
            const auto& ub = m_city->undergroundBase();
            m_hud.blips.push_back({ub.elevatorPos.x, ub.elevatorPos.z, 26u});
            // Render animated moving Glass-and-Steel Park Elevator Cabin!
            if (distanceSqXZ(ub.elevatorPos, m_camera.position) < 220.0f * 220.0f) {
                RenderInstance cab{};
                cab.mesh = MeshID::ParkElevatorCabin;
                cab.model     = Mat4::trsYaw({ub.elevatorPos.x, m_parkElevY,     ub.elevatorPos.z}, 0.0f, Vec3(1.0f));
                cab.prevModel = Mat4::trsYaw({ub.elevatorPos.x, m_prevParkElevY, ub.elevatorPos.z}, 0.0f, Vec3(1.0f));
                cab.albedoTint = {0.96f, 0.99f, 1.00f, -1.0f};
                cab.pbrParams  = {0.26f, 0.68f, 0.55f, static_cast<float>(MaterialType::WoodMetal)};
                cab.prevAnimParams = cab.animParams;
                cab.castShadow = false;
                m_dynamicInstances.push_back(cab);
            }
        }
        // Render Automatic Bi-Parting Translucent Glass Sliding Doors + Overhead Tracks + Motion Sensors
        // across ALL Stores, Banks, Towers, Midrises, Warehouses, Landmarks & Homes!
        {
            const auto& doors = m_city->automaticDoors();
            const auto& destr = m_city->destructibleBuildings();
            for (size_t di = 0; di < doors.size() && di < m_doorStates.size(); ++di) {
                const auto& door = doors[di];
                if (door.destructibleIdx >= 0 &&
                    static_cast<size_t>(door.destructibleIdx) < destr.size() &&
                    destr[static_cast<size_t>(door.destructibleIdx)].state != 0) {
                    continue;
                }
                const float camDistSq = distanceSqXZ(door.center, m_camera.position);
                if (camDistSq > 190.0f * 190.0f) continue;

                const auto& st = m_doorStates[di];
                const float e     = st.openAmount * st.openAmount * (3.0f - 2.0f * st.openAmount);
                const float prevE = st.prevOpenAmount * st.prevOpenAmount * (3.0f - 2.0f * st.prevOpenAmount);

                const float cy = std::cos(door.yaw);
                const float sy = std::sin(door.yaw);
                const Vec3 rightDir{cy, 0.0f, -sy};
                const Vec3 outDir  {sy, 0.0f,  cy};

                const float slideOff     = door.halfWidth * (0.50f + 0.86f * e);
                const float prevSlideOff = door.halfWidth * (0.50f + 0.86f * prevE);
                const Vec3 leafScale{door.halfWidth + 0.02f, door.height, door.thickness};

                // Glass tint by architectural style (warm bronze for villas/hotels, clinical blue-teal for hospital, crisp clear-blue for stores/towers)
                Vec3 glassTint{0.82f, 0.94f, 1.00f};
                if (door.style == 2)      glassTint = {0.90f, 0.92f, 0.98f};
                else if (door.style == 3) glassTint = {0.76f, 0.96f, 0.98f};
                else if (door.style == 6) glassTint = {0.94f, 0.92f, 0.88f};

                // Left & Right bi-parting anodized frames + genuine translucent tempered glass panes
                for (float side : {-1.0f, 1.0f}) {
                    const Mat4 leafM     = Mat4::trsYaw(door.center + rightDir * (side * slideOff),     door.yaw, leafScale);
                    const Mat4 prevLeafM = Mat4::trsYaw(door.center + rightDir * (side * prevSlideOff), door.yaw, leafScale);

                    RenderInstance leaf{};
                    leaf.mesh       = MeshID::SlidingDoorPanel;
                    leaf.model      = leafM;
                    leaf.prevModel  = prevLeafM;
                    leaf.albedoTint = {door.frameColor.x, door.frameColor.y, door.frameColor.z, -1.0f};
                    leaf.pbrParams  = {0.16f, 0.78f, 0.0f, static_cast<float>(MaterialType::CarPaint)};
                    leaf.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                    leaf.prevAnimParams = leaf.animParams;
                    leaf.castShadow = (camDistSq < 75.0f * 75.0f);
                    m_dynamicInstances.push_back(leaf);

                    // Matching translucent tempered glass pane (or corrugated steel + upper vision glass on Warehouse bays!)
                    RenderInstance glass{};
                    glass.mesh       = MeshID::SlidingDoorGlass;
                    glass.model      = leafM;
                    glass.prevModel  = prevLeafM;
                    glass.albedoTint = {glassTint.x, glassTint.y, glassTint.z, 1.0f};
                    glass.pbrParams  = {0.06f, 0.0f, (door.style == 5) ? 1.0f : 0.0f, 0.0f};
                    glass.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                    glass.prevAnimParams = glass.animParams;
                    glass.castShadow = false;
                    m_dynamicInstances.push_back(glass);
                }

                // Overhead anodized sliding-door transom track header bar
                if (camDistSq < 120.0f * 120.0f) {
                    RenderInstance track{};
                    track.mesh       = MeshID::CrateProp;
                    track.model      = Mat4::trsYaw(door.center + Vec3{0.0f, door.height - 0.03f, 0.0f}, door.yaw,
                                                    {door.halfWidth * 2.04f, 0.13f, door.thickness + 0.08f});
                    track.prevModel  = track.model;
                    track.albedoTint = {door.frameColor.x * 0.75f, door.frameColor.y * 0.75f, door.frameColor.z * 0.75f, -1.0f};
                    track.pbrParams  = {0.26f, 0.72f, 0.0f, static_cast<float>(MaterialType::WoodMetal)};
                    track.prevAnimParams = track.animParams;
                    track.castShadow = false;
                    m_dynamicInstances.push_back(track);

                    // Flush brushed-metal bottom sliding-door guide threshold sill track
                    if (camDistSq < 85.0f * 85.0f) {
                        RenderInstance sill{};
                        sill.mesh       = MeshID::SidewalkBlock;
                        sill.model      = Mat4::trsYaw(door.center + Vec3{0.0f, 0.008f, 0.0f},
                                                       door.yaw, {door.halfWidth * 2.02f, 0.018f, door.thickness + 0.06f});
                        sill.prevModel  = sill.model;
                        sill.albedoTint = {0.72f, 0.75f, 0.78f, -1.0f};
                        sill.pbrParams  = {0.34f, 0.76f, 0.0f, static_cast<float>(MaterialType::ChromeMetal)};
                        sill.prevAnimParams = sill.animParams;
                        sill.castShadow = false;
                        m_dynamicInstances.push_back(sill);
                    }
                }

                // Overhead infrared motion-sensor pod & live status LED mounted on the exterior lintel
                const Vec3 sensorPos = door.center + outDir * door.sensorOffsetZ + Vec3{0.0f, door.height + 0.02f, 0.0f};
                const bool isResidential = (door.style == 6);
                const bool isWarehouse   = (door.style == 5);
                RenderInstance pod{};
                pod.mesh       = MeshID::CrateProp;
                pod.model      = Mat4::trsYaw(sensorPos, door.yaw,
                                              isResidential ? Vec3{0.34f, 0.07f, 0.07f}
                                                            : (isWarehouse ? Vec3{0.82f, 0.18f, 0.15f} : Vec3{0.62f, 0.13f, 0.12f}));
                pod.prevModel  = pod.model;
                pod.albedoTint = isWarehouse ? Vec4{0.92f, 0.72f, 0.12f, -1.0f}
                               : (isResidential ? Vec4{0.32f, 0.25f, 0.18f, -1.0f} : Vec4{0.10f, 0.11f, 0.13f, -1.0f});
                pod.pbrParams  = {0.36f, 0.55f, 0.0f, static_cast<float>(MaterialType::WoodMetal)};
                pod.prevAnimParams = pod.animParams;
                pod.castShadow = false;
                m_dynamicInstances.push_back(pod);

                const bool activeLed = (st.sensorActive || st.openAmount > 0.15f);
                RenderInstance led{};
                led.mesh       = MeshID::SidewalkBlock;
                led.model      = Mat4::trsYaw(sensorPos + Vec3{0.0f, isResidential ? 0.024f : 0.048f, 0.0f} + outDir * (isResidential ? 0.04f : 0.075f),
                                              door.yaw, isResidential ? Vec3{0.07f, 0.024f, 0.018f} : Vec3{0.12f, 0.038f, 0.026f});
                led.prevModel  = led.model;
                led.albedoTint = activeLed ? Vec4{0.14f, 1.00f, 0.38f, -1.0f} : Vec4{1.00f, 0.56f, 0.14f, -1.0f};
                led.pbrParams  = {0.15f, 0.0f, activeLed ? 4.2f : 1.6f, static_cast<float>(MaterialType::EmissiveNeon)};
                led.prevAnimParams = led.animParams;
                led.castShadow = false;
                m_dynamicInstances.push_back(led);
            }
        }
        if (m_city->undergroundBase().valid) {
            const auto& ub = m_city->undergroundBase();
            // Render Glowing Prototype Laser Gun Armory Pedestal inside the Secret Underground Base!
            if (m_city->isInsideUndergroundBase(m_camera.position) || m_playerInParkElevator) {
                const Vec3 laserPadPos{ub.baseCenter.x + 5.5f, ub.baseFloorY + 0.16f, ub.baseCenter.z};
                // Titanium containment pedestal base
                RenderInstance ped{};
                ped.mesh = MeshID::CrateProp;
                ped.model = Mat4::trsYaw(laserPadPos + Vec3{0.0f, 0.46f, 0.0f}, 0.0f, {1.15f, 0.92f, 1.15f});
                ped.prevModel = ped.model;
                ped.albedoTint = {0.18f, 0.24f, 0.30f, -1.0f};
                ped.pbrParams = {0.28f, 0.80f, 0.25f, static_cast<float>(MaterialType::ChromeMetal)};
                ped.prevAnimParams = ped.animParams;
                ped.castShadow = true;
                m_dynamicInstances.push_back(ped);

                // Glowing cyan top containment ring
                RenderInstance ring{};
                ring.mesh = MeshID::SidewalkBlock;
                ring.model = Mat4::trsYaw(laserPadPos + Vec3{0.0f, 0.94f, 0.0f}, m_simTime * 0.6f, {0.95f, 0.05f, 0.95f});
                ring.prevModel = Mat4::trsYaw(laserPadPos + Vec3{0.0f, 0.94f, 0.0f}, (m_simTime - 0.016f) * 0.6f, {0.95f, 0.05f, 0.95f});
                ring.albedoTint = {0.18f, 0.92f, 1.00f, -1.0f};
                ring.pbrParams = {0.15f, 0.0f, (m_baseLaserCooldown <= 0.0f) ? 3.2f : 0.8f, static_cast<float>(MaterialType::EmissiveNeon)};
                ring.prevAnimParams = ring.animParams;
                ring.castShadow = false;
                m_dynamicInstances.push_back(ring);

                // Hovering, rotating Prototype Sci-Fi Laser Gun when charged & ready!
                if (m_baseLaserCooldown <= 0.0f) {
                    const float spin = m_simTime * 1.45f;
                    const float prevSpin = spin - 0.024f;
                    const float hov = 1.42f + 0.11f * std::sin(m_simTime * 2.6f);
                    const float prevHov = 1.42f + 0.11f * std::sin((m_simTime - 0.016f) * 2.6f);
                    RenderInstance lg{};
                    lg.mesh = MeshID::WeaponLaserGun;
                    lg.model     = Mat4::trs(laserPadPos + Vec3{0.0f, hov, 0.0f}, spin, 0.08f, 0.0f, {1.75f, 1.75f, 1.75f});
                    lg.prevModel = Mat4::trs(laserPadPos + Vec3{0.0f, prevHov, 0.0f}, prevSpin, 0.08f, 0.0f, {1.75f, 1.75f, 1.75f});
                    lg.albedoTint = {0.95f, 0.99f, 1.00f, -1.0f};
                    lg.pbrParams = {0.18f, 0.72f, 2.4f, static_cast<float>(MaterialType::WoodMetal)};
                    lg.prevAnimParams = lg.animParams;
                    lg.castShadow = false;
                    m_dynamicInstances.push_back(lg);

                    if (m_particleVertices.size() + 2 < kMaxParticles) {
                        const float ang = m_simTime * 2.8f;
                        const float h = std::fmod(m_simTime * 1.1f, 1.2f);
                        ParticleVertex pv{};
                        pv.pos = laserPadPos + Vec3{std::cos(ang) * 0.55f, 1.0f + h, std::sin(ang) * 0.55f};
                        pv.size = 0.14f * (1.0f - h / 1.3f);
                        pv.color = {0.25f, 4.5f, 6.0f, 0.65f};
                        pv.type = 2.0f;
                        m_particleVertices.push_back(pv);
                    }
                }
            }
        }
        if (m_city->school().valid) {
            m_hud.blips.push_back({m_city->school().center.x, m_city->school().center.z, 27u});
        }
        if (m_city->dragonCave().valid) {
            m_hud.blips.push_back({m_city->dragonCave().center.x, m_city->dragonCave().center.z, 28u});
        }
        if (m_city->waterDragonCave().valid) {
            m_hud.blips.push_back({m_city->waterDragonCave().center.x, m_city->waterDragonCave().center.z, 28u});
        }

        // Weather-Dependent Beach Umbrellas (all 24 colorful umbrellas visible ONLY in sunny weather; stowed in Rain/Fog!)
        const bool sunnyBeach =
            (gfx.weather == WeatherType::Clear || gfx.weather == WeatherType::PartlyCloudy) &&
            (gfx.rainIntensity < 0.08f);
        if (sunnyBeach) {
            for (const auto& spot : m_city->beachSpots()) {
                if (!spot.hasUmbrella) continue;
                const float distSq = distanceSqXZ(spot.umbrellaPos, m_camera.position);
                if (distSq > 280.0f * 280.0f) continue;
                RenderInstance umb{};
                umb.mesh = MeshID::BeachUmbrella;
                umb.model = Mat4::trsYaw(spot.umbrellaPos, spot.yaw, {1.0f, 1.0f, 1.0f});
                umb.prevModel = umb.model;
                umb.albedoTint = {spot.color.x, spot.color.y, spot.color.z, -1.0f};
                umb.pbrParams = {0.62f, 0.02f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
                umb.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                umb.prevAnimParams = umb.animParams;
                umb.castShadow = (distSq < 180.0f * 180.0f);
                m_dynamicInstances.push_back(umb);
            }
        }
    }

    // ---- 3. Vehicles (Bodies + 4 or 6 Spinning Wheels each) & Boats ----
    int activeTraffic = 0;
    int activePolice = 0;

    for (const auto& v : m_vehicles) {
        if (!v.wrecked) {
            if (v.isPolice) ++activePolice;
            else if (v.occupiedByAI) ++activeTraffic;
        }

        const float distToCam = distanceXZ(v.pos, m_camera.position);
        if (distToCam < 480.0f) {
            const GlbVehicleOverrideInfo& glbInfo = GlbLoader::getVehicleOverride(v.bodyMesh);
            RenderInstance body{};
            body.mesh = v.bodyMesh;
            body.model = Mat4::trs(v.pos, v.yaw, v.pitch, v.roll, {1.0f, 1.0f, 1.0f});
            body.prevModel = Mat4::trs(v.prevPos, v.prevYaw, v.pitch, v.roll, {1.0f, 1.0f, 1.0f});
            if (v.wrecked) {
                body.albedoTint = {0.12f, 0.11f, 0.11f, 0.92f};
                body.pbrParams = {
                    0.92f, 0.15f, 0.0f,
                    (glbInfo.loaded && glbInfo.albedoTextureLayer >= 0)
                        ? static_cast<float>(16 + glbInfo.albedoTextureLayer)
                        : static_cast<float>(MaterialType::WoodMetal)
                };
            } else if (glbInfo.loaded && glbInfo.albedoTextureLayer >= 0) {
                // Imported textured .glb vehicle: preserve full embedded PBR textures,
                // and apply per-vehicle fleet paint tinting only on tintable neutral-white paint templates (not full-color AI-painted integrated models!).
                const bool useFleetTint = (!v.isPolice && !v.isAmbulance &&
                                           !glbInfo.hasIntegratedWheels &&
                                           v.bodyMesh != MeshID::SemiBoxTruckBody &&
                                           v.bodyMesh != MeshID::PatrolBoatHull);
                body.albedoTint = useFleetTint
                    ? Vec4{v.bodyColor.x, v.bodyColor.y, v.bodyColor.z, 1.0f}
                    : Vec4{1.0f, 1.0f, 1.0f, 0.0f};
                body.pbrParams = {
                    v.isBoat ? 0.24f : 0.16f,
                    v.isBoat ? 0.20f : 0.45f,
                    (v.playerControlled && g_aux.playerBraking) ? 0.35f : 0.0f,
                    static_cast<float>(16 + glbInfo.albedoTextureLayer)
                };
            } else if (v.isDragon) {
                body.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
                body.pbrParams = {0.42f, 0.22f, (v.fireBreathTimer > 0.0f) ? 0.55f : 0.14f, static_cast<float>(MaterialType::FabricSkin)};
            } else {
                const bool matteFinish = (v.bodyMesh == MeshID::SemiBoxTruckBody || v.isTank || v.isJet || v.isHeli);
                body.albedoTint = {v.bodyColor.x, v.bodyColor.y, v.bodyColor.z, -1.0f};
                body.pbrParams = {
                    (v.isTank || v.isHeli) ? 0.50f : (v.isJet ? 0.30f : (v.isAmbulance ? 0.20f : (v.isBoat ? 0.22f : (matteFinish ? 0.34f : 0.16f)))),
                    (v.isTank || v.isHeli) ? 0.54f : (v.isJet ? 0.62f : (v.isAmbulance ? 0.18f : (v.isBoat ? 0.25f : (matteFinish ? 0.35f : 0.72f)))),
                    (v.playerControlled && g_aux.playerBraking) ? 0.35f : 0.0f,
                    (v.isTank || v.isJet || v.isHeli) ? static_cast<float>(MaterialType::WoodMetal) : static_cast<float>(MaterialType::CarPaint)
                };
            }
            if (v.isDragon) {
                // Mode 7 = Winged Fire Dragon (Land/Sea/Air flaps), Mode 8 = East Asian Serpentine Sea Lung (undulating sky/sea serpent!)
                const float skinMode = v.isWaterDragon ? 8.0f : 7.0f;
                body.animParams     = {v.wingFlapPhase, v.dragonAnimAmp, v.dragonModeBlend, skinMode};
                body.prevAnimParams = {v.prevWingFlapPhase, v.prevDragonAnimAmp, v.prevDragonModeBlend, skinMode};
            } else {
                body.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                body.prevAnimParams = body.animParams;
            }
            body.castShadow = (distToCam < 260.0f);
            m_dynamicInstances.push_back(body);

            // Render independent mouse-aimed Tank Turret + 120mm Cannon atop TankHull!
            if (v.isTank) {
                Vec3 turFwd = forwardFromYaw(v.turretYaw);
                Vec3 turPos = v.pos + Vec3{0.0f, 1.65f, 0.0f} - turFwd * v.recoilOffset;
                Vec3 prevTurPos = v.prevPos + Vec3{0.0f, 1.65f, 0.0f} - forwardFromYaw(v.prevTurretYaw) * v.recoilOffset;
                RenderInstance tur{};
                tur.mesh = MeshID::TankTurret;
                tur.model = Mat4::trs(turPos, v.turretYaw, v.turretPitch, 0.0f, {1.0f, 1.0f, 1.0f});
                tur.prevModel = Mat4::trs(prevTurPos, v.prevTurretYaw, v.turretPitch, 0.0f, {1.0f, 1.0f, 1.0f});
                tur.albedoTint = v.wrecked ? Vec4{0.12f, 0.11f, 0.11f, 0.92f} : Vec4{v.bodyColor.x, v.bodyColor.y, v.bodyColor.z, -1.0f};
                tur.pbrParams = {v.wrecked ? 0.92f : 0.54f, v.wrecked ? 0.15f : 0.58f, 0.0f, static_cast<float>(MaterialType::WoodMetal)};
                tur.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                tur.prevAnimParams = tur.animParams;
                tur.castShadow = (distToCam < 240.0f);
                m_dynamicInstances.push_back(tur);
            }

            // Render Synchronized Backlit Translucent Dragon Wing Membranes (or procedural wings fallback)!
            if (v.isDragon) {
                const MeshID memMesh = v.isWaterDragon ? MeshID::WaterDragonWingMembrane : MeshID::DragonWingMembrane;
                const GlbVehicleOverrideInfo& memGlb = GlbLoader::getVehicleOverride(memMesh);
                if (glbInfo.loaded && memGlb.loaded && memGlb.albedoTextureLayer >= 0) {
                    RenderInstance mem{};
                    mem.mesh = memMesh;
                    mem.model = body.model;
                    mem.prevModel = body.prevModel;
                    // Tint subtly encodes Fire Dragon (warm amber) vs Water Dragon (aquamarine-cyan) for dragon_wing.frag SSS!
                    mem.albedoTint = v.isWaterDragon
                        ? Vec4{0.86f, 0.98f, 1.08f, 0.0f}
                        : Vec4{1.06f, 0.92f, 0.80f, 0.0f};
                    mem.pbrParams = {
                        v.isWaterDragon ? 0.38f : 0.48f,
                        0.04f,
                        (v.fireBreathTimer > 0.0f) ? 0.45f : 0.0f,
                        static_cast<float>(16 + memGlb.albedoTextureLayer)
                    };
                    mem.animParams = body.animParams;
                    mem.prevAnimParams = body.prevAnimParams;
                    mem.castShadow = (distToCam < 280.0f);
                    m_dynamicInstances.push_back(mem);
                } else {
                    const Mat4 dRot     = Mat4::rotateY(v.yaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                    const Mat4 prevDRot = Mat4::rotateY(v.prevYaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                    const bool flying   = (v.dragonMoveMode == 2);
                    const float amp     = flying ? 0.62f : 0.14f;
                    const float baseAng = flying ? 0.08f : 0.34f;
                    const float flapAng     = baseAng + std::sin(v.wingFlapPhase)     * amp;
                    const float prevFlapAng = baseAng + std::sin(v.prevWingFlapPhase) * amp;
                    for (int side = 0; side < 2; ++side) {
                        const float sx = (side == 0) ? -1.0f : 1.0f;
                        const Vec3 sock{sx * 0.92f, 2.28f, 0.95f};
                        const Mat4 wingLocal     = Mat4::rotateZ(sx * flapAng);
                        const Mat4 prevWingLocal = Mat4::rotateZ(sx * prevFlapAng);
                        RenderInstance wi{};
                        wi.mesh = (side == 0) ? MeshID::DragonWingL : MeshID::DragonWingR;
                        wi.model     = Mat4::translate(v.pos + dRot.transformPoint(sock))         * dRot     * wingLocal;
                        wi.prevModel = Mat4::translate(v.prevPos + prevDRot.transformPoint(sock)) * prevDRot * prevWingLocal;
                        wi.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
                        wi.pbrParams = {0.48f, 0.16f, (v.fireBreathTimer > 0.0f) ? 0.45f : 0.12f, static_cast<float>(MaterialType::FabricSkin)};
                        wi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                        wi.prevAnimParams = wi.animParams;
                        wi.castShadow = (distToCam < 280.0f);
                        m_dynamicInstances.push_back(wi);
                    }
                }
            }

            // Render spinning 4-blade Main Rotor Assembly atop HelicopterBody!
            if (v.isHeli) {
                const Mat4 hRot     = Mat4::rotateY(v.yaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                const Mat4 prevHRot = Mat4::rotateY(v.prevYaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                Vec3 mastOff{0.0f, 3.05f, 0.25f};
                Vec3 rPos     = v.pos     + hRot.transformPoint(mastOff);
                Vec3 prevRPos = v.prevPos + prevHRot.transformPoint(mastOff);
                RenderInstance rot{};
                rot.mesh = MeshID::HelicopterRotor;
                rot.model     = Mat4::translate(rPos)     * hRot     * Mat4::rotateY(v.rotorSpin);
                rot.prevModel = Mat4::translate(prevRPos) * prevHRot * Mat4::rotateY(v.rotorSpin - 0.15f);
                rot.albedoTint = {0.22f, 0.24f, 0.26f, -1.0f};
                rot.pbrParams = {0.36f, 0.72f, 0.0f, static_cast<float>(MaterialType::WoodMetal)};
                rot.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                rot.prevAnimParams = rot.animParams;
                rot.castShadow = (distToCam < 220.0f);
                m_dynamicInstances.push_back(rot);
            }

            // Render 4 (cars/SUV/pickup/police) or 6 (SemiBoxTruck) spinning wheels
            // Skip separate procedural wheels if a loaded .glb already has integrated wheels!
            const bool skipProceduralWheels = glbInfo.loaded && glbInfo.hasIntegratedWheels;
            if (!v.isBoat && !skipProceduralWheels && distToCam < 240.0f) {
                const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
                const GlbVehicleOverrideInfo& wheelGlb = GlbLoader::getVehicleOverride(prof.wheelMesh);
                const bool useGlbWheelPbr = wheelGlb.loaded && wheelGlb.albedoTextureLayer >= 0;
                const Mat4 carRot = Mat4::rotateY(v.yaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                const Mat4 prevCarRot = Mat4::rotateY(v.prevYaw) * Mat4::rotateX(v.pitch) * Mat4::rotateZ(v.roll);
                const Mat4 wScaleMat = Mat4::scale({prof.wheelScale, prof.wheelScale, prof.wheelScale});

                for (int w = 0; w < prof.wheelCount; ++w) {
                    const bool isFront = (w < 2);
                    const float steerYaw = isFront ? -v.steerAngle : 0.0f;
                    Vec3 wWorld = v.pos + carRot.transformPoint(prof.wheelOffsets[w]);
                    Vec3 wPrev = v.prevPos + prevCarRot.transformPoint(prof.wheelOffsets[w]);

                    RenderInstance wi{};
                    wi.mesh = prof.wheelMesh;
                    wi.model = Mat4::translate(wWorld) * Mat4::rotateY(v.yaw + steerYaw) * Mat4::rotateX(v.wheelSpin) * wScaleMat;
                    wi.prevModel = Mat4::translate(wPrev) * Mat4::rotateY(v.prevYaw + steerYaw) * Mat4::rotateX(v.wheelSpin) * wScaleMat;
                    if (useGlbWheelPbr) {
                        wi.albedoTint = {1.0f, 1.0f, 1.0f, 0.0f};
                        wi.pbrParams = {0.42f, 0.45f, 0.0f, static_cast<float>(16 + wheelGlb.albedoTextureLayer)};
                    } else {
                        wi.albedoTint = {0.14f, 0.14f, 0.15f, -1.0f};
                        wi.pbrParams = {0.82f, 0.18f, 0.0f, static_cast<float>(MaterialType::Asphalt)};
                    }
                    wi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                    wi.prevAnimParams = wi.animParams;
                    wi.castShadow = (distToCam < 110.0f);
                    m_dynamicInstances.push_back(wi);
                }
            }

            // Glowing brake light particles when player brakes
            if (v.playerControlled && !v.isBoat && g_aux.playerBraking) {
                const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 right = rightFromYaw(v.yaw);
                for (float side : {-prof.headlightHalfX, prof.headlightHalfX}) {
                    ParticleVertex pv{};
                    pv.pos = v.pos + fwd * prof.taillightZ + right * side + Vec3{0.0f, prof.taillightY, 0.0f};
                    pv.size = 0.42f;
                    pv.color = {7.5f, 0.35f, 0.15f, 0.95f};
                    pv.type = 2.0f;
                    m_particleVertices.push_back(pv);
                }
            }

            // Police flashing roofbar siren glow particles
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

            // EMS Ambulance flashing red & white roofbar strobe glow particles
            if (v.isAmbulance && v.sirenOn && !v.wrecked && distToCam < 280.0f) {
                const bool redPhase = (std::sin(v.sirenPhase) >= 0.0f);
                Vec3 fwd = forwardFromYaw(v.yaw);
                Vec3 right = rightFromYaw(v.yaw);
                for (float side : {-0.55f, 0.55f}) {
                    const bool isRed = (side > 0.0f) ? redPhase : !redPhase;
                    ParticleVertex pv{};
                    pv.pos = v.pos + fwd * 1.15f + Vec3{0.0f, 2.72f, 0.0f} + right * side;
                    pv.size = 0.85f;
                    pv.color = isRed ? Vec4{10.5f, 0.25f, 0.18f, 1.0f} : Vec4{9.5f, 9.8f, 10.5f, 1.0f};
                    pv.type = 2.0f;
                    m_particleVertices.push_back(pv);
                }
            }
        }

        if (!v.wrecked && !v.playerControlled) {
            float maxBlipD = (v.isTank || v.isJet || v.isHeli || v.isAmbulance || v.isDragon) ? 1400.0f : 260.0f;
            if (distanceXZ(v.pos, m_playerPos) < maxBlipD) {
                uint32_t kind = 0;
                if (v.isDragon)        kind = 29u;
                else if (v.isAmbulance) kind = 20u;
                else if (v.isHeli)     kind = v.isPolice ? 16u : 10u;
                else if (v.isJet)      kind = 9u;
                else if (v.isTank)     kind = 8u;
                else if (v.isBoat)     kind = v.isPolice ? 3u : 2u;
                else                   kind = v.isPolice ? 1u : 0u;
                m_hud.blips.push_back({v.pos.x, v.pos.z, kind});
            }
        }
    }

    // ---- 3b. Active Flying Rockets, 120mm Tank Shells, Jet AGM Missiles, Helicopter Bombs & Dragon Fireballs ----
    for (const auto& proj : m_projectiles) {
        if (proj.kind < 1) continue;
        const bool isBomb      = (proj.kind == 4);
        const bool isFireball  = (proj.kind == 5);
        const bool isLightning = (proj.kind == 6);
        float mScale = isLightning ? 1.25f : (isFireball ? 1.45f : (isBomb ? 1.25f : ((proj.kind == 2) ? 0.65f : ((proj.kind == 3) ? 1.15f : 0.85f))));
        RenderInstance mi{};
        mi.mesh = (isFireball || isLightning) ? MeshID::Fireball : (isBomb ? MeshID::Bomb : MeshID::Missile);
        mi.model = Mat4::trs(proj.pos, proj.yaw, proj.pitch, 0.0f, {mScale, mScale, mScale});
        mi.prevModel = Mat4::trs(proj.prevPos, proj.yaw, proj.pitch, 0.0f, {mScale, mScale, mScale});
        mi.albedoTint = isLightning
            ? Vec4{0.34f, 0.94f, 1.00f, -1.0f}
            : (isFireball ? Vec4{1.00f, 0.62f, 0.14f, -1.0f} : (isBomb ? Vec4{0.92f, 0.94f, 0.88f, -1.0f} : Vec4{0.96f, 0.96f, 0.98f, -1.0f}));
        mi.pbrParams = (isFireball || isLightning)
            ? Vec4{0.10f, 0.0f, isLightning ? 8.5f : 6.2f, static_cast<float>(MaterialType::EmissiveNeon)}
            : (isBomb
                ? Vec4{0.42f, 0.58f, 0.0f, static_cast<float>(MaterialType::WoodMetal)}
                : Vec4{0.26f, 0.55f, 0.85f, static_cast<float>(MaterialType::WoodMetal)});
        mi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        mi.prevAnimParams = mi.animParams;
        mi.castShadow = isBomb;
        m_dynamicInstances.push_back(mi);
    }

    // ---- 3b2. Blazing 3D Cyan-Plasma Laser Beams & Dynamic Glow Lights ----
    for (const auto& lb : m_laserBeams) {
        const Vec3 delta = lb.end - lb.start;
        const float len = delta.length();
        if (len < 0.15f) continue;
        const float fade = clampf(lb.timer / std::max(lb.maxTimer, 0.01f), 0.0f, 1.0f);
        const Vec3 dirB = delta / len;
        // Build exact orthonormal basis with +Y pointing along laser beam (CoasterPillar is a 1m vertical cylinder along +Y!)
        Vec3 ref = (std::abs(dirB.y) < 0.95f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        Vec3 rVec = normalize(cross(ref, dirB));
        Vec3 fVec = normalize(cross(dirB, rVec));
        const float rad = (lb.radius > 0.10f)
            ? (lb.radius * (0.65f + 0.35f * fade))
            : (0.045f + 0.055f * fade);

        Mat4 bm = Mat4::identity();
        bm.m[0]  = rVec.x * rad; bm.m[1]  = rVec.y * rad; bm.m[2]  = rVec.z * rad;
        bm.m[4]  = dirB.x * len; bm.m[5]  = dirB.y * len; bm.m[6]  = dirB.z * len;
        bm.m[8]  = fVec.x * rad; bm.m[9]  = fVec.y * rad; bm.m[10] = fVec.z * rad;
        bm.m[12] = lb.start.x;   bm.m[13] = lb.start.y;   bm.m[14] = lb.start.z;

        RenderInstance bi{};
        bi.mesh = MeshID::CoasterPillar;
        bi.model = bm;
        bi.prevModel = bm;
        bi.albedoTint = {0.22f, 0.96f, 1.00f, -1.0f};
        bi.pbrParams = {0.08f, 0.0f, 14.0f * fade, static_cast<float>(MaterialType::EmissiveNeon)};
        bi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        bi.prevAnimParams = bi.animParams;
        bi.castShadow = false;
        m_dynamicInstances.push_back(bi);
    }

    // ---- 3b3. Pirate Sea Cave Ancient Kaiju Egg & Colossal 48m Ocean Kaiju Titan! ----
    if (m_kaiju.eggActive) {
        const float ePulse = 0.55f + 0.45f * std::sin(m_kaiju.eggPulsePhase);
        RenderInstance ei{};
        ei.mesh = MeshID::KaijuEgg;
        ei.model = Mat4::trs(m_kaiju.eggPos, m_kaiju.eggYaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
        ei.prevModel = ei.model;
        ei.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
        const int32_t eggLayer = GlbLoader::getVehicleOverride(MeshID::KaijuEgg).albedoTextureLayer;
        ei.pbrParams = {0.26f, 0.16f, 0.55f + 0.45f * ePulse,
                        (eggLayer >= 0) ? (16.0f + static_cast<float>(eggLayer)) : static_cast<float>(MaterialType::EmissiveNeon)};
        ei.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        ei.prevAnimParams = ei.animParams;
        ei.castShadow = true;
        m_dynamicInstances.push_back(ei);

        // Pulsing cyan-gold Pirate Egg minimap beacon!
        m_hud.blips.push_back({m_kaiju.eggPos.x, m_kaiju.eggPos.z, 31u});
    }

    if (m_kaiju.active && !m_kaiju.defeated) {
        RenderInstance ki{};
        ki.mesh = MeshID::KaijuTitan;
        ki.model     = Mat4::trs(m_kaiju.pos,     m_kaiju.yaw,     m_kaiju.pitch,     m_kaiju.roll,     {1.0f, 1.0f, 1.0f});
        ki.prevModel = Mat4::trs(m_kaiju.prevPos, m_kaiju.prevYaw, m_kaiju.prevPitch, m_kaiju.prevRoll, {1.0f, 1.0f, 1.0f});
        const float flash = m_kaiju.damageFlash * 0.45f;
        ki.albedoTint = {1.0f + flash, 1.0f + flash * 0.4f, 1.0f + flash * 0.6f, -1.0f};
        const int32_t kLayer = GlbLoader::getVehicleOverride(MeshID::KaijuTitan).albedoTextureLayer;
        const float dorsalEmi = 0.25f + 0.55f * clampf(m_kaiju.roarAmp, 0.0f, 1.4f) + 0.90f * m_kaiju.beamActive + 4.20f * m_kaiju.damageFlash;
        ki.pbrParams = {0.42f, 0.14f, dorsalEmi,
                        (kLayer >= 0) ? (16.0f + static_cast<float>(kLayer)) : static_cast<float>(MaterialType::FabricSkin)};
        ki.animParams     = {m_kaiju.walkPhase,     m_kaiju.strideAmp,     m_kaiju.roarAmp,     9.0f};
        ki.prevAnimParams = {m_kaiju.prevWalkPhase, m_kaiju.prevStrideAmp, m_kaiju.prevRoarAmp, 9.0f};
        ki.castShadow = true;
        m_dynamicInstances.push_back(ki);

        // Colossal pulsing Crimson/Cyan Kaiju Boss minimap icon!
        m_hud.blips.push_back({m_kaiju.pos.x, m_kaiju.pos.z, 32u});
    }

    // ---- 3b4. Fairgrounds Cave Interactive Pirate Treasure Chest, Spectral Ghost Ship & Ghost Pirates! ----
    if (m_ghostRaid.chestActive) {
        const float cPulse = 0.60f + 0.40f * std::sin(m_ghostRaid.chestPulsePhase);
        const Mat4 baseM = Mat4::trs(m_ghostRaid.chestPos, m_ghostRaid.chestYaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
        RenderInstance cb{};
        cb.mesh = MeshID::PirateChestBase;
        cb.model = baseM;
        cb.prevModel = baseM;
        cb.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
        cb.pbrParams = {0.42f, 0.55f, m_ghostRaid.chestOpened ? (0.45f + 0.40f * cPulse) : (0.18f * cPulse), static_cast<float>(MaterialType::WoodMetal)};
        cb.animParams = {0.0f, 1.0f, 0.0f, 0.0f}; // indoorBone tag keeps cave chest dry!
        cb.prevAnimParams = cb.animParams;
        cb.castShadow = true;
        m_dynamicInstances.push_back(cb);

        // Hinged curved chest lid rotating smoothly open around rear hinge (0, 0.78, -0.53)!
        const float openAng     = m_ghostRaid.chestOpenProgress     * (1.82f); // ~104 deg wide open!
        const float prevOpenAng = m_ghostRaid.prevChestOpenProgress * (1.82f);
        const Mat4 hingeM       = Mat4::translate({0.0f, 0.78f, -0.53f});
        RenderInstance cl{};
        cl.mesh = MeshID::PirateChestLid;
        cl.model     = baseM * hingeM * Mat4::rotateX(-openAng);
        cl.prevModel = baseM * hingeM * Mat4::rotateX(-prevOpenAng);
        cl.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
        cl.pbrParams = {0.44f, 0.52f, 0.10f * cPulse, static_cast<float>(MaterialType::WoodMetal)};
        cl.animParams = {0.0f, 1.0f, 0.0f, 0.0f};
        cl.prevAnimParams = cl.animParams;
        cl.castShadow = true;
        m_dynamicInstances.push_back(cl);

        // Minimap beacon for the Fairgrounds Cave Pirate Treasure Chest while unopened!
        if (!m_ghostRaid.chestOpened) {
            m_hud.blips.push_back({m_ghostRaid.chestPos.x, m_ghostRaid.chestPos.z, 33u});
        }
    }

    if (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk) {
        const float shipPulse = 0.78f + 0.22f * std::sin(m_simTime * 3.2f);
        const float dmgFlash  = m_ghostRaid.shipDamageFlash;
        const Mat4 shipM     = Mat4::trs(m_ghostRaid.shipPos,     m_ghostRaid.shipYaw,     m_ghostRaid.shipPitch,     m_ghostRaid.shipRoll,     {1.0f, 1.0f, 1.0f});
        const Mat4 prevShipM = Mat4::trs(m_ghostRaid.prevShipPos, m_ghostRaid.prevShipYaw, m_ghostRaid.prevShipPitch, m_ghostRaid.prevShipRoll, {1.0f, 1.0f, 1.0f});

        RenderInstance hull{};
        hull.mesh = MeshID::GhostShipHull;
        hull.model = shipM;
        hull.prevModel = prevShipM;
        hull.albedoTint = {0.82f + 0.55f * dmgFlash, 1.00f + 0.35f * dmgFlash, 0.92f + 0.45f * dmgFlash, -1.0f};
        hull.pbrParams = {0.62f, 0.18f, 0.42f * shipPulse + 3.2f * dmgFlash, static_cast<float>(MaterialType::WoodMetal)};
        hull.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        hull.prevAnimParams = hull.animParams;
        hull.castShadow = true;
        m_dynamicInstances.push_back(hull);

        RenderInstance sails{};
        sails.mesh = MeshID::GhostShipSails;
        sails.model = shipM;
        sails.prevModel = prevShipM;
        sails.albedoTint = {0.36f + 0.60f * dmgFlash, 1.00f, 0.78f + 0.22f * dmgFlash, -1.0f};
        sails.pbrParams = {0.22f, 0.0f, 3.2f * shipPulse + 4.0f * dmgFlash, static_cast<float>(MaterialType::EmissiveNeon)};
        sails.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        sails.prevAnimParams = sails.animParams;
        sails.castShadow = false;
        m_dynamicInstances.push_back(sails);

        // Pulsing Spectral Ghost Ship minimap beacon!
        m_hud.blips.push_back({m_ghostRaid.shipPos.x, m_ghostRaid.shipPos.z, 34u});
    }

    // Spectral Ghost Pirates raiding the Port & City Streets!
    for (const auto& gp : m_ghostRaid.pirates) {
        if (!gp.spawned || (!gp.alive && !gp.dissolving)) continue;
        // Always push Ghost Pirate radar blips so every remaining pirate is easy to locate on the minimap!
        if (gp.alive) {
            m_hud.blips.push_back({gp.pos.x, gp.pos.z, 35u});
        }
        const float distSq = distanceSqXZ(gp.pos, m_camera.position);
        if (distSq > 260.0f * 260.0f) continue;

        const float fade = gp.alive ? 1.0f : clampf(1.0f - gp.dissolveProgress, 0.0f, 1.0f);
        if (fade <= 0.02f) continue;
        const float pulse = 0.80f + 0.20f * std::sin(m_simTime * 4.2f + static_cast<float>(gp.id) * 0.7f);
        const float scale = gp.heightScale * (gp.alive ? 1.0f : (0.55f + 0.45f * fade));
        const Vec3 gSkin  = gp.isCaptain ? Vec3{0.34f, 1.00f, 0.78f} : Vec3{0.26f, 0.96f, 0.72f};
        const Vec3 gCoat  = gp.isCaptain ? Vec3{0.18f, 0.82f, 0.62f} : Vec3{0.14f, 0.68f, 0.56f};
        const Vec3 gPants = Vec3{0.10f, 0.46f, 0.42f};
        const float armPitch = 0.45f + 0.85f * gp.swingPhase;
        const float prevArmPitch = 0.45f + 0.85f * gp.prevSwingPhase;

        appendCharacterInstances(
            gp.pos, gp.prevPos, gp.yaw, gp.prevYaw,
            gp.walkPhase, gp.prevWalkPhase, gp.strideAmp, gp.prevStrideAmp,
            armPitch, prevArmPitch, scale,
            gSkin, gCoat, gPants, gSkin,
            255u, 1u, false,
            false, 0.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
            false,
            (gp.isCaptain ? 2.85f : 2.15f) * pulse * fade
        );

        // Sculpted Pirate Tricorn Hat perched cleanly on the Ghost Pirate's head!
        const float bobY     = std::abs(std::sin(gp.walkPhase))     * 0.035f * clampf(gp.strideAmp, 0.0f, 1.2f);
        const float prevBobY = std::abs(std::sin(gp.prevWalkPhase)) * 0.035f * clampf(gp.prevStrideAmp, 0.0f, 1.2f);
        const Vec3 hatPos     = gp.pos     + Vec3{0.0f, (1.56f + bobY)     * scale, 0.0f};
        const Vec3 prevHatPos = gp.prevPos + Vec3{0.0f, (1.56f + prevBobY) * scale, 0.0f};
        RenderInstance hat{};
        hat.mesh = MeshID::PirateTricorn;
        hat.model     = Mat4::trs(hatPos,     gp.yaw,     0.0f, 0.0f, {scale, scale, scale});
        hat.prevModel = Mat4::trs(prevHatPos, gp.prevYaw, 0.0f, 0.0f, {scale, scale, scale});
        hat.albedoTint = {0.42f, 1.00f, 0.82f, -1.0f};
        hat.pbrParams = {0.46f, 0.25f, 1.35f * pulse * fade, static_cast<float>(MaterialType::WoodMetal)};
        hat.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        hat.prevAnimParams = hat.animParams;
        hat.castShadow = false;
        m_dynamicInstances.push_back(hat);

        // Glowing Spectral Pirate Cutlass Saber held & slashed in right hand!
        const Vec3 pFwd   = forwardFromYaw(gp.yaw);
        const Vec3 pRight = rightFromYaw(gp.yaw);
        const Vec3 prevPFwd   = forwardFromYaw(gp.prevYaw);
        const Vec3 prevPRight = rightFromYaw(gp.prevYaw);
        const Vec3 cutPos     = gp.pos     + Vec3{0.0f, (1.18f + bobY)     * scale, 0.0f} + pRight     * (0.29f * scale) + pFwd     * (0.30f * scale);
        const Vec3 prevCutPos = gp.prevPos + Vec3{0.0f, (1.18f + prevBobY) * scale, 0.0f} + prevPRight * (0.29f * scale) + prevPFwd * (0.30f * scale);
        const float slashPitch     = -0.25f + gp.swingPhase     * 1.35f;
        const float prevSlashPitch = -0.25f + gp.prevSwingPhase * 1.35f;
        RenderInstance cut{};
        cut.mesh = MeshID::PirateCutlass;
        cut.model     = Mat4::trs(cutPos,     gp.yaw,     slashPitch,     0.15f, {scale, scale, scale});
        cut.prevModel = Mat4::trs(prevCutPos, gp.prevYaw, prevSlashPitch, 0.15f, {scale, scale, scale});
        cut.albedoTint = {0.45f, 1.00f, 0.84f, -1.0f};
        cut.pbrParams = {0.16f, 0.40f, 3.6f * pulse * fade, static_cast<float>(MaterialType::EmissiveNeon)};
        cut.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        cut.prevAnimParams = cut.animParams;
        cut.castShadow = false;
        m_dynamicInstances.push_back(cut);
    }

    // ---- 3b5. Four Majestic Wild Sky Dragons Circling High Over the City! ----
    for (const auto& wd : m_wildDragons) {
        if (!wd.alive && wd.fallTimer >= 5.5f) continue;
        const MeshID bodyMesh = wd.isWaterDragon ? MeshID::WaterDragonBody : MeshID::DragonBody;
        const MeshID memMesh  = wd.isWaterDragon ? MeshID::WaterDragonWingMembrane : MeshID::DragonWingMembrane;
        const GlbVehicleOverrideInfo& glbBody = GlbLoader::getVehicleOverride(bodyMesh);
        const GlbVehicleOverrideInfo& glbMem  = GlbLoader::getVehicleOverride(memMesh);
        const Vec3 sc{wd.scale, wd.scale, wd.scale};
        const Mat4 dModel     = Mat4::trs(wd.pos,     wd.yaw,     wd.pitch,     wd.roll,     sc);
        const Mat4 prevDModel = Mat4::trs(wd.prevPos, wd.prevYaw, wd.prevPitch, wd.prevRoll, sc);
        const float skinMode = wd.isWaterDragon ? 8.0f : 7.0f;
        const float emiGlow  = ((wd.breathTimer > 0.0f) ? 0.65f : 0.14f) + wd.damageFlash * 3.2f;

        RenderInstance body{};
        body.mesh = bodyMesh;
        body.model = dModel;
        body.prevModel = prevDModel;
        body.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
        body.pbrParams = {0.42f, 0.22f, emiGlow, static_cast<float>(MaterialType::FabricSkin)};
        body.animParams     = {wd.wingFlapPhase, wd.animAmp, 1.0f, skinMode};
        body.prevAnimParams = {wd.prevWingFlapPhase, wd.prevAnimAmp, 1.0f, skinMode};
        body.castShadow = (distanceXZ(wd.pos, m_camera.position) < 280.0f);
        m_dynamicInstances.push_back(body);

        if (glbBody.loaded && glbMem.loaded && glbMem.albedoTextureLayer >= 0) {
            RenderInstance mem{};
            mem.mesh = memMesh;
            mem.model = dModel;
            mem.prevModel = prevDModel;
            mem.albedoTint = wd.isWaterDragon ? Vec4{0.86f, 0.98f, 1.08f, 0.0f} : Vec4{1.06f, 0.92f, 0.80f, 0.0f};
            mem.pbrParams = {wd.isWaterDragon ? 0.38f : 0.48f, 0.04f, emiGlow * 0.7f, static_cast<float>(16 + glbMem.albedoTextureLayer)};
            mem.animParams = body.animParams;
            mem.prevAnimParams = body.prevAnimParams;
            mem.castShadow = body.castShadow;
            m_dynamicInstances.push_back(mem);
        }

        if (wd.alive) {
            // 36 = Peaceful Wild Sky Dragon, 37 = Enraged Attacking Wild Dragon!
            m_hud.blips.push_back({wd.pos.x, wd.pos.z, wd.provoked ? 37u : 36u});
        }
    }

    // ---- 3b6. Offshore Northern Volcanic Island Giant Eruption Fireballs & Minimap Landmark ----
    if (m_city && m_city->volcano().valid) {
        const auto& vol = m_city->volcano();
        m_hud.blips.push_back({vol.center.x, vol.center.z, 38u});
        for (const auto& fb : m_volcano.fireballs) {
            RenderInstance fi{};
            fi.mesh = MeshID::Fireball;
            fi.model     = Mat4::trs(fb.pos,     fb.spinPhase,     fb.spinPhase * 0.7f,     0.0f, {fb.scale, fb.scale, fb.scale});
            fi.prevModel = Mat4::trs(fb.prevPos, fb.prevSpinPhase, fb.prevSpinPhase * 0.7f, 0.0f, {fb.scale, fb.scale, fb.scale});
            fi.albedoTint = {1.00f, 0.44f, 0.06f, -1.0f};
            fi.pbrParams = {0.22f, 0.0f, 11.5f, static_cast<float>(MaterialType::EmissiveNeon)};
            fi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
            fi.prevAnimParams = fi.animParams;
            fi.castShadow = false;
            m_dynamicInstances.push_back(fi);
        }
    }

    // ---- 3b7. Back-of-Volcano Magic Gem, Colossal 34m Giant Lava Monster & Mini Lava Monsters! ----
    if (m_lavaBoss.gemActive) {
        const float hoverY = 0.22f * std::sin(m_lavaBoss.gemSpinPhase * 1.4f);
        const float prevHoverY = 0.22f * std::sin(m_lavaBoss.prevGemSpinPhase * 1.4f);
        const float gPulse = 0.78f + 0.22f * std::sin(m_lavaBoss.gemSpinPhase * 2.2f);
        RenderInstance gi{};
        gi.mesh = MeshID::VolcanoMagicGem;
        gi.model     = Mat4::trs(m_lavaBoss.gemPos + Vec3{0.0f, hoverY, 0.0f},     m_lavaBoss.gemSpinPhase,     0.0f, 0.0f, {1.15f, 1.15f, 1.15f});
        gi.prevModel = Mat4::trs(m_lavaBoss.gemPos + Vec3{0.0f, prevHoverY, 0.0f}, m_lavaBoss.prevGemSpinPhase, 0.0f, 0.0f, {1.15f, 1.15f, 1.15f});
        gi.albedoTint = {1.00f, 0.36f, 0.74f, -1.0f};
        gi.pbrParams = {0.14f, 0.20f, 6.2f * gPulse, static_cast<float>(MaterialType::EmissiveNeon)};
        gi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        gi.prevAnimParams = gi.animParams;
        gi.castShadow = false;
        m_dynamicInstances.push_back(gi);

        m_hud.blips.push_back({m_lavaBoss.gemPos.x, m_lavaBoss.gemPos.z, 39u});
    }

    auto emitLavaMonsterPair = [&](const Vec3& pos, const Vec3& prevPos, float yaw, float prevYaw,
                                   float pitch, float prevPitch, float roll, float prevRoll,
                                   float walkPhase, float prevWalkPhase, float strideAmp, float prevStrideAmp,
                                   float sc, float dmgFlash, bool castShad) {
        const Mat4 m     = Mat4::trs(pos,     yaw,     pitch,     roll,     {sc, sc, sc});
        const Mat4 prevM = Mat4::trs(prevPos, prevYaw, prevPitch, prevRoll, {sc, sc, sc});
        const Vec4 anim     = {walkPhase,     strideAmp,     0.0f, 1.0f};
        const Vec4 prevAnim = {prevWalkPhase, prevStrideAmp, 0.0f, 1.0f};
        const float corePulse = 0.85f + 0.15f * std::sin(m_simTime * 5.2f + walkPhase);

        RenderInstance rock{};
        rock.mesh = MeshID::LavaMonsterRock;
        rock.model = m;
        rock.prevModel = prevM;
        rock.albedoTint = {0.92f + 0.6f * dmgFlash, 0.88f + 0.35f * dmgFlash, 0.90f, -1.0f};
        rock.pbrParams = {0.82f, 0.12f, dmgFlash * 3.5f, static_cast<float>(MaterialType::WoodMetal)};
        rock.animParams = anim;
        rock.prevAnimParams = prevAnim;
        rock.castShadow = castShad;
        m_dynamicInstances.push_back(rock);

        RenderInstance core{};
        core.mesh = MeshID::LavaMonsterCore;
        core.model = m;
        core.prevModel = prevM;
        core.albedoTint = {1.00f, 0.56f + 0.40f * dmgFlash, 0.10f + 0.50f * dmgFlash, -1.0f};
        core.pbrParams = {0.18f, 0.0f, (7.5f * corePulse) + 4.5f * dmgFlash, static_cast<float>(MaterialType::EmissiveNeon)};
        core.animParams = anim;
        core.prevAnimParams = prevAnim;
        core.castShadow = false;
        m_dynamicInstances.push_back(core);
    };

    if (m_lavaBoss.active && !m_lavaBoss.defeated) {
        emitLavaMonsterPair(
            m_lavaBoss.pos, m_lavaBoss.prevPos, m_lavaBoss.yaw, m_lavaBoss.prevYaw,
            m_lavaBoss.pitch, m_lavaBoss.prevPitch, m_lavaBoss.roll, m_lavaBoss.prevRoll,
            m_lavaBoss.walkPhase, m_lavaBoss.prevWalkPhase, m_lavaBoss.strideAmp, m_lavaBoss.prevStrideAmp,
            37.0f, m_lavaBoss.damageFlash, true
        );
        m_hud.blips.push_back({m_lavaBoss.pos.x, m_lavaBoss.pos.z, 40u});
    }

    for (const auto& ml : m_lavaBoss.minis) {
        if (!ml.alive) continue;
        if (distanceSqXZ(ml.pos, m_camera.position) > 280.0f * 280.0f) continue;
        emitLavaMonsterPair(
            ml.pos, ml.prevPos, ml.yaw, ml.prevYaw,
            0.0f, 0.0f, 0.0f, 0.0f,
            ml.walkPhase, ml.prevWalkPhase, ml.strideAmp, ml.prevStrideAmp,
            ml.scale, ml.damageFlash, (distanceSqXZ(ml.pos, m_camera.position) < 110.0f * 110.0f)
        );
        m_hud.blips.push_back({ml.pos.x, ml.pos.z, 41u});
    }

    // ---- 3b8. Western Desert Island Haunted Pyramid Door, 4 Hidden Gems, Altar Flamethrower, Magical Mummy & Skeletons! ----
    if (m_city && m_city->desertPyramid().valid) {
        const auto& dp = m_city->desertPyramid();
        m_hud.blips.push_back({dp.pyramidCenter.x, dp.pyramidCenter.z, 42u});

        if (distanceSqXZ(dp.doorPos, m_camera.position) < 420.0f * 420.0f) {
            const float slideZ     = m_pyramid.doorOpenProgress * 4.7f;
            const float prevSlideZ = m_pyramid.prevDoorOpenProgress * 4.7f;
            RenderInstance dInst{};
            dInst.mesh = MeshID::PyramidDoor;
            dInst.model     = Mat4::trs(dp.doorPos + Vec3{0.0f, 0.0f, -slideZ},     dp.pyramidYaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            dInst.prevModel = Mat4::trs(dp.doorPos + Vec3{0.0f, 0.0f, -prevSlideZ}, dp.pyramidYaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            dInst.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
            dInst.pbrParams  = {0.84f, 0.08f, 0.0f, static_cast<float>(MaterialType::Concrete)};
            dInst.castShadow = true;
            m_dynamicInstances.push_back(dInst);

            const Vec2 sockLocal[4] = {{-0.88f, 2.32f}, {0.88f, 2.32f}, {0.0f, 3.22f}, {0.0f, 1.42f}};
            for (int gi = 0; gi < 4; ++gi) {
                if (!m_pyramid.gemCollected[gi]) continue;
                const Vec3 sPos     = dp.doorPos + Vec3{0.48f, sockLocal[gi].y, -slideZ - sockLocal[gi].x};
                const Vec3 prevSPos = dp.doorPos + Vec3{0.48f, sockLocal[gi].y, -prevSlideZ - sockLocal[gi].x};
                const Vec4& gc = kPyramidGemColors[gi];
                RenderInstance orb{};
                orb.mesh = MeshID::TrafficSignalBulb;
                orb.model     = Mat4::trs(sPos,     0.0f, 0.0f, 0.0f, Vec3(1.55f));
                orb.prevModel = Mat4::trs(prevSPos, 0.0f, 0.0f, 0.0f, Vec3(1.55f));
                orb.albedoTint = {gc.x, gc.y, gc.z, -1.0f};
                orb.pbrParams  = {0.14f, 0.10f, 6.5f, static_cast<float>(MaterialType::EmissiveNeon)};
                orb.castShadow = false;
                m_dynamicInstances.push_back(orb);
            }
        }

        for (int gi = 0; gi < 4; ++gi) {
            if (m_pyramid.gemCollected[gi]) continue;
            const Vec3& gp = m_pyramid.gemPos[gi];
            m_hud.blips.push_back({gp.x, gp.z, 43u});
            if (distanceSqXZ(gp, m_camera.position) > 360.0f * 360.0f) continue;
            const float hoverY     = 0.72f + 0.22f * std::sin(m_pyramid.gemSpinPhase * 1.4f + float(gi));
            const float prevHoverY = 0.72f + 0.22f * std::sin(m_pyramid.prevGemSpinPhase * 1.4f + float(gi));
            const Vec4& gc = kPyramidGemColors[gi];
            RenderInstance gem{};
            gem.mesh = MeshID::PyramidGem;
            gem.model     = Mat4::trs(gp + Vec3{0.0f, hoverY, 0.0f},     m_pyramid.gemSpinPhase + float(gi),     0.0f, 0.0f, {1.25f, 1.25f, 1.25f});
            gem.prevModel = Mat4::trs(gp + Vec3{0.0f, prevHoverY, 0.0f}, m_pyramid.prevGemSpinPhase + float(gi), 0.0f, 0.0f, {1.25f, 1.25f, 1.25f});
            gem.albedoTint = {gc.x, gc.y, gc.z, -1.0f};
            gem.pbrParams  = {0.12f, 0.20f, 6.4f, static_cast<float>(MaterialType::EmissiveNeon)};
            gem.castShadow = false;
            m_dynamicInstances.push_back(gem);
        }

        if (!m_pyramid.flamethrowerTaken && distanceSqXZ(dp.flamethrowerPos, m_camera.position) < 160.0f * 160.0f) {
            const float fh     = 0.14f * std::sin(m_pyramid.flamethrowerSpin * 1.6f);
            const float prevFh = 0.14f * std::sin(m_pyramid.prevFlamethrowerSpin * 1.6f);
            RenderInstance ft{};
            ft.mesh = MeshID::WeaponFlamethrower;
            ft.model     = Mat4::trs(dp.flamethrowerPos + Vec3{0.0f, fh, 0.0f},     m_pyramid.flamethrowerSpin,     -0.12f, 0.0f, {1.65f, 1.65f, 1.65f});
            ft.prevModel = Mat4::trs(dp.flamethrowerPos + Vec3{0.0f, prevFh, 0.0f}, m_pyramid.prevFlamethrowerSpin, -0.12f, 0.0f, {1.65f, 1.65f, 1.65f});
            ft.albedoTint = {1.00f, 0.96f, 0.90f, -1.0f};
            ft.pbrParams  = {0.30f, 0.55f, 1.45f, static_cast<float>(MaterialType::WoodMetal)};
            ft.castShadow = false;
            m_dynamicInstances.push_back(ft);
        }
    }

    if (m_pyramid.mummy.active && !m_pyramid.mummy.defeated) {
        const auto& m = m_pyramid.mummy;
        const Mat4 mod     = Mat4::trs(m.pos,     m.yaw,     m.pitch,     0.0f, {m.scale,     m.scale,     m.scale});
        const Mat4 prevMod = Mat4::trs(m.prevPos, m.prevYaw, m.prevPitch, 0.0f, {m.prevScale, m.prevScale, m.prevScale});
        const Vec4 anim     = {m.walkPhase,     m.strideAmp,     m.flying ? 0.45f : 0.15f, 1.0f};
        const Vec4 prevAnim = {m.prevWalkPhase, m.prevStrideAmp, m.flying ? 0.45f : 0.15f, 1.0f};
        const float cursePulse = 0.84f + 0.16f * std::sin(m_simTime * 5.8f);

        RenderInstance mBody{};
        mBody.mesh = MeshID::MummyBody;
        mBody.model = mod;
        mBody.prevModel = prevMod;
        mBody.albedoTint = {0.96f + 0.4f * m.damageFlash, 0.94f + 0.3f * m.damageFlash, 0.92f + 0.4f * m.damageFlash, -1.0f};
        mBody.pbrParams = {0.86f, 0.08f, m.damageFlash * 2.8f, static_cast<float>(MaterialType::FabricSkin)};
        mBody.animParams = anim;
        mBody.prevAnimParams = prevAnim;
        mBody.castShadow = true;
        m_dynamicInstances.push_back(mBody);

        RenderInstance mCore{};
        mCore.mesh = MeshID::MummyCore;
        mCore.model = mod;
        mCore.prevModel = prevMod;
        mCore.albedoTint = {0.92f, 0.42f + 0.45f * m.damageFlash, 1.00f, -1.0f};
        mCore.pbrParams = {0.16f, 0.0f, (7.4f * cursePulse) + 4.0f * m.damageFlash, static_cast<float>(MaterialType::EmissiveNeon)};
        mCore.animParams = anim;
        mCore.prevAnimParams = prevAnim;
        mCore.castShadow = false;
        m_dynamicInstances.push_back(mCore);

        m_hud.blips.push_back({m.pos.x, m.pos.z, 44u});
    }

    for (const auto& sk : m_pyramid.skeletons) {
        if (!sk.alive) continue;
        m_hud.blips.push_back({sk.pos.x, sk.pos.z, 45u});
        if (distanceSqXZ(sk.pos, m_camera.position) > 240.0f * 240.0f) continue;
        RenderInstance si{};
        si.mesh = MeshID::SkeletonBody;
        si.model     = Mat4::trs(sk.pos,     sk.yaw,     0.0f, 0.0f, {sk.scale, sk.scale, sk.scale});
        si.prevModel = Mat4::trs(sk.prevPos, sk.prevYaw, 0.0f, 0.0f, {sk.scale, sk.scale, sk.scale});
        si.albedoTint = {0.96f + 0.4f * sk.damageFlash, 0.94f, 0.88f, -1.0f};
        si.pbrParams  = {0.72f, 0.14f, sk.damageFlash * 2.5f, static_cast<float>(MaterialType::Concrete)};
        si.animParams     = {sk.walkPhase,     sk.strideAmp,     0.24f, 1.0f};
        si.prevAnimParams = {sk.prevWalkPhase, sk.prevStrideAmp, 0.24f, 1.0f};
        si.castShadow = (distanceSqXZ(sk.pos, m_camera.position) < 100.0f * 100.0f);
        m_dynamicInstances.push_back(si);
    }

    // ---- 3b9. Eastern Snow & Ice Island: Magic Diamond, Frozen/Awakened 85m Abominable Snow Monster & Evil Snowmen! ----
    if (m_city && m_city->snowIsland().valid) {
        const auto& si = m_city->snowIsland();
        m_hud.blips.push_back({si.caveCenter.x, si.caveCenter.z, 46u});

        if (m_snowBoss.diamondActive) {
            m_hud.blips.push_back({m_snowBoss.diamondPos.x, m_snowBoss.diamondPos.z, 47u});
            if (distanceSqXZ(m_snowBoss.diamondPos, m_camera.position) < 320.0f * 320.0f) {
                const float hoverY     = 0.24f * std::sin(m_snowBoss.diamondSpin * 1.4f);
                const float prevHoverY = 0.24f * std::sin(m_snowBoss.prevDiamondSpin * 1.4f);
                const float dPulse     = 0.84f + 0.16f * std::sin(m_snowBoss.diamondSpin * 2.5f);
                RenderInstance di{};
                di.mesh = MeshID::IceMagicDiamond;
                di.model     = Mat4::trs(m_snowBoss.diamondPos + Vec3{0.0f, hoverY, 0.0f},     m_snowBoss.diamondSpin,     0.0f, 0.0f, {1.25f, 1.25f, 1.25f});
                di.prevModel = Mat4::trs(m_snowBoss.diamondPos + Vec3{0.0f, prevHoverY, 0.0f}, m_snowBoss.prevDiamondSpin, 0.0f, 0.0f, {1.25f, 1.25f, 1.25f});
                di.albedoTint = {0.82f, 0.96f, 1.00f, -1.0f};
                di.pbrParams  = {0.08f, 0.25f, 7.2f * dPulse, static_cast<float>(MaterialType::EmissiveNeon)};
                di.castShadow = false;
                m_dynamicInstances.push_back(di);
            }
        }

        // Render Frozen Yeti encased in Crystalline Glacial Ice Prison inside the Ice Cave!
        if (m_snowBoss.frozenInCave && distanceSqXZ(m_snowBoss.pos, m_camera.position) < 360.0f * 360.0f) {
            RenderInstance prism{};
            prism.mesh = MeshID::IcePrison;
            prism.model     = Mat4::trs(m_snowBoss.pos, m_snowBoss.yaw, 0.0f, 0.0f, {1.0f, 1.0f, 1.0f});
            prism.prevModel = prism.model;
            prism.albedoTint = {0.74f, 0.94f, 1.00f, -1.0f};
            prism.pbrParams  = {0.14f, 0.18f, 1.35f, static_cast<float>(MaterialType::Concrete)};
            prism.castShadow = true;
            m_dynamicInstances.push_back(prism);
        }
    }

    // Render Abominable Snow Monster (Frozen 4.2x in Cave OR Awakened 85.1m Shrinking Colossal Boss!)
    if ((m_snowBoss.frozenInCave || (m_snowBoss.active && !m_snowBoss.defeated))) {
        const auto& sb = m_snowBoss;
        const bool shouldDraw = sb.active || (distanceSqXZ(sb.pos, m_camera.position) < 360.0f * 360.0f);
        if (shouldDraw) {
            const Mat4 mod     = Mat4::trs(sb.pos,     sb.yaw,     sb.pitch,     0.0f, {sb.scale,     sb.scale,     sb.scale});
            const Mat4 prevMod = Mat4::trs(sb.prevPos, sb.prevYaw, sb.prevPitch, 0.0f, {sb.prevScale, sb.prevScale, sb.prevScale});
            const Vec4 anim     = {sb.walkPhase,     sb.strideAmp,     0.0f, 1.0f};
            const Vec4 prevAnim = {sb.prevWalkPhase, sb.prevStrideAmp, 0.0f, 1.0f};
            const float eyePulse = 0.85f + 0.15f * std::sin(m_simTime * 5.2f);

            RenderInstance yb{};
            yb.mesh = MeshID::YetiBody;
            yb.model = mod;
            yb.prevModel = prevMod;
            yb.albedoTint = {0.96f + 0.35f * sb.damageFlash, 0.98f + 0.2f * sb.damageFlash, 1.00f, -1.0f};
            yb.pbrParams  = {0.72f, 0.06f, sb.damageFlash * 2.4f, static_cast<float>(MaterialType::FabricSkin)};
            yb.animParams = anim;
            yb.prevAnimParams = prevAnim;
            yb.castShadow = true;
            m_dynamicInstances.push_back(yb);

            RenderInstance yc{};
            yc.mesh = MeshID::YetiCore;
            yc.model = mod;
            yc.prevModel = prevMod;
            yc.albedoTint = {0.42f + 0.5f * sb.damageFlash, 0.94f, 1.00f, -1.0f};
            yc.pbrParams  = {0.14f, 0.0f, (sb.frozenInCave ? 3.2f : 7.6f) * eyePulse + 3.5f * sb.damageFlash, static_cast<float>(MaterialType::EmissiveNeon)};
            yc.animParams = anim;
            yc.prevAnimParams = prevAnim;
            yc.castShadow = false;
            m_dynamicInstances.push_back(yc);
        }
        if (sb.active && !sb.defeated) {
            m_hud.blips.push_back({sb.pos.x, sb.pos.z, 48u});
        }
    }

    // Render 10-Bone GPU-Skinned Evil Snowmen!
    for (const auto& sm : m_snowBoss.snowmen) {
        if (!sm.alive) continue;
        m_hud.blips.push_back({sm.pos.x, sm.pos.z, 49u});
        if (distanceSqXZ(sm.pos, m_camera.position) > 260.0f * 260.0f) continue;
        RenderInstance si{};
        si.mesh = MeshID::EvilSnowman;
        si.model     = Mat4::trs(sm.pos,     sm.yaw,     0.0f, 0.0f, {sm.scale, sm.scale, sm.scale});
        si.prevModel = Mat4::trs(sm.prevPos, sm.prevYaw, 0.0f, 0.0f, {sm.scale, sm.scale, sm.scale});
        si.albedoTint = {0.98f + 0.35f * sm.damageFlash, 0.96f, 0.98f, -1.0f};
        si.pbrParams  = {0.78f, 0.04f, sm.damageFlash * 2.2f, static_cast<float>(MaterialType::Concrete)};
        si.animParams     = {sm.walkPhase,     sm.strideAmp,     0.18f, 1.0f};
        si.prevAnimParams = {sm.prevWalkPhase, sm.prevStrideAmp, 0.18f, 1.0f};
        si.castShadow = (distanceSqXZ(sm.pos, m_camera.position) < 110.0f * 110.0f);
        m_dynamicInstances.push_back(si);
    }

    // ---- 3c. Live Tumbling Knocked-Over Street Props & Demolished Building Rubble ----
    for (const auto& fp : m_fallingProps) {
        const float distSq = distanceSqXZ(fp.pos, m_camera.position);
        if (distSq > 360.0f * 360.0f) continue;
        RenderInstance fi{};
        fi.mesh = fp.mesh;
        fi.model = Mat4::trs(fp.pos, fp.yaw, fp.pitch, fp.roll, fp.scale);
        fi.prevModel = Mat4::trs(fp.prevPos, fp.prevYaw, fp.prevPitch, fp.prevRoll, fp.scale);
        fi.albedoTint = fp.albedoTint;
        fi.pbrParams = fp.pbrParams;
        fi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        fi.prevAnimParams = fi.animParams;
        fi.castShadow = (distSq < 160.0f * 160.0f);
        m_dynamicInstances.push_back(fi);
        if (fp.hasSecondary) {
            RenderInstance si = fi;
            si.mesh = fp.secondaryMesh;
            si.albedoTint = fp.secondaryTint;
            si.pbrParams = fp.secondaryPbrParams;
            m_dynamicInstances.push_back(si);
        }
    }

    // ---- 4. Modular GPU-Skinned Pedestrians, Armed Cops & Persistent Ragdolled Bodies ----
    const bool cityAttackRender = isCityAttackActive();
    const bool giantBossRender = (m_kaiju.active && !m_kaiju.defeated && m_kaiju.phase != 5) ||
                                 (m_lavaBoss.active && !m_lavaBoss.defeated && m_lavaBoss.phase != 3);
    int activePeds = 0;
    int civBlipsAdded = 0;
    for (const auto& p : m_peds) {
        // Skip patients riding inside an ambulance; render BOTH living characters AND fallen/ragdolled bodies!
        if (p.inAmbulance) continue;
        if (!p.alive && !p.ragdolled) continue;
        if (p.alive) {
            if (p.isCop) ++activePolice;
            else ++activePeds;
        }

        const float distToCamSq = distanceSqXZ(p.pos, m_camera.position);
        if (distToCamSq < 185.0f * 185.0f) {
            float aimPitch = 0.0f;
            if (p.alive && !p.ragdolled) {
                if (p.isCop && cityAttackRender) {
                    aimPitch = giantBossRender ? 0.42f : 0.14f;
                } else if ((p.isCop || p.isGuard) && m_wantedLevel > 0) {
                    aimPitch = 0.12f;
                }
            }
            appendCharacterInstances(
                p.pos, p.prevPos, p.yaw, p.prevYaw,
                p.walkPhase, p.prevWalkPhase, p.strideAmp, p.prevStrideAmp,
                aimPitch, aimPitch, p.heightScale,
                p.skinColor, p.shirtColor, p.pantsColor, p.hairColor,
                p.hairStyle, p.torsoStyle, ((p.isCop || p.isGuard) && p.alive && !p.ragdolled),
                p.ragdolled, p.ragPitch, p.ragRoll,
                p.prevRagPitch, p.prevRagRoll,
                p.ragBlend, p.prevRagBlend,
                p.ragFlailPhase, p.prevRagFlailPhase,
                p.ragFlailAmp, p.prevRagFlailAmp, p.ragPoseSeed,
                (p.alive && !p.ragdolled && p.inWaterSwimming)
            );

            // Live Rain Umbrella held cleanly above outdoor pedestrian's right hand/head!
            if (p.umbrellaOpen > 0.05f && distToCamSq < 135.0f * 135.0f) {
                const Vec3 fwd = forwardFromYaw(p.yaw);
                const Vec3 right = rightFromYaw(p.yaw);
                const Vec3 prevFwd = forwardFromYaw(p.prevYaw);
                const Vec3 prevRight = rightFromYaw(p.prevYaw);
                const float bobY = std::abs(std::sin(p.walkPhase)) * 0.03f * clampf(p.strideAmp, 0.0f, 1.2f);
                const float prevBobY = std::abs(std::sin(p.prevWalkPhase)) * 0.03f * clampf(p.prevStrideAmp, 0.0f, 1.2f);
                const Vec3 uPos = p.pos + right * (0.24f * p.heightScale) + fwd * (0.14f * p.heightScale) + Vec3{0.0f, (1.28f + bobY) * p.heightScale, 0.0f};
                const Vec3 uPrevPos = p.prevPos + prevRight * (0.24f * p.heightScale) + prevFwd * (0.14f * p.heightScale) + Vec3{0.0f, (1.28f + prevBobY) * p.heightScale, 0.0f};
                const float uScale = p.umbrellaOpen * p.heightScale;

                RenderInstance umb{};
                umb.mesh = MeshID::RainUmbrella;
                umb.model = Mat4::trs(uPos, p.yaw, 0.14f, -0.08f, {uScale, uScale, uScale});
                umb.prevModel = Mat4::trs(uPrevPos, p.prevYaw, 0.14f, -0.08f, {uScale, uScale, uScale});
                umb.albedoTint = {p.umbrellaColor.x, p.umbrellaColor.y, p.umbrellaColor.z, -1.0f};
                umb.pbrParams = {0.42f, 0.02f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
                umb.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                umb.prevAnimParams = umb.animParams;
                umb.castShadow = true;
                m_dynamicInstances.push_back(umb);
            }
        }

        if (p.alive) {
            const float distToPlayerSq = distanceSqXZ(p.pos, m_playerPos);
            if ((p.isCop || p.isGuard) && distToPlayerSq < 180.0f * 180.0f) {
                m_hud.blips.push_back({p.pos.x, p.pos.z, 1u});
            } else if (!p.isCop && !p.isGuard && distToPlayerSq < 80.0f * 80.0f && civBlipsAdded < 56) {
                m_hud.blips.push_back({p.pos.x, p.pos.z, 4u});
                ++civBlipsAdded;
            }
        }
    }

    // ---- 4b. Live GPU-Articulated Zoo, Forest Wildlife & House Pet Dogs/Cats! ----
    for (int aIdx = 0; aIdx < static_cast<int>(m_animals.size()); ++aIdx) {
        const auto& a = m_animals[static_cast<size_t>(aIdx)];
        const float distToCamSq = distanceSqXZ(a.pos, m_camera.position);
        const float maxD = a.isPet ? 185.0f : (isDinosaurSpecies(a.species) ? 390.0f : 270.0f);
        if (distToCamSq > maxD * maxD) continue;

        MeshID mesh = MeshID::AnimalElephant;
        Vec3 tint = a.tint;
        Vec3 sc{a.scale, a.scale, a.scale};
        switch (a.species) {
            case AnimalSpecies::Elephant:          mesh = MeshID::AnimalElephant;    break;
            case AnimalSpecies::Giraffe:           mesh = MeshID::AnimalGiraffe;     break;
            case AnimalSpecies::Lion:              mesh = MeshID::AnimalLion;        break;
            case AnimalSpecies::Bear:              mesh = MeshID::AnimalBear;        break;
            case AnimalSpecies::Zebra:             mesh = MeshID::AnimalZebra;       break;
            case AnimalSpecies::Penguin:           mesh = MeshID::AnimalPenguin;     break;
            case AnimalSpecies::Deer:              mesh = MeshID::AnimalDeer;        break;
            case AnimalSpecies::Dog:               mesh = MeshID::AnimalDog;         break;
            case AnimalSpecies::Cat:               mesh = MeshID::AnimalCat;         break;
            case AnimalSpecies::Sloth:             mesh = MeshID::AnimalSloth;       break;
            case AnimalSpecies::DinoTRex:          mesh = MeshID::DinoTRex;          break;
            case AnimalSpecies::DinoTriceratops:   mesh = MeshID::DinoTriceratops;   break;
            case AnimalSpecies::DinoBrachiosaurus: mesh = MeshID::DinoBrachiosaurus; break;
            case AnimalSpecies::Tiger:             mesh = MeshID::AnimalTiger;       break;
        }
        const float bobScale = (a.species == AnimalSpecies::Penguin) ? 0.045f : (a.isPet ? 0.035f : 0.055f);
        const float waddleScale = (a.species == AnimalSpecies::Penguin) ? 0.14f : (a.species == AnimalSpecies::Dog ? 0.045f : 0.032f);
        const float jumpY = (aIdx == m_activeAnimalIdx) ? m_animalJumpOffset : 0.0f;
        const float prevJumpY = (aIdx == m_activeAnimalIdx) ? m_prevAnimalJumpOffset : 0.0f;
        float bob = std::abs(std::sin(a.walkPhase)) * a.strideAmp * bobScale + jumpY;
        float waddle = std::sin(a.walkPhase) * a.strideAmp * waddleScale;
        float prevBob = std::abs(std::sin(a.prevWalkPhase)) * a.prevStrideAmp * bobScale + prevJumpY;
        float prevWaddle = std::sin(a.prevWalkPhase) * a.prevStrideAmp * waddleScale;
        RenderInstance ai{};
        ai.mesh = mesh;
        const float pitch = (a.species == AnimalSpecies::Sloth) ? a.climbPitch : 0.0f;
        const float prevPitch = (a.species == AnimalSpecies::Sloth) ? a.prevClimbPitch : 0.0f;
        const Vec3 bobVec = (a.species == AnimalSpecies::Sloth && a.climbState > 0)
            ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{0.0f, bob, 0.0f};
        const Vec3 prevBobVec = (a.species == AnimalSpecies::Sloth && a.climbState > 0)
            ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{0.0f, prevBob, 0.0f};
        ai.model     = Mat4::trs(a.pos + bobVec, a.yaw, pitch, waddle, sc);
        ai.prevModel = Mat4::trs(a.prevPos + prevBobVec, a.prevYaw, prevPitch, prevWaddle, sc);
        ai.albedoTint = {tint.x, tint.y, tint.z, -1.0f};
        ai.pbrParams  = {0.80f, 0.02f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
        // animParams.w = 4.0f activates articulated 4-leg quadruped walk, head grazing & tail swish in common.glsl!
        ai.animParams     = {a.walkPhase, a.strideAmp, a.grazePitch, 4.0f};
        ai.prevAnimParams = {a.prevWalkPhase, a.prevStrideAmp, a.prevGrazePitch, 4.0f};
        ai.castShadow = (distToCamSq < 160.0f * 160.0f);
        m_dynamicInstances.push_back(ai);
    }

    // ---- 4b2. Active Opt-In Express Delivery Drop Beacon & Hovering Package ----
    if (m_deliveryActive && m_city &&
        m_deliveryDropIdx >= 0 && m_deliveryDropIdx < static_cast<int>(m_deliveryRoute.size())) {
        const auto& drops = m_city->deliveryDepot().dropPoints;
        const int dIdx = m_deliveryRoute[static_cast<size_t>(m_deliveryDropIdx)];
        if (dIdx >= 0 && dIdx < static_cast<int>(drops.size())) {
            const Vec3& dp = drops[static_cast<size_t>(dIdx)].pos;

            // Tall glowing golden vertical light column
            RenderInstance beam{};
            beam.mesh = MeshID::CoasterPillar;
            beam.model = Mat4::trsYaw(dp, 0.0f, {0.45f, 22.0f, 0.45f});
            beam.prevModel = beam.model;
            beam.albedoTint = {1.0f, 0.78f, 0.14f, -1.0f};
            beam.pbrParams = {0.15f, 0.0f, 4.5f, static_cast<float>(MaterialType::EmissiveNeon)};
            beam.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
            beam.prevAnimParams = beam.animParams;
            beam.castShadow = false;
            m_dynamicInstances.push_back(beam);

            // Hovering gently spinning DeliveryPackage
            const float hoverY = dp.y + 1.4f + std::sin(m_simTime * 3.0f) * 0.28f;
            const float prevHoverY = dp.y + 1.4f + std::sin((m_simTime - 0.016f) * 3.0f) * 0.28f;
            const float spinYaw = wrapAngle(m_simTime * 1.8f);
            const float prevSpinYaw = wrapAngle((m_simTime - 0.016f) * 1.8f);
            RenderInstance pkg{};
            pkg.mesh = MeshID::DeliveryPackage;
            pkg.model = Mat4::trsYaw({dp.x, hoverY, dp.z}, spinYaw, {1.65f, 1.65f, 1.65f});
            pkg.prevModel = Mat4::trsYaw({dp.x, prevHoverY, dp.z}, prevSpinYaw, {1.65f, 1.65f, 1.65f});
            pkg.albedoTint = {1.0f, 0.86f, 0.48f, -1.0f};
            pkg.pbrParams = {0.45f, 0.10f, 0.45f, static_cast<float>(MaterialType::WoodMetal)};
            pkg.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
            pkg.prevAnimParams = pkg.animParams;
            pkg.castShadow = true;
            m_dynamicInstances.push_back(pkg);

            // Minimap target blip (24 = MiniGameTarget)
            m_hud.blips.push_back({dp.x, dp.z, 24u});
        }
    }

    // ---- 4b3. Active Opt-In Escaped Zoo Animals + Sky-Piercing Glowing Columns of Light! ----
    if (m_zooRescueActive) {
        // Identify nearest uncaptured animal so its column pulses extra-bright emerald-gold!
        int nearestEaIdx = -1;
        float nearestEaDistSq = 1e12f;
        for (int idx = 0; idx < static_cast<int>(m_escapedAnimals.size()); ++idx) {
            if (m_escapedAnimals[static_cast<size_t>(idx)].captured) continue;
            float dSq = distanceSqXZ(m_escapedAnimals[static_cast<size_t>(idx)].pos, m_playerPos);
            if (dSq < nearestEaDistSq) { nearestEaDistSq = dSq; nearestEaIdx = idx; }
        }

        for (int idx = 0; idx < static_cast<int>(m_escapedAnimals.size()); ++idx) {
            const auto& ea = m_escapedAnimals[static_cast<size_t>(idx)];
            if (ea.captured) continue;
            m_hud.blips.push_back({ea.pos.x, ea.pos.z, 24u});

            const float distToCamSq = distanceSqXZ(ea.pos, m_camera.position);
            const bool isNearest = (idx == nearestEaIdx);
            const float pulse = 0.84f + 0.16f * std::sin(m_simTime * 5.2f + float(idx) * 1.4f);

            // Subtle, slender locator light column (easy to spot from afar without blowing out bloom!)
            if (distToCamSq < 1100.0f * 1100.0f) {
                const float colRad = (isNearest ? 0.13f : 0.09f) * (0.94f + 0.08f * pulse);
                const float colH   = isNearest ? 62.0f : 46.0f;
                const Vec3 beamCol = isNearest ? Vec3{0.34f, 0.88f, 0.62f} : Vec3{0.24f, 0.72f, 0.56f};

                // Slender soft vertical locator beam
                RenderInstance beacon{};
                beacon.mesh = MeshID::CoasterPillar;
                beacon.model = Mat4::trsYaw(ea.pos + Vec3{0.0f, 0.6f, 0.0f}, 0.0f, {colRad, colH, colRad});
                beacon.prevModel = Mat4::trsYaw(ea.prevPos + Vec3{0.0f, 0.6f, 0.0f}, 0.0f, {colRad, colH, colRad});
                beacon.albedoTint = {beamCol.x, beamCol.y, beamCol.z, -1.0f};
                beacon.pbrParams = {0.25f, 0.0f, (isNearest ? 2.40f : 1.55f) * pulse, static_cast<float>(MaterialType::EmissiveNeon)};
                beacon.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                beacon.prevAnimParams = beacon.animParams;
                beacon.castShadow = false;
                m_dynamicInstances.push_back(beacon);

                // Small gentle pulsing marker orb directly above the missing animal
                const float orbH = 3.1f + 0.35f * std::sin(m_simTime * 3.6f + float(idx));
                RenderInstance orb{};
                orb.mesh = MeshID::TrafficSignalBulb;
                orb.model = Mat4::trsYaw(ea.pos + Vec3{0.0f, orbH, 0.0f}, 0.0f, Vec3(isNearest ? 1.35f : 1.00f));
                orb.prevModel = Mat4::trsYaw(ea.prevPos + Vec3{0.0f, orbH, 0.0f}, 0.0f, Vec3(isNearest ? 1.35f : 1.00f));
                orb.albedoTint = isNearest ? Vec4{0.58f, 0.92f, 0.52f, -1.0f} : Vec4{0.28f, 0.80f, 0.58f, -1.0f};
                orb.pbrParams = {0.20f, 0.0f, (isNearest ? 2.60f : 1.80f) * pulse, static_cast<float>(MaterialType::EmissiveNeon)};
                orb.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
                orb.prevAnimParams = orb.animParams;
                orb.castShadow = false;
                m_dynamicInstances.push_back(orb);

                // Subtle soft rising firefly-like motes along the lower column (when within 180m)
                if (distToCamSq < 180.0f * 180.0f && m_particleVertices.size() + 3 < kMaxParticles) {
                    for (int m = 0; m < 2; ++m) {
                        float phaseH = std::fmod(m_simTime * 4.2f + float(idx) * 2.1f + float(m) * 6.5f, 13.0f);
                        float ang = m_simTime * 1.8f + float(m) * 3.14f;
                        ParticleVertex pv{};
                        pv.pos = ea.pos + Vec3{std::cos(ang) * 0.55f, 1.0f + phaseH, std::sin(ang) * 0.55f};
                        pv.size = (isNearest ? 0.22f : 0.16f) * (1.0f - phaseH / 15.0f);
                        pv.color = {beamCol.x * 2.2f, beamCol.y * 2.2f, beamCol.z * 2.2f, 0.45f};
                        pv.type = 2.0f;
                        m_particleVertices.push_back(pv);
                    }
                }
            }

            if (distToCamSq < 340.0f * 340.0f) {
                MeshID mesh = MeshID::AnimalLion;
                switch (ea.species) {
                    case AnimalSpecies::Elephant: mesh = MeshID::AnimalElephant; break;
                    case AnimalSpecies::Giraffe:  mesh = MeshID::AnimalGiraffe;  break;
                    case AnimalSpecies::Lion:     mesh = MeshID::AnimalLion;     break;
                    case AnimalSpecies::Bear:     mesh = MeshID::AnimalBear;     break;
                    case AnimalSpecies::Zebra:    mesh = MeshID::AnimalZebra;    break;
                    case AnimalSpecies::Penguin:  mesh = MeshID::AnimalPenguin;  break;
                    default:                      mesh = MeshID::AnimalLion;     break;
                }
                const float bobScale = (ea.species == AnimalSpecies::Penguin) ? 0.045f : 0.055f;
                const float waddleScale = (ea.species == AnimalSpecies::Penguin) ? 0.14f : 0.035f;
                const float bob = std::abs(std::sin(ea.walkPhase)) * ea.strideAmp * bobScale;
                const float waddle = std::sin(ea.walkPhase) * ea.strideAmp * waddleScale;
                const float prevBob = std::abs(std::sin(ea.prevWalkPhase)) * ea.prevStrideAmp * bobScale;
                const float prevWaddle = std::sin(ea.prevWalkPhase) * ea.prevStrideAmp * waddleScale;
                const float headDroop = (ea.stunTimer > 0.0f) ? 0.42f : 0.0f;

                RenderInstance ai{};
                ai.mesh = mesh;
                ai.model     = Mat4::trs(ea.pos + Vec3{0.0f, bob, 0.0f}, ea.yaw, 0.0f, waddle, {ea.scale, ea.scale, ea.scale});
                ai.prevModel = Mat4::trs(ea.prevPos + Vec3{0.0f, prevBob, 0.0f}, ea.prevYaw, 0.0f, prevWaddle, {ea.scale, ea.scale, ea.scale});
                ai.albedoTint = {ea.tint.x, ea.tint.y, ea.tint.z, -1.0f};
                ai.pbrParams  = {0.80f, 0.02f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
                ai.animParams     = {ea.walkPhase, ea.strideAmp, headDroop, 4.0f};
                ai.prevAnimParams = {ea.prevWalkPhase, ea.prevStrideAmp, headDroop, 4.0f};
                ai.castShadow = (distToCamSq < 180.0f * 180.0f);
                m_dynamicInstances.push_back(ai);
            }
        }
    }

    // ---- 4b4. Live Schooling Underwater Tropical Reef Fish (120 GPU-Swishing Fish!) ----
    for (const auto& fe : m_fish) {
        const float distToCamSq = distanceSqXZ(fe.pos, m_camera.position);
        if (distToCamSq > 125.0f * 125.0f) continue;
        RenderInstance fi{};
        fi.mesh = MeshID::Fish;
        fi.model     = Mat4::trs(fe.pos,     fe.yaw,     fe.pitch,     0.0f, Vec3(fe.scale));
        fi.prevModel = Mat4::trs(fe.prevPos, fe.prevYaw, fe.prevPitch, 0.0f, Vec3(fe.scale));
        fi.albedoTint = {fe.tint.x, fe.tint.y, fe.tint.z, -1.0f};
        fi.pbrParams  = {0.26f, 0.14f, 0.22f, static_cast<float>(MaterialType::FabricSkin)};
        // animParams.w = 5.0f triggers sinusoidal GPU fish swimming tail undulation in shaders/common.glsl!
        fi.animParams     = {fe.swimPhase,     fe.swimAmp, 0.0f, 5.0f};
        fi.prevAnimParams = {fe.prevSwimPhase, fe.swimAmp, 0.0f, 5.0f};
        fi.castShadow = false;
        m_dynamicInstances.push_back(fi);
    }

    // ---- 4c. Live GPU-Flapping City Pigeons & Coastal Seagulls / Sky Birds (160 birds!) ----
    for (const auto& b : m_birds) {
        const float distToCamSq = distanceSqXZ(b.pos, m_camera.position);
        const float maxD = b.isPigeon ? 165.0f : 340.0f;
        if (distToCamSq > maxD * maxD) continue;

        RenderInstance bi{};
        bi.mesh       = b.isPigeon ? MeshID::BirdPigeon : MeshID::BirdGull;
        bi.model      = Mat4::trs(b.pos, b.yaw, b.pitch, b.roll, Vec3{b.scale, b.scale, b.scale});
        bi.prevModel  = Mat4::trs(b.prevPos, b.prevYaw, b.prevPitch, b.prevRoll, Vec3{b.scale, b.scale, b.scale});
        bi.albedoTint = {b.tint.x, b.tint.y, b.tint.z, -1.0f};
        bi.pbrParams  = {0.72f, 0.04f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
        // animParams.w = 3.0f activates articulated avian wing-flapping (airborne) & wing-tuck + head pecking (ground)!
        bi.animParams     = {b.flapPhase, b.flapAmp, b.airborne ? 0.0f : 1.0f, 3.0f};
        bi.prevAnimParams = {b.prevFlapPhase, b.prevFlapAmp, b.airborne ? 0.0f : 1.0f, 3.0f};
        bi.castShadow = (distToCamSq < 95.0f * 95.0f);
        m_dynamicInstances.push_back(bi);
    }

    // ---- 4c2. Live GPU-Flapping Cave Bats (Roosting & Swooping in Sea Caves & Dragon Cave!) ----
    for (const auto& bat : m_caveBats) {
        const float distToCamSq = distanceSqXZ(bat.pos, m_camera.position);
        if (distToCamSq > 140.0f * 140.0f) continue;

        RenderInstance bi{};
        bi.mesh       = MeshID::CaveBat;
        bi.model      = Mat4::trs(bat.pos, bat.yaw, bat.pitch, bat.roll, Vec3{bat.scale, bat.scale, bat.scale});
        bi.prevModel  = Mat4::trs(bat.prevPos, bat.prevYaw, bat.prevPitch, bat.prevRoll, Vec3{bat.scale, bat.scale, bat.scale});
        bi.albedoTint = {bat.tint.x, bat.tint.y, bat.tint.z, -1.0f};
        bi.pbrParams  = {0.74f, 0.04f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
        // animParams.w = 3.0f drives avian/bat GPU wing flapping (airborne) & folded wings (roosting upside-down)!
        bi.animParams     = {bat.flapPhase, bat.flapAmp, bat.roosting ? 1.0f : 0.0f, 3.0f};
        bi.prevAnimParams = {bat.prevFlapPhase, bat.prevFlapAmp, bat.roosting ? 1.0f : 0.0f, 3.0f};
        bi.castShadow = (distToCamSq < 55.0f * 55.0f);
        m_dynamicInstances.push_back(bi);
    }

    // ---- 4c3. Nocturnal Graveyard Zombies (Crawling Out of Graves at Night, Burning Away at Day!) ----
    for (const auto& z : m_zombies) {
        if (z.state != 1 && z.state != 2 && z.state != 3) continue;
        const float distToCamSq = distanceSqXZ(z.pos, m_camera.position);
        if (distToCamSq > 190.0f * 190.0f) continue;

        const float charAmt = (z.state == 3) ? clampf(z.burnProgress * 1.45f, 0.0f, 1.0f) : 0.0f;
        const Vec3 ashCol{0.07f, 0.05f, 0.04f};
        const Vec3 zSkin  = lerp(z.skinColor, ashCol, charAmt);
        const Vec3 zShirt = lerp(z.shirtColor, ashCol, charAmt);
        const Vec3 zPants = lerp(z.pantsColor, ashCol, charAmt);
        const float zScale = z.heightScale * ((z.state == 3) ? lerpf(1.0f, 0.22f, z.burnProgress * z.burnProgress) : 1.0f);

        const bool isEmerging = (z.state == 1);
        const float crawlPitch = isEmerging ? ((1.0f - z.emergeProgress) * 0.72f) : 0.0f;
        const float crawlBlend = isEmerging ? ((1.0f - z.emergeProgress) * 0.45f) : 0.0f;
        const float zombieArmPitch = isEmerging ? 0.65f : (0.34f + 0.08f * std::sin(m_simTime * 2.4f + static_cast<float>(z.id)));

        appendCharacterInstances(
            z.pos, z.prevPos, z.yaw, z.prevYaw,
            z.walkPhase, z.prevWalkPhase, z.strideAmp, z.prevStrideAmp,
            zombieArmPitch, zombieArmPitch, zScale,
            zSkin, zShirt, zPants, z.hairColor,
            z.hairStyle, z.torsoStyle, false,
            isEmerging, crawlPitch, 0.0f, crawlPitch, 0.0f,
            crawlBlend, crawlBlend, z.walkPhase, z.prevWalkPhase,
            isEmerging ? 0.6f : 0.0f, isEmerging ? 0.6f : 0.0f,
            static_cast<float>(z.id)
        );
    }

    // ---- 4c4. Floating Ethereal Graveyard Ghosts (Glow & Glide at Night, Fade Out at Dawn!) ----
    for (const auto& g : m_ghosts) {
        if (g.alpha <= 0.02f) continue;
        const float distToCamSq = distanceSqXZ(g.pos, m_camera.position);
        if (distToCamSq > 220.0f * 220.0f) continue;

        const float pulse = 0.82f + 0.18f * std::sin(m_simTime * 2.8f + g.bobPhase);
        const float swayRoll = 0.08f * std::sin(m_simTime * 1.9f + g.bobPhase);
        const float leanPitch = 0.10f * g.alpha;
        const float fadeScale = g.scale * (0.35f + 0.65f * g.alpha);
        const float prevFadeScale = g.scale * (0.35f + 0.65f * g.prevAlpha);
        const Vec3 col = g.tint * (0.25f + 0.75f * g.alpha);

        RenderInstance gi{};
        gi.mesh       = MeshID::GraveyardGhost;
        gi.model      = Mat4::trs(g.pos, g.yaw, leanPitch, swayRoll, Vec3{fadeScale, fadeScale * (0.85f + 0.25f * g.alpha), fadeScale});
        gi.prevModel  = Mat4::trs(g.prevPos, g.prevYaw, leanPitch, swayRoll, Vec3{prevFadeScale, prevFadeScale * (0.85f + 0.25f * g.prevAlpha), prevFadeScale});
        gi.albedoTint = {col.x, col.y, col.z, -1.0f};
        gi.pbrParams  = {0.15f, 0.0f, (2.6f * pulse) * g.alpha, static_cast<float>(MaterialType::EmissiveNeon)};
        gi.animParams = {0.0f, 0.0f, 0.0f, 0.0f};
        gi.prevAnimParams = gi.animParams;
        gi.castShadow = false;
        m_dynamicInstances.push_back(gi);
    }

    // ---- 4d. Live Beachfront Amusement Park Animated Rides + 54 Seated Passengers! ----
    if (m_city && m_city->amusementPark().valid) {
        const auto& ap = m_city->amusementPark();
        const float distAP = distanceXZ(ap.center, m_camera.position);
        if (distAP < 560.0f) {
            // 1. Giant Rotating Ferris Wheel Rim + 14 Upright Colorful Gondolas!
            const Vec3 axlePos{ap.ferrisCenter.x, ap.ferrisAxleY, ap.ferrisCenter.z};
            const Mat4 fYawM = Mat4::rotateY(ap.ferrisYaw);
            RenderInstance rim{};
            rim.mesh       = MeshID::FerrisWheelRim;
            rim.model      = Mat4::translate(axlePos) * fYawM * Mat4::rotateZ(m_ferrisAngle);
            rim.prevModel  = Mat4::translate(axlePos) * fYawM * Mat4::rotateZ(m_prevFerrisAngle);
            rim.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
            rim.pbrParams  = {0.34f, 0.72f, 0.0f, static_cast<float>(MaterialType::WoodMetal)};
            rim.prevAnimParams = rim.animParams;
            rim.castShadow = (distAP < 320.0f);
            m_dynamicInstances.push_back(rim);

            static constexpr std::array<Vec3, 6> kGondolaCols = {{
                {0.96f, 0.20f, 0.28f}, {1.00f, 0.78f, 0.16f}, {0.16f, 0.84f, 0.98f},
                {0.96f, 0.34f, 0.82f}, {0.26f, 0.90f, 0.46f}, {1.00f, 0.54f, 0.14f}
            }};
            for (int g = 0; g < 14; ++g) {
                float a     = m_ferrisAngle     + (TWO_PI * float(g)) / 14.0f;
                float prevA = m_prevFerrisAngle + (TWO_PI * float(g)) / 14.0f;
                Vec3 pCur  = axlePos + fYawM.transformPoint({std::cos(a)     * ap.ferrisRadius, std::sin(a)     * ap.ferrisRadius, 0.0f});
                Vec3 pPrev = axlePos + fYawM.transformPoint({std::cos(prevA) * ap.ferrisRadius, std::sin(prevA) * ap.ferrisRadius, 0.0f});
                Vec3 gc = kGondolaCols[size_t(g) % kGondolaCols.size()];
                RenderInstance gi{};
                gi.mesh       = MeshID::FerrisGondola;
                gi.model      = Mat4::trsYaw(pCur,  ap.ferrisYaw, Vec3(1.0f));
                gi.prevModel  = Mat4::trsYaw(pPrev, ap.ferrisYaw, Vec3(1.0f));
                gi.albedoTint = {gc.x, gc.y, gc.z, -1.0f};
                gi.pbrParams  = {0.26f, 0.25f, 0.0f, static_cast<float>(MaterialType::CarPaint)};
                gi.prevAnimParams = gi.animParams;
                gi.castShadow = (distAP < 240.0f);
                m_dynamicInstances.push_back(gi);

                // Festive glowing carnival rim bulbs pulsing around the Ferris wheel!
                if (distAP < 380.0f) {
                    RenderInstance lb{};
                    lb.mesh       = MeshID::TrafficSignalBulb;
                    lb.model      = Mat4::trsYaw(pCur,  0.0f, {1.75f, 1.75f, 1.75f});
                    lb.prevModel  = Mat4::trsYaw(pPrev, 0.0f, {1.75f, 1.75f, 1.75f});
                    lb.albedoTint = {gc.x, gc.y, gc.z, -1.0f};
                    lb.pbrParams  = {0.12f, 0.0f, 4.2f, static_cast<float>(MaterialType::EmissiveNeon)};
                    lb.prevAnimParams = lb.animParams;
                    lb.castShadow = false;
                    m_dynamicInstances.push_back(lb);
                }
            }

            // 2. Spinning Grand Carousel 10 Bobbing Painted Horses!
            static constexpr std::array<Vec3, 5> kHorseCols = {{
                {0.98f, 0.96f, 0.92f}, {0.94f, 0.72f, 0.42f}, {0.96f, 0.44f, 0.66f},
                {0.46f, 0.84f, 0.98f}, {0.98f, 0.84f, 0.28f}
            }};
            for (int h = 0; h < 10; ++h) {
                float a     = m_carouselAngle     + (TWO_PI * float(h)) / 10.0f;
                float prevA = m_prevCarouselAngle + (TWO_PI * float(h)) / 10.0f;
                float bob   = 0.28f * std::sin(m_simTime * 2.8f + float(h) * 1.25f);
                float rH    = ap.carouselRadius + ((h & 1) ? 0.75f : -0.75f);
                Vec3 pCur{ap.carouselCenter.x + std::cos(a) * rH, ap.padY + 0.70f + bob, ap.carouselCenter.z + std::sin(a) * rH};
                Vec3 pPrev{ap.carouselCenter.x + std::cos(prevA) * rH, ap.padY + 0.70f + bob, ap.carouselCenter.z + std::sin(prevA) * rH};
                Vec3 hc = kHorseCols[size_t(h) % kHorseCols.size()];
                RenderInstance hi{};
                hi.mesh       = MeshID::CarouselHorse;
                hi.model      = Mat4::trsYaw(pCur,  wrapAngle(-a),     Vec3(1.0f));
                hi.prevModel  = Mat4::trsYaw(pPrev, wrapAngle(-prevA), Vec3(1.0f));
                hi.albedoTint = {hc.x, hc.y, hc.z, -1.0f};
                hi.pbrParams  = {0.24f, 0.20f, 0.0f, static_cast<float>(MaterialType::CarPaint)};
                hi.prevAnimParams = hi.animParams;
                hi.castShadow = (distAP < 200.0f);
                m_dynamicInstances.push_back(hi);
            }

            // 3. Oceanfront Cyclone 4-Car Roller Coaster Train speeding along the 3D track!
            const size_t nTr = ap.coasterTrack.size();
            if (nTr >= 4) {
                auto evalCoasterMat = [&](float prog) -> Mat4 {
                    float p = std::fmod(prog + float(nTr) * 10.0f, float(nTr));
                    size_t i0 = static_cast<size_t>(std::floor(p)) % nTr;
                    size_t i1 = (i0 + 1) % nTr;
                    size_t i2 = (i0 + 2) % nTr;
                    float f = p - std::floor(p);
                    Vec3 pos = lerp(ap.coasterTrack[i0], ap.coasterTrack[i1], f);
                    Vec3 t0 = normalize(ap.coasterTrack[i1] - ap.coasterTrack[i0]);
                    Vec3 t1 = normalize(ap.coasterTrack[i2] - ap.coasterTrack[i1]);
                    Vec3 fwd = normalize(lerp(t0, t1, f));
                    Vec3 right = cross({0.0f, 1.0f, 0.0f}, fwd);
                    if (right.lengthSq() < 1e-4f) right = {1.0f, 0.0f, 0.0f};
                    else right = normalize(right);
                    Vec3 up = normalize(cross(fwd, right));
                    Mat4 m = Mat4::identity();
                    m.m[0] = right.x; m.m[1] = right.y; m.m[2]  = right.z;
                    m.m[4] = up.x;    m.m[5] = up.y;    m.m[6]  = up.z;
                    m.m[8] = fwd.x;   m.m[9] = fwd.y;   m.m[10] = fwd.z;
                    m.m[12] = pos.x;  m.m[13] = pos.y;  m.m[14] = pos.z;
                    return m;
                };
                static constexpr std::array<Vec3, 4> kCarCols = {{
                    {0.96f, 0.16f, 0.22f}, {1.00f, 0.80f, 0.14f}, {0.14f, 0.78f, 0.98f}, {0.96f, 0.32f, 0.78f}
                }};
                for (int c = 0; c < 4; ++c) {
                    RenderInstance ci{};
                    ci.mesh       = MeshID::CoasterCar;
                    ci.model      = evalCoasterMat(m_coasterProgress     - float(c) * 0.92f);
                    ci.prevModel  = evalCoasterMat(m_prevCoasterProgress - float(c) * 0.92f);
                    Vec3 ccCol    = kCarCols[size_t(c)];
                    ci.albedoTint = {ccCol.x, ccCol.y, ccCol.z, -1.0f};
                    ci.pbrParams  = {0.22f, 0.35f, 0.0f, static_cast<float>(MaterialType::CarPaint)};
                    ci.prevAnimParams = ci.animParams;
                    ci.castShadow = (distAP < 240.0f);
                    m_dynamicInstances.push_back(ci);
                }
            }

            // 4. Sky-Drop Freefall Tower Moving Passenger Ring!
            {
                RenderInstance dr{};
                dr.mesh       = MeshID::DropTowerRing;
                dr.model      = Mat4::trsYaw(ap.dropTowerCenter + Vec3{0.0f, m_dropTowerY, 0.0f},     0.0f, Vec3(1.0f));
                dr.prevModel  = Mat4::trsYaw(ap.dropTowerCenter + Vec3{0.0f, m_prevDropTowerY, 0.0f}, 0.0f, Vec3(1.0f));
                dr.albedoTint = {1.0f, 1.0f, 1.0f, -1.0f};
                dr.pbrParams  = {0.26f, 0.45f, 0.0f, static_cast<float>(MaterialType::CarPaint)};
                dr.prevAnimParams = dr.animParams;
                dr.castShadow = (distAP < 240.0f);
                m_dynamicInstances.push_back(dr);
            }

            // 5. All 54 Modular Human Passengers Actively Riding the Ferris Wheel, Carousel, Coaster & Drop Tower!
            if (distAP < 240.0f) {
                for (const auto& rr : m_rideRiders) {
                    // Skip the single NPC seat currently occupied by the player so there is ZERO clipping!
                    if (m_activeRideType >= 0 &&
                        static_cast<int>(rr.rideType) == m_activeRideType &&
                        rr.slotIndex == m_activeRideSlot &&
                        rr.subSeat == m_activeRideSubSeat) {
                        continue;
                    }
                    // Subtle seated cheer/wave bob; pass pos shifted slightly down (-0.42m) so torso/head sit naturally in the seat!
                    Vec3 seatPos     = rr.pos     + Vec3{0.0f, -0.42f, 0.0f};
                    Vec3 prevSeatPos = rr.prevPos + Vec3{0.0f, -0.42f, 0.0f};
                    const float rideAmp = (rr.rideType == 2 ? 0.45f : 0.14f);
                    appendCharacterInstances(
                        seatPos, prevSeatPos, rr.yaw, rr.prevYaw,
                        rr.cheerPhase, rr.prevCheerPhase, rideAmp, rideAmp, 0.15f, 0.15f, rr.heightScale,
                        rr.skinColor, rr.shirtColor, rr.pantsColor, rr.hairColor,
                        rr.hairStyle, rr.torsoStyle, false
                    );
                }
            }
        }
    }

    // ---- 4e. Live Tree-Climbing Squirrels & Hanging Bee Hives ----
    for (const auto& sq : m_squirrels) {
        const float distToCamSq = distanceSqXZ(sq.pos, m_camera.position);
        if (distToCamSq > 115.0f * 115.0f) continue;
        RenderInstance si{};
        si.mesh       = MeshID::AnimalSquirrel;
        si.model      = Mat4::trs(sq.pos, sq.yaw, sq.pitch, 0.0f, Vec3(sq.scale));
        si.prevModel  = Mat4::trs(sq.prevPos, sq.prevYaw, sq.prevPitch, 0.0f, Vec3(sq.scale));
        si.albedoTint = {sq.tint.x, sq.tint.y, sq.tint.z, -1.0f};
        si.pbrParams  = {0.82f, 0.02f, 0.0f, static_cast<float>(MaterialType::FabricSkin)};
        si.animParams     = {sq.walkPhase, sq.strideAmp, 0.0f, 4.0f}; // Articulated scamper & bushy tail twitch!
        si.prevAnimParams = {sq.prevWalkPhase, sq.prevStrideAmp, 0.0f, 4.0f};
        si.castShadow = (distToCamSq < 65.0f * 65.0f);
        m_dynamicInstances.push_back(si);
    }
    for (const auto& bh : m_beeHives) {
        if (!bh.intact) continue;
        const float distToCamSq = distanceSqXZ(bh.pos, m_camera.position);
        if (distToCamSq > 130.0f * 130.0f) continue;
        float sway = (bh.shakeTimer > 0.0f)
            ? (std::sin(m_simTime * 34.0f) * 0.24f * clampf(bh.shakeTimer, 0.0f, 1.0f))
            : (std::sin(m_simTime * 1.6f + float(bh.id)) * 0.04f);
        RenderInstance hi{};
        hi.mesh       = MeshID::BeeHive;
        hi.model      = Mat4::trs(bh.pos, 0.0f, sway, sway * 0.7f, Vec3(bh.scale));
        hi.prevModel  = hi.model;
        hi.albedoTint = bh.angry ? Vec4{1.15f, 0.85f, 0.35f, -1.0f} : Vec4{1.0f, 1.0f, 1.0f, -1.0f};
        hi.pbrParams  = {0.72f, 0.04f, bh.angry ? 0.25f : 0.0f, static_cast<float>(MaterialType::WoodMetal)};
        hi.prevAnimParams = hi.animParams;
        hi.castShadow = (distToCamSq < 75.0f * 75.0f);
        m_dynamicInstances.push_back(hi);
    }

    // ---- 5. Dynamic Lights (Strict Budget <= MAX_DYNAMIC_LIGHTS = 64) ----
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

    // Priority 3: Flashing Store Heist Alarm Beacons
    if (m_city && std::sin(m_simTime * 11.5f) > 0.0f) {
        const auto& stores = m_city->stores();
        for (size_t i = 0; i < stores.size() && i < m_storeAlarmTimers.size(); ++i) {
            if (m_storeAlarmTimers[i] > 0.0f && distanceXZ(stores[i].alarmPos, m_camera.position) < 220.0f) {
                const Vec3& ap = stores[i].alarmPos;
                pushLight({
                    {ap.x, ap.y, ap.z, 30.0f},
                    {1.0f, 0.08f, 0.06f, 22.0f},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
            }
        }
    }

    // Priority 3b: Active Flying Missiles / Rockets / Dragon Fireballs / Lightning Bolts & Jet/Dragon Glow Lights
    for (const auto& proj : m_projectiles) {
        if (proj.kind < 1) continue;
        const bool isFb = (proj.kind == 5);
        const bool isLt = (proj.kind == 6);
        pushLight({
            {proj.pos.x, proj.pos.y, proj.pos.z, (isFb || isLt) ? 46.0f : 26.0f},
            isLt ? Vec4{0.25f, 0.88f, 1.00f, 52.0f}
                 : (isFb ? Vec4{1.0f, 0.44f, 0.08f, 42.0f} : Vec4{1.0f, 0.56f, 0.16f, 22.0f}),
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }
    if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
        const Vehicle& pv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        if (pv.isJet && pv.throttleLevel > 0.35f) {
            Vec3 backPos = pv.pos - forwardFromYaw(pv.yaw) * 7.8f + Vec3{0.0f, 1.56f, 0.0f};
            pushLight({
                {backPos.x, backPos.y, backPos.z, 28.0f},
                {0.45f, 0.68f, 1.0f, 18.0f * pv.throttleLevel},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        } else if (pv.isDragon) {
            const Mat4 dRot = Mat4::rotateY(pv.yaw) * Mat4::rotateX(pv.pitch) * Mat4::rotateZ(pv.roll);
            const Vec3 localMouth = pv.isWaterDragon
                ? Vec3{0.85f, 4.28f - 0.35f * clampf(pv.dragonModeBlend, 0.0f, 1.0f), 6.50f}
                : Vec3{-0.18f, 5.66f, 3.28f};
            Vec3 jawL = pv.pos + dRot.transformPoint(localMouth);
            float flare = (pv.fireBreathTimer > 0.0f) ? 52.0f : 14.0f;
            pushLight({
                {jawL.x, jawL.y, jawL.z, (pv.fireBreathTimer > 0.0f) ? 48.0f : 22.0f},
                pv.isWaterDragon ? Vec4{0.20f, 0.88f, 1.00f, flare} : Vec4{1.0f, 0.42f, 0.08f, flare},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
    }
    // Fiery volcanic brazier & cavern glow inside the Forest Edge Dragon Cave!
    if (m_city && m_city->dragonCave().valid && distanceXZ(m_city->dragonCave().center, m_camera.position) < 220.0f) {
        const auto& dc = m_city->dragonCave();
        const float flicker = 0.88f + 0.12f * std::sin(m_simTime * 11.0f);
        pushLight({{dc.center.x, dc.floorY + 6.5f, dc.center.z + 2.5f, 44.0f}, {1.00f, 0.46f, 0.10f, 38.0f * flicker}, {0,0,0,-2.0f}});
        pushLight({{dc.center.x - 10.6f, dc.floorY + 3.2f, dc.mouthPos.z + 3.4f, 28.0f}, {1.00f, 0.42f, 0.08f, 26.0f * flicker}, {0,0,0,-2.0f}});
        pushLight({{dc.center.x + 10.6f, dc.floorY + 3.2f, dc.mouthPos.z + 3.4f, 28.0f}, {1.00f, 0.42f, 0.08f, 26.0f * flicker}, {0,0,0,-2.0f}});
    }
    // Luminous aquamarine sea-crystal glow inside the Coastal Water Dragon Sea Grotto!
    if (m_city && m_city->waterDragonCave().valid && distanceXZ(m_city->waterDragonCave().center, m_camera.position) < 220.0f) {
        const auto& wc = m_city->waterDragonCave();
        const float pulse = 0.90f + 0.10f * std::sin(m_simTime * 6.5f);
        const float sinY = std::sin(wc.yaw);
        const float cosY = std::cos(wc.yaw);
        pushLight({{wc.center.x, wc.floorY + 6.5f, wc.center.z, 46.0f}, {0.18f, 0.88f, 1.00f, 40.0f * pulse}, {0,0,0,-2.0f}});
        for (float side : {-1.0f, 1.0f}) {
            const float lx = side * 10.6f;
            const float lz = wc.halfD + 3.2f;
            pushLight({{wc.center.x + lx * cosY + lz * sinY, wc.floorY + 3.3f, wc.center.z - lx * sinY + lz * cosY, 30.0f},
                       {0.16f, 0.92f, 1.00f, 28.0f * pulse}, {0,0,0,-2.0f}});
        }
    }

    // Priority 3c: Police Pursuit Helicopter High-Intensity Searchlight Spotlight + Amusement Park Midway + Enterable Halls!
    if (m_policeHeliIdx >= 0 && m_policeHeliIdx < static_cast<int>(m_vehicles.size())) {
        const Vehicle& ph = m_vehicles[static_cast<size_t>(m_policeHeliIdx)];
        if (!ph.wrecked && (ph.sirenOn || ph.playerControlled)) {
            Vec3 nosePos = ph.pos + forwardFromYaw(ph.yaw) * 3.1f + Vec3{0.0f, 0.55f, 0.0f};
            Vec3 targetPt = ph.playerControlled ? (ph.pos + forwardFromYaw(ph.yaw) * 35.0f - Vec3{0.0f, 24.0f, 0.0f}) : (m_playerPos + Vec3{0.0f, 0.8f, 0.0f});
            float spotRange = 170.0f;
            if (!ph.playerControlled && cityAttackRender) {
                Vec3 defMove{}, defAim{};
                int dk = 0;
                float ds = 0.0f;
                if (getPoliceDefenseTarget(ph.pos, true, defMove, defAim, dk, ds)) {
                    targetPt = defAim;
                    spotRange = (dk == 1 || dk == 4) ? 230.0f : 185.0f;
                }
            }
            Vec3 spotDir = normalize(targetPt - nosePos);
            // Bright crisp overhead police searchlight cone illuminating the Kaiju/pirates (or wanted player)!
            pushLight({
                {nosePos.x, nosePos.y, nosePos.z, spotRange},
                {0.92f, 0.96f, 1.00f, 88.0f},
                {spotDir.x, spotDir.y, spotDir.z, 0.90f}
            });
            // Glowing searchlight lens halo directly under the helicopter nose!
            if (m_particleVertices.size() < kMaxParticles) {
                ParticleVertex sl{};
                sl.pos = nosePos;
                sl.size = 1.65f;
                sl.color = {9.5f, 9.8f, 11.0f, 0.95f};
                sl.type = 2.0f;
                m_particleVertices.push_back(sl);
            }
        }
    }
    if (m_city && m_city->amusementPark().valid && distanceXZ(m_city->amusementPark().center, m_camera.position) < 220.0f) {
        const auto& ap = m_city->amusementPark();
        pushLight({{ap.carouselCenter.x, ap.padY + 4.2f, ap.carouselCenter.z, 34.0f}, {1.0f, 0.84f, 0.45f, 24.0f}, {0,0,0,-2.0f}});
        pushLight({{ap.ferrisCenter.x, ap.ferrisAxleY, ap.ferrisCenter.z, 48.0f}, {0.96f, 0.42f, 0.86f, 22.0f}, {0,0,0,-2.0f}});
    }
    if (m_city && m_city->hospital().valid && distanceXZ(m_city->hospital().ambulanceBayPos, m_camera.position) < 165.0f) {
        const auto& hosp = m_city->hospital();
        const float erBoost = 0.78f + 0.65f * nightFactor;
        pushLight({
            {hosp.ambulanceBayPos.x, hosp.padY + 5.2f, hosp.ambulanceBayPos.z, 36.0f},
            {1.00f, 0.94f, 0.86f, 20.0f * erBoost},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
        pushLight({
            {hosp.center.x, hosp.padY + 5.6f, hosp.center.z, 30.0f},
            {0.92f, 0.97f, 1.00f, 16.0f * erBoost},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }
    if (m_city && m_city->beachBar().valid && nightFactor > 0.05f && distanceXZ(m_city->beachBar().center, m_camera.position) < 185.0f) {
        const auto& bb = m_city->beachBar();
        const float flicker = 0.92f + 0.08f * std::sin(m_simTime * 7.2f);
        pushLight({
            {bb.barCounterPos.x, bb.padY + 3.6f, bb.barCounterPos.z, 34.0f},
            {1.00f, 0.68f, 0.28f, 26.0f * nightFactor * flicker},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
        pushLight({
            {bb.doorPos.x, bb.padY + 3.2f, bb.doorPos.z, 26.0f},
            {1.00f, 0.52f, 0.22f, 18.0f * nightFactor * flicker},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }
    if (m_city && m_city->graveyard().valid && nightFactor > 0.15f && distanceXZ(m_city->graveyard().gatePos, m_camera.position) < 175.0f) {
        const auto& gy = m_city->graveyard();
        pushLight({
            {gy.gatePos.x, gy.padY + 4.4f, gy.gatePos.z, 32.0f},
            {1.00f, 0.78f, 0.44f, 19.0f * nightFactor},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }
    // Ethereal cyan ghost lights & burning zombie fire lights in the Graveyard!
    if (m_city && m_city->graveyard().valid && distanceXZ(m_city->graveyard().center, m_camera.position) < 185.0f) {
        int ghostLights = 0;
        for (const auto& g : m_ghosts) {
            if (g.alpha < 0.08f || ghostLights >= 4) continue;
            if (distanceXZ(g.pos, m_camera.position) < 120.0f) {
                const float pulse = 0.85f + 0.15f * std::sin(m_simTime * 3.1f + g.bobPhase);
                pushLight({
                    {g.pos.x, g.pos.y + 1.2f, g.pos.z, 16.0f},
                    {g.tint.x, g.tint.y, g.tint.z, 11.5f * g.alpha * pulse},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
                ++ghostLights;
            }
        }
        int fireLights = 0;
        for (const auto& z : m_zombies) {
            if (z.state != 3 || fireLights >= 4) continue;
            if (distanceXZ(z.pos, m_camera.position) < 120.0f) {
                const float flk = 0.80f + 0.25f * std::sin(m_simTime * 19.0f + static_cast<float>(z.id));
                pushLight({
                    {z.pos.x, z.pos.y + 1.0f, z.pos.z, 14.0f},
                    {1.00f, 0.46f, 0.10f, 18.0f * (1.0f - z.burnProgress) * flk},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
                ++fireLights;
            }
        }
    }
    if (m_city && m_city->hotelCasino().valid && distanceXZ(m_city->hotelCasino().center, m_camera.position) < 135.0f) {
        const auto& hc = m_city->hotelCasino();
        const Vec3 hcRight = rightFromYaw(hc.facingYaw);
        const Vec3 chL = hc.center - hcRight * 6.0f + Vec3{0.0f, 4.6f, 0.0f};
        const Vec3 chR = hc.center + hcRight * 6.0f + Vec3{0.0f, 4.6f, 0.0f};
        pushLight({
            {chL.x, chL.y, chL.z, 36.0f},
            {1.00f, 0.84f, 0.46f, 22.0f},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
        pushLight({
            {chR.x, chR.y, chR.z, 36.0f},
            {1.00f, 0.84f, 0.46f, 22.0f},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
        // Warm 2nd-floor Luxury Hotel Suite Gallery & Grand Staircase chandeliers!
        pushLight({
            {hc.center.x - 4.0f, hc.padY + 9.4f, hc.center.z - 2.0f, 34.0f},
            {1.00f, 0.86f, 0.56f, 22.0f},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
        pushLight({
            {hc.center.x + 12.0f, hc.padY + 9.2f, hc.center.z + 1.0f, 28.0f},
            {1.00f, 0.82f, 0.48f, 18.0f},
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }
    if (m_zooRescueActive) {
        // Subtle soft emerald glow light at each uncaptured escaped zoo animal!
        for (const auto& ea : m_escapedAnimals) {
            if (ea.captured) continue;
            if (distanceXZ(ea.pos, m_camera.position) < 120.0f) {
                const float pulse = 0.85f + 0.15f * std::sin(m_simTime * 4.0f + float(ea.id));
                pushLight({
                    {ea.pos.x, ea.pos.y + 3.0f, ea.pos.z, 14.0f},
                    {0.22f, 0.85f, 0.55f, 6.5f * pulse},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
            }
        }
    }
    if (m_deliveryActive && m_city &&
        m_deliveryDropIdx >= 0 && m_deliveryDropIdx < static_cast<int>(m_deliveryRoute.size())) {
        const auto& drops = m_city->deliveryDepot().dropPoints;
        const int dIdx = m_deliveryRoute[static_cast<size_t>(m_deliveryDropIdx)];
        if (dIdx >= 0 && dIdx < static_cast<int>(drops.size())) {
            const Vec3& dp = drops[static_cast<size_t>(dIdx)].pos;
            const float pulse = 0.78f + 0.22f * std::sin(m_simTime * 5.2f);
            pushLight({
                {dp.x, dp.y + 3.2f, dp.z, 34.0f},
                {1.00f, 0.78f, 0.16f, 26.0f * pulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
    }
    if (m_city) {
        for (const auto& eb : m_city->enterableBuildings()) {
            if (distanceXZ(eb.center, m_camera.position) < 95.0f) {
                pushLight({
                    {eb.center.x, eb.floorY + 6.8f, eb.center.z, 34.0f},
                    {1.0f, 0.88f, 0.68f, 18.0f},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
            }
        }
        // Crisp Sci-Fi Cyan & White Overhead Lighting inside the Large Underground Command Base!
        if (m_city->undergroundBase().valid &&
            (m_city->isInsideUndergroundBase(m_camera.position) || m_playerInParkElevator || distanceXZ(m_city->undergroundBase().elevatorPos, m_camera.position) < 65.0f)) {
            const auto& ub = m_city->undergroundBase();
            pushLight({
                {ub.baseCenter.x - 2.0f, ub.baseFloorY + 8.4f, ub.baseCenter.z, 46.0f},
                {0.68f, 0.94f, 1.00f, 34.0f},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
            pushLight({
                {ub.baseCenter.x - 16.0f, ub.baseFloorY + 7.8f, ub.baseCenter.z - 10.0f, 36.0f},
                {0.42f, 0.88f, 1.00f, 26.0f},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
            pushLight({
                {ub.baseCenter.x + 15.0f, ub.baseFloorY + 7.8f, ub.baseCenter.z, 36.0f},
                {0.58f, 0.94f, 1.00f, 26.0f},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
            pushLight({
                {ub.baseCenter.x - 14.0f, ub.baseFloorY + 7.8f, ub.baseCenter.z + 11.0f, 34.0f},
                {0.92f, 0.96f, 1.00f, 24.0f},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
            // Pulsing electric-cyan glow above the Prototype Laser Gun Armory Pedestal!
            const float lgPulse = 0.85f + 0.15f * std::sin(m_simTime * 4.5f);
            pushLight({
                {ub.baseCenter.x + 5.5f, ub.baseFloorY + 1.85f, ub.baseCenter.z, 18.0f},
                {0.12f, 0.92f, 1.00f, ((m_baseLaserCooldown <= 0.0f) ? 20.0f : 6.0f) * lgPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Warm Classroom Lighting inside Grand Theft City Academy School!
        if (m_city->school().valid && distanceXZ(m_city->school().center, m_camera.position) < 110.0f) {
            const auto& sc = m_city->school();
            pushLight({
                {sc.center.x, sc.padY + 5.2f, sc.center.z, 34.0f},
                {1.00f, 0.95f, 0.82f, 20.0f},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Blazing Cyan Plasma Laser Impact Dynamic Flash Lights!
        for (const auto& lb : m_laserBeams) {
            const float fade = clampf(lb.timer / std::max(lb.maxTimer, 0.01f), 0.0f, 1.0f);
            const float lightRad = (lb.radius > 0.5f) ? 85.0f : 22.0f;
            const float lightInt = (lb.radius > 0.5f) ? (88.0f * fade) : (28.0f * fade);
            pushLight({
                {lb.end.x, lb.end.y + 0.4f, lb.end.z, lightRad},
                {0.16f, 0.94f, 1.00f, lightInt},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Pulsing Bioluminescent Electric-Cyan Light on the Pirate Cave Kaiju Egg!
        if (m_kaiju.eggActive && distanceXZ(m_kaiju.eggPos, m_camera.position) < 120.0f) {
            const float ePulse = 0.72f + 0.28f * std::sin(m_kaiju.eggPulsePhase);
            pushLight({
                {m_kaiju.eggPos.x, m_kaiju.eggPos.y + 1.15f, m_kaiju.eggPos.z, 22.0f},
                {0.10f, 0.94f, 1.00f, 24.0f * ePulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Gleaming Golden-Emerald Light on the Fairgrounds Cave Pirate Treasure Chest!
        if (m_ghostRaid.chestActive && distanceXZ(m_ghostRaid.chestPos, m_camera.position) < 120.0f) {
            const float cPulse = 0.75f + 0.25f * std::sin(m_ghostRaid.chestPulsePhase);
            pushLight({
                {m_ghostRaid.chestPos.x, m_ghostRaid.chestPos.y + 1.25f, m_ghostRaid.chestPos.z, 24.0f},
                m_ghostRaid.chestOpened ? Vec4{0.18f, 0.98f, 0.68f, 28.0f * cPulse} : Vec4{1.00f, 0.80f, 0.24f, 22.0f * cPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Massive Eerie Emerald Spectral Glow Illuminating the Harbor around the Pirate Ghost Ship!
        if (m_ghostRaid.shipActive && !m_ghostRaid.shipSunk && distanceXZ(m_ghostRaid.shipPos, m_camera.position) < 480.0f) {
            const float sPulse = 0.82f + 0.18f * std::sin(m_simTime * 3.2f);
            pushLight({
                {m_ghostRaid.shipPos.x, m_ghostRaid.shipPos.y + 15.0f, m_ghostRaid.shipPos.z, 130.0f},
                {0.16f, 0.98f, 0.68f, 65.0f * sPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Molten Magma Caldera Glow & Flying Giant Volcanic Fireball Lights!
        if (m_city && m_city->volcano().valid) {
            const auto& vol = m_city->volcano();
            if (distanceXZ(vol.center, m_camera.position) < 950.0f) {
                const float vPulse = 0.82f + 0.18f * std::sin(m_simTime * 2.8f);
                const float eruptMul = 1.0f + 2.4f * m_volcano.eruptionIntensity;
                pushLight({
                    {vol.craterPos.x, vol.craterPos.y + 16.0f, vol.craterPos.z, 175.0f},
                    {1.00f, 0.34f, 0.05f, 75.0f * vPulse * eruptMul},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
            }
            int vFbLights = 0;
            for (const auto& fb : m_volcano.fireballs) {
                if (vFbLights >= 4) break;
                if (distanceXZ(fb.pos, m_camera.position) < 620.0f) {
                    pushLight({
                        {fb.pos.x, fb.pos.y, fb.pos.z, 72.0f},
                        {1.00f, 0.42f, 0.06f, 62.0f},
                        {0.0f, 0.0f, 0.0f, -2.0f}
                    });
                    ++vFbLights;
                }
            }
        }
        // Radiant Magenta-Ruby Glow on the Back-of-Volcano Cave Magic Gem & Colossal Molten Glow on the Giant Lava Monster!
        if (m_lavaBoss.gemActive && distanceXZ(m_lavaBoss.gemPos, m_camera.position) < 120.0f) {
            const float gPulse = 0.78f + 0.22f * std::sin(m_lavaBoss.gemSpinPhase * 2.2f);
            pushLight({
                {m_lavaBoss.gemPos.x, m_lavaBoss.gemPos.y + 1.35f, m_lavaBoss.gemPos.z, 28.0f},
                {1.00f, 0.26f, 0.68f, 32.0f * gPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        if (m_lavaBoss.active && !m_lavaBoss.defeated && distanceXZ(m_lavaBoss.pos, m_camera.position) < 620.0f) {
            const float lPulse = 0.85f + 0.15f * std::sin(m_simTime * 5.0f);
            pushLight({
                {m_lavaBoss.pos.x, m_lavaBoss.pos.y + 44.0f, m_lavaBoss.pos.z, 210.0f},
                {1.00f, 0.36f, 0.06f, 115.0f * lPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Haunted Pyramid Capstone, Inner Flamethrower Altar, Hidden Gems, Magical Mummy & Active Flamethrower Jet Lights!
        if (m_city && m_city->desertPyramid().valid) {
            const auto& dp = m_city->desertPyramid();
            if (distanceXZ(dp.pyramidCenter, m_camera.position) < 420.0f) {
                const float pPulse = 0.82f + 0.18f * std::sin(m_simTime * 3.8f);
                pushLight({
                    {dp.pyramidCenter.x, dp.pyramidCenter.y + dp.height + 1.5f, dp.pyramidCenter.z, 95.0f},
                    {0.22f, 1.00f, 0.72f, 44.0f * pPulse},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
                if (distanceXZ(dp.interiorCenter, m_camera.position) < 120.0f) {
                    const float aFlicker = 0.86f + 0.14f * std::sin(m_simTime * 9.5f);
                    pushLight({
                        {dp.flamethrowerPos.x, dp.flamethrowerPos.y + 0.9f, dp.flamethrowerPos.z, 34.0f},
                        {1.00f, 0.56f, 0.14f, 36.0f * aFlicker},
                        {0.0f, 0.0f, 0.0f, -2.0f}
                    });
                }
            }
            for (int gi = 0; gi < 4; ++gi) {
                if (!m_pyramid.gemCollected[gi] && distanceXZ(m_pyramid.gemPos[gi], m_camera.position) < 110.0f) {
                    const Vec4& gc = kPyramidGemColors[gi];
                    pushLight({
                        {m_pyramid.gemPos[gi].x, m_pyramid.gemPos[gi].y + 1.4f, m_pyramid.gemPos[gi].z, 22.0f},
                        {gc.x, gc.y, gc.z, 26.0f},
                        {0.0f, 0.0f, 0.0f, -2.0f}
                    });
                }
            }
        }
        if (m_pyramid.mummy.active && !m_pyramid.mummy.defeated && distanceXZ(m_pyramid.mummy.pos, m_camera.position) < 420.0f) {
            const auto& m = m_pyramid.mummy;
            const float mPulse = 0.84f + 0.16f * std::sin(m_simTime * 6.2f);
            pushLight({
                {m.pos.x, m.pos.y + m.scale * 1.35f, m.pos.z, clampf(28.0f + m.scale * 7.5f, 28.0f, 145.0f)},
                {0.78f, 0.24f, 1.00f, clampf(24.0f + m.scale * 4.5f, 24.0f, 88.0f) * mPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        if (m_flamethrowerLightTimer > 0.0f) {
            const Vec3 flPos = m_muzzleWorldPos + m_camera.forward * 5.2f;
            const float flFlicker = 0.82f + 0.18f * std::sin(m_simTime * 34.0f);
            pushLight({
                {flPos.x, flPos.y, flPos.z, 34.0f},
                {1.00f, 0.50f, 0.10f, 52.0f * flFlicker},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Eastern Snow Island Magic Diamond & Colossal Abominable Snow Monster Frost Glow Lights!
        if (m_snowBoss.diamondActive && distanceXZ(m_snowBoss.diamondPos, m_camera.position) < 160.0f) {
            const float dPulse = 0.84f + 0.16f * std::sin(m_snowBoss.diamondSpin * 2.4f);
            pushLight({
                {m_snowBoss.diamondPos.x, m_snowBoss.diamondPos.y + 1.5f, m_snowBoss.diamondPos.z, 48.0f},
                {0.46f, 0.92f, 1.00f, 48.0f * dPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        if (m_snowBoss.active && !m_snowBoss.defeated && distanceXZ(m_snowBoss.pos, m_camera.position) < 680.0f) {
            const float yPulse = 0.86f + 0.14f * std::sin(m_simTime * 4.8f);
            pushLight({
                {m_snowBoss.pos.x, m_snowBoss.pos.y + m_snowBoss.scale * 1.25f, m_snowBoss.pos.z, clampf(45.0f + m_snowBoss.scale * 4.5f, 45.0f, 230.0f)},
                {0.40f, 0.90f, 1.00f, 95.0f * yPulse},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Colossal Glowing Cyan Dorsal Spine Light on the 48m Ocean Kaiju Titan!
        if (m_kaiju.active && !m_kaiju.defeated && distanceXZ(m_kaiju.pos, m_camera.position) < 480.0f) {
            const float charge = 1.0f + 1.4f * clampf(m_kaiju.roarAmp, 0.0f, 1.4f) + 2.2f * m_kaiju.beamActive;
            const Vec3 kBack = m_kaiju.pos - forwardFromYaw(m_kaiju.yaw) * 4.5f + Vec3{0.0f, 34.0f, 0.0f};
            pushLight({
                {kBack.x, kBack.y, kBack.z, 125.0f},
                {0.08f, 0.88f, 1.00f, 52.0f * charge},
                {0.0f, 0.0f, 0.0f, -2.0f}
            });
        }
        // Flickering warm wall-torch lighting inside Coastal Cliff Sea Caves
        for (size_t ci = 0; ci < m_city->seaCaves().size(); ++ci) {
            const auto& sc = m_city->seaCaves()[ci];
            if (distanceXZ(sc.center, m_camera.position) < 165.0f) {
                const float flicker = 0.86f + 0.14f * std::sin(m_simTime * 7.8f + static_cast<float>(ci) * 1.9f);
                const Vec3 caveFwd = forwardFromYaw(sc.yaw);
                const Vec3 torchCore = sc.center + caveFwd * 1.5f;
                pushLight({
                    {torchCore.x, sc.floorY + 5.2f, torchCore.z, 34.0f},
                    {1.00f, 0.56f, 0.18f, 24.0f * flicker},
                    {0.0f, 0.0f, 0.0f, -2.0f}
                });
            }
        }
    }

    // Priority 4: Flashing Police & EMS Ambulance Sirens (nearest first, zero-alloc member scratch vector)
    m_lightCandidates.clear();
    for (size_t i = 0; i < m_vehicles.size(); ++i) {
        const auto& v = m_vehicles[i];
        if ((v.isPolice || v.isAmbulance) && v.sirenOn && !v.wrecked) {
            float dSq = (v.pos - m_camera.position).lengthSq();
            if (dSq < 220.0f * 220.0f) {
                m_lightCandidates.push_back({dSq, i});
            }
        }
    }
    std::sort(m_lightCandidates.begin(), m_lightCandidates.end(), [](const LightCandidate& a, const LightCandidate& b) { return a.dSq < b.dSq; });
    for (size_t k = 0; k < m_lightCandidates.size() && k < 12; ++k) {
        const Vehicle& v = m_vehicles[m_lightCandidates[k].idx];
        const bool redPhase = (std::sin(v.sirenPhase) >= 0.0f);
        const Vec3 fwd = forwardFromYaw(v.yaw);
        const float barH = v.isAmbulance ? 2.85f : (v.isBoat ? 2.75f : 1.95f);
        const float barZ = v.isAmbulance ? 1.10f : (v.isBoat ? 1.02f : 0.0f);
        const Vec3 lp = v.pos + fwd * barZ + Vec3{0.0f, barH, 0.0f};
        Vec4 lightCol{};
        if (v.isAmbulance) {
            lightCol = redPhase ? Vec4{1.0f, 0.08f, 0.06f, 18.0f} : Vec4{0.96f, 0.98f, 1.0f, 18.0f};
        } else {
            lightCol = redPhase ? Vec4{1.0f, 0.08f, 0.06f, 15.0f} : Vec4{0.10f, 0.38f, 1.0f, 16.0f};
        }
        pushLight({
            {lp.x, lp.y, lp.z, 28.0f},
            lightCol,
            {0.0f, 0.0f, 0.0f, -2.0f}
        });
    }

    // Priority 5: Vehicle Headlights (player vehicle + nearest traffic vehicles at dusk/night, fog & rain!)
    const float lampIntensity = std::max(nightFactor, std::max(gfx.fogWeatherBoost * 0.85f, gfx.rainIntensity * 0.90f));
    if (lampIntensity > 0.05f) {
        auto addHeadlights = [&](const Vehicle& v, float intensityScale) {
            const VehicleProfile& prof = getVehicleProfile(v.bodyMesh);
            Vec3 fwd = forwardFromYaw(v.yaw);
            Vec3 right = rightFromYaw(v.yaw);
            Vec3 spotDir = normalize(fwd + Vec3{0.0f, -0.14f, 0.0f});
            for (float side : {-prof.headlightHalfX, prof.headlightHalfX}) {
                Vec3 hp = v.pos + fwd * prof.headlightZ + right * side + Vec3{0.0f, prof.headlightY, 0.0f};
                pushLight({
                    {hp.x, hp.y, hp.z, 48.0f},
                    {1.0f, 0.94f, 0.80f, 24.0f * lampIntensity * intensityScale},
                    {spotDir.x, spotDir.y, spotDir.z, 0.80f}
                });
            }
        };

        if (m_activeVehicleIdx >= 0 && m_activeVehicleIdx < static_cast<int>(m_vehicles.size())) {
            const Vehicle& pv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
            if (!pv.wrecked && !pv.isBoat) {
                addHeadlights(pv, 1.15f);
            }
        }

        m_lightCandidates.clear();
        for (size_t i = 0; i < m_vehicles.size(); ++i) {
            const auto& v = m_vehicles[i];
            if (static_cast<int>(i) == m_activeVehicleIdx || v.wrecked || v.isBoat || !v.occupiedByAI) continue;
            float dSq = (v.pos - m_camera.position).lengthSq();
            if (dSq < 120.0f * 120.0f) {
                m_lightCandidates.push_back({dSq, i});
            }
        }
        std::sort(m_lightCandidates.begin(), m_lightCandidates.end(), [](const LightCandidate& a, const LightCandidate& b) { return a.dSq < b.dSq; });
        for (size_t k = 0; k < m_lightCandidates.size() && k < 6 && m_dynamicLights.size() + 2 <= MAX_DYNAMIC_LIGHTS; ++k) {
            addHeadlights(m_vehicles[m_lightCandidates[k].idx], 0.78f);
        }

        // Priority 6: Nearest City Streetlamps via coarse spatial grid, using exact world bulb pos & downward spotlight cones
        if (m_city && !m_city->streetLamps().empty() && m_dynamicLights.size() < MAX_DYNAMIC_LIGHTS) {
            const auto& lamps = m_city->streetLamps();
            m_city->queryStreetLamps(m_camera.position.x, m_camera.position.z, 195.0f, m_scratchLampIndices);
            m_lightCandidates.clear();
            for (uint32_t lampIdx : m_scratchLampIndices) {
                if (lampIdx >= lamps.size()) continue;
                float dSq = (lamps[lampIdx].pos - m_camera.position).lengthSq();
                if (dSq < 195.0f * 195.0f) {
                    m_lightCandidates.push_back({dSq, static_cast<size_t>(lampIdx)});
                }
            }
            const size_t remaining = MAX_DYNAMIC_LIGHTS - m_dynamicLights.size();
            if (m_lightCandidates.size() > remaining) {
                std::nth_element(m_lightCandidates.begin(), m_lightCandidates.begin() + static_cast<ptrdiff_t>(remaining), m_lightCandidates.end(),
                    [](const LightCandidate& a, const LightCandidate& b) { return a.dSq < b.dSq; });
                m_lightCandidates.resize(remaining);
            }
            for (const auto& c : m_lightCandidates) {
                const StreetLampInfo& lamp = lamps[c.idx];
                const Vec3& bulbPos = lamp.pos;
                pushLight({
                    {bulbPos.x, bulbPos.y, bulbPos.z, 29.0f},
                    {1.0f, 0.76f, 0.44f, 13.5f * lampIntensity},
                    {0.0f, -1.0f, 0.0f, 0.32f}
                });
            }
        }
    }

    // ---- 6. Particle Vertices ----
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

    // ---- 7. Populate HUD State ----
    m_hud.wantedLevel = m_wantedLevel;
    m_hud.wantedHeat = m_hud.evadingPolice
        ? clampf(1.0f - (m_timeSinceSeenByPolice / kEvadeDuration), 0.0f, 1.0f)
        : clampf(m_wantedHeat / 5.5f, 0.0f, 1.0f);
    m_hud.inVehicle = (m_activeVehicleIdx >= 0);
    m_hud.inBoat = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isBoat);
    m_hud.inTank = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isTank);
    m_hud.inJet    = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isJet);
    m_hud.inHeli   = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isHeli);
    m_hud.inDragon = (m_activeVehicleIdx >= 0 && m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].isDragon);
    m_hud.debugFlyMode  = m_debugFlyMode;
    m_hud.debugFlySpeed = m_debugFlySpeed;
    m_hud.speedKmh = (m_activeVehicleIdx >= 0)
        ? (std::abs(m_vehicles[static_cast<size_t>(m_activeVehicleIdx)].speed) * 3.6f)
        : (m_activeRideType >= 0 ? (m_rideSpeedMs * 3.6f)
                                 : (m_debugFlyMode ? (m_playerVel.length() * 3.6f)
                                                   : (std::sqrt(m_playerVel.x * m_playerVel.x + m_playerVel.z * m_playerVel.z) * 3.6f)));
    {
        float gH = m_city ? std::max(0.0f, m_city->getGroundHeight(m_playerPos.x, m_playerPos.z)) : 0.0f;
        m_hud.altitudeM = std::max(0.0f, m_playerPos.y - gH);
    }
    if (m_hud.inTank) {
        const Vehicle& tv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_hud.vehicleWeaponReady = clampf(1.0f - tv.cannonCooldown / 1.65f, 0.0f, 1.0f);
    } else if (m_hud.inDragon) {
        const Vehicle& dv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_hud.vehicleWeaponReady = clampf(1.0f - dv.cannonCooldown / 0.28f, 0.0f, 1.0f);
    } else if (m_hud.inJet) {
        const Vehicle& jv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_hud.vehicleWeaponReady = clampf(1.0f - jv.cannonCooldown / 0.36f, 0.0f, 1.0f);
    } else if (m_hud.inHeli) {
        const Vehicle& hv = m_vehicles[static_cast<size_t>(m_activeVehicleIdx)];
        m_hud.vehicleWeaponReady = clampf(1.0f - hv.cannonCooldown / 0.44f, 0.0f, 1.0f);
    } else {
        m_hud.vehicleWeaponReady = 1.0f;
    }
    m_hud.buildingsDestroyed = m_buildingsDestroyed;
    m_hud.propsDestroyed     = m_propsDestroyed;
    m_hud.weapon = m_weapon;
    m_hud.ammoInMag = m_magAmmo[static_cast<int>(m_weapon)];
    m_hud.ammoReserve = m_reserveAmmo[static_cast<int>(m_weapon)];
    m_hud.reloading = (m_reloadTimer > 0.0f);
    m_hud.activeTrafficCount = activeTraffic;
    m_hud.activePedCount = activePeds;
    m_hud.activePoliceCount = activePolice;
    m_hud.cash = m_playerCash;
    m_hud.robbingActive = (m_activeRobberyStoreIdx >= 0);
    m_hud.robberyProgress = clampf(m_robberyProgress, 0.0f, 1.0f);
    m_hud.robberyTargetName = (m_activeRobberyStoreIdx >= 0 && m_city && m_activeRobberyStoreIdx < static_cast<int>(m_city->stores().size()))
        ? m_city->stores()[static_cast<size_t>(m_activeRobberyStoreIdx)].name
        : std::string{};
    m_hud.playerPos = m_playerPos;
    m_hud.playerYaw = m_playerYaw;

    // ---- 7b. Populate Opt-In Mini-Game & Interactive Casino HUD Fields ----
    if (m_deliveryActive && m_city &&
        m_deliveryDropIdx >= 0 && m_deliveryDropIdx < static_cast<int>(m_deliveryRoute.size())) {
        const auto& drops = m_city->deliveryDepot().dropPoints;
        const int dIdx = m_deliveryRoute[static_cast<size_t>(m_deliveryDropIdx)];
        if (dIdx >= 0 && dIdx < static_cast<int>(drops.size())) {
            const auto& drop = drops[static_cast<size_t>(dIdx)];
            m_hud.miniGameType = 1;
            m_hud.miniGameTitle = "EXPRESS DELIVERY RUN";
            m_hud.miniGameObjective = "DROP AT " + drop.label + "  |  [X] CANCEL";
            m_hud.miniGameTimerSec = m_deliveryTimer;
            m_hud.miniGameDistM = distanceXZ(m_playerPos, drop.pos);
            m_hud.miniGameCompleted = m_deliveryDropIdx;
            m_hud.miniGameTotal = m_deliveryTotalDrops;
            m_hud.miniGameEarnings = m_deliveryEarnings;
        }
    } else if (m_zooRescueActive) {
        float nearestDist = 9999.0f;
        std::string nearestLabel;
        for (const auto& ea : m_escapedAnimals) {
            if (ea.captured) continue;
            const float d = distanceXZ(m_playerPos, ea.pos);
            if (d < nearestDist) {
                nearestDist = d;
                nearestLabel = ea.label;
            }
        }
        m_hud.miniGameType = 2;
        m_hud.miniGameTitle = "ESCAPED ZOO ANIMAL RESCUE";
        m_hud.miniGameObjective = nearestLabel.empty()
            ? "CAPTURE ESCAPED ANIMALS  |  [X] CANCEL"
            : ("NEAREST: " + nearestLabel + "  ([E] NET / TRANQ)  |  [X] CANCEL");
        m_hud.miniGameTimerSec = m_zooRescueTimer;
        m_hud.miniGameDistM = nearestLabel.empty() ? 0.0f : nearestDist;
        m_hud.miniGameCompleted = m_zooRescueCaptured;
        m_hud.miniGameTotal = static_cast<int>(m_escapedAnimals.size());
        m_hud.miniGameEarnings = m_zooRescueEarnings;
    } else {
        m_hud.miniGameType = 0;
        m_hud.miniGameTitle.clear();
        m_hud.miniGameObjective.clear();
        m_hud.miniGameTimerSec = 0.0f;
        m_hud.miniGameDistM = 0.0f;
        m_hud.miniGameCompleted = 0;
        m_hud.miniGameTotal = 0;
        m_hud.miniGameEarnings = 0;
    }

    m_hud.casinoGameType = m_casinoActiveGame;
    m_hud.casinoBet = m_casinoBet;
    m_hud.casinoLastPayout = m_casinoLastPayout;
    m_hud.casinoPhase = m_casinoPhase;
    m_hud.casinoStatus = m_casinoStatus;
    m_hud.slotReels[0] = m_slotReels[0];
    m_hud.slotReels[1] = m_slotReels[1];
    m_hud.slotReels[2] = m_slotReels[2];
    m_hud.slotSpinTimer = m_slotSpinTimer;
    if (m_casinoActiveGame == 2) {
        const bool hideHole = (m_casinoPhase == 1);
        m_hud.bjPlayerCards = bjFormatHand(m_bjPlayerHand, false);
        m_hud.bjDealerCards = bjFormatHand(m_bjDealerHand, hideHole);
        m_hud.bjPlayerScore = bjScore(m_bjPlayerHand);
        if (hideHole && !m_bjDealerHand.empty()) {
            m_hud.bjDealerScore = bjScore(std::vector<int>{m_bjDealerHand[0]});
        } else {
            m_hud.bjDealerScore = bjScore(m_bjDealerHand);
        }
        m_hud.bjCanDouble = (m_casinoPhase == 1 && m_bjPlayerHand.size() == 2 && m_playerCash >= m_casinoBet);
    } else {
        m_hud.bjPlayerCards.clear();
        m_hud.bjDealerCards.clear();
        m_hud.bjPlayerScore = 0;
        m_hud.bjDealerScore = 0;
        m_hud.bjCanDouble = false;
    }
    m_hud.rouletteBetChoice = m_rouletteBetChoice;
    m_hud.rouletteResultNum = m_rouletteResultNum;
    m_hud.rouletteResultColor = rouletteNumberColor(m_rouletteResultNum);
    m_hud.rouletteSpinTimer = m_rouletteSpinTimer;
}

} // namespace gtip
