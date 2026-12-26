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

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vWorldNormal;
layout(location = 2) out float vBiome;

void main() {
    uint nodeIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuTerrainNode node = terrainNodes[nodeIdx];

    vec2 hUV;
    vec4 hm;
    vec3 worldPos = evalTerrainVertex(inUV, inColor.a, node, false, hUV, hm);

    vWorldPos    = worldPos;
    vWorldNormal = normalize(vec3(hm.g, sqrt(max(1.0 - hm.g * hm.g - hm.b * hm.b, 0.04)), hm.b));
    vBiome       = clamp(hm.a, 0.0, 1.0);

    gl_Position = cascades.probeFaceViewProj[pc.cascadeIndex] * vec4(worldPos, 1.0);
}
