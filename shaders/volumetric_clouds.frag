#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// ============================================================================
// PASS 6b: State-of-the-Art SIGGRAPH Volumetric Cloud Renderer (Half-Resolution)
//   - 2x2 Bayer Temporal Checkerboard (4x fewer rays/frame! GPU #H5)
//   - Hoisted 4-Octave Dual-Lobe Phase Function + Fast Sun-Cone March (GPU #H5)
//   - Wind-Advected Mean-Depth Temporal Reprojection + Fly-Through Support (Graphics #9)
// ============================================================================

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outCloud; // RGB = HDR In-Scattered Cloud Radiance, A = Transmittance

layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 7) uniform sampler2D uPrevCloudTex;

const float EARTH_RADIUS = 6371000.0;
const float CLOUD_BOT    = 750.0;
const float CLOUD_TOP    = 2850.0;
const float CIRRUS_ALT   = 6200.0;

// 4x4 Bayer matrix for 16-frame spatiotemporal sub-pixel jitter
const float BAYER_4X4[16] = float[16](
     0.0/16.0,  8.0/16.0,  2.0/16.0, 10.0/16.0,
    12.0/16.0,  4.0/16.0, 14.0/16.0,  6.0/16.0,
     3.0/16.0, 11.0/16.0,  1.0/16.0,  9.0/16.0,
    15.0/16.0,  7.0/16.0, 13.0/16.0,  5.0/16.0
);

// 6-sample Nubis light-cone kernel offsets (unit disk spread along sun shadow cone)
const vec3 CONE_OFFSETS[6] = vec3[6](
    vec3( 0.00,  0.00,  0.00),
    vec3( 0.32,  0.18, -0.24),
    vec3(-0.38,  0.22,  0.28),
    vec3( 0.14, -0.34,  0.42),
    vec3(-0.46, -0.18, -0.36),
    vec3( 0.58,  0.42,  0.16)
);

float remapVal(float v, float lo, float hi, float nLo, float nHi) {
    return nLo + (clamp((v - lo) / max(hi - lo, 1e-5), 0.0, 1.0)) * (nHi - nLo);
}

float henyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
    return (1.0 - g2) / max(4.0 * PI * denom * sqrt(denom), 1e-4);
}

float evalDualLobePhase(float cosTheta, float gFwd, float gBack) {
    return mix(henyeyGreenstein(cosTheta, gFwd), henyeyGreenstein(cosTheta, gBack), 0.30);
}

vec2 intersectShell(vec3 rayOrigin, vec3 rayDir, float altitude) {
    vec3 center = vec3(0.0, -EARTH_RADIUS, 0.0);
    vec3 oc = rayOrigin - center;
    float R = EARTH_RADIUS + altitude;
    float b = dot(oc, rayDir);
    float c = dot(oc, oc) - R * R;
    float disc = b * b - c;
    if (disc < 0.0) return vec2(-1.0);
    float s = sqrt(disc);
    return vec2(-b - s, -b + s);
}

float getAltitude(vec3 p) {
    vec3 oc = p - vec3(0.0, -EARTH_RADIUS, 0.0);
    return length(oc) - EARTH_RADIUS;
}

float evalCloudTypeHeightGradient(float h, float cloudType) {
    float stratus  = smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(0.18, 0.34, h));
    float stratocu = smoothstep(0.0, 0.12, h) * (1.0 - smoothstep(0.45, 0.72, h));
    float cumulus  = smoothstep(0.0, 0.14, h) * (1.0 - smoothstep(0.68, 1.00, h));

    float wStr = clamp(1.0 - cloudType * 2.0, 0.0, 1.0);
    float wCum = clamp((cloudType - 0.5) * 2.0, 0.0, 1.0);
    float wSC  = 1.0 - wStr - wCum;
    return stratus * wStr + stratocu * wSC + cumulus * wCum;
}

