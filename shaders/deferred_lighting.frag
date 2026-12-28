#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D uGBufAlbedo;
layout(set = 1, binding = 1) uniform sampler2D uGBufNormal;
layout(set = 1, binding = 2) uniform sampler2D uGBufMaterial;
layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 5) uniform sampler2DArrayShadow uCsmShadowMap;
layout(set = 1, binding = 6) uniform sampler2D uSsaoTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

// 5-tap Poisson disk for rotated hardware 2x2 PCF (converged by TAA! Graphics #1, GPU #H8)
const vec2 POISSON_5[5] = vec2[](
    vec2( 0.0000,  0.0000),
    vec2( 0.6284,  0.2442),
    vec2(-0.5612,  0.4118),
    vec2( 0.1921, -0.6873),
    vec2(-0.3436, -0.5219)
);

// 8-tap Poisson disk for PCSS contact-hardening blocker proximity search on Cascade 0-1 (Graphics #11)
const vec2 POISSON_8[8] = vec2[](
    vec2( 0.5284,  0.1942),
    vec2(-0.4912,  0.3418),
    vec2( 0.1421, -0.5873),
    vec2(-0.2736, -0.4519),
    vec2( 0.8412, -0.3184),
    vec2(-0.8124, -0.1846),
    vec2( 0.2917,  0.8642),
    vec2(-0.2145,  0.8813)
);

// Cook-Torrance PBR helpers with Heitz Height-Correlated Smith GGX Visibility (Graphics #4)
float D_GGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

// Height-Correlated Smith GGX Visibility: V = G / (4 * NdotV * NdotL)
float V_SmithGGXCorrelated(float NdotV, float NdotL, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float lambdaV = NdotL * sqrt(max(NdotV * NdotV * (1.0 - a2) + a2, 1e-6));
    float lambdaL = NdotV * sqrt(max(NdotL * NdotL * (1.0 - a2) + a2, 1e-6));
    return 0.5 / max(lambdaV + lambdaL, 1e-5);
}

vec3 F_Schlick(float cosTheta, vec3 F0) {
    float f = pow5(clamp(1.0 - cosTheta, 0.0, 1.0));
    return F0 + (1.0 - F0) * f;
}

vec3 F_SchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    float f = pow5(clamp(1.0 - cosTheta, 0.0, 1.0));
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * f;
}

// Analytical Karis/Lazarov EnvBRDF approximation for split-sum specular IBL & multiscattering
vec2 approxEnvBRDF(float roughness, float NdotV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.040);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

