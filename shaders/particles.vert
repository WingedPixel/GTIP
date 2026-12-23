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

    // Type 3: Thicker, crisp world-space slanted falling rain streaks (distance-compensated width!)
    // Type 4: Ground/surface raindrop splash crown & expanding splat ring!
    vec3 worldPos;
    if (inType > 3.5) {
        // Horizontal splash crown tilted slightly toward camera so it reads crisply from low driving angles
        vec3 upMix = normalize(mix(vec3(0.0, 1.0, 0.0), camUp, 0.42));
        worldPos = inPos + (camRight * corner.x + upMix * corner.y) * inSize;
    } else if (inType > 2.5) {
        vec3 rainAxis = normalize(vec3(scene.weatherWind.x * 0.08, -1.0, scene.weatherWind.y * 0.08));
        vec3 toCamVec = scene.cameraPosTime.xyz - inPos;
        float camDist = max(length(toCamVec), 0.5);
        vec3 toCam = toCamVec / camDist;
        vec3 sideAxis = normalize(cross(toCam, rainAxis) + vec3(1e-4, 0.0, 0.0));
        // Thick enough to survive TAA & read clearly across the whole street (min angular thickness at distance!)
        float halfW = max(inSize * 0.115, camDist * 0.0034);
        float halfH = inSize * 1.95;
        worldPos = inPos + sideAxis * (corner.x * halfW) + rainAxis * (corner.y * halfH);
    } else {
        // Slightly stretch horizontal halo for siren/neon flares (type == 2)
        vec2 scale = (inType > 1.5) ? vec2(1.45, 1.0) : vec2(1.0);
        worldPos = inPos + (camRight * (corner.x * scale.x) + camUp * (corner.y * scale.y)) * inSize;
    }

    vLocalUV = corner;
    vColor = inColor;
    vType = inType;

    gl_Position = scene.viewProj * vec4(worldPos, 1.0);
}
