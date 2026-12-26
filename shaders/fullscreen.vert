#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0

layout(location = 0) out vec2 vUV;

void main() {
    // Fullscreen triangle covering Vulkan clip space:
    // UV (0,0) -> (-1,-1) top-left, UV (1,1) -> (+1,+1) bottom-right
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    vUV = uv;
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
