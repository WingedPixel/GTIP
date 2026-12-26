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
layout(set = 1, binding = 5) uniform sampler2DArray uCsmShadowMap;
layout(set = 1, binding = 6) uniform sampler2D uSsaoTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

// 9-tap Poisson disk for smooth rotated PCF CSM shadows
const vec2 POISSON_9[9] = vec2[](
    vec2( 0.0000,  0.0000),
    vec2( 0.5284,  0.1942),
    vec2(-0.4912,  0.3418),
    vec2( 0.1421, -0.5873),
    vec2(-0.2736, -0.4519),
    vec2( 0.8412, -0.3184),
    vec2(-0.8124, -0.1846),
    vec2( 0.2917,  0.8642),
    vec2(-0.2145,  0.8813)
);

// Cook-Torrance PBR helpers
float D_GGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

float G_SchlickGGX(float NdotX, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    return NdotX / max(NdotX * (1.0 - k) + k, 1e-5);
}

float G_Smith(float NdotV, float NdotL, float roughness) {
    return G_SchlickGGX(NdotV, roughness) * G_SchlickGGX(NdotL, roughness);
}

vec3 F_Schlick(float cosTheta, vec3 F0) {
    float f = pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
    return F0 + (1.0 - F0) * f;
}

vec3 F_SchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    float f = pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * f;
}

// Analytical Karis/Lazarov EnvBRDF approximation for split-sum specular IBL
vec2 approxEnvBRDF(float roughness, float NdotV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.040);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

vec3 evaluateDirectPBR(
    vec3 N, vec3 V, vec3 L,
    vec3 albedo, float roughness, float metallic, float coat, float coatRough,
    float diffuseScale, float wrapSSS,
    vec3 F0, vec3 radiance
) {
    float rawNdotL = dot(N, L);
    float NdotL = max(rawNdotL, 0.0);

    // Subtle wrap/subsurface scatter for FabricSkin (matType == 7) even near terminator
    vec3 wrapTerm = vec3(0.0);
    if (wrapSSS > 0.01) {
        float w = wrapSSS * 0.75;
        float wrapNdotL = clamp((rawNdotL + w) / ((1.0 + w) * (1.0 + w)), 0.0, 1.0);
        float scatterBand = max(wrapNdotL - NdotL, 0.0);
        wrapTerm = (albedo / PI) * vec3(1.05, 0.86, 0.76) * (scatterBand * 0.65) * radiance;
    }

    if (NdotL <= 1e-4) return wrapTerm;

    float NdotV = max(dot(N, V), 1e-4);
    vec3 H = normalize(V + L);
    float NdotH = max(dot(N, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);

    // Base Cook-Torrance specular + energy-conserving diffuse
    float D = D_GGX(NdotH, roughness);
    float G = G_Smith(NdotV, NdotL, roughness);
    vec3  F = F_Schlick(HdotV, F0);

    vec3 spec = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-4);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic) * diffuseScale;
    vec3 diff = kD * (albedo / PI);

    vec3 color = diff + spec;

    // Clearcoat lobe (CarPaint == 8, GlassFacade == 2, MarbleStorefront == 4, wet surfaces)
    if (coat > 0.01) {
        float Dc = D_GGX(NdotH, coatRough);
        float Gc = G_Smith(NdotV, NdotL, coatRough);
        float Fc = F_Schlick(HdotV, vec3(0.04)).r * coat;
        float coatSpec = (Dc * Gc * Fc) / max(4.0 * NdotV * NdotL, 1e-4);
        color = color * (1.0 - Fc * 0.85) + vec3(coatSpec);
    }

    return color * radiance * NdotL + wrapTerm;
}

