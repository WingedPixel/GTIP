#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out float vCamDist;
layout(location = 1) out float vMeshKind;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuInstanceData inst = instances[instIdx];

    vec3 localPos = inPos;
    vec3 localNrm = inNormal;
    applyHumanSkinning(localPos, localNrm, inBoneData, inst.animParams);

    vec4 worldPos = inst.model * vec4(localPos, 1.0);
    vCamDist = length(worldPos.xyz - scene.cameraPosTime.xyz);
    vMeshKind = 0.0; // City, buildings, roads, bridges, vehicles, characters & props

    // Use unjittered ViewProj so wireframe edges align rock-steady with TAA-resolved output!
    gl_Position = scene.viewProjUnjittered * worldPos;
}
