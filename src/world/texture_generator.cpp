// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "texture_generator.h"
#include "../core/math.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace gtip {

namespace {

constexpr uint32_t LAYER_SIZE = 1024;
constexpr uint32_t CUBE_SIZE  = 512;
constexpr uint32_t NOISE_SIZE = 128;

inline uint8_t toByte(float v) {
    return static_cast<uint8_t>(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

inline uint32_t fastHash2D(int x, int y, uint32_t seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u
               + static_cast<uint32_t>(y) * 668265263u
               + seed * 1442695041u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return h;
}

inline float fastHash01(int x, int y, uint32_t seed) {
    return static_cast<float>(fastHash2D(x, y, seed) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

// Fast power-of-two seamlessly periodic value noise over [0, 1)^2
inline float periodicNoisePow2(float u, float v, int periodPow2, uint32_t seed) {
    const int mask = periodPow2 - 1;
    float x = u * float(periodPow2);
    float y = v * float(periodPow2);
    int ix = static_cast<int>(x);
    int iy = static_cast<int>(y);
    if (x < 0.0f && float(ix) != x) --ix;
    if (y < 0.0f && float(iy) != y) --iy;
    float fx = x - float(ix);
    float fy = y - float(iy);
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);

    int x0 = ix & mask;
    int x1 = (ix + 1) & mask;
    int y0 = iy & mask;
    int y1 = (iy + 1) & mask;

    float a = fastHash01(x0, y0, seed);
    float b = fastHash01(x1, y0, seed);
    float c = fastHash01(x0, y1, seed);
    float d = fastHash01(x1, y1, seed);
    return lerpf(lerpf(a, b, ux), lerpf(c, d, ux), uy);
}

inline float periodicFbmPow2(float u, float v, int basePeriodPow2, int octaves, uint32_t seed) {
    float sum = 0.0f;
    float amp = 0.5f;
    float norm = 0.0f;
    int period = basePeriodPow2;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * periodicNoisePow2(u, v, period, seed + static_cast<uint32_t>(i) * 131u);
        norm += amp;
        amp *= 0.5f;
        period <<= 1;
    }
    return sum / norm;
}

inline void initTexture(ProceduralTexture& tex, uint32_t w, uint32_t h) {
    tex.width = w;
    tex.height = h;
    tex.rgba.resize(size_t(w) * size_t(h) * 4u, 255);
}

// Computes seamless periodic Sobel tangent-space normal map from a 1024x1024 heightfield
void computeNormalMapFromHeight(const std::vector<float>& height, uint32_t size,
                                float strength, ProceduralTexture& outNormal) {
    initTexture(outNormal, size, size);
    const uint32_t mask = size - 1u;

    for (uint32_t y = 0; y < size; ++y) {
        uint32_t ym1 = (y - 1u) & mask;
        uint32_t yp1 = (y + 1u) & mask;
        const float* rowT = &height[size_t(ym1) * size];
        const float* rowM = &height[size_t(y)   * size];
        const float* rowB = &height[size_t(yp1) * size];
        uint8_t* dstRow = &outNormal.rgba[size_t(y) * size * 4u];

        for (uint32_t x = 0; x < size; ++x) {
            uint32_t xm1 = (x - 1u) & mask;
            uint32_t xp1 = (x + 1u) & mask;

            float dx = (rowT[xp1] + 2.0f * rowM[xp1] + rowB[xp1]) -
                       (rowT[xm1] + 2.0f * rowM[xm1] + rowB[xm1]);
            float dy = (rowB[xm1] + 2.0f * rowB[x]   + rowB[xp1]) -
                       (rowT[xm1] + 2.0f * rowT[x]   + rowT[xp1]);

            float nx = -dx * strength;
            float ny = -dy * strength;
            float invLen = 1.0f / std::sqrt(nx * nx + ny * ny + 1.0f);
            nx *= invLen;
            ny *= invLen;
            float nz = invLen;

            size_t o = size_t(x) * 4u;
            dstRow[o + 0] = toByte(nx * 0.5f + 0.5f);
            dstRow[o + 1] = toByte(ny * 0.5f + 0.5f);
            dstRow[o + 2] = toByte(nz * 0.5f + 0.5f);
            dstRow[o + 3] = 255;
        }
    }
}

// ============================================================================
// Layer 0: High-Res Urban Asphalt (1024x1024)
// Aggregate speckle, tar-sealed cracks, tire wear, double-yellow & white lines
// ============================================================================
void generateLayerAsphalt(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            float macro   = periodicFbmPow2(u, v, 8, 3, 101);
            float medium  = periodicFbmPow2(u, v, 32, 3, 202);
            float grit    = periodicNoisePow2(u, v, 256, 303);
            float sparkle = fastHash01(int(x), int(y), 404);

            // Sinuous repaired tar cracks (dark smooth tar seams!)
            float warp = (macro - 0.5f) * 0.14f;
            float crackF = std::abs(periodicFbmPow2(u + warp, v - warp, 8, 3, 505) - 0.5f);
            float tarSeam = 1.0f - smoothstep(0.004f, 0.015f, crackF);
            float deepCrack = 1.0f - smoothstep(0.001f, 0.005f, crackF);

            // Subtle damp / rubberized tire wear bands along lanes
            auto gauss = [](float d, float w) { float q = d / w; return std::exp(-q * q); };
            float wear = clampf(gauss(u - 0.18f, 0.045f) + gauss(u - 0.33f, 0.045f) +
                                gauss(u - 0.67f, 0.045f) + gauss(u - 0.82f, 0.045f), 0.0f, 1.0f);

            float tone = 0.245f + (macro - 0.5f) * 0.070f + (medium - 0.5f) * 0.055f + (grit - 0.5f) * 0.065f;
            if (sparkle > 0.90f) tone += 0.075f;
            else if (sparkle < 0.08f) tone -= 0.035f;

            tone *= (1.0f - 0.14f * wear);
            tone = lerpf(tone, 0.135f, tarSeam * 0.85f);

            float r = tone * 0.98f;
            float g = tone * 1.00f;
            float b = tone * 1.05f;

            // Realistic rough-vs-damp specular & glossy tar seam variation
            float dampPatch = smoothstep(0.58f, 0.82f, macro);
            float rough = 0.84f - 0.16f * wear - 0.20f * dampPatch + (grit - 0.5f) * 0.10f;
            rough = lerpf(rough, 0.24f, tarSeam);
            float ao = 0.95f - 0.09f * grit - 0.25f * deepCrack;
            float h = 0.50f + (medium - 0.5f) * 0.14f + (grit - 0.5f) * 0.24f + (sparkle - 0.5f) * 0.10f
                    - 0.22f * deepCrack + 0.05f * (tarSeam - deepCrack);

            // Crisp road paint with realistic micro-chipping over aggregate
            float paintWear = smoothstep(0.20f, 0.56f, medium * 0.65f + grit * 0.35f);
            float yellowL = 1.0f - smoothstep(0.0055f, 0.0080f, std::abs(u - 0.486f));
            float yellowR = 1.0f - smoothstep(0.0055f, 0.0080f, std::abs(u - 0.514f));
            float yellowMask = clampf(yellowL + yellowR, 0.0f, 1.0f) * (0.72f + 0.28f * paintWear);

            float edgeL = 1.0f - smoothstep(0.006f, 0.009f, std::abs(u - 0.052f));
            float edgeR = 1.0f - smoothstep(0.006f, 0.009f, std::abs(u - 0.948f));
            float whiteMask = clampf(edgeL + edgeR, 0.0f, 1.0f) * (0.74f + 0.26f * paintWear);

            if (yellowMask > 0.001f) {
                r = lerpf(r, 0.92f, yellowMask);
                g = lerpf(g, 0.74f, yellowMask);
                b = lerpf(b, 0.20f, yellowMask);
                rough = lerpf(rough, 0.52f, yellowMask);
                h += 0.025f * yellowMask;
            }
            if (whiteMask > 0.001f) {
                r = lerpf(r, 0.88f, whiteMask);
                g = lerpf(g, 0.88f, whiteMask);
                b = lerpf(b, 0.85f, whiteMask);
                rough = lerpf(rough, 0.54f, whiteMask);
                h += 0.025f * whiteMask;
            }

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(clampf(ao, 0.35f, 1.0f));
            orm.rgba[idx + 1] = toByte(clampf(rough, 0.22f, 0.96f));
            orm.rgba[idx + 2] = 0;
            orm.rgba[idx + 3] = 0; // WindowMask = 0

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 2.2f, nrm);
}

// ============================================================================
// Layer 1: Concrete / Granite Sidewalk Paving Slabs (1024x1024)
// 4x4 beveled paving slabs, mortar seams, micro-pitting, edge grime
// ============================================================================
void generateLayerConcrete(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);
    constexpr int SLABS = 4;

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            float su = u * float(SLABS);
            float sv = v * float(SLABS);
            int cx = static_cast<int>(su) & (SLABS - 1);
            int cy = static_cast<int>(sv) & (SLABS - 1);
            float fu = su - std::floor(su);
            float fv = sv - std::floor(sv);

            float dEdge = std::min(std::min(fu, 1.0f - fu), std::min(fv, 1.0f - fv));
            float seam  = 1.0f - smoothstep(0.008f, 0.018f, dEdge);
            float bevel = smoothstep(0.015f, 0.042f, dEdge);
            float grime = (1.0f - smoothstep(0.014f, 0.14f, dEdge));

            float slabRand = fastHash01(cx, cy, 701);
            float macro = periodicFbmPow2(u, v, 8, 3, 711);
            float fine  = periodicNoisePow2(u, v, 128, 722);
            float pit   = fastHash01(int(x), int(y), 733);
            float pitHole = (pit < 0.025f) ? 1.0f : 0.0f;

            float base = 0.60f + (slabRand - 0.5f) * 0.075f + (macro - 0.5f) * 0.085f + (fine - 0.5f) * 0.045f;
            base *= (1.0f - 0.12f * grime * (0.4f + 0.6f * macro));
            base *= (1.0f - 0.44f * seam);
            base *= (1.0f - 0.16f * pitHole);

            float r = base * 1.01f;
            float g = base * 0.99f;
            float b = base * 0.96f;

            float ao = clampf(0.95f - 0.46f * seam - 0.12f * grime - 0.12f * pitHole, 0.35f, 1.0f);
            float rough = clampf(0.76f + (fine - 0.5f) * 0.14f + 0.16f * seam - (macro - 0.5f) * 0.10f, 0.52f, 0.96f);
            float h = 0.56f * bevel + 0.10f * (1.0f - seam) + (fine - 0.5f) * 0.08f + (macro - 0.5f) * 0.05f - 0.16f * pitHole;

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = 0;
            orm.rgba[idx + 3] = 0;

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 2.4f, nrm);
}

