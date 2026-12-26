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
layout(location = 2) out vec4 vWorldTangent;
layout(location = 3) out vec2 vUV;
layout(location = 4) out vec4 vVertColor;
layout(location = 5) out vec4 vCurrClipUnjittered;
layout(location = 6) out vec4 vPrevClipUnjittered;
layout(location = 7) flat out vec4 vAlbedoTint;
layout(location = 8) flat out vec4 vPbrParams;
layout(location = 9) out vec4 vAnimParams;
layout(location = 10) flat out vec3 vModelOrigin;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuInstanceData inst = instances[instIdx];

    // Current-frame GPU skeletal skinning for pedestrians, cops, and player
    vec3 localPos = inPos;
    vec3 localNrm = inNormal;
    applyHumanSkinning(localPos, localNrm, inBoneData, inst.animParams);

    // Previous-frame GPU skeletal skinning for zero-ghosting TAA limb motion vectors
    vec3 prevLocalPos = inPos;
    vec3 prevLocalNrm = inNormal;
    vec4 prevAnim = vec4(
        inst.animParams.x - 0.12 * inst.animParams.y,
        inst.animParams.y,
        inst.animParams.z,
        inst.animParams.w
    );
    applyHumanSkinning(prevLocalPos, prevLocalNrm, inBoneData, prevAnim);

    vec4 worldPos = inst.model * vec4(localPos, 1.0);
    vec4 prevWorldPos = inst.prevModel * vec4(prevLocalPos, 1.0);

    mat3 model3 = mat3(inst.model);
    mat3 normalMat = transpose(inverse(model3));

    vec3 N = normalize(normalMat * localNrm);
    vec3 T = model3 * inTangent.xyz;
    T = T - N * dot(T, N);
    float tLen = length(T);
    if (tLen > 1e-4) {
        T /= tLen;
    } else {
        vec3 upRef = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        T = normalize(cross(upRef, N));
    }

    vWorldPos = worldPos.xyz;
    vWorldNormal = N;
    vWorldTangent = vec4(T, inTangent.w >= 0.0 ? 1.0 : -1.0);
    vUV = inUV;
    vVertColor = inColor;
    vCurrClipUnjittered = scene.viewProjUnjittered * worldPos;
    vPrevClipUnjittered = scene.prevViewProj * prevWorldPos;
    vAlbedoTint = inst.albedoTint;
    vPbrParams = inst.pbrParams;
    // Rigid meshes (animParams.w < 0.5) carry per-vertex material flags in inBoneData:
    //   - Imported .glb assets (matType >= 16): (roughness, metallic, emissive, clearcoat)
    //   - Architectural buildings (matType 2..4): x > 0.5 marks solid trim (pilasters/cornices/mullions -> no windows!)
    vAnimParams = (inst.animParams.w < 0.5) ? inBoneData : inst.animParams;
    vModelOrigin = inst.model[3].xyz;

    gl_Position = scene.viewProj * worldPos;
}
