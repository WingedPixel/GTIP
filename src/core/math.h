// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <array>

namespace gtip {

constexpr float PI = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;
constexpr float HALF_PI = 1.57079632679489661923f;
constexpr float DEG2RAD = PI / 180.0f;
constexpr float RAD2DEG = 180.0f / PI;

inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float e0, float e1, float x) {
    const float span = e1 - e0;
    if (std::abs(span) < 1e-6f) return (x < e0) ? 0.0f : 1.0f;
    float t = clampf((x - e0) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float fractf(float x) { return x - std::floor(x); }

struct Vec2 {
    float x = 0.0f, y = 0.0f;
    constexpr Vec2() = default;
    constexpr Vec2(float s) : x(s), y(s) {}
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}
    Vec2 operator+(const Vec2& o) const { return {x + o.x, y + o.y}; }
    Vec2 operator-(const Vec2& o) const { return {x - o.x, y - o.y}; }
    Vec2 operator*(float s) const { return {x * s, y * s}; }
    Vec2 operator/(float s) const { return {x / s, y / s}; }
    Vec2& operator+=(const Vec2& o) { x += o.x; y += o.y; return *this; }
    Vec2& operator-=(const Vec2& o) { x -= o.x; y -= o.y; return *this; }
    Vec2& operator*=(float s) { x *= s; y *= s; return *this; }
    float lengthSq() const { return x * x + y * y; }
    float length() const { return std::sqrt(lengthSq()); }
};

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    constexpr Vec3() = default;
    constexpr Vec3(float s) : x(s), y(s), z(s) {}
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator*(const Vec3& o) const { return {x * o.x, y * o.y, z * o.z}; }
    Vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
    float lengthSq() const { return x * x + y * y + z * z; }
    float length() const { return std::sqrt(lengthSq()); }
};

inline Vec3 operator*(float s, const Vec3& v) { return {v.x * s, v.y * s, v.z * s}; }
inline float dot(const Vec2& a, const Vec2& b) { return a.x * b.x + a.y * b.y; }
inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 normalize(const Vec3& v) {
    float l = v.length();
    return l > 1e-6f ? v * (1.0f / l) : Vec3{0.0f, 1.0f, 0.0f};
}
inline Vec3 lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
inline float distance(const Vec3& a, const Vec3& b) { return (a - b).length(); }
inline float distanceSqXZ(const Vec3& a, const Vec3& b) {
    float dx = a.x - b.x, dz = a.z - b.z;
    return dx * dx + dz * dz;
}
inline float distanceXZ(const Vec3& a, const Vec3& b) {
    return std::sqrt(distanceSqXZ(a, b));
}

struct Vec4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
    constexpr Vec4() = default;
    constexpr Vec4(float s) : x(s), y(s), z(s), w(s) {}
    constexpr Vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    constexpr Vec4(const Vec3& v, float w_) : x(v.x), y(v.y), z(v.z), w(w_) {}
    Vec3 xyz() const { return {x, y, z}; }
    Vec4 operator+(const Vec4& o) const { return {x + o.x, y + o.y, z + o.z, w + o.w}; }
    Vec4 operator-(const Vec4& o) const { return {x - o.x, y - o.y, z - o.z, w - o.w}; }
    Vec4 operator*(float s) const { return {x * s, y * s, z * s, w * s}; }
};

// Column-major 4x4 matrix matching GLSL mat4
struct alignas(16) Mat4 {
    float m[16] = {
        1,0,0,0,
        0,1,0,0,
        0,0,1,0,
        0,0,0,1
    };

    float& at(int col, int row) { return m[col * 4 + row]; }
    float at(int col, int row) const { return m[col * 4 + row]; }

    static Mat4 identity() { return Mat4{}; }

    static Mat4 translate(const Vec3& t) {
        Mat4 r;
        r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
        return r;
    }

    static Mat4 scale(const Vec3& s) {
        Mat4 r;
        r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z;
        return r;
    }

    static Mat4 rotateX(float rad) {
        Mat4 r;
        float c = std::cos(rad), s = std::sin(rad);
        r.m[5] = c;  r.m[6] = s;
        r.m[9] = -s; r.m[10] = c;
        return r;
    }

    static Mat4 rotateY(float rad) {
        Mat4 r;
        float c = std::cos(rad), s = std::sin(rad);
        r.m[0] = c;  r.m[2] = -s;
        r.m[8] = s;  r.m[10] = c;
        return r;
    }

