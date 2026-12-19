// Copyright 2024-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#include <iostream>
#include <cstdio>
#include <chrono>
#include <atomic>
#include <thread>

#include "citra_cli/citra_cli.h"
#include "audio_core/xaudio2_sink.h"
#include "common/logging/backend.h"
#include "common/detached_tasks.h"
#include "common/scope_exit.h"

#if !defined(ENABLE_QT) && !defined(ENABLE_SDL2_FRONTEND)
#error "citra_meta is somehow building with no frontend. This should be impossible!"
#endif

#ifdef ENABLE_QT
#include "citra_qt/citra_qt.h"
#endif
#ifdef ENABLE_ROOM
#include "citra_room/citra_room.h"
#endif
#ifdef ENABLE_SDL2_FRONTEND
#include "citra_sdl/citra_sdl.h"
#include "citra_sdl/gv_xbox.h"
#include "common/file_util.h"
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <cctype>
#include <exception>
#include <cstdlib>
#include <string>

// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Game Vault (Xbox): start-up as an Xbox app. Game Vault starts a game with the link
// gamevault-azahar:?game=<path>[&home=<drive folder>][&launchOnExit=gamevault:...] (cmd= works too).
// Settings, saves and the system files live in LocalState\Azahar.
static std::string GvUrlDecode(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '%' && i + 2 < in.size() && isxdigit((unsigned char)in[i + 1]) &&
            isxdigit((unsigned char)in[i + 2])) {
            out += (char)strtol(in.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += in[i] == '+' ? ' ' : in[i];
        }
    }
    return out;
}

static std::string GvLinkValue(const std::string& link, const char* key) {
    const std::string k = std::string(key) + "=";
    size_t q = link.find("?" + k);
    if (q == std::string::npos) {
        q = link.find("&" + k);
    }
    if (q == std::string::npos) {
        return {};
    }
    q += 1 + k.size();
    const size_t end = link.find('&', q);
    return GvUrlDecode(link.substr(q, end == std::string::npos ? std::string::npos : end - q));
}

// The game in Game Vault's link; also used by the start screen when Game Vault starts a game while the app is open
std::string GvGameFromLink(const std::string& link) {
    std::string game = GvLinkValue(link, "game");
    if (game.empty()) {
        // Game Vault's link: cmd=azahar.exe "<path>" (the same cmd as its other emulators): the path is in quotes
        game = GvLinkValue(link, "cmd");
        const size_t q1 = game.find('"');
        const size_t q2 = q1 == std::string::npos ? std::string::npos : game.find('"', q1 + 1);
        if (q2 != std::string::npos) {
            game = game.substr(q1 + 1, q2 - q1 - 1);
        } else if (game.rfind("azahar.exe ", 0) == 0) {
            game = game.substr(11);
        }
    }
    return game;
}

namespace InputCommon::SDL {
extern std::atomic<u32> g_gv_fake_buttons; // sdl_impl.cpp
}

