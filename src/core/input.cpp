// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "core/input.h"

namespace gtip {

void InputState::beginFrame() {
    m_prevDown = m_down;
    m_prevMouseDown = m_mouseDown;
    m_mouseDX = 0.0f;
    m_mouseDY = 0.0f;
    m_mouseWheel = 0.0f;
}

void InputState::clearAll() {
    m_down.fill(false);
    m_prevDown.fill(false);
    m_mouseDown.fill(false);
    m_prevMouseDown.fill(false);
    m_mouseDX = 0.0f;
    m_mouseDY = 0.0f;
    m_mouseWheel = 0.0f;
}

void InputState::onKeyDown(uint32_t vk) {
    if (vk < m_down.size()) {
        m_down[vk] = true;
    }
}

void InputState::onKeyUp(uint32_t vk) {
    if (vk < m_down.size()) {
        m_down[vk] = false;
    }
}

void InputState::onMouseMoveDelta(float dx, float dy) {
    m_mouseDX += dx;
    m_mouseDY += dy;
}

void InputState::onMousePos(float x, float y) {
    m_mouseX = x;
    m_mouseY = y;
}

void InputState::onMouseButton(int button, bool down) {
    if (button >= 0 && button < static_cast<int>(m_mouseDown.size())) {
        m_mouseDown[static_cast<size_t>(button)] = down;
    }
}

void InputState::onMouseWheel(float delta) {
    m_mouseWheel += delta;
}

bool InputState::isDown(uint32_t vk) const {
    return vk < m_down.size() ? m_down[vk] : false;
}

bool InputState::wasPressed(uint32_t vk) const {
    return vk < m_down.size() ? (m_down[vk] && !m_prevDown[vk]) : false;
}

bool InputState::mouseDown(int button) const {
    if (button < 0 || button >= static_cast<int>(m_mouseDown.size())) {
        return false;
    }
    return m_mouseDown[static_cast<size_t>(button)];
}

bool InputState::mousePressed(int button) const {
    if (button < 0 || button >= static_cast<int>(m_mouseDown.size())) {
        return false;
    }
    const size_t idx = static_cast<size_t>(button);
    return m_mouseDown[idx] && !m_prevMouseDown[idx];
}

} // namespace gtip
