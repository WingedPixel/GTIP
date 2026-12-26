#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec2 vBaseXZ;
layout(location = 2) in vec4 vWaveFoam; // x=waveHeight, y=crestFoam, z=dynWakeFoam, w=camDist
layout(location = 3) in vec4 vCurrClipUnjit;
layout(location = 4) in vec4 vPrevClipUnjit;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outVelocity;

layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;
layout(set = 1, binding = 9) uniform sampler2D uSsrTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

float hash21(vec2 p) {
    p = fract(p * vec2(234.347, 435.345));
    p += dot(p, p + 34.231);
    return fract(p.x * p.y);
}

// Quintic value noise with analytical gradient (zero grid-axis artifacts when rotated!)
vec3 noise2DGrad(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u  = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);

    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));

    float k0 = a;
    float k1 = b - a;
    float k2 = c - a;
    float k3 = a - b - c + d;

    float val = k0 + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    vec2 grad = du * vec2(k1 + k3 * u.y, k2 + k3 * u.x);
    return vec3(val, grad);
}

float noise2D(vec2 p) {
    return noise2DGrad(p).x;
}

// Irrationally rotated multi-octave domain-warped FBM for tile-free ocean foam
float fbmFoam(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    const mat2 rot = mat2(0.7955, 0.6060, -0.6060, 0.7955);
    for (int i = 0; i < 4; ++i) {
        v += a * noise2D(p);
        p = rot * p * 2.073 + vec2(17.31, 9.17);
        a *= 0.49;
    }
    return v;
}

// Lightweight 2-octave animated capillary micro-normals (<1.8m wavelengths, Graphics #21)
vec2 evalCapillaryMicroSlope(vec2 xz, float time, float camDist, float footprint) {
    float microFade = (1.0 - smoothstep(14.0, 58.0, camDist)) * (1.0 - smoothstep(0.05, 0.32, footprint));
    if (microFade < 0.004) return vec2(0.0);

    const mat2 mRot1 = mat2( 0.8746,  0.4848, -0.4848,  0.8746); // 29 deg
    const mat2 mRot2 = mat2(-0.3907,  0.9205, -0.9205, -0.3907); // 113 deg
    vec2 windDrift = scene.weatherWind.xy * (time * 0.12);

    vec3 n1 = noise2DGrad(mRot1 * (xz + windDrift) * 0.85 + vec2(time * 0.52, -time * 0.34));
    vec3 n2 = noise2DGrad(mRot2 * (xz - windDrift * 0.7) * 2.15 + vec2(-time * 0.84, time * 0.63));
    vec2 g1 = transpose(mRot1) * n1.yz;
    vec2 g2 = transpose(mRot2) * n2.yz;
    return (g1 * 0.036 + g2 * 0.024) * microFade;
}

// Animated shallow underwater solar caustics web (opticalDepth < 6m, Graphics #21)
float evalSolarCaustics(vec2 xz, float time) {
    const mat2 rA = mat2(0.82, 0.57, -0.57, 0.82);
    const mat2 rB = mat2(-0.45, 0.89, -0.89, -0.45);
    vec2 pA = rA * xz * 1.15 + vec2(time * 0.55, -time * 0.38);
    vec2 pB = rB * xz * 1.65 + vec2(-time * 0.44, time * 0.62);
    float wA = abs(noise2D(pA) - 0.5) * 2.0;
    float wB = abs(noise2D(pB) - 0.5) * 2.0;
    float ridge = pow2(1.0 - min(wA, wB));
    return smoothstep(0.32, 0.96, ridge);
}

