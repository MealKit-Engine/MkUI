#include "ThemeRename.h"

#include "AppShared.h"

#include <mkcontract/Files.h>

namespace mkui::tool {
namespace {

// back: from `to` to `from`
bool step(const std::filesystem::path& project, ThemeRename& rename, bool back, std::string& why) {
    const std::string &from = back ? rename.to : rename.from, &to = back ? rename.from : rename.to;
    const std::filesystem::path assets = project / "assets";
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(project / "modules", ec)) {
        std::vector<std::string> screens;
        listAssets(module.path() / "assets" / "ui", "", {".ui"}, true, screens);
        for (const std::string& s : screens) {
            std::string text;
            readUi(module.path() / "assets" / "ui" / pathOf(s), text);
            if (s == "theme.ui" || renameThemeName(text, false, rename.kind, from, to) == 0) continue;
            why = trf("Not renamed: %s of a module uses it, and modules aren't changed here", s.c_str());
            return false;
        }
    }
    std::vector<std::string> names;
    listAssets(assets / "ui", "ui/", {".ui"}, true, names);
    struct Change {
        std::string name, now, next;
    };
    std::vector<Change> changes;
    u32 places = 0;
    for (const std::string& name : names) {
        const bool theme = name == kThemeFile;
        Change c{name, {}, {}};
        if (!readText(assets / pathOf(name), c.now)) {
            why = trf("Cannot read %s", name.c_str());
            return false;
        }
        std::string text = c.now;
        upgradeUi(text);
        if (theme && themeNameTaken(themeEntries(text), rename.kind, to)) {
            why = trf("Not renamed: the theme has another %s now", to.c_str());
            return false;
        }
        c.next = text;
        const u32 changed = renameThemeName(c.next, theme, rename.kind, from, to);
        if (!changed) continue;
        // The file's own style of the new name would take over
        if (std::string there = c.next; !theme && rename.kind == ThemeKind::Style && renameThemeName(there, false, rename.kind, to, from) != changed) {
            why = trf("Not renamed: %s has a style %s of its own", name.c_str(), to.c_str());
            return false;
        }
        places += changed;
        for (const ThemeRename::File& f : rename.files)
            if (f.name == name && c.now == (back ? f.after : f.before)) c.next = back ? f.before : f.after;
        changes.push_back(std::move(c));
    }
    const auto write = [&](const std::string& name, const std::string& text) { return mkcontract::writeFile(mkcontract::utf8Of(assets / pathOf(name)), text); };
    for (size_t i = 0; i < changes.size(); ++i) {
        if (write(changes[i].name, changes[i].next)) continue;
        for (size_t k = 0; k <= i; ++k) write(changes[k].name, changes[k].now);
        why = trf("Cannot write %s", changes[i].name.c_str());
        return false;
    }
    rename.places = places;
    rename.files.clear();
    for (Change& c : changes) rename.files.push_back(back ? ThemeRename::File{c.name, std::move(c.next), std::move(c.now)} : ThemeRename::File{c.name, std::move(c.now), std::move(c.next)});
    return true;
}

} // namespace

bool renameInProject(const std::filesystem::path& project, ThemeRename& rename, std::string& why) { return step(project, rename, false, why); }
bool undoRename(const std::filesystem::path& project, ThemeRename& rename, std::string& why) { return step(project, rename, true, why); }
bool redoRename(const std::filesystem::path& project, ThemeRename& rename, std::string& why) { return step(project, rename, false, why); }

} // namespace mkui::tool
