#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 3) uniform sampler2D uGBufVelocity;
layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;
layout(set = 1, binding = 10) uniform sampler2D uTaaHistoryTex;

vec3 rgbToYCoCg(vec3 c) {
    float Y  =  0.25 * c.r + 0.50 * c.g + 0.25 * c.b;
    float Co =  0.50 * c.r              - 0.50 * c.b;
    float Cg = -0.25 * c.r + 0.50 * c.g - 0.25 * c.b;
    return vec3(Y, Co, Cg);
}

vec3 yCoCgToRgb(vec3 ycc) {
    float t = ycc.x - ycc.z;
    float r = t + ycc.y;
    float g = ycc.x + ycc.z;
    float b = t - ycc.y;
    return max(vec3(r, g, b), vec3(0.0));
}

// Perceptual Reinhard compression for firefly-free HDR neighborhood clamping
vec3 tonemapCompress(vec3 c) {
    float lum = dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    return max(c, vec3(0.0)) / (1.0 + lum);
}

vec3 tonemapExpand(vec3 c) {
    float lum = dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    return max(c, vec3(0.0)) / max(1.0 - lum, 1e-4);
}

// 5-Tap Catmull-Rom Bicubic History Lookup (Filmic SMAA / Jimenez — razor-sharp textures! Graphics #10)
vec3 sampleHistoryCatmullRom(vec2 uv, vec2 res, vec2 invRes) {
    vec2 samplePos = uv * res;
    vec2 texPos1   = floor(samplePos - 0.5) + 0.5;
    vec2 f         = samplePos - texPos1;

    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);

    vec2 w12      = w1 + w2;
    vec2 offset12 = w2 / max(w12, vec2(1e-5));

    vec2 texPos0  = clamp((texPos1 - 1.0) * invRes, vec2(0.001), vec2(0.999));
    vec2 texPos3  = clamp((texPos1 + 2.0) * invRes, vec2(0.001), vec2(0.999));
    vec2 texPos12 = clamp((texPos1 + offset12) * invRes, vec2(0.001), vec2(0.999));

    vec3 result = vec3(0.0);
    result += textureLod(uTaaHistoryTex, vec2(texPos12.x, texPos0.y),  0.0).rgb * (w12.x * w0.y);
    result += textureLod(uTaaHistoryTex, vec2(texPos0.x,  texPos12.y), 0.0).rgb * (w0.x  * w12.y);
    result += textureLod(uTaaHistoryTex, vec2(texPos12.x, texPos12.y), 0.0).rgb * (w12.x * w12.y);
    result += textureLod(uTaaHistoryTex, vec2(texPos3.x,  texPos12.y), 0.0).rgb * (w3.x  * w12.y);
    result += textureLod(uTaaHistoryTex, vec2(texPos12.x, texPos3.y),  0.0).rgb * (w12.x * w3.y);

    float wSum = (w12.x * w0.y) + (w0.x * w12.y) + (w12.x * w12.y) + (w3.x * w12.y) + (w12.x * w3.y);
    return max(result / max(wSum, 1e-4), vec3(0.0));
}

void main() {
    vec3 currHDR = max(textureLod(uHdrSceneTex, vUV, 0.0).rgb, vec3(0.0));

    if (scene.featureFlags1.y < 0.5 || scene.frameIndex == 0u) {
        outColor = vec4(currHDR, 1.0);
        return;
    }

    vec2 res = max(scene.jitterResolution.zw, vec2(1.0));
    vec2 texelSize = 1.0 / res;

    // 3x3 closest-depth velocity dilation for razor-sharp moving object edges
    float closestDepth = 1.0;
    vec2 closestUV = vUV;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 sUV = clamp(vUV + vec2(float(dx), float(dy)) * texelSize, vec2(0.001), vec2(0.999));
            float d = textureLod(uDepthTex, sUV, 0.0).r;
            if (d < closestDepth) {
                closestDepth = d;
                closestUV = sUV;
            }
        }
    }

    vec2 velocity = textureLod(uGBufVelocity, closestUV, 0.0).rg;
    // Unjittered analytical sky reprojection using invViewProjUnjittered (eliminates sky jitter shimmer! Graphics #10)
    if (closestDepth >= 0.9999) {
        vec4 farClip = scene.invViewProjUnjittered * vec4(vUV * 2.0 - 1.0, 0.9995, 1.0);
        vec3 farWorld = farClip.xyz / max(farClip.w, 1e-5);
        vec4 prevClip = scene.prevViewProj * vec4(farWorld, 1.0);
        if (prevClip.w > 1e-4) {
            vec2 prevSkyUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
            velocity = vUV - prevSkyUV;
        }
    }

    vec2 prevUV = vUV - velocity;
    if (any(lessThan(prevUV, vec2(0.001))) || any(greaterThan(prevUV, vec2(0.999)))) {
        outColor = vec4(currHDR, 1.0);
        return;
    }

    // 3x3 neighborhood YCoCg variance clipping (reuses already-fetched center currHDR, skips duplicate (0,0) fetch! GPU #L1)
    vec3 currComp = tonemapCompress(currHDR);
    vec3 currYCC  = rgbToYCoCg(currComp);
    vec3 m1   = currYCC;
    vec3 m2   = currYCC * currYCC;
    vec3 minC = currYCC;
    vec3 maxC = currYCC;

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            vec2 sUV = clamp(vUV + vec2(float(dx), float(dy)) * texelSize, vec2(0.001), vec2(0.999));
            vec3 sCol = rgbToYCoCg(tonemapCompress(textureLod(uHdrSceneTex, sUV, 0.0).rgb));
            m1 += sCol;
            m2 += sCol * sCol;
            minC = min(minC, sCol);
            maxC = max(maxC, sCol);
        }
    }

    vec3 mean = m1 * (1.0 / 9.0);
    vec3 variance = max(m2 * (1.0 / 9.0) - mean * mean, vec3(0.0));
    vec3 sigma = sqrt(variance);

    const float VARIANCE_GAMMA = 1.25;
    vec3 aabbMin = max(minC, mean - VARIANCE_GAMMA * sigma);
    vec3 aabbMax = min(maxC, mean + VARIANCE_GAMMA * sigma);

    // 5-tap Catmull-Rom bicubic history lookup (Graphics #10)
    vec3 histHDR  = sampleHistoryCatmullRom(prevUV, res, texelSize);
    vec3 histYCC  = rgbToYCoCg(tonemapCompress(histHDR));

    vec3 clampedHistYCC = clamp(histYCC, aabbMin, aabbMax);
    vec3 clampedHistComp = yCoCgToRgb(clampedHistYCC);

    // Adaptive blend weight: tighter feedback on fast motion to prevent ghosting
    float speedPixels = length(velocity * res);
    float blendAlpha = mix(0.09, 0.24, clamp(speedPixels * 0.08, 0.0, 1.0));

    vec3 resolvedComp = mix(clampedHistComp, currComp, blendAlpha);
    vec3 resolvedHDR = tonemapExpand(resolvedComp);

    if (any(isnan(resolvedHDR)) || any(isinf(resolvedHDR))) {
        resolvedHDR = currHDR;
    }

    outColor = vec4(max(resolvedHDR, vec3(0.0)), 1.0);
}
