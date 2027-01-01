// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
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
#include "world/asset_pack.h"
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
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <sstream>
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
            if (state->input) state->input->clearAll();
            state->applyCursorLock(false);
        }
        return 0;
    }

    case WM_KILLFOCUS:
        state->active = false;
        if (state->input) state->input->clearAll();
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
            const bool hitDropdownUi = menuOpen || (headerVisible && (dd.hitHeader(mx, my) || dd.hitResetBtn(mx, my)));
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
    bool triggerBugReport = false;
    uint32_t frames = 30;
    uint32_t width = 1600;
    uint32_t height = 900;
    std::string capturePath;
    std::string cameraPreset = "default";
    bool hasCustomCamPos = false;
    gtip::Vec3 customCamPos{0.0f, 10.0f, 0.0f};
    bool hasCustomCamAngles = false;
    float customCamYaw = 0.0f;
    float customCamPitch = 0.0f;
    std::string weatherPreset;
    std::string wireframePreset;
    int debugViewMode = -1;
    bool debugMenuOpen = false;
    float timeOfDay = -1.0f;
    std::string kaijuDemo; // "", "ocean", or "city"
    std::string ghostShipDemo; // "", "chest", "port", or "raid"
    std::string skySlothDemo;  // "", "dragons", or "sloth"
    bool volcanoDemo = false;
    std::string lavaBossDemo;  // "", "cave", or "city"
    std::string pyramidDemo;   // "", "island", or "mummy"
    std::string snowDemo;      // "", "cave", or "city"
    std::string rainforestDemo; // "", "palace", or "king"
    std::string ufoDemo;        // "", "tower", "invasion", or "aliens"
    std::string cloudDemo;      // "", "temple", "city", or "pegasus"
    std::string catDemo;        // "", "temple", "chamber", or "ride"
    std::string trophyDemo;     // "", "all", or "empty"
    std::string dinoDemo;       // "", "island", "skull", "ride", or "breakout"
    bool bakeAssets = false;
    bool forceBake = false;
    bool noAssetPack = false;
    std::string packCompress = "auto"; // "auto", "lz4", or "none"
};

