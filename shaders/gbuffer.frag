#version 460
// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec4 vWorldTangent;
layout(location = 3) in vec2 vUV;
layout(location = 4) in vec4 vVertColor;
layout(location = 5) in vec4 vCurrClipUnjittered;
layout(location = 6) in vec4 vPrevClipUnjittered;
layout(location = 7) flat in vec4 vAlbedoTint;
layout(location = 8) flat in vec4 vPbrParams;
layout(location = 9) in vec4 vAnimParams;
layout(location = 10) flat in vec3 vModelOrigin;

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

// World-Locked, Zero-Tilt AAA Parallax Cubemap Interior Mapping behind a window glass pane!
// Uses strictly horizontal wallN + true world-up (0,1,0) + real-world cell dimensions from dFdx/dFdy
// so rooms NEVER tilt, shear, or invert regardless of camera pitch, yaw, or building scale.
vec3 evalParallaxInterior(
    vec2 uv,
    int matType,
    vec3 V_world,
    vec3 T,
    vec3 Ngeom,
    vec3 worldPos,
    vec3 modelOrigin,
    float nightFactor,
    vec3 dPdx,
    vec3 dPdy,
    vec2 dUvDx,
    vec2 dUvDy,
    out float outBlindFactor
) {
    // Subdivide facade UVs into individual office / apartment / grand showcase rooms (Graphics #20)
    vec2 roomGrid = (matType == 2 || matType == 3) ? vec2(4.0, 4.0) : vec2(2.0, 1.0);

    vec2 uvScaled   = uv * roomGrid;
    vec2 roomCellID = floor(uvScaled);
    vec2 cellFrac   = fract(uvScaled);

    // Strictly horizontal wall normal & vertical World-Up so floors/ceilings NEVER tilt even on tapered glass towers!
    vec2 horizN = Ngeom.xz;
    float hLen = length(horizN);
    vec3 wallN = (hLen > 1e-4) ? vec3(horizN.x / hLen, 0.0, horizN.y / hLen) : vec3(0.0, 0.0, 1.0);
    vec3 roomUp = vec3(0.0, 1.0, 0.0);
    vec3 roomRight = normalize(cross(roomUp, wallN));

    // Align horizontal cellX with +roomRight and vertical cellY with +WorldUp (0=floor, 1=ceiling)
    // All architectural building meshes map v=0 at TOP and v=vHeight at BOTTOM -> cellY = 1.0 - cellFrac.y!
    float cellX = (dot(T, roomRight) >= 0.0) ? cellFrac.x : (1.0 - cellFrac.x);
    float cellY = 1.0 - cellFrac.y;

    // Measure exact physical room cell size in world meters using UNIFORMLY computed derivatives
    // (100% free of non-uniform quad-derivative artifacts along window mullions & silhouettes!)
    vec2 dUdx = dUvDx * roomGrid;
    vec2 dUdy = dUvDy * roomGrid;
    float meterX = abs(dot(dPdx, roomRight)) + abs(dot(dPdy, roomRight));
    float uvSpanX = abs(dUdx.x) + abs(dUdy.x);
    float meterY = abs(dPdx.y) + abs(dPdy.y);
    float uvSpanY = abs(dUdx.y) + abs(dUdy.y);
    float cellW = clamp(meterX / max(uvSpanX, 1e-5), 1.5, 18.0);
    float cellH = clamp(meterY / max(uvSpanY, 1e-5), 1.5, 18.0);

    // Spatial-frequency anti-aliasing: preserve crisp individual lit/unlit skyscraper windows even at 700m-1200m!
    // Only blend out 3D parallax interior depth once a room shrinks to ~1-3px, while keeping per-room / per-suite
    // night illumination contrast alive so distant high-rises NEVER fade into uniform pale gray monoliths!
    float roomFootprint = max(length(dUdx), length(dUdy));
    float parallaxWeight = 1.0 - smoothstep(0.22, 0.72, roomFootprint);
    float windowPatternWeight = 1.0 - smoothstep(0.95, 2.60, roomFootprint);

    // Deterministic per-room + per-building hash seeds (4 cubemap variations x 4 rotations x mirror = 32 layouts!)
    // Round with +0.5 on flat vModelOrigin so buildings aligned to 10m block centers (e.g. z = -180.0 -> -18.0)
    // NEVER straddle a floor() integer discontinuity or flip room IDs across pixels/TAA subpixel samples!
    vec2 bldgSeed = floor(modelOrigin.xz * 0.1 + 0.5);
    float rDepth = hash21(roomCellID + bldgSeed * 19.37 + vec2(3.1, 7.7));
    float rFlip  = hash21(roomCellID * 1.73 + bldgSeed * 31.17 + vec2(11.3, 5.9));
    float rRot   = hash21(roomCellID * 4.13 - bldgSeed * 21.83 + vec2(61.7, 37.2));
    float rTheme = hash21(roomCellID * 2.91 + bldgSeed * 17.41 + vec2(83.1, 12.9));
    float rLit   = hash21(roomCellID * 2.41 - bldgSeed * 13.71 + vec2(23.7, 17.1));
    float rTemp  = hash21(roomCellID * 3.17 + bldgSeed * 7.53 + vec2(41.2, 29.8));
    float rBlind = hash21(roomCellID * 0.89 + bldgSeed * 43.29 + vec2(53.4, 19.6));

    float roomDepthRatio = mix(0.85, 1.45, rDepth);
    float cellD = clamp(mix(cellW, cellH, 0.5) * roomDepthRatio, 2.2, 16.0);
    float flipX = (rFlip > 0.5) ? 1.0 : -1.0;

    // View ray entering the room in world-locked orthonormal (roomRight, roomUp, wallN) space
    vec3 rayWorld = -V_world; // Points from camera INTO the window
    float rx = dot(rayWorld, roomRight);
    float ry = dot(rayWorld, roomUp);
    float rz = min(dot(rayWorld, wallN), -0.025); // Always enters along -wallN

    // Convert ray velocity from world meters into normalized [-1, +1]^3 room-box units
    vec3 rayBox = vec3(rx / cellW, ry / cellH, rz / cellD);
    vec3 safeDir = vec3(
        abs(rayBox.x) < 1e-5 ? (rayBox.x >= 0.0 ? 1e-5 : -1e-5) : rayBox.x,
        abs(rayBox.y) < 1e-5 ? (rayBox.y >= 0.0 ? 1e-5 : -1e-5) : rayBox.y,
        min(rayBox.z, -1e-5)
    );

    // Exact ray-box intersection against unit room box [-1, 1]^3 starting on window plane (z = +1)
    vec3 roomPos = vec3(
        clamp(cellX * 2.0 - 1.0, -0.998, 0.998),
        clamp(cellY * 2.0 - 1.0, -0.998, 0.998),
        1.0
    );
    vec3 tMax = (sign(safeDir) - roomPos) / safeDir;
    float tHit = min(min(tMax.x, tMax.y), tMax.z);
    vec3 hitDir = roomPos + safeDir * tHit;

    // Preserve unrotated depth & corner metrics for physical interior shadow falloff
    float rawHitZ = hitDir.z;
    float rawHitX = hitDir.x;

    // 1) Select 1 of 4 distinct cubemap room themes (0=Executive Office, 1=Tech/Conference, 2=Warm Loft, 3=Luxury Bank/Jewelry)
    float cubeLayer;
    if (matType == 4) {
        cubeLayer = 3.0; // Dedicated marble showcase lobby for Banks & Jewelry Stores!
    } else if (matType == 3) {
        // Brick midrises lean residential loft (2) + executive office (0) + studio (1)
        cubeLayer = (rTheme < 0.55) ? 2.0 : ((rTheme < 0.80) ? 0.0 : 1.0);
    } else {
        // Glass office towers mix Executive Office (0), Conference/Tech Suite (1), and Loft Lounge (2)
        cubeLayer = (rTheme < 0.42) ? 0.0 : ((rTheme < 0.80) ? 1.0 : 2.0);
    }

    // 2) Rotate room orientation in 90-degree increments around +Y (0, 90, 180, 270 deg) + horizontal mirror!
    //    Ensures neighboring office rooms face different walls instead of all facing identically!
    vec3 sampleDir = hitDir;
    sampleDir.x *= flipX;
    int rot90 = int(floor(rRot * 4.0)) & 3;
    if (rot90 == 1) {
        sampleDir.xz = vec2(-sampleDir.z,  sampleDir.x);
    } else if (rot90 == 2) {
        sampleDir.xz = vec2(-sampleDir.x, -sampleDir.z);
    } else if (rot90 == 3) {
        sampleDir.xz = vec2( sampleDir.z, -sampleDir.x);
    }

    // Guard 3D cubemap interior fetch when room is sub-pixel at distance (GPU #H7)
    vec3 shadedRoom = vec3(0.45);
    if (parallaxWeight > 0.001) {
        // Continuous hardware mip level computed from smooth UV derivatives (zero cell-edge seam artifacts!)
        float footprint = max(dot(dUdx, dUdx), dot(dUdy, dUdy));
        float cubeLod = clamp(0.5 * log2(max(footprint * 512.0 * 512.0, 1.0)), 0.0, 6.0);
        vec4 roomTex = textureLod(uInteriorCubes, vec4(sampleDir, cubeLayer), cubeLod);
        vec3 roomSample = roomTex.rgb;

        // Explicit HDR light-fixture emissive mask from uInteriorCubes.a + ceiling troffer boost (Graphics #20)
        float sampleLuma = dot(roomSample, vec3(0.2126, 0.7152, 0.0722));
        float ceilingMask = smoothstep(0.88, 0.98, hitDir.y);
        float explicitFixture = roomTex.a * smoothstep(0.35, 0.85, sampleLuma);
        float fixtureBoost = explicitFixture * (0.75 + 0.95 * ceilingMask)
                           + smoothstep(0.86, 0.97, sampleLuma) * ceilingMask * 0.45;

        // Natural inverse-distance interior shadow falloff deeper into the room
        float roomShadow = clamp(1.0 - 0.24 * (1.0 - rawHitZ) * 0.5, 0.48, 1.0);
        // Subtle corner & floor grounding occlusion
        float wallCorner = clamp(1.0 - 0.16 * (rawHitX * rawHitX), 0.78, 1.0);
        shadedRoom = roomSample * (roomShadow * wallCorner) * (1.0 + fixtureBoost);

        // Subtle mid-room (z = 0.0) depth card silhouette (desk/monitor/office partition parallax depth! Graphics #20)
        float tMid = (0.0 - roomPos.z) / safeDir.z;
        if (tMid > 0.0 && tMid < tHit) {
            vec2 midXY = roomPos.xy + safeDir.xy * tMid;
            if (abs(midXY.x) < 0.96 && abs(midXY.y) < 0.96) {
                float deskTop = -0.32 + 0.10 * (rDepth - 0.5);
                float deskSpan = smoothstep(0.86, 0.74, abs(midXY.x - (rFlip - 0.5) * 0.25));
                float deskBody = smoothstep(deskTop + 0.04, deskTop - 0.02, midXY.y) * deskSpan;
                // Monitor / framed prop silhouette perched on mid-room desk
                float monX = (rFlip > 0.5 ? 0.18 : -0.18);
                float monSil = smoothstep(0.26, 0.20, abs(midXY.x - monX))
                             * smoothstep(deskTop - 0.02, deskTop + 0.02, midXY.y)
                             * smoothstep(deskTop + 0.34, deskTop + 0.28, midXY.y);
                float cardMask = clamp(max(deskBody, monSil), 0.0, 1.0) * 0.72;
                vec3 cardCol = mix(vec3(0.14, 0.15, 0.17), vec3(0.26, 0.34, 0.44), monSil * 0.65);
                shadedRoom = mix(shadedRoom, cardCol, cardMask);
            }
        }

        // Daytime sun-facing room bounce onto near-window floors & walls (Graphics #20)
        if (nightFactor < 0.85) {
            vec3 sunDir = normalize(scene.sunDirIntensity.xyz);
            float sunFace = max(dot(wallN, sunDir), 0.0) * smoothstep(-0.04, 0.18, sunDir.y);
            float nearWin = smoothstep(-0.85, 0.55, rawHitZ);
            float floorBounce = smoothstep(0.35, -0.85, hitDir.y);
            shadedRoom += scene.sunColorTimeOfDay.rgb * (sunFace * nearWin * (0.20 + 0.35 * floorBounce) * (1.0 - nightFactor) * 0.55);
        }
    }

    // Venetian blinds covering top 0..42% of random office windows (skip on grand bank/jewelry storefronts)
    outBlindFactor = 0.0;
    if (matType != 4 && rBlind > 0.46) {
        float blindCov = mix(0.10, 0.42, fract(rBlind * 6.37));
        if (cellY > (1.0 - blindCov)) {
            float slatWave = 0.5 + 0.5 * sin(cellY * 92.0 + rDepth * 6.2831);
            float blindEdge = smoothstep(1.0 - blindCov, 1.0 - blindCov + 0.03, cellY);
            outBlindFactor = blindEdge * (0.68 + 0.24 * slatWave);
        }
    }

    // Physically grounded indoor light intensity & occupancy:
    // Blend multi-scale office suite occupancy (whole floor + 2-room suite + single office) so distant skyscrapers
    // display realistic illuminated office floor clusters & dark unlit bays even at 800m+!
    vec3 roomTint;
    float roomBrightness;

    if (matType == 4) {
        // Banks & Jewelry Stores: inviting warm luxury interior lighting (never blinding)
        vec3 goldLux  = vec3(1.00, 0.86, 0.56);
        vec3 champLux = vec3(1.00, 0.94, 0.80);
        roomTint = mix(goldLux, champLux, rTemp * 0.45);
        roomBrightness = mix(0.38, 1.25, nightFactor) * mix(0.88, 1.15, rDepth);
    } else {
        vec3 warm3200K = vec3(1.00, 0.76, 0.44);
        vec3 day5000K  = vec3(0.95, 0.92, 0.84);
        vec3 coolCyan  = vec3(0.60, 0.82, 1.00);
        if (rTemp < 0.52) {
            roomTint = mix(warm3200K, day5000K, rTemp / 0.52);
        } else if (rTemp < 0.84) {
            roomTint = day5000K;
        } else {
            roomTint = mix(day5000K, coolCyan, (rTemp - 0.84) / 0.16);
        }

        // Correlated office-suite & floor-cluster hash so distant high-rise skylines look authentically lit!
        float suiteHash = hash21(vec2(floor(roomCellID.x * 0.5), roomCellID.y) * 1.91 + bldgSeed * 27.13);
        float floorHash = hash21(vec2(roomCellID.y * 1.37, bldgSeed.x * 5.3 + bldgSeed.y * 9.7));
        float combinedLit = rLit * 0.58 + suiteHash * 0.27 + floorHash * 0.15;

        // Realistic office occupancy (~22% lit by day, ~44% lit at night)
        float litProb = mix(0.22, 0.44, nightFactor);
        float isLit = smoothstep(litProb + 0.04, litProb - 0.04, combinedLit);

        // Physically grounded indoor radiance (dark unlit bays stay genuinely dark at night!)
        float litBright   = mix(0.22, 1.05, nightFactor) * mix(0.65, 1.32, fract(rLit * 17.3));
        float unlitBright = mix(0.05, 0.012, nightFactor);
        roomBrightness = mix(unlitBright, litBright, isLit);

        // Unlit rooms stay deep cool architectural blue-slate (never bright gray!)
        roomTint = mix(vec3(0.24, 0.34, 0.48), roomTint, isLit);
    }

    // At medium-far distance, replace 3D cubemap parallax with clean flat shaded room hue while KEEPING
    // per-room lit/unlit contrast crisp! Only converge to dark architectural average when sub-pixel (>1km).
    vec3 flatRoomBase = mix(vec3(0.32, 0.34, 0.38), vec3(0.56, 0.52, 0.46), clamp(roomBrightness, 0.0, 1.0));
    vec3 effectiveRoom = mix(flatRoomBase, shadedRoom, parallaxWeight);
    vec3 interiorRad = effectiveRoom * roomTint * roomBrightness;

    // Composite subtle translucent Venetian blinds over the top of the room
    if (outBlindFactor > 0.001) {
        vec3 blindCol = mix(vec3(0.06, 0.08, 0.10), roomTint * (0.28 + 0.22 * nightFactor), clamp(roomBrightness * 0.8, 0.0, 1.0));
        interiorRad = mix(interiorRad, blindCol * (0.55 + 0.30 * roomBrightness), outBlindFactor * 0.84 * parallaxWeight);
    }
    outBlindFactor *= parallaxWeight;

    // Sub-pixel far-horizon anti-aliasing (>1km): converge to a dark, realistic skyline glow (NOT bright white!)
    if (windowPatternWeight < 0.999) {
        vec3 avgTint = (matType == 4) ? vec3(1.00, 0.86, 0.58) : vec3(0.95, 0.78, 0.52);
        float avgProb = (matType == 4) ? 0.85 : mix(0.18, 0.34, nightFactor);
        float avgLit  = (matType == 4) ? mix(0.32, 0.95, nightFactor) : mix(0.16, 0.52, nightFactor);
        float avgUnlit = mix(0.04, 0.010, nightFactor);
        vec3 avgRoomRad = vec3(0.28, 0.27, 0.26) * avgTint * mix(avgUnlit, avgLit, avgProb);
        interiorRad = mix(avgRoomRad, interiorRad, windowPatternWeight);
    }

    return interiorRad;
}

