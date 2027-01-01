// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "math.h"
#include <cstdint>
#include <vector>
#include <string>

namespace gtip {

// Standard PBR + GPU-Skinned vertex (80 bytes, 16-byte aligned)
struct Vertex {
    Vec3 pos;
    Vec3 normal;
    Vec4 tangent;   // xyz = tangent, w = handedness
    Vec2 uv;
    Vec4 color;     // rgb = per-vertex tint, a = ambient occlusion
    Vec4 boneData;  // x = boneIdA, y = weightA, z = boneIdB, w = weightB (weightA+weightB=0 => rigid)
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
    BankBuilding,
    JewelryStore,
    CornerStore,
    BridgeDeck,
    PierWood,
    StreetLamp,
    TrafficLight,
    TrafficSignalBulb,
    TreeTrunk,
    TreeCanopy,
    PalmTrunk,
    PalmFronds,
    BushCluster,
    FireHydrant,
    Mailbox,
    BusStop,
    BenchProp,
    TrashBin,
    CrateProp,
    SportsCarBody,
    SedanBody,
    MuscleCarBody,
    SUVBody,
    PickupTruckBody,
    SemiBoxTruckBody,
    PoliceCarBody,
    CarWheel,
    TruckWheel,
    SpeedBoatHull,
    PatrolBoatHull,
    CharHead,
    CharHairShort,
    CharHairLong,
    CharCap,
    CharTorsoShirt,
    CharTorsoJacket,
    CharLegsPants,
    WeaponRifle,
    WeaponRocketLauncher,
    TankHull,
    TankTurret,
    FighterJet,
    HelicopterBody,
    HelicopterRotor,
    Bomb,
    Missile,
    RubbleChunk,
    EnterableHall,
    PineTrunk,
    PineCanopy,
    WillowTrunk,
    WillowCanopy,
    BirchTrunk,
    BirchCanopy,
    CypressTrunk,
    CypressCanopy,
    BlossomTrunk,
    BlossomCanopy,
    PoliceStation,
    FerrisWheelFrame,
    FerrisWheelRim,
    FerrisGondola,
    CarouselCanopy,
    CarouselHorse,
    CoasterPillar,
    CoasterCar,
    DropTowerMast,
    DropTowerRing,
    CarnivalBooth,
    AnimalSquirrel,
    BeeHive,
    ZooFence,
    AnimalElephant,
    AnimalGiraffe,
    AnimalLion,
    AnimalBear,
    AnimalZebra,
    AnimalPenguin,
    AnimalDeer,
    BirdPigeon,
    BirdGull,
    Hospital,
    AmbulanceBody,
    Tombstone,
    GraveMausoleum,
    CemeteryGate,
    BeachBar,
    BeachUmbrella,
    RainUmbrella,
    AnimalDog,
    AnimalCat,
    HotelCasino,
    SlotMachine,
    CasinoTable,
    DeliveryKiosk,
    DeliveryPackage,
    RangerKiosk,
    SeaCave,
    CoralReefCluster,
    Fish,
    ParkElevatorPavilion,
    ParkElevatorCabin,
    UndergroundBase,
    AnimalSloth,
    SchoolBuilding,
    WeaponLaserGun,
    DragonBody,
    DragonWingL,
    DragonWingR,
    Fireball,
    CaveBat,
    GraveyardGhost,
    SlidingDoorPanel,
    SlidingDoorGlass,
    CliffBoulder,
    CliffDebrisCluster,
    DinoTRex,
    DinoTriceratops,
    DinoBrachiosaurus,
    AnimalTiger,
    WaterDragonBody,
    DragonWingMembrane,
    WaterDragonWingMembrane,
    KaijuEgg,
    KaijuTitan,
    PirateChestBase,
    PirateChestLid,
    GhostShipHull,
    GhostShipSails,
    PirateTricorn,
    PirateCutlass,
    VolcanoMagicGem,
    LavaMonsterRock,
    LavaMonsterCore,
    HauntedPyramid,
    PyramidDoor,
    PyramidGem,
    MummyBody,
    MummyCore,
    SkeletonBody,
    WeaponFlamethrower,
    IceCave,
    IceMagicDiamond,
    IcePrison,
    YetiBody,
    YetiCore,
    EvilSnowman,
    JunglePalace,
    JunglePalaceDoor,
    GlowingLeaf,
    RoyalCrown,
    RadioTower,
    SatelliteDish,
    UfoSaucer,
    GrayAlien,
    WeaponPlasmaRifle,
    SkullBomb,
    RainbowTemple,
    RainbowBridgeSeg,
    CloudIsland,
    CloudCastle,
    PegasusBody,
    PegasusWingL,
    PegasusWingR,
    CatTemple,
    CatChamber,
    DinoSkullAltar,
    DinoBone,
    DinoSkeletalTRex,
    WaterGrid,
    TerrainPatch,
    DecalCube,
    Count
};

// Maps cleanly to 8 mipmapped 1024x1024 PBR texture array layers + procedural shading modes
enum class MaterialType : uint32_t {
    Asphalt = 0,          // Layer 0
    Concrete = 1,         // Layer 1
    GlassFacade = 2,      // Layer 2 + Cubemap Interior Mapping
    BrickFacade = 3,      // Layer 3 + Cubemap Interior Mapping on windows
    MarbleStorefront = 4, // Layer 4 + Bank/Jewelry Showcase Interior Mapping
    WoodMetal = 5,        // Layer 5
    Foliage = 6,          // Layer 6
    FabricSkin = 7,       // Layer 7
    CarPaint = 8,         // Layer 7 micro-flake + Automotive Clearcoat
    ChromeMetal = 9,      // Layer 5 brushed/polished chrome
    EmissiveNeon = 10,    // Self-illuminated signs/lights/traffic bulbs
    TerrainGrass = 11,    // Layer 6 grass/park turf
    Fur = 12              // Dedicated PBR Animal Fur (anisotropic micro-strands, multi-scatter SSS & backlit grazing sheen)
};

enum class DecalType : uint32_t {
    CrosswalkZebra = 0,
    StopLineArrow = 1,
    ManholeCover = 2,
    StormDrain = 3,
    OilPuddle = 4,
    AsphaltCrackPatch = 5,
    BuildingContactGrime = 6,
    TireSkidmark = 7,
    BulletImpact = 8,
    ExplosionScorch = 9
};

struct DecalInstance {
    Mat4 model;
    Mat4 invModel;
    Vec4 colorAlpha{1.0f, 1.0f, 1.0f, 1.0f};
    DecalType type = DecalType::CrosswalkZebra;
    float roughnessOverride = 0.55f;
    float normalStrength = 0.75f;
    float seed = 0.0f;
};

struct RenderInstance {
    Mat4 model;
    Mat4 prevModel;
    Vec4 albedoTint{1.0f, 1.0f, 1.0f, 1.0f}; // rgb tint, a = roughness override (<0 uses texture)
    Vec4 pbrParams{0.5f, 0.0f, 0.0f, 0.0f};       // x=roughness, y=metallic, z=emissive, w=materialType
    Vec4 animParams{0.0f, 0.0f, 0.0f, 0.0f};      // x=walkPhase, y=strideAmp, z=aimPitch/seed, w=skinFlag(>0.5 skinned)
    Vec4 prevAnimParams{0.0f, 0.0f, 0.0f, 0.0f};  // Previous-frame animParams for exact TAA motion vectors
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
    float type; // 0=soft smoke/spray, 1=bright spark/muzzle/tracer, 2=siren/alarm glow
    float pad[3];
};

struct CameraState {
    Vec3 position{0.0f, 5.0f, 20.0f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    float fovY = 62.0f * DEG2RAD;
    float nearZ = 0.35f;
    float farZ = 1800.0f;
    float yaw = 0.0f;
    float pitch = -0.15f;
    bool firstPerson = false;
};

enum class WeatherType : uint32_t {
    Clear = 0,
    PartlyCloudy = 1,
    Foggy = 2,
    Rainy = 3,
    Count = 4
};

enum class WireframeMode : uint32_t {
    Off = 0,
    Wireframe = 1,       // Pure depth-tested wireframe world
    MagentaOverlay = 2,  // Dark magenta wireframe overlaid on top of the normal view
    Count = 3
};

struct GraphicsSettings {
    bool enableDynamicGI = true;
    bool enableCSM = true;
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
    WeatherType weather = WeatherType::PartlyCloudy;
    WireframeMode wireframeMode = WireframeMode::Off;
    float cloudCoverage = 0.54f;
    float fogDensity = 0.0011f;
    float rainIntensity = 0.0f;    // Live smoothed 0..1 rain rate
    float wetness = 0.0f;          // Live smoothed 0..1 accumulated surface wetness & puddle depth
    float fogWeatherBoost = 0.0f;  // Live smoothed 0..1 coastal marine fog bank intensity
    float lightningFlash = 0.0f;   // Live storm lightning pulse 0..1
    float cloudTypeBias = 0.65f;   // 0=Stratus, 0.5=Stratocumulus, 1.0=Towering Cumulus/Cumulonimbus
    float windSpeedX = 8.5f;
    float windSpeedZ = -4.2f;
    float exposureBias = 0.0f;
    int debugViewMode = 0; // 0=Final, 1..18=Offscreen/PostFX/Clouds/Wetness/RVT-Pages Visualizer
    bool debugMenuOpen = false;
    int debugMenuHover = -1;
    bool resetButtonHover = false;
    bool worldResetRequested = false;
};

static constexpr int DEBUG_VIEW_COUNT = 19;

inline const char* getDebugViewLabel(int mode) {
    static const char* kLabels[DEBUG_VIEW_COUNT] = {
        "00 FINAL LIT + POST-FX",
        "01 G-BUFFER ALBEDO",
        "02 G-BUFFER WORLD NORMALS",
        "03 G-BUFFER ROUGH/METAL/COAT",
        "04 G-BUFFER EMISSIVE + ROOMS",
        "05 G-BUFFER MOTION VECTORS",
        "06 LINEARIZED SCENE DEPTH",
        "07 32-BIT VBAO (BLURRED)",
        "08 SDSM CSM CASCADE SPLITS",
        "09 SCREEN-SPACE REFLECTIONS",
        "10 SSR CONFIDENCE MASK",
        "11 DYNAMIC GI / ENV PROBE",
        "12 HDR BLOOM BUFFER",
        "13 GLARE + LENS FLARE ONLY",
        "14 4-CASCADE SHADOW MAPS",
        "15 2X2 SPLIT INSPECTOR",
        "16 SIGGRAPH VOLUMETRIC CLOUDS",
        "17 RAIN WETNESS + PUDDLE MAP",
        "18 VIRTUAL TEXTURE PAGES (RVT)"
    };
    if (mode < 0 || mode >= DEBUG_VIEW_COUNT) return kLabels[0];
    return kLabels[mode];
}

struct DebugDropdownLayout {
    float x = 0.0f;
    float y = 14.0f;
    float w = 396.0f;
    float headerH = 28.0f;
    float rowH = 22.0f;
    float listY = 44.0f;
    float listH = 22.0f * float(DEBUG_VIEW_COUNT) + 8.0f;
    // Dedicated top-bar Reset World button right beside the Debug header + inside the dropdown!
    float resetX = 0.0f;
    float resetY = 14.0f;
    float resetW = 134.0f;
    float resetH = 28.0f;
    float menuResetY = 44.0f;
    float menuResetH = 26.0f;

