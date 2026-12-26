#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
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

    // Type 3: Crisp near-vertical falling 3D rain streaks aligned exactly to true velocity vector
    // Type 4: Small bouncing micro-droplet splash burst right above wet asphalt/water
    vec3 worldPos;
    vec4 outCol = inColor;
    if (inType > 3.5) {
        // Upright camera-facing micro-droplet splash cluster (small & realistic, never a giant flat circle!)
        worldPos = inPos + (camRight * corner.x + camUp * (corner.y * 0.85)) * inSize;
    } else if (inType > 2.5) {
        // Match exact world fall velocity: {windX * 0.08, -25.0, windZ * 0.08} (~4 deg gentle natural breeze!)
        vec3 rainAxis = normalize(vec3(scene.weatherWind.x * 0.08, -25.0, scene.weatherWind.y * 0.08));
        vec3 toCamVec = scene.cameraPosTime.xyz - inPos;
        float camDist = max(length(toCamVec), 0.5);
        vec3 toCam = toCamVec / camDist;
        vec3 sideAxis = normalize(cross(toCam, rainAxis) + vec3(1e-4, 0.0, 0.0));
        // Clean distance-compensated width; softly fade ultra-near drops so none clip huge across the lens
        float halfW = clamp(max(inSize * 0.048, camDist * 0.0018), 0.008, 0.036);
        float halfH = inSize * 1.42;
        worldPos = inPos + sideAxis * (corner.x * halfW) + rainAxis * (corner.y * halfH);
        outCol.a *= smoothstep(1.2, 3.2, camDist);
    } else {
        // Slightly stretch horizontal halo for siren/neon flares (type == 2)
        vec2 scale = (inType > 1.5) ? vec2(1.45, 1.0) : vec2(1.0);
        worldPos = inPos + (camRight * (corner.x * scale.x) + camUp * (corner.y * scale.y)) * inSize;
    }

    vLocalUV = corner;
    vColor = outCol;
    vType = inType;

    gl_Position = scene.viewProj * vec4(worldPos, 1.0);
}