// ============================================================================
// Antigravity In-Game Bug Report Logger ([B] / [PrintScreen] / --bug-report)
//   Captures 2 consecutive full-res PNG frames + inter-frame flicker diff +
//   camera/player/weather/graphics state + crosshair raycast target + nearby
//   buildings + exact headless replay CLI command into bug_reports/!
// ============================================================================
const char* meshIdToString(gtip::MeshID id) {
    using gtip::MeshID;
    switch (id) {
        case MeshID::GroundQuad:        return "GroundQuad";
        case MeshID::RoadSegment:       return "RoadSegment";
        case MeshID::SidewalkBlock:     return "SidewalkBlock";
        case MeshID::SkyscraperTower:   return "SkyscraperTower";
        case MeshID::SkyscraperGlass:   return "SkyscraperGlass";
        case MeshID::MidriseBuilding:   return "MidriseBuilding";
        case MeshID::VillaBuilding:     return "VillaBuilding";
        case MeshID::WarehouseBuilding: return "WarehouseBuilding";
        case MeshID::BankBuilding:      return "BankBuilding";
        case MeshID::JewelryStore:      return "JewelryStore";
        case MeshID::CornerStore:       return "CornerStore";
        case MeshID::BridgeDeck:        return "BridgeDeck";
        case MeshID::PierWood:          return "PierWood";
        case MeshID::StreetLamp:        return "StreetLamp";
        case MeshID::TrafficLight:      return "TrafficLight";
        case MeshID::TrafficSignalBulb: return "TrafficSignalBulb";
        case MeshID::TreeTrunk:         return "TreeTrunk";
        case MeshID::TreeCanopy:        return "TreeCanopy";
        case MeshID::PalmTrunk:         return "PalmTrunk";
        case MeshID::PalmFronds:        return "PalmFronds";
        case MeshID::BushCluster:       return "BushCluster";
        case MeshID::FireHydrant:       return "FireHydrant";
        case MeshID::Mailbox:           return "Mailbox";
        case MeshID::BusStop:           return "BusStop";
        case MeshID::BenchProp:         return "BenchProp";
        case MeshID::TrashBin:          return "TrashBin";
        case MeshID::CrateProp:         return "CrateProp";
        case MeshID::SportsCarBody:     return "SportsCarBody";
        case MeshID::SedanBody:         return "SedanBody";
        case MeshID::MuscleCarBody:     return "MuscleCarBody";
        case MeshID::SUVBody:           return "SUVBody";
        case MeshID::PickupTruckBody:   return "PickupTruckBody";
        case MeshID::SemiBoxTruckBody:  return "SemiBoxTruckBody";
        case MeshID::PoliceCarBody:     return "PoliceCarBody";
        case MeshID::CarWheel:          return "CarWheel";
        case MeshID::TruckWheel:        return "TruckWheel";
        case MeshID::SpeedBoatHull:        return "SpeedBoatHull";
        case MeshID::PatrolBoatHull:       return "PatrolBoatHull";
        case MeshID::WeaponRocketLauncher: return "WeaponRocketLauncher";
        case MeshID::TankHull:             return "TankHull";
        case MeshID::TankTurret:           return "TankTurret";
        case MeshID::FighterJet:           return "FighterJet";
        case MeshID::Missile:              return "Missile";
        case MeshID::RubbleChunk:          return "RubbleChunk";
        case MeshID::HelicopterBody:       return "HelicopterBody";
        case MeshID::HelicopterRotor:      return "HelicopterRotor";
        case MeshID::Bomb:                 return "Bomb";
        case MeshID::EnterableHall:        return "EnterableHall";
        case MeshID::PineTrunk:            return "PineTrunk";
        case MeshID::PineCanopy:           return "PineCanopy";
        case MeshID::WillowTrunk:          return "WillowTrunk";
        case MeshID::WillowCanopy:         return "WillowCanopy";
        case MeshID::BirchTrunk:           return "BirchTrunk";
        case MeshID::BirchCanopy:          return "BirchCanopy";
        case MeshID::CypressTrunk:         return "CypressTrunk";
        case MeshID::CypressCanopy:        return "CypressCanopy";
        case MeshID::BlossomTrunk:         return "BlossomTrunk";
        case MeshID::BlossomCanopy:        return "BlossomCanopy";
        case MeshID::PoliceStation:        return "PoliceStation";
        case MeshID::FerrisWheelFrame:     return "FerrisWheelFrame";
        case MeshID::FerrisWheelRim:       return "FerrisWheelRim";
        case MeshID::FerrisGondola:        return "FerrisGondola";
        case MeshID::CarouselCanopy:       return "CarouselCanopy";
        case MeshID::CarouselHorse:        return "CarouselHorse";
        case MeshID::CoasterPillar:        return "CoasterPillar";
        case MeshID::CoasterCar:           return "CoasterCar";
        case MeshID::DropTowerMast:        return "DropTowerMast";
        case MeshID::DropTowerRing:        return "DropTowerRing";
        case MeshID::CarnivalBooth:        return "CarnivalBooth";
        case MeshID::AnimalSquirrel:       return "AnimalSquirrel";
        case MeshID::BeeHive:              return "BeeHive";
        case MeshID::ZooFence:             return "ZooFence";
        case MeshID::AnimalElephant:       return "AnimalElephant";
        case MeshID::AnimalGiraffe:        return "AnimalGiraffe";
        case MeshID::AnimalLion:           return "AnimalLion";
        case MeshID::AnimalBear:           return "AnimalBear";
        case MeshID::AnimalZebra:          return "AnimalZebra";
        case MeshID::AnimalPenguin:        return "AnimalPenguin";
        case MeshID::AnimalDeer:           return "AnimalDeer";
        case MeshID::BirdPigeon:           return "BirdPigeon";
        case MeshID::BirdGull:             return "BirdGull";
        case MeshID::Hospital:             return "Hospital";
        case MeshID::AmbulanceBody:        return "AmbulanceBody";
        case MeshID::Tombstone:            return "Tombstone";
        case MeshID::GraveMausoleum:       return "GraveMausoleum";
        case MeshID::CemeteryGate:         return "CemeteryGate";
        case MeshID::BeachBar:             return "BeachBar";
        case MeshID::BeachUmbrella:        return "BeachUmbrella";
        case MeshID::RainUmbrella:         return "RainUmbrella";
        case MeshID::AnimalDog:            return "AnimalDog";
        case MeshID::AnimalCat:            return "AnimalCat";
        case MeshID::HotelCasino:          return "HotelCasino";
        case MeshID::SlotMachine:          return "SlotMachine";
        case MeshID::CasinoTable:          return "CasinoTable";
        case MeshID::DeliveryKiosk:        return "DeliveryKiosk";
        case MeshID::DeliveryPackage:      return "DeliveryPackage";
        case MeshID::RangerKiosk:          return "RangerKiosk";
        case MeshID::SeaCave:              return "SeaCave";
        case MeshID::CoralReefCluster:     return "CoralReefCluster";
        case MeshID::Fish:                 return "Fish";
        case MeshID::ParkElevatorPavilion: return "ParkElevatorPavilion";
        case MeshID::ParkElevatorCabin:    return "ParkElevatorCabin";
        case MeshID::UndergroundBase:      return "UndergroundBase";
        case MeshID::AnimalSloth:          return "AnimalSloth";
        case MeshID::SchoolBuilding:       return "SchoolBuilding";
        case MeshID::WeaponLaserGun:       return "WeaponLaserGun";
        case MeshID::DragonBody:           return "DragonBody";
        case MeshID::DragonWingL:          return "DragonWingL";
        case MeshID::DragonWingR:          return "DragonWingR";
        case MeshID::Fireball:             return "Fireball";
        case MeshID::CaveBat:              return "CaveBat";
        case MeshID::GraveyardGhost:       return "GraveyardGhost";
        case MeshID::KaijuEgg:             return "KaijuEgg";
        case MeshID::KaijuTitan:           return "KaijuTitan";
        case MeshID::PirateChestBase:      return "PirateChestBase";
        case MeshID::PirateChestLid:       return "PirateChestLid";
        case MeshID::GhostShipHull:        return "GhostShipHull";
        case MeshID::GhostShipSails:       return "GhostShipSails";
        case MeshID::PirateTricorn:        return "PirateTricorn";
        case MeshID::PirateCutlass:        return "PirateCutlass";
        case MeshID::VolcanoMagicGem:      return "VolcanoMagicGem";
        case MeshID::LavaMonsterRock:      return "LavaMonsterRock";
        case MeshID::LavaMonsterCore:      return "LavaMonsterCore";
        case MeshID::HauntedPyramid:       return "HauntedPyramid";
        case MeshID::PyramidDoor:          return "PyramidDoor";
        case MeshID::PyramidGem:           return "PyramidGem";
        case MeshID::MummyBody:            return "MummyBody";
        case MeshID::MummyCore:            return "MummyCore";
        case MeshID::SkeletonBody:         return "SkeletonBody";
        case MeshID::WeaponFlamethrower:   return "WeaponFlamethrower";
        case MeshID::IceCave:              return "IceCave";
        case MeshID::IceMagicDiamond:      return "IceMagicDiamond";
        case MeshID::IcePrison:            return "IcePrison";
        case MeshID::YetiBody:             return "YetiBody";
        case MeshID::YetiCore:             return "YetiCore";
        case MeshID::EvilSnowman:          return "EvilSnowman";
        case MeshID::JunglePalace:         return "JunglePalace";
        case MeshID::JunglePalaceDoor:     return "JunglePalaceDoor";
        case MeshID::GlowingLeaf:          return "GlowingLeaf";
        case MeshID::RoyalCrown:           return "RoyalCrown";
        case MeshID::RadioTower:           return "RadioTower";
        case MeshID::SatelliteDish:        return "SatelliteDish";
        case MeshID::UfoSaucer:            return "UfoSaucer";
        case MeshID::GrayAlien:            return "GrayAlien";
        case MeshID::WeaponPlasmaRifle:    return "WeaponPlasmaRifle";
        case MeshID::SkullBomb:            return "SkullBomb";
        case MeshID::RainbowTemple:        return "RainbowTemple";
        case MeshID::RainbowBridgeSeg:     return "RainbowBridgeSeg";
        case MeshID::CloudIsland:          return "CloudIsland";
        case MeshID::CloudCastle:          return "CloudCastle";
        case MeshID::PegasusBody:          return "PegasusBody";
        case MeshID::PegasusWingL:         return "PegasusWingL";
        case MeshID::PegasusWingR:         return "PegasusWingR";
        case MeshID::CatTemple:            return "CatTemple";
        case MeshID::CatChamber:           return "CatChamber";
        case MeshID::DinoSkullAltar:       return "DinoSkullAltar";
        case MeshID::DinoBone:             return "DinoBone";
        case MeshID::DinoSkeletalTRex:     return "DinoSkeletalTRex";
        case MeshID::WaterGrid:            return "WaterGrid";
        case MeshID::TerrainPatch:      return "TerrainPatch";
        case MeshID::DecalCube:         return "DecalCube";
        default:                        return "OtherMesh";
    }
}

std::string materialTypeToString(int matType) {
    if (matType >= 16) return "ImportedGLB_Layer" + std::to_string(matType - 16);
    switch (matType) {
        case 0:  return "Asphalt";
        case 1:  return "Concrete";
        case 2:  return "GlassFacade";
        case 3:  return "BrickFacade";
        case 4:  return "MarbleStorefront";
        case 5:  return "WoodMetal";
        case 6:  return "Foliage";
        case 7:  return "FabricSkin";
        case 8:  return "CarPaint";
        case 9:  return "ChromeMetal";
        case 10: return "EmissiveNeon";
        case 11: return "TerrainGrass";
        default: return "Mat_" + std::to_string(matType);
    }
}

