#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Fast 3D scene capture vertex shader for live 512x512 reflection probe cubemap faces
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vWorldNormal;
layout(location = 2) out vec2 vUV;
layout(location = 3) out vec4 vVertColor;
layout(location = 4) flat out vec4 vAlbedoTint;
layout(location = 5) flat out vec4 vPbrParams;
layout(location = 6) flat out vec3 vModelOrigin;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuInstanceData inst = instances[instIdx];

    vec3 localPos = inPos;
    vec3 localNrm = inNormal;
    applyHumanSkinning(localPos, localNrm, inBoneData, inst.animParams);

    vec4 worldPos = inst.model * vec4(localPos, 1.0);
    mat3 normalMat = transpose(inverse(mat3(inst.model)));

    vWorldPos    = worldPos.xyz;
    vWorldNormal = normalize(normalMat * localNrm);
    vUV          = inUV;
    vVertColor   = inColor;
    vAlbedoTint  = inst.albedoTint;
    vPbrParams   = inst.pbrParams;
    vModelOrigin = inst.model[3].xyz;

    gl_Position = cascades.probeFaceViewProj[pc.cascadeIndex] * worldPos;
}
