#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// ============================================================================
// PASS 7: Full-Res Sky, Bilateral Cloud Upsample, SSR Composite,
//         3D Drifting Volumetric Coastal Fog, Light Halos & CSM God Rays
// ============================================================================
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D uGBufAlbedo;
layout(set = 1, binding = 1) uniform sampler2D uGBufNormal;
layout(set = 1, binding = 2) uniform sampler2D uGBufMaterial;
layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 5) uniform sampler2DArray uCsmShadowMap;
layout(set = 1, binding = 7) uniform sampler2D uCloudTex;       // Half-res temporal SIGGRAPH volumetric clouds!
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;
layout(set = 1, binding = 9) uniform sampler2D uSsrTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

float hash31(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

float noise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i + vec3(0, 0, 0));
    float n100 = hash31(i + vec3(1, 0, 0));
    float n010 = hash31(i + vec3(0, 1, 0));
    float n110 = hash31(i + vec3(1, 1, 0));
    float n001 = hash31(i + vec3(0, 0, 1));
    float n101 = hash31(i + vec3(1, 0, 1));
    float n011 = hash31(i + vec3(0, 1, 1));
    float n111 = hash31(i + vec3(1, 1, 1));
    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    float nxy0 = mix(nx00, nx10, f.y);
    float nxy1 = mix(nx01, nx11, f.y);
    return mix(nxy0, nxy1, f.z);
}

float henyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0 - g2) / max(4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5), 1e-4);
}

// Fast single-tap CSM lookup for volumetric sun shafts (god rays)
float sampleShadowFast(vec3 worldPos, float viewDist) {
    if (scene.featureFlags0.y < 0.5) return 1.0;

    vec4 splits = cascades.splitDepths;
    int cIdx = 3;
    if (viewDist < splits.x) cIdx = 0;
    else if (viewDist < splits.y) cIdx = 1;
    else if (viewDist < splits.z) cIdx = 2;

    if (viewDist > splits.w) return 1.0;

    vec4 lightClip = cascades.lightViewProj[cIdx] * vec4(worldPos, 1.0);
    vec3 lightNDC = lightClip.xyz / max(lightClip.w, 1e-5);
    vec2 shadowUV = lightNDC.xy * 0.5 + 0.5;
    if (any(lessThan(shadowUV, vec2(0.002))) || any(greaterThan(shadowUV, vec2(0.998))) || lightNDC.z <= 0.0 || lightNDC.z >= 1.0) {
        return 1.0;
    }
    float mapDepth = texture(uCsmShadowMap, vec3(shadowUV, float(cIdx))).r;
    return (lightNDC.z - 0.0012 <= mapDepth) ? 1.0 : 0.0;
}

vec3 evalStarfield(vec3 dir, float nightFactor, float time) {
    if (nightFactor < 0.05 || dir.y < 0.02) return vec3(0.0);
    vec3 cell = floor(dir * 260.0);
    float h = hash31(cell);
    float star = smoothstep(0.9965, 0.9998, h);
    float twinkle = 0.65 + 0.35 * sin(time * (2.5 + fract(h * 73.1) * 4.0) + h * 100.0);
    vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.90, 0.72), fract(h * 19.3));
    return tint * (star * twinkle * nightFactor * smoothstep(0.02, 0.25, dir.y) * 1.6);
}

