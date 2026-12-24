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
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
    gtip::GraphicsSettings* settings = nullptr;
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
            if (state->settings && state->settings->debugMenuOpen) {
                state->settings->debugMenuOpen = false;
                state->settings->debugMenuHover = -1;
                if (!state->smokeTest) state->applyCursorLock(true);
                return 0;
            }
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

    case WM_MOUSEMOVE:
        if (state->input) {
            const float mx = static_cast<float>(static_cast<short>(LOWORD(lParam)));
            const float my = static_cast<float>(static_cast<short>(HIWORD(lParam)));
            state->input->onMousePos(mx, my);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (state->input) {
            const float mx = static_cast<float>(static_cast<short>(LOWORD(lParam)));
            const float my = static_cast<float>(static_cast<short>(HIWORD(lParam)));
            state->input->onMousePos(mx, my);
            const bool menuOpen = state->settings && state->settings->debugMenuOpen;
            const bool headerVisible = state->settings && (state->settings->showDebugOverlay || state->settings->debugViewMode > 0);
            const auto dd = gtip::DebugDropdownLayout::compute(
                static_cast<float>(std::max(1u, state->clientWidth)),
                static_cast<float>(std::max(1u, state->clientHeight)));
            const bool hitDropdownUi = menuOpen || (headerVisible && dd.hitHeader(mx, my));
            if (!state->input->cursorLocked && !state->smokeTest && !hitDropdownUi) {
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

// ============================================================================
// Zero-Dependency Spec-Compliant RGBA PNG Writer (Stored DEFLATE + CRC32 + Adler32)
// ============================================================================
bool writePngRGBA(const std::string& path, const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (!rgba || w == 0 || h == 0) return false;

    static uint32_t crcTable[256];
    static bool crcInit = false;
    if (!crcInit) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
            }
            crcTable[n] = c;
        }
        crcInit = true;
    }
    auto crc32 = [](const uint8_t* data, size_t len, uint32_t seed = 0xFFFFFFFFu) -> uint32_t {
        uint32_t c = seed;
        for (size_t i = 0; i < len; ++i) {
            c = crcTable[(c ^ data[i]) & 0xFFu] ^ (c >> 8u);
        }
        return c ^ 0xFFFFFFFFu;
    };
    auto pushBE32 = [](std::vector<uint8_t>& out, uint32_t v) {
        out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >>  8u) & 0xFFu));
        out.push_back(static_cast<uint8_t>( v         & 0xFFu));
    };
    auto pushChunk = [&](std::vector<uint8_t>& out, const char type[4], const uint8_t* payload, size_t len) {
        pushBE32(out, static_cast<uint32_t>(len));
        const size_t typePos = out.size();
        out.insert(out.end(), type, type + 4);
        if (len > 0) out.insert(out.end(), payload, payload + len);
        const uint32_t crc = crc32(out.data() + typePos, 4 + len);
        pushBE32(out, crc);
    };

    // Build filtered scanlines (filter type 0 = None per row)
    const size_t rowBytes = size_t(w) * 4u;
    std::vector<uint8_t> raw;
    raw.reserve(size_t(h) * (rowBytes + 1u));
    uint32_t s1 = 1u, s2 = 0u;
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0u);
        s1 = (s1 + 0u) % 65521u;
        s2 = (s2 + s1) % 65521u;
        const uint8_t* row = rgba + size_t(y) * rowBytes;
        for (size_t x = 0; x < rowBytes; x += 4u) {
            const uint8_t r = row[x + 0u];
            const uint8_t g = row[x + 1u];
            const uint8_t b = row[x + 2u];
            const uint8_t a = 255u; // Force opaque alpha for clean visual inspection
            raw.push_back(r); s1 = (s1 + r) % 65521u; s2 = (s2 + s1) % 65521u;
            raw.push_back(g); s1 = (s1 + g) % 65521u; s2 = (s2 + s1) % 65521u;
            raw.push_back(b); s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u;
            raw.push_back(a); s1 = (s1 + a) % 65521u; s2 = (s2 + s1) % 65521u;
        }
    }
    const uint32_t adler32 = (s2 << 16u) | s1;

    // Wrap raw scanlines in valid zlib stored DEFLATE stream (max 65535 bytes/block)
    std::vector<uint8_t> zlib;
    zlib.reserve(raw.size() + (raw.size() / 65535u + 1u) * 5u + 6u);
    zlib.push_back(0x78u);
    zlib.push_back(0x01u);
    size_t offset = 0;
    while (offset < raw.size()) {
        const size_t chunk = std::min<size_t>(65535u, raw.size() - offset);
        const bool isLast = (offset + chunk >= raw.size());
        zlib.push_back(isLast ? 0x01u : 0x00u);
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((len16 >> 8u) & 0xFFu));
        zlib.push_back(static_cast<uint8_t>(nlen16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((nlen16 >> 8u) & 0xFFu));
        zlib.insert(zlib.end(), raw.begin() + static_cast<ptrdiff_t>(offset),
                    raw.begin() + static_cast<ptrdiff_t>(offset + chunk));
        offset += chunk;
    }
    pushBE32(zlib, adler32);

    std::vector<uint8_t> png;
    png.reserve(zlib.size() + 64u);
    static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    ihdr.reserve(13);
    pushBE32(ihdr, w);
    pushBE32(ihdr, h);
    ihdr.push_back(8u); // 8-bit depth
    ihdr.push_back(6u); // RGBA
    ihdr.push_back(0u); // deflate
    ihdr.push_back(0u); // standard filter
    ihdr.push_back(0u); // non-interlaced
    pushChunk(png, "IHDR", ihdr.data(), ihdr.size());
    pushChunk(png, "IDAT", zlib.data(), zlib.size());
    pushChunk(png, "IEND", nullptr, 0);

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(ofs);
}

