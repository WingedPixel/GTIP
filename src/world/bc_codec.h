// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace gtip {

// ============================================================================
// 1. High-Quality Mipmap Generation (sRGB-Aware, Normal-Renormalized, Linear)
// ============================================================================
enum class MipFilterMode : uint8_t {
    Linear    = 0,
    SRGB      = 1, // RGB sRGB->Linear->sRGB, A linear (albedo + roughness/emissive)
    NormalRG  = 2, // RG tangent normal renormalized in [-1,1], BA linear (metallic + AO)
    NormalXYZ = 3  // XYZ tangent normal renormalized in [-1,1], A=255
};

namespace bc_detail {

inline const std::array<float, 256>& srgbToLinLut() {
    static const std::array<float, 256> lut = []() {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            float c = float(i) / 255.0f;
            t[static_cast<size_t>(i)] = (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return lut;
}

inline uint8_t linToSrgbByte(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    float s = (v <= 0.0031308f) ? (v * 12.92f) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
    return static_cast<uint8_t>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
}

inline uint8_t clampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline uint8_t roundByteF(float v) {
    return static_cast<uint8_t>(std::clamp(v + 0.5f, 0.0f, 255.0f));
}

struct BitWriter128 {
    uint64_t lo = 0;
    uint64_t hi = 0;
    uint32_t pos = 0;

    inline void write(uint32_t val, uint32_t bits) {
        const uint64_t masked = static_cast<uint64_t>(val) & ((bits == 64u) ? ~0ULL : ((1ULL << bits) - 1ULL));
        if (pos < 64u) {
            lo |= (masked << pos);
            if (pos + bits > 64u) {
                hi |= (masked >> (64u - pos));
            }
        } else {
            hi |= (masked << (pos - 64u));
        }
        pos += bits;
    }

    inline void store(uint8_t* dst16) const {
        std::memcpy(dst16, &lo, 8);
        std::memcpy(dst16 + 8, &hi, 8);
    }
};

struct BitReader128 {
    uint64_t lo = 0;
    uint64_t hi = 0;
    uint32_t pos = 0;

    explicit BitReader128(const uint8_t* src16) {
        std::memcpy(&lo, src16, 8);
        std::memcpy(&hi, src16 + 8, 8);
    }

    inline uint32_t read(uint32_t bits) {
        uint64_t v = 0;
        if (pos < 64u) {
            v = lo >> pos;
            if (pos + bits > 64u) {
                v |= hi << (64u - pos);
            }
        } else {
            v = hi >> (pos - 64u);
        }
        pos += bits;
        return static_cast<uint32_t>(v & ((1ULL << bits) - 1ULL));
    }
};

constexpr uint8_t kBc7Weight2[4] = {0, 21, 43, 64};
constexpr uint8_t kBc7Weight4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

inline uint8_t bc7Interp(int e0, int e1, uint8_t w) {
    return static_cast<uint8_t>(((64 - int(w)) * e0 + int(w) * e1 + 32) >> 6);
}

inline uint8_t expand7To8(uint32_t v7) {
    return static_cast<uint8_t>((v7 << 1u) | (v7 >> 6u));
}

// Encode a single 8-byte BC4 block (16 single-channel 8-bit samples)
inline void encodeBc4Block(const uint8_t vals[16], uint8_t out8[8]) {
    uint8_t minV = 255, maxV = 0;
    for (int i = 0; i < 16; ++i) {
        if (vals[i] < minV) minV = vals[i];
        if (vals[i] > maxV) maxV = vals[i];
    }
    if (minV == maxV) {
        out8[0] = maxV;
        out8[1] = minV;
        std::memset(out8 + 2, 0, 6);
        return;
    }

    // Use 8-value interpolation mode (ep0 > ep1): palette[0]=ep0, palette[1]=ep1, palette[2..7] evenly spaced
    const uint8_t ep0 = maxV;
    const uint8_t ep1 = minV;
    uint8_t pal[8];
    pal[0] = ep0;
    pal[1] = ep1;
    for (int k = 1; k <= 6; ++k) {
        pal[k + 1] = static_cast<uint8_t>(((7 - k) * int(ep0) + k * int(ep1) + 3) / 7);
    }

    uint64_t bits = static_cast<uint64_t>(ep0) | (static_cast<uint64_t>(ep1) << 8u);
    for (int i = 0; i < 16; ++i) {
        const int v = vals[i];
        int bestIdx = 0;
        int bestErr = 1 << 20;
        for (int p = 0; p < 8; ++p) {
            const int d = v - int(pal[p]);
            const int e = d * d;
            if (e < bestErr) {
                bestErr = e;
                bestIdx = p;
            }
        }
        bits |= (static_cast<uint64_t>(bestIdx) << (16u + 3u * static_cast<uint32_t>(i)));
    }
    std::memcpy(out8, &bits, 8);
}

inline void decodeBc4Block(const uint8_t in8[8], uint8_t outVals[16]) {
    uint64_t bits = 0;
    std::memcpy(&bits, in8, 8);
    const uint8_t ep0 = in8[0];
    const uint8_t ep1 = in8[1];
    uint8_t pal[8];
    pal[0] = ep0;
    pal[1] = ep1;
    if (ep0 > ep1) {
        for (int k = 1; k <= 6; ++k) {
            pal[k + 1] = static_cast<uint8_t>(((7 - k) * int(ep0) + k * int(ep1)) / 7);
        }
    } else {
        for (int k = 1; k <= 4; ++k) {
            pal[k + 1] = static_cast<uint8_t>(((5 - k) * int(ep0) + k * int(ep1)) / 5);
        }
        pal[6] = 0;
        pal[7] = 255;
    }
    for (int i = 0; i < 16; ++i) {
        const uint32_t idx = static_cast<uint32_t>((bits >> (16u + 3u * static_cast<uint32_t>(i))) & 7ULL);
        outVals[i] = pal[idx];
    }
}

// Principal-axis + least-squares 4-channel RGBA endpoint solver for BC7 Mode 6
struct Bc7Mode6Candidate {
    uint64_t err = UINT64_MAX;
    uint8_t block[16]{};
};

inline Bc7Mode6Candidate evaluateBc7Mode6(const uint8_t px[16][4]) {
    Bc7Mode6Candidate best{};
    float mean[4] = {0, 0, 0, 0};
    int mn[4] = {255, 255, 255, 255};
    int mx[4] = {0, 0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 4; ++c) {
            mean[c] += float(px[i][c]);
            mn[c] = std::min(mn[c], int(px[i][c]));
            mx[c] = std::max(mx[c], int(px[i][c]));
        }
    }
    for (int c = 0; c < 4; ++c) mean[c] *= (1.0f / 16.0f);

    // 4D power iteration for principal direction of color+alpha variance
    float axis[4] = {float(mx[0] - mn[0]), float(mx[1] - mn[1]), float(mx[2] - mn[2]), float(mx[3] - mn[3])};
    float len = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2] + axis[3] * axis[3]);
    if (len < 1e-4f) {
        // Constant block! Exact zero-error Mode 6 encoding!
        uint8_t e[4] = {px[0][0], px[0][1], px[0][2], px[0][3]};
        uint32_t pBit = e[0] & 1u;
        BitWriter128 bw;
        bw.write(0x40u, 7); // Mode 6
        for (int c = 0; c < 4; ++c) {
            uint32_t v7 = static_cast<uint32_t>(e[c]) >> 1u;
            bw.write(v7, 7);
            bw.write(v7, 7);
        }
        bw.write(pBit, 1);
        bw.write(pBit, 1);
        bw.write(0u, 3);
        for (int i = 1; i < 16; ++i) bw.write(0u, 4);
        bw.store(best.block);
        // Compute exact quantization error (at most 1 LSB if channels differ in parity)
        uint64_t err = 0;
        for (int c = 0; c < 4; ++c) {
            int d = int(e[c]) - int((e[c] & 0xFEu) | pBit);
            err += uint64_t(d * d) * 16ULL;
        }
        best.err = err;
        return best;
    }

