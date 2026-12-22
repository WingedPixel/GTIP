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

class MeshBuilder {
public:
    MeshData data;

    uint32_t addVertex(const Vec3& pos, const Vec3& normal, const Vec4& tangent, const Vec2& uv, const Vec4& color) {
        uint32_t idx = static_cast<uint32_t>(data.vertices.size());
        data.vertices.push_back(Vertex{pos, normalize(normal), tangent, uv, color});
        return idx;
    }

    // Adds a triangle guaranteed to wind CCW around desiredNormal (or geometric normal if desiredNormal == 0)
    void addTri(const Vec3& p0, const Vec3& p1, const Vec3& p2,
                const Vec2& uv0, const Vec2& uv1, const Vec2& uv2,
                const Vec3& rgb, float ao0, float ao1, float ao2,
                const Vec3& desiredNormal = Vec3(0.0f)) {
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
        uint32_t i0 = addVertex(p0, n, tang, uv0, Vec4(rgb, ao0));
        uint32_t i1 = addVertex(p1, n, tang, uv1, Vec4(rgb, ao1));
        uint32_t i2 = addVertex(p2, n, tang, uv2, Vec4(rgb, ao2));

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

    // Adds a quad (p0, p1, p2, p3) in loop order, automatically enforcing outward CCW winding
    void addQuad(const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3,
                 const Vec2& uv0, const Vec2& uv1, const Vec2& uv2, const Vec2& uv3,
                 const Vec3& rgb, float ao0, float ao1, float ao2, float ao3,
                 const Vec3& desiredNormal = Vec3(0.0f)) {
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
        uint32_t i0 = addVertex(p0, n, tang, uv0, Vec4(rgb, ao0));
        uint32_t i1 = addVertex(p1, n, tang, uv1, Vec4(rgb, ao1));
        uint32_t i2 = addVertex(p2, n, tang, uv2, Vec4(rgb, ao2));
        uint32_t i3 = addVertex(p3, n, tang, uv3, Vec4(rgb, ao3));

        if (!flip) {
            data.indices.push_back(i0); data.indices.push_back(i1); data.indices.push_back(i2);
            data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i3);
        } else {
            data.indices.push_back(i0); data.indices.push_back(i2); data.indices.push_back(i1);
            data.indices.push_back(i0); data.indices.push_back(i3); data.indices.push_back(i2);
        }
    }

    // Axis-aligned box [minP, maxP] with clean face UVs and vertical AO gradient
    void addBox(const Vec3& minP, const Vec3& maxP, const Vec3& rgb,
                float uvScaleU = 1.0f, float uvScaleV = 1.0f,
                float aoBottom = 0.72f, float aoTop = 1.0f,
                bool includeBottom = true) {
        const float x0 = minP.x, y0 = minP.y, z0 = minP.z;
        const float x1 = maxP.x, y1 = maxP.y, z1 = maxP.z;
        const float sx = (x1 - x0) * uvScaleU;
        const float sy = (y1 - y0) * uvScaleV;
        const float sz = (z1 - z0) * uvScaleU;

        // +Z front
        addQuad({x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1},
                {0,0}, {sx,0}, {sx,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {0,0,1});
        // -Z back
        addQuad({x1,y0,z0}, {x0,y0,z0}, {x0,y1,z0}, {x1,y1,z0},
                {0,0}, {sx,0}, {sx,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {0,0,-1});
        // +X right
        addQuad({x1,y0,z1}, {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1},
                {0,0}, {sz,0}, {sz,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {1,0,0});
        // -X left
        addQuad({x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1}, {x0,y1,z0},
                {0,0}, {sz,0}, {sz,sy}, {0,sy}, rgb, aoBottom, aoBottom, aoTop, aoTop, {-1,0,0});
        // +Y top
        addQuad({x0,y1,z1}, {x1,y1,z1}, {x1,y1,z0}, {x0,y1,z0},
                {0,0}, {sx,0}, {sx,sz}, {0,sz}, rgb, aoTop, aoTop, aoTop, aoTop, {0,1,0});
        // -Y bottom
        if (includeBottom) {
            addQuad({x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1},
                    {0,0}, {sx,0}, {sx,sz}, {0,sz}, rgb, aoBottom, aoBottom, aoBottom, aoBottom, {0,-1,0});
        }
    }

    // Tapered rectangular frustum between y0 and y1 (centered at cx, cz)
    void addFrustum(float cx, float cz, float y0, float y1,
                    float hx0, float hz0, float hx1, float hz1,
                    const Vec3& rgb, float uvU = 1.0f, float uvV = 1.0f,
                    float ao0 = 0.78f, float ao1 = 1.0f,
                    bool capTop = true, bool capBottom = false) {
        Vec3 b0{cx - hx0, y0, cz + hz0};
        Vec3 b1{cx + hx0, y0, cz + hz0};
        Vec3 b2{cx + hx0, y0, cz - hz0};
        Vec3 b3{cx - hx0, y0, cz - hz0};

        Vec3 t0{cx - hx1, y1, cz + hz1};
        Vec3 t1{cx + hx1, y1, cz + hz1};
        Vec3 t2{cx + hx1, y1, cz - hz1};
        Vec3 t3{cx - hx1, y1, cz - hz1};

        // 4 sloped side faces (auto-computed outward normals)
        addQuad(b0, b1, t1, t0, {0,0}, {uvU,0}, {uvU,uvV}, {0,uvV}, rgb, ao0, ao0, ao1, ao1);
        addQuad(b1, b2, t2, t1, {0,0}, {uvU,0}, {uvU,uvV}, {0,uvV}, rgb, ao0, ao0, ao1, ao1);
        addQuad(b2, b3, t3, t2, {0,0}, {uvU,0}, {uvU,uvV}, {0,uvV}, rgb, ao0, ao0, ao1, ao1);
        addQuad(b3, b0, t0, t3, {0,0}, {uvU,0}, {uvU,uvV}, {0,uvV}, rgb, ao0, ao0, ao1, ao1);

        if (capTop) {
            addQuad(t0, t1, t2, t3, {0,0}, {1,0}, {1,1}, {0,1}, rgb, ao1, ao1, ao1, ao1, {0,1,0});
        }
        if (capBottom) {
            addQuad(b3, b2, b1, b0, {0,0}, {1,0}, {1,1}, {0,1}, rgb, ao0, ao0, ao0, ao0, {0,-1,0});
        }
    }

    // Chamfered octagonal architectural shaft (sleek glass skyscraper silhouette)
    void addOctagonShaft(float cx, float cz, float y0, float y1,
                         float rx0, float rz0, float rx1, float rz1,
                         float chamfer, const Vec3& rgb,
                         float uvU = 2.0f, float uvV = 4.0f,
                         float ao0 = 0.80f, float ao1 = 1.0f,
                         bool capTop = true) {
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
            float u0 = float(i) * (uvU * 0.25f);
            float u1 = float(i + 1) * (uvU * 0.25f);
            Vec3 midB = (bot[i] + bot[j]) * 0.5f;
            Vec3 outDir = normalize(Vec3(midB.x - cx, 0.0f, midB.z - cz));
            addQuad(bot[i], bot[j], top[j], top[i],
                    {u0, 0.0f}, {u1, 0.0f}, {u1, uvV}, {u0, uvV},
                    rgb, ao0, ao0, ao1, ao1, outDir);
        }

        if (capTop) {
            Vec3 center{cx, y1, cz};
            for (int i = 0; i < 8; ++i) {
                int j = (i + 1) & 7;
                addTri(center, top[i], top[j], {0.5f, 0.5f}, {0.0f, 0.0f}, {1.0f, 0.0f},
                       rgb * 0.88f, ao1, ao1, ao1, {0,1,0});
            }
        }
    }

    // Arbitrary-axis tapered cylinder from p0 (radius r0) to p1 (radius r1)
    void addCylinder(const Vec3& p0, const Vec3& p1, float r0, float r1, int segs,
                     const Vec3& rgb, bool cap0 = true, bool cap1 = true,
                     float ao0 = 0.78f, float ao1 = 0.96f, float uvScaleV = 1.0f) {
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

        // Smooth cylindrical side quads
        uint32_t baseIdx = static_cast<uint32_t>(data.vertices.size());
        for (int i = 0; i <= segs; ++i) {
            int k = i % segs;
            float u = float(i) / float(segs);
            Vec3 n = norms[k];
            // Adjust normal slightly for cone taper
            if (std::abs(r0 - r1) > 1e-4f) {
                n = normalize(n * len + fwd * (r0 - r1));
            }
            Vec3 tangDir = cross(fwd, norms[k]);
            Vec4 tang = computeOrthoTangent(n, tangDir);
            addVertex(ring0[k], n, tang, {u, 0.0f}, Vec4(rgb, ao0));
            addVertex(ring1[k], n, tang, {u, uvScaleV}, Vec4(rgb, ao1));
        }

        for (int i = 0; i < segs; ++i) {
            uint32_t i0 = baseIdx + uint32_t(i * 2);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + 2;
            uint32_t i3 = i0 + 3;
            // Verify CCW winding against outward normal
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
                       rgb, ao0, ao0, ao0, -fwd);
            }
        }
        if (cap1 && r1 > 1e-4f) {
            for (int i = 0; i < segs; ++i) {
                int j = (i + 1) % segs;
                addTri(p1, ring1[i], ring1[j], {0.5f, 0.5f}, {0.0f, 0.0f}, {1.0f, 0.0f},
                       rgb, ao1, ao1, ao1, fwd);
            }
        }
    }

    // Ellipsoid / organic perturbed foliage cluster
    void addEllipsoid(const Vec3& center, const Vec3& radii, int latSegs, int lonSegs,
                      const Vec3& baseColor, float noiseAmp, uint32_t seed,
                      float aoBottom = 0.55f, float aoTop = 1.0f) {
        uint32_t startV = static_cast<uint32_t>(data.vertices.size());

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
                Vec3 col = baseColor * lerpf(0.76f, 1.12f, hT);
                addVertex(pos, nrm, tang, {u * 2.0f, v * 2.0f}, Vec4(col, ao));
            }
        }

        int stride = lonSegs + 1;
        for (int lat = 0; lat < latSegs; ++lat) {
            for (int lon = 0; lon < lonSegs; ++lon) {
                uint32_t i0 = startV + uint32_t(lat * stride + lon);
                uint32_t i1 = i0 + 1;
                uint32_t i2 = i0 + uint32_t(stride);
                uint32_t i3 = i2 + 1;

                // Ensure outward CCW relative to radial normal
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
    }
};

// ============================================================================
// 1. GroundQuad: Unit island/seawall slab (XZ in [-0.5..+0.5], top at Y=0, skirt to Y=-1)
// ============================================================================
MeshData buildGroundQuad() {
    MeshBuilder mb;
    mb.addBox({-0.5f, -1.0f, -0.5f}, {0.5f, 0.0f, 0.5f}, {1.0f, 1.0f, 1.0f},
              1.0f, 1.0f, 0.65f, 1.0f, false);
    return std::move(mb.data);
}

