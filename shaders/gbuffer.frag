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
layout(location = 9) in vec4 vAnimParams;
layout(location = 10) in vec3 vModelOrigin;

layout(location = 0) out vec4 outAlbedo;      // RGBA8: RGB=albedo, A=AO
layout(location = 1) out vec4 outNormalRough; // RGBA16F: RGB=worldNormal, A=roughness
layout(location = 2) out vec4 outMaterial;    // RGBA8: R=metallic, G=emissive/12.0, B=materialType/16.0, A=coat (or wrapSSS for FabricSkin)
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

// Micro-detail world-space tangent bump for photorealistic close-up surface grain
vec2 evalMicroNormalDetail(vec3 worldPos, float freq, float strength) {
    float e = 0.025;
    vec2 p = worldPos.xz * freq + vec2(worldPos.y * freq * 0.73, -worldPos.y * freq * 0.41);
    float h0 = noise2D(p);
    float hx = noise2D(p + vec2(e, 0.0));
    float hy = noise2D(p + vec2(0.0, e));
    return vec2(h0 - hx, h0 - hy) * (strength / e);
}

// Map MaterialType (0..11) to 8-layer PBR Texture2DArray index (0..7)
float getMaterialLayer(int matType) {
    if (matType == 0) return 0.0;                  // Asphalt
    if (matType == 1) return 1.0;                  // Concrete
    if (matType == 2) return 2.0;                  // GlassFacade
    if (matType == 3) return 3.0;                  // BrickFacade
    if (matType == 4) return 4.0;                  // MarbleStorefront
    if (matType == 5 || matType == 9) return 5.0;  // WoodMetal / ChromeMetal
    if (matType == 6 || matType == 11) return 6.0; // Foliage / TerrainGrass
    if (matType == 7 || matType == 8) return 7.0;  // FabricSkin / CarPaint
    return 5.0;                                    // EmissiveNeon / fallback
}

