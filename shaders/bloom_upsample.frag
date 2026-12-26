#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D uBloomSrc;

void main() {
    vec2 texel = vec2(pc.param0, pc.param1);
    if (texel.x <= 0.0 || texel.y <= 0.0) {
        texel = 1.0 / vec2(textureSize(uBloomSrc, 0));
    }

    // 9-tap Jimenez tent filter upsample for silky smooth HDR bloom
    vec3 a = texture(uBloomSrc, vUV + vec2(-texel.x, -texel.y)).rgb;
    vec3 b = texture(uBloomSrc, vUV + vec2( 0.0,     -texel.y)).rgb;
    vec3 c = texture(uBloomSrc, vUV + vec2( texel.x, -texel.y)).rgb;

    vec3 d = texture(uBloomSrc, vUV + vec2(-texel.x,  0.0)).rgb;
    vec3 e = texture(uBloomSrc, vUV).rgb;
    vec3 f = texture(uBloomSrc, vUV + vec2( texel.x,  0.0)).rgb;

    vec3 g = texture(uBloomSrc, vUV + vec2(-texel.x,  texel.y)).rgb;
    vec3 h = texture(uBloomSrc, vUV + vec2( 0.0,      texel.y)).rgb;
    vec3 i = texture(uBloomSrc, vUV + vec2( texel.x,  texel.y)).rgb;

    vec3 tent = e * 4.0 + (b + d + f + h) * 2.0 + (a + c + g + i);
    tent *= (1.0 / 16.0);

    outColor = vec4(max(tent, vec3(0.0)), 1.0);
}
