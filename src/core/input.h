// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <array>

namespace gtip {

class InputState {
public:
    void beginFrame();
    void clearAll();
    void onKeyDown(uint32_t vk);
    void onKeyUp(uint32_t vk);
    void onMouseMoveDelta(float dx, float dy);
    void onMousePos(float x, float y);
    void onMouseButton(int button, bool down);
    void onMouseWheel(float delta);

    bool isDown(uint32_t vk) const;
    bool wasPressed(uint32_t vk) const;
    bool mouseDown(int button) const;       // 0=Left, 1=Right, 2=Middle
    bool mousePressed(int button) const;
    float mouseDX() const { return m_mouseDX; }
    float mouseDY() const { return m_mouseDY; }
    float mouseX() const { return m_mouseX; }
    float mouseY() const { return m_mouseY; }
    float mouseWheel() const { return m_mouseWheel; }

    bool cursorLocked = true;
    uint32_t viewportWidth = 1600;
    uint32_t viewportHeight = 900;

private:
    std::array<bool, 256> m_down{};
    std::array<bool, 256> m_prevDown{};
    std::array<bool, 3> m_mouseDown{};
    std::array<bool, 3> m_prevMouseDown{};
    float m_mouseDX = 0.0f;
    float m_mouseDY = 0.0f;
    float m_mouseX = 0.0f;
    float m_mouseY = 0.0f;
    float m_mouseWheel = 0.0f;
};

} // namespace gtip
