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

    float depth = textureLod(uDepthTex, vUV, 0.0).r;
    if (depth >= 0.9999) {
        outSSR = vec4(0.0);
        return;
    }

    vec4 normRough = textureLod(uGBufNormal, vUV, 0.0);
    vec4 mat = textureLod(uGBufMaterial, vUV, 0.0);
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

    // Project ray start & end ONCE and step linearly in homogeneous clip space (ZERO per-step mat4 muls! GPU #H4)
    vec4 clipStart = scene.viewProj * vec4(rayOrigin, 1.0);
    vec4 clipEnd   = scene.viewProj * vec4(rayOrigin + R * maxRayDist, 1.0);

    const int COARSE_STEPS = 32;
    const int BINARY_STEPS = 4;

    bool hit = false;
    float prevU = 0.0;
    float hitU = 0.0;
    float hitThickFade = 1.0;
    vec2 hitUV = vUV;
    vec2 invRes = 1.0 / max(scene.jitterResolution.zw, vec2(1.0));

    for (int i = 1; i <= COARSE_STEPS; ++i) {
        float frac = (float(i) - 0.5 + jitter * 0.45) / float(COARSE_STEPS);
        // Smooth quadratic march parameter u in [0..1]
        float u = 0.18 * frac + 0.82 * frac * frac;
        float stepLen = max((u - prevU) * maxRayDist, 0.18);

        vec4 clipP = mix(clipStart, clipEnd, u);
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
            prevU = u;
            continue;
        }

        float sceneDepth = textureLod(uDepthTex, sampleUV, 0.0).r;
        if (sceneDepth >= 0.9999) {
            prevU = u;
            continue;
        }

        float rayLinZ = linearizeDepth(ndcP.z);
        float sceneLinZ = linearizeDepth(sceneDepth);
        float deltaZ = rayLinZ - sceneLinZ;
        float thickness = max(stepLen * 1.45, 0.30 + sceneLinZ * 0.016);

        if (deltaZ > 0.05 && deltaZ < thickness) {
            // 4-step homogeneous binary search refinement (ZERO mat4 muls!)
            float lo = prevU;
            float hi = u;
            float bestDeltaZ = deltaZ;
            for (int b = 0; b < BINARY_STEPS; ++b) {
                float mid = 0.5 * (lo + hi);
                vec4 midClip = mix(clipStart, clipEnd, mid);
                if (midClip.w <= 0.05) break;
                vec3 midNDC = midClip.xyz / midClip.w;
                vec2 midUV = midNDC.xy * 0.5 + 0.5;
                float midSceneZ = linearizeDepth(textureLod(uDepthTex, midUV, 0.0).r);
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
            hitU = hi;
            hitThickFade = 1.0 - smoothstep(thickness * 0.55, thickness, bestDeltaZ);
            hit = (hitThickFade > 0.02);
            break;
        }
        prevU = u;
    }

    if (!hit) {
        outSSR = vec4(0.0);
        return;
    }

    // Backface rejection at hit point
    vec3 hitNormal = normalize(textureLod(uGBufNormal, hitUV, 0.0).xyz);
    float backface = smoothstep(0.45, -0.10, dot(hitNormal, R));

    // Smooth edge fade, ray-distance fade, roughness fade, thickness fade & camera-facing fade
    vec2 edge = smoothstep(vec2(0.0), vec2(0.12), hitUV) * smoothstep(vec2(0.0), vec2(0.12), 1.0 - hitUV);
    float edgeFade = edge.x * edge.y;
    float distFade = 1.0 - smoothstep(0.55, 1.0, hitU);
    float roughFade = 1.0 - smoothstep(0.16, 0.55, effRough);
    float camFade = 1.0 - smoothstep(0.32, 0.78, towardCam);

    float confidence = clamp(edgeFade * distFade * roughFade * camFade * backface * hitThickFade, 0.0, 1.0);
    vec3 reflectedHDR = textureLod(uHdrSceneTex, hitUV, 0.0).rgb;
    reflectedHDR = min(reflectedHDR, vec3(5.0));

    outSSR = vec4(reflectedHDR, confidence);
}
