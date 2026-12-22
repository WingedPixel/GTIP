#pragma once
#include <cstdint>
#include <vector>

namespace gtip {

struct ProceduralTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba; // 4 bytes per pixel
};

struct ProceduralTextureSet {
    // 2D texture array or atlas slices: 4 slices (Asphalt, Concrete/City, Facade/Windows, Noise/Detail)
    ProceduralTexture albedoAtlas;   // 1024x1024 (2x2 tiles of 512x512)
    ProceduralTexture normalAtlas;   // 1024x1024 tangent-space normals
    ProceduralTexture ormAtlas;      // 1024x1024 R=AO, G=Roughness, B=Metallic, A=EmissiveWindowMask
    ProceduralTexture blueNoise;     // 128x128 RGBA noise for volumetric clouds/SSAO/SSR jitter
};

class TextureGenerator {
public:
    static ProceduralTextureSet generateAll();
};

} // namespace gtip
