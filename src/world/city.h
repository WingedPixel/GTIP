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
    BeachCoast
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
};

struct RoadNode {
    Vec2 pos;          // XZ intersection center
    int neighbors[4] = {-1, -1, -1, -1}; // +X, -X, +Z, -Z
    bool hasTrafficLight = true;
    float lightPhaseOffset = 0.0f;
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
    static constexpr float CITY_HALF_EXTENT = 720.0f;
    static constexpr float BLOCK_SIZE = 72.0f;
    static constexpr float ROAD_WIDTH = 16.0f;
    static constexpr float SIDEWALK_WIDTH = 3.5f;
    static constexpr float WATER_LEVEL = 0.0f;
    static constexpr float GROUND_LEVEL = 2.4f;

    // Dynamically tessellated CDLOD Quadtree Heightmap Terrain constants
    static constexpr int   HEIGHTMAP_RES = 4096;   // 0.390625m / texel across 1600m world (16x higher res!)
    static constexpr float TERRAIN_MIN   = -800.0f;
    static constexpr float TERRAIN_SPAN  = 1600.0f;
    static constexpr int   QUADTREE_MAX_LEVEL = 7; // Level 0 = 1600m .. Level 7 = 12.5m (32x32 quads => 0.39m/quad!)

    struct BuildingPad {
        float cx = 0.0f;
        float cz = 0.0f;
        float halfW = 10.0f;
        float halfD = 10.0f;
        float yaw = 0.0f;
        float targetY = GROUND_LEVEL;
        float skirtMargin = 6.0f;
        float biomeValue = 0.66f; // 0.66 = urban paved terrace, 0.95 = park lawn
    };

    void generate(uint32_t seed = 2026);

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
    uint32_t carvedPadCount() const { return static_cast<uint32_t>(m_carvedPads.size()); }

    // Collision & Raycasting
    bool resolveCircleCollision(Vec2& posXZ, float radius, float entityY, float entityHeight, Vec2* outNormal = nullptr) const;
    bool raycastBuildings(const Vec3& origin, const Vec3& dir, float maxDist, float& outHitDist, Vec3& outNormal) const;
    bool isOnRoad(float x, float z) const;
    bool isOnSidewalk(float x, float z) const;

    // Traffic signals:
    // getTrafficPhase: 0 = X Green / Z Red, 1 = X Yellow / Z Red, 2 = X Red / Z Green, 3 = X Red / Z Yellow
    int getTrafficPhase(int nodeIdx, float simTime) const;
    bool isTrafficGreenX(int nodeIdx, float simTime) const;

    const std::vector<RenderInstance>& staticInstances() const { return m_staticInstances; }
    const std::vector<BuildingCollider>& colliders() const { return m_colliders; }
    const std::vector<RoadNode>& roadNodes() const { return m_roadNodes; }
    const std::vector<StreetLampInfo>& streetLamps() const { return m_streetLamps; }
    const std::vector<DockSpawn>& dockSpawns() const { return m_dockSpawns; }
    const std::vector<Vec3>& parkedCarSpawns() const { return m_parkedCarSpawns; }
    const std::vector<Vec3>& pedSpawnPoints() const { return m_pedSpawnPoints; }
    const std::vector<StoreLocation>& stores() const { return m_stores; }
    const std::vector<TrafficSignalMount>& trafficSignals() const { return m_trafficSignals; }
    const std::vector<DecalInstance>& staticDecals() const { return m_staticDecals; }

private:
    std::vector<RenderInstance> m_staticInstances;
    std::vector<BuildingCollider> m_colliders;
    std::vector<RoadNode> m_roadNodes;
    std::vector<StreetLampInfo> m_streetLamps;
    std::vector<DockSpawn> m_dockSpawns;
    std::vector<Vec3> m_parkedCarSpawns;
    std::vector<Vec3> m_pedSpawnPoints;
    std::vector<StoreLocation> m_stores;
    std::vector<TrafficSignalMount> m_trafficSignals;
    std::vector<DecalInstance> m_staticDecals;

    struct BridgeSpec {
        float centerX    = 288.0f;
        float halfWidth  = 9.2f;   // Driveable roadway + curb half-width
        float deckY      = 9.2f;   // Main arch span elevation
        float northStartZ = 188.0f;
        float spanMinZ   = 234.0f;
        float spanMaxZ   = 342.0f;
        float southEndZ  = 388.0f;
        float hNorth     = GROUND_LEVEL;
        float hSouth     = GROUND_LEVEL;
    };
    std::vector<BridgeSpec> m_bridges;

    // Spatial hash grid for fast collision/raycast
    static constexpr int GRID_DIM = 48;
    static constexpr float GRID_MIN = -800.0f;
    static constexpr float GRID_CELL = 1600.0f / GRID_DIM;
    std::vector<std::vector<uint32_t>> m_spatialGrid;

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
    std::vector<uint8_t> m_featureMask;          // bit 0 = building pad, bit 1 = road asphalt, bit 2 = sidewalk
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

    void addCollider(const AABB& box, DistrictType dist, bool isPier = false);
    int gridIndex(int gx, int gz) const { return gz * GRID_DIM + gx; }
};

} // namespace gtip
