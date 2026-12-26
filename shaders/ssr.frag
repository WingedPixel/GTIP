#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outSSR;

layout(set = 1, binding = 1) uniform sampler2D uGBufNormal;
layout(set = 1, binding = 2) uniform sampler2D uGBufMaterial;
layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;

void main() {
    if (scene.featureFlags1.x < 0.5) {
        outSSR = vec4(0.0);
        return;
    }

    float depth = texture(uDepthTex, vUV).r;
    if (depth >= 0.9999) {
        outSSR = vec4(0.0);
        return;
    }

    vec4 normRough = texture(uGBufNormal, vUV);
    vec4 mat = texture(uGBufMaterial, vUV);
    vec3 N = normalize(normRough.xyz);
    float roughness = normRough.a;
    float coat = mat.a;

    // Effective reflection smoothness accounts for glossy clearcoat (cars, glass facades)
    float effRough = mix(roughness, min(roughness, 0.12), coat * 0.85);
    if (effRough > 0.62) {
        outSSR = vec4(0.0);
        return;
    }

    vec3 worldPos = reconstructWorldPos(vUV, depth);
    vec3 camPos = scene.cameraPosTime.xyz;
    vec3 V = normalize(camPos - worldPos);
    vec3 R = reflect(-V, N);

    // Reject rays pointing strongly back toward the camera (off-screen behind viewer)
    float towardCam = dot(R, -V);
    if (towardCam > 0.82) {
        outSSR = vec4(0.0);
        return;
    }

    float viewDist = linearizeDepth(depth);
    if (viewDist > 260.0) {
        outSSR = vec4(0.0);
        return;
    }

    // Static spatially-dithered blue noise (ZERO frame-index randomization -> 100% temporally stable, ZERO flickering!)
    vec2 bnUV = gl_FragCoord.xy / vec2(textureSize(uBlueNoise, 0));
    float jitter = texture(uBlueNoise, bnUV).r;

    float maxRayDist = mix(18.0, 56.0, clamp(viewDist / 75.0, 0.0, 1.0));
    // Safe normal + ray-forward offset prevents grazing self-intersection speckles on glass, cars & wet asphalt
    vec3 rayOrigin = worldPos + N * (0.08 + viewDist * 0.004) + R * (0.14 + viewDist * 0.005);

    const int COARSE_STEPS = 56;
    const int BINARY_STEPS = 5;

    bool hit = false;
    float prevT = 0.0;
    float hitT = 0.0;
    float hitThickFade = 1.0;
    vec2 hitUV = vUV;
    vec2 invRes = 1.0 / max(scene.jitterResolution.zw, vec2(1.0));

    for (int i = 1; i <= COARSE_STEPS; ++i) {
        float frac = (float(i) - 0.5 + jitter * 0.45) / float(COARSE_STEPS);
        // Smooth quadratic march: tight precision near surface, continuous coverage out to maxRayDist
        float t = maxRayDist * (0.18 * frac + 0.82 * frac * frac);
        float stepLen = max(t - prevT, 0.15);
        vec3 sampleWorld = rayOrigin + R * t;

        vec4 clipP = scene.viewProj * vec4(sampleWorld, 1.0);
        if (clipP.w <= 0.05) break;

        vec3 ndcP = clipP.xyz / clipP.w;
        vec2 sampleUV = ndcP.xy * 0.5 + 0.5;
        if (any(lessThan(sampleUV, vec2(0.002))) || any(greaterThan(sampleUV, vec2(0.998)))) {
            break;
        }
        if (ndcP.z <= 0.0 || ndcP.z >= 1.0) {
            break;
        }

        // Reject immediate self-hits within 2.5 screen pixels of origin
        vec2 pxDelta = (sampleUV - vUV) / invRes;
        if (dot(pxDelta, pxDelta) < 6.25) {
            prevT = t;
            continue;
        }

        float sceneDepth = texture(uDepthTex, sampleUV).r;
        if (sceneDepth >= 0.9999) {
            prevT = t;
            continue;
        }

        float rayLinZ = linearizeDepth(ndcP.z);
        float sceneLinZ = linearizeDepth(sceneDepth);
        float deltaZ = rayLinZ - sceneLinZ;
        // Adaptive thickness always exceeds stepLen so rays never tunnel through buildings/trees and pop frame-to-frame!
        float thickness = max(stepLen * 1.45, 0.28 + sceneLinZ * 0.015);

        if (deltaZ > 0.05 && deltaZ < thickness) {
            // Binary search refinement between prevT and t
            float lo = prevT;
            float hi = t;
            float bestDeltaZ = deltaZ;
            for (int b = 0; b < BINARY_STEPS; ++b) {
                float mid = 0.5 * (lo + hi);
                vec3 midW = rayOrigin + R * mid;
                vec4 midClip = scene.viewProj * vec4(midW, 1.0);
                if (midClip.w <= 0.05) break;
                vec3 midNDC = midClip.xyz / midClip.w;
                vec2 midUV = midNDC.xy * 0.5 + 0.5;
                float midSceneZ = linearizeDepth(texture(uDepthTex, midUV).r);
                float midRayZ = linearizeDepth(midNDC.z);
                float midDelta = midRayZ - midSceneZ;
                if (midDelta > 0.0) {
                    hi = mid;
                    hitUV = midUV;
                    bestDeltaZ = midDelta;
                } else {
                    lo = mid;
                }
            }
            hitT = hi;
            // Smoothly fade near thickness ceiling so reflections never hard-pop on/off!
            hitThickFade = 1.0 - smoothstep(thickness * 0.55, thickness, bestDeltaZ);
            hit = (hitThickFade > 0.02);
            break;
        }
        prevT = t;
    }

    if (!hit) {
        outSSR = vec4(0.0);
        return;
    }

    // Backface rejection at hit point
    vec3 hitNormal = normalize(texture(uGBufNormal, hitUV).xyz);
    float backface = smoothstep(0.45, -0.10, dot(hitNormal, R));

    // Smooth edge fade, ray-distance fade, roughness fade, thickness fade & camera-facing fade
    vec2 edge = smoothstep(vec2(0.0), vec2(0.12), hitUV) * smoothstep(vec2(0.0), vec2(0.12), 1.0 - hitUV);
    float edgeFade = edge.x * edge.y;
    float distFade = 1.0 - smoothstep(0.55, 1.0, hitT / maxRayDist);
    float roughFade = 1.0 - smoothstep(0.16, 0.55, effRough);
    float camFade = 1.0 - smoothstep(0.32, 0.78, towardCam);

    float confidence = clamp(edgeFade * distFade * roughFade * camFade * backface * hitThickFade, 0.0, 1.0);
    vec3 reflectedHDR = texture(uHdrSceneTex, hitUV).rgb;
    // Clamp extreme specular fireflies to keep glass & car reflections temporally clean
    reflectedHDR = min(reflectedHDR, vec3(5.0));

    outSSR = vec4(reflectedHDR, confidence);
}
