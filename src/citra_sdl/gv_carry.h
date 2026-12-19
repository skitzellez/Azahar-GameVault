// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar).
// Game Vault (Xbox): the player's choices written back to sdl2-config.ini, and what Game Vault · Azahar 2126.x left
// behind (its settings and its 3DS saves, which it kept in folders of its own).
#pragma once
#include <functional>
#include <string>
#include "common/common_types.h"

namespace gv {

/// Writes one setting into sdl2-config.ini (its line is replaced, everything else in the file stays)
bool SaveSetting(const std::string& section, const std::string& key, const std::string& value);

/// Once: the picture and system settings a player chose in 2126.x (config.ini), only where sdl2-config.ini has none.
/// Before sdl2-config.ini is read. True when something was taken over.
bool CarrySettings();

/// Once: 3DS saves, updates and DLC from 2126.x's SD card folder that this version does not have. Nothing here is replaced and
/// nothing there is changed. `progress` is called while files are copied.
void CarrySaves(const std::function<void()>& progress);

/// True when 2126.x and this version both have a save of this game and the player has not chosen yet; their days
bool TwoSaves(u64 title_id, std::string& old_day, std::string& our_day);
/// The player's choice. The save from here goes to save_backup when the older one takes its place
void ChooseSave(u64 title_id, bool old_one, const std::function<void()>& progress);

} // namespace gv