float sampleCascadePCF(int cascadeIdx, vec3 worldPos, vec3 N, vec3 sunDir, vec2 rotCS) {
    float normalOffset = (0.04 + float(cascadeIdx) * 0.085) * (1.0 - max(dot(N, sunDir), 0.0) * 0.65);
    vec4 lightClip = cascades.lightViewProj[cascadeIdx] * vec4(worldPos + N * normalOffset, 1.0);
    vec3 lightNDC = lightClip.xyz / max(lightClip.w, 1e-5);
    vec2 shadowUV = lightNDC.xy * 0.5 + 0.5;
    float currentDepth = lightNDC.z;

    if (any(lessThan(shadowUV, vec2(0.001))) || any(greaterThan(shadowUV, vec2(0.999))) || currentDepth <= 0.0 || currentDepth >= 1.0) {
        return 1.0;
    }

    vec2 texelSize = 1.0 / vec2(textureSize(uCsmShadowMap, 0).xy);
    float filterRadius = mix(1.35, 2.35, float(cascadeIdx) / 3.0);
    float slopeBias = max(0.00065 * (1.0 - max(dot(N, sunDir), 0.0)), 0.00022) * (1.0 + float(cascadeIdx) * 0.55);

    float lit = 0.0;
    for (int i = 0; i < 9; ++i) {
        vec2 o = POISSON_9[i];
        vec2 rotated = vec2(o.x * rotCS.x - o.y * rotCS.y, o.x * rotCS.y + o.y * rotCS.x);
        vec2 sUV = clamp(shadowUV + rotated * texelSize * filterRadius, vec2(0.001), vec2(0.999));
        float mapDepth = texture(uCsmShadowMap, vec3(sUV, float(cascadeIdx))).r;
        lit += (currentDepth - slopeBias <= mapDepth) ? 1.0 : 0.0;
    }
    return lit * (1.0 / 9.0);
}

