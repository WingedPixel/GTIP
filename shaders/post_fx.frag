#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

// All Set 1 offscreen render targets bound for both Final PostFX and live Debug Target Visualization (F12)!
layout(set = 1, binding = 0) uniform sampler2D uGBufAlbedo;
layout(set = 1, binding = 1) uniform sampler2D uGBufNormal;
layout(set = 1, binding = 2) uniform sampler2D uGBufMaterial;
layout(set = 1, binding = 3) uniform sampler2D uGBufVelocity;
layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 5) uniform sampler2DArray uCsmShadowMap;
layout(set = 1, binding = 6) uniform sampler2D uSsaoTex;
layout(set = 1, binding = 7) uniform sampler2D uCloudTex;
layout(set = 1, binding = 9) uniform sampler2D uSsrTex;
layout(set = 1, binding = 10) uniform sampler2D uTaaHistoryTex;
layout(set = 1, binding = 11) uniform sampler2D uBloomTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

// AgX Filmic Tone Mapping (Troy Sobotka / Wrensch 6th-order fit with subtle Punchy look — Graphics #23!)
// Preserves vivid red/blue police sirens, neon chromaticity & smooth bright highlight desaturation!
vec3 agxDefaultContrastApprox(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}

vec3 agxTonemap(vec3 val) {
    const mat3 agxMat = mat3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104
    );
    const mat3 agxMatInv = mat3(
         1.19687900512017,  -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417,   -0.0980434501171241,
        -0.0990297440797205,-0.0989611768448433,  1.15107367264116
    );

    const float minEv = -12.47393;
    const float maxEv =   4.026069;

    vec3 v = agxMat * max(val, vec3(1e-6));
    v = clamp(log2(v), minEv, maxEv);
    v = (v - minEv) / (maxEv - minEv);
    v = agxDefaultContrastApprox(v);
    v = agxMatInv * v;
    v = clamp(v, 0.0, 1.0);

    // Subtle AgX Punchy look (crisp cinema contrast & vibrant saturated highlights; already display sRGB-encoded!)
    float luma = dot(v, vec3(0.2126, 0.7152, 0.0722));
    vec3 punchy = pow(v, vec3(1.24));
    punchy = mix(vec3(luma), punchy, 1.22);
    return clamp(punchy, 0.0, 1.0);
}

// AMD FidelityFX RCAS (Robust Contrast Adaptive Sharpening, strength = 0.22, Graphics #10)
vec3 applyFfxRCAS(vec3 e, vec2 uv, vec2 invRes, float sharpness) {
    vec3 b = max(textureLod(uTaaHistoryTex, clamp(uv + vec2( 0.0, -invRes.y), vec2(0.001), vec2(0.999)), 0.0).rgb, vec3(0.0));
    vec3 d = max(textureLod(uTaaHistoryTex, clamp(uv + vec2(-invRes.x,  0.0), vec2(0.001), vec2(0.999)), 0.0).rgb, vec3(0.0));
    vec3 f = max(textureLod(uTaaHistoryTex, clamp(uv + vec2( invRes.x,  0.0), vec2(0.001), vec2(0.999)), 0.0).rgb, vec3(0.0));
    vec3 h = max(textureLod(uTaaHistoryTex, clamp(uv + vec2( 0.0,  invRes.y), vec2(0.001), vec2(0.999)), 0.0).rgb, vec3(0.0));

    float bL = dot(b, vec3(0.2126, 0.7152, 0.0722)); bL = bL / (1.0 + bL);
    float dL = dot(d, vec3(0.2126, 0.7152, 0.0722)); dL = dL / (1.0 + dL);
    float eL = dot(e, vec3(0.2126, 0.7152, 0.0722)); eL = eL / (1.0 + eL);
    float fL = dot(f, vec3(0.2126, 0.7152, 0.0722)); fL = fL / (1.0 + fL);
    float hL = dot(h, vec3(0.2126, 0.7152, 0.0722)); hL = hL / (1.0 + hL);

    float mn4L = min(min(bL, dL), min(fL, hL));
    float mx4L = max(max(bL, dL), max(fL, hL));
    float hitMinL = mn4L / max(4.0 * mx4L, 1e-4);
    float hitMaxL = (1.0 - mx4L) / max(4.0 * mn4L - 4.0, -1e-4);
    float lobeL = max(-hitMinL, hitMaxL);
    float lobe = clamp(lobeL, -0.1875, 0.0) * sharpness;

    vec3 sharp = (e + lobe * (b + d + f + h)) / max(1.0 + 4.0 * lobe, 1e-4);
    vec3 minNb = min(e, min(min(b, d), min(f, h)));
    vec3 maxNb = max(e, max(max(b, d), max(f, h)));
    return clamp(sharp, minNb * 0.85, maxNb * 1.15);
}

