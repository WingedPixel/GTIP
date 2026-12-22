#pragma once
#include "math.h"
#include <cstdint>
#include <vector>
#include <string>

namespace gtip {

// Standard PBR vertex used across all procedural 3D meshes
struct Vertex {
    Vec3 pos;
    Vec3 normal;
    Vec4 tangent;   // xyz = tangent, w = handedness
    Vec2 uv;
    Vec4 color;     // rgb = per-vertex tint, a = ambient occlusion
};

enum class MeshID : uint32_t {
    GroundQuad = 0,
    RoadSegment,
    SidewalkBlock,
    SkyscraperTower,
    SkyscraperGlass,
    MidriseBuilding,
    VillaBuilding,
    WarehouseBuilding,
    BridgeDeck,
    PierWood,
    StreetLamp,
    TrafficLight,
    TreeTrunk,
    TreeCanopy,
    CrateProp,
    SportsCarBody,
    SedanBody,
    PoliceCarBody,
    CarWheel,
    SpeedBoatHull,
    PatrolBoatHull,
    CharacterBody,
    WeaponRifle,
    WaterGrid,
    Count
};

enum class MaterialType : uint32_t {
    Asphalt = 0,
    Concrete = 1,
    GlassFacade = 2,
    BrickFacade = 3,
    MetalPainted = 4,
    CarPaint = 5,
    WoodPier = 6,
    Foliage = 7,
    SkinCloth = 8,
    EmissiveNeon = 9,
    ChromeMetal = 10,
    TerrainGrass = 11
};

struct RenderInstance {
    Mat4 model;
    Mat4 prevModel;
    Vec4 albedoTint{1.0f, 1.0f, 1.0f, 1.0f}; // rgb tint, a = roughness override (<0 uses default)
    Vec4 pbrParams{0.5f, 0.0f, 0.0f, 0.0f};  // x=roughness, y=metallic, z=emissive, w=materialType
    MeshID mesh = MeshID::GroundQuad;
    bool castShadow = true;
};

struct DynamicLight {
    Vec4 posRadius;      // xyz = world pos, w = radius
    Vec4 colorIntensity; // rgb = linear color, w = intensity
    Vec4 dirCone;        // xyz = spot dir (0 if point light), w = cosHalfAngle (<= -1 if point)
};

struct ParticleVertex {
    Vec3 pos;
    float size;
    Vec4 color; // rgba HDR color
    float type; // 0=soft smoke/spray, 1=bright spark/muzzle/tracer, 2=siren glow
    float pad[3];
};

struct CameraState {
    Vec3 position{0.0f, 5.0f, 20.0f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    float fovY = 62.0f * DEG2RAD;
    float nearZ = 0.15f;
    float farZ = 2200.0f;
    float yaw = 0.0f;
    float pitch = -0.15f;
    bool firstPerson = false;
};

struct GraphicsSettings {
    bool enableDynamicGI = true;
    bool enableCSM = true;
    bool enableSSSS = true;
    bool enableSSAO = true;
    bool enableSSR = true;
    bool enableTAA = true;
    bool enableVolumetricClouds = true;
    bool enableVolumetricFog = true;
    bool enableWater = true;
    bool enableLensFlare = true;
    bool enableAutoExposure = true;
    bool showDebugOverlay = true;
    float timeOfDay = 16.75f; // Golden hour default (0..24)
    bool autoCycleTime = true;
    float cloudCoverage = 0.52f;
    float fogDensity = 0.0011f;
    float exposureBias = 0.0f;
};

enum class WeaponType : uint32_t {
    Pistol = 0,
    AssaultRifle = 1,
    Shotgun = 2
};

struct MinimapBlip {
    float worldX = 0.0f;
    float worldZ = 0.0f;
    uint32_t kind = 0; // 0=civilian car, 1=police car, 2=boat, 3=police boat, 4=pedestrian
};

struct HUDState {
    float health = 100.0f;
    float maxHealth = 100.0f;
    float armor = 100.0f;
    int wantedLevel = 0;          // 0..5
    float wantedHeat = 0.0f;      // 0..1 progress or evade timer
    bool evadingPolice = false;
    bool inVehicle = false;
    bool inBoat = false;
    float speedKmh = 0.0f;
    WeaponType weapon = WeaponType::AssaultRifle;
    int ammoInMag = 30;
    int ammoReserve = 240;
    bool reloading = false;
    bool aiming = false;
    float hitMarkerTimer = 0.0f;
    float damageFlashTimer = 0.0f;
    float fps = 60.0f;
    float frameMs = 16.6f;
    float exposureEV = 0.0f;
    int activeTrafficCount = 0;
    int activePedCount = 0;
    int activePoliceCount = 0;
    int score = 0;
    Vec3 playerPos{};
    float playerYaw = 0.0f;
    std::string statusBanner;
    std::string interactPrompt;
    std::vector<MinimapBlip> blips;
};

} // namespace gtip
