#include "texture_generator.h"
#include "../core/math.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gtip {

namespace {

constexpr uint32_t ATLAS_SIZE = 1024;
constexpr uint32_t TILE_SIZE  = 512;
constexpr uint32_t NOISE_SIZE = 128;

inline uint8_t toByte(float v) {
    return static_cast<uint8_t>(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

inline uint32_t hash2D(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 1442695041u;
    return hashU32(h);
}

inline float hash2D01(int x, int y, uint32_t seed) {
    return float(hash2D(x, y, seed) & 0x00FFFFFFu) / float(0x01000000u);
}

// Seamlessly periodic 2D value noise over [0, 1)^2 with integer frequency period
inline float periodicValueNoise(float u, float v, int period, uint32_t seed) {
    float x = u * float(period);
    float y = v * float(period);
    int ix = int(std::floor(x));
    int iy = int(std::floor(y));
    float fx = x - float(ix);
    float fy = y - float(iy);
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);

    auto wrap = [period](int c) {
        int m = c % period;
        return m < 0 ? m + period : m;
    };

    int x0 = wrap(ix), x1 = wrap(ix + 1);
    int y0 = wrap(iy), y1 = wrap(iy + 1);

    float a = hash2D01(x0, y0, seed);
    float b = hash2D01(x1, y0, seed);
    float c = hash2D01(x0, y1, seed);
    float d = hash2D01(x1, y1, seed);
    return lerpf(lerpf(a, b, ux), lerpf(c, d, ux), uy);
}

inline float periodicFbm(float u, float v, int basePeriod, int octaves, uint32_t seed) {
    float sum = 0.0f;
    float amp = 0.5f;
    float norm = 0.0f;
    int period = basePeriod;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * periodicValueNoise(u, v, period, seed + uint32_t(i) * 97u);
        norm += amp;
        amp *= 0.5f;
        period *= 2;
    }
    return norm > 0.0f ? sum / norm : 0.0f;
}

struct TileBuffers {
    std::vector<uint8_t> albedo; // 512x512 RGBA
    std::vector<uint8_t> orm;    // 512x512 RGBA (R=AO, G=Roughness, B=Metallic, A=EmissiveMask)
    std::vector<float>   height; // 512x512 heightfield for Sobel tangent-space normal map

    TileBuffers()
        : albedo(TILE_SIZE * TILE_SIZE * 4, 255),
          orm(TILE_SIZE * TILE_SIZE * 4, 255),
          height(TILE_SIZE * TILE_SIZE, 0.5f) {}

