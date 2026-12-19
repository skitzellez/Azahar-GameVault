// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar).
#include "citra_sdl/gv_carry.h"

#include <algorithm>
#include <sstream>
#include <vector>
#include <INIReader.h>
#include "citra_sdl/gv_xbox.h"
#include "common/common_paths.h"
#include "common/common_types.h"
#include "common/file_util.h"
#include "common/string_util.h"
#ifdef _WIN32
#include <windows.h>
#undef CreateFile
#endif

namespace gv {

namespace {

std::string ConfigFile(const char* name) {
    return FileUtil::GetUserPath(FileUtil::UserPath::ConfigDir) + name;
}

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

// the key's line in its section replaced (or added); false when nothing changed
bool SetLine(std::string& text, const std::string& section, const std::string& key, const std::string& value,
             bool only_if_empty) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
    }
    const std::string wanted = key + " = " + value;
    size_t insert_at = std::string::npos;
    bool inside = false, done = false;
    for (size_t i = 0; i < lines.size() && !done; i++) {
        const std::string t = Trim(lines[i]);
        if (!t.empty() && t[0] == '[') {
            inside = t == "[" + section + "]";
            if (inside) {
                insert_at = i + 1;
            }
            continue;
        }
        const size_t eq = t.find('=');
        if (!inside || t.empty() || t[0] == '#' || t[0] == ';' || eq == std::string::npos ||
            Trim(t.substr(0, eq)) != key) {
            continue;
        }
        if (only_if_empty && !Trim(t.substr(eq + 1)).empty()) {
            return false;
        }
        lines[i] = wanted;
        done = true;
    }
    if (!done) {
        if (insert_at == std::string::npos) {
            lines.push_back("[" + section + "]");
            insert_at = lines.size();
        }
        lines.insert(lines.begin() + insert_at, wanted);
    }
    text.clear();
    for (const auto& line : lines) {
        text += line + "\n";
    }
    return true;
}

// written beside the file first, so a console switched off meanwhile never leaves half a settings file
bool WriteSafely(const std::string& path, const std::string& text) {
    const std::string fresh = path + ".new";
    if (FileUtil::WriteStringToFile(false, fresh, text) != text.size()) {
        return false;
    }
    FileUtil::Delete(path);
    return FileUtil::Rename(fresh, path);
}

std::string EndSlash(std::string path) {
    if (!path.empty() && path.back() != '\\' && path.back() != '/') {
        path += DIR_SEP;
    }
    return path;
}

// 2126.x's own folder for `key` ([Paths] in its config.ini), when it is a full path to an existing folder
std::string OldFolder(const char* key) {
    const std::string file = ConfigFile("config.ini");
    if (!FileUtil::Exists(file)) {
        return {};
    }
    const INIReader old(file);
    const std::string path = old.Get("Paths", key, "");
    if (path.size() < 4 || path[1] != ':' || !FileUtil::IsDirectory(path)) {
        return {};
    }
    return EndSlash(path);
}

void MarkChosen(const std::string& title, const char* what) {
    FileUtil::WriteStringToFile(false, LocalDir() + "save_chosen_" + title + ".txt", what);
}

std::vector<std::string> Folders(const std::string& dir) {
    std::vector<std::string> out;
    if (!FileUtil::IsDirectory(dir)) {
        return out;
    }
    FileUtil::ForeachDirectoryEntry(nullptr, dir, [&](u64*, const std::string& parent, const std::string& name) {
        if (name != "." && name != ".." && FileUtil::IsDirectory(EndSlash(parent) + name)) {
            out.push_back(name);
        }
        return true;
    });
    return out;
}

bool CopyTree(const std::string& from, const std::string& to, const std::function<void()>& progress, u64& bytes) {
    if (!FileUtil::CreateFullPath(EndSlash(to))) {
        return false;
    }
    return FileUtil::ForeachDirectoryEntry(
        nullptr, from, [&](u64*, const std::string&, const std::string& name) {
            if (name == "." || name == "..") {
                return true;
            }
            const std::string a = EndSlash(from) + name, b = EndSlash(to) + name;
            if (FileUtil::IsDirectory(a)) {
                return CopyTree(a, b, progress, bytes);
            }
            progress();
            const u64 size = FileUtil::GetSize(a);
            // an empty file is made, not copied
            const bool ok = size == 0 ? FileUtil::CreateEmptyFile(b) : FileUtil::Copy(a, b) && FileUtil::GetSize(b) == size;
            bytes += size;
            return ok;
        });
}

// `to` appears only when the whole folder was copied
bool Bring(const std::string& from, const std::string& to, const std::function<void()>& progress) {
    if (!FileUtil::IsDirectory(from) || FileUtil::Exists(to)) {
        return false;
    }
    const std::string part = to + ".gvcopy";
    if (FileUtil::Exists(part)) {
        FileUtil::DeleteDirRecursively(part);
    }
    u64 bytes = 0;
    if (!CopyTree(from, part, progress, bytes) || !FileUtil::Rename(part, to)) {
        FileUtil::DeleteDirRecursively(part);
        Log("saves: could NOT bring over " + from);
        return false;
    }
    Log("saves: brought over " + from + " (" + std::to_string(bytes / 1024) + " KB)");
    return true;
}