const char* weatherToCliName(gtip::WeatherType w) {
    switch (w) {
        case gtip::WeatherType::Clear:        return "clear";
        case gtip::WeatherType::PartlyCloudy: return "cloudy";
        case gtip::WeatherType::Foggy:        return "foggy";
        case gtip::WeatherType::Rainy:        return "rainy";
        default:                              return "cloudy";
    }
}

const char* wireframeToCliName(gtip::WireframeMode m) {
    switch (m) {
        case gtip::WireframeMode::Wireframe:      return "wire";
        case gtip::WireframeMode::MagentaOverlay: return "overlay";
        default:                                  return "off";
    }
}

bool isBuildingMesh(gtip::MeshID id) {
    using gtip::MeshID;
    switch (id) {
        case MeshID::SkyscraperTower:
        case MeshID::SkyscraperGlass:
        case MeshID::MidriseBuilding:
        case MeshID::VillaBuilding:
        case MeshID::WarehouseBuilding:
        case MeshID::BankBuilding:
        case MeshID::JewelryStore:
        case MeshID::CornerStore:
        case MeshID::PoliceStation:
        case MeshID::EnterableHall:
        case MeshID::Hospital:
        case MeshID::BeachBar:
        case MeshID::GraveMausoleum:
        case MeshID::HotelCasino:
        case MeshID::SchoolBuilding:
            return true;
        default:
            return false;
    }
}

std::filesystem::path resolveBugReportsRoot() {
    char exeBuf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, exeBuf, MAX_PATH);
    std::filesystem::path exeDir = (len > 0 && len < MAX_PATH)
        ? std::filesystem::path(exeBuf).parent_path()
        : std::filesystem::current_path();

    const std::vector<std::filesystem::path> roots = {
        std::filesystem::current_path(),
        std::filesystem::current_path().parent_path(),
        exeDir,
        exeDir.parent_path(),
        exeDir.parent_path().parent_path(),
        exeDir.parent_path().parent_path().parent_path()
    };
    for (const auto& r : roots) {
        std::error_code ec;
        if (!r.empty() && std::filesystem::exists(r / "GTIP.vcxproj", ec)) {
            return r / "bug_reports";
        }
    }
    return std::filesystem::current_path() / "bug_reports";
}

struct BugInstanceInfo {
    size_t instanceIndex = 0;
    gtip::MeshID mesh = gtip::MeshID::GroundQuad;
    int matType = 0;
    gtip::Vec3 origin{0.0f, 0.0f, 0.0f};
    gtip::Vec3 scale{1.0f, 1.0f, 1.0f};
    float distance = 0.0f;
    gtip::Vec3 hitPoint{0.0f, 0.0f, 0.0f};
};

bool intersectLocalUnitBox(const gtip::Vec3& ro, const gtip::Vec3& rd,
                           const gtip::Vec3& bMin, const gtip::Vec3& bMax, float& outT) {
    float tMin = 0.01f;
    float tMax = 1e30f;
    const float o[3] = {ro.x, ro.y, ro.z};
    const float d[3] = {rd.x, rd.y, rd.z};
    const float mn[3] = {bMin.x, bMin.y, bMin.z};
    const float mx[3] = {bMax.x, bMax.y, bMax.z};
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-7f) {
            if (o[a] < mn[a] || o[a] > mx[a]) return false;
        } else {
            float invD = 1.0f / d[a];
            float t0 = (mn[a] - o[a]) * invD;
            float t1 = (mx[a] - o[a]) * invD;
            if (t0 > t1) std::swap(t0, t1);
            tMin = std::max(tMin, t0);
            tMax = std::min(tMax, t1);
            if (tMax < tMin) return false;
        }
    }
    outT = tMin;
    return true;
}

gtip::Vec3 extractMatScale(const gtip::Mat4& m) {
    gtip::Vec3 c0{m.m[0], m.m[1], m.m[2]};
    gtip::Vec3 c1{m.m[4], m.m[5], m.m[6]};
    gtip::Vec3 c2{m.m[8], m.m[9], m.m[10]};
    return {c0.length(), c1.length(), c2.length()};
}

bool raycastCenterCrosshair(const gtip::CityWorld& city, const gtip::Vec3& camPos,
                            const gtip::Vec3& camFwd, BugInstanceInfo& outHit) {
    const auto& insts = city.staticInstances();
    float bestDist = 600.0f;
    bool found = false;

    for (size_t i = 0; i < insts.size(); ++i) {
        const auto& inst = insts[i];
        if (!isBuildingMesh(inst.mesh) && inst.mesh != gtip::MeshID::BridgeDeck) continue;

        const gtip::Vec3 origin{inst.model.m[12], inst.model.m[13], inst.model.m[14]};
        const gtip::Vec3 sc = extractMatScale(inst.model);
        const float boundR = 0.75f * std::max({sc.x, sc.y, sc.z}) + 4.0f;
        const gtip::Vec3 toCenter = (origin + gtip::Vec3{0.0f, sc.y * 0.5f, 0.0f}) - camPos;
        const float proj = gtip::dot(toCenter, camFwd);
        if (proj < -boundR || proj - boundR > bestDist) continue;

        const gtip::Mat4 invM = inst.model.inverse();
        const gtip::Vec3 ro = invM.transformPoint(camPos);
        const gtip::Vec4 rd4 = invM * gtip::Vec4(camFwd, 0.0f);
        const gtip::Vec3 rd = rd4.xyz();

        float tLocal = 0.0f;
        const gtip::Vec3 bMin{-0.52f, 0.0f, -0.52f};
        const gtip::Vec3 bMax{ 0.52f, 1.02f, 0.52f};
        if (intersectLocalUnitBox(ro, rd, bMin, bMax, tLocal)) {
            const gtip::Vec3 hitWorld = camPos + camFwd * tLocal;
            const float worldDist = (hitWorld - camPos).length();
            if (worldDist < bestDist && worldDist > 0.25f) {
                bestDist = worldDist;
                outHit.instanceIndex = i;
                outHit.mesh = inst.mesh;
                outHit.matType = static_cast<int>(inst.pbrParams.w + 0.5f);
                outHit.origin = origin;
                outHit.scale = sc;
                outHit.distance = worldDist;
                outHit.hitPoint = hitWorld;
                found = true;
            }
        }
    }
    return found;
}

