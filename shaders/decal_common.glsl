// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
// Shared Procedural PBR Deferred Decal Evaluation (10 Urban & Gameplay Archetypes)
// Included by decal_albedo_norm.frag and decal_pbr.frag

layout(set = 1, binding = 4) uniform sampler2D uSceneDepthCopy;

float decHash21(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float decNoise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = decHash21(i);
    float b = decHash21(i + vec2(1.0, 0.0));
    float c = decHash21(i + vec2(0.0, 1.0));
    float d = decHash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float decFbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.80, 0.60, -0.60, 0.80);
    for (int i = 0; i < 3; ++i) {
        v += a * decNoise2D(p);
        p = rot * p * 2.04 + vec2(11.3, 5.7);
        a *= 0.5;
    }
    return v;
}

struct DecalSurface {
    vec3  albedo;
    float albedoAlpha;
    vec3  worldNormal;
    float normalAlpha;
    float ao;
    float aoAlpha;
    float roughness;
    float roughAlpha;
    float metallic;
    float coat;
    float pbrAlpha;
};

bool evaluateDeferredDecal(uint decalIdx, out DecalSurface s) {
    s.albedo      = vec3(0.0);
    s.albedoAlpha = 0.0;
    s.worldNormal = vec3(0.0, 1.0, 0.0);
    s.normalAlpha = 0.0;
    s.ao          = 1.0;
    s.aoAlpha     = 0.0;
    s.roughness   = 1.0;
    s.roughAlpha  = 0.0;
    s.metallic    = 0.0;
    s.coat        = 0.0;
    s.pbrAlpha    = 0.0;

    vec2 screenUV = gl_FragCoord.xy / max(scene.jitterResolution.zw, vec2(1.0));
    float depth = texture(uSceneDepthCopy, screenUV).r;
    if (depth >= 0.9999) return false;

    vec3 worldPos = reconstructWorldPos(screenUV, depth);
    GpuDecalInstance dec = decals[decalIdx];

    // Project worldPos into unit decal box [-0.5 .. +0.5]^3
    vec3 localPos = (dec.invModel * vec4(worldPos, 1.0)).xyz;
    if (any(greaterThan(abs(localPos), vec3(0.5)))) return false;

    // Reconstruct geometric surface normal from depth derivatives (outward toward camera)
    vec3 dPdx = dFdx(worldPos);
    vec3 dPdy = dFdy(worldPos);
    vec3 surfN = cross(dPdy, dPdx);
    float nLen = length(surfN);
    if (nLen < 1e-6) return false;
    surfN /= nLen;
    if (dot(surfN, scene.cameraPosTime.xyz - worldPos) < 0.0) {
        surfN = -surfN;
    }

    // Decal projection axis (+Y of decal box) & tangent basis
    vec3 decalUp = normalize(dec.model[1].xyz);
    vec3 decalT  = normalize(dec.model[0].xyz);
    vec3 decalB  = normalize(dec.model[2].xyz);

    // Reject steep perpendicular surfaces (e.g., ground puddles never project onto vertical car doors or walls!)
    float align = dot(surfN, decalUp);
    float angleFade = smoothstep(0.38, 0.72, align);
    if (angleFade <= 0.005) return false;

    // Soft vertical fade near top/bottom of projection box
    float boxYFade = 1.0 - smoothstep(0.32, 0.50, abs(localPos.y));
    float baseFade = angleFade * boxYFade * dec.colorAlpha.a;
    if (baseFade <= 0.005) return false;

    // Distance fade so distant sub-pixel decals stay clean & cheap
    float camDist = length(worldPos - scene.cameraPosTime.xyz);
    int dType = int(dec.params.x + 0.5);
    float maxDist = (dType == 8) ? 65.0 : ((dType == 7 || dType == 2 || dType == 3) ? 135.0 : 260.0);
    float distFade = 1.0 - smoothstep(maxDist * 0.65, maxDist, camDist);
    baseFade *= distFade;
    if (baseFade <= 0.005) return false;

    vec2 uv = localPos.xz + 0.5;        // [0..1]
    vec2 p  = localPos.xz * 2.0;        // [-1..+1]
    float seed = dec.params.w;
    float nrmStr = dec.params.z;

    vec2 bumpGrad = vec2(0.0); // Tangent-space bump (along decalT, decalB)

    if (dType == 0) {
        // 0: Crosswalk Zebra Stripes (7 crisp weathered white thermoplastic bars)
        float stripeFreq = 7.0;
        float sx = fract(uv.x * stripeFreq);
        float barMask = smoothstep(0.14, 0.19, sx) * (1.0 - smoothstep(0.68, 0.73, sx));
        float endMask = smoothstep(0.05, 0.11, uv.y) * (1.0 - smoothstep(0.89, 0.95, uv.y));
        float edgeTrim = smoothstep(0.02, 0.05, uv.x) * (1.0 - smoothstep(0.95, 0.98, uv.x));
        float wear = decFbm(uv * vec2(18.0, 7.0) + seed);
        float tireTrack = 1.0 - 0.35 * exp(-pow((uv.x - 0.25) / 0.09, 2.0))
                              - 0.35 * exp(-pow((uv.x - 0.75) / 0.09, 2.0));
        float chip = smoothstep(0.24, 0.55, wear * tireTrack);
        float alpha = barMask * endMask * edgeTrim * chip * baseFade;
        s.albedo = dec.colorAlpha.rgb * (0.86 + 0.14 * wear);
        s.albedoAlpha = alpha;
        s.roughness = dec.params.y;
        s.roughAlpha = alpha * 0.75;
        bumpGrad = vec2(0.0);
        s.normalAlpha = 0.0;
    } else if (dType == 1) {
        // 1: Road Stop Bar + Directional Lane Arrow
        // Stop bar near top of box (uv.y in [0.82..0.94])
        float stopBar = smoothstep(0.82, 0.85, uv.y) * (1.0 - smoothstep(0.92, 0.95, uv.y))
                      * smoothstep(0.06, 0.12, uv.x) * (1.0 - smoothstep(0.88, 0.94, uv.x));
        // Straight arrow shaft & chevron head in lower portion (uv.y in [0.12..0.70])
        float ax = abs(uv.x - 0.5);
        float shaft = (1.0 - smoothstep(0.08, 0.11, ax))
                    * smoothstep(0.12, 0.16, uv.y) * (1.0 - smoothstep(0.48, 0.52, uv.y));
        float headT = clamp((uv.y - 0.45) / 0.26, 0.0, 1.0);
        float headHalfW = (1.0 - headT) * 0.27;
        float head = (uv.y >= 0.44 && uv.y <= 0.72) ? (1.0 - smoothstep(headHalfW - 0.03, headHalfW + 0.02, ax)) : 0.0;
        float mask = max(stopBar, max(shaft, head));
        float wear = decFbm(uv * 14.0 + seed);
        float alpha = mask * smoothstep(0.22, 0.52, wear) * baseFade;
        s.albedo = dec.colorAlpha.rgb * (0.88 + 0.12 * wear);
        s.albedoAlpha = alpha;
        s.roughness = dec.params.y;
        s.roughAlpha = alpha * 0.70;
    } else if (dType == 2) {
        // 2: Cast-Iron Utility Manhole Cover (circular embossed tread + metallic rim + recessed AO!)
        float r = length(p);
        float outerMask = 1.0 - smoothstep(0.90, 0.98, r);
        float rimGroove = exp(-pow((r - 0.84) / 0.05, 2.0));
        float innerRing = exp(-pow((r - 0.56) / 0.035, 2.0));
        // Waffle diamond grip tread
        vec2 grid = abs(fract((p * 6.5) + 0.5) - 0.5);
        float tread = smoothstep(0.16, 0.28, min(grid.x, grid.y)) * (1.0 - smoothstep(0.78, 0.84, r));
        float rust = decFbm(p * 4.5 + seed);
        vec3 ironCol = mix(vec3(0.24, 0.25, 0.27), vec3(0.36, 0.27, 0.20), smoothstep(0.55, 0.85, rust) * 0.55);
        ironCol *= (0.72 + 0.28 * tread) * (1.0 - 0.55 * rimGroove);

        float alpha = outerMask * baseFade;
        s.albedo = ironCol;
        s.albedoAlpha = alpha;
        s.ao = clamp(1.0 - 0.68 * rimGroove - 0.25 * (1.0 - tread), 0.22, 1.0);
        s.aoAlpha = alpha;
        s.roughness = mix(0.36, 0.62, smoothstep(0.5, 0.85, rust));
        s.roughAlpha = alpha * 0.90;
        s.metallic = 0.82 * (1.0 - 0.45 * rimGroove);
        s.coat = 0.15;
        s.pbrAlpha = alpha;

        // Embossed normal rings & tread
        vec2 radDir = (r > 1e-4) ? (p / r) : vec2(0.0);
        float ringSlope = (r - 0.84) * rimGroove * 14.0 + (r - 0.56) * innerRing * 10.0;
        vec2 treadGrad = (fract(p * 6.5) - 0.5) * 0.8 * (1.0 - smoothstep(0.76, 0.82, r));
        bumpGrad = (radDir * ringSlope + treadGrad) * nrmStr * 0.45;
        s.normalAlpha = alpha * 0.85;
    } else if (dType == 3) {
        // 3: Curbside Cast-Iron Slotted Storm Drain Grate (deep dark sewer slots!)
        float frameMask = smoothstep(0.04, 0.09, uv.x) * (1.0 - smoothstep(0.91, 0.96, uv.x))
                        * smoothstep(0.04, 0.09, uv.y) * (1.0 - smoothstep(0.91, 0.96, uv.y));
        float innerBox = smoothstep(0.14, 0.18, uv.x) * (1.0 - smoothstep(0.82, 0.86, uv.x))
                       * smoothstep(0.10, 0.14, uv.y) * (1.0 - smoothstep(0.86, 0.90, uv.y));
        float slotY = fract(uv.y * 8.0);
        float isSlot = innerBox * smoothstep(0.20, 0.30, slotY) * (1.0 - smoothstep(0.70, 0.80, slotY))
                     * (1.0 - smoothstep(0.44, 0.48, abs(uv.x - 0.5) < 0.06 ? 0.5 : 0.0));
        // Center cross-bar splits the slots cleanly into two columns
        float midBar = 1.0 - smoothstep(0.035, 0.055, abs(uv.x - 0.5));
        isSlot *= (1.0 - midBar);

        float alpha = frameMask * baseFade;
        vec3 metalCol = mix(vec3(0.26, 0.27, 0.29), vec3(0.02, 0.02, 0.025), isSlot);
        s.albedo = metalCol;
        s.albedoAlpha = alpha;
        s.ao = mix(0.78, 0.14, isSlot);
        s.aoAlpha = alpha;
        s.roughness = mix(0.40, 0.92, isSlot);
        s.roughAlpha = alpha * (1.0 - isSlot);
        s.metallic = mix(0.78, 0.0, isSlot);
        s.pbrAlpha = alpha;

        float barEdge = sin(uv.y * 8.0 * 6.2831853) * innerBox * (1.0 - midBar);
        bumpGrad = vec2(0.0, barEdge * 0.55) * nrmStr;
        s.normalAlpha = alpha * 0.80;
    } else if (dType == 4) {
        // 4: Glossy Street Rainwater Puddle / Oil Slick (reflects 512^2 live cubemap & SSR!)
        float warp = decFbm(p * 1.9 + seed) * 0.58;
        float r = length(p) + (warp - 0.29);
        float puddleMask = 1.0 - smoothstep(0.46, 0.88, r);
        float wetRim     = 1.0 - smoothstep(0.62, 1.02, r);
        float alpha = wetRim * baseFade;
        // Subtle rainbow motor-oil interference sheen near puddle core
        float oilPhase = decFbm(p * 3.8 - seed * 0.5) * 6.2831853;
        vec3 oilSheen = 0.5 + 0.5 * cos(oilPhase + vec3(0.0, 2.094, 4.188));
        float oilWeight = puddleMask * smoothstep(0.55, 0.85, decFbm(p * 2.5 + seed + 7.1)) * 0.28;

        s.albedo = mix(dec.colorAlpha.rgb, mix(vec3(0.07, 0.08, 0.10), oilSheen * 0.28, oilWeight), puddleMask);
        s.albedoAlpha = alpha * mix(0.32, 0.62, puddleMask);
        s.ao = mix(1.0, 0.84, puddleMask);
        s.aoAlpha = alpha * 0.5;
        // Mirror-smooth puddle interior -> triggers crisp GGX cubemap & SSR skyscraper reflections!
        s.roughness = mix(0.28, 0.04, puddleMask);
        s.roughAlpha = alpha;
        s.metallic = oilWeight * 0.45;
        s.coat = mix(0.35, 0.95, puddleMask);
        s.pbrAlpha = alpha;
        // Flatten surface normal slightly on standing water so reflections look mirror-calm!
        s.worldNormal = normalize(mix(surfN, decalUp, puddleMask * 0.85));
        s.normalAlpha = puddleMask * baseFade * 0.85;
        return alpha > 0.005;
    } else if (dType == 5) {
        // 5: Tar-Sealed Asphalt Crack Network & Dark Road Repair Patch
        float fade = 1.0 - smoothstep(0.55, 0.98, length(p));
        float n1 = abs(decFbm(p * 2.6 + seed) - 0.5);
        float n2 = abs(decFbm(p * 4.8 - seed * 0.7 + vec2(3.1, 7.4)) - 0.5);
        float crackA = 1.0 - smoothstep(0.010, 0.032, n1);
        float crackB = 1.0 - smoothstep(0.012, 0.036, n2);
        float cracks = clamp(max(crackA, crackB * 0.85), 0.0, 1.0) * fade;
        // Occasional dark asphalt repair patch beneath cracks
        float patchBox = (1.0 - smoothstep(0.42, 0.54, abs(p.x))) * (1.0 - smoothstep(0.34, 0.46, abs(p.y)))
                       * step(0.55, fract(seed * 0.37));
        float mask = max(cracks, patchBox * 0.45);
        float alpha = mask * baseFade;

        s.albedo = mix(vec3(0.09, 0.095, 0.10), vec3(0.04, 0.04, 0.045), cracks);
        s.albedoAlpha = alpha;
        s.ao = mix(0.86, 0.38, cracks);
        s.aoAlpha = alpha;
        s.roughness = mix(0.68, 0.24, cracks); // Sealed tar seams catch sunlight!
        s.roughAlpha = cracks * baseFade;
        s.coat = cracks * 0.35;
        s.pbrAlpha = cracks * baseFade;

        float cDx = decFbm((p + vec2(0.02, 0.0)) * 2.6 + seed) - decFbm((p - vec2(0.02, 0.0)) * 2.6 + seed);
        float cDy = decFbm((p + vec2(0.0, 0.02)) * 2.6 + seed) - decFbm((p - vec2(0.0, 0.02)) * 2.6 + seed);
        bumpGrad = vec2(cDx, cDy) * cracks * 2.2 * nrmStr;
        s.normalAlpha = cracks * baseFade * 0.65;
    } else if (dType == 6) {
        // 6: Architectural Building-to-Ground Contact Grime / Dampness Perimeter Apron
        float boxDist = max(abs(p.x), abs(p.y));
        // Subtle grime ring just outside building walls (boxDist in [0.72..0.98])
        float ring = smoothstep(0.68, 0.82, boxDist) * (1.0 - smoothstep(0.88, 1.00, boxDist));
        float grimeNoise = decFbm(p * 6.5 + seed);
        float alpha = ring * smoothstep(0.28, 0.78, grimeNoise) * baseFade;
        s.albedo = dec.colorAlpha.rgb * (0.75 + 0.25 * grimeNoise);
        s.albedoAlpha = alpha * 0.75;
        s.ao = mix(1.0, 0.55, alpha);
        s.aoAlpha = alpha;
        s.roughness = 0.72;
        s.roughAlpha = alpha * 0.35;
    } else if (dType == 7) {
        // 7: Live Drift Tire Skidmark Strip (tread grooves + soft feathered ends)
        float lenFade = smoothstep(0.0, 0.22, uv.y) * (1.0 - smoothstep(0.78, 1.0, uv.y));
        float widFade = smoothstep(0.04, 0.16, uv.x) * (1.0 - smoothstep(0.84, 0.96, uv.x));
        float treadRibs = 0.65 + 0.35 * sin(uv.x * 5.0 * 6.2831853);
        float rubberNoise = decNoise2D(uv * vec2(8.0, 24.0) + seed);
        float alpha = lenFade * widFade * treadRibs * (0.70 + 0.30 * rubberNoise) * baseFade;
        s.albedo = dec.colorAlpha.rgb;
        s.albedoAlpha = alpha;
        s.ao = mix(1.0, 0.68, alpha);
        s.aoAlpha = alpha * 0.6;
        s.roughness = dec.params.y;
        s.roughAlpha = alpha * 0.7;
    } else if (dType == 8) {
        // 8: Live Bullet Impact Hole (deep dark core + chipped spall ring + radial cracks + crater normal!)
        float r = length(p);
        float ang = atan(p.y, p.x);
        float jag = (decNoise2D(vec2(ang * 3.5 + seed, r * 4.0)) - 0.5) * 0.24;
        float rj = r + jag;
        float holeCore = 1.0 - smoothstep(0.18, 0.34, rj);
        float spallRing = smoothstep(0.22, 0.36, rj) * (1.0 - smoothstep(0.56, 0.86, rj));
        float rays = pow(abs(sin(ang * 5.0 + seed * 3.1)), 10.0) * (1.0 - smoothstep(0.30, 0.94, r));
        float alpha = clamp(max(holeCore, max(spallRing * 0.85, rays * 0.65)), 0.0, 1.0) * baseFade;

        vec3 coreCol  = vec3(0.025, 0.025, 0.03);
        vec3 spallCol = vec3(0.48, 0.46, 0.43); // Chipped bright concrete/plaster rim
        s.albedo = mix(spallCol, coreCol, clamp(holeCore + rays * 0.5, 0.0, 1.0));
        s.albedoAlpha = alpha;
        s.ao = mix(0.75, 0.12, holeCore);
        s.aoAlpha = alpha;
        s.roughness = 0.90;
        s.roughAlpha = 0.0;

        vec2 radDir = (r > 1e-4) ? (p / r) : vec2(0.0);
        float craterSlope = smoothstep(0.08, 0.42, r) * (1.0 - smoothstep(0.42, 0.78, r));
        bumpGrad = -radDir * craterSlope * 1.45 * nrmStr;
        s.normalAlpha = alpha * 0.90;
    } else {
        // 9: Live Explosion Scorch Crater (charred soot core + radial blast rays + scorched rim!)
        float r = length(p);
        float ang = atan(p.y, p.x);
        float noise = decFbm(p * 3.2 + seed);
        float blastRays = decNoise2D(vec2(ang * 4.5 + seed, r * 1.4));
        float radialMask = 1.0 - smoothstep(0.25, 0.98, r + (noise - 0.5) * 0.35 - blastRays * 0.22);
        float core = 1.0 - smoothstep(0.14, 0.44, r + (noise - 0.5) * 0.18);
        float alpha = clamp(radialMask, 0.0, 1.0) * baseFade;

        vec3 sootCol = mix(vec3(0.06, 0.055, 0.05), vec3(0.015, 0.015, 0.018), core);
        s.albedo = sootCol;
        s.albedoAlpha = alpha * 0.92;
        s.ao = mix(0.70, 0.16, core);
        s.aoAlpha = alpha;
        s.roughness = 0.92;
        s.roughAlpha = 0.0;

        vec2 radDir = (r > 1e-4) ? (p / r) : vec2(0.0);
        bumpGrad = (-radDir * core * 0.85 + vec2(noise - 0.5) * 0.45) * nrmStr;
        s.normalAlpha = core * baseFade * 0.80;
    }

    s.worldNormal = normalize(surfN + decalT * bumpGrad.x + decalB * bumpGrad.y);
    return (s.albedoAlpha > 0.004 || s.aoAlpha > 0.004 || s.roughAlpha > 0.004 || s.pbrAlpha > 0.004 || s.normalAlpha > 0.004);
}
