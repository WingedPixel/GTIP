#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in float vCamDist;
layout(location = 1) in float vMeshKind;

layout(location = 0) out vec4 outColor;

void main() {
    float distFade = 1.0 - smoothstep(220.0, 950.0, vCamDist);

    if (pc.param0 >= 1.5) {
        // Mode 2: Dark Magenta Wireframe Overlay directly over the normal lit world!
        vec3 darkMagenta = vec3(0.46, 0.02, 0.34);
        float alpha = mix(0.32, 0.90, distFade);
        outColor = vec4(darkMagenta, alpha);
    } else {
        // Mode 1: Pure Wireframe World (clean depth-tested wireframe on dark slate backdrop)
        vec3 col;
        if (vMeshKind > 1.5) {
            col = vec3(0.24, 0.62, 0.95); // Ocean Gerstner mesh
        } else if (vMeshKind > 0.5) {
            col = vec3(0.22, 0.86, 0.64); // CDLOD Quadtree Terrain mesh
        } else {
            col = vec3(0.76, 0.90, 1.00); // City, buildings, roads, vehicles, characters
        }
        col *= mix(0.28, 1.0, distFade);
        outColor = vec4(col, 1.0);
    }
}
