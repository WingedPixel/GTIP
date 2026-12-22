#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inColor;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vWorldNormal;
layout(location = 2) out vec4 vWorldTangent;
layout(location = 3) out vec2 vUV;
layout(location = 4) out vec4 vVertColor;
layout(location = 5) out vec4 vCurrClipUnjittered;
layout(location = 6) out vec4 vPrevClipUnjittered;
layout(location = 7) out vec4 vAlbedoTint;
layout(location = 8) out vec4 vPbrParams;

void main() {
    uint instIdx = uint(gl_InstanceIndex) + pc.instanceOffset;
    GpuInstanceData inst = instances[instIdx];

    vec4 worldPos = inst.model * vec4(inPos, 1.0);
    vec4 prevWorldPos = inst.prevModel * vec4(inPos, 1.0);

    mat3 model3 = mat3(inst.model);
    mat3 normalMat = transpose(inverse(model3));

    vec3 N = normalize(normalMat * inNormal);
    vec3 T = model3 * inTangent.xyz;
    float tLen = length(T);
    if (tLen > 1e-5) {
        T /= tLen;
        T = normalize(T - N * dot(T, N));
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

    gl_Position = scene.viewProj * worldPos;
}
