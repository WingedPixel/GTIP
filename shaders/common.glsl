// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// GTIP Shared GLSL 460 Definitions, GPU Human Skinning & Descriptor Contracts
// Included by all vertex, fragment, and compute shaders via #include "common.glsl"

#define MAX_CSM_CASCADES 4
#define MAX_DYNAMIC_LIGHTS 64
#define GI_GRID_X 16
#define GI_GRID_Y 6
#define GI_GRID_Z 16
#define GI_PROBE_COUNT (GI_GRID_X * GI_GRID_Y * GI_GRID_Z)
#define PI 3.14159265359

struct GpuInstanceData {
    mat4 model;
    mat4 prevModel;
    vec4 albedoTint;
    vec4 pbrParams;      // x=roughness, y=metallic, z=emissive, w=materialType
    vec4 animParams;     // x=walkPhase, y=strideAmp, z=aimPitch/seed, w=skinFlag (>0.5 skinned)
    vec4 prevAnimParams; // Previous-frame animParams for exact TAA motion vectors
};

struct GpuDynamicLight {
    vec4 posRadius;      // xyz=pos, w=radius
    vec4 colorIntensity; // rgb=color, w=intensity
    vec4 dirCone;        // xyz=spotDir, w=cosHalfAngle (<= -1 if point)
};

struct GpuGIProbe {
    vec4 shR;  // L0 + L1xyz (red)
    vec4 shG;  // L0 + L1xyz (green)
    vec4 shB;  // L0 + L1xyz (blue)
    vec4 meta; // x=skyVis, y=indoor, z=emissiveBounce, w=pad
};

struct GpuTerrainNode {
    vec4 originSizeLevel; // x=minX, y=minZ, z=patchWorldSize, w=lodLevel (0..6)
    vec4 morphSkirt;      // x=morphStartDist, y=morphEndDist, z=skirtDepth, w=gridQuads (16.0)
};

struct GpuDecalInstance {
    mat4 model;           // Decal unit cube [-0.5..+0.5]^3 -> World
    mat4 invModel;        // World -> Decal Local [-0.5..+0.5]^3
    vec4 colorAlpha;      // rgb = tint, a = opacity
    vec4 params;          // x = decalType (0..9), y = roughnessOverride, z = normalStrength, w = seed
};

struct GpuRvtBakeJob {
    uint physSlotX;
    uint physSlotY;
    uint virtX;
    uint virtZ;
    uint mipLevel;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct GpuOceanInteractor {
    vec4 posRadius;    // xyz = worldPos, w = interaction radius (m)
    vec4 velStrength;  // xyz = velocity, w = strength (>0 moving/bobbing wake, <0 explosion/plunge crater)
};

// ============================================================================
// SET 0: Global Scene UBOs, SSBOs, Mipmapped PBR 2D Texture Arrays & Interior Cubemap
// ============================================================================
layout(set = 0, binding = 0, std140) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    mat4 invView;
    mat4 invProj;
    mat4 invViewProj;
    mat4 prevViewProj;
    mat4 projUnjittered;
    mat4 viewProjUnjittered;
    mat4 invViewProjUnjittered;

    vec4 cameraPosTime;       // xyz = camPos, w = timeSec
    vec4 sunDirIntensity;     // xyz = sunDir (toward sun), w = sunIntensity
    vec4 sunColorTimeOfDay;   // rgb = sunColor, w = timeOfDay (0..24)
    vec4 skyZenithColor;      // rgb = zenith, w = ambientBoost
    vec4 skyHorizonColor;     // rgb = horizon, w = fogDensity
    vec4 jitterResolution;    // xy = jitterNDC, zw = width, height
    vec4 prevJitterNearFar;   // xy = prevJitterNDC, z = nearZ, w = farZ
    vec4 giGridMin;           // xyz = world min, w = cellSizeXZ
    vec4 giGridMax;           // xyz = world max, w = cellSizeY
    vec4 featureFlags0;       // x=GI, y=CSM, z=reserved, w=VBAO
    vec4 featureFlags1;       // x=SSR, y=TAA, z=VolClouds, w=VolFog
    vec4 featureFlags2;       // x=LensFlare, y=AutoExposure, z=cloudCoverage, w=exposureBias
    vec4 boatWakePosDir;      // xy = boat XZ, zw = velocity XZ
    vec4 probePosRadius;      // xyz = active reflection probe capture pos, w = parallax radius
    vec4 probeBoxMin;         // xyz = parallax box min, w = maxMip (5.0)
    vec4 probeBoxMax;         // xyz = parallax box max, w = pad
    vec4 terrainParams;       // x=minX (-800), y=minZ (-800), z=worldSpan (1600), w=invWorldSpan
    vec4 weatherParams;       // x=rainIntensity (0..1), y=wetness (0..1), z=fogWeatherBoost (0..1), w=lightningFlash (0..1)
    vec4 weatherWind;         // xy=windXZ (m/s), z=cloudTypeBias (0..1), w=cloudTemporalValid (0/1)
    mat4 waterRangeMat;       // Screen-space projected ocean grid range matrix (uv in [0..1]^2 -> world frustum ray)
    vec4 oceanRippleParams;   // xy=rippleOriginXZ (snapped), z=rippleSpan (160m), w=invRippleSpan
    vec4 oceanCascadeParams;  // x=L0 (260m), y=L1 (47m), z=L2 (11.3m), w=stormWaveScale
    vec4 activeShadowDirTime; // xyz=active CSM shadow dir (sun by day, moon at night), w=prevTimeSec
    vec4 indoorBoxesMin[4];   // 4 enterable hall AABB mins (w > 0.5 valid)
    vec4 indoorBoxesMax[4];   // 4 enterable hall AABB maxs (w = roof top Y)
    vec4 caveCutoutCenterYaw[4]; // 4 overhanging coastal sea cave 3D portal cutouts: xyz=(cx,floorY,cz), w=yaw
    vec4 caveCutoutExtents[4];   // xyz=(rxCut, ryCut, halfD), w > 0.5 valid
    uint lightCount;
    uint frameIndex;
    uint debugViewMode;
    uint pad1;
} scene;

layout(set = 0, binding = 1, std140) uniform CascadeUBO {
    mat4 lightViewProj[MAX_CSM_CASCADES];
    vec4 splitDepths;
    mat4 probeFaceViewProj[6];
} cascades;

layout(set = 0, binding = 2, std430) readonly buffer InstanceBuffer {
    GpuInstanceData instances[];
};

layout(set = 0, binding = 3, std430) readonly buffer LightBuffer {
    GpuDynamicLight lights[];
};

layout(set = 0, binding = 4, std430) buffer GIProbeBuffer {
    GpuGIProbe giProbes[];
};

layout(set = 0, binding = 5, std430) buffer ExposureSSBO {
    float avgLuminance;
    float adaptedExposure;
    float minSceneDepth;
    float maxSceneDepth;
    uint histogram[64];
    float sunVisibility;
    float padExp0;
    float padExp1;
    float padExp2;
} exposureData;

// 8-layer 1024x1024 full-mipmap PBR Texture2DArrays (ZERO atlas mip-bleed!)
layout(set = 0, binding = 6) uniform sampler2DArray uAlbedoArray;
layout(set = 0, binding = 7) uniform sampler2DArray uNormalArray;
layout(set = 0, binding = 8) uniform sampler2DArray uOrmArray;
layout(set = 0, binding = 9) uniform sampler2D uBlueNoise;
// 4-variation 512x512x6 mipmapped procedural room cubemap array for Interior Mapping!
layout(set = 0, binding = 10) uniform samplerCubeArray uInteriorCubes;
// 1024x1024 RGBA16F CDLOD Heightmap (R=height, G=normal.x, B=normal.z, A=biomeMask)
layout(set = 0, binding = 11) uniform sampler2D uHeightmap;
// Dynamically tessellated Quadtree Terrain leaf nodes selected per frame
layout(set = 0, binding = 12, std430) readonly buffer TerrainNodeBuffer {
    GpuTerrainNode terrainNodes[];
};
// Deferred G-Buffer Decal OBB instances (static street/building detail + dynamic skidmarks/bullets/scorch)
layout(set = 0, binding = 13, std430) readonly buffer DecalBuffer {
    GpuDecalInstance decals[];
};
// Runtime Virtual Texturing (RVT): 256x256 Indirection Page Table + 2x 4096x4096 Physical Tile Caches (16x AF!)
layout(set = 0, binding = 14) uniform usampler2D uRvtPageTable;
layout(set = 0, binding = 15) uniform sampler2D  uRvtPhysAlbedo;
layout(set = 0, binding = 16) uniform sampler2D  uRvtPhysNormalRough;
layout(set = 0, binding = 17, std430) buffer RvtFeedbackBuffer {
    uint rvtFeedback[];
};
layout(set = 0, binding = 18, std430) readonly buffer RvtBakeJobBuffer {
    GpuRvtBakeJob rvtBakeJobs[];
};
// SIGGRAPH Volumetric Cloud LUTs & 1024x1024 World-Space Rain Wetness Map
layout(set = 0, binding = 19) uniform sampler3D uCloudShapeTex;   // 128^3 Perlin-Worley + 3-Octave Worley
layout(set = 0, binding = 20) uniform sampler3D uCloudDetailTex;  // 64^3 High-Freq Worley Erosion + Curl
layout(set = 0, binding = 21) uniform sampler2D uCloudWeatherTex; // 512^2 Coverage / CloudType / Precip / Cirrus
layout(set = 0, binding = 22) uniform sampler2D uWetnessMapTex;   // 1024^2 PuddleBasin / Porosity / Runoff / DryMask
// Real-Time 3-Cascade 2D FFT Ocean Displacement/Normals & Interactive Dynamic Ripple Height Field!
layout(set = 0, binding = 23) uniform sampler2DArray uOceanDispArray;     // 128^2x3 RGBA16F (dx, dy, dz, dy)
layout(set = 0, binding = 24) uniform sampler2DArray uOceanNormFoamArray; // 128^2x3 RGBA16F (dH/dx, dH/dz, foam, dy)
layout(set = 0, binding = 25) uniform sampler2D      uOceanRippleTex;     // 256^2 RGBA16F (h_curr, h_prev, wakeFoam, 0)
layout(set = 0, binding = 26, std430) readonly buffer OceanInteractorBuffer {
    uint count;
    uint pad0;
    uint pad1;
    uint pad2;
    GpuOceanInteractor items[64];
} oceanInteractors;
// Imported glTF 2.0 (.glb) Asset Embedded Full-PBR Textures (1024^2xN, 16x AF):
//   binding 27: RGB=sRGB BaseColor, A=Linear Roughness
//   binding 28: RG=Tangent-Space Normal XY, B=Linear Metallic, A=Baked Ambient Occlusion
layout(set = 0, binding = 27) uniform sampler2DArray uAssetAlbedoArray;
layout(set = 0, binding = 28) uniform sampler2DArray uAssetNormalArray;

// Shared CDLOD Quadtree Terrain Vertex Geomorphing + Heightmap Displacement
vec3 evalTerrainVertex(vec2 patchUV, float isSkirt, GpuTerrainNode node, bool enableMorph, out vec2 outHeightUV, out vec4 outHmSample) {
    float gridQuads = max(node.morphSkirt.w, 16.0);
    vec2 rawXZ = node.originSizeLevel.xy + patchUV * node.originSizeLevel.z;
    vec2 rawUV = (rawXZ - scene.terrainParams.xy) * scene.terrainParams.w;
    vec4 hmRaw = textureLod(uHeightmap, clamp(rawUV, vec2(0.0), vec2(1.0)), 0.0);

    vec2 finalUV = patchUV;
    if (enableMorph && node.originSizeLevel.w > 0.5) {
        float dist = length(vec3(rawXZ.x, hmRaw.r, rawXZ.y) - scene.cameraPosTime.xyz);
        float morphK = clamp((dist - node.morphSkirt.x) / max(node.morphSkirt.y - node.morphSkirt.x, 1.0), 0.0, 1.0);
        vec2 gridCoord = round(patchUV * gridQuads);
        vec2 fracOdd = mod(gridCoord, 2.0); // Exact 1.0 on odd verts, 0.0 on even coarse-parent verts
        finalUV = (gridCoord - fracOdd * morphK) / gridQuads;
    }

    vec2 worldXZ = node.originSizeLevel.xy + finalUV * node.originSizeLevel.z;
    outHeightUV = clamp((worldXZ - scene.terrainParams.xy) * scene.terrainParams.w, vec2(0.0), vec2(1.0));
    outHmSample = textureLod(uHeightmap, outHeightUV, 0.0);

    float y = outHmSample.r - isSkirt * node.morphSkirt.z;
    return vec3(worldXZ.x, y, worldXZ.y);
}

// 3D Overhanging Cliff Sea-Cave Portal Cutout:
// Discards ONLY terrain heightmap fragments rising through the open vaulted cavern interior
// (strictly enclosed inside the SeaCave mesh's 4.5m-thick stone collar & floor slab),
// leaving the natural cliff bluff overhead 100% solid and seamless!
bool isInsideCaveTerrainCutout(vec3 worldPos) {
    for (int i = 0; i < 4; ++i) {
        vec4 ext = scene.caveCutoutExtents[i];
        if (ext.w < 0.5) continue;
        vec4 cy = scene.caveCutoutCenterYaw[i];
        vec2 d = worldPos.xz - cy.xz;
        float c = cos(cy.w);
        float s = sin(cy.w);
        // Inverse of Mat4::trsYaw: lx = c*dx - s*dz, lz = s*dx + c*dz
        float lx =  c * d.x - s * d.y;
        float lz =  s * d.x + c * d.y;
        if (lz < -ext.z * 0.96 || lz > ext.z * 1.01) continue;
        float ly = worldPos.y - cy.y;
        if (ly < 0.09 || ly > ext.y) continue;
        float nx = lx / ext.x;
        float ny = ly / ext.y;
        if (nx * nx + ny * ny < 1.0) return true;
    }
    return false;
}

