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
    for (int i = 0; i < 4; ++i) {
        v += a * noise2D(p);
        p = rot * p * 2.03 + vec2(13.7, 7.9);
        a *= 0.5;
    }
    return v;
}

// Procedural micro-bump derivative for natural grass, sand & rock without periodic grid artifacts
vec2 evalTerrainMicroBump(vec2 p, float eps, float strength) {
    float h0 = noise2D(p);
    float hx = noise2D(p + vec2(eps, 0.0));
    float hy = noise2D(p + vec2(0.0, eps));
    return vec2(h0 - hx, h0 - hy) * (strength / eps);
}

// True 3-axis Triplanar sample from uAlbedoArray / uNormalArray (zero steep-slope UV stretching!)
void sampleTriplanarRock(vec3 worldPos, vec3 N, float macroVar, out vec3 outAlb, out vec3 outWorldBump, out float outRough) {
    vec3 w = pow(abs(N), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-4);

    // Use Layer 5 (weathered grain, NO sidewalk tile grooves!) + organic geological strata
    vec2 uvX = worldPos.zy * vec2(0.11, 0.16);
    vec2 uvY = worldPos.xz * 0.11;
    vec2 uvZ = worldPos.xy * vec2(0.11, 0.16);

    float tx = texture(uAlbedoArray, vec3(uvX, 5.0)).r;
    float ty = texture(uAlbedoArray, vec3(uvY, 5.0)).r;
    float tz = texture(uAlbedoArray, vec3(uvZ, 5.0)).r;
    float rockGrain = tx * w.x + ty * w.y + tz * w.z;

    vec3 nx = texture(uNormalArray, vec3(uvX, 5.0)).xyz * 2.0 - 1.0;
    vec3 ny = texture(uNormalArray, vec3(uvY, 5.0)).xyz * 2.0 - 1.0;
    vec3 nz = texture(uNormalArray, vec3(uvZ, 5.0)).xyz * 2.0 - 1.0;

    // Swizzle tangent normals into world space per projection plane (RNM-style blend)
    vec3 wnX = vec3(0.0, nx.y, nx.x);
    vec3 wnY = vec3(ny.x, 0.0, ny.y);
    vec3 wnZ = vec3(nz.x, nz.y, 0.0);
    outWorldBump = wnX * w.x + wnY * w.y + wnZ * w.z;

    // Realistic coastal sandstone / granite strata + lichen/crevice variation
    float strata = 0.80 + 0.20 * sin(worldPos.y * 1.65 + macroVar * 5.2 + fbm2(worldPos.xz * 0.06) * 2.4);
    float crevice = smoothstep(0.25, 0.78, fbm2(worldPos.xz * 0.18 + vec2(worldPos.y * 0.35)));
    vec3 warmRock = vec3(0.46, 0.42, 0.36);
    vec3 coolRock = vec3(0.34, 0.35, 0.34);
    outAlb = mix(coolRock, warmRock, crevice) * mix(0.76, 1.18, rockGrain) * strata;
    outRough = clamp(0.84 + (1.0 - rockGrain) * 0.14, 0.72, 0.96);
}