// Console test hook: LocalState\Azahar\gvtest_press.txt = steps like "wait 3000, A 200, START 200" (button name,
// held for ms). Read and removed every half second, so a test PC can press buttons with no one at the controller.
static void GvPressHook() {
    // the path is found here, on the main thread: asking SDL from another thread while it makes the window made
    // most starts stop in the graphics setup
    static const std::string file = gv::LocalDir() + "gvtest_press.txt";
    std::thread([] {
        static const std::pair<const char*, int> kNames[] = {
            {"A", 0}, {"B", 1}, {"X", 2}, {"Y", 3}, {"BACK", 4}, {"GUIDE", 5}, {"START", 6}, {"LS", 7}, {"RS", 8},
            {"LB", 9}, {"RB", 10}, {"UP", 11}, {"DOWN", 12}, {"LEFT", 13}, {"RIGHT", 14}};
        while (true) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            FILE* f = fopen(file.c_str(), "r");
            if (!f) {
                continue;
            }
            std::string text(4096, 0);
            text.resize(fread(text.data(), 1, text.size(), f));
            fclose(f);
            std::remove(file.c_str());
            gv::Log("test: presses " + text);
            size_t at = 0;
            while (at < text.size()) {
                const size_t end = text.find(',', at);
                const std::string step = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? text.size() : end + 1;
                char name[48] = {};
                int ms = 0;
                if (sscanf(step.c_str(), " %47s %d", name, &ms) != 2) {
                    continue;
                }
                u32 mask = 0; // "wait" holds nothing; "START+BACK" holds both
                for (char* part = strtok(name, "+"); part; part = strtok(nullptr, "+")) {
                    for (const auto& [n, bit] : kNames) {
                        if (_stricmp(n, part) == 0) {
                            mask |= 1u << bit;
                        }
                    }
                }
                InputCommon::SDL::g_gv_fake_buttons = mask;
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                InputCommon::SDL::g_gv_fake_buttons = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }).detach();
}

static void GvRunState(const char* state); // below

static int __cdecl GvXboxMain(int, char**) {
    // SDL audio devices hang in an Xbox app; the Xbox controller needs Windows.Gaming.Input (off unless asked)
    SDL_SetHint("SDL_AUDIO_DRIVER", "dummy");
    SDL_SetHint("SDL_JOYSTICK_WGI", "1");
    // only Windows.Gaming.Input: SDL's XInput fallback re-enters it mid-dispatch (memory corruption at start)
    SDL_SetHint("SDL_XINPUT_ENABLED", "0");
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    const char* uri = nullptr;
    for (int i = 0; i < 300 && (uri = SDL_GetHint("SDL_WINRT_ACTIVATION_URI")) == nullptr; i++) {
        SDL_PumpEvents();
        SDL_Delay(10);
    }
    // an unhandled C++ error on any thread ends the app silently: log it first
    std::set_terminate([] {
        std::string what = "unknown";
        if (auto e = std::current_exception()) {
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& ex) {
                what = ex.what();
            } catch (...) {
            }
        }
        gv::Log("terminate: unhandled error: " + what);
        std::abort();
    });
    const std::string link = uri ? uri : "";
    gv::SetHome(GvLinkValue(link, "home"));
    gv::LogReset();
    gv::Log("Azahar for Game Vault, link: " + link);
    static std::string s_game;
    s_game = GvGameFromLink(link);
    if (s_game.empty()) {
        // test hook: LocalState\Azahar\gvtest_game.txt holds a game path for a start from the tile
        if (FILE* f = fopen((gv::LocalDir() + "gvtest_game.txt").c_str(), "r")) {
            char line[1024] = {};
            if (fgets(line, sizeof(line), f)) {
                s_game = line;
                while (!s_game.empty() && (s_game.back() == 0x0A || s_game.back() == 0x0D)) {
                    s_game.pop_back();
                }
            }
            fclose(f);
        }
    }
    gv::Log("user folder: " + gv::LocalDir());
    gv::Log("game: " + (s_game.empty() ? std::string("(none)") : s_game));
    // the 3DS saves, save states and system files stay where Game Vault · Azahar 2126.x kept them (LocalState\sdmc,
    // nand, states...), so a player's saves carry over; this app's own logs and test files stay in LocalState\Azahar
    std::string user_dir = gv::LocalDir();
    if (user_dir.size() > 7 && user_dir.compare(user_dir.size() - 7, 7, "Azahar\\") == 0) {
        user_dir.resize(user_dir.size() - 7);
    }
    gv::Log("saves folder: " + user_dir);
    AudioCore::g_gv_sound_log = [](const char* line) { gv::Log(line); };
    GvPressHook();
    {
        // the log also goes to Game Vault's shared folder (games\logs\3DS (Azahar).log): Game Vault reads it to say why
        // a game could not start, and its problem reports carry it. ...\Packages\<name>_<publisher>\LocalState\ ->
        // ...\Publishers\<publisher>\games\logs
        const size_t pk = user_dir.find("\\Packages\\");
        const size_t us = pk == std::string::npos ? std::string::npos : user_dir.find('_', pk);
        const size_t end = us == std::string::npos ? std::string::npos : user_dir.find('\\', us);
        if (end != std::string::npos) {
            const std::string logs = user_dir.substr(0, pk) + "\\Publishers\\" + user_dir.substr(us + 1, end - us - 1) +
                                     "\\games\\logs";
            FileUtil::CreateFullPath(logs + "\\");
            Common::Log::SetMirrorFile(logs + "\\3DS (Azahar).log");
            gv::Log("shared log: " + logs);
        }
    }
    FileUtil::SetUserPath(user_dir);
    if (FILE* f = fopen((gv::LocalDir() + "gvtest_nopad.txt").c_str(), "r")) {
        fclose(f);
        _putenv("GV_NOPAD=1"); // TEST: no SDL controller code
        gv::Log("TEST: controller code off");
    }
    if (s_game.empty()) {
        gv::Log("no game: the start screen");
    }
    static char a0[] = "azahar";
    static char a1[] = "-f";
    static char* s_argv[] = {a0, a1, s_game.data(), nullptr};
    const int ret = LaunchSdlFrontend(s_game.empty() ? 2 : 3, s_argv);
    gv::Log("exit code " + std::to_string(ret));
    GvRunState("closed"); // here: the app ends inside SDL after this returns
    return ret;
}
#endif