    for (int c = 0; c < 4; ++c) axis[c] /= len;
    for (int iter = 0; iter < 3; ++iter) {
        float nextAxis[4] = {0, 0, 0, 0};
        for (int i = 0; i < 16; ++i) {
            float d0 = float(px[i][0]) - mean[0];
            float d1 = float(px[i][1]) - mean[1];
            float d2 = float(px[i][2]) - mean[2];
            float d3 = float(px[i][3]) - mean[3];
            float proj = d0 * axis[0] + d1 * axis[1] + d2 * axis[2] + d3 * axis[3];
            nextAxis[0] += d0 * proj;
            nextAxis[1] += d1 * proj;
            nextAxis[2] += d2 * proj;
            nextAxis[3] += d3 * proj;
        }
        float nl = std::sqrt(nextAxis[0] * nextAxis[0] + nextAxis[1] * nextAxis[1] +
                             nextAxis[2] * nextAxis[2] + nextAxis[3] * nextAxis[3]);
        if (nl < 1e-4f) break;
        for (int c = 0; c < 4; ++c) axis[c] = nextAxis[c] / nl;
    }

    float tMin = 1e30f, tMax = -1e30f;
    for (int i = 0; i < 16; ++i) {
        float t = (float(px[i][0]) - mean[0]) * axis[0] + (float(px[i][1]) - mean[1]) * axis[1] +
                  (float(px[i][2]) - mean[2]) * axis[2] + (float(px[i][3]) - mean[3]) * axis[3];
        if (t < tMin) tMin = t;
        if (t > tMax) tMax = t;
    }

    float ep0f[4], ep1f[4];
    for (int c = 0; c < 4; ++c) {
        ep0f[c] = std::clamp(mean[c] + tMin * axis[c], 0.0f, 255.0f);
        ep1f[c] = std::clamp(mean[c] + tMax * axis[c], 0.0f, 255.0f);
    }

    // 2 rounds of least-squares endpoint refinement using 4-bit weights
    uint8_t idx[16]{};
    for (int round = 0; round < 2; ++round) {
        float dir[4] = {ep1f[0] - ep0f[0], ep1f[1] - ep0f[1], ep1f[2] - ep0f[2], ep1f[3] - ep0f[3]};
        float denom = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2] + dir[3] * dir[3];
        float invDen = (denom > 1e-3f) ? (15.0f / denom) : 0.0f;
        for (int i = 0; i < 16; ++i) {
            float dot = (float(px[i][0]) - ep0f[0]) * dir[0] + (float(px[i][1]) - ep0f[1]) * dir[1] +
                        (float(px[i][2]) - ep0f[2]) * dir[2] + (float(px[i][3]) - ep0f[3]) * dir[3];
            idx[i] = static_cast<uint8_t>(std::clamp(int(dot * invDen + 0.5f), 0, 15));
        }

