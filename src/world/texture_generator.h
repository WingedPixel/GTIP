// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <vector>
#include <array>

namespace gtip {

static constexpr uint32_t PBR_MATERIAL_LAYER_COUNT = 8;
static constexpr uint32_t INTERIOR_CUBE_VARIATIONS = 4;

struct ProceduralTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba; // 4 bytes per pixel
};

struct ProceduralTextureSet {
    // 8 independent 1024x1024 procedural PBR material layers (each gets a full GPU mipmap chain!)
    // 0=Asphalt, 1=Concrete/Sidewalk, 2=GlassCurtainWall, 3=BrickFacade,
    // 4=MarbleStorefront, 5=WoodMetal, 6=Foliage/Grass, 7=Fabric/CarFlake
    std::array<ProceduralTexture, PBR_MATERIAL_LAYER_COUNT> albedoLayers;
    std::array<ProceduralTexture, PBR_MATERIAL_LAYER_COUNT> normalLayers;
    std::array<ProceduralTexture, PBR_MATERIAL_LAYER_COUNT> ormLayers; // R=AO, G=Roughness, B=Metallic, A=WindowMask

    // 4 distinct 512x512x6 procedural 3D Interior Cubemaps (24 array faces for samplerCubeArray!):
    //   0 = Executive Corner Office
    //   1 = Modern Tech & Conference Suite
    //   2 = Warm Residential Loft / Apartment
    //   3 = Luxury Bank & Jewelry Showcase Lobby
    std::array<ProceduralTexture, INTERIOR_CUBE_VARIATIONS * 6> interiorCubeArrayFaces;

    // 128x128 RGBA decorrelated blue noise
    ProceduralTexture blueNoise;
};

class TextureGenerator {
public:
    static ProceduralTextureSet generateAll();
};

} // namespace gtip
