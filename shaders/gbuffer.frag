#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec4 vWorldTangent;
layout(location = 3) in vec2 vUV;
layout(location = 4) in vec4 vVertColor;
layout(location = 5) in vec4 vCurrClipUnjittered;
layout(location = 6) in vec4 vPrevClipUnjittered;
layout(location = 7) in vec4 vAlbedoTint;
layout(location = 8) in vec4 vPbrParams;

layout(location = 0) out vec4 outAlbedo;      // RGBA8: RGB=albedo, A=AO
layout(location = 1) out vec4 outNormalRough; // RGBA16F: RGB=worldNormal, A=roughness
layout(location = 2) out vec4 outMaterial;    // RGBA8: R=metallic, G=emissive/8.0, B=materialType/16.0, A=coat
layout(location = 3) out vec2 outVelocity;    // RG16F: unjittered screen UV motion vector

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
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

// Tile-safe 2x2 atlas sampling using explicit derivatives to avoid mip bleeding across quadrant seams
vec4 sampleAtlasTile(sampler2D atlas, vec2 uv, vec2 tileOrigin) {
    vec2 localUV = clamp(fract(uv), vec2(0.004), vec2(0.996));
    vec2 atlasUV = tileOrigin + localUV * 0.5;
    vec2 dx = clamp(dFdx(uv) * 0.5, vec2(-0.08), vec2(0.08));
    vec2 dy = clamp(dFdy(uv) * 0.5, vec2(-0.08), vec2(0.08));
    return textureGrad(atlas, atlasUV, dx, dy);
}