    static DebugDropdownLayout compute(float screenW, float screenH) {
        DebugDropdownLayout l{};
        l.resetW = 136.0f;
        const float gap = 8.0f;
        const float maxTotalW = (screenW - 40.0f > 320.0f) ? (screenW - 40.0f) : 320.0f;
        const float availW = maxTotalW - l.resetW - gap;
        l.w = (availW < 396.0f) ? ((availW > 260.0f) ? availW : 260.0f) : 396.0f;
        const float totalW = l.w + gap + l.resetW;
        l.x = (screenW - totalW) * 0.5f;
        l.y = 14.0f;
        l.headerH = 28.0f;
        l.resetX = l.x + l.w + gap;
        l.resetY = l.y;
        l.resetH = l.headerH;
        const float maxListH = (screenH - 116.0f > 180.0f) ? (screenH - 116.0f) : 180.0f;
        const float fitRow = std::floor((maxListH - 8.0f) / float(DEBUG_VIEW_COUNT));
        l.rowH = (fitRow < 22.0f) ? ((fitRow > 14.0f) ? fitRow : 14.0f) : 22.0f;
        l.listY = l.y + l.headerH + 2.0f;
        l.listH = l.rowH * float(DEBUG_VIEW_COUNT) + 8.0f;
        l.menuResetY = l.listY + l.listH + 2.0f;
        l.menuResetH = 26.0f;
        return l;
    }