// ============================================================================
// Layer 2: Modern Skyscraper Glass Curtain Wall (1024x1024)
// 4x4 office window bays, brushed aluminum mullions, spandrels, ORM.a = 255 on glass!
// ============================================================================
void generateLayerGlassCurtainWall(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);
    constexpr int BAYS = 4;

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            float bu = u * float(BAYS);
            float bv = v * float(BAYS);
            int bx = static_cast<int>(bu) & (BAYS - 1);
            int by = static_cast<int>(bv) & (BAYS - 1);
            float fu = bu - std::floor(bu);
            float fv = bv - std::floor(bv);

            // Brushed aluminum vertical mullions (left/right edges) & concrete/metal spandrel band (top/bottom)
            bool isVertMullion = (fu < 0.065f || fu > 0.935f);
            bool isSpandrel    = (fv < 0.145f || fv > 0.915f);
            bool isThinTransom = (std::abs(fv - 0.52f) < 0.016f); // Subtle mid-window aluminum bar
            bool isGlass       = (!isVertMullion && !isSpandrel && !isThinTransom);

            float brushed = periodicNoisePow2(u * 0.5f, v * 4.0f, 64, 901);
            float cellVar = fastHash01(bx, by, 911);

            float r, g, b, ao, rough, metal, winMask, h;

            if (isGlass) {
                // Crystal-clean architectural tinted glass pane -> ORM.a = 1.0 (255) for Interior Mapping!
                float edgeAO = smoothstep(0.065f, 0.12f, fu) * smoothstep(0.065f, 0.12f, 1.0f - fu)
                             * smoothstep(0.145f, 0.21f, fv) * smoothstep(0.085f, 0.14f, 1.0f - fv);
                // Subtle architectural blue-teal glass tint + slight top blind shadow
                float blindZone = (fv < 0.28f && cellVar > 0.45f) ? 0.78f : 1.0f;
                r = (0.28f + 0.05f * cellVar) * blindZone;
                g = (0.40f + 0.06f * cellVar) * blindZone;
                b = (0.50f + 0.07f * cellVar) * blindZone;
                ao = lerpf(0.74f, 1.00f, edgeAO);
                rough = 0.065f;
                metal = 0.16f;
                winMask = 1.0f;
                h = 0.22f; // Recessed glass behind mullions
            } else if (isSpandrel) {
                // Architectural structural spandrel beam between skyscraper stories
                float seamLine = (std::abs(fv - 0.07f) < 0.010f) ? 0.78f : 1.0f;
                float grain = periodicNoisePow2(u, v, 64, 922);
                float tone = (0.38f + 0.07f * grain) * seamLine;
                r = tone * 0.94f;
                g = tone * 0.98f;
                b = tone * 1.06f;
                ao = 0.86f * seamLine;
                rough = 0.44f;
                metal = 0.58f;
                winMask = 0.0f;
                h = 0.76f * seamLine;
            } else {
                // Brushed anodized aluminum vertical mullions & transoms
                float tone = 0.56f + (brushed - 0.5f) * 0.10f;
                r = tone * 0.95f;
                g = tone * 0.98f;
                b = tone * 1.04f;
                ao = 0.94f;
                rough = 0.26f;
                metal = 0.86f;
                winMask = 0.0f;
                h = 0.92f;
            }

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = toByte(metal);
            orm.rgba[idx + 3] = toByte(winMask);

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 2.8f, nrm);
}