void main() {
    float camDist = length(vWorldPos - scene.cameraPosTime.xyz);

    // Hardware 16x Anisotropic + mipmapped heightmap sampling & distance-adaptive normal gradient
    vec2 texel = 1.0 / vec2(textureSize(uHeightmap, 0));
    vec4 hm = texture(uHeightmap, vHeightUV);
    float gradScale = 1.0 + clamp(camDist * 0.008, 0.0, 4.0);
    vec2 gStep = texel * gradScale;
    float hL = texture(uHeightmap, vHeightUV - vec2(gStep.x, 0.0)).r;
    float hR = texture(uHeightmap, vHeightUV + vec2(gStep.x, 0.0)).r;
    float hD = texture(uHeightmap, vHeightUV - vec2(0.0, gStep.y)).r;
    float hU = texture(uHeightmap, vHeightUV + vec2(0.0, gStep.y)).r;

    float twoCell = 2.0 * scene.terrainParams.z * gStep.x;
    vec3 Ngeom = normalize(vec3(-(hR - hL) / twoCell, 1.0, -(hU - hD) / twoCell));
    vec3 Nbaked = normalize(vec3(hm.g, sqrt(max(1.0 - hm.g * hm.g - hm.b * hm.b, 0.04)), hm.b));
    vec3 N = normalize(mix(Ngeom, Nbaked, 0.40));

    float height = vWorldPos.y;
    float biome  = clamp(hm.a, 0.0, 1.0); // 0.0=seabed, 0.33=beach sand, 0.66=urban concrete, 1.0=hillside grass
    float slope  = 1.0 - clamp(N.y, 0.0, 1.0);
    float nearDetail = 1.0 - smoothstep(25.0, 240.0, camDist);

    // Multi-scale anti-tiling macro & mid variation (eliminates visible repetition across 1600m hills!)
    float macroVar  = fbm2(vWorldPos.xz * 0.014);
    float midVar    = fbm2(vWorldPos.xz * 0.068 + vec2(17.3, -9.1));
    float fineVar   = noise2D(vWorldPos.xz * 0.45);

    // 1. Coastal Hillside Grass & Meadow (dual rotated scales, NO double-darkening or plaid striping!)
    vec2 uvGrassA = vWorldPos.xz * 0.13;
    vec2 uvGrassB = mat2(0.7986, 0.6018, -0.6018, 0.7986) * (vWorldPos.xz * 0.043) + vec2(4.7, 2.3);
    vec3 gTexA = texture(uAlbedoArray, vec3(uvGrassA, 6.0)).rgb;
    vec3 gTexB = texture(uAlbedoArray, vec3(uvGrassB, 6.0)).rgb;
    // Normalize texture luminance variation around 1.0 so grass palette stays vibrant & sunlit!
    float gDetail = dot(mix(gTexA, gTexB, 0.50), vec3(0.30, 0.59, 0.11));
    float gMod = clamp(0.74 + gDetail * 0.56, 0.65, 1.25);

    vec3 lushValleyGrass  = vec3(0.24, 0.39, 0.14);
    vec3 sunlitHillGrass  = vec3(0.42, 0.47, 0.20);
    vec3 dryMeadowPatch   = vec3(0.50, 0.46, 0.25);
    float dryMask = smoothstep(0.42, 0.78, macroVar) * smoothstep(8.0, 38.0, height);
    vec3 grassCol = mix(lushValleyGrass, sunlitHillGrass, smoothstep(0.22, 0.78, midVar));
    grassCol = mix(grassCol, dryMeadowPatch, dryMask * 0.65);
    vec3 grassAlb = grassCol * gMod * mix(0.86, 1.12, fineVar);

    vec3 gNrmA = texture(uNormalArray, vec3(uvGrassA, 6.0)).xyz * 2.0 - 1.0;
    vec3 gNrmB = texture(uNormalArray, vec3(uvGrassB, 6.0)).xyz * 2.0 - 1.0;
    vec3 grassNrm = normalize(mix(gNrmA, gNrmB, 0.5) + vec3(evalTerrainMicroBump(vWorldPos.xz * 2.6, 0.15, 0.12 * nearDetail), 0.0));
    float grassRough = clamp(0.84 + (midVar - 0.5) * 0.12 + dryMask * 0.06, 0.74, 0.96);

    // 2. Urban Carved Building Pad & Courtyard Concrete (matches SidewalkBlock 0.14 metric scale 1:1!)
    vec2 uvConc = vWorldPos.xz * 0.14;
    vec3 concTex = texture(uAlbedoArray, vec3(uvConc, 1.0)).rgb;
    vec3 concNrm = texture(uNormalArray, vec3(uvConc, 1.0)).xyz * 2.0 - 1.0;
    vec3 concOrm = texture(uOrmArray,    vec3(uvConc, 1.0)).rgb;
    vec3 urbanAlb = concTex * mix(vec3(0.80, 0.79, 0.77), vec3(0.96, 0.95, 0.92), macroVar);
    float urbanRough = clamp(concOrm.g * 0.92, 0.62, 0.94);

    // 3. Coastal Beach Sand & Glossy Wave-Washed Wet Shoreline
    float sandRipple = sin(vWorldPos.x * 1.4 + vWorldPos.z * 0.8 + midVar * 4.5) * 0.04;
    float sandGrain = noise2D(vWorldPos.xz * 3.8) * 0.08 + midVar * 0.10;
    vec3 drySandAlb = vec3(0.76, 0.68, 0.52) * (0.90 + sandGrain + sandRipple);
    vec3 wetSandAlb = vec3(0.28, 0.27, 0.22) * (0.88 + sandGrain);
    float wetFactor = 1.0 - smoothstep(-0.15, 1.35, height);
    vec3 sandAlb = mix(drySandAlb, wetSandAlb, wetFactor);
    float sandRough = mix(0.86, 0.20, wetFactor * smoothstep(-1.4, 0.25, height));
    vec2 sandBump = evalTerrainMicroBump(vWorldPos.xz * 1.8, 0.12, 0.08 * nearDetail);
    vec3 sandNrm = normalize(vec3(sandBump.x, sandBump.y, 1.0));

    // 4. Steep Slope / Carved Hillside Embankment Bedrock (true 3-axis Triplanar, zero stretching!)
    vec3 rockAlb, rockWorldBump;
    float rockRough;
    sampleTriplanarRock(vWorldPos, N, macroVar, rockAlb, rockWorldBump, rockRough);

    // Smooth biome weights from heightmap A channel
    float wSand  = 1.0 - smoothstep(0.24, 0.50, biome);
    float wGrass = smoothstep(0.74, 0.94, biome);
    float wUrban = clamp(1.0 - wSand - wGrass, 0.0, 1.0);

    // Smooth coastal shoreline override near water level
    float shoreOverride = 1.0 - smoothstep(0.25, 1.65, height);
    wSand  = clamp(max(wSand, shoreOverride), 0.0, 1.0);
    float rem = max(1.0 - wSand, 0.0);
    float ugSum = max(wUrban + wGrass, 1e-4);
    wUrban = (wUrban / ugSum) * rem;
    wGrass = (wGrass / ugSum) * rem;

    vec3 baseAlb = sandAlb * wSand + urbanAlb * wUrban + grassAlb * wGrass;
    float baseRough = sandRough * wSand + urbanRough * wUrban + grassRough * wGrass;
    vec3 flatDetailNrm = normalize(sandNrm * wSand + concNrm * wUrban + grassNrm * wGrass);

    // Tangent frame for horizontal surface detail normals
    vec3 T = normalize(vec3(1.0, 0.0, 0.0) - N * N.x);
    vec3 B = normalize(cross(N, T));
    vec3 flatWorldN = normalize(N + (T * flatDetailNrm.x + B * flatDetailNrm.y) * (0.42 * nearDetail));

    // Blend triplanar bedrock onto steep hillside slopes & carved building retaining cuts
    float rockWeight = smoothstep(0.11, 0.28, slope) * smoothstep(0.5, 2.2, height);
    baseAlb   = mix(baseAlb, rockAlb, rockWeight);
    baseRough = mix(baseRough, rockRough, rockWeight);
    vec3 rockWorldN = normalize(N + rockWorldBump * (0.58 * nearDetail));
    vec3 finalN = normalize(mix(flatWorldN, rockWorldN, rockWeight));

    // Ambient occlusion from concrete mortar seams + slope crevices
    float urbanAO = mix(1.0, concOrm.r, wUrban * (1.0 - rockWeight));
    float ao = clamp((0.86 + 0.14 * N.y - 0.14 * rockWeight * (1.0 - midVar)) * urbanAO, 0.45, 1.0);

    // Unjittered TAA screen-space motion vectors
    vec2 currNDC = vCurrClipUnjittered.xy / max(vCurrClipUnjittered.w, 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / max(vPrevClipUnjittered.w, 1e-5);
    vec2 velocity = (currNDC - prevNDC) * 0.5;

    float matTypeCode = (wGrass > 0.5 && rockWeight < 0.5) ? 11.0 : 1.0;
    outAlbedo      = vec4(clamp(baseAlb, vec3(0.0), vec3(1.0)), ao);
    outNormalRough = vec4(finalN, clamp(baseRough, 0.14, 0.98));
    outMaterial    = vec4(0.0, 0.0, matTypeCode / 16.0, 0.0);
    outVelocity    = velocity;
}