    bool hitHeader(float px, float py) const {
        return px >= x && px <= (x + w) && py >= y && py <= (y + headerH);
    }
    bool hitResetBtn(float px, float py) const {
        return px >= resetX && px <= (resetX + resetW) && py >= resetY && py <= (resetY + resetH);
    }
    bool hitMenuResetBtn(float px, float py) const {
        return px >= (x + 3.0f) && px <= (x + w - 3.0f) && py >= menuResetY && py <= (menuResetY + menuResetH);
    }
    bool hitList(float px, float py) const {
        return px >= x && px <= (x + w) && py >= listY && py <= (menuResetY + menuResetH + 22.0f);
    }
    int hitRowIndex(float px, float py) const {
        if (px < x || px > (x + w) || py < listY || py > (listY + listH)) return -1;
        const float relY = py - (listY + 4.0f);
        if (relY < 0.0f) return -1;
        const int idx = static_cast<int>(relY / rowH);
        return (idx >= 0 && idx < DEBUG_VIEW_COUNT) ? idx : -1;
    }
};

enum class WeaponType : uint32_t {
    Pistol = 0,
    AssaultRifle = 1,
    Shotgun = 2,
    RocketLauncher = 3,
    LaserGun = 4,
    Flamethrower = 5,
    PlasmaRifle = 6
};

struct MinimapBlip {
    float worldX = 0.0f;
    float worldZ = 0.0f;
    uint32_t kind = 0; // 0=car, 1=police, 2=boat, 3=policeBoat, 4=ped, 5=Bank, 6=Jewelry, 7=Store, 8=Tank, 9=Jet, 10=Helicopter, 11=Zoo, 12=Park, 13=Enterable, 14=PoliceStation, 15=AmusementPark, 16=PoliceHeli, 17=Hospital, 18=Graveyard, 19=BeachBar, 20=Ambulance, 21=HotelCasino, 22=DeliveryDepot, 23=ZooRanger, 24=MiniGameTarget, 25=SeaCave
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
    bool inTank = false;
    bool inJet = false;
    bool inHeli = false;
    bool inDragon = false;
    bool inMagmaDragon = false;
    bool inSkeletalDragon = false;
    bool inPegasus = false;
    bool inFluffyCat = false;
    bool inSkeletalDino = false;
    bool inKaiju = false;
    bool debugFlyMode = false;
    float debugFlySpeed = 36.0f;
    float speedKmh = 0.0f;
    float altitudeM = 0.0f;
    float vehicleWeaponReady = 1.0f; // 0..1 reload bar for tank cannon / jet missiles
    int buildingsDestroyed = 0;
    int propsDestroyed = 0;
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
    int terrainNodeCount = 0;
    int terrainMaxLod = 6;
    int activeDecalCount = 0;
    int score = 0;
    int cash = 500;
    bool robbingActive = false;
    float robberyProgress = 0.0f; // 0..1
    std::string robberyTargetName;
    Vec3 playerPos{};
    float playerYaw = 0.0f;
    std::string statusBanner;
    std::string interactPrompt;

