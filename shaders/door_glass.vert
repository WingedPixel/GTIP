#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// Translucent Tempered Architectural Glass Vertex Shader for Automatic Sliding Doors
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vWorldNormal;
layout(location = 2) out vec2 vUV;
layout(location = 3) flat out vec4 vAlbedoTint;
layout(location = 4) flat out vec4 vPbrParams;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuInstanceData inst = instances[instIdx];

    vec4 worldPos = inst.model * vec4(inPos, 1.0);

    mat3 model3 = mat3(inst.model);
    vec3 c0 = cross(model3[1], model3[2]);
    vec3 c1 = cross(model3[2], model3[0]);
    vec3 c2 = cross(model3[0], model3[1]);
    float detSign = (dot(model3[0], c0) < 0.0) ? -1.0 : 1.0;
    vec3 N = normalize((mat3(c0, c1, c2) * detSign) * inNormal);

    vWorldPos    = worldPos.xyz;
    vWorldNormal = N;
    vUV          = inUV;
    vAlbedoTint  = inst.albedoTint;
    vPbrParams   = inst.pbrParams;

    // Rendered post-TAA onto taaHistory using unjittered viewProj -> razor-sharp moving glass!
    gl_Position = scene.viewProjUnjittered * worldPos;
}
