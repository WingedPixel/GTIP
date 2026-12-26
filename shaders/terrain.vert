#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;    // a = 1.0 for downward LOD skirt, 0.0 for surface
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec2 vHeightUV;
layout(location = 2) out vec4 vCurrClipUnjittered;
layout(location = 3) out vec4 vPrevClipUnjittered;
layout(location = 4) out float vLodLevel;
layout(location = 5) out float vIsSkirt;

void main() {
    uint nodeIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuTerrainNode node = terrainNodes[nodeIdx];

    vec2 hUV;
    vec4 hm;
    float isSkirt = inColor.a;
    vec3 worldPos = evalTerrainVertex(inUV, isSkirt, node, true, hUV, hm);

    vWorldPos = worldPos;
    vHeightUV = hUV;
    vCurrClipUnjittered = scene.viewProjUnjittered * vec4(worldPos, 1.0);
    vPrevClipUnjittered = scene.prevViewProj * vec4(worldPos, 1.0);
    vLodLevel = node.originSizeLevel.w;
    vIsSkirt  = isSkirt;

    gl_Position = scene.viewProj * vec4(worldPos, 1.0);
}