void main() {
    int matType = int(round(vPbrParams.w));

    // Select 2x2 atlas quadrant based on materialType
    vec2 tileOrigin = vec2(0.5, 0.5);
    if (matType == 0) {
        tileOrigin = vec2(0.0, 0.0); // Asphalt
    } else if (matType == 1 || matType == 11) {
        tileOrigin = vec2(0.5, 0.0); // Concrete / Sidewalk / TerrainGrass
    } else if (matType == 2 || matType == 3) {
        tileOrigin = vec2(0.0, 0.5); // GlassFacade / BrickFacade
    }

    vec4 texAlbedo = sampleAtlasTile(uAlbedoAtlas, vUV, tileOrigin);
    vec3 texNormal = sampleAtlasTile(uNormalAtlas, vUV, tileOrigin).xyz * 2.0 - 1.0;
    vec4 texOrm    = sampleAtlasTile(uOrmAtlas,    vUV, tileOrigin); // R=AO, G=Roughness, B=Metallic, A=WindowMask

    // Base surface properties combining procedural atlas, vertex color, and instance parameters
    vec3 albedo = texAlbedo.rgb * vVertColor.rgb * vAlbedoTint.rgb;
    float ao = clamp(texOrm.r * vVertColor.a, 0.15, 1.0);
    float baseRough = (vAlbedoTint.a >= 0.0 && vAlbedoTint.a <= 1.0 && matType != 0 && matType != 1)
                    ? mix(vPbrParams.x, texOrm.g, 0.35)
                    : mix(vPbrParams.x, texOrm.g, 0.55);
    float roughness = clamp(baseRough, 0.04, 0.98);
    float metallic  = clamp(max(vPbrParams.y, texOrm.b * 0.5), 0.0, 1.0);
    float emissive  = max(vPbrParams.z, 0.0);
    float coat      = 0.0;
    float normalStrength = 0.85;

    // Construct world-space TBN
    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    // Night/dusk factor from timeOfDay (0..24)
    float tod = scene.sunColorTimeOfDay.w;
    float eveningRamp = smoothstep(16.8, 19.6, tod);
    float morningRamp = 1.0 - smoothstep(4.8, 7.2, tod);
    float nightFactor = clamp(max(eveningRamp, morningRamp), 0.0, 1.0);

    // Material-specific AAA surface craft
    if (matType == 0) {
        // Asphalt: aggregate micro-detail + realistic tar & slight moisture variation
        float macroNoise = noise2D(vWorldPos.xz * 0.09);
        float microNoise = noise2D(vWorldPos.xz * 0.75);
        albedo *= mix(0.86, 1.08, macroNoise);
        roughness = clamp(mix(0.46, 0.82, macroNoise * 0.7 + microNoise * 0.3), 0.32, 0.92);
        coat = smoothstep(0.68, 0.92, 1.0 - macroNoise) * 0.22; // subtle tar sheen
        normalStrength = 0.9;
    } else if (matType == 1) {
        // Concrete / Sidewalk: subtle architectural weathering & grime near ground
        float weather = noise2D(vWorldPos.xz * 0.14 + vWorldPos.y * 0.25);
        albedo *= mix(0.88, 1.06, weather);
        roughness = clamp(mix(0.68, 0.92, weather), 0.55, 0.96);
        normalStrength = 0.85;
    } else if (matType == 2 || matType == 3) {
        // GlassFacade (2) & BrickFacade (3): realistic night skyscraper windows
        float winMask = smoothstep(0.35, 0.65, texOrm.a);
        vec2 winCell = floor(vUV * vec2(4.0, 6.0));
        vec2 bldgSeed = floor(vWorldPos.xz * 0.12);
        float cellRand = hash21(winCell + bldgSeed * 17.31);
        float floorRand = hash21(vec2(floor(vWorldPos.y * 0.28), bldgSeed.x + bldgSeed.y * 3.1));

        // Realistic occupancy: some offices stay lit late, apartments vary in color temperature
        float litChance = mix(0.28, 0.76, floorRand);
        float isLit = step(1.0 - litChance, cellRand) * winMask;
        float glowStrength = nightFactor * isLit * mix(0.7, 2.2, fract(cellRand * 13.7));

        // Warm tungsten (2800K), warm office (3800K), cool fluorescent (5800K)
        vec3 warmCol = vec3(1.00, 0.72, 0.38);
        vec3 officeCol = vec3(0.95, 0.88, 0.74);
        vec3 coolCol = vec3(0.62, 0.84, 1.00);
        float tempPick = fract(cellRand * 29.17);
        vec3 winCol = tempPick < 0.55 ? warmCol : (tempPick < 0.85 ? officeCol : coolCol);

        if (matType == 2) {
            // Modern curtain-wall glass skyscraper
            roughness = mix(0.45, 0.08, winMask);
            metallic  = mix(0.55, 0.12, winMask);
            coat      = mix(0.15, 0.85, winMask);
            albedo    = mix(albedo, albedo * vec3(0.65, 0.78, 0.90), winMask * 0.5);
            normalStrength = mix(0.75, 0.12, winMask);
        } else {
            // Brick/masonry facade with recessed glass windows
            roughness = mix(0.84, 0.14, winMask);
            metallic  = mix(0.02, 0.08, winMask);
            coat      = mix(0.0, 0.65, winMask);
            normalStrength = mix(0.95, 0.15, winMask);
        }

        // Inject emissive window light into albedo & emissive channel so deferred lights it cleanly
        if (glowStrength > 0.01) {
            albedo = mix(albedo, winCol, clamp(glowStrength * 0.85, 0.0, 1.0));
            emissive = max(emissive, glowStrength * 2.4);
        }
    } else if (matType == 5) {
        // Automotive CarPaint: ultra-smooth clearcoat + metallic micro-flake shimmer
        albedo = vVertColor.rgb * vAlbedoTint.rgb;
        float flakeA = hash21(floor(vWorldPos.xz * 220.0 + vWorldPos.y * 180.0));
        float flakeB = hash21(floor(vWorldPos.xy * 260.0 - vWorldPos.z * 190.0));
        texNormal = normalize(vec3((flakeA - 0.5) * 0.06, (flakeB - 0.5) * 0.06, 1.0));
        normalStrength = 0.25;
        roughness = clamp(mix(0.14, 0.24, flakeA), 0.10, 0.30);
        metallic  = clamp(max(vPbrParams.y, 0.45), 0.25, 0.88);
        coat      = 0.96;
    } else if (matType == 6) {
        // WoodPier: dock planks darkened slightly near waterline
        float wetness = 1.0 - smoothstep(0.2, 2.2, vWorldPos.y);
        albedo *= mix(1.0, 0.62, wetness);
        roughness = clamp(mix(0.78, 0.26, wetness), 0.20, 0.92);
        coat = wetness * 0.45;
        normalStrength = 0.9;
    } else if (matType == 7) {
        // Foliage: lush organic variation
        float leafVar = noise2D(vWorldPos.xz * 1.4 + vWorldPos.y * 0.9);
        albedo = vVertColor.rgb * vAlbedoTint.rgb * mix(0.75, 1.22, leafVar);
        roughness = 0.72;
        metallic = 0.0;
        normalStrength = 0.55;
    } else if (matType == 8) {
        // SkinCloth: matte fabric / skin
        albedo = vVertColor.rgb * vAlbedoTint.rgb * mix(0.92, 1.05, texAlbedo.r);
        roughness = clamp(max(vPbrParams.x, 0.65), 0.55, 0.92);
        metallic = clamp(vPbrParams.y, 0.0, 0.15);
        normalStrength = 0.35;
    } else if (matType == 9) {
        // EmissiveNeon: bright HDR neon signage, headlights, taillights, police lightbars
        albedo = vVertColor.rgb * vAlbedoTint.rgb;
        roughness = 0.20;
        metallic = 0.05;
        emissive = max(vPbrParams.z, 4.0);
        normalStrength = 0.1;
    } else if (matType == 10) {
        // ChromeMetal: mirror-like polished chrome & rims
        albedo = mix(vec3(0.88, 0.90, 0.93), vVertColor.rgb * vAlbedoTint.rgb, 0.5);
        roughness = clamp(min(vPbrParams.x, 0.10), 0.04, 0.16);
        metallic = 0.96;
        coat = 0.65;
        normalStrength = 0.12;
    } else if (matType == 11) {
        // TerrainGrass: coastal grass & terrain
        float patchVar = noise2D(vWorldPos.xz * 0.06);
        float bladeVar = noise2D(vWorldPos.xz * 0.65);
        albedo = mix(albedo * vec3(0.84, 0.96, 0.76), albedo * vec3(1.06, 1.02, 0.84), patchVar);
        albedo *= mix(0.88, 1.12, bladeVar);
        roughness = clamp(mix(0.80, 0.95, bladeVar), 0.72, 0.98);
        metallic = 0.0;
        normalStrength = 0.7;
    } else {
        // MetalPainted (4) & fallback
        albedo = mix(texAlbedo.rgb, vec3(1.0), 0.4) * vVertColor.rgb * vAlbedoTint.rgb;
        roughness = clamp(vPbrParams.x, 0.18, 0.75);
        metallic = clamp(vPbrParams.y, 0.15, 0.85);
        coat = 0.35;
        normalStrength = 0.4;
    }

    vec3 localN = normalize(vec3(texNormal.xy * normalStrength, max(texNormal.z, 0.1)));
    vec3 N = normalize(T * localN.x + B * localN.y + Ngeom * localN.z);
    if (!gl_FrontFacing) {
        N = -N;
    }

    // Unjittered screen-space motion vector: currUV - prevUV
    vec2 currNDC = vCurrClipUnjittered.xy / (abs(vCurrClipUnjittered.w) > 1e-5 ? vCurrClipUnjittered.w : 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / (abs(vPrevClipUnjittered.w) > 1e-5 ? vPrevClipUnjittered.w : 1e-5);
    vec2 currUV = currNDC * 0.5 + 0.5;
    vec2 prevUV = prevNDC * 0.5 + 0.5;

    outAlbedo      = vec4(clamp(albedo, 0.0, 1.0), ao);
    outNormalRough = vec4(N, roughness);
    outMaterial    = vec4(metallic, clamp(emissive / 8.0, 0.0, 1.0), clamp(float(matType) / 16.0, 0.0, 1.0), coat);
    outVelocity    = currUV - prevUV;
}