layout(push_constant) uniform PushDraw {
    uint instanceOffset;
    uint cascadeIndex;
    float param0;
    float param1;
} pc;

// Fast integer-exponent power helpers (replace transcendental pow() ALU!)
float pow2(float x) { return x * x; }
float pow5(float x) { float x2 = x * x; return x2 * x2 * x; }
float pow8(float x) { float x2 = x * x; float x4 = x2 * x2; return x4 * x4; }

// ============================================================================
// Procedural 10-Bone Smooth GPU Human Skinning (Shared by G-Buffer & CSM!)
// Bone IDs:
//   0=Pelvis, 1=Torso/Spine, 2=Head,
//   3=LeftUpperArm, 4=LeftForearm, 5=RightUpperArm, 6=RightForearm,
//   7=LeftThigh, 8=LeftCalf, 9=RightThigh, 10=RightCalf
// ============================================================================
vec3 rotXAround(vec3 p, vec3 pivot, float angle) {
    vec3 q = p - pivot;
    float c = cos(angle), s = sin(angle);
    return pivot + vec3(q.x, q.y * c - q.z * s, q.y * s + q.z * c);
}
vec3 rotYAround(vec3 p, vec3 pivot, float angle) {
    vec3 q = p - pivot;
    float c = cos(angle), s = sin(angle);
    return pivot + vec3(q.x * c + q.z * s, q.y, -q.x * s + q.z * c);
}
vec3 rotZAround(vec3 p, vec3 pivot, float angle) {
    vec3 q = p - pivot;
    float c = cos(angle), s = sin(angle);
    return pivot + vec3(q.x * c - q.y * s, q.x * s + q.y * c, q.z);
}
vec3 rotXDir(vec3 v, float angle) {
    float c = cos(angle), s = sin(angle);
    return vec3(v.x, v.y * c - v.z * s, v.y * s + v.z * c);
}
vec3 rotYDir(vec3 v, float angle) {
    float c = cos(angle), s = sin(angle);
    return vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}
vec3 rotZDir(vec3 v, float angle) {
    float c = cos(angle), s = sin(angle);
    return vec3(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
}

void evalSingleBone(int boneId, vec3 p, vec3 n, float phase, float stride, float aimPitch, out vec3 outP, out vec3 outN) {
    float s = sin(phase);
    float c = cos(phase);
    float bobY = abs(c) * 0.045 * stride;
    float hipSwayX = s * 0.025 * stride;
    float spineTwist = s * 0.14 * stride;
    float breath = sin(phase * 0.35 + 1.0) * 0.008;

    outP = p;
    outN = n;

    // Canonical T-Pose Rest Pivots (arms outstretched horizontally along +-X at y = 1.415m!)
    vec3 hipL   = vec3(-0.105, 0.900, 0.0);
    vec3 hipR   = vec3( 0.105, 0.900, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.490, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.490, 0.0);
    vec3 shL    = vec3(-0.175, 1.385, 0.0);
    vec3 shR    = vec3( 0.175, 1.385, 0.0);
    vec3 elbL   = vec3(-0.460, 1.375, 0.0);
    vec3 elbR   = vec3( 0.460, 1.375, 0.0);
    vec3 pelvis = vec3( 0.000, 0.920, 0.0);
    vec3 neck   = vec3( 0.000, 1.500, 0.0);

    // T-Pose horizontal -> natural relaxed arms-at-sides adduction (~79 deg)
    const float kArmDown = 1.335;

    if (boneId == 0) { // Pelvis
        outP += vec3(hipSwayX, bobY, 0.0);
    } else if (boneId == 1) { // Torso/Spine
        outP = rotYAround(outP, pelvis, spineTwist);
        outP = rotXAround(outP, pelvis, 0.06 * stride + breath);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(outN, spineTwist);
    } else if (boneId == 2) { // Head
        float headTurn = -spineTwist * 0.45;
        outP = rotYAround(outP, neck, headTurn);
        outP = rotXAround(outP, neck, clamp(aimPitch * 0.4, -0.35, 0.35));
        outP += vec3(hipSwayX * 0.6, bobY, 0.0);
        outN = rotYDir(outN, headTurn);
    } else if (boneId == 3) { // Left Upper Arm (T-Pose -X -> lowered + walk swing)
        float swing = -s * 0.56 * stride;
        outP = rotZAround(outP, shL, kArmDown);
        outP = rotXAround(outP, shL, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(rotZDir(outN, kArmDown), swing), spineTwist);
    } else if (boneId == 4) { // Left Forearm (T-Pose elbow bend around +Y -> lowered + walk swing)
        float swing = -s * 0.56 * stride;
        float bend  = 0.14 + (0.18 + max(0.0, -s) * 0.42) * stride;
        outP = rotYAround(outP, elbL, bend);
        outP = rotZAround(outP, shL, kArmDown);
        outP = rotXAround(outP, shL, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(rotZDir(rotYDir(outN, bend), kArmDown), swing), spineTwist);
    } else if (boneId == 5) { // Right Upper Arm (T-Pose +X -> lowered + walk swing)
        float swing = s * 0.56 * stride;
        outP = rotZAround(outP, shR, -kArmDown);
        outP = rotXAround(outP, shR, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(rotZDir(outN, -kArmDown), swing), spineTwist);
    } else if (boneId == 6) { // Right Forearm (T-Pose elbow bend around -Y -> lowered + walk swing)
        float swing = s * 0.56 * stride;
        float bend  = 0.14 + (0.18 + max(0.0, s) * 0.42) * stride;
        outP = rotYAround(outP, elbR, -bend);
        outP = rotZAround(outP, shR, -kArmDown);
        outP = rotXAround(outP, shR, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(rotZDir(rotYDir(outN, -bend), -kArmDown), swing), spineTwist);
    } else if (boneId == 7) { // Left Thigh
        float swing = s * 0.62 * stride;
        outP = rotXAround(outP, hipL, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
        outN = rotXDir(outN, swing);
    } else if (boneId == 8) { // Left Calf + Foot
        float swing = s * 0.62 * stride;
        float kneeBend = max(0.0, -c) * 0.68 * stride;
        outP = rotXAround(outP, kneeL, kneeBend);
        outP = rotXAround(outP, hipL, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
        outN = rotXDir(outN, swing + kneeBend);
    } else if (boneId == 9) { // Right Thigh
        float swing = -s * 0.62 * stride;
        outP = rotXAround(outP, hipR, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
        outN = rotXDir(outN, swing);
    } else if (boneId == 10) { // Right Calf + Foot
        float swing = -s * 0.62 * stride;
        float kneeBend = max(0.0, c) * 0.68 * stride;
        outP = rotXAround(outP, kneeR, kneeBend);
        outP = rotXAround(outP, hipR, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
        outN = rotXDir(outN, swing + kneeBend);
    }
}

void evalRagdollBone(int boneId, vec3 p, vec3 n, float flailPhase, float flailAmp, float seed, float blend, out vec3 outP, out vec3 outN) {
    outP = p;
    outN = n;

    // Deterministic per-pedestrian randomized limp sprawl offsets (no two bodies land identically!)
    float r1 = sin(seed * 1.73 + 0.4);
    float r2 = cos(seed * 2.41 + 1.1);
    float r3 = sin(seed * 3.17 + 2.3);
    float r4 = cos(seed * 4.09 + 0.7);
    float flA = sin(flailPhase) * flailAmp;
    float flB = cos(flailPhase * 1.23 + 0.9) * flailAmp;

    vec3 hipL   = vec3(-0.105, 0.900, 0.0);
    vec3 hipR   = vec3( 0.105, 0.900, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.490, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.490, 0.0);
    vec3 shL    = vec3(-0.175, 1.385, 0.0);
    vec3 shR    = vec3( 0.175, 1.385, 0.0);
    vec3 elbL   = vec3(-0.460, 1.375, 0.0);
    vec3 elbR   = vec3( 0.460, 1.375, 0.0);
    vec3 pelvis = vec3( 0.000, 0.920, 0.0);
    vec3 neck   = vec3( 0.000, 1.500, 0.0);

    float spineYaw  = (r1 * 0.24 + flB * 0.18) * blend;
    float spineBend = (r2 * 0.18 + flA * 0.16) * blend;

    if (boneId == 0) { // Pelvis
        // Anchors center of mass
    } else if (boneId == 1) { // Torso/Spine
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(outN, spineBend), spineYaw);
    } else if (boneId == 2) { // Head (limp neck lolling to side/back)
        float hZ = (r3 * 0.42 + flA * 0.28) * blend;
        float hY = (r1 * 0.52 + flB * 0.25) * blend;
        float hX = (0.18 + r2 * 0.28 + flB * 0.30) * blend;
        outP = rotZAround(outP, neck, hZ);
        outP = rotXAround(outP, neck, hX);
        outP = rotYAround(outP, neck, hY);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotYDir(rotXDir(rotZDir(outN, hZ), hX), hY), spineBend), spineYaw);
    } else if (boneId == 3) { // Left Upper Arm (T-Pose -> relaxed sides -> splayed ragdoll flail)
        float sZ = 1.38 - (0.55 + 0.58 * abs(r1) + flA * 0.48) * blend;
        float sX = (r2 * 0.65 + flB * 0.65) * blend;
        outP = rotZAround(outP, shL, sZ);
        outP = rotXAround(outP, shL, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(outN, sZ), sX), spineBend), spineYaw);
    } else if (boneId == 4) { // Left Forearm
        float sZ = 1.38 - (0.55 + 0.58 * abs(r1) + flA * 0.48) * blend;
        float sX = (r2 * 0.65 + flB * 0.65) * blend;
        float eBend = 0.14 + (0.35 + 0.65 * abs(r3) + abs(flB) * 0.45) * blend;
        outP = rotYAround(outP, elbL, eBend);
        outP = rotZAround(outP, shL, sZ);
        outP = rotXAround(outP, shL, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(rotYDir(outN, eBend), sZ), sX), spineBend), spineYaw);
    } else if (boneId == 5) { // Right Upper Arm
        float sZ = -1.38 + (0.50 + 0.62 * abs(r2) - flB * 0.48) * blend;
        float sX = (r4 * 0.72 - flA * 0.65) * blend;
        outP = rotZAround(outP, shR, sZ);
        outP = rotXAround(outP, shR, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(outN, sZ), sX), spineBend), spineYaw);
    } else if (boneId == 6) { // Right Forearm
        float sZ = -1.38 + (0.50 + 0.62 * abs(r2) - flB * 0.48) * blend;
        float sX = (r4 * 0.72 - flA * 0.65) * blend;
        float eBend = 0.14 + (0.30 + 0.72 * abs(r4) + abs(flA) * 0.45) * blend;
        outP = rotYAround(outP, elbR, -eBend);
        outP = rotZAround(outP, shR, sZ);
        outP = rotXAround(outP, shR, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(rotYDir(outN, -eBend), sZ), sX), spineBend), spineYaw);
    } else if (boneId == 7) { // Left Thigh
        float tZ = -(0.16 + 0.24 * abs(r3) + flA * 0.16) * blend;
        float tX = (-0.15 + r1 * 0.42 + flB * 0.52) * blend;
        outP = rotZAround(outP, hipL, tZ);
        outP = rotXAround(outP, hipL, tX);
        outN = rotXDir(rotZDir(outN, tZ), tX);
    } else if (boneId == 8) { // Left Calf + Foot
        float tZ = -(0.16 + 0.24 * abs(r3) + flA * 0.16) * blend;
        float tX = (-0.15 + r1 * 0.42 + flB * 0.52) * blend;
        float kBend = (0.28 + 0.85 * abs(r2) + abs(flA) * 0.42) * blend;
        outP = rotXAround(outP, kneeL, kBend);
        outP = rotZAround(outP, hipL, tZ);
        outP = rotXAround(outP, hipL, tX);
        outN = rotXDir(rotZDir(rotXDir(outN, kBend), tZ), tX);
    } else if (boneId == 9) { // Right Thigh
        float tZ = (0.14 + 0.26 * abs(r4) - flB * 0.16) * blend;
        float tX = (-0.12 - r2 * 0.40 - flA * 0.52) * blend;
        outP = rotZAround(outP, hipR, tZ);
        outP = rotXAround(outP, hipR, tX);
        outN = rotXDir(rotZDir(outN, tZ), tX);
    } else if (boneId == 10) { // Right Calf + Foot
        float tZ = (0.14 + 0.26 * abs(r4) - flB * 0.16) * blend;
        float tX = (-0.12 - r2 * 0.40 - flA * 0.52) * blend;
        float kBend = (0.22 + 0.90 * abs(r1) + abs(flB) * 0.42) * blend;
        outP = rotXAround(outP, kneeR, kBend);
        outP = rotZAround(outP, hipR, tZ);
        outP = rotXAround(outP, hipR, tX);
        outN = rotXDir(rotZDir(rotXDir(outN, kBend), tZ), tX);
    }
}

