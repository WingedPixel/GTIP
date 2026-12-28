#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in float vBiome;

layout(location = 0) out vec4 outColor;

void main() {
    if (isInsideCaveTerrainCutout(vWorldPos)) discard;

    vec3 N = normalize(vWorldNormal);
    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    vec3 sunCol = scene.sunColorTimeOfDay.rgb * scene.sunDirIntensity.w;
    float slope = 1.0 - clamp(N.y, 0.0, 1.0);

    vec3 sandCol  = vec3(0.76, 0.69, 0.54);
    vec3 dirtCol  = vec3(0.43, 0.32, 0.21);
    vec3 urbanCol = vec3(0.56, 0.56, 0.55);
    vec3 grassCol = vec3(0.32, 0.44, 0.22);
    vec3 rockCol  = vec3(0.42, 0.39, 0.35);

    float wSand  = 1.0 - smoothstep(0.24, 0.36, vBiome);
    float wUrban = smoothstep(0.24, 0.36, vBiome) * (1.0 - smoothstep(0.54, 0.66, vBiome));
    float wGrass = smoothstep(0.54, 0.66, vBiome) * (1.0 - smoothstep(0.80, 0.94, vBiome));
    float wDirt  = smoothstep(0.80, 0.94, vBiome);

    vec3 albedo = sandCol * wSand + dirtCol * wDirt + urbanCol * wUrban + grassCol * wGrass;
    albedo = mix(albedo, rockCol, smoothstep(0.10, 0.26, slope) * smoothstep(0.5, 2.0, vWorldPos.y));

    float NdotL = max(dot(N, sunDir), 0.0);
    vec3 skyAmb = mix(scene.skyHorizonColor.rgb * 0.35, scene.skyZenithColor.rgb * 0.45, N.y * 0.5 + 0.5);
    vec3 gi = sampleDynamicGI(vWorldPos, N);

    vec3 lit = albedo * (sunCol * NdotL * 0.85 + max(gi, skyAmb * 0.5));

    // Aerial perspective fog into cubemap probe
    float dist = length(vWorldPos - scene.probePosRadius.xyz);
    float fogK = 1.0 - exp(-dist * max(scene.skyHorizonColor.w, 0.0005) * 0.85);
    lit = mix(lit, scene.skyHorizonColor.rgb * 0.65, clamp(fogK, 0.0, 0.85));

    outColor = vec4(max(lit, vec3(0.0)), 1.0);
}