// Bilateral Sky-Aware Upsampling of Half-Res Temporal Volumetric Clouds (zero skyscraper edge halos!)
vec4 sampleUpsampledClouds(vec2 uv) {
    vec2 cloudSize = vec2(textureSize(uCloudTex, 0));
    vec2 texel = 1.0 / max(cloudSize, vec2(1.0));
    vec2 f = fract(uv * cloudSize - 0.5);
    vec2 baseUV = (floor(uv * cloudSize - 0.5) + 0.5) * texel;

    const vec2 offs[4] = vec2[4](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 1));
    float bW[4] = float[4](
        (1.0 - f.x) * (1.0 - f.y),
        f.x         * (1.0 - f.y),
        (1.0 - f.x) * f.y,
        f.x         * f.y
    );

    vec4 accum = vec4(0.0);
    float wSum = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 sUV = clamp(baseUV + offs[i] * texel, vec2(0.001), vec2(0.999));
        vec4 c = textureLod(uCloudTex, sUV, 0.0);
        // Only reject zeroed occluded neighbor texels if valid cloud neighbors exist
        float dCheck = textureLod(uDepthTex, sUV, 0.0).r;
        float skyW = (dCheck >= 0.9995 || c.a < 0.999 || dot(c.rgb, c.rgb) > 1e-6) ? 1.0 : 0.05;
        float w = bW[i] * skyW;
        accum += c * w;
        wSum += w;
    }
    return (wSum > 1e-4) ? (accum / wSum) : textureLod(uCloudTex, uv, 0.0);
}

