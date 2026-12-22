#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../core/math.h"
#include "../core/types.h"
#include "../world/city.h"
#include "../game/game_world.h"
#include <vector>
#include <string>

namespace gtip {

class VulkanRenderer {
public:
    VulkanRenderer();
    ~VulkanRenderer();

    bool init(HWND hwnd, uint32_t width, uint32_t height, const CityWorld& city);
    void shutdown();
    void onResize(uint32_t width, uint32_t height);

    bool renderFrame(
        const CityWorld& city,
        const GameWorld& game,
        const GraphicsSettings& settings,
        float dt,
        HUDState& hudOut);

    std::string gpuName() const;

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace gtip