// Evaluate AAA Parallax Cubemap Interior Mapping behind a window glass pane
vec3 evalParallaxInterior(
    vec2 uv,
    int matType,
    vec3 V_world,
    vec3 T,
    vec3 B,
    vec3 Ngeom,
    vec3 modelOrigin,
    float nightFactor,
    out float outBlindFactor
) {
    // Subdivide facade UVs into individual office / apartment / grand showcase rooms
    vec2 roomGrid = (matType == 2) ? vec2(4.0, 4.0) :
                    ((matType == 3) ? vec2(2.0, 2.0) : vec2(1.0, 1.0));

    vec2 uvScaled = uv * roomGrid;
    vec2 roomCellID = floor(uvScaled);
    vec2 cellFrac = fract(uvScaled);

    // Ensure room vertical +Y always aligns with world-up on vertical facades
    float bUpSign = (abs(Ngeom.y) < 0.85 && dot(B, vec3(0.0, 1.0, 0.0)) < 0.0) ? -1.0 : 1.0;
    vec3 roomRight = T;
    vec3 roomUp    = B * bUpSign;
    float cellY    = (bUpSign > 0.0) ? cellFrac.y : (1.0 - cellFrac.y);

    // Deterministic per-room + per-building hash seeds
    vec2 bldgSeed = floor(modelOrigin.xz * 0.1);
    float rDepth = hash21(roomCellID + bldgSeed * 19.37 + vec2(3.1, 7.7));
    float rFlip  = hash21(roomCellID * 1.73 + bldgSeed * 31.17 + vec2(11.3, 5.9));
    float rLit   = hash21(roomCellID * 2.41 - bldgSeed * 13.71 + vec2(23.7, 17.1));
    float rTemp  = hash21(roomCellID * 3.17 + bldgSeed * 7.53 + vec2(41.2, 29.8));
    float rBlind = hash21(roomCellID * 0.89 + bldgSeed * 43.29 + vec2(53.4, 19.6));

    float roomDepth = mix(0.65, 1.25, rDepth);
    float flipX     = (rFlip > 0.5) ? 1.0 : -1.0;

    // Tangent-space view ray pointing INTO the room along -Ngeom
    vec3 V_ts = normalize(vec3(
        dot(V_world, roomRight),
        dot(V_world, roomUp),
        dot(V_world, Ngeom)
    ));
    vec3 rayIn = -V_ts;

    // Scale Z by roomDepth so deeper rooms push back wall farther in [-1, 1]^3
    vec3 rayDir = vec3(
        rayIn.x,
        rayIn.y,
        min(rayIn.z, -0.025) / roomDepth
    );
    vec3 safeDir = vec3(
        abs(rayDir.x) < 1e-4 ? 1e-4 : rayDir.x,
        abs(rayDir.y) < 1e-4 ? 1e-4 : rayDir.y,
        min(rayDir.z, -1e-4)
    );

    // Exact ray-box intersection against unit room box [-1, 1]^3 starting on window plane (z = +1)
    vec3 roomPos = vec3(
        clamp(cellFrac.x * 2.0 - 1.0, -0.998, 0.998),
        clamp(cellY * 2.0 - 1.0, -0.998, 0.998),
        1.0
    );
    vec3 tMax = (sign(safeDir) - roomPos) / safeDir;
    float tHit = min(min(tMax.x, tMax.y), tMax.z);
    vec3 hitDir = roomPos + safeDir * tHit;

    // Randomize room horizontal orientation (mirror X and subtle lateral room-variation)
    hitDir.x *= flipX;

    // Continuous hardware mip level computed from smooth UV derivatives (zero cell-edge seam artifacts!)
    vec2 duvX = dFdx(uvScaled);
    vec2 duvY = dFdy(uvScaled);
    float footprint = max(dot(duvX, duvX), dot(duvY, duvY));
    float cubeLod = clamp(0.5 * log2(max(footprint * 512.0 * 512.0, 1.0)), 0.0, 6.0);
    vec3 roomSample = textureLod(uInteriorCube, hitDir, cubeLod).rgb;

    // Subtle interior depth falloff so deep corners feel grounded and volumetric
    float depthAO = clamp(1.0 - 0.14 * tHit, 0.58, 1.0);
    roomSample *= depthAO;

    // Venetian blinds covering top 0..45% of random windows (skip on grand bank/jewelry storefronts)
    outBlindFactor = 0.0;
    if (matType != 4 && rBlind > 0.42) {
        float blindCov = mix(0.10, 0.45, fract(rBlind * 6.37));
        if (cellY > (1.0 - blindCov)) {
            float slatWave = 0.5 + 0.5 * sin(cellY * 92.0 + rDepth * 6.2831);
            float blindEdge = smoothstep(1.0 - blindCov, 1.0 - blindCov + 0.03, cellY);
            outBlindFactor = blindEdge * (0.68 + 0.24 * slatWave);
        }
    }

    // Per-room occupancy & color temperature
    vec3 roomTint;
    float roomBrightness;

    if (matType == 4) {
        // MarbleStorefront: 100% brightly lit luxury golden Bank & Jewelry showcase!
        vec3 goldLux = vec3(1.00, 0.85, 0.52);
        vec3 champLux = vec3(1.00, 0.94, 0.78);
        roomTint = mix(goldLux, champLux, rTemp * 0.45);
        roomBrightness = mix(2.6, 5.4, nightFactor) * mix(0.88, 1.18, rDepth);
    } else {
        // Warm tungsten 3200K, Daylight office 5000K, Cool monitor cyan
        vec3 warm3200K = vec3(1.00, 0.74, 0.42);
        vec3 day5000K  = vec3(0.96, 0.94, 0.88);
        vec3 coolCyan  = vec3(0.58, 0.86, 1.00);
        if (rTemp < 0.48) {
            roomTint = mix(warm3200K, day5000K, rTemp / 0.48);
        } else if (rTemp < 0.82) {
            roomTint = day5000K;
        } else {
            roomTint = mix(day5000K, coolCyan, (rTemp - 0.82) / 0.18);
        }

        // Higher occupancy at dusk/night (~65% lit at night, ~40% ambient/lit by day)
        float litProb = mix(0.42, 0.68, nightFactor);
        float isLit = smoothstep(litProb + 0.03, litProb - 0.03, rLit);

        float litBright = mix(1.05, 4.4, nightFactor) * mix(0.72, 1.32, fract(rLit * 17.3));
        float unlitBright = mix(0.36, 0.07, nightFactor);
        roomBrightness = mix(unlitBright, litBright, isLit);

        // Cool-tinted unlit room shading
        roomTint = mix(vec3(0.58, 0.70, 0.82), roomTint, isLit);
    }

    vec3 interiorRad = roomSample * roomTint * roomBrightness;

    // Composite warm/cool translucent Venetian blinds over the top of the room
    if (outBlindFactor > 0.001) {
        vec3 blindCol = mix(vec3(0.18, 0.21, 0.25), roomTint * (0.42 + 0.25 * nightFactor), clamp(roomBrightness * 0.45, 0.0, 1.0));
        interiorRad = mix(interiorRad, blindCol * (0.55 + 0.35 * roomBrightness * 0.25), outBlindFactor * 0.86);
    }

    return interiorRad;
}

