#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "decal_common.glsl"

layout(location = 0) flat in uint vDecalIdx;

layout(location = 0) out vec4 outAlbedo;      // RGB blended via SRC_ALPHA into gbufAlbedo.rgb
layout(location = 1) out vec4 outNormalRough; // RGB blended via SRC_ALPHA into gbufNormal.rgb

void main() {
    DecalSurface s;
    if (!evaluateDeferredDecal(vDecalIdx, s)) {
        discard;
    }
    outAlbedo      = vec4(s.albedo, s.albedoAlpha);
    outNormalRough = vec4(s.worldNormal, s.normalAlpha);
}