// ============================================================================
// Layer 3: Multi-Tone Architectural Brick Facade + Inset Windows (1024x1024)
// Running-bond brick masonry, mortar relief, limestone sills, ORM.a = 255 on glass!
// ============================================================================
void generateLayerBrickFacade(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);

    constexpr int WIN_COLS = 4;
    constexpr int WIN_ROWS = 4;
    constexpr int BRICK_COLS = 16;
    constexpr int BRICK_ROWS = 32;

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            // Check 4x4 inset apartment/commercial window bay bounds
            float wu = u * float(WIN_COLS);
            float wv = v * float(WIN_ROWS);
            float fu = wu - std::floor(wu);
            float fv = wv - std::floor(wv);

            bool inOpening = (fu > 0.20f && fu < 0.80f && fv > 0.16f && fv < 0.80f);
            bool inSill    = (fu > 0.15f && fu < 0.85f && fv >= 0.80f && fv < 0.88f);
            bool inLintel  = (fu > 0.16f && fu < 0.84f && fv > 0.09f && fv <= 0.16f);

            float r, g, b, ao, rough, metal, winMask, h;

            if (inOpening) {
                bool frameOuter = (fu < 0.25f || fu > 0.75f || fv < 0.21f || fv > 0.75f);
                bool mullionH   = (std::abs(fv - 0.48f) < 0.022f);
                bool mullionV   = (std::abs(fu - 0.50f) < 0.018f);
                if (frameOuter || mullionH || mullionV) {
                    // Dark bronze/wood architectural window sash frame (sRGB-calibrated)
                    r = 0.27f; g = 0.25f; b = 0.24f;
                    ao = 0.82f;
                    rough = 0.42f;
                    metal = 0.22f;
                    winMask = 0.0f;
                    h = 0.45f;
                } else {
                    // Recessed glass pane -> ORM.a = 255 for Interior Mapping!
                    r = 0.34f; g = 0.42f; b = 0.48f;
                    ao = 0.90f;
                    rough = 0.09f;
                    metal = 0.10f;
                    winMask = 1.0f;
                    h = 0.16f;
                }
            } else if (inSill || inLintel) {
                // Carved warm limestone window sill & lintel trim
                float grain = periodicNoisePow2(u, v, 64, 1101);
                float tone = 0.76f + (grain - 0.5f) * 0.08f;
                r = tone * 1.02f; g = tone * 0.98f; b = tone * 0.90f;
                ao = 0.92f;
                rough = 0.72f;
                metal = 0.0f;
                winMask = 0.0f;
                h = 0.92f;
            } else {
                // Authentic running-bond brick courses with recessed mortar joints
                float byF = v * float(BRICK_ROWS);
                int bRow = static_cast<int>(byF);
                float rowShift = ((bRow & 1) != 0) ? 0.5f : 0.0f;
                float bxF = u * float(BRICK_COLS) + rowShift;
                int bCol = static_cast<int>(std::floor(bxF));

                float bfU = bxF - std::floor(bxF);
                float bfV = byF - std::floor(byF);
                float mortarU = 1.0f - smoothstep(0.032f, 0.056f, std::min(bfU, 1.0f - bfU));
                float mortarV = 1.0f - smoothstep(0.065f, 0.105f, std::min(bfV, 1.0f - bfV));
                float mortar = clampf(std::max(mortarU, mortarV), 0.0f, 1.0f);

                float bHash = fastHash01(bCol & (BRICK_COLS - 1), bRow & (BRICK_ROWS - 1), 1151);
                float tex   = periodicFbmPow2(u, v, 32, 3, 1163);
                float weather = periodicNoisePow2(u, v, 8, 1171);

                // Warm terracotta / heritage red-ochre / kiln-brown brick variation (sRGB-calibrated)
                float br = 0.62f + (bHash - 0.5f) * 0.20f + (tex - 0.5f) * 0.10f;
                float bg = 0.37f + (bHash - 0.5f) * 0.13f + (tex - 0.5f) * 0.07f;
                float bb = 0.29f + (bHash - 0.5f) * 0.10f + (tex - 0.5f) * 0.05f;
                float shade = 0.88f + 0.24f * weather;
                br *= shade; bg *= shade; bb *= shade;

                // Sandy light-gray mortar
                float mr = 0.66f + (tex - 0.5f) * 0.08f;
                float mg = 0.63f + (tex - 0.5f) * 0.08f;
                float mb = 0.58f + (tex - 0.5f) * 0.08f;

                r = lerpf(br, mr, mortar);
                g = lerpf(bg, mg, mortar);
                b = lerpf(bb, mb, mortar);
                ao = lerpf(0.95f - 0.08f * tex, 0.54f, mortar);
                rough = lerpf(0.80f + (tex - 0.5f) * 0.12f, 0.94f, mortar);
                metal = 0.0f;
                winMask = 0.0f;
                h = lerpf(0.78f + (tex - 0.5f) * 0.12f + (bHash - 0.5f) * 0.05f, 0.34f, mortar);
            }

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = toByte(metal);
            orm.rgba[idx + 3] = toByte(winMask);

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 3.0f, nrm);
}

// ============================================================================
// Layer 4: Polished Veined Marble Storefront + Brass Trim + Luxury Showcase Windows (1024x1024)
// Used by Banks & Jewelry Stores! ORM.a = 255 on large showcase glass panes!
// ============================================================================
void generateLayerMarbleStorefront(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            // 2 grand luxury showcase window bays horizontally (u in [0..0.5], [0.5..1.0]), tall window vertically (v in [0.18..0.82])
            float su = fractf(u * 2.0f);
            float sv = v;

            bool inGlassBox  = (su > 0.12f && su < 0.88f && sv > 0.16f && sv < 0.82f);
            bool inBrassRim  = (!inGlassBox) && (su > 0.085f && su < 0.915f && sv > 0.13f && sv < 0.85f);
            bool inBrassBand = (std::abs(sv - 0.07f) < 0.018f || std::abs(sv - 0.92f) < 0.018f);

            float r, g, b, ao, rough, metal, winMask, h;

            if (inGlassBox) {
                // Fine vertical brass showcase muntin bar at center of each large bay
                bool thinBrass = (std::abs(su - 0.50f) < 0.012f || std::abs(sv - 0.34f) < 0.010f);
                if (thinBrass) {
                    r = 0.86f; g = 0.70f; b = 0.32f;
                    ao = 0.94f; rough = 0.22f; metal = 0.92f; winMask = 0.0f; h = 0.65f;
                } else {
                    // Crystal clear boutique/bank showcase glass -> ORM.a = 255 for Interior Mapping!
                    r = 0.36f; g = 0.44f; b = 0.48f;
                    ao = 0.96f; rough = 0.05f; metal = 0.12f; winMask = 1.0f; h = 0.18f;
                }
            } else if (inBrassRim || inBrassBand) {
                // Brushed architectural gold/brass trim molding
                float br = periodicNoisePow2(u * 4.0f, v * 0.5f, 64, 1401);
                r = 0.88f + (br - 0.5f) * 0.06f;
                g = 0.72f + (br - 0.5f) * 0.05f;
                b = 0.34f + (br - 0.5f) * 0.04f;
                ao = 0.94f;
                rough = 0.24f;
                metal = 0.90f;
                winMask = 0.0f;
                h = 0.88f;
            } else {
                // Polished veined travertine / Carrara marble ashlar stone blocks!
                float bx = u * 4.0f;
                float by = v * 8.0f;
                float bfu = bx - std::floor(bx);
                float bfv = by - std::floor(by);
                float joint = 1.0f - smoothstep(0.012f, 0.025f, std::min(std::min(bfu, 1.0f - bfu), std::min(bfv, 1.0f - bfv)));

                float warp = periodicFbmPow2(u, v, 8, 3, 1421);
                float veinWave = std::sin((u * 3.0f + v * 2.0f + warp * 1.45f) * TWO_PI);
                float vein = std::pow(clampf(1.0f - std::abs(veinWave), 0.0f, 1.0f), 6.0f);
                float blockVar = fastHash01(int(bx) & 3, int(by) & 7, 1433);

                float baseR = 0.90f + (blockVar - 0.5f) * 0.06f;
                float baseG = 0.87f + (blockVar - 0.5f) * 0.06f;
                float baseB = 0.82f + (blockVar - 0.5f) * 0.05f;

                // Subtle warm taupe-gray marble veining
                r = lerpf(baseR, 0.56f, vein * 0.45f) * (1.0f - 0.26f * joint);
                g = lerpf(baseG, 0.54f, vein * 0.45f) * (1.0f - 0.26f * joint);
                b = lerpf(baseB, 0.52f, vein * 0.45f) * (1.0f - 0.26f * joint);
                ao = lerpf(0.96f, 0.62f, joint);
                rough = lerpf(0.26f + 0.12f * vein, 0.72f, joint);
                metal = 0.02f;
                winMask = 0.0f;
                h = lerpf(0.76f - 0.04f * vein, 0.42f, joint);
            }

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = toByte(metal);
            orm.rgba[idx + 3] = toByte(winMask);

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 2.5f, nrm);
}

// ============================================================================
// Layer 5: Weathered Harbor Timber Planks + Brushed Anodized Fastener Detail (1024x1024)
// ============================================================================
void generateLayerWoodMetal(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);
    constexpr int PLANKS = 8;

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            float pu = u * float(PLANKS);
            int pIdx = static_cast<int>(pu) & (PLANKS - 1);
            float fu = pu - std::floor(pu);

            float pHash = fastHash01(pIdx, 0, 1701);
            float vOff = pHash * 0.7f;
            float pv = fractf(v * 2.0f + vOff);

            float seamU = 1.0f - smoothstep(0.016f, 0.036f, std::min(fu, 1.0f - fu));
            float seamV = 1.0f - smoothstep(0.008f, 0.020f, std::min(pv, 1.0f - pv));
            float seam  = clampf(std::max(seamU, seamV), 0.0f, 1.0f);

            // Flowing longitudinal wood grain / brushed metallic streaks
            float warp = periodicFbmPow2(u * 2.0f, v * 0.5f, 8, 3, 1721);
            float rings = std::sin((fu * 3.5f + warp * 2.2f + pHash * 4.0f) * TWO_PI) * 0.5f + 0.5f;
            float fiber = periodicNoisePow2(u * 8.0f, v * 0.5f, 32, 1733);

            // Subtle steel fastener bolt heads near plank ends
            float boltD1 = std::hypot((fu - 0.25f) * 0.65f, (pv - 0.06f) * 2.2f);
            float boltD2 = std::hypot((fu - 0.75f) * 0.65f, (pv - 0.06f) * 2.2f);
            float bolt = 1.0f - smoothstep(0.026f, 0.040f, std::min(boltD1, boltD2));

            float base = 0.68f + (pHash - 0.5f) * 0.14f + (rings - 0.5f) * 0.14f + (fiber - 0.5f) * 0.08f;
            float r = base * 1.06f;
            float g = base * 0.96f;
            float b = base * 0.84f;

            r = lerpf(r, 0.44f, bolt * 0.85f) * (1.0f - 0.46f * seam);
            g = lerpf(g, 0.46f, bolt * 0.85f) * (1.0f - 0.46f * seam);
            b = lerpf(b, 0.49f, bolt * 0.85f) * (1.0f - 0.46f * seam);

            float ao = clampf(lerpf(0.95f - 0.10f * (1.0f - rings), 0.36f, seam), 0.30f, 1.0f);
            float rough = lerpf(clampf(0.68f + (fiber - 0.5f) * 0.18f, 0.45f, 0.92f), 0.30f, bolt);
            float metal = lerpf(0.05f, 0.88f, bolt);
            float h = lerpf(0.62f + (rings - 0.5f) * 0.14f + (fiber - 0.5f) * 0.10f + 0.18f * bolt, 0.18f, seam);

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = toByte(metal);
            orm.rgba[idx + 3] = 0;

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 2.4f, nrm);
}