float sampleCSM(vec3 worldPos, vec3 N, vec3 sunDir, float viewDepth) {
    if (scene.featureFlags0.y < 0.5) {
        return 1.0;
    }

    vec4 splits = cascades.splitDepths;
    int cIdx = 3;
    if (viewDepth < splits.x) cIdx = 0;
    else if (viewDepth < splits.y) cIdx = 1;
    else if (viewDepth < splits.z) cIdx = 2;

    if (viewDepth > splits.w) {
        return 1.0;
    }

    // Per-pixel blue-noise rotation for Poisson PCF
    vec2 bnUV = gl_FragCoord.xy / vec2(textureSize(uBlueNoise, 0));
    float angle = texture(uBlueNoise, bnUV).r * (2.0 * PI);
    vec2 rotCS = vec2(cos(angle), sin(angle));

    float shadow = sampleCascadePCF(cIdx, worldPos, N, sunDir, rotCS);

    // Smooth cascade border blend into next cascade to eliminate visible split lines
    if (cIdx < 3) {
        float cEnd = (cIdx == 0) ? splits.x : ((cIdx == 1) ? splits.y : splits.z);
        float cStart = (cIdx == 0) ? 0.0 : ((cIdx == 1) ? splits.x : splits.y);
        float blendZone = max((cEnd - cStart) * 0.15, 1.5);
        float blendT = smoothstep(cEnd - blendZone, cEnd, viewDepth);
        if (blendT > 0.001) {
            float nextShadow = sampleCascadePCF(cIdx + 1, worldPos, N, sunDir, rotCS);
            shadow = mix(shadow, nextShadow, blendT);
        }
    } else {
        // Soft fade-out at end of final cascade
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
    // 2=GlassFacade, 3=BrickFacade, 4=MarbleStorefront, 7=FabricSkin, 8=CarPaint, 10=EmissiveNeon
    float wrapSSS = (matType == 7) ? gMat.a * 1.25 : 0.0;
    float coat    = (matType == 7) ? 0.0 : gMat.a;
    float coatRough = (matType == 8) ? 0.055 : ((matType == 2 || matType == 4) ? 0.065 : 0.075);

    // Exterior window panes on GlassFacade / BrickFacade / MarbleStorefront reflect sky/city
    // while transmitting the 3D parallax interior radiance cleanly without sun-diffuse washout
    bool isInteriorWindow = (matType == 2 || matType == 3 || matType == 4) && (roughness < 0.14) && (coat > 0.65);
    float diffuseScale = isInteriorWindow ? 0.18 : 1.0;

    vec3 worldPos = reconstructWorldPos(vUV, depth);
    vec3 camPos   = scene.cameraPosTime.xyz;
    vec3 V        = normalize(camPos - worldPos);
    float viewDepth = linearizeDepth(depth);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    // 1. Direct Sun / Moon lighting with 4096x4 SDSM 4-Cascade Shadow Maps
    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunIntensity = scene.sunDirIntensity.w;
    vec3 sunColor = scene.sunColorTimeOfDay.rgb;

    float sunVisibility = sampleCSM(worldPos, N, sunDir, viewDepth) * sampleCloudShadow(worldPos, sunDir);

    // Gentle moonlit directional fill when sun is below horizon
    float sunUp = smoothstep(-0.08, 0.12, sunDir.y);
    vec3 directSun = evaluateDirectPBR(
        N, V, sunDir, albedo, roughness, metallic, coat, coatRough, diffuseScale, wrapSSS, F0,
        sunColor * sunIntensity * sunUp
    ) * sunVisibility;

    vec3 moonDir = normalize(vec3(-sunDir.x, max(-sunDir.y, 0.32), -sunDir.z));
    vec3 moonRad = vec3(0.18, 0.24, 0.38) * (1.0 - sunUp) * 0.42;
    vec3 directMoon = evaluateDirectPBR(
        N, V, moonDir, albedo, roughness, metallic, coat, coatRough, diffuseScale, wrapSSS, F0,
        moonRad
    );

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
            directDynamic += evaluateDirectPBR(
                N, V, lDir, albedo, roughness, metallic, coat, coatRough, diffuseScale, wrapSSS, F0, rad
            );
        }
    }

    // 3. Indirect Lighting: Dynamic 3D SH GI + GTAO + Dynamic Reflection Probe Specular IBL
    float ssao = (scene.featureFlags0.w > 0.5) ? texture(uSsaoTex, vUV).r : 1.0;
    float ao = clamp(matAO * ssao, 0.05, 1.0);
    // Colored multi-bounce AO prevents overly muddy black crevices
    vec3 multiBounceAO = ao * (albedo * (1.0 - ao) * 0.45 + vec3(1.0));

    vec3 giIrradiance;
    if (scene.featureFlags0.x > 0.5) {
        giIrradiance = sampleDynamicGI(worldPos, N);
    } else {
        // Basic flat hemisphere fallback when Dynamic GI is toggled OFF
        float hemi = N.y * 0.5 + 0.5;
        giIrradiance = mix(scene.skyHorizonColor.rgb * 0.14, scene.skyZenithColor.rgb * 0.22, hemi);
    }
    // Brief cool-white storm lightning ambient bounce across the city
    giIrradiance += vec3(0.45, 0.55, 0.85) * (scene.weatherParams.w * (0.45 + 0.55 * max(N.y, 0.0)) * 0.95);

    float NdotV = max(dot(N, V), 1e-4);
    vec3 F_ibl = F_SchlickRoughness(NdotV, F0, roughness);
    vec3 kD_ibl = (vec3(1.0) - F_ibl) * (1.0 - metallic) * diffuseScale;
    vec3 indirectDiffuse = kD_ibl * albedo * giIrradiance * multiBounceAO;

    // True Split-Sum GGX Prefiltered Specular IBL with Box-Projected Parallax Cubemap Correction!
    vec3 R = reflect(-V, N);
    vec3 R_parallax = parallaxCorrectCubeDir(worldPos, R);
    float maxEnvMip = max(scene.probeBoxMin.w, 5.0);
    vec3 prefilteredEnv = textureLod(uEnvProbeCube, R_parallax, roughness * maxEnvMip).rgb;
    vec2 envBRDF = approxEnvBRDF(roughness, NdotV);
    float specAO = clamp(pow(NdotV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
    vec3 indirectSpec = prefilteredEnv * (F_ibl * envBRDF.x + envBRDF.y) * specAO;

    // Clearcoat IBL reflection (automotive CarPaint == 8, glossy architectural glass & marble)
    if (coat > 0.01) {
        float Fc_ibl = F_SchlickRoughness(NdotV, vec3(0.04), coatRough).r * coat;
        vec3 coatEnv = textureLod(uEnvProbeCube, R_parallax, coatRough * maxEnvMip).rgb;
        indirectSpec = indirectSpec * (1.0 - Fc_ibl * 0.75) + coatEnv * Fc_ibl * specAO;
    }

    // 4. High Dynamic Range Emissive contribution
    //    - EmissiveNeon (10): vivid neon signage, traffic signals, headlights, taillights & police lightbars
    //    - Parallax Interior Windows (2, 3, 4): crisp HDR 3D furnished offices, banks & jewelry showcases
    float emissiveBoost = (matType == 10) ? 1.45 : (isInteriorWindow ? 1.15 : 1.0);
    vec3 emissiveCol = albedo * (emissive * emissiveBoost);

    vec3 totalHDR = directSun + directMoon + directDynamic + indirectDiffuse + indirectSpec + emissiveCol;
    outColor = vec4(max(totalHDR, vec3(0.0)), 1.0);
}