const std::string kCard = "Nintendo 3DS" DIR_SEP "00000000000000000000000000000000" DIR_SEP
                          "00000000000000000000000000000000" DIR_SEP;

// the newest change of a real save file in there (not Azahar's own .metadata), as a FILETIME; 0 = no save in there
u64 NewestSave(const std::string& dir) {
    u64 newest = 0;
#ifdef _WIN32
    if (!FileUtil::IsDirectory(dir)) {
        return 0;
    }
    FileUtil::ForeachDirectoryEntry(nullptr, dir, [&](u64*, const std::string&, const std::string& name) {
        const std::string path = EndSlash(dir) + name;
        if (FileUtil::IsDirectory(path)) {
            newest = std::max(newest, NewestSave(path));
        } else if (!name.ends_with("metadata")) {
            WIN32_FILE_ATTRIBUTE_DATA info{};
            if (GetFileAttributesExW(Common::UTF8ToUTF16W(path).c_str(), GetFileExInfoStandard, &info)) {
                newest = std::max(newest, (static_cast<u64>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                                              info.ftLastWriteTime.dwLowDateTime);
            }
        }
        return true;
    });
#endif
    return newest;
}

std::string Day(u64 filetime) {
#ifdef _WIN32
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const FILETIME ft{static_cast<DWORD>(filetime), static_cast<DWORD>(filetime >> 32)};
    SYSTEMTIME utc{}, local{};
    if (FileTimeToSystemTime(&ft, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        char text[40];
        snprintf(text, sizeof(text), "%d %s %d, %02d:%02d", local.wDay, kMonths[local.wMonth - 1], local.wYear,
                 local.wHour, local.wMinute);
        return text;
    }
#endif
    return {};
}

// 2126.x's folder in place of ours; ours is moved to save_backup first and comes back if the copy fails
bool Replace(const std::string& from, const std::string& ours, const std::string& label,
             const std::function<void()>& progress) {
    const std::string keep_dir = LocalDir() + "save_backup\\";
    FileUtil::CreateFullPath(keep_dir);
    std::string keep;
    for (int i = 1; i < 1000 && (keep.empty() || FileUtil::Exists(keep)); i++) {
        keep = keep_dir + label + " " + std::to_string(i);
    }
    const bool had = FileUtil::Exists(ours);
    if (had && !FileUtil::Rename(ours, keep)) {
        Log("saves: could NOT set aside " + ours);
        return false;
    }
    if (Bring(from, ours, progress)) {
        if (had) {
            Log("saves: the one from here is kept in " + keep);
        }
        return true;
    }
    if (had) {
        FileUtil::Rename(keep, ours);
    }
    return false;
}

std::string TitlePath(u64 id) {
    char text[40];
    snprintf(text, sizeof(text), "title" DIR_SEP "%08x" DIR_SEP "%08x" DIR_SEP, static_cast<u32>(id >> 32),
             static_cast<u32>(id));
    return kCard + text;
}

std::string TitleName(u64 id) {
    char text[20];
    snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(id));
    return text;
}

} // namespace

bool SaveSetting(const std::string& section, const std::string& key, const std::string& value) {
    const std::string file = ConfigFile("sdl2-config.ini");
    std::string text;
    FileUtil::ReadFileToString(false, file, text);
    const bool ok = SetLine(text, section, key, value, false) && WriteSafely(file, text);
    Log("settings: " + key + " = " + value + (ok ? "" : " (NOT saved)"));
    return ok;
}

bool CarrySettings() {
    const std::string done = LocalDir() + "settings_carried.txt";
    if (FileUtil::Exists(done) || !FileUtil::Exists(ConfigFile("config.ini"))) {
        return false;
    }
    const std::string file = ConfigFile("sdl2-config.ini");
    std::string text;
    if (!FileUtil::Exists(file) || FileUtil::ReadFileToString(false, file, text) == 0) {
        return false; // made from the defaults first; the caller asks again
    }
    static const std::pair<const char*, const char*> kKeys[] = {
        {"Renderer", "resolution_factor"}, {"Renderer", "texture_filter"},       {"Renderer", "texture_sampling"},
        {"Renderer", "filter_mode"},       {"Layout", "layout_option"},          {"Layout", "swap_screen"},
        {"Layout", "large_screen_proportion"}, {"Utility", "custom_textures"},   {"Utility", "async_custom_loading"},
        {"Audio", "volume"},               {"System", "region_value"},           {"System", "is_new_3ds"}};
    const INIReader old(ConfigFile("config.ini"));
    int taken = 0;
    for (const auto& [section, key] : kKeys) {
        const std::string value = Trim(old.Get(section, key, ""));
        if (std::string(key) == "resolution_factor" && value == "1") {
            continue; // 2126.x's default, not a choice
        }
        taken += !value.empty() && SetLine(text, section, key, value, true);
    }
    if (taken && !WriteSafely(file, text)) {
        Log("settings: 2126.x's could NOT be taken over");
        return false;
    }
    FileUtil::WriteStringToFile(false, done, "done\n");
    Log("settings: " + std::to_string(taken) + " taken over from 2126.x");
    return taken != 0;
}

