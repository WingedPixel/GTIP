#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "decal_common.glsl"

layout(location = 0) flat in uint vDecalIdx;

layout(location = 0) out vec4 outAlbedo;      // A channel ONLY (MIN blend -> gbufAlbedo.a AO)
layout(location = 1) out vec4 outNormalRough; // A channel ONLY (MIN blend -> gbufNormal.a Roughness)
layout(location = 2) out vec4 outMaterial;    // R & A channels ONLY (MAX blend -> gbufMaterial Metallic & Clearcoat)

void main() {
    DecalSurface s;
    if (!evaluateDeferredDecal(vDecalIdx, s)) {
        discard;
    }
    outAlbedo      = vec4(0.0, 0.0, 0.0, mix(1.0, s.ao, s.aoAlpha));
    outNormalRough = vec4(0.0, 0.0, 0.0, mix(1.0, s.roughness, s.roughAlpha));
    outMaterial    = vec4(s.metallic * s.pbrAlpha, 0.0, 0.0, s.coat * s.pbrAlpha);
}
