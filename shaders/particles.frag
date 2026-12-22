#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vLocalUV;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vType;

layout(location = 0) out vec4 outColor;

void main() {
    float r = length(vLocalUV);
    if (r >= 1.0) {
        discard;
    }

    vec3 rgb = vColor.rgb;
    float alpha = vColor.a;

    if (vType < 0.5) {
        // Type 0: Soft radial smoke / tire dust / ocean water spray
        float radial = pow(1.0 - r * r, 1.85);
        float wisp = 0.82 + 0.18 * sin(vLocalUV.x * 5.0 + scene.cameraPosTime.w * 2.0) * cos(vLocalUV.y * 5.0);
        alpha *= radial * wisp;
        // Modulate smoke softly with ambient sky + sun so it integrates naturally at day & night
        vec3 envLit = max(scene.skyHorizonColor.rgb * 0.55 + scene.sunColorTimeOfDay.rgb * (scene.sunDirIntensity.w * 0.25), vec3(0.18));
        rgb *= envLit;
    } else if (vType < 1.5) {
        // Type 1: Intense HDR sparks / bullet tracers / muzzle flashes
        float core = exp(-r * r * 14.0);
        float halo = exp(-r * 3.8) * 0.55;
        float rays = pow(max(0.0, 1.0 - abs(vLocalUV.x * vLocalUV.y) * 18.0), 3.0) * exp(-r * 3.0) * 0.45;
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

    if (alpha < 0.002) {
        discard;
    }
    outColor = vec4(max(rgb, vec3(0.0)), clamp(alpha, 0.0, 1.0));
}
