#pragma once

#include "mkui/ThemeSource.h"

#include <filesystem>
#include <string>
#include <vector>

// Renaming a theme entry in the files of a project (tool/ThemeRename.cpp): the theme and every screen and component that names it.
// All of them are written, or none. Undoing it is the same with the names swapped, so work saved since then stays
namespace mkui::tool {

struct ThemeRename {
    ThemeKind kind = ThemeKind::Color;
    std::string from, to;
    struct File {
        std::string name; // "ui/hud.ui"
        std::string before, after; // the whole text, to get the very same one back when nobody touched the file since
    };
    std::vector<File> files;
    u32 places = 0; // changed by the last step
};

// kind, from and to of `rename` are given; the rest is filled in. false: nothing was written, and why says what is in the way (translated)
bool renameInProject(const std::filesystem::path& project, ThemeRename& rename, std::string& why);
bool undoRename(const std::filesystem::path& project, ThemeRename& rename, std::string& why);
bool redoRename(const std::filesystem::path& project, ThemeRename& rename, std::string& why);

} // namespace mkui::tool
