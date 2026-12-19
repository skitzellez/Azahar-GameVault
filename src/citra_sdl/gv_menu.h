// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar).
// Game Vault (Xbox): the pause menu (Menu + View), drawn with Dear ImGui over the game picture.
#pragma once
#include <string>
#include "common/common_types.h"

namespace gv::menu {

enum class Choice {
    None, Resume, QuickSave, QuickLoad, SwapScreens, Layout, Settings, Quit, // the pause menu
    Resolution, Filter, Textures, Back,                                     // Settings
    OpenGameVault,                                                          // the start screen
    OldSave, CurrentSave,                                                   // which save to play with
};
enum class Page { Pause, Settings, Start, Saves };

/// Once, with the window's OpenGL context current
bool Init();
/// Controller buttons held now (bit = SDL_GameControllerButton): opens / closes the menu, moves the highlight
void Input(u32 held);
bool IsOpen();
/// Opens a page with no game running (the start screen, or which save to use); Close ends it
void Open(Page page);
void Close();
/// The choice made in the last Draw, once; `step` is -1 or +1 for a row with a value (left / right or A)
Choice TakeChoice(int& step);
/// Shown in Settings under Custom Textures
void SetTexturesFolder(const std::string& folder);
/// Shown on the which-save page
void SetSaveDays(const std::string& old_day, const std::string& current_day);
/// Draws the menu over the picture, or over a plain background (window's context current, before the swap)
void Draw(int width, int height);
/// A title, a line and a bar (0 to 1; below 0 = no bar) over a plain background (window's context current)
void DrawLoading(int width, int height, float done, const char* title, const char* text, bool can_skip);
/// A short line under the menu's title, e.g. "Saved"
void Notice(const std::string& text);

} // namespace gv::menu
