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

    // Current-frame GPU skeletal skinning for pedestrians, cops, player & wildlife
    vec3 localPos = inPos;
    vec3 localNrm = inNormal;
    applyHumanSkinning(localPos, localNrm, inBoneData, inst.animParams);

    // True previous-frame position-only skinning for zero-ghosting TAA motion vectors (Graphics #10, GPU #M2)
    vec3 prevLocalPos = applyHumanSkinningPosOnly(inPos, inBoneData, inst.prevAnimParams);

    vec4 worldPos = inst.model * vec4(localPos, 1.0);
    vec4 prevWorldPos = inst.prevModel * vec4(prevLocalPos, 1.0);

    // Wind-driven procedural sway for Foliage (matType == 6) at both current & previous frame times (Graphics #18)
    int matType = int(inst.pbrParams.w + 0.5);
    if (matType == 6) {
        float localH     = max(worldPos.y - inst.model[3].y, 0.0);
        float prevLocalH = max(prevWorldPos.y - inst.prevModel[3].y, 0.0);
        worldPos.xyz     += evalFoliageWindOffset(worldPos.xyz, localH, scene.cameraPosTime.w);
        prevWorldPos.xyz += evalFoliageWindOffset(prevWorldPos.xyz, prevLocalH, scene.activeShadowDirTime.w);
    }

    // Fast exact cofactor normal matrix (avoids full matrix inversion while handling non-uniform scale)
    mat3 model3 = mat3(inst.model);
    vec3 c0 = cross(model3[1], model3[2]);
    vec3 c1 = cross(model3[2], model3[0]);
    vec3 c2 = cross(model3[0], model3[1]);
    float detSign = (dot(model3[0], c0) < 0.0) ? -1.0 : 1.0;
    mat3 normalMat = mat3(c0, c1, c2) * detSign;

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
    //   - Procedural vehicles (matType == 8): w = subpart ID (0=paint, 1=glass, 2=rubber/carbon, 3=chrome, 4=LED), z=emissive
    vAnimParams = (inst.animParams.w < 0.5) ? inBoneData : inst.animParams;
    vModelOrigin = inst.model[3].xyz;

    gl_Position = scene.viewProj * worldPos;
}
