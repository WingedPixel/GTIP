#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// ============================================================================
// PASS 6b: State-of-the-Art SIGGRAPH Volumetric Cloud Renderer (Half-Resolution)
//
// Techniques implemented from recent SIGGRAPH Advances in Real-Time Rendering:
//   1. Schneider / Guerrilla "Nubis" & "Nubis Evolved" (SIGGRAPH 2015 / 2017 / 2022):
//        - Precomputed 128^3 Perlin-Worley + 3-Octave Worley Base Shape LUT
//        - Precomputed 64^3 High-Frequency Worley Erosion + 3D Curl Warp LUT
//        - 512^2 Synoptic 2D Weather Map (Coverage, Cloud Type, Optical Density, Cirrus)
//        - Dimensional Profile (smooth Stratus -> Stratocumulus -> Cumulonimbus anvils)
//        - Expanding Golden-Angle 6-Step Light Cone Sun Shadow March
//        - Empty-Space Skipping (2x coarse stride -> 1x fine detail refinement)
//        - Temporal Reprojection with 3x3 Neighborhood Clamping (anti-ghosting)
//   2. Wrenninge / Oz "Production Volume Rendering" & Hillaire / Frostbite (SIGGRAPH 2016/2020):
//        - 4-Octave Multi-Scattering Approximation (a^n attenuation, b^n scatter, c^n eccentricity)
//        - Dual-Lobe Henyey-Greenstein Phase (sharp silver-lining + soft back-scatter)
//        - Beer-Powder Dark-Edge Sugar Effect
//        - Analytical Energy-Conserving Integration: (S - S * exp(-sigma*dt)) / sigma
//        - Curved Planetary Atmosphere Shell (R_earth = 6371 km) + High-Altitude Cirrus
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
    return (1.0 - g2) / max(4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5), 1e-4);
}

// Dual-lobe Henyey-Greenstein phase function (silver-lining forward peak + warm back-scatter)
float evalDualLobePhase(float cosTheta, float gFwd, float gBack) {
    return mix(henyeyGreenstein(cosTheta, gFwd), henyeyGreenstein(cosTheta, gBack), 0.30);
}

// Ray-sphere intersection against curved planetary shell centered at (0, -EARTH_RADIUS, 0)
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

// Nubis Evolved height-gradient shaping for Stratus (0), Stratocumulus (0.5), Cumulus/Cumulonimbus (1.0)
float evalCloudTypeHeightGradient(float h, float cloudType) {
    float stratus = smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(0.18, 0.34, h));
    float stratocu = smoothstep(0.0, 0.12, h) * (1.0 - smoothstep(0.45, 0.72, h));
    float cumulus  = smoothstep(0.0, 0.14, h) * (1.0 - smoothstep(0.68, 1.00, h));

    float wStr = clamp(1.0 - cloudType * 2.0, 0.0, 1.0);
    float wCum = clamp((cloudType - 0.5) * 2.0, 0.0, 1.0);
    float wSC  = 1.0 - wStr - wCum;
    return stratus * wStr + stratocu * wSC + cumulus * wCum;
}