float sampleCloudDensity(vec3 p, float time, float globalCov, float typeBias, float rainStorm, bool fastMode, out float outHeightFrac) {
    float alt = getAltitude(p);
    float h = (alt - CLOUD_BOT) / (CLOUD_TOP - CLOUD_BOT);
    outHeightFrac = clamp(h, 0.0, 1.0);
    if (h <= 0.001 || h >= 0.999) return 0.0;

    vec2 windVel = scene.weatherWind.xy;
    vec2 windShift = windVel * time;

    vec2 weatherUV = (p.xz + windShift * 0.85) * 0.000092 + vec2(0.17, 0.31);
    vec4 weather = textureLod(uCloudWeatherTex, weatherUV, 0.0);

    float localCov = clamp(mix(weather.r, 1.0, globalCov * 0.62) - (1.0 - globalCov) * 0.55, 0.0, 1.0);
    if (localCov < 0.02) return 0.0;

    float cType = clamp(mix(weather.g, typeBias, 0.55), 0.0, 1.0);
    float heightGrad = evalCloudTypeHeightGradient(h, cType);
    if (heightGrad < 0.01) return 0.0;

    vec3 shearPos = p + vec3(windVel.x, 0.0, windVel.y) * (h * 22.0 + time * 0.55);

    vec3 shapeUVW = shearPos * vec3(0.00028, 0.00038, 0.00028);
    vec4 shape = textureLod(uCloudShapeTex, shapeUVW, 0.0);
    float lowFreqFBM = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
    float baseCloud = remapVal(shape.r, -(1.0 - lowFreqFBM), 1.0, 0.0, 1.0);

    baseCloud *= heightGrad;
    float baseWithCov = remapVal(baseCloud, 1.0 - localCov, 1.0, 0.0, 1.0) * localCov;
    if (baseWithCov <= 0.002) return 0.0;

    float finalDens = baseWithCov;

    if (!fastMode) {
        vec3 detailUVW = shearPos * 0.00195 + vec3(time * 0.006, -time * 0.003, time * 0.004);
        vec4 detail = textureLod(uCloudDetailTex, detailUVW, 0.0);
        float curlWarp = (detail.a - 0.5) * 0.075 * (1.0 - h * 0.65);
        vec4 detailWarped = textureLod(uCloudDetailTex, detailUVW + vec3(curlWarp, curlWarp * 0.5, -curlWarp), 0.0);

        float hiFreqFBM = detailWarped.r * 0.625 + detailWarped.g * 0.25 + detailWarped.b * 0.125;
        float hiFreqMod = mix(hiFreqFBM, 1.0 - hiFreqFBM, clamp(h * 7.5, 0.0, 1.0));
        float erodeStrength = mix(0.36, 0.24, rainStorm);
        finalDens = remapVal(baseWithCov, hiFreqMod * erodeStrength, 1.0, 0.0, 1.0);
    }

    float densityScale = mix(0.032, 0.068, clamp(weather.b * 0.65 + rainStorm * 0.55, 0.0, 1.0));
    float heightDensity = clamp(h * 2.2, 0.25, 1.0);
    return max(0.0, finalDens) * densityScale * heightDensity;
}

// 6-Step Expanding Light-Cone Sun Shadow Optical Depth (all fastMode=true for high GPU efficiency! GPU #H5)
float marchSunOpticalDepth(vec3 p, vec3 sunDir, float time, float globalCov, float typeBias, float rainStorm) {
    float optDepth = 0.0;
    float stepBase = 68.0;
    vec3 tangent = normalize(abs(sunDir.y) > 0.95 ? vec3(1.0, 0.0, 0.0) : cross(sunDir, vec3(0.0, 1.0, 0.0)));
    vec3 bitangent = cross(sunDir, tangent);

    float distAccum = 0.0;
    for (int i = 0; i < 6; ++i) {
        float stepSize = stepBase * (1.0 + float(i) * 0.58);
        distAccum += stepSize;
        vec3 coneOff = CONE_OFFSETS[i];
        float coneRad = distAccum * 0.16;
        vec3 sp = p + sunDir * distAccum + (tangent * coneOff.x + bitangent * coneOff.z + vec3(0.0, 1.0, 0.0) * coneOff.y) * coneRad;

        float hDummy = 0.0;
        float d = sampleCloudDensity(sp, time, globalCov, typeBias, rainStorm, true, hDummy);
        optDepth += d * stepSize;
        if (optDepth > 9.0) break;
    }
    return optDepth;
}

