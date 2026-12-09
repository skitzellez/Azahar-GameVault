/*
    Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
    GPLv2 or any later version, like Azahar.

    A launcher in the package may start Azahar from this module (AzaharTopMain, beside the SDL WinMain) and pass
    this table (the start is sdl_main_winrt.cpp's, SDL's WinRT bootstrap). Also: how the last run ended
    (LocalState\run_state.txt: running, closed, suspended or crashed).
*/
#include <windows.h>
#include <SDL.h>
#include <SDL_main.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

struct AzaharBaseApi
{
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
static const AzaharBaseApi* g_gvBase = nullptr;

void GvRunState(const char* state)
{
    if (!g_gvBase || !g_gvBase->local_folder)
        return;
    const std::wstring path = std::wstring(g_gvBase->local_folder) + L"\\run_state.txt";
    const HANDLE f = CreateFile2(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(f, state, (DWORD)strlen(state), &written, nullptr);
    FlushFileBuffers(f);
    CloseHandle(f);
}

extern "C" __declspec(dllexport) int AzaharTopMain(const AzaharBaseApi* api)
{
    g_gvBase = api;
    if (api->version >= 2 && api->set_crash_filter)
        api->set_crash_filter([](void*) -> long {
            GvRunState("crashed");
            return EXCEPTION_CONTINUE_SEARCH;
        });
    GvRunState("running");
    // (not atexit: a module loaded by the launcher never runs its own atexit list)
    if (api->version >= 2 && api->mark_good)
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(45));
            g_gvBase->mark_good();
        }).detach();
    const int ret = SDL_WinRTRunApp(SDL_main, nullptr);
    GvRunState("closed");
    return ret;
}