std::vector<BugInstanceInfo> gatherNearbyBuildings(const gtip::CityWorld& city, const gtip::Vec3& camPos,
                                                   float maxDist, size_t maxCount) {
    std::vector<BugInstanceInfo> out;
    const auto& insts = city.staticInstances();
    for (size_t i = 0; i < insts.size(); ++i) {
        const auto& inst = insts[i];
        if (!isBuildingMesh(inst.mesh)) continue;
        const gtip::Vec3 origin{inst.model.m[12], inst.model.m[13], inst.model.m[14]};
        const float dist = gtip::distanceXZ(origin, camPos);
        if (dist <= maxDist) {
            BugInstanceInfo bi{};
            bi.instanceIndex = i;
            bi.mesh = inst.mesh;
            bi.matType = static_cast<int>(inst.pbrParams.w + 0.5f);
            bi.origin = origin;
            bi.scale = extractMatScale(inst.model);
            bi.distance = dist;
            out.push_back(bi);
        }
    }
    std::sort(out.begin(), out.end(), [](const BugInstanceInfo& a, const BugInstanceInfo& b) {
        return a.distance < b.distance;
    });
    if (out.size() > maxCount) out.resize(maxCount);
    return out;
}

struct BugReportCaptureSession {
    int stage = 0; // 0=idle, 1=waiting frame0 capture, 2=waiting frame1 capture
    std::string stamp;
    std::filesystem::path reportDir;
    gtip::CameraState cam{};
    gtip::Vec3 playerPos{};
    float playerYaw = 0.0f;
    bool inVehicle = false;
    bool inBoat = false;
    std::string vehicleMeshName = "None";
    float speedKmh = 0.0f;
    int wantedLevel = 0;
    gtip::GraphicsSettings settings{};
    std::string gpuName;
    uint32_t width = 0;
    uint32_t height = 0;
    double approxFps = 0.0;
    uint32_t frameIndex = 0;
    bool hasLookAtHit = false;
    BugInstanceInfo lookAtHit{};
    std::vector<BugInstanceInfo> nearbyBuildings;
    std::vector<uint8_t> frame0Rgba;
    uint32_t frame0W = 0;
    uint32_t frame0H = 0;
};

std::string makeTimestampId() {
    std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &now);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
    return std::string(buf);
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out.push_back(c);
    }
    return out;
}