// Dedicated PBR Animal Fur Direct Shading (Marschner/Kajiya-Kay-inspired Multi-Scatter + Dual Sheen + Velvet Rim!)
vec3 evaluateFurDirectPBR(
    vec3 N, vec3 V, vec3 L,
    vec3 albedo, float roughness, float furAmount, vec3 radiance
) {
    float rawNdotL = dot(N, L);
    float NdotL = max(rawNdotL, 0.0);
    float NdotV = max(dot(N, V), 1e-4);

    // 1. Multi-Scatter Wrapped Hair Diffuse + Chroma-Enriched Subsurface Fiber Core
    //    Light bouncing multiple times inside fur softens shadows and intensifies natural coat saturation!
    float wrap = 0.34 + 0.24 * furAmount;
    float wrapNdotL = clamp((rawNdotL + wrap) / pow2(1.0 + wrap), 0.0, 1.0);
    vec3 chromaScatter = pow(max(albedo, vec3(0.015)), vec3(1.30)) * 1.18;
    float scatterBand = max(wrapNdotL - NdotL * 0.78, 0.0);
    vec3 diffuseFur = (albedo / PI) * (NdotL * 0.86) + (chromaScatter / PI) * (scatterBand * (0.58 + 0.34 * furAmount));

    // 2. Dual-Lobe Fur Specular Sheen (Soft plush cuticle + Warm chroma-tinted internal hair sheen)
    vec3 sheenSpec = vec3(0.0);
    if (NdotL > 1e-4) {
        vec3 H = normalize(V + L);
        float NdotH = max(dot(N, H), 0.0);
        // Broad soft cuticle sheen (plush velvet — never glossy/plastic!)
        float rPrimary = clamp(roughness * 0.84, 0.48, 0.82);
        float D1 = D_GGX(NdotH, rPrimary);
        float V1 = V_SmithGGXCorrelated(NdotV, NdotL, rPrimary);
        // Secondary chroma-tinted hair scatter sheen (subtle warm gleam across flanks & mane!)
        float rSecond = clamp(roughness * 0.96, 0.62, 0.90);
        float D2 = D_GGX(NdotH, rSecond);
        vec3 spec1 = vec3(0.022) * (D1 * V1) * 0.24;
        vec3 spec2 = (albedo * vec3(1.12, 1.05, 0.94)) * (D2 * V1) * (0.09 + 0.08 * furAmount);
        sheenSpec = (spec1 + spec2) * NdotL;
    }

    // 3. Backlit Grazing Velvet Silhouette Halo (Charlie sheen + forward hair transmission along fur edges!)
    float rimFresnel = pow(clamp(1.0 - NdotV, 0.0, 1.0), 2.45);
    float backDot = clamp(dot(V, -normalize(L + N * 0.35)), 0.0, 1.0);
    float backPhase = 0.30 + 0.70 * (backDot * backDot);
    float rimWrap = smoothstep(-0.35, 0.55, rawNdotL);
    vec3 rimTint = mix(albedo * 1.42 + vec3(0.10), vec3(1.05, 0.97, 0.86), 0.30);
    vec3 velvetRim = (rimTint / PI) * (rimFresnel * backPhase * rimWrap * (0.60 + 0.72 * furAmount));

    return (diffuseFur + sheenSpec + velvetRim) * radiance;
}

vec3 evaluateDirectPBR(
    vec3 N, vec3 V, vec3 L,
    vec3 albedo, float roughness, float metallic, float coat, float coatRough,
    float diffuseScale, float wrapSSS,
    vec3 F0, vec3 directMsScale, vec3 radiance
) {
    float rawNdotL = dot(N, L);
    float NdotL = max(rawNdotL, 0.0);

    // Subtle wrap/subsurface scatter for FabricSkin (matType == 7) even near terminator
    vec3 wrapTerm = vec3(0.0);
    if (wrapSSS > 0.01) {
        float w = wrapSSS * 0.75;
        float wrapNdotL = clamp((rawNdotL + w) / pow2(1.0 + w), 0.0, 1.0);
        float scatterBand = max(wrapNdotL - NdotL, 0.0);
        wrapTerm = (albedo / PI) * vec3(1.05, 0.86, 0.76) * (scatterBand * 0.65) * radiance;
    }

    if (NdotL <= 1e-4) return wrapTerm;

    float NdotV = max(dot(N, V), 1e-4);
    vec3 H = normalize(V + L);
    float NdotH = max(dot(N, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);

    // Multiscattering Height-Correlated Cook-Torrance specular + energy-conserving diffuse (Graphics #4)
    float D   = D_GGX(NdotH, roughness);
    float Vis = V_SmithGGXCorrelated(NdotV, NdotL, roughness);
    vec3  F   = F_Schlick(HdotV, F0);

    vec3 spec = (D * Vis) * F * directMsScale;
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic) * diffuseScale;
    vec3 diff = kD * (albedo / PI);

    vec3 color = diff + spec;

    // Clearcoat lobe (CarPaint == 8, GlassFacade == 2, MarbleStorefront == 4, wet surfaces)
    if (coat > 0.01) {
        float Dc   = D_GGX(NdotH, coatRough);
        float Visc = V_SmithGGXCorrelated(NdotV, NdotL, coatRough);
        float Fc   = F_Schlick(HdotV, vec3(0.04)).r * coat;
        float coatSpec = (Dc * Visc) * Fc;
        color = color * (1.0 - Fc * 0.85) + vec3(coatSpec);
    }

    return color * radiance * NdotL + wrapTerm;
}

