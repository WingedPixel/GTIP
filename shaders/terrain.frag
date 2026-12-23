#version 460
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

float fbm2(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.80, 0.60, -0.60, 0.80);
    for (int i = 0; i < 3; ++i) {
        v += a * noise2D(p);
        p = rot * p * 2.03 + vec2(13.7, 7.9);
        a *= 0.5;
    }
    return v;
}

void main() {
    // Sample heightmap & compute crisp per-pixel finite-difference world normal
    vec2 texel = 1.0 / vec2(textureSize(uHeightmap, 0));
    vec4 hm = texture(uHeightmap, vHeightUV);
    float hL = texture(uHeightmap, vHeightUV - vec2(texel.x, 0.0)).r;
    float hR = texture(uHeightmap, vHeightUV + vec2(texel.x, 0.0)).r;
    float hD = texture(uHeightmap, vHeightUV - vec2(0.0, texel.y)).r;
    float hU = texture(uHeightmap, vHeightUV + vec2(0.0, texel.y)).r;

    float twoCell = 2.0 * scene.terrainParams.z * texel.x;
    vec3 Ngeom = normalize(vec3(-(hR - hL) / twoCell, 1.0, -(hU - hD) / twoCell));
    // Blend subtly with prebaked smooth normal for artifact-free silhouettes
    vec3 Nbaked = normalize(vec3(hm.g, sqrt(max(1.0 - hm.g * hm.g - hm.b * hm.b, 0.04)), hm.b));
    vec3 N = normalize(mix(Ngeom, Nbaked, 0.30));

    float height = vWorldPos.y;
    float biome  = clamp(hm.a, 0.0, 1.0); // 0.0=seabed, 0.33=beach sand, 0.66=urban concrete, 1.0=hillside grass
    float slope  = 1.0 - clamp(N.y, 0.0, 1.0);

    // Anti-tiling dual-scale world-space UVs
    vec2 uvFine   = vWorldPos.xz * 0.14;
    vec2 uvCoarse = mat2(0.80, 0.60, -0.60, 0.80) * (vWorldPos.xz * 0.037);
    float macroVar = fbm2(vWorldPos.xz * 0.018);
    float midVar   = fbm2(vWorldPos.xz * 0.075);

    // 1. Hillside Grass (Layer 6 Foliage/Turf with zero-tiling macro modulation)
    vec3 grassA = texture(uAlbedoArray, vec3(uvFine, 6.0)).rgb;
    vec3 grassB = texture(uAlbedoArray, vec3(uvCoarse, 6.0)).rgb;
    vec3 grassAlb = mix(grassA, grassB, 0.42) * mix(vec3(0.46, 0.56, 0.30), vec3(0.72, 0.80, 0.42), macroVar);
    vec3 grassNrm = texture(uNormalArray, vec3(uvFine, 6.0)).xyz * 2.0 - 1.0;
    float grassRough = clamp(0.86 + (midVar - 0.5) * 0.14, 0.72, 0.96);

    // 2. Urban Carved Building Pad / Plaza Concrete (Layer 1 Concrete)
    vec2 uvConc = vWorldPos.xz * 0.125;
    vec3 concTex = texture(uAlbedoArray, vec3(uvConc, 1.0)).rgb;
    vec3 concNrm = texture(uNormalArray, vec3(uvConc, 1.0)).xyz * 2.0 - 1.0;
    vec3 concOrm = texture(uOrmArray, vec3(uvConc, 1.0)).rgb;
    vec3 urbanAlb = concTex * mix(vec3(0.64, 0.64, 0.63), vec3(0.78, 0.77, 0.75), macroVar);
    float urbanRough = clamp(concOrm.g * 0.95, 0.68, 0.94);

    // 3. Coastal Beach Sand & Wet Shoreline / Seabed
    float sandGrain = noise2D(vWorldPos.xz * 2.4) * 0.08 + midVar * 0.12;
    vec3 drySandAlb = vec3(0.78, 0.71, 0.55) * (0.90 + sandGrain);
    vec3 wetSandAlb = vec3(0.28, 0.29, 0.25) * (0.88 + sandGrain);
    float wetFactor = 1.0 - smoothstep(-0.2, 1.35, height);
    vec3 sandAlb = mix(drySandAlb, wetSandAlb, wetFactor);
    float sandRough = mix(0.86, 0.24, wetFactor * smoothstep(-1.2, 0.2, height));

    // 4. Steep Slope / Carved Hillside Embankment Bedrock (triplanar-like Y+XZ blend, zero stretching!)
    vec2 uvRock = vec2(vWorldPos.x * 0.11 + vWorldPos.z * 0.11, vWorldPos.y * 0.22);
    vec3 rockTex = texture(uAlbedoArray, vec3(uvRock, 1.0)).rgb;
    float strata = 0.82 + 0.18 * sin(vWorldPos.y * 1.45 + macroVar * 4.2);
    vec3 rockAlb = rockTex * vec3(0.48, 0.45, 0.40) * strata;
    vec3 rockNrm = texture(uNormalArray, vec3(uvRock, 1.0)).xyz * 2.0 - 1.0;
    float rockRough = 0.88;

    // Smooth biome weights from heightmap A channel
    float wSand  = 1.0 - smoothstep(0.25, 0.52, biome);
    float wGrass = smoothstep(0.74, 0.94, biome);
    float wUrban = clamp(1.0 - wSand - wGrass, 0.0, 1.0);

    // Force underwater & immediate beach edge to sand/seabed
    float shoreOverride = 1.0 - smoothstep(0.25, 1.65, height);
    wSand  = clamp(max(wSand, shoreOverride), 0.0, 1.0);
    float rem = max(1.0 - wSand, 0.0);
    float ugSum = max(wUrban + wGrass, 1e-4);
    wUrban = (wUrban / ugSum) * rem;
    wGrass = (wGrass / ugSum) * rem;

    vec3 baseAlb = sandAlb * wSand + urbanAlb * wUrban + grassAlb * wGrass;
    float baseRough = sandRough * wSand + urbanRough * wUrban + grassRough * wGrass;
    vec3 detailNrm = normalize(vec3(0.0, 0.0, 1.0) * wSand + concNrm * wUrban + grassNrm * wGrass);

    // Blend bedrock / concrete retaining cliff onto steep hillsides & carved building embankment cuts!
    float rockWeight = smoothstep(0.09, 0.26, slope) * smoothstep(0.4, 2.2, height);
    baseAlb   = mix(baseAlb, rockAlb, rockWeight);
    baseRough = mix(baseRough, rockRough, rockWeight);
    detailNrm = normalize(mix(detailNrm, rockNrm, rockWeight));

    // Perturb terrain world normal with tangent-space detail normal
    vec3 T = normalize(vec3(1.0, 0.0, 0.0) - N * N.x);
    vec3 B = normalize(cross(N, T));
    float detailStrength = mix(0.38, 0.58, rockWeight) * (1.0 - smoothstep(140.0, 520.0, length(vWorldPos - scene.cameraPosTime.xyz)));
    vec3 finalN = normalize(N + (T * detailNrm.x + B * detailNrm.y) * detailStrength);

    // Subtle height & concavity ambient occlusion
    float ao = clamp(0.84 + 0.16 * N.y - 0.12 * rockWeight * (1.0 - midVar), 0.55, 1.0);

    // Unjittered TAA screen-space motion vectors (terrain is static in world space)
    vec2 currNDC = vCurrClipUnjittered.xy / max(vCurrClipUnjittered.w, 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / max(vPrevClipUnjittered.w, 1e-5);
    vec2 velocity = (currNDC - prevNDC) * 0.5;

    float matTypeCode = (wGrass > 0.5) ? 11.0 : 1.0;
    outAlbedo      = vec4(clamp(baseAlb, vec3(0.0), vec3(1.0)), ao);
    outNormalRough = vec4(finalN, clamp(baseRough, 0.12, 0.98));
    outMaterial    = vec4(0.0, 0.0, matTypeCode / 16.0, 0.0);
    outVelocity    = velocity;
}