// ============================================================================
// 2. RoadSegment: Textured asphalt slab (XZ in [-0.5..+0.5], top at Y=0)
// ============================================================================
MeshData buildRoadSegment() {
    MeshBuilder mb;
    // Main asphalt road deck with UV.x across width [0..1] for center/edge lane lines
    mb.addQuad({-0.5f, 0.0f,  0.5f}, { 0.5f, 0.0f,  0.5f},
               { 0.5f, 0.0f, -0.5f}, {-0.5f, 0.0f, -0.5f},
               {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 2.0f}, {0.0f, 2.0f},
               {1.0f, 1.0f, 1.0f}, 0.96f, 0.96f, 0.96f, 0.96f, {0,1,0});

    // Subtle beveled road shoulder / curb edge skirts so roads never float
    Vec3 curbCol{0.78f, 0.78f, 0.76f};
    mb.addQuad({-0.5f, -0.14f, -0.5f}, {-0.5f, -0.14f, 0.5f},
               {-0.5f,  0.0f,   0.5f}, {-0.5f,  0.0f, -0.5f},
               {0,0}, {2,0}, {2,0.1f}, {0,0.1f}, curbCol, 0.72f, 0.72f, 0.92f, 0.92f, {-1,0,0});
    mb.addQuad({ 0.5f, -0.14f,  0.5f}, { 0.5f, -0.14f, -0.5f},
               { 0.5f,  0.0f,  -0.5f}, { 0.5f,  0.0f,   0.5f},
               {0,0}, {2,0}, {2,0.1f}, {0,0.1f}, curbCol, 0.72f, 0.72f, 0.92f, 0.92f, {1,0,0});
    mb.addQuad({-0.5f, -0.14f,  0.5f}, { 0.5f, -0.14f,  0.5f},
               { 0.5f,  0.0f,   0.5f}, {-0.5f,  0.0f,   0.5f},
               {0,0}, {1,0}, {1,0.1f}, {0,0.1f}, curbCol, 0.72f, 0.72f, 0.92f, 0.92f, {0,0,1});
    mb.addQuad({ 0.5f, -0.14f, -0.5f}, {-0.5f, -0.14f, -0.5f},
               {-0.5f,  0.0f,  -0.5f}, { 0.5f,  0.0f,  -0.5f},
               {0,0}, {1,0}, {1,0.1f}, {0,0.1f}, curbCol, 0.72f, 0.72f, 0.92f, 0.92f, {0,0,-1});
    return std::move(mb.data);
}

// ============================================================================
// 3. SidewalkBlock: Raised concrete block with crisp chamfered top curb lip
// ============================================================================
MeshData buildSidewalkBlock() {
    MeshBuilder mb;
    // Lower curb body
    mb.addBox({-0.50f, 0.0f, -0.50f}, {0.50f, 0.82f, 0.50f}, {0.92f, 0.91f, 0.89f},
              4.0f, 0.4f, 0.68f, 0.94f, false);
    // Chamfered top curb edge & paving slab top
    mb.addFrustum(0.0f, 0.0f, 0.82f, 1.0f, 0.50f, 0.50f, 0.488f, 0.488f,
                  {0.98f, 0.97f, 0.95f}, 4.0f, 0.15f, 0.94f, 1.0f, true, false);
    return std::move(mb.data);
}

// ============================================================================
// 4. SkyscraperTower: Multi-tiered Art-Deco/Modern Setback Tower ([-0.5..0.5], Y=0..1)
// ============================================================================
MeshData buildSkyscraperTower() {
    MeshBuilder mb;
    const Vec3 stoneTrim{0.82f, 0.83f, 0.86f};
    const Vec3 facadeMain{1.0f, 1.0f, 1.0f};
    const Vec3 darkMetal{0.34f, 0.37f, 0.42f};

    // Ground lobby podium with recessed base & stone cornice
    mb.addBox({-0.50f, 0.00f, -0.50f}, {0.50f, 0.085f, 0.50f}, stoneTrim, 2.0f, 1.0f, 0.62f, 0.92f, false);
    mb.addBox({-0.52f, 0.085f, -0.52f}, {0.52f, 0.105f, 0.52f}, stoneTrim * 0.95f, 2.0f, 0.25f, 0.84f, 0.98f, true);

    // Main lower tower shaft (Y = 0.105..0.44)
    mb.addBox({-0.45f, 0.105f, -0.45f}, {0.45f, 0.44f, 0.45f}, facadeMain, 2.0f, 4.0f, 0.78f, 0.96f, false);

    // Architectural corner vertical pilasters along lower/mid shaft
    for (int sx : {-1, 1}) {
        for (int sz : {-1, 1}) {
            float px = float(sx) * 0.435f;
            float pz = float(sz) * 0.435f;
            mb.addBox({px - 0.045f, 0.105f, pz - 0.045f}, {px + 0.045f, 0.67f, pz + 0.045f},
                      stoneTrim, 0.4f, 4.0f, 0.76f, 0.98f, false);
        }
    }

    // Mid-height recessed mechanical floor + protruding belt ledge
    mb.addBox({-0.42f, 0.44f, -0.42f}, {0.42f, 0.475f, 0.42f}, darkMetal, 2.0f, 0.5f, 0.62f, 0.78f, false);
    mb.addBox({-0.47f, 0.475f, -0.47f}, {0.47f, 0.495f, 0.47f}, stoneTrim, 2.0f, 0.25f, 0.85f, 0.98f, true);

    // Middle shaft (Y = 0.495..0.68)
    mb.addBox({-0.43f, 0.495f, -0.43f}, {0.43f, 0.68f, 0.43f}, facadeMain, 2.0f, 2.5f, 0.84f, 0.98f, false);
    mb.addBox({-0.46f, 0.68f, -0.46f}, {0.46f, 0.70f, 0.46f}, stoneTrim, 2.0f, 0.25f, 0.86f, 1.0f, true);

    // Upper setback tier (Y = 0.70..0.86)
    mb.addBox({-0.34f, 0.70f, -0.34f}, {0.34f, 0.86f, 0.34f}, facadeMain, 1.5f, 2.0f, 0.88f, 1.0f, false);
    mb.addBox({-0.37f, 0.86f, -0.37f}, {0.37f, 0.88f, 0.37f}, stoneTrim, 1.5f, 0.2f, 0.90f, 1.0f, true);

    // Articulated setback crown & rooftop mechanical penthouse/HVAC
    mb.addFrustum(0.0f, 0.0f, 0.88f, 0.945f, 0.26f, 0.26f, 0.19f, 0.19f, facadeMain * 0.95f, 1.2f, 1.0f, 0.92f, 1.0f);
    mb.addBox({-0.28f, 0.88f,  0.14f}, {-0.14f, 0.925f, 0.28f}, darkMetal * 1.1f, 0.5f, 0.5f, 0.85f, 0.98f, false);
    mb.addBox({ 0.14f, 0.88f, -0.28f}, { 0.28f, 0.920f, -0.14f}, darkMetal * 1.1f, 0.5f, 0.5f, 0.85f, 0.98f, false);

    // Tapered rooftop communications spire
    mb.addCylinder({0.0f, 0.945f, 0.0f}, {0.0f, 1.04f, 0.0f}, 0.026f, 0.005f, 8, {0.86f, 0.88f, 0.92f}, false, true, 0.95f, 1.0f);

    return std::move(mb.data);
}

// ============================================================================
// 5. SkyscraperGlass: Sleek Chamfered Glass Curtain-Wall Tower + Spire (Y=0..1)
// ============================================================================
MeshData buildSkyscraperGlass() {
    MeshBuilder mb;
    const Vec3 glassTint{1.0f, 1.0f, 1.0f};
    const Vec3 trimSteel{0.58f, 0.64f, 0.72f};

    // Sculpted chamfered lobby atrium base
    mb.addOctagonShaft(0.0f, 0.0f, 0.0f, 0.09f, 0.50f, 0.50f, 0.48f, 0.48f, 0.22f, trimSteel, 2.0f, 1.0f, 0.65f, 0.92f, true);

    // Lower sleek glass prism shaft with subtle upward taper
    mb.addOctagonShaft(0.0f, 0.0f, 0.09f, 0.50f, 0.465f, 0.465f, 0.44f, 0.44f, 0.26f, glassTint, 2.5f, 5.0f, 0.80f, 0.96f, false);

    // Recessed sky-lobby / observation band
    mb.addOctagonShaft(0.0f, 0.0f, 0.50f, 0.535f, 0.415f, 0.415f, 0.415f, 0.415f, 0.26f, trimSteel * 0.72f, 2.0f, 0.6f, 0.72f, 0.86f, false);

    // Upper tapered glass shaft
    mb.addOctagonShaft(0.0f, 0.0f, 0.535f, 0.84f, 0.44f, 0.44f, 0.365f, 0.365f, 0.30f, glassTint, 2.2f, 4.0f, 0.88f, 1.0f, true);

    // 4 vertical architectural exoskeleton fins on cardinal faces
    mb.addBox({-0.025f, 0.09f,  0.43f}, { 0.025f, 0.85f,  0.475f}, trimSteel, 0.2f, 6.0f, 0.75f, 1.0f, false);
    mb.addBox({-0.025f, 0.09f, -0.475f}, { 0.025f, 0.85f, -0.43f}, trimSteel, 0.2f, 6.0f, 0.75f, 1.0f, false);
    mb.addBox({ 0.43f,  0.09f, -0.025f}, { 0.475f, 0.85f,  0.025f}, trimSteel, 0.2f, 6.0f, 0.75f, 1.0f, false);
    mb.addBox({-0.475f, 0.09f, -0.025f}, {-0.43f,  0.85f,  0.025f}, trimSteel, 0.2f, 6.0f, 0.75f, 1.0f, false);

    // Crystalline glass parapet crown
    mb.addOctagonShaft(0.0f, 0.0f, 0.84f, 0.92f, 0.34f, 0.34f, 0.22f, 0.22f, 0.32f, glassTint * 1.05f, 1.8f, 1.2f, 0.94f, 1.0f, true);

    // Twin sleek needle spires
    mb.addCylinder({-0.045f, 0.91f, 0.0f}, {-0.045f, 1.03f, 0.0f}, 0.018f, 0.004f, 8, {0.90f, 0.93f, 0.96f}, false, true, 0.96f, 1.0f);
    mb.addCylinder({ 0.055f, 0.91f, 0.0f}, { 0.055f, 0.99f, 0.0f}, 0.014f, 0.004f, 8, {0.85f, 0.88f, 0.92f}, false, true, 0.96f, 1.0f);

    return std::move(mb.data);
}

