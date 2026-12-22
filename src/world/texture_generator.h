#pragma once
#include <cstdint>
#include <vector>
#include <array>

namespace gtip {

static constexpr uint32_t PBR_MATERIAL_LAYER_COUNT = 8;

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

    // 6 faces of 512x512 procedural 3D Office/Lobby Interior Cubemap (+X, -X, +Y, -Y, +Z, -Z)
    // Used for real-time parallax cubemap Interior Mapping on skyscrapers, banks & jewelry stores!
    std::array<ProceduralTexture, 6> interiorCubeFaces;

    // 128x128 RGBA decorrelated blue noise
    ProceduralTexture blueNoise;
};

class TextureGenerator {
public:
    static ProceduralTextureSet generateAll();
};

} // namespace gtip
