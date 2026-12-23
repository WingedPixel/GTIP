#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWaveNormal;
layout(location = 2) in vec2 vBaseXZ;
layout(location = 3) in vec4 vWaveFoam; // x=waveHeight, y=crestFoam, z=dynWakeFoam, w=camDist

layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 4) uniform sampler2D uDepthTex;
layout(set = 1, binding = 8) uniform sampler2D uHdrSceneTex;
layout(set = 1, binding = 9) uniform sampler2D uSsrTex;
layout(set = 1, binding = 12) uniform samplerCube uEnvProbeCube;

float hash21(vec2 p) {
    p = fract(p * vec2(234.347, 435.345));
    p += dot(p, p + 34.231);
    return fract(p.x * p.y);
}

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

// Quintic value noise with analytical gradient (zero grid-axis artifacts when rotated!)
vec3 noise2DGrad(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u  = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);

    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));

    float k0 = a;
    float k1 = b - a;
    float k2 = c - a;
    float k3 = a - b - c + d;

    float val = k0 + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    vec2 grad = du * vec2(k1 + k3 * u.y, k2 + k3 * u.x);
    return vec3(val, grad);
}

float noise2D(vec2 p) {
    return noise2DGrad(p).x;
}

// Irrationally rotated multi-octave domain-warped FBM for tile-free ocean foam
float fbmFoam(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    // Irrational rotation (~37.3 deg) + non-integer lacunarity breaks all repetition
    const mat2 rot = mat2(0.7955, 0.6060, -0.6060, 0.7955);
    for (int i = 0; i < 4; ++i) {
        v += a * noise2D(p);
        p = rot * p * 2.073 + vec2(17.31, 9.17);
        a *= 0.49;
    }
    return v;
}

