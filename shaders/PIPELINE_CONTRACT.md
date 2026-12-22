# GTIP Vulkan 1.4 Shader & Pipeline Contract (AAA Overhaul v2)

All GLSL 460 shaders compile with `glslc --target-env=vulkan1.3 -O` into `build/shaders/<name>.spv`.
All shaders except `fullscreen.vert`, `hud.vert`, and `hud.frag` `#include "common.glsl"`.

## Vertex Inputs
1. **3D Mesh Vertex** (`shadow_csm.vert`, `gbuffer.vert`, `water.vert`), stride = 80 bytes (`gtip::Vertex`):
   - `layout(location = 0) in vec3 inPos;`      (offset 0,  R32G32B32_SFLOAT)
   - `layout(location = 1) in vec3 inNormal;`   (offset 12, R32G32B32_SFLOAT)
   - `layout(location = 2) in vec4 inTangent;`  (offset 24, R32G32B32A32_SFLOAT)
   - `layout(location = 3) in vec2 inUV;`       (offset 40, R32G32_SFLOAT)
   - `layout(location = 4) in vec4 inColor;`    (offset 48, R32G32B32A32_SFLOAT)
   - `layout(location = 5) in vec4 inBoneData;` (offset 64, R32G32B32A32_SFLOAT)

2. **Particle Instance Vertex** (`particles.vert`), stride = 48 bytes (`gtip::ParticleVertex`, `VK_VERTEX_INPUT_RATE_INSTANCE`).
3. **HUD Vertex** (`hud.vert`), stride = 24 bytes.

## Descriptor Set Layouts
- **Set 0 (`set0Layout`)**: 11 bindings (0..10):
  - 0: UBO `SceneUBO`
  - 1: UBO `CascadeUBO`
  - 2: SSBO `InstanceBuffer` (`GpuInstanceData` with `animParams`, up to `32768` instances)
  - 3: SSBO `LightBuffer`
  - 4: SSBO `GIProbeBuffer`
  - 5: SSBO `ExposureSSBO`
  - 6: CombinedImageSampler `sampler2DArray uAlbedoArray` (8 layers of 1024x1024 with full mipmaps + 16x AF!)
  - 7: CombinedImageSampler `sampler2DArray uNormalArray` (8 layers of 1024x1024 with full mipmaps + 16x AF!)
  - 8: CombinedImageSampler `sampler2DArray uOrmArray` (8 layers of 1024x1024 with full mipmaps + 16x AF!)
  - 9: CombinedImageSampler `sampler2D uBlueNoise` (128x128)
  - 10: CombinedImageSampler `samplerCube uInteriorCube` (6 faces of 512x512 with full mipmaps for Cubemap Interior Mapping!)
- **Set 1 (`set1SceneLayout`)**: Unchanged (bindings 0..12).
- **Set 2 (`set2ComputeLayout`)**: Unchanged (bindings 0..1).
- **Bloom Set 1 (`set1BloomLayout`)**: Unchanged (binding 0).