// ============================================================================
// 6. MidriseBuilding: Urban Mid-rise with Cornice, Ledges, Parapet & Rooftop
// ============================================================================
MeshData buildMidriseBuilding() {
    MeshBuilder mb;
    const Vec3 bodyCol{1.0f, 1.0f, 1.0f};
    const Vec3 trimCol{0.84f, 0.82f, 0.78f};
    const Vec3 darkRoof{0.36f, 0.38f, 0.40f};

    // Retail ground-floor base & awning ledge
    mb.addBox({-0.49f, 0.00f, -0.49f}, {0.49f, 0.17f, 0.49f}, {0.74f, 0.73f, 0.72f}, 2.0f, 1.0f, 0.62f, 0.88f, false);
    mb.addBox({-0.52f, 0.16f, -0.52f}, {0.52f, 0.19f, 0.52f}, trimCol, 2.0f, 0.2f, 0.80f, 0.96f, true);

    // Main multi-story body
    mb.addBox({-0.47f, 0.19f, -0.47f}, {0.47f, 0.89f, 0.47f}, bodyCol, 2.0f, 3.0f, 0.78f, 0.98f, false);

    // Subtle protruding mid-floor balcony ledges on front & back
    for (float ly : {0.37f, 0.55f, 0.73f}) {
        mb.addBox({-0.38f, ly,  0.46f}, {-0.08f, ly + 0.032f, 0.525f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true);
        mb.addBox({ 0.08f, ly,  0.46f}, { 0.38f, ly + 0.032f, 0.525f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true);
        mb.addBox({-0.38f, ly, -0.525f}, {-0.08f, ly + 0.032f, -0.46f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true);
        mb.addBox({ 0.08f, ly, -0.525f}, { 0.38f, ly + 0.032f, -0.46f}, trimCol, 1.0f, 0.2f, 0.76f, 0.96f, true);
    }

    // Bold classical projecting cornice + parapet rim
    mb.addBox({-0.52f, 0.89f, -0.52f}, {0.52f, 0.935f, 0.52f}, trimCol, 2.0f, 0.25f, 0.86f, 1.0f, true);
    mb.addBox({-0.48f, 0.935f, -0.48f}, {0.48f, 0.96f, 0.48f}, darkRoof, 1.5f, 0.15f, 0.88f, 0.96f, false);

    // Rooftop stairwell bulkhead & HVAC mechanical units
    mb.addBox({-0.30f, 0.95f, -0.32f}, {-0.04f, 1.00f, -0.08f}, trimCol * 0.85f, 0.6f, 0.4f, 0.86f, 1.0f, false);
    mb.addBox({ 0.10f, 0.95f,  0.08f}, { 0.32f, 0.99f,  0.28f}, darkRoof * 1.2f, 0.5f, 0.4f, 0.86f, 1.0f, false);

    return std::move(mb.data);
}

// ============================================================================
// 7. VillaBuilding: Coastal Residential Building with Porch & Pitched Roof
// ============================================================================
MeshData buildVillaBuilding() {
    MeshBuilder mb;
    const Vec3 stoneBase{0.76f, 0.74f, 0.70f};
    const Vec3 stuccoCol{1.0f, 0.98f, 0.94f};
    const Vec3 roofTile{0.76f, 0.34f, 0.22f};
    const Vec3 darkWindow{0.18f, 0.24f, 0.30f};

    // Stone plinth foundation
    mb.addBox({-0.48f, 0.00f, -0.48f}, {0.48f, 0.10f, 0.48f}, stoneBase, 2.0f, 0.5f, 0.62f, 0.88f, false);

    // Main residential stucco mass
    mb.addBox({-0.44f, 0.10f, -0.44f}, {0.44f, 0.66f, 0.30f}, stuccoCol, 2.0f, 1.5f, 0.78f, 0.98f, false);

    // Front covered porch overhang & slender columns
    mb.addBox({-0.42f, 0.42f, 0.28f}, {0.42f, 0.47f, 0.49f}, roofTile * 0.92f, 1.5f, 0.3f, 0.80f, 0.96f, true);
    mb.addBox({-0.38f, 0.10f, 0.43f}, {-0.32f, 0.42f, 0.48f}, stuccoCol * 0.95f, 0.2f, 0.6f, 0.75f, 0.94f, false);
    mb.addBox({ 0.32f, 0.10f, 0.43f}, { 0.38f, 0.42f, 0.48f}, stuccoCol * 0.95f, 0.2f, 0.6f, 0.75f, 0.94f, false);

    // Architectural window recesses on front & sides
    mb.addBox({-0.30f, 0.20f, 0.29f}, {-0.10f, 0.38f, 0.315f}, darkWindow, 0.5f, 0.5f, 0.72f, 0.90f, false);
    mb.addBox({ 0.10f, 0.20f, 0.29f}, { 0.30f, 0.38f, 0.315f}, darkWindow, 0.5f, 0.5f, 0.72f, 0.90f, false);
    mb.addBox({-0.28f, 0.49f, 0.29f}, { 0.28f, 0.61f, 0.315f}, darkWindow, 1.0f, 0.4f, 0.80f, 0.95f, false);

    // Pitched hipped terracotta roof with generous eaves overhang
    mb.addFrustum(0.0f, -0.07f, 0.65f, 1.00f, 0.51f, 0.46f, 0.16f, 0.04f, roofTile, 2.0f, 1.5f, 0.84f, 1.0f, true, true);

    // Coastal brick chimney
    mb.addBox({0.20f, 0.74f, -0.26f}, {0.31f, 0.98f, -0.15f}, stoneBase * 0.88f, 0.4f, 0.8f, 0.86f, 1.0f, false);

    return std::move(mb.data);
}

// ============================================================================
// 8. WarehouseBuilding: Industrial Harbor Warehouse with Sawtooth Roof & Bay
// ============================================================================
MeshData buildWarehouseBuilding() {
    MeshBuilder mb;
    const Vec3 concBase{0.68f, 0.69f, 0.70f};
    const Vec3 wallCol{0.96f, 0.96f, 0.96f};
    const Vec3 steelRib{0.46f, 0.50f, 0.54f};
    const Vec3 bayDoor{0.24f, 0.26f, 0.30f};
    const Vec3 roofMetal{0.58f, 0.62f, 0.66f};

    // Raised loading dock foundation apron
    mb.addBox({-0.50f, 0.00f, -0.50f}, {0.50f, 0.11f, 0.50f}, concBase, 2.0f, 0.4f, 0.65f, 0.90f, false);

    // Main industrial warehouse walls
    mb.addBox({-0.48f, 0.11f, -0.46f}, {0.48f, 0.72f, 0.46f}, wallCol, 3.0f, 1.5f, 0.74f, 0.96f, false);

    // Exterior structural steel I-beam pilasters along sides
    for (float z : {-0.44f, -0.15f, 0.15f, 0.44f}) {
        mb.addBox({-0.505f, 0.11f, z - 0.025f}, {-0.475f, 0.73f, z + 0.025f}, steelRib, 0.2f, 1.5f, 0.72f, 0.96f, false);
        mb.addBox({ 0.475f, 0.11f, z - 0.025f}, { 0.505f, 0.73f, z + 0.025f}, steelRib, 0.2f, 1.5f, 0.72f, 0.96f, false);
    }

    // Recessed roll-up cargo loading bays on front (+Z) and back (-Z)
    for (float bx : {-0.24f, 0.24f}) {
        mb.addBox({bx - 0.14f, 0.11f,  0.45f}, {bx + 0.14f, 0.48f,  0.485f}, bayDoor, 0.8f, 0.8f, 0.62f, 0.85f, false);
        mb.addBox({bx - 0.14f, 0.11f, -0.485f}, {bx + 0.14f, 0.48f, -0.45f}, bayDoor, 0.8f, 0.8f, 0.62f, 0.85f, false);
    }
    // Loading bay canopy overhang
    mb.addBox({-0.45f, 0.49f, 0.46f}, {0.45f, 0.53f, 0.54f}, steelRib, 2.0f, 0.2f, 0.78f, 0.96f, true);

    // Classic 3-bay industrial sawtooth roof
    for (int i = 0; i < 3; ++i) {
        float z0 = -0.46f + float(i) * (0.92f / 3.0f);
        float z1 = z0 + (0.92f / 3.0f);
        float zPeak = z0 + 0.06f;
        float yBase = 0.72f;
        float yPeak = 0.98f;
        float x0 = -0.49f, x1 = 0.49f;

        // Steep clerestory skylight face
        mb.addQuad({x0, yBase, z0}, {x1, yBase, z0}, {x1, yPeak, zPeak}, {x0, yPeak, zPeak},
                   {0,0}, {2,0}, {2,0.5f}, {0,0.5f}, {0.45f, 0.56f, 0.68f}, 0.86f, 0.86f, 1.0f, 1.0f);
        // Sloped corrugated roof back
        mb.addQuad({x0, yPeak, zPeak}, {x1, yPeak, zPeak}, {x1, yBase, z1}, {x0, yBase, z1},
                   {0,0}, {2,0}, {2,1.0f}, {0,1.0f}, roofMetal, 1.0f, 1.0f, 0.86f, 0.86f);
        // Left & right triangular gable caps
        mb.addTri({x0, yBase, z0}, {x0, yPeak, zPeak}, {x0, yBase, z1}, {0,0}, {0.2f,1}, {1,0}, wallCol * 0.9f, 0.84f, 0.98f, 0.84f, {-1,0,0});
        mb.addTri({x1, yBase, z0}, {x1, yBase, z1}, {x1, yPeak, zPeak}, {0,0}, {1,0}, {0.2f,1}, wallCol * 0.9f, 0.84f, 0.84f, 0.98f, {1,0,0});
    }

    return std::move(mb.data);
}

// ============================================================================
// 9. BridgeDeck: Steel Arch/Girder Bridge Span (road top at Y=0, arch overhead, piers below)
// ============================================================================
MeshData buildBridgeDeck() {
    MeshBuilder mb;
    const Vec3 deckRoad{0.28f, 0.29f, 0.31f};
    const Vec3 concreteCol{0.78f, 0.77f, 0.75f};
    const Vec3 steelArch{0.76f, 0.30f, 0.24f}; // Iconic Golden-Gate / Iron-Port crimson-steel arch!
    const Vec3 steelRail{0.58f, 0.61f, 0.65f};

    // Main concrete box-girder road deck (top surface at Y = 0.0)
    mb.addBox({-0.50f, -0.14f, -0.50f}, {0.50f, 0.00f, 0.50f}, deckRoad, 1.0f, 4.0f, 0.72f, 0.98f, true);
    // Underside structural girder ribs
    mb.addBox({-0.42f, -0.22f, -0.50f}, {-0.30f, -0.14f, 0.50f}, concreteCol * 0.82f, 0.5f, 4.0f, 0.62f, 0.78f, true);
    mb.addBox({ 0.30f, -0.22f, -0.50f}, { 0.42f, -0.14f, 0.50f}, concreteCol * 0.82f, 0.5f, 4.0f, 0.62f, 0.78f, true);

    // Raised side walkways & steel guardrails on ±X
    for (float sx : {-1.0f, 1.0f}) {
        float xIn  = sx * 0.41f;
        float xOut = sx * 0.50f;
        mb.addBox({std::min(xIn, xOut), 0.00f, -0.50f}, {std::max(xIn, xOut), 0.055f, 0.50f},
                  concreteCol, 0.3f, 4.0f, 0.85f, 1.0f, false);
        // Top & mid guardrail horizontal bars
        float rx = sx * 0.475f;
        mb.addBox({rx - 0.015f, 0.11f, -0.50f}, {rx + 0.015f, 0.14f, 0.50f}, steelRail, 0.2f, 6.0f, 0.88f, 1.0f, true);
        mb.addBox({rx - 0.012f, 0.065f, -0.50f}, {rx + 0.012f, 0.085f, 0.50f}, steelRail, 0.2f, 6.0f, 0.86f, 0.96f, true);

        // Parabolic overhead steel arch truss + vertical hanger cables
        constexpr int ARCH_SEGS = 10;
        for (int i = 0; i < ARCH_SEGS; ++i) {
            float t0 = float(i) / float(ARCH_SEGS);
            float t1 = float(i + 1) / float(ARCH_SEGS);
            float z0 = lerpf(-0.46f, 0.46f, t0);
            float z1 = lerpf(-0.46f, 0.46f, t1);
            float y0 = 0.62f * 4.0f * t0 * (1.0f - t0);
            float y1 = 0.62f * 4.0f * t1 * (1.0f - t1);

            mb.addCylinder({rx, y0, z0}, {rx, y1, z1}, 0.026f, 0.026f, 8, steelArch, true, true, 0.88f, 1.0f);

            // Vertical suspender cable down to deck
            if (i > 0) {
                mb.addCylinder({rx, 0.04f, z0}, {rx, y0, z0}, 0.009f, 0.009f, 6, steelRail, false, false, 0.84f, 0.98f);
            }
        }
    }

    // Overhead lateral cross-bracing struts linking the twin arches near crown
    for (float tz : {0.30f, 0.50f, 0.70f}) {
        float z = lerpf(-0.46f, 0.46f, tz);
        float y = 0.62f * 4.0f * tz * (1.0f - tz);
        mb.addCylinder({-0.475f, y, z}, {0.475f, y, z}, 0.018f, 0.018f, 6, steelArch * 0.92f, true, true, 0.92f, 1.0f);
    }

    // Heavy twin concrete support piers at span ends (z = ±0.43, leaving wide navigable water center!)
    for (float pz : {-0.43f, 0.43f}) {
        mb.addBox({-0.46f, -1.00f, pz - 0.055f}, {-0.26f, -0.14f, pz + 0.055f}, concreteCol * 0.86f, 0.5f, 1.5f, 0.58f, 0.86f, false);
        mb.addBox({ 0.26f, -1.00f, pz - 0.055f}, { 0.46f, -0.14f, pz + 0.055f}, concreteCol * 0.86f, 0.5f, 1.5f, 0.58f, 0.86f, false);
        mb.addBox({-0.46f, -0.32f, pz - 0.045f}, { 0.46f, -0.14f, pz + 0.045f}, concreteCol * 0.82f, 1.0f, 0.4f, 0.68f, 0.84f, true);
    }

    return std::move(mb.data);
}

// ============================================================================
// 10. PierWood: Marina Wooden Dock Deck (top at Y=0) with Pilings & Mooring Cleats
// ============================================================================
MeshData buildPierWood() {
    MeshBuilder mb;
    const Vec3 deckWood{0.96f, 0.86f, 0.72f};
    const Vec3 beamWood{0.72f, 0.58f, 0.44f};
    const Vec3 pilingWood{0.58f, 0.48f, 0.38f};
    const Vec3 cleatIron{0.26f, 0.28f, 0.30f};

    // Main planked wooden deck (top surface flush at Y = 0.0)
    mb.addBox({-0.50f, -0.075f, -0.50f}, {0.50f, 0.00f, 0.50f}, deckWood, 2.0f, 4.0f, 0.74f, 0.98f, true);

    // Side timber curb stringers along ±X
    mb.addBox({-0.50f, 0.00f, -0.50f}, {-0.43f, 0.045f, 0.50f}, beamWood, 0.4f, 4.0f, 0.82f, 0.98f, false);
    mb.addBox({ 0.43f, 0.00f, -0.50f}, { 0.50f, 0.045f, 0.50f}, beamWood, 0.4f, 4.0f, 0.82f, 0.98f, false);

    // Underside support joists
    for (float jz : {-0.42f, 0.0f, 0.42f}) {
        mb.addBox({-0.46f, -0.18f, jz - 0.035f}, {0.46f, -0.075f, jz + 0.035f}, beamWood * 0.85f, 1.0f, 0.3f, 0.64f, 0.80f, true);
    }

    // Heavy cylindrical timber pilings plunging down to Y=-1.0 with bollard tops above deck
    for (float pz : {-0.42f, 0.0f, 0.42f}) {
        for (float px : {-0.44f, 0.44f}) {
            mb.addCylinder({px, -1.00f, pz}, {px, 0.16f, pz}, 0.055f, 0.052f, 10, pilingWood, false, true, 0.52f, 0.96f, 2.0f);
        }
    }

    // Cast-iron T-shaped mooring cleats along pier edges
    for (float cz : {-0.22f, 0.22f}) {
        for (float cx : {-0.465f, 0.465f}) {
            mb.addBox({cx - 0.018f, 0.045f, cz - 0.020f}, {cx + 0.018f, 0.075f, cz + 0.020f}, cleatIron, 0.2f, 0.2f, 0.80f, 0.95f, false);
            mb.addBox({cx - 0.022f, 0.072f, cz - 0.065f}, {cx + 0.022f, 0.092f, cz + 0.065f}, cleatIron, 0.2f, 0.4f, 0.86f, 1.0f, true);
        }
    }

    return std::move(mb.data);
}

// ============================================================================
// 11. StreetLamp: Curved Cobra-Head Streetlight Pole (origin Y=0, height ~7.8m, arm +Z)
// ============================================================================
MeshData buildStreetLamp() {
    MeshBuilder mb;
    const Vec3 poleMetal{0.34f, 0.37f, 0.40f};
    const Vec3 housingCol{0.62f, 0.65f, 0.68f};
    const Vec3 lampGlow{1.00f, 0.92f, 0.72f};

    // Cast-iron octagonal pedestal base
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 0.22f, 0.0f}, 0.22f, 0.18f, 8, poleMetal * 0.85f, false, true, 0.60f, 0.82f);
    mb.addCylinder({0.0f, 0.22f, 0.0f}, {0.0f, 0.95f, 0.0f}, 0.15f, 0.11f, 8, poleMetal, false, true, 0.72f, 0.90f);

    // Main tapered steel pole
    mb.addCylinder({0.0f, 0.95f, 0.0f}, {0.0f, 6.70f, 0.0f}, 0.105f, 0.068f, 10, poleMetal, false, false, 0.82f, 0.98f, 3.0f);

    // Smooth curved cobra-head gooseneck bracket reaching toward +Z
    const Vec3 curvePts[5] = {
        {0.0f, 6.65f, 0.00f},
        {0.0f, 7.22f, 0.24f},
        {0.0f, 7.56f, 0.82f},
        {0.0f, 7.62f, 1.55f},
        {0.0f, 7.52f, 2.15f}
    };
    for (int i = 0; i < 4; ++i) {
        mb.addCylinder(curvePts[i], curvePts[i + 1], 0.062f - i * 0.007f, 0.055f - i * 0.007f,
                       8, poleMetal * 1.08f, false, i == 3, 0.92f, 1.0f);
    }

    // Cobra-head aluminum luminaire housing + glowing lens underneath
    mb.addBox({-0.18f, 7.42f, 2.02f}, {0.18f, 7.58f, 2.66f}, housingCol, 0.5f, 0.5f, 0.86f, 1.0f, true);
    mb.addBox({-0.14f, 7.36f, 2.08f}, {0.14f, 7.43f, 2.60f}, lampGlow, 0.5f, 0.5f, 1.0f, 1.0f, true);

    return std::move(mb.data);
}

// ============================================================================
// 12. TrafficLight: Cantilever Signal Pole (origin Y=0, height ~6.5m, arm +Z)
// ============================================================================
MeshData buildTrafficLight() {
    MeshBuilder mb;
    const Vec3 poleCol{0.30f, 0.33f, 0.36f};
    const Vec3 signalBody{0.18f, 0.19f, 0.20f};
    const Vec3 yellowHousing{0.85f, 0.66f, 0.14f};

    // Base & vertical mast
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.0f, 0.35f, 0.0f}, 0.25f, 0.20f, 8, poleCol * 0.85f, false, true, 0.62f, 0.84f);
    mb.addCylinder({0.0f, 0.35f, 0.0f}, {0.0f, 6.40f, 0.0f}, 0.14f, 0.10f, 10, poleCol, false, true, 0.78f, 0.98f, 3.0f);

    // Cantilever horizontal signal arm reaching +Z over the lane
    mb.addCylinder({0.0f, 5.95f, 0.0f}, {0.0f, 6.15f, 4.65f}, 0.095f, 0.055f, 8, poleCol, true, true, 0.90f, 1.0f, 2.0f);

    // Twin suspended vertical signal heads at z=2.4 and z=4.2
    for (float sz : {2.40f, 4.20f}) {
        mb.addBox({-0.18f, 5.18f, sz - 0.16f}, {0.18f, 6.02f, sz + 0.16f}, yellowHousing, 0.5f, 0.8f, 0.84f, 1.0f, true);
        // Dark faceplate + R/Y/G lenses on ±X faces
        mb.addBox({-0.195f, 5.24f, sz - 0.12f}, {0.195f, 5.96f, sz + 0.12f}, signalBody, 0.3f, 0.5f, 0.78f, 0.92f, false);
        mb.addBox({-0.21f, 5.74f, sz - 0.07f}, {0.21f, 5.88f, sz + 0.07f}, {1.00f, 0.15f, 0.10f}, 0.2f, 0.2f, 1.0f, 1.0f, false);
        mb.addBox({-0.21f, 5.52f, sz - 0.07f}, {0.21f, 5.66f, sz + 0.07f}, {1.00f, 0.74f, 0.10f}, 0.2f, 0.2f, 1.0f, 1.0f, false);
        mb.addBox({-0.21f, 5.30f, sz - 0.07f}, {0.21f, 5.44f, sz + 0.07f}, {0.15f, 0.96f, 0.35f}, 0.2f, 0.2f, 1.0f, 1.0f, false);
    }

    return std::move(mb.data);
}