    static Mat4 rotateZ(float rad) {
        Mat4 r;
        float c = std::cos(rad), s = std::sin(rad);
        r.m[0] = c;  r.m[1] = s;
        r.m[4] = -s; r.m[5] = c;
        return r;
    }

    static Mat4 trsYaw(const Vec3& t, float yaw, const Vec3& s) {
        Mat4 r;
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        r.m[0] = cy * s.x;  r.m[1] = 0.0f; r.m[2]  = -sy * s.x; r.m[3]  = 0.0f;
        r.m[4] = 0.0f;      r.m[5] = s.y;  r.m[6]  = 0.0f;      r.m[7]  = 0.0f;
        r.m[8] = sy * s.z;  r.m[9] = 0.0f; r.m[10] =  cy * s.z; r.m[11] = 0.0f;
        r.m[12] = t.x;      r.m[13] = t.y; r.m[14] = t.z;       r.m[15] = 1.0f;
        return r;
    }

    static Mat4 trs(const Vec3& t, float yaw, float pitch, float roll, const Vec3& s) {
        if (pitch == 0.0f && roll == 0.0f) {
            return trsYaw(t, yaw, s);
        }
        const float cy = std::cos(yaw),   sy = std::sin(yaw);
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const float cr = std::cos(roll),  sr = std::sin(roll);
        Mat4 r;
        r.m[0]  = ( cy * cr + sy * sp * sr) * s.x;
        r.m[1]  = ( cp * sr)                * s.x;
        r.m[2]  = (-sy * cr + cy * sp * sr) * s.x;
        r.m[3]  = 0.0f;
        r.m[4]  = (-cy * sr + sy * sp * cr) * s.y;
        r.m[5]  = ( cp * cr)                * s.y;
        r.m[6]  = ( sy * sr + cy * sp * cr) * s.y;
        r.m[7]  = 0.0f;
        r.m[8]  = ( sy * cp)                * s.z;
        r.m[9]  = (-sp)                     * s.z;
        r.m[10] = ( cy * cp)                * s.z;
        r.m[11] = 0.0f;
        r.m[12] = t.x;
        r.m[13] = t.y;
        r.m[14] = t.z;
        r.m[15] = 1.0f;
        return r;
    }