    void setPixel(uint32_t x, uint32_t y,
                  float r, float g, float b,
                  float ao, float rough, float metal, float emissive,
                  float h) {
        size_t idx = (size_t(y) * TILE_SIZE + x) * 4;
        albedo[idx + 0] = toByte(r);
        albedo[idx + 1] = toByte(g);
        albedo[idx + 2] = toByte(b);
        albedo[idx + 3] = 255;

        orm[idx + 0] = toByte(ao);
        orm[idx + 1] = toByte(rough);
        orm[idx + 2] = toByte(metal);
        orm[idx + 3] = toByte(emissive);

        height[size_t(y) * TILE_SIZE + x] = h;
    }
};

// Blit a 512x512 tile into a 1024x1024 atlas and compute periodic Sobel tangent-space normals
void blitTileToAtlas(const TileBuffers& tile,
                     uint32_t tileX, uint32_t tileY,
                     float normalStrength,
                     ProceduralTexture& albedoAtlas,
                     ProceduralTexture& normalAtlas,
                     ProceduralTexture& ormAtlas) {
    const uint32_t ox = tileX * TILE_SIZE;
    const uint32_t oy = tileY * TILE_SIZE;

    auto sampleH = [&](int x, int y) -> float {
        int wx = ((x % int(TILE_SIZE)) + int(TILE_SIZE)) % int(TILE_SIZE);
        int wy = ((y % int(TILE_SIZE)) + int(TILE_SIZE)) % int(TILE_SIZE);
        return tile.height[size_t(wy) * TILE_SIZE + size_t(wx)];
    };

    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
        for (uint32_t x = 0; x < TILE_SIZE; ++x) {
            size_t srcIdx = (size_t(y) * TILE_SIZE + x) * 4;
            size_t dstIdx = (size_t(oy + y) * ATLAS_SIZE + (ox + x)) * 4;

            for (int c = 0; c < 4; ++c) {
                albedoAtlas.rgba[dstIdx + c] = tile.albedo[srcIdx + c];
                ormAtlas.rgba[dstIdx + c]    = tile.orm[srcIdx + c];
            }

            // 3x3 Sobel filter on seamlessly wrapped tile heightfield
            int ix = int(x), iy = int(y);
            float tl = sampleH(ix - 1, iy - 1);
            float tc = sampleH(ix,     iy - 1);
            float tr = sampleH(ix + 1, iy - 1);
            float ml = sampleH(ix - 1, iy);
            float mr = sampleH(ix + 1, iy);
            float bl = sampleH(ix - 1, iy + 1);
            float bc = sampleH(ix,     iy + 1);
            float br = sampleH(ix + 1, iy + 1);

            float dx = (tr + 2.0f * mr + br) - (tl + 2.0f * ml + bl);
            float dy = (bl + 2.0f * bc + br) - (tl + 2.0f * tc + tr);

            Vec3 n = normalize(Vec3(-dx * normalStrength, -dy * normalStrength, 1.0f));
            normalAtlas.rgba[dstIdx + 0] = toByte(n.x * 0.5f + 0.5f);
            normalAtlas.rgba[dstIdx + 1] = toByte(n.y * 0.5f + 0.5f);
            normalAtlas.rgba[dstIdx + 2] = toByte(n.z * 0.5f + 0.5f);
            normalAtlas.rgba[dstIdx + 3] = 255;
        }
    }
}

