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
    vec4 pbrParams;  // x=roughness, y=metallic, z=emissive, w=materialType
    vec4 animParams; // x=walkPhase, y=strideAmp, z=aimPitch/seed, w=skinFlag (>0.5 skinned)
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

layout(push_constant) uniform PushDraw {
    uint instanceOffset;
    uint cascadeIndex;
    float param0;
    float param1;
} pc;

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

void evalSingleBone(int boneId, vec3 p, vec3 n, float phase, float stride, float aimPitch, out vec3 outP, out vec3 outN) {
    float s = sin(phase);
    float c = cos(phase);
    float bobY = abs(c) * 0.045 * stride;
    float hipSwayX = s * 0.025 * stride;
    float spineTwist = s * 0.14 * stride;
    float breath = sin(phase * 0.35 + 1.0) * 0.008;

    outP = p;
    outN = n;

    vec3 hipL = vec3(-0.105, 0.90, 0.0);
    vec3 hipR = vec3( 0.105, 0.90, 0.0);
    vec3 kneeL = vec3(-0.105, 0.48, 0.0);
    vec3 kneeR = vec3( 0.105, 0.48, 0.0);
    vec3 shL = vec3(-0.22, 1.40, 0.0);
    vec3 shR = vec3( 0.22, 1.40, 0.0);
    vec3 elbL = vec3(-0.24, 1.11, 0.0);
    vec3 elbR = vec3( 0.24, 1.11, 0.0);
    vec3 pelvis = vec3(0.0, 0.92, 0.0);
    vec3 neck = vec3(0.0, 1.50, 0.0);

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
    } else if (boneId == 3) { // Left Upper Arm
        float swing = -s * 0.58 * stride;
        outP = rotXAround(outP, shL, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(outN, swing), spineTwist);
    } else if (boneId == 4) { // Left Forearm
        float swing = -s * 0.58 * stride;
        float bend = -(0.18 + max(0.0, -s) * 0.42) * stride;
        outP = rotXAround(outP, elbL, bend);
        outP = rotXAround(outP, shL, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(outN, swing + bend), spineTwist);
    } else if (boneId == 5) { // Right Upper Arm
        float swing = s * 0.58 * stride;
        outP = rotXAround(outP, shR, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(outN, swing), spineTwist);
    } else if (boneId == 6) { // Right Forearm
        float swing = s * 0.58 * stride;
        float bend = -(0.18 + max(0.0, s) * 0.42) * stride;
        outP = rotXAround(outP, elbR, bend);
        outP = rotXAround(outP, shR, swing);
        outP = rotYAround(outP, pelvis, spineTwist);
        outP += vec3(hipSwayX * 0.8, bobY, 0.0);
        outN = rotYDir(rotXDir(outN, swing + bend), spineTwist);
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

vec3 rotZDir(vec3 v, float angle) {
    float c = cos(angle), s = sin(angle);
    return vec3(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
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

    vec3 hipL   = vec3(-0.105, 0.90, 0.0);
    vec3 hipR   = vec3( 0.105, 0.90, 0.0);
    vec3 kneeL  = vec3(-0.105, 0.48, 0.0);
    vec3 kneeR  = vec3( 0.105, 0.48, 0.0);
    vec3 shL    = vec3(-0.22, 1.40, 0.0);
    vec3 shR    = vec3( 0.22, 1.40, 0.0);
    vec3 elbL   = vec3(-0.24, 1.11, 0.0);
    vec3 elbR   = vec3( 0.24, 1.11, 0.0);
    vec3 pelvis = vec3(0.0, 0.92, 0.0);
    vec3 neck   = vec3(0.0, 1.50, 0.0);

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
    } else if (boneId == 3) { // Left Upper Arm (splayed outward + overhead flail)
        float sZ = -(0.55 + 0.58 * abs(r1) + flA * 0.48) * blend;
        float sX = (r2 * 0.65 + flB * 0.65) * blend;
        outP = rotZAround(outP, shL, sZ);
        outP = rotXAround(outP, shL, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(outN, sZ), sX), spineBend), spineYaw);
    } else if (boneId == 4) { // Left Forearm
        float sZ = -(0.55 + 0.58 * abs(r1) + flA * 0.48) * blend;
        float sX = (r2 * 0.65 + flB * 0.65) * blend;
        float eBend = -(0.35 + 0.65 * abs(r3) + abs(flB) * 0.45) * blend;
        outP = rotXAround(outP, elbL, eBend);
        outP = rotZAround(outP, shL, sZ);
        outP = rotXAround(outP, shL, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(rotXDir(outN, eBend), sZ), sX), spineBend), spineYaw);
    } else if (boneId == 5) { // Right Upper Arm
        float sZ = (0.50 + 0.62 * abs(r2) - flB * 0.48) * blend;
        float sX = (r4 * 0.72 - flA * 0.65) * blend;
        outP = rotZAround(outP, shR, sZ);
        outP = rotXAround(outP, shR, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(outN, sZ), sX), spineBend), spineYaw);
    } else if (boneId == 6) { // Right Forearm
        float sZ = (0.50 + 0.62 * abs(r2) - flB * 0.48) * blend;
        float sX = (r4 * 0.72 - flA * 0.65) * blend;
        float eBend = -(0.30 + 0.72 * abs(r4) + abs(flA) * 0.45) * blend;
        outP = rotXAround(outP, elbR, eBend);
        outP = rotZAround(outP, shR, sZ);
        outP = rotXAround(outP, shR, sX);
        outP = rotXAround(outP, pelvis, spineBend);
        outP = rotYAround(outP, pelvis, spineYaw);
        outN = rotYDir(rotXDir(rotXDir(rotZDir(rotXDir(outN, eBend), sZ), sX), spineBend), spineYaw);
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

void applyHumanSkinning(inout vec3 pos, inout vec3 nrm, vec4 boneData, vec4 animParams) {
    if (animParams.w < 0.5) return;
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
    float mieHalo = pow(sunCos, 12.0) * 0.45 + pow(sunCos, 128.0) * 1.8;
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
