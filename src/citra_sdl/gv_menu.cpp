// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar).
// Game Vault (Xbox): the pause menu (Menu + View), drawn with Dear ImGui over the game picture.

#include <algorithm>
#include <chrono>
#include <vector>
#include <glad/glad.h>
#include <SDL.h>
#include <windows.h>
#include "citra_sdl/gv_menu.h"
#include "citra_sdl/gv_xbox.h"
#include "common/settings.h"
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

Page g_page = Page::Pause;
Page g_home = Page::Pause; // where Back in Settings goes
int g_step = 1;
std::string g_textures_folder, g_old_day, g_current_day;

struct Item {
    const char* label;
    Choice choice;
    std::string value;
    const char* about;
};

bool HasValue(Choice c) {
    return c == Choice::SwapScreens || c == Choice::Layout || c == Choice::Resolution || c == Choice::Filter ||
           c == Choice::Textures;
}

std::vector<Item> Items() {
    const auto& v = Settings::values;
    switch (g_page) {
    case Page::Settings: {
        static const char* const kFilters[] = {"Off", "Anime4K", "Bicubic", "ScaleForce", "xBRZ", "MMPX"};
        const u32 scale = v.resolution_factor.GetValue();
        const u32 filter = static_cast<u32>(v.texture_filter.GetValue());
        return {{"Resolution", Choice::Resolution, scale == 0 ? "Auto" : std::to_string(scale) + "x",
                 "Higher is sharper. If a game slows down, pick a lower one."},
                {"Texture Filter", Choice::Filter, filter < 6 ? kFilters[filter] : "",
                 "Smooths the pictures drawn on characters and places."},
                {"Custom Textures", Choice::Textures, v.custom_textures.GetValue() ? "On" : "Off",
                 g_textures_folder.empty() ? "Uses the texture packs you added for a game."
                                           : g_textures_folder.c_str()},
                {"Back", Choice::Back, "", ""}};
    }
    case Page::Start:
        return {{"Open Game Vault", Choice::OpenGameVault, "", "Your 3DS games start from Game Vault."},
                {"Settings", Choice::Settings, "", "Resolution, texture filter and custom textures."}};
    case Page::Saves:
        return {{"Older Save", Choice::OldSave, g_old_day, "From before Azahar was updated."},
                {"Current Save", Choice::CurrentSave, g_current_day, "The one you have been using lately."}};
    default: {
        static const char* const kLayouts[] = {"Default",  "Single Screen", "Large Screen", "Side by Side",
                                               "Separate", "Hybrid",        "Custom"};
        const u32 layout = static_cast<u32>(v.layout_option.GetValue());
        return {{"Resume", Choice::Resume, "", ""},
                {"Quick Save", Choice::QuickSave, "", ""},
                {"Quick Load", Choice::QuickLoad, "", ""},
                {"Swap Screens", Choice::SwapScreens, v.swap_screen.GetValue() ? "On" : "Off", ""},
                {"Screen Layout", Choice::Layout, layout < 7 ? kLayouts[layout] : "", ""},
                {"Settings", Choice::Settings, "", ""},
                {"Quit to Game Vault", Choice::Quit, "", ""}};
    }
    }
}

void Show(Page page, int selected = 0) {
    g_page = page;
    g_selected = selected;
}

constexpr int kSettingsRow = 5; // Settings in the pause menu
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
static int g_taken_step = 1;
Choice TakeChoice(int& step) {
    const Choice c = g_taken;
    step = g_taken_step;
    g_taken = Choice::None;
    return c;
}

void Open(Page page) {
    g_home = page;
    Show(page);
    g_open = true;
    g_taken = g_pending = Choice::None;
}

void Close() {
    g_open = false;
    g_home = Page::Pause;
    g_taken = g_pending = Choice::None;
}

void SetTexturesFolder(const std::string& folder) {
    g_textures_folder = folder;
}

void SetSaveDays(const std::string& old_day, const std::string& current_day) {
    g_old_day = old_day;
    g_current_day = current_day;
}

void Notice(const std::string& text) {
    g_notice = text;
    g_notice_until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
}

