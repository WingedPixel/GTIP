#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Per-instance particle attributes (VK_VERTEX_INPUT_RATE_INSTANCE, stride 48)
layout(location = 0) in vec3 inPos;
layout(location = 1) in float inSize;
layout(location = 2) in vec4 inColor;
layout(location = 3) in float inType;

layout(location = 0) out vec2 vLocalUV;
layout(location = 1) out vec4 vColor;
layout(location = 2) out float vType;

// Compatible with BOTH 4-vertex TRIANGLE_STRIP and 6-vertex TRIANGLE_LIST draws
const vec2 QUAD_OFFSETS[6] = vec2[](
    vec2(-1.0, -1.0),
    vec2( 1.0, -1.0),
    vec2(-1.0,  1.0),
    vec2( 1.0,  1.0),
    vec2(-1.0,  1.0),
    vec2( 1.0, -1.0)
);

void main() {
    vec2 corner = QUAD_OFFSETS[gl_VertexIndex % 6];

    // Camera-facing billboard basis from view matrix
    vec3 camRight = vec3(scene.view[0][0], scene.view[1][0], scene.view[2][0]);
    vec3 camUp    = vec3(scene.view[0][1], scene.view[1][1], scene.view[2][1]);

    // Slightly stretch horizontal halo for siren/neon flares (type == 2)
    vec2 scale = (inType > 1.5) ? vec2(1.45, 1.0) : vec2(1.0);
    vec3 worldPos = inPos + (camRight * (corner.x * scale.x) + camUp * (corner.y * scale.y)) * inSize;

    vLocalUV = corner;
    vColor = inColor;
    vType = inType;

    gl_Position = scene.viewProj * vec4(worldPos, 1.0);
}
