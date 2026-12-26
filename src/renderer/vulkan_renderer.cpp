// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif

#include <windows.h>
#include <vulkan/vulkan.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4005)
#endif
#include "renderer/vulkan_renderer.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include "renderer/gpu_types.h"
#include "world/mesh_generator.h"
#include "world/glb_loader.h"
#include "world/texture_generator.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace gtip {

namespace {

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
constexpr uint32_t CSM_RESOLUTION = 4096;
constexpr uint32_t ENV_PROBE_RESOLUTION = 512;
constexpr uint32_t ENV_PROBE_MIP_LEVELS = 6; // 512, 256, 128, 64, 32, 16
constexpr uint32_t MAX_PARTICLES = 4096;
constexpr uint32_t MAX_HUD_VERTICES = 262144;
constexpr uint32_t BLOOM_MIP_COUNT = 4;

struct HudVertex {
    Vec2 posNDC;
    Vec4 color;
};

static_assert(sizeof(Vertex) == 80, "gtip::Vertex must be 80 bytes");
static_assert(sizeof(GpuInstanceData) == 176, "gtip::GpuInstanceData must be 176 bytes");
static_assert(sizeof(ParticleVertex) == 48, "gtip::ParticleVertex must be 48 bytes");
static_assert(sizeof(HudVertex) == 24, "HudVertex must be 24 bytes");
static_assert(sizeof(PushDraw) == 16, "PushDraw must be 16 bytes");

void logMsg(const std::string& msg) {
    std::string line = "[GTIP][Vulkan] " + msg + "\n";
    OutputDebugStringA(line.c_str());
    std::ofstream ofs("gtip_runtime.log", std::ios::app);
    if (ofs.is_open()) {
        ofs << line;
    }
}

const char* vkResultStr(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    default: return "VK_ERROR_UNKNOWN";
    }
}

bool vkCheck(VkResult res, const char* context) {
    if (res != VK_SUCCESS) {
        logMsg(std::string("ERROR: ") + context + " failed with " + vkResultStr(res) +
               " (" + std::to_string(static_cast<int>(res)) + ")");
        return false;
    }
    return true;
}

uint32_t divUp(uint32_t n, uint32_t d) {
    return (n + d - 1u) / std::max(d, 1u);
}

uint32_t calcMipLevels(uint32_t w, uint32_t h) {
    const uint32_t maxDim = std::max(1u, std::max(w, h));
    return static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(maxDim)))) + 1u;
}

std::string formatCash(int amount) {
    const bool neg = amount < 0;
    const uint64_t absVal = neg ? static_cast<uint64_t>(-static_cast<int64_t>(amount))
                                : static_cast<uint64_t>(amount);
    const std::string digits = std::to_string(absVal);
    std::string out;
    out.reserve(digits.size() + digits.size() / 3 + 2);
    if (neg) out.push_back('-');
    out.push_back('$');
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0 && ((n - i) % 3 == 0)) out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

std::string getExecutableDir() {
    char buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    std::string p(buf, len);
    size_t pos = p.find_last_of("\\/");
    return (pos == std::string::npos) ? "." : p.substr(0, pos);
}

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& outBytes) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const std::streamsize size = ifs.tellg();
    if (size <= 0) return false;
    outBytes.resize(static_cast<size_t>(size));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(outBytes.data()), size));
}

bool loadShaderBytes(const std::string& shaderName, std::vector<uint8_t>& outBytes, std::string& outPath) {
    const std::string spvFile = shaderName + ".spv";
    const std::string exeDir = getExecutableDir();
    const std::array<std::string, 8> candidates = {
        "build/shaders/" + spvFile,
        "shaders/" + spvFile,
        "../../../build/shaders/" + spvFile,
        "../../shaders/" + spvFile,
        exeDir + "/../../shaders/" + spvFile,
        exeDir + "/../../../build/shaders/" + spvFile,
        exeDir + "/shaders/" + spvFile,
        exeDir + "/../shaders/" + spvFile
    };
    for (const auto& path : candidates) {
        if (readBinaryFile(path, outBytes)) {
            outPath = path;
            return true;
        }
    }
    logMsg("ERROR: Could not find compiled SPIR-V shader: " + spvFile);
    return false;
}

// Parse SPIR-V OpExecutionMode LocalSize (opcode 16, mode 17) so compute dispatches always match shader local_size.
void extractSpirvLocalSize(const std::vector<uint8_t>& bytes, uint32_t& outX, uint32_t& outY, uint32_t& outZ) {
    outX = 8; outY = 8; outZ = 1;
    if (bytes.size() < 20 || (bytes.size() % 4) != 0) return;
    const uint32_t* words = reinterpret_cast<const uint32_t*>(bytes.data());
    const size_t count = bytes.size() / 4;
    if (words[0] != 0x07230203u) return;

    size_t i = 5;
    while (i < count) {
        const uint32_t wordCount = words[i] >> 16;
        const uint32_t opcode = words[i] & 0xFFFFu;
        if (wordCount == 0 || i + wordCount > count) break;
        // OpExecutionMode = 16, ExecutionMode LocalSize = 17
        if (opcode == 16u && wordCount >= 6u && words[i + 2] == 17u) {
            outX = std::max(1u, words[i + 3]);
            outY = std::max(1u, words[i + 4]);
            outZ = std::max(1u, words[i + 5]);
            return;
        }
        i += wordCount;
    }
}

