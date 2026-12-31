// What --write asks of the new text of a screen, a component or the theme.
#include "Checks.h"
#include "FileWork.h"

#include "AppShared.h"

#include <set>

namespace mkui::tool {

std::vector<mkcontract::Finding> writeFindings(const std::string& project, const std::string& file, const std::string& text, bool alone) {
    std::vector<mkcontract::Finding> out;
    if (file.rfind("ui/", 0) != 0) return {{true, 0, "the game reads .ui files from assets/ui"}};
    std::set<std::string> said; // a component's mistake comes up in every screen with it
    const auto add = [&](bool error, const std::string& message) {
        if (!said.insert(message).second) return;
        // "ui/hud.ui(12): ...": the line, when it is this file's
        if (message.rfind(file + "(", 0) == 0)
            if (const size_t end = message.find("): ", file.size()); end != std::string::npos) {
                out.push_back({error, std::atoi(message.c_str() + file.size() + 1), message.substr(end + 3)});
                return;
            }
        out.push_back({error, 0, message});
    };

    DesignerHost host;
    host.assets = pathOf(project) / "assets";
    host.quiet = true;
    host.drafts[file] = text;
    std::vector<std::string> files = {file};
    listAssets(host.assets / "ui", "ui/", {".ui"}, true, files);
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) {
        host.moduleAssets.push_back(module.path() / "assets");
        listAssets(module.path() / "assets" / "ui", "ui/", {".ui"}, true, files);
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());

    const bool isTheme = file == kThemeFile, screen = !isTheme && file.rfind("ui/components/", 0) != 0;
    Theme theme;
    std::vector<std::string> themeErrors;
    loadTheme(theme, host, &themeErrors);
    if (isTheme)
        for (const std::string& e : themeErrors) add(true, e);
    std::string themeText;
    host.readFile(kThemeFile, themeText);
    upgradeUi(themeText);
    const std::vector<ThemeEntry> entries = themeEntries(themeText);
    const auto names = [&](const std::string& name, const std::string& of) {
        for (const ThemeRef& r : themeRefs(of, name == kThemeFile)) {
            if (r.name[0] == '@') continue; // a component's parameter
            if (std::any_of(entries.begin(), entries.end(), [&](const ThemeEntry& e) { return refersTo(r, e.kind, e.name); })) continue;
            // Without the line for another file: it is there once for all its places
            add(true, (name == file ? name + "(" + std::to_string(r.line) + "): " : name + ": ") + "the theme has no " + (r.any ? "entry" : kThemeKindNames[static_cast<size_t>(r.kind)]) + " " + r.name);
        }
    };
    if (isTheme) names(file, themeText);
    for (const std::string& name : files) {
        if (name == kThemeFile || ((screen || alone) && name != file)) continue;
        std::string of;
        if (!host.readFile(name, of)) continue;
        upgradeUi(of);
        Document doc;
        parseDocument(of, name, doc, host, &theme);
        for (const std::string& e : doc.errors) add(true, e);
        names(name, of);
    }
    if (const std::vector<std::string> events = soundEvents(project); !events.empty()) { // the game says so too, but it isn't a mistake of the file
        std::istringstream in(text);
        int number = 0;
        for (std::string line; std::getline(in, line);) {
            ++number;
            const std::vector<std::string> w = words(trim(line));
            if (w.size() == 3 && w[0] == "sound" && w[2] != "none" && w[2][0] != '@' && !std::binary_search(events.begin(), events.end(), w[2])) out.push_back({false, number, "no sound event " + w[2]});
        }
    }
    if (!screen) return out;

    ScreenChecker checker(project);
    checker.setDraft(file, text);
    for (const CheckView& view : checker.views(file, false))
        for (const CheckIssue& i : checker.run(view, false).issues) {
            if (i.issue == Issue::Error) add(true, i.text);
            else if (i.issue == Issue::Cut || i.issue == Issue::Edge) {
                const std::string where = view.language.empty() ? "" : " (" + view.language + ")";
                add(false, (i.node.empty() ? "a node without a name" : i.node) + (i.issue == Issue::Cut ? ": the text is cut" : ": the text runs over the edge of the screen") + where);
            }
        }
    return out;
}

} // namespace mkui::tool
