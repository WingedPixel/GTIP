#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D uBloomSrc;

float luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

float karisWeight(vec3 c) {
    return 1.0 / (1.0 + luma(c));
}

vec3 applySoftThreshold(vec3 c, float invExposure) {
    // Exposure-normalized bloom threshold: night neon/headlights bloom richly, noon concrete stays crisp (Graphics #16)
    float threshold = 1.15 * invExposure;
    float knee = 0.65 * invExposure;
    float br = max(max(c.r, c.g), c.b);
    float rq = clamp(br - threshold + knee, 0.0, 2.0 * knee);
    rq = (rq * rq) / max(4.0 * knee, 1e-4);
    float factor = max(rq, br - threshold) / max(br, 1e-4);
    return max(c * factor, vec3(0.0));
}

void main() {
    vec2 texel = vec2(pc.param0, pc.param1);
    if (texel.x <= 0.0 || texel.y <= 0.0) {
        texel = 1.0 / vec2(textureSize(uBloomSrc, 0));
    }

    // 13-tap Jimenez/Call of Duty anti-firefly HDR downsample kernel
    vec3 A = texture(uBloomSrc, vUV + texel * vec2(-2.0, -2.0)).rgb;
    vec3 B = texture(uBloomSrc, vUV + texel * vec2( 0.0, -2.0)).rgb;
    vec3 C = texture(uBloomSrc, vUV + texel * vec2( 2.0, -2.0)).rgb;

    vec3 D = texture(uBloomSrc, vUV + texel * vec2(-1.0, -1.0)).rgb;
    vec3 E = texture(uBloomSrc, vUV + texel * vec2( 1.0, -1.0)).rgb;

    vec3 F = texture(uBloomSrc, vUV + texel * vec2(-2.0,  0.0)).rgb;
    vec3 G = texture(uBloomSrc, vUV).rgb;
    vec3 H = texture(uBloomSrc, vUV + texel * vec2( 2.0,  0.0)).rgb;

    vec3 I = texture(uBloomSrc, vUV + texel * vec2(-1.0,  1.0)).rgb;
    vec3 J = texture(uBloomSrc, vUV + texel * vec2( 1.0,  1.0)).rgb;

    vec3 K = texture(uBloomSrc, vUV + texel * vec2(-2.0,  2.0)).rgb;
    vec3 L = texture(uBloomSrc, vUV + texel * vec2( 0.0,  2.0)).rgb;
    vec3 M = texture(uBloomSrc, vUV + texel * vec2( 2.0,  2.0)).rgb;

    vec3 result;
    if (pc.cascadeIndex == 0u) {
        float adaptedExp = (scene.featureFlags2.y > 0.5) ? exposureData.adaptedExposure : 1.0;
        if (!(adaptedExp > 0.02 && adaptedExp < 50.0) || isnan(adaptedExp)) {
            adaptedExp = 1.0;
        }
        float totalExposure = max(adaptedExp * exp2(scene.featureFlags2.w), 0.08);
        float invExposure = 1.0 / totalExposure;

        // First downsample mip: apply Karis average to suppress sub-pixel specular fireflies + exposure-normalized knee
        vec3 g0 = applySoftThreshold(0.25 * (D + E + I + J), invExposure);
        vec3 g1 = applySoftThreshold(0.25 * (A + B + F + G), invExposure);
        vec3 g2 = applySoftThreshold(0.25 * (B + C + G + H), invExposure);
        vec3 g3 = applySoftThreshold(0.25 * (F + G + K + L), invExposure);
        vec3 g4 = applySoftThreshold(0.25 * (G + H + L + M), invExposure);

        float w0 = karisWeight(g0) * 0.5;
        float w1 = karisWeight(g1) * 0.125;
        float w2 = karisWeight(g2) * 0.125;
        float w3 = karisWeight(g3) * 0.125;
        float w4 = karisWeight(g4) * 0.125;

        result = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-4);
    } else {
        vec3 g0 = 0.25 * (D + E + I + J);
        vec3 g1 = 0.25 * (A + B + F + G);
        vec3 g2 = 0.25 * (B + C + G + H);
        vec3 g3 = 0.25 * (F + G + K + L);
        vec3 g4 = 0.25 * (G + H + L + M);
        result = g0 * 0.5 + (g1 + g2 + g3 + g4) * 0.125;
    }

    outColor = vec4(clamp(result, vec3(0.0), vec3(64.0)), 1.0);
}
