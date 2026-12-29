// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../core/types.h"
#include "glb_loader.h"
#include <cstdint>
#include <string>
#include <vector>

namespace gtip {

// ============================================================================
// GTIP Binary Asset Pack Format (GTIPPAK1)
//   1) Fixed-offset, index-based POD layout (zero JSON/glTF/PNG parsing at load!)
//   2) Direct DMA / Vulkan Transfer Queue layout: exact 80-byte Vertex, uint32_t
//      Index, and pre-mipped BC5/BC7 image copy regions aligned for 1-shot upload!
//   3) Pre-compressed BC7 (RGBA/sRGB PBR) & BC5 (2-channel RG Tangent Normals)
//   4) Adaptive Parallel-Chunked LZ4 vs Uncompressed selected by real SSD+CPU benchmark!
// ============================================================================

constexpr uint32_t ASSET_PACK_VERSION = 1u;

enum class AssetPackCompression : uint32_t {
    None        = 0u, // Direct Win32 ReadFile straight into mapped Vulkan DMA staging buffer
    ParallelLz4 = 1u  // Parallel 2 MiB LZ4 chunks decompressed straight into mapped Vulkan DMA staging buffer
};

enum class AssetPackCompressPolicy : uint8_t {
    Auto = 0, // Empirically benchmark Uncompressed vs Parallel-LZ4 on this machine & keep the faster one!
    Lz4  = 1,
    None = 2
};

enum AssetTextureSlot : uint32_t {
    ASSET_TEX_PROC_ALBEDO   = 0u, // 8x1024^2  VK_FORMAT_BC7_SRGB_BLOCK   (2D Array, 11 mips)
    ASSET_TEX_PROC_NORMAL   = 1u, // 8x1024^2  VK_FORMAT_BC5_UNORM_BLOCK  (2D Array, 11 mips)
    ASSET_TEX_PROC_ORM      = 2u, // 8x1024^2  VK_FORMAT_BC7_UNORM_BLOCK  (2D Array, 11 mips)
    ASSET_TEX_INTERIOR_CUBE = 3u, // 24x512^2  VK_FORMAT_BC7_SRGB_BLOCK   (Cube Array, 10 mips)
    ASSET_TEX_BLUE_NOISE    = 4u, // 1x128^2   VK_FORMAT_R8G8B8A8_UNORM   (2D, 1 mip — lossless!)
    ASSET_TEX_GLB_ALBEDO    = 5u, // Nx1024^2  VK_FORMAT_BC7_UNORM_BLOCK  (2D Array, 11 mips)
    ASSET_TEX_GLB_NORMAL    = 6u, // Nx1024^2  VK_FORMAT_BC7_UNORM_BLOCK  (2D Array, 11 mips)
    ASSET_TEX_SLOT_COUNT    = 7u
};

struct alignas(8) AssetPackHeader {
    char     magic[8];             // "GTIPPAK1"
    uint32_t version;              // ASSET_PACK_VERSION
    uint32_t compressionMode;      // AssetPackCompression
    uint64_t sourceFingerprint;    // FNV-1a hash of vehicles.cfg, models.cfg, all .glb sizes/mtimes & mesh layout
    uint32_t meshCount;            // == MeshID::Count
    uint32_t textureCount;         // == ASSET_TEX_SLOT_COUNT
    uint32_t totalVertices;
    uint32_t totalIndices;
    uint32_t totalMipRegions;
    uint32_t reserved0;
    uint64_t totalStagingBytes;    // Exact single DMA staging buffer size for ALL meshes + ALL textures!
    uint64_t meshTableOffset;
    uint64_t textureTableOffset;
    uint64_t mipRegionTableOffset;
    uint64_t vertexFileOffset;
    uint64_t vertexRawSize;
    uint64_t vertexStoredSize;
    uint64_t vertexStagingOffset;
    uint64_t indexFileOffset;
    uint64_t indexRawSize;
    uint64_t indexStoredSize;
    uint64_t indexStagingOffset;
    uint64_t reserved[14];
};
static_assert(sizeof(AssetPackHeader) == 256, "AssetPackHeader must remain exact 256-byte fixed-offset layout");

struct alignas(8) AssetMeshEntry {
    uint32_t meshId;
    int32_t  vertexOffset;
    uint32_t firstIndex;
    uint32_t indexCount;
    uint32_t vertexCount;
    int32_t  albedoTextureLayer;   // -1 if no GLB texture
    uint32_t flags;                // bit0=glbLoaded, bit1=integratedWheels, bit2=useFleetTint, bit3=isFurry
    float    furStrength;
    float    boundsCenter[3];
    float    boundsRadius;
    float    scaleApplied;
    float    yawDegApplied;
    uint32_t reserved[2];
};
static_assert(sizeof(AssetMeshEntry) == 64, "AssetMeshEntry must remain 64 bytes");

struct alignas(8) AssetTextureDesc {
    uint32_t slot;
    uint32_t width;
    uint32_t height;
    uint32_t layers;
    uint32_t mipLevels;
    uint32_t vkFormat;             // Exact VkFormat enum value (BC7_SRGB=146, BC7_UNORM=145, BC5_UNORM=141, RGBA8=37)
    uint32_t viewType;             // 0=2D, 1=2D_ARRAY, 2=CUBE_ARRAY
    uint32_t createFlags;          // bit0=CUBE_COMPATIBLE
    uint32_t firstMipRegion;
    uint32_t mipRegionCount;
    uint64_t fileOffset;
    uint64_t rawSize;
    uint64_t storedSize;
    uint64_t stagingOffset;        // 256-byte aligned offset inside the single DMA staging buffer!
};
static_assert(sizeof(AssetTextureDesc) == 72, "AssetTextureDesc must remain 72 bytes");

struct alignas(8) AssetMipRegion {
    uint64_t offsetInTexBlob;      // Relative to texture's stagingOffset (16-byte aligned for BC blocks!)
    uint32_t byteSize;
    uint32_t width;
    uint32_t height;
    uint32_t mipLevel;
    uint32_t baseLayer;
    uint32_t layerCount;
};
static_assert(sizeof(AssetMipRegion) == 32, "AssetMipRegion must remain 32 bytes");

struct OpenedAssetPack {
    std::string                  filePath;
    AssetPackHeader              header{};
    std::vector<AssetMeshEntry>  meshes;
    std::vector<AssetTextureDesc> textures;
    std::vector<AssetMipRegion>  mipRegions;
    uint64_t                     fileSizeBytes = 0;
};

struct AssetPackBakeStats {
    bool        skippedUpToDate = false;
    std::string outputPath;
    uint64_t    uncompressedFileBytes = 0;
    uint64_t    lz4FileBytes = 0;
    double      uncompressedLoadMs = 0.0;
    double      lz4LoadMs = 0.0;
    AssetPackCompression chosenCompression = AssetPackCompression::None;
    double      totalBakeMs = 0.0;
    double      avgBc7Rmse = 0.0;
};

class AssetPack {
public:
    // Resolve default pack path (assets/gtip_assets.gtippack next to assets/ dir)
    static std::string defaultPackPath();

