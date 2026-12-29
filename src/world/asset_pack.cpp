// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan.h>

#include "asset_pack.h"
#include "bc_codec.h"
#include "mesh_generator.h"
#include "texture_generator.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>
#include <vector>

namespace gtip {

namespace {

constexpr char kPackMagic[8] = {'G', 'T', 'I', 'P', 'P', 'A', 'K', '1'};
// Bump this salt whenever procedural mesh/texture generator code changes so stale packs auto-rebake!
constexpr uint64_t kProceduralSchemaVersion = 0x4754495050414B01ULL;

inline uint64_t alignUp64(uint64_t v, uint64_t a) {
    return (v + (a - 1u)) & ~(a - 1u);
}

inline uint64_t fnv1aHashBytes(uint64_t h, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

inline uint64_t fnv1aHashU64(uint64_t h, uint64_t v) {
    return fnv1aHashBytes(h, &v, sizeof(v));
}

std::string getExeDir() {
    char buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    return std::filesystem::path(buf).parent_path().string();
}

std::filesystem::path findAssetsRootDir() {
    const std::string exeDir = getExeDir();
    const std::array<std::filesystem::path, 8> candidates = {{
        std::filesystem::path("assets"),
        std::filesystem::path("../assets"),
        std::filesystem::path("../../assets"),
        std::filesystem::path("../../../assets"),
        std::filesystem::path(exeDir) / "assets",
        std::filesystem::path(exeDir) / "../assets",
        std::filesystem::path(exeDir) / "../../assets",
        std::filesystem::path(exeDir) / "../../../assets"
    }};
    std::error_code ec;
    for (const auto& c : candidates) {
        if (std::filesystem::exists(c, ec) && std::filesystem::is_directory(c, ec)) {
            return std::filesystem::weakly_canonical(c, ec);
        }
    }
    return std::filesystem::path("assets");
}

bool readExactHandle(HANDLE hFile, uint64_t fileOffset, void* dst, size_t bytes) {
    if (bytes == 0) return true;
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(fileOffset);
    if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
    auto* out = static_cast<uint8_t*>(dst);
    size_t rem = bytes;
    while (rem > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(rem, 64u * 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(hFile, out, chunk, &got, nullptr) || got == 0) return false;
        out += got;
        rem -= got;
    }
    return true;
}

bool writeExactHandle(HANDLE hFile, const void* src, size_t bytes) {
    if (bytes == 0) return true;
    const auto* in = static_cast<const uint8_t*>(src);
    size_t rem = bytes;
    while (rem > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(rem, 64u * 1024u * 1024u));
        DWORD wrote = 0;
        if (!WriteFile(hFile, in, chunk, &wrote, nullptr) || wrote != chunk) return false;
        in += wrote;
        rem -= wrote;
    }
    return true;
}

uint32_t calcMipCount(uint32_t w, uint32_t h) {
    const uint32_t m = std::max(1u, std::max(w, h));
    return static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(m)))) + 1u;
}

struct BakedTexturePayload {
    AssetTextureDesc desc{};
    std::vector<AssetMipRegion> regions;
    std::vector<uint8_t> rawBytes;
};