// ============================================================================
// Tile (0,0): Detailed Urban Asphalt with Aggregate, Tire Wear & Lane Markings
// ============================================================================
TileBuffers generateAsphaltTile() {
    TileBuffers tile;
    const float invSize = 1.0f / float(TILE_SIZE);

    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
        float v = float(y) * invSize;
        for (uint32_t x = 0; x < TILE_SIZE; ++x) {
            float u = float(x) * invSize;

            // Multi-scale mineral aggregate and tar patches
            float macro   = periodicFbm(u, v, 4, 3, 101);
            float medium  = periodicFbm(u, v, 16, 3, 202);
            float grit    = periodicValueNoise(u, v, 128, 303);
            float sparkle = hash2D01(int(x), int(y), 404);

            // Subtle fine asphalt cracks
            float crackNoise = std::abs(periodicFbm(u * 1.0f, v * 1.0f, 8, 3, 505) - 0.5f);
            float crack = 1.0f - smoothstep(0.008f, 0.022f, crackNoise);

            // Subtle tire wear tracks along both lanes (around u=0.25 and u=0.75)
            float trackL1 = std::exp(-std::pow((u - 0.19f) / 0.048f, 2.0f));
            float trackL2 = std::exp(-std::pow((u - 0.33f) / 0.048f, 2.0f));
            float trackR1 = std::exp(-std::pow((u - 0.67f) / 0.048f, 2.0f));
            float trackR2 = std::exp(-std::pow((u - 0.81f) / 0.048f, 2.0f));
            float tireWear = clampf(trackL1 + trackL2 + trackR1 + trackR2, 0.0f, 1.0f);

            // Base dark asphalt albedo
            float baseTone = 0.145f + (macro - 0.5f) * 0.055f + (medium - 0.5f) * 0.045f + (grit - 0.5f) * 0.05f;
            if (sparkle > 0.91f) {
                baseTone += 0.055f; // tiny light mineral stone fleck
            }
            baseTone *= (1.0f - 0.16f * tireWear);
            baseTone *= (1.0f - 0.42f * crack);

            float r = baseTone * 0.98f;
            float g = baseTone * 1.00f;
            float b = baseTone * 1.04f;

            float rough = 0.84f - 0.18f * tireWear + (grit - 0.5f) * 0.10f - (macro - 0.5f) * 0.06f;
            float ao = 0.94f - 0.08f * grit - 0.30f * crack;
            float h = 0.50f + (medium - 0.5f) * 0.14f + (grit - 0.5f) * 0.24f + (sparkle - 0.5f) * 0.08f - 0.28f * crack;

            // Road lane markings with slight weathered chipping
            float paintWear = smoothstep(0.24f, 0.62f, periodicFbm(u, v, 32, 3, 606));

            // Center double/dashed golden-yellow line at u = 0.5
            float distCenterLeft  = std::abs(u - 0.486f);
            float distCenterRight = std::abs(u - 0.514f);
            float dashMask = smoothstep(0.02f, 0.05f, fractf(v * 2.0f)) *
                             (1.0f - smoothstep(0.60f, 0.63f, fractf(v * 2.0f)));
            float yellowSolid = (1.0f - smoothstep(0.0055f, 0.0085f, distCenterLeft));
            float yellowDash  = (1.0f - smoothstep(0.0055f, 0.0085f, distCenterRight)) * dashMask;
            float yellowMask  = clampf(yellowSolid + yellowDash, 0.0f, 1.0f) * (0.65f + 0.35f * paintWear);

            // Crisp white outer shoulder lines at u = 0.055 and u = 0.945
            float edgeL = 1.0f - smoothstep(0.006f, 0.0095f, std::abs(u - 0.055f));
            float edgeR = 1.0f - smoothstep(0.006f, 0.0095f, std::abs(u - 0.945f));
            float whiteMask = clampf(edgeL + edgeR, 0.0f, 1.0f) * (0.68f + 0.32f * paintWear);

            if (yellowMask > 0.001f) {
                r = lerpf(r, 0.88f, yellowMask);
                g = lerpf(g, 0.66f, yellowMask);
                b = lerpf(b, 0.14f, yellowMask);
                rough = lerpf(rough, 0.52f, yellowMask);
                h += 0.025f * yellowMask;
            }
            if (whiteMask > 0.001f) {
                r = lerpf(r, 0.86f, whiteMask);
                g = lerpf(g, 0.86f, whiteMask);
                b = lerpf(b, 0.84f, whiteMask);
                rough = lerpf(rough, 0.55f, whiteMask);
                h += 0.025f * whiteMask;
            }

            tile.setPixel(x, y, r, g, b, clampf(ao, 0.35f, 1.0f), clampf(rough, 0.35f, 0.96f), 0.0f, 0.0f, h);
        }
    }
    return tile;
}

// ============================================================================
// Tile (1,0): Urban Concrete & Sidewalk Paving Slabs with Expansion Joints
// ============================================================================
TileBuffers generateConcreteTile() {
    TileBuffers tile;
    const float invSize = 1.0f / float(TILE_SIZE);
    constexpr int SLABS = 4;

    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
        float v = float(y) * invSize;
        for (uint32_t x = 0; x < TILE_SIZE; ++x) {
            float u = float(x) * invSize;

            float su = u * float(SLABS);
            float sv = v * float(SLABS);
            int cellX = int(std::floor(su)) % SLABS;
            int cellY = int(std::floor(sv)) % SLABS;
            float fu = su - std::floor(su);
            float fv = sv - std::floor(sv);

            // Distance to slab seam in [0..0.5]
            float edgeX = std::min(fu, 1.0f - fu);
            float edgeY = std::min(fv, 1.0f - fv);
            float edgeDist = std::min(edgeX, edgeY);

            // Crisp beveled expansion joint
            float jointMask = 1.0f - smoothstep(0.012f, 0.028f, edgeDist);
            float bevelMask = 1.0f - smoothstep(0.028f, 0.055f, edgeDist);

            // Subtle per-slab color & weathering variation
            float slabTone = (hash2D01(cellX, cellY, 707) - 0.5f) * 0.075f;
            float weather  = periodicFbm(u, v, 6, 4, 808);
            float fineSand = periodicFbm(u, v, 64, 2, 909);
            float grain    = hash2D01(int(x), int(y), 1010);

            // Subtle grime collecting near expansion joints
            float grime = (1.0f - smoothstep(0.0f, 0.14f, edgeDist)) * (0.35f + 0.65f * weather);

            float lum = 0.61f + slabTone + (weather - 0.5f) * 0.11f + (fineSand - 0.5f) * 0.055f + (grain - 0.5f) * 0.025f;
            lum *= (1.0f - 0.14f * grime);
            lum *= (1.0f - 0.45f * jointMask);

            float r = lum * 1.01f;
            float g = lum * 0.99f;
            float b = lum * 0.96f;

            float ao = 0.98f - 0.12f * grime - 0.42f * jointMask - 0.06f * bevelMask;
            float rough = 0.78f + (fineSand - 0.5f) * 0.12f + 0.12f * jointMask + 0.06f * grime;
            float h = 0.62f + (fineSand - 0.5f) * 0.09f + (grain - 0.5f) * 0.03f
                      - 0.08f * bevelMask - 0.36f * jointMask;

            tile.setPixel(x, y, r, g, b, clampf(ao, 0.35f, 1.0f), clampf(rough, 0.55f, 0.96f), 0.0f, 0.0f, h);
        }
    }
    return tile;
}