// ============================================================================
// Layer 6: Lush Botanical Foliage & Grass Blade Detail (1024x1024)
// Multi-shade overlapping organic leaf/blade texture with rich normal & AO!
// ============================================================================
void generateLayerFoliage(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            float macro  = periodicFbmPow2(u, v, 8, 3, 2101);
            float mid    = periodicFbmPow2(u, v, 32, 3, 2113);
            float fine   = periodicNoisePow2(u, v, 128, 2129);
            // Directional overlapping botanical leaf/blade ridges at 2 crossed angles
            float leafA  = std::sin((u * 24.0f + v * 16.0f + mid * 2.4f) * TWO_PI) * 0.5f + 0.5f;
            float leafB  = std::sin((u * 16.0f - v * 24.0f + macro * 2.8f) * TWO_PI) * 0.5f + 0.5f;
            float canopy = std::max(leafA * 0.65f + fine * 0.35f, leafB * 0.65f + mid * 0.35f);

            // Natural sRGB-calibrated botanical foliage & grass tones (~0.25-0.45 sRGB -> ~0.05-0.17 linear)
            float r = lerpf(0.22f, 0.38f, canopy * 0.65f + macro * 0.35f);
            float g = lerpf(0.32f, 0.50f, canopy * 0.65f + macro * 0.35f);
            float b = lerpf(0.18f, 0.30f, canopy * 0.60f + fine * 0.40f);

            float ao = clampf(0.46f + 0.54f * canopy, 0.38f, 1.0f);
            float rough = clampf(0.76f - 0.16f * canopy + (fine - 0.5f) * 0.10f, 0.54f, 0.92f);
            float h = 0.25f + 0.55f * canopy + 0.20f * fine;

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(r);
            alb.rgba[idx + 1] = toByte(g);
            alb.rgba[idx + 2] = toByte(b);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = 0;
            orm.rgba[idx + 3] = 0;

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 2.2f, nrm);
}

// ============================================================================
// Layer 7: Fine Woven Textile / Denim & Automotive Metallic Micro-Flake (1024x1024)
// Bright neutral albedo so clothing, skin & glossy car paint tints stay pure!
// ============================================================================
void generateLayerFabricSkin(ProceduralTexture& alb, ProceduralTexture& nrm, ProceduralTexture& orm) {
    initTexture(alb, LAYER_SIZE, LAYER_SIZE);
    initTexture(orm, LAYER_SIZE, LAYER_SIZE);
    std::vector<float> height(size_t(LAYER_SIZE) * LAYER_SIZE, 0.5f);
    const float invS = 1.0f / float(LAYER_SIZE);

    for (uint32_t y = 0; y < LAYER_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < LAYER_SIZE; ++x) {
            float u = float(x) * invS;

            // Crisp diagonal twill fabric micro-weave + fine metallic micro-flake sparkle
            float warpT = std::sin(u * 128.0f * TWO_PI) * 0.5f + 0.5f;
            float weftT = std::sin((v * 128.0f + u * 32.0f) * TWO_PI) * 0.5f + 0.5f;
            float weave = 0.5f * (warpT + weftT);
            float softVar = periodicFbmPow2(u, v, 16, 2, 2501);
            float flake = fastHash01(int(x), int(y), 2521);

            // Bright neutral 0.90..1.00 albedo so skin, fabric & clearcoat car paint keep exact color
            float tone = 0.93f + (weave - 0.5f) * 0.06f + (softVar - 0.5f) * 0.05f;
            float ao = 0.92f + 0.08f * weave;
            float rough = clampf(0.68f + (1.0f - weave) * 0.14f + (flake - 0.5f) * 0.06f, 0.52f, 0.88f);
            float h = 0.50f + (weave - 0.5f) * 0.18f + (flake - 0.5f) * 0.12f;

            size_t idx = (size_t(y) * LAYER_SIZE + x) * 4u;
            alb.rgba[idx + 0] = toByte(tone);
            alb.rgba[idx + 1] = toByte(tone);
            alb.rgba[idx + 2] = toByte(tone);
            alb.rgba[idx + 3] = 255;

            orm.rgba[idx + 0] = toByte(ao);
            orm.rgba[idx + 1] = toByte(rough);
            orm.rgba[idx + 2] = 0;
            orm.rgba[idx + 3] = 0;

            height[size_t(y) * LAYER_SIZE + x] = h;
        }
    }
    computeNormalMapFromHeight(height, LAYER_SIZE, 1.35f, nrm);
}

// ============================================================================
// 6 Faces of 512x512 Furnished Modern Office / Lobby Interior Cubemap!
// Vulkan/OpenGL standard right-handed face convention (+X, -X, +Y, -Y, +Z, -Z):
//   Face 0 (+X): right wall  (y=0 top, y=511 bottom)
//   Face 1 (-X): left wall   (y=0 top, y=511 bottom)
//   Face 2 (+Y): ceiling     (acoustic grid + glowing recessed LED troffer panels!)
//   Face 3 (-Y): floor       (warm executive hardwood / carpet tiles + desk shadows!)
//   Face 4 (+Z): front wall  (plaster, bookshelves/luxury showcase, artwork, blinds)
//   Face 5 (-Z): back wall   (executive desk, glowing dual monitors, artwork, plant!)
// ============================================================================
inline void setCubePixel(ProceduralTexture& face, uint32_t x, uint32_t y, float r, float g, float b, float emissiveMask = 0.0f) {
    size_t idx = (size_t(y) * CUBE_SIZE + x) * 4u;
    face.rgba[idx + 0] = toByte(r);
    face.rgba[idx + 1] = toByte(g);
    face.rgba[idx + 2] = toByte(b);
    face.rgba[idx + 3] = toByte(emissiveMask);
}

void paintOfficeWallBase(float u, float v, float& r, float& g, float& b, int wallSeed) {
    // v=0 is ceiling (+Y), v=1 is floor (-Y)
    float plaster = periodicFbmPow2(u, v, 8, 2, static_cast<uint32_t>(3100 + wallSeed * 37));
    // Soft warm gradient lit from ceiling LED troffers down toward floor
    float lightFalloff = lerpf(1.06f, 0.72f, smoothstep(0.08f, 0.95f, v));
    // Subtle corner AO darkening near u=0 and u=1
    float cornerAO = smoothstep(0.0f, 0.14f, u) * smoothstep(0.0f, 0.14f, 1.0f - u);
    float shade = lightFalloff * lerpf(0.74f, 1.0f, cornerAO);

    // Warm modern gallery/office architectural plaster
    r = (0.74f + (plaster - 0.5f) * 0.05f) * shade;
    g = (0.71f + (plaster - 0.5f) * 0.05f) * shade;
    b = (0.65f + (plaster - 0.5f) * 0.04f) * shade;

    // Crown molding at top (v < 0.045) & dark walnut wood baseboard at bottom (v > 0.935)
    if (v < 0.042f) {
        r = 0.86f * shade; g = 0.85f * shade; b = 0.82f * shade;
    } else if (v > 0.935f) {
        r = 0.24f * shade; g = 0.17f * shade; b = 0.12f * shade;
    }

    // Subtle vertical architectural Venetian blind edge silhouettes on far left/right sides
    if (u < 0.065f || u > 0.935f) {
        float slat = std::sin(v * 38.0f * TWO_PI) * 0.5f + 0.5f;
        r *= lerpf(0.76f, 0.96f, slat);
        g *= lerpf(0.76f, 0.96f, slat);
        b *= lerpf(0.78f, 0.98f, slat);
    }
}