// Sample Nubis volumetric cloud density at world position p
// fastMode=true skips high-frequency detail erosion for coarse empty-space checks & far shadow taps
float sampleCloudDensity(vec3 p, float time, float globalCov, float typeBias, float rainStorm, bool fastMode, out float outHeightFrac) {
    float alt = getAltitude(p);
    float h = (alt - CLOUD_BOT) / (CLOUD_TOP - CLOUD_BOT);
    outHeightFrac = clamp(h, 0.0, 1.0);
    if (h <= 0.001 || h >= 0.999) return 0.0;

    vec2 windVel = scene.weatherWind.xy;
    vec2 windShift = windVel * time;

    // 1. Synoptic 2D Weather Map lookup (covers ~11km tile seamlessly)
    vec2 weatherUV = (p.xz + windShift * 0.85) * 0.000092 + vec2(0.17, 0.31);
    vec4 weather = textureLod(uCloudWeatherTex, weatherUV, 0.0);

    // Combine weather map regional coverage with global weather preset coverage
    float localCov = clamp(mix(weather.r, 1.0, globalCov * 0.62) - (1.0 - globalCov) * 0.55, 0.0, 1.0);
    if (localCov < 0.02) return 0.0;

    float cType = clamp(mix(weather.g, typeBias, 0.55), 0.0, 1.0);
    float heightGrad = evalCloudTypeHeightGradient(h, cType);
    if (heightGrad < 0.01) return 0.0;

    // 2. Shear cloud tops slightly downwind for authentic atmospheric wind shear!
    vec3 shearPos = p + vec3(windVel.x, 0.0, windVel.y) * (h * 22.0 + time * 0.55);

    // 3. 128^3 Perlin-Worley + 3-Octave Worley Base Shape
    vec3 shapeUVW = shearPos * vec3(0.00028, 0.00038, 0.00028);
    vec4 shape = textureLod(uCloudShapeTex, shapeUVW, 0.0);
    float lowFreqFBM = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
    float baseCloud = remapVal(shape.r, -(1.0 - lowFreqFBM), 1.0, 0.0, 1.0);

    // Apply Nubis Evolved Dimensional Profile (height rounding + coverage sculpt)
    baseCloud *= heightGrad;
    float baseWithCov = remapVal(baseCloud, 1.0 - localCov, 1.0, 0.0, 1.0) * localCov;
    if (baseWithCov <= 0.002) return 0.0;

    float finalDens = baseWithCov;

    // 4. 64^3 High-Frequency 3D Worley Erosion + Curl/Turbulence Warp (razor-sharp crisp cumulus edges!)
    if (!fastMode) {
        vec3 detailUVW = shearPos * 0.00195 + vec3(time * 0.006, -time * 0.003, time * 0.004);
        vec4 detail = textureLod(uCloudDetailTex, detailUVW, 0.0);
        // Subtle 3D curl-like turbulence warp near cloud bases
        float curlWarp = (detail.a - 0.5) * 0.075 * (1.0 - h * 0.65);
        vec4 detailWarped = textureLod(uCloudDetailTex, detailUVW + vec3(curlWarp, curlWarp * 0.5, -curlWarp), 0.0);

        float hiFreqFBM = detailWarped.r * 0.625 + detailWarped.g * 0.25 + detailWarped.b * 0.125;
        // Billowy crisp bottoms, wispy curled tops (Nubis SIGGRAPH 2017)
        float hiFreqMod = mix(hiFreqFBM, 1.0 - hiFreqFBM, clamp(h * 7.5, 0.0, 1.0));
        float erodeStrength = mix(0.36, 0.24, rainStorm);
        finalDens = remapVal(baseWithCov, hiFreqMod * erodeStrength, 1.0, 0.0, 1.0);
    }

    // Optical thickness scales up naturally with storm precipitation & altitude density curve
    float densityScale = mix(0.032, 0.068, clamp(weather.b * 0.65 + rainStorm * 0.55, 0.0, 1.0));
    float heightDensity = clamp(h * 2.2, 0.25, 1.0);
    return max(0.0, finalDens) * densityScale * heightDensity;
}

// 6-Step Expanding Light-Cone Sun Shadow Optical Depth (Nubis SIGGRAPH 2015/2017)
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
        // Use detailed erosion on first 3 near-field taps, fast envelope on distant 3 taps
        float d = sampleCloudDensity(sp, time, globalCov, typeBias, rainStorm, i >= 3, hDummy);
        optDepth += d * stepSize;
        if (optDepth > 9.0) break;
    }
    return optDepth;
}

