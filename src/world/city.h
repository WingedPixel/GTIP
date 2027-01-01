// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../core/math.h"
#include "../core/types.h"
#include "../renderer/gpu_types.h"
#include <vector>
#include <string>
#include <cstdint>

namespace gtip {

enum class DistrictType : uint8_t {
    Ocean = 0,
    Downtown,
    Midtown,
    HarborMarina,
    IndustrialDocks,
    ResidentialHills,
    BeachCoast,
    CentralPark,
    Zoo,
    PineForest,
    AmusementPark,
    Graveyard,
    Hospital
};

enum class AnimalSpecies : uint8_t {
    Elephant = 0,
    Giraffe = 1,
    Lion = 2,
    Bear = 3,
    Zebra = 4,
    Penguin = 5,
    Deer = 6,
    Dog = 7,
    Cat = 8,
    Sloth = 9,
    DinoTRex = 10,
    DinoTriceratops = 11,
    DinoBrachiosaurus = 12,
    Tiger = 13
};

struct AnimalSpawn {
    AnimalSpecies species = AnimalSpecies::Zebra;
    Vec3 pos;
    Vec3 homePos;
    float roamRadius = 14.0f;
    float scale = 1.0f;
    float yaw = 0.0f;
};

struct SquirrelSpawn {
    Vec3 treePos;
    float trunkRadius = 0.34f;
    float trunkHeight = 4.5f;
    float branchRadius = 2.0f;
    uint8_t colorVariant = 0; // 0=red-russet, 1=eastern gray, 2=cinnamon fox squirrel
};

struct BeeHiveSpawn {
    Vec3 pos;      // Branch attachment point (hive hangs down 0.8m below this!)
    Vec3 treePos;
    float scale = 1.0f;
};

struct PoliceStationInfo {
    bool valid = false;
    Vec3 center{-108.0f, 2.4f, 108.0f};
    Vec3 doorPos{-108.0f, 2.4f, 125.0f};
    Vec3 helipadPos{-108.0f, 18.0f, 107.5f};
    float facingYaw = 0.0f;
    float halfW = 18.0f;
    float halfD = 14.0f;
    float padY = 2.4f;
    int32_t destructibleIdx = -1;
    std::vector<Vec3> cruiserSpawns;
};

struct AmusementParkInfo {
    bool valid = false;
    Vec3 center{-256.0f, 2.6f, 526.0f};
    float padY = 2.6f;
    // Giant Ferris Wheel
    Vec3 ferrisCenter{-206.0f, 2.6f, 548.0f};
    float ferrisAxleY = 23.1f;
    float ferrisRadius = 16.5f;
    float ferrisYaw = 0.0f;
    // Spinning Grand Carousel
    Vec3 carouselCenter{-298.0f, 2.6f, 514.0f};
    float carouselRadius = 6.6f;
    // Sky-Drop Freefall Tower
    Vec3 dropTowerCenter{-328.0f, 2.6f, 554.0f};
    // Oceanfront Cyclone Roller Coaster closed 3D spline points
    std::vector<Vec3> coasterTrack;
};

struct HospitalInfo {
    bool valid = false;
    Vec3 center{36.0f, 2.4f, -180.0f};
    Vec3 doorPos{36.0f, 2.4f, -162.0f};
    Vec3 ambulanceBayPos{36.0f, 2.4f, -158.0f};
    float facingYaw = 0.0f;
    float halfW = 19.0f;
    float halfD = 14.0f;
    float padY = 2.4f;
    int32_t destructibleIdx = -1;
    std::vector<Vec3> ambulanceSpawns;
};

struct GraveyardInfo {
    bool valid = false;
    Vec3 center{-318.0f, 4.0f, -280.0f};
    Vec3 gatePos{-318.0f, 4.0f, -242.0f};
    float halfW = 46.0f;
    float halfD = 38.0f;
    float padY = 4.0f;
    std::vector<Vec3> visitorSpawns;
    std::vector<Vec3> tombstonePositions;
};

struct BeachBarInfo {
    bool valid = false;
    Vec3 center{380.0f, 3.2f, 578.0f};
    Vec3 doorPos{380.0f, 3.2f, 586.0f};
    Vec3 barCounterPos{380.0f, 3.2f, 577.0f};
    float facingYaw = 0.0f;
    float padY = 3.2f;
};

struct HotelCasinoInfo {
    bool valid = false;
    Vec3 center{-36.0f, 2.4f, -182.0f};
    Vec3 doorPos{-36.0f, 2.4f, -166.0f};
    Vec3 slotPos{-46.5f, 2.4f, -182.0f};
    Vec3 blackjackPos{-36.0f, 2.4f, -185.0f};
    Vec3 roulettePos{-25.5f, 2.4f, -182.0f};
    float facingYaw = 0.0f;
    float halfW = 20.0f;
    float halfD = 15.0f;
    float padY = 2.4f;
    int32_t destructibleIdx = -1;
    std::vector<Vec3> guestSpawns;
};

struct DeliveryDropPoint {
    Vec3 pos;
    std::string label;
};

struct DeliveryDepotInfo {
    bool valid = false;
    Vec3 kioskPos{24.0f, 2.4f, 16.0f};
    Vec3 vanSpawnPos{18.0f, 2.4f, 20.0f};
    float vanYaw = 0.0f;
    std::vector<DeliveryDropPoint> dropPoints;
};

struct ZooRangerInfo {
    bool valid = false;
    Vec3 kioskPos{244.0f, 2.4f, -84.0f};
    Vec3 suvSpawnPos{262.0f, 2.4f, -82.0f};
    float suvYaw = 0.0f;
    std::vector<Vec3> escapePoints;
};

struct SeaCaveInfo {
    Vec3 center;
    Vec3 mouthPos;
    float floorY = 1.6f;
    float yaw = 0.0f;
    float halfW = 12.0f;
    float halfD = 13.0f;
};

struct DragonCaveInfo {
    bool valid = false;
    Vec3 center;
    Vec3 mouthPos;
    Vec3 dragonSpawnPos;
    float floorY = 6.0f;
    float yaw = 0.0f;
    float halfW = 17.0f;
    float halfD = 17.0f;
};

struct CoralReefZone {
    Vec3 center;
    float radius = 14.0f;
    float floorY = -2.4f;
};

struct UndergroundBaseInfo {
    bool valid = false;
    Vec3 elevatorPos{-126.0f, 12.0f, -72.0f}; // Surface Park Elevator Pavilion center
    Vec3 baseCenter{-144.0f, -14.5f, -72.0f}; // Underground Secret Command Base center
    float surfaceY = 12.0f;
    float baseFloorY = -14.5f;
    float halfW = 27.0f;
    float halfD = 22.0f;
    float ceilingH = 10.2f;
};

struct SchoolInfo {
    bool valid = false;
    Vec3 center{-108.0f, 2.4f, -182.0f};
    Vec3 doorPos{-108.0f, 2.4f, -166.0f};
    Vec3 courtyardPos{-108.0f, 2.4f, -160.0f};
    float padY = 2.4f;
    float halfW = 19.0f;
    float halfD = 13.0f;
    int32_t destructibleIdx = -1;
    std::vector<Vec3> kidSpawns;
};

struct HouseInfo {
    Vec3 center;
    Vec3 doorPos;
    float floorY = 2.4f;
    float halfW = 7.0f;
    float halfD = 7.0f;
    float yaw = 0.0f;
};

struct BeachSpot {
    Vec3 umbrellaPos;
    Vec3 swimPos;       // Shallow ocean play/swim spot nearby!
    float yaw = 0.0f;
    Vec3 color{0.95f, 0.28f, 0.24f};
    bool hasUmbrella = true;
};

struct BuildingInteriorBox {
    Vec3 center;
    float floorY = 2.4f;
    float floorTopY = 2.4f;
    float roofY = 12.0f;
    float halfW = 8.0f;
    float halfD = 8.0f;
    float maxRadius = 12.0f;
    float cosYaw = 1.0f;
    float sinYaw = 0.0f;
};

struct VolcanoInfo {
    bool valid = false;
    Vec3 center{};       // Offshore volcanic island center (45, 0, -892)
    Vec3 craterPos{};    // Molten summit caldera magma vent (45, 92, -892)
    Vec3 caveCenter{};   // Back (North) Volcano Cave interior center (45, 1.85, -956)
    Vec3 caveMouthPos{}; // Back (North) Volcano Cave mouth opening onto black-sand shore (45, 1.85, -969)
    Vec3 gemPos{};       // Levitating Volcanic Magic Gem inside the back cave (45, 1.97, -951.5)
    float caveYaw = 3.14159265f;
    float islandRadius = 92.0f;
    float rimHeight = 114.0f;
    float craterRadius = 21.0f;
};

struct DesertPyramidInfo {
    bool valid = false;
    Vec3 islandCenter{-892.0f, 0.0f, 120.0f};   // Offshore Western Desert Island center
    Vec3 pyramidCenter{-892.0f, 6.2f, 120.0f};  // Monumental Haunted Pyramid center
    Vec3 doorPos{-874.2f, 6.32f, 120.0f};       // East-facing sealed ancient stone doorway threshold
    Vec3 interiorCenter{-892.0f, 6.32f, 120.0f};// Hollow inner burial chamber center
    Vec3 flamethrowerPos{-892.0f, 7.65f, 120.0f};// Ancient altar Flamethrower pickup inside the pyramid
    float floorY = 6.32f;
    float pyramidYaw = 1.57079633f;             // +PI/2: local +Z doorway faces East (+X) toward main city!
    float halfW = 18.0f;
    float halfD = 18.0f;
    float height = 26.0f;
    float islandRadius = 88.0f;
    float doorHalfW = 2.2f;
    float doorHeight = 4.6f;
    Vec3 gemPositions[4]{};
    std::string gemNames[4];
};

struct SnowIslandInfo {
    bool valid = false;
    Vec3 islandCenter{1015.0f, 0.0f, 95.0f};   // Larger offshore Eastern Snow & Ice Island center
    Vec3 caveCenter{1015.0f, 7.6f, 95.0f};     // Large Icy Cave center in the middle of the Snow Island
    Vec3 caveMouthPos{993.0f, 7.6f, 95.0f};    // West-facing arched glacial cavern entrance (-X toward city!)
    Vec3 diamondPos{1007.0f, 8.2f, 95.0f};     // Sparkling Magic Diamond inside the Icy Cave
    Vec3 frozenYetiPos{1022.0f, 7.72f, 95.0f}; // Frozen Abominable Snow Monster encased in ice at back of cave
    float floorY = 7.72f;
    float caveYaw = -1.57079633f;              // -PI/2: local +Z cave mouth faces West (-X) toward the city!
    float halfW = 21.0f;                       // 42m wide monumental icy cavern
    float halfD = 22.0f;                       // 44m deep icy cavern
    float height = 24.0f;                      // 24m tall vaulted glacial cavern
    float islandRadius = 138.0f;               // Larger than the 86m Western Desert Island!
};

struct RainforestIslandInfo {
    bool valid = false;
    Vec3 islandCenter{120.0f, 0.0f, 985.0f};   // Big Southern Rainforest Island ("Emerald Monsoon Isle", 304m diameter!)
    Vec3 palaceCenter{120.0f, 8.4f, 992.0f};   // Monumental Walk-In Jungle Palace center
    Vec3 doorPos{120.0f, 8.54f, 973.0f};       // North-facing ornate sealed Jungle Palace doorway (-Z toward city!)
    Vec3 interiorCenter{120.0f, 8.54f, 992.0f};// Grand vaulted emerald-gold throne hall
    Vec3 kingTigerPos{120.0f, 8.54f, 1002.0f}; // Giant Pink King Tiger resting on the royal throne dais inside
    float floorY = 8.54f;
    float palaceYaw = 3.14159265f;             // PI: local +Z doorway faces North (-Z) toward city & landing beach!
    float halfW = 19.0f;                       // 38m wide Jungle Palace
    float halfD = 19.0f;                       // 38m deep Jungle Palace
    float height = 22.0f;                      // 22m tall tiered jungle temple roof
    float islandRadius = 152.0f;               // Biggest offshore island (304m wide!)
    float doorHalfW = 2.7f;
    float doorHeight = 6.2f;
    int32_t doorColliderIdx = -1;              // Disabled cleanly once 4 Glowing Leaves unlock the palace door!
    Vec3 leafPositions[4]{};
    std::string leafNames[4];
    std::vector<Vec3> guardianTigerSpawns;
};

struct RadioTowerInfo {
    bool valid = false;
    Vec3 basePos{-228.0f, 18.0f, -445.0f};   // Tall Radio Tower in Whispering Pines Forest
    Vec3 ladderPos{-228.0f, 18.0f, -441.8f}; // Climbable steel ladder on South (+Z) face
    Vec3 deckPos{-228.0f, 47.0f, -445.0f};   // Walkable railed observation deck at top of tower
    Vec3 dishPos{-228.0f, 47.4f, -446.6f};   // Interactive Satellite Dish on top deck
    float deckY = 47.0f;
    float deckHalfW = 3.8f;
    float towerHeight = 32.0f;
};

struct RainbowCloudCityInfo {
    bool  valid = false;
    Vec3  templePos{-560.0f, 12.0f, 386.0f};        // Small Rainbow Temple in the Southwest Meadow Field
    Vec3  gemPos{-560.0f, 14.25f, 386.0f};          // Spinning Rainbow Magic Gem inside the temple
    Vec3  teleporterPos{-560.0f, 12.15f, 400.0f};   // Rainbow Bridge base / Sky Teleporter pad right at (-560, 400)
    Vec3  cloudCityCenter{-560.0f, 620.0f, 476.0f}; // Floating Cloud City high in the unreachable sky realm (y = 620m)
    Vec3  cloudReturnPadPos{-560.0f, 620.0f, 438.0f}; // Rainbow arrival/return portal on the Floating Cloud City edge
    float cloudDeckY = 620.0f;
    float cloudCityRadius = 46.0f;
    Vec3  pegasusSpawns[4]{};
};

struct CatTempleInfo {
    bool  valid = false;
    Vec3  templePos{-532.0f, 12.0f, 386.0f};        // Cat Temple right beside the Rainbow Temple (-560, 386)!
    Vec3  portalPos{-532.0f, 13.8f, 386.0f};        // Glowing Cat Portal Altar inside the Cat Temple
    Vec3  chamberCenter{-532.0f, -48.0f, 386.0f};   // Deep Underground Evil Kitten Chamber (y = -48m!)
    Vec3  returnPortalPos{-532.0f, -47.84f, 402.0f};// Violet Return Portal back up to the Cat Temple
    float surfaceY = 12.0f;
    float floorY   = -48.0f;
    float halfW    = 21.0f;
    float halfD    = 21.0f;
    float ceilingH = 10.5f;
};

struct DinoBreakoutKioskInfo {
    bool valid = false;
    Vec3 kioskPos{-14.8f, 12.0f, -561.5f};          // Emergency Dino Containment Terminal right outside Dino Zoo South Archway!
    std::vector<Vec3> escapePoints;                 // Breakout stampede starting spots across Forest, Suburbs & North City
};

struct DinoIslandInfo {
    bool valid = false;
    Vec3 islandCenter{308.0f, 0.0f, -896.0f};       // Lush Prehistoric Jungle Island ("Dinosaur Island") right near Volcano Island!
    Vec3 skullPos{308.0f, 7.4f, -896.0f};           // Giant Fossilized Dino Skull Altar in the center of Dinosaur Island
    Vec3 skeletalDinoSpawnPos{308.0f, 7.4f, -882.0f}; // Where the friendly rideable Giant Skeletal Dino awakens!
    float islandRadius = 132.0f;
    Vec3 bonePositions[6]{};
    std::string boneNames[6];
};

struct EnterableBuildingInfo {
    uint32_t id = 0;
    std::string name;
    Vec3 center;      // Ground center of building
    Vec3 doorPos;     // Center of walkable front doorway
    Vec3 vaultPos;    // Interior vault / counter position
    float facingYaw = 0.0f;
    float interiorHalfW = 9.0f;
    float interiorHalfD = 9.0f;
    float floorY = 2.6f;
    int guardCount = 4;
};

enum class StoreType : uint8_t {
    Bank = 0,
    JewelryStore = 1,
    GeneralStore = 2
};

struct StoreLocation {
    uint32_t id = 0;
    std::string name;
    StoreType type = StoreType::GeneralStore;
    Vec3 buildingPos;
    Vec3 entrancePos;   // Clear sidewalk trigger spot in front of doors
    Vec3 alarmPos;      // Flashing red alarm beacon mount above storefront
    float facingYaw = 0.0f;
    int maxLoot = 15000;
    int wantedStarsOnRob = 3;
};

struct AutomaticDoorInfo {
    Vec3 center{};                  // World center of doorway bottom threshold at door centerline Z
    float yaw = 0.0f;               // Building facingYaw (+Z outward normal, +X slide axis)
    float halfWidth = 2.0f;         // Half of doorway clear opening width (each leaf width = halfWidth)
    float height = 3.2f;            // Exact doorway opening height (floorTopY -> doorTopY)
    float thickness = 0.11f;        // Sliding glass leaf thickness
    float sensorOffsetZ = 0.35f;    // Distance from door centerline to exterior facade lintel
    Vec3 frameColor{0.82f, 0.85f, 0.88f};
    int32_t destructibleIdx = -1;   // Linked DestructibleBuilding index (-1 if indestructible)
    uint8_t style = 0;              // 0=Store/Midrise, 1=Bank/Vault/OfficeTower, 2=Hotel/GlassTower, 3=Hospital, 4=Police/School, 5=WarehouseBay, 6=Residential
};

struct TrafficSignalMount {
    int nodeIndex = 0;
    Vec3 redBulbPos;
    Vec3 yellowBulbPos;
    Vec3 greenBulbPos;
    bool controlsXAxis = true; // true = faces drivers traveling along X, false = along Z
};

struct BuildingCollider {
    AABB box;
    DistrictType district = DistrictType::Downtown;
    bool isPier = false;
    bool disabled = false;
    // Optional oriented bounding box (OBB) for crisp rotated walk-in 5-wall building interiors!
    bool isOriented = false;
    Vec2 centerXZ{};
    Vec2 halfXZ{};
    float cosYaw = 1.0f;
    float sinYaw = 0.0f;
};

struct DestructibleBuilding {
    uint32_t staticInstanceIdx = 0;
    int32_t  plinthInstanceIdx = -1;
    std::vector<uint32_t> attachedInstanceIndices; // Lighted neon signs, rooftop beacons, lamps & interior props destroyed with building!
    int32_t  colliderIdx = -1;
    int32_t  colliderCount = 1; // Split walk-in perimeter + lintel + interior fixture colliders!
    Vec3     center{};
    Vec3     scale{20.0f, 30.0f, 20.0f};
    float    yaw = 0.0f;
    MeshID   mesh = MeshID::MidriseBuilding;
    Vec4     baseTint{1.0f, 1.0f, 1.0f, 1.0f};
    MaterialType material = MaterialType::GlassFacade;
    float    health = 250.0f;
    float    maxHealth = 250.0f;
    int      pointValue = 2000;
    uint8_t  state = 0; // 0=intact, 1=collapsing, 2=destroyed
    float    collapseProgress = 0.0f;
    float    collapseTiltYaw = 0.0f;
    float    damageFlash = 0.0f;
    float    smokeTimer = 0.0f;
};

struct DestructibleProp {
    uint32_t staticInstanceIdx = 0;
    int32_t  secondaryInstanceIdx = -1; // e.g., TreeCanopy / PalmFronds paired with trunk
    int32_t  trafficSignalIdx = -1;     // base index into m_trafficSignals (2 consecutive mounts per gantry)
    int32_t  colliderIdx = -1;          // solid collider disabled when tree/crate is destroyed!
    Vec3     worldPos{};
    Mat4     baseModel;
    Mat4     secondaryBaseModel;
    Vec4     baseTint{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4     secondaryTint{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4     pbrParams{0.5f, 0.0f, 0.0f, 0.0f};
    Vec4     secondaryPbrParams{0.5f, 0.0f, 0.0f, 0.0f};
    MeshID   mesh = MeshID::TrafficLight;
    MeshID   secondaryMesh = MeshID::TreeCanopy;
    float    radius = 0.65f;
    float    height = 3.0f;
    float    health = 35.0f;
    int      pointValue = 100;
    bool     destroyed = false;
};

struct RoadNode {
    Vec2 pos;          // XZ intersection or curve waypoint center
    int neighbors[4] = {-1, -1, -1, -1}; // Grid: +X,-X,+Z,-Z; Winding: up to 4 connected nodes
    bool hasTrafficLight = true;
    bool isGridNode = true;
    float roadHalfWidth = 8.0f;
    float lightPhaseOffset = 0.0f;
};

struct RoadEdge {
    int u = -1;
    int v = -1;
    float halfWidth = 8.0f;
    bool isGrid = true;
    bool hasSidewalks = true;
};

struct DirtTrailSegment {
    Vec2 a;
    Vec2 b;
    float halfWidth = 2.6f;
};

struct StreetLampInfo {
    Vec3 pos;
    float yaw = 0.0f;
};

struct DockSpawn {
    Vec3 boatPos;
    float boatYaw = 0.0f;
    Vec3 dockStandingPos;
};

class CityWorld {
public:
    static constexpr float CITY_HALF_EXTENT = 880.0f;
    static constexpr float BLOCK_SIZE = 72.0f;
    static constexpr float ROAD_WIDTH = 16.0f;
    static constexpr float SIDEWALK_WIDTH = 3.5f;
    static constexpr float WATER_LEVEL = 0.0f;
    static constexpr float GROUND_LEVEL = 2.4f;

    // Dynamically tessellated CDLOD Quadtree Heightmap Terrain constants
    static constexpr int   HEIGHTMAP_RES = 4096;   // 0.586m / texel across 2400m world!
    static constexpr float TERRAIN_MIN   = -1200.0f;
    static constexpr float TERRAIN_SPAN  = 2400.0f;
    static constexpr int   QUADTREE_MAX_LEVEL = 7;

    struct BuildingPad {
        float cx = 0.0f;
        float cz = 0.0f;
        float halfW = 10.0f;
        float halfD = 10.0f;
        float yaw = 0.0f;
        float targetY = GROUND_LEVEL;
        float skirtMargin = 6.0f;
        float biomeValue = 0.46f; // 0.46 = urban paved terrace, 0.74 = park/hillside lawn, 1.00 = dirt trail
    };

    void generate(uint32_t seed = 2026);
    const std::string& lastProfileSummary() const { return m_lastProfileSummary; }

    // Terrain, bridge & water queries
    bool isWater(float x, float z) const;
    float getGroundHeight(float x, float z) const;   // > 0 on land, < 0 seabed
    Vec3  getGroundNormal(float x, float z) const;   // Smooth analytical surface normal from heightmap
    float getWaterDepth(float x, float z) const;     // > 0 in water, 0 on land
    DistrictType getDistrict(float x, float z) const;

    // Twin Coastal Arch Bridge elevated roadway queries (leaves channel water open below for boats/swimmers!)
    bool sampleBridgeSurface(float x, float z, float& outY, Vec3* outNormal = nullptr) const;
    bool sampleSupportSurface(float x, float z, float currentY, float& outY, Vec3* outNormal = nullptr, bool* outOnBridge = nullptr) const;

    // Dynamic CDLOD Quadtree node selection (screen-space geometric error + building footprint + road edge aware!)
    void selectTerrainNodes(
        const Vec3& camPos,
        const Mat4& viewProj,
        float viewportHeightPx,
        float fovYRad,
        bool frustumCull,
        int maxLodCap,
        std::vector<GpuTerrainNode>& outNodes) const;

    // GPU heightmap RGBA16F data: R=height, G=normal.x, B=normal.z, A=biomeMask (0=seabed, 0.33=sand, 0.66=urban, 1.0=grass)
    const std::vector<uint16_t>& terrainHeightmapRgba16f() const { return m_heightmapGpuRgba16f; }
    void releaseGpuHeightmapCpuCopy();
    uint32_t carvedPadCount() const { return static_cast<uint32_t>(m_carvedPads.size()); }

    // Fast spatial queries (zero full-city brute-force scans!)
    void queryDestructibleProps(float x, float z, float radius, std::vector<uint32_t>& outIndices) const;
    void queryStaticDecals(float x, float z, float radius, std::vector<uint32_t>& outIndices) const;
    void queryStreetLamps(float x, float z, float radius, std::vector<uint32_t>& outIndices) const;
    void queryTrafficSignals(float x, float z, float radius, std::vector<uint32_t>& outIndices) const;
    const std::vector<AABB>& pierBoxes() const { return m_pierBoxes; }
    bool isUnderRoofOrBridge(float x, float y, float z) const;

    // Static instance dirty tracking for persistent DEVICE_LOCAL GPU SSBO patching
    void markStaticInstanceDirty(uint32_t idx);
    bool consumeDirtyStaticInstances(std::vector<uint32_t>& outIndices) const;
    uint64_t staticInstancesGeneration() const { return m_staticGeneration; }

    // Collision & Raycasting
    bool resolveCircleCollision(Vec2& posXZ, float radius, float entityY, float entityHeight, Vec2* outNormal = nullptr) const;
    bool raycastBuildings(const Vec3& origin, const Vec3& dir, float maxDist, float& outHitDist, Vec3& outNormal) const;
    bool isOnRoad(float x, float z) const;
    bool isOnSidewalk(float x, float z) const;
    bool isOnDirtTrail(float x, float z) const;
    bool isInDowntownGrid(float x, float z) const;

    // Traffic signals:
    // getTrafficPhase: 0 = X Green / Z Red, 1 = X Yellow / Z Red, 2 = X Red / Z Green, 3 = X Red / Z Yellow
    int getTrafficPhase(int nodeIdx, float simTime) const;
    bool isTrafficGreenX(int nodeIdx, float simTime) const;

    const std::vector<RenderInstance>& staticInstances() const { return m_staticInstances; }
    std::vector<RenderInstance>& mutableStaticInstances() { return m_staticInstances; }
    const std::vector<BuildingCollider>& colliders() const { return m_colliders; }
    const std::vector<DestructibleBuilding>& destructibleBuildings() const { return m_destructibleBuildings; }
    std::vector<DestructibleBuilding>& destructibleBuildings() { return m_destructibleBuildings; }
    const std::vector<DestructibleProp>& destructibleProps() const { return m_destructibleProps; }
    std::vector<DestructibleProp>& destructibleProps() { return m_destructibleProps; }
    void disableCollider(int32_t idx);
    void lowerColliderToRubble(int32_t idx, float rubbleTopY);
    void disableTrafficSignal(int32_t baseSignalIdx);
    bool isTrafficSignalDisabled(size_t signalIdx) const {
        return signalIdx < m_trafficSignalDisabled.size() && m_trafficSignalDisabled[signalIdx];
    }
    const std::vector<RoadNode>& roadNodes() const { return m_roadNodes; }
    const std::vector<RoadEdge>& roadEdges() const { return m_roadEdges; }
    const std::vector<DirtTrailSegment>& dirtTrails() const { return m_dirtTrails; }
    const std::vector<StreetLampInfo>& streetLamps() const { return m_streetLamps; }
    const std::vector<DockSpawn>& dockSpawns() const { return m_dockSpawns; }
    const std::vector<Vec3>& parkedCarSpawns() const { return m_parkedCarSpawns; }
    const std::vector<Vec3>& pedSpawnPoints() const { return m_pedSpawnPoints; }
    const std::vector<StoreLocation>& stores() const { return m_stores; }
    const std::vector<AutomaticDoorInfo>& automaticDoors() const { return m_automaticDoors; }
    const std::vector<EnterableBuildingInfo>& enterableBuildings() const { return m_enterableBuildings; }
    const std::vector<AnimalSpawn>& animalSpawns() const { return m_animalSpawns; }
    const std::vector<SquirrelSpawn>& squirrelSpawns() const { return m_squirrelSpawns; }
    const std::vector<BeeHiveSpawn>& beeHiveSpawns() const { return m_beeHiveSpawns; }
    const PoliceStationInfo& policeStation() const { return m_policeStation; }
    const AmusementParkInfo& amusementPark() const { return m_amusementPark; }
    const HospitalInfo& hospital() const { return m_hospital; }
    const GraveyardInfo& graveyard() const { return m_graveyard; }
    const BeachBarInfo& beachBar() const { return m_beachBar; }
    const HotelCasinoInfo& hotelCasino() const { return m_hotelCasino; }
    const DeliveryDepotInfo& deliveryDepot() const { return m_deliveryDepot; }
    const ZooRangerInfo& zooRanger() const { return m_zooRanger; }
    const std::vector<SeaCaveInfo>& seaCaves() const { return m_seaCaves; }
    const DragonCaveInfo& dragonCave() const { return m_dragonCave; }
    const DragonCaveInfo& waterDragonCave() const { return m_waterDragonCave; }
    const VolcanoInfo& volcano() const { return m_volcano; }
    const DesertPyramidInfo& desertPyramid() const { return m_desertPyramid; }
    const SnowIslandInfo& snowIsland() const { return m_snowIsland; }
    const RainforestIslandInfo& rainforestIsland() const { return m_rainforestIsland; }
    const RadioTowerInfo& radioTower() const { return m_radioTower; }
    const RainbowCloudCityInfo& cloudCity() const { return m_cloudCity; }
    const CatTempleInfo& catTemple() const { return m_catTemple; }
    const DinoBreakoutKioskInfo& dinoBreakoutKiosk() const { return m_dinoBreakoutKiosk; }
    const DinoIslandInfo& dinoIsland() const { return m_dinoIsland; }
    const std::vector<CoralReefZone>& coralReefZones() const { return m_coralReefZones; }
    const UndergroundBaseInfo& undergroundBase() const { return m_undergroundBase; }
    const SchoolInfo& school() const { return m_school; }
    bool isInsideUndergroundBase(const Vec3& p) const;
    bool isInsideCatChamber(const Vec3& p) const;
    bool isInsideSeaCave(const Vec3& p, const SeaCaveInfo** outCave = nullptr) const;
    const std::vector<HouseInfo>& houses() const { return m_houses; }
    const std::vector<BeachSpot>& beachSpots() const { return m_beachSpots; }
    const std::vector<BuildingInteriorBox>& allBuildingInteriors() const { return m_allBuildingInteriors; }
    Vec3 zooCenter() const { return m_zooCenter; }
    Vec3 dinoZooCenter() const { return m_dinoZooCenter; }
    Vec3 centralParkCenter() const { return m_centralParkCenter; }
    Vec3 forestCenter() const { return m_forestCenter; }
    const std::vector<TrafficSignalMount>& trafficSignals() const { return m_trafficSignals; }
    const std::vector<DecalInstance>& staticDecals() const { return m_staticDecals; }

private:
    std::vector<RenderInstance> m_staticInstances;
    std::vector<BuildingCollider> m_colliders;
    std::vector<RoadNode> m_roadNodes;
    std::vector<RoadEdge> m_roadEdges;
    std::vector<DirtTrailSegment> m_dirtTrails;
    std::vector<StreetLampInfo> m_streetLamps;
    std::vector<DockSpawn> m_dockSpawns;
    std::vector<Vec3> m_parkedCarSpawns;
    std::vector<Vec3> m_pedSpawnPoints;
    std::vector<StoreLocation> m_stores;
    std::vector<AutomaticDoorInfo> m_automaticDoors;
    std::vector<EnterableBuildingInfo> m_enterableBuildings;
    std::vector<AnimalSpawn> m_animalSpawns;
    std::vector<SquirrelSpawn> m_squirrelSpawns;
    std::vector<BeeHiveSpawn> m_beeHiveSpawns;
    PoliceStationInfo m_policeStation;
    AmusementParkInfo m_amusementPark;
    HospitalInfo m_hospital;
    GraveyardInfo m_graveyard;
    BeachBarInfo m_beachBar;
    HotelCasinoInfo m_hotelCasino;
    DeliveryDepotInfo m_deliveryDepot;
    ZooRangerInfo m_zooRanger;
    std::vector<SeaCaveInfo> m_seaCaves;
    DragonCaveInfo m_dragonCave;
    DragonCaveInfo m_waterDragonCave;
    VolcanoInfo m_volcano;
    DesertPyramidInfo m_desertPyramid;
    SnowIslandInfo m_snowIsland;
    RainforestIslandInfo m_rainforestIsland;
    RadioTowerInfo m_radioTower;
    RainbowCloudCityInfo m_cloudCity;
    CatTempleInfo m_catTemple;
    DinoBreakoutKioskInfo m_dinoBreakoutKiosk;
    DinoIslandInfo m_dinoIsland;
    std::string m_lastProfileSummary;
    std::vector<CoralReefZone> m_coralReefZones;
    UndergroundBaseInfo m_undergroundBase;
    SchoolInfo m_school;
    std::vector<HouseInfo> m_houses;
    std::vector<BeachSpot> m_beachSpots;
    std::vector<BuildingInteriorBox> m_allBuildingInteriors;
    Vec3 m_zooCenter{252.0f, GROUND_LEVEL, -180.0f};
    Vec3 m_dinoZooCenter{-24.0f, GROUND_LEVEL, -600.0f};
    Vec3 m_centralParkCenter{-72.0f, GROUND_LEVEL, -72.0f};
    Vec3 m_forestCenter{-460.0f, GROUND_LEVEL, -480.0f};
    std::vector<TrafficSignalMount> m_trafficSignals;
    std::vector<bool> m_trafficSignalDisabled;
    std::vector<DestructibleBuilding> m_destructibleBuildings;
    std::vector<DestructibleProp> m_destructibleProps;
    std::vector<DecalInstance> m_staticDecals;

    struct BridgeSpec {
        bool  alongX     = false;  // false = North-South along Z; true = West-East along X (Western Desert Bridge!)
        float centerX    = 288.0f; // Cross-axis center (X when alongZ, Z when alongX)
        float halfWidth  = 9.2f;   // Driveable roadway + curb half-width
        float deckY      = 9.2f;   // Main arch span elevation
        float northStartZ = 188.0f;// Ramp start along primary axis (Z or X)
        float spanMinZ   = 234.0f; // Main span min along primary axis
        float spanMaxZ   = 342.0f; // Main span max along primary axis
        float southEndZ  = 388.0f; // Ramp end along primary axis
        float hNorth     = GROUND_LEVEL;
        float hSouth     = GROUND_LEVEL;
    };
    std::vector<BridgeSpec> m_bridges;

    // Spatial hash grids for fast collision, raycast & static entity culling
    static constexpr int GRID_DIM = 64;
    static constexpr float GRID_MIN = -1200.0f;
    static constexpr float GRID_CELL = 2400.0f / GRID_DIM;
    std::vector<std::vector<uint32_t>> m_spatialGrid;
    std::vector<std::vector<uint32_t>> m_propGrid;      // 64x64 grid over m_destructibleProps

    static constexpr int COARSE_GRID_DIM = 16;
    static constexpr float COARSE_GRID_CELL = 2400.0f / COARSE_GRID_DIM;
    std::vector<std::vector<uint32_t>> m_decalGrid;     // 16x16 grid over m_staticDecals
    std::vector<std::vector<uint32_t>> m_lampGrid;      // 16x16 grid over m_streetLamps
    std::vector<std::vector<uint32_t>> m_signalGrid;    // 16x16 grid over m_trafficSignals
    std::vector<AABB> m_pierBoxes;                      // Dedicated small list of pier AABBs
    struct ExtraPierRect {
        float minX = 0.0f, maxX = 0.0f, minZ = 0.0f, maxZ = 0.0f;
        float deckY = 2.6f, startY = 3.8f, rampLen = 8.0f;
    };
    std::vector<ExtraPierRect> m_extraPiers;
    bool sampleExtraPier(float x, float z, float* outHeight = nullptr) const;

    mutable std::vector<uint32_t> m_dirtyStaticInstances;
    mutable std::vector<uint8_t>  m_dirtyStaticFlags;
    uint64_t m_staticGeneration = 1;

    // Heightmap terrain + carved building footprints + roadbed lock + 8-level Error/Footprint Quadtree
    struct QuadtreeNodeInfo {
        float minY = -16.0f;
        float maxY = 64.0f;
        float geometricError = 0.0f;     // True max height deviation inside node (meters)
        uint8_t flags = 0;               // bit 0 = hasBuildingFootprint, bit 1 = hasRoadEdge
    };
    std::vector<float> m_heightmap;              // Visual GPU heightmap (roadbeds recessed -0.35m so roads NEVER clip!)
    std::vector<float> m_physHeightmap;          // Exact physical surface heightmap (flush on roads/pads/hills)
    std::vector<float> m_biomeMap;               // Surface biome mask (cleared after GPU bake)
    std::vector<uint8_t> m_featureMask;          // bit 0 = building pad, bit 1 = road asphalt, bit 2 = sidewalk, bit 3 = dirt trail
    std::vector<float> m_roadSurfaceMap;         // Exact analytical road/intersection elevation inside road corridors
    std::vector<float> m_roadWeightMap;          // Smooth corridor mask (1.0 on asphalt, fades across shoulder)
    std::vector<uint16_t> m_heightmapGpuRgba16f; // 4 * HEIGHTMAP_RES * HEIGHTMAP_RES (IEEE fp16)
    std::vector<BuildingPad> m_carvedPads;
    std::vector<QuadtreeNodeInfo> m_quadtreeNodes; // Complete 8-level quadtree (levels 0..7, 21,845 nodes)

    float sampleHeightGridBilinear(const std::vector<float>& grid, float x, float z) const;
    void  buildBaseHeightmap(uint32_t seed);
    void  smoothRoadCorridorsOnHeightmap();
    void  carveBuildingPadsIntoHeightmap();
    void  applyRoadbedRecessionAndSyncPhysics();
    void  bakeHeightmapGpuAndQuadtree();

    int32_t addCollider(const AABB& box, DistrictType dist, bool isPier = false);
    int32_t addOrientedCollider(const Vec2& centerXZ, const Vec2& halfXZ, float minY, float maxY, float yaw, DistrictType dist);
    void addWalkInBuildingColliders(float cx, float cz, float padY, float w, float h, float d, float yaw, DistrictType dist, MeshID mesh, int32_t& outFirstIdx, int32_t& outCount);
    int gridIndex(int gx, int gz) const { return gz * GRID_DIM + gx; }
};

} // namespace gtip
