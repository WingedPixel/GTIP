// GTIP Shared GLSL 460 Definitions & Descriptor Contracts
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
    vec4 pbrParams; // x=roughness, y=metallic, z=emissive, w=materialType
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

// ============================================================================
// SET 0: Global Scene UBOs, SSBOs, and Procedural PBR Texture Atlases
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
    vec4 featureFlags0;       // x=GI, y=CSM, z=SSSS, w=SSAO
    vec4 featureFlags1;       // x=SSR, y=TAA, z=VolClouds, w=VolFog
    vec4 featureFlags2;       // x=LensFlare, y=AutoExposure, z=cloudCoverage, w=exposureBias
    vec4 boatWakePosDir;      // xy = boat XZ, zw = velocity XZ
    uint lightCount;
    uint frameIndex;
    uint pad0;
    uint pad1;
} scene;

layout(set = 0, binding = 1, std140) uniform CascadeUBO {
    mat4 lightViewProj[MAX_CSM_CASCADES];
    vec4 splitDepths;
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
    float expPad0;
    float expPad1;
    uint histogram[64];
} exposureData;

layout(set = 0, binding = 6) uniform sampler2D uAlbedoAtlas;
layout(set = 0, binding = 7) uniform sampler2D uNormalAtlas;
layout(set = 0, binding = 8) uniform sampler2D uOrmAtlas;
layout(set = 0, binding = 9) uniform sampler2D uBlueNoise;

layout(push_constant) uniform PushDraw {
    uint instanceOffset;
    uint cascadeIndex;
    float param0;
    float param1;
} pc;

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

// Analytical atmospheric sky color (shared by sky probe, water reflections, fog, volumetric pass)
vec3 evalAtmosphericSky(vec3 dir, vec3 sunDir, vec3 sunColor, vec3 zenithCol, vec3 horizonCol) {
    vec3 d = normalize(dir);
    float up = clamp(d.y, -0.2, 1.0);
    float horizonFactor = pow(1.0 - max(up, 0.0), 3.2);
    vec3 sky = mix(zenithCol, horizonCol, horizonFactor);

    // Subtle below-horizon ground/ocean bounce
    if (d.y < 0.0) {
        sky = mix(horizonCol * 0.45, zenithCol * 0.15, clamp(-d.y * 3.0, 0.0, 1.0));
    }

    // Mie forward scattering aureole around sun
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
