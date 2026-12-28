#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec2 vHeightUV;
layout(location = 2) in vec4 vCurrClipUnjittered;
layout(location = 3) in vec4 vPrevClipUnjittered;
layout(location = 4) in float vLodLevel;
layout(location = 5) in float vIsSkirt;

void main() {
    if (isInsideCaveTerrainCutout(vWorldPos)) discard;
}