// Helper: Generate 4 distinct 512x512x6 interior cubemaps (24 faces total for samplerCubeArray):
//   Theme 0: Executive Corner Office
//   Theme 1: Modern Tech & Conference Suite
//   Theme 2: Warm Residential Loft / Apartment
//   Theme 3: Luxury Bank & Jewelry Showcase Lobby
void generateInteriorCubemapTheme(ProceduralTexture* faces, int theme) {
    const float invS = 1.0f / float(CUBE_SIZE);
    for (int f = 0; f < 6; ++f) {
        initTexture(faces[f], CUBE_SIZE, CUBE_SIZE);
    }

    if (theme == 0) {
        // ---- THEME 0: Executive Corner Office ----
        // Face 2 (+Y): Acoustic Ceiling Grid + 4 Glowing LED Troffers
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float gu = fractf(u * 6.0f), gv = fractf(v * 6.0f);
                float gridBar = 1.0f - smoothstep(0.025f, 0.055f, std::min(std::min(gu, 1.0f - gu), std::min(gv, 1.0f - gv)));
                float grain = periodicNoisePow2(u, v, 64, 3201);
                float r = (0.76f + (grain - 0.5f) * 0.06f) * (1.0f - 0.28f * gridBar);
                float g = (0.75f + (grain - 0.5f) * 0.06f) * (1.0f - 0.28f * gridBar);
                float b = (0.72f + (grain - 0.5f) * 0.05f) * (1.0f - 0.28f * gridBar);
                float glow = 0.0f;
                float fixtureMask = 0.0f;
                for (float lx : {0.28f, 0.72f}) {
                    for (float ly : {0.28f, 0.72f}) {
                        float dx = std::abs(u - lx), dy = std::abs(v - ly);
                        if (dx < 0.115f && dy < 0.085f) {
                            glow = 1.0f;
                            fixtureMask = 1.0f;
                        } else {
                            float dist = std::hypot(std::max(0.0f, dx - 0.115f), std::max(0.0f, dy - 0.085f));
                            glow = std::max(glow, std::exp(-dist * 14.0f) * 0.52f);
                        }
                    }
                }
                setCubePixel(faces[2], x, y, lerpf(r, 1.00f, glow), lerpf(g, 0.97f, glow), lerpf(b, 0.89f, glow), fixtureMask);
            }
        }
        // Face 3 (-Y): Warm Oak Hardwood + Slate Rug
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float pu = fractf(u * 12.0f), pv = fractf(v * 3.0f + float(int(u * 12.0f) & 1) * 0.5f);
                float seam = 1.0f - smoothstep(0.02f, 0.05f, std::min(std::min(pu, 1.0f - pu), std::min(pv, 1.0f - pv)));
                float grain = periodicNoisePow2(u * 8.0f, v * 2.0f, 32, 3301);
                float r = (0.44f + (grain - 0.5f) * 0.08f) * (1.0f - 0.30f * seam);
                float g = (0.31f + (grain - 0.5f) * 0.06f) * (1.0f - 0.30f * seam);
                float b = (0.20f + (grain - 0.5f) * 0.04f) * (1.0f - 0.30f * seam);
                if (u > 0.18f && u < 0.82f && v > 0.18f && v < 0.82f) {
                    float weave = periodicNoisePow2(u, v, 128, 3317);
                    bool border = (u < 0.21f || u > 0.79f || v < 0.21f || v > 0.79f);
                    r = border ? 0.32f : (0.24f + (weave - 0.5f) * 0.05f);
                    g = border ? 0.34f : (0.28f + (weave - 0.5f) * 0.05f);
                    b = border ? 0.38f : (0.34f + (weave - 0.5f) * 0.05f);
                }
                float edgeAO = smoothstep(0.0f, 0.16f, u) * smoothstep(0.0f, 0.16f, 1.0f - u)
                             * smoothstep(0.0f, 0.16f, v) * smoothstep(0.0f, 0.16f, 1.0f - v);
                float deskShadow = (u > 0.22f && u < 0.76f && v > 0.70f) ? 0.62f : 1.0f;
                float sh = lerpf(0.55f, 1.0f, edgeAO) * deskShadow;
                setCubePixel(faces[3], x, y, r * sh, g * sh, b * sh);
            }
        }
        // Face 5 (-Z): Executive Desk, Dual Monitors, Painting, Desk Lamp, Ficus
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float r, g, b;
                float fixtureMask = 0.0f;
                paintOfficeWallBase(u, v, r, g, b, 5);
                float lampPool = std::exp(-std::hypot((u - 0.28f) * 1.1f, (v - 0.54f) * 1.3f) * 5.2f) * 0.35f;
                r += lampPool * 1.0f; g += lampPool * 0.78f; b += lampPool * 0.42f;
                if (u > 0.29f && u < 0.71f && v > 0.16f && v < 0.47f) {
                    bool frame = (u < 0.31f || u > 0.69f || v < 0.18f || v > 0.45f);
                    if (frame) { r = 0.20f; g = 0.16f; b = 0.12f; }
                    else {
                        float pu = (u - 0.31f) / 0.38f, pv = (v - 0.18f) / 0.27f;
                        r = lerpf(0.24f, 0.94f, pv); g = lerpf(0.42f, 0.58f, pv); b = lerpf(0.74f, 0.32f, pv);
                        if (pv > 0.55f + 0.25f * std::sin(std::floor(pu * 11.0f) * 2.3f)) { r = 0.14f; g = 0.16f; b = 0.22f; }
                    }
                }
                if (u > 0.18f && u < 0.78f && v > 0.68f && v < 0.95f) {
                    if (v < 0.72f) { r = 0.42f; g = 0.28f; b = 0.18f; }
                    else if (u < 0.24f || u > 0.72f) { r = 0.26f; g = 0.18f; b = 0.12f; }
                    else if (v < 0.87f) { r = 0.20f; g = 0.14f; b = 0.10f; }
                    else { r *= 0.45f; g *= 0.45f; b *= 0.45f; }
                }
                for (float mx0 : {0.34f, 0.52f}) {
                    float mx1 = mx0 + 0.155f;
                    if (std::abs(u - (mx0 + 0.077f)) < 0.015f && v >= 0.64f && v <= 0.685f) { r = 0.22f; g = 0.24f; b = 0.27f; }
                    if (u > mx0 && u < mx1 && v > 0.525f && v < 0.645f) {
                        bool bezel = (u < mx0 + 0.008f || u > mx1 - 0.008f || v < 0.533f || v > 0.637f);
                        if (bezel) { r = 0.12f; g = 0.13f; b = 0.15f; }
                        else {
                            float su = (u - mx0) / 0.155f, sv = (v - 0.525f) / 0.12f;
                            float line = (std::sin(sv * 24.0f) > 0.2f && su > 0.15f && su < 0.85f) ? 1.0f : 0.0f;
                            r = lerpf(0.20f, 0.55f, line); g = lerpf(0.62f, 0.90f, line); b = lerpf(0.95f, 1.00f, line);
                            fixtureMask = 1.0f;
                        }
                    }
                }
                if (u > 0.21f && u < 0.30f && v > 0.55f && v < 0.61f) { r = 1.00f; g = 0.88f; b = 0.52f; fixtureMask = 1.0f; }
                else if (std::abs(u - 0.255f) < 0.008f && v >= 0.61f && v < 0.685f) { r = 0.72f; g = 0.58f; b = 0.26f; }
                if (u > 0.83f && u < 0.91f && v > 0.78f && v < 0.94f) { r = 0.76f; g = 0.74f; b = 0.70f; fixtureMask = 0.0f; }
                else {
                    float pd = std::hypot((u - 0.87f) * 1.4f, (v - 0.62f) * 0.85f);
                    float leafN = periodicNoisePow2(u * 4.0f, v * 4.0f, 16, 3401);
                    if (pd < 0.105f + (leafN - 0.5f) * 0.035f) { r = 0.16f + 0.12f * leafN; g = 0.40f + 0.24f * leafN; b = 0.14f + 0.08f * leafN; fixtureMask = 0.0f; }
                }
                setCubePixel(faces[5], x, y, r, g, b, fixtureMask);
            }
        }
        // Face 0 (+X): Bookcase + Sofa
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float r, g, b;
                paintOfficeWallBase(u, v, r, g, b, 0);
                if (u > 0.14f && u < 0.52f && v > 0.18f && v < 0.94f) {
                    float su = (u - 0.14f) / 0.38f, sv = (v - 0.18f) / 0.76f;
                    float shelfPos = fractf(sv * 5.0f);
                    if (su < 0.05f || su > 0.95f || sv < 0.03f || sv > 0.96f || shelfPos > 0.88f) { r = 0.34f; g = 0.22f; b = 0.14f; }
                    else {
                        int bookId = int(su * 16.0f), shelfId = int(sv * 5.0f);
                        float bh = fastHash01(bookId, shelfId, 3501);
                        if (shelfPos > 0.18f + bh * 0.26f && bh > 0.14f) {
                            float hue = fastHash01(bookId + 13, shelfId + 7, 3511);
                            if (hue < 0.25f) { r = 0.68f; g = 0.20f; b = 0.18f; }
                            else if (hue < 0.50f) { r = 0.18f; g = 0.34f; b = 0.56f; }
                            else if (hue < 0.75f) { r = 0.76f; g = 0.64f; b = 0.34f; }
                            else { r = 0.24f; g = 0.44f; b = 0.30f; }
                        } else { r = 0.18f; g = 0.13f; b = 0.10f; }
                    }
                }
                if (u > 0.58f && u < 0.90f && v > 0.66f && v < 0.94f) {
                    if (v < 0.80f) { r = 0.24f; g = 0.28f; b = 0.34f; }
                    else if (v < 0.89f) { r = 0.28f; g = 0.32f; b = 0.38f; }
                    else { r = 0.16f; g = 0.12f; b = 0.09f; }
                }
                setCubePixel(faces[0], x, y, r, g, b);
            }
        }
        // Face 1 (-X): Whiteboard + Cabinets
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float r, g, b;
                paintOfficeWallBase(u, v, r, g, b, 1);
                if (u > 0.18f && u < 0.76f && v > 0.20f && v < 0.58f) {
                    if (u < 0.195f || u > 0.745f || v < 0.215f || v > 0.565f) { r = 0.56f; g = 0.58f; b = 0.62f; }
                    else {
                        r = 0.93f; g = 0.94f; b = 0.95f;
                        if (u > 0.24f && u < 0.31f && v > 0.26f && v < 0.34f) { r = 0.98f; g = 0.84f; b = 0.28f; }
                        if (u > 0.33f && u < 0.40f && v > 0.27f && v < 0.35f) { r = 0.40f; g = 0.82f; b = 0.96f; }
                        if (u > 0.48f && u < 0.70f && std::abs(v - (0.48f - (u - 0.48f) * 0.75f)) < 0.010f) { r = 0.86f; g = 0.22f; b = 0.22f; }
                    }
                }
                if (u > 0.18f && u < 0.82f && v > 0.68f && v < 0.94f) {
                    float dj = fractf((u - 0.18f) / 0.16f);
                    bool seam = (dj < 0.04f || dj > 0.96f || std::abs(v - 0.81f) < 0.012f);
                    r = seam ? 0.22f : 0.46f; g = seam ? 0.23f : 0.48f; b = seam ? 0.25f : 0.51f;
                }
                setCubePixel(faces[1], x, y, r, g, b);
            }
        }
        // Face 4 (+Z): Wood Slat Accent Wall & Credenza
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float r, g, b;
                paintOfficeWallBase(u, v, r, g, b, 4);
                float slat = std::sin(u * 44.0f * TWO_PI) * 0.5f + 0.5f;
                if (u > 0.12f && u < 0.88f && v > 0.12f && v < 0.93f) {
                    r = lerpf(0.28f, 0.46f, slat); g = lerpf(0.19f, 0.32f, slat); b = lerpf(0.12f, 0.22f, slat);
                }
                if (u > 0.34f && u < 0.66f && v > 0.24f && v < 0.58f) {
                    bool fr = (u < 0.36f || u > 0.64f || v < 0.26f || v > 0.56f);
                    r = fr ? 0.18f : 0.78f; g = fr ? 0.16f : 0.82f; b = fr ? 0.15f : 0.86f;
                }
                setCubePixel(faces[4], x, y, r, g, b);
            }
        }
        return;
    }

    if (theme == 1) {
        // ---- THEME 1: Modern Tech & Conference Suite (Cool Linear LEDs, Giant Presentation Screen, Glass Partitions) ----
        // Ceiling (+Y): Sleek dark-slate architectural baffles + 3 bright cool-white linear LED strip bars
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float baffle = 0.5f + 0.5f * std::sin(u * 28.0f * TWO_PI);
                float r = lerpf(0.32f, 0.44f, baffle), g = lerpf(0.35f, 0.48f, baffle), b = lerpf(0.40f, 0.54f, baffle);
                float glow = 0.0f;
                float fixtureMask = 0.0f;
                for (float ly : {0.24f, 0.50f, 0.76f}) {
                    float dy = std::abs(v - ly);
                    if (dy < 0.032f && u > 0.14f && u < 0.86f) {
                        glow = 1.0f;
                        fixtureMask = 1.0f;
                    } else if (u > 0.10f && u < 0.90f) {
                        glow = std::max(glow, std::exp(-dy * 22.0f) * 0.45f);
                    }
                }
                setCubePixel(faces[2], x, y, lerpf(r, 0.92f, glow), lerpf(g, 0.97f, glow), lerpf(b, 1.00f, glow), fixtureMask);
            }
        }
        // Floor (-Y): Cool charcoal carpet tiles + central conference table shadow
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float tx = fractf(u * 8.0f), ty = fractf(v * 8.0f);
                float seam = 1.0f - smoothstep(0.02f, 0.045f, std::min(std::min(tx, 1.0f - tx), std::min(ty, 1.0f - ty)));
                float checker = float((int(u * 8.0f) + int(v * 8.0f)) & 1);
                float base = lerpf(0.20f, 0.25f, checker) * (1.0f - 0.22f * seam);
                float tableSh = (u > 0.24f && u < 0.76f && v > 0.22f && v < 0.78f) ? 0.58f : 1.0f;
                setCubePixel(faces[3], x, y, base * 0.94f * tableSh, base * 0.98f * tableSh, base * 1.08f * tableSh);
            }
        }
        // Walls (0,1,4,5): Cool architectural gray walls + giant glowing wall dashboard screen + glass conference partition + server rack
        for (int faceIdx : {0, 1, 4, 5}) {
            for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
                float v = float(y) * invS;
                for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                    float u = float(x) * invS;
                    float lightFall = lerpf(0.95f, 0.62f, smoothstep(0.08f, 0.95f, v));
                    float cornerAO = smoothstep(0.0f, 0.14f, u) * smoothstep(0.0f, 0.14f, 1.0f - u);
                    float sh = lightFall * lerpf(0.70f, 1.0f, cornerAO);
                    float r = 0.62f * sh, g = 0.66f * sh, b = 0.72f * sh;
                    float fixtureMask = 0.0f;
                    if (v > 0.93f) { r = 0.16f * sh; g = 0.18f * sh; b = 0.22f * sh; }

                    if (faceIdx == 5 || faceIdx == 0) {
                        // Giant glowing widescreen TV / analytics display + conference table silhouette below
                        if (u > 0.18f && u < 0.82f && v > 0.20f && v < 0.58f) {
                            bool bz = (u < 0.195f || u > 0.805f || v < 0.215f || v > 0.565f);
                            if (bz) { r = 0.09f; g = 0.10f; b = 0.12f; }
                            else {
                                float su = (u - 0.195f) / 0.61f, sv = (v - 0.215f) / 0.35f;
                                r = 0.10f; g = 0.26f; b = 0.42f;
                                // Bar charts & telemetry lines
                                float barH = 0.25f + 0.55f * fastHash01(int(su * 12.0f), faceIdx, 4101);
                                if (sv > (1.0f - barH) && fractf(su * 12.0f) > 0.22f && fractf(su * 12.0f) < 0.78f) {
                                    r = 0.24f; g = 0.78f; b = 0.96f;
                                }
                                if (sv < 0.18f && su > 0.06f && su < 0.55f) { r = 0.82f; g = 0.92f; b = 1.0f; }
                                fixtureMask = 1.0f;
                            }
                        }
                        // Long oak/glass conference table + ergonomic chairs
                        if (u > 0.14f && u < 0.86f && v > 0.72f && v < 0.94f) {
                            r = (v < 0.76f) ? 0.50f : 0.22f;
                            g = (v < 0.76f) ? 0.44f : 0.24f;
                            b = (v < 0.76f) ? 0.36f : 0.28f;
                            fixtureMask = 0.0f;
                        }
                    } else {
                        // Frosted glass office partition with dark aluminum mullions + hallway glow behind
                        float panelU = fractf(u * 4.0f);
                        bool mullion = (panelU < 0.055f || panelU > 0.945f || v < 0.08f || (v > 0.48f && v < 0.51f));
                        if (mullion) { r = 0.16f * sh; g = 0.18f * sh; b = 0.20f * sh; }
                        else if (v > 0.10f && v < 0.90f) {
                            float frost = 0.5f + 0.5f * std::sin(v * 6.0f);
                            r = lerpf(0.42f, 0.62f, frost) * sh;
                            g = lerpf(0.50f, 0.70f, frost) * sh;
                            b = lerpf(0.58f, 0.78f, frost) * sh;
                        }
                    }
                    setCubePixel(faces[faceIdx], x, y, r, g, b, fixtureMask);
                }
            }
        }
        return;
    }

    if (theme == 2) {
        // ---- THEME 2: Warm Residential Loft / Apartment (Exposed Brick, Warm Pendant Light, Sofa, Floor Lamp, Kitchen) ----
        // Ceiling (+Y): Warm plaster ceiling with central warm tungsten pendant lamp glow
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float d = std::hypot(u - 0.5f, v - 0.5f);
                float lamp = smoothstep(0.16f, 0.07f, d);
                float halo = std::exp(-d * 4.2f) * 0.55f;
                float r = 0.56f + halo * 0.42f, g = 0.50f + halo * 0.34f, b = 0.42f + halo * 0.20f;
                float fixtureMask = smoothstep(0.15f, 0.09f, d);
                setCubePixel(faces[2], x, y, lerpf(r, 1.00f, lamp), lerpf(g, 0.90f, lamp), lerpf(b, 0.66f, lamp), fixtureMask);
            }
        }
        // Floor (-Y): Warm honey hardwood planks + cozy cream woven rug
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float pu = fractf(u * 10.0f);
                float seam = 1.0f - smoothstep(0.02f, 0.05f, std::min(pu, 1.0f - pu));
                float r = 0.52f * (1.0f - 0.25f * seam), g = 0.36f * (1.0f - 0.25f * seam), b = 0.22f * (1.0f - 0.25f * seam);
                if (u > 0.22f && u < 0.78f && v > 0.22f && v < 0.78f) {
                    r = 0.74f; g = 0.67f; b = 0.56f;
                }
                float edgeAO = smoothstep(0.0f, 0.18f, u) * smoothstep(0.0f, 0.18f, 1.0f - u)
                             * smoothstep(0.0f, 0.18f, v) * smoothstep(0.0f, 0.18f, 1.0f - v);
                float sh = lerpf(0.50f, 0.96f, edgeAO);
                setCubePixel(faces[3], x, y, r * sh, g * sh, b * sh);
            }
        }
        // Walls: Exposed loft brick on Face 5 & 0, warm apartment plaster + sofa/lamp/kitchen on Face 1 & 4
        for (int faceIdx : {0, 1, 4, 5}) {
            for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
                float v = float(y) * invS;
                for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                    float u = float(x) * invS;
                    float fall = lerpf(0.95f, 0.62f, smoothstep(0.10f, 0.95f, v));
                    float corner = smoothstep(0.0f, 0.14f, u) * smoothstep(0.0f, 0.14f, 1.0f - u);
                    float sh = fall * lerpf(0.68f, 1.0f, corner);
                    float r = 0.78f * sh, g = 0.71f * sh, b = 0.61f * sh;
                    float fixtureMask = 0.0f;

                    if (faceIdx == 5 || faceIdx == 0) {
                        // Warm exposed red-brown loft brick wall!
                        int row = int(v * 20.0f);
                        float bu = fractf(u * 10.0f + float(row & 1) * 0.5f);
                        float bv = fractf(v * 20.0f);
                        bool mortar = (bu < 0.06f || bv < 0.10f);
                        float bvH = fastHash01(int(u * 10.0f + float(row & 1) * 0.5f), row, 5201);
                        if (mortar) { r = 0.46f * sh; g = 0.42f * sh; b = 0.37f * sh; }
                        else { r = lerpf(0.48f, 0.64f, bvH) * sh; g = lerpf(0.24f, 0.34f, bvH) * sh; b = lerpf(0.18f, 0.25f, bvH) * sh; }
                        // Warm glowing floor lamp in corner (u=0.20, v=0.38..0.94)
                        float lGlow = std::exp(-std::hypot((u - 0.20f) * 1.4f, (v - 0.42f) * 1.2f) * 4.5f) * 0.45f;
                        r += lGlow * 1.0f; g += lGlow * 0.72f; b += lGlow * 0.32f;
                        if (u > 0.15f && u < 0.25f && v > 0.36f && v < 0.48f) { r = 1.0f; g = 0.88f; b = 0.54f; fixtureMask = 1.0f; }
                        else if (std::abs(u - 0.20f) < 0.008f && v >= 0.48f && v < 0.94f) { r = 0.22f; g = 0.18f; b = 0.14f; }
                        // Plush living-room sofa (u: 0.32..0.84, v: 0.64..0.94)
                        if (u > 0.32f && u < 0.84f && v > 0.64f && v < 0.94f) {
                            r = (v < 0.78f) ? 0.44f * sh : 0.38f * sh;
                            g = (v < 0.78f) ? 0.34f * sh : 0.28f * sh;
                            b = (v < 0.78f) ? 0.26f * sh : 0.22f * sh;
                            fixtureMask = 0.0f;
                        }
                    } else {
                        // Modern kitchen counter + upper wood cabinets + glowing under-cabinet strip!
                        if (u > 0.14f && u < 0.86f && v > 0.18f && v < 0.46f) {
                            float cu = fractf((u - 0.14f) / 0.18f);
                            bool seam = (cu < 0.04f || cu > 0.96f);
                            r = seam ? 0.20f : 0.56f * sh; g = seam ? 0.16f : 0.42f * sh; b = seam ? 0.12f : 0.28f * sh;
                        }
                        if (u > 0.14f && u < 0.86f && v >= 0.46f && v < 0.495f) {
                            r = 1.0f; g = 0.88f; b = 0.62f; // Warm under-cabinet LED strip
                            fixtureMask = 1.0f;
                        }
                        if (u > 0.14f && u < 0.86f && v > 0.66f && v < 0.94f) {
                            r = (v < 0.70f) ? 0.86f * sh : 0.32f * sh;
                            g = (v < 0.70f) ? 0.85f * sh : 0.34f * sh;
                            b = (v < 0.70f) ? 0.82f * sh : 0.36f * sh;
                            fixtureMask = 0.0f;
                        }
                    }
                    setCubePixel(faces[faceIdx], x, y, r, g, b, fixtureMask);
                }
            }
        }
        return;
    }

    // ---- THEME 3: Luxury Bank & Jewelry Showcase Lobby (Coffered Chandelier Ceiling, Marble Floor, Gold Display Vitrines) ----
    // Ceiling (+Y): Coffered plaster & brass ceiling with radiant central chandelier glow
    for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
            float u = float(x) * invS;
            float cu = fractf(u * 3.0f), cv = fractf(v * 3.0f);
            float beam = 1.0f - smoothstep(0.06f, 0.10f, std::min(std::min(cu, 1.0f - cu), std::min(cv, 1.0f - cv)));
            float d = std::hypot(u - 0.5f, v - 0.5f);
            float chand = smoothstep(0.20f, 0.08f, d);
            float halo = std::exp(-d * 3.8f) * 0.45f;
            float r = lerpf(0.84f, 0.68f, beam) + halo * 0.30f;
            float g = lerpf(0.80f, 0.58f, beam) + halo * 0.24f;
            float b = lerpf(0.72f, 0.36f, beam) + halo * 0.12f;
            float fixtureMask = smoothstep(0.18f, 0.10f, d);
            setCubePixel(faces[2], x, y, lerpf(r, 1.00f, chand), lerpf(g, 0.92f, chand), lerpf(b, 0.68f, chand), fixtureMask);
        }
    }
    // Floor (-Y): Polished cream & onyx checkerboard marble lobby floor
    for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
        float v = float(y) * invS;
        for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
            float u = float(x) * invS;
            bool dark = ((int(u * 6.0f) + int(v * 6.0f)) & 1) != 0;
            float vein = periodicFbmPow2(u, v, 8, 2, 6201);
            float r = dark ? (0.16f + vein * 0.06f) : (0.78f + vein * 0.08f);
            float g = dark ? (0.16f + vein * 0.06f) : (0.75f + vein * 0.08f);
            float b = dark ? (0.18f + vein * 0.06f) : (0.68f + vein * 0.07f);
            float edgeAO = smoothstep(0.0f, 0.14f, u) * smoothstep(0.0f, 0.14f, 1.0f - u)
                         * smoothstep(0.0f, 0.14f, v) * smoothstep(0.0f, 0.14f, 1.0f - v);
            float sh = lerpf(0.58f, 1.0f, edgeAO);
            setCubePixel(faces[3], x, y, r * sh, g * sh, b * sh);
        }
    }
    // Walls (0,1,4,5): Travertine marble paneling + brass pilasters + illuminated velvet-lined jewelry/gold vitrine alcoves!
    for (int faceIdx : {0, 1, 4, 5}) {
        for (uint32_t y = 0; y < CUBE_SIZE; ++y) {
            float v = float(y) * invS;
            for (uint32_t x = 0; x < CUBE_SIZE; ++x) {
                float u = float(x) * invS;
                float vein = periodicFbmPow2(u, v, 8, 2, static_cast<uint32_t>(6300 + faceIdx * 23));
                float fall = lerpf(0.96f, 0.72f, smoothstep(0.10f, 0.95f, v));
                float r = (0.76f + (vein - 0.5f) * 0.08f) * fall;
                float g = (0.73f + (vein - 0.5f) * 0.08f) * fall;
                float b = (0.65f + (vein - 0.5f) * 0.07f) * fall;
                float fixtureMask = 0.0f;
                // Brass architectural pilasters
                if (u < 0.09f || u > 0.91f || std::abs(u - 0.50f) < 0.032f) {
                    r = 0.78f * fall; g = 0.62f * fall; b = 0.30f * fall;
                }
                // Illuminated showcase display vitrines on left & right bays!
                for (float cx : {0.29f, 0.71f}) {
                    if (std::abs(u - cx) < 0.13f && v > 0.22f && v < 0.78f) {
                        bool trim = (std::abs(u - cx) > 0.118f || v < 0.24f || v > 0.76f);
                        if (trim) { r = 0.84f; g = 0.68f; b = 0.32f; fixtureMask = 0.0f; }
                        else {
                            float spot = 1.0f - smoothstep(0.24f, 0.76f, v) * 0.45f;
                            r = 0.96f * spot; g = 0.88f * spot; b = 0.70f * spot;
                            // Top vitrine showcase spotlight bar
                            if (v < 0.31f) fixtureMask = 1.0f;
                            if (std::abs(u - cx) < 0.055f && v > 0.58f) { r = 0.14f; g = 0.15f; b = 0.20f; fixtureMask = 0.0f; } // Velvet pedestal
                            else if (std::hypot(u - cx, v - 0.51f) < 0.038f) { r = 1.00f; g = 0.92f; b = 0.48f; fixtureMask = 1.0f; } // Gold/diamond piece
                        }
                    }
                }
                if (v > 0.92f) { r = 0.22f * fall; g = 0.19f * fall; b = 0.15f * fall; fixtureMask = 0.0f; }
                setCubePixel(faces[faceIdx], x, y, r, g, b, fixtureMask);
            }
        }
    }
}

