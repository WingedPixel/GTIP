#pragma once
#include "../core/math.h"
#include "../core/types.h"
#include "../core/input.h"
#include "../world/city.h"
#include "../audio/audio_engine.h"
#include <vector>
#include <cstdint>

namespace gtip {

struct Vehicle {
    uint32_t id = 0;
    Vec3 pos;
    Vec3 prevPos;
    Vec3 vel;
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float speed = 0.0f;
    float steerAngle = 0.0f;
    float wheelSpin = 0.0f;
    float health = 100.0f;
    Vec3 bodyColor{0.8f, 0.1f, 0.1f};
    MeshID bodyMesh = MeshID::SedanBody;
    bool isPolice = false;
    bool isBoat = false;
    bool sirenOn = false;
    bool playerControlled = false;
    bool occupiedByAI = true;
    bool wrecked = false;

    // Traffic AI path state
    int currentNode = -1;
    int targetNode = -1;
    float aiDesiredSpeed = 16.0f;
    float aiWaitTimer = 0.0f;
    float fireCooldown = 0.0f;
    float sirenPhase = 0.0f;
};

struct Pedestrian {
    uint32_t id = 0;
    Vec3 pos;
    Vec3 prevPos;
    Vec3 vel;
    float yaw = 0.0f;
    float walkPhase = 0.0f;
    float health = 100.0f;
    Vec3 shirtColor{0.3f, 0.5f, 0.7f};
    bool isCop = false;
    bool alive = true;
    bool panicked = false;
    float stateTimer = 0.0f;
    float shootCooldown = 0.0f;
    Vec2 patrolTarget;
};

struct Projectile {
    Vec3 pos;
    Vec3 prevPos;
    Vec3 vel;
    float life = 0.0f;
    float damage = 25.0f;
    bool fromPlayer = true;
};

struct Particle {
    Vec3 pos;
    Vec3 vel;
    Vec4 color;
    float size = 0.3f;
    float life = 0.0f;
    float maxLife = 1.0f;
    float type = 0.0f; // 0=smoke, 1=spark/tracer/muzzle, 2=siren glow
};

class GameWorld {
public:
    void init(const CityWorld* city, AudioEngine* audio);
    void update(float dt, const InputState& input, GraphicsSettings& gfx);

    // Frame outputs for Vulkan renderer
    const CameraState& camera() const { return m_camera; }
    const HUDState& hud() const { return m_hud; }
    const std::vector<RenderInstance>& dynamicInstances() const { return m_dynamicInstances; }
    const std::vector<DynamicLight>& dynamicLights() const { return m_dynamicLights; }
    const std::vector<ParticleVertex>& particleVertices() const { return m_particleVertices; }
    Vec4 boatWakeData() const { return m_boatWakeData; }
    float simTime() const { return m_simTime; }

private:
    const CityWorld* m_city = nullptr;
    AudioEngine* m_audio = nullptr;

    float m_simTime = 0.0f;
    CameraState m_camera;
    HUDState m_hud;

    // Player state
    Vec3 m_playerPos{0.0f, 2.4f, 0.0f};
    Vec3 m_playerPrevPos{0.0f, 2.4f, 0.0f};
    Vec3 m_playerVel{0.0f, 0.0f, 0.0f};
    float m_playerYaw = 0.0f;
    float m_playerWalkPhase = 0.0f;
    bool m_playerGrounded = true;
    int m_activeVehicleIdx = -1; // index into m_vehicles (-1 if on foot)

    // Weapons
    WeaponType m_weapon = WeaponType::AssaultRifle;
    int m_magAmmo[3] = {15, 30, 8};
    int m_reserveAmmo[3] = {120, 240, 48};
    float m_fireTimer = 0.0f;
    float m_reloadTimer = 0.0f;
    float m_recoilPitch = 0.0f;
    float m_muzzleFlashTimer = 0.0f;
    Vec3 m_muzzleWorldPos{};

    // Wanted & Police system
    int m_wantedLevel = 0;
    float m_wantedHeat = 0.0f;
    float m_timeSinceSeenByPolice = 0.0f;
    float m_policeSpawnTimer = 0.0f;
    float m_bannerTimer = 0.0f;

    // Entities
    std::vector<Vehicle> m_vehicles;
    std::vector<Pedestrian> m_peds;
    std::vector<Projectile> m_projectiles;
    std::vector<Particle> m_particles;

    // Per-frame render outputs
    std::vector<RenderInstance> m_dynamicInstances;
    std::vector<DynamicLight> m_dynamicLights;
    std::vector<ParticleVertex> m_particleVertices;
    Vec4 m_boatWakeData{0.0f, 0.0f, 0.0f, 0.0f};

    void spawnInitialWorldEntities();
    void updatePlayerOnFoot(float dt, const InputState& input);
    void updateVehiclePhysics(Vehicle& v, float dt, float throttle, float steer, bool handbrake, bool boost);
    void updateBoatPhysics(Vehicle& b, float dt, float throttle, float steer);
    void updateTrafficAI(float dt);
    void updatePedestrians(float dt);
    void updatePoliceSystem(float dt);
    void updateWeaponsAndProjectiles(float dt, const InputState& input);
    void updateParticles(float dt);
    void updateCamera(float dt, const InputState& input);
    void tryEnterOrExitVehicle();
    void fireWeapon(bool fromPlayer, const Vec3& origin, const Vec3& dir, WeaponType type);
    void addWantedHeat(float amount, const char* reason);
    void spawnParticle(const Vec3& pos, const Vec3& vel, const Vec4& color, float size, float life, float type);
    void spawnExplosion(const Vec3& pos);
    void buildRenderOutputs(const GraphicsSettings& gfx);
};

} // namespace gtip
