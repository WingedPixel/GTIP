// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../core/math.h"
#include "../core/types.h"
#include "../core/input.h"
#include "../renderer/gpu_types.h"
#include "../world/city.h"
#include "../audio/audio_engine.h"
#include <array>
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
    bool isAmbulance = false;
    bool isBoat = false;
    bool isTruck = false;
    bool isTank = false;
    bool isJet = false;
    bool isHeli = false;
    bool isDragon = false;
    bool isWaterDragon = false;
    bool isMagmaDragon = false;
    bool isSkeletalDragon = false;
    bool isPegasus = false;
    bool isFluffyCat = false;
    bool isSkeletalDino = false;
    bool isKaiju = false;
    float visualScale = 1.0f;
    bool sirenOn = false;
    bool playerControlled = false;
    bool occupiedByAI = true;
    bool wrecked = false;

    // Live EMS Ambulance rescue mission state (0=idle/patrol, 1=dispatched to injured ped, 2=loading patient, 3=transporting to hospital, 4=unloading at ER)
    uint8_t emsState = 0;
    int32_t emsTargetPedIdx = -1;
    float   emsTimer = 0.0f;
    Vec3    emsHomePos{};
    float   emsHomeYaw = 0.0f;

    // Tank turret, Jet flight & Helicopter rotor/bomb state
    float turretYaw = 0.0f;
    float prevTurretYaw = 0.0f;
    float turretPitch = 0.0f;
    float recoilOffset = 0.0f;
    float throttleLevel = 0.0f;
    float rotorSpin = 0.0f;
    float wingFlapPhase = 0.0f;
    float prevWingFlapPhase = 0.0f;
    float dragonModeBlend = 0.0f;     // Smoothly interpolated 0=Land, 1=Sea, 2=Air for Mode-7 tri-mode dragon skinning!
    float prevDragonModeBlend = 0.0f;
    float dragonAnimAmp = 0.0f;
    float prevDragonAnimAmp = 0.0f;
    uint8_t dragonMoveMode = 0;       // 0=Land, 1=Sea, 2=Air
    float fireBreathTimer = 0.0f;
    float cannonCooldown = 0.0f;
    int   missileSide = 0;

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
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float health = 100.0f;
    float heightScale = 1.0f;
    Vec3 skinColor{0.82f, 0.64f, 0.52f};
    Vec3 shirtColor{0.3f, 0.5f, 0.7f};
    Vec3 pantsColor{0.16f, 0.22f, 0.34f};
    Vec3 hairColor{0.12f, 0.09f, 0.07f};
    uint8_t hairStyle = 0;   // 0=short, 1=long, 2=cap
    uint8_t torsoStyle = 0;  // 0=shirt, 1=jacket
    bool isCop = false;
    bool isGuard = false;
    bool isMedic = false;
    bool isHouseResident = false;
    bool isBeachgoer = false;
    bool isSwimmer = false;
    bool isCemeteryVisitor = false;
    bool isBarPatron = false;
    bool isKid = false;
    bool isBaseStaff = false;
    bool inWaterSwimming = false;
    bool inAmbulance = false;
    bool emsClaimed = false;
    int  guardBuildingId = -1;
    Vec3 guardHomePos{};
    Vec3 beachSwimSpot{};
    Vec3 beachLoungeSpot{};
    Vec3 umbrellaColor{0.18f, 0.24f, 0.36f};
    bool hasUmbrella = true;
    float umbrellaOpen = 0.0f; // Smooth 0..1 animation when pulling out rain umbrella!
    bool crossingRoad = false;
    Vec2 crossGoalXZ{};
    bool alive = true;
    bool panicked = false;
    float stateTimer = 0.0f;
    float shootCooldown = 0.0f;
    Vec2 patrolTarget;

    // Persistent 3D Rigid-Body + 10-Bone Articulated Ragdoll Physics state
    bool  ragdolled = false;
    float ragPitch = 0.0f;
    float ragRoll = 0.0f;
    float prevRagPitch = 0.0f;
    float prevRagRoll = 0.0f;
    float ragVelYaw = 0.0f;
    float ragVelPitch = 0.0f;
    float ragVelRoll = 0.0f;
    float ragBlend = 0.0f;
    float prevRagBlend = 0.0f;
    float ragFlailPhase = 0.0f;
    float prevRagFlailPhase = 0.0f;
    float ragFlailAmp = 0.0f;
    float prevRagFlailAmp = 0.0f;
    float ragPoseSeed = 0.0f;
    float ragTimer = 0.0f;
    float ragImpactCooldown = 0.0f;
};

struct Projectile {
    Vec3 pos;
    Vec3 prevPos;
    Vec3 vel;
    float life = 0.0f;
    float damage = 25.0f;
    float blastRadius = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    uint8_t kind = 0; // 0=bullet, 1=RPG rocket, 2=120mm tank shell, 3=jet AGM missile, 4=helicopter bomb, 5=dragon fireball, 6=water dragon lightning bolt, 7=flamethrower jet, 8=mummy curse bolt, 9=frost snowball boulder
    bool fromPlayer = true;
    bool fromPolice = false;
};

struct Animal {
    uint32_t id = 0;
    AnimalSpecies species = AnimalSpecies::Zebra;
    Vec3 pos;
    Vec3 prevPos;
    Vec3 homePos;
    float roamRadius = 14.0f;
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float speed = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float grazePitch = 0.0f;
    float prevGrazePitch = 0.0f;
    float stateTimer = 0.0f;
    float scale = 1.0f;
    Vec3 tint{1.0f, 1.0f, 1.0f};
    Vec2 targetXZ{};
    bool wandering = true;
    bool panicked = false;
    bool inZoo = true;
    bool isRoyalPinkKing = false; // Defeated & tamed Giant Pink King Tiger (rideable + crowned + ocean swimmer!)
    bool isPet = false; // Live house/yard pet Dog or Cat!

    // Tree & Building Climbing State (used by City Sloths!)
    uint8_t climbState = 0;       // 0=ground wander, 1=climbing up, 2=perched/hanging high, 3=climbing down
    bool climbIsBuilding = false;
    int32_t climbDestructibleIdx = -1;
    Vec3 climbAnchor{};           // Wall base contact point (building) or trunk base center (tree)
    Vec2 climbNormalXZ{0.0f, 1.0f}; // Outward normal (building wall) or radial direction (tree trunk)
    float climbRadius = 0.0f;     // Tree trunk radius (for tree spiral climbing)
    float climbH = 0.0f;
    float climbTargetH = 0.0f;
    float climbMaxH = 0.0f;
    float climbPitch = 0.0f;
    float prevClimbPitch = 0.0f;
    float climbCooldown = 0.0f;
};