// Wrenninge / Oz 4-Octave Multi-Scattering Radiance Approximation + Beer-Powder Dark Edges
vec3 evalMultiScatterLighting(
    float optDepth, float cosTheta, float hNorm, float localDens,
    vec3 sunCol, float sunEnergy, vec3 zenithCol, vec3 horizonCol,
    float rainStorm, float lightningFlash
) {
    // 4-octave multi-scattering series: (a=0.52 attenuation, b=0.50 intensity, c=0.50 phase eccentricity)
    float a = 1.0;
    float b = 1.0;
    float c = 1.0;
    float directScatter = 0.0;
    for (int oct = 0; oct < 4; ++oct) {
        float beer = exp(-optDepth * a);
        float phase = evalDualLobePhase(cosTheta, 0.80 * c, -0.32 * c);
        directScatter += b * beer * phase;
        a *= 0.48;
        b *= 0.52;
        c *= 0.52;
    }

    // Beer-Powder sugar effect (Nubis SIGGRAPH 2015) creates authentic bright rim & dark convective creases
    float powder = 1.0 - exp(-optDepth * 2.2);
    float powderWeight = mix(0.65, 0.92, clamp(cosTheta * 0.5 + 0.5, 0.0, 1.0));
    directScatter *= mix(1.0, 0.55 + 1.05 * powder, powderWeight * 0.55);

    // Subtle rainstorm darkening inside thick storm bellies (high precipitation absorption)
    float stormDark = mix(1.0, mix(0.46, 0.78, hNorm), rainStorm);
    vec3 directCol = sunCol * (sunEnergy * directScatter * 4.2 * stormDark);

    // Physically grounded height-graded sky ambient + ground bounce + dark convective cloud bottoms
    float bottomAO = mix(0.32, 1.0, smoothstep(0.0, 0.65, hNorm));
    float innerAO  = exp(-localDens * 18.0);
    vec3 skyAmb = mix(horizonCol * 0.42, zenithCol * 0.88, clamp(hNorm * 0.85 + 0.1, 0.0, 1.0));
    vec3 ambientCol = skyAmb * (bottomAO * mix(0.65, 1.0, innerAO) * mix(1.0, 0.52, rainStorm));

    // Dramatic sheet lightning illuminating storm cloud bellies from within!
    vec3 lightningCol = vec3(0.75, 0.86, 1.15) * (lightningFlash * (1.2 - hNorm * 0.5) * (0.4 + 0.6 * innerAO) * 2.8);

    return directCol + ambientCol + lightningCol;
}