// ============================================================================
// Crisp 5x7 Procedural Bitmap Font for Vector + Pixel HUD
// ============================================================================
const uint8_t* getGlyph5x7(char c) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    // Each glyph is 7 rows; lower 5 bits represent columns left (bit 4) to right (bit 0).
    static constexpr uint8_t kSpace[7] = {0, 0, 0, 0, 0, 0, 0};
    static constexpr uint8_t kDigits[10][7] = {
        {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, // 0
        {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 1
        {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}, // 2
        {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}, // 3
        {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, // 4
        {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, // 5
        {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, // 6
        {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, // 7
        {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, // 8
        {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}  // 9
    };
    static constexpr uint8_t kLetters[26][7] = {
        {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // A
        {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, // B
        {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, // C
        {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}, // D
        {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // E
        {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, // F
        {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, // G
        {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // H
        {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, // I
        {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}, // J
        {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, // K
        {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, // L
        {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, // M
        {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}, // N
        {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // O
        {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, // P
        {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, // Q
        {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, // R
        {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, // S
        {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // T
        {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // U
        {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, // V
        {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, // W
        {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, // X
        {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, // Y
        {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}  // Z
    };
    static constexpr uint8_t kColon[7]   = {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00};
    static constexpr uint8_t kDot[7]     = {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C};
    static constexpr uint8_t kComma[7]   = {0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08};
    static constexpr uint8_t kSlash[7]   = {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10};
    static constexpr uint8_t kDash[7]    = {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
    static constexpr uint8_t kPlus[7]    = {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
    static constexpr uint8_t kPipe[7]    = {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
    static constexpr uint8_t kLBrack[7]  = {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E};
    static constexpr uint8_t kRBrack[7]  = {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E};
    static constexpr uint8_t kLParen[7]  = {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02};
    static constexpr uint8_t kRParen[7]  = {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08};
    static constexpr uint8_t kExclam[7]  = {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04};
    static constexpr uint8_t kPercent[7] = {0x19, 0x19, 0x02, 0x04, 0x08, 0x13, 0x13};
    static constexpr uint8_t kDollar[7]  = {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04};
    static constexpr uint8_t kUnder[7]   = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F};
    static constexpr uint8_t kGreater[7] = {0x10, 0x08, 0x04, 0x02, 0x04, 0x08, 0x10};
    static constexpr uint8_t kLess[7]    = {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02};

    if (c >= '0' && c <= '9') return kDigits[c - '0'];
    if (c >= 'A' && c <= 'Z') return kLetters[c - 'A'];
    switch (c) {
    case ':': return kColon;
    case '.': return kDot;
    case ',': return kComma;
    case '/': return kSlash;
    case '-': return kDash;
    case '+': return kPlus;
    case '|': return kPipe;
    case '[': return kLBrack;
    case ']': return kRBrack;
    case '(': return kLParen;
    case ')': return kRParen;
    case '!': return kExclam;
    case '%': return kPercent;
    case '$': return kDollar;
    case '_': return kUnder;
    case '>': return kGreater;
    case '<': return kLess;
    default:  return kSpace;
    }
}

struct HudBuilder {
    std::vector<HudVertex>& verts;
    float screenW = 1600.0f;
    float screenH = 900.0f;

    Vec2 toNDC(float px, float py) const {
        return { (px / screenW) * 2.0f - 1.0f, (py / screenH) * 2.0f - 1.0f };
    }

    void pushTri(Vec2 p0, Vec2 p1, Vec2 p2, const Vec4& col) {
        if (verts.size() + 3 > MAX_HUD_VERTICES) return;
        verts.push_back({toNDC(p0.x, p0.y), col});
        verts.push_back({toNDC(p1.x, p1.y), col});
        verts.push_back({toNDC(p2.x, p2.y), col});
    }

    void addRect(float x, float y, float w, float h, const Vec4& col) {
        Vec2 a{x, y}, b{x + w, y}, c{x + w, y + h}, d{x, y + h};
        pushTri(a, b, c, col);
        pushTri(a, c, d, col);
    }

    void addRectOutline(float x, float y, float w, float h, float t, const Vec4& col) {
        addRect(x, y, w, t, col);
        addRect(x, y + h - t, w, t, col);
        addRect(x, y + t, t, std::max(0.0f, h - 2.0f * t), col);
        addRect(x + w - t, y + t, t, std::max(0.0f, h - 2.0f * t), col);
    }

    void addLine(Vec2 a, Vec2 b, float thickness, const Vec4& col) {
        Vec2 d = b - a;
        float len = d.length();
        if (len < 1e-4f) return;
        Vec2 n{-d.y / len * (thickness * 0.5f), d.x / len * (thickness * 0.5f)};
        pushTri(a - n, b - n, b + n, col);
        pushTri(a - n, b + n, a + n, col);
    }

    void addCircle(float cx, float cy, float r, int segs, const Vec4& col) {
        Vec2 c{cx, cy};
        for (int i = 0; i < segs; ++i) {
            float a0 = (float(i) / float(segs)) * TWO_PI;
            float a1 = (float(i + 1) / float(segs)) * TWO_PI;
            Vec2 p0{cx + std::cos(a0) * r, cy + std::sin(a0) * r};
            Vec2 p1{cx + std::cos(a1) * r, cy + std::sin(a1) * r};
            pushTri(c, p0, p1, col);
        }
    }

    void addRing(float cx, float cy, float rIn, float rOut, int segs, const Vec4& col) {
        for (int i = 0; i < segs; ++i) {
            float a0 = (float(i) / float(segs)) * TWO_PI;
            float a1 = (float(i + 1) / float(segs)) * TWO_PI;
            Vec2 i0{cx + std::cos(a0) * rIn,  cy + std::sin(a0) * rIn};
            Vec2 o0{cx + std::cos(a0) * rOut, cy + std::sin(a0) * rOut};
            Vec2 i1{cx + std::cos(a1) * rIn,  cy + std::sin(a1) * rIn};
            Vec2 o1{cx + std::cos(a1) * rOut, cy + std::sin(a1) * rOut};
            pushTri(i0, o0, o1, col);
            pushTri(i0, o1, i1, col);
        }
    }

    void addStar(float cx, float cy, float rOut, float rIn, const Vec4& col) {
        Vec2 c{cx, cy};
        Vec2 pts[10];
        for (int i = 0; i < 10; ++i) {
            float ang = -HALF_PI + float(i) * (PI / 5.0f);
            float r = (i % 2 == 0) ? rOut : rIn;
            pts[i] = {cx + std::cos(ang) * r, cy + std::sin(ang) * r};
        }
        for (int i = 0; i < 10; ++i) {
            pushTri(c, pts[i], pts[(i + 1) % 10], col);
        }
    }

    void addDiamond(float cx, float cy, float r, const Vec4& col) {
        Vec2 top{cx, cy - r};
        Vec2 right{cx + r, cy};
        Vec2 bot{cx, cy + r};
        Vec2 left{cx - r, cy};
        pushTri(top, right, bot, col);
        pushTri(top, bot, left, col);
    }

    float measureText(const std::string& s, float scale) const {
        return static_cast<float>(s.size()) * 6.0f * scale;
    }

    void addText(float x, float y, float scale, const std::string& s, const Vec4& col, bool shadow = true) {
        if (shadow) {
            Vec4 sh{0.0f, 0.0f, 0.0f, col.w * 0.78f};
            addTextRaw(x + scale * 0.75f, y + scale * 0.75f, scale, s, sh);
        }
        addTextRaw(x, y, scale, s, col);
    }

    void addTextRaw(float x, float y, float scale, const std::string& s, const Vec4& col) {
        float cursorX = x;
        for (char ch : s) {
            const uint8_t* rows = getGlyph5x7(ch);
            for (int row = 0; row < 7; ++row) {
                uint8_t bits = rows[row];
                if (bits == 0) continue;
                for (int colIdx = 0; colIdx < 5; ++colIdx) {
                    if (bits & (1u << (4 - colIdx))) {
                        addRect(cursorX + float(colIdx) * scale, y + float(row) * scale, scale, scale, col);
                    }
                }
            }
            cursorX += 6.0f * scale;
        }
    }
};

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
};

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t layers = 1;
    uint32_t mipLevels = 1;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

struct MeshSlice {
    int32_t vertexOffset = 0;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
};

struct ComputePipelineObj {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    uint32_t localSizeX = 8;
    uint32_t localSizeY = 8;
    uint32_t localSizeZ = 1;
};

struct FrameData {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    VkSemaphore renderFinished = VK_NULL_HANDLE;
    VkFence inFlightFence = VK_NULL_HANDLE;

    GpuBuffer sceneUBO;
    GpuBuffer cascadeUBO;
    GpuBuffer instanceSSBO;
    GpuBuffer lightSSBO;
    GpuBuffer terrainNodeSSBO;
    GpuBuffer decalSSBO;
    GpuBuffer rvtFeedbackSSBO;
    GpuBuffer rvtBakeJobsSSBO;
    GpuBuffer rvtPageTableStaging;
    GpuBuffer oceanInteractorSSBO;
    GpuBuffer particleVB;
    GpuBuffer hudVB;

    VkDescriptorSet set0 = VK_NULL_HANDLE;
};

} // namespace

// ============================================================================
// VulkanRenderer::Impl
// ============================================================================
struct VulkanRenderer::Impl {
    HWND hwnd = nullptr;
    uint32_t width = 1600;
    uint32_t height = 900;
    bool headless = false;
    bool validationRequested = false;
    bool framebufferResized = false;
    bool initialized = false;
    bool taaHistoryValid = false;

    std::string gpuDeviceName = "Unknown GPU";

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
    std::atomic<uint32_t> validationErrors{0};
    std::atomic<uint32_t> validationWarnings{0};
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    VkQueue presentQueue = VK_NULL_HANDLE;
    uint32_t graphicsQueueFamily = 0;
    uint32_t presentQueueFamily = 0;
    VkPhysicalDeviceMemoryProperties memProps{};
    bool samplerAnisotropySupported = false;
    bool fillModeNonSolidSupported = false;
    float maxAnisotropy = 1.0f;

    VkCommandPool commandPool = VK_NULL_HANDLE;

    // Swapchain
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D swapchainExtent{1600, 900};
    std::vector<VkImage> swapchainImages;
    std::vector<VkImageView> swapchainImageViews;
    std::vector<VkImageLayout> swapchainLayouts;
    std::vector<VkSemaphore> swapchainRenderFinished;
    // Headless & windowed screenshot readback staging buffer
    std::vector<GpuImage> offscreenTargets;
    GpuBuffer offscreenReadbackBuf;
    bool swapchainSupportsTransferSrc = false;
    bool captureNextFrame = false;
    bool hasCapturedFrame = false;

    // Samplers
    VkSampler samplerLinearRepeat = VK_NULL_HANDLE;
    VkSampler samplerLinearRepeat3D = VK_NULL_HANDLE;
    VkSampler samplerLinearClamp = VK_NULL_HANDLE;
    VkSampler samplerAnisoClamp = VK_NULL_HANDLE;
    VkSampler samplerNearestClamp = VK_NULL_HANDLE;
    VkSampler samplerShadow = VK_NULL_HANDLE;
    VkSampler samplerCubeLinear = VK_NULL_HANDLE;

    // Descriptor layouts & pool
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout set0Layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set1SceneLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set2ComputeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set2OceanLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set1BloomLayout = VK_NULL_HANDLE;

    // Static geometry & textures
    GpuBuffer vertexBuffer;
    GpuBuffer indexBuffer;
    std::array<MeshSlice, static_cast<size_t>(MeshID::Count)> meshSlices{};

    GpuImage albedoArray;
    GpuImage normalArray;
    GpuImage ormArray;
    GpuImage blueNoiseTex;
    GpuImage interiorCube;
    GpuImage terrainHeightmapTex;
    GpuImage rvtPageTable;        // 256x256 RGBA8_UINT indirection table (R=slotX, G=slotY, B=residentMip)
    GpuImage rvtPhysAlbedo;       // 4096x4096 RGBA8_UNORM physical tile cache (16x16 x 256^2 tiles, Albedo+AO)
    GpuImage rvtPhysNormalRough;  // 4096x4096 RGBA8_UNORM physical tile cache (16x16 x 256^2 tiles, NormXZ+Rough+Grass)
    GpuImage cloudShapeTex3D;     // 128^3 RGBA8_UNORM Perlin-Worley + 3-Octave Worley FBM (Nubis)
    GpuImage cloudDetailTex3D;    // 64^3 RGBA8_UNORM High-Freq Worley Erosion + 3D Curl Warp
    GpuImage cloudWeatherTex2D;   // 512^2 RGBA8_UNORM Synoptic Coverage / CloudType / Precip / Cirrus
    GpuImage wetnessMapTex;       // 1024^2 RGBA8_UNORM Heightmap-Derived Puddle Basin / Porosity / Runoff / Drying
    // Real-Time 3-Cascade 1024x1024x3 GPU 2D FFT Ocean + 256x256 Interactive Dynamic Object Ripple Height Field!
    static constexpr uint32_t OCEAN_FFT_SIZE = 1024;
    static constexpr uint32_t OCEAN_NORM_MIPS = 5; // 1024 -> 512 -> 256 -> 128 -> 64 hardware trilinear mips!
    GpuImage oceanH0Tex;          // 1024x1024x3 RGBA16F static initial Phillips/JONSWAP spectrum h0(k), conj(h0(-k))
    GpuImage oceanFftTemp0;       // 1024x1024x3 RGBA16F ping-pong horizontal IFFT intermediate (dy_c, dx_c)
    GpuImage oceanFftTemp1;       // 1024x1024x3 RGBA16F ping-pong horizontal IFFT intermediate (dz_c)
    GpuImage oceanDispArray;      // 1024x1024x3 RGBA16F choppy 3D displacement (dx, dy, dz, dy)
    GpuImage oceanNormFoamArray;  // 1024x1024x3 RGBA16F (5 mips) analytical slopes + Jacobian folding foam
    VkImageView oceanNormFoamMip0View = VK_NULL_HANDLE; // Mip-0 storage view for ocean_fft_normals.comp
    GpuImage oceanRipplePrev;     // 256x256   RGBA16F previous-step dynamic height field PDE state
    GpuImage oceanRippleCurr;     // 256x256   RGBA16F current-step dynamic height field + wake foam
    GpuImage assetAlbedoArray;    // 1024^2xN  RGBA8_UNORM imported .glb embedded Albedo(sRGB)+Roughness(A)
    GpuImage dummyWhiteTex;
    GpuImage dummyBlackTex;

    // Persistent device-local SSBOs
    GpuBuffer giProbeSSBO;
    GpuBuffer exposureSSBO;

    // Fixed-size render targets
    GpuImage csmShadowMap;
    std::array<VkImageView, MAX_CSM_CASCADES> csmLayerViews{};
    GpuImage envProbeRaw;
    std::array<VkImageView, 6> envProbeRawFaceViews{};
    GpuImage envProbeDepth;
    GpuImage envProbeCube;
    std::array<VkImageView, ENV_PROBE_MIP_LEVELS> envProbeMipStorageViews{};
    VkDescriptorSet set1EnvRawRead = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, ENV_PROBE_MIP_LEVELS> set2EnvPrefilterMip{};
    Vec3 activeProbeOrigin{0.0f, 6.0f, 0.0f};
    Vec3 pendingProbeOrigin{0.0f, 6.0f, 0.0f};
    bool probeInitialized = false;

    // Resize-dependent render targets
    GpuImage gbufAlbedo;
    GpuImage gbufNormal;
    GpuImage gbufMaterial;
    GpuImage gbufVelocity;
    GpuImage depthTex;
    GpuImage sceneDepthCopy;
    GpuImage ssaoRaw;
    GpuImage ssaoBlur;
    GpuImage ssrTex;
    GpuImage cloudHistory[2];     // Half-res temporal-reprojected SIGGRAPH volumetric clouds (RGBA16F)
    GpuImage hdrLit;
    GpuImage hdrComposite;
    GpuImage taaHistory[2];
    GpuImage bloomMip[BLOOM_MIP_COUNT];

    // Pre-baked descriptor sets for Set 1 (hazard-free per pass)
    VkDescriptorSet set1Decal = VK_NULL_HANDLE;
    VkDescriptorSet set1SsaoGen = VK_NULL_HANDLE;
    VkDescriptorSet set1SsaoBlur = VK_NULL_HANDLE;
    VkDescriptorSet set1Deferred = VK_NULL_HANDLE;
    VkDescriptorSet set1Ssr = VK_NULL_HANDLE;
    VkDescriptorSet set1Cloud[2] = {};
    VkDescriptorSet set1Volumetric[2] = {};
    VkDescriptorSet set1Water = VK_NULL_HANDLE;
    VkDescriptorSet set1Taa[2] = {};
    VkDescriptorSet set1PostFx[2] = {}; // also used for auto_exposure (reads taaHistory[curr] on both binding 8 & 10)

    // Pre-baked Set 2 compute storage image descriptor sets
    VkDescriptorSet set2EnvProbe = VK_NULL_HANDLE;
    VkDescriptorSet set2SsaoRaw = VK_NULL_HANDLE;
    VkDescriptorSet set2SsaoBlur = VK_NULL_HANDLE;
    VkDescriptorSet set2RvtBake = VK_NULL_HANDLE;
    VkDescriptorSet set2CloudShape3D = VK_NULL_HANDLE;
    VkDescriptorSet set2CloudDetail3D = VK_NULL_HANDLE;
    VkDescriptorSet set2WeatherWetness = VK_NULL_HANDLE;
    VkDescriptorSet set2OceanFft = VK_NULL_HANDLE;
    VkDescriptorSet set2OceanNormals = VK_NULL_HANDLE;
    VkDescriptorSet set2OceanRipple = VK_NULL_HANDLE;
    bool cloudHistoryValid = false;
    bool waterProjectedVisible = true;
    int32_t prevRippleOriginTX = 0;
    int32_t prevRippleOriginTZ = 0;
    float rippleShiftX = 0.0f;
    float rippleShiftZ = 0.0f;
    bool rippleInitialized = false;

    // Runtime Virtual Texturing (RVT) CPU LRU Page Cache Manager (64K virtual domain, 256 physical 256^2 slots)
    static constexpr uint32_t RVT_CACHE_SLOTS_X  = 16;
    static constexpr uint32_t RVT_CACHE_SLOTS_Y  = 16;
    static constexpr uint32_t RVT_TOTAL_SLOTS    = RVT_CACHE_SLOTS_X * RVT_CACHE_SLOTS_Y; // 256
    static constexpr uint32_t RVT_TILE_SIZE      = 256;
    static constexpr uint32_t RVT_ATLAS_SIZE     = RVT_CACHE_SLOTS_X * RVT_TILE_SIZE;     // 4096
    static constexpr uint32_t RVT_PAGE_TABLE_DIM = 256;
    struct RvtSlotState {
        uint32_t pageKey = UINT32_MAX; // (mip << 16) | (vz << 8) | vx
        uint32_t lastUsedFrame = 0;
        bool pinned = false;
    };
    std::array<RvtSlotState, RVT_TOTAL_SLOTS> rvtSlots{};
    std::vector<uint32_t> rvtPageTableCpu;
    std::vector<GpuRvtBakeJob> rvtPendingBakes;
    uint32_t rvtBakeCount = 0;
    uint32_t rvtResidentCount = 0;
    bool rvtInitialized = false;
    bool rvtPhysReady = false;

    // Pre-baked Bloom Set 1 descriptor sets
    VkDescriptorSet set1BloomFromTaa[2] = {};
    VkDescriptorSet set1BloomFromMip[BLOOM_MIP_COUNT] = {};

    // Per-frame data
    FrameData frames[MAX_FRAMES_IN_FLIGHT]{};
    uint32_t currentFrame = 0;
    uint32_t frameCounter = 0;

    // Temporal / camera history
    Mat4 prevViewProjUnjittered = Mat4::identity();
    Vec2 prevJitterNDC{0.0f, 0.0f};
    bool hasPrevViewProj = false;
    float fpsSmooth = 60.0f;
    float frameMsSmooth = 16.6f;

    // Pipeline layouts
    VkPipelineLayout layoutSet0Push = VK_NULL_HANDLE;
    VkPipelineLayout layoutSet0Set1Push = VK_NULL_HANDLE;
    VkPipelineLayout layoutSet0Set1Set2Push = VK_NULL_HANDLE;
    VkPipelineLayout layoutSet0ComputePush = VK_NULL_HANDLE;
    VkPipelineLayout layoutSet0OceanPush = VK_NULL_HANDLE;
    VkPipelineLayout layoutSet0BloomPush = VK_NULL_HANDLE;
    VkPipelineLayout layoutEmpty = VK_NULL_HANDLE;

    // Compute pipelines
    ComputePipelineObj pipeCloudLutGen;
    ComputePipelineObj pipeWeatherWetnessGen;
    ComputePipelineObj pipeOceanFftInit;
    ComputePipelineObj pipeOceanFftStep;
    ComputePipelineObj pipeOceanFftNormals;
    ComputePipelineObj pipeOceanRippleSim;
    ComputePipelineObj pipeRvtBakeTile;
    ComputePipelineObj pipeGiSkyProbes;
    ComputePipelineObj pipeEnvPrefilter;
    ComputePipelineObj pipeSsao;
    ComputePipelineObj pipeSsaoBlur;
    ComputePipelineObj pipeCsmDepthReduce;
    ComputePipelineObj pipeAutoExposure;
    float sdsmNearSmooth = 0.35f;
    float sdsmFarSmooth = 280.0f;
    float adaptedExposureEV = 0.0f;

    // Graphics pipelines
    VkPipeline pipeProbeSky = VK_NULL_HANDLE;
    VkPipeline pipeProbeCapture = VK_NULL_HANDLE;
    VkPipeline pipeTerrainProbe = VK_NULL_HANDLE;
    VkPipeline pipeShadowCsm = VK_NULL_HANDLE;
    VkPipeline pipeTerrainShadow = VK_NULL_HANDLE;
    VkPipeline pipeGBuffer = VK_NULL_HANDLE;
    VkPipeline pipeTerrainGBuffer = VK_NULL_HANDLE;
    VkPipeline pipeDecalAlbedoNorm = VK_NULL_HANDLE;
    VkPipeline pipeDecalPbrProps = VK_NULL_HANDLE;
    VkPipeline pipeDeferredLighting = VK_NULL_HANDLE;
    VkPipeline pipeSsr = VK_NULL_HANDLE;
    VkPipeline pipeVolumetricClouds = VK_NULL_HANDLE;
    VkPipeline pipeVolumetricSkyFog = VK_NULL_HANDLE;
    VkPipeline pipeWater = VK_NULL_HANDLE;
    VkPipeline pipeParticles = VK_NULL_HANDLE;
    VkPipeline pipeTaa = VK_NULL_HANDLE;
    VkPipeline pipeBloomDown = VK_NULL_HANDLE;
    VkPipeline pipeBloomUp = VK_NULL_HANDLE;
    VkPipeline pipePostFx = VK_NULL_HANDLE;
    VkPipeline pipeWireMesh = VK_NULL_HANDLE;
    VkPipeline pipeWireTerrain = VK_NULL_HANDLE;
    VkPipeline pipeWireWater = VK_NULL_HANDLE;
    VkPipeline pipeHud = VK_NULL_HANDLE;

    // CPU-side reusable scratch containers to avoid per-frame allocations
    std::vector<GpuInstanceData> cpuInstances;
    std::vector<GpuTerrainNode> cpuTerrainCamNodes;
    std::vector<GpuTerrainNode> cpuTerrainGlobalNodes;
    uint32_t terrainCamCount = 0;
    uint32_t terrainGlobalOffset = 0;
    uint32_t terrainGlobalCount = 0;
    std::vector<GpuDecalInstance> cpuDecals;
    uint32_t activeDecalCount = 0;
    std::vector<HudVertex> cpuHudVerts;
    std::array<std::vector<const RenderInstance*>, static_cast<size_t>(MeshID::Count)> meshBuckets;
    std::array<uint32_t, static_cast<size_t>(MeshID::Count)> bucketOffset{};
    std::array<uint32_t, static_cast<size_t>(MeshID::Count)> bucketTotalCount{};
    std::array<uint32_t, static_cast<size_t>(MeshID::Count)> bucketShadowCount{};

    // ========================================================================
    // Memory & Resource Helpers
    // ========================================================================
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const {
        for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
            if ((typeBits & (1u << i)) && ((memProps.memoryTypes[i].propertyFlags & props) == props)) {
                return i;
            }
        }
        return UINT32_MAX;
    }

    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                      GpuBuffer& outBuf, bool persistentMap = false) {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = size;
        bci.usage = usage;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (!vkCheck(vkCreateBuffer(device, &bci, nullptr, &outBuf.buffer), "vkCreateBuffer")) return false;

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, outBuf.buffer, &req);
        uint32_t memType = findMemoryType(req.memoryTypeBits, props);
        if (memType == UINT32_MAX) {
            logMsg("ERROR: findMemoryType failed for buffer");
            return false;
        }

        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = memType;
        if (!vkCheck(vkAllocateMemory(device, &mai, nullptr, &outBuf.memory), "vkAllocateMemory(buffer)")) return false;
        if (!vkCheck(vkBindBufferMemory(device, outBuf.buffer, outBuf.memory, 0), "vkBindBufferMemory")) return false;
        outBuf.size = size;

        if (persistentMap) {
            if (!vkCheck(vkMapMemory(device, outBuf.memory, 0, size, 0, &outBuf.mapped), "vkMapMemory")) return false;
        }
        return true;
    }

    void destroyBuffer(GpuBuffer& b) {
        if (b.mapped && b.memory) {
            vkUnmapMemory(device, b.memory);
            b.mapped = nullptr;
        }
        if (b.buffer) {
            vkDestroyBuffer(device, b.buffer, nullptr);
            b.buffer = VK_NULL_HANDLE;
        }
        if (b.memory) {
            vkFreeMemory(device, b.memory, nullptr);
            b.memory = VK_NULL_HANDLE;
        }
        b.size = 0;
    }

    bool createImage(uint32_t w, uint32_t h, uint32_t layers, VkFormat fmt, VkImageUsageFlags usage,
                     VkImageAspectFlags aspect, VkImageViewType viewType, VkImageCreateFlags flags,
                     GpuImage& outImg, uint32_t mipLevels = 1) {
        outImg.width = std::max(1u, w);
        outImg.height = std::max(1u, h);
        outImg.layers = std::max(1u, layers);
        outImg.mipLevels = std::max(1u, mipLevels);
        outImg.format = fmt;
        outImg.layout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.flags = flags;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = fmt;
        ici.extent = {outImg.width, outImg.height, 1u};
        ici.mipLevels = outImg.mipLevels;
        ici.arrayLayers = outImg.layers;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = usage;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (!vkCheck(vkCreateImage(device, &ici, nullptr, &outImg.image), "vkCreateImage")) return false;

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, outImg.image, &req);
        uint32_t memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memType == UINT32_MAX) {
            logMsg("ERROR: findMemoryType failed for image");
            return false;
        }

        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = memType;
        if (!vkCheck(vkAllocateMemory(device, &mai, nullptr, &outImg.memory), "vkAllocateMemory(image)")) return false;
        if (!vkCheck(vkBindImageMemory(device, outImg.image, outImg.memory, 0), "vkBindImageMemory")) return false;

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = outImg.image;
        ivci.viewType = viewType;
        ivci.format = fmt;
        ivci.subresourceRange.aspectMask = aspect;
        ivci.subresourceRange.baseMipLevel = 0;
        ivci.subresourceRange.levelCount = outImg.mipLevels;
        ivci.subresourceRange.baseArrayLayer = 0;
        ivci.subresourceRange.layerCount = outImg.layers;

        if (!vkCheck(vkCreateImageView(device, &ivci, nullptr, &outImg.view), "vkCreateImageView")) return false;
        return true;
    }

    bool createImage3D(uint32_t w, uint32_t h, uint32_t d, VkFormat fmt, VkImageUsageFlags usage, GpuImage& outImg) {
        outImg.width = std::max(1u, w);
        outImg.height = std::max(1u, h);
        outImg.layers = 1u;
        outImg.mipLevels = 1u;
        outImg.format = fmt;
        outImg.layout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_3D;
        ici.format = fmt;
        ici.extent = {outImg.width, outImg.height, std::max(1u, d)};
        ici.mipLevels = 1u;
        ici.arrayLayers = 1u;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = usage;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (!vkCheck(vkCreateImage(device, &ici, nullptr, &outImg.image), "vkCreateImage(3D)")) return false;

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, outImg.image, &req);
        uint32_t memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memType == UINT32_MAX) {
            logMsg("ERROR: findMemoryType failed for 3D image");
            return false;
        }
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = memType;
        if (!vkCheck(vkAllocateMemory(device, &mai, nullptr, &outImg.memory), "vkAllocateMemory(3D)")) return false;
        if (!vkCheck(vkBindImageMemory(device, outImg.image, outImg.memory, 0), "vkBindImageMemory(3D)")) return false;

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = outImg.image;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_3D;
        ivci.format = fmt;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.baseMipLevel = 0;
        ivci.subresourceRange.levelCount = 1u;
        ivci.subresourceRange.baseArrayLayer = 0;
        ivci.subresourceRange.layerCount = 1u;
        if (!vkCheck(vkCreateImageView(device, &ivci, nullptr, &outImg.view), "vkCreateImageView(3D)")) return false;
        return true;
    }

    void destroyImage(GpuImage& img) {
        if (img.view) {
            vkDestroyImageView(device, img.view, nullptr);
            img.view = VK_NULL_HANDLE;
        }
        if (img.image) {
            vkDestroyImage(device, img.image, nullptr);
            img.image = VK_NULL_HANDLE;
        }
        if (img.memory) {
            vkFreeMemory(device, img.memory, nullptr);
            img.memory = VK_NULL_HANDLE;
        }
        img.mipLevels = 1;
        img.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    }

    VkCommandBuffer beginOneTimeCommands() {
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = commandPool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (!vkCheck(vkAllocateCommandBuffers(device, &alloc, &cmd), "vkAllocateCommandBuffers(oneTime)")) {
            return VK_NULL_HANDLE;
        }
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        return cmd;
    }

    bool endOneTimeCommands(VkCommandBuffer cmd) {
        vkEndCommandBuffer(cmd);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        if (!vkCheck(vkCreateFence(device, &fci, nullptr, &fence), "vkCreateFence(oneTime)")) return false;
        bool ok = vkCheck(vkQueueSubmit(graphicsQueue, 1, &si, fence), "vkQueueSubmit(oneTime)");
        if (ok) {
            vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        }
        vkDestroyFence(device, fence, nullptr);
        vkFreeCommandBuffers(device, commandPool, 1, &cmd);
        return ok;
    }

    void transitionImageRaw(VkCommandBuffer cmd, VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
                            VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                            VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                            VkImageAspectFlags aspect, uint32_t layerCount = 1,
                            uint32_t baseMipLevel = 0, uint32_t levelCount = 1,
                            uint32_t baseArrayLayer = 0) {
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        barrier.srcStageMask = srcStage;
        barrier.srcAccessMask = srcAccess;
        barrier.dstStageMask = dstStage;
        barrier.dstAccessMask = dstAccess;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = aspect;
        barrier.subresourceRange.baseMipLevel = baseMipLevel;
        barrier.subresourceRange.levelCount = levelCount;
        barrier.subresourceRange.baseArrayLayer = baseArrayLayer;
        barrier.subresourceRange.layerCount = layerCount;

        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    void transitionImage(VkCommandBuffer cmd, GpuImage& img, VkImageLayout newLayout,
                         VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                         VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                         VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
        if (img.layout == newLayout && srcAccess == 0) return;
        transitionImageRaw(cmd, img.image, img.layout, newLayout,
                           srcStage, srcAccess, dstStage, dstAccess,
                           aspect, img.layers, 0, img.mipLevels);
        img.layout = newLayout;
    }

    void bufferBarrier(VkCommandBuffer cmd, VkBuffer buf, VkDeviceSize size,
                       VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                       VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
        VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        b.srcStageMask = srcStage;
        b.srcAccessMask = srcAccess;
        b.dstStageMask = dstStage;
        b.dstAccessMask = dstAccess;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.buffer = buf;
        b.offset = 0;
        b.size = size;

        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.bufferMemoryBarrierCount = 1;
        dep.pBufferMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    bool uploadToDeviceBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage, GpuBuffer& outBuf) {
        if (size == 0) size = 16;
        GpuBuffer staging;
        if (!createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          staging, true)) {
            return false;
        }
        if (data) {
            std::memcpy(staging.mapped, data, static_cast<size_t>(size));
        } else {
            std::memset(staging.mapped, 0, static_cast<size_t>(size));
        }

        if (!createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, outBuf, false)) {
            destroyBuffer(staging);
            return false;
        }

        VkCommandBuffer cmd = beginOneTimeCommands();
        if (!cmd) {
            destroyBuffer(staging);
            return false;
        }
        VkBufferCopy region{};
        region.size = size;
        vkCmdCopyBuffer(cmd, staging.buffer, outBuf.buffer, 1, &region);
        bool ok = endOneTimeCommands(cmd);
        destroyBuffer(staging);
        return ok;
    }

    bool uploadTexture2D(uint32_t w, uint32_t h, const uint8_t* rgba, VkFormat fmt, GpuImage& outImg) {
        const VkDeviceSize byteSize = VkDeviceSize(w) * VkDeviceSize(h) * 4u;
        GpuBuffer staging;
        if (!createBuffer(byteSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          staging, true)) {
            return false;
        }
        std::memcpy(staging.mapped, rgba, static_cast<size_t>(byteSize));

        if (!createImage(w, h, 1, fmt,
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, outImg)) {
            destroyBuffer(staging);
            return false;
        }

        VkCommandBuffer cmd = beginOneTimeCommands();
        if (!cmd) {
            destroyBuffer(staging);
            return false;
        }
        transitionImage(cmd, outImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

        VkBufferImageCopy copy{};
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.mipLevel = 0;
        copy.imageSubresource.baseArrayLayer = 0;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, outImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        transitionImage(cmd, outImg, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        bool ok = endOneTimeCommands(cmd);
        destroyBuffer(staging);
        return ok;
    }

    bool uploadTexture2DRgba16f(uint32_t w, uint32_t h, const uint16_t* rgba16f, GpuImage& outImg) {
        const uint32_t mipLevels = calcMipLevels(w, h);
        const VkDeviceSize byteSize = VkDeviceSize(w) * VkDeviceSize(h) * 8u; // 4 x uint16_t
        GpuBuffer staging;
        if (!createBuffer(byteSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          staging, true)) {
            return false;
        }
        std::memcpy(staging.mapped, rgba16f, static_cast<size_t>(byteSize));

        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, outImg, mipLevels)) {
            destroyBuffer(staging);
            return false;
        }

        VkCommandBuffer cmd = beginOneTimeCommands();
        if (!cmd) {
            destroyBuffer(staging);
            return false;
        }

        transitionImageRaw(cmd, outImg.image,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, 1u, 0u, mipLevels);

        VkBufferImageCopy copy{};
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.mipLevel = 0;
        copy.imageSubresource.baseArrayLayer = 0;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, outImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        // Generate full GPU mipmap chain via vkCmdBlitImage for hardware trilinear + 16x Anisotropic terrain sampling!
        int32_t mipW = static_cast<int32_t>(w);
        int32_t mipH = static_cast<int32_t>(h);
        const VkPipelineStageFlags2 readStages =
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        for (uint32_t mip = 1; mip < mipLevels; ++mip) {
            transitionImageRaw(cmd, outImg.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, 1u, mip - 1u, 1u);

            const int32_t nextW = std::max(1, mipW / 2);
            const int32_t nextH = std::max(1, mipH / 2);
            VkImageBlit blit{};
            blit.srcOffsets[0] = {0, 0, 0};
            blit.srcOffsets[1] = {mipW, mipH, 1};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1u, 0u, 1u};
            blit.dstOffsets[0] = {0, 0, 0};
            blit.dstOffsets[1] = {nextW, nextH, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0u, 1u};
            vkCmdBlitImage(cmd, outImg.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           outImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

            transitionImageRaw(cmd, outImg.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                               readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, 1u, mip - 1u, 1u);
            mipW = nextW;
            mipH = nextH;
        }
        transitionImageRaw(cmd, outImg.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, 1u, mipLevels - 1u, 1u);
        outImg.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        bool ok = endOneTimeCommands(cmd);
        destroyBuffer(staging);
        return ok;
    }

    bool uploadLayeredTextureWithMips(const ProceduralTexture* layers, uint32_t layerCount,
                                      VkFormat fmt, VkImageViewType viewType, VkImageCreateFlags flags,
                                      GpuImage& outImg) {
        if (!layers || layerCount == 0 || layers[0].width == 0 || layers[0].height == 0) {
            logMsg("ERROR: uploadLayeredTextureWithMips received empty texture layer data.");
            return false;
        }
        const uint32_t w = layers[0].width;
        const uint32_t h = layers[0].height;
        const uint32_t mipLevels = calcMipLevels(w, h);
        const VkDeviceSize layerByteSize = VkDeviceSize(w) * VkDeviceSize(h) * 4u;
        const VkDeviceSize totalByteSize = layerByteSize * VkDeviceSize(layerCount);

        for (uint32_t l = 0; l < layerCount; ++l) {
            if (layers[l].width != w || layers[l].height != h || layers[l].rgba.size() < layerByteSize) {
                logMsg("ERROR: uploadLayeredTextureWithMips layer " + std::to_string(l) + " size mismatch.");
                return false;
            }
        }

        VkFormatProperties fmtProps{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, fmt, &fmtProps);
        const VkFilter blitFilter =
            (fmtProps.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
                ? VK_FILTER_LINEAR
                : VK_FILTER_NEAREST;

        GpuBuffer staging;
        if (!createBuffer(totalByteSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          staging, true)) {
            return false;
        }
        auto* dstBytes = static_cast<uint8_t*>(staging.mapped);
        for (uint32_t l = 0; l < layerCount; ++l) {
            std::memcpy(dstBytes + l * layerByteSize, layers[l].rgba.data(), static_cast<size_t>(layerByteSize));
        }

        if (!createImage(w, h, layerCount, fmt,
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, viewType, flags, outImg, mipLevels)) {
            destroyBuffer(staging);
            return false;
        }

        VkCommandBuffer cmd = beginOneTimeCommands();
        if (!cmd) {
            destroyBuffer(staging);
            return false;
        }

        // Transition all mip levels (0..mipLevels-1) of all layers UNDEFINED -> TRANSFER_DST_OPTIMAL
        transitionImageRaw(cmd, outImg.image,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, layerCount, 0, mipLevels);

        // Copy mip 0 for every layer from staging buffer
        std::vector<VkBufferImageCopy> copies(layerCount);
        for (uint32_t l = 0; l < layerCount; ++l) {
            copies[l] = {};
            copies[l].bufferOffset = l * layerByteSize;
            copies[l].bufferRowLength = 0;
            copies[l].bufferImageHeight = 0;
            copies[l].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copies[l].imageSubresource.mipLevel = 0;
            copies[l].imageSubresource.baseArrayLayer = l;
            copies[l].imageSubresource.layerCount = 1;
            copies[l].imageOffset = {0, 0, 0};
            copies[l].imageExtent = {w, h, 1u};
        }
        vkCmdCopyBufferToImage(cmd, staging.buffer, outImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<uint32_t>(copies.size()), copies.data());

        // Generate full GPU mipmap chain via vkCmdBlitImage with exact per-mip Synchronization2 barriers
        int32_t mipW = static_cast<int32_t>(w);
        int32_t mipH = static_cast<int32_t>(h);
        for (uint32_t mip = 1; mip < mipLevels; ++mip) {
            // Transition mip - 1 from TRANSFER_DST_OPTIMAL -> TRANSFER_SRC_OPTIMAL
            transitionImageRaw(cmd, outImg.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, layerCount, mip - 1u, 1u);

            const int32_t nextW = std::max(1, mipW / 2);
            const int32_t nextH = std::max(1, mipH / 2);

            VkImageBlit blit{};
            blit.srcOffsets[0] = {0, 0, 0};
            blit.srcOffsets[1] = {mipW, mipH, 1};
            blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.srcSubresource.mipLevel = mip - 1u;
            blit.srcSubresource.baseArrayLayer = 0;
            blit.srcSubresource.layerCount = layerCount;

            blit.dstOffsets[0] = {0, 0, 0};
            blit.dstOffsets[1] = {nextW, nextH, 1};
            blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.dstSubresource.mipLevel = mip;
            blit.dstSubresource.baseArrayLayer = 0;
            blit.dstSubresource.layerCount = layerCount;

            vkCmdBlitImage(cmd,
                           outImg.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           outImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, blitFilter);

            // Transition mip - 1 from TRANSFER_SRC_OPTIMAL -> SHADER_READ_ONLY_OPTIMAL
            transitionImageRaw(cmd, outImg.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, layerCount, mip - 1u, 1u);

            mipW = nextW;
            mipH = nextH;
        }

        // Transition final mip level (mipLevels - 1) from TRANSFER_DST_OPTIMAL -> SHADER_READ_ONLY_OPTIMAL
        transitionImageRaw(cmd, outImg.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, layerCount, mipLevels - 1u, 1u);
        outImg.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        bool ok = endOneTimeCommands(cmd);
        destroyBuffer(staging);
        return ok;
    }

    bool uploadTexture2DArrayWithMips(const std::array<ProceduralTexture, PBR_MATERIAL_LAYER_COUNT>& layersTex,
                                      VkFormat fmt, GpuImage& outImg) {
        return uploadLayeredTextureWithMips(layersTex.data(), static_cast<uint32_t>(layersTex.size()),
                                            fmt, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, outImg);
    }

    bool uploadCubemapArrayWithMips(const std::array<ProceduralTexture, INTERIOR_CUBE_VARIATIONS * 6>& faceTex,
                                    VkFormat fmt, GpuImage& outImg) {
        return uploadLayeredTextureWithMips(faceTex.data(), static_cast<uint32_t>(faceTex.size()),
                                            fmt, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, outImg);
    }

    static VKAPI_ATTR VkBool32 VKAPI_CALL debugMessengerCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type,
        const VkDebugUtilsMessengerCallbackDataEXT* data,
        void* userData) {
        auto* self = static_cast<Impl*>(userData);
        const char* msg = (data && data->pMessage) ? data->pMessage : "(empty validation message)";
        const bool isValidation = (type & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) != 0;
        if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) && isValidation) {
            if (self) self->validationErrors.fetch_add(1u, std::memory_order_relaxed);
            logMsg(std::string("VALIDATION ERROR: ") + msg);
            std::fprintf(stderr, "[GTIP][VK_VALIDATION_ERROR] %s\n", msg);
            std::fflush(stderr);
        } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) && isValidation) {
            if (self) self->validationWarnings.fetch_add(1u, std::memory_order_relaxed);
            logMsg(std::string("VALIDATION WARNING: ") + msg);
        }
        return VK_FALSE;
    }

    // ========================================================================
    // Instance, Surface, Physical Device & Logical Device
    // ========================================================================
    bool createInstanceAndSurface() {
        VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        appInfo.pApplicationName = "GTIP - Grand Theft IP";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.pEngineName = "GTIP Vulkan 1.4 AAA Engine";
        appInfo.engineVersion = VK_MAKE_VERSION(1, 4, 0);
        appInfo.apiVersion = VK_API_VERSION_1_3;

        std::vector<const char*> extensions;
        if (!headless) {
            extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
            extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
        }

        std::vector<const char*> layers;
        bool hasDebugUtilsExt = false;
        if (validationRequested) {
            uint32_t layerCount = 0;
            vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
            std::vector<VkLayerProperties> availLayers(layerCount);
            if (layerCount > 0) vkEnumerateInstanceLayerProperties(&layerCount, availLayers.data());
            bool hasValLayer = false;
            for (const auto& l : availLayers) {
                if (std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                    hasValLayer = true;
                    break;
                }
            }
            if (hasValLayer) {
                layers.push_back("VK_LAYER_KHRONOS_validation");
                logMsg("Enabled VK_LAYER_KHRONOS_validation for runtime validation.");
            } else {
                logMsg("WARNING: --validate requested but VK_LAYER_KHRONOS_validation layer was not found in SDK path.");
            }

            uint32_t extCount = 0;
            vkEnumerateInstanceExtensionProperties(nullptr, &extCount, nullptr);
            std::vector<VkExtensionProperties> availExts(extCount);
            if (extCount > 0) vkEnumerateInstanceExtensionProperties(nullptr, &extCount, availExts.data());
            for (const auto& e : availExts) {
                if (std::strcmp(e.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0) {
                    hasDebugUtilsExt = true;
                    break;
                }
            }
            if (hasDebugUtilsExt) {
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }
        }

        VkDebugUtilsMessengerCreateInfoEXT dbgCI{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        dbgCI.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        dbgCI.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dbgCI.pfnUserCallback = debugMessengerCallback;
        dbgCI.pUserData = this;

        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &appInfo;
        ici.enabledLayerCount = static_cast<uint32_t>(layers.size());
        ici.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();
        ici.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        ici.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
        if (hasDebugUtilsExt) {
            ici.pNext = &dbgCI;
        }

        if (!vkCheck(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance")) return false;

        if (hasDebugUtilsExt) {
            auto createDbg = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
            if (createDbg) {
                if (createDbg(instance, &dbgCI, nullptr, &debugMessenger) == VK_SUCCESS) {
                    logMsg("Attached VK_EXT_debug_utils validation messenger.");
                }
            }
        }

        if (!headless) {
            VkWin32SurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
            sci.hinstance = GetModuleHandleW(nullptr);
            sci.hwnd = hwnd;
            if (!vkCheck(vkCreateWin32SurfaceKHR(instance, &sci, nullptr, &surface), "vkCreateWin32SurfaceKHR")) {
                return false;
            }
        } else {
            logMsg("Running in pure HEADLESS OFFSCREEN Vulkan mode (no HWND, no surface, no swapchain).");
        }
        return true;
    }

    bool pickPhysicalDeviceAndCreateDevice() {
        uint32_t devCount = 0;
        vkEnumeratePhysicalDevices(instance, &devCount, nullptr);
        if (devCount == 0) {
            logMsg("ERROR: No Vulkan-capable GPUs found.");
            return false;
        }
        std::vector<VkPhysicalDevice> devs(devCount);
        vkEnumeratePhysicalDevices(instance, &devCount, devs.data());

        int bestScore = -1;
        uint32_t bestGfxFamily = 0;
        uint32_t bestPresentFamily = 0;
        VkPhysicalDevice bestDev = VK_NULL_HANDLE;

        for (VkPhysicalDevice dev : devs) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(dev, &props);
            if (props.apiVersion < VK_API_VERSION_1_3) continue;

            // Check required Vulkan 1.3 features
            VkPhysicalDeviceVulkan13Features feat13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 feat2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            feat2.pNext = &feat13;
            vkGetPhysicalDeviceFeatures2(dev, &feat2);
            if (!feat13.dynamicRendering || !feat13.synchronization2) continue;

            // Check swapchain extension only in windowed mode
            if (!headless) {
                uint32_t extCount = 0;
                vkEnumerateDeviceExtensionProperties(dev, nullptr, &extCount, nullptr);
                std::vector<VkExtensionProperties> exts(extCount);
                vkEnumerateDeviceExtensionProperties(dev, nullptr, &extCount, exts.data());
                bool hasSwapchain = false;
                for (const auto& e : exts) {
                    if (std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
                        hasSwapchain = true;
                        break;
                    }
                }
                if (!hasSwapchain) continue;
            }

            // Find queues
            uint32_t qCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, nullptr);
            std::vector<VkQueueFamilyProperties> qProps(qCount);
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, qProps.data());

            uint32_t gfxIdx = UINT32_MAX;
            uint32_t presIdx = UINT32_MAX;
            for (uint32_t i = 0; i < qCount; ++i) {
                const bool gfxCompute = (qProps[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                                        (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
                if (headless) {
                    if (gfxCompute) {
                        gfxIdx = i;
                        presIdx = i;
                        break;
                    }
                } else {
                    VkBool32 presentSupport = VK_FALSE;
                    vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface, &presentSupport);
                    if (gfxCompute && presentSupport) {
                        gfxIdx = i;
                        presIdx = i;
                        break;
                    }
                    if (gfxCompute && gfxIdx == UINT32_MAX) gfxIdx = i;
                    if (presentSupport && presIdx == UINT32_MAX) presIdx = i;
                }
            }
            if (gfxIdx == UINT32_MAX || presIdx == UINT32_MAX) continue;

            int score = 100;
            if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 10000;
            else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score += 1000;
            if (props.vendorID == 0x10DE || props.vendorID == 0x1002) score += 500; // NVIDIA / AMD
            if (gfxIdx == presIdx) score += 50;

            if (score > bestScore) {
                bestScore = score;
                bestDev = dev;
                bestGfxFamily = gfxIdx;
                bestPresentFamily = presIdx;
            }
        }

        if (bestDev == VK_NULL_HANDLE) {
            logMsg("ERROR: No suitable Vulkan 1.3+ GPU with DynamicRendering + Synchronization2 found.");
            return false;
        }

        physicalDevice = bestDev;
        graphicsQueueFamily = bestGfxFamily;
        presentQueueFamily = bestPresentFamily;

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(physicalDevice, &props);
        gpuDeviceName = props.deviceName;
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProps);

        VkPhysicalDeviceFeatures supportedFeatures{};
        vkGetPhysicalDeviceFeatures(physicalDevice, &supportedFeatures);
        samplerAnisotropySupported = (supportedFeatures.samplerAnisotropy == VK_TRUE);
        fillModeNonSolidSupported  = (supportedFeatures.fillModeNonSolid == VK_TRUE);
        maxAnisotropy = samplerAnisotropySupported ? std::min(16.0f, props.limits.maxSamplerAnisotropy) : 1.0f;

        logMsg("Selected GPU: " + gpuDeviceName + " (Vulkan " +
               std::to_string(VK_API_VERSION_MAJOR(props.apiVersion)) + "." +
               std::to_string(VK_API_VERSION_MINOR(props.apiVersion)) + "." +
               std::to_string(VK_API_VERSION_PATCH(props.apiVersion)) + ")");

        float priority = 1.0f;
        std::vector<VkDeviceQueueCreateInfo> queueInfos;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = graphicsQueueFamily;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;
        queueInfos.push_back(qci);
        if (!headless && presentQueueFamily != graphicsQueueFamily) {
            qci.queueFamilyIndex = presentQueueFamily;
            queueInfos.push_back(qci);
        }

        VkPhysicalDeviceVulkan13Features enable13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        enable13.dynamicRendering = VK_TRUE;
        enable13.synchronization2 = VK_TRUE;
        enable13.shaderDemoteToHelperInvocation = VK_TRUE;

        VkPhysicalDeviceFeatures2 enable2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        enable2.pNext = &enable13;
        enable2.features.samplerAnisotropy = samplerAnisotropySupported ? VK_TRUE : VK_FALSE;
        enable2.features.fillModeNonSolid = fillModeNonSolidSupported ? VK_TRUE : VK_FALSE;
        enable2.features.independentBlend = supportedFeatures.independentBlend;
        enable2.features.fragmentStoresAndAtomics = supportedFeatures.fragmentStoresAndAtomics;
        enable2.features.imageCubeArray = supportedFeatures.imageCubeArray;

        const char* devExts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.pNext = &enable2;
        dci.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
        dci.pQueueCreateInfos = queueInfos.data();
        dci.enabledExtensionCount = headless ? 0u : 1u;
        dci.ppEnabledExtensionNames = headless ? nullptr : devExts;

        if (!vkCheck(vkCreateDevice(physicalDevice, &dci, nullptr, &device), "vkCreateDevice")) return false;
        vkGetDeviceQueue(device, graphicsQueueFamily, 0, &graphicsQueue);
        presentQueue = headless ? graphicsQueue : VK_NULL_HANDLE;
        if (!headless) {
            vkGetDeviceQueue(device, presentQueueFamily, 0, &presentQueue);
        }

        VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = graphicsQueueFamily;
        if (!vkCheck(vkCreateCommandPool(device, &cpci, nullptr, &commandPool), "vkCreateCommandPool")) return false;

        return true;
    }

    // ========================================================================
    // Samplers, Descriptor Layouts & Descriptor Pool
    // ========================================================================
    bool createSamplers() {
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.anisotropyEnable = samplerAnisotropySupported ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = maxAnisotropy; // Up to 16x AF (>= 4x guaranteed on any AF-capable GPU)
        sci.mipLodBias = -0.35f;           // Crisp TAA-compensated detail on grazing ground & road textures
        sci.maxLod = VK_LOD_CLAMP_NONE;
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerLinearRepeat), "vkCreateSampler(repeat)")) return false;

        // Non-anisotropic trilinear REPEAT sampler for 3D volumetric cloud LUTs & 2D weather map
        sci.anisotropyEnable = VK_FALSE;
        sci.maxAnisotropy = 1.0f;
        sci.mipLodBias = 0.0f;
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerLinearRepeat3D), "vkCreateSampler(repeat3D)")) return false;

        sci.mipLodBias = 0.0f;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.anisotropyEnable = samplerAnisotropySupported ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = maxAnisotropy;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerCubeLinear), "vkCreateSampler(cubeLinear)")) return false;

        // Dedicated 16x Anisotropic clamped sampler for mipmapped 4096x4096 terrain heightmap & grazing world textures
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerAnisoClamp), "vkCreateSampler(anisoClamp)")) return false;

        sci.anisotropyEnable = VK_FALSE;
        sci.maxAnisotropy = 1.0f;
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerLinearClamp), "vkCreateSampler(clamp)")) return false;

        sci.magFilter = VK_FILTER_NEAREST;
        sci.minFilter = VK_FILTER_NEAREST;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerNearestClamp), "vkCreateSampler(nearest)")) return false;

        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        sci.compareEnable = VK_FALSE; // Shaders sample depth manually with PCF
        if (!vkCheck(vkCreateSampler(device, &sci, nullptr, &samplerShadow), "vkCreateSampler(shadow)")) return false;
        return true;
    }

    bool createDescriptorLayoutsAndPool() {
        // Set 0: 0..1 UBO, 2..5 SSBO, 6..11 Samplers, 12..13 SSBO, 14..16 RVT Samplers, 17..18 RVT SSBOs,
        //        19..22 Cloud/Wetness Samplers, 23..25 Ocean FFT/Ripple Samplers, 26 OceanInteractor SSBO,
        //        27 Imported GLB Asset Albedo/Roughness 2DArray Sampler
        std::array<VkDescriptorSetLayoutBinding, 28> b0{};
        for (uint32_t i = 0; i < 28; ++i) {
            b0[i].binding = i;
            b0[i].descriptorCount = 1;
            b0[i].stageFlags = VK_SHADER_STAGE_ALL;
            if (i <= 1) b0[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else if (i <= 5 || i == 12 || i == 13 || i == 17 || i == 18 || i == 26) b0[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            else b0[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        VkDescriptorSetLayoutCreateInfo lci0{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci0.bindingCount = static_cast<uint32_t>(b0.size());
        lci0.pBindings = b0.data();
        if (!vkCheck(vkCreateDescriptorSetLayout(device, &lci0, nullptr, &set0Layout), "createSet0Layout")) return false;

        // Set 1 Scene: 13 combined image samplers (bindings 0..12)
        std::array<VkDescriptorSetLayoutBinding, 13> b1{};
        for (uint32_t i = 0; i < 13; ++i) {
            b1[i].binding = i;
            b1[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            b1[i].descriptorCount = 1;
            b1[i].stageFlags = VK_SHADER_STAGE_ALL;
        }
        VkDescriptorSetLayoutCreateInfo lci1{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci1.bindingCount = static_cast<uint32_t>(b1.size());
        lci1.pBindings = b1.data();
        if (!vkCheck(vkCreateDescriptorSetLayout(device, &lci1, nullptr, &set1SceneLayout), "createSet1SceneLayout")) return false;

        // Set 2 Compute: binding 0..1 storage images
        std::array<VkDescriptorSetLayoutBinding, 2> b2{};
        for (uint32_t i = 0; i < 2; ++i) {
            b2[i].binding = i;
            b2[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            b2[i].descriptorCount = 1;
            b2[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo lci2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci2.bindingCount = static_cast<uint32_t>(b2.size());
        lci2.pBindings = b2.data();
        if (!vkCheck(vkCreateDescriptorSetLayout(device, &lci2, nullptr, &set2ComputeLayout), "createSet2ComputeLayout")) return false;

        // Set 2 Ocean FFT: 4 storage image2DArrays (bindings 0..3)
        std::array<VkDescriptorSetLayoutBinding, 4> b2o{};
        for (uint32_t i = 0; i < 4; ++i) {
            b2o[i].binding = i;
            b2o[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            b2o[i].descriptorCount = 1;
            b2o[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo lci2o{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lci2o.bindingCount = static_cast<uint32_t>(b2o.size());
        lci2o.pBindings = b2o.data();
        if (!vkCheck(vkCreateDescriptorSetLayout(device, &lci2o, nullptr, &set2OceanLayout), "createSet2OceanLayout")) return false;

        // Set 1 Bloom: binding 0 sampler2D uBloomSrc
        VkDescriptorSetLayoutBinding bb{};
        bb.binding = 0;
        bb.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bb.descriptorCount = 1;
        bb.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo lciB{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lciB.bindingCount = 1;
        lciB.pBindings = &bb;
        if (!vkCheck(vkCreateDescriptorSetLayout(device, &lciB, nullptr, &set1BloomLayout), "createSet1BloomLayout")) return false;

        // Descriptor pool generous enough for all pre-baked sets
        std::array<VkDescriptorPoolSize, 4> poolSizes = {{
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 48},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 608},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 96}
        }};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 112;
        dpci.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
        dpci.pPoolSizes = poolSizes.data();
        if (!vkCheck(vkCreateDescriptorPool(device, &dpci, nullptr, &descriptorPool), "vkCreateDescriptorPool")) return false;

        return true;
    }

    VkDescriptorSet allocSet(VkDescriptorSetLayout layout) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = descriptorPool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;
        VkDescriptorSet ds = VK_NULL_HANDLE;
        vkCheck(vkAllocateDescriptorSets(device, &ai, &ds), "vkAllocateDescriptorSets");
        return ds;
    }

    // ========================================================================
    // Static Procedural Assets (Meshes, PBR Textures, Persistent SSBOs)
    // ========================================================================
    bool createStaticResources(const CityWorld& city) {
        // 1. Unified Vertex + Index Buffer from MeshGenerator + Drop-In glTF 2.0 (.glb) Vehicle Overrides
        auto meshes = MeshGenerator::generateAllMeshes();
        {
            std::vector<std::string> glbLogs;
            GlbLoader::applyVehicleOverrides(meshes, &glbLogs);
            for (const auto& msg : glbLogs) logMsg(msg);
        }
        std::vector<Vertex> allVerts;
        std::vector<uint32_t> allIndices;
        const size_t meshCount = std::min(meshes.size(), static_cast<size_t>(MeshID::Count));
        for (size_t i = 0; i < meshCount; ++i) {
            MeshSlice slice{};
            slice.vertexOffset = static_cast<int32_t>(allVerts.size());
            slice.firstIndex = static_cast<uint32_t>(allIndices.size());
            slice.indexCount = static_cast<uint32_t>(meshes[i].indices.size());
            meshSlices[i] = slice;
            allVerts.insert(allVerts.end(), meshes[i].vertices.begin(), meshes[i].vertices.end());
            allIndices.insert(allIndices.end(), meshes[i].indices.begin(), meshes[i].indices.end());
        }
        logMsg("Uploaded procedural meshes: " + std::to_string(allVerts.size()) + " vertices, " +
               std::to_string(allIndices.size()) + " indices.");

        if (!uploadToDeviceBuffer(allVerts.data(), allVerts.size() * sizeof(Vertex),
                                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexBuffer)) return false;
        if (!uploadToDeviceBuffer(allIndices.data(), allIndices.size() * sizeof(uint32_t),
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indexBuffer)) return false;

        // 2. Procedural Mipmapped PBR Texture2DArrays (8x 1024^2), Interior Cubemap (6x 512^2) + Blue Noise + 1x1 Dummies
        auto texSet = TextureGenerator::generateAll();
        if (!uploadTexture2DArrayWithMips(texSet.albedoLayers, VK_FORMAT_R8G8B8A8_UNORM, albedoArray)) return false;
        if (!uploadTexture2DArrayWithMips(texSet.normalLayers, VK_FORMAT_R8G8B8A8_UNORM, normalArray)) return false;
        if (!uploadTexture2DArrayWithMips(texSet.ormLayers,    VK_FORMAT_R8G8B8A8_UNORM, ormArray))    return false;
        if (!uploadTexture2D(texSet.blueNoise.width, texSet.blueNoise.height,
                             texSet.blueNoise.rgba.data(), VK_FORMAT_R8G8B8A8_UNORM, blueNoiseTex)) return false;
        if (!uploadCubemapArrayWithMips(texSet.interiorCubeArrayFaces, VK_FORMAT_R8G8B8A8_UNORM, interiorCube)) return false;
        logMsg("Uploaded mipmapped PBR Texture2DArrays (" + std::to_string(albedoArray.width) + "x" +
               std::to_string(albedoArray.height) + "x" + std::to_string(albedoArray.layers) + ", " +
               std::to_string(albedoArray.mipLevels) + " mips, " +
               std::to_string(static_cast<int>(maxAnisotropy)) + "x AF) + Interior Cubemap Array (" +
               std::to_string(interiorCube.width) + "x" + std::to_string(interiorCube.height) + "x" +
               std::to_string(INTERIOR_CUBE_VARIATIONS) + "x6, " +
               std::to_string(interiorCube.mipLevels) + " mips).");

        const uint8_t whitePx[4] = {255, 255, 255, 255};
        const uint8_t blackPx[4] = {0, 0, 0, 0};
        if (!uploadTexture2D(1, 1, whitePx, VK_FORMAT_R8G8B8A8_UNORM, dummyWhiteTex)) return false;
        if (!uploadTexture2D(1, 1, blackPx, VK_FORMAT_R8G8B8A8_UNORM, dummyBlackTex)) return false;

        // 2a. Upload Embedded glTF 2.0 (.glb) Asset Albedo/Roughness 2DArray (1024^2xN w/ GPU mips + 16x AF)
        const auto& glbLayers = GlbLoader::getAssetAlbedoLayers();
        if (!glbLayers.empty()) {
            if (!uploadLayeredTextureWithMips(glbLayers.data(), static_cast<uint32_t>(glbLayers.size()),
                                              VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0,
                                              assetAlbedoArray)) return false;
            logMsg("Uploaded GLB Asset PBR Texture2DArray (" + std::to_string(assetAlbedoArray.width) + "x" +
                   std::to_string(assetAlbedoArray.height) + "x" + std::to_string(assetAlbedoArray.layers) + ", " +
                   std::to_string(assetAlbedoArray.mipLevels) + " mips, " +
                   std::to_string(static_cast<int>(maxAnisotropy)) + "x AF).");
        } else {
            ProceduralTexture fallbackLayer{};
            fallbackLayer.width = 4;
            fallbackLayer.height = 4;
            fallbackLayer.rgba.resize(4u * 4u * 4u);
            for (size_t i = 0; i < fallbackLayer.rgba.size(); i += 4) {
                fallbackLayer.rgba[i + 0] = 255;
                fallbackLayer.rgba[i + 1] = 255;
                fallbackLayer.rgba[i + 2] = 255;
                fallbackLayer.rgba[i + 3] = 115; // ~0.45 default roughness
            }
            if (!uploadLayeredTextureWithMips(&fallbackLayer, 1u, VK_FORMAT_R8G8B8A8_UNORM,
                                              VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, assetAlbedoArray)) return false;
        }

        // 2b. Upload 1024x1024 RGBA16F Carved Heightmap Terrain Texture (R=height, G=nx, B=nz, A=biome)
        const auto& hmGpu = city.terrainHeightmapRgba16f();
        if (hmGpu.size() == size_t(CityWorld::HEIGHTMAP_RES) * CityWorld::HEIGHTMAP_RES * 4u) {
            if (!uploadTexture2DRgba16f(CityWorld::HEIGHTMAP_RES, CityWorld::HEIGHTMAP_RES,
                                        hmGpu.data(), terrainHeightmapTex)) return false;
            logMsg("Uploaded CDLOD Quadtree Heightmap (" + std::to_string(CityWorld::HEIGHTMAP_RES) + "x" +
                   std::to_string(CityWorld::HEIGHTMAP_RES) + " RGBA16F, " +
                   std::to_string(terrainHeightmapTex.mipLevels) + " mips, " +
                   std::to_string(static_cast<int>(maxAnisotropy)) + "x AF, " +
                   std::to_string(city.carvedPadCount()) + " carved flat building pads).");
        } else {
            const uint16_t fallbackHm[4] = {0, 0, 0, 0};
            if (!uploadTexture2DRgba16f(1, 1, fallbackHm, terrainHeightmapTex)) return false;
        }

        // 2c. Runtime Virtual Texturing (RVT): 256x256 Indirection Page Table + 2x 4096x4096 Physical Tile Caches!
        if (!createImage(RVT_PAGE_TABLE_DIM, RVT_PAGE_TABLE_DIM, 1, VK_FORMAT_R8G8B8A8_UINT,
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, rvtPageTable, 1)) return false;
        if (!createImage(RVT_ATLAS_SIZE, RVT_ATLAS_SIZE, 1, VK_FORMAT_R8G8B8A8_UNORM,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, rvtPhysAlbedo, 1)) return false;
        if (!createImage(RVT_ATLAS_SIZE, RVT_ATLAS_SIZE, 1, VK_FORMAT_R8G8B8A8_UNORM,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, rvtPhysNormalRough, 1)) return false;
        rvtPageTableCpu.assign(size_t(RVT_PAGE_TABLE_DIM) * RVT_PAGE_TABLE_DIM, (8u << 16u) | (255u << 24u));
        rvtSlots.fill(RvtSlotState{});
        rvtInitialized = false;
        rvtPhysReady = false;
        logMsg("Allocated Runtime Virtual Texturing (RVT) cache: 64K virtual domain, 256x256 Page Table, 2x 4096x4096 physical caches (256x 256^2 tiles w/ 4px 16x-AF gutter).");

        // 2d. SIGGRAPH Nubis 3D Volumetric Cloud Noise LUTs (128^3 + 64^3), 512^2 Weather Map & 1024^2 World-Space Wetness Map!
        if (!createImage3D(128, 128, 128, VK_FORMAT_R8G8B8A8_UNORM,
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, cloudShapeTex3D)) return false;
        if (!createImage3D(64, 64, 64, VK_FORMAT_R8G8B8A8_UNORM,
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, cloudDetailTex3D)) return false;
        if (!createImage(512, 512, 1, VK_FORMAT_R8G8B8A8_UNORM,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, cloudWeatherTex2D, 1)) return false;
        if (!createImage(1024, 1024, 1, VK_FORMAT_R8G8B8A8_UNORM,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, wetnessMapTex, 1)) return false;

        // 2e. Real-Time 3-Cascade 1024x1024x3 GPU 2D FFT Ocean + 256x256 Interactive Dynamic Height Field!
        if (!createImage(OCEAN_FFT_SIZE, OCEAN_FFT_SIZE, 3, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, oceanH0Tex, 1)) return false;
        if (!createImage(OCEAN_FFT_SIZE, OCEAN_FFT_SIZE, 3, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, oceanFftTemp0, 1)) return false;
        if (!createImage(OCEAN_FFT_SIZE, OCEAN_FFT_SIZE, 3, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, oceanFftTemp1, 1)) return false;
        if (!createImage(OCEAN_FFT_SIZE, OCEAN_FFT_SIZE, 3, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, oceanDispArray, 1)) return false;
        if (!createImage(OCEAN_FFT_SIZE, OCEAN_FFT_SIZE, 3, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, oceanNormFoamArray, OCEAN_NORM_MIPS)) return false;
        {
            VkImageViewCreateInfo nvci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            nvci.image = oceanNormFoamArray.image;
            nvci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            nvci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            nvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            nvci.subresourceRange.baseMipLevel = 0;
            nvci.subresourceRange.levelCount = 1;
            nvci.subresourceRange.baseArrayLayer = 0;
            nvci.subresourceRange.layerCount = 3;
            if (!vkCheck(vkCreateImageView(device, &nvci, nullptr, &oceanNormFoamMip0View), "oceanNormFoamMip0View")) return false;
        }
        if (!createImage(256, 256, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, oceanRipplePrev, 1)) return false;
        if (!createImage(256, 256, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, oceanRippleCurr, 1)) return false;

        // 3. Persistent Device-Local GIProbeBuffer & ExposureSSBO
        std::vector<GpuGIProbe> initProbes(GI_PROBE_COUNT);
        for (auto& p : initProbes) {
            p.shR = {0.30f, 0.0f, 0.08f, 0.0f};
            p.shG = {0.34f, 0.0f, 0.10f, 0.0f};
            p.shB = {0.42f, 0.0f, 0.14f, 0.0f};
            p.meta = {1.0f, 0.0f, 0.0f, 0.0f};
        }
        if (!uploadToDeviceBuffer(initProbes.data(), initProbes.size() * sizeof(GpuGIProbe),
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, giProbeSSBO)) return false;

        ExposureBuffer initExp{};
        initExp.avgLuminance = 0.18f;
        initExp.adaptedExposure = 1.0f;
        initExp.minSceneDepth = 0.35f;
        initExp.maxSceneDepth = 280.0f;
        // Host-visible coherent SSBO enables zero-stall GPU->CPU SDSM depth bounds & exposure readback!
        if (!createBuffer(sizeof(ExposureBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          exposureSSBO, true)) return false;
        std::memcpy(exposureSSBO.mapped, &initExp, sizeof(ExposureBuffer));

        // 4. Fixed-Size CSM Shadow Map (2048x2048, 4 layers, D32_SFLOAT)
        if (!createImage(CSM_RESOLUTION, CSM_RESOLUTION, MAX_CSM_CASCADES, VK_FORMAT_D32_SFLOAT,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, csmShadowMap)) return false;

        for (uint32_t c = 0; c < MAX_CSM_CASCADES; ++c) {
            VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            ivci.image = csmShadowMap.image;
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = VK_FORMAT_D32_SFLOAT;
            ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            ivci.subresourceRange.baseMipLevel = 0;
            ivci.subresourceRange.levelCount = 1;
            ivci.subresourceRange.baseArrayLayer = c;
            ivci.subresourceRange.layerCount = 1;
            if (!vkCheck(vkCreateImageView(device, &ivci, nullptr, &csmLayerViews[c]), "csmLayerView")) return false;
        }

        // 5. Live 512x512x6 3D-Captured Reflection Probe Cubemap + 6-Mip GGX Prefiltered Cubemap!
        if (!createImage(ENV_PROBE_RESOLUTION, ENV_PROBE_RESOLUTION, 6, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_CUBE,
                         VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, envProbeRaw, ENV_PROBE_MIP_LEVELS)) return false;

        for (uint32_t f = 0; f < 6u; ++f) {
            VkImageViewCreateInfo fvci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            fvci.image = envProbeRaw.image;
            fvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            fvci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            fvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            fvci.subresourceRange.baseMipLevel = 0;
            fvci.subresourceRange.levelCount = 1;
            fvci.subresourceRange.baseArrayLayer = f;
            fvci.subresourceRange.layerCount = 1;
            if (!vkCheck(vkCreateImageView(device, &fvci, nullptr, &envProbeRawFaceViews[f]), "envProbeRawFaceView")) return false;
        }

        if (!createImage(ENV_PROBE_RESOLUTION, ENV_PROBE_RESOLUTION, 1, VK_FORMAT_D32_SFLOAT,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, envProbeDepth)) return false;

        if (!createImage(ENV_PROBE_RESOLUTION, ENV_PROBE_RESOLUTION, 6, VK_FORMAT_R16G16B16A16_SFLOAT,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_CUBE,
                         VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, envProbeCube, ENV_PROBE_MIP_LEVELS)) return false;

        for (uint32_t m = 0; m < ENV_PROBE_MIP_LEVELS; ++m) {
            VkImageViewCreateInfo mvci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            mvci.image = envProbeCube.image;
            mvci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            mvci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            mvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            mvci.subresourceRange.baseMipLevel = m;
            mvci.subresourceRange.levelCount = 1;
            mvci.subresourceRange.baseArrayLayer = 0;
            mvci.subresourceRange.layerCount = 6;
            if (!vkCheck(vkCreateImageView(device, &mvci, nullptr, &envProbeMipStorageViews[m]),
                         "envProbeMipStorageView")) return false;
        }

        // 6. Per-Frame Buffers, Command Buffers, Sync Objects, and Set 0 Descriptors
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
            FrameData& f = frames[i];
            const VkMemoryPropertyFlags hostProps =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

            if (!createBuffer(sizeof(SceneUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, hostProps, f.sceneUBO, true)) return false;
            if (!createBuffer(sizeof(CascadeUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, hostProps, f.cascadeUBO, true)) return false;
            if (!createBuffer(sizeof(GpuInstanceData) * MAX_INSTANCES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.instanceSSBO, true)) return false;
            if (!createBuffer(sizeof(GpuDynamicLight) * MAX_DYNAMIC_LIGHTS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.lightSSBO, true)) return false;
            if (!createBuffer(sizeof(GpuTerrainNode) * MAX_TERRAIN_NODES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.terrainNodeSSBO, true)) return false;
            if (!createBuffer(sizeof(GpuDecalInstance) * MAX_DECALS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.decalSSBO, true)) return false;
            if (!createBuffer(sizeof(uint32_t) * RVT_FEEDBACK_SLOTS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.rvtFeedbackSSBO, true)) return false;
            std::memset(f.rvtFeedbackSSBO.mapped, 0, sizeof(uint32_t) * RVT_FEEDBACK_SLOTS);
            if (!createBuffer(sizeof(GpuRvtBakeJob) * RVT_MAX_BAKES_PER_FRAME, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.rvtBakeJobsSSBO, true)) return false;
            if (!createBuffer(sizeof(uint32_t) * RVT_PAGE_TABLE_DIM * RVT_PAGE_TABLE_DIM, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hostProps, f.rvtPageTableStaging, true)) return false;
            if (!createBuffer(sizeof(GpuOceanInteractorBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostProps, f.oceanInteractorSSBO, true)) return false;
            std::memset(f.oceanInteractorSSBO.mapped, 0, sizeof(GpuOceanInteractorBuffer));
            if (!createBuffer(sizeof(ParticleVertex) * MAX_PARTICLES, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hostProps, f.particleVB, true)) return false;
            if (!createBuffer(sizeof(HudVertex) * MAX_HUD_VERTICES, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hostProps, f.hudVB, true)) return false;

            VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cbai.commandPool = commandPool;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1;
            if (!vkCheck(vkAllocateCommandBuffers(device, &cbai, &f.cmd), "allocFrameCmd")) return false;

            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            if (!vkCheck(vkCreateSemaphore(device, &sci, nullptr, &f.imageAvailable), "createImgAvailSem")) return false;
            if (!vkCheck(vkCreateSemaphore(device, &sci, nullptr, &f.renderFinished), "createRendFinSem")) return false;
            if (!vkCheck(vkCreateFence(device, &fci, nullptr, &f.inFlightFence), "createInFlightFence")) return false;

            f.set0 = allocSet(set0Layout);
            if (!f.set0) return false;

            VkDescriptorBufferInfo bi[11] = {
                {f.sceneUBO.buffer, 0, sizeof(SceneUBO)},
                {f.cascadeUBO.buffer, 0, sizeof(CascadeUBO)},
                {f.instanceSSBO.buffer, 0, sizeof(GpuInstanceData) * MAX_INSTANCES},
                {f.lightSSBO.buffer, 0, sizeof(GpuDynamicLight) * MAX_DYNAMIC_LIGHTS},
                {giProbeSSBO.buffer, 0, giProbeSSBO.size},
                {exposureSSBO.buffer, 0, exposureSSBO.size},
                {f.terrainNodeSSBO.buffer, 0, sizeof(GpuTerrainNode) * MAX_TERRAIN_NODES},        // binding 12
                {f.decalSSBO.buffer, 0, sizeof(GpuDecalInstance) * MAX_DECALS},                  // binding 13
                {f.rvtFeedbackSSBO.buffer, 0, sizeof(uint32_t) * RVT_FEEDBACK_SLOTS},            // binding 17
                {f.rvtBakeJobsSSBO.buffer, 0, sizeof(GpuRvtBakeJob) * RVT_MAX_BAKES_PER_FRAME},  // binding 18
                {f.oceanInteractorSSBO.buffer, 0, sizeof(GpuOceanInteractorBuffer)}              // binding 26
            };
            VkDescriptorImageInfo ii[17] = {
                {samplerLinearRepeat,   albedoArray.view,         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 6
                {samplerLinearRepeat,   normalArray.view,         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 7
                {samplerLinearRepeat,   ormArray.view,            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 8
                {samplerLinearRepeat,   blueNoiseTex.view,        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 9
                {samplerCubeLinear,     interiorCube.view,        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 10
                {samplerAnisoClamp,     terrainHeightmapTex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 11
                {samplerNearestClamp,   rvtPageTable.view,        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 14
                {samplerAnisoClamp,     rvtPhysAlbedo.view,       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 15 (16x AF!)
                {samplerAnisoClamp,     rvtPhysNormalRough.view,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 16 (16x AF!)
                {samplerLinearRepeat3D, cloudShapeTex3D.view,     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 19
                {samplerLinearRepeat3D, cloudDetailTex3D.view,    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 20
                {samplerLinearRepeat3D, cloudWeatherTex2D.view,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 21
                {samplerAnisoClamp,     wetnessMapTex.view,       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 22
                {samplerLinearRepeat3D, oceanDispArray.view,      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 23
                {samplerLinearRepeat3D, oceanNormFoamArray.view,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 24
                {samplerLinearClamp,    oceanRippleCurr.view,     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // binding 25
                {samplerLinearRepeat,   assetAlbedoArray.view,    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}  // binding 27 (16x AF!)
            };

            std::array<VkWriteDescriptorSet, 28> writes{};
            for (uint32_t b = 0; b < 6; ++b) {
                writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[b].dstSet = f.set0;
                writes[b].dstBinding = b;
                writes[b].descriptorCount = 1;
                writes[b].descriptorType = (b <= 1) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[b].pBufferInfo = &bi[b];
            }
            for (uint32_t t = 0; t < 6; ++t) {
                writes[6 + t].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[6 + t].dstSet = f.set0;
                writes[6 + t].dstBinding = 6 + t;
                writes[6 + t].descriptorCount = 1;
                writes[6 + t].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[6 + t].pImageInfo = &ii[t];
            }
            for (uint32_t sb = 0; sb < 2; ++sb) {
                writes[12 + sb].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[12 + sb].dstSet = f.set0;
                writes[12 + sb].dstBinding = 12 + sb;
                writes[12 + sb].descriptorCount = 1;
                writes[12 + sb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[12 + sb].pBufferInfo = &bi[6 + sb];
            }
            for (uint32_t rt = 0; rt < 3; ++rt) {
                writes[14 + rt].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[14 + rt].dstSet = f.set0;
                writes[14 + rt].dstBinding = 14 + rt;
                writes[14 + rt].descriptorCount = 1;
                writes[14 + rt].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[14 + rt].pImageInfo = &ii[6 + rt];
            }
            for (uint32_t rsb = 0; rsb < 2; ++rsb) {
                writes[17 + rsb].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[17 + rsb].dstSet = f.set0;
                writes[17 + rsb].dstBinding = 17 + rsb;
                writes[17 + rsb].descriptorCount = 1;
                writes[17 + rsb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[17 + rsb].pBufferInfo = &bi[8 + rsb];
            }
            for (uint32_t ct = 0; ct < 7; ++ct) {
                writes[19 + ct].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[19 + ct].dstSet = f.set0;
                writes[19 + ct].dstBinding = 19 + ct;
                writes[19 + ct].descriptorCount = 1;
                writes[19 + ct].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[19 + ct].pImageInfo = &ii[9 + ct];
            }
            writes[26].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[26].dstSet = f.set0;
            writes[26].dstBinding = 26;
            writes[26].descriptorCount = 1;
            writes[26].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[26].pBufferInfo = &bi[10];
            writes[27].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[27].dstSet = f.set0;
            writes[27].dstBinding = 27;
            writes[27].descriptorCount = 1;
            writes[27].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[27].pImageInfo = &ii[16];
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }

        // Allocate reusable Set 1 / Set 2 / Bloom descriptor sets (updated whenever targets are created/resized)
        set1Decal = allocSet(set1SceneLayout);
        set1SsaoGen = allocSet(set1SceneLayout);
        set1SsaoBlur = allocSet(set1SceneLayout);
        set1Deferred = allocSet(set1SceneLayout);
        set1Ssr = allocSet(set1SceneLayout);
        set1Cloud[0] = allocSet(set1SceneLayout);
        set1Cloud[1] = allocSet(set1SceneLayout);
        set1Volumetric[0] = allocSet(set1SceneLayout);
        set1Volumetric[1] = allocSet(set1SceneLayout);
        set1Water = allocSet(set1SceneLayout);
        set1Taa[0] = allocSet(set1SceneLayout);
        set1Taa[1] = allocSet(set1SceneLayout);
        set1PostFx[0] = allocSet(set1SceneLayout);
        set1PostFx[1] = allocSet(set1SceneLayout);
        set1EnvRawRead = allocSet(set1SceneLayout);

        set2EnvProbe = allocSet(set2ComputeLayout);
        set2SsaoRaw = allocSet(set2ComputeLayout);
        set2SsaoBlur = allocSet(set2ComputeLayout);
        set2RvtBake = allocSet(set2ComputeLayout);
        set2CloudShape3D = allocSet(set2ComputeLayout);
        set2CloudDetail3D = allocSet(set2ComputeLayout);
        set2WeatherWetness = allocSet(set2ComputeLayout);
        set2OceanFft = allocSet(set2OceanLayout);
        set2OceanNormals = allocSet(set2OceanLayout);
        set2OceanRipple = allocSet(set2ComputeLayout);
        for (uint32_t m = 0; m < ENV_PROBE_MIP_LEVELS; ++m) {
            set2EnvPrefilterMip[m] = allocSet(set2ComputeLayout);
        }

        set1BloomFromTaa[0] = allocSet(set1BloomLayout);
        set1BloomFromTaa[1] = allocSet(set1BloomLayout);
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            set1BloomFromMip[i] = allocSet(set1BloomLayout);
        }

        return true;
    }

    // ========================================================================
    // Swapchain & Resize-Dependent Render Targets
    // ========================================================================
    bool createSwapchain() {
        if (headless) {
            swapchainFormat = VK_FORMAT_R8G8B8A8_UNORM;
            swapchainExtent = {std::max(1u, width), std::max(1u, height)};
            width = swapchainExtent.width;
            height = swapchainExtent.height;

            offscreenTargets.resize(MAX_FRAMES_IN_FLIGHT);
            swapchainImages.resize(MAX_FRAMES_IN_FLIGHT, VK_NULL_HANDLE);
            swapchainImageViews.resize(MAX_FRAMES_IN_FLIGHT, VK_NULL_HANDLE);
            swapchainLayouts.assign(MAX_FRAMES_IN_FLIGHT, VK_IMAGE_LAYOUT_UNDEFINED);
            swapchainRenderFinished.clear();

            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
                if (!createImage(width, height, 1, swapchainFormat,
                                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, offscreenTargets[i], 1)) {
                    return false;
                }
                swapchainImages[i] = offscreenTargets[i].image;
                swapchainImageViews[i] = offscreenTargets[i].view;
            }
            const VkDeviceSize readbackBytes = VkDeviceSize(width) * VkDeviceSize(height) * 4u;
            if (!createBuffer(readbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              offscreenReadbackBuf, true)) {
                return false;
            }
            hasCapturedFrame = false;
            logMsg("Created headless offscreen render targets (" + std::to_string(width) + "x" +
                   std::to_string(height) + " RGBA8_UNORM x" + std::to_string(MAX_FRAMES_IN_FLIGHT) +
                   " + host-visible readback staging buffer).");
            return true;
        }

        VkSurfaceCapabilitiesKHR caps{};
        if (!vkCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps), "getSurfaceCaps")) {
            return false;
        }
        uint32_t fmtCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fmtCount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(fmtCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fmtCount, formats.data());

        VkSurfaceFormatKHR chosenFmt = formats[0];
        for (const auto& f : formats) {
            if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
                f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                chosenFmt = f;
                if (f.format == VK_FORMAT_B8G8R8A8_UNORM) break;
            }
        }
        swapchainFormat = chosenFmt.format;

        uint32_t pmCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &pmCount, nullptr);
        std::vector<VkPresentModeKHR> modes(pmCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &pmCount, modes.data());
        VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
        for (auto m : modes) {
            if (m == VK_PRESENT_MODE_MAILBOX_KHR) {
                chosenMode = m;
                break;
            }
        }

        if (caps.currentExtent.width != UINT32_MAX) {
            swapchainExtent = caps.currentExtent;
        } else {
            swapchainExtent.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
            swapchainExtent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (swapchainExtent.width == 0 || swapchainExtent.height == 0) {
            return false;
        }
        width = swapchainExtent.width;
        height = swapchainExtent.height;

        uint32_t imgCount = caps.minImageCount + 1;
        if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) {
            imgCount = caps.maxImageCount;
        }

        VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sci.surface = surface;
        sci.minImageCount = imgCount;
        sci.imageFormat = chosenFmt.format;
        sci.imageColorSpace = chosenFmt.colorSpace;
        sci.imageExtent = swapchainExtent;
        sci.imageArrayLayers = 1;
        swapchainSupportsTransferSrc = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         (swapchainSupportsTransferSrc ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
        uint32_t qFamilies[2] = {graphicsQueueFamily, presentQueueFamily};
        if (graphicsQueueFamily != presentQueueFamily) {
            sci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            sci.queueFamilyIndexCount = 2;
            sci.pQueueFamilyIndices = qFamilies;
        } else {
            sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        }
        sci.preTransform = caps.currentTransform;
        sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sci.presentMode = chosenMode;
        sci.clipped = VK_TRUE;

        if (!vkCheck(vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain), "vkCreateSwapchainKHR")) return false;

        uint32_t scCount = 0;
        vkGetSwapchainImagesKHR(device, swapchain, &scCount, nullptr);
        swapchainImages.resize(scCount);
        vkGetSwapchainImagesKHR(device, swapchain, &scCount, swapchainImages.data());
        swapchainImageViews.resize(scCount, VK_NULL_HANDLE);
        swapchainLayouts.assign(scCount, VK_IMAGE_LAYOUT_UNDEFINED);
        swapchainRenderFinished.resize(scCount, VK_NULL_HANDLE);
        VkSemaphoreCreateInfo semCI{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};

        for (uint32_t i = 0; i < scCount; ++i) {
            VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            ivci.image = swapchainImages[i];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = swapchainFormat;
            ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ivci.subresourceRange.levelCount = 1;
            ivci.subresourceRange.layerCount = 1;
            if (!vkCheck(vkCreateImageView(device, &ivci, nullptr, &swapchainImageViews[i]), "swapchainImageView")) {
                return false;
            }
            if (!vkCheck(vkCreateSemaphore(device, &semCI, nullptr, &swapchainRenderFinished[i]), "swapchainRenderFinished")) {
                return false;
            }
        }
        // Allocate host-visible readback staging buffer for instant windowed bug-report screenshots!
        if (swapchainSupportsTransferSrc) {
            const VkDeviceSize readbackBytes = VkDeviceSize(width) * VkDeviceSize(height) * 4u;
            if (!createBuffer(readbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              offscreenReadbackBuf, true)) {
                logMsg("WARNING: Failed to allocate windowed screenshot readback buffer; in-game screenshot capture disabled.");
            }
        }
        hasCapturedFrame = false;
        return true;
    }

    void destroySwapchainOnly() {
        destroyBuffer(offscreenReadbackBuf);
        hasCapturedFrame = false;
        if (headless) {
            for (auto& img : offscreenTargets) {
                destroyImage(img);
            }
            offscreenTargets.clear();
            swapchainImageViews.clear();
            swapchainImages.clear();
            swapchainLayouts.clear();
            swapchainRenderFinished.clear();
            return;
        }
        for (auto s : swapchainRenderFinished) {
            if (s) vkDestroySemaphore(device, s, nullptr);
        }
        swapchainRenderFinished.clear();
        for (auto v : swapchainImageViews) {
            if (v) vkDestroyImageView(device, v, nullptr);
        }
        swapchainImageViews.clear();
        swapchainImages.clear();
        swapchainLayouts.clear();
        if (swapchain) {
            vkDestroySwapchainKHR(device, swapchain, nullptr);
            swapchain = VK_NULL_HANDLE;
        }
    }

    bool createScreenRenderTargets() {
        const uint32_t w = swapchainExtent.width;
        const uint32_t h = swapchainExtent.height;
        const VkImageUsageFlags colorSampled = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        const VkImageUsageFlags storageSampled = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

        if (!createImage(w, h, 1, VK_FORMAT_R8G8B8A8_UNORM, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, gbufAlbedo)) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, gbufNormal)) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R8G8B8A8_UNORM, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, gbufMaterial)) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16G16_SFLOAT, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, gbufVelocity)) return false;

        if (!createImage(w, h, 1, VK_FORMAT_D32_SFLOAT,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, depthTex)) return false;

        if (!createImage(w, h, 1, VK_FORMAT_D32_SFLOAT,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, sceneDepthCopy)) return false;

        if (!createImage(w, h, 1, VK_FORMAT_R16_SFLOAT, storageSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, ssaoRaw)) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16_SFLOAT, storageSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, ssaoBlur)) return false;

        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, ssrTex)) return false;
        const uint32_t cw = std::max(1u, w / 2u);
        const uint32_t ch = std::max(1u, h / 2u);
        if (!createImage(cw, ch, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, cloudHistory[0])) return false;
        if (!createImage(cw, ch, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, cloudHistory[1])) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, hdrLit)) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, hdrComposite)) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, taaHistory[0])) return false;
        if (!createImage(w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, taaHistory[1])) return false;

        uint32_t bw = std::max(1u, w / 2);
        uint32_t bh = std::max(1u, h / 2);
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            if (!createImage(bw, bh, 1, VK_FORMAT_R16G16B16A16_SFLOAT, colorSampled,
                             VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, bloomMip[i])) return false;
            bw = std::max(1u, bw / 2);
            bh = std::max(1u, bh / 2);
        }

        // Clear TAA & Cloud history buffers & initialize all sampled targets into valid SHADER_READ_ONLY_OPTIMAL layout
        VkCommandBuffer cmd = beginOneTimeCommands();
        if (!cmd) return false;
        VkClearColorValue zeroClear{};
        VkClearColorValue cloudClear{};
        cloudClear.float32[3] = 1.0f; // transmittance = 1.0 (clear sky)
        VkImageSubresourceRange subRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (int i = 0; i < 2; ++i) {
            transitionImage(cmd, taaHistory[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdClearColorImage(cmd, taaHistory[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClear, 1, &subRange);
            transitionImage(cmd, taaHistory[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

            transitionImage(cmd, cloudHistory[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdClearColorImage(cmd, cloudHistory[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cloudClear, 1, &subRange);
            transitionImage(cmd, cloudHistory[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            transitionImage(cmd, bloomMip[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        if (!endOneTimeCommands(cmd)) return false;

        taaHistoryValid = false;
        cloudHistoryValid = false;
        hasPrevViewProj = false;
        updateAllRenderTargetDescriptors();
        return true;
    }

    void destroyScreenRenderTargets() {
        destroyImage(gbufAlbedo);
        destroyImage(gbufNormal);
        destroyImage(gbufMaterial);
        destroyImage(gbufVelocity);
        destroyImage(depthTex);
        destroyImage(sceneDepthCopy);
        destroyImage(ssaoRaw);
        destroyImage(ssaoBlur);
        destroyImage(ssrTex);
        destroyImage(cloudHistory[0]);
        destroyImage(cloudHistory[1]);
        destroyImage(hdrLit);
        destroyImage(hdrComposite);
        destroyImage(taaHistory[0]);
        destroyImage(taaHistory[1]);
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            destroyImage(bloomMip[i]);
        }
    }

    void writeSceneSet1(VkDescriptorSet dst,
                        VkImageView depthView,
                        VkImageView ssaoView,
                        VkImageView ssssView,
                        VkImageView hdrSceneView,
                        VkImageView ssrView,
                        VkImageView taaHistView,
                        VkImageView bloomView) {
        VkDescriptorImageInfo infos[13] = {
            {samplerNearestClamp, gbufAlbedo.view,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 0
            {samplerNearestClamp, gbufNormal.view,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 1
            {samplerNearestClamp, gbufMaterial.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 2
            {samplerNearestClamp, gbufVelocity.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 3
            {samplerNearestClamp, depthView,         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 4
            {samplerShadow,       csmShadowMap.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 5
            {samplerLinearClamp,  ssaoView,          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 6
            {samplerLinearClamp,  ssssView,          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 7
            {samplerLinearClamp,  hdrSceneView,      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 8
            {samplerLinearClamp,  ssrView,           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 9
            {samplerLinearClamp,  taaHistView,       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 10
            {samplerLinearClamp,  bloomView,         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 11
            {samplerCubeLinear,   envProbeCube.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}  // 12
        };
        std::array<VkWriteDescriptorSet, 13> writes{};
        for (uint32_t i = 0; i < 13; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = dst;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }

    void writeComputeSet2(VkDescriptorSet dst, VkImageView r16fView, VkImageView envArrayView) {
        VkDescriptorImageInfo infos[2] = {
            {VK_NULL_HANDLE, r16fView,     VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, envArrayView, VK_IMAGE_LAYOUT_GENERAL}
        };
        VkWriteDescriptorSet writes[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = dst;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[i].pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    }

    void writeBloomSet1(VkDescriptorSet dst, VkImageView srcView) {
        VkDescriptorImageInfo info{samplerLinearClamp, srcView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = dst;
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &info;
        vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
    }

    void updateAllRenderTargetDescriptors() {
        VkImageView wht = dummyWhiteTex.view;
        VkImageView blk = dummyBlackTex.view;

        // Hazard-free Deferred Decal Set 1: binds dummy textures to 0..3 (never samples active G-Buffer MRTs!) and sceneDepthCopy to binding 4
        {
            VkDescriptorImageInfo decInfos[13] = {
                {samplerNearestClamp, wht,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 0
                {samplerNearestClamp, wht,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 1
                {samplerNearestClamp, wht,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 2
                {samplerNearestClamp, blk,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 3
                {samplerNearestClamp, sceneDepthCopy.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 4 (copied depth!)
                {samplerShadow,       csmShadowMap.view,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 5
                {samplerLinearClamp,  wht,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 6
                {samplerLinearClamp,  wht,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 7
                {samplerLinearClamp,  blk,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 8
                {samplerLinearClamp,  blk,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 9
                {samplerLinearClamp,  blk,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 10
                {samplerLinearClamp,  blk,                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, // 11
                {samplerCubeLinear,   envProbeCube.view,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}  // 12
            };
            std::array<VkWriteDescriptorSet, 13> dw{};
            for (uint32_t i = 0; i < 13; ++i) {
                dw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                dw[i].dstSet = set1Decal;
                dw[i].dstBinding = i;
                dw[i].descriptorCount = 1;
                dw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                dw[i].pImageInfo = &decInfos[i];
            }
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(dw.size()), dw.data(), 0, nullptr);
        }

        writeSceneSet1(set1SsaoGen,        depthTex.view, wht,           wht,                   blk,               blk,         blk,                blk);
        writeSceneSet1(set1SsaoBlur,       depthTex.view, ssaoRaw.view,  wht,                   blk,               blk,         blk,                blk);
        writeSceneSet1(set1Deferred,       depthTex.view, ssaoBlur.view, wht,                   blk,               blk,         blk,                blk);
        writeSceneSet1(set1Ssr,            depthTex.view, ssaoBlur.view, wht,                   hdrLit.view,       blk,         blk,                blk);
        // Temporal Volumetric Clouds: curr=0 reads prev=1 on binding 7; curr=1 reads prev=0 on binding 7
        writeSceneSet1(set1Cloud[0],       depthTex.view, ssaoBlur.view, cloudHistory[1].view,  blk,               blk,         blk,                blk);
        writeSceneSet1(set1Cloud[1],       depthTex.view, ssaoBlur.view, cloudHistory[0].view,  blk,               blk,         blk,                blk);
        // Volumetric Sky & Fog: reads freshly rendered cloudHistory[curr] on binding 7
        writeSceneSet1(set1Volumetric[0],  depthTex.view, ssaoBlur.view, cloudHistory[0].view,  hdrLit.view,       ssrTex.view, blk,                blk);
        writeSceneSet1(set1Volumetric[1],  depthTex.view, ssaoBlur.view, cloudHistory[1].view,  hdrLit.view,       ssrTex.view, blk,                blk);
        writeSceneSet1(set1Water,          sceneDepthCopy.view, ssaoBlur.view, wht,             hdrLit.view,       ssrTex.view, blk,                blk);

        // TAA: curr=0 reads prev=1; curr=1 reads prev=0
        writeSceneSet1(set1Taa[0],         depthTex.view, ssaoBlur.view, wht,                   hdrComposite.view, ssrTex.view, taaHistory[1].view, blk);
        writeSceneSet1(set1Taa[1],         depthTex.view, ssaoBlur.view, wht,                   hdrComposite.view, ssrTex.view, taaHistory[0].view, blk);

        // AutoExposure & PostFX: binds taaHistory[curr] + cloudHistory[curr] (for F12 Debug View 16) + bloomMip[0]
        writeSceneSet1(set1PostFx[0],      depthTex.view, ssaoBlur.view, cloudHistory[0].view,  taaHistory[0].view, ssrTex.view, taaHistory[0].view, bloomMip[0].view);
        writeSceneSet1(set1PostFx[1],      depthTex.view, ssaoBlur.view, cloudHistory[1].view,  taaHistory[1].view, ssrTex.view, taaHistory[1].view, bloomMip[0].view);

        // Prefilter source Set 1: override binding 12 (uEnvProbeCube) to read envProbeRaw (512^2x6 mipmapped 3D capture!)
        writeSceneSet1(set1EnvRawRead, depthTex.view, wht, wht, blk, blk, blk, blk);
        {
            VkDescriptorImageInfo rawCubeInfo{samplerCubeLinear, envProbeRaw.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set1EnvRawRead;
            w.dstBinding = 12;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &rawCubeInfo;
            vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        }

        // Compute Set 2 storage images
        writeComputeSet2(set2EnvProbe, ssaoRaw.view, envProbeMipStorageViews[0]);
        writeComputeSet2(set2SsaoRaw,  ssaoRaw.view, envProbeMipStorageViews[0]);
        writeComputeSet2(set2SsaoBlur, ssaoBlur.view, envProbeMipStorageViews[0]);
        writeComputeSet2(set2RvtBake,  rvtPhysAlbedo.view, rvtPhysNormalRough.view);
        writeComputeSet2(set2CloudShape3D,   cloudShapeTex3D.view,  cloudDetailTex3D.view);
        writeComputeSet2(set2CloudDetail3D,  cloudDetailTex3D.view, cloudShapeTex3D.view);
        writeComputeSet2(set2WeatherWetness, cloudWeatherTex2D.view, wetnessMapTex.view);
        writeComputeSet2(set2OceanRipple,    oceanRipplePrev.view, oceanRippleCurr.view);
        {
            auto writeOceanSet2 = [&](VkDescriptorSet dst, VkImageView v0, VkImageView v1, VkImageView v2, VkImageView v3) {
                VkDescriptorImageInfo infos[4] = {
                    {VK_NULL_HANDLE, v0, VK_IMAGE_LAYOUT_GENERAL},
                    {VK_NULL_HANDLE, v1, VK_IMAGE_LAYOUT_GENERAL},
                    {VK_NULL_HANDLE, v2, VK_IMAGE_LAYOUT_GENERAL},
                    {VK_NULL_HANDLE, v3, VK_IMAGE_LAYOUT_GENERAL}
                };
                VkWriteDescriptorSet writes[4]{};
                for (uint32_t i = 0; i < 4; ++i) {
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = dst;
                    writes[i].dstBinding = i;
                    writes[i].descriptorCount = 1;
                    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                    writes[i].pImageInfo = &infos[i];
                }
                vkUpdateDescriptorSets(device, 4, writes, 0, nullptr);
            };
            writeOceanSet2(set2OceanFft,     oceanH0Tex.view, oceanFftTemp0.view, oceanFftTemp1.view, oceanDispArray.view);
            writeOceanSet2(set2OceanNormals, oceanH0Tex.view, oceanNormFoamMip0View, oceanFftTemp1.view, oceanDispArray.view);
        }
        for (uint32_t m = 0; m < ENV_PROBE_MIP_LEVELS; ++m) {
            writeComputeSet2(set2EnvPrefilterMip[m], ssaoRaw.view, envProbeMipStorageViews[m]);
        }

        // Bloom Set 1 sources
        writeBloomSet1(set1BloomFromTaa[0], taaHistory[0].view);
        writeBloomSet1(set1BloomFromTaa[1], taaHistory[1].view);
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            writeBloomSet1(set1BloomFromMip[i], bloomMip[i].view);
        }
    }

    // ========================================================================
    // Shader Loading & Pipeline Construction (Vulkan 1.3/1.4 Dynamic Rendering)
    // ========================================================================
    VkShaderModule createShaderModule(const std::string& name, uint32_t* lsX = nullptr, uint32_t* lsY = nullptr, uint32_t* lsZ = nullptr) {
        std::vector<uint8_t> bytes;
        std::string foundPath;
        if (!loadShaderBytes(name, bytes, foundPath)) return VK_NULL_HANDLE;
        if (lsX && lsY && lsZ) {
            extractSpirvLocalSize(bytes, *lsX, *lsY, *lsZ);
        }
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = bytes.size();
        ci.pCode = reinterpret_cast<const uint32_t*>(bytes.data());
        VkShaderModule mod = VK_NULL_HANDLE;
        if (!vkCheck(vkCreateShaderModule(device, &ci, nullptr, &mod), ("vkCreateShaderModule(" + name + ")").c_str())) {
            return VK_NULL_HANDLE;
        }
        return mod;
    }

    bool createPipelineLayouts() {
        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_ALL;
        pcr.offset = 0;
        pcr.size = sizeof(PushDraw);

        auto makeLayout = [&](const std::vector<VkDescriptorSetLayout>& sets, bool withPush, VkPipelineLayout& out) {
            VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            plci.setLayoutCount = static_cast<uint32_t>(sets.size());
            plci.pSetLayouts = sets.empty() ? nullptr : sets.data();
            if (withPush) {
                plci.pushConstantRangeCount = 1;
                plci.pPushConstantRanges = &pcr;
            }
            return vkCheck(vkCreatePipelineLayout(device, &plci, nullptr, &out), "vkCreatePipelineLayout");
        };

        if (!makeLayout({set0Layout}, true, layoutSet0Push)) return false;
        if (!makeLayout({set0Layout, set1SceneLayout}, true, layoutSet0Set1Push)) return false;
        if (!makeLayout({set0Layout, set1SceneLayout, set2ComputeLayout}, true, layoutSet0Set1Set2Push)) return false;
        if (!makeLayout({set0Layout, set2ComputeLayout}, true, layoutSet0ComputePush)) return false;
        if (!makeLayout({set0Layout, set2OceanLayout}, true, layoutSet0OceanPush)) return false;
        if (!makeLayout({set0Layout, set1BloomLayout}, true, layoutSet0BloomPush)) return false;
        if (!makeLayout({}, false, layoutEmpty)) return false;
        return true;
    }

    bool createComputePipeline(const std::string& shaderName, VkPipelineLayout layout, ComputePipelineObj& out) {
        out.layout = layout;
        VkShaderModule mod = createShaderModule(shaderName, &out.localSizeX, &out.localSizeY, &out.localSizeZ);
        if (!mod) return false;

        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = mod;
        ci.stage.pName = "main";
        ci.layout = layout;

        bool ok = vkCheck(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &out.pipeline),
                          ("createComputePipeline(" + shaderName + ")").c_str());
        vkDestroyShaderModule(device, mod, nullptr);
        return ok;
    }

    struct GraphicsPipeDesc {
        std::string vertName;
        std::string fragName;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        std::vector<VkFormat> colorFormats;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        bool depthTest = false;
        bool depthWrite = false;
        VkCompareOp depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkCullModeFlags cullMode = VK_CULL_MODE_BACK_BIT;
        VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        VkPolygonMode polygonMode = VK_POLYGON_MODE_FILL;
        bool depthBias = false;
        float depthBiasConst = 1.5f;
        float depthBiasSlope = 2.25f;
        enum class VertexMode { None, Mesh3D, ParticleInstance, Hud2D } vertexMode = VertexMode::None;
        enum class BlendMode { Opaque, Alpha, Additive } blendMode = BlendMode::Opaque;
        std::vector<VkPipelineColorBlendAttachmentState> customBlends;
    };

    bool createGraphicsPipeline(const GraphicsPipeDesc& d, VkPipeline& outPipe) {
        VkShaderModule vertMod = createShaderModule(d.vertName);
        VkShaderModule fragMod = createShaderModule(d.fragName);
        if (!vertMod || !fragMod) {
            if (vertMod) vkDestroyShaderModule(device, vertMod, nullptr);
            if (fragMod) vkDestroyShaderModule(device, fragMod, nullptr);
            return false;
        }

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertMod;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragMod;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding{};
        std::vector<VkVertexInputAttributeDescription> attrs;
        VkPipelineVertexInputStateCreateInfo vis{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};

        if (d.vertexMode == GraphicsPipeDesc::VertexMode::Mesh3D) {
            binding.binding = 0;
            binding.stride = sizeof(Vertex);
            binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
            attrs = {
                {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    static_cast<uint32_t>(offsetof(Vertex, pos))},
                {1, 0, VK_FORMAT_R32G32B32_SFLOAT,    static_cast<uint32_t>(offsetof(Vertex, normal))},
                {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(Vertex, tangent))},
                {3, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<uint32_t>(offsetof(Vertex, uv))},
                {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(Vertex, color))},
                {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(Vertex, boneData))}
            };
            vis.vertexBindingDescriptionCount = 1;
            vis.pVertexBindingDescriptions = &binding;
            vis.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
            vis.pVertexAttributeDescriptions = attrs.data();
        } else if (d.vertexMode == GraphicsPipeDesc::VertexMode::ParticleInstance) {
            binding.binding = 0;
            binding.stride = sizeof(ParticleVertex);
            binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
            attrs = {
                {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    static_cast<uint32_t>(offsetof(ParticleVertex, pos))},
                {1, 0, VK_FORMAT_R32_SFLOAT,          static_cast<uint32_t>(offsetof(ParticleVertex, size))},
                {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(ParticleVertex, color))},
                {3, 0, VK_FORMAT_R32_SFLOAT,          static_cast<uint32_t>(offsetof(ParticleVertex, type))}
            };
            vis.vertexBindingDescriptionCount = 1;
            vis.pVertexBindingDescriptions = &binding;
            vis.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
            vis.pVertexAttributeDescriptions = attrs.data();
        } else if (d.vertexMode == GraphicsPipeDesc::VertexMode::Hud2D) {
            binding.binding = 0;
            binding.stride = sizeof(HudVertex);
            binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
            attrs = {
                {0, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<uint32_t>(offsetof(HudVertex, posNDC))},
                {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(HudVertex, color))}
            };
            vis.vertexBindingDescriptionCount = 1;
            vis.pVertexBindingDescriptions = &binding;
            vis.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
            vis.pVertexAttributeDescriptions = attrs.data();
        }

        VkPipelineInputAssemblyStateCreateInfo ias{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vps.viewportCount = 1;
        vps.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = d.polygonMode;
        rs.cullMode = d.cullMode;
        rs.frontFace = d.frontFace;
        rs.lineWidth = 1.0f;
        rs.depthBiasEnable = d.depthBias ? VK_TRUE : VK_FALSE;
        rs.depthBiasConstantFactor = d.depthBias ? d.depthBiasConst : 0.0f;
        rs.depthBiasSlopeFactor = d.depthBias ? d.depthBiasSlope : 0.0f;

        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = d.depthTest ? VK_TRUE : VK_FALSE;
        ds.depthWriteEnable = d.depthWrite ? VK_TRUE : VK_FALSE;
        ds.depthCompareOp = d.depthCompare;

        std::vector<VkPipelineColorBlendAttachmentState> blendAtts(d.colorFormats.size());
        if (d.customBlends.size() == d.colorFormats.size()) {
            blendAtts = d.customBlends;
        } else {
            for (auto& ba : blendAtts) {
                ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                if (d.blendMode == GraphicsPipeDesc::BlendMode::Alpha) {
                    ba.blendEnable = VK_TRUE;
                    ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                    ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    ba.colorBlendOp = VK_BLEND_OP_ADD;
                    ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                    ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    ba.alphaBlendOp = VK_BLEND_OP_ADD;
                } else if (d.blendMode == GraphicsPipeDesc::BlendMode::Additive) {
                    ba.blendEnable = VK_TRUE;
                    ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                    ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                    ba.colorBlendOp = VK_BLEND_OP_ADD;
                    ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                    ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                    ba.alphaBlendOp = VK_BLEND_OP_ADD;
                } else {
                    ba.blendEnable = VK_FALSE;
                }
            }
        }

        VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cbs.attachmentCount = static_cast<uint32_t>(blendAtts.size());
        cbs.pAttachments = blendAtts.empty() ? nullptr : blendAtts.data();

        VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyns{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyns.dynamicStateCount = 2;
        dyns.pDynamicStates = dynStates;

        VkPipelineRenderingCreateInfo rendInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendInfo.colorAttachmentCount = static_cast<uint32_t>(d.colorFormats.size());
        rendInfo.pColorAttachmentFormats = d.colorFormats.empty() ? nullptr : d.colorFormats.data();
        rendInfo.depthAttachmentFormat = d.depthFormat;

        VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gpci.pNext = &rendInfo;
        gpci.stageCount = 2;
        gpci.pStages = stages;
        gpci.pVertexInputState = &vis;
        gpci.pInputAssemblyState = &ias;
        gpci.pViewportState = &vps;
        gpci.pRasterizationState = &rs;
        gpci.pMultisampleState = &ms;
        gpci.pDepthStencilState = &ds;
        gpci.pColorBlendState = &cbs;
        gpci.pDynamicState = &dyns;
        gpci.layout = d.layout;

        bool ok = vkCheck(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr, &outPipe),
                          ("createGraphicsPipeline(" + d.vertName + "+" + d.fragName + ")").c_str());
        vkDestroyShaderModule(device, vertMod, nullptr);
        vkDestroyShaderModule(device, fragMod, nullptr);
        return ok;
    }

    bool createAllPipelines() {
        if (!createPipelineLayouts()) return false;

        // Compute pipelines
        if (!createComputePipeline("cloud_lut_gen.comp",       layoutSet0ComputePush,  pipeCloudLutGen)) return false;
        if (!createComputePipeline("weather_wetness_gen.comp", layoutSet0ComputePush,  pipeWeatherWetnessGen)) return false;
        if (!createComputePipeline("ocean_fft_init.comp",      layoutSet0OceanPush,    pipeOceanFftInit)) return false;
        if (!createComputePipeline("ocean_fft_step.comp",      layoutSet0OceanPush,    pipeOceanFftStep)) return false;
        if (!createComputePipeline("ocean_fft_normals.comp",   layoutSet0OceanPush,    pipeOceanFftNormals)) return false;
        if (!createComputePipeline("ocean_ripple_sim.comp",    layoutSet0ComputePush,  pipeOceanRippleSim)) return false;
        if (!createComputePipeline("rvt_bake_tile.comp",       layoutSet0ComputePush,  pipeRvtBakeTile)) return false;
        if (!createComputePipeline("gi_sky_probes.comp",    layoutSet0Push,         pipeGiSkyProbes)) return false;
        if (!createComputePipeline("env_prefilter.comp",    layoutSet0Set1Set2Push, pipeEnvPrefilter)) return false;
        if (!createComputePipeline("ssao.comp",             layoutSet0Set1Set2Push, pipeSsao)) return false;
        if (!createComputePipeline("ssao_blur.comp",        layoutSet0Set1Set2Push, pipeSsaoBlur)) return false;
        if (!createComputePipeline("csm_depth_reduce.comp", layoutSet0Set1Push,     pipeCsmDepthReduce)) return false;
        if (!createComputePipeline("auto_exposure.comp",    layoutSet0Set1Push,     pipeAutoExposure)) return false;

        // 0. Live 512x512 3D Reflection Probe Cubemap Capture (Sky + 3D City Forward HDR)
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "probe_sky.frag";
            d.layout = layoutSet0Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = false;
            d.depthWrite = false;
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeProbeSky)) return false;
        }
        {
            GraphicsPipeDesc d;
            d.vertName = "probe_capture.vert";
            d.fragName = "probe_capture.frag";
            d.layout = layoutSet0Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_BACK_BIT;
            d.frontFace = VK_FRONT_FACE_CLOCKWISE; // X-flipped cubemap projection matches Vulkan face handedness
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            if (!createGraphicsPipeline(d, pipeProbeCapture)) return false;
        }
        {
            GraphicsPipeDesc d;
            d.vertName = "terrain_probe.vert";
            d.fragName = "terrain_probe.frag";
            d.layout = layoutSet0Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_BACK_BIT;
            d.frontFace = VK_FRONT_FACE_CLOCKWISE;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            if (!createGraphicsPipeline(d, pipeTerrainProbe)) return false;
        }

        // 1. Shadow CSM (Geometry + CDLOD Quadtree Terrain)
        {
            GraphicsPipeDesc d;
            d.vertName = "shadow_csm.vert";
            d.fragName = "shadow_csm.frag";
            d.layout = layoutSet0Push;
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_NONE;
            d.depthBias = true;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            if (!createGraphicsPipeline(d, pipeShadowCsm)) return false;
        }
        {
            GraphicsPipeDesc d;
            d.vertName = "terrain_shadow.vert";
            d.fragName = "shadow_csm.frag";
            d.layout = layoutSet0Push;
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_NONE;
            d.depthBias = true;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            if (!createGraphicsPipeline(d, pipeTerrainShadow)) return false;
        }
        // 2. G-Buffer (4 MRTs + Depth: Geometry + CDLOD Quadtree Terrain)
        {
            GraphicsPipeDesc d;
            d.vertName = "gbuffer.vert";
            d.fragName = "gbuffer.frag";
            d.layout = layoutSet0Push;
            d.colorFormats = {
                VK_FORMAT_R8G8B8A8_UNORM,
                VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_FORMAT_R8G8B8A8_UNORM,
                VK_FORMAT_R16G16_SFLOAT
            };
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_BACK_BIT;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            if (!createGraphicsPipeline(d, pipeGBuffer)) return false;
        }
        {
            GraphicsPipeDesc d;
            d.vertName = "terrain.vert";
            d.fragName = "terrain.frag";
            d.layout = layoutSet0Push;
            d.colorFormats = {
                VK_FORMAT_R8G8B8A8_UNORM,
                VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_FORMAT_R8G8B8A8_UNORM,
                VK_FORMAT_R16G16_SFLOAT
            };
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_BACK_BIT;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            if (!createGraphicsPipeline(d, pipeTerrainGBuffer)) return false;
        }
        // 2b. Deferred G-Buffer Decals (Pass 3b: OBB projection with back-face rendering & exact PBR blending!)
        {
            GraphicsPipeDesc d;
            d.vertName = "decal.vert";
            d.fragName = "decal_albedo_norm.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT};
            d.depthTest = false;
            d.depthWrite = false;
            d.cullMode = VK_CULL_MODE_FRONT_BIT; // Render OBB back faces so decals render even when camera is inside box!
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            VkPipelineColorBlendAttachmentState baRgb{};
            baRgb.blendEnable = VK_TRUE;
            baRgb.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            baRgb.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            baRgb.colorBlendOp = VK_BLEND_OP_ADD;
            baRgb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            baRgb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            baRgb.alphaBlendOp = VK_BLEND_OP_ADD;
            baRgb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
            d.customBlends = {baRgb, baRgb};
            if (!createGraphicsPipeline(d, pipeDecalAlbedoNorm)) return false;
        }
        {
            GraphicsPipeDesc d;
            d.vertName = "decal.vert";
            d.fragName = "decal_pbr.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM};
            d.depthTest = false;
            d.depthWrite = false;
            d.cullMode = VK_CULL_MODE_FRONT_BIT;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            // Att 0: gbufAlbedo.a (AO) via MIN; Att 1: gbufNormal.a (Roughness) via MIN; Att 2: gbufMaterial.r/a (Metallic/Coat) via MAX
            VkPipelineColorBlendAttachmentState baMinA{};
            baMinA.blendEnable = VK_TRUE;
            baMinA.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            baMinA.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            baMinA.colorBlendOp = VK_BLEND_OP_ADD;
            baMinA.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            baMinA.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            baMinA.alphaBlendOp = VK_BLEND_OP_MIN;
            baMinA.colorWriteMask = VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendAttachmentState baMaxRA{};
            baMaxRA.blendEnable = VK_TRUE;
            baMaxRA.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            baMaxRA.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            baMaxRA.colorBlendOp = VK_BLEND_OP_MAX;
            baMaxRA.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            baMaxRA.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            baMaxRA.alphaBlendOp = VK_BLEND_OP_MAX;
            baMaxRA.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_A_BIT;

            d.customBlends = {baMinA, baMinA, baMaxRA};
            if (!createGraphicsPipeline(d, pipeDecalPbrProps)) return false;
        }
        // 3. Deferred Lighting
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "deferred_lighting.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeDeferredLighting)) return false;
        }
        // 4. SSR
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "ssr.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeSsr)) return false;
        }
        // 4b. Half-Res SIGGRAPH Temporal Volumetric Clouds (Nubis / Nubis Evolved / Frostbite Multi-Scattering)
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "volumetric_clouds.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeVolumetricClouds)) return false;
        }
        // 5. Volumetric Sky / Bilateral Cloud Composite / 3D Fog / God Rays
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "volumetric_sky_fog.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeVolumetricSkyFog)) return false;
        }
        // 6. Gerstner Ocean & Harbor Water
        {
            GraphicsPipeDesc d;
            d.vertName = "water.vert";
            d.fragName = "water.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = true;
            d.cullMode = VK_CULL_MODE_NONE;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
            d.blendMode = GraphicsPipeDesc::BlendMode::Alpha;
            if (!createGraphicsPipeline(d, pipeWater)) return false;
        }
        // 7. HDR Billboard Particles
        {
            GraphicsPipeDesc d;
            d.vertName = "particles.vert";
            d.fragName = "particles.frag";
            d.layout = layoutSet0Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.depthFormat = VK_FORMAT_D32_SFLOAT;
            d.depthTest = true;
            d.depthWrite = false;
            d.cullMode = VK_CULL_MODE_NONE;
            d.vertexMode = GraphicsPipeDesc::VertexMode::ParticleInstance;
            d.blendMode = GraphicsPipeDesc::BlendMode::Alpha;
            if (!createGraphicsPipeline(d, pipeParticles)) return false;
        }
        // 8. TAA
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "taa.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeTaa)) return false;
        }
        // 9. Bloom Downsample & Upsample
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "bloom_downsample.frag";
            d.layout = layoutSet0BloomPush;
            d.colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipeBloomDown)) return false;

            d.fragName = "bloom_upsample.frag";
            d.blendMode = GraphicsPipeDesc::BlendMode::Additive;
            if (!createGraphicsPipeline(d, pipeBloomUp)) return false;
        }
        // 10. Post FX (Tonemap + Lens Flare + Vignette -> Swapchain)
        {
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "post_fx.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {swapchainFormat};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipePostFx)) return false;
        }
        // 10b. World Wireframe Pipelines (Mode 1: Pure Wireframe | Mode 2: Dark Magenta Overlay)
        if (fillModeNonSolidSupported) {
            auto buildWirePipe = [&](const char* vertName, VkCullModeFlags cull, VkPipeline& outPipe) -> bool {
                GraphicsPipeDesc d;
                d.vertName = vertName;
                d.fragName = "wireframe.frag";
                d.layout = layoutSet0Push;
                d.colorFormats = {swapchainFormat};
                d.depthFormat = VK_FORMAT_D32_SFLOAT;
                d.depthTest = true;
                d.depthWrite = false;
                d.depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
                d.cullMode = cull;
                d.polygonMode = VK_POLYGON_MODE_LINE;
                d.depthBias = true;
                d.depthBiasConst = -2.5f; // Pull wireframe lines slightly forward so zero Z-fighting with depth buffer
                d.depthBiasSlope = -2.0f;
                d.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
                d.blendMode = GraphicsPipeDesc::BlendMode::Alpha;
                return createGraphicsPipeline(d, outPipe);
            };
            if (!buildWirePipe("wireframe.vert",         VK_CULL_MODE_BACK_BIT, pipeWireMesh)) return false;
            if (!buildWirePipe("wireframe_terrain.vert", VK_CULL_MODE_BACK_BIT, pipeWireTerrain)) return false;
            if (!buildWirePipe("wireframe_water.vert",   VK_CULL_MODE_NONE,     pipeWireWater)) return false;
        }
        // 11. 2D Vector + Bitmap HUD -> Swapchain
        {
            GraphicsPipeDesc d;
            d.vertName = "hud.vert";
            d.fragName = "hud.frag";
            d.layout = layoutEmpty;
            d.colorFormats = {swapchainFormat};
            d.cullMode = VK_CULL_MODE_NONE;
            d.vertexMode = GraphicsPipeDesc::VertexMode::Hud2D;
            d.blendMode = GraphicsPipeDesc::BlendMode::Alpha;
            if (!createGraphicsPipeline(d, pipeHud)) return false;
        }

        return true;
    }

    void destroyPipelines() {
        auto killP = [&](VkPipeline& p) {
            if (p) { vkDestroyPipeline(device, p, nullptr); p = VK_NULL_HANDLE; }
        };
        killP(pipeCloudLutGen.pipeline);
        killP(pipeWeatherWetnessGen.pipeline);
        killP(pipeOceanFftInit.pipeline);
        killP(pipeOceanFftStep.pipeline);
        killP(pipeOceanFftNormals.pipeline);
        killP(pipeOceanRippleSim.pipeline);
        killP(pipeRvtBakeTile.pipeline);
        killP(pipeGiSkyProbes.pipeline);
        killP(pipeEnvPrefilter.pipeline);
        killP(pipeSsao.pipeline);
        killP(pipeSsaoBlur.pipeline);
        killP(pipeCsmDepthReduce.pipeline);
        killP(pipeAutoExposure.pipeline);
        killP(pipeProbeSky);
        killP(pipeProbeCapture);
        killP(pipeTerrainProbe);
        killP(pipeShadowCsm);
        killP(pipeTerrainShadow);
        killP(pipeGBuffer);
        killP(pipeTerrainGBuffer);
        killP(pipeDecalAlbedoNorm);
        killP(pipeDecalPbrProps);
        killP(pipeDeferredLighting);
        killP(pipeSsr);
        killP(pipeVolumetricClouds);
        killP(pipeVolumetricSkyFog);
        killP(pipeWater);
        killP(pipeParticles);
        killP(pipeTaa);
        killP(pipeBloomDown);
        killP(pipeBloomUp);
        killP(pipePostFx);
        killP(pipeWireMesh);
        killP(pipeWireTerrain);
        killP(pipeWireWater);
        killP(pipeHud);

        auto killL = [&](VkPipelineLayout& l) {
            if (l) { vkDestroyPipelineLayout(device, l, nullptr); l = VK_NULL_HANDLE; }
        };
        killL(layoutSet0Push);
        killL(layoutSet0Set1Push);
        killL(layoutSet0Set1Set2Push);
        killL(layoutSet0ComputePush);
        killL(layoutSet0OceanPush);
        killL(layoutSet0BloomPush);
        killL(layoutEmpty);
    }

    bool recreateSwapchainAndTargets() {
        if (width == 0 || height == 0) return false;
        vkDeviceWaitIdle(device);
        const VkFormat prevSwapFmt = swapchainFormat;
        destroyScreenRenderTargets();
        destroySwapchainOnly();
        if (!createSwapchain()) return false;
        if (!createScreenRenderTargets()) return false;
        if (swapchainFormat != prevSwapFmt) {
            // Rebuild swapchain-format-dependent pipelines if surface format changed
            if (pipePostFx)      { vkDestroyPipeline(device, pipePostFx, nullptr);      pipePostFx = VK_NULL_HANDLE; }
            if (pipeWireMesh)    { vkDestroyPipeline(device, pipeWireMesh, nullptr);    pipeWireMesh = VK_NULL_HANDLE; }
            if (pipeWireTerrain) { vkDestroyPipeline(device, pipeWireTerrain, nullptr); pipeWireTerrain = VK_NULL_HANDLE; }
            if (pipeWireWater)   { vkDestroyPipeline(device, pipeWireWater, nullptr);   pipeWireWater = VK_NULL_HANDLE; }
            if (pipeHud)         { vkDestroyPipeline(device, pipeHud, nullptr);         pipeHud = VK_NULL_HANDLE; }
            GraphicsPipeDesc d;
            d.vertName = "fullscreen.vert";
            d.fragName = "post_fx.frag";
            d.layout = layoutSet0Set1Push;
            d.colorFormats = {swapchainFormat};
            d.cullMode = VK_CULL_MODE_NONE;
            if (!createGraphicsPipeline(d, pipePostFx)) return false;

            if (fillModeNonSolidSupported) {
                auto buildWirePipe = [&](const char* vertName, VkCullModeFlags cull, VkPipeline& outPipe) -> bool {
                    GraphicsPipeDesc dw;
                    dw.vertName = vertName;
                    dw.fragName = "wireframe.frag";
                    dw.layout = layoutSet0Push;
                    dw.colorFormats = {swapchainFormat};
                    dw.depthFormat = VK_FORMAT_D32_SFLOAT;
                    dw.depthTest = true;
                    dw.depthWrite = false;
                    dw.depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
                    dw.cullMode = cull;
                    dw.polygonMode = VK_POLYGON_MODE_LINE;
                    dw.depthBias = true;
                    dw.depthBiasConst = -2.5f;
                    dw.depthBiasSlope = -2.0f;
                    dw.vertexMode = GraphicsPipeDesc::VertexMode::Mesh3D;
                    dw.blendMode = GraphicsPipeDesc::BlendMode::Alpha;
                    return createGraphicsPipeline(dw, outPipe);
                };
                if (!buildWirePipe("wireframe.vert",         VK_CULL_MODE_BACK_BIT, pipeWireMesh)) return false;
                if (!buildWirePipe("wireframe_terrain.vert", VK_CULL_MODE_BACK_BIT, pipeWireTerrain)) return false;
                if (!buildWirePipe("wireframe_water.vert",   VK_CULL_MODE_NONE,     pipeWireWater)) return false;
            }

            GraphicsPipeDesc dh;
            dh.vertName = "hud.vert";
            dh.fragName = "hud.frag";
            dh.layout = layoutEmpty;
            dh.colorFormats = {swapchainFormat};
            dh.cullMode = VK_CULL_MODE_NONE;
            dh.vertexMode = GraphicsPipeDesc::VertexMode::Hud2D;
            dh.blendMode = GraphicsPipeDesc::BlendMode::Alpha;
            if (!createGraphicsPipeline(dh, pipeHud)) return false;
        }
        framebufferResized = false;
        return true;
    }

    // ========================================================================
    // Dynamic Rendering Viewport / Scissor Helper
    // ========================================================================
    static void setViewportScissor(VkCommandBuffer cmd, uint32_t w, uint32_t h) {
        VkViewport vp{};
        vp.x = 0.0f;
        vp.y = 0.0f;
        vp.width = static_cast<float>(w);
        vp.height = static_cast<float>(h);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        vkCmdSetViewport(cmd, 0, 1, &vp);

        VkRect2D sc{{0, 0}, {w, h}};
        vkCmdSetScissor(cmd, 0, 1, &sc);
    }

    // ========================================================================
    // Per-Frame UBO, CSM, Instance Batching, Lights & HUD Geometry
    // ========================================================================
    void updateFrameUniformsAndInstances(const CityWorld& city, const GameWorld& game,
                                         const GraphicsSettings& settings, float dt,
                                         FrameData& frame, uint32_t& outWaterInstanceOffset,
                                         uint32_t& outWaterInstanceCount, uint32_t& outParticleCount) {
        const CameraState& cam = game.camera();
        const float aspect = static_cast<float>(swapchainExtent.width) / std::max(1.0f, static_cast<float>(swapchainExtent.height));

        Mat4 view = Mat4::lookAt(cam.position, cam.position + cam.forward, cam.up);
        Mat4 projUnjit = Mat4::perspectiveVulkan(cam.fovY, aspect, cam.nearZ, cam.farZ);

        // Halton(2,3) TAA jitter in Vulkan NDC
        Vec2 jitterNDC{0.0f, 0.0f};
        if (settings.enableTAA) {
            const uint32_t jIdx = (frameCounter % 16u) + 1u;
            jitterNDC.x = (halton(jIdx, 2u) - 0.5f) * 2.0f / static_cast<float>(swapchainExtent.width);
            jitterNDC.y = (halton(jIdx, 3u) - 0.5f) * 2.0f / static_cast<float>(swapchainExtent.height);
        }
        Mat4 proj = projUnjit;
        // Vulkan perspective has w_clip = -z_view, so subtracting jitterNDC from m[8]/m[9] adds +jitterNDC in NDC!
        proj.m[8] -= jitterNDC.x;
        proj.m[9] -= jitterNDC.y;

        Mat4 viewProj = proj * view;
        Mat4 viewProjUnjit = projUnjit * view;
        if (!hasPrevViewProj) {
            prevViewProjUnjittered = viewProjUnjit;
            prevJitterNDC = jitterNDC;
            hasPrevViewProj = true;
        }

        // Dynamic Time-of-Day Sky & Sun
        float tod = std::fmod(settings.timeOfDay, 24.0f);
        if (tod < 0.0f) tod += 24.0f;
        const float sunAngle = ((tod - 6.0f) / 12.0f) * PI;
        const float sunElev = std::sin(sunAngle);
        const float sunHoriz = std::cos(sunAngle);
        const Vec3 sunDir = normalize(Vec3{sunHoriz * 0.88f, sunElev, -0.42f * std::abs(sunHoriz) - 0.28f});

        const float dayT = smoothstep(-0.08f, 0.25f, sunDir.y);
        const float highNoonT = smoothstep(0.18f, 0.65f, sunDir.y);
        const float goldenT = smoothstep(-0.08f, 0.08f, sunDir.y) * (1.0f - smoothstep(0.15f, 0.45f, sunDir.y));

        Vec3 sunColor = lerp(Vec3{1.0f, 0.48f, 0.22f}, Vec3{1.0f, 0.96f, 0.90f}, highNoonT);
        float sunIntensity = lerpf(0.0f, 5.4f, smoothstep(-0.04f, 0.22f, sunDir.y));
        if (sunDir.y < -0.02f) {
            // Subtle cool moon/city night ambience
            sunColor = lerp(sunColor, Vec3{0.35f, 0.48f, 0.78f}, smoothstep(-0.02f, -0.18f, sunDir.y));
            sunIntensity = lerpf(sunIntensity, 0.42f, smoothstep(-0.02f, -0.18f, sunDir.y));
        }

        Vec3 nightZenith{0.014f, 0.024f, 0.056f};
        Vec3 goldenZenith{0.10f, 0.24f, 0.62f};
        Vec3 noonZenith{0.13f, 0.39f, 0.86f};
        Vec3 zenithCol = lerp(nightZenith, lerp(goldenZenith, noonZenith, highNoonT), dayT);

        Vec3 nightHorizon{0.038f, 0.058f, 0.110f};
        Vec3 goldenHorizon{0.96f, 0.49f, 0.24f};
        Vec3 noonHorizon{0.56f, 0.76f, 0.94f};
        Vec3 dayHorizon = lerp(noonHorizon, goldenHorizon, goldenT);
        Vec3 horizonCol = lerp(nightHorizon, dayHorizon, dayT);
        float ambientBoost = lerpf(0.32f, 1.0f, dayT);

        // Weather atmospheric lighting modulation (Foggy coastal marine haze & Rainy overcast storm sky!)
        const float rainAmt = clampf(settings.rainIntensity, 0.0f, 1.0f);
        const float fogAmt  = clampf(settings.fogWeatherBoost, 0.0f, 1.0f);
        const float overcast = clampf(std::max(rainAmt * 0.92f, fogAmt * 0.68f), 0.0f, 1.0f);
        if (overcast > 0.005f) {
            const float skyLuma = lerpf(0.06f, 0.52f, dayT);
            Vec3 fogZenith  = Vec3{0.58f, 0.64f, 0.70f} * skyLuma;
            Vec3 fogHorizon = Vec3{0.76f, 0.80f, 0.84f} * lerpf(0.09f, 0.74f, dayT);
            Vec3 rainZenith  = Vec3{0.24f, 0.30f, 0.38f} * skyLuma;
            Vec3 rainHorizon = Vec3{0.36f, 0.43f, 0.52f} * lerpf(0.07f, 0.62f, dayT);
            Vec3 wZenith  = lerp(fogZenith,  rainZenith,  rainAmt);
            Vec3 wHorizon = lerp(fogHorizon, rainHorizon, rainAmt);
            zenithCol  = lerp(zenithCol,  wZenith,  overcast * 0.85f);
            horizonCol = lerp(horizonCol, wHorizon, overcast * 0.88f);
            sunIntensity *= lerpf(1.0f, 0.26f, overcast);
            sunColor = lerp(sunColor, Vec3{0.76f, 0.82f, 0.90f}, overcast * 0.60f);
        }

        // Upload Dynamic Lights (clamped to MAX_DYNAMIC_LIGHTS)
        const auto& dynLights = game.dynamicLights();
        const uint32_t lightCount = static_cast<uint32_t>(std::min<size_t>(dynLights.size(), MAX_DYNAMIC_LIGHTS));
        auto* gpuLights = static_cast<GpuDynamicLight*>(frame.lightSSBO.mapped);
        for (uint32_t i = 0; i < lightCount; ++i) {
            gpuLights[i].posRadius = dynLights[i].posRadius;
            gpuLights[i].colorIntensity = dynLights[i].colorIntensity;
            gpuLights[i].dirCone = dynLights[i].dirCone;
        }

        // Fill SceneUBO
        SceneUBO ubo{};
        ubo.view = view;
        ubo.proj = proj;
        ubo.viewProj = viewProj;
        ubo.invView = view.inverse();
        ubo.invProj = proj.inverse();
        ubo.invViewProj = viewProj.inverse();
        ubo.prevViewProj = prevViewProjUnjittered;
        ubo.projUnjittered = projUnjit;
        ubo.viewProjUnjittered = viewProjUnjit;

        ubo.cameraPosTime = Vec4(cam.position, game.simTime());
        ubo.sunDirIntensity = Vec4(sunDir, sunIntensity);
        ubo.sunColorTimeOfDay = Vec4(sunColor, tod);
        ubo.skyZenithColor = Vec4(zenithCol, ambientBoost);
        ubo.skyHorizonColor = Vec4(horizonCol, settings.fogDensity);
        ubo.jitterResolution = Vec4(jitterNDC.x, jitterNDC.y,
                                    static_cast<float>(swapchainExtent.width),
                                    static_cast<float>(swapchainExtent.height));
        ubo.prevJitterNearFar = Vec4(prevJitterNDC.x, prevJitterNDC.y, cam.nearZ, cam.farZ);
        ubo.giGridMin = Vec4(-CityWorld::CITY_HALF_EXTENT, 0.0f, -CityWorld::CITY_HALF_EXTENT,
                             (CityWorld::CITY_HALF_EXTENT * 2.0f) / float(GI_GRID_X));
        ubo.giGridMax = Vec4(CityWorld::CITY_HALF_EXTENT, 155.0f, CityWorld::CITY_HALF_EXTENT,
                             155.0f / float(GI_GRID_Y));
        ubo.featureFlags0 = Vec4(
            settings.enableDynamicGI ? 1.0f : 0.0f,
            settings.enableCSM ? 1.0f : 0.0f,
            0.0f,
            settings.enableSSAO ? 1.0f : 0.0f);
        ubo.featureFlags1 = Vec4(
            settings.enableSSR ? 1.0f : 0.0f,
            (settings.enableTAA && taaHistoryValid) ? 1.0f : 0.0f,
            settings.enableVolumetricClouds ? 1.0f : 0.0f,
            settings.enableVolumetricFog ? 1.0f : 0.0f);
        ubo.featureFlags2 = Vec4(
            settings.enableLensFlare ? 1.0f : 0.0f,
            settings.enableAutoExposure ? 1.0f : 0.0f,
            settings.cloudCoverage,
            settings.exposureBias);
        // Update amortized 6-frame live 3D reflection probe anchor & parallax bounding box
        const uint32_t probeFaceToCapture = frameCounter % 6u;
        const float camTerrainH = city.getGroundHeight(cam.position.x, cam.position.z);
        const Vec3 camProbeAnchor{cam.position.x, std::max(cam.position.y + 1.2f, camTerrainH + 2.6f), cam.position.z};
        if (!probeInitialized) {
            pendingProbeOrigin = camProbeAnchor;
            activeProbeOrigin = camProbeAnchor;
        } else if (probeFaceToCapture == 0u) {
            pendingProbeOrigin = camProbeAnchor;
        }

        ubo.boatWakePosDir = game.boatWakeData();
        ubo.probePosRadius = Vec4(activeProbeOrigin, 85.0f);
        ubo.probeBoxMin    = Vec4(activeProbeOrigin.x - 85.0f, activeProbeOrigin.y - 25.0f, activeProbeOrigin.z - 85.0f,
                                  static_cast<float>(ENV_PROBE_MIP_LEVELS - 1u));
        ubo.probeBoxMax    = Vec4(activeProbeOrigin.x + 85.0f, activeProbeOrigin.y + 155.0f, activeProbeOrigin.z + 85.0f, 0.0f);
        ubo.terrainParams  = Vec4(CityWorld::TERRAIN_MIN, CityWorld::TERRAIN_MIN,
                                  CityWorld::TERRAIN_SPAN, 1.0f / CityWorld::TERRAIN_SPAN);
        ubo.weatherParams  = Vec4(clampf(settings.rainIntensity, 0.0f, 1.0f),
                                  clampf(settings.wetness, 0.0f, 1.0f),
                                  clampf(settings.fogWeatherBoost, 0.0f, 1.0f),
                                  clampf(settings.lightningFlash, 0.0f, 1.0f));
        ubo.weatherWind    = Vec4(settings.windSpeedX, settings.windSpeedZ,
                                  clampf(settings.cloudTypeBias, 0.0f, 1.0f),
                                  cloudHistoryValid ? 1.0f : 0.0f);

        // Screen-Space Projected Grid Ocean Projector (Claes Johanson Projected Grid Concept)
        {
            const float yMinPlane = -3.8f;
            const float yMaxPlane =  3.8f;
            const Mat4 invMainVP = viewProjUnjit.inverse();
            Vec3 frustumCorners[8];
            int ci = 0;
            for (int iz = 0; iz < 2; ++iz) {
                const float nz = (iz == 0) ? 0.0f : 1.0f;
                for (int iy = 0; iy < 2; ++iy) {
                    const float ny = (iy == 0) ? -1.0f : 1.0f;
                    for (int ix = 0; ix < 2; ++ix) {
                        const float nx = (ix == 0) ? -1.0f : 1.0f;
                        Vec4 hp = invMainVP * Vec4(nx, ny, nz, 1.0f);
                        frustumCorners[ci++] = (std::abs(hp.w) > 1e-6f) ? (hp.xyz() * (1.0f / hp.w)) : cam.position;
                    }
                }
            }
            static constexpr int kEdges[12][2] = {
                {0,1},{2,3},{4,5},{6,7},
                {0,2},{1,3},{4,6},{5,7},
                {0,4},{1,5},{2,6},{3,7}
            };
            Vec3 projPts[36];
            int projCount = 0;
            for (int i = 0; i < 8; ++i) {
                if (frustumCorners[i].y >= yMinPlane && frustumCorners[i].y <= yMaxPlane) {
                    projPts[projCount++] = Vec3{frustumCorners[i].x, 0.0f, frustumCorners[i].z};
                }
            }
            for (int e = 0; e < 12; ++e) {
                const Vec3& a = frustumCorners[kEdges[e][0]];
                const Vec3& b = frustumCorners[kEdges[e][1]];
                const float dy = b.y - a.y;
                if (std::abs(dy) > 1e-5f) {
                    const float tMax = (yMaxPlane - a.y) / dy;
                    if (tMax >= 0.0f && tMax <= 1.0f && projCount < 36) {
                        Vec3 p = a + (b - a) * tMax;
                        projPts[projCount++] = Vec3{p.x, 0.0f, p.z};
                    }
                    const float tMin = (yMinPlane - a.y) / dy;
                    if (tMin >= 0.0f && tMin <= 1.0f && projCount < 36) {
                        Vec3 p = a + (b - a) * tMin;
                        projPts[projCount++] = Vec3{p.x, 0.0f, p.z};
                    }
                }
            }

            if (projCount == 0) {
                waterProjectedVisible = false;
                ubo.waterRangeMat = Mat4::identity();
            } else {
                waterProjectedVisible = true;
                const float minProjY = yMaxPlane + 2.2f;
                const float liftY = std::max(0.0f, minProjY - cam.position.y);
                Vec3 horizFwd{cam.forward.x, 0.0f, cam.forward.z};
                const float hfLen = horizFwd.length();
                horizFwd = (hfLen > 1e-4f) ? (horizFwd * (1.0f / hfLen)) : Vec3{0.0f, 0.0f, -1.0f};

                // Lift & step projector slightly back so water directly under camera/boat stays inside projector frustum!
                Vec3 pPos = cam.position - horizFwd * (liftY * 1.8f + 3.0f);
                pPos.y = std::max(cam.position.y, minProjY);

                Vec3 pFwd = cam.forward;
                if (pFwd.y > -0.18f) {
                    pFwd = normalize(Vec3{horizFwd.x, -0.18f, horizFwd.z});
                }
                Vec3 pUp = (std::abs(pFwd.y) > 0.96f) ? cam.up : Vec3{0.0f, 1.0f, 0.0f};
                if (std::abs(dot(normalize(pUp), pFwd)) > 0.98f) {
                    pUp = Vec3{0.0f, 0.0f, 1.0f};
                }
                const Mat4 pView = Mat4::lookAt(pPos, pPos + pFwd, pUp);
                const Mat4 pProj = Mat4::perspectiveVulkan(std::min(cam.fovY * 1.18f, 2.30f), aspect, 0.5f, 2200.0f);
                const Mat4 pVP = pProj * pView;

                float ndcMinX =  1.0f, ndcMaxX = -1.0f;
                float ndcMinY =  1.0f, ndcMaxY = -1.0f;
                bool anyInFront = false;
                for (int i = 0; i < projCount; ++i) {
                    Vec4 cp = pVP * Vec4(projPts[i], 1.0f);
                    if (cp.w > 0.05f) {
                        const float nx = cp.x / cp.w;
                        const float ny = cp.y / cp.w;
                        ndcMinX = std::min(ndcMinX, nx);
                        ndcMaxX = std::max(ndcMaxX, nx);
                        ndcMinY = std::min(ndcMinY, ny);
                        ndcMaxY = std::max(ndcMaxY, ny);
                        anyInFront = true;
                    }
                }
                if (!anyInFront) {
                    ndcMinX = -1.0f; ndcMaxX = 1.0f;
                    ndcMinY = -1.0f; ndcMaxY = 1.0f;
                } else {
                    ndcMinX = clampf(ndcMinX - 0.08f, -1.25f, 1.15f);
                    ndcMaxX = clampf(ndcMaxX + 0.08f, -1.15f, 1.25f);
                    ndcMinY = clampf(ndcMinY - 0.03f, -1.18f, 1.15f);
                    ndcMaxY = clampf(ndcMaxY + 0.08f, -1.15f, 1.32f);
                    if (ndcMaxX - ndcMinX < 0.04f) { ndcMinX = -1.0f; ndcMaxX = 1.0f; }
                    if (ndcMaxY - ndcMinY < 0.04f) { ndcMinY = -1.0f; ndcMaxY = 1.0f; }
                }

                Mat4 rangeRemap = Mat4::identity();
                rangeRemap.m[0]  = ndcMaxX - ndcMinX;
                rangeRemap.m[5]  = ndcMaxY - ndcMinY;
                rangeRemap.m[12] = ndcMinX;
                rangeRemap.m[13] = ndcMinY;
                ubo.waterRangeMat = pVP.inverse() * rangeRemap;
            }
        }

        // Camera-anchored, texel-snapped 256x256 Interactive Dynamic Ocean Height Field (160m x 160m, 0.625m/texel)
        {
            constexpr float RIPPLE_SPAN = 160.0f;
            constexpr float RIPPLE_TEXEL = RIPPLE_SPAN / 256.0f; // 0.625m
            const int32_t originTX = static_cast<int32_t>(std::floor((cam.position.x - RIPPLE_SPAN * 0.5f) / RIPPLE_TEXEL));
            const int32_t originTZ = static_cast<int32_t>(std::floor((cam.position.z - RIPPLE_SPAN * 0.5f) / RIPPLE_TEXEL));
            if (!rippleInitialized) {
                prevRippleOriginTX = originTX;
                prevRippleOriginTZ = originTZ;
                rippleShiftX = 0.0f;
                rippleShiftZ = 0.0f;
                rippleInitialized = true;
            } else {
                rippleShiftX = static_cast<float>(originTX - prevRippleOriginTX);
                rippleShiftZ = static_cast<float>(originTZ - prevRippleOriginTZ);
                prevRippleOriginTX = originTX;
                prevRippleOriginTZ = originTZ;
            }
            ubo.oceanRippleParams = Vec4(
                static_cast<float>(originTX) * RIPPLE_TEXEL,
                static_cast<float>(originTZ) * RIPPLE_TEXEL,
                RIPPLE_SPAN,
                1.0f / RIPPLE_SPAN);

            const float stormScale = 1.0f + rainAmt * 0.52f + fogAmt * 0.12f;
            ubo.oceanCascadeParams = Vec4(420.0f, 135.0f, 34.0f, stormScale);

            const auto& oceanObjs = game.oceanInteractors();
            auto* dstOcean = static_cast<GpuOceanInteractorBuffer*>(frame.oceanInteractorSSBO.mapped);
            const uint32_t objCount = static_cast<uint32_t>(std::min<size_t>(oceanObjs.size(), MAX_OCEAN_INTERACTORS));
            dstOcean->count = objCount;
            dstOcean->pad0 = dstOcean->pad1 = dstOcean->pad2 = 0u;
            if (objCount > 0) {
                std::memcpy(dstOcean->items, oceanObjs.data(), objCount * sizeof(GpuOceanInteractor));
            }
        }

        ubo.lightCount = lightCount;
        ubo.frameIndex = frameCounter;
        ubo.debugViewMode = static_cast<uint32_t>(std::clamp(settings.debugViewMode, 0, DEBUG_VIEW_COUNT - 1));

        std::memcpy(frame.sceneUBO.mapped, &ubo, sizeof(SceneUBO));

        prevViewProjUnjittered = viewProjUnjit;
        prevJitterNDC = jitterNDC;

        // Compute 4-Cascade Shadow Map Matrices (4096x4096x4 + GPU Depth-Analysis SDSM + Tight Light-Space Fit!)
        if (exposureSSBO.mapped && frameCounter > 2u) {
            const auto* expRead = reinterpret_cast<const ExposureBuffer*>(exposureSSBO.mapped);
            const float gpuMinZ = expRead->minSceneDepth;
            const float gpuMaxZ = expRead->maxSceneDepth;
            if (std::isfinite(gpuMinZ) && std::isfinite(gpuMaxZ) && gpuMaxZ > gpuMinZ + 2.0f) {
                const float targetNear = clampf(gpuMinZ * 0.85f, cam.nearZ, 16.0f);
                const float targetFar  = clampf(gpuMaxZ * 1.12f, std::max(targetNear + 48.0f, 65.0f), 320.0f);
                const float alpha = clampf(dt * 5.0f, 0.05f, 0.35f);
                sdsmNearSmooth = lerpf(sdsmNearSmooth, targetNear, alpha);
                sdsmFarSmooth  = lerpf(sdsmFarSmooth,  targetFar,  alpha);
            }
            if (std::isfinite(expRead->adaptedExposure) && expRead->adaptedExposure > 0.01f) {
                adaptedExposureEV = std::log2(expRead->adaptedExposure);
            }
        } else {
            sdsmNearSmooth = cam.nearZ;
            sdsmFarSmooth  = 280.0f;
        }

        CascadeUBO csm{};
        const float shadowNear = std::max(cam.nearZ, sdsmNearSmooth);
        const float shadowFar  = std::max(shadowNear + 48.0f, sdsmFarSmooth);
        const float lambda     = 0.88f;
        float splits[MAX_CSM_CASCADES]{};
        for (uint32_t c = 0; c < MAX_CSM_CASCADES; ++c) {
            const float p = static_cast<float>(c + 1) / static_cast<float>(MAX_CSM_CASCADES);
            const float logS = shadowNear * std::pow(shadowFar / shadowNear, p);
            const float uniS = shadowNear + (shadowFar - shadowNear) * p;
            splits[c] = lerpf(uniS, logS, lambda);
        }
        csm.splitDepths = Vec4(splits[0], splits[1], splits[2], splits[3]);

        // Ensure shadow casting light direction stays above horizon to avoid degenerate ortho matrices
        Vec3 lightDir = sunDir;
        if (lightDir.y < 0.14f) {
            if (sunDir.y < -0.05f) {
                lightDir = normalize(Vec3{-sunDir.x, std::max(0.28f, -sunDir.y), -sunDir.z});
            } else {
                lightDir = normalize(Vec3{sunDir.x, 0.14f, sunDir.z});
            }
        }
        const Vec3 refUp = (std::abs(lightDir.y) > 0.95f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, 1.0f, 0.0f};
        const Vec3 lightFwd = normalize(-lightDir);
        const Vec3 lightRight = normalize(cross(lightFwd, refUp));
        const Vec3 lightUp = cross(lightRight, lightFwd);

        for (uint32_t c = 0; c < MAX_CSM_CASCADES; ++c) {
            const float cNear = (c == 0) ? shadowNear : splits[c - 1];
            const float cFar  = splits[c];
            Mat4 sliceProj = Mat4::perspectiveVulkan(cam.fovY, aspect, cNear, cFar);
            Mat4 invSliceVP = (sliceProj * view).inverse();

            Vec3 corners[8];
            Vec3 center{0.0f, 0.0f, 0.0f};
            int k = 0;
            for (int iz = 0; iz < 2; ++iz) {
                const float ndcZ = iz == 0 ? 0.0f : 1.0f;
                for (int iy = 0; iy < 2; ++iy) {
                    const float ndcY = iy == 0 ? -1.0f : 1.0f;
                    for (int ix = 0; ix < 2; ++ix) {
                        const float ndcX = ix == 0 ? -1.0f : 1.0f;
                        corners[k] = invSliceVP.transformPoint(Vec3{ndcX, ndcY, ndcZ});
                        center += corners[k];
                        ++k;
                    }
                }
            }
            center = center * (1.0f / 8.0f);

            // Tight light-space AABB blended conservatively with sphere + discrete 0.5m quantization & texel snapping
            float minLX =  1e30f, maxLX = -1e30f;
            float minLY =  1e30f, maxLY = -1e30f;
            float sphereR = 0.0f;
            for (int i = 0; i < 8; ++i) {
                Vec3 rel = corners[i] - center;
                sphereR = std::max(sphereR, rel.length());
                float lx = dot(rel, lightRight);
                float ly = dot(rel, lightUp);
                minLX = std::min(minLX, lx); maxLX = std::max(maxLX, lx);
                minLY = std::min(minLY, ly); maxLY = std::max(maxLY, ly);
            }
            float aabbR = std::max((maxLX - minLX) * 0.5f, (maxLY - minLY) * 0.5f);
            float radius = lerpf(aabbR, sphereR, 0.35f);
            radius = std::max(6.0f, std::ceil(radius * 2.0f) * 0.5f);

            // Texel-snap cascade center in light basis to eliminate shadow edge swimming
            const float texelSize = (radius * 2.0f) / static_cast<float>(CSM_RESOLUTION);
            const float sx = std::floor(dot(center, lightRight) / texelSize) * texelSize;
            const float sy = std::floor(dot(center, lightUp) / texelSize) * texelSize;
            const float sz = dot(center, lightFwd);
            const Vec3 snappedCenter = lightRight * sx + lightUp * sy + lightFwd * sz;

            const float zBack = radius + 240.0f;
            Mat4 lightView = Mat4::lookAt(snappedCenter + lightDir * zBack, snappedCenter, lightUp);
            Mat4 lightProj = Mat4::orthoVulkan(-radius, radius, -radius, radius, 1.0f, zBack + radius + 220.0f);
            csm.lightViewProj[c] = lightProj * lightView;
        }

        // Compute 6 exact Vulkan cubemap face ViewProj matrices at pendingProbeOrigin (90 deg FOV, X-flipped for Vulkan cube spec)
        {
            Mat4 cubeProj = Mat4::perspectiveVulkan(HALF_PI, 1.0f, 1.2f, 650.0f);
            cubeProj.m[0] = -cubeProj.m[0]; // Match Vulkan samplerCube left-handed interior face convention
            const Vec3 targets[6] = {
                { 1.0f,  0.0f,  0.0f}, // +X
                {-1.0f,  0.0f,  0.0f}, // -X
                { 0.0f,  1.0f,  0.0f}, // +Y
                { 0.0f, -1.0f,  0.0f}, // -Y
                { 0.0f,  0.0f,  1.0f}, // +Z
                { 0.0f,  0.0f, -1.0f}  // -Z
            };
            const Vec3 ups[6] = {
                { 0.0f,  1.0f,  0.0f},
                { 0.0f,  1.0f,  0.0f},
                { 0.0f,  0.0f, -1.0f},
                { 0.0f,  0.0f,  1.0f},
                { 0.0f,  1.0f,  0.0f},
                { 0.0f,  1.0f,  0.0f}
            };
            for (uint32_t f = 0; f < 6u; ++f) {
                Mat4 fv = Mat4::lookAt(pendingProbeOrigin, pendingProbeOrigin + targets[f], ups[f]);
                csm.probeFaceViewProj[f] = cubeProj * fv;
            }
        }
        std::memcpy(frame.cascadeUBO.mapped, &csm, sizeof(CascadeUBO));

        // Select dynamically tessellated 8-level Error & Footprint-Aware CDLOD Quadtree Terrain leaves
        const float vpHeightPx = static_cast<float>(swapchainExtent.height);
        city.selectTerrainNodes(cam.position, viewProjUnjit, vpHeightPx, cam.fovY, true, CityWorld::QUADTREE_MAX_LEVEL, cpuTerrainCamNodes);
        city.selectTerrainNodes(cam.position, viewProjUnjit, vpHeightPx, cam.fovY, false, 4, cpuTerrainGlobalNodes);

        terrainCamCount = std::min(static_cast<uint32_t>(cpuTerrainCamNodes.size()), MAX_TERRAIN_NODES);
        terrainGlobalOffset = terrainCamCount;
        terrainGlobalCount = std::min(
            static_cast<uint32_t>(cpuTerrainGlobalNodes.size()),
            (MAX_TERRAIN_NODES > terrainGlobalOffset) ? (MAX_TERRAIN_NODES - terrainGlobalOffset) : 0u);
        if (terrainCamCount > 0) {
            std::memcpy(frame.terrainNodeSSBO.mapped, cpuTerrainCamNodes.data(),
                        terrainCamCount * sizeof(GpuTerrainNode));
        }
        if (terrainGlobalCount > 0) {
            std::memcpy(static_cast<GpuTerrainNode*>(frame.terrainNodeSSBO.mapped) + terrainGlobalOffset,
                        cpuTerrainGlobalNodes.data(),
                        terrainGlobalCount * sizeof(GpuTerrainNode));
        }

        // Gather & distance-cull Static City Decals + Live Dynamic Gameplay Decals (skidmarks, bullets, explosions)
        cpuDecals.clear();
        auto ingestDecals = [&](const std::vector<DecalInstance>& src, float maxDistSq) {
            for (const auto& d : src) {
                if (cpuDecals.size() >= MAX_DECALS) break;
                float dx = d.model.m[12] - cam.position.x;
                float dz = d.model.m[14] - cam.position.z;
                if (dx * dx + dz * dz > maxDistSq) continue;
                GpuDecalInstance gd{};
                gd.model = d.model;
                gd.invModel = d.invModel;
                gd.colorAlpha = d.colorAlpha;
                gd.params = Vec4(static_cast<float>(d.type), d.roughnessOverride, d.normalStrength, d.seed);
                cpuDecals.push_back(gd);
            }
        };
        ingestDecals(city.staticDecals(), 265.0f * 265.0f);
        ingestDecals(game.dynamicDecals(), 320.0f * 320.0f);
        activeDecalCount = static_cast<uint32_t>(cpuDecals.size());
        if (activeDecalCount > 0) {
            std::memcpy(frame.decalSSBO.mapped, cpuDecals.data(), activeDecalCount * sizeof(GpuDecalInstance));
        }

        // Update Runtime Virtual Texturing (RVT) LRU Physical Cache & Queue GPU Tile Bakes!
        {
            rvtPendingBakes.clear();
            auto makeKey = [](uint32_t mip, uint32_t vx, uint32_t vz) -> uint32_t {
                return (mip << 16u) | (vz << 8u) | vx;
            };
            auto findSlot = [&](uint32_t key) -> int {
                for (uint32_t s = 0; s < RVT_TOTAL_SLOTS; ++s) {
                    if (rvtSlots[s].pageKey == key) return static_cast<int>(s);
                }
                return -1;
            };
            auto allocateAndQueue = [&](uint32_t key, bool pinSlot) {
                if (rvtPendingBakes.size() >= RVT_MAX_BAKES_PER_FRAME) return;
                int existing = findSlot(key);
                if (existing >= 0) {
                    rvtSlots[static_cast<size_t>(existing)].lastUsedFrame = frameCounter;
                    if (pinSlot) rvtSlots[static_cast<size_t>(existing)].pinned = true;
                    return;
                }
                // Pick first empty slot or oldest unpinned LRU slot
                int chosen = -1;
                uint32_t oldestFrame = UINT32_MAX;
                for (uint32_t s = 0; s < RVT_TOTAL_SLOTS; ++s) {
                    if (rvtSlots[s].pageKey == UINT32_MAX) {
                        chosen = static_cast<int>(s);
                        break;
                    }
                    if (!rvtSlots[s].pinned && rvtSlots[s].lastUsedFrame < oldestFrame) {
                        oldestFrame = rvtSlots[s].lastUsedFrame;
                        chosen = static_cast<int>(s);
                    }
                }
                if (chosen < 0) return;

                rvtSlots[static_cast<size_t>(chosen)].pageKey = key;
                rvtSlots[static_cast<size_t>(chosen)].lastUsedFrame = frameCounter;
                rvtSlots[static_cast<size_t>(chosen)].pinned = pinSlot;

                GpuRvtBakeJob job{};
                job.physSlotX = static_cast<uint32_t>(chosen) % RVT_CACHE_SLOTS_X;
                job.physSlotY = static_cast<uint32_t>(chosen) / RVT_CACHE_SLOTS_X;
                job.mipLevel  = (key >> 16u) & 0xFFu;
                job.virtZ     = (key >> 8u)  & 0xFFu;
                job.virtX     = key & 0xFFu;
                rvtPendingBakes.push_back(job);
            };

            if (!rvtInitialized) {
                // Frame 0 warm-up: pin overview hierarchy (Mip 8 + Mip 7 + Mip 6 = 21 tiles) + camera look-ahead tiles!
                allocateAndQueue(makeKey(8, 0, 0), true);
                for (uint32_t z = 0; z < 2; ++z)
                    for (uint32_t x = 0; x < 2; ++x)
                        allocateAndQueue(makeKey(7, x, z), true);
                for (uint32_t z = 0; z < 4; ++z)
                    for (uint32_t x = 0; x < 4; ++x)
                        allocateAndQueue(makeKey(6, x, z), true);

                // Warm up around camera look-ahead target (on ground ~35m ahead) so Frame 1 is immediately sharp!
                Vec3 lookPt = cam.position + cam.forward * 38.0f;
                float cu = clampf((lookPt.x - CityWorld::TERRAIN_MIN) / CityWorld::TERRAIN_SPAN, 0.0f, 0.9999f);
                float cv = clampf((lookPt.z - CityWorld::TERRAIN_MIN) / CityWorld::TERRAIN_SPAN, 0.0f, 0.9999f);
                for (uint32_t mip : {5u, 4u, 3u, 2u, 1u}) {
                    uint32_t dim = RVT_PAGE_TABLE_DIM >> mip;
                    int cx = std::clamp(int(cu * float(dim)), 0, int(dim) - 1);
                    int cz = std::clamp(int(cv * float(dim)), 0, int(dim) - 1);
                    for (int dz = -1; dz <= 1; ++dz) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            int tx = cx + dx, tz = cz + dz;
                            if (tx >= 0 && tx < int(dim) && tz >= 0 && tz < int(dim)) {
                                allocateAndQueue(makeKey(mip, uint32_t(tx), uint32_t(tz)), false);
                            }
                        }
                    }
                }
                rvtInitialized = true;
            } else {
                // Read ALL GPU feedback requests across the entire viewport (never drop bottom/center tiles!)
                auto* fb = static_cast<uint32_t*>(frame.rvtFeedbackSSBO.mapped);
                std::vector<uint32_t> missingKeys;
                missingKeys.reserve(512);
                for (uint32_t i = 0; i < RVT_FEEDBACK_SLOTS; ++i) {
                    uint32_t val = fb[i];
                    fb[i] = 0u; // Clear immediately for upcoming frame's feedback writes!
                    if ((val & 0x80000000u) == 0u) continue;
                    uint32_t mip = (val >> 16u) & 0xFFu;
                    uint32_t vz  = (val >> 8u)  & 0xFFu;
                    uint32_t vx  = val & 0xFFu;
                    if (mip > 8u) continue;
                    uint32_t dim = RVT_PAGE_TABLE_DIM >> mip;
                    if (vx >= dim || vz >= dim) continue;

                    uint32_t key = makeKey(mip, vx, vz);
                    int slot = findSlot(key);
                    if (slot >= 0) {
                        rvtSlots[static_cast<size_t>(slot)].lastUsedFrame = frameCounter;
                    } else {
                        missingKeys.push_back(key);
                    }
                    // Keep parent hierarchy warm AND stream missing parent mips so there is NEVER an M1->M5 cliff jump!
                    if (mip < 6u) {
                        uint32_t pKey = makeKey(mip + 1u, vx >> 1u, vz >> 1u);
                        int pSlot = findSlot(pKey);
                        if (pSlot >= 0) {
                            rvtSlots[static_cast<size_t>(pSlot)].lastUsedFrame = frameCounter;
                        } else {
                            missingKeys.push_back(pKey);
                        }
                    }
                }
                if (!missingKeys.empty()) {
                    // Deduplicate & sort coarsest mip first so progressive streaming fills smoothly without tile cliffs!
                    std::sort(missingKeys.begin(), missingKeys.end(), [](uint32_t a, uint32_t b) {
                        uint32_t ma = (a >> 16u) & 0xFFu;
                        uint32_t mb = (b >> 16u) & 0xFFu;
                        return (ma != mb) ? (ma > mb) : (a < b);
                    });
                    missingKeys.erase(std::unique(missingKeys.begin(), missingKeys.end()), missingKeys.end());
                    constexpr uint32_t RVT_STREAM_BUDGET = 24u;
                    for (uint32_t key : missingKeys) {
                        if (rvtPendingBakes.size() >= RVT_STREAM_BUDGET) break;
                        allocateAndQueue(key, false);
                    }
                }
            }

            rvtBakeCount = static_cast<uint32_t>(rvtPendingBakes.size());
            if (rvtBakeCount > 0) {
                std::memcpy(frame.rvtBakeJobsSSBO.mapped, rvtPendingBakes.data(),
                            rvtBakeCount * sizeof(GpuRvtBakeJob));

                // Rebuild 256x256 best-resident Page Table top-down (mip 8 -> mip 0, ~0.04ms!)
                uint32_t resCnt = 0;
                for (int mip = 8; mip >= 0; --mip) {
                    uint32_t cellSpan = 1u << static_cast<uint32_t>(mip);
                    for (uint32_t s = 0; s < RVT_TOTAL_SLOTS; ++s) {
                        uint32_t key = rvtSlots[s].pageKey;
                        if (key == UINT32_MAX) continue;
                        if (((key >> 16u) & 0xFFu) != static_cast<uint32_t>(mip)) continue;
                        ++resCnt;
                        uint32_t vx = key & 0xFFu;
                        uint32_t vz = (key >> 8u) & 0xFFu;
                        uint32_t slotX = s % RVT_CACHE_SLOTS_X;
                        uint32_t slotY = s / RVT_CACHE_SLOTS_X;
                        uint32_t packed = slotX | (slotY << 8u) | (static_cast<uint32_t>(mip) << 16u) | (255u << 24u);
                        uint32_t x0 = vx * cellSpan;
                        uint32_t z0 = vz * cellSpan;
                        for (uint32_t dz = 0; dz < cellSpan; ++dz) {
                            uint32_t* rowPtr = rvtPageTableCpu.data() + size_t(z0 + dz) * RVT_PAGE_TABLE_DIM + x0;
                            std::fill(rowPtr, rowPtr + cellSpan, packed);
                        }
                    }
                }
                rvtResidentCount = resCnt;
                std::memcpy(frame.rvtPageTableStaging.mapped, rvtPageTableCpu.data(),
                            rvtPageTableCpu.size() * sizeof(uint32_t));
            }
        }

        // Batch Static & Dynamic RenderInstances by MeshID (with shadow casters first per bucket)
        for (auto& b : meshBuckets) b.clear();
        auto ingest = [&](const std::vector<RenderInstance>& list) {
            for (const auto& inst : list) {
                const uint32_t m = static_cast<uint32_t>(inst.mesh);
                if (m < static_cast<uint32_t>(MeshID::Count)) {
                    meshBuckets[m].push_back(&inst);
                }
            }
        };
        ingest(city.staticInstances());
        ingest(game.dynamicInstances());

        cpuInstances.clear();
        constexpr uint32_t waterMeshIdx = static_cast<uint32_t>(MeshID::WaterGrid);

        for (uint32_t m = 0; m < static_cast<uint32_t>(MeshID::Count); ++m) {
            bucketOffset[m] = static_cast<uint32_t>(cpuInstances.size());
            bucketShadowCount[m] = 0;
            bucketTotalCount[m] = 0;

            if (m == waterMeshIdx) continue; // Handled separately below for Pass 8

            const auto& bucket = meshBuckets[m];
            // Pass 1: shadow casters
            for (const RenderInstance* inst : bucket) {
                if (!inst->castShadow) continue;
                if (cpuInstances.size() + 2 >= MAX_INSTANCES) break;
                cpuInstances.push_back({inst->model, inst->prevModel, inst->albedoTint, inst->pbrParams, inst->animParams});
                bucketShadowCount[m]++;
                bucketTotalCount[m]++;
            }
            // Pass 2: non-shadow casters
            for (const RenderInstance* inst : bucket) {
                if (inst->castShadow) continue;
                if (cpuInstances.size() + 2 >= MAX_INSTANCES) break;
                cpuInstances.push_back({inst->model, inst->prevModel, inst->albedoTint, inst->pbrParams, inst->animParams});
                bucketTotalCount[m]++;
            }
        }

        // Append WaterGrid instance(s) at the end of InstanceBuffer
        outWaterInstanceOffset = static_cast<uint32_t>(cpuInstances.size());
        outWaterInstanceCount = 0;
        const auto& waterBucket = meshBuckets[waterMeshIdx];
        if (!waterBucket.empty()) {
            for (const RenderInstance* inst : waterBucket) {
                if (cpuInstances.size() >= MAX_INSTANCES) break;
                cpuInstances.push_back({inst->model, inst->prevModel, inst->albedoTint, inst->pbrParams, inst->animParams});
                outWaterInstanceCount++;
            }
        } else if (cpuInstances.size() < MAX_INSTANCES) {
            // Synthesize default ocean water instance if CityWorld didn't push one
            GpuInstanceData waterInst{};
            waterInst.model = Mat4::translate(Vec3{0.0f, CityWorld::WATER_LEVEL, 0.0f});
            waterInst.prevModel = waterInst.model;
            waterInst.albedoTint = Vec4(0.05f, 0.24f, 0.36f, 1.0f);
            waterInst.pbrParams = Vec4(0.06f, 0.0f, 0.0f, 0.0f);
            waterInst.animParams = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
            cpuInstances.push_back(waterInst);
            outWaterInstanceCount = 1;
        }

        if (!cpuInstances.empty()) {
            std::memcpy(frame.instanceSSBO.mapped, cpuInstances.data(), cpuInstances.size() * sizeof(GpuInstanceData));
        }

        // Upload Particle Vertices
        const auto& particles = game.particleVertices();
        outParticleCount = static_cast<uint32_t>(std::min<size_t>(particles.size(), MAX_PARTICLES));
        if (outParticleCount > 0) {
            std::memcpy(frame.particleVB.mapped, particles.data(), outParticleCount * sizeof(ParticleVertex));
        }

        // Smooth FPS telemetry
        const float safeDt = std::max(dt, 1e-4f);
        const float instFps = 1.0f / safeDt;
        const float instMs = safeDt * 1000.0f;
        fpsSmooth = lerpf(fpsSmooth, instFps, 0.08f);
        frameMsSmooth = lerpf(frameMsSmooth, instMs, 0.08f);
    }

    // ========================================================================
    // Crisp 2D Vector + 5x7 Bitmap HUD Generation
    // ========================================================================
    uint32_t buildHudGeometry(const CityWorld& city, const HUDState& hud, const GraphicsSettings& settings, float simTime, FrameData& frame) {
        cpuHudVerts.clear();
        const float W = static_cast<float>(swapchainExtent.width);
        const float H = static_cast<float>(swapchainExtent.height);
        HudBuilder hb{cpuHudVerts, W, H};

        const Vec4 colBgDark{0.04f, 0.06f, 0.09f, 0.72f};
        const Vec4 colBorder{0.88f, 0.72f, 0.26f, 0.78f};
        const Vec4 colWhite{0.96f, 0.97f, 0.99f, 0.96f};
        const Vec4 colMuted{0.68f, 0.74f, 0.82f, 0.90f};
        const Vec4 colGold{1.0f, 0.80f, 0.22f, 0.98f};
        const Vec4 colGreen{0.24f, 0.92f, 0.44f, 0.96f};
        const Vec4 colRed{0.96f, 0.22f, 0.24f, 0.96f};
        const Vec4 colBlue{0.22f, 0.62f, 0.98f, 0.96f};
        const Vec4 colCyan{0.22f, 0.90f, 0.95f, 0.96f};

        // 1. Damage Vignette Flash
        if (hud.damageFlashTimer > 0.01f) {
            const float a = clampf(hud.damageFlashTimer * 0.65f, 0.0f, 0.55f);
            const Vec4 dmgCol{0.85f, 0.05f, 0.05f, a};
            const float edge = 42.0f;
            hb.addRect(0.0f, 0.0f, W, edge, dmgCol);
            hb.addRect(0.0f, H - edge, W, edge, dmgCol);
            hb.addRect(0.0f, edge, edge, H - 2.0f * edge, dmgCol);
            hb.addRect(W - edge, edge, edge, H - 2.0f * edge, dmgCol);
        }

        // 2. Top-Right: Wanted Stars (1-5) + Cash + Score + Weapon & Ammo
        {
            const Vec4 colEmerald{0.16f, 0.96f, 0.50f, 0.98f};
            const float panelW = 296.0f;
            const float panelH = 136.0f;
            const float px = W - panelW - 22.0f;
            const float py = 20.0f;
            hb.addRect(px, py, panelW, panelH, colBgDark);
            hb.addRect(px, py, panelW, 3.0f, colGold);
            hb.addRectOutline(px, py, panelW, panelH, 1.0f, Vec4{0.88f, 0.72f, 0.26f, 0.32f});

            // 5 Wanted Stars
            const bool sirenToggle = std::fmod(simTime * 5.0f, 1.0f) < 0.5f;
            const float starStartX = px + 32.0f;
            const float starY = py + 24.0f;
            for (int s = 0; s < 5; ++s) {
                const float sx = starStartX + float(s) * 46.0f;
                const bool active = s < hud.wantedLevel;
                Vec4 starCol{0.25f, 0.28f, 0.34f, 0.45f};
                if (active) {
                    if (hud.evadingPolice) {
                        const float pulse = 0.45f + 0.55f * std::abs(std::sin(simTime * 6.0f));
                        starCol = Vec4{0.95f, 0.85f, 0.35f, pulse};
                    } else if (hud.wantedLevel >= 3) {
                        starCol = sirenToggle ? Vec4{1.0f, 0.22f, 0.24f, 0.98f} : Vec4{0.22f, 0.58f, 1.0f, 0.98f};
                    } else {
                        starCol = colGold;
                    }
                }
                hb.addStar(sx, starY, 15.0f, 6.8f, starCol);
            }

            // Cash readout in crisp emerald green
            const std::string cashStr = formatCash(hud.cash);
            hb.addText(px + 14.0f, py + 46.0f, 2.4f, cashStr, colEmerald);

            // Score readout alongside cash
            char scoreBuf[64];
            std::snprintf(scoreBuf, sizeof(scoreBuf), "SCORE %07d", hud.score);
            hb.addText(px + 14.0f, py + 71.0f, 1.6f, scoreBuf, colGold);

            // Weapon & Ammo readout (adapts for Tank 120mm Cannon, Fighter Jet AGM Missiles & Heli Bombs!)
            const char* wName = "PISTOL";
            if (hud.inTank) wName = "120MM TANK CANNON";
            else if (hud.inJet) wName = "AGM MISSILES + 20MM";
            else if (hud.inHeli) wName = "AERIAL BOMBS + 20MM";
            else if (hud.weapon == WeaponType::AssaultRifle) wName = "ASSAULT RIFLE";
            else if (hud.weapon == WeaponType::Shotgun) wName = "SHOTGUN";
            else if (hud.weapon == WeaponType::RocketLauncher) wName = "ROCKET LAUNCHER";
            hb.addText(px + 14.0f, py + 92.0f, 1.55f, wName, (hud.inTank || hud.inJet || hud.inHeli) ? colCyan : colMuted);

            char ammoBuf[64];
            if (hud.inTank || hud.inJet || hud.inHeli) {
                const bool ready = (hud.vehicleWeaponReady >= 0.99f);
                std::snprintf(ammoBuf, sizeof(ammoBuf), ready ? (hud.inHeli ? "BOMBS READY [LMB]" : "WEAPON READY [LMB]") : "LOADING %d%%",
                              static_cast<int>(hud.vehicleWeaponReady * 100.0f));
                hb.addText(px + 14.0f, py + 111.0f, 1.65f, ammoBuf, ready ? colGreen : colGold);
            } else if (hud.reloading) {
                std::snprintf(ammoBuf, sizeof(ammoBuf), "RELOADING...");
                hb.addText(px + 14.0f, py + 111.0f, 1.8f, ammoBuf, colGold);
            } else {
                std::snprintf(ammoBuf, sizeof(ammoBuf), "AMMO  %d / %d", hud.ammoInMag, hud.ammoReserve);
                hb.addText(px + 14.0f, py + 111.0f, 1.8f, ammoBuf, colWhite);
            }
        }

        // 3. Bottom-Left: Minimap Radar + Health & Armor Bars
        {
            const float radarR = 92.0f;
            const float cx = 26.0f + radarR;
            const float cy = H - 64.0f - radarR;

            // Ocean background + subtle grid ring
            hb.addCircle(cx, cy, radarR + 4.0f, 40, Vec4{0.02f, 0.04f, 0.07f, 0.88f});
            hb.addCircle(cx, cy, radarR, 40, Vec4{0.05f, 0.14f, 0.24f, 0.84f});

            // Heading-up rotation (player forward points UP on radar)
            const float radarScale = radarR / 260.0f; // 260m radius
            const float cosY = std::cos(hud.playerYaw);
            const float sinY = std::sin(hud.playerYaw);
            auto worldToRadar = [&](float wx, float wz) -> Vec2 {
                const float dx = wx - hud.playerPos.x;
                const float dz = wz - hud.playerPos.z;
                // Forward vector for yaw is (-sinY, -cosY) or (sinY, cosY); rotate so player forward maps to -Y (screen up)
                const float rx = (dx * cosY + dz * sinY) * radarScale;
                const float ry = (-dx * sinY + dz * cosY) * radarScale;
                return {rx, ry};
            };

            // Approximate Iron Port island silhouette block on radar
            // Sample grid squares around player to show land vs ocean cleanly!
            const float stepW = 55.0f;
            for (int gz = -4; gz <= 4; ++gz) {
                for (int gx = -4; gx <= 4; ++gx) {
                    const float wx = std::floor(hud.playerPos.x / stepW) * stepW + float(gx) * stepW;
                    const float wz = std::floor(hud.playerPos.z / stepW) * stepW + float(gz) * stepW;
                    const bool onLand = (std::abs(wx) < 680.0f && std::abs(wz) < 680.0f && !(wx > 220.0f && wz > 140.0f));
                    if (!onLand) continue;
                    Vec2 rp = worldToRadar(wx, wz);
                    if (rp.length() < radarR - 10.0f) {
                        hb.addRect(cx + rp.x - 6.0f, cy + rp.y - 6.0f, 12.0f, 12.0f, Vec4{0.18f, 0.23f, 0.27f, 0.42f});
                    }
                }
            }

            // Live GTA-style road & forest dirt-trail network directly on the circular minimap radar!
            {
                const float clipR = radarR - 5.0f;
                const auto& rNodes = city.roadNodes();
                const auto& rEdges = city.roadEdges();
                const Vec4 colGridRoad{0.44f, 0.48f, 0.54f, 0.72f};
                const Vec4 colWindRoad{0.40f, 0.44f, 0.48f, 0.66f};
                const Vec4 colDirtTrail{0.62f, 0.46f, 0.28f, 0.64f};

                for (const auto& e : rEdges) {
                    if (e.u < 0 || e.v < 0) continue;
                    Vec2 ra = worldToRadar(rNodes[size_t(e.u)].pos.x, rNodes[size_t(e.u)].pos.y);
                    Vec2 rb = worldToRadar(rNodes[size_t(e.v)].pos.x, rNodes[size_t(e.v)].pos.y);
                    if (ra.length() > clipR + 28.0f && rb.length() > clipR + 28.0f) continue;
                    float la = ra.length();
                    float lb = rb.length();
                    if (la > clipR) ra = ra * (clipR / la);
                    if (lb > clipR) rb = rb * (clipR / lb);
                    hb.addLine({cx + ra.x, cy + ra.y}, {cx + rb.x, cy + rb.y},
                               e.isGrid ? 3.0f : 2.2f, e.isGrid ? colGridRoad : colWindRoad);
                }

                for (const auto& dtSeg : city.dirtTrails()) {
                    Vec2 ra = worldToRadar(dtSeg.a.x, dtSeg.a.y);
                    Vec2 rb = worldToRadar(dtSeg.b.x, dtSeg.b.y);
                    if (ra.length() > clipR + 18.0f && rb.length() > clipR + 18.0f) continue;
                    float la = ra.length();
                    float lb = rb.length();
                    if (la > clipR) ra = ra * (clipR / la);
                    if (lb > clipR) rb = rb * (clipR / lb);
                    hb.addLine({cx + ra.x, cy + ra.y}, {cx + rb.x, cy + rb.y}, 1.6f, colDirtTrail);
                }
            }

            // Inner range rings
            hb.addRing(cx, cy, radarR * 0.49f, radarR * 0.505f, 32, Vec4{0.45f, 0.58f, 0.70f, 0.25f});
            hb.addRing(cx, cy, radarR - 2.5f, radarR + 1.0f, 40, colBorder);

            // Live blips: Pass 1 (cars, police, boats, peds)
            const bool flashRed = std::fmod(simTime * 7.0f, 1.0f) < 0.5f;
            for (const auto& b : hud.blips) {
                if (b.kind >= 5) continue; // Heist targets rendered on top in Pass 2
                Vec2 rp = worldToRadar(b.worldX, b.worldZ);
                const float dist = rp.length();
                if (dist > radarR - 6.0f) {
                    if (b.kind == 1 || b.kind == 3) {
                        // Clamp police blips to radar rim so player always sees direction
                        rp = rp * ((radarR - 6.0f) / dist);
                    } else {
                        continue;
                    }
                }
                const float bx = cx + rp.x;
                const float by = cy + rp.y;
                if (b.kind == 1) {
                    hb.addCircle(bx, by, 4.2f, 10, flashRed ? colRed : colBlue);
                } else if (b.kind == 3) {
                    hb.addCircle(bx, by, 4.5f, 10, flashRed ? colRed : colCyan);
                } else if (b.kind == 2) {
                    hb.addRect(bx - 3.0f, by - 3.0f, 6.0f, 6.0f, colCyan);
                } else if (b.kind == 0) {
                    hb.addCircle(bx, by, 2.8f, 8, Vec4{0.86f, 0.84f, 0.55f, 0.85f});
                } else {
                    hb.addCircle(bx, by, 2.0f, 6, Vec4{0.82f, 0.86f, 0.90f, 0.65f});
                }
            }

            // Live blips: Pass 2 (Heist Targets: 5=Bank, 6=Jewelry Store, 7=Store)
            const Vec4 colEmerald{0.14f, 0.96f, 0.48f, 0.98f};
            const Vec4 colAmber{0.98f, 0.64f, 0.16f, 0.96f};
            for (const auto& b : hud.blips) {
                if (b.kind < 5) continue;
                Vec2 rp = worldToRadar(b.worldX, b.worldZ);
                const float dist = rp.length();
                const float maxR = radarR - 7.0f;
                if (dist > maxR) {
                    if (b.kind == 5 || b.kind == 6 || b.kind == 8 || b.kind == 9 || b.kind == 10 || b.kind == 11 || b.kind == 12 || b.kind == 13 || b.kind == 14 || b.kind == 15 || b.kind == 16) {
                        // Clamp Landmarks, Heavy Military Vehicles, Police HQ, Police Heli & Amusement Park to radar rim!
                        rp = rp * (maxR / dist);
                    } else {
                        continue;
                    }
                }
                const float bx = cx + rp.x;
                const float by = cy + rp.y;
                if (b.kind == 5) {
                    // Bank: bright emerald green diamond + crisp $ glyph
                    hb.addDiamond(bx, by, 8.2f, Vec4{0.02f, 0.08f, 0.04f, 0.92f});
                    hb.addDiamond(bx, by, 6.8f, colEmerald);
                    hb.addText(bx - 2.5f, by - 3.5f, 1.0f, "$", Vec4{0.02f, 0.06f, 0.03f, 0.98f}, false);
                } else if (b.kind == 6) {
                    // Jewelry Store: gleaming gold/cyan layered diamond
                    hb.addDiamond(bx, by, 7.6f, Vec4{0.04f, 0.06f, 0.10f, 0.92f});
                    hb.addDiamond(bx, by, 6.2f, colGold);
                    hb.addDiamond(bx, by, 3.8f, colCyan);
                    hb.addRect(bx - 1.0f, by - 1.0f, 2.0f, 2.0f, colWhite);
                } else if (b.kind == 7) {
                    // Store: warm amber square with dark outline & bright core
                    hb.addRect(bx - 4.8f, by - 4.8f, 9.6f, 9.6f, Vec4{0.08f, 0.05f, 0.02f, 0.90f});
                    hb.addRect(bx - 3.6f, by - 3.6f, 7.2f, 7.2f, colAmber);
                    hb.addRect(bx - 1.4f, by - 1.4f, 2.8f, 2.8f, Vec4{1.0f, 0.90f, 0.62f, 0.96f});
                } else if (b.kind == 8) {
                    // Drivable Main Battle Tank: military olive-lime square + T glyph
                    hb.addRect(bx - 6.2f, by - 6.2f, 12.4f, 12.4f, Vec4{0.04f, 0.08f, 0.03f, 0.94f});
                    hb.addRect(bx - 5.0f, by - 5.0f, 10.0f, 10.0f, Vec4{0.48f, 0.84f, 0.28f, 0.98f});
                    hb.addText(bx - 2.8f, by - 3.6f, 1.05f, "T", Vec4{0.04f, 0.08f, 0.03f, 1.0f}, false);
                } else if (b.kind == 9) {
                    // Pilotable Fighter Jet: bright cyan-violet diamond + J glyph
                    hb.addDiamond(bx, by, 8.6f, Vec4{0.06f, 0.02f, 0.12f, 0.94f});
                    hb.addDiamond(bx, by, 7.0f, Vec4{0.35f, 0.92f, 1.00f, 0.98f});
                    hb.addText(bx - 2.6f, by - 3.6f, 1.05f, "J", Vec4{0.04f, 0.06f, 0.12f, 1.0f}, false);
                } else if (b.kind == 10) {
                    // Pilotable Attack Helicopter: bright amber-gold diamond + H glyph
                    hb.addDiamond(bx, by, 8.6f, Vec4{0.10f, 0.06f, 0.02f, 0.94f});
                    hb.addDiamond(bx, by, 7.0f, Vec4{1.00f, 0.78f, 0.18f, 0.98f});
                    hb.addText(bx - 2.8f, by - 3.6f, 1.05f, "H", Vec4{0.08f, 0.05f, 0.02f, 1.0f}, false);
                } else if (b.kind == 11) {
                    // Grand Theft City Zoo: vibrant green-gold circle + Z glyph
                    hb.addCircle(bx, by, 7.2f, 12, Vec4{0.04f, 0.10f, 0.04f, 0.92f});
                    hb.addCircle(bx, by, 5.8f, 12, Vec4{0.58f, 0.96f, 0.24f, 0.96f});
                    hb.addText(bx - 2.6f, by - 3.5f, 1.0f, "Z", Vec4{0.04f, 0.10f, 0.04f, 1.0f}, false);
                } else if (b.kind == 12) {
                    // Emerald Central Park: lush emerald circle + P glyph
                    hb.addCircle(bx, by, 7.0f, 12, Vec4{0.02f, 0.10f, 0.06f, 0.92f});
                    hb.addCircle(bx, by, 5.6f, 12, Vec4{0.18f, 0.86f, 0.44f, 0.96f});
                    hb.addText(bx - 2.6f, by - 3.5f, 1.0f, "P", Vec4{0.02f, 0.08f, 0.04f, 1.0f}, false);
                } else if (b.kind == 13) {
                    // Walk-In Enterable Guarded Hall: magenta-gold square + E glyph
                    hb.addRect(bx - 6.0f, by - 6.0f, 12.0f, 12.0f, Vec4{0.10f, 0.03f, 0.10f, 0.92f});
                    hb.addRect(bx - 4.8f, by - 4.8f, 9.6f, 9.6f, Vec4{0.96f, 0.36f, 0.86f, 0.96f});
                    hb.addText(bx - 2.6f, by - 3.5f, 1.0f, "E", Vec4{0.08f, 0.02f, 0.08f, 1.0f}, false);
                } else if (b.kind == 14) {
                    // Police Station HQ: cobalt-blue police shield diamond + crisp white HQ 'S' / badge
                    hb.addDiamond(bx, by, 8.8f, Vec4{0.03f, 0.07f, 0.16f, 0.95f});
                    hb.addDiamond(bx, by, 7.2f, Vec4{0.14f, 0.52f, 1.00f, 0.98f});
                    hb.addText(bx - 2.7f, by - 3.6f, 1.05f, "P", Vec4{0.98f, 0.98f, 1.00f, 1.0f}, false);
                } else if (b.kind == 15) {
                    // Beachfront Amusement Park: festive carnival hot-pink & gold circle + A glyph
                    hb.addCircle(bx, by, 8.2f, 12, Vec4{0.14f, 0.03f, 0.09f, 0.95f});
                    hb.addCircle(bx, by, 6.6f, 12, Vec4{1.00f, 0.30f, 0.68f, 0.98f});
                    hb.addText(bx - 2.7f, by - 3.6f, 1.05f, "A", Vec4{1.00f, 0.92f, 0.30f, 1.0f}, false);
                } else if (b.kind == 16) {
                    // Police Attack Helicopter: flashing red/blue diamond + H glyph
                    bool flashRed = ((frameCounter / 10u) & 1u) == 0u;
                    hb.addDiamond(bx, by, 8.2f, Vec4{0.04f, 0.04f, 0.08f, 0.95f});
                    hb.addDiamond(bx, by, 6.6f, flashRed ? Vec4{1.00f, 0.18f, 0.20f, 0.98f} : Vec4{0.18f, 0.54f, 1.00f, 0.98f});
                    hb.addText(bx - 2.7f, by - 3.6f, 1.0f, "H", Vec4{1.0f, 1.0f, 1.0f, 1.0f}, false);
                }
            }

            // North compass marker on rim
            Vec2 northVec = worldToRadar(hud.playerPos.x, hud.playerPos.z - 250.0f);
            const float nLen = northVec.length();
            if (nLen > 1e-3f) {
                northVec = northVec * ((radarR + 1.0f) / nLen);
                hb.addCircle(cx + northVec.x, cy + northVec.y, 8.5f, 12, Vec4{0.05f, 0.07f, 0.10f, 0.92f});
                hb.addText(cx + northVec.x - 4.0f, cy + northVec.y - 5.0f, 1.4f, "N", colGold, false);
            }

            // Center player heading arrow
            hb.pushTri({cx, cy - 8.5f}, {cx + 6.0f, cy + 6.5f}, {cx, cy + 3.0f}, colWhite);
            hb.pushTri({cx, cy - 8.5f}, {cx, cy + 3.0f}, {cx - 6.0f, cy + 6.5f}, colGold);

            // Health & Armor bars underneath radar
            const float barX = 26.0f;
            const float barW = radarR * 2.0f;
            const float hpY = H - 46.0f;
            const float armY = H - 28.0f;
            const float hpRatio = clampf(hud.health / std::max(1.0f, hud.maxHealth), 0.0f, 1.0f);
            const float armRatio = clampf(hud.armor / 100.0f, 0.0f, 1.0f);

            hb.addRect(barX, hpY, barW, 13.0f, colBgDark);
            hb.addRect(barX + 2.0f, hpY + 2.0f, (barW - 4.0f) * hpRatio, 9.0f, hpRatio < 0.3f ? colRed : colGreen);
            hb.addRectOutline(barX, hpY, barW, 13.0f, 1.2f, Vec4{0.8f, 0.9f, 0.8f, 0.45f});

            hb.addRect(barX, armY, barW, 11.0f, colBgDark);
            hb.addRect(barX + 2.0f, armY + 2.0f, (barW - 4.0f) * armRatio, 7.0f, colBlue);
            hb.addRectOutline(barX, armY, barW, 11.0f, 1.2f, Vec4{0.6f, 0.8f, 1.0f, 0.45f});
        }

        // 4. Bottom-Right: Speedometer / Flight Altimeter / Debug Fly Telemetry & Time-of-Day Clock
        {
            const float panelW = hud.debugFlyMode ? 274.0f : 228.0f;
            const float panelH = hud.debugFlyMode ? 116.0f : ((hud.inJet || hud.inHeli) ? 116.0f : ((hud.inVehicle || hud.inBoat) ? 92.0f : 42.0f));
            const float px = W - panelW - 22.0f;
            const float py = H - panelH - 22.0f;
            hb.addRect(px, py, panelW, panelH, colBgDark);
            hb.addRect(px, py, panelW, 2.5f, (hud.debugFlyMode || hud.inBoat || hud.inJet) ? colCyan : ((hud.inTank || hud.inHeli) ? colGreen : colGold));

            float yCur = py + 12.0f;
            if (hud.debugFlyMode) {
                hb.addText(px + 14.0f, yCur, 2.0f, "DEBUG FLY  [N]", colCyan);
                yCur += 24.0f;
                char flySpdBuf[64];
                std::snprintf(flySpdBuf, sizeof(flySpdBuf), "SPD %3d M/S | ALT %3dM",
                              static_cast<int>(std::round(hud.debugFlySpeed)),
                              static_cast<int>(std::round(hud.altitudeM)));
                hb.addText(px + 14.0f, yCur, 1.55f, flySpdBuf, colGreen);
                yCur += 22.0f;
                char posBuf[64];
                std::snprintf(posBuf, sizeof(posBuf), "XYZ %+.0f, %+.0f, %+.0f",
                              hud.playerPos.x, hud.playerPos.y + 1.62f, hud.playerPos.z);
                hb.addText(px + 14.0f, yCur, 1.50f, posBuf, colWhite);
                yCur += 24.0f;
            } else if (hud.inVehicle || hud.inBoat) {
                const bool useKnots = hud.inBoat || hud.inJet || hud.inHeli;
                const float spdVal = useKnots ? (hud.speedKmh * 0.539957f) : hud.speedKmh;
                const char* unit = useKnots ? "KTS" : "KM/H";
                char spdBuf[64];
                std::snprintf(spdBuf, sizeof(spdBuf), "%03d %s", static_cast<int>(std::round(std::abs(spdVal))), unit);
                hb.addText(px + 14.0f, yCur, 2.8f, spdBuf, useKnots ? colCyan : colWhite);

                const float maxSpd = hud.inJet ? 260.0f : (hud.inHeli ? 140.0f : (hud.inBoat ? 65.0f : (hud.inTank ? 85.0f : 220.0f)));
                const float ratio = clampf(std::abs(spdVal) / maxSpd, 0.0f, 1.0f);
                hb.addRect(px + 14.0f, yCur + 28.0f, panelW - 28.0f, 8.0f, Vec4{0.15f, 0.18f, 0.24f, 0.85f});
                hb.addRect(px + 14.0f, yCur + 28.0f, (panelW - 28.0f) * ratio, 8.0f,
                           ratio > 0.82f ? colRed : (useKnots ? colCyan : colGold));
                yCur += 46.0f;
                if (hud.inJet || hud.inHeli) {
                    char altBuf[64];
                    std::snprintf(altBuf, sizeof(altBuf), hud.inHeli ? "ALT %03d M  |  BOMBS" : "ALT %03d M  |  AGM",
                                  static_cast<int>(std::round(hud.altitudeM)));
                    hb.addText(px + 14.0f, yCur, 1.75f, altBuf, hud.inHeli ? colGold : colGreen);
                    yCur += 24.0f;
                }
            }

            float tod = std::fmod(settings.timeOfDay, 24.0f);
            if (tod < 0.0f) tod += 24.0f;
            const int hh = static_cast<int>(tod);
            const int mm = static_cast<int>((tod - float(hh)) * 60.0f);
            const char* phase = "DAY";
            if (tod < 5.5f || tod >= 20.0f) phase = "NIGHT";
            else if (tod < 8.0f) phase = "DAWN";
            else if (tod >= 16.0f && tod < 18.75f) phase = "GOLDEN HR";
            else if (tod >= 18.75f) phase = "DUSK";

            char clkBuf[64];
            std::snprintf(clkBuf, sizeof(clkBuf), "%02d:%02d  %s", hh, mm, phase);
            hb.addText(px + 14.0f, yCur, 1.8f, clkBuf, colMuted);
        }

        // 5. Center: Dynamic Crosshair, Hitmarker, Interaction Prompt & Status Banner
        {
            const float cx = W * 0.5f;
            const float cy = H * 0.5f;
            if (hud.debugFlyMode) {
                // Minimalist cyan inspection center dot + unobtrusive bottom-center control strip
                hb.addRect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, colCyan);
                const std::string flyHint = "DEBUG FLY  |  WASD: MOVE  |  SPACE/CTRL: UP/DN  |  SHIFT/ALT: FAST/SLOW  |  WHEEL: SPEED  |  N: EXIT";
                const float hsc = 1.45f;
                const float htw = hb.measureText(flyHint, hsc);
                const float hbw = htw + 24.0f;
                const float hbx = cx - hbw * 0.5f;
                const float hby = H - 36.0f;
                hb.addRect(hbx, hby, hbw, 24.0f, Vec4{0.03f, 0.06f, 0.09f, 0.78f});
                hb.addRect(hbx, hby, hbw, 2.0f, colCyan);
                hb.addText(hbx + 12.0f, hby + 7.0f, hsc, flyHint, colCyan);
            } else if (!hud.inVehicle && !hud.inBoat) {
                const float gap = hud.aiming ? 4.5f : 9.0f;
                const float len = hud.aiming ? 7.5f : 10.0f;
                const float th = 2.0f;
                const Vec4 chCol = hud.aiming ? colGold : Vec4{0.96f, 0.98f, 1.0f, 0.88f};
                hb.addRect(cx - gap - len, cy - th * 0.5f, len, th, chCol);
                hb.addRect(cx + gap,       cy - th * 0.5f, len, th, chCol);
                hb.addRect(cx - th * 0.5f, cy - gap - len, th, len, chCol);
                hb.addRect(cx - th * 0.5f, cy + gap,       th, len, chCol);
                hb.addRect(cx - 1.5f, cy - 1.5f, 3.0f, 3.0f, chCol);
            } else if (hud.inTank) {
                // Military M1A2 Tank 120mm gunnery reticle + bottom reload gauge
                const Vec4 tCol = (hud.vehicleWeaponReady >= 0.99f) ? colGreen : colGold;
                hb.addRing(cx, cy, 18.0f, 20.0f, 24, tCol);
                hb.addRect(cx - 34.0f, cy - 1.2f, 14.0f, 2.4f, tCol);
                hb.addRect(cx + 20.0f, cy - 1.2f, 14.0f, 2.4f, tCol);
                hb.addRect(cx - 1.2f, cy - 30.0f, 2.4f, 10.0f, tCol);
                hb.addRect(cx - 1.2f, cy + 20.0f, 2.4f, 10.0f, tCol);
                hb.addRect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, colRed);
            } else if (hud.inJet) {
                // Supersonic Fighter Jet HUD missile targeting pipper & flight brackets
                const Vec4 jCol{0.18f, 1.00f, 0.42f, 0.92f};
                hb.addDiamond(cx, cy, 15.0f, Vec4{0.18f, 1.00f, 0.42f, 0.12f});
                hb.addLine({cx - 15.0f, cy}, {cx, cy - 15.0f}, 2.0f, jCol);
                hb.addLine({cx, cy - 15.0f}, {cx + 15.0f, cy}, 2.0f, jCol);
                hb.addLine({cx + 15.0f, cy}, {cx, cy + 15.0f}, 2.0f, jCol);
                hb.addLine({cx, cy + 15.0f}, {cx - 15.0f, cy}, 2.0f, jCol);
                hb.addRect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, colCyan);
                hb.addLine({cx - 56.0f, cy - 26.0f}, {cx - 56.0f, cy + 26.0f}, 2.0f, jCol);
                hb.addLine({cx + 56.0f, cy - 26.0f}, {cx + 56.0f, cy + 26.0f}, 2.0f, jCol);
            } else if (hud.inHeli) {
                // Attack Helicopter bombing pipper & gunship horizon reticle
                const Vec4 hCol = (hud.vehicleWeaponReady >= 0.99f) ? colGold : colCyan;
                hb.addRing(cx, cy, 22.0f, 24.0f, 28, hCol);
                hb.addRing(cx, cy, 6.0f, 7.6f, 16, colGreen);
                hb.addRect(cx - 48.0f, cy - 1.2f, 18.0f, 2.4f, hCol);
                hb.addRect(cx + 30.0f, cy - 1.2f, 18.0f, 2.4f, hCol);
                hb.addRect(cx - 1.2f, cy + 24.0f, 2.4f, 22.0f, hCol);
            }

            if (hud.hitMarkerTimer > 0.01f) {
                const float a = clampf(hud.hitMarkerTimer * 4.0f, 0.0f, 1.0f);
                const Vec4 hmCol{1.0f, 0.18f, 0.18f, a};
                hb.addLine({cx - 11.0f, cy - 11.0f}, {cx - 4.0f, cy - 4.0f}, 2.4f, hmCol);
                hb.addLine({cx + 11.0f, cy - 11.0f}, {cx + 4.0f, cy - 4.0f}, 2.4f, hmCol);
                hb.addLine({cx - 11.0f, cy + 11.0f}, {cx - 4.0f, cy + 4.0f}, 2.4f, hmCol);
                hb.addLine({cx + 11.0f, cy + 11.0f}, {cx + 4.0f, cy + 4.0f}, 2.4f, hmCol);
            }

            if (!hud.interactPrompt.empty()) {
                const float sc = 1.9f;
                const float tw = hb.measureText(hud.interactPrompt, sc);
                const float bw = tw + 28.0f;
                const float bx = cx - bw * 0.5f;
                const float by = cy + 88.0f;
                hb.addRect(bx, by, bw, 32.0f, colBgDark);
                hb.addRectOutline(bx, by, bw, 32.0f, 1.5f, colGold);
                hb.addText(bx + 14.0f, by + 9.0f, sc, hud.interactPrompt, colWhite);
            }

            if (!hud.statusBanner.empty() && !settings.debugMenuOpen) {
                const float sc = 2.0f;
                const float tw = hb.measureText(hud.statusBanner, sc);
                const float bw = tw + 34.0f;
                const float bx = cx - bw * 0.5f;
                const bool hasTopBar = settings.showDebugOverlay || settings.debugViewMode > 0 || settings.wireframeMode != WireframeMode::Off;
                const float by = hasTopBar ? 54.0f : 32.0f;
                hb.addRect(bx, by, bw, 34.0f, Vec4{0.08f, 0.04f, 0.04f, 0.80f});
                hb.addRect(bx, by, bw, 3.0f, colGold);
                hb.addText(bx + 17.0f, by + 10.0f, sc, hud.statusBanner, colGold);
            }

            // Center-Bottom: Sleek HEIST IN PROGRESS Bar
            if (hud.robbingActive) {
                const float progress = clampf(hud.robberyProgress, 0.0f, 1.0f);
                const float pulse = 0.5f + 0.5f * std::sin(simTime * 7.5f);
                const std::string targetTitle = "ROBBING " +
                    (hud.robberyTargetName.empty() ? std::string("VAULT") : hud.robberyTargetName);
                char pctBuf[16];
                std::snprintf(pctBuf, sizeof(pctBuf), "%3d%%", static_cast<int>(std::round(progress * 100.0f)));

                const float titleScale = 1.75f;
                const float titleW = hb.measureText(targetTitle, titleScale);
                const float pctW = hb.measureText(pctBuf, titleScale);
                const float barW = std::max(420.0f, titleW + pctW + 56.0f);
                const float barH = 68.0f;
                const float bx = cx - barW * 0.5f;
                const float by = H - barH - 42.0f;

                // Outer soft gold glow + dark glass frame
                hb.addRect(bx - 3.0f, by - 3.0f, barW + 6.0f, barH + 6.0f,
                           Vec4{1.0f, 0.76f, 0.16f, 0.14f + 0.10f * pulse});
                hb.addRect(bx, by, barW, barH, Vec4{0.04f, 0.05f, 0.08f, 0.86f});
                hb.addRect(bx, by, barW, 3.0f, Vec4{1.0f, 0.82f, 0.24f, 0.85f + 0.15f * pulse});
                hb.addRectOutline(bx, by, barW, barH, 1.2f, colBorder);

                // Label + percentage
                hb.addText(bx + 16.0f, by + 12.0f, titleScale, targetTitle, colGold);
                hb.addText(bx + barW - pctW - 16.0f, by + 12.0f, titleScale, pctBuf, colWhite);

                // Progress bar track
                const float trackX = bx + 16.0f;
                const float trackY = by + 36.0f;
                const float trackW = barW - 32.0f;
                const float trackH = 18.0f;
                hb.addRect(trackX, trackY, trackW, trackH, Vec4{0.10f, 0.12f, 0.16f, 0.94f});
                hb.addRectOutline(trackX, trackY, trackW, trackH, 1.2f, Vec4{0.88f, 0.72f, 0.26f, 0.55f});

                // Glowing gold fill bar
                const float fillW = (trackW - 4.0f) * progress;
                if (fillW > 0.5f) {
                    const float fx = trackX + 2.0f;
                    const float fy = trackY + 2.0f;
                    const float fh = trackH - 4.0f;
                    hb.addRect(fx - 2.0f, fy - 2.0f, fillW + 4.0f, fh + 4.0f,
                               Vec4{1.0f, 0.78f, 0.18f, 0.24f + 0.14f * pulse});
                    hb.addRect(fx, fy, fillW, fh, Vec4{0.98f, 0.74f, 0.14f, 0.96f});
                    hb.addRect(fx, fy, fillW, 4.0f, Vec4{1.0f, 0.94f, 0.62f, 0.85f});
                    // Leading edge specular cap
                    const float capW = std::min(4.0f, fillW);
                    hb.addRect(fx + fillW - capW, fy, capW, fh, Vec4{1.0f, 0.98f, 0.85f, 0.95f});
                }
            }
        }

        // 6. Top-Left: Toggleable (F1) AAA Graphics & Benchmark Telemetry Overlay
        if (settings.showDebugOverlay) {
            const float px = 20.0f;
            const float py = 20.0f;
            const float pw = 456.0f;
            const float ph = 204.0f;
            hb.addRect(px, py, pw, ph, colBgDark);
            hb.addRect(px, py, pw, 3.0f, colCyan);
            hb.addRectOutline(px, py, pw, ph, 1.0f, Vec4{0.25f, 0.45f, 0.65f, 0.45f});

            hb.addText(px + 12.0f, py + 11.0f, 1.8f, "GTIP // VULKAN 1.4 AAA DYNAMIC ENGINE", colGold);

            std::string gpuLine = "GPU: " + gpuDeviceName;
            if (gpuLine.size() > 42) gpuLine = gpuLine.substr(0, 42);
            hb.addText(px + 12.0f, py + 32.0f, 1.5f, gpuLine, colWhite);

            char perfBuf[128];
            std::snprintf(perfBuf, sizeof(perfBuf), "FPS: %5.1f  |  FRAME: %5.2f MS  |  RES: %ux%u",
                          fpsSmooth, frameMsSmooth, swapchainExtent.width, swapchainExtent.height);
            hb.addText(px + 12.0f, py + 50.0f, 1.5f, perfBuf, colGreen);

            char entBuf[128];
            static const char* kWeatherLabels[4] = {"CLEAR", "CLOUDY", "FOGGY", "RAINY"};
            const uint32_t wi = std::min<uint32_t>(static_cast<uint32_t>(settings.weather), 3u);
            std::snprintf(entBuf, sizeof(entBuf), "WTH:%s | WET:%d%% | RVT:%u/256 | AF:%dX",
                          kWeatherLabels[wi], static_cast<int>(settings.wetness * 100.0f + 0.5f),
                          rvtResidentCount, static_cast<int>(maxAnisotropy));
            hb.addText(px + 12.0f, py + 68.0f, 1.5f, entBuf, colMuted);

            // Live 10 AAA graphics toggles
            struct ToggleEntry { const char* label; bool on; };
            const ToggleEntry toggles[10] = {
                {"F2 GI",     settings.enableDynamicGI},
                {"F3 CSM",    settings.enableCSM},
                {"F5 VBAO",   settings.enableSSAO},
                {"F6 SSR",    settings.enableSSR},
                {"F7 TAA",    settings.enableTAA},
                {"F8 CLOUDS", settings.enableVolumetricClouds},
                {"F9 FOG",    settings.enableVolumetricFog},
                {"F10 WATER", settings.enableWater},
                {"F11 FLARE", settings.enableLensFlare},
                {"AUTO-EXP",  settings.enableAutoExposure}
            };

            for (int i = 0; i < 10; ++i) {
                const int col = i % 4;
                const int row = i / 4;
                const float tx = px + 12.0f + float(col) * 110.0f;
                const float ty = py + 92.0f + float(row) * 24.0f;
                const Vec4 badgeBg = toggles[i].on ? Vec4{0.08f, 0.28f, 0.16f, 0.85f} : Vec4{0.28f, 0.08f, 0.08f, 0.80f};
                hb.addRect(tx, ty, 102.0f, 18.0f, badgeBg);
                hb.addText(tx + 5.0f, ty + 4.0f, 1.35f, toggles[i].label, toggles[i].on ? colGreen : colRed, false);
            }

            hb.addText(px + 12.0f, py + 168.0f, 1.35f,
                       "WASD MOVE | F CAR/BOAT | E ROB | V CAM | Z WIREFRAME", colMuted);
            hb.addText(px + 12.0f, py + 184.0f, 1.35f,
                       "F1 HUD | F4 WEATHER | F12 MENU | BKSP FINAL | [ ] TIME", colMuted);
        } else {
            hb.addRect(18.0f, 18.0f, 152.0f, 24.0f, colBgDark);
            char miniBuf[48];
            std::snprintf(miniBuf, sizeof(miniBuf), "%.0f FPS | F1 HUD", fpsSmooth);
            hb.addText(26.0f, 24.0f, 1.5f, miniBuf, colGold);
        }

        // Top-Center Interactive Debug View Dropdown Selector (open/close with [F12] or click!)
        const bool showDebugDropdownBar = settings.showDebugOverlay || settings.debugMenuOpen || settings.debugViewMode > 0;
        const DebugDropdownLayout dd = DebugDropdownLayout::compute(W, H);
        if (showDebugDropdownBar) {
            const bool activeDbg = (settings.debugViewMode > 0) || settings.debugMenuOpen;
            const Vec4 hdrBg = settings.debugMenuOpen
                ? Vec4{0.06f, 0.11f, 0.18f, 0.94f}
                : Vec4{0.04f, 0.07f, 0.12f, 0.86f};
            const Vec4 hdrBorder = activeDbg ? colCyan : Vec4{0.35f, 0.50f, 0.68f, 0.55f};
            hb.addRect(dd.x, dd.y, dd.w, dd.headerH, hdrBg);
            hb.addRect(dd.x, dd.y, dd.w, 2.5f, activeDbg ? colCyan : colGold);
            hb.addRectOutline(dd.x, dd.y, dd.w, dd.headerH, 1.2f, hdrBorder);

            std::string hdrTxt = std::string("DEBUG [F12]: ") + getDebugViewLabel(settings.debugViewMode);
            if (hdrTxt.size() > 41) hdrTxt = hdrTxt.substr(0, 41);
            hb.addText(dd.x + 10.0f, dd.y + 9.0f, 1.38f, hdrTxt, activeDbg ? colCyan : colWhite, false);

            // Crisp vector dropdown chevron button on the right side of the header
            const float btnX = dd.x + dd.w - 26.0f;
            hb.addRect(btnX, dd.y + 3.0f, 23.0f, dd.headerH - 6.0f, Vec4{0.10f, 0.18f, 0.28f, 0.85f});
            const float cxChev = btnX + 11.5f;
            const float cyChev = dd.y + dd.headerH * 0.5f;
            if (settings.debugMenuOpen) {
                hb.pushTri({cxChev, cyChev - 4.0f}, {cxChev + 5.5f, cyChev + 3.5f}, {cxChev - 5.5f, cyChev + 3.5f}, colCyan);
            } else {
                hb.pushTri({cxChev - 5.5f, cyChev - 3.5f}, {cxChev + 5.5f, cyChev - 3.5f}, {cxChev, cyChev + 4.0f}, colGold);
            }

            if (settings.debugMenuOpen) {
                const float footerH = 22.0f;
                const float totalListH = dd.listH + footerH;
                hb.addRect(dd.x - 2.0f, dd.listY - 2.0f, dd.w + 4.0f, totalListH + 4.0f, Vec4{0.01f, 0.02f, 0.04f, 0.55f});
                hb.addRect(dd.x, dd.listY, dd.w, totalListH, Vec4{0.04f, 0.06f, 0.10f, 0.94f});
                hb.addRectOutline(dd.x, dd.listY, dd.w, totalListH, 1.4f, colCyan);

                const float txtScale = (dd.rowH >= 20.0f) ? 1.40f : 1.25f;
                const float txtPadY = std::max(2.0f, (dd.rowH - 7.0f * txtScale) * 0.5f);
                for (int i = 0; i < DEBUG_VIEW_COUNT; ++i) {
                    const float ry = dd.listY + 4.0f + float(i) * dd.rowH;
                    const bool isSelected = (i == settings.debugViewMode);
                    const bool isHovered  = (i == settings.debugMenuHover);
                    if (isHovered) {
                        hb.addRect(dd.x + 3.0f, ry, dd.w - 6.0f, dd.rowH - 1.0f, Vec4{0.12f, 0.34f, 0.48f, 0.85f});
                    } else if (isSelected) {
                        hb.addRect(dd.x + 3.0f, ry, dd.w - 6.0f, dd.rowH - 1.0f, Vec4{0.18f, 0.16f, 0.06f, 0.78f});
                    }
                    if (isSelected) {
                        hb.addRect(dd.x + 3.0f, ry, 4.0f, dd.rowH - 1.0f, colGold);
                    }
                    const Vec4 rowCol = isHovered ? colWhite : (isSelected ? colGold : colMuted);
                    hb.addText(dd.x + 12.0f, ry + txtPadY, txtScale, getDebugViewLabel(i), rowCol, false);
                    if (isSelected) {
                        hb.addText(dd.x + dd.w - 48.0f, ry + txtPadY, 1.2f, "ACTIVE", colGreen, false);
                    }
                }

                // Footer control hint inside dropdown
                const float fy = dd.listY + dd.listH;
                hb.addRect(dd.x + 2.0f, fy, dd.w - 4.0f, footerH - 2.0f, Vec4{0.06f, 0.09f, 0.15f, 0.92f});
                hb.addText(dd.x + 10.0f, fy + 6.0f, 1.20f,
                           "CLICK ITEM OR UP/DOWN + ENTER  |  BKSP RESET", colCyan, false);
            }
        }

        // Labels & Mip Legend for Mode 18: Runtime Virtual Texture (RVT) Pages Inspector!
        if (settings.debugViewMode == 18) {
            const float aspect = W / std::max(1.0f, H);
            const float pipH = 0.285f;
            const float pipW = pipH / std::max(aspect, 0.5f);
            const float x0 = (1.0f - 0.018f - pipW) * W;
            const float pw = pipW * W;
            const float yTopLabel = 0.255f * H - 20.0f;
            const float yBotLabel = (0.255f + pipH + 0.042f) * H - 20.0f;

            hb.addRect(x0, yTopLabel, pw, 18.0f, Vec4{0.04f, 0.07f, 0.12f, 0.88f});
            hb.addText(x0 + 6.0f, yTopLabel + 5.0f, 1.20f, "RVT PHYSICAL CACHE 16X16", colCyan, false);

            hb.addRect(x0, yBotLabel, pw, 18.0f, Vec4{0.04f, 0.07f, 0.12f, 0.88f});
            hb.addText(x0 + 6.0f, yBotLabel + 5.0f, 1.20f, "RVT PAGE TABLE 256X256", colGold, false);

            // Compact bottom-center RVT Mip-Level Color Legend
            const float legW = 472.0f;
            const float legX = (W - legW) * 0.5f;
            const float legY = H - 36.0f;
            hb.addRect(legX, legY, legW, 24.0f, Vec4{0.04f, 0.06f, 0.10f, 0.90f});
            hb.addRectOutline(legX, legY, legW, 24.0f, 1.0f, colCyan);
            static const char* kMipNames[6] = {"M0 2.5CM", "M1 5CM", "M2 10CM", "M3 20CM", "M4 40CM", "M5+ COARSE"};
            static const Vec4 kMipSwatches[6] = {
                {0.08f, 0.92f, 0.98f, 1.0f},
                {0.16f, 0.90f, 0.36f, 1.0f},
                {0.92f, 0.92f, 0.18f, 1.0f},
                {0.98f, 0.54f, 0.12f, 1.0f},
                {0.95f, 0.20f, 0.24f, 1.0f},
                {0.76f, 0.22f, 0.92f, 1.0f}
            };
            float lx = legX + 8.0f;
            for (int m = 0; m < 6; ++m) {
                hb.addRect(lx, legY + 6.0f, 10.0f, 12.0f, kMipSwatches[m]);
                hb.addText(lx + 14.0f, legY + 8.0f, 1.20f, kMipNames[m], colWhite, false);
                lx += (m == 0) ? 84.0f : ((m == 5) ? 90.0f : 72.0f);
            }
        }

        // Prominent Top-Center Wireframe Mode Indicator when Wireframe or Dark Magenta Overlay is active!
        if (settings.wireframeMode != WireframeMode::Off && !settings.debugMenuOpen) {
            const bool isOverlay = (settings.wireframeMode == WireframeMode::MagentaOverlay);
            const std::string wireTxt = isOverlay
                ? "WIREFRAME [Z]: DARK MAGENTA OVERLAY  (BKSP RESET)"
                : "WIREFRAME [Z]: PURE WIREFRAME WORLD  (BKSP RESET)";
            const float wy = showDebugDropdownBar ? 46.0f : 14.0f;
            const float dw = std::min(W - 40.0f, static_cast<float>(wireTxt.size()) * 9.5f + 26.0f);
            const float dx = (W - dw) * 0.5f;
            const Vec4 borderCol = isOverlay ? Vec4{0.82f, 0.14f, 0.64f, 0.96f} : colCyan;
            hb.addRect(dx, wy, dw, 28.0f, Vec4{0.05f, 0.04f, 0.09f, 0.88f});
            hb.addRectOutline(dx, wy, dw, 28.0f, 1.5f, borderCol);
            hb.addText(dx + 13.0f, wy + 8.0f, 1.5f, wireTxt, borderCol);
        }

        const uint32_t vertCount = static_cast<uint32_t>(std::min<size_t>(cpuHudVerts.size(), MAX_HUD_VERTICES));
        if (vertCount > 0) {
            std::memcpy(frame.hudVB.mapped, cpuHudVerts.data(), vertCount * sizeof(HudVertex));
        }
        return vertCount;
    }

    // ========================================================================
    // Full 13-Pass AAA Vulkan 1.4 Dynamic Rendering Frame Execution
    // ========================================================================
    bool renderFrame(const CityWorld& city, const GameWorld& game,
                     const GraphicsSettings& settings, float dt, HUDState& hudOut) {
        if (!initialized) return false;
        if (width == 0 || height == 0) return true; // Window minimized
        if (framebufferResized) {
            if (!recreateSwapchainAndTargets()) return true;
        }

        FrameData& frame = frames[currentFrame];
        vkWaitForFences(device, 1, &frame.inFlightFence, VK_TRUE, UINT64_MAX);

        uint32_t imageIndex = 0;
        if (headless) {
            imageIndex = currentFrame % static_cast<uint32_t>(swapchainImages.size());
        } else {
            VkResult acqRes = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX,
                                                    frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
            if (acqRes == VK_ERROR_OUT_OF_DATE_KHR) {
                recreateSwapchainAndTargets();
                return true;
            }
            if (acqRes != VK_SUCCESS && acqRes != VK_SUBOPTIMAL_KHR) {
                logMsg(std::string("vkAcquireNextImageKHR failed: ") + vkResultStr(acqRes));
                return false;
            }
        }

        vkResetFences(device, 1, &frame.inFlightFence);

        // Update telemetry in hudOut
        hudOut.fps = fpsSmooth;
        hudOut.frameMs = frameMsSmooth;

        uint32_t waterInstOffset = 0;
        uint32_t waterInstCount = 0;
        uint32_t particleCount = 0;
        updateFrameUniformsAndInstances(city, game, settings, dt, frame, waterInstOffset, waterInstCount, particleCount);
        const uint32_t hudVertCount = buildHudGeometry(city, hudOut, settings, game.simTime(), frame);

        VkCommandBuffer cmd = frame.cmd;
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!vkCheck(vkBeginCommandBuffer(cmd, &cbbi), "vkBeginCommandBuffer")) return false;

        const uint32_t W = swapchainExtent.width;
        const uint32_t H = swapchainExtent.height;
        const uint32_t taaCurr = frameCounter & 1u;

        // --------------------------------------------------------------------
        // PASS 0: Runtime Virtual Texturing (RVT) — Page Table Upload & Amortized GPU Tile Baker!
        // --------------------------------------------------------------------
        if (rvtBakeCount > 0) {
            // Upload updated 256x256 Indirection Page Table
            transitionImage(cmd, rvtPageTable, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            {
                VkBufferImageCopy cp{};
                cp.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                cp.imageExtent = {RVT_PAGE_TABLE_DIM, RVT_PAGE_TABLE_DIM, 1u};
                vkCmdCopyBufferToImage(cmd, frame.rvtPageTableStaging.buffer, rvtPageTable.image,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
            }
            transitionImage(cmd, rvtPageTable, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

            // Transition 4096x4096 physical tile caches -> GENERAL, bake requested 256^2 tiles, -> SHADER_READ_ONLY_OPTIMAL
            transitionImage(cmd, rvtPhysAlbedo, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            transitionImage(cmd, rvtPhysNormalRough, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRvtBakeTile.pipeline);
            VkDescriptorSet rvtSets[2] = {frame.set0, set2RvtBake};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRvtBakeTile.layout, 0, 2, rvtSets, 0, nullptr);
            PushDraw rvtPc{};
            rvtPc.cascadeIndex = rvtBakeCount;
            vkCmdPushConstants(cmd, pipeRvtBakeTile.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &rvtPc);
            vkCmdDispatch(cmd, RVT_TILE_SIZE / 8u, RVT_TILE_SIZE / 8u, rvtBakeCount);

            transitionImage(cmd, rvtPhysAlbedo, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            transitionImage(cmd, rvtPhysNormalRough, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            rvtPhysReady = true;
        }

        // --------------------------------------------------------------------
        // PASS 0b: GPU Compute — 3-Cascade 1024x1024x3 2D FFT Ocean Wave Simulation
        //          & Analytical Slopes / Jacobian Whitecap Foam + 5-Mip Trilinear Chain!
        // --------------------------------------------------------------------
        if (settings.enableWater) {
            const VkPipelineStageFlags2 waterSampleStages =
                VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;

            transitionImage(cmd, oceanDispArray, VK_IMAGE_LAYOUT_GENERAL,
                            waterSampleStages | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            transitionImageRaw(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                               waterSampleStages | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, 3u, 0u, 1u, 0u);

            auto syncOceanCompute = [&]() {
                VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1;
                dep.pMemoryBarriers = &mb;
                vkCmdPipelineBarrier2(cmd, &dep);
            };

            // 0b-1: Horizontal 1D 1024-pt IFFT + Dispersion Evolution (1, 1024, 3)
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanFftStep.pipeline);
            VkDescriptorSet fftSets[2] = {frame.set0, set2OceanFft};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanFftStep.layout, 0, 2, fftSets, 0, nullptr);
            PushDraw fftPc{};
            fftPc.cascadeIndex = 0u;
            vkCmdPushConstants(cmd, pipeOceanFftStep.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &fftPc);
            vkCmdDispatch(cmd, 1u, OCEAN_FFT_SIZE, 3u);
            syncOceanCompute();

            // 0b-2: Vertical 1D 1024-pt IFFT + Choppy 3D Displacement Output (1, 1024, 3)
            fftPc.cascadeIndex = 1u;
            vkCmdPushConstants(cmd, pipeOceanFftStep.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &fftPc);
            vkCmdDispatch(cmd, 1u, OCEAN_FFT_SIZE, 3u);
            syncOceanCompute();

            // 0b-3: Analytical Slopes & Horizontal Folding Jacobian Whitecap Foam (128, 128, 3)
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanFftNormals.pipeline);
            VkDescriptorSet normSets[2] = {frame.set0, set2OceanNormals};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanFftNormals.layout, 0, 2, normSets, 0, nullptr);
            vkCmdDispatch(cmd, OCEAN_FFT_SIZE / 8u, OCEAN_FFT_SIZE / 8u, 3u);

            transitionImage(cmd, oceanDispArray, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            waterSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

            // 0b-4: Generate 5-level hardware trilinear mip chain (1024 -> 512 -> 256 -> 128 -> 64) for alias-free horizon glints!
            transitionImageRaw(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, 3u, 0u, 1u, 0u);
            transitionImageRaw(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               waterSampleStages | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, 3u, 1u, OCEAN_NORM_MIPS - 1u, 0u);

            int32_t mipDim = static_cast<int32_t>(OCEAN_FFT_SIZE);
            for (uint32_t m = 1u; m < OCEAN_NORM_MIPS; ++m) {
                const int32_t nextDim = std::max(1, mipDim >> 1);
                VkImageBlit blit{};
                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1u, 0u, 3u};
                blit.srcOffsets[0] = {0, 0, 0};
                blit.srcOffsets[1] = {mipDim, mipDim, 1};
                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0u, 3u};
                blit.dstOffsets[0] = {0, 0, 0};
                blit.dstOffsets[1] = {nextDim, nextDim, 1};
                vkCmdBlitImage(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               oceanNormFoamArray.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

                transitionImageRaw(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                   waterSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                   VK_IMAGE_ASPECT_COLOR_BIT, 3u, m - 1u, 1u, 0u);
                if (m + 1u < OCEAN_NORM_MIPS) {
                    transitionImageRaw(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT, 3u, m, 1u, 0u);
                } else {
                    transitionImageRaw(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                       VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                       waterSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT, 3u, m, 1u, 0u);
                }
                mipDim = nextDim;
            }
            oceanNormFoamArray.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            // --------------------------------------------------------------------
            // PASS 0c: GPU Compute — 256x256 Interactive Dynamic Ocean Height-Field PDE Solver
            //          (Boats, Swimming Player, Vehicles, Floating Ragdolls, Bullets & Explosions!)
            // --------------------------------------------------------------------
            transitionImage(cmd, oceanRippleCurr, VK_IMAGE_LAYOUT_GENERAL,
                            waterSampleStages | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanRippleSim.pipeline);
            VkDescriptorSet ripSets[2] = {frame.set0, set2OceanRipple};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanRippleSim.layout, 0, 2, ripSets, 0, nullptr);
            PushDraw ripPc{};
            ripPc.param0 = rippleShiftX;
            ripPc.param1 = rippleShiftZ;
            vkCmdPushConstants(cmd, pipeOceanRippleSim.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &ripPc);
            vkCmdDispatch(cmd, 256u / 8u, 256u / 8u, 1u);

            // Copy updated ripple height field -> oceanRipplePrev for next frame's PDE step (zero Set 0 rebind!)
            transitionImage(cmd, oceanRippleCurr, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            transitionImage(cmd, oceanRipplePrev, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            {
                VkImageCopy rc{};
                rc.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                rc.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                rc.extent = {256u, 256u, 1u};
                vkCmdCopyImage(cmd, oceanRippleCurr.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               oceanRipplePrev.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rc);
            }
            transitionImage(cmd, oceanRippleCurr, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                            waterSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            transitionImage(cmd, oceanRipplePrev, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }

        // --------------------------------------------------------------------
        // PASS 1: Dynamic 3D GI Probes + Amortized Live 512x512 3D Cubemap Capture + 6-Mip GGX Prefilter!
        // --------------------------------------------------------------------
        // 1a. Update 16x6x16 3D Dynamic GI Irradiance Probe Grid
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeGiSkyProbes.pipeline);
        {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeGiSkyProbes.layout, 0, 1, &frame.set0, 0, nullptr);
            PushDraw pc{};
            pc.cascadeIndex = 1; // 3D GI grid update
            vkCmdPushConstants(cmd, pipeGiSkyProbes.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pc);
            vkCmdDispatch(cmd,
                          divUp(GI_GRID_X, pipeGiSkyProbes.localSizeX),
                          divUp(GI_GRID_Y, pipeGiSkyProbes.localSizeY),
                          divUp(GI_GRID_Z, pipeGiSkyProbes.localSizeZ));
        }
        bufferBarrier(cmd, giProbeSSBO.buffer, giProbeSSBO.size,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

        // 1b. Live 3D Scene Reflection Probe Capture (all 6 faces on first frame, then 1 amortized face/frame!)
        const uint32_t firstFace = probeInitialized ? (frameCounter % 6u) : 0u;
        const uint32_t faceCount = probeInitialized ? 1u : 6u;
        const VkImageLayout rawOldLayout = probeInitialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        const VkImageLayout cubeOldLayout = probeInitialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;

        transitionImage(cmd, envProbeDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);

        transitionImageRaw(cmd, envProbeRaw.image, rawOldLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, faceCount, 0u, 1u, firstFace);

        setViewportScissor(cmd, ENV_PROBE_RESOLUTION, ENV_PROBE_RESOLUTION);
        const VkDeviceSize probeVbOff = 0;

        for (uint32_t fi = 0; fi < faceCount; ++fi) {
            const uint32_t f = firstFace + fi;
            VkRenderingAttachmentInfo colAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            colAtt.imageView = envProbeRawFaceViews[f];
            colAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            colAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingAttachmentInfo depAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depAtt.imageView = envProbeDepth.view;
            depAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depAtt.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depAtt.clearValue.depthStencil = {1.0f, 0};

            VkRenderingInfo pri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            pri.renderArea = {{0, 0}, {ENV_PROBE_RESOLUTION, ENV_PROBE_RESOLUTION}};
            pri.layerCount = 1;
            pri.colorAttachmentCount = 1;
            pri.pColorAttachments = &colAtt;
            pri.pDepthAttachment = &depAtt;
            vkCmdBeginRendering(cmd, &pri);

            // Sky + clouds background into cubemap face
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeProbeSky);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
            PushDraw skyPc{};
            skyPc.cascadeIndex = f;
            vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &skyPc);
            vkCmdDraw(cmd, 3, 1, 0, 0);

            // Dynamic Quadtree Terrain in 512x512 reflection probe capture
            const uint32_t terrainMeshIdx = static_cast<uint32_t>(MeshID::TerrainPatch);
            if (terrainGlobalCount > 0 && meshSlices[terrainMeshIdx].indexCount > 0) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeTerrainProbe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
                vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &probeVbOff);
                vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
                PushDraw tPc{};
                tPc.instanceOffset = terrainGlobalOffset;
                tPc.cascadeIndex = f;
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &tPc);
                vkCmdDrawIndexed(cmd, meshSlices[terrainMeshIdx].indexCount, terrainGlobalCount,
                                 meshSlices[terrainMeshIdx].firstIndex, meshSlices[terrainMeshIdx].vertexOffset, 0);
            }

            // Actual 3D city geometry (skyscrapers, streets, stores, trees, cars, boats)
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeProbeCapture);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &probeVbOff);
            vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
            for (uint32_t m = 0; m < static_cast<uint32_t>(MeshID::Count); ++m) {
                if (m == static_cast<uint32_t>(MeshID::WaterGrid)) continue;
                const uint32_t cnt = bucketTotalCount[m];
                if (cnt == 0 || meshSlices[m].indexCount == 0) continue;
                PushDraw drawPc{};
                drawPc.instanceOffset = bucketOffset[m];
                drawPc.cascadeIndex = f;
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &drawPc);
                vkCmdDrawIndexed(cmd, meshSlices[m].indexCount, cnt, meshSlices[m].firstIndex, meshSlices[m].vertexOffset, 0);
            }
            vkCmdEndRendering(cmd);
        }

        // 1c. Copy captured mip 0 -> envProbeCube mip 0 (mirror roughness=0), then generate mips 1..5 on envProbeRaw!
        transitionImageRaw(cmd, envProbeRaw.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, faceCount, 0u, 1u, firstFace);
        transitionImageRaw(cmd, envProbeCube.image, cubeOldLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, faceCount, 0u, 1u, firstFace);
        {
            VkImageCopy cp{};
            cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, firstFace, faceCount};
            cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, firstFace, faceCount};
            cp.extent = {ENV_PROBE_RESOLUTION, ENV_PROBE_RESOLUTION, 1u};
            vkCmdCopyImage(cmd, envProbeRaw.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           envProbeCube.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        }
        transitionImageRaw(cmd, envProbeCube.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, faceCount, 0u, 1u, firstFace);

        // Generate mips 1..5 on envProbeRaw via vkCmdBlitImage for Filtered Importance Sampling in GGX prefilter
        transitionImageRaw(cmd, envProbeRaw.image, rawOldLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, faceCount, 1u, ENV_PROBE_MIP_LEVELS - 1u, firstFace);

        int32_t mipW = static_cast<int32_t>(ENV_PROBE_RESOLUTION);
        for (uint32_t m = 1u; m < ENV_PROBE_MIP_LEVELS; ++m) {
            const int32_t nextW = std::max(1, mipW / 2);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1u, firstFace, faceCount};
            blit.srcOffsets[1]  = {mipW, mipW, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, firstFace, faceCount};
            blit.dstOffsets[1]  = {nextW, nextW, 1};
            vkCmdBlitImage(cmd,
                           envProbeRaw.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           envProbeRaw.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, VK_FILTER_LINEAR);

            transitionImageRaw(cmd, envProbeRaw.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, faceCount, m - 1u, 1u, firstFace);
            if (m + 1u < ENV_PROBE_MIP_LEVELS) {
                transitionImageRaw(cmd, envProbeRaw.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                   VK_IMAGE_ASPECT_COLOR_BIT, faceCount, m, 1u, firstFace);
            } else {
                transitionImageRaw(cmd, envProbeRaw.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                   VK_IMAGE_ASPECT_COLOR_BIT, faceCount, m, 1u, firstFace);
            }
            mipW = nextW;
        }
        envProbeRaw.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        // 1d. True GPU Split-Sum GGX Importance-Sampled Prefilter for mips 1..5 of envProbeCube!
        // Transition all 6 cube layers of mips 1..5 to match the 6-layer image2DArray storage view cleanly.
        transitionImageRaw(cmd, envProbeCube.image, cubeOldLayout, VK_IMAGE_LAYOUT_GENERAL,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, 6u, 1u, ENV_PROBE_MIP_LEVELS - 1u, 0u);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeEnvPrefilter.pipeline);
        for (uint32_t m = 1u; m < ENV_PROBE_MIP_LEVELS; ++m) {
            const uint32_t mSize = std::max(1u, ENV_PROBE_RESOLUTION >> m);
            VkDescriptorSet pfSets[3] = {frame.set0, set1EnvRawRead, set2EnvPrefilterMip[m]};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeEnvPrefilter.layout, 0, 3, pfSets, 0, nullptr);
            PushDraw pfPc{};
            pfPc.cascadeIndex = (faceCount == 6u) ? 6u : firstFace;
            pfPc.param0 = static_cast<float>(m) / static_cast<float>(ENV_PROBE_MIP_LEVELS - 1u); // roughness 0.2..1.0
            pfPc.param1 = static_cast<float>(ENV_PROBE_RESOLUTION);
            vkCmdPushConstants(cmd, pipeEnvPrefilter.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pfPc);
            vkCmdDispatch(cmd,
                          divUp(mSize, pipeEnvPrefilter.localSizeX),
                          divUp(mSize, pipeEnvPrefilter.localSizeY),
                          (faceCount == 6u) ? 6u : 1u);
        }

        transitionImageRaw(cmd, envProbeCube.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, 6u, 1u, ENV_PROBE_MIP_LEVELS - 1u, 0u);
        envProbeCube.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        if (!probeInitialized || (firstFace == 5u)) {
            activeProbeOrigin = pendingProbeOrigin;
            probeInitialized = true;
        }

        // --------------------------------------------------------------------
        // PASS 2: Graphics — Cascaded Shadow Maps (4 cascades @ 2048x2048)
        // --------------------------------------------------------------------
        transitionImage(cmd, csmShadowMap, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);

        VkDeviceSize vbOffset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &vbOffset);
        vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeShadowCsm);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
        setViewportScissor(cmd, CSM_RESOLUTION, CSM_RESOLUTION);

        for (uint32_t c = 0; c < MAX_CSM_CASCADES; ++c) {
            VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depthAtt.imageView = csmLayerViews[c];
            depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depthAtt.clearValue.depthStencil = {1.0f, 0};

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {CSM_RESOLUTION, CSM_RESOLUTION}};
            ri.layerCount = 1;
            ri.pDepthAttachment = &depthAtt;
            vkCmdBeginRendering(cmd, &ri);

            if (settings.enableCSM) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeShadowCsm);
                for (uint32_t m = 0; m < static_cast<uint32_t>(MeshID::Count); ++m) {
                    if (bucketShadowCount[m] == 0 || meshSlices[m].indexCount == 0) continue;
                    PushDraw p{};
                    p.instanceOffset = bucketOffset[m];
                    p.cascadeIndex = c;
                    vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &p);
                    vkCmdDrawIndexed(cmd, meshSlices[m].indexCount, bucketShadowCount[m],
                                     meshSlices[m].firstIndex, meshSlices[m].vertexOffset, 0);
                }
                const uint32_t terrainMeshIdx = static_cast<uint32_t>(MeshID::TerrainPatch);
                if (terrainGlobalCount > 0 && meshSlices[terrainMeshIdx].indexCount > 0) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeTerrainShadow);
                    PushDraw tp{};
                    tp.instanceOffset = terrainGlobalOffset;
                    tp.cascadeIndex = c;
                    vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &tp);
                    vkCmdDrawIndexed(cmd, meshSlices[terrainMeshIdx].indexCount, terrainGlobalCount,
                                     meshSlices[terrainMeshIdx].firstIndex, meshSlices[terrainMeshIdx].vertexOffset, 0);
                }
            }
            vkCmdEndRendering(cmd);
        }

        transitionImage(cmd, csmShadowMap, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);

        // --------------------------------------------------------------------
        // PASS 3: Graphics — G-Buffer (4 MRTs + Depth)
        // --------------------------------------------------------------------
        transitionImage(cmd, gbufAlbedo,   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        transitionImage(cmd, gbufNormal,   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        transitionImage(cmd, gbufMaterial, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        transitionImage(cmd, gbufVelocity, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        transitionImage(cmd, depthTex,     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);

        {
            VkRenderingAttachmentInfo colorAtts[4]{};
            VkImageView gbufViews[4] = {gbufAlbedo.view, gbufNormal.view, gbufMaterial.view, gbufVelocity.view};
            for (int i = 0; i < 4; ++i) {
                colorAtts[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                colorAtts[i].imageView = gbufViews[i];
                colorAtts[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                colorAtts[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                colorAtts[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                colorAtts[i].clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
            }
            VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depthAtt.imageView = depthTex.view;
            depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depthAtt.clearValue.depthStencil = {1.0f, 0};

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {W, H}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 4;
            ri.pColorAttachments = colorAtts;
            ri.pDepthAttachment = &depthAtt;
            vkCmdBeginRendering(cmd, &ri);

            setViewportScissor(cmd, W, H);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);

            // 3a. CDLOD Quadtree Heightmap Terrain -> G-Buffer
            const uint32_t terrainMeshIdx = static_cast<uint32_t>(MeshID::TerrainPatch);
            if (terrainCamCount > 0 && meshSlices[terrainMeshIdx].indexCount > 0) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeTerrainGBuffer);
                PushDraw tp{};
                tp.instanceOffset = 0;
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &tp);
                vkCmdDrawIndexed(cmd, meshSlices[terrainMeshIdx].indexCount, terrainCamCount,
                                 meshSlices[terrainMeshIdx].firstIndex, meshSlices[terrainMeshIdx].vertexOffset, 0);
            }

            // 3b. Instanced City, Buildings, Roads, Vehicles, Characters & Props -> G-Buffer
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGBuffer);

            for (uint32_t m = 0; m < static_cast<uint32_t>(MeshID::Count); ++m) {
                if (bucketTotalCount[m] == 0 || meshSlices[m].indexCount == 0) continue;
                PushDraw p{};
                p.instanceOffset = bucketOffset[m];
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &p);
                vkCmdDrawIndexed(cmd, meshSlices[m].indexCount, bucketTotalCount[m],
                                 meshSlices[m].firstIndex, meshSlices[m].vertexOffset, 0);
            }
            vkCmdEndRendering(cmd);
        }

        // Copy opaque scene depth -> sceneDepthCopy for hazard-free underwater refraction in Pass 8
        transitionImage(cmd, depthTex, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        transitionImage(cmd, sceneDepthCopy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        {
            VkImageCopy cp{};
            cp.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            cp.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            cp.extent = {W, H, 1};
            vkCmdCopyImage(cmd, depthTex.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           sceneDepthCopy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        }
        transitionImage(cmd, sceneDepthCopy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);

        // --------------------------------------------------------------------
        // PASS 3b: Graphics — Deferred G-Buffer Decals (Crosswalks, Manholes, Puddles,
        //          Cracks, Grime + Live Drift Skidmarks, Bullet Holes & Blast Craters!)
        // --------------------------------------------------------------------
        const uint32_t decalCubeIdx = static_cast<uint32_t>(MeshID::DecalCube);
        if (activeDecalCount > 0 && meshSlices[decalCubeIdx].indexCount > 0) {
            auto syncGbufColorAttach = [&]() {
                VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                mb.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                mb.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                mb.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                mb.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1;
                dep.pMemoryBarriers = &mb;
                vkCmdPipelineBarrier2(cmd, &dep);
            };
            syncGbufColorAttach();

            // Sub-pass 3b-1: Blend Albedo RGB + World Normal RGB into gbufAlbedo & gbufNormal
            VkRenderingAttachmentInfo decAtts1[2]{};
            decAtts1[0].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            decAtts1[0].imageView = gbufAlbedo.view;
            decAtts1[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            decAtts1[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            decAtts1[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            decAtts1[1].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            decAtts1[1].imageView = gbufNormal.view;
            decAtts1[1].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            decAtts1[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            decAtts1[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo dri1{VK_STRUCTURE_TYPE_RENDERING_INFO};
            dri1.renderArea = {{0, 0}, {W, H}};
            dri1.layerCount = 1;
            dri1.colorAttachmentCount = 2;
            dri1.pColorAttachments = decAtts1;
            vkCmdBeginRendering(cmd, &dri1);

            setViewportScissor(cmd, W, H);
            VkDescriptorSet decSets[2] = {frame.set0, set1Decal};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeDecalAlbedoNorm);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Set1Push, 0, 2, decSets, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
            PushDraw decPc{};
            vkCmdPushConstants(cmd, layoutSet0Set1Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &decPc);
            vkCmdDrawIndexed(cmd, meshSlices[decalCubeIdx].indexCount, activeDecalCount,
                             meshSlices[decalCubeIdx].firstIndex, meshSlices[decalCubeIdx].vertexOffset, 0);
            vkCmdEndRendering(cmd);

            syncGbufColorAttach();

            // Sub-pass 3b-2: Blend AO (MIN), Roughness (MIN), Metallic & Clearcoat (MAX)
            VkRenderingAttachmentInfo decAtts2[3]{};
            decAtts2[0] = decAtts1[0];
            decAtts2[1] = decAtts1[1];
            decAtts2[2].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            decAtts2[2].imageView = gbufMaterial.view;
            decAtts2[2].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            decAtts2[2].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            decAtts2[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo dri2{VK_STRUCTURE_TYPE_RENDERING_INFO};
            dri2.renderArea = {{0, 0}, {W, H}};
            dri2.layerCount = 1;
            dri2.colorAttachmentCount = 3;
            dri2.pColorAttachments = decAtts2;
            vkCmdBeginRendering(cmd, &dri2);

            setViewportScissor(cmd, W, H);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeDecalPbrProps);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Set1Push, 0, 2, decSets, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdPushConstants(cmd, layoutSet0Set1Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &decPc);
            vkCmdDrawIndexed(cmd, meshSlices[decalCubeIdx].indexCount, activeDecalCount,
                             meshSlices[decalCubeIdx].firstIndex, meshSlices[decalCubeIdx].vertexOffset, 0);
            vkCmdEndRendering(cmd);
        }

        // Transition G-Buffer & Depth -> SHADER_READ_ONLY_OPTIMAL
        const VkPipelineStageFlags2 readStages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        transitionImage(cmd, gbufAlbedo,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, gbufNormal,   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, gbufMaterial, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, gbufVelocity, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, depthTex,     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, readStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);

        // --------------------------------------------------------------------
        // PASS 4: Compute — SSAO -> SSAO Bilateral Blur -> SSSS Contact Shadows
        // --------------------------------------------------------------------
        // 4a. SSAO -> ssaoRaw
        transitionImage(cmd, ssaoRaw, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeSsao.pipeline);
        {
            VkDescriptorSet sets[3] = {frame.set0, set1SsaoGen, set2SsaoRaw};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeSsao.layout, 0, 3, sets, 0, nullptr);
            vkCmdDispatch(cmd, divUp(W, pipeSsao.localSizeX), divUp(H, pipeSsao.localSizeY), 1);
        }
        transitionImage(cmd, ssaoRaw, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // 4b. SSAO Blur -> ssaoBlur
        transitionImage(cmd, ssaoBlur, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeSsaoBlur.pipeline);
        {
            VkDescriptorSet sets[3] = {frame.set0, set1SsaoBlur, set2SsaoBlur};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeSsaoBlur.layout, 0, 3, sets, 0, nullptr);
            vkCmdDispatch(cmd, divUp(W, pipeSsaoBlur.localSizeX), divUp(H, pipeSsaoBlur.localSizeY), 1);
        }
        transitionImage(cmd, ssaoBlur, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // 4c. GPU Depth-Buffer Analysis for SDSM (writes minSceneDepth / maxSceneDepth into exposureSSBO)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeCsmDepthReduce.pipeline);
        {
            VkDescriptorSet sets[2] = {frame.set0, set1SsaoGen};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeCsmDepthReduce.layout, 0, 2, sets, 0, nullptr);
            vkCmdDispatch(cmd, 1, 1, 1);
        }
        bufferBarrier(cmd, exposureSSBO.buffer, exposureSSBO.size,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT);

        // Helper for Fullscreen Triangle Graphics Passes
        auto runFullscreenPass = [&](GpuImage& dst, VkPipeline pipe, VkPipelineLayout layout,
                                     VkDescriptorSet set1, VkAttachmentLoadOp loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                     const PushDraw* pushPtr = nullptr) {
            transitionImage(cmd, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | (loadOp == VK_ATTACHMENT_LOAD_OP_LOAD ? VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT : 0));

            VkRenderingAttachmentInfo att{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            att.imageView = dst.view;
            att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            att.loadOp = loadOp;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {dst.width, dst.height}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &att;
            vkCmdBeginRendering(cmd, &ri);

            setViewportScissor(cmd, dst.width, dst.height);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            VkDescriptorSet sets[2] = {frame.set0, set1};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, nullptr);
            if (pushPtr) {
                vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), pushPtr);
            }
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
        };

        // --------------------------------------------------------------------
        // PASS 5: Graphics — Deferred PBR Lighting -> hdrLit
        // --------------------------------------------------------------------
        runFullscreenPass(hdrLit, pipeDeferredLighting, layoutSet0Set1Push, set1Deferred);
        transitionImage(cmd, hdrLit, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // --------------------------------------------------------------------
        // PASS 6: Graphics — Screen-Space Reflections (SSR) -> ssrTex
        // --------------------------------------------------------------------
        runFullscreenPass(ssrTex, pipeSsr, layoutSet0Set1Push, set1Ssr);
        transitionImage(cmd, ssrTex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // --------------------------------------------------------------------
        // PASS 6b: Graphics — Half-Res SIGGRAPH Temporal Volumetric Clouds -> cloudHistory[taaCurr]
        // --------------------------------------------------------------------
        runFullscreenPass(cloudHistory[taaCurr], pipeVolumetricClouds, layoutSet0Set1Push, set1Cloud[taaCurr]);
        transitionImage(cmd, cloudHistory[taaCurr], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // --------------------------------------------------------------------
        // PASS 7: Graphics — Volumetric Sky, Bilateral Cloud Upsample, 3D Fog & God Rays -> hdrComposite
        // --------------------------------------------------------------------
        runFullscreenPass(hdrComposite, pipeVolumetricSkyFog, layoutSet0Set1Push, set1Volumetric[taaCurr]);

        // --------------------------------------------------------------------
        // PASS 8: Graphics — Gerstner Ocean & Harbor Water onto hdrComposite
        // (Reads hdrLit + sceneDepthCopy; writes hdrComposite + depthTex!)
        // --------------------------------------------------------------------
        transitionImageRaw(cmd, hdrComposite.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT);
        transitionImage(cmd, depthTex, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);

        const uint32_t waterMeshIdx = static_cast<uint32_t>(MeshID::WaterGrid);
        if (settings.enableWater && waterProjectedVisible && waterInstCount > 0 && meshSlices[waterMeshIdx].indexCount > 0) {
            VkRenderingAttachmentInfo colAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            colAtt.imageView = hdrComposite.view;
            colAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            colAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingAttachmentInfo depAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depAtt.imageView = depthTex.view;
            depAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            depAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {W, H}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &colAtt;
            ri.pDepthAttachment = &depAtt;
            vkCmdBeginRendering(cmd, &ri);

            setViewportScissor(cmd, W, H);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeWater);
            VkDescriptorSet sets[2] = {frame.set0, set1Water};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Set1Push, 0, 2, sets, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);

            PushDraw pw{};
            pw.instanceOffset = waterInstOffset;
            vkCmdPushConstants(cmd, layoutSet0Set1Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pw);
            vkCmdDrawIndexed(cmd, meshSlices[waterMeshIdx].indexCount, waterInstCount,
                             meshSlices[waterMeshIdx].firstIndex, meshSlices[waterMeshIdx].vertexOffset, 0);
            vkCmdEndRendering(cmd);
        }

        // --------------------------------------------------------------------
        // PASS 9: Graphics — HDR Billboard Particles onto hdrComposite
        // --------------------------------------------------------------------
        if (particleCount > 0) {
            transitionImageRaw(cmd, hdrComposite.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
            transitionImageRaw(cmd, depthTex.image, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                               VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                               VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                               VK_IMAGE_ASPECT_DEPTH_BIT);
            VkRenderingAttachmentInfo colAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            colAtt.imageView = hdrComposite.view;
            colAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            colAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingAttachmentInfo depAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depAtt.imageView = depthTex.view;
            depAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            depAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {W, H}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &colAtt;
            ri.pDepthAttachment = &depAtt;
            vkCmdBeginRendering(cmd, &ri);

            setViewportScissor(cmd, W, H);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeParticles);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
            VkDeviceSize pOff = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &frame.particleVB.buffer, &pOff);
            vkCmdDraw(cmd, 6, particleCount, 0, 0);
            vkCmdEndRendering(cmd);
        }

        // Transition hdrComposite & depthTex -> SHADER_READ_ONLY_OPTIMAL for TAA & PostFX
        transitionImage(cmd, hdrComposite, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, depthTex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);

        // --------------------------------------------------------------------
        // PASS 10: Graphics — Temporal Anti-Aliasing (TAA) -> taaHistory[curr]
        // --------------------------------------------------------------------
        runFullscreenPass(taaHistory[taaCurr], pipeTaa, layoutSet0Set1Push, set1Taa[taaCurr]);
        transitionImage(cmd, taaHistory[taaCurr], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // --------------------------------------------------------------------
        // PASS 11: Compute Auto-Exposure + 4-Level Dual-Kawase Bloom Chain
        // --------------------------------------------------------------------
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeAutoExposure.pipeline);
        {
            VkDescriptorSet aeSets[2] = {frame.set0, set1PostFx[taaCurr]};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeAutoExposure.layout, 0, 2, aeSets, 0, nullptr);
            PushDraw pae{};
            pae.param0 = clampf(dt, 0.001f, 0.1f);
            vkCmdPushConstants(cmd, pipeAutoExposure.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pae);
            vkCmdDispatch(cmd, 1, 1, 1);
        }
        bufferBarrier(cmd, exposureSSBO.buffer, exposureSSBO.size,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

        // Bloom Downsample (4 steps)
        for (uint32_t i = 0; i < BLOOM_MIP_COUNT; ++i) {
            const uint32_t srcW = (i == 0) ? W : bloomMip[i - 1].width;
            const uint32_t srcH = (i == 0) ? H : bloomMip[i - 1].height;
            VkDescriptorSet srcSet = (i == 0) ? set1BloomFromTaa[taaCurr] : set1BloomFromMip[i - 1];
            PushDraw pb{};
            pb.cascadeIndex = i;
            pb.param0 = 1.0f / static_cast<float>(srcW);
            pb.param1 = 1.0f / static_cast<float>(srcH);
            runFullscreenPass(bloomMip[i], pipeBloomDown, layoutSet0BloomPush, srcSet,
                              VK_ATTACHMENT_LOAD_OP_DONT_CARE, &pb);
            transitionImage(cmd, bloomMip[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }

        // Bloom Upsample (3 steps, additive blend)
        for (int i = static_cast<int>(BLOOM_MIP_COUNT) - 2; i >= 0; --i) {
            const uint32_t srcIdx = static_cast<uint32_t>(i + 1);
            const uint32_t dstIdx = static_cast<uint32_t>(i);
            PushDraw pb{};
            pb.cascadeIndex = srcIdx;
            pb.param0 = 1.0f / static_cast<float>(bloomMip[srcIdx].width);
            pb.param1 = 1.0f / static_cast<float>(bloomMip[srcIdx].height);
            runFullscreenPass(bloomMip[dstIdx], pipeBloomUp, layoutSet0BloomPush, set1BloomFromMip[srcIdx],
                              VK_ATTACHMENT_LOAD_OP_LOAD, &pb);
            transitionImage(cmd, bloomMip[dstIdx], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }

        // --------------------------------------------------------------------
        // PASS 12: Graphics — Post FX (Tonemap + Bloom + Lens Flare) -> Swapchain / Offscreen Target
        // --------------------------------------------------------------------
        transitionImageRaw(cmd, swapchainImages[imageIndex], swapchainLayouts[imageIndex],
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT);
        swapchainLayouts[imageIndex] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        {
            VkRenderingAttachmentInfo att{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            att.imageView = swapchainImageViews[imageIndex];
            att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {W, H}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &att;
            vkCmdBeginRendering(cmd, &ri);

            setViewportScissor(cmd, W, H);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePostFx);
            VkDescriptorSet sets[2] = {frame.set0, set1PostFx[taaCurr]};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Set1Push, 0, 2, sets, 0, nullptr);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
        }

        // --------------------------------------------------------------------
        // PASS 12b: Graphics — World Wireframe View (Mode 1: Pure Wireframe | Mode 2: Dark Magenta Overlay)
        // --------------------------------------------------------------------
        if (settings.wireframeMode != WireframeMode::Off && fillModeNonSolidSupported &&
            pipeWireMesh && pipeWireTerrain && pipeWireWater) {
            const bool isOverlay = (settings.wireframeMode == WireframeMode::MagentaOverlay);

            transitionImageRaw(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
            transitionImage(cmd, depthTex, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                            VK_IMAGE_ASPECT_DEPTH_BIT);

            VkRenderingAttachmentInfo wColAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            wColAtt.imageView = swapchainImageViews[imageIndex];
            wColAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            wColAtt.loadOp = isOverlay ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
            wColAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            wColAtt.clearValue.color = {{0.045f, 0.060f, 0.095f, 1.0f}};

            VkRenderingAttachmentInfo wDepAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            wDepAtt.imageView = depthTex.view;
            wDepAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
            wDepAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            wDepAtt.storeOp = VK_ATTACHMENT_STORE_OP_NONE;

            VkRenderingInfo wri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            wri.renderArea = {{0, 0}, {W, H}};
            wri.layerCount = 1;
            wri.colorAttachmentCount = 1;
            wri.pColorAttachments = &wColAtt;
            wri.pDepthAttachment = &wDepAtt;
            vkCmdBeginRendering(cmd, &wri);

            setViewportScissor(cmd, W, H);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layoutSet0Push, 0, 1, &frame.set0, 0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);

            const float wireModeParam = isOverlay ? 2.0f : 1.0f;

            // 1. CDLOD Quadtree Heightmap Terrain Wireframe
            const uint32_t terrainMeshIdx = static_cast<uint32_t>(MeshID::TerrainPatch);
            if (terrainCamCount > 0 && meshSlices[terrainMeshIdx].indexCount > 0) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeWireTerrain);
                PushDraw tp{};
                tp.instanceOffset = 0;
                tp.param0 = wireModeParam;
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &tp);
                vkCmdDrawIndexed(cmd, meshSlices[terrainMeshIdx].indexCount, terrainCamCount,
                                 meshSlices[terrainMeshIdx].firstIndex, meshSlices[terrainMeshIdx].vertexOffset, 0);
            }

            // 2. All Instanced City, Buildings, Roads, Bridges, Vehicles, Skinned Characters & Props Wireframe
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeWireMesh);
            for (uint32_t m = 0; m < static_cast<uint32_t>(MeshID::Count); ++m) {
                if (bucketTotalCount[m] == 0 || meshSlices[m].indexCount == 0) continue;
                PushDraw mp{};
                mp.instanceOffset = bucketOffset[m];
                mp.param0 = wireModeParam;
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &mp);
                vkCmdDrawIndexed(cmd, meshSlices[m].indexCount, bucketTotalCount[m],
                                 meshSlices[m].firstIndex, meshSlices[m].vertexOffset, 0);
            }

            // 3. Simulated Screen-Space Projected FFT Ocean Water Wireframe
            const uint32_t waterMeshIdx = static_cast<uint32_t>(MeshID::WaterGrid);
            if (settings.enableWater && waterProjectedVisible && waterInstCount > 0 && meshSlices[waterMeshIdx].indexCount > 0) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeWireWater);
                PushDraw wp{};
                wp.instanceOffset = waterInstOffset;
                wp.param0 = wireModeParam;
                vkCmdPushConstants(cmd, layoutSet0Push, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &wp);
                vkCmdDrawIndexed(cmd, meshSlices[waterMeshIdx].indexCount, waterInstCount,
                                 meshSlices[waterMeshIdx].firstIndex, meshSlices[waterMeshIdx].vertexOffset, 0);
            }

            vkCmdEndRendering(cmd);

            transitionImage(cmd, depthTex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                            VK_IMAGE_ASPECT_DEPTH_BIT);
        }

        // --------------------------------------------------------------------
        // PASS 13: Graphics — 2D Vector + 5x7 Pixel Font HUD -> Swapchain
        // --------------------------------------------------------------------
        if (hudVertCount > 0) {
            transitionImageRaw(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
            VkRenderingAttachmentInfo att{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            att.imageView = swapchainImageViews[imageIndex];
            att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = {{0, 0}, {W, H}};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &att;
            vkCmdBeginRendering(cmd, &ri);

            setViewportScissor(cmd, W, H);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeHud);
            VkDeviceSize hudOff = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &frame.hudVB.buffer, &hudOff);
            vkCmdDraw(cmd, hudVertCount, 1, 0, 0);
            vkCmdEndRendering(cmd);
        }

        const bool doReadback = headless && captureNextFrame && offscreenReadbackBuf.buffer && offscreenReadbackBuf.mapped;
        if (headless) {
            if (doReadback) {
                transitionImageRaw(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                   VK_IMAGE_ASPECT_COLOR_BIT);
                swapchainLayouts[imageIndex] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                VkBufferImageCopy region{};
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                region.imageExtent = {W, H, 1u};
                vkCmdCopyImageToBuffer(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       offscreenReadbackBuf.buffer, 1, &region);

                bufferBarrier(cmd, offscreenReadbackBuf.buffer, offscreenReadbackBuf.size,
                              VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
            }

            if (!vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer")) return false;

            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &cmd;
            if (!vkCheck(vkQueueSubmit(graphicsQueue, 1, &submit, frame.inFlightFence), "vkQueueSubmit(headless)")) return false;

            if (doReadback) {
                vkWaitForFences(device, 1, &frame.inFlightFence, VK_TRUE, UINT64_MAX);
                hasCapturedFrame = true;
                captureNextFrame = false;
            }
        } else {
            const bool doWindowReadback = captureNextFrame && swapchainSupportsTransferSrc &&
                                          offscreenReadbackBuf.buffer && offscreenReadbackBuf.mapped;
            if (doWindowReadback) {
                transitionImageRaw(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                   VK_IMAGE_ASPECT_COLOR_BIT);

                VkBufferImageCopy region{};
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                region.imageExtent = {W, H, 1u};
                vkCmdCopyImageToBuffer(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       offscreenReadbackBuf.buffer, 1, &region);

                bufferBarrier(cmd, offscreenReadbackBuf.buffer, offscreenReadbackBuf.size,
                              VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);

                transitionImageRaw(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                                   VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0,
                                   VK_IMAGE_ASPECT_COLOR_BIT);
            } else {
                // Transition Swapchain Image -> PRESENT_SRC_KHR
                transitionImageRaw(cmd, swapchainImages[imageIndex], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0,
                                   VK_IMAGE_ASPECT_COLOR_BIT);
            }
            swapchainLayouts[imageIndex] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

            if (!vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer")) return false;

            // Submit & Present
            VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.waitSemaphoreCount = 1;
            submit.pWaitSemaphores = &frame.imageAvailable;
            submit.pWaitDstStageMask = &waitStage;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &cmd;
            submit.signalSemaphoreCount = 1;
            submit.pSignalSemaphores = &swapchainRenderFinished[imageIndex];
            if (!vkCheck(vkQueueSubmit(graphicsQueue, 1, &submit, frame.inFlightFence), "vkQueueSubmit")) return false;

            if (doWindowReadback) {
                vkWaitForFences(device, 1, &frame.inFlightFence, VK_TRUE, UINT64_MAX);
                hasCapturedFrame = true;
                captureNextFrame = false;
            }

            VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            present.waitSemaphoreCount = 1;
            present.pWaitSemaphores = &swapchainRenderFinished[imageIndex];
            present.swapchainCount = 1;
            present.pSwapchains = &swapchain;
            present.pImageIndices = &imageIndex;
            VkResult presRes = vkQueuePresentKHR(presentQueue, &present);
            if (presRes == VK_ERROR_OUT_OF_DATE_KHR || presRes == VK_SUBOPTIMAL_KHR || framebufferResized) {
                recreateSwapchainAndTargets();
            } else if (presRes != VK_SUCCESS) {
                logMsg(std::string("vkQueuePresentKHR failed: ") + vkResultStr(presRes));
                return false;
            }
        }

        taaHistoryValid = true;
        cloudHistoryValid = true;
        currentFrame = (currentFrame + 1u) % MAX_FRAMES_IN_FLIGHT;
        frameCounter++;
        return true;
    }

    // One-time GPU Compute Baker for 128^3 Perlin-Worley + 64^3 Worley/Curl Cloud LUTs,
    // 512^2 Synoptic Weather Map & 1024^2 Heightmap-Derived World-Space Wetness Map!
    bool bakeCloudAndWetnessLuts() {
        VkCommandBuffer cmd = beginOneTimeCommands();
        if (!cmd) return false;

        transitionImage(cmd, cloudShapeTex3D, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transitionImage(cmd, cloudDetailTex3D, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transitionImage(cmd, cloudWeatherTex2D, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transitionImage(cmd, wetnessMapTex, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        // 1. 128^3 Perlin-Worley + 3-Octave Worley Base Cloud Shape LUT
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeCloudLutGen.pipeline);
        {
            VkDescriptorSet sets[2] = {frames[0].set0, set2CloudShape3D};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeCloudLutGen.layout, 0, 2, sets, 0, nullptr);
            PushDraw pc{};
            pc.cascadeIndex = 0u;
            vkCmdPushConstants(cmd, pipeCloudLutGen.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pc);
            vkCmdDispatch(cmd, 128u / 8u, 128u / 8u, 128u / 4u);
        }
        // 2. 64^3 High-Freq Worley Erosion + 3D Curl Warp LUT
        {
            VkDescriptorSet sets[2] = {frames[0].set0, set2CloudDetail3D};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeCloudLutGen.layout, 0, 2, sets, 0, nullptr);
            PushDraw pc{};
            pc.cascadeIndex = 1u;
            vkCmdPushConstants(cmd, pipeCloudLutGen.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pc);
            vkCmdDispatch(cmd, 64u / 8u, 64u / 8u, 64u / 4u);
        }
        // 3. 512^2 Synoptic Cloud Weather Map + 1024^2 Heightmap-Derived World-Space Wetness & Puddle Map
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeWeatherWetnessGen.pipeline);
        {
            VkDescriptorSet sets[2] = {frames[0].set0, set2WeatherWetness};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeWeatherWetnessGen.layout, 0, 2, sets, 0, nullptr);
            PushDraw pc{};
            pc.cascadeIndex = 0u;
            vkCmdPushConstants(cmd, pipeWeatherWetnessGen.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pc);
            vkCmdDispatch(cmd, 512u / 8u, 512u / 8u, 1u);

            pc.cascadeIndex = 1u;
            vkCmdPushConstants(cmd, pipeWeatherWetnessGen.layout, VK_SHADER_STAGE_ALL, 0, sizeof(PushDraw), &pc);
            vkCmdDispatch(cmd, 1024u / 8u, 1024u / 8u, 1u);
        }

        const VkPipelineStageFlags2 sampleStages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        transitionImage(cmd, cloudShapeTex3D, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        sampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, cloudDetailTex3D, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        sampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, cloudWeatherTex2D, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        sampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, wetnessMapTex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        sampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        // 4. Startup 3-Cascade 1024x1024x3 Tessendorf/JONSWAP Ocean FFT Initial Spectrum h0(k) + Zero Ripple Buffers!
        transitionImage(cmd, oceanH0Tex, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transitionImage(cmd, oceanFftTemp0, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        transitionImage(cmd, oceanFftTemp1, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanFftInit.pipeline);
        {
            VkDescriptorSet sets[2] = {frames[0].set0, set2OceanFft};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeOceanFftInit.layout, 0, 2, sets, 0, nullptr);
            vkCmdDispatch(cmd, OCEAN_FFT_SIZE / 8u, OCEAN_FFT_SIZE / 8u, 3u);
        }

        VkClearColorValue zeroClear{};
        VkImageSubresourceRange arrRange{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 3u};
        VkImageSubresourceRange arrNormRange{VK_IMAGE_ASPECT_COLOR_BIT, 0u, OCEAN_NORM_MIPS, 0u, 3u};
        VkImageSubresourceRange singleRange{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        transitionImage(cmd, oceanDispArray, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        transitionImage(cmd, oceanNormFoamArray, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        transitionImage(cmd, oceanRipplePrev, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        transitionImage(cmd, oceanRippleCurr, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdClearColorImage(cmd, oceanDispArray.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClear, 1, &arrRange);
        vkCmdClearColorImage(cmd, oceanNormFoamArray.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClear, 1, &arrNormRange);
        vkCmdClearColorImage(cmd, oceanRipplePrev.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClear, 1, &singleRange);
        vkCmdClearColorImage(cmd, oceanRippleCurr.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClear, 1, &singleRange);

        const VkPipelineStageFlags2 oceanSampleStages =
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        transitionImage(cmd, oceanDispArray, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        oceanSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, oceanNormFoamArray, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        oceanSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        transitionImage(cmd, oceanRipplePrev, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        transitionImage(cmd, oceanRippleCurr, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        oceanSampleStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        if (!endOneTimeCommands(cmd)) return false;
        logMsg("Baked SIGGRAPH Nubis Volumetric Cloud LUTs (128^3 Perlin-Worley + 64^3 Worley/Curl + 512^2 Weather), 1024^2 Wetness Map & 3-Cascade 1024^2x3 FFT Ocean Spectrum.");
        return true;
    }

    // ========================================================================
    // Full Shutdown
    // ========================================================================
    void shutdown() {
        if (device) {
            vkDeviceWaitIdle(device);
        }

        destroyPipelines();
        destroyScreenRenderTargets();
        destroySwapchainOnly();

        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
            FrameData& f = frames[i];
            if (f.imageAvailable) { vkDestroySemaphore(device, f.imageAvailable, nullptr); f.imageAvailable = VK_NULL_HANDLE; }
            if (f.renderFinished) { vkDestroySemaphore(device, f.renderFinished, nullptr); f.renderFinished = VK_NULL_HANDLE; }
            if (f.inFlightFence)  { vkDestroyFence(device, f.inFlightFence, nullptr); f.inFlightFence = VK_NULL_HANDLE; }
            destroyBuffer(f.sceneUBO);
            destroyBuffer(f.cascadeUBO);
            destroyBuffer(f.instanceSSBO);
            destroyBuffer(f.lightSSBO);
            destroyBuffer(f.terrainNodeSSBO);
            destroyBuffer(f.decalSSBO);
            destroyBuffer(f.rvtFeedbackSSBO);
            destroyBuffer(f.rvtBakeJobsSSBO);
            destroyBuffer(f.rvtPageTableStaging);
            destroyBuffer(f.oceanInteractorSSBO);
            destroyBuffer(f.particleVB);
            destroyBuffer(f.hudVB);
        }

        for (auto& v : csmLayerViews) {
            if (v) { vkDestroyImageView(device, v, nullptr); v = VK_NULL_HANDLE; }
        }
        for (auto& v : envProbeRawFaceViews) {
            if (v) { vkDestroyImageView(device, v, nullptr); v = VK_NULL_HANDLE; }
        }
        for (auto& v : envProbeMipStorageViews) {
            if (v) { vkDestroyImageView(device, v, nullptr); v = VK_NULL_HANDLE; }
        }
        if (oceanNormFoamMip0View) { vkDestroyImageView(device, oceanNormFoamMip0View, nullptr); oceanNormFoamMip0View = VK_NULL_HANDLE; }

        destroyImage(csmShadowMap);
        destroyImage(envProbeRaw);
        destroyImage(envProbeDepth);
        destroyImage(envProbeCube);
        destroyImage(albedoArray);
        destroyImage(normalArray);
        destroyImage(ormArray);
        destroyImage(blueNoiseTex);
        destroyImage(interiorCube);
        destroyImage(terrainHeightmapTex);
        destroyImage(rvtPageTable);
        destroyImage(rvtPhysAlbedo);
        destroyImage(rvtPhysNormalRough);
        destroyImage(cloudShapeTex3D);
        destroyImage(cloudDetailTex3D);
        destroyImage(cloudWeatherTex2D);
        destroyImage(wetnessMapTex);
        destroyImage(oceanH0Tex);
        destroyImage(oceanFftTemp0);
        destroyImage(oceanFftTemp1);
        destroyImage(oceanDispArray);
        destroyImage(oceanNormFoamArray);
        destroyImage(oceanRipplePrev);
        destroyImage(oceanRippleCurr);
        destroyImage(assetAlbedoArray);
        destroyImage(dummyWhiteTex);
        destroyImage(dummyBlackTex);

        destroyBuffer(vertexBuffer);
        destroyBuffer(indexBuffer);
        destroyBuffer(giProbeSSBO);
        destroyBuffer(exposureSSBO);

        auto killSamp = [&](VkSampler& s) {
            if (s) { vkDestroySampler(device, s, nullptr); s = VK_NULL_HANDLE; }
        };
        killSamp(samplerLinearRepeat);
        killSamp(samplerLinearRepeat3D);
        killSamp(samplerLinearClamp);
        killSamp(samplerAnisoClamp);
        killSamp(samplerNearestClamp);
        killSamp(samplerShadow);
        killSamp(samplerCubeLinear);

        if (descriptorPool) { vkDestroyDescriptorPool(device, descriptorPool, nullptr); descriptorPool = VK_NULL_HANDLE; }
        auto killDsl = [&](VkDescriptorSetLayout& l) {
            if (l) { vkDestroyDescriptorSetLayout(device, l, nullptr); l = VK_NULL_HANDLE; }
        };
        killDsl(set0Layout);
        killDsl(set1SceneLayout);
        killDsl(set2ComputeLayout);
        killDsl(set2OceanLayout);
        killDsl(set1BloomLayout);

        if (commandPool) { vkDestroyCommandPool(device, commandPool, nullptr); commandPool = VK_NULL_HANDLE; }
        if (device)      { vkDestroyDevice(device, nullptr); device = VK_NULL_HANDLE; }
        if (surface)     { vkDestroySurfaceKHR(instance, surface, nullptr); surface = VK_NULL_HANDLE; }
        if (debugMessenger && instance) {
            auto destroyDbg = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            if (destroyDbg) destroyDbg(instance, debugMessenger, nullptr);
            debugMessenger = VK_NULL_HANDLE;
        }
        if (instance)    { vkDestroyInstance(instance, nullptr); instance = VK_NULL_HANDLE; }

        initialized = false;
    }
};

// ============================================================================
// VulkanRenderer Public Facade
// ============================================================================
VulkanRenderer::VulkanRenderer() : m_impl(new Impl()) {}

VulkanRenderer::~VulkanRenderer() {
    shutdown();
    delete m_impl;
    m_impl = nullptr;
}

bool VulkanRenderer::init(HWND hwnd, uint32_t width, uint32_t height, const CityWorld& city) {
    RendererConfig cfg{};
    cfg.hwnd = hwnd;
    cfg.width = width;
    cfg.height = height;
    cfg.headless = (hwnd == nullptr);
    cfg.enableValidation = false;
    return init(cfg, city);
}

bool VulkanRenderer::init(const RendererConfig& cfg, const CityWorld& city) {
    m_impl->hwnd = cfg.hwnd;
    m_impl->width = std::max(1u, cfg.width);
    m_impl->height = std::max(1u, cfg.height);
    m_impl->headless = cfg.headless || (cfg.hwnd == nullptr);
    m_impl->validationRequested = cfg.enableValidation;
    m_impl->validationErrors.store(0u, std::memory_order_relaxed);
    m_impl->validationWarnings.store(0u, std::memory_order_relaxed);

    logMsg(std::string("Initializing Vulkan 1.4 AAA Dynamic Rendering Engine (") +
           std::to_string(m_impl->width) + "x" + std::to_string(m_impl->height) +
           (m_impl->headless ? ", HEADLESS OFFSCREEN" : ", WINDOWED") + ")...");

    if (!m_impl->createInstanceAndSurface()) return false;
    if (!m_impl->pickPhysicalDeviceAndCreateDevice()) return false;
    if (!m_impl->createSamplers()) return false;
    if (!m_impl->createDescriptorLayoutsAndPool()) return false;
    if (!m_impl->createStaticResources(city)) return false;
    if (!m_impl->createSwapchain()) return false;
    if (!m_impl->createScreenRenderTargets()) return false;
    if (!m_impl->createAllPipelines()) return false;
    if (!m_impl->bakeCloudAndWetnessLuts()) return false;

    m_impl->initialized = true;
    logMsg("Vulkan 1.4 AAA Engine initialized successfully on " + m_impl->gpuDeviceName + "!");
    return true;
}

void VulkanRenderer::requestCaptureNextFrame() {
    if (m_impl) {
        m_impl->captureNextFrame = true;
    }
}

bool VulkanRenderer::captureLastFrameRGBA(std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH) const {
    if (!m_impl || !m_impl->hasCapturedFrame || !m_impl->offscreenReadbackBuf.mapped) {
        return false;
    }
    outW = m_impl->swapchainExtent.width;
    outH = m_impl->swapchainExtent.height;
    const size_t pxCount = size_t(outW) * size_t(outH);
    const size_t bytes = pxCount * 4u;
    outRgba.resize(bytes);
    const auto* src = static_cast<const uint8_t*>(m_impl->offscreenReadbackBuf.mapped);
    const bool isBgra = (m_impl->swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM ||
                         m_impl->swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB);
    if (isBgra) {
        for (size_t p = 0; p < pxCount; ++p) {
            outRgba[p * 4u + 0u] = src[p * 4u + 2u];
            outRgba[p * 4u + 1u] = src[p * 4u + 1u];
            outRgba[p * 4u + 2u] = src[p * 4u + 0u];
            outRgba[p * 4u + 3u] = 255u;
        }
    } else {
        std::memcpy(outRgba.data(), src, bytes);
    }
    return true;
}

bool VulkanRenderer::isHeadless() const {
    return m_impl ? m_impl->headless : false;
}

uint32_t VulkanRenderer::validationErrorCount() const {
    return m_impl ? m_impl->validationErrors.load(std::memory_order_relaxed) : 0u;
}

uint32_t VulkanRenderer::validationWarningCount() const {
    return m_impl ? m_impl->validationWarnings.load(std::memory_order_relaxed) : 0u;
}

void VulkanRenderer::shutdown() {
    if (m_impl) {
        m_impl->shutdown();
    }
}

void VulkanRenderer::onResize(uint32_t width, uint32_t height) {
    if (!m_impl) return;
    m_impl->width = width;
    m_impl->height = height;
    if (width > 0 && height > 0) {
        m_impl->framebufferResized = true;
    }
}

bool VulkanRenderer::renderFrame(const CityWorld& city, const GameWorld& game,
                                 const GraphicsSettings& settings, float dt, HUDState& hudOut) {
    return m_impl ? m_impl->renderFrame(city, game, settings, dt, hudOut) : false;
}

std::string VulkanRenderer::gpuName() const {
    return m_impl ? m_impl->gpuDeviceName : std::string("Unknown GPU");
}

} // namespace gtip