void generateAllInteriorCubemaps(std::array<ProceduralTexture, INTERIOR_CUBE_VARIATIONS * 6>& allFaces) {
    for (uint32_t t = 0; t < INTERIOR_CUBE_VARIATIONS; ++t) {
        generateInteriorCubemapTheme(&allFaces[t * 6], static_cast<int>(t));
    }
}

// ============================================================================
// 128x128 RGBA High-Frequency Decorrelated Blue-Noise Texture
// ============================================================================
void generateBlueNoise(ProceduralTexture& outNoise) {
    initTexture(outNoise, NOISE_SIZE, NOISE_SIZE);

    // Interleaved gradient + high-pass decorrelated spatial noise per RGBA channel
    auto sampleRaw = [](int x, int y, uint32_t ch) -> float {
        int wx = x & int(NOISE_SIZE - 1u);
        int wy = y & int(NOISE_SIZE - 1u);
        float ig = fractf(52.9829189f * fractf(0.06711056f * float(wx + ch * 17u) + 0.00583715f * float(wy + ch * 31u)));
        float h = fastHash01(wx, wy, 9001u + ch * 257u);
        return fractf(ig + h * 0.35f);
    };

    for (uint32_t y = 0; y < NOISE_SIZE; ++y) {
        for (uint32_t x = 0; x < NOISE_SIZE; ++x) {
            size_t idx = (size_t(y) * NOISE_SIZE + x) * 4u;
            for (uint32_t ch = 0; ch < 4; ++ch) {
                float c = sampleRaw(int(x), int(y), ch);
                float avg = 0.25f * (sampleRaw(int(x) - 1, int(y), ch) + sampleRaw(int(x) + 1, int(y), ch)
                                   + sampleRaw(int(x), int(y) - 1, ch) + sampleRaw(int(x), int(y) + 1, ch));
                float hp = clampf(0.5f + (c - avg) * 1.15f, 0.0f, 1.0f);
                outNoise.rgba[idx + ch] = toByte(hp);
            }
        }
    }
}

} // namespace