// ============================================================================
// Tile (0,1): Skyscraper Curtain-Wall Facade (Glass, Mullions, Lit Office Windows)
// ============================================================================
TileBuffers generateFacadeTile() {
    TileBuffers tile;
    const float invSize = 1.0f / float(TILE_SIZE);
    constexpr int COLS = 8;
    constexpr int ROWS = 8;

    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
        float v = float(y) * invSize;
        for (uint32_t x = 0; x < TILE_SIZE; ++x) {
            float u = float(x) * invSize;

            float gu = u * float(COLS);
            float gv = v * float(ROWS);
            int col = int(std::floor(gu)) % COLS;
            int row = int(std::floor(gv)) % ROWS;
            float fu = gu - std::floor(gu);
            float fv = gv - std::floor(gv);

            // Architectural spandrel beam at bottom/top of each floor & vertical aluminum mullions
            bool isSpandrel = (fv < 0.22f || fv > 0.93f);
            bool isMullion  = (fu < 0.085f || fu > 0.915f);
            bool isSubBar   = (std::abs(fu - 0.5f) < 0.025f);
            bool isGasket   = (!isSpandrel && !isMullion) &&
                              (fu < 0.11f || fu > 0.89f || fv < 0.245f || fv > 0.905f);

            float fineNoise = periodicFbm(u, v, 32, 2, 1201);

            if (isSpandrel || isMullion || isSubBar) {
                // Architectural concrete spandrel vs brushed dark aluminum mullion
                bool metalFrame = isMullion || isSubBar || (fv > 0.18f && fv < 0.22f) || (fv > 0.93f && fv < 0.96f);
                if (metalFrame) {
                    float brush = 0.24f + (fineNoise - 0.5f) * 0.05f;
                    float h = isSubBar ? 0.66f : 0.78f;
                    tile.setPixel(x, y,
                                  brush * 0.95f, brush * 0.99f, brush * 1.06f,
                                  0.88f, 0.34f, 0.78f, 0.0f, h);
                } else {
                    // Ribbed architectural concrete/granite spandrel panel
                    float rib = 0.5f + 0.5f * std::sin(fv * 80.0f);
                    float stone = 0.42f + (fineNoise - 0.5f) * 0.08f + (rib - 0.5f) * 0.03f;
                    float h = 0.74f + rib * 0.04f;
                    tile.setPixel(x, y,
                                  stone * 0.97f, stone * 0.99f, stone * 1.03f,
                                  0.92f, 0.66f, 0.10f, 0.0f, h);
                }
            } else if (isGasket) {
                // Dark rubber window gasket recession
                tile.setPixel(x, y, 0.06f, 0.07f, 0.08f, 0.52f, 0.58f, 0.15f, 0.0f, 0.38f);
            } else {
                // Reflective architectural glass pane with interior room depth & emissive mask
                float winU = (fu - 0.11f) / 0.78f;
                float winV = (fv - 0.245f) / 0.66f;

                // Suite clustering so adjacent office bays often share lighting state
                int suiteX = col / 2;
                float suiteRand = hash2D01(suiteX, row, 1401);
                float bayRand   = hash2D01(col, row, 1502);
                float tempRand  = hash2D01(col + 17, row + 31, 1603);
                float blindRand = hash2D01(col + 5, row + 11, 1704);

                bool isLit = (suiteRand > 0.46f && bayRand > 0.28f) || (bayRand > 0.78f);

                // Subtle Venetian blinds in upper part of some windows
                float blindCoverage = (blindRand > 0.42f) ? (0.25f + 0.45f * blindRand) : 0.0f;
                float blindMask = 0.0f;
                if (winV > (1.0f - blindCoverage)) {
                    float slat = 0.5f + 0.5f * std::sin(winV * 75.0f);
                    blindMask = 0.45f + 0.35f * slat;
                }

                // Simulated office interior gradient (brighter ceiling fixture near top, darker desk zone below)
                float ceilingGlow = smoothstep(0.52f, 0.96f, winV);
                float floorDark   = 1.0f - 0.42f * smoothstep(0.32f, 0.0f, winV);

                // Slight geometric reflection warp per pane so skyscraper glass shimmers authentically
                float paneWarpX = (bayRand - 0.5f) * 0.03f;
                float paneWarpY = (tempRand - 0.5f) * 0.03f;
                float h = 0.30f + winU * paneWarpX + winV * paneWarpY;

                // Tinted architectural glass base (cool steel-blue / teal slate)
                float r = lerpf(0.08f, 0.16f, winV) * floorDark;
                float g = lerpf(0.14f, 0.24f, winV) * floorDark;
                float b = lerpf(0.20f, 0.33f, winV) * floorDark;

                float emissive = 0.0f;
                if (isLit) {
                    // Warm tungsten (3000K) to crisp cool office fluorescent (5500K)
                    Vec3 warmCol{1.00f, 0.84f, 0.56f};
                    Vec3 coolCol{0.76f, 0.89f, 1.00f};
                    Vec3 roomCol = lerp(warmCol, coolCol, smoothstep(0.30f, 0.82f, tempRand));

                    float intensity = (0.42f + 0.58f * ceilingGlow) * floorDark * (1.0f - 0.52f * blindMask);
                    intensity *= (0.65f + 0.35f * bayRand);

                    r = lerpf(r, roomCol.x * 0.85f, 0.55f * intensity);
                    g = lerpf(g, roomCol.y * 0.85f, 0.55f * intensity);
                    b = lerpf(b, roomCol.z * 0.85f, 0.55f * intensity);
                    emissive = clampf(intensity, 0.12f, 1.0f);
                } else {
                    // Unlit interior subtly visible through tinted glass
                    r = lerpf(r, 0.18f, blindMask * 0.35f);
                    g = lerpf(g, 0.20f, blindMask * 0.35f);
                    b = lerpf(b, 0.23f, blindMask * 0.35f);
                }

                // Glossy architectural glass (low roughness, subtle metallic Fresnel feel)
                float rough = 0.08f + 0.05f * fineNoise + 0.06f * blindMask;
                float metal = 0.22f;
                float ao    = 0.94f - 0.15f * (1.0f - std::min(winU, 1.0f - winU) * 4.0f);
                tile.setPixel(x, y, r, g, b, clampf(ao, 0.65f, 1.0f), clampf(rough, 0.06f, 0.28f), metal, emissive, h);
            }
        }
    }
    return tile;
}