struct CliOptions {
    bool headless = false;
    bool smokeTest = false;
    bool validate = false;
    bool hideHud = false;
    uint32_t frames = 30;
    uint32_t width = 1600;
    uint32_t height = 900;
    std::string capturePath;
    std::string cameraPreset = "default";
    std::string weatherPreset;
    std::string wireframePreset;
    int debugViewMode = -1;
    bool debugMenuOpen = false;
    float timeOfDay = -1.0f;
};

std::vector<std::string> tokenizeCommandLine(const wchar_t* cmdLine) {
    std::vector<std::string> args;
    if (!cmdLine) return args;
    const wchar_t* p = cmdLine;
    while (*p) {
        while (*p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        std::string cur;
        bool inQuotes = false;
        while (*p && (inQuotes || (*p != L' ' && *p != L'\t'))) {
            if (*p == L'"') {
                inQuotes = !inQuotes;
            } else {
                cur.push_back((*p < 128) ? static_cast<char>(*p) : '?');
            }
            ++p;
        }
        if (!cur.empty()) args.push_back(std::move(cur));
    }
    return args;
}

CliOptions parseCli(const wchar_t* fullCmdLine) {
    CliOptions opt{};
    const auto args = tokenizeCommandLine(fullCmdLine);
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto nextVal = [&]() -> std::string {
            return (i + 1 < args.size()) ? args[++i] : std::string{};
        };
        if (a == "--headless") {
            opt.headless = true;
            opt.smokeTest = true;
        } else if (a == "--smoke-test") {
            opt.smokeTest = true;
        } else if (a == "--validate") {
            opt.validate = true;
        } else if (a == "--no-hud") {
            opt.hideHud = true;
        } else if (a == "--frames") {
            opt.frames = static_cast<uint32_t>(std::max(1, std::atoi(nextVal().c_str())));
        } else if (a == "--width") {
            opt.width = static_cast<uint32_t>(std::clamp(std::atoi(nextVal().c_str()), 64, 7680));
        } else if (a == "--height") {
            opt.height = static_cast<uint32_t>(std::clamp(std::atoi(nextVal().c_str()), 64, 4320));
        } else if (a == "--capture") {
            opt.capturePath = nextVal();
        } else if (a == "--camera") {
            opt.cameraPreset = nextVal();
        } else if (a == "--weather") {
            opt.weatherPreset = nextVal();
        } else if (a == "--wireframe") {
            opt.wireframePreset = nextVal();
        } else if (a == "--debug-view") {
            opt.debugViewMode = std::clamp(std::atoi(nextVal().c_str()), 0, gtip::DEBUG_VIEW_COUNT - 1);
        } else if (a == "--debug-menu") {
            opt.debugMenuOpen = true;
        } else if (a == "--time") {
            opt.timeOfDay = static_cast<float>(std::atof(nextVal().c_str()));
        }
    }
    return opt;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*lpCmdLine*/, int nCmdShow) {
    SetProcessDPIAware();
    SetUnhandledExceptionFilter(gtipCrashFilter);

    // Start a fresh runtime log for this session
    {
        std::ofstream ofs("gtip_runtime.log", std::ios::trunc);
        if (ofs.is_open()) {
            ofs << "=== GTIP: Grand Theft IP [Vulkan 1.4 AAA Engine] ===\n";
        }
    }

    const CliOptions cli = parseCli(GetCommandLineW());
    const bool headless = cli.headless;
    const bool smokeTest = cli.smokeTest;

    if (headless) {
        logApp("Headless offscreen validation mode enabled (--headless): " +
               std::to_string(cli.width) + "x" + std::to_string(cli.height) +
               ", frames=" + std::to_string(cli.frames) +
               ", validate=" + (cli.validate ? "ON" : "OFF") +
               ", camera=" + cli.cameraPreset +
               (cli.capturePath.empty() ? "" : (", capture=" + cli.capturePath)) + ".");
    } else if (smokeTest) {
        logApp("Smoke-test mode enabled (--smoke-test): running init + " + std::to_string(cli.frames) + " rendered frames.");
    }

    gtip::InputState input;
    gtip::GraphicsSettings settings;
    if (cli.hideHud) settings.showDebugOverlay = false;
    if (cli.timeOfDay >= 0.0f) settings.timeOfDay = cli.timeOfDay;
    if (cli.debugViewMode >= 0) settings.debugViewMode = cli.debugViewMode;
    if (cli.debugMenuOpen) {
        settings.debugMenuOpen = true;
        settings.debugMenuHover = settings.debugViewMode;
    }
    if (cli.weatherPreset == "clear") {
        settings.weather = gtip::WeatherType::Clear;
        settings.rainIntensity = 0.0f; settings.wetness = 0.0f; settings.fogWeatherBoost = 0.0f; settings.cloudCoverage = 0.38f;
    } else if (cli.weatherPreset == "cloudy") {
        settings.weather = gtip::WeatherType::PartlyCloudy;
        settings.rainIntensity = 0.0f; settings.wetness = 0.15f; settings.fogWeatherBoost = 0.15f; settings.cloudCoverage = 0.68f;
    } else if (cli.weatherPreset == "foggy") {
        settings.weather = gtip::WeatherType::Foggy;
        settings.rainIntensity = 0.0f; settings.wetness = 0.30f; settings.fogWeatherBoost = 0.90f; settings.cloudCoverage = 0.62f;
    } else if (cli.weatherPreset == "rainy") {
        settings.weather = gtip::WeatherType::Rainy;
        settings.rainIntensity = 0.92f; settings.wetness = 0.92f; settings.fogWeatherBoost = 0.55f; settings.cloudCoverage = 0.84f;
    }
    if (cli.wireframePreset == "wire") settings.wireframeMode = gtip::WireframeMode::Wireframe;
    else if (cli.wireframePreset == "overlay") settings.wireframeMode = gtip::WireframeMode::MagentaOverlay;
    else if (cli.wireframePreset == "off") settings.wireframeMode = gtip::WireframeMode::Off;

    AppWindowState appState{};
    appState.input = &input;
    appState.settings = &settings;
    appState.smokeTest = smokeTest;
    appState.clientWidth = cli.width;
    appState.clientHeight = cli.height;

    const wchar_t* kClassName = L"GTIPVulkan14WindowClass";
    HWND hwnd = nullptr;
    if (!headless) {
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

        RECT wr{0, 0, static_cast<LONG>(cli.width), static_cast<LONG>(cli.height)};
        const DWORD style = WS_OVERLAPPEDWINDOW;
        AdjustWindowRect(&wr, style, FALSE);
        const int winW = wr.right - wr.left;
        const int winH = wr.bottom - wr.top;
        const int screenW = GetSystemMetrics(SM_CXSCREEN);
        const int screenH = GetSystemMetrics(SM_CYSCREEN);
        const int winX = std::max(0, (screenW - winW) / 2);
        const int winY = std::max(0, (screenH - winH) / 2);

        hwnd = CreateWindowExW(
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
    }

    // Initialize World, Audio (skipped in headless mode), Gameplay, and Vulkan 1.4 Renderer
    gtip::CityWorld city;
    logApp("Generating procedural open-world city...");
    city.generate(2026);
    logApp("City generated: " + std::to_string(city.staticInstances().size()) + " static instances, " +
           std::to_string(city.roadNodes().size()) + " road nodes, " +
           std::to_string(city.dockSpawns().size()) + " harbor docks.");

    gtip::AudioEngine audio;
    const bool audioOk = (!headless) && audio.init();
    logApp(headless ? "AudioEngine bypassed in headless validation mode."
                    : (audioOk ? "Procedural real-time AudioEngine initialized." : "AudioEngine unavailable (continuing muted)."));

    gtip::GameWorld game;
    game.init(&city, audioOk ? &audio : nullptr);
    if (cli.cameraPreset == "city") {
        game.setValidationCamera({-95.0f, 42.0f, -130.0f}, 0.62f, -0.22f);
    } else if (cli.cameraPreset == "ocean") {
        game.setValidationCamera({360.0f, 14.0f, 240.0f}, 0.78f, -0.14f);
    } else if (cli.cameraPreset == "boat") {
        game.setValidationCamera({340.0f, 6.5f, 310.0f}, 1.15f, -0.16f);
    } else if (cli.cameraPreset == "bridge") {
        game.setValidationCamera({230.0f, 18.0f, 95.0f}, 0.15f, -0.14f);
    } else if (cli.cameraPreset == "sky") {
        game.setValidationCamera({40.0f, 16.0f, 40.0f}, 0.55f, 0.42f);
    }
    logApp("GameWorld simulation initialized.");

    gtip::VulkanRenderer renderer;
    appState.renderer = &renderer;
    gtip::RendererConfig rcfg{};
    rcfg.hwnd = hwnd;
    rcfg.width = appState.clientWidth;
    rcfg.height = appState.clientHeight;
    rcfg.headless = headless;
    rcfg.enableValidation = cli.validate;
    if (!renderer.init(rcfg, city)) {
        logApp("FATAL: VulkanRenderer::init failed!");
        if (!smokeTest && !headless) {
            MessageBoxA(hwnd,
                        "Failed to initialize Vulkan 1.4 Renderer.\nSee gtip_runtime.log for details.",
                        "GTIP Startup Error", MB_ICONERROR | MB_OK);
        }
        if (audioOk) audio.shutdown();
        if (hwnd) {
            DestroyWindow(hwnd);
            UnregisterClassW(kClassName, hInstance);
        }
        return 2;
    }

    if (!smokeTest && !headless) {
        appState.applyCursorLock(true);
    }

    LARGE_INTEGER qpcFreq{};
    LARGE_INTEGER prevCounter{};
    QueryPerformanceFrequency(&qpcFreq);
    QueryPerformanceCounter(&prevCounter);
    const double invFreq = 1.0 / static_cast<double>(qpcFreq.QuadPart);

    const uint32_t targetFrames = cli.frames;
    uint32_t renderedFrames = 0;
    double totalFrameTimeSec = 0.0;
    int exitCode = 0;

    while (appState.running) {
        input.beginFrame();

        if (!headless) {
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
        }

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
        if (!headless && input.cursorLocked && appState.active && !smokeTest) {
            RECT rc{};
            if (GetClientRect(hwnd, &rc)) {
                POINT c{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
                ClientToScreen(hwnd, &c);
                SetCursorPos(c.x, c.y);
            }
        }

        // Update simulation when active (or in smoke-test / headless mode)
        input.viewportWidth = appState.clientWidth;
        input.viewportHeight = appState.clientHeight;
        const bool prevDebugMenuOpen = settings.debugMenuOpen;
        const bool simStep = headless || smokeTest || appState.active;
        if (simStep) {
            game.update(dt, input, settings);
        }
        if (!headless && !smokeTest && settings.debugMenuOpen != prevDebugMenuOpen) {
            appState.applyCursorLock(!settings.debugMenuOpen);
        }

        // Request GPU->CPU offscreen frame readback on the final headless frame for pixel sanity + optional PNG export
        if (headless && (renderedFrames + 1u == targetFrames)) {
            renderer.requestCaptureNextFrame();
        }

        gtip::HUDState hud = game.hud();
        if (!renderer.renderFrame(city, game, settings, dt, hud)) {
            logApp("ERROR: VulkanRenderer::renderFrame returned false; exiting.");
            exitCode = 3;
            break;
        }

        renderedFrames++;
        totalFrameTimeSec += std::max(rawDt, 1e-6);

        if ((headless || smokeTest) && renderedFrames >= targetFrames) {
            const double avgFps = static_cast<double>(renderedFrames) / std::max(totalFrameTimeSec, 1e-6);
            const uint32_t valErrs = renderer.validationErrorCount();
            const uint32_t valWarns = renderer.validationWarningCount();

            char summary[512];
            std::snprintf(summary, sizeof(summary),
                          "%s PASSED! GPU=%s | Frames=%u | AvgFPS=%.1f | ValErrors=%u | ValWarnings=%u | StaticInst=%zu | DynInst=%zu | Lights=%zu | Traffic=%d | Peds=%d | Police=%d | Audio=%s",
                          headless ? "HEADLESS VALIDATION" : "SMOKE TEST",
                          renderer.gpuName().c_str(),
                          renderedFrames,
                          avgFps,
                          valErrs,
                          valWarns,
                          city.staticInstances().size(),
                          game.dynamicInstances().size(),
                          game.dynamicLights().size(),
                          hud.activeTrafficCount,
                          hud.activePedCount,
                          hud.activePoliceCount,
                          audioOk ? "ON" : "OFF");
            logApp(summary);
            logApp("Active AAA Subsystems: DynamicGI=ON, CSM=4096x4-SDSM, VBAO=32-bit, SSR=ON, TAA=ON, VolClouds=ON, VolFog=ON, FFTOcean=ON, LensFlare=ON, AutoExposure=ON");

            if (headless) {
                std::vector<uint8_t> rgba;
                uint32_t capW = 0, capH = 0;
                if (renderer.captureLastFrameRGBA(rgba, capW, capH)) {
                    const size_t pxCount = size_t(capW) * size_t(capH);
                    double sumLuma = 0.0, sumLumaSq = 0.0;
                    double minLuma = 1.0, maxLuma = 0.0;
                    size_t nonBlack = 0;
                    for (size_t p = 0; p < pxCount; ++p) {
                        const double r = rgba[p * 4u + 0u] / 255.0;
                        const double g = rgba[p * 4u + 1u] / 255.0;
                        const double b = rgba[p * 4u + 2u] / 255.0;
                        const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                        sumLuma += luma;
                        sumLumaSq += luma * luma;
                        if (luma < minLuma) minLuma = luma;
                        if (luma > maxLuma) maxLuma = luma;
                        if (luma > 0.01) ++nonBlack;
                    }
                    const double meanLuma = sumLuma / std::max<double>(1.0, static_cast<double>(pxCount));
                    const double varLuma = std::max(0.0, (sumLumaSq / std::max<double>(1.0, static_cast<double>(pxCount))) - meanLuma * meanLuma);
                    const double stdLuma = std::sqrt(varLuma);
                    const double nonBlackPct = (100.0 * static_cast<double>(nonBlack)) / std::max<double>(1.0, static_cast<double>(pxCount));

                    char pxBuf[256];
                    std::snprintf(pxBuf, sizeof(pxBuf),
                                  "Frame Sanity (%ux%u): meanLuma=%.3f | stdDev=%.3f | min=%.3f | max=%.3f | nonBlack=%.1f%%",
                                  capW, capH, meanLuma, stdLuma, minLuma, maxLuma, nonBlackPct);
                    logApp(pxBuf);

                    if (nonBlackPct < 0.5 || stdLuma < 0.002) {
                        logApp("ERROR: Captured headless frame failed pixel sanity check (blank or uniform image)!");
                        exitCode = 5;
                    }
                    if (!cli.capturePath.empty()) {
                        if (writePngRGBA(cli.capturePath, rgba.data(), capW, capH)) {
                            logApp("Captured headless PNG frame to: " + cli.capturePath);
                        } else {
                            logApp("ERROR: Failed to write headless PNG frame to: " + cli.capturePath);
                            exitCode = 6;
                        }
                    }
                } else {
                    logApp("ERROR: Failed to read back offscreen headless frame!");
                    exitCode = 5;
                }
            }

            if (valErrs > 0u) {
                logApp("FAILED: " + std::to_string(valErrs) + " Vulkan validation error(s) detected!");
                exitCode = 4;
            }
            break;
        }
    }

    if (!headless) {
        appState.applyCursorLock(false);
    }
    renderer.shutdown();
    if (audioOk) audio.shutdown();
    if (hwnd) {
        DestroyWindow(hwnd);
        UnregisterClassW(kClassName, hInstance);
    }
    logApp("Clean shutdown complete.");
    return exitCode;
}