float sampleCascadePCF(int cascadeIdx, vec3 worldPos, vec3 N, vec3 lightDir, vec2 rotCS) {
    float NdotL = max(dot(N, lightDir), 0.0);
    float normalOffset = (0.04 + float(cascadeIdx) * 0.085) * (1.0 - NdotL * 0.65);
    vec4 lightClip = cascades.lightViewProj[cascadeIdx] * vec4(worldPos + N * normalOffset, 1.0);
    vec3 lightNDC = lightClip.xyz / max(lightClip.w, 1e-5);
    vec2 shadowUV = lightNDC.xy * 0.5 + 0.5;
    float currentDepth = lightNDC.z;

    if (any(lessThan(shadowUV, vec2(0.001))) || any(greaterThan(shadowUV, vec2(0.999))) || currentDepth <= 0.0 || currentDepth >= 1.0) {
        return 1.0;
    }

    vec2 texelSize = 1.0 / vec2(textureSize(uCsmShadowMap, 0).xy);
    float slopeBias = max(0.00060 * (1.0 - NdotL), 0.00018) * (1.0 + float(cascadeIdx) * 0.55);
    float compareZ = clamp(currentDepth - slopeBias, 0.0, 1.0);
    float filterRadius = mix(1.25, 2.25, float(cascadeIdx) / 3.0);

    // 8-tap PCSS blocker-distance softness on Cascade 0-1 (crisp contact shadows, soft tall building penumbras! Graphics #11)
    if (cascadeIdx <= 1) {
        float searchRad = (cascadeIdx == 0) ? 4.2 : 3.0;
        float liftDepth = clamp(compareZ - ((cascadeIdx == 0) ? 0.011 : 0.016), 0.0, 1.0);
        float farUnocc = 0.0;
        for (int b = 0; b < 8; ++b) {
            vec2 o = POISSON_8[b];
            vec2 rot = vec2(o.x * rotCS.x - o.y * rotCS.y, o.x * rotCS.y + o.y * rotCS.x);
            vec2 bUV = clamp(shadowUV + rot * texelSize * searchRad, vec2(0.001), vec2(0.999));
            farUnocc += texture(uCsmShadowMap, vec4(bUV, float(cascadeIdx), liftDepth));
        }
        float farBlockerFrac = 1.0 - (farUnocc * 0.125);
        filterRadius = (cascadeIdx == 0)
            ? mix(0.85, 3.60, farBlockerFrac)
            : mix(1.10, 3.00, farBlockerFrac);
    }

    // 5 rotated hardware 2x2 PCF taps (20 depth comparisons total, TAA-converged! Graphics #1, GPU #H8)
    float lit = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec2 o = POISSON_5[i];
        vec2 rotated = vec2(o.x * rotCS.x - o.y * rotCS.y, o.x * rotCS.y + o.y * rotCS.x);
        vec2 sUV = clamp(shadowUV + rotated * texelSize * filterRadius, vec2(0.001), vec2(0.999));
        lit += texture(uCsmShadowMap, vec4(sUV, float(cascadeIdx), compareZ));
    }
    return lit * 0.2;
}

float sampleCSM(vec3 worldPos, vec3 N, vec3 lightDir, float viewDepth) {
    if (scene.featureFlags0.y < 0.5) {
        return 1.0;
    }

    vec4 splits = cascades.splitDepths;
    if (viewDepth > splits.w) {
        return 1.0;
    }

    int cIdx = 3;
    if (viewDepth < splits.x) cIdx = 0;
    else if (viewDepth < splits.y) cIdx = 1;
    else if (viewDepth < splits.z) cIdx = 2;

    // Spatiotemporal blue-noise rotation + stochastic cascade dithering (eliminates 2x border cost, TAA-converged!)
    vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 17.0, float(scene.frameIndex % 64u) * 31.0))
              / vec2(textureSize(uBlueNoise, 0));
    vec2 bn = texture(uBlueNoise, bnUV).rg;
    float angle = bn.x * (2.0 * PI);
    vec2 rotCS = vec2(cos(angle), sin(angle));

    if (cIdx < 3) {
        float cEnd = (cIdx == 0) ? splits.x : ((cIdx == 1) ? splits.y : splits.z);
        float cStart = (cIdx == 0) ? 0.0 : ((cIdx == 1) ? splits.x : splits.y);
        float blendZone = max((cEnd - cStart) * 0.16, 1.5);
        float blendT = smoothstep(cEnd - blendZone, cEnd, viewDepth);
        if (bn.y < blendT) {
            cIdx += 1;
        }
    }

    float shadow = sampleCascadePCF(cIdx, worldPos, N, lightDir, rotCS);

    // Soft fade-out at end of final cascade
    if (cIdx == 3) {
        float farFade = smoothstep(splits.w * 0.85, splits.w, viewDepth);
        shadow = mix(shadow, 1.0, farFade);
    }

    return shadow;
}

