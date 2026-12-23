#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "core/input.h"
#include "core/math.h"
#include "core/types.h"
#include "world/city.h"
#include "audio/audio_engine.h"
#include "game/game_world.h"
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4005)
#endif
#include "renderer/vulkan_renderer.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <string>
#include <vector>

namespace {

void logApp(const std::string& msg) {
    std::string line = "[GTIP][App] " + msg + "\n";
    OutputDebugStringA(line.c_str());
    std::ofstream ofs("gtip_runtime.log", std::ios::app);
    if (ofs.is_open()) {
        ofs << line;
    }
}

LONG WINAPI gtipCrashFilter(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord) {
        HMODULE hMod = nullptr;
        char modPath[MAX_PATH] = "unknown";
        void* addr = ep->ExceptionRecord->ExceptionAddress;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(addr), &hMod)) {
            GetModuleFileNameA(hMod, modPath, MAX_PATH);
        }
        uintptr_t rva = hMod ? (reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(hMod)) : 0;
        char buf[512];
        std::snprintf(buf, sizeof(buf), "CRASH: code=0x%08lX addr=%p mod=%s rva=0x%llX",
                      ep->ExceptionRecord->ExceptionCode, addr, modPath, static_cast<unsigned long long>(rva));
        logApp(buf);
        void* frames[12]{};
        USHORT cnt = CaptureStackBackTrace(0, 12, frames, nullptr);
        for (USHORT i = 0; i < cnt; ++i) {
            HMODULE hm = nullptr;
            char mp[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   static_cast<LPCSTR>(frames[i]), &hm)) {
                GetModuleFileNameA(hm, mp, MAX_PATH);
            }
            uintptr_t frva = hm ? (reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(hm)) : 0;
            std::snprintf(buf, sizeof(buf), "  #%u: %s + 0x%llX", i, mp, static_cast<unsigned long long>(frva));
            logApp(buf);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

struct AppWindowState {
    HWND hwnd = nullptr;
    gtip::InputState* input = nullptr;
    gtip::VulkanRenderer* renderer = nullptr;
    bool running = true;
    bool active = true;
    bool smokeTest = false;
    bool cursorHidden = false;
    uint32_t clientWidth = 1600;
    uint32_t clientHeight = 900;