ProceduralTextureSet TextureGenerator::generateAll() {
    ProceduralTextureSet set;

    // Launch all 8 PBR material layers + 4x6 interior cubemap themes in parallel!
    std::vector<std::thread> workers;
    workers.reserve(12);

    workers.emplace_back([&]() { generateLayerAsphalt(set.albedoLayers[0], set.normalLayers[0], set.ormLayers[0]); });
    workers.emplace_back([&]() { generateLayerConcrete(set.albedoLayers[1], set.normalLayers[1], set.ormLayers[1]); });
    workers.emplace_back([&]() { generateLayerGlassCurtainWall(set.albedoLayers[2], set.normalLayers[2], set.ormLayers[2]); });
    workers.emplace_back([&]() { generateLayerBrickFacade(set.albedoLayers[3], set.normalLayers[3], set.ormLayers[3]); });
    workers.emplace_back([&]() { generateLayerMarbleStorefront(set.albedoLayers[4], set.normalLayers[4], set.ormLayers[4]); });
    workers.emplace_back([&]() { generateLayerWoodMetal(set.albedoLayers[5], set.normalLayers[5], set.ormLayers[5]); });
    workers.emplace_back([&]() { generateLayerFoliage(set.albedoLayers[6], set.normalLayers[6], set.ormLayers[6]); });
    workers.emplace_back([&]() { generateLayerFabricSkin(set.albedoLayers[7], set.normalLayers[7], set.ormLayers[7]); });
    for (uint32_t t = 0; t < INTERIOR_CUBE_VARIATIONS; ++t) {
        workers.emplace_back([&, t]() { generateInteriorCubemapTheme(&set.interiorCubeArrayFaces[t * 6], static_cast<int>(t)); });
    }

    generateBlueNoise(set.blueNoise);

    for (auto& t : workers) {
        t.join();
    }

    return set;
}

} // namespace gtip
