#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// ============================================================================
// Wireframe Vertex Shader for Screen-Space Projected Grid + FFT + Dynamic Height Field!
// Matches water.vert vertex-for-vertex so Z Wireframe & Dark Magenta Overlay show
// exact live screen-space projected triangles, FFT swells & dynamic boat/blast ripples!
// ============================================================================
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out float vCamDist;
layout(location = 1) out float vMeshKind;

void main() {
    vec3 basePos = evalProjectedOceanBasePos(inUV);
    float camDist = length(basePos - scene.cameraPosTime.xyz);

    vec3 disp;
    vec3 waveN;
    float crestFoam;
    float dynFoam;
    evalOceanFftAndDynamicDisplacement(basePos.xz, camDist, disp, waveN, crestFoam, dynFoam);

    vec3 worldPos = basePos + disp;
    vCamDist = length(worldPos - scene.cameraPosTime.xyz);
    vMeshKind = 2.0; // Screen-Space Projected FFT Ocean Grid

    gl_Position = scene.viewProjUnjittered * vec4(worldPos, 1.0);
}