// Wrenninge / Oz 4-Octave Multi-Scattering using hoisted per-ray phase table (GPU #H5)
vec3 evalMultiScatterLighting(
    float optDepth, float cosTheta, float phases[4], float hNorm, float localDens,
    vec3 sunCol, float sunEnergy, vec3 zenithCol, vec3 horizonCol,
    float rainStorm, float lightningFlash
) {
    float a = 1.0;
    float b = 1.0;
    float directScatter = 0.0;
    for (int oct = 0; oct < 4; ++oct) {
        directScatter += b * exp(-optDepth * a) * phases[oct];
        a *= 0.48;
        b *= 0.52;
    }

    float powder = 1.0 - exp(-optDepth * 2.2);
    float powderWeight = mix(0.65, 0.92, clamp(cosTheta * 0.5 + 0.5, 0.0, 1.0));
    directScatter *= mix(1.0, 0.55 + 1.05 * powder, powderWeight * 0.55);

    float stormDark = mix(1.0, mix(0.46, 0.78, hNorm), rainStorm);
    vec3 directCol = sunCol * (sunEnergy * directScatter * 4.2 * stormDark);

    float bottomAO = mix(0.32, 1.0, smoothstep(0.0, 0.65, hNorm));
    float innerAO  = exp(-localDens * 18.0);
    vec3 skyAmb = mix(horizonCol * 0.42, zenithCol * 0.88, clamp(hNorm * 0.85 + 0.1, 0.0, 1.0));
    vec3 ambientCol = skyAmb * (bottomAO * mix(0.65, 1.0, innerAO) * mix(1.0, 0.52, rainStorm));

    vec3 lightningCol = vec3(0.75, 0.86, 1.15) * (lightningFlash * (1.2 - hNorm * 0.5) * (0.4 + 0.6 * innerAO) * 2.8);
    return directCol + ambientCol + lightningCol;
}