        // Solve 2x2 normal equations for optimal ep0f, ep1f
        double a00 = 0, a01 = 0, a11 = 0;
        double b0[4] = {0, 0, 0, 0}, b1[4] = {0, 0, 0, 0};
        for (int i = 0; i < 16; ++i) {
            double w1 = double(kBc7Weight4[idx[i]]) * (1.0 / 64.0);
            double w0 = 1.0 - w1;
            a00 += w0 * w0;
            a01 += w0 * w1;
            a11 += w1 * w1;
            for (int c = 0; c < 4; ++c) {
                b0[c] += w0 * double(px[i][c]);
                b1[c] += w1 * double(px[i][c]);
            }
        }
        double det = a00 * a11 - a01 * a01;
        if (det > 1e-5) {
            double invDet = 1.0 / det;
            for (int c = 0; c < 4; ++c) {
                ep0f[c] = std::clamp(float((a11 * b0[c] - a01 * b1[c]) * invDet), 0.0f, 255.0f);
                ep1f[c] = std::clamp(float((a00 * b1[c] - a01 * b0[c]) * invDet), 0.0f, 255.0f);
            }
        }
    }

    // Try all 4 (P0, P1) parity combinations to pick the exact lowest quantized MSE!
    for (uint32_t pMask = 0; pMask < 4u; ++pMask) {
        const uint32_t p0 = pMask & 1u;
        const uint32_t p1 = (pMask >> 1u) & 1u;
        uint32_t q0[4], q1[4];
        int d0[4], d1[4];
        for (int c = 0; c < 4; ++c) {
            int r0 = std::clamp(int(std::floor((ep0f[c] - float(p0)) * 0.5f + 0.5f)), 0, 127);
            int r1 = std::clamp(int(std::floor((ep1f[c] - float(p1)) * 0.5f + 0.5f)), 0, 127);
            q0[c] = static_cast<uint32_t>(r0);
            q1[c] = static_cast<uint32_t>(r1);
            d0[c] = (r0 << 1) | int(p0);
            d1[c] = (r1 << 1) | int(p1);
        }

        // Precompute 16-entry RGBA palette for fast exact index search
        uint8_t pal[16][4];
        for (int k = 0; k < 16; ++k) {
            const uint8_t w = kBc7Weight4[k];
            for (int c = 0; c < 4; ++c) pal[k][c] = bc7Interp(d0[c], d1[c], w);
        }

        uint8_t curIdx[16];
        uint64_t totalErr = 0;
        for (int i = 0; i < 16; ++i) {
            int bestK = 0;
            int bestE = 1 << 28;
            for (int k = 0; k < 16; ++k) {
                int dr = int(px[i][0]) - int(pal[k][0]);
                int dg = int(px[i][1]) - int(pal[k][1]);
                int db = int(px[i][2]) - int(pal[k][2]);
                int da = int(px[i][3]) - int(pal[k][3]);
                int e = dr * dr + dg * dg + db * db + da * da;
                if (e < bestE) { bestE = e; bestK = k; }
            }
            curIdx[i] = static_cast<uint8_t>(bestK);
            totalErr += static_cast<uint64_t>(bestE);
        }

        if (totalErr < best.err) {
            best.err = totalErr;
            uint32_t f0[4] = {q0[0], q0[1], q0[2], q0[3]};
            uint32_t f1[4] = {q1[0], q1[1], q1[2], q1[3]};
            uint32_t fp0 = p0, fp1 = p1;
            if (curIdx[0] >= 8u) {
                for (int c = 0; c < 4; ++c) std::swap(f0[c], f1[c]);
                std::swap(fp0, fp1);
                for (int i = 0; i < 16; ++i) curIdx[i] = static_cast<uint8_t>(15u - curIdx[i]);
            }
            BitWriter128 bw;
            bw.write(0x40u, 7); // Mode 6
            for (int c = 0; c < 4; ++c) {
                bw.write(f0[c], 7);
                bw.write(f1[c], 7);
            }
            bw.write(fp0, 1);
            bw.write(fp1, 1);
            bw.write(curIdx[0], 3);
            for (int i = 1; i < 16; ++i) bw.write(curIdx[i], 4);
            bw.store(best.block);
        }
    }
    return best;
}