// Build full mip chain & BC5/BC7/RGBA8 GPU-ready texture blob across all hardware CPU threads!
// Layout inside rawBytes:
//   mip 0: layer 0, layer 1, ..., layer N-1 (contiguous!) -> 1 VkBufferImageCopy per mip level!
//   mip 1: layer 0, layer 1, ..., layer N-1
//   ...
// Every mip start is 16-byte aligned (exact BC block alignment & Vulkan optimalBufferCopyOffsetAlignment)!
BakedTexturePayload bakeTextureArrayPayload(
    AssetTextureSlot slot,
    const ProceduralTexture* layers,
    uint32_t layerCount,
    uint32_t vkFormat,
    uint32_t viewType,
    uint32_t createFlags,
    MipFilterMode mipMode,
    bool generateMips,
    bool tryAllBc7Rotations,
    double* outRmseAccum,
    uint64_t* outRmseBlockCount) {

    BakedTexturePayload out{};
    const uint32_t baseW = layers[0].width;
    const uint32_t baseH = layers[0].height;
    const uint32_t mipLevels = generateMips ? calcMipCount(baseW, baseH) : 1u;

    out.desc.slot = static_cast<uint32_t>(slot);
    out.desc.width = baseW;
    out.desc.height = baseH;
    out.desc.layers = layerCount;
    out.desc.mipLevels = mipLevels;
    out.desc.vkFormat = vkFormat;
    out.desc.viewType = viewType;
    out.desc.createFlags = createFlags;

    const bool isBc5 = (vkFormat == static_cast<uint32_t>(VK_FORMAT_BC5_UNORM_BLOCK));
    const bool isBc7 = (vkFormat == static_cast<uint32_t>(VK_FORMAT_BC7_UNORM_BLOCK) ||
                        vkFormat == static_cast<uint32_t>(VK_FORMAT_BC7_SRGB_BLOCK));

    // Precompute exact per-mip offsets & per-layer slice sizes so worker threads write lock-free!
    out.regions.resize(mipLevels);
    std::vector<size_t> mipLayerBytes(mipLevels, 0u);
    uint64_t cursor = 0u;
    for (uint32_t m = 0; m < mipLevels; ++m) {
        const uint32_t mw = std::max(1u, baseW >> m);
        const uint32_t mh = std::max(1u, baseH >> m);
        const size_t sliceBytes = (isBc5 || isBc7)
            ? bcBlockBytesSize(mw, mh, 16u)
            : (size_t(mw) * size_t(mh) * 4u);
        mipLayerBytes[m] = sliceBytes;
        cursor = alignUp64(cursor, 16u);
        AssetMipRegion reg{};
        reg.offsetInTexBlob = cursor;
        reg.byteSize = static_cast<uint32_t>(sliceBytes * size_t(layerCount));
        reg.width = mw;
        reg.height = mh;
        reg.mipLevel = m;
        reg.baseLayer = 0u;
        reg.layerCount = layerCount;
        out.regions[m] = reg;
        cursor += reg.byteSize;
    }
    out.rawBytes.resize(static_cast<size_t>(alignUp64(cursor, 16u)), 0u);

    // Parallelize per-layer mip generation + BC5/BC7 encoding across hardware cores!
    std::atomic<uint32_t> nextLayer{0u};
    const uint32_t hwThreads = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
    const uint32_t numWorkers = std::min(hwThreads, std::max(1u, layerCount));
    std::vector<double> workerRmseSum(numWorkers, 0.0);
    std::vector<uint64_t> workerSamples(numWorkers, 0u);
    std::vector<std::thread> workers;
    workers.reserve(numWorkers);

    for (uint32_t t = 0; t < numWorkers; ++t) {
        workers.emplace_back([&, t]() {
            std::vector<uint8_t> curMip;
            std::vector<uint8_t> nextMip;
            for (;;) {
                const uint32_t l = nextLayer.fetch_add(1u, std::memory_order_relaxed);
                if (l >= layerCount) break;
                uint32_t mw = baseW;
                uint32_t mh = baseH;
                const uint8_t* srcPtr = layers[l].rgba.data();

                for (uint32_t m = 0; m < mipLevels; ++m) {
                    const size_t sliceBytes = mipLayerBytes[m];
                    uint8_t* dstSlice = out.rawBytes.data() + out.regions[m].offsetInTexBlob + size_t(l) * sliceBytes;
                    if (isBc5) {
                        encodeImageBC5(srcPtr, mw, mh, dstSlice);
                    } else if (isBc7) {
                        encodeImageBC7(srcPtr, mw, mh, dstSlice, tryAllBc7Rotations);
                        // Sample mip 0 RMSE on first few layers for automatic hardware-format self-verification!
                        if (m == 0 && l < 4u && outRmseAccum && outRmseBlockCount && mw >= 64u && mh >= 64u) {
                            const uint32_t bxCount = (mw + 3u) / 4u;
                            const uint32_t byCount = (mh + 3u) / 4u;
                            for (uint32_t by = 0; by < byCount; by += 16u) {
                                for (uint32_t bx = 0; bx < bxCount; bx += 16u) {
                                    uint8_t dec[16][4]{};
                                    if (decodeBC7BlockRef(dstSlice + (size_t(by) * bxCount + bx) * 16u, dec)) {
                                        for (uint32_t py = 0; py < 4u; ++py) {
                                            for (uint32_t px = 0; px < 4u; ++px) {
                                                const uint8_t* orig = srcPtr + (size_t(by * 4u + py) * mw + (bx * 4u + px)) * 4u;
                                                const uint8_t* d = dec[py * 4u + px];
                                                for (int c = 0; c < 4; ++c) {
                                                    const double diff = double(orig[c]) - double(d[c]);
                                                    workerRmseSum[t] += diff * diff;
                                                    ++workerSamples[t];
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    } else {
                        std::memcpy(dstSlice, srcPtr, sliceBytes);
                    }

                    if (m + 1u < mipLevels) {
                        uint32_t nw = 0, nh = 0;
                        generateMipLevelRgba8(srcPtr, mw, mh, mipMode, nextMip, nw, nh);
                        curMip.swap(nextMip);
                        srcPtr = curMip.data();
                        mw = nw;
                        mh = nh;
                    }
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    if (outRmseAccum && outRmseBlockCount) {
        for (uint32_t t = 0; t < numWorkers; ++t) {
            *outRmseAccum += workerRmseSum[t];
            *outRmseBlockCount += workerSamples[t];
        }
    }
    out.desc.rawSize = out.rawBytes.size();
    return out;
}

bool writePackFile(const std::string& path,
                   AssetPackCompression compression,
                   uint64_t sourceFingerprint,
                   const std::vector<AssetMeshEntry>& meshEntries,
                   const std::vector<Vertex>& allVerts,
                   const std::vector<uint32_t>& allIndices,
                   const std::vector<BakedTexturePayload>& bakedTextures,
                   uint64_t& outFileBytes) {
    AssetPackHeader hdr{};
    std::memcpy(hdr.magic, kPackMagic, 8);
    hdr.version = ASSET_PACK_VERSION;
    hdr.compressionMode = static_cast<uint32_t>(compression);
    hdr.sourceFingerprint = sourceFingerprint;
    hdr.meshCount = static_cast<uint32_t>(meshEntries.size());
    hdr.textureCount = static_cast<uint32_t>(bakedTextures.size());
    hdr.totalVertices = static_cast<uint32_t>(allVerts.size());
    hdr.totalIndices = static_cast<uint32_t>(allIndices.size());

    // Flatten mip regions & compute single unified DMA staging buffer offsets (256-byte aligned!)
    std::vector<AssetTextureDesc> texDescs(bakedTextures.size());
    std::vector<AssetMipRegion> allMipRegions;
    uint64_t stagingCursor = 0u;

    hdr.vertexRawSize = uint64_t(allVerts.size()) * sizeof(Vertex);
    hdr.vertexStagingOffset = stagingCursor;
    stagingCursor = alignUp64(stagingCursor + hdr.vertexRawSize, 256u);

    hdr.indexRawSize = uint64_t(allIndices.size()) * sizeof(uint32_t);
    hdr.indexStagingOffset = stagingCursor;
    stagingCursor = alignUp64(stagingCursor + hdr.indexRawSize, 256u);

    for (size_t ti = 0; ti < bakedTextures.size(); ++ti) {
        AssetTextureDesc td = bakedTextures[ti].desc;
        td.firstMipRegion = static_cast<uint32_t>(allMipRegions.size());
        td.mipRegionCount = static_cast<uint32_t>(bakedTextures[ti].regions.size());
        td.stagingOffset = stagingCursor;
        td.rawSize = bakedTextures[ti].rawBytes.size();
        stagingCursor = alignUp64(stagingCursor + td.rawSize, 256u);
        texDescs[ti] = td;
        allMipRegions.insert(allMipRegions.end(),
                             bakedTextures[ti].regions.begin(),
                             bakedTextures[ti].regions.end());
    }
    hdr.totalMipRegions = static_cast<uint32_t>(allMipRegions.size());
    hdr.totalStagingBytes = stagingCursor;

    // Prepare stored payloads (either raw or Parallel-LZ4 chunks)
    std::vector<uint8_t> vertStored, idxStored;
    std::vector<std::vector<uint8_t>> texStored(bakedTextures.size());

    const bool useLz4 = (compression == AssetPackCompression::ParallelLz4);
    if (useLz4) {
        compressParallelLz4(reinterpret_cast<const uint8_t*>(allVerts.data()), static_cast<size_t>(hdr.vertexRawSize), vertStored);
        compressParallelLz4(reinterpret_cast<const uint8_t*>(allIndices.data()), static_cast<size_t>(hdr.indexRawSize), idxStored);
        for (size_t ti = 0; ti < bakedTextures.size(); ++ti) {
            compressParallelLz4(bakedTextures[ti].rawBytes.data(), bakedTextures[ti].rawBytes.size(), texStored[ti]);
        }
    }

    // Compute exact 64-byte aligned file offsets
    uint64_t fileCursor = alignUp64(sizeof(AssetPackHeader), 64u);
    hdr.meshTableOffset = fileCursor;
    fileCursor = alignUp64(fileCursor + uint64_t(meshEntries.size()) * sizeof(AssetMeshEntry), 64u);
    hdr.textureTableOffset = fileCursor;
    fileCursor = alignUp64(fileCursor + uint64_t(texDescs.size()) * sizeof(AssetTextureDesc), 64u);
    hdr.mipRegionTableOffset = fileCursor;
    fileCursor = alignUp64(fileCursor + uint64_t(allMipRegions.size()) * sizeof(AssetMipRegion), 64u);

    hdr.vertexFileOffset = fileCursor;
    hdr.vertexStoredSize = useLz4 ? vertStored.size() : hdr.vertexRawSize;
    fileCursor = alignUp64(fileCursor + hdr.vertexStoredSize, 64u);

    hdr.indexFileOffset = fileCursor;
    hdr.indexStoredSize = useLz4 ? idxStored.size() : hdr.indexRawSize;
    fileCursor = alignUp64(fileCursor + hdr.indexStoredSize, 64u);

    for (size_t ti = 0; ti < texDescs.size(); ++ti) {
        texDescs[ti].fileOffset = fileCursor;
        texDescs[ti].storedSize = useLz4 ? texStored[ti].size() : texDescs[ti].rawSize;
        fileCursor = alignUp64(fileCursor + texDescs[ti].storedSize, 64u);
    }

    HANDLE hFile = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    auto writePadTo = [&](uint64_t targetOffset) -> bool {
        LARGE_INTEGER cur{};
        LARGE_INTEGER zero{};
        if (!SetFilePointerEx(hFile, zero, &cur, FILE_CURRENT)) return false;
        const uint64_t curPos = static_cast<uint64_t>(cur.QuadPart);
        if (targetOffset <= curPos) return true;
        static const uint8_t kZeros[64]{};
        uint64_t rem = targetOffset - curPos;
        while (rem > 0) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(rem, sizeof(kZeros)));
            if (!writeExactHandle(hFile, kZeros, n)) return false;
            rem -= n;
        }
        return true;
    };

    bool ok = true;
    ok = ok && writeExactHandle(hFile, &hdr, sizeof(hdr));
    ok = ok && writePadTo(hdr.meshTableOffset);
    ok = ok && writeExactHandle(hFile, meshEntries.data(), meshEntries.size() * sizeof(AssetMeshEntry));
    ok = ok && writePadTo(hdr.textureTableOffset);
    ok = ok && writeExactHandle(hFile, texDescs.data(), texDescs.size() * sizeof(AssetTextureDesc));
    ok = ok && writePadTo(hdr.mipRegionTableOffset);
    ok = ok && writeExactHandle(hFile, allMipRegions.data(), allMipRegions.size() * sizeof(AssetMipRegion));

    ok = ok && writePadTo(hdr.vertexFileOffset);
    ok = ok && writeExactHandle(hFile, useLz4 ? static_cast<const void*>(vertStored.data()) : static_cast<const void*>(allVerts.data()),
                                static_cast<size_t>(hdr.vertexStoredSize));

    ok = ok && writePadTo(hdr.indexFileOffset);
    ok = ok && writeExactHandle(hFile, useLz4 ? static_cast<const void*>(idxStored.data()) : static_cast<const void*>(allIndices.data()),
                                static_cast<size_t>(hdr.indexStoredSize));

    for (size_t ti = 0; ti < texDescs.size() && ok; ++ti) {
        ok = ok && writePadTo(texDescs[ti].fileOffset);
        ok = ok && writeExactHandle(hFile,
                                    useLz4 ? static_cast<const void*>(texStored[ti].data())
                                           : static_cast<const void*>(bakedTextures[ti].rawBytes.data()),
                                    static_cast<size_t>(texDescs[ti].storedSize));
    }
    ok = ok && writePadTo(fileCursor);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    outFileBytes = fileCursor;
    return ok;
}

bool openPackInternal(const std::string& path, OpenedAssetPack& outPack, uint64_t expectedFingerprint, std::string* outReason) {
    outPack = OpenedAssetPack{};
    HANDLE hFile = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (outReason) *outReason = "pack file not found (" + path + ")";
        return false;
    }

    LARGE_INTEGER fSize{};
    if (!GetFileSizeEx(hFile, &fSize) || static_cast<uint64_t>(fSize.QuadPart) < sizeof(AssetPackHeader)) {
        CloseHandle(hFile);
        if (outReason) *outReason = "pack file too small";
        return false;
    }
    const uint64_t fileBytes = static_cast<uint64_t>(fSize.QuadPart);

    AssetPackHeader hdr{};
    if (!readExactHandle(hFile, 0, &hdr, sizeof(hdr))) {
        CloseHandle(hFile);
        if (outReason) *outReason = "failed to read pack header";
        return false;
    }
    if (std::memcmp(hdr.magic, kPackMagic, 8) != 0 || hdr.version != ASSET_PACK_VERSION) {
        CloseHandle(hFile);
        if (outReason) *outReason = "pack magic/version mismatch";
        return false;
    }
    if (hdr.meshCount != static_cast<uint32_t>(MeshID::Count) || hdr.textureCount != ASSET_TEX_SLOT_COUNT) {
        CloseHandle(hFile);
        if (outReason) *outReason = "pack mesh/texture schema count changed";
        return false;
    }
    if (expectedFingerprint != 0 && hdr.sourceFingerprint != expectedFingerprint) {
        CloseHandle(hFile);
        if (outReason) *outReason = "source assets changed since pack was baked";
        return false;
    }

    outPack.filePath = path;
    outPack.header = hdr;
    outPack.fileSizeBytes = fileBytes;
    outPack.meshes.resize(hdr.meshCount);
    outPack.textures.resize(hdr.textureCount);
    outPack.mipRegions.resize(hdr.totalMipRegions);

    bool ok = readExactHandle(hFile, hdr.meshTableOffset, outPack.meshes.data(), outPack.meshes.size() * sizeof(AssetMeshEntry))
           && readExactHandle(hFile, hdr.textureTableOffset, outPack.textures.data(), outPack.textures.size() * sizeof(AssetTextureDesc))
           && readExactHandle(hFile, hdr.mipRegionTableOffset, outPack.mipRegions.data(), outPack.mipRegions.size() * sizeof(AssetMipRegion));
    CloseHandle(hFile);
    if (!ok && outReason) *outReason = "failed reading pack offset tables";
    return ok;
}

} // namespace

std::string AssetPack::defaultPackPath() {
    return (findAssetsRootDir() / "gtip_assets.gtippack").string();
}

uint64_t AssetPack::computeSourceFingerprint() {
    uint64_t h = 14695981039346656037ULL;
    h = fnv1aHashU64(h, kProceduralSchemaVersion);
    h = fnv1aHashU64(h, static_cast<uint64_t>(MeshID::Count));
    h = fnv1aHashU64(h, sizeof(Vertex));

    const std::filesystem::path assetsRoot = findAssetsRootDir();
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    std::error_code ec;
    for (const char* sub : {"vehicles", "models"}) {
        const std::filesystem::path dir = assetsRoot / sub;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".glb" || ext == ".cfg") {
                std::string rel = std::string(sub) + "/" + entry.path().filename().string();
                files.emplace_back(std::move(rel), entry.path());
            }
        }
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& kv : files) {
        const uint64_t sz = std::filesystem::file_size(kv.second, ec);
        const auto mtime = std::filesystem::last_write_time(kv.second, ec).time_since_epoch().count();
        h = fnv1aHashBytes(h, kv.first.data(), kv.first.size());
        h = fnv1aHashU64(h, sz);
        h = fnv1aHashU64(h, static_cast<uint64_t>(mtime));
    }
    return h;
}

bool AssetPack::tryOpenValidPack(OpenedAssetPack& outPack, std::string* outReason) {
    const std::string path = defaultPackPath();
    const uint64_t fp = computeSourceFingerprint();
    return openPackInternal(path, outPack, fp, outReason);
}

bool AssetPack::streamIntoStagingBuffer(const OpenedAssetPack& pack,
                                        uint8_t* stagingMappedPtr,
                                        size_t stagingCapacityBytes,
                                        double* outReadMs,
                                        double* outDecompressMs) {
    if (!stagingMappedPtr || stagingCapacityBytes < pack.header.totalStagingBytes) return false;
    using Clock = std::chrono::steady_clock;
    auto ms = [](Clock::time_point a, Clock::time_point b) -> double {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };

    HANDLE hFile = CreateFileA(pack.filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    const bool useLz4 = (pack.header.compressionMode == static_cast<uint32_t>(AssetPackCompression::ParallelLz4));
    double readMs = 0.0;
    double decompMs = 0.0;

    if (!useLz4) {
        // Direct 0-copy sequential Win32 ReadFile straight into mapped Vulkan DMA staging buffer!
        const auto t0 = Clock::now();
        bool ok = readExactHandle(hFile, pack.header.vertexFileOffset,
                                  stagingMappedPtr + pack.header.vertexStagingOffset,
                                  static_cast<size_t>(pack.header.vertexRawSize));
        ok = ok && readExactHandle(hFile, pack.header.indexFileOffset,
                                   stagingMappedPtr + pack.header.indexStagingOffset,
                                   static_cast<size_t>(pack.header.indexRawSize));
        for (const auto& td : pack.textures) {
            if (!ok) break;
            ok = readExactHandle(hFile, td.fileOffset,
                                 stagingMappedPtr + td.stagingOffset,
                                 static_cast<size_t>(td.rawSize));
        }
        readMs = ms(t0, Clock::now());
        CloseHandle(hFile);
        if (outReadMs) *outReadMs = readMs;
        if (outDecompressMs) *outDecompressMs = 0.0;
        return ok;
    }

    // Parallel-LZ4: 1 single contiguous uninitialized ReadFile for ALL compressed blobs,
    // then multi-core L2-cached LZ4 decompression straight into stagingMappedPtr!
    const uint64_t rangeStart = pack.header.vertexFileOffset;
    uint64_t rangeEnd = pack.header.indexFileOffset + pack.header.indexStoredSize;
    for (const auto& td : pack.textures) {
        rangeEnd = std::max(rangeEnd, td.fileOffset + td.storedSize);
    }
    const size_t totalCompSpan = static_cast<size_t>(rangeEnd - rangeStart);
    auto compBuf = std::make_unique_for_overwrite<uint8_t[]>(totalCompSpan);

    const auto tRead0 = Clock::now();
    const bool okRead = readExactHandle(hFile, rangeStart, compBuf.get(), totalCompSpan);
    CloseHandle(hFile);
    const auto tRead1 = Clock::now();
    readMs = ms(tRead0, tRead1);
    if (!okRead) return false;

    // Collect every compressed chunk across ALL blobs (VB, IB, all 7 textures) into 1 unified parallel job list!
    struct GlobalChunkJob {
        const uint8_t* src = nullptr;
        uint32_t compSize = 0;
        uint32_t rawSize = 0;
        uint32_t flags = 0;
        uint8_t* dst = nullptr;
    };
    std::vector<GlobalChunkJob> jobs;
    jobs.reserve(256);

    auto enqueueBlob = [&](uint64_t fileOff, uint64_t storedSz, uint64_t rawSz, uint64_t stagingOff) -> bool {
        if (rawSz == 0) return true;
        if (stagingOff + rawSz > stagingCapacityBytes || fileOff < rangeStart || (fileOff + storedSz) > rangeEnd) return false;
        const uint8_t* blob = compBuf.get() + (fileOff - rangeStart);
        if (storedSz < 8u) return false;
        uint32_t chunkCount = 0;
        std::memcpy(&chunkCount, blob, 4);
        if (chunkCount == 0 || (8u + size_t(chunkCount) * sizeof(Lz4ChunkEntry)) > storedSz) return false;
        const auto* table = reinterpret_cast<const Lz4ChunkEntry*>(blob + 8u);
        size_t dstOff = 0u;
        for (uint32_t ci = 0; ci < chunkCount; ++ci) {
            if (size_t(table[ci].compOffset) + size_t(table[ci].compSize) > storedSz) return false;
            jobs.push_back(GlobalChunkJob{
                blob + table[ci].compOffset,
                table[ci].compSize,
                table[ci].rawSize,
                table[ci].flags,
                stagingMappedPtr + stagingOff + dstOff
            });
            dstOff += table[ci].rawSize;
        }
        return dstOff == rawSz;
    };

    bool ok = enqueueBlob(pack.header.vertexFileOffset, pack.header.vertexStoredSize,
                          pack.header.vertexRawSize, pack.header.vertexStagingOffset)
           && enqueueBlob(pack.header.indexFileOffset, pack.header.indexStoredSize,
                          pack.header.indexRawSize, pack.header.indexStagingOffset);
    for (const auto& td : pack.textures) {
        if (!ok) break;
        ok = enqueueBlob(td.fileOffset, td.storedSize, td.rawSize, td.stagingOffset);
    }
    if (!ok) return false;

    std::atomic<size_t> nextJob{0u};
    std::atomic<bool> allOk{true};
    const uint32_t hwThreads = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
    const uint32_t numWorkers = static_cast<uint32_t>(std::min<size_t>(hwThreads, std::max<size_t>(1u, jobs.size())));
    std::vector<std::thread> workers;
    workers.reserve(numWorkers);
    for (uint32_t t = 0; t < numWorkers; ++t) {
        workers.emplace_back([&]() {
            std::vector<uint8_t> localBuf;
            for (;;) {
                const size_t ji = nextJob.fetch_add(1u, std::memory_order_relaxed);
                if (ji >= jobs.size()) break;
                const auto& j = jobs[ji];
                if (j.flags & 1u) {
                    if (j.compSize != j.rawSize) { allOk.store(false, std::memory_order_relaxed); break; }
                    std::memcpy(j.dst, j.src, j.rawSize);
                } else {
                    if (localBuf.size() < j.rawSize) localBuf.resize(j.rawSize);
                    if (!lz4DecompressBlock(j.src, j.compSize, localBuf.data(), j.rawSize)) {
                        allOk.store(false, std::memory_order_relaxed);
                        break;
                    }
                    std::memcpy(j.dst, localBuf.data(), j.rawSize);
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    decompMs = ms(tRead1, Clock::now());
    if (outReadMs) *outReadMs = readMs;
    if (outDecompressMs) *outDecompressMs = decompMs;
    return allOk.load(std::memory_order_relaxed);
}

bool AssetPack::bakeAllAssets(bool forceRebuild,
                              AssetPackCompressPolicy policy,
                              AssetPackBakeStats* outStats,
                              std::vector<std::string>* outLogs) {
    using Clock = std::chrono::steady_clock;
    auto ms = [](Clock::time_point a, Clock::time_point b) -> double {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    const auto tBakeStart = Clock::now();
    const std::string packPath = defaultPackPath();
    const uint64_t fp = computeSourceFingerprint();

    if (!forceRebuild) {
        OpenedAssetPack existing{};
        std::string reason;
        if (openPackInternal(packPath, existing, fp, &reason)) {
            const bool policyMatches =
                (policy == AssetPackCompressPolicy::Auto) ||
                (policy == AssetPackCompressPolicy::Lz4  && existing.header.compressionMode == static_cast<uint32_t>(AssetPackCompression::ParallelLz4)) ||
                (policy == AssetPackCompressPolicy::None && existing.header.compressionMode == static_cast<uint32_t>(AssetPackCompression::None));
            if (policyMatches) {
                if (outStats) {
                    outStats->skippedUpToDate = true;
                    outStats->outputPath = packPath;
                    outStats->chosenCompression = static_cast<AssetPackCompression>(existing.header.compressionMode);
                    outStats->totalBakeMs = ms(tBakeStart, Clock::now());
                }
                if (outLogs) {
                    outLogs->push_back("AssetPack: up-to-date (" + packPath + ", " +
                                       std::to_string(existing.fileSizeBytes / (1024u * 1024u)) + " MB, " +
                                       (existing.header.compressionMode == 1u ? "Parallel-LZ4" : "Uncompressed") + ").");
                }
                return true;
            }
        }
    }

    // 1. Generate all procedural meshes & apply all 64 GLB overrides + generate procedural textures!
    const auto tLoad0 = Clock::now();
    auto meshes = MeshGenerator::generateAllMeshes();
    std::vector<std::string> glbLogs;
    GlbLoader::applyVehicleOverrides(meshes, &glbLogs);
    auto texSet = TextureGenerator::generateAll();
    const double srcLoadMs = ms(tLoad0, Clock::now());

    // 2. Pack contiguous Vertex (80B) & Index (uint32) buffers + fixed-offset AssetMeshEntry table!
    std::vector<Vertex> allVerts;
    std::vector<uint32_t> allIndices;
    const size_t meshCount = static_cast<size_t>(MeshID::Count);
    std::vector<AssetMeshEntry> meshEntries(meshCount);
    for (size_t i = 0; i < meshCount; ++i) {
        AssetMeshEntry e{};
        e.meshId = static_cast<uint32_t>(i);
        e.vertexOffset = static_cast<int32_t>(allVerts.size());
        e.firstIndex = static_cast<uint32_t>(allIndices.size());
        e.vertexCount = static_cast<uint32_t>(meshes[i].vertices.size());
        e.indexCount = static_cast<uint32_t>(meshes[i].indices.size());

        Vec3 center{0.0f, 0.0f, 0.0f};
        float radius = 0.25f;
        if (!meshes[i].vertices.empty()) {
            Vec3 mn{ 1e30f,  1e30f,  1e30f};
            Vec3 mx{-1e30f, -1e30f, -1e30f};
            for (const auto& v : meshes[i].vertices) {
                mn.x = std::min(mn.x, v.pos.x); mn.y = std::min(mn.y, v.pos.y); mn.z = std::min(mn.z, v.pos.z);
                mx.x = std::max(mx.x, v.pos.x); mx.y = std::max(mx.y, v.pos.y); mx.z = std::max(mx.z, v.pos.z);
            }
            center = (mn + mx) * 0.5f;
            float rSq = 0.0f;
            for (const auto& v : meshes[i].vertices) {
                rSq = std::max(rSq, (v.pos - center).lengthSq());
            }
            radius = std::max(0.25f, std::sqrt(rSq));
        }
        e.boundsCenter[0] = center.x;
        e.boundsCenter[1] = center.y;
        e.boundsCenter[2] = center.z;
        e.boundsRadius = radius;

        const auto& ov = GlbLoader::getVehicleOverride(static_cast<MeshID>(i));
        e.albedoTextureLayer = ov.albedoTextureLayer;
        e.flags = (ov.loaded ? 1u : 0u)
                | (ov.hasIntegratedWheels ? 2u : 0u)
                | (ov.useFleetTint ? 4u : 0u)
                | (ov.isFurry ? 8u : 0u);
        e.furStrength = ov.furStrength;
        e.scaleApplied = ov.scaleApplied;
        e.yawDegApplied = ov.yawDegApplied;
        meshEntries[i] = e;

        allVerts.insert(allVerts.end(), meshes[i].vertices.begin(), meshes[i].vertices.end());
        allIndices.insert(allIndices.end(), meshes[i].indices.begin(), meshes[i].indices.end());
    }

    // 3. Pre-generate mipmaps & compress ALL texture arrays into optimal hardware BC5 / BC7 formats!
    const auto tBc0 = Clock::now();
    double rmseSqSum = 0.0;
    uint64_t rmseSamples = 0u;

    std::vector<BakedTexturePayload> bakedTextures;
    bakedTextures.reserve(ASSET_TEX_SLOT_COUNT);

    // Slot 0: Procedural Albedo Array -> BC7_SRGB (4x smaller, crisp architectural detail)
    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_PROC_ALBEDO, texSet.albedoLayers.data(), static_cast<uint32_t>(texSet.albedoLayers.size()),
        static_cast<uint32_t>(VK_FORMAT_BC7_SRGB_BLOCK), 1u, 0u, MipFilterMode::SRGB, true, false,
        &rmseSqSum, &rmseSamples));

    // Slot 1: Procedural Normal Array -> BC5_UNORM (gold-standard 2-channel 8-bit RG tangent normals!)
    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_PROC_NORMAL, texSet.normalLayers.data(), static_cast<uint32_t>(texSet.normalLayers.size()),
        static_cast<uint32_t>(VK_FORMAT_BC5_UNORM_BLOCK), 1u, 0u, MipFilterMode::NormalXYZ, true, false,
        nullptr, nullptr));

    // Slot 2: Procedural ORM Array -> BC7_UNORM (4-channel AO + Rough + Metal + WindowMask; rotate channels for crisp masks!)
    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_PROC_ORM, texSet.ormLayers.data(), static_cast<uint32_t>(texSet.ormLayers.size()),
        static_cast<uint32_t>(VK_FORMAT_BC7_UNORM_BLOCK), 1u, 0u, MipFilterMode::Linear, true, true,
        &rmseSqSum, &rmseSamples));

    // Slot 3: Interior Cubemap Array -> BC7_SRGB (4-channel sRGB rooms + emissive light mask in A)
    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_INTERIOR_CUBE, texSet.interiorCubeArrayFaces.data(), static_cast<uint32_t>(texSet.interiorCubeArrayFaces.size()),
        static_cast<uint32_t>(VK_FORMAT_BC7_SRGB_BLOCK), 2u, 1u, MipFilterMode::SRGB, true, false,
        &rmseSqSum, &rmseSamples));

    // Slot 4: Blue Noise 128x128 -> Lossless RGBA8_UNORM (never lossy-compress dithering blue noise!)
    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_BLUE_NOISE, &texSet.blueNoise, 1u,
        static_cast<uint32_t>(VK_FORMAT_R8G8B8A8_UNORM), 0u, 0u, MipFilterMode::Linear, false, false,
        nullptr, nullptr));

    // Slots 5 & 6: GLB Asset Full-PBR 2DArrays -> BC7_UNORM (4x smaller VRAM, 11 pre-baked mips, ZERO runtime blit!)
    const auto& glbAlb = GlbLoader::getAssetAlbedoLayers();
    const auto& glbNrm = GlbLoader::getAssetNormalLayers();
    ProceduralTexture fallbackAlb{}, fallbackNrm{};
    fallbackAlb.width = 4; fallbackAlb.height = 4; fallbackAlb.rgba.assign(64, 255);
    for (size_t i = 0; i < 64; i += 4) fallbackAlb.rgba[i + 3] = 115;
    fallbackNrm.width = 4; fallbackNrm.height = 4; fallbackNrm.rgba.assign(64, 255);
    for (size_t i = 0; i < 64; i += 4) { fallbackNrm.rgba[i + 0] = 128; fallbackNrm.rgba[i + 1] = 128; fallbackNrm.rgba[i + 2] = 0; }

    const ProceduralTexture* glbAlbPtr = glbAlb.empty() ? &fallbackAlb : glbAlb.data();
    const uint32_t glbAlbCnt = glbAlb.empty() ? 1u : static_cast<uint32_t>(glbAlb.size());
    const ProceduralTexture* glbNrmPtr = (glbNrm.size() == glbAlb.size() && !glbNrm.empty()) ? glbNrm.data() : &fallbackNrm;
    const uint32_t glbNrmCnt = (glbNrm.size() == glbAlb.size() && !glbNrm.empty()) ? static_cast<uint32_t>(glbNrm.size()) : 1u;

    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_GLB_ALBEDO, glbAlbPtr, glbAlbCnt,
        static_cast<uint32_t>(VK_FORMAT_BC7_UNORM_BLOCK), 1u, 0u, MipFilterMode::SRGB, true, false,
        &rmseSqSum, &rmseSamples));
    bakedTextures.push_back(bakeTextureArrayPayload(
        ASSET_TEX_GLB_NORMAL, glbNrmPtr, glbNrmCnt,
        static_cast<uint32_t>(VK_FORMAT_BC7_UNORM_BLOCK), 1u, 0u, MipFilterMode::NormalRG, true, true,
        &rmseSqSum, &rmseSamples));

    const double bcEncodeMs = ms(tBc0, Clock::now());
    const double avgBc7Rmse = (rmseSamples > 0) ? std::sqrt(rmseSqSum / double(rmseSamples)) : 0.0;

    // 4. Write & empirically benchmark Uncompressed vs Parallel-LZ4!
    uint64_t uncompBytes = 0, lz4Bytes = 0;
    double uncompLoadMs = 0.0, lz4LoadMs = 0.0;
    AssetPackCompression chosen = AssetPackCompression::None;

    if (policy == AssetPackCompressPolicy::None) {
        if (!writePackFile(packPath, AssetPackCompression::None, fp, meshEntries, allVerts, allIndices, bakedTextures, uncompBytes)) {
            return false;
        }
        chosen = AssetPackCompression::None;
    } else if (policy == AssetPackCompressPolicy::Lz4) {
        if (!writePackFile(packPath, AssetPackCompression::ParallelLz4, fp, meshEntries, allVerts, allIndices, bakedTextures, lz4Bytes)) {
            return false;
        }
        chosen = AssetPackCompression::ParallelLz4;
    } else {
        // Empirical head-to-head benchmark on THIS exact SSD + CPU!
        const std::string tmpRaw = packPath + ".raw.tmp";
        const std::string tmpLz4 = packPath + ".lz4.tmp";
        if (!writePackFile(tmpRaw, AssetPackCompression::None, fp, meshEntries, allVerts, allIndices, bakedTextures, uncompBytes)) {
            return false;
        }
        if (!writePackFile(tmpLz4, AssetPackCompression::ParallelLz4, fp, meshEntries, allVerts, allIndices, bakedTextures, lz4Bytes)) {
            std::error_code ec; std::filesystem::remove(tmpRaw, ec);
            return false;
        }

        OpenedAssetPack pRaw{}, pLz4{};
        if (!openPackInternal(tmpRaw, pRaw, fp, nullptr) || !openPackInternal(tmpLz4, pLz4, fp, nullptr)) {
            return false;
        }
        std::vector<uint8_t> benchStaging(static_cast<size_t>(pRaw.header.totalStagingBytes));

        auto benchPack = [&](const OpenedAssetPack& p) -> double {
            double best3[3] = {0, 0, 0};
            for (int r = 0; r < 3; ++r) {
                const auto t0 = Clock::now();
                if (!streamIntoStagingBuffer(p, benchStaging.data(), benchStaging.size())) return 1e9;
                best3[r] = ms(t0, Clock::now());
            }
            std::sort(best3, best3 + 3);
            return best3[1]; // Median of 3 runs
        };

        uncompLoadMs = benchPack(pRaw);
        lz4LoadMs    = benchPack(pLz4);

        // Choose LZ4 ONLY if read + parallel decompression is empirically faster than uncompressed read!
        const bool lz4Faster = (lz4LoadMs < uncompLoadMs);
        chosen = lz4Faster ? AssetPackCompression::ParallelLz4 : AssetPackCompression::None;
        std::error_code ec;
        std::filesystem::remove(packPath, ec);
        std::filesystem::rename(lz4Faster ? tmpLz4 : tmpRaw, packPath, ec);
        std::filesystem::remove(lz4Faster ? tmpRaw : tmpLz4, ec);
    }

    const double totalBakeMs = ms(tBakeStart, Clock::now());
    if (outStats) {
        outStats->skippedUpToDate = false;
        outStats->outputPath = packPath;
        outStats->uncompressedFileBytes = uncompBytes;
        outStats->lz4FileBytes = lz4Bytes;
        outStats->uncompressedLoadMs = uncompLoadMs;
        outStats->lz4LoadMs = lz4LoadMs;
        outStats->chosenCompression = chosen;
        outStats->totalBakeMs = totalBakeMs;
        outStats->avgBc7Rmse = avgBc7Rmse;
    }
    if (outLogs) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "AssetPack baked -> %s | SourceLoad=%.1fms | Mip+BC5/BC7=%.1fms (avgBC7_RMSE=%.2f/255) | Uncomp=%.1fMB (%.1fms) vs LZ4=%.1fMB (%.1fms) -> Chosen=%s | Total=%.1fms",
                      packPath.c_str(), srcLoadMs, bcEncodeMs, avgBc7Rmse,
                      double(uncompBytes) / (1024.0 * 1024.0), uncompLoadMs,
                      double(lz4Bytes) / (1024.0 * 1024.0), lz4LoadMs,
                      (chosen == AssetPackCompression::ParallelLz4) ? "Parallel-LZ4" : "Uncompressed",
                      totalBakeMs);
        outLogs->push_back(buf);
    }
    return true;
}

} // namespace gtip
