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

void main() {
    vec3 currHDR = max(texture(uHdrSceneTex, vUV).rgb, vec3(0.0));

    if (scene.featureFlags1.y < 0.5 || scene.frameIndex == 0u) {
        outColor = vec4(currHDR, 1.0);
        return;
    }

    vec2 texelSize = 1.0 / max(scene.jitterResolution.zw, vec2(1.0));

    // 3x3 closest-depth velocity dilation for razor-sharp moving object edges
    float closestDepth = 1.0;
    vec2 closestUV = vUV;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 sUV = clamp(vUV + vec2(float(dx), float(dy)) * texelSize, vec2(0.001), vec2(0.999));
            float d = texture(uDepthTex, sUV).r;
            if (d < closestDepth) {
                closestDepth = d;
                closestUV = sUV;
            }
        }
    }

    vec2 velocity = texture(uGBufVelocity, closestUV).rg;
    // For sky pixels (depth >= 0.9999), compute analytical reprojection from camera rotation
    if (closestDepth >= 0.9999) {
        vec3 farWorld = reconstructWorldPos(vUV, 0.9995);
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

    // 3x3 neighborhood YCoCg variance clipping in perceptually compressed HDR space
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 minC = vec3( 1e5);
    vec3 maxC = vec3(-1e5);

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 sUV = clamp(vUV + vec2(float(dx), float(dy)) * texelSize, vec2(0.001), vec2(0.999));
            vec3 sCol = rgbToYCoCg(tonemapCompress(texture(uHdrSceneTex, sUV).rgb));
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

    vec3 currComp = tonemapCompress(currHDR);
    vec3 histHDR  = max(texture(uTaaHistoryTex, prevUV).rgb, vec3(0.0));
    vec3 histYCC  = rgbToYCoCg(tonemapCompress(histHDR));

    // Clip history toward mean inside YCoCg variance AABB
    vec3 clampedHistYCC = clamp(histYCC, aabbMin, aabbMax);
    vec3 clampedHistComp = yCoCgToRgb(clampedHistYCC);

    // Adaptive blend weight: tighter feedback on fast motion to prevent ghosting
    float speedPixels = length(velocity * scene.jitterResolution.zw);
    float blendAlpha = mix(0.09, 0.24, clamp(speedPixels * 0.08, 0.0, 1.0));

    vec3 resolvedComp = mix(clampedHistComp, currComp, blendAlpha);
    vec3 resolvedHDR = tonemapExpand(resolvedComp);

    // Guard against NaN/Inf
    if (any(isnan(resolvedHDR)) || any(isinf(resolvedHDR))) {
        resolvedHDR = currHDR;
    }

    outColor = vec4(max(resolvedHDR, vec3(0.0)), 1.0);
}
