// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../core/math.h"
#include <cstdint>

namespace gtip {

static constexpr uint32_t MAX_CSM_CASCADES = 4;
static constexpr uint32_t MAX_DYNAMIC_LIGHTS = 64;
static constexpr uint32_t MAX_INSTANCES = 65536;
static constexpr uint32_t MAX_TERRAIN_NODES = 2048;
static constexpr uint32_t MAX_DECALS = 6144;
static constexpr uint32_t RVT_FEEDBACK_SLOTS = 2048;
static constexpr uint32_t RVT_MAX_BAKES_PER_FRAME = 64;
static constexpr uint32_t GI_GRID_X = 16;
static constexpr uint32_t GI_GRID_Y = 6;
static constexpr uint32_t GI_GRID_Z = 16;
static constexpr uint32_t GI_PROBE_COUNT = GI_GRID_X * GI_GRID_Y * GI_GRID_Z;

struct alignas(16) SceneUBO {
    Mat4 view;
    Mat4 proj;
    Mat4 viewProj;
    Mat4 invView;
    Mat4 invProj;
    Mat4 invViewProj;
    Mat4 prevViewProj;
    Mat4 projUnjittered;
    Mat4 viewProjUnjittered;
    Mat4 invViewProjUnjittered;

    Vec4 cameraPosTime;       // xyz = camPos, w = timeSec
    Vec4 sunDirIntensity;     // xyz = sunDir (toward sun), w = sunIntensity
    Vec4 sunColorTimeOfDay;   // rgb = sunColor, w = timeOfDay (0..24)
    Vec4 skyZenithColor;      // rgb = zenith, w = ambientBoost
    Vec4 skyHorizonColor;     // rgb = horizon, w = fogDensity
    Vec4 jitterResolution;    // xy = jitterNDC, zw = width, height
    Vec4 prevJitterNearFar;   // xy = prevJitterNDC, z = nearZ, w = farZ
    Vec4 giGridMin;           // xyz = world min, w = cellSizeXZ
    Vec4 giGridMax;           // xyz = world max, w = cellSizeY
    Vec4 featureFlags0;       // x=GI, y=CSM, z=reserved, w=VBAO
    Vec4 featureFlags1;       // x=SSR, y=TAA, z=VolClouds, w=VolFog
    Vec4 featureFlags2;       // x=LensFlare, y=AutoExposure, z=cloudCoverage, w=exposureBias
    Vec4 boatWakePosDir;      // xy = player/boat XZ, zw = velocity XZ
    Vec4 probePosRadius;      // xyz = active reflection probe capture pos, w = parallax blend radius
    Vec4 probeBoxMin;         // xyz = parallax correction AABB min, w = maxMip (5.0)
    Vec4 probeBoxMax;         // xyz = parallax correction AABB max, w = pad
    Vec4 terrainParams;       // x = worldMinX (-800), y = worldMinZ (-800), z = worldSpan (1600), w = invWorldSpan
    Vec4 weatherParams;       // x = rainIntensity (0..1), y = wetness (0..1), z = fogWeatherBoost (0..1), w = lightningFlash (0..1)
    Vec4 weatherWind;         // xy = windXZ (m/s), z = cloudTypeBias (0..1), w = cloudTemporalValid (0/1)
    Mat4 waterRangeMat;       // Screen-space projected ocean grid range matrix (uv in [0..1]^2 -> world frustum ray)
    Vec4 oceanRippleParams;   // xy = rippleWorldOriginXZ (snapped), z = rippleSpan (160m), w = invRippleSpan
    Vec4 oceanCascadeParams;  // x = L0 (260m), y = L1 (47m), z = L2 (11.3m), w = stormWaveScale
    Vec4 activeShadowDirTime; // xyz = active CSM light dir (sun by day, moon at night), w = prevTimeSec (for foliage wind TAA!)
    Vec4 indoorBoxesMin[4];   // 4 walk-in enterable hall interior/roof AABB mins (w = 1 if valid)
    Vec4 indoorBoxesMax[4];   // 4 walk-in enterable hall interior/roof AABB maxs (w = roof top Y)
    Vec4 caveCutoutCenterYaw[4]; // 4 overhanging coastal sea cave 3D portal cutouts: xyz=(cx,floorY,cz), w=yaw
    Vec4 caveCutoutExtents[4];   // xyz=(rxCut, ryCut, halfD), w=1 if valid
    uint32_t lightCount;
    uint32_t frameIndex;
    uint32_t debugViewMode;
    uint32_t pad1;
};

struct alignas(16) CascadeUBO {
    Mat4 lightViewProj[MAX_CSM_CASCADES];
    Vec4 splitDepths; // view-space far split depths for cascades 0..3
    Mat4 probeFaceViewProj[6]; // 6 face VP matrices for live 512x512 3D cubemap capture
};

struct alignas(16) GpuInstanceData {
    Mat4 model;
    Mat4 prevModel;
    Vec4 albedoTint;
    Vec4 pbrParams;       // x=roughness, y=metallic, z=emissive, w=materialType
    Vec4 animParams;      // x=walkPhase, y=strideAmp, z=aimPitch/seed, w=skinFlag (>0.5 skinned)
    Vec4 prevAnimParams;  // Previous-frame animParams for exact TAA motion vectors
};

struct alignas(16) GpuDynamicLight {
    Vec4 posRadius;
    Vec4 colorIntensity;
    Vec4 dirCone;
};

struct alignas(16) GpuGIProbe {
    Vec4 shR; // L0 + L1xyz radiance (red)
    Vec4 shG; // L0 + L1xyz radiance (green)
    Vec4 shB; // L0 + L1xyz radiance (blue)
    Vec4 meta; // x=skyVisibility, y=indoorFactor, z=emissiveBounce, w=pad
};

struct alignas(16) GpuTerrainNode {
    Vec4 originSizeLevel; // x=minX, y=minZ, z=patchWorldSize, w=lodLevel (0=coarsest..6=finest)
    Vec4 morphSkirt;      // x=morphStartDist, y=morphEndDist, z=skirtDepth, w=gridQuads (16.0)
};

struct alignas(16) GpuDecalInstance {
    Mat4 model;           // Decal unit OBB [-0.5..+0.5]^3 -> World
    Mat4 invModel;        // World -> Decal Local [-0.5..+0.5]^3
    Vec4 colorAlpha;      // rgb = tint, a = opacity
    Vec4 params;          // x = decalType (0..9), y = roughnessOverride, z = normalStrength, w = seed
};

struct alignas(16) GpuRvtBakeJob {
    uint32_t physSlotX;   // Physical cache tile X [0..15]
    uint32_t physSlotY;   // Physical cache tile Y [0..15]
    uint32_t virtX;       // Virtual page X [0..(256>>mip)-1]
    uint32_t virtZ;       // Virtual page Z [0..(256>>mip)-1]
    uint32_t mipLevel;    // Virtual mip level [0..8]
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
};

static constexpr uint32_t MAX_OCEAN_INTERACTORS = 64;

struct alignas(16) GpuOceanInteractor {
    Vec4 posRadius;    // xyz = world pos, w = interaction radius (m)
    Vec4 velStrength;  // xyz = velocity, w = strength (>0 moving/bobbing wake, <0 explosion/plunge crater)
};

struct alignas(16) GpuOceanInteractorBuffer {
    uint32_t count = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    uint32_t pad2 = 0;
    GpuOceanInteractor items[MAX_OCEAN_INTERACTORS]{};
};

struct alignas(16) PushDraw {
    uint32_t instanceOffset;
    uint32_t cascadeIndex;
    float param0;
    float param1;
};

struct alignas(16) ExposureBuffer {
    float avgLuminance;
    float adaptedExposure;
    float minSceneDepth;
    float maxSceneDepth;
    uint32_t histogram[64];
    float sunVisibility;      // Computed once per frame in auto_exposure.comp (replaces 3.69M/frame fetches in post_fx!)
    float padExp0;
    float padExp1;
    float padExp2;
};

} // namespace gtip
