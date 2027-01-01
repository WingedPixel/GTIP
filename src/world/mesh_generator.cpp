// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "mesh_generator.h"
#include "../core/math.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gtip {

namespace {

inline Vec4 computeOrthoTangent(const Vec3& n, const Vec3& hintDir) {
    Vec3 t = hintDir - n * dot(hintDir, n);
    if (t.lengthSq() < 1e-6f) {
        Vec3 fallback = (std::abs(n.y) < 0.9f) ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
        t = cross(fallback, n);
    }
    t = normalize(t);
    return Vec4(t.x, t.y, t.z, 1.0f);
}

inline Vec4 rigidBone() {
    return Vec4(0.0f, 0.0f, 0.0f, 0.0f);
}

// Marks solid non-window architectural trim (pilasters, cornices, mullions, doors, roofs)
// so gbuffer.frag never projects parallax room interiors onto solid trim geometry!
inline Vec4 solidTrimBone() {
    return Vec4(1.0f, 0.0f, 0.0f, 0.0f);
}

// Marks solid indoor interior surfaces (floors, interior walls, ceilings, furniture):
// x = 1.0 (solid trim / no exterior parallax windows),
// y = 1.0 (indoor surface -> gbuffer.frag automatically skips rain puddles inside buildings!)
inline Vec4 indoorBone() {
    return Vec4(1.0f, 1.0f, 0.0f, 0.0f);
}

// Per-part PBR override encoded into Vertex::boneData for procedural vehicles (matType == 8):
//   x = roughnessOverride, y = metallicOverride, z = emissiveOverride, w = partTag
//   (0.0 = painted clearcoat body panel, 1.0 = tinted glass, 2.0 = matte carbon/rubber trim,
//    3.0 = polished chrome/steel, 4.0 = emissive headlight/taillight/lightbar LED)
inline Vec4 carGlassBone()  { return Vec4(0.06f, 0.05f, 0.0f, 1.0f); }
inline Vec4 carTrimBone()   { return Vec4(0.76f, 0.08f, 0.0f, 2.0f); }
inline Vec4 carChromeBone() { return Vec4(0.08f, 0.96f, 0.0f, 3.0f); }
inline Vec4 carBrushedMetalBone() { return Vec4(0.38f, 0.68f, 0.0f, 3.0f); }
inline Vec4 carLedBone(float emissive = 5.5f) { return Vec4(0.14f, 0.05f, emissive, 4.0f); }

inline Vec4 singleBone(int id) {
    return Vec4(static_cast<float>(id), 1.0f, 0.0f, 0.0f);
}

inline Vec4 dualBone(int idA, float wA, int idB, float wB) {
    float sum = wA + wB;
    if (sum < 1e-5f) return singleBone(idA);
    return Vec4(static_cast<float>(idA), wA / sum, static_cast<float>(idB), wB / sum);
}

class MeshBuilder {
public:
    MeshData data;

    uint32_t addVertex(const Vec3& pos, const Vec3& normal, const Vec4& tangent,
                       const Vec2& uv, const Vec4& color,
                       const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        uint32_t idx = static_cast<uint32_t>(data.vertices.size());
        data.vertices.push_back(Vertex{pos, normalize(normal), tangent, uv, color, bone});
        return idx;
    }

    // Recomputes area-weighted smooth vertex normals and orthonormal tangents for an indexed submesh
    void recomputeSmoothNormals(size_t startVert, size_t startIdx) {
        size_t vCount = data.vertices.size();
        if (vCount <= startVert || data.indices.size() <= startIdx) return;

        std::vector<Vec3> accN(vCount - startVert, Vec3(0.0f));
        std::vector<Vec3> accT(vCount - startVert, Vec3(0.0f));

        for (size_t i = startIdx; i + 2 < data.indices.size(); i += 3) {
            uint32_t i0 = data.indices[i + 0];
            uint32_t i1 = data.indices[i + 1];
            uint32_t i2 = data.indices[i + 2];
            if (i0 < startVert || i1 < startVert || i2 < startVert) continue;

            const Vec3& p0 = data.vertices[i0].pos;
            const Vec3& p1 = data.vertices[i1].pos;
            const Vec3& p2 = data.vertices[i2].pos;
            Vec3 e1 = p1 - p0;
            Vec3 e2 = p2 - p0;
            Vec3 fn = cross(e1, e2);

            accN[i0 - startVert] += fn;
            accN[i1 - startVert] += fn;
            accN[i2 - startVert] += fn;

            Vec2 d1 = data.vertices[i1].uv - data.vertices[i0].uv;
            Vec2 d2 = data.vertices[i2].uv - data.vertices[i0].uv;
            float det = d1.x * d2.y - d2.x * d1.y;
            Vec3 t = (std::abs(det) > 1e-7f) ? (e1 * d2.y - e2 * d1.y) * (1.0f / det) : e1;
            accT[i0 - startVert] += t;
            accT[i1 - startVert] += t;
            accT[i2 - startVert] += t;
        }

        for (size_t v = startVert; v < vCount; ++v) {
            Vec3 n = accN[v - startVert];
            if (n.lengthSq() > 1e-10f) {
                n = normalize(n);
            } else {
                n = data.vertices[v].normal;
                if (n.lengthSq() < 1e-6f) n = Vec3(0.0f, 1.0f, 0.0f);
                else n = normalize(n);
            }
            data.vertices[v].normal = n;
            data.vertices[v].tangent = computeOrthoTangent(n, accT[v - startVert]);
        }
    }

    void addTri(const Vec3& p0, const Vec3& p1, const Vec3& p2,
                const Vec2& uv0, const Vec2& uv1, const Vec2& uv2,
                const Vec3& rgb, float ao0, float ao1, float ao2,
                const Vec3& desiredNormal = Vec3(0.0f),
                const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        Vec3 e1 = p1 - p0;
        Vec3 e2 = p2 - p0;
        Vec3 gn = cross(e1, e2);
        if (gn.lengthSq() < 1e-12f) return;

        bool flip = false;
        Vec3 n;
        if (desiredNormal.lengthSq() > 1e-8f) {
            n = normalize(desiredNormal);
            if (dot(gn, n) < 0.0f) flip = true;
        } else {
            n = normalize(gn);
        }

        Vec4 tang = computeOrthoTangent(n, flip ? e2 : e1);
        uint32_t i0 = addVertex(p0, n, tang, uv0, Vec4(rgb, ao0), bone);
        uint32_t i1 = addVertex(p1, n, tang, uv1, Vec4(rgb, ao1), bone);
        uint32_t i2 = addVertex(p2, n, tang, uv2, Vec4(rgb, ao2), bone);

        if (!flip) {
            data.indices.push_back(i0);
            data.indices.push_back(i1);
            data.indices.push_back(i2);
        } else {
            data.indices.push_back(i0);
            data.indices.push_back(i2);
            data.indices.push_back(i1);
        }
    }

    void addQuad(const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3,
                 const Vec2& uv0, const Vec2& uv1, const Vec2& uv2, const Vec2& uv3,
                 const Vec3& rgb, float ao0, float ao1, float ao2, float ao3,
                 const Vec3& desiredNormal = Vec3(0.0f),
                 const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        Vec3 e1 = p1 - p0;
        Vec3 e2 = p2 - p0;
        Vec3 gn = cross(e1, e2);
        if (gn.lengthSq() < 1e-12f) {
            gn = cross(p2 - p0, p3 - p0);
            if (gn.lengthSq() < 1e-12f) return;
        }

        bool flip = false;
        Vec3 n;
        if (desiredNormal.lengthSq() > 1e-8f) {
            n = normalize(desiredNormal);
            if (dot(gn, n) < 0.0f) flip = true;
        } else {
            n = normalize(gn);
        }

        Vec4 tang = computeOrthoTangent(n, p1 - p0);
        uint32_t i0 = addVertex(p0, n, tang, uv0, Vec4(rgb, ao0), bone);
        uint32_t i1 = addVertex(p1, n, tang, uv1, Vec4(rgb, ao1), bone);
        uint32_t i2 = addVertex(p2, n, tang, uv2, Vec4(rgb, ao2), bone);
        uint32_t i3 = addVertex(p3, n, tang, uv3, Vec4(rgb, ao3), bone);

        if (!flip) {
            data.indices.push_back(i0); data.indices.push_back(i1); data.indices.push_back(i2);
            data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i3);
        } else {
            data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i1);
            data.indices.push_back(i0); data.indices.push_back(i3); data.indices.push_back(i2);
        }
    }

    void addBox(const Vec3& minP, const Vec3& maxP, const Vec3& rgb,
                float uvScaleU = 1.0f, float uvScaleV = 1.0f,
                float aoBottom = 0.72f, float aoTop = 1.0f,
                bool includeBottom = true,
                const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        const float x0 = minP.x, y0 = minP.y, z0 = minP.z;
        const float x1 = maxP.x, y1 = maxP.y, z1 = maxP.z;
        const float sx = (x1 - x0) * uvScaleU;
        const float sy = (y1 - y0) * uvScaleV;
        const float sz = (z1 - z0) * uvScaleU;

        addQuad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1},
                {0,0}, {sx,0}, {sx,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {0,0,1}, bone);
        addQuad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0},
                {0,0}, {sx,0}, {sx,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {0,0,-1}, bone);
        addQuad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1},
                {0,0}, {sz,0}, {sz,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {1,0,0}, bone);
        addQuad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0},
                {0,0}, {sz,0}, {sz,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {-1,0,0}, bone);
        addQuad({x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0},
                {0,0}, {sx,0}, {sx,sz}, {0,sz}, rgb, aoTop, aoTop, aoTop, aoTop, {0,1,0}, bone);
        if (includeBottom) {
            addQuad({x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1},
                    {0,0}, {sx,0}, {sx,sz}, {0,sz}, rgb, aoBottom, aoBottom, aoBottom, aoBottom, {0,-1,0}, bone);
        }
    }

    // Box with exact per-face UV repeat counts (ideal for building window bays!)
    void addArchitecturalBox(const Vec3& minP, const Vec3& maxP, const Vec3& rgb,
                             float uFront, float uSide, float vHeight,
                             float aoBottom = 0.74f, float aoTop = 1.0f,
                             bool includeBottom = false,
                             const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        const float x0 = minP.x, y0 = minP.y, z0 = minP.z;
        const float x1 = maxP.x, y1 = maxP.y, z1 = maxP.z;
        // +Z front (V=0 top -> V=vHeight bottom matches texture top-to-bottom orientation)
        addQuad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1},
                {0,vHeight}, {uFront,vHeight}, {uFront,0}, {0,0}, rgb, aoBottom, aoBottom, aoTop, aoTop, {0,0,1}, bone);
        // -Z back
        addQuad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0},
                {0,vHeight}, {uFront,vHeight}, {uFront,0}, {0,0}, rgb, aoBottom, aoBottom, aoTop, aoTop, {0,0,-1}, bone);
        // +X right
        addQuad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1},
                {0,vHeight}, {uSide,vHeight}, {uSide,0}, {0,0}, rgb, aoBottom, aoBottom, aoTop, aoTop, {1,0,0}, bone);
        // -X left
        addQuad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0},
                {0,vHeight}, {uSide,vHeight}, {uSide,0}, {0,0}, rgb, aoBottom, aoBottom, aoTop, aoTop, {-1,0,0}, bone);
        // +Y roof (always solid trim)
        addQuad({x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0},
                {0,0}, {uFront,0}, {uFront,uSide}, {0,uSide}, rgb * 0.85f, aoTop, aoTop, aoTop, aoTop, {0,1,0}, solidTrimBone());
        if (includeBottom) {
            addQuad({x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1},
                    {0,0}, {uFront,0}, {uFront,uSide}, {0,uSide}, rgb * 0.7f, aoBottom, aoBottom, aoBottom, aoBottom, {0,-1,0}, solidTrimBone());
        }
    }

    void addFrustum(float cx, float cz, float y0, float y1,
                    float hx0, float hz0, float hx1, float hz1,
                    const Vec3& rgb, float uvU = 1.0f, float uvV = 1.0f,
                    float ao0 = 0.78f, float ao1 = 1.0f,
                    bool capTop = true, bool capBottom = false,
                    const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        Vec3 b0{cx - hx0, y0, cz + hz0};
        Vec3 b1{cx + hx0, y0, cz + hz0};
        Vec3 b2{cx + hx0, y0, cz - hz0};
        Vec3 b3{cx - hx0, y0, cz - hz0};

        Vec3 t0{cx - hx1, y1, cz + hz1};
        Vec3 t1{cx + hx1, y1, cz + hz1};
        Vec3 t2{cx + hx1, y1, cz - hz1};
        Vec3 t3{cx - hx1, y1, cz - hz1};

        addQuad(b0, b1, t1, t0, {0,uvV}, {uvU,uvV}, {uvU,0}, {0,0}, rgb, ao0, ao0, ao1, ao1, Vec3(0.0f), bone);
        addQuad(b1, b2, t2, t1, {0,uvV}, {uvU,uvV}, {uvU,0}, {0,0}, rgb, ao0, ao0, ao1, ao1, Vec3(0.0f), bone);
        addQuad(b2, b3, t3, t2, {0,uvV}, {uvU,uvV}, {uvU,0}, {0,0}, rgb, ao0, ao0, ao1, ao1, Vec3(0.0f), bone);
        addQuad(b3, b0, t0, t3, {0,uvV}, {uvU,uvV}, {uvU,0}, {0,0}, rgb, ao0, ao0, ao1, ao1, Vec3(0.0f), bone);

        if (capTop) {
            addQuad(t0, t1, t2, t3, {0,0}, {1,0}, {1,1}, {0,1}, rgb, ao1, ao1, ao1, ao1, {0,1,0}, solidTrimBone());
        }
        if (capBottom) {
            addQuad(b3, b2, b1, b0, {0,0}, {1,0}, {1,1}, {0,1}, rgb, ao0, ao0, ao0, ao0, {0,-1,0}, solidTrimBone());
        }
    }

    void addOctagonShaft(float cx, float cz, float y0, float y1,
                         float rx0, float rz0, float rx1, float rz1,
                         float chamfer, const Vec3& rgb,
                         float uvU = 2.0f, float uvV = 4.0f,
                         float ao0 = 0.80f, float ao1 = 1.0f,
                         bool capTop = true, bool capBottom = false,
                         const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        auto makeRing = [&](float y, float rx, float rz) {
            float c = clampf(chamfer, 0.05f, 0.45f);
            float ix = rx * (1.0f - c);
            float iz = rz * (1.0f - c);
            std::array<Vec3, 8> pts = {{
                {cx - ix, y, cz + rz},
                {cx + ix, y, cz + rz},
                {cx + rx, y, cz + iz},
                {cx + rx, y, cz - iz},
                {cx + ix, y, cz - rz},
                {cx - ix, y, cz - rz},
                {cx - rx, y, cz - iz},
                {cx - rx, y, cz + iz}
            }};
            return pts;
        };

        auto bot = makeRing(y0, rx0, rz0);
        auto top = makeRing(y1, rx1, rz1);

        for (int i = 0; i < 8; ++i) {
            int j = (i + 1) & 7;
            // Integer bay spans on main faces, half on chamfers
            float segU = ((i & 1) == 0) ? uvU : (uvU * 0.5f);
            Vec3 midB = (bot[i] + bot[j]) * 0.5f;
            Vec3 outDir = normalize(Vec3(midB.x - cx, 0.0f, midB.z - cz));
            addQuad(bot[i], bot[j], top[j], top[i],
                    {0.0f, uvV}, {segU, uvV}, {segU, 0.0f}, {0.0f, 0.0f},
                    rgb, ao0, ao0, ao1, ao1, outDir, bone);
        }

        if (capTop) {
            Vec3 center{cx, y1, cz};
            for (int i = 0; i < 8; ++i) {
                int j = (i + 1) & 7;
                addTri(center, top[i], top[j], {0.5f, 0.5f}, {0.0f, 0.0f}, {1.0f, 0.0f},
                       rgb * 0.88f, ao1, ao1, ao1, {0,1,0}, solidTrimBone());
            }
        }
        if (capBottom) {
            Vec3 center{cx, y0, cz};
            for (int i = 0; i < 8; ++i) {
                int j = (i + 1) & 7;
                addTri(center, bot[j], bot[i], {0.5f, 0.5f}, {1.0f, 0.0f}, {0.0f, 0.0f},
                       rgb * 0.72f, ao0, ao0, ao0, {0,-1,0}, solidTrimBone());
            }
        }
    }

    void addCylinder(const Vec3& p0, const Vec3& p1, float r0, float r1, int segs,
                     const Vec3& rgb, bool cap0 = true, bool cap1 = true,
                     float ao0 = 0.78f, float ao1 = 0.96f, float uvScaleV = 1.0f,
                     const Vec4& bone0 = Vec4(0.0f, 0.0f, 0.0f, 0.0f),
                     const Vec4& bone1 = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        Vec3 axis = p1 - p0;
        float len = axis.length();
        if (len < 1e-5f || segs < 3) return;
        Vec3 fwd = axis / len;
        Vec3 ref = (std::abs(fwd.y) < 0.9f) ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
        Vec3 right = normalize(cross(ref, fwd));
        Vec3 up = cross(fwd, right);

        std::vector<Vec3> ring0(segs), ring1(segs), norms(segs);
        for (int i = 0; i < segs; ++i) {
            float a = (TWO_PI * float(i)) / float(segs);
            float c = std::cos(a), s = std::sin(a);
            Vec3 dir = right * c + up * s;
            ring0[i] = p0 + dir * r0;
            ring1[i] = p1 + dir * r1;
            norms[i] = dir;
        }

        uint32_t baseIdx = static_cast<uint32_t>(data.vertices.size());
        for (int i = 0; i <= segs; ++i) {
            int k = i % segs;
            float u = float(i) / float(segs);
            Vec3 n = norms[k];
            if (std::abs(r0 - r1) > 1e-4f) {
                n = normalize(n * len + fwd * (r0 - r1));
            }
            Vec3 tangDir = cross(fwd, norms[k]);
            Vec4 tang = computeOrthoTangent(n, tangDir);
            addVertex(ring0[k], n, tang, {u, 0.0f}, Vec4(rgb, ao0), bone0);
            addVertex(ring1[k], n, tang, {u, uvScaleV}, Vec4(rgb, ao1), bone1);
        }

        for (int i = 0; i < segs; ++i) {
            uint32_t i0 = baseIdx + uint32_t(i * 2);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + 2;
            uint32_t i3 = i0 + 3;
            Vec3 gn = cross(data.vertices[i2].pos - data.vertices[i0].pos,
                            data.vertices[i1].pos - data.vertices[i0].pos);
            if (dot(gn, norms[i]) >= 0.0f) {
                data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i3);
                data.indices.push_back(i0); data.indices.push_back(i3); data.indices.push_back(i1);
            } else {
                data.indices.push_back(i0); data.indices.push_back(i3); data.indices.push_back(i2);
                data.indices.push_back(i0); data.indices.push_back(i1); data.indices.push_back(i3);
            }
        }

        if (cap0 && r0 > 1e-4f) {
            for (int i = 0; i < segs; ++i) {
                int j = (i + 1) % segs;
                addTri(p0, ring0[j], ring0[i], {0.5f, 0.5f}, {0.0f, 0.0f}, {1.0f, 0.0f},
                       rgb, ao0, ao0, ao0, -fwd, bone0);
            }
        }
        if (cap1 && r1 > 1e-4f) {
            for (int i = 0; i < segs; ++i) {
                int j = (i + 1) % segs;
                addTri(p1, ring1[i], ring1[j], {0.5f, 0.5f}, {0.0f, 0.0f}, {1.0f, 0.0f},
                       rgb, ao1, ao1, ao1, fwd, bone1);
            }
        }
    }

    // Smooth surface of revolution around Y axis (or X axis if axisX==true)
    struct LathePt {
        float axisCoord; // y (or x if axisX)
        float radius;
        Vec3 rgb;
        float ao;
    };

    void addLathe(const std::vector<LathePt>& prof, int segs, bool axisX = false,
                  const Vec3& offset = Vec3(0.0f), bool smoothNormals = true,
                  const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        if (prof.size() < 2 || segs < 4) return;
        size_t startV = data.vertices.size();
        size_t startI = data.indices.size();

        int rows = static_cast<int>(prof.size());
        int cols = segs + 1;

        for (int r = 0; r < rows; ++r) {
            float v = float(r) / float(rows - 1);
            const auto& pt = prof[static_cast<size_t>(r)];
            // Compute profile tangent along axis for analytic smooth normal
            int rPrev = std::max(0, r - 1);
            int rNext = std::min(rows - 1, r + 1);
            float dAxis = prof[static_cast<size_t>(rNext)].axisCoord - prof[static_cast<size_t>(rPrev)].axisCoord;
            float dRad  = prof[static_cast<size_t>(rNext)].radius    - prof[static_cast<size_t>(rPrev)].radius;

            for (int c = 0; c <= segs; ++c) {
                float u = float(c) / float(segs);
                float a = u * TWO_PI;
                float ca = std::cos(a), sa = std::sin(a);

                Vec3 pos, nrm, tang;
                if (!axisX) {
                    pos = offset + Vec3(pt.radius * ca, pt.axisCoord, pt.radius * sa);
                    nrm = normalize(Vec3(ca * dAxis, -dRad, sa * dAxis));
                    if (nrm.lengthSq() < 1e-6f) nrm = Vec3(ca, 0.0f, sa);
                    tang = Vec3(-sa, 0.0f, ca);
                } else {
                    pos = offset + Vec3(pt.axisCoord, pt.radius * ca, pt.radius * sa);
                    nrm = normalize(Vec3(-dRad, ca * dAxis, sa * dAxis));
                    if (nrm.lengthSq() < 1e-6f) nrm = Vec3(0.0f, ca, sa);
                    tang = Vec3(0.0f, -sa, ca);
                }
                addVertex(pos, nrm, computeOrthoTangent(nrm, tang), {u * 2.0f, v * 2.0f}, Vec4(pt.rgb, pt.ao), bone);
            }
        }

        // Determine winding from first non-degenerate quad
        bool invertWinding = false;
        for (int r = 0; r + 1 < rows; ++r) {
            if (prof[static_cast<size_t>(r)].radius > 1e-4f || prof[static_cast<size_t>(r + 1)].radius > 1e-4f) {
                uint32_t i0 = static_cast<uint32_t>(startV + r * cols);
                uint32_t i1 = i0 + 1;
                uint32_t i2 = i0 + cols;
                Vec3 gn = cross(data.vertices[i1].pos - data.vertices[i0].pos,
                                data.vertices[i2].pos - data.vertices[i0].pos);
                Vec3 nRef = data.vertices[i0].normal + data.vertices[i2].normal;
                if (dot(gn, nRef) < 0.0f) invertWinding = true;
                break;
            }
        }

        for (int r = 0; r + 1 < rows; ++r) {
            for (int c = 0; c < segs; ++c) {
                uint32_t i0 = static_cast<uint32_t>(startV + r * cols + c);
                uint32_t i1 = i0 + 1;
                uint32_t i2 = i0 + cols;
                uint32_t i3 = i2 + 1;
                if (!invertWinding) {
                    data.indices.push_back(i0); data.indices.push_back(i1); data.indices.push_back(i2);
                    data.indices.push_back(i1); data.indices.push_back(i3); data.indices.push_back(i2);
                } else {
                    data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i1);
                    data.indices.push_back(i1); data.indices.push_back(i2); data.indices.push_back(i3);
                }
            }
        }

        if (smoothNormals) {
            recomputeSmoothNormals(startV, startI);
        }
    }

    // Smooth organic/skinned ellipsoid
    void addEllipsoid(const Vec3& center, const Vec3& radii, int latSegs, int lonSegs,
                      const Vec3& baseColor, float noiseAmp, uint32_t seed,
                      float aoBottom = 0.55f, float aoTop = 1.0f,
                      const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
        size_t startV = data.vertices.size();
        size_t startI = data.indices.size();

        for (int lat = 0; lat <= latSegs; ++lat) {
            float v = float(lat) / float(latSegs);
            float theta = v * PI;
            float sinT = std::sin(theta);
            float cosT = std::cos(theta);

            for (int lon = 0; lon <= lonSegs; ++lon) {
                float u = float(lon) / float(lonSegs);
                float phi = u * TWO_PI;
                float sinP = std::sin(phi);
                float cosP = std::cos(phi);

                Vec3 dir{sinT * cosP, cosT, sinT * sinP};
                float bump = 1.0f;
                if (noiseAmp > 0.0f) {
                    float n = valueNoise2D(dir.x * 2.4f + float(seed % 17), dir.z * 2.4f + dir.y * 1.9f);
                    bump += (n - 0.5f) * 2.0f * noiseAmp;
                }
                Vec3 pos = center + Vec3(dir.x * radii.x, dir.y * radii.y, dir.z * radii.z) * bump;
                Vec3 nrm = normalize(Vec3(dir.x / std::max(radii.x, 1e-3f),
                                          dir.y / std::max(radii.y, 1e-3f),
                                          dir.z / std::max(radii.z, 1e-3f)));
                Vec4 tang = computeOrthoTangent(nrm, Vec3(-sinP, 0.0f, cosP));

                float hT = clampf(dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
                float ao = lerpf(aoBottom, aoTop, hT);
                Vec3 col = baseColor * lerpf(0.78f, 1.10f, hT);
                addVertex(pos, nrm, tang, {u * 2.0f, v * 2.0f}, Vec4(col, ao), bone);
            }
        }

        int stride = lonSegs + 1;
        for (int lat = 0; lat < latSegs; ++lat) {
            for (int lon = 0; lon < lonSegs; ++lon) {
                uint32_t i0 = static_cast<uint32_t>(startV + lat * stride + lon);
                uint32_t i1 = i0 + 1;
                uint32_t i2 = i0 + uint32_t(stride);
                uint32_t i3 = i2 + 1;

                Vec3 p0 = data.vertices[i0].pos;
                Vec3 p1 = data.vertices[i1].pos;
                Vec3 p2 = data.vertices[i2].pos;
                Vec3 gn = cross(p1 - p0, p2 - p0);
                Vec3 outRef = (p0 + p1 + p2) * (1.0f / 3.0f) - center;
                if (dot(gn, outRef) >= 0.0f) {
                    data.indices.push_back(i0); data.indices.push_back(i1); data.indices.push_back(i2);
                    data.indices.push_back(i1); data.indices.push_back(i3); data.indices.push_back(i2);
                } else {
                    data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i1);
                    data.indices.push_back(i1); data.indices.push_back(i2); data.indices.push_back(i3);
                }
            }
        }
        if (noiseAmp > 0.0f) {
            recomputeSmoothNormals(startV, startI);
        }
    }

    // Smooth multi-ring lofted mesh with per-ring bone weights and automatic welded smooth normals!
    struct LoftRing {
        Vec3 center;
        float rx;
        float rz;
        Vec3 rgb;
        float ao;
        Vec4 bone;
        float frontScale = 1.0f; // >1 bulges +Z (chest, nose, toe)
        float backScale  = 1.0f; // >1 bulges -Z (calf, glutes, shoulder blades)
    };

    void addOrganicLoft(const std::vector<LoftRing>& rings, int segs,
                        bool capStart = true, bool capEnd = true, float uvScaleV = 2.0f) {
        if (rings.size() < 2 || segs < 6) return;
        size_t startV = data.vertices.size();
        size_t startI = data.indices.size();

        int rows = static_cast<int>(rings.size());
        int cols = segs + 1;

        for (int r = 0; r < rows; ++r) {
            const auto& ring = rings[static_cast<size_t>(r)];
            float v = (float(r) / float(rows - 1)) * uvScaleV;
            for (int c = 0; c <= segs; ++c) {
                float u = float(c) / float(segs);
                float a = u * TWO_PI;
                float ca = std::cos(a);
                float sa = std::sin(a);
                float zMult = (sa >= 0.0f) ? ring.frontScale : ring.backScale;
                Vec3 pos = ring.center + Vec3(ca * ring.rx, 0.0f, sa * ring.rz * zMult);
                Vec3 nrm = normalize(Vec3(ca / std::max(ring.rx, 1e-3f), 0.0f, sa / std::max(ring.rz * zMult, 1e-3f)));
                Vec4 tang = computeOrthoTangent(nrm, Vec3(-sa, 0.0f, ca));
                addVertex(pos, nrm, tang, {u, v}, Vec4(ring.rgb, ring.ao), ring.bone);
            }
        }

        // Verify outward winding using first ring pair
        bool invert = false;
        {
            uint32_t i0 = static_cast<uint32_t>(startV);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + cols;
            Vec3 gn = cross(data.vertices[i1].pos - data.vertices[i0].pos,
                            data.vertices[i2].pos - data.vertices[i0].pos);
            Vec3 outRef = data.vertices[i0].pos - rings[0].center;
            if (dot(gn, outRef) < 0.0f) invert = true;
        }

        for (int r = 0; r + 1 < rows; ++r) {
            for (int c = 0; c < segs; ++c) {
                uint32_t i0 = static_cast<uint32_t>(startV + r * cols + c);
                uint32_t i1 = i0 + 1;
                uint32_t i2 = i0 + cols;
                uint32_t i3 = i2 + 1;
                if (!invert) {
                    data.indices.push_back(i0); data.indices.push_back(i1); data.indices.push_back(i2);
                    data.indices.push_back(i1); data.indices.push_back(i3); data.indices.push_back(i2);
                } else {
                    data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i1);
                    data.indices.push_back(i1); data.indices.push_back(i2); data.indices.push_back(i3);
                }
            }
        }

        recomputeSmoothNormals(startV, startI);

        if (capStart) {
            const auto& r0 = rings.front();
            Vec3 capN = normalize(rings[0].center - rings[1].center);
            for (int c = 0; c < segs; ++c) {
                uint32_t i0 = static_cast<uint32_t>(startV + c);
                uint32_t i1 = i0 + 1;
                addTri(r0.center, data.vertices[i0].pos, data.vertices[i1].pos,
                       {0.5f, 0.5f}, {0,0}, {1,0}, r0.rgb, r0.ao, r0.ao, r0.ao, capN, r0.bone);
            }
        }
        if (capEnd) {
            const auto& rN = rings.back();
            Vec3 capN = normalize(rings[rows - 1].center - rings[rows - 2].center);
            size_t lastRow = startV + size_t(rows - 1) * cols;
            for (int c = 0; c < segs; ++c) {
                uint32_t i0 = static_cast<uint32_t>(lastRow + c);
                uint32_t i1 = i0 + 1;
                addTri(rN.center, data.vertices[i0].pos, data.vertices[i1].pos,
                       {0.5f, 0.5f}, {0,0}, {1,0}, rN.rgb, rN.ao, rN.ao, rN.ao, capN, rN.bone);
            }
        }
    }
};

// ============================================================================
// 1. GroundQuad, RoadSegment, SidewalkBlock
// ============================================================================
MeshData buildGroundQuad() {
    MeshBuilder mb;
    mb.addBox({-0.5f, -1.0f, -0.5f}, {0.5f, 0.0f, 0.5f}, {1.0f, 1.0f, 1.0f},
              1.0f, 1.0f, 0.65f, 1.0f, false);
    return std::move(mb.data);
}

MeshData buildRoadSegment() {
    MeshBuilder mb;
    mb.addQuad({-0.5f, 0.0f,  0.5f}, { 0.5f, 0.0f,  0.5f},
               { 0.5f, 0.0f, -0.5f}, {-0.5f, 0.0f, -0.5f},
               {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 2.0f}, {0.0f, 2.0f},
               {1.0f, 1.0f, 1.0f}, 0.96f, 0.96f, 0.96f, 0.96f, {0,1,0});

    Vec3 curbCol{0.68f, 0.68f, 0.66f};
    mb.addQuad({-0.5f, -1.15f, -0.5f}, {-0.5f, -1.15f, 0.5f},
               {-0.5f,  0.0f,   0.5f}, {-0.5f,  0.0f, -0.5f},
               {0,0}, {2,0}, {2,0.5f}, {0,0.5f}, curbCol, 0.58f, 0.58f, 0.92f, 0.92f, {-1,0,0});
    mb.addQuad({ 0.5f, -1.15f,  0.5f}, { 0.5f, -1.15f, -0.5f},
               { 0.5f,  0.0f,  -0.5f}, { 0.5f,  0.0f,   0.5f},
               {0,0}, {2,0}, {2,0.5f}, {0,0.5f}, curbCol, 0.58f, 0.58f, 0.92f, 0.92f, {1,0,0});
    mb.addQuad({-0.5f, -1.15f,  0.5f}, { 0.5f, -1.15f,  0.5f},
               { 0.5f,  0.0f,   0.5f}, {-0.5f,  0.0f,   0.5f},
               {0,0}, {1,0}, {1,0.5f}, {0,0.5f}, curbCol, 0.58f, 0.58f, 0.92f, 0.92f, {0,0,1});
    mb.addQuad({ 0.5f, -1.15f, -0.5f}, {-0.5f, -1.15f, -0.5f},
               {-0.5f,  0.0f,  -0.5f}, { 0.5f,  0.0f,  -0.5f},
               {0,0}, {1,0}, {1,0.5f}, {0,0.5f}, curbCol, 0.58f, 0.58f, 0.92f, 0.92f, {0,0,-1});
    return std::move(mb.data);
}

MeshData buildSidewalkBlock() {
    MeshBuilder mb;
    mb.addBox({-0.50f, 0.0f, -0.50f}, {0.50f, 0.80f, 0.50f}, {0.90f, 0.89f, 0.87f},
              6.0f, 0.4f, 0.68f, 0.94f, false);
    mb.addFrustum(0.0f, 0.0f, 0.80f, 1.0f, 0.50f, 0.50f, 0.486f, 0.486f,
                  {0.98f, 0.97f, 0.95f}, 6.0f, 0.15f, 0.94f, 1.0f, true, false);
    return std::move(mb.data);
}

// ============================================================================
// 2. Walk-In Furnished Ground-Floor Interior Builder + Exterior Open-Doorway Shell
//    Every building mesh uses indoorBone() inside so gbuffer.frag skips rain puddles
//    and exterior parallax windows across all 250+ city interiors!
// ============================================================================
void addExteriorGroundFloorWalls(MeshBuilder& mb,
                                 float minX, float maxX, float minZ, float maxZ,
                                 float inMaxZ, float y0, float y1, float doorHalfW,
                                 const Vec3& rgb, float uFront, float uSide, float vHeight,
                                 const Vec4& extBone, const Vec3& frameCol,
                                 float aoBot = 0.72f, float aoTop = 0.96f) {
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();
    const float spanX = std::max(maxX - minX, 1e-4f);
    const float fracL = clampf((-doorHalfW - minX) / spanX, 0.0f, 1.0f);
    const float fracR = clampf((doorHalfW - minX) / spanX, 0.0f, 1.0f);
    const float h = y1 - y0;
    const float lintelH = std::min(0.016f, h * 0.12f);
    const float doorTopY = y1 - lintelH;

    // Exterior -Z back, +X right, -X left faces (exact architectural UV mapping!)
    mb.addQuad({maxX, y0, minZ}, {minX, y0, minZ}, {minX, y1, minZ}, {maxX, y1, minZ},
               {0.0f, vHeight}, {uFront, vHeight}, {uFront, 0.0f}, {0.0f, 0.0f},
               rgb, aoBot, aoBot, aoTop, aoTop, {0, 0, -1}, extBone);
    mb.addQuad({maxX, y0, maxZ}, {maxX, y0, minZ}, {maxX, y1, minZ}, {maxX, y1, maxZ},
               {0.0f, vHeight}, {uSide, vHeight}, {uSide, 0.0f}, {0.0f, 0.0f},
               rgb, aoBot, aoBot, aoTop, aoTop, {1, 0, 0}, extBone);
    mb.addQuad({minX, y0, minZ}, {minX, y0, maxZ}, {minX, y1, maxZ}, {minX, y1, minZ},
               {0.0f, vHeight}, {uSide, vHeight}, {uSide, 0.0f}, {0.0f, 0.0f},
               rgb, aoBot, aoBot, aoTop, aoTop, {-1, 0, 0}, extBone);

    // Exterior +Z front-left & front-right piers leaving x in [-doorHalfW, +doorHalfW] open!
    mb.addQuad({minX, y0, maxZ}, {-doorHalfW, y0, maxZ}, {-doorHalfW, y1, maxZ}, {minX, y1, maxZ},
               {0.0f, vHeight}, {uFront * fracL, vHeight}, {uFront * fracL, 0.0f}, {0.0f, 0.0f},
               rgb, aoBot, aoBot, aoTop, aoTop, {0, 0, 1}, extBone);
    mb.addQuad({doorHalfW, y0, maxZ}, {maxX, y0, maxZ}, {maxX, y1, maxZ}, {doorHalfW, y1, maxZ},
               {uFront * fracR, vHeight}, {uFront, vHeight}, {uFront, 0.0f}, {uFront * fracR, 0.0f},
               rgb, aoBot, aoBot, aoTop, aoTop, {0, 0, 1}, extBone);

    // Exterior lintel strip above doorway + solid doorframe jambs & overhead soffit bridging exterior to interior!
    mb.addQuad({-doorHalfW, doorTopY, maxZ}, {doorHalfW, doorTopY, maxZ}, {doorHalfW, y1, maxZ}, {-doorHalfW, y1, maxZ},
               {0.0f, 0.25f}, {1.0f, 0.25f}, {1.0f, 0.0f}, {0.0f, 0.0f},
               frameCol, aoTop * 0.92f, aoTop * 0.92f, aoTop, aoTop, {0, 0, 1}, trim);
    // Left jamb (normal +X), right jamb (normal -X), top lintel soffit (normal -Y), and threshold bridge (normal +Y)
    mb.addQuad({-doorHalfW, y0, inMaxZ}, {-doorHalfW, y0, maxZ}, {-doorHalfW, doorTopY, maxZ}, {-doorHalfW, doorTopY, inMaxZ},
               {0, 0}, {0.25f, 0}, {0.25f, 1.0f}, {0, 1.0f}, frameCol * 0.92f, 0.78f, 0.84f, 0.92f, 0.88f, {1, 0, 0}, inB);
    mb.addQuad({doorHalfW, y0, maxZ}, {doorHalfW, y0, inMaxZ}, {doorHalfW, doorTopY, inMaxZ}, {doorHalfW, doorTopY, maxZ},
               {0, 0}, {0.25f, 0}, {0.25f, 1.0f}, {0, 1.0f}, frameCol * 0.92f, 0.84f, 0.78f, 0.88f, 0.92f, {-1, 0, 0}, inB);
    mb.addQuad({-doorHalfW, doorTopY, maxZ}, {doorHalfW, doorTopY, maxZ}, {doorHalfW, doorTopY, inMaxZ}, {-doorHalfW, doorTopY, inMaxZ},
               {0, 0}, {1.0f, 0}, {1.0f, 0.25f}, {0, 0.25f}, frameCol * 0.86f, 0.82f, 0.82f, 0.76f, 0.76f, {0, -1, 0}, inB);
    const float threshY = y0 + std::min(0.003f, h * 0.018f);
    mb.addQuad({-doorHalfW, threshY, inMaxZ}, {doorHalfW, threshY, inMaxZ}, {doorHalfW, threshY, maxZ}, {-doorHalfW, threshY, maxZ},
               {0, 0}, {1.0f, 0}, {1.0f, 0.25f}, {0, 0.25f}, frameCol * 0.82f, 0.82f, 0.82f, 0.86f, 0.86f, {0, 1, 0}, inB);

    // Subtle proud exterior doorway architrave casing framing the entrance (outside [-doorHalfW, +doorHalfW]!)
    const float casingW = 0.014f;
    mb.addBox({-doorHalfW - casingW, y0, maxZ - 0.002f}, {-doorHalfW, y1, maxZ + 0.010f}, frameCol, 0.15f, 1.0f, 0.78f, 0.96f, false, trim);
    mb.addBox({ doorHalfW, y0, maxZ - 0.002f}, { doorHalfW + casingW, y1, maxZ + 0.010f}, frameCol, 0.15f, 1.0f, 0.78f, 0.96f, false, trim);
    mb.addBox({-doorHalfW - casingW, doorTopY, maxZ - 0.002f}, {doorHalfW + casingW, y1 + 0.004f, maxZ + 0.014f}, frameCol * 1.04f, 1.0f, 0.15f, 0.88f, 1.0f, true, trim);
}

// Builds a complete, rain-proof (indoorBone), walk-in furnished ground-floor room!
// theme: 0=House/Villa, 1=Office/Tower Lobby, 2=Store/Bank/Jewelry, 3=Warehouse, 4=Police HQ, 5=Hospital ER
void addWalkInGroundFloor(MeshBuilder& mb,
                          float minX, float maxX, float minZ, float maxZ,
                          float floorY, float ceilY, float doorHalfW,
                          const Vec3& floorCol, const Vec3& wallCol, const Vec3& ceilCol,
                          int theme) {
    const Vec4 inB = indoorBone();
    const float w = maxX - minX;
    const float d = maxZ - minZ;
    const float h = ceilY - floorY;
    const float t = std::min(0.022f, std::min(w, d) * 0.045f);
    const float slabT = std::min(0.0028f, h * 0.020f);
    const float dhw = std::min(doorHalfW, std::min(-minX, maxX) - t - 0.005f);

    const float fy = floorY + slabT;
    const float cy = ceilY - slabT;
    const float ix0 = minX + t;
    const float ix1 = maxX - t;
    const float iz0 = minZ + t;
    const float iz1 = maxZ - t;
    const float roomW = ix1 - ix0;
    const float roomD = iz1 - iz0;
    const float roomH = cy - fy;
    const float cx = 0.5f * (ix0 + ix1);
    const float cz = 0.5f * (iz0 + iz1);

    // 1. Interior floor slab & ceiling slab (all indoorBone -> dry in rain, zero exterior parallax!)
    mb.addBox({minX, floorY, minZ}, {maxX, fy, maxZ}, floorCol, 4.0f, 4.0f, 0.80f, 0.96f, false, inB);
    mb.addBox({minX, cy, minZ}, {maxX, ceilY, maxZ}, ceilCol, 3.0f, 3.0f, 0.86f, 0.98f, true, inB);

    // 2. Thin interior perimeter wall boxes (facing INWARD into the room with zero overlap!)
    mb.addBox({minX, fy, minZ}, {maxX, cy, iz0}, wallCol, 2.5f, 1.2f, 0.74f, 0.96f, false, inB);         // Back (-Z)
    mb.addBox({minX, fy, iz0}, {ix0, cy, iz1}, wallCol * 0.97f, 2.5f, 1.2f, 0.74f, 0.96f, false, inB);   // Left (-X)
    mb.addBox({ix1, fy, iz0}, {maxX, cy, iz1}, wallCol * 0.97f, 2.5f, 1.2f, 0.74f, 0.96f, false, inB);   // Right (+X)
    mb.addBox({minX, fy, iz1}, {-dhw, cy, maxZ}, wallCol * 0.95f, 1.2f, 1.2f, 0.74f, 0.96f, false, inB); // Front-Left (+Z)
    mb.addBox({ dhw, fy, iz1}, {maxX, cy, maxZ}, wallCol * 0.95f, 1.2f, 1.2f, 0.74f, 0.96f, false, inB); // Front-Right (+Z)

    // Subtle interior baseboard skirting & bright overhead recessed ceiling light panels
    const Vec3 baseCol = wallCol * 0.78f;
    const float baseH = roomH * 0.045f;
    const float baseT = 0.006f;
    mb.addBox({ix0, fy, iz0}, {ix1, fy + baseH, iz0 + baseT}, baseCol, 2.0f, 0.1f, 0.72f, 0.88f, false, inB);
    mb.addBox({ix0, fy, iz0 + baseT}, {ix0 + baseT, fy + baseH, iz1}, baseCol, 2.0f, 0.1f, 0.72f, 0.88f, false, inB);
    mb.addBox({ix1 - baseT, fy, iz0 + baseT}, {ix1, fy + baseH, iz1}, baseCol, 2.0f, 0.1f, 0.72f, 0.88f, false, inB);
    const Vec3 ceilLight{1.0f, 0.97f, 0.88f};
    mb.addBox({cx - roomW * 0.18f, cy - roomH * 0.018f, cz - roomD * 0.16f},
              {cx + roomW * 0.18f, cy, cz + roomD * 0.16f}, ceilLight, 1.0f, 1.0f, 1.0f, 1.0f, true, inB);

    // 3. Contextual Interior Furniture by theme (every single vertex tagged indoorBone()!)
    if (theme == 0) {
        // ---- THEME 0: Cozy Furnished House / Villa Living & Kitchen ----
        const Vec3 rugBorder{0.62f, 0.28f, 0.22f};
        const Vec3 rugCenter{0.86f, 0.78f, 0.64f};
        const Vec3 sofaCol{0.34f, 0.44f, 0.52f};
        const Vec3 pillowCol{0.88f, 0.64f, 0.30f};
        const Vec3 walnutWood{0.42f, 0.26f, 0.16f};
        const Vec3 oakWood{0.62f, 0.42f, 0.25f};
        const Vec3 tvDark{0.10f, 0.12f, 0.15f};
        const Vec3 cabCream{0.90f, 0.88f, 0.82f};
        const Vec3 counterStone{0.78f, 0.76f, 0.72f};
        const Vec3 lampBrass{0.84f, 0.68f, 0.30f};
        const Vec3 lampShade{0.98f, 0.92f, 0.76f};

        // Woven living-room area rug (left-front lounge zone)
        mb.addBox({ix0 + roomW * 0.05f, fy, cz - roomD * 0.12f},
                  {cx - roomW * 0.02f, fy + roomH * 0.008f, iz1 - roomD * 0.14f}, rugBorder, 2.0f, 2.0f, 0.86f, 0.96f, false, inB);
        mb.addBox({ix0 + roomW * 0.08f, fy + roomH * 0.008f, cz - roomD * 0.08f},
                  {cx - roomW * 0.05f, fy + roomH * 0.013f, iz1 - roomD * 0.18f}, rugCenter, 2.0f, 2.0f, 0.90f, 0.98f, false, inB);

        // L-shaped plush sofa along left wall & rear lounge edge
        float sx0 = ix0 + roomW * 0.03f, sx1 = ix0 + roomW * 0.18f;
        float sz0 = cz - roomD * 0.10f, sz1 = iz1 - roomD * 0.16f;
        mb.addBox({sx0, fy, sz0}, {sx1, fy + roomH * 0.15f, sz1}, sofaCol, 1.5f, 0.5f, 0.74f, 0.94f, false, inB);
        mb.addBox({sx0, fy + roomH * 0.15f, sz0}, {sx0 + roomW * 0.05f, fy + roomH * 0.30f, sz1}, sofaCol * 0.94f, 1.5f, 0.5f, 0.80f, 0.96f, false, inB);
        // L-return chaise wing extending inward along sz0
        mb.addBox({sx1, fy, sz0}, {ix0 + roomW * 0.34f, fy + roomH * 0.15f, sz0 + roomD * 0.16f}, sofaCol, 1.0f, 0.5f, 0.74f, 0.94f, false, inB);
        mb.addBox({sx1, fy + roomH * 0.15f, sz0}, {ix0 + roomW * 0.34f, fy + roomH * 0.30f, sz0 + roomD * 0.05f}, sofaCol * 0.94f, 1.0f, 0.5f, 0.80f, 0.96f, false, inB);
        // Throw pillows
        mb.addBox({sx0 + roomW * 0.055f, fy + roomH * 0.15f, sz0 + roomD * 0.06f},
                  {sx0 + roomW * 0.10f, fy + roomH * 0.25f, sz0 + roomD * 0.14f}, pillowCol, 0.4f, 0.4f, 0.86f, 1.0f, false, inB);

        // Wooden coffee table in front of sofa
        float tx0 = ix0 + roomW * 0.23f, tx1 = ix0 + roomW * 0.36f;
        float tz0 = cz + roomD * 0.08f, tz1 = cz + roomD * 0.26f;
        mb.addBox({tx0, fy + roomH * 0.12f, tz0}, {tx1, fy + roomH * 0.15f, tz1}, walnutWood, 1.0f, 0.3f, 0.82f, 0.98f, true, inB);
        for (float lx : {tx0 + 0.012f, tx1 - 0.012f}) {
            for (float lz : {tz0 + 0.012f, tz1 - 0.012f}) {
                mb.addBox({lx - 0.008f, fy, lz - 0.008f}, {lx + 0.008f, fy + roomH * 0.12f, lz + 0.008f}, walnutWood * 0.85f, 0.2f, 0.4f, 0.72f, 0.88f, false, inB);
            }
        }

        // TV credenza + flatscreen TV against right-front wall
        float cx0 = ix1 - roomW * 0.14f, cx1 = ix1 - roomW * 0.02f;
        float cz0 = cz + roomD * 0.04f, cz1 = iz1 - roomD * 0.16f;
        mb.addBox({cx0, fy, cz0}, {cx1, fy + roomH * 0.17f, cz1}, walnutWood, 1.0f, 0.5f, 0.74f, 0.94f, false, inB);
        mb.addBox({cx1 - roomW * 0.055f, fy + roomH * 0.17f, cz0 + roomD * 0.05f},
                  {cx1 - roomW * 0.030f, fy + roomH * 0.42f, cz1 - roomD * 0.05f}, tvDark, 0.5f, 0.5f, 0.82f, 0.98f, true, inB);

        // Dining table + 2 chairs in right-mid zone
        float dx0 = cx + roomW * 0.10f, dx1 = ix1 - roomW * 0.08f;
        float dz0 = iz0 + roomD * 0.24f, dz1 = cz - roomD * 0.02f;
        mb.addBox({dx0, fy + roomH * 0.23f, dz0}, {dx1, fy + roomH * 0.26f, dz1}, oakWood, 1.0f, 0.3f, 0.82f, 0.98f, true, inB);
        for (float lx : {dx0 + 0.015f, dx1 - 0.015f}) {
            for (float lz : {dz0 + 0.015f, dz1 - 0.015f}) {
                mb.addBox({lx - 0.008f, fy, lz - 0.008f}, {lx + 0.008f, fy + roomH * 0.23f, lz + 0.008f}, oakWood * 0.86f, 0.2f, 0.5f, 0.72f, 0.90f, false, inB);
            }
        }
        // 2 Dining chairs flanking table along Z
        for (float sgn : {-1.0f, 1.0f}) {
            float chZ = (sgn < 0.0f) ? (dz0 - roomD * 0.045f) : (dz1 + roomD * 0.045f);
            float chX = 0.5f * (dx0 + dx1);
            mb.addBox({chX - roomW * 0.05f, fy + roomH * 0.14f, chZ - roomD * 0.035f},
                      {chX + roomW * 0.05f, fy + roomH * 0.165f, chZ + roomD * 0.035f}, oakWood * 0.95f, 0.4f, 0.2f, 0.80f, 0.96f, true, inB);
            mb.addBox({chX - roomW * 0.048f, fy, chZ - roomD * 0.03f},
                      {chX + roomW * 0.048f, fy + roomH * 0.14f, chZ + roomD * 0.03f}, oakWood * 0.78f, 0.4f, 0.4f, 0.70f, 0.86f, false, inB);
            float bkZ = chZ + sgn * roomD * 0.028f;
            mb.addBox({chX - roomW * 0.05f, fy + roomH * 0.165f, bkZ - 0.007f},
                      {chX + roomW * 0.05f, fy + roomH * 0.31f, bkZ + 0.007f}, oakWood, 0.4f, 0.5f, 0.82f, 0.96f, false, inB);
        }

        // Warm standing floor lamp in back-left corner
        Vec3 lampPos{ix0 + roomW * 0.08f, fy, iz0 + roomD * 0.24f};
        mb.addCylinder(lampPos, lampPos + Vec3{0.0f, roomH * 0.03f, 0.0f}, 0.028f, 0.022f, 10, lampBrass, false, true, 0.80f, 0.96f, 1.0f, inB, inB);
        mb.addCylinder(lampPos + Vec3{0.0f, roomH * 0.03f, 0.0f}, lampPos + Vec3{0.0f, roomH * 0.48f, 0.0f}, 0.008f, 0.007f, 8, lampBrass, false, false, 0.84f, 0.98f, 1.0f, inB, inB);
        mb.addCylinder(lampPos + Vec3{0.0f, roomH * 0.45f, 0.0f}, lampPos + Vec3{0.0f, roomH * 0.60f, 0.0f}, 0.045f, 0.030f, 12, lampShade, false, true, 0.96f, 1.0f, 1.0f, inB, inB);

        // Kitchen counter & upper cabinets along back wall (-Z)
        float kz1 = iz0 + roomD * 0.17f;
        mb.addBox({ix0 + roomW * 0.04f, fy, iz0 + 0.004f}, {ix1 - roomW * 0.04f, fy + roomH * 0.28f, kz1}, cabCream, 2.5f, 0.8f, 0.74f, 0.94f, false, inB);
        mb.addBox({ix0 + roomW * 0.03f, fy + roomH * 0.28f, iz0 + 0.004f}, {ix1 - roomW * 0.03f, fy + roomH * 0.31f, kz1 + 0.012f}, counterStone, 2.5f, 0.2f, 0.86f, 0.98f, true, inB);
        mb.addBox({cx - roomW * 0.10f, fy + roomH * 0.31f, iz0 + roomD * 0.04f}, {cx + roomW * 0.10f, fy + roomH * 0.322f, kz1 - roomD * 0.03f}, {0.62f, 0.65f, 0.68f}, 0.5f, 0.2f, 0.82f, 0.96f, false, inB);
        mb.addBox({ix0 + roomW * 0.06f, fy + roomH * 0.56f, iz0 + 0.004f}, {ix1 - roomW * 0.06f, fy + roomH * 0.82f, iz0 + roomD * 0.11f}, cabCream * 0.96f, 2.0f, 0.6f, 0.80f, 0.96f, true, inB);
    } else if (theme == 1) {
        // ---- THEME 1: Grand Office / Skyscraper Marble Lobby ----
        const Vec3 deskWood{0.28f, 0.18f, 0.12f};
        const Vec3 marbleTop{0.92f, 0.91f, 0.88f};
        const Vec3 bronzeDoor{0.54f, 0.40f, 0.22f};
        const Vec3 bronzeFrame{0.78f, 0.62f, 0.30f};
        const Vec3 glowInd{1.0f, 0.88f, 0.55f};
        const Vec3 leather{0.22f, 0.20f, 0.19f};
        const Vec3 planterStone{0.74f, 0.73f, 0.70f};
        const Vec3 plantGreen{0.24f, 0.50f, 0.24f};

        // Curved / 3-segment grand reception desk centered slightly back of mid-lobby
        float rz = cz - roomD * 0.08f;
        mb.addBox({cx - roomW * 0.20f, fy, rz - roomD * 0.06f}, {cx + roomW * 0.20f, fy + roomH * 0.28f, rz + roomD * 0.06f}, deskWood, 2.0f, 0.6f, 0.74f, 0.94f, false, inB);
        mb.addBox({cx - roomW * 0.22f, fy + roomH * 0.28f, rz - roomD * 0.075f}, {cx + roomW * 0.22f, fy + roomH * 0.315f, rz + roomD * 0.075f}, marbleTop, 2.0f, 0.2f, 0.88f, 1.0f, true, inB);
        for (float sx : {-1.0f, 1.0f}) {
            mb.addBox({cx + sx * roomW * 0.20f - roomW * 0.05f, fy, rz - roomD * 0.12f},
                      {cx + sx * roomW * 0.20f + roomW * 0.05f, fy + roomH * 0.28f, rz + roomD * 0.05f}, deskWood * 0.96f, 0.6f, 0.6f, 0.74f, 0.94f, false, inB);
            mb.addBox({cx + sx * roomW * 0.10f - roomW * 0.04f, fy + roomH * 0.315f, rz - roomD * 0.02f},
                      {cx + sx * roomW * 0.10f + roomW * 0.04f, fy + roomH * 0.43f, rz + roomD * 0.01f}, {0.14f, 0.16f, 0.20f}, 0.3f, 0.3f, 0.84f, 0.98f, true, inB);
        }

        // Glowing bronze elevator bank doors (3 bays) along back wall
        for (int e = -1; e <= 1; ++e) {
            float ex = cx + float(e) * roomW * 0.24f;
            float ew = roomW * 0.085f;
            mb.addBox({ex - ew - 0.012f, fy, iz0 + 0.002f}, {ex + ew + 0.012f, fy + roomH * 0.76f, iz0 + 0.022f}, bronzeFrame, 0.8f, 1.2f, 0.80f, 0.98f, false, inB);
            mb.addBox({ex - ew, fy, iz0 + 0.018f}, {ex - 0.004f, fy + roomH * 0.72f, iz0 + 0.028f}, bronzeDoor, 0.5f, 1.0f, 0.76f, 0.94f, false, inB);
            mb.addBox({ex + 0.004f, fy, iz0 + 0.018f}, {ex + ew, fy + roomH * 0.72f, iz0 + 0.028f}, bronzeDoor, 0.5f, 1.0f, 0.76f, 0.94f, false, inB);
            mb.addBox({ex - ew * 0.45f, fy + roomH * 0.77f, iz0 + 0.014f}, {ex + ew * 0.45f, fy + roomH * 0.83f, iz0 + 0.030f}, glowInd, 0.4f, 0.2f, 1.0f, 1.0f, false, inB);
        }

        // Waiting lounge benches along left & right walls
        for (float sx : {-1.0f, 1.0f}) {
            float bx = (sx < 0.0f) ? (ix0 + roomW * 0.09f) : (ix1 - roomW * 0.09f);
            mb.addBox({bx - roomW * 0.055f, fy + roomH * 0.13f, cz - roomD * 0.12f},
                      {bx + roomW * 0.055f, fy + roomH * 0.18f, cz + roomD * 0.20f}, leather, 0.8f, 1.5f, 0.80f, 0.96f, true, inB);
            mb.addBox({bx - roomW * 0.045f, fy, cz - roomD * 0.09f},
                      {bx + roomW * 0.045f, fy + roomH * 0.13f, cz + roomD * 0.17f}, {0.36f, 0.38f, 0.42f}, 0.6f, 0.6f, 0.70f, 0.86f, false, inB);
        }

        // Indoor stone planter boxes with sculpted foliage flanking the entrance
        for (float sx : {-1.0f, 1.0f}) {
            float px = sx * (dhw + roomW * 0.12f);
            px = clampf(px, ix0 + roomW * 0.08f, ix1 - roomW * 0.08f);
            float pz = iz1 - roomD * 0.11f;
            mb.addBox({px - roomW * 0.055f, fy, pz - roomD * 0.055f}, {px + roomW * 0.055f, fy + roomH * 0.19f, pz + roomD * 0.055f}, planterStone, 0.6f, 0.6f, 0.76f, 0.94f, false, inB);
            mb.addEllipsoid({px, fy + roomH * 0.31f, pz}, {roomW * 0.065f, roomH * 0.14f, roomD * 0.065f}, 6, 8, plantGreen, 0.08f, 51u, 0.74f, 0.98f, inB);
        }
    } else if (theme == 2) {
        // ---- THEME 2: Store / Bank / Jewelry Showroom ----
        const Vec3 counterWood{0.34f, 0.22f, 0.14f};
        const Vec3 marbleTop{0.94f, 0.92f, 0.88f};
        const Vec3 goldTrim{0.88f, 0.72f, 0.28f};
        const Vec3 vaultSteel{0.34f, 0.38f, 0.44f};
        const Vec3 shelfWood{0.54f, 0.40f, 0.26f};
        const Vec3 glassCase{0.72f, 0.84f, 0.92f};

        // Main customer service / teller / checkout counter spanning rear-center
        float czC = cz - roomD * 0.14f;
        mb.addBox({cx - roomW * 0.30f, fy, czC - roomD * 0.055f}, {cx + roomW * 0.30f, fy + roomH * 0.29f, czC + roomD * 0.055f}, counterWood, 2.5f, 0.6f, 0.74f, 0.94f, false, inB);
        mb.addBox({cx - roomW * 0.315f, fy + roomH * 0.29f, czC - roomD * 0.07f}, {cx + roomW * 0.315f, fy + roomH * 0.325f, czC + roomD * 0.07f}, marbleTop, 2.5f, 0.2f, 0.88f, 1.0f, true, inB);
        // Brass/steel checkout terminals on counter
        for (float tx : {-0.14f, 0.14f}) {
            mb.addBox({cx + tx * roomW - roomW * 0.038f, fy + roomH * 0.325f, czC - roomD * 0.02f},
                      {cx + tx * roomW + roomW * 0.038f, fy + roomH * 0.42f, czC + roomD * 0.025f}, {0.18f, 0.20f, 0.24f}, 0.3f, 0.3f, 0.82f, 0.96f, true, inB);
        }

        // Display cases & product shelving along both left and right walls
        const Vec3 goodsCols[3] = {{0.82f, 0.24f, 0.20f}, {0.22f, 0.56f, 0.80f}, {0.90f, 0.74f, 0.24f}};
        for (float sx : {-1.0f, 1.0f}) {
            float wx0 = (sx < 0.0f) ? (ix0 + 0.004f) : (ix1 - roomW * 0.13f);
            float wx1 = (sx < 0.0f) ? (ix0 + roomW * 0.13f) : (ix1 - 0.004f);
            // Lower showcase cabinet + glass vitrine top + stocked shelves
            mb.addBox({wx0, fy, cz - roomD * 0.02f}, {wx1, fy + roomH * 0.24f, iz1 - roomD * 0.14f}, shelfWood, 1.5f, 0.5f, 0.74f, 0.94f, false, inB);
            mb.addBox({wx0 + 0.006f, fy + roomH * 0.24f, cz}, {wx1 - 0.006f, fy + roomH * 0.38f, iz1 - roomD * 0.16f}, glassCase, 1.2f, 0.4f, 0.88f, 1.0f, true, inB);
            // Sparkling jewel/merchandise items inside display case
            for (int k = 0; k < 3; ++k) {
                float gz = lerpf(cz + roomD * 0.06f, iz1 - roomD * 0.22f, float(k) / 2.0f);
                mb.addBox({0.5f * (wx0 + wx1) - roomW * 0.025f, fy + roomH * 0.25f, gz - roomD * 0.03f},
                          {0.5f * (wx0 + wx1) + roomW * 0.025f, fy + roomH * 0.31f, gz + roomD * 0.03f}, goodsCols[k], 0.3f, 0.3f, 0.90f, 1.0f, false, inB);
            }
            // Tall back-side wall shelving rack
            mb.addBox({wx0, fy, iz0 + roomD * 0.05f}, {wx1, fy + roomH * 0.72f, cz - roomD * 0.08f}, shelfWood * 0.92f, 1.0f, 1.5f, 0.74f, 0.94f, false, inB);
        }

        // Back-wall circular brushed-steel & gold Bank Vault Door / Showcase Focal Frame
        mb.addBox({cx - roomW * 0.18f, fy, iz0 + 0.004f}, {cx + roomW * 0.18f, fy + roomH * 0.74f, iz0 + 0.032f}, vaultSteel, 0.8f, 1.0f, 0.76f, 0.96f, false, inB);
        float vr = std::min(roomW * 0.12f, roomH * 0.28f);
        mb.addCylinder({cx, fy + roomH * 0.38f, iz0 + 0.032f}, {cx, fy + roomH * 0.38f, iz0 + 0.056f}, vr, vr, 16, goldTrim, false, true, 0.88f, 1.0f, 1.0f, inB, inB);
    } else if (theme == 3) {
        // ---- THEME 3: Industrial Warehouse Freight Bay ----
        const Vec3 rackOrange{0.86f, 0.42f, 0.12f};
        const Vec3 rackSteel{0.28f, 0.32f, 0.38f};
        const Vec3 palletWood{0.66f, 0.50f, 0.30f};
        const Vec3 crateTan{0.76f, 0.62f, 0.42f};
        const Vec3 crateBlue{0.26f, 0.44f, 0.64f};

        // Tall 3-tier industrial steel storage racking along both left & right walls (wide open center bay!)
        for (float sx : {-1.0f, 1.0f}) {
            float rx0 = (sx < 0.0f) ? (ix0 + 0.008f) : (ix1 - roomW * 0.19f);
            float rx1 = (sx < 0.0f) ? (ix0 + roomW * 0.19f) : (ix1 - 0.008f);
            // Vertical steel rack uprights
            for (float fz : {0.10f, 0.42f, 0.74f}) {
                float pz = iz0 + roomD * fz;
                mb.addBox({rx0, fy, pz - 0.010f}, {rx0 + 0.018f, fy + roomH * 0.82f, pz + 0.010f}, rackSteel, 0.2f, 1.5f, 0.72f, 0.94f, false, inB);
                mb.addBox({rx1 - 0.018f, fy, pz - 0.010f}, {rx1, fy + roomH * 0.82f, pz + 0.010f}, rackSteel, 0.2f, 1.5f, 0.72f, 0.94f, false, inB);
            }
            // 3 Horizontal safety-orange shelf beams + stacked freight boxes on each tier
            for (int tier = 0; tier < 3; ++tier) {
                float sy = fy + roomH * (0.24f + float(tier) * 0.26f);
                mb.addBox({rx0, sy, iz0 + roomD * 0.08f}, {rx1, sy + roomH * 0.032f, iz0 + roomD * 0.76f}, rackOrange, 1.5f, 0.2f, 0.82f, 0.98f, true, inB);
                for (int b = 0; b < 2; ++b) {
                    float bz0 = iz0 + roomD * (0.14f + float(b) * 0.32f);
                    float bz1 = bz0 + roomD * 0.24f;
                    Vec3 boxC = ((tier + b) & 1) ? crateTan : crateBlue;
                    mb.addBox({rx0 + 0.014f, sy + roomH * 0.032f, bz0}, {rx1 - 0.014f, sy + roomH * 0.21f, bz1}, boxC, 0.8f, 0.6f, 0.78f, 0.96f, false, inB);
                }
            }
        }

        // Stacked wooden freight pallets & crates along the back wall
        for (int p = -1; p <= 1; ++p) {
            float px = cx + float(p) * roomW * 0.22f;
            float pz0 = iz0 + roomD * 0.04f, pz1 = iz0 + roomD * 0.22f;
            mb.addBox({px - roomW * 0.085f, fy, pz0}, {px + roomW * 0.085f, fy + roomH * 0.045f, pz1}, palletWood, 1.0f, 0.2f, 0.70f, 0.90f, false, inB);
            mb.addBox({px - roomW * 0.075f, fy + roomH * 0.045f, pz0 + 0.010f}, {px + roomW * 0.075f, fy + roomH * 0.28f, pz1 - 0.010f},
                      (p == 0) ? crateBlue : crateTan, 1.0f, 0.8f, 0.76f, 0.96f, false, inB);
            if (p != 0) {
                mb.addBox({px - roomW * 0.060f, fy + roomH * 0.28f, pz0 + 0.020f}, {px + roomW * 0.060f, fy + roomH * 0.48f, pz1 - 0.020f},
                          crateTan * 0.92f, 0.8f, 0.6f, 0.80f, 0.98f, false, inB);
            }
        }
    } else if (theme == 4) {
        // ---- THEME 4: Police HQ Precinct Lobby ----
        const Vec3 policeNavy{0.10f, 0.20f, 0.40f};
        const Vec3 oakDesk{0.48f, 0.34f, 0.20f};
        const Vec3 goldCrest{0.95f, 0.78f, 0.22f};
        const Vec3 steelDark{0.22f, 0.25f, 0.30f};

        // Front booking / dispatch desk facing the entrance
        float dz = cz - roomD * 0.10f;
        mb.addBox({cx - roomW * 0.28f, fy, dz - roomD * 0.06f}, {cx + roomW * 0.28f, fy + roomH * 0.30f, dz + roomD * 0.06f}, policeNavy, 2.0f, 0.6f, 0.74f, 0.94f, false, inB);
        mb.addBox({cx - roomW * 0.295f, fy + roomH * 0.30f, dz - roomD * 0.075f}, {cx + roomW * 0.295f, fy + roomH * 0.335f, dz + roomD * 0.075f}, oakDesk, 2.0f, 0.2f, 0.86f, 0.98f, true, inB);
        // Dispatch computer screens on desk
        for (float mx : {-0.13f, 0.13f}) {
            mb.addBox({cx + mx * roomW - roomW * 0.042f, fy + roomH * 0.335f, dz - roomD * 0.02f},
                      {cx + mx * roomW + roomW * 0.042f, fy + roomH * 0.46f, dz + roomD * 0.015f}, steelDark, 0.3f, 0.3f, 0.82f, 0.96f, true, inB);
        }

        // Waiting / holding benches along left & right side walls
        for (float sx : {-1.0f, 1.0f}) {
            float bx = (sx < 0.0f) ? (ix0 + roomW * 0.09f) : (ix1 - roomW * 0.09f);
            mb.addBox({bx - roomW * 0.055f, fy + roomH * 0.14f, cz - roomD * 0.08f},
                      {bx + roomW * 0.055f, fy + roomH * 0.175f, cz + roomD * 0.22f}, oakDesk, 0.8f, 1.5f, 0.82f, 0.98f, true, inB);
            mb.addBox({bx - roomW * 0.045f, fy, cz - roomD * 0.04f},
                      {bx + roomW * 0.045f, fy + roomH * 0.14f, cz + roomD * 0.18f}, steelDark, 0.5f, 0.5f, 0.70f, 0.88f, false, inB);
        }

        // Precinct Emblem Honor Panel on back wall + flanking filing cabinets
        mb.addBox({cx - roomW * 0.22f, fy + roomH * 0.28f, iz0 + 0.004f}, {cx + roomW * 0.22f, fy + roomH * 0.78f, iz0 + 0.026f}, policeNavy, 1.0f, 1.0f, 0.82f, 0.98f, false, inB);
        mb.addBox({cx - roomW * 0.075f, fy + roomH * 0.42f, iz0 + 0.024f}, {cx + roomW * 0.075f, fy + roomH * 0.64f, iz0 + 0.040f}, goldCrest, 0.5f, 0.5f, 0.92f, 1.0f, false, inB);
        for (float sx : {-1.0f, 1.0f}) {
            float fx = cx + sx * roomW * 0.34f;
            mb.addBox({fx - roomW * 0.065f, fy, iz0 + 0.008f}, {fx + roomW * 0.065f, fy + roomH * 0.52f, iz0 + roomD * 0.14f}, steelDark * 1.4f, 0.5f, 1.0f, 0.74f, 0.94f, false, inB);
        }
    } else if (theme == 5) {
        // ---- THEME 5: Hospital ER Clinical Lobby & Triage ----
        const Vec3 clinicalWhite{0.96f, 0.98f, 0.99f};
        const Vec3 medTeal{0.16f, 0.58f, 0.64f};
        const Vec3 medRed{0.88f, 0.14f, 0.16f};
        const Vec3 sheetBlue{0.76f, 0.88f, 0.92f};
        const Vec3 curtainCol{0.84f, 0.92f, 0.92f};
        const Vec3 monitorGlow{0.18f, 0.88f, 0.82f};
        const Vec3 chromeSteel{0.76f, 0.80f, 0.84f};

        // Teal hygienic dado stripe around interior walls
        mb.addBox({ix0, fy + roomH * 0.32f, iz0}, {ix1, fy + roomH * 0.38f, iz0 + 0.008f}, medTeal, 3.0f, 0.15f, 0.86f, 0.98f, false, inB);
        mb.addBox({ix0, fy + roomH * 0.32f, iz0 + 0.008f}, {ix0 + 0.008f, fy + roomH * 0.38f, iz1}, medTeal, 3.0f, 0.15f, 0.86f, 0.98f, false, inB);
        mb.addBox({ix1 - 0.008f, fy + roomH * 0.32f, iz0 + 0.008f}, {ix1, fy + roomH * 0.38f, iz1}, medTeal, 3.0f, 0.15f, 0.86f, 0.98f, false, inB);

        // Curved / angled nurse triage reception desk near back-center
        float nz = iz0 + roomD * 0.24f;
        mb.addBox({cx - roomW * 0.22f, fy, nz - roomD * 0.055f}, {cx + roomW * 0.22f, fy + roomH * 0.28f, nz + roomD * 0.055f}, clinicalWhite, 2.0f, 0.6f, 0.80f, 0.96f, false, inB);
        mb.addBox({cx - roomW * 0.225f, fy + roomH * 0.14f, nz + roomD * 0.052f}, {cx + roomW * 0.225f, fy + roomH * 0.22f, nz + roomD * 0.064f}, medTeal, 2.0f, 0.2f, 0.88f, 1.0f, false, inB);
        mb.addBox({cx - roomW * 0.24f, fy + roomH * 0.28f, nz - roomD * 0.07f}, {cx + roomW * 0.24f, fy + roomH * 0.315f, nz + roomD * 0.07f}, clinicalWhite * 0.96f, 2.0f, 0.2f, 0.88f, 1.0f, true, inB);
        // Back wall red medical cross emblem behind nurse triage station
        mb.addBox({cx - roomW * 0.022f, fy + roomH * 0.44f, iz0 + 0.006f}, {cx + roomW * 0.022f, fy + roomH * 0.72f, iz0 + 0.020f}, medRed, 0.2f, 0.6f, 0.92f, 1.0f, false, inB);
        mb.addBox({cx - roomW * 0.068f, fy + roomH * 0.54f, iz0 + 0.006f}, {cx + roomW * 0.068f, fy + roomH * 0.62f, iz0 + 0.020f}, medRed, 0.6f, 0.2f, 0.92f, 1.0f, false, inB);

        // 2 Hospital gurney beds with privacy dividers & medical monitor consoles on left & right bays!
        for (float sx : {-1.0f, 1.0f}) {
            float bx = (sx < 0.0f) ? (ix0 + roomW * 0.14f) : (ix1 - roomW * 0.14f);
            float bz0 = cz - roomD * 0.06f, bz1 = cz + roomD * 0.24f;
            // Steel gurney frame & legs
            mb.addBox({bx - roomW * 0.08f, fy + roomH * 0.16f, bz0}, {bx + roomW * 0.08f, fy + roomH * 0.20f, bz1}, chromeSteel, 0.8f, 0.8f, 0.78f, 0.96f, true, inB);
            mb.addBox({bx - roomW * 0.07f, fy, bz0 + 0.015f}, {bx + roomW * 0.07f, fy + roomH * 0.16f, bz0 + 0.035f}, chromeSteel * 0.86f, 0.4f, 0.4f, 0.70f, 0.88f, false, inB);
            mb.addBox({bx - roomW * 0.07f, fy, bz1 - 0.035f}, {bx + roomW * 0.07f, fy + roomH * 0.16f, bz1 - 0.015f}, chromeSteel * 0.86f, 0.4f, 0.4f, 0.70f, 0.88f, false, inB);
            // White mattress, pillow & teal patient blanket
            mb.addBox({bx - roomW * 0.082f, fy + roomH * 0.20f, bz0}, {bx + roomW * 0.082f, fy + roomH * 0.26f, bz1}, clinicalWhite, 1.0f, 1.0f, 0.86f, 1.0f, false, inB);
            mb.addBox({bx - roomW * 0.062f, fy + roomH * 0.26f, bz0 + 0.012f}, {bx + roomW * 0.062f, fy + roomH * 0.305f, bz0 + roomD * 0.075f}, clinicalWhite, 0.5f, 0.3f, 0.90f, 1.0f, false, inB);
            mb.addBox({bx - roomW * 0.084f, fy + roomH * 0.255f, bz0 + roomD * 0.10f}, {bx + roomW * 0.084f, fy + roomH * 0.285f, bz1 - 0.008f}, sheetBlue, 0.8f, 0.8f, 0.86f, 0.98f, false, inB);
            // Standing privacy curtain divider screen beside gurney
            float divX = (sx < 0.0f) ? (bx + roomW * 0.11f) : (bx - roomW * 0.11f);
            mb.addBox({divX - 0.008f, fy + roomH * 0.06f, bz0 - 0.02f}, {divX + 0.008f, fy + roomH * 0.62f, bz1 + 0.02f}, curtainCol, 0.4f, 1.5f, 0.82f, 0.98f, true, inB);
            // Medical vitals monitor console stand next to headboard
            float mx = (sx < 0.0f) ? (ix0 + roomW * 0.055f) : (ix1 - roomW * 0.055f);
            float mz = bz0 - roomD * 0.06f;
            mb.addBox({mx - 0.026f, fy, mz - 0.026f}, {mx + 0.026f, fy + roomH * 0.32f, mz + 0.026f}, chromeSteel, 0.3f, 0.6f, 0.76f, 0.94f, false, inB);
            mb.addBox({mx - 0.036f, fy + roomH * 0.32f, mz - 0.022f}, {mx + 0.036f, fy + roomH * 0.45f, mz + 0.022f}, {0.16f, 0.20f, 0.24f}, 0.3f, 0.3f, 0.84f, 0.98f, true, inB);
            mb.addBox({mx - 0.028f, fy + roomH * 0.34f, mz + 0.018f}, {mx + 0.028f, fy + roomH * 0.43f, mz + 0.028f}, monitorGlow, 0.2f, 0.2f, 1.0f, 1.0f, false, inB);
        }
    }
}

// ============================================================================
// 2b. Upgraded Skyscrapers, Midrise, Villa, Warehouse & Bank/Jewelry/Corner Stores
//     All unit-normalized X,Z in [-0.5..+0.5], Y in [0..1] with walk-in ground floors!
// ============================================================================
MeshData buildSkyscraperTower() {
    MeshBuilder mb;
    const Vec3 stoneTrim{0.78f, 0.80f, 0.84f};
    const Vec3 facadeMain{1.0f, 1.0f, 1.0f};
    const Vec3 darkMetal{0.26f, 0.30f, 0.36f};
    const Vec4 trim = solidTrimBone();

    // Walk-in grand marble tower lobby (y in [0, 0.085], doorHalfW = 0.15, theme = 1!)
    addExteriorGroundFloorWalls(mb, -0.50f, 0.50f, -0.50f, 0.50f, 0.478f, 0.00f, 0.085f, 0.15f,
                                facadeMain, 3.0f, 3.0f, 1.0f, rigidBone(), stoneTrim * 0.92f, 0.72f, 0.94f);
    addWalkInGroundFloor(mb, -0.478f, 0.478f, -0.478f, 0.478f, 0.00f, 0.085f, 0.15f,
                         {0.82f, 0.80f, 0.76f}, {0.90f, 0.88f, 0.84f}, {0.95f, 0.94f, 0.92f}, 1);
    mb.addBox({-0.525f, 0.085f, -0.525f}, {0.525f, 0.102f, 0.525f}, stoneTrim * 0.96f, 2.0f, 0.2f, 0.86f, 1.0f, true, trim);

    // Lower tower shaft with crisp integer 3x5 window-bay UVs
    mb.addArchitecturalBox({-0.45f, 0.104f, -0.45f}, {0.45f, 0.438f, 0.45f}, facadeMain, 3.0f, 3.0f, 5.0f, 0.78f, 0.96f);

    // Sculpted solid stone vertical corner pilasters (solidTrimBone -> NEVER projects glowing interiors!)
    for (int sx : {-1, 1}) {
        for (int sz : {-1, 1}) {
            float px = float(sx) * 0.456f;
            float pz = float(sz) * 0.456f;
            mb.addBox({px - 0.032f, 0.104f, pz - 0.032f}, {px + 0.032f, 0.438f, pz + 0.032f},
                      stoneTrim, 0.4f, 3.0f, 0.76f, 0.96f, true, trim);
            float mx = float(sx) * 0.436f;
            float mz = float(sz) * 0.436f;
            mb.addBox({mx - 0.028f, 0.497f, mz - 0.028f}, {mx + 0.028f, 0.678f, mz + 0.028f},
                      stoneTrim, 0.4f, 2.0f, 0.82f, 0.98f, true, trim);
        }
    }

    // Recessed mechanical louver floor + overhanging cornice belt (solid trim + solid undersides!)
    mb.addArchitecturalBox({-0.42f, 0.440f, -0.42f}, {0.42f, 0.473f, 0.42f}, darkMetal, 2.0f, 2.0f, 0.5f, 0.62f, 0.80f, false, trim);
    mb.addBox({-0.475f, 0.475f, -0.475f}, {0.475f, 0.495f, 0.475f}, stoneTrim, 2.0f, 0.25f, 0.86f, 0.98f, true, trim);

    // Middle shaft (3x3 window tiles)
    mb.addArchitecturalBox({-0.43f, 0.497f, -0.43f}, {0.43f, 0.678f, 0.43f}, facadeMain, 3.0f, 3.0f, 3.0f, 0.84f, 0.98f);
    mb.addBox({-0.465f, 0.680f, -0.465f}, {0.465f, 0.700f, 0.465f}, stoneTrim, 2.0f, 0.25f, 0.88f, 1.0f, true, trim);

    // Upper Art-Deco setback tier (2x2 window tiles)
    mb.addArchitecturalBox({-0.34f, 0.702f, -0.34f}, {0.34f, 0.858f, 0.34f}, facadeMain, 2.0f, 2.0f, 2.0f, 0.88f, 1.0f);
    mb.addBox({-0.375f, 0.860f, -0.375f}, {0.375f, 0.885f, 0.375f}, stoneTrim, 1.5f, 0.2f, 0.90f, 1.0f, true, trim);

    // Stepped crown lantern, HVAC units & tall tapered spire
    mb.addFrustum(0.0f, 0.0f, 0.887f, 0.95f, 0.26f, 0.26f, 0.18f, 0.18f, facadeMain * 0.96f, 1.0f, 1.0f, 0.92f, 1.0f);
    mb.addBox({-0.28f, 0.887f,  0.14f}, {-0.14f, 0.925f, 0.28f}, darkMetal * 1.15f, 0.5f, 0.5f, 0.85f, 0.98f, false, trim);
    mb.addBox({ 0.14f, 0.887f, -0.28f}, { 0.28f, 0.920f, -0.14f}, darkMetal * 1.15f, 0.5f, 0.5f, 0.85f, 0.98f, false, trim);
    mb.addCylinder({0.0f, 0.95f, 0.0f}, {0.0f, 1.045f, 0.0f}, 0.025f, 0.005f, 12, {0.88f, 0.90f, 0.94f}, false, true, 0.95f, 1.0f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildSkyscraperGlass() {
    MeshBuilder mb;
    const Vec3 glassTint{1.0f, 1.0f, 1.0f};
    const Vec3 trimSteel{0.52f, 0.58f, 0.66f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();

    // Open-front octagonal glass lobby podium (y in [0, 0.088], open doorway x in [-0.15, +0.15] on +Z!)
    {
        const float y0 = 0.0f, y1 = 0.088f, c = 0.22f;
        auto makeRing = [&](float y, float r) {
            float ir = r * (1.0f - c);
            return std::array<Vec3, 8>{{
                {-ir, y,  r}, { ir, y,  r}, { r, y,  ir}, { r, y, -ir},
                { ir, y, -r}, {-ir, y, -r}, {-r, y, -ir}, {-r, y,  ir}
            }};
        };
        auto bot = makeRing(y0, 0.50f);
        auto top = makeRing(y1, 0.48f);
        // 7 non-front faces intact
        for (int i = 1; i < 8; ++i) {
            int j = (i + 1) & 7;
            float segU = ((i & 1) == 0) ? 2.0f : 1.0f;
            Vec3 midB = (bot[i] + bot[j]) * 0.5f;
            Vec3 outDir = normalize(Vec3(midB.x, 0.0f, midB.z));
            mb.addQuad(bot[i], bot[j], top[j], top[i], {0.0f, 1.0f}, {segU, 1.0f}, {segU, 0.0f}, {0.0f, 0.0f},
                       glassTint, 0.74f, 0.74f, 0.94f, 0.94f, outDir);
        }
        // Front face (i==0: bot[0]..bot[1]) split cleanly around open walk-in entrance [-0.15, +0.15]!
        const float dhw = 0.15f;
        mb.addQuad(bot[0], {-dhw, y0, 0.50f}, {-dhw, y1, 0.48f}, top[0],
                   {0.0f, 1.0f}, {0.6f, 1.0f}, {0.6f, 0.0f}, {0.0f, 0.0f}, glassTint, 0.74f, 0.74f, 0.94f, 0.94f, {0, 0, 1});
        mb.addQuad({dhw, y0, 0.50f}, bot[1], top[1], {dhw, y1, 0.48f},
                   {1.4f, 1.0f}, {2.0f, 1.0f}, {2.0f, 0.0f}, {1.4f, 0.0f}, glassTint, 0.74f, 0.74f, 0.94f, 0.94f, {0, 0, 1});
        // Sleek brushed-steel portal canopy & vestibule jambs bridging z=0.455 to z=0.50
        mb.addBox({-dhw - 0.016f, y0, 0.455f}, {-dhw, y1, 0.506f}, trimSteel, 0.2f, 0.8f, 0.76f, 0.96f, false, inB);
        mb.addBox({ dhw, y0, 0.455f}, { dhw + 0.016f, y1, 0.506f}, trimSteel, 0.2f, 0.8f, 0.76f, 0.96f, false, inB);
        mb.addBox({-dhw - 0.022f, 0.076f, 0.455f}, {dhw + 0.022f, y1 + 0.002f, 0.515f}, trimSteel * 1.08f, 1.0f, 0.2f, 0.86f, 1.0f, true, trim);
        // Podium top cap
        Vec3 center{0.0f, y1, 0.0f};
        for (int i = 0; i < 8; ++i) {
            int j = (i + 1) & 7;
            mb.addTri(center, top[i], top[j], {0.5f, 0.5f}, {0, 0}, {1, 0}, glassTint * 0.88f, 0.94f, 0.94f, 0.94f, {0, 1, 0}, trim);
        }
    }
    // Furnished walk-in glass tower marble lobby inside the octagonal podium!
    addWalkInGroundFloor(mb, -0.365f, 0.365f, -0.44f, 0.455f, 0.00f, 0.085f, 0.15f,
                         {0.80f, 0.83f, 0.86f}, {0.90f, 0.92f, 0.94f}, {0.96f, 0.97f, 0.98f}, 1);

    mb.addOctagonShaft(0.0f, 0.0f, 0.090f, 0.498f, 0.465f, 0.465f, 0.44f, 0.44f, 0.25f, glassTint, 2.0f, 5.0f, 0.80f, 0.96f, true, false);
    mb.addOctagonShaft(0.0f, 0.0f, 0.500f, 0.533f, 0.415f, 0.415f, 0.415f, 0.415f, 0.25f, trimSteel * 0.70f, 2.0f, 0.5f, 0.72f, 0.86f, false, false, trim);
    // Upper cantilevered glass tier overhangs recessed mechanical band -> capBottom=true for solid underside!
    mb.addOctagonShaft(0.0f, 0.0f, 0.535f, 0.838f, 0.44f, 0.44f, 0.365f, 0.365f, 0.28f, glassTint, 2.0f, 4.0f, 0.88f, 1.0f, true, true);

    // Sleek tapered vertical structural mullions anchored cleanly INSIDE glass walls (solid trim, zero gap/Z-fighting!)
    auto addTaperedFin = [&](float dirX, float dirZ, float y0, float y1, float r0, float r1) {
        float w = 0.020f;
        float thick = 0.028f;
        Vec3 perp{-dirZ * w, 0.0f, dirX * w};
        Vec3 in0{dirX * (r0 - 0.014f), y0, dirZ * (r0 - 0.014f)};
        Vec3 in1{dirX * (r1 - 0.014f), y1, dirZ * (r1 - 0.014f)};
        Vec3 front0{dirX * (r0 + thick), y0, dirZ * (r0 + thick)};
        Vec3 front1{dirX * (r1 + thick), y1, dirZ * (r1 + thick)};
        Vec3 fN{dirX, 0.0f, dirZ};
        mb.addQuad(front0 - perp, front0 + perp, front1 + perp, front1 - perp,
                   {0, 0}, {0.2f, 0}, {0.2f, 4.0f}, {0, 4.0f}, trimSteel, 0.78f, 0.78f, 1.0f, 1.0f, fN, trim);
        mb.addQuad(in0 + perp, front0 + perp, front1 + perp, in1 + perp,
                   {0, 0}, {0.1f, 0}, {0.1f, 4.0f}, {0, 4.0f}, trimSteel * 0.88f, 0.76f, 0.76f, 0.96f, 0.96f, normalize(perp), trim);
        mb.addQuad(front0 - perp, in0 - perp, in1 - perp, front1 - perp,
                   {0, 0}, {0.1f, 0}, {0.1f, 4.0f}, {0, 4.0f}, trimSteel * 0.88f, 0.76f, 0.76f, 0.96f, 0.96f, -normalize(perp), trim);
        mb.addQuad(in0 - perp, in0 + perp, front0 + perp, front0 - perp,
                   {0, 0}, {0.1f, 0}, {0.1f, 0.1f}, {0, 0.1f}, trimSteel * 0.76f, 0.74f, 0.74f, 0.78f, 0.78f, {0, -1, 0}, trim);
        mb.addQuad(in1 - perp, front1 - perp, front1 + perp, in1 + perp,
                   {0, 0}, {0.1f, 0}, {0.1f, 0.1f}, {0, 0.1f}, trimSteel * 0.96f, 0.94f, 0.94f, 1.0f, 1.0f, {0, 1, 0}, trim);
    };
    const float dirs[4][2] = {{0.0f, 1.0f}, {0.0f, -1.0f}, {1.0f, 0.0f}, {-1.0f, 0.0f}};
    for (const auto& d : dirs) {
        addTaperedFin(d[0], d[1], 0.092f, 0.496f, 0.465f, 0.440f);
        addTaperedFin(d[0], d[1], 0.537f, 0.836f, 0.440f, 0.365f);
    }

    // Sculpted glass crown & twin antennas
    mb.addOctagonShaft(0.0f, 0.0f, 0.840f, 0.925f, 0.34f, 0.34f, 0.22f, 0.22f, 0.30f, glassTint * 1.04f, 2.0f, 1.0f, 0.94f, 1.0f, true);
    mb.addCylinder({-0.045f, 0.915f, 0.0f}, {-0.045f, 1.035f, 0.0f}, 0.018f, 0.004f, 10, {0.90f, 0.93f, 0.96f}, false, true, 0.96f, 1.0f, 1.0f, trim, trim);
    mb.addCylinder({ 0.055f, 0.915f, 0.0f}, { 0.055f, 0.995f, 0.0f}, 0.014f, 0.004f, 10, {0.86f, 0.89f, 0.93f}, false, true, 0.96f, 1.0f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildMidriseBuilding() {
    MeshBuilder mb;
    const Vec3 bodyCol{1.0f, 1.0f, 1.0f};
    const Vec3 trimCol{0.82f, 0.80f, 0.76f};
    const Vec3 darkRoof{0.34f, 0.36f, 0.40f};
    const Vec4 trim = solidTrimBone();

    // Walk-in street-level apartment/office lobby (y in [0, 0.16], doorHalfW = 0.15, theme = 1!)
    addExteriorGroundFloorWalls(mb, -0.49f, 0.49f, -0.49f, 0.49f, 0.468f, 0.00f, 0.160f, 0.15f,
                                bodyCol, 2.0f, 2.0f, 1.0f, rigidBone(), trimCol, 0.70f, 0.92f);
    addWalkInGroundFloor(mb, -0.468f, 0.468f, -0.468f, 0.468f, 0.00f, 0.160f, 0.15f,
                         {0.78f, 0.75f, 0.70f}, {0.92f, 0.90f, 0.86f}, {0.96f, 0.95f, 0.93f}, 1);
    mb.addBox({-0.52f, 0.160f, -0.52f}, {0.52f, 0.190f, 0.52f}, trimCol, 2.0f, 0.2f, 0.82f, 0.96f, true, trim);

    // Main multi-story masonry/glass shaft (2x3 integer window bays, cleanly separated from cornices)
    mb.addArchitecturalBox({-0.47f, 0.192f, -0.47f}, {0.47f, 0.888f, 0.47f}, bodyCol, 2.0f, 2.0f, 3.0f, 0.78f, 0.98f);

    // Window balcony ledges anchored cleanly INSIDE the shaft (solidTrimBone -> zero Z-fighting or window bleed!)
    for (float ly : {0.38f, 0.56f, 0.74f}) {
        mb.addBox({-0.38f, ly,  0.455f}, {-0.08f, ly + 0.028f, 0.525f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true, trim);
        mb.addBox({ 0.08f, ly,  0.455f}, { 0.38f, ly + 0.028f, 0.525f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true, trim);
        mb.addBox({-0.38f, ly, -0.525f}, {-0.08f, ly + 0.028f, -0.455f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true, trim);
        mb.addBox({ 0.08f, ly, -0.525f}, { 0.38f, ly + 0.028f, -0.455f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true, trim);
    }

    // Crown cornice + parapet + rooftop penthouse (clean non-coplanar Y + solidTrimBone!)
    mb.addBox({-0.52f, 0.890f, -0.52f}, {0.52f, 0.935f, 0.52f}, trimCol, 2.0f, 0.25f, 0.86f, 1.0f, true, trim);
    mb.addBox({-0.48f, 0.937f, -0.48f}, {0.48f, 0.960f, 0.48f}, darkRoof, 1.5f, 0.15f, 0.88f, 0.96f, false, trim);
    mb.addBox({-0.30f, 0.962f, -0.32f}, {-0.04f, 1.00f, -0.08f}, trimCol * 0.85f, 0.6f, 0.4f, 0.86f, 1.0f, false, trim);
    mb.addBox({ 0.10f, 0.962f,  0.08f}, { 0.32f, 0.995f,  0.28f}, darkRoof * 1.2f, 0.5f, 0.4f, 0.86f, 1.0f, false, trim);
    return std::move(mb.data);
}

MeshData buildVillaBuilding() {
    MeshBuilder mb;
    const Vec3 stoneBase{0.78f, 0.75f, 0.70f};
    const Vec3 stuccoCol{1.0f, 0.98f, 0.94f};
    const Vec3 roofTile{0.76f, 0.34f, 0.22f};
    const Vec3 trimCol{0.92f, 0.90f, 0.86f};
    const Vec3 oakFloor{0.62f, 0.42f, 0.26f};
    const Vec3 creamWall{0.96f, 0.93f, 0.86f};
    const Vec4 trim = solidTrimBone();

    // Flush walk-on front stone porch patio (low 0.014 slab so player walks straight in smoothly!)
    mb.addBox({-0.46f, 0.00f, 0.29f}, {0.46f, 0.014f, 0.48f}, stoneBase, 2.0f, 0.5f, 0.74f, 0.94f, false, trim);
    // Exterior decorative stone wainscot trim skirt around left/right/back & flanking porch piers
    mb.addBox({-0.462f, 0.00f, -0.462f}, {-0.438f, 0.095f, 0.312f}, stoneBase, 1.5f, 0.4f, 0.66f, 0.88f, false, trim);
    mb.addBox({ 0.438f, 0.00f, -0.462f}, { 0.462f, 0.095f, 0.312f}, stoneBase, 1.5f, 0.4f, 0.66f, 0.88f, false, trim);
    mb.addBox({-0.440f, 0.00f, -0.462f}, { 0.440f, 0.095f, -0.438f}, stoneBase, 1.5f, 0.4f, 0.66f, 0.88f, false, trim);
    mb.addBox({-0.440f, 0.00f,  0.298f}, {-0.184f, 0.095f, 0.320f}, stoneBase, 0.8f, 0.4f, 0.66f, 0.88f, false, trim);
    mb.addBox({ 0.184f, 0.00f,  0.298f}, { 0.440f, 0.095f, 0.320f}, stoneBase, 0.8f, 0.4f, 0.66f, 0.88f, false, trim);

    // Walk-in cozy furnished house living room & kitchen (y in [0, 0.38], doorHalfW = 0.17, theme = 0!)
    addExteriorGroundFloorWalls(mb, -0.44f, 0.44f, -0.44f, 0.30f, 0.280f, 0.00f, 0.380f, 0.17f,
                                stuccoCol, 1.0f, 1.0f, 0.5f, rigidBone(), trimCol, 0.76f, 0.96f);
    addWalkInGroundFloor(mb, -0.420f, 0.420f, -0.420f, 0.280f, 0.00f, 0.380f, 0.17f,
                         oakFloor, creamWall, {0.98f, 0.97f, 0.94f}, 0);

    // Upper story stucco volume with exterior windows (y in [0.382, 0.648])
    mb.addArchitecturalBox({-0.44f, 0.382f, -0.44f}, {0.44f, 0.648f, 0.30f}, stuccoCol, 1.0f, 1.0f, 0.5f, 0.80f, 0.98f);

    // Front porch overhang & turned columns grounded cleanly on the porch patio (solid trim)
    mb.addBox({-0.42f, 0.42f, 0.28f}, {0.42f, 0.47f, 0.49f}, roofTile * 0.92f, 1.5f, 0.3f, 0.80f, 0.96f, true, trim);
    mb.addCylinder({-0.35f, 0.014f, 0.45f}, {-0.35f, 0.42f, 0.45f}, 0.032f, 0.028f, 10, trimCol, false, false, 0.78f, 0.96f, 1.0f, trim, trim);
    mb.addCylinder({ 0.35f, 0.014f, 0.45f}, { 0.35f, 0.42f, 0.45f}, 0.032f, 0.028f, 10, trimCol, false, false, 0.78f, 0.96f, 1.0f, trim, trim);

    // Pitched terracotta hip roof + chimney (solid trim)
    mb.addFrustum(0.0f, -0.07f, 0.650f, 1.00f, 0.51f, 0.46f, 0.16f, 0.04f, roofTile, 2.0f, 1.5f, 0.84f, 1.0f, true, true, trim);
    mb.addBox({0.20f, 0.74f, -0.26f}, {0.31f, 0.98f, -0.15f}, stoneBase * 0.88f, 0.4f, 0.8f, 0.86f, 1.0f, false, trim);
    return std::move(mb.data);
}

MeshData buildWarehouseBuilding() {
    MeshBuilder mb;
    const Vec3 concBase{0.64f, 0.65f, 0.67f};
    const Vec3 concDock{0.72f, 0.72f, 0.70f};
    const Vec3 wallCol{0.88f, 0.90f, 0.92f};
    const Vec3 wallBand{0.34f, 0.42f, 0.50f};
    const Vec3 steelRib{0.38f, 0.42f, 0.46f};
    const Vec3 bayDoor{0.20f, 0.22f, 0.26f};
    const Vec3 bumperCol{0.14f, 0.14f, 0.15f};
    const Vec3 safetyYellow{0.88f, 0.68f, 0.14f};
    const Vec3 clerestoryGlass{0.22f, 0.32f, 0.40f};
    const Vec3 roofMetal{0.52f, 0.56f, 0.60f};
    const Vec3 hvacGrey{0.66f, 0.68f, 0.70f};
    const Vec4 trim = solidTrimBone();

    // Flush drive-in front apron + split flanking raised loading docks + rear loading dock + exterior kick-wall
    mb.addBox({-0.255f, 0.00f,  0.46f}, { 0.255f, 0.015f, 0.55f}, concDock * 0.95f, 1.5f, 0.3f, 0.74f, 0.94f, false, trim);
    mb.addBox({-0.48f,  0.00f,  0.46f}, {-0.255f, 0.12f,  0.55f}, concDock, 1.0f, 0.3f, 0.68f, 0.92f, false, trim);
    mb.addBox({ 0.255f, 0.00f,  0.46f}, { 0.48f,  0.12f,  0.55f}, concDock, 1.0f, 0.3f, 0.68f, 0.92f, false, trim);
    mb.addBox({-0.46f,  0.00f, -0.55f}, { 0.46f,  0.12f, -0.46f}, concDock, 3.0f, 0.3f, 0.68f, 0.92f, false, trim);
    mb.addBox({-0.492f, 0.00f, -0.468f}, {-0.476f, 0.11f, 0.468f}, concBase, 2.0f, 0.4f, 0.66f, 0.88f, false, trim);
    mb.addBox({ 0.476f, 0.00f, -0.468f}, { 0.492f, 0.11f, 0.468f}, concBase, 2.0f, 0.4f, 0.66f, 0.88f, false, trim);

    // Yellow safety dock lip stripes + concrete side access stairs
    mb.addBox({-0.48f,  0.10f,  0.542f}, {-0.255f, 0.125f,  0.556f}, safetyYellow, 1.5f, 0.1f, 0.85f, 0.96f, false, trim);
    mb.addBox({ 0.255f, 0.10f,  0.542f}, { 0.48f,  0.125f,  0.556f}, safetyYellow, 1.5f, 0.1f, 0.85f, 0.96f, false, trim);
    mb.addBox({-0.46f,  0.10f, -0.556f}, { 0.46f,  0.125f, -0.542f}, safetyYellow, 4.0f, 0.1f, 0.85f, 0.96f, false, trim);
    mb.addBox({ 0.46f,  0.00f,  0.47f},  { 0.52f,  0.06f,   0.54f},  concDock * 0.92f, 0.5f, 0.2f, 0.72f, 0.90f, false, trim);
    mb.addBox({-0.52f,  0.00f,  0.47f},  {-0.46f,  0.06f,   0.54f},  concDock * 0.92f, 0.5f, 0.2f, 0.72f, 0.90f, false, trim);

    // Walk-in wide-open drive-through warehouse freight bay (y in [0, 0.42], doorHalfW = 0.24, theme = 3!)
    addExteriorGroundFloorWalls(mb, -0.48f, 0.48f, -0.46f, 0.46f, 0.440f, 0.00f, 0.420f, 0.24f,
                                wallCol, 4.0f, 4.0f, 1.2f, trim, safetyYellow * 0.92f, 0.74f, 0.95f);
    addWalkInGroundFloor(mb, -0.460f, 0.460f, -0.440f, 0.440f, 0.00f, 0.420f, 0.24f,
                         {0.56f, 0.58f, 0.60f}, {0.78f, 0.80f, 0.82f}, {0.48f, 0.50f, 0.54f}, 3);

    // Upper corrugated steel warehouse hall (y in [0.422, 0.74]) + industrial blue-steel accent band
    mb.addBox({-0.48f,  0.422f, -0.46f}, {0.48f,  0.74f, 0.46f}, wallCol, 5.0f, 1.2f, 0.78f, 0.97f, false, trim);
    mb.addBox({-0.488f, 0.60f, -0.468f}, {0.488f, 0.66f, 0.468f}, wallBand, 5.0f, 0.3f, 0.78f, 0.96f, false, trim);

    // Upper clerestory industrial strip windows along side walls
    mb.addBox({-0.490f, 0.67f, -0.38f}, {-0.478f, 0.73f, 0.38f}, clerestoryGlass, 4.0f, 0.3f, 0.82f, 0.98f, false, trim);
    mb.addBox({ 0.478f, 0.67f, -0.38f}, { 0.490f, 0.73f, 0.38f}, clerestoryGlass, 4.0f, 0.3f, 0.82f, 0.98f, false, trim);

    // Heavy external structural steel I-beam pilasters along sides & rear + flanking front drive-in bay
    for (float z : {-0.44f, -0.22f, 0.0f, 0.22f, 0.44f}) {
        mb.addBox({-0.502f, 0.00f, z - 0.018f}, {-0.476f, 0.75f, z + 0.018f}, steelRib, 0.2f, 2.0f, 0.70f, 0.96f, false, trim);
        mb.addBox({ 0.476f, 0.00f, z - 0.018f}, { 0.502f, 0.75f, z + 0.018f}, steelRib, 0.2f, 2.0f, 0.70f, 0.96f, false, trim);
    }
    for (float x : {-0.46f, -0.255f, 0.255f, 0.46f}) {
        mb.addBox({x - 0.016f, 0.00f,  0.455f}, {x + 0.016f, 0.75f,  0.480f}, steelRib, 0.2f, 2.0f, 0.70f, 0.96f, false, trim);
    }
    for (float x : {-0.46f, -0.23f, 0.0f, 0.23f, 0.46f}) {
        mb.addBox({x - 0.016f, 0.11f, -0.480f}, {x + 0.016f, 0.75f, -0.455f}, steelRib, 0.2f, 2.0f, 0.70f, 0.96f, false, trim);
    }

    // Rolled-up steel shutter header box above the wide open +Z drive-in bay + outer side bay doors + rear bay doors!
    mb.addBox({-0.25f, 0.42f, 0.456f}, {0.25f, 0.49f, 0.490f}, bayDoor * 1.15f, 2.0f, 0.3f, 0.74f, 0.92f, true, trim);
    for (float bx : {-0.365f, 0.365f}) {
        mb.addBox({bx - 0.075f, 0.12f, 0.452f}, {bx + 0.075f, 0.45f, 0.474f}, bayDoor, 1.0f, 1.6f, 0.58f, 0.84f, false, trim);
        mb.addBox({bx - 0.082f, 0.45f, 0.455f}, {bx + 0.082f, 0.475f, 0.484f}, safetyYellow * 0.92f, 0.8f, 0.1f, 0.80f, 0.95f, false, trim);
        mb.addBox({bx - 0.070f, 0.04f, 0.545f}, {bx - 0.046f, 0.115f, 0.564f}, bumperCol, 0.2f, 0.2f, 0.65f, 0.88f, false, trim);
        mb.addBox({bx + 0.046f, 0.04f, 0.545f}, {bx + 0.070f, 0.115f, 0.564f}, bumperCol, 0.2f, 0.2f, 0.65f, 0.88f, false, trim);
    }
    for (float bx : {-0.345f, -0.115f, 0.115f, 0.345f}) {
        mb.addBox({bx - 0.088f, 0.12f, -0.474f}, {bx + 0.088f, 0.47f, -0.452f}, bayDoor, 1.0f, 1.8f, 0.58f, 0.84f, false, trim);
        mb.addBox({bx - 0.095f, 0.47f, -0.484f}, {bx + 0.095f, 0.495f, -0.455f}, safetyYellow * 0.92f, 0.8f, 0.1f, 0.80f, 0.95f, false, trim);
        mb.addBox({bx - 0.082f, 0.04f, -0.564f}, {bx - 0.056f, 0.115f, -0.545f}, bumperCol, 0.2f, 0.2f, 0.65f, 0.88f, false, trim);
        mb.addBox({bx + 0.056f, 0.04f, -0.564f}, {bx + 0.082f, 0.115f, -0.545f}, bumperCol, 0.2f, 0.2f, 0.65f, 0.88f, false, trim);
    }

    // Cantilevered corrugated steel rain canopies over front & rear loading docks
    mb.addBox({-0.46f, 0.50f,  0.46f}, {0.46f, 0.54f,  0.565f}, steelRib, 3.0f, 0.3f, 0.76f, 0.96f, true, trim);
    mb.addBox({-0.46f, 0.50f, -0.565f}, {0.46f, 0.54f, -0.46f}, steelRib, 3.0f, 0.3f, 0.76f, 0.96f, true, trim);

    // 3-Bay Sawtooth Industrial Skylight Roof
    for (int i = 0; i < 3; ++i) {
        float z0 = -0.46f + float(i) * (0.92f / 3.0f);
        float z1 = z0 + (0.92f / 3.0f);
        float zPeak = z0 + 0.06f;
        float yBase = 0.74f, yPeak = 0.98f;
        float x0 = -0.49f, x1 = 0.49f;
        mb.addQuad({x0, yBase, z0}, {x1, yBase, z0}, {x1, yPeak, zPeak}, {x0, yPeak, zPeak},
                   {0,0}, {3,0}, {3,0.5f}, {0,0.5f}, {0.36f, 0.48f, 0.58f}, 0.86f, 0.86f, 1.0f, 1.0f, Vec3(0.0f), trim);
        mb.addQuad({x0, yPeak, zPeak}, {x1, yPeak, zPeak}, {x1, yBase, z1}, {x0, yBase, z1},
                   {0,0}, {3,0}, {3,1.0f}, {0,1.0f}, roofMetal, 1.0f, 1.0f, 0.86f, 0.86f, Vec3(0.0f), trim);
        mb.addTri({x0, yBase, z0}, {x0, yPeak, zPeak}, {x0, yBase, z1}, {0,0}, {0.2f,1}, {1,0}, wallCol * 0.9f, 0.84f, 0.98f, 0.84f, {-1,0,0}, trim);
        mb.addTri({x1, yBase, z0}, {x1, yBase, z1}, {x1, yPeak, zPeak}, {0,0}, {1,0}, {0.2f,1}, wallCol * 0.9f, 0.84f, 0.84f, 0.98f, {1,0,0}, trim);
    }

    // Rooftop Industrial HVAC Chiller Units & Cylindrical Turbine Exhaust Vents
    mb.addBox({-0.32f, 0.84f, -0.06f}, {-0.18f, 0.97f, 0.08f}, hvacGrey, 1.0f, 0.6f, 0.80f, 0.96f, false, trim);
    mb.addBox({ 0.18f, 0.84f,  0.22f}, { 0.32f, 0.97f, 0.36f}, hvacGrey, 1.0f, 0.6f, 0.80f, 0.96f, false, trim);
    for (float vx : {-0.26f, 0.0f, 0.26f}) {
        mb.addCylinder({vx, 0.86f, -0.28f}, {vx, 1.00f, -0.28f}, 0.028f, 0.036f, 10, hvacGrey * 0.92f, true, true, 0.82f, 0.98f, 1.0f, trim, trim);
    }
    return std::move(mb.data);
}

// ============================================================================
// 2c. BankBuilding: Grand Neoclassical Financial Bank (+Z Portico, Walk-In Vault Hall!)
// ============================================================================
MeshData buildBankBuilding() {
    MeshBuilder mb;
    const Vec3 marbleMain{1.0f, 0.98f, 0.95f};
    const Vec3 marbleStone{0.88f, 0.86f, 0.82f};
    const Vec3 brassGold{0.86f, 0.70f, 0.34f};
    const Vec4 trim = solidTrimBone();

    // Flush grand granite portico terrace floor (y = 0..0.015 so player walks straight through columns & doors!)
    mb.addBox({-0.50f, 0.000f, 0.25f}, {0.50f, 0.016f, 0.50f}, marbleStone * 0.94f, 2.0f, 0.5f, 0.76f, 0.96f, false, trim);
    // Flanking stepped plinth wings on outer left & right sides (outside doorway corridor!)
    for (float sx : {-1.0f, 1.0f}) {
        float x0 = (sx < 0.0f) ? -0.495f : 0.195f;
        float x1 = (sx < 0.0f) ? -0.195f : 0.495f;
        mb.addBox({x0, 0.016f, 0.26f}, {x1, 0.068f, 0.44f}, marbleStone * 0.96f, 1.0f, 0.2f, 0.76f, 0.94f, false, trim);
    }

    // Walk-in Grand Marble Bank Hall & Vault Interior (y in [0, 0.34], doorHalfW = 0.16, theme = 2!)
    addExteriorGroundFloorWalls(mb, -0.46f, 0.46f, -0.45f, 0.26f, 0.240f, 0.00f, 0.340f, 0.16f,
                                marbleMain, 2.0f, 2.0f, 0.5f, rigidBone(), brassGold, 0.76f, 0.96f);
    addWalkInGroundFloor(mb, -0.440f, 0.440f, -0.430f, 0.240f, 0.00f, 0.340f, 0.16f,
                         {0.84f, 0.82f, 0.78f}, {0.94f, 0.92f, 0.88f}, {0.98f, 0.97f, 0.95f}, 2);

    // Upper bank hall body with crisp MarbleStorefront showcase windows (y in [0.342, 0.758])
    mb.addArchitecturalBox({-0.46f, 0.342f, -0.45f}, {0.46f, 0.758f, 0.26f}, marbleMain, 2.0f, 2.0f, 0.5f, 0.80f, 0.98f);

    // Side pilasters anchored into bank wall (solid trim -> NEVER triggers windows!)
    for (float sz : {-0.43f, -0.14f, 0.14f, 0.24f}) {
        mb.addBox({-0.488f, 0.00f, sz - 0.025f}, {-0.440f, 0.758f, sz + 0.025f}, marbleStone, 0.2f, 1.5f, 0.76f, 0.98f, false, trim);
        mb.addBox({ 0.440f, 0.00f, sz - 0.025f}, { 0.488f, 0.758f, sz + 0.025f}, marbleStone, 0.2f, 1.5f, 0.76f, 0.98f, false, trim);
    }

    // Ornate brass entrance header architrave above open doorway
    mb.addBox({-0.185f, 0.340f, 0.245f}, {0.185f, 0.382f, 0.310f}, brassGold, 0.8f, 0.2f, 0.88f, 1.0f, true, trim);

    // 6 Monumental Fluted Classical Stone Columns along the +Z Portico (spaced cleanly outside +/-0.16 entrance!)
    const float colXs[6] = {-0.42f, -0.31f, -0.205f, 0.205f, 0.31f, 0.42f};
    for (float cx : colXs) {
        std::vector<MeshBuilder::LathePt> colProf = {
            {0.068f, 0.042f, marbleStone * 0.92f, 0.70f},
            {0.105f, 0.040f, marbleStone * 0.96f, 0.78f},
            {0.130f, 0.032f, marbleMain,          0.84f},
            {0.440f, 0.030f, marbleMain,          0.92f},
            {0.690f, 0.026f, marbleMain,          0.96f},
            {0.720f, 0.036f, marbleStone,         0.98f},
            {0.755f, 0.044f, marbleStone,         1.00f}
        };
        mb.addLathe(colProf, 14, false, {cx, 0.0f, 0.37f}, true, trim);
        mb.addBox({cx - 0.044f, 0.068f, 0.326f}, {cx + 0.044f, 0.105f, 0.414f}, marbleStone, 0.2f, 0.2f, 0.70f, 0.90f, false, trim);
        mb.addBox({cx - 0.046f, 0.735f, 0.324f}, {cx + 0.046f, 0.758f, 0.416f}, marbleStone, 0.2f, 0.2f, 0.90f, 1.0f, true, trim);
    }

    // Monumental Entablature & Carved Cornice (solid trim, clean non-coplanar Y!)
    mb.addBox({-0.50f, 0.760f, -0.48f}, {0.50f, 0.834f, 0.45f}, marbleStone, 2.0f, 0.3f, 0.86f, 0.98f, true, trim);
    mb.addBox({-0.525f, 0.836f, -0.50f}, {0.525f, 0.874f, 0.48f}, marbleMain, 2.0f, 0.2f, 0.90f, 1.0f, true, trim);
    mb.addBox({-0.46f, 0.785f, 0.440f}, {0.46f, 0.818f, 0.474f}, brassGold, 1.5f, 0.15f, 0.92f, 1.0f, true, trim);

    // Classical Triangular Neoclassical Pediment (solid trim)
    const float pZ0 = 0.25f, pZ1 = 0.465f;
    const float pY0 = 0.876f, pYPeak = 1.00f;
    mb.addTri({-0.48f, pY0, pZ1}, {0.48f, pY0, pZ1}, {0.0f, pYPeak, pZ1},
              {0,1}, {1,1}, {0.5f,0}, marbleMain, 0.92f, 0.92f, 1.0f, {0,0,1}, trim);
    mb.addTri({0.48f, pY0, pZ0}, {-0.48f, pY0, pZ0}, {0.0f, pYPeak, pZ0},
              {0,1}, {1,1}, {0.5f,0}, marbleStone, 0.90f, 0.90f, 1.0f, {0,0,-1}, trim);
    mb.addQuad({-0.51f, pY0, pZ0}, {-0.51f, pY0, pZ1 + 0.02f}, {0.0f, pYPeak + 0.015f, pZ1 + 0.02f}, {0.0f, pYPeak + 0.015f, pZ0},
               {0,0}, {1,0}, {1,1}, {0,1}, marbleStone * 0.94f, 0.92f, 0.94f, 1.0f, 1.0f, Vec3(0.0f), trim);
    mb.addQuad({0.0f, pYPeak + 0.015f, pZ0}, {0.0f, pYPeak + 0.015f, pZ1 + 0.02f}, {0.51f, pY0, pZ1 + 0.02f}, {0.51f, pY0, pZ0},
               {0,0}, {1,0}, {1,1}, {0,1}, marbleStone * 0.94f, 1.0f, 1.0f, 0.94f, 0.92f, Vec3(0.0f), trim);

    // Rooftop skylight dome over main vault hall (solid trim)
    mb.addEllipsoid({0.0f, 0.874f, -0.10f}, {0.20f, 0.11f, 0.18f}, 8, 14, {0.72f, 0.80f, 0.86f}, 0.0f, 1, 0.88f, 1.0f, trim);
    return std::move(mb.data);
}

// ============================================================================
// 2d. JewelryStore: Upscale Luxury Boutique with Walk-In Showroom & Designer Canopy (+Z)
// ============================================================================
MeshData buildJewelryStore() {
    MeshBuilder mb;
    const Vec3 marbleBody{1.0f, 0.99f, 0.98f};
    const Vec3 onyxTrim{0.18f, 0.19f, 0.22f};
    const Vec3 goldTrim{0.92f, 0.76f, 0.34f};
    const Vec3 canopyVelvet{0.14f, 0.18f, 0.28f};
    const Vec4 trim = solidTrimBone();

    // Walk-in Luxury Jewelry Boutique Showroom (y in [0, 0.34], doorHalfW = 0.16, theme = 2!)
    addExteriorGroundFloorWalls(mb, -0.48f, 0.48f, -0.46f, 0.42f, 0.400f, 0.00f, 0.340f, 0.16f,
                                marbleBody, 2.0f, 2.0f, 0.5f, rigidBone(), goldTrim, 0.76f, 0.96f);
    addWalkInGroundFloor(mb, -0.460f, 0.460f, -0.440f, 0.400f, 0.00f, 0.340f, 0.16f,
                         {0.24f, 0.25f, 0.28f}, {0.96f, 0.94f, 0.90f}, {0.98f, 0.97f, 0.96f}, 2);

    // Upper luxury boutique facade (y in [0.342, 0.898], clean MarbleStorefront windows!)
    mb.addArchitecturalBox({-0.48f, 0.342f, -0.46f}, {0.48f, 0.898f, 0.42f}, marbleBody, 2.0f, 2.0f, 0.5f, 0.80f, 0.98f);

    // Twin protruding showcase bay windows flanking the open entrance (cleanly outside +/-0.16 doorway!)
    for (float sx : {-0.325f, 0.325f}) {
        mb.addBox({sx - 0.130f, 0.00f, 0.405f}, {sx + 0.130f, 0.110f, 0.492f}, onyxTrim, 0.5f, 0.2f, 0.66f, 0.88f, false, trim);
        mb.addArchitecturalBox({sx - 0.120f, 0.132f, 0.405f}, {sx + 0.120f, 0.542f, 0.482f}, marbleBody, 1.0f, 0.5f, 0.5f, 0.82f, 0.98f);
        mb.addBox({sx - 0.130f, 0.111f, 0.405f}, {sx + 0.130f, 0.131f, 0.494f}, goldTrim, 0.5f, 0.1f, 0.86f, 1.0f, true, trim);
        mb.addBox({sx - 0.130f, 0.543f, 0.405f}, {sx + 0.130f, 0.574f, 0.494f}, goldTrim, 0.5f, 0.1f, 0.90f, 1.0f, true, trim);
    }

    // Polished onyx/marble corner & vestibule pilasters framing entrance (cleanly outside +/-0.16!)
    for (float px : {-0.474f, -0.184f, 0.184f, 0.474f}) {
        mb.addBox({px - 0.024f, 0.00f, 0.405f}, {px + 0.024f, 0.600f, 0.498f}, onyxTrim * 1.3f, 0.2f, 1.0f, 0.76f, 0.96f, false, trim);
        mb.addBox({px - 0.030f, 0.601f, 0.405f}, {px + 0.030f, 0.635f, 0.506f}, goldTrim, 0.2f, 0.1f, 0.90f, 1.0f, true, trim);
    }

    // Sculpted curved designer awning canopy over the +Z entrance (solid trim)
    constexpr int AWNING_SEGS = 8;
    for (int i = 0; i < AWNING_SEGS; ++i) {
        float t0 = float(i) / float(AWNING_SEGS);
        float t1 = float(i + 1) / float(AWNING_SEGS);
        float z0 = lerpf(0.42f, 0.57f, t0);
        float z1 = lerpf(0.42f, 0.57f, t1);
        float y0 = 0.64f - 0.085f * (t0 * t0);
        float y1 = 0.64f - 0.085f * (t1 * t1);
        mb.addQuad({-0.46f, y0, z0}, {0.46f, y0, z0}, {0.46f, y1, z1}, {-0.46f, y1, z1},
                   {0,t0}, {2,t0}, {2,t1}, {0,t1}, canopyVelvet, 0.92f, 0.92f, 0.88f, 0.88f, Vec3(0.0f), trim);
        mb.addQuad({-0.46f, y0 - 0.008f, z0}, {-0.46f, y1 - 0.008f, z1}, {0.46f, y1 - 0.008f, z1}, {0.46f, y0 - 0.008f, z0},
                   {0,t0}, {0,t1}, {2,t1}, {2,t0}, canopyVelvet * 0.65f, 0.72f, 0.70f, 0.70f, 0.72f, {0, -1, 0}, trim);
    }
    mb.addBox({-0.465f, 0.535f, 0.56f}, {0.465f, 0.565f, 0.585f}, goldTrim, 2.0f, 0.1f, 0.90f, 1.0f, true, trim);

    // Illuminated boutique signage frieze & ornate rooftop cornice (solid trim, anchored into wall!)
    mb.addBox({-0.46f, 0.65f, 0.405f}, {0.46f, 0.75f, 0.465f}, onyxTrim, 1.5f, 0.3f, 0.88f, 0.98f, true, trim);
    mb.addBox({-0.42f, 0.675f, 0.455f}, {0.42f, 0.725f, 0.482f}, goldTrim * 1.05f, 1.2f, 0.15f, 0.96f, 1.0f, true, trim);
    mb.addBox({-0.52f, 0.900f, -0.49f}, {0.52f, 0.955f, 0.47f}, marbleBody * 0.94f, 2.0f, 0.2f, 0.88f, 1.0f, true, trim);
    mb.addBox({-0.49f, 0.957f, -0.46f}, {0.49f, 1.00f, 0.44f}, onyxTrim * 1.4f, 1.5f, 0.15f, 0.90f, 1.0f, false, trim);
    return std::move(mb.data);
}

// ============================================================================
// 2e. CornerStore: Neighborhood Bodega / Cafe with Walk-In Shop & Striped Awning (+Z)
// ============================================================================
MeshData buildCornerStore() {
    MeshBuilder mb;
    const Vec3 wallCol{1.0f, 0.96f, 0.92f};
    const Vec3 trimCol{0.84f, 0.82f, 0.78f};
    const Vec3 awningA{0.82f, 0.18f, 0.16f};
    const Vec3 awningB{0.96f, 0.95f, 0.92f};
    const Vec3 signBg{0.14f, 0.24f, 0.38f};
    const Vec4 trim = solidTrimBone();

    // Walk-in Neighborhood Corner Store Shop Floor (y in [0, 0.34], doorHalfW = 0.16, theme = 2!)
    addExteriorGroundFloorWalls(mb, -0.48f, 0.48f, -0.46f, 0.44f, 0.420f, 0.00f, 0.340f, 0.16f,
                                wallCol, 2.0f, 2.0f, 0.5f, rigidBone(), signBg * 1.4f, 0.74f, 0.95f);
    addWalkInGroundFloor(mb, -0.460f, 0.460f, -0.440f, 0.420f, 0.00f, 0.340f, 0.16f,
                         {0.82f, 0.78f, 0.72f}, {0.96f, 0.94f, 0.88f}, {0.98f, 0.97f, 0.95f}, 2);

    // Upper storefront facade (y in [0.342, 0.838])
    mb.addArchitecturalBox({-0.48f, 0.342f, -0.46f}, {0.48f, 0.838f, 0.44f}, wallCol, 2.0f, 2.0f, 0.5f, 0.78f, 0.96f);

    // Striped slanted neighborhood storefront awning (solid trim)
    for (int s = 0; s < 8; ++s) {
        float x0 = lerpf(-0.46f, 0.46f, float(s) / 8.0f);
        float x1 = lerpf(-0.46f, 0.46f, float(s + 1) / 8.0f);
        const Vec3& sc = (s & 1) ? awningB : awningA;
        mb.addQuad({x0, 0.64f, 0.44f}, {x1, 0.64f, 0.44f}, {x1, 0.52f, 0.60f}, {x0, 0.52f, 0.60f},
                   {0,0}, {0.25f,0}, {0.25f,1}, {0,1}, sc, 0.96f, 0.96f, 0.86f, 0.86f, Vec3(0.0f), trim);
        mb.addQuad({x0, 0.632f, 0.44f}, {x0, 0.512f, 0.60f}, {x1, 0.512f, 0.60f}, {x1, 0.632f, 0.44f},
                   {0,0}, {0,1}, {0.25f,1}, {0.25f,0}, sc * 0.68f, 0.74f, 0.72f, 0.72f, 0.74f, {0, -1, 0}, trim);
        mb.addQuad({x0, 0.47f, 0.60f}, {x1, 0.47f, 0.60f}, {x1, 0.52f, 0.60f}, {x0, 0.52f, 0.60f},
                   {0,0}, {0.25f,0}, {0.25f,0.2f}, {0,0.2f}, sc * 0.92f, 0.82f, 0.82f, 0.88f, 0.88f, {0,0,1}, trim);
        mb.addQuad({x1, 0.47f, 0.594f}, {x0, 0.47f, 0.594f}, {x0, 0.52f, 0.594f}, {x1, 0.52f, 0.594f},
                   {0,0}, {0.25f,0}, {0.25f,0.2f}, {0,0.2f}, sc * 0.68f, 0.74f, 0.74f, 0.78f, 0.78f, {0,0,-1}, trim);
    }

    // Storefront sign fascia board + parapet wall + rooftop AC unit (solid trim)
    mb.addBox({-0.46f, 0.66f, 0.425f}, {0.46f, 0.82f, 0.495f}, signBg, 1.5f, 0.3f, 0.88f, 0.98f, true, trim);
    mb.addBox({-0.51f, 0.840f, -0.49f}, {0.51f, 0.910f, 0.48f}, trimCol, 2.0f, 0.2f, 0.88f, 1.0f, true, trim);
    mb.addBox({-0.30f, 0.912f, -0.30f}, {-0.04f, 1.00f, -0.06f}, {0.52f, 0.55f, 0.58f}, 0.6f, 0.5f, 0.84f, 0.98f, false, trim);
    mb.addCylinder({0.18f, 0.912f, -0.18f}, {0.18f, 0.99f, -0.18f}, 0.08f, 0.08f, 10, {0.46f, 0.48f, 0.52f}, false, true, 0.84f, 0.98f, 1.0f, trim, trim);
    return std::move(mb.data);
}

// ============================================================================
// 3. BridgeDeck, PierWood, StreetLamp, TrafficLight, TrafficSignalBulb
// ============================================================================
MeshData buildBridgeDeck() {
    MeshBuilder mb;
    const Vec3 deckRoad{0.28f, 0.29f, 0.31f};
    const Vec3 concreteCol{0.78f, 0.77f, 0.75f};
    const Vec3 steelArch{0.78f, 0.28f, 0.22f};
    const Vec3 steelRail{0.60f, 0.63f, 0.68f};

    // BridgeDeck is scaled in world space by {20.0, 18.0, 112.0}:
    // Every structural member uses world-aspect-compensated dimensions and flush, non-overlapping butt joints
    // so there is ZERO self-intersection, ZERO coplanar Z-fighting, and ZERO squashed cylinders!

    // 1. Central roadway deck slab (world width = 16.6m -> x in [-0.415, +0.415], thickness = 1.35m -> y in [-0.075, 0.00])
    mb.addBox({-0.415f, -0.075f, -0.50f}, {0.415f, 0.00f, 0.50f}, deckRoad, 1.0f, 4.0f, 0.74f, 0.98f, true);

    // 2. Twin under-deck longitudinal box girders cleanly BELOW the deck slab (y in [-0.145, -0.075])
    mb.addBox({-0.36f, -0.145f, -0.50f}, {-0.24f, -0.075f, 0.50f}, concreteCol * 0.80f, 0.5f, 4.0f, 0.62f, 0.78f, true);
    mb.addBox({ 0.24f, -0.145f, -0.50f}, { 0.36f, -0.075f, 0.50f}, concreteCol * 0.80f, 0.5f, 4.0f, 0.62f, 0.78f, true);

    // 3. Outer raised sidewalk curbs & fascia beams flush outside the deck slab (x in [+/-0.415 .. +/-0.50], ZERO deck overlap!)
    constexpr int ARCH_SEGS = 16;
    constexpr float curbTopY = 0.055f;   // 0.99m above deck
    constexpr float archSpanZ = 0.475f;  // Springs cleanly inside z = +/-0.50
    constexpr float archRise  = 0.56f;   // Peak at y = 0.615 (~11.1m above deck)
    constexpr float archHalfX = 0.022f;  // 0.44m half-width -> 0.88m wide steel box rib
    constexpr float archHalfR = 0.44f;   // 0.44m world half-thickness perpendicular to arch tangent (uniform in Y*18, Z*112!)
    constexpr float scaleY    = 18.0f;
    constexpr float scaleZ    = 112.0f;

    auto evalArchY = [&](float t) {
        return curbTopY + archRise * 4.0f * t * (1.0f - t);
    };

    for (float sx : {-1.0f, 1.0f}) {
        float xIn  = sx * 0.415f;
        float xOut = sx * 0.500f;
        mb.addBox({std::min(xIn, xOut), -0.085f, -0.50f}, {std::max(xIn, xOut), curbTopY, 0.50f},
                  concreteCol, 0.3f, 4.0f, 0.82f, 1.0f, true);

        // Inner steel pedestrian/roadway guardrail cleanly offset INWARD (x = sx * 0.432) from arch & hangers (x = sx * 0.476)
        float gx = sx * 0.432f;
        mb.addBox({gx - 0.008f, 0.115f, -0.498f}, {gx + 0.008f, 0.135f, 0.498f}, steelRail, 0.2f, 6.0f, 0.88f, 1.0f, true);
        mb.addBox({gx - 0.007f, 0.075f, -0.498f}, {gx + 0.007f, 0.092f, 0.498f}, steelRail, 0.2f, 6.0f, 0.86f, 0.96f, true);
        for (int p = 0; p <= ARCH_SEGS; ++p) {
            float tp = float(p) / float(ARCH_SEGS);
            float zp = lerpf(-0.485f, 0.485f, tp);
            mb.addBox({gx - 0.006f, curbTopY, zp - 0.0016f}, {gx + 0.006f, 0.115f, zp + 0.0016f},
                      steelRail * 0.92f, 0.1f, 0.4f, 0.84f, 0.96f, false);
        }

        // Continuous, watertight mitered steel box-girder arch rib springing cleanly from curbTopY (ZERO overlapping segments!)
        float ax = sx * 0.476f;
        std::array<Vec3, ARCH_SEGS + 1> topPts{};
        std::array<Vec3, ARCH_SEGS + 1> botPts{};
        for (int i = 0; i <= ARCH_SEGS; ++i) {
            float t = float(i) / float(ARCH_SEGS);
            float z = lerpf(-archSpanZ, archSpanZ, t);
            float y = evalArchY(t);
            // Compute true world-space tangent (dz*112, dy*18) -> perpendicular normal -> convert back to local (Y, Z)
            float dyDt = archRise * 4.0f * (1.0f - 2.0f * t);
            float dzDt = 2.0f * archSpanZ;
            float wy = dyDt * scaleY;
            float wz = dzDt * scaleZ;
            float wLen = std::max(1e-4f, std::hypot(wy, wz));
            // Outward/upward normal in world (Y, Z) is (+wz/wLen, -wy/wLen)
            float nyWorld =  wz / wLen;
            float nzWorld = -wy / wLen;
            float offY = (nyWorld * archHalfR) / scaleY;
            float offZ = (nzWorld * archHalfR) / scaleZ;
            // Clamp base springings flush to curbTopY so the arch feet sit cleanly ON the concrete curb
            if (i == 0 || i == ARCH_SEGS) {
                topPts[size_t(i)] = {ax, curbTopY + (2.0f * archHalfR) / scaleY, z};
                botPts[size_t(i)] = {ax, curbTopY, z};
            } else {
                topPts[size_t(i)] = {ax, y + offY, z + offZ};
                botPts[size_t(i)] = {ax, std::max(curbTopY + 0.01f, y - offY), z - offZ};
            }
        }

        for (int i = 0; i < ARCH_SEGS; ++i) {
            const Vec3& t0 = topPts[size_t(i)];
            const Vec3& t1 = topPts[size_t(i + 1)];
            const Vec3& b0 = botPts[size_t(i)];
            const Vec3& b1 = botPts[size_t(i + 1)];
            Vec3 xOff{archHalfX, 0.0f, 0.0f};
            // Top face
            mb.addQuad(t0 - xOff, t0 + xOff, t1 + xOff, t1 - xOff,
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, steelArch * 1.04f, 0.94f, 0.94f, 0.94f, 0.94f);
            // Bottom face
            mb.addQuad(b0 + xOff, b0 - xOff, b1 - xOff, b1 + xOff,
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, steelArch * 0.78f, 0.80f, 0.80f, 0.80f, 0.80f);
            // +X side face
            mb.addQuad(b0 + xOff, b1 + xOff, t1 + xOff, t0 + xOff,
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, steelArch, 0.88f, 0.88f, 0.98f, 0.98f, {1, 0, 0});
            // -X side face
            mb.addQuad(b1 - xOff, b0 - xOff, t0 - xOff, t1 - xOff,
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, steelArch, 0.88f, 0.88f, 0.98f, 0.98f, {-1, 0, 0});
        }

        // Crisp world-square steel hanger columns strictly from curbTopY up to arch soffit (ZERO protrusion or rail clash!)
        for (int i = 1; i < ARCH_SEGS; ++i) {
            float z = botPts[size_t(i)].z;
            float yTop = botPts[size_t(i)].y;
            if (yTop > curbTopY + 0.03f) {
                mb.addBox({ax - 0.011f, curbTopY, z - 0.0022f}, {ax + 0.011f, yTop, z + 0.0022f},
                          steelRail, 0.2f, 1.0f, 0.84f, 0.98f, false);
            }
        }
    }

    // 4. Overhead portal steel cross-bracing beams spanning strictly BETWEEN inner arch faces (x in [-0.454, +0.454])
    for (int idx : {4, 6, 8, 10, 12}) {
        float t = float(idx) / float(ARCH_SEGS);
        float z = lerpf(-archSpanZ, archSpanZ, t);
        float y = evalArchY(t);
        mb.addBox({-0.454f, y - 0.016f, z - 0.0030f}, {0.454f, y + 0.016f, z + 0.0030f},
                  steelArch * 0.92f, 2.0f, 0.3f, 0.86f, 0.98f, true);
    }

    // 5. River pier bent caps (y in [-0.235, -0.145], cleanly below girders) + twin river piers (y in [-1.00, -0.235])
    for (float pz : {-0.43f, 0.43f}) {
        mb.addBox({-0.46f, -0.235f, pz - 0.022f}, {0.46f, -0.145f, pz + 0.022f},
                  concreteCol * 0.82f, 1.0f, 0.4f, 0.68f, 0.84f, true);
        mb.addBox({-0.42f, -1.00f, pz - 0.020f}, {-0.26f, -0.235f, pz + 0.020f},
                  concreteCol * 0.86f, 0.5f, 1.5f, 0.58f, 0.84f, false);
        mb.addBox({ 0.26f, -1.00f, pz - 0.020f}, { 0.42f, -0.235f, pz + 0.020f},
                  concreteCol * 0.86f, 0.5f, 1.5f, 0.58f, 0.84f, false);
    }
    return std::move(mb.data);
}

MeshData buildPierWood() {
    MeshBuilder mb;
    const Vec3 deckWood{0.96f, 0.86f, 0.72f};
    const Vec3 beamWood{0.72f, 0.58f, 0.44f};
    const Vec3 pilingWood{0.58f, 0.48f, 0.38f};
    const Vec3 cleatIron{0.26f, 0.28f, 0.30f};

    mb.addBox({-0.50f, -0.075f, -0.50f}, {0.50f, 0.00f, 0.50f}, deckWood, 2.0f, 4.0f, 0.74f, 0.98f, true);
    mb.addBox({-0.50f, 0.00f, -0.50f}, {-0.43f, 0.045f, 0.50f}, beamWood, 0.4f, 4.0f, 0.82f, 0.98f, false);
    mb.addBox({ 0.43f, 0.00f, -0.50f}, { 0.50f, 0.045f, 0.50f}, beamWood, 0.4f, 4.0f, 0.82f, 0.98f, false);

    for (float jz : {-0.42f, 0.0f, 0.42f}) {
        mb.addBox({-0.46f, -0.18f, jz - 0.035f}, {0.46f, -0.075f, jz + 0.035f}, beamWood * 0.85f, 1.0f, 0.3f, 0.64f, 0.80f, true);
    }
    for (float pz : {-0.42f, 0.0f, 0.42f}) {
        for (float px : {-0.44f, 0.44f}) {
            mb.addCylinder({px, -1.00f, pz}, {px, 0.16f, pz}, 0.055f, 0.052f, 12, pilingWood, false, true, 0.52f, 0.96f, 2.0f);
        }
    }
    for (float cz : {-0.22f, 0.22f}) {
        for (float cx : {-0.465f, 0.465f}) {
            mb.addBox({cx - 0.018f, 0.045f, cz - 0.020f}, {cx + 0.018f, 0.075f, cz + 0.020f}, cleatIron, 0.2f, 0.2f, 0.80f, 0.95f, false);
            mb.addBox({cx - 0.022f, 0.072f, cz - 0.065f}, {cx + 0.022f, 0.092f, cz + 0.065f}, cleatIron, 0.2f, 0.4f, 0.86f, 1.0f, true);
        }
    }
    return std::move(mb.data);
}

MeshData buildStreetLamp() {
    MeshBuilder mb;
    const Vec3 poleMetal{0.34f, 0.37f, 0.41f};
    const Vec3 housingCol{0.64f, 0.67f, 0.72f};
    const Vec3 lampGlow{1.00f, 0.92f, 0.72f};

    std::vector<MeshBuilder::LathePt> baseProf = {
        {0.00f, 0.24f, poleMetal * 0.82f, 0.58f},
        {0.18f, 0.22f, poleMetal * 0.88f, 0.70f},
        {0.28f, 0.16f, poleMetal * 0.94f, 0.78f},
        {0.92f, 0.115f, poleMetal,        0.88f},
        {1.00f, 0.125f, poleMetal * 1.05f,0.92f},
        {1.08f, 0.105f, poleMetal,        0.92f}
    };
    mb.addLathe(baseProf, 14, false);
    mb.addCylinder({0.0f, 1.05f, 0.0f}, {0.0f, 6.70f, 0.0f}, 0.102f, 0.066f, 12, poleMetal, false, false, 0.84f, 0.98f, 3.0f);

    const Vec3 curvePts[6] = {
        {0.0f, 6.65f, 0.00f},
        {0.0f, 7.10f, 0.15f},
        {0.0f, 7.45f, 0.55f},
        {0.0f, 7.62f, 1.15f},
        {0.0f, 7.60f, 1.78f},
        {0.0f, 7.50f, 2.20f}
    };
    for (int i = 0; i < 5; ++i) {
        mb.addCylinder(curvePts[i], curvePts[i + 1], 0.062f - i * 0.005f, 0.057f - i * 0.005f,
                       10, poleMetal * 1.08f, false, i == 4, 0.92f, 1.0f);
    }

    // Aerodynamic rounded cobra-head luminaire
    mb.addEllipsoid({0.0f, 7.50f, 2.38f}, {0.20f, 0.09f, 0.36f}, 8, 12, housingCol, 0.0f, 1, 0.86f, 1.0f);
    mb.addEllipsoid({0.0f, 7.42f, 2.38f}, {0.14f, 0.045f, 0.26f}, 6, 10, lampGlow, 0.0f, 2, 1.0f, 1.0f);
    return std::move(mb.data);
}

// Detailed tall curved steel cantilever traffic gantry (arm extends +Z; twin 3-lens housings at z=2.6 and z=4.4)
// Exact lens socket centers: Y = 5.82 (Red), 5.55 (Yellow), 5.28 (Green) at X = 0, Z = 2.60 / 4.40!
MeshData buildTrafficLight() {
    MeshBuilder mb;
    const Vec3 poleCol{0.28f, 0.31f, 0.35f};
    const Vec3 housingCol{0.14f, 0.15f, 0.17f};
    const Vec3 visorCol{0.10f, 0.11f, 0.12f};
    const Vec3 yellowBorder{0.86f, 0.68f, 0.14f};

    std::vector<MeshBuilder::LathePt> baseProf = {
        {0.00f, 0.27f, poleCol * 0.82f, 0.60f},
        {0.24f, 0.24f, poleCol * 0.88f, 0.72f},
        {0.42f, 0.16f, poleCol,         0.82f}
    };
    mb.addLathe(baseProf, 14, false);
    mb.addCylinder({0.0f, 0.40f, 0.0f}, {0.0f, 5.95f, 0.0f}, 0.145f, 0.105f, 12, poleCol, false, false, 0.78f, 0.98f, 3.0f);

    // Smooth curved cantilever elbow into horizontal mast arm (+Z out to z = 4.95m)
    const Vec3 armPts[6] = {
        {0.0f, 5.90f, 0.00f},
        {0.0f, 6.32f, 0.16f},
        {0.0f, 6.48f, 0.56f},
        {0.0f, 6.42f, 1.25f},
        {0.0f, 6.28f, 3.10f},
        {0.0f, 6.20f, 4.95f}
    };
    for (int i = 0; i < 5; ++i) {
        mb.addCylinder(armPts[i], armPts[i + 1], 0.102f - i * 0.009f, 0.093f - i * 0.009f,
                       10, poleCol, false, i == 4, 0.90f, 1.0f);
    }

    // Twin suspended 3-lens dark signal housing boxes with visors at z = 2.60 and z = 4.40
    for (float sz : {2.60f, 4.40f}) {
        // Mounting hanger bracket from arm down to housing
        mb.addCylinder({0.0f, 6.02f, sz}, {0.0f, 6.28f, sz}, 0.032f, 0.032f, 8, poleCol, false, false, 0.85f, 0.96f);
        // High-contrast backplate trim & slim dark signal box (x in [-0.075..+0.075] so TrafficSignalBulb protrudes both sides!)
        mb.addBox({-0.065f, 5.06f, sz - 0.20f}, {0.065f, 6.04f, sz + 0.20f}, yellowBorder, 0.2f, 0.8f, 0.84f, 0.98f, true);
        mb.addBox({-0.078f, 5.10f, sz - 0.16f}, {0.078f, 6.00f, sz + 0.16f}, housingCol, 0.2f, 0.6f, 0.78f, 0.94f, true);

        // Protective sun-hood visors above all 3 lenses on BOTH +X and -X faces
        for (float ly : {5.82f, 5.55f, 5.28f}) {
            mb.addBox({-0.21f, ly + 0.095f, sz - 0.11f}, {0.21f, ly + 0.125f, sz + 0.11f}, visorCol, 0.2f, 0.2f, 0.76f, 0.92f, true);
        }
    }
    return std::move(mb.data);
}

// Smooth glowing round traffic signal lens dome/sphere (radius 0.115m, protrudes cleanly out both ±X faces of housing!)
MeshData buildTrafficSignalBulb() {
    MeshBuilder mb;
    mb.addEllipsoid({0.0f, 0.0f, 0.0f}, {0.118f, 0.105f, 0.105f}, 10, 14, {1.0f, 1.0f, 1.0f}, 0.0f, 1, 1.0f, 1.0f);
    return std::move(mb.data);
}

// ============================================================================
// 4. Organic Vegetation: Deciduous Trees, Coastal Palms & Ornamental Bushes
// ============================================================================
MeshData buildTreeTrunk() {
    MeshBuilder mb;
    const Vec3 barkCol{0.44f, 0.32f, 0.22f};
    const Vec3 barkDark{0.34f, 0.24f, 0.16f};

    std::vector<MeshBuilder::LoftRing> trunk = {
        {{ 0.00f, 0.00f,  0.00f}, 0.38f, 0.36f, barkDark,       0.56f, rigidBone()},
        {{ 0.02f, 0.55f, -0.02f}, 0.25f, 0.24f, barkDark * 1.1f,0.74f, rigidBone()},
        {{ 0.04f, 1.35f, -0.01f}, 0.21f, 0.20f, barkCol,        0.84f, rigidBone()},
        {{-0.03f, 2.25f,  0.04f}, 0.17f, 0.16f, barkCol,        0.90f, rigidBone()},
        {{ 0.01f, 3.25f, -0.02f}, 0.12f, 0.12f, barkCol * 1.05f,0.96f, rigidBone()}
    };
    mb.addOrganicLoft(trunk, 12, false, true, 2.5f);

    // 5 forked canopy boughs
    mb.addCylinder({0.00f, 2.65f, 0.00f}, { 0.92f, 4.15f,  0.46f}, 0.105f, 0.048f, 8, barkCol, false, true, 0.86f, 0.96f);
    mb.addCylinder({0.00f, 2.78f, 0.00f}, {-0.86f, 4.25f,  0.40f}, 0.100f, 0.045f, 8, barkCol, false, true, 0.86f, 0.96f);
    mb.addCylinder({0.00f, 2.88f, 0.00f}, { 0.12f, 4.40f, -0.88f}, 0.098f, 0.045f, 8, barkCol, false, true, 0.86f, 0.96f);
    mb.addCylinder({0.00f, 3.05f, 0.00f}, {-0.48f, 4.55f, -0.52f}, 0.075f, 0.038f, 7, barkCol, false, true, 0.90f, 0.98f);
    mb.addCylinder({0.00f, 3.10f, 0.00f}, { 0.45f, 4.70f,  0.15f}, 0.075f, 0.035f, 7, barkCol, false, true, 0.90f, 0.98f);
    return std::move(mb.data);
}

MeshData buildTreeCanopy() {
    MeshBuilder mb;
    // 10 lush overlapping organic foliage crowns with dappled shade gradient
    mb.addEllipsoid({ 0.00f, 5.05f,  0.00f}, {1.88f, 1.55f, 1.88f}, 8, 12, {0.30f, 0.54f, 0.22f}, 0.16f, 11, 0.56f, 1.00f);
    mb.addEllipsoid({ 1.25f, 4.30f,  0.58f}, {1.28f, 1.05f, 1.22f}, 7, 10, {0.35f, 0.58f, 0.24f}, 0.18f, 22, 0.58f, 0.98f);
    mb.addEllipsoid({-1.18f, 4.40f,  0.52f}, {1.25f, 1.08f, 1.20f}, 7, 10, {0.28f, 0.50f, 0.21f}, 0.18f, 33, 0.56f, 0.96f);
    mb.addEllipsoid({ 0.18f, 4.50f, -1.20f}, {1.30f, 1.12f, 1.18f}, 7, 10, {0.33f, 0.56f, 0.23f}, 0.18f, 44, 0.58f, 0.98f);
    mb.addEllipsoid({-0.48f, 4.05f,  1.22f}, {1.15f, 0.94f, 1.12f}, 7, 10, {0.37f, 0.60f, 0.25f}, 0.16f, 55, 0.60f, 0.96f);
    mb.addEllipsoid({ 0.85f, 4.25f, -0.82f}, {1.10f, 0.92f, 1.06f}, 6, 9,  {0.32f, 0.55f, 0.23f}, 0.16f, 66, 0.58f, 0.96f);
    mb.addEllipsoid({-0.95f, 4.55f, -0.78f}, {1.12f, 0.96f, 1.08f}, 6, 9,  {0.29f, 0.52f, 0.22f}, 0.17f, 77, 0.60f, 0.98f);
    mb.addEllipsoid({ 0.68f, 5.85f, -0.22f}, {1.12f, 0.95f, 1.08f}, 7, 10, {0.40f, 0.65f, 0.27f}, 0.15f, 88, 0.72f, 1.00f);
    mb.addEllipsoid({-0.58f, 5.75f,  0.30f}, {1.06f, 0.90f, 1.02f}, 7, 10, {0.36f, 0.60f, 0.25f}, 0.15f, 99, 0.70f, 1.00f);
    mb.addEllipsoid({ 0.05f, 6.25f,  0.02f}, {0.92f, 0.78f, 0.90f}, 6, 9,  {0.42f, 0.68f, 0.29f}, 0.14f, 107, 0.78f, 1.00f);
    return std::move(mb.data);
}

// Gently curved ringed coastal palm trunk (Y = 0..7.2m, leaning gracefully toward +X/+Z)
MeshData buildPalmTrunk() {
    MeshBuilder mb;
    const Vec3 barkLight{0.56f, 0.45f, 0.34f};
    const Vec3 barkRing{0.42f, 0.33f, 0.24f};

    constexpr int RINGS = 16;
    std::vector<MeshBuilder::LoftRing> spine;
    spine.reserve(RINGS * 2);
    for (int i = 0; i <= RINGS; ++i) {
        float t = float(i) / float(RINGS);
        float y = t * 7.20f;
        float leanX = std::sin(t * HALF_PI * 1.15f) * 0.85f;
        float leanZ = (t * t) * 0.42f;
        float baseR = lerpf(0.32f, 0.125f, std::pow(t, 0.65f));
        float ringFlare = ((i & 1) == 0) ? 1.06f : 0.95f;
        Vec3 col = ((i & 1) == 0) ? barkLight : barkRing;
        float ao = lerpf(0.60f, 0.98f, t);
        spine.push_back({{leanX, y, leanZ}, baseR * ringFlare, baseR * ringFlare, col, ao, rigidBone()});
    }
    mb.addOrganicLoft(spine, 12, false, true, 8.0f);

    // Fibrous palm crownshaft bulb at top (0.85, 7.20, 0.42)
    mb.addEllipsoid({0.85f, 7.22f, 0.42f}, {0.20f, 0.24f, 0.20f}, 6, 10, {0.36f, 0.46f, 0.24f}, 0.08f, 13, 0.75f, 0.98f);
    return std::move(mb.data);
}

// 12 gracefully arched tropical palm frond blades fanning outward from top of PalmTrunk (0.85, 7.28, 0.42)
MeshData buildPalmFronds() {
    MeshBuilder mb;
    const Vec3 crownOrigin{0.85f, 7.28f, 0.42f};
    const Vec3 frondBase{0.28f, 0.52f, 0.18f};
    const Vec3 frondTip{0.44f, 0.68f, 0.24f};
    const Vec3 coconutCol{0.34f, 0.24f, 0.14f};

    // 3 tucked coconuts under the crown
    for (int c = 0; c < 3; ++c) {
        float a = float(c) * (TWO_PI / 3.0f) + 0.4f;
        mb.addEllipsoid(crownOrigin + Vec3(std::cos(a) * 0.17f, -0.18f, std::sin(a) * 0.17f),
                        {0.10f, 0.12f, 0.10f}, 5, 8, coconutCol, 0.0f, uint32_t(c + 1), 0.65f, 0.95f);
    }

    // 2 tiers of arched fronds (7 lower sweeping fronds + 5 upper steeper fronds = 12 lush blades!)
    struct FrondSpec { int count; float pitchLift; float length; float width; float droop; float phaseOff; };
    const FrondSpec tiers[2] = {
        {7, 0.55f, 3.15f, 0.56f, 1.55f, 0.0f},
        {5, 1.15f, 2.45f, 0.46f, 1.05f, 0.35f}
    };

    for (const auto& tier : tiers) {
        for (int f = 0; f < tier.count; ++f) {
            float yaw = (TWO_PI * float(f)) / float(tier.count) + tier.phaseOff;
            Vec3 fwd{std::cos(yaw), 0.0f, std::sin(yaw)};
            Vec3 right{-fwd.z, 0.0f, fwd.x};

            constexpr int SEGS = 7;
            Vec3 prevC, prevL, prevR;
            for (int s = 0; s <= SEGS; ++s) {
                float t = float(s) / float(SEGS);
                float dist = t * tier.length;
                float archY = tier.pitchLift * std::sin(t * PI * 0.72f) - tier.droop * (t * t);
                float halfW = tier.width * std::sin(std::pow(t, 0.68f) * PI) * (1.0f - 0.15f * t);
                float vFold = halfW * 0.24f; // V-folded tropical leaflet cross-section

                Vec3 cPos = crownOrigin + fwd * dist + Vec3(0.0f, archY, 0.0f);
                Vec3 lPos = cPos - right * halfW - Vec3(0.0f, vFold, 0.0f);
                Vec3 rPos = cPos + right * halfW - Vec3(0.0f, vFold, 0.0f);

                if (s > 0) {
                    float tPrev = float(s - 1) / float(SEGS);
                    Vec3 col = lerp(frondBase, frondTip, (t + tPrev) * 0.5f);
                    float ao0 = lerpf(0.70f, 1.00f, tPrev);
                    float ao1 = lerpf(0.70f, 1.00f, t);

                    // Top faces of left & right V-blades
                    mb.addQuad(prevL, prevC, cPos, lPos, {0,tPrev}, {0.5f,tPrev}, {0.5f,t}, {0,t}, col, ao0, ao0, ao1, ao1);
                    mb.addQuad(prevC, prevR, rPos, cPos, {0.5f,tPrev}, {1,tPrev}, {1,t}, {0.5f,t}, col, ao0, ao0, ao1, ao1);
                    // Underside faces so fronds look thick & solid from street level looking up!
                    mb.addQuad(prevC, prevL, lPos, cPos, {0.5f,tPrev}, {0,tPrev}, {0,t}, {0.5f,t}, col * 0.78f, ao0 * 0.85f, ao0 * 0.85f, ao1 * 0.85f, ao1 * 0.85f);
                    mb.addQuad(prevR, prevC, cPos, rPos, {1,tPrev}, {0.5f,tPrev}, {0.5f,t}, {1,t}, col * 0.78f, ao0 * 0.85f, ao0 * 0.85f, ao1 * 0.85f, ao1 * 0.85f);
                }
                prevC = cPos; prevL = lPos; prevR = rPos;
            }
        }
    }
    return std::move(mb.data);
}

// Multi-lobed rounded ornamental park hedge / shrub cluster (grounded at Y=0)
MeshData buildBushCluster() {
    MeshBuilder mb;
    mb.addEllipsoid({ 0.00f, 0.44f,  0.00f}, {0.72f, 0.50f, 0.68f}, 7, 10, {0.26f, 0.50f, 0.22f}, 0.16f, 301, 0.52f, 0.98f);
    mb.addEllipsoid({ 0.48f, 0.36f,  0.22f}, {0.52f, 0.40f, 0.48f}, 6, 8,  {0.31f, 0.55f, 0.24f}, 0.18f, 302, 0.54f, 0.96f);
    mb.addEllipsoid({-0.46f, 0.38f, -0.18f}, {0.50f, 0.42f, 0.50f}, 6, 8,  {0.24f, 0.46f, 0.20f}, 0.18f, 303, 0.52f, 0.95f);
    mb.addEllipsoid({ 0.10f, 0.34f, -0.45f}, {0.46f, 0.38f, 0.44f}, 6, 8,  {0.34f, 0.58f, 0.26f}, 0.16f, 304, 0.56f, 0.96f);
    mb.addEllipsoid({-0.14f, 0.58f,  0.24f}, {0.44f, 0.36f, 0.42f}, 6, 8,  {0.36f, 0.62f, 0.27f}, 0.15f, 305, 0.66f, 1.00f);
    return std::move(mb.data);
}

// ============================================================================
// 5. Urban Roadside Decor: FireHydrant, Mailbox, BusStop, BenchProp, TrashBin, CrateProp
// ============================================================================
MeshData buildFireHydrant() {
    MeshBuilder mb;
    const Vec3 body{1.0f, 1.0f, 1.0f};      // Tinted crimson red by city instance
    const Vec3 capSilver{0.82f, 0.84f, 0.86f};

    // Classic lathe-turned cast-iron hydrant barrel + flanged base + domed bonnet + top nut
    std::vector<MeshBuilder::LathePt> prof = {
        {0.00f, 0.19f, body * 0.82f, 0.62f},
        {0.06f, 0.19f, body * 0.88f, 0.72f},
        {0.08f, 0.145f,body * 0.92f, 0.78f},
        {0.18f, 0.132f,body,         0.86f},
        {0.58f, 0.128f,body,         0.94f},
        {0.62f, 0.162f,body * 1.04f, 0.96f}, // Upper collar flange
        {0.66f, 0.140f,body,         0.96f},
        {0.74f, 0.122f,body * 0.98f, 0.98f}, // Domed bonnet
        {0.80f, 0.065f,body * 0.96f, 1.00f},
        {0.82f, 0.036f,capSilver,    1.00f}, // Pentagonal operating nut
        {0.88f, 0.032f,capSilver,    1.00f},
        {0.89f, 0.001f,capSilver,    1.00f}
    };
    mb.addLathe(prof, 16, false);

    // Side hose nozzles (±X) + front steamer nozzle (+Z) with cap nuts
    mb.addCylinder({-0.19f, 0.49f, 0.0f}, {0.19f, 0.49f, 0.0f}, 0.052f, 0.052f, 10, body * 0.96f, true, true, 0.86f, 0.98f);
    mb.addCylinder({-0.21f, 0.49f, 0.0f}, {0.21f, 0.49f, 0.0f}, 0.032f, 0.032f, 8,  capSilver, true, true, 0.90f, 1.0f);
    mb.addCylinder({0.0f, 0.46f, 0.06f},  {0.0f, 0.46f, 0.21f}, 0.068f, 0.066f, 12, body * 0.96f, false, true, 0.86f, 0.98f);
    mb.addCylinder({0.0f, 0.46f, 0.20f},  {0.0f, 0.46f, 0.23f}, 0.040f, 0.036f, 8,  capSilver, false, true, 0.90f, 1.0f);
    return std::move(mb.data);
}

MeshData buildMailbox() {
    MeshBuilder mb;
    const Vec3 boxCol{1.0f, 1.0f, 1.0f}; // Tinted postal blue by city instance
    const Vec3 trimCol{0.78f, 0.80f, 0.84f};

    // 4 sturdy cast legs grounded at Y=0
    for (float sx : {-0.20f, 0.20f}) {
        for (float sz : {-0.20f, 0.20f}) {
            mb.addBox({sx - 0.028f, 0.00f, sz - 0.028f}, {sx + 0.028f, 0.24f, sz + 0.028f},
                      boxCol * 0.78f, 0.2f, 0.4f, 0.60f, 0.82f, true);
        }
    }
    // Lower rectangular collection cabinet
    mb.addBox({-0.24f, 0.24f, -0.24f}, {0.24f, 0.98f, 0.24f}, boxCol, 0.6f, 0.8f, 0.76f, 0.96f, true);

    // Smooth 12-segment vaulted arch top spanning X = [-0.24..+0.24] extruded along Z = [-0.24..+0.24]
    constexpr int ARCH = 12;
    for (int i = 0; i < ARCH; ++i) {
        float a0 = PI * float(i) / float(ARCH);
        float a1 = PI * float(i + 1) / float(ARCH);
        float x0 = -std::cos(a0) * 0.24f, y0 = 0.98f + std::sin(a0) * 0.24f;
        float x1 = -std::cos(a1) * 0.24f, y1 = 0.98f + std::sin(a1) * 0.24f;
        mb.addQuad({x0, y0, 0.24f}, {x1, y1, 0.24f}, {x1, y1, -0.24f}, {x0, y0, -0.24f},
                   {0,0}, {0.2f,0}, {0.2f,1}, {0,1}, boxCol * 1.02f, 0.94f, 0.96f, 0.96f, 0.94f);
        // Front & back arch end caps
        mb.addTri({0.0f, 0.98f,  0.24f}, {x0, y0,  0.24f}, {x1, y1,  0.24f}, {0.5f,0}, {0,1}, {1,1}, boxCol, 0.92f, 0.96f, 0.96f, {0,0,1});
        mb.addTri({0.0f, 0.98f, -0.24f}, {x1, y1, -0.24f}, {x0, y0, -0.24f}, {0.5f,0}, {1,1}, {0,1}, boxCol, 0.92f, 0.96f, 0.96f, {0,0,-1});
    }

    // Protruding mail drop chute hood & silver pull handle on +Z
    mb.addFrustum(0.0f, 0.28f, 0.78f, 0.96f, 0.20f, 0.08f, 0.20f, 0.04f, boxCol * 0.92f, 0.4f, 0.3f, 0.80f, 0.96f, true, true);
    mb.addCylinder({-0.11f, 0.84f, 0.36f}, {0.11f, 0.84f, 0.36f}, 0.012f, 0.012f, 8, trimCol, true, true, 0.90f, 1.0f);
    return std::move(mb.data);
}

MeshData buildBusStop() {
    MeshBuilder mb;
    const Vec3 steelCol{0.30f, 0.34f, 0.38f};
    const Vec3 glassCol{0.58f, 0.74f, 0.84f};
    const Vec3 roofCol{0.76f, 0.79f, 0.84f};
    const Vec3 adBoxCol{0.96f, 0.86f, 0.64f};
    const Vec3 benchWood{0.70f, 0.48f, 0.30f};

    // Twin structural steel posts & back frame (open toward +Z road!)
    for (float px : {-1.95f, 0.0f, 1.95f}) {
        mb.addCylinder({px, 0.00f, -0.68f}, {px, 2.52f, -0.68f}, 0.055f, 0.050f, 10, steelCol, false, true, 0.64f, 0.96f);
    }
    // Side windscreen support post on -X (ad-box side)
    mb.addCylinder({-1.95f, 0.00f, 0.56f}, {-1.95f, 2.58f, 0.56f}, 0.055f, 0.050f, 10, steelCol, false, true, 0.64f, 0.96f);

    // Sleek gently arched cantilevered transit canopy roof
    constexpr int ROOF_SEGS = 6;
    for (int i = 0; i < ROOF_SEGS; ++i) {
        float t0 = float(i) / float(ROOF_SEGS);
        float t1 = float(i + 1) / float(ROOF_SEGS);
        float z0 = lerpf(-0.92f, 0.88f, t0);
        float z1 = lerpf(-0.92f, 0.88f, t1);
        float y0 = 2.50f + 0.16f * std::sin(t0 * PI);
        float y1 = 2.50f + 0.16f * std::sin(t1 * PI);
        mb.addQuad({-2.20f, y0, z0}, {2.20f, y0, z0}, {2.20f, y1, z1}, {-2.20f, y1, z1},
                   {0,t0}, {2,t0}, {2,t1}, {0,t1}, roofCol, 0.94f, 0.94f, 0.98f, 0.98f, {0,1,0});
        mb.addQuad({2.20f, y0 - 0.06f, z0}, {-2.20f, y0 - 0.06f, z0}, {-2.20f, y1 - 0.06f, z1}, {2.20f, y1 - 0.06f, z1},
                   {0,t0}, {2,t0}, {2,t1}, {0,t1}, steelCol * 1.2f, 0.78f, 0.78f, 0.82f, 0.82f, {0,-1,0});
    }
    // Roof fascia side trim beams
    mb.addBox({-2.22f, 2.46f, -0.92f}, {-2.14f, 2.60f, 0.88f}, steelCol, 0.2f, 1.5f, 0.86f, 0.98f, true);
    mb.addBox({ 2.14f, 2.46f, -0.92f}, { 2.22f, 2.60f, 0.88f}, steelCol, 0.2f, 1.5f, 0.86f, 0.98f, true);

    // Rear framed tempered glass windscreen panel
    mb.addBox({-1.90f, 0.22f, -0.70f}, {1.90f, 2.38f, -0.66f}, glassCol, 2.0f, 1.5f, 0.82f, 0.98f, true);
    mb.addBox({-1.96f, 0.18f, -0.72f}, {1.96f, 0.25f, -0.64f}, steelCol, 2.0f, 0.2f, 0.72f, 0.88f, true);
    mb.addBox({-1.96f, 2.36f, -0.72f}, {1.96f, 2.44f, -0.64f}, steelCol, 2.0f, 0.2f, 0.88f, 0.98f, true);

    // Illuminated vertical City Ad-Lightbox on -X side
    mb.addBox({-2.02f, 0.24f, -0.62f}, {-1.88f, 2.36f, 0.52f}, steelCol, 0.4f, 1.5f, 0.76f, 0.96f, true);
    mb.addBox({-2.035f, 0.34f, -0.52f}, {-1.865f, 2.24f, 0.42f}, adBoxCol, 0.6f, 1.0f, 0.96f, 1.0f, false);

    // Integrated wooden waiting bench
    mb.addBox({-1.40f, 0.44f, -0.54f}, {1.50f, 0.50f, -0.10f}, benchWood, 1.5f, 0.3f, 0.82f, 0.98f, true);
    mb.addBox({-1.10f, 0.00f, -0.44f}, {-1.02f, 0.44f, -0.18f}, steelCol, 0.2f, 0.4f, 0.66f, 0.84f, false);
    mb.addBox({ 1.12f, 0.00f, -0.44f}, { 1.20f, 0.44f, -0.18f}, steelCol, 0.2f, 0.4f, 0.66f, 0.84f, false);
    return std::move(mb.data);
}

MeshData buildBenchProp() {
    MeshBuilder mb;
    const Vec3 woodSlat{1.0f, 0.92f, 0.82f};
    const Vec3 castIron{0.22f, 0.24f, 0.26f};

    // Sculpted cast-iron leg & armrest frames at X = ±0.78
    for (float sx : {-0.78f, 0.78f}) {
        mb.addCylinder({sx, 0.00f,  0.22f}, {sx, 0.44f,  0.22f}, 0.028f, 0.025f, 8, castIron, false, true, 0.64f, 0.86f);
        mb.addCylinder({sx, 0.00f, -0.22f}, {sx, 0.44f, -0.22f}, 0.028f, 0.025f, 8, castIron, false, true, 0.64f, 0.86f);
        mb.addCylinder({sx, 0.44f, -0.22f}, {sx, 0.84f, -0.32f}, 0.025f, 0.022f, 8, castIron, false, true, 0.84f, 0.98f);
        mb.addBox({sx - 0.025f, 0.41f, -0.24f}, {sx + 0.025f, 0.46f, 0.25f}, castIron, 0.2f, 0.3f, 0.78f, 0.94f, true);
        // Curved armrest loop
        mb.addCylinder({sx, 0.45f,  0.20f}, {sx, 0.62f,  0.18f}, 0.020f, 0.020f, 6, castIron, false, true, 0.82f, 0.96f);
        mb.addCylinder({sx, 0.62f,  0.18f}, {sx, 0.63f, -0.26f}, 0.022f, 0.020f, 6, castIron, true, true, 0.88f, 0.98f);
    }

    // 4 contoured wooden seat slats
    for (int i = 0; i < 4; ++i) {
        float z = lerpf(-0.18f, 0.22f, float(i) / 3.0f);
        float y = 0.455f + (i == 3 ? -0.012f : 0.0f);
        mb.addBox({-0.92f, y, z - 0.042f}, {0.92f, y + 0.032f, z + 0.042f}, woodSlat, 1.5f, 0.2f, 0.84f, 0.98f, true);
    }
    // 3 reclined wooden backrest slats
    for (int i = 0; i < 3; ++i) {
        float t = float(i) / 2.0f;
        float y = lerpf(0.56f, 0.80f, t);
        float z = lerpf(-0.23f, -0.30f, t);
        mb.addBox({-0.92f, y - 0.04f, z - 0.018f}, {0.92f, y + 0.04f, z + 0.018f}, woodSlat * 0.98f, 1.5f, 0.2f, 0.86f, 1.0f, true);
    }
    return std::move(mb.data);
}

MeshData buildTrashBin() {
    MeshBuilder mb;
    const Vec3 bodyCol{1.0f, 1.0f, 1.0f};
    const Vec3 linerCol{0.18f, 0.20f, 0.22f};
    const Vec3 rimCol{0.72f, 0.75f, 0.78f};

    // Inner dark trash liner cylinder
    mb.addCylinder({0.0f, 0.04f, 0.0f}, {0.0f, 0.72f, 0.0f}, 0.23f, 0.24f, 14, linerCol, false, true, 0.58f, 0.84f);

    // Base ring & upper rim ring
    mb.addCylinder({0.0f, 0.00f, 0.0f}, {0.0f, 0.07f, 0.0f}, 0.275f, 0.275f, 16, rimCol * 0.82f, false, true, 0.62f, 0.86f);
    mb.addCylinder({0.0f, 0.68f, 0.0f}, {0.0f, 0.74f, 0.0f}, 0.285f, 0.285f, 16, rimCol, true, true, 0.84f, 0.98f);

    // 12 vertical architectural slats around the perimeter
    for (int i = 0; i < 12; ++i) {
        float a = (TWO_PI * float(i)) / 12.0f;
        float px = std::cos(a) * 0.265f;
        float pz = std::sin(a) * 0.265f;
        mb.addCylinder({px, 0.06f, pz}, {px, 0.70f, pz}, 0.022f, 0.022f, 6, bodyCol, false, false, 0.76f, 0.96f);
    }

    // 2 support posts holding smooth domed rain-hood lid
    mb.addCylinder({-0.25f, 0.72f, 0.0f}, {-0.25f, 0.88f, 0.0f}, 0.020f, 0.020f, 6, rimCol, false, false, 0.86f, 0.96f);
    mb.addCylinder({ 0.25f, 0.72f, 0.0f}, { 0.25f, 0.88f, 0.0f}, 0.020f, 0.020f, 6, rimCol, false, false, 0.86f, 0.96f);
    std::vector<MeshBuilder::LathePt> dome = {
        {0.84f, 0.295f, bodyCol * 0.92f, 0.88f},
        {0.89f, 0.275f, bodyCol,         0.94f},
        {0.94f, 0.205f, bodyCol * 1.02f, 0.98f},
        {0.98f, 0.095f, bodyCol * 1.04f, 1.00f},
        {0.99f, 0.001f, bodyCol * 1.04f, 1.00f}
    };
    mb.addLathe(dome, 16, false);
    return std::move(mb.data);
}

MeshData buildCrateProp() {
    MeshBuilder mb;
    const Vec3 mainBody{1.0f, 1.0f, 1.0f};
    const Vec3 frameSteel{0.78f, 0.79f, 0.81f};
    const Vec3 lockBar{0.62f, 0.65f, 0.68f};

    mb.addBox({-0.475f, 0.03f, -0.475f}, {0.475f, 0.97f, 0.475f}, mainBody, 2.0f, 1.0f, 0.68f, 0.96f, true);
    for (int i = -4; i <= 4; ++i) {
        float rz = float(i) * 0.095f;
        mb.addBox({-0.495f, 0.06f, rz - 0.022f}, {-0.472f, 0.94f, rz + 0.022f}, mainBody * 0.96f, 0.2f, 1.0f, 0.72f, 0.96f, false);
        mb.addBox({ 0.472f, 0.06f, rz - 0.022f}, { 0.495f, 0.94f, rz + 0.022f}, mainBody * 0.96f, 0.2f, 1.0f, 0.72f, 0.96f, false);
    }
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.0f, 1.0f}) {
            mb.addBox({sx * 0.465f - 0.035f, 0.00f, sz * 0.465f - 0.035f},
                      {sx * 0.465f + 0.035f, 1.00f, sz * 0.465f + 0.035f}, frameSteel, 0.2f, 1.0f, 0.68f, 0.98f, true);
        }
        mb.addBox({sx * 0.465f - 0.035f, 0.95f, -0.50f}, {sx * 0.465f + 0.035f, 1.00f, 0.50f}, frameSteel, 0.2f, 2.0f, 0.88f, 1.0f, true);
        mb.addBox({sx * 0.465f - 0.035f, 0.00f, -0.50f}, {sx * 0.465f + 0.035f, 0.05f, 0.50f}, frameSteel, 0.2f, 2.0f, 0.62f, 0.82f, true);
    }
    for (float bx : {-0.22f, -0.07f, 0.07f, 0.22f}) {
        mb.addBox({bx - 0.012f, 0.08f, 0.475f}, {bx + 0.012f, 0.92f, 0.502f}, lockBar, 0.1f, 1.0f, 0.80f, 0.98f, false);
    }
    return std::move(mb.data);
}

// ============================================================================
// 6. HIGH-RES SMOOTH CURVED AUTOMOTIVE SHELL ENGINE (14-Point Rounded Cross-Sections!)
//    ZERO PS1 boxes: every vehicle uses welded multi-station smooth spline lofting
//    with curved rocker panels, bulging sculpted fenders, rounded hood crowns,
//    curved wheel arch flares, raked glass windshields, and liquid clearcoat normals!
// ============================================================================
struct SmoothCarStation {
    float z;
    float yBot;       // Underbody sill height
    float yMid;       // Beltline bulge height
    float yTop;       // Fender shoulder height
    float yCrown;     // Center hood/deck/roof crown height (higher than yTop for smooth camber!)
    float wBot;       // Lower rocker half-width
    float wMid;       // Widest body bulge half-width
    float wTop;       // Fender top shoulder half-width
    Vec3 rgb{1.0f, 1.0f, 1.0f};
};

// Generates a smooth welded 14-point closed cross-section loft with auto-averaged smooth normals!
void addSmoothCarShell(MeshBuilder& mb, const std::vector<SmoothCarStation>& st,
                       bool capBack = true, bool capFront = true,
                       float aoBot = 0.62f, float aoTop = 1.0f,
                       const Vec4& bone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
    if (st.size() < 2) return;
    constexpr int RING_PTS = 14;
    size_t startV = mb.data.vertices.size();
    size_t startI = mb.data.indices.size();

    auto sampleRing = [](const SmoothCarStation& s, std::array<Vec3, RING_PTS>& pts, std::array<float, RING_PTS>& aos) {
        float yL = lerpf(s.yBot, s.yMid, 0.38f);
        float wL = lerpf(s.wBot, s.wMid, 0.72f);
        float yU = lerpf(s.yMid, s.yTop, 0.65f);
        float wU = lerpf(s.wMid, s.wTop, 0.52f);
        float wC = s.wTop * 0.52f;
        float yC = lerpf(s.yTop, s.yCrown, 0.78f);

        // Counter-clockwise ring looking from +Z toward -Z:
        // 0: bottom center -> +X side up -> top crown -> -X side down -> bottom center
        pts[0]  = { 0.0f,   s.yBot,   s.z}; aos[0]  = 0.50f;
        pts[1]  = { s.wBot, s.yBot,   s.z}; aos[1]  = 0.60f;
        pts[2]  = { wL,     yL,       s.z}; aos[2]  = 0.74f;
        pts[3]  = { s.wMid, s.yMid,   s.z}; aos[3]  = 0.86f;
        pts[4]  = { wU,     yU,       s.z}; aos[4]  = 0.94f;
        pts[5]  = { s.wTop, s.yTop,   s.z}; aos[5]  = 0.98f;
        pts[6]  = { wC,     yC,       s.z}; aos[6]  = 1.00f;
        pts[7]  = { 0.0f,   s.yCrown, s.z}; aos[7]  = 1.00f;
        pts[8]  = {-wC,     yC,       s.z}; aos[8]  = 1.00f;
        pts[9]  = {-s.wTop, s.yTop,   s.z}; aos[9]  = 0.98f;
        pts[10] = {-wU,     yU,       s.z}; aos[10] = 0.94f;
        pts[11] = {-s.wMid, s.yMid,   s.z}; aos[11] = 0.86f;
        pts[12] = {-wL,     yL,       s.z}; aos[12] = 0.74f;
        pts[13] = {-s.wBot, s.yBot,   s.z}; aos[13] = 0.60f;
    };

    const int rows = static_cast<int>(st.size());
    const int cols = RING_PTS + 1;

    for (int r = 0; r < rows; ++r) {
        std::array<Vec3, RING_PTS> pts;
        std::array<float, RING_PTS> aos;
        sampleRing(st[static_cast<size_t>(r)], pts, aos);
        float v = float(r) / float(rows - 1) * 2.0f;
        Vec3 center{0.0f, (st[static_cast<size_t>(r)].yBot + st[static_cast<size_t>(r)].yCrown) * 0.5f, st[static_cast<size_t>(r)].z};

        for (int c = 0; c <= RING_PTS; ++c) {
            int k = c % RING_PTS;
            float u = float(c) / float(RING_PTS);
            Vec3 n = normalize(pts[k] - center);
            float ao = lerpf(aoBot, aoTop, (aos[k] - 0.5f) * 2.0f);
            Vec3 col = (k == 0 || k == 1 || k == 13) ? (st[static_cast<size_t>(r)].rgb * 0.45f) : st[static_cast<size_t>(r)].rgb;
            mb.addVertex(pts[k], n, computeOrthoTangent(n, {0, 0, 1}), {u, v}, Vec4(col, ao), bone);
        }
    }

    // Verify outward winding
    bool invert = false;
    {
        uint32_t i0 = static_cast<uint32_t>(startV + 3);
        uint32_t i1 = i0 + 1;
        uint32_t i2 = i0 + cols;
        Vec3 gn = cross(mb.data.vertices[i1].pos - mb.data.vertices[i0].pos,
                        mb.data.vertices[i2].pos - mb.data.vertices[i0].pos);
        if (dot(gn, Vec3(1.0f, 0.2f, 0.0f)) < 0.0f) invert = true;
    }

    for (int r = 0; r + 1 < rows; ++r) {
        for (int c = 0; c < RING_PTS; ++c) {
            uint32_t i0 = static_cast<uint32_t>(startV + r * cols + c);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + cols;
            uint32_t i3 = i2 + 1;
            if (!invert) {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i1); mb.data.indices.push_back(i2);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i3); mb.data.indices.push_back(i2);
            } else {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i2); mb.data.indices.push_back(i1);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i2); mb.data.indices.push_back(i3);
            }
        }
    }

    mb.recomputeSmoothNormals(startV, startI);

    // Flat crisp front/rear fascia end caps
    if (capBack) {
        const auto& s = st.front();
        Vec3 center{0.0f, (s.yBot + s.yCrown) * 0.5f, s.z};
        for (int c = 0; c < RING_PTS; ++c) {
            uint32_t i0 = static_cast<uint32_t>(startV + c);
            uint32_t i1 = i0 + 1;
            mb.addTri(center, mb.data.vertices[i0].pos, mb.data.vertices[i1].pos,
                      {0.5f, 0.5f}, {0,0}, {1,0}, s.rgb * 0.94f, 0.80f, 0.85f, 0.85f, {0,0,-1}, bone);
        }
    }
    if (capFront) {
        const auto& s = st.back();
        Vec3 center{0.0f, (s.yBot + s.yCrown) * 0.5f, s.z};
        size_t lastRow = startV + size_t(rows - 1) * cols;
        for (int c = 0; c < RING_PTS; ++c) {
            uint32_t i0 = static_cast<uint32_t>(lastRow + c);
            uint32_t i1 = i0 + 1;
            mb.addTri(center, mb.data.vertices[i0].pos, mb.data.vertices[i1].pos,
                      {0.5f, 0.5f}, {0,0}, {1,0}, s.rgb * 0.94f, 0.80f, 0.85f, 0.85f, {0,0,1}, bone);
        }
    }
}

// Sculpted curved wheel-arch flare & recessed dark wheel well liner around (sideX, wheelY, wheelZ)
void addCurvedWheelArch(MeshBuilder& mb, float sideX, float wheelY, float wheelZ,
                        float archR, float flareOut, const Vec3& paintCol,
                        const Vec4& lipBone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
    float sign = (sideX >= 0.0f) ? 1.0f : -1.0f;
    const Vec3 linerCol{0.08f, 0.08f, 0.09f};
    const Vec4 trimB = carTrimBone();
    constexpr int SEGS = 10;

    for (int i = 0; i < SEGS; ++i) {
        float a0 = lerpf(-0.12f, PI + 0.12f, float(i) / float(SEGS));
        float a1 = lerpf(-0.12f, PI + 0.12f, float(i + 1) / float(SEGS));
        float c0 = std::cos(a0), s0 = std::sin(a0);
        float c1 = std::cos(a1), s1 = std::sin(a1);

        float rIn = archR;
        float rOut = archR + 0.085f;
        float xIn = sideX - sign * 0.12f;
        float xMid = sideX + sign * flareOut;
        float xRim = sideX + sign * (flareOut + 0.032f);

        Vec3 pIn0{xIn,  wheelY + s0 * rIn,  wheelZ + c0 * rIn};
        Vec3 pIn1{xIn,  wheelY + s1 * rIn,  wheelZ + c1 * rIn};
        Vec3 pLip0{xRim, wheelY + s0 * rIn,  wheelZ + c0 * rIn};
        Vec3 pLip1{xRim, wheelY + s1 * rIn,  wheelZ + c1 * rIn};
        Vec3 pOut0{xMid, wheelY + s0 * rOut, wheelZ + c0 * rOut};
        Vec3 pOut1{xMid, wheelY + s1 * rOut, wheelZ + c1 * rOut};

        // Dark recessed wheel well inner barrel (matte rubberized liner)
        mb.addQuad(pIn0, pIn1, pLip1, pLip0, {0,0}, {0.2f,0}, {0.2f,1}, {0,1},
                   linerCol, 0.45f, 0.45f, 0.62f, 0.62f, {0.0f, -s0, -c0}, trimB);
        // Sculpted outward fender lip flare
        mb.addQuad(pLip0, pLip1, pOut1, pOut0, {0,0}, {0.2f,0}, {0.2f,0.3f}, {0,0.3f},
                   paintCol * 0.98f, 0.84f, 0.84f, 0.98f, 0.98f, {sign, 0.25f * s0, 0.25f * c0}, lipBone);
    }
}

void addSleekSideMirrors(MeshBuilder& mb, float xBase, float yBase, float zBase, const Vec3& paintCol,
                         const Vec4& housingBone = Vec4(0.0f, 0.0f, 0.0f, 0.0f)) {
    const Vec3 stalkCol{0.14f, 0.15f, 0.17f};
    const Vec4 trimB = carTrimBone();
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * xBase, yBase, zBase}, {sx * (xBase + 0.14f), yBase + 0.04f, zBase - 0.04f},
                       0.022f, 0.018f, 8, stalkCol, true, true, 0.80f, 0.94f, 1.0f, trimB, trimB);
        mb.addEllipsoid({sx * (xBase + 0.17f), yBase + 0.05f, zBase - 0.05f},
                        {0.095f, 0.055f, 0.065f}, 6, 10, paintCol, 0.0f, 1, 0.86f, 1.0f, housingBone);
    }
}

// ============================================================================
// 6a. SportsCarBody: Sleek Aerodynamic Supercar (+Z)
// ============================================================================
MeshData buildSportsCarBody() {
    MeshBuilder mb;
    const Vec3 paint{1.0f, 1.0f, 1.0f};
    const Vec3 carbon{0.15f, 0.16f, 0.18f};
    const Vec3 glass{0.09f, 0.13f, 0.19f};
    const Vec3 headLED{1.00f, 0.97f, 0.86f};
    const Vec3 tailLED{1.00f, 0.08f, 0.06f};
    const Vec3 chrome{0.86f, 0.89f, 0.93f};

    std::vector<SmoothCarStation> body = {
        {-2.26f, 0.34f, 0.62f, 0.86f, 0.90f, 0.78f, 0.90f, 0.84f, paint},
        {-1.95f, 0.28f, 0.62f, 0.92f, 0.96f, 0.86f, 0.98f, 0.90f, paint}, // Muscular rear haunches
        {-1.35f, 0.26f, 0.60f, 0.91f, 0.95f, 0.88f, 1.00f, 0.92f, paint},
        {-0.60f, 0.25f, 0.56f, 0.85f, 0.90f, 0.84f, 0.94f, 0.88f, paint}, // Sculpted waist
        { 0.55f, 0.25f, 0.54f, 0.82f, 0.86f, 0.86f, 0.95f, 0.89f, paint},
        { 1.35f, 0.26f, 0.52f, 0.78f, 0.81f, 0.87f, 0.97f, 0.88f, paint}, // Front fender crest
        { 1.92f, 0.26f, 0.46f, 0.64f, 0.68f, 0.82f, 0.90f, 0.80f, paint}, // Sloped aero nose
        { 2.24f, 0.27f, 0.38f, 0.50f, 0.53f, 0.72f, 0.78f, 0.68f, paint},
        { 2.34f, 0.29f, 0.34f, 0.41f, 0.43f, 0.60f, 0.64f, 0.56f, paint}
    };
    addSmoothCarShell(mb, body, true, true);

    // Smooth teardrop aerodynamic fastback glass canopy
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(6.0f);
    std::vector<SmoothCarStation> cabin = {
        {-1.72f, 0.90f, 0.93f, 0.95f, 0.97f, 0.64f, 0.62f, 0.52f, glass},
        {-1.12f, 0.88f, 1.04f, 1.15f, 1.19f, 0.74f, 0.70f, 0.58f, glass},
        {-0.45f, 0.86f, 1.08f, 1.22f, 1.26f, 0.78f, 0.74f, 0.60f, glass},
        { 0.28f, 0.84f, 1.06f, 1.20f, 1.24f, 0.78f, 0.74f, 0.60f, glass},
        { 0.98f, 0.79f, 0.82f, 0.85f, 0.88f, 0.76f, 0.74f, 0.66f, glass}
    };
    addSmoothCarShell(mb, cabin, false, false, 0.86f, 1.0f, glassB);

    // Painted curved roof cap over glass canopy
    std::vector<SmoothCarStation> roofCap = {
        {-0.90f, 1.17f, 1.20f, 1.22f, 1.24f, 0.58f, 0.57f, 0.52f, paint},
        {-0.35f, 1.21f, 1.24f, 1.26f, 1.28f, 0.59f, 0.58f, 0.53f, paint},
        { 0.26f, 1.19f, 1.22f, 1.24f, 1.26f, 0.58f, 0.57f, 0.52f, paint}
    };
    addSmoothCarShell(mb, roofCap, true, true, 0.96f, 1.0f);

    // Sculpted wheel arches over all 4 wheels (X=±0.88, Y=0.36, Z=±1.35)
    for (float sx : {-0.92f, 0.92f}) {
        for (float sz : {-1.35f, 1.35f}) {
            addCurvedWheelArch(mb, sx, 0.36f, sz, 0.40f, 0.055f, paint);
        }
    }

    // Front carbon splitter, recessed grille, rear diffuser & side air-intake scoops
    mb.addBox({-0.88f, 0.21f,  2.14f}, { 0.88f, 0.28f,  2.39f}, carbon, 1.0f, 0.2f, 0.58f, 0.85f, true, trimB);
    mb.addBox({-0.66f, 0.29f,  2.28f}, { 0.66f, 0.44f,  2.35f}, carbon * 0.65f, 1.0f, 0.3f, 0.62f, 0.82f, false, trimB);
    mb.addBox({-0.86f, 0.23f, -2.31f}, { 0.86f, 0.45f, -2.18f}, carbon, 1.0f, 0.3f, 0.56f, 0.82f, true, trimB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.94f - 0.04f, 0.22f, -0.95f}, {sx * 0.94f + 0.04f, 0.31f, 0.95f}, carbon, 0.3f, 2.0f, 0.58f, 0.82f, true, trimB);
        mb.addBox({sx * 0.95f - 0.03f, 0.42f, -0.82f}, {sx * 0.95f + 0.03f, 0.72f, -0.42f}, carbon * 0.7f, 0.2f, 0.3f, 0.55f, 0.80f, false, trimB);
    }

    // Swept carbon GT rear wing with endplates & twin swan-neck pylons
    mb.addBox({-0.90f, 1.08f, -2.24f}, { 0.90f, 1.13f, -1.98f}, carbon, 1.0f, 0.4f, 0.88f, 1.0f, true, trimB);
    mb.addBox({-0.93f, 1.00f, -2.26f}, {-0.88f, 1.18f, -1.96f}, paint, 0.2f, 0.3f, 0.88f, 1.0f, true);
    mb.addBox({ 0.88f, 1.00f, -2.26f}, { 0.93f, 1.18f, -1.96f}, paint, 0.2f, 0.3f, 0.88f, 1.0f, true);
    mb.addBox({-0.44f, 0.88f, -2.16f}, {-0.39f, 1.09f, -2.04f}, carbon, 0.2f, 0.4f, 0.82f, 0.96f, false, trimB);
    mb.addBox({ 0.39f, 0.88f, -2.16f}, { 0.44f, 1.09f, -2.04f}, carbon, 0.2f, 0.4f, 0.82f, 0.96f, false, trimB);

    addSleekSideMirrors(mb, 0.86f, 0.84f, 0.52f, paint);

    // Sculpted LED headlight blades & full-width taillight bar
    mb.addBox({-0.78f, 0.48f,  2.14f}, {-0.40f, 0.57f,  2.29f}, headLED, 0.4f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.40f, 0.48f,  2.14f}, { 0.78f, 0.57f,  2.29f}, headLED, 0.4f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-0.82f, 0.72f, -2.29f}, { 0.82f, 0.80f, -2.22f}, tailLED, 1.0f, 0.2f, 1.0f, 1.0f, false, ledB);

    for (float ex : {-0.54f, -0.40f, 0.40f, 0.54f}) {
        mb.addCylinder({ex, 0.32f, -2.22f}, {ex, 0.32f, -2.36f}, 0.045f, 0.045f, 10, chrome, false, true, 0.82f, 0.98f, 1.0f, chromeB, chromeB);
    }
    return std::move(mb.data);
}

// ============================================================================
// 6b. SedanBody: Smooth Curved 4-Door Executive Luxury Sedan (+Z)
// ============================================================================
MeshData buildSedanBody() {
    MeshBuilder mb;
    const Vec3 paint{1.0f, 1.0f, 1.0f};
    const Vec3 trim{0.18f, 0.19f, 0.21f};
    const Vec3 glass{0.11f, 0.15f, 0.22f};
    const Vec3 headLED{1.00f, 0.96f, 0.86f};
    const Vec3 tailLED{0.96f, 0.10f, 0.08f};
    const Vec3 chrome{0.85f, 0.88f, 0.92f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(5.5f);

    std::vector<SmoothCarStation> body = {
        {-2.34f, 0.35f, 0.66f, 0.93f, 0.97f, 0.76f, 0.86f, 0.80f, paint},
        {-2.02f, 0.31f, 0.66f, 0.98f, 1.02f, 0.84f, 0.94f, 0.88f, paint},
        {-1.25f, 0.29f, 0.64f, 0.98f, 1.02f, 0.86f, 0.95f, 0.90f, paint},
        { 0.85f, 0.29f, 0.64f, 0.96f, 1.00f, 0.86f, 0.95f, 0.90f, paint},
        { 1.72f, 0.30f, 0.60f, 0.88f, 0.92f, 0.85f, 0.94f, 0.87f, paint},
        { 2.18f, 0.32f, 0.54f, 0.76f, 0.80f, 0.80f, 0.88f, 0.80f, paint},
        { 2.34f, 0.34f, 0.48f, 0.62f, 0.65f, 0.70f, 0.78f, 0.70f, paint}
    };
    addSmoothCarShell(mb, body, true, true);

    std::vector<SmoothCarStation> cabin = {
        {-1.58f, 0.96f, 1.02f, 1.06f, 1.08f, 0.78f, 0.76f, 0.68f, glass},
        {-1.02f, 0.96f, 1.20f, 1.39f, 1.44f, 0.84f, 0.79f, 0.66f, glass},
        {-0.30f, 0.96f, 1.22f, 1.43f, 1.48f, 0.85f, 0.80f, 0.68f, glass},
        { 0.42f, 0.95f, 1.20f, 1.40f, 1.45f, 0.84f, 0.79f, 0.66f, glass},
        { 1.08f, 0.93f, 0.96f, 0.99f, 1.02f, 0.84f, 0.82f, 0.76f, glass}
    };
    addSmoothCarShell(mb, cabin, false, false, 0.86f, 1.0f, glassB);

    // Smoothly cambered painted roof skin + chrome greenhouse trim + B-pillars
    std::vector<SmoothCarStation> roof = {
        {-0.96f, 1.38f, 1.41f, 1.43f, 1.46f, 0.66f, 0.65f, 0.60f, paint},
        {-0.28f, 1.41f, 1.44f, 1.46f, 1.49f, 0.67f, 0.66f, 0.61f, paint},
        { 0.38f, 1.39f, 1.42f, 1.44f, 1.47f, 0.66f, 0.65f, 0.60f, paint}
    };
    addSmoothCarShell(mb, roof, true, true, 0.96f, 1.0f);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.79f - 0.04f, 0.96f, -0.34f}, {sx * 0.79f + 0.04f, 1.42f, -0.22f}, trim, 0.2f, 0.5f, 0.84f, 0.96f, false, trimB);
    }

    for (float sx : {-0.88f, 0.88f}) {
        for (float sz : {-1.35f, 1.35f}) {
            addCurvedWheelArch(mb, sx, 0.36f, sz, 0.40f, 0.045f, paint);
        }
    }

    // Contoured bumpers, chrome-trimmed radiator grille, lights & dual exhaust
    mb.addBox({-0.88f, 0.28f,  2.24f}, { 0.88f, 0.45f,  2.39f}, trim, 1.0f, 0.3f, 0.62f, 0.86f, true, trimB);
    mb.addBox({-0.54f, 0.50f,  2.28f}, { 0.54f, 0.73f,  2.37f}, trim * 0.75f, 0.8f, 0.4f, 0.68f, 0.88f, false, trimB);
    mb.addBox({-0.57f, 0.49f,  2.34f}, { 0.57f, 0.74f,  2.38f}, chrome, 0.8f, 0.2f, 0.86f, 0.98f, false, chromeB);
    mb.addBox({-0.88f, 0.28f, -2.39f}, { 0.88f, 0.45f, -2.24f}, trim, 1.0f, 0.3f, 0.62f, 0.86f, true, trimB);

    addSleekSideMirrors(mb, 0.84f, 0.98f, 0.56f, paint);

    mb.addBox({-0.82f, 0.62f,  2.22f}, {-0.54f, 0.75f,  2.35f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.54f, 0.62f,  2.22f}, { 0.82f, 0.75f,  2.35f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-0.82f, 0.72f, -2.37f}, {-0.46f, 0.85f, -2.27f}, tailLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.46f, 0.72f, -2.37f}, { 0.82f, 0.85f, -2.27f}, tailLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);

    mb.addCylinder({-0.55f, 0.33f, -2.30f}, {-0.55f, 0.33f, -2.44f}, 0.042f, 0.042f, 10, chrome, false, true, 0.80f, 0.96f, 1.0f, chromeB, chromeB);
    mb.addCylinder({ 0.55f, 0.33f, -2.30f}, { 0.55f, 0.33f, -2.44f}, 0.042f, 0.042f, 10, chrome, false, true, 0.80f, 0.96f, 1.0f, chromeB, chromeB);
    return std::move(mb.data);
}

// ============================================================================
// 6c. MuscleCarBody: Wide-Body Fastback Muscle Car with Hood Scoop & Rear Louvers (+Z)
// ============================================================================
MeshData buildMuscleCarBody() {
    MeshBuilder mb;
    const Vec3 paint{1.0f, 1.0f, 1.0f};
    const Vec3 matteBlack{0.14f, 0.14f, 0.16f};
    const Vec3 glass{0.10f, 0.14f, 0.20f};
    const Vec3 headLED{1.00f, 0.96f, 0.84f};
    const Vec3 tailLED{1.00f, 0.10f, 0.08f};
    const Vec3 chrome{0.88f, 0.90f, 0.94f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(5.5f);

    // Aggressive wide-shoulder coke-bottle fastback profile
    std::vector<SmoothCarStation> body = {
        {-2.38f, 0.34f, 0.66f, 0.94f, 0.98f, 0.84f, 0.95f, 0.89f, paint},
        {-1.85f, 0.30f, 0.66f, 0.99f, 1.03f, 0.90f, 1.02f, 0.95f, paint}, // Flared wide rear quarters!
        {-1.15f, 0.28f, 0.63f, 0.97f, 1.01f, 0.88f, 0.98f, 0.92f, paint},
        { 0.55f, 0.28f, 0.62f, 0.94f, 0.98f, 0.88f, 0.96f, 0.90f, paint},
        { 1.55f, 0.29f, 0.62f, 0.92f, 0.96f, 0.89f, 0.99f, 0.91f, paint}, // Long aggressive hood
        { 2.24f, 0.31f, 0.58f, 0.84f, 0.87f, 0.85f, 0.94f, 0.86f, paint},
        { 2.38f, 0.34f, 0.52f, 0.74f, 0.77f, 0.80f, 0.88f, 0.82f, paint}
    };
    addSmoothCarShell(mb, body, true, true);

    // Sweeping fastback roofline greenhouse
    std::vector<SmoothCarStation> cabin = {
        {-1.88f, 0.97f, 1.00f, 1.03f, 1.05f, 0.74f, 0.72f, 0.64f, glass},
        {-1.20f, 0.96f, 1.15f, 1.28f, 1.32f, 0.82f, 0.78f, 0.66f, glass},
        {-0.45f, 0.94f, 1.18f, 1.34f, 1.38f, 0.84f, 0.79f, 0.66f, glass},
        { 0.20f, 0.93f, 1.16f, 1.32f, 1.36f, 0.84f, 0.79f, 0.66f, glass},
        { 0.82f, 0.92f, 0.96f, 0.98f, 1.00f, 0.83f, 0.80f, 0.74f, glass}
    };
    addSmoothCarShell(mb, cabin, false, false, 0.86f, 1.0f, glassB);

    std::vector<SmoothCarStation> roof = {
        {-1.08f, 1.27f, 1.30f, 1.32f, 1.35f, 0.65f, 0.64f, 0.60f, paint},
        {-0.40f, 1.32f, 1.35f, 1.37f, 1.40f, 0.66f, 0.65f, 0.60f, paint},
        { 0.18f, 1.30f, 1.33f, 1.35f, 1.38f, 0.65f, 0.64f, 0.60f, paint}
    };
    addSmoothCarShell(mb, roof, true, true, 0.96f, 1.0f);

    // Sculpted raised dual-intake muscle hood scoop!
    mb.addFrustum(0.0f, 1.45f, 0.93f, 1.06f, 0.34f, 0.56f, 0.26f, 0.44f, paint * 0.96f, 0.5f, 0.6f, 0.88f, 1.0f, true, false);
    mb.addBox({-0.22f, 0.96f, 1.88f}, {0.22f, 1.04f, 1.98f}, matteBlack, 0.4f, 0.2f, 0.65f, 0.88f, false, trimB);

    // Iconic matte-black rear fastback window louvers!
    for (int i = 0; i < 5; ++i) {
        float t = float(i) / 4.0f;
        float lz = lerpf(-1.76f, -1.12f, t);
        float ly = lerpf(1.03f, 1.27f, t);
        mb.addBox({-0.58f, ly, lz - 0.045f}, {0.58f, ly + 0.030f, lz + 0.045f}, matteBlack, 0.8f, 0.1f, 0.82f, 0.96f, true, trimB);
    }

    // Matte-black ducktail lip spoiler
    mb.addBox({-0.88f, 0.96f, -2.42f}, {0.88f, 1.06f, -2.26f}, matteBlack, 1.0f, 0.2f, 0.86f, 1.0f, true, trimB);

    for (float sx : {-0.92f, 0.92f}) {
        for (float sz : {-1.38f, 1.38f}) {
            addCurvedWheelArch(mb, sx, 0.36f, sz, 0.41f, 0.06f, paint);
        }
    }

    // Recessed aggressive full-width front grille + quad round headlights + taillights + chrome bumpers
    mb.addBox({-0.84f, 0.52f,  2.33f}, { 0.84f, 0.76f,  2.41f}, matteBlack, 1.0f, 0.3f, 0.62f, 0.85f, false, trimB);
    mb.addBox({-0.90f, 0.30f,  2.32f}, { 0.90f, 0.46f,  2.44f}, chrome, 1.0f, 0.2f, 0.82f, 0.98f, true, chromeB);
    mb.addBox({-0.90f, 0.30f, -2.44f}, { 0.90f, 0.46f, -2.32f}, chrome, 1.0f, 0.2f, 0.82f, 0.98f, true, chromeB);
    for (float hx : {-0.72f, -0.54f, 0.54f, 0.72f}) {
        mb.addCylinder({hx, 0.64f, 2.34f}, {hx, 0.64f, 2.43f}, 0.068f, 0.068f, 12, headLED, false, true, 1.0f, 1.0f, 1.0f, ledB, ledB);
    }
    mb.addBox({-0.84f, 0.70f, -2.41f}, {-0.38f, 0.84f, -2.34f}, tailLED, 0.4f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.38f, 0.70f, -2.41f}, { 0.84f, 0.84f, -2.34f}, tailLED, 0.4f, 0.2f, 1.0f, 1.0f, false, ledB);

    addSleekSideMirrors(mb, 0.88f, 0.96f, 0.44f, paint);
    mb.addCylinder({-0.58f, 0.31f, -2.34f}, {-0.58f, 0.31f, -2.48f}, 0.050f, 0.050f, 10, chrome, false, true, 0.82f, 0.98f, 1.0f, chromeB, chromeB);
    mb.addCylinder({ 0.58f, 0.31f, -2.34f}, { 0.58f, 0.31f, -2.48f}, 0.050f, 0.050f, 10, chrome, false, true, 0.82f, 0.98f, 1.0f, chromeB, chromeB);
    return std::move(mb.data);
}

// ============================================================================
// 6d. SUVBody: Tall Curved Urban Luxury SUV with Roof Rails & Tailgate (+Z)
// ============================================================================
MeshData buildSUVBody() {
    MeshBuilder mb;
    const Vec3 paint{1.0f, 1.0f, 1.0f};
    const Vec3 cladding{0.17f, 0.18f, 0.20f};
    const Vec3 glass{0.10f, 0.15f, 0.21f};
    const Vec3 headLED{1.00f, 0.97f, 0.88f};
    const Vec3 tailLED{0.96f, 0.10f, 0.08f};
    const Vec3 silver{0.80f, 0.83f, 0.87f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(5.5f);

    std::vector<SmoothCarStation> body = {
        {-2.42f, 0.42f, 0.78f, 1.12f, 1.15f, 0.86f, 0.96f, 0.92f, paint},
        {-2.05f, 0.38f, 0.78f, 1.14f, 1.18f, 0.92f, 1.02f, 0.96f, paint},
        { 0.95f, 0.38f, 0.78f, 1.12f, 1.16f, 0.92f, 1.02f, 0.96f, paint},
        { 1.85f, 0.40f, 0.76f, 1.08f, 1.12f, 0.90f, 1.00f, 0.92f, paint},
        { 2.26f, 0.42f, 0.70f, 0.96f, 1.00f, 0.84f, 0.94f, 0.86f, paint},
        { 2.40f, 0.44f, 0.62f, 0.80f, 0.84f, 0.76f, 0.84f, 0.76f, paint}
    };
    addSmoothCarShell(mb, body, true, true);

    // Tall long panoramic SUV greenhouse
    std::vector<SmoothCarStation> cabin = {
        {-2.24f, 1.12f, 1.44f, 1.72f, 1.77f, 0.90f, 0.86f, 0.76f, glass},
        {-1.80f, 1.12f, 1.48f, 1.78f, 1.83f, 0.92f, 0.88f, 0.78f, glass},
        { 0.48f, 1.11f, 1.48f, 1.78f, 1.83f, 0.92f, 0.88f, 0.78f, glass},
        { 1.18f, 1.08f, 1.14f, 1.18f, 1.20f, 0.90f, 0.88f, 0.82f, glass}
    };
    addSmoothCarShell(mb, cabin, false, false, 0.86f, 1.0f, glassB);

    std::vector<SmoothCarStation> roof = {
        {-2.10f, 1.74f, 1.78f, 1.81f, 1.84f, 0.76f, 0.75f, 0.70f, paint},
        { 0.44f, 1.75f, 1.79f, 1.82f, 1.85f, 0.76f, 0.75f, 0.70f, paint}
    };
    addSmoothCarShell(mb, roof, true, true, 0.96f, 1.0f);

    // Anodized silver roof rails + B/C/D pillars + side running boards
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.68f, 1.87f, -2.02f}, {sx * 0.68f, 1.87f, 0.34f}, 0.025f, 0.025f, 8, silver, true, true, 0.90f, 1.0f, 1.0f, chromeB, chromeB);
        mb.addCylinder({sx * 0.68f, 1.80f, -1.92f}, {sx * 0.68f, 1.87f, -1.92f}, 0.020f, 0.020f, 6, cladding, false, false, 0.86f, 0.96f, 1.0f, trimB, trimB);
        mb.addCylinder({sx * 0.68f, 1.80f,  0.24f}, {sx * 0.68f, 1.87f,  0.24f}, 0.020f, 0.020f, 6, cladding, false, false, 0.86f, 0.96f, 1.0f, trimB, trimB);
        mb.addBox({sx * 0.98f - 0.05f, 0.33f, -1.02f}, {sx * 0.98f + 0.05f, 0.40f, 1.02f}, cladding, 0.3f, 2.0f, 0.64f, 0.86f, true, trimB);
        mb.addBox({sx * 0.88f - 0.03f, 1.12f, -0.32f}, {sx * 0.88f + 0.03f, 1.78f, -0.20f}, cladding, 0.2f, 0.6f, 0.84f, 0.96f, false, trimB);
        mb.addBox({sx * 0.88f - 0.03f, 1.12f, -1.32f}, {sx * 0.88f + 0.03f, 1.78f, -1.18f}, cladding, 0.2f, 0.6f, 0.84f, 0.96f, false, trimB);
    }

    for (float sx : {-0.94f, 0.94f}) {
        for (float sz : {-1.42f, 1.42f}) {
            addCurvedWheelArch(mb, sx, 0.40f, sz, 0.44f, 0.055f, cladding, trimB);
        }
    }

    // Bold SUV grille, skid plates, headlights, vertical LED taillights & rear spoiler
    mb.addBox({-0.94f, 0.36f,  2.30f}, { 0.94f, 0.58f,  2.46f}, cladding, 1.0f, 0.3f, 0.65f, 0.88f, true, trimB);
    mb.addBox({-0.60f, 0.64f,  2.36f}, { 0.60f, 0.98f,  2.44f}, cladding * 0.8f, 0.8f, 0.4f, 0.72f, 0.92f, false, trimB);
    mb.addBox({-0.94f, 0.36f, -2.48f}, { 0.94f, 0.58f, -2.32f}, cladding, 1.0f, 0.3f, 0.65f, 0.88f, true, trimB);
    mb.addBox({-0.78f, 1.76f, -2.38f}, { 0.78f, 1.84f, -2.18f}, paint, 0.8f, 0.2f, 0.92f, 1.0f, true);

    mb.addBox({-0.88f, 0.80f,  2.28f}, {-0.62f, 0.96f,  2.42f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.62f, 0.80f,  2.28f}, { 0.88f, 0.96f,  2.42f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-0.92f, 0.82f, -2.46f}, {-0.76f, 1.24f, -2.36f}, tailLED, 0.2f, 0.4f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.76f, 0.82f, -2.46f}, { 0.92f, 1.24f, -2.36f}, tailLED, 0.2f, 0.4f, 1.0f, 1.0f, false, ledB);

    addSleekSideMirrors(mb, 0.92f, 1.14f, 0.64f, paint);
    return std::move(mb.data);
}

// ============================================================================
// 6e. PickupTruckBody: Rugged Crew-Cab 4x4 Pickup with Open Cargo Bed & Bullbar (+Z)
// ============================================================================
MeshData buildPickupTruckBody() {
    MeshBuilder mb;
    const Vec3 paint{1.0f, 1.0f, 1.0f};
    const Vec3 bedLiner{0.15f, 0.16f, 0.18f};
    const Vec3 steelDark{0.18f, 0.19f, 0.21f};
    const Vec3 glass{0.10f, 0.15f, 0.22f};
    const Vec3 headLED{1.00f, 0.96f, 0.86f};
    const Vec3 tailLED{0.96f, 0.10f, 0.08f};
    const Vec3 chrome{0.86f, 0.89f, 0.93f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(5.5f);

    // Front engine hood + crew-cab lower body (z = -0.45..+2.50)
    std::vector<SmoothCarStation> frontHalf = {
        {-0.45f, 0.46f, 0.84f, 1.18f, 1.20f, 0.92f, 1.02f, 0.96f, paint},
        { 1.15f, 0.46f, 0.84f, 1.18f, 1.21f, 0.92f, 1.02f, 0.96f, paint},
        { 2.02f, 0.48f, 0.82f, 1.14f, 1.18f, 0.90f, 1.00f, 0.92f, paint},
        { 2.40f, 0.50f, 0.78f, 1.04f, 1.08f, 0.86f, 0.95f, 0.88f, paint},
        { 2.52f, 0.52f, 0.72f, 0.90f, 0.94f, 0.80f, 0.88f, 0.82f, paint}
    };
    addSmoothCarShell(mb, frontHalf, true, true);

    // Spacious 4-door crew cab greenhouse + roof (z = -0.42..+1.22)
    std::vector<SmoothCarStation> cabGlass = {
        {-0.42f, 1.18f, 1.54f, 1.84f, 1.89f, 0.90f, 0.86f, 0.78f, glass},
        { 0.55f, 1.18f, 1.54f, 1.84f, 1.89f, 0.90f, 0.86f, 0.78f, glass},
        { 1.24f, 1.16f, 1.20f, 1.24f, 1.26f, 0.90f, 0.88f, 0.82f, glass}
    };
    addSmoothCarShell(mb, cabGlass, true, false, 0.86f, 1.0f, glassB);

    std::vector<SmoothCarStation> cabRoof = {
        {-0.42f, 1.82f, 1.86f, 1.89f, 1.92f, 0.78f, 0.77f, 0.72f, paint},
        { 0.52f, 1.82f, 1.86f, 1.89f, 1.92f, 0.78f, 0.77f, 0.72f, paint}
    };
    addSmoothCarShell(mb, cabRoof, true, true, 0.96f, 1.0f);

    // TRUE RECESSED OPEN CARGO BED (z = -2.62..-0.48) with distinct floor, sidewalls & tailgate!
    // Bed floor + heavy dark ribbed bedliner
    mb.addBox({-0.96f, 0.46f, -2.60f}, {0.96f, 0.76f, -0.46f}, bedLiner, 1.2f, 2.0f, 0.62f, 0.86f, true, trimB);
    // Left & right contoured cargo bed sidewalls
    mb.addBox({-1.02f, 0.48f, -2.62f}, {-0.84f, 1.20f, -0.46f}, paint, 0.4f, 2.0f, 0.74f, 0.98f, true);
    mb.addBox({ 0.84f, 0.48f, -2.62f}, { 1.02f, 1.20f, -0.46f}, paint, 0.4f, 2.0f, 0.74f, 0.98f, true);
    // Front bulkhead wall + rear closed tailgate
    mb.addBox({-0.86f, 0.74f, -0.58f}, {0.86f, 1.18f, -0.46f}, bedLiner, 1.0f, 0.4f, 0.70f, 0.90f, false, trimB);
    mb.addBox({-0.96f, 0.50f, -2.64f}, {0.96f, 1.20f, -2.48f}, paint, 1.0f, 0.5f, 0.76f, 0.98f, true);
    // Top bedrail dark protectors + sports tubular roll bar behind cab
    mb.addBox({-1.03f, 1.19f, -2.62f}, {-0.83f, 1.23f, -0.46f}, steelDark, 0.2f, 2.0f, 0.86f, 0.98f, true, trimB);
    mb.addBox({ 0.83f, 1.19f, -2.62f}, { 1.03f, 1.23f, -0.46f}, steelDark, 0.2f, 2.0f, 0.86f, 0.98f, true, trimB);
    mb.addCylinder({-0.78f, 1.22f, -0.56f}, {-0.68f, 1.84f, -0.56f}, 0.040f, 0.040f, 10, steelDark, false, true, 0.84f, 0.98f, 1.0f, trimB, trimB);
    mb.addCylinder({ 0.78f, 1.22f, -0.56f}, { 0.68f, 1.84f, -0.56f}, 0.040f, 0.040f, 10, steelDark, false, true, 0.84f, 0.98f, 1.0f, trimB, trimB);
    mb.addCylinder({-0.68f, 1.84f, -0.56f}, { 0.68f, 1.84f, -0.56f}, 0.040f, 0.040f, 10, steelDark, true, true, 0.92f, 1.0f, 1.0f, trimB, trimB);

    // Muscular curved truck wheel arches (X=±0.96, Y=0.46, Z=±1.62)
    for (float sx : {-0.96f, 0.96f}) {
        for (float sz : {-1.62f, 1.58f}) {
            addCurvedWheelArch(mb, sx, 0.46f, sz, 0.50f, 0.065f, steelDark, trimB);
        }
    }

    // Heavy chrome front/rear bumpers + tubular steel front bullbar!
    mb.addBox({-0.98f, 0.44f,  2.42f}, { 0.98f, 0.66f,  2.60f}, chrome, 1.0f, 0.3f, 0.78f, 0.98f, true, chromeB);
    mb.addBox({-0.98f, 0.44f, -2.70f}, { 0.98f, 0.64f, -2.56f}, chrome, 1.0f, 0.3f, 0.78f, 0.98f, true, chromeB);
    mb.addBox({-0.64f, 0.72f,  2.48f}, { 0.64f, 1.06f,  2.56f}, steelDark, 0.8f, 0.4f, 0.70f, 0.92f, false, trimB);
    // Bullbar tubes
    mb.addCylinder({-0.46f, 0.52f, 2.66f}, {-0.46f, 1.08f, 2.66f}, 0.036f, 0.036f, 10, steelDark, true, true, 0.82f, 0.98f, 1.0f, trimB, trimB);
    mb.addCylinder({ 0.46f, 0.52f, 2.66f}, { 0.46f, 1.08f, 2.66f}, 0.036f, 0.036f, 10, steelDark, true, true, 0.82f, 0.98f, 1.0f, trimB, trimB);
    mb.addCylinder({-0.56f, 1.04f, 2.66f}, { 0.56f, 1.04f, 2.66f}, 0.034f, 0.034f, 10, steelDark, true, true, 0.88f, 1.0f, 1.0f, trimB, trimB);
    mb.addCylinder({-0.56f, 0.76f, 2.66f}, { 0.56f, 0.76f, 2.66f}, 0.032f, 0.032f, 10, steelDark, true, true, 0.84f, 0.98f, 1.0f, trimB, trimB);

    mb.addBox({-0.92f, 0.84f,  2.42f}, {-0.66f, 1.04f,  2.54f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.66f, 0.84f,  2.42f}, { 0.92f, 1.04f,  2.54f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-0.98f, 0.76f, -2.67f}, {-0.82f, 1.12f, -2.56f}, tailLED, 0.2f, 0.4f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.82f, 0.76f, -2.67f}, { 0.98f, 1.12f, -2.56f}, tailLED, 0.2f, 0.4f, 1.0f, 1.0f, false, ledB);
    addSleekSideMirrors(mb, 0.94f, 1.24f, 0.72f, steelDark, trimB);
    return std::move(mb.data);
}

// ============================================================================
// 6f. SemiBoxTruckBody: Heavy Urban Cab-Over-Engine Delivery Box Truck (+Z)
// ============================================================================
MeshData buildSemiBoxTruckBody() {
    MeshBuilder mb;
    const Vec3 cabPaint{1.0f, 1.0f, 1.0f};
    const Vec3 boxAlum{0.92f, 0.93f, 0.95f};
    const Vec3 boxRib{0.80f, 0.82f, 0.86f};
    const Vec3 chassisDark{0.18f, 0.19f, 0.21f};
    const Vec3 glass{0.10f, 0.16f, 0.24f};
    const Vec3 chrome{0.86f, 0.89f, 0.93f};
    const Vec3 headLED{1.00f, 0.96f, 0.84f};
    const Vec3 tailLED{0.98f, 0.10f, 0.08f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 alumB = carBrushedMetalBone();
    const Vec4 ledB = carLedBone(5.5f);

    // Heavy steel chassis ladder frame & underbody fuel tanks
    mb.addBox({-0.82f, 0.56f, -3.30f}, {0.82f, 0.88f, 2.72f}, chassisDark, 1.0f, 4.0f, 0.55f, 0.78f, true, trimB);
    mb.addCylinder({-0.92f, 0.64f, -0.35f}, {-0.92f, 0.64f, 0.65f}, 0.22f, 0.22f, 12, chrome * 0.85f, true, true, 0.72f, 0.92f, 1.0f, chromeB, chromeB);
    mb.addCylinder({ 0.92f, 0.64f, -0.35f}, { 0.92f, 0.64f, 0.65f}, 0.22f, 0.22f, 12, chrome * 0.85f, true, true, 0.72f, 0.92f, 1.0f, chromeB, chromeB);

    // Smoothly ROUNDED Cab-Over-Engine (COE) Truck Cab (z = +1.00..+2.84)
    std::vector<SmoothCarStation> cabLower = {
        {1.00f, 0.62f, 1.15f, 1.56f, 1.60f, 1.02f, 1.10f, 1.06f, cabPaint},
        {2.25f, 0.62f, 1.15f, 1.56f, 1.60f, 1.02f, 1.10f, 1.06f, cabPaint},
        {2.68f, 0.64f, 1.12f, 1.50f, 1.54f, 0.96f, 1.04f, 0.98f, cabPaint},
        {2.84f, 0.66f, 1.02f, 1.38f, 1.42f, 0.86f, 0.94f, 0.88f, cabPaint}
    };
    addSmoothCarShell(mb, cabLower, true, true);

    // Large panoramic curved COE windshield & cab roof (y = 1.54..2.46)
    std::vector<SmoothCarStation> cabUpper = {
        {1.02f, 1.56f, 2.02f, 2.40f, 2.46f, 1.04f, 1.02f, 0.96f, glass},
        {2.24f, 1.56f, 2.02f, 2.40f, 2.46f, 1.04f, 1.02f, 0.96f, glass},
        {2.62f, 1.54f, 1.98f, 2.34f, 2.40f, 0.98f, 0.95f, 0.88f, glass},
        {2.80f, 1.46f, 1.58f, 1.66f, 1.70f, 0.94f, 0.92f, 0.86f, glass}
    };
    addSmoothCarShell(mb, cabUpper, true, false, 0.86f, 1.0f, glassB);

    // Aerodynamic curved roof wind deflector fairing sweeping up to the cargo box roof!
    std::vector<SmoothCarStation> fairing = {
        {1.00f, 2.42f, 2.78f, 3.08f, 3.14f, 1.02f, 1.00f, 0.92f, cabPaint},
        {1.65f, 2.42f, 2.66f, 2.86f, 2.92f, 0.98f, 0.95f, 0.86f, cabPaint},
        {2.35f, 2.40f, 2.46f, 2.50f, 2.54f, 0.94f, 0.92f, 0.84f, cabPaint}
    };
    addSmoothCarShell(mb, fairing, true, true, 0.94f, 1.0f);

    // Tall Ribbed Aluminum Delivery Cargo Box (z = -3.38..+0.92, y = 0.88..3.16)
    mb.addBox({-1.12f, 0.88f, -3.36f}, {1.12f, 3.16f, 0.92f}, boxAlum, 2.0f, 1.5f, 0.78f, 1.0f, true, alumB);
    // Vertical structural exterior aluminum side ribs
    for (int i = 0; i < 8; ++i) {
        float rz = lerpf(-3.24f, 0.78f, float(i) / 7.0f);
        mb.addBox({-1.15f, 0.94f, rz - 0.03f}, {-1.11f, 3.10f, rz + 0.03f}, boxRib, 0.1f, 1.5f, 0.80f, 0.98f, false, alumB);
        mb.addBox({ 1.11f, 0.94f, rz - 0.03f}, { 1.15f, 3.10f, rz + 0.03f}, boxRib, 0.1f, 1.5f, 0.80f, 0.98f, false, alumB);
    }
    // Rear roll-up cargo door horizontal slat grooves + heavy rear ICC steel bumper
    for (int r = 0; r < 6; ++r) {
        float ry = lerpf(1.06f, 2.88f, float(r) / 5.0f);
        mb.addBox({-1.02f, ry, -3.385f}, {1.02f, ry + 0.035f, -3.35f}, boxRib * 0.82f, 1.0f, 0.1f, 0.76f, 0.92f, false, alumB);
    }
    mb.addBox({-1.08f, 0.42f, -3.46f}, {1.08f, 0.62f, -3.28f}, chrome, 1.0f, 0.2f, 0.76f, 0.96f, true, chromeB);

    // Heavy truck wheel arches (matching X=±1.04, Y=0.48, Z=+1.85 / -1.65)
    for (float sx : {-1.02f, 1.02f}) {
        addCurvedWheelArch(mb, sx, 0.48f,  1.85f, 0.54f, 0.06f, chassisDark, trimB);
        addCurvedWheelArch(mb, sx, 0.48f, -1.65f, 0.54f, 0.06f, chassisDark, trimB);
        // Tall vertical commercial west-coast side mirror brackets + cab boarding steps
        mb.addCylinder({sx * 1.12f, 1.62f, 2.38f}, {sx * 1.28f, 1.62f, 2.42f}, 0.018f, 0.018f, 6, chrome, true, true, 0.84f, 0.98f, 1.0f, chromeB, chromeB);
        mb.addCylinder({sx * 1.12f, 2.16f, 2.38f}, {sx * 1.28f, 2.16f, 2.42f}, 0.018f, 0.018f, 6, chrome, true, true, 0.84f, 0.98f, 1.0f, chromeB, chromeB);
        mb.addBox({sx * 1.26f - 0.025f, 1.66f, 2.36f}, {sx * 1.26f + 0.025f, 2.12f, 2.48f}, chassisDark, 0.2f, 0.4f, 0.84f, 0.98f, true, trimB);
        mb.addBox({sx * 1.08f - 0.06f, 0.46f, 1.16f}, {sx * 1.08f + 0.06f, 0.52f, 1.48f}, chrome, 0.2f, 0.3f, 0.74f, 0.94f, true, chromeB);
    }

    // Front chrome grille, bumper, commercial headlights & clearance lights
    mb.addBox({-1.08f, 0.46f, 2.74f}, {1.08f, 0.72f, 2.92f}, chrome, 1.0f, 0.3f, 0.78f, 0.98f, true, chromeB);
    mb.addBox({-0.78f, 0.86f, 2.78f}, {0.78f, 1.38f, 2.88f}, chassisDark, 1.0f, 0.5f, 0.72f, 0.92f, false, trimB);
    mb.addBox({-0.96f, 0.76f, 2.76f}, {-0.72f, 0.96f, 2.88f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.72f, 0.76f, 2.76f}, { 0.96f, 0.96f, 2.88f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-1.02f, 0.70f, -3.40f}, {-0.62f, 0.86f, -3.32f}, tailLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.62f, 0.70f, -3.40f}, { 1.02f, 0.86f, -3.32f}, tailLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    return std::move(mb.data);
}

// ============================================================================
// 6g. PoliceCarBody: Curved Black-and-White Police Interceptor + Push-Bar + Spotlights + Lightbar
// ============================================================================
MeshData buildPoliceCarBody() {
    MeshBuilder mb;
    const Vec3 cruiserDark{0.18f, 0.20f, 0.24f};
    const Vec3 cruiserWhite{0.98f, 0.98f, 1.00f};
    const Vec3 pushSteel{0.14f, 0.15f, 0.17f};
    const Vec3 glass{0.09f, 0.13f, 0.20f};
    const Vec3 redPod{1.00f, 0.08f, 0.06f};
    const Vec3 bluePod{0.08f, 0.40f, 1.00f};
    const Vec3 headLED{1.00f, 0.97f, 0.88f};
    const Vec3 chrome{0.86f, 0.89f, 0.93f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(6.0f);

    // Smooth curved 2-tone Interceptor body (dark front/rear fenders, white doors!)
    std::vector<SmoothCarStation> body = {
        {-2.38f, 0.35f, 0.67f, 0.95f, 0.99f, 0.78f, 0.88f, 0.82f, cruiserDark},
        {-2.02f, 0.31f, 0.67f, 1.00f, 1.04f, 0.86f, 0.96f, 0.90f, cruiserDark},
        {-1.02f, 0.29f, 0.65f, 1.00f, 1.04f, 0.88f, 0.97f, 0.92f, cruiserDark},
        {-0.96f, 0.29f, 0.65f, 1.00f, 1.04f, 0.88f, 0.97f, 0.92f, cruiserWhite},
        { 0.92f, 0.29f, 0.65f, 0.98f, 1.02f, 0.88f, 0.97f, 0.92f, cruiserWhite},
        { 0.98f, 0.29f, 0.65f, 0.98f, 1.02f, 0.88f, 0.97f, 0.92f, cruiserDark},
        { 1.82f, 0.31f, 0.62f, 0.90f, 0.94f, 0.86f, 0.95f, 0.88f, cruiserDark},
        { 2.24f, 0.33f, 0.56f, 0.78f, 0.82f, 0.82f, 0.90f, 0.82f, cruiserDark},
        { 2.38f, 0.35f, 0.50f, 0.64f, 0.67f, 0.72f, 0.80f, 0.72f, cruiserDark}
    };
    addSmoothCarShell(mb, body, true, true);

    // Smooth curved Interceptor greenhouse + white roof
    std::vector<SmoothCarStation> cabin = {
        {-1.58f, 0.98f, 1.04f, 1.08f, 1.10f, 0.80f, 0.78f, 0.70f, glass},
        {-1.00f, 0.98f, 1.22f, 1.42f, 1.47f, 0.86f, 0.81f, 0.68f, glass},
        { 0.42f, 0.97f, 1.22f, 1.43f, 1.48f, 0.86f, 0.81f, 0.68f, glass},
        { 1.10f, 0.95f, 0.98f, 1.01f, 1.04f, 0.86f, 0.84f, 0.78f, glass}
    };
    addSmoothCarShell(mb, cabin, false, false, 0.86f, 1.0f, glassB);

    std::vector<SmoothCarStation> roof = {
        {-0.96f, 1.41f, 1.44f, 1.46f, 1.49f, 0.68f, 0.67f, 0.62f, cruiserWhite},
        { 0.38f, 1.42f, 1.45f, 1.47f, 1.50f, 0.68f, 0.67f, 0.62f, cruiserWhite}
    };
    addSmoothCarShell(mb, roof, true, true, 0.96f, 1.0f);

    for (float sx : {-0.90f, 0.90f}) {
        for (float sz : {-1.36f, 1.36f}) {
            addCurvedWheelArch(mb, sx, 0.36f, sz, 0.40f, 0.045f, cruiserDark);
        }
    }

    // Heavy curved tubular steel front RAM push-bar
    for (float sx : {-0.40f, 0.40f}) {
        mb.addCylinder({sx, 0.32f, 2.44f}, {sx, 0.74f, 2.54f}, 0.036f, 0.034f, 10, pushSteel, true, false, 0.74f, 0.94f, 1.0f, trimB, trimB);
        mb.addCylinder({sx, 0.74f, 2.54f}, {sx, 0.92f, 2.46f}, 0.034f, 0.030f, 10, pushSteel, false, true, 0.90f, 0.98f, 1.0f, trimB, trimB);
    }
    mb.addCylinder({-0.58f, 0.78f, 2.52f}, {0.58f, 0.78f, 2.52f}, 0.028f, 0.028f, 10, pushSteel, true, true, 0.84f, 0.98f, 1.0f, trimB, trimB);
    mb.addCylinder({-0.58f, 0.50f, 2.50f}, {0.58f, 0.50f, 2.50f}, 0.028f, 0.028f, 10, pushSteel, true, true, 0.78f, 0.96f, 1.0f, trimB, trimB);

    // Iconic A-pillar Police Side Spotlights!
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.82f, 1.08f, 0.78f}, {sx * 0.96f, 1.12f, 0.84f}, 0.018f, 0.018f, 8, chrome, true, true, 0.84f, 0.98f, 1.0f, chromeB, chromeB);
        mb.addEllipsoid({sx * 0.98f, 1.13f, 0.84f}, {0.068f, 0.068f, 0.085f}, 6, 10, pushSteel, 0.0f, 1, 0.86f, 1.0f, trimB);
        mb.addCylinder({sx * 0.98f, 1.13f, 0.89f}, {sx * 0.98f, 1.13f, 0.925f}, 0.055f, 0.055f, 10, headLED, false, true, 1.0f, 1.0f, 1.0f, ledB, ledB);
    }

    // Sleek Dual-Tier Aerodynamic LED Roof Lightbar (Red Left + Silver Center + Blue Right!)
    mb.addBox({-0.64f, 1.49f, -0.18f}, { 0.64f, 1.54f,  0.14f}, pushSteel, 1.0f, 0.2f, 0.84f, 0.98f, true, trimB);
    mb.addBox({-0.62f, 1.54f, -0.16f}, {-0.14f, 1.67f,  0.12f}, redPod, 0.4f, 0.2f, 1.0f, 1.0f, true, ledB);
    mb.addBox({-0.14f, 1.54f, -0.15f}, { 0.14f, 1.66f,  0.11f}, chrome, 0.2f, 0.2f, 0.94f, 1.0f, true, chromeB);
    mb.addBox({ 0.14f, 1.54f, -0.16f}, { 0.62f, 1.67f,  0.12f}, bluePod, 0.4f, 0.2f, 1.0f, 1.0f, true, ledB);

    mb.addBox({-0.84f, 0.64f,  2.26f}, {-0.54f, 0.78f,  2.39f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.54f, 0.64f,  2.26f}, { 0.84f, 0.78f,  2.39f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-0.84f, 0.74f, -2.41f}, {-0.46f, 0.88f, -2.30f}, redPod, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.46f, 0.74f, -2.41f}, { 0.84f, 0.88f, -2.30f}, redPod, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addCylinder({0.58f, 0.98f, -1.98f}, {0.58f, 1.92f, -2.08f}, 0.012f, 0.004f, 6, pushSteel, false, true, 0.90f, 1.0f, 1.0f, trimB, trimB);
    addSleekSideMirrors(mb, 0.86f, 0.99f, 0.54f, cruiserDark);
    return std::move(mb.data);
}

// ============================================================================
// 6h. CarWheel (R=0.36m, 24-seg Torus Tire + Deep-Dish 5-Spoke Alloy Rim + Brake Rotor)
//     & TruckWheel (R=0.48m, 24-seg Heavy Wide-Tread Tire + 6-Lug Steel Rim)
//     Axle strictly along X!
// ============================================================================
MeshData buildCarWheel() {
    MeshBuilder mb;
    const Vec3 tire{0.13f, 0.13f, 0.14f};
    const Vec3 sidewall{0.16f, 0.16f, 0.17f};
    const Vec3 rimAlloy{0.86f, 0.88f, 0.92f};
    const Vec3 rimBarrel{0.68f, 0.71f, 0.76f};
    const Vec3 rotorSteel{0.34f, 0.36f, 0.40f};
    const Vec3 caliperRed{0.86f, 0.14f, 0.10f};

    // 24-segment smooth lathe torus tire + deep-dish recessed alloy barrel profile (axis along X!)
    std::vector<MeshBuilder::LathePt> tireProf = {
        {-0.095f, 0.215f, rimBarrel,       0.76f},
        {-0.135f, 0.238f, rimAlloy,        0.92f},
        {-0.142f, 0.246f, sidewall,        0.82f},
        {-0.148f, 0.305f, sidewall * 1.06f,0.88f},
        {-0.132f, 0.348f, tire * 1.04f,    0.92f},
        {-0.095f, 0.360f, tire,            0.94f},
        { 0.000f, 0.362f, tire,            0.96f},
        { 0.095f, 0.360f, tire,            0.94f},
        { 0.132f, 0.348f, tire * 1.04f,    0.92f},
        { 0.148f, 0.305f, sidewall * 1.06f,0.88f},
        { 0.142f, 0.246f, sidewall,        0.82f},
        { 0.135f, 0.238f, rimAlloy,        0.92f},
        { 0.095f, 0.215f, rimBarrel,       0.76f}
    };
    mb.addLathe(tireProf, 24, true, {0,0,0}, true);

    // Recessed brake rotor disc + performance red brake caliper inside rim
    mb.addCylinder({-0.065f, 0.0f, 0.0f}, {0.065f, 0.0f, 0.0f}, 0.195f, 0.195f, 20, rotorSteel, true, true, 0.66f, 0.80f);
    mb.addBox({-0.085f, 0.08f, 0.09f}, {0.085f, 0.19f, 0.18f}, caliperRed, 0.2f, 0.2f, 0.78f, 0.96f, true);

    // Deep-dish sculpted 5-spoke Y-split alloy spokes on BOTH outer & inner wheel faces + hub cap
    for (int i = 0; i < 5; ++i) {
        float a = (TWO_PI * float(i)) / 5.0f;
        float cy = std::sin(a), cz = std::cos(a);
        for (float side : {-1.0f, 1.0f}) {
            Vec3 hubPt{side * 0.092f, cy * 0.055f, cz * 0.055f};
            Vec3 rimPt{side * 0.128f, cy * 0.232f, cz * 0.232f};
            mb.addCylinder(hubPt, rimPt, 0.030f, 0.022f, 8, rimAlloy, true, true, 0.90f, 1.0f);
        }
    }
    mb.addCylinder({-0.115f, 0.0f, 0.0f}, {0.115f, 0.0f, 0.0f}, 0.064f, 0.064f, 14, rimAlloy, true, true, 0.92f, 1.0f);
    return std::move(mb.data);
}

MeshData buildTruckWheel() {
    MeshBuilder mb;
    const Vec3 tire{0.12f, 0.12f, 0.13f};
    const Vec3 sidewall{0.16f, 0.16f, 0.17f};
    const Vec3 steelRim{0.76f, 0.78f, 0.82f};
    const Vec3 hubDark{0.34f, 0.36f, 0.40f};

    // 24-segment heavy-duty wide-tread truck tire (radius 0.48m, width 0.34m)
    std::vector<MeshBuilder::LathePt> tireProf = {
        {-0.115f, 0.265f, hubDark,         0.72f},
        {-0.165f, 0.295f, steelRim,        0.90f},
        {-0.175f, 0.305f, sidewall,        0.82f},
        {-0.185f, 0.395f, sidewall * 1.06f,0.88f},
        {-0.165f, 0.464f, tire * 1.04f,    0.92f},
        {-0.120f, 0.480f, tire,            0.94f},
        { 0.000f, 0.482f, tire,            0.96f},
        { 0.120f, 0.480f, tire,            0.94f},
        { 0.165f, 0.464f, tire * 1.04f,    0.92f},
        { 0.185f, 0.395f, sidewall * 1.06f,0.88f},
        { 0.175f, 0.305f, sidewall,        0.82f},
        { 0.165f, 0.295f, steelRim,        0.90f},
        { 0.115f, 0.265f, hubDark,         0.72f}
    };
    mb.addLathe(tireProf, 24, true, {0,0,0}, true);

    // Solid stamped heavy steel dish disc + raised central axle hub + 6 protruding steel lug nuts!
    mb.addCylinder({-0.125f, 0.0f, 0.0f}, {0.125f, 0.0f, 0.0f}, 0.275f, 0.275f, 20, steelRim * 0.92f, true, true, 0.84f, 0.96f);
    mb.addCylinder({-0.165f, 0.0f, 0.0f}, {0.165f, 0.0f, 0.0f}, 0.095f, 0.088f, 14, hubDark, true, true, 0.88f, 0.98f);
    for (int i = 0; i < 6; ++i) {
        float a = (TWO_PI * float(i)) / 6.0f;
        float ly = std::sin(a) * 0.165f;
        float lz = std::cos(a) * 0.165f;
        mb.addCylinder({-0.155f, ly, lz}, {0.155f, ly, lz}, 0.024f, 0.024f, 8, steelRim * 1.06f, true, true, 0.92f, 1.0f);
    }
    return std::move(mb.data);
}

// ============================================================================
// 6i. Smooth Multi-Station Curved Marine Boats: SpeedBoatHull & PatrolBoatHull (+Z)
// ============================================================================
struct BoatStation {
    float z;
    float halfBeamDeck;
    float halfBeamChine;
    float yDeck;
    float yChine;
    float yKeel;
};

void addSmoothVHull(MeshBuilder& mb, const std::vector<BoatStation>& st,
                    const Vec3& upperHullCol, const Vec3& lowerHullCol, const Vec3& deckCol) {
    if (st.size() < 2) return;
    // Welded smooth hull sides & deep-V bottom using 9-point cross-section
    constexpr int PTS = 9;
    size_t startV = mb.data.vertices.size();
    size_t startI = mb.data.indices.size();

    const int rows = static_cast<int>(st.size());
    const int cols = PTS;

    for (int r = 0; r < rows; ++r) {
        const auto& s = st[static_cast<size_t>(r)];
        float v = float(r) / float(rows - 1) * 2.0f;
        float midX = lerpf(s.halfBeamChine, s.halfBeamDeck, 0.55f);
        float midY = lerpf(s.yChine, s.yDeck, 0.52f);
        float botX = s.halfBeamChine * 0.52f;
        float botY = lerpf(s.yKeel, s.yChine, 0.44f);

        std::array<Vec3, PTS> ring = {{
            {-s.halfBeamDeck,  s.yDeck,  s.z},
            {-midX,            midY,     s.z},
            {-s.halfBeamChine, s.yChine, s.z},
            {-botX,            botY,     s.z},
            { 0.0f,            s.yKeel,  s.z},
            { botX,            botY,     s.z},
            { s.halfBeamChine, s.yChine, s.z},
            { midX,            midY,     s.z},
            { s.halfBeamDeck,  s.yDeck,  s.z}
        }};
        Vec3 center{0.0f, s.yDeck, s.z};
        for (int c = 0; c < PTS; ++c) {
            bool lower = (c >= 2 && c <= 6);
            Vec3 col = lower ? lowerHullCol : upperHullCol;
            float ao = lower ? 0.72f : 0.96f;
            Vec3 n = normalize(ring[c] - center);
            mb.addVertex(ring[c], n, computeOrthoTangent(n, {0,0,1}), {float(c) / float(PTS - 1), v}, Vec4(col, ao));
        }
    }

    bool invert = false;
    {
        uint32_t i0 = static_cast<uint32_t>(startV + 6);
        uint32_t i1 = i0 + 1;
        uint32_t i2 = i0 + cols;
        Vec3 gn = cross(mb.data.vertices[i1].pos - mb.data.vertices[i0].pos,
                        mb.data.vertices[i2].pos - mb.data.vertices[i0].pos);
        if (dot(gn, Vec3(1.0f, 0.0f, 0.0f)) < 0.0f) invert = true;
    }

    for (int r = 0; r + 1 < rows; ++r) {
        for (int c = 0; c + 1 < PTS; ++c) {
            uint32_t i0 = static_cast<uint32_t>(startV + r * cols + c);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + cols;
            uint32_t i3 = i2 + 1;
            if (!invert) {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i1); mb.data.indices.push_back(i2);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i3); mb.data.indices.push_back(i2);
            } else {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i2); mb.data.indices.push_back(i1);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i2); mb.data.indices.push_back(i3);
            }
        }
    }
    mb.recomputeSmoothNormals(startV, startI);

    // Top deck surface
    for (size_t i = 0; i + 1 < st.size(); ++i) {
        const auto& a = st[i];
        const auto& b = st[i + 1];
        float v0 = float(i) * 0.2f, v1 = float(i + 1) * 0.2f;
        mb.addQuad({-a.halfBeamDeck, a.yDeck, a.z}, {a.halfBeamDeck, a.yDeck, a.z},
                   { b.halfBeamDeck, b.yDeck, b.z}, {-b.halfBeamDeck, b.yDeck, b.z},
                   {0,v0}, {1,v0}, {1,v1}, {0,v1}, deckCol, 0.94f, 0.94f, 0.98f, 0.98f, {0,1,0});
    }

    // Flat stern transom cap
    const auto& s = st.front();
    mb.addTri({0.0f, s.yKeel, s.z}, {-s.halfBeamChine, s.yChine, s.z}, {s.halfBeamChine, s.yChine, s.z},
              {0.5f, 0}, {0, 0.4f}, {1, 0.4f}, lowerHullCol, 0.68f, 0.78f, 0.78f, {0,0,-1});
    mb.addQuad({s.halfBeamChine, s.yChine, s.z}, {-s.halfBeamChine, s.yChine, s.z},
               {-s.halfBeamDeck, s.yDeck, s.z},  { s.halfBeamDeck, s.yDeck, s.z},
               {0, 0.4f}, {1, 0.4f}, {1, 1}, {0, 1}, upperHullCol, 0.78f, 0.78f, 0.94f, 0.94f, {0,0,-1});
}

MeshData buildSpeedBoatHull() {
    MeshBuilder mb;
    const Vec3 hullWhite{1.0f, 1.0f, 1.0f};
    const Vec3 lowerStripe{0.16f, 0.26f, 0.42f};
    const Vec3 deckCol{0.94f, 0.95f, 0.96f};
    const Vec3 seatCol{0.84f, 0.78f, 0.70f};
    const Vec3 windGlass{0.09f, 0.17f, 0.28f};
    const Vec3 motorDark{0.15f, 0.16f, 0.19f};
    const Vec3 chrome{0.86f, 0.89f, 0.93f};

    std::vector<BoatStation> hull = {
        {-3.45f, 1.18f, 1.02f, 0.56f, 0.04f, -0.46f},
        {-2.35f, 1.24f, 1.08f, 0.58f, 0.02f, -0.52f},
        {-0.85f, 1.25f, 1.08f, 0.60f, 0.02f, -0.54f},
        { 0.65f, 1.20f, 1.02f, 0.64f, 0.05f, -0.52f},
        { 1.85f, 0.96f, 0.76f, 0.68f, 0.12f, -0.38f},
        { 2.85f, 0.58f, 0.40f, 0.72f, 0.22f, -0.14f},
        { 3.55f, 0.26f, 0.16f, 0.76f, 0.36f,  0.08f},
        { 4.05f, 0.03f, 0.02f, 0.80f, 0.56f,  0.36f}
    };
    addSmoothVHull(mb, hull, hullWhite, lowerStripe, deckCol);

    // Sculpted cockpit coaming, padded seats, helm & stainless bow rail
    mb.addBox({-1.18f, 0.56f, -3.15f}, {-0.96f, 0.76f,  0.80f}, hullWhite, 0.3f, 2.0f, 0.88f, 1.0f, false);
    mb.addBox({ 0.96f, 0.56f, -3.15f}, { 1.18f, 0.76f,  0.80f}, hullWhite, 0.3f, 2.0f, 0.88f, 1.0f, false);
    mb.addBox({-1.08f, 0.56f, -3.40f}, { 1.08f, 0.78f, -2.92f}, hullWhite, 1.0f, 0.3f, 0.88f, 1.0f, false);

    mb.addBox({-0.88f, 0.52f, -2.86f}, { 0.88f, 0.74f, -2.32f}, seatCol, 1.0f, 0.4f, 0.82f, 0.98f, false);
    mb.addEllipsoid({-0.44f, 0.72f, -0.62f}, {0.28f, 0.22f, 0.24f}, 6, 10, seatCol, 0.0f, 1, 0.84f, 0.98f);
    mb.addEllipsoid({ 0.44f, 0.72f, -0.62f}, {0.28f, 0.22f, 0.24f}, 6, 10, seatCol, 0.0f, 2, 0.84f, 0.98f);
    mb.addBox({-0.88f, 0.58f,  0.15f}, { 0.88f, 0.94f,  0.76f}, motorDark * 1.4f, 1.0f, 0.4f, 0.80f, 0.96f, false);

    // Curved wraparound swept marine glass windshield (smooth arc!)
    constexpr int WSEGS = 10;
    for (int i = 0; i < WSEGS; ++i) {
        float t0 = float(i) / float(WSEGS);
        float t1 = float(i + 1) / float(WSEGS);
        float a0 = lerpf(-HALF_PI, HALF_PI, t0);
        float a1 = lerpf(-HALF_PI, HALF_PI, t1);
        Vec3 b0{std::sin(a0) * 0.98f, 0.76f, -0.35f + std::cos(a0) * 1.05f};
        Vec3 b1{std::sin(a1) * 0.98f, 0.76f, -0.35f + std::cos(a1) * 1.05f};
        Vec3 u0{std::sin(a0) * 0.86f, 1.24f, -0.62f + std::cos(a0) * 0.58f};
        Vec3 u1{std::sin(a1) * 0.86f, 1.24f, -0.62f + std::cos(a1) * 0.58f};
        mb.addQuad(b0, b1, u1, u0, {t0,0}, {t1,0}, {t1,1}, {t0,1}, windGlass, 0.90f, 0.90f, 1.0f, 1.0f);
    }

    // Stainless bow rails
    mb.addCylinder({-0.82f, 0.76f, 1.45f}, {0.0f, 0.94f, 3.85f}, 0.016f, 0.016f, 8, chrome, true, true, 0.90f, 1.0f);
    mb.addCylinder({ 0.82f, 0.76f, 1.45f}, {0.0f, 0.94f, 3.85f}, 0.016f, 0.016f, 8, chrome, true, true, 0.90f, 1.0f);

    // Sculpted rounded outboard engine cowling + lower unit + prop
    mb.addEllipsoid({0.0f, 0.72f, -3.72f}, {0.24f, 0.34f, 0.30f}, 8, 12, motorDark, 0.0f, 3, 0.82f, 0.98f);
    mb.addBox({-0.11f, -0.35f, -3.76f}, {0.11f, 0.42f, -3.52f}, motorDark * 1.25f, 0.3f, 0.6f, 0.68f, 0.84f, true);
    mb.addCylinder({0.0f, -0.26f, -3.62f}, {0.0f, -0.26f, -3.98f}, 0.08f, 0.035f, 10, chrome, true, true, 0.80f, 0.96f);
    return std::move(mb.data);
}

MeshData buildPatrolBoatHull() {
    MeshBuilder mb;
    const Vec3 hullNavy{0.18f, 0.26f, 0.42f};
    const Vec3 cabinWhite{0.96f, 0.97f, 0.98f};
    const Vec3 rubberFender{0.14f, 0.15f, 0.17f};
    const Vec3 bridgeGlass{0.09f, 0.15f, 0.24f};
    const Vec3 redBeacon{1.00f, 0.10f, 0.08f};
    const Vec3 blueBeacon{0.08f, 0.42f, 1.00f};

    std::vector<BoatStation> hull = {
        {-4.25f, 1.48f, 1.28f, 0.76f, 0.08f, -0.64f},
        {-2.60f, 1.54f, 1.34f, 0.78f, 0.06f, -0.68f},
        {-0.60f, 1.54f, 1.34f, 0.80f, 0.06f, -0.68f},
        { 1.20f, 1.44f, 1.22f, 0.84f, 0.10f, -0.62f},
        { 2.85f, 1.06f, 0.82f, 0.92f, 0.22f, -0.40f},
        { 4.15f, 0.44f, 0.28f, 1.00f, 0.40f, -0.02f},
        { 5.05f, 0.04f, 0.03f, 1.08f, 0.68f,  0.42f}
    };
    addSmoothVHull(mb, hull, cabinWhite, hullNavy, {0.72f, 0.75f, 0.78f});

    // Heavy RHIB dark rubber perimeter collar tubes
    mb.addCylinder({-1.54f, 0.68f, -4.08f}, {-1.52f, 0.74f, 0.95f}, 0.21f, 0.21f, 12, rubberFender, true, false, 0.72f, 0.90f);
    mb.addCylinder({ 1.54f, 0.68f, -4.08f}, { 1.52f, 0.74f, 0.95f}, 0.21f, 0.21f, 12, rubberFender, true, false, 0.72f, 0.90f);
    mb.addCylinder({-1.52f, 0.74f,  0.95f}, { 0.00f, 1.02f, 4.98f}, 0.21f, 0.14f, 12, rubberFender, false, true, 0.78f, 0.94f);
    mb.addCylinder({ 1.52f, 0.74f,  0.95f}, { 0.00f, 1.02f, 4.98f}, 0.21f, 0.14f, 12, rubberFender, false, true, 0.78f, 0.94f);

    // Armored enclosed wheelhouse + wraparound raked pilothouse glass + roof + radar & siren bar
    mb.addBox({-1.06f, 0.78f, -1.75f}, {1.06f, 1.52f, 1.25f}, cabinWhite, 1.5f, 0.8f, 0.82f, 0.98f, false);
    mb.addFrustum(0.0f, -0.22f, 1.52f, 2.24f, 1.04f, 1.48f, 0.98f, 1.54f, bridgeGlass, 1.5f, 0.6f, 0.88f, 1.0f, true, false);
    mb.addBox({-1.12f, 2.22f, -1.92f}, {1.12f, 2.34f, 1.52f}, cabinWhite, 1.5f, 1.5f, 0.92f, 1.0f, true);

    mb.addBox({-0.68f, 2.34f,  0.85f}, {-0.14f, 2.54f, 1.20f}, redBeacon, 0.4f, 0.2f, 1.0f, 1.0f, true);
    mb.addBox({ 0.14f, 2.34f,  0.85f}, { 0.68f, 2.54f, 1.20f}, blueBeacon, 0.4f, 0.2f, 1.0f, 1.0f, true);
    mb.addCylinder({0.0f, 2.34f, -0.65f}, {0.0f, 2.95f, -0.80f}, 0.07f, 0.05f, 10, {0.78f, 0.80f, 0.84f}, false, true, 0.90f, 1.0f);
    mb.addEllipsoid({0.0f, 3.02f, -0.78f}, {0.30f, 0.13f, 0.30f}, 8, 14, cabinWhite, 0.0f, 1, 0.94f, 1.0f);

    for (float ox : {-0.54f, 0.54f}) {
        mb.addEllipsoid({ox, 0.86f, -4.52f}, {0.22f, 0.40f, 0.28f}, 8, 12, rubberFender * 1.15f, 0.0f, 2, 0.80f, 0.98f);
        mb.addBox({ox - 0.10f, -0.40f, -4.56f}, {ox + 0.10f, 0.48f, -4.32f}, rubberFender * 1.3f, 0.2f, 0.6f, 0.68f, 0.84f, true);
    }
    return std::move(mb.data);
}

// ============================================================================
// 7. HIGH-RES SMOOTH MODULAR GPU-SKINNED HUMAN MESHES (Exact Bone IDs 0..10!)
//    Matches shaders/common.glsl exact pivots:
//      0=Pelvis(0,0.92,0), 1=Torso/Spine, 2=Head(neck 0,1.50,0),
//      3=LUpperArm(-0.22,1.40,0), 4=LForearm(-0.24,1.11,0),
//      5=RUpperArm(+0.22,1.40,0), 6=RForearm(+0.24,1.11,0),
//      7=LThigh(-0.105,0.90,0),   8=LCalf(-0.105,0.48,0),
//      9=RThigh(+0.105,0.90,0),  10=RCalf(+0.105,0.48,0)
//    Feet strictly at Y = 0.0, height ~1.78m, facing +Z, smooth 16-20 seg contours!
// ============================================================================

// 7a. CharHead: Sculpted Ovoid Cranium, Anatomical Neck, Jaw Taper, Nose, Brow, Eyes & Ears
MeshData buildCharHead() {
    MeshBuilder mb;
    const Vec3 skin{1.0f, 1.0f, 1.0f}; // Cleanly tinted by RenderInstance::albedoTint = skinColor!

    // Smooth anatomical neck column (y = 1.44..1.57, blending bone 1 -> bone 2 smoothly across neck!)
    std::vector<MeshBuilder::LoftRing> neckRings = {
        {{0.0f, 1.43f, -0.004f}, 0.068f, 0.064f, skin * 0.90f, 0.78f, dualBone(1, 0.75f, 2, 0.25f)},
        {{0.0f, 1.47f, -0.002f}, 0.058f, 0.058f, skin * 0.94f, 0.84f, dualBone(1, 0.45f, 2, 0.55f)},
        {{0.0f, 1.51f,  0.002f}, 0.055f, 0.056f, skin * 0.97f, 0.90f, dualBone(1, 0.15f, 2, 0.85f)},
        {{0.0f, 1.56f,  0.005f}, 0.057f, 0.058f, skin * 0.98f, 0.92f, singleBone(2)}
    };
    mb.addOrganicLoft(neckRings, 16, false, false, 1.0f);

    // Sculpted 18-lat x 22-lon parametric anatomical human head (center ~(0, 1.655, 0.010), top ~1.785m)
    size_t startV = mb.data.vertices.size();
    size_t startI = mb.data.indices.size();
    constexpr int LAT = 16;
    constexpr int LON = 22;
    const Vec3 headCenter{0.0f, 1.655f, 0.008f};

    for (int lat = 0; lat <= LAT; ++lat) {
        float v = float(lat) / float(LAT);
        float theta = v * PI; // 0 = crown top (+Y), PI = chin bottom (-Y)
        float sinT = std::sin(theta);
        float cosT = std::cos(theta);

        for (int lon = 0; lon <= LON; ++lon) {
            float u = float(lon) / float(LON);
            float phi = u * TWO_PI; // phi=HALF_PI => +Z face
            float dx = std::cos(phi) * sinT;
            float dy = cosT;
            float dz = std::sin(phi) * sinT;

            // Base cranial proportions (narrower jaw below equator, fuller cranium above)
            float jawTaper = (dy < 0.0f) ? lerpf(1.0f, 0.72f, clampf(-dy * 1.15f, 0.0f, 1.0f)) : 1.0f;
            float rx = 0.096f * jawTaper;
            float ry = 0.128f;
            float rz = 0.108f * ((dy < 0.0f && dz < 0.0f) ? 0.84f : 1.0f);

            Vec3 p{
                headCenter.x + dx * rx,
                headCenter.y + dy * ry,
                headCenter.z + dz * rz
            };

            Vec3 col = skin;
            float ao = lerpf(0.84f, 1.0f, dy * 0.5f + 0.5f);

            // Subtle anatomical facial sculpting on the +Z face hemisphere
            if (dz > 0.15f) {
                // Chin prominence
                float chinW = std::exp(-std::pow((dy + 0.72f) / 0.22f, 2.0f) - std::pow(dx / 0.28f, 2.0f));
                p.z += 0.012f * chinW;
                p.y -= 0.006f * chinW;

                // Cheekbone contour
                float cheekW = std::exp(-std::pow((dy + 0.12f) / 0.24f, 2.0f) - std::pow((std::abs(dx) - 0.52f) / 0.22f, 2.0f));
                p.z += 0.008f * cheekW;
                p.x += (dx >= 0.0f ? 1.0f : -1.0f) * 0.005f * cheekW;

                // Brow ridge above eye sockets
                float browW = std::exp(-std::pow((dy - 0.24f) / 0.11f, 2.0f) - std::pow(dx / 0.58f, 2.0f));
                p.z += 0.011f * browW;
                if (browW > 0.45f && std::abs(dx) > 0.11f && std::abs(dx) < 0.50f) {
                    col = col * 0.42f; // Subtle natural eyebrows
                }

                // Recessed eye sockets + expressive dark eyes
                float eyeL = std::exp(-std::pow((dy - 0.08f) / 0.09f, 2.0f) - std::pow((dx + 0.30f) / 0.14f, 2.0f));
                float eyeR = std::exp(-std::pow((dy - 0.08f) / 0.09f, 2.0f) - std::pow((dx - 0.30f) / 0.14f, 2.0f));
                float eyeSocket = std::max(eyeL, eyeR);
                p.z -= 0.012f * eyeSocket;
                ao *= (1.0f - 0.20f * eyeSocket);
                if (eyeSocket > 0.62f) {
                    col = {0.20f, 0.20f, 0.22f}; // Dark eye iris
                }

                // Sculpted nose bridge & tip
                float noseBridge = std::exp(-std::pow((dy + 0.04f) / 0.20f, 2.0f) - std::pow(dx / 0.11f, 2.0f));
                float noseTip    = std::exp(-std::pow((dy + 0.20f) / 0.10f, 2.0f) - std::pow(dx / 0.13f, 2.0f));
                p.z += 0.018f * noseBridge + 0.016f * noseTip;

                // Subtle upper/lower lip ridge
                float mouthW = std::exp(-std::pow((dy + 0.46f) / 0.085f, 2.0f) - std::pow(dx / 0.24f, 2.0f));
                p.z += 0.008f * mouthW;
                if (mouthW > 0.55f) {
                    col = col * Vec3{0.88f, 0.72f, 0.70f};
                }
            }

            Vec3 approxN = normalize(p - headCenter);
            mb.addVertex(p, approxN, computeOrthoTangent(approxN, {-std::sin(phi), 0.0f, std::cos(phi)}),
                         {u, v}, Vec4(col, ao), singleBone(2));
        }
    }

    int stride = LON + 1;
    for (int lat = 0; lat < LAT; ++lat) {
        for (int lon = 0; lon < LON; ++lon) {
            uint32_t i0 = static_cast<uint32_t>(startV + lat * stride + lon);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + stride;
            uint32_t i3 = i2 + 1;
            Vec3 gn = cross(mb.data.vertices[i1].pos - mb.data.vertices[i0].pos,
                            mb.data.vertices[i2].pos - mb.data.vertices[i0].pos);
            Vec3 outRef = (mb.data.vertices[i0].pos + mb.data.vertices[i1].pos + mb.data.vertices[i2].pos) * (1.0f / 3.0f) - headCenter;
            if (dot(gn, outRef) >= 0.0f) {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i1); mb.data.indices.push_back(i2);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i3); mb.data.indices.push_back(i2);
            } else {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i2); mb.data.indices.push_back(i1);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i2); mb.data.indices.push_back(i3);
            }
        }
    }
    mb.recomputeSmoothNormals(startV, startI);

    // Sculpted Left & Right Ears
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.097f, 1.648f, -0.004f}, {0.018f, 0.032f, 0.022f}, 6, 8,
                        skin * 0.95f, 0.0f, 1, 0.80f, 0.96f, singleBone(2));
    }
    return std::move(mb.data);
}

// 7b. CharHairShort: Layered Swept Short Hair Volume Wrapping Cranium Cleanly (Bone 2)
MeshData buildCharHairShort() {
    MeshBuilder mb;
    const Vec3 hair{1.0f, 1.0f, 1.0f};
    const Vec3 center{0.0f, 1.668f, -0.002f};

    size_t startV = mb.data.vertices.size();
    size_t startI = mb.data.indices.size();
    constexpr int LAT = 12;
    constexpr int LON = 20;

    for (int lat = 0; lat <= LAT; ++lat) {
        float v = float(lat) / float(LAT);
        float theta = v * (PI * 0.78f); // Wraps crown down to nape & temples cleanly
        float sinT = std::sin(theta);
        float cosT = std::cos(theta);

        for (int lon = 0; lon <= LON; ++lon) {
            float u = float(lon) / float(LON);
            float phi = u * TWO_PI;
            float dx = std::cos(phi) * sinT;
            float dy = cosT;
            float dz = std::sin(phi) * sinT;

            // Lift hairline cleanly over forehead (+Z), extend lower down back nape (-Z)
            float frontMask = clampf(dz * 1.4f, 0.0f, 1.0f);
            float backMask  = clampf(-dz * 1.2f, 0.0f, 1.0f);
            float yMod = dy;
            if (yMod < 0.30f && frontMask > 0.0f) {
                yMod = lerpf(yMod, 0.30f + 0.06f * std::sin(dx * 4.5f), frontMask);
            }
            if (backMask > 0.2f && theta > HALF_PI * 0.85f) {
                yMod -= 0.16f * backMask;
            }

            // Swept styled volume quiff on upper crown
            float quiff = std::exp(-std::pow((dy - 0.72f) / 0.35f, 2.0f)) * (0.014f + 0.010f * frontMask);
            float strandWave = 0.004f * std::sin(phi * 9.0f + theta * 5.0f);

            Vec3 p{
                center.x + dx * (0.107f + strandWave),
                center.y + yMod * 0.125f + quiff,
                center.z + dz * (0.118f + quiff * 0.5f + strandWave)
            };
            Vec3 n = normalize(p - center);
            float shade = lerpf(0.82f, 1.06f, clampf(dy * 0.5f + 0.5f, 0.0f, 1.0f));
            mb.addVertex(p, n, computeOrthoTangent(n, {-std::sin(phi), 0, std::cos(phi)}),
                         {u * 2.0f, v * 2.0f}, Vec4(hair * shade, lerpf(0.76f, 1.0f, shade - 0.1f)), singleBone(2));
        }
    }

    int stride = LON + 1;
    for (int lat = 0; lat < LAT; ++lat) {
        for (int lon = 0; lon < LON; ++lon) {
            uint32_t i0 = static_cast<uint32_t>(startV + lat * stride + lon);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + stride;
            uint32_t i3 = i2 + 1;
            Vec3 gn = cross(mb.data.vertices[i1].pos - mb.data.vertices[i0].pos,
                            mb.data.vertices[i2].pos - mb.data.vertices[i0].pos);
            Vec3 outRef = (mb.data.vertices[i0].pos + mb.data.vertices[i1].pos + mb.data.vertices[i2].pos) * (1.0f / 3.0f) - center;
            if (dot(gn, outRef) >= 0.0f) {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i1); mb.data.indices.push_back(i2);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i3); mb.data.indices.push_back(i2);
            } else {
                mb.data.indices.push_back(i0); mb.data.indices.push_back(i2); mb.data.indices.push_back(i1);
                mb.data.indices.push_back(i1); mb.data.indices.push_back(i2); mb.data.indices.push_back(i3);
            }
        }
    }
    mb.recomputeSmoothNormals(startV, startI);
    return std::move(mb.data);
}

// 7c. CharHairLong: Fuller Shoulder-Length Styled Hair/Bob (Bone 2 + subtle blend to Bone 1 at tips!)
MeshData buildCharHairLong() {
    MeshBuilder mb;
    const Vec3 hair{1.0f, 1.0f, 1.0f};
    const Vec3 center{0.0f, 1.665f, -0.008f};

    // Upper crown dome (bone 2)
    mb.addEllipsoid({0.0f, 1.695f, -0.008f}, {0.114f, 0.106f, 0.122f}, 10, 18, hair, 0.03f, 21, 0.84f, 1.0f, singleBone(2));

    // Flowing curved shoulder-length curtain wrapping sides & back from temple (y=1.70) down to shoulders (y=1.41)!
    size_t startV = mb.data.vertices.size();
    size_t startI = mb.data.indices.size();
    constexpr int ROWS = 10;
    constexpr int COLS = 16;

    for (int r = 0; r <= ROWS; ++r) {
        float t = float(r) / float(ROWS); // 0=crown hairline, 1=shoulder tips
        float y = lerpf(1.735f, 1.405f, t);
        float flare = 1.0f + 0.14f * std::sin(t * PI) + 0.08f * (t * t);
        float rx = 0.115f * flare;
        float rz = 0.122f * flare;
        float zShift = -0.010f - 0.018f * t;

        // Smooth blend from bone 2 (Head) to bone 1 (Torso) near shoulder tips so hair follows body naturally
        float wTorso = smoothstep(0.55f, 1.0f, t) * 0.45f;
        Vec4 bone = (wTorso > 0.01f) ? dualBone(2, 1.0f - wTorso, 1, wTorso) : singleBone(2);

        for (int c = 0; c <= COLS; ++c) {
            float u = float(c) / float(COLS);
            // Sweep from right temple (-20 deg from +Z) around the back (-Z) to left temple (+20 deg from +Z)
            float phi = lerpf(HALF_PI + 0.62f, TWO_PI + HALF_PI - 0.62f, u);
            float wave = 0.006f * std::sin(u * PI * 6.0f + t * 4.0f);
            Vec3 p{
                std::cos(phi) * (rx + wave),
                y + 0.012f * std::sin(u * PI),
                zShift + std::sin(phi) * (rz + wave)
            };
            Vec3 n = normalize(Vec3(p.x, (y - center.y) * 0.25f, p.z - zShift));
            float shade = lerpf(1.04f, 0.80f, t);
            mb.addVertex(p, n, computeOrthoTangent(n, {-std::sin(phi), 0, std::cos(phi)}),
                         {u * 2.0f, t * 2.0f}, Vec4(hair * shade, lerpf(0.98f, 0.72f, t)), bone);
        }
    }

    int stride = COLS + 1;
    // Outer shell triangles (outward winding) -> compute smooth outward normals first
    for (int r = 0; r < ROWS; ++r) {
        for (int c = 0; c < COLS; ++c) {
            uint32_t i0 = static_cast<uint32_t>(startV + r * stride + c);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + stride;
            uint32_t i3 = i2 + 1;
            mb.data.indices.push_back(i0); mb.data.indices.push_back(i1); mb.data.indices.push_back(i2);
            mb.data.indices.push_back(i1); mb.data.indices.push_back(i3); mb.data.indices.push_back(i2);
        }
    }
    mb.recomputeSmoothNormals(startV, startI);

    // Separate duplicated inner-shell vertices with inward normals & flipped winding
    // (avoids opposite-winding face normals cancelling to zero during smooth normal averaging!)
    const size_t outerVertCount = mb.data.vertices.size() - startV;
    const size_t innerStartV = mb.data.vertices.size();
    mb.data.vertices.reserve(innerStartV + outerVertCount);
    for (size_t k = 0; k < outerVertCount; ++k) {
        Vertex iv = mb.data.vertices[startV + k];
        iv.normal = -iv.normal;
        iv.tangent.w = -iv.tangent.w;
        iv.color.w *= 0.82f; // Subtle inner-curtain occlusion
        mb.data.vertices.push_back(iv);
    }
    for (int r = 0; r < ROWS; ++r) {
        for (int c = 0; c < COLS; ++c) {
            uint32_t j0 = static_cast<uint32_t>(innerStartV + r * stride + c);
            uint32_t j1 = j0 + 1;
            uint32_t j2 = j0 + stride;
            uint32_t j3 = j2 + 1;
            mb.data.indices.push_back(j0); mb.data.indices.push_back(j2); mb.data.indices.push_back(j1);
            mb.data.indices.push_back(j1); mb.data.indices.push_back(j2); mb.data.indices.push_back(j3);
        }
    }
    return std::move(mb.data);
}

// 7d. CharCap: Detailed Baseball / Police Officer Peaked Cap with Curved Visor & Badge Crest (Bone 2)
MeshData buildCharCap() {
    MeshBuilder mb;
    const Vec3 capCol{1.0f, 1.0f, 1.0f};
    const Vec3 visorCol{0.18f, 0.19f, 0.22f};
    const Vec3 badgeGold{0.96f, 0.80f, 0.30f};

    // Smooth domed 6-panel cap crown via lathe
    std::vector<MeshBuilder::LathePt> crown = {
        {1.690f, 0.114f, capCol * 0.86f, 0.84f},
        {1.715f, 0.116f, capCol * 0.94f, 0.90f},
        {1.755f, 0.106f, capCol,         0.96f},
        {1.788f, 0.074f, capCol * 1.04f, 0.99f},
        {1.805f, 0.025f, capCol * 1.05f, 1.00f},
        {1.810f, 0.001f, capCol * 1.05f, 1.00f}
    };
    mb.addLathe(crown, 20, false, {0.0f, 0.0f, 0.006f}, true, singleBone(2));

    // Curved downward-cambered peak visor projecting toward +Z!
    constexpr int VSEGS = 10;
    for (int i = 0; i < VSEGS; ++i) {
        float t0 = float(i) / float(VSEGS);
        float t1 = float(i + 1) / float(VSEGS);
        float a0 = lerpf(-1.05f, 1.05f, t0);
        float a1 = lerpf(-1.05f, 1.05f, t1);
        float c0 = std::cos(a0), s0 = std::sin(a0);
        float c1 = std::cos(a1), s1 = std::sin(a1);

        Vec3 in0{s0 * 0.110f, 1.700f, 0.010f + c0 * 0.110f};
        Vec3 in1{s1 * 0.110f, 1.700f, 0.010f + c1 * 0.110f};
        Vec3 out0{s0 * 0.118f, 1.676f - 0.010f * (1.0f - c0), 0.016f + c0 * 0.198f};
        Vec3 out1{s1 * 0.118f, 1.676f - 0.010f * (1.0f - c1), 0.016f + c1 * 0.198f};

        mb.addQuad(in0, in1, out1, out0, {t0,0}, {t1,0}, {t1,1}, {t0,1}, visorCol, 0.92f, 0.92f, 0.98f, 0.98f, {0,1,0.2f}, singleBone(2));
        mb.addQuad(in1, in0, out0, out1, {t1,0}, {t0,0}, {t0,1}, {t1,1}, visorCol * 0.72f, 0.70f, 0.70f, 0.78f, 0.78f, {0,-1,-0.2f}, singleBone(2));
    }

    // Raised metallic gold/silver front officer crest emblem + cap band
    mb.addEllipsoid({0.0f, 1.742f, 0.116f}, {0.024f, 0.026f, 0.012f}, 6, 8, badgeGold, 0.0f, 1, 0.94f, 1.0f, singleBone(2));
    return std::move(mb.data);
}

// Helper for smooth anatomical human arms with dual-bone shoulder & elbow blending!
// Left side: sideSign=-1, upperBone=3, foreBone=4; Right side: sideSign=+1, upperBone=5, foreBone=6.
void addSmoothHumanArm(MeshBuilder& mb, float sideSign, int upperBone, int foreBone,
                       const Vec3& upperCol, const Vec3& foreCol, const Vec3& handCol,
                       bool shortSleeve, float thicknessScale) {
    // Exact alignment with common.glsl pivots: shoulder (±0.22, 1.40, 0), elbow (±0.24, 1.11, 0)
    const float s = sideSign;
    const float k = thicknessScale;

    std::vector<MeshBuilder::LoftRing> arm = {
        // Deltoid cap tucked seamlessly into torso shoulder
        {{s * 0.185f, 1.415f, 0.000f}, 0.056f * k, 0.062f * k, upperCol * 0.98f, 0.88f, dualBone(1, 0.70f, upperBone, 0.30f)},
        {{s * 0.218f, 1.400f, 0.000f}, 0.064f * k, 0.066f * k, upperCol,         0.94f, dualBone(1, 0.32f, upperBone, 0.68f)},
        {{s * 0.232f, 1.335f, 0.002f}, 0.058f * k, 0.060f * k, upperCol,         0.94f, singleBone(upperBone)},
        // Mid-bicep / short-sleeve cuff boundary around y = 1.22
        {{s * 0.238f, 1.245f, 0.004f}, 0.056f * k, 0.058f * k, upperCol * 0.98f, 0.92f, singleBone(upperBone)},
        {{s * 0.240f, 1.215f, 0.005f}, 0.052f * (shortSleeve ? 0.92f : k), 0.054f * (shortSleeve ? 0.92f : k),
          shortSleeve ? foreCol * 0.92f : upperCol * 0.96f, 0.88f, singleBone(upperBone)},
        // Smooth elbow articulation zone around y = 1.11 (dual-bone blend upper <-> forearm!)
        {{s * 0.242f, 1.145f, 0.006f}, 0.048f * (shortSleeve ? 0.94f : k), 0.050f * (shortSleeve ? 0.94f : k),
          foreCol, 0.90f, dualBone(upperBone, 0.72f, foreBone, 0.28f)},
        {{s * 0.244f, 1.105f, 0.008f}, 0.049f * (shortSleeve ? 0.96f : k), 0.052f * (shortSleeve ? 0.96f : k),
          foreCol, 0.92f, dualBone(upperBone, 0.35f, foreBone, 0.65f)},
        // Sculpted forearm muscle swell tapering smoothly to wrist at y = 0.85
        {{s * 0.247f, 1.035f, 0.014f}, 0.047f * (shortSleeve ? 0.94f : k), 0.049f * (shortSleeve ? 0.94f : k),
          foreCol, 0.92f, singleBone(foreBone)},
        {{s * 0.250f, 0.935f, 0.022f}, 0.039f * (shortSleeve ? 0.94f : k), 0.041f * (shortSleeve ? 0.94f : k),
          foreCol * 0.98f, 0.90f, singleBone(foreBone)},
        {{s * 0.250f, 0.855f, 0.026f}, 0.033f, 0.035f,
          shortSleeve ? foreCol * 0.96f : foreCol * 0.86f, 0.88f, singleBone(foreBone)}
    };
    mb.addOrganicLoft(arm, 14, true, true, 2.0f);

    // Sculpted anatomical hand (palm + thumb + curled fingers)
    mb.addEllipsoid({s * 0.250f, 0.805f, 0.030f}, {0.026f, 0.054f, 0.042f}, 7, 10, handCol, 0.0f, 1, 0.84f, 0.98f, singleBone(foreBone));
    mb.addEllipsoid({s * 0.236f, 0.805f, 0.068f}, {0.015f, 0.024f, 0.022f}, 5, 8,  handCol * 0.96f, 0.0f, 2, 0.84f, 0.98f, singleBone(foreBone));
}

// 7e. CharTorsoShirt: Contoured Anatomical Chest/Waist/Shoulders/Collar + Short-Sleeve Arms & Bare Forearms
MeshData buildCharTorsoShirt() {
    MeshBuilder mb;
    const Vec3 shirt{1.0f, 1.0f, 1.0f};
    const Vec3 bareSkin{0.94f, 0.78f, 0.66f}; // Warm bare forearm & hand skin tint

    // Smooth 18-segment anatomical lofted torso from hip hem (0.90) to collar (1.49)
    std::vector<MeshBuilder::LoftRing> torso = {
        {{0.0f, 0.895f,  0.000f}, 0.165f, 0.110f, shirt * 0.90f, 0.78f, dualBone(0, 0.68f, 1, 0.32f), 1.00f, 1.02f},
        {{0.0f, 0.965f,  0.002f}, 0.158f, 0.106f, shirt * 0.94f, 0.84f, dualBone(0, 0.28f, 1, 0.72f), 1.02f, 1.00f},
        {{0.0f, 1.070f,  0.004f}, 0.164f, 0.112f, shirt * 0.97f, 0.90f, singleBone(1), 1.06f, 1.00f},
        {{0.0f, 1.195f,  0.006f}, 0.184f, 0.124f, shirt,         0.95f, singleBone(1), 1.12f, 1.04f}, // Ribcage / chest swell
        {{0.0f, 1.320f,  0.004f}, 0.210f, 0.126f, shirt * 1.02f, 0.98f, singleBone(1), 1.14f, 1.06f}, // Pectorals / upper back
        {{0.0f, 1.405f,  0.000f}, 0.218f, 0.112f, shirt * 1.02f, 1.00f, singleBone(1), 1.06f, 1.04f}, // Deltoid shoulder line
        {{0.0f, 1.455f, -0.002f}, 0.145f, 0.088f, shirt * 0.98f, 0.98f, dualBone(1, 0.85f, 2, 0.15f)}, // Trapezius slope
        {{0.0f, 1.488f,  0.000f}, 0.076f, 0.074f, shirt * 0.90f, 0.94f, dualBone(1, 0.72f, 2, 0.28f)}  // Shirt crew collar rim
    };
    mb.addOrganicLoft(torso, 18, true, true, 2.0f);

    // Smooth short-sleeve arms with bare forearms & hands
    addSmoothHumanArm(mb, -1.0f, 3, 4, shirt, bareSkin, bareSkin, true, 1.0f);
    addSmoothHumanArm(mb,  1.0f, 5, 6, shirt, bareSkin, bareSkin, true, 1.0f);
    return std::move(mb.data);
}

// 7f. CharTorsoJacket: Broader Tailored Jacket/Hoodie with Collar, Lapels, Pockets & Full Sleeves
MeshData buildCharTorsoJacket() {
    MeshBuilder mb;
    const Vec3 jacket{1.0f, 1.0f, 1.0f};
    const Vec3 lapelCol{0.86f, 0.87f, 0.90f};
    const Vec3 innerShirt{0.82f, 0.84f, 0.88f};
    const Vec3 handSkin{0.94f, 0.78f, 0.66f};

    // Slightly broader structured jacket silhouette
    std::vector<MeshBuilder::LoftRing> torso = {
        {{0.0f, 0.865f,  0.000f}, 0.184f, 0.124f, jacket * 0.88f, 0.76f, dualBone(0, 0.65f, 1, 0.35f), 1.02f, 1.02f},
        {{0.0f, 0.955f,  0.002f}, 0.178f, 0.122f, jacket * 0.93f, 0.84f, dualBone(0, 0.25f, 1, 0.75f), 1.04f, 1.02f},
        {{0.0f, 1.080f,  0.004f}, 0.184f, 0.128f, jacket * 0.97f, 0.90f, singleBone(1), 1.08f, 1.02f},
        {{0.0f, 1.220f,  0.006f}, 0.204f, 0.136f, jacket,         0.96f, singleBone(1), 1.12f, 1.05f},
        {{0.0f, 1.350f,  0.004f}, 0.228f, 0.134f, jacket * 1.02f, 0.99f, singleBone(1), 1.12f, 1.06f},
        {{0.0f, 1.420f,  0.000f}, 0.232f, 0.118f, jacket * 1.02f, 1.00f, singleBone(1), 1.06f, 1.04f},
        {{0.0f, 1.468f, -0.002f}, 0.152f, 0.094f, jacket * 0.96f, 0.98f, dualBone(1, 0.85f, 2, 0.15f)},
        {{0.0f, 1.505f, -0.004f}, 0.088f, 0.084f, lapelCol,       0.95f, dualBone(1, 0.72f, 2, 0.28f)}  // Raised jacket collar
    };
    mb.addOrganicLoft(torso, 18, true, true, 2.0f);

    // Sculpted V-neck inner shirt panel + left/right notched jacket lapels + front hip pocket flaps
    mb.addQuad({-0.048f, 1.26f, 0.146f}, {0.048f, 1.26f, 0.146f},
               { 0.068f, 1.47f, 0.104f}, {-0.068f, 1.47f, 0.104f},
               {0,0}, {1,0}, {1,1}, {0,1}, innerShirt, 0.88f, 0.88f, 0.98f, 0.98f, {0,0.2f,1}, singleBone(1));
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.032f, 1.23f, 0.148f}, {sx * 0.088f, 1.465f, 0.106f},
                       0.022f, 0.028f, 8, lapelCol, true, true, 0.90f, 1.0f, 1.0f, singleBone(1), singleBone(1));
        mb.addBox({sx * 0.115f - 0.042f, 0.96f, 0.118f}, {sx * 0.115f + 0.042f, 1.02f, 0.142f},
                  lapelCol * 0.94f, 0.2f, 0.2f, 0.82f, 0.94f, true, singleBone(1));
    }

    // Full-length tailored jacket sleeves down to wrist + sculpted hands
    addSmoothHumanArm(mb, -1.0f, 3, 4, jacket, jacket * 0.98f, handSkin, false, 1.12f);
    addSmoothHumanArm(mb,  1.0f, 5, 6, jacket, jacket * 0.98f, handSkin, false, 1.12f);
    return std::move(mb.data);
}

// 7g. CharLegsPants: Contoured Pelvis/Hips, Belt, Sculpted Thighs, Smooth Knees, Calves & Rounded Shoes (Y=0)
MeshData buildCharLegsPants() {
    MeshBuilder mb;
    const Vec3 pants{1.0f, 1.0f, 1.0f};
    const Vec3 beltDark{0.26f, 0.24f, 0.22f};
    const Vec3 shoeUpper{0.28f, 0.28f, 0.31f};
    const Vec3 shoeSole{0.78f, 0.78f, 0.80f};

    // Contoured pelvis/hips & waist belt (bone 0)
    std::vector<MeshBuilder::LoftRing> pelvis = {
        {{0.0f, 0.805f, -0.004f}, 0.174f, 0.114f, pants * 0.92f, 0.78f, singleBone(0), 1.00f, 1.12f},
        {{0.0f, 0.875f, -0.002f}, 0.184f, 0.120f, pants * 0.96f, 0.86f, singleBone(0), 1.02f, 1.14f},
        {{0.0f, 0.945f,  0.000f}, 0.172f, 0.112f, pants,         0.92f, singleBone(0), 1.02f, 1.06f},
        {{0.0f, 0.968f,  0.000f}, 0.176f, 0.116f, beltDark,      0.92f, singleBone(0)},
        {{0.0f, 1.005f,  0.000f}, 0.174f, 0.114f, beltDark,      0.94f, singleBone(0)}
    };
    mb.addOrganicLoft(pelvis, 18, true, true, 1.2f);

    // Smooth sculpted Left (x=-0.105, bones 7/8) & Right (x=+0.105, bones 9/10) legs & rounded sneakers!
    struct LegSpec { float x; int thighBone; int calfBone; };
    const LegSpec legs[2] = {
        {-0.105f, 7, 8},
        { 0.105f, 9, 10}
    };

    for (const auto& leg : legs) {
        std::vector<MeshBuilder::LoftRing> limb = {
            // Ankle trouser hem cuff at y = 0.095
            {{leg.x, 0.092f, 0.004f}, 0.056f, 0.060f, pants * 0.86f, 0.70f, singleBone(leg.calfBone)},
            {{leg.x, 0.150f, 0.002f}, 0.056f, 0.060f, pants * 0.90f, 0.76f, singleBone(leg.calfBone)},
            // Sculpted calf gastrocnemius swell at y = 0.33
            {{leg.x, 0.275f, -0.004f}, 0.066f, 0.070f, pants * 0.94f, 0.82f, singleBone(leg.calfBone), 0.96f, 1.12f},
            {{leg.x, 0.375f, -0.002f}, 0.068f, 0.072f, pants * 0.96f, 0.86f, singleBone(leg.calfBone), 0.98f, 1.08f},
            // Smooth knee dual-bone articulation around y = 0.48!
            {{leg.x, 0.455f,  0.004f}, 0.068f, 0.072f, pants * 0.98f, 0.88f, dualBone(leg.calfBone, 0.72f, leg.thighBone, 0.28f), 1.06f, 0.96f},
            {{leg.x, 0.505f,  0.004f}, 0.071f, 0.075f, pants * 0.98f, 0.90f, dualBone(leg.calfBone, 0.28f, leg.thighBone, 0.72f), 1.06f, 0.98f},
            // Muscular tapered thigh (quadriceps + hamstring contour)
            {{leg.x, 0.650f,  0.002f}, 0.084f, 0.088f, pants,         0.92f, singleBone(leg.thighBone), 1.08f, 1.04f},
            {{leg.x, 0.790f,  0.000f}, 0.094f, 0.098f, pants,         0.92f, singleBone(leg.thighBone), 1.05f, 1.08f},
            // Smooth hip joint blend into pelvis around y = 0.88..0.92
            {{leg.x, 0.865f,  0.000f}, 0.094f, 0.100f, pants * 0.98f, 0.90f, dualBone(leg.thighBone, 0.65f, 0, 0.35f)},
            {{leg.x, 0.920f,  0.000f}, 0.086f, 0.094f, pants * 0.96f, 0.88f, dualBone(leg.thighBone, 0.25f, 0, 0.75f)}
        };
        mb.addOrganicLoft(limb, 16, true, true, 2.5f);

        // Rounded sculpted modern sneaker / dress shoe grounded cleanly at Y = 0.00..0.11!
        Vec4 footBone = singleBone(leg.calfBone);
        // Rubber midsole base grounded at Y = 0.00..0.032
        mb.addEllipsoid({leg.x, 0.018f, 0.042f}, {0.060f, 0.018f, 0.132f}, 6, 12, shoeSole, 0.0f, 1, 0.66f, 0.88f, footBone);
        // Contoured sneaker upper + heel counter + rounded toe box
        mb.addEllipsoid({leg.x, 0.056f, 0.036f}, {0.056f, 0.042f, 0.124f}, 8, 14, shoeUpper, 0.0f, 2, 0.72f, 0.94f, footBone);
        mb.addEllipsoid({leg.x, 0.072f, -0.025f}, {0.052f, 0.042f, 0.064f}, 6, 10, shoeUpper * 0.96f, 0.0f, 3, 0.74f, 0.94f, footBone);
    }

    return std::move(mb.data);
}

// ============================================================================
// 8. WeaponRifle & WaterGrid
// ============================================================================
MeshData buildWeaponRifle() {
    MeshBuilder mb;
    const Vec3 gunMetal{0.24f, 0.25f, 0.28f};
    const Vec3 polymerCol{0.15f, 0.16f, 0.18f};
    const Vec3 railSteel{0.34f, 0.36f, 0.40f};

    mb.addBox({-0.024f, -0.055f, -0.26f}, {0.024f, 0.032f, -0.04f}, polymerCol, 0.4f, 0.2f, 0.78f, 0.96f, true);
    mb.addBox({-0.028f, -0.035f, -0.04f}, {0.028f, 0.055f,  0.22f}, gunMetal, 0.5f, 0.3f, 0.80f, 0.98f, true);
    mb.addCylinder({0.0f, -0.03f, -0.01f}, {0.0f, -0.13f, -0.045f}, 0.020f, 0.022f, 8, polymerCol, true, true, 0.74f, 0.90f);
    mb.addBox({-0.017f, -0.175f, 0.075f}, {0.017f, -0.032f, 0.145f}, polymerCol * 1.15f, 0.2f, 0.4f, 0.72f, 0.90f, true);
    mb.addBox({-0.025f, -0.022f, 0.22f}, {0.025f, 0.048f, 0.46f}, railSteel, 0.5f, 0.2f, 0.82f, 0.98f, true);
    mb.addCylinder({0.0f, 0.014f, 0.45f}, {0.0f, 0.014f, 0.60f}, 0.011f, 0.010f, 10, gunMetal * 1.15f, false, true, 0.86f, 1.0f);
    mb.addCylinder({0.0f, 0.014f, 0.58f}, {0.0f, 0.014f, 0.64f}, 0.015f, 0.015f, 10, polymerCol, true, true, 0.88f, 1.0f);
    mb.addBox({-0.020f, 0.055f, 0.03f}, {0.020f, 0.105f, 0.13f}, polymerCol, 0.2f, 0.2f, 0.88f, 1.0f, true);
    mb.addBox({-0.008f, 0.048f, 0.42f}, {0.008f, 0.095f, 0.45f}, railSteel, 0.1f, 0.1f, 0.90f, 1.0f, false);
    return std::move(mb.data);
}

MeshData buildWaterGrid() {
    // High-density 256x256 Screen-Space Projected Grid mesh (normalized UV in [0..1]^2)!
    // Projected onto the ocean plane in water.vert via Claes Johanson's Projected Grid Concept,
    // delivering ~10cm triangle detail near the camera/boats while stretching cleanly to the 1750m horizon!
    MeshData mesh;
    constexpr uint32_t CELLS = 256;
    constexpr uint32_t VERTS_PER_SIDE = CELLS + 1;

    mesh.vertices.reserve(size_t(VERTS_PER_SIDE) * VERTS_PER_SIDE);
    mesh.indices.reserve(size_t(CELLS) * CELLS * 6);

    for (uint32_t gz = 0; gz < VERTS_PER_SIDE; ++gz) {
        float v = float(gz) / float(CELLS);
        for (uint32_t gx = 0; gx < VERTS_PER_SIDE; ++gx) {
            float u = float(gx) / float(CELLS);

            Vertex vert;
            vert.pos      = Vec3(u * 2.0f - 1.0f, 0.0f, v * 2.0f - 1.0f);
            vert.normal   = Vec3(0.0f, 1.0f, 0.0f);
            vert.tangent  = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
            vert.uv       = Vec2(u, v);
            vert.color    = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
            vert.boneData = rigidBone();
            mesh.vertices.push_back(vert);
        }
    }

    for (uint32_t gz = 0; gz < CELLS; ++gz) {
        for (uint32_t gx = 0; gx < CELLS; ++gx) {
            uint32_t i0 = gz * VERTS_PER_SIDE + gx;
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + VERTS_PER_SIDE;
            uint32_t i3 = i2 + 1;

            mesh.indices.push_back(i0);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i1);

            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i3);
        }
    }

    return mesh;
}

// ============================================================================
// 11. CDLOD Quadtree Terrain Patch (32x32 unit grid + 4-edge downward skirts)
//     At LOD 7 (12.5m patch), 32x32 quads = 0.390625m/quad (exact 1:1 with 4096^2 heightmap!)
//     inColor.a == 0.0 -> surface vertex, inColor.a == 1.0 -> downward skirt vertex
// ============================================================================
MeshData buildTerrainPatch() {
    MeshData mesh;
    constexpr uint32_t CELLS = 32;
    constexpr uint32_t V = CELLS + 1; // 33
    mesh.vertices.reserve(V * V + 4 * V);
    mesh.indices.reserve(CELLS * CELLS * 6 + 4 * CELLS * 6);

    auto pushVert = [&](float u, float v, float skirtFlag) -> uint32_t {
        uint32_t idx = static_cast<uint32_t>(mesh.vertices.size());
        Vertex vert;
        vert.pos      = Vec3(u, 0.0f, v);
        vert.normal   = Vec3(0.0f, 1.0f, 0.0f);
        vert.tangent  = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
        vert.uv       = Vec2(u, v);
        vert.color    = Vec4(1.0f, 1.0f, 1.0f, skirtFlag);
        vert.boneData = rigidBone();
        mesh.vertices.push_back(vert);
        return idx;
    };

    // Main 17x17 surface grid (0..288)
    for (uint32_t gz = 0; gz < V; ++gz) {
        float v = float(gz) / float(CELLS);
        for (uint32_t gx = 0; gx < V; ++gx) {
            float u = float(gx) / float(CELLS);
            pushVert(u, v, 0.0f);
        }
    }

    // Surface triangles (CCW +Y up)
    for (uint32_t gz = 0; gz < CELLS; ++gz) {
        for (uint32_t gx = 0; gx < CELLS; ++gx) {
            uint32_t i0 = gz * V + gx;
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + V;
            uint32_t i3 = i2 + 1;
            mesh.indices.push_back(i0);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i3);
        }
    }

    // Helper: add outward-facing downward skirt along an edge sequence of top vertex indices
    auto addEdgeSkirt = [&](const std::vector<uint32_t>& topEdge) {
        std::vector<uint32_t> botEdge;
        botEdge.reserve(topEdge.size());
        for (uint32_t ti : topEdge) {
            const Vertex& tv = mesh.vertices[ti];
            botEdge.push_back(pushVert(tv.uv.x, tv.uv.y, 1.0f));
        }
        for (size_t k = 0; k + 1 < topEdge.size(); ++k) {
            uint32_t t0 = topEdge[k];
            uint32_t t1 = topEdge[k + 1];
            uint32_t b0 = botEdge[k];
            uint32_t b1 = botEdge[k + 1];
            mesh.indices.push_back(t0);
            mesh.indices.push_back(t1);
            mesh.indices.push_back(b0);
            mesh.indices.push_back(t1);
            mesh.indices.push_back(b1);
            mesh.indices.push_back(b0);
        }
    };

    // North (z=0, x: 0->16), East (x=16, z: 0->16), South (z=16, x: 16->0), West (x=0, z: 16->0)
    std::vector<uint32_t> eN(V), eE(V), eS(V), eW(V);
    for (uint32_t k = 0; k < V; ++k) {
        eN[k] = k;
        eE[k] = k * V + CELLS;
        eS[k] = CELLS * V + (CELLS - k);
        eW[k] = (CELLS - k) * V;
    }
    addEdgeSkirt(eN);
    addEdgeSkirt(eE);
    addEdgeSkirt(eS);
    addEdgeSkirt(eW);

    return mesh;
}

// ============================================================================
// 11b. Military & Destruction Meshes:
//      WeaponRocketLauncher, TankHull, TankTurret, FighterJet, Missile, RubbleChunk
// ============================================================================
MeshData buildWeaponRocketLauncher() {
    MeshBuilder mb;
    const Vec3 oliveTube{0.28f, 0.34f, 0.22f};
    const Vec3 darkSteel{0.16f, 0.17f, 0.19f};
    const Vec3 warheadOlive{0.34f, 0.39f, 0.24f};
    const Vec3 brassBand{0.82f, 0.66f, 0.22f};

    // Main cylindrical launch tube along +Z
    mb.addCylinder({0.0f, 0.04f, -0.54f}, {0.0f, 0.04f, 0.56f}, 0.056f, 0.056f, 14, oliveTube, false, false, 0.80f, 0.96f);
    // Flared rear exhaust venturi cone
    mb.addCylinder({0.0f, 0.04f, -0.68f}, {0.0f, 0.04f, -0.54f}, 0.088f, 0.056f, 14, darkSteel, true, false, 0.72f, 0.90f);
    // Front reinforced muzzle collar + yellow hazard band
    mb.addCylinder({0.0f, 0.04f, 0.50f}, {0.0f, 0.04f, 0.59f}, 0.066f, 0.066f, 14, darkSteel, true, true, 0.82f, 0.96f);
    mb.addCylinder({0.0f, 0.04f, 0.36f}, {0.0f, 0.04f, 0.44f}, 0.059f, 0.059f, 14, brassBand, false, false, 0.90f, 1.0f);
    // Protruding RPG/AT warhead nosecone
    mb.addCylinder({0.0f, 0.04f, 0.59f}, {0.0f, 0.04f, 0.68f}, 0.052f, 0.072f, 12, warheadOlive, false, false, 0.86f, 0.98f);
    mb.addCylinder({0.0f, 0.04f, 0.68f}, {0.0f, 0.04f, 0.82f}, 0.072f, 0.012f, 12, warheadOlive * 0.92f, false, true, 0.88f, 1.0f);
    // Pistol grip, trigger guard, shoulder rest & side optical sight
    mb.addBox({-0.022f, -0.10f, 0.04f}, {0.022f, -0.01f, 0.11f}, darkSteel, 0.5f, 0.5f, 0.72f, 0.92f, true);
    mb.addBox({-0.020f, -0.09f, 0.24f}, {0.020f, -0.01f, 0.30f}, darkSteel, 0.5f, 0.5f, 0.72f, 0.92f, true);
    mb.addBox({-0.038f, -0.03f, -0.22f}, {0.038f, 0.00f, -0.04f}, darkSteel, 0.4f, 0.4f, 0.72f, 0.90f, true);
    mb.addBox({0.055f, 0.055f, 0.06f}, {0.105f, 0.115f, 0.24f}, darkSteel * 1.15f, 0.4f, 0.4f, 0.82f, 0.96f, true);
    return std::move(mb.data);
}

MeshData buildTankHull() {
    MeshBuilder mb;
    const Vec3 armorOlive{0.34f, 0.38f, 0.28f};
    const Vec3 armorDark{0.25f, 0.28f, 0.21f};
    const Vec3 trackDark{0.11f, 0.12f, 0.13f};
    const Vec3 wheelSteel{0.24f, 0.26f, 0.22f};
    const Vec3 headlightCol{0.95f, 0.94f, 0.82f};

    // Main central armored hull tub (y = 0.42..1.56, x = -1.22..+1.22, z = -3.35..+2.85)
    mb.addBox({-1.22f, 0.42f, -3.35f}, {1.22f, 1.56f, 2.75f}, armorOlive, 1.2f, 1.0f, 0.72f, 0.98f, true);

    // Sloped composite front glacis wedge (+Z nose from z=2.75 to z=3.75)
    Vec3 fbl{-1.22f, 0.48f, 3.68f}, fbr{1.22f, 0.48f, 3.68f};
    Vec3 ftl{-1.22f, 0.92f, 3.76f}, ftr{1.22f, 0.92f, 3.76f};
    Vec3 btl{-1.22f, 1.56f, 2.75f}, btr{1.22f, 1.56f, 2.75f};
    Vec3 bbl{-1.22f, 0.42f, 2.75f}, bbr{1.22f, 0.42f, 2.75f};
    mb.addQuad(ftl, ftr, btr, btl, {0,0}, {1,0}, {1,1}, {0,1}, armorOlive * 1.05f, 0.88f, 0.88f, 0.98f, 0.98f);
    mb.addQuad(fbl, fbr, ftr, ftl, {0,0}, {1,0}, {1,0.5f}, {0,0.5f}, armorDark, 0.74f, 0.74f, 0.86f, 0.86f, {0,0,1});
    mb.addQuad(bbl, bbr, fbr, fbl, {0,0}, {1,0}, {1,1}, {0,1}, armorDark * 0.85f, 0.65f, 0.65f, 0.70f, 0.70f, {0,-1,0});
    mb.addQuad(bbl, fbl, ftl, btl, {0,0}, {1,0}, {1,1}, {0,1}, armorOlive * 0.92f, 0.74f, 0.74f, 0.92f, 0.92f, {-1,0,0});
    mb.addQuad(fbr, bbr, btr, ftr, {0,0}, {1,0}, {1,1}, {0,1}, armorOlive * 0.92f, 0.74f, 0.74f, 0.92f, 0.92f, {1,0,0});

    // Twin armored track sponsons, reactive side skirts & 7 road wheels per side (grounded at y = 0.0!)
    for (float sx : {-1.0f, 1.0f}) {
        float xIn  = sx * 1.22f;
        float xMid = sx * 1.54f;
        float xOut = sx * 1.86f;
        // Upper armored reactive side-skirt panel
        mb.addBox({std::min(xIn, xOut), 0.72f, -3.55f}, {std::max(xIn, xOut), 1.48f, 3.45f},
                  armorDark, 0.6f, 2.0f, 0.76f, 0.96f, true);
        // Track belt run (bottom & top treads + angled front/rear runs)
        mb.addBox({xMid - 0.28f, 0.00f, -3.15f}, {xMid + 0.28f, 0.14f, 3.15f}, trackDark, 0.4f, 4.0f, 0.56f, 0.72f, true);
        mb.addBox({xMid - 0.28f, 0.72f, -3.35f}, {xMid + 0.28f, 0.84f, 3.35f}, trackDark, 0.4f, 4.0f, 0.68f, 0.80f, true);
        mb.addBox({xMid - 0.28f, 0.14f, -3.45f}, {xMid + 0.28f, 0.78f, -3.05f}, trackDark, 0.4f, 0.5f, 0.60f, 0.76f, true);
        mb.addBox({xMid - 0.28f, 0.14f,  3.05f}, {xMid + 0.28f, 0.78f,  3.45f}, trackDark, 0.4f, 0.5f, 0.60f, 0.76f, true);
        // 7 armored road wheels + sprockets along X
        for (int w = 0; w < 7; ++w) {
            float wz = lerpf(-2.75f, 2.75f, float(w) / 6.0f);
            mb.addCylinder({xMid - 0.29f, 0.42f, wz}, {xMid + 0.29f, 0.42f, wz}, 0.34f, 0.34f, 12, wheelSteel, true, true, 0.68f, 0.88f);
            mb.addCylinder({xMid - 0.31f, 0.42f, wz}, {xMid + 0.31f, 0.42f, wz}, 0.14f, 0.14f, 10, trackDark * 1.4f, true, true, 0.78f, 0.94f);
        }
        // Armored front headlight pods
        mb.addBox({sx * 1.32f - 0.16f, 1.32f, 3.32f}, {sx * 1.32f + 0.16f, 1.56f, 3.54f}, armorDark, 0.2f, 0.2f, 0.82f, 0.96f, true);
        mb.addBox({sx * 1.32f - 0.11f, 1.38f, 3.53f}, {sx * 1.32f + 0.11f, 1.51f, 3.58f}, headlightCol, 0.2f, 0.2f, 0.95f, 1.0f, true);
    }

    // Rear engine louvers & exhaust grille + central turret ring collar (y = 1.56..1.66)
    mb.addBox({-1.08f, 1.56f, -3.22f}, {1.08f, 1.66f, -1.65f}, trackDark * 1.5f, 1.2f, 0.8f, 0.76f, 0.92f, false);
    mb.addBox({-1.15f, 0.72f, -3.45f}, {1.15f, 1.42f, -3.33f}, trackDark * 1.3f, 1.2f, 0.5f, 0.66f, 0.84f, false);
    mb.addCylinder({0.0f, 1.54f, 0.10f}, {0.0f, 1.68f, 0.10f}, 1.15f, 1.12f, 16, armorDark, false, true, 0.80f, 0.96f);
    return std::move(mb.data);
}

MeshData buildTankTurret() {
    MeshBuilder mb;
    const Vec3 armorOlive{0.36f, 0.40f, 0.30f};
    const Vec3 armorDark{0.26f, 0.29f, 0.22f};
    const Vec3 barrelSteel{0.22f, 0.25f, 0.20f};
    const Vec3 darkMetal{0.14f, 0.15f, 0.16f};

    // Pivot (0,0,0) sits cleanly atop TankHull turret ring (y = 1.65m in world space)
    // Main angular composite turret body (z = -2.35 .. +1.55)
    mb.addFrustum(0.0f, -0.35f, 0.00f, 0.86f, 1.48f, 1.95f, 1.22f, 1.65f, armorOlive, 1.0f, 0.6f, 0.82f, 0.98f, true, true);
    // Forward sloped wedge armor cheeks (+Z)
    mb.addFrustum(0.0f, 1.35f, 0.02f, 0.82f, 1.34f, 0.48f, 1.06f, 0.36f, armorOlive * 1.04f, 0.8f, 0.5f, 0.84f, 0.98f, true, true);
    // Rear turret bustle storage rack
    mb.addBox({-1.18f, 0.22f, -2.75f}, {1.18f, 0.78f, -2.18f}, armorDark, 0.8f, 0.4f, 0.78f, 0.96f, true);

    // Heavy armored gun mantlet + 120mm smoothbore main cannon barrel (z = +1.45 -> +6.05)
    mb.addBox({-0.42f, 0.16f, 1.42f}, {0.42f, 0.72f, 2.02f}, armorDark, 0.4f, 0.4f, 0.80f, 0.96f, true);
    mb.addCylinder({0.0f, 0.44f, 1.85f}, {0.0f, 0.44f, 6.05f}, 0.145f, 0.115f, 14, barrelSteel, false, true, 0.86f, 1.0f);
    // Mid-barrel cylindrical bore evacuator (fume extractor) + muzzle reference collar
    mb.addCylinder({0.0f, 0.44f, 3.15f}, {0.0f, 0.44f, 4.05f}, 0.205f, 0.195f, 14, armorOlive * 0.95f, true, true, 0.88f, 1.0f);
    mb.addCylinder({0.0f, 0.44f, 5.88f}, {0.0f, 0.44f, 6.08f}, 0.145f, 0.145f, 14, darkMetal, true, true, 0.84f, 0.98f);

    // Commander cupola, roof optic, pintle MG & twin smoke dischargers
    mb.addCylinder({0.58f, 0.84f, -0.35f}, {0.58f, 1.12f, -0.35f}, 0.42f, 0.38f, 12, armorDark, false, true, 0.86f, 0.98f);
    mb.addCylinder({-0.55f, 0.84f, -0.25f}, {-0.55f, 1.02f, -0.25f}, 0.34f, 0.32f, 12, armorDark, false, true, 0.86f, 0.98f);
    mb.addBox({0.46f, 1.12f, -0.45f}, {0.68f, 1.32f, 0.38f}, darkMetal, 0.3f, 0.3f, 0.82f, 0.98f, true);
    mb.addCylinder({0.57f, 1.24f, 0.38f}, {0.57f, 1.24f, 1.15f}, 0.032f, 0.025f, 8, darkMetal, false, true, 0.86f, 0.98f);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 1.28f - 0.10f, 0.42f, 0.72f}, {sx * 1.28f + 0.10f, 0.68f, 1.12f}, darkMetal, 0.2f, 0.2f, 0.80f, 0.96f, true);
        // Whip radio antennas
        mb.addCylinder({sx * 0.95f, 0.84f, -1.75f}, {sx * 1.02f, 2.75f, -1.85f}, 0.018f, 0.008f, 6, darkMetal, false, true, 0.88f, 1.0f);
    }
    return std::move(mb.data);
}

MeshData buildFighterJet() {
    MeshBuilder mb;
    const Vec3 stealthGrey{0.46f, 0.49f, 0.54f};
    const Vec3 stealthDark{0.28f, 0.31f, 0.36f};
    const Vec3 canopyGlass{0.10f, 0.18f, 0.26f};
    const Vec3 nozzleMetal{0.18f, 0.19f, 0.22f};
    const Vec3 missileWhite{0.88f, 0.90f, 0.92f};
    const Vec3 missileRed{0.82f, 0.18f, 0.14f};
    const Vec3 tireBlack{0.10f, 0.10f, 0.11f};

    // Jet faces +Z, total length ~16.4m, wingspan ~12.6m, tricycle gear grounded at y = 0.0!
    // 1. Sleek central fuselage spine & chined radome nosecone
    mb.addBox({-1.15f, 1.10f, -5.80f}, {1.15f, 2.10f, 2.40f}, stealthGrey, 1.0f, 2.0f, 0.78f, 0.98f, true);
    // Tapered stealth forward fuselage (z = 2.40 -> 5.60) & sharp nosecone (z = 5.60 -> 8.35)
    mb.addCylinder({0.0f, 1.56f, 2.40f}, {0.0f, 1.52f, 5.70f}, 1.02f, 0.56f, 12, stealthGrey * 1.03f, false, false, 0.84f, 0.98f);
    mb.addCylinder({0.0f, 1.52f, 5.70f}, {0.0f, 1.48f, 8.35f}, 0.56f, 0.03f, 12, stealthDark, false, true, 0.86f, 1.0f);

    // 2. Glossy teardrop bubble cockpit canopy
    mb.addCylinder({0.0f, 2.04f, 1.25f}, {0.0f, 2.20f, 3.25f}, 0.64f, 0.54f, 12, canopyGlass, true, false, 0.90f, 1.0f);
    mb.addCylinder({0.0f, 2.20f, 3.25f}, {0.0f, 1.88f, 4.95f}, 0.54f, 0.12f, 12, canopyGlass, false, true, 0.90f, 1.0f);

    // 3. Twin rectangular side air intakes + engine nacelles + twin exhaust nozzles
    for (float sx : {-1.0f, 1.0f}) {
        float ix = sx * 1.26f;
        mb.addBox({ix - 0.36f, 1.15f, -5.60f}, {ix + 0.36f, 1.98f, 2.35f}, stealthDark * 1.15f, 0.6f, 1.6f, 0.74f, 0.96f, true);
        // Afterburner exhaust nozzle cones (z = -5.75 -> -7.15)
        mb.addCylinder({sx * 0.66f, 1.56f, -5.75f}, {sx * 0.66f, 1.56f, -7.15f}, 0.56f, 0.42f, 14, nozzleMetal, false, true, 0.76f, 0.92f);

        // 4. Swept trapezoidal stealth delta main wings (x = +/-1.45 -> +/-6.35)
        Vec3 rLE{sx * 1.45f, 1.54f,  1.40f};
        Vec3 rTE{sx * 1.45f, 1.52f, -3.55f};
        Vec3 tLE{sx * 6.35f, 1.42f, -2.10f};
        Vec3 tTE{sx * 6.35f, 1.42f, -3.75f};
        Vec3 th{0.0f, 0.14f, 0.0f};
        // Top & bottom wing skins + leading/trailing/tip edges
        mb.addQuad(rLE + th, tLE + th, tTE + th, rTE + th, {0,0}, {1,0}, {1,1}, {0,1}, stealthGrey, 0.92f, 0.96f, 0.96f, 0.92f, {0,1,0});
        mb.addQuad(rTE - th, tTE - th, tLE - th, rLE - th, {0,0}, {1,0}, {1,1}, {0,1}, stealthDark, 0.74f, 0.78f, 0.78f, 0.74f, {0,-1,0});
        mb.addQuad(rLE - th, tLE - th, tLE + th, rLE + th, {0,0}, {1,0}, {1,0.2f}, {0,0.2f}, stealthDark * 1.1f, 0.80f, 0.84f, 0.92f, 0.90f);
        mb.addQuad(tTE - th, rTE - th, rTE + th, tTE + th, {0,0}, {1,0}, {1,0.2f}, {0,0.2f}, stealthDark, 0.78f, 0.78f, 0.88f, 0.88f);
        mb.addQuad(tLE - th, tTE - th, tTE + th, tLE + th, {0,0}, {1,0}, {1,0.2f}, {0,0.2f}, stealthGrey * 0.9f, 0.84f, 0.84f, 0.92f, 0.92f, {sx, 0, 0});

        // 5. Twin underwing missile pylons + visible slung AGM missiles (2 per wing!)
        for (float mx : {2.95f, 4.45f}) {
            float wx = sx * mx;
            float mz = (mx < 3.5f) ? -1.25f : -2.15f;
            mb.addBox({wx - 0.06f, 1.08f, mz - 0.75f}, {wx + 0.06f, 1.42f, mz + 0.65f}, stealthDark, 0.2f, 0.5f, 0.78f, 0.92f, true);
            mb.addCylinder({wx, 0.98f, mz - 1.05f}, {wx, 0.98f, mz + 0.95f}, 0.085f, 0.085f, 8, missileWhite, true, false, 0.84f, 0.98f);
            mb.addCylinder({wx, 0.98f, mz + 0.95f}, {wx, 0.98f, mz + 1.32f}, 0.085f, 0.012f, 8, missileRed, false, true, 0.88f, 1.0f);
        }

        // 6. Canted twin stealth vertical tail fins
        Vec3 vBaseF{sx * 1.12f, 1.98f, -3.55f};
        Vec3 vBaseR{sx * 1.12f, 1.96f, -6.15f};
        Vec3 vTopF {sx * 2.02f, 4.05f, -5.05f};
        Vec3 vTopR {sx * 2.02f, 3.98f, -6.45f};
        Vec3 vTh{sx * 0.08f, 0.0f, 0.0f};
        mb.addQuad(vBaseF + vTh, vBaseR + vTh, vTopR + vTh, vTopF + vTh, {0,0}, {1,0}, {1,1}, {0,1}, stealthGrey * 0.96f, 0.86f, 0.86f, 0.98f, 0.98f);
        mb.addQuad(vBaseR - vTh, vBaseF - vTh, vTopF - vTh, vTopR - vTh, {0,0}, {1,0}, {1,1}, {0,1}, stealthGrey * 0.92f, 0.86f, 0.86f, 0.98f, 0.98f);

        // 7. Swept rear horizontal stabilators
        Vec3 hRF{sx * 1.25f, 1.50f, -4.35f};
        Vec3 hRR{sx * 1.25f, 1.50f, -6.55f};
        Vec3 hTF{sx * 3.65f, 1.44f, -5.55f};
        Vec3 hTR{sx * 3.65f, 1.44f, -6.75f};
        Vec3 hTh{0.0f, 0.07f, 0.0f};
        mb.addQuad(hRF + hTh, hTF + hTh, hTR + hTh, hRR + hTh, {0,0}, {1,0}, {1,1}, {0,1}, stealthGrey * 0.94f, 0.90f, 0.94f, 0.94f, 0.90f, {0,1,0});
        mb.addQuad(hRR - hTh, hTR - hTh, hTF - hTh, hRF - hTh, {0,0}, {1,0}, {1,1}, {0,1}, stealthDark, 0.74f, 0.78f, 0.78f, 0.74f, {0,-1,0});

        // 8. Rear landing gear strut & wheel touching y = 0.0
        mb.addCylinder({sx * 1.38f, 0.36f, -1.65f}, {sx * 1.38f, 1.18f, -1.65f}, 0.07f, 0.08f, 8, stealthDark, false, false, 0.72f, 0.88f);
        mb.addCylinder({sx * 1.38f - 0.14f, 0.34f, -1.65f}, {sx * 1.38f + 0.14f, 0.34f, -1.65f}, 0.34f, 0.34f, 12, tireBlack, true, true, 0.65f, 0.85f);
    }

    // Front nose landing gear strut & wheel touching y = 0.0
    mb.addCylinder({0.0f, 0.28f, 4.35f}, {0.0f, 1.14f, 4.35f}, 0.065f, 0.075f, 8, stealthDark, false, false, 0.72f, 0.88f);
    mb.addCylinder({-0.12f, 0.28f, 4.35f}, {0.12f, 0.28f, 4.35f}, 0.28f, 0.28f, 12, tireBlack, true, true, 0.65f, 0.85f);
    return std::move(mb.data);
}

MeshData buildMissile() {
    MeshBuilder mb;
    const Vec3 bodyWhite{0.90f, 0.91f, 0.93f};
    const Vec3 noseDark{0.20f, 0.22f, 0.26f};
    const Vec3 finRed{0.86f, 0.18f, 0.12f};
    const Vec3 tailGlow{1.00f, 0.78f, 0.22f};

    mb.addCylinder({0.0f, 0.0f, -0.95f}, {0.0f, 0.0f, 0.65f}, 0.11f, 0.11f, 10, bodyWhite, false, false, 0.86f, 1.0f);
    mb.addCylinder({0.0f, 0.0f,  0.65f}, {0.0f, 0.0f, 1.15f}, 0.11f, 0.015f, 10, noseDark, false, true, 0.88f, 1.0f);
    mb.addCylinder({0.0f, 0.0f, -1.08f}, {0.0f, 0.0f, -0.95f}, 0.08f, 0.11f, 10, tailGlow, true, false, 1.0f, 1.0f);
    // Cruciform stabilizing tail fins
    mb.addBox({-0.34f, -0.018f, -0.92f}, {0.34f, 0.018f, -0.52f}, finRed, 0.4f, 0.4f, 0.86f, 0.98f, true);
    mb.addBox({-0.018f, -0.34f, -0.92f}, {0.018f, 0.34f, -0.52f}, finRed, 0.4f, 0.4f, 0.86f, 0.98f, true);
    return std::move(mb.data);
}

MeshData buildRubbleChunk() {
    MeshBuilder mb;
    const Vec3 concLight{0.58f, 0.56f, 0.53f};
    const Vec3 concDark{0.34f, 0.33f, 0.31f};
    // Irregular multi-faceted fractured concrete demolition boulder
    mb.addFrustum(0.0f, 0.0f, -0.45f, 0.48f, 0.82f, 0.68f, 0.56f, 0.44f, concLight, 1.0f, 0.8f, 0.62f, 0.94f, true, true);
    mb.addFrustum(0.24f, -0.14f, -0.36f, 0.36f, 0.54f, 0.62f, 0.32f, 0.38f, concDark, 0.8f, 0.6f, 0.58f, 0.88f, true, true);
    mb.addBox({-0.68f, -0.30f, -0.48f}, {0.26f, 0.24f, 0.54f}, concDark * 1.15f, 0.8f, 0.6f, 0.60f, 0.86f, true);
    return std::move(mb.data);
}

// ============================================================================
// 11c. Attack Helicopter, Aerial Bomb, Enterable Hall, Pine Forest, Zoo Fence & 6 Animals
// ============================================================================
MeshData buildHelicopterBody() {
    MeshBuilder mb;
    const Vec3 heliOlive{0.26f, 0.30f, 0.24f};
    const Vec3 heliDark{0.16f, 0.18f, 0.19f};
    const Vec3 canopyGlass{0.10f, 0.18f, 0.25f};
    const Vec3 stripeGold{0.85f, 0.66f, 0.18f};
    const Vec3 bombCol{0.30f, 0.34f, 0.24f};

    // Twin tubular landing skids grounded cleanly at y = 0.0
    for (float sx : {-1.0f, 1.0f}) {
        float x = sx * 1.18f;
        mb.addCylinder({x, 0.09f, -2.15f}, {x, 0.09f, 2.45f}, 0.08f, 0.08f, 8, heliDark, true, true, 0.72f, 0.92f);
        mb.addCylinder({x, 0.09f, 2.45f}, {x, 0.35f, 2.82f}, 0.075f, 0.065f, 8, heliDark, false, true, 0.78f, 0.96f);
        mb.addCylinder({x, 0.09f, -1.15f}, {sx * 0.72f, 0.85f, -0.95f}, 0.065f, 0.065f, 8, heliDark, false, false, 0.72f, 0.88f);
        mb.addCylinder({x, 0.09f,  1.25f}, {sx * 0.72f, 0.85f,  1.05f}, 0.065f, 0.065f, 8, heliDark, false, false, 0.72f, 0.88f);
    }

    // Main armored fuselage cabin (y = 0.82..2.58, z = -2.45..+2.25)
    mb.addBox({-0.96f, 0.82f, -2.35f}, {0.96f, 2.38f, 1.95f}, heliOlive, 1.0f, 1.4f, 0.76f, 0.98f, true);
    // Sloped tandem cockpit canopy & nose sensor turret (+Z)
    mb.addFrustum(0.0f, 2.45f, 0.92f, 2.28f, 0.88f, 1.15f, 0.62f, 0.72f, canopyGlass, 1.0f, 0.6f, 0.84f, 1.0f, true, true);
    mb.addCylinder({0.0f, 1.38f, 3.05f}, {0.0f, 1.28f, 4.35f}, 0.68f, 0.24f, 10, heliOlive, false, true, 0.82f, 0.98f);
    // Chin targeting FLIR pod + twin 20mm chin cannon
    mb.addCylinder({0.0f, 0.72f, 3.15f}, {0.0f, 1.02f, 3.15f}, 0.26f, 0.26f, 10, heliDark, true, false, 0.76f, 0.92f);
    mb.addCylinder({0.0f, 0.78f, 3.35f}, {0.0f, 0.78f, 4.75f}, 0.048f, 0.042f, 8, heliDark, false, true, 0.82f, 0.98f);

    // Twin overhead turbine pods + central main rotor mast (top at y = 3.25)
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.72f, 2.42f, -1.85f}, {sx * 0.72f, 2.42f, 0.95f}, 0.34f, 0.30f, 10, heliDark * 1.25f, true, true, 0.80f, 0.96f);
        // Stub weapon wings with underwing aerial bomb racks & slung bombs!
        mb.addBox({std::min(sx * 0.95f, sx * 2.85f), 1.48f, -0.45f},
                  {std::max(sx * 0.95f, sx * 2.85f), 1.66f,  0.72f}, heliOlive * 0.94f, 0.8f, 0.5f, 0.82f, 0.96f, true);
        mb.addCylinder({sx * 2.15f, 1.26f, -0.45f}, {sx * 2.15f, 1.26f, 0.65f}, 0.16f, 0.16f, 8, bombCol, true, false, 0.80f, 0.94f);
        mb.addCylinder({sx * 2.15f, 1.26f,  0.65f}, {sx * 2.15f, 1.26f, 0.96f}, 0.16f, 0.02f, 8, stripeGold, false, true, 0.86f, 1.0f);
    }
    mb.addCylinder({0.0f, 2.38f, 0.25f}, {0.0f, 3.28f, 0.25f}, 0.22f, 0.16f, 10, heliDark, false, true, 0.82f, 0.98f);

    // Tapered tail boom (z = -2.35 -> -7.85), horizontal stabilizer & vertical tail fin + tail rotor
    mb.addCylinder({0.0f, 1.82f, -2.25f}, {0.0f, 2.02f, -7.85f}, 0.54f, 0.20f, 10, heliOlive, false, true, 0.78f, 0.96f);
    mb.addBox({-1.45f, 1.98f, -6.55f}, {1.45f, 2.10f, -5.85f}, heliOlive * 0.95f, 0.8f, 0.4f, 0.84f, 0.98f, true);
    mb.addQuad({0.10f, 1.92f, -6.95f}, {0.10f, 1.92f, -7.95f}, {0.10f, 3.55f, -8.35f}, {0.10f, 3.55f, -7.55f},
               {0,0}, {1,0}, {1,1}, {0,1}, heliOlive, 0.84f, 0.84f, 0.98f, 0.98f, {1,0,0});
    mb.addQuad({-0.10f, 1.92f, -7.95f}, {-0.10f, 1.92f, -6.95f}, {-0.10f, 3.55f, -7.55f}, {-0.10f, 3.55f, -8.35f},
               {0,0}, {1,0}, {1,1}, {0,1}, heliOlive, 0.84f, 0.84f, 0.98f, 0.98f, {-1,0,0});
    mb.addBox({-0.10f, 3.45f, -8.35f}, {0.10f, 3.60f, -7.55f}, stripeGold, 0.2f, 0.4f, 0.90f, 1.0f, true);
    // Tail rotor hub + blades
    mb.addCylinder({0.10f, 2.95f, -7.85f}, {0.34f, 2.95f, -7.85f}, 0.14f, 0.12f, 8, heliDark, false, true, 0.82f, 0.98f);
    mb.addBox({0.24f, 2.15f, -7.93f}, {0.32f, 3.75f, -7.77f}, heliDark * 1.4f, 0.2f, 1.0f, 0.86f, 0.98f, true);
    return std::move(mb.data);
}

MeshData buildHelicopterRotor() {
    MeshBuilder mb;
    const Vec3 hubDark{0.16f, 0.17f, 0.19f};
    const Vec3 bladeCol{0.20f, 0.22f, 0.24f};
    const Vec3 tipYellow{0.92f, 0.78f, 0.18f};
    // Central rotor hub + 4 long swept blades (radius 5.6m)
    mb.addCylinder({0.0f, -0.10f, 0.0f}, {0.0f, 0.16f, 0.0f}, 0.34f, 0.26f, 12, hubDark, true, true, 0.80f, 0.98f);
    // X-axis pair
    mb.addBox({-5.15f, 0.01f, -0.18f}, {5.15f, 0.07f, 0.18f}, bladeCol, 4.0f, 0.2f, 0.86f, 0.98f, true);
    mb.addBox({-5.65f, 0.01f, -0.18f}, {-5.15f, 0.07f, 0.18f}, tipYellow, 0.4f, 0.2f, 0.92f, 1.0f, true);
    mb.addBox({ 5.15f, 0.01f, -0.18f}, { 5.65f, 0.07f, 0.18f}, tipYellow, 0.4f, 0.2f, 0.92f, 1.0f, true);
    // Z-axis pair
    mb.addBox({-0.18f, 0.02f, -5.15f}, {0.18f, 0.08f, 5.15f}, bladeCol, 0.2f, 4.0f, 0.86f, 0.98f, true);
    mb.addBox({-0.18f, 0.02f, -5.65f}, {0.18f, 0.08f, -5.15f}, tipYellow, 0.2f, 0.4f, 0.92f, 1.0f, true);
    mb.addBox({-0.18f, 0.02f,  5.15f}, {0.18f, 0.08f,  5.65f}, tipYellow, 0.2f, 0.4f, 0.92f, 1.0f, true);
    return std::move(mb.data);
}

MeshData buildBomb() {
    MeshBuilder mb;
    const Vec3 oliveBody{0.26f, 0.31f, 0.22f};
    const Vec3 yellowBand{0.92f, 0.78f, 0.16f};
    const Vec3 darkFin{0.16f, 0.18f, 0.20f};
    // Nose points -Y when dropped (or +Z along flight velocity)
    mb.addCylinder({0.0f, 0.0f, -0.75f}, {0.0f, 0.0f, 0.42f}, 0.22f, 0.26f, 12, oliveBody, true, false, 0.80f, 0.96f);
    mb.addCylinder({0.0f, 0.0f,  0.42f}, {0.0f, 0.0f, 0.56f}, 0.26f, 0.22f, 12, yellowBand, false, false, 0.90f, 1.0f);
    mb.addCylinder({0.0f, 0.0f,  0.56f}, {0.0f, 0.0f, 0.92f}, 0.22f, 0.03f, 12, oliveBody, false, true, 0.84f, 0.98f);
    mb.addBox({-0.44f, -0.025f, -0.92f}, {0.44f, 0.025f, -0.52f}, darkFin, 0.4f, 0.4f, 0.82f, 0.96f, true);
    mb.addBox({-0.025f, -0.44f, -0.92f}, {0.025f, 0.44f, -0.52f}, darkFin, 0.4f, 0.4f, 0.82f, 0.96f, true);
    return std::move(mb.data);
}

MeshData buildEnterableHall() {
    MeshBuilder mb;
    const Vec3 extMarble{0.92f, 0.90f, 0.86f};
    const Vec3 intWall{0.84f, 0.80f, 0.72f};
    const Vec3 floorTile{0.72f, 0.70f, 0.66f};
    const Vec3 goldTrim{0.86f, 0.70f, 0.28f};
    const Vec3 vaultSteel{0.34f, 0.38f, 0.42f};
    const Vec3 counterWood{0.44f, 0.28f, 0.18f};
    const Vec4 trim = solidTrimBone();

    // Unit-normalized [-0.5..+0.5] XZ, [0..1] Y, scaled to ~22m x 10m x 22m -> OPEN 6.2m front doorway on +Z!
    // 1. Interior tiled floor slab & solid roof deck (both solidTrimBone -> crisp stone/marble!)
    mb.addBox({-0.49f, 0.00f, -0.49f}, {0.49f, 0.012f, 0.49f}, floorTile, 4.0f, 4.0f, 0.82f, 0.96f, false, trim);
    mb.addBox({-0.52f, 0.90f, -0.52f}, {0.52f, 1.00f,  0.52f}, extMarble * 0.94f, 2.0f, 0.4f, 0.82f, 1.0f, true, trim);

    // 2. Left, Right & Back solid walls (thick enough to cleanly separate interior/exterior!)
    mb.addBox({-0.50f, 0.012f, -0.50f}, {-0.43f, 0.90f,  0.50f}, extMarble, 1.5f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({ 0.43f, 0.012f, -0.50f}, { 0.50f, 0.90f,  0.50f}, extMarble, 1.5f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({-0.43f, 0.012f, -0.50f}, { 0.43f, 0.90f, -0.43f}, intWall,   1.5f, 1.5f, 0.76f, 0.96f, false, trim);

    // 3. Front +Z wall with WIDE OPEN WALK-IN DOORWAY (x in [-0.15 .. +0.15], y in [0.012 .. 0.48])!
    mb.addBox({-0.43f, 0.012f, 0.43f}, {-0.15f, 0.90f, 0.50f}, extMarble, 1.0f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({ 0.15f, 0.012f, 0.43f}, { 0.43f, 0.90f, 0.50f}, extMarble, 1.0f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({-0.15f, 0.480f, 0.43f}, { 0.15f, 0.90f, 0.50f}, extMarble, 1.0f, 0.8f, 0.82f, 0.98f, true, trim);
    // Grand golden doorway architrave & classical front portico columns flanking entrance
    mb.addBox({-0.17f, 0.465f, 0.42f}, {0.17f, 0.515f, 0.525f}, goldTrim, 1.0f, 0.2f, 0.90f, 1.0f, true, trim);
    for (float cx : {-0.38f, -0.20f, 0.20f, 0.38f}) {
        mb.addCylinder({cx, 0.012f, 0.525f}, {cx, 0.90f, 0.525f}, 0.032f, 0.028f, 12, extMarble, false, false, 0.80f, 0.98f, 1.0f, trim, trim);
    }

    // 4. Furnished Interior: Teller/Security Counter, Display Pedestals, Interior Columns & Giant Round Bank Vault Door!
    mb.addBox({-0.30f, 0.012f, -0.18f}, {0.30f, 0.145f, -0.11f}, counterWood, 2.0f, 0.4f, 0.76f, 0.94f, false, trim);
    mb.addBox({-0.31f, 0.145f, -0.19f}, {0.31f, 0.165f, -0.10f}, extMarble,   2.0f, 0.2f, 0.86f, 1.0f,  true,  trim);
    // Giant brushed-steel & gold circular Bank Vault Door on back interior wall (z = -0.43)!
    mb.addBox({-0.16f, 0.012f, -0.43f}, {0.16f, 0.38f, -0.39f}, vaultSteel, 0.8f, 0.8f, 0.78f, 0.96f, false, trim);
    mb.addCylinder({0.0f, 0.21f, -0.39f}, {0.0f, 0.21f, -0.365f}, 0.12f, 0.12f, 16, goldTrim, false, true, 0.88f, 1.0f, 1.0f, trim, trim);
    // 4 Interior Marble Columns
    for (float ix : {-0.26f, 0.26f}) {
        for (float iz : {-0.02f, 0.24f}) {
            mb.addCylinder({ix, 0.012f, iz}, {ix, 0.90f, iz}, 0.026f, 0.024f, 10, extMarble * 0.95f, false, false, 0.78f, 0.96f, 1.0f, trim, trim);
        }
    }
    return std::move(mb.data);
}

MeshData buildPineTrunk() {
    MeshBuilder mb;
    const Vec3 pineBark{0.42f, 0.28f, 0.18f};
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 4.2f, 0.0f}, 0.36f, 0.22f, 10, pineBark, false, false, 0.62f, 0.88f, 2.0f);
    mb.addCylinder({0.0f, 4.2f, 0.0f}, {0.0f, 9.6f, 0.0f}, 0.22f, 0.06f, 8,  pineBark * 0.92f, false, true, 0.76f, 0.94f, 2.0f);
    return std::move(mb.data);
}

MeshData buildPineCanopy() {
    MeshBuilder mb;
    const Vec3 needleDark{0.16f, 0.34f, 0.18f};
    const Vec3 needleMid{0.20f, 0.42f, 0.22f};
    const Vec3 needleTip{0.25f, 0.48f, 0.26f};
    // 4 overlapping tiered evergreen conifer boughs (height 2.4m -> 11.4m!)
    mb.addCylinder({0.0f, 2.3f, 0.0f}, {0.0f, 5.5f, 0.0f}, 2.85f, 0.35f, 10, needleDark, true, false, 0.65f, 0.92f);
    mb.addCylinder({0.0f, 4.4f, 0.0f}, {0.0f, 7.6f, 0.0f}, 2.35f, 0.28f, 10, needleMid,  true, false, 0.72f, 0.96f);
    mb.addCylinder({0.0f, 6.4f, 0.0f}, {0.0f, 9.5f, 0.0f}, 1.75f, 0.20f, 10, needleMid * 1.05f, true, false, 0.78f, 0.98f);
    mb.addCylinder({0.0f, 8.2f, 0.0f}, {0.0f, 11.4f, 0.0f}, 1.15f, 0.04f, 9, needleTip,  true, true,  0.84f, 1.00f);
    return std::move(mb.data);
}

MeshData buildZooFence() {
    MeshBuilder mb;
    const Vec3 cedarWood{0.58f, 0.42f, 0.26f};
    const Vec3 steelMesh{0.24f, 0.28f, 0.30f};
    // Unit width X in [-0.5..+0.5], height 1.65m timber & rail zoo viewing fence
    mb.addBox({-0.50f, 0.0f, -0.07f}, {-0.40f, 1.65f, 0.07f}, cedarWood, 0.2f, 1.0f, 0.74f, 0.96f, false);
    mb.addBox({ 0.40f, 0.0f, -0.07f}, { 0.50f, 1.65f, 0.07f}, cedarWood, 0.2f, 1.0f, 0.74f, 0.96f, false);
    for (float ry : {0.42f, 0.92f, 1.44f}) {
        mb.addBox({-0.44f, ry, -0.045f}, {0.44f, ry + 0.11f, 0.045f}, cedarWood * 1.06f, 1.0f, 0.2f, 0.80f, 0.98f, true);
    }
    mb.addBox({-0.42f, 0.18f, -0.015f}, {0.42f, 1.38f, 0.015f}, steelMesh, 2.0f, 1.0f, 0.72f, 0.90f, false);
    return std::move(mb.data);
}

inline Vec4 animalBone(int partId, float pivotY, float pivotZ, float weight = 1.0f) {
    return Vec4(static_cast<float>(partId), pivotY, pivotZ, weight);
}

// Helper for tapered organic limb with upper joint, knee/elbow, lower shin & paw/hoof
inline void addOrganicLeg(MeshBuilder& mb, int legBoneId, float lx, float hipY, float lz,
                          float upperR, float midR, float ankleR, float kneeOffsetZ,
                          const Vec3& upperCol, const Vec3& lowerCol, const Vec3& footCol,
                          float footRad, float footH) {
    const Vec4 bHip  = animalBone(legBoneId, hipY, lz, 0.35f);
    const Vec4 bKnee = animalBone(legBoneId, hipY, lz, 0.78f);
    const Vec4 bFoot = animalBone(legBoneId, hipY, lz, 1.00f);
    const float kneeY = hipY * 0.48f;
    mb.addCylinder({lx, hipY, lz}, {lx, kneeY, lz + kneeOffsetZ}, upperR, midR, 10, upperCol, false, true, 0.78f, 0.90f, 1.0f, bHip, bKnee);
    mb.addCylinder({lx, kneeY, lz + kneeOffsetZ}, {lx, footH, lz}, midR * 0.95f, ankleR, 10, lowerCol, false, false, 0.72f, 0.86f, 1.0f, bKnee, bFoot);
    mb.addCylinder({lx, 0.0f, lz + footRad * 0.15f}, {lx, footH, lz}, footRad, ankleR * 1.05f, 10, footCol, true, true, 0.62f, 0.78f, 1.0f, bFoot, bFoot);
}

MeshData buildAnimalElephant() {
    MeshBuilder mb;
    const Vec3 hideGrey{0.47f, 0.46f, 0.45f};
    const Vec3 hideLight{0.54f, 0.52f, 0.50f};
    const Vec3 hideDark{0.37f, 0.36f, 0.35f};
    const Vec3 earInner{0.44f, 0.39f, 0.38f};
    const Vec3 ivory{0.96f, 0.93f, 0.84f};
    const Vec3 eyeDark{0.06f, 0.06f, 0.07f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 2.38f, 1.15f, 0.85f);
    const Vec4 tailB = animalBone(6, 2.18f, -1.42f, 1.0f);

    // Sculpted organic ribcage, broad shoulders & sloped hindquarters
    mb.addEllipsoid({0.0f, 2.22f, -0.10f}, {0.96f, 0.94f, 1.48f}, 12, 16, hideGrey, 0.035f, 101u, 0.68f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 2.42f,  0.72f}, {0.86f, 0.82f, 0.76f}, 10, 14, hideLight, 0.03f, 102u, 0.74f, 1.0f, bodyB);
    mb.addEllipsoid({0.0f, 2.08f, -1.02f}, {0.82f, 0.78f, 0.72f}, 10, 14, hideGrey * 0.95f, 0.03f, 103u, 0.68f, 0.96f, bodyB);

    // 4 Articulated pillar legs with rounded padded feet & toenails
    addOrganicLeg(mb, 1, -0.58f, 1.62f,  0.86f, 0.36f, 0.28f, 0.27f,  0.04f, hideGrey, hideDark, hideDark * 0.92f, 0.30f, 0.22f);
    addOrganicLeg(mb, 2,  0.58f, 1.62f,  0.86f, 0.36f, 0.28f, 0.27f,  0.04f, hideGrey, hideDark, hideDark * 0.92f, 0.30f, 0.22f);
    addOrganicLeg(mb, 3, -0.56f, 1.56f, -0.96f, 0.35f, 0.27f, 0.26f, -0.05f, hideGrey, hideDark, hideDark * 0.92f, 0.29f, 0.22f);
    addOrganicLeg(mb, 4,  0.56f, 1.56f, -0.96f, 0.35f, 0.27f, 0.26f, -0.05f, hideGrey, hideDark, hideDark * 0.92f, 0.29f, 0.22f);

    // Domed cranium, twin forehead bosses, glossy eyes & sweeping African ears
    mb.addEllipsoid({0.0f, 2.48f, 1.62f}, {0.68f, 0.70f, 0.68f}, 10, 14, hideLight, 0.03f, 104u, 0.78f, 1.0f, headB);
    mb.addEllipsoid({0.0f, 2.94f, 1.52f}, {0.52f, 0.34f, 0.48f},  8, 12, hideLight, 0.02f, 105u, 0.84f, 1.0f, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.56f, 2.44f, 1.96f}, {0.06f, 0.06f, 0.06f}, 6, 8, eyeDark, 0.0f, 1u, 0.9f, 1.0f, headB);
        // Sculpted large fanned elephant ears
        mb.addEllipsoid({sx * 0.96f, 2.46f, 1.32f}, {0.54f, 0.68f, 0.11f}, 8, 12, hideDark * 1.06f, 0.04f, 106u, 0.76f, 0.98f, headB);
        mb.addEllipsoid({sx * 0.92f, 2.38f, 1.38f}, {0.40f, 0.50f, 0.08f}, 6, 10, earInner, 0.02f, 107u, 0.78f, 0.96f, headB);
        // Sweeping curved ivory tusks (2 segments!)
        mb.addCylinder({sx * 0.30f, 2.02f, 2.06f}, {sx * 0.40f, 1.72f, 2.66f}, 0.085f, 0.058f, 10, ivory, true, false, 0.90f, 1.0f, 1.0f, headB, headB);
        mb.addCylinder({sx * 0.40f, 1.72f, 2.66f}, {sx * 0.34f, 1.88f, 3.22f}, 0.058f, 0.014f, 10, ivory, false, true, 0.92f, 1.0f, 1.0f, headB, headB);
    }

    // 4-Segment S-curved prehensile trunk with wrinkled taper
    mb.addCylinder({0.0f, 2.26f, 2.12f}, {0.0f, 1.74f, 2.58f}, 0.27f, 0.21f, 12, hideGrey, false, false, 0.80f, 0.96f, 1.0f, headB, headB);
    mb.addCylinder({0.0f, 1.74f, 2.58f}, {0.0f, 1.16f, 2.74f}, 0.21f, 0.15f, 12, hideGrey * 0.96f, false, false, 0.78f, 0.94f, 1.0f, headB, headB);
    mb.addCylinder({0.0f, 1.16f, 2.74f}, {0.0f, 0.66f, 2.64f}, 0.15f, 0.11f, 10, hideDark * 1.05f, false, false, 0.76f, 0.92f, 1.0f, headB, headB);
    mb.addCylinder({0.0f, 0.66f, 2.64f}, {0.0f, 0.54f, 2.86f}, 0.11f, 0.08f, 10, hideDark, false, true, 0.74f, 0.90f, 1.0f, headB, headB);

    // Swishing tufted tail
    mb.addCylinder({0.0f, 2.16f, -1.42f}, {0.0f, 1.24f, -1.78f}, 0.065f, 0.038f, 8, hideDark, false, false, 0.78f, 0.92f, 1.0f, tailB, tailB);
    mb.addEllipsoid({0.0f, 1.14f, -1.82f}, {0.065f, 0.16f, 0.065f}, 6, 8, eyeDark, 0.05f, 108u, 0.76f, 0.94f, tailB);
    return std::move(mb.data);
}

MeshData buildAnimalGiraffe() {
    MeshBuilder mb;
    const Vec3 coatGold{0.92f, 0.74f, 0.38f};
    const Vec3 bellyCream{0.95f, 0.88f, 0.72f};
    const Vec3 spotBrown{0.46f, 0.25f, 0.11f};
    const Vec3 hoofDark{0.15f, 0.12f, 0.10f};
    const Vec3 eyeDark{0.06f, 0.05f, 0.05f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 neckB = animalBone(5, 2.48f, 0.62f, 0.90f);
    const Vec4 tailB = animalBone(6, 2.02f, -0.96f, 1.0f);

    // Iconic giraffe sloped body: tall powerful chest, lower hindquarters, warm cream belly
    mb.addEllipsoid({0.0f, 2.28f,  0.42f}, {0.46f, 0.56f, 0.68f}, 10, 14, coatGold, 0.02f, 201u, 0.76f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 2.10f, -0.44f}, {0.43f, 0.48f, 0.66f}, 10, 14, coatGold * 0.97f, 0.02f, 202u, 0.74f, 0.96f, bodyB);
    mb.addEllipsoid({0.0f, 1.88f, -0.02f}, {0.34f, 0.24f, 0.74f},  8, 12, bellyCream, 0.01f, 203u, 0.70f, 0.90f, bodyB);

    // Organic reticulated brown giraffe spots wrapping cleanly along flanks & neck
    const std::array<Vec4, 8> flankSpots = {{
        { 0.34f, 2.34f,  0.45f, 0.16f}, {-0.34f, 2.34f,  0.45f, 0.16f},
        { 0.37f, 2.18f,  0.00f, 0.18f}, {-0.37f, 2.18f,  0.00f, 0.18f},
        { 0.34f, 2.12f, -0.48f, 0.17f}, {-0.34f, 2.12f, -0.48f, 0.17f},
        { 0.28f, 2.48f, -0.18f, 0.15f}, {-0.28f, 2.48f, -0.18f, 0.15f}
    }};
    for (const auto& sp : flankSpots) {
        mb.addEllipsoid({sp.x, sp.y, sp.z}, {sp.w * 0.78f, sp.w * 1.1f, sp.w * 1.15f}, 6, 8, spotBrown, 0.04f, 204u, 0.80f, 0.98f, bodyB);
    }

    // 4 Tall slender articulated giraffe legs with knees & dark hooves
    addOrganicLeg(mb, 1, -0.26f, 1.98f,  0.66f, 0.125f, 0.088f, 0.068f,  0.04f, coatGold, bellyCream, hoofDark, 0.095f, 0.14f);
    addOrganicLeg(mb, 2,  0.26f, 1.98f,  0.66f, 0.125f, 0.088f, 0.068f,  0.04f, coatGold, bellyCream, hoofDark, 0.095f, 0.14f);
    addOrganicLeg(mb, 3, -0.25f, 1.84f, -0.68f, 0.120f, 0.084f, 0.066f, -0.06f, coatGold, bellyCream, hoofDark, 0.095f, 0.14f);
    addOrganicLeg(mb, 4,  0.25f, 1.84f, -0.68f, 0.120f, 0.084f, 0.066f, -0.06f, coatGold, bellyCream, hoofDark, 0.095f, 0.14f);

    // Graceful towering 2-segment neck with short dorsal mane & neck spots
    mb.addCylinder({0.0f, 2.42f, 0.62f}, {0.0f, 3.65f, 0.96f}, 0.27f, 0.18f, 12, coatGold, false, false, 0.84f, 0.98f, 1.0f, neckB, neckB);
    mb.addCylinder({0.0f, 3.65f, 0.96f}, {0.0f, 4.78f, 1.24f}, 0.18f, 0.12f, 12, coatGold, false, true,  0.86f, 1.00f, 1.0f, neckB, neckB);
    mb.addCylinder({0.0f, 2.58f, 0.44f}, {0.0f, 4.72f, 1.12f}, 0.055f, 0.04f, 8, spotBrown, true, true, 0.82f, 0.96f, 1.0f, neckB, neckB);
    for (int k = 0; k < 4; ++k) {
        float t = 0.22f + float(k) * 0.22f;
        float ny = lerpf(2.55f, 4.55f, t);
        float nz = lerpf(0.66f, 1.20f, t);
        float sgn = (k & 1) ? 1.0f : -1.0f;
        mb.addEllipsoid({sgn * 0.14f, ny, nz + 0.04f}, {0.08f, 0.12f, 0.11f}, 6, 8, spotBrown, 0.02f, 205u + k, 0.84f, 0.98f, neckB);
    }

    // Sculpted delicate head, long tapered muzzle, ears & ossicones
    mb.addEllipsoid({0.0f, 4.82f, 1.32f}, {0.17f, 0.19f, 0.25f}, 8, 12, coatGold * 1.03f, 0.01f, 210u, 0.86f, 1.0f, neckB);
    mb.addCylinder({0.0f, 4.78f, 1.44f}, {0.0f, 4.68f, 1.92f}, 0.13f, 0.075f, 10, bellyCream, false, true, 0.88f, 1.0f, 1.0f, neckB, neckB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.13f, 4.88f, 1.42f}, {0.032f, 0.032f, 0.032f}, 6, 6, eyeDark, 0.0f, 1u, 0.9f, 1.0f, neckB);
        mb.addCylinder({sx * 0.075f, 4.96f, 1.24f}, {sx * 0.095f, 5.26f, 1.18f}, 0.028f, 0.022f, 8, coatGold, false, false, 0.88f, 1.0f, 1.0f, neckB, neckB);
        mb.addEllipsoid({sx * 0.095f, 5.28f, 1.18f}, {0.035f, 0.038f, 0.035f}, 6, 6, spotBrown, 0.0f, 1u, 0.88f, 1.0f, neckB);
        mb.addEllipsoid({sx * 0.22f, 4.90f, 1.14f}, {0.12f, 0.055f, 0.06f}, 6, 8, coatGold, 0.01f, 211u, 0.86f, 1.0f, neckB);
    }

    // Swishing tufted giraffe tail
    mb.addCylinder({0.0f, 2.02f, -0.96f}, {0.0f, 1.18f, -1.14f}, 0.042f, 0.022f, 8, coatGold, false, false, 0.78f, 0.92f, 1.0f, tailB, tailB);
    mb.addEllipsoid({0.0f, 1.08f, -1.16f}, {0.05f, 0.16f, 0.05f}, 6, 8, hoofDark, 0.04f, 212u, 0.76f, 0.94f, tailB);
    return std::move(mb.data);
}

MeshData buildAnimalLion() {
    MeshBuilder mb;
    const Vec3 tawny{0.84f, 0.65f, 0.35f};
    const Vec3 tawnyBelly{0.92f, 0.78f, 0.52f};
    const Vec3 maneDark{0.38f, 0.20f, 0.08f};
    const Vec3 maneMid{0.52f, 0.29f, 0.12f};
    const Vec3 noseDark{0.12f, 0.08f, 0.08f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 1.06f, 0.56f, 0.92f);
    const Vec4 tailB = animalBone(6, 1.02f, -0.82f, 1.0f);

    // Muscular feline chest, tucked athletic waist & strong haunches
    mb.addEllipsoid({0.0f, 0.98f,  0.34f}, {0.36f, 0.35f, 0.52f}, 10, 14, tawny, 0.02f, 301u, 0.76f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 0.95f, -0.44f}, {0.32f, 0.30f, 0.48f}, 10, 14, tawny * 0.96f, 0.02f, 302u, 0.74f, 0.96f, bodyB);
    mb.addEllipsoid({0.0f, 0.76f, -0.05f}, {0.26f, 0.18f, 0.58f},  8, 10, tawnyBelly, 0.01f, 303u, 0.70f, 0.90f, bodyB);

    // 4 Muscular articulated feline legs with wide paws
    addOrganicLeg(mb, 1, -0.22f, 0.78f,  0.48f, 0.125f, 0.095f, 0.075f,  0.04f, tawny, tawny * 0.95f, tawnyBelly, 0.105f, 0.11f);
    addOrganicLeg(mb, 2,  0.22f, 0.78f,  0.48f, 0.125f, 0.095f, 0.075f,  0.04f, tawny, tawny * 0.95f, tawnyBelly, 0.105f, 0.11f);
    addOrganicLeg(mb, 3, -0.22f, 0.76f, -0.58f, 0.135f, 0.092f, 0.072f, -0.08f, tawny, tawny * 0.95f, tawnyBelly, 0.100f, 0.11f);
    addOrganicLeg(mb, 4,  0.22f, 0.76f, -0.58f, 0.135f, 0.092f, 0.072f, -0.08f, tawny, tawny * 0.95f, tawnyBelly, 0.100f, 0.11f);

    // Rich layered shaggy lion mane framing a sculpted feline skull, muzzle & rounded ears
    mb.addEllipsoid({0.0f, 1.08f, 0.74f}, {0.44f, 0.48f, 0.36f}, 10, 14, maneDark, 0.09f, 304u, 0.76f, 0.98f, headB);
    mb.addEllipsoid({0.0f, 1.06f, 0.88f}, {0.38f, 0.42f, 0.28f}, 10, 14, maneMid,  0.08f, 305u, 0.80f, 0.98f, headB);
    mb.addEllipsoid({0.0f, 1.06f, 1.04f}, {0.22f, 0.22f, 0.24f},  8, 12, tawny * 1.04f, 0.02f, 306u, 0.86f, 1.0f, headB);
    mb.addEllipsoid({0.0f, 0.98f, 1.24f}, {0.14f, 0.12f, 0.16f},  8, 10, tawnyBelly, 0.01f, 307u, 0.88f, 1.0f, headB);
    mb.addEllipsoid({0.0f, 1.02f, 1.38f}, {0.065f, 0.048f, 0.04f}, 6, 8, noseDark, 0.0f, 1u, 0.88f, 1.0f, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.18f, 1.26f, 0.96f}, {0.07f, 0.08f, 0.05f}, 6, 8, tawny, 0.01f, 308u, 0.86f, 1.0f, headB);
        mb.addEllipsoid({sx * 0.12f, 1.12f, 1.20f}, {0.032f, 0.030f, 0.030f}, 6, 6, noseDark, 0.0f, 1u, 0.90f, 1.0f, headB);
    }

    // Sweeping feline tail with tufted dark tip
    mb.addCylinder({0.0f, 1.02f, -0.82f}, {0.0f, 0.72f, -1.32f}, 0.044f, 0.034f, 8, tawny, false, false, 0.80f, 0.94f, 1.0f, tailB, tailB);
    mb.addCylinder({0.0f, 0.72f, -1.32f}, {0.0f, 0.56f, -1.64f}, 0.034f, 0.028f, 8, tawny, false, false, 0.78f, 0.92f, 1.0f, tailB, tailB);
    mb.addEllipsoid({0.0f, 0.52f, -1.72f}, {0.075f, 0.085f, 0.12f}, 6, 8, maneDark, 0.06f, 309u, 0.82f, 0.96f, tailB);
    return std::move(mb.data);
}

MeshData buildAnimalBear() {
    MeshBuilder mb;
    const Vec3 furBrown{0.34f, 0.21f, 0.12f};
    const Vec3 furDark{0.24f, 0.15f, 0.09f};
    const Vec3 snoutTan{0.50f, 0.36f, 0.23f};
    const Vec3 noseBlack{0.07f, 0.06f, 0.06f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 1.24f, 0.78f, 0.88f);
    const Vec4 tailB = animalBone(6, 1.12f, -1.04f, 1.0f);

    // Bulky organic grizzly torso + prominent muscular shoulder hump + rounded rump
    mb.addEllipsoid({0.0f, 1.12f, -0.08f}, {0.58f, 0.54f, 0.96f}, 12, 16, furBrown, 0.045f, 401u, 0.70f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 1.44f,  0.44f}, {0.48f, 0.36f, 0.48f}, 10, 14, furBrown * 1.08f, 0.04f, 402u, 0.80f, 1.0f, bodyB);
    mb.addEllipsoid({0.0f, 1.08f, -0.78f}, {0.50f, 0.48f, 0.44f}, 10, 14, furDark * 1.15f, 0.04f, 403u, 0.70f, 0.96f, bodyB);

    // 4 Heavy muscular articulated bear limbs with broad dark paws
    addOrganicLeg(mb, 1, -0.34f, 0.86f,  0.56f, 0.21f, 0.165f, 0.145f,  0.04f, furBrown, furDark, furDark * 0.85f, 0.18f, 0.14f);
    addOrganicLeg(mb, 2,  0.34f, 0.86f,  0.56f, 0.21f, 0.165f, 0.145f,  0.04f, furBrown, furDark, furDark * 0.85f, 0.18f, 0.14f);
    addOrganicLeg(mb, 3, -0.34f, 0.84f, -0.68f, 0.22f, 0.165f, 0.145f, -0.05f, furBrown, furDark, furDark * 0.85f, 0.18f, 0.14f);
    addOrganicLeg(mb, 4,  0.34f, 0.84f, -0.68f, 0.22f, 0.165f, 0.145f, -0.05f, furBrown, furDark, furDark * 0.85f, 0.18f, 0.14f);

    // Rounded grizzly head, tapered tan snout, black nose & alert rounded ears
    mb.addEllipsoid({0.0f, 1.26f, 1.06f}, {0.34f, 0.33f, 0.36f}, 10, 14, furBrown * 1.05f, 0.03f, 404u, 0.80f, 1.0f, headB);
    mb.addCylinder({0.0f, 1.16f, 1.28f}, {0.0f, 1.10f, 1.66f}, 0.18f, 0.11f, 10, snoutTan, false, true, 0.84f, 0.98f, 1.0f, headB, headB);
    mb.addEllipsoid({0.0f, 1.13f, 1.68f}, {0.068f, 0.052f, 0.045f}, 6, 8, noseBlack, 0.0f, 1u, 0.86f, 1.0f, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.24f, 1.54f, 0.98f}, {0.095f, 0.105f, 0.065f}, 6, 8, furDark * 1.2f, 0.02f, 405u, 0.86f, 1.0f, headB);
        mb.addEllipsoid({sx * 0.16f, 1.32f, 1.34f}, {0.036f, 0.036f, 0.036f}, 6, 6, noseBlack, 0.0f, 1u, 0.90f, 1.0f, headB);
    }

    // Stubby rounded bear tail
    mb.addEllipsoid({0.0f, 1.12f, -1.10f}, {0.11f, 0.10f, 0.12f}, 6, 8, furDark, 0.04f, 406u, 0.78f, 0.94f, tailB);
    return std::move(mb.data);
}

MeshData buildAnimalZebra() {
    MeshBuilder mb;
    const Vec3 whiteCoat{0.94f, 0.94f, 0.91f};
    const Vec3 blackStripe{0.11f, 0.11f, 0.13f};
    const Vec3 muzzleDark{0.14f, 0.13f, 0.14f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 neckB = animalBone(5, 1.36f, 0.56f, 0.92f);
    const Vec4 tailB = animalBone(6, 1.36f, -0.88f, 1.0f);

    // Smooth athletic equine barrel chest & rounded hindquarters
    mb.addEllipsoid({0.0f, 1.26f,  0.22f}, {0.35f, 0.36f, 0.62f}, 10, 14, whiteCoat, 0.015f, 501u, 0.78f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 1.24f, -0.44f}, {0.34f, 0.35f, 0.50f}, 10, 14, whiteCoat * 0.98f, 0.015f, 502u, 0.76f, 0.98f, bodyB);

    // Contoured anatomical zebra stripes wrapping smoothly around the equine barrel!
    for (float sz : {-0.62f, -0.34f, -0.08f, 0.18f, 0.44f}) {
        float rx = (std::abs(sz) > 0.45f) ? 0.335f : 0.362f;
        mb.addEllipsoid({0.0f, 1.27f, sz}, {rx, 0.362f, 0.068f}, 8, 12, blackStripe, 0.01f, 503u, 0.78f, 0.96f, bodyB);
    }

    // 4 Slender articulated equine legs with black hooves
    addOrganicLeg(mb, 1, -0.21f, 1.04f,  0.54f, 0.095f, 0.068f, 0.052f,  0.03f, whiteCoat, whiteCoat * 0.95f, muzzleDark, 0.072f, 0.11f);
    addOrganicLeg(mb, 2,  0.21f, 1.04f,  0.54f, 0.095f, 0.068f, 0.052f,  0.03f, whiteCoat, whiteCoat * 0.95f, muzzleDark, 0.072f, 0.11f);
    addOrganicLeg(mb, 3, -0.21f, 1.02f, -0.62f, 0.105f, 0.068f, 0.052f, -0.07f, whiteCoat, whiteCoat * 0.95f, muzzleDark, 0.072f, 0.11f);
    addOrganicLeg(mb, 4,  0.21f, 1.02f, -0.62f, 0.105f, 0.068f, 0.052f, -0.07f, whiteCoat, whiteCoat * 0.95f, muzzleDark, 0.072f, 0.11f);

    // Arched striped equine neck, upright brush mane, sculpted head & dark muzzle
    mb.addCylinder({0.0f, 1.34f, 0.56f}, {0.0f, 1.98f, 1.02f}, 0.22f, 0.14f, 12, whiteCoat, false, true, 0.84f, 0.98f, 1.0f, neckB, neckB);
    mb.addCylinder({0.0f, 1.50f, 0.44f}, {0.0f, 2.08f, 0.92f}, 0.06f, 0.05f, 8, blackStripe, true, true, 0.84f, 0.98f, 1.0f, neckB, neckB);
    for (float t : {0.25f, 0.55f, 0.82f}) {
        mb.addEllipsoid({0.0f, lerpf(1.38f, 1.94f, t), lerpf(0.58f, 1.00f, t)}, {lerpf(0.22f, 0.15f, t), 0.065f, 0.16f}, 6, 10, blackStripe, 0.0f, 1u, 0.84f, 0.98f, neckB);
    }
    mb.addEllipsoid({0.0f, 2.02f, 1.12f}, {0.14f, 0.16f, 0.22f}, 8, 12, whiteCoat, 0.01f, 504u, 0.86f, 1.0f, neckB);
    mb.addCylinder({0.0f, 1.96f, 1.24f}, {0.0f, 1.84f, 1.62f}, 0.11f, 0.075f, 10, muzzleDark, false, true, 0.84f, 0.98f, 1.0f, neckB, neckB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.11f, 2.22f, 1.02f}, {0.042f, 0.12f, 0.05f}, 6, 8, whiteCoat, 0.01f, 505u, 0.86f, 1.0f, neckB);
    }

    // Swishing black-tufted equine tail
    mb.addCylinder({0.0f, 1.36f, -0.88f}, {0.0f, 0.72f, -1.06f}, 0.042f, 0.028f, 8, whiteCoat, false, false, 0.80f, 0.94f, 1.0f, tailB, tailB);
    mb.addEllipsoid({0.0f, 0.62f, -1.08f}, {0.065f, 0.18f, 0.065f}, 6, 8, blackStripe, 0.04f, 506u, 0.78f, 0.94f, tailB);
    return std::move(mb.data);
}

MeshData buildAnimalPenguin() {
    MeshBuilder mb;
    const Vec3 tuxBlack{0.10f, 0.12f, 0.16f};
    const Vec3 slateBack{0.18f, 0.22f, 0.28f};
    const Vec3 bellyWhite{0.96f, 0.97f, 0.98f};
    const Vec3 goldCollar{0.96f, 0.74f, 0.20f};
    const Vec3 orangeBeak{0.95f, 0.48f, 0.08f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 0.80f, 0.02f, 0.80f);
    const Vec4 flipL = animalBone(1, 0.66f, 0.02f, 0.65f);
    const Vec4 flipR = animalBone(2, 0.66f, 0.02f, 0.65f);
    const Vec4 footL = animalBone(3, 0.14f, 0.02f, 1.0f);
    const Vec4 footR = animalBone(4, 0.14f, 0.02f, 1.0f);

    // Hydrodynamic smooth Emperor penguin teardrop torso, bright white belly & golden ear-collar
    mb.addEllipsoid({0.0f, 0.48f, -0.02f}, {0.23f, 0.39f, 0.21f}, 12, 16, slateBack, 0.01f, 601u, 0.78f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 0.46f,  0.07f}, {0.19f, 0.33f, 0.17f}, 10, 14, bellyWhite, 0.005f, 602u, 0.88f, 1.0f, bodyB);
    mb.addEllipsoid({0.0f, 0.74f,  0.06f}, {0.15f, 0.09f, 0.14f},  8, 12, goldCollar, 0.0f, 1u, 0.90f, 1.0f, headB);
    mb.addEllipsoid({0.0f, 0.90f,  0.03f}, {0.15f, 0.15f, 0.16f}, 10, 14, tuxBlack, 0.005f, 603u, 0.86f, 1.0f, headB);
    mb.addCylinder({0.0f, 0.88f, 0.16f}, {0.0f, 0.83f, 0.36f}, 0.042f, 0.008f, 8, orangeBeak, false, true, 0.92f, 1.0f, 1.0f, headB, headB);

    // Swept sculpted flippers & orange webbed feet
    mb.addEllipsoid({-0.24f, 0.48f, 0.00f}, {0.045f, 0.24f, 0.085f}, 8, 10, tuxBlack, 0.01f, 604u, 0.80f, 0.96f, flipL);
    mb.addEllipsoid({ 0.24f, 0.48f, 0.00f}, {0.045f, 0.24f, 0.085f}, 8, 10, tuxBlack, 0.01f, 605u, 0.80f, 0.96f, flipR);
    mb.addEllipsoid({-0.10f, 0.04f, 0.08f}, {0.07f, 0.035f, 0.12f}, 6, 8, orangeBeak, 0.0f, 1u, 0.84f, 0.96f, footL);
    mb.addEllipsoid({ 0.10f, 0.04f, 0.08f}, {0.07f, 0.035f, 0.12f}, 6, 8, orangeBeak, 0.0f, 1u, 0.84f, 0.96f, footR);
    mb.addCylinder({0.0f, 0.18f, -0.18f}, {0.0f, 0.10f, -0.32f}, 0.06f, 0.015f, 6, tuxBlack, false, true, 0.78f, 0.92f, 1.0f, bodyB, bodyB);
    return std::move(mb.data);
}

MeshData buildAnimalDeer() {
    MeshBuilder mb;
    const Vec3 coatRusset{0.58f, 0.37f, 0.20f};
    const Vec3 bellyCream{0.88f, 0.83f, 0.74f};
    const Vec3 rumpWhite{0.96f, 0.95f, 0.92f};
    const Vec3 antlerBone{0.82f, 0.76f, 0.64f};
    const Vec3 hoofDark{0.14f, 0.11f, 0.09f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 neckB = animalBone(5, 1.18f, 0.48f, 0.92f);
    const Vec4 tailB = animalBone(6, 1.18f, -0.78f, 1.0f);

    // Graceful slender forest stag torso, warm cream belly & iconic white-tailed rump
    mb.addEllipsoid({0.0f, 1.10f,  0.16f}, {0.28f, 0.30f, 0.54f}, 10, 14, coatRusset, 0.015f, 701u, 0.76f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 1.08f, -0.40f}, {0.27f, 0.29f, 0.44f}, 10, 14, coatRusset * 0.96f, 0.015f, 702u, 0.74f, 0.96f, bodyB);
    mb.addEllipsoid({0.0f, 0.92f, -0.08f}, {0.21f, 0.15f, 0.56f},  8, 10, bellyCream, 0.01f, 703u, 0.72f, 0.92f, bodyB);
    mb.addEllipsoid({0.0f, 1.08f, -0.78f}, {0.16f, 0.16f, 0.10f},  6,  8, rumpWhite, 0.01f, 704u, 0.84f, 1.0f, bodyB);

    // 4 Delicate long articulated deer legs with dark hooves
    addOrganicLeg(mb, 1, -0.17f, 0.92f,  0.46f, 0.075f, 0.050f, 0.036f,  0.03f, coatRusset, coatRusset * 0.92f, hoofDark, 0.052f, 0.09f);
    addOrganicLeg(mb, 2,  0.17f, 0.92f,  0.46f, 0.075f, 0.050f, 0.036f,  0.03f, coatRusset, coatRusset * 0.92f, hoofDark, 0.052f, 0.09f);
    addOrganicLeg(mb, 3, -0.17f, 0.90f, -0.54f, 0.082f, 0.048f, 0.036f, -0.07f, coatRusset, coatRusset * 0.92f, hoofDark, 0.052f, 0.09f);
    addOrganicLeg(mb, 4,  0.17f, 0.90f, -0.54f, 0.082f, 0.048f, 0.036f, -0.07f, coatRusset, coatRusset * 0.92f, hoofDark, 0.052f, 0.09f);

    // Slender upright cervine neck, sculpted head, alert ears & branching multi-tine stag antlers!
    mb.addCylinder({0.0f, 1.18f, 0.48f}, {0.0f, 1.72f, 0.78f}, 0.15f, 0.095f, 10, coatRusset, false, true, 0.84f, 0.98f, 1.0f, neckB, neckB);
    mb.addEllipsoid({0.0f, 1.78f, 0.86f}, {0.11f, 0.12f, 0.17f}, 8, 10, coatRusset * 1.04f, 0.01f, 705u, 0.86f, 1.0f, neckB);
    mb.addCylinder({0.0f, 1.74f, 0.96f}, {0.0f, 1.66f, 1.24f}, 0.075f, 0.042f, 8, bellyCream, false, true, 0.86f, 1.0f, 1.0f, neckB, neckB);
    mb.addEllipsoid({0.0f, 1.67f, 1.25f}, {0.036f, 0.032f, 0.028f}, 6, 6, hoofDark, 0.0f, 1u, 0.88f, 1.0f, neckB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.14f, 1.90f, 0.78f}, {0.09f, 0.05f, 0.04f}, 6, 8, coatRusset, 0.01f, 706u, 0.86f, 1.0f, neckB);
        // Majestic branching stag antlers (main beam + brow tine + upper fork!)
        mb.addCylinder({sx * 0.06f, 1.88f, 0.84f}, {sx * 0.26f, 2.22f, 0.76f}, 0.024f, 0.016f, 6, antlerBone, true, false, 0.90f, 1.0f, 1.0f, neckB, neckB);
        mb.addCylinder({sx * 0.26f, 2.22f, 0.76f}, {sx * 0.36f, 2.52f, 0.92f}, 0.016f, 0.008f, 6, antlerBone, false, true, 0.92f, 1.0f, 1.0f, neckB, neckB);
        mb.addCylinder({sx * 0.16f, 2.05f, 0.80f}, {sx * 0.20f, 2.26f, 1.02f}, 0.014f, 0.006f, 6, antlerBone, false, true, 0.92f, 1.0f, 1.0f, neckB, neckB);
        mb.addCylinder({sx * 0.28f, 2.26f, 0.78f}, {sx * 0.18f, 2.48f, 0.72f}, 0.013f, 0.006f, 6, antlerBone, false, true, 0.92f, 1.0f, 1.0f, neckB, neckB);
    }

    // Fluffy white-tailed deer tail
    mb.addEllipsoid({0.0f, 1.12f, -0.88f}, {0.065f, 0.13f, 0.055f}, 6, 8, rumpWhite, 0.03f, 707u, 0.84f, 1.0f, tailB);
    return std::move(mb.data);
}

// ============================================================================
// 11b. Articulated GPU-Flapping Birds (City Pigeon & Coastal Seagull!)
//   boneData = (partId, pivotY, pivotZ, tipWeight):
//     0 = torso/tail/legs, 1 = left wing (-X), 2 = right wing (+X), 3 = head/neck
// ============================================================================
MeshData buildBirdPigeon() {
    MeshBuilder mb;
    const Vec3 slateGrey{0.50f, 0.53f, 0.58f};
    const Vec3 wingPale{0.64f, 0.67f, 0.72f};
    const Vec3 wingBar{0.14f, 0.15f, 0.18f};
    const Vec3 neckIridesc{0.20f, 0.44f, 0.38f}; // Iconic iridescent emerald-purple pigeon neck sheen!
    const Vec3 feetPink{0.78f, 0.34f, 0.32f};
    const Vec3 beakDark{0.20f, 0.20f, 0.22f};
    const Vec4 bodyB = animalBone(0, 0.20f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(3, 0.24f, 0.10f, 1.0f);

    // Plump dove body + tapered fanned dark-tipped tail
    mb.addEllipsoid({0.0f, 0.19f, 0.00f}, {0.088f, 0.092f, 0.165f}, 8, 12, slateGrey, 0.01f, 801u, 0.80f, 0.98f, bodyB);
    mb.addQuad({-0.05f, 0.17f, -0.14f}, {0.05f, 0.17f, -0.14f}, {0.08f, 0.15f, -0.32f}, {-0.08f, 0.15f, -0.32f},
               {0,0}, {1,0}, {1,1}, {0,1}, wingBar, 0.82f, 0.82f, 0.94f, 0.94f, {0,1,0}, bodyB);
    mb.addQuad({-0.08f, 0.15f, -0.32f}, {0.08f, 0.15f, -0.32f}, {0.05f, 0.17f, -0.14f}, {-0.05f, 0.17f, -0.14f},
               {0,0}, {1,0}, {1,1}, {0,1}, slateGrey * 0.85f, 0.76f, 0.76f, 0.84f, 0.84f, {0,-1,0}, bodyB);

    // Iridescent neck, rounded dove head & small dark beak (pecks & bobs on ground!)
    mb.addCylinder({0.0f, 0.22f, 0.10f}, {0.0f, 0.31f, 0.15f}, 0.058f, 0.044f, 10, neckIridesc, false, true, 0.86f, 1.0f, 1.0f, headB, headB);
    mb.addEllipsoid({0.0f, 0.34f, 0.17f}, {0.048f, 0.048f, 0.058f}, 8, 10, slateGrey * 0.88f, 0.0f, 1u, 0.88f, 1.0f, headB);
    mb.addCylinder({0.0f, 0.33f, 0.22f}, {0.0f, 0.31f, 0.285f}, 0.016f, 0.004f, 6, beakDark, false, true, 0.90f, 1.0f, 1.0f, headB, headB);

    // Coral-pink legs & feet
    for (float sx : {-0.032f, 0.032f}) {
        mb.addCylinder({sx, 0.0f, 0.00f}, {sx, 0.12f, -0.01f}, 0.009f, 0.011f, 6, feetPink, true, false, 0.82f, 0.94f, 1.0f, bodyB, bodyB);
        mb.addBox({sx - 0.016f, 0.0f, -0.015f}, {sx + 0.016f, 0.012f, 0.045f}, feetPink, 0.2f, 0.2f, 0.84f, 0.96f, true, bodyB);
    }

    // Spread sculpted double-sided wings with iconic black pigeon wing-bars (left=1, right=2)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        float s = (sideIdx == 0) ? -1.0f : 1.0f;
        int bId = (sideIdx == 0) ? 1 : 2;
        Vec4 bIn  = animalBone(bId, 0.22f, 0.02f, 0.35f);
        Vec4 bOut = animalBone(bId, 0.22f, 0.02f, 1.00f);
        // Inner covert wing panel (pale grey + dark bar)
        Vec3 i0{s * 0.06f, 0.225f,  0.09f}, i1{s * 0.22f, 0.235f,  0.06f};
        Vec3 i2{s * 0.22f, 0.220f, -0.10f}, i3{s * 0.06f, 0.215f, -0.12f};
        // Outer primary flight feathers (dark slate tips)
        Vec3 o1{s * 0.39f, 0.245f, -0.02f}, o2{s * 0.36f, 0.230f, -0.14f};
        // Top & bottom surfaces for crisp visibility from both ground & sky!
        mb.addQuad(i0, i1, i2, i3, {0,0}, {1,0}, {1,1}, {0,1}, wingPale, 0.86f, 0.92f, 0.90f, 0.84f, {0,1,0}, bIn);
        mb.addQuad(i3, i2, i1, i0, {0,0}, {1,0}, {1,1}, {0,1}, slateGrey * 0.88f, 0.78f, 0.84f, 0.84f, 0.78f, {0,-1,0}, bIn);
        mb.addQuad(i1, o1, o2, i2, {0,0}, {1,0}, {1,1}, {0,1}, wingBar * 1.45f, 0.90f, 0.96f, 0.94f, 0.88f, {0,1,0}, bOut);
        mb.addQuad(i2, o2, o1, i1, {0,0}, {1,0}, {1,1}, {0,1}, wingBar * 1.15f, 0.82f, 0.88f, 0.88f, 0.82f, {0,-1,0}, bOut);
    }
    return std::move(mb.data);
}

MeshData buildBirdGull() {
    MeshBuilder mb;
    const Vec3 gullWhite{0.96f, 0.97f, 0.98f};
    const Vec3 wingGrey{0.66f, 0.70f, 0.76f};
    const Vec3 tipBlack{0.12f, 0.13f, 0.16f};
    const Vec3 beakGold{0.96f, 0.74f, 0.14f};
    const Vec4 bodyB = animalBone(0, 0.22f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(3, 0.24f, 0.18f, 1.0f);

    // Sleek streamlined pure-white gull body, tail fan & yellow beak
    mb.addEllipsoid({0.0f, 0.22f, 0.00f}, {0.095f, 0.088f, 0.24f}, 8, 12, gullWhite, 0.005f, 901u, 0.86f, 1.0f, bodyB);
    mb.addEllipsoid({0.0f, 0.26f, 0.25f}, {0.062f, 0.060f, 0.082f}, 8, 10, gullWhite, 0.0f, 1u, 0.90f, 1.0f, headB);
    mb.addCylinder({0.0f, 0.25f, 0.32f}, {0.0f, 0.23f, 0.44f}, 0.022f, 0.005f, 6, beakGold, false, true, 0.94f, 1.0f, 1.0f, headB, headB);
    mb.addQuad({-0.06f, 0.21f, -0.22f}, {0.06f, 0.21f, -0.22f}, {0.13f, 0.21f, -0.44f}, {-0.13f, 0.21f, -0.44f},
               {0,0}, {1,0}, {1,1}, {0,1}, gullWhite, 0.88f, 0.88f, 0.96f, 0.96f, {0,1,0}, bodyB);
    mb.addQuad({-0.13f, 0.21f, -0.44f}, {0.13f, 0.21f, -0.44f}, {0.06f, 0.21f, -0.22f}, {-0.06f, 0.21f, -0.22f},
               {0,0}, {1,0}, {1,1}, {0,1}, gullWhite * 0.92f, 0.82f, 0.82f, 0.88f, 0.88f, {0,-1,0}, bodyB);

    // Long graceful gull-cambered soaring wings (~1.34m wingspan) with grey mantle & crisp black tips!
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        float s = (sideIdx == 0) ? -1.0f : 1.0f;
        int bId = (sideIdx == 0) ? 1 : 2;
        Vec4 bIn  = animalBone(bId, 0.23f, 0.04f, 0.35f);
        Vec4 bOut = animalBone(bId, 0.23f, 0.04f, 1.00f);
        Vec3 i0{s * 0.06f, 0.235f,  0.12f}, i1{s * 0.36f, 0.285f,  0.07f};
        Vec3 i2{s * 0.36f, 0.270f, -0.10f}, i3{s * 0.06f, 0.225f, -0.12f};
        Vec3 o1{s * 0.68f, 0.245f, -0.05f}, o2{s * 0.62f, 0.235f, -0.16f};
        mb.addQuad(i0, i1, i2, i3, {0,0}, {1,0}, {1,1}, {0,1}, wingGrey, 0.90f, 0.95f, 0.92f, 0.88f, {0,1,0}, bIn);
        mb.addQuad(i3, i2, i1, i0, {0,0}, {1,0}, {1,1}, {0,1}, gullWhite * 0.94f, 0.84f, 0.88f, 0.88f, 0.84f, {0,-1,0}, bIn);
        mb.addQuad(i1, o1, o2, i2, {0,0}, {1,0}, {1,1}, {0,1}, tipBlack, 0.92f, 0.98f, 0.96f, 0.90f, {0,1,0}, bOut);
        mb.addQuad(i2, o2, o1, i1, {0,0}, {1,0}, {1,1}, {0,1}, tipBlack * 1.2f, 0.86f, 0.90f, 0.90f, 0.86f, {0,-1,0}, bOut);
    }
    return std::move(mb.data);
}

// ============================================================================
// 11b. Additional Tree Species: Weeping Willow, Silver Birch, Cypress & Blossom
// ============================================================================
MeshData buildWillowTrunk() {
    MeshBuilder mb;
    const Vec3 bark{0.34f, 0.27f, 0.20f};
    const Vec3 barkDark{0.25f, 0.20f, 0.15f};
    // Flared root buttresses + stout gnarled curving trunk + 5 arching main limbs
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.14f, 2.8f, 0.08f}, 0.56f, 0.38f, 10, barkDark, false, false, 0.58f, 0.86f, 2.0f);
    mb.addCylinder({0.14f, 2.8f, 0.08f}, {0.06f, 5.2f, -0.05f}, 0.38f, 0.24f, 10, bark, false, true, 0.72f, 0.94f, 2.0f);
    for (int i = 0; i < 5; ++i) {
        float a = float(i) * (TWO_PI / 5.0f) + 0.3f;
        Vec3 dir{std::cos(a), 0.0f, std::sin(a)};
        mb.addCylinder({0.0f, 0.1f, 0.0f}, dir * 0.85f + Vec3{0.0f, 0.0f, 0.0f}, 0.24f, 0.10f, 7, barkDark, false, true, 0.52f, 0.78f);
        Vec3 limbMid = Vec3{0.08f, 4.4f, 0.0f} + dir * 1.45f + Vec3{0.0f, 1.35f, 0.0f};
        Vec3 limbTip = limbMid + dir * 1.65f + Vec3{0.0f, 0.35f, 0.0f};
        mb.addCylinder({0.08f, 4.4f, 0.0f}, limbMid, 0.20f, 0.12f, 8, bark, false, false, 0.76f, 0.92f);
        mb.addCylinder(limbMid, limbTip, 0.12f, 0.06f, 7, bark * 1.05f, false, true, 0.82f, 0.96f);
    }
    return std::move(mb.data);
}

MeshData buildWillowCanopy() {
    MeshBuilder mb;
    const Vec3 willowTop{0.44f, 0.64f, 0.26f};
    const Vec3 willowMid{0.34f, 0.56f, 0.22f};
    const Vec3 willowDrape{0.28f, 0.49f, 0.19f};
    // Lush umbrella crown dome
    mb.addEllipsoid({0.0f, 6.4f, 0.0f}, {3.35f, 1.85f, 3.35f}, 10, 14, willowTop, 0.14f, 4101, 0.68f, 1.00f);
    mb.addEllipsoid({0.0f, 5.5f, 0.0f}, {3.85f, 1.40f, 3.85f}, 9, 14, willowMid, 0.12f, 4107, 0.64f, 0.95f);
    // 12 graceful cascading weeping willow foliage curtains hanging from y=5.8m down to y=1.35m!
    for (int i = 0; i < 12; ++i) {
        float a = float(i) * (TWO_PI / 12.0f) + 0.15f;
        float r = (i % 2 == 0) ? 3.15f : 2.55f;
        float botY = (i % 3 == 0) ? 1.25f : ((i % 3 == 1) ? 1.75f : 2.15f);
        Vec3 topP{std::cos(a) * r, 5.75f, std::sin(a) * r};
        Vec3 botP{std::cos(a) * (r + 0.42f), botY, std::sin(a) * (r + 0.42f)};
        mb.addCylinder(botP, topP, 0.48f, 0.82f, 7, (i & 1) ? willowDrape : willowMid, true, true, 0.60f, 0.94f);
    }
    return std::move(mb.data);
}

MeshData buildBirchTrunk() {
    MeshBuilder mb;
    const Vec3 whiteBark{0.88f, 0.86f, 0.81f};
    const Vec3 darkBand{0.24f, 0.22f, 0.20f};
    // Twin slender papery white birch stems with dark horizontal bark knots/lenticels
    mb.addCylinder({-0.08f, 0.0f, 0.0f}, {-0.26f, 4.6f, 0.14f}, 0.21f, 0.12f, 10, whiteBark, false, false, 0.72f, 0.96f, 2.0f);
    mb.addCylinder({-0.26f, 4.6f, 0.14f}, {-0.38f, 8.6f, 0.22f}, 0.12f, 0.04f, 8, whiteBark, false, true, 0.82f, 1.00f, 2.0f);
    mb.addCylinder({0.14f, 0.0f, -0.04f}, {0.42f, 4.2f, -0.18f}, 0.17f, 0.09f, 9, whiteBark * 0.96f, false, false, 0.72f, 0.95f, 2.0f);
    mb.addCylinder({0.42f, 4.2f, -0.18f}, {0.58f, 7.6f, -0.28f}, 0.09f, 0.035f, 7, whiteBark, false, true, 0.82f, 0.98f, 2.0f);
    // Signature dark charcoal bark rings at base & knots
    for (float y : {0.35f, 1.45f, 2.85f, 4.15f}) {
        float t = y / 4.6f;
        Vec3 c{-0.08f - 0.18f * t, y, 0.14f * t};
        float r = lerpf(0.22f, 0.13f, t);
        mb.addCylinder(c - Vec3{0.0f, 0.07f, 0.0f}, c + Vec3{0.0f, 0.07f, 0.0f}, r, r, 9, darkBand, false, false, 0.68f, 0.84f);
    }
    return std::move(mb.data);
}

MeshData buildBirchCanopy() {
    MeshBuilder mb;
    const Vec3 leafLight{0.78f, 0.76f, 0.28f}; // Warm sunlit golden-birch leaves (modulates with tint!)
    const Vec3 leafRich{0.66f, 0.68f, 0.24f};
    // Airy multi-cluster delicate layered birch crown
    mb.addEllipsoid({-0.35f, 8.2f,  0.20f}, {1.65f, 1.45f, 1.55f}, 9, 12, leafLight, 0.18f, 4201, 0.70f, 1.00f);
    mb.addEllipsoid({ 0.55f, 7.2f, -0.28f}, {1.55f, 1.35f, 1.48f}, 9, 12, leafRich,  0.18f, 4211, 0.66f, 0.98f);
    mb.addEllipsoid({-0.85f, 6.2f,  0.65f}, {1.45f, 1.15f, 1.35f}, 8, 11, leafLight * 0.94f, 0.16f, 4219, 0.62f, 0.94f);
    mb.addEllipsoid({ 0.85f, 5.6f,  0.48f}, {1.35f, 1.10f, 1.30f}, 8, 11, leafRich * 0.92f,  0.16f, 4229, 0.60f, 0.92f);
    mb.addEllipsoid({ 0.05f, 5.1f, -0.82f}, {1.40f, 1.05f, 1.25f}, 8, 11, leafLight * 0.90f, 0.16f, 4241, 0.58f, 0.90f);
    return std::move(mb.data);
}

MeshData buildCypressTrunk() {
    MeshBuilder mb;
    const Vec3 bark{0.36f, 0.26f, 0.19f};
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 3.2f, 0.0f}, 0.24f, 0.16f, 9, bark, false, true, 0.64f, 0.90f, 1.8f);
    return std::move(mb.data);
}

MeshData buildCypressCanopy() {
    MeshBuilder mb;
    const Vec3 deepGreen{0.14f, 0.34f, 0.16f};
    const Vec3 midGreen{0.18f, 0.42f, 0.20f};
    const Vec3 tipGreen{0.24f, 0.49f, 0.24f};
    // Tall slender Mediterranean/Tuscan columnar spire (y = 1.4m .. 11.8m, narrow radius ~1.15m!)
    mb.addEllipsoid({0.0f, 3.4f, 0.0f}, {1.12f, 2.25f, 1.12f}, 9, 12, deepGreen, 0.10f, 4301, 0.60f, 0.92f);
    mb.addEllipsoid({0.0f, 6.2f, 0.0f}, {0.98f, 2.55f, 0.98f}, 9, 12, midGreen,  0.10f, 4313, 0.68f, 0.96f);
    mb.addEllipsoid({0.0f, 8.9f, 0.0f}, {0.72f, 2.20f, 0.72f}, 9, 11, midGreen * 1.06f, 0.10f, 4327, 0.76f, 0.98f);
    mb.addCylinder({0.0f, 9.6f, 0.0f}, {0.0f, 12.1f, 0.0f}, 0.56f, 0.05f, 9, tipGreen, false, true, 0.84f, 1.00f);
    return std::move(mb.data);
}

MeshData buildBlossomTrunk() {
    MeshBuilder mb;
    const Vec3 cherryBark{0.34f, 0.23f, 0.20f};
    // Sculpted wide-spreading ornamental cherry/jacaranda/maple trunk & 4 angled boughs
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.10f, 2.7f, 0.05f}, 0.38f, 0.26f, 10, cherryBark, false, false, 0.62f, 0.88f, 2.0f);
    for (int i = 0; i < 4; ++i) {
        float a = float(i) * HALF_PI + 0.42f;
        Vec3 d{std::cos(a), 0.0f, std::sin(a)};
        Vec3 pMid = Vec3{0.10f, 2.55f, 0.05f} + d * 1.15f + Vec3{0.0f, 1.35f, 0.0f};
        Vec3 pTip = pMid + d * 1.15f + Vec3{0.0f, 0.75f, 0.0f};
        mb.addCylinder({0.10f, 2.55f, 0.05f}, pMid, 0.20f, 0.11f, 8, cherryBark, false, false, 0.74f, 0.92f);
        mb.addCylinder(pMid, pTip, 0.11f, 0.05f, 7, cherryBark * 1.06f, false, true, 0.82f, 0.96f);
    }
    return std::move(mb.data);
}

MeshData buildBlossomCanopy() {
    MeshBuilder mb;
    // Neutral bright floral/autumn foliage base so per-instance tint creates pink sakura, lilac jacaranda, or crimson maple!
    const Vec3 petalTop{0.96f, 0.88f, 0.92f};
    const Vec3 petalMid{0.88f, 0.78f, 0.84f};
    mb.addEllipsoid({ 0.00f, 5.75f,  0.00f}, {2.45f, 1.45f, 2.45f}, 10, 14, petalTop, 0.15f, 4401, 0.72f, 1.00f);
    mb.addEllipsoid({ 1.65f, 4.75f,  1.15f}, {1.85f, 1.15f, 1.75f}, 9, 12, petalMid, 0.15f, 4409, 0.66f, 0.96f);
    mb.addEllipsoid({-1.65f, 4.85f,  1.10f}, {1.80f, 1.15f, 1.80f}, 9, 12, petalTop * 0.96f, 0.15f, 4421, 0.66f, 0.96f);
    mb.addEllipsoid({-1.25f, 4.70f, -1.55f}, {1.85f, 1.15f, 1.75f}, 9, 12, petalMid, 0.15f, 4441, 0.64f, 0.95f);
    mb.addEllipsoid({ 1.35f, 4.80f, -1.45f}, {1.80f, 1.15f, 1.80f}, 9, 12, petalTop * 0.95f, 0.15f, 4451, 0.66f, 0.96f);
    return std::move(mb.data);
}

// ============================================================================
// 11c. Grand Theft City Police Precinct HQ (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y)
//      Limestone civic facade, dark-navy police frieze & badge crest, grand portico,
//      side sally-port garage bays, and flat rooftop 'H' Helipad!
// ============================================================================
MeshData buildPoliceStation() {
    MeshBuilder mb;
    const Vec3 stoneLight{0.84f, 0.85f, 0.87f};
    const Vec3 stoneBase{0.58f, 0.60f, 0.64f};
    const Vec3 policeNavy{0.10f, 0.22f, 0.44f};
    const Vec3 policeBlue{0.14f, 0.44f, 0.88f};
    const Vec3 goldBadge{0.96f, 0.78f, 0.22f};
    const Vec3 darkSteel{0.16f, 0.19f, 0.24f};
    const Vec3 helipadDeck{0.26f, 0.28f, 0.32f};
    const Vec3 padWhite{0.94f, 0.95f, 0.97f};
    const Vec4 trim = solidTrimBone();

    // 1. Walk-in Furnished Police HQ Precinct Lobby (y in [0, 0.30], doorHalfW = 0.15, theme = 4!)
    addExteriorGroundFloorWalls(mb, -0.48f, 0.48f, -0.46f, 0.42f, 0.400f, 0.00f, 0.300f, 0.15f,
                                stoneLight, 3.0f, 3.0f, 0.7f, rigidBone(), policeNavy, 0.74f, 0.96f);
    addWalkInGroundFloor(mb, -0.460f, 0.460f, -0.440f, 0.400f, 0.00f, 0.300f, 0.15f,
                         {0.46f, 0.49f, 0.54f}, {0.90f, 0.91f, 0.93f}, {0.96f, 0.97f, 0.98f}, 4);
    // Exterior granite plinth skirt wrapping sides/back & front flanks (cleanly outside +/-0.15 doorway!)
    mb.addBox({-0.50f, 0.00f, -0.50f}, {-0.478f, 0.11f, 0.46f}, stoneBase, 2.0f, 0.5f, 0.68f, 0.92f, false, trim);
    mb.addBox({ 0.478f, 0.00f, -0.50f}, { 0.50f,  0.11f, 0.46f}, stoneBase, 2.0f, 0.5f, 0.68f, 0.92f, false, trim);
    mb.addBox({-0.48f, 0.00f, -0.50f}, { 0.48f,  0.11f, -0.458f}, stoneBase, 2.0f, 0.5f, 0.68f, 0.92f, false, trim);
    // Upper 2-story precinct block (y in [0.302, 0.84], exterior windows intact!)
    mb.addArchitecturalBox({-0.48f, 0.302f, -0.46f}, {0.48f, 0.84f, 0.42f}, stoneLight, 3.0f, 3.0f, 1.5f, 0.78f, 0.98f, false);

    // 2. Iconic dark-navy Police Precinct frieze band & overhanging civic cornice around entire roofline
    mb.addBox({-0.50f, 0.83f, -0.49f}, {0.50f, 0.93f, 0.45f}, policeNavy, 4.0f, 0.5f, 0.80f, 0.98f, true, trim);
    mb.addBox({-0.51f, 0.93f, -0.50f}, {0.51f, 0.98f, 0.46f}, stoneLight * 0.95f, 4.0f, 0.3f, 0.84f, 1.00f, true, trim);
    // Crisp bright cobalt-blue police stripe running along the upper fascia
    mb.addBox({-0.505f, 0.865f, -0.495f}, {0.505f, 0.895f, 0.455f}, policeBlue, 4.0f, 0.2f, 0.92f, 1.00f, true, trim);

    // 3. Grand Front Portico (+Z face): flush walk-in stone terrace, 4 fluted civic columns, portico canopy & golden star shield crest!
    mb.addBox({-0.29f, 0.00f, 0.42f}, {0.29f, 0.014f, 0.54f}, stoneBase * 1.15f, 2.0f, 0.3f, 0.76f, 0.96f, false, trim);
    // 4 Civic Portico Columns (spaced cleanly outside +/-0.15 walk-in doorway!) + Blue-trimmed Portico Roof + Gold Shield Crest
    for (float cx : {-0.26f, -0.175f, 0.175f, 0.26f}) {
        mb.addCylinder({cx, 0.014f, 0.475f}, {cx, 0.52f, 0.475f}, 0.022f, 0.019f, 10, stoneLight, false, false, 0.80f, 0.98f, 1.0f, trim, trim);
    }
    mb.addBox({-0.29f, 0.51f, 0.41f}, {0.29f, 0.60f, 0.52f}, policeNavy, 2.0f, 0.4f, 0.84f, 1.00f, true, trim);
    mb.addBox({-0.30f, 0.59f, 0.405f}, {0.30f, 0.625f, 0.53f}, stoneLight, 2.0f, 0.2f, 0.88f, 1.00f, true, trim);
    // Golden 5-point Police Shield Emblem centered on portico fascia
    mb.addBox({-0.048f, 0.525f, 0.515f}, {0.048f, 0.585f, 0.536f}, goldBadge, 0.4f, 0.4f, 0.94f, 1.00f, true, trim);

    // 4. Side Sally-Port Tactical Garage Bays (+X and -X ground floor roll-up doors)
    for (float sx : {-1.0f, 1.0f}) {
        float xOuter = sx * 0.485f;
        float xInner = sx * 0.472f;
        for (float bz : {-0.22f, 0.12f}) {
            mb.addBox({std::min(xInner, xOuter), 0.02f, bz - 0.10f}, {std::max(xInner, xOuter), 0.34f, bz + 0.10f}, darkSteel, 1.0f, 1.5f, 0.72f, 0.90f, false, trim);
        }
    }

    // 5. Flat Rooftop Helipad Deck (y = 0.98..1.00) with crisp painted White Circle & 'H' Marking!
    mb.addBox({-0.46f, 0.975f, -0.44f}, {0.46f, 1.00f, 0.40f}, helipadDeck, 3.0f, 3.0f, 0.88f, 1.00f, false, trim);
    // Circular painted helipad ring (16 segments around center (0, 1.003, -0.02), radius 0.28)
    constexpr int kRingSegs = 20;
    const float rIn = 0.255f, rOut = 0.295f, py = 1.004f, pcz = -0.02f;
    for (int i = 0; i < kRingSegs; ++i) {
        float a0 = (TWO_PI * float(i)) / float(kRingSegs);
        float a1 = (TWO_PI * float(i + 1)) / float(kRingSegs);
        Vec3 p0{std::cos(a0) * rIn,  py, pcz + std::sin(a0) * rIn};
        Vec3 p1{std::cos(a0) * rOut, py, pcz + std::sin(a0) * rOut};
        Vec3 p2{std::cos(a1) * rOut, py, pcz + std::sin(a1) * rOut};
        Vec3 p3{std::cos(a1) * rIn,  py, pcz + std::sin(a1) * rIn};
        mb.addQuad(p0, p1, p2, p3, {0,0}, {1,0}, {1,1}, {0,1}, goldBadge, 0.95f, 0.95f, 0.95f, 0.95f, {0,1,0}, trim);
    }
    // Crisp bold white 'H' in center of helipad
    mb.addBox({-0.115f, 1.001f, pcz - 0.145f}, {-0.068f, 1.006f, pcz + 0.145f}, padWhite, 0.4f, 1.0f, 0.96f, 1.00f, false, trim);
    mb.addBox({ 0.068f, 1.001f, pcz - 0.145f}, { 0.115f, 1.006f, pcz + 0.145f}, padWhite, 0.4f, 1.0f, 0.96f, 1.00f, false, trim);
    mb.addBox({-0.075f, 1.001f, pcz - 0.028f}, { 0.075f, 1.006f, pcz + 0.028f}, padWhite, 0.8f, 0.3f, 0.96f, 1.00f, false, trim);
    // Rooftop comms antenna & HVAC equipment tucked at rear corner
    mb.addCylinder({-0.38f, 0.98f, -0.36f}, {-0.38f, 1.32f, -0.36f}, 0.014f, 0.004f, 8, darkSteel, false, true, 0.85f, 1.00f, 1.0f, trim, trim);
    mb.addBox({0.26f, 0.98f, -0.40f}, {0.42f, 1.07f, -0.28f}, stoneBase, 0.6f, 0.4f, 0.82f, 0.96f, true, trim);
    return std::move(mb.data);
}

// ============================================================================
// 11d. Beachfront Amusement Park Rides: Ferris Wheel, Carousel, Coaster, Drop Tower & Booths
// ============================================================================
MeshData buildFerrisWheelFrame() {
    MeshBuilder mb;
    const Vec3 steelWhite{0.90f, 0.92f, 0.95f};
    const Vec3 steelRed{0.84f, 0.16f, 0.18f};
    const Vec3 deckWood{0.58f, 0.42f, 0.28f};
    const Vec3 concrete{0.66f, 0.66f, 0.68f};
    const Vec4 trim = solidTrimBone();
    // Axle sits at (0, 20.5m, 0) in local mesh meters! Twin heavy A-frames at Z = +/- 2.85m
    const float axleY = 20.5f;
    for (float sz : {-2.85f, 2.85f}) {
        // Concrete footing pads
        mb.addBox({-11.2f, 0.0f, sz - 1.3f}, {-8.2f, 0.75f, sz + 1.3f}, concrete, 1.0f, 0.5f, 0.72f, 0.94f, false, trim);
        mb.addBox({  8.2f, 0.0f, sz - 1.3f}, {11.2f, 0.75f, sz + 1.3f}, concrete, 1.0f, 0.5f, 0.72f, 0.94f, false, trim);
        // Slanted heavy steel A-frame legs
        mb.addCylinder({-9.6f, 0.6f, sz}, {0.0f, axleY, sz}, 0.56f, 0.36f, 10, steelWhite, false, true, 0.78f, 0.98f, 1.0f, trim, trim);
        mb.addCylinder({ 9.6f, 0.6f, sz}, {0.0f, axleY, sz}, 0.56f, 0.36f, 10, steelWhite, false, true, 0.78f, 0.98f, 1.0f, trim, trim);
        // Mid horizontal tie beam
        mb.addCylinder({-5.2f, 9.8f, sz}, {5.2f, 9.8f, sz}, 0.24f, 0.24f, 8, steelRed, false, false, 0.80f, 0.96f, 1.0f, trim, trim);
    }
    // Central main steel axle & hub housing
    mb.addCylinder({0.0f, axleY, -3.4f}, {0.0f, axleY, 3.4f}, 0.62f, 0.62f, 14, steelRed, true, true, 0.84f, 1.00f, 1.0f, trim, trim);
    // Raised boardwalk loading deck & entry stairs beneath the wheel
    mb.addBox({-6.5f, 0.0f, -4.4f}, {6.5f, 1.15f, 4.4f}, deckWood, 3.0f, 2.0f, 0.74f, 0.96f, false, trim);
    mb.addBox({-4.2f, 0.0f,  4.4f}, {4.2f, 0.55f, 6.2f}, deckWood * 0.94f, 2.0f, 0.8f, 0.76f, 0.96f, false, trim);
    return std::move(mb.data);
}

MeshData buildFerrisWheelRim() {
    MeshBuilder mb;
    const Vec3 rimWhite{0.94f, 0.95f, 0.98f};
    const Vec3 spokeCyan{0.18f, 0.74f, 0.96f};
    const Vec3 hubGold{0.96f, 0.78f, 0.22f};
    const Vec4 trim = solidTrimBone();
    // Centered at origin (axle at 0,0,0), rotates in XY plane around Z axis! Radius = 16.5m!
    constexpr int kSpokes = 14;
    const float rOuter = 16.5f;
    const float rInner = 12.2f;
    // Hub star disc
    mb.addCylinder({0.0f, 0.0f, -1.6f}, {0.0f, 0.0f, 1.6f}, 1.85f, 1.85f, 16, hubGold, true, true, 0.86f, 1.00f, 1.0f, trim, trim);
    for (int i = 0; i < kSpokes; ++i) {
        float a0 = (TWO_PI * float(i)) / float(kSpokes);
        float a1 = (TWO_PI * float(i + 1)) / float(kSpokes);
        Vec3 o0{std::cos(a0) * rOuter, std::sin(a0) * rOuter, 0.0f};
        Vec3 o1{std::cos(a1) * rOuter, std::sin(a1) * rOuter, 0.0f};
        Vec3 in0{std::cos(a0) * rInner, std::sin(a0) * rInner, 0.0f};
        Vec3 in1{std::cos(a1) * rInner, std::sin(a1) * rInner, 0.0f};
        for (float sz : {-1.45f, 1.45f}) {
            Vec3 zOff{0.0f, 0.0f, sz};
            // Radial steel spokes
            mb.addCylinder(zOff, o0 + zOff, 0.14f, 0.11f, 7, spokeCyan, false, false, 0.82f, 0.98f, 1.0f, trim, trim);
            // Outer & inner rim chords
            mb.addCylinder(o0 + zOff, o1 + zOff, 0.24f, 0.24f, 8, rimWhite, false, false, 0.86f, 1.00f, 1.0f, trim, trim);
            mb.addCylinder(in0 + zOff, in1 + zOff, 0.16f, 0.16f, 7, hubGold, false, false, 0.84f, 0.98f, 1.0f, trim, trim);
        }
        // Horizontal gondola pivot bar bridging front & back rims at outer radius!
        mb.addCylinder(o0 + Vec3{0.0f, 0.0f, -1.45f}, o0 + Vec3{0.0f, 0.0f, 1.45f}, 0.10f, 0.10f, 7, hubGold, false, false, 0.85f, 1.00f, 1.0f, trim, trim);
    }
    return std::move(mb.data);
}

MeshData buildFerrisGondola() {
    MeshBuilder mb;
    // Pivot point is at (0, 0, 0) (the rim crossbar); cabin hangs down to y = -2.45m so riders sit upright at y = -2.15m!
    const Vec3 bodyPaint{0.96f, 0.96f, 0.96f}; // Tinted brightly per gondola instance!
    const Vec3 metalBar{0.82f, 0.84f, 0.88f};
    const Vec3 seatPad{0.26f, 0.22f, 0.24f};
    const Vec4 trim = solidTrimBone();
    // Twin vertical hanger arms + small canopy roof
    for (float sz : {-0.92f, 0.92f}) {
        mb.addCylinder({0.0f, 0.0f, sz}, {0.0f, -1.35f, sz}, 0.06f, 0.06f, 7, metalBar, true, false, 0.84f, 0.98f, 1.0f, trim, trim);
    }
    mb.addBox({-0.88f, -0.45f, -1.02f}, {0.88f, -0.32f, 1.02f}, bodyPaint * 0.92f, 1.0f, 1.0f, 0.86f, 1.00f, true, trim);
    // Open-sided carnival gondola tub (low walls so seated riders are clearly visible!)
    mb.addBox({-0.84f, -2.45f, -0.96f}, {0.84f, -2.28f, 0.96f}, seatPad, 1.0f, 1.0f, 0.72f, 0.92f, true, trim);
    mb.addBox({-0.86f, -2.30f, -0.98f}, {0.86f, -1.62f, -0.84f}, bodyPaint, 1.0f, 0.6f, 0.80f, 0.98f, true, trim);
    mb.addBox({-0.86f, -2.30f,  0.84f}, {0.86f, -1.62f,  0.98f}, bodyPaint, 1.0f, 0.6f, 0.80f, 0.98f, true, trim);
    mb.addBox({-0.86f, -2.30f, -0.84f}, {-0.74f, -1.68f, 0.84f}, bodyPaint * 0.94f, 1.0f, 0.6f, 0.80f, 0.98f, true, trim);
    mb.addBox({ 0.74f, -2.30f, -0.84f}, { 0.86f, -1.68f, 0.84f}, bodyPaint * 0.94f, 1.0f, 0.6f, 0.80f, 0.98f, true, trim);
    // Bench seat & corner roof posts
    mb.addBox({-0.68f, -2.28f, -0.62f}, {0.68f, -2.02f, 0.62f}, seatPad * 1.25f, 1.0f, 0.6f, 0.78f, 0.94f, true, trim);
    for (float sx : {-0.78f, 0.78f}) {
        for (float sz : {-0.88f, 0.88f}) {
            mb.addCylinder({sx, -1.68f, sz}, {sx, -0.44f, sz}, 0.04f, 0.04f, 6, metalBar, false, false, 0.84f, 0.98f, 1.0f, trim, trim);
        }
    }
    return std::move(mb.data);
}

MeshData buildCarouselCanopy() {
    MeshBuilder mb;
    const Vec3 tentRed{0.88f, 0.14f, 0.18f};
    const Vec3 tentCream{0.98f, 0.95f, 0.86f};
    const Vec3 goldTrim{0.96f, 0.78f, 0.22f};
    const Vec3 deckWood{0.62f, 0.44f, 0.26f};
    const Vec4 trim = solidTrimBone();
    // Raised circular carousel platform (R = 9.0m, y = 0..0.65m) + ornate central mirror column + striped conical tent (y = 4.6..8.8m)
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 0.62f, 0.0f}, 9.2f, 9.0f, 24, deckWood, false, true, 0.74f, 0.96f, 3.0f, trim, trim);
    mb.addCylinder({0.0f, 0.62f, 0.0f}, {0.0f, 4.85f, 0.0f}, 1.95f, 1.75f, 16, goldTrim, false, false, 0.82f, 0.98f, 2.0f, trim, trim);
    // 16 alternating red & cream tent roof wedges + scalloped cornice rim
    constexpr int kWedges = 16;
    const float rRoof = 9.4f, yBase = 4.65f, yPeak = 8.95f;
    for (int i = 0; i < kWedges; ++i) {
        float a0 = (TWO_PI * float(i)) / float(kWedges);
        float a1 = (TWO_PI * float(i + 1)) / float(kWedges);
        Vec3 c0{std::cos(a0) * rRoof, yBase, std::sin(a0) * rRoof};
        Vec3 c1{std::cos(a1) * rRoof, yBase, std::sin(a1) * rRoof};
        Vec3 pk{0.0f, yPeak, 0.0f};
        Vec3 col = (i & 1) ? tentCream : tentRed;
        mb.addTri(c0, pk, c1, {0,0}, {0.5f,1}, {1,0}, col, 0.84f, 1.00f, 0.84f, Vec3(0.0f), trim);
        // Underside ceiling & vertical decorative scalloped valance band
        mb.addTri(c1, pk, c0, {1,0}, {0.5f,1}, {0,0}, tentCream * 0.85f, 0.72f, 0.88f, 0.72f, Vec3(0.0f), trim);
        Vec3 v0 = c0 - Vec3{0.0f, 0.62f, 0.0f};
        Vec3 v1 = c1 - Vec3{0.0f, 0.62f, 0.0f};
        mb.addQuad(v0, c0, c1, v1, {0,0}, {0,1}, {1,1}, {1,0}, (i & 1) ? goldTrim : tentRed, 0.84f, 0.96f, 0.96f, 0.84f, Vec3(0.0f), trim);
    }
    // Golden crown spire at top of tent
    mb.addCylinder({0.0f, yPeak - 0.1f, 0.0f}, {0.0f, yPeak + 1.85f, 0.0f}, 0.24f, 0.04f, 10, goldTrim, false, true, 0.90f, 1.00f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildCarouselHorse() {
    MeshBuilder mb;
    const Vec3 horsePaint{0.96f, 0.95f, 0.94f}; // Tinted brightly per horse!
    const Vec3 saddleCol{0.82f, 0.16f, 0.20f};
    const Vec3 brassPole{0.94f, 0.76f, 0.24f};
    const Vec4 trim = solidTrimBone();
    // Vertical brass pole spanning y = -0.6..+3.8m so it stays anchored between floor & canopy while bobbing!
    mb.addCylinder({0.0f, -0.65f, 0.0f}, {0.0f, 3.85f, 0.0f}, 0.045f, 0.045f, 8, brassPole, false, false, 0.84f, 0.98f, 1.0f, trim, trim);
    // Sculpted prancing wooden horse centered at y = 1.05m facing +Z
    mb.addEllipsoid({0.0f, 1.08f, 0.0f}, {0.28f, 0.30f, 0.68f}, 8, 10, horsePaint, 0.0f, 4501, 0.80f, 0.98f, trim);
    mb.addBox({-0.27f, 1.24f, -0.22f}, {0.27f, 1.40f, 0.22f}, saddleCol, 0.5f, 0.5f, 0.84f, 1.00f, true, trim);
    // Arched neck & head + flowing mane + tail
    mb.addCylinder({0.0f, 1.18f, 0.48f}, {0.0f, 1.72f, 0.76f}, 0.19f, 0.13f, 8, horsePaint, false, true, 0.82f, 0.98f, 1.0f, trim, trim);
    mb.addCylinder({0.0f, 1.70f, 0.72f}, {0.0f, 1.56f, 1.12f}, 0.14f, 0.08f, 8, horsePaint, false, true, 0.84f, 1.00f, 1.0f, trim, trim);
    mb.addCylinder({0.0f, 1.08f, -0.62f}, {0.0f, 0.62f, -0.96f}, 0.09f, 0.04f, 7, brassPole, false, true, 0.78f, 0.95f, 1.0f, trim, trim);
    // 4 prancing legs
    mb.addCylinder({-0.16f, 0.95f,  0.42f}, {-0.18f, 0.42f,  0.76f}, 0.065f, 0.045f, 7, horsePaint * 0.94f, false, true, 0.78f, 0.94f, 1.0f, trim, trim);
    mb.addCylinder({ 0.16f, 0.95f,  0.42f}, { 0.18f, 0.36f,  0.64f}, 0.065f, 0.045f, 7, horsePaint * 0.94f, false, true, 0.78f, 0.94f, 1.0f, trim, trim);
    mb.addCylinder({-0.16f, 0.95f, -0.44f}, {-0.18f, 0.32f, -0.68f}, 0.070f, 0.045f, 7, horsePaint * 0.94f, false, true, 0.78f, 0.94f, 1.0f, trim, trim);
    mb.addCylinder({ 0.16f, 0.95f, -0.44f}, { 0.18f, 0.35f, -0.74f}, 0.070f, 0.045f, 7, horsePaint * 0.94f, false, true, 0.78f, 0.94f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildCoasterPillar() {
    MeshBuilder mb;
    // Unit-normalized [0..1] Y steel tube / cross-tie segment (scaled freely for both track spine & vertical supports!)
    const Vec3 steel{0.94f, 0.94f, 0.96f};
    const Vec4 trim = solidTrimBone();
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.50f, 0.50f, 10, steel, true, true, 0.80f, 0.98f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildCoasterCar() {
    MeshBuilder mb;
    const Vec3 shellCol{0.96f, 0.96f, 0.98f}; // Tinted brightly per car!
    const Vec3 seatDark{0.18f, 0.18f, 0.22f};
    const Vec3 chromeBar{0.84f, 0.86f, 0.90f};
    const Vec4 trim = solidTrimBone();
    // Sleek open-top 2-seat coaster car (length 2.5m along Z, width 1.65m along X, sits above rails at y=0..1.1m)
    mb.addBox({-0.80f, 0.14f, -1.18f}, {0.80f, 0.32f, 1.18f}, seatDark, 1.0f, 1.0f, 0.72f, 0.92f, true, trim);
    // Aerodynamic front nose fairing & rear backrest
    mb.addFrustum(0.0f, 1.08f, 0.22f, 0.92f, 0.82f, 0.36f, 0.64f, 0.18f, shellCol, 1.0f, 0.6f, 0.84f, 1.00f, true, true, trim);
    mb.addBox({-0.82f, 0.26f, -1.20f}, {0.82f, 1.05f, -0.96f}, shellCol, 1.0f, 0.6f, 0.82f, 0.98f, true, trim);
    // Low contoured side skirts so both riders sit prominently visible!
    mb.addBox({-0.82f, 0.26f, -0.98f}, {-0.68f, 0.78f, 0.96f}, shellCol * 0.94f, 1.0f, 0.5f, 0.80f, 0.98f, true, trim);
    mb.addBox({ 0.68f, 0.26f, -0.98f}, { 0.82f, 0.78f, 0.96f}, shellCol * 0.94f, 1.0f, 0.5f, 0.80f, 0.98f, true, trim);
    // Bench seat & chrome safety lap bar + under-track bogie wheels
    mb.addBox({-0.66f, 0.32f, -0.82f}, {0.66f, 0.56f, 0.18f}, seatDark * 1.3f, 0.8f, 0.6f, 0.78f, 0.94f, true, trim);
    mb.addCylinder({-0.68f, 0.86f, 0.36f}, {0.68f, 0.86f, 0.36f}, 0.045f, 0.045f, 8, chromeBar, true, true, 0.88f, 1.00f, 1.0f, trim, trim);
    for (float sx : {-0.56f, 0.56f}) {
        for (float sz : {-0.75f, 0.75f}) {
            mb.addCylinder({sx - 0.08f, 0.08f, sz}, {sx + 0.08f, 0.08f, sz}, 0.14f, 0.14f, 8, seatDark, true, true, 0.74f, 0.92f, 1.0f, trim, trim);
        }
    }
    return std::move(mb.data);
}

MeshData buildDropTowerMast() {
    MeshBuilder mb;
    const Vec3 mastRed{0.88f, 0.16f, 0.18f};
    const Vec3 mastWhite{0.94f, 0.95f, 0.98f};
    const Vec3 baseSteel{0.34f, 0.36f, 0.40f};
    const Vec3 crownGold{0.98f, 0.80f, 0.22f};
    const Vec4 trim = solidTrimBone();
    // Base circular boarding pad + 34m tall striped steel drop tower column + magnetic brake fins + top crown
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 0.65f, 0.0f}, 5.6f, 5.4f, 20, baseSteel, false, true, 0.72f, 0.94f, 2.0f, trim, trim);
    for (int seg = 0; seg < 8; ++seg) {
        float y0 = 0.65f + float(seg) * 4.1f;
        float y1 = y0 + 4.1f;
        mb.addCylinder({0.0f, y0, 0.0f}, {0.0f, y1, 0.0f}, 1.25f, 1.25f, 12, (seg & 1) ? mastWhite : mastRed, false, false, 0.80f, 0.98f, 1.0f, trim, trim);
    }
    // 4 vertical steel guide rails + top pulley crown cap
    for (int i = 0; i < 4; ++i) {
        float a = float(i) * HALF_PI + 0.7854f;
        Vec3 rOff{std::cos(a) * 1.32f, 0.0f, std::sin(a) * 1.32f};
        mb.addCylinder(rOff + Vec3{0.0f, 0.65f, 0.0f}, rOff + Vec3{0.0f, 33.8f, 0.0f}, 0.11f, 0.11f, 6, baseSteel * 1.3f, false, false, 0.84f, 0.98f, 1.0f, trim, trim);
    }
    mb.addCylinder({0.0f, 33.4f, 0.0f}, {0.0f, 35.4f, 0.0f}, 2.45f, 0.35f, 12, crownGold, true, true, 0.88f, 1.00f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildDropTowerRing() {
    MeshBuilder mb;
    const Vec3 ringCyan{0.12f, 0.78f, 0.98f};
    const Vec3 seatDark{0.18f, 0.20f, 0.24f};
    const Vec3 safetyYellow{0.98f, 0.82f, 0.16f};
    const Vec4 trim = solidTrimBone();
    // Circular 8-seat outward-facing gondola collar around the 1.35m mast (R = 1.45..2.85m!)
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 0.55f, 0.0f}, 2.75f, 2.75f, 16, ringCyan, true, true, 0.82f, 0.98f, 1.0f, trim, trim);
    for (int i = 0; i < 8; ++i) {
        float a = (TWO_PI * float(i)) / 8.0f;
        Vec3 out{std::cos(a), 0.0f, std::sin(a)};
        Vec3 cSeat = out * 2.35f;
        // Seat backrest + over-shoulder yellow harness frame
        mb.addCylinder(cSeat + Vec3{0.0f, 0.45f, 0.0f}, cSeat + Vec3{0.0f, 1.55f, 0.0f}, 0.34f, 0.28f, 7, seatDark, true, true, 0.78f, 0.94f, 1.0f, trim, trim);
        mb.addCylinder(cSeat + out * 0.22f + Vec3{0.0f, 1.45f, 0.0f}, cSeat + out * 0.42f + Vec3{0.0f, 0.78f, 0.0f}, 0.06f, 0.06f, 6, safetyYellow, true, true, 0.88f, 1.00f, 1.0f, trim, trim);
    }
    return std::move(mb.data);
}

MeshData buildCarnivalBooth() {
    MeshBuilder mb;
    const Vec3 boothWood{0.94f, 0.92f, 0.88f};
    const Vec3 stripePaint{0.92f, 0.22f, 0.26f}; // Modulated by instance tint!
    const Vec3 counterTop{0.58f, 0.38f, 0.22f};
    const Vec4 trim = solidTrimBone();
    // Classic boardwalk midway stall (4.6m wide x 3.5m tall x 3.2m deep)
    mb.addBox({-2.30f, 0.00f, -1.60f}, {2.30f, 1.10f, 1.60f}, boothWood, 2.0f, 0.8f, 0.74f, 0.96f, false, trim);
    mb.addBox({-2.42f, 1.08f, -1.70f}, {2.42f, 1.22f, 1.72f}, counterTop, 2.0f, 1.0f, 0.80f, 0.98f, true, trim);
    mb.addBox({-2.30f, 1.10f, -1.60f}, {2.30f, 2.95f, -1.42f}, boothWood * 0.92f, 2.0f, 1.2f, 0.76f, 0.95f, false, trim);
    for (float sx : {-2.18f, 2.18f}) {
        for (float sz : {-1.48f, 1.48f}) {
            mb.addBox({sx - 0.09f, 1.15f, sz - 0.09f}, {sx + 0.09f, 2.95f, sz + 0.09f}, counterTop, 0.3f, 1.0f, 0.78f, 0.96f, false, trim);
        }
    }
    // Sloped festive striped awning roof
    for (int s = 0; s < 6; ++s) {
        float x0 = -2.55f + float(s) * (5.10f / 6.0f);
        float x1 = x0 + (5.10f / 6.0f);
        Vec3 col = (s & 1) ? boothWood : stripePaint;
        mb.addQuad({x0, 2.82f, 1.98f}, {x1, 2.82f, 1.98f}, {x1, 3.55f, 0.0f}, {x0, 3.55f, 0.0f}, {0,0}, {1,0}, {1,1}, {0,1}, col, 0.86f, 0.86f, 1.0f, 1.0f, Vec3(0.0f), trim);
        mb.addQuad({x1, 2.82f, -1.92f}, {x0, 2.82f, -1.92f}, {x0, 3.55f, 0.0f}, {x1, 3.55f, 0.0f}, {0,0}, {1,0}, {1,1}, {0,1}, col, 0.84f, 0.84f, 1.0f, 1.0f, Vec3(0.0f), trim);
    }
    return std::move(mb.data);
}

// ============================================================================
// 11e. Tree Wildlife & Hazards: Sculpted Squirrel & Hanging Bee Hive
// ============================================================================
MeshData buildAnimalSquirrel() {
    MeshBuilder mb;
    const Vec3 furMain{0.62f, 0.38f, 0.20f};
    const Vec3 furBelly{0.84f, 0.74f, 0.62f};
    const Vec3 furTail{0.56f, 0.33f, 0.17f};
    const Vec3 noseDark{0.10f, 0.08f, 0.07f};
    const Vec4 bBody = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 bHead = animalBone(5, 0.22f, 0.14f, 0.85f);
    const Vec4 bTail = animalBone(6, 0.16f, -0.18f, 0.95f);

    // Compact crouched arched squirrel body (0.45m long, 0.42m tall w/ plumed tail — clearly legible on tree trunks!)
    mb.addEllipsoid({0.0f, 0.16f, 0.00f}, {0.11f, 0.11f, 0.21f}, 8, 10, furMain, 0.04f, 4601, 0.72f, 0.96f, bBody);
    mb.addEllipsoid({0.0f, 0.11f, 0.02f}, {0.08f, 0.06f, 0.16f}, 6, 8,  furBelly, 0.0f, 4603, 0.76f, 0.92f, bBody);
    // Alert squirrel head, rounded ears, bright dark eyes & dark nose
    mb.addEllipsoid({0.0f, 0.25f, 0.21f}, {0.085f, 0.078f, 0.105f}, 7, 9, furMain * 1.04f, 0.0f, 4607, 0.78f, 0.98f, bHead);
    mb.addEllipsoid({0.0f, 0.24f, 0.31f}, {0.026f, 0.024f, 0.024f}, 5, 6, noseDark, 0.0f, 4609, 0.80f, 0.95f, bHead);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.055f, 0.31f, 0.18f}, {sx * 0.072f, 0.38f, 0.17f}, 0.024f, 0.008f, 6, furMain * 0.92f, false, true, 0.80f, 0.98f, 1.0f, bHead, bHead);
        mb.addEllipsoid({sx * 0.068f, 0.265f, 0.255f}, {0.018f, 0.018f, 0.018f}, 5, 6, noseDark, 0.0f, 4613, 0.85f, 1.00f, bHead);
    }
    // Signature big bushy S-curved plumed tail arching high over its back!
    mb.addCylinder({0.0f, 0.17f, -0.17f}, {0.0f, 0.35f, -0.32f}, 0.062f, 0.095f, 8, furTail, false, true, 0.76f, 0.96f, 1.0f, bTail, bTail);
    mb.addEllipsoid({0.0f, 0.42f, -0.25f}, {0.088f, 0.135f, 0.115f}, 7, 9, furTail * 1.08f, 0.08f, 4621, 0.80f, 1.00f, bTail);
    mb.addEllipsoid({0.0f, 0.48f, -0.14f}, {0.075f, 0.085f, 0.095f}, 6, 8, furBelly * 0.82f, 0.06f, 4631, 0.84f, 1.00f, bTail);
    // 4 quick scampering squirrel legs
    addOrganicLeg(mb, 1, -0.075f, 0.13f,  0.11f, 0.032f, 0.024f, 0.018f,  0.025f, furMain, furMain * 0.9f, noseDark, 0.024f, 0.02f);
    addOrganicLeg(mb, 2,  0.075f, 0.13f,  0.11f, 0.032f, 0.024f, 0.018f,  0.025f, furMain, furMain * 0.9f, noseDark, 0.024f, 0.02f);
    addOrganicLeg(mb, 3, -0.085f, 0.14f, -0.11f, 0.045f, 0.030f, 0.020f, -0.030f, furMain, furMain * 0.9f, noseDark, 0.028f, 0.02f);
    addOrganicLeg(mb, 4,  0.085f, 0.14f, -0.11f, 0.045f, 0.030f, 0.020f, -0.030f, furMain, furMain * 0.9f, noseDark, 0.028f, 0.02f);
    return std::move(mb.data);
}

MeshData buildBeeHive() {
    MeshBuilder mb;
    const Vec3 honeyGold{0.92f, 0.72f, 0.22f};
    const Vec3 honeyWarm{0.82f, 0.58f, 0.16f};
    const Vec3 twigDark{0.32f, 0.22f, 0.14f};
    const Vec3 holeDark{0.08f, 0.05f, 0.03f};
    const Vec4 trim = solidTrimBone();
    // Hanging origin at (0, 0, 0) (branch attachment stem), ribbed teardrop hive hangs down to y = -0.82m!
    mb.addCylinder({0.0f, 0.12f, 0.0f}, {0.0f, -0.08f, 0.0f}, 0.045f, 0.065f, 7, twigDark, true, true, 0.72f, 0.90f, 1.0f, trim, trim);
    // 5 stacked horizontal ribbed honeycomb rings forming classic cartoon-meets-realistic teardrop silhouette
    struct HiveRing { float y, rx, ry; bool alt; };
    const HiveRing rings[5] = {
        {-0.16f, 0.20f, 0.095f, false},
        {-0.30f, 0.30f, 0.115f, true},
        {-0.46f, 0.34f, 0.125f, false},
        {-0.62f, 0.28f, 0.110f, true},
        {-0.75f, 0.17f, 0.090f, false}
    };
    for (int i = 0; i < 5; ++i) {
        mb.addEllipsoid({0.0f, rings[i].y, 0.0f}, {rings[i].rx, rings[i].ry, rings[i].rx}, 7, 12,
                        rings[i].alt ? honeyWarm : honeyGold, 0.04f, 4700u + uint32_t(i * 17), 0.74f, 0.98f, trim);
    }
    // Dark bee entrance hole on the lower front rim
    mb.addEllipsoid({0.0f, -0.50f, 0.31f}, {0.085f, 0.095f, 0.05f}, 6, 8, holeDark, 0.0f, 4799, 0.40f, 0.55f, trim);
    return std::move(mb.data);
}

// ============================================================================
// 11f. Civic Hospital, EMS Ambulance, Cemetery Landmarks, Tiki Beach Bar,
//      Beach/Rain Umbrellas & Street/Park Companion Animals (Dog & Cat)
// ============================================================================

// 1. Hospital (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y):
//    White-limestone & teal-glass hospital with walk-in furnished ER lobby,
//    cantilevered ER ambulance canopy, bold red '+' medical crosses, and rooftop helipad!
MeshData buildHospital() {
    MeshBuilder mb;
    const Vec3 stoneWhite{0.94f, 0.96f, 0.97f};
    const Vec3 stoneTrim{0.84f, 0.88f, 0.90f};
    const Vec3 medTeal{0.16f, 0.56f, 0.64f};
    const Vec3 medRed{0.90f, 0.12f, 0.14f};
    const Vec3 padGrey{0.28f, 0.31f, 0.35f};
    const Vec3 pureWhite{0.98f, 0.99f, 1.00f};
    const Vec4 trim = solidTrimBone();

    // Walk-in Furnished ER Clinical Lobby (y in [0, 0.30], doorHalfW = 0.16, theme = 5!)
    addExteriorGroundFloorWalls(mb, -0.48f, 0.48f, -0.46f, 0.36f, 0.340f, 0.00f, 0.300f, 0.16f,
                                stoneWhite, 3.0f, 3.0f, 0.7f, rigidBone(), medTeal, 0.76f, 0.96f);
    addWalkInGroundFloor(mb, -0.460f, 0.460f, -0.440f, 0.340f, 0.00f, 0.300f, 0.16f,
                         {0.88f, 0.93f, 0.94f}, {0.95f, 0.97f, 0.98f}, {0.98f, 0.99f, 1.00f}, 5);

    // Flush ambulance drive-up apron slab + cantilevered ER Canopy on +Z front (y = 0.275..0.338, z = 0.35..0.54)
    mb.addBox({-0.38f, 0.00f, 0.36f}, {0.38f, 0.012f, 0.54f}, stoneTrim, 2.0f, 0.5f, 0.78f, 0.96f, false, trim);
    mb.addBox({-0.35f, 0.278f, 0.35f}, {0.35f, 0.335f, 0.54f}, stoneWhite, 2.5f, 0.4f, 0.84f, 1.0f, true, trim);
    mb.addBox({-0.355f, 0.295f, 0.532f}, {0.355f, 0.322f, 0.548f}, medRed, 2.0f, 0.15f, 0.92f, 1.0f, true, trim);
    mb.addBox({-0.355f, 0.276f, 0.35f}, {0.355f, 0.292f, 0.545f}, medTeal, 2.0f, 0.15f, 0.86f, 0.98f, true, trim);
    // Twin slender white/steel canopy support columns placed wide at +/-0.315 for clear ambulance/walkway access
    for (float cx : {-0.315f, 0.315f}) {
        mb.addCylinder({cx, 0.012f, 0.505f}, {cx, 0.278f, 0.505f}, 0.022f, 0.020f, 10, stoneWhite, false, false, 0.80f, 0.98f, 1.0f, trim, trim);
    }

    // Upper multi-story hospital ward block (y in [0.302, 0.86], crisp exterior ward windows!)
    mb.addArchitecturalBox({-0.48f, 0.302f, -0.46f}, {0.48f, 0.860f, 0.36f}, stoneWhite, 3.0f, 3.0f, 2.0f, 0.80f, 0.98f, false);

    // Horizontal teal architectural spandrel bands & vertical white limestone corner pilasters
    mb.addBox({-0.495f, 0.300f, -0.475f}, {0.495f, 0.332f, 0.375f}, medTeal, 3.0f, 0.2f, 0.84f, 0.98f, true, trim);
    mb.addBox({-0.495f, 0.575f, -0.475f}, {0.495f, 0.602f, 0.375f}, medTeal, 3.0f, 0.2f, 0.86f, 0.98f, true, trim);
    for (float sx : {-0.475f, 0.475f}) {
        for (float sz : {-0.455f, 0.355f}) {
            mb.addBox({sx - 0.024f, 0.00f, sz - 0.024f}, {sx + 0.024f, 0.92f, sz + 0.024f}, stoneTrim, 0.3f, 2.5f, 0.78f, 0.98f, false, trim);
        }
    }

    // Crown parapet fascia with teal band + bold raised RED MEDICAL CROSS ('+') on front & sides!
    mb.addBox({-0.505f, 0.860f, -0.485f}, {0.505f, 0.925f, 0.385f}, stoneWhite, 3.0f, 0.3f, 0.88f, 1.0f, true, trim);
    mb.addBox({-0.510f, 0.882f, -0.490f}, {0.510f, 0.906f, 0.390f}, medTeal, 3.0f, 0.15f, 0.92f, 1.0f, true, trim);
    // Front raised white signboard & bold red medical cross '+'
    mb.addBox({-0.125f, 0.840f, 0.375f}, {0.125f, 0.985f, 0.405f}, pureWhite, 0.8f, 0.6f, 0.92f, 1.0f, true, trim);
    mb.addBox({-0.024f, 0.858f, 0.402f}, {0.024f, 0.968f, 0.422f}, medRed, 0.2f, 0.6f, 0.96f, 1.0f, true, trim);
    mb.addBox({-0.068f, 0.896f, 0.402f}, {0.068f, 0.930f, 0.422f}, medRed, 0.6f, 0.2f, 0.96f, 1.0f, true, trim);
    // Side parapet red medical crosses (+X and -X)
    for (float sx : {-1.0f, 1.0f}) {
        float x0 = (sx < 0.0f) ? -0.522f : 0.502f;
        float x1 = (sx < 0.0f) ? -0.502f : 0.522f;
        mb.addBox({x0, 0.862f, -0.070f}, {x1, 0.946f, -0.030f}, medRed, 0.2f, 0.5f, 0.95f, 1.0f, true, trim);
        mb.addBox({x0, 0.890f, -0.105f}, {x1, 0.918f,  0.005f}, medRed, 0.5f, 0.2f, 0.95f, 1.0f, true, trim);
    }

    // Rooftop Medical Helipad Deck (red ring + crisp white 'H') + Rear Mechanical Penthouse
    mb.addBox({-0.46f, 0.922f, -0.44f}, {0.46f, 0.936f, 0.34f}, padGrey, 3.0f, 3.0f, 0.88f, 1.0f, false, trim);
    constexpr int kPadSegs = 20;
    const float rIn = 0.215f, rOut = 0.255f, py = 0.940f, pcz = 0.04f;
    for (int i = 0; i < kPadSegs; ++i) {
        float a0 = (TWO_PI * float(i)) / float(kPadSegs);
        float a1 = (TWO_PI * float(i + 1)) / float(kPadSegs);
        Vec3 p0{std::cos(a0) * rIn,  py, pcz + std::sin(a0) * rIn};
        Vec3 p1{std::cos(a0) * rOut, py, pcz + std::sin(a0) * rOut};
        Vec3 p2{std::cos(a1) * rOut, py, pcz + std::sin(a1) * rOut};
        Vec3 p3{std::cos(a1) * rIn,  py, pcz + std::sin(a1) * rIn};
        mb.addQuad(p0, p1, p2, p3, {0,0}, {1,0}, {1,1}, {0,1}, medRed, 0.96f, 0.96f, 0.96f, 0.96f, {0,1,0}, trim);
    }
    mb.addBox({-0.095f, 0.936f, pcz - 0.120f}, {-0.056f, 0.942f, pcz + 0.120f}, pureWhite, 0.3f, 1.0f, 0.96f, 1.0f, false, trim);
    mb.addBox({ 0.056f, 0.936f, pcz - 0.120f}, { 0.095f, 0.942f, pcz + 0.120f}, pureWhite, 0.3f, 1.0f, 0.96f, 1.0f, false, trim);
    mb.addBox({-0.060f, 0.936f, pcz - 0.022f}, { 0.060f, 0.942f, pcz + 0.022f}, pureWhite, 0.8f, 0.2f, 0.96f, 1.0f, false, trim);
    // Mechanical penthouse & HVAC units along rear roof edge
    mb.addBox({-0.40f, 0.936f, -0.42f}, {0.06f, 1.00f, -0.24f}, stoneTrim, 1.5f, 0.5f, 0.86f, 1.0f, false, trim);
    mb.addBox({ 0.16f, 0.936f, -0.41f}, {0.38f, 0.985f, -0.26f}, padGrey * 1.35f, 1.0f, 0.4f, 0.84f, 0.98f, false, trim);
    return std::move(mb.data);
}

// 2. AmbulanceBody (~2.35m wide, 2.65m tall, 5.8m long, facing +Z):
//    Crisp white cab & tall EMS patient module, crimson rescue stripes & '+' crosses,
//    tinted cab glass, chrome grille/bumper, LED headlights/scene lights & full EMS lightbar!
MeshData buildAmbulanceBody() {
    MeshBuilder mb;
    const Vec3 emsWhite{0.98f, 0.99f, 1.00f};
    const Vec3 emsRed{0.92f, 0.09f, 0.11f};
    const Vec3 stripeGold{0.96f, 0.78f, 0.20f};
    const Vec3 rubberTrim{0.15f, 0.16f, 0.18f};
    const Vec3 glass{0.09f, 0.14f, 0.20f};
    const Vec3 chrome{0.88f, 0.90f, 0.94f};
    const Vec3 headLED{1.00f, 0.97f, 0.88f};
    const Vec3 amberLED{1.00f, 0.62f, 0.08f};
    const Vec4 glassB = carGlassBone();
    const Vec4 trimB = carTrimBone();
    const Vec4 chromeB = carChromeBone();
    const Vec4 ledB = carLedBone(4.5f);
    const Vec4 headLedB = carLedBone(5.5f);

    // Smooth curved EMS forward chassis cab (z = +0.85..+2.85)
    std::vector<SmoothCarStation> cabLower = {
        {0.85f, 0.46f, 0.90f, 1.30f, 1.34f, 0.98f, 1.06f, 1.02f, emsWhite},
        {1.85f, 0.46f, 0.90f, 1.28f, 1.32f, 0.98f, 1.06f, 1.00f, emsWhite},
        {2.48f, 0.48f, 0.86f, 1.18f, 1.22f, 0.94f, 1.02f, 0.94f, emsWhite},
        {2.78f, 0.50f, 0.78f, 1.02f, 1.06f, 0.86f, 0.94f, 0.86f, emsWhite},
        {2.86f, 0.52f, 0.72f, 0.88f, 0.92f, 0.78f, 0.86f, 0.78f, emsWhite}
    };
    addSmoothCarShell(mb, cabLower, true, true);

    // Raked tinted cab windshield & side windows + white sculpted cab roof
    std::vector<SmoothCarStation> cabGlass = {
        {0.88f, 1.30f, 1.68f, 2.02f, 2.07f, 0.98f, 0.94f, 0.86f, glass},
        {1.62f, 1.30f, 1.68f, 2.02f, 2.07f, 0.98f, 0.94f, 0.86f, glass},
        {2.18f, 1.26f, 1.32f, 1.36f, 1.38f, 0.96f, 0.94f, 0.88f, glass}
    };
    addSmoothCarShell(mb, cabGlass, true, false, 0.86f, 1.0f, glassB);

    std::vector<SmoothCarStation> cabRoof = {
        {0.86f, 2.00f, 2.05f, 2.08f, 2.11f, 0.86f, 0.85f, 0.80f, emsWhite},
        {1.58f, 2.00f, 2.05f, 2.08f, 2.11f, 0.86f, 0.85f, 0.80f, emsWhite}
    };
    addSmoothCarShell(mb, cabRoof, true, true, 0.96f, 1.0f);

    // Tall Boxy EMS Patient Care Module (2.35m wide: x in [-1.175, +1.175], y in [0.46, 2.48], z in [-2.92, +0.90])
    mb.addBox({-1.175f, 0.46f, -2.92f}, {1.175f, 2.44f, 0.90f}, emsWhite, 2.0f, 1.5f, 0.78f, 1.0f, true);
    mb.addBox({-1.135f, 2.44f, -2.88f}, {1.135f, 2.51f, 0.86f}, emsWhite * 0.98f, 2.0f, 0.3f, 0.92f, 1.0f, false);
    // Matte rubber lower rub-rails along patient module sides
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 1.182f - 0.025f, 0.48f, -2.90f}, {sx * 1.182f + 0.025f, 0.62f, 0.88f}, rubberTrim, 0.2f, 2.0f, 0.68f, 0.88f, true, trimB);
    }

    // Bold Crimson-Red Horizontal EMS Rescue Stripes along BOTH sides, cab doors & rear + thin gold pinstripe!
    for (float sx : {-1.0f, 1.0f}) {
        float x0 = (sx < 0.0f) ? -1.188f : 1.172f;
        float x1 = (sx < 0.0f) ? -1.172f : 1.188f;
        mb.addBox({x0, 0.96f, -2.92f}, {x1, 1.24f, 0.90f}, emsRed, 0.2f, 2.0f, 0.88f, 1.0f, false);
        mb.addBox({x0, 1.24f, -2.92f}, {x1, 1.28f, 0.90f}, stripeGold, 0.2f, 2.0f, 0.92f, 1.0f, false);
        // Cab door red stripe continuation
        float cx0 = (sx < 0.0f) ? -1.072f : 1.055f;
        float cx1 = (sx < 0.0f) ? -1.055f : 1.072f;
        mb.addBox({cx0, 0.96f, 0.90f}, {cx1, 1.18f, 2.45f}, emsRed, 0.2f, 1.5f, 0.88f, 1.0f, false);
        // Bold Bright Red '+' Medical Cross centered on each side panel of patient module!
        float crossX0 = (sx < 0.0f) ? -1.192f : 1.174f;
        float crossX1 = (sx < 0.0f) ? -1.174f : 1.192f;
        mb.addBox({crossX0, 1.44f, -1.18f}, {crossX1, 2.18f, -0.94f}, emsRed, 0.2f, 0.6f, 0.92f, 1.0f, false);
        mb.addBox({crossX0, 1.69f, -1.43f}, {crossX1, 1.93f, -0.69f}, emsRed, 0.6f, 0.2f, 0.92f, 1.0f, false);
        // Side upper white/red scene floodlights
        mb.addBox({crossX0, 2.24f, -2.65f}, {crossX1, 2.38f, -2.35f}, emsRed, 0.2f, 0.2f, 1.0f, 1.0f, false, ledB);
        mb.addBox({crossX0, 2.24f,  0.35f}, {crossX1, 2.38f,  0.65f}, emsRed, 0.2f, 0.2f, 1.0f, 1.0f, false, ledB);
        mb.addBox({crossX0, 2.24f, -1.25f}, {crossX1, 2.36f, -0.85f}, headLED, 0.2f, 0.2f, 1.0f, 1.0f, false, ledB);
    }

    // Rear EMS stripes, double patient doors, recessed tinted rear windows & roof '+' medical cross!
    mb.addBox({-1.175f, 0.96f, -2.938f}, {1.175f, 1.24f, -2.918f}, emsRed, 1.5f, 0.2f, 0.88f, 1.0f, false);
    mb.addBox({-0.015f, 0.60f, -2.942f}, {0.015f, 2.36f, -2.918f}, rubberTrim, 0.1f, 1.0f, 0.72f, 0.90f, false, trimB);
    mb.addBox({-0.88f, 1.54f, -2.936f}, {-0.18f, 2.10f, -2.916f}, glass, 0.5f, 0.5f, 0.86f, 1.0f, false, glassB);
    mb.addBox({ 0.18f, 1.54f, -2.936f}, { 0.88f, 2.10f, -2.916f}, glass, 0.5f, 0.5f, 0.86f, 1.0f, false, glassB);
    // Bold Red '+' Medical Cross on top of patient module roof (visible from air & tall buildings!)
    mb.addBox({-0.18f, 2.508f, -1.78f}, {0.18f, 2.528f, -0.34f}, emsRed, 0.4f, 1.0f, 0.96f, 1.0f, false);
    mb.addBox({-0.72f, 2.508f, -1.24f}, {0.72f, 2.528f, -0.88f}, emsRed, 1.0f, 0.4f, 0.96f, 1.0f, false);

    // Sculpted wheel arches (front at Z=+1.78, rear at Z=-1.60, Y=0.44)
    for (float sx : {-1.02f, 1.02f}) {
        addCurvedWheelArch(mb, sx, 0.44f,  1.78f, 0.48f, 0.055f, rubberTrim, trimB);
        addCurvedWheelArch(mb, sx * 1.10f, 0.44f, -1.60f, 0.48f, 0.055f, rubberTrim, trimB);
    }

    // Chrome radiator grille, heavy front & rear chrome step bumpers + side mirrors
    mb.addBox({-1.02f, 0.44f,  2.76f}, { 1.02f, 0.68f,  2.95f}, chrome, 1.0f, 0.3f, 0.82f, 0.98f, true, chromeB);
    mb.addBox({-0.66f, 0.74f,  2.80f}, { 0.66f, 1.08f,  2.89f}, rubberTrim, 0.8f, 0.4f, 0.72f, 0.92f, false, trimB);
    mb.addBox({-0.69f, 0.72f,  2.87f}, { 0.69f, 1.10f,  2.91f}, chrome, 0.8f, 0.2f, 0.88f, 1.0f, false, chromeB);
    mb.addBox({-1.14f, 0.40f, -3.08f}, { 1.14f, 0.62f, -2.90f}, chrome, 1.2f, 0.3f, 0.80f, 0.98f, true, chromeB);
    addSleekSideMirrors(mb, 1.00f, 1.44f, 1.66f, rubberTrim, trimB);

    // LED Headlights, Grille EMS Strobes, Rear Taillights & Full-Width Rooftop EMS Lightbar!
    mb.addBox({-0.96f, 0.82f,  2.74f}, {-0.70f, 1.02f,  2.88f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, headLedB);
    mb.addBox({ 0.70f, 0.82f,  2.74f}, { 0.96f, 1.02f,  2.88f}, headLED, 0.3f, 0.2f, 1.0f, 1.0f, false, headLedB);
    mb.addBox({-0.36f, 0.84f,  2.89f}, {-0.14f, 0.96f,  2.94f}, emsRed, 0.2f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.14f, 0.84f,  2.89f}, { 0.36f, 0.96f,  2.94f}, emsRed, 0.2f, 0.2f, 1.0f, 1.0f, false, ledB);
    // Rear tail/brake/amber flasher clusters
    mb.addBox({-1.12f, 0.72f, -2.95f}, {-0.92f, 1.24f, -2.89f}, emsRed, 0.2f, 0.4f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.92f, 0.72f, -2.95f}, { 1.12f, 1.24f, -2.89f}, emsRed, 0.2f, 0.4f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-1.10f, 2.22f, -2.95f}, {-0.76f, 2.38f, -2.89f}, emsRed, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({ 0.76f, 2.22f, -2.95f}, { 1.10f, 2.38f, -2.89f}, emsRed, 0.3f, 0.2f, 1.0f, 1.0f, false, ledB);
    mb.addBox({-0.28f, 2.24f, -2.95f}, { 0.28f, 2.36f, -2.89f}, amberLED, 0.4f, 0.2f, 1.0f, 1.0f, false, ledB);
    // Full-width Rooftop EMS LED Lightbar atop front edge of patient module (y = 2.50..2.66m!)
    mb.addBox({-1.06f, 2.49f, 0.66f}, { 1.06f, 2.54f, 0.94f}, rubberTrim, 1.5f, 0.2f, 0.84f, 0.96f, true, trimB);
    mb.addBox({-1.04f, 2.54f, 0.68f}, {-0.34f, 2.66f, 0.92f}, emsRed, 0.6f, 0.2f, 1.0f, 1.0f, true, ledB);
    mb.addBox({-0.34f, 2.54f, 0.68f}, { 0.34f, 2.66f, 0.92f}, headLED, 0.6f, 0.2f, 1.0f, 1.0f, true, ledB);
    mb.addBox({ 0.34f, 2.54f, 0.68f}, { 1.04f, 2.66f, 0.92f}, emsRed, 0.6f, 0.2f, 1.0f, 1.0f, true, ledB);
    return std::move(mb.data);
}

// 3. Tombstone (Real-world meters: ~0.85m wide, 1.45m tall, 0.32m thick):
//    Weathered granite stepped plinth, arched beveled headstone tablet, engraved panel & raised stone cross!
MeshData buildTombstone() {
    MeshBuilder mb;
    const Vec3 graniteMain{0.58f, 0.59f, 0.57f};
    const Vec3 graniteDark{0.44f, 0.45f, 0.44f};
    const Vec3 graniteLight{0.68f, 0.69f, 0.66f};
    const Vec4 trim = solidTrimBone();

    // 2-tier stepped weathered granite plinth base (0.85m x 0.32m footprint)
    mb.addBox({-0.425f, 0.00f, -0.16f}, {0.425f, 0.14f, 0.16f}, graniteDark, 1.2f, 0.3f, 0.62f, 0.86f, false, trim);
    mb.addBox({-0.360f, 0.14f, -0.13f}, {0.360f, 0.24f, 0.13f}, graniteMain, 1.0f, 0.25f, 0.72f, 0.92f, false, trim);

    // Lower vertical tablet body (x in [-0.31, +0.31], y in [0.24, 1.14], z in [-0.088, +0.088])
    mb.addBox({-0.31f, 0.24f, -0.088f}, {0.31f, 1.14f, 0.088f}, graniteMain, 0.9f, 1.2f, 0.76f, 0.96f, false, trim);

    // Smooth 12-segment semicircular arched crest (center y = 1.14, radius = 0.31 -> peak at y = 1.45m!)
    constexpr int ARCH_SEGS = 12;
    const float archY = 1.14f;
    const float archR = 0.31f;
    const float zHalf = 0.088f;
    for (int i = 0; i < ARCH_SEGS; ++i) {
        float a0 = PI * float(i) / float(ARCH_SEGS);
        float a1 = PI * float(i + 1) / float(ARCH_SEGS);
        float x0 = -std::cos(a0) * archR, y0 = archY + std::sin(a0) * archR;
        float x1 = -std::cos(a1) * archR, y1 = archY + std::sin(a1) * archR;
        Vec3 rimN = normalize(Vec3(-(std::cos(a0) + std::cos(a1)), std::sin(a0) + std::sin(a1), 0.0f));
        // Front & back arched faces + outer curved bevel rim
        mb.addTri({0.0f, archY,  zHalf}, {x0, y0,  zHalf}, {x1, y1,  zHalf}, {0.5f, 0}, {0, 1}, {1, 1}, graniteMain, 0.92f, 0.96f, 0.96f, {0, 0, 1}, trim);
        mb.addTri({0.0f, archY, -zHalf}, {x1, y1, -zHalf}, {x0, y0, -zHalf}, {0.5f, 0}, {1, 1}, {0, 1}, graniteMain, 0.92f, 0.96f, 0.96f, {0, 0, -1}, trim);
        mb.addQuad({x0, y0, zHalf}, {x1, y1, zHalf}, {x1, y1, -zHalf}, {x0, y0, -zHalf},
                   {0, 0}, {0.25f, 0}, {0.25f, 0.4f}, {0, 0.4f}, graniteLight, 0.94f, 0.96f, 0.96f, 0.94f, rimN, trim);
    }

    // Recessed darker engraved inscription panel + subtle horizontal carved epitaph text lines
    mb.addBox({-0.23f, 0.38f, 0.086f}, {0.23f, 1.04f, 0.097f}, graniteDark * 0.95f, 0.6f, 0.8f, 0.72f, 0.88f, false, trim);
    for (float ly : {0.54f, 0.68f, 0.82f, 0.94f}) {
        float hw = (ly > 0.88f) ? 0.16f : 0.13f;
        mb.addBox({-hw, ly, 0.095f}, {hw, ly + 0.022f, 0.104f}, graniteLight * 0.90f, 0.4f, 0.1f, 0.84f, 0.96f, false, trim);
    }

    // Subtle raised stone cross motif centered in the arched upper tympanum
    mb.addBox({-0.024f, 1.11f, 0.086f}, {0.024f, 1.35f, 0.106f}, graniteLight, 0.2f, 0.5f, 0.90f, 1.0f, false, trim);
    mb.addBox({-0.088f, 1.23f, 0.086f}, {0.088f, 1.275f, 0.106f}, graniteLight, 0.5f, 0.2f, 0.90f, 1.0f, false, trim);
    return std::move(mb.data);
}

// 4. GraveMausoleum (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y):
//    Classic Gothic stone mausoleum with stepped base, fluted front pilasters, open doorway
//    (doorHalfW = 0.22, y in [0, 0.58]), triangular pediment roof with finial cross,
//    and walk-in marble interior crypt with central stone sarcophagus (indoorBone)!
MeshData buildGraveMausoleum() {
    MeshBuilder mb;
    const Vec3 stoneMain{0.64f, 0.63f, 0.60f};
    const Vec3 stoneDark{0.46f, 0.46f, 0.44f};
    const Vec3 stoneLight{0.76f, 0.75f, 0.72f};
    const Vec3 cryptFloor{0.54f, 0.53f, 0.51f};
    const Vec3 cryptWall{0.62f, 0.61f, 0.58f};
    const Vec3 marbleTomb{0.78f, 0.77f, 0.74f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();

    // Flush threshold apron + split exterior stepped stone plinth around flanks/back
    mb.addBox({-0.50f, 0.00f, -0.50f}, { 0.50f, 0.015f, 0.50f}, stoneDark, 2.0f, 2.0f, 0.72f, 0.92f, false, trim);
    mb.addBox({-0.49f, 0.015f, -0.49f}, {-0.455f, 0.085f, 0.44f}, stoneDark * 1.08f, 1.0f, 0.3f, 0.70f, 0.90f, false, trim);
    mb.addBox({ 0.455f, 0.015f, -0.49f}, { 0.49f,  0.085f, 0.44f}, stoneDark * 1.08f, 1.0f, 0.3f, 0.70f, 0.90f, false, trim);
    mb.addBox({-0.46f,  0.015f, -0.49f}, { 0.46f,  0.085f, -0.455f}, stoneDark * 1.08f, 1.5f, 0.3f, 0.70f, 0.90f, false, trim);

    // Exterior Gothic stone walls with wide open walk-in front doorway (doorHalfW = 0.22, y in [0, 0.58])
    addExteriorGroundFloorWalls(mb, -0.46f, 0.46f, -0.46f, 0.42f, 0.395f, 0.00f, 0.580f, 0.22f,
                                stoneMain, 2.0f, 2.0f, 1.5f, trim, stoneLight, 0.72f, 0.96f);
    // Solid upper facade frieze band between doorway top (0.58) and cornice (0.72)
    mb.addBox({-0.465f, 0.580f, -0.465f}, {0.465f, 0.720f, 0.425f}, stoneMain * 1.02f, 2.0f, 0.5f, 0.80f, 0.98f, true, trim);

    // Walk-in Marble Interior Crypt (all indoorBone -> dry in rain, zero exterior parallax!)
    const float fy = 0.012f, cy = 0.568f, wt = 0.025f;
    mb.addBox({-0.435f, 0.004f, -0.435f}, {0.435f, fy, 0.395f}, cryptFloor, 3.0f, 3.0f, 0.78f, 0.94f, false, inB);
    mb.addBox({-0.435f, cy, -0.435f}, {0.435f, 0.582f, 0.395f}, stoneDark * 1.15f, 2.0f, 2.0f, 0.80f, 0.94f, true, inB);
    mb.addBox({-0.435f, fy, -0.435f}, { 0.435f, cy, -0.435f + wt}, cryptWall, 2.0f, 1.5f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.435f, fy, -0.435f + wt}, {-0.435f + wt, cy, 0.395f - wt}, cryptWall * 0.96f, 2.0f, 1.5f, 0.74f, 0.94f, false, inB);
    mb.addBox({ 0.435f - wt, fy, -0.435f + wt}, { 0.435f, cy, 0.395f - wt}, cryptWall * 0.96f, 2.0f, 1.5f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.435f, fy, 0.395f - wt}, {-0.220f, cy, 0.395f}, cryptWall * 0.94f, 0.8f, 1.5f, 0.74f, 0.94f, false, inB);
    mb.addBox({ 0.220f, fy, 0.395f - wt}, { 0.435f, cy, 0.395f}, cryptWall * 0.94f, 0.8f, 1.5f, 0.74f, 0.94f, false, inB);

    // Central Sculpted Stone Sarcophagus on a stepped marble bier inside the crypt (indoorBone!)
    mb.addBox({-0.19f, fy, -0.32f}, {0.19f, fy + 0.045f, 0.08f}, stoneDark * 1.1f, 1.2f, 0.2f, 0.74f, 0.90f, false, inB);
    mb.addBox({-0.15f, fy + 0.045f, -0.28f}, {0.15f, fy + 0.195f, 0.04f}, marbleTomb, 1.0f, 0.5f, 0.80f, 0.96f, false, inB);
    mb.addFrustum(0.0f, -0.12f, fy + 0.195f, fy + 0.245f, 0.165f, 0.175f, 0.135f, 0.145f, marbleTomb * 1.04f, 0.8f, 0.4f, 0.86f, 1.0f, true, false, inB);
    mb.addBox({-0.018f, fy + 0.245f, -0.22f}, {0.018f, fy + 0.262f, -0.02f}, stoneLight, 0.2f, 0.6f, 0.92f, 1.0f, false, inB);
    mb.addBox({-0.068f, fy + 0.245f, -0.165f}, {0.068f, fy + 0.262f, -0.130f}, stoneLight, 0.4f, 0.2f, 0.92f, 1.0f, false, inB);

    // 4 Fluted Gothic front pilasters framing the open doorway (cleanly outside +/-0.22!)
    for (float px : {-0.435f, -0.255f, 0.255f, 0.435f}) {
        mb.addCylinder({px, 0.015f, 0.445f}, {px, 0.700f, 0.445f}, 0.030f, 0.026f, 10, stoneLight, false, false, 0.76f, 0.96f, 1.5f, trim, trim);
        mb.addBox({px - 0.040f, 0.015f, 0.405f}, {px + 0.040f, 0.065f, 0.485f}, stoneDark * 1.15f, 0.3f, 0.2f, 0.70f, 0.88f, false, trim);
        mb.addBox({px - 0.042f, 0.685f, 0.402f}, {px + 0.042f, 0.720f, 0.488f}, stoneLight, 0.3f, 0.2f, 0.86f, 1.0f, true, trim);
    }

    // Overhanging stone roof cornice + Triangular Gothic Pediment Roof (y = 0.72..0.92)
    mb.addBox({-0.51f, 0.720f, -0.50f}, {0.51f, 0.765f, 0.48f}, stoneLight, 2.0f, 0.2f, 0.86f, 1.0f, true, trim);
    const float pY0 = 0.765f, pYPeak = 0.920f, pZ0 = -0.48f, pZ1 = 0.47f;
    mb.addTri({-0.48f, pY0, pZ1}, { 0.48f, pY0, pZ1}, {0.0f, pYPeak, pZ1}, {0, 1}, {1, 1}, {0.5f, 0}, stoneMain, 0.90f, 0.90f, 1.0f, {0, 0, 1}, trim);
    mb.addTri({ 0.48f, pY0, pZ0}, {-0.48f, pY0, pZ0}, {0.0f, pYPeak, pZ0}, {0, 1}, {1, 1}, {0.5f, 0}, stoneMain, 0.88f, 0.88f, 1.0f, {0, 0, -1}, trim);
    mb.addQuad({-0.52f, pY0 - 0.005f, pZ0 - 0.01f}, {-0.52f, pY0 - 0.005f, pZ1 + 0.015f}, {0.0f, pYPeak + 0.012f, pZ1 + 0.015f}, {0.0f, pYPeak + 0.012f, pZ0 - 0.01f},
               {0, 0}, {2, 0}, {2, 1}, {0, 1}, stoneDark * 1.15f, 0.86f, 0.88f, 0.98f, 0.98f, Vec3(0.0f), trim);
    mb.addQuad({0.0f, pYPeak + 0.012f, pZ0 - 0.01f}, {0.0f, pYPeak + 0.012f, pZ1 + 0.015f}, {0.52f, pY0 - 0.005f, pZ1 + 0.015f}, {0.52f, pY0 - 0.005f, pZ0 - 0.01f},
               {0, 0}, {2, 0}, {2, 1}, {0, 1}, stoneDark * 1.15f, 0.98f, 0.98f, 0.88f, 0.86f, Vec3(0.0f), trim);

    // Sculpted Stone Finial Cross crowning the front pediment peak (y = 0.90..1.00)
    mb.addBox({-0.016f, 0.905f, 0.440f}, {0.016f, 1.000f, 0.470f}, stoneLight, 0.2f, 0.5f, 0.92f, 1.0f, false, trim);
    mb.addBox({-0.052f, 0.954f, 0.440f}, {0.052f, 0.978f, 0.470f}, stoneLight, 0.5f, 0.2f, 0.92f, 1.0f, true, trim);
    return std::move(mb.data);
}

// 5. CemeteryGate (Real-world meters: ~8.0m wide, 5.4m tall, open 5.6m walkable archway!):
//    Twin weathered stone gate pillars with classical stone urn finials & ornate black wrought-iron arch!
MeshData buildCemeteryGate() {
    MeshBuilder mb;
    const Vec3 stoneMain{0.62f, 0.61f, 0.58f};
    const Vec3 stoneDark{0.46f, 0.46f, 0.44f};
    const Vec3 stoneLight{0.72f, 0.71f, 0.68f};
    const Vec3 wroughtIron{0.11f, 0.12f, 0.14f};
    const Vec4 trim = solidTrimBone();

    // Twin weathered stone gate pillars centered at x = +/-3.40m (x in [-4.0..-2.8] & [+2.8..+4.0] -> 5.6m open arch!)
    for (float sx : {-1.0f, 1.0f}) {
        float px = sx * 3.40f;
        // Stepped granite base, shaft, recessed panel accent & overhanging cornice cap
        mb.addBox({px - 0.60f, 0.00f, -0.60f}, {px + 0.60f, 0.45f, 0.60f}, stoneDark, 1.0f, 0.4f, 0.64f, 0.88f, false, trim);
        mb.addBox({px - 0.50f, 0.45f, -0.50f}, {px + 0.50f, 3.50f, 0.50f}, stoneMain, 1.0f, 2.2f, 0.74f, 0.96f, false, trim);
        mb.addBox({px - 0.52f, 0.85f, -0.32f}, {px + 0.52f, 3.15f, 0.32f}, stoneDark * 1.12f, 0.6f, 1.5f, 0.76f, 0.94f, false, trim);
        mb.addBox({px - 0.64f, 3.50f, -0.64f}, {px + 0.64f, 3.82f, 0.64f}, stoneLight, 1.2f, 0.3f, 0.86f, 1.0f, true, trim);

        // Classical lathe-turned stone urn finial atop each pillar (y = 3.82..4.58m)
        std::vector<MeshBuilder::LathePt> urn = {
            {3.82f, 0.28f, stoneDark * 1.1f, 0.82f},
            {3.92f, 0.22f, stoneMain,        0.86f},
            {4.02f, 0.14f, stoneMain,        0.88f},
            {4.22f, 0.30f, stoneLight,       0.94f},
            {4.36f, 0.26f, stoneLight,       0.96f},
            {4.46f, 0.18f, stoneMain,        0.96f},
            {4.56f, 0.08f, stoneLight,       1.00f},
            {4.60f, 0.001f, stoneLight,      1.00f}
        };
        mb.addLathe(urn, 14, false, {px, 0.0f, 0.0f}, true, trim);

        // Ajar ornate black wrought-iron gate wings swung open inward (-Z) flanking the open 5.6m corridor!
        float hingeX = sx * 2.86f;
        mb.addBox({hingeX - 0.04f, 0.22f, -1.65f}, {hingeX + 0.04f, 0.34f, 0.02f}, wroughtIron, 0.2f, 1.0f, 0.74f, 0.90f, true, trim);
        mb.addBox({hingeX - 0.04f, 2.28f, -1.65f}, {hingeX + 0.04f, 2.40f, 0.02f}, wroughtIron, 0.2f, 1.0f, 0.82f, 0.96f, true, trim);
        for (int p = 0; p < 7; ++p) {
            float pz = lerpf(-1.58f, -0.10f, float(p) / 6.0f);
            float topY = 2.48f + 0.36f * (1.0f - float(p) / 6.0f);
            mb.addCylinder({hingeX, 0.24f, pz}, {hingeX, topY, pz}, 0.020f, 0.018f, 6, wroughtIron, false, false, 0.78f, 0.94f, 1.0f, trim, trim);
            mb.addCylinder({hingeX, topY, pz}, {hingeX, topY + 0.16f, pz}, 0.032f, 0.004f, 6, wroughtIron, false, true, 0.84f, 1.0f, 1.0f, trim, trim);
        }
    }

    // Ornate Black Wrought-Iron Overarching Memorial Arch spanning x in [-2.90, +2.90]!
    constexpr int ARCH_SEGS = 16;
    const float spanX = 2.90f;
    auto evalLowerY = [](float u) { return 3.25f + 1.32f * std::sin(u * PI); };
    auto evalUpperY = [](float u) { return 3.68f + 1.32f * std::sin(u * PI); };
    for (int i = 0; i < ARCH_SEGS; ++i) {
        float u0 = float(i) / float(ARCH_SEGS);
        float u1 = float(i + 1) / float(ARCH_SEGS);
        float x0 = lerpf(-spanX, spanX, u0);
        float x1 = lerpf(-spanX, spanX, u1);
        Vec3 lo0{x0, evalLowerY(u0), 0.0f}, lo1{x1, evalLowerY(u1), 0.0f};
        Vec3 hi0{x0, evalUpperY(u0), 0.0f}, hi1{x1, evalUpperY(u1), 0.0f};
        mb.addCylinder(lo0, lo1, 0.055f, 0.055f, 8, wroughtIron, true, true, 0.84f, 0.98f, 1.0f, trim, trim);
        mb.addCylinder(hi0, hi1, 0.055f, 0.055f, 8, wroughtIron, true, true, 0.84f, 0.98f, 1.0f, trim, trim);
        // Vertical decorative iron spear pickets between lower and upper arch ribs
        if (i > 0) {
            mb.addCylinder(lo0, hi0, 0.024f, 0.024f, 6, wroughtIron, false, false, 0.82f, 0.96f, 1.0f, trim, trim);
            mb.addCylinder(hi0, hi0 + Vec3{0.0f, 0.22f, 0.0f}, 0.032f, 0.004f, 6, wroughtIron, false, true, 0.86f, 1.0f, 1.0f, trim, trim);
        }
    }

    // Central Wrought-Iron Memorial Cross Crest crowning the arch peak (y = 4.98..5.48m)
    mb.addCylinder({0.0f, 4.55f, 0.0f}, {0.0f, 5.48f, 0.0f}, 0.038f, 0.030f, 8, wroughtIron, false, true, 0.88f, 1.0f, 1.0f, trim, trim);
    mb.addCylinder({-0.28f, 5.24f, 0.0f}, {0.28f, 5.24f, 0.0f}, 0.030f, 0.030f, 8, wroughtIron, true, true, 0.88f, 1.0f, 1.0f, trim, trim);
    return std::move(mb.data);
}

// 6. BeachBar (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y):
//    Open-air Tropical Tiki Beach Bar with timber deck, 6 bamboo posts, layered golden-straw
//    thatched roof, U-shaped bamboo bar counter, back bottle shelf, 6 barstools & surfboard sign!
MeshData buildBeachBar() {
    MeshBuilder mb;
    const Vec3 deckWood{0.62f, 0.44f, 0.28f};
    const Vec3 bambooCol{0.76f, 0.62f, 0.34f};
    const Vec3 bambooDark{0.54f, 0.40f, 0.20f};
    const Vec3 thatchGold{0.84f, 0.70f, 0.36f};
    const Vec3 thatchShade{0.68f, 0.54f, 0.26f};
    const Vec3 barTopWood{0.46f, 0.26f, 0.14f};
    const Vec3 surfTeal{0.14f, 0.74f, 0.78f};
    const Vec3 surfCoral{0.96f, 0.42f, 0.30f};
    const Vec3 bulbWarm{1.00f, 0.92f, 0.64f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();

    // 1. Warm weathered timber deck floor (indoorBone -> dry under thatched canopy!)
    mb.addBox({-0.50f, 0.00f, -0.50f}, {0.50f, 0.020f, 0.50f}, deckWood, 4.0f, 4.0f, 0.76f, 0.96f, false, inB);
    mb.addBox({-0.51f, 0.00f, -0.51f}, {0.51f, 0.014f, 0.51f}, bambooDark, 4.0f, 0.2f, 0.68f, 0.86f, false, inB);

    // 2. 6 Sturdy bamboo/timber corner & side support posts + horizontal string-light rafters!
    for (float px : {-0.44f, 0.44f}) {
        for (float pz : {-0.44f, 0.0f, 0.44f}) {
            mb.addCylinder({px, 0.020f, pz}, {px, 0.58f, pz}, 0.034f, 0.028f, 10, bambooCol, false, false, 0.76f, 0.96f, 2.0f, inB, inB);
            mb.addCylinder({px, 0.50f, pz}, {px, 0.55f, pz}, 0.040f, 0.040f, 8, bambooDark, true, true, 0.80f, 0.96f, 1.0f, inB, inB);
        }
        // Longitudinal side eaves beam + warm glowing festoon string-light bulbs
        mb.addCylinder({px, 0.56f, -0.47f}, {px, 0.56f, 0.47f}, 0.024f, 0.024f, 8, bambooDark, true, true, 0.84f, 0.98f, 1.0f, inB, inB);
    }
    for (float pz : {-0.44f, 0.0f, 0.44f}) {
        mb.addCylinder({-0.47f, 0.56f, pz}, {0.47f, 0.56f, pz}, 0.024f, 0.024f, 8, bambooDark, true, true, 0.84f, 0.98f, 1.0f, inB, inB);
    }
    // Warm tropical string-light bulbs hanging along front & side eaves beams
    for (int i = -3; i <= 3; ++i) {
        float bx = float(i) * 0.12f;
        mb.addEllipsoid({bx, 0.525f, 0.44f}, {0.015f, 0.020f, 0.015f}, 5, 6, bulbWarm, 0.0f, 1u, 1.0f, 1.0f, inB);
    }

    // 3. Pitched 3-tier layered golden-straw thatched tiki roof overhang + bamboo ridge beam!
    mb.addFrustum(0.0f, 0.0f, 0.54f, 0.70f, 0.58f, 0.58f, 0.44f, 0.42f, thatchShade, 4.0f, 1.5f, 0.78f, 0.94f, true, true, trim);
    mb.addFrustum(0.0f, 0.0f, 0.67f, 0.84f, 0.47f, 0.45f, 0.28f, 0.24f, thatchGold, 3.5f, 1.5f, 0.84f, 0.98f, true, true, trim);
    mb.addFrustum(0.0f, 0.0f, 0.81f, 0.98f, 0.31f, 0.27f, 0.14f, 0.04f, thatchGold * 1.05f, 2.5f, 1.5f, 0.90f, 1.0f, true, true, trim);
    mb.addCylinder({-0.18f, 0.985f, 0.0f}, {0.18f, 0.985f, 0.0f}, 0.024f, 0.024f, 8, bambooDark, true, true, 0.90f, 1.0f, 1.0f, trim, trim);

    // 4. Decorative wooden surfboard sign board mounted on the +Z front gable!
    mb.addEllipsoid({0.0f, 0.65f, 0.545f}, {0.26f, 0.068f, 0.022f}, 8, 12, surfTeal, 0.0f, 1u, 0.90f, 1.0f, trim);
    mb.addBox({-0.18f, 0.635f, 0.558f}, {0.18f, 0.665f, 0.574f}, surfCoral, 1.0f, 0.2f, 0.94f, 1.0f, false, trim);

    // 5. U-Shaped Bamboo & Tropical Wood Bar Counter + Back Bottle Display Shelf (indoorBone!)
    // Front bar span + left & right U-wings
    mb.addBox({-0.28f, 0.020f,  0.10f}, { 0.28f, 0.22f, 0.19f}, bambooCol, 2.5f, 0.8f, 0.76f, 0.94f, false, inB);
    mb.addBox({-0.28f, 0.020f, -0.22f}, {-0.19f, 0.22f, 0.10f}, bambooCol * 0.96f, 1.5f, 0.8f, 0.76f, 0.94f, false, inB);
    mb.addBox({ 0.19f, 0.020f, -0.22f}, { 0.28f, 0.22f, 0.10f}, bambooCol * 0.96f, 1.5f, 0.8f, 0.76f, 0.94f, false, inB);
    // Overhanging polished mahogany bar top
    mb.addBox({-0.31f, 0.22f,  0.08f}, { 0.31f, 0.255f, 0.22f}, barTopWood, 2.5f, 0.3f, 0.84f, 0.98f, true, inB);
    mb.addBox({-0.31f, 0.22f, -0.24f}, {-0.17f, 0.255f, 0.08f}, barTopWood, 1.5f, 0.3f, 0.84f, 0.98f, true, inB);
    mb.addBox({ 0.17f, 0.22f, -0.24f}, { 0.31f, 0.255f, 0.08f}, barTopWood, 1.5f, 0.3f, 0.84f, 0.98f, true, inB);

    // Back bottle display cabinet & colorful tropical drink bottles
    mb.addBox({-0.26f, 0.020f, -0.37f}, {0.26f, 0.22f, -0.29f}, bambooDark, 2.0f, 0.6f, 0.74f, 0.92f, false, inB);
    for (float sy : {0.28f, 0.38f}) {
        mb.addBox({-0.24f, sy, -0.36f}, {0.24f, sy + 0.018f, -0.30f}, barTopWood, 1.5f, 0.2f, 0.82f, 0.96f, true, inB);
    }
    const Vec3 bottleCols[5] = {
        {0.20f, 0.72f, 0.30f}, {0.92f, 0.62f, 0.14f}, {0.88f, 0.22f, 0.24f},
        {0.22f, 0.66f, 0.88f}, {0.94f, 0.88f, 0.36f}
    };
    for (int b = 0; b < 5; ++b) {
        float bx = lerpf(-0.18f, 0.18f, float(b) / 4.0f);
        mb.addCylinder({bx, 0.298f, -0.33f}, {bx, 0.365f, -0.33f}, 0.014f, 0.008f, 6, bottleCols[b], false, true, 0.88f, 1.0f, 1.0f, inB, inB);
        mb.addCylinder({bx, 0.398f, -0.33f}, {bx, 0.455f, -0.33f}, 0.013f, 0.007f, 6, bottleCols[(b + 2) % 5], false, true, 0.88f, 1.0f, 1.0f, inB, inB);
    }

    // 6. 6 Tropical Bamboo Barstools around front & sides of U-shaped bar (indoorBone!)
    const Vec2 stoolPos[6] = {
        {-0.14f,  0.30f}, { 0.14f,  0.30f},
        {-0.36f,  0.04f}, {-0.36f, -0.14f},
        { 0.36f,  0.04f}, { 0.36f, -0.14f}
    };
    for (const auto& sp : stoolPos) {
        mb.addCylinder({sp.x, 0.155f, sp.y}, {sp.x, 0.178f, sp.y}, 0.042f, 0.042f, 10, barTopWood * 1.15f, true, true, 0.84f, 0.98f, 1.0f, inB, inB);
        mb.addCylinder({sp.x, 0.020f, sp.y}, {sp.x, 0.158f, sp.y}, 0.014f, 0.012f, 8, bambooCol, false, false, 0.74f, 0.90f, 1.0f, inB, inB);
        mb.addCylinder({sp.x, 0.020f, sp.y}, {sp.x, 0.038f, sp.y}, 0.036f, 0.022f, 8, bambooDark, false, true, 0.70f, 0.86f, 1.0f, inB, inB);
    }
    return std::move(mb.data);
}

// 7. BeachUmbrella (Real-world meters: ~2.6m diameter canopy, 2.35m tall):
//    Smooth 8-panel scalloped/conical striped canopy, tilted natural wood pole & woven beach towel!
MeshData buildBeachUmbrella() {
    MeshBuilder mb;
    const Vec3 woodPole{0.68f, 0.50f, 0.30f};
    const Vec3 stripeBright{1.00f, 1.00f, 1.00f}; // Tinted brightly by instance albedoTint!
    const Vec3 stripeContrast{0.58f, 0.58f, 0.62f}; // Alternating contrast stripe for unmistakable coastal stripes!
    const Vec3 towelBase{0.96f, 0.94f, 0.88f};
    const Vec3 towelStripe{0.78f, 0.78f, 0.82f};
    const Vec4 trim = solidTrimBone();

    // Gently tilted natural wood center pole anchored in sand at (0, 0, 0) -> apex at (0.24, 2.34, 0)
    const Vec3 baseP{0.0f, 0.0f, 0.0f};
    const Vec3 apexP{0.24f, 2.34f, 0.0f};
    const Vec3 axis = normalize(apexP - baseP);
    const Vec3 right = normalize(cross(Vec3{0.0f, 0.0f, 1.0f}, axis));
    const Vec3 fwd   = cross(axis, right);

    mb.addCylinder(baseP, apexP + axis * 0.06f, 0.028f, 0.024f, 10, woodPole, false, true, 0.70f, 0.96f, 3.0f, trim, trim);
    mb.addEllipsoid(apexP + axis * 0.07f, {0.042f, 0.042f, 0.042f}, 6, 8, woodPole * 0.90f, 0.0f, 1u, 0.88f, 1.0f, trim);

    // Smooth 8-panel domed/scalloped beach umbrella canopy (radius 1.32m -> 2.64m diameter!)
    constexpr int PANELS = 8;
    const float rRings[4] = {0.00f, 0.46f, 0.96f, 1.32f};
    const float hRings[4] = {0.00f, -0.09f, -0.25f, -0.46f};
    auto evalCanopyPt = [&](float r, float hOff, float angle) {
        Vec3 radial = right * std::cos(angle) + fwd * std::sin(angle);
        return apexP + axis * hOff + radial * r;
    };

    for (int p = 0; p < PANELS; ++p) {
        float a0 = (TWO_PI * float(p)) / float(PANELS);
        float a1 = (TWO_PI * float(p + 1)) / float(PANELS);
        float aMid = 0.5f * (a0 + a1);
        Vec3 radMid = right * std::cos(aMid) + fwd * std::sin(aMid);
        const Vec3& panelCol = (p & 1) ? stripeContrast : stripeBright;
        const Vec3 underCol = panelCol * 0.78f;

        // Apex triangle + 2 curved dome bands (explicit outward/inward normals guarantee exact winding!)
        Vec3 c0 = evalCanopyPt(rRings[1], hRings[1], a0);
        Vec3 c1 = evalCanopyPt(rRings[1], hRings[1], a1);
        Vec3 nApex = normalize(axis * 0.95f + radMid * 0.22f);
        mb.addTri(apexP, c0, c1, {0.5f, 0.0f}, {0.0f, 0.33f}, {1.0f, 0.33f}, panelCol, 1.0f, 0.96f, 0.96f, nApex, trim);
        mb.addTri(apexP - axis * 0.006f, c1 - axis * 0.006f, c0 - axis * 0.006f, {0.5f, 0.0f}, {1.0f, 0.33f}, {0.0f, 0.33f}, underCol, 0.80f, 0.76f, 0.76f, -nApex, trim);

        for (int ring = 1; ring < 3; ++ring) {
            Vec3 q00 = evalCanopyPt(rRings[ring],     hRings[ring],     a0);
            Vec3 q01 = evalCanopyPt(rRings[ring],     hRings[ring],     a1);
            Vec3 q10 = evalCanopyPt(rRings[ring + 1], hRings[ring + 1], a0);
            Vec3 q11 = evalCanopyPt(rRings[ring + 1], hRings[ring + 1], a1);
            float v0 = float(ring) / 3.0f, v1 = float(ring + 1) / 3.0f;
            Vec3 nBand = normalize(axis * (ring == 1 ? 0.88f : 0.76f) + radMid * (ring == 1 ? 0.42f : 0.62f));
            mb.addQuad(q00, q01, q11, q10, {0, v0}, {1, v0}, {1, v1}, {0, v1}, panelCol, 0.96f, 0.96f, 0.88f, 0.88f, nBand, trim);
            mb.addQuad(q01 - axis * 0.006f, q00 - axis * 0.006f, q10 - axis * 0.006f, q11 - axis * 0.006f,
                       {1, v0}, {0, v0}, {0, v1}, {1, v1}, underCol, 0.76f, 0.76f, 0.70f, 0.70f, -nBand, trim);
        }

        // Scalloped hanging valance flap around the outer perimeter
        Vec3 rim0 = evalCanopyPt(rRings[3], hRings[3], a0);
        Vec3 rim1 = evalCanopyPt(rRings[3], hRings[3], a1);
        Vec3 val0 = rim0 - axis * 0.14f;
        Vec3 val1 = rim1 - axis * 0.14f;
        mb.addQuad(rim0, rim1, val1, val0, {0, 0}, {1, 0}, {1, 0.3f}, {0, 0.3f}, panelCol * 0.96f, 0.90f, 0.90f, 0.84f, 0.84f, radMid, trim);
        mb.addQuad(rim1, rim0, val0, val1, {1, 0}, {0, 0}, {0, 0.3f}, {1, 0.3f}, underCol, 0.72f, 0.72f, 0.68f, 0.68f, -radMid, trim);

        // Interior wooden umbrella rib spoke
        mb.addCylinder(apexP - axis * 0.54f, evalCanopyPt(rRings[2], hRings[2] - 0.02f, a0), 0.010f, 0.008f, 5, woodPole * 0.86f, false, false, 0.74f, 0.84f, 1.0f, trim, trim);
    }

    // Striped woven beach towel / lounger pad laid beside the umbrella base + rolled headrest pillow!
    mb.addBox({-0.55f, 0.00f, 0.32f}, {1.25f, 0.032f, 1.18f}, towelBase, 2.0f, 1.0f, 0.82f, 0.96f, false, trim);
    for (int s = 0; s < 5; ++s) {
        float sx0 = lerpf(-0.48f, 1.05f, float(s) / 4.5f);
        mb.addBox({sx0, 0.030f, 0.33f}, {sx0 + 0.14f, 0.038f, 1.17f}, towelStripe, 0.3f, 1.0f, 0.88f, 0.98f, false, trim);
    }
    mb.addCylinder({-0.44f, 0.085f, 0.38f}, {-0.44f, 0.085f, 1.12f}, 0.072f, 0.072f, 10, stripeBright, true, true, 0.86f, 0.98f, 1.0f, trim, trim);
    return std::move(mb.data);
}

// 8. RainUmbrella (Real-world meters: ~1.15m diameter curved dome, 0.95m shaft,
//    origin (0, 0, 0) at the wooden J-handle grip so pedestrians hold it cleanly!):
MeshData buildRainUmbrella() {
    MeshBuilder mb;
    const Vec3 canopyWhite{1.00f, 1.00f, 1.00f}; // Tinted cleanly by instance albedoTint per pedestrian!
    const Vec3 canopyUnder{0.82f, 0.82f, 0.84f};
    const Vec3 steelDark{0.18f, 0.19f, 0.22f};
    const Vec3 handleWood{0.44f, 0.24f, 0.13f};
    const Vec4 trim = solidTrimBone();

    // Curved wooden J-handle with hand-grip centered at origin (0, 0, 0)!
    mb.addCylinder({0.0f, -0.055f, 0.0f}, {0.0f, 0.085f, 0.0f}, 0.015f, 0.014f, 10, handleWood, false, true, 0.80f, 0.96f, 1.0f, trim, trim);
    constexpr int HOOK_SEGS = 6;
    const float hookR = 0.044f;
    for (int i = 0; i < HOOK_SEGS; ++i) {
        float a0 = PI * float(i) / float(HOOK_SEGS);
        float a1 = PI * float(i + 1) / float(HOOK_SEGS);
        Vec3 p0{0.0f, -0.055f - std::sin(a0) * hookR, -hookR + std::cos(a0) * hookR};
        Vec3 p1{0.0f, -0.055f - std::sin(a1) * hookR, -hookR + std::cos(a1) * hookR};
        mb.addCylinder(p0, p1, 0.014f, 0.014f, 8, handleWood, i == 0, i == HOOK_SEGS - 1, 0.78f, 0.94f, 1.0f, trim, trim);
    }

    // Slender dark steel shaft (y = 0.085..0.96m), sliding runner hub & tapered tip ferrule!
    mb.addCylinder({0.0f, 0.085f, 0.0f}, {0.0f, 0.965f, 0.0f}, 0.0085f, 0.0075f, 8, steelDark, false, false, 0.80f, 0.96f, 2.0f, trim, trim);
    mb.addCylinder({0.0f, 0.715f, 0.0f}, {0.0f, 0.755f, 0.0f}, 0.016f, 0.016f, 8, steelDark * 1.2f, true, true, 0.82f, 0.96f, 1.0f, trim, trim);
    mb.addCylinder({0.0f, 0.965f, 0.0f}, {0.0f, 1.035f, 0.0f}, 0.011f, 0.003f, 8, steelDark * 1.3f, false, true, 0.88f, 1.0f, 1.0f, trim, trim);

    // Sleek curved 8-ribbed domed rain canopy (y = 0.72..0.96m, radius = 0.58m -> 1.16m diameter!)
    constexpr int RIBS = 8;
    const float rRing[4] = {0.00f, 0.22f, 0.44f, 0.58f};
    const float yRing[4] = {0.960f, 0.930f, 0.848f, 0.720f};
    auto domePt = [](float r, float y, float a) {
        return Vec3{std::cos(a) * r, y, std::sin(a) * r};
    };

    for (int i = 0; i < RIBS; ++i) {
        float a0 = (TWO_PI * float(i)) / float(RIBS);
        float a1 = (TWO_PI * float(i + 1)) / float(RIBS);
        float aMid = 0.5f * (a0 + a1);
        Vec3 radMid{std::cos(aMid), 0.0f, std::sin(aMid)};

        Vec3 pTop{0.0f, yRing[0], 0.0f};
        Vec3 r10 = domePt(rRing[1], yRing[1], a0);
        Vec3 r11 = domePt(rRing[1], yRing[1], a1);
        Vec3 nApex = normalize(Vec3{0.0f, 0.96f, 0.0f} + radMid * 0.18f);
        mb.addTri(pTop, r11, r10, {0.5f, 0.0f}, {1.0f, 0.33f}, {0.0f, 0.33f}, canopyWhite, 1.0f, 0.96f, 0.96f, nApex, trim);
        mb.addTri(pTop - Vec3{0.0f, 0.004f, 0.0f}, r10 - Vec3{0.0f, 0.004f, 0.0f}, r11 - Vec3{0.0f, 0.004f, 0.0f},
                  {0.5f, 0.0f}, {0.0f, 0.33f}, {1.0f, 0.33f}, canopyUnder, 0.78f, 0.74f, 0.74f, -nApex, trim);

        for (int k = 1; k < 3; ++k) {
            Vec3 q00 = domePt(rRing[k],     yRing[k],     a0);
            Vec3 q01 = domePt(rRing[k],     yRing[k],     a1);
            Vec3 q10 = domePt(rRing[k + 1], yRing[k + 1], a0);
            Vec3 q11 = domePt(rRing[k + 1], yRing[k + 1], a1);
            float v0 = float(k) / 3.0f, v1 = float(k + 1) / 3.0f;
            Vec3 nBand = normalize(Vec3{0.0f, (k == 1 ? 0.86f : 0.64f), 0.0f} + radMid * (k == 1 ? 0.48f : 0.76f));
            mb.addQuad(q00, q01, q11, q10, {0, v0}, {1, v0}, {1, v1}, {0, v1}, canopyWhite, 0.96f, 0.96f, 0.88f, 0.88f, nBand, trim);
            mb.addQuad(q01 - Vec3{0.0f, 0.004f, 0.0f}, q00 - Vec3{0.0f, 0.004f, 0.0f},
                       q10 - Vec3{0.0f, 0.004f, 0.0f}, q11 - Vec3{0.0f, 0.004f, 0.0f},
                       {1, v0}, {0, v0}, {0, v1}, {1, v1}, canopyUnder, 0.74f, 0.74f, 0.68f, 0.68f, -nBand, trim);
        }

        // Interior dark steel stretcher rib from runner hub to mid-dome
        mb.addCylinder({0.0f, 0.735f, 0.0f}, domePt(rRing[2], yRing[2] - 0.01f, a0), 0.004f, 0.0035f, 5, steelDark, false, false, 0.76f, 0.88f, 1.0f, trim, trim);
    }
    return std::move(mb.data);
}

// 9. AnimalDog (Real-world meters: ~0.70m tall, 0.95m long, facing +Z, Mode 4 GPU quadruped skinning!):
//    Sculpted friendly dog with rounded chest/torso, tapered snout & black nose, floppy ears,
//    red collar with gold tag, happy upright wagging tail & 4 articulated legs!
MeshData buildAnimalDog() {
    MeshBuilder mb;
    const Vec3 coatMain{0.88f, 0.74f, 0.54f};
    const Vec3 coatBelly{0.97f, 0.92f, 0.82f};
    const Vec3 earCol{0.68f, 0.50f, 0.34f};
    const Vec3 collarRed{0.88f, 0.14f, 0.14f};
    const Vec3 tagGold{0.96f, 0.80f, 0.24f};
    const Vec3 noseBlack{0.08f, 0.07f, 0.07f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 0.48f, 0.28f, 0.92f);
    const Vec4 tailB = animalBone(6, 0.47f, -0.35f, 1.00f);

    // Sculpted dog chest, tucked waist, rounded haunches & fluffy cream chest ruff
    mb.addEllipsoid({0.0f, 0.42f,  0.14f}, {0.150f, 0.155f, 0.245f}, 10, 14, coatMain, 0.02f, 9101u, 0.76f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 0.41f, -0.17f}, {0.138f, 0.142f, 0.220f}, 10, 14, coatMain * 0.96f, 0.02f, 9102u, 0.74f, 0.96f, bodyB);
    mb.addEllipsoid({0.0f, 0.33f,  0.00f}, {0.110f, 0.080f, 0.240f},  8, 10, coatBelly, 0.01f, 9103u, 0.72f, 0.92f, bodyB);
    mb.addEllipsoid({0.0f, 0.39f,  0.27f}, {0.120f, 0.115f, 0.105f},  8, 10, coatBelly, 0.02f, 9104u, 0.82f, 0.98f, bodyB);

    // 4 Articulated canine legs with padded paws (parts 1..4)
    addOrganicLeg(mb, 1, -0.102f, 0.36f,  0.22f, 0.048f, 0.036f, 0.028f,  0.020f, coatMain, coatMain * 0.95f, coatBelly, 0.042f, 0.042f);
    addOrganicLeg(mb, 2,  0.102f, 0.36f,  0.22f, 0.048f, 0.036f, 0.028f,  0.020f, coatMain, coatMain * 0.95f, coatBelly, 0.042f, 0.042f);
    addOrganicLeg(mb, 3, -0.104f, 0.36f, -0.23f, 0.056f, 0.036f, 0.028f, -0.035f, coatMain, coatMain * 0.95f, coatBelly, 0.042f, 0.042f);
    addOrganicLeg(mb, 4,  0.104f, 0.36f, -0.23f, 0.056f, 0.036f, 0.028f, -0.035f, coatMain, coatMain * 0.95f, coatBelly, 0.042f, 0.042f);

    // Arched canine neck + bright red collar band with shiny gold tag!
    mb.addCylinder({0.0f, 0.45f, 0.26f}, {0.0f, 0.56f, 0.34f}, 0.095f, 0.082f, 10, coatMain, false, true, 0.82f, 0.98f, 1.0f, headB, headB);
    mb.addCylinder({0.0f, 0.485f, 0.285f}, {0.0f, 0.525f, 0.315f}, 0.104f, 0.098f, 12, collarRed, true, true, 0.86f, 1.0f, 1.0f, headB, headB);
    mb.addEllipsoid({0.0f, 0.455f, 0.382f}, {0.020f, 0.024f, 0.010f}, 6, 8, tagGold, 0.0f, 1u, 0.92f, 1.0f, headB);

    // Sculpted friendly dog head, tapered snout, glossy black nose, bright eyes & semi-floppy ears!
    mb.addEllipsoid({0.0f, 0.595f, 0.365f}, {0.105f, 0.102f, 0.118f}, 9, 12, coatMain * 1.03f, 0.01f, 9105u, 0.84f, 1.0f, headB);
    mb.addCylinder({0.0f, 0.565f, 0.435f}, {0.0f, 0.550f, 0.565f}, 0.068f, 0.042f, 10, coatBelly, false, true, 0.86f, 1.0f, 1.0f, headB, headB);
    mb.addEllipsoid({0.0f, 0.562f, 0.578f}, {0.032f, 0.025f, 0.022f}, 6, 8, noseBlack, 0.0f, 1u, 0.88f, 1.0f, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.064f, 0.625f, 0.448f}, {0.018f, 0.018f, 0.018f}, 6, 6, noseBlack, 0.0f, 1u, 0.92f, 1.0f, headB);
        // Cute semi-floppy dog ears arching slightly up then hanging beside cheeks
        mb.addEllipsoid({sx * 0.098f, 0.670f, 0.335f}, {0.038f, 0.048f, 0.045f}, 6, 8, earCol, 0.01f, 9106u, 0.82f, 0.98f, headB);
        mb.addEllipsoid({sx * 0.118f, 0.600f, 0.340f}, {0.028f, 0.072f, 0.044f}, 6, 8, earCol * 0.92f, 0.01f, 9107u, 0.78f, 0.96f, headB);
    }

    // Happy upright curved wagging dog tail (part 6)
    mb.addCylinder({0.0f, 0.47f, -0.34f}, {0.0f, 0.61f, -0.47f}, 0.034f, 0.026f, 8, coatMain, false, false, 0.82f, 0.96f, 1.0f, tailB, tailB);
    mb.addCylinder({0.0f, 0.61f, -0.47f}, {0.0f, 0.71f, -0.43f}, 0.026f, 0.012f, 8, coatBelly, false, true, 0.86f, 1.0f, 1.0f, tailB, tailB);
    return std::move(mb.data);
}

// 10. AnimalCat (Real-world meters: ~0.38m tall, 0.58m long, facing +Z, Mode 4 GPU quadruped skinning!):
//     Slender sculpted feline body, round head with crisp pointed triangular ears & pink nose,
//     tall gracefully curved upright tail & 4 slender articulated paws/legs!
MeshData buildAnimalCat() {
    MeshBuilder mb;
    const Vec3 furMain{0.92f, 0.90f, 0.88f};  // Neutral soft feline fur tinted per cat instance!
    const Vec3 furBelly{0.98f, 0.97f, 0.96f};
    const Vec3 earPink{0.96f, 0.68f, 0.72f};
    const Vec3 nosePink{0.96f, 0.54f, 0.60f};
    const Vec3 eyeCol{0.18f, 0.34f, 0.14f};
    const Vec4 bodyB = animalBone(0, 0.0f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 0.25f, 0.17f, 0.90f);
    const Vec4 tailB = animalBone(6, 0.25f, -0.21f, 1.00f);

    // Slender graceful feline ribcage, lithe waist & hindquarters
    mb.addEllipsoid({0.0f, 0.22f,  0.08f}, {0.076f, 0.078f, 0.148f}, 10, 14, furMain, 0.012f, 9201u, 0.76f, 0.98f, bodyB);
    mb.addEllipsoid({0.0f, 0.22f, -0.11f}, {0.074f, 0.076f, 0.138f}, 10, 14, furMain * 0.96f, 0.012f, 9202u, 0.74f, 0.96f, bodyB);
    mb.addEllipsoid({0.0f, 0.17f, -0.01f}, {0.056f, 0.042f, 0.145f},  8, 10, furBelly, 0.008f, 9203u, 0.74f, 0.92f, bodyB);

    // 4 Slender articulated feline legs & dainty paws (parts 1..4)
    addOrganicLeg(mb, 1, -0.052f, 0.19f,  0.14f, 0.024f, 0.018f, 0.014f,  0.012f, furMain, furMain * 0.96f, furBelly, 0.022f, 0.022f);
    addOrganicLeg(mb, 2,  0.052f, 0.19f,  0.14f, 0.024f, 0.018f, 0.014f,  0.012f, furMain, furMain * 0.96f, furBelly, 0.022f, 0.022f);
    addOrganicLeg(mb, 3, -0.054f, 0.19f, -0.14f, 0.029f, 0.018f, 0.014f, -0.022f, furMain, furMain * 0.96f, furBelly, 0.022f, 0.022f);
    addOrganicLeg(mb, 4,  0.054f, 0.19f, -0.14f, 0.029f, 0.018f, 0.014f, -0.022f, furMain, furMain * 0.96f, furBelly, 0.022f, 0.022f);

    // Short arched neck, round feline head, dainty muzzle, pink nose & crisp pointed triangular ears!
    mb.addCylinder({0.0f, 0.24f, 0.17f}, {0.0f, 0.295f, 0.215f}, 0.048f, 0.042f, 10, furMain, false, true, 0.82f, 0.98f, 1.0f, headB, headB);
    mb.addEllipsoid({0.0f, 0.305f, 0.235f}, {0.068f, 0.064f, 0.070f}, 9, 12, furMain * 1.03f, 0.008f, 9204u, 0.84f, 1.0f, headB);
    mb.addEllipsoid({0.0f, 0.285f, 0.295f}, {0.036f, 0.026f, 0.030f}, 7, 10, furBelly, 0.0f, 1u, 0.88f, 1.0f, headB);
    mb.addEllipsoid({0.0f, 0.292f, 0.324f}, {0.014f, 0.010f, 0.010f}, 6, 6, nosePink, 0.0f, 1u, 0.92f, 1.0f, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.038f, 0.320f, 0.290f}, {0.013f, 0.014f, 0.012f}, 6, 6, eyeCol, 0.0f, 1u, 0.92f, 1.0f, headB);
        // Crisp pointed triangular feline ears + soft pink inner ear cone
        mb.addCylinder({sx * 0.044f, 0.348f, 0.228f}, {sx * 0.056f, 0.405f, 0.224f}, 0.025f, 0.004f, 5, furMain * 0.96f, false, true, 0.86f, 1.0f, 1.0f, headB, headB);
        mb.addCylinder({sx * 0.044f, 0.352f, 0.236f}, {sx * 0.054f, 0.394f, 0.230f}, 0.014f, 0.003f, 5, earPink, false, true, 0.88f, 1.0f, 1.0f, headB, headB);
    }

    // Tall gracefully S-curved upright feline tail (part 6)
    mb.addCylinder({0.0f, 0.245f, -0.21f}, {0.0f, 0.355f, -0.29f}, 0.018f, 0.015f, 8, furMain, false, false, 0.82f, 0.96f, 1.0f, tailB, tailB);
    mb.addCylinder({0.0f, 0.355f, -0.29f}, {0.0f, 0.465f, -0.295f}, 0.015f, 0.013f, 8, furMain * 1.02f, false, false, 0.86f, 0.98f, 1.0f, tailB, tailB);
    mb.addCylinder({0.0f, 0.465f, -0.295f}, {0.0f, 0.515f, -0.245f}, 0.013f, 0.009f, 8, furBelly, false, true, 0.90f, 1.0f, 1.0f, tailB, tailB);
    return std::move(mb.data);
}

// ============================================================================
// 11g. Grand Royal Hotel & Casino, Interactive Casino Props, Delivery Depot
//      & Package, and Zoo Ranger Station Kiosk
// ============================================================================

// 1. HotelCasino (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y, facing +Z):
//    Opulent Art-Deco luxury Grand Royal Hotel & Casino tower with spacious
//    walk-in ground-floor casino & hotel lobby (y in [0, 0.16], doorHalfW=0.17),
//    red-carpet marquee entrance, coffered chandelier ceiling, curved mahogany
//    concierge desk along back wall (leaving gaming floor wide open!), and
//    tiered stepped Art-Deco setback luxury hotel tower crowned by a glowing spire!
MeshData buildHotelCasino() {
    MeshBuilder mb;
    const Vec3 creamMarble{0.94f, 0.90f, 0.82f};
    const Vec3 warmStone{0.85f, 0.79f, 0.69f};
    const Vec3 darkMarble{0.18f, 0.16f, 0.16f};
    const Vec3 goldTrim{0.90f, 0.73f, 0.28f};
    const Vec3 goldBright{0.98f, 0.84f, 0.38f};
    const Vec3 crimsonDeep{0.62f, 0.08f, 0.12f};
    const Vec3 carpetRed{0.76f, 0.10f, 0.14f};
    const Vec3 mahogany{0.34f, 0.15f, 0.09f};
    const Vec3 glowWarm{1.00f, 0.92f, 0.66f};
    const Vec3 ceilCream{0.96f, 0.93f, 0.86f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();

    // ---- 1. Exterior 2-Story Grand Casino & Hotel Suite Podium Shell (y in [0.0, 0.236], doorHalfW = 0.17) ----
    addExteriorGroundFloorWalls(mb, -0.49f, 0.49f, -0.49f, 0.48f, 0.456f, 0.00f, 0.236f, 0.17f,
                                creamMarble, 4.0f, 4.0f, 1.4f, rigidBone(), goldTrim, 0.74f, 0.96f);

    // Low dark-marble exterior base plinth flanking the entrance (strictly outside [-0.185, +0.185])
    mb.addBox({-0.50f, 0.000f,  0.478f}, {-0.185f, 0.028f, 0.510f}, darkMarble, 1.5f, 0.2f, 0.72f, 0.90f, false, trim);
    mb.addBox({ 0.185f, 0.000f, 0.478f}, { 0.50f,  0.028f, 0.510f}, darkMarble, 1.5f, 0.2f, 0.72f, 0.90f, false, trim);
    mb.addBox({-0.505f, 0.000f, -0.505f}, {-0.488f, 0.028f, 0.495f}, darkMarble, 2.0f, 0.2f, 0.70f, 0.88f, false, trim);
    mb.addBox({ 0.488f, 0.000f, -0.505f}, { 0.505f, 0.028f, 0.495f}, darkMarble, 2.0f, 0.2f, 0.70f, 0.88f, false, trim);
    mb.addBox({-0.505f, 0.000f, -0.505f}, { 0.505f, 0.028f, -0.488f}, darkMarble, 2.0f, 0.2f, 0.70f, 0.88f, false, trim);

    // Flush entrance marble apron + plush crimson red-carpet runner extending through the doorway!
    mb.addBox({-0.38f, 0.000f, 0.480f}, {0.38f, 0.0020f, 0.615f}, warmStone, 2.0f, 0.4f, 0.78f, 0.94f, false, trim);
    // Exterior portion of crimson runner with gold braided border strips (clean low profile matching 0.12m lobby slab!)
    mb.addBox({-0.150f, 0.0020f, 0.456f}, { 0.150f, 0.0033f, 0.605f}, carpetRed, 1.0f, 0.8f, 0.86f, 0.98f, false, trim);
    mb.addBox({-0.165f, 0.0020f, 0.456f}, {-0.150f, 0.0033f, 0.605f}, goldTrim,  0.2f, 0.8f, 0.88f, 1.00f, false, trim);
    mb.addBox({ 0.150f, 0.0020f, 0.456f}, { 0.165f, 0.0033f, 0.605f}, goldTrim,  0.2f, 0.8f, 0.88f, 1.00f, false, trim);

    // 6 Flanking Gold Fluted Art-Deco Columns along +Z entrance facade (outside doorHalfW = 0.17!)
    const float frontCols[6] = {-0.460f, -0.340f, -0.210f, 0.210f, 0.340f, 0.460f};
    for (float cx : frontCols) {
        mb.addBox({cx - 0.026f, 0.000f, 0.478f}, {cx + 0.026f, 0.024f, 0.526f}, darkMarble, 0.2f, 0.2f, 0.72f, 0.90f, false, trim);
        mb.addCylinder({cx, 0.024f, 0.502f}, {cx, 0.146f, 0.502f}, 0.020f, 0.018f, 12, goldTrim, false, false, 0.80f, 0.98f, 2.0f, trim, trim);
        mb.addBox({cx - 0.026f, 0.142f, 0.476f}, {cx + 0.026f, 0.160f, 0.528f}, goldBright, 0.2f, 0.2f, 0.90f, 1.00f, true, trim);
    }

    // Cantilevered Glowing Gold-and-Crimson Casino Marquee Canopy (z in [0.48, 0.62]) + Recessed Soffit Lights!
    mb.addBox({-0.370f, 0.148f, 0.476f}, {0.370f, 0.188f, 0.616f}, crimsonDeep, 2.5f, 0.4f, 0.84f, 0.98f, true, trim);
    // Stepped gold Art-Deco crown & lower fascia molding bands around marquee perimeter
    mb.addBox({-0.382f, 0.188f, 0.476f}, {0.382f, 0.198f, 0.624f}, goldBright, 2.5f, 0.15f, 0.92f, 1.00f, true, trim);
    mb.addBox({-0.380f, 0.144f, 0.476f}, {0.380f, 0.151f, 0.622f}, goldTrim,   2.5f, 0.15f, 0.86f, 0.98f, true, trim);
    // Illuminated warm golden marquee fascia panel + side glowing light rails
    mb.addBox({-0.330f, 0.156f, 0.614f}, {0.330f, 0.182f, 0.624f}, glowWarm, 2.0f, 0.2f, 1.00f, 1.00f, false, trim);
    mb.addBox({-0.376f, 0.158f, 0.490f}, {-0.368f, 0.180f, 0.610f}, glowWarm, 0.8f, 0.2f, 1.00f, 1.00f, false, trim);
    mb.addBox({ 0.368f, 0.158f, 0.490f}, { 0.376f, 0.180f, 0.610f}, glowWarm, 0.8f, 0.2f, 1.00f, 1.00f, false, trim);
    // Art-Deco stepped gold sunburst crown medallion rising above marquee centerline
    mb.addBox({-0.145f, 0.198f, 0.592f}, {0.145f, 0.214f, 0.620f}, goldTrim,   1.0f, 0.2f, 0.92f, 1.00f, true, trim);
    mb.addBox({-0.085f, 0.214f, 0.595f}, {0.085f, 0.228f, 0.618f}, goldBright, 0.6f, 0.2f, 0.95f, 1.00f, true, trim);
    mb.addBox({-0.055f, 0.200f, 0.617f}, {0.055f, 0.224f, 0.625f}, glowWarm,   0.4f, 0.2f, 1.00f, 1.00f, false, trim);
    // 3 Recessed glowing warm soffit light panels underneath the marquee canopy illuminating the red carpet!
    for (float lx : {-0.21f, 0.0f, 0.21f}) {
        mb.addBox({lx - 0.065f, 0.142f, 0.510f}, {lx + 0.065f, 0.146f, 0.585f}, glowWarm, 0.5f, 0.5f, 1.0f, 1.0f, true, trim);
    }

    // ---- 2. Spacious 2-Story Walk-In Casino Lobby + Grand Staircase + 2nd-Floor Hotel Suite Beds (ALL indoorBone!) ----
    const float ix0 = -0.466f, ix1 = 0.466f, iz0 = -0.466f, iz1 = 0.456f;
    const float fy = 0.0025f;    // Ground casino floor (exact 0.12m above padY on 48m hotel!)
    const float f2Bot = 0.111f;  // 1st-floor ceiling underside (~5.33m)
    const float f2Y = 0.118f;    // 2nd-floor luxury hotel suite deck (~5.66m above padY)
    const float cy = f2Bot;      // Ground casino ceiling height for 1st-floor pilasters/chandeliers
    const float cy2 = 0.228f;    // 2nd-floor suite ceiling (~10.94m above padY)
    const float wt = 0.018f;

    // Lush royal-crimson carpet ground floor slab & 2nd-floor ceiling slab
    mb.addBox({ix0 - wt, 0.0005f, iz0 - wt}, {ix1 + wt, fy, iz1 + wt}, crimsonDeep, 5.0f, 5.0f, 0.82f, 0.96f, false, inB);
    mb.addBox({ix0 - wt, cy2, iz0 - wt}, {ix1 + wt, 0.236f, iz1 + wt}, ceilCream, 4.0f, 4.0f, 0.88f, 0.98f, true, inB);

    // 2nd-Floor Mezzanine / Hotel Suite Floor Slab (split cleanly around the East Grand Stairwell cutout!)
    //   Stairwell cutout: x in [+0.352 .. +0.466], z in [-0.260 .. +0.360]
    const float stX0 = 0.354f, stX1 = 0.460f;
    const float stZBot = 0.340f, stZTop = -0.260f;
    // Main West/Center 2nd-floor deck (x in [ix0 .. stX0], full Z)
    mb.addBox({ix0, f2Bot, iz0}, {stX0, f2Y, iz1}, creamMarble * 0.92f, 4.0f, 4.0f, 0.80f, 0.96f, true, inB);
    // Top Landing deck North of stairs (x in [stX0 .. ix1], z in [iz0 .. stZTop])
    mb.addBox({stX0, f2Bot, iz0}, {ix1, f2Y, stZTop}, creamMarble * 0.92f, 1.5f, 1.5f, 0.80f, 0.96f, true, inB);
    // Front East Balcony stub South of stairs (x in [stX0 .. ix1], z in [stZBot + 0.02 .. iz1])
    mb.addBox({stX0, f2Bot, stZBot + 0.02f}, {ix1, f2Y, iz1}, creamMarble * 0.92f, 1.0f, 1.0f, 0.80f, 0.96f, true, inB);
    // Lush plush burgundy carpet over 2nd-floor hotel hallway & rooms
    mb.addBox({ix0 + 0.006f, f2Y, iz0 + 0.006f}, {stX0 - 0.004f, f2Y + 0.002f, iz1 - 0.006f}, crimsonDeep * 0.92f, 4.0f, 4.0f, 0.84f, 0.98f, false, inB);
    mb.addBox({stX0 - 0.004f, f2Y, iz0 + 0.006f}, {ix1 - 0.006f, f2Y + 0.002f, stZTop}, crimsonDeep * 0.92f, 1.2f, 1.2f, 0.84f, 0.98f, false, inB);

    // Grand 18-Step Marble & Crimson-Carpet Staircase climbing from Ground Casino (z=+0.34) to 2nd Floor (z=-0.26)!
    {
        constexpr int kSteps = 18;
        const float stepRun = (stZBot - stZTop) / float(kSteps);
        const float stepRise = (f2Y - fy) / float(kSteps);
        for (int s = 0; s < kSteps; ++s) {
            float yTop = fy + float(s + 1) * stepRise;
            float yBot = std::max(fy, yTop - stepRise * 1.45f);
            float zFront = stZBot - float(s) * stepRun;
            float zBack  = zFront - stepRun * 1.05f;
            // Cream marble stair tread
            mb.addBox({stX0, yBot, zBack}, {stX1, yTop, zFront}, creamMarble, 1.2f, 0.25f, 0.82f, 0.98f, true, inB);
            // Royal crimson carpet runner & gold stair-rod trim down the center of each step
            mb.addBox({stX0 + 0.018f, yTop, zBack + 0.002f}, {stX1 - 0.018f, yTop + 0.0018f, zFront - 0.002f}, carpetRed, 0.8f, 0.2f, 0.88f, 0.98f, false, inB);
            mb.addBox({stX0 + 0.014f, yTop, zFront - 0.004f}, {stX1 - 0.014f, yTop + 0.0025f, zFront}, goldBright, 0.8f, 0.1f, 0.92f, 1.00f, false, inB);
        }
        // Slanted solid marble stringer beam & brushed-gold balustrade handrail flanking the inner stair edge (x = stX0)
        mb.addCylinder({stX0 + 0.006f, fy + 0.024f, stZBot}, {stX0 + 0.006f, f2Y + 0.024f, stZTop}, 0.007f, 0.007f, 8, goldBright, true, true, 0.90f, 1.00f, 1.0f, inB, inB);
        mb.addCylinder({stX1 - 0.006f, fy + 0.024f, stZBot}, {stX1 - 0.006f, f2Y + 0.024f, stZTop}, 0.007f, 0.007f, 8, goldBright, true, true, 0.90f, 1.00f, 1.0f, inB, inB);
        for (int p = 0; p <= 6; ++p) {
            float u = float(p) / 6.0f;
            float py = lerpf(fy, f2Y, u);
            float pz = lerpf(stZBot, stZTop, u);
            mb.addCylinder({stX0 + 0.006f, py, pz}, {stX0 + 0.006f, py + 0.024f, pz}, 0.0045f, 0.0045f, 6, mahogany, false, false, 0.82f, 0.96f, 1.0f, inB, inB);
        }
        // 2nd-floor safety brass guardrail along the stairwell edge (x = stX0, z in [stZTop .. stZBot + 0.02])
        mb.addBox({stX0 - 0.008f, f2Y + 0.020f, stZTop}, {stX0 + 0.004f, f2Y + 0.025f, stZBot + 0.02f}, goldBright, 0.2f, 2.0f, 0.92f, 1.00f, true, inB);
        mb.addBox({stX0 - 0.006f, f2Y + 0.002f, stZTop}, {stX0 + 0.002f, f2Y + 0.006f, stZBot + 0.02f}, mahogany,   0.2f, 2.0f, 0.80f, 0.94f, true, inB);
        for (int b = 0; b <= 8; ++b) {
            float bz = lerpf(stZTop + 0.01f, stZBot + 0.01f, float(b) / 8.0f);
            mb.addCylinder({stX0 - 0.002f, f2Y, bz}, {stX0 - 0.002f, f2Y + 0.022f, bz}, 0.0038f, 0.0038f, 6, goldTrim, false, false, 0.86f, 0.98f, 1.0f, inB, inB);
        }
    }

    // 2nd-Floor Luxury Hotel Guest Suites with 4 Sculpted King-Size Beds, Nightstands, Glowing Lamps & Room Dividers!
    {
        const Vec3 sheetWhite{0.96f, 0.95f, 0.92f};
        const Vec3 duvetRoyalBlue{0.14f, 0.28f, 0.56f};
        const Vec3 duvetEmerald{0.12f, 0.44f, 0.30f};
        const Vec3 duvetBurgundy{0.58f, 0.10f, 0.18f};
        const Vec3 duvetGold{0.78f, 0.56f, 0.18f};
        const Vec3 rugCream{0.88f, 0.83f, 0.72f};

        // Helper to build a detailed king-size luxury hotel bed (facing +Z or +X) with nightstands & lamps!
        auto addHotelBed = [&](float bx, float bz, bool faceEast, const Vec3& duvetCol) {
            // Bed extents in normalized HotelCasino units (w=40m, h=48m, d=28m -> 0.065 X = 2.6m wide, 0.092 Z = 2.58m long)
            const float bw = faceEast ? 0.048f : 0.036f; // half-width along X
            const float bd = faceEast ? 0.052f : 0.064f; // half-length along Z
            const float bedBaseY = f2Y + 0.002f;
            const float mattBot  = bedBaseY + 0.008f;
            const float mattTop  = mattBot + 0.009f;

            // Plush cream under-bed area rug
            mb.addBox({bx - bw - 0.025f, f2Y + 0.002f, bz - bd - 0.025f},
                      {bx + bw + 0.025f, f2Y + 0.0035f, bz + bd + 0.025f}, rugCream, 1.2f, 1.2f, 0.86f, 0.98f, false, inB);
            // Mahogany bed platform frame + gilded trim
            mb.addBox({bx - bw, bedBaseY, bz - bd}, {bx + bw, mattBot, bz + bd}, mahogany, 1.0f, 1.0f, 0.72f, 0.88f, false, inB);
            // Crisp white mattress
            mb.addBox({bx - bw * 0.94f, mattBot, bz - bd * 0.94f}, {bx + bw * 0.94f, mattTop, bz + bd * 0.94f}, sheetWhite, 1.0f, 1.0f, 0.86f, 0.98f, false, inB);

            if (!faceEast) {
                // Headboard on North (-Z), bed faces South (+Z)
                mb.addBox({bx - bw * 1.04f, bedBaseY, bz - bd - 0.008f}, {bx + bw * 1.04f, mattTop + 0.022f, bz - bd + 0.004f}, mahogany, 1.0f, 0.6f, 0.76f, 0.94f, false, inB);
                mb.addBox({bx - bw * 1.06f, mattTop + 0.020f, bz - bd - 0.009f}, {bx + bw * 1.06f, mattTop + 0.024f, bz - bd + 0.006f}, goldBright, 1.0f, 0.1f, 0.90f, 1.00f, true, inB);
                // Quilted royal duvet blanket covering lower 72% of bed + gold runner throw
                mb.addBox({bx - bw * 0.98f, mattBot + 0.003f, bz - bd * 0.30f}, {bx + bw * 0.98f, mattTop + 0.0025f, bz + bd * 0.97f}, duvetCol, 1.0f, 1.0f, 0.84f, 0.98f, false, inB);
                mb.addBox({bx - bw * 0.99f, mattTop + 0.002f, bz + bd * 0.50f}, {bx + bw * 0.99f, mattTop + 0.0035f, bz + bd * 0.78f}, goldTrim, 1.0f, 0.3f, 0.88f, 1.00f, false, inB);
                // Twin plump white hotel pillows
                for (float ps : {-0.45f, 0.45f}) {
                    mb.addEllipsoid({bx + ps * bw, mattTop + 0.004f, bz - bd * 0.66f}, {bw * 0.36f, 0.0045f, bd * 0.22f}, 6, 8, sheetWhite, 0.0f, 1u, 0.92f, 1.00f, inB);
                }
                // Flanking mahogany nightstands & glowing warm bedside lamps
                for (float ns : {-1.0f, 1.0f}) {
                    float nx = bx + ns * (bw + 0.018f);
                    float nz = bz - bd * 0.72f;
                    mb.addBox({nx - 0.012f, bedBaseY, nz - 0.016f}, {nx + 0.012f, bedBaseY + 0.014f, nz + 0.016f}, mahogany, 0.4f, 0.4f, 0.74f, 0.90f, false, inB);
                    mb.addCylinder({nx, bedBaseY + 0.014f, nz}, {nx, bedBaseY + 0.022f, nz}, 0.003f, 0.002f, 6, goldTrim, false, false, 0.88f, 0.98f, 1.0f, inB, inB);
                    mb.addEllipsoid({nx, bedBaseY + 0.025f, nz}, {0.008f, 0.0055f, 0.010f}, 6, 8, glowWarm, 0.0f, 1u, 1.00f, 1.00f, inB);
                }
            } else {
                // Headboard on West (-X), bed faces East (+X)
                mb.addBox({bx - bw - 0.008f, bedBaseY, bz - bd * 1.04f}, {bx - bw + 0.004f, mattTop + 0.022f, bz + bd * 1.04f}, mahogany, 0.6f, 1.0f, 0.76f, 0.94f, false, inB);
                mb.addBox({bx - bw - 0.009f, mattTop + 0.020f, bz - bd * 1.06f}, {bx - bw + 0.006f, mattTop + 0.024f, bz + bd * 1.06f}, goldBright, 0.1f, 1.0f, 0.90f, 1.00f, true, inB);
                mb.addBox({bx - bw * 0.30f, mattBot + 0.003f, bz - bd * 0.98f}, {bx + bw * 0.97f, mattTop + 0.0025f, bz + bd * 0.98f}, duvetCol, 1.0f, 1.0f, 0.84f, 0.98f, false, inB);
                mb.addBox({bx + bw * 0.50f, mattTop + 0.002f, bz - bd * 0.99f}, {bx + bw * 0.78f, mattTop + 0.0035f, bz + bd * 0.99f}, goldTrim, 0.3f, 1.0f, 0.88f, 1.00f, false, inB);
                for (float ps : {-0.45f, 0.45f}) {
                    mb.addEllipsoid({bx - bw * 0.66f, mattTop + 0.004f, bz + ps * bd}, {bw * 0.22f, 0.0045f, bd * 0.36f}, 6, 8, sheetWhite, 0.0f, 1u, 0.92f, 1.00f, inB);
                }
                for (float ns : {-1.0f, 1.0f}) {
                    float nx = bx - bw * 0.72f;
                    float nz = bz + ns * (bd + 0.022f);
                    mb.addBox({nx - 0.014f, bedBaseY, nz - 0.016f}, {nx + 0.014f, bedBaseY + 0.014f, nz + 0.016f}, mahogany, 0.4f, 0.4f, 0.74f, 0.90f, false, inB);
                    mb.addCylinder({nx, bedBaseY + 0.014f, nz}, {nx, bedBaseY + 0.022f, nz}, 0.003f, 0.002f, 6, goldTrim, false, false, 0.88f, 0.98f, 1.0f, inB, inB);
                    mb.addEllipsoid({nx, bedBaseY + 0.025f, nz}, {0.008f, 0.0055f, 0.010f}, 6, 8, glowWarm, 0.0f, 1u, 1.00f, 1.00f, inB);
                }
            }
        };

        // Place 4 Furnished Luxury Hotel Suites on Floor 2 (wide open central hallway so player walks effortlessly between all 4 rooms!)
        addHotelBed(-0.28f, -0.34f, false, duvetBurgundy);  // Suite 201 (NW Royal Crimson Suite)
        addHotelBed( 0.08f, -0.34f, false, duvetRoyalBlue); // Suite 202 (North Royal Blue Suite)
        addHotelBed(-0.34f,  0.24f, true,  duvetEmerald);   // Suite 203 (SW Emerald Suite)
        addHotelBed( 0.10f,  0.26f, false, duvetGold);      // Suite 204 (South Gold Penthouse Suite)

        // Partial decorative suite partition walls (with wide walk-in archways so you NEVER get stuck!)
        mb.addBox({-0.105f, f2Y, iz0}, {-0.095f, cy2, -0.15f}, creamMarble * 0.95f, 1.5f, 1.0f, 0.80f, 0.96f, false, inB);
        mb.addBox({-0.460f, f2Y, -0.04f}, {-0.26f, cy2, -0.028f}, creamMarble * 0.95f, 1.5f, 1.0f, 0.80f, 0.96f, false, inB);
        mb.addBox({-0.085f, f2Y,  0.14f}, {-0.075f, cy2,  iz1}, creamMarble * 0.95f, 1.5f, 1.0f, 0.80f, 0.96f, false, inB);

        // Warm glowing ceiling chandeliers lighting the 2nd-floor suite gallery & staircase!
        for (float ch2X : {-0.26f, 0.08f, 0.36f}) {
            mb.addCylinder({ch2X, cy2 - 0.006f, 0.0f}, {ch2X, cy2, 0.0f}, 0.068f, 0.074f, 12, goldTrim, true, false, 0.88f, 0.98f, 1.0f, inB, inB);
            mb.addCylinder({ch2X, cy2 - 0.014f, 0.0f}, {ch2X, cy2 - 0.005f, 0.0f}, 0.054f, 0.062f, 12, glowWarm, true, false, 1.00f, 1.00f, 1.0f, inB, inB);
        }
    }

    // Patterned gold Art-Deco geometric casino floor inlay borders + interior crimson red-carpet runner!
    mb.addBox({-0.150f, fy, -0.22f}, { 0.150f, fy + 0.002f, iz1}, carpetRed, 1.0f, 2.0f, 0.88f, 0.98f, false, inB);
    mb.addBox({-0.165f, fy, -0.22f}, {-0.150f, fy + 0.002f, iz1}, goldTrim,  0.2f, 2.0f, 0.90f, 1.00f, false, inB);
    mb.addBox({ 0.150f, fy, -0.22f}, { 0.165f, fy + 0.002f, iz1}, goldTrim,  0.2f, 2.0f, 0.90f, 1.00f, false, inB);
    // Gold perimeter floor border framing the left & right gaming bays (completely flat, 0.0018m high!)
    mb.addBox({ix0 + 0.03f, fy, iz0 + 0.03f}, {ix1 - 0.03f, fy + 0.0018f, iz0 + 0.048f}, goldTrim, 3.0f, 0.2f, 0.88f, 0.98f, false, inB);
    mb.addBox({ix0 + 0.03f, fy, iz0 + 0.048f}, {ix0 + 0.048f, fy + 0.0018f, iz1 - 0.03f}, goldTrim, 0.2f, 3.0f, 0.88f, 0.98f, false, inB);
    mb.addBox({ix1 - 0.048f, fy, iz0 + 0.048f}, {ix1 - 0.03f, fy + 0.0018f, iz1 - 0.03f}, goldTrim, 0.2f, 3.0f, 0.88f, 0.98f, false, inB);

    // Cream marble interior perimeter walls spanning BOTH floors (open front doorway [-0.17, +0.17] on Ground Floor, sealed above!)
    mb.addBox({ix0 - wt, fy, iz0 - wt}, {ix1 + wt, cy2, iz0}, creamMarble, 3.5f, 2.0f, 0.78f, 0.96f, false, inB);
    mb.addBox({ix0 - wt, fy, iz0}, {ix0, cy2, iz1}, creamMarble * 0.97f, 3.5f, 2.0f, 0.78f, 0.96f, false, inB);
    mb.addBox({ix1, fy, iz0}, {ix1 + wt, cy2, iz1}, creamMarble * 0.97f, 3.5f, 2.0f, 0.78f, 0.96f, false, inB);
    mb.addBox({ix0 - wt, fy, iz1}, {-0.170f, cy2, iz1 + wt}, creamMarble * 0.95f, 1.2f, 2.0f, 0.78f, 0.96f, false, inB);
    mb.addBox({ 0.170f, fy, iz1}, {ix1 + wt, cy2, iz1 + wt}, creamMarble * 0.95f, 1.2f, 2.0f, 0.78f, 0.96f, false, inB);
    // Upper front wall transom enclosing the 2nd-floor suite facade cleanly above the ground entrance doorway
    mb.addBox({-0.170f, f2Bot, iz1}, {0.170f, cy2, iz1 + wt}, creamMarble * 0.95f, 1.2f, 1.0f, 0.78f, 0.96f, false, inB);

    // Interior mahogany lower wainscoting panels, brushed-gold chair rail & upper gold crown molding!
    const float waisH = fy + 0.042f;
    const float railH = waisH + 0.006f;
    const float pT = 0.008f;
    // Back wall wainscoting + rail + crown
    mb.addBox({ix0, fy, iz0}, {ix1, waisH, iz0 + pT}, mahogany, 3.5f, 0.5f, 0.74f, 0.90f, false, inB);
    mb.addBox({ix0, waisH, iz0}, {ix1, railH, iz0 + pT + 0.004f}, goldTrim, 3.5f, 0.1f, 0.86f, 0.98f, true, inB);
    mb.addBox({ix0, cy - 0.008f, iz0}, {ix1, cy, iz0 + pT + 0.004f}, goldTrim, 3.5f, 0.1f, 0.88f, 1.00f, true, inB);
    // Left & Right wall wainscoting + rail + crown + vertical Art-Deco gold wall pilasters
    for (float sx : {-1.0f, 1.0f}) {
        float wx0 = (sx < 0.0f) ? ix0 : (ix1 - pT);
        float wx1 = (sx < 0.0f) ? (ix0 + pT) : ix1;
        mb.addBox({wx0, fy, iz0 + pT}, {wx1, waisH, iz1}, mahogany, 3.5f, 0.5f, 0.74f, 0.90f, false, inB);
        mb.addBox({wx0 - (sx > 0.0f ? 0.004f : 0.0f), waisH, iz0 + pT}, {wx1 + (sx < 0.0f ? 0.004f : 0.0f), railH, iz1}, goldTrim, 3.5f, 0.1f, 0.86f, 0.98f, true, inB);
        mb.addBox({wx0 - (sx > 0.0f ? 0.004f : 0.0f), cy - 0.008f, iz0 + pT}, {wx1 + (sx < 0.0f ? 0.004f : 0.0f), cy, iz1}, goldTrim, 3.5f, 0.1f, 0.88f, 1.00f, true, inB);
        for (float pz : {-0.30f, -0.05f, 0.20f}) {
            mb.addBox({wx0 - (sx > 0.0f ? 0.008f : 0.0f), fy, pz - 0.012f},
                      {wx1 + (sx < 0.0f ? 0.008f : 0.0f), cy, pz + 0.012f}, goldTrim, 0.2f, 1.2f, 0.80f, 0.98f, false, inB);
        }
    }

    // Coffered Cream Ceiling Beams + 3 Warm Golden Chandelier Light Panels (left, center, right bays!)
    for (float bx : {-0.145f, 0.145f}) {
        mb.addBox({bx - 0.014f, cy - 0.010f, iz0}, {bx + 0.014f, cy, iz1}, warmStone, 0.3f, 3.0f, 0.84f, 0.96f, true, inB);
    }
    for (float bz : {-0.18f, 0.24f}) {
        mb.addBox({ix0, cy - 0.010f, bz - 0.014f}, {ix1, cy, bz + 0.014f}, warmStone, 3.0f, 0.3f, 0.84f, 0.96f, true, inB);
    }
    for (float chX : {-0.295f, 0.0f, 0.295f}) {
        const float chZ = 0.03f;
        // Stepped brushed-gold coffer ring, glowing warm golden chandelier diffuser & central brass finial
        mb.addCylinder({chX, cy - 0.007f, chZ}, {chX, cy, chZ}, 0.092f, 0.098f, 14, goldTrim, true, false, 0.88f, 0.98f, 1.0f, inB, inB);
        mb.addCylinder({chX, cy - 0.016f, chZ}, {chX, cy - 0.006f, chZ}, 0.074f, 0.082f, 14, glowWarm, true, false, 1.00f, 1.00f, 1.0f, inB, inB);
        mb.addCylinder({chX, cy - 0.022f, chZ}, {chX, cy - 0.015f, chZ}, 0.020f, 0.034f, 10, goldBright, true, false, 0.94f, 1.00f, 1.0f, inB, inB);
    }

    // Ornate Curved Mahogany & Brass Hotel Check-In Concierge Desk tucked along the back wall!
    // Keeps z > -0.26 across left, center, and right completely unobstructed for SlotMachines & CasinoTables!
    {
        const float deskY0 = fy;
        const float deskY1 = fy + 0.042f;
        const float topY1  = deskY1 + 0.006f;
        const float deskCZ = iz0 + 0.020f;
        constexpr int DESK_SEGS = 6;
        for (int i = 0; i < DESK_SEGS; ++i) {
            float a0 = lerpf(0.18f * PI, 0.82f * PI, float(i) / float(DESK_SEGS));
            float a1 = lerpf(0.18f * PI, 0.82f * PI, float(i + 1) / float(DESK_SEGS));
            float x0 = std::cos(a0) * 0.255f, z0 = deskCZ + std::sin(a0) * 0.125f;
            float x1 = std::cos(a1) * 0.255f, z1 = deskCZ + std::sin(a1) * 0.125f;
            float ixA = std::cos(a0) * 0.205f, izA = deskCZ + std::sin(a0) * 0.080f;
            float ixB = std::cos(a1) * 0.205f, izB = deskCZ + std::sin(a1) * 0.080f;
            Vec3 outN = normalize(Vec3(0.5f * (x0 + x1), 0.0f, 0.5f * (z0 + z1) - deskCZ));

            // Curved mahogany front panel, brass kickplate & overhanging cream marble counter top
            Vec3 kOff = outN * 0.003f;
            mb.addQuad({x1, deskY0, z1}, {x0, deskY0, z0}, {x0, deskY1, z0}, {x1, deskY1, z1},
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, mahogany, 0.76f, 0.76f, 0.94f, 0.94f, outN, inB);
            mb.addQuad(Vec3{x1, deskY0, z1} + kOff, Vec3{x0, deskY0, z0} + kOff,
                       Vec3{x0, deskY0 + 0.008f, z0} + kOff, Vec3{x1, deskY0 + 0.008f, z1} + kOff,
                       {0, 0}, {1, 0}, {1, 0.2f}, {0, 0.2f}, goldTrim, 0.82f, 0.82f, 0.96f, 0.96f, outN, inB);
            // Vertical fluted brass accent pilaster ribs between segments (symmetric on both ends!)
            mb.addCylinder({x0, deskY0, z0}, {x0, deskY1, z0}, 0.0055f, 0.0055f, 6, goldBright, false, false, 0.86f, 0.98f, 1.0f, inB, inB);
            if (i == DESK_SEGS - 1) {
                mb.addCylinder({x1, deskY0, z1}, {x1, deskY1, z1}, 0.0055f, 0.0055f, 6, goldBright, false, false, 0.86f, 0.98f, 1.0f, inB, inB);
            }
            // Cream marble counter slab top & front lip
            float tx0 = std::cos(a0) * 0.268f, tz0 = deskCZ + std::sin(a0) * 0.136f;
            float tx1 = std::cos(a1) * 0.268f, tz1 = deskCZ + std::sin(a1) * 0.136f;
            mb.addQuad({tx1, deskY1, tz1}, {tx0, deskY1, tz0}, {tx0, topY1, tz0}, {tx1, topY1, tz1},
                       {0, 0}, {1, 0}, {1, 0.2f}, {0, 0.2f}, creamMarble, 0.88f, 0.88f, 1.00f, 1.00f, outN, inB);
            mb.addQuad({ixB, topY1, izB}, {ixA, topY1, izA}, {tx0, topY1, tz0}, {tx1, topY1, tz1},
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, creamMarble, 0.92f, 0.92f, 1.00f, 1.00f, {0, 1, 0}, inB);
            // Inner dark mahogany back wall of desk
            mb.addQuad({ixA, deskY0, izA}, {ixB, deskY0, izB}, {ixB, topY1, izB}, {ixA, topY1, izA},
                       {0, 0}, {1, 0}, {1, 1}, {0, 1}, mahogany * 0.82f, 0.72f, 0.72f, 0.88f, 0.88f, -outN, inB);
        }
        // Twin warm brass hotel check-in desk lamps perched on concierge counter
        for (float lx : {-0.14f, 0.14f}) {
            mb.addCylinder({lx, topY1, deskCZ + 0.105f}, {lx, topY1 + 0.016f, deskCZ + 0.105f}, 0.008f, 0.004f, 8, goldTrim, false, false, 0.86f, 0.98f, 1.0f, inB, inB);
            mb.addEllipsoid({lx, topY1 + 0.020f, deskCZ + 0.105f}, {0.016f, 0.009f, 0.012f}, 6, 8, glowWarm, 0.0f, 1u, 1.0f, 1.0f, inB);
        }
        // Ornate Art-Deco gold sunburst & mahogany hotel key-rack backdrop on back wall
        mb.addBox({-0.21f, waisH, iz0 + 0.006f}, {0.21f, cy - 0.018f, iz0 + 0.018f}, mahogany * 0.88f, 1.5f, 0.8f, 0.78f, 0.94f, false, inB);
        mb.addBox({-0.22f, cy - 0.022f, iz0 + 0.006f}, {0.22f, cy - 0.012f, iz0 + 0.024f}, goldBright, 1.5f, 0.15f, 0.92f, 1.00f, true, inB);
        mb.addEllipsoid({0.0f, fy + 0.095f, iz0 + 0.020f}, {0.048f, 0.024f, 0.007f}, 6, 10, goldBright, 0.0f, 1u, 0.94f, 1.0f, inB);
    }

    // ---- 3. Luxury Upper Hotel Tower (y in [0.236, 1.00], Tiered Art-Deco Setback Silhouette!) ----
    // Podium transition belt cornice (y = 0.236..0.254)
    mb.addBox({-0.508f, 0.236f, -0.508f}, {0.508f, 0.246f, 0.502f}, warmStone, 4.0f, 0.2f, 0.84f, 0.98f, true, trim);
    mb.addBox({-0.514f, 0.246f, -0.514f}, {0.514f, 0.254f, 0.508f}, goldTrim,  4.0f, 0.15f, 0.90f, 1.00f, true, trim);

    // Tier 1: Lower Luxury Hotel Podium (y = 0.254..0.516, illuminated windows via addArchitecturalBox!)
    mb.addArchitecturalBox({-0.460f, 0.254f, -0.460f}, {0.460f, 0.516f, 0.460f}, creamMarble, 4.0f, 4.0f, 3.2f, 0.78f, 0.96f);
    // Horizontal golden Art-Deco spandrel band mid-podium + vertical gold pilasters on corners & bay dividers
    mb.addBox({-0.474f, 0.376f, -0.474f}, {0.474f, 0.390f, 0.474f}, goldTrim, 4.0f, 0.15f, 0.88f, 0.98f, true, trim);
    for (float px : {-0.462f, -0.155f, 0.155f, 0.462f}) {
        mb.addBox({px - 0.022f, 0.254f,  0.448f}, {px + 0.022f, 0.518f,  0.482f}, goldTrim, 0.25f, 3.0f, 0.80f, 0.98f, false, trim);
        mb.addBox({px - 0.022f, 0.254f, -0.482f}, {px + 0.022f, 0.518f, -0.448f}, goldTrim, 0.25f, 3.0f, 0.80f, 0.98f, false, trim);
    }
    for (float pz : {-0.155f, 0.155f}) {
        mb.addBox({-0.482f, 0.254f, pz - 0.022f}, {-0.448f, 0.518f, pz + 0.022f}, goldTrim, 0.25f, 3.0f, 0.80f, 0.98f, false, trim);
        mb.addBox({ 0.448f, 0.254f, pz - 0.022f}, { 0.482f, 0.518f, pz + 0.022f}, goldTrim, 0.25f, 3.0f, 0.80f, 0.98f, false, trim);
    }
    // Tier 1 Setback Parapet Cornice + 4 Corner Art-Deco Gold Pylons (y = 0.516..0.548)
    mb.addBox({-0.486f, 0.516f, -0.486f}, {0.486f, 0.532f, 0.486f}, warmStone, 3.0f, 0.2f, 0.88f, 1.00f, true, trim);
    mb.addBox({-0.492f, 0.532f, -0.492f}, {0.492f, 0.540f, 0.492f}, goldBright, 3.0f, 0.12f, 0.92f, 1.00f, true, trim);
    for (float sx : {-0.445f, 0.445f}) {
        for (float sz : {-0.445f, 0.445f}) {
            mb.addFrustum(sx, sz, 0.540f, 0.576f, 0.036f, 0.036f, 0.018f, 0.018f, goldTrim, 0.3f, 0.5f, 0.90f, 1.00f, true, false, trim);
        }
    }

    // Tier 2: Mid Luxury Suites (y = 0.540..0.816, inset slightly with gold pilasters & illuminated windows!)
    mb.addArchitecturalBox({-0.375f, 0.540f, -0.375f}, {0.375f, 0.816f, 0.375f}, creamMarble, 3.0f, 3.0f, 3.0f, 0.84f, 0.98f);
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.0f, 1.0f}) {
            mb.addBox({sx * 0.378f - 0.024f, 0.540f, sz * 0.378f - 0.024f},
                      {sx * 0.378f + 0.024f, 0.822f, sz * 0.378f + 0.024f}, goldTrim, 0.25f, 2.5f, 0.84f, 1.00f, false, trim);
        }
        // Centerline fluted gold Art-Deco vertical spine ribs on all 4 sides
        mb.addBox({-0.020f, 0.540f, sx * 0.378f - 0.018f}, {0.020f, 0.824f, sx * 0.378f + 0.018f}, goldBright, 0.2f, 2.5f, 0.88f, 1.00f, false, trim);
        mb.addBox({sx * 0.378f - 0.018f, 0.540f, -0.020f}, {sx * 0.378f + 0.018f, 0.824f, 0.020f}, goldBright, 0.2f, 2.5f, 0.88f, 1.00f, false, trim);
    }
    // Tier 2 Setback Cornice (y = 0.816..0.834)
    mb.addBox({-0.402f, 0.816f, -0.402f}, {0.402f, 0.830f, 0.402f}, warmStone,  2.5f, 0.2f, 0.90f, 1.00f, true, trim);
    mb.addBox({-0.408f, 0.830f, -0.408f}, {0.408f, 0.836f, 0.408f}, goldBright, 2.5f, 0.1f, 0.94f, 1.00f, true, trim);

    // Tier 3: Penthouse Crown (y = 0.836..0.940) with Golden Art-Deco Fin Parapet & Crown Glow Strips!
    mb.addArchitecturalBox({-0.275f, 0.836f, -0.275f}, {0.275f, 0.920f, 0.275f}, creamMarble * 1.02f, 2.0f, 2.0f, 1.0f, 0.88f, 1.00f);
    // Illuminated warm gold Art-Deco frieze collar around penthouse top
    mb.addBox({-0.282f, 0.902f, -0.282f}, {0.282f, 0.920f, 0.282f}, glowWarm, 2.0f, 0.2f, 1.00f, 1.00f, false, trim);
    // Golden Art-Deco vertical parapet fins encircling all 4 sides of the penthouse crown!
    const float finCoords[5] = {-0.260f, -0.130f, 0.0f, 0.130f, 0.260f};
    for (int i = 0; i < 5; ++i) {
        float c = finCoords[i];
        float finTop = (i == 2) ? 0.946f : ((i == 1 || i == 3) ? 0.938f : 0.932f);
        mb.addBox({c - 0.015f, 0.836f,  0.268f}, {c + 0.015f, finTop,  0.302f}, goldBright, 0.2f, 1.0f, 0.90f, 1.00f, true, trim);
        mb.addBox({c - 0.015f, 0.836f, -0.302f}, {c + 0.015f, finTop, -0.268f}, goldBright, 0.2f, 1.0f, 0.90f, 1.00f, true, trim);
        mb.addBox({ 0.268f, 0.836f, c - 0.015f}, { 0.302f, finTop, c + 0.015f}, goldBright, 0.2f, 1.0f, 0.90f, 1.00f, true, trim);
        mb.addBox({-0.302f, 0.836f, c - 0.015f}, {-0.268f, finTop, c + 0.015f}, goldBright, 0.2f, 1.0f, 0.90f, 1.00f, true, trim);
    }
    // Stepped Art-Deco ziggurat crown cap (y = 0.920..0.944)
    mb.addFrustum(0.0f, 0.0f, 0.920f, 0.944f, 0.265f, 0.265f, 0.155f, 0.155f, goldTrim, 2.0f, 0.5f, 0.92f, 1.00f, true, false, trim);

    // Tier 4: Sleek Illuminated Rooftop Spire (y = 0.944..1.000)
    mb.addFrustum(0.0f, 0.0f, 0.944f, 0.968f, 0.115f, 0.115f, 0.055f, 0.055f, glowWarm, 1.0f, 0.5f, 1.00f, 1.00f, true, false, trim);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.088f - 0.010f, 0.940f, -0.010f}, {sx * 0.088f + 0.010f, 0.970f, 0.010f}, goldBright, 0.15f, 0.4f, 0.94f, 1.00f, false, trim);
        mb.addBox({-0.010f, 0.940f, sx * 0.088f - 0.010f}, {0.010f, 0.970f, sx * 0.088f + 0.010f}, goldBright, 0.15f, 0.4f, 0.94f, 1.00f, false, trim);
    }
    mb.addCylinder({0.0f, 0.968f, 0.0f}, {0.0f, 0.996f, 0.0f}, 0.028f, 0.006f, 12, goldBright, false, true, 0.96f, 1.00f, 1.0f, trim, trim);
    mb.addEllipsoid({0.0f, 0.994f, 0.0f}, {0.012f, 0.008f, 0.012f}, 6, 8, glowWarm, 0.0f, 1u, 1.00f, 1.00f, trim);
    return std::move(mb.data);
}

// 2. SlotMachine (Real-world meters: ~0.92m wide, 1.95m tall, 0.78m deep, facing +Z, indoorBone!):
//    Vintage-modern Vegas luxury slot cabinet: crimson/black lacquer, brushed gold trim,
//    recessed 3-reel glass display with 3 colorful reel drums, slanted chrome button deck,
//    coin payout tray, side chrome pull-lever arm with crimson ball knob & arched jackpot crown!
MeshData buildSlotMachine() {
    MeshBuilder mb;
    const Vec3 lacquerBlack{0.10f, 0.10f, 0.12f};
    const Vec3 crimsonBody{0.62f, 0.07f, 0.10f};
    const Vec3 goldTrim{0.92f, 0.74f, 0.24f};
    const Vec3 chrome{0.86f, 0.89f, 0.93f};
    const Vec3 reelIvory{0.98f, 0.97f, 0.94f};
    const Vec3 redSeven{0.94f, 0.10f, 0.12f};
    const Vec3 emeraldBtn{0.16f, 0.82f, 0.30f};
    const Vec3 amberGlow{1.00f, 0.88f, 0.38f};
    const Vec3 blueBtn{0.18f, 0.56f, 0.94f};
    const Vec4 inB = indoorBone();

    // 1. Lower Base Pedestal & Kickplate (y = 0.00..0.74m)
    mb.addBox({-0.43f, 0.00f, -0.35f}, {0.43f, 0.09f, 0.34f}, lacquerBlack, 1.0f, 0.3f, 0.68f, 0.86f, false, inB);
    mb.addBox({-0.44f, 0.08f, -0.36f}, {0.44f, 0.11f, 0.35f}, goldTrim,     1.0f, 0.1f, 0.82f, 0.96f, true, inB);
    mb.addBox({-0.41f, 0.11f, -0.34f}, {0.41f, 0.74f, 0.30f}, crimsonBody,  1.2f, 1.2f, 0.74f, 0.96f, false, inB);
    // Glossy black belly-glass front panel with golden Vegas chevron inlay
    mb.addBox({-0.33f, 0.37f, 0.295f}, {0.33f, 0.66f, 0.315f}, lacquerBlack * 1.15f, 0.8f, 0.6f, 0.80f, 0.96f, false, inB);
    mb.addBox({-0.345f, 0.36f, 0.302f}, {0.345f, 0.38f, 0.320f}, goldTrim, 0.8f, 0.1f, 0.88f, 1.00f, false, inB);
    mb.addBox({-0.345f, 0.65f, 0.302f}, {0.345f, 0.67f, 0.320f}, goldTrim, 0.8f, 0.1f, 0.88f, 1.00f, false, inB);
    mb.addBox({-0.22f, 0.48f, 0.312f}, {0.22f, 0.55f, 0.324f}, amberGlow,  0.6f, 0.2f, 0.96f, 1.00f, false, inB);

    // 2. Chrome Coin Payout Tray at Bottom Front (y = 0.13..0.32, z = 0.28..0.41)
    mb.addBox({-0.32f, 0.13f, 0.28f}, { 0.32f, 0.18f, 0.41f}, chrome,       0.8f, 0.2f, 0.80f, 0.96f, true, inB);
    mb.addBox({-0.32f, 0.18f, 0.38f}, { 0.32f, 0.26f, 0.41f}, chrome * 0.95f, 0.8f, 0.2f, 0.84f, 0.98f, false, inB);
    mb.addBox({-0.32f, 0.18f, 0.28f}, {-0.29f, 0.26f, 0.41f}, chrome * 0.90f, 0.2f, 0.2f, 0.80f, 0.96f, false, inB);
    mb.addBox({ 0.29f, 0.18f, 0.28f}, { 0.32f, 0.26f, 0.41f}, chrome * 0.90f, 0.2f, 0.2f, 0.80f, 0.96f, false, inB);
    mb.addBox({-0.14f, 0.24f, 0.29f}, { 0.14f, 0.31f, 0.31f}, lacquerBlack, 0.4f, 0.2f, 0.60f, 0.78f, false, inB);
    // Gleaming gold coins resting inside the chrome payout hopper
    for (int c = 0; c < 4; ++c) {
        float cx = lerpf(-0.15f, 0.15f, float(c) / 3.0f);
        mb.addCylinder({cx, 0.180f, 0.34f}, {cx, 0.194f, 0.34f}, 0.026f, 0.026f, 8, goldTrim * 1.06f, false, true, 0.90f, 1.00f, 1.0f, inB, inB);
    }

    // 3. Slanted Chrome Button Deck & Padded Black Bolster Wrist-Rest (y = 0.72..0.90, z = 0.22..0.45)
    mb.addBox({-0.42f, 0.72f, 0.20f}, {0.42f, 0.80f, 0.42f}, lacquerBlack, 1.0f, 0.3f, 0.76f, 0.94f, true, inB);
    // Slanted brushed chrome deck face sloping gently toward player (+Z)
    mb.addQuad({-0.40f, 0.80f, 0.41f}, {0.40f, 0.80f, 0.41f}, {0.40f, 0.88f, 0.22f}, {-0.40f, 0.88f, 0.22f},
               {0, 0}, {1, 0}, {1, 0.5f}, {0, 0.5f}, chrome, 0.88f, 0.88f, 0.98f, 0.98f, normalize(Vec3(0.0f, 1.0f, 0.42f)), inB);
    // Cylindrical black padded wrist bolster along front lip of button deck
    mb.addCylinder({-0.42f, 0.79f, 0.425f}, {0.42f, 0.79f, 0.425f}, 0.036f, 0.036f, 10, lacquerBlack * 1.25f, true, true, 0.78f, 0.96f, 1.0f, inB, inB);
    // 5 Illuminated Vegas Push Buttons (LINE, BET, MAX BET, CASH OUT, SPIN)
    const Vec3 btnCols[5] = {blueBtn, amberGlow, redSeven, reelIvory, emeraldBtn};
    for (int b = 0; b < 5; ++b) {
        float bx = lerpf(-0.28f, 0.28f, float(b) / 4.0f);
        float bw = (b == 4) ? 0.052f : 0.042f;
        mb.addBox({bx - bw, 0.825f, 0.305f}, {bx + bw, 0.862f, 0.365f}, btnCols[b], 0.2f, 0.2f, 0.94f, 1.00f, false, inB);
    }

    // 4. Main Upper Cabinet Housing + Brushed Gold Side Trim Rails (y = 0.74..1.58m)
    mb.addBox({-0.41f, 0.74f, -0.34f}, {0.41f, 1.58f, 0.24f}, lacquerBlack, 1.2f, 1.4f, 0.78f, 0.96f, false, inB);
    // Vertical brushed gold side trim rails framing the entire cabinet from pedestal to crown!
    for (float sx : {-1.0f, 1.0f}) {
        float tx0 = (sx < 0.0f) ? -0.460f :  0.410f;
        float tx1 = (sx < 0.0f) ? -0.410f :  0.460f;
        mb.addBox({tx0, 0.11f, -0.35f}, {tx1, 1.59f, 0.31f}, goldTrim, 0.25f, 2.5f, 0.82f, 0.98f, true, inB);
        mb.addBox({tx0 + (sx < 0.0f ? -0.004f : 0.025f), 0.14f, 0.27f},
                  {tx1 + (sx < 0.0f ? -0.025f : 0.004f), 1.56f, 0.325f}, chrome, 0.15f, 2.0f, 0.88f, 1.00f, false, inB);
    }

    // Recessed Bright 3-Reel Glass Display Window (x in [-0.34, +0.34], y in [0.98, 1.42])
    mb.addBox({-0.36f, 0.96f, 0.22f}, {0.36f, 1.44f, 0.28f}, goldTrim,     1.0f, 0.8f, 0.86f, 1.00f, true, inB);
    mb.addBox({-0.33f, 0.99f, 0.21f}, {0.33f, 1.41f, 0.29f}, lacquerBlack, 0.8f, 0.8f, 0.74f, 0.90f, false, inB);

    // 3 Sculpted Horizontal Cylindrical Reel Drums with Bold Colorful 7 / BAR / Gold Symbol Bands!
    const float reelXs[3] = {-0.205f, 0.0f, 0.205f};
    const Vec3 symCols[3] = {redSeven, goldTrim * 1.05f, redSeven};
    for (int r = 0; r < 3; ++r) {
        float rx = reelXs[r];
        // Ivory cylindrical drum axis along X
        mb.addCylinder({rx - 0.082f, 1.20f, 0.195f}, {rx + 0.082f, 1.20f, 0.195f}, 0.138f, 0.138f, 16, reelIvory, true, true, 0.92f, 1.00f, 1.0f, inB, inB);
        // Center lucky symbol plaque ("7" / gold BAR) on front face of drum
        mb.addBox({rx - 0.056f, 1.155f, 0.325f}, {rx + 0.056f, 1.245f, 0.342f}, symCols[r], 0.3f, 0.3f, 0.96f, 1.00f, false, inB);
        // Upper & lower colorful reel stripes (gold BAR above, emerald/crimson cherry below)
        mb.addBox({rx - 0.054f, 1.285f, 0.286f}, {rx + 0.054f, 1.335f, 0.308f}, amberGlow,  0.3f, 0.2f, 0.94f, 1.00f, false, inB);
        mb.addBox({rx - 0.054f, 1.065f, 0.286f}, {rx + 0.054f, 1.115f, 0.308f}, emeraldBtn, 0.3f, 0.2f, 0.94f, 1.00f, false, inB);
    }
    // Thin chrome divider mullions between the 3 reels + crisp glowing crimson payline bar!
    for (float mx : {-0.102f, 0.102f}) {
        mb.addBox({mx - 0.008f, 0.99f, 0.24f}, {mx + 0.008f, 1.41f, 0.345f}, chrome, 0.1f, 0.8f, 0.86f, 0.98f, false, inB);
    }
    mb.addBox({-0.33f, 1.195f, 0.342f}, {0.33f, 1.208f, 0.352f}, redSeven, 1.0f, 0.1f, 1.00f, 1.00f, false, inB);

    // Upper illuminated jackpot paytable header bar (y = 1.44..1.58)
    mb.addBox({-0.35f, 1.45f, 0.23f}, {0.35f, 1.56f, 0.285f}, crimsonBody * 1.15f, 1.0f, 0.3f, 0.90f, 1.00f, false, inB);
    mb.addBox({-0.28f, 1.48f, 0.280f}, {0.28f, 1.53f, 0.294f}, amberGlow, 0.8f, 0.2f, 1.00f, 1.00f, false, inB);

    // 5. Classic Side Chrome Pull-Lever Arm with Glossy Crimson Ball Knob (+X side!)
    mb.addCylinder({0.455f, 1.02f, 0.04f}, {0.545f, 1.02f, 0.04f}, 0.058f, 0.044f, 12, chrome, false, true, 0.84f, 0.98f, 1.0f, inB, inB);
    mb.addCylinder({0.530f, 1.02f, 0.04f}, {0.568f, 1.22f, 0.10f}, 0.020f, 0.017f, 10, chrome, true, true, 0.88f, 1.00f, 1.0f, inB, inB);
    mb.addCylinder({0.568f, 1.22f, 0.10f}, {0.568f, 1.48f, 0.12f}, 0.017f, 0.014f, 10, chrome, true, true, 0.90f, 1.00f, 1.0f, inB, inB);
    mb.addEllipsoid({0.568f, 1.52f, 0.12f}, {0.056f, 0.056f, 0.056f}, 8, 12, redSeven, 0.0f, 1u, 0.86f, 1.00f, inB);

    // 6. Illuminated Arched Gold & Red Jackpot Crown Topper (y = 1.58..1.95m!)
    mb.addBox({-0.44f, 1.58f, -0.34f}, {0.44f, 1.63f, 0.29f}, goldTrim, 1.2f, 0.2f, 0.88f, 1.00f, true, inB);
    constexpr int ARCH_SEGS = 12;
    const float archY = 1.63f, rOut = 0.30f, rIn = 0.24f, zFront = 0.22f, zBack = -0.10f;
    for (int i = 0; i < ARCH_SEGS; ++i) {
        float a0 = PI * float(i) / float(ARCH_SEGS);
        float a1 = PI * float(i + 1) / float(ARCH_SEGS);
        float ox0 = -std::cos(a0) * rOut, oy0 = archY + std::sin(a0) * rOut;
        float ox1 = -std::cos(a1) * rOut, oy1 = archY + std::sin(a1) * rOut;
        float ix0 = -std::cos(a0) * rIn,  iy0 = archY + std::sin(a0) * rIn;
        float ix1 = -std::cos(a1) * rIn,  iy1 = archY + std::sin(a1) * rIn;
        Vec3 rimN = normalize(Vec3(-(std::cos(a0) + std::cos(a1)), std::sin(a0) + std::sin(a1), 0.0f));
        // Illuminated warm golden inner arch medallion + crimson/gold outer rim + curved top bevel!
        mb.addTri({0.0f, archY, zFront}, {ix0, iy0, zFront}, {ix1, iy1, zFront}, {0.5f, 0}, {0, 1}, {1, 1}, amberGlow, 1.0f, 1.0f, 1.0f, {0, 0, 1}, inB);
        mb.addQuad({ix0, iy0, zFront}, {ox0, oy0, zFront}, {ox1, oy1, zFront}, {ix1, iy1, zFront},
                   {0, 0}, {1, 0}, {1, 1}, {0, 1}, crimsonBody * 1.2f, 0.94f, 0.94f, 0.98f, 0.98f, {0, 0, 1}, inB);
        mb.addTri({0.0f, archY, zBack}, {ox1, oy1, zBack}, {ox0, oy0, zBack}, {0.5f, 0}, {1, 1}, {0, 1}, lacquerBlack, 0.80f, 0.86f, 0.86f, {0, 0, -1}, inB);
        mb.addQuad({ox0, oy0, zFront}, {ox1, oy1, zFront}, {ox1, oy1, zBack}, {ox0, oy0, zBack},
                   {0, 0}, {0.3f, 0}, {0.3f, 0.5f}, {0, 0.5f}, goldTrim, 0.92f, 0.96f, 0.92f, 0.88f, rimN, inB);
    }
    // Glowing jackpot candle topper cap on apex (peaking cleanly at y = 1.96m)
    mb.addCylinder({0.0f, 1.91f, 0.06f}, {0.0f, 1.965f, 0.06f}, 0.042f, 0.036f, 10, amberGlow, false, true, 0.98f, 1.00f, 1.0f, inB, inB);
    return std::move(mb.data);
}

// 3. CasinoTable (Real-world meters: ~2.6m wide, 0.96m tall, 1.55m deep, facing +Z, indoorBone!):
//    Classic curved semi-oval Vegas gaming table: rich mahogany pedestal legs & padded leather
//    rail armrest, recessed smooth gaming felt (neutral bright white/pale-mint tinted by
//    albedoTint for Blackjack emerald or Roulette crimson/emerald!), dealer chip tray with
//    stacked colorful chips, brass accent trim & 3 matching barstools around player side!
MeshData buildCasinoTable() {
    MeshBuilder mb;
    const Vec3 mahogany{0.34f, 0.18f, 0.12f};
    const Vec3 mahoganyDark{0.24f, 0.13f, 0.09f};
    const Vec3 leatherRail{0.18f, 0.15f, 0.14f};
    const Vec3 feltNeutral{0.97f, 0.99f, 0.97f};  // Tinted cleanly by instance albedoTint (emerald / crimson)!
    const Vec3 feltLine{0.82f, 0.86f, 0.82f};
    const Vec3 brassTrim{0.94f, 0.78f, 0.34f};
    const Vec3 trayEbony{0.12f, 0.10f, 0.10f};
    const Vec4 inB = indoorBone();

    // Semi-oval D-shaped contour: flat dealer back at z = -0.60, curved player front out to z = +0.58 (x in [-1.28, +1.28])
    constexpr int ARC_SEGS = 18;
    const float backZ   = -0.60f;
    const float outRX   =  1.28f, outRZ = 1.18f;
    const float inRX    =  1.11f, inRZ  = 1.01f;
    const float feltY   =  0.845f;
    const float railTop =  0.955f;
    const float apronY0 =  0.710f;

    auto arcPt = [&](float rx, float rz, int i) {
        float a = PI * float(i) / float(ARC_SEGS);
        return Vec2{std::cos(a) * rx, backZ + std::sin(a) * rz};
    };

    // 1. Recessed Smooth Neutral Gaming Felt Tabletop + Curved Betting Arc & 5 Player Betting Spots
    const Vec3 feltCenter{0.0f, feltY, backZ + 0.04f};
    for (int i = 0; i < ARC_SEGS; ++i) {
        Vec2 p0 = arcPt(inRX, inRZ, i);
        Vec2 p1 = arcPt(inRX, inRZ, i + 1);
        mb.addTri(feltCenter, {p0.x, feltY, p0.y}, {p1.x, feltY, p1.y},
                  {0.5f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, feltNeutral, 0.96f, 0.90f, 0.90f, {0, 1, 0}, inB);

        // Crisp subtle curved betting-arc stripe inset along player curve
        Vec2 bIn0  = arcPt(inRX * 0.68f, inRZ * 0.68f, i);
        Vec2 bIn1  = arcPt(inRX * 0.68f, inRZ * 0.68f, i + 1);
        Vec2 bOut0 = arcPt(inRX * 0.72f, inRZ * 0.72f, i);
        Vec2 bOut1 = arcPt(inRX * 0.72f, inRZ * 0.72f, i + 1);
        mb.addQuad({bIn0.x, feltY + 0.002f, bIn0.y}, {bOut0.x, feltY + 0.002f, bOut0.y},
                   {bOut1.x, feltY + 0.002f, bOut1.y}, {bIn1.x, feltY + 0.002f, bIn1.y},
                   {0, 0}, {1, 0}, {1, 1}, {0, 1}, feltLine, 0.96f, 0.96f, 0.96f, 0.96f, {0, 1, 0}, inB);
    }
    // 5 Player betting circle medallions along the semi-oval felt
    for (int s = 0; s < 5; ++s) {
        float a = lerpf(0.18f * PI, 0.82f * PI, float(s) / 4.0f);
        float bx = std::cos(a) * (inRX * 0.82f);
        float bz = backZ + std::sin(a) * (inRZ * 0.82f);
        mb.addCylinder({bx, feltY, bz}, {bx, feltY + 0.003f, bz}, 0.085f, 0.085f, 12, brassTrim * 0.96f, false, true, 0.94f, 1.00f, 1.0f, inB, inB);
    }

    // 2. Sculpted Padded Leather Rail Armrest + Brass Outer Rim Trim + Mahogany Under-Apron!
    for (int i = 0; i < ARC_SEGS; ++i) {
        Vec2 o0 = arcPt(outRX, outRZ, i);
        Vec2 o1 = arcPt(outRX, outRZ, i + 1);
        Vec2 m0 = arcPt(0.5f * (inRX + outRX), 0.5f * (inRZ + outRZ), i);
        Vec2 m1 = arcPt(0.5f * (inRX + outRX), 0.5f * (inRZ + outRZ), i + 1);
        Vec2 n0 = arcPt(inRX, inRZ, i);
        Vec2 n1 = arcPt(inRX, inRZ, i + 1);
        Vec2 ap0 = arcPt(outRX - 0.05f, outRZ - 0.05f, i);
        Vec2 ap1 = arcPt(outRX - 0.05f, outRZ - 0.05f, i + 1);
        Vec3 outN = normalize(Vec3(0.5f * (o0.x + o1.x), 0.0f, 0.5f * (o0.y + o1.y) - backZ));

        // Rounded padded leather bolster top (outer bevel -> crown -> inner drop to felt)
        mb.addQuad({o0.x, railTop - 0.035f, o0.y}, {o1.x, railTop - 0.035f, o1.y},
                   {m1.x, railTop, m1.y}, {m0.x, railTop, m0.y},
                   {0, 0}, {1, 0}, {1, 0.5f}, {0, 0.5f}, leatherRail, 0.82f, 0.82f, 0.98f, 0.98f, normalize(outN + Vec3(0, 1.6f, 0)), inB);
        mb.addQuad({m0.x, railTop, m0.y}, {m1.x, railTop, m1.y},
                   {n1.x, feltY, n1.y}, {n0.x, feltY, n0.y},
                   {0, 0}, {1, 0}, {1, 0.5f}, {0, 0.5f}, leatherRail * 0.92f, 0.96f, 0.96f, 0.78f, 0.78f, normalize(-outN + Vec3(0, 1.1f, 0)), inB);
        // Outer leather side + gleaming brushed brass inlay band just under the rail!
        mb.addQuad({o0.x, feltY - 0.015f, o0.y}, {o1.x, feltY - 0.015f, o1.y},
                   {o1.x, railTop - 0.035f, o1.y}, {o0.x, railTop - 0.035f, o0.y},
                   {0, 0}, {1, 0}, {1, 0.4f}, {0, 0.4f}, leatherRail * 0.86f, 0.76f, 0.76f, 0.86f, 0.86f, outN, inB);
        mb.addQuad({o0.x, feltY - 0.038f, o0.y}, {o1.x, feltY - 0.038f, o1.y},
                   {o1.x, feltY - 0.015f, o1.y}, {o0.x, feltY - 0.015f, o0.y},
                   {0, 0}, {1, 0}, {1, 0.2f}, {0, 0.2f}, brassTrim, 0.84f, 0.84f, 0.98f, 0.98f, outN, inB);
        // Curved mahogany skirt apron + solid underside soffit
        mb.addQuad({ap0.x, apronY0, ap0.y}, {ap1.x, apronY0, ap1.y},
                   {ap1.x, feltY - 0.038f, ap1.y}, {ap0.x, feltY - 0.038f, ap0.y},
                   {0, 0}, {1, 0}, {1, 0.5f}, {0, 0.5f}, mahogany, 0.74f, 0.74f, 0.88f, 0.88f, outN, inB);
        mb.addTri({0.0f, apronY0, backZ + 0.04f}, {ap1.x, apronY0, ap1.y}, {ap0.x, apronY0, ap0.y},
                  {0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}, mahoganyDark, 0.65f, 0.65f, 0.65f, {0, -1, 0}, inB);
    }
    // Straight mahogany dealer-side back rail closing the D-shape at z = -0.60
    mb.addBox({-outRX, apronY0, backZ - 0.02f}, {outRX, feltY + 0.045f, backZ + 0.045f}, mahogany, 2.5f, 0.5f, 0.76f, 0.94f, true, inB);
    mb.addBox({-outRX, feltY - 0.038f, backZ - 0.026f}, {outRX, feltY - 0.014f, backZ - 0.016f}, brassTrim, 2.5f, 0.1f, 0.88f, 1.00f, false, inB);

    // 3. Twin Ornate Lathe-Turned Mahogany Pedestal Legs, Splayed Feet & Curved Brass Footrest Rail!
    for (float px : {-0.58f, 0.58f}) {
        std::vector<MeshBuilder::LathePt> pedProf = {
            {0.08f, 0.18f, mahoganyDark, 0.70f},
            {0.18f, 0.12f, mahogany,     0.78f},
            {0.34f, 0.15f, mahogany,     0.84f},
            {0.50f, 0.10f, mahogany,     0.88f},
            {0.64f, 0.14f, mahogany,     0.92f},
            {0.72f, 0.17f, mahoganyDark, 0.94f}
        };
        mb.addLathe(pedProf, 14, false, {px, 0.0f, -0.06f}, true, inB);
        // Splayed mahogany floor feet & brass claw caps
        mb.addBox({px - 0.34f, 0.00f, -0.14f}, {px + 0.34f, 0.09f, 0.02f}, mahoganyDark, 0.8f, 0.3f, 0.66f, 0.86f, false, inB);
        mb.addBox({px - 0.10f, 0.00f, -0.40f}, {px + 0.10f, 0.09f, 0.28f}, mahoganyDark, 0.3f, 0.8f, 0.66f, 0.86f, false, inB);
        mb.addBox({px - 0.355f, 0.00f, -0.145f}, {px - 0.31f, 0.065f, 0.025f}, brassTrim, 0.2f, 0.2f, 0.78f, 0.94f, false, inB);
        mb.addBox({px + 0.31f,  0.00f, -0.145f}, {px + 0.355f, 0.065f, 0.025f}, brassTrim, 0.2f, 0.2f, 0.78f, 0.94f, false, inB);
    }
    // Horizontal brass stretcher bar connecting the twin pedestals + curved brass player footrest rail!
    mb.addCylinder({-0.58f, 0.22f, -0.06f}, {0.58f, 0.22f, -0.06f}, 0.024f, 0.024f, 10, brassTrim, false, false, 0.80f, 0.96f, 1.0f, inB, inB);
    for (int i = 2; i < ARC_SEGS - 2; ++i) {
        Vec2 r0 = arcPt(outRX - 0.20f, outRZ - 0.20f, i);
        Vec2 r1 = arcPt(outRX - 0.20f, outRZ - 0.20f, i + 1);
        mb.addCylinder({r0.x, 0.18f, r0.y}, {r1.x, 0.18f, r1.y}, 0.018f, 0.018f, 8, brassTrim, true, true, 0.82f, 0.98f, 1.0f, inB, inB);
    }

    // 4. Recessed Dealer Chip Tray with Stacked Colorful Casino Chips & Dealing Shoe!
    mb.addBox({-0.38f, feltY - 0.004f, -0.52f}, {0.38f, feltY + 0.028f, -0.30f}, trayEbony, 1.0f, 0.4f, 0.76f, 0.92f, false, inB);
    mb.addBox({-0.39f, feltY + 0.020f, -0.53f}, {0.39f, feltY + 0.032f, -0.51f}, brassTrim, 1.0f, 0.1f, 0.88f, 1.00f, false, inB);
    const Vec3 chipCols[6] = {
        {0.96f, 0.96f, 0.96f}, // $1 White
        {0.92f, 0.14f, 0.16f}, // $5 Crimson
        {0.14f, 0.68f, 0.26f}, // $25 Emerald
        {0.14f, 0.14f, 0.18f}, // $100 Black
        {0.20f, 0.42f, 0.92f}, // $500 Royal Blue
        {0.96f, 0.78f, 0.18f}  // $1000 Gold
    };
    for (int c = 0; c < 6; ++c) {
        float cx = lerpf(-0.30f, 0.30f, float(c) / 5.0f);
        mb.addCylinder({cx, feltY + 0.034f, -0.49f}, {cx, feltY + 0.034f, -0.33f}, 0.028f, 0.028f, 10, chipCols[c], true, true, 0.88f, 1.00f, 1.0f, inB, inB);
    }
    // Sleek dealing shoe on dealer's side + brass drop slot
    mb.addBox({0.48f, feltY, -0.48f}, {0.62f, feltY + 0.095f, -0.24f}, trayEbony * 1.3f, 0.4f, 0.6f, 0.80f, 0.96f, false, inB);
    mb.addBox({0.50f, feltY + 0.01f, -0.24f}, {0.60f, feltY + 0.080f, -0.225f}, {0.96f, 0.95f, 0.92f}, 0.2f, 0.2f, 0.92f, 1.00f, false, inB);
    mb.addBox({-0.62f, feltY, -0.42f}, {-0.48f, feltY + 0.010f, -0.34f}, brassTrim, 0.3f, 0.2f, 0.88f, 1.00f, false, inB);

    // 5. 3 Matching Luxury Casino Barstools Tucked Around the Player Side (+Z arc)!
    struct StoolSpec { float x, z, dirX, dirZ; };
    const StoolSpec stools[3] = {
        {-0.96f, 0.36f,  0.72f, -0.69f},
        { 0.00f, 0.74f,  0.00f, -1.00f},
        { 0.96f, 0.36f, -0.72f, -0.69f}
    };
    for (const auto& st : stools) {
        // Splayed mahogany pedestal base & circular brass footrest ring
        mb.addCylinder({st.x, 0.00f, st.z}, {st.x, 0.045f, st.z}, 0.20f, 0.16f, 12, mahoganyDark, false, true, 0.68f, 0.86f, 1.0f, inB, inB);
        mb.addCylinder({st.x, 0.045f, st.z}, {st.x, 0.60f, st.z}, 0.040f, 0.032f, 10, mahogany, false, false, 0.76f, 0.94f, 1.0f, inB, inB);
        mb.addCylinder({st.x, 0.20f, st.z}, {st.x, 0.225f, st.z}, 0.175f, 0.175f, 12, brassTrim, true, true, 0.82f, 0.98f, 1.0f, inB, inB);
        // Thick cushioned leather swivel seat (y = 0.60..0.69) + mahogany rim
        mb.addCylinder({st.x, 0.59f, st.z}, {st.x, 0.615f, st.z}, 0.195f, 0.195f, 14, brassTrim, true, false, 0.84f, 0.96f, 1.0f, inB, inB);
        mb.addCylinder({st.x, 0.615f, st.z}, {st.x, 0.690f, st.z}, 0.192f, 0.184f, 14, leatherRail * 1.15f, false, true, 0.84f, 0.98f, 1.0f, inB, inB);
        // Low padded backrest facing inward toward the casino table!
        Vec3 bkCenter{st.x - st.dirX * 0.165f, 0.79f, st.z - st.dirZ * 0.165f};
        Vec3 right{-st.dirZ, 0.0f, st.dirX};
        Vec3 p0 = bkCenter - right * 0.15f - Vec3{0.0f, 0.08f, 0.0f};
        Vec3 p1 = bkCenter + right * 0.15f - Vec3{0.0f, 0.08f, 0.0f};
        Vec3 p2 = bkCenter + right * 0.14f + Vec3{0.0f, 0.08f, 0.0f};
        Vec3 p3 = bkCenter - right * 0.14f + Vec3{0.0f, 0.08f, 0.0f};
        Vec3 bkThick = Vec3{-st.dirX, 0.0f, -st.dirZ} * 0.040f;
        Vec3 fwdN{st.dirX, 0.0f, st.dirZ};
        // Two brass backrest support struts + closed padded leather/mahogany backrest!
        mb.addCylinder({st.x - st.dirX * 0.14f - right.x * 0.09f, 0.61f, st.z - st.dirZ * 0.14f - right.z * 0.09f},
                       {bkCenter.x - right.x * 0.09f, 0.74f, bkCenter.z - right.z * 0.09f}, 0.012f, 0.012f, 6, brassTrim, false, false, 0.82f, 0.96f, 1.0f, inB, inB);
        mb.addCylinder({st.x - st.dirX * 0.14f + right.x * 0.09f, 0.61f, st.z - st.dirZ * 0.14f + right.z * 0.09f},
                       {bkCenter.x + right.x * 0.09f, 0.74f, bkCenter.z + right.z * 0.09f}, 0.012f, 0.012f, 6, brassTrim, false, false, 0.82f, 0.96f, 1.0f, inB, inB);
        mb.addQuad(p0, p1, p2, p3, {0, 0}, {1, 0}, {1, 1}, {0, 1}, leatherRail * 1.15f, 0.86f, 0.86f, 0.98f, 0.98f, fwdN, inB);
        mb.addQuad(p1 + bkThick, p0 + bkThick, p3 + bkThick, p2 + bkThick, {0, 0}, {1, 0}, {1, 1}, {0, 1}, mahogany, 0.80f, 0.80f, 0.94f, 0.94f, -fwdN, inB);
        mb.addQuad(p3, p2, p2 + bkThick, p3 + bkThick, {0, 0}, {1, 0}, {1, 0.2f}, {0, 0.2f}, mahogany, 0.92f, 0.92f, 0.96f, 0.96f, {0, 1, 0}, inB);
        mb.addQuad(p0 + bkThick, p1 + bkThick, p1, p0, {0, 0}, {1, 0}, {1, 0.2f}, {0, 0.2f}, mahoganyDark, 0.76f, 0.76f, 0.82f, 0.82f, {0, -1, 0}, inB);
        mb.addQuad(p0 + bkThick, p0, p3, p3 + bkThick, {0, 0}, {0.2f, 0}, {0.2f, 1}, {0, 1}, mahogany, 0.82f, 0.86f, 0.96f, 0.92f, -right, inB);
        mb.addQuad(p1, p1 + bkThick, p2 + bkThick, p2, {0, 0}, {0.2f, 0}, {0.2f, 1}, {0, 1}, mahogany, 0.86f, 0.82f, 0.92f, 0.96f, right, inB);
    }
    return std::move(mb.data);
}

// 4. DeliveryKiosk (Real-world meters: ~4.2m wide, 3.4m tall, 2.6m deep, facing +Z):
//    Crisp GTIP Express Delivery Depot booth: concrete base pad, navy-blue & safety-amber
//    paneled cabin with open service counter window, striped amber/white cantilevered awning,
//    bold roof signboard fascia & side wooden parcel rack stacked with taped cardboard boxes!
MeshData buildDeliveryKiosk() {
    MeshBuilder mb;
    const Vec3 concPad{0.76f, 0.77f, 0.78f};
    const Vec3 navyBlue{0.10f, 0.22f, 0.44f};
    const Vec3 navyDark{0.07f, 0.15f, 0.30f};
    const Vec3 safetyAmber{0.96f, 0.64f, 0.08f};
    const Vec3 crispWhite{0.96f, 0.97f, 0.98f};
    const Vec3 steelGrey{0.66f, 0.70f, 0.74f};
    const Vec3 rackPine{0.64f, 0.45f, 0.26f};
    const Vec3 cardBox{0.76f, 0.56f, 0.34f};
    const Vec3 tapeKraft{0.60f, 0.42f, 0.22f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();

    // 1. Beveled Concrete Base Pad (4.2m wide x 2.6m deep: x in [-2.10, +2.10], z in [-1.30, +1.30])
    mb.addBox({-2.10f, 0.00f, -1.30f}, {2.10f, 0.12f, 1.30f}, concPad, 3.0f, 0.3f, 0.70f, 0.94f, false, trim);
    mb.addBox({-2.10f, 0.00f,  1.24f}, {2.10f, 0.125f, 1.31f}, safetyAmber, 3.0f, 0.15f, 0.84f, 0.98f, false, trim);

    // 2. Navy-Blue & Safety-Amber Paneled Kiosk Cabin (x in [-1.76, +1.08], y in [0.12, 2.72], z in [-1.06, +0.84])
    // Lower solid cabin walls & safety-amber stripe belt
    mb.addBox({-1.76f, 0.12f, -1.06f}, {1.08f, 1.08f, 0.84f}, navyBlue, 2.5f, 1.0f, 0.74f, 0.94f, false, trim);
    mb.addBox({-1.78f, 0.84f, -1.08f}, {1.10f, 1.02f, 0.86f}, safetyAmber, 2.5f, 0.25f, 0.86f, 1.00f, true, trim);

    // Dry interior floor/counter cavity behind the open service window (all indoorBone!)
    mb.addBox({-1.66f, 1.08f, -0.96f}, {0.98f, 1.12f, 0.82f}, steelGrey * 0.88f, 2.0f, 1.0f, 0.82f, 0.96f, false, inB);
    mb.addBox({-1.66f, 2.58f, -0.96f}, {0.98f, 2.66f, 0.82f}, crispWhite * 0.94f, 2.0f, 1.0f, 0.88f, 0.98f, true, inB);
    mb.addBox({-0.85f, 2.54f, -0.35f}, {0.15f, 2.58f, 0.25f}, {1.0f, 0.98f, 0.88f}, 1.0f, 0.5f, 1.00f, 1.00f, true, inB);

    // Upper solid back wall (-Z), left wall (-X), right wall (+X) & front corner piers framing open counter window!
    mb.addBox({-1.76f, 1.08f, -1.06f}, { 1.08f, 2.72f, -0.92f}, navyBlue, 2.5f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({-1.76f, 1.08f, -0.92f}, {-1.62f, 2.72f,  0.84f}, navyBlue * 0.96f, 1.8f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({ 0.94f, 1.08f, -0.92f}, { 1.08f, 2.72f,  0.84f}, navyBlue * 0.96f, 1.8f, 1.5f, 0.76f, 0.96f, false, trim);
    // Front piers flanking open service counter window (x in [-1.42, +0.74], y in [1.14, 2.26] completely open!)
    mb.addBox({-1.76f, 1.08f, 0.70f}, {-1.42f, 2.72f, 0.84f}, navyDark, 0.4f, 1.5f, 0.78f, 0.96f, false, trim);
    mb.addBox({ 0.74f, 1.08f, 0.70f}, { 1.08f, 2.72f, 0.84f}, navyDark, 0.4f, 1.5f, 0.78f, 0.96f, false, trim);
    mb.addBox({-1.42f, 2.26f, 0.70f}, { 0.74f, 2.72f, 0.84f}, navyBlue, 2.0f, 0.5f, 0.84f, 0.98f, true, trim);

    // Overhanging Brushed-Steel Service Counter Shelf + Dispatch Scale & Scanner Prop
    mb.addBox({-1.56f, 1.06f, 0.62f}, {0.88f, 1.15f, 1.16f}, steelGrey, 2.0f, 0.4f, 0.84f, 0.98f, true, trim);
    mb.addBox({-1.20f, 1.15f, 0.74f}, {-0.76f, 1.21f, 1.06f}, steelGrey * 1.15f, 0.4f, 0.2f, 0.86f, 1.00f, false, inB);
    mb.addBox({ 0.34f, 1.15f, 0.72f}, { 0.62f, 1.38f, 0.92f}, navyDark, 0.3f, 0.3f, 0.82f, 0.96f, false, inB);
    mb.addBox({ 0.37f, 1.20f, 0.915f}, {0.59f, 1.35f, 0.930f}, {0.22f, 0.82f, 0.94f}, 0.2f, 0.2f, 1.00f, 1.00f, false, inB);

    // Interior back-wall sorting shelf & sorted express parcels (indoorBone!)
    mb.addBox({-1.55f, 1.65f, -0.90f}, {0.86f, 1.71f, -0.58f}, rackPine, 2.0f, 0.3f, 0.80f, 0.96f, true, inB);
    mb.addBox({-1.35f, 1.71f, -0.86f}, {-0.95f, 2.04f, -0.62f}, cardBox, 0.5f, 0.5f, 0.84f, 0.98f, false, inB);
    mb.addBox({-0.80f, 1.71f, -0.86f}, {-0.46f, 1.98f, -0.64f}, cardBox * 0.95f, 0.5f, 0.5f, 0.84f, 0.98f, false, inB);
    mb.addBox({ 0.15f, 1.71f, -0.86f}, { 0.62f, 2.08f, -0.62f}, cardBox, 0.5f, 0.5f, 0.84f, 0.98f, false, inB);

    // 3. Striped Safety-Amber & White Cantilevered Awning Overhang (z in [0.84, 1.48], y in [2.22, 2.72])
    constexpr int AWNING_STRIPES = 8;
    const float awX0 = -1.86f, awX1 = 1.18f;
    const float stripeW = (awX1 - awX0) / float(AWNING_STRIPES);
    for (int s = 0; s < AWNING_STRIPES; ++s) {
        float x0 = awX0 + float(s) * stripeW;
        float x1 = x0 + stripeW;
        Vec3 col = (s & 1) ? crispWhite : safetyAmber;
        // Top sloped awning face + underside + hanging front valance flap
        mb.addQuad({x0, 2.34f, 1.48f}, {x1, 2.34f, 1.48f}, {x1, 2.72f, 0.84f}, {x0, 2.72f, 0.84f},
                   {0, 0}, {1, 0}, {1, 1}, {0, 1}, col, 0.88f, 0.88f, 1.00f, 1.00f, normalize(Vec3(0.0f, 0.64f, 0.38f)), trim);
        mb.addQuad({x1, 2.32f, 1.48f}, {x0, 2.32f, 1.48f}, {x0, 2.70f, 0.84f}, {x1, 2.70f, 0.84f},
                   {0, 0}, {1, 0}, {1, 1}, {0, 1}, col * 0.78f, 0.74f, 0.74f, 0.84f, 0.84f, normalize(Vec3(0.0f, -0.64f, -0.38f)), trim);
        mb.addBox({x0, 2.18f, 1.46f}, {x1, 2.34f, 1.50f}, col, 0.5f, 0.3f, 0.86f, 0.98f, true, trim);
    }
    // Steel awning diagonal side support struts
    for (float sx : {-1.72f, 1.04f}) {
        mb.addCylinder({sx, 2.02f, 0.84f}, {sx, 2.34f, 1.42f}, 0.025f, 0.022f, 8, steelGrey * 0.8f, true, true, 0.80f, 0.96f, 1.0f, trim, trim);
    }

    // 4. Stepped Roof Deck & Bold GTIP Express Roof Signboard Fascia (y in [2.72, 3.40])
    mb.addBox({-1.88f, 2.72f, -1.16f}, {2.08f, 2.86f, 0.98f}, navyDark, 3.0f, 0.3f, 0.86f, 0.98f, true, trim);
    mb.addBox({-1.92f, 2.82f, -1.20f}, {2.12f, 2.88f, 1.02f}, safetyAmber, 3.0f, 0.12f, 0.92f, 1.00f, true, trim);
    // Bold raised roof signboard fascia (x in [-1.62, +1.62], y in [2.88, 3.40])
    mb.addBox({-1.62f, 2.88f, 0.76f}, {1.62f, 3.40f, 0.98f}, safetyAmber, 2.5f, 0.5f, 0.90f, 1.00f, true, trim);
    mb.addBox({-1.54f, 2.94f, 0.96f}, {1.54f, 3.34f, 1.01f}, navyBlue,    2.0f, 0.4f, 0.88f, 0.98f, false, trim);
    // Stylized Express Chevron Speed-Arrow Emblem + Bold White Graphic Bars on Signboard!
    for (int a = 0; a < 2; ++a) {
        float ax = -1.24f + float(a) * 0.24f;
        mb.addQuad({ax, 3.00f, 1.02f}, {ax + 0.10f, 3.00f, 1.02f}, {ax + 0.22f, 3.14f, 1.02f}, {ax + 0.12f, 3.14f, 1.02f},
                   {0, 0}, {1, 0}, {1, 1}, {0, 1}, safetyAmber, 0.96f, 0.96f, 1.00f, 1.00f, {0, 0, 1}, trim);
        mb.addQuad({ax + 0.12f, 3.14f, 1.02f}, {ax + 0.22f, 3.14f, 1.02f}, {ax + 0.10f, 3.28f, 1.02f}, {ax, 3.28f, 1.02f},
                   {0, 0}, {1, 0}, {1, 1}, {0, 1}, safetyAmber, 1.00f, 1.00f, 0.96f, 0.96f, {0, 0, 1}, trim);
    }
    mb.addBox({-0.66f, 3.16f, 1.005f}, {1.36f, 3.26f, 1.030f}, crispWhite,  1.5f, 0.2f, 0.96f, 1.00f, false, trim);
    mb.addBox({-0.66f, 3.02f, 1.005f}, {0.92f, 3.10f, 1.030f}, safetyAmber, 1.2f, 0.2f, 0.96f, 1.00f, false, trim);

    // 5. Side Wooden Parcel Rack Stacked with Neatly Taped Cardboard Packages (x in [1.14, 2.02])!
    // Outer roof support posts sheltering the side parcel bay
    for (float pz : {-0.96f, 0.80f}) {
        mb.addBox({1.96f, 0.12f, pz - 0.055f}, {2.06f, 2.72f, pz + 0.055f}, navyDark, 0.2f, 2.0f, 0.78f, 0.96f, false, trim);
    }
    // 3-tier wooden parcel shelving frame
    for (float rx : {1.18f, 1.94f}) {
        for (float rz : {-0.76f, 0.62f}) {
            mb.addBox({rx - 0.035f, 0.12f, rz - 0.035f}, {rx + 0.035f, 2.15f, rz + 0.035f}, rackPine * 0.88f, 0.2f, 1.5f, 0.74f, 0.94f, false, trim);
        }
    }
    for (float sy : {0.22f, 0.92f, 1.58f}) {
        mb.addBox({1.14f, sy, -0.78f}, {1.98f, sy + 0.05f, 0.64f}, rackPine, 1.0f, 1.5f, 0.78f, 0.96f, true, trim);
    }
    // Helper to stamp neatly taped cardboard parcels onto the wooden rack!
    auto addTapedParcel = [&](float cx, float yBot, float cz, float hx, float hy, float hz) {
        mb.addBox({cx - hx, yBot, cz - hz}, {cx + hx, yBot + 2.0f * hy, cz + hz}, cardBox, 0.8f, 0.8f, 0.80f, 0.98f, false, trim);
        mb.addBox({cx - 0.038f, yBot + 2.0f * hy - 0.004f, cz - hz - 0.004f},
                  {cx + 0.038f, yBot + 2.0f * hy + 0.006f, cz + hz + 0.004f}, tapeKraft, 0.2f, 0.8f, 0.86f, 1.00f, false, trim);
        mb.addBox({cx - 0.038f, yBot + 0.02f, cz + hz - 0.002f},
                  {cx + 0.038f, yBot + 2.0f * hy + 0.004f, cz + hz + 0.006f}, tapeKraft, 0.2f, 0.8f, 0.84f, 0.98f, false, trim);
        mb.addBox({cx + hx * 0.18f, yBot + 2.0f * hy + 0.003f, cz + hz * 0.15f},
                  {cx + hx * 0.78f, yBot + 2.0f * hy + 0.008f, cz + hz * 0.72f}, crispWhite, 0.2f, 0.2f, 0.94f, 1.00f, false, trim);
    };
    addTapedParcel(1.56f, 0.27f, -0.36f, 0.30f, 0.24f, 0.26f);
    addTapedParcel(1.56f, 0.27f,  0.26f, 0.28f, 0.22f, 0.24f);
    addTapedParcel(1.55f, 0.97f, -0.34f, 0.26f, 0.22f, 0.25f);
    addTapedParcel(1.58f, 0.97f,  0.24f, 0.24f, 0.19f, 0.22f);
    addTapedParcel(1.56f, 1.63f, -0.18f, 0.28f, 0.20f, 0.26f);
    addTapedParcel(1.56f, 1.63f,  0.34f, 0.22f, 0.17f, 0.19f);
    return std::move(mb.data);
}

// 5. DeliveryPackage (Real-world meters: ~0.65m x 0.52m x 0.55m, centered at origin):
//    Crisp corrugated cardboard delivery box with crossing kraft-paper packing tape bands,
//    white shipping label sticker on top & bright gold express ribbon accent!
MeshData buildDeliveryPackage() {
    MeshBuilder mb;
    const Vec3 cardboard{0.77f, 0.57f, 0.35f};
    const Vec3 cardboardEdge{0.68f, 0.49f, 0.29f};
    const Vec3 kraftTape{0.60f, 0.42f, 0.22f};
    const Vec3 labelWhite{0.97f, 0.97f, 0.96f};
    const Vec3 inkDark{0.14f, 0.14f, 0.16f};
    const Vec3 priorityRed{0.92f, 0.16f, 0.14f};
    const Vec3 expressGold{1.00f, 0.82f, 0.16f};
    const Vec4 trim = solidTrimBone();

    const float hx = 0.325f, hy = 0.260f, hz = 0.275f;

    // 1. Main Corrugated Cardboard Box centered cleanly at origin (0, 0, 0)
    mb.addBox({-hx, -hy, -hz}, {hx, hy, hz}, cardboard, 1.2f, 1.0f, 0.78f, 0.98f, true, trim);

    // Subtle reinforced corner edge strips along vertical corners for crisp silhouette
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.0f, 1.0f}) {
            mb.addBox({sx * hx - 0.014f, -hy + 0.005f, sz * hz - 0.014f},
                      {sx * hx + 0.014f,  hy - 0.005f, sz * hz + 0.014f}, cardboardEdge, 0.1f, 0.8f, 0.74f, 0.94f, false, trim);
        }
    }

    // 2. Crossing Kraft-Paper Packing Tape Bands wrapping cleanly over top, sides & bottom!
    const float tapeHW = 0.044f;
    const float tOff = 0.0045f;
    // Tape band along Z (crossing over top, bottom, front & back)
    mb.addBox({-tapeHW, -hy - tOff, -hz - tOff}, {tapeHW, hy + tOff, hz + tOff}, kraftTape, 0.3f, 1.0f, 0.82f, 0.98f, true, trim);
    // Tape band along X (crossing over top, bottom, left & right)
    mb.addBox({-hx - tOff, -hy - tOff * 0.8f, -tapeHW}, {hx + tOff, hy + tOff * 0.8f, tapeHW}, kraftTape * 0.96f, 1.0f, 0.3f, 0.82f, 0.98f, true, trim);

    // 3. White Shipping Label Sticker on Top Corner with Dark Barcode Stripes & Red Priority Badge
    mb.addBox({0.075f, hy + 0.001f, 0.055f}, {0.285f, hy + 0.007f, 0.225f}, labelWhite, 0.4f, 0.4f, 0.94f, 1.00f, false, trim);
    for (int b = 0; b < 4; ++b) {
        float bz = 0.080f + float(b) * 0.022f;
        mb.addBox({0.095f, hy + 0.006f, bz}, {0.255f, hy + 0.009f, bz + 0.009f}, inkDark, 0.3f, 0.1f, 0.90f, 1.00f, false, trim);
    }
    mb.addBox({0.095f, hy + 0.006f, 0.175f}, {0.195f, hy + 0.009f, 0.208f}, priorityRed, 0.2f, 0.1f, 0.94f, 1.00f, false, trim);

    // 4. Bright Gold Express Ribbon Accent wrapping perimeter + crisp folded top ribbon seal!
    const float ribHW = 0.018f;
    const float rOff = 0.0085f;
    // Horizontal bright gold express belt around all 4 vertical walls
    mb.addBox({-hx - rOff, -0.022f, -hz - rOff}, {hx + rOff, 0.022f, hz + rOff}, expressGold, 1.5f, 0.15f, 0.92f, 1.00f, true, trim);
    // Slim gold express ribbon bands riding atop the crossing packing tape
    mb.addBox({-ribHW, -hy - rOff, -hz - rOff}, {ribHW, hy + rOff, hz + rOff}, expressGold, 0.2f, 1.0f, 0.94f, 1.00f, true, trim);
    mb.addBox({-hx - rOff, -hy - rOff, -ribHW}, {hx + rOff, hy + rOff, ribHW}, expressGold, 1.0f, 0.2f, 0.94f, 1.00f, true, trim);
    // Sculpted gold express bow/seal perched on top center so it gleams inside drop-off beacons!
    mb.addEllipsoid({0.0f, hy + 0.022f, 0.0f}, {0.042f, 0.022f, 0.042f}, 6, 10, expressGold, 0.0f, 1u, 0.96f, 1.00f, trim);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.056f, hy + 0.026f, 0.0f}, {0.044f, 0.020f, 0.026f}, 6, 8, expressGold * 1.04f, 0.0f, 1u, 0.96f, 1.00f, trim);
    }
    return std::move(mb.data);
}

// 6. RangerKiosk (Real-world meters: ~4.4m wide, 3.5m tall, 2.6m deep, facing +Z):
//    Grand Theft City Zoo Ranger Station: rustic cedar timber cabin base, forest-green
//    pitched shingle roof overhang with exposed log rafters, open wooden service counter
//    window, bright lime/gold emblem roof signboard & side wooden gear rack with coiled
//    capture net and slatted animal transport crate prop!
MeshData buildRangerKiosk() {
    MeshBuilder mb;
    const Vec3 stoneBase{0.54f, 0.53f, 0.50f};
    const Vec3 cedarMain{0.58f, 0.36f, 0.20f};
    const Vec3 cedarDark{0.44f, 0.26f, 0.14f};
    const Vec3 cedarLight{0.70f, 0.48f, 0.28f};
    const Vec3 roofGreen{0.14f, 0.42f, 0.22f};
    const Vec3 roofGreenDark{0.10f, 0.32f, 0.16f};
    const Vec3 limeSign{0.44f, 0.86f, 0.22f};
    const Vec3 goldEmblem{0.96f, 0.80f, 0.18f};
    const Vec3 ropeTan{0.78f, 0.68f, 0.46f};
    const Vec3 ironDark{0.18f, 0.19f, 0.21f};
    const Vec3 mapParchment{0.92f, 0.88f, 0.74f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB = indoorBone();

    // 1. River-Stone Plinth & Planked Cedar Deck Base (4.4m wide x 2.6m deep: x in [-2.20, +2.20], z in [-1.30, +1.30])
    mb.addBox({-2.20f, 0.00f, -1.30f}, {2.20f, 0.10f, 1.30f}, stoneBase, 3.5f, 0.25f, 0.68f, 0.90f, false, trim);
    mb.addBox({-2.16f, 0.10f, -1.26f}, {2.16f, 0.15f, 1.26f}, cedarDark, 4.0f, 3.0f, 0.76f, 0.96f, false, trim);

    // 2. Rustic Cedar Log-Cabin Base (x in [-1.78, +1.04], y in [0.15, 2.40], z in [-1.06, +0.84])
    mb.addBox({-1.74f, 0.15f, -1.02f}, {1.00f, 1.08f, 0.80f}, cedarMain, 2.5f, 1.2f, 0.74f, 0.94f, false, trim);
    // Horizontal stacked cedar log-siding ribs with notched corner log stubs!
    for (int r = 0; r < 5; ++r) {
        float ly = 0.24f + float(r) * 0.19f;
        Vec3 logCol = (r & 1) ? cedarDark : cedarMain;
        // Front & back horizontal logs protruding slightly past cabin corners
        mb.addCylinder({-1.88f, ly,  0.80f}, {1.14f, ly,  0.80f}, 0.085f, 0.085f, 8, logCol, true, true, 0.76f, 0.96f, 2.0f, trim, trim);
        mb.addCylinder({-1.88f, ly, -1.02f}, {1.14f, ly, -1.02f}, 0.085f, 0.085f, 8, logCol, true, true, 0.76f, 0.96f, 2.0f, trim, trim);
        // Left & right side logs staggered by half a log pitch
        mb.addCylinder({-1.74f, ly + 0.08f, -1.14f}, {-1.74f, ly + 0.08f, 0.92f}, 0.085f, 0.085f, 8, logCol * 0.96f, true, true, 0.76f, 0.96f, 2.0f, trim, trim);
        mb.addCylinder({ 1.00f, ly + 0.08f, -1.14f}, { 1.00f, ly + 0.08f, 0.92f}, 0.085f, 0.085f, 8, logCol * 0.96f, true, true, 0.76f, 0.96f, 2.0f, trim, trim);
    }

    // Upper back & side cedar timber walls + sturdy cylindrical corner log posts
    mb.addBox({-1.74f, 1.08f, -1.04f}, { 1.00f, 2.42f, -0.90f}, cedarMain, 2.5f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({-1.74f, 1.08f, -0.90f}, {-1.60f, 2.42f,  0.80f}, cedarMain * 0.95f, 1.8f, 1.5f, 0.76f, 0.96f, false, trim);
    mb.addBox({ 0.86f, 1.08f, -0.90f}, { 1.00f, 2.42f,  0.80f}, cedarMain * 0.95f, 1.8f, 1.5f, 0.76f, 0.96f, false, trim);
    // Cylindrical corner & porch posts (including outer right posts sheltering side gear rack!)
    for (float px : {-1.68f, 0.94f, 2.02f}) {
        for (float pz : {-0.96f, 0.78f}) {
            mb.addCylinder({px, 0.15f, pz}, {px, 2.44f, pz}, 0.085f, 0.080f, 10, cedarDark, false, false, 0.74f, 0.96f, 2.5f, trim, trim);
        }
    }

    // Open Wooden Service Counter Window (x in [-1.52, +0.80], y in [1.16, 2.26]) + Dry Interior Booth (indoorBone!)
    mb.addBox({-1.62f, 1.08f,  0.60f}, { 0.90f, 1.18f, 1.16f}, cedarLight, 2.5f, 0.4f, 0.84f, 0.98f, true, trim);
    for (float kx : {-1.25f, 0.52f}) {
        mb.addCylinder({kx, 0.76f, 0.82f}, {kx, 1.08f, 1.08f}, 0.036f, 0.034f, 8, cedarDark, true, true, 0.76f, 0.94f, 1.0f, trim, trim);
    }
    // Dry interior floor/ceiling, Zoo Trail Map pinned to rear wall & warm brass ranger lantern on counter!
    mb.addBox({-1.58f, 1.08f, -0.88f}, {0.84f, 1.13f, 0.78f}, cedarLight * 0.90f, 2.0f, 1.0f, 0.82f, 0.96f, false, inB);
    mb.addBox({-1.58f, 2.34f, -0.88f}, {0.84f, 2.42f, 0.78f}, cedarDark, 2.0f, 1.0f, 0.80f, 0.94f, true, inB);
    mb.addBox({-1.08f, 1.48f, -0.89f}, {0.34f, 2.16f, -0.84f}, cedarDark, 1.0f, 0.6f, 0.82f, 0.96f, false, inB);
    mb.addBox({-1.02f, 1.54f, -0.84f}, {0.28f, 2.10f, -0.82f}, mapParchment, 1.0f, 0.6f, 0.92f, 1.00f, false, inB);
    mb.addBox({-0.82f, 1.66f, -0.82f}, {-0.38f, 1.96f, -0.81f}, limeSign * 0.85f, 0.4f, 0.3f, 0.92f, 1.00f, false, inB);
    // Warm glowing ranger lantern resting on the left side of the wooden counter
    mb.addCylinder({-1.26f, 1.18f, 0.92f}, {-1.26f, 1.24f, 0.92f}, 0.075f, 0.068f, 10, roofGreen, false, true, 0.84f, 0.98f, 1.0f, inB, inB);
    mb.addCylinder({-1.26f, 1.24f, 0.92f}, {-1.26f, 1.40f, 0.92f}, 0.056f, 0.056f, 10, {1.0f, 0.94f, 0.66f}, false, false, 1.0f, 1.0f, 1.0f, inB, inB);
    mb.addCylinder({-1.26f, 1.40f, 0.92f}, {-1.26f, 1.46f, 0.92f}, 0.084f, 0.036f, 10, roofGreen, true, true, 0.88f, 1.00f, 1.0f, inB, inB);

    // 3. Forest-Green Pitched Shingle Roof Overhang with Exposed Log Rafters (y in [2.36, 3.48])!
    const float rX0 = -2.36f, rX1 = 2.36f;
    const float rZFront = 1.46f, rZBack = -1.46f, rZMid = -0.06f;
    const float eaveY = 2.36f, ridgeY = 3.48f;
    // Cedar gable end triangles closing left & right roof ends (double-sided for clean underside viewing!)
    for (float gx : {-2.06f, 2.06f}) {
        Vec3 gn = (gx < 0.0f) ? Vec3{-1.0f, 0.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        float inGx = (gx < 0.0f) ? (gx + 0.04f) : (gx - 0.04f);
        mb.addTri({gx, eaveY + 0.04f, rZFront - 0.16f}, {gx, eaveY + 0.04f, rZBack + 0.16f}, {gx, ridgeY - 0.04f, rZMid},
                  {0, 1}, {1, 1}, {0.5f, 0}, cedarMain, 0.82f, 0.82f, 0.98f, gn, trim);
        mb.addTri({inGx, eaveY + 0.04f, rZBack + 0.16f}, {inGx, eaveY + 0.04f, rZFront - 0.16f}, {inGx, ridgeY - 0.04f, rZMid},
                  {0, 1}, {1, 1}, {0.5f, 0}, cedarDark, 0.74f, 0.74f, 0.86f, -gn, trim);
    }
    // Front & back pitched forest-green roof deck slopes (top + solid underside)
    Vec3 frontRoofN = normalize(Vec3{0.0f, rZFront - rZMid, ridgeY - eaveY});
    Vec3 backRoofN  = normalize(Vec3{0.0f, rZMid - rZBack, -(ridgeY - eaveY)});
    mb.addQuad({rX0, eaveY, rZFront}, {rX1, eaveY, rZFront}, {rX1, ridgeY, rZMid}, {rX0, ridgeY, rZMid},
               {0, 0}, {5, 0}, {5, 2}, {0, 2}, roofGreen, 0.84f, 0.84f, 1.00f, 1.00f, frontRoofN, trim);
    mb.addQuad({rX1, eaveY - 0.06f, rZFront}, {rX0, eaveY - 0.06f, rZFront}, {rX0, ridgeY - 0.06f, rZMid}, {rX1, ridgeY - 0.06f, rZMid},
               {0, 0}, {5, 0}, {5, 2}, {0, 2}, cedarDark, 0.72f, 0.72f, 0.84f, 0.84f, -frontRoofN, trim);
    mb.addQuad({rX1, eaveY, rZBack}, {rX0, eaveY, rZBack}, {rX0, ridgeY, rZMid}, {rX1, ridgeY, rZMid},
               {0, 0}, {5, 0}, {5, 2}, {0, 2}, roofGreen * 0.96f, 0.84f, 0.84f, 1.00f, 1.00f, backRoofN, trim);
    mb.addQuad({rX0, eaveY - 0.06f, rZBack}, {rX1, eaveY - 0.06f, rZBack}, {rX1, ridgeY - 0.06f, rZMid}, {rX0, ridgeY - 0.06f, rZMid},
               {0, 0}, {5, 0}, {5, 2}, {0, 2}, cedarDark, 0.72f, 0.72f, 0.84f, 0.84f, -backRoofN, trim);

    // 3 Layered shingle course accent ridges along front & rear roof slopes for crisp tactile roof texture!
    for (int s = 1; s <= 3; ++s) {
        float t = float(s) * 0.25f;
        float sy = lerpf(eaveY, ridgeY, t) + 0.02f;
        float fz = lerpf(rZFront, rZMid, t);
        float bz = lerpf(rZBack,  rZMid, t);
        mb.addBox({rX0, sy - 0.025f, fz - 0.03f}, {rX1, sy + 0.025f, fz + 0.03f}, roofGreenDark, 4.0f, 0.1f, 0.86f, 0.98f, false, trim);
        mb.addBox({rX0, sy - 0.025f, bz - 0.03f}, {rX1, sy + 0.025f, bz + 0.03f}, roofGreenDark, 4.0f, 0.1f, 0.86f, 0.98f, false, trim);
    }
    // Exposed natural cylindrical cedar ridge beam & 7 exposed log rafters protruding beneath eaves!
    mb.addCylinder({rX0 - 0.08f, ridgeY + 0.01f, rZMid}, {rX1 + 0.08f, ridgeY + 0.01f, rZMid}, 0.075f, 0.075f, 10, cedarDark, true, true, 0.88f, 1.00f, 2.0f, trim, trim);
    for (int r = 0; r < 7; ++r) {
        float rx = lerpf(-2.12f, 2.12f, float(r) / 6.0f);
        mb.addCylinder({rx, eaveY - 0.12f, rZFront + 0.12f}, {rx, ridgeY - 0.12f, rZMid}, 0.052f, 0.052f, 8, cedarLight, true, false, 0.78f, 0.94f, 1.5f, trim, trim);
        mb.addCylinder({rx, eaveY - 0.12f, rZBack  - 0.12f}, {rx, ridgeY - 0.12f, rZMid}, 0.052f, 0.052f, 8, cedarLight, true, false, 0.78f, 0.94f, 1.5f, trim, trim);
    }

    // 4. Bright Lime & Gold Emblem Roof Signboard Mounted on Front Roof Overhang (y in [2.46, 3.16])!
    mb.addBox({-1.32f, 2.48f, 1.16f}, {1.32f, 3.16f, 1.28f}, cedarDark,   2.0f, 0.5f, 0.84f, 0.98f, true, trim);
    mb.addBox({-1.26f, 2.54f, 1.26f}, {1.26f, 3.10f, 1.32f}, goldEmblem,  2.0f, 0.4f, 0.92f, 1.00f, false, trim);
    mb.addBox({-1.18f, 2.60f, 1.31f}, {1.18f, 3.04f, 1.35f}, limeSign,    1.8f, 0.4f, 0.94f, 1.00f, false, trim);
    // Raised golden Zoo Ranger Shield Emblem & stylized side badge bars!
    mb.addCylinder({0.0f, 2.82f, 1.34f}, {0.0f, 2.82f, 1.385f}, 0.18f, 0.16f, 6, goldEmblem, false, true, 0.96f, 1.00f, 1.0f, trim, trim);
    mb.addEllipsoid({0.0f, 2.81f, 1.39f}, {0.068f, 0.062f, 0.018f}, 6, 8, roofGreen, 0.0f, 1u, 0.92f, 1.00f, trim);
    mb.addBox({-1.06f, 2.77f, 1.34f}, {-0.26f, 2.87f, 1.375f}, goldEmblem, 0.8f, 0.2f, 0.96f, 1.00f, false, trim);
    mb.addBox({ 0.26f, 2.77f, 1.34f}, { 1.06f, 2.87f, 1.375f}, goldEmblem, 0.8f, 0.2f, 0.96f, 1.00f, false, trim);

    // 5. Side Wooden Gear Rack with Coiled Capture Net, Capture Pole & Animal Transport Crate (x in [1.10, 2.06])!
    // Rustic cedar side gear rack frame & shelf
    mb.addBox({1.14f, 1.12f, -0.82f}, {1.98f, 1.18f, 0.64f}, cedarLight, 1.0f, 1.5f, 0.80f, 0.96f, true, trim);
    mb.addBox({1.14f, 1.78f, -0.82f}, {1.98f, 1.84f, 0.64f}, cedarLight, 1.0f, 1.5f, 0.82f, 0.98f, true, trim);

    // Lower deck: Slatted Wooden Animal Transport Crate with Dark Iron Ventilation Bars!
    mb.addBox({1.20f, 0.15f, -0.58f}, {1.94f, 0.88f, 0.34f}, cedarMain * 1.06f, 1.0f, 1.0f, 0.76f, 0.96f, false, trim);
    mb.addBox({1.18f, 0.15f, -0.60f}, {1.96f, 0.23f, 0.36f}, cedarDark, 1.0f, 0.2f, 0.72f, 0.90f, false, trim);
    mb.addBox({1.18f, 0.80f, -0.60f}, {1.96f, 0.88f, 0.36f}, cedarDark, 1.0f, 0.2f, 0.84f, 0.98f, true, trim);
    // Dark ventilation recess & 4 vertical iron cage bars on front (+Z) of transport crate
    mb.addBox({1.30f, 0.28f, 0.332f}, {1.84f, 0.74f, 0.352f}, ironDark * 0.6f, 0.5f, 0.5f, 0.50f, 0.70f, false, trim);
    for (int b = 0; b < 4; ++b) {
        float bx = lerpf(1.37f, 1.77f, float(b) / 3.0f);
        mb.addCylinder({bx, 0.26f, 0.354f}, {bx, 0.76f, 0.354f}, 0.014f, 0.014f, 6, ironDark, false, false, 0.78f, 0.94f, 1.0f, trim, trim);
    }

    // Middle shelf: Coiled Rope & Capture Net Bundle + Green Ranger Field Medkit!
    for (int c = 0; c < 3; ++c) {
        float cy = 1.22f + float(c) * 0.075f;
        float cr = 0.24f - float(c) * 0.025f;
        mb.addCylinder({1.56f, cy, -0.34f}, {1.56f, cy + 0.068f, -0.34f}, cr, cr * 0.94f, 14, (c & 1) ? ropeTan * 0.90f : ropeTan, true, true, 0.82f, 0.98f, 1.0f, trim, trim);
    }
    // Folded olive-mesh capture net bundle tucked beside the rope coils + green field supply box
    mb.addEllipsoid({1.56f, 1.32f, 0.26f}, {0.22f, 0.13f, 0.18f}, 7, 10, roofGreen * 1.15f, 0.06f, 7701u, 0.80f, 0.98f, trim);
    mb.addBox({1.26f, 1.84f, -0.44f}, {1.84f, 2.16f, 0.16f}, limeSign * 0.75f, 0.6f, 0.4f, 0.84f, 0.98f, true, trim);
    mb.addBox({1.46f, 2.16f, -0.22f}, {1.64f, 2.22f, -0.06f}, goldEmblem, 0.2f, 0.1f, 0.92f, 1.00f, false, trim);

    // Long wooden capture-net pole handle & hoop leaning diagonally against the gear rack!
    mb.addCylinder({1.96f, 0.15f, 0.76f}, {1.72f, 2.24f, 0.42f}, 0.026f, 0.022f, 8, cedarLight, true, true, 0.78f, 0.98f, 2.0f, trim, trim);
    mb.addCylinder({1.72f, 2.24f, 0.42f}, {1.66f, 2.30f, 0.36f}, 0.24f, 0.24f, 12, ironDark, false, false, 0.84f, 0.98f, 1.0f, trim, trim);
    return std::move(mb.data);
}

// ============================================================================
// 11j. Walk-In Coastal Sea Cave (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y)
//      Carved basalt/sandstone coastal cliff cavern with arched mouth on +Z,
//      overhanging cliff-mantle shell, stalactites, stalagmites, dry sandy floor,
//      smuggler's crates, treasure chest & wall torch sconces!
// ============================================================================
MeshData buildSeaCave() {
    MeshBuilder mb;
    const Vec3 cliffLight{0.56f, 0.50f, 0.43f};
    const Vec3 cliffMid{0.42f, 0.37f, 0.32f};
    const Vec3 cliffDark{0.26f, 0.23f, 0.20f};
    const Vec3 wetRock{0.20f, 0.19f, 0.18f};
    const Vec3 sandFloor{0.72f, 0.63f, 0.48f};
    const Vec3 crateWood{0.52f, 0.36f, 0.22f};
    const Vec3 chestGold{0.92f, 0.74f, 0.24f};
    const Vec3 ironDark{0.18f, 0.19f, 0.21f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB  = indoorBone();

    // 1. Dry sandy/pebbled cavern floor (tagged indoorBone so rain puddles never form inside!)
    mb.addBox({-0.36f, -0.18f, -0.48f}, {0.36f, 0.009f, 0.52f}, sandFloor, 4.0f, 4.0f, 0.72f, 0.90f, false, inB);

    // 2. Sculpted Multi-Ring Arched Rock Cavern Vault (extends from mouth z=+0.50 deep to back z=-0.46)
    constexpr int Z_RINGS = 8;
    constexpr int A_SEGS  = 12; // 0..PI arch from right floor (+X) over crown (+Y) to left floor (-X)
    auto rockHash = [](int a, int b) -> float {
        uint32_t h = uint32_t(a * 73856093) ^ uint32_t(b * 19349663) ^ 0x9E3779B9u;
        h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15;
        return float(h & 0xFFFFu) / 65535.0f;
    };

    auto archInner = [&](int zi, int ai) -> Vec3 {
        float vz = float(zi) / float(Z_RINGS); // 0 = mouth (+0.50), 1 = back (-0.46)
        float z  = lerpf(0.50f, -0.46f, vz);
        float ang = PI * float(ai) / float(A_SEGS);
        float taper = lerpf(1.00f, 0.78f, vz * vz);
        float rx = 0.33f * taper + (rockHash(zi * 13 + ai, 1) - 0.5f) * 0.032f;
        float ry = 0.62f * taper + (rockHash(zi * 17 + ai, 2) - 0.5f) * 0.035f;
        float x  = std::cos(ang) * rx;
        float y  = (ai == 0 || ai == A_SEGS) ? -0.06f : std::max(0.0f, std::sin(ang) * ry);
        return {x, y, z};
    };

    auto archOuter = [&](int zi, int ai) -> Vec3 {
        float vz = float(zi) / float(Z_RINGS);
        float z  = lerpf(0.52f, -0.50f, vz);
        float ang = PI * float(ai) / float(A_SEGS);
        float rx = lerpf(0.54f, 0.58f, vz) + (rockHash(zi * 19 + ai, 3) - 0.5f) * 0.045f;
        float ry = lerpf(0.92f, 1.06f, vz) + (rockHash(zi * 23 + ai, 4) - 0.5f) * 0.045f;
        float x  = std::cos(ang) * rx;
        float y  = std::max(-0.08f, std::sin(ang) * ry);
        return {x, y, z};
    };

    for (int zi = 0; zi < Z_RINGS; ++zi) {
        float vz0 = float(zi) / float(Z_RINGS);
        float vz1 = float(zi + 1) / float(Z_RINGS);
        for (int ai = 0; ai < A_SEGS; ++ai) {
            float va0 = float(ai) / float(A_SEGS);
            float va1 = float(ai + 1) / float(A_SEGS);

            // Inner dark cavern ceiling/wall surface (facing INWARD into cave, tagged indoorBone!)
            Vec3 i00 = archInner(zi, ai);
            Vec3 i10 = archInner(zi, ai + 1);
            Vec3 i11 = archInner(zi + 1, ai + 1);
            Vec3 i01 = archInner(zi + 1, ai);
            Vec3 inN = normalize(cross(i10 - i00, i01 - i00));
            Vec3 colIn = lerp(cliffDark, wetRock, 0.45f + 0.45f * vz0);
            float ao0 = lerpf(0.58f, 0.34f, vz0);
            float ao1 = lerpf(0.58f, 0.34f, vz1);
            mb.addQuad(i00, i10, i11, i01,
                       {va0 * 4.0f, vz0 * 4.0f}, {va1 * 4.0f, vz0 * 4.0f},
                       {va1 * 4.0f, vz1 * 4.0f}, {va0 * 4.0f, vz1 * 4.0f},
                       colIn, ao0, ao0, ao1, ao1, inN, inB);

            // Outer rocky cliff-mantle shell (facing OUTWARD, blends into coastal bluff!)
            Vec3 o00 = archOuter(zi, ai);
            Vec3 o10 = archOuter(zi, ai + 1);
            Vec3 o11 = archOuter(zi + 1, ai + 1);
            Vec3 o01 = archOuter(zi + 1, ai);
            Vec3 outN = normalize(cross(o01 - o00, o10 - o00));
            Vec3 colOut = lerp(cliffMid, cliffLight, clampf(outN.y * 0.7f + 0.3f, 0.0f, 1.0f));
            mb.addQuad(o00, o01, o11, o10,
                       {va0 * 5.0f, vz0 * 5.0f}, {va0 * 5.0f, vz1 * 5.0f},
                       {va1 * 5.0f, vz1 * 5.0f}, {va1 * 5.0f, vz0 * 5.0f},
                       colOut, 0.84f, 0.96f, 0.96f, 0.84f, outN, trim);
        }
    }

    // 3. Jagged Rocky Cave Mouth Arch Collar (connecting inner & outer shells at z = +0.50!)
    for (int ai = 0; ai < A_SEGS; ++ai) {
        Vec3 i0 = archInner(0, ai);
        Vec3 i1 = archInner(0, ai + 1);
        Vec3 o0 = archOuter(0, ai);
        Vec3 o1 = archOuter(0, ai + 1);
        Vec3 frontN = normalize(cross(o1 - o0, i0 - o0));
        if (frontN.z < 0.0f) frontN = -frontN;
        mb.addQuad(o0, i0, i1, o1, {0, 0}, {0, 1}, {1, 1}, {1, 0}, cliffMid, 0.76f, 0.64f, 0.64f, 0.76f, frontN, trim);
    }

    // 4. Solid Rocky Rear Cavern Wall & Lower Side-Wall Rock Seals (zero terrain gaps!)
    mb.addBox({-0.50f, -0.20f, -0.54f}, { 0.50f, 1.08f, -0.44f}, cliffDark, 3.0f, 3.0f, 0.50f, 0.76f, false, inB);
    mb.addBox({-0.54f, -0.22f, -0.50f}, {-0.31f, 0.42f,  0.46f}, cliffDark, 2.0f, 2.0f, 0.46f, 0.72f, false, inB);
    mb.addBox({ 0.31f, -0.22f, -0.50f}, { 0.54f, 0.42f,  0.46f}, cliffDark, 2.0f, 2.0f, 0.46f, 0.72f, false, inB);

    // 5. Flanking Organic Coastal Cliff Boulders Anchoring the Cave Mouth into the Beach Bluff
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.44f, 0.22f, 0.46f}, {0.16f, 0.26f, 0.16f}, 6, 8, cliffMid,   0.18f, sx > 0 ? 4101u : 4102u, 0.74f, 0.94f, trim);
        mb.addEllipsoid({sx * 0.50f, 0.48f, 0.32f}, {0.18f, 0.28f, 0.22f}, 6, 8, cliffLight, 0.16f, sx > 0 ? 4103u : 4104u, 0.78f, 0.96f, trim);
        mb.addEllipsoid({sx * 0.36f, 0.78f, 0.42f}, {0.22f, 0.18f, 0.18f}, 6, 8, cliffLight, 0.18f, sx > 0 ? 4105u : 4106u, 0.80f, 0.98f, trim);
    }
    mb.addEllipsoid({0.0f, 0.88f, 0.36f}, {0.34f, 0.18f, 0.22f}, 6, 8, cliffLight, 0.18f, 4109u, 0.80f, 0.98f, trim);

    // 6. 12 Hanging Limestone Stalactites & 6 Rising Stalagmites inside the Cavern!
    for (int s = 0; s < 12; ++s) {
        float u = float(s) / 11.0f;
        float sx = lerpf(-0.22f, 0.22f, rockHash(s, 11));
        float sz = lerpf(0.44f, -0.36f, u);
        float topY = lerpf(0.58f, 0.46f, u * u) - std::abs(sx) * 0.45f;
        float len  = lerpf(0.10f, 0.22f, rockHash(s, 12));
        float rad  = lerpf(0.020f, 0.042f, rockHash(s, 13));
        mb.addCylinder({sx, topY, sz}, {sx, topY - len, sz}, rad, 0.004f, 7, cliffMid, true, true, 0.55f, 0.82f, 1.0f, inB, inB);
    }
    for (int g = 0; g < 6; ++g) {
        float side = (g & 1) ? 1.0f : -1.0f;
        float gx = side * lerpf(0.24f, 0.30f, rockHash(g, 21));
        float gz = lerpf(0.26f, -0.34f, float(g) / 5.0f);
        float h  = lerpf(0.11f, 0.24f, rockHash(g, 22));
        mb.addCylinder({gx, 0.01f, gz}, {gx, 0.01f + h, gz}, 0.044f, 0.008f, 7, cliffDark, true, true, 0.52f, 0.78f, 1.0f, inB, inB);
    }

    // 7. Hidden Smuggler's Cove Props inside the Cave (Weathered Cargo Crates, Treasure Chest & Iron Torch Sconces!)
    mb.addBox({-0.24f, 0.009f, -0.36f}, {-0.12f, 0.14f, -0.24f}, crateWood,        1.0f, 1.0f, 0.64f, 0.88f, false, inB);
    mb.addBox({-0.21f, 0.14f,  -0.34f}, {-0.13f, 0.23f, -0.26f}, crateWood * 0.88f,1.0f, 1.0f, 0.70f, 0.92f, false, inB);
    mb.addBox({ 0.10f, 0.009f, -0.38f}, { 0.22f, 0.12f, -0.29f}, crateWood * 0.75f,1.0f, 1.0f, 0.62f, 0.88f, false, inB);
    // Brass-banded treasure chest lid & clasp
    mb.addBox({ 0.10f, 0.115f, -0.38f}, { 0.22f, 0.135f, -0.29f}, chestGold,       1.0f, 0.4f, 0.86f, 1.00f, false, inB);
    mb.addBox({ 0.15f, 0.07f,  -0.292f},{ 0.17f, 0.13f,  -0.285f},chestGold,       0.2f, 0.2f, 0.88f, 1.00f, false, inB);
    // Twin mounted wrought-iron wall torch sconces flanking the cavern interior!
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.27f, 0.22f, 0.06f}, {sx * 0.22f, 0.34f, 0.06f}, 0.012f, 0.022f, 8, ironDark, true, true, 0.70f, 0.92f, 1.0f, inB, inB);
    }

    return std::move(mb.data);
}

// ============================================================================
// 11c. Underwater Tropical Coral Reef Cluster & GPU-Animated Reef Fish
// ============================================================================
MeshData buildCoralReefCluster() {
    MeshBuilder mb;
    const Vec3 reefRock{0.34f, 0.33f, 0.30f};
    const Vec3 coralPink{0.98f, 0.34f, 0.46f};
    const Vec3 coralOrange{1.00f, 0.50f, 0.16f};
    const Vec3 coralMagenta{0.92f, 0.22f, 0.72f};
    const Vec3 brainGold{0.96f, 0.78f, 0.20f};
    const Vec3 spongeTeal{0.14f, 0.86f, 0.82f};
    const Vec3 kelpGreen{0.18f, 0.72f, 0.36f};
    const Vec3 coralViolet{0.62f, 0.30f, 0.92f};

    // 1. Irregular limestone coral reef base mound anchored into the seabed
    mb.addEllipsoid({ 0.00f, 0.18f,  0.00f}, {1.65f, 0.44f, 1.50f}, 7, 10, reefRock,        0.16f, 5101u, 0.65f, 0.92f);
    mb.addEllipsoid({-0.78f, 0.14f,  0.52f}, {0.95f, 0.34f, 0.82f}, 6, 8,  reefRock * 1.12f,0.14f, 5102u, 0.68f, 0.92f);
    mb.addEllipsoid({ 0.82f, 0.16f, -0.45f}, {0.88f, 0.36f, 0.90f}, 6, 8,  reefRock * 0.92f,0.14f, 5103u, 0.66f, 0.90f);

    // 2. Sculpted Golden Brain-Coral & Turquoise Pillow-Coral Domes
    mb.addEllipsoid({ 0.52f, 0.48f,  0.48f}, {0.58f, 0.42f, 0.56f}, 8, 12, brainGold,  0.10f, 5104u, 0.78f, 1.00f);
    mb.addEllipsoid({-0.62f, 0.42f, -0.44f}, {0.52f, 0.38f, 0.48f}, 7, 10, spongeTeal, 0.12f, 5105u, 0.78f, 1.00f);
    mb.addEllipsoid({ 0.05f, 0.44f, -0.78f}, {0.42f, 0.34f, 0.42f}, 7, 10, coralViolet,0.12f, 5106u, 0.78f, 1.00f);

    // 3. Branching Staghorn Coral Antlers (coral-pink, tangerine-orange & magenta!)
    auto addStaghorn = [&](Vec3 base, float height, const Vec3& col, float yawBase) {
        Vec3 stemTop = base + Vec3{0.0f, height * 0.52f, 0.0f};
        mb.addCylinder(base, stemTop, 0.12f, 0.08f, 7, col * 0.88f, false, true, 0.78f, 0.96f);
        for (int b = 0; b < 4; ++b) {
            float a = yawBase + float(b) * (TWO_PI * 0.25f) + 0.25f;
            Vec3 mid = stemTop + Vec3{std::cos(a) * 0.34f, height * 0.48f, std::sin(a) * 0.34f};
            mb.addCylinder(stemTop, mid, 0.075f, 0.042f, 7, col, false, true, 0.84f, 1.00f);
            // Secondary forked antler tips
            for (float s : {-0.45f, 0.45f}) {
                Vec3 tip = mid + Vec3{std::cos(a + s) * 0.22f, height * 0.32f, std::sin(a + s) * 0.22f};
                mb.addCylinder(mid, tip, 0.040f, 0.018f, 6, col * 1.08f, false, true, 0.88f, 1.00f);
            }
        }
    };
    addStaghorn({-0.20f, 0.40f,  0.18f}, 1.35f, coralPink,    0.20f);
    addStaghorn({ 0.75f, 0.36f, -0.35f}, 1.15f, coralOrange,  1.05f);
    addStaghorn({-0.88f, 0.30f,  0.42f}, 1.05f, coralMagenta, 2.10f);

    // 4. Clustered Turquoise & Violet Tubular Reef Sponges
    for (int t = 0; t < 5; ++t) {
        float a = float(t) * (TWO_PI / 5.0f) + 0.4f;
        Vec3 tb{0.25f + std::cos(a) * 0.24f, 0.38f, -0.15f + std::sin(a) * 0.24f};
        Vec3 tt = tb + Vec3{std::cos(a) * 0.14f, 0.68f + 0.16f * float(t % 3), std::sin(a) * 0.14f};
        mb.addCylinder(tb, tt, 0.075f, 0.095f, 8, (t & 1) ? spongeTeal : coralViolet, false, true, 0.82f, 1.00f);
    }

    // 5. Lush Swaying Emerald Kelp Blades & Sea-Fan Fronds framing the reef edge
    for (int k = 0; k < 6; ++k) {
        float a = float(k) * (TWO_PI / 6.0f) + 0.3f;
        Vec3 kb{std::cos(a) * 1.12f, 0.22f, std::sin(a) * 1.12f};
        Vec3 km = kb + Vec3{std::cos(a) * 0.18f, 0.65f, std::sin(a) * 0.18f};
        Vec3 kt = km + Vec3{-std::sin(a) * 0.18f, 0.58f, std::cos(a) * 0.18f};
        mb.addCylinder(kb, km, 0.055f, 0.042f, 5, kelpGreen * 0.90f, false, false, 0.76f, 0.94f);
        mb.addCylinder(km, kt, 0.042f, 0.012f, 5, kelpGreen * 1.10f, false, true,  0.84f, 1.00f);
    }

    return std::move(mb.data);
}

MeshData buildFish() {
    MeshBuilder mb;
    const Vec3 bodyCol{1.00f, 1.00f, 1.00f};     // Modulated per-fish via instance albedoTint!
    const Vec3 finCol{0.92f, 0.96f, 1.00f};
    const Vec3 stripeWhite{0.98f, 0.98f, 0.98f};
    const Vec3 eyeDark{0.06f, 0.06f, 0.08f};

    // Bone weights encode tail-swish flexibility in boneData.w (0 = head, 1 = forked tail tip -> Mode 5 shader!)
    const Vec4 bHead{0.0f, 0.0f, 0.0f, 0.08f};
    const Vec4 bMid {0.0f, 0.0f, 0.0f, 0.35f};
    const Vec4 bBack{0.0f, 0.0f, 0.0f, 0.72f};
    const Vec4 bTail{0.0f, 0.0f, 0.0f, 1.00f};

    // Streamlined tropical fish body (+Z = nose, -Z = tail, ~0.68m long so clearly visible through turquoise water!)
    mb.addEllipsoid({0.0f, 0.0f,  0.04f}, {0.085f, 0.165f, 0.28f}, 8, 12, bodyCol, 0.0f, 1u, 0.88f, 1.00f, bMid);
    // Bright central tropical reef band ring around midsection
    mb.addEllipsoid({0.0f, 0.0f,  0.08f}, {0.089f, 0.155f, 0.055f}, 6, 10, stripeWhite, 0.0f, 1u, 0.92f, 1.00f, bHead);
    // Tapered caudal peduncle leading to forked tail
    mb.addCylinder({0.0f, 0.0f, -0.18f}, {0.0f, 0.0f, -0.32f}, 0.065f, 0.025f, 8, bodyCol * 0.94f, false, false, 0.86f, 0.98f, 1.0f, bBack, bTail);

    // Forked V-shaped Caudal Tail Fin (double-sided quads for crisp visibility from every angle!)
    Vec3 tRoot{0.0f, 0.00f, -0.29f};
    Vec3 tTop {0.0f, 0.16f, -0.46f};
    Vec3 tMid {0.0f, 0.00f, -0.37f};
    Vec3 tBot {0.0f,-0.16f, -0.46f};
    mb.addQuad(tRoot, tTop, tMid, tBot, {0,0},{1,0},{1,1},{0,1}, finCol, 0.90f, 0.96f, 0.94f, 0.96f, { 1,0,0}, bTail);
    mb.addQuad(tBot, tMid, tTop, tRoot, {0,0},{1,0},{1,1},{0,1}, finCol, 0.96f, 0.94f, 0.96f, 0.90f, {-1,0,0}, bTail);

    // Tall Dorsal Ridge Fin & Ventral Fin
    Vec3 d0{0.0f, 0.13f,  0.14f}, d1{0.0f, 0.25f, -0.04f}, d2{0.0f, 0.18f, -0.20f}, d3{0.0f, 0.08f, -0.22f};
    mb.addQuad(d0, d1, d2, d3, {0,0},{1,0},{1,1},{0,1}, finCol, 0.90f, 0.98f, 0.96f, 0.88f, { 1,0,0}, bMid);
    mb.addQuad(d3, d2, d1, d0, {0,0},{1,0},{1,1},{0,1}, finCol, 0.88f, 0.96f, 0.98f, 0.90f, {-1,0,0}, bMid);

    // Swept Left & Right Pectoral Side Fins + Dark Eyes
    for (float sx : {-1.0f, 1.0f}) {
        Vec3 p0{sx * 0.075f, -0.02f,  0.11f};
        Vec3 p1{sx * 0.200f, -0.06f,  0.00f};
        Vec3 p2{sx * 0.170f, -0.08f, -0.09f};
        Vec3 p3{sx * 0.070f, -0.05f, -0.03f};
        mb.addQuad(p0, p1, p2, p3, {0,0},{1,0},{1,1},{0,1}, finCol, 0.90f, 0.96f, 0.94f, 0.88f, {0, 1, 0}, bHead);
        mb.addQuad(p3, p2, p1, p0, {0,0},{1,0},{1,1},{0,1}, finCol, 0.88f, 0.94f, 0.96f, 0.90f, {0,-1, 0}, bHead);
        mb.addEllipsoid({sx * 0.055f, 0.045f, 0.21f}, {0.018f, 0.020f, 0.020f}, 5, 6, eyeDark, 0.0f, 1u, 0.95f, 1.00f, bHead);
    }

    return std::move(mb.data);
}

// ============================================================================
// 11d. Central Park Secret Base Elevator, Large Underground Command Base,
//      Wandering Sloth & Grand Theft City Academy School
// ============================================================================
MeshData buildParkElevatorPavilion() {
    MeshBuilder mb;
    const Vec3 steelDark{0.18f, 0.21f, 0.26f};
    const Vec3 steelLight{0.58f, 0.64f, 0.70f};
    const Vec3 cyanGlow{0.16f, 0.96f, 1.00f};
    const Vec3 glassTint{0.28f, 0.56f, 0.68f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB  = indoorBone();

    // Surface brushed-steel base surround (leaving open center shaft cutout [-1.75..+1.75] & front doorway +Z!)
    mb.addBox({-2.55f, -0.20f, -2.55f}, { 2.55f, 0.14f, -1.78f}, steelDark, 1.5f, 0.5f, 0.72f, 0.90f, false, trim);
    mb.addBox({-2.55f, -0.20f, -1.78f}, {-1.78f, 0.14f,  2.55f}, steelDark, 0.5f, 1.5f, 0.72f, 0.90f, false, trim);
    mb.addBox({ 1.78f, -0.20f, -1.78f}, { 2.55f, 0.14f,  2.55f}, steelDark, 0.5f, 1.5f, 0.72f, 0.90f, false, trim);
    mb.addBox({-2.55f, -0.20f,  1.88f}, { 2.55f, 0.08f,  2.85f}, steelLight, 1.5f, 0.5f, 0.78f, 0.94f, false, trim);

    // 4 Corner Brushed-Steel Columns + Illuminated Cyan Vertical Light Strips extending 24m down the shaft!
    for (float sx : {-2.05f, 2.05f}) {
        for (float sz : {-2.05f, 2.05f}) {
            mb.addBox({sx - 0.24f, -24.0f, sz - 0.24f}, {sx + 0.24f, 4.35f, sz + 0.24f}, steelDark, 0.4f, 6.0f, 0.68f, 0.94f, false, inB);
            mb.addBox({sx - 0.06f, -23.0f, sz - 0.06f}, {sx + 0.06f, 4.10f, sz + 0.06f}, cyanGlow, 0.1f, 6.0f, 1.00f, 1.00f, false, inB);
        }
    }
    // Back & Side armored glass-and-steel pavilion walls (open South +Z entrance!)
    mb.addBox({-2.05f, 0.14f, -2.18f}, { 2.05f, 4.15f, -1.96f}, glassTint, 1.5f, 1.5f, 0.78f, 0.96f, false, trim);
    mb.addBox({-2.18f, 0.14f, -2.05f}, {-1.96f, 4.15f,  2.05f}, glassTint, 1.5f, 1.5f, 0.78f, 0.96f, false, trim);
    mb.addBox({ 1.96f, 0.14f, -2.05f}, { 2.18f, 4.15f,  2.05f}, glassTint, 1.5f, 1.5f, 0.78f, 0.96f, false, trim);

    // Sleek cantilevered roof canopy + glowing cyan header bar & rooftop beacon antenna
    mb.addBox({-2.65f, 4.15f, -2.65f}, { 2.65f, 4.55f,  2.65f}, steelDark,  2.0f, 2.0f, 0.80f, 0.96f, true, trim);
    mb.addBox({-2.72f, 4.55f, -2.72f}, { 2.72f, 4.72f,  2.72f}, steelLight, 2.0f, 2.0f, 0.86f, 0.98f, true, trim);
    mb.addBox({-1.95f, 3.65f,  2.02f}, { 1.95f, 4.10f,  2.26f}, cyanGlow,   1.5f, 0.3f, 1.00f, 1.00f, false, trim);

    // Vertical illuminated shaft collar rings spaced every 3m underground so riding down feels super dramatic!
    for (int r = 1; r <= 7; ++r) {
        float ry = -float(r) * 3.0f;
        mb.addBox({-2.20f, ry - 0.12f, -2.20f}, { 2.20f, ry + 0.12f, -1.95f}, steelLight, 1.0f, 0.2f, 0.72f, 0.92f, false, inB);
        mb.addBox({-2.20f, ry - 0.12f, -2.20f}, {-1.95f, ry + 0.12f,  2.20f}, steelLight, 1.0f, 0.2f, 0.72f, 0.92f, false, inB);
        mb.addBox({ 1.95f, ry - 0.12f, -2.20f}, { 2.20f, ry + 0.12f,  2.20f}, steelLight, 1.0f, 0.2f, 0.72f, 0.92f, false, inB);
        mb.addBox({-1.85f, ry - 0.05f, -1.96f}, { 1.85f, ry + 0.05f, -1.88f}, cyanGlow,   1.0f, 0.1f, 1.00f, 1.00f, false, inB);
    }

    return std::move(mb.data);
}

MeshData buildParkElevatorCabin() {
    MeshBuilder mb;
    const Vec3 deckSteel{0.26f, 0.30f, 0.36f};
    const Vec3 chrome{0.82f, 0.86f, 0.92f};
    const Vec3 cyanGlow{0.18f, 0.96f, 1.00f};
    const Vec4 inB = indoorBone();

    // Heavy hydraulic elevator floor platform (top flush at y = 0.12m)
    mb.addBox({-1.72f, -0.35f, -1.72f}, {1.72f, 0.12f, 1.72f}, deckSteel, 1.5f, 1.5f, 0.76f, 0.94f, true, inB);
    // Glowing cyan perimeter floor strip
    mb.addBox({-1.76f, 0.06f, -1.76f}, {1.76f, 0.14f, -1.66f}, cyanGlow, 1.0f, 0.1f, 1.0f, 1.0f, false, inB);
    mb.addBox({-1.76f, 0.06f,  1.66f}, {1.76f, 0.14f,  1.76f}, cyanGlow, 1.0f, 0.1f, 1.0f, 1.0f, false, inB);
    // Corner chrome vertical struts, waist safety rail (back/left/right; open South +Z!) & overhead LED ceiling ring
    for (float sx : {-1.62f, 1.62f}) {
        for (float sz : {-1.62f, 1.62f}) {
            mb.addCylinder({sx, 0.12f, sz}, {sx, 3.15f, sz}, 0.065f, 0.065f, 8, chrome, false, false, 0.84f, 0.98f, 1.0f, inB, inB);
        }
    }
    mb.addBox({-1.64f, 0.96f, -1.66f}, { 1.64f, 1.06f, -1.58f}, chrome, 1.0f, 0.1f, 0.88f, 1.0f, true, inB);
    mb.addBox({-1.66f, 0.96f, -1.64f}, {-1.58f, 1.06f,  1.64f}, chrome, 0.1f, 1.0f, 0.88f, 1.0f, true, inB);
    mb.addBox({ 1.58f, 0.96f, -1.64f}, { 1.66f, 1.06f,  1.64f}, chrome, 0.1f, 1.0f, 0.88f, 1.0f, true, inB);
    mb.addBox({-1.72f, 3.12f, -1.72f}, { 1.72f, 3.30f,  1.72f}, deckSteel, 1.5f, 1.5f, 0.82f, 0.96f, true, inB);
    mb.addBox({-1.10f, 3.04f, -1.10f}, { 1.10f, 3.12f,  1.10f}, cyanGlow,  1.0f, 1.0f, 1.00f, 1.00f, true, inB);
    return std::move(mb.data);
}

// Huge Secret Subterranean Trophy Hall & Vault (scaled to {54m, 10.2m, 44m}, ALL indoorBone!)
// Renovated from tactical bunker into a grand 12-case Museum Hall of Legends!
MeshData buildUndergroundBase() {
    MeshBuilder mb;
    const Vec3 marbleFloor{0.17f, 0.19f, 0.23f};
    const Vec3 wallSlate{0.26f, 0.28f, 0.33f};
    const Vec3 steelRib{0.15f, 0.17f, 0.21f};
    const Vec3 goldTrim{0.92f, 0.76f, 0.26f};
    const Vec3 crimsonCarpet{0.48f, 0.08f, 0.12f};
    const Vec3 plinthObs{0.12f, 0.13f, 0.17f};
    const Vec3 cyanGlow{0.18f, 0.92f, 1.00f};
    const Vec3 warmLed{1.00f, 0.95f, 0.84f};
    const Vec3 hazardYel{0.94f, 0.74f, 0.12f};
    const Vec4 inB = indoorBone();

    // 1. Sealed Subterranean Vault Floor, Ceiling & 4 Thick Reinforced Perimeter Walls
    mb.addBox({-0.50f, -0.05f, -0.50f}, { 0.50f, 0.015f,  0.50f}, marbleFloor, 8.0f, 8.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.50f,  0.96f, -0.50f}, { 0.50f, 1.05f,   0.50f}, wallSlate * 0.82f, 8.0f, 8.0f, 0.80f, 0.96f, true, inB);
    mb.addBox({-0.52f,  0.00f, -0.52f}, { 0.52f, 1.00f,  -0.48f}, wallSlate,  6.0f, 2.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.52f,  0.00f,  0.48f}, { 0.52f, 1.00f,   0.52f}, wallSlate,  6.0f, 2.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.52f,  0.00f, -0.48f}, {-0.48f, 1.00f,   0.48f}, wallSlate * 0.95f, 6.0f, 2.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({ 0.48f,  0.00f, -0.48f}, { 0.52f, 1.00f,   0.48f}, wallSlate * 0.95f, 6.0f, 2.0f, 0.74f, 0.94f, false, inB);

    // 2. Architectural Steel Vault Ribs & Warm Museum Gallery Ceiling Light Panels
    for (float rx : {-0.38f, -0.19f, 0.0f, 0.19f, 0.38f}) {
        mb.addBox({rx - 0.014f, 0.89f, -0.48f}, {rx + 0.014f, 0.96f,  0.48f}, steelRib, 0.4f, 6.0f, 0.72f, 0.90f, true, inB);
        mb.addBox({rx - 0.016f, 0.015f, -0.48f}, {rx + 0.016f, 0.92f, -0.45f}, steelRib, 0.4f, 2.0f, 0.72f, 0.90f, false, inB);
        mb.addBox({rx - 0.016f, 0.015f,  0.45f}, {rx + 0.016f, 0.92f,  0.48f}, steelRib, 0.4f, 2.0f, 0.72f, 0.90f, false, inB);
    }
    for (float lx : {-0.28f, 0.0f, 0.28f}) {
        for (float lz : {-0.30f, 0.0f, 0.30f}) {
            mb.addBox({lx - 0.055f, 0.942f, lz - 0.042f}, {lx + 0.055f, 0.962f, lz + 0.042f}, warmLed, 1.0f, 1.0f, 1.00f, 1.00f, true, inB);
        }
    }

    // 3. Grand Red-Carpeted & Gold-Trimmed Central Trophy Hall Promenade (West Wall <-> East Elevator!)
    mb.addBox({-0.44f, 0.016f, -0.095f}, {0.27f, 0.020f,  0.095f}, crimsonCarpet, 6.0f, 1.5f, 0.86f, 0.98f, false, inB);
    mb.addBox({-0.44f, 0.017f, -0.104f}, {0.27f, 0.021f, -0.095f}, goldTrim,      6.0f, 0.12f, 0.65f, 0.98f, false, inB);
    mb.addBox({-0.44f, 0.017f,  0.095f}, {0.27f, 0.021f,  0.104f}, goldTrim,      6.0f, 0.12f, 0.65f, 0.98f, false, inB);

    // 4. 14 Illuminated Museum Glass-Frame Trophy Cases (7 North Bosses/Quests + 7 South Special Missions/Realms!)
    const float kCaseX[7] = {-0.40f, -0.29f, -0.18f, -0.07f, 0.04f, 0.15f, 0.26f};
    const float kCaseZ[2] = {-0.30f,  0.30f};
    constexpr float kHalfW = 0.030f; // ~3.24m wide museum display case
    constexpr float kHalfD = 0.038f; // ~3.34m deep museum display case
    for (int row = 0; row < 2; ++row) {
        const float cz = kCaseZ[row];
        const float frontSign = (row == 0) ? 1.0f : -1.0f; // Front brass plaque faces central promenade!
        for (int col = 0; col < 7; ++col) {
            const float cx = kCaseX[col];
            // Stepped obsidian & gold museum plinth (y_norm 0.015 .. 0.118 -> ~1.20m tall)
            mb.addBox({cx - kHalfW * 1.12f, 0.015f, cz - kHalfD * 1.12f},
                      {cx + kHalfW * 1.12f, 0.045f, cz + kHalfD * 1.12f}, plinthObs * 0.9f, 1.0f, 1.0f, 0.70f, 0.96f, false, inB);
            mb.addBox({cx - kHalfW, 0.045f, cz - kHalfD},
                      {cx + kHalfW, 0.112f, cz + kHalfD}, plinthObs, 1.0f, 1.0f, 0.66f, 0.96f, false, inB);
            // Gilded top rim & front brass nameplate plaque
            mb.addBox({cx - kHalfW * 1.04f, 0.112f, cz - kHalfD * 1.04f},
                      {cx + kHalfW * 1.04f, 0.124f, cz + kHalfD * 1.04f}, goldTrim, 1.0f, 1.0f, 0.52f, 0.98f, false, inB);
            const float plaqueZ = cz + frontSign * (kHalfD + 0.003f);
            mb.addBox({cx - kHalfW * 0.55f, 0.068f, plaqueZ - 0.004f},
                      {cx + kHalfW * 0.55f, 0.098f, plaqueZ + 0.004f}, goldTrim * 1.04f, 0.6f, 0.4f, 0.48f, 0.98f, false, inB);

            // 4 Sleek Brushed-Gold Vitrine Showcase Corner Struts (y_norm 0.124 .. 0.495 -> ~5.05m tall showcase!)
            for (float sx : {-1.0f, 1.0f}) {
                for (float sz : {-1.0f, 1.0f}) {
                    const float px = cx + sx * (kHalfW * 0.95f);
                    const float pz = cz + sz * (kHalfD * 0.95f);
                    mb.addBox({px - 0.0028f, 0.124f, pz - 0.0034f},
                              {px + 0.0028f, 0.495f, pz + 0.0034f}, goldTrim * 0.92f, 0.2f, 2.0f, 0.50f, 0.96f, false, inB);
                }
            }
            // Top Vitrine Canopy Frame & Glowing Warm-White Museum Spotlight Panel!
            mb.addBox({cx - kHalfW * 1.05f, 0.495f, cz - kHalfD * 1.05f},
                      {cx + kHalfW * 1.05f, 0.525f, cz + kHalfD * 1.05f}, plinthObs, 1.0f, 1.0f, 0.64f, 0.96f, true, inB);
            mb.addBox({cx - kHalfW * 0.98f, 0.492f, cz - kHalfD * 0.98f},
                      {cx + kHalfW * 0.98f, 0.498f, cz + kHalfD * 0.98f}, goldTrim, 1.0f, 1.0f, 0.52f, 0.98f, true, inB);
            mb.addBox({cx - kHalfW * 0.68f, 0.486f, cz - kHalfD * 0.68f},
                      {cx + kHalfW * 0.68f, 0.494f, cz + kHalfD * 0.68f}, warmLed, 1.0f, 1.0f, 1.00f, 1.00f, true, inB);
        }
    }

    // 5. Sleek Gold & Cyan Museum Accent Trim along Perimeter Walls + West Hall of Legends Crest Panel!
    mb.addBox({-0.46f, 0.62f, -0.478f}, {0.46f, 0.645f, -0.470f}, goldTrim, 6.0f, 0.1f, 0.65f, 1.0f, false, inB);
    mb.addBox({-0.46f, 0.62f,  0.470f}, {0.46f, 0.645f,  0.478f}, goldTrim, 6.0f, 0.1f, 0.65f, 1.0f, false, inB);
    mb.addBox({-0.478f, 0.24f, -0.18f}, {-0.468f, 0.68f,  0.18f}, plinthObs, 1.0f, 2.0f, 0.68f, 0.96f, false, inB);
    mb.addBox({-0.470f, 0.26f, -0.16f}, {-0.464f, 0.66f,  0.16f}, goldTrim,  1.0f, 2.0f, 0.52f, 0.98f, false, inB);
    mb.addBox({-0.466f, 0.30f, -0.13f}, {-0.461f, 0.62f,  0.13f}, cyanGlow,  1.0f, 2.0f, 1.00f, 1.00f, false, inB);

    // 6. East Elevator Arrival Pad Frame (x_norm = +0.333 -> matches Surface Elevator at x = -126.0!)
    mb.addBox({0.285f, 0.016f, -0.095f}, {0.385f, 0.024f,  0.095f}, hazardYel, 1.0f, 1.0f, 0.88f, 0.98f, false, inB);
    mb.addBox({0.295f, 0.024f, -0.085f}, {0.375f, 0.028f,  0.085f}, steelRib,  1.0f, 1.0f, 0.80f, 0.94f, false, inB);
    return std::move(mb.data);
}

// Sculpted Shaggy Three-Toed City Sloth (Mode 4 quadruped articulated slow-amble!)
MeshData buildAnimalSloth() {
    MeshBuilder mb;
    const Vec3 furMid{0.46f, 0.39f, 0.32f};
    const Vec3 furDark{0.31f, 0.26f, 0.21f};
    const Vec3 faceCream{0.86f, 0.81f, 0.72f};
    const Vec3 eyeBand{0.20f, 0.16f, 0.13f};
    const Vec3 noseDark{0.10f, 0.09f, 0.09f};
    const Vec3 clawIvory{0.88f, 0.84f, 0.74f};

    const Vec4 bodyB = animalBone(0, 0.45f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 0.52f, 0.32f, 1.0f);
    const Vec4 tailB = animalBone(6, 0.44f, -0.34f, 0.8f);

    // Rounded shaggy sloth torso & fuzzy hunched back
    mb.addEllipsoid({0.0f, 0.44f,  0.00f}, {0.24f, 0.22f, 0.38f}, 9, 12, furMid,  0.03f, 6101u, 0.72f, 0.96f, bodyB);
    mb.addEllipsoid({0.0f, 0.52f,  0.10f}, {0.20f, 0.16f, 0.24f}, 7, 10, furDark, 0.025f,6102u, 0.74f, 0.96f, bodyB);
    // Stubby fuzzy sloth tail
    mb.addEllipsoid({0.0f, 0.42f, -0.38f}, {0.065f, 0.065f, 0.09f}, 6, 8, furDark, 0.01f, 6103u, 0.74f, 0.94f, tailB);

    // Cute rounded sloth head, pale cream face mask, iconic dark eye patches & button nose!
    mb.addEllipsoid({0.0f, 0.55f, 0.38f}, {0.165f, 0.150f, 0.155f}, 8, 12, furMid,    0.015f, 6104u, 0.78f, 0.98f, headB);
    mb.addEllipsoid({0.0f, 0.54f, 0.45f}, {0.132f, 0.115f, 0.092f}, 8, 10, faceCream, 0.0f,   1u,    0.88f, 1.00f, headB);
    mb.addEllipsoid({0.0f, 0.52f, 0.535f},{0.032f, 0.024f, 0.024f}, 6, 8,  noseDark,  0.0f,   1u,    0.90f, 1.00f, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.068f, 0.56f, 0.505f}, {0.044f, 0.028f, 0.028f}, 6, 8, eyeBand,  0.0f, 1u, 0.84f, 0.98f, headB);
        mb.addEllipsoid({sx * 0.066f, 0.565f,0.526f}, {0.016f, 0.016f, 0.016f}, 5, 6, noseDark, 0.0f, 1u, 0.92f, 1.00f, headB);
    }

    // 4 Long Lanky Reaching Sloth Limbs + 3 Curved Pale Claws on every paw!
    struct SlothLimb { int part; float x, z, lenY; };
    const SlothLimb limbs[4] = {
        {1, -0.22f,  0.22f, 0.46f}, // Front-Left (extra long!)
        {2,  0.22f,  0.22f, 0.46f}, // Front-Right
        {3, -0.20f, -0.22f, 0.40f}, // Back-Left
        {4,  0.20f, -0.22f, 0.40f}  // Back-Right
    };
    for (const auto& lm : limbs) {
        Vec4 bTop = animalBone(lm.part, lm.lenY, lm.z, 0.15f);
        Vec4 bBot = animalBone(lm.part, lm.lenY, lm.z, 1.00f);
        float outX = (lm.x < 0.0f ? -0.08f : 0.08f);
        mb.addCylinder({lm.x, lm.lenY, lm.z}, {lm.x + outX, 0.06f, lm.z + 0.06f}, 0.072f, 0.052f, 8, furDark, true, true, 0.72f, 0.94f, 1.0f, bTop, bBot);
        // 3 iconic curved three-toed sloth claws!
        for (float cx : {-0.028f, 0.0f, 0.028f}) {
            mb.addCylinder({lm.x + outX + cx, 0.06f, lm.z + 0.06f},
                           {lm.x + outX + cx, 0.01f, lm.z + 0.16f}, 0.012f, 0.004f, 5, clawIvory, false, true, 0.86f, 1.00f, 1.0f, bBot, bBot);
        }
    }
    return std::move(mb.data);
}

// Grand Theft City Academy School (scaled to {38m, 16m, 26m}, walk-in furnished classrooms + clock bell tower!)
MeshData buildSchoolBuilding() {
    MeshBuilder mb;
    const Vec3 brickWarm{0.68f, 0.25f, 0.18f};
    const Vec3 limestone{0.92f, 0.89f, 0.82f};
    const Vec3 roofSlate{0.22f, 0.25f, 0.30f};
    const Vec3 schoolYel{0.98f, 0.80f, 0.12f};
    const Vec3 goldBell{0.94f, 0.76f, 0.24f};
    const Vec3 floorTile{0.84f, 0.82f, 0.76f};
    const Vec3 deskWood{0.72f, 0.52f, 0.30f};
    const Vec3 chalkGreen{0.12f, 0.34f, 0.18f};
    const Vec3 wallCream{0.95f, 0.93f, 0.88f};
    const Vec3 ledWhite{1.00f, 0.98f, 0.92f};
    const Vec4 trim = solidTrimBone();
    const Vec4 inB  = indoorBone();

    // 1. Exterior Ground-Floor Walk-In Brick Shell (y in [0.0, 0.42], wide school entrance doorHalfW = 0.16!)
    addExteriorGroundFloorWalls(mb, -0.49f, 0.49f, -0.49f, 0.48f, 0.456f, 0.00f, 0.42f, 0.16f,
                                brickWarm, 4.0f, 4.0f, 1.2f, rigidBone(), limestone, 0.76f, 0.96f);
    // Cream limestone entrance portico columns & triangular pediment
    for (float cx : {-0.20f, -0.14f, 0.14f, 0.20f}) {
        mb.addCylinder({cx, 0.00f, 0.54f}, {cx, 0.42f, 0.54f}, 0.018f, 0.016f, 10, limestone, false, false, 0.82f, 0.98f, 1.0f, trim, trim);
    }
    mb.addBox({-0.24f, 0.40f, 0.47f}, {0.24f, 0.46f, 0.57f}, limestone, 2.0f, 0.4f, 0.86f, 0.98f, true, trim);
    mb.addBox({-0.21f, 0.46f, 0.48f}, {0.21f, 0.50f, 0.56f}, schoolYel, 1.5f, 0.2f, 0.92f, 1.00f, true, trim);

    // 2. Upper Classroom Story (y in [0.42..0.76], illuminated classroom windows!) & Slate Roof + Bell Clock Tower!
    mb.addBox({-0.505f, 0.41f, -0.505f}, {0.505f, 0.44f, 0.500f}, limestone, 4.0f, 0.2f, 0.84f, 0.98f, true, trim);
    mb.addArchitecturalBox({-0.485f, 0.44f, -0.485f}, {0.485f, 0.74f, 0.485f}, brickWarm, 4.0f, 3.0f, 2.0f, 0.78f, 0.96f);
    mb.addBox({-0.510f, 0.74f, -0.510f}, {0.510f, 0.775f, 0.510f}, limestone, 4.0f, 0.2f, 0.86f, 0.98f, true, trim);
    mb.addFrustum(0.0f, 0.0f, 0.775f, 0.865f, 0.50f, 0.50f, 0.36f, 0.34f, roofSlate, 3.0f, 1.0f, 0.78f, 0.96f, true, false, trim);

    // Iconic Rooftop White School Bell & Clock Cupola Tower (y in [0.85..1.00])!
    mb.addBox({-0.085f, 0.84f, -0.085f}, {0.085f, 0.935f, 0.085f}, limestone, 1.0f, 1.0f, 0.86f, 0.98f, false, trim);
    // Clock faces on front & back of tower
    mb.addEllipsoid({0.0f, 0.895f,  0.088f}, {0.042f, 0.032f, 0.008f}, 6, 10, ledWhite, 0.0f, 1u, 0.96f, 1.0f, trim);
    mb.addEllipsoid({0.0f, 0.895f, -0.088f}, {0.042f, 0.032f, 0.008f}, 6, 10, ledWhite, 0.0f, 1u, 0.96f, 1.0f, trim);
    mb.addFrustum(0.0f, 0.0f, 0.935f, 0.985f, 0.095f, 0.095f, 0.012f, 0.012f, goldBell, 1.0f, 0.5f, 0.92f, 1.00f, true, false, trim);
    mb.addCylinder({0.0f, 0.980f, 0.0f}, {0.0f, 1.000f, 0.0f}, 0.008f, 0.003f, 6, goldBell, false, true, 0.95f, 1.0f, 1.0f, trim, trim);

    // 3. Walk-In Furnished School Classrooms (ALL indoorBone -> 100% dry in rain!)
    const float ix0 = -0.462f, ix1 = 0.462f, iz0 = -0.462f, iz1 = 0.454f;
    const float fy = 0.0075f, cy = 0.39f, wt = 0.018f;
    mb.addBox({ix0 - wt, 0.001f, iz0 - wt}, {ix1 + wt, fy, iz1 + wt}, floorTile, 6.0f, 6.0f, 0.84f, 0.98f, false, inB);
    mb.addBox({ix0 - wt, cy, iz0 - wt}, {ix1 + wt, 0.41f, iz1 + wt}, wallCream, 4.0f, 4.0f, 0.88f, 0.98f, true, inB);
    mb.addBox({ix0 - wt, fy, iz0 - wt}, {ix1 + wt, cy, iz0}, wallCream, 3.0f, 1.5f, 0.80f, 0.96f, false, inB);
    mb.addBox({ix0 - wt, fy, iz0}, {ix0, cy, iz1}, wallCream * 0.96f, 3.0f, 1.5f, 0.80f, 0.96f, false, inB);
    mb.addBox({ix1, fy, iz0}, {ix1 + wt, cy, iz1}, wallCream * 0.96f, 3.0f, 1.5f, 0.80f, 0.96f, false, inB);
    mb.addBox({ix0 - wt, fy, iz1}, {-0.16f, cy, iz1 + wt}, wallCream * 0.95f, 1.2f, 1.5f, 0.80f, 0.96f, false, inB);
    mb.addBox({ 0.16f, fy, iz1}, {ix1 + wt, cy, iz1 + wt}, wallCream * 0.95f, 1.2f, 1.5f, 0.80f, 0.96f, false, inB);

    // Twin Forest-Green Wall Chalkboards + Wooden Frames along the North wall (Left & Right Classrooms)
    for (float bx : {-0.26f, 0.26f}) {
        mb.addBox({bx - 0.14f, fy + 0.075f, iz0 + 0.004f}, {bx + 0.14f, fy + 0.215f, iz0 + 0.014f}, deskWood,   1.0f, 0.6f, 0.80f, 0.94f, false, inB);
        mb.addBox({bx - 0.13f, fy + 0.085f, iz0 + 0.012f}, {bx + 0.13f, fy + 0.205f, iz0 + 0.019f}, chalkGreen, 1.0f, 0.6f, 0.78f, 0.92f, false, inB);
        // Teacher's desk in front of each chalkboard
        mb.addBox({bx - 0.06f, fy, iz0 + 0.08f}, {bx + 0.06f, fy + 0.055f, iz0 + 0.15f}, deskWood * 0.85f, 0.6f, 0.4f, 0.76f, 0.92f, false, inB);
        // 2x3 rows of wooden student desks & chairs in each classroom!
        for (int r = 0; r < 2; ++r) {
            for (int c = -1; c <= 1; ++c) {
                float dx = bx + float(c) * 0.085f;
                float dz = iz0 + 0.26f + float(r) * 0.16f;
                mb.addBox({dx - 0.028f, fy + 0.036f, dz - 0.028f}, {dx + 0.028f, fy + 0.048f, dz + 0.028f}, deskWood, 0.4f, 0.4f, 0.84f, 0.96f, true, inB);
                mb.addBox({dx - 0.022f, fy, dz - 0.022f}, {dx + 0.022f, fy + 0.036f, dz + 0.022f}, roofSlate, 0.4f, 0.4f, 0.72f, 0.88f, false, inB);
            }
        }
    }
    // Bright fluorescent ceiling light panels inside the school
    for (float lx : {-0.26f, 0.0f, 0.26f}) {
        mb.addBox({lx - 0.06f, cy - 0.012f, -0.05f}, {lx + 0.06f, cy, 0.15f}, ledWhite, 1.0f, 1.0f, 1.00f, 1.00f, true, inB);
    }

    return std::move(mb.data);
}

// Sleek Sci-Fi Pulse Laser Gun (facing +Z, titanium/gunmetal receiver + glowing cyan energy coils & emitter!)
MeshData buildWeaponLaserGun() {
    MeshBuilder mb;
    const Vec3 bodyWhite{0.86f, 0.89f, 0.94f};
    const Vec3 gunmetal{0.18f, 0.20f, 0.25f};
    const Vec3 copperCoil{0.82f, 0.48f, 0.20f};
    const Vec3 plasmaCyan{0.14f, 0.96f, 1.00f};

    // Main futuristic receiver chassis & ergonomic rear stock + pistol grip
    mb.addBox({-0.055f, -0.045f, -0.22f}, {0.055f, 0.065f, 0.30f}, bodyWhite, 1.0f, 0.6f, 0.82f, 0.98f, true);
    mb.addBox({-0.042f, -0.065f, -0.36f}, {0.042f, 0.042f, -0.20f}, gunmetal,  0.6f, 0.5f, 0.76f, 0.94f, true);
    mb.addBox({-0.028f, -0.175f, -0.14f}, {0.028f, -0.040f, -0.06f}, gunmetal, 0.4f, 0.5f, 0.74f, 0.92f, true);
    // Glowing underside energy cell battery pack
    mb.addBox({-0.036f, -0.105f,  0.04f}, {0.036f, -0.042f, 0.22f}, plasmaCyan, 0.6f, 0.4f, 1.00f, 1.00f, true);

    // Twin upper/lower rail barrels + 3 glowing cyan plasma accelerator coils + copper cooling rings!
    mb.addCylinder({0.0f, 0.022f, 0.28f}, {0.0f, 0.022f, 0.74f}, 0.026f, 0.020f, 10, gunmetal, false, true, 0.80f, 0.96f);
    mb.addCylinder({0.0f,-0.022f, 0.28f}, {0.0f,-0.022f, 0.66f}, 0.018f, 0.015f, 8,  gunmetal, false, true, 0.78f, 0.94f);
    for (float cz : {0.36f, 0.48f, 0.60f}) {
        mb.addCylinder({0.0f, 0.008f, cz - 0.022f}, {0.0f, 0.008f, cz + 0.022f}, 0.036f, 0.036f, 10, copperCoil, true, true, 0.86f, 1.00f);
        mb.addCylinder({0.0f, 0.008f, cz + 0.024f}, {0.0f, 0.008f, cz + 0.056f}, 0.030f, 0.030f, 10, plasmaCyan, true, true, 1.00f, 1.00f);
    }
    // Glowing plasma emitter nozzle tip & top holographic rail optic!
    mb.addEllipsoid({0.0f, 0.022f, 0.745f}, {0.024f, 0.024f, 0.032f}, 6, 8, plasmaCyan, 0.0f, 1u, 1.00f, 1.00f);
    mb.addBox({-0.026f, 0.065f, -0.04f}, {0.026f, 0.105f, 0.14f}, gunmetal,   0.4f, 0.4f, 0.80f, 0.96f, true);
    mb.addBox({-0.018f, 0.078f,  0.02f}, {0.018f, 0.098f, 0.12f}, plasmaCyan, 0.3f, 0.3f, 1.00f, 1.00f, false);
    return std::move(mb.data);
}

// ============================================================================
// 12. Centered Unit Cube [-0.5..+0.5]^3 for Deferred OBB Decal Projection
// ============================================================================
// ============================================================================
// 11e. Rideable Fire-Breathing Dragon (Body + Articulated Left/Right Wings + Fireball)
//      Real-world meters, facing +Z, ~12.5m nose-to-tail, ~17m wingspan!
// ============================================================================
MeshData buildDragonBody() {
    MeshBuilder mb;
    const Vec3 scaleCrimson{0.62f, 0.09f, 0.08f};
    const Vec3 scaleDark{0.34f, 0.06f, 0.07f};
    const Vec3 bellyGold{0.84f, 0.58f, 0.22f};
    const Vec3 hornObsidian{0.11f, 0.10f, 0.12f};
    const Vec3 clawIvory{0.92f, 0.88f, 0.78f};
    const Vec3 eyeAmber{1.00f, 0.84f, 0.14f};
    const Vec3 fireCore{1.00f, 0.46f, 0.08f};
    const Vec3 saddleLeather{0.26f, 0.15f, 0.09f};
    const Vec4 trim = solidTrimBone();

    // 1. Muscular Armored Dragon Torso, Broad Chest & Segmented Golden Underbelly Plates
    mb.addEllipsoid({0.0f, 1.88f,  0.65f}, {1.28f, 1.05f, 1.85f}, 10, 14, scaleCrimson, 0.03f, 7101u, 0.74f, 0.96f, trim);
    mb.addEllipsoid({0.0f, 1.72f, -0.75f}, {1.02f, 0.86f, 1.45f}, 9,  12, scaleDark,    0.03f, 7102u, 0.72f, 0.94f, trim);
    mb.addEllipsoid({0.0f, 2.08f,  1.25f}, {1.12f, 0.85f, 1.05f}, 8,  12, scaleCrimson * 1.08f, 0.02f, 7103u, 0.78f, 0.98f, trim);
    // Golden armored belly plates along underside
    for (int p = 0; p < 6; ++p) {
        float pz = lerpf(-1.55f, 1.95f, float(p) / 5.0f);
        float pw = lerpf(0.52f, 0.88f, std::sin(float(p) / 5.0f * PI) * 0.7f + 0.3f);
        mb.addEllipsoid({0.0f, 1.02f + float(p) * 0.06f, pz}, {pw, 0.28f, 0.44f}, 6, 10, bellyGold, 0.0f, 1u, 0.76f, 0.96f, trim);
    }

    // Rider's Leather & Brass Dragon Saddle nestled between the shoulder blades (z = +0.55, y = 2.75)
    mb.addBox({-0.54f, 2.68f, -0.05f}, {0.54f, 2.94f, 1.05f}, saddleLeather, 1.0f, 1.0f, 0.76f, 0.94f, false, trim);
    mb.addBox({-0.58f, 2.92f,  0.88f}, {0.58f, 3.22f, 1.12f}, bellyGold * 0.85f, 0.6f, 0.4f, 0.84f, 0.98f, false, trim);
    mb.addBox({-0.56f, 2.92f, -0.14f}, {0.56f, 3.16f, 0.08f}, saddleLeather * 0.85f, 0.6f, 0.4f, 0.78f, 0.94f, false, trim);

    // 2. Sinuous S-Curved Armored Neck sweeping up to Fierce Horned Skull
    const Vec3 neckPts[4] = {
        {0.0f, 2.15f, 1.85f},
        {0.0f, 2.62f, 2.75f},
        {0.0f, 3.18f, 3.55f},
        {0.0f, 3.36f, 4.25f}
    };
    const float neckR[4] = {0.74f, 0.58f, 0.48f, 0.44f};
    for (int s = 0; s < 3; ++s) {
        mb.addCylinder(neckPts[s], neckPts[s + 1], neckR[s], neckR[s + 1], 10, scaleCrimson, false, false, 0.76f, 0.96f, 1.0f, trim, trim);
        Vec3 mid = (neckPts[s] + neckPts[s + 1]) * 0.5f;
        mb.addEllipsoid(mid + Vec3{0.0f, -neckR[s] * 0.62f, 0.08f}, {neckR[s] * 0.72f, 0.24f, 0.48f}, 6, 8, bellyGold, 0.0f, 1u, 0.80f, 0.98f, trim);
    }

    // 3. Sculpted Horned Dragon Skull, Open Fire-Lit Jaws, Ivory Fangs & Glowing Amber Eyes!
    const Vec3 headC{0.0f, 3.38f, 4.45f};
    mb.addEllipsoid(headC, {0.58f, 0.48f, 0.72f}, 9, 12, scaleCrimson * 1.05f, 0.02f, 7104u, 0.80f, 0.98f, trim);
    // Upper snout & flared nostrils extending to z = +5.70
    mb.addCylinder({0.0f, 3.44f, 4.68f}, {0.0f, 3.32f, 5.68f}, 0.44f, 0.26f, 10, scaleCrimson, false, true, 0.80f, 0.98f, 1.0f, trim, trim);
    mb.addEllipsoid({0.0f, 3.42f, 5.56f}, {0.28f, 0.16f, 0.20f}, 6, 8, scaleDark, 0.0f, 1u, 0.78f, 0.96f, trim);
    // Open lower jaw angled downward + glowing molten fire throat core inside mouth!
    mb.addCylinder({0.0f, 3.04f, 4.42f}, {0.0f, 2.74f, 5.52f}, 0.36f, 0.18f, 10, scaleDark, false, true, 0.74f, 0.94f, 1.0f, trim, trim);
    mb.addEllipsoid({0.0f, 3.12f, 4.92f}, {0.24f, 0.18f, 0.36f}, 6, 8, fireCore, 0.0f, 1u, 1.00f, 1.00f, trim);
    // Sharp ivory dragon fangs along upper & lower jaws
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.22f, 3.24f, 5.42f}, {sx * 0.20f, 2.98f, 5.46f}, 0.055f, 0.008f, 6, clawIvory, false, true, 0.92f, 1.00f, 1.0f, trim, trim);
        mb.addCylinder({sx * 0.28f, 3.28f, 5.12f}, {sx * 0.26f, 3.08f, 5.15f}, 0.045f, 0.008f, 6, clawIvory, false, true, 0.92f, 1.00f, 1.0f, trim, trim);
        mb.addCylinder({sx * 0.18f, 2.86f, 5.34f}, {sx * 0.16f, 3.04f, 5.36f}, 0.042f, 0.008f, 6, clawIvory, false, true, 0.92f, 1.00f, 1.0f, trim, trim);
        // Fierce brow ridge + glowing amber dragon eyes
        mb.addBox({sx * 0.32f - 0.12f, 3.60f, 4.46f}, {sx * 0.32f + 0.12f, 3.74f, 4.92f}, scaleDark, 0.4f, 0.4f, 0.78f, 0.96f, false, trim);
        mb.addEllipsoid({sx * 0.42f, 3.50f, 4.74f}, {0.11f, 0.09f, 0.13f}, 6, 8, eyeAmber, 0.0f, 1u, 1.00f, 1.00f, trim);
        // Twin massive curved obsidian crown horns sweeping backward!
        Vec3 h0{sx * 0.34f, 3.68f, 4.22f};
        Vec3 h1{sx * 0.68f, 4.18f, 3.45f};
        Vec3 h2{sx * 0.88f, 4.48f, 2.52f};
        mb.addCylinder(h0, h1, 0.14f, 0.09f, 8, hornObsidian, false, false, 0.76f, 0.96f, 1.0f, trim, trim);
        mb.addCylinder(h1, h2, 0.09f, 0.015f, 8, hornObsidian, false, true, 0.82f, 1.00f, 1.0f, trim, trim);
        // Cheek frill spikes
        mb.addCylinder({sx * 0.48f, 3.24f, 4.18f}, {sx * 0.92f, 3.28f, 3.62f}, 0.08f, 0.012f, 6, hornObsidian, false, true, 0.78f, 0.98f, 1.0f, trim, trim);
    }

    // 4. Serrated Obsidian Dorsal Ridge Spines running from Neck through Back & Tail
    for (int sp = 0; sp < 10; ++sp) {
        float u = float(sp) / 9.0f;
        float sz = lerpf(3.85f, -5.40f, u);
        float sy = (sz > 1.8f) ? lerpf(2.75f, 3.65f, clampf((sz - 1.8f) / 2.2f, 0.0f, 1.0f))
                               : ((sz > -1.8f) ? (2.68f - std::abs(sz - 0.3f) * 0.15f)
                                               : lerpf(2.20f, 1.15f, clampf((-1.8f - sz) / 3.8f, 0.0f, 1.0f)));
        float sh = (sz > 0.0f && sz < 1.3f) ? 0.22f : lerpf(0.55f, 0.28f, u); // Low over saddle seat!
        mb.addCylinder({0.0f, sy, sz}, {0.0f, sy + sh, sz - 0.24f}, 0.10f, 0.012f, 6, hornObsidian, false, true, 0.76f, 0.98f, 1.0f, trim, trim);
    }

    // 5. Long Sweeping 5-Segment Whip Tail + Barbed Obsidian Arrowhead Tail Fin (z = -1.6m -> -7.0m!)
    const Vec3 tailPts[6] = {
        {0.0f, 1.65f, -1.65f},
        {0.0f, 1.48f, -2.85f},
        {0.0f, 1.34f, -4.05f},
        {0.0f, 1.24f, -5.15f},
        {0.0f, 1.20f, -6.15f},
        {0.0f, 1.24f, -6.95f}
    };
    const float tailR[6] = {0.72f, 0.52f, 0.38f, 0.26f, 0.17f, 0.08f};
    for (int t = 0; t < 5; ++t) {
        mb.addCylinder(tailPts[t], tailPts[t + 1], tailR[t], tailR[t + 1], 9, (t & 1) ? scaleDark : scaleCrimson, false, false, 0.74f, 0.96f, 1.0f, trim, trim);
    }
    // Barbed spade tail fin at tip
    Vec3 tip = tailPts[5];
    Vec3 tBase = tailPts[4];
    Vec3 tTip = tip + Vec3{0.0f, 0.05f, -0.95f};
    Vec3 tL = tip + Vec3{-0.68f, 0.02f, -0.18f};
    Vec3 tR = tip + Vec3{ 0.68f, 0.02f, -0.18f};
    mb.addTri(tBase, tL, tTip, {0.5f,0}, {0,0.5f}, {0.5f,1}, hornObsidian, 0.78f, 0.88f, 0.96f, {0, 1, 0}, trim);
    mb.addTri(tBase, tTip, tR, {0.5f,0}, {0.5f,1}, {1,0.5f}, hornObsidian, 0.78f, 0.96f, 0.88f, {0, 1, 0}, trim);
    mb.addTri(tBase, tTip, tL, {0.5f,0}, {0.5f,1}, {0,0.5f}, hornObsidian, 0.72f, 0.88f, 0.80f, {0,-1, 0}, trim);
    mb.addTri(tBase, tR, tTip, {0.5f,0}, {1,0.5f}, {0.5f,1}, hornObsidian, 0.72f, 0.80f, 0.88f, {0,-1, 0}, trim);

    // 6. 4 Powerful Muscular Clawed Draconic Legs grounded at y = 0.0m!
    struct LegAnchor { float sx, zTop, zMid, zFoot; };
    const LegAnchor legs[4] = {
        {-1.0f,  1.45f,  1.62f,  1.88f},
        { 1.0f,  1.45f,  1.62f,  1.88f},
        {-1.0f, -1.25f, -1.58f, -1.18f},
        { 1.0f, -1.25f, -1.58f, -1.18f}
    };
    for (const auto& lg : legs) {
        Vec3 hip{lg.sx * 0.98f, 1.48f, lg.zTop};
        Vec3 knee{lg.sx * 1.24f, 0.82f, lg.zMid};
        Vec3 ankle{lg.sx * 1.18f, 0.22f, lg.zFoot};
        mb.addEllipsoid(hip, {0.42f, 0.52f, 0.52f}, 7, 10, scaleDark, 0.02f, 7105u, 0.74f, 0.94f, trim);
        mb.addCylinder(hip, knee, 0.34f, 0.24f, 8, scaleCrimson, false, true, 0.74f, 0.94f, 1.0f, trim, trim);
        mb.addCylinder(knee, ankle, 0.24f, 0.19f, 8, scaleDark, false, true, 0.72f, 0.92f, 1.0f, trim, trim);
        mb.addEllipsoid({ankle.x, 0.14f, ankle.z + 0.18f}, {0.28f, 0.14f, 0.34f}, 6, 8, scaleDark, 0.0f, 1u, 0.70f, 0.90f, trim);
        // 3 Curved Ivory Talons per foot
        for (float tc : {-0.18f, 0.0f, 0.18f}) {
            mb.addCylinder({ankle.x + tc, 0.14f, ankle.z + 0.38f},
                           {ankle.x + tc * 1.2f, 0.02f, ankle.z + 0.72f}, 0.055f, 0.010f, 6, clawIvory, false, true, 0.88f, 1.00f, 1.0f, trim, trim);
        }
    }
    return std::move(mb.data);
}

// Articulated Dragon Wing (pivoted cleanly at shoulder socket (0,0,0), extends 7.6m along -X or +X!)
MeshData buildDragonWing(bool isRight) {
    MeshBuilder mb;
    const float sx = isRight ? 1.0f : -1.0f;
    const Vec3 boneCrimson{0.48f, 0.08f, 0.08f};
    const Vec3 boneDark{0.24f, 0.06f, 0.07f};
    const Vec3 membTop{0.58f, 0.11f, 0.09f};
    const Vec3 membGlow{0.84f, 0.26f, 0.08f}; // Warm ember-lit underside leathery membrane!
    const Vec3 clawIvory{0.92f, 0.88f, 0.78f};
    const Vec4 trim = solidTrimBone();

    // Primary Wing Arm Skeleton: Shoulder (0,0,0) -> Elbow -> Wrist (with wicked wingtip claw!)
    const Vec3 pShoulder{0.0f, 0.0f, 0.0f};
    const Vec3 pElbow{sx * 2.45f, 0.48f, -0.45f};
    const Vec3 pWrist{sx * 5.25f, 1.15f,  0.55f};
    mb.addCylinder(pShoulder, pElbow, 0.28f, 0.21f, 8, boneCrimson, true, true, 0.76f, 0.96f, 1.0f, trim, trim);
    mb.addCylinder(pElbow,    pWrist, 0.21f, 0.15f, 8, boneCrimson, true, true, 0.78f, 0.98f, 1.0f, trim, trim);
    // Sharp curved wing-thumb claw projecting forward from wrist
    mb.addCylinder(pWrist, pWrist + Vec3{sx * 0.25f, 0.35f, 0.78f}, 0.09f, 0.015f, 6, clawIvory, false, true, 0.90f, 1.00f, 1.0f, trim, trim);

    // 4 Long Fanned Wing Bone Phalanges radiating from Wrist out to 7.8m tip & sweeping back 4.8m!
    const Vec3 fingerTips[4] = {
        {sx * 7.85f, 1.25f, -0.25f}, // Leading tip phalange (7.85m half-span!)
        {sx * 7.15f, 0.65f, -2.55f}, // Outer-mid phalange
        {sx * 5.35f, 0.20f, -4.15f}, // Inner-mid phalange
        {sx * 2.95f,-0.15f, -4.55f}  // Trailing inner phalange
    };
    const Vec3 flankAnchor{sx * 0.22f, -0.35f, -2.65f};

    for (int f = 0; f < 4; ++f) {
        mb.addCylinder(pWrist, fingerTips[f], 0.10f, 0.035f, 7, boneDark, true, true, 0.76f, 0.96f, 1.0f, trim, trim);
    }

    // Helper for double-sided taut leathery wing membrane triangle (crimson top + warm ember-lit underside!)
    auto addMembraneTri = [&](const Vec3& a, const Vec3& b, const Vec3& c) {
        Vec3 n = cross(b - a, c - a);
        if (n.y < 0.0f) {
            mb.addTri(a, c, b, {0,0}, {1,0}, {0.5f,1}, membTop,  0.76f, 0.92f, 0.86f, Vec3(0.0f), trim);
            mb.addTri(a, b, c, {0,0}, {0.5f,1}, {1,0}, membGlow, 0.82f, 0.96f, 0.90f, Vec3(0.0f), trim);
        } else {
            mb.addTri(a, b, c, {0,0}, {1,0}, {0.5f,1}, membTop,  0.76f, 0.92f, 0.86f, Vec3(0.0f), trim);
            mb.addTri(a, c, b, {0,0}, {0.5f,1}, {1,0}, membGlow, 0.82f, 0.96f, 0.90f, Vec3(0.0f), trim);
        }
    };

    // 3 Fanned Webbing Panels between the 4 Wing Phalanges + Inner Patagium connecting Wing to Dragon Flank!
    addMembraneTri(pWrist, fingerTips[0], fingerTips[1]);
    addMembraneTri(pWrist, fingerTips[1], fingerTips[2]);
    addMembraneTri(pWrist, fingerTips[2], fingerTips[3]);
    addMembraneTri(pWrist, fingerTips[3], pElbow);
    addMembraneTri(pElbow, fingerTips[3], flankAnchor);
    addMembraneTri(pElbow, flankAnchor,   pShoulder);

    return std::move(mb.data);
}

// Blazing Dragon Fireball Projectile (white-gold molten core + swept solar flame fins!)
MeshData buildFireball() {
    MeshBuilder mb;
    const Vec3 coreWhite{1.00f, 0.96f, 0.72f};
    const Vec3 flameGold{1.00f, 0.62f, 0.14f};
    const Vec3 flameRed{0.98f, 0.22f, 0.05f};
    const Vec4 trim = solidTrimBone();

    mb.addEllipsoid({0.0f, 0.0f,  0.12f}, {0.52f, 0.52f, 0.62f}, 8, 12, coreWhite, 0.08f, 7201u, 1.0f, 1.0f, trim);
    mb.addEllipsoid({0.0f, 0.0f, -0.18f}, {0.64f, 0.64f, 0.78f}, 7, 10, flameGold, 0.14f, 7202u, 1.0f, 1.0f, trim);
    mb.addCylinder({0.0f, 0.0f, -0.25f}, {0.0f, 0.0f, -1.65f}, 0.46f, 0.04f, 8, flameRed, false, true, 1.0f, 1.0f, 1.0f, trim, trim);
    return std::move(mb.data);
}

MeshData buildDecalCube() {
    MeshBuilder mb;
    mb.addBox({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f},
              1.0f, 1.0f, 1.0f, 1.0f, true);
    return std::move(mb.data);
}

} // namespace

// ============================================================================
// Cave Bat (Scalloped Leathery Wings + Pointed Ears + GPU Wing-Flap Skinning!)
// ============================================================================
MeshData buildCaveBat() {
    MeshBuilder mb;
    const Vec3 furDark{0.14f, 0.12f, 0.14f};
    const Vec3 furBelly{0.22f, 0.18f, 0.19f};
    const Vec3 wingLeather{0.18f, 0.14f, 0.17f};
    const Vec3 wingFinger{0.10f, 0.08f, 0.10f};
    const Vec3 eyeGlow{0.92f, 0.52f, 0.14f};
    const Vec4 bodyB = animalBone(0, 0.18f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(3, 0.20f, 0.11f, 1.0f);

    // Compact furry nocturnal bat body + tiny tail membrane
    mb.addEllipsoid({0.0f, 0.18f, 0.00f}, {0.068f, 0.062f, 0.135f}, 8, 10, furDark, 0.006f, 941u, 0.80f, 1.0f, bodyB);
    mb.addEllipsoid({0.0f, 0.155f, 0.01f}, {0.052f, 0.040f, 0.105f}, 6, 8, furBelly, 0.0f, 1u, 0.78f, 0.96f, bodyB);
    // Pointed bat head, snout, twin tall pointed ears & tiny glowing amber eyes
    mb.addEllipsoid({0.0f, 0.205f, 0.125f}, {0.052f, 0.048f, 0.060f}, 8, 10, furDark, 0.0f, 1u, 0.84f, 1.0f, headB);
    mb.addCylinder({0.0f, 0.196f, 0.17f}, {0.0f, 0.190f, 0.215f}, 0.022f, 0.010f, 6, furBelly, false, true, 0.85f, 1.0f, 1.0f, headB, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.032f, 0.235f, 0.115f}, {sx * 0.052f, 0.305f, 0.128f}, 0.018f, 0.003f, 5, furDark, false, true, 0.86f, 1.0f, 1.0f, headB, headB);
        mb.addEllipsoid({sx * 0.028f, 0.216f, 0.168f}, {0.011f, 0.011f, 0.011f}, 5, 6, eyeGlow, 0.0f, 1u, 1.0f, 1.0f, headB);
        // Tiny rear gripping feet (for hanging upside down from cave roofs!)
        mb.addCylinder({sx * 0.024f, 0.155f, -0.12f}, {sx * 0.026f, 0.135f, -0.18f}, 0.008f, 0.005f, 5, wingFinger, false, true, 0.8f, 1.0f, 1.0f, bodyB, bodyB);
    }
    // Tail uropatagium V-membrane
    mb.addQuad({-0.035f, 0.165f, -0.11f}, {0.035f, 0.165f, -0.11f}, {0.055f, 0.155f, -0.22f}, {-0.055f, 0.155f, -0.22f},
               {0,0}, {1,0}, {1,1}, {0,1}, wingLeather, 0.80f, 0.80f, 0.86f, 0.86f, {0,1,0}, bodyB);
    mb.addQuad({-0.055f, 0.155f, -0.22f}, {0.055f, 0.155f, -0.22f}, {0.035f, 0.165f, -0.11f}, {-0.035f, 0.165f, -0.11f},
               {0,0}, {1,0}, {1,1}, {0,1}, wingLeather * 0.88f, 0.78f, 0.78f, 0.82f, 0.82f, {0,-1,0}, bodyB);

    // Scalloped double-sided leathery bat wings (~0.92m wingspan) driven by avian GPU flap bones (1 & 2)!
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float s = (sideIdx == 0) ? -1.0f : 1.0f;
        const int bId = (sideIdx == 0) ? 1 : 2;
        const Vec4 bIn  = animalBone(bId, 0.19f, 0.02f, 0.42f);
        const Vec4 bOut = animalBone(bId, 0.19f, 0.02f, 1.00f);

        // Leading-edge wing arm & swept tip finger struts
        Vec3 sh{s * 0.050f, 0.195f,  0.055f};
        Vec3 wr{s * 0.235f, 0.245f,  0.095f};
        Vec3 tp{s * 0.460f, 0.205f,  0.015f};
        Vec3 f2{s * 0.375f, 0.185f, -0.155f};
        Vec3 f1{s * 0.195f, 0.175f, -0.175f};
        Vec3 hp{s * 0.048f, 0.165f, -0.110f};

        mb.addCylinder(sh, wr, 0.011f, 0.008f, 5, wingFinger, false, true, 0.85f, 1.0f, 1.0f, bIn, bIn);
        mb.addCylinder(wr, tp, 0.008f, 0.004f, 5, wingFinger, false, true, 0.85f, 1.0f, 1.0f, bOut, bOut);
        mb.addCylinder(wr, f2, 0.007f, 0.003f, 5, wingFinger, false, true, 0.85f, 1.0f, 1.0f, bOut, bOut);
        mb.addCylinder(wr, f1, 0.007f, 0.003f, 5, wingFinger, false, true, 0.85f, 1.0f, 1.0f, bIn, bIn);

        // Inner & outer leathery bat wing membranes (double-sided for crisp backlighting!)
        mb.addQuad(sh, wr, f1, hp, {0,0}, {1,0}, {1,1}, {0,1}, wingLeather, 0.84f, 0.90f, 0.88f, 0.80f, {0,1,0}, bIn);
        mb.addQuad(hp, f1, wr, sh, {0,0}, {1,0}, {1,1}, {0,1}, wingLeather * 0.86f, 0.78f, 0.84f, 0.84f, 0.78f, {0,-1,0}, bIn);
        mb.addQuad(wr, tp, f2, f1, {0,0}, {1,0}, {1,1}, {0,1}, wingLeather * 0.94f, 0.86f, 0.94f, 0.90f, 0.84f, {0,1,0}, bOut);
        mb.addQuad(f1, f2, tp, wr, {0,0}, {1,0}, {1,1}, {0,1}, wingLeather * 0.82f, 0.80f, 0.86f, 0.86f, 0.80f, {0,-1,0}, bOut);
    }
    return std::move(mb.data);
}

// ============================================================================
// Ethereal Graveyard Ghost (Billowing Tattered Spectral Shroud & Hooded Phantom)
// ============================================================================
MeshData buildGraveyardGhost() {
    MeshBuilder mb;
    const Vec3 ectoTop{0.78f, 0.96f, 1.00f};
    const Vec3 ectoMid{0.52f, 0.88f, 0.96f};
    const Vec3 ectoHem{0.28f, 0.72f, 0.86f};
    const Vec3 eyeHollow{0.03f, 0.06f, 0.10f};

    // Sculpted billowing draped ghostly cloak (wavy scalloped tattered skirt tapering to shoulders)
    constexpr int kSegs = 20;
    constexpr int kRings = 7;
    const float ringY[kRings] = {0.00f, 0.28f, 0.62f, 0.98f, 1.32f, 1.58f, 1.78f};
    const float ringR[kRings] = {0.58f, 0.48f, 0.39f, 0.33f, 0.28f, 0.23f, 0.14f};
    std::vector<std::vector<Vec3>> rings(kRings);
    for (int r = 0; r < kRings; ++r) {
        rings[r].reserve(kSegs);
        const float hemWaveAmp = (r == 0) ? 0.13f : ((r == 1) ? 0.06f : 0.02f);
        const float rWaveAmp   = (r <= 1) ? 0.07f : 0.025f;
        for (int s = 0; s < kSegs; ++s) {
            const float a = (float(s) / float(kSegs)) * TWO_PI;
            const float ripple = std::sin(a * 5.0f + float(r) * 0.4f);
            const float rad = ringR[r] + ripple * rWaveAmp;
            const float y   = ringY[r] + std::abs(std::sin(a * 3.0f)) * hemWaveAmp;
            // Subtle backward sweep on the trailing lower hem as if floating forward (+Z)
            const float sweepZ = (1.0f - float(r) / float(kRings - 1)) * -0.18f;
            rings[r].push_back({std::cos(a) * rad, y, std::sin(a) * rad + sweepZ});
        }
    }
    for (int r = 0; r + 1 < kRings; ++r) {
        const float t0 = float(r) / float(kRings - 1);
        const float t1 = float(r + 1) / float(kRings - 1);
        const Vec3 cCol = lerp(ectoHem, ectoTop, 0.5f * (t0 + t1));
        for (int s = 0; s < kSegs; ++s) {
            const int sn = (s + 1) % kSegs;
            const Vec3& p0 = rings[r][s];
            const Vec3& p1 = rings[r][sn];
            const Vec3& p2 = rings[r + 1][sn];
            const Vec3& p3 = rings[r + 1][s];
            const Vec3 nOut = normalize(cross(p1 - p0, p2 - p0));
            mb.addQuad(p0, p1, p2, p3, {0, 0}, {1, 0}, {1, 1}, {0, 1}, cCol, 0.90f, 0.90f, 0.98f, 0.98f, nOut);
            // Inner shroud face so billowing bottom hem looks ethereal from below too
            mb.addQuad(p3, p2, p1, p0, {0, 0}, {1, 0}, {1, 1}, {0, 1}, ectoMid * 0.82f, 0.78f, 0.78f, 0.85f, 0.85f, -nOut);
        }
    }

    // Draped spectral hooded head + haunting hollow dark eye sockets & wailing mouth
    mb.addEllipsoid({0.0f, 1.82f, 0.02f}, {0.21f, 0.25f, 0.23f}, 10, 12, ectoTop, 0.01f, 951u, 0.92f, 1.0f);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addEllipsoid({sx * 0.072f, 1.84f, 0.215f}, {0.036f, 0.048f, 0.025f}, 6, 8, eyeHollow, 0.0f, 1u, 1.0f, 1.0f);
        // Floating outstretched haunting spectral arms & draped sleeves reaching forward (+Z)
        Vec3 sh{sx * 0.24f, 1.46f, 0.02f};
        Vec3 el{sx * 0.34f, 1.38f, 0.28f};
        Vec3 hd{sx * 0.26f, 1.44f, 0.54f};
        mb.addCylinder(sh, el, 0.088f, 0.068f, 8, ectoTop, false, true, 0.92f, 1.0f);
        mb.addCylinder(el, hd, 0.068f, 0.036f, 8, ectoMid, false, true, 0.90f, 1.0f);
        // Hanging sleeve drape beneath each forearm
        mb.addQuad(sh, el, {el.x, el.y - 0.28f, el.z - 0.04f}, {sh.x, sh.y - 0.30f, sh.z - 0.04f},
                   {0,0}, {1,0}, {1,1}, {0,1}, ectoHem, 0.85f, 0.85f, 0.75f, 0.75f, {sx, 0, 0});
        mb.addQuad({sh.x, sh.y - 0.30f, sh.z - 0.04f}, {el.x, el.y - 0.28f, el.z - 0.04f}, el, sh,
                   {0,0}, {1,0}, {1,1}, {0,1}, ectoHem, 0.85f, 0.85f, 0.75f, 0.75f, {-sx, 0, 0});
    }
    mb.addEllipsoid({0.0f, 1.72f, 0.215f}, {0.042f, 0.062f, 0.025f}, 6, 8, eyeHollow, 0.0f, 1u, 1.0f, 1.0f);

    return std::move(mb.data);
}

// ============================================================================
// Commercial Automatic Bi-Parting Sliding Glass Door Leaf (Unit-Normalized)
//   X in [-0.5, +0.5], Y in [0.0, 1.0], Z in [-0.5, +0.5]
//   Rendered with MaterialType::CarPaint (matType=8) using per-part boneData.w:
//     0 = Anodized metallic architectural frame (receives per-venue albedoTint!)
//     1 = Mirror-gloss dark-tinted tempered storefront safety glass
//     2 = Matte-black neoprene weather-strip edge gasket & bottom brush sweep
//     3 = Brushed chrome horizontal push-bar, pull handles & top roller carriage
// ============================================================================
MeshData buildSlidingDoorPanel() {
    MeshBuilder mb;
    const Vec4 bFrame  = {0.0f, 0.0f, 0.0f, 0.0f}; // Metallic clearcoat frame (tinted per building)
    const Vec4 bRubber = {0.0f, 0.0f, 0.0f, 2.0f}; // Matte black neoprene weather seal
    const Vec4 bChrome = {0.0f, 0.0f, 0.0f, 3.0f}; // Brushed chrome push bar & handles

    const Vec3 frameCol {0.94f, 0.94f, 0.95f};
    const Vec3 rubberCol{0.06f, 0.065f, 0.07f};
    const Vec3 chromeCol{0.92f, 0.94f, 0.97f};

    // 1. Perimeter anodized metallic frame leaving a REAL OPEN WINDOW CUTOUT for translucent glass!
    mb.addBox({-0.490f, 0.014f, -0.44f}, { 0.490f, 0.110f,  0.44f}, frameCol, 1.0f, 0.2f, 0.78f, 0.96f, false, bFrame); // Bottom kickplate
    mb.addBox({-0.490f, 0.922f, -0.44f}, { 0.490f, 0.992f,  0.44f}, frameCol, 1.0f, 0.2f, 0.88f, 1.00f, true,  bFrame); // Top rail
    mb.addBox({-0.490f, 0.110f, -0.44f}, {-0.415f, 0.922f,  0.44f}, frameCol, 0.2f, 1.0f, 0.82f, 0.98f, false, bFrame); // Left stile
    mb.addBox({ 0.415f, 0.110f, -0.44f}, { 0.490f, 0.922f,  0.44f}, frameCol, 0.2f, 1.0f, 0.82f, 0.98f, false, bFrame); // Right stile

    // 2. Recessed glazing gasket channels gripping the glass pane cleanly along the cutout perimeter
    mb.addBox({-0.422f, 0.106f, -0.22f}, {-0.408f, 0.926f,  0.22f}, rubberCol, 0.1f, 1.0f, 0.74f, 0.90f, false, bRubber);
    mb.addBox({ 0.408f, 0.106f, -0.22f}, { 0.422f, 0.926f,  0.22f}, rubberCol, 0.1f, 1.0f, 0.74f, 0.90f, false, bRubber);
    mb.addBox({-0.415f, 0.106f, -0.22f}, { 0.415f, 0.120f,  0.22f}, rubberCol, 1.0f, 0.1f, 0.74f, 0.90f, false, bRubber);
    mb.addBox({-0.415f, 0.912f, -0.22f}, { 0.415f, 0.926f,  0.22f}, rubberCol, 1.0f, 0.1f, 0.74f, 0.90f, false, bRubber);

    // 3. Sleek mid-height horizontal safety mullion & dual-sided brushed-chrome tubular push-bars
    mb.addBox({-0.415f, 0.405f, -0.28f}, { 0.415f, 0.442f,  0.28f}, frameCol * 0.92f, 1.0f, 0.1f, 0.84f, 0.96f, false, bFrame);
    mb.addBox({-0.370f, 0.414f,  0.28f}, { 0.370f, 0.434f,  0.48f}, chromeCol, 1.0f, 0.1f, 0.92f, 1.00f, false, bChrome);
    mb.addBox({-0.370f, 0.414f, -0.48f}, { 0.370f, 0.434f, -0.28f}, chromeCol, 1.0f, 0.1f, 0.92f, 1.00f, false, bChrome);
    // Top roller hanger carriage bar gliding inside overhead track
    mb.addBox({-0.460f, 0.988f, -0.34f}, { 0.460f, 1.000f,  0.34f}, chromeCol * 0.85f, 1.0f, 0.1f, 0.84f, 0.94f, true,  bChrome);

    // 4. Matte-black neoprene rubber weather-strip gaskets on vertical meeting edges & bottom floor sweep
    mb.addBox({-0.500f, 0.014f, -0.36f}, {-0.488f, 0.992f,  0.36f}, rubberCol, 0.1f, 1.0f, 0.72f, 0.88f, false, bRubber);
    mb.addBox({ 0.488f, 0.014f, -0.36f}, { 0.500f, 0.992f,  0.36f}, rubberCol, 0.1f, 1.0f, 0.72f, 0.88f, false, bRubber);
    mb.addBox({-0.496f, 0.000f, -0.32f}, { 0.496f, 0.016f,  0.32f}, rubberCol, 1.0f, 0.1f, 0.68f, 0.82f, false, bRubber);

    return std::move(mb.data);
}

// ============================================================================
// 11e. Translucent Tempered Architectural Glass Pane for Automatic Sliding Doors
//      Rendered in a dedicated alpha-blended post-TAA forward pass so you see
//      right through closed doors into lit interiors with Fresnel sky & sun glints!
// ============================================================================
MeshData buildSlidingDoorGlass() {
    MeshBuilder mb;
    const Vec3 tint{0.84f, 0.95f, 1.00f};
    // Thin double-faced tempered glass pane filling the exact open cutout of buildSlidingDoorPanel()
    // UV spans [0..1] across glass width & height so door_glass.frag renders eye-level safety decals & warehouse bay steel!
    const float x0 = -0.415f, x1 = 0.415f;
    const float y0 =  0.112f, y1 = 0.920f;
    const float zF =  0.045f, zB = -0.045f;
    mb.addQuad({x0, y0, zF}, {x1, y0, zF}, {x1, y1, zF}, {x0, y1, zF},
               {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
               tint, 1.0f, 1.0f, 1.0f, 1.0f, {0.0f, 0.0f, 1.0f});
    mb.addQuad({x1, y0, zB}, {x0, y0, zB}, {x0, y1, zB}, {x1, y1, zB},
               {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
               tint, 1.0f, 1.0f, 1.0f, 1.0f, {0.0f, 0.0f, -1.0f});
    return std::move(mb.data);
}

// ============================================================================
// Interactive Fairgrounds Cave Cursed Pirate Treasure Chest (Base + Overflowing Gold!)
//   Width: 1.68m (X in [-0.84, 0.84]), Height: 0.78m (Y in [0, 0.78]), Depth: 1.06m (Z in [-0.53, 0.53])
//   Front (+Z) faces the cave mouth. Back hinge sits at (0, 0.78, -0.53).
// ============================================================================
MeshData buildPirateChestBase() {
    MeshBuilder mb;
    const Vec3 oakDark{0.24f, 0.14f, 0.07f};
    const Vec3 oakMid{0.34f, 0.20f, 0.10f};
    const Vec3 oakInside{0.16f, 0.09f, 0.05f};
    const Vec3 goldBright{0.98f, 0.80f, 0.20f};
    const Vec3 goldAged{0.82f, 0.62f, 0.16f};
    const Vec3 ironBand{0.18f, 0.19f, 0.21f};
    const Vec3 rubyRed{0.92f, 0.10f, 0.18f};
    const Vec3 emeraldGem{0.14f, 0.96f, 0.58f};
    const Vec3 sapphireGem{0.16f, 0.48f, 0.98f};

    // 1. Thick timber bottom plinth + hollow-walled wooden chest body
    mb.addBox({-0.84f, 0.00f, -0.53f}, { 0.84f, 0.14f,  0.53f}, oakDark, 2.0f, 1.5f, 0.60f, 0.82f);
    mb.addBox({-0.82f, 0.12f,  0.42f}, { 0.82f, 0.78f,  0.52f}, oakMid,  2.2f, 1.2f, 0.72f, 0.92f);
    mb.addBox({-0.82f, 0.12f, -0.52f}, { 0.82f, 0.78f, -0.42f}, oakMid,  2.2f, 1.2f, 0.72f, 0.92f);
    mb.addBox({-0.82f, 0.12f, -0.44f}, {-0.72f, 0.78f,  0.44f}, oakMid,  1.4f, 1.2f, 0.72f, 0.92f);
    mb.addBox({ 0.72f, 0.12f, -0.44f}, { 0.82f, 0.78f,  0.44f}, oakMid,  1.4f, 1.2f, 0.72f, 0.92f);
    mb.addBox({-0.72f, 0.14f, -0.42f}, { 0.72f, 0.42f,  0.42f}, oakInside, 1.5f, 1.5f, 0.48f, 0.68f);

    // 2. Riveted Gold & Iron Corner Strapping Bands + Rim Trim
    for (float sx : {-0.815f, -0.28f, 0.28f, 0.815f}) {
        const bool isEdge = (std::abs(sx) > 0.7f);
        const float halfW = isEdge ? 0.055f : 0.042f;
        const Vec3 bandCol = isEdge ? goldAged : ironBand;
        mb.addBox({sx - halfW, 0.02f,  0.512f}, {sx + halfW, 0.785f,  0.545f}, bandCol, 0.2f, 1.4f, 0.82f, 1.0f);
        mb.addBox({sx - halfW, 0.02f, -0.545f}, {sx + halfW, 0.785f, -0.512f}, bandCol, 0.2f, 1.4f, 0.82f, 1.0f);
    }
    mb.addBox({-0.855f, 0.72f, -0.548f}, { 0.855f, 0.785f,  0.548f}, goldAged, 3.0f, 0.2f, 0.84f, 1.0f);
    mb.addBox({-0.860f, 0.00f, -0.550f}, { 0.860f, 0.095f,  0.550f}, goldAged, 3.0f, 0.2f, 0.70f, 0.92f);

    // 3. Ornate Front Gold Skull-Lock Escutcheon & Heavy Side Carry Rings
    mb.addBox({-0.14f, 0.46f, 0.528f}, {0.14f, 0.76f, 0.568f}, goldBright, 0.5f, 0.6f, 0.88f, 1.0f);
    mb.addBox({-0.03f, 0.54f, 0.564f}, {0.03f, 0.66f, 0.580f}, ironBand,   0.2f, 0.3f, 0.45f, 0.65f);
    for (float side : {-1.0f, 1.0f}) {
        const float rx = side * 0.845f;
        mb.addBox({rx - 0.025f, 0.38f, -0.14f}, {rx + 0.025f, 0.52f, 0.14f}, goldAged, 0.2f, 0.2f, 0.80f, 0.98f);
        mb.addCylinder({rx + side * 0.04f, 0.42f, -0.11f}, {rx + side * 0.04f, 0.42f, 0.11f}, 0.024f, 0.024f, 8, goldBright, true, true);
    }

    // 4. Overflowing Mound of Gleaming Gold Doubloons, Ingots, Goblets & Cursed Emeralds Inside!
    mb.addEllipsoid({0.0f, 0.66f, 0.0f}, {0.68f, 0.22f, 0.38f}, 8, 12, goldBright, 0.08f, 777u, 0.88f, 1.0f);
    for (int i = 0; i < 18; ++i) {
        const float a = float(i) * 2.39996f;
        const float r = 0.14f + 0.44f * std::sqrt(float(i + 1) / 19.0f);
        const float cx = std::cos(a) * r * 1.15f;
        const float cz = std::sin(a) * r * 0.66f;
        const float cy = 0.72f + (1.0f - r) * 0.16f;
        const Vec3 coinCol = (i % 5 == 0) ? emeraldGem : ((i % 4 == 0) ? rubyRed : ((i % 7 == 0) ? sapphireGem : goldBright));
        mb.addEllipsoid({cx, cy, cz}, {0.095f, 0.055f, 0.095f}, 5, 8, coinCol, 0.04f, uint32_t(810 + i), 0.92f, 1.0f);
    }
    mb.addCylinder({-0.32f, 0.76f,  0.08f}, {-0.26f, 0.96f,  0.14f}, 0.055f, 0.092f, 10, goldBright, true, true);
    mb.addCylinder({ 0.30f, 0.78f, -0.06f}, { 0.36f, 0.95f, -0.02f}, 0.052f, 0.085f, 10, goldAged,   true, true);
    mb.addBox({-0.12f, 0.78f, -0.18f}, {0.14f, 0.87f, -0.04f}, goldBright, 0.4f, 0.2f, 0.92f, 1.0f);
    mb.addEllipsoid({0.0f, 0.92f, 0.06f}, {0.11f, 0.13f, 0.11f}, 6, 8, emeraldGem, 0.02f, 999u, 0.96f, 1.0f);

    return std::move(mb.data);
}

// ============================================================================
// Hinged Barrel-Vaulted Pirate Treasure Chest Lid (Origin at Back Hinge!)
//   Local origin (0,0,0) = rear hinge axis (chest local: (0, 0.78, -0.53)).
//   Extends forward Z in [0, 1.06], curving up Y in [0, 0.36].
// ============================================================================
MeshData buildPirateChestLid() {
    MeshBuilder mb;
    const Vec3 oakDark{0.24f, 0.14f, 0.07f};
    const Vec3 oakMid{0.34f, 0.20f, 0.10f};
    const Vec3 goldAged{0.84f, 0.64f, 0.18f};
    const Vec3 goldBright{0.98f, 0.80f, 0.22f};
    const Vec3 ironBand{0.18f, 0.19f, 0.21f};

    constexpr int kSegs = 10;
    const float halfX = 0.84f;
    const float depthZ = 1.06f;
    const float archH = 0.36f;

    auto archPt = [&](int i, float rScale) -> Vec2 {
        const float a = PI * float(i) / float(kSegs);
        const float z = depthZ * 0.5f + std::cos(a) * (depthZ * 0.5f) * rScale;
        const float y = std::sin(a) * archH * rScale;
        return {z, y};
    };

    for (int i = 0; i < kSegs; ++i) {
        const Vec2 o0 = archPt(i, 1.0f);
        const Vec2 o1 = archPt(i + 1, 1.0f);
        const Vec2 in0 = archPt(i, 0.86f);
        const Vec2 in1 = archPt(i + 1, 0.86f);

        const Vec3 p0{-halfX, o0.y, o0.x}, p1{halfX, o0.y, o0.x};
        const Vec3 p2{ halfX, o1.y, o1.x}, p3{-halfX, o1.y, o1.x};
        const Vec3 nOut = normalize(cross(p2 - p0, p1 - p0));
        mb.addQuad(p0, p3, p2, p1, {0,0}, {0,1}, {2,1}, {2,0}, oakMid, 0.78f, 0.78f, 0.94f, 0.94f, nOut);

        const Vec3 q0{-halfX * 0.92f, in0.y, in0.x}, q1{halfX * 0.92f, in0.y, in0.x};
        const Vec3 q2{ halfX * 0.92f, in1.y, in1.x}, q3{-halfX * 0.92f, in1.y, in1.x};
        mb.addQuad(q0, q1, q2, q3, {0,0}, {2,0}, {2,1}, {0,1}, oakDark, 0.55f, 0.55f, 0.68f, 0.68f, -nOut);

        for (float sx : {-1.0f, 1.0f}) {
            const float x = sx * halfX;
            const Vec3 c{x, 0.0f, depthZ * 0.5f};
            const Vec3 a0{x, o0.y, o0.x}, a1{x, o1.y, o1.x};
            if (sx > 0.0f) mb.addTri(c, a0, a1, {0.5f,0}, {0,1}, {1,1}, oakDark, 0.75f, 0.85f, 0.85f, {1,0,0});
            else           mb.addTri(c, a1, a0, {0.5f,0}, {1,1}, {0,1}, oakDark, 0.75f, 0.85f, 0.85f, {-1,0,0});
        }

        for (float bx : {-0.815f, -0.28f, 0.28f, 0.815f}) {
            const bool isEdge = (std::abs(bx) > 0.7f);
            const float hw = isEdge ? 0.055f : 0.042f;
            const Vec3 bCol = isEdge ? goldAged : ironBand;
            const Vec2 b0 = archPt(i, 1.032f);
            const Vec2 b1 = archPt(i + 1, 1.032f);
            const Vec3 s0{bx - hw, b0.y, b0.x}, s1{bx + hw, b0.y, b0.x};
            const Vec3 s2{bx + hw, b1.y, b1.x}, s3{bx - hw, b1.y, b1.x};
            mb.addQuad(s0, s3, s2, s1, {0,0}, {0,1}, {1,1}, {1,0}, bCol, 0.86f, 0.86f, 1.0f, 1.0f, nOut);
        }
    }

    mb.addBox({-0.09f, -0.08f, depthZ - 0.02f}, {0.09f, 0.06f, depthZ + 0.045f}, goldBright, 0.3f, 0.3f, 0.88f, 1.0f);
    mb.addBox({-0.855f, -0.02f, -0.02f}, {0.855f, 0.055f, depthZ + 0.025f}, goldAged, 2.0f, 0.2f, 0.80f, 0.96f);

    return std::move(mb.data);
}

// ============================================================================
// Colossal 18th-Century Spectral Pirate Ghost Ship Hull (46m Galleon!)
//   Forward (+Z): Bow tip + bowsprit (+30m). Aft (-Z): Tiered stern cabin (-20m).
//   Waterline at Y = 0.0. Tallest mainmast truck at Y = 28.8m!
// ============================================================================
MeshData buildGhostShipHull() {
    MeshBuilder mb;
    const Vec3 hullDark{0.10f, 0.14f, 0.13f};
    const Vec3 hullMid{0.16f, 0.22f, 0.20f};
    const Vec3 deckWood{0.22f, 0.26f, 0.22f};
    const Vec3 trimGold{0.62f, 0.56f, 0.26f};
    const Vec3 cannonBronze{0.24f, 0.28f, 0.24f};
    const Vec3 mastWood{0.18f, 0.20f, 0.18f};
    const Vec3 ghostGlow{0.18f, 0.98f, 0.68f};
    const Vec3 skullBone{0.76f, 0.94f, 0.86f};

    struct Station { float z, halfW, keelY, gunwaleY; };
    const Station st[] = {
        { -19.5f, 4.4f, -0.8f,  7.4f },
        { -16.0f, 5.4f, -1.8f,  7.1f },
        { -11.0f, 6.2f, -2.4f,  6.2f },
        {  -5.5f, 6.6f, -2.7f,  4.8f },
        {   1.0f, 6.7f, -2.7f,  4.6f },
        {   7.5f, 6.4f, -2.5f,  4.9f },
        {  12.5f, 5.4f, -2.1f,  5.8f },
        {  16.8f, 3.6f, -1.5f,  6.4f },
        {  20.2f, 1.3f, -0.6f,  6.8f },
        {  22.2f, 0.22f, 1.2f,  7.2f },
    };
    constexpr int kSt = static_cast<int>(sizeof(st) / sizeof(st[0]));
    for (int i = 0; i + 1 < kSt; ++i) {
        const auto& a = st[i];
        const auto& b = st[i + 1];
        const float midYa = lerpf(a.keelY, a.gunwaleY, 0.52f);
        const float midYb = lerpf(b.keelY, b.gunwaleY, 0.52f);
        const float midWa = a.halfW * 1.08f;
        const float midWb = b.halfW * 1.08f;

        for (float s : {-1.0f, 1.0f}) {
            Vec3 p0{s * a.halfW * 0.22f, a.keelY, a.z};
            Vec3 p1{s * midWa,           midYa,   a.z};
            Vec3 p2{s * midWb,           midYb,   b.z};
            Vec3 p3{s * b.halfW * 0.22f, b.keelY, b.z};
            Vec3 nL = normalize(cross(p2 - p0, p1 - p0)) * s;
            if (s > 0.0f) mb.addQuad(p0, p3, p2, p1, {0,0}, {2,0}, {2,1}, {0,1}, hullDark, 0.55f, 0.55f, 0.80f, 0.80f, nL);
            else          mb.addQuad(p0, p1, p2, p3, {0,0}, {0,1}, {2,1}, {2,0}, hullDark, 0.55f, 0.55f, 0.80f, 0.80f, nL);

            Vec3 u0{s * midWa,   midYa,      a.z};
            Vec3 u1{s * a.halfW, a.gunwaleY, a.z};
            Vec3 u2{s * b.halfW, b.gunwaleY, b.z};
            Vec3 u3{s * midWb,   midYb,      b.z};
            Vec3 nU = normalize(cross(u2 - u0, u1 - u0)) * s;
            if (s > 0.0f) mb.addQuad(u0, u3, u2, u1, {0,0}, {2,0}, {2,1}, {0,1}, hullMid, 0.72f, 0.72f, 0.94f, 0.94f, nU);
            else          mb.addQuad(u0, u1, u2, u3, {0,0}, {0,1}, {2,1}, {2,0}, hullMid, 0.72f, 0.72f, 0.94f, 0.94f, nU);

            const Vec3 w0{s * (midWa + 0.14f), midYa + 0.4f, a.z};
            const Vec3 w1{s * (midWb + 0.14f), midYb + 0.4f, b.z};
            mb.addCylinder(w0, w1, 0.16f, 0.16f, 6, trimGold, false, true);
        }
        const float dYa = a.gunwaleY - 1.15f;
        const float dYb = b.gunwaleY - 1.15f;
        mb.addQuad({-a.halfW * 0.95f, dYa, a.z}, {a.halfW * 0.95f, dYa, a.z},
                   { b.halfW * 0.95f, dYb, b.z}, {-b.halfW * 0.95f, dYb, b.z},
                   {0,0}, {3,0}, {3,2}, {0,2}, deckWood, 0.78f, 0.78f, 0.92f, 0.92f, {0,1,0});
    }

    // Raised Stern Castle, Captain's Cabin & Glowing Spectral Gallery Windows
    mb.addBox({-4.6f, 5.2f, -19.8f}, {4.6f, 9.6f, -12.0f}, hullMid,  3.0f, 1.5f, 0.76f, 0.95f);
    mb.addBox({-4.9f, 9.4f, -20.1f}, {4.9f, 9.9f, -11.7f}, trimGold, 3.0f, 0.3f, 0.85f, 1.00f);
    for (int w = -2; w <= 2; ++w) {
        const float wx = float(w) * 1.45f;
        mb.addBox({wx - 0.45f, 6.2f, -20.02f}, {wx + 0.45f, 8.6f, -19.72f}, ghostGlow, 1.0f, 1.0f, 0.95f, 1.0f);
    }
    for (float lx : {-2.6f, 0.0f, 2.6f}) {
        const float ly = (lx == 0.0f) ? 10.6f : 10.1f;
        mb.addCylinder({lx, 9.6f, -19.6f}, {lx, ly, -19.6f}, 0.10f, 0.08f, 6, trimGold, true, true);
        mb.addEllipsoid({lx, ly + 0.55f, -19.6f}, {0.42f, 0.62f, 0.42f}, 6, 8, ghostGlow, 0.0f, 1u, 1.0f, 1.0f);
    }
    mb.addCylinder({0.0f, 9.8f, -13.2f}, {0.0f, 11.1f, -13.2f}, 0.14f, 0.14f, 8, trimGold, true, true);
    mb.addCylinder({0.0f, 11.1f, -13.0f}, {0.0f, 11.1f, -13.4f}, 0.85f, 0.85f, 10, trimGold, true, true);

    // Long Angled Bowsprit (+Z) & Glowing Cursed Skull Figurehead!
    mb.addCylinder({0.0f, 6.2f, 18.0f}, {0.0f, 11.6f, 30.5f}, 0.48f, 0.22f, 8, mastWood, true, true);
    mb.addEllipsoid({0.0f, 6.9f, 22.8f}, {0.82f, 1.05f, 0.95f}, 8, 10, skullBone, 0.04f, 333u, 0.92f, 1.0f);
    mb.addEllipsoid({-0.30f, 7.1f, 23.6f}, {0.22f, 0.24f, 0.16f}, 6, 6, ghostGlow, 0.0f, 1u, 1.0f, 1.0f);
    mb.addEllipsoid({ 0.30f, 7.1f, 23.6f}, {0.22f, 0.24f, 0.16f}, 6, 6, ghostGlow, 0.0f, 1u, 1.0f, 1.0f);

    // 12 Protruding Broadside Pirate Cannons (6 Port + 6 Starboard)
    for (int c = 0; c < 6; ++c) {
        const float cz = -8.5f + float(c) * 3.8f;
        for (float s : {-1.0f, 1.0f}) {
            mb.addCylinder({s * 5.8f, 3.3f, cz}, {s * 7.65f, 3.45f, cz}, 0.30f, 0.22f, 8, cannonBronze, true, true);
        }
    }

    // Three Towering Galleon Masts (Foremast, Mainmast, Mizzenmast) + Yardarms + Crow's Nests!
    struct MastSpec { float z, baseY, topY, baseR, yardW; };
    const MastSpec masts[3] = {
        {  11.0f, 4.4f, 24.5f, 0.54f, 13.5f },
        {  -0.5f, 3.6f, 28.8f, 0.64f, 16.5f },
        { -13.0f, 8.8f, 23.0f, 0.44f, 11.0f },
    };
    for (const auto& m : masts) {
        mb.addCylinder({0.0f, m.baseY, m.z}, {0.0f, m.topY, m.z}, m.baseR, m.baseR * 0.34f, 10, mastWood, true, true);
        const float nestY = lerpf(m.baseY, m.topY, 0.62f);
        mb.addCylinder({0.0f, nestY, m.z}, {0.0f, nestY + 1.15f, m.z}, 1.35f, 1.55f, 10, hullDark, true, true);
        mb.addEllipsoid({0.0f, nestY + 1.5f, m.z + 1.25f}, {0.26f, 0.36f, 0.26f}, 6, 6, ghostGlow, 0.0f, 1u, 1.0f, 1.0f);
        const float yLow = lerpf(m.baseY, m.topY, 0.34f);
        const float yMid = lerpf(m.baseY, m.topY, 0.64f);
        const float yHi  = lerpf(m.baseY, m.topY, 0.86f);
        mb.addCylinder({-m.yardW * 0.50f, yLow, m.z + 0.5f}, {m.yardW * 0.50f, yLow, m.z + 0.5f}, 0.24f, 0.24f, 8, mastWood, true, true);
        mb.addCylinder({-m.yardW * 0.40f, yMid, m.z + 0.4f}, {m.yardW * 0.40f, yMid, m.z + 0.4f}, 0.19f, 0.19f, 8, mastWood, true, true);
        mb.addCylinder({-m.yardW * 0.27f, yHi,  m.z + 0.3f}, {m.yardW * 0.27f, yHi,  m.z + 0.3f}, 0.14f, 0.14f, 8, mastWood, true, true);
    }

    return std::move(mb.data);
}

// ============================================================================
// Glowing Tattered Spectral Ghost Ship Sails & Mainmast Jolly Roger Flag!
// ============================================================================
MeshData buildGhostShipSails() {
    MeshBuilder mb;
    const Vec3 sailTop{0.58f, 1.00f, 0.84f};
    const Vec3 sailHem{0.16f, 0.82f, 0.62f};
    const Vec3 flagBlack{0.12f, 0.45f, 0.38f};
    const Vec3 skullGlow{0.85f, 1.00f, 0.94f};

    auto addBillowingSail = [&](float z, float yTop, float yBot, float halfWTop, float halfWBot, float bellyZ) {
        constexpr int kCols = 6;
        constexpr int kRows = 5;
        std::vector<std::vector<Vec3>> g(kRows + 1, std::vector<Vec3>(kCols + 1));
        for (int r = 0; r <= kRows; ++r) {
            const float v = float(r) / float(kRows);
            const float hw = lerpf(halfWTop, halfWBot, v);
            const float billow = std::sin(v * PI) * bellyZ;
            for (int c = 0; c <= kCols; ++c) {
                const float u = float(c) / float(kCols);
                const float x = lerpf(-hw, hw, u);
                const float xBelly = std::sin(u * PI);
                const float tatter = (r == kRows) ? (std::abs(std::sin(u * PI * 3.5f)) * 1.15f) : 0.0f;
                const float y = lerpf(yTop, yBot, v) + tatter;
                g[r][c] = {x, y, z + billow * (0.45f + 0.55f * xBelly)};
            }
        }
        for (int r = 0; r < kRows; ++r) {
            const Vec3 col = lerp(sailTop, sailHem, float(r + 0.5f) / float(kRows));
            for (int c = 0; c < kCols; ++c) {
                const Vec3& p0 = g[r][c];
                const Vec3& p1 = g[r][c + 1];
                const Vec3& p2 = g[r + 1][c + 1];
                const Vec3& p3 = g[r + 1][c];
                const Vec3 n = normalize(cross(p1 - p0, p3 - p0));
                mb.addQuad(p0, p1, p2, p3, {0,0}, {1,0}, {1,1}, {0,1}, col, 0.90f, 0.90f, 0.98f, 0.98f, n);
                mb.addQuad(p3, p2, p1, p0, {0,0}, {1,0}, {1,1}, {0,1}, col * 0.85f, 0.84f, 0.84f, 0.92f, 0.92f, -n);
            }
        }
    };

    addBillowingSail( 11.6f, 16.9f, 11.2f, 5.4f, 6.2f, 2.2f);
    addBillowingSail( 11.4f, 21.8f, 17.5f, 3.6f, 4.9f, 1.6f);
    addBillowingSail(  0.1f, 12.1f,  6.4f, 7.6f, 8.2f, 2.8f);
    addBillowingSail(  0.0f, 19.6f, 13.0f, 6.2f, 7.1f, 2.4f);
    addBillowingSail( -0.1f, 25.1f, 20.4f, 4.2f, 5.4f, 1.8f);
    addBillowingSail(-12.5f, 17.5f, 13.0f, 4.2f, 5.1f, 1.8f);
    addBillowingSail(-12.6f, 21.1f, 18.0f, 2.9f, 3.8f, 1.3f);

    {
        const Vec3 j0{0.0f, 11.6f, 29.8f};
        const Vec3 j1{0.0f, 22.8f, 11.5f};
        const Vec3 j2{0.95f, 12.5f, 16.5f};
        const Vec3 nJ = normalize(cross(j1 - j0, j2 - j0));
        mb.addTri(j0, j1, j2, {0,0}, {1,0}, {0.5f,1}, sailTop, 0.92f, 0.95f, 0.92f, nJ);
        mb.addTri(j0, j2, j1, {0,0}, {0.5f,1}, {1,0}, sailTop * 0.88f, 0.88f, 0.90f, 0.88f, -nJ);
    }

    {
        const Vec3 f0{0.0f, 28.8f, -0.5f}, f1{0.0f, 26.8f, -0.5f};
        const Vec3 f2{0.6f, 27.1f, -5.2f}, f3{0.6f, 28.9f, -5.2f};
        mb.addQuad(f0, f1, f2, f3, {0,0}, {0,1}, {1,1}, {1,0}, flagBlack, 0.92f, 0.92f, 0.98f, 0.98f, {1,0,0});
        mb.addQuad(f3, f2, f1, f0, {0,0}, {0,1}, {1,1}, {1,0}, flagBlack, 0.92f, 0.92f, 0.98f, 0.98f, {-1,0,0});
        mb.addEllipsoid({0.25f, 28.0f, -2.4f}, {0.12f, 0.42f, 0.36f}, 6, 6, skullGlow, 0.0f, 1u, 1.0f, 1.0f);
    }

    return std::move(mb.data);
}

// ============================================================================
// Pirate Captain Tricorn Hat (Fits Snugly on 11-Bone Human Head at Y = 1.69m)
// ============================================================================
MeshData buildPirateTricorn() {
    MeshBuilder mb;
    const Vec3 leatherDark{0.10f, 0.14f, 0.13f};
    const Vec3 trimGold{0.92f, 0.76f, 0.24f};
    const Vec3 skullGlow{0.72f, 1.00f, 0.90f};
    const Vec3 plumeCol{0.18f, 0.96f, 0.68f};

    mb.addEllipsoid({0.0f, 0.075f, -0.01f}, {0.135f, 0.105f, 0.145f}, 7, 10, leatherDark, 0.02f, 201u, 0.80f, 0.95f);
    mb.addBox({-0.24f, 0.01f, -0.17f}, { 0.24f, 0.045f,  0.22f}, leatherDark, 1.0f, 1.0f, 0.78f, 0.92f);
    mb.addBox({-0.25f, 0.04f, -0.16f}, {-0.18f, 0.145f,  0.14f}, leatherDark, 0.5f, 0.5f, 0.80f, 0.94f);
    mb.addBox({ 0.18f, 0.04f, -0.16f}, { 0.25f, 0.145f,  0.14f}, leatherDark, 0.5f, 0.5f, 0.80f, 0.94f);
    mb.addBox({-0.20f, 0.04f, -0.19f}, { 0.20f, 0.155f, -0.13f}, leatherDark, 0.8f, 0.5f, 0.80f, 0.94f);
    mb.addBox({-0.255f, 0.138f, -0.16f}, {-0.175f, 0.156f,  0.14f}, trimGold, 0.4f, 0.2f, 0.92f, 1.0f);
    mb.addBox({ 0.175f, 0.138f, -0.16f}, { 0.255f, 0.156f,  0.14f}, trimGold, 0.4f, 0.2f, 0.92f, 1.0f);
    mb.addBox({-0.205f, 0.148f, -0.195f},{ 0.205f, 0.166f, -0.125f}, trimGold, 0.6f, 0.2f, 0.92f, 1.0f);
    mb.addEllipsoid({0.0f, 0.095f, 0.155f}, {0.036f, 0.042f, 0.025f}, 6, 6, skullGlow, 0.0f, 1u, 1.0f, 1.0f);
    mb.addCylinder({-0.16f, 0.12f, -0.02f}, {-0.28f, 0.26f, -0.22f}, 0.028f, 0.008f, 6, plumeCol, true, true);

    return std::move(mb.data);
}

// ============================================================================
// Glowing Spectral Pirate Cutlass Saber (0.92m, +Z Forward from Grip)
// ============================================================================
MeshData buildPirateCutlass() {
    MeshBuilder mb;
    const Vec3 gripDark{0.18f, 0.12f, 0.08f};
    const Vec3 guardGold{0.94f, 0.76f, 0.22f};
    const Vec3 bladeGlow{0.42f, 1.00f, 0.84f};

    mb.addCylinder({0.0f, 0.0f, -0.13f}, {0.0f, 0.0f, 0.04f}, 0.020f, 0.022f, 8, gripDark, true, true);
    mb.addEllipsoid({0.0f, 0.0f, -0.145f}, {0.032f, 0.032f, 0.032f}, 6, 6, guardGold, 0.0f, 1u, 0.92f, 1.0f);
    mb.addBox({-0.028f, -0.068f, 0.035f}, {0.028f, 0.065f, 0.065f}, guardGold, 0.2f, 0.4f, 0.92f, 1.0f);
    mb.addCylinder({0.0f, -0.065f, 0.045f}, {0.0f, -0.055f, -0.135f}, 0.011f, 0.011f, 6, guardGold, true, true);

    mb.addBox({-0.008f, -0.026f, 0.06f}, {0.008f, 0.028f, 0.42f}, bladeGlow, 0.2f, 1.0f, 0.94f, 1.0f);
    mb.addBox({-0.007f, -0.016f, 0.40f}, {0.007f, 0.042f, 0.72f}, bladeGlow, 0.2f, 1.0f, 0.95f, 1.0f);
    mb.addCylinder({0.0f, 0.018f, 0.71f}, {0.0f, 0.048f, 0.88f}, 0.024f, 0.003f, 6, bladeGlow, true, true);

    return std::move(mb.data);
}

// ============================================================================
// Volcanic Back-Cave Arcane Magic Gem (Faceted Crystal + Floating Rune Shards!)
// ============================================================================
MeshData buildVolcanoMagicGem() {
    MeshBuilder mb;
    const Vec3 gemCore{1.00f, 0.24f, 0.62f};  // Radiant arcane ruby-magenta crystal
    const Vec3 gemTip{1.00f, 0.78f, 0.24f};   // Molten solar-gold crystal facets
    const Vec3 shardCol{1.00f, 0.42f, 0.16f}; // Orbiting fiery crystal shards

    // Faceted 8-sided double-pyramid levitating arcane crystal (Y in [0.45..2.05])
    constexpr int kSides = 8;
    const float midY = 1.28f;
    const float topY = 2.08f;
    const float botY = 0.48f;
    const float rad  = 0.46f;
    const Vec3 pTop{0.0f, topY, 0.0f};
    const Vec3 pBot{0.0f, botY, 0.0f};
    for (int i = 0; i < kSides; ++i) {
        const float a0 = (TWO_PI * float(i)) / float(kSides);
        const float a1 = (TWO_PI * float(i + 1)) / float(kSides);
        const Vec3 m0{std::cos(a0) * rad, midY, std::sin(a0) * rad};
        const Vec3 m1{std::cos(a1) * rad, midY, std::sin(a1) * rad};
        const Vec3 nUp = normalize(cross(m1 - pTop, m0 - pTop));
        const Vec3 nDn = normalize(cross(m0 - pBot, m1 - pBot));
        const Vec3 col = (i & 1) ? gemTip : gemCore;
        mb.addTri(pTop, m1, m0, {0.5f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}, col, 1.0f, 0.94f, 0.94f, nUp);
        mb.addTri(pBot, m0, m1, {0.5f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, gemCore, 0.92f, 0.98f, 0.98f, nDn);
    }

    // 3 Floating Orbiting Arcane Crystal Shards ringing the central gem!
    for (int s = 0; s < 3; ++s) {
        const float a = (TWO_PI * float(s)) / 3.0f;
        const Vec3 sc{std::cos(a) * 0.82f, 1.25f + 0.14f * float(s - 1), std::sin(a) * 0.82f};
        const Vec3 sTop = sc + Vec3{0.0f, 0.34f, 0.0f};
        const Vec3 sBot = sc - Vec3{0.0f, 0.30f, 0.0f};
        for (int f = 0; f < 4; ++f) {
            const float fa0 = (TWO_PI * float(f)) / 4.0f + a;
            const float fa1 = (TWO_PI * float(f + 1)) / 4.0f + a;
            const Vec3 q0 = sc + Vec3{std::cos(fa0) * 0.11f, 0.0f, std::sin(fa0) * 0.11f};
            const Vec3 q1 = sc + Vec3{std::cos(fa1) * 0.11f, 0.0f, std::sin(fa1) * 0.11f};
            mb.addTri(sTop, q1, q0, {0.5f,1}, {1,0}, {0,0}, shardCol, 1.0f, 0.95f, 0.95f, normalize(cross(q1 - sTop, q0 - sTop)));
            mb.addTri(sBot, q0, q1, {0.5f,0}, {0,1}, {1,1}, gemTip,   0.95f, 1.0f, 1.0f, normalize(cross(q0 - sBot, q1 - sBot)));
        }
    }

    return std::move(mb.data);
}

// ============================================================================
// 10-Bone Articulated T-Pose Volcanic Lava Monster — Outer Cracked Obsidian Armor!
//   Canonical height ~1.85m (scaled 18.5x = 34m Giant Lava Boss; 1.35x = 2.5m Mini Lava Monster!)
//   Uses exact evalSingleBone T-Pose pivots (Pelvis=0, Torso=1, Head=2, Arms=3..6, Legs=7..10)!
// ============================================================================
MeshData buildLavaMonsterRock() {
    MeshBuilder mb;
    const Vec3 obsDark{0.07f, 0.06f, 0.07f};
    const Vec3 obsMid{0.13f, 0.11f, 0.12f};
    const Vec3 basaltEdge{0.20f, 0.16f, 0.15f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // 0. Pelvis & Jagged Volcanic Waist Girdle (Bone 0)
    mb.addBox({-0.24f, 0.80f, -0.17f}, {0.24f, 1.02f, 0.17f}, obsDark, 1.5f, 1.0f, 0.65f, 0.88f, false, bSingle(0.0f));

    // 1. Massive Broad Craggy Volcanic Torso, Hunched Shoulders & Jagged Dorsal Spikes (Bone 1)
    mb.addBox({-0.34f, 0.98f, -0.22f}, {0.34f, 1.48f, 0.22f}, obsMid, 2.0f, 1.5f, 0.72f, 0.94f, false, bSingle(1.0f));
    // Thick armored chest plates framing the glowing magma furnace cutout on front (+Z)
    mb.addBox({-0.36f, 1.24f, 0.16f}, {-0.12f, 1.48f, 0.28f}, obsDark, 1.0f, 1.0f, 0.78f, 0.96f, false, bSingle(1.0f));
    mb.addBox({ 0.12f, 1.24f, 0.16f}, { 0.36f, 1.48f, 0.28f}, obsDark, 1.0f, 1.0f, 0.78f, 0.96f, false, bSingle(1.0f));
    // Jagged towering obsidian shoulder pauldrons & dorsal volcanic ridge spikes
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.20f - 0.15f, 1.42f, -0.20f}, {sx * 0.20f + 0.15f, 1.60f, 0.20f}, obsDark, 1.0f, 1.0f, 0.76f, 0.96f, false, bSingle(1.0f));
        mb.addBox({sx * 0.28f - 0.06f, 1.56f, -0.07f}, {sx * 0.28f + 0.06f, 1.76f, 0.07f}, basaltEdge, 0.5f, 1.0f, 0.80f, 1.0f, false, bSingle(1.0f));
    }
    for (int sp = 0; sp < 4; ++sp) {
        const float sy = 1.04f + float(sp) * 0.13f;
        const float sz = -0.22f - float(sp % 2) * 0.04f;
        mb.addBox({-0.06f, sy, sz - 0.14f}, {0.06f, sy + 0.11f, sz + 0.02f}, basaltEdge, 0.4f, 0.4f, 0.75f, 0.95f, false, bSingle(1.0f));
    }

    // 2. Horned Craggy Volcanic Head & Crown Spikes (Bone 2)
    mb.addBox({-0.16f, 1.52f, -0.15f}, {0.16f, 1.82f, 0.16f}, obsDark, 1.0f, 1.0f, 0.78f, 0.98f, false, bSingle(2.0f));
    for (float sx : {-1.0f, 1.0f}) {
        // Swept obsidian bull/volcano horns
        mb.addBox({sx * 0.15f - 0.04f, 1.74f, -0.05f}, {sx * 0.15f + 0.04f, 1.98f, 0.07f}, basaltEdge, 0.4f, 0.8f, 0.84f, 1.0f, false, bSingle(2.0f));
    }

    // 3..6. Heavy Craggy Volcanic Arms & Giant Boulder Fists in Canonical T-Pose (along +-X at y = 1.385!)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bUp  = bSingle(side == 0 ? 3.0f : 5.0f);
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        const float x0 = std::min(sx * 0.18f, sx * 0.46f);
        const float x1 = std::max(sx * 0.18f, sx * 0.46f);
        mb.addBox({x0, 1.27f, -0.12f}, {x1, 1.50f, 0.12f}, obsMid, 1.0f, 1.0f, 0.74f, 0.94f, false, bUp);
        const float fx0 = std::min(sx * 0.46f, sx * 0.76f);
        const float fx1 = std::max(sx * 0.46f, sx * 0.76f);
        mb.addBox({fx0, 1.24f, -0.14f}, {fx1, 1.52f, 0.14f}, obsDark, 1.2f, 1.0f, 0.76f, 0.96f, false, bLow);
        // Oversized jagged obsidian smash-fist!
        const float hx0 = std::min(sx * 0.73f, sx * 0.94f);
        const float hx1 = std::max(sx * 0.73f, sx * 0.94f);
        mb.addBox({hx0, 1.20f, -0.17f}, {hx1, 1.56f, 0.17f}, basaltEdge, 1.0f, 1.0f, 0.80f, 0.98f, false, bLow);
    }

    // 7..10. Pillar Volcanic Basalt Thighs, Calves & Heavy Stomping Feet (Bones 7..10)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const float cx = sx * 0.135f;
        const Vec4 bThigh = bSingle(side == 0 ? 7.0f : 9.0f);
        const Vec4 bCalf  = bSingle(side == 0 ? 8.0f : 10.0f);
        mb.addBox({cx - 0.12f, 0.49f, -0.13f}, {cx + 0.12f, 0.90f, 0.13f}, obsMid,  1.0f, 1.2f, 0.72f, 0.92f, false, bThigh);
        mb.addBox({cx - 0.13f, 0.08f, -0.14f}, {cx + 0.13f, 0.49f, 0.14f}, obsDark, 1.0f, 1.2f, 0.74f, 0.94f, false, bCalf);
        mb.addBox({cx - 0.15f, 0.00f, -0.15f}, {cx + 0.15f, 0.12f, 0.22f}, basaltEdge, 1.0f, 0.6f, 0.76f, 0.96f, false, bCalf);
    }

    return std::move(mb.data);
}

// ============================================================================
// 10-Bone Articulated T-Pose Volcanic Lava Monster — Blazing Molten Magma Core!
//   Rendered with MaterialType::EmissiveNeon for glowing eyes, chest reactor & lava cracks!
// ============================================================================
MeshData buildLavaMonsterCore() {
    MeshBuilder mb;
    const Vec3 magmaHot{1.00f, 0.78f, 0.20f};
    const Vec3 magmaMid{1.00f, 0.34f, 0.04f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // Molten Waist Core (Bone 0)
    mb.addBox({-0.25f, 0.88f, -0.18f}, {0.25f, 0.96f, 0.18f}, magmaMid, 1.0f, 0.4f, 1.0f, 1.0f, false, bSingle(0.0f));

    // Blazing Chest Reactor Furnace & Rib Magma Cracks (Bone 1)
    mb.addBox({-0.14f, 1.12f,  0.16f}, {0.14f, 1.44f, 0.27f}, magmaHot, 1.0f, 1.0f, 1.0f, 1.0f, false, bSingle(1.0f));
    mb.addBox({-0.35f, 1.10f, -0.23f}, {0.35f, 1.17f, 0.23f}, magmaMid, 1.0f, 0.4f, 1.0f, 1.0f, false, bSingle(1.0f));
    mb.addBox({-0.35f, 1.33f, -0.23f}, {0.35f, 1.38f, 0.23f}, magmaMid, 1.0f, 0.4f, 1.0f, 1.0f, false, bSingle(1.0f));
    mb.addBox({-0.11f, 1.04f, -0.25f}, {0.11f, 1.46f, -0.20f}, magmaHot, 0.5f, 1.0f, 1.0f, 1.0f, false, bSingle(1.0f));

    // Blazing Fiery Eyes & Roaring Molten Jaw (Bone 2)
    mb.addBox({-0.11f, 1.67f, 0.14f}, {-0.03f, 1.73f, 0.18f}, magmaHot, 0.5f, 0.5f, 1.0f, 1.0f, false, bSingle(2.0f));
    mb.addBox({ 0.03f, 1.67f, 0.14f}, { 0.11f, 1.73f, 0.18f}, magmaHot, 0.5f, 0.5f, 1.0f, 1.0f, false, bSingle(2.0f));
    mb.addBox({-0.10f, 1.56f, 0.14f}, { 0.10f, 1.62f, 0.18f}, magmaMid, 0.6f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));

    // Glowing Shoulder/Elbow/Fist Magma Veins (Bones 3..6)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bUp  = bSingle(side == 0 ? 3.0f : 5.0f);
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        mb.addBox({std::min(sx * 0.28f, sx * 0.36f), 1.26f, -0.13f}, {std::max(sx * 0.28f, sx * 0.36f), 1.51f, 0.13f}, magmaMid, 0.4f, 0.4f, 1.0f, 1.0f, false, bUp);
        mb.addBox({std::min(sx * 0.55f, sx * 0.64f), 1.23f, -0.15f}, {std::max(sx * 0.55f, sx * 0.64f), 1.53f, 0.15f}, magmaMid, 0.4f, 0.4f, 1.0f, 1.0f, false, bLow);
        mb.addBox({std::min(sx * 0.80f, sx * 0.96f), 1.24f, -0.18f}, {std::max(sx * 0.80f, sx * 0.96f), 1.52f, 0.18f}, magmaHot, 0.6f, 0.6f, 1.0f, 1.0f, false, bLow);
    }

    // Molten Knee & Shin Cracks (Bones 7..10)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const float cx = sx * 0.135f;
        const Vec4 bThigh = bSingle(side == 0 ? 7.0f : 9.0f);
        const Vec4 bCalf  = bSingle(side == 0 ? 8.0f : 10.0f);
        mb.addBox({cx - 0.13f, 0.62f, -0.14f}, {cx + 0.13f, 0.69f, 0.14f}, magmaMid, 0.5f, 0.3f, 1.0f, 1.0f, false, bThigh);
        mb.addBox({cx - 0.14f, 0.24f, -0.15f}, {cx + 0.14f, 0.31f, 0.15f}, magmaMid, 0.5f, 0.3f, 1.0f, 1.0f, false, bCalf);
    }

    return std::move(mb.data);
}

// ============================================================================
// Haunted Desert Pyramid (Normalized [-0.5..+0.5] XZ, [0..1] Y, Doorway on +Z)
//   Stepped ancient sandstone exterior + grand carved portico + hollow walk-in
//   burial chamber with hieroglyph frieze & central Flamethrower altar pedestal!
// ============================================================================
MeshData buildHauntedPyramid() {
    MeshBuilder mb;
    const Vec3 sandLight{0.86f, 0.72f, 0.45f};
    const Vec3 sandMid{0.75f, 0.60f, 0.36f};
    const Vec3 sandDark{0.58f, 0.45f, 0.27f};
    const Vec3 trimGold{0.92f, 0.74f, 0.24f};
    const Vec3 trimLapis{0.16f, 0.26f, 0.48f};
    const Vec3 chamberWall{0.44f, 0.34f, 0.22f};
    const Vec3 chamberFloor{0.52f, 0.42f, 0.28f};

    // Inner burial chamber dimensions in normalized pyramid space (world scale = 36x26x36):
    //   Chamber XZ: [-0.194..+0.194] (14m x 14m), Y: [0.005..0.295] (7.5m tall)
    //   Doorway on +Z: X in [-0.061..+0.061] (4.4m wide), Y in [0.005..0.180] (4.6m tall)
    constexpr float chH = 0.194f;
    constexpr float doorHW = 0.061f;
    constexpr float doorTopY = 0.180f;
    constexpr float chTopY = 4.0f / 12.0f; // Exact tier-4 boundary so upper pyramid tiers seal hermetically over the burial chamber!

    // 1. Stepped Monumental Sandstone Pyramid Tiers (12 tiers from y=0 to y=1.0)
    constexpr int kTiers = 12;
    for (int t = 0; t < kTiers; ++t) {
        const float y0 = float(t) / float(kTiers);
        const float y1 = float(t + 1) / float(kTiers);
        const float half = lerpf(0.50f, 0.055f, y0);
        const Vec3 col = (t % 3 == 0) ? sandLight : ((t % 3 == 1) ? sandMid : sandDark);

        if (y1 <= chTopY + 0.02f) {
            // Hollow lower tiers surrounding the walk-in burial chamber & open +Z doorway corridor!
            // Back (-Z) solid mass
            mb.addBox({-half, y0, -half}, {half, y1, -chH}, col, 6.0f, 1.5f, 0.72f, 0.96f, false);
            // Left (-X) solid mass
            mb.addBox({-half, y0, -chH}, {-chH, y1, half}, col, 4.0f, 1.5f, 0.72f, 0.96f, false);
            // Right (+X) solid mass
            mb.addBox({chH, y0, -chH}, {half, y1, half}, col, 4.0f, 1.5f, 0.72f, 0.96f, false);
            if (y0 < doorTopY - 0.005f) {
                // Front (+Z) wall split cleanly around the 4.4m-wide open doorway!
                mb.addBox({-chH, y0, chH}, {-doorHW, y1, half}, col, 2.5f, 1.5f, 0.72f, 0.96f, false);
                mb.addBox({doorHW, y0, chH}, {chH, y1, half}, col, 2.5f, 1.5f, 0.72f, 0.96f, false);
            } else {
                // Solid front lintel above doorway opening
                mb.addBox({-chH, y0, chH}, {chH, y1, half}, col, 3.0f, 1.5f, 0.72f, 0.96f, false);
            }
        } else {
            // Solid stepped upper pyramid tiers rising to the gilded capstone!
            mb.addBox({-half, y0, -half}, {half, y1, half}, col, 5.0f, 1.2f, 0.76f, 0.98f, false);
        }
    }

    // 2. Smooth Sloped Corner Buttress Ribs & Golden Apex Capstone Collar
    mb.addBox({-0.065f, 0.91f, -0.065f}, {0.065f, 0.98f, 0.065f}, trimGold, 1.5f, 0.8f, 0.88f, 1.0f, false);
    // Pointed gilded capstone pyramidion tip (y = 0.98 .. 1.04)
    {
        const Vec3 apex{0.0f, 1.04f, 0.0f};
        const Vec3 c[4] = {{-0.055f, 0.98f, -0.055f}, {0.055f, 0.98f, -0.055f}, {0.055f, 0.98f, 0.055f}, {-0.055f, 0.98f, 0.055f}};
        for (int f = 0; f < 4; ++f) {
            const Vec3& a = c[f];
            const Vec3& b = c[(f + 1) & 3];
            mb.addTri(apex, b, a, {0.5f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}, trimGold, 1.0f, 0.92f, 0.92f, normalize(cross(b - apex, a - apex)));
        }
    }

    // 3. Grand Carved Entrance Portico Frame on +Z Face (Flanking Pillars + Hieroglyph Lintel)
    for (float sx : {-1.0f, 1.0f}) {
        const float px0 = std::min(sx * doorHW, sx * 0.115f);
        const float px1 = std::max(sx * doorHW, sx * 0.115f);
        mb.addBox({px0, 0.0f, 0.45f}, {px1, doorTopY + 0.035f, 0.525f}, sandLight, 1.2f, 2.2f, 0.78f, 0.98f, false);
        mb.addBox({px0 - 0.004f, 0.09f, 0.522f}, {px1 + 0.004f, 0.112f, 0.534f}, trimGold, 0.8f, 0.3f, 0.90f, 1.0f, false);
    }
    // Ornate Carved Entablature Lintel spanning over the doorway
    mb.addBox({-0.130f, doorTopY, 0.44f}, {0.130f, doorTopY + 0.055f, 0.535f}, sandDark, 2.5f, 0.8f, 0.76f, 0.96f, false);
    mb.addBox({-0.122f, doorTopY + 0.015f, 0.530f}, {0.122f, doorTopY + 0.038f, 0.542f}, trimLapis, 2.0f, 0.4f, 0.82f, 0.98f, false);
    mb.addBox({-0.025f, doorTopY + 0.010f, 0.535f}, {0.025f, doorTopY + 0.044f, 0.548f}, trimGold, 0.6f, 0.6f, 0.92f, 1.0f, false);

    // 4. Walk-In Inner Burial Chamber Floor, Hieroglyph Walls, Ceiling & Central Flamethrower Altar Pedestal!
    mb.addBox({-chH, -0.02f, -chH}, {chH, 0.005f, 0.52f}, chamberFloor, 4.0f, 4.0f, 0.74f, 0.92f, false);
    // Chamber ceiling slab at y = chTopY
    mb.addBox({-chH, chTopY - 0.015f, -chH}, {chH, chTopY + 0.015f, chH}, chamberWall, 3.0f, 3.0f, 0.58f, 0.76f, false);
    // Decorative interior gold-and-lapis frieze band running around all 4 inner walls
    mb.addBox({-chH - 0.004f, 0.145f, -chH - 0.004f}, {chH + 0.004f, 0.162f, -chH + 0.012f}, trimGold, 4.0f, 0.4f, 0.88f, 1.0f, false);
    for (float sx : {-1.0f, 1.0f}) {
        const float wx = sx * (chH - 0.008f);
        mb.addBox({wx - 0.008f, 0.145f, -chH}, {wx + 0.008f, 0.162f, chH}, trimGold, 4.0f, 0.4f, 0.88f, 1.0f, false);
        // 4 carved inner temple columns framing the Flamethrower altar
        for (float cz : {-0.115f, 0.115f}) {
            mb.addBox({sx * 0.12f - 0.016f, 0.005f, cz - 0.016f}, {sx * 0.12f + 0.016f, chTopY - 0.01f, cz + 0.016f}, sandMid, 0.8f, 2.5f, 0.70f, 0.92f, false);
        }
    }
    // Central Stepped Sandstone Flame Altar Pedestal right in the middle of the chamber!
    mb.addBox({-0.052f, 0.005f, -0.052f}, {0.052f, 0.024f, 0.052f}, sandDark, 1.2f, 0.4f, 0.75f, 0.94f, false);
    mb.addBox({-0.036f, 0.024f, -0.036f}, {0.036f, 0.044f, 0.036f}, trimGold, 1.0f, 0.4f, 0.86f, 1.00f, false);

    return std::move(mb.data);
}

// ============================================================================
// Sealed Ancient Sandstone Pyramid Tomb Door (4.4m W x 4.6m H x 0.68m Thick)
// ============================================================================
MeshData buildPyramidDoor() {
    MeshBuilder mb;
    const Vec3 stoneBase{0.68f, 0.54f, 0.34f};
    const Vec3 stoneDark{0.34f, 0.27f, 0.18f};
    const Vec3 goldTrim{0.92f, 0.74f, 0.22f};
    const Vec3 lapisTrim{0.14f, 0.28f, 0.54f};

    // Main heavy sandstone monolith door slab (X in [-2.25..+2.25], Y in [0..4.65], Z in [-0.34..+0.34])
    mb.addBox({-2.25f, 0.0f, -0.34f}, {2.25f, 4.65f, 0.34f}, stoneBase, 2.2f, 2.4f, 0.72f, 0.94f, false);
    // Sunken carved granite inner panels on both faces
    mb.addBox({-1.85f, 0.38f,  0.30f}, {1.85f, 4.25f,  0.40f}, stoneDark, 1.8f, 2.0f, 0.65f, 0.86f, false);
    mb.addBox({-1.85f, 0.38f, -0.40f}, {1.85f, 4.25f, -0.30f}, stoneDark, 1.8f, 2.0f, 0.65f, 0.86f, false);
    // Golden pharaoh cartouche border & cross-bars
    mb.addBox({-1.95f, 2.20f, 0.38f}, {1.95f, 2.45f, 0.45f}, goldTrim, 2.0f, 0.3f, 0.88f, 1.0f, false);
    mb.addBox({-0.14f, 0.45f, 0.38f}, {0.14f, 4.18f, 0.45f}, goldTrim, 0.3f, 2.0f, 0.88f, 1.0f, false);
    mb.addBox({-1.95f, 4.12f, 0.38f}, {1.95f, 4.32f, 0.46f}, lapisTrim, 2.0f, 0.3f, 0.80f, 0.96f, false);
    // 4 Carved Diamond Gem Socket Bezels on front face (+Z)
    const Vec2 sockPos[4] = {{-0.88f, 2.32f}, {0.88f, 2.32f}, {0.0f, 3.22f}, {0.0f, 1.42f}};
    for (const Vec2& sp : sockPos) {
        mb.addBox({sp.x - 0.28f, sp.y - 0.28f, 0.40f}, {sp.x + 0.28f, sp.y + 0.28f, 0.50f}, goldTrim, 0.5f, 0.5f, 0.90f, 1.0f, false);
    }
    return std::move(mb.data);
}

// ============================================================================
// Hidden World Ancient Pyramid Gem (Faceted 8-Sided Crystal + Gold Collar Ring)
//   Pure neutral-white crystal facets so albedoTint cleanly drives Ruby/Emerald/Sapphire/Amethyst!
// ============================================================================
MeshData buildPyramidGem() {
    MeshBuilder mb;
    const Vec3 whiteBright{1.00f, 1.00f, 1.00f};
    const Vec3 whiteFacet{0.86f, 0.88f, 0.94f};
    constexpr int kSides = 8;
    const float midY = 0.82f;
    const float topY = 1.56f;
    const float botY = 0.14f;
    const float rad  = 0.38f;
    const Vec3 pTop{0.0f, topY, 0.0f};
    const Vec3 pBot{0.0f, botY, 0.0f};
    for (int i = 0; i < kSides; ++i) {
        const float a0 = (TWO_PI * float(i)) / float(kSides);
        const float a1 = (TWO_PI * float(i + 1)) / float(kSides);
        const Vec3 m0{std::cos(a0) * rad, midY, std::sin(a0) * rad};
        const Vec3 m1{std::cos(a1) * rad, midY, std::sin(a1) * rad};
        const Vec3 nUp = normalize(cross(m1 - pTop, m0 - pTop));
        const Vec3 nDn = normalize(cross(m0 - pBot, m1 - pBot));
        const Vec3 col = (i & 1) ? whiteBright : whiteFacet;
        mb.addTri(pTop, m1, m0, {0.5f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}, col, 1.0f, 0.95f, 0.95f, nUp);
        mb.addTri(pBot, m0, m1, {0.5f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, whiteBright, 0.95f, 1.0f, 1.0f, nDn);
    }
    return std::move(mb.data);
}

// ============================================================================
// 10-Bone GPU-Skinned Magical Pharaoh Mummy (Body + Tattered Bandages + Nemes Crown)
//   Canonical 1.85m T-Pose matching evalSingleBone pivots (scales seamlessly as it grows!)
// ============================================================================
MeshData buildMummyBody() {
    MeshBuilder mb;
    const Vec3 linenLight{0.84f, 0.77f, 0.62f};
    const Vec3 linenMid{0.68f, 0.60f, 0.46f};
    const Vec3 linenDark{0.46f, 0.39f, 0.29f};
    const Vec3 pharaohGold{0.92f, 0.74f, 0.22f};
    const Vec3 pharaohLapis{0.14f, 0.26f, 0.56f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // 0. Wrapped Pelvis & Royal Pharaoh Sash Skirt (Bone 0)
    mb.addBox({-0.19f, 0.80f, -0.14f}, {0.19f, 1.02f, 0.14f}, linenMid, 1.5f, 1.0f, 0.74f, 0.94f, false, bSingle(0.0f));
    mb.addBox({-0.21f, 0.88f, -0.15f}, {0.21f, 0.96f, 0.15f}, pharaohGold, 1.2f, 0.4f, 0.88f, 1.0f, false, bSingle(0.0f));
    // Tattered dangling waist linen strip
    mb.addBox({-0.06f, 0.48f, 0.13f}, {0.06f, 0.90f, 0.16f}, pharaohLapis, 0.4f, 1.4f, 0.78f, 0.96f, false, bSingle(0.0f));

    // 1. Layered Criss-Cross Bandaged Torso + Broad Jeweled Pharaoh Collar (Bone 1)
    mb.addBox({-0.24f, 1.00f, -0.16f}, {0.24f, 1.48f, 0.16f}, linenLight, 2.0f, 2.0f, 0.76f, 0.96f, false, bSingle(1.0f));
    for (int b = 0; b < 4; ++b) {
        const float by = 1.03f + float(b) * 0.11f;
        mb.addBox({-0.255f, by, -0.172f}, {0.255f, by + 0.055f, 0.172f}, (b & 1) ? linenMid : linenDark, 1.8f, 0.4f, 0.70f, 0.92f, false, bSingle(1.0f));
    }
    // Broad Royal Golden & Lapis Collar across chest & shoulders
    mb.addBox({-0.27f, 1.38f, -0.18f}, {0.27f, 1.49f, 0.19f}, pharaohGold, 1.5f, 0.6f, 0.88f, 1.0f, false, bSingle(1.0f));
    mb.addBox({-0.23f, 1.33f,  0.14f}, {0.23f, 1.40f, 0.19f}, pharaohLapis, 1.2f, 0.3f, 0.82f, 0.98f, false, bSingle(1.0f));

    // 2. Bandaged Head + Iconic Striped Golden/Lapis Pharaoh Nemes Headdress (Bone 2)
    mb.addBox({-0.12f, 1.52f, -0.12f}, {0.12f, 1.79f, 0.13f}, linenLight, 1.0f, 1.2f, 0.78f, 0.96f, false, bSingle(2.0f));
    mb.addBox({-0.13f, 1.59f,  0.10f}, {0.13f, 1.65f, 0.145f}, linenDark, 0.8f, 0.3f, 0.70f, 0.90f, false, bSingle(2.0f));
    // Nemes Headdress crown & flared striped side lappets!
    mb.addBox({-0.16f, 1.74f, -0.16f}, {0.16f, 1.89f, 0.15f}, pharaohGold, 1.0f, 0.6f, 0.88f, 1.0f, false, bSingle(2.0f));
    mb.addBox({-0.04f, 1.85f,  0.12f}, {0.04f, 2.02f, 0.18f}, pharaohGold, 0.4f, 0.8f, 0.92f, 1.0f, false, bSingle(2.0f)); // Cobra Uraeus crest!
    for (float sx : {-1.0f, 1.0f}) {
        const float x0 = std::min(sx * 0.12f, sx * 0.25f);
        const float x1 = std::max(sx * 0.12f, sx * 0.25f);
        mb.addBox({x0, 1.48f, -0.10f}, {x1, 1.80f, 0.11f}, pharaohLapis, 0.6f, 1.2f, 0.78f, 0.96f, false, bSingle(2.0f));
        mb.addBox({x0 - 0.005f, 1.62f, -0.105f}, {x1 + 0.005f, 1.68f, 0.115f}, pharaohGold, 0.5f, 0.3f, 0.88f, 1.0f, false, bSingle(2.0f));
    }

    // 3..6. Bandaged Arms in Canonical T-Pose (+ trailing tattered forearm wraps!)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bUp  = bSingle(side == 0 ? 3.0f : 5.0f);
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        mb.addBox({std::min(sx * 0.18f, sx * 0.46f), 1.31f, -0.085f}, {std::max(sx * 0.18f, sx * 0.46f), 1.46f, 0.085f}, linenLight, 1.2f, 0.8f, 0.76f, 0.95f, false, bUp);
        mb.addBox({std::min(sx * 0.46f, sx * 0.76f), 1.31f, -0.078f}, {std::max(sx * 0.46f, sx * 0.76f), 1.45f, 0.078f}, linenMid,   1.2f, 0.8f, 0.74f, 0.94f, false, bLow);
        // Hanging tattered linen bandage ribbon streaming under each forearm!
        mb.addBox({std::min(sx * 0.54f, sx * 0.62f), 1.02f, -0.025f}, {std::max(sx * 0.54f, sx * 0.62f), 1.32f, 0.025f}, linenLight, 0.4f, 1.2f, 0.72f, 0.92f, false, bLow);
        // Clawed bandaged hands
        mb.addBox({std::min(sx * 0.75f, sx * 0.88f), 1.32f, -0.065f}, {std::max(sx * 0.75f, sx * 0.88f), 1.44f, 0.065f}, linenDark,  0.6f, 0.6f, 0.74f, 0.94f, false, bLow);
    }

    // 7..10. Bandaged Legs & Wrapped Ancient Sandals (Bones 7..10)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const float cx = sx * 0.115f;
        const Vec4 bThigh = bSingle(side == 0 ? 7.0f : 9.0f);
        const Vec4 bCalf  = bSingle(side == 0 ? 8.0f : 10.0f);
        mb.addBox({cx - 0.095f, 0.48f, -0.10f}, {cx + 0.095f, 0.88f, 0.10f}, linenLight, 1.0f, 1.4f, 0.74f, 0.94f, false, bThigh);
        mb.addBox({cx - 0.088f, 0.08f, -0.09f}, {cx + 0.088f, 0.48f, 0.09f}, linenMid,   1.0f, 1.4f, 0.72f, 0.92f, false, bCalf);
        mb.addBox({cx - 0.10f,  0.00f, -0.10f}, {cx + 0.10f,  0.10f, 0.17f}, linenDark,  0.8f, 0.5f, 0.72f, 0.92f, false, bCalf);
    }

    return std::move(mb.data);
}

// ============================================================================
// 10-Bone GPU-Skinned Magical Mummy Emissive Core (Cursed Eyes + Scarab Amulet + Runes!)
// ============================================================================
MeshData buildMummyCore() {
    MeshBuilder mb;
    const Vec3 curseViolet{0.82f, 0.24f, 1.00f};
    const Vec3 curseGold{1.00f, 0.82f, 0.22f};
    const Vec3 curseEmerald{0.20f, 1.00f, 0.72f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // Glowing Cursed Scarab Heart Amulet on Chest (Bone 1)
    mb.addBox({-0.085f, 1.18f, 0.155f}, {0.085f, 1.33f, 0.205f}, curseEmerald, 0.6f, 0.6f, 1.0f, 1.0f, false, bSingle(1.0f));
    mb.addBox({-0.16f,  1.23f, 0.150f}, {0.16f,  1.28f, 0.195f}, curseGold,    0.8f, 0.3f, 1.0f, 1.0f, false, bSingle(1.0f));

    // Blazing Arcane Eyes & Glowing Cobra Forehead Jewel (Bone 2)
    mb.addBox({-0.085f, 1.66f, 0.122f}, {-0.025f, 1.705f, 0.152f}, curseViolet, 0.4f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));
    mb.addBox({ 0.025f, 1.66f, 0.122f}, { 0.085f, 1.705f, 0.152f}, curseViolet, 0.4f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));
    mb.addBox({-0.025f, 1.88f, 0.165f}, { 0.025f, 1.95f,  0.205f}, curseEmerald, 0.4f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));

    // Crackling Cursed Wrist Bracer Runes (Bones 4 & 6)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        mb.addBox({std::min(sx * 0.66f, sx * 0.74f), 1.30f, -0.088f}, {std::max(sx * 0.66f, sx * 0.74f), 1.46f, 0.088f}, curseViolet, 0.5f, 0.5f, 1.0f, 1.0f, false, bLow);
    }

    return std::move(mb.data);
}

// ============================================================================
// 10-Bone GPU-Skinned Undead Skeleton Warrior (Skull, Ribcage, Bones & Khopesh Sword!)
// ============================================================================
MeshData buildSkeletonBody() {
    MeshBuilder mb;
    const Vec3 boneIvory{0.90f, 0.87f, 0.78f};
    const Vec3 boneShadow{0.66f, 0.62f, 0.52f};
    const Vec3 eyeHollow{0.08f, 0.05f, 0.10f};
    const Vec3 bronzeBlade{0.82f, 0.62f, 0.24f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // 0. Iliac Pelvis Bone (Bone 0)
    mb.addBox({-0.16f, 0.84f, -0.09f}, {0.16f, 0.96f, 0.09f}, boneShadow, 1.0f, 0.6f, 0.76f, 0.96f, false, bSingle(0.0f));

    // 1. Spine Column, Clavicles & Sculpted 4-Pair Ribcage (Bone 1)
    mb.addBox({-0.042f, 0.94f, -0.06f}, {0.042f, 1.50f, 0.03f}, boneShadow, 0.4f, 1.6f, 0.78f, 0.96f, false, bSingle(1.0f));
    mb.addBox({-0.21f,  1.41f, -0.05f}, {0.21f,  1.47f, 0.07f}, boneIvory,  1.2f, 0.3f, 0.82f, 0.98f, false, bSingle(1.0f));
    for (int r = 0; r < 4; ++r) {
        const float ry = 1.07f + float(r) * 0.088f;
        const float rw = (r == 0) ? 0.13f : ((r == 3) ? 0.16f : 0.185f);
        mb.addBox({-rw, ry, -0.08f}, {rw, ry + 0.036f, 0.105f}, boneIvory, 1.2f, 0.3f, 0.82f, 0.98f, false, bSingle(1.0f));
    }
    // Sternum plate joining ribs in front
    mb.addBox({-0.035f, 1.15f, 0.085f}, {0.035f, 1.42f, 0.118f}, boneIvory, 0.4f, 0.8f, 0.84f, 0.98f, false, bSingle(1.0f));

    // 2. Sculpted Skull, Hollow Eye Sockets & Jawbone (Bone 2)
    mb.addBox({-0.11f, 1.58f, -0.11f}, {0.11f, 1.80f, 0.12f}, boneIvory, 0.9f, 0.9f, 0.84f, 1.00f, false, bSingle(2.0f));
    mb.addBox({-0.075f, 1.51f, -0.06f}, {0.075f, 1.59f, 0.10f}, boneShadow, 0.6f, 0.5f, 0.78f, 0.96f, false, bSingle(2.0f));
    mb.addBox({-0.075f, 1.66f, 0.105f}, {-0.022f, 1.71f, 0.132f}, eyeHollow, 0.3f, 0.3f, 0.40f, 0.50f, false, bSingle(2.0f));
    mb.addBox({ 0.022f, 1.66f, 0.105f}, { 0.075f, 1.71f, 0.132f}, eyeHollow, 0.3f, 0.3f, 0.40f, 0.50f, false, bSingle(2.0f));

    // 3..6. Slender Arm Bones + Ancient Curved Khopesh Sword in Right Hand (Bone 6)!
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bUp  = bSingle(side == 0 ? 3.0f : 5.0f);
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        mb.addBox({std::min(sx * 0.19f, sx * 0.46f), 1.35f, -0.036f}, {std::max(sx * 0.19f, sx * 0.46f), 1.42f, 0.036f}, boneIvory, 0.8f, 0.4f, 0.82f, 0.98f, false, bUp);
        mb.addBox({std::min(sx * 0.46f, sx * 0.76f), 1.355f,-0.032f}, {std::max(sx * 0.46f, sx * 0.76f), 1.415f,0.032f}, boneShadow,0.8f, 0.4f, 0.80f, 0.96f, false, bLow);
        mb.addBox({std::min(sx * 0.75f, sx * 0.84f), 1.34f, -0.045f}, {std::max(sx * 0.75f, sx * 0.84f), 1.43f, 0.045f}, boneIvory, 0.4f, 0.4f, 0.82f, 0.98f, false, bLow);
        if (side == 1) {
            // Ancient Bronze-Gold Curved Egyptian Khopesh Sword gripped in right hand!
            mb.addBox({0.78f, 1.36f, 0.02f}, {0.84f, 1.42f, 0.28f}, boneShadow,  0.4f, 0.8f, 0.78f, 0.96f, false, bLow);
            mb.addBox({0.79f, 1.35f, 0.28f}, {0.85f, 1.44f, 0.72f}, bronzeBlade, 0.5f, 1.4f, 0.90f, 1.00f, false, bLow);
            mb.addBox({0.79f, 1.37f, 0.66f}, {0.93f, 1.45f, 0.92f}, bronzeBlade, 0.6f, 0.8f, 0.92f, 1.00f, false, bLow);
        }
    }

    // 7..10. Slender Femur, Kneecaps, Tibia & Skeletal Feet (Bones 7..10)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const float cx = sx * 0.11f;
        const Vec4 bThigh = bSingle(side == 0 ? 7.0f : 9.0f);
        const Vec4 bCalf  = bSingle(side == 0 ? 8.0f : 10.0f);
        mb.addBox({cx - 0.042f, 0.48f, -0.042f}, {cx + 0.042f, 0.88f, 0.042f}, boneIvory,  0.5f, 1.2f, 0.82f, 0.98f, false, bThigh);
        mb.addBox({cx - 0.052f, 0.44f, -0.052f}, {cx + 0.052f, 0.52f, 0.058f}, boneShadow, 0.4f, 0.4f, 0.80f, 0.96f, false, bThigh);
        mb.addBox({cx - 0.038f, 0.07f, -0.038f}, {cx + 0.038f, 0.48f, 0.038f}, boneIvory,  0.5f, 1.2f, 0.80f, 0.96f, false, bCalf);
        mb.addBox({cx - 0.058f, 0.00f, -0.06f},  {cx + 0.058f, 0.07f, 0.14f},  boneShadow, 0.6f, 0.4f, 0.78f, 0.96f, false, bCalf);
    }

    return std::move(mb.data);
}

// ============================================================================
// Heavy Industrial & Ancient-Altar Flamethrower Weapon (Facing +Z, Twin Tanks + Pilot Tip!)
// ============================================================================
MeshData buildWeaponFlamethrower() {
    MeshBuilder mb;
    const Vec3 tankRed{0.82f, 0.16f, 0.10f};
    const Vec3 darkSteel{0.18f, 0.19f, 0.22f};
    const Vec3 brassValve{0.86f, 0.66f, 0.22f};
    const Vec3 pilotFlame{1.00f, 0.62f, 0.12f};

    // Heavy gunmetal receiver frame, rear stock & pistol grip
    mb.addBox({-0.058f, -0.050f, -0.24f}, {0.058f, 0.068f, 0.34f}, darkSteel, 1.0f, 0.6f, 0.78f, 0.96f, true);
    mb.addBox({-0.044f, -0.062f, -0.38f}, {0.044f, 0.045f, -0.22f}, darkSteel, 0.6f, 0.5f, 0.74f, 0.94f, true);
    mb.addBox({-0.028f, -0.185f, -0.14f}, {0.028f, -0.042f, -0.06f}, darkSteel, 0.4f, 0.5f, 0.72f, 0.92f, true);

    // Twin Underslung Crimson Pressurized Napalm Fuel Canisters + Brass Pressure Manifold!
    for (float sx : {-0.052f, 0.052f}) {
        mb.addCylinder({sx, -0.115f, -0.02f}, {sx, -0.115f, 0.34f}, 0.046f, 0.046f, 10, tankRed, true, true, 0.84f, 0.98f);
        mb.addCylinder({sx, -0.115f,  0.34f}, {sx, -0.115f, 0.38f}, 0.032f, 0.022f, 8,  brassValve, true, true, 0.88f, 1.00f);
    }
    mb.addBox({-0.075f, -0.075f, 0.28f}, {0.075f, -0.035f, 0.37f}, brassValve, 0.6f, 0.4f, 0.88f, 1.00f, true);

    // Perforated Heat-Shield Barrel, Brass Cooling Collars & Twin Igniter Nozzle Prongs
    mb.addCylinder({0.0f, 0.018f, 0.32f}, {0.0f, 0.018f, 0.86f}, 0.034f, 0.028f, 10, darkSteel, false, true, 0.80f, 0.96f);
    for (float bz : {0.44f, 0.58f, 0.72f}) {
        mb.addCylinder({0.0f, 0.018f, bz - 0.020f}, {0.0f, 0.018f, bz + 0.020f}, 0.044f, 0.044f, 10, brassValve, true, true, 0.88f, 1.00f);
    }
    // Wide flared flame nozzle cone + glowing pilot flame igniter tip!
    mb.addCylinder({0.0f, 0.018f, 0.84f}, {0.0f, 0.018f, 0.94f}, 0.028f, 0.048f, 10, darkSteel, false, true, 0.78f, 0.95f);
    mb.addBox({-0.014f, -0.048f, 0.82f}, {0.014f, -0.012f, 0.96f}, brassValve, 0.3f, 0.5f, 0.88f, 1.00f, true);
    mb.addEllipsoid({0.0f, -0.010f, 0.965f}, {0.028f, 0.036f, 0.036f}, 6, 8, pilotFlame, 0.0f, 1u, 1.00f, 1.00f);
    return std::move(mb.data);
}

// ============================================================================
// Monumental Glacial Ice Cave (Normalized [-0.5..+0.5] XZ, [0..1] Y, Mouth on +Z)
//   Jagged frosted glacier mountain shell + wide icicle-draped arched mouth +
//   hollow walk-in frozen cavern & crystalline Magic Diamond pedestal!
// ============================================================================
MeshData buildIceCave() {
    MeshBuilder mb;
    const Vec3 snowCap{0.93f, 0.97f, 1.00f};
    const Vec3 iceLight{0.72f, 0.90f, 1.00f};
    const Vec3 iceMid{0.44f, 0.74f, 0.94f};
    const Vec3 iceDeep{0.22f, 0.52f, 0.78f};

    // Inner hollow chamber: X in [-0.35..+0.35], Z in [-0.35..+0.50], Y in [0.006..0.58]
    // Wide arched mouth on +Z: X in [-0.20..+0.20], Y in [0.006..0.54]
    constexpr float chX = 0.35f;
    constexpr float chZ = 0.35f;
    constexpr float mouthX = 0.20f;
    constexpr float vaultY = 0.58f;

    // 1. Glistening Frozen Cavern Floor Slab
    mb.addBox({-0.46f, -0.03f, -0.46f}, {0.46f, 0.006f, 0.52f}, iceLight, 4.0f, 4.0f, 0.82f, 0.98f, false);

    // 2. Thick Faceted Glacial Walls (Back -Z, Left -X, Right +X, Front Mouth Jambs +Z)
    mb.addBox({-0.50f, 0.0f, -0.50f}, {0.50f, vaultY, -chZ}, iceMid, 4.0f, 2.5f, 0.76f, 0.96f, false);
    mb.addBox({-0.50f, 0.0f, -chZ},   {-chX,  vaultY, 0.48f}, iceMid, 3.5f, 2.5f, 0.76f, 0.96f, false);
    mb.addBox({ chX,   0.0f, -chZ},   {0.50f, vaultY, 0.48f}, iceMid, 3.5f, 2.5f, 0.76f, 0.96f, false);
    mb.addBox({-chX,   0.0f,  0.34f}, {-mouthX, vaultY, 0.50f}, iceLight, 2.0f, 2.5f, 0.80f, 0.98f, false);
    mb.addBox({ mouthX,0.0f,  0.34f}, { chX,    vaultY, 0.50f}, iceLight, 2.0f, 2.5f, 0.80f, 0.98f, false);

    // 3. Stepped Snow-Capped Glacier Peak Roof Vault + Downward-Facing Interior Ice Ceiling!
    mb.addBox({-0.48f, vaultY - 0.02f, -0.48f}, {0.48f, 0.74f, 0.50f}, iceLight, 4.0f, 1.5f, 0.82f, 0.98f, false);
    mb.addBox({-0.38f, 0.73f, -0.38f},          {0.38f, 0.88f, 0.38f}, snowCap,  3.5f, 1.2f, 0.86f, 1.00f, false);
    mb.addBox({-0.24f, 0.87f, -0.24f},          {0.24f, 0.98f, 0.24f}, snowCap,  2.5f, 1.0f, 0.90f, 1.00f, false);
    // Pointed glacial mountain peak crown on top of the Ice Cave (y = 0.98 .. 1.18)!
    {
        const Vec3 pk{0.0f, 1.18f, -0.04f};
        const Vec3 c[4] = {{-0.34f, 0.86f, -0.34f}, {0.34f, 0.86f, -0.34f}, {0.34f, 0.86f, 0.34f}, {-0.34f, 0.86f, 0.34f}};
        for (int f = 0; f < 4; ++f) {
            const Vec3& a = c[f];
            const Vec3& b = c[(f + 1) & 3];
            mb.addTri(pk, b, a, {0.5f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}, (f & 1) ? snowCap : iceLight, 1.0f, 0.94f, 0.94f, normalize(cross(b - pk, a - pk)));
        }
    }
    // Explicit inward/downward-facing (-Y) ice vault ceiling quad so looking up inside the cavern is 100% sealed!
    {
        const float cy = vaultY - 0.015f;
        const Vec3 c0{-0.37f, cy, -0.37f};
        const Vec3 c1{ 0.37f, cy, -0.37f};
        const Vec3 c2{ 0.37f, cy,  0.50f};
        const Vec3 c3{-0.37f, cy,  0.50f};
        mb.addTri(c0, c1, c2, {0,0}, {1,0}, {1,1}, iceMid,   0.82f, 0.86f, 0.86f, {0.0f, -1.0f, 0.0f});
        mb.addTri(c0, c2, c3, {0,0}, {1,1}, {0,1}, iceLight, 0.82f, 0.86f, 0.86f, {0.0f, -1.0f, 0.0f});
    }

    // 4. Jagged Exterior Glacial Buttress Spires & Dramatic Hanging Icicle Teeth across Mouth Arch!
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.26f - 0.08f, 0.0f, 0.44f}, {sx * 0.26f + 0.08f, 0.68f, 0.55f}, iceDeep, 1.0f, 2.5f, 0.76f, 0.96f, false);
        mb.addBox({sx * 0.42f - 0.10f, 0.0f, -0.10f}, {sx * 0.42f + 0.10f, 0.80f, 0.18f}, iceMid, 1.2f, 2.8f, 0.78f, 0.96f, false);
    }
    // 7 jagged hanging icicles framing the top of the +Z entrance arch!
    for (int ic = 0; ic < 7; ++ic) {
        const float ix = lerpf(-mouthX + 0.025f, mouthX - 0.025f, float(ic) / 6.0f);
        const float len = 0.09f + 0.06f * float((ic + 1) % 3);
        const float r = 0.024f;
        const Vec3 tip{ix, vaultY - 0.02f - len, 0.48f};
        const Vec3 b0{ix - r, vaultY - 0.01f, 0.48f - r};
        const Vec3 b1{ix + r, vaultY - 0.01f, 0.48f - r};
        const Vec3 b2{ix + r, vaultY - 0.01f, 0.48f + r};
        const Vec3 b3{ix - r, vaultY - 0.01f, 0.48f + r};
        mb.addTri(tip, b0, b1, {0.5f,0}, {0,1}, {1,1}, iceLight, 1.0f, 0.94f, 0.94f, normalize(cross(b0 - tip, b1 - tip)));
        mb.addTri(tip, b1, b2, {0.5f,0}, {0,1}, {1,1}, snowCap,  1.0f, 0.96f, 0.96f, normalize(cross(b1 - tip, b2 - tip)));
        mb.addTri(tip, b2, b3, {0.5f,0}, {0,1}, {1,1}, iceLight, 1.0f, 0.94f, 0.94f, normalize(cross(b2 - tip, b3 - tip)));
        mb.addTri(tip, b3, b0, {0.5f,0}, {0,1}, {1,1}, iceMid,   1.0f, 0.92f, 0.92f, normalize(cross(b3 - tip, b0 - tip)));
    }

    // 5. Sculpted Crystalline Ice Pedestal inside the cavern for the Magic Diamond (at local z = +0.17)
    mb.addBox({-0.055f, 0.006f, 0.12f}, {0.055f, 0.036f, 0.22f}, iceDeep,  1.0f, 0.4f, 0.80f, 0.98f, false);
    mb.addBox({-0.035f, 0.036f, 0.14f}, {0.035f, 0.068f, 0.20f}, iceLight, 0.8f, 0.4f, 0.88f, 1.00f, false);

    return std::move(mb.data);
}

// ============================================================================
// Sparkling Royal Brilliant-Cut Magic Diamond (10-Sided Crown + Pavilion + Frost Shards)
// ============================================================================
MeshData buildIceMagicDiamond() {
    MeshBuilder mb;
    const Vec3 dPure{0.96f, 0.99f, 1.00f};
    const Vec3 dCyan{0.48f, 0.92f, 1.00f};
    const Vec3 dDeep{0.26f, 0.72f, 1.00f};

    constexpr int kSides = 10;
    const float tableY  = 1.92f;
    const float girdleY = 1.48f;
    const float tipY    = 0.36f;
    const float tableR  = 0.42f;
    const float girdleR = 0.72f;
    const Vec3 pTop{0.0f, tableY + 0.05f, 0.0f};
    const Vec3 pBot{0.0f, tipY, 0.0f};

    for (int i = 0; i < kSides; ++i) {
        const float a0 = (TWO_PI * float(i)) / float(kSides);
        const float a1 = (TWO_PI * float(i + 1)) / float(kSides);
        const Vec3 t0{std::cos(a0) * tableR,  tableY,  std::sin(a0) * tableR};
        const Vec3 t1{std::cos(a1) * tableR,  tableY,  std::sin(a1) * tableR};
        const Vec3 g0{std::cos(a0) * girdleR, girdleY, std::sin(a0) * girdleR};
        const Vec3 g1{std::cos(a1) * girdleR, girdleY, std::sin(a1) * girdleR};
        const Vec3 crownCol = (i & 1) ? dPure : dCyan;
        const Vec3 pavCol   = (i & 1) ? dCyan : dDeep;
        // Flat sparkling table cap
        mb.addTri(pTop, t1, t0, {0.5f,1}, {1,0}, {0,0}, dPure, 1.0f, 1.0f, 1.0f, {0.0f, 1.0f, 0.0f});
        // Angled crown bezel quad
        const Vec3 nCr = normalize(cross(g1 - t0, g0 - t0));
        mb.addTri(t0, t1, g1, {0,1}, {1,1}, {1,0}, crownCol, 1.0f, 0.96f, 0.96f, nCr);
        mb.addTri(t0, g1, g0, {0,1}, {1,0}, {0,0}, crownCol, 1.0f, 0.96f, 0.96f, nCr);
        // Deep tapered brilliant-cut pavilion facets
        const Vec3 nPv = normalize(cross(g0 - pBot, g1 - pBot));
        mb.addTri(pBot, g0, g1, {0.5f,0}, {0,1}, {1,1}, pavCol, 0.96f, 1.0f, 1.0f, nPv);
    }

    // 4 Orbiting Diamond Frost Shards
    for (int s = 0; s < 4; ++s) {
        const float a = (TWO_PI * float(s)) / 4.0f;
        const Vec3 sc{std::cos(a) * 1.08f, 1.32f + 0.16f * ((s & 1) ? 1.0f : -1.0f), std::sin(a) * 1.08f};
        mb.addBox(sc - Vec3{0.08f, 0.24f, 0.08f}, sc + Vec3{0.08f, 0.24f, 0.08f}, (s & 1) ? dPure : dCyan, 0.5f, 0.8f, 1.0f, 1.0f, false);
    }
    return std::move(mb.data);
}

// ============================================================================
// Faceted Glacial Ice Prison Encasing the Frozen Abominable Snow Monster!
// ============================================================================
MeshData buildIcePrison() {
    MeshBuilder mb;
    const Vec3 icePrism{0.58f, 0.88f, 1.00f};
    const Vec3 iceEdge{0.84f, 0.96f, 1.00f};
    // Semi-open jagged crystalline ice encasement pillars framing the frozen Yeti so you clearly see it inside!
    mb.addBox({-3.6f, 0.0f, -3.2f}, {3.6f, 0.85f, 3.2f}, iceEdge, 2.0f, 0.6f, 0.84f, 1.0f, false);
    for (int i = 0; i < 6; ++i) {
        const float a = (TWO_PI * float(i)) / 6.0f + 0.35f;
        const float rx = std::cos(a) * 2.85f;
        const float rz = std::sin(a) * 2.45f;
        const float h = 6.2f + float(i % 3) * 1.6f;
        const float w = 0.72f + float(i % 2) * 0.24f;
        mb.addBox({rx - w, 0.0f, rz - w}, {rx + w, h, rz + w}, (i & 1) ? icePrism : iceEdge, 1.0f, 2.2f, 0.80f, 0.98f, false);
    }
    return std::move(mb.data);
}

// ============================================================================
// 10-Bone GPU-Skinned Abominable Snow Monster (Yeti Titan — Largest Monster!)
//   Canonical 1.85m T-Pose (frozen 4.2x = 7.8m -> awakens to 46.0x = 85.1m TALL!)
// ============================================================================
MeshData buildYetiBody() {
    MeshBuilder mb;
    const Vec3 furWhite{0.93f, 0.96f, 1.00f};
    const Vec3 furFrost{0.76f, 0.88f, 0.97f};
    const Vec3 skinGlacier{0.44f, 0.68f, 0.88f};
    const Vec3 iceSpike{0.54f, 0.86f, 1.00f};
    const Vec3 hornDark{0.18f, 0.28f, 0.42f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // 0. Shaggy Snow-White Pelvis & Furred Belt (Bone 0)
    mb.addBox({-0.27f, 0.78f, -0.19f}, {0.27f, 1.03f, 0.19f}, furFrost, 1.6f, 1.0f, 0.78f, 0.96f, false, bSingle(0.0f));

    // 1. Hulking Broad Shaggy Snow-Beast Torso, Humped Fur Shoulders & Glacier Ice Spikes (Bone 1)
    mb.addBox({-0.39f, 0.98f, -0.25f}, {0.39f, 1.52f, 0.25f}, furWhite, 2.2f, 1.8f, 0.82f, 0.98f, false, bSingle(1.0f));
    mb.addBox({-0.30f, 1.04f,  0.18f}, {0.30f, 1.44f, 0.30f}, furFrost, 1.6f, 1.2f, 0.80f, 0.98f, false, bSingle(1.0f));
    // Giant shaggy snow-ape shoulder humps + jagged ice crystal ridge spikes!
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.24f - 0.18f, 1.42f, -0.23f}, {sx * 0.24f + 0.18f, 1.64f, 0.23f}, furWhite, 1.4f, 1.0f, 0.84f, 1.00f, false, bSingle(1.0f));
        mb.addBox({sx * 0.30f - 0.06f, 1.60f, -0.08f}, {sx * 0.30f + 0.06f, 1.86f, 0.08f}, iceSpike, 0.6f, 1.2f, 0.88f, 1.00f, false, bSingle(1.0f));
    }
    for (int sp = 0; sp < 4; ++sp) {
        const float sy = 1.06f + float(sp) * 0.14f;
        mb.addBox({-0.07f, sy, -0.40f}, {0.07f, sy + 0.12f, -0.22f}, iceSpike, 0.5f, 0.5f, 0.84f, 1.00f, false, bSingle(1.0f));
    }

    // 2. Horned Snarling Abominable Yeti Head, Frost Beard & Curved Ice Horns (Bone 2)
    mb.addBox({-0.18f, 1.54f, -0.17f}, {0.18f, 1.86f, 0.18f}, furWhite, 1.2f, 1.2f, 0.84f, 1.00f, false, bSingle(2.0f));
    mb.addBox({-0.14f, 1.58f,  0.14f}, {0.14f, 1.78f, 0.21f}, skinGlacier, 1.0f, 0.8f, 0.78f, 0.96f, false, bSingle(2.0f));
    mb.addBox({-0.16f, 1.44f,  0.08f}, {0.16f, 1.58f, 0.20f}, furFrost, 1.0f, 0.6f, 0.82f, 0.98f, false, bSingle(2.0f)); // Shaggy frost beard!
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.17f - 0.045f, 1.78f, -0.06f}, {sx * 0.17f + 0.045f, 2.04f, 0.07f}, hornDark, 0.5f, 1.0f, 0.80f, 0.98f, false, bSingle(2.0f));
    }

    // 3..6. Massive Shaggy Gorilla-Like Arms & Huge Frost-Clawed Smash Fists (Canonical T-Pose along +-X!)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bUp  = bSingle(side == 0 ? 3.0f : 5.0f);
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        mb.addBox({std::min(sx * 0.20f, sx * 0.50f), 1.25f, -0.14f}, {std::max(sx * 0.20f, sx * 0.50f), 1.53f, 0.14f}, furWhite, 1.4f, 1.0f, 0.82f, 0.98f, false, bUp);
        mb.addBox({std::min(sx * 0.50f, sx * 0.82f), 1.21f, -0.16f}, {std::max(sx * 0.50f, sx * 0.82f), 1.55f, 0.16f}, furFrost, 1.4f, 1.0f, 0.80f, 0.98f, false, bLow);
        mb.addBox({std::min(sx * 0.79f, sx * 1.02f), 1.18f, -0.19f}, {std::max(sx * 0.79f, sx * 1.02f), 1.58f, 0.19f}, skinGlacier, 1.2f, 1.0f, 0.78f, 0.96f, false, bLow);
    }

    // 7..10. Thick Pillar Snow-Beast Thighs, Shaggy Calves & Giant Stomping Yeti Feet (Bones 7..10)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const float cx = sx * 0.15f;
        const Vec4 bThigh = bSingle(side == 0 ? 7.0f : 9.0f);
        const Vec4 bCalf  = bSingle(side == 0 ? 8.0f : 10.0f);
        mb.addBox({cx - 0.14f, 0.48f, -0.15f}, {cx + 0.14f, 0.90f, 0.15f}, furWhite, 1.2f, 1.4f, 0.82f, 0.98f, false, bThigh);
        mb.addBox({cx - 0.15f, 0.08f, -0.16f}, {cx + 0.15f, 0.48f, 0.16f}, furFrost, 1.2f, 1.4f, 0.80f, 0.98f, false, bCalf);
        mb.addBox({cx - 0.17f, 0.00f, -0.17f}, {cx + 0.17f, 0.13f, 0.25f}, skinGlacier, 1.2f, 0.6f, 0.78f, 0.96f, false, bCalf);
    }
    return std::move(mb.data);
}

// ============================================================================
// 10-Bone GPU-Skinned Abominable Snow Monster Emissive Core (Glowing Ice Eyes & Frost Veins!)
// ============================================================================
MeshData buildYetiCore() {
    MeshBuilder mb;
    const Vec3 iceGlow{0.34f, 0.94f, 1.00f};
    const Vec3 iceHot{0.85f, 0.98f, 1.00f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // Glowing Frost Crystal Heart on Chest (Bone 1)
    mb.addBox({-0.12f, 1.18f, 0.27f}, {0.12f, 1.40f, 0.33f}, iceGlow, 0.8f, 0.8f, 1.0f, 1.0f, false, bSingle(1.0f));
    // Blazing Glacial Cyan Eyes & Roaring Frost Maw (Bone 2)
    mb.addBox({-0.11f, 1.70f, 0.19f}, {-0.03f, 1.75f, 0.23f}, iceHot,  0.4f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));
    mb.addBox({ 0.03f, 1.70f, 0.19f}, { 0.11f, 1.75f, 0.23f}, iceHot,  0.4f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));
    mb.addBox({-0.09f, 1.59f, 0.19f}, { 0.09f, 1.65f, 0.23f}, iceGlow, 0.6f, 0.4f, 1.0f, 1.0f, false, bSingle(2.0f));
    return std::move(mb.data);
}

// ============================================================================
// 10-Bone GPU-Skinned Evil Snowman (3 Snowballs, Top Hat, Carrot Nose, Red Eyes, Twig Arms!)
// ============================================================================
MeshData buildEvilSnowman() {
    MeshBuilder mb;
    const Vec3 snowPure{0.94f, 0.97f, 1.00f};
    const Vec3 snowShade{0.82f, 0.90f, 0.98f};
    const Vec3 coalBlack{0.08f, 0.08f, 0.10f};
    const Vec3 scarfRed{0.88f, 0.12f, 0.14f};
    const Vec3 carrotOrange{1.00f, 0.46f, 0.06f};
    const Vec3 twigWood{0.34f, 0.22f, 0.12f};
    auto bSingle = [](float id) -> Vec4 { return {id, 1.0f, 0.0f, 0.0f}; };

    // 0. Stout Lower Snowball Base (Bones 0 + 7/9 subtle waddle)
    mb.addEllipsoid({0.0f, 0.46f, 0.0f}, {0.42f, 0.45f, 0.42f}, 8, 12, snowShade, 0.02f, 9101u, 0.84f, 1.00f, bSingle(0.0f));

    // 1. Mid Snowball Torso + Crimson Scarf + 3 Coal Buttons (Bone 1)
    mb.addEllipsoid({0.0f, 1.08f, 0.0f}, {0.33f, 0.32f, 0.33f}, 8, 12, snowPure, 0.02f, 9102u, 0.86f, 1.00f, bSingle(1.0f));
    for (int cb = 0; cb < 3; ++cb) {
        const float by = 0.94f + float(cb) * 0.12f;
        mb.addBox({-0.035f, by - 0.035f, 0.30f}, {0.035f, by + 0.035f, 0.36f}, coalBlack, 0.3f, 0.3f, 0.65f, 0.85f, false, bSingle(1.0f));
    }
    // Red winter scarf wrapped around neck + trailing scarf tail
    mb.addBox({-0.26f, 1.34f, -0.25f}, {0.26f, 1.44f, 0.26f}, scarfRed, 1.0f, 0.4f, 0.80f, 0.98f, false, bSingle(1.0f));
    mb.addBox({ 0.10f, 1.05f,  0.24f}, {0.21f, 1.38f, 0.31f}, scarfRed, 0.4f, 1.0f, 0.80f, 0.98f, false, bSingle(1.0f));

    // 2. Sinister Snowman Head, Glowing Crimson Eyes, Carrot Nose & Black Top Hat (Bone 2)
    mb.addEllipsoid({0.0f, 1.62f, 0.0f}, {0.24f, 0.23f, 0.24f}, 8, 12, snowPure, 0.015f, 9103u, 0.88f, 1.00f, bSingle(2.0f));
    // Angry glowing red eyes & dark scowling brow
    mb.addBox({-0.11f, 1.65f, 0.21f}, {-0.04f, 1.71f, 0.26f}, scarfRed, 0.3f, 0.3f, 1.00f, 1.00f, false, bSingle(2.0f));
    mb.addBox({ 0.04f, 1.65f, 0.21f}, { 0.11f, 1.71f, 0.26f}, scarfRed, 0.3f, 0.3f, 1.00f, 1.00f, false, bSingle(2.0f));
    // Pointed Orange Carrot Nose jutting forward (+Z)!
    mb.addBox({-0.035f, 1.57f, 0.22f}, {0.035f, 1.63f, 0.44f}, carrotOrange, 0.4f, 0.8f, 0.86f, 1.00f, false, bSingle(2.0f));
    // Jagged sinister coal grin
    mb.addBox({-0.11f, 1.50f, 0.21f}, {0.11f, 1.54f, 0.26f}, coalBlack, 0.6f, 0.2f, 0.65f, 0.85f, false, bSingle(2.0f));
    // Jaunty Black Top Hat + Crimson Hatband!
    mb.addBox({-0.30f, 1.80f, -0.30f}, {0.30f, 1.86f, 0.30f}, coalBlack, 1.0f, 0.3f, 0.65f, 0.85f, false, bSingle(2.0f));
    mb.addBox({-0.19f, 1.86f, -0.19f}, {0.19f, 1.93f, 0.19f}, scarfRed,  0.8f, 0.3f, 0.82f, 0.98f, false, bSingle(2.0f));
    mb.addBox({-0.18f, 1.93f, -0.18f}, {0.18f, 2.18f, 0.18f}, coalBlack, 0.8f, 0.8f, 0.65f, 0.85f, false, bSingle(2.0f));

    // 3..6. Gnarled Dark-Wood Twig Arms & Forked Claw Twigs (Canonical T-Pose!)
    for (int side = 0; side < 2; ++side) {
        const float sx = (side == 0) ? -1.0f : 1.0f;
        const Vec4 bUp  = bSingle(side == 0 ? 3.0f : 5.0f);
        const Vec4 bLow = bSingle(side == 0 ? 4.0f : 6.0f);
        mb.addBox({std::min(sx * 0.26f, sx * 0.56f), 1.35f, -0.032f}, {std::max(sx * 0.26f, sx * 0.56f), 1.42f, 0.032f}, twigWood, 0.8f, 0.4f, 0.72f, 0.92f, false, bUp);
        mb.addBox({std::min(sx * 0.56f, sx * 0.86f), 1.36f, -0.026f}, {std::max(sx * 0.56f, sx * 0.86f), 1.41f, 0.026f}, twigWood, 0.8f, 0.4f, 0.72f, 0.92f, false, bLow);
        mb.addBox({std::min(sx * 0.82f, sx * 0.96f), 1.38f, -0.02f},  {std::max(sx * 0.82f, sx * 0.96f), 1.48f, 0.02f},  twigWood, 0.4f, 0.4f, 0.72f, 0.92f, false, bLow);
    }

    return std::move(mb.data);
}

// Monumental Walk-In Golden-Jade & Mossy-Sandstone Jungle Palace (normalized 1x1x1 -> scaled 38x22x38m!)
// Local +Z front wall has an open arched temple doorway (x in [-0.072..+0.072], y in [0..0.29])!
MeshData buildJunglePalace() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec4 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, {col.x, col.y, col.z});
    };
    const Vec4 stoneBase{0.54f, 0.50f, 0.38f, 1.0f};
    const Vec4 mossyWall{0.34f, 0.46f, 0.30f, 1.0f};
    const Vec4 jadeTrim {0.14f, 0.66f, 0.44f, 1.0f};
    const Vec4 goldTrim {0.95f, 0.76f, 0.22f, 1.0f};
    const Vec4 royalPink{0.92f, 0.36f, 0.68f, 1.0f};
    const Vec4 floorCol {0.26f, 0.42f, 0.30f, 1.0f};
    const Vec4 innerWall{0.38f, 0.34f, 0.26f, 1.0f};

    // 1. Stepped Mossy-Sandstone Plinth Floor & Royal Emerald-Pink Throne Carpet Runner
    box({0.0f, 0.008f, 0.0f}, {0.98f, 0.016f, 0.98f}, floorCol);
    box({0.0f, 0.018f, 0.02f}, {0.15f, 0.006f, 0.78f}, royalPink);
    box({0.0f, 0.019f, 0.02f}, {0.17f, 0.004f, 0.80f}, goldTrim);

    // Raised Royal Tiger King Throne Dais & Ornate Golden Throne Backrest at back (-Z)!
    box({0.0f, 0.025f, -0.26f}, {0.34f, 0.032f, 0.24f}, stoneBase);
    box({0.0f, 0.044f, -0.28f}, {0.26f, 0.022f, 0.18f}, goldTrim);
    box({0.0f, 0.18f,  -0.36f}, {0.22f, 0.26f,  0.035f}, goldTrim);
    box({0.0f, 0.20f,  -0.345f},{0.17f, 0.20f,  0.018f}, royalPink);

    // 2. Solid Walk-In Outer & Inner Palace Walls (open front doorway x in [-0.075..+0.075], y < 0.29!)
    box({0.0f,   0.29f, -0.45f}, {0.96f, 0.56f, 0.09f}, mossyWall);
    box({0.0f,   0.29f, -0.402f},{0.82f, 0.54f, 0.018f}, innerWall);
    box({-0.45f, 0.29f,  0.0f},  {0.09f, 0.56f, 0.96f}, mossyWall);
    box({ 0.45f, 0.29f,  0.0f},  {0.09f, 0.56f, 0.96f}, mossyWall);
    // Front wall (+Z): Left pier, Right pier, and Lintel above doorway!
    box({-0.288f, 0.29f, 0.45f}, {0.42f, 0.56f, 0.09f}, mossyWall);
    box({ 0.288f, 0.29f, 0.45f}, {0.42f, 0.56f, 0.09f}, mossyWall);
    box({ 0.0f,   0.43f, 0.45f}, {0.18f, 0.28f, 0.09f}, mossyWall);
    // Ornate Golden-Jade Doorway Arch Frame & Carved Royal Pink Tiger Crest Pediment!
    box({-0.088f, 0.15f,  0.495f}, {0.026f, 0.30f,  0.045f}, goldTrim);
    box({ 0.088f, 0.15f,  0.495f}, {0.026f, 0.30f,  0.045f}, goldTrim);
    box({ 0.0f,   0.305f, 0.500f}, {0.23f,  0.042f, 0.065f}, goldTrim);
    box({ 0.0f,   0.355f, 0.500f}, {0.16f,  0.055f, 0.055f}, jadeTrim);
    box({ 0.0f,   0.358f, 0.525f}, {0.07f,  0.045f, 0.025f}, royalPink);

    // 3. Carved Outer Colonnade & Interior Throne Hall Golden-Jade Columns!
    for (float sx : {-0.38f, -0.22f, 0.22f, 0.38f}) {
        box({sx, 0.28f,  0.515f}, {0.042f, 0.54f,  0.042f}, stoneBase);
        box({sx, 0.545f, 0.515f}, {0.060f, 0.032f, 0.060f}, goldTrim);
    }
    for (float sx : {-0.26f, 0.26f}) {
        for (float sz : {-0.22f, 0.04f, 0.28f}) {
            box({sx, 0.27f, sz}, {0.040f, 0.52f,  0.040f}, stoneBase);
            box({sx, 0.52f, sz}, {0.056f, 0.030f, 0.056f}, jadeTrim);
        }
    }

    // 4. Stepped Angkor / Mesoamerican Golden-Jade Tiered Temple Roof & Crown Spire (y = 0.55..1.00)!
    box({0.0f, 0.575f, 0.0f}, {1.04f, 0.055f, 1.04f}, jadeTrim);
    box({0.0f, 0.615f, 0.0f}, {1.00f, 0.030f, 1.00f}, goldTrim);
    box({0.0f, 0.685f, 0.0f}, {0.78f, 0.115f, 0.78f}, stoneBase);
    box({0.0f, 0.750f, 0.0f}, {0.82f, 0.032f, 0.82f}, jadeTrim);
    box({0.0f, 0.820f, 0.0f}, {0.52f, 0.110f, 0.52f}, mossyWall);
    box({0.0f, 0.880f, 0.0f}, {0.56f, 0.030f, 0.56f}, goldTrim);
    box({0.0f, 0.935f, 0.0f}, {0.26f, 0.095f, 0.26f}, jadeTrim);
    box({0.0f, 0.985f, 0.0f}, {0.10f, 0.055f, 0.10f}, goldTrim);
    for (float cx : {-0.43f, 0.43f}) {
        for (float cz : {-0.43f, 0.43f}) {
            box({cx, 0.66f, cz}, {0.11f, 0.13f,  0.11f}, stoneBase);
            box({cx, 0.74f, cz}, {0.14f, 0.035f, 0.14f}, goldTrim);
            box({cx, 0.78f, cz}, {0.06f, 0.06f,  0.06f}, jadeTrim);
        }
    }
    return std::move(mb.data);
}

// Ornate Emerald-Jade & Gold Jungle Palace Door Panel (scaled to doorway width x height x thickness!)
MeshData buildJunglePalaceDoor() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec4 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, {col.x, col.y, col.z});
    };
    const Vec4 jadeDoor{0.12f, 0.52f, 0.34f, 1.0f};
    const Vec4 goldTrim{0.96f, 0.78f, 0.20f, 1.0f};
    const Vec4 pinkGem {1.00f, 0.36f, 0.72f, 1.0f};
    box({0.0f,  0.50f, 0.0f}, {1.00f, 1.00f, 1.00f}, jadeDoor);
    box({0.0f,  0.96f, 0.0f}, {1.04f, 0.08f, 1.18f}, goldTrim);
    box({0.0f,  0.04f, 0.0f}, {1.04f, 0.08f, 1.18f}, goldTrim);
    box({-0.46f,0.50f, 0.0f}, {0.08f, 0.96f, 1.18f}, goldTrim);
    box({ 0.46f,0.50f, 0.0f}, {0.08f, 0.96f, 1.18f}, goldTrim);
    box({0.0f,  0.50f, 0.0f}, {0.96f, 0.06f, 1.20f}, goldTrim);
    box({0.0f,  0.58f, 0.0f}, {0.34f, 0.24f, 1.32f}, pinkGem);
    box({0.0f,  0.58f, 0.0f}, {0.22f, 0.14f, 1.40f}, goldTrim);
    return std::move(mb.data);
}

// Sculptural Glowing Tropical Jungle Leaf (monstera/lotus blade + glowing golden midrib & veins!)
MeshData buildGlowingLeaf() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec4 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, {col.x, col.y, col.z});
    };
    const Vec4 leafBlade{0.22f, 1.00f, 0.44f, 1.0f};
    const Vec4 leafTip  {0.62f, 1.00f, 0.30f, 1.0f};
    const Vec4 goldVein {1.00f, 0.94f, 0.36f, 1.0f};
    box({0.0f, 0.10f, 0.00f}, {0.06f, 0.34f, 0.06f}, goldVein);
    box({0.0f, 0.56f, 0.02f}, {0.07f, 0.72f, 0.06f}, goldVein);
    box({0.0f, 0.34f, 0.00f}, {0.56f, 0.22f, 0.055f}, leafBlade);
    box({0.0f, 0.54f, 0.01f}, {0.72f, 0.24f, 0.055f}, leafBlade);
    box({0.0f, 0.74f, 0.02f}, {0.54f, 0.20f, 0.050f}, leafTip);
    box({0.0f, 0.91f, 0.04f}, {0.28f, 0.16f, 0.045f}, leafTip);
    box({0.0f, 1.03f, 0.06f}, {0.10f, 0.10f, 0.040f}, goldVein);
    for (float sy : {0.38f, 0.56f, 0.74f}) {
        box({0.0f, sy, 0.015f}, {0.48f, 0.032f, 0.072f}, goldVein);
    }
    return std::move(mb.data);
}

// Royal 8-Spire Golden Crown studded with Magenta-Ruby & Emerald Jewels (worn by the Giant Pink King Tiger!)
MeshData buildRoyalCrown() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec4 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, {col.x, col.y, col.z});
    };
    const Vec4 goldCol {1.00f, 0.84f, 0.20f, 1.0f};
    const Vec4 rubyCol {1.00f, 0.22f, 0.62f, 1.0f};
    const Vec4 emerCol {0.18f, 0.98f, 0.50f, 1.0f};
    for (int i = 0; i < 8; ++i) {
        const float a = (TWO_PI * float(i)) / 8.0f;
        const float cx = std::cos(a) * 0.46f;
        const float cz = std::sin(a) * 0.46f;
        box({cx,         0.14f, cz},         {0.28f, 0.26f, 0.28f}, goldCol);
        box({cx * 1.04f, 0.42f, cz * 1.04f}, {0.14f, 0.34f, 0.14f}, goldCol);
        box({cx * 1.06f, 0.62f, cz * 1.06f}, {0.11f, 0.11f, 0.11f}, (i % 2 == 0) ? rubyCol : emerCol);
    }
    box({0.0f, 0.24f, 0.0f}, {0.66f, 0.22f, 0.66f}, rubyCol);
    return std::move(mb.data);
}

// Tall 32m Red-and-White Aviation Lattice Radio Tower w/ Climbable South Ladder & Top Railed Observation Deck!
MeshData buildRadioTower() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 redSteel {0.88f, 0.16f, 0.14f};
    const Vec3 whiteStl {0.92f, 0.94f, 0.96f};
    const Vec3 darkSteel{0.24f, 0.27f, 0.31f};
    const Vec3 deckGray {0.38f, 0.42f, 0.46f};
    const Vec3 ladderYel{0.96f, 0.78f, 0.18f};

    const int tiers = 7;
    const float deckY = 29.0f;
    for (int t = 0; t < tiers; ++t) {
        const float y0 = (deckY * float(t)) / float(tiers);
        const float y1 = (deckY * float(t + 1)) / float(tiers);
        const float ym = (y0 + y1) * 0.5f;
        const float h  = (y1 - y0) + 0.08f;
        const float r  = lerpf(2.85f, 1.55f, (float(t) + 0.5f) / float(tiers));
        const Vec3 col = (t % 2 == 0) ? redSteel : whiteStl;

        for (float sx : {-1.0f, 1.0f}) {
            for (float sz : {-1.0f, 1.0f}) {
                box({sx * r, ym, sz * r}, {0.34f, h, 0.34f}, col);
            }
        }
        box({0.0f, y1, -r}, {r * 2.0f, 0.22f, 0.22f}, col);
        box({0.0f, y1,  r}, {r * 2.0f, 0.22f, 0.22f}, col);
        box({-r, y1, 0.0f}, {0.22f, 0.22f, r * 2.0f}, col);
        box({ r, y1, 0.0f}, {0.22f, 0.22f, r * 2.0f}, col);
        box({0.0f, ym, -r}, {r * 1.6f, 0.18f, 0.16f}, darkSteel);
        box({-r, ym, 0.0f}, {0.16f, 0.18f, r * 1.6f}, darkSteel);
        box({ r, ym, 0.0f}, {0.16f, 0.18f, r * 1.6f}, darkSteel);
    }

    // Climbable Safety-Yellow Steel Vertical Ladder running up the South (+Z) face (y = 0..29.2m)!
    const float ladZ = 3.05f;
    box({-0.42f, deckY * 0.5f, ladZ}, {0.10f, deckY + 0.4f, 0.10f}, ladderYel);
    box({ 0.42f, deckY * 0.5f, ladZ}, {0.10f, deckY + 0.4f, 0.10f}, ladderYel);
    for (float ry = 0.45f; ry <= deckY; ry += 0.55f) {
        box({0.0f, ry, ladZ}, {0.86f, 0.07f, 0.07f}, ladderYel);
    }

    // Top Walkable Railed Steel Observation Deck Platform at y = 29.0m (7.6m x 7.6m)!
    box({0.0f, deckY - 0.18f, 0.0f}, {7.8f, 0.36f, 7.8f}, deckGray);
    const float railH = 1.15f;
    box({0.0f, deckY + railH, -3.75f}, {7.6f, 0.10f, 0.10f}, whiteStl);
    box({-3.75f, deckY + railH, 0.0f}, {0.10f, 0.10f, 7.6f}, whiteStl);
    box({ 3.75f, deckY + railH, 0.0f}, {0.10f, 0.10f, 7.6f}, whiteStl);
    box({-2.35f, deckY + railH, 3.75f}, {2.8f, 0.10f, 0.10f}, whiteStl);
    box({ 2.35f, deckY + railH, 3.75f}, {2.8f, 0.10f, 0.10f}, whiteStl);
    for (float px : {-3.75f, -1.0f, 1.0f, 3.75f}) {
        box({px, deckY + railH * 0.5f, -3.75f}, {0.12f, railH, 0.12f}, redSteel);
        if (std::abs(px) > 0.5f) box({px, deckY + railH * 0.5f, 3.75f}, {0.12f, railH, 0.12f}, redSteel);
    }
    for (float pz : {-2.0f, 0.0f, 2.0f}) {
        box({-3.75f, deckY + railH * 0.5f, pz}, {0.12f, railH, 0.12f}, redSteel);
        box({ 3.75f, deckY + railH * 0.5f, pz}, {0.12f, railH, 0.12f}, redSteel);
    }
    box({0.0f, deckY + 0.60f, 1.2f}, {1.25f, 1.20f, 0.72f}, darkSteel);
    box({0.0f, deckY + 1.90f, 0.0f}, {0.26f, 3.80f, 0.26f}, redSteel);
    return std::move(mb.data);
}

// Parabolic Deep-Space Satellite Dish (mounted on top of Forest Radio Tower!)
MeshData buildSatelliteDish() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 dishWhite{0.92f, 0.94f, 0.97f};
    const Vec3 dishSteel{0.34f, 0.38f, 0.44f};
    const Vec3 cyanCore {0.14f, 0.98f, 0.92f};

    box({0.0f, 0.55f, 0.0f}, {1.35f, 1.10f, 1.35f}, dishSteel);
    box({0.0f, 1.45f, 0.0f}, {0.72f, 0.90f, 0.72f}, dishSteel);
    box({0.0f, 2.25f, -0.15f}, {2.60f, 0.28f, 2.60f}, dishWhite);
    const int rimSegs = 12;
    for (int i = 0; i < rimSegs; ++i) {
        const float a = (TWO_PI * float(i)) / float(rimSegs);
        const float r1 = 1.65f;
        const float r2 = 2.45f;
        box({std::cos(a) * r1, 2.60f, std::sin(a) * r1 - 0.15f}, {0.95f, 0.24f, 0.95f}, dishWhite);
        box({std::cos(a) * r2, 3.10f, std::sin(a) * r2 - 0.15f}, {0.92f, 0.26f, 0.92f}, dishWhite);
    }
    for (int i = 0; i < 3; ++i) {
        const float a = (TWO_PI * float(i)) / 3.0f;
        box({std::cos(a) * 0.95f, 3.35f, std::sin(a) * 0.95f - 0.15f}, {0.12f, 1.85f, 0.12f}, dishSteel);
    }
    box({0.0f, 4.25f, -0.15f}, {0.58f, 0.58f, 0.58f}, cyanCore);
    return std::move(mb.data);
}

// Iconic Chrome Alien UFO Flying Saucer (~14m diameter x 4.5m tall!)
MeshData buildUfoSaucer() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 hullChrome{0.78f, 0.84f, 0.90f};
    const Vec3 hullDark  {0.26f, 0.30f, 0.36f};
    const Vec3 domeGlass {0.16f, 0.96f, 0.78f};
    const Vec3 rimGlow   {0.22f, 1.00f, 0.44f};

    const int segs = 16;
    for (int i = 0; i < segs; ++i) {
        const float a = (TWO_PI * float(i)) / float(segs);
        const float c = std::cos(a), s = std::sin(a);
        box({c * 5.6f, 0.0f, s * 5.6f}, {2.65f, 0.85f, 2.65f}, hullChrome);
        box({c * 3.4f,  0.65f, s * 3.4f}, {2.40f, 1.05f, 2.40f}, hullChrome);
        box({c * 3.4f, -0.60f, s * 3.4f}, {2.20f, 0.95f, 2.20f}, hullDark);
        if ((i % 2) == 0) {
            box({c * 6.55f, 0.02f, s * 6.55f}, {0.95f, 0.48f, 0.95f}, rimGlow);
        }
    }
    box({0.0f,  0.20f, 0.0f}, {6.4f, 1.75f, 6.4f}, hullChrome);
    box({0.0f, -1.15f, 0.0f}, {3.6f, 0.55f, 3.6f}, rimGlow);
    box({0.0f,  1.65f, 0.0f}, {4.4f, 1.25f, 4.4f}, domeGlass);
    box({0.0f,  2.35f, 0.0f}, {2.8f, 0.78f, 2.8f}, domeGlass);
    return std::move(mb.data);
}

// 10-Bone GPU-Skinned Classic Gray Alien (bulbous gray cranium, huge glossy almond black eyes & ray blaster!)
MeshData buildGrayAlien() {
    MeshBuilder mb;
    const Vec3 graySkin {0.66f, 0.70f, 0.72f};
    const Vec3 grayDark {0.48f, 0.52f, 0.55f};
    const Vec3 blackEye {0.03f, 0.03f, 0.05f};
    const Vec3 gunMetal {0.22f, 0.26f, 0.30f};
    const Vec3 alienGlow{0.18f, 1.00f, 0.44f};

    const Vec4 bPelvis{0.0f, 1.0f, 0.0f, 0.0f};
    const Vec4 bChest {1.0f, 1.0f, 0.0f, 0.0f};
    const Vec4 bHead  {2.0f, 1.0f, 0.0f, 0.0f};
    const Vec4 bArmL  {3.0f, 1.0f, 0.0f, 0.0f};
    const Vec4 bArmR  {5.0f, 1.0f, 0.0f, 0.0f};
    const Vec4 bLegL  {7.0f, 1.0f, 0.0f, 0.0f};
    const Vec4 bLegR  {9.0f, 1.0f, 0.0f, 0.0f};

    mb.addBox({-0.17f, 0.00f, -0.07f}, {-0.05f, 0.86f, 0.07f}, graySkin, 0.4f, 0.4f, 0.65f, 0.90f, false, bLegL);
    mb.addBox({ 0.05f, 0.00f, -0.07f}, { 0.17f, 0.86f, 0.07f}, graySkin, 0.4f, 0.4f, 0.65f, 0.90f, false, bLegR);
    mb.addBox({-0.16f, 0.84f, -0.09f}, { 0.16f, 1.04f, 0.09f}, grayDark, 0.4f, 0.4f, 0.68f, 0.92f, false, bPelvis);
    mb.addBox({-0.20f, 1.02f, -0.10f}, { 0.20f, 1.44f, 0.10f}, graySkin, 0.4f, 0.4f, 0.65f, 0.92f, false, bChest);
    mb.addBox({-0.06f, 1.44f, -0.06f}, { 0.06f, 1.56f, 0.06f}, grayDark, 0.4f, 0.4f, 0.65f, 0.92f, false, bHead);
    mb.addBox({-0.15f, 1.54f, -0.15f}, { 0.15f, 1.72f, 0.16f}, graySkin, 0.4f, 0.4f, 0.55f, 0.95f, false, bHead);
    mb.addBox({-0.22f, 1.66f, -0.20f}, { 0.22f, 1.92f, 0.18f}, graySkin, 0.4f, 0.4f, 0.55f, 0.95f, false, bHead);
    mb.addBox({-0.17f, 1.64f,  0.14f}, {-0.04f, 1.77f, 0.21f}, blackEye, 0.4f, 0.4f, 0.08f, 0.98f, false, bHead);
    mb.addBox({ 0.04f, 1.64f,  0.14f}, { 0.17f, 1.77f, 0.21f}, blackEye, 0.4f, 0.4f, 0.08f, 0.98f, false, bHead);
    mb.addBox({-0.31f, 0.86f, -0.06f}, {-0.20f, 1.42f, 0.06f}, graySkin, 0.4f, 0.4f, 0.65f, 0.92f, false, bArmL);
    mb.addBox({ 0.20f, 1.12f, -0.06f}, { 0.31f, 1.42f, 0.34f}, graySkin, 0.4f, 0.4f, 0.65f, 0.92f, false, bArmR);
    mb.addBox({ 0.21f, 1.14f,  0.28f}, { 0.32f, 1.28f, 0.72f}, gunMetal, 0.4f, 0.4f, 0.35f, 0.95f, false, bArmR);
    mb.addBox({ 0.23f, 1.17f,  0.64f}, { 0.30f, 1.25f, 0.82f}, alienGlow,0.4f, 0.4f, 0.15f, 1.00f, false, bArmR);
    return std::move(mb.data);
}

// Superpowerful Futuristic Alien-Tech Plasma Rifle (Facing +Z, Twin Magnetic Accelerator Rails & Glowing Core!)
MeshData buildWeaponPlasmaRifle() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 obsidian {0.14f, 0.16f, 0.22f};
    const Vec3 chrome   {0.76f, 0.82f, 0.90f};
    const Vec3 plasmaCya{0.14f, 0.96f, 1.00f};
    const Vec3 plasmaMag{0.92f, 0.24f, 1.00f};

    box({0.0f,  0.00f, -0.18f}, {0.11f, 0.14f, 0.34f}, obsidian);
    box({0.0f,  0.02f,  0.08f}, {0.13f, 0.16f, 0.42f}, chrome);
    box({0.0f, -0.12f, -0.06f}, {0.06f, 0.16f, 0.08f}, obsidian);
    box({-0.048f, 0.04f, 0.46f}, {0.032f, 0.065f, 0.56f}, chrome);
    box({ 0.048f, 0.04f, 0.46f}, {0.032f, 0.065f, 0.56f}, chrome);
    box({0.0f,  0.04f, 0.44f}, {0.045f, 0.045f, 0.54f}, plasmaCya);
    box({0.0f,  0.09f, 0.14f}, {0.085f, 0.085f, 0.22f}, plasmaMag);
    box({0.0f,  0.04f, 0.74f}, {0.095f, 0.095f, 0.06f}, plasmaCya);
    return std::move(mb.data);
}

// Exploding Cursed Necromantic Skull Bomb (Bleached Bone Cranium, Jaw/Teeth & Blazing Green Eye Sockets!)
MeshData buildSkullBomb() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 boneHi{0.94f, 0.91f, 0.80f};
    const Vec3 boneMid{0.82f, 0.78f, 0.66f};
    const Vec3 boneDark{0.14f, 0.16f, 0.12f};
    const Vec3 neonGreen{0.20f, 1.00f, 0.34f};

    // Sculpted Cranium Dome
    mb.addEllipsoid({0.0f, 0.14f, -0.04f}, {0.54f, 0.56f, 0.58f}, 10, 12, boneHi, 0.04f, 991u);
    // Cheekbones & Brow Ridge
    box({ 0.00f,  0.22f,  0.40f}, {0.72f, 0.18f, 0.24f}, boneHi);
    box({-0.32f, -0.02f,  0.34f}, {0.24f, 0.24f, 0.28f}, boneMid);
    box({ 0.32f, -0.02f,  0.34f}, {0.24f, 0.24f, 0.28f}, boneMid);
    // Sunken Dark Eye Sockets with Blazing Neon-Green Soul Orbs!
    box({-0.20f,  0.06f,  0.44f}, {0.22f, 0.20f, 0.16f}, boneDark);
    box({ 0.20f,  0.06f,  0.44f}, {0.22f, 0.20f, 0.16f}, boneDark);
    mb.addEllipsoid({-0.20f, 0.06f, 0.50f}, {0.085f, 0.085f, 0.085f}, 6, 8, neonGreen, 0.0f, 992u);
    mb.addEllipsoid({ 0.20f, 0.06f, 0.50f}, {0.085f, 0.085f, 0.085f}, 6, 8, neonGreen, 0.0f, 993u);
    // Hollow Nasal Cavity
    box({0.00f, -0.08f, 0.49f}, {0.12f, 0.16f, 0.12f}, boneDark);
    // Protruding Upper Jaw, Lower Mandible & Grinning Teeth
    box({0.00f, -0.22f, 0.34f}, {0.50f, 0.18f, 0.36f}, boneMid);
    box({0.00f, -0.44f, 0.30f}, {0.42f, 0.14f, 0.34f}, boneMid);
    for (int t = -2; t <= 2; ++t) {
        box({float(t) * 0.085f, -0.32f, 0.51f}, {0.055f, 0.14f, 0.08f}, boneHi);
    }
    // Glowing Green Necromantic Crown Flame Crest atop Skull
    mb.addCylinder({0.0f, 0.58f, -0.02f}, {0.0f, 1.04f, -0.02f}, 0.22f, 0.01f, 8, neonGreen);
    mb.addCylinder({-0.22f, 0.52f, 0.04f}, {-0.26f, 0.84f, 0.04f}, 0.14f, 0.01f, 6, neonGreen);
    mb.addCylinder({ 0.22f, 0.52f, 0.04f}, { 0.26f, 0.84f, 0.04f}, 0.14f, 0.01f, 6, neonGreen);
    return std::move(mb.data);
}

// Small Prismatic Rainbow Temple (Open White-Marble Pavilion w/ 6 Columns, 7-Band Rainbow Arch Roof & Crystal Altar!)
MeshData buildRainbowTemple() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 marble{0.96f, 0.96f, 0.98f};
    const Vec3 marbleWarm{0.92f, 0.90f, 0.86f};
    const Vec3 gold{0.98f, 0.82f, 0.26f};
    const Vec3 rb[7] = {
        {1.00f, 0.16f, 0.18f}, {1.00f, 0.54f, 0.12f}, {1.00f, 0.92f, 0.18f},
        {0.20f, 0.92f, 0.34f}, {0.14f, 0.88f, 1.00f}, {0.26f, 0.44f, 1.00f}, {0.76f, 0.24f, 1.00f}
    };

    // 3-Tier Stepped White Marble Sanctuary Plinth (walkable open base!)
    box({0.0f, 0.18f, 0.0f}, {12.4f, 0.36f, 12.4f}, marbleWarm);
    box({0.0f, 0.50f, 0.0f}, {10.8f, 0.28f, 10.8f}, marble);
    box({0.0f, 0.72f, 0.0f}, { 9.4f, 0.18f,  9.4f}, marble);

    // 6 Fluted Marble Columns arranged in a wide open hexagon (easy walk-in from every side!)
    for (int i = 0; i < 6; ++i) {
        const float a = (TWO_PI * float(i)) / 6.0f + PI / 6.0f;
        const float cx = std::cos(a) * 4.25f;
        const float cz = std::sin(a) * 4.25f;
        mb.addCylinder({cx, 0.80f, cz}, {cx, 5.85f, cz}, 0.42f, 0.36f, 10, marble);
        // Rainbow collar ring & golden capital
        mb.addCylinder({cx, 5.35f, cz}, {cx, 5.65f, cz}, 0.48f, 0.48f, 10, rb[i % 7]);
        box({cx, 5.95f, cz}, {1.05f, 0.26f, 1.05f}, gold);
        box({cx, 0.92f, cz}, {1.05f, 0.24f, 1.05f}, marbleWarm);
    }

    // Ornate White-Marble & Gold Cornice Ring
    box({0.0f, 6.28f, 0.0f}, {10.2f, 0.46f, 10.2f}, marble);
    box({0.0f, 6.58f, 0.0f}, {10.6f, 0.18f, 10.6f}, gold);

    // 7-Band Prismatic Rainbow Stepped Dome Roof & Golden Spire Finial!
    for (int b = 0; b < 7; ++b) {
        const float t = float(b) / 6.0f;
        const float w = lerpf(8.8f, 2.2f, t);
        const float y = 6.82f + float(b) * 0.38f;
        box({0.0f, y, 0.0f}, {w, 0.34f, w}, rb[b]);
    }
    mb.addCylinder({0.0f, 9.28f, 0.0f}, {0.0f, 11.2f, 0.0f}, 0.24f, 0.02f, 8, gold);
    mb.addEllipsoid({0.0f, 11.25f, 0.0f}, {0.34f, 0.34f, 0.34f}, 8, 10, rb[4], 0.0f, 512u);

    // Central Crystal Altar Pedestal (holds the spinning Rainbow Magic Gem at y = 1.95m!)
    box({0.0f, 1.10f, 0.0f}, {1.85f, 0.58f, 1.85f}, marbleWarm);
    mb.addCylinder({0.0f, 1.38f, 0.0f}, {0.0f, 1.68f, 0.0f}, 0.62f, 0.72f, 10, gold);
    return std::move(mb.data);
}

// Luminous 7-Stripe Prismatic Rainbow Bridge Segment (Length = 1.0 along +Z, Width = 5.6m along X!)
MeshData buildRainbowBridgeSeg() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 rb[7] = {
        {1.00f, 0.14f, 0.16f}, {1.00f, 0.52f, 0.10f}, {1.00f, 0.92f, 0.14f},
        {0.18f, 0.94f, 0.32f}, {0.12f, 0.88f, 1.00f}, {0.24f, 0.42f, 1.00f}, {0.78f, 0.22f, 1.00f}
    };
    const float stripeW = 0.76f;
    for (int i = 0; i < 7; ++i) {
        const float x = (float(i) - 3.0f) * stripeW;
        box({x, 0.0f, 0.0f}, {stripeW * 0.98f, 0.34f, 1.02f}, rb[i]);
    }
    // Gleaming golden cloud-crystal edge rails
    const Vec3 gold{1.00f, 0.90f, 0.48f};
    box({-2.82f, 0.38f, 0.0f}, {0.22f, 0.42f, 1.02f}, gold);
    box({ 2.82f, 0.38f, 0.0f}, {0.22f, 0.42f, 1.02f}, gold);
    return std::move(mb.data);
}

// Huge Billowy Sunlit Floating Cloud City Island (Walkable flat marble-cloud plaza at Y = 0, lush cumulus puffs underneath!)
MeshData buildCloudIsland() {
    MeshBuilder mb;
    const Vec3 cloudTop{0.98f, 0.99f, 1.00f};
    const Vec3 cloudMid{0.90f, 0.94f, 0.99f};
    const Vec3 cloudBase{0.76f, 0.84f, 0.95f};
    const Vec3 goldTrim{0.98f, 0.86f, 0.44f};

    // Flat walkable celestial marble & cloud-turf upper plaza (radius ~46m at Y = 0)
    mb.addCylinder({0.0f, -1.6f, 0.0f}, {0.0f, 0.0f, 0.0f}, 46.5f, 45.8f, 24, cloudTop);
    mb.addCylinder({0.0f, -0.35f, 0.0f}, {0.0f, 0.06f, 0.0f}, 45.2f, 45.2f, 24, goldTrim);
    mb.addCylinder({0.0f, -0.25f, 0.0f}, {0.0f, 0.08f, 0.0f}, 43.8f, 43.8f, 24, cloudTop);

    // Sculpted concentric rings of billowy cumulus cloud puffs forming the iconic floating sky-island underside!
    for (int i = 0; i < 16; ++i) {
        const float a = (TWO_PI * float(i)) / 16.0f;
        const float r = 38.0f + ((i & 1) ? 4.5f : -2.5f);
        const float puffR = 11.5f + ((i % 3) * 2.2f);
        mb.addEllipsoid({std::cos(a) * r, -4.5f - float(i % 2) * 2.0f, std::sin(a) * r},
                        {puffR, puffR * 0.68f, puffR}, 8, 10, cloudTop, 0.08f, 700u + uint32_t(i));
    }
    for (int i = 0; i < 10; ++i) {
        const float a = (TWO_PI * float(i)) / 10.0f + 0.25f;
        const float r = 21.0f + ((i & 1) ? 4.0f : -2.0f);
        mb.addEllipsoid({std::cos(a) * r, -11.5f, std::sin(a) * r},
                        {14.5f, 9.5f, 14.5f}, 8, 10, cloudMid, 0.10f, 740u + uint32_t(i));
    }
    mb.addEllipsoid({0.0f, -15.5f, 0.0f}, {22.0f, 11.0f, 22.0f}, 8, 10, cloudBase, 0.10f, 780u);
    return std::move(mb.data);
}

// Celestial Cloud City Palace (Pearl-White & Sky-Gold Spires, Rainbow Arches & Floating Crystal Domes!)
MeshData buildCloudCastle() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 pearl{0.97f, 0.97f, 0.99f};
    const Vec3 skyBlue{0.58f, 0.86f, 1.00f};
    const Vec3 gold{1.00f, 0.84f, 0.30f};
    const Vec3 pinkGold{1.00f, 0.68f, 0.88f};

    // Grand Raised Palace Base & Central Hall
    box({0.0f, 1.0f, 0.0f}, {26.0f, 2.0f, 18.0f}, pearl);
    box({0.0f, 6.2f, -1.0f}, {22.0f, 8.6f, 14.0f}, pearl);
    box({0.0f, 10.8f, -1.0f}, {23.2f, 0.65f, 15.2f}, gold);

    // Rainbow-lit grand facade arched windows
    for (int i = -2; i <= 2; ++i) {
        box({float(i) * 3.8f, 6.2f, 6.1f}, {2.0f, 5.4f, 0.45f}, (i == 0) ? gold : skyBlue);
    }

    // Central Soaring Celestial Spire & Sky-Gold Dome
    mb.addCylinder({0.0f, 11.0f, -1.0f}, {0.0f, 21.0f, -1.0f}, 4.8f, 3.6f, 14, pearl);
    mb.addEllipsoid({0.0f, 21.4f, -1.0f}, {4.2f, 4.4f, 4.2f}, 10, 12, skyBlue, 0.0f, 810u);
    mb.addCylinder({0.0f, 25.0f, -1.0f}, {0.0f, 33.5f, -1.0f}, 1.25f, 0.06f, 10, gold);

    // 4 Corner Turret Spires with Iridescent Rose-Gold & Sky-Blue Roof Cones!
    const float sx[4] = {-11.5f, 11.5f, -11.5f, 11.5f};
    const float sz[4] = {  6.2f,  6.2f,  -8.2f, -8.2f};
    for (int c = 0; c < 4; ++c) {
        mb.addCylinder({sx[c], 0.5f, sz[c]}, {sx[c], 15.5f, sz[c]}, 2.4f, 2.0f, 12, pearl);
        mb.addCylinder({sx[c], 15.5f, sz[c]}, {sx[c], 22.8f, sz[c]}, 2.75f, 0.08f, 12, (c < 2) ? pinkGold : skyBlue);
        mb.addCylinder({sx[c], 14.8f, sz[c]}, {sx[c], 15.6f, sz[c]}, 2.65f, 2.65f, 12, gold);
    }
    return std::move(mb.data);
}

// Graceful Mythical Winged Pegasus Body (Facing +Z, Snow-White Equine Sculpt, Golden Bridle & Rainbow-Gold Mane/Tail!)
MeshData buildPegasusBody() {
    MeshBuilder mb;
    const Vec3 whiteCoat{0.98f, 0.98f, 1.00f};
    const Vec3 pearlShade{0.90f, 0.92f, 0.97f};
    const Vec3 gold{1.00f, 0.84f, 0.28f};
    const Vec3 rainbowMane{1.00f, 0.62f, 0.88f};
    const Vec3 cyanTip{0.42f, 0.94f, 1.00f};
    const Vec3 hoofGold{0.94f, 0.78f, 0.34f};
    const Vec3 eyeBlue{0.18f, 0.72f, 1.00f};

    // Sculpted Athletic Equine Barrel & Haunches
    mb.addEllipsoid({0.0f, 1.56f,  0.00f}, {0.56f, 0.52f, 1.24f}, 10, 14, whiteCoat, 0.01f, 820u);
    mb.addEllipsoid({0.0f, 1.62f,  0.72f}, {0.50f, 0.48f, 0.56f}, 8, 12, whiteCoat, 0.01f, 821u);
    mb.addEllipsoid({0.0f, 1.62f, -0.78f}, {0.52f, 0.50f, 0.62f}, 8, 12, pearlShade, 0.01f, 822u);

    // Graceful Arched Neck & Noble Equine Head + Golden Crown/Horn Tip!
    mb.addCylinder({0.0f, 1.72f, 0.88f}, {0.0f, 2.52f, 1.38f}, 0.38f, 0.24f, 10, whiteCoat);
    mb.addEllipsoid({0.0f, 2.58f, 1.54f}, {0.24f, 0.26f, 0.44f}, 8, 10, whiteCoat, 0.0f, 823u);
    mb.addCylinder({0.0f, 2.52f, 1.68f}, {0.0f, 2.38f, 2.08f}, 0.19f, 0.13f, 8, pearlShade); // Muzzle
    // Ears
    mb.addCylinder({-0.14f, 2.74f, 1.44f}, {-0.18f, 3.04f, 1.48f}, 0.07f, 0.015f, 6, whiteCoat);
    mb.addCylinder({ 0.14f, 2.74f, 1.44f}, { 0.18f, 3.04f, 1.48f}, 0.07f, 0.015f, 6, whiteCoat);
    // Sparkling Sapphire Eyes
    mb.addEllipsoid({-0.19f, 2.60f, 1.68f}, {0.055f, 0.055f, 0.055f}, 6, 8, eyeBlue, 0.0f, 824u);
    mb.addEllipsoid({ 0.19f, 2.60f, 1.68f}, {0.055f, 0.055f, 0.055f}, 6, 8, eyeBlue, 0.0f, 825u);
    // Shimmering Golden Crown Crest & Prism Horn (Rainbow Laser Emitter!)
    mb.addCylinder({0.0f, 2.74f, 1.62f}, {0.0f, 3.22f, 1.92f}, 0.075f, 0.012f, 8, gold);
    // Golden Celestial Saddle
    mb.addEllipsoid({0.0f, 1.96f, -0.05f}, {0.48f, 0.14f, 0.56f}, 8, 10, gold, 0.0f, 826u);

    // Flowing Rainbow-Gold Crest Mane & Sweeping Celestial Tail!
    for (int m = 0; m < 6; ++m) {
        const float t = float(m) / 5.0f;
        const Vec3 mc = (m % 3 == 0) ? gold : ((m % 3 == 1) ? rainbowMane : cyanTip);
        mb.addEllipsoid({0.0f, lerpf(1.98f, 2.76f, t), lerpf(0.68f, 1.38f, t) - 0.18f},
                        {0.14f, 0.18f, 0.24f}, 6, 8, mc, 0.02f, 830u + uint32_t(m));
    }
    mb.addCylinder({0.0f, 1.64f, -1.25f}, {0.0f, 1.18f, -1.92f}, 0.18f, 0.10f, 8, rainbowMane);
    mb.addCylinder({0.0f, 1.18f, -1.92f}, {0.0f, 0.68f, -2.18f}, 0.12f, 0.03f, 8, cyanTip);

    // 4 Slender Equine Legs with Gleaming Golden Hooves (GPU-skinned quadruped bones 1..4!)
    const float lx[4] = {-0.32f,  0.32f, -0.32f,  0.32f};
    const float lz[4] = { 0.72f,  0.72f, -0.78f, -0.78f};
    for (int l = 0; l < 4; ++l) {
        mb.addCylinder({lx[l], 1.32f, lz[l]}, {lx[l], 0.14f, lz[l]}, 0.14f, 0.095f, 8, whiteCoat);
        mb.addCylinder({lx[l], 0.16f, lz[l]}, {lx[l], 0.00f, lz[l]}, 0.115f, 0.125f, 8, hoofGold);
    }
    return std::move(mb.data);
}

// Sculpted Feathered Angelic Pegasus Wing (Root at local origin, extends along -X for Left / +X for Right!)
MeshData buildPegasusWing(bool rightSide) {
    MeshBuilder mb;
    const float sx = rightSide ? 1.0f : -1.0f;
    const Vec3 pureWhite{0.99f, 0.99f, 1.00f};
    const Vec3 goldTrim{1.00f, 0.88f, 0.42f};
    const Vec3 rbTip[5] = {
        {1.00f, 0.46f, 0.78f}, {1.00f, 0.76f, 0.36f}, {0.42f, 0.96f, 0.68f},
        {0.34f, 0.88f, 1.00f}, {0.74f, 0.52f, 1.00f}
    };
    // Wing Arm Leading Edge (shoulder -> wrist -> outer pinion!)
    mb.addCylinder({0.0f, 0.0f, 0.10f}, {sx * 1.45f, 0.42f, 0.22f}, 0.16f, 0.12f, 8, pureWhite);
    mb.addCylinder({sx * 1.45f, 0.42f, 0.22f}, {sx * 3.15f, 0.28f, -0.18f}, 0.12f, 0.05f, 8, goldTrim);

    // 10 Layered Sweeping Primary & Secondary Feathers with Iridescent Rainbow Tips!
    for (int f = 0; f < 10; ++f) {
        const float t = float(f) / 9.0f;
        const Vec3 baseP{
            sx * lerpf(0.22f, 2.95f, t),
            lerpf(0.06f, 0.34f, std::sin(t * PI * 0.75f)),
            lerpf(0.14f, -0.10f, t)
        };
        const float fLen = lerpf(1.35f, 2.35f, std::sin(t * PI * 0.65f + 0.35f));
        const Vec3 tipP{
            baseP.x + sx * (0.28f + t * 0.48f),
            baseP.y - 0.16f,
            baseP.z - fLen
        };
        const Vec3 midP = (baseP + tipP) * 0.5f;
        mb.addCylinder(baseP, midP, 0.18f, 0.15f, 6, pureWhite);
        mb.addCylinder(midP, tipP, 0.15f, 0.03f, 6, rbTip[f % 5]);
    }
    return std::move(mb.data);
}

// Ancient Obsidian & Gold Cat Temple (Right beside the Rainbow Temple — teleports deep underground to the Evil Kitten Chamber!)
MeshData buildCatTemple() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 obsidian{0.14f, 0.12f, 0.19f};
    const Vec3 slatePurp{0.24f, 0.18f, 0.32f};
    const Vec3 gold{0.96f, 0.78f, 0.22f};
    const Vec3 crimson{0.82f, 0.14f, 0.28f};
    const Vec3 neonEye{0.98f, 0.22f, 0.12f};
    const Vec3 purpGlow{0.72f, 0.18f, 0.98f};

    // 3-Tier Stepped Dark-Obsidian & Gold Temple Plinth (open walk-in sanctuary!)
    box({0.0f, 0.18f, 0.0f}, {12.4f, 0.36f, 12.4f}, obsidian);
    box({0.0f, 0.50f, 0.0f}, {10.8f, 0.28f, 10.8f}, slatePurp);
    box({0.0f, 0.72f, 0.0f}, { 9.4f, 0.18f,  9.4f}, obsidian);
    // Gold front entrance stairs on +Z
    box({0.0f, 0.16f, 6.2f}, {4.4f, 0.32f, 1.1f}, gold * 0.85f);
    box({0.0f, 0.44f, 5.4f}, {4.0f, 0.26f, 1.0f}, gold * 0.92f);

    // 4 Corner Obsidian & Gold Temple Columns (leaving wide open front/side walk-in!)
    for (float sx : {-3.9f, 3.9f}) {
        for (float sz : {-3.9f, 3.9f}) {
            mb.addCylinder({sx, 0.80f, sz}, {sx, 5.85f, sz}, 0.48f, 0.40f, 10, obsidian);
            mb.addCylinder({sx, 5.20f, sz}, {sx, 5.58f, sz}, 0.54f, 0.54f, 10, gold);
            box({sx, 5.96f, sz}, {1.18f, 0.26f, 1.18f}, gold);
            box({sx, 0.94f, sz}, {1.18f, 0.26f, 1.18f}, slatePurp);
        }
    }

    // Twin Sitting Golden Guardian Cat Statues flanking the front entrance (+Z)!
    for (float sx : {-4.1f, 4.1f}) {
        box({sx, 1.18f, 5.15f}, {1.45f, 0.72f, 1.45f}, obsidian);
        mb.addEllipsoid({sx, 2.08f, 5.10f}, {0.42f, 0.62f, 0.48f}, 8, 10, gold * 0.92f, 0.0f, 701u);
        mb.addEllipsoid({sx, 2.74f, 5.22f}, {0.34f, 0.34f, 0.36f}, 8, 10, gold, 0.0f, 702u);
        mb.addCylinder({sx - 0.18f, 2.98f, 5.20f}, {sx - 0.24f, 3.38f, 5.22f}, 0.12f, 0.015f, 6, gold);
        mb.addCylinder({sx + 0.18f, 2.98f, 5.20f}, {sx + 0.24f, 3.38f, 5.22f}, 0.12f, 0.015f, 6, gold);
        mb.addEllipsoid({sx - 0.13f, 2.78f, 5.54f}, {0.07f, 0.05f, 0.05f}, 6, 8, neonEye, 0.0f, 703u);
        mb.addEllipsoid({sx + 0.13f, 2.78f, 5.54f}, {0.07f, 0.05f, 0.05f}, 6, 8, neonEye, 0.0f, 704u);
    }

    // Ornate Obsidian, Crimson & Gold Cornice + Stepped Temple Roof
    box({0.0f, 6.28f, 0.0f}, {10.4f, 0.48f, 10.4f}, obsidian);
    box({0.0f, 6.58f, 0.0f}, {10.8f, 0.20f, 10.8f}, gold);
    box({0.0f, 6.95f, 0.0f}, { 8.6f, 0.56f,  8.6f}, slatePurp);
    box({0.0f, 7.45f, 0.0f}, { 6.6f, 0.46f,  6.6f}, crimson * 0.78f);

    // Monumental Sculpted Golden Cat Head Crowning the Temple Roof (facing +Z, unmistakable silhouette!)
    mb.addEllipsoid({0.0f, 9.15f, 0.15f}, {2.15f, 1.85f, 2.05f}, 12, 16, gold, 0.0f, 710u);
    mb.addEllipsoid({0.0f, 8.68f, 1.88f}, {0.95f, 0.62f, 0.68f}, 8, 12, gold * 1.04f, 0.0f, 711u);
    mb.addEllipsoid({0.0f, 8.85f, 2.45f}, {0.34f, 0.24f, 0.22f}, 8, 10, crimson, 0.0f, 712u);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 1.25f, 10.45f, 0.10f}, {sx * 1.65f, 12.65f, 0.25f}, 0.76f, 0.07f, 8, gold);
        mb.addCylinder({sx * 1.25f, 10.55f, 0.52f}, {sx * 1.58f, 12.25f, 0.58f}, 0.44f, 0.04f, 6, crimson);
        mb.addEllipsoid({sx * 0.82f, 9.38f, 1.82f}, {0.42f, 0.24f, 0.26f}, 8, 10, neonEye, 0.0f, 713u);
        for (int w = -1; w <= 1; ++w) {
            mb.addCylinder({sx * 0.95f, 8.65f + float(w) * 0.22f, 1.85f},
                           {sx * 2.85f, 8.55f + float(w) * 0.36f, 1.65f}, 0.055f, 0.035f, 6, gold);
        }
    }

    // Central Cursed Cat Portal Altar Dais inside the open sanctuary!
    mb.addCylinder({0.0f, 0.82f, 0.0f}, {0.0f, 1.28f, 0.0f}, 2.05f, 1.78f, 16, obsidian);
    mb.addCylinder({0.0f, 1.28f, 0.0f}, {0.0f, 1.38f, 0.0f}, 1.52f, 1.52f, 16, purpGlow);
    return std::move(mb.data);
}

// Deep Underground Evil Kitten Chamber (Unit-normalized [-0.5..+0.5] XZ, [0..1] Y, scaled 44m x 10.5m x 44m!)
MeshData buildCatChamber() {
    MeshBuilder mb;
    const Vec3 floorObs{0.18f, 0.15f, 0.23f};
    const Vec3 wallStone{0.25f, 0.20f, 0.32f};
    const Vec3 ribDark{0.14f, 0.11f, 0.19f};
    const Vec3 gold{0.94f, 0.76f, 0.22f};
    const Vec3 crimson{0.88f, 0.14f, 0.24f};
    const Vec3 purpGlow{0.76f, 0.20f, 1.00f};
    const Vec3 amberGlow{1.00f, 0.56f, 0.14f};
    const Vec3 yarnPink{0.95f, 0.24f, 0.52f};
    const Vec3 yarnCyan{0.16f, 0.86f, 0.96f};
    const Vec4 inB = indoorBone();

    // 1. Sealed Subterranean Crypt Floor, Vaulted Ceiling & 4 Thick Stone Perimeter Walls
    mb.addBox({-0.50f, -0.06f, -0.50f}, { 0.50f, 0.015f,  0.50f}, floorObs,  8.0f, 8.0f, 0.76f, 0.94f, false, inB);
    mb.addBox({-0.50f,  0.96f, -0.50f}, { 0.50f, 1.06f,   0.50f}, wallStone * 0.82f, 8.0f, 8.0f, 0.82f, 0.96f, true, inB);
    mb.addBox({-0.52f,  0.00f, -0.52f}, { 0.52f, 1.00f,  -0.48f}, wallStone, 6.0f, 2.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.52f,  0.00f,  0.48f}, { 0.52f, 1.00f,   0.52f}, wallStone, 6.0f, 2.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({-0.52f,  0.00f, -0.48f}, {-0.48f, 1.00f,   0.48f}, wallStone * 0.94f, 6.0f, 2.0f, 0.74f, 0.94f, false, inB);
    mb.addBox({ 0.48f,  0.00f, -0.48f}, { 0.52f, 1.00f,   0.48f}, wallStone * 0.94f, 6.0f, 2.0f, 0.74f, 0.94f, false, inB);

    // 2. Crimson Carpet Runner & Glowing Cat-Paw Summoning Circle on the Crypt Floor!
    mb.addBox({-0.075f, 0.016f, -0.36f}, {0.075f, 0.020f, 0.36f}, crimson * 0.72f, 1.0f, 6.0f, 0.88f, 0.96f, false, inB);
    mb.addCylinder({0.0f, 0.016f, 0.0f}, {0.0f, 0.024f, 0.0f}, 0.14f, 0.14f, 20, purpGlow, true, true, 1.0f, 1.0f, 1.0f, inB, inB);
    const float pawOffs[4][2] = {{-0.075f, -0.175f}, {-0.028f, -0.205f}, {0.028f, -0.205f}, {0.075f, -0.175f}};
    for (int p = 0; p < 4; ++p) {
        mb.addCylinder({pawOffs[p][0], 0.016f, pawOffs[p][1]}, {pawOffs[p][0], 0.024f, pawOffs[p][1]},
                       0.028f, 0.028f, 10, crimson, true, true, 1.0f, 1.0f, 1.0f, inB, inB);
    }

    // 3. 8 Carved Obsidian & Gold Cat-Crypt Pillars + Glowing Crimson/Amber Wall Braziers & Ceiling Ribs!
    for (float px : {-0.30f, 0.30f}) {
        for (float pz : {-0.30f, -0.10f, 0.10f, 0.30f}) {
            mb.addCylinder({px, 0.015f, pz}, {px, 0.96f, pz}, 0.026f, 0.022f, 10, ribDark, false, true, 0.72f, 0.94f, 1.0f, inB, inB);
            mb.addBox({px - 0.036f, 0.015f, pz - 0.036f}, {px + 0.036f, 0.09f, pz + 0.036f}, gold * 0.85f, 1.0f, 1.0f, 0.65f, 0.94f, false, inB);
            mb.addBox({px - 0.036f, 0.88f,  pz - 0.036f}, {px + 0.036f, 0.96f, pz + 0.036f}, gold * 0.85f, 1.0f, 1.0f, 0.65f, 0.94f, false, inB);
            const float bx = px + (px < 0.0f ? 0.032f : -0.032f);
            mb.addCylinder({bx, 0.34f, pz}, {bx, 0.42f, pz}, 0.018f, 0.026f, 8, gold, true, true, 0.75f, 0.96f, 1.0f, inB, inB);
            mb.addEllipsoid({bx, 0.45f, pz}, {0.022f, 0.045f, 0.022f}, 6, 8, amberGlow, 0.0f, 720u, 1.0f, 1.0f, inB);
        }
    }
    for (float rz : {-0.30f, -0.10f, 0.10f, 0.30f}) {
        mb.addBox({-0.48f, 0.90f, rz - 0.016f}, {0.48f, 0.96f, rz + 0.016f}, ribDark, 6.0f, 0.4f, 0.74f, 0.92f, true, inB);
        mb.addBox({-0.22f, 0.945f, rz - 0.008f}, {0.22f, 0.962f, rz + 0.008f}, purpGlow, 2.0f, 0.2f, 1.0f, 1.0f, true, inB);
    }

    // 4. Giant Obsidian & Gold Demon Cat Throne at the North Wall (z = -0.41)!
    mb.addBox({-0.14f, 0.015f, -0.46f}, {0.14f, 0.12f, -0.34f}, ribDark, 2.0f, 2.0f, 0.76f, 0.96f, false, inB);
    mb.addBox({-0.11f, 0.12f,  -0.45f}, {0.11f, 0.20f, -0.36f}, gold * 0.88f, 2.0f, 2.0f, 0.65f, 0.96f, false, inB);
    mb.addEllipsoid({0.0f, 0.52f, -0.43f}, {0.095f, 0.22f, 0.075f}, 10, 14, ribDark * 1.15f, 0.0f, 730u, 0.75f, 0.96f, inB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.055f, 0.68f, -0.43f}, {sx * 0.080f, 0.92f, -0.42f}, 0.036f, 0.004f, 8, gold, true, true, 0.70f, 0.96f, 1.0f, inB, inB);
        mb.addEllipsoid({sx * 0.036f, 0.56f, -0.36f}, {0.022f, 0.034f, 0.018f}, 8, 10, crimson * 1.15f, 0.0f, 731u, 1.0f, 1.0f, inB);
    }

    // 5. Giant Yarn Balls & Golden Scratching Posts tucked in the crypt corners (dark-comedy evil cat lair!)
    mb.addEllipsoid({-0.39f, 0.13f, -0.39f}, {0.045f, 0.115f, 0.045f}, 10, 12, yarnPink, 0.04f, 740u, 0.82f, 0.96f, inB);
    mb.addEllipsoid({ 0.39f, 0.11f, -0.38f}, {0.038f, 0.095f, 0.038f}, 10, 12, yarnCyan, 0.04f, 741u, 0.82f, 0.96f, inB);
    for (float sx : {-0.40f, 0.40f}) {
        mb.addCylinder({sx, 0.015f, 0.38f}, {sx, 0.42f, 0.38f}, 0.022f, 0.020f, 10, Vec3{0.76f, 0.62f, 0.40f}, false, true, 0.86f, 0.96f, 1.0f, inB, inB);
        mb.addCylinder({sx, 0.42f, 0.38f}, {sx, 0.45f, 0.38f}, 0.046f, 0.046f, 12, gold, true, true, 0.72f, 0.96f, 1.0f, inB, inB);
    }

    // 6. Glowing Violet Return Portal Dais at the South Entrance (z = +0.365 -> world z = 386 + 16 = 402)!
    mb.addCylinder({0.0f, 0.015f, 0.365f}, {0.0f, 0.055f, 0.365f}, 0.068f, 0.062f, 18, gold * 0.90f, true, true, 0.70f, 0.96f, 1.0f, inB, inB);
    mb.addCylinder({0.0f, 0.055f, 0.365f}, {0.0f, 0.064f, 0.365f}, 0.052f, 0.052f, 18, purpGlow, true, true, 1.00f, 1.00f, 1.0f, inB, inB);
    return std::move(mb.data);
}

// Monumental Prehistoric Dinosaur Skull Altar (Centerpiece of Dinosaur Island near Volcano Island!)
// Stepped mossy temple stone plinth + flanking fossil ribcage arches + giant sculpted T-Rex skull w/ glowing emerald-amber eyes!
MeshData buildDinoSkullAltar() {
    MeshBuilder mb;
    auto box = [&](Vec3 c, Vec3 sz, Vec3 col) {
        Vec3 hs = sz * 0.5f;
        mb.addBox(c - hs, c + hs, col);
    };
    const Vec3 stoneDark{0.26f, 0.30f, 0.24f};
    const Vec3 stoneMoss{0.22f, 0.38f, 0.22f};
    const Vec3 boneHi{0.93f, 0.89f, 0.76f};
    const Vec3 boneMid{0.82f, 0.76f, 0.62f};
    const Vec3 boneShad{0.66f, 0.60f, 0.48f};
    const Vec3 cavityDark{0.10f, 0.12f, 0.09f};
    const Vec3 eyeGlow{0.26f, 1.00f, 0.48f};
    const Vec3 amberRune{1.00f, 0.76f, 0.18f};

    // 1. 3-Tier Stepped Ancient Mossy Prehistoric Stone Altar Dais (walkable perimeter, ~13m wide)
    mb.addCylinder({0.0f, 0.00f, 0.0f}, {0.0f, 0.42f, 0.0f}, 6.6f, 6.2f, 16, stoneDark);
    mb.addCylinder({0.0f, 0.42f, 0.0f}, {0.0f, 0.82f, 0.0f}, 5.5f, 5.1f, 16, stoneMoss);
    mb.addCylinder({0.0f, 0.82f, 0.0f}, {0.0f, 1.18f, 0.0f}, 4.3f, 4.0f, 16, stoneDark * 1.12f);
    // 6 Carved Golden-Amber Bone Rune Offering Pedestals encircling the altar!
    for (int i = 0; i < 6; ++i) {
        const float a = (TWO_PI * float(i)) / 6.0f + PI / 6.0f;
        const float rx = std::cos(a) * 4.85f;
        const float rz = std::sin(a) * 4.85f;
        mb.addCylinder({rx, 0.82f, rz}, {rx, 1.72f, rz}, 0.42f, 0.34f, 8, stoneDark);
        mb.addCylinder({rx, 1.72f, rz}, {rx, 1.84f, rz}, 0.38f, 0.38f, 8, amberRune);
    }

    // 2. Twin Sweeping Giant Fossilized Ribcage Arches framing the Skull Monument!
    for (float sx : {-1.0f, 1.0f}) {
        for (int r = 0; r < 3; ++r) {
            const float rz = -2.2f + float(r) * 1.55f;
            const float baseR = 4.6f - float(r) * 0.25f;
            const Vec3 p0{sx * baseR, 0.80f, rz};
            const Vec3 p1{sx * (baseR + 0.55f), 3.35f, rz};
            const Vec3 p2{sx * (baseR - 0.75f), 5.65f, rz};
            const Vec3 p3{sx * (baseR - 2.45f), 6.55f, rz};
            mb.addCylinder(p0, p1, 0.36f, 0.30f, 8, boneMid);
            mb.addCylinder(p1, p2, 0.30f, 0.22f, 8, boneHi);
            mb.addCylinder(p2, p3, 0.22f, 0.08f, 8, boneHi);
        }
    }

    // 3. Monumental Sculpted Giant T-Rex Skull resting proudly on the Central Altar (facing +Z, ~6.8m tall!)
    box({0.0f, 1.58f,  0.45f}, {2.95f, 0.76f, 4.45f}, boneShad);
    box({0.0f, 1.65f,  2.75f}, {2.05f, 0.68f, 2.65f}, boneMid);
    for (float sx : {-1.0f, 1.0f}) {
        for (int t = 0; t < 5; ++t) {
            const float tz = 0.85f + float(t) * 0.72f;
            const float tx = sx * (1.18f - float(t) * 0.09f);
            mb.addCylinder({tx, 1.96f, tz}, {tx, 2.58f, tz + 0.06f}, 0.14f, 0.025f, 6, boneHi);
        }
    }

    // Massive Upper Cranium, Temporal Fenestra & Brow Crest
    mb.addEllipsoid({0.0f, 4.25f, -0.85f}, {2.15f, 1.85f, 2.25f}, 12, 14, boneHi, 0.04f, 8101u);
    box({0.0f, 4.10f,  1.25f}, {2.65f, 1.55f, 2.85f}, boneHi);
    box({0.0f, 3.65f,  3.15f}, {1.95f, 1.25f, 2.15f}, boneHi);
    box({0.0f, 5.10f,  1.15f}, {1.45f, 0.62f, 3.85f}, boneMid);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 1.45f, 5.25f, -0.20f}, {sx * 2.15f, 6.25f, -1.05f}, 0.44f, 0.12f, 8, boneMid);
        box({sx * 1.62f, 3.25f, -0.35f}, {0.58f, 0.64f, 2.45f}, boneMid);
        mb.addEllipsoid({sx * 1.28f, 4.35f,  0.55f}, {0.56f, 0.62f, 0.68f}, 8, 10, cavityDark, 0.0f, 8102u);
        mb.addEllipsoid({sx * 1.45f, 4.38f,  0.75f}, {0.34f, 0.34f, 0.34f}, 8, 10, eyeGlow, 0.0f, 8103u);
        mb.addEllipsoid({sx * 1.05f, 3.92f,  2.25f}, {0.36f, 0.42f, 0.56f}, 6, 8, cavityDark, 0.0f, 8104u);
        mb.addEllipsoid({sx * 0.56f, 4.02f,  3.75f}, {0.26f, 0.30f, 0.42f}, 6, 8, cavityDark, 0.0f, 8105u);
        for (int t = 0; t < 6; ++t) {
            const float tz = 0.65f + float(t) * 0.68f;
            const float tx = sx * (1.22f - float(t) * 0.085f);
            const float fangLen = (t == 1 || t == 2) ? 0.92f : 0.72f;
            mb.addCylinder({tx, 3.28f, tz}, {tx, 3.28f - fangLen, tz - 0.06f}, 0.16f, 0.025f, 6, boneHi);
        }
    }
    return std::move(mb.data);
}

// Iconic Chunky Prehistoric Dinosaur Femur Bone (used for both the 6 Collectible Bones & Spinning Bone Projectiles!)
MeshData buildDinoBone() {
    MeshBuilder mb;
    const Vec3 boneHi{0.97f, 0.93f, 0.80f};
    const Vec3 boneMid{0.88f, 0.82f, 0.66f};
    const Vec3 goldBand{1.00f, 0.82f, 0.24f};

    mb.addCylinder({0.0f, 0.0f, -0.82f}, {0.0f, 0.0f,  0.00f}, 0.24f, 0.17f, 12, boneHi);
    mb.addCylinder({0.0f, 0.0f,  0.00f}, {0.0f, 0.0f,  0.82f}, 0.17f, 0.24f, 12, boneHi);
    mb.addCylinder({0.0f, 0.0f, -0.10f}, {0.0f, 0.0f,  0.10f}, 0.195f, 0.195f, 12, goldBand);

    for (float sz : {-0.92f, 0.92f}) {
        mb.addEllipsoid({-0.22f,  0.12f, sz}, {0.26f, 0.25f, 0.28f}, 8, 10, boneHi,  0.02f, 8201u);
        mb.addEllipsoid({ 0.22f,  0.12f, sz}, {0.26f, 0.25f, 0.28f}, 8, 10, boneHi,  0.02f, 8202u);
        mb.addEllipsoid({ 0.00f, -0.16f, sz}, {0.24f, 0.22f, 0.25f}, 8, 10, boneMid, 0.02f, 8203u);
    }
    return std::move(mb.data);
}

// Giant Articulated Skeletal Tyrannosaurus Rex (Mode 9 Bipedal GPU Skinning — Friendly Rideable Bone-Shooter!)
// Native size: ~10.8m long (-5.8..+5.0 Z) x ~6.1m tall (feet firmly grounded at Y=0.0, facing +Z!)
MeshData buildDinoSkeletalTRex() {
    MeshBuilder mb;
    const Vec3 boneHi{0.94f, 0.90f, 0.77f};
    const Vec3 boneMid{0.84f, 0.79f, 0.65f};
    const Vec3 boneShad{0.72f, 0.66f, 0.54f};
    const Vec3 socketDark{0.10f, 0.11f, 0.09f};
    const Vec3 spiritGlow{0.28f, 1.00f, 0.52f};
    const Vec3 amberCore{1.00f, 0.78f, 0.20f};

    const Vec4 bodyB = animalBone(0, 3.20f, 0.0f, 0.0f);
    const Vec4 headB = animalBone(5, 4.10f, 2.05f, 1.0f);
    const Vec4 armLB = animalBone(1, 3.55f, 1.65f, 0.95f);
    const Vec4 armRB = animalBone(2, 3.55f, 1.65f, 0.95f);
    const Vec4 legLB = animalBone(3, 3.05f, -0.25f, 1.0f);
    const Vec4 legRB = animalBone(4, 3.05f, -0.25f, 1.0f);

    // 1. Massive Pelvis / Ilium Saddle Frame (where the player sits comfortably while riding!)
    mb.addEllipsoid({0.0f, 3.22f, -0.25f}, {0.95f, 0.56f, 1.15f}, 10, 12, boneMid, 0.02f, 8301u, 0.78f, 0.96f, bodyB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addBox({sx * 0.76f - 0.16f, 2.95f, -1.15f}, {sx * 0.76f + 0.16f, 3.68f, 0.62f}, boneHi, 1.0f, 1.0f, 0.78f, 0.96f, false, bodyB);
    }

    // 2. Articulated Thoracic Spine, Dorsal Ridge Spikes, Curved 8-Pair Ribcage & Glowing Spirit Core!
    for (int v = 0; v < 8; ++v) {
        const float t = float(v) / 7.0f;
        const float vz = lerpf(-0.65f, 2.05f, t);
        const float vy = 3.52f + std::sin(t * PI) * 0.52f + t * 0.36f;
        mb.addEllipsoid({0.0f, vy, vz}, {0.32f, 0.28f, 0.24f}, 7, 8, boneHi, 0.01f, 8310u + uint32_t(v), 0.80f, 0.96f, bodyB);
        mb.addCylinder({0.0f, vy + 0.18f, vz}, {0.0f, vy + 0.68f, vz - 0.12f}, 0.12f, 0.03f, 6, boneMid, true, true, 0.82f, 0.98f, 1.0f, bodyB, bodyB);

        if (v >= 1 && v <= 7) {
            const float ribSpan = 1.05f + std::sin((float(v - 1) / 6.0f) * PI) * 0.52f;
            const float ribDrop = 1.25f + std::sin((float(v - 1) / 6.0f) * PI) * 0.45f;
            for (float sx : {-1.0f, 1.0f}) {
                const Vec3 r0{sx * 0.18f, vy - 0.04f, vz};
                const Vec3 r1{sx * ribSpan, vy - ribDrop * 0.36f, vz + 0.08f};
                const Vec3 r2{sx * (ribSpan * 0.82f), vy - ribDrop * 0.84f, vz + 0.18f};
                const Vec3 r3{sx * 0.22f, vy - ribDrop, vz + 0.26f};
                mb.addCylinder(r0, r1, 0.11f, 0.10f, 6, boneHi,  true, true, 0.82f, 0.98f, 1.0f, bodyB, bodyB);
                mb.addCylinder(r1, r2, 0.10f, 0.08f, 6, boneHi,  true, true, 0.80f, 0.98f, 1.0f, bodyB, bodyB);
                mb.addCylinder(r2, r3, 0.08f, 0.05f, 6, boneMid, true, true, 0.78f, 0.96f, 1.0f, bodyB, bodyB);
            }
        }
    }
    mb.addEllipsoid({0.0f, 3.25f, 0.85f}, {0.42f, 0.48f, 0.62f}, 8, 10, spiritGlow, 0.0f, 8325u, 1.0f, 1.0f, bodyB);
    mb.addEllipsoid({0.0f, 3.25f, 0.85f}, {0.26f, 0.30f, 0.38f}, 6, 8,  amberCore,  0.0f, 8326u, 1.0f, 1.0f, bodyB);

    // 3. Massive Skeletal Hind Legs (Femur, Knee, Tibia, Metatarsal & 3-Toed Raptor Claws grounded at Y=0!)
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float sx = (sideIdx == 0) ? -1.0f : 1.0f;
        const Vec4& legB = (sideIdx == 0) ? legLB : legRB;
        const Vec4 legMidB = animalBone(sideIdx == 0 ? 3 : 4, 3.05f, -0.25f, 0.75f);
        const Vec3 hipP  {sx * 0.88f, 3.05f, -0.25f};
        const Vec3 kneeP {sx * 0.98f, 1.92f,  0.42f};
        const Vec3 ankleP{sx * 0.96f, 0.92f, -0.45f};
        const Vec3 footP {sx * 0.96f, 0.16f,  0.10f};

        mb.addEllipsoid(hipP,   {0.34f, 0.34f, 0.34f}, 7, 8, boneMid, 0.0f, 8330u, 0.80f, 0.96f, legMidB);
        mb.addCylinder(hipP,   kneeP,  0.28f, 0.22f, 8, boneHi,  true, true, 0.82f, 0.98f, 1.0f, legMidB, legB);
        mb.addEllipsoid(kneeP,  {0.26f, 0.26f, 0.28f}, 7, 8, boneHi,  0.0f, 8331u, 0.82f, 0.98f, legB);
        mb.addCylinder(kneeP,  ankleP, 0.20f, 0.16f, 8, boneHi,  true, true, 0.80f, 0.98f, 1.0f, legB, legB);
        mb.addEllipsoid(ankleP, {0.22f, 0.20f, 0.24f}, 7, 8, boneMid, 0.0f, 8332u, 0.80f, 0.96f, legB);
        mb.addCylinder(ankleP, footP,  0.17f, 0.19f, 8, boneHi,  true, true, 0.80f, 0.98f, 1.0f, legB, legB);

        for (int toe = -1; toe <= 1; ++toe) {
            const float toeX = sx * 0.96f + float(toe) * 0.32f;
            const float toeZ = 0.10f + (toe == 0 ? 0.88f : 0.72f);
            mb.addCylinder(footP, {toeX, 0.14f, toeZ}, 0.13f, 0.09f, 6, boneHi, true, true, 0.82f, 0.98f, 1.0f, legB, legB);
            mb.addCylinder({toeX, 0.14f, toeZ}, {toeX, 0.03f, toeZ + 0.32f}, 0.085f, 0.015f, 6, boneShad, true, true, 0.82f, 0.98f, 1.0f, legB, legB);
        }
        mb.addCylinder(footP, {sx * 0.96f, 0.06f, -0.36f}, 0.10f, 0.02f, 6, boneMid, true, true, 0.80f, 0.96f, 1.0f, legB, legB);
    }

    // 4. Iconic Tiny Skeletal T-Rex Forearms with 2 Sharp Claws!
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
        const float sx = (sideIdx == 0) ? -1.0f : 1.0f;
        const Vec4& armB = (sideIdx == 0) ? armLB : armRB;
        const Vec3 shP {sx * 0.82f, 3.32f, 1.72f};
        const Vec3 elP {sx * 0.86f, 2.74f, 1.98f};
        const Vec3 haP {sx * 0.80f, 2.52f, 2.46f};
        mb.addCylinder(shP, elP, 0.11f, 0.085f, 6, boneHi, true, true, 0.82f, 0.98f, 1.0f, armB, armB);
        mb.addCylinder(elP, haP, 0.08f, 0.065f, 6, boneHi, true, true, 0.82f, 0.98f, 1.0f, armB, armB);
        mb.addCylinder(haP, haP + Vec3{-0.06f, -0.22f, 0.18f}, 0.045f, 0.01f, 5, boneMid, true, true, 0.82f, 0.98f, 1.0f, armB, armB);
        mb.addCylinder(haP, haP + Vec3{ 0.06f, -0.22f, 0.18f}, 0.045f, 0.01f, 5, boneMid, true, true, 0.82f, 0.98f, 1.0f, armB, armB);
    }

    // 5. S-Curved Skeletal Neck & Giant Ferocious T-Rex Skull Head (part 5)!
    for (int nv = 0; nv < 4; ++nv) {
        const float nt = float(nv) / 3.0f;
        const Vec3 np{0.0f, lerpf(4.02f, 4.92f, nt), lerpf(2.12f, 3.08f, nt)};
        const Vec4 nb = animalBone(5, 4.10f, 2.05f, 0.30f + nt * 0.65f);
        mb.addEllipsoid(np, {0.26f, 0.25f, 0.26f}, 7, 8, boneHi, 0.01f, 8340u + uint32_t(nv), 0.82f, 0.98f, nb);
        mb.addCylinder(np + Vec3{0.0f, 0.15f, 0.0f}, np + Vec3{0.0f, 0.50f, -0.16f}, 0.10f, 0.025f, 6, boneMid, true, true, 0.82f, 0.98f, 1.0f, nb, nb);
    }
    mb.addEllipsoid({0.0f, 5.18f, 3.35f}, {0.82f, 0.72f, 0.88f}, 10, 12, boneHi, 0.03f, 8350u, 0.84f, 0.98f, headB);
    mb.addBox({-0.66f, 4.82f, 3.55f}, {0.66f, 5.65f, 4.85f}, boneHi,  1.0f, 1.0f, 0.84f, 0.98f, false, headB);
    mb.addBox({-0.48f, 4.80f, 4.75f}, {0.48f, 5.42f, 5.42f}, boneHi,  1.0f, 1.0f, 0.84f, 0.98f, false, headB);
    mb.addBox({-0.54f, 4.02f, 3.40f}, {0.54f, 4.38f, 5.18f}, boneMid, 1.0f, 1.0f, 0.80f, 0.96f, false, headB);
    for (float sx : {-1.0f, 1.0f}) {
        mb.addCylinder({sx * 0.58f, 5.62f, 3.42f}, {sx * 0.84f, 6.08f, 3.04f}, 0.19f, 0.05f, 6, boneMid, true, true, 0.82f, 0.98f, 1.0f, headB, headB);
        mb.addEllipsoid({sx * 0.56f, 5.26f, 3.76f}, {0.24f, 0.26f, 0.28f}, 6, 8, socketDark, 0.0f, 8351u, 0.70f, 0.85f, headB);
        mb.addEllipsoid({sx * 0.64f, 5.28f, 3.84f}, {0.14f, 0.14f, 0.14f}, 6, 8, spiritGlow, 0.0f, 8352u, 1.0f, 1.0f, headB);
        mb.addEllipsoid({sx * 0.36f, 5.18f, 4.98f}, {0.15f, 0.16f, 0.22f}, 6, 8, socketDark, 0.0f, 8353u, 0.70f, 0.85f, headB);
        for (int t = 0; t < 5; ++t) {
            const float tz = 3.78f + float(t) * 0.34f;
            const float tx = sx * (0.50f - float(t) * 0.025f);
            mb.addCylinder({tx, 4.82f, tz}, {tx, 4.46f, tz - 0.03f}, 0.068f, 0.012f, 5, boneHi, true, true, 0.88f, 1.0f, 1.0f, headB, headB);
            mb.addCylinder({tx * 0.90f, 4.36f, tz - 0.04f}, {tx * 0.90f, 4.66f, tz}, 0.056f, 0.010f, 5, boneHi, true, true, 0.88f, 1.0f, 1.0f, headB, headB);
        }
    }

    // 6. Sweeping 12-Segment Bony Whip Tail (part 6 — swings dynamically on every colossal footstep!)
    for (int tv = 0; tv < 12; ++tv) {
        const float tt = float(tv + 1) / 12.0f;
        const float tz = -1.05f - tt * 5.05f;
        const float ty = 3.38f - tt * 0.65f + std::sin(tt * PI) * 0.34f;
        const float r  = lerpf(0.32f, 0.06f, tt);
        const Vec4 tb = animalBone(6, 3.35f, -0.95f, clampf(tt * 1.15f, 0.12f, 1.0f));
        mb.addEllipsoid({0.0f, ty, tz}, {r, r * 0.92f, r * 1.25f}, 6, 8, boneHi, 0.01f, 8360u + uint32_t(tv), 0.80f, 0.96f, tb);
        if (tv < 9) {
            mb.addCylinder({0.0f, ty + r * 0.7f, tz}, {0.0f, ty + r * 0.7f + lerpf(0.45f, 0.12f, tt), tz - 0.10f},
                           r * 0.36f, 0.02f, 5, boneMid, true, true, 0.80f, 0.96f, 1.0f, tb, tb);
        }
    }
    return std::move(mb.data);
}

std::vector<MeshData> MeshGenerator::generateAllMeshes() {
    std::vector<MeshData> meshes(static_cast<size_t>(MeshID::Count));

    meshes[size_t(MeshID::GroundQuad)]        = buildGroundQuad();
    meshes[size_t(MeshID::RoadSegment)]       = buildRoadSegment();
    meshes[size_t(MeshID::SidewalkBlock)]     = buildSidewalkBlock();
    meshes[size_t(MeshID::SkyscraperTower)]   = buildSkyscraperTower();
    meshes[size_t(MeshID::SkyscraperGlass)]   = buildSkyscraperGlass();
    meshes[size_t(MeshID::MidriseBuilding)]   = buildMidriseBuilding();
    meshes[size_t(MeshID::VillaBuilding)]     = buildVillaBuilding();
    meshes[size_t(MeshID::WarehouseBuilding)] = buildWarehouseBuilding();
    meshes[size_t(MeshID::BankBuilding)]      = buildBankBuilding();
    meshes[size_t(MeshID::JewelryStore)]      = buildJewelryStore();
    meshes[size_t(MeshID::CornerStore)]       = buildCornerStore();
    meshes[size_t(MeshID::BridgeDeck)]        = buildBridgeDeck();
    meshes[size_t(MeshID::PierWood)]          = buildPierWood();
    meshes[size_t(MeshID::StreetLamp)]        = buildStreetLamp();
    meshes[size_t(MeshID::TrafficLight)]      = buildTrafficLight();
    meshes[size_t(MeshID::TrafficSignalBulb)] = buildTrafficSignalBulb();
    meshes[size_t(MeshID::TreeTrunk)]         = buildTreeTrunk();
    meshes[size_t(MeshID::TreeCanopy)]        = buildTreeCanopy();
    meshes[size_t(MeshID::PalmTrunk)]         = buildPalmTrunk();
    meshes[size_t(MeshID::PalmFronds)]        = buildPalmFronds();
    meshes[size_t(MeshID::BushCluster)]       = buildBushCluster();
    meshes[size_t(MeshID::FireHydrant)]       = buildFireHydrant();
    meshes[size_t(MeshID::Mailbox)]           = buildMailbox();
    meshes[size_t(MeshID::BusStop)]           = buildBusStop();
    meshes[size_t(MeshID::BenchProp)]         = buildBenchProp();
    meshes[size_t(MeshID::TrashBin)]          = buildTrashBin();
    meshes[size_t(MeshID::CrateProp)]         = buildCrateProp();
    meshes[size_t(MeshID::SportsCarBody)]     = buildSportsCarBody();
    meshes[size_t(MeshID::SedanBody)]         = buildSedanBody();
    meshes[size_t(MeshID::MuscleCarBody)]     = buildMuscleCarBody();
    meshes[size_t(MeshID::SUVBody)]           = buildSUVBody();
    meshes[size_t(MeshID::PickupTruckBody)]   = buildPickupTruckBody();
    meshes[size_t(MeshID::SemiBoxTruckBody)]  = buildSemiBoxTruckBody();
    meshes[size_t(MeshID::PoliceCarBody)]     = buildPoliceCarBody();
    meshes[size_t(MeshID::CarWheel)]          = buildCarWheel();
    meshes[size_t(MeshID::TruckWheel)]        = buildTruckWheel();
    meshes[size_t(MeshID::SpeedBoatHull)]     = buildSpeedBoatHull();
    meshes[size_t(MeshID::PatrolBoatHull)]    = buildPatrolBoatHull();
    meshes[size_t(MeshID::CharHead)]          = buildCharHead();
    meshes[size_t(MeshID::CharHairShort)]     = buildCharHairShort();
    meshes[size_t(MeshID::CharHairLong)]      = buildCharHairLong();
    meshes[size_t(MeshID::CharCap)]           = buildCharCap();
    meshes[size_t(MeshID::CharTorsoShirt)]    = buildCharTorsoShirt();
    meshes[size_t(MeshID::CharTorsoJacket)]   = buildCharTorsoJacket();
    meshes[size_t(MeshID::CharLegsPants)]     = buildCharLegsPants();
    meshes[size_t(MeshID::WeaponRifle)]       = buildWeaponRifle();
    meshes[size_t(MeshID::WeaponRocketLauncher)] = buildWeaponRocketLauncher();
    meshes[size_t(MeshID::TankHull)]          = buildTankHull();
    meshes[size_t(MeshID::TankTurret)]        = buildTankTurret();
    meshes[size_t(MeshID::FighterJet)]        = buildFighterJet();
    meshes[size_t(MeshID::HelicopterBody)]    = buildHelicopterBody();
    meshes[size_t(MeshID::HelicopterRotor)]   = buildHelicopterRotor();
    meshes[size_t(MeshID::Bomb)]              = buildBomb();
    meshes[size_t(MeshID::Missile)]           = buildMissile();
    meshes[size_t(MeshID::RubbleChunk)]       = buildRubbleChunk();
    meshes[size_t(MeshID::EnterableHall)]     = buildEnterableHall();
    meshes[size_t(MeshID::PineTrunk)]         = buildPineTrunk();
    meshes[size_t(MeshID::PineCanopy)]        = buildPineCanopy();
    meshes[size_t(MeshID::WillowTrunk)]       = buildWillowTrunk();
    meshes[size_t(MeshID::WillowCanopy)]      = buildWillowCanopy();
    meshes[size_t(MeshID::BirchTrunk)]        = buildBirchTrunk();
    meshes[size_t(MeshID::BirchCanopy)]       = buildBirchCanopy();
    meshes[size_t(MeshID::CypressTrunk)]      = buildCypressTrunk();
    meshes[size_t(MeshID::CypressCanopy)]     = buildCypressCanopy();
    meshes[size_t(MeshID::BlossomTrunk)]      = buildBlossomTrunk();
    meshes[size_t(MeshID::BlossomCanopy)]     = buildBlossomCanopy();
    meshes[size_t(MeshID::PoliceStation)]     = buildPoliceStation();
    meshes[size_t(MeshID::FerrisWheelFrame)]  = buildFerrisWheelFrame();
    meshes[size_t(MeshID::FerrisWheelRim)]    = buildFerrisWheelRim();
    meshes[size_t(MeshID::FerrisGondola)]     = buildFerrisGondola();
    meshes[size_t(MeshID::CarouselCanopy)]    = buildCarouselCanopy();
    meshes[size_t(MeshID::CarouselHorse)]     = buildCarouselHorse();
    meshes[size_t(MeshID::CoasterPillar)]     = buildCoasterPillar();
    meshes[size_t(MeshID::CoasterCar)]        = buildCoasterCar();
    meshes[size_t(MeshID::DropTowerMast)]     = buildDropTowerMast();
    meshes[size_t(MeshID::DropTowerRing)]     = buildDropTowerRing();
    meshes[size_t(MeshID::CarnivalBooth)]     = buildCarnivalBooth();
    meshes[size_t(MeshID::AnimalSquirrel)]    = buildAnimalSquirrel();
    meshes[size_t(MeshID::BeeHive)]           = buildBeeHive();
    meshes[size_t(MeshID::ZooFence)]          = buildZooFence();
    meshes[size_t(MeshID::AnimalElephant)]    = buildAnimalElephant();
    meshes[size_t(MeshID::AnimalGiraffe)]     = buildAnimalGiraffe();
    meshes[size_t(MeshID::AnimalLion)]        = buildAnimalLion();
    meshes[size_t(MeshID::AnimalBear)]        = buildAnimalBear();
    meshes[size_t(MeshID::AnimalZebra)]       = buildAnimalZebra();
    meshes[size_t(MeshID::AnimalPenguin)]     = buildAnimalPenguin();
    meshes[size_t(MeshID::AnimalDeer)]        = buildAnimalDeer();
    meshes[size_t(MeshID::BirdPigeon)]        = buildBirdPigeon();
    meshes[size_t(MeshID::BirdGull)]          = buildBirdGull();
    meshes[size_t(MeshID::Hospital)]          = buildHospital();
    meshes[size_t(MeshID::AmbulanceBody)]     = buildAmbulanceBody();
    meshes[size_t(MeshID::Tombstone)]         = buildTombstone();
    meshes[size_t(MeshID::GraveMausoleum)]    = buildGraveMausoleum();
    meshes[size_t(MeshID::CemeteryGate)]      = buildCemeteryGate();
    meshes[size_t(MeshID::BeachBar)]          = buildBeachBar();
    meshes[size_t(MeshID::BeachUmbrella)]     = buildBeachUmbrella();
    meshes[size_t(MeshID::RainUmbrella)]      = buildRainUmbrella();
    meshes[size_t(MeshID::AnimalDog)]         = buildAnimalDog();
    meshes[size_t(MeshID::AnimalCat)]         = buildAnimalCat();
    meshes[size_t(MeshID::HotelCasino)]       = buildHotelCasino();
    meshes[size_t(MeshID::SlotMachine)]       = buildSlotMachine();
    meshes[size_t(MeshID::CasinoTable)]       = buildCasinoTable();
    meshes[size_t(MeshID::DeliveryKiosk)]     = buildDeliveryKiosk();
    meshes[size_t(MeshID::DeliveryPackage)]   = buildDeliveryPackage();
    meshes[size_t(MeshID::RangerKiosk)]       = buildRangerKiosk();
    meshes[size_t(MeshID::SeaCave)]           = buildSeaCave();
    meshes[size_t(MeshID::CoralReefCluster)]     = buildCoralReefCluster();
    meshes[size_t(MeshID::Fish)]                 = buildFish();
    meshes[size_t(MeshID::ParkElevatorPavilion)] = buildParkElevatorPavilion();
    meshes[size_t(MeshID::ParkElevatorCabin)]    = buildParkElevatorCabin();
    meshes[size_t(MeshID::UndergroundBase)]      = buildUndergroundBase();
    meshes[size_t(MeshID::AnimalSloth)]          = buildAnimalSloth();
    meshes[size_t(MeshID::SchoolBuilding)]       = buildSchoolBuilding();
    meshes[size_t(MeshID::WeaponLaserGun)]       = buildWeaponLaserGun();
    meshes[size_t(MeshID::DragonBody)]           = buildDragonBody();
    meshes[size_t(MeshID::DragonWingL)]          = buildDragonWing(false);
    meshes[size_t(MeshID::DragonWingR)]          = buildDragonWing(true);
    meshes[size_t(MeshID::Fireball)]             = buildFireball();
    meshes[size_t(MeshID::CaveBat)]              = buildCaveBat();
    meshes[size_t(MeshID::GraveyardGhost)]       = buildGraveyardGhost();
    meshes[size_t(MeshID::SlidingDoorPanel)]     = buildSlidingDoorPanel();
    meshes[size_t(MeshID::SlidingDoorGlass)]     = buildSlidingDoorGlass();
    meshes[size_t(MeshID::CliffBoulder)]         = buildRubbleChunk();
    meshes[size_t(MeshID::CliffDebrisCluster)]   = buildRubbleChunk();
    meshes[size_t(MeshID::DinoTRex)]             = buildAnimalElephant();
    meshes[size_t(MeshID::DinoTriceratops)]      = buildAnimalElephant();
    meshes[size_t(MeshID::DinoBrachiosaurus)]    = buildAnimalGiraffe();
    meshes[size_t(MeshID::AnimalTiger)]          = buildAnimalLion();
    meshes[size_t(MeshID::WaterDragonBody)]      = buildDragonBody();
    meshes[size_t(MeshID::DragonWingMembrane)]   = buildDragonWing(false);
    meshes[size_t(MeshID::WaterDragonWingMembrane)] = buildDragonWing(true);
    meshes[size_t(MeshID::KaijuEgg)]             = buildFireball();
    meshes[size_t(MeshID::KaijuTitan)]           = buildAnimalElephant();
    meshes[size_t(MeshID::PirateChestBase)]      = buildPirateChestBase();
    meshes[size_t(MeshID::PirateChestLid)]       = buildPirateChestLid();
    meshes[size_t(MeshID::GhostShipHull)]        = buildGhostShipHull();
    meshes[size_t(MeshID::GhostShipSails)]       = buildGhostShipSails();
    meshes[size_t(MeshID::PirateTricorn)]        = buildPirateTricorn();
    meshes[size_t(MeshID::PirateCutlass)]        = buildPirateCutlass();
    meshes[size_t(MeshID::VolcanoMagicGem)]      = buildVolcanoMagicGem();
    meshes[size_t(MeshID::LavaMonsterRock)]      = buildLavaMonsterRock();
    meshes[size_t(MeshID::LavaMonsterCore)]      = buildLavaMonsterCore();
    meshes[size_t(MeshID::HauntedPyramid)]       = buildHauntedPyramid();
    meshes[size_t(MeshID::PyramidDoor)]          = buildPyramidDoor();
    meshes[size_t(MeshID::PyramidGem)]           = buildPyramidGem();
    meshes[size_t(MeshID::MummyBody)]            = buildMummyBody();
    meshes[size_t(MeshID::MummyCore)]            = buildMummyCore();
    meshes[size_t(MeshID::SkeletonBody)]         = buildSkeletonBody();
    meshes[size_t(MeshID::WeaponFlamethrower)]   = buildWeaponFlamethrower();
    meshes[size_t(MeshID::IceCave)]              = buildIceCave();
    meshes[size_t(MeshID::IceMagicDiamond)]      = buildIceMagicDiamond();
    meshes[size_t(MeshID::IcePrison)]            = buildIcePrison();
    meshes[size_t(MeshID::YetiBody)]             = buildYetiBody();
    meshes[size_t(MeshID::YetiCore)]             = buildYetiCore();
    meshes[size_t(MeshID::EvilSnowman)]          = buildEvilSnowman();
    meshes[size_t(MeshID::JunglePalace)]         = buildJunglePalace();
    meshes[size_t(MeshID::JunglePalaceDoor)]     = buildJunglePalaceDoor();
    meshes[size_t(MeshID::GlowingLeaf)]          = buildGlowingLeaf();
    meshes[size_t(MeshID::RoyalCrown)]           = buildRoyalCrown();
    meshes[size_t(MeshID::RadioTower)]           = buildRadioTower();
    meshes[size_t(MeshID::SatelliteDish)]        = buildSatelliteDish();
    meshes[size_t(MeshID::UfoSaucer)]            = buildUfoSaucer();
    meshes[size_t(MeshID::GrayAlien)]            = buildGrayAlien();
    meshes[size_t(MeshID::WeaponPlasmaRifle)]    = buildWeaponPlasmaRifle();
    meshes[size_t(MeshID::SkullBomb)]            = buildSkullBomb();
    meshes[size_t(MeshID::RainbowTemple)]        = buildRainbowTemple();
    meshes[size_t(MeshID::RainbowBridgeSeg)]     = buildRainbowBridgeSeg();
    meshes[size_t(MeshID::CloudIsland)]          = buildCloudIsland();
    meshes[size_t(MeshID::CloudCastle)]          = buildCloudCastle();
    meshes[size_t(MeshID::PegasusBody)]          = buildPegasusBody();
    meshes[size_t(MeshID::PegasusWingL)]         = buildPegasusWing(false);
    meshes[size_t(MeshID::PegasusWingR)]         = buildPegasusWing(true);
    meshes[size_t(MeshID::CatTemple)]            = buildCatTemple();
    meshes[size_t(MeshID::CatChamber)]           = buildCatChamber();
    meshes[size_t(MeshID::DinoSkullAltar)]       = buildDinoSkullAltar();
    meshes[size_t(MeshID::DinoBone)]             = buildDinoBone();
    meshes[size_t(MeshID::DinoSkeletalTRex)]     = buildDinoSkeletalTRex();
    meshes[size_t(MeshID::WaterGrid)]            = buildWaterGrid();
    meshes[size_t(MeshID::TerrainPatch)]      = buildTerrainPatch();
    meshes[size_t(MeshID::DecalCube)]         = buildDecalCube();

    return meshes;
}

} // namespace gtip