void main() {
    if (scene.featureFlags1.z < 0.5) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 camPos = scene.cameraPosTime.xyz;
    float time  = scene.cameraPosTime.w;

    // Check 2x2 full-res depth footprint
    vec2 fullRes = max(scene.jitterResolution.zw, vec2(1.0));
    vec2 invFull = 1.0 / fullRes;
    float d00 = textureLod(uDepthTex, vUV + vec2(-0.5, -0.5) * invFull, 0.0).r;
    float d10 = textureLod(uDepthTex, vUV + vec2( 0.5, -0.5) * invFull, 0.0).r;
    float d01 = textureLod(uDepthTex, vUV + vec2(-0.5,  0.5) * invFull, 0.0).r;
    float d11 = textureLod(uDepthTex, vUV + vec2( 0.5,  0.5) * invFull, 0.0).r;
    float maxDepth = max(max(d00, d10), max(d01, d11));
    float minDepth = min(min(d00, d10), min(d01, d11));

    // At street level (<150m), skip pixels completely occluded by solid buildings/terrain
    if (camPos.y < 150.0 && maxDepth < 0.9998) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Unjittered world-space view ray using precomputed invViewProjUnjittered (ZERO per-pixel mat4 inverse! GPU #H5)
    vec2 ndc = vUV * 2.0 - 1.0;
    vec4 farClip = scene.invViewProjUnjittered * vec4(ndc, 0.9995, 1.0);
    vec3 farWorld = farClip.xyz / max(farClip.w, 1e-5);
    vec3 rayDir = normalize(farWorld - camPos);

    if (camPos.y < 150.0 && rayDir.y < -0.025) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Curved Earth cloud shell intersections supporting ground view & aircraft fly-through above 150m (Graphics #9)
    vec2 hitBot = intersectShell(camPos, rayDir, CLOUD_BOT);
    vec2 hitTop = intersectShell(camPos, rayDir, CLOUD_TOP);
    float camAlt = getAltitude(camPos);

    float tStart = 0.0;
    float tEnd   = 0.0;
    if (camAlt < CLOUD_BOT) {
        tStart = max(hitBot.y, 10.0);
        tEnd   = min(hitTop.y, 26000.0);
    } else if (camAlt < CLOUD_TOP) {
        tStart = 10.0;
        tEnd   = (hitBot.x > 0.0) ? min(hitBot.x, hitTop.y) : hitTop.y;
        tEnd   = min(tEnd, 26000.0);
    } else {
        if (hitTop.x > 0.0) {
            tStart = max(hitTop.x, 10.0);
            tEnd   = (hitBot.x > 0.0) ? hitBot.x : hitTop.y;
            tEnd   = min(tEnd, 26000.0);
        }
    }

    // Allow flying THROUGH clouds above 150m while respecting solid scene geometry depth
    if (camPos.y >= 150.0 && minDepth < 0.9998) {
        tEnd = min(tEnd, linearizeDepth(minDepth));
    }

    if (tEnd <= tStart) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float dt = clamp(time - scene.activeShadowDirTime.w, 0.0, 0.25);
    ivec2 px = ivec2(gl_FragCoord.xy);
    bool temporalValid = (scene.weatherWind.w > 0.5 && scene.featureFlags1.y > 0.5);
    bool isActiveChecker = (((px.x & 1) + (px.y & 1) * 2) == int(scene.frameIndex & 3u));

    // 2x2 Bayer Temporal Checkerboard: 75% of pixels reproject directly from wind-advected history (4x faster! GPU #H5)
    if (temporalValid && !isActiveChecker) {
        float tReproj = clamp(mix(tStart, tEnd, 0.35), 400.0, 14000.0);
        vec3 prevWorld = camPos + rayDir * tReproj - vec3(scene.weatherWind.x, 0.0, scene.weatherWind.y) * (dt * 0.85);
        vec4 prevClip = scene.prevViewProj * vec4(prevWorld, 1.0);
        if (prevClip.w > 0.001) {
            vec2 prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
            if (all(greaterThanEqual(prevUV, vec2(0.002))) && all(lessThanEqual(prevUV, vec2(0.998)))) {
                float prevDepth = textureLod(uDepthTex, prevUV, 0.0).r;
                if (camPos.y >= 150.0 || prevDepth >= 0.9995) {
                    vec4 hist = textureLod(uPrevCloudTex, prevUV, 0.0);
                    outCloud = vec4(max(hist.rgb, vec3(0.0)), clamp(hist.a, 0.0, 1.0));
                    return;
                }
            }
        }
    }

    vec3 sunDir   = normalize(scene.sunDirIntensity.xyz);
    float sunInt  = scene.sunDirIntensity.w;
    vec3 sunCol   = scene.sunColorTimeOfDay.rgb;
    vec3 zenith   = scene.skyZenithColor.rgb;
    vec3 horizon  = scene.skyHorizonColor.rgb;
    float sunUp   = smoothstep(-0.08, 0.14, sunDir.y);

    vec3 lightDir = (sunDir.y > -0.04) ? sunDir : normalize(vec3(-sunDir.x, max(-sunDir.y, 0.30), -sunDir.z));
    vec3 lightCol = (sunDir.y > -0.04) ? sunCol : vec3(0.45, 0.62, 0.95);
    float lightEnergy = (sunDir.y > -0.04) ? (sunInt * sunUp) : (0.55 * (1.0 - sunUp));

    float globalCov      = clamp(scene.featureFlags2.z, 0.0, 1.0);
    float rainStorm      = clamp(scene.weatherParams.x, 0.0, 1.0);
    float lightningFlash = clamp(scene.weatherParams.w, 0.0, 1.0);
    float typeBias       = clamp(scene.weatherWind.z, 0.0, 1.0);

    // Blue-noise + 16-frame 4x4 Bayer spatiotemporal jitter
    uint bayerIdx = uint(((px.y & 3) << 2) | (px.x & 3));
    float bayer = BAYER_4X4[(bayerIdx + scene.frameIndex) & 15u];
    vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 17.0, float(scene.frameIndex % 64u) * 31.0)) / vec2(textureSize(uBlueNoise, 0));
    float blueN = texture(uBlueNoise, bnUV).r;
    float jitter = fract(blueN + bayer);

    // Hoist all 4 octaves of Dual-Lobe Henyey-Greenstein phase BEFORE the raymarch loop (GPU #H5)
    float cosTheta = dot(rayDir, lightDir);
    float phases[4];
    float cEcc = 1.0;
    for (int oct = 0; oct < 4; ++oct) {
        phases[oct] = evalDualLobePhase(cosTheta, 0.80 * cEcc, -0.32 * cEcc);
        cEcc *= 0.52;
    }

    // Cap maxSteps at 56 for crisp performance across horizon & zenith (GPU #H5)
    float horizFactor = 1.0 - clamp(abs(rayDir.y), 0.0, 1.0);
    int maxSteps = int(mix(36.0, 56.0, horizFactor));
    float marchDist = tEnd - tStart;
    float baseStep = marchDist / float(maxSteps);

    vec3 accumLight = vec3(0.0);
    float transmittance = 1.0;
    float tSum = 0.0;
    float tWeightSum = 0.0;

    float t = tStart + jitter * baseStep;
    int zeroSteps = 0;
    bool detailMode = false;

    for (int i = 0; i < 64; ++i) {
        if (t >= tEnd || transmittance < 0.012) break;

        float distGrow = 1.0 + max(0.0, (t - 6000.0) * 0.00008);
        float stepLen = baseStep * distGrow * (detailMode ? 1.0 : 2.0);
        vec3 p = camPos + rayDir * t;

        float hNorm = 0.0;
        float dens = sampleCloudDensity(p, time, globalCov, typeBias, rainStorm, !detailMode, hNorm);

        if (dens > 0.0004) {
            if (!detailMode) {
                detailMode = true;
                zeroSteps = 0;
                t = max(tStart, t - baseStep * distGrow);
                continue;
            }
            zeroSteps = 0;

            float optDepth = marchSunOpticalDepth(p, lightDir, time, globalCov, typeBias, rainStorm);
            vec3 scatterRad = evalMultiScatterLighting(
                optDepth, cosTheta, phases, hNorm, dens,
                lightCol, lightEnergy, zenith, horizon,
                rainStorm, lightningFlash
            );

            float stepTrans = exp(-dens * stepLen);
            float stepWeight = transmittance * (1.0 - stepTrans);
            tSum += t * stepWeight;
            tWeightSum += stepWeight;

            vec3 integScatter = (scatterRad - scatterRad * stepTrans) / max(dens, 1e-5);
            accumLight += transmittance * integScatter * dens;
            transmittance *= stepTrans;
        } else {
            if (detailMode) {
                ++zeroSteps;
                if (zeroSteps >= 4) {
                    detailMode = false;
                }
            }
        }

        t += stepLen;
    }

    // High-Altitude Wispy Cirrus Layer (6.2km) visible through gaps in lower cumulus deck
    if (transmittance > 0.03 && rayDir.y > 0.04 && maxDepth >= 0.9998) {
        vec2 hitCirrus = intersectShell(camPos, rayDir, CIRRUS_ALT);
        if (hitCirrus.y > 0.0 && hitCirrus.y < 60000.0) {
            vec3 cp = camPos + rayDir * hitCirrus.y;
            vec2 cUV = (cp.xz + scene.weatherWind.xy * (time * 1.4)) * 0.000065;
            float cirrusMask = textureLod(uCloudWeatherTex, cUV, 0.0).a;
            float cirrusDetail = textureLod(uCloudWeatherTex, cUV * 2.7 + vec2(0.31, -0.19), 0.0).a;
            float cDens = smoothstep(0.32, 0.85, cirrusMask * 0.65 + cirrusDetail * 0.35) * 0.28 * (1.0 - rainStorm * 0.65);
            if (cDens > 0.005) {
                float cPhase = evalDualLobePhase(cosTheta, 0.65, -0.15);
                vec3 cCol = lightCol * (lightEnergy * (0.45 + cPhase * 1.6)) + mix(horizon, zenith, 0.55) * 0.55;
                float cAlpha = cDens * smoothstep(0.04, 0.22, rayDir.y);
                accumLight += transmittance * cCol * cAlpha;
                transmittance *= (1.0 - cAlpha);
            }
        }
    }

    // Aerial Perspective blending toward horizon haze
    float aerialDist = clamp((tStart - 1500.0) / 18000.0, 0.0, 1.0);
    float horizonFade = (camAlt >= CLOUD_BOT) ? 1.0 : smoothstep(-0.015, 0.13, rayDir.y);
    vec3 aerialColor = mix(horizon, zenith * 0.65, clamp(rayDir.y * 2.2, 0.0, 1.0));
    accumLight = mix(accumLight, aerialColor * (1.0 - transmittance), aerialDist * 0.62);
    accumLight *= horizonFade;
    transmittance = mix(1.0, transmittance, horizonFade);

    vec4 currentCloud = vec4(max(accumLight, vec3(0.0)), clamp(transmittance, 0.0, 1.0));

    // Wind-Advected Temporal Reprojection at actual weighted-mean cloud distance tAvg + Depth-Disocclusion (Graphics #9)
    if (temporalValid) {
        float tAvg = (tWeightSum > 1e-4) ? (tSum / tWeightSum) : clamp(mix(tStart, tEnd, 0.35), 600.0, 14000.0);
        vec3 prevCloudWorld = camPos + rayDir * tAvg - vec3(scene.weatherWind.x, 0.0, scene.weatherWind.y) * (dt * 0.85);
        vec4 prevClip = scene.prevViewProj * vec4(prevCloudWorld, 1.0);
        if (prevClip.w > 0.001) {
            vec2 prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
            if (all(greaterThanEqual(prevUV, vec2(0.002))) && all(lessThanEqual(prevUV, vec2(0.998)))) {
                float prevDepth = textureLod(uDepthTex, prevUV, 0.0).r;
                bool disoccluded = (camPos.y < 150.0 && prevDepth < 0.9995);
                if (!disoccluded) {
                    vec4 hist = textureLod(uPrevCloudTex, prevUV, 0.0);
                    float speedPix = length((prevUV - vUV) * fullRes);
                    float blendAlpha = mix(0.14, 0.42, clamp(speedPix / 20.0 + lightningFlash * 0.85, 0.0, 1.0));
                    currentCloud = mix(hist, currentCloud, blendAlpha);
                }
            }
        }
    }

    outCloud = vec4(max(currentCloud.rgb, vec3(0.0)), clamp(currentCloud.a, 0.0, 1.0));
}
