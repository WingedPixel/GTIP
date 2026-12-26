#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Fast forward HDR shading for live 512x512 3D city reflection probe capture!
// Evaluates guarded PBR textures, sun + Dynamic GI + nearest dynamic lights, emissive windows/neon, and aerial fog.
layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec2 vUV;
layout(location = 3) in vec4 vVertColor;
layout(location = 4) flat in vec4 vAlbedoTint;
layout(location = 5) flat in vec4 vPbrParams;
layout(location = 6) flat in vec3 vModelOrigin;

layout(location = 0) out vec4 outColor;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float getMaterialLayer(int matType) {
    if (matType == 0) return 0.0;
    if (matType == 1) return 1.0;
    if (matType == 2) return 2.0;
    if (matType == 3) return 3.0;
    if (matType == 4) return 4.0;
    if (matType == 5 || matType == 9) return 5.0;
    if (matType == 6 || matType == 11) return 6.0;
    if (matType == 7 || matType == 8) return 7.0;
    return 5.0;
}

void main() {
    int matType = int(vPbrParams.w + 0.5);

    // Guard uAlbedoArray / uOrmArray fetches by matType (skip for glTF assets, cars, chrome, neon & characters! GPU #M5)
    vec3 albedo = vVertColor.rgb * vAlbedoTint.rgb;
    vec4 texOrm = vec4(1.0, vPbrParams.x, vPbrParams.y, 0.0);
    if (matType >= 16) {
        vec3 assetTex = pow(max(texture(uAssetAlbedoArray, vec3(vUV, float(matType - 16))).rgb, vec3(0.0)), vec3(2.2));
        albedo *= assetTex;
    } else if (matType != 7 && matType != 8 && matType != 9 && matType != 10) {
        float layer = getMaterialLayer(matType);
        albedo *= texture(uAlbedoArray, vec3(vUV, layer)).rgb;
        texOrm  = texture(uOrmArray,    vec3(vUV, layer));
    }

    vec3 N = normalize(vWorldNormal);
    if (!gl_FrontFacing) N = -N;

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);
    vec3 sunRad = scene.sunColorTimeOfDay.rgb * (scene.sunDirIntensity.w * sunUp);

    float tod = scene.sunColorTimeOfDay.w;
    float nightFactor = clamp(max(smoothstep(16.8, 19.6, tod), 1.0 - smoothstep(4.8, 7.4, tod)), 0.0, 1.0);

    // Direct sun + hemisphere/Dynamic GI diffuse lighting
    float NdotL = max(dot(N, sunDir), 0.0);
    vec3 gi = sampleDynamicGI(vWorldPos, N);
    vec3 lit = albedo * ((sunRad * NdotL / PI) + gi * clamp(texOrm.r * vVertColor.a, 0.2, 1.0));

    // Subtle nearest dynamic light contribution so night reflections show streetlamps, sirens & headlights (Graphics #12)
    uint lCount = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
    vec3 dynIrrad = vec3(0.0);
    for (uint i = 0u; i < lCount; ++i) {
        GpuDynamicLight L = lights[i];
        vec3 toL = L.posRadius.xyz - vWorldPos;
        float dSq = dot(toL, toL);
        float rad = max(L.posRadius.w, 1.0);
        float radSq = rad * rad;
        if (dSq >= radSq) continue;
        float dist = sqrt(max(dSq, 1e-4));
        vec3 lDir = toL / dist;
        float nL = max(dot(N, lDir), 0.0);
        if (nL <= 1e-4) continue;

        float ratio = dSq / radSq;
        float win = clamp(1.0 - ratio * ratio, 0.0, 1.0);
        float att = (win * win) / (dSq + 1.0);
        if (L.dirCone.w > -0.9) {
            float theta = dot(-lDir, normalize(L.dirCone.xyz));
            att *= smoothstep(L.dirCone.w, mix(L.dirCone.w, 1.0, 0.35), theta);
        }
        dynIrrad += L.colorIntensity.rgb * (L.colorIntensity.w * att * nL);
    }
    lit += (albedo / PI) * dynIrrad * 0.65;

    // Architectural windows: subtle sky reflection + realistic interior room glow in probe reflections!
    if ((matType == 2 || matType == 3 || matType == 4) && texOrm.a > 0.45 && abs(N.y) < 0.62) {
        vec2 grid = (matType == 2 || matType == 3) ? vec2(4.0, 4.0) : vec2(2.0, 1.0);
        vec2 cell = floor(vUV * grid);
        vec2 bSeed = floor(vModelOrigin.xz * 0.1 + 0.5);
        float rLit = hash21(cell * 2.41 - bSeed * 13.71 + vec2(23.7, 17.1));
        float rTmp = hash21(cell * 3.17 + bSeed * 7.53 + vec2(41.2, 29.8));
        float prob = (matType == 4) ? 1.0 : mix(0.28, 0.50, nightFactor);
        float isLit = step(rLit, prob);
        vec3 warm = mix(vec3(1.0, 0.76, 0.44), vec3(0.90, 0.94, 1.0), rTmp);
        float b = (matType == 4) ? mix(0.35, 1.15, nightFactor) : mix(0.18, 0.85, nightFactor) * isLit;

        vec3 V = normalize(scene.probePosRadius.xyz - vWorldPos);
        vec3 Rsky = reflect(-V, N);
        vec3 skyRef = evalAtmosphericSky(Rsky, sunDir, scene.sunColorTimeOfDay.rgb * 0.35, scene.skyZenithColor.rgb, scene.skyHorizonColor.rgb);
        float fres = 0.06 + 0.94 * pow5(1.0 - max(dot(N, V), 0.0));
        lit = mix(warm * b + vec3(0.03, 0.05, 0.08), skyRef, fres * 0.75);
    } else if (matType == 10) {
        lit += albedo * max(vPbrParams.z, 4.0);
    } else if (vPbrParams.z > 0.01 && matType != 2 && matType != 3 && matType != 4) {
        lit += albedo * vPbrParams.z;
    }

    // Distance atmospheric perspective haze matching the main camera
    float dist = length(vWorldPos - scene.probePosRadius.xyz);
    float fogFactor = 1.0 - exp(-dist * max(scene.skyHorizonColor.w, 0.0005) * 0.85);
    lit = mix(lit, scene.skyHorizonColor.rgb * 0.85, clamp(fogFactor, 0.0, 0.92));

    outColor = vec4(clamp(lit, vec3(0.0), vec3(24.0)), 1.0);
}