#ifdef _WIN32
extern "C" {
// tells Nvidia and AMD drivers to use the dedicated GPU by default on laptops with switchable
// graphics
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

#if CITRA_HAS_SSE42
#include "common/x64/cpu_detect.h"
#ifdef _WIN32
#include <windows.h>
#endif

static bool CheckAndReportSSE42() {
    const auto& caps = Common::GetCPUCaps();
    if (!caps.sse4_2) {
        const std::string error_msg =
            "This application requires a CPU with SSE4.2 support or higher.\nTo run on unsupported "
            "systems, recompile the application with the ENABLE_SSE42 option disabled.";
#ifdef _WIN32
        MessageBoxA(nullptr, error_msg.c_str(), "Incompatible CPU", MB_OK | MB_ICONERROR);
#endif
        std::cerr << "Error: " << error_msg << std::endl;
        return false;
    }
    return true;
}
#endif

#ifdef _WIN32
// Game Vault (Xbox) updates Azahar by itself: the launcher in the package (Game Vault's base, AzaharTop.dll beside it
// or a newer signed one Game Vault downloaded) starts Azahar here and passes this table. Also how the last run
// ended (LocalState\run_state.txt: running, closed or crashed), and "works" after 45 s (else the next start goes
// back to the version before).
struct AzaharBaseApi {
    uint32_t size, version;
    void (*log)(const wchar_t* line);
    const char* (*av_version_info)();
    const wchar_t* local_folder;
    uint8_t* top_base;
    uint64_t top_size;
    const wchar_t* top_version;
    const wchar_t* top_from;
    void (*mark_good)();
    void (*set_crash_filter)(long (*filter)(void* exception_pointers));
};
static const AzaharBaseApi* g_gv_base = nullptr;

static void GvRunState(const char* state) {
    if (!g_gv_base || !g_gv_base->local_folder) {
        return;
    }
    const std::wstring path = std::wstring(g_gv_base->local_folder) + L"\\run_state.txt";
    if (FILE* f = _wfopen(path.c_str(), L"wb")) {
        fwrite(state, 1, strlen(state), f);
        fclose(f);
    }
}

extern "C" __declspec(dllexport) int AzaharTopMain(const AzaharBaseApi* api) {
    g_gv_base = api;
    if (api->version >= 2 && api->set_crash_filter) {
        api->set_crash_filter([](void*) -> long {
            GvRunState("crashed");
            return 0; // EXCEPTION_CONTINUE_SEARCH
        });
    }
    GvRunState("running");
    if (api->version >= 2 && api->mark_good) {
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(45));
            g_gv_base->mark_good();
        }).detach();
    }
    const int ret = gv::RunXboxApp(GvXboxMain);
    GvRunState("closed");
    return ret;
}
#endif

int main(int argc, char* argv[]) {
#ifdef ENABLE_SDL2_FRONTEND
    // Game Vault (Xbox): inside an app package our SDL3 runs the WinRT app and calls GvXboxMain
    if (gv::IsXboxApp()) {
        return gv::RunXboxApp(GvXboxMain);
    }
#endif
    Common::DetachedTasks detached_tasks;
    SCOPE_EXIT({ detached_tasks.WaitForAllTasks(); });

#if CITRA_HAS_SSE42
    if (!CheckAndReportSSE42()) {
        return 1;
    }
#endif

    if (CitraCLI::CheckForOptions(CitraCLI::cli_capture_optstring, argc, argv)) {
        return CitraCLI::ParseCommand(argc, argv);
    }

#if ENABLE_ROOM
    bool launch_room = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--room") == 0) {
            launch_room = true;
        }
    }

    if (launch_room) {
        return LaunchRoom(argc, argv, true);
    }
#endif

#if ENABLE_QT
    bool no_gui = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-gui") == 0 || strcmp(argv[i], "-n") == 0) {
            no_gui = true;
        }
    }
    if (!no_gui) {
        return LaunchQtFrontend(argc, argv);
    }
#endif

#if ENABLE_SDL2_FRONTEND
    return LaunchSdlFrontend(argc, argv);
#else
    return -1;
#endif
}
