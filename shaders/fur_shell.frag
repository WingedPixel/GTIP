#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// GTIP LOD-Friendly 24/12/6-Shell Volumetric Clumped & Groomed Animal Fur Fragment Shader
// Carves visible, organic, multi-scale clumped fur locks & wispy guard-hair tips in rest-pose 3D
// space with deep root-to-tip self-shadowing, matte-velvet PBR shading & exact eye/nose masking!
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
layout(location = 12) flat in float vPartBoost;

layout(location = 0) out vec4 outAlbedo;      // RGB=albedo, A=AO
layout(location = 1) out vec4 outNormalRough; // RGB=world normal, A=roughness
layout(location = 2) out vec4 outMaterial;    // R=metal, G=emissive/12, B=matType/16, A=furAmount
layout(location = 3) out vec2 outVelocity;    // RG=screen-space motion vector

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

    // Strict selective fur mask: matte dielectric fur grows lush shells; glossy eyes/wet noses/claws/collars discard!
    float furMask = smoothstep(0.50, 0.68, rawAsset.a) * (1.0 - smoothstep(0.08, 0.22, rawNorm.b));
    if (furMask < 0.35) {
        discard;
    }

    float camDist = length(scene.cameraPosTime.xyz - vWorldPos);
    float lodFade = 1.0 - smoothstep(42.0, 54.0, camDist);
    if (lodFade <= 0.01) {
        discard;
    }

    // 2-Scale Clumped Shaggy Fur Locks in rest-pose 3D space (100% locked to skin, zero swimming, zero UV seams!):
    //   - Macro lock scale (vStrandDensity): 2.5..4.5cm visible shaggy hair tufts that stay crisp at 5-35m!
    //   - Slight anisotropic stretch along Y/Z + shell-height curl gives natural flowing tousled locks!
    vec3 curlWarp = vec3(
        noise3D(vLocalPos * (vStrandDensity * 0.35) + vec3(2.3, 5.1, 1.7)) - 0.5,
        noise3D(vLocalPos * (vStrandDensity * 0.35) + vec3(7.4, 1.9, 6.2)) - 0.5,
        noise3D(vLocalPos * (vStrandDensity * 0.35) + vec3(4.1, 8.3, 3.5)) - 0.5
    ) * (0.42 * vShellFrac);

    // Anisotropic hair-lock lattice (elongated slightly along body axis for groomed directional flow!)
    vec3 strandCoord = (vLocalPos * vec3(1.12, 1.0, 0.72) * vStrandDensity) + curlWarp;

    float clumpField = noise3D(vLocalPos * (vStrandDensity * 0.28) + vec3(4.1, 1.7, 8.3));
    float fineFiber  = noise3D(vLocalPos * (vStrandDensity * 2.15) + vec3(13.7, 6.4, 9.2));

    // 2x2x2 nearest-lock 3D cellular Voronoi search (organic circular/teardrop clumped hair tips!)
    ivec3 baseCell = ivec3(floor(strandCoord - 0.5));
    float bestDistSq = 10.0;
    vec3  bestHash   = vec3(0.5);
    vec3  bestDelta  = vec3(0.0);

    for (int oz = 0; oz <= 1; ++oz) {
        for (int oy = 0; oy <= 1; ++oy) {
            for (int ox = 0; ox <= 1; ++ox) {
                ivec3 c = baseCell + ivec3(ox, oy, oz);
                vec3 h = hash33(c);
                vec3 center = vec3(c) + mix(vec3(0.14), vec3(0.86), h);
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

    // Per-tuft height distribution: wide variance creates jagged shaggy multi-layered silhouette tips!
    float tuftMaxH = clamp(mix(0.24, 1.04, bestHash.x * 0.52 + clumpField * 0.34 + fineFiber * 0.14) * furMask * lodFade, 0.0, 1.02);
    if (vShellFrac > tuftMaxH) {
        discard;
    }

    // Conical lock taper with fine wispy guard-hair fringes at outer tips!
    float hNorm = clamp(vShellFrac / max(tuftMaxH, 0.01), 0.0, 1.0);
    float lodThicken = mix(0.68, 0.84, smoothstep(18.0, 44.0, camDist));
    float tuftRadius = lodThicken * pow(max(1.0 - hNorm, 0.0), 0.72) * mix(0.82, 1.15, fineFiber);
    if (bestDistSq > tuftRadius * tuftRadius) {
        discard;
    }

    // Real photographic coat color from Hunyuan3D-Paint + optional tint / Royal Pink King Tiger remap!
    vec3 assetLin = pow(max(rawAsset.rgb, vec3(0.0)), vec3(2.2));
    vec3 baseAlbedo;
    if (vAlbedoTint.a > 3.5) {
        float coatLuma = dot(assetLin, vec3(0.42, 0.44, 0.14));
        float stripeKeep = smoothstep(0.03, 0.24, coatLuma);
        vec3 pinkFur = mix(assetLin * vec3(0.55, 0.16, 0.36), vAlbedoTint.rgb * clamp(coatLuma * 1.95, 0.08, 1.45), stripeKeep);
        baseAlbedo = pinkFur * vVertColor.rgb;
    } else {
        bool applyCoatTint = (vAlbedoTint.a > 2.5);
        vec3 coatTint = applyCoatTint ? vAlbedoTint.rgb : vec3(1.0);
        baseAlbedo = assetLin * vVertColor.rgb * coatTint;
    }

    // Dramatic physically-based root-to-tip self-shadowing & sunlit feathery guard-hair tip lift!
    float rootToTip = pow(vShellFrac, 0.65);
    float lockVar   = mix(0.82, 1.20, bestHash.y * 0.55 + fineFiber * 0.45);
    vec3 rootCol = baseAlbedo * vec3(0.42, 0.38, 0.34);
    vec3 tipCol  = baseAlbedo * vec3(1.26, 1.22, 1.14);
    vec3 albedo  = mix(rootCol, tipCol, rootToTip) * lockVar;

    // Deep lush occlusion between locks near skin opening cleanly to bright tips!
    float shellAO = mix(0.18, 1.0, pow(vShellFrac, 0.56));
    float ao = clamp(vVertColor.a * rawNorm.a * shellAO, 0.08, 1.0);

    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    vec2 mapNxy = rawNorm.rg * 2.0 - 1.0;
    float mapNz = sqrt(max(1.0 - dot(mapNxy, mapNxy), 0.04));
    vec3 baseN = normalize(T * mapNxy.x + B * mapNxy.y + Ngeom * mapNz);

    // Rich tuft-fiber normal curvature gives tactile 3D hair lock lighting!
    vec3 strandTilt = (T * bestDelta.x + B * bestDelta.y) * (0.68 * (0.35 + 0.65 * vShellFrac))
                    + vec3(0.0, -0.26 * vShellFrac, 0.0);
    vec3 N = normalize(baseN + strandTilt);
    if (!gl_FrontFacing) {
        N = -N;
    }

    // Pure plush matte-velvet fur roughness (ZERO plastic shine!)
    float roughness = clamp(mix(0.96, 0.82, rootToTip), 0.78, 0.97);
    float metallic  = 0.0;
    float furAmount = clamp(mix(0.55, 1.0, vShellFrac) * clamp(vPbrParams.x, 0.40, 1.0), 0.45, 1.0);
    float emissive  = max(vPbrParams.z, 0.0);

    float wetCoat = furAmount;
    applyRainWetnessPBR(vWorldPos, N, albedo, roughness, wetCoat, metallic, 12);

    vec2 currNDC = vCurrClipUnjittered.xy / (abs(vCurrClipUnjittered.w) > 1e-5 ? vCurrClipUnjittered.w : 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / (abs(vPrevClipUnjittered.w) > 1e-5 ? vPrevClipUnjittered.w : 1e-5);
    vec2 currUV = currNDC * 0.5 + 0.5;
    vec2 prevUV = prevNDC * 0.5 + 0.5;

    outAlbedo      = vec4(clamp(albedo, 0.0, 1.0), ao);
    outNormalRough = vec4(N, roughness);
    outMaterial    = vec4(metallic, clamp(emissive / 12.0, 0.0, 1.0), clamp(12.0 / 16.0, 0.0, 1.0), furAmount);
    outVelocity    = currUV - prevUV;
}
