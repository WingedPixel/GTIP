#pragma once
#include "../core/math.h"
#include "../core/types.h"
#include <vector>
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

    void generate(uint32_t seed = 2026);

    // Terrain & water queries
    bool isWater(float x, float z) const;
    float getGroundHeight(float x, float z) const;   // > 0 on land, < 0 seabed
    float getWaterDepth(float x, float z) const;     // > 0 in water, 0 on land
    DistrictType getDistrict(float x, float z) const;

    // Collision & Raycasting
    bool resolveCircleCollision(Vec2& posXZ, float radius, float entityY, float entityHeight, Vec2* outNormal = nullptr) const;
    bool raycastBuildings(const Vec3& origin, const Vec3& dir, float maxDist, float& outHitDist, Vec3& outNormal) const;
    bool isOnRoad(float x, float z) const;
    bool isOnSidewalk(float x, float z) const;

    // Traffic signals (true = X-axis green, false = Z-axis green)
    bool isTrafficGreenX(int nodeIdx, float simTime) const;

    const std::vector<RenderInstance>& staticInstances() const { return m_staticInstances; }
    const std::vector<BuildingCollider>& colliders() const { return m_colliders; }
    const std::vector<RoadNode>& roadNodes() const { return m_roadNodes; }
    const std::vector<StreetLampInfo>& streetLamps() const { return m_streetLamps; }
    const std::vector<DockSpawn>& dockSpawns() const { return m_dockSpawns; }
    const std::vector<Vec3>& parkedCarSpawns() const { return m_parkedCarSpawns; }
    const std::vector<Vec3>& pedSpawnPoints() const { return m_pedSpawnPoints; }

private:
    std::vector<RenderInstance> m_staticInstances;
    std::vector<BuildingCollider> m_colliders;
    std::vector<RoadNode> m_roadNodes;
    std::vector<StreetLampInfo> m_streetLamps;
    std::vector<DockSpawn> m_dockSpawns;
    std::vector<Vec3> m_parkedCarSpawns;
    std::vector<Vec3> m_pedSpawnPoints;

    // Spatial hash grid for fast collision/raycast
    static constexpr int GRID_DIM = 48;
    static constexpr float GRID_MIN = -800.0f;
    static constexpr float GRID_CELL = 1600.0f / GRID_DIM;
    std::vector<std::vector<uint32_t>> m_spatialGrid;

    void addCollider(const AABB& box, DistrictType dist, bool isPier = false);
    int gridIndex(int gx, int gz) const { return gz * GRID_DIM + gx; }
};

} // namespace gtip
