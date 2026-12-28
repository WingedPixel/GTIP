#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// Physically Based Translucent Tempered Storefront Glass & Industrial Bay Panel Shader
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec2 vUV;
layout(location = 3) flat in vec4 vAlbedoTint;
layout(location = 4) flat in vec4 vPbrParams;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 camPos = scene.cameraPosTime.xyz;
    vec3 toCam  = camPos - vWorldPos;
    float dist  = length(toCam);
    vec3 V      = toCam / max(dist, 1e-4);

    vec3 N = normalize(vWorldNormal);
    if (dot(N, V) < 0.0) N = -N;

    vec3 L        = normalize(scene.sunDirIntensity.xyz);
    float sunInt  = scene.sunDirIntensity.w;
    vec3 sunCol   = scene.sunColorTimeOfDay.rgb;
    vec3 skyZen   = scene.skyZenithColor.rgb;
    vec3 skyHor   = scene.skyHorizonColor.rgb;
    float ambBoost = max(scene.skyZenithColor.w, 0.25);

    // Distance fog matching world atmosphere
    float fogDensity = max(scene.skyHorizonColor.w, 0.00055);
    float fogFactor  = 1.0 - exp(-pow(dist * fogDensity * 0.92, 1.35));
    fogFactor = clamp(fogFactor, 0.0, 0.92);
    vec3 fogCol = mix(skyHor, skyZen, 0.22);

    // Style mode: vPbrParams.z > 0.5 => Heavy-duty Industrial Warehouse Freight Bay Door
    // (corrugated steel lower panel with safety-yellow hazard stripe + upper clear vision glass!)
    bool isWarehouse = (vPbrParams.z > 0.5);
    if (isWarehouse && vUV.y < 0.58) {
        // Horizontal ribbed steel corrugations
        float rib = 0.5 + 0.5 * sin(vUV.y * 92.0);
        vec3 ribN = normalize(N + vec3(0.0, (rib - 0.5) * 0.22, 0.0));
        vec3 baseCol = mix(vec3(0.26, 0.30, 0.35), vec3(0.36, 0.41, 0.47), rib);

        // Industrial yellow/black diagonal safety hazard band near bottom kickplate (v in [0.02..0.14])
        if (vUV.y > 0.02 && vUV.y < 0.14) {
            float stripe = fract((vUV.x * 5.0 + vUV.y * 4.5));
            baseCol = (stripe < 0.52) ? vec3(0.92, 0.72, 0.10) : vec3(0.10, 0.11, 0.12);
        }
        // Horizontal reinforcement divider bar right below the upper vision glass
        if (vUV.y > 0.54) {
            baseCol = vec3(0.18, 0.21, 0.25);
        }

        float NdotL = max(dot(ribN, L), 0.0);
        vec3 H = normalize(L + V);
        float spec = pow(max(dot(ribN, H), 0.0), 42.0) * 0.45;
        vec3 ambient = mix(vec3(0.12, 0.14, 0.17), skyHor, 0.45) * ambBoost;
        vec3 lit = baseCol * (ambient + sunCol * sunInt * (0.20 + 0.80 * NdotL)) + sunCol * sunInt * spec;
        lit = mix(lit, fogCol, fogFactor);
        outColor = vec4(lit, 0.99);
        return;
    }

    // ---- Commercial / Civic / Residential Tempered Architectural Sliding Glass ----
    float NdotV = clamp(dot(N, V), 0.0, 1.0);
    // Physical dielectric glass Schlick Fresnel (F0 = 0.055 for architectural tempered glass)
    float fresnel = 0.055 + 0.945 * pow(1.0 - NdotV, 4.2);

    // Crisp reflected sky & horizon gradient + subtle city bounce
    vec3 R = reflect(-V, N);
    float rUp = clamp(R.y, -0.35, 1.0);
    vec3 groundRefl = mix(vec3(0.14, 0.15, 0.17), skyHor * 0.55, 0.5) * ambBoost;
    vec3 skyRefl    = mix(skyHor * 1.15, skyZen * 1.25, smoothstep(0.0, 0.72, max(rUp, 0.0)));
    vec3 envRefl    = mix(groundRefl, skyRefl, smoothstep(-0.18, 0.18, rUp));

    // Crisp sun GGX specular sparkle + broad sky-glow sheen
    vec3 H = normalize(L + V);
    float NdotH = max(dot(N, H), 0.0);
    float sunSpec = pow(NdotH, 320.0) * 3.8 + pow(NdotH, 36.0) * 0.28;
    vec3 reflCol = envRefl + sunCol * sunInt * sunSpec;

    // Subtle glass-pane diagonal light sheen so the transparent pane reads crisply even head-on!
    float diagSheen = smoothstep(0.45, 0.85, sin((vUV.x * 1.6 + vUV.y * 0.9) * 3.14159)) * 0.06;

    // Subtle architectural cool blue-teal tempered glass tint + crisp beveled edge highlight
    vec3 glassTint = vAlbedoTint.rgb * vec3(0.42, 0.62, 0.72);
    float edgeMask = max(
        smoothstep(0.026, 0.0, vUV.x) + smoothstep(0.974, 1.0, vUV.x),
        smoothstep(0.018, 0.0, vUV.y) + smoothstep(0.982, 1.0, vUV.y)
    );
    edgeMask = clamp(edgeMask, 0.0, 1.0);

    // Classic commercial frosted-white eye-level safety decal stripe ("AUTOMATIC DOOR" band at v ~ 0.53..0.565)
    float safetyBand = 0.0;
    if (!isWarehouse) {
        float bandV = smoothstep(0.525, 0.534, vUV.y) * smoothstep(0.570, 0.561, vUV.y);
        float marginX = smoothstep(0.04, 0.08, vUV.x) * smoothstep(0.96, 0.92, vUV.x);
        float dash = 0.62 + 0.38 * smoothstep(0.18, 0.26, abs(fract(vUV.x * 8.0) - 0.5));
        safetyBand = bandV * marginX * dash;
    }

    // Crystal-clear architectural tempered glass: vibrant lit interiors shine right through face-on,
    // while Fresnel & GGX sun specular catch crisp glossy sky reflections at grazing angles!
    vec3 bodyCol = glassTint * (0.14 * ambBoost + 0.08 * sunInt) + reflCol * (0.16 + 0.88 * fresnel) + vec3(diagSheen * 0.55) * skyHor;
    vec3 frostCol = vec3(0.90, 0.94, 0.98) * (0.48 * ambBoost + 0.42 * sunInt * max(dot(N, L), 0.25));

    vec3 finalCol = mix(bodyCol, frostCol, safetyBand * 0.78);
    // Crisp tempered-glass edge specular rim
    finalCol += vec3(0.58, 0.82, 0.90) * edgeMask * (0.30 * ambBoost + 0.28 * sunInt);

    float alpha = clamp(0.12 + fresnel * 0.56 + edgeMask * 0.22 + safetyBand * 0.34 + sunSpec * 0.16, 0.11, 0.84);

    finalCol = mix(finalCol, fogCol, fogFactor);
    outColor = vec4(finalCol, alpha * (1.0 - fogFactor * 0.55));
}