float D_GGX_Water(float NdotH, float rough) {
    float a = rough * rough;
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

void main() {
    vec2 res = max(scene.jitterResolution.zw, vec2(1.0));
    vec2 screenUV = clamp(gl_FragCoord.xy / res, vec2(0.001), vec2(0.999));

    // Exact unjittered ocean motion vectors for crisp TAA stabilization (zero water smearing!)
    vec2 currNDC = vCurrClipUnjit.xy / (abs(vCurrClipUnjit.w) > 1e-5 ? vCurrClipUnjit.w : 1e-5);
    vec2 prevNDC = vPrevClipUnjit.xy / (abs(vPrevClipUnjit.w) > 1e-5 ? vPrevClipUnjit.w : 1e-5);
    outVelocity = (currNDC - prevNDC) * 0.5;

    vec3 camPos = scene.cameraPosTime.xyz;
    // Skip ocean surface when camera is inside a deep subterranean underground base below sea level
    if (camPos.y < -1.5) discard;
    float time = scene.cameraPosTime.w;
    vec3 toCam = camPos - vWorldPos;
    float camDist = length(toCam);
    vec3 V = toCam / max(camDist, 1e-4);

    // Pixel footprint on water plane for exact Toksvig specular anti-aliasing to the horizon
    float footprint = max(length(dFdx(vBaseXZ)), length(dFdy(vBaseXZ)));

    // 1. Per-pixel 3-Cascade 256^2 GPU FFT analytical wave slopes + Folding Jacobian whitecaps (trilinear mip-filtered!)
    float L0 = max(scene.oceanCascadeParams.x, 10.0);
    float L1 = max(scene.oceanCascadeParams.y, 4.0);
    float L2 = max(scene.oceanCascadeParams.z, 2.0);
    vec4 nf0 = texture(uOceanNormFoamArray, vec3(vBaseXZ / L0, 0.0));
    vec4 nf1 = texture(uOceanNormFoamArray, vec3(vBaseXZ / L1, 1.0));
    vec4 nf2 = texture(uOceanNormFoamArray, vec3(vBaseXZ / L2, 2.0));

    // 2. Live 256^2 Interactive Dynamic Height-Field Ripples & Boat/Object Wakes (per-pixel sharp!)
    vec2 ripUV = (vBaseXZ - scene.oceanRippleParams.xy) * scene.oceanRippleParams.w;
    vec2 dynSlope = vec2(0.0);
    float dynWakeFoam = vWaveFoam.z;
    if (all(greaterThan(ripUV, vec2(0.01))) && all(lessThan(ripUV, vec2(0.99)))) {
        float edge = min(min(ripUV.x, 1.0 - ripUV.x), min(ripUV.y, 1.0 - ripUV.y));
        float mask = smoothstep(0.01, 0.09, edge);
        float tex = 1.0 / 256.0;
        vec4 rC = texture(uOceanRippleTex, ripUV);
        float hL = texture(uOceanRippleTex, ripUV + vec2(-tex, 0.0)).r;
        float hR = texture(uOceanRippleTex, ripUV + vec2( tex, 0.0)).r;
        float hD = texture(uOceanRippleTex, ripUV + vec2(0.0, -tex)).r;
        float hU = texture(uOceanRippleTex, ripUV + vec2(0.0,  tex)).r;
        float twoStep = 2.0 * (scene.oceanRippleParams.z / 256.0);
        dynSlope = vec2((hR - hL) / twoStep, (hU - hD) / twoStep) * (0.85 * mask);
        dynWakeFoam = max(dynWakeFoam, rC.b * mask);
    }

    // Distance-attenuated FFT slopes + capillary micro-ripples + rain rings
    float w1 = 1.0 - smoothstep(180.0, 720.0, camDist);
    float w2 = 1.0 - smoothstep(45.0,  260.0, camDist);
    float macroCalm = 1.0 - smoothstep(320.0, 1100.0, camDist);
    vec2 rainRipple = evalRainRippleNormal(vWorldPos.xz, time, scene.weatherParams.x * (1.0 - smoothstep(20.0, 75.0, camDist)));
    vec2 capillarySlope = evalCapillaryMicroSlope(vBaseXZ, time, camDist, footprint);

    vec2 totalSlope = nf0.xy * macroCalm + nf1.xy * w1 + nf2.xy * w2 + dynSlope + capillarySlope + rainRipple * 1.15;
    vec3 N = normalize(vec3(-totalSlope.x, 1.0, -totalSlope.y));

    float specVar = (1.0 - w2) * 0.018 + (1.0 - w1) * 0.024 + clamp(footprint * 0.012, 0.0, 0.12);
    float distRoughGrow = smoothstep(45.0, 560.0, camDist);
    float specAA = sqrt(clamp(specVar * 1.4, 0.0, 0.22));
    float rainChop = scene.weatherParams.x * 0.055;
    float roughSharp = clamp(0.018 + specAA * 0.30 + distRoughGrow * 0.12 + rainChop, 0.018, 0.32);
    float roughBroad = clamp(0.095 + specAA * 0.38 + distRoughGrow * 0.18 + rainChop, 0.095, 0.44);
    float detailFade = 1.0 - smoothstep(40.0, 280.0, camDist);

    float waveHeight = vWaveFoam.x;
    float crestFactor = clamp(max(vWaveFoam.y, nf0.b * 0.42 + nf1.b * 0.32), 0.0, 1.0);

    // Real scene depth behind water surface
    float sceneDepth = texture(uDepthTex, screenUV).r;
    float sceneLinZ = (sceneDepth < 0.9999) ? linearizeDepth(sceneDepth) : 120.0;
    float waterLinZ = linearizeDepth(gl_FragCoord.z);
    float viewWaterDepth = max(sceneLinZ - waterLinZ, 0.0);

    // Approximate vertical depth for Beer-Lambert absorption & shoreline contact foam
    float verticalDepth = (sceneDepth < 0.9999)
                        ? max(vWorldPos.y - reconstructWorldPos(screenUV, sceneDepth).y, 0.0)
                        : 18.0;
    float opticalDepth = mix(verticalDepth, viewWaterDepth, 0.35);

    // Refracted underwater HDR color (validated so above-water foreground objects don't leak)
    vec2 refrOffset = N.xz * (0.018 * clamp(opticalDepth * 0.35, 0.0, 1.0) * detailFade);
    vec2 refrUV = clamp(screenUV + refrOffset, vec2(0.002), vec2(0.998));
    float refrDepth = texture(uDepthTex, refrUV).r;
    if (refrDepth < gl_FragCoord.z) {
        refrUV = screenUV;
    }
    vec3 underwaterHDR = texture(uHdrSceneTex, refrUV).rgb;

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunInt = scene.sunDirIntensity.w * sampleCloudShadow(vWorldPos, sunDir);
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);

    // Animated shallow underwater solar caustics (opticalDepth < 6.5m, Graphics #21)
    if (opticalDepth < 6.5 && sunUp > 0.02 && camDist < 135.0) {
        float caustFade = smoothstep(0.04, 0.35, opticalDepth) * (1.0 - smoothstep(2.4, 6.5, opticalDepth)) * (1.0 - smoothstep(50.0, 135.0, camDist));
        vec2 bedXZ = vWorldPos.xz + N.xz * (opticalDepth * 0.35) - sunDir.xz * (opticalDepth / max(sunDir.y, 0.25));
        float caust = evalSolarCaustics(bedXZ, time);
        underwaterHDR += sunCol * (caust * sunInt * sunUp * caustFade * 0.52);
    }

    // Beer-Lambert turquoise-to-deep-navy water absorption (crystal coastal clarity so coral reefs & fish shine through!)
    vec3 transmittance = exp(-opticalDepth * vec3(0.24, 0.088, 0.048));
    vec3 shallowColor = vec3(0.04, 0.27, 0.31);
    vec3 deepColor    = vec3(0.008, 0.042, 0.088);
    vec3 waterScatter = mix(deepColor, shallowColor, exp(-opticalDepth * 0.22));
    waterScatter *= (scene.skyZenithColor.rgb * 0.55 + sunCol * (sunInt * 0.38 * sunUp) + vec3(0.03, 0.05, 0.08));

    // Subsurface backlit wave crest glow
    float sssDot = clamp(dot(V, -sunDir + N * 0.45), 0.0, 1.0);
    float sssBack = sssDot * sssDot * sssDot;
    float sssCrest = smoothstep(-0.10, 0.72, waveHeight) * (0.35 + 0.65 * sssBack);
    vec3 sssCol = vec3(0.05, 0.44, 0.39) * sunCol * (sunInt * sunUp * 0.58 * sssCrest);

    vec3 refractedBody = mix(waterScatter, underwaterHDR, transmittance) + sssCol;

    // Schlick Fresnel reflections (F0 = 0.02 for water)
    float NdotV = max(dot(N, V), 0.001);
    float fresnel = 0.02 + 0.98 * pow5(1.0 - NdotV);

    // Dynamic Reflection Probe cubemap (with distance-filtered mip LOD) + linear screen-space Water SSR
    vec3 R = reflect(-V, N);
    R.y = max(R.y, 0.012);
    vec3 R_parallax = parallaxCorrectCubeDir(vWorldPos, R);
    float envLod = clamp(distRoughGrow * 2.2 + specAA * 2.5, 0.0, max(scene.probeBoxMin.w, 5.0));
    vec3 probeRefl = textureLod(uEnvProbeCube, R_parallax, envLod).rgb;

    vec3 reflectionCol = probeRefl;
    if (scene.featureFlags1.x > 0.5 && camDist < 320.0) {
        vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 17.0, float(scene.frameIndex % 64u) * 29.0)) / vec2(textureSize(uBlueNoise, 0));
        float jitter = texture(uBlueNoise, bnUV).r;
        float maxReflDist = mix(40.0, 120.0, clamp(camDist / 120.0, 0.0, 1.0));
        vec3 reflOrigin = vWorldPos + vec3(0.0, 0.08, 0.0);

        // Project ray endpoints ONCE and step linearly in homogeneous clip space (ZERO per-step mat4 muls!)
        vec4 clipStart = scene.viewProj * vec4(reflOrigin, 1.0);
        vec4 clipEnd   = scene.viewProj * vec4(reflOrigin + R * maxReflDist, 1.0);

        const int WATER_SSR_STEPS = 14;
        for (int s = 1; s <= WATER_SSR_STEPS; ++s) {
            float frac = (float(s) - 0.5 + jitter * 0.8) / float(WATER_SSR_STEPS);
            float u = 0.15 * frac + 0.85 * frac * frac;
            vec4 clipP = mix(clipStart, clipEnd, u);
            if (clipP.w <= 0.05) break;
            vec3 ndcP = clipP.xyz / clipP.w;
            vec2 sUV = ndcP.xy * 0.5 + 0.5;
            if (any(lessThan(sUV, vec2(0.004))) || any(greaterThan(sUV, vec2(0.996))) || ndcP.z <= 0.0 || ndcP.z >= 1.0) break;

            float sDepth = texture(uDepthTex, sUV).r;
            if (sDepth >= 0.9999) continue;

            float rayZ = linearizeDepth(ndcP.z);
            float hitZ = linearizeDepth(sDepth);
            float dz = rayZ - hitZ;
            float thick = mix(0.6, 5.5, frac) + hitZ * 0.02;
            if (dz > 0.05 && dz < thick) {
                vec2 edge = smoothstep(vec2(0.0), vec2(0.10), sUV) * smoothstep(vec2(0.0), vec2(0.10), 1.0 - sUV);
                float conf = edge.x * edge.y * (1.0 - smoothstep(0.65, 1.0, frac));
                vec3 ssrCol = min(texture(uHdrSceneTex, sUV).rgb, vec3(14.0));
                reflectionCol = mix(probeRefl, ssrCol, conf * 0.88);
                break;
            }
        }
    }

    // Attenuate sun glitter & clear-sky reflections in Foggy/Rainy weather so blinding glare never punches through sea fog!
    float fogWeather = clamp(scene.weatherParams.z, 0.0, 1.0);
    float rainInt    = clamp(scene.weatherParams.x, 0.0, 1.0);
    float fogSunDim  = 1.0 - clamp(fogWeather * 0.90 + rainInt * 0.62, 0.0, 0.96);

    vec3 fogReflTint = mix(scene.skyHorizonColor.rgb, scene.skyZenithColor.rgb * 0.85, 0.35);
    reflectionCol = mix(reflectionCol, fogReflTint, clamp(fogWeather * 0.76 + rainInt * 0.38, 0.0, 0.88));

    // Distance-antialiased GGX sun glitter sparkle across waves
    vec3 H = normalize(V + sunDir);
    float NdotH = max(dot(N, H), 0.0);
    float NdotL = max(dot(N, sunDir), 0.0);
    float glitterSharp = D_GGX_Water(NdotH, roughSharp) * 0.14;
    float glitterBroad = D_GGX_Water(NdotH, roughBroad) * 0.055;
    vec3 sunGlitter = sunCol * (sunInt * sunUp * fogSunDim * (glitterSharp + glitterBroad) * NdotL);

    // Dynamic light reflections on harbor water (with physical spotlight cone enforcement! Graphics #21)
    vec3 dynWaterSpec = vec3(0.0);
    uint count = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
    float dynRough = clamp(0.10 + distRoughGrow * 0.14, 0.10, 0.28);
    for (uint i = 0u; i < count; ++i) {
        GpuDynamicLight L = lights[i];
        vec3 toL = L.posRadius.xyz - vWorldPos;
        float dSq = dot(toL, toL);
        float maxR = max(L.posRadius.w * 2.2, 24.0);
        if (dSq < maxR * maxR) {
            float d = sqrt(max(dSq, 0.25));
            vec3 lDir = toL / d;

            float spotAtt = 1.0;
            float cosHalf = L.dirCone.w;
            if (cosHalf > -0.9) {
                float theta = dot(-lDir, normalize(L.dirCone.xyz));
                spotAtt = smoothstep(cosHalf, mix(cosHalf, 1.0, 0.35), theta);
                if (spotAtt <= 1e-4) continue;
            }

            vec3 hL = normalize(V + lDir);
            float specL = D_GGX_Water(max(dot(N, hL), 0.0), dynRough) * 0.065;
            float att = clamp(1.0 - d / maxR, 0.0, 1.0);
            att *= att;
            dynWaterSpec += L.colorIntensity.rgb * (L.colorIntensity.w * att * spotAtt * specL * max(dot(N, lDir), 0.0));
        }
    }

    vec3 waterRGB = mix(refractedBody, reflectionCol, clamp(fresnel * 0.92 + 0.04, 0.0, 0.96)) + sunGlitter + dynWaterSpec;

    // Guard expensive fbmFoam by active foam masks (GPU #M3)
    float shoreMask = (1.0 - smoothstep(0.05, 1.45, opticalDepth)) * step(0.001, opticalDepth);
    float crestMask = crestFactor * macroCalm;
    float shoreFoam = 0.0;
    float crestFoam = 0.0;
    float wakeFoam = 0.0;

    if (shoreMask > 0.005 || crestMask > 0.015 || dynWakeFoam > 0.015) {
        vec2 foamWarp = vec2(noise2D(vWorldPos.xz * 0.17 + time * 0.08), noise2D(vWorldPos.xz * 0.17 - time * 0.06 + 19.3));
        float foamNoise = fbmFoam((vWorldPos.xz + foamWarp * 1.4) * 0.68 + vec2(time * 0.22, -time * 0.17));
        if (shoreMask > 0.005) {
            float shoreWave = sin(opticalDepth * 7.0 - time * 3.2 + foamWarp.x * 2.4) * 0.5 + 0.5;
            shoreFoam = shoreMask * smoothstep(0.32, 0.72, foamNoise + shoreWave * 0.32);
        }
        crestFoam = crestMask * smoothstep(0.52, 0.86, foamNoise + crestFactor * 0.22);
        wakeFoam = clamp(dynWakeFoam * smoothstep(0.32, 0.78, foamNoise + dynWakeFoam * 0.28) * 0.90, 0.0, 1.0);
    }

    // Hero Boat Kelvin V-Trail (only evaluates fbmFoam inside the narrow wake bounding box)
    vec2 boatVel = scene.boatWakePosDir.zw;
    float boatSpeed = length(boatVel);
    if (boatSpeed > 0.6) {
        vec2 fwd = boatVel / boatSpeed;
        vec2 right = vec2(-fwd.y, fwd.x);
        vec2 rel = vWorldPos.xz - scene.boatWakePosDir.xy;
        float behind = -dot(rel, fwd);
        float lateral = abs(dot(rel, right));

        float wakeLen = clamp(boatSpeed * 2.4, 8.0, 38.0);
        float maxLat = 1.15 + max(behind, 0.0) * 0.36 + 5.5;
        if (behind > -1.5 && behind < wakeLen && lateral < maxLat) {
            float alongT = clamp(behind / wakeLen, 0.0, 1.0);
            float armCenter = 1.15 + max(behind, 0.0) * 0.36;
            float armWidth = mix(0.65, 2.8, alongT);
            float vArm = exp(-pow2((lateral - armCenter) / armWidth));
            float propWidth = mix(0.85, 2.1, alongT);
            float propWash = exp(-pow2(lateral / propWidth)) * (1.0 - alongT * 0.75);

            float wakeTex = fbmFoam(vec2(lateral * 1.1, behind * 0.55 - time * 2.6));
            float speedScale = smoothstep(0.6, 5.5, boatSpeed);
            float bowMask = smoothstep(-1.5, 0.6, behind);
            float tailFade = pow2(1.0 - alongT);
            wakeFoam = max(wakeFoam, (vArm * 0.95 + propWash * 0.75) * smoothstep(0.24, 0.68, wakeTex) * bowMask * tailFade * speedScale);
        }
    }

    float totalFoam = clamp(shoreFoam * 0.90 + crestFoam * 0.42 + wakeFoam * 0.95, 0.0, 1.0);
    vec3 foamLit = vec3(0.92, 0.96, 0.98) * (scene.skyZenithColor.rgb * 0.45 + scene.skyHorizonColor.rgb * 0.35 + sunCol * (sunInt * sunUp * 0.55) + vec3(0.08));
    waterRGB = mix(waterRGB, foamLit, totalFoam);

    // Apply shared atmospheric height fog, marine mist & horizon aerial perspective (Graphics #3!)
    waterRGB = evalAtmosphericFogAndMist(waterRGB, vWorldPos, camDist, V);

    // Smooth shoreline alpha feathering for crisp water-to-beach contact
    float edgeAlpha = clamp(smoothstep(0.0, 0.16, viewWaterDepth) + totalFoam * 0.6, 0.0, 1.0);
    outColor = vec4(max(waterRGB, vec3(0.0)), edgeAlpha);
}