    static Mat4 lookAt(const Vec3& eye, const Vec3& target, const Vec3& up) {
        Vec3 f = normalize(target - eye);
        Vec3 safeUp = up;
        if (cross(f, safeUp).lengthSq() < 1e-6f) {
            safeUp = (std::abs(f.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
        }
        Vec3 r = normalize(cross(f, safeUp));
        Vec3 u = cross(r, f);
        Mat4 res;
        res.m[0] = r.x;  res.m[4] = r.y;  res.m[8]  = r.z;  res.m[12] = -dot(r, eye);
        res.m[1] = u.x;  res.m[5] = u.y;  res.m[9]  = u.z;  res.m[13] = -dot(u, eye);
        res.m[2] = -f.x; res.m[6] = -f.y; res.m[10] = -f.z; res.m[14] =  dot(f, eye);
        res.m[3] = 0.0f; res.m[7] = 0.0f; res.m[11] = 0.0f; res.m[15] =  1.0f;
        return res;
    }

    // Vulkan clip space: depth [0, 1], Y-axis flipped (negative m[5])
    static Mat4 perspectiveVulkan(float fovYRad, float aspect, float zNear, float zFar) {
        float f = 1.0f / std::tan(fovYRad * 0.5f);
        Mat4 res;
        for (int i = 0; i < 16; ++i) res.m[i] = 0.0f;
        res.m[0] = f / aspect;
        res.m[5] = -f; // Vulkan NDC Y points down
        res.m[10] = zFar / (zNear - zFar);
        res.m[11] = -1.0f;
        res.m[14] = (zNear * zFar) / (zNear - zFar);
        return res;
    }

    // Orthographic projection for Vulkan depth [0, 1] with Y-flip for shadow maps
    static Mat4 orthoVulkan(float left, float right, float bottom, float top, float zNear, float zFar) {
        Mat4 res;
        for (int i = 0; i < 16; ++i) res.m[i] = 0.0f;
        res.m[0] = 2.0f / (right - left);
        res.m[5] = -2.0f / (top - bottom);
        res.m[10] = 1.0f / (zNear - zFar);
        res.m[12] = -(right + left) / (right - left);
        res.m[13] = (top + bottom) / (top - bottom);
        res.m[14] = zNear / (zNear - zFar);
        res.m[15] = 1.0f;
        return res;
    }

    Mat4 operator*(const Mat4& b) const {
        Mat4 r;
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k)
                    sum += at(k, row) * b.at(col, k);
                r.at(col, row) = sum;
            }
        }
        return r;
    }

    Vec4 operator*(const Vec4& v) const {
        return {
            m[0]*v.x + m[4]*v.y + m[8]*v.z  + m[12]*v.w,
            m[1]*v.x + m[5]*v.y + m[9]*v.z  + m[13]*v.w,
            m[2]*v.x + m[6]*v.y + m[10]*v.z + m[14]*v.w,
            m[3]*v.x + m[7]*v.y + m[11]*v.z + m[15]*v.w
        };
    }

    Vec3 transformPoint(const Vec3& p) const {
        Vec4 r = (*this) * Vec4(p, 1.0f);
        return std::abs(r.w) > 1e-6f ? r.xyz() * (1.0f / r.w) : r.xyz();
    }

    Mat4 inverse() const {
        float inv[16];
        const float* a = m;
        inv[0]  =  a[5]*a[10]*a[15] - a[5]*a[11]*a[14] - a[9]*a[6]*a[15] + a[9]*a[7]*a[14] + a[13]*a[6]*a[11] - a[13]*a[7]*a[10];
        inv[4]  = -a[4]*a[10]*a[15] + a[4]*a[11]*a[14] + a[8]*a[6]*a[15] - a[8]*a[7]*a[14] - a[12]*a[6]*a[11] + a[12]*a[7]*a[10];
        inv[8]  =  a[4]*a[9]*a[15]  - a[4]*a[11]*a[13] - a[8]*a[5]*a[15] + a[8]*a[7]*a[13] + a[12]*a[5]*a[11] - a[12]*a[7]*a[9];
        inv[12] = -a[4]*a[9]*a[14]  + a[4]*a[10]*a[13] + a[8]*a[5]*a[14] - a[8]*a[6]*a[13] - a[12]*a[5]*a[10] + a[12]*a[6]*a[9];
        inv[1]  = -a[1]*a[10]*a[15] + a[1]*a[11]*a[14] + a[9]*a[2]*a[15] - a[9]*a[3]*a[14] - a[13]*a[2]*a[11] + a[13]*a[3]*a[10];
        inv[5]  =  a[0]*a[10]*a[15] - a[0]*a[11]*a[14] - a[8]*a[2]*a[15] + a[8]*a[3]*a[14] + a[12]*a[2]*a[11] - a[12]*a[3]*a[10];
        inv[9]  = -a[0]*a[9]*a[15]  + a[0]*a[11]*a[13] + a[8]*a[1]*a[15] - a[8]*a[3]*a[13] - a[12]*a[1]*a[11] + a[12]*a[3]*a[9];
        inv[13] =  a[0]*a[9]*a[14]  - a[0]*a[10]*a[13] - a[8]*a[1]*a[14] + a[8]*a[2]*a[13] + a[12]*a[1]*a[10] - a[12]*a[2]*a[9];
        inv[2]  =  a[1]*a[6]*a[15]  - a[1]*a[7]*a[14]  - a[5]*a[2]*a[15] + a[5]*a[3]*a[14] + a[13]*a[2]*a[7]  - a[13]*a[3]*a[6];
        inv[6]  = -a[0]*a[6]*a[15]  + a[0]*a[7]*a[14]  + a[4]*a[2]*a[15] - a[4]*a[3]*a[14] - a[12]*a[2]*a[7]  + a[12]*a[3]*a[6];
        inv[10] =  a[0]*a[5]*a[15]  - a[0]*a[7]*a[13]  - a[4]*a[1]*a[15] + a[4]*a[3]*a[13] + a[12]*a[1]*a[7]  - a[12]*a[3]*a[5];
        inv[14] = -a[0]*a[5]*a[14]  + a[0]*a[6]*a[13]  + a[4]*a[1]*a[14] - a[4]*a[2]*a[13] - a[12]*a[1]*a[6]  + a[12]*a[2]*a[5];
        inv[3]  = -a[1]*a[6]*a[11]  + a[1]*a[7]*a[10]  + a[5]*a[2]*a[11] - a[5]*a[3]*a[10] - a[9]*a[2]*a[7]   + a[9]*a[3]*a[6];
        inv[7]  =  a[0]*a[6]*a[11]  - a[0]*a[7]*a[10]  - a[4]*a[2]*a[11] + a[4]*a[3]*a[10] + a[8]*a[2]*a[7]   - a[8]*a[3]*a[6];
        inv[11] = -a[0]*a[5]*a[11]  + a[0]*a[7]*a[9]   + a[4]*a[1]*a[11] - a[4]*a[3]*a[9]  - a[8]*a[1]*a[7]   + a[8]*a[3]*a[5];
        inv[15] =  a[0]*a[5]*a[10]  - a[0]*a[6]*a[9]   - a[4]*a[1]*a[10] + a[4]*a[2]*a[9]  + a[8]*a[1]*a[6]   - a[8]*a[2]*a[5];

        float det = a[0]*inv[0] + a[1]*inv[4] + a[2]*inv[8] + a[3]*inv[12];
        Mat4 out;
        if (std::abs(det) < 1e-10f) return out;
        float invDet = 1.0f / det;
        for (int i = 0; i < 16; ++i) out.m[i] = inv[i] * invDet;
        return out;
    }
};

