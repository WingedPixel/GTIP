#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// ============================================================================
// Screen-Space Projected Grid + 3-Cascade GPU FFT + Interactive Dynamic Height Field
// ============================================================================
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec2 vBaseXZ;
layout(location = 2) out vec4 vWaveFoam;      // x=waveHeight, y=crestFoam, z=dynWakeFoam, w=camDist
layout(location = 3) out vec4 vCurrClipUnjit; // Unjittered current clip pos for water TAA velocity
layout(location = 4) out vec4 vPrevClipUnjit; // Unjittered previous clip pos for water TAA velocity

void main() {
    // 1. Project screen-space grid vertex (inUV in [0..1]^2) onto base ocean plane (y = 0)
    vec3 basePos = evalProjectedOceanBasePos(inUV);
    float camDist = length(basePos - scene.cameraPosTime.xyz);

    // 2. Fast vertex-only 3-cascade 2D FFT choppy displacement + 256^2 interactive height field (GPU #M3)
    vec3 disp;
    float crestFoam;
    float dynFoam;
    evalOceanVertexDispOnly(basePos.xz, camDist, disp, crestFoam, dynFoam);

    vec3 worldPos = basePos + disp;

    vWorldPos = worldPos;
    vBaseXZ = basePos.xz;
    vWaveFoam = vec4(disp.y, crestFoam, dynFoam, camDist);
    vCurrClipUnjit = scene.viewProjUnjittered * vec4(worldPos, 1.0);
    vPrevClipUnjit = scene.prevViewProj * vec4(worldPos, 1.0);

    gl_Position = scene.viewProj * vec4(worldPos, 1.0);
}
