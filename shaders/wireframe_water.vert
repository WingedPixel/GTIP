#version 460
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
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    vec4 worldPos = instances[instIdx].model * vec4(inPos, 1.0);

    vec3 waveN;
    worldPos.y += evalOceanWave(worldPos.xz, scene.cameraPosTime.w, waveN);

    vCamDist = length(worldPos.xyz - scene.cameraPosTime.xyz);
    vMeshKind = 2.0; // Simulated Gerstner Ocean Water

    gl_Position = scene.viewProjUnjittered * worldPos;
}