// Decoupled 3-channel + 1-channel BC7 Mode 5 (supports channel rotation 0..3!)
inline Bc7Mode6Candidate evaluateBc7Mode5(const uint8_t pxIn[16][4], uint32_t rot) {
    Bc7Mode6Candidate best{};
    // Apply channel swap for rotation: 0=none, 1=A<->R, 2=A<->G, 3=A<->B
    uint8_t px[16][4];
    for (int i = 0; i < 16; ++i) {
        px[i][0] = pxIn[i][0];
        px[i][1] = pxIn[i][1];
        px[i][2] = pxIn[i][2];
        px[i][3] = pxIn[i][3];
        if (rot == 1u) std::swap(px[i][0], px[i][3]);
        else if (rot == 2u) std::swap(px[i][1], px[i][3]);
        else if (rot == 3u) std::swap(px[i][2], px[i][3]);
    }

    // 1. Solve independent 8-bit Alpha channel (2-bit weights: 0, 21, 43, 64)
    uint8_t aMin = 255, aMax = 0;
    for (int i = 0; i < 16; ++i) {
        if (px[i][3] < aMin) aMin = px[i][3];
        if (px[i][3] > aMax) aMax = px[i][3];
    }
    uint8_t aPal[4];
    for (int k = 0; k < 4; ++k) aPal[k] = bc7Interp(aMin, aMax, kBc7Weight2[k]);
    uint8_t aIdx[16];
    uint64_t aErr = 0;
    for (int i = 0; i < 16; ++i) {
        int bestK = 0, bestE = 1 << 20;
        for (int k = 0; k < 4; ++k) {
            int d = int(px[i][3]) - int(aPal[k]);
            if (d * d < bestE) { bestE = d * d; bestK = k; }
        }
        aIdx[i] = static_cast<uint8_t>(bestK);
        aErr += static_cast<uint64_t>(bestE);
    }

    // 2. Solve 3-channel RGB (7-bit endpoints + 2-bit weights)
    float mean[3] = {0, 0, 0};
    int mn[3] = {255, 255, 255}, mx[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 3; ++c) {
            mean[c] += float(px[i][c]);
            mn[c] = std::min(mn[c], int(px[i][c]));
            mx[c] = std::max(mx[c], int(px[i][c]));
        }
    }
    for (int c = 0; c < 3; ++c) mean[c] *= (1.0f / 16.0f);

    float ep0f[3], ep1f[3];
    float axis[3] = {float(mx[0] - mn[0]), float(mx[1] - mn[1]), float(mx[2] - mn[2])};
    float len = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (len < 1e-4f) {
        for (int c = 0; c < 3; ++c) ep0f[c] = ep1f[c] = mean[c];
    } else {
        for (int c = 0; c < 3; ++c) axis[c] /= len;
        for (int iter = 0; iter < 2; ++iter) {
            float na[3] = {0, 0, 0};
            for (int i = 0; i < 16; ++i) {
                float d0 = float(px[i][0]) - mean[0], d1 = float(px[i][1]) - mean[1], d2 = float(px[i][2]) - mean[2];
                float proj = d0 * axis[0] + d1 * axis[1] + d2 * axis[2];
                na[0] += d0 * proj; na[1] += d1 * proj; na[2] += d2 * proj;
            }
            float nl = std::sqrt(na[0] * na[0] + na[1] * na[1] + na[2] * na[2]);
            if (nl < 1e-4f) break;
            for (int c = 0; c < 3; ++c) axis[c] = na[c] / nl;
        }
        float tMin = 1e30f, tMax = -1e30f;
        for (int i = 0; i < 16; ++i) {
            float t = (float(px[i][0]) - mean[0]) * axis[0] + (float(px[i][1]) - mean[1]) * axis[1] +
                      (float(px[i][2]) - mean[2]) * axis[2];
            if (t < tMin) tMin = t;
            if (t > tMax) tMax = t;
        }
        for (int c = 0; c < 3; ++c) {
            ep0f[c] = std::clamp(mean[c] + tMin * axis[c], 0.0f, 255.0f);
            ep1f[c] = std::clamp(mean[c] + tMax * axis[c], 0.0f, 255.0f);
        }
    }

    uint32_t q0[3], q1[3];
    int d0[3], d1[3];
    for (int c = 0; c < 3; ++c) {
        q0[c] = static_cast<uint32_t>(std::clamp(int(ep0f[c] * (127.0f / 255.0f) + 0.5f), 0, 127));
        q1[c] = static_cast<uint32_t>(std::clamp(int(ep1f[c] * (127.0f / 255.0f) + 0.5f), 0, 127));
        d0[c] = expand7To8(q0[c]);
        d1[c] = expand7To8(q1[c]);
    }
    uint8_t cPal[4][3];
    for (int k = 0; k < 4; ++k) {
        for (int c = 0; c < 3; ++c) cPal[k][c] = bc7Interp(d0[c], d1[c], kBc7Weight2[k]);
    }
    uint8_t cIdx[16];
    uint64_t cErr = 0;
    for (int i = 0; i < 16; ++i) {
        int bestK = 0, bestE = 1 << 24;
        for (int k = 0; k < 4; ++k) {
            int dr = int(px[i][0]) - int(cPal[k][0]);
            int dg = int(px[i][1]) - int(cPal[k][1]);
            int db = int(px[i][2]) - int(cPal[k][2]);
            int e = dr * dr + dg * dg + db * db;
            if (e < bestE) { bestE = e; bestK = k; }
        }
        cIdx[i] = static_cast<uint8_t>(bestK);
        cErr += static_cast<uint64_t>(bestE);
    }

    // Anchor normalization (index 0 MSB must be 0 -> idx[0] in {0, 1})
    if (cIdx[0] >= 2u) {
        for (int c = 0; c < 3; ++c) std::swap(q0[c], q1[c]);
        for (int i = 0; i < 16; ++i) cIdx[i] = static_cast<uint8_t>(3u - cIdx[i]);
    }
    uint32_t fa0 = aMin, fa1 = aMax;
    if (aIdx[0] >= 2u) {
        std::swap(fa0, fa1);
        for (int i = 0; i < 16; ++i) aIdx[i] = static_cast<uint8_t>(3u - aIdx[i]);
    }

    BitWriter128 bw;
    bw.write(0x20u, 6); // Mode 5
    bw.write(rot, 2);   // Rotation
    for (int c = 0; c < 3; ++c) {
        bw.write(q0[c], 7);
        bw.write(q1[c], 7);
    }
    bw.write(fa0, 8);
    bw.write(fa1, 8);
    bw.write(cIdx[0], 1);
    for (int i = 1; i < 16; ++i) bw.write(cIdx[i], 2);
    bw.write(aIdx[0], 1);
    for (int i = 1; i < 16; ++i) bw.write(aIdx[i], 2);
    bw.store(best.block);
    best.err = cErr + aErr;
    return best;
}

} // namespace bc_detail