void evalSwimBone(int boneId, vec3 p, vec3 n, float phase, float amp, out vec3 outP, out vec3 outN) {
    outP = p;
    outN = n;
    vec3 pelvis = vec3( 0.000, 0.920, 0.0);
    vec3 neck   = vec3( 0.000, 1.500, 0.0);
    vec3 shL    = vec3(-0.175, 1.385, 0.0);
    vec3 shR    = vec3( 0.175, 1.385, 0.0);
    vec3 elbL   = vec3(-0.460, 1.375, 0.0);
    vec3 elbR   = vec3( 0.460, 1.375, 0.0);
    vec3 hipL   = vec3(-0.105, 0.900, 0.0);
    vec3 hipR   = vec3( 0.105, 0.900, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.490, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.490, 0.0);

    if (boneId == 2) {
        float headLift = -1.06 + sin(phase) * 0.08 * amp;
        float headTurn = sin(phase) * 0.16 * amp;
        outP = rotYAround(rotXAround(outP, neck, headLift), neck, headTurn);
        outN = rotYDir(rotXDir(outN, headLift), headTurn);
    } else if (boneId == 3 || boneId == 4) {
        float sL = sin(phase);
        float cL = cos(phase);
        float armPitch = -1.75 + sL * 1.18 * amp;
        float armDown  = 1.16 - max(0.0, cL) * 0.36 * amp;
        if (boneId == 4) {
            float eFlex = 0.28 + max(0.0, -cL) * 0.62 * amp;
            outP = rotYAround(outP, elbL, eFlex);
            outN = rotYDir(outN, eFlex);
        }
        outP = rotXAround(rotZAround(outP, shL, armDown), shL, armPitch);
        outN = rotXDir(rotZDir(outN, armDown), armPitch);
    } else if (boneId == 5 || boneId == 6) {
        float sR = sin(phase + PI);
        float cR = cos(phase + PI);
        float armPitch = -1.75 + sR * 1.18 * amp;
        float armDown  = -1.16 + max(0.0, cR) * 0.36 * amp;
        if (boneId == 6) {
            float eFlex = 0.28 + max(0.0, -cR) * 0.62 * amp;
            outP = rotYAround(outP, elbR, -eFlex);
            outN = rotYDir(outN, -eFlex);
        }
        outP = rotXAround(rotZAround(outP, shR, armDown), shR, armPitch);
        outN = rotXDir(rotZDir(outN, armDown), armPitch);
    } else if (boneId == 7 || boneId == 8) {
        float kickL = sin(phase * 2.2) * 0.36 * amp;
        if (boneId == 8) {
            float kFlex = 0.22 + max(0.0, kickL) * 0.45;
            outP = rotXAround(outP, kneeL, kFlex);
            outN = rotXDir(outN, kFlex);
        }
        outP = rotXAround(outP, hipL, kickL);
        outN = rotXDir(outN, kickL);
    } else if (boneId == 9 || boneId == 10) {
        float kickR = -sin(phase * 2.2) * 0.36 * amp;
        if (boneId == 10) {
            float kFlex = 0.22 + max(0.0, kickR) * 0.45;
            outP = rotXAround(outP, kneeR, kFlex);
            outN = rotXDir(outN, kFlex);
        }
        outP = rotXAround(outP, hipR, kickR);
        outN = rotXDir(outN, kickR);
    }

    float pronePitch = 1.24;
    float swimRoll   = sin(phase) * 0.16 * amp;
    outP = rotZAround(rotXAround(outP, pelvis, pronePitch), pelvis, swimRoll);
    outP.y += 0.18 + sin(phase * 2.0) * 0.03 * amp;
    outN = rotZDir(rotXDir(outN, pronePitch), swimRoll);
}

vec3 evalSwimBonePosOnly(int boneId, vec3 p, float phase, float amp) {
    vec3 outP = p;
    vec3 pelvis = vec3( 0.000, 0.920, 0.0);
    vec3 neck   = vec3( 0.000, 1.500, 0.0);
    vec3 shL    = vec3(-0.175, 1.385, 0.0);
    vec3 shR    = vec3( 0.175, 1.385, 0.0);
    vec3 elbL   = vec3(-0.460, 1.375, 0.0);
    vec3 elbR   = vec3( 0.460, 1.375, 0.0);
    vec3 hipL   = vec3(-0.105, 0.900, 0.0);
    vec3 hipR   = vec3( 0.105, 0.900, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.490, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.490, 0.0);

    if (boneId == 2) {
        outP = rotYAround(rotXAround(outP, neck, -1.06 + sin(phase) * 0.08 * amp), neck, sin(phase) * 0.16 * amp);
    } else if (boneId == 3 || boneId == 4) {
        float sL = sin(phase);
        float cL = cos(phase);
        if (boneId == 4) outP = rotYAround(outP, elbL, 0.28 + max(0.0, -cL) * 0.62 * amp);
        outP = rotXAround(rotZAround(outP, shL, 1.16 - max(0.0, cL) * 0.36 * amp), shL, -1.75 + sL * 1.18 * amp);
    } else if (boneId == 5 || boneId == 6) {
        float sR = sin(phase + PI);
        float cR = cos(phase + PI);
        if (boneId == 6) outP = rotYAround(outP, elbR, -(0.28 + max(0.0, -cR) * 0.62 * amp));
        outP = rotXAround(rotZAround(outP, shR, -1.16 + max(0.0, cR) * 0.36 * amp), shR, -1.75 + sR * 1.18 * amp);
    } else if (boneId == 7 || boneId == 8) {
        float kickL = sin(phase * 2.2) * 0.36 * amp;
        if (boneId == 8) outP = rotXAround(outP, kneeL, 0.22 + max(0.0, kickL) * 0.45);
        outP = rotXAround(outP, hipL, kickL);
    } else if (boneId == 9 || boneId == 10) {
        float kickR = -sin(phase * 2.2) * 0.36 * amp;
        if (boneId == 10) outP = rotXAround(outP, kneeR, 0.22 + max(0.0, kickR) * 0.45);
        outP = rotXAround(outP, hipR, kickR);
    }

    outP = rotZAround(rotXAround(outP, pelvis, 1.24), pelvis, sin(phase) * 0.16 * amp);
    outP.y += 0.18 + sin(phase * 2.0) * 0.03 * amp;
    return outP;
}

