#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// Physically Based Backlit Translucent Dragon Wing Membrane Shader (Subsurface Scattering + Veined Transmission!)
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec4 vWorldTangent;
layout(location = 3) in vec2 vUV;
layout(location = 4) flat in vec4 vAlbedoTint;
layout(location = 5) flat in vec4 vPbrParams;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 camPos = scene.cameraPosTime.xyz;
    vec3 toCam  = camPos - vWorldPos;
    float dist  = length(toCam);
    vec3 V      = toCam / max(dist, 1e-4);

    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    int matType = int(vPbrParams.w + 0.5);
    vec3 baseLin = vAlbedoTint.rgb;
    float roughness = 0.44;
    float ao = 0.90;
    vec3 N = Ngeom;

    if (matType >= 16) {
        float assetLayer = float(matType - 16);
        vec4 rawAlb = texture(uAssetAlbedoArray, vec3(vUV, assetLayer));
        vec4 rawNrm = texture(uAssetNormalArray, vec3(vUV, assetLayer));
        baseLin   = pow(max(rawAlb.rgb, vec3(0.0)), vec3(2.2)) * vAlbedoTint.rgb;
        roughness = clamp(rawAlb.a, 0.22, 0.78);
        ao        = clamp(rawNrm.a, 0.35, 1.0);
        vec2 nXY  = rawNrm.rg * 2.0 - 1.0;
        vec3 mapN = vec3(nXY, sqrt(max(1.0 - dot(nXY, nXY), 0.04)));
        N = normalize(T * mapN.x + B * mapN.y + Ngeom * mapN.z);
    }

    // Double-sided wing membrane normal flip
    if (dot(N, V) < 0.0) N = -N;

    vec3 L        = normalize(scene.sunDirIntensity.xyz);
    float sunInt  = scene.sunDirIntensity.w;
    vec3 sunCol   = scene.sunColorTimeOfDay.rgb;
    vec3 skyZen   = scene.skyZenithColor.rgb;
    vec3 skyHor   = scene.skyHorizonColor.rgb;
    float ambBoost = max(scene.skyZenithColor.w, 0.28);

    // Distance atmospheric fog matching world & door glass shaders
    float fogDensity = max(scene.skyHorizonColor.w, 0.00055);
    float fogFactor  = 1.0 - exp(-pow(dist * fogDensity * 0.92, 1.35));
    fogFactor = clamp(fogFactor, 0.0, 0.92);
    vec3 fogCol = mix(skyHor, skyZen, 0.22);

    // Measure local vein thickness from painted albedo luminance & AO:
    // Darker veins/ligaments are thicker & more opaque; lighter thin skin cells transmit bright backlit sun!
    float luma = dot(baseLin, vec3(0.2126, 0.7152, 0.0722));
    float thinness = clamp(smoothstep(0.04, 0.38, luma) * (0.45 + 0.55 * ao), 0.15, 1.0);

    // Identify Fire Dragon (warm amber/crimson) vs Water Dragon (electric cyan/aquamarine) from tint!
    bool isWaterDragon = (vAlbedoTint.b > vAlbedoTint.r * 1.08);
    vec3 sssHue = isWaterDragon
        ? vec3(0.16, 0.96, 1.18)   // Luminous translucent aquamarine-cyan backlit membrane!
        : vec3(1.42, 0.44, 0.09);  // Warm sun-lit crimson-amber leathery membrane!

    // 1. Direct Front-Lit Diffuse + Ambient Sky Hemisphere
    float NdotL = max(dot(N, L), 0.0);
    vec3 skyAmb = mix(skyHor * 0.65, skyZen * 0.85, clamp(N.y * 0.5 + 0.5, 0.0, 1.0)) * ambBoost;
    vec3 directDiff = baseLin * (skyAmb * ao + sunCol * sunInt * (0.14 + 0.86 * NdotL));

    // 2. Physically-Inspired Backlit Subsurface Transmission through thin wing skin!
    //    Peaks cleanly when viewing wing against the sun (dot(-V, L) -> 1) without over-blooming in caves!
    float viewBackSun = pow(clamp(dot(-V, L), 0.0, 1.0), 3.2);
    float oppSideLit  = max(dot(-N, L), 0.0);
    float sssPower    = (viewBackSun * 1.15 + oppSideLit * 0.42 + 0.12) * thinness;
    vec3 sssTint      = mix(baseLin * 1.25, sssHue * (0.40 + 0.65 * luma), 0.48);
    vec3 sssContrib   = sssTint * (sunCol * sunInt * sssPower * 0.48 + skyHor * ambBoost * thinness * 0.18);

    // 3. Leathery Sheen / Wet-Scale Fresnel Specular Highlight
    vec3 H = normalize(L + V);
    float NdotV = clamp(dot(N, V), 0.001, 1.0);
    float NdotH = max(dot(N, H), 0.0);
    float shininess = mix(140.0, 22.0, roughness);
    float spec = pow(NdotH, shininess) * mix(0.45, 0.12, roughness);
    float fresnel = 0.04 + 0.96 * pow(1.0 - NdotV, 4.0);
    vec3 specCol = sunCol * sunInt * spec + skyHor * fresnel * (isWaterDragon ? 0.24 : 0.14);

    // 4. Subtle Breath/Lightning Energy Pulse along Wing Veins (driven by vPbrParams.z!)
    float energyGlow = max(vPbrParams.z, 0.0);
    vec3 energyCol = sssHue * energyGlow * (0.22 + 0.65 * thinness);

    vec3 finalCol = directDiff + sssContrib + specCol + energyCol;

    // Translucent alpha: dark veins/edges ~0.82 opaque, thin stretched membrane ~0.44..0.58 see-through!
    float baseAlpha = mix(0.82, 0.44, thinness);
    float alpha = clamp(baseAlpha + fresnel * 0.22, 0.38, 0.88);

    finalCol = mix(finalCol, fogCol, fogFactor);
    outColor = vec4(finalCol, alpha * (1.0 - fogFactor * 0.45));
}