// ============================================================================
// Tile (1,1): Weathered Architectural Brick / Stucco & Timber Plank Micro-Detail
// ============================================================================
TileBuffers generateBrickWoodDetailTile() {
    TileBuffers tile;
    const float invSize = 1.0f / float(TILE_SIZE);
    constexpr int ROWS = 16;
    constexpr int COLS = 8;

    for (uint32_t y = 0; y < TILE_SIZE; ++y) {
        float v = float(y) * invSize;
        for (uint32_t x = 0; x < TILE_SIZE; ++x) {
            float u = float(x) * invSize;

            float rv = v * float(ROWS);
            int row = int(std::floor(rv)) % ROWS;
            float fv = rv - std::floor(rv);

            // Half-brick running bond stagger
            float stagger = (row & 1) ? 0.5f : 0.0f;
            float ru = u * float(COLS) + stagger;
            int col = int(std::floor(ru)) % COLS;
            float fu = ru - std::floor(ru);

            float mortarH = 1.0f - smoothstep(0.05f, 0.105f, std::min(fv, 1.0f - fv));
            float mortarV = 1.0f - smoothstep(0.025f, 0.055f, std::min(fu, 1.0f - fu));
            float mortar  = clampf(std::max(mortarH, mortarV), 0.0f, 1.0f);

            // Per-brick / per-plank tone & horizontal grain (reads cleanly for brick, wood piers, and crates!)
            float pieceTone = hash2D01(col, row, 2101);
            float hGrain    = periodicFbm(u, v * 4.0f, 16, 3, 2202);
            float weather   = periodicFbm(u, v, 8, 3, 2303);
            float micro     = hash2D01(int(x), int(y), 2404);

            // Neutral-warm architectural surface that tints cleanly via instance albedoTint
            float baseR = 0.66f + (pieceTone - 0.5f) * 0.16f + (hGrain - 0.5f) * 0.09f;
            float baseG = 0.56f + (pieceTone - 0.5f) * 0.12f + (hGrain - 0.5f) * 0.08f;
            float baseB = 0.49f + (pieceTone - 0.5f) * 0.10f + (hGrain - 0.5f) * 0.07f;

            // Subtle weathering & rain streaks
            float stain = 0.86f + 0.20f * weather;
            baseR *= stain;
            baseG *= stain;
            baseB *= stain;

            // Recessed mortar / plank seam
            float mortarTone = 0.44f + (micro - 0.5f) * 0.06f;
            float r = lerpf(baseR, mortarTone * 1.02f, mortar);
            float g = lerpf(baseG, mortarTone * 1.00f, mortar);
            float b = lerpf(baseB, mortarTone * 0.96f, mortar);

            float ao    = lerpf(0.95f - 0.08f * (1.0f - weather), 0.56f, mortar);
            float rough = lerpf(0.76f + (hGrain - 0.5f) * 0.12f, 0.93f, mortar);
            float metal = 0.04f;
            float h     = lerpf(0.66f + (hGrain - 0.5f) * 0.12f + (pieceTone - 0.5f) * 0.08f + (micro - 0.5f) * 0.03f,
                                0.24f, mortar);

            tile.setPixel(x, y, r, g, b, clampf(ao, 0.40f, 1.0f), clampf(rough, 0.55f, 0.96f), metal, 0.0f, h);
        }
    }
    return tile;
}

