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

layout(location = 0) flat out uint vDecalIdx;

void main() {
    uint idx = uint(gl_InstanceIndex) + pc.instanceOffset;
    vDecalIdx = idx;
    vec4 worldPos = decals[idx].model * vec4(inPos, 1.0);
    gl_Position = scene.viewProj * worldPos;
}