void Input(u32 held) {
    const u32 pressed = held & ~g_prev;
    g_prev = held;
    const u32 menu_combo = Bit(SDL_CONTROLLER_BUTTON_START) | Bit(SDL_CONTROLLER_BUTTON_BACK);
    if (g_home == Page::Pause && (held & menu_combo) == menu_combo && (pressed & menu_combo)) {
        g_open = !g_open;
        Show(Page::Pause);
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
    const auto items = Items();
    const int count = static_cast<int>(items.size());
    g_selected = std::clamp(g_selected, 0, count - 1);
    g_selected = (g_selected + move + count) % count;
    const Choice chosen = items[g_selected].choice;
    const bool left = pressed & Bit(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    if ((pressed & Bit(SDL_CONTROLLER_BUTTON_A)) ||
        (HasValue(chosen) && (left || (pressed & Bit(SDL_CONTROLLER_BUTTON_DPAD_RIGHT))))) {
        g_step = left ? -1 : 1;
        if (chosen == Choice::Settings) {
            Show(Page::Settings);
        } else if (chosen == Choice::Back) {
            Show(g_home, g_home == Page::Start ? 1 : kSettingsRow);
        } else {
            g_pending = chosen;
        }
    } else if (pressed & Bit(SDL_CONTROLLER_BUTTON_B)) {
        if (g_page == Page::Settings) {
            Show(g_home, g_home == Page::Start ? 1 : kSettingsRow);
        } else if (g_page == Page::Pause) {
            g_pending = Choice::Resume;
        }
    }
}

void Draw(int width, int height) {
    if (!g_ready || !g_open) {
        return;
    }
    const auto items = Items();
    const int count = static_cast<int>(items.size());
    g_selected = std::clamp(g_selected, 0, count - 1);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DeltaTime = 1.0f / 60.0f;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    // the game dimmed behind the panel
    ImGui::GetBackgroundDrawList()->AddRectFilled(
        ImVec2(0, 0), io.DisplaySize, g_home == Page::Pause ? IM_COL32(0, 0, 0, 150) : IM_COL32(8, 11, 17, 255));
    const float panel_w = 860.0f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(panel_w, 0));
    ImGui::Begin("##gvmenu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    ImGui::TextUnformatted(g_page == Page::Settings ? "Settings"
                           : g_page == Page::Start  ? "Azahar"
                           : g_page == Page::Saves  ? "Choose a Save"
                                                    : "Paused");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool notice = !g_notice.empty() && std::chrono::steady_clock::now() < g_notice_until;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::SetWindowFontScale(0.6f);
    ImGui::TextUnformatted(notice                  ? g_notice.c_str()
                           : g_page == Page::Saves ? "This game has two saves. The other one is kept on the console."
                                                   : "Nintendo 3DS");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 6));
    const float row_h = ImGui::GetTextLineHeight() + 26.0f;
    for (int i = 0; i < count; i++) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        if (i == g_selected) {
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + row_h), IM_COL32(16, 124, 16, 255), 12.0f); // Xbox green
        }
        dl->AddText(ImVec2(p.x + 26, p.y + 13), IM_COL32(240, 244, 250, 255), items[i].label);
        std::string value = items[i].value;
        if (i == g_selected && HasValue(items[i].choice)) {
            value = "<  " + value + "  >";
        }
        if (!value.empty()) {
            const ImVec2 size = ImGui::CalcTextSize(value.c_str());
            dl->AddText(ImVec2(p.x + w - 26 - size.x, p.y + 13), IM_COL32(200, 210, 225, 255), value.c_str());
        }
        ImGui::Dummy(ImVec2(w, row_h));
    }
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::SetWindowFontScale(0.6f);
    if (g_page != Page::Pause) {
        ImGui::TextUnformatted(items[g_selected].about); // always one line, so the panel keeps its size
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::SetWindowFontScale(0.55f);
    ImGui::TextUnformatted(g_page == Page::Settings ? "Left / Right  Change      B  Back"
                           : g_home != Page::Pause  ? "A  Select"
                                                    : "A  Select      B  Back      Menu + View  Close");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::End();
    ImGui::Render();
    glViewport(0, 0, width, height);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    const Choice c = g_pending;
    g_pending = Choice::None;
    if (c != Choice::None) {
        if (g_home == Page::Pause && !HasValue(c)) {
            g_open = false; // the game runs again (a save or load happens as it resumes)
        }
        g_taken = c;
        g_taken_step = g_step;
    }
}

void DrawLoading(int width, int height, float done, const char* title, const char* text, bool can_skip) {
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
    ImGui::TextUnformatted(title);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::SetWindowFontScale(0.6f);
    ImGui::TextUnformatted(text);
    ImGui::Dummy(ImVec2(0, 8));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = 18.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (done >= 0) {
        done = std::min(done, 1.0f);
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(40, 48, 62, 255), h / 2);
    }
    if (w * done > h) {
        dl->AddRectFilled(p, ImVec2(p.x + w * done, p.y + h), IM_COL32(16, 124, 16, 255), h / 2); // Xbox green
    }
    ImGui::Dummy(ImVec2(w, h + 8));
    ImGui::TextUnformatted(can_skip ? "B  Skip" : "");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::End();
    ImGui::Render();
    glViewport(0, 0, width, height);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

} // namespace gv::menu