// ============================================================================
// 128x128 RGBA Blue Noise (toroidal high-pass rank-equalized decorrelated noise)
// ============================================================================
ProceduralTexture generateBlueNoiseTexture() {
    ProceduralTexture tex;
    tex.width  = NOISE_SIZE;
    tex.height = NOISE_SIZE;
    tex.rgba.resize(size_t(NOISE_SIZE) * NOISE_SIZE * 4, 255);

    constexpr size_t N = size_t(NOISE_SIZE) * NOISE_SIZE;
    std::vector<float> field(N);
    std::vector<float> blur(N);
    std::vector<uint32_t> order(N);

    auto wrapIdx = [](int x, int y) -> size_t {
        int wx = ((x % int(NOISE_SIZE)) + int(NOISE_SIZE)) % int(NOISE_SIZE);
        int wy = ((y % int(NOISE_SIZE)) + int(NOISE_SIZE)) % int(NOISE_SIZE);
        return size_t(wy) * NOISE_SIZE + size_t(wx);
    };

    // Separable 5-tap Gaussian weights
    constexpr float kW[5] = { 0.06136f, 0.24477f, 0.38774f, 0.24477f, 0.06136f };

    for (uint32_t ch = 0; ch < 4; ++ch) {
        uint32_t seed = 9100u + ch * 1337u;
        for (uint32_t y = 0; y < NOISE_SIZE; ++y) {
            for (uint32_t x = 0; x < NOISE_SIZE; ++x) {
                // Seed with Interleaved Gradient Noise + hash perturbation for crisp initial high-freq energy
                float ign = fractf(52.9829189f * fractf(0.06711056f * float(x + ch * 19u) +
                                                        0.00583715f * float(y + ch * 37u)));
                float rnd = hash2D01(int(x), int(y), seed);
                field[size_t(y) * NOISE_SIZE + x] = 0.45f * ign + 0.55f * rnd;
            }
        }

        // 3 toroidal high-pass + rank-histogram equalization passes push energy cleanly to high frequencies
        for (int iter = 0; iter < 3; ++iter) {
            // Horizontal blur
            for (int y = 0; y < int(NOISE_SIZE); ++y) {
                for (int x = 0; x < int(NOISE_SIZE); ++x) {
                    float s = 0.0f;
                    for (int k = -2; k <= 2; ++k) {
                        s += kW[k + 2] * field[wrapIdx(x + k, y)];
                    }
                    blur[size_t(y) * NOISE_SIZE + size_t(x)] = s;
                }
            }
            // Vertical blur + subtract low-frequency energy
            for (int y = 0; y < int(NOISE_SIZE); ++y) {
                for (int x = 0; x < int(NOISE_SIZE); ++x) {
                    float s = 0.0f;
                    for (int k = -2; k <= 2; ++k) {
                        s += kW[k + 2] * blur[wrapIdx(x, y + k)];
                    }
                    size_t idx = size_t(y) * NOISE_SIZE + size_t(x);
                    field[idx] = field[idx] - s;
                }
            }
            // Rank-equalize back to uniform [0, 1) distribution
            for (size_t i = 0; i < N; ++i) order[i] = uint32_t(i);
            std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
                return field[a] < field[b];
            });
            const float invN = 1.0f / float(N);
            for (size_t rank = 0; rank < N; ++rank) {
                field[order[rank]] = (float(rank) + 0.5f) * invN;
            }
        }

        for (size_t i = 0; i < N; ++i) {
            tex.rgba[i * 4 + ch] = toByte(field[i]);
        }
    }

    return tex;
}

} // namespace