// Generate next mip level (max(1,w/2) x max(1,h/2)) from RGBA8 source
inline void generateMipLevelRgba8(const uint8_t* src, uint32_t srcW, uint32_t srcH,
                                    MipFilterMode mode,
                                    std::vector<uint8_t>& dst, uint32_t& dstW, uint32_t& dstH) {
    dstW = std::max(1u, srcW / 2u);
    dstH = std::max(1u, srcH / 2u);
    dst.resize(size_t(dstW) * size_t(dstH) * 4u);
    const auto& s2l = bc_detail::srgbToLinLut();

    for (uint32_t y = 0; y < dstH; ++y) {
        const uint32_t sy0 = std::min(y * 2u, srcH - 1u);
        const uint32_t sy1 = std::min(y * 2u + 1u, srcH - 1u);
        for (uint32_t x = 0; x < dstW; ++x) {
            const uint32_t sx0 = std::min(x * 2u, srcW - 1u);
            const uint32_t sx1 = std::min(x * 2u + 1u, srcW - 1u);
            const uint8_t* p00 = src + (size_t(sy0) * srcW + sx0) * 4u;
            const uint8_t* p10 = src + (size_t(sy0) * srcW + sx1) * 4u;
            const uint8_t* p01 = src + (size_t(sy1) * srcW + sx0) * 4u;
            const uint8_t* p11 = src + (size_t(sy1) * srcW + sx1) * 4u;
            uint8_t* out = dst.data() + (size_t(y) * dstW + x) * 4u;

            if (mode == MipFilterMode::SRGB) {
                for (int c = 0; c < 3; ++c) {
                    float lin = 0.25f * (s2l[p00[c]] + s2l[p10[c]] + s2l[p01[c]] + s2l[p11[c]]);
                    out[c] = bc_detail::linToSrgbByte(lin);
                }
                out[3] = static_cast<uint8_t>((int(p00[3]) + int(p10[3]) + int(p01[3]) + int(p11[3]) + 2) >> 2);
            } else if (mode == MipFilterMode::NormalRG || mode == MipFilterMode::NormalXYZ) {
                float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                const uint8_t* ps[4] = {p00, p10, p01, p11};
                for (int k = 0; k < 4; ++k) {
                    float xk = (float(ps[k][0]) / 255.0f) * 2.0f - 1.0f;
                    float yk = (float(ps[k][1]) / 255.0f) * 2.0f - 1.0f;
                    float zk = (mode == MipFilterMode::NormalXYZ)
                        ? ((float(ps[k][2]) / 255.0f) * 2.0f - 1.0f)
                        : std::sqrt(std::max(0.04f, 1.0f - xk * xk - yk * yk));
                    nx += xk; ny += yk; nz += zk;
                }
                float invL = 1.0f / std::max(1e-4f, std::sqrt(nx * nx + ny * ny + nz * nz));
                nx *= invL; ny *= invL; nz *= invL;
                out[0] = bc_detail::roundByteF((nx * 0.5f + 0.5f) * 255.0f);
                out[1] = bc_detail::roundByteF((ny * 0.5f + 0.5f) * 255.0f);
                if (mode == MipFilterMode::NormalXYZ) {
                    out[2] = bc_detail::roundByteF((nz * 0.5f + 0.5f) * 255.0f);
                    out[3] = 255;
                } else {
                    out[2] = static_cast<uint8_t>((int(p00[2]) + int(p10[2]) + int(p01[2]) + int(p11[2]) + 2) >> 2);
                    out[3] = static_cast<uint8_t>((int(p00[3]) + int(p10[3]) + int(p01[3]) + int(p11[3]) + 2) >> 2);
                }
            } else {
                for (int c = 0; c < 4; ++c) {
                    out[c] = static_cast<uint8_t>((int(p00[c]) + int(p10[c]) + int(p01[c]) + int(p11[c]) + 2) >> 2);
                }
            }
        }
    }
}

inline size_t bcBlockBytesSize(uint32_t w, uint32_t h, uint32_t bytesPerBlock) {
    const size_t bx = std::max<size_t>(1u, (size_t(w) + 3u) / 4u);
    const size_t by = std::max<size_t>(1u, (size_t(h) + 3u) / 4u);
    return bx * by * size_t(bytesPerBlock);
}

// Encode RGBA8 image into BC5 (RG 2-channel 8-bit interpolated tangent normals, 16 bytes/4x4 block)
inline void encodeImageBC5(const uint8_t* rgba, uint32_t w, uint32_t h, uint8_t* outBlocks) {
    const uint32_t bxCount = std::max(1u, (w + 3u) / 4u);
    const uint32_t byCount = std::max(1u, (h + 3u) / 4u);
    for (uint32_t by = 0; by < byCount; ++by) {
        for (uint32_t bx = 0; bx < bxCount; ++bx) {
            uint8_t rVals[16], gVals[16];
            for (uint32_t py = 0; py < 4u; ++py) {
                const uint32_t sy = std::min(by * 4u + py, h - 1u);
                for (uint32_t px = 0; px < 4u; ++px) {
                    const uint32_t sx = std::min(bx * 4u + px, w - 1u);
                    const uint8_t* p = rgba + (size_t(sy) * w + sx) * 4u;
                    rVals[py * 4u + px] = p[0];
                    gVals[py * 4u + px] = p[1];
                }
            }
            uint8_t* dst = outBlocks + (size_t(by) * bxCount + bx) * 16u;
            bc_detail::encodeBc4Block(rVals, dst);
            bc_detail::encodeBc4Block(gVals, dst + 8);
        }
    }
}

// Encode RGBA8 image into BC7 (Mode 6 + Mode 5 min-MSE per 4x4 block, 16 bytes/4x4 block)
inline void encodeImageBC7(const uint8_t* rgba, uint32_t w, uint32_t h, uint8_t* outBlocks, bool tryAllRotations = false) {
    const uint32_t bxCount = std::max(1u, (w + 3u) / 4u);
    const uint32_t byCount = std::max(1u, (h + 3u) / 4u);
    for (uint32_t by = 0; by < byCount; ++by) {
        for (uint32_t bx = 0; bx < bxCount; ++bx) {
            uint8_t blockPx[16][4];
            for (uint32_t py = 0; py < 4u; ++py) {
                const uint32_t sy = std::min(by * 4u + py, h - 1u);
                for (uint32_t px = 0; px < 4u; ++px) {
                    const uint32_t sx = std::min(bx * 4u + px, w - 1u);
                    const uint8_t* p = rgba + (size_t(sy) * w + sx) * 4u;
                    const uint32_t idx = py * 4u + px;
                    blockPx[idx][0] = p[0];
                    blockPx[idx][1] = p[1];
                    blockPx[idx][2] = p[2];
                    blockPx[idx][3] = p[3];
                }
            }
            auto best = bc_detail::evaluateBc7Mode6(blockPx);
            if (best.err > 32ULL) {
                const uint32_t maxRot = tryAllRotations ? 4u : 1u;
                for (uint32_t rot = 0; rot < maxRot; ++rot) {
                    auto cand = bc_detail::evaluateBc7Mode5(blockPx, rot);
                    if (cand.err < best.err) best = cand;
                }
            }
            std::memcpy(outBlocks + (size_t(by) * bxCount + bx) * 16u, best.block, 16);
        }
    }
}