// ============================================================================
// 13. TreeTrunk: Organic Tapered Trunk with Root Flare & Upper Boughs (origin Y=0)
// ============================================================================
MeshData buildTreeTrunk() {
    MeshBuilder mb;
    const Vec3 barkCol{0.44f, 0.32f, 0.22f};
    const Vec3 barkDark{0.34f, 0.24f, 0.16f};

    // Flared base root collar
    mb.addCylinder({0.0f, 0.0f, 0.0f}, {0.03f, 0.75f, -0.02f}, 0.36f, 0.23f, 8, barkDark, false, false, 0.56f, 0.78f, 1.0f);
    // Mid trunk with subtle organic curve
    mb.addCylinder({0.03f, 0.75f, -0.02f}, {-0.04f, 2.05f, 0.04f}, 0.23f, 0.17f, 8, barkCol, false, false, 0.78f, 0.90f, 1.5f);
    mb.addCylinder({-0.04f, 2.05f, 0.04f}, {0.02f, 3.15f, -0.02f}, 0.17f, 0.12f, 8, barkCol, false, true, 0.88f, 0.96f, 1.2f);

    // Three diverging upper canopy branches
    mb.addCylinder({0.00f, 2.75f, 0.00f}, { 0.85f, 4.10f,  0.42f}, 0.11f, 0.055f, 6, barkCol, false, true, 0.88f, 0.96f);
    mb.addCylinder({0.00f, 2.85f, 0.00f}, {-0.78f, 4.20f,  0.35f}, 0.10f, 0.050f, 6, barkCol, false, true, 0.88f, 0.96f);
    mb.addCylinder({0.00f, 2.95f, 0.00f}, { 0.08f, 4.35f, -0.78f}, 0.10f, 0.050f, 6, barkCol, false, true, 0.88f, 0.96f);

    return std::move(mb.data);
}

// ============================================================================
// 14. TreeCanopy: Multi-Cluster Lush Layered Foliage Crown (aligned to TreeTrunk origin)
// ============================================================================
MeshData buildTreeCanopy() {
    MeshBuilder mb;
    // 7 overlapping sculpted organic clusters for rich volume and dappled lighting
    mb.addEllipsoid({ 0.00f, 4.95f,  0.00f}, {1.85f, 1.55f, 1.85f}, 7, 10, {0.32f, 0.54f, 0.24f}, 0.16f, 11, 0.56f, 1.00f);
    mb.addEllipsoid({ 1.15f, 4.25f,  0.55f}, {1.25f, 1.05f, 1.20f}, 6, 8,  {0.36f, 0.58f, 0.25f}, 0.18f, 22, 0.58f, 0.98f);
    mb.addEllipsoid({-1.10f, 4.35f,  0.48f}, {1.22f, 1.08f, 1.18f}, 6, 8,  {0.28f, 0.50f, 0.22f}, 0.18f, 33, 0.56f, 0.96f);
    mb.addEllipsoid({ 0.15f, 4.45f, -1.12f}, {1.28f, 1.10f, 1.15f}, 6, 8,  {0.34f, 0.56f, 0.24f}, 0.18f, 44, 0.58f, 0.98f);
    mb.addEllipsoid({-0.42f, 4.00f,  1.15f}, {1.12f, 0.92f, 1.08f}, 6, 8,  {0.38f, 0.60f, 0.26f}, 0.16f, 55, 0.60f, 0.96f);
    mb.addEllipsoid({ 0.65f, 5.75f, -0.25f}, {1.10f, 0.95f, 1.05f}, 6, 8,  {0.40f, 0.64f, 0.28f}, 0.15f, 66, 0.72f, 1.00f);
    mb.addEllipsoid({-0.55f, 5.65f,  0.28f}, {1.05f, 0.90f, 1.00f}, 6, 8,  {0.35f, 0.58f, 0.26f}, 0.15f, 77, 0.70f, 1.00f);

    return std::move(mb.data);
}

