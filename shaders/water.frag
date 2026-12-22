#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWaveNormal;
layout(location = 2) in float vWaveHeight;
layout(location = 3) in float vCrestFactor;

layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;
layout(set = 1, binding = 9) uniform sampler2D uSsrTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

float hash21(vec2 p) {
    p = fract(p * vec2(234.34, 435.345));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float noise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm2(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.8, 0.6, -0.6, 0.8);
    for (int i = 0; i < 4; ++i) {
        v += a * noise2D(p);
        p = rot * p * 2.05 + vec2(17.3, 9.2);
        a *= 0.5;
    }
    return v;
}

// Multi-octave animated capillary ripple normal in world space
vec3 evalCapillaryNormal(vec2 xz, float time, float distFade) {
    float e = 0.14;
    vec2 p1 = xz * 0.42 + vec2(time * 0.55,  time * 0.31);
    vec2 p2 = xz * 1.15 + vec2(-time * 0.72, time * 0.48);
    vec2 p3 = xz * 2.85 + vec2(time * 0.95, -time * 0.85);

    float h0 = noise2D(p1) * 0.55 + noise2D(p2) * 0.30 + noise2D(p3) * 0.15;
    float hx = noise2D(p1 + vec2(e, 0.0)) * 0.55 + noise2D(p2 + vec2(e * 2.5, 0.0)) * 0.30 + noise2D(p3 + vec2(e * 5.0, 0.0)) * 0.15;
    float hz = noise2D(p1 + vec2(0.0, e)) * 0.55 + noise2D(p2 + vec2(0.0, e * 2.5)) * 0.30 + noise2D(p3 + vec2(0.0, e * 5.0)) * 0.15;

    float strength = 0.28 * distFade;
    return normalize(vec3((h0 - hx) * strength / e, 1.0, (h0 - hz) * strength / e));
}

