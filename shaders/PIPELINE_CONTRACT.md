# GTIP Vulkan 1.4 Shader & Pipeline Contract

All GLSL 460 shaders compile with `glslc --target-env=vulkan1.3 -O` into `build/shaders/<name>.spv`.
All shaders except `fullscreen.vert`, `hud.vert`, and `hud.frag` `#include "common.glsl"`.

## Vertex Inputs
1. **3D Mesh Vertex** (`shadow_csm.vert`, `gbuffer.vert`, `water.vert`), stride = 64 bytes (`gtip::Vertex`):
   - `layout(location = 0) in vec3 inPos;`     (offset 0,  R32G32B32_SFLOAT)
   - `layout(location = 1) in vec3 inNormal;`  (offset 12, R32G32B32_SFLOAT)
   - `layout(location = 2) in vec4 inTangent;` (offset 24, R32G32B32A32_SFLOAT)
   - `layout(location = 3) in vec2 inUV;`      (offset 40, R32G32_SFLOAT)
   - `layout(location = 4) in vec4 inColor;`   (offset 48, R32G32B32A32_SFLOAT)

2. **Particle Instance Vertex** (`particles.vert`), stride = 48 bytes (`gtip::ParticleVertex`, `VK_VERTEX_INPUT_RATE_INSTANCE`):
   - `layout(location = 0) in vec3 inPos;`     (offset 0,  R32G32B32_SFLOAT)
   - `layout(location = 1) in float inSize;`   (offset 12, R32_SFLOAT)
   - `layout(location = 2) in vec4 inColor;`   (offset 16, R32G32B32A32_SFLOAT)
   - `layout(location = 3) in float inType;`   (offset 32, R32_SFLOAT)

3. **HUD Vertex** (`hud.vert`), stride = 24 bytes:
   - `layout(location = 0) in vec2 inPosNDC;`  (offset 0, R32G32_SFLOAT)
   - `layout(location = 1) in vec4 inColor;`   (offset 8, R32G32B32A32_SFLOAT)

## Descriptor Set Layouts
- **Set 0 (`set0Layout`)**: Defined in `shaders/common.glsl` bindings 0..9 (UBO 0..1, SSBO 2..5, Samplers 6..9).
- **Set 1 (`set1SceneLayout`)**: 13 combined image samplers:
  - `binding = 0`: `sampler2D uGBufAlbedo`     (`RGBA8_UNORM`, RGB=albedo, A=AO)
  - `binding = 1`: `sampler2D uGBufNormal`     (`RGBA16_SFLOAT`, RGB=worldNormal, A=roughness)
  - `binding = 2`: `sampler2D uGBufMaterial`   (`RGBA8_UNORM`, R=metallic, G=emissive/8.0, B=materialType/16.0, A=coat)
  - `binding = 3`: `sampler2D uGBufVelocity`   (`RG16_SFLOAT`, RG=UV motion vector currUV - prevUV)
  - `binding = 4`: `sampler2D uDepthTex`       (`D32_SFLOAT`)
  - `binding = 5`: `sampler2DArray uCsmShadowMap` (4-layer `D32_SFLOAT`)
  - `binding = 6`: `sampler2D uSsaoTex`        (`R16_SFLOAT`)
  - `binding = 7`: `sampler2D uSsssTex`        (`R16_SFLOAT`)
  - `binding = 8`: `sampler2D uHdrSceneTex`    (`RGBA16_SFLOAT`)
  - `binding = 9`: `sampler2D uSsrTex`         (`RGBA16_SFLOAT`)
  - `binding = 10`: `sampler2D uTaaHistoryTex` (`RGBA16_SFLOAT`)
  - `binding = 11`: `sampler2D uBloomTex`      (`RGBA16_SFLOAT`)
  - `binding = 12`: `samplerCube uEnvProbeCube`(`RGBA16_SFLOAT`)
- **Set 2 (`set2ComputeLayout`)**: Compute storage images:
  - `binding = 0`: `layout(set = 2, binding = 0, r16f) uniform writeonly image2D uOutR16F;`
  - `binding = 1`: `layout(set = 2, binding = 1, rgba16f) uniform writeonly image2DArray uOutEnvCube;`
- **Bloom Set 1 (`set1BloomLayout`)**: Used ONLY by `bloom_downsample.frag` and `bloom_upsample.frag`:
  - `binding = 0`: `uniform sampler2D uBloomSrc;`

## Shader File Inventory (22 files -> 22 .spv files)
1. `shadow_csm.vert` / `shadow_csm.frag` (Set 0 + PushConstants; `gl_InstanceIndex + pc.instanceOffset`, `cascades.lightViewProj[pc.cascadeIndex]`)
2. `gbuffer.vert` / `gbuffer.frag` (Set 0 + PushConstants; 4 MRT outputs: loc0 Albedo, loc1 NormalRough, loc2 Material, loc3 Velocity)
3. `gi_sky_probes.comp` (Set 0 + Set 2; `pc.cascadeIndex == 0`: 64x64x6 cubemap update; `pc.cascadeIndex == 1`: 16x6x16 GI probe grid update)
4. `ssao.comp` (Set 0 + Set 1 + Set 2 -> writes raw GTAO to `uOutR16F`)
5. `ssao_blur.comp` (Set 0 + Set 1 + Set 2 -> bilateral blur reading `uSsaoTex` + `uDepthTex`, writing `uOutR16F`)
6. `ssss.comp` (Set 0 + Set 1 + Set 2 -> screen-space contact shadows raymarched along sun dir, writing `uOutR16F`)
7. `fullscreen.vert` (no descriptors; `out vec2 vUV` for triangle covering screen)
8. `deferred_lighting.frag` (Set 0 + Set 1 -> outputs HDR `RGBA16F` to loc0)
9. `ssr.frag` (Set 0 + Set 1 -> outputs HDR SSR reflection + alpha confidence to loc0 `RGBA16F`)
10. `water.vert` / `water.frag` (Set 0 + Set 1 + PushConstants -> renders Gerstner ocean/harbor onto HDR target with depth test)
11. `volumetric_sky_fog.frag` (Set 0 + Set 1 -> composites SSR + atmospheric sky + raymarched volumetric clouds + volumetric height fog + CSM god rays onto HDR target)
12. `particles.vert` / `particles.frag` (Set 0 -> HDR additive/alpha billboard particles with depth test ON, depth write OFF)
13. `taa.frag` (Set 0 + Set 1 -> velocity reprojection + YCoCg variance clamp TAA -> `RGBA16F`)
14. `auto_exposure.comp` (Set 0 + Set 1 -> 16x16 workgroup single-dispatch downsampled luminance measurement & exponential adaptation into `exposureData.avgLuminance` / `exposureData.adaptedExposure`, `pc.param0 = dt`)
15. `bloom_downsample.frag` / `bloom_upsample.frag` (Set 0 + Bloom Set 1 + PushConstants: `pc.param0 = texelW`, `pc.param1 = texelH`, `pc.cascadeIndex == 0` applies soft bright threshold)
16. `post_fx.frag` (Set 0 + Set 1 -> reads `uTaaHistoryTex` [current TAA resolved HDR], `uBloomTex`, `exposureData`, `scene` -> ACES/AgX dynamic tonemapping + anamorphic glare + physically modelled lens flare ghosts/halo/starburst + chromatic aberration + vignette + sRGB encode -> swapchain)
17. `hud.vert` / `hud.frag` (no descriptors -> alpha-blended 2D HUD directly onto swapchain)
