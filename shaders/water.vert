#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;
layout(location = 5) in vec4 inBoneData;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vWaveNormal;
layout(location = 2) out float vWaveHeight;
layout(location = 3) out float vCrestFactor;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    mat4 model = instances[instIdx].model;
    vec4 worldPos = model * vec4(inPos, 1.0);

    vec3 waveN;
    float waveH = evalOceanWave(worldPos.xz, scene.cameraPosTime.w, waveN);
    worldPos.y += waveH;

    // Crest factor spikes on tall steep waves for realistic ocean whitecaps
    float slope = 1.0 - clamp(waveN.y, 0.0, 1.0);
    float crest = smoothstep(0.18, 0.72, waveH + slope * 1.4);

    vWorldPos = worldPos.xyz;
    vWaveNormal = waveN;
    vWaveHeight = waveH;
    vCrestFactor = crest;

    gl_Position = scene.viewProj * worldPos;
}
