#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// GTIP LOD-Friendly 24/12/6-Shell Volumetric Clumped & Groomed Animal Fur Vertex Shader
// Renders 6 / 12 / 24 extruded GPU-skinned fur shells in ONE instanced draw call per nearby animal,
// with anatomical mane/tail length weighting, rear+gravity directional combing, and TAA motion vectors!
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
layout(location = 9) out vec3 vLocalPos;
layout(location = 10) flat out float vShellFrac;
layout(location = 11) flat out float vStrandDensity;
layout(location = 12) flat out float vPartBoost;

void main() {
    // pc.instanceOffset = exact GpuInstanceData index of the animal
    // pc.cascadeIndex   = active LOD shell count (6, 12, or 24)
    // pc.param0         = species physical fur coat length (meters)
    // pc.param1         = object-space clumped lock density
    GpuInstanceData inst = instances[pc.instanceOffset];
    uint shellCount = max(pc.cascadeIndex, 1u);
    uint shellIdx   = uint(gl_InstanceIndex) + 1u;
    float shellFrac = float(shellIdx) / float(shellCount);

    // Exact current-frame and previous-frame GPU skeletal skinning
    vec3 localPos = inPos;
    vec3 localNrm = inNormal;
    applyHumanSkinning(localPos, localNrm, inBoneData, inst.animParams);

    vec3 prevLocalPos = inPos;
    vec3 prevLocalNrm = inNormal;
    applyHumanSkinning(prevLocalPos, prevLocalNrm, inBoneData, inst.prevAnimParams);

    mat3 model3 = mat3(inst.model);
    vec3 c0 = cross(model3[1], model3[2]);
    vec3 c1 = cross(model3[2], model3[0]);
    vec3 c2 = cross(model3[0], model3[1]);
    float detSign = (dot(model3[0], c0) < 0.0) ? -1.0 : 1.0;
    mat3 normalMat = mat3(c0, c1, c2) * detSign;

    mat3 prevModel3 = mat3(inst.prevModel);
    vec3 pc0 = cross(prevModel3[1], prevModel3[2]);
    vec3 pc1 = cross(prevModel3[2], prevModel3[0]);
    vec3 pc2 = cross(prevModel3[0], prevModel3[1]);
    float prevDetSign = (dot(prevModel3[0], pc0) < 0.0) ? -1.0 : 1.0;
    mat3 prevNormalMat = mat3(pc0, pc1, pc2) * prevDetSign;

    vec3 N     = normalize(normalMat * localNrm);
    vec3 prevN = normalize(prevNormalMat * prevLocalNrm);

    // Anatomical fur length weighting by glTF bone region:
    //   0 = torso (1.0x), 1..4 = legs/paws (sleek 0.54x), 5 = head/neck/mane (plush 1.48x), 6 = tail (bushy 1.55x)
    int part = int(inBoneData.x + 0.5);
    float regionScale = 1.0;
    if (part >= 1 && part <= 4) {
        regionScale = 0.54;
    } else if (part == 5) {
        regionScale = 1.48;
    } else if (part == 6) {
        regionScale = 1.55;
    }

    float furLen  = pc.param0 * regionScale;
    float shellSq = shellFrac * shellFrac;

    vec4 baseWorld     = inst.model * vec4(localPos, 1.0);
    vec4 prevBaseWorld = inst.prevModel * vec4(prevLocalPos, 1.0);

    // Directional rear-body + gravity grooming comb so shells shear into visible overlapping shaggy hair locks!
    vec3 animalFwd     = normalize(vec3(inst.model[2].x, 0.0, inst.model[2].z) + vec3(0.0, 0.0, 1e-5));
    vec3 prevAnimalFwd = normalize(vec3(inst.prevModel[2].x, 0.0, inst.prevModel[2].z) + vec3(0.0, 0.0, 1e-5));
    vec3 combCurr = normalize(-animalFwd * 0.58 + vec3(0.0, -0.72, 0.0));
    vec3 combPrev = normalize(-prevAnimalFwd * 0.58 + vec3(0.0, -0.72, 0.0));

    // Gentle breeze flutter (matched across curr & prev frames for clean TAA!)
    float tCurr = scene.cameraPosTime.w;
    float tPrev = scene.activeShadowDirTime.w;
    float windAmp = (0.09 + 0.16 * scene.weatherParams.x) * furLen * shellSq;
    float phaseCurr = tCurr * 2.7 + baseWorld.x * 2.1 + baseWorld.z * 1.9 + baseWorld.y * 1.4;
    float phasePrev = tPrev * 2.7 + prevBaseWorld.x * 2.1 + prevBaseWorld.z * 1.9 + prevBaseWorld.y * 1.4;
    vec3 windCurr = vec3(sin(phaseCurr), 0.25 * cos(phaseCurr * 1.3), cos(phaseCurr * 0.85)) * windAmp;
    vec3 windPrev = vec3(sin(phasePrev), 0.25 * cos(phasePrev * 1.3), cos(phasePrev * 0.85)) * windAmp;

    // Extrude outward along normal + quadratic groomed comb drape!
    vec3 extrudeCurr = N * (furLen * shellFrac) + combCurr * (furLen * 0.56 * shellSq) + windCurr;
    vec3 extrudePrev = prevN * (furLen * shellFrac) + combPrev * (furLen * 0.56 * shellSq) + windPrev;

    vec4 worldPos     = vec4(baseWorld.xyz + extrudeCurr, 1.0);
    vec4 prevWorldPos = vec4(prevBaseWorld.xyz + extrudePrev, 1.0);

    vec3 T = model3 * inTangent.xyz;
    T = T - N * dot(T, N);
    float tLen = length(T);
    if (tLen > 1e-4) {
        T /= tLen;
    } else {
        vec3 upRef = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        T = normalize(cross(upRef, N));
    }

    vWorldPos           = worldPos.xyz;
    vWorldNormal        = N;
    vWorldTangent       = vec4(T, inTangent.w >= 0.0 ? 1.0 : -1.0);
    vUV                 = inUV;
    vVertColor          = inColor;
    vCurrClipUnjittered = scene.viewProjUnjittered * worldPos;
    vPrevClipUnjittered = scene.prevViewProj * prevWorldPos;
    vAlbedoTint         = inst.albedoTint;
    vPbrParams          = inst.pbrParams;
    vLocalPos           = inPos;
    vShellFrac          = shellFrac;
    vStrandDensity      = pc.param1;
    vPartBoost          = regionScale;

    gl_Position = scene.viewProj * worldPos;
}