float D_GGX_Water(float NdotH, float rough) {
    float a = rough * rough;
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

void main() {
    vec2 res = max(scene.jitterResolution.zw, vec2(1.0));
    vec2 screenUV = clamp(gl_FragCoord.xy / res, vec2(0.001), vec2(0.999));

    vec3 camPos = scene.cameraPosTime.xyz;
    float time = scene.cameraPosTime.w;
    vec3 toCam = camPos - vWorldPos;
    float camDist = length(toCam);
    vec3 V = toCam / max(camDist, 1e-4);

    // Distance-attenuated capillary micro-waves blended with Gerstner macro normal
    float detailFade = 1.0 - smoothstep(35.0, 260.0, camDist);
    vec3 capN = evalCapillaryNormal(vWorldPos.xz, time, detailFade);
    vec3 N = normalize(vec3(
        vWaveNormal.x + capN.x * 0.72,
        vWaveNormal.y,
        vWaveNormal.z + capN.z * 0.72
    ));

    // Real scene depth behind water surface
    float sceneDepth = texture(uDepthTex, screenUV).r;
    float sceneLinZ = (sceneDepth < 0.9999) ? linearizeDepth(sceneDepth) : 120.0;
    float waterLinZ = linearizeDepth(gl_FragCoord.z);
    float viewWaterDepth = max(sceneLinZ - waterLinZ, 0.0);

    // Approximate vertical depth for Beer-Lambert absorption & shoreline contact foam
    float verticalDepth = (sceneDepth < 0.9999)
                        ? max(vWorldPos.y - reconstructWorldPos(screenUV, sceneDepth).y, 0.0)
                        : 18.0;
    float opticalDepth = mix(verticalDepth, viewWaterDepth, 0.35);

    // Refracted underwater HDR color (validated so above-water foreground objects don't leak)
    vec2 refrOffset = N.xz * (0.018 * clamp(opticalDepth * 0.35, 0.0, 1.0) * detailFade);
    vec2 refrUV = clamp(screenUV + refrOffset, vec2(0.002), vec2(0.998));
    float refrDepth = texture(uDepthTex, refrUV).r;
    if (refrDepth < gl_FragCoord.z) {
        refrUV = screenUV;
    }
    vec3 underwaterHDR = texture(uHdrSceneTex, refrUV).rgb;

    vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
    float sunInt = scene.sunDirIntensity.w;
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);

    // Beer-Lambert turquoise-to-deep-navy water absorption
    vec3 transmittance = exp(-opticalDepth * vec3(0.32, 0.105, 0.055));
    vec3 shallowColor = vec3(0.04, 0.26, 0.30);
    vec3 deepColor    = vec3(0.008, 0.042, 0.085);
    vec3 waterScatter = mix(deepColor, shallowColor, exp(-opticalDepth * 0.22));
    waterScatter *= (scene.skyZenithColor.rgb * 0.55 + sunCol * (sunInt * 0.38 * sunUp) + vec3(0.03, 0.05, 0.08));

    // Subsurface wave-crest scattering when sun backlights translucent crests
    float sssBack = pow(clamp(dot(V, -sunDir + N * 0.45), 0.0, 1.0), 3.2);
    float sssCrest = smoothstep(-0.12, 0.62, vWaveHeight) * (0.35 + 0.65 * sssBack);
    vec3 sssCol = vec3(0.05, 0.42, 0.38) * sunCol * (sunInt * sunUp * 0.55 * sssCrest);

    vec3 refractedBody = mix(waterScatter, underwaterHDR, transmittance) + sssCol;

    // Schlick Fresnel reflections (F0 = 0.02 for water)
    float NdotV = max(dot(N, V), 0.001);
    float fresnel = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);

    // Dynamic Reflection Probe cubemap + dedicated Water Screen-Space Reflections for harbor skyline/boats/piers
    vec3 R = reflect(-V, N);
    R.y = max(R.y, 0.012);
    vec3 probeRefl = textureLod(uEnvProbeCube, R, 0.0).rgb;

    vec3 reflectionCol = probeRefl;
    if (scene.featureFlags1.x > 0.5 && camDist < 320.0) {
        vec2 bnUV = (gl_FragCoord.xy + vec2(float(scene.frameIndex % 64u) * 17.0, float(scene.frameIndex % 64u) * 29.0)) / vec2(textureSize(uBlueNoise, 0));
        float jitter = texture(uBlueNoise, bnUV).r;
        float maxReflDist = mix(40.0, 120.0, clamp(camDist / 120.0, 0.0, 1.0));
        vec3 reflOrigin = vWorldPos + vec3(0.0, 0.08, 0.0);

        const int WATER_SSR_STEPS = 14;
        for (int s = 1; s <= WATER_SSR_STEPS; ++s) {
            float frac = (float(s) - 0.5 + jitter * 0.8) / float(WATER_SSR_STEPS);
            float t = maxReflDist * (0.15 * frac + 0.85 * frac * frac);
            vec4 clipP = scene.viewProj * vec4(reflOrigin + R * t, 1.0);
            if (clipP.w <= 0.05) break;
            vec3 ndcP = clipP.xyz / clipP.w;
            vec2 sUV = ndcP.xy * 0.5 + 0.5;
            if (any(lessThan(sUV, vec2(0.004))) || any(greaterThan(sUV, vec2(0.996))) || ndcP.z <= 0.0 || ndcP.z >= 1.0) break;

            float sDepth = texture(uDepthTex, sUV).r;
            if (sDepth >= 0.9999) continue;

            float rayZ = linearizeDepth(ndcP.z);
            float hitZ = linearizeDepth(sDepth);
            float dz = rayZ - hitZ;
            float thick = mix(0.6, 5.5, frac) + hitZ * 0.02;
            if (dz > 0.05 && dz < thick) {
                vec2 edge = smoothstep(vec2(0.0), vec2(0.10), sUV) * smoothstep(vec2(0.0), vec2(0.10), 1.0 - sUV);
                float conf = edge.x * edge.y * (1.0 - smoothstep(0.65, 1.0, frac));
                vec3 ssrCol = min(texture(uHdrSceneTex, sUV).rgb, vec3(14.0));
                reflectionCol = mix(probeRefl, ssrCol, conf * 0.88);
                break;
            }
        }
    }

    // Crisp GGX sun glitter sparkle across ripples
    vec3 H = normalize(V + sunDir);
    float NdotH = max(dot(N, H), 0.0);
    float NdotL = max(dot(N, sunDir), 0.0);
    float glitterSharp = D_GGX_Water(NdotH, 0.032) * 0.14;
    float glitterBroad = D_GGX_Water(NdotH, 0.140) * 0.05;
    vec3 sunGlitter = sunCol * (sunInt * sunUp * (glitterSharp + glitterBroad) * NdotL);

    // Dynamic light reflections on harbor water (police sirens, boat spotlights, pier lamps)
    vec3 dynWaterSpec = vec3(0.0);
    uint count = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
    for (uint i = 0u; i < count; ++i) {
        GpuDynamicLight L = lights[i];
        vec3 toL = L.posRadius.xyz - vWorldPos;
        float dSq = dot(toL, toL);
        float maxR = max(L.posRadius.w * 2.2, 24.0);
        if (dSq < maxR * maxR) {
            float d = sqrt(max(dSq, 0.25));
            vec3 lDir = toL / d;
            vec3 hL = normalize(V + lDir);
            float specL = D_GGX_Water(max(dot(N, hL), 0.0), 0.11) * 0.06;
            float att = clamp(1.0 - d / maxR, 0.0, 1.0);
            att *= att;
            dynWaterSpec += L.colorIntensity.rgb * (L.colorIntensity.w * att * specL * max(dot(N, lDir), 0.0));
        }
    }

    vec3 waterRGB = mix(refractedBody, reflectionCol, clamp(fresnel * 0.92 + 0.04, 0.0, 0.96)) + sunGlitter + dynWaterSpec;

    // 1. Shoreline & pier contact foam
    float foamNoise = fbm2(vWorldPos.xz * 0.85 + vec2(time * 0.25, -time * 0.18));
    float shoreMask = (1.0 - smoothstep(0.05, 1.45, opticalDepth)) * step(0.001, opticalDepth);
    float shoreWave = sin(opticalDepth * 7.0 - time * 3.2) * 0.5 + 0.5;
    float shoreFoam = shoreMask * smoothstep(0.32, 0.72, foamNoise + shoreWave * 0.32);

    // 2. Ocean wave-crest whitecaps
    float crestFoam = vCrestFactor * smoothstep(0.46, 0.78, foamNoise);

    // 3. Dynamic Boat Wake Foam V-Trail driven by scene.boatWakePosDir (xy=boat XZ, zw=vel XZ)
    float wakeFoam = 0.0;
    vec2 boatVel = scene.boatWakePosDir.zw;
    float boatSpeed = length(boatVel);
    if (boatSpeed > 0.6) {
        vec2 fwd = boatVel / boatSpeed;
        vec2 right = vec2(-fwd.y, fwd.x);
        vec2 rel = vWorldPos.xz - scene.boatWakePosDir.xy;
        float behind = -dot(rel, fwd); // >0 behind the boat stern
        float lateral = abs(dot(rel, right));

        float wakeLen = clamp(boatSpeed * 2.4, 8.0, 38.0);
        if (behind > -1.5 && behind < wakeLen) {
            float alongT = clamp(behind / wakeLen, 0.0, 1.0);
            // Kelvin V-wake half-angle (~19.5 deg -> tan ~ 0.354)
            float armCenter = 1.15 + max(behind, 0.0) * 0.36;
            float armWidth = mix(0.65, 2.8, alongT);
            float vArm = exp(-pow((lateral - armCenter) / armWidth, 2.0));
            // Turbulent center propeller wash
            float propWidth = mix(0.85, 2.1, alongT);
            float propWash = exp(-pow(lateral / propWidth, 2.0)) * (1.0 - alongT * 0.75);

            float wakeTex = fbm2(vec2(lateral * 1.1, behind * 0.55 - time * 2.6));
            float speedScale = smoothstep(0.6, 5.5, boatSpeed);
            float bowMask = smoothstep(-1.5, 0.6, behind);
            float tailFade = (1.0 - alongT) * (1.0 - alongT);
            wakeFoam = (vArm * 0.95 + propWash * 0.75) * smoothstep(0.24, 0.68, wakeTex) * bowMask * tailFade * speedScale;
        }
    }

    float totalFoam = clamp(shoreFoam * 0.95 + crestFoam * 0.65 + wakeFoam * 1.15, 0.0, 1.0);
    vec3 foamLit = vec3(0.92, 0.96, 0.98) * (scene.skyZenithColor.rgb * 0.45 + scene.skyHorizonColor.rgb * 0.35 + sunCol * (sunInt * sunUp * 0.55) + vec3(0.08));
    waterRGB = mix(waterRGB, foamLit, totalFoam);

    // Smooth shoreline alpha feathering for crisp water-to-beach contact
    float edgeAlpha = clamp(smoothstep(0.0, 0.16, viewWaterDepth) + totalFoam * 0.6, 0.0, 1.0);
    outColor = vec4(max(waterRGB, vec3(0.0)), edgeAlpha);
}