    // Compute fast deterministic fingerprint of vehicles.cfg, models.cfg, and all source .glb sizes + mtimes
    static uint64_t computeSourceFingerprint();

    // Offline preprocessor: loads all procedural + GLB meshes & textures (multithreaded),
    // generates full mip chains, compresses to BC5/BC7, benchmarks Uncompressed vs Parallel-LZ4,
    // and writes assets/gtip_assets.gtippack!
    static bool bakeAllAssets(bool forceRebuild,
                              AssetPackCompressPolicy policy,
                              AssetPackBakeStats* outStats = nullptr,
                              std::vector<std::string>* outLogs = nullptr);

    // Zero-parse runtime open: reads ONLY fixed header + offset tables (~12 KB) and verifies sourceFingerprint!
    static bool tryOpenValidPack(OpenedAssetPack& outPack, std::string* outReason = nullptr);

    // Streams/decompresses ALL vertex, index, and pre-mipped BC5/BC7 texture blobs DIRECTLY into
    // the caller's mapped Vulkan DMA staging buffer (zero intermediate CPU copy for uncompressed,
    // parallel multi-core LZ4 decompression directly into staging.mapped for LZ4!).
    static bool streamIntoStagingBuffer(const OpenedAssetPack& pack,
                                        uint8_t* stagingMappedPtr,
                                        size_t stagingCapacityBytes,
                                        double* outReadMs = nullptr,
                                        double* outDecompressMs = nullptr);
};

} // namespace gtip