struct EscapedZooAnimal {
    uint32_t id = 0;
    AnimalSpecies species = AnimalSpecies::Lion;
    std::string label;
    Vec3 pos;
    Vec3 prevPos;
    Vec2 targetXZ{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float speed = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 1.0f;
    float stateTimer = 0.0f;
    float stunTimer = 0.0f; // >0 when tranquilized for effortless capture!
    Vec3 tint{1.0f, 1.0f, 1.0f};
    bool captured = false;
};

struct Bird {
    uint32_t id = 0;
    bool isPigeon = true; // true = City Pigeon (sidewalk/park forager + startle takeoff), false = Soaring Seagull/Skybird
    Vec3 pos;
    Vec3 prevPos;
    Vec3 vel;
    Vec3 homePos;
    Vec3 targetPos;
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float roll = 0.0f;
    float prevRoll = 0.0f;
    float flapPhase = 0.0f;
    float prevFlapPhase = 0.0f;
    float flapAmp = 0.0f;
    float prevFlapAmp = 0.0f;
    float scale = 1.0f;
    float stateTimer = 0.0f;
    float orbitRadius = 35.0f;
    float orbitAlt = 26.0f;
    float orbitAngle = 0.0f;
    float orbitSpeed = 0.45f;
    bool airborne = false;
    Vec3 tint{1.0f, 1.0f, 1.0f};
};

struct CaveBat {
    uint32_t id = 0;
    Vec3 caveCenter{};
    Vec3 roostPos{};
    float caveHalfW = 10.0f;
    float caveHalfD = 10.0f;
    float caveFloorY = 2.0f;
    float caveCeilingY = 9.0f;
    Vec3 pos{};
    Vec3 prevPos{};
    Vec3 vel{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float roll = 0.0f;
    float prevRoll = 0.0f;
    float flapPhase = 0.0f;
    float prevFlapPhase = 0.0f;
    float flapAmp = 0.0f;
    float prevFlapAmp = 0.0f;
    float orbitAngle = 0.0f;
    float orbitSpeed = 1.6f;
    float orbitRadius = 4.5f;
    float heightPhase = 0.0f;
    float stateTimer = 0.0f;
    float scale = 1.0f;
    bool roosting = false;
    bool startled = false;
    Vec3 tint{1.0f, 1.0f, 1.0f};
};

struct GraveyardZombie {
    uint32_t id = 0;
    Vec3 gravePos{};      // Exact tombstone ground anchor where this zombie crawls out!
    Vec3 pos{};
    Vec3 prevPos{};
    Vec3 vel{};
    Vec2 targetXZ{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float emergeProgress = 0.0f; // 0 = buried beneath gravestone, 1 = fully crawled out!
    float burnProgress = 0.0f;   // 0 = intact undead, 1 = burned away to ash in sunlight!
    float emergeDelay = 0.0f;    // Staggered night emergence delay so they crawl out organically
    float stateTimer = 0.0f;
    float attackCooldown = 0.0f;
    float health = 65.0f;
    float heightScale = 1.0f;
    uint8_t state = 0; // 0=Dormant(buried), 1=Emerging(crawling out!), 2=Shambling, 3=Burning(daylight!), 4=Dead(shot)
    Vec3 skinColor{0.44f, 0.56f, 0.38f};
    Vec3 shirtColor{0.20f, 0.22f, 0.19f};
    Vec3 pantsColor{0.15f, 0.16f, 0.15f};
    Vec3 hairColor{0.16f, 0.16f, 0.14f};
    uint8_t hairStyle = 0;
    uint8_t torsoStyle = 0;
};

struct GraveyardGhost {
    uint32_t id = 0;
    Vec3 homePos{};
    Vec3 pos{};
    Vec3 prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float orbitAngle = 0.0f;
    float orbitSpeed = 0.35f;
    float orbitRadius = 8.0f;
    float hoverBaseY = 2.0f;
    float bobPhase = 0.0f;
    float alpha = 0.0f;     // 0 = faded/invisible in daytime, 1 = glowing spectral presence at night!
    float prevAlpha = 0.0f;
    float scale = 1.0f;
    Vec3 tint{0.72f, 0.94f, 1.00f};
};

struct Squirrel {
    uint32_t id = 0;
    Vec3 treePos;
    float trunkRadius = 0.34f;
    float trunkHeight = 4.2f;
    float branchRadius = 1.8f;
    Vec3 pos;
    Vec3 prevPos;
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float trunkAngle = 0.0f;
    float climbH = 2.0f;
    float targetH = 3.2f;
    float branchFrac = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float stateTimer = 0.0f;
    uint8_t mode = 0; // 0=climbing trunk, 1=perched twitching on branch, 2=scampering high
    Vec3 tint{1.0f, 1.0f, 1.0f};
    float scale = 1.0f;
};

struct BeeHiveEntity {
    uint32_t id = 0;
    Vec3 pos;        // Branch attachment point
    Vec3 hiveCenter; // Center of hanging teardrop (pos.y - 0.45)
    float scale = 1.0f;
    bool intact = true;
    bool angry = false;
    float swarmTimer = 0.0f;
    Vec3 swarmPos{};
    Vec3 swarmVel{};
    float stingTimer = 0.0f;
    float calmCooldown = 0.0f;
    float shakeTimer = 0.0f;
};

struct FishEntity {
    uint32_t id = 0;
    Vec3 pos;
    Vec3 prevPos;
    Vec3 schoolCenter;
    float orbitRadius = 8.0f;
    float orbitAngle = 0.0f;
    float orbitSpeed = 0.55f;
    float depthOffset = 0.0f;
    float bobSeed = 0.0f;
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float swimPhase = 0.0f;
    float prevSwimPhase = 0.0f;
    float swimAmp = 0.14f;
    float scale = 1.0f;
    float dartBoost = 0.0f;
    Vec3 tint{1.0f, 0.55f, 0.14f};
};

struct RideRider {
    uint8_t rideType = 0; // 0=FerrisWheel, 1=Carousel, 2=RollerCoaster, 3=DropTower
    uint8_t slotIndex = 0;
    uint8_t subSeat = 0;
    Vec3 pos;
    Vec3 prevPos;
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float cheerPhase = 0.0f;
    float prevCheerPhase = 0.0f;
    float heightScale = 0.96f;
    Vec3 skinColor{0.84f, 0.65f, 0.52f};
    Vec3 shirtColor{0.92f, 0.30f, 0.34f};
    Vec3 pantsColor{0.18f, 0.28f, 0.48f};
    Vec3 hairColor{0.14f, 0.10f, 0.08f};
    uint8_t hairStyle = 0;
    uint8_t torsoStyle = 0;
};

struct FallingProp {
    Vec3 pos;
    Vec3 prevPos;
    Vec3 vel;
    Vec3 scale{1.0f, 1.0f, 1.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float prevYaw = 0.0f;
    float prevPitch = 0.0f;
    float prevRoll = 0.0f;
    float angVelYaw = 0.0f;
    float angVelPitch = 0.0f;
    float angVelRoll = 0.0f;
    MeshID mesh = MeshID::RubbleChunk;
    MeshID secondaryMesh = MeshID::TreeCanopy;
    bool hasSecondary = false;
    Vec4 albedoTint{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4 secondaryTint{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4 pbrParams{0.7f, 0.1f, 0.0f, 1.0f};
    Vec4 secondaryPbrParams{0.7f, 0.0f, 0.0f, 6.0f};
    float life = 0.0f;
    float maxLife = 35.0f;
    bool resting = false;
    bool isPermanentRubble = false;
};

struct WaterGeyser {
    Vec3 pos;
    float timer = 0.0f;
};

struct LaserBeamFx {
    Vec3 start;
    Vec3 end;
    float timer = 0.0f;
    float maxTimer = 0.13f;
    float radius = 0.06f; // Support both handheld laser (0.06m) and colossal Kaiju Atomic Plasma Breath (2.4m+)!
    Vec3  color{0.22f, 0.96f, 1.00f}; // Cyan default, or blazing neon-green for Skeletal Dragon Death Rays!
};

struct KaijuState {
    // Pirate Sea Cave Ancient Kaiju Egg (inside main Coastal Pirate Sea Cave m_seaCaves[0]!)
    bool  eggActive = false;
    bool  eggTaken = false;
    Vec3  eggPos{};
    float eggYaw = 0.0f;
    float eggPulsePhase = 0.0f;

    // Colossal 48m Ocean Kaiju Titan
    bool  active = false;
    bool  defeated = false;
    int   phase = 0; // 0=Dormant, 1=OceanEmergence, 2=WadingAshore, 3=CityRampage, 4=AtomicBreath, 5=Collapsing
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float roll = 0.0f;
    float prevRoll = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float roarAmp = 0.0f;
    float prevRoarAmp = 0.0f;
    float phaseTimer = 0.0f;
    float stepTimer = 0.0f;
    float breathCooldown = 8.5f;
    float breathTimer = 0.0f;
    float roarAudioTimer = 0.0f;
    float health = 17000.0f;
    float maxHealth = 17000.0f;
    float damageFlash = 0.0f;
    int   targetBldgIdx = -1;
    Vec3  targetPos{};
    Vec3  beamEndPos{};
    float beamActive = 0.0f;
    float collapseProgress = 0.0f;
    int   buildingsSmashed = 0;

    // Post-Defeat Hatching Egg -> Friendly Ridable Half-Size Kaiju!
    bool  hatchPending = false;
    bool  friendlyHatched = false;
    float hatchTimer = 0.0f;
    Vec3  hatchPos{};
    int   friendlyVehicleIdx = -1;
};

struct GhostPirate {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float swingPhase = 0.0f;
    float prevSwingPhase = 0.0f;
    float health = 95.0f;
    float attackCooldown = 0.0f;
    float shotCooldown = 0.0f;
    float stateTimer = 0.0f;
    float spawnDelay = 0.0f;
    float heightScale = 1.0f;
    bool  spawned = false;
    bool  alive = true;
    bool  isCaptain = false;
    bool  dissolving = false;
    float dissolveProgress = 0.0f;
    Vec2  targetXZ{};
};

struct PirateGhostRaidState {
    // Interactive Fairgrounds Sea Cave Treasure Chest
    bool  chestActive = false;
    bool  chestOpened = false;
    Vec3  chestPos{};
    float chestYaw = 0.0f;
    float chestOpenProgress = 0.0f;
    float prevChestOpenProgress = 0.0f;
    float chestPulsePhase = 0.0f;

    // Spectral Pirate Ghost Ship arriving at Harbor Port
    bool  shipActive = false;
    bool  shipSunk = false;
    int   shipPhase = 0; // 0=Dormant, 1=SailingToPort, 2=DockedRaiding, 3=Sinking
    int   shipWaypointIdx = 0; // Waypoint index along coastal route from Fairgrounds Cave -> Harbor Port
    float shipVoyageTimer = 0.0f;
    Vec3  shipPos{};
    Vec3  prevShipPos{};
    float shipYaw = 0.0f;
    float prevShipYaw = 0.0f;
    float shipPitch = 0.0f;
    float prevShipPitch = 0.0f;
    float shipRoll = 0.0f;
    float prevShipRoll = 0.0f;
    float shipHealth = 4500.0f;
    float shipMaxHealth = 4500.0f;
    float shipDamageFlash = 0.0f;
    float cannonTimer = 2.8f;
    float hornTimer = 0.0f;
    float sinkProgress = 0.0f;
    bool  piratesLanded = false;
    bool  raidCompleted = false;
    std::vector<GhostPirate> pirates;
};

struct WildDragon {
    uint32_t id = 0;
    bool  isWaterDragon = false;
    Vec3  pos{};
    Vec3  prevPos{};
    Vec3  vel{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float roll = 0.0f;
    float prevRoll = 0.0f;
    float wingFlapPhase = 0.0f;
    float prevWingFlapPhase = 0.0f;
    float animAmp = 1.0f;
    float prevAnimAmp = 1.0f;
    float scale = 1.25f;
    Vec2  orbitCenter{};
    float orbitRadius = 175.0f;
    float orbitAlt = 115.0f;
    float orbitAngle = 0.0f;
    float orbitSpeed = 0.16f;
    float bobPhase = 0.0f;
    float health = 2200.0f;
    float maxHealth = 2200.0f;
    float damageFlash = 0.0f;
    bool  alive = true;
    bool  provoked = false;
    float aggroTimer = 0.0f;
    float attackCooldown = 2.0f;
    float roarTimer = 0.0f;
    float breathTimer = 0.0f;
    float fallTimer = 0.0f;
};

struct VolcanoFireball {
    Vec3  pos{};
    Vec3  prevPos{};
    Vec3  vel{};
    float scale = 3.0f;
    float life = 8.0f;
    float spinPhase = 0.0f;
    float prevSpinPhase = 0.0f;
};

struct VolcanoState {
    float smokeAccum = 0.0f;
    float nextEruptionTimer = 45.0f;
    bool  erupting = false;
    float eruptionTimer = 0.0f;
    float eruptionIntensity = 0.0f;
    float fireballCooldown = 0.0f;
    std::vector<VolcanoFireball> fireballs;
};

struct MiniLavaMonster {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    Vec3  vel{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 1.35f;
    float health = 135.0f;
    float damageFlash = 0.0f;
    float attackCooldown = 0.0f;
    float shotCooldown = 0.0f;
    float stateTimer = 0.0f;
    bool  airborne = false;
    bool  alive = true;
    Vec2  targetXZ{};
};

struct LavaBossState {
    // Back-of-Volcano Cave Magic Gem
    bool  gemActive = false;
    bool  gemTaken = false;
    Vec3  gemPos{};
    float gemSpinPhase = 0.0f;
    float prevGemSpinPhase = 0.0f;

    // Colossal 34m Giant Lava Monster Boss
    bool  active = false;
    bool  defeated = false;
    int   phase = 0; // 0=Dormant, 1=CraterEmergence, 2=CityRampage, 3=MeltdownCollapse
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float roll = 0.0f;
    float prevRoll = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float health = 12000.0f;
    float maxHealth = 12000.0f;
    float damageFlash = 0.0f;
    float phaseTimer = 0.0f;
    float boulderCooldown = 4.0f;
    float damageSinceMiniSpawn = 0.0f;
    float miniSpawnCooldown = 0.0f;
    float collapseProgress = 0.0f;
    int   targetBldgIdx = -1;
    Vec3  targetPos{};
    int   buildingsSmashed = 0;
    bool  miniAlertShown = false;
    bool  magmaDragonSpawned = false;
    std::vector<MiniLavaMonster> minis;
};

struct PyramidSkeleton {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float health = 75.0f;
    float scale = 1.0f;
    float attackCooldown = 0.8f;
    float damageFlash = 0.0f;
    bool  alive = true;
};

struct MummyBossState {
    bool  active = false;
    bool  defeated = false;
    bool  flying = false;
    uint8_t phase = 0; // 0=sealed, 1=emerging, 2=hunting/wandering/flying, 3=collapsing
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 1.35f;
    float prevScale = 1.35f;
    float targetScale = 1.35f;
    float flyBlend = 0.0f;
    float health = 6000.0f;
    float maxHealth = 6000.0f;
    float damageFlash = 0.0f;
    float magicCooldown = 2.6f;
    float meleeCooldown = 0.0f;
    float skeletonSpawnTimer = 4.0f;
    float collapseProgress = 0.0f;
    int   hitCount = 0;
    Vec3  wanderTarget{};
    float wanderTimer = 0.0f;
};

struct DesertPyramidState {
    bool  questActive = false;
    bool  doorUnlocked = false;
    bool  gemCollected[4] = {false, false, false, false};
    Vec3  gemPos[4]{};
    std::string gemName[4];
    float gemSpinPhase = 0.0f;
    float prevGemSpinPhase = 0.0f;
    float doorOpenProgress = 0.0f;
    float prevDoorOpenProgress = 0.0f;
    bool  flamethrowerTaken = false;
    bool  skeletalDragonMounted = false;
    int   skeletalDragonVehIdx = -1;
    float flamethrowerSpin = 0.0f;
    float prevFlamethrowerSpin = 0.0f;
    MummyBossState mummy{};
    std::vector<PyramidSkeleton> skeletons;
};

struct EvilSnowman {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float health = 85.0f;
    float scale = 1.1f;
    float throwCooldown = 2.0f;
    float meleeCooldown = 0.6f;
    float damageFlash = 0.0f;
    bool  alive = true;
};

struct SnowBossState {
    bool  diamondActive = false;
    bool  diamondTaken = false;
    Vec3  diamondPos{};
    float diamondSpin = 0.0f;
    float prevDiamondSpin = 0.0f;

    bool  frozenInCave = true;
    bool  active = false;
    bool  defeated = false;
    uint8_t phase = 0; // 0=frozen in cave, 1=awakening & growing giant, 2=attacking city, 3=collapsing
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 4.2f;       // Frozen 4.2x (~7.8m) -> Awakens to 46.0x (~85.1m, LARGEST monster!) -> Shrinks on hits!
    float prevScale = 4.2f;
    float targetScale = 4.2f;
    float health = 32000.0f;
    float maxHealth = 32000.0f;
    float damageFlash = 0.0f;
    float phaseTimer = 0.0f;
    float throwCooldown = 3.2f;
    float meleeCooldown = 0.0f;
    float snowmanSpawnCooldown = 0.0f;
    float collapseProgress = 0.0f;
    int   targetBldgIdx = -1;
    Vec3  targetPos{};
    int   buildingsSmashed = 0;
    std::vector<EvilSnowman> snowmen;
};

struct JungleGuardianTiger {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    Vec3  homePos{};
    Vec2  targetXZ{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 1.15f;
    float health = 180.0f;
    float damageFlash = 0.0f;
    float attackCooldown = 0.6f;
    float stateTimer = 2.0f;
    float roarCooldown = 2.0f;
    bool  alive = true;
};

struct TigerKingBossState {
    bool  active = false;
    bool  defeated = false;
    bool  restingInPalace = true; // Sits regally inside the sealed Jungle Palace until 4 leaves unlock the door!
    int   phase = 0;              // 0=ThroneDormant, 1=EmergingPalace, 2=BattleHunt, 3=DefeatedCollapse
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float pitch = 0.0f;
    float prevPitch = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 4.6f;           // Colossal ~10.5m long x ~5.4m tall Giant Pink King Tiger!
    float health = 4200.0f;
    float maxHealth = 4200.0f;
    float damageFlash = 0.0f;
    float phaseTimer = 0.0f;
    float roarCooldown = 4.5f;
    float meleeCooldown = 1.8f;
    float collapseProgress = 0.0f;
};

struct RainforestIslandState {
    bool  questActive = false;
    bool  doorUnlocked = false;
    bool  leafCollected[4] = {false, false, false, false};
    Vec3  leafPos[4]{};
    std::string leafName[4];
    float leafSpinPhase = 0.0f;
    float prevLeafSpinPhase = 0.0f;
    float doorOpenProgress = 0.0f;
    float prevDoorOpenProgress = 0.0f;

    // Perpetual tropical monsoon rain override while on the Rainforest Island!
    bool  inRainZone = false;
    WeatherType savedWeather = WeatherType::PartlyCloudy;
    float savedRain = 0.0f;
    float savedWetness = 0.0f;
    float savedFogBoost = 0.0f;
    float savedCloudCov = 0.54f;
    float thunderTimer = 4.5f;

    std::vector<JungleGuardianTiger> guardianTigers;
    TigerKingBossState kingTiger{};
};

struct AlienUfo {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    Vec3  vel{};
    Vec2  patrolCenter{};
    float orbitAng = 0.0f;
    float spinYaw = 0.0f;
    float prevSpinYaw = 0.0f;
    float tiltPitch = 0.0f;
    float tiltRoll = 0.0f;
    float health = 1150.0f;
    float maxHealth = 1150.0f;
    float damageFlash = 0.0f;
    float laserCooldown = 2.0f;
    float tractorCooldown = 4.5f;
    float tractorTimer = 0.0f;
    bool  tractorActive = false;
    int   abductAnimalIdx = -1; // Index into m_animals currently being lifted by tractor beam!
    int   phase = 1;            // 1=Descending, 2=ActiveCombat/Abducting, 3=Crashing, 4=Destroyed
    bool  aliensSpawned = false;
};

struct GrayAlienEntity {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float health = 145.0f;
    float damageFlash = 0.0f;
    float shotCooldown = 1.4f;
    float meleeCooldown = 0.8f;
    bool  alive = true;
};

struct UfoInvasionState {
    bool  onLadder = false;
    float dishYaw = 0.0f;
    float prevDishYaw = 0.0f;
    float uplinkBeamTimer = 0.0f;
    bool  active = false;
    bool  completed = false;
    int   ufosDestroyed = 0;
    std::vector<AlienUfo> ufos;
    std::vector<GrayAlienEntity> aliens;
};

struct RainbowCloudCityState {
    bool  bridgeActive = false;
    bool  inCloudRealm = false;      // Only granted by using the Rainbow Bridge Teleporter (prevents flying up from below!)
    float bridgeBuildProgress = 0.0f;
    float gemSpinPhase = 0.0f;
    float prevGemSpinPhase = 0.0f;
    float teleportCooldown = 0.0f;
    float barrierWarnCooldown = 0.0f;
    int   pegasusVehIndices[4] = {-1, -1, -1, -1};
};

struct EvilKitten {
    uint32_t id = 0;
    Vec3  pos{};
    Vec3  prevPos{};
    Vec3  vel{};
    float yaw = 0.0f;
    float prevYaw = 0.0f;
    float walkPhase = 0.0f;
    float prevWalkPhase = 0.0f;
    float strideAmp = 0.0f;
    float prevStrideAmp = 0.0f;
    float scale = 0.72f;
    float health = 38.0f;
    float maxHealth = 38.0f;
    float pounceCooldown = 0.0f;
    float scratchCooldown = 0.0f;
    float hitFlash = 0.0f;
    bool  isOverlord = false; // Giant Crowned Overlord Kitten guarding the Demon Cat Throne!
    bool  alive = true;
    Vec3  furTint{0.10f, 0.09f, 0.12f};
};

struct CatTempleState {
    float portalPhase = 0.0f;
    float prevPortalPhase = 0.0f;
    float teleportCooldown = 0.0f;
    int   kittensDefeated = 0;
    int   fluffyCatVehIdx = -1;
    std::vector<EvilKitten> kittens;
};

struct DinoIslandState {
    bool  questActive = false;
    bool  arrivalHintShown = false;
    bool  boneCollected[6] = {false, false, false, false, false, false};
    Vec3  bonePos[6]{};
    std::string boneName[6];
    float boneSpinPhase = 0.0f;
    float prevBoneSpinPhase = 0.0f;
    bool  skeletalDinoSpawned = false;
    int   skeletalDinoVehIdx = -1;
};

struct Particle {
    Vec3 pos;
    Vec3 vel;
    Vec4 color;
    float size = 0.3f;
    float life = 0.0f;
    float maxLife = 1.0f;
    float type = 0.0f; // 0=smoke, 1=spark/tracer/muzzle, 2=siren/alarm glow
};

class GameWorld {
public:
    void init(CityWorld* city, AudioEngine* audio);
    void update(float dt, const InputState& input, GraphicsSettings& gfx);
    void setValidationCamera(const Vec3& pos, float yaw, float pitch);
    void clearValidationCamera();
    void triggerKaijuDemo(const std::string& mode); // "ocean" or "city" for automated visual verification
    void triggerGhostShipDemo(const std::string& mode); // "chest", "port", or "raid" for automated visual verification
    void triggerSkyAndSlothDemo(const std::string& mode); // "dragons" or "sloth" for automated visual verification
    void triggerVolcanoDemo(); // Active volcanic eruption showcase for automated visual verification
    void triggerLavaBossDemo(const std::string& mode); // "cave" or "city" for automated visual verification
    void triggerPyramidDemo(const std::string& mode); // "island" or "mummy" for automated visual verification
    void triggerSnowDemo(const std::string& mode);    // "cave" or "city" for automated visual verification
    void triggerRainforestDemo(const std::string& mode); // "palace" or "king" for automated visual verification
    void triggerUfoDemo(const std::string& mode);        // "tower", "invasion", or "aliens" for automated visual verification
    void triggerCloudCityDemo(const std::string& mode);  // "temple", "city", or "pegasus" for automated visual verification
    void triggerCatTempleDemo(const std::string& mode);  // "temple", "chamber", or "ride" for automated visual verification
    void triggerTrophyRoomDemo(const std::string& mode); // "all" or "empty" Underground Trophy Hall showcase
    void triggerDinoDemo(const std::string& mode);       // "island", "skull", "ride", or "breakout" showcase
    Vec3 volcanoGemPos() const { return m_lavaBoss.gemPos; }
    Vec3 pirateEggPos() const { return m_kaiju.eggPos; }
    Vec3 fairgroundsChestPos() const { return m_ghostRaid.chestPos; }

    // Frame outputs for Vulkan renderer
    const CameraState& camera() const { return m_camera; }
    const HUDState& hud() const { return m_hud; }
    HUDState& mutableHud() { return m_hud; }
    const std::vector<RenderInstance>& dynamicInstances() const { return m_dynamicInstances; }
    const std::vector<DynamicLight>& dynamicLights() const { return m_dynamicLights; }
    const std::vector<ParticleVertex>& particleVertices() const { return m_particleVertices; }
    const std::vector<DecalInstance>& dynamicDecals() const { return m_dynamicDecals; }
    const std::vector<GpuOceanInteractor>& oceanInteractors() const { return m_oceanInteractors; }
    Vec4 boatWakeData() const { return m_boatWakeData; }
    float simTime() const { return m_simTime; }
    Vec3 playerPos() const { return m_playerPos; }
    float playerYaw() const { return m_playerYaw; }
    int activeVehicleIdx() const { return m_activeVehicleIdx; }
    const Vehicle* activeVehicle() const {
        return (m_activeVehicleIdx >= 0 && static_cast<size_t>(m_activeVehicleIdx) < m_vehicles.size())
            ? &m_vehicles[static_cast<size_t>(m_activeVehicleIdx)]
            : nullptr;
    }
    void showNotificationBanner(const std::string& text, float durationSec = 4.0f) {
        m_hud.statusBanner = text;
        m_bannerTimer = durationSec;
    }

private:
    CityWorld* m_city = nullptr;
    AudioEngine* m_audio = nullptr;

    float m_simTime = 0.0f;
    CameraState m_camera;
    HUDState m_hud;
    bool m_validationCamActive = false;
    Vec3 m_validationCamPos{};
    float m_validationCamYaw = 0.0f;
    float m_validationCamPitch = 0.0f;

    // Player state
    Vec3 m_playerPos{0.0f, 2.4f, 0.0f};
    Vec3 m_playerPrevPos{0.0f, 2.4f, 0.0f};
    Vec3 m_playerVel{0.0f, 0.0f, 0.0f};
    float m_playerYaw = 0.0f;
    float m_playerPrevYaw = 0.0f;
    float m_playerWalkPhase = 0.0f;
    float m_playerPrevWalkPhase = 0.0f;
    float m_playerStrideAmp = 0.0f;
    float m_playerPrevStrideAmp = 0.0f;
    float m_playerPrevAimPitch = 0.0f;
    bool m_playerGrounded = true;
    int m_activeVehicleIdx = -1; // index into m_vehicles (-1 if on foot)
    int m_activeAnimalIdx = -1;  // index into m_animals when riding a Giraffe or Elephant (-1 if not riding)
    float m_animalJumpVel = 0.0f;
    float m_animalJumpOffset = 0.0f;
    float m_prevAnimalJumpOffset = 0.0f;
    float m_animalStompCooldown = 0.0f;
    float m_baseLaserCooldown = 0.0f; // Recharge timer for Secret Underground Base Prototype Laser Gun pickup
    bool  m_trophyCloudCity    = false; // Unlocked upon visiting Floating Cloud City / riding Pegasus
    bool  m_trophyCatTemple    = false; // Unlocked upon entering Evil Kitten Chamber / riding Giant Fluffy Cat
    bool  m_trophyZooRescue    = false; // Unlocked upon completing Zoo Animal Rescue mini-game
    bool  m_trophyDelivery     = false; // Unlocked upon completing Express Delivery mini-game
    bool  m_trophyHeist        = false; // Unlocked upon completing a Store/Bank Heist or big Casino win
    bool  m_trophyDinoIsland   = false; // Unlocked upon resurrecting the Giant Skeletal Dinosaur on Dinosaur Island
    bool  m_trophyDinoBreakout = false; // Unlocked upon containing all 6 escaped dinosaurs in Dinosaur Breakout!
    bool m_debugFlyMode = false;
    float m_debugFlySpeed = 36.0f;

    // Weather & rain simulation timers (reset cleanly in init())
    float m_lightningCooldown = 5.0f;
    float m_lightningTimer = 0.0f;
    float m_rainAccum = 0.0f;
    float m_splatAccum = 0.0f;

    // Frame counter & throttled audio proximity / foley cadence cache
    uint32_t m_frameCounter = 0;
    float m_oceanAudioTimer = 0.0f;
    float m_cachedOceanProx = 0.0f;
    float m_footstepPhaseLast = 0.0f;
    float m_wildlifeAudioTimer = 2.5f;
    float m_screamCooldown = 0.0f;
    float m_hornCooldown = 0.0f;
    bool  m_wasSwimming = false;
    Vec3  m_prevCamPos{};

    // Heist & Robbery state
    int m_playerCash = 500;
    int m_activeRobberyStoreIdx = -1;
    float m_robberyProgress = 0.0f;
    std::vector<float> m_storeCooldowns;
    std::vector<float> m_storeAlarmTimers;

    // Weapons (0=Pistol, 1=Rifle, 2=Shotgun, 3=RPG, 4=Pulse Laser Gun, 5=Ancient Flamethrower, 6=Alien Plasma Rifle)
    WeaponType m_weapon = WeaponType::AssaultRifle;
    int m_magAmmo[7] = {15, 30, 8, 1, 50, 150, 100};
    int m_reserveAmmo[7] = {120, 240, 48, 24, 500, 450, 900};
    bool m_hasFlamethrower = false;
    bool m_hasPlasmaRifle = false;
    float m_flamethrowerAudioCooldown = 0.0f;
    float m_flamethrowerLightTimer = 0.0f;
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

    // Police Station HQ Swarm & Police Attack Helicopter Gunship state
    bool  m_policeStationAlerted = false;
    int   m_policeSwarmRemaining = 0;
    float m_policeSwarmWaveTimer = 0.0f;
    float m_policeSwarmCooldown  = 0.0f;
    int   m_policeHeliIdx        = -1;
    float m_policeHeliRespawnTimer = 0.0f;
    float m_policeHeliOrbitAngle = 0.0f;
    float m_policeHeliBurstTimer = 0.0f;
    float m_policeHeliBurstCooldown = 1.5f;
    float m_policeHeliShotTimer  = 0.0f;

    // Amusement Park Live Ride Animation State
    float m_ferrisAngle = 0.0f;
    float m_prevFerrisAngle = 0.0f;
    float m_carouselAngle = 0.0f;
    float m_prevCarouselAngle = 0.0f;
    float m_coasterProgress = 0.0f; // 0..trackCount continuous spline index
    float m_prevCoasterProgress = 0.0f;
    float m_coasterSpeed = 8.0f;
    float m_dropTowerY = 0.7f;
    float m_prevDropTowerY = 0.7f;
    float m_dropTowerTimer = 0.0f;
    uint8_t m_dropTowerPhase = 0; // 0=boarding, 1=climb, 2=pauseTop, 3=freefall, 4=brake

    // Player Active Fairground Ride State (-1 = None, 0 = Ferris Wheel, 1 = Carousel, 2 = Roller Coaster, 3 = Sky-Drop Tower)
    int     m_activeRideType = -1;
    uint8_t m_activeRideSlot = 0;
    uint8_t m_activeRideSubSeat = 0;
    Vec3    m_rideExitPos{};
    Vec3    m_rideFwd{0.0f, 0.0f, 1.0f};
    float   m_rideSpeedMs = 0.0f;
    float   m_rideCheerPhase = 0.0f;
    float   m_prevRideCheerPhase = 0.0f;

    // Central Park Elevator -> Large Underground Base State
    float   m_parkElevY = 0.0f;
    float   m_prevParkElevY = 0.0f;
    int     m_parkElevState = 0; // 0=surface, 1=descending, 2=underground, 3=ascending
    float   m_parkElevT = 0.0f;
    bool    m_playerInParkElevator = false;

    // Automatic Bi-Parting Sliding Glass Doors (Hotel, Banks, Jewelry Stores, Corner Stores, Hospital, Police, School)
    struct AutomaticDoorState {
        float openAmount = 0.0f;
        float prevOpenAmount = 0.0f;
        float holdTimer = 0.0f;
        float soundCooldown = 0.0f;
        bool  sensorActive = false;
    };
    std::vector<AutomaticDoorState> m_doorStates;

    // Opt-In Express Delivery Mini-Game State (starts ONLY when player presses [E] at Delivery Depot!)
    bool m_deliveryActive = false;
    int m_deliveryDropIdx = 0;
    int m_deliveryTotalDrops = 5;
    float m_deliveryTimer = 0.0f;
    int m_deliveryEarnings = 0;
    std::vector<int> m_deliveryRoute;

    // Opt-In Escaped Zoo Animal Rescue & Dinosaur Breakout Quest State (starts ONLY when player presses [E] at Kiosk!)
    bool m_zooRescueActive = false;
    bool m_dinoBreakoutMode = false;
    float m_zooRescueTimer = 0.0f;
    int m_zooRescueCaptured = 0;
    int m_zooRescueEarnings = 0;
    std::vector<EscapedZooAnimal> m_escapedAnimals;

    // Opt-In Grand Royal Casino Interactive Table State (starts ONLY when player presses [E] at a table/machine!)
    int m_casinoActiveGame = 0; // 0=None, 1=Slots, 2=Blackjack, 3=Roulette
    int m_casinoBet = 100;
    int m_casinoLastPayout = 0;
    int m_casinoPhase = 0; // 0=betting/ready, 1=playing/spinning, 2=resolved
    std::string m_casinoStatus;
    int m_slotReels[3] = {5, 5, 5};
    int m_slotFinalReels[3] = {5, 5, 5};
    float m_slotSpinTimer = 0.0f;
    std::vector<int> m_bjDeck;
    std::vector<int> m_bjPlayerHand;
    std::vector<int> m_bjDealerHand;
    bool m_bjDoubled = false;
    int m_rouletteBetChoice = 0;
    int m_rouletteResultNum = 7;
    int m_rouletteFinalNum = 7;
    float m_rouletteSpinTimer = 0.0f;

    // Entities
    std::vector<Vehicle> m_vehicles;
    std::vector<Pedestrian> m_peds;
    std::vector<Animal> m_animals;
    std::vector<Bird> m_birds;
    std::vector<CaveBat> m_caveBats;
    std::vector<GraveyardZombie> m_zombies;
    std::vector<GraveyardGhost> m_ghosts;
    std::vector<Squirrel> m_squirrels;
    std::vector<BeeHiveEntity> m_beeHives;
    std::vector<FishEntity> m_fish;
    std::vector<RideRider> m_rideRiders;
    std::vector<Projectile> m_projectiles;
    std::vector<Particle> m_particles;
    std::vector<FallingProp> m_fallingProps;
    std::vector<WaterGeyser> m_waterGeysers;
    std::vector<LaserBeamFx> m_laserBeams;
    int m_buildingsDestroyed = 0;
    int m_propsDestroyed = 0;

    // Per-frame render outputs
    std::vector<RenderInstance> m_dynamicInstances;
    std::vector<DynamicLight> m_dynamicLights;
    std::vector<ParticleVertex> m_particleVertices;
    std::vector<DecalInstance> m_dynamicDecals;
    std::vector<GpuOceanInteractor> m_oceanInteractors;
    std::vector<GpuOceanInteractor> m_pendingOceanImpulses; // One-frame bullet splashes & water explosions
    uint32_t m_decalRingCursor = 0;
    Vec4 m_boatWakeData{0.0f, 0.0f, 0.0f, 0.0f};

    // Zero-allocation per-frame 64x64 flat spatial hash for dynamic vehicles & pedestrians
    static constexpr int DYN_GRID_DIM = 64;
    static constexpr int DYN_GRID_CELLS = DYN_GRID_DIM * DYN_GRID_DIM;
    static constexpr float DYN_GRID_MIN = -1200.0f;
    static constexpr float DYN_GRID_INV_CELL = static_cast<float>(DYN_GRID_DIM) / 2400.0f;

    struct FlatSpatialGrid {
        std::array<int32_t, DYN_GRID_CELLS> head{};
        std::vector<int32_t> next;

        void clear(size_t entityCount) {
            head.fill(-1);
            next.assign(entityCount, -1);
        }
        static int cellCoord(float v) {
            int c = static_cast<int>(std::floor((v - DYN_GRID_MIN) * DYN_GRID_INV_CELL));
            return std::clamp(c, 0, DYN_GRID_DIM - 1);
        }
        void insert(int32_t idx, float x, float z) {
            const int cell = cellCoord(z) * DYN_GRID_DIM + cellCoord(x);
            next[static_cast<size_t>(idx)] = head[static_cast<size_t>(cell)];
            head[static_cast<size_t>(cell)] = idx;
        }
        template <typename Fn>
        void query(float minX, float minZ, float maxX, float maxZ, Fn&& fn) const {
            const int gx0 = cellCoord(minX);
            const int gx1 = cellCoord(maxX);
            const int gz0 = cellCoord(minZ);
            const int gz1 = cellCoord(maxZ);
            for (int gz = gz0; gz <= gz1; ++gz) {
                const int row = gz * DYN_GRID_DIM;
                for (int gx = gx0; gx <= gx1; ++gx) {
                    for (int32_t idx = head[static_cast<size_t>(row + gx)]; idx >= 0; idx = next[static_cast<size_t>(idx)]) {
                        fn(idx);
                    }
                }
            }
        }
    };

    FlatSpatialGrid m_vehGrid;
    FlatSpatialGrid m_pedGrid;

    struct LightCandidate { float dSq; size_t idx; };
    std::vector<LightCandidate> m_lightCandidates;
    std::vector<uint32_t> m_scratchPropIndices;
    std::vector<uint32_t> m_scratchSignalIndices;
    std::vector<uint32_t> m_scratchLampIndices;
    KaijuState m_kaiju{};
    PirateGhostRaidState m_ghostRaid{};
    std::vector<WildDragon> m_wildDragons;
    VolcanoState m_volcano{};
    LavaBossState m_lavaBoss{};
    DesertPyramidState m_pyramid{};
    SnowBossState m_snowBoss{};
    RainforestIslandState m_rainforest{};
    UfoInvasionState m_ufoInvasion{};
    RainbowCloudCityState m_cloudCity{};
    CatTempleState m_catTemple{};
    DinoIslandState m_dinoIsland{};

    void rebuildDynamicSpatialGrids();

    void spawnDynamicDecal(DecalType type, const Vec3& pos, const Vec3& normal, const Vec3& forwardHint,
                           float sizeX, float depthY, float sizeZ, const Vec4& colorAlpha,
                           float roughOverride, float normStr);

    void spawnInitialWorldEntities();
    void updatePlayerOnFoot(float dt, const InputState& input);
    void updateDebugFly(float dt, const InputState& input);
    void updateStoreRobberies(float dt, const InputState& input);
    void updateVehiclePhysics(Vehicle& v, float dt, float throttle, float steer, bool handbrake, bool boost);
    void updateTankPhysics(Vehicle& t, float dt, float throttle, float steer, const InputState& input);
    void updateJetPhysics(Vehicle& j, float dt, const InputState& input);
    void updateDragonPhysics(Vehicle& d, float dt, const InputState& input);
    void updatePegasusPhysics(Vehicle& p, float dt, const InputState& input);
    void updateFluffyCatPhysics(Vehicle& c, float dt, const InputState& input);
    void updateSkeletalDinoPhysics(Vehicle& sd, float dt, const InputState& input);
    void spawnSkeletalDino(const Vec3& pos, float yaw, bool autoMount = false);
    void updateFriendlyKaijuPhysics(Vehicle& k, float dt, const InputState& input);
    void spawnFriendlyKaiju(const Vec3& pos, float yaw, bool autoMount = false);
    void spawnMagmaDragonAtVolcano();
    void updateHeliPhysics(Vehicle& h, float dt, const InputState& input);
    void updateAnimals(float dt);
    void updateBirds(float dt);
    void updateCaveBats(float dt);
    void updateGraveyardSupernatural(float dt, float timeOfDay);
    void updateSquirrels(float dt);
    void updateBeeHives(float dt);
    void updateFish(float dt);
    void updateParkElevator(float dt, const InputState& input);
    void updateAutomaticDoors(float dt);
    bool resolveAutomaticDoorCollision(Vec2& posXZ, float radius, float entityY, Vec2* outNormal = nullptr) const;
    void updateAmusementPark(float dt);
    void updatePirateEggAndKaiju(float dt, const InputState& input);
    void awakenOceanKaiju(bool instantCityRampage = false);
    bool rayHitKaiju(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const;
    void damageKaiju(float dmg, const Vec3& hitPos, bool fromPlayer);
    void updatePirateChestAndGhostShip(float dt, const InputState& input);
    void summonPirateGhostShip(bool instantDockedRaid = false);
    bool rayHitGhostShip(const Vec3& orig, const Vec3& dir, float maxDist, float& outT) const;
    void damageGhostShip(float dmg, const Vec3& hitPos, bool fromPlayer);
    void damageGhostPirate(int pirateIdx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void updateWildDragons(float dt);
    bool rayHitWildDragon(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, int& outIdx) const;
    void damageWildDragon(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void updateVolcanoAndEruptions(float dt);
    void updateVolcanoGemAndLavaMonster(float dt, const InputState& input);
    void awakenLavaMonster(bool instantCityRampage = false);
    bool rayHitLavaMonster(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const;
    void spawnMiniLavaMonsters(const Vec3& spawnOrigin, int count);
    void damageLavaMonster(float dmg, const Vec3& hitPos, bool fromPlayer);
    void damageMiniLavaMonster(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void updateDesertPyramidAndMummy(float dt, const InputState& input);
    void awakenMagicalMummy(bool demoGrown = false);
    bool rayHitMummy(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const;
    void damageMummy(float dmg, const Vec3& hitPos, bool fromPlayer);
    void damageSkeleton(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void spawnPyramidSkeletons(const Vec3& spawnOrigin, int count);
    void updateSnowIslandAndYeti(float dt, const InputState& input);
    void awakenSnowMonster(bool instantCityRampage = false);
    bool rayHitSnowMonster(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const;
    void damageSnowMonster(float dmg, const Vec3& hitPos, bool fromPlayer);
    void damageEvilSnowman(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void spawnEvilSnowmen(const Vec3& spawnOrigin, int count);
    void updateRainforestIslandAndTigerKing(float dt, const InputState& input, GraphicsSettings& gfx);
    void unlockJunglePalaceAndAwakenTigerKing(bool demoOutside = false);
    bool rayHitTigerKing(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, bool& outWeakspot) const;
    void damageTigerKing(float dmg, const Vec3& hitPos, bool fromPlayer);
    void damageGuardianTiger(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void updateRadioTowerAndUfoInvasion(float dt, const InputState& input);
    void updateRainbowTempleAndCloudCity(float dt, const InputState& input);
    void spawnEvilKittens();
    void updateCatTempleAndEvilKittens(float dt, const InputState& input);
    void updateDinoIslandAndSkeletalDino(float dt, const InputState& input);
    void damageEvilKitten(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void triggerUfoSwarmInvasion(bool instantLowOrbit = false);
    bool rayHitUfo(const Vec3& orig, const Vec3& dir, float maxDist, float& outT, int& outIdx) const;
    void damageUfo(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void damageGrayAlien(int idx, float dmg, const Vec3& hitPos, bool fromPlayer);
    void spawnGrayAliensFromWreck(const Vec3& crashPos, int count);
    int  findNearestFairgroundRide(Vec3& outBoardPos, float& outDist) const;
    bool tryBoardOrExitFairgroundRide();
    void exitFairgroundRide(bool showBanner);
    void updateAmbulanceSystem(float dt);
    void updateMiniGames(float dt, const InputState& input);
    void updateCasinoSession(float dt, const InputState& input);
    void startDeliveryMiniGame();
    void cancelDeliveryMiniGame(const char* reason);
    void startZooRescueMiniGame();
    void startDinoBreakoutQuest();
    void cancelZooRescueMiniGame(const char* reason);
    void openCasinoGame(int gameType);
    void closeCasinoGame();
    bool isCityAttackActive() const;
    bool getPoliceDefenseTarget(const Vec3& fromPos, bool preferWaterTarget,
                                Vec3& outMovePos, Vec3& outAimPos,
                                int& outTargetKind, float& outStandOffDist) const;
    void triggerPoliceStationSwarm(const char* reason);
    void updatePoliceHeliAI(Vehicle& h, float dt, bool& anyPoliceHasLOS);
    void updateBoatPhysics(Vehicle& b, float dt, float throttle, float steer);
    void updateDestructibles(float dt);
    void damageEnvironmentAt(const Vec3& pos, float radius, float maxDamage, bool fromPlayer);
    void smashPropsAlongMotion(const Vec3& pos, const Vec3& vel, float radius, bool heavyVehicle, bool awardScore);
    void spawnBuildingRubble(const Vec3& center, const Vec3& bScale, int count, bool permanentMound);
    void updateTrafficAI(float dt);
    void updatePedestrians(float dt);
    void updatePoliceSystem(float dt);
    void updateWeaponsAndProjectiles(float dt, const InputState& input);
    void updateParticles(float dt);
    void updateCamera(float dt, const InputState& input);
    void tryEnterOrExitVehicle();
    bool tryMountOrDismountAnimal();
    void updateMountedAnimal(float dt, const InputState& input);
    int  findNearestRideableAnimal(float& outDist) const;
    void fireWeapon(bool fromPlayer, const Vec3& origin, const Vec3& dir, WeaponType type, bool fromPolice = false);
    void addWantedHeat(float amount, const char* reason);
    void spawnParticle(const Vec3& pos, const Vec3& vel, const Vec4& color, float size, float life, float type);
    void spawnExplosion(const Vec3& pos, float scale = 1.0f, bool fromPlayer = true);
    void appendCharacterInstances(
        const Vec3& pos, const Vec3& prevPos, float yaw, float prevYaw,
        float walkPhase, float prevWalkPhase, float strideAmp, float prevStrideAmp,
        float aimPitch, float prevAimPitch, float heightScale,
        const Vec3& skinCol, const Vec3& shirtCol, const Vec3& pantsCol, const Vec3& hairCol,
        uint8_t hairStyle, uint8_t torsoStyle, bool drawWeapon,
        bool ragdolled = false, float ragPitch = 0.0f, float ragRoll = 0.0f,
        float prevRagPitch = 0.0f, float prevRagRoll = 0.0f,
        float ragBlend = 0.0f, float prevRagBlend = 0.0f,
        float ragFlailPhase = 0.0f, float prevRagFlailPhase = 0.0f,
        float ragFlailAmp = 0.0f, float prevRagFlailAmp = 0.0f, float ragPoseSeed = 0.0f,
        bool isSwimming = false,
        float spectralEmissive = 0.0f);
    void triggerPedRagdoll(Pedestrian& ped, const Vec3& impulseVel, float spinScale, bool killIfDead);
    void buildRenderOutputs(const GraphicsSettings& gfx);
};

} // namespace gtip