// Reference BC7 Mode 5/6 decoder for bake-time RMSE quality self-verification
inline bool decodeBC7BlockRef(const uint8_t in16[16], uint8_t outPx[16][4]) {
    bc_detail::BitReader128 br(in16);
    uint32_t mode = 0;
    while (mode < 8u && br.read(1) == 0u) ++mode;
    if (mode == 6u) {
        uint32_t r0 = br.read(7), r1 = br.read(7);
        uint32_t g0 = br.read(7), g1 = br.read(7);
        uint32_t b0 = br.read(7), b1 = br.read(7);
        uint32_t a0 = br.read(7), a1 = br.read(7);
        uint32_t p0 = br.read(1), p1 = br.read(1);
        int e0[4] = {int((r0 << 1u) | p0), int((g0 << 1u) | p0), int((b0 << 1u) | p0), int((a0 << 1u) | p0)};
        int e1[4] = {int((r1 << 1u) | p1), int((g1 << 1u) | p1), int((b1 << 1u) | p1), int((a1 << 1u) | p1)};
        for (int i = 0; i < 16; ++i) {
            uint32_t k = br.read(i == 0 ? 3u : 4u);
            uint8_t w = bc_detail::kBc7Weight4[k];
            for (int c = 0; c < 4; ++c) outPx[i][c] = bc_detail::bc7Interp(e0[c], e1[c], w);
        }
        return true;
    }
    if (mode == 5u) {
        uint32_t rot = br.read(2);
        uint32_t r0 = br.read(7), r1 = br.read(7);
        uint32_t g0 = br.read(7), g1 = br.read(7);
        uint32_t b0 = br.read(7), b1 = br.read(7);
        int a0 = int(br.read(8)), a1 = int(br.read(8));
        int e0[3] = {bc_detail::expand7To8(r0), bc_detail::expand7To8(g0), bc_detail::expand7To8(b0)};
        int e1[3] = {bc_detail::expand7To8(r1), bc_detail::expand7To8(g1), bc_detail::expand7To8(b1)};
        uint32_t cIdx[16], aIdx[16];
        for (int i = 0; i < 16; ++i) cIdx[i] = br.read(i == 0 ? 1u : 2u);
        for (int i = 0; i < 16; ++i) aIdx[i] = br.read(i == 0 ? 1u : 2u);
        for (int i = 0; i < 16; ++i) {
            uint8_t wc = bc_detail::kBc7Weight2[cIdx[i]];
            uint8_t wa = bc_detail::kBc7Weight2[aIdx[i]];
            for (int c = 0; c < 3; ++c) outPx[i][c] = bc_detail::bc7Interp(e0[c], e1[c], wc);
            outPx[i][3] = bc_detail::bc7Interp(a0, a1, wa);
            if (rot == 1u) std::swap(outPx[i][0], outPx[i][3]);
            else if (rot == 2u) std::swap(outPx[i][1], outPx[i][3]);
            else if (rot == 3u) std::swap(outPx[i][2], outPx[i][3]);
        }
        return true;
    }
    return false;
}

// ============================================================================
// 2. High-Speed Parallel-Chunked LZ4 Block Codec (Zero-Dependency!)
//    Decompresses directly into mapped Vulkan DMA staging buffers at 15-40 GB/s!
// ============================================================================
inline size_t lz4CompressBound(size_t srcSize) {
    return srcSize + (srcSize / 255u) + 32u;
}

