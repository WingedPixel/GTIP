#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vLocalUV;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vType;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 rgb = vColor.rgb;
    float alpha = vColor.a;

    // Avoid discard so hardware Early-Z / Hi-Z stays enabled (alpha=0.0 blends cleanly as no-op! GPU #L4)
    if (vType > 3.5) {
        // Type 4: Small crisp bouncing raindrop micro-droplet cluster (4 tiny glistening water beads)
        float r2 = dot(vLocalUV, vLocalUV);
        if (r2 >= 1.0) {
            outColor = vec4(0.0);
            return;
        }
        const vec2 beadPos[4] = vec2[4](
            vec2(-0.42,  0.18),
            vec2( 0.04,  0.44),
            vec2( 0.44,  0.14),
            vec2(-0.14, -0.18)
        );
        const float beadSize[4] = float[4](0.17, 0.19, 0.16, 0.15);
        float drops = 0.0;
        for (int b = 0; b < 4; ++b) {
            vec2 rel = (vLocalUV - beadPos[b]) / beadSize[b];
            rel.y *= 0.72;
            float d2 = dot(rel, rel);
            drops = max(drops, exp(-d2 * 2.4) * smoothstep(1.35, 0.45, sqrt(d2)));
        }
        vec3 splatLit = max(scene.skyHorizonColor.rgb * 1.10 + vec3(0.42, 0.48, 0.58) + vec3(0.85, 0.95, 1.15) * scene.weatherParams.w, vec3(0.38));
        rgb *= splatLit;
        alpha = clamp(alpha * drops * 0.85, 0.0, 0.88);
        outColor = vec4(max(rgb, vec3(0.0)), (alpha < 0.008) ? 0.0 : alpha);
        return;
    }

    if (vType > 2.5) {
        // Type 3: Crisp near-vertical falling raindrop filament with dynamic light shimmer & luminous tip
        float coreX = exp(-vLocalUV.x * vLocalUV.x * 4.5);
        float glintCore = exp(-vLocalUV.x * vLocalUV.x * 16.0) * 0.45;
        float yFade = smoothstep(1.0, 0.15, abs(vLocalUV.y));
        float tipBoost = 1.0 + smoothstep(-0.2, 0.78, vLocalUV.y) * 0.48;
        float streak = (coreX + glintCore) * yFade;
        vec3 rainLit = max(scene.skyHorizonColor.rgb * 1.15 + vec3(0.48, 0.56, 0.68) + vec3(0.95, 1.10, 1.35) * scene.weatherParams.w, vec3(0.42));
        rgb = rgb * rainLit * tipBoost;
        alpha = clamp(alpha * streak * 0.85, 0.0, 0.82);
        outColor = vec4(max(rgb, vec3(0.0)), (alpha < 0.005) ? 0.0 : alpha);
        return;
    }

    float r = length(vLocalUV);
    if (r >= 1.0) {
        outColor = vec4(0.0);
        return;
    }

    if (vType < 0.5) {
        // Type 0: Soft radial smoke / tire dust / ocean water spray
        float radial = pow(1.0 - r * r, 1.85);
        float wisp = 0.82 + 0.18 * sin(vLocalUV.x * 5.0 + scene.cameraPosTime.w * 2.0) * cos(vLocalUV.y * 5.0);
        alpha *= radial * wisp;
        vec3 envLit = max(scene.skyHorizonColor.rgb * 0.55 + scene.sunColorTimeOfDay.rgb * (scene.sunDirIntensity.w * 0.25), vec3(0.18));
        rgb *= envLit;
    } else if (vType < 1.5) {
        // Type 1: Intense HDR sparks / bullet tracers / muzzle flashes
        float core = exp(-r * r * 14.0);
        float halo = exp(-r * 3.8) * 0.55;
        float rTerm = max(0.0, 1.0 - abs(vLocalUV.x * vLocalUV.y) * 18.0);
        float rays = (rTerm * rTerm * rTerm) * exp(-r * 3.0) * 0.45;
        float intensity = core * 2.8 + halo + rays;
        rgb = mix(rgb, vec3(1.0, 0.96, 0.88), clamp(core * 0.85, 0.0, 1.0)) * intensity;
        alpha *= clamp(core + halo, 0.0, 1.0);
    } else {
        // Type 2: Pulsing police siren / neon bloom corona with subtle anamorphic streak
        float pulse = 0.85 + 0.15 * sin(scene.cameraPosTime.w * 14.0);
        float core = exp(-r * r * 9.0) * 1.8;
        float streak = exp(-abs(vLocalUV.y) * 9.5) * exp(-abs(vLocalUV.x) * 2.1) * 0.75;
        float glow = exp(-r * 2.9) * 0.55;
        float total = (core + streak + glow) * pulse;
        rgb = rgb * total * 1.45;
        alpha *= clamp(total * 0.7, 0.0, 1.0);
    }

    alpha = clamp(alpha, 0.0, 1.0);
    outColor = vec4(max(rgb, vec3(0.0)), (alpha < 0.002) ? 0.0 : alpha);
}