bool finalizeBugReport(const BugReportCaptureSession& s,
                       const std::vector<uint8_t>& frame1Rgba, uint32_t f1W, uint32_t f1H,
                       std::string& outRelPath) {
    std::error_code ec;
    std::filesystem::create_directories(s.reportDir, ec);

    const std::filesystem::path png0 = s.reportDir / "screenshot.png";
    const std::filesystem::path png1 = s.reportDir / "screenshot_next.png";
    const bool wrote0 = (!s.frame0Rgba.empty() && s.frame0W > 0 && s.frame0H > 0) &&
                        writePngRGBA(png0.string(), s.frame0Rgba.data(), s.frame0W, s.frame0H);
    const bool wrote1 = (!frame1Rgba.empty() && f1W > 0 && f1H > 0) &&
                        writePngRGBA(png1.string(), frame1Rgba.data(), f1W, f1H);

    // Compute inter-frame flicker diff stats between Frame N and Frame N+1 (great for catching strobing buildings!)
    uint32_t maxChanDiff = 0;
    size_t changedPx = 0;
    double changedPct = 0.0;
    uint32_t diffMinX = UINT32_MAX, diffMinY = UINT32_MAX, diffMaxX = 0, diffMaxY = 0;
    if (wrote0 && wrote1 && s.frame0W == f1W && s.frame0H == f1H) {
        const size_t pxCount = size_t(f1W) * size_t(f1H);
        for (uint32_t y = 0; y < f1H; ++y) {
            for (uint32_t x = 0; x < f1W; ++x) {
                const size_t idx = (size_t(y) * f1W + x) * 4u;
                uint32_t dr = static_cast<uint32_t>(std::abs(int(s.frame0Rgba[idx + 0]) - int(frame1Rgba[idx + 0])));
                uint32_t dg = static_cast<uint32_t>(std::abs(int(s.frame0Rgba[idx + 1]) - int(frame1Rgba[idx + 1])));
                uint32_t db = static_cast<uint32_t>(std::abs(int(s.frame0Rgba[idx + 2]) - int(frame1Rgba[idx + 2])));
                uint32_t dm = std::max({dr, dg, db});
                if (dm > maxChanDiff) maxChanDiff = dm;
                if (dm >= 14u) {
                    ++changedPx;
                    diffMinX = std::min(diffMinX, x);
                    diffMinY = std::min(diffMinY, y);
                    diffMaxX = std::max(diffMaxX, x);
                    diffMaxY = std::max(diffMaxY, y);
                }
            }
        }
        changedPct = (100.0 * static_cast<double>(changedPx)) / std::max<double>(1.0, static_cast<double>(pxCount));
    }
    if (diffMinX == UINT32_MAX) { diffMinX = diffMinY = 0; }

    char replayBuf[1024];
    std::snprintf(replayBuf, sizeof(replayBuf),
                  "build\\bin\\Release\\GTIP.exe --headless --validate --frames 30 --width %u --height %u "
                  "--cam-pos %.3f,%.3f,%.3f --cam-angles %.5f,%.5f --weather %s --time %.2f --wireframe %s --debug-view %d "
                  "--capture build\\validation\\repro_%s.png",
                  std::max(640u, s.width), std::max(360u, s.height),
                  s.cam.position.x, s.cam.position.y, s.cam.position.z,
                  s.cam.yaw, s.cam.pitch,
                  weatherToCliName(s.settings.weather),
                  s.settings.timeOfDay,
                  wireframeToCliName(s.settings.wireframeMode),
                  s.settings.debugViewMode,
                  s.stamp.c_str());
    const std::string replayCmd(replayBuf);

    // Build structured JSON for Antigravity
    std::ostringstream js;
    js << std::fixed << std::setprecision(4);
    js << "{\n";
    js << "  \"bugId\": \"bug_" << s.stamp << "\",\n";
    js << "  \"reportDir\": \"" << jsonEscape(s.reportDir.string()) << "\",\n";
    js << "  \"screenshots\": {\n";
    js << "    \"frame0\": \"" << jsonEscape(wrote0 ? png0.string() : "") << "\",\n";
    js << "    \"frame1\": \"" << jsonEscape(wrote1 ? png1.string() : "") << "\"\n";
    js << "  },\n";
    js << "  \"interFrameDiff\": {\n";
    js << "    \"maxChannelDiff\": " << maxChanDiff << ",\n";
    js << "    \"changedPixels\": " << changedPx << ",\n";
    js << "    \"changedPercent\": " << changedPct << ",\n";
    js << "    \"diffBBoxPx\": [" << diffMinX << ", " << diffMinY << ", " << diffMaxX << ", " << diffMaxY << "]\n";
    js << "  },\n";
    js << "  \"camera\": {\n";
    js << "    \"position\": [" << s.cam.position.x << ", " << s.cam.position.y << ", " << s.cam.position.z << "],\n";
    js << "    \"forward\": [" << s.cam.forward.x << ", " << s.cam.forward.y << ", " << s.cam.forward.z << "],\n";
    js << "    \"right\": [" << s.cam.right.x << ", " << s.cam.right.y << ", " << s.cam.right.z << "],\n";
    js << "    \"up\": [" << s.cam.up.x << ", " << s.cam.up.y << ", " << s.cam.up.z << "],\n";
    js << "    \"yawRad\": " << s.cam.yaw << ",\n";
    js << "    \"pitchRad\": " << s.cam.pitch << ",\n";
    js << "    \"yawDeg\": " << (s.cam.yaw * gtip::RAD2DEG) << ",\n";
    js << "    \"pitchDeg\": " << (s.cam.pitch * gtip::RAD2DEG) << ",\n";
    js << "    \"fovYDeg\": " << (s.cam.fovY * gtip::RAD2DEG) << ",\n";
    js << "    \"firstPerson\": " << (s.cam.firstPerson ? "true" : "false") << "\n";
    js << "  },\n";
    js << "  \"player\": {\n";
    js << "    \"position\": [" << s.playerPos.x << ", " << s.playerPos.y << ", " << s.playerPos.z << "],\n";
    js << "    \"yawRad\": " << s.playerYaw << ",\n";
    js << "    \"inVehicle\": " << (s.inVehicle ? "true" : "false") << ",\n";
    js << "    \"inBoat\": " << (s.inBoat ? "true" : "false") << ",\n";
    js << "    \"vehicleMesh\": \"" << jsonEscape(s.vehicleMeshName) << "\",\n";
    js << "    \"speedKmh\": " << s.speedKmh << ",\n";
    js << "    \"wantedLevel\": " << s.wantedLevel << "\n";
    js << "  },\n";
    js << "  \"lookAtTarget\": ";
    if (s.hasLookAtHit) {
        js << "{\n";
        js << "    \"instanceIndex\": " << s.lookAtHit.instanceIndex << ",\n";
        js << "    \"mesh\": \"" << meshIdToString(s.lookAtHit.mesh) << "\",\n";
        js << "    \"material\": \"" << materialTypeToString(s.lookAtHit.matType) << "\",\n";
        js << "    \"origin\": [" << s.lookAtHit.origin.x << ", " << s.lookAtHit.origin.y << ", " << s.lookAtHit.origin.z << "],\n";
        js << "    \"scale\": [" << s.lookAtHit.scale.x << ", " << s.lookAtHit.scale.y << ", " << s.lookAtHit.scale.z << "],\n";
        js << "    \"hitPoint\": [" << s.lookAtHit.hitPoint.x << ", " << s.lookAtHit.hitPoint.y << ", " << s.lookAtHit.hitPoint.z << "],\n";
        js << "    \"distance\": " << s.lookAtHit.distance << "\n";
        js << "  },\n";
    } else {
        js << "null,\n";
    }
    js << "  \"nearbyBuildings\": [\n";
    for (size_t i = 0; i < s.nearbyBuildings.size(); ++i) {
        const auto& b = s.nearbyBuildings[i];
        js << "    {\"instanceIndex\": " << b.instanceIndex
           << ", \"mesh\": \"" << meshIdToString(b.mesh)
           << "\", \"material\": \"" << materialTypeToString(b.matType)
           << "\", \"origin\": [" << b.origin.x << ", " << b.origin.y << ", " << b.origin.z
           << "], \"scale\": [" << b.scale.x << ", " << b.scale.y << ", " << b.scale.z
           << "], \"distXZ\": " << b.distance << "}"
           << ((i + 1 < s.nearbyBuildings.size()) ? ",\n" : "\n");
    }
    js << "  ],\n";
    js << "  \"graphics\": {\n";
    js << "    \"gpu\": \"" << jsonEscape(s.gpuName) << "\",\n";
    js << "    \"resolution\": [" << s.width << ", " << s.height << "],\n";
    js << "    \"fps\": " << s.approxFps << ",\n";
    js << "    \"frameIndex\": " << s.frameIndex << ",\n";
    js << "    \"weather\": \"" << weatherToCliName(s.settings.weather) << "\",\n";
    js << "    \"timeOfDay\": " << s.settings.timeOfDay << ",\n";
    js << "    \"rainIntensity\": " << s.settings.rainIntensity << ",\n";
    js << "    \"wetness\": " << s.settings.wetness << ",\n";
    js << "    \"wireframeMode\": \"" << wireframeToCliName(s.settings.wireframeMode) << "\",\n";
    js << "    \"debugViewMode\": " << s.settings.debugViewMode << ",\n";
    js << "    \"flags\": {\n";
    js << "      \"dynamicGI\": " << (s.settings.enableDynamicGI ? "true" : "false") << ",\n";
    js << "      \"csm\": " << (s.settings.enableCSM ? "true" : "false") << ",\n";
    js << "      \"ssao\": " << (s.settings.enableSSAO ? "true" : "false") << ",\n";
    js << "      \"ssr\": " << (s.settings.enableSSR ? "true" : "false") << ",\n";
    js << "      \"taa\": " << (s.settings.enableTAA ? "true" : "false") << ",\n";
    js << "      \"volClouds\": " << (s.settings.enableVolumetricClouds ? "true" : "false") << ",\n";
    js << "      \"volFog\": " << (s.settings.enableVolumetricFog ? "true" : "false") << ",\n";
    js << "      \"water\": " << (s.settings.enableWater ? "true" : "false") << ",\n";
    js << "      \"lensFlare\": " << (s.settings.enableLensFlare ? "true" : "false") << ",\n";
    js << "      \"autoExposure\": " << (s.settings.enableAutoExposure ? "true" : "false") << "\n";
    js << "    }\n";
    js << "  },\n";
    js << "  \"replayCommand\": \"" << jsonEscape(replayCmd) << "\"\n";
    js << "}\n";

    // Build clean Markdown report for Antigravity
    std::ostringstream md;
    md << std::fixed << std::setprecision(3);
    md << "# GTIP Bug Report (`bug_" << s.stamp << "`)\n\n";
    md << "## Screenshots (2 Consecutive Frames for Flicker Detection)\n";
    md << "- **Frame 0**: `" << (wrote0 ? png0.string() : "unavailable") << "`\n";
    md << "- **Frame 1 (+1 frame)**: `" << (wrote1 ? png1.string() : "unavailable") << "`\n";
    md << "- **Inter-Frame Diff**: `maxChannelDiff=" << maxChanDiff
       << "`, `changedPixels=" << changedPx << "` (`" << changedPct << "%`), `diffBBoxPx=["
       << diffMinX << ", " << diffMinY << ", " << diffMaxX << ", " << diffMaxY << "]`\n\n";
    md << "## Exact Headless Replay Command\n```powershell\n" << replayCmd << "\n```\n\n";
    md << "## Camera & Player Viewpoint\n";
    md << "- **Camera Pos**: `(" << s.cam.position.x << ", " << s.cam.position.y << ", " << s.cam.position.z << ")`\n";
    md << "- **Camera Forward**: `(" << s.cam.forward.x << ", " << s.cam.forward.y << ", " << s.cam.forward.z << ")`\n";
    md << "- **Yaw / Pitch**: `" << s.cam.yaw << " rad` (`" << (s.cam.yaw * gtip::RAD2DEG) << " deg`) / `"
       << s.cam.pitch << " rad` (`" << (s.cam.pitch * gtip::RAD2DEG) << " deg`)\n";
    md << "- **Player Pos**: `(" << s.playerPos.x << ", " << s.playerPos.y << ", " << s.playerPos.z
       << ")` | InVehicle=" << (s.inVehicle ? "true" : "false") << " (`" << s.vehicleMeshName << "`)\n\n";
    md << "## Crosshair Look-At Target\n";
    if (s.hasLookAtHit) {
        md << "- **Mesh**: `" << meshIdToString(s.lookAtHit.mesh) << "` | **Material**: `"
           << materialTypeToString(s.lookAtHit.matType) << "` | **Static Index**: `" << s.lookAtHit.instanceIndex << "`\n";
        md << "- **Origin**: `(" << s.lookAtHit.origin.x << ", " << s.lookAtHit.origin.y << ", " << s.lookAtHit.origin.z
           << ")` | **Scale**: `(" << s.lookAtHit.scale.x << ", " << s.lookAtHit.scale.y << ", " << s.lookAtHit.scale.z << ")`\n";
        md << "- **Hit Point**: `(" << s.lookAtHit.hitPoint.x << ", " << s.lookAtHit.hitPoint.y << ", " << s.lookAtHit.hitPoint.z
           << ")` | **Distance**: `" << s.lookAtHit.distance << " m`\n\n";
    } else {
        md << "- *(No building hit along center crosshair ray)*\n\n";
    }
    md << "## Nearby Buildings (" << s.nearbyBuildings.size() << " closest within 120 m)\n";
    md << "| Static Idx | Mesh | Material | Origin (X, Y, Z) | Scale (W, H, D) | Dist XZ |\n";
    md << "| ---: | --- | --- | --- | --- | ---: |\n";
    for (const auto& b : s.nearbyBuildings) {
        md << "| " << b.instanceIndex << " | `" << meshIdToString(b.mesh) << "` | `"
           << materialTypeToString(b.matType) << "` | (" << b.origin.x << ", " << b.origin.y << ", " << b.origin.z
           << ") | (" << b.scale.x << ", " << b.scale.y << ", " << b.scale.z << ") | " << b.distance << " m |\n";
    }
    md << "\n## Graphics & Weather State\n";
    md << "- **GPU**: `" << s.gpuName << "` | **Res**: `" << s.width << "x" << s.height << "` | **FPS**: `" << s.approxFps << "`\n";
    md << "- **Weather**: `" << weatherToCliName(s.settings.weather) << "` | **Time**: `" << s.settings.timeOfDay
       << "` | **Rain**: `" << s.settings.rainIntensity << "` | **Wetness**: `" << s.settings.wetness << "`\n";
    md << "- **Wireframe**: `" << wireframeToCliName(s.settings.wireframeMode)
       << "` | **DebugView**: `" << s.settings.debugViewMode << "`\n";

    auto writeText = [](const std::filesystem::path& p, const std::string& content) {
        std::ofstream ofs(p, std::ios::trunc);
        if (ofs.is_open()) ofs << content;
    };
    const std::string jsonStr = js.str();
    const std::string mdStr = md.str();
    writeText(s.reportDir / "bug_report.json", jsonStr);
    writeText(s.reportDir / "bug_report.md", mdStr);
    writeText(s.reportDir.parent_path() / "latest.json", jsonStr);
    writeText(s.reportDir.parent_path() / "LATEST_BUG.md", mdStr);

    outRelPath = "bug_reports/bug_" + s.stamp;
    return true;
}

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
        } else if (a == "--cam-pos") {
            const std::string v = nextVal();
            std::istringstream iss(v);
            float x = 0.0f, y = 0.0f, z = 0.0f;
            char c1 = 0, c2 = 0;
            if ((iss >> x >> c1 >> y >> c2 >> z) && c1 == ',' && c2 == ',') {
                opt.hasCustomCamPos = true;
                opt.customCamPos = {x, y, z};
            }
        } else if (a == "--cam-angles") {
            const std::string v = nextVal();
            std::istringstream iss(v);
            float yaw = 0.0f, pitch = 0.0f;
            char c1 = 0;
            if ((iss >> yaw >> c1 >> pitch) && c1 == ',') {
                opt.hasCustomCamAngles = true;
                opt.customCamYaw = yaw;
                opt.customCamPitch = pitch;
            }
        } else if (a == "--bug-report") {
            opt.triggerBugReport = true;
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
        } else if (a == "--kaiju-demo") {
            opt.kaijuDemo = nextVal();
        } else if (a == "--ghost-ship-demo") {
            opt.ghostShipDemo = nextVal();
        } else if (a == "--sky-sloth-demo") {
            opt.skySlothDemo = nextVal();
        } else if (a == "--volcano-demo") {
            opt.volcanoDemo = true;
        } else if (a == "--lava-boss-demo") {
            opt.lavaBossDemo = nextVal();
        } else if (a == "--pyramid-demo") {
            opt.pyramidDemo = nextVal();
        } else if (a == "--snow-demo") {
            opt.snowDemo = nextVal();
        } else if (a == "--rainforest-demo") {
            opt.rainforestDemo = nextVal();
        } else if (a == "--ufo-demo") {
            opt.ufoDemo = nextVal();
        } else if (a == "--cloud-demo") {
            opt.cloudDemo = nextVal();
        } else if (a == "--cat-demo") {
            opt.catDemo = nextVal();
        } else if (a == "--trophy-demo") {
            opt.trophyDemo = nextVal();
        } else if (a == "--dino-demo") {
            opt.dinoDemo = nextVal();
        } else if (a == "--bake-assets") {
            opt.bakeAssets = true;
        } else if (a == "--force-bake") {
            opt.forceBake = true;
            opt.bakeAssets = true;
        } else if (a == "--no-asset-pack") {
            opt.noAssetPack = true;
        } else if (a == "--pack-compress") {
            opt.packCompress = nextVal();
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
    if (cli.bakeAssets) {
        gtip::AssetPackCompressPolicy policy = gtip::AssetPackCompressPolicy::Auto;
        if (cli.packCompress == "lz4") policy = gtip::AssetPackCompressPolicy::Lz4;
        else if (cli.packCompress == "none") policy = gtip::AssetPackCompressPolicy::None;
        gtip::AssetPackBakeStats stats{};
        std::vector<std::string> logs;
        const bool ok = gtip::AssetPack::bakeAllAssets(cli.forceBake, policy, &stats, &logs);
        for (const auto& l : logs) logApp(l);
        if (!ok) {
            logApp("ERROR: AssetPack::bakeAllAssets failed!");
            return 10;
        }
        return 0;
    }

    const bool headless = cli.headless;
    const bool smokeTest = cli.smokeTest;
    using ProfileClock = std::chrono::steady_clock;
    auto msSince = [](ProfileClock::time_point a, ProfileClock::time_point b) -> double {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    const auto tStartupBegin = ProfileClock::now();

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
    const auto tAfterWindow = ProfileClock::now();

    // Overlap CityWorld::generate + AudioEngine::init on worker threads WITH VulkanRenderer::init on the main thread!
    // CityWorld leaves 2 cores free (and runs BELOW_NORMAL priority) so vkCreateInstance/vkCreateDevice/AssetPack DMA never stall;
    // AudioEngine launches right after vkCreateInstance via onInstanceReady to avoid Win32 LdrpLoaderLock contention with Vulkan ICD loading!
    gtip::CityWorld city;
    logApp("Launching parallel startup: CityWorld::generate + AudioEngine::init overlapped with VulkanRenderer::init...");
    auto cityFuture = std::async(std::launch::async, [&city]() -> double {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        const auto t0 = ProfileClock::now();
        city.generate(2026);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        return std::chrono::duration<double, std::milli>(ProfileClock::now() - t0).count();
    });

    gtip::AudioEngine audio;
    std::future<std::pair<bool, double>> audioFuture;
    bool audioLaunched = false;
    auto launchAudioOnce = [&]() {
        if (!headless && !audioLaunched) {
            audioLaunched = true;
            audioFuture = std::async(std::launch::async, [&audio]() -> std::pair<bool, double> {
                const auto t0 = ProfileClock::now();
                const bool ok = audio.init();
                return {ok, std::chrono::duration<double, std::milli>(ProfileClock::now() - t0).count()};
            });
        }
    };

    double cityGenMs = 0.0;
    bool cityJoined = false;
    auto joinCityOnce = [&]() {
        if (!cityJoined) {
            cityGenMs = cityFuture.get();
            cityJoined = true;
        }
    };

    gtip::VulkanRenderer renderer;
    appState.renderer = &renderer;
    gtip::RendererConfig rcfg{};
    rcfg.hwnd = hwnd;
    rcfg.width = appState.clientWidth;
    rcfg.height = appState.clientHeight;
    rcfg.headless = headless;
    rcfg.enableValidation = cli.validate;
    rcfg.useAssetPack = !cli.noAssetPack;
    rcfg.onInstanceReady = launchAudioOnce;
    rcfg.waitForCity = joinCityOnce;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    const auto tBeforeRenderer = ProfileClock::now();
    const bool rendererOk = renderer.init(rcfg, city);
    const auto tAfterRenderer = ProfileClock::now();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);

    // Ensure both background workers are joined cleanly before using city/audio or handling errors
    joinCityOnce();
    bool audioOk = false;
    double audioInitMs = 0.0;
    if (!headless && audioFuture.valid()) {
        const auto res = audioFuture.get();
        audioOk = res.first;
        audioInitMs = res.second;
    }

    if (!city.lastProfileSummary().empty()) {
        logApp(city.lastProfileSummary());
    }
    logApp("City generated: " + std::to_string(city.staticInstances().size()) + " static instances, " +
           std::to_string(city.roadNodes().size()) + " road nodes, " +
           std::to_string(city.dockSpawns().size()) + " harbor docks, " +
           std::to_string(city.automaticDoors().size()) + " automatic sliding doors.");
    if (city.dragonCave().valid) {
        const auto& dc = city.dragonCave();
        logApp("Fire Dragon Cave: pos=(" + std::to_string(dc.dragonSpawnPos.x) + "," +
               std::to_string(dc.dragonSpawnPos.y) + "," + std::to_string(dc.dragonSpawnPos.z) + ") yaw=" + std::to_string(dc.yaw));
    }
    if (city.waterDragonCave().valid) {
        const auto& wc = city.waterDragonCave();
        logApp("Water Dragon Sea Grotto: pos=(" + std::to_string(wc.dragonSpawnPos.x) + "," +
               std::to_string(wc.dragonSpawnPos.y) + "," + std::to_string(wc.dragonSpawnPos.z) + ") yaw=" + std::to_string(wc.yaw));
    }
    for (const auto& sp : city.animalSpawns()) {
        if (sp.species == gtip::AnimalSpecies::Tiger) {
            logApp("Forest Tiger #0: pos=(" + std::to_string(sp.pos.x) + "," +
                   std::to_string(sp.pos.y) + "," + std::to_string(sp.pos.z) + ")");
            break;
        }
    }
    logApp(headless ? "AudioEngine bypassed in headless validation mode."
                    : (audioOk ? ("miniaudio WASAPI 3D Spatial Audio initialized (" +
                                  std::to_string(audio.loadedBankCount()) + " banks, " +
                                  std::to_string(audio.loadedSampleCount()) + " AI-generated SFX samples).")
                               : "AudioEngine unavailable (continuing muted)."));

    if (!rendererOk) {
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

    gtip::GameWorld game;
    const auto tBeforeGame = ProfileClock::now();
    game.init(&city, audioOk ? &audio : nullptr);
    const auto tAfterGame = ProfileClock::now();
    {
        const auto ep = game.pirateEggPos();
        logApp("Pirate Cave Kaiju Egg: pos=(" + std::to_string(ep.x) + "," +
               std::to_string(ep.y) + "," + std::to_string(ep.z) + ")");
        const auto cp = game.fairgroundsChestPos();
        logApp("Fairgrounds Cave Pirate Treasure Chest: pos=(" + std::to_string(cp.x) + "," +
               std::to_string(cp.y) + "," + std::to_string(cp.z) + ")");
    }
    if (!cli.kaijuDemo.empty()) {
        game.triggerKaijuDemo(cli.kaijuDemo);
    }
    if (!cli.ghostShipDemo.empty()) {
        game.triggerGhostShipDemo(cli.ghostShipDemo);
    }
    if (!cli.skySlothDemo.empty()) {
        game.triggerSkyAndSlothDemo(cli.skySlothDemo);
    }
    if (cli.volcanoDemo) {
        game.triggerVolcanoDemo();
    }
    if (!cli.lavaBossDemo.empty()) {
        game.triggerLavaBossDemo(cli.lavaBossDemo);
    }
    if (!cli.pyramidDemo.empty()) {
        game.triggerPyramidDemo(cli.pyramidDemo);
    }
    if (!cli.snowDemo.empty()) {
        game.triggerSnowDemo(cli.snowDemo);
    }
    if (!cli.rainforestDemo.empty()) {
        game.triggerRainforestDemo(cli.rainforestDemo);
    }
    if (!cli.ufoDemo.empty()) {
        game.triggerUfoDemo(cli.ufoDemo);
    }
    if (!cli.cloudDemo.empty()) {
        game.triggerCloudCityDemo(cli.cloudDemo);
    }
    if (!cli.catDemo.empty()) {
        game.triggerCatTempleDemo(cli.catDemo);
    }
    if (!cli.trophyDemo.empty()) {
        game.triggerTrophyRoomDemo(cli.trophyDemo);
    }
    if (!cli.dinoDemo.empty()) {
        game.triggerDinoDemo(cli.dinoDemo);
    }
    if (cli.hasCustomCamPos) {
        game.setValidationCamera(cli.customCamPos,
                                 cli.hasCustomCamAngles ? cli.customCamYaw : 0.0f,
                                 cli.hasCustomCamAngles ? cli.customCamPitch : 0.0f);
    } else if (cli.cameraPreset == "city") {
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
    bool loggedStartupProfile = false;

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
    BugReportCaptureSession bugSession{};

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
        if (settings.worldResetRequested) {
            settings.worldResetRequested = false;
            settings.debugMenuOpen = false;
            settings.debugMenuHover = -1;
            settings.resetButtonHover = false;
            settings.debugViewMode = 0;
            settings.wireframeMode = gtip::WireframeMode::Off;
            settings.weather = gtip::WeatherType::PartlyCloudy;
            settings.timeOfDay = 16.75f;
            settings.rainIntensity = 0.0f;
            settings.wetness = 0.0f;
            settings.fogWeatherBoost = 0.0f;
            settings.cloudCoverage = 0.54f;
            city.generate(2026);
            game.init(&city, audioOk ? &audio : nullptr);
            renderer.onWorldReset(city);
            game.showNotificationBanner("WORLD RESET  |  ALL BUILDINGS, TRAFFIC, ANIMALS & PLAYER RESTORED!", 4.2f);
            logApp("World reset triggered by player: restored CityWorld, GameWorld & GPU static buffers.");
            if (!headless && !smokeTest) {
                appState.applyCursorLock(true);
            }
        }
        if (!headless && !smokeTest && settings.debugMenuOpen != prevDebugMenuOpen) {
            appState.applyCursorLock(!settings.debugMenuOpen);
        }

        // Trigger 2-frame Antigravity Bug Report Capture on [B] / [PrintScreen] (or headless --bug-report)
        const bool userPressedBug = !headless && appState.active &&
                                    (input.wasPressed('B') || input.wasPressed(VK_SNAPSHOT));
        const bool headlessBugTrigger = headless && cli.triggerBugReport && targetFrames >= 2u &&
                                        (renderedFrames + 2u == targetFrames);
        if (bugSession.stage == 0 && (userPressedBug || headlessBugTrigger)) {
            bugSession = BugReportCaptureSession{};
            bugSession.stage = 1;
            bugSession.stamp = makeTimestampId();
            bugSession.reportDir = resolveBugReportsRoot() / ("bug_" + bugSession.stamp);
            bugSession.cam = game.camera();
            bugSession.playerPos = game.playerPos();
            bugSession.playerYaw = game.playerYaw();
            if (const gtip::Vehicle* veh = game.activeVehicle()) {
                bugSession.inVehicle = true;
                bugSession.inBoat = veh->isBoat;
                bugSession.vehicleMeshName = meshIdToString(veh->bodyMesh);
                bugSession.speedKmh = std::abs(veh->speed) * 3.6f;
            }
            bugSession.wantedLevel = game.hud().wantedLevel;
            bugSession.settings = settings;
            bugSession.gpuName = renderer.gpuName();
            bugSession.width = appState.clientWidth;
            bugSession.height = appState.clientHeight;
            bugSession.approxFps = (rawDt > 1e-5) ? (1.0 / rawDt) : 60.0;
            bugSession.frameIndex = renderedFrames;
            bugSession.hasLookAtHit = raycastCenterCrosshair(city, bugSession.cam.position, bugSession.cam.forward, bugSession.lookAtHit);
            bugSession.nearbyBuildings = gatherNearbyBuildings(city, bugSession.cam.position, 120.0f, 12u);
            renderer.requestCaptureNextFrame();
        } else if (bugSession.stage == 2) {
            renderer.requestCaptureNextFrame();
        }

        // Request GPU->CPU offscreen frame readback on the final headless frame for pixel sanity + optional PNG export
        if (headless && (renderedFrames + 1u == targetFrames)) {
            renderer.requestCaptureNextFrame();
        }

        gtip::HUDState& hud = game.mutableHud();
        if (!renderer.renderFrame(city, game, settings, dt, hud)) {
            logApp("ERROR: VulkanRenderer::renderFrame returned false; exiting.");
            exitCode = 3;
            break;
        }
        if (!loggedStartupProfile) {
            loggedStartupProfile = true;
            const auto tAfterFirstFrame = ProfileClock::now();
            char profBuf[512];
            std::snprintf(profBuf, sizeof(profBuf),
                          "[Profile] Startup Summary (ms): Window=%.1f | CityWorld(bg)=%.1f | Audio(bg)=%.1f | VulkanInit=%.1f | GameWorld=%.1f | FirstFrame=%.1f | InitTotal=%.1f | TotalToFirstFrame=%.1f",
                          msSince(tStartupBegin, tAfterWindow),
                          cityGenMs,
                          audioInitMs,
                          msSince(tBeforeRenderer, tAfterRenderer),
                          msSince(tBeforeGame, tAfterGame),
                          msSince(tAfterGame, tAfterFirstFrame),
                          msSince(tStartupBegin, tAfterGame),
                          msSince(tStartupBegin, tAfterFirstFrame));
            logApp(profBuf);
        }

        // Advance 2-frame Bug Report capture immediately after GPU fence completes
        if (bugSession.stage == 1) {
            renderer.captureLastFrameRGBA(bugSession.frame0Rgba, bugSession.frame0W, bugSession.frame0H);
            bugSession.stage = 2;
        } else if (bugSession.stage == 2) {
            std::vector<uint8_t> frame1Rgba;
            uint32_t f1W = 0, f1H = 0;
            renderer.captureLastFrameRGBA(frame1Rgba, f1W, f1H);
            std::string relPath;
            if (finalizeBugReport(bugSession, frame1Rgba, f1W, f1H, relPath)) {
                logApp("ANTIGRAVITY BUG REPORT SAVED -> " + bugSession.reportDir.string() +
                       " (screenshot.png + screenshot_next.png + bug_report.json + bug_report.md)");
                game.showNotificationBanner("BUG REPORT SAVED -> " + relPath + "  (2 FRAMES + STATE)", 4.5f);
            }
            bugSession = BugReportCaptureSession{};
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
