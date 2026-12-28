#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// Physically Based High-Scattering Opaque Subsurface Scattering (SSS) Dragon Wing Shader
//   - 100% solid opaque depth-writing membrane (zero see-through alpha translucency!)
//   - High-scattering dual-lobe Thin-Membrane SSS (Beer-Lambert chromatic extinction, wrap-diffuse
//     subsurface bleed, strong backlit sun transmission, multi-bounce ambient scatter & live
//     dynamic point-light SSS from cave torches, fireballs & lightning!)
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
        roughness = clamp(rawAlb.a, 0.24, 0.78);
        ao        = clamp(rawNrm.a, 0.35, 1.0);
        vec2 nXY  = rawNrm.rg * 2.0 - 1.0;
        vec3 mapN = vec3(nXY, sqrt(max(1.0 - dot(nXY, nXY), 0.04)));
        N = normalize(T * mapN.x + B * mapN.y + Ngeom * mapN.z);
    }

    // Double-sided opaque wing membrane normal flip
    if (dot(N, V) < 0.0) N = -N;

    vec3 L         = normalize(scene.sunDirIntensity.xyz);
    float sunInt   = scene.sunDirIntensity.w;
    vec3 sunCol    = scene.sunColorTimeOfDay.rgb;
    vec3 skyZen    = scene.skyZenithColor.rgb;
    vec3 skyHor    = scene.skyHorizonColor.rgb;
    float ambBoost = max(scene.skyZenithColor.w, 0.28);

    // Distance atmospheric fog matching world shaders
    float fogDensity = max(scene.skyHorizonColor.w, 0.00055);
    float fogFactor  = 1.0 - exp(-pow(dist * fogDensity * 0.92, 1.35));
    fogFactor = clamp(fogFactor, 0.0, 0.94);
    vec3 fogCol = mix(skyHor, skyZen, 0.22);

    // Optical thickness & Beer-Lambert chromatic extinction for high-scattering thin membrane:
    //   - Thinner stretched wing web cells (higher luma/AO) -> very high internal light transmission
    //   - Thicker veins & bone struts (darker/occluded) -> deeper optical absorption & crisp dark vein silhouette!
    float luma = dot(baseLin, vec3(0.2126, 0.7152, 0.0722));
    float thinness  = clamp(smoothstep(0.03, 0.34, luma) * (0.48 + 0.52 * ao), 0.14, 1.0);
    float thickness = 1.0 - thinness;

    // Identify Fire Dragon (warm blood-crimson / fiery amber scatter) vs Water Dragon (bioluminescent aqua-cyan)
    bool isWaterDragon = (vAlbedoTint.b > vAlbedoTint.r * 1.08);
    // Chromatic Beer-Lambert absorption coefficients sigma_t (red penetrates deepest in flesh/fire wings; cyan in sea fins!)
    vec3 sigmaT = isWaterDragon
        ? vec3(2.85, 0.52, 0.36)
        : vec3(0.32, 1.48, 3.40);
    vec3 beerTransmit = exp(-thickness * sigmaT * 1.85);

    vec3 sssScatterCol = isWaterDragon
        ? vec3(0.08, 0.78, 0.98)
        : vec3(1.22, 0.24, 0.03);
    vec3 sssAlbedo = mix(baseLin * 1.15, sssScatterCol * (0.38 + 0.62 * thinness), 0.66) * beerTransmit;

    // 1. High-Scattering Wrap-Diffuse Direct Sunlight (wrap = 0.82 softens shadows & bleeds warm SSS across folds!)
    float rawNdotL  = dot(N, L);
    float NdotL     = max(rawNdotL, 0.0);
    float wrapNdotL = clamp((rawNdotL + 0.82) / 1.82, 0.0, 1.0);
    // Subsurface terminator glow peaks cleanly right across the shadow boundary (0 -> 1 wrap difference!)
    float terminatorScatter = clamp(wrapNdotL - NdotL, 0.0, 1.0);

    vec3 skyAmb = mix(skyHor * 0.52, skyZen * 0.68, clamp(N.y * 0.5 + 0.5, 0.0, 1.0)) * ambBoost;
    vec3 frontDiff = baseLin * (skyAmb * (0.50 + 0.50 * ao) + sunCol * sunInt * (0.08 + 0.72 * NdotL));
    vec3 wrapSSS   = sssAlbedo * sunCol * sunInt * terminatorScatter * 0.62;

    // 2. High-Scattering Dual-Lobe Backlit Subsurface Transmission (Frostbite / Barre-Brisebois Thin-SSS!)
    //    Strong view-aligned forward scattering + broad opposite-hemisphere transmission through thin leather!
    vec3 backLightDir = normalize(L + N * 0.46);
    float viewTrans   = pow(clamp(dot(V, -backLightDir), 0.0, 1.0), 2.55) * 1.55;
    float broadTrans  = max(dot(-N, L), 0.0) * 0.78;
    float ambTrans    = (0.18 + 0.16 * thinness);
    vec3 sunBackSSS   = sssAlbedo * (
        sunCol * sunInt * (viewTrans + broadTrans) * (0.42 + 0.58 * thinness)
      + (skyHor * 0.65 + skyZen * 0.35) * ambBoost * ambTrans
    );

    // 3. Dynamic Point-Light High-Scattering SSS (Cave Torches, Fireball Muzzle Flash, Lightning & Explosions!)
    vec3 dynContrib = vec3(0.0);
    uint numLights = min(scene.lightCount, 64u);
    for (uint li = 0u; li < numLights; ++li) {
        vec4 lp = lights[li].posRadius;
        vec4 lc = lights[li].colorIntensity;
        vec3 toL = lp.xyz - vWorldPos;
        float d2 = dot(toL, toL);
        float r2 = lp.w * lp.w;
        if (d2 >= r2 || d2 < 1e-4) continue;
        float dL = sqrt(d2);
        vec3 lDir = toL / dL;
        float att = pow(clamp(1.0 - dL / lp.w, 0.0, 1.0), 2.0) / (1.0 + d2 * 0.08);
        vec3 lRad = lc.rgb * lc.w * att;

        // Front wrap diffuse + rich saturated backlit subsurface scatter through the wing membrane!
        float dlFront = clamp((dot(N, lDir) + 0.72) / 1.72, 0.0, 1.0);
        vec3 dlBackDir = normalize(lDir + N * 0.42);
        float dlTrans  = pow(clamp(dot(V, -dlBackDir), 0.0, 1.0), 2.4) * 0.95 + max(dot(-N, lDir), 0.0) * 0.55;
        dynContrib += baseLin * lRad * dlFront * 0.36 + sssAlbedo * lRad * dlTrans * 0.48;
    }

    // Soft chromatic compression on total SSS scatter so rich crimson/amber veins stay deeply saturated (never clipped white!)
    vec3 totalSSS = wrapSSS + sunBackSSS + dynContrib;
    totalSSS = totalSSS / (vec3(1.0) + totalSSS * 0.38);

    // 4. Organic Leathery / Wet-Fin Fresnel Specular Highlight
    vec3 H = normalize(L + V);
    float NdotV = clamp(dot(N, V), 0.001, 1.0);
    float NdotH = max(dot(N, H), 0.0);
    float shininess = mix(135.0, 20.0, roughness);
    float spec = pow(NdotH, shininess) * mix(0.42, 0.10, roughness);
    float fresnel = 0.04 + 0.96 * pow(1.0 - NdotV, 4.0);
    vec3 specCol = sunCol * sunInt * spec + skyHor * fresnel * (isWaterDragon ? 0.22 : 0.12);

    // 5. Elemental Breath / Lightning Vein Surge (driven by vPbrParams.z!)
    float energyGlow = max(vPbrParams.z, 0.0);
    vec3 energyCol = sssScatterCol * beerTransmit * energyGlow * (0.24 + 0.62 * thinness);

    vec3 finalCol = frontDiff + totalSSS + specCol + energyCol;
    finalCol = mix(finalCol, fogCol, fogFactor);

    // 100% Solid Opaque Subsurface Scattering (zero see-through transparency!)
    outColor = vec4(finalCol, 1.0);
}
