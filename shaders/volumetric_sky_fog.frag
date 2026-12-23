#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D uGBufAlbedo;
layout(set = 1, binding = 1) uniform sampler2D uGBufNormal;
layout(set = 1, binding = 2) uniform sampler2D uGBufMaterial;
layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 5) uniform sampler2DArray uCsmShadowMap;
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;
layout(set = 1, binding = 9) uniform sampler2D uSsrTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

float hash31(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

float noise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = hash31(i + vec3(0, 0, 0));
    float n100 = hash31(i + vec3(1, 0, 0));
    float n010 = hash31(i + vec3(0, 1, 0));
    float n110 = hash31(i + vec3(1, 1, 0));
    float n001 = hash31(i + vec3(0, 0, 1));
    float n101 = hash31(i + vec3(1, 0, 1));
    float n011 = hash31(i + vec3(0, 1, 1));
    float n111 = hash31(i + vec3(1, 1, 1));

    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    float nxy0 = mix(nx00, nx10, f.y);
    float nxy1 = mix(nx01, nx11, f.y);
    return mix(nxy0, nxy1, f.z);
}

float fbmCloud3D(vec3 p) {
    float v = 0.0;
    float a = 0.52;
    for (int i = 0; i < 4; ++i) {
        v += a * noise3D(p);
        p = p * 2.03 + vec3(17.1, 31.7, 11.3);
        a *= 0.48;
    }
    return v;
}

float henyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0 - g2) / max(4.0 * PI * pow(1.0 + g2 - 2.0 * g * cosTheta, 1.5), 1e-4);
}

// Evaluate volumetric cumulus cloud density between altitude 160m..420m
float sampleCloudDensity(vec3 pos, float time, float coverage) {
    const float CLOUD_BOT = 160.0;
    const float CLOUD_TOP = 420.0;
    float hNorm = (pos.y - CLOUD_BOT) / (CLOUD_TOP - CLOUD_BOT);
    if (hNorm <= 0.0 || hNorm >= 1.0) return 0.0;

    // Cumulus vertical profile: flat base, billowy dome top
    float heightGrad = smoothstep(0.0, 0.18, hNorm) * (1.0 - smoothstep(0.62, 1.0, hNorm));

    vec3 wind = vec3(time * 4.5, 0.0, -time * 2.2);
    float baseShape = fbmCloud3D((pos + wind) * vec3(0.0024, 0.0042, 0.0024));
    float detailErode = noise3D((pos + wind * 1.4) * 0.011);

    float thresh = mix(0.76, 0.34, clamp(coverage, 0.0, 1.0));
    float d = smoothstep(thresh, thresh + 0.28, baseShape * heightGrad * 1.35);
    d = max(0.0, d - (1.0 - detailErode) * 0.22 * (1.0 - d * 0.5));
    return d * 0.045;
}

vec4 raymarchVolumetricClouds(vec3 rayOrigin, vec3 rayDir, vec3 sunDir, vec3 sunCol, float sunInt, float jitter) {
    const float CLOUD_BOT = 160.0;
    const float CLOUD_TOP = 420.0;

    if (rayDir.y < 0.012) {
        return vec4(0.0, 0.0, 0.0, 1.0); // rgb=inscatter, a=transmittance
    }

    float tBot = (CLOUD_BOT - rayOrigin.y) / rayDir.y;
    float tTop = (CLOUD_TOP - rayOrigin.y) / rayDir.y;
    float tStart = max(min(tBot, tTop), 10.0);
    float tEnd   = min(max(tBot, tTop), 3600.0);
    if (tEnd <= tStart) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }

    const int STEPS = 18;
    float stepLen = (tEnd - tStart) / float(STEPS);
    float time = scene.cameraPosTime.w;
    float coverage = scene.featureFlags2.z;

    float cosTheta = dot(rayDir, sunDir);
    // Dual-lobe Henyey-Greenstein phase for bright silver-lining + soft back-scatter
    float phase = mix(henyeyGreenstein(cosTheta, 0.72), henyeyGreenstein(cosTheta, -0.22), 0.35);
    float sunUp = smoothstep(-0.08, 0.16, sunDir.y);

    vec3 lightAccum = vec3(0.0);
    float transmittance = 1.0;

    for (int i = 0; i < STEPS; ++i) {
        float t = tStart + (float(i) + jitter) * stepLen;
        vec3 p = rayOrigin + rayDir * t;
        float dens = sampleCloudDensity(p, time, coverage);

        if (dens > 1e-4) {
            // 4-step sun shadow march inside cloud volume
            float sunOptDepth = 0.0;
            float sunStep = 28.0;
            for (int s = 1; s <= 4; ++s) {
                vec3 sp = p + sunDir * (float(s) * sunStep);
                sunOptDepth += sampleCloudDensity(sp, time, coverage) * sunStep;
            }

            // Beer-Powder multi-scattering approximation
            float beer = exp(-sunOptDepth * 1.15);
            float powder = 1.0 - exp(-sunOptDepth * 2.2);
            float sunTrans = mix(beer, beer * (0.55 + 0.9 * powder), 0.65);
            // Secondary deep multiple-scattering floor so thick clouds never turn pitch black
            float multiScatter = exp(-sunOptDepth * 0.25) * 0.35;

            float hNorm = clamp((p.y - CLOUD_BOT) / (CLOUD_TOP - CLOUD_BOT), 0.0, 1.0);
            vec3 directCloud = sunCol * (sunInt * sunUp * (sunTrans * phase * 2.8 + multiScatter * 0.45));
            vec3 ambientCloud = mix(scene.skyHorizonColor.rgb * 0.38, scene.skyZenithColor.rgb * 0.68, hNorm);

            vec3 scatterCol = directCloud + ambientCloud;
            float stepTrans = exp(-dens * stepLen);
            lightAccum += transmittance * scatterCol * (1.0 - stepTrans);
            transmittance *= stepTrans;

            if (transmittance < 0.02) {
                transmittance = 0.0;
                break;
            }
        }
    }

    // Distance fade toward horizon so distant clouds blend gracefully into atmospheric haze
    float horizFade = smoothstep(0.012, 0.16, rayDir.y);
    lightAccum *= horizFade;
    transmittance = mix(1.0, transmittance, horizFade);

    return vec4(lightAccum, transmittance);
}