// Accurate IEC 61966-2-1 linear -> sRGB transfer
vec3 linearToSRGB(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

// Fast 9-Tap Pre-Weighted Continuous Anamorphic Horizontal Glare (ZERO per-tap exp()! GPU #M4)
vec3 evalAnamorphicGlare(vec2 uv) {
    const float W[5] = float[5](1.0000, 0.7548, 0.3247, 0.0796, 0.0111); // exp(-(i/4)^2 * 4.5)
    const float INV_WSUM = 1.0 / (1.0000 + 2.0 * (0.7548 + 0.3247 + 0.0796 + 0.0111));

    vec3 streak = max(textureLod(uBloomTex, uv, 0.0).rgb - vec3(2.2), vec3(0.0)) * W[0];
    for (int i = 1; i <= 4; ++i) {
        float off = float(i) * (0.036 * 0.25);
        vec3 bR = max(textureLod(uBloomTex, clamp(uv + vec2( off, 0.0), vec2(0.001), vec2(0.999)), 0.0).rgb - vec3(2.2), vec3(0.0));
        vec3 bL = max(textureLod(uBloomTex, clamp(uv + vec2(-off, 0.0), vec2(0.001), vec2(0.999)), 0.0).rgb - vec3(2.2), vec3(0.0));
        streak += (bR + bL) * W[i];
    }
    streak *= INV_WSUM;
    return streak * vec3(0.70, 0.88, 1.18) * 0.045;
}

// Refined Physically Modelled Camera Lens Flare:
// - Depth-occluded subtle 6-blade sun diffraction starburst
// - 3 delicate chromatic aperture ghosts along optical axis
// - Subtle optical halo ring (no noisy full-screen bloom mirroring copies!)
vec3 evalPhysicalLensFlare(vec2 uv, float aspect) {
    vec3 flare = vec3(0.0);

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunUp = smoothstep(-0.04, 0.14, sunDir.y);
    if (sunUp > 0.01) {
        vec3 sunWorld = scene.cameraPosTime.xyz + sunDir * 1000.0;
        vec4 sunClip = scene.viewProjUnjittered * vec4(sunWorld, 1.0);

        if (sunClip.w > 0.0) {
            vec2 sunNDC = sunClip.xy / sunClip.w;
            vec2 sunUV = sunNDC * 0.5 + 0.5;

            if (all(greaterThan(sunUV, vec2(-0.20))) && all(lessThan(sunUV, vec2(1.20)))) {
                // Read once-per-frame sun occlusion computed by auto_exposure.comp (saves 5 depth fetches/px! GPU #M4)
                float vis = clamp(exposureData.sunVisibility, 0.0, 1.0);

                float screenFade = 1.0 - smoothstep(0.55, 1.05, length(sunUV - 0.5) * 1.45);
                float weatherOcc = 1.0 - clamp(scene.weatherParams.x * 0.90 + scene.weatherParams.z * 0.85, 0.0, 0.95);
                float sunEnergy = vis * sunUp * screenFade * weatherOcc * clamp(scene.sunDirIntensity.w * 0.14, 0.0, 1.2);

                if (sunEnergy > 0.002) {
                    vec3 sunCol = scene.sunColorTimeOfDay.rgb;

                    // A. Subtle 6-blade diffraction starburst + soft solar corona
                    vec2 toSun = (uv - sunUV) * vec2(aspect, 1.0);
                    float distSun = length(toSun);
                    float angle = atan(toSun.y, toSun.x);
                    float blades = pow(abs(cos(angle * 3.0)), 22.0);
                    float starburst = blades * exp(-distSun * 9.5) * 0.22;
                    float corona = exp(-distSun * 14.0) * 0.20;
                    flare += sunCol * (starburst + corona) * sunEnergy;

                    // B. 3 Delicate Chromatic-Dispersed Optical Aperture Ghosts
                    vec2 ghostAxis = vec2(0.5) - sunUV;
                    const float ghostDisp[3] = float[](0.55, 1.18, 1.82);
                    const float ghostRad[3]  = float[](0.048, 0.072, 0.095);
                    const float ghostGain[3] = float[](0.065, 0.045, 0.038);
                    const vec3  ghostTint[3] = vec3[](
                        vec3(1.00, 0.84, 0.62),
                        vec3(0.68, 0.90, 1.00),
                        vec3(0.88, 0.72, 0.96)
                    );

                    vec2 axisDir = normalize(ghostAxis + vec2(1e-5));
                    for (int g = 0; g < 3; ++g) {
                        vec2 gPos = sunUV + ghostAxis * ghostDisp[g];
                        float rD = length(((uv + axisDir * 0.005) - gPos) * vec2(aspect, 1.0));
                        float gD = length(( uv                    - gPos) * vec2(aspect, 1.0));
                        float bD = length(((uv - axisDir * 0.005) - gPos) * vec2(aspect, 1.0));
                        float rad = ghostRad[g];
                        vec3 disc = vec3(
                            smoothstep(rad, rad * 0.25, rD),
                            smoothstep(rad, rad * 0.25, gD),
                            smoothstep(rad, rad * 0.25, bD)
                        );
                        flare += disc * ghostTint[g] * sunCol * (ghostGain[g] * sunEnergy);
                    }

                    // C. Subtle Chromatic Optical Halo Ring
                    vec2 haloCenter = vec2(0.5) + ghostAxis * 0.45;
                    float hDist = length((uv - haloCenter) * vec2(aspect, 1.0));
                    float haloR = 0.24;
                    vec3 haloRing = vec3(
                        exp(-pow2((hDist - (haloR + 0.006)) * 34.0)),
                        exp(-pow2((hDist -  haloR         ) * 34.0)),
                        exp(-pow2((hDist - (haloR - 0.006)) * 34.0))
                    );
                    flare += haloRing * sunCol * (0.045 * sunEnergy);
                }
            }
        }
    }

    return flare;
}

float filmGrainHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec2 lensHash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

// ============================================================================
// Simple, Sparse Refractive Camera-Lens Raindrops with Random Sliding & Fading Streaks
//   - Only a few larger, crystal-clear refractive water drops across the lens (2 sparse layers)
//   - Each drop spawns randomly, gathers briefly, then randomly breaks free & slides straight down (+Y)
//   - Sliding drops leave a narrow refractive wet streak (+ 1-2 micro-beads) that smoothly fades away
//   Returns: xy = optical dome refraction normal, z = edge/meniscus shadow mask, w = crisp Fresnel glint
// ============================================================================
vec4 evalSparseLensDropLayer(vec2 uvA, float time, vec2 gridScale, float baseRad, float occupancy, float seedOff) {
    vec2 st = uvA * gridScale;
    vec2 id = floor(st);
    vec2 gv = fract(st) - 0.5; // Cell-local [-0.5 .. +0.5] (+Y is DOWN in Vulkan UV)

    // Independent per-cell cycle so each cell periodically spawns a brand-new drop at a new random spot
    vec2 cellSeed = lensHash22(id + vec2(seedOff, seedOff * 1.618));
    float cycleDur = mix(5.5, 9.5, cellSeed.y);
    float rawCycle = time / cycleDur + cellSeed.x * 7.13;
    float cycleIdx = floor(rawCycle);
    float age      = fract(rawCycle);

    vec2 rA = lensHash22(id + vec2(cycleIdx * 13.37 + seedOff, cycleIdx * 5.71));
    vec2 rB = lensHash22(id + vec2(cycleIdx * 29.11 + seedOff * 2.1, cycleIdx * 11.93));

    // Sparse occupancy so only a handful of drops exist on the lens at once
    if (rA.x > occupancy) return vec4(0.0);

    // Random spawn position inside upper portion of cell (with generous margin from edges)
    float xBase  = (rA.y - 0.5) * 0.52;
    float yStart = mix(-0.36, -0.04, rB.x);

    // ~75% of drops randomly break surface tension and slide downward; others dwell and evaporate
    bool willSlide  = (rB.y > 0.25);
    float slideStart = mix(0.14, 0.44, fract(rA.x * 17.3));
    float slideDur   = mix(0.24, 0.38, fract(rB.x * 13.7));
    float slideEnd   = min(slideStart + slideDur, 0.86);
    float slideDist  = willSlide ? mix(0.32, 0.66, fract(rB.y * 19.1)) : 0.0;

    float slideT = clamp((age - slideStart) / max(slideEnd - slideStart, 0.05), 0.0, 1.0);
    // Gravity acceleration curve: slow breakaway -> brisk slide -> gentle deceleration
    float slideEase = slideT * slideT * (2.4 - 1.4 * slideT);
    float yHead = yStart + slideDist * slideEase;

    // Gentle organic horizontal meander as the drop runs vertically down the glass
    float wiggleAmp = willSlide ? 0.048 : 0.0;
    float xHead = xBase + (sin(yHead * 13.5 + rA.y * 19.0) * 0.72 + sin(yHead * 27.0 + rB.x * 11.0) * 0.28) * wiggleAmp * slideEase;

    // Smooth spawn-in and end-of-life evaporation
    float spawnEnv = smoothstep(0.0, 0.08, age);
    float endEnv   = 1.0 - smoothstep(0.84, 0.99, age);
    float lifeEnv  = spawnEnv * endEnv;
    if (lifeEnv < 0.002) return vec4(0.0);

    // Distance slid so far drives progressive teardrop stretching & eventual fade-out when stretched too far!
    float traveled = yHead - yStart;
    float stretch01 = willSlide ? clamp(slideEase, 0.0, 1.0) : 0.0;
    // Fade drop head away smoothly as it stretches too far & depletes its water volume into the streak
    float stretchFade = willSlide ? (1.0 - smoothstep(0.45, 0.96, stretch01)) : 1.0;
    float headAlpha = lifeEnv * stretchFade;

    // Convert cell-local offset into exact isotropic screen-height units
    vec2 relHead = (gv - vec2(xHead, yHead)) / gridScale;
    float R = baseRad * mix(0.80, 1.24, fract(rA.y * 23.7)) * spawnEnv * mix(1.0, 0.80, stretch01);

    // Asymmetric teardrop stretch as drop slides:
    //   - Bottom leading belly (relHead.y >= 0) stays compact & rounded
    //   - Upper tail (relHead.y < 0) elongates up to ~3x vertically into a sleek stretched water rivulet
    //   - Width narrows progressively to conserve volume as it stretches out!
    float yStretchFactor = (relHead.y < 0.0)
        ? mix(0.92, 0.28, stretch01)
        : mix(0.96, 0.72, stretch01);
    float xThinFactor = mix(1.0, 1.68, stretch01);
    vec2 shapeRel = vec2(relHead.x * xThinFactor, relHead.y * yStretchFactor);
    // Natural teardrop taper: fuller bottom belly, slender pinched upper tail
    float tailTaper = mix(1.08 + 0.42 * stretch01, 0.92, smoothstep(-R * (1.2 + 1.8 * stretch01), R * 0.8, relHead.y));
    shapeRel.x *= tailTaper;

    float dHead = length(shapeRel);
    float rNorm = dHead / max(R, 1e-4);

    vec2 outNorm = vec2(0.0);
    float outEdgeShadow = 0.0;
    float outGlint = 0.0;

    // 1. Refractive Water Drop Head (stretches into an elongated teardrop as it slides, fades when over-stretched)
    if (rNorm < 1.0 && headAlpha > 0.005) {
        float domeMask = smoothstep(1.0, 0.80, rNorm) * headAlpha;
        // True hemispherical refraction gradient (strong convex water lens bending the scene behind it!)
        float zDome = sqrt(max(1.0 - rNorm * rNorm, 0.02));
        outNorm = (shapeRel / max(R * (0.45 + 0.55 * zDome), 1e-4)) * domeMask;

        // Crisp dark total-internal-reflection meniscus right around the outer rim of the drop
        outEdgeShadow = smoothstep(0.68, 0.94, rNorm) * domeMask * 0.22;

        // Clean single top-left sky Fresnel crescent catchlight (subtle, transparent on dark glass)
        float specTop = smoothstep(0.46, 0.08, length((shapeRel / max(R, 1e-4)) + vec2(0.34, 0.36)));
        float rimArc  = smoothstep(0.65, 0.94, rNorm) * clamp(-shapeRel.y / max(R, 1e-4), 0.0, 1.0) * 0.32;
        outGlint = (specTop * 0.72 + rimArc) * domeMask;
    }

    // 2. Narrow Fading Wet Streak Trailing Behind a Sliding Drop (strictly between yStart and yHead)
    if (willSlide && traveled > 0.015 && gv.y >= yStart && gv.y < yHead) {
        // How close this pixel is to the head (1.0 right behind head -> 0.0 at origin yStart)
        float posFrac = clamp((gv.y - yStart) / max(traveled, 1e-4), 0.0, 1.0);
        // Streak fades both behind the head AND as the over-stretched drop finishes fading out!
        float postSlideFade = 1.0 - smoothstep(mix(slideStart, slideEnd, 0.65), min(slideEnd + 0.16, 0.98), age);
        float trailFade = pow(posFrac, 1.35) * postSlideFade * endEnv;

        if (trailFade > 0.01) {
            float trailEase = clamp((gv.y - yStart) / max(slideDist, 1e-4), 0.0, 1.0);
            float xTrail = xBase + (sin(gv.y * 13.5 + rA.y * 19.0) * 0.72 + sin(gv.y * 27.0 + rB.x * 11.0) * 0.28) * wiggleAmp * trailEase;
            float dx = (gv.x - xTrail) / gridScale.x;

            // Slender wet track tapering behind the stretched drop head
            float halfW = (R / xThinFactor) * mix(0.18, 0.48, posFrac) * (0.86 + 0.14 * sin(gv.y * 30.0 + rB.y * 12.0));
            float adx = abs(dx);
            if (adx < halfW) {
                float trackMask = smoothstep(halfW, halfW * 0.25, adx) * trailFade;
                // Cylindrical horizontal refraction across the wet streak (fades smoothly as trail dries)
                vec2 trackNorm = vec2((dx / max(halfW, 1e-4)) * 0.65, 0.10) * trackMask;
                outNorm += trackNorm * (1.0 - clamp(length(outNorm), 0.0, 1.0));
                outEdgeShadow = max(outEdgeShadow, smoothstep(halfW * 0.45, halfW * 0.92, adx) * trackMask * 0.08);
                outGlint = max(outGlint, smoothstep(halfW * 0.65, 0.0, abs(dx + halfW * 0.26)) * trackMask * 0.16);
            }
        }
    }

    return vec4(outNorm, outEdgeShadow, outGlint);
}

vec4 evalScreenRaindrops(vec2 uv, float aspect) {
    float rain = clamp(scene.weatherParams.x, 0.0, 1.0);
    // Attenuate camera lens raindrops when sheltered inside enterable halls or under bridge spans (Graphics #8)
    if (rain < 0.04 || isInsideRoofOrBridge(scene.cameraPosTime.xyz)) return vec4(0.0);

    float time = scene.cameraPosTime.w;
    vec2 uvA = vec2(uv.x * aspect, uv.y);

    // Just 2 sparse layers -> ~6-9 larger refractive drops on screen at once, clean & uncluttered!
    vec4 heroDrops = evalSparseLensDropLayer(uvA, time, vec2(3.4, 1.35), 0.022, rain * 0.42, 13.7);
    vec4 midDrops  = evalSparseLensDropLayer(uvA, time, vec2(4.9, 1.85), 0.014, rain * 0.30, 57.3);

    vec2 totalNorm   = heroDrops.xy + midDrops.xy * 0.78;
    float totalEdge  = clamp(heroDrops.z + midDrops.z * 0.75, 0.0, 0.35);
    float totalGlint = clamp(heroDrops.w + midDrops.w * 0.80, 0.0, 1.0);
    return vec4(totalNorm * rain, totalEdge * rain, totalGlint * rain);
}

vec3 computeFinalSrgb(vec2 uv, float aspect, out vec3 outBloom, out vec3 outGlareFlare) {
    // Clean refractive camera-lens water drops & fading vertical streaks during rainy weather
    vec4 lensDrop = evalScreenRaindrops(uv, aspect);
    vec2 refractShift = lensDrop.xy * vec2(0.042 / max(aspect, 0.5), 0.042);
    vec2 sampleUV = clamp(uv - refractShift, vec2(0.001), vec2(0.999));

    vec2 centered = sampleUV - 0.5;
    float r2 = dot(centered, centered);
    vec2 caOffset = centered * (r2 * 0.0028) + lensDrop.xy * 0.0022;

    vec3 hdr;
    hdr.r = textureLod(uTaaHistoryTex, clamp(sampleUV + caOffset, vec2(0.001), vec2(0.999)), 0.0).r;
    hdr.g = textureLod(uTaaHistoryTex, sampleUV, 0.0).g;
    hdr.b = textureLod(uTaaHistoryTex, clamp(sampleUV - caOffset, vec2(0.001), vec2(0.999)), 0.0).b;
    hdr = max(hdr, vec3(0.0));

    // Subtle AMD FidelityFX RCAS contrast-adaptive sharpening (0.22) before tonemapping (Graphics #10)
    vec2 invRes = 1.0 / max(scene.jitterResolution.zw, vec2(1.0));
    hdr = applyFfxRCAS(hdr, sampleUV, invRes, 0.22);

    // Crisp optical meniscus rim shading & subtle Fresnel catchlight on refractive drops (zero muddy blur!)
    if (lensDrop.z > 0.002 || lensDrop.w > 0.002) {
        hdr *= (1.0 - lensDrop.z);
        vec3 dropHighlight = (scene.skyHorizonColor.rgb * 0.45 + vec3(0.28, 0.35, 0.46) + vec3(0.75, 0.85, 1.05) * scene.weatherParams.w) * (lensDrop.w * 0.20);
        hdr += dropHighlight;
    }

    outBloom = max(textureLod(uBloomTex, sampleUV, 0.0).rgb, vec3(0.0));
    vec3 anamorphic = (scene.featureFlags2.x > 0.5) ? evalAnamorphicGlare(sampleUV) : vec3(0.0);
    vec3 lensFlare  = (scene.featureFlags2.x > 0.5) ? evalPhysicalLensFlare(sampleUV, aspect) : vec3(0.0);
    outGlareFlare = anamorphic + lensFlare;

    vec3 combinedHDR = hdr + outBloom * 0.10 + outGlareFlare;

    float adaptedExp = (scene.featureFlags2.y > 0.5) ? exposureData.adaptedExposure : 1.0;
    if (!(adaptedExp > 0.02 && adaptedExp < 50.0) || isnan(adaptedExp)) {
        adaptedExp = 1.0;
    }
    float totalExposure = adaptedExp * exp2(scene.featureFlags2.w);
    vec3 exposed = combinedHDR * totalExposure;

    float vig = clamp(1.0 - r2 * 0.45, 0.62, 1.0);
    vig = vig * vig;
    exposed *= mix(1.0, vig, 0.45);

    // AgX Filmic Tonemapping (outputs display sRGB directly!) -> Film Grain + 1-LSB Triangular Blue-Noise Dithering (Graphics #23)
    vec3 srgb = agxTonemap(exposed);

    float grain = (filmGrainHash(gl_FragCoord.xy + vec2(float(scene.frameIndex % 128u) * 19.3, float(scene.frameIndex % 64u) * 7.1)) - 0.5) * 0.010;
    vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 17.0, float(scene.frameIndex % 64u) * 29.0)) / vec2(textureSize(uBlueNoise, 0));
    vec2 bn = texture(uBlueNoise, bnUV).rg;
    float triDither = (bn.r + bn.g - 1.0) * (1.0 / 255.0);
    return clamp(srgb + vec3(grain + triDither), 0.0, 1.0);
}

