#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 10) uniform sampler2D uTaaHistoryTex;
layout(set = 1, binding = 11) uniform sampler2D uBloomTex;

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

// Multi-tap Anamorphic Horizontal Glare on ultra-bright HDR highlights (headlights, sirens, sun)
vec3 evalAnamorphicGlare(vec2 uv) {
    vec3 streak = vec3(0.0);
    const int TAPS = 7;
    for (int i = -TAPS; i <= TAPS; ++i) {
        float fi = float(i) / float(TAPS);
        vec2 sUV = clamp(uv + vec2(fi * 0.11, 0.0), vec2(0.001), vec2(0.999));
        vec3 b = texture(uBloomTex, sUV).rgb;
        // Isolate ultra-bright glare sources
        vec3 bright = max(b - vec3(0.25), vec3(0.0));
        float w = exp(-abs(fi) * 2.6);
        streak += bright * w;
    }
    streak /= float(TAPS);
    // Subtle cinema anamorphic lens coating tint (cool cyan-blue streak)
    return streak * vec3(0.62, 0.84, 1.25) * 0.22;
}

// Physically Modelled Camera Lens Flare:
// - Occluded sun 6-blade diffraction starburst
// - 5 chromatic-dispersed aperture ghosts across optical center
// - Optical halo ring
// - Secondary screen-space bright highlight ghosts (headlights/sirens at night)
vec3 evalPhysicalLensFlare(vec2 uv, float aspect) {
    vec3 flare = vec3(0.0);

    // 1. Sun optical flare (properly occluded by buildings/terrain via uDepthTex!)
    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunUp = smoothstep(-0.04, 0.14, sunDir.y);
    if (sunUp > 0.01) {
        vec3 sunWorld = scene.cameraPosTime.xyz + sunDir * 1000.0;
        vec4 sunClip = scene.viewProjUnjittered * vec4(sunWorld, 1.0);

        if (sunClip.w > 0.0) {
            vec2 sunNDC = sunClip.xy / sunClip.w;
            vec2 sunUV = sunNDC * 0.5 + 0.5;

            if (all(greaterThan(sunUV, vec2(-0.25))) && all(lessThan(sunUV, vec2(1.25)))) {
                // 5-tap sun disk occlusion check against scene depth buffer
                float vis = 0.0;
                const vec2 occOff[5] = vec2[](
                    vec2( 0.0,    0.0),
                    vec2( 0.008,  0.0),
                    vec2(-0.008,  0.0),
                    vec2( 0.0,    0.008),
                    vec2( 0.0,   -0.008)
                );
                for (int k = 0; k < 5; ++k) {
                    vec2 testUV = sunUV + occOff[k];
                    if (all(greaterThanEqual(testUV, vec2(0.0))) && all(lessThanEqual(testUV, vec2(1.0)))) {
                        float d = texture(uDepthTex, testUV).r;
                        vis += step(0.9992, d);
                    }
                }
                vis *= 0.2;

                // Soft vignette fade when sun approaches screen edge
                float screenFade = 1.0 - smoothstep(0.55, 1.15, length(sunUV - 0.5) * 1.45);
                float sunEnergy = vis * sunUp * screenFade * clamp(scene.sunDirIntensity.w * 0.22, 0.0, 2.5);

                if (sunEnergy > 0.002) {
                    vec3 sunCol = scene.sunColorTimeOfDay.rgb;

                    // A. 6-Blade Aperture Diffraction Starburst around visible sun disk
                    vec2 toSun = (uv - sunUV) * vec2(aspect, 1.0);
                    float distSun = length(toSun);
                    float angle = atan(toSun.y, toSun.x);
                    float blades = pow(abs(cos(angle * 3.0)), 14.0) + pow(abs(cos(angle * 3.0 + 0.5236)), 24.0) * 0.45;
                    float starburst = blades * exp(-distSun * 6.5) * 0.85;
                    float corona = exp(-distSun * 11.0) * 0.55;
                    flare += sunCol * (starburst + corona) * sunEnergy;

                    // B. 5 Chromatic-Dispersed Optical Aperture Ghosts along axis through (0.5, 0.5)
                    vec2 ghostAxis = vec2(0.5) - sunUV;
                    const float ghostDisp[5]  = float[](0.38, 0.72, 1.15, 1.62, 2.15);
                    const float ghostRad[5]   = float[](0.055, 0.095, 0.042, 0.135, 0.075);
                    const float ghostGain[5]  = float[](0.22, 0.14, 0.26, 0.10, 0.16);
                    const vec3  ghostTint[5]  = vec3[](
                        vec3(1.00, 0.78, 0.52),
                        vec3(0.62, 0.92, 1.00),
                        vec3(0.95, 0.65, 1.00),
                        vec3(0.55, 0.85, 0.65),
                        vec3(1.00, 0.72, 0.48)
                    );

                    vec2 axisDir = normalize(ghostAxis + vec2(1e-5));
                    for (int g = 0; g < 5; ++g) {
                        vec2 gPos = sunUV + ghostAxis * ghostDisp[g];
                        // Spectral RGB dispersion shift along the optical axis
                        float rD = length(((uv + axisDir * 0.008) - gPos) * vec2(aspect, 1.0));
                        float gD = length(( uv                    - gPos) * vec2(aspect, 1.0));
                        float bD = length(((uv - axisDir * 0.008) - gPos) * vec2(aspect, 1.0));
                        float rad = ghostRad[g];
                        vec3 disc = vec3(
                            smoothstep(rad, rad * 0.18, rD),
                            smoothstep(rad, rad * 0.18, gD),
                            smoothstep(rad, rad * 0.18, bD)
                        );
                        // Subtle iris ring brightening at ghost edge
                        vec3 ring = vec3(
                            exp(-pow((rD - rad * 0.72) * 32.0, 2.0)),
                            exp(-pow((gD - rad * 0.72) * 32.0, 2.0)),
                            exp(-pow((bD - rad * 0.72) * 32.0, 2.0))
                        ) * 0.45;
                        flare += (disc * 0.55 + ring) * ghostTint[g] * sunCol * (ghostGain[g] * sunEnergy);
                    }

                    // C. Chromatic Optical Halo Ring across optical center
                    vec2 haloCenter = vec2(0.5) + ghostAxis * 0.48;
                    vec2 toHalo = (uv - haloCenter) * vec2(aspect, 1.0);
                    float hDist = length(toHalo);
                    float haloR = 0.24;
                    vec3 haloRing = vec3(
                        exp(-pow((hDist - (haloR + 0.009)) * 28.0, 2.0)),
                        exp(-pow((hDist -  haloR         ) * 28.0, 2.0)),
                        exp(-pow((hDist - (haloR - 0.009)) * 28.0, 2.0))
                    );
                    flare += haloRing * sunCol * (0.14 * sunEnergy);
                }
            }
        }
    }

    // 2. Screen-space bright-highlight ghosts (headlights, sirens, neon mirrored across center)
    vec2 invUV = vec2(1.0) - uv;
    vec2 ghostStep = (vec2(0.5) - invUV) * 0.42;
    vec3 highlightGhosts = vec3(0.0);
    for (int i = 0; i < 3; ++i) {
        vec2 gUV = fract(invUV + ghostStep * float(i));
        vec2 distC = gUV - 0.5;
        float w = pow(clamp(1.0 - length(distC) * 1.45, 0.0, 1.0), 3.0);
        // Chromatic sample from bloom mip
        vec3 s = vec3(
            texture(uBloomTex, clamp(gUV + ghostStep * 0.03, 0.001, 0.999)).r,
            texture(uBloomTex, clamp(gUV,                    0.001, 0.999)).g,
            texture(uBloomTex, clamp(gUV - ghostStep * 0.03, 0.001, 0.999)).b
        );
        highlightGhosts += max(s - vec3(1.1), vec3(0.0)) * w;
    }
    flare += highlightGhosts * 0.055;

    return flare;
}

float filmGrainHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    vec2 res = max(scene.jitterResolution.zw, vec2(1.0));
    float aspect = res.x / res.y;

    // 1. Subtle radial optical chromatic aberration (zero at screen center, crisp toward corners)
    vec2 centered = vUV - 0.5;
    float r2 = dot(centered, centered);
    vec2 caOffset = centered * (r2 * 0.0042);

    vec3 hdr;
    hdr.r = texture(uTaaHistoryTex, clamp(vUV + caOffset, vec2(0.001), vec2(0.999))).r;
    hdr.g = texture(uTaaHistoryTex, vUV).g;
    hdr.b = texture(uTaaHistoryTex, clamp(vUV - caOffset, vec2(0.001), vec2(0.999))).b;
    hdr = max(hdr, vec3(0.0));

    // 2. Bloom + Anamorphic Glare + Physically Modelled Lens Flare
    vec3 bloom = max(texture(uBloomTex, vUV).rgb, vec3(0.0));
    vec3 anamorphic = evalAnamorphicGlare(vUV);
    vec3 lensFlare = (scene.featureFlags2.x > 0.5) ? evalPhysicalLensFlare(vUV, aspect) : vec3(0.0);

    vec3 combinedHDR = hdr + bloom * 0.24 + anamorphic + lensFlare;

    // 3. Dynamic Auto-Exposure + user exposureBias EV
    float adaptedExp = (scene.featureFlags2.y > 0.5) ? exposureData.adaptedExposure : 1.0;
    if (!(adaptedExp > 0.02 && adaptedExp < 50.0) || isnan(adaptedExp)) {
        adaptedExp = 1.0;
    }
    float totalExposure = adaptedExp * exp2(scene.featureFlags2.w);
    vec3 exposed = combinedHDR * totalExposure;

    // 4. Natural optical lens vignette
    float vig = clamp(1.0 - r2 * 0.55, 0.55, 1.0);
    vig = vig * vig;
    exposed *= mix(1.0, vig, 0.55);

    // 5. ACES Filmic Tone Mapping
    vec3 mapped = acesFilmic(exposed);

    // 6. Subtle temporal film grain to eliminate 8-bit sky/fog banding
    float grain = (filmGrainHash(gl_FragCoord.xy + vec2(float(scene.frameIndex % 128u) * 19.3, float(scene.frameIndex % 64u) * 7.1)) - 0.5) * 0.012;
    mapped = clamp(mapped + vec3(grain), 0.0, 1.0);

    // 7. Linear -> sRGB encoding for UNORM swapchain output
    vec3 srgb = linearToSRGB(mapped);
    outColor = vec4(srgb, 1.0);
}
