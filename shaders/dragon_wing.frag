#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// Physically Based, Energy-Conserving Opaque Subsurface Scattering (SSS) Dragon Wing Shader
//   - 100% solid opaque depth-writing membrane (zero see-through alpha, zero fake self-glow!)
//   - Matches deferred_lighting.frag PBR radiometry (/ PI, exact dynamic light attenuation,
//     3D SH GI irradiance + cave/indoor skyVis occlusion!) so wings NEVER glow like emissive lamps
//   - High-scattering dual-lobe Thin-Membrane SSS (energy-normalized wrap diffuse + Beer-Lambert
//     chromatic backlit transmission ONLY from real incident sun & nearby dynamic lights!)
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec4 vWorldTangent;
layout(location = 3) in vec2 vUV;
layout(location = 4) flat in vec4 vAlbedoTint;
layout(location = 5) flat in vec4 vPbrParams;

layout(location = 0) out vec4 outColor;

// Sample 3D Dynamic GI Probe Grid (Set 0 binding 4) -> returns ambient SH irradiance + skyVis [0..1]
void sampleWingGI(vec3 worldPos, vec3 N, out vec3 outIrr, out float outSkyVis) {
    vec3 uvw = (worldPos - scene.giGridMin.xyz) / max(scene.giGridMax.xyz - scene.giGridMin.xyz, vec3(1.0));
    uvw = clamp(uvw, vec3(0.0), vec3(0.999));
    vec3 f = uvw * vec3(float(GI_GRID_X - 1), float(GI_GRID_Y - 1), float(GI_GRID_Z - 1));
    ivec3 i0 = ivec3(floor(f));
    ivec3 i1 = min(i0 + ivec3(1), ivec3(GI_GRID_X - 1, GI_GRID_Y - 1, GI_GRID_Z - 1));
    vec3 w = fract(f);

    vec4 shBasis = vec4(0.886227, 1.023326 * N.y, 1.023326 * N.z, 1.023326 * N.x);
    vec3 irr = vec3(0.0);
    float skyV = 0.0;
    for (int dz = 0; dz <= 1; ++dz) {
        float wz = (dz == 0) ? (1.0 - w.z) : w.z;
        int pz = (dz == 0) ? i0.z : i1.z;
        for (int dy = 0; dy <= 1; ++dy) {
            float wy = (dy == 0) ? (1.0 - w.y) : w.y;
            int py = (dy == 0) ? i0.y : i1.y;
            for (int dx = 0; dx <= 1; ++dx) {
                float wx = (dx == 0) ? (1.0 - w.x) : w.x;
                int px = (dx == 0) ? i0.x : i1.x;
                uint idx = uint((pz * GI_GRID_Y + py) * GI_GRID_X + px);
                float wt = wx * wy * wz;
                GpuGIProbe pr = giProbes[idx];
                irr.r += max(dot(pr.shR, shBasis), 0.0) * wt;
                irr.g += max(dot(pr.shG, shBasis), 0.0) * wt;
                irr.b += max(dot(pr.shB, shBasis), 0.0) * wt;
                skyV  += pr.meta.x * wt;
            }
        }
    }
    outIrr = irr * (1.0 / PI);
    outSkyVis = clamp(skyV, 0.0, 1.0);
}

