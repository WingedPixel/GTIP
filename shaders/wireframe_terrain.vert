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
    uint nodeIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuTerrainNode node = terrainNodes[nodeIdx];

    vec2 hUV;
    vec4 hm;
    vec3 worldPos = evalTerrainVertex(inUV, inColor.a, node, true, hUV, hm);

    vCamDist = length(worldPos - scene.cameraPosTime.xyz);
    vMeshKind = 1.0; // Dynamically tessellated CDLOD Quadtree Terrain

    gl_Position = scene.viewProjUnjittered * vec4(worldPos, 1.0);
}