// Fast single-tap CSM lookup for volumetric sun shafts (god rays)
float sampleShadowFast(vec3 worldPos, float viewDist) {
    if (scene.featureFlags0.y < 0.5) return 1.0;

    vec4 splits = cascades.splitDepths;
    int cIdx = 3;
    if (viewDist < splits.x) cIdx = 0;
    else if (viewDist < splits.y) cIdx = 1;
    else if (viewDist < splits.z) cIdx = 2;

    if (viewDist > splits.w) return 1.0;

    vec4 lightClip = cascades.lightViewProj[cIdx] * vec4(worldPos, 1.0);
    vec3 lightNDC = lightClip.xyz / max(lightClip.w, 1e-5);
    vec2 shadowUV = lightNDC.xy * 0.5 + 0.5;
    if (any(lessThan(shadowUV, vec2(0.002))) || any(greaterThan(shadowUV, vec2(0.998))) || lightNDC.z <= 0.0 || lightNDC.z >= 1.0) {
        return 1.0;
    }
    float mapDepth = texture(uCsmShadowMap, vec3(shadowUV, float(cIdx))).r;
    return (lightNDC.z - 0.0012 <= mapDepth) ? 1.0 : 0.0;
}

vec3 evalStarfield(vec3 dir, float nightFactor, float time) {
    if (nightFactor < 0.05 || dir.y < 0.02) return vec3(0.0);
    vec3 cell = floor(dir * 260.0);
    float h = hash31(cell);
    float star = smoothstep(0.9965, 0.9998, h);
    float twinkle = 0.65 + 0.35 * sin(time * (2.5 + fract(h * 73.1) * 4.0) + h * 100.0);
    vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.90, 0.72), fract(h * 19.3));
    return tint * (star * twinkle * nightFactor * smoothstep(0.02, 0.25, dir.y) * 1.6);
}