void applyHumanSkinning(inout vec3 pos, inout vec3 nrm, vec4 boneData, vec4 animParams) {
    if (animParams.w < 0.5) return;

    // Mode 3 (animParams.w ~ 3.0): Articulated Avian Wing-Flap, Ground Tuck & Head Bob/Peck!
    if (animParams.w > 2.5 && animParams.w < 3.5) {
        int part = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float tipW   = boneData.w;
        float phase  = animParams.x;
        float amp    = animParams.y;
        float groundTuck = animParams.z; // 0 = flying, 1 = perched/walking on ground

        if (part == 1 || part == 2) {
            float side = (part == 1) ? -1.0 : 1.0;
            float w = clamp(tipW, 0.0, 1.0);
            if (w > 0.001) {
                vec3 shoulder = vec3(side * 0.06, pivotY, pivotZ);
                if (groundTuck > 0.5) {
                    // Sleekly fold wings back along the bird's body flanks while walking/pecking on sidewalks!
                    vec3 q = pos - shoulder;
                    vec3 tucked = shoulder + vec3(q.x * 0.14, q.y - abs(q.x) * 0.16, q.z - abs(q.x) * 0.58);
                    pos = mix(pos, tucked, w);
                    nrm = normalize(mix(nrm, normalize(vec3(nrm.x * 0.7 + side * 0.45, nrm.y * 0.5, nrm.z)), w));
                } else {
                    // Full dynamic wingbeat smoothly pinned to 0.0 at wing root (zero wing-root cracks!)
                    float flapAng = side * (sin(phase) * amp * w + sin(phase - 0.58) * amp * 0.38 * w * w);
                    pos = rotZAround(pos, shoulder, flapAng);
                    nrm = normalize(rotZDir(nrm, flapAng));
                }
            }
        } else if (part == 3) {
            float w = clamp(tipW, 0.0, 1.0);
            if (groundTuck > 0.5 && w > 0.001) {
                vec3 neck = vec3(0.0, pivotY, pivotZ);
                // Classic pigeon walking head-bob + periodic ground pecking dip (pinned cleanly to 0 at neck seam!)
                float pw = max(0.0, sin(phase * 0.38));
                float pw2 = pw * pw;
                float peckWave = pw2 * pw2 * pw2;
                float bobZ = sin(phase * 2.0) * 0.022 * clamp(amp, 0.0, 1.0) * w;
                float peckPitch = peckWave * 0.68 * w;
                pos = rotXAround(pos, neck, peckPitch) + vec3(0.0, 0.0, bobZ);
                nrm = normalize(rotXDir(nrm, peckPitch));
            }
        }
        return;
    }

    // Mode 9 (animParams.w >= 8.5): Colossal Bipedal Ocean Kaiju Titan GPU Skinning!
    //   Heavy seismic stomping legs (part 3=BL, 4=BR), swiping clawed arms (part 1=FL, 2=FR),
    //   roaring/beam-charging head (part 5), sweeping armored whip tail (part 6), and torso stomp heave!
    if (animParams.w >= 8.5) {
        int part     = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float w      = clamp(boneData.w, 0.0, 1.0);
        float phase  = animParams.x;
        float stride = clamp(animParams.y, 0.0, 1.4);
        float roar   = clamp(animParams.z, 0.0, 1.5); // 0=march, 1=roaring/atomic breath/smash lunge!

        float s = sin(phase);
        float c = cos(phase);
        if (w > 0.001) {
            if (part == 3 || part == 4) {
                // Colossal bipedal stomping thighs & feet (opposite phase!)
                float side = (part == 3) ? 1.0 : -1.0;
                float swing = s * 0.24 * stride * side * w;
                vec3 pivot = vec3(pos.x, pivotY, pivotZ);
                pos = rotXAround(pos, pivot, swing);
                nrm = normalize(rotXDir(nrm, swing));
            } else if (part == 1 || part == 2) {
                // Powerful clawed arms: counter-swing while marching, raise & swipe smoothly when smashing/roaring!
                float side = (part == 1) ? -1.0 : 1.0;
                float armPitch = (-s * 0.18 * stride * side - roar * (0.28 + sin(phase * 2.2 + side) * 0.14)) * w;
                float armOut   = (side * roar * 0.12) * w;
                vec3 pivot = vec3(pos.x, pivotY, pivotZ);
                pos = rotXAround(rotZAround(pos, pivot, armOut), pivot, armPitch);
                nrm = normalize(rotXDir(rotZDir(nrm, armOut), armPitch));
            } else if (part == 5) {
                // Roaring crocodilian head & neck: smooth majestic tilt during roar / atomic plasma breath!
                vec3 pivot = vec3(0.0, pivotY, pivotZ);
                float headPitch = (-0.14 * roar + sin(phase * 0.5) * 0.04) * w;
                float headYaw   = (sin(phase * 0.8) * 0.08 + sin(phase * 3.0) * 0.05 * roar) * w;
                pos = rotYAround(rotXAround(pos, pivot, headPitch), pivot, headYaw);
                nrm = normalize(rotYDir(rotXDir(nrm, headPitch), headYaw));
            } else if (part == 6) {
                // Massive armored whip tail counter-balancing every colossal footstep!
                vec3 pivot = vec3(0.0, pivotY, pivotZ);
                float tailDist = max(pivotZ - pos.z, 0.0);
                float tailYaw  = (sin(phase - tailDist * 0.08) * (0.20 + 0.14 * stride + 0.14 * roar)) * w;
                float tailLift = (cos(phase * 0.7 - tailDist * 0.05) * 0.06) * w;
                pos = rotXAround(rotYAround(pos, pivot, tailYaw), pivot, tailLift);
                nrm = normalize(rotXDir(rotYDir(nrm, tailYaw), tailLift));
            }
        }
        // Heavy torso stomp heave & shoulder roll (smoothly anchored to 0 at feet y=0 so feet never float!)
        float footPin = smoothstep(2.0, 14.0, pos.y);
        pos.y += (abs(c) * 0.85 * stride + sin(phase * 0.6) * 0.28) * footPin;
        pos.x += (s * 0.62 * stride) * footPin;
        return;
    }

    // Mode 8 (animParams.w >= 7.5): East Asian Serpentine Sea Lung Tri-Mode Skinning (Land / Sea / Snake-Like Stretched Air!)
    //   As the Sea Lung launches into Air or glides into Sea, its arched torso & coiled tail smoothly uncoil and
    //   stretch out long like a flying Chinese sky-serpent with a traveling sinusoidal S-wave across body & fins!
    if (animParams.w >= 7.5) {
        int part      = int(boneData.x + 0.5);
        float pivotY  = boneData.y;
        float pivotZ  = boneData.z;
        float w       = clamp(boneData.w, 0.0, 1.0);
        float phase   = animParams.x;
        float amp     = clamp(animParams.y, 0.0, 1.45);
        float modeB   = clamp(animParams.z, 0.0, 2.0);
        float wLand   = clamp(1.0 - modeB, 0.0, 1.0);
        float wAir    = clamp(modeB - 1.0, 0.0, 1.0);
        float wSea    = clamp(1.0 - abs(modeB - 1.0), 0.0, 1.0);

        if (w > 0.001) {
            if (part >= 1 && part <= 4) {
                // Land quadruped stride <-> sleekly tucked serpentine flight/swim limbs against belly!
                float diagSign = (part == 1 || part == 4) ? 1.0 : -1.0;
                float landAng  = sin(phase) * 0.42 * amp * diagSign;
                float seaAng   = -1.08 + sin(phase * 1.65 + diagSign * 1.2) * 0.12 * max(amp, 0.35);
                float airAng   = -1.18 + sin(phase * 1.25 + diagSign * 0.8) * 0.10 * max(amp, 0.35);
                float legAng   = (landAng * wLand + seaAng * wSea + airAng * wAir) * w;
                vec3 pivot     = vec3(pos.x, pivotY, pivotZ);
                pos = rotXAround(pos, pivot, legAng);
                nrm = normalize(rotXDir(nrm, legAng));
            } else if (part == 5) {
                vec3 pivot   = vec3(0.0, pivotY, pivotZ);
                // Pitch neck & head gently forward into aerodynamic snake-gliding streamline in Air/Sea!
                float neckStream = (0.28 * wAir + 0.20 * wSea);
                float nod    = (sin(phase * 0.7) * 0.06 * wLand
                             + sin(phase * 1.55) * 0.08 * wSea
                             + cos(phase * 1.50) * 0.08 * max(amp, 0.4) * wAir + neckStream) * w;
                float yawSw  = (sin(phase * 0.5) * 0.08 * wLand
                             - sin(phase * 1.85) * 0.18 * max(amp, 0.45) * wSea
                             - sin(phase * 1.85) * 0.16 * max(amp, 0.45) * wAir) * w;
                pos = rotYAround(rotXAround(pos, pivot, nod), pivot, yawSw);
                nrm = normalize(rotYDir(rotXDir(nrm, nod), yawSw));
            }
        }

        // 1. Uncoil & stretch arched spine + coiled tail out into a long sleek flying/swimming snake!
        float stretchK = clamp(wSea * 0.74 + wAir * 1.0, 0.0, 1.0);
        float backT    = smoothstep(2.9, -6.4, pos.z);      // 0 at chest/head -> 1 at sweeping tail fan
        float tailTipT = smoothstep(-2.0, -6.6, pos.z);     // Extra uncoil on the curled rear tail loop
        if (stretchK > 0.001) {
            // Elongate torso & tail smoothly backward (+3.8m total stretch into ~17.3m flying serpent!)
            pos.z -= (backT * 2.55 + tailTipT * 1.35) * stretchK;
            // Smoothly uncoil the standing U-arch & high-curled tail toward sleek horizontal centerline y ~ 2.55
            float spineMidY = 2.55;
            float flattenW  = clamp((backT * 0.58 + tailTipT * 0.34) * stretchK, 0.0, 0.88);
            pos.y = mix(pos.y, spineMidY + (pos.y - spineMidY) * 0.38, flattenW);
        }

        // 2. Traveling snake-like sinusoidal S-wave propagating from head -> torso -> streaming tail tip!
        float activeWave = max(amp, 0.55);
        float zCoord     = pos.z;
        float kFreqX     = 0.48;
        float waveArgX   = phase * 2.10 + zCoord * kFreqX;
        float envX       = 0.10 + 1.28 * backT + 0.35 * tailTipT;
        float latScale   = (0.14 * wLand * max(amp, 0.25) + 0.88 * activeWave * wSea + 0.96 * activeWave * wAir);
        float latWave    = sin(waveArgX) * latScale * envX;
        float latSlope   = cos(waveArgX) * kFreqX * latScale * envX;

        // Traveling vertical sky-serpent undulation (graceful swimming/soaring Chinese dragon motion!)
        float kFreqY     = 0.42;
        float waveArgY   = phase * 1.55 + zCoord * kFreqY;
        float vertScale  = (0.12 * activeWave * wSea + 0.50 * activeWave * wAir) * backT;
        float vertWave   = cos(waveArgY) * vertScale;
        float vertSlope  = -sin(waveArgY) * kFreqY * vertScale;

        pos.x += latWave;
        pos.y += vertWave;
        // Bend shading normals smoothly with traveling snake wave so carp scales shimmer as it slithers!
        nrm = normalize(vec3(nrm.x - nrm.z * clamp(latSlope * 0.45, -0.55, 0.55),
                             nrm.y - nrm.z * clamp(vertSlope * 0.45, -0.45, 0.45),
                             nrm.z));
        return;
    }

    // Mode 7 (animParams.w >= 6.5): Tri-Mode Articulated Dragon Skinning (Land Walk / Sea Swim / Air Flight!)
    //   Shared IDENTICALLY between opaque dragon body+bones AND translucent wing membranes for ZERO seam gaps!
    //   boneData: x=part (0=Torso, 1..4=Legs, 5=Head, 6=Tail, 7=WingL, 8=WingR), y=pivY, z=pivZ, w=weight (0..1)
    //   animParams: x=phase, y=amp (stride/swim/flap), z=modeBlend (0=Land, 1=Sea, 2=Air), w=7.0
    if (animParams.w >= 6.5) {
        int part      = int(boneData.x + 0.5);
        float pivotY  = boneData.y;
        float pivotZ  = boneData.z;
        float w       = clamp(boneData.w, 0.0, 1.0);
        float phase   = animParams.x;
        float amp     = clamp(animParams.y, 0.0, 1.45);
        float modeB   = clamp(animParams.z, 0.0, 2.0);
        float wLand   = clamp(1.0 - modeB, 0.0, 1.0);
        float wAir    = clamp(modeB - 1.0, 0.0, 1.0);
        float wSea    = clamp(1.0 - abs(modeB - 1.0), 0.0, 1.0);

        if (w > 0.001) {
            if (part >= 1 && part <= 4) {
                // Legs: Land quadruped stride <-> Sea swimming paddle tuck <-> Air streamlined flight tuck!
                float diagSign = (part == 1 || part == 4) ? 1.0 : -1.0;
                float landAng  = sin(phase) * 0.42 * amp * diagSign;
                float seaAng   = -0.68 + sin(phase * 1.45 + diagSign * 1.2) * 0.18 * max(amp, 0.35);
                float airAng   = -0.82 + sin(phase * 0.5) * 0.05;
                float legAng   = (landAng * wLand + seaAng * wSea + airAng * wAir) * w;
                vec3 pivot     = vec3(pos.x, pivotY, pivotZ);
                pos = rotXAround(pos, pivot, legAng);
                nrm = normalize(rotXDir(nrm, legAng));
            } else if (part == 5) {
                // Head & Neck: majestic breathing sway, aquatic weaving, aerodynamic flight alignment
                vec3 pivot   = vec3(0.0, pivotY, pivotZ);
                float nod    = (sin(phase * 0.7) * 0.06 * wLand
                             + sin(phase * 1.35) * 0.08 * wSea
                             + sin(phase) * 0.07 * max(amp, 0.3) * wAir) * w;
                float yawSw  = (sin(phase * 0.5) * 0.08 * wLand
                             - sin(phase * 1.45) * 0.22 * max(amp, 0.4) * wSea
                             + sin(phase * 0.4) * 0.05 * wAir) * w;
                pos = rotYAround(rotXAround(pos, pivot, nod), pivot, yawSw);
                nrm = normalize(rotYDir(rotXDir(nrm, nod), yawSw));
            } else if (part == 6) {
                // Tail: gentle land whip <-> powerful serpentine Sea swimming undulation <-> Air rudder wave!
                vec3 pivot = vec3(0.0, pivotY, pivotZ);
                float tailDist = max(pivotZ - pos.z, 0.0);
                float landSw = sin(phase * 0.65 - tailDist * 0.25) * 0.18 * (0.35 + 0.65 * amp);
                float seaSw  = sin(phase * 1.55 - tailDist * 0.42) * 0.58 * max(amp, 0.45);
                float airSw  = sin(phase * 0.85 - tailDist * 0.30) * 0.20 * max(amp, 0.35);
                float tailYaw = (landSw * wLand + seaSw * wSea + airSw * wAir) * w;
                float tailPitch = (sin(phase) * 0.12 * max(amp, 0.3) * wAir - 0.08 * wSea) * w;
                pos = rotXAround(rotYAround(pos, pivot, tailYaw), pivot, tailPitch);
                nrm = normalize(rotXDir(rotYDir(nrm, tailYaw), tailPitch));
            } else if (part == 7 || part == 8) {
                // Wings (identical for opaque Wing_L/R AND translucent Wing_L/R_Membrane!):
                //   Land = folded & swept heroically back; Sea = streamlined hydrofoil tuck; Air = deep flapping!
                float side = (part == 7) ? -1.0 : 1.0;
                vec3 shoulder = vec3(side * 1.50, pivotY, pivotZ);

                float airAmp    = max(amp, 0.32);
                float flapAir   = sin(phase) * 0.56 * airAmp + sin(phase - 0.62) * 0.22 * airAmp * w;
                float flapLand  = 0.36 + sin(phase * 0.45) * 0.05;
                float flapSea   = -0.22 + sin(phase * 1.35) * 0.08 * max(amp, 0.35);
                float rollAng   = side * (flapLand * wLand + flapSea * wSea + flapAir * wAir) * w;

                float sweepLand = -side * (0.48 + 0.06 * sin(phase * 0.45));
                float sweepSea  = -side * (0.86 + 0.08 * cos(phase * 1.35));
                float sweepAir  = -side * (0.06 - cos(phase) * 0.14 * airAmp);
                float sweepAng  = (sweepLand * wLand + sweepSea * wSea + sweepAir * wAir) * w;

                pos = rotYAround(rotZAround(pos, shoulder, rollAng), shoulder, sweepAng);
                nrm = normalize(rotYDir(rotZDir(nrm, rollAng), sweepAng));
            }
        }
        // Subtle serpentine lateral body wave in Sea mode (affects whole torso smoothly!)
        if (wSea > 0.01) {
            float bodyWave = sin(phase * 1.55 + pos.z * 0.38) * 0.24 * max(amp, 0.4) * wSea;
            pos.x += bodyWave;
        }
        return;
    }

    // Mode 6 (animParams.w >= 5.5): Dual-Bone Smooth T-Pose Prone Human Swimming Animation!
    if (animParams.w >= 5.5) {
        float wA = boneData.y;
        float wB = boneData.w;
        float wSum = wA + wB;
        if (wSum < 0.001) return;
        float phase = animParams.x;
        float amp   = clamp(animParams.y, 0.25, 1.35);
        vec3 pA, nA, pB, nB;
        evalSwimBone(int(boneData.x + 0.5), pos, nrm, phase, amp, pA, nA);
        if (wB > 0.001) {
            evalSwimBone(int(boneData.z + 0.5), pos, nrm, phase, amp, pB, nB);
            pos = (pA * wA + pB * wB) / wSum;
            nrm = normalize((nA * wA + nB * wB) / wSum);
        } else {
            pos = pA;
            nrm = normalize(nA);
        }
        return;
    }

    // Mode 5 (animParams.w >= 4.5): Smooth Sinusoidal Tropical Fish Swimming Tail Undulation!
    if (animParams.w >= 4.5) {
        float phase = animParams.x;
        float amp   = clamp(animParams.y, 0.0, 0.35);
        float w     = clamp(boneData.w, 0.0, 1.0); // 0 at head, 1 at forked tail tip
        float wave  = sin(phase - pos.z * 7.5);
        float sway  = wave * amp * w;
        pos.x += sway;
        // Subtle normal tilt following the lateral body wave
        float slope = -cos(phase - pos.z * 7.5) * amp * w * 2.2;
        nrm = normalize(vec3(nrm.x, nrm.y, nrm.z + slope * nrm.x));
        return;
    }

    // Mode 4 (animParams.w ~ 4.0): Articulated Quadruped 4-Leg Trot, Head Grazing & Tail Swish!
    if (animParams.w >= 3.5) {
        int part = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float w = boneData.w;
        float phase  = animParams.x;
        float stride = clamp(animParams.y, 0.0, 1.4);
        float graze  = clamp(animParams.z, 0.0, 0.85);

        if (part >= 1 && part <= 4 && w > 0.001) {
            // Diagonal quadruped gait: FL(1) & BR(4) move together, FR(2) & BL(3) opposite!
            float diagSign = (part == 1 || part == 4) ? 1.0 : -1.0;
            float swing = sin(phase) * 0.38 * stride * diagSign * w;
            vec3 pivot = vec3(pos.x, pivotY, pivotZ);
            pos = rotXAround(pos, pivot, swing);
            nrm = normalize(rotXDir(nrm, swing));
        } else if (part == 5 && w > 0.001) {
            vec3 neckPiv = vec3(0.0, pivotY, pivotZ);
            float headPitch = (graze + sin(phase * 0.5) * 0.05 * stride) * w;
            float headYaw   = sin(phase * 0.35 + 1.2) * 0.10 * w;
            pos = rotYAround(rotXAround(pos, neckPiv, headPitch), neckPiv, headYaw);
            nrm = normalize(rotYDir(rotXDir(nrm, headPitch), headYaw));
        } else if (part == 6 && w > 0.001) {
            vec3 tailPiv = vec3(0.0, pivotY, pivotZ);
            float swish = sin(phase * 1.3 + 0.7) * 0.24 * w;
            pos = rotYAround(pos, tailPiv, swish);
            nrm = normalize(rotYDir(nrm, swish));
        }
        return;
    }

    float wA = boneData.y;
    float wB = boneData.w;
    float wSum = wA + wB;
    if (wSum < 0.001) return;

    vec3 pA, nA, pB, nB;
    if (animParams.w > 1.45) {
        // Articulated 10-Bone Ragdoll Limb Flail & Sprawl Mode!
        float ragBlend = clamp(animParams.w - 1.5, 0.0, 1.0);
        float flailPhase = animParams.x;
        float flailAmp   = clamp(animParams.y, 0.0, 1.5);
        float poseSeed   = animParams.z;
        evalRagdollBone(int(boneData.x + 0.5), pos, nrm, flailPhase, flailAmp, poseSeed, ragBlend, pA, nA);
        if (wB > 0.001) {
            evalRagdollBone(int(boneData.z + 0.5), pos, nrm, flailPhase, flailAmp, poseSeed, ragBlend, pB, nB);
            pos = (pA * wA + pB * wB) / wSum;
            nrm = normalize((nA * wA + nB * wB) / wSum);
        } else {
            pos = pA;
            nrm = normalize(nA);
        }
        return;
    }

    float phase = animParams.x;
    float stride = clamp(animParams.y, 0.0, 1.35);
    float aimPitch = animParams.z;

    evalSingleBone(int(boneData.x + 0.5), pos, nrm, phase, stride, aimPitch, pA, nA);
    if (wB > 0.001) {
        evalSingleBone(int(boneData.z + 0.5), pos, nrm, phase, stride, aimPitch, pB, nB);
        pos = (pA * wA + pB * wB) / wSum;
        nrm = normalize((nA * wA + nB * wB) / wSum);
    } else {
        pos = pA;
        nrm = normalize(nA);
    }
}

