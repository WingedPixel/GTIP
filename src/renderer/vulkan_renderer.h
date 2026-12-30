// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../core/math.h"
#include "../core/types.h"
#include "../world/city.h"
#include "../game/game_world.h"
#include <cstdint>
#include <functional>
#include <vector>
#include <string>

namespace gtip {

struct RendererConfig {
    HWND hwnd = nullptr;
    uint32_t width = 1600;
    uint32_t height = 900;
    bool headless = false;          // Pure offscreen Vulkan mode: no Win32 window, no surface, no swapchain!
    bool enableValidation = false;  // Enables VK_LAYER_KHRONOS_validation + VK_EXT_debug_utils error counting
    bool useAssetPack = true;       // Loads pre-baked BC5/BC7 .gtippack directly via Vulkan Transfer (DMA) Queue!
    std::function<void()> onInstanceReady; // Optional hook fired right after vkCreateInstance (avoids Win32 LdrpLoaderLock contention with WASAPI!)
    std::function<void()> waitForCity;     // Optional barrier invoked right before static buckets / heightmap touch CityWorld!
};

class VulkanRenderer {
public:
    VulkanRenderer();
    ~VulkanRenderer();
    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;
    VulkanRenderer(VulkanRenderer&&) = delete;
    VulkanRenderer& operator=(VulkanRenderer&&) = delete;

    bool init(HWND hwnd, uint32_t width, uint32_t height, CityWorld& city);
    bool init(const RendererConfig& cfg, CityWorld& city);
    void shutdown();
    void onResize(uint32_t width, uint32_t height);
    void onWorldReset(const CityWorld& city);

    bool renderFrame(
        const CityWorld& city,
        const GameWorld& game,
        const GraphicsSettings& settings,
        float dt,
        HUDState& hudOut);

    // Headless / validation inspection API
    void requestCaptureNextFrame();
    bool captureLastFrameRGBA(std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH) const;
    bool isHeadless() const;
    uint32_t validationErrorCount() const;
    uint32_t validationWarningCount() const;

    std::string gpuName() const;

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace gtip