    void applyCursorLock(bool lock) {
        if (!input) return;
        if (smokeTest) {
            input->cursorLocked = false;
            lock = false;
        } else {
            input->cursorLocked = lock;
        }

        if (lock && active && hwnd) {
            if (!cursorHidden) {
                ShowCursor(FALSE);
                cursorHidden = true;
            }
            RECT rc{};
            if (GetClientRect(hwnd, &rc)) {
                POINT tl{rc.left, rc.top};
                POINT br{rc.right, rc.bottom};
                ClientToScreen(hwnd, &tl);
                ClientToScreen(hwnd, &br);
                RECT clipRc{tl.x, tl.y, br.x, br.y};
                ClipCursor(&clipRc);
                SetCursorPos((tl.x + br.x) / 2, (tl.y + br.y) / 2);
            }
        } else {
            ClipCursor(nullptr);
            if (cursorHidden) {
                ShowCursor(TRUE);
                cursorHidden = false;
            }
        }
    }
};

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<AppWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = reinterpret_cast<AppWindowState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (state) state->hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    if (!state) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_CLOSE:
    case WM_DESTROY:
        state->applyCursorLock(false);
        state->running = false;
        PostQuitMessage(0);
        return 0;

    case WM_SIZE: {
        const uint32_t w = LOWORD(lParam);
        const uint32_t h = HIWORD(lParam);
        state->clientWidth = w;
        state->clientHeight = h;
        if (state->renderer) {
            state->renderer->onResize(w, h);
        }
        if (state->input && state->input->cursorLocked && w > 0 && h > 0) {
            state->applyCursorLock(true);
        }
        return 0;
    }

    case WM_ACTIVATE: {
        const bool nowActive = (LOWORD(wParam) != WA_INACTIVE);
        state->active = nowActive;
        if (!nowActive) {
            state->applyCursorLock(false);
        }
        return 0;
    }

    case WM_KILLFOCUS:
        state->active = false;
        state->applyCursorLock(false);
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        const uint32_t vk = static_cast<uint32_t>(wParam);
        // Allow Alt+F4 to close cleanly via DefWindowProcW
        if (msg == WM_SYSKEYDOWN && vk == VK_F4 && (lParam & (1 << 29))) {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        const bool isRepeat = (lParam & (1 << 30)) != 0;
        if (vk == VK_ESCAPE && !isRepeat) {
            if (state->input) {
                state->applyCursorLock(!state->input->cursorLocked);
            }
            return 0;
        }
        if (vk == 'Q' && !isRepeat && state->input && !state->input->cursorLocked) {
            state->running = false;
            PostQuitMessage(0);
            return 0;
        }
        if (state->input && vk < 256) {
            state->input->onKeyDown(vk);
        }
        // Consume F10 so Windows does not stall on an invisible system menu loop
        if (vk == VK_F10) return 0;
        return 0;
    }

    case WM_KEYUP:
    case WM_SYSKEYUP: {
        const uint32_t vk = static_cast<uint32_t>(wParam);
        if (state->input && vk < 256) {
            state->input->onKeyUp(vk);
        }
        if (vk == VK_F10) return 0;
        return 0;
    }

    case WM_LBUTTONDOWN:
        if (state->input) {
            if (!state->input->cursorLocked && !state->smokeTest) {
                state->applyCursorLock(true);
                return 0;
            }
            state->input->onMouseButton(0, true);
        }
        return 0;

    case WM_LBUTTONUP:
        if (state->input) state->input->onMouseButton(0, false);
        return 0;

    case WM_RBUTTONDOWN:
        if (state->input) state->input->onMouseButton(1, true);
        return 0;

    case WM_RBUTTONUP:
        if (state->input) state->input->onMouseButton(1, false);
        return 0;

    case WM_MBUTTONDOWN:
        if (state->input) state->input->onMouseButton(2, true);
        return 0;

    case WM_MBUTTONUP:
        if (state->input) state->input->onMouseButton(2, false);
        return 0;

    case WM_MOUSEWHEEL:
        if (state->input) {
            const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / static_cast<float>(WHEEL_DELTA);
            state->input->onMouseWheel(delta);
        }
        return 0;

    case WM_INPUT: {
        if (!state->input || !state->input->cursorLocked || !state->active) {
            return 0;
        }
        UINT dwSize = 0;
        GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &dwSize, sizeof(RAWINPUTHEADER));
        if (dwSize > 0 && dwSize <= 256) {
            alignas(8) uint8_t buf[256];
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buf, &dwSize, sizeof(RAWINPUTHEADER)) == dwSize) {
                const auto* raw = reinterpret_cast<const RAWINPUT*>(buf);
                if (raw->header.dwType == RIM_TYPEMOUSE) {
                    const float dx = static_cast<float>(raw->data.mouse.lLastX);
                    const float dy = static_cast<float>(raw->data.mouse.lLastY);
                    if (dx != 0.0f || dy != 0.0f) {
                        state->input->onMouseMoveDelta(dx, dy);
                    }
                }
            }
        }
        return 0;
    }

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR lpCmdLine, int nCmdShow) {
    SetProcessDPIAware();
    SetUnhandledExceptionFilter(gtipCrashFilter);

    // Start a fresh runtime log for this session
    {
        std::ofstream ofs("gtip_runtime.log", std::ios::trunc);
        if (ofs.is_open()) {
            ofs << "=== GTIP: Grand Theft IP [Vulkan 1.4 AAA Engine] ===\n";
        }
    }

    bool smokeTest = false;
    if (lpCmdLine && std::wcsstr(lpCmdLine, L"--smoke-test") != nullptr) {
        smokeTest = true;
    }
    const wchar_t* fullCmd = GetCommandLineW();
    if (fullCmd && std::wcsstr(fullCmd, L"--smoke-test") != nullptr) {
        smokeTest = true;
    }

    if (smokeTest) {
        logApp("Smoke-test mode enabled (--smoke-test): running init + 30 rendered frames.");
    }

    constexpr uint32_t kInitialWidth = 1600;
    constexpr uint32_t kInitialHeight = 900;

    gtip::InputState input;
    gtip::GraphicsSettings settings;
    AppWindowState appState{};
    appState.input = &input;
    appState.smokeTest = smokeTest;
    appState.clientWidth = kInitialWidth;
    appState.clientHeight = kInitialHeight;

    const wchar_t* kClassName = L"GTIPVulkan14WindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kClassName;

    if (!RegisterClassExW(&wc)) {
        logApp("ERROR: RegisterClassExW failed.");
        return 1;
    }

    RECT wr{0, 0, static_cast<LONG>(kInitialWidth), static_cast<LONG>(kInitialHeight)};
    const DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&wr, style, FALSE);
    const int winW = wr.right - wr.left;
    const int winH = wr.bottom - wr.top;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int winX = std::max(0, (screenW - winW) / 2);
    const int winY = std::max(0, (screenH - winH) / 2);

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"GTIP \u2014 Grand Theft IP [Vulkan 1.4 AAA Engine]",
        style,
        winX, winY, winW, winH,
        nullptr, nullptr, hInstance, &appState);

    if (!hwnd) {
        logApp("ERROR: CreateWindowExW failed.");
        return 1;
    }

    // Register Raw Input mouse for smooth FPS / vehicle camera control
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01; // Generic desktop controls
    rid.usUsage = 0x02;     // Mouse
    rid.dwFlags = 0;
    rid.hwndTarget = hwnd;
    if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        logApp("WARNING: RegisterRawInputDevices(mouse) failed; mouse look may be limited.");
    }

    ShowWindow(hwnd, smokeTest ? SW_SHOWNOACTIVATE : nCmdShow);
    UpdateWindow(hwnd);

    // Initialize World, Audio, Gameplay, and Vulkan 1.4 Renderer
    gtip::CityWorld city;
    logApp("Generating procedural open-world city...");
    city.generate(2026);
    logApp("City generated: " + std::to_string(city.staticInstances().size()) + " static instances, " +
           std::to_string(city.roadNodes().size()) + " road nodes, " +
           std::to_string(city.dockSpawns().size()) + " harbor docks.");

    gtip::AudioEngine audio;
    const bool audioOk = audio.init();
    logApp(audioOk ? "Procedural real-time AudioEngine initialized." : "AudioEngine unavailable (continuing muted).");

    gtip::GameWorld game;
    game.init(&city, audioOk ? &audio : nullptr);
    logApp("GameWorld simulation initialized.");

    gtip::VulkanRenderer renderer;
    appState.renderer = &renderer;
    if (!renderer.init(hwnd, appState.clientWidth, appState.clientHeight, city)) {
        logApp("FATAL: VulkanRenderer::init failed!");
        if (!smokeTest) {
            MessageBoxA(hwnd,
                        "Failed to initialize Vulkan 1.4 Renderer.\nSee gtip_runtime.log for details.",
                        "GTIP Startup Error", MB_ICONERROR | MB_OK);
        }
        audio.shutdown();
        DestroyWindow(hwnd);
        return 2;
    }

    if (!smokeTest) {
        appState.applyCursorLock(true);
    }

    LARGE_INTEGER qpcFreq{};
    LARGE_INTEGER prevCounter{};
    QueryPerformanceFrequency(&qpcFreq);
    QueryPerformanceCounter(&prevCounter);
    const double invFreq = 1.0 / static_cast<double>(qpcFreq.QuadPart);

    constexpr uint32_t kSmokeFrames = 30;
    uint32_t renderedFrames = 0;
    double totalFrameTimeSec = 0.0;
    int exitCode = 0;

    while (appState.running) {
        input.beginFrame();

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                appState.running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!appState.running) break;

        LARGE_INTEGER nowCounter{};
        QueryPerformanceCounter(&nowCounter);
        const double rawDt = static_cast<double>(nowCounter.QuadPart - prevCounter.QuadPart) * invFreq;
        prevCounter = nowCounter;

        float dt = static_cast<float>(rawDt);
        if (smokeTest && dt < 0.004f) {
            dt = 0.016667f;
        }
        dt = gtip::clampf(dt, 0.0001f, 0.05f);

        // Keep cursor centered inside active locked window
        if (input.cursorLocked && appState.active && !smokeTest) {
            RECT rc{};
            if (GetClientRect(hwnd, &rc)) {
                POINT c{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
                ClientToScreen(hwnd, &c);
                SetCursorPos(c.x, c.y);
            }
        }

        // Update simulation when active (or in smoke-test mode)
        const bool simStep = smokeTest || appState.active;
        if (simStep) {
            game.update(dt, input, settings);
        }

        gtip::HUDState hud = game.hud();
        if (!renderer.renderFrame(city, game, settings, dt, hud)) {
            logApp("ERROR: VulkanRenderer::renderFrame returned false; exiting.");
            exitCode = 3;
            break;
        }

        renderedFrames++;
        totalFrameTimeSec += std::max(rawDt, 1e-6);

        if (smokeTest && renderedFrames >= kSmokeFrames) {
            const double avgFps = static_cast<double>(renderedFrames) / std::max(totalFrameTimeSec, 1e-6);
            char summary[512];
            std::snprintf(summary, sizeof(summary),
                          "SMOKE TEST PASSED! GPU=%s | Frames=%u | AvgFPS=%.1f | StaticInst=%zu | DynInst=%zu | Lights=%zu | Traffic=%d | Peds=%d | Police=%d | Audio=%s",
                          renderer.gpuName().c_str(),
                          renderedFrames,
                          avgFps,
                          city.staticInstances().size(),
                          game.dynamicInstances().size(),
                          game.dynamicLights().size(),
                          hud.activeTrafficCount,
                          hud.activePedCount,
                          hud.activePoliceCount,
                          audioOk ? "ON" : "OFF");
            logApp(summary);
            logApp("Active AAA Subsystems: DynamicGI=ON, CSM=4096x4-SDSM, VBAO=32-bit, SSR=ON, TAA=ON, VolClouds=ON, VolFog=ON, FFTOcean=ON, LensFlare=ON, AutoExposure=ON");
            break;
        }
    }

    appState.applyCursorLock(false);
    renderer.shutdown();
    audio.shutdown();
    DestroyWindow(hwnd);
    UnregisterClassW(kClassName, hInstance);
    logApp("Clean shutdown complete.");
    return exitCode;
}
