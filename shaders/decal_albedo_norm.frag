#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "decal_common.glsl"

layout(location = 0) flat in uint vDecalIdx;

layout(location = 0) out vec4 outAlbedo;      // RGB=albedo (SRC_ALPHA blend), A=AO (MIN blend)
layout(location = 1) out vec4 outNormalRough; // RGB=worldNormal (SRC_ALPHA blend), A=roughness (MIN blend)
layout(location = 2) out vec4 outMaterial;    // RGBA (MAX blend): R=metallic, G=emissive/12, B=0 (preserves matType), A=coat

void main() {
    DecalSurface s;
    if (!evaluateDeferredDecal(vDecalIdx, s)) {
        discard;
    }
    // Single-pass 3-MRT deferred decal output (GPU #M1)
    // Note: outNormalRough.rgb is already surfN + decal bump, so alpha = mix(1.0, roughness, roughAlpha)
    // blends normals cleanly while applying exact MIN roughness; outMaterial writes R=metallic & A=coat via MAX
    // with B=0.0 so underlying G-Buffer materialType is never overwritten.
    outAlbedo      = vec4(s.albedo, s.albedoAlpha);
    outNormalRough = vec4(s.worldNormal, mix(1.0, s.roughness, s.roughAlpha));
    outMaterial    = vec4(s.metallic * s.pbrAlpha, 0.0, 0.0, s.coat * s.pbrAlpha);
}