void main() {
    float depth = texture(uDepthTex, vUV).r;
    if (depth >= 0.9999) {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec4 gAlbedo = texture(uGBufAlbedo, vUV);
    vec4 gNormR  = texture(uGBufNormal, vUV);
    vec4 gMat    = texture(uGBufMaterial, vUV);

    vec3 albedo     = gAlbedo.rgb;
    float matAO     = gAlbedo.a;
    vec3 N          = normalize(gNormR.xyz);
    float roughness = clamp(gNormR.a, 0.04, 0.98);
    float metallic  = clamp(gMat.r, 0.0, 1.0);
    float emissive  = gMat.g * 12.0; // Matches gbuffer.frag packing (emissive / 12.0)
    int matType     = int(round(gMat.b * 16.0));

    // MaterialType-specific BRDF traits:
    // 2=GlassFacade, 3=BrickFacade, 4=MarbleStorefront, 6=Foliage, 7=FabricSkin, 8=CarPaint, 10=EmissiveNeon, 12=Fur
    bool  isFur     = (matType == 12);
    float furAmount = isFur ? clamp(gMat.a, 0.28, 1.0) : 0.0;
    float wrapSSS   = (matType == 7) ? gMat.a * 1.25 : 0.0;
    float coat      = (matType == 7 || isFur) ? 0.0 : gMat.a;
    float coatRough = (matType == 8) ? 0.055 : ((matType == 2 || matType == 4) ? 0.065 : 0.075);

    bool isInteriorWindow = (matType == 2 || matType == 3 || matType == 4) && (roughness < 0.14) && (coat > 0.65);
    float diffuseScale = isInteriorWindow ? 0.18 : 1.0;

    vec3 worldPos = reconstructWorldPos(vUV, depth);
    vec3 camPos   = scene.cameraPosTime.xyz;
    vec3 V        = normalize(camPos - worldPos);
    float viewDepth = linearizeDepth(depth);
    float NdotV   = max(dot(N, V), 1e-4);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    // Turquin / Kulla-Conty Multiscattering GGX Energy Compensation (Graphics #4)
    vec2 envBRDF = approxEnvBRDF(roughness, NdotV);
    vec3 FssEss  = F0 * envBRDF.x + envBRDF.y;
    float Ess    = envBRDF.x + envBRDF.y;
    float Ems    = max(1.0 - Ess, 0.0);
    vec3 Favg    = F0 + (1.0 - F0) * (1.0 / 21.0);
    vec3 Fms     = FssEss * Favg / max(vec3(1.0) - Ems * Favg, vec3(1e-4));
    vec3 specIBLWeight = FssEss + Fms * Ems;
    vec3 directMsScale = vec3(1.0) + F0 * (1.0 / max(Ess, 0.05) - 1.0);

    // VBAO + Bent Normal + Chan Micro-Shadowing (Graphics #15)
    float ssao = 1.0;
    vec3 bentN = N;
    if (scene.featureFlags0.w > 0.5) {
        vec4 vbao = texture(uSsaoTex, vUV);
        ssao = clamp(vbao.r, 0.0, 1.0);
        float bnLen = length(vbao.gba);
        if (bnLen > 0.1) {
            bentN = normalize(mix(N, vbao.gba / bnLen, 0.65));
        }
    }

    // 1. Direct Sun / Moon lighting with Hardware-PCF 4-Cascade Shadow Maps (Day Sun & Night Moon! Graphics #7)
    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunIntensity = scene.sunDirIntensity.w;
    vec3 sunColor = scene.sunColorTimeOfDay.rgb;
    float sunUp = smoothstep(-0.08, 0.12, sunDir.y);

    vec3 moonDir = normalize(vec3(-sunDir.x, max(-sunDir.y, 0.32), -sunDir.z));
    vec3 activeShadowDir = normalize(scene.activeShadowDirTime.xyz);
    bool csmIsSun = (dot(activeShadowDir, sunDir) > 0.5);
    float csmVis = sampleCSM(worldPos, N, activeShadowDir, viewDepth);

    float sunVisibility  = (csmIsSun ? csmVis : 1.0) * sampleCloudShadow(worldPos, sunDir);
    float moonVisibility = (!csmIsSun ? csmVis : 1.0) * sampleCloudShadow(worldPos, moonDir);

    // Chan micro-shadowing for contact crevice grounding
    float microShadowSun  = clamp(max(dot(N, sunDir),  0.0) + 2.0 * ssao * ssao - 1.0, 0.0, 1.0);
    float microShadowMoon = clamp(max(dot(N, moonDir), 0.0) + 2.0 * ssao * ssao - 1.0, 0.0, 1.0);

    vec3 directSun = (isFur
        ? evaluateFurDirectPBR(N, V, sunDir, albedo, roughness, furAmount, sunColor * sunIntensity * sunUp)
        : evaluateDirectPBR(
            N, V, sunDir, albedo, roughness, metallic, coat, coatRough, diffuseScale, wrapSSS, F0, directMsScale,
            sunColor * sunIntensity * sunUp
        )) * (sunVisibility * microShadowSun);

    // View-dependent backlit subsurface translucency on Foliage (matType == 6, Graphics #18)
    if (matType == 6 && sunUp > 0.02) {
        vec3 transDir = normalize(sunDir + N * 0.45);
        float backDot = clamp(dot(V, -transDir), 0.0, 1.0);
        float backPhase = backDot * backDot * backDot;
        float rimWrap = 0.22 + 0.78 * backPhase;
        directSun += albedo * vec3(1.15, 1.32, 0.55) * (sunColor * sunIntensity * sunUp * sunVisibility * rimWrap * 0.42);
    }

    vec3 moonRad = vec3(0.18, 0.24, 0.38) * (1.0 - sunUp) * 0.42;
    vec3 directMoon = (isFur
        ? evaluateFurDirectPBR(N, V, moonDir, albedo, roughness, furAmount, moonRad)
        : evaluateDirectPBR(
            N, V, moonDir, albedo, roughness, metallic, coat, coatRough, diffuseScale, wrapSSS, F0, directMsScale,
            moonRad
        )) * (moonVisibility * microShadowMoon);

    // 2. Dynamic Lights (headlights, flashing police sirens, streetlamps, muzzle flashes, explosions)
    vec3 directDynamic = vec3(0.0);
    uint count = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
    for (uint i = 0u; i < count; ++i) {
        GpuDynamicLight L = lights[i];
        vec3 toLight = L.posRadius.xyz - worldPos;
        float distSq = dot(toLight, toLight);
        float radius = max(L.posRadius.w, 0.5);
        float radSq = radius * radius;
        if (distSq >= radSq) continue;

        float dist = sqrt(max(distSq, 1e-4));
        vec3 lDir = toLight / dist;

        // Physically inverse-square falloff with smooth Karis radius window
        float distRatio = distSq / radSq;
        float window = clamp(1.0 - distRatio * distRatio, 0.0, 1.0);
        window *= window;
        float atten = window / (distSq + 1.0);

        // Spotlight cone attenuation when cosHalfAngle > -0.9
        float cosHalf = L.dirCone.w;
        if (cosHalf > -0.9) {
            vec3 spotDir = normalize(L.dirCone.xyz);
            float theta = dot(-lDir, spotDir);
            float outerCos = cosHalf;
            float innerCos = mix(cosHalf, 1.0, 0.35);
            atten *= smoothstep(outerCos, innerCos, theta);
        }

        if (atten > 1e-4) {
            vec3 rad = L.colorIntensity.rgb * (L.colorIntensity.w * atten);
            directDynamic += isFur
                ? evaluateFurDirectPBR(N, V, lDir, albedo, roughness, furAmount, rad)
                : evaluateDirectPBR(
                    N, V, lDir, albedo, roughness, metallic, coat, coatRough, diffuseScale, wrapSSS, F0, directMsScale, rad
                );
        }
    }

    // 3. Indirect Lighting: Bent-Normal Dynamic 3D SH GI + Multi-Bounce AO + Multiscattering Specular IBL
    float ao = clamp(matAO * ssao, 0.05, 1.0);
    vec3 multiBounceAO = ao * (albedo * (1.0 - ao) * 0.45 + vec3(1.0));

    vec3 giIrradiance;
    if (scene.featureFlags0.x > 0.5) {
        giIrradiance = sampleDynamicGI(worldPos, bentN);
    } else {
        float hemi = bentN.y * 0.5 + 0.5;
        giIrradiance = mix(scene.skyHorizonColor.rgb * 0.14, scene.skyZenithColor.rgb * 0.22, hemi);
    }
    // Brief cool-white storm lightning ambient bounce across the city
    giIrradiance += vec3(0.45, 0.55, 0.85) * (scene.weatherParams.w * (0.45 + 0.55 * max(bentN.y, 0.0)) * 0.95);

    vec3 kD_ibl = max(vec3(1.0) - specIBLWeight, vec3(0.0)) * (1.0 - metallic) * diffuseScale;
    vec3 indirectDiffuse = kD_ibl * albedo * giIrradiance * multiBounceAO;

    // Split-Sum Multiscattering GGX Prefiltered Specular IBL (ZERO double-Fresnel! Graphics #4)
    vec3 R = reflect(-V, N);
    vec3 R_parallax = parallaxCorrectCubeDir(worldPos, R);
    float maxEnvMip = max(scene.probeBoxMin.w, 5.0);
    vec3 prefilteredEnv = textureLod(uEnvProbeCube, R_parallax, roughness * maxEnvMip).rgb;
    float specAO = clamp(pow(NdotV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
    vec3 indirectSpec = prefilteredEnv * specIBLWeight * specAO * (isFur ? 0.42 : 1.0);

    // Soft Ambient Grazing Fur Sheen IBL (gives furry coats a velvety luminous edge even in shade & moonlight!)
    if (isFur) {
        float rimEnv = pow(clamp(1.0 - NdotV, 0.0, 1.0), 2.35) * furAmount;
        vec3 furSheenTint = mix(albedo * 1.25 + vec3(0.06), vec3(1.0), 0.32);
        indirectSpec += furSheenTint * giIrradiance * (rimEnv * 0.58) * multiBounceAO;
    }

    // Clearcoat IBL reflection (automotive CarPaint == 8, glossy architectural glass & marble)
    if (coat > 0.01) {
        float Fc_ibl = F_SchlickRoughness(NdotV, vec3(0.04), coatRough).r * coat;
        vec3 coatEnv = textureLod(uEnvProbeCube, R_parallax, coatRough * maxEnvMip).rgb;
        indirectSpec = indirectSpec * (1.0 - Fc_ibl * 0.75) + coatEnv * Fc_ibl * specAO;
    }

    // 4. High Dynamic Range Emissive contribution
    float emissiveBoost = (matType == 10) ? 1.45 : (isInteriorWindow ? 1.15 : 1.0);
    vec3 emissiveCol = albedo * (emissive * emissiveBoost);

    vec3 totalHDR = directSun + directMoon + directDynamic + indirectDiffuse + indirectSpec + emissiveCol;
    outColor = vec4(max(totalHDR, vec3(0.0)), 1.0);
}