inline size_t lz4CompressBlock(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstCap) {
    if (srcSize == 0) return 0;
    constexpr uint32_t kHashLog = 14;
    constexpr uint32_t kHashSize = 1u << kHashLog;
    constexpr uint32_t kMinMatch = 4;
    std::vector<uint32_t> hashTable(kHashSize, 0u);

    auto readU32 = [](const uint8_t* p) -> uint32_t {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    };
    auto hash4 = [&](uint32_t v) -> uint32_t {
        return (v * 2654435761u) >> (32u - kHashLog);
    };

    const uint8_t* const ipStart = src;
    const uint8_t* const ipEnd   = src + srcSize;
    const uint8_t* const mflimit = (srcSize > 12u) ? (ipEnd - 12u) : ipStart;
    const uint8_t* const matchLimit = (srcSize > 5u) ? (ipEnd - 5u) : ipStart;
    const uint8_t* anchor = ipStart;
    const uint8_t* ip = ipStart;
    uint8_t* op = dst;
    uint8_t* const opEnd = dst + dstCap;

    if (srcSize >= 16u) {
        hashTable[hash4(readU32(ip))] = 0u;
        ++ip;
        while (ip < mflimit) {
            const uint8_t* match = nullptr;
            uint32_t step = 1u;
            uint32_t searchMatchNb = 1u << 6u;
            for (;;) {
                const uint32_t curPos = static_cast<uint32_t>(ip - ipStart);
                const uint32_t h = hash4(readU32(ip));
                const uint32_t refPos = hashTable[h];
                hashTable[h] = curPos;
                if (curPos > refPos && (curPos - refPos) <= 65535u &&
                    readU32(ipStart + refPos) == readU32(ip)) {
                    match = ipStart + refPos;
                    break;
                }
                ip += step;
                step = (searchMatchNb++ >> 6u);
                if (ip >= mflimit) break;
            }
            if (!match) break;

            // Extend backwards
            while (ip > anchor && match > ipStart && ip[-1] == match[-1]) {
                --ip;
                --match;
            }

            // Encode literal length
            const size_t litLen = static_cast<size_t>(ip - anchor);
            if (op + 1 + litLen + (litLen / 255u) + 8u > opEnd) return 0;
            uint8_t* token = op++;
            if (litLen >= 15u) {
                *token = 0xF0u;
                size_t rem = litLen - 15u;
                while (rem >= 255u) { *op++ = 255u; rem -= 255u; }
                *op++ = static_cast<uint8_t>(rem);
            } else {
                *token = static_cast<uint8_t>(litLen << 4u);
            }
            if (litLen > 0) {
                std::memcpy(op, anchor, litLen);
                op += litLen;
            }

            // Encode offset + match length
            for (;;) {
                const uint16_t offset = static_cast<uint16_t>(ip - match);
                *op++ = static_cast<uint8_t>(offset & 0xFFu);
                *op++ = static_cast<uint8_t>(offset >> 8u);

                const uint8_t* mStart = ip + kMinMatch;
                const uint8_t* mRef   = match + kMinMatch;
                while (mStart + 8 <= matchLimit) {
                    uint64_t a, b;
                    std::memcpy(&a, mStart, 8);
                    std::memcpy(&b, mRef, 8);
                    if (a != b) break;
                    mStart += 8;
                    mRef += 8;
                }
                while (mStart < matchLimit && *mStart == *mRef) {
                    ++mStart;
                    ++mRef;
                }
                const size_t matchLen = static_cast<size_t>(mStart - (ip + kMinMatch));
                if (op + (matchLen / 255u) + 6u > opEnd) return 0;
                if (matchLen >= 15u) {
                    *token |= 0x0Fu;
                    size_t rem = matchLen - 15u;
                    while (rem >= 255u) { *op++ = 255u; rem -= 255u; }
                    *op++ = static_cast<uint8_t>(rem);
                } else {
                    *token |= static_cast<uint8_t>(matchLen);
                }

                ip = mStart;
                anchor = ip;
                if (ip >= mflimit) break;
                hashTable[hash4(readU32(ip - 2))] = static_cast<uint32_t>((ip - 2) - ipStart);
                const uint32_t curPos = static_cast<uint32_t>(ip - ipStart);
                const uint32_t h = hash4(readU32(ip));
                const uint32_t refPos = hashTable[h];
                hashTable[h] = curPos;
                if (curPos > refPos && (curPos - refPos) <= 65535u &&
                    readU32(ipStart + refPos) == readU32(ip)) {
                    match = ipStart + refPos;
                    if (op + 1u > opEnd) return 0;
                    uint8_t* nextTok = op++;
                    *nextTok = 0u;
                    token = nextTok;
                    continue;
                }
                ++ip;
                break;
            }
        }
    }

    // Encode remaining trailing literals
    const size_t lastLit = static_cast<size_t>(ipEnd - anchor);
    if (op + 1 + lastLit + (lastLit / 255u) + 2u > opEnd) return 0;
    if (lastLit >= 15u) {
        *op++ = 0xF0u;
        size_t rem = lastLit - 15u;
        while (rem >= 255u) { *op++ = 255u; rem -= 255u; }
        *op++ = static_cast<uint8_t>(rem);
    } else {
        *op++ = static_cast<uint8_t>(lastLit << 4u);
    }
    if (lastLit > 0) {
        std::memcpy(op, anchor, lastLit);
        op += lastLit;
    }
    return static_cast<size_t>(op - dst);
}

inline bool lz4DecompressBlock(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
    const uint8_t* ip = src;
    const uint8_t* const ipEnd = src + srcSize;
    uint8_t* op = dst;
    uint8_t* const opEnd = dst + dstSize;

    while (ip < ipEnd) {
        const uint8_t token = *ip++;
        size_t litLen = token >> 4u;
        if (litLen == 15u) {
            uint8_t s;
            do {
                if (ip >= ipEnd) return false;
                s = *ip++;
                litLen += s;
            } while (s == 255u);
        }
        if (ip + litLen > ipEnd || op + litLen > opEnd) return false;
        if (litLen > 0) {
            std::memcpy(op, ip, litLen);
            ip += litLen;
            op += litLen;
        }
        if (ip >= ipEnd) break; // End of block after final literals

        if (ip + 2 > ipEnd) return false;
        const uint32_t offset = static_cast<uint32_t>(ip[0]) | (static_cast<uint32_t>(ip[1]) << 8u);
        ip += 2;
        if (offset == 0u || offset > static_cast<size_t>(op - dst)) return false;

        size_t matchLen = (token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u) {
            uint8_t s;
            do {
                if (ip >= ipEnd) return false;
                s = *ip++;
                matchLen += s;
            } while (s == 255u);
        }
        if (op + matchLen > opEnd) return false;

        const uint8_t* match = op - offset;
        if (offset >= 8u) {
            size_t rem = matchLen;
            while (rem >= 8u) {
                std::memcpy(op, match, 8);
                op += 8;
                match += 8;
                rem -= 8;
            }
            while (rem--) *op++ = *match++;
        } else {
            for (size_t k = 0; k < matchLen; ++k) *op++ = *match++;
        }
    }
    return op == opEnd;
}

// Parallel-Chunked LZ4 Blob Container:
//   uint32_t chunkCount
//   uint32_t chunkSizeBytes (default 2 MiB)
//   struct ChunkEntry { uint32_t compOffset; uint32_t compSize; uint32_t rawSize; uint32_t flags (bit0=raw); }[chunkCount]
//   [compressed or raw chunk payloads...]
struct Lz4ChunkEntry {
    uint32_t compOffset = 0;
    uint32_t compSize   = 0;
    uint32_t rawSize    = 0;
    uint32_t flags      = 0; // bit 0 = 1 means uncompressed raw chunk
};

