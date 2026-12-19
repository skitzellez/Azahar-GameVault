// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar).
// Game Vault (Xbox): the pause menu (Menu + View), drawn with Dear ImGui over the game picture.

#include <chrono>
#include <glad/glad.h>
#include <SDL.h>
#include <windows.h>
#include "citra_sdl/gv_menu.h"
#include "citra_sdl/gv_xbox.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"

namespace gv::menu {

namespace {
bool g_ready = false;
bool g_open = false;
int g_selected = 0;
u32 g_prev = 0;
Choice g_pending = Choice::None;
std::string g_notice;
std::chrono::steady_clock::time_point g_notice_until{};
std::chrono::steady_clock::time_point g_repeat_at{};

constexpr u32 Bit(int b) {
    return 1u << b;
}

struct Item {
    const char* label;
    Choice choice;
};
constexpr Item kItems[] = {
    {"Resume", Choice::Resume},          {"Quick Save", Choice::QuickSave},
    {"Quick Load", Choice::QuickLoad},   {"Swap Screens", Choice::SwapScreens},
    {"Screen Layout", Choice::Layout},   {"Quit to Game Vault", Choice::Quit},
};
constexpr int kCount = static_cast<int>(sizeof(kItems) / sizeof(kItems[0]));
} // namespace

bool Init() {
    if (g_ready) {
        return true;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // the font next to the app (Assets\LiberationSans-Regular.ttf); ImGui's own small font if it is missing
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string font = exe;
    font = font.substr(0, font.find_last_of('\\') + 1) + "Assets\\LiberationSans-Regular.ttf";
    if (!io.Fonts->AddFontFromFileTTF(font.c_str(), 40.0f)) {
        io.Fonts->AddFontDefault();
        gv::Log("menu: font not found, ImGui's own");
    }
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 18.0f;
    st.FrameRounding = 12.0f;
    st.WindowPadding = ImVec2(40, 34);
    st.ItemSpacing = ImVec2(0, 14);
    st.WindowBorderSize = 0;
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.08f, 0.12f, 0.94f);
    st.Colors[ImGuiCol_Text] = ImVec4(0.93f, 0.95f, 0.98f, 1.0f);
    st.Colors[ImGuiCol_TextDisabled] = ImVec4(0.55f, 0.60f, 0.68f, 1.0f);
    g_ready = ImGui_ImplOpenGL3_Init("#version 330 core");
    gv::Log(std::string("menu: ") + (g_ready ? "ready" : "OpenGL setup failed"));
    return g_ready;
}

bool IsOpen() {
    return g_open;
}

static Choice g_taken = Choice::None;
Choice TakeChoice() {
    const Choice c = g_taken;
    g_taken = Choice::None;
    return c;
}

void Notice(const std::string& text) {
    g_notice = text;
    g_notice_until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
}

void Input(u32 held) {
    const u32 pressed = held & ~g_prev;
    g_prev = held;
    const u32 menu_combo = Bit(SDL_CONTROLLER_BUTTON_START) | Bit(SDL_CONTROLLER_BUTTON_BACK);
    if ((held & menu_combo) == menu_combo && (pressed & menu_combo)) {
        g_open = !g_open;
        g_selected = 0;
        gv::Log(g_open ? "menu: opened" : "menu: closed");
        return;
    }
    if (!g_open) {
        return;
    }
    // up / down (D-pad or left stick as buttons from the frontend), held: repeats every 180 ms
    const auto now = std::chrono::steady_clock::now();
    const u32 up = Bit(SDL_CONTROLLER_BUTTON_DPAD_UP), down = Bit(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    int move = 0;
    if (pressed & up) {
        move = -1, g_repeat_at = now + std::chrono::milliseconds(400);
    } else if (pressed & down) {
        move = 1, g_repeat_at = now + std::chrono::milliseconds(400);
    } else if ((held & (up | down)) && now >= g_repeat_at) {
        move = (held & up) ? -1 : 1, g_repeat_at = now + std::chrono::milliseconds(180);
    }
    g_selected = (g_selected + move + kCount) % kCount;
    if (pressed & Bit(SDL_CONTROLLER_BUTTON_A)) {
        g_pending = kItems[g_selected].choice;
    } else if (pressed & Bit(SDL_CONTROLLER_BUTTON_B)) {
        g_pending = Choice::Resume;
    }
}

Choice Draw(int width, int height, const std::string& layout_name, bool swapped) {
    if (!g_ready || !g_open) {
        return Choice::None;
    }
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DeltaTime = 1.0f / 60.0f;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    // the game dimmed behind the panel
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 150));
    const float panel_w = 760.0f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(panel_w, 0));
    ImGui::Begin("##gvmenu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    ImGui::TextUnformatted("Paused");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool notice = !g_notice.empty() && std::chrono::steady_clock::now() < g_notice_until;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::SetWindowFontScale(0.6f);
    ImGui::TextUnformatted(notice ? g_notice.c_str() : "Nintendo 3DS");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 6));
    const float row_h = ImGui::GetTextLineHeight() + 26.0f;
    for (int i = 0; i < kCount; i++) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        if (i == g_selected) {
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + row_h), IM_COL32(16, 124, 16, 255), 12.0f); // Xbox green
        }
        dl->AddText(ImVec2(p.x + 26, p.y + 13), IM_COL32(240, 244, 250, 255), kItems[i].label);
        std::string value;
        if (kItems[i].choice == Choice::Layout) {
            value = layout_name;
        } else if (kItems[i].choice == Choice::SwapScreens) {
            value = swapped ? "On" : "Off";
        }
        if (!value.empty()) {
            const ImVec2 size = ImGui::CalcTextSize(value.c_str());
            dl->AddText(ImVec2(p.x + w - 26 - size.x, p.y + 13), IM_COL32(200, 210, 225, 255), value.c_str());
        }
        ImGui::Dummy(ImVec2(w, row_h));
    }
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::SetWindowFontScale(0.55f);
    ImGui::TextUnformatted("A  Select      B  Back      Menu + View  Close");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::End();
    ImGui::Render();
    glViewport(0, 0, width, height);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    const Choice c = g_pending;
    g_pending = Choice::None;
    if (c != Choice::None && c != Choice::SwapScreens && c != Choice::Layout) {
        g_open = false; // the game runs again (a save or load happens as it resumes)
    }
    if (c != Choice::None) {
        g_taken = c;
    }
    return c;
}

void DrawLoading(int width, int height, float done) {
    if (!g_ready) {
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DeltaTime = 1.0f / 60.0f;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 11, 17, 255));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(900.0f, 0));
    ImGui::Begin("##gvloading", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    ImGui::TextUnformatted("Preparing Game");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::SetWindowFontScale(0.6f);
    ImGui::TextUnformatted("Getting the graphics ready so the game pauses less while you play.");
    ImGui::Dummy(ImVec2(0, 8));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = 18.0f;
    done = done < 0 ? 0 : done > 1 ? 1 : done;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(40, 48, 62, 255), h / 2);
    if (w * done > h) {
        dl->AddRectFilled(p, ImVec2(p.x + w * done, p.y + h), IM_COL32(16, 124, 16, 255), h / 2); // Xbox green
    }
    ImGui::Dummy(ImVec2(w, h + 8));
    ImGui::TextUnformatted("B  Skip");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::End();
    ImGui::Render();
    glViewport(0, 0, width, height);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

} // namespace gv::menu
