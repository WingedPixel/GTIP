#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// GTIP LOD-Friendly Multi-Shell Volumetric Animal Fur Fragment Shader
// Carves tapered 3D object-space clumped hair strands across extruded shells with root-to-tip AO,
// exact eye/nose/claw/hoof/antler/collar masking, and MaterialType::Fur (12) PBR lighting!
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec4 vWorldTangent;
layout(location = 3) in vec2 vUV;
layout(location = 4) in vec4 vVertColor;
layout(location = 5) in vec4 vCurrClipUnjittered;
layout(location = 6) in vec4 vPrevClipUnjittered;
layout(location = 7) flat in vec4 vAlbedoTint;
layout(location = 8) flat in vec4 vPbrParams;
layout(location = 9) in vec3 vLocalPos;
layout(location = 10) flat in float vShellFrac;
layout(location = 11) flat in float vStrandDensity;

layout(location = 0) out vec4 outAlbedo;      // RGB=albedo, A=AO
layout(location = 1) out vec4 outNormalRough; // RGB=world normal, A=roughness
layout(location = 2) out vec4 outMaterial;    // R=metal, G=emissive/12, B=matType/16, A=furAmount
layout(location = 3) out vec2 outVelocity;    // RG=screen-space motion vector

// Bit-exact integer PCG 3D hash -> 3 independent uniform floats in [0..1)
vec3 hash33(ivec3 p) {
    uvec3 v = uvec3(p) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= (v >> 16u);
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return vec3(v & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

// Smooth 3D value noise for organic fur clump/tuft lock grouping (zero seams!)
float noise3D(vec3 p) {
    ivec3 i = ivec3(floor(p));
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash33(i + ivec3(0, 0, 0)).x;
    float n100 = hash33(i + ivec3(1, 0, 0)).x;
    float n010 = hash33(i + ivec3(0, 1, 0)).x;
    float n110 = hash33(i + ivec3(1, 1, 0)).x;
    float n001 = hash33(i + ivec3(0, 0, 1)).x;
    float n101 = hash33(i + ivec3(1, 0, 1)).x;
    float n011 = hash33(i + ivec3(0, 1, 1)).x;
    float n111 = hash33(i + ivec3(1, 1, 1)).x;
    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    return mix(mix(nx00, nx10, f.y), mix(nx01, nx11, f.y), f.z);
}

void main() {
    float assetLayer = float(int(vPbrParams.w + 0.5) - 16);
    vec4 rawAsset = texture(uAssetAlbedoArray, vec3(vUV, assetLayer));
    vec4 rawNorm  = texture(uAssetNormalArray, vec3(vUV, assetLayer));

    // Strict selective fur mask: ONLY matte dielectric fur texels grow shells!
    // Glossy eyes, wet noses, claws, hooves, antlers, tusks, bat wings, collars & metal tags discard cleanly.
    float furMask = smoothstep(0.54, 0.70, rawAsset.a) * (1.0 - smoothstep(0.08, 0.22, rawNorm.b));
    if (furMask < 0.35) {
        discard;
    }

    float camDist = length(scene.cameraPosTime.xyz - vWorldPos);
    // Smooth pop-free LOD fadeout between 36m and 48m into the opaque velvety undercoat!
    float lodFade = 1.0 - smoothstep(36.0, 48.0, camDist);
    if (lodFade <= 0.01) {
        discard;
    }

    // Object-space 3D clumped tapered fur strand evaluation (locked to rest-pose vLocalPos -> zero swimming, zero UV seams!)
    vec3 strandCoord = vLocalPos * vStrandDensity;
    // Slight grooming warp from low-frequency clump field pulls nearby strands into soft natural locks
    float clumpA = noise3D(vLocalPos * (vStrandDensity * 0.20) + vec3(4.1, 1.7, 8.3));
    float clumpB = noise3D(vLocalPos * (vStrandDensity * 0.42) + vec3(11.3, 6.2, 2.9));
    float clumpLen = clamp(clumpA * 0.65 + clumpB * 0.35, 0.0, 1.0);

    // 2x2x2 nearest-strand 3D cellular Voronoi search around rounded cell corner (smooth organic hair tips!)
    ivec3 baseCell = ivec3(floor(strandCoord - 0.5));
    float bestDistSq = 10.0;
    vec3  bestHash   = vec3(0.5);
    vec3  bestDelta  = vec3(0.0);

    for (int oz = 0; oz <= 1; ++oz) {
        for (int oy = 0; oy <= 1; ++oy) {
            for (int ox = 0; ox <= 1; ++ox) {
                ivec3 c = baseCell + ivec3(ox, oy, oz);
                vec3 h = hash33(c);
                vec3 center = vec3(c) + mix(vec3(0.16), vec3(0.84), h);
                vec3 diff = strandCoord - center;
                float dSq = dot(diff, diff);
                if (dSq < bestDistSq) {
                    bestDistSq = dSq;
                    bestHash   = h;
                    bestDelta  = diff;
                }
            }
        }
    }

    // Per-strand physical max height modulated by organic lock/tuft grouping & distance LOD
    float strandMaxH = clamp(mix(0.26, 1.04, bestHash.x * 0.58 + clumpLen * 0.42) * furMask * lodFade, 0.0, 1.02);
    if (vShellFrac > strandMaxH) {
        discard;
    }

    // Conical strand taper: plush dense coverage near roots, crisp silky pointed hair tips at outer shells!
    float hNorm = clamp(vShellFrac / max(strandMaxH, 0.01), 0.0, 1.0);
    // Slight thicker taper at mid/far LOD so 4-shell & 8-shell animals keep full fluffy silhouette volume
    float lodThicken = mix(0.68, 0.82, smoothstep(16.0, 40.0, camDist));
    float strandRadius = lodThicken * pow(max(1.0 - hNorm, 0.0), 0.65);
    if (bestDistSq > strandRadius * strandRadius) {
        discard;
    }

    // Reconstruct exact Blender PBR coat color + optional fleet/coat tint (e.g. varied Dogs & Cats)
    vec3 assetLin = pow(max(rawAsset.rgb, vec3(0.0)), vec3(2.2));
    bool applyCoatTint = (vAlbedoTint.a > 2.5);
    vec3 coatTint = applyCoatTint ? vAlbedoTint.rgb : vec3(1.0);
    vec3 baseAlbedo = assetLin * vVertColor.rgb * coatTint;

    // Physically based root-to-tip fur self-shadowing, per-tuft variation & translucent sun-kissed tips!
    float rootToTip = pow(vShellFrac, 0.68);
    float tuftShade = mix(0.86, 1.14, bestHash.y * 0.55 + clumpLen * 0.45);
    vec3 rootCol = baseAlbedo * vec3(0.58, 0.53, 0.48);
    vec3 tipCol  = baseAlbedo * vec3(1.18, 1.14, 1.08);
    vec3 albedo  = mix(rootCol, tipCol, rootToTip) * tuftShade;

    // Deep self-occlusion between hair roots opening cleanly to bright tips
    float shellAO = mix(0.30, 1.0, pow(vShellFrac, 0.58));
    float ao = clamp(vVertColor.a * rawNorm.a * shellAO, 0.10, 1.0);

    // Subtle strand-fiber normal tilt + gentle downward comb tilt for soft volumetric lighting
    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    vec2 mapNxy = rawNorm.rg * 2.0 - 1.0;
    float mapNz = sqrt(max(1.0 - dot(mapNxy, mapNxy), 0.04));
    vec3 baseN = normalize(T * mapNxy.x + B * mapNxy.y + Ngeom * mapNz);

    // Gently curl outer shell normals toward strand curvature + gravity comb for plush specular rolloff
    vec3 strandTilt = (T * bestDelta.x + B * bestDelta.y) * (0.45 * vShellFrac)
                    + vec3(0.0, -0.22 * vShellFrac, 0.0);
    vec3 N = normalize(baseN + strandTilt);
    if (!gl_FrontFacing) {
        N = -N;
    }

    // Plush matte-velvet fur roughness (never glossy/plastic!) + gentle moisture darkening in rain
    float roughness = clamp(mix(0.95, 0.80, rootToTip), 0.76, 0.96);
    float metallic  = 0.0;
    float furAmount = clamp(mix(0.48, 1.0, vShellFrac) * clamp(vPbrParams.x, 0.35, 1.0), 0.40, 1.0);
    float emissive  = max(vPbrParams.z, 0.0);

    // Apply world-space rain wetness (wet fur darkens & clumping gets sleeker during rainstorms!)
    float wetCoat = furAmount;
    applyRainWetnessPBR(vWorldPos, N, albedo, roughness, wetCoat, metallic, 12);

    // Unjittered screen-space motion vectors for clean TAA across animated running furry animals!
    vec2 currNDC = vCurrClipUnjittered.xy / (abs(vCurrClipUnjittered.w) > 1e-5 ? vCurrClipUnjittered.w : 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / (abs(vPrevClipUnjittered.w) > 1e-5 ? vPrevClipUnjittered.w : 1e-5);
    vec2 currUV = currNDC * 0.5 + 0.5;
    vec2 prevUV = prevNDC * 0.5 + 0.5;

    outAlbedo      = vec4(clamp(albedo, 0.0, 1.0), ao);
    outNormalRough = vec4(N, roughness);
    outMaterial    = vec4(metallic, clamp(emissive / 12.0, 0.0, 1.0), clamp(12.0 / 16.0, 0.0, 1.0), furAmount);
    outVelocity    = currUV - prevUV;
}