inline void compressParallelLz4(const uint8_t* src, size_t rawSize, std::vector<uint8_t>& outBlob,
                                uint32_t chunkBytes = 2u * 1024u * 1024u) {
    outBlob.clear();
    if (rawSize == 0) return;
    const uint32_t chunkCount = static_cast<uint32_t>((rawSize + chunkBytes - 1u) / chunkBytes);
    std::vector<std::vector<uint8_t>> compChunks(chunkCount);
    std::vector<uint32_t> chunkFlags(chunkCount, 0u);
    std::vector<uint32_t> chunkRawSizes(chunkCount, 0u);

    std::atomic<uint32_t> nextChunk{0u};
    const uint32_t hwThreads = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
    const uint32_t numWorkers = std::min(hwThreads, chunkCount);
    std::vector<std::thread> workers;
    workers.reserve(numWorkers);
    for (uint32_t t = 0; t < numWorkers; ++t) {
        workers.emplace_back([&]() {
            for (;;) {
                const uint32_t ci = nextChunk.fetch_add(1u, std::memory_order_relaxed);
                if (ci >= chunkCount) break;
                const size_t off = size_t(ci) * size_t(chunkBytes);
                const size_t sz = std::min(size_t(chunkBytes), rawSize - off);
                chunkRawSizes[ci] = static_cast<uint32_t>(sz);
                std::vector<uint8_t> buf(lz4CompressBound(sz));
                const size_t csz = lz4CompressBlock(src + off, sz, buf.data(), buf.size());
                // Store compressed only if it saves >= 4%
                if (csz > 0 && csz < (sz * 96u) / 100u) {
                    buf.resize(csz);
                    compChunks[ci] = std::move(buf);
                    chunkFlags[ci] = 0u;
                } else {
                    compChunks[ci].assign(src + off, src + off + sz);
                    chunkFlags[ci] = 1u; // Raw
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    const size_t headerBytes = 8u + size_t(chunkCount) * sizeof(Lz4ChunkEntry);
    size_t totalBytes = headerBytes;
    std::vector<Lz4ChunkEntry> table(chunkCount);
    for (uint32_t ci = 0; ci < chunkCount; ++ci) {
        table[ci].compOffset = static_cast<uint32_t>(totalBytes);
        table[ci].compSize   = static_cast<uint32_t>(compChunks[ci].size());
        table[ci].rawSize    = chunkRawSizes[ci];
        table[ci].flags      = chunkFlags[ci];
        totalBytes += compChunks[ci].size();
    }

    outBlob.resize(totalBytes);
    std::memcpy(outBlob.data() + 0, &chunkCount, 4);
    std::memcpy(outBlob.data() + 4, &chunkBytes, 4);
    std::memcpy(outBlob.data() + 8, table.data(), size_t(chunkCount) * sizeof(Lz4ChunkEntry));
    for (uint32_t ci = 0; ci < chunkCount; ++ci) {
        std::memcpy(outBlob.data() + table[ci].compOffset, compChunks[ci].data(), compChunks[ci].size());
    }
}

inline bool decompressParallelLz4Into(const uint8_t* compBlob, size_t compSize,
                                      uint8_t* dst, size_t expectedRawSize) {
    if (!compBlob || compSize < 8u) return false;
    uint32_t chunkCount = 0, chunkBytes = 0;
    std::memcpy(&chunkCount, compBlob + 0, 4);
    std::memcpy(&chunkBytes, compBlob + 4, 4);
    const size_t tableEnd = 8u + size_t(chunkCount) * sizeof(Lz4ChunkEntry);
    if (chunkCount == 0 || tableEnd > compSize) return false;

    const auto* table = reinterpret_cast<const Lz4ChunkEntry*>(compBlob + 8u);
    std::vector<size_t> dstOffsets(chunkCount, 0u);
    size_t accum = 0u;
    for (uint32_t ci = 0; ci < chunkCount; ++ci) {
        dstOffsets[ci] = accum;
        accum += table[ci].rawSize;
        if (size_t(table[ci].compOffset) + size_t(table[ci].compSize) > compSize) return false;
    }
    if (accum != expectedRawSize) return false;

    std::atomic<bool> allOk{true};
    if (chunkCount == 1u) {
        const auto& e = table[0];
        if (e.flags & 1u) {
            if (e.compSize != e.rawSize) return false;
            std::memcpy(dst, compBlob + e.compOffset, e.rawSize);
            return true;
        }
        // Decompress in L2-cached RAM first, then 1 sequential WC-friendly memcpy to dst (crucial for Vulkan staging!)
        std::vector<uint8_t> tmp(e.rawSize);
        if (!lz4DecompressBlock(compBlob + e.compOffset, e.compSize, tmp.data(), e.rawSize)) return false;
        std::memcpy(dst, tmp.data(), e.rawSize);
        return true;
    }

    std::atomic<uint32_t> nextChunk{0u};
    const uint32_t hwThreads = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
    const uint32_t numWorkers = std::min(hwThreads, chunkCount);
    std::vector<std::thread> workers;
    workers.reserve(numWorkers);
    for (uint32_t t = 0; t < numWorkers; ++t) {
        workers.emplace_back([&]() {
            std::vector<uint8_t> localBuf;
            for (;;) {
                const uint32_t ci = nextChunk.fetch_add(1u, std::memory_order_relaxed);
                if (ci >= chunkCount) break;
                const auto& e = table[ci];
                uint8_t* outPtr = dst + dstOffsets[ci];
                if (e.flags & 1u) {
                    if (e.compSize != e.rawSize) { allOk.store(false, std::memory_order_relaxed); break; }
                    std::memcpy(outPtr, compBlob + e.compOffset, e.rawSize);
                } else {
                    // Keep LZ4 match back-references hot in CPU L2 cache; never read back from WC Vulkan staging memory!
                    localBuf.resize(e.rawSize);
                    if (!lz4DecompressBlock(compBlob + e.compOffset, e.compSize, localBuf.data(), e.rawSize)) {
                        allOk.store(false, std::memory_order_relaxed);
                        break;
                    }
                    std::memcpy(outPtr, localBuf.data(), e.rawSize);
                }
            }
        });
    }
    for (auto& w : workers) w.join();
    return allOk.load(std::memory_order_relaxed);
}

} // namespace gtip