// ============================================================================
// 15. CrateProp: Detailed ISO Shipping Container / Harbor Cargo Crate (Y=0..1)
// ============================================================================
MeshData buildCrateProp() {
    MeshBuilder mb;
    const Vec3 mainBody{1.0f, 1.0f, 1.0f};
    const Vec3 frameSteel{0.78f, 0.79f, 0.81f};
    const Vec3 lockBar{0.62f, 0.65f, 0.68f};

    // Core container box slightly recessed inside corner structural frame
    mb.addBox({-0.475f, 0.03f, -0.475f}, {0.475f, 0.97f, 0.475f}, mainBody, 2.0f, 1.0f, 0.68f, 0.96f, true);

    // Corrugated vertical steel side ribs along ±X walls
    for (int i = -4; i <= 4; ++i) {
        float rz = float(i) * 0.095f;
        mb.addBox({-0.495f, 0.06f, rz - 0.022f}, {-0.472f, 0.94f, rz + 0.022f}, mainBody * 0.96f, 0.2f, 1.0f, 0.72f, 0.96f, false);
        mb.addBox({ 0.472f, 0.06f, rz - 0.022f}, { 0.495f, 0.94f, rz + 0.022f}, mainBody * 0.96f, 0.2f, 1.0f, 0.72f, 0.96f, false);
    }

    // Heavy structural corner posts & top/bottom rail beams
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.0f, 1.0f}) {
            mb.addBox({sx * 0.465f - 0.035f, 0.00f, sz * 0.465f - 0.035f},
                      {sx * 0.465f + 0.035f, 1.00f, sz * 0.465f + 0.035f}, frameSteel, 0.2f, 1.0f, 0.68f, 0.98f, true);
        }
        mb.addBox({sx * 0.465f - 0.035f, 0.95f, -0.50f}, {sx * 0.465f + 0.035f, 1.00f, 0.50f}, frameSteel, 0.2f, 2.0f, 0.88f, 1.0f, true);
        mb.addBox({sx * 0.465f - 0.035f, 0.00f, -0.50f}, {sx * 0.465f + 0.035f, 0.05f, 0.50f}, frameSteel, 0.2f, 2.0f, 0.62f, 0.82f, true);
    }

    // End-door vertical steel locking bars (+Z end)
    for (float bx : {-0.22f, -0.07f, 0.07f, 0.22f}) {
        mb.addBox({bx - 0.012f, 0.08f, 0.475f}, {bx + 0.012f, 0.92f, 0.502f}, lockBar, 0.1f, 1.0f, 0.80f, 0.98f, false);
    }

    return std::move(mb.data);
}

// ============================================================================
// Helper for clean symmetric car body sections along Z (facing +Z)
// ============================================================================
struct CarSlice {
    float z;
    float yBot;
    float yTop;
    float halfWBot;
    float halfWTop;
};

void addCarLoft(MeshBuilder& mb, const std::vector<CarSlice>& slices, const Vec3& rgb,
                float aoBot = 0.68f, float aoTop = 1.0f, bool capFront = true, bool capBack = true) {
    for (size_t i = 0; i + 1 < slices.size(); ++i) {
        const auto& a = slices[i];
        const auto& b = slices[i + 1];

        Vec3 aBL{-a.halfWBot, a.yBot, a.z}, aBR{a.halfWBot, a.yBot, a.z};
        Vec3 aTL{-a.halfWTop, a.yTop, a.z}, aTR{a.halfWTop, a.yTop, a.z};
        Vec3 bBL{-b.halfWBot, b.yBot, b.z}, bBR{b.halfWBot, b.yBot, b.z};
        Vec3 bTL{-b.halfWTop, b.yTop, b.z}, bTR{b.halfWTop, b.yTop, b.z};

        float v0 = float(i) * 0.25f, v1 = float(i + 1) * 0.25f;
        // Top hood/roof/trunk
        mb.addQuad(aTL, aTR, bTR, bTL, {0,v0}, {1,v0}, {1,v1}, {0,v1}, rgb, aoTop, aoTop, aoTop, aoTop, {0,1,0});
        // Bottom underbody
        mb.addQuad(aBR, aBL, bBL, bBR, {0,v0}, {1,v0}, {1,v1}, {0,v1}, rgb * 0.35f, aoBot, aoBot, aoBot, aoBot, {0,-1,0});
        // Right (+X)
        mb.addQuad(aBR, bBR, bTR, aTR, {v0,0}, {v1,0}, {v1,1}, {v0,1}, rgb, aoBot, aoBot, aoTop, aoTop, {1,0.2f,0});
        // Left (-X)
        mb.addQuad(bBL, aBL, aTL, bTL, {v1,0}, {v0,0}, {v0,1}, {v1,1}, rgb, aoBot, aoBot, aoTop, aoTop, {-1,0.2f,0});
    }
    if (capBack && !slices.empty()) {
        const auto& s = slices.front();
        mb.addQuad({s.halfWBot, s.yBot, s.z}, {-s.halfWBot, s.yBot, s.z},
                   {-s.halfWTop, s.yTop, s.z}, {s.halfWTop, s.yTop, s.z},
                   {0,0}, {1,0}, {1,1}, {0,1}, rgb * 0.92f, aoBot, aoBot, aoTop, aoTop, {0,0,-1});
    }
    if (capFront && !slices.empty()) {
        const auto& s = slices.back();
        mb.addQuad({-s.halfWBot, s.yBot, s.z}, {s.halfWBot, s.yBot, s.z},
                   {s.halfWTop, s.yTop, s.z}, {-s.halfWTop, s.yTop, s.z},
                   {0,0}, {1,0}, {1,1}, {0,1}, rgb * 0.92f, aoBot, aoBot, aoTop, aoTop, {0,0,1});
    }
}