void main() {
    int matType = int(vPbrParams.w + 0.5);
    float layer = getMaterialLayer(matType);

    // Hardware anisotropic mipmapped Texture2DArray sampling (ZERO atlas seams or manual clamping!)
    vec4 texAlbedo = texture(uAlbedoArray, vec3(vUV, layer));
    vec3 texNormal = texture(uNormalArray, vec3(vUV, layer)).xyz * 2.0 - 1.0;
    vec4 texOrm    = texture(uOrmArray,    vec3(vUV, layer)); // R=AO, G=Roughness, B=Metallic, A=WindowMask

    // Base surface properties
    vec3 albedo = texAlbedo.rgb * vVertColor.rgb * vAlbedoTint.rgb;
    float ao = clamp(texOrm.r * vVertColor.a, 0.12, 1.0);
    float baseRough = (vAlbedoTint.a >= 0.0 && vAlbedoTint.a <= 1.0 && matType != 0 && matType != 1)
                    ? mix(vPbrParams.x, texOrm.g, 0.32)
                    : mix(vPbrParams.x, texOrm.g, 0.55);
    float roughness = clamp(baseRough, 0.04, 0.98);
    float metallic  = clamp(max(vPbrParams.y, texOrm.b * 0.55), 0.0, 1.0);
    float emissive  = max(vPbrParams.z, 0.0);
    float coat      = 0.0;
    float normalStrength = 0.88;

    // World-space TBN frame & view vector
    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    vec3 toCam = scene.cameraPosTime.xyz - vWorldPos;
    float camDist = length(toCam);
    vec3 V_world = toCam / max(camDist, 1e-4);
    float microFade = 1.0 - smoothstep(14.0, 65.0, camDist);

    // Night/dusk factor from timeOfDay (0..24)
    float tod = scene.sunColorTimeOfDay.w;
    float eveningRamp = smoothstep(16.5, 19.5, tod);
    float morningRamp = 1.0 - smoothstep(4.8, 7.4, tod);
    float nightFactor = clamp(max(eveningRamp, morningRamp), 0.0, 1.0);

    // Street-level procedural weathering & splash grime (worldPos.y < 4.5)
    float streetHeightMask = 1.0 - smoothstep(0.0, 4.5, max(vWorldPos.y, 0.0));
    float grimeNoise = fbm2(vWorldPos.xz * 0.16 + vec2(vWorldPos.y * 0.38, -vWorldPos.y * 0.24));
    float streetGrime = streetHeightMask * smoothstep(0.28, 0.78, grimeNoise);

    // Material-specific AAA surface craft
    if (matType == 0) {
        // Asphalt: macro tar/oil sheen variation + close-up aggregate micro-detail normal
        float macroNoise = fbm2(vWorldPos.xz * 0.085);
        float dampPatch  = smoothstep(0.62, 0.88, 1.0 - macroNoise);
        albedo *= mix(0.84, 1.08, macroNoise);
        roughness = clamp(mix(0.44, 0.84, macroNoise), 0.28, 0.92);
        coat = dampPatch * 0.28;
        texNormal.xy += evalMicroNormalDetail(vWorldPos, 3.2, 0.008 * microFade);
        normalStrength = 0.92;
    } else if (matType == 1) {
        // Concrete / Sidewalk: architectural weathering + street-level grime + tactile micro-grain
        float weather = fbm2(vWorldPos.xz * 0.12 + vec2(vWorldPos.y * 0.22));
        albedo *= mix(0.88, 1.06, weather);
        albedo *= mix(1.0, 0.80, streetGrime * 0.75);
        ao *= mix(1.0, 0.84, streetGrime * 0.6);
        roughness = clamp(mix(0.68, 0.93, weather), 0.54, 0.97);
        texNormal.xy += evalMicroNormalDetail(vWorldPos, 2.6, 0.007 * microFade);
        normalStrength = 0.88;
    } else if (matType == 2 || matType == 3 || matType == 4) {
        // GlassFacade (2), BrickFacade (3), MarbleStorefront (4):
        // Opaque architectural frame + REAL AAA Parallax Cubemap Interior Mapping on windows (texOrm.a > 0.45)!
        float macroWeather = fbm2(vWorldPos.xz * 0.09 + vec2(vWorldPos.y * 0.15));
        vec3 frameAlbedo = albedo * mix(0.90, 1.07, macroWeather);
        frameAlbedo *= mix(1.0, 0.78, streetGrime * (matType == 4 ? 0.45 : 0.75));

        float frameRough = roughness;
        float frameMetal = metallic;
        float frameCoat  = 0.0;
        float frameNrmStr = 0.90;

        if (matType == 2) {
            // Anodized architectural aluminum mullions & granite spandrels
            frameRough = clamp(mix(0.32, 0.56, texOrm.g), 0.22, 0.65);
            frameMetal = clamp(max(texOrm.b, 0.48), 0.20, 0.85);
            frameCoat  = 0.22;
            frameNrmStr = 0.80;
        } else if (matType == 3) {
            // Weathered masonry & mortar brick
            frameRough = clamp(mix(0.76, 0.92, texOrm.g), 0.65, 0.96);
            frameMetal = 0.02;
            frameCoat  = 0.0;
            frameNrmStr = 0.96;
            texNormal.xy += evalMicroNormalDetail(vWorldPos, 2.8, 0.008 * microFade);
        } else {
            // Polished luxury MarbleStorefront (Banks & Jewelry Stores)
            frameRough = clamp(mix(0.18, 0.34, texOrm.g), 0.14, 0.42);
            frameMetal = clamp(texOrm.b * 0.5, 0.0, 0.28);
            frameCoat  = 0.48;
            frameNrmStr = 0.65;
            texNormal.xy += evalMicroNormalDetail(vWorldPos, 1.8, 0.004 * microFade);
        }

        if (texOrm.a > 0.45) {
            float winMask = smoothstep(0.45, 0.62, texOrm.a);
            float blindFactor = 0.0;
            vec3 interiorRad = evalParallaxInterior(
                vUV, matType, V_world, T, B, Ngeom, vModelOrigin, nightFactor, blindFactor
            );

            // Physical dielectric exterior glass Fresnel (F0 = 0.04)
            // Grazing angles reflect city/sky via SSR + EnvProbe; steeper angles see into the 3D room!
            float NdotV = max(dot(Ngeom, V_world), 0.001);
            float glassFresnel = 0.04 + 0.96 * pow(1.0 - NdotV, 5.0);
            float glassTrans = clamp(1.0 - glassFresnel, 0.06, 0.96);

            // Tinted architectural glass transmission color
            vec3 glassTint = (matType == 2) ? vec3(0.06, 0.12, 0.18) :
                             ((matType == 3) ? vec3(0.08, 0.10, 0.12) : vec3(0.10, 0.11, 0.10));

            vec3 transmittedRoom = interiorRad * glassTrans;
            float peakRad = max(max(transmittedRoom.r, transmittedRoom.g), transmittedRoom.b);

            // Encode true interior RGB hue into G-Buffer albedo & HDR radiance into emissive!
            // Unlit/dim rooms stay dark architectural tinted glass; lit rooms preserve exact 3D room detail.
            vec3 roomHue = transmittedRoom / max(peakRad, 0.35);
            vec3 glassAlbedo = mix(glassTint, clamp(roomHue, 0.0, 1.0), clamp(peakRad * 1.65, 0.0, 1.0));
            float glassEmissive = peakRad;

            albedo         = mix(frameAlbedo, glassAlbedo, winMask);
            roughness      = mix(frameRough, 0.06 + blindFactor * 0.02, winMask);
            metallic       = mix(frameMetal, 0.02, winMask);
            coat           = mix(frameCoat, 0.92, winMask);
            emissive       = max(emissive, glassEmissive * winMask);
            normalStrength = mix(frameNrmStr, 0.06, winMask);
            ao             = mix(ao, 1.0, winMask * 0.85);
        } else {
            albedo         = frameAlbedo;
            roughness      = frameRough;
            metallic       = frameMetal;
            coat           = frameCoat;
            normalStrength = frameNrmStr;
            ao            *= mix(1.0, 0.85, streetGrime * 0.5);
        }
    } else if (matType == 5) {
        // WoodMetal: dock planks, architectural steel, harbor crates & structural trim
        float wetness = 1.0 - smoothstep(0.15, 2.2, vWorldPos.y);
        float metalBlend = smoothstep(0.25, 0.70, vPbrParams.y);
        albedo *= mix(1.0, 0.62, wetness * (1.0 - metalBlend * 0.65));
        albedo *= mix(1.0, 0.86, streetGrime * 0.45);
        roughness = clamp(mix(mix(0.76, 0.24, wetness), clamp(vPbrParams.x, 0.18, 0.58), metalBlend), 0.14, 0.92);
        metallic = clamp(vPbrParams.y, 0.0, 0.92);
        coat = max(wetness * 0.48, metalBlend * 0.30);
        texNormal.xy += evalMicroNormalDetail(vWorldPos, 3.0, 0.006 * microFade);
        normalStrength = mix(0.88, 0.42, metalBlend);
    } else if (matType == 6) {
        // Foliage: lush organic palm/tree canopy variation
        float leafVar = fbm2(vWorldPos.xz * 1.15 + vec2(vWorldPos.y * 0.85));
        albedo = mix(texAlbedo.rgb, vec3(1.0), 0.35) * vVertColor.rgb * vAlbedoTint.rgb * mix(0.74, 1.24, leafVar);
        roughness = clamp(mix(0.66, 0.82, leafVar), 0.60, 0.88);
        metallic = 0.0;
        coat = 0.0;
        normalStrength = 0.60;
    } else if (matType == 7) {
        // FabricSkin: pedestrians, cops & player — soft matte woven fabric & organic wrap/SSS hint
        float weave = mix(0.92, 1.06, texAlbedo.r);
        albedo = vVertColor.rgb * vAlbedoTint.rgb * weave;
        roughness = clamp(mix(0.78, vPbrParams.x, 0.20), 0.74, 0.92);
        metallic = 0.0;
        // Pack subtle wrap/subsurface hint into outMaterial.a (deferred_lighting handles matType==7 as wrapSSS, not clearcoat!)
        coat = 0.18;
        normalStrength = 0.38;
    } else if (matType == 8) {
        // CarPaint: high metallic-flake sparkle normal perturbation + glossy automotive clearcoat!
        albedo = vVertColor.rgb * vAlbedoTint.rgb * mix(0.94, 1.06, texAlbedo.r);
        vec3 flakeCoord = vWorldPos * 235.0;
        float flakeX = hash21(floor(flakeCoord.xz + flakeCoord.y * 1.37)) - 0.5;
        float flakeY = hash21(floor(flakeCoord.xy * 1.19 - flakeCoord.z * 0.93)) - 0.5;
        float flakeSparkle = hash21(floor(flakeCoord.yz * 1.43 + flakeCoord.x * 1.11));
        vec3 flakeNrm = normalize(vec3(flakeX * 0.11, flakeY * 0.11, 1.0));
        texNormal = normalize(mix(texNormal, flakeNrm, 0.72));
        normalStrength = 0.28 * mix(0.35, 1.0, microFade);
        roughness = clamp(mix(0.12, 0.17, flakeSparkle), 0.10, 0.22);
        metallic = clamp(max(vPbrParams.y, 0.52), 0.32, 0.90);
        coat = 1.0; // Full automotive clearcoat flag!
    } else if (matType == 9) {
        // ChromeMetal: mirror-like polished chrome, bumpers, weapons & alloy wheels
        albedo = mix(vec3(0.90, 0.92, 0.95), vVertColor.rgb * vAlbedoTint.rgb, 0.45);
        roughness = clamp(min(vPbrParams.x, 0.09), 0.04, 0.15);
        metallic = 0.97;
        coat = 0.72;
        normalStrength = 0.14;
    } else if (matType == 10) {
        // EmissiveNeon: vivid HDR Red/Yellow/Green traffic signals, bank/jewelry neon signs, police lightbars, headlights & taillights!
        albedo = vVertColor.rgb * vAlbedoTint.rgb;
        roughness = 0.18;
        metallic = 0.05;
        coat = 0.25;
        emissive = max(vPbrParams.z, 6.5);
        normalStrength = 0.08;
    } else if (matType == 11) {
        // TerrainGrass: lush coastal grass & park turf with macro meadow variation
        float patchVar = fbm2(vWorldPos.xz * 0.055);
        float bladeVar = noise2D(vWorldPos.xz * 0.75);
        albedo = mix(albedo * vec3(0.84, 0.98, 0.74), albedo * vec3(1.08, 1.02, 0.82), patchVar);
        albedo *= mix(0.88, 1.12, bladeVar);
        roughness = clamp(mix(0.80, 0.95, bladeVar), 0.72, 0.98);
        metallic = 0.0;
        coat = 0.0;
        texNormal.xy += evalMicroNormalDetail(vWorldPos, 3.8, 0.009 * microFade);
        normalStrength = 0.75;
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
    outMaterial    = vec4(metallic, clamp(emissive / 12.0, 0.0, 1.0), clamp(float(matType) / 16.0, 0.0, 1.0), coat);
    outVelocity    = currUV - prevUV;
}
