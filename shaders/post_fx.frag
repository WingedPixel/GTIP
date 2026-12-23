#version 460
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

// Fitted ACES Filmic Tone Mapping (Stephen Hill RRT + ODT)
vec3 acesFilmic(vec3 x) {
    const mat3 ACESInputMat = mat3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777
    );
    const mat3 ACESOutputMat = mat3(
         1.60475, -0.10208, -0.00327,
        -0.53108,  1.10813, -0.07276,
        -0.07367, -0.00605,  1.07602
    );
    vec3 v = ACESInputMat * max(x, vec3(0.0));
    vec3 a = v * (v + 0.0245786) - 0.000090537;
    vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return clamp(ACESOutputMat * (a / b), 0.0, 1.0);
}

// Accurate IEC 61966-2-1 linear -> sRGB transfer
vec3 linearToSRGB(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

// Smooth, Subtle Continuous Anamorphic Horizontal Glare (strictly high-energy sources, ZERO ghosted copies!)
vec3 evalAnamorphicGlare(vec2 uv) {
    vec3 streak = vec3(0.0);
    float weightSum = 0.0;
    const int TAPS = 8;
    // Tightly spaced continuous Gaussian kernel (total half-width 0.036 UV = smooth continuous streak)
    for (int i = -TAPS; i <= TAPS; ++i) {
        float fi = float(i) / float(TAPS);
        vec2 sUV = clamp(uv + vec2(fi * 0.036, 0.0), vec2(0.001), vec2(0.999));
        vec3 b = texture(uBloomTex, sUV).rgb;
        // High threshold (2.2 HDR) so ONLY genuine ultra-bright sources (sun, headlights, sirens, muzzle flash) streak
        vec3 bright = max(b - vec3(2.2), vec3(0.0));
        float w = exp(-fi * fi * 4.5);
        streak += bright * w;
        weightSum += w;
    }
    streak /= max(weightSum, 1e-4);
    // Delicate cinema anamorphic lens coating tint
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
                float vis = 0.0;
                const vec2 occOff[5] = vec2[](
                    vec2( 0.0,    0.0),
                    vec2( 0.007,  0.0),
                    vec2(-0.007,  0.0),
                    vec2( 0.0,    0.007),
                    vec2( 0.0,   -0.007)
                );
                for (int k = 0; k < 5; ++k) {
                    vec2 testUV = sunUV + occOff[k];
                    if (all(greaterThanEqual(testUV, vec2(0.0))) && all(lessThanEqual(testUV, vec2(1.0)))) {
                        float d = texture(uDepthTex, testUV).r;
                        vis += step(0.9992, d);
                    }
                }
                vis *= 0.2;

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
                        exp(-pow((hDist - (haloR + 0.006)) * 34.0, 2.0)),
                        exp(-pow((hDist -  haloR         ) * 34.0, 2.0)),
                        exp(-pow((hDist - (haloR - 0.006)) * 34.0, 2.0))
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
// Physically Modelled Camera Lens Raindrop Splats & Running Rivulets
//   - Layer A: Sudden impact splats (pop-in splash ring + beaded water drop + gradual evaporation)
//   - Layer B/C: Dual-scale gravity-driven sliding drops leaving beaded micro-droplet trails
//   Returns: xy = hemispherical normal offset for optical refraction, z = drop/trail mask, w = splash rim glint
// ============================================================================
vec4 evalLensRunningLayer(vec2 uvAspect, float time, vec2 gridScale, float seedOff, float density) {
    vec2 st = uvAspect * gridScale;
    // Slow vertical slide of cells downward (+Y is down in Vulkan screen UV!)
    float tSlide = time * 0.26;
    st.y -= tSlide;

    vec2 id = floor(st);
    vec2 gv = fract(st) - 0.5;

    vec2 rnd = lensHash22(id + vec2(seedOff, seedOff * 1.73));
    if (rnd.x > density) return vec4(0.0);

    float t = fract(time * (0.24 + 0.18 * rnd.y) + rnd.x * 6.2831);
    // Drop sticks briefly, then accelerates downward with organic horizontal wiggle!
    float movePhase = clamp((t - 0.18) / 0.82, 0.0, 1.0);
    float dropY = mix(-0.38, 0.42, movePhase * movePhase * (3.0 - 2.0 * movePhase));
    float wiggle = sin(uvAspect.y * 18.0 + rnd.x * 19.0) * 0.12 + sin(uvAspect.y * 37.0 + rnd.y * 11.0) * 0.05;
    float dropX = (rnd.x - 0.5) * 0.52 + wiggle * (0.35 + 0.65 * movePhase);

    // Main elongated sliding water droplet (teardrop silhouette)
    vec2 p = gv - vec2(dropX, dropY);
    vec2 pDrop = vec2(p.x * 1.05, p.y * 0.72);
    float dDrop = length(pDrop);
    float dropRad = mix(0.11, 0.165, rnd.y) * smoothstep(0.0, 0.08, t) * (1.0 - smoothstep(0.86, 1.0, t));
    float dropMask = smoothstep(dropRad, dropRad * 0.48, dDrop);
    vec2 dropNorm = (dropMask > 0.001) ? (pDrop / max(dropRad, 1e-4)) * dropMask : vec2(0.0);

    // Beaded residual micro-droplet trail left ABOVE the sliding drop (gv.y < dropY)
    float trailMask = 0.0;
    vec2 trailNorm = vec2(0.0);
    if (gv.y < dropY && gv.y > -0.44) {
        float trailFade = smoothstep(-0.44, dropY, gv.y) * (1.0 - smoothstep(0.82, 1.0, t));
        float subY = fract(gv.y * 7.5 + rnd.y * 3.0) - 0.5;
        vec2 pBead = vec2((gv.x - dropX) * 1.45, subY * 0.24);
        float beadR = 0.075 * trailFade;
        float bMask = smoothstep(beadR, beadR * 0.35, length(pBead)) * trailFade;
        trailMask = bMask * 0.65;
        trailNorm = (bMask > 0.001) ? (pBead / max(beadR, 1e-4)) * trailMask * 0.6 : vec2(0.0);
    }

    float glint = smoothstep(dropRad * 0.85, dropRad * 0.18, length(pDrop + vec2(dropRad * 0.28, dropRad * 0.28))) * dropMask;
    return vec4(dropNorm + trailNorm, clamp(dropMask + trailMask, 0.0, 1.0), glint);
}

vec4 evalLensSplatLayer(vec2 uvAspect, float time, float gridN, float seedOff, float density) {
    vec2 st = uvAspect * gridN;
    vec2 id = floor(st);
    vec2 gv = fract(st) - 0.5;

    vec2 rnd = lensHash22(id + vec2(seedOff, seedOff * 2.17));
    if (rnd.x > density) return vec4(0.0);

    // Repeating impact life cycle: sudden splat -> glistening drop -> smooth evaporation
    float speed = 0.38 + 0.32 * rnd.y;
    float cycle = floor(time * speed + rnd.x * 13.7);
    float age   = fract(time * speed + rnd.x * 13.7);
    vec2 cRnd = lensHash22(id + vec2(cycle * 7.13 + seedOff, cycle * 3.91));
    vec2 pos = (cRnd - 0.5) * 0.56;
    vec2 rel = gv - pos;
    float dist = length(rel);

    // Organic slightly non-circular splat shape
    float ang = atan(rel.y, rel.x);
    float wob = 1.0 + 0.12 * sin(ang * 3.0 + cRnd.x * 6.28) + 0.08 * cos(ang * 5.0 - cRnd.y * 6.28);
    float baseR = mix(0.075, 0.145, cRnd.y) * wob;

    // Pop-in growth + gradual shrink as water evaporates
    float lifeEnv = smoothstep(0.0, 0.035, age) * (1.0 - smoothstep(0.68, 1.0, age));
    float rad = baseR * lifeEnv;
    float dropMask = smoothstep(rad, rad * 0.42, dist) * lifeEnv;

    // Brief fast expanding splash ring right on impact (age 0..0.14)!
    float impactT = clamp(age / 0.14, 0.0, 1.0);
    float ringR = mix(baseR * 0.65, baseR * 2.15, impactT);
    float splashRing = exp(-pow((dist - ringR) * 28.0, 2.0)) * (1.0 - impactT) * smoothstep(0.0, 0.02, age);
    float crown = (0.55 + 0.45 * sin(ang * 6.0 + cRnd.x * 20.0)) * splashRing;

    vec2 norm = (dropMask > 0.001) ? (rel / max(rad, 1e-4)) * dropMask : vec2(0.0);
    float glint = smoothstep(rad * 0.85, rad * 0.15, length(rel + vec2(rad * 0.28, rad * 0.28))) * dropMask + crown * 0.85;
    return vec4(norm, clamp(dropMask + crown * 0.45, 0.0, 1.0), glint);
}

vec4 evalScreenRaindrops(vec2 uv, float aspect) {
    float rain = clamp(scene.weatherParams.x, 0.0, 1.0);
    if (rain < 0.03) return vec4(0.0);

    float time = scene.cameraPosTime.w;
    // Camera pitch reactivity: looking up into the rain collects more lens splats!
    vec3 camFwd = -vec3(scene.view[0][2], scene.view[1][2], scene.view[2][2]);
    float pitchBoost = clamp(0.85 + camFwd.y * 0.75, 0.55, 1.40);
    float effRain = clamp(rain * pitchBoost, 0.0, 1.0);

    vec2 uvA = vec2(uv.x * aspect, uv.y);

    // 2 gravity-driven sliding rivulet layers + 2 impact splat layers
    vec4 runBig   = evalLensRunningLayer(uvA, time, vec2(4.2, 2.4),  11.3, effRain * 0.72);
    vec4 runSmall = evalLensRunningLayer(uvA, time, vec2(7.8, 4.4),  37.9, effRain * 0.68);
    vec4 splatA   = evalLensSplatLayer(uvA, time, 6.5,  71.1, effRain * 0.78);
    vec4 splatB   = evalLensSplatLayer(uvA, time, 11.5, 119.7, effRain * 0.72);

    vec2 totalNorm = runBig.xy * 1.15 + runSmall.xy * 0.85 + splatA.xy * 0.95 + splatB.xy * 0.65;
    float totalMask = clamp(runBig.z + runSmall.z * 0.85 + splatA.z + splatB.z * 0.80, 0.0, 1.0);
    float totalGlint = clamp(runBig.w + runSmall.w * 0.75 + splatA.w + splatB.w * 0.70, 0.0, 1.5);
    return vec4(totalNorm * rain, totalMask * rain, totalGlint * rain);
}

vec3 computeFinalSrgb(vec2 uv, float aspect, out vec3 outBloom, out vec3 outGlareFlare) {
    // Evaluate camera-lens raindrops & splats during rainy weather!
    vec4 lensDrop = evalScreenRaindrops(uv, aspect);
    vec2 sampleUV = clamp(uv - lensDrop.xy * vec2(0.038 / max(aspect, 0.5), 0.038), vec2(0.001), vec2(0.999));

    vec2 centered = sampleUV - 0.5;
    float r2 = dot(centered, centered);
    vec2 caOffset = centered * (r2 * 0.0028) + lensDrop.xy * 0.0032;

    vec3 hdr;
    hdr.r = texture(uTaaHistoryTex, clamp(sampleUV + caOffset, vec2(0.001), vec2(0.999))).r;
    hdr.g = texture(uTaaHistoryTex, sampleUV).g;
    hdr.b = texture(uTaaHistoryTex, clamp(sampleUV - caOffset, vec2(0.001), vec2(0.999))).b;
    hdr = max(hdr, vec3(0.0));

    // Soft optical defocus & glistening sky/neon highlight inside camera-lens water drops & splats
    if (lensDrop.z > 0.01) {
        vec2 blurStep = vec2(0.0032 / max(aspect, 0.5), 0.0032) * (0.4 + 0.6 * lensDrop.z);
        vec3 wetBlur = 0.25 * (
            texture(uTaaHistoryTex, clamp(sampleUV + vec2( blurStep.x,  blurStep.y), 0.001, 0.999)).rgb +
            texture(uTaaHistoryTex, clamp(sampleUV + vec2(-blurStep.x,  blurStep.y), 0.001, 0.999)).rgb +
            texture(uTaaHistoryTex, clamp(sampleUV + vec2( blurStep.x, -blurStep.y), 0.001, 0.999)).rgb +
            texture(uTaaHistoryTex, clamp(sampleUV + vec2(-blurStep.x, -blurStep.y), 0.001, 0.999)).rgb
        );
        hdr = mix(hdr, max(wetBlur, vec3(0.0)) * 1.12, clamp(lensDrop.z * 0.52, 0.0, 0.58));
        vec3 dropHighlight = (scene.skyHorizonColor.rgb * 0.65 + vec3(0.45, 0.55, 0.72) + vec3(0.9, 1.0, 1.2) * scene.weatherParams.w) * (lensDrop.w * 0.55);
        hdr += dropHighlight;
    }

    outBloom = max(texture(uBloomTex, sampleUV).rgb, vec3(0.0));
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

    vec3 mapped = acesFilmic(exposed);
    float grain = (filmGrainHash(gl_FragCoord.xy + vec2(float(scene.frameIndex % 128u) * 19.3, float(scene.frameIndex % 64u) * 7.1)) - 0.5) * 0.010;
    mapped = clamp(mapped + vec3(grain), 0.0, 1.0);
    return linearToSRGB(mapped);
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
        return linearToSRGB(acesFilmic(alb * em));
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
        return linearToSRGB(acesFilmic(ssr.rgb * ssr.a));
    } else if (mode == 10u) {
        // SSR Confidence Mask (Alpha)
        return vec3(texture(uSsrTex, uv).a);
    } else if (mode == 11u) {
        // Dynamic 3D GI Probe Irradiance (or Reflection Cubemap on sky!)
        float d = texture(uDepthTex, uv).r;
        if (d >= 0.9999) {
            vec3 farW = reconstructWorldPos(uv, 0.9999);
            vec3 dir = normalize(farW - scene.cameraPosTime.xyz);
            return linearToSRGB(acesFilmic(textureLod(uEnvProbeCube, dir, 0.0).rgb));
        }
        vec3 wp = reconstructWorldPos(uv, d);
        vec3 wn = normalize(texture(uGBufNormal, uv).xyz);
        return linearToSRGB(acesFilmic(sampleDynamicGI(wp, wn) * 1.6));
    } else if (mode == 12u) {
        // HDR Bloom Buffer
        vec3 b = max(texture(uBloomTex, uv).rgb, vec3(0.0));
        return linearToSRGB(acesFilmic(b * 1.5));
    } else if (mode == 13u) {
        // Glare & Physical Lens Flare Isolation
        vec3 g = evalAnamorphicGlare(uv) + evalPhysicalLensFlare(uv, aspect);
        return linearToSRGB(acesFilmic(g * 4.0));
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
            return linearToSRGB(acesFilmic(ssr.rgb * ssr.a));
        }
        vec3 b = max(texture(uBloomTex, qUV).rgb, vec3(0.0));
        vec3 g = evalAnamorphicGlare(qUV) + evalPhysicalLensFlare(qUV, aspect);
        return linearToSRGB(acesFilmic(b * 0.6 + g * 3.0));
    } else if (mode == 16u) {
        // Mode 16: Half-Res SIGGRAPH Temporal Volumetric Cloud Buffer (RGB=Radiance, Checker=Transmittance)
        vec4 cl = texture(uCloudTex, uv);
        vec3 skyBg = vec3(0.06, 0.10, 0.18);
        return linearToSRGB(acesFilmic(skyBg * cl.a + cl.rgb));
    } else {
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
    }
}

void main() {
    vec2 res = max(scene.jitterResolution.zw, vec2(1.0));
    float aspect = res.x / res.y;
    vec3 color = evalDebugView(scene.debugViewMode, vUV, aspect);
    outColor = vec4(color, 1.0);
}
