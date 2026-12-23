#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vLocalUV;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vType;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 rgb = vColor.rgb;
    float alpha = vColor.a;

    if (vType > 3.5) {
        // Type 4: Ground / surface raindrop impact splat & splash crown
        float r = length(vLocalUV);
        if (r >= 1.0) discard;
        float ang = atan(vLocalUV.y, vLocalUV.x);
        // Expanding thin splash ring + 6 little radial crown droplets leaping outward!
        float ring = exp(-pow((r - 0.68) * 9.5, 2.0)) * 0.95;
        float crown = pow(max(0.0, sin(ang * 3.0 + vColor.b * 12.0)), 6.0) * exp(-pow((r - 0.55) * 6.0, 2.0)) * 1.15;
        float centerPop = exp(-r * r * 14.0) * 0.45;
        float mask = clamp(ring + crown + centerPop, 0.0, 1.0);
        vec3 splatLit = max(scene.skyHorizonColor.rgb * 1.15 + vec3(0.45, 0.52, 0.62) + vec3(0.9, 1.0, 1.2) * scene.weatherParams.w, vec3(0.42));
        rgb *= splatLit;
        alpha *= mask;
        if (alpha < 0.005) discard;
        outColor = vec4(max(rgb, vec3(0.0)), clamp(alpha, 0.0, 0.90));
        return;
    }

    if (vType > 2.5) {
        // Type 3: Thicker, luminous motion-stretched raindrop streak with bright center core & specular tip
        float coreX = exp(-vLocalUV.x * vLocalUV.x * 3.2);
        float glintCore = exp(-vLocalUV.x * vLocalUV.x * 12.0) * 0.55;
        float yFade = smoothstep(1.0, 0.12, abs(vLocalUV.y));
        // Slightly brighter leading drop tip at bottom (vLocalUV.y < 0)
        float tipBoost = 1.0 + smoothstep(0.2, -0.75, vLocalUV.y) * 0.55;
        float streak = (coreX + glintCore) * yFade;
        vec3 rainLit = max(scene.skyHorizonColor.rgb * 1.25 + vec3(0.55, 0.64, 0.78) + vec3(1.1, 1.25, 1.55) * scene.weatherParams.w, vec3(0.50));
        rgb *= rainLit * tipBoost;
        alpha *= streak;
        if (alpha < 0.005) discard;
        outColor = vec4(max(rgb, vec3(0.0)), clamp(alpha, 0.0, 0.92));
        return;
    }

    float r = length(vLocalUV);
    if (r >= 1.0) {
        discard;
    }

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