void main() {
    float depth = texture(uDepthTex, vUV).r;
    vec3 camPos = scene.cameraPosTime.xyz;
    float time = scene.cameraPosTime.w;

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunInt = scene.sunDirIntensity.w;
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    float tod = scene.sunColorTimeOfDay.w;
    vec3 zenithCol = scene.skyZenithColor.rgb;
    vec3 horizonCol = scene.skyHorizonColor.rgb;

    float rainInt        = clamp(scene.weatherParams.x, 0.0, 1.0);
    float fogWeather     = clamp(scene.weatherParams.z, 0.0, 1.0);
    float lightningFlash = clamp(scene.weatherParams.w, 0.0, 1.0);

    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);
    float nightFactor = clamp(max(smoothstep(17.5, 20.2, tod), 1.0 - smoothstep(4.5, 7.0, tod)), 0.0, 1.0);

    // Blue-noise jitter for god rays & 3D fog banks
    vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 13.0, float(scene.frameIndex % 64u) * 29.0)) / vec2(textureSize(uBlueNoise, 0));
    float jitter = texture(uBlueNoise, bnUV).r;

    vec3 rayTarget = reconstructWorldPos(vUV, min(depth, 0.9995));
    vec3 rayVec = rayTarget - camPos;
    float dist = (depth >= 0.9999) ? 1800.0 : length(rayVec);
    vec3 rayDir = normalize(rayVec);

    vec3 color = texture(uHdrSceneTex, vUV).rgb;

    if (depth >= 0.9999) {
        // 1. Atmospheric Sky + Twinkling Stars + Moon + High-Res SIGGRAPH Volumetric Clouds
        float stormSkyDim = mix(1.0, 0.48, max(rainInt * 0.85, fogWeather * 0.55));
        vec3 sky = evalAtmosphericSky(rayDir, sunDir, sunCol * max(sunInt * 0.45 * stormSkyDim, 0.12), zenithCol, horizonCol);
        float clearSkyMask = 1.0 - clamp(rainInt * 0.9 + fogWeather * 0.75, 0.0, 0.95);
        sky += evalStarfield(rayDir, nightFactor * clearSkyMask, time);

        // Soft moon disk & lunar halo at night
        vec3 moonDir = normalize(vec3(-sunDir.x, max(-sunDir.y, 0.28), -sunDir.z));
        float moonCos = max(dot(rayDir, moonDir), 0.0);
        float moonDisk = smoothstep(0.99945, 0.99975, moonCos) * 3.5;
        float moonHalo = pow(moonCos, 32.0) * 0.22;
        sky += vec3(0.75, 0.84, 1.0) * (moonDisk + moonHalo) * nightFactor * clearSkyMask;

        // Subtle lightning flash brightening the stormy upper sky
        sky += vec3(0.45, 0.56, 0.82) * (lightningFlash * 0.65);

        if (scene.featureFlags1.z > 0.5) {
            vec4 clouds = sampleUpsampledClouds(vUV);
            sky = sky * clouds.a + clouds.rgb;
        }
        color = sky;
    } else if (scene.featureFlags1.x > 0.5) {
        // 2. Depth/Normal-Aware 5-Tap Bilateral Filtered SSR Composite (energy-conserving Fresnel, ZERO flicker!)
        vec4 gNormR = texture(uGBufNormal, vUV);
        vec4 gMat   = texture(uGBufMaterial, vUV);
        vec3 N = normalize(gNormR.xyz);
        float roughness = clamp(gNormR.a, 0.04, 0.98);
        float metallic  = gMat.r;
        float coat      = gMat.a;
        int matType     = int(round(gMat.b * 16.0));
        float effRough  = mix(roughness, min(roughness, 0.12), coat * 0.85);

        if (effRough < 0.62) {
            vec2 texel = 1.0 / max(scene.jitterResolution.zw, vec2(1.0));
            float centerLinZ = linearizeDepth(depth);
            vec4 ssrCenter = texture(uSsrTex, vUV);
            vec3 ssrSum = ssrCenter.rgb * ssrCenter.a * 2.0;
            float wSum  = 2.0;
            float confSum = ssrCenter.a * 2.0;

            const vec2 offs[4] = vec2[4](
                vec2( 1.5,  1.5),
                vec2(-1.5,  1.5),
                vec2( 1.5, -1.5),
                vec2(-1.5, -1.5)
            );
            for (int k = 0; k < 4; ++k) {
                vec2 sUV = clamp(vUV + offs[k] * texel, vec2(0.001), vec2(0.999));
                float sLinZ = linearizeDepth(texture(uDepthTex, sUV).r);
                vec3 sN = normalize(texture(uGBufNormal, sUV).xyz);
                float dWeight = exp(-abs(sLinZ - centerLinZ) / max(centerLinZ * 0.03, 0.15));
                float nWeight = pow(max(dot(N, sN), 0.0), 8.0);
                float w = dWeight * nWeight;
                vec4 s = texture(uSsrTex, sUV);
                ssrSum  += s.rgb * s.a * w;
                confSum += s.a * w;
                wSum    += w;
            }
            float ssrConf = confSum / max(wSum, 1e-4);
            if (ssrConf > 0.01) {
                vec3 ssrColor = ssrSum / max(confSum, 1e-4);
                vec3 gAlb = texture(uGBufAlbedo, vUV).rgb;
                vec3 V = -rayDir;
                float NdotV = max(dot(N, V), 0.001);
                vec3 F0 = mix(vec3(0.04), gAlb, metallic);
                vec3 F_base = F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(1.0 - NdotV, 5.0);
                float coatF = (0.04 + 0.96 * pow(1.0 - NdotV, 5.0)) * coat;

                // Energy-conserving reflection weight (NEVER double-count F + coatF on architectural glass!)
                bool isWindowGlass = (matType == 2 || matType == 3 || matType == 4) && (metallic < 0.25) && (roughness < 0.16);
                vec3 reflWeight = isWindowGlass
                    ? vec3(clamp(coatF, 0.04, 0.88))
                    : clamp(mix(F_base * (1.0 - roughness), vec3(1.0), coatF * 0.75), vec3(0.0), vec3(0.90));

                vec3 R = reflect(-V, N);
                vec3 R_parallax = parallaxCorrectCubeDir(rayTarget, R);
                float maxEnvMip = max(scene.probeBoxMin.w, 5.0);
                vec3 probeRefl = textureLod(uEnvProbeCube, R_parallax, effRough * maxEnvMip).rgb;
                color = max(color + (ssrColor - probeRefl) * reflWeight * ssrConf, vec3(0.0));
            }
        }
    }

    // 3. Volumetric Height Fog, 3D Drifting Coastal Mist Banks, Dynamic Light Halos & CSM God Rays
    if (scene.featureFlags1.w > 0.5) {
        float fogDensity = max(scene.skyHorizonColor.w, 0.00015);
        float maxFogDist = min(dist, 980.0);

        // Exponential height fog integrated along view ray (deeper vertical blanket during Foggy & Rainy weather!)
        float hStart = max(camPos.y, 0.0);
        float hEnd   = max(camPos.y + rayDir.y * maxFogDist, 0.0);
        float heightFalloff = mix(0.018, 0.0085, max(fogWeather, rainInt * 0.75));
        float avgHeightFactor = 0.5 * (exp(-hStart * heightFalloff) + exp(-hEnd * heightFalloff));

        // 3D Drifting Marine Fog Banks when Foggy or Rainy (animated volumetric wisps rolling through streets!)
        float bankMod = 1.0;
        if (fogWeather > 0.05 || rainInt > 0.1) {
            vec3 midP = camPos + rayDir * min(maxFogDist * 0.48, 140.0);
            vec3 drift = vec3(scene.weatherWind.x, 0.0, scene.weatherWind.y) * (time * 0.55);
            float nBankA = noise3D((midP + drift) * vec3(0.014, 0.032, 0.014));
            float nBankB = noise3D((midP - drift * 0.6) * vec3(0.035, 0.06, 0.035));
            float wisp = nBankA * 0.65 + nBankB * 0.35;
            float bankAmp = max(fogWeather * 0.55, rainInt * 0.35);
            bankMod = mix(1.0 - bankAmp * 0.45, 1.0 + bankAmp * 0.75, wisp);
        }

        float fogFactor = 1.0 - exp(-maxFogDist * fogDensity * avgHeightFactor * 1.18 * bankMod);
        if (depth >= 0.9999) {
            // In heavy Foggy weather, mist softly veils the lower sky & distant cloud bases
            float skyVert = mix(0.18, 0.52, fogWeather);
            float skyCap  = mix(0.65, 0.94, max(fogWeather, rainInt * 0.55));
            fogFactor *= (1.0 - smoothstep(0.0, skyVert, rayDir.y)) * skyCap;
        }
        fogFactor = clamp(fogFactor, 0.0, mix(0.92, 0.985, fogWeather));

        float sunCos = max(dot(rayDir, sunDir), 0.0);
        float miePhase = henyeyGreenstein(sunCos, mix(0.68, 0.48, fogWeather));
        vec3 fogColor = mix(horizonCol, zenithCol * 0.78, clamp(rayDir.y * 1.8, 0.0, 1.0));
        fogColor += sunCol * (sunInt * sunUp * pow(sunCos, 6.0) * mix(0.35, 0.16, max(fogWeather, rainInt)));
        fogColor += vec3(0.32, 0.40, 0.58) * (lightningFlash * 0.45);

        color = mix(color, fogColor, fogFactor);

        // Volumetric Dynamic Light Scattering in Fog & Rain:
        //  - Point lights (streetlamps/sirens): smooth spherical atmospheric mist halo
        //  - Spotlights (car headlights): TRUE straight 3D ray-marched volumetric light cones (zero bending!)
        float mistScatter = clamp(fogWeather * 0.85 + rainInt * 0.65, 0.0, 1.0);
        if (mistScatter > 0.05) {
            vec3 lightFogAccum = vec3(0.0);
            uint lCount = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
            for (uint i = 0u; i < lCount; ++i) {
                GpuDynamicLight L = lights[i];
                float rad = max(L.posRadius.w, 4.0);

                if (L.dirCone.w > -0.9) {
                    // True 3D Ray-Marched Straight Volumetric Spotlight Cone (Car Headlights)
                    vec3 spotDir = normalize(L.dirCone.xyz);
                    float beamLen = min(rad * 0.72, 34.0);
                    vec3 boundCenter = L.posRadius.xyz + spotDir * (beamLen * 0.50);
                    float boundR = beamLen * 0.56;

                    vec3 oc = camPos - boundCenter;
                    float b = dot(oc, rayDir);
                    float c = dot(oc, oc) - boundR * boundR;
                    float disc = b * b - c;
                    if (disc <= 0.0) continue;

                    float sDisc = sqrt(disc);
                    float tMin = max(-b - sDisc, 0.4);
                    float tMax = min(-b + sDisc, dist);
                    if (tMax <= tMin + 0.05) continue;

                    const int SPOT_STEPS = 8;
                    float dt = (tMax - tMin) / float(SPOT_STEPS);
                    float outerCos = L.dirCone.w;
                    float innerCos = mix(outerCos, 1.0, 0.42);
                    float beamAccum = 0.0;

                    for (int s = 0; s < SPOT_STEPS; ++s) {
                        float t = tMin + (float(s) + jitter) * dt;
                        vec3 p = camPos + rayDir * t;
                        vec3 fromL = p - L.posRadius.xyz;
                        float d = length(fromL);
                        if (d < 0.25 || d > beamLen) continue;

                        vec3 dirFromL = fromL / d;
                        float cosAng = dot(dirFromL, spotDir);
                        if (cosAng <= outerCos) continue;

                        float cone = smoothstep(outerCos, innerCos, cosAng);
                        cone *= cone;
                        float distNorm = d / beamLen;
                        float radialFade = (1.0 - distNorm) * (1.0 - distNorm);
                        float invSq = 1.0 / (1.0 + d * d * 0.055);
                        // Gentle forward/side Mie scattering in mist (smooth, never blows out head-on)
                        float phase = 0.45 + 0.55 * clamp(henyeyGreenstein(dot(rayDir, dirFromL), 0.32) * 3.0, 0.0, 1.6);
                        beamAccum += cone * radialFade * invSq * phase * dt;
                    }

                    float camDistFade = exp(-tMin * 0.012);
                    lightFogAccum += L.colorIntensity.rgb * (L.colorIntensity.w * beamAccum * camDistFade * 0.012);
                } else {
                    // Point Lights (Streetlamps & Flashing Police Sirens): clean spherical mist halo
                    vec3 toL = L.posRadius.xyz - camPos;
                    float projT = dot(toL, rayDir);
                    if (projT <= 0.5 || projT >= dist + 2.0) continue;
                    vec3 closest = camPos + rayDir * projT;
                    vec3 dVec = closest - L.posRadius.xyz;
                    float d2 = dot(dVec, dVec);
                    float pRad = rad * 0.65;
                    if (d2 >= pRad * pRad) continue;
                    float falloff = exp(-sqrt(d2) / (pRad * 0.30)) * (1.0 - d2 / (pRad * pRad));
                    float distFade = exp(-projT * 0.010);
                    lightFogAccum += L.colorIntensity.rgb * (L.colorIntensity.w * falloff * distFade * 0.011);
                }
            }
            color += lightFogAccum * mistScatter;
        }

        // 12-step CSM Volumetric Sun Shafts (God Rays) slicing between skyscrapers
        float shaftFade = 1.0 - rainInt * 0.72;
        if (sunUp > 0.02 && shaftFade > 0.05) {
            const int SHAFT_STEPS = 12;
            float marchDist = min(dist, 165.0);
            float stepLen = marchDist / float(SHAFT_STEPS);
            float shaftAccum = 0.0;

            for (int i = 0; i < SHAFT_STEPS; ++i) {
                float t = (float(i) + jitter) * stepLen;
                vec3 samplePos = camPos + rayDir * t;
                float lit = sampleShadowFast(samplePos, t);
                float hAtten = exp(-max(samplePos.y, 0.0) * 0.014);
                shaftAccum += lit * hAtten;
            }

            shaftAccum /= float(SHAFT_STEPS);
            float shaftStrength = shaftAccum * (marchDist / 165.0) * clamp(miePhase * 1.45 + 0.08, 0.0, 2.2);
            color += sunCol * (sunInt * sunUp * min(fogDensity, 0.0045) * 42.0 * shaftStrength * shaftFade);
        }
    }

    outColor = vec4(max(color, vec3(0.0)), 1.0);
}