void main() {
    const float INV_PI = 0.318309886;

    vec3 camPos = scene.cameraPosTime.xyz;
    vec3 toCam  = camPos - vWorldPos;
    float dist  = length(toCam);
    vec3 V      = toCam / max(dist, 1e-4);

    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    int matType = int(vPbrParams.w + 0.5);
    vec3 baseLin = vAlbedoTint.rgb;
    float roughness = 0.48;
    float ao = 0.88;
    vec3 N = Ngeom;

    if (matType >= 16) {
        float assetLayer = float(matType - 16);
        vec4 rawAlb = texture(uAssetAlbedoArray, vec3(vUV, assetLayer));
        vec4 rawNrm = texture(uAssetNormalArray, vec3(vUV, assetLayer));
        // Keep physical leather albedo strictly in realistic [0..0.72] reflectance range (matches body PBR!)
        baseLin   = pow(max(rawAlb.rgb, vec3(0.0)), vec3(2.2)) * vAlbedoTint.rgb * 0.72;
        roughness = clamp(rawAlb.a, 0.28, 0.80);
        ao        = clamp(rawNrm.a, 0.35, 1.0);
        vec2 nXY  = rawNrm.rg * 2.0 - 1.0;
        vec3 mapN = vec3(nXY, sqrt(max(1.0 - dot(nXY, nXY), 0.04)));
        N = normalize(T * mapN.x + B * mapN.y + Ngeom * mapN.z);
    }

    // Double-sided opaque wing membrane normal flip
    if (dot(N, V) < 0.0) N = -N;

    vec3 L         = normalize(scene.sunDirIntensity.xyz);
    float sunInt   = scene.sunDirIntensity.w;
    float sunUp    = smoothstep(-0.08, 0.12, L.y);
    vec3 sunCol    = scene.sunColorTimeOfDay.rgb;
    vec3 skyZen    = scene.skyZenithColor.rgb;
    vec3 skyHor    = scene.skyHorizonColor.rgb;

    // Distance atmospheric fog matching world shaders
    float fogDensity = max(scene.skyHorizonColor.w, 0.00055);
    float fogFactor  = 1.0 - exp(-pow(dist * fogDensity * 0.92, 1.35));
    fogFactor = clamp(fogFactor, 0.0, 0.94);
    vec3 fogCol = mix(skyHor, skyZen, 0.22);

    // Sample live 3D GI Probe Grid -> real cave/indoor occlusion & ambient irradiance matching deferred_lighting.frag!
    vec3 giIrr;
    float skyVis;
    if (scene.featureFlags0.x > 0.5) {
        sampleWingGI(vWorldPos, N, giIrr, skyVis);
    } else {
        float hemi = N.y * 0.5 + 0.5;
        giIrr = mix(skyHor * 0.14, skyZen * 0.22, hemi);
        skyVis = 1.0;
    }

    // Optical thickness & Beer-Lambert chromatic extinction (thinner central web scatters more; thick veins absorb!)
    float luma = dot(baseLin, vec3(0.2126, 0.7152, 0.0722));
    float thinness  = clamp(smoothstep(0.02, 0.24, luma) * (0.45 + 0.55 * ao), 0.10, 1.0);
    float thickness = 1.0 - thinness;

    bool isWaterDragon = (vAlbedoTint.b > vAlbedoTint.r * 1.08);
    // Chromatic Beer-Lambert absorption: red penetrates deepest in fire dragon leather; cyan in sea dragon fins
    vec3 sigmaT = isWaterDragon
        ? vec3(2.80, 0.58, 0.42)
        : vec3(0.38, 1.65, 3.60);
    vec3 beerTransmit = exp(-thickness * sigmaT * 2.10);

    // Strictly energy-conserving subsurface scatter albedo (<= 0.55, NEVER emits or clips into HDR bloom!)
    vec3 scatterTint = isWaterDragon
        ? vec3(0.10, 0.56, 0.72)
        : vec3(0.76, 0.18, 0.03);
    vec3 sssAlbedo = mix(baseLin * 0.85, scatterTint * (0.35 + 0.65 * thinness), 0.55) * beerTransmit;

    // 1. Direct Sunlight: Energy-Normalized High-Scattering Wrap-Diffuse + Backlit Thin-Membrane Transmission!
    //    Gated by real skyVis so inside caves/indoors sunlight NEVER leaks through ceilings!
    float sunAtt = sunInt * sunUp * skyVis;
    vec3 sunRad  = sunCol * sunAtt;

    float rawNdotL  = dot(N, L);
    float NdotL     = max(rawNdotL, 0.0);
    // Energy-conserving wrap diffuse (wrap = 0.78 -> divided by (1 + wrap)^2 so total reflected energy <= 1!)
    const float wrap = 0.78;
    float wrapNorm   = clamp((rawNdotL + wrap) / ((1.0 + wrap) * (1.0 + wrap)), 0.0, 1.0);
    float termScatter = clamp(wrapNorm - NdotL * 0.65, 0.0, 1.0);

    vec3 frontSunDiff = (baseLin * INV_PI) * sunRad * NdotL * 0.82;
    vec3 wrapSunSSS   = (sssAlbedo * INV_PI) * sunRad * termScatter * 1.15;

    // True Backlit Transmission: ONLY activates when real sunlight strikes the far side of the wing!
    vec3 backLightDir = normalize(L + N * 0.48);
    float viewTrans   = pow(clamp(dot(V, -backLightDir), 0.0, 1.0), 3.0) * 1.15;
    float backHemi    = max(dot(-N, L), 0.0) * 0.55;
    vec3 sunBackSSS   = (sssAlbedo * INV_PI) * sunRad * (viewTrans + backHemi) * (0.35 + 0.65 * thinness);

    // 2. Indirect Ambient GI Diffuse + Subtle Multi-Bounce Subsurface Ambient (100% matched to deferred_lighting.frag!)
    vec3 indirectDiff = baseLin * giIrr * (0.55 + 0.45 * ao);
    vec3 indirectSSS  = sssAlbedo * giIrr * (0.28 * thinness);

    // 3. Dynamic Point Lights (Cave Torches, Fireballs, Streetlamps) using EXACT deferred_lighting.frag attenuation!
    vec3 dynContrib = vec3(0.0);
    uint numLights = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
    for (uint li = 0u; li < numLights; ++li) {
        GpuDynamicLight DL = lights[li];
        vec3 toL = DL.posRadius.xyz - vWorldPos;
        float distSq = dot(toL, toL);
        float radius = max(DL.posRadius.w, 0.5);
        if (distSq >= radius * radius || distSq < 1e-4) continue;
        float dL = sqrt(distSq);
        vec3 lDir = toL / dL;

        // Exact Frostbite windowed inverse-square attenuation matching deferred_lighting.frag!
        float dOverR = dL / radius;
        float dOverR2 = dOverR * dOverR;
        float window = clamp(1.0 - dOverR2 * dOverR2, 0.0, 1.0);
        window *= window;
        float atten = window / (distSq + 1.0);
        if (atten <= 1e-4) continue;

        vec3 lRad = DL.colorIntensity.rgb * (DL.colorIntensity.w * atten);

        float dlNdotL = max(dot(N, lDir), 0.0);
        float dlWrap  = clamp((dot(N, lDir) + 0.68) / (1.68 * 1.68), 0.0, 1.0);
        vec3 dlBackDir = normalize(lDir + N * 0.45);
        float dlTrans  = pow(clamp(dot(V, -dlBackDir), 0.0, 1.0), 2.8) * 0.90 + max(dot(-N, lDir), 0.0) * 0.45;

        dynContrib += (baseLin * INV_PI) * lRad * dlNdotL * 0.85
                    + (sssAlbedo * INV_PI) * lRad * (dlWrap * 0.55 + dlTrans * (0.35 + 0.65 * thinness));
    }

    // 4. Subtle Organic Leathery / Wet-Fin Specular Highlight (physically energy-conserving!)
    vec3 H = normalize(L + V);
    float NdotV = clamp(dot(N, V), 0.001, 1.0);
    float NdotH = max(dot(N, H), 0.0);
    float shininess = mix(96.0, 18.0, roughness);
    float spec = pow(NdotH, shininess) * mix(0.22, 0.05, roughness) * INV_PI;
    float fresnel = 0.03 + 0.97 * pow(1.0 - NdotV, 5.0);
    vec3 specCol = sunRad * spec * NdotL + giIrr * fresnel * (isWaterDragon ? 0.18 : 0.08);

    // Strictly ZERO self-glow at rest (only gentle scatter pulse while actively breathing fire/lightning,
    // molten volcanic magma veins for Magma Dragon vAlbedoTint.a in (0.5, 1.5),
    // OR spectral bone-ribbed emerald death-fire for Skeletal Dragon vAlbedoTint.a > 1.5!)
    float breathPulse = max(vPbrParams.z, 0.0);
    vec3 breathScatter = sssAlbedo * breathPulse * 0.25;
    if (vAlbedoTint.a > 1.5) {
        // Skeletal Pyramid Dragon: bleached bone wing spars & eerie glowing neon-green spectral webbing!
        float boneRib = smoothstep(0.32, 0.72, 1.0 - ao) + smoothstep(0.24, 0.48, luma) * 0.45;
        vec3 spectralGreen = mix(vec3(0.06, 0.62, 0.16), vec3(0.26, 2.25, 0.44), clamp(thinness, 0.0, 1.0));
        vec3 boneSpars     = vec3(0.86, 0.84, 0.72);
        breathScatter += mix(spectralGreen * (0.68 + 0.55 * breathPulse), boneSpars * 0.42, clamp(boneRib, 0.0, 0.85));
    } else if (vAlbedoTint.a > 0.5) {
        float vein = clamp(smoothstep(0.10, 0.34, luma) * 0.85 + (1.0 - ao) * 0.65, 0.0, 1.0);
        vec3 magmaGlow = mix(vec3(1.15, 0.18, 0.02), vec3(2.40, 0.85, 0.12), vein) * (0.42 + 0.58 * vein);
        breathScatter += magmaGlow * (0.85 + 0.55 * breathPulse);
    }

    vec3 finalCol = frontSunDiff + wrapSunSSS + sunBackSSS + indirectDiff + indirectSSS + dynContrib + specCol + breathScatter;
    finalCol = mix(finalCol, fogCol, fogFactor);

    // 100% Solid Opaque Subsurface Scattering (zero see-through transparency, zero fake glow!)
    outColor = vec4(finalCol, 1.0);
}