    // Opt-In Active Mini-Game HUD (0=None, 1=Express Delivery, 2=Escaped Zoo Animal Capture)
    int miniGameType = 0;
    std::string miniGameTitle;
    std::string miniGameObjective;
    float miniGameTimerSec = 0.0f;
    float miniGameDistM = 0.0f;
    int miniGameCompleted = 0;
    int miniGameTotal = 0;
    int miniGameEarnings = 0;

    // Opt-In Interactive Casino Table HUD (0=None, 1=Slots, 2=Blackjack, 3=Roulette)
    int casinoGameType = 0;
    int casinoBet = 100;
    int casinoLastPayout = 0;
    int casinoPhase = 0; // 0=ready/betting, 1=playing/spinning, 2=resolved
    std::string casinoStatus;
    int slotReels[3] = {5, 5, 5}; // 0=CHERRY, 1=BELL, 2=STAR, 3=BAR, 4=DIAMOND, 5=SEVEN
    float slotSpinTimer = 0.0f;
    std::string bjPlayerCards;
    std::string bjDealerCards;
    int bjPlayerScore = 0;
    int bjDealerScore = 0;
    bool bjCanDouble = false;
    int rouletteBetChoice = 0;   // 0=RED 2X, 1=BLACK 2X, 2=EVEN 2X, 3=ODD 2X, 4=LUCKY 0/7 18X
    int rouletteResultNum = 7;   // 0..36
    int rouletteResultColor = 1; // 0=GREEN, 1=RED, 2=BLACK
    float rouletteSpinTimer = 0.0f;