ProceduralTextureSet TextureGenerator::generateAll() {
    ProceduralTextureSet out;

    out.albedoAtlas.width  = ATLAS_SIZE;
    out.albedoAtlas.height = ATLAS_SIZE;
    out.albedoAtlas.rgba.resize(size_t(ATLAS_SIZE) * ATLAS_SIZE * 4, 255);

    out.normalAtlas.width  = ATLAS_SIZE;
    out.normalAtlas.height = ATLAS_SIZE;
    out.normalAtlas.rgba.resize(size_t(ATLAS_SIZE) * ATLAS_SIZE * 4, 255);

    out.ormAtlas.width  = ATLAS_SIZE;
    out.ormAtlas.height = ATLAS_SIZE;
    out.ormAtlas.rgba.resize(size_t(ATLAS_SIZE) * ATLAS_SIZE * 4, 255);

    // Tile (0,0): Asphalt road surface
    TileBuffers asphalt = generateAsphaltTile();
    blitTileToAtlas(asphalt, 0, 0, 2.2f, out.albedoAtlas, out.normalAtlas, out.ormAtlas);

    // Tile (1,0): Urban concrete & sidewalk paving slabs
    TileBuffers concrete = generateConcreteTile();
    blitTileToAtlas(concrete, 1, 0, 2.6f, out.albedoAtlas, out.normalAtlas, out.ormAtlas);

    // Tile (0,1): Architectural skyscraper curtain-wall facade
    TileBuffers facade = generateFacadeTile();
    blitTileToAtlas(facade, 0, 1, 2.8f, out.albedoAtlas, out.normalAtlas, out.ormAtlas);

    // Tile (1,1): Weathered brick / timber / architectural detail
    TileBuffers brickWood = generateBrickWoodDetailTile();
    blitTileToAtlas(brickWood, 1, 1, 2.8f, out.albedoAtlas, out.normalAtlas, out.ormAtlas);

    // 128x128 RGBA Blue Noise
    out.blueNoise = generateBlueNoiseTexture();

    return out;
}

} // namespace gtip