// 6-Octave Irrational-Angle Domain-Warped Multi-Scale Ocean Wave Normal Field
// Wavelengths: 0.85m, 1.93m, 4.37m, 9.71m, 21.3m, 47.9m (ZERO tiling at any altitude!)
// Returns world-space wave normal and accumulates sub-pixel normal variance for specular AA!
vec3 evalAperiodicOceanNormal(vec2 xz, float time, float camDist, float footprint, out float outSpecVar) {
    const float GOLDEN_ANGLE = 2.39996323; // ~137.50776 deg non-repeating irrational angle step
    const float WAVELENGTHS[6] = float[6](0.85, 1.93, 4.37, 9.71, 21.3, 47.9);
    const float STEEPNESS[6]   = float[6](0.042, 0.056, 0.068, 0.074, 0.062, 0.044);
    const float SPEEDS[6]      = float[6](2.65, 2.15, 1.72, 1.38, 1.08, 0.82);

    // Two irrationally rotated slow domain-warp fields prevent any straight repeating wave bands
    const mat2 warpRotA = mat2( 0.8480,  0.5299, -0.5299,  0.8480); // 32 deg
    const mat2 warpRotB = mat2(-0.3746,  0.9272, -0.9272, -0.3746); // 112 deg
    vec2 wA = vec2(
        noise2D(warpRotA * xz * 0.023 + vec2(time * 0.07, -time * 0.05)),
        noise2D(warpRotA * xz * 0.023 + vec2(31.7 - time * 0.04, 14.3 + time * 0.06))
    ) - 0.5;
    vec2 wB = vec2(
        noise2D(warpRotB * xz * 0.087 + vec2(-time * 0.14, time * 0.11)),
        noise2D(warpRotB * xz * 0.087 + vec2(53.1 + time * 0.12, 27.9 - time * 0.09))
    ) - 0.5;

    vec2 totalSlope = vec2(0.0);
    float filteredVar = 0.0;
    float filterScale = max(footprint, camDist * 0.0020);

    for (int i = 0; i < 6; ++i) {
        float L = WAVELENGTHS[i];
        float k = (2.0 * PI) / L;
        float ang = 0.41 + float(i) * GOLDEN_ANGLE;
        vec2 dir = vec2(cos(ang), sin(ang));
        vec2 perp = vec2(-dir.y, dir.x);

        // Nyquist-aware per-octave AA attenuation + variance conservation
        float aaKeep = 1.0 - smoothstep(L * 0.14, L * 0.72, filterScale);
        float baseSlopeAmp = STEEPNESS[i];
        filteredVar += (1.0 - aaKeep) * (baseSlopeAmp * baseSlopeAmp * 1.45);

        if (aaKeep > 0.002) {
            // Domain-warped wave coordinates (curved, organic wave fronts!)
            vec2 warpOffset = wA * (L * 0.42) + wB * (L * 0.16);
            vec2 wp = xz + warpOffset;

            // Slow stochastic swell-packet envelope breaks infinite wave trains into natural groups
            vec2 envCoord = vec2(dot(wp, dir), dot(wp, perp) * 1.37) * (k * 0.14) + vec2(time * 0.09, float(i) * 19.7);
            float packetEnv = 0.52 + 0.96 * noise2D(envCoord);

            // Asymmetric trochoidal wave profile (sharper crests, broader troughs)
            float phase = dot(wp, dir) * k + time * SPEEDS[i] + float(i) * 1.618034;
            float dPhase = cos(phase) + 0.32 * cos(2.0 * phase + 0.4);
            // Cross-wave modulation adds authentic 3D choppiness
            float crossMod = 0.85 + 0.30 * sin(dot(wp, perp) * (k * 0.618) - time * SPEEDS[i] * 0.53);

            totalSlope += dir * (dPhase * baseSlopeAmp * packetEnv * crossMod * aaKeep);
        }
    }

    // Dual-layer stochastic hash-noise perturbation in irrationally rotated frames (eliminates any micro-regularity)
    float microKeepA = 1.0 - smoothstep(0.08, 0.55, filterScale);
    float microKeepB = 1.0 - smoothstep(0.03, 0.25, filterScale);
    filteredVar += (1.0 - microKeepA) * 0.0045 + (1.0 - microKeepB) * 0.0025;

    if (microKeepA > 0.002) {
        const mat2 mRot1 = mat2( 0.8746,  0.4848, -0.4848,  0.8746); // 29 deg
        vec2 mp1 = mRot1 * (xz + wB * 0.65) * 0.73 + vec2(time * 0.48, -time * 0.31);
        vec3 n1 = noise2DGrad(mp1);
        vec2 g1 = transpose(mRot1) * n1.yz;
        totalSlope += g1 * (0.048 * microKeepA);
    }
    if (microKeepB > 0.002) {
        const mat2 mRot2 = mat2(-0.3907,  0.9205, -0.9205, -0.3907); // 113 deg
        vec2 mp2 = mRot2 * (xz - wB * 0.35) * 1.97 + vec2(-time * 0.79, time * 0.61);
        vec3 n2 = noise2DGrad(mp2);
        vec2 g2 = transpose(mRot2) * n2.yz;
        totalSlope += g2 * (0.032 * microKeepB);
    }

    outSpecVar = filteredVar;
    return normalize(vec3(-totalSlope.x, 1.0, -totalSlope.y));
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

    // Pixel footprint on water plane for exact Toksvig specular anti-aliasing to the horizon
    float footprint = max(length(dFdx(vBaseXZ)), length(dFdy(vBaseXZ)));

    // 1. Per-pixel 3-Cascade GPU FFT analytical wave slopes + Folding Jacobian whitecaps (zero tiling!)
    float L0 = max(scene.oceanCascadeParams.x, 10.0);
    float L1 = max(scene.oceanCascadeParams.y, 4.0);
    float L2 = max(scene.oceanCascadeParams.z, 2.0);
    vec4 nf0 = texture(uOceanNormFoamArray, vec3(vBaseXZ / L0, 0.0));
    vec4 nf1 = texture(uOceanNormFoamArray, vec3(vBaseXZ / L1, 1.0));
    vec4 nf2 = texture(uOceanNormFoamArray, vec3(vBaseXZ / L2, 2.0));
    // Extra fine sub-meter capillary octave sampled from Cascade 2 at irrationally rotated scale!
    const mat2 capRot = mat2(0.7955, 0.6060, -0.6060, 0.7955);
    vec2 capUV = (capRot * vBaseXZ) / (L2 * 0.27) + vec2(time * 0.035, -time * 0.028);
    float capFade = 1.0 - smoothstep(12.0, 95.0, camDist);
    vec2 capSlope = texture(uOceanNormFoamArray, vec3(capUV, 2.0)).xy * (0.28 * capFade);

    // 2. Live 256^2 Interactive Dynamic Height-Field Ripples & Boat/Object Wakes (per-pixel sharp!)
    vec2 ripUV = (vBaseXZ - scene.oceanRippleParams.xy) * scene.oceanRippleParams.w;
    vec2 dynSlope = vec2(0.0);
    float dynWakeFoam = vWaveFoam.z;
    if (all(greaterThan(ripUV, vec2(0.01))) && all(lessThan(ripUV, vec2(0.99)))) {
        float edge = min(min(ripUV.x, 1.0 - ripUV.x), min(ripUV.y, 1.0 - ripUV.y));
        float mask = smoothstep(0.01, 0.09, edge);
        float tex = 1.0 / 256.0;
        vec4 rC = texture(uOceanRippleTex, ripUV);
        float hL = texture(uOceanRippleTex, ripUV + vec2(-tex, 0.0)).r;
        float hR = texture(uOceanRippleTex, ripUV + vec2( tex, 0.0)).r;
        float hD = texture(uOceanRippleTex, ripUV + vec2(0.0, -tex)).r;
        float hU = texture(uOceanRippleTex, ripUV + vec2(0.0,  tex)).r;
        float twoStep = 2.0 * (scene.oceanRippleParams.z / 256.0);
        dynSlope = vec2((hR - hL) / twoStep, (hU - hD) / twoStep) * (1.65 * mask);
        dynWakeFoam = max(dynWakeFoam, rC.b * mask);
    }

    // Distance-attenuated FFT slopes + micro capillary variance for Toksvig specular AA
    float w1 = 1.0 - smoothstep(140.0, 620.0, camDist);
    float w2 = 1.0 - smoothstep(35.0,  220.0, camDist);
    float macroCalm = 1.0 - smoothstep(260.0, 950.0, camDist);
    vec2 rainRipple = evalRainRippleNormal(vWorldPos.xz, time, scene.weatherParams.x * (1.0 - smoothstep(20.0, 75.0, camDist)));

    vec2 totalSlope = nf0.xy * macroCalm + nf1.xy * w1 + nf2.xy * w2 + capSlope + dynSlope + rainRipple * 1.15;
    vec3 N = normalize(vec3(-totalSlope.x, 1.0, -totalSlope.y));

    float specVar = (1.0 - w2) * 0.025 + (1.0 - w1) * 0.032 + clamp(footprint * 0.015, 0.0, 0.14);
    float distRoughGrow = smoothstep(35.0, 520.0, camDist);
    float specAA = sqrt(clamp(specVar * 1.6, 0.0, 0.25));
    float rainChop = scene.weatherParams.x * 0.065;
    float roughSharp = clamp(0.024 + specAA * 0.36 + distRoughGrow * 0.14 + rainChop, 0.024, 0.36);
    float roughBroad = clamp(0.125 + specAA * 0.44 + distRoughGrow * 0.20 + rainChop, 0.125, 0.48);
    float detailFade = 1.0 - smoothstep(40.0, 280.0, camDist);

    float waveHeight = vWaveFoam.x;
    float crestFactor = clamp(max(vWaveFoam.y, nf0.b * 0.50 + nf1.b * 0.72 + nf2.b * 0.48), 0.0, 1.0);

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
    float sunInt = scene.sunDirIntensity.w * sampleCloudShadow(vWorldPos, sunDir);
    vec3 sunCol = scene.sunColorTimeOfDay.rgb;
    float sunUp = smoothstep(-0.08, 0.14, sunDir.y);

    // Beer-Lambert turquoise-to-deep-navy water absorption
    vec3 transmittance = exp(-opticalDepth * vec3(0.32, 0.105, 0.055));
    vec3 shallowColor = vec3(0.04, 0.27, 0.31);
    vec3 deepColor    = vec3(0.008, 0.042, 0.088);
    vec3 waterScatter = mix(deepColor, shallowColor, exp(-opticalDepth * 0.22));
    waterScatter *= (scene.skyZenithColor.rgb * 0.55 + sunCol * (sunInt * 0.38 * sunUp) + vec3(0.03, 0.05, 0.08));

    // Subsurface backlit wave crest glow
    float sssBack = pow(clamp(dot(V, -sunDir + N * 0.45), 0.0, 1.0), 3.2);
    float sssCrest = smoothstep(-0.10, 0.72, waveHeight) * (0.35 + 0.65 * sssBack);
    vec3 sssCol = vec3(0.05, 0.44, 0.39) * sunCol * (sunInt * sunUp * 0.58 * sssCrest);

    vec3 refractedBody = mix(waterScatter, underwaterHDR, transmittance) + sssCol;

    // Schlick Fresnel reflections (F0 = 0.02 for water)
    float NdotV = max(dot(N, V), 0.001);
    float fresnel = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);

    // Dynamic Reflection Probe cubemap (with distance-filtered mip LOD) + dedicated Water SSR
    vec3 R = reflect(-V, N);
    R.y = max(R.y, 0.012);
    vec3 R_parallax = parallaxCorrectCubeDir(vWorldPos, R);
    float envLod = clamp(distRoughGrow * 2.2 + specAA * 2.5, 0.0, max(scene.probeBoxMin.w, 5.0));
    vec3 probeRefl = textureLod(uEnvProbeCube, R_parallax, envLod).rgb;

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

    // Distance-antialiased GGX sun glitter sparkle across waves
    vec3 H = normalize(V + sunDir);
    float NdotH = max(dot(N, H), 0.0);
    float NdotL = max(dot(N, sunDir), 0.0);
    float glitterSharp = D_GGX_Water(NdotH, roughSharp) * 0.14;
    float glitterBroad = D_GGX_Water(NdotH, roughBroad) * 0.055;
    vec3 sunGlitter = sunCol * (sunInt * sunUp * (glitterSharp + glitterBroad) * NdotL);

    // Dynamic light reflections on harbor water (police sirens, boat spotlights, pier lamps)
    vec3 dynWaterSpec = vec3(0.0);
    uint count = min(scene.lightCount, uint(MAX_DYNAMIC_LIGHTS));
    float dynRough = clamp(0.10 + distRoughGrow * 0.14, 0.10, 0.28);
    for (uint i = 0u; i < count; ++i) {
        GpuDynamicLight L = lights[i];
        vec3 toL = L.posRadius.xyz - vWorldPos;
        float dSq = dot(toL, toL);
        float maxR = max(L.posRadius.w * 2.2, 24.0);
        if (dSq < maxR * maxR) {
            float d = sqrt(max(dSq, 0.25));
            vec3 lDir = toL / d;
            vec3 hL = normalize(V + lDir);
            float specL = D_GGX_Water(max(dot(N, hL), 0.0), dynRough) * 0.065;
            float att = clamp(1.0 - d / maxR, 0.0, 1.0);
            att *= att;
            dynWaterSpec += L.colorIntensity.rgb * (L.colorIntensity.w * att * specL * max(dot(N, lDir), 0.0));
        }
    }

    vec3 waterRGB = mix(refractedBody, reflectionCol, clamp(fresnel * 0.92 + 0.04, 0.0, 0.96)) + sunGlitter + dynWaterSpec;

    // 1. Shoreline & pier contact foam (domain-warped, zero repetition)
    vec2 foamWarp = vec2(noise2D(vWorldPos.xz * 0.17 + time * 0.08), noise2D(vWorldPos.xz * 0.17 - time * 0.06 + 19.3));
    float foamNoise = fbmFoam((vWorldPos.xz + foamWarp * 1.4) * 0.68 + vec2(time * 0.22, -time * 0.17));
    float shoreMask = (1.0 - smoothstep(0.05, 1.45, opticalDepth)) * step(0.001, opticalDepth);
    float shoreWave = sin(opticalDepth * 7.0 - time * 3.2 + foamWarp.x * 2.4) * 0.5 + 0.5;
    float shoreFoam = shoreMask * smoothstep(0.32, 0.72, foamNoise + shoreWave * 0.32);

    // 2. FFT Jacobian wave-crest whitecaps (smoothly attenuated toward horizon)
    float crestFoam = crestFactor * macroCalm * smoothstep(0.36, 0.76, foamNoise + crestFactor * 0.28);

    // 3. Dynamic Height-Field Object Wake Foam (from ALL boats, swimmers, splashes & blasts!) + Hero Kelvin V-Trail
    float wakeFoam = clamp(dynWakeFoam * smoothstep(0.20, 0.72, foamNoise + dynWakeFoam * 0.35) * 1.25, 0.0, 1.0);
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

            float wakeTex = fbmFoam(vec2(lateral * 1.1, behind * 0.55 - time * 2.6));
            float speedScale = smoothstep(0.6, 5.5, boatSpeed);
            float bowMask = smoothstep(-1.5, 0.6, behind);
            float tailFade = (1.0 - alongT) * (1.0 - alongT);
            wakeFoam = max(wakeFoam, (vArm * 0.95 + propWash * 0.75) * smoothstep(0.24, 0.68, wakeTex) * bowMask * tailFade * speedScale);
        }
    }

    float totalFoam = clamp(shoreFoam * 0.95 + crestFoam * 0.65 + wakeFoam * 1.15, 0.0, 1.0);
    vec3 foamLit = vec3(0.92, 0.96, 0.98) * (scene.skyZenithColor.rgb * 0.45 + scene.skyHorizonColor.rgb * 0.35 + sunCol * (sunInt * sunUp * 0.55) + vec3(0.08));
    waterRGB = mix(waterRGB, foamLit, totalFoam);

    // Smooth shoreline alpha feathering for crisp water-to-beach contact
    float edgeAlpha = clamp(smoothstep(0.0, 0.16, viewWaterDepth) + totalFoam * 0.6, 0.0, 1.0);
    outColor = vec4(max(waterRGB, vec3(0.0)), edgeAlpha);
}