void main() {
    float depth = texture(uDepthTex, vUV).r;
    vec3 camPos = scene.cameraPosTime.xyz;
    float time = scene.cameraPosTime.w;

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunInt = scene.sunDirIntensity.w;
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    float tod = scene.sunColorTimeOfDay.w;
    vec3 zenithCol = scene.skyZenithColor.rgb;
    vec3 horizonCol = scene.skyHorizonColor.rgb;

    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);
    float nightFactor = clamp(max(smoothstep(17.5, 20.2, tod), 1.0 - smoothstep(4.5, 7.0, tod)), 0.0, 1.0);

    // Blue-noise jitter for volumetric clouds & god rays
    vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 13.0, float(scene.frameIndex % 64u) * 29.0)) / vec2(textureSize(uBlueNoise, 0));
    float jitter = texture(uBlueNoise, bnUV).r;

    vec3 rayTarget = reconstructWorldPos(vUV, min(depth, 0.9995));
    vec3 rayVec = rayTarget - camPos;
    float dist = (depth >= 0.9999) ? 1800.0 : length(rayVec);
    vec3 rayDir = normalize(rayVec);

    vec3 color = texture(uHdrSceneTex, vUV).rgb;

    if (depth >= 0.9999) {
        // 1. Atmospheric Sky + Twinkling Stars + Moon + Volumetric Clouds
        vec3 sky = evalAtmosphericSky(rayDir, sunDir, sunCol * max(sunInt * 0.45, 0.2), zenithCol, horizonCol);
        sky += evalStarfield(rayDir, nightFactor, time);

        // Soft moon disk & lunar halo at night
        vec3 moonDir = normalize(vec3(-sunDir.x, max(-sunDir.y, 0.28), -sunDir.z));
        float moonCos = max(dot(rayDir, moonDir), 0.0);
        float moonDisk = smoothstep(0.99945, 0.99975, moonCos) * 3.5;
        float moonHalo = pow(moonCos, 32.0) * 0.22;
        sky += vec3(0.75, 0.84, 1.0) * (moonDisk + moonHalo) * nightFactor;

        if (scene.featureFlags1.z > 0.5) {
            vec4 clouds = raymarchVolumetricClouds(camPos, rayDir, sunDir, sunCol, sunInt, jitter);
            sky = sky * clouds.a + clouds.rgb;
        }
        color = sky;
    } else if (scene.featureFlags1.x > 0.5) {
        // 2. Composite Screen-Space Reflections (SSR) onto reflective opaque surfaces
        vec4 ssr = texture(uSsrTex, vUV);
        if (ssr.a > 0.005) {
            vec4 gNormR = texture(uGBufNormal, vUV);
            vec4 gMat   = texture(uGBufMaterial, vUV);
            vec3 gAlb   = texture(uGBufAlbedo, vUV).rgb;

            vec3 N = normalize(gNormR.xyz);
            float roughness = clamp(gNormR.a, 0.04, 0.98);
            float metallic  = gMat.r;
            float coat      = gMat.a;

            vec3 V = -rayDir;
            float NdotV = max(dot(N, V), 0.001);
            vec3 F0 = mix(vec3(0.04), gAlb, metallic);
            vec3 F = F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(1.0 - NdotV, 5.0);
            float coatF = (0.04 + 0.96 * pow(1.0 - NdotV, 5.0)) * coat;

            // Replace parallax-corrected GGX probe reflection smoothly with SSR reflection (energy-balanced delta)
            vec3 R = reflect(-V, N);
            vec3 R_parallax = parallaxCorrectCubeDir(rayTarget, R);
            float maxEnvMip = max(scene.probeBoxMin.w, 5.0);
            vec3 probeRefl = textureLod(uEnvProbeCube, R_parallax, roughness * maxEnvMip).rgb;
            vec3 reflWeight = clamp(F * (1.0 - roughness) + vec3(coatF), vec3(0.0), vec3(0.95));
            color = max(color + (ssr.rgb - probeRefl) * reflWeight * ssr.a, vec3(0.0));
        }
    }

    // 3. Volumetric Height Fog, Aerial Perspective & CSM Volumetric Sun Shafts (God Rays)
    if (scene.featureFlags1.w > 0.5) {
        float fogDensity = max(scene.skyHorizonColor.w, 0.00015);
        float maxFogDist = min(dist, 950.0);

        // Exponential height fog integrated along view ray
        float hStart = max(camPos.y, 0.0);
        float hEnd   = max(camPos.y + rayDir.y * maxFogDist, 0.0);
        float heightFalloff = 0.018;
        float avgHeightFactor = 0.5 * (exp(-hStart * heightFalloff) + exp(-hEnd * heightFalloff));
        float fogFactor = 1.0 - exp(-maxFogDist * fogDensity * avgHeightFactor * 1.15);
        if (depth >= 0.9999) {
            // Subtle horizon haze on sky near ground plane
            fogFactor *= (1.0 - smoothstep(0.0, 0.18, rayDir.y)) * 0.65;
        }
        fogFactor = clamp(fogFactor, 0.0, 0.92);

        float sunCos = max(dot(rayDir, sunDir), 0.0);
        float miePhase = henyeyGreenstein(sunCos, 0.68);
        vec3 fogColor = mix(horizonCol, zenithCol * 0.75, clamp(rayDir.y * 1.8, 0.0, 1.0));
        fogColor += sunCol * (sunInt * sunUp * pow(sunCos, 6.0) * 0.35);

        color = mix(color, fogColor, fogFactor);

        // 12-step CSM Volumetric Sun Shafts (God Rays) slicing between skyscrapers
        if (sunUp > 0.02) {
            const int SHAFT_STEPS = 12;
            float marchDist = min(dist, 165.0);
            float stepLen = marchDist / float(SHAFT_STEPS);
            float shaftAccum = 0.0;

            for (int i = 0; i < SHAFT_STEPS; ++i) {
                float t = (float(i) + jitter) * stepLen;
                vec3 samplePos = camPos + rayDir * t;
                float lit = sampleShadowFast(samplePos, t);
                float hAtten = exp(-max(samplePos.y, 0.0) * 0.014);
                shaftAccum += lit * hAtten;
            }

            shaftAccum /= float(SHAFT_STEPS);
            float shaftStrength = shaftAccum * (marchDist / 165.0) * clamp(miePhase * 1.45 + 0.08, 0.0, 2.2);
            color += sunCol * (sunInt * sunUp * fogDensity * 42.0 * shaftStrength);
        }
    }

    outColor = vec4(max(color, vec3(0.0)), 1.0);
}