    // Pirate Cave Ancient Kaiju Egg & Colossal Ocean Kaiju Boss Event!
    bool hasKaijuEgg = false;
    bool kaijuActive = false;
    float kaijuHealth = 0.0f;
    float kaijuMaxHealth = 17000.0f;
    std::string kaijuStatusText;

    // Fairgrounds Cave Cursed Treasure Chest -> Arriving Pirate Ghost Ship & Ghost Pirate City Raid!
    bool ghostRaidActive = false;
    float ghostShipHealth = 0.0f;
    float ghostShipMaxHealth = 4500.0f;
    int ghostPiratesRemaining = 0;
    int ghostPiratesTotal = 0;
    std::string ghostRaidStatusText;

    // Back-of-Volcano Magic Gem -> Giant Lava Monster Titan & Spawning Mini Lava Monsters!
    bool hasVolcanoGem = false;
    bool lavaBossActive = false;
    float lavaBossHealth = 0.0f;
    float lavaBossMaxHealth = 12000.0f;
    int miniLavaCount = 0;
    std::string lavaBossStatusText;

    // Western Desert Island Haunted Pyramid -> 4-Gem Compass Hunt, Growing Water-Flying Mummy, Skeletons & Flamethrower!
    bool hasFlamethrower = false;
    bool compassActive = false;
    float compassRelAngle = 0.0f;     // Signed angle (rad) from player heading to closest target (0=ahead, +right, -left)
    float compassWorldBearing = 0.0f; // Player camera heading (rad) for rotating N/E/S/W compass ticks
    float compassTargetDistM = 0.0f;
    Vec4 compassColor{1.0f, 0.82f, 0.22f, 1.0f};
    std::string compassLabel;
    bool pyramidQuestActive = false;
    int pyramidGemsFound = 0;
    bool mummyActive = false;
    float mummyHealth = 0.0f;
    float mummyMaxHealth = 6000.0f;
    float mummyHeightM = 2.5f;
    int skeletonCount = 0;
    std::string mummyStatusText;

    // Eastern Snow & Ice Island -> Icy Cave Magic Diamond, 85m Shrinking Abominable Snow Monster & Evil Snowmen!
    bool hasIceDiamond = false;
    bool snowBossActive = false;
    float snowBossHealth = 0.0f;
    float snowBossMaxHealth = 32000.0f;
    float snowBossHeightM = 85.0f;
    int evilSnowmanCount = 0;
    std::string snowBossStatusText;

    // Big Southern Rainforest Island -> Always-Raining Jungle, 4 Glowing Leaves Compass Hunt, Jungle Palace & Giant Pink King Tiger!
    bool onRainforestIsland = false;
    bool rainforestQuestActive = false;
    int rainforestLeavesFound = 0;
    bool tigerKingActive = false;
    float tigerKingHealth = 0.0f;
    float tigerKingMaxHealth = 9500.0f;
    int jungleTigersRemaining = 0;
    std::string tigerKingStatusText;

    // Dinosaur Island ("Isla Prehistorica" near Volcano Island) -> Giant Dino Skull, 6 Bones Compass Hunt & Rideable Giant Skeletal Dino!
    bool onDinoIsland = false;
    bool dinoIslandQuestActive = false;
    int dinoBonesFound = 0;

    // Forest Radio Tower Satellite Dish -> 4-UFO Invasion (Lasers + Animal Tractor Beams), Gray Aliens & Superpowerful Plasma Rifle!
    bool hasPlasmaRifle = false;
    bool ufoInvasionActive = false;
    int ufosRemaining = 0;
    int aliensRemaining = 0;
    std::string ufoStatusText;

    std::vector<MinimapBlip> blips;
};

} // namespace gtip