void main() {
    int matType = int(vPbrParams.w + 0.5);
    float layer = getMaterialLayer(matType);

    // Compute screen-space derivatives UNIFORMLY at top of main() before any dynamic branches!
    vec3 dPdx_unif = dFdx(vWorldPos);
    vec3 dPdy_unif = dFdy(vWorldPos);
    vec2 dUvDx_unif = dFdx(vUV);
    vec2 dUvDy_unif = dFdy(vUV);

    // World-space TBN frame & view vector (computed before sampling so roads & sidewalks use exact metric UVs!)
    vec3 Ngeom = normalize(vWorldNormal);
    vec3 T = normalize(vWorldTangent.xyz - Ngeom * dot(vWorldTangent.xyz, Ngeom));
    vec3 B = normalize(cross(Ngeom, T)) * vWorldTangent.w;

    vec2 sampleUV = vUV;
    if (matType == 0) {
        // Asphalt road: keep lane-marking u in [0..1] across road width, use seamless metric world distance along road!
        // Intersection pads (albedoTint.r < 0.92) sample pure dark asphalt without truncated road stripes.
        if (vAlbedoTint.r < 0.92) {
            sampleUV = vec2(0.14 + fract(vWorldPos.x * 0.085) * 0.28, vWorldPos.z * 0.085);
        } else {
            sampleUV = vec2(vUV.x, dot(vWorldPos, B) * 0.085);
        }
    } else if (matType == 1 && abs(Ngeom.y) > 0.72) {
        // Horizontal concrete sidewalks, plazas & building plinths: true uniform world-space metric paving slabs!
        sampleUV = vWorldPos.xz * 0.14;
    }

    bool isSolidTrim = (matType >= 2 && matType <= 4) && (vAnimParams.x > 0.5);
    bool skipPbrArray = (matType >= 16) || (matType == 8) || (matType == 9) || (matType == 10) || isSolidTrim;

    // Hardware 16x Anisotropic mipmapped Texture2DArray sampling (guarded by matType! GPU #H7)
    vec4 texAlbedo = vec4(1.0);
    vec3 texNormal = vec3(0.0, 0.0, 1.0);
    vec4 texOrm    = vec4(1.0, vPbrParams.x, vPbrParams.y, 0.0);
    if (!skipPbrArray) {
        texAlbedo = texture(uAlbedoArray, vec3(sampleUV, layer));
        vec2 nXY  = texture(uNormalArray, vec3(sampleUV, layer)).rg * 2.0 - 1.0;
        texNormal = vec3(nXY, sqrt(max(1.0 - dot(nXY, nXY), 0.04)));
        texOrm    = texture(uOrmArray,    vec3(sampleUV, layer)); // R=AO, G=Roughness, B=Metallic, A=WindowMask
    }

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

    vec3 toCam = scene.cameraPosTime.xyz - vWorldPos;
    float camDist = length(toCam);
    vec3 V_world = toCam / max(camDist, 1e-4);
    float microFade = 1.0 - smoothstep(14.0, 65.0, camDist);

    // Night/dusk factor from timeOfDay (0..24)
    float tod = scene.sunColorTimeOfDay.w;
    float eveningRamp = smoothstep(16.8, 19.6, tod);
    float morningRamp = 1.0 - smoothstep(4.8, 7.4, tod);
    float nightFactor = clamp(max(eveningRamp, morningRamp), 0.0, 1.0);

    // Street-level procedural weathering & splash grime (guarded by height & matType! GPU #H7)
    float streetHeightMask = 1.0 - smoothstep(0.0, 4.5, max(vWorldPos.y, 0.0));
    float streetGrime = 0.0;
    if (streetHeightMask > 0.001 && matType >= 1 && matType <= 5) {
        float grimeNoise = fbm2(vWorldPos.xz * 0.16 + vec2(vWorldPos.y * 0.38, -vWorldPos.y * 0.24));
        streetGrime = streetHeightMask * smoothstep(0.28, 0.78, grimeNoise);
    }

    // Material-specific AAA surface craft
    bool isFurPixel = false;
    bool isSkinnedGlbAsset = false;
    bool useWorldNormalDirect = false;
    vec3 worldNormalDirect = Ngeom;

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
        // Architectural facades: exterior walls/mullions NEVER emit light on their own!
        // Only the interior room lighting visible through vertical window panes produces emissive radiance.
        emissive = 0.0;

        float macroWeather = fbm2(vWorldPos.xz * 0.09 + vec2(vWorldPos.y * 0.15));
        vec3 frameAlbedo = albedo * mix(0.90, 1.07, macroWeather);
        frameAlbedo *= mix(1.0, 0.78, streetGrime * (matType == 4 ? 0.45 : 0.75));

        float frameRough = roughness;
        float frameMetal = metallic;
        float frameCoat  = 0.0;
        float frameNrmStr = 0.90;

        if (matType == 2) {
            // Keep skyscraper curtain-wall mullions & spandrels dark architectural gunmetal/steel at all distances
            // so high-rises never wash out to milky white/gray against the night sky!
            frameAlbedo *= vec3(0.54, 0.58, 0.64);
            frameRough = clamp(mix(0.32, 0.56, texOrm.g), 0.22, 0.65);
            frameMetal = clamp(max(texOrm.b, 0.48), 0.20, 0.85);
            frameCoat  = 0.22;
            frameNrmStr = 0.80;
        } else if (matType == 3) {
            frameRough = clamp(mix(0.76, 0.92, texOrm.g), 0.65, 0.96);
            frameMetal = 0.02;
            frameCoat  = 0.0;
            frameNrmStr = 0.96;
            texNormal.xy += evalMicroNormalDetail(vWorldPos, 2.8, 0.008 * microFade);
        } else {
            frameRough = clamp(mix(0.18, 0.34, texOrm.g), 0.14, 0.42);
            frameMetal = clamp(texOrm.b * 0.5, 0.0, 0.28);
            frameCoat  = 0.48;
            frameNrmStr = 0.65;
            texNormal.xy += evalMicroNormalDetail(vWorldPos, 1.8, 0.004 * microFade);
        }

        // Only evaluate parallax interior mapping on vertical/facade window panes:
        //   - Solid architectural trim (pilasters, cornices, structural mullions, doors -> isSolidTrim) NEVER gets windows!
        //   - Combine mipmapped texOrm.a with a crisp band-limited analytical mullion/spandrel grid so distant
        //     skyscrapers (300m-1000m) retain distinct individual window bays & dark mullions instead of blurring to flat gray!
        float winMask = 0.0;
        if (!isSolidTrim && abs(Ngeom.y) < 0.62) {
            float texWin = clamp(texOrm.a, 0.0, 1.0);
            if (matType == 2) {
                vec2 bayUV = vUV * 4.0;
                vec2 bf = fract(bayUV);
                vec2 fw = max(abs(dUvDx_unif * 4.0) + abs(dUvDy_unif * 4.0), vec2(0.015));
                float mx = smoothstep(0.08 - fw.x, 0.08 + fw.x, bf.x) * smoothstep(0.08 - fw.x, 0.08 + fw.x, 1.0 - bf.x);
                float my = smoothstep(0.16 - fw.y, 0.16 + fw.y, bf.y) * smoothstep(0.10 - fw.y, 0.10 + fw.y, 1.0 - bf.y);
                float analyticalWin = clamp(mx * my, 0.0, 1.0);
                // Use crisp texture near camera; lean on analytical window grid at distance where mips blur mullions!
                float farBlend = smoothstep(70.0, 260.0, camDist);
                winMask = mix(texWin, analyticalWin, farBlend * 0.85);
            } else {
                winMask = texWin;
            }
        }
        if (winMask > 0.015) {
            float blindFactor = 0.0;
            vec3 interiorRad = evalParallaxInterior(
                vUV, matType, V_world, T, Ngeom, vWorldPos, vModelOrigin, nightFactor,
                dPdx_unif, dPdy_unif, dUvDx_unif, dUvDy_unif, blindFactor
            );

            // Physical dielectric exterior glass Fresnel (F0 = 0.04)
            // Grazing angles reflect sky/city; steeper angles transmit the lit 3D room interior!
            float NdotV = max(dot(Ngeom, V_world), 0.001);
            float glassFresnel = 0.04 + 0.96 * pow5(1.0 - NdotV);
            float glassTrans = clamp(1.0 - glassFresnel, 0.12, 0.96);

            vec3 glassTint = (matType == 2) ? vec3(0.025, 0.045, 0.075) :
                             ((matType == 3) ? vec3(0.04, 0.055, 0.07) : vec3(0.06, 0.07, 0.08));

            vec3 transmittedRoom = interiorRad * glassTrans;
            float peakRad = max(max(transmittedRoom.r, transmittedRoom.g), transmittedRoom.b);

            // Encode true interior RGB hue into G-Buffer albedo & exact interior radiance into emissive
            vec3 roomHue = (peakRad > 1e-4) ? (transmittedRoom / max(peakRad, 0.15)) : glassTint;
            vec3 glassAlbedo = mix(glassTint, clamp(roomHue, 0.0, 1.0), smoothstep(0.02, 0.35, peakRad));
            float glassEmissive = peakRad;

            albedo         = mix(frameAlbedo, glassAlbedo, winMask);
            roughness      = mix(frameRough, 0.06 + blindFactor * 0.02, winMask);
            metallic       = mix(frameMetal, 0.02, winMask);
            coat           = mix(frameCoat, 0.92, winMask);
            emissive       = glassEmissive * winMask;
            normalStrength = mix(frameNrmStr, 0.05, winMask);
            ao             = mix(ao, 1.0, winMask * 0.85);
        } else {
            // Solid architectural trim uses clean stone/steel grain normals & albedo (never window-grid bevels!)
            if (isSolidTrim) {
                albedo         = vVertColor.rgb * vAlbedoTint.rgb * mix(0.88, 1.06, macroWeather) * mix(1.0, 0.80, streetGrime * 0.55);
                roughness      = clamp(mix(0.45, 0.72, macroWeather), 0.35, 0.82);
                metallic       = (matType == 2) ? 0.34 : 0.06;
                coat           = 0.10;
                texNormal      = vec3(evalMicroNormalDetail(vWorldPos, 2.4, 0.006 * microFade), 1.0);
                normalStrength = 0.75;
            } else {
                albedo         = frameAlbedo;
                roughness      = frameRough;
                metallic       = frameMetal;
                coat           = frameCoat;
                normalStrength = frameNrmStr;
            }
            ao            *= mix(1.0, 0.85, streetGrime * 0.5);
        }
    } else if (matType == 5) {
        // Wood & structural metal never glow on their own unless explicitly flagged high-emissive (>= 1.0)
        if (emissive < 1.0) emissive = 0.0;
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
        float leafVar = fbm2(vWorldPos.xz * 1.15 + vec2(vWorldPos.y * 0.85));
        albedo = mix(texAlbedo.rgb, vec3(1.0), 0.35) * vVertColor.rgb * vAlbedoTint.rgb * mix(0.74, 1.24, leafVar);
        roughness = clamp(mix(0.66, 0.82, leafVar), 0.60, 0.88);
        metallic = 0.0;
        coat = 0.0;
        normalStrength = 0.60;
    } else if (matType == 7) {
        // Characters: preserve distinct skin/leather/denim roughness range (0.38..0.92, Graphics #19)
        float weave = mix(0.92, 1.06, texAlbedo.r);
        albedo = vVertColor.rgb * vAlbedoTint.rgb * weave;
        roughness = clamp(mix(vPbrParams.x, texOrm.g, 0.25), 0.38, 0.92);
        metallic = clamp(vPbrParams.y, 0.0, 0.35);
        coat = 0.18;
        normalStrength = 0.38;
    } else if (matType == 8) {
        // Per-part procedural vehicle materials via vAnimParams.w (inBoneData.w, Graphics #19)
        albedo = vVertColor.rgb * vAlbedoTint.rgb;
        if (vAnimParams.w > 0.5) {
            int partId = int(round(vAnimParams.w));
            if (partId == 1) {
                // Dark tinted automotive glass
                albedo *= vec3(0.08, 0.11, 0.14);
                roughness = 0.06;
                metallic  = 0.0;
                coat      = 0.90;
                normalStrength = 0.04;
            } else if (partId == 2) {
                // Matte carbon fiber / rubber trim & tires
                roughness = 0.68;
                metallic  = 0.05;
                coat      = 0.0;
                texNormal = vec3(evalMicroNormalDetail(vWorldPos, 4.5, 0.006 * microFade), 1.0);
                normalStrength = 0.35;
            } else if (partId == 3) {
                // Polished automotive chrome
                albedo = mix(vec3(0.88, 0.90, 0.94), albedo, 0.30);
                roughness = 0.12;
                metallic  = 0.96;
                coat      = 0.20;
                normalStrength = 0.08;
            } else {
                // Emissive LED headlights / taillights / lightbar (partId == 4)
                roughness = 0.12;
                metallic  = 0.05;
                coat      = 0.85;
                emissive  = max(vPbrParams.z, vAnimParams.z);
                normalStrength = 0.05;
            }
        } else {
            // Painted metallic-flake clearcoat body panels
            vec3 flakeCoord = vWorldPos * 235.0;
            float flakeX = hash21(floor(flakeCoord.xz + flakeCoord.y * 1.37)) - 0.5;
            float flakeY = hash21(floor(flakeCoord.xy * 1.19 - flakeCoord.z * 0.93)) - 0.5;
            float flakeSparkle = hash21(floor(flakeCoord.yz * 1.43 + flakeCoord.x * 1.11));
            texNormal = normalize(vec3(flakeX * 0.11, flakeY * 0.11, 1.0));
            normalStrength = 0.28 * mix(0.35, 1.0, microFade);
            roughness = clamp(mix(0.12, 0.17, flakeSparkle), 0.10, 0.22);
            metallic = clamp(max(vPbrParams.y, 0.52), 0.32, 0.90);
            coat = 1.0;
        }
    } else if (matType == 9) {
        albedo = mix(vec3(0.90, 0.92, 0.95), vVertColor.rgb * vAlbedoTint.rgb, 0.45);
        roughness = clamp(min(vPbrParams.x, 0.09), 0.04, 0.15);
        metallic = 0.97;
        coat = 0.72;
        normalStrength = 0.14;
    } else if (matType == 10) {
        albedo = vVertColor.rgb * vAlbedoTint.rgb;
        roughness = 0.18;
        metallic = 0.05;
        coat = 0.25;
        emissive = max(vPbrParams.z, 4.5);
        normalStrength = 0.08;
    } else if (matType == 11) {
        float patchVar = fbm2(vWorldPos.xz * 0.055);
        float bladeVar = noise2D(vWorldPos.xz * 0.75);
        albedo = mix(albedo * vec3(0.84, 0.98, 0.74), albedo * vec3(1.08, 1.02, 0.82), patchVar);
        albedo *= mix(0.88, 1.12, bladeVar);
        roughness = clamp(mix(0.80, 0.95, bladeVar), 0.72, 0.98);
        metallic = 0.0;
        coat = 0.0;
        texNormal.xy += evalMicroNormalDetail(vWorldPos, 3.8, 0.009 * microFade);
        normalStrength = 0.75;
    } else if (matType >= 16) {
        // Imported glTF 2.0 (.glb) 3D Vehicle/Prop/Animal with Embedded 1024x1024 Full 4-Map PBR:
        //   uAssetAlbedoArray: RGB = sRGB BaseColor, A = Linear Roughness
        //   uAssetNormalArray: RG  = Tangent Normal XY, B = Linear Metallic, A = Baked AO
        float assetLayer = float(matType - 16);
        vec4 rawAsset = texture(uAssetAlbedoArray, vec3(vUV, assetLayer));
        vec4 rawNorm  = texture(uAssetNormalArray, vec3(vUV, assetLayer));
        vec3 assetLin = pow(max(rawAsset.rgb, vec3(0.0)), vec3(2.2));

        // Reconstruct tangent-space normal map from uAssetNormalArray.rg
        vec2 mapNxy = rawNorm.rg * 2.0 - 1.0;
        float mapNz = sqrt(max(1.0 - dot(mapNxy, mapNxy), 0.04));
        vec3 mapN   = vec3(mapNxy, mapNz);

        isSkinnedGlbAsset = (vAnimParams.w >= 0.5);
        if (isSkinnedGlbAsset) {
            // Skinned GLB Human (1.0/2.0/6.0) & Animal (Quadruped=4.0, Bird/Bat=3.0, Fish=5.0, Dragon=7/8, Kaiju=9):
            // Per-texel PBR maps drive roughness/metallic/AO cleanly while inBoneData drives GPU skinning!
            roughness = clamp(rawAsset.a, 0.05, 0.97);
            metallic  = clamp(rawNorm.b, 0.0, 0.98);
            emissive  = max(vPbrParams.z, 0.0);

            bool isFurryAnimal = (vAlbedoTint.a > 1.5);
            bool applyCoatTint = (vAlbedoTint.a > 0.5 && (vAlbedoTint.a < 1.5 || vAlbedoTint.a > 2.5));
            // For T-Pose Human GLBs, vertex alpha < 0.75 flags untinted accent materials (eyes, lips, belt,
            // metallic buckles/badges, white undershirts & sneakers) while rawNorm.a supplies baked AO!
            bool isHumanNoTintPart = (!isFurryAnimal && applyCoatTint && vVertColor.a < 0.75);
            ao = clamp((isHumanNoTintPart ? 1.0 : vVertColor.a) * rawNorm.a, 0.14, 1.0);

            // Selective per-pixel fur mask: fur has rough matte dielectric texels (rough >= 0.58, metal < 0.15);
            // glossy eyes, wet noses, claws, hooves, antlers, beaks, collars & metal tags stay crisp non-fur PBR!
            float furMask = isFurryAnimal
                          ? smoothstep(0.50, 0.68, rawAsset.a) * (1.0 - smoothstep(0.08, 0.22, rawNorm.b))
                          : 0.0;

            vec3 coatTint = vec3(1.0);
            bool isMagmaDragonBody    = (vAnimParams.w >= 6.5 && vAnimParams.w < 7.5 && vAlbedoTint.a > 0.5 && vAlbedoTint.a < 1.5);
            bool isSkeletalDragonBody = (vAnimParams.w >= 6.5 && vAnimParams.w < 7.5 && vAlbedoTint.a > 2.5 && vAlbedoTint.a < 3.5);
            if (isMagmaDragonBody) {
                // Volcanic Magma Dragon: charred obsidian basalt armor plates with glowing incandescent molten magma veins!
                float scaleLuma = dot(assetLin, vec3(0.38, 0.36, 0.26));
                float crevice   = clamp((1.0 - rawNorm.a) * 1.45, 0.0, 1.0);
                float magmaMask = clamp(smoothstep(0.16, 0.42, scaleLuma) * 0.65 + smoothstep(0.38, 0.86, crevice) * 0.95, 0.0, 1.0);
                vec3 obsidianCol = mix(vec3(0.05, 0.04, 0.045), vec3(0.16, 0.07, 0.05), smoothstep(0.04, 0.26, scaleLuma));
                vec3 lavaGlowCol = mix(vec3(0.95, 0.16, 0.02), vec3(1.40, 0.58, 0.08), magmaMask);
                albedo   = mix(obsidianCol, lavaGlowCol, magmaMask * 0.78) * vVertColor.rgb;
                roughness = mix(clamp(roughness * 0.88, 0.18, 0.72), 0.18, magmaMask * 0.65);
                emissive = max(emissive, magmaMask * (1.85 + 0.65 * clamp(vPbrParams.z, 0.0, 1.5)));
            } else if (isSkeletalDragonBody) {
                // Undead Skeletal Pyramid Dragon: ancient bleached bone-ivory ribs & skull plates with eerie glowing emerald-green soul-fire crevices!
                float scaleLuma = dot(assetLin, vec3(0.36, 0.42, 0.22));
                float hollow    = clamp((1.0 - rawNorm.a) * 1.65, 0.0, 1.0);
                float boneRidge = smoothstep(0.08, 0.34, scaleLuma) * (1.0 - hollow * 0.45);
                float soulGlow  = smoothstep(0.42, 0.86, hollow) + ((roughness < 0.12) ? 1.0 : 0.0);
                vec3 boneIvory  = mix(vec3(0.28, 0.28, 0.23), vec3(0.90, 0.87, 0.74), boneRidge);
                vec3 soulGreen  = vec3(0.14, 1.35, 0.32);
                albedo    = mix(boneIvory, soulGreen, clamp(soulGlow * 0.75, 0.0, 0.92)) * vVertColor.rgb;
                roughness = mix(0.68, 0.22, clamp(soulGlow, 0.0, 1.0));
                metallic  = 0.04;
                emissive  = max(emissive, clamp(soulGlow, 0.0, 1.4) * (2.25 + 0.95 * clamp(vPbrParams.z, 0.0, 1.5)));
            } else if (vAlbedoTint.a > 3.5) {
                // Royal Pink King Tiger vibrant coat remap: turns orange tiger coat dazzling Royal Pink while preserving crisp black stripes & glossy eyes/claws!
                float coatLuma = dot(assetLin, vec3(0.42, 0.44, 0.14));
                float pinkMask = smoothstep(0.20, 0.44, roughness) * (1.0 - smoothstep(0.15, 0.35, metallic));
                // Preserve crisp dark tiger stripes (dark texels stay dark) & transform bright orange/white fur to Royal Pink!
                float stripeKeep = smoothstep(0.03, 0.24, coatLuma);
                vec3 pinkFur = mix(assetLin * vec3(0.55, 0.16, 0.36), vAlbedoTint.rgb * clamp(coatLuma * 1.95, 0.08, 1.45), stripeKeep);
                albedo = mix(assetLin * vVertColor.rgb, pinkFur * vVertColor.rgb, max(furMask, pinkMask));
            } else {
                if (applyCoatTint && !isHumanNoTintPart) {
                    coatTint = isFurryAnimal ? mix(vec3(1.0), vAlbedoTint.rgb, furMask) : vAlbedoTint.rgb;
                }
                albedo = assetLin * vVertColor.rgb * coatTint;
            }

            if (furMask > 0.02) {
                // Base opaque undercoat beneath the LOD-friendly multi-shell volumetric fur pass!
                // Near (<48m): smoothly darken the base skin/undercoat so looking between outer extruded
                // hair shells reveals rich warm root self-shadowing (ZERO noisy 2D sandpaper artifacts!).
                // Far (>48m): smoothly restore full coat brightness + velvety Marschner/Kajiya-Kay fur BRDF!
                float furLen = clamp(vPbrParams.x, 0.35, 1.0);
                float shellFadeNear = 1.0 - smoothstep(32.0, 48.0, camDist);

                // Warm root-shadowing tint underneath the 3D fur shells (preserves spots/stripes cleanly!)
                float rootDarken = mix(1.0, mix(0.62, 0.44, furLen), furMask * shellFadeNear);
                ao = clamp(ao * mix(1.0, 0.46, furMask * shellFadeNear), 0.14, 1.0);
                albedo *= mix(vec3(1.0), vec3(0.94, 0.88, 0.80) * rootDarken, furMask * shellFadeNear);
                roughness = clamp(mix(roughness, 0.88, furMask * 0.65), 0.56, 0.96);

                texNormal = mapN;
                normalStrength = 0.72;

                if (furMask > 0.45) {
                    isFurPixel = true;
                    // Pack furLength/fluffiness into outMaterial.a for deferred_lighting.frag PBR Fur BRDF!
                    coat = clamp(furLen * furMask, 0.30, 1.0);
                } else {
                    coat = 0.14 * (1.0 - roughness);
                }
            } else {
                // Non-fur animal parts (wrinkled elephant hide, dragon scales/eyes/teeth/claws, bird feathers, fish scales)
                texNormal = mapN;
                normalStrength = 1.0;
                if (roughness < 0.08) {
                    // Wet-gloss corneal glint (human & dragon eyes); emissive reptilian glow ONLY on Dragons (w >= 6.5)!
                    coat = 0.94;
                    if (vAnimParams.w >= 6.5) {
                        float peakC = max(albedo.r, max(albedo.g, albedo.b));
                        emissive = max(emissive, 2.2 * smoothstep(0.12, 0.65, peakC));
                    }
                } else if (roughness < 0.24) {
                    // Glossy ivory dragon fangs / wet noses
                    coat = 0.36;
                } else {
                    // Organic subtle SSS wrap in outMaterial.a (gbufMatType = 7 FabricSkin)
                    coat = 0.16;
                }
            }
        } else if (vAlbedoTint.a > 3.5) {
            // 100% Seamless World-Space Triplanar PBR + Ben Golus Whiteout Normal Mapping for Cliff Rocks & Talus!
            // Mathematically eliminates ALL UV seams, polar pinching, and non-uniform scale stretching from every angle.
            vec3 triW = pow(max(abs(Ngeom), vec3(1e-4)), vec3(6.0));
            triW /= max(triW.x + triW.y + triW.z, 1e-4);

            const float rockFreq = 0.24;
            vec2 uvX = vec2(vWorldPos.z, vWorldPos.y) * rockFreq;
            vec2 uvY = vec2(vWorldPos.x, vWorldPos.z) * rockFreq;
            vec2 uvZ = vec2(vWorldPos.x, vWorldPos.y) * rockFreq;

            vec4 albX = texture(uAssetAlbedoArray, vec3(uvX, assetLayer));
            vec4 albY = texture(uAssetAlbedoArray, vec3(uvY, assetLayer));
            vec4 albZ = texture(uAssetAlbedoArray, vec3(uvZ, assetLayer));
            vec4 triAlb = albX * triW.x + albY * triW.y + albZ * triW.z;

            vec4 nrmX = texture(uAssetNormalArray, vec3(uvX, assetLayer));
            vec4 nrmY = texture(uAssetNormalArray, vec3(uvY, assetLayer));
            vec4 nrmZ = texture(uAssetNormalArray, vec3(uvZ, assetLayer));

            // Reconstruct tangent normals and apply exact Whiteout triplanar swizzle into world space
            vec2 tX = (nrmX.rg * 2.0 - 1.0) * 0.92;
            vec2 tY = (nrmY.rg * 2.0 - 1.0) * 0.85;
            vec2 tZ = (nrmZ.rg * 2.0 - 1.0) * 0.92;

            vec3 wNormX = vec3(Ngeom.x, Ngeom.y + tX.y, Ngeom.z + tX.x * sign(Ngeom.x));
            vec3 wNormY = vec3(Ngeom.x + tY.x, Ngeom.y, Ngeom.z + tY.y * sign(Ngeom.y));
            vec3 wNormZ = vec3(Ngeom.x + tZ.x * sign(Ngeom.z), Ngeom.y + tZ.y, Ngeom.z);
            worldNormalDirect = normalize(wNormX * triW.x + wNormY * triW.y + wNormZ * triW.z);
            useWorldNormalDirect = true;

            vec3 rockLin = pow(max(triAlb.rgb, vec3(0.0)), vec3(2.2));
            float triRough = triAlb.a;
            float triAO    = nrmX.a * triW.x + nrmY.a * triW.y + nrmZ.a * triW.z;

            // Subtle world-space macro mineral variation + sunlit sandy dust on upward ledges + damp surf base!
            float macroRock = fbm2(vWorldPos.xz * 0.09 + vec2(vWorldPos.y * 0.14));
            float topDust   = smoothstep(0.58, 0.90, worldNormalDirect.y) * 0.24;
            float tideWet   = 1.0 - smoothstep(0.10, 1.85, vWorldPos.y);

            rockLin = mix(rockLin * mix(0.86, 1.14, macroRock), vec3(0.56, 0.52, 0.44), topDust);
            rockLin *= mix(1.0, 0.56, tideWet);

            albedo    = rockLin * vAlbedoTint.rgb;
            ao        = clamp(triAO * mix(0.82, 1.0, smoothstep(0.0, 2.0, vWorldPos.y)), 0.18, 1.0);
            roughness = clamp(mix(triRough, 0.26, tideWet * 0.72), 0.22, 0.96);
            metallic  = 0.02;
            coat      = tideWet * 0.42;
            emissive  = 0.0;
        } else {
            // Rigid GLB Vehicle / Military / Weapon / Prop
            float primRough = (vAnimParams.x > 0.01) ? vAnimParams.x : vPbrParams.x;
            float texRough  = rawAsset.a;
            roughness = clamp(mix(primRough, texRough, 0.85), 0.05, 0.96);
            float texMetal  = rawNorm.b;
            metallic  = clamp(max(texMetal, (vAnimParams.y > 0.001) ? vAnimParams.y : vPbrParams.y), 0.0, 0.98);
            emissive  = max(vPbrParams.z, vAnimParams.z);

            // Glossy painted body & glass get automotive clearcoat; matte tires/grilles stay rough & non-coated
            float glossMask = smoothstep(0.62, 0.18, roughness);
            float baseCoat  = (vAnimParams.w > 0.001) ? vAnimParams.w : 0.85;
            coat = clamp(baseCoat * glossMask, 0.0, 0.96);

            // Apply per-car fleet paint color ONLY to clearcoated body paint panels (vAlbedoTint.a > 0.5 && coat >= 0.78),
            // keeping tinted glass, chrome, brake calipers, grilles, headlights, taillights & rubber tires untouched!
            vec3 paintTint = (vAlbedoTint.a > 0.5 && baseCoat > 0.78 && metallic < 0.75) ? vAlbedoTint.rgb : vec3(1.0);
            albedo = assetLin * vVertColor.rgb * paintTint;
            ao = clamp(vVertColor.a * rawNorm.a, 0.18, 1.0);

            vec3 flakeCoord = vWorldPos * 235.0;
            float flakeX = hash21(floor(flakeCoord.xz + flakeCoord.y * 1.37)) - 0.5;
            float flakeY = hash21(floor(flakeCoord.xy * 1.19 - flakeCoord.z * 0.93)) - 0.5;
            float paintFlakeMask = smoothstep(0.76, 0.86, baseCoat) * glossMask * mix(0.35, 1.0, microFade);
            texNormal = normalize(vec3(mapN.xy + vec2(flakeX, flakeY) * (0.045 * paintFlakeMask), mapN.z));
            normalStrength = 1.0;
        }
    }

    vec3 localN = normalize(vec3(texNormal.xy * normalStrength, max(texNormal.z, 0.1)));
    vec3 N = useWorldNormalDirect ? worldNormalDirect : normalize(T * localN.x + B * localN.y + Ngeom * localN.z);
    if (!gl_FrontFacing) {
        N = -N;
    }

    // Map imported .glb assets: furry animal pixels -> MaterialType::Fur (12), triplanar rocks -> Concrete (1),
    // other skinned animals -> FabricSkin (7), rigid vehicles/props -> CarPaint (8)
    int gbufMatType = (matType >= 16)
                    ? (isFurPixel ? 12 : (useWorldNormalDirect ? 1 : (isSkinnedGlbAsset ? 7 : 8)))
                    : matType;

    // Apply World-Space Rain Wetness Map, porosity darkening, standing puddles & animated raindrop ripples!
    // Skip indoor floors/walls/furniture tagged with vAnimParams.y > 0.5 so ALL 250+ enterable buildings stay dry!
    bool isIndoorSurface = (matType >= 1 && matType <= 5) && (vAnimParams.y > 0.5);
    if (!isIndoorSurface) {
        applyRainWetnessPBR(vWorldPos, N, albedo, roughness, coat, metallic, gbufMatType);
    }

    // Kaplanyan-Hill Geometric Specular Anti-Aliasing (prevents grazing specular fireflies on thin edges! Graphics #5)
    vec3 dNdx = dFdx(N);
    vec3 dNdy = dFdy(N);
    float normalVar = dot(dNdx, dNdx) + dot(dNdy, dNdy);
    float specAaVar = min(normalVar * 0.25, 0.18);
    roughness = sqrt(clamp(roughness * roughness + specAaVar, 0.0016, 0.9604));

    // Unjittered screen-space motion vector: currUV - prevUV
    vec2 currNDC = vCurrClipUnjittered.xy / (abs(vCurrClipUnjittered.w) > 1e-5 ? vCurrClipUnjittered.w : 1e-5);
    vec2 prevNDC = vPrevClipUnjittered.xy / (abs(vPrevClipUnjittered.w) > 1e-5 ? vPrevClipUnjittered.w : 1e-5);
    vec2 currUV = currNDC * 0.5 + 0.5;
    vec2 prevUV = prevNDC * 0.5 + 0.5;

    outAlbedo      = vec4(clamp(albedo, 0.0, 1.0), ao);
    outNormalRough = vec4(N, roughness);
    outMaterial    = vec4(metallic, clamp(emissive / 12.0, 0.0, 1.0), clamp(float(gbufMatType) / 16.0, 0.0, 1.0), coat);
    outVelocity    = currUV - prevUV;
}
