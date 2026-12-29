#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec2 vHeightUV;
layout(location = 2) in vec4 vCurrClipUnjittered;
layout(location = 3) in vec4 vPrevClipUnjittered;
layout(location = 4) in float vLodLevel;
layout(location = 5) in float vIsSkirt;

layout(location = 0) out vec4 outAlbedo;      // RGBA8: RGB=albedo, A=AO
layout(location = 1) out vec4 outNormalRough; // RGBA16F: RGB=worldNormal, A=roughness
layout(location = 2) out vec4 outMaterial;    // RGBA8: R=metallic, G=emissive/12.0, B=materialType/16.0, A=coat
layout(location = 3) out vec2 outVelocity;    // RG16F: unjittered screen UV motion vector

const float RVT_ROOT_PAGES  = 256.0;
const float RVT_TILE_INNER  = 248.0;
const float RVT_TILE_SIZE   = 256.0;
const float RVT_TILE_BORDER = 4.0;
const float RVT_CACHE_SLOTS = 16.0;  // 16x16 tiles = 4096x4096 physical cache!
const float RVT_VIRT_TEXELS = RVT_ROOT_PAGES * RVT_TILE_INNER; // 63,488 virtual texels

void main() {
    if (isInsideCaveTerrainCutout(vWorldPos)) discard;

    vec2 vUV = clamp(vHeightUV, vec2(0.0), vec2(0.99998));

    // 1. Compute exact desired virtual mip from screen-space virtual-texel footprint
    vec2 dvUVdx = dFdx(vUV);
    vec2 dvUVdy = dFdy(vUV);
    vec2 dxVT = dvUVdx * RVT_VIRT_TEXELS;
    vec2 dyVT = dvUVdy * RVT_VIRT_TEXELS;
    // Anisotropic-aware mip selection (+0.45 bias prevents M0 cache thrashing while keeping ground razor sharp!)
    float lenX = length(dxVT);
    float lenY = length(dyVT);
    float minorRho = min(lenX, lenY);
    float majorRho = max(lenX, lenY);
    float anisoRho = max(minorRho, majorRho / 8.0);
    uint desiredMip = uint(clamp(floor(log2(max(anisoRho, 1.0)) + 0.45), 0.0, 8.0));

    // 2. Zero-overhead 1/32-grid GPU Feedback write (1 pixel per 32x32 screen tile, zero atomics!)
    ivec2 px = ivec2(gl_FragCoord.xy);
    if (((px.x & 31) == 15) && ((px.y & 31) == 15)) {
        uint gx = uint(px.x >> 5);
        uint gy = uint(px.y >> 5);
        uint fbSlot = (gy * 64u + gx) & 2047u;
        float reqPages = RVT_ROOT_PAGES / exp2(float(desiredMip));
        uint rvx = min(uint(vUV.x * reqPages), uint(reqPages) - 1u);
        uint rvz = min(uint(vUV.y * reqPages), uint(reqPages) - 1u);
        rvtFeedback[fbSlot] = 0x80000000u | (desiredMip << 16u) | (rvz << 8u) | rvx;
    }

    // 3. O(1) Indirection Page Table lookup -> highest-res resident tile covering this pixel!
    ivec2 ptCoord = clamp(ivec2(vUV * RVT_ROOT_PAGES), ivec2(0), ivec2(255));
    uvec4 ptEntry = texelFetch(uRvtPageTable, ptCoord, 0);
    float physSlotX   = float(ptEntry.r);
    float physSlotY   = float(ptEntry.g);
    float residentMip = float(ptEntry.b);

    float resPages = RVT_ROOT_PAGES / exp2(residentMip);
    vec2 continuousTile = vUV * resPages;
    vec2 inTileUV = fract(continuousTile);

    const float innerRatio = RVT_TILE_INNER / RVT_TILE_SIZE;   // 248/256
    const float borderFrac = RVT_TILE_BORDER / RVT_TILE_SIZE;  // 4/256
    vec2 cacheUV = (vec2(physSlotX, physSlotY) + borderFrac + inTileUV * innerRatio) / RVT_CACHE_SLOTS;

    // 4. Continuous derivatives from vUV (NEVER dFdx(continuousTile) which spikes when resPages jumps across a 2x2 quad!)
    float gradScale = (resPages * innerRatio) / RVT_CACHE_SLOTS;
    vec2 dUVdx = dvUVdx * gradScale;
    vec2 dUVdy = dvUVdy * gradScale;
    const float maxGutterGrad = 3.2 / (RVT_CACHE_SLOTS * RVT_TILE_SIZE); // Safely inside 4px gutter!
    float gxLen = length(dUVdx);
    if (gxLen > maxGutterGrad) dUVdx *= (maxGutterGrad / gxLen);
    float gyLen = length(dUVdy);
    if (gyLen > maxGutterGrad) dUVdy *= (maxGutterGrad / gyLen);

    // 5. O(1) Two Physical Cache Fetches replace ~15 texture fetches + triplanar + 4-octave FBM!
    vec4 rvtAlbAO    = textureGrad(uRvtPhysAlbedo,      cacheUV, dUVdx, dUVdy);
    vec4 rvtNrmRough = textureGrad(uRvtPhysNormalRough, cacheUV, dUVdx, dUVdy);

    float nx = rvtNrmRough.r * 2.0 - 1.0;
    float nz = rvtNrmRough.g * 2.0 - 1.0;
    float ny = sqrt(max(1.0 - nx * nx - nz * nz, 0.04));
    vec3 finalN = normalize(vec3(nx, ny, nz));

    // Unjittered TAA screen-space motion vectors
    vec2 currNDC = vCurrClipUnjittered.xy / max(vCurrClipUnjittered.w, 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / max(vPrevClipUnjittered.w, 1e-5);
    vec2 velocity = (currNDC - prevNDC) * 0.5;

    float matTypeCode = (rvtNrmRough.a > 0.5) ? 11.0 : 1.0;
    vec3 finalAlb = rvtAlbAO.rgb;
    float finalRough = clamp(rvtNrmRough.b, 0.14, 0.98);
    float finalCoat = 0.0;

    // Dynamic coastal wet-sand wave-swash sheen near shoreline y in [0.0, 1.4] (Graphics #21)
    if (vWorldPos.y >= -0.25 && vWorldPos.y <= 1.45 && finalN.y > 0.72) {
        float time = scene.cameraPosTime.w;
        float swashWave = 0.5 + 0.5 * sin(time * 0.85 + vWorldPos.x * 0.045 + vWorldPos.z * 0.035);
        float swashReach = mix(0.45, 1.28, swashWave);
        float swashMask = (1.0 - smoothstep(swashReach - 0.35, swashReach + 0.18, vWorldPos.y))
                        * smoothstep(-0.25, 0.04, vWorldPos.y)
                        * smoothstep(0.72, 0.92, finalN.y);
        if (swashMask > 0.005) {
            finalAlb *= mix(1.0, 0.72, swashMask * 0.65);
            finalRough = mix(finalRough, mix(0.055, 0.15, 1.0 - swashWave), swashMask * 0.88);
            finalCoat = max(finalCoat, swashMask * 0.82);
        }
    }

    // Apply World-Space Rain Wetness Map, standing puddles & animated raindrop ripples on CDLOD RVT terrain!
    applyRainWetnessPBR(vWorldPos, finalN, finalAlb, finalRough, finalCoat, 0.0, int(matTypeCode + 0.5));

    // Animated Glowing Molten Lava Caldera & Flank Lava Fissures on the Northern Volcanic Island (45, -892)!
    float volcEmissive = 0.0;
    vec2 vRel = vWorldPos.xz - vec2(45.0, -892.0);
    float vDist = length(vRel);
    if (vDist < 84.0 && vWorldPos.y > 14.0) {
        float tLava = scene.cameraPosTime.w;
        // 1. Bubbling molten magma lake inside the summit caldera (r < 21.5m)
        float craterMask = (1.0 - smoothstep(13.5, 22.5, vDist)) * smoothstep(78.0, 86.0, vWorldPos.y);
        // 2. Three glowing molten lava rivers snaking down the South/SE/SW gullies facing the forest & city!
        float vAng = atan(vRel.y, vRel.x);
        float wiggle = sin(vDist * 0.16 - tLava * 0.85) * 0.055;
        float g1 = exp(-pow(atan(sin(vAng - (1.10 + wiggle)), cos(vAng - (1.10 + wiggle))), 2.0) / 0.0022);
        float g2 = exp(-pow(atan(sin(vAng - (1.58 - wiggle)), cos(vAng - (1.58 - wiggle))), 2.0) / 0.0026);
        float g3 = exp(-pow(atan(sin(vAng - (2.08 + wiggle)), cos(vAng - (2.08 + wiggle))), 2.0) / 0.0022);
        float riverMask = clamp(g1 + g2 + g3, 0.0, 1.0)
                        * smoothstep(16.0, 32.0, vWorldPos.y)
                        * (1.0 - smoothstep(66.0, 82.0, vDist));
        float lavaMask = clamp(max(craterMask, riverMask * 0.92), 0.0, 1.0);
        if (lavaMask > 0.02) {
            float crust = 0.5 + 0.5 * sin(vWorldPos.x * 0.42 + tLava * 1.1) * cos(vWorldPos.z * 0.39 - tLava * 0.9);
            float pulse = 0.72 + 0.28 * sin(tLava * 2.4 + vDist * 0.22);
            vec3 magmaCol = mix(vec3(1.00, 0.18, 0.02), vec3(1.00, 0.72, 0.16), smoothstep(0.25, 0.85, crust));
            finalAlb = mix(finalAlb, magmaCol, lavaMask);
            finalRough = mix(finalRough, 0.28, lavaMask);
            volcEmissive = lavaMask * (5.2 + 4.8 * crust) * pulse;
        }
    }

    // Geometric Specular AA on hillside normals
    vec3 dNdx = dFdx(finalN);
    vec3 dNdy = dFdy(finalN);
    float specAaVar = min((dot(dNdx, dNdx) + dot(dNdy, dNdy)) * 0.20, 0.14);
    finalRough = sqrt(clamp(finalRough * finalRough + specAaVar, 0.0009, 0.9604));

    outAlbedo      = vec4(clamp(finalAlb, 0.0, 1.0), rvtAlbAO.a);
    outNormalRough = vec4(finalN, clamp(finalRough, 0.025, 0.98));
    outMaterial    = vec4(0.0, clamp(volcEmissive / 12.0, 0.0, 1.0), matTypeCode / 16.0, finalCoat);
    outVelocity    = velocity;
}
