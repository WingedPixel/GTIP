#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    mat4 model = instances[instIdx].model;
    vec4 worldPos = model * vec4(inPos, 1.0);
    uint cIdx = min(pc.cascadeIndex, uint(MAX_CSM_CASCADES - 1));
    gl_Position = cascades.lightViewProj[cIdx] * worldPos;
}
