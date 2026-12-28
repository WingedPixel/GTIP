// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../core/types.h"
#include "mesh_generator.h"
#include "texture_generator.h"
#include <string>
#include <vector>

namespace gtip {

struct GlbLoadResult {
    bool success = false;
    MeshData mesh;
    ProceduralTexture albedoRoughnessTex; // 1024x1024 RGBA8: RGB=sRGB baseColor, A=linear PBR roughness
    ProceduralTexture normalMetalAoTex;   // 1024x1024 RGBA8: RG=tangent normal XY, B=linear metallic, A=baked AO
    bool hasEmbeddedTexture = false;
    uint32_t materialCount = 0;
    uint32_t primitiveCount = 0;
    Vec3 rawExtent{0.0f, 0.0f, 0.0f};
    std::string error;
};

struct GlbVehicleOverrideInfo {
    bool loaded = false;
    bool hasIntegratedWheels = true; // True for AI-generated / full-car GLBs (skips separate procedural wheels)
    bool useFleetTint = false;       // True if instance albedoTint should selectively tint clearcoat body paint
    int32_t albedoTextureLayer = -1; // >= 0 indexes into uAssetAlbedoArray (Set 0 binding 27)
    float scaleApplied = 1.0f;
    float yawDegApplied = 0.0f;
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    std::string sourcePath;
};

// Zero-dependency glTF 2.0 Binary (.glb) loader with embedded WIC PNG/JPEG texture decoding.
// Scans assets/vehicles/ for drop-in vehicle overrides (sports_car.glb, sedan.glb, muscle_car.glb,
// suv.glb, pickup_truck.glb, box_truck.glb, police_car.glb, speedboat.glb, patrol_boat.glb).
class GlbLoader {
public:
    static constexpr uint32_t ASSET_TEX_SIZE = 1024;

    // Load a single .glb file into a unified GTIP MeshData + optional 1024x1024 albedo/roughness texture.
    // Performs full glTF node hierarchy traversal, normal/tangent generation, multi-material packing,
    // and optional auto-fit normalization to targetLength (meters along +Z) and yOffset.
    static GlbLoadResult loadGlbFile(const std::string& filePath,
                                     float targetLengthMeters = 0.0f,
                                     float yOffsetMeters = 0.0f,
                                     bool autoOrientZ = true,
                                     float extraYawDeg = 0.0f,
                                     float extraScale = 1.0f,
                                     bool hasCustomYaw = false);

    // Scan assets/vehicles/ (and optional vehicles.cfg), replace matching vehicle meshes in-place,
    // populate embedded 1024x1024 texture layers, and record human-readable load logs.
    static void applyVehicleOverrides(std::vector<MeshData>& meshes, std::vector<std::string>* outLogs = nullptr);

    // Query override state for any MeshID (safe to call every frame from GameWorld).
    static const GlbVehicleOverrideInfo& getVehicleOverride(MeshID id);

    // Embedded 1024x1024 RGBA8 texture layers for uAssetAlbedoArray (binding 27) & uAssetNormalArray (binding 28).
    // Empty if no textured .glb vehicles were loaded (renderer uploads a 1-layer fallback).
    static const std::vector<ProceduralTexture>& getAssetAlbedoLayers();
    static const std::vector<ProceduralTexture>& getAssetNormalLayers();

    // True if at least one vehicle .glb override was loaded.
    static bool hasAnyVehicleOverrides();

    // Reset cached registry state (called automatically at start of applyVehicleOverrides).
    static void clearRegistry();
};

} // namespace gtip