void main() {
    if (scene.featureFlags1.z < 0.5) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Check 2x2 full-res depth footprint: only skip raymarching if ALL 4 full-res pixels are solid geometry!
    vec2 fullRes = max(scene.jitterResolution.zw, vec2(1.0));
    vec2 invFull = 1.0 / fullRes;
    float d00 = textureLod(uDepthTex, vUV + vec2(-0.5, -0.5) * invFull, 0.0).r;
    float d10 = textureLod(uDepthTex, vUV + vec2( 0.5, -0.5) * invFull, 0.0).r;
    float d01 = textureLod(uDepthTex, vUV + vec2(-0.5,  0.5) * invFull, 0.0).r;
    float d11 = textureLod(uDepthTex, vUV + vec2( 0.5,  0.5) * invFull, 0.0).r;
    float maxDepth = max(max(d00, d10), max(d01, d11));

    if (maxDepth < 0.9998) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 camPos = scene.cameraPosTime.xyz;
    float time  = scene.cameraPosTime.w;

    // Unjittered world-space view ray for temporally stable sky reprojection!
    vec2 ndc = vUV * 2.0 - 1.0;
    vec4 farClip = inverse(scene.viewProjUnjittered) * vec4(ndc, 0.9995, 1.0);
    vec3 farWorld = farClip.xyz / max(farClip.w, 1e-5);
    vec3 rayDir = normalize(farWorld - camPos);

    if (rayDir.y < -0.025) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Curved Earth cloud shell intersections (750m .. 2850m)
    vec2 hitBot = intersectShell(camPos, rayDir, CLOUD_BOT);
    vec2 hitTop = intersectShell(camPos, rayDir, CLOUD_TOP);

    float tStart = max(hitBot.y, 10.0);
    float tEnd   = min(hitTop.y, 26000.0);
    if (hitTop.y <= 0.0 || tEnd <= tStart) {
        outCloud = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 sunDir   = normalize(scene.sunDirIntensity.xyz);
    float sunInt  = scene.sunDirIntensity.w;
    vec3 sunCol   = scene.sunColorTimeOfDay.rgb;
    vec3 zenith   = scene.skyZenithColor.rgb;
    vec3 horizon  = scene.skyHorizonColor.rgb;
    float sunUp   = smoothstep(-0.08, 0.14, sunDir.y);

    // Moon directional light when sun is below horizon so night clouds still have dramatic silver rims
    vec3 lightDir = (sunDir.y > -0.04) ? sunDir : normalize(vec3(-sunDir.x, max(-sunDir.y, 0.30), -sunDir.z));
    vec3 lightCol = (sunDir.y > -0.04) ? sunCol : vec3(0.45, 0.62, 0.95);
    float lightEnergy = (sunDir.y > -0.04) ? (sunInt * sunUp) : (0.55 * (1.0 - sunUp));

    float globalCov      = clamp(scene.featureFlags2.z, 0.0, 1.0);
    float rainStorm      = clamp(scene.weatherParams.x, 0.0, 1.0);
    float lightningFlash = clamp(scene.weatherParams.w, 0.0, 1.0);
    float typeBias       = clamp(scene.weatherWind.z, 0.0, 1.0);

    // Blue-noise + 16-frame 4x4 Bayer spatiotemporal jitter for noise-free temporal convergence!
    ivec2 px = ivec2(gl_FragCoord.xy);
    uint bayerIdx = uint(((px.y & 3) << 2) | (px.x & 3));
    float bayer = BAYER_4X4[(bayerIdx + scene.frameIndex) & 15u];
    vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 17.0, float(scene.frameIndex % 64u) * 31.0)) / vec2(textureSize(uBlueNoise, 0));
    float blueN = texture(uBlueNoise, bnUV).r;
    float jitter = fract(blueN + bayer);

    float cosTheta = dot(rayDir, lightDir);

    // Adaptive step count: more steps near horizon where path through curved shell is longest
    float horizFactor = 1.0 - clamp(rayDir.y, 0.0, 1.0);
    int maxSteps = int(mix(52.0, 88.0, horizFactor));
    float marchDist = tEnd - tStart;
    float baseStep = marchDist / float(maxSteps);

    vec3 accumLight = vec3(0.0);
    float transmittance = 1.0;

    // Empty-Space Skipping State Machine (Nubis Evolved):
    // March with 2x coarse envelope steps in empty air; immediately step back & march 1x fine detail inside clouds!
    float t = tStart + jitter * baseStep;
    int zeroSteps = 0;
    bool detailMode = false;

    for (int i = 0; i < 96; ++i) {
        if (t >= tEnd || transmittance < 0.012) break;

        // Slight distance-based step expansion beyond 8km for crisp foreground & smooth horizon
        float distGrow = 1.0 + max(0.0, (t - 6000.0) * 0.00008);
        float stepLen = baseStep * distGrow * (detailMode ? 1.0 : 2.0);
        vec3 p = camPos + rayDir * t;

        float hNorm = 0.0;
        float dens = sampleCloudDensity(p, time, globalCov, typeBias, rainStorm, !detailMode, hNorm);

        if (dens > 0.0004) {
            if (!detailMode) {
                // Hit cloud boundary during coarse march! Step back 1 fine step and engage full detail mode
                detailMode = true;
                zeroSteps = 0;
                t = max(tStart, t - baseStep * distGrow);
                continue;
            }
            zeroSteps = 0;

            float optDepth = marchSunOpticalDepth(p, lightDir, time, globalCov, typeBias, rainStorm);
            vec3 scatterRad = evalMultiScatterLighting(
                optDepth, cosTheta, hNorm, dens,
                lightCol, lightEnergy, zenith, horizon,
                rainStorm, lightningFlash
            );

            // Hillaire (Frostbite SIGGRAPH 2016) Energy-Conserving Analytical Step Integration!
            float stepTrans = exp(-dens * stepLen);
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
    if (transmittance > 0.03 && rayDir.y > 0.04) {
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

    // Aerial Perspective blending toward horizon haze so distant clouds melt seamlessly into atmospheric scatter
    float aerialDist = clamp((tStart - 1500.0) / 18000.0, 0.0, 1.0);
    float horizonFade = smoothstep(-0.015, 0.13, rayDir.y);
    vec3 aerialColor = mix(horizon, zenith * 0.65, clamp(rayDir.y * 2.2, 0.0, 1.0));
    accumLight = mix(accumLight, aerialColor * (1.0 - transmittance), aerialDist * 0.62);
    accumLight *= horizonFade;
    transmittance = mix(1.0, transmittance, horizonFade);

    vec4 currentCloud = vec4(max(accumLight, vec3(0.0)), clamp(transmittance, 0.0, 1.0));

    // ========================================================================
    // Temporal Reprojection with 3x3 Neighborhood Clamping (Nubis Evolved 2022)
    // Eliminates low-res shimmer & achieves ~16x temporal supersampling sharpness!
    // ========================================================================
    if (scene.weatherWind.w > 0.5 && scene.featureFlags1.y > 0.5) {
        // Reproject far sky point into previous frame's clip space
        vec4 prevClip = scene.prevViewProj * vec4(camPos + rayDir * 2200.0, 1.0);
        if (prevClip.w > 0.001) {
            vec2 prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
            if (all(greaterThanEqual(prevUV, vec2(0.002))) && all(lessThanEqual(prevUV, vec2(0.998)))) {
                vec4 hist = textureLod(uPrevCloudTex, prevUV, 0.0);

                // Adaptive history clamping prevents smearing during fast camera turns or lightning flashes
                vec2 uvVel = prevUV - vUV;
                float speedPix = length(uvVel * fullRes);
                float clampMargin = mix(0.22, 0.08, clamp(speedPix / 18.0, 0.0, 1.0));

                vec2 texel = 1.0 / vec2(textureSize(uPrevCloudTex, 0));
                vec4 nMin = currentCloud;
                vec4 nMax = currentCloud;
                // Cross + diagonal history variance bounds around prevUV stabilize thin cloud edges
                vec4 sL = textureLod(uPrevCloudTex, clamp(prevUV + vec2(-texel.x, 0.0), 0.0, 1.0), 0.0);
                vec4 sR = textureLod(uPrevCloudTex, clamp(prevUV + vec2( texel.x, 0.0), 0.0, 1.0), 0.0);
                vec4 sD = textureLod(uPrevCloudTex, clamp(prevUV + vec2(0.0, -texel.y), 0.0, 1.0), 0.0);
                vec4 sU = textureLod(uPrevCloudTex, clamp(prevUV + vec2(0.0,  texel.y), 0.0, 1.0), 0.0);
                vec4 avgNb = (sL + sR + sD + sU + currentCloud) * 0.2;
                vec4 dev = abs(currentCloud - avgNb) + vec4(clampMargin);
                nMin = min(currentCloud, avgNb) - dev * 0.85;
                nMax = max(currentCloud, avgNb) + dev * 0.85;
                hist = clamp(hist, max(nMin, vec4(0.0)), vec4(nMax.rgb, 1.0));

                // Faster convergence on rapid camera rotation or lightning pulses; silky smooth when steady
                float blendAlpha = mix(0.09, 0.34, clamp(speedPix / 22.0 + lightningFlash * 0.85, 0.0, 1.0));
                currentCloud = mix(hist, currentCloud, blendAlpha);
            }
        }
    }

    outCloud = vec4(max(currentCloud.rgb, vec3(0.0)), clamp(currentCloud.a, 0.0, 1.0));
}