void CarrySaves(const std::function<void()>& progress) {
    // texture packs stay where the player put them
    const std::string load = OldFolder("load");
    const std::string our_load = FileUtil::GetUserPath(FileUtil::UserPath::LoadDir);
    if (!load.empty() && Folders(our_load + "textures").empty() && !Folders(load + "textures").empty()) {
        FileUtil::UpdateUserPath(FileUtil::UserPath::LoadDir, load);
        Log("textures: from " + load);
    }

    const std::string done = LocalDir() + "saves_carried.txt";
    const std::string sdmc = OldFolder("sdmc");
    const std::string ours = FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir);
    if (sdmc.empty() || FileUtil::Exists(done)) {
        return;
    }
    int brought = 0, kept = 0, failed = 0;
    const auto bring = [&](const std::string& path) {
        if (FileUtil::Exists(ours + path)) {
            kept++;
        } else if (Bring(sdmc + path, ours + path, progress)) {
            brought++;
            return true;
        } else {
            failed++;
        }
        return false;
    };
    // title\<high>\<low>\data = a game's save, \content = an installed update, DLC or game
    for (const auto& high : Folders(sdmc + kCard + "title")) {
        for (const auto& low : Folders(sdmc + kCard + "title" DIR_SEP + high)) {
            const std::string title = kCard + "title" DIR_SEP + high + DIR_SEP + low + DIR_SEP;
            FileUtil::CreateFullPath(ours + title);
            if (FileUtil::IsDirectory(sdmc + title + "content")) {
                bring(title + "content");
            }
            if (NewestSave(sdmc + title + "data") == 0) {
                continue;
            }
            if (FileUtil::Exists(ours + title + "data") && NewestSave(ours + title + "data") == 0) {
                // the game was started here but never saved
                if (Replace(sdmc + title + "data", ours + title + "data", high + low, progress)) {
                    brought++;
                    MarkChosen(Common::ToUpper(high + low), "brought over\n");
                } else {
                    failed++;
                }
            } else if (bring(title + "data")) {
                MarkChosen(Common::ToUpper(high + low), "brought over\n");
            }
        }
    }
    for (const auto& high : Folders(sdmc + kCard + "extdata")) {
        const std::string up = kCard + "extdata" DIR_SEP + high + DIR_SEP;
        FileUtil::CreateFullPath(ours + up);
        for (const auto& low : Folders(sdmc + up)) {
            bring(up + low);
        }
    }
    Log("saves: 2126.x's SD card " + sdmc + ": " + std::to_string(brought) + " brought over, " +
        std::to_string(kept) + " already here, " + std::to_string(failed) + " failed");
    if (!failed) {
        FileUtil::WriteStringToFile(false, done, "done\n");
    }
}

bool TwoSaves(u64 title_id, std::string& old_day, std::string& our_day) {
    const std::string sdmc = OldFolder("sdmc");
    if (sdmc.empty() || title_id == 0 ||
        FileUtil::Exists(LocalDir() + "save_chosen_" + TitleName(title_id) + ".txt")) {
        return false;
    }
    const std::string data = TitlePath(title_id) + "data";
    const u64 old_time = NewestSave(sdmc + data);
    const u64 our_time = NewestSave(FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir) + data);
    // a save brought over by CarrySaves keeps its file times: the same save, nothing to choose
    if (old_time == 0 || our_time == 0 || old_time == our_time) {
        return false;
    }
    old_day = Day(old_time);
    our_day = Day(our_time);
    return true;
}

void ChooseSave(u64 title_id, bool old_one, const std::function<void()>& progress) {
    const std::string name = TitleName(title_id);
    if (old_one) {
        const std::string sdmc = OldFolder("sdmc");
        const std::string ours = FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir);
        const std::string data = TitlePath(title_id) + "data";
        if (!Replace(sdmc + data, ours + data, name, progress)) {
            return; // asked again next time
        }
        // the game's extra data belongs to the same save
        char ext[40];
        snprintf(ext, sizeof(ext), "extdata" DIR_SEP "00000000" DIR_SEP "%08X",
                 static_cast<u32>(title_id >> 8) & 0xFFFFF);
        if (FileUtil::IsDirectory(sdmc + kCard + ext)) {
            Replace(sdmc + kCard + ext, ours + kCard + ext, name + " extra", progress);
        }
    }
    Log("saves: " + name + ": " + (old_one ? "the older one chosen" : "the current one kept"));
    MarkChosen(name, old_one ? "old\n" : "current\n");
}

} // namespace gv