struct AABB {
    Vec3 min{ 1e30f,  1e30f,  1e30f};
    Vec3 max{-1e30f, -1e30f, -1e30f};
    bool containsXZ(float x, float z) const {
        return x >= min.x && x <= max.x && z >= min.z && z <= max.z;
    }
    bool intersects(const AABB& o) const {
        return min.x <= o.max.x && max.x >= o.min.x &&
               min.y <= o.max.y && max.y >= o.min.y &&
               min.z <= o.max.z && max.z >= o.min.z;
    }
};

inline float halton(uint32_t index, uint32_t base) {
    float f = 1.0f, r = 0.0f;
    while (index > 0) {
        f /= float(base);
        r += f * float(index % base);
        index /= base;
    }
    return r;
}

inline uint32_t hashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

inline float hash01(uint32_t seed) {
    return float(hashU32(seed) & 0x00FFFFFFu) / float(0x01000000u);
}

inline float valueNoise2D(float x, float z) {
    int ix = (int)std::floor(x), iz = (int)std::floor(z);
    float fx = x - ix, fz = z - iz;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uz = fz * fz * (3.0f - 2.0f * fz);
    auto h = [](int a, int b) {
        return hash01(uint32_t(a * 374761393 + b * 668265263));
    };
    float a = h(ix, iz), b = h(ix + 1, iz);
    float c = h(ix, iz + 1), d = h(ix + 1, iz + 1);
    return lerpf(lerpf(a, b, ux), lerpf(c, d, ux), uz);
}

inline float fbm2D(float x, float z, int octaves = 4) {
    float sum = 0.0f, amp = 0.5f, freq = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * valueNoise2D(x * freq, z * freq);
        freq *= 2.03f;
        amp *= 0.5f;
    }
    return sum;
}

// Shared CPU/GPU Gerstner wave height evaluation (matches shaders/water.vert!)
inline float sampleOceanWaveHeight(float x, float z, float time, Vec3* outNormal = nullptr) {
    struct Wave { float dx, dz, amp, freq, speed; };
    static constexpr Wave waves[4] = {
        { 0.86f,  0.51f, 0.38f, 0.065f, 1.35f },
        {-0.42f,  0.91f, 0.24f, 0.115f, 1.75f },
        { 0.31f, -0.95f, 0.14f, 0.210f, 2.25f },
        {-0.92f, -0.39f, 0.08f, 0.370f, 2.80f }
    };
    float h = 0.0f;
    float dhdx = 0.0f, dhdz = 0.0f;
    for (const auto& w : waves) {
        float phase = (x * w.dx + z * w.dz) * w.freq + time * w.speed;
        float s = std::sin(phase);
        float c = std::cos(phase);
        h += s * w.amp;
        float deriv = c * w.amp * w.freq;
        dhdx += deriv * w.dx;
        dhdz += deriv * w.dz;
    }
    if (outNormal) {
        *outNormal = normalize(Vec3{-dhdx, 1.0f, -dhdz});
    }
    return h;
}

} // namespace gtip