// Evaluate any of the 15 Offscreen & Post-Processing Debug Views at UV
vec3 evalDebugView(uint mode, vec2 uv, float aspect) {
    vec3 bloomTmp, glareTmp;
    if (mode == 0u) {
        return computeFinalSrgb(uv, aspect, bloomTmp, glareTmp);
    } else if (mode == 1u) {
        // G-Buffer Albedo (sRGB)
        return linearToSRGB(texture(uGBufAlbedo, uv).rgb);
    } else if (mode == 2u) {
        // G-Buffer World Normals
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) return vec3(0.05, 0.06, 0.09);
        return clamp(normalize(texture(uGBufNormal, uv).xyz) * 0.5 + 0.5, 0.0, 1.0);
    } else if (mode == 3u) {
        // G-Buffer PBR Material: R=Roughness, G=Metallic, B=Clearcoat
        float rough = texture(uGBufNormal, uv).a;
        vec4 mat = texture(uGBufMaterial, uv);
        return vec3(rough, mat.r, mat.a);
    } else if (mode == 4u) {
        // G-Buffer Emissive & Building Interiors Radiance
        vec3 alb = texture(uGBufAlbedo, uv).rgb;
        float em = texture(uGBufMaterial, uv).g * 12.0;
        return linearToSRGB(agxTonemap(alb * em));
    } else if (mode == 5u) {
        // G-Buffer Motion Vectors (TAA Velocity)
        vec2 vel = texture(uGBufVelocity, uv).rg;
        return vec3(abs(vel.x) * 45.0, abs(vel.y) * 45.0, length(vel) * 20.0);
    } else if (mode == 6u) {
        // Linearized Scene Depth (log visualization)
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) return vec3(0.0);
        float linZ = linearizeDepth(d);
        float vis = 1.0 - clamp(log2(max(linZ, 0.25)) / log2(800.0), 0.0, 1.0);
        return vec3(vis);
    } else if (mode == 7u) {
        // GTAO / SSAO (Blurred)
        return vec3(texture(uSsaoTex, uv).r);
    } else if (mode == 8u) {
        // SDSM CSM Cascade Split Heatmap (Green=C0, Yellow=C1, Orange=C2, Red=C3)
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) return vec3(0.05, 0.06, 0.09);
        float z = linearizeDepth(d);
        vec4 s = cascades.splitDepths;
        vec3 base = linearToSRGB(texture(uGBufAlbedo, uv).rgb) * 0.35;
        vec3 tint = (z < s.x) ? vec3(0.15, 0.95, 0.35) :
                    (z < s.y) ? vec3(0.95, 0.90, 0.15) :
                    (z < s.z) ? vec3(1.00, 0.48, 0.12) :
                    (z < s.w) ? vec3(0.95, 0.18, 0.22) : vec3(0.35, 0.35, 0.45);
        return mix(base, tint, 0.65);
    } else if (mode == 9u) {
        // Screen-Space Reflections (SSR RGB)
        vec4 ssr = texture(uSsrTex, uv);
        return linearToSRGB(agxTonemap(ssr.rgb * ssr.a));
    } else if (mode == 10u) {
        // SSR Confidence Mask (Alpha)
        return vec3(texture(uSsrTex, uv).a);
    } else if (mode == 11u) {
        // Dynamic 3D GI Probe Irradiance (or Reflection Cubemap on sky!)
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) {
            vec3 farW = reconstructWorldPos(uv, 0.9999);
            vec3 dir = normalize(farW - scene.cameraPosTime.xyz);
            return linearToSRGB(agxTonemap(textureLod(uEnvProbeCube, dir, 0.0).rgb));
        }
        vec3 wp = reconstructWorldPos(uv, d);
        vec3 wn = normalize(texture(uGBufNormal, uv).xyz);
        return linearToSRGB(agxTonemap(sampleDynamicGI(wp, wn) * 1.6));
    } else if (mode == 12u) {
        // HDR Bloom Buffer
        vec3 b = max(texture(uBloomTex, uv).rgb, vec3(0.0));
        return linearToSRGB(agxTonemap(b * 1.5));
    } else if (mode == 13u) {
        // Glare & Physical Lens Flare Isolation
        vec3 g = evalAnamorphicGlare(uv) + evalPhysicalLensFlare(uv, aspect);
        return linearToSRGB(agxTonemap(g * 4.0));
    } else if (mode == 14u) {
        // 4-Cascade Shadow Map (2x2 CSM Atlas)
        vec2 qUV = fract(uv * 2.0);
        int cIdx = (uv.x >= 0.5 ? 1 : 0) + (uv.y >= 0.5 ? 2 : 0);
        float sd = texture(uCsmShadowMap, vec3(qUV, float(cIdx))).r;
        // Thin border lines between quadrants
        if (abs(uv.x - 0.5) < 0.002 || abs(uv.y - 0.5) < 0.002) return vec3(1.0, 0.85, 0.2);
        return vec3(pow(clamp(sd, 0.0, 1.0), 0.7));
    } else if (mode == 15u) {
        // Mode 15: 2x2 Split-Screen Inspector (TL=Final, TR=SSAO, BL=SSR, BR=Bloom+Glare)
        if (abs(uv.x - 0.5) < 0.002 || abs(uv.y - 0.5) < 0.002) return vec3(1.0, 0.85, 0.2);
        vec2 qUV = fract(uv * 2.0);
        if (uv.x < 0.5 && uv.y < 0.5) return computeFinalSrgb(qUV, aspect, bloomTmp, glareTmp);
        if (uv.x >= 0.5 && uv.y < 0.5) return vec3(texture(uSsaoTex, qUV).r);
        if (uv.x < 0.5 && uv.y >= 0.5) {
            vec4 ssr = texture(uSsrTex, qUV);
            return linearToSRGB(agxTonemap(ssr.rgb * ssr.a));
        }
        vec3 b = max(texture(uBloomTex, qUV).rgb, vec3(0.0));
        vec3 g = evalAnamorphicGlare(qUV) + evalPhysicalLensFlare(qUV, aspect);
        return linearToSRGB(agxTonemap(b * 0.6 + g * 3.0));
    } else if (mode == 16u) {
        // Mode 16: Half-Res SIGGRAPH Temporal Volumetric Cloud Buffer (RGB=Radiance, Checker=Transmittance)
        vec4 cl = texture(uCloudTex, uv);
        vec3 skyBg = vec3(0.06, 0.10, 0.18);
        return linearToSRGB(agxTonemap(skyBg * cl.a + cl.rgb));
    } else if (mode == 17u) {
        // Mode 17: World-Space Wetness & Puddle Map (R=PuddleBasin, G=Porosity, B=Active Puddle Mask)
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) {
            // Show top-down 1024x1024 Wetness Map texture on sky pixels!
            vec4 wm = texture(uWetnessMapTex, uv);
            return vec3(wm.r, wm.g * 0.65, wm.a);
        }
        vec3 wp = reconstructWorldPos(uv, d);
        vec2 wetUV = clamp((wp.xz - scene.terrainParams.xy) * scene.terrainParams.w, vec2(0.0), vec2(1.0));
        vec4 wm = texture(uWetnessMapTex, wetUV);
        float wet = scene.weatherParams.y;
        float puddleMask = smoothstep(1.0 - wet * 0.88 - 0.16, 1.0 - wet * 0.88 + 0.14, wm.r) * smoothstep(0.18, 0.55, wet);
        return vec3(wm.r * 0.45, wm.g * wet * 0.55, clamp(puddleMask + wet * 0.25, 0.0, 1.0));
    } else {
        // Mode 18: Runtime Virtual Texture (RVT) Pages & Physical Tile Cache Inspector!
        // Mip-level color palette: M0=Cyan (2.5cm), M1=Green (5cm), M2=Yellow (10cm), M3=Orange (20cm), M4=Red (40cm), M5+=Magenta
        vec3 mipCols[6] = vec3[6](
            vec3(0.08, 0.92, 0.98), // Mip 0 (finest 2.5cm/texel)
            vec3(0.16, 0.90, 0.36), // Mip 1 (5cm/texel)
            vec3(0.92, 0.92, 0.18), // Mip 2 (10cm/texel)
            vec3(0.98, 0.54, 0.12), // Mip 3 (20cm/texel)
            vec3(0.95, 0.20, 0.24), // Mip 4 (40cm/texel)
            vec3(0.76, 0.22, 0.92)  // Mip 5..8 (coarse)
        );

        // Right-side square Picture-in-Picture (PIP) panels: Top = 4096^2 Physical Cache, Bottom = 256^2 Page Table
        float pipH = 0.285;
        float pipW = pipH / max(aspect, 0.5);
        float padX = 0.018;
        float x0 = 1.0 - padX - pipW;
        float x1 = 1.0 - padX;
        float yTop0 = 0.255;
        float yTop1 = yTop0 + pipH;
        float yBot0 = yTop1 + 0.042;
        float yBot1 = yBot0 + pipH;

        // PIP 1: Live 4096x4096 Physical Tile Cache (16x16 x 256^2 tiles)
        if (uv.x >= x0 && uv.x <= x1 && uv.y >= yTop0 && uv.y <= yTop1) {
            vec2 puv = vec2((uv.x - x0) / pipW, (uv.y - yTop0) / pipH);
            float b = max(step(puv.x, 0.012), max(step(0.988, puv.x), max(step(puv.y, 0.012), step(0.988, puv.y))));
            if (b > 0.5) return vec3(0.20, 0.90, 0.98);
            vec3 physAlb = linearToSRGB(texture(uRvtPhysAlbedo, puv).rgb);
            vec2 slotF = fract(puv * 16.0);
            float slotLine = max(step(slotF.x, 0.035), step(slotF.y, 0.035));
            return mix(physAlb, vec3(0.08, 0.12, 0.16), slotLine * 0.65);
        }

        // PIP 2: Live 256x256 Indirection Page Table (colored by resident mip + camera marker)
        if (uv.x >= x0 && uv.x <= x1 && uv.y >= yBot0 && uv.y <= yBot1) {
            vec2 puv = vec2((uv.x - x0) / pipW, (uv.y - yBot0) / pipH);
            float b = max(step(puv.x, 0.012), max(step(0.988, puv.x), max(step(puv.y, 0.012), step(0.988, puv.y))));
            if (b > 0.5) return vec3(1.00, 0.80, 0.22);
            uvec4 pt = texelFetch(uRvtPageTable, clamp(ivec2(puv * 256.0), ivec2(0), ivec2(255)), 0);
            uint mipIdx = min(pt.b, 5u);
            float slotHash = fract(sin(dot(vec2(pt.rg), vec2(12.9898, 78.233))) * 43758.5453);
            vec3 col = (pt.a > 0u) ? (mipCols[mipIdx] * (0.78 + 0.30 * slotHash)) : vec3(0.06, 0.07, 0.10);
            float pages = 256.0 / exp2(float(min(pt.b, 8u)));
            vec2 pf = fract(puv * pages);
            float gLine = max(step(pf.x, 0.06), step(pf.y, 0.06));
            col = mix(col, vec3(0.04, 0.06, 0.08), gLine * 0.45);
            // Bright white crosshair showing camera's live virtual UV position
            vec2 camVirtUV = clamp((scene.cameraPosTime.xz - scene.terrainParams.xy) * scene.terrainParams.w, vec2(0.0), vec2(1.0));
            vec2 dc = abs(puv - camVirtUV);
            if ((dc.x < 0.006 && dc.y < 0.032) || (dc.y < 0.006 && dc.x < 0.032)) return vec3(1.0);
            return col;
        }

        // Main 3D Viewport: Overlay live resident RVT virtual pages + mip heatmap onto terrain & ground surfaces!
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) {
            return computeFinalSrgb(uv, aspect, bloomTmp, glareTmp) * 0.45;
        }
        vec3 wp = reconstructWorldPos(uv, d);
        vec3 wn = normalize(texture(uGBufNormal, uv).xyz);
        vec3 baseAlb = linearToSRGB(texture(uGBufAlbedo, uv).rgb);
        vec2 virtUV = (wp.xz - scene.terrainParams.xy) * scene.terrainParams.w;

        bool onDomain = all(greaterThanEqual(virtUV, vec2(0.0))) && all(lessThanEqual(virtUV, vec2(1.0)));
        if (onDomain && wn.y > 0.35 && wp.y < 140.0) {
            uvec4 pt = texelFetch(uRvtPageTable, clamp(ivec2(virtUV * 256.0), ivec2(0), ivec2(255)), 0);
            uint mipIdx = min(pt.b, 5u);
            float pagesPerAxis = 256.0 / exp2(float(min(pt.b, 8u)));
            vec2 pf = fract(virtUV * pagesPerAxis);
            float bw = clamp(0.025 + float(pt.b) * 0.006, 0.025, 0.075);
            float isEdge = max(max(step(pf.x, bw), step(1.0 - bw, pf.x)), max(step(pf.y, bw), step(1.0 - bw, pf.y)));
            float slotTint = 0.84 + 0.24 * fract(sin(dot(vec2(pt.rg), vec2(12.9898, 78.233))) * 43758.5453);
            vec3 pageCol = (pt.a > 0u) ? (mipCols[mipIdx] * slotTint) : vec3(0.25, 0.05, 0.05);
            vec3 shaded = mix(baseAlb * 0.42, pageCol, 0.70);
            return mix(shaded, vec3(0.98, 0.99, 1.0), isEdge * 0.85);
        }
        // Keep buildings, vehicles & characters recognizable as subtle dark silhouettes in context
        return baseAlb * 0.32;
    }
}

void main() {
    vec2 res = max(scene.jitterResolution.zw, vec2(1.0));
    float aspect = res.x / res.y;
    vec3 color = evalDebugView(scene.debugViewMode, vUV, aspect);
    outColor = vec4(color, 1.0);
}
