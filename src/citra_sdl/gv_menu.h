// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar).
// Game Vault (Xbox): the pause menu (Menu + View), drawn with Dear ImGui over the game picture.
#pragma once
#include <string>
#include "common/common_types.h"

namespace gv::menu {

enum class Choice { None, Resume, QuickSave, QuickLoad, SwapScreens, Layout, Quit };

/// Once, with the window's OpenGL context current
bool Init();
/// Controller buttons held now (bit = SDL_GameControllerButton): opens / closes the menu, moves the highlight
void Input(u32 held);
bool IsOpen();
/// The choice made in the last Draw, once
Choice TakeChoice();
/// Draws the menu over the picture (window's context current, before the swap); the choice made, if any
Choice Draw(int width, int height, const std::string& layout_name, bool swapped);
/// "Preparing Game" with a bar (0 to 1), over a plain background (window's context current, before the swap)
void DrawLoading(int width, int height, float done);
/// A short line under the menu's title, e.g. "Saved"
void Notice(const std::string& text);

} // namespace gv::menu
