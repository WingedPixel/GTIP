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

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuInstanceData inst = instances[instIdx];

    // Fast position-only skinning (skips all unused normal rotations! GPU #M2)
    vec3 localPos = applyHumanSkinningPosOnly(inPos, inBoneData, inst.animParams);

    vec4 worldPos = inst.model * vec4(localPos, 1.0);

    // Matching wind-driven foliage sway so tree shadows sway identically with canopies (Graphics #18)
    int matType = int(inst.pbrParams.w + 0.5);
    if (matType == 6) {
        float localH = max(worldPos.y - inst.model[3].y, 0.0);
        worldPos.xyz += evalFoliageWindOffset(worldPos.xyz, localH, scene.cameraPosTime.w);
    }

    uint cIdx = min(pc.cascadeIndex, uint(MAX_CSM_CASCADES - 1));
    gl_Position = cascades.lightViewProj[cIdx] * worldPos;
}