// Position-only skinning variants (skips all unused normal rotations for CSM shadows & prev-frame motion vectors!)
vec3 evalSingleBonePosOnly(int boneId, vec3 p, float phase, float stride, float aimPitch) {
    float s = sin(phase);
    float c = cos(phase);
    float bobY = abs(c) * 0.045 * stride;
    float hipSwayX = s * 0.025 * stride;
    float spineTwist = s * 0.14 * stride;
    float breath = sin(phase * 0.35 + 1.0) * 0.008;

    vec3 outP = p;
    vec3 hipL   = vec3(-0.105, 0.900, 0.0);
    vec3 hipR   = vec3( 0.105, 0.900, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.490, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.490, 0.0);
    vec3 shL    = vec3(-0.175, 1.385, 0.0);
    vec3 shR    = vec3( 0.175, 1.385, 0.0);
    vec3 elbL   = vec3(-0.460, 1.375, 0.0);
    vec3 elbR   = vec3( 0.460, 1.375, 0.0);
    vec3 pelvis = vec3( 0.000, 0.920, 0.0);
    vec3 neck   = vec3( 0.000, 1.500, 0.0);
    const float kArmDown = 1.335;

    if (boneId == 0) {
        outP += vec3(hipSwayX, bobY, 0.0);
    } else if (boneId == 1) {
        outP = rotYAround(outP, pelvis, spineTwist);
        outP = rotXAround(outP, pelvis, 0.06 * stride + breath);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
    } else if (boneId == 2) {
        float headTurn = -spineTwist * 0.45;
        outP = rotYAround(outP, neck, headTurn);
        outP = rotXAround(outP, neck, clamp(aimPitch * 0.4, -0.35, 0.35));
        outP += vec3(hipSwayX * 0.6, bobY, 0.0);
    } else if (boneId == 3) {
        float swing = -s * 0.56 * stride;
        outP = rotZAround(outP, shL, kArmDown);
        outP = rotXAround(outP, shL, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
    } else if (boneId == 4) {
        float swing = -s * 0.56 * stride;
        float bend  = 0.14 + (0.18 + max(0.0, -s) * 0.42) * stride;
        outP = rotYAround(outP, elbL, bend);
        outP = rotZAround(outP, shL, kArmDown);
        outP = rotXAround(outP, shL, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
    } else if (boneId == 5) {
        float swing = s * 0.56 * stride;
        outP = rotZAround(outP, shR, -kArmDown);
        outP = rotXAround(outP, shR, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
    } else if (boneId == 6) {
        float swing = s * 0.56 * stride;
        float bend  = 0.14 + (0.18 + max(0.0, s) * 0.42) * stride;
        outP = rotYAround(outP, elbR, -bend);
        outP = rotZAround(outP, shR, -kArmDown);
        outP = rotXAround(outP, shR, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
    } else if (boneId == 7) {
        float swing = s * 0.62 * stride;
        outP = rotXAround(outP, hipL, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
    } else if (boneId == 8) {
        float swing = s * 0.62 * stride;
        float kneeBend = max(0.0, -c) * 0.68 * stride;
        outP = rotXAround(outP, kneeL, kneeBend);
        outP = rotXAround(outP, hipL, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
    } else if (boneId == 9) {
        float swing = -s * 0.62 * stride;
        outP = rotXAround(outP, hipR, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
    } else if (boneId == 10) {
        float swing = -s * 0.62 * stride;
        float kneeBend = max(0.0, c) * 0.68 * stride;
        outP = rotXAround(outP, kneeR, kneeBend);
        outP = rotXAround(outP, hipR, swing);
        outP += vec3(hipSwayX, bobY, 0.0);
    }
    return outP;
}

vec3 evalRagdollBonePosOnly(int boneId, vec3 p, float flailPhase, float flailAmp, float seed, float blend) {
    vec3 outP = p;
    float r1 = sin(seed * 1.73 + 0.4);
    float r2 = cos(seed * 2.41 + 1.1);
    float r3 = sin(seed * 3.17 + 2.3);
    float r4 = cos(seed * 4.09 + 0.7);
    float flA = sin(flailPhase) * flailAmp;
    float flB = cos(flailPhase * 1.23 + 0.9) * flailAmp;

    vec3 hipL   = vec3(-0.105, 0.900, 0.0);
    vec3 hipR   = vec3( 0.105, 0.900, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.490, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.490, 0.0);
    vec3 shL    = vec3(-0.175, 1.385, 0.0);
    vec3 shR    = vec3( 0.175, 1.385, 0.0);
    vec3 elbL   = vec3(-0.460, 1.375, 0.0);
    vec3 elbR   = vec3( 0.460, 1.375, 0.0);
    vec3 pelvis = vec3( 0.000, 0.920, 0.0);
    vec3 neck   = vec3( 0.000, 1.500, 0.0);

    float spineYaw  = (r1 * 0.24 + flB * 0.18) * blend;
    float spineBend = (r2 * 0.18 + flA * 0.16) * blend;

    if (boneId == 1) {
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
    } else if (boneId == 2) {
        float hZ = (r3 * 0.42 + flA * 0.28) * blend;
        float hY = (r1 * 0.52 + flB * 0.25) * blend;
        float hX = (0.18 + r2 * 0.28 + flB * 0.30) * blend;
        outP = rotZAround(outP, neck, hZ);
        outP = rotXAround(outP, neck, hX);
        outP = rotYAround(outP, neck, hY);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
    } else if (boneId == 3) {
        float sZ = 1.38 - (0.55 + 0.58 * abs(r1) + flA * 0.48) * blend;
        float sX = (r2 * 0.65 + flB * 0.65) * blend;
        outP = rotZAround(outP, shL, sZ);
        outP = rotXAround(outP, shL, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
    } else if (boneId == 4) {
        float sZ = 1.38 - (0.55 + 0.58 * abs(r1) + flA * 0.48) * blend;
        float sX = (r2 * 0.65 + flB * 0.65) * blend;
        float eBend = 0.14 + (0.35 + 0.65 * abs(r3) + abs(flB) * 0.45) * blend;
        outP = rotYAround(outP, elbL, eBend);
        outP = rotZAround(outP, shL, sZ);
        outP = rotXAround(outP, shL, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
    } else if (boneId == 5) {
        float sZ = -1.38 + (0.50 + 0.62 * abs(r2) - flB * 0.48) * blend;
        float sX = (r4 * 0.72 - flA * 0.65) * blend;
        outP = rotZAround(outP, shR, sZ);
        outP = rotXAround(outP, shR, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
    } else if (boneId == 6) {
        float sZ = -1.38 + (0.50 + 0.62 * abs(r2) - flB * 0.48) * blend;
        float sX = (r4 * 0.72 - flA * 0.65) * blend;
        float eBend = 0.14 + (0.30 + 0.72 * abs(r4) + abs(flA) * 0.45) * blend;
        outP = rotYAround(outP, elbR, -eBend);
        outP = rotZAround(outP, shR, sZ);
        outP = rotXAround(outP, shR, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
    } else if (boneId == 7) {
        float tZ = -(0.16 + 0.24 * abs(r3) + flA * 0.16) * blend;
        float tX = (-0.15 + r1 * 0.42 + flB * 0.52) * blend;
        outP = rotZAround(outP, hipL, tZ);
        outP = rotXAround(outP, hipL, tX);
    } else if (boneId == 8) {
        float tZ = -(0.16 + 0.24 * abs(r3) + flA * 0.16) * blend;
        float tX = (-0.15 + r1 * 0.42 + flB * 0.52) * blend;
        float kBend = (0.28 + 0.85 * abs(r2) + abs(flA) * 0.42) * blend;
        outP = rotXAround(outP, kneeL, kBend);
        outP = rotZAround(outP, hipL, tZ);
        outP = rotXAround(outP, hipL, tX);
    } else if (boneId == 9) {
        float tZ = (0.14 + 0.26 * abs(r4) - flB * 0.16) * blend;
        float tX = (-0.12 - r2 * 0.40 - flA * 0.52) * blend;
        outP = rotZAround(outP, hipR, tZ);
        outP = rotXAround(outP, hipR, tX);
    } else if (boneId == 10) {
        float tZ = (0.14 + 0.26 * abs(r4) - flB * 0.16) * blend;
        float tX = (-0.12 - r2 * 0.40 - flA * 0.52) * blend;
        float kBend = (0.22 + 0.90 * abs(r1) + abs(flB) * 0.42) * blend;
        outP = rotXAround(outP, kneeR, kBend);
        outP = rotZAround(outP, hipR, tZ);
        outP = rotXAround(outP, hipR, tX);
    }
    return outP;
}

vec3 applyHumanSkinningPosOnly(vec3 pos, vec4 boneData, vec4 animParams) {
    if (animParams.w < 0.5) return pos;

    // Mode 9: Colossal Bipedal Ocean Kaiju Titan (Position-Only for CSM Shadows & TAA Motion Vectors!)
    if (animParams.w >= 8.5) {
        int part     = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float w      = clamp(boneData.w, 0.0, 1.0);
        float phase  = animParams.x;
        float stride = clamp(animParams.y, 0.0, 1.4);
        float roar   = clamp(animParams.z, 0.0, 1.5);
        float s = sin(phase);
        float c = cos(phase);
        if (w > 0.001) {
            if (part == 3 || part == 4) {
                float side = (part == 3) ? 1.0 : -1.0;
                pos = rotXAround(pos, vec3(pos.x, pivotY, pivotZ), s * 0.24 * stride * side * w);
            } else if (part == 1 || part == 2) {
                float side = (part == 1) ? -1.0 : 1.0;
                float armPitch = (-s * 0.18 * stride * side - roar * (0.28 + sin(phase * 2.2 + side) * 0.14)) * w;
                float armOut   = (side * roar * 0.12) * w;
                vec3 pivot = vec3(pos.x, pivotY, pivotZ);
                pos = rotXAround(rotZAround(pos, pivot, armOut), pivot, armPitch);
            } else if (part == 5) {
                vec3 pivot = vec3(0.0, pivotY, pivotZ);
                float headPitch = (-0.14 * roar + sin(phase * 0.5) * 0.04) * w;
                float headYaw   = (sin(phase * 0.8) * 0.08 + sin(phase * 3.0) * 0.05 * roar) * w;
                pos = rotYAround(rotXAround(pos, pivot, headPitch), pivot, headYaw);
            } else if (part == 6) {
                vec3 pivot = vec3(0.0, pivotY, pivotZ);
                float tailDist = max(pivotZ - pos.z, 0.0);
                float tailYaw  = (sin(phase - tailDist * 0.08) * (0.20 + 0.14 * stride + 0.14 * roar)) * w;
                float tailLift = (cos(phase * 0.7 - tailDist * 0.05) * 0.06) * w;
                pos = rotXAround(rotYAround(pos, pivot, tailYaw), pivot, tailLift);
            }
        }
        float footPin = smoothstep(2.0, 14.0, pos.y);
        pos.y += (abs(c) * 0.85 * stride + sin(phase * 0.6) * 0.28) * footPin;
        pos.x += (s * 0.62 * stride) * footPin;
        return pos;
    }

    // Mode 8: East Asian Serpentine Sea Lung (Land / Sea / Snake-Like Stretched Air!)
    if (animParams.w >= 7.5) {
        int part     = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float w      = clamp(boneData.w, 0.0, 1.0);
        float phase  = animParams.x;
        float amp    = clamp(animParams.y, 0.0, 1.45);
        float modeB  = clamp(animParams.z, 0.0, 2.0);
        float wLand  = clamp(1.0 - modeB, 0.0, 1.0);
        float wAir   = clamp(modeB - 1.0, 0.0, 1.0);
        float wSea   = clamp(1.0 - abs(modeB - 1.0), 0.0, 1.0);

        if (w > 0.001) {
            if (part >= 1 && part <= 4) {
                float diagSign = (part == 1 || part == 4) ? 1.0 : -1.0;
                float landAng  = sin(phase) * 0.42 * amp * diagSign;
                float seaAng   = -1.08 + sin(phase * 1.65 + diagSign * 1.2) * 0.12 * max(amp, 0.35);
                float airAng   = -1.18 + sin(phase * 1.25 + diagSign * 0.8) * 0.10 * max(amp, 0.35);
                pos = rotXAround(pos, vec3(pos.x, pivotY, pivotZ), (landAng * wLand + seaAng * wSea + airAng * wAir) * w);
            } else if (part == 5) {
                vec3 pivot  = vec3(0.0, pivotY, pivotZ);
                float neckStream = (0.28 * wAir + 0.20 * wSea);
                float nod   = (sin(phase * 0.7) * 0.06 * wLand + sin(phase * 1.55) * 0.08 * wSea + cos(phase * 1.50) * 0.08 * max(amp, 0.4) * wAir + neckStream) * w;
                float yawSw = (sin(phase * 0.5) * 0.08 * wLand - sin(phase * 1.85) * 0.18 * max(amp, 0.45) * wSea - sin(phase * 1.85) * 0.16 * max(amp, 0.45) * wAir) * w;
                pos = rotYAround(rotXAround(pos, pivot, nod), pivot, yawSw);
            }
        }
        float stretchK = clamp(wSea * 0.74 + wAir * 1.0, 0.0, 1.0);
        float backT    = smoothstep(2.9, -6.4, pos.z);
        float tailTipT = smoothstep(-2.0, -6.6, pos.z);
        if (stretchK > 0.001) {
            pos.z -= (backT * 2.55 + tailTipT * 1.35) * stretchK;
            float spineMidY = 2.55;
            float flattenW  = clamp((backT * 0.58 + tailTipT * 0.34) * stretchK, 0.0, 0.88);
            pos.y = mix(pos.y, spineMidY + (pos.y - spineMidY) * 0.38, flattenW);
        }
        float activeWave = max(amp, 0.55);
        float envX       = 0.10 + 1.28 * backT + 0.35 * tailTipT;
        float latScale   = (0.14 * wLand * max(amp, 0.25) + 0.88 * activeWave * wSea + 0.96 * activeWave * wAir);
        pos.x += sin(phase * 2.10 + pos.z * 0.48) * latScale * envX;
        pos.y += cos(phase * 1.55 + pos.z * 0.42) * (0.12 * activeWave * wSea + 0.50 * activeWave * wAir) * backT;
        return pos;
    }

    // Mode 7: Winged Tri-Mode Articulated Dragon (Land / Sea / Air!)
    if (animParams.w >= 6.5) {
        int part     = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float w      = clamp(boneData.w, 0.0, 1.0);
        float phase  = animParams.x;
        float amp    = clamp(animParams.y, 0.0, 1.45);
        float modeB  = clamp(animParams.z, 0.0, 2.0);
        float wLand  = clamp(1.0 - modeB, 0.0, 1.0);
        float wAir   = clamp(modeB - 1.0, 0.0, 1.0);
        float wSea   = clamp(1.0 - abs(modeB - 1.0), 0.0, 1.0);

        if (w > 0.001) {
            if (part >= 1 && part <= 4) {
                float diagSign = (part == 1 || part == 4) ? 1.0 : -1.0;
                float landAng  = sin(phase) * 0.42 * amp * diagSign;
                float seaAng   = -0.68 + sin(phase * 1.45 + diagSign * 1.2) * 0.18 * max(amp, 0.35);
                float airAng   = -0.82 + sin(phase * 0.5) * 0.05;
                pos = rotXAround(pos, vec3(pos.x, pivotY, pivotZ), (landAng * wLand + seaAng * wSea + airAng * wAir) * w);
            } else if (part == 5) {
                vec3 pivot  = vec3(0.0, pivotY, pivotZ);
                float nod   = (sin(phase * 0.7) * 0.06 * wLand + sin(phase * 1.35) * 0.08 * wSea + sin(phase) * 0.07 * max(amp, 0.3) * wAir) * w;
                float yawSw = (sin(phase * 0.5) * 0.08 * wLand - sin(phase * 1.45) * 0.22 * max(amp, 0.4) * wSea + sin(phase * 0.4) * 0.05 * wAir) * w;
                pos = rotYAround(rotXAround(pos, pivot, nod), pivot, yawSw);
            } else if (part == 6) {
                vec3 pivot = vec3(0.0, pivotY, pivotZ);
                float tailDist = max(pivotZ - pos.z, 0.0);
                float landSw = sin(phase * 0.65 - tailDist * 0.25) * 0.18 * (0.35 + 0.65 * amp);
                float seaSw  = sin(phase * 1.55 - tailDist * 0.42) * 0.58 * max(amp, 0.45);
                float airSw  = sin(phase * 0.85 - tailDist * 0.30) * 0.20 * max(amp, 0.35);
                float tailYaw   = (landSw * wLand + seaSw * wSea + airSw * wAir) * w;
                float tailPitch = (sin(phase) * 0.12 * max(amp, 0.3) * wAir - 0.08 * wSea) * w;
                pos = rotXAround(rotYAround(pos, pivot, tailYaw), pivot, tailPitch);
            } else if (part == 7 || part == 8) {
                float side = (part == 7) ? -1.0 : 1.0;
                vec3 shoulder = vec3(side * 1.50, pivotY, pivotZ);
                float airAmp    = max(amp, 0.32);
                float flapAir   = sin(phase) * 0.56 * airAmp + sin(phase - 0.62) * 0.22 * airAmp * w;
                float flapLand  = 0.36 + sin(phase * 0.45) * 0.05;
                float flapSea   = -0.22 + sin(phase * 1.35) * 0.08 * max(amp, 0.35);
                float rollAng   = side * (flapLand * wLand + flapSea * wSea + flapAir * wAir) * w;
                float sweepLand = -side * (0.48 + 0.06 * sin(phase * 0.45));
                float sweepSea  = -side * (0.86 + 0.08 * cos(phase * 1.35));
                float sweepAir  = -side * (0.06 - cos(phase) * 0.14 * airAmp);
                float sweepAng  = (sweepLand * wLand + sweepSea * wSea + sweepAir * wAir) * w;
                pos = rotYAround(rotZAround(pos, shoulder, rollAng), shoulder, sweepAng);
            }
        }
        if (wSea > 0.01) {
            pos.x += sin(phase * 1.55 + pos.z * 0.38) * 0.24 * max(amp, 0.4) * wSea;
        }
        return pos;
    }

    // Mode 6: Dual-Bone Smooth T-Pose Prone Human Swimming (Position-Only for CSM Shadows & TAA Motion Vectors!)
    if (animParams.w >= 5.5) {
        float wA = boneData.y;
        float wB = boneData.w;
        float wSum = wA + wB;
        if (wSum < 0.001) return pos;
        float phase = animParams.x;
        float amp   = clamp(animParams.y, 0.25, 1.35);
        vec3 pA = evalSwimBonePosOnly(int(boneData.x + 0.5), pos, phase, amp);
        if (wB > 0.001) {
            vec3 pB = evalSwimBonePosOnly(int(boneData.z + 0.5), pos, phase, amp);
            return (pA * wA + pB * wB) / wSum;
        }
        return pA;
    }

    // Mode 3: Avian
    if (animParams.w > 2.5 && animParams.w < 3.5) {
        int part = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float tipW   = boneData.w;
        float phase  = animParams.x;
        float amp    = animParams.y;
        float groundTuck = animParams.z;

        if (part == 1 || part == 2) {
            float side = (part == 1) ? -1.0 : 1.0;
            float w = clamp(tipW, 0.0, 1.0);
            if (w > 0.001) {
                vec3 shoulder = vec3(side * 0.06, pivotY, pivotZ);
                if (groundTuck > 0.5) {
                    vec3 q = pos - shoulder;
                    vec3 tucked = shoulder + vec3(q.x * 0.14, q.y - abs(q.x) * 0.16, q.z - abs(q.x) * 0.58);
                    return mix(pos, tucked, w);
                } else {
                    float flapAng = side * (sin(phase) * amp * w + sin(phase - 0.58) * amp * 0.38 * w * w);
                    return rotZAround(pos, shoulder, flapAng);
                }
            }
        } else if (part == 3 && groundTuck > 0.5) {
            float w = clamp(tipW, 0.0, 1.0);
            if (w > 0.001) {
                vec3 neck = vec3(0.0, pivotY, pivotZ);
                float pw = max(0.0, sin(phase * 0.38));
                float pw2 = pw * pw;
                float peckWave = pw2 * pw2 * pw2;
                float bobZ = sin(phase * 2.0) * 0.022 * clamp(amp, 0.0, 1.0) * w;
                return rotXAround(pos, neck, peckWave * 0.68 * w) + vec3(0.0, 0.0, bobZ);
            }
        }
        return pos;
    }

    // Mode 4: Quadruped
    if (animParams.w >= 3.5) {
        int part = int(boneData.x + 0.5);
        float pivotY = boneData.y;
        float pivotZ = boneData.z;
        float w = boneData.w;
        float phase  = animParams.x;
        float stride = clamp(animParams.y, 0.0, 1.4);
        float graze  = clamp(animParams.z, 0.0, 0.85);

        if (part >= 1 && part <= 4 && w > 0.001) {
            float diagSign = (part == 1 || part == 4) ? 1.0 : -1.0;
            float swing = sin(phase) * 0.38 * stride * diagSign * w;
            return rotXAround(pos, vec3(pos.x, pivotY, pivotZ), swing);
        } else if (part == 5 && w > 0.001) {
            vec3 neckPiv = vec3(0.0, pivotY, pivotZ);
            float headPitch = (graze + sin(phase * 0.5) * 0.05 * stride) * w;
            float headYaw   = sin(phase * 0.35 + 1.2) * 0.10 * w;
            return rotYAround(rotXAround(pos, neckPiv, headPitch), neckPiv, headYaw);
        } else if (part == 6 && w > 0.001) {
            vec3 tailPiv = vec3(0.0, pivotY, pivotZ);
            float swish = sin(phase * 1.3 + 0.7) * 0.24 * w;
            return rotYAround(pos, tailPiv, swish);
        }
        return pos;
    }

    float wA = boneData.y;
    float wB = boneData.w;
    float wSum = wA + wB;
    if (wSum < 0.001) return pos;

    if (animParams.w > 1.45) {
        float ragBlend = clamp(animParams.w - 1.5, 0.0, 1.0);
        float flailPhase = animParams.x;
        float flailAmp   = clamp(animParams.y, 0.0, 1.5);
        float poseSeed   = animParams.z;
        vec3 pA = evalRagdollBonePosOnly(int(boneData.x + 0.5), pos, flailPhase, flailAmp, poseSeed, ragBlend);
        if (wB > 0.001) {
            vec3 pB = evalRagdollBonePosOnly(int(boneData.z + 0.5), pos, flailPhase, flailAmp, poseSeed, ragBlend);
            return (pA * wA + pB * wB) / wSum;
        }
        return pA;
    }

    float phase = animParams.x;
    float stride = clamp(animParams.y, 0.0, 1.35);
    float aimPitch = animParams.z;
    vec3 pA = evalSingleBonePosOnly(int(boneData.x + 0.5), pos, phase, stride, aimPitch);
    if (wB > 0.001) {
        vec3 pB = evalSingleBonePosOnly(int(boneData.z + 0.5), pos, phase, stride, aimPitch);
        return (pA * wA + pB * wB) / wSum;
    }
    return pA;
}

// ============================================================================
// Wind-Driven Procedural Foliage Sway (Shared by G-Buffer & CSM Shadows!)
// ============================================================================
vec3 evalFoliageWindOffset(vec3 worldPos, float localHeight, float timeSec) {
    float h = max(localHeight, 0.0);
    float flex = smoothstep(0.35, 2.2, h) * min(h * 0.14, 1.35);
    if (flex < 0.001) return vec3(0.0);

    vec2 wind = scene.weatherWind.xy;
    float windSpd = length(wind);
    vec2 windDir = (windSpd > 0.1) ? (wind / windSpd) : vec2(0.84, 0.54);
    vec2 windPerp = vec2(-windDir.y, windDir.x);

    float stormBoost = 1.0 + clamp(scene.weatherParams.x, 0.0, 1.0) * 1.45;
    float amp = clamp(0.045 + windSpd * 0.018, 0.045, 0.42) * stormBoost;

    float gustPhase = dot(worldPos.xz, windDir) * 0.11 - timeSec * (1.35 + windSpd * 0.12);
    float primarySway = sin(gustPhase) * 0.65 + sin(gustPhase * 2.13 + 1.4) * 0.35;
    float flutterPhase = dot(worldPos.xz, windPerp) * 0.65 + worldPos.y * 0.45 + timeSec * (3.1 + windSpd * 0.25);
    float flutter = sin(flutterPhase) * 0.22;

    vec2 offXZ = (windDir * (0.35 + primarySway) + windPerp * flutter) * (amp * flex);
    float offY = -dot(offXZ, offXZ) * 0.18;
    return vec3(offXZ.x, offY, offXZ.y);
}

// ============================================================================
// Common Helper Functions
// ============================================================================
vec3 reconstructWorldPos(vec2 uv, float depth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = scene.invViewProj * clip;
    return world.xyz / max(world.w, 1e-6);
}

vec3 reconstructViewPos(vec2 uv, float depth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 viewP = scene.invProj * clip;
    return viewP.xyz / max(viewP.w, 1e-6);
}

float linearizeDepth(float d) {
    float zNear = scene.prevJitterNearFar.z;
    float zFar  = scene.prevJitterNearFar.w;
    return (zNear * zFar) / max(zFar - d * (zFar - zNear), 1e-5);
}

// ============================================================================
// Box-Projected Parallax-Corrected Cubemap Sampling (Lagarde 2012)
// Corrects reflection vector R from worldPos against the local city/street
// bounding box around the live-captured reflection probe origin!
// ============================================================================
vec3 parallaxCorrectCubeDir(vec3 worldPos, vec3 R) {
    vec3 boxMin = scene.probeBoxMin.xyz;
    vec3 boxMax = scene.probeBoxMax.xyz;
    vec3 probePos = scene.probePosRadius.xyz;

    // Outside box -> smoothly fall back to standard infinite direction
    vec3 clampedP = clamp(worldPos, boxMin + vec3(0.25), boxMax - vec3(0.25));
    vec3 safeR = vec3(
        abs(R.x) < 1e-5 ? (R.x >= 0.0 ? 1e-5 : -1e-5) : R.x,
        abs(R.y) < 1e-5 ? (R.y >= 0.0 ? 1e-5 : -1e-5) : R.y,
        abs(R.z) < 1e-5 ? (R.z >= 0.0 ? 1e-5 : -1e-5) : R.z
    );
    vec3 t0 = (boxMax - clampedP) / safeR;
    vec3 t1 = (boxMin - clampedP) / safeR;
    vec3 tMax = max(t0, t1);
    float tHit = min(min(tMax.x, tMax.y), tMax.z);
    if (tHit > 0.0) {
        vec3 hitPos = clampedP + R * tHit;
        vec3 corrDir = normalize(hitPos - probePos);
        // Smooth blend near box perimeter so distant geometry never warps
        float distFromProbe = length(worldPos - probePos);
        float blend = 1.0 - smoothstep(scene.probePosRadius.w * 0.72, scene.probePosRadius.w * 1.15, distFromProbe);
        return normalize(mix(R, corrDir, blend));
    }
    return R;
}

// Evaluate SH L1 Dynamic GI probe grid with trilinear interpolation
vec3 sampleDynamicGI(vec3 worldPos, vec3 N) {
    vec3 gridSize = scene.giGridMax.xyz - scene.giGridMin.xyz;
    vec3 uvw = clamp((worldPos - scene.giGridMin.xyz) / max(gridSize, vec3(1.0)), vec3(0.0), vec3(0.999));
    vec3 fCoord = uvw * vec3(float(GI_GRID_X - 1), float(GI_GRID_Y - 1), float(GI_GRID_Z - 1));
    ivec3 base = ivec3(floor(fCoord));
    vec3 frac = fract(fCoord);

    vec4 shBasis = vec4(1.0, N.x, N.y, N.z);
    vec3 accum = vec3(0.0);
    float totalW = 0.0;

    for (int dz = 0; dz <= 1; ++dz) {
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                ivec3 c = clamp(base + ivec3(dx, dy, dz), ivec3(0), ivec3(GI_GRID_X - 1, GI_GRID_Y - 1, GI_GRID_Z - 1));
                float w = (dx == 0 ? (1.0 - frac.x) : frac.x) *
                          (dy == 0 ? (1.0 - frac.y) : frac.y) *
                          (dz == 0 ? (1.0 - frac.z) : frac.z);
                int idx = (c.z * GI_GRID_Y + c.y) * GI_GRID_X + c.x;
                GpuGIProbe p = giProbes[idx];
                vec3 irrad = vec3(
                    max(0.0, dot(p.shR, shBasis)),
                    max(0.0, dot(p.shG, shBasis)),
                    max(0.0, dot(p.shB, shBasis))
                );
                accum += irrad * w;
                totalW += w;
            }
        }
    }
    return accum / max(totalW, 1e-4);
}

// Analytical atmospheric sky color
vec3 evalAtmosphericSky(vec3 dir, vec3 sunDir, vec3 sunColor, vec3 zenithCol, vec3 horizonCol) {
    vec3 d = normalize(dir);
    float up = clamp(d.y, -0.2, 1.0);
    float horizonFactor = pow(1.0 - max(up, 0.0), 3.2);
    vec3 sky = mix(zenithCol, horizonCol, horizonFactor);

    if (d.y < 0.0) {
        sky = mix(horizonCol * 0.45, zenithCol * 0.15, clamp(-d.y * 3.0, 0.0, 1.0));
    }

    float sunCos = max(dot(d, normalize(sunDir)), 0.0);
    float sc2 = sunCos * sunCos;
    float sc4 = sc2 * sc2;
    float sc8 = sc4 * sc4;
    float sc12 = sc8 * sc4;
    float sc128 = pow8(pow2(sc8));
    float mieHalo = sc12 * 0.45 + sc128 * 1.8;
    float sunDisk = smoothstep(0.99935, 0.99975, sunCos) * 28.0;
    float sunVis = smoothstep(-0.08, 0.08, sunDir.y);
    sky += sunColor * (mieHalo + sunDisk) * sunVis;
    return max(sky, vec3(0.0));
}

// Shared ocean Gerstner wave height matching CPU C++ sampleOceanWaveHeight()
float evalOceanWave(vec2 xz, float time, out vec3 outNormal) {
    const vec4 w0 = vec4( 0.86,  0.51, 0.38, 0.065);
    const vec4 w1 = vec4(-0.42,  0.91, 0.24, 0.115);
    const vec4 w2 = vec4( 0.31, -0.95, 0.14, 0.210);
    const vec4 w3 = vec4(-0.92, -0.39, 0.08, 0.370);
    const vec4 spd = vec4(1.35, 1.75, 2.25, 2.80);

    float h = 0.0;
    vec2 dh = vec2(0.0);

    float p0 = dot(xz, w0.xy) * w0.w + time * spd.x;
    h += sin(p0) * w0.z; dh += w0.xy * (cos(p0) * w0.z * w0.w);

    float p1 = dot(xz, w1.xy) * w1.w + time * spd.y;
    h += sin(p1) * w1.z; dh += w1.xy * (cos(p1) * w1.z * w1.w);

    float p2 = dot(xz, w2.xy) * w2.w + time * spd.z;
    h += sin(p2) * w2.z; dh += w2.xy * (cos(p2) * w2.z * w2.w);

    float p3 = dot(xz, w3.xy) * w3.w + time * spd.w;
    h += sin(p3) * w3.z; dh += w3.xy * (cos(p3) * w3.z * w3.w);

    outNormal = normalize(vec3(-dh.x, 1.0, -dh.y));
    return h;
}

// ============================================================================
// Indoor Hall & Coastal Bridge Underpass Shelter Check (Keeps Interiors Dry!)
// ============================================================================
bool isInsideRoofOrBridge(vec3 worldPos) {
    for (int i = 0; i < 4; ++i) {
        if (scene.indoorBoxesMin[i].w > 0.5) {
            vec3 bMin = scene.indoorBoxesMin[i].xyz;
            vec3 bMax = scene.indoorBoxesMax[i].xyz;
            if (all(greaterThanEqual(worldPos, bMin)) && all(lessThanEqual(worldPos, bMax))) {
                return true;
            }
        }
    }
    // Two Twin Coastal Arch Bridge spans: road decks shelter the underpasses below y < 8.7
    if ((abs(worldPos.x - 288.0) < 10.2 || abs(worldPos.x - 432.0) < 10.2) &&
        worldPos.z >= 234.0 && worldPos.z <= 342.0 && worldPos.y < 8.7) {
        return true;
    }
    return false;
}

float _commonHash21(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float _commonNoise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = _commonHash21(i);
    float b = _commonHash21(i + vec2(1.0, 0.0));
    float c = _commonHash21(i + vec2(0.0, 1.0));
    float d = _commonHash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// High-frequency world-space FBM (0.5 - 3.5 cycles/m) for crisp street puddle borders
float _commonPuddleFbm(vec2 worldXZ) {
    const mat2 r = mat2(0.80, 0.60, -0.60, 0.80);
    float n0 = _commonNoise2D(worldXZ * 0.55);
    vec2 p1 = r * (worldXZ * 1.45) + vec2(11.7, 5.3);
    float n1 = _commonNoise2D(p1);
    vec2 p2 = r * (p1 * 2.25) + vec2(17.1, 9.4);
    float n2 = _commonNoise2D(p2);
    return n0 * 0.52 + n1 * 0.31 + n2 * 0.17;
}

float _commonHash31(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

float _commonNoise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = _commonHash31(i + vec3(0, 0, 0));
    float n100 = _commonHash31(i + vec3(1, 0, 0));
    float n010 = _commonHash31(i + vec3(0, 1, 0));
    float n110 = _commonHash31(i + vec3(1, 1, 0));
    float n001 = _commonHash31(i + vec3(0, 0, 1));
    float n101 = _commonHash31(i + vec3(1, 0, 1));
    float n011 = _commonHash31(i + vec3(0, 1, 1));
    float n111 = _commonHash31(i + vec3(1, 1, 1));
    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    float nxy0 = mix(nx00, nx10, f.y);
    float nxy1 = mix(nx01, nx11, f.y);
    return mix(nxy0, nxy1, f.z);
}

// ============================================================================
// World-Space Rain Wetness Map + Animated Concentric Raindrop Ripples (Lagarde PBR)
// Shared by G-Buffer meshes (streets, sidewalks, buildings, cars) & RVT Terrain!
// ============================================================================
vec2 evalRainRippleNormal(vec2 worldXZ, float time, float intensity) {
    if (intensity < 0.02) return vec2(0.0);
    vec2 totalGrad = vec2(0.0);
    // Two offset cellular grids at different scales for natural overlapping rain rings
    for (int layer = 0; layer < 2; ++layer) {
        float scale = (layer == 0) ? 1.45 : 2.35;
        vec2 p = worldXZ * scale + vec2(float(layer) * 13.7, float(layer) * 29.3);
        vec2 cell = floor(p);
        vec2 f = fract(p);

        vec3 h3 = fract(vec3(cell.xyx) * vec3(0.1031, 0.1030, 0.0973));
        h3 += dot(h3, h3.yzx + 33.33);
        vec3 rnd = fract((h3.xxy + h3.yzz) * h3.zyx);

        vec2 center = 0.2 + 0.6 * rnd.xy;
        float t = fract(time * (1.25 + 0.55 * rnd.z) + rnd.z * 7.13);
        vec2 dVec = f - center;
        float dist = length(dVec);
        float ringR = t * 0.48;
        float ring = sin((dist - ringR) * 44.0) * exp(-abs(dist - ringR) * 18.0) * (1.0 - t) * smoothstep(0.02, 0.08, dist);
        vec2 dir = dVec / max(dist, 1e-4);
        totalGrad += dir * (ring * 0.24);
    }
    return totalGrad * intensity;
}

void applyRainWetnessPBR(
    vec3 worldPos,
    inout vec3 N,
    inout vec3 albedo,
    inout float roughness,
    inout float coat,
    float metallic,
    int matType
) {
    float wetness = scene.weatherParams.y;
    if (wetness < 0.005 || matType == 10 || isInsideRoofOrBridge(worldPos)) return; // Skip neon & sheltered interiors!

    float rainInt = scene.weatherParams.x;
    float time = scene.cameraPosTime.w;
    vec2 wetUV = clamp((worldPos.xz - scene.terrainParams.xy) * scene.terrainParams.w, vec2(0.0005), vec2(0.9995));
    vec4 wetSample = texture(uWetnessMapTex, wetUV);
    // R = puddle basin depth, G = porosity, B = rain runoff, A = drying variation
    float puddleBasin = wetSample.r;
    float porosity    = wetSample.g;
    float dryMask     = wetSample.a;

    // Effective local dampness (depressions & porous zones stay wet longest)
    float localWet = clamp(wetness * mix(0.65, 1.32, dryMask), 0.0, 1.0);
    float upMask = smoothstep(0.32, 0.82, N.y);

    // 1. Material-aware porosity darkening (internal total reflection in water film — Lagarde 2012)
    float matPorosity = (matType == 0 || matType == 1 || matType == 3 || matType == 11) ? 1.0 :
                        ((matType == 5 || matType == 6 || matType == 7 || matType == 12) ? 0.78 : 0.12);
    float effPorosity = porosity * matPorosity * (1.0 - metallic * 0.85);
    float wetFilm = localWet * mix(0.45, 1.0, upMask);

    // Rich darkened wet asphalt, concrete, brick, soil & fur (pow darkening preserves chromatic saturation!)
    vec3 darkened = pow(max(albedo, vec3(0.001)), vec3(1.0 + 0.78 * effPorosity * wetFilm));
    albedo = mix(albedo, darkened * mix(1.0, 0.78, effPorosity * wetFilm), wetFilm);

    if (matType == 12) {
        // Wet animal fur darkens & clumps moderately without turning into mirror clearcoat or overwriting furLength in coat!
        roughness = mix(roughness, max(0.44, roughness * 0.68), wetFilm * 0.65);
        return;
    }

    // Base damp roughness drop & wet sheen
    roughness = mix(roughness, min(roughness, mix(0.24, 0.09, effPorosity)), wetFilm * 0.82);
    coat = max(coat, wetFilm * mix(0.35, 0.65, upMask));

    // 2. Standing Rain Puddles on upward-facing surfaces (streets, sidewalks, bridges, flat plazas)
    if (upMask > 0.05 && matType != 6 && matType != 7 && matType != 8 && matType != 9) {
        float puddleThresh = 1.0 - wetness * 0.88;
        float puddle = 0.0;
        if (puddleBasin > puddleThresh - 0.24) {
            // High-frequency world-space FBM (0.5-3.5 cycles/m) sculpts crisp, organic street puddle shorelines!
            float hiFbm = _commonPuddleFbm(worldPos.xz);
            float modBasin = puddleBasin + (hiFbm - 0.5) * 0.28;
            puddle = smoothstep(puddleThresh - 0.055, puddleThresh + 0.045, modBasin) * upMask * smoothstep(0.18, 0.55, wetness);
        }
        if (puddle > 0.01) {
            albedo *= mix(1.0, 0.72, puddle * 0.65);
            roughness = mix(roughness, 0.028, puddle);
            coat = max(coat, puddle * 0.96);

            // Flatten puddle surface toward horizontal + animated concentric raindrop ripples!
            vec3 flatN = vec3(0.0, 1.0, 0.0);
            float camDist = length(scene.cameraPosTime.xyz - worldPos);
            float rippleFade = (1.0 - smoothstep(18.0, 62.0, camDist)) * rainInt * puddle;
            if (rippleFade > 0.01) {
                vec2 ripG = evalRainRippleNormal(worldPos.xz, time, rippleFade);
                flatN = normalize(vec3(-ripG.x, 1.0, -ripG.y));
            }
            N = normalize(mix(N, flatN, puddle * 0.92));
        }
    }

    // 3. Vertical Rain Runoff Streaks on Building Facades & Windows
    if (upMask < 0.5 && rainInt > 0.05 && (matType == 2 || matType == 3 || matType == 4)) {
        float streakCoord = (abs(N.x) > abs(N.z)) ? worldPos.z : worldPos.x;
        vec2 streakUV = vec2(streakCoord * 0.18, worldPos.y * 0.055 + time * 0.42);
        float streak = texture(uWetnessMapTex, fract(streakUV)).b;
        float streakMask = smoothstep(0.55, 0.88, streak) * rainInt * (1.0 - upMask);
        roughness = mix(roughness, 0.07, streakMask * 0.75);
        coat = max(coat, streakMask * 0.78);
    }
}

// ============================================================================
// 3D-Matched Real-Time Volumetric Cloud Shadow Projection (2-Tap 3D Shape LUT!)
// ============================================================================
float sampleCloudShadow(vec3 worldPos, vec3 sunDir) {
    if (scene.featureFlags1.z < 0.5 || sunDir.y < 0.04) return 1.0;

    float time = scene.cameraPosTime.w;
    vec2 windVel = scene.weatherWind.xy;
    float invSin = 1.0 / max(sunDir.y, 0.18);

    // Mid-cloud weather coverage pre-check (matches volumetric_clouds.frag synoptic map)
    float tMid = (1350.0 - worldPos.y) * invSin;
    vec2 midXZ = worldPos.xz + sunDir.xz * tMid;
    vec2 wUV = (midXZ + windVel * (time * 0.85)) * 0.000092 + vec2(0.17, 0.31);
    vec4 w = textureLod(uCloudWeatherTex, wUV, 1.0);
    float cov = clamp(scene.featureFlags2.z, 0.0, 1.0);
    float localCov = clamp(mix(w.r, 1.0, cov * 0.62) - (1.0 - cov) * 0.55, 0.0, 1.0);
    if (localCov < 0.04) return 1.0;

    // 2 taps along sun ray through the 3D Perlin-Worley cloud deck (alt 1100m & 1750m)
    float densAccum = 0.0;
    const float tapAlt[2] = float[2](1100.0, 1750.0);
    const float tapH[2]   = float[2](0.167,  0.476);
    for (int i = 0; i < 2; ++i) {
        float t = (tapAlt[i] - worldPos.y) * invSin;
        vec3 p = worldPos + sunDir * t;
        vec3 shearPos = p + vec3(windVel.x, 0.0, windVel.y) * (tapH[i] * 22.0 + time * 0.55);
        vec3 shapeUVW = shearPos * vec3(0.00028, 0.00038, 0.00028);
        vec4 shape = textureLod(uCloudShapeTex, shapeUVW, 1.0);
        float lowFbm = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
        float lo = -(1.0 - lowFbm);
        float baseC = clamp((shape.r - lo) / max(1.0 - lo, 1e-4), 0.0, 1.0);
        float covC = clamp((baseC - (1.0 - localCov)) / max(localCov, 1e-4), 0.0, 1.0) * localCov;
        densAccum += covC;
    }

    float cloudDensity = densAccum * 0.5 * (0.65 + 0.55 * w.b);
    float shadowMask = smoothstep(0.06, 0.58, cloudDensity);
    return mix(1.0, mix(0.42, 0.22, scene.weatherParams.x), shadowMask * smoothstep(0.04, 0.22, sunDir.y));
}

// ============================================================================
// Shared Exponential Height Fog, 3D Drifting Marine Mist & Aerial Perspective
// Used identically by BOTH volumetric_sky_fog.frag AND water.frag (Graphics #3)!
//   V = normalize(camPos - worldPos) (point-to-camera unit vector)
// ============================================================================
vec3 evalAtmosphericFogAndMist(vec3 color, vec3 worldPos, float viewDist, vec3 V) {
    if (scene.featureFlags1.w < 0.5) return color;

    vec3 camPos = scene.cameraPosTime.xyz;
    float time = scene.cameraPosTime.w;
    vec3 rayDir = -V;

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunInt = scene.sunDirIntensity.w;
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    vec3 zenithCol = scene.skyZenithColor.rgb;
    vec3 horizonCol = scene.skyHorizonColor.rgb;
    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);

    float rainInt        = clamp(scene.weatherParams.x, 0.0, 1.0);
    float fogWeather     = clamp(scene.weatherParams.z, 0.0, 1.0);
    float lightningFlash = clamp(scene.weatherParams.w, 0.0, 1.0);

    float fogDensity = max(scene.skyHorizonColor.w, 0.00015);
    float maxFogDist = min(viewDist, 1750.0);

    // Exponential height fog integrated along view ray (with low-altitude coastal sea-fog boost!)
    float hStart = max(camPos.y, 0.0);
    float hEnd   = max(worldPos.y, 0.0);
    float heightFalloff = mix(0.018, 0.0078, max(fogWeather, rainInt * 0.75));
    float avgHeightFactor = 0.5 * (exp(-hStart * heightFalloff) + exp(-hEnd * heightFalloff));
    float seaSurfaceMist = 1.0 + (0.48 * fogWeather + 0.22 * rainInt) * exp(-hEnd * 0.09);

    // 3D Drifting Marine Fog Banks during Foggy or Rainy weather
    float bankMod = 1.0;
    if (fogWeather > 0.05 || rainInt > 0.1) {
        vec3 midP = camPos + rayDir * min(maxFogDist * 0.48, 140.0);
        vec3 drift = vec3(scene.weatherWind.x, 0.0, scene.weatherWind.y) * (time * 0.55);
        float nBankA = _commonNoise3D((midP + drift) * vec3(0.014, 0.032, 0.014));
        float nBankB = _commonNoise3D((midP - drift * 0.6) * vec3(0.035, 0.06, 0.035));
        float wisp = nBankA * 0.65 + nBankB * 0.35;
        float bankAmp = max(fogWeather * 0.55, rainInt * 0.35);
        bankMod = mix(1.0 - bankAmp * 0.45, 1.0 + bankAmp * 0.75, wisp);
    }

    float fogFactor = 1.0 - exp(-maxFogDist * fogDensity * avgHeightFactor * seaSurfaceMist * 1.24 * bankMod);
    // Smooth far-horizon aerial perspective dissolve so distant ocean & terrain merge seamlessly into the sky!
    float horizonDissolve = smoothstep(950.0, 1720.0, viewDist) * mix(0.75, 1.0, max(fogWeather, rainInt * 0.6));
    fogFactor = clamp(max(fogFactor, horizonDissolve), 0.0, mix(0.985, 0.999, max(fogWeather, rainInt * 0.5)));

    float sunCos = max(dot(rayDir, sunDir), 0.0);
    float sunCos3 = sunCos * sunCos * sunCos;
    float sunGlow = sunCos3 * sunCos3; // sunCos^6 without transcendental pow()
    vec3 fogColor = mix(horizonCol, zenithCol * 0.78, clamp(rayDir.y * 1.8, 0.0, 1.0));
    fogColor += sunCol * (sunInt * sunUp * sunGlow * mix(0.35, 0.12, max(fogWeather, rainInt)));
    fogColor += vec3(0.32, 0.40, 0.58) * (lightningFlash * 0.45);

    return mix(color, fogColor, fogFactor);
}

// ============================================================================
// Screen-Space Projected Grid Ocean Vertex Projection + Multi-Cascade FFT
// + Interactive Dynamic Height-Field Displacement (Shared by Water & Wireframe!)
// ============================================================================
vec3 evalProjectedOceanBasePos(vec2 gridUV) {
    vec4 pNear = scene.waterRangeMat * vec4(gridUV, 0.0, 1.0);
    vec4 pFar  = scene.waterRangeMat * vec4(gridUV, 1.0, 1.0);
    float wn = (abs(pNear.w) > 1e-5) ? pNear.w : 1e-5;
    float wf = (abs(pFar.w)  > 1e-5) ? pFar.w  : 1e-5;
    vec3 w0 = pNear.xyz / wn;
    vec3 w1 = pFar.xyz  / wf;

    vec3 dir = w1 - w0;
    vec3 p;
    if (dir.y < -1e-4 && w0.y > 0.0) {
        float t = -w0.y / dir.y;
        if (t <= 1.0) {
            p = w0 + dir * t;
        } else {
            vec2 horizDir = normalize(dir.xz + vec2(1e-6, 0.0));
            p = vec3(w0.x + horizDir.x * 1750.0, 0.0, w0.z + horizDir.y * 1750.0);
        }
    } else {
        vec2 horizDir = normalize(dir.xz + vec2(1e-6, 0.0));
        p = vec3(w0.x + horizDir.x * 1750.0, 0.0, w0.z + horizDir.y * 1750.0);
    }

    // Keep far horizon smoothly bounded within 1750m of camera
    vec2 relXZ = p.xz - scene.cameraPosTime.xz;
    float d = length(relXZ);
    if (d > 1750.0) {
        p.xz = scene.cameraPosTime.xz + relXZ * (1750.0 / d);
    }
    p.y = 0.0;
    return p;
}

void evalOceanFftAndDynamicDisplacement(
    vec2 baseXZ,
    float camDist,
    out vec3 outDisp,
    out vec3 outWaveNormal,
    out float outCrestFoam,
    out float outDynFoam
) {
    float L0 = max(scene.oceanCascadeParams.x, 10.0);
    float L1 = max(scene.oceanCascadeParams.y, 4.0);
    float L2 = max(scene.oceanCascadeParams.z, 2.0);

    // Smooth Nyquist distance attenuation per cascade prevents distant horizon aliasing
    float w0 = 1.0 - smoothstep(600.0, 1650.0, camDist);
    float w1 = 1.0 - smoothstep(180.0, 680.0,  camDist);
    float w2 = 1.0 - smoothstep(45.0,  210.0,  camDist);

    vec3 d0 = textureLod(uOceanDispArray, vec3(baseXZ / L0, 0.0), 0.0).xyz * w0;
    vec3 d1 = textureLod(uOceanDispArray, vec3(baseXZ / L1, 1.0), 0.0).xyz * w1;
    vec3 d2 = textureLod(uOceanDispArray, vec3(baseXZ / L2, 2.0), 0.0).xyz * w2;

    vec4 nf0 = textureLod(uOceanNormFoamArray, vec3(baseXZ / L0, 0.0), 0.0);
    vec4 nf1 = textureLod(uOceanNormFoamArray, vec3(baseXZ / L1, 1.0), 0.0);
    vec4 nf2 = textureLod(uOceanNormFoamArray, vec3(baseXZ / L2, 2.0), 0.0);

    // Gentle shallow-water damping near beaches/seawalls (keeps shoreline crisp & prevents terrain clipping)
    vec2 hmUV = clamp((baseXZ - scene.terrainParams.xy) * scene.terrainParams.w, vec2(0.001), vec2(0.999));
    float seabedH = textureLod(uHeightmap, hmUV, 1.0).r;
    float shoreCalm = smoothstep(0.45, -1.85, seabedH);

    // Sample live 256x256 Interactive Dynamic Object Height Field (boats, swimmers, cars, ragdolls, explosions!)
    vec2 ripUV = (baseXZ - scene.oceanRippleParams.xy) * scene.oceanRippleParams.w;
    float dynH = 0.0;
    vec2 dynSlope = vec2(0.0);
    outDynFoam = 0.0;
    if (all(greaterThan(ripUV, vec2(0.01))) && all(lessThan(ripUV, vec2(0.99)))) {
        float edge = min(min(ripUV.x, 1.0 - ripUV.x), min(ripUV.y, 1.0 - ripUV.y));
        float mask = smoothstep(0.01, 0.09, edge);
        vec4 rC = textureLod(uOceanRippleTex, ripUV, 0.0);
        float tex = 1.0 / 256.0;
        float hL = textureLod(uOceanRippleTex, ripUV + vec2(-tex, 0.0), 0.0).r;
        float hR = textureLod(uOceanRippleTex, ripUV + vec2( tex, 0.0), 0.0).r;
        float hD = textureLod(uOceanRippleTex, ripUV + vec2(0.0, -tex), 0.0).r;
        float hU = textureLod(uOceanRippleTex, ripUV + vec2(0.0,  tex), 0.0).r;
        float twoStep = 2.0 * (scene.oceanRippleParams.z / 256.0);
        dynH = rC.r * mask;
        dynSlope = vec2((hR - hL) / twoStep, (hU - hD) / twoStep) * mask;
        outDynFoam = rC.b * mask;
    }

    vec3 fftDisp = (d0 + d1 + d2) * mix(0.28, 1.0, shoreCalm);
    outDisp = fftDisp + vec3(0.0, dynH, 0.0);

    vec2 totalSlope = (nf0.xy * w0 + nf1.xy * w1 + nf2.xy * w2) * mix(0.35, 1.0, shoreCalm) + dynSlope * 0.72;
    outWaveNormal = normalize(vec3(-totalSlope.x, 1.0, -totalSlope.y));
    outCrestFoam = clamp((nf0.b * 0.45 + nf1.b * 0.35) * shoreCalm, 0.0, 1.0);
}

// Fast vertex-only ocean displacement (strips 7 unused normal/ripple-gradient fetches per vertex! GPU #M3)
void evalOceanVertexDispOnly(
    vec2 baseXZ,
    float camDist,
    out vec3 outDisp,
    out float outCrestFoam,
    out float outDynFoam
) {
    float L0 = max(scene.oceanCascadeParams.x, 10.0);
    float L1 = max(scene.oceanCascadeParams.y, 4.0);
    float L2 = max(scene.oceanCascadeParams.z, 2.0);

    float w0 = 1.0 - smoothstep(600.0, 1650.0, camDist);
    float w1 = 1.0 - smoothstep(180.0, 680.0,  camDist);
    float w2 = 1.0 - smoothstep(45.0,  210.0,  camDist);

    vec3 d0 = textureLod(uOceanDispArray, vec3(baseXZ / L0, 0.0), 0.0).xyz * w0;
    vec3 d1 = textureLod(uOceanDispArray, vec3(baseXZ / L1, 1.0), 0.0).xyz * w1;
    vec3 d2 = textureLod(uOceanDispArray, vec3(baseXZ / L2, 2.0), 0.0).xyz * w2;

    // Gentle shallow-water damping near beaches/seawalls
    vec2 hmUV = clamp((baseXZ - scene.terrainParams.xy) * scene.terrainParams.w, vec2(0.001), vec2(0.999));
    float seabedH = textureLod(uHeightmap, hmUV, 1.0).r;
    float shoreCalm = smoothstep(0.45, -1.85, seabedH);

    // Single center tap of 256x256 Interactive Dynamic Height Field
    vec2 ripUV = (baseXZ - scene.oceanRippleParams.xy) * scene.oceanRippleParams.w;
    float dynH = 0.0;
    outDynFoam = 0.0;
    if (all(greaterThan(ripUV, vec2(0.01))) && all(lessThan(ripUV, vec2(0.99)))) {
        float edge = min(min(ripUV.x, 1.0 - ripUV.x), min(ripUV.y, 1.0 - ripUV.y));
        float mask = smoothstep(0.01, 0.09, edge);
        vec4 rC = textureLod(uOceanRippleTex, ripUV, 0.0);
        dynH = rC.r * mask;
        outDynFoam = rC.b * mask;
    }

    vec3 fftDisp = (d0 + d1 + d2) * mix(0.28, 1.0, shoreCalm);
    outDisp = fftDisp + vec3(0.0, dynH, 0.0);
    // Exact folding Jacobian crest foam is evaluated per-pixel in water.frag
    outCrestFoam = 0.0;
}
