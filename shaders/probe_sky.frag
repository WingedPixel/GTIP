#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Renders physical atmospheric sky, sun, clouds & distant horizon into a live 512x512 cubemap face
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

vec3 cubeFaceDir(uint face, vec2 uv) {
    if (face == 0u) return normalize(vec3( 1.0, -uv.y, -uv.x));
    if (face == 1u) return normalize(vec3(-1.0, -uv.y,  uv.x));
    if (face == 2u) return normalize(vec3( uv.x,  1.0,  uv.y));
    if (face == 3u) return normalize(vec3( uv.x, -1.0, -uv.y));
    if (face == 4u) return normalize(vec3( uv.x, -uv.y,  1.0));
    return normalize(vec3(-uv.x, -uv.y, -1.0));
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float noise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(hash12(i), hash12(i + vec2(1.0, 0.0)), f.x),
        mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), f.x),
        f.y
    );
}

float fbmClouds(vec2 p) {
    float v = 0.0, a = 0.5;
    for (int i = 0; i < 4; ++i) {
        v += a * noise2(p);
        p = p * 2.04 + vec2(13.1, 7.7);
        a *= 0.5;
    }
    return v;
}

void main() {
    vec2 ndc = vUV * 2.0 - 1.0;
    vec3 dir = cubeFaceDir(pc.cascadeIndex, ndc);

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunInt = scene.sunDirIntensity.w;
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    float tod = scene.sunColorTimeOfDay.w;
    vec3 zenithCol = scene.skyZenithColor.rgb;
    vec3 horizonCol = scene.skyHorizonColor.rgb;

    float dayFactor = smoothstep(-0.08, 0.25, sunDir.y);
    float nightFactor = clamp(max(smoothstep(17.0, 19.8, tod), 1.0 - smoothstep(4.6, 7.0, tod)), 0.0, 1.0);

    vec3 col = evalAtmosphericSky(dir, sunDir, sunCol * max(sunInt * 0.40, 0.2), zenithCol, horizonCol);

    // Volumetric cloud layer in upper hemisphere
    if (dir.y > 0.025 && scene.featureFlags1.z > 0.5) {
        vec2 cloudUV = dir.xz / (dir.y + 0.16) * 0.45 + vec2(scene.cameraPosTime.w * 0.008, -scene.cameraPosTime.w * 0.004);
        float cNoise = fbmClouds(cloudUV * 2.2);
        float coverage = scene.featureFlags2.z;
        float cloudDensity = smoothstep(1.0 - coverage, 1.0 - coverage + 0.35, cNoise) * smoothstep(0.025, 0.20, dir.y);
        float sd0 = max(dot(dir, sunDir), 0.0);
        float sunFwd = pow2(sd0 * sd0 * sd0);
        vec3 cloudLit = mix(horizonCol * 0.55 + zenithCol * 0.30, sunCol * (1.25 + sunFwd * 1.45), dayFactor * 0.85);
        cloudLit += vec3(0.06, 0.08, 0.13) * nightFactor;
        col = mix(col, cloudLit, cloudDensity * 0.78);
    }

    // Distant ocean/horizon floor fallback for rays missing city geometry
    if (dir.y < 0.0) {
        float downT = clamp(-dir.y * 3.0, 0.0, 1.0);
        vec3 oceanCol = mix(vec3(0.04, 0.13, 0.22) * max(dayFactor, 0.15), vec3(0.02, 0.05, 0.10), nightFactor);
        col = mix(horizonCol * 0.55, oceanCol, downT);
    }

    outColor = vec4(clamp(col, vec3(0.0), vec3(32.0)), 1.0);
}