// ============================================================================
// 16. SportsCarBody: Aerodynamic Low-Slung Sports Coupe Facing +Z
// ============================================================================
MeshData buildSportsCarBody() {
    MeshBuilder mb;
    const Vec3 paintCol{1.0f, 1.0f, 1.0f};      // Tinted cleanly by RenderInstance::albedoTint
    const Vec3 carbonTrim{0.16f, 0.17f, 0.19f};
    const Vec3 darkGlass{0.10f, 0.14f, 0.20f};
    const Vec3 headlightCol{1.00f, 0.96f, 0.84f};
    const Vec3 taillightCol{1.00f, 0.10f, 0.08f};
    const Vec3 chromeCol{0.85f, 0.88f, 0.92f};

    // Sculpted lower wedge body from rear (-Z) to sharp nose (+Z)
    std::vector<CarSlice> lowerBody = {
        {-2.20f, 0.34f, 0.88f, 0.90f, 0.86f}, // Rear fascia
        {-1.85f, 0.28f, 0.92f, 0.96f, 0.92f}, // Wide rear haunches
        {-0.85f, 0.26f, 0.86f, 0.95f, 0.90f}, // Waistline
        { 0.70f, 0.26f, 0.82f, 0.94f, 0.89f}, // Front cowl
        { 1.65f, 0.26f, 0.72f, 0.94f, 0.88f}, // Front fenders
        { 2.12f, 0.28f, 0.56f, 0.86f, 0.78f}, // Sloped nose
        { 2.28f, 0.30f, 0.44f, 0.76f, 0.68f}  // Front splitter lip
    };
    addCarLoft(mb, lowerBody, paintCol, 0.64f, 1.0f);

    // Aerodynamic coupe greenhouse cabin (raked windshield + fastback rear deck)
    std::vector<CarSlice> cabin = {
        {-1.55f, 0.88f, 0.94f, 0.72f, 0.64f}, // Fastback rear tail
        {-0.82f, 0.86f, 1.24f, 0.78f, 0.62f}, // Rear roof slope
        { 0.15f, 0.84f, 1.25f, 0.80f, 0.64f}, // Roof crest
        { 0.95f, 0.79f, 0.84f, 0.80f, 0.72f}  // Base of raked windshield
    };
    addCarLoft(mb, cabin, darkGlass, 0.82f, 1.0f);

    // Painted roof skin & sleek A/C pillars over the glass cabin
    mb.addBox({-0.61f, 1.23f, -0.82f}, {0.61f, 1.275f, 0.15f}, paintCol, 1.0f, 1.0f, 0.96f, 1.0f, false);

    // Front carbon aero splitter, dark grille & rear diffuser
    mb.addBox({-0.88f, 0.22f,  2.14f}, { 0.88f, 0.30f,  2.34f}, carbonTrim, 1.0f, 0.3f, 0.58f, 0.85f, true);
    mb.addBox({-0.66f, 0.32f,  2.26f}, { 0.66f, 0.48f,  2.31f}, carbonTrim * 0.7f, 1.0f, 0.3f, 0.65f, 0.85f, false);
    mb.addBox({-0.84f, 0.24f, -2.26f}, { 0.84f, 0.44f, -2.14f}, carbonTrim, 1.0f, 0.3f, 0.56f, 0.82f, true);

    // Side skirts & side air-intake vents
    mb.addBox({-0.98f, 0.22f, -1.05f}, {-0.90f, 0.32f, 1.05f}, carbonTrim, 0.3f, 2.0f, 0.58f, 0.82f, true);
    mb.addBox({ 0.90f, 0.22f, -1.05f}, { 0.98f, 0.32f, 1.05f}, carbonTrim, 0.3f, 2.0f, 0.58f, 0.82f, true);

    // Sculpted wheel-arch flares over all 4 wheels (X=±0.88, Z=±1.35)
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.35f, 1.35f}) {
            mb.addBox({sx * 0.95f - 0.05f, 0.58f, sz - 0.42f},
                      {sx * 0.95f + 0.05f, 0.76f, sz + 0.42f}, paintCol * 0.96f, 0.4f, 0.4f, 0.76f, 0.96f, true);
        }
    }

    // Raised GT aerodynamic rear wing spoiler
    mb.addBox({-0.88f, 1.05f, -2.18f}, { 0.88f, 1.11f, -1.94f}, carbonTrim, 1.0f, 0.4f, 0.88f, 1.0f, true);
    mb.addBox({-0.91f, 0.98f, -2.20f}, {-0.86f, 1.16f, -1.92f}, paintCol, 0.2f, 0.3f, 0.88f, 1.0f, true);
    mb.addBox({ 0.86f, 0.98f, -2.20f}, { 0.91f, 1.16f, -1.92f}, paintCol, 0.2f, 0.3f, 0.88f, 1.0f, true);
    mb.addBox({-0.46f, 0.86f, -2.10f}, {-0.40f, 1.06f, -2.00f}, carbonTrim, 0.2f, 0.4f, 0.82f, 0.96f, false);
    mb.addBox({ 0.40f, 0.86f, -2.10f}, { 0.46f, 1.06f, -2.00f}, carbonTrim, 0.2f, 0.4f, 0.82f, 0.96f, false);

    // Sleek side mirrors
    mb.addBox({-1.06f, 0.86f, 0.48f}, {-0.84f, 0.95f, 0.66f}, paintCol, 0.2f, 0.2f, 0.86f, 0.98f, true);
    mb.addBox({ 0.84f, 0.86f, 0.48f}, { 1.06f, 0.95f, 0.66f}, paintCol, 0.2f, 0.2f, 0.86f, 0.98f, true);

    // Bright LED headlights (+Z) & full-width crimson taillight bar (-Z)
    mb.addBox({-0.78f, 0.48f,  2.14f}, {-0.42f, 0.59f,  2.26f}, headlightCol, 0.4f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({ 0.42f, 0.48f,  2.14f}, { 0.78f, 0.59f,  2.26f}, headlightCol, 0.4f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({-0.82f, 0.72f, -2.23f}, { 0.82f, 0.82f, -2.17f}, taillightCol, 1.0f, 0.2f, 1.0f, 1.0f, false);

    // Quad chrome exhaust tips
    for (float ex : {-0.54f, -0.40f, 0.40f, 0.54f}) {
        mb.addCylinder({ex, 0.33f, -2.18f}, {ex, 0.33f, -2.30f}, 0.045f, 0.045f, 8, chromeCol, false, true, 0.80f, 0.96f);
    }

    return std::move(mb.data);
}

// ============================================================================
// 17. SedanBody: Modern 4-Door Executive Urban Sedan Facing +Z
// ============================================================================
MeshData buildSedanBody() {
    MeshBuilder mb;
    const Vec3 paintCol{1.0f, 1.0f, 1.0f};
    const Vec3 darkTrim{0.18f, 0.19f, 0.21f};
    const Vec3 glassCol{0.12f, 0.16f, 0.22f};
    const Vec3 headlightCol{1.00f, 0.96f, 0.86f};
    const Vec3 taillightCol{0.96f, 0.12f, 0.10f};
    const Vec3 chromeCol{0.84f, 0.86f, 0.90f};

    // Main lower sedan body from rear trunk (-Z) to front hood (+Z)
    std::vector<CarSlice> chassis = {
        {-2.30f, 0.36f, 0.96f, 0.86f, 0.82f}, // Rear bumper / trunk edge
        {-1.95f, 0.32f, 1.00f, 0.93f, 0.89f}, // Trunk deck
        {-1.10f, 0.30f, 0.98f, 0.94f, 0.90f}, // Rear quarter
        { 0.95f, 0.30f, 0.96f, 0.94f, 0.90f}, // Front cowl
        { 1.98f, 0.32f, 0.84f, 0.92f, 0.86f}, // Hood front
        { 2.30f, 0.34f, 0.64f, 0.84f, 0.78f}  // Front bumper nose
    };
    addCarLoft(mb, chassis, paintCol, 0.66f, 1.0f);

    // Spacious 4-door greenhouse cabin
    std::vector<CarSlice> cabin = {
        {-1.45f, 0.97f, 1.04f, 0.82f, 0.74f}, // Rear glass base
        {-0.96f, 0.96f, 1.44f, 0.84f, 0.70f}, // C-pillar roof rear
        { 0.36f, 0.96f, 1.45f, 0.84f, 0.70f}, // A-pillar roof front
        { 1.02f, 0.94f, 1.00f, 0.84f, 0.78f}  // Windshield base
    };
    addCarLoft(mb, cabin, glassCol, 0.82f, 1.0f);

    // Painted roof panel & B-pillars
    mb.addBox({-0.69f, 1.43f, -0.96f}, {0.69f, 1.475f, 0.36f}, paintCol, 1.0f, 1.0f, 0.96f, 1.0f, false);
    mb.addBox({-0.84f, 0.95f, -0.34f}, {-0.72f, 1.43f, -0.22f}, darkTrim, 0.2f, 0.5f, 0.82f, 0.96f, false);
    mb.addBox({ 0.72f, 0.95f, -0.34f}, { 0.84f, 1.43f, -0.22f}, darkTrim, 0.2f, 0.5f, 0.82f, 0.96f, false);

    // Front & rear bumpers + front radiator grille
    mb.addBox({-0.90f, 0.28f,  2.22f}, { 0.90f, 0.48f,  2.35f}, darkTrim, 1.0f, 0.3f, 0.62f, 0.86f, true);
    mb.addBox({-0.54f, 0.52f,  2.27f}, { 0.54f, 0.74f,  2.33f}, darkTrim * 0.8f, 0.8f, 0.4f, 0.68f, 0.88f, false);
    mb.addBox({-0.90f, 0.28f, -2.35f}, { 0.90f, 0.48f, -2.22f}, darkTrim, 1.0f, 0.3f, 0.62f, 0.86f, true);

    // Side mirrors
    mb.addBox({-1.05f, 0.98f, 0.52f}, {-0.84f, 1.08f, 0.68f}, paintCol, 0.2f, 0.2f, 0.86f, 0.98f, true);
    mb.addBox({ 0.84f, 0.98f, 0.52f}, { 1.05f, 1.08f, 0.68f}, paintCol, 0.2f, 0.2f, 0.86f, 0.98f, true);

    // Headlights (+Z) & Taillights (-Z)
    mb.addBox({-0.82f, 0.64f,  2.22f}, {-0.52f, 0.78f,  2.32f}, headlightCol, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({ 0.52f, 0.64f,  2.22f}, { 0.82f, 0.78f,  2.32f}, headlightCol, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({-0.84f, 0.74f, -2.33f}, {-0.46f, 0.88f, -2.24f}, taillightCol, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({ 0.46f, 0.74f, -2.33f}, { 0.84f, 0.88f, -2.24f}, taillightCol, 0.3f, 0.2f, 1.0f, 1.0f, false);

    // Dual chrome exhaust pipes
    mb.addCylinder({-0.55f, 0.34f, -2.28f}, {-0.55f, 0.34f, -2.40f}, 0.042f, 0.042f, 8, chromeCol, false, true, 0.78f, 0.94f);
    mb.addCylinder({ 0.55f, 0.34f, -2.28f}, { 0.55f, 0.34f, -2.40f}, 0.042f, 0.042f, 8, chromeCol, false, true, 0.78f, 0.94f);

    return std::move(mb.data);
}

// ============================================================================
// 18. PoliceCarBody: Police Interceptor Cruiser with Push-Bar & Roof Lightbar (+Z)
// ============================================================================
MeshData buildPoliceCarBody() {
    // Start with the muscular sedan base geometry, then add Police Interceptor hardware!
    MeshBuilder mb;
    const Vec3 cruiserDark{0.22f, 0.24f, 0.28f};
    const Vec3 cruiserWhite{0.98f, 0.98f, 1.00f};
    const Vec3 pushSteel{0.14f, 0.15f, 0.17f};
    const Vec3 glassCol{0.10f, 0.14f, 0.20f};
    const Vec3 redPod{1.00f, 0.10f, 0.08f};
    const Vec3 bluePod{0.10f, 0.42f, 1.00f};
    const Vec3 headlightCol{1.00f, 0.97f, 0.88f};

    // Classic Black-and-White Interceptor body (dark front/rear fenders, white doors & roof)
    std::vector<CarSlice> rearSection = {
        {-2.35f, 0.36f, 0.98f, 0.88f, 0.84f},
        {-1.98f, 0.32f, 1.02f, 0.95f, 0.91f},
        {-0.96f, 0.30f, 1.00f, 0.96f, 0.92f}
    };
    addCarLoft(mb, rearSection, cruiserDark, 0.65f, 0.98f, false, true);

    std::vector<CarSlice> midDoors = {
        {-0.96f, 0.30f, 1.00f, 0.96f, 0.92f},
        { 0.94f, 0.30f, 0.98f, 0.96f, 0.92f}
    };
    addCarLoft(mb, midDoors, cruiserWhite, 0.68f, 1.0f, false, false);

    std::vector<CarSlice> frontSection = {
        { 0.94f, 0.30f, 0.98f, 0.96f, 0.92f},
        { 2.02f, 0.32f, 0.86f, 0.94f, 0.88f},
        { 2.34f, 0.34f, 0.66f, 0.86f, 0.80f}
    };
    addCarLoft(mb, frontSection, cruiserDark, 0.65f, 0.98f, true, false);

    // Greenhouse cabin + white interceptor roof
    std::vector<CarSlice> cabin = {
        {-1.46f, 0.98f, 1.06f, 0.84f, 0.76f},
        {-0.95f, 0.98f, 1.46f, 0.86f, 0.72f},
        { 0.38f, 0.98f, 1.47f, 0.86f, 0.72f},
        { 1.04f, 0.96f, 1.02f, 0.86f, 0.80f}
    };
    addCarLoft(mb, cabin, glassCol, 0.82f, 1.0f);
    mb.addBox({-0.71f, 1.45f, -0.95f}, {0.71f, 1.50f, 0.38f}, cruiserWhite, 1.0f, 1.0f, 0.96f, 1.0f, false);

    // Heavy-duty front police RAM push-bar / bull-bar (+Z)
    mb.addBox({-0.44f, 0.28f, 2.34f}, {-0.34f, 0.90f, 2.52f}, pushSteel, 0.2f, 0.6f, 0.72f, 0.96f, true);
    mb.addBox({ 0.34f, 0.28f, 2.34f}, { 0.44f, 0.90f, 2.52f}, pushSteel, 0.2f, 0.6f, 0.72f, 0.96f, true);
    mb.addBox({-0.56f, 0.76f, 2.38f}, { 0.56f, 0.84f, 2.49f}, pushSteel, 0.8f, 0.2f, 0.80f, 0.98f, true);
    mb.addBox({-0.56f, 0.48f, 2.38f}, { 0.56f, 0.56f, 2.49f}, pushSteel, 0.8f, 0.2f, 0.76f, 0.94f, true);

    // Iconic Roof LED Police Lightbar (Red left pod, Silver center mount, Blue right pod)
    mb.addBox({-0.60f, 1.49f, -0.18f}, {-0.14f, 1.65f, 0.14f}, redPod, 0.4f, 0.2f, 1.0f, 1.0f, true);
    mb.addBox({-0.14f, 1.49f, -0.16f}, { 0.14f, 1.64f, 0.12f}, {0.82f, 0.84f, 0.88f}, 0.2f, 0.2f, 0.92f, 1.0f, true);
    mb.addBox({ 0.14f, 1.49f, -0.18f}, { 0.60f, 1.65f, 0.14f}, bluePod, 0.4f, 0.2f, 1.0f, 1.0f, true);

    // Headlights, Taillights & rear police whip antenna
    mb.addBox({-0.84f, 0.66f,  2.26f}, {-0.54f, 0.80f,  2.36f}, headlightCol, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({ 0.54f, 0.66f,  2.26f}, { 0.84f, 0.80f,  2.36f}, headlightCol, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({-0.86f, 0.76f, -2.38f}, {-0.46f, 0.90f, -2.28f}, redPod, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addBox({ 0.46f, 0.76f, -2.38f}, { 0.86f, 0.90f, -2.28f}, redPod, 0.3f, 0.2f, 1.0f, 1.0f, false);
    mb.addCylinder({0.58f, 0.98f, -1.95f}, {0.58f, 1.88f, -2.05f}, 0.012f, 0.005f, 6, pushSteel, false, true, 0.90f, 1.0f);

    return std::move(mb.data);
}

// ============================================================================
// 19. CarWheel: Detailed Tire + 5-Spoke Alloy Rim (Axis along X, R=0.35m, W=0.25m)
// ============================================================================
MeshData buildCarWheel() {
    MeshBuilder mb;
    const Vec3 tireRubber{0.14f, 0.14f, 0.15f};
    const Vec3 rimAlloy{0.84f, 0.86f, 0.90f};
    const Vec3 brakeRotor{0.34f, 0.35f, 0.38f};

    // Main cylindrical tire tread along X axis
    mb.addCylinder({-0.125f, 0.0f, 0.0f}, {0.125f, 0.0f, 0.0f}, 0.35f, 0.35f, 20, tireRubber, true, true, 0.78f, 0.92f, 1.0f);
    // Slightly beveled tire shoulder sidewalls
    mb.addCylinder({-0.138f, 0.0f, 0.0f}, {-0.122f, 0.0f, 0.0f}, 0.31f, 0.35f, 20, tireRubber * 1.08f, false, false, 0.74f, 0.86f);
    mb.addCylinder({ 0.122f, 0.0f, 0.0f}, { 0.138f, 0.0f, 0.0f}, 0.35f, 0.31f, 20, tireRubber * 1.08f, false, false, 0.86f, 0.74f);

    // Alloy rim barrel protruding slightly from both faces
    mb.addCylinder({-0.142f, 0.0f, 0.0f}, {0.142f, 0.0f, 0.0f}, 0.235f, 0.235f, 16, rimAlloy * 0.88f, true, true, 0.85f, 0.98f);
    mb.addCylinder({-0.145f, 0.0f, 0.0f}, {0.145f, 0.0f, 0.0f}, 0.195f, 0.195f, 16, brakeRotor, true, true, 0.65f, 0.78f);

    // 5 crisp metallic star spokes + center hub on both outer & inner wheel faces
    for (int i = 0; i < 5; ++i) {
        float a = (TWO_PI * float(i)) / 5.0f;
        Vec3 tip{0.0f, std::sin(a) * 0.22f, std::cos(a) * 0.22f};
        mb.addCylinder({-0.148f, 0.0f, 0.0f}, {-0.148f, tip.y, tip.z}, 0.028f, 0.022f, 6, rimAlloy, true, true, 0.92f, 1.0f);
        mb.addCylinder({ 0.148f, 0.0f, 0.0f}, { 0.148f, tip.y, tip.z}, 0.028f, 0.022f, 6, rimAlloy, true, true, 0.92f, 1.0f);
    }
    mb.addCylinder({-0.155f, 0.0f, 0.0f}, {0.155f, 0.0f, 0.0f}, 0.062f, 0.062f, 10, rimAlloy, true, true, 0.94f, 1.0f);

    return std::move(mb.data);
}

// ============================================================================
// Helper for Deep-V Marine Boat Hulls (Pointed bow facing +Z)
// ============================================================================
struct BoatStation {
    float z;
    float halfBeamDeck;
    float halfBeamChine;
    float yDeck;
    float yChine;
    float yKeel;
};

void addVHull(MeshBuilder& mb, const std::vector<BoatStation>& st,
              const Vec3& upperHullCol, const Vec3& lowerHullCol, const Vec3& deckCol) {
    for (size_t i = 0; i + 1 < st.size(); ++i) {
        const auto& a = st[i];
        const auto& b = st[i + 1];

        Vec3 aK{0.0f, a.yKeel, a.z}, bK{0.0f, b.yKeel, b.z};
        Vec3 aCL{-a.halfBeamChine, a.yChine, a.z}, aCR{a.halfBeamChine, a.yChine, a.z};
        Vec3 bCL{-b.halfBeamChine, b.yChine, b.z}, bCR{b.halfBeamChine, b.yChine, b.z};
        Vec3 aDL{-a.halfBeamDeck, a.yDeck, a.z},   aDR{a.halfBeamDeck, a.yDeck, a.z};
        Vec3 bDL{-b.halfBeamDeck, b.yDeck, b.z},   bDR{b.halfBeamDeck, b.yDeck, b.z};

        float v0 = float(i) * 0.25f, v1 = float(i + 1) * 0.25f;

        // Starboard (+X) & Port (-X) lower V-hull bottom
        mb.addQuad(aK, bK, bCR, aCR, {0,v0}, {0,v1}, {1,v1}, {1,v0}, lowerHullCol, 0.62f, 0.62f, 0.80f, 0.80f, { 0.55f, -0.82f, 0.0f});
        mb.addQuad(bK, aK, aCL, bCL, {0,v1}, {0,v0}, {1,v0}, {1,v1}, lowerHullCol, 0.62f, 0.62f, 0.80f, 0.80f, {-0.55f, -0.82f, 0.0f});

        // Starboard (+X) & Port (-X) upper freeboard hull sides
        mb.addQuad(aCR, bCR, bDR, aDR, {0,v0}, {0,v1}, {1,v1}, {1,v0}, upperHullCol, 0.80f, 0.80f, 0.98f, 0.98f, { 0.95f, 0.20f, 0.0f});
        mb.addQuad(bCL, aCL, aDL, bDL, {0,v1}, {0,v0}, {1,v0}, {1,v1}, upperHullCol, 0.80f, 0.80f, 0.98f, 0.98f, {-0.95f, 0.20f, 0.0f});

        // Top deck surface
        mb.addQuad(aDL, aDR, bDR, bDL, {0,v0}, {1,v0}, {1,v1}, {0,v1}, deckCol, 0.94f, 0.94f, 0.98f, 0.98f, {0,1,0});
    }

    // Flat stern transom cap at st.front()
    const auto& s = st.front();
    Vec3 sK{0.0f, s.yKeel, s.z};
    Vec3 sCL{-s.halfBeamChine, s.yChine, s.z}, sCR{s.halfBeamChine, s.yChine, s.z};
    Vec3 sDL{-s.halfBeamDeck,  s.yDeck,  s.z}, sDR{s.halfBeamDeck,  s.yDeck,  s.z};
    mb.addTri(sK, sCL, sCR, {0.5f, 0}, {0,0.4f}, {1,0.4f}, lowerHullCol, 0.68f, 0.78f, 0.78f, {0,0,-1});
    mb.addQuad(sCR, sCL, sDL, sDR, {0,0.4f}, {1,0.4f}, {1,1}, {0,1}, upperHullCol, 0.78f, 0.78f, 0.94f, 0.94f, {0,0,-1});
}

// ============================================================================
// 20. SpeedBoatHull: Sleek Deep-V Speedboat Facing +Z with Cockpit & Outboard Motor
// ============================================================================
MeshData buildSpeedBoatHull() {
    MeshBuilder mb;
    const Vec3 hullWhite{1.0f, 1.0f, 1.0f};
    const Vec3 lowerStripe{0.18f, 0.26f, 0.38f};
    const Vec3 deckCol{0.94f, 0.95f, 0.96f};
    const Vec3 seatCol{0.82f, 0.76f, 0.68f};
    const Vec3 windGlass{0.10f, 0.18f, 0.28f};
    const Vec3 motorDark{0.16f, 0.17f, 0.20f};

    std::vector<BoatStation> hull = {
        {-3.40f, 1.18f, 1.02f, 0.56f, 0.04f, -0.46f}, // Stern transom
        {-1.80f, 1.24f, 1.08f, 0.58f, 0.02f, -0.52f}, // Mid-aft
        { 0.40f, 1.22f, 1.04f, 0.62f, 0.04f, -0.54f}, // Midship
        { 2.15f, 0.88f, 0.68f, 0.68f, 0.14f, -0.34f}, // Bow flare
        { 3.45f, 0.32f, 0.20f, 0.74f, 0.30f,  0.02f}, // Fine entry
        { 4.00f, 0.03f, 0.02f, 0.78f, 0.54f,  0.34f}  // Pointed bow stem (+Z)
    };
    addVHull(mb, hull, hullWhite, lowerStripe, deckCol);

    // Raised perimeter gunwale coaming around open cockpit
    mb.addBox({-1.18f, 0.56f, -3.15f}, {-0.96f, 0.76f,  0.80f}, hullWhite, 0.3f, 2.0f, 0.88f, 1.0f, false);
    mb.addBox({ 0.96f, 0.56f, -3.15f}, { 1.18f, 0.76f,  0.80f}, hullWhite, 0.3f, 2.0f, 0.88f, 1.0f, false);
    mb.addBox({-1.08f, 0.56f, -3.38f}, { 1.08f, 0.78f, -2.92f}, hullWhite, 1.0f, 0.3f, 0.88f, 1.0f, false);

    // Cockpit interior benches & helm dashboard
    mb.addBox({-0.88f, 0.52f, -2.86f}, { 0.88f, 0.72f, -2.35f}, seatCol, 1.0f, 0.4f, 0.82f, 0.98f, false);
    mb.addBox({-0.72f, 0.54f, -0.85f}, {-0.14f, 0.88f, -0.38f}, seatCol, 0.4f, 0.4f, 0.82f, 0.98f, false);
    mb.addBox({ 0.14f, 0.54f, -0.85f}, { 0.72f, 0.88f, -0.38f}, seatCol, 0.4f, 0.4f, 0.82f, 0.98f, false);
    mb.addBox({-0.88f, 0.58f,  0.15f}, { 0.88f, 0.94f,  0.76f}, motorDark * 1.4f, 1.0f, 0.4f, 0.80f, 0.96f, false);

    // Swept-back tinted marine wraparound windshield
    mb.addQuad({-0.96f, 0.76f, 0.65f}, {0.96f, 0.76f, 0.65f},
               { 0.84f, 1.24f, -0.15f}, {-0.84f, 1.24f, -0.15f},
               {0,0}, {1,0}, {1,1}, {0,1}, windGlass, 0.90f, 0.90f, 1.0f, 1.0f, {0.0f, 0.55f, 0.83f});
    mb.addQuad({-0.96f, 0.76f, 0.65f}, {-0.84f, 1.24f, -0.15f},
               {-0.96f, 0.76f, -0.65f}, {-0.96f, 0.76f, 0.65f},
               {0,0}, {0.5f,1}, {1,0}, {0,0}, windGlass, 0.90f, 1.0f, 0.90f, 0.90f, {-1,0.2f,0});
    mb.addQuad({ 0.96f, 0.76f, 0.65f}, { 0.96f, 0.76f, -0.65f},
               { 0.84f, 1.24f, -0.15f}, { 0.96f, 0.76f, 0.65f},
               {0,0}, {1,0}, {0.5f,1}, {0,0}, windGlass, 0.90f, 0.90f, 1.0f, 0.90f, {1,0.2f,0});

    // High-power stern outboard motor (cowling + lower unit + skeg + prop hub)
    mb.addBox({-0.24f, 0.35f, -3.96f}, {0.24f, 1.02f, -3.44f}, motorDark, 0.5f, 0.6f, 0.80f, 0.98f, true);
    mb.addBox({-0.12f, -0.35f, -3.76f}, {0.12f, 0.36f, -3.52f}, motorDark * 1.25f, 0.3f, 0.6f, 0.68f, 0.84f, true);
    mb.addCylinder({0.0f, -0.26f, -3.62f}, {0.0f, -0.26f, -3.96f}, 0.08f, 0.04f, 8, {0.78f, 0.80f, 0.84f}, true, true, 0.78f, 0.95f);

    return std::move(mb.data);
}

// ============================================================================
// 21. PatrolBoatHull: Harbor Police Patrol Boat Facing +Z with Wheelhouse & Beacon
// ============================================================================
MeshData buildPatrolBoatHull() {
    MeshBuilder mb;
    const Vec3 hullNavy{0.20f, 0.28f, 0.42f};
    const Vec3 cabinWhite{0.96f, 0.97f, 0.98f};
    const Vec3 rubberFender{0.15f, 0.16f, 0.18f};
    const Vec3 bridgeGlass{0.10f, 0.16f, 0.24f};
    const Vec3 redBeacon{1.00f, 0.12f, 0.10f};
    const Vec3 blueBeacon{0.10f, 0.44f, 1.00f};

    std::vector<BoatStation> hull = {
        {-4.20f, 1.48f, 1.28f, 0.76f, 0.08f, -0.64f},
        {-2.00f, 1.54f, 1.34f, 0.78f, 0.06f, -0.68f},
        { 0.80f, 1.50f, 1.28f, 0.82f, 0.08f, -0.66f},
        { 2.95f, 1.05f, 0.82f, 0.92f, 0.22f, -0.40f},
        { 4.35f, 0.36f, 0.24f, 1.02f, 0.42f,  0.04f},
        { 5.00f, 0.04f, 0.03f, 1.08f, 0.68f,  0.42f}
    };
    addVHull(mb, hull, cabinWhite, hullNavy, {0.72f, 0.75f, 0.78f});

    // Heavy RHIB dark rubber perimeter fender bumper along both sides
    mb.addCylinder({-1.54f, 0.68f, -4.05f}, {-1.52f, 0.74f, 0.80f}, 0.20f, 0.20f, 8, rubberFender, true, false, 0.72f, 0.90f);
    mb.addCylinder({ 1.54f, 0.68f, -4.05f}, { 1.52f, 0.74f, 0.80f}, 0.20f, 0.20f, 8, rubberFender, true, false, 0.72f, 0.90f);
    mb.addCylinder({-1.52f, 0.74f,  0.80f}, { 0.00f, 1.02f, 4.95f}, 0.20f, 0.14f, 8, rubberFender, false, true, 0.78f, 0.94f);
    mb.addCylinder({ 1.52f, 0.74f,  0.80f}, { 0.00f, 1.02f, 4.95f}, 0.20f, 0.14f, 8, rubberFender, false, true, 0.78f, 0.94f);

    // Armored enclosed wheelhouse cabin
    mb.addBox({-1.06f, 0.78f, -1.75f}, {1.06f, 1.52f, 1.25f}, cabinWhite, 1.5f, 0.8f, 0.82f, 0.98f, false);
    // Bridge wraparound dark windows + overhanging pilothouse roof
    mb.addFrustum(0.0f, -0.22f, 1.52f, 2.24f, 1.04f, 1.48f, 0.98f, 1.54f, bridgeGlass, 1.5f, 0.6f, 0.88f, 1.0f, true, false);
    mb.addBox({-1.12f, 2.22f, -1.92f}, {1.12f, 2.34f, 1.52f}, cabinWhite, 1.5f, 1.5f, 0.92f, 1.0f, true);

    // Roof radar mast, radome & Red/Blue police patrol beacon lightbar
    mb.addBox({-0.68f, 2.34f,  0.85f}, {-0.14f, 2.54f, 1.20f}, redBeacon, 0.4f, 0.2f, 1.0f, 1.0f, true);
    mb.addBox({ 0.14f, 2.34f,  0.85f}, { 0.68f, 2.54f, 1.20f}, blueBeacon, 0.4f, 0.2f, 1.0f, 1.0f, true);
    mb.addCylinder({0.0f, 2.34f, -0.65f}, {0.0f, 2.95f, -0.80f}, 0.07f, 0.05f, 8, {0.78f, 0.80f, 0.84f}, false, true, 0.90f, 1.0f);
    mb.addCylinder({0.0f, 2.90f, -0.78f}, {0.0f, 3.12f, -0.78f}, 0.28f, 0.26f, 12, cabinWhite, true, true, 0.94f, 1.0f);

    // Twin heavy-duty patrol outboard engines
    for (float ox : {-0.52f, 0.52f}) {
        mb.addBox({ox - 0.22f, 0.42f, -4.78f}, {ox + 0.22f, 1.24f, -4.22f}, rubberFender * 1.15f, 0.4f, 0.6f, 0.80f, 0.98f, true);
        mb.addBox({ox - 0.11f, -0.40f, -4.56f}, {ox + 0.11f, 0.42f, -4.32f}, rubberFender * 1.3f, 0.2f, 0.6f, 0.68f, 0.84f, true);
    }

    return std::move(mb.data);
}

// ============================================================================
// 22. CharacterBody: Articulated Humanoid Silhouette (feet Y=0, height ~1.78m, facing +Z)
// ============================================================================
MeshData buildCharacterBody() {
    MeshBuilder mb;
    const Vec3 shoeCol{0.18f, 0.18f, 0.20f};
    const Vec3 pantsCol{0.25f, 0.28f, 0.34f};
    const Vec3 jacketCol{1.00f, 1.00f, 1.00f}; // Tinted cleanly by RenderInstance::albedoTint
    const Vec3 skinCol{0.92f, 0.76f, 0.64f};
    const Vec3 hairCol{0.20f, 0.16f, 0.13f};

    // Boots / Shoes (feet planted solidly at Y = 0.0, toes pointing +Z)
    for (float sx : {-0.115f, 0.115f}) {
        mb.addBox({sx - 0.062f, 0.00f, -0.08f}, {sx + 0.062f, 0.10f, 0.14f}, shoeCol, 0.4f, 0.3f, 0.62f, 0.84f, true);
        // Lower legs & thighs
        mb.addCylinder({sx, 0.09f, 0.00f}, {sx, 0.48f, 0.00f}, 0.062f, 0.072f, 8, pantsCol, false, false, 0.70f, 0.86f);
        mb.addCylinder({sx, 0.48f, 0.00f}, {sx, 0.88f, 0.00f}, 0.074f, 0.088f, 8, pantsCol * 1.05f, false, true, 0.82f, 0.92f);
    }

    // Pelvis / belt waist
    mb.addBox({-0.185f, 0.84f, -0.105f}, {0.185f, 0.97f, 0.105f}, {0.20f, 0.20f, 0.22f}, 0.6f, 0.3f, 0.80f, 0.92f, true);

    // Sculpted athletic torso / jacket (tapers slightly wider at shoulders)
    mb.addFrustum(0.0f, 0.0f, 0.96f, 1.44f, 0.175f, 0.105f, 0.225f, 0.125f, jacketCol, 1.0f, 1.0f, 0.84f, 1.0f, true, false);

    // Shoulders, upper arms, forearms & hands in ready forward stance
    for (float sx : {-1.0f, 1.0f}) {
        Vec3 sh{sx * 0.245f, 1.38f, 0.00f};
        Vec3 el{sx * 0.275f, 1.10f, 0.02f};
        Vec3 wr{sx * 0.255f, 0.86f, 0.10f};
        mb.addEllipsoid(sh, {0.075f, 0.075f, 0.075f}, 5, 6, jacketCol * 0.96f, 0.0f, 1, 0.84f, 1.0f);
        mb.addCylinder(sh, el, 0.062f, 0.052f, 8, jacketCol * 0.95f, false, false, 0.84f, 0.94f);
        mb.addCylinder(el, wr, 0.050f, 0.042f, 8, jacketCol * 0.92f, false, true, 0.84f, 0.94f);
        mb.addEllipsoid(wr + Vec3(0.0f, -0.03f, 0.02f), {0.042f, 0.055f, 0.045f}, 4, 6, skinCol, 0.0f, 2, 0.86f, 0.98f);
    }

    // Neck & sculpted head facing +Z (top of head at Y = 1.78m)
    mb.addCylinder({0.0f, 1.42f, 0.00f}, {0.0f, 1.54f, 0.01f}, 0.062f, 0.056f, 8, skinCol * 0.94f, false, false, 0.80f, 0.92f);
    mb.addEllipsoid({0.0f, 1.645f, 0.015f}, {0.105f, 0.132f, 0.115f}, 7, 10, skinCol, 0.0f, 3, 0.84f, 1.0f);
    // Hair cap & subtle sunglasses/visor on +Z face so orientation reads immediately
    mb.addEllipsoid({0.0f, 1.695f, -0.010f}, {0.110f, 0.092f, 0.118f}, 5, 8, hairCol, 0.0f, 4, 0.86f, 1.0f);
    mb.addBox({-0.075f, 1.635f, 0.105f}, {0.075f, 1.670f, 0.132f}, {0.12f, 0.14f, 0.18f}, 0.2f, 0.1f, 0.90f, 1.0f, false);

    return std::move(mb.data);
}

// ============================================================================
// 23. WeaponRifle: Tactical Assault Rifle (barrel pointing +Z)
// ============================================================================
MeshData buildWeaponRifle() {
    MeshBuilder mb;
    const Vec3 gunMetal{0.24f, 0.25f, 0.28f};
    const Vec3 polymerCol{0.16f, 0.17f, 0.19f};
    const Vec3 railSteel{0.34f, 0.36f, 0.40f};

    // Buttstock (-Z)
    mb.addBox({-0.024f, -0.055f, -0.26f}, {0.024f, 0.032f, -0.04f}, polymerCol, 0.4f, 0.2f, 0.78f, 0.96f, true);
    // Upper & lower receiver
    mb.addBox({-0.028f, -0.035f, -0.04f}, {0.028f, 0.055f,  0.22f}, gunMetal, 0.5f, 0.3f, 0.80f, 0.98f, true);
    // Angled pistol grip
    mb.addCylinder({0.0f, -0.03f, -0.01f}, {0.0f, -0.13f, -0.045f}, 0.020f, 0.022f, 6, polymerCol, true, true, 0.74f, 0.90f);
    // Curved tactical magazine
    mb.addBox({-0.017f, -0.175f, 0.075f}, {0.017f, -0.032f, 0.145f}, polymerCol * 1.15f, 0.2f, 0.4f, 0.72f, 0.90f, true);
    // Vented Picatinny rail handguard
    mb.addBox({-0.025f, -0.022f, 0.22f}, {0.025f, 0.048f, 0.46f}, railSteel, 0.5f, 0.2f, 0.82f, 0.98f, true);
    // Precision barrel + flash suppressor muzzle (+Z)
    mb.addCylinder({0.0f, 0.014f, 0.45f}, {0.0f, 0.014f, 0.60f}, 0.011f, 0.010f, 8, gunMetal * 1.15f, false, true, 0.86f, 1.0f);
    mb.addCylinder({0.0f, 0.014f, 0.58f}, {0.0f, 0.014f, 0.64f}, 0.015f, 0.015f, 8, polymerCol, true, true, 0.88f, 1.0f);
    // Top holographic red-dot optic sight & front post
    mb.addBox({-0.020f, 0.055f, 0.03f}, {0.020f, 0.105f, 0.13f}, polymerCol, 0.2f, 0.2f, 0.88f, 1.0f, true);
    mb.addBox({-0.008f, 0.048f, 0.42f}, {0.008f, 0.095f, 0.45f}, railSteel, 0.1f, 0.1f, 0.90f, 1.0f, false);

    return std::move(mb.data);
}

// ============================================================================
// 24. WaterGrid: 160x160 Subdivided Ocean/Harbor Grid covering [-1400, +1400] at Y=0
// ============================================================================
MeshData buildWaterGrid() {
    MeshData mesh;
    constexpr uint32_t CELLS = 160;
    constexpr uint32_t VERTS_PER_SIDE = CELLS + 1;
    constexpr float HALF_EXTENT = 1400.0f;

    mesh.vertices.reserve(size_t(VERTS_PER_SIDE) * VERTS_PER_SIDE);
    mesh.indices.reserve(size_t(CELLS) * CELLS * 6);

    // Smooth non-linear concentration gives extra-fine vertex resolution near the harbor/coast
    // while seamlessly covering the full [-1400, +1400] ocean horizon
    auto mapCoord = [](float t) -> float {
        // t in [-1, +1] -> exact [-1400, +1400]
        return HALF_EXTENT * (0.58f * t + 0.42f * t * t * t);
    };

    for (uint32_t gz = 0; gz < VERTS_PER_SIDE; ++gz) {
        float tz = (float(gz) / float(CELLS)) * 2.0f - 1.0f;
        float wz = mapCoord(tz);
        float v  = (wz / HALF_EXTENT) * 0.5f + 0.5f;

        for (uint32_t gx = 0; gx < VERTS_PER_SIDE; ++gx) {
            float tx = (float(gx) / float(CELLS)) * 2.0f - 1.0f;
            float wx = mapCoord(tx);
            float u  = (wx / HALF_EXTENT) * 0.5f + 0.5f;

            Vertex vert;
            vert.pos     = Vec3(wx, 0.0f, wz);
            vert.normal  = Vec3(0.0f, 1.0f, 0.0f);
            vert.tangent = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
            vert.uv      = Vec2(u, v);
            vert.color   = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
            mesh.vertices.push_back(vert);
        }
    }

    // CCW winding when viewed from +Y above: (i0, i2, i1) and (i1, i2, i3)
    // Verify: p0=(x0,0,z0), p2=(x0,0,z1), p1=(x1,0,z0) -> cross((0,0,dz), (dx,0,0)) = (0, +dz*dx, 0) = +Y!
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

} // namespace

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
    meshes[size_t(MeshID::BridgeDeck)]        = buildBridgeDeck();
    meshes[size_t(MeshID::PierWood)]          = buildPierWood();
    meshes[size_t(MeshID::StreetLamp)]        = buildStreetLamp();
    meshes[size_t(MeshID::TrafficLight)]      = buildTrafficLight();
    meshes[size_t(MeshID::TreeTrunk)]         = buildTreeTrunk();
    meshes[size_t(MeshID::TreeCanopy)]        = buildTreeCanopy();
    meshes[size_t(MeshID::CrateProp)]         = buildCrateProp();
    meshes[size_t(MeshID::SportsCarBody)]     = buildSportsCarBody();
    meshes[size_t(MeshID::SedanBody)]         = buildSedanBody();
    meshes[size_t(MeshID::PoliceCarBody)]     = buildPoliceCarBody();
    meshes[size_t(MeshID::CarWheel)]          = buildCarWheel();
    meshes[size_t(MeshID::SpeedBoatHull)]     = buildSpeedBoatHull();
    meshes[size_t(MeshID::PatrolBoatHull)]    = buildPatrolBoatHull();
    meshes[size_t(MeshID::CharacterBody)]     = buildCharacterBody();
    meshes[size_t(MeshID::WeaponRifle)]       = buildWeaponRifle();
    meshes[size_t(MeshID::WaterGrid)]         = buildWaterGrid();

    return meshes;
}

} // namespace gtip
