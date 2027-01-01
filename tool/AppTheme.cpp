// MkUI window: the Theme panel (assets/ui/theme.ui: colors, numbers, shadows, styles, and where each is used) and --theme-check.
#include "AppShared.h"
#include "FileWork.h"

#include <mkcontract/Files.h>

#include <set>

namespace mkui::tool {
namespace {

// The whole line a reference is on, without its indent
std::string lineAt(const std::string& text, size_t at) {
    const size_t begin = at == 0 ? 0 : text.rfind('\n', at - 1) + 1; // npos + 1 is 0
    return trim(text.substr(begin, std::min(text.find('\n', at), text.size()) - begin));
}

bool isTextStyle(const ThemeEntry& e) {
    for (const std::string& line : e.body)
        for (const char* key : {"fontSize", "font", "color", "textAlign", "lineHeight", "letterSpacing"})
            if (line.rfind(std::string(key) + " ", 0) == 0) return true;
    return false;
}

constexpr ThemeKind kTabKinds[] = {ThemeKind::Color, ThemeKind::Number, ThemeKind::Shadow, ThemeKind::Style, ThemeKind::Paint}; // Other: Paint, Font, Image
int tabOf(ThemeKind kind) {
    for (int i = 0; i < 4; ++i)
        if (kTabKinds[i] == kind) return i;
    return 4;
}

} // namespace

// ---------------------------------------------------------------- The file

void App::loadThemeFile() {
    m_hasTheme = readText(m_host.assets / pathOf(kThemeFile), m_themeText);
    if (!m_hasTheme) m_themeText.clear();
    m_themeSaved = m_themeText;
    upgradeUi(m_themeText); // edited in the current format: saving writes that
    std::error_code ec;
    m_themeTime = std::filesystem::last_write_time(m_host.assets / pathOf(kThemeFile), ec);
    if (ec) m_themeTime = {};
    m_themeExternal = false;
    m_host.hasThemeDraft = false;
    m_themeEntries = themeEntries(m_themeText);
    m_themeErrors.clear();
    Theme read;
    m_host.quiet = true;
    loadTheme(read, m_host, &m_themeErrors);
    m_host.quiet = false;
    m_usesDirty = true;
}

void App::themeEdited() {
    m_host.themeDraft = m_themeText;
    m_host.hasThemeDraft = themeDirty();
    m_themeEntries = themeEntries(m_themeText);
    m_themeErrors.clear();
    Theme read;
    m_host.quiet = true;
    loadTheme(read, m_host, &m_themeErrors);
    m_ui->reloadTheme();
    m_host.quiet = false;
    m_usesDirty = true;
    if (!m_file.empty()) textChanged();
}

bool App::saveTheme() {
    const std::filesystem::path path = m_host.assets / pathOf(kThemeFile);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (!mkcontract::writeFile(mkcontract::utf8Of(path), m_themeText)) {
        notify(trf("Cannot write %s", kThemeFile), true);
        return false;
    }
    m_themeSaved = m_themeText;
    m_themeTime = std::filesystem::last_write_time(path, ec);
    m_themeExternal = false;
    m_hasTheme = true;
    m_host.hasThemeDraft = false;
    notify(trf("Saved %s", kThemeFile));
    return true;
}

void App::changeTheme(std::string before) {
    if (!m_inspectorActive) { // one undo step per drag, typed value or pick
        m_history.push({m_text, std::move(before), {}});
        m_inspectorActive = true;
    }
    themeEdited();
}

// ---------------------------------------------------------------- Where names are used

void App::refreshUses() {
    if (m_time - m_usesTime > 2.0) { // files other apps changed
        m_usesTime = m_time;
        std::set<std::string> seen;
        const auto read = [&](const std::string& name, const std::filesystem::path& path, bool module) {
            seen.insert(name);
            std::error_code ec;
            const auto time = std::filesystem::last_write_time(path, ec);
            UseFile& f = m_useFiles[name];
            if (ec || (f.time == time && !f.text.empty())) return;
            f.time = time;
            f.module = module;
            readUi(path, f.text);
            f.refs = themeRefs(f.text, false);
            m_usesDirty = true;
        };
        for (const std::string& f : m_files) read(f, m_host.assets / pathOf(f), false);
        std::error_code ec;
        for (const auto& module : std::filesystem::directory_iterator(pathOf(m_project) / "modules", ec)) {
            std::vector<std::string> files;
            listAssets(module.path() / "assets" / "ui", "", {".ui"}, true, files);
            for (const std::string& f : files)
                if (f != "theme.ui") read("modules/" + utf8Of(module.path().filename()) + "/ui/" + f, module.path() / "assets" / "ui" / pathOf(f), true);
        }
        if (std::erase_if(m_useFiles, [&](const auto& f) { return !seen.contains(f.first); })) m_usesDirty = true;
    }
    if (!m_usesDirty) return;
    m_usesDirty = false;
    struct Place {
        const std::string* file;
        const std::string* text;
        ThemeRef ref;
        bool module;
    };
    std::multimap<std::string, Place> byName;
    const auto add = [&](const std::string& file, const std::string& text, const std::vector<ThemeRef>& refs, bool module) {
        for (const ThemeRef& r : refs) byName.emplace(r.name, Place{&file, &text, r, module});
    };
    static const std::string theme = kThemeFile;
    add(theme, m_themeText, themeRefs(m_themeText, true), false);
    for (const auto& [name, f] : m_useFiles)
        if (name != m_file) add(name, f.text, f.refs, f.module);
    if (!m_file.empty()) add(m_file, m_text, themeRefs(m_text, false), false); // as edited
    m_uses.clear();
    for (const ThemeEntry& e : m_themeEntries) {
        std::vector<ThemeUse>& uses = m_uses[{e.kind, e.name}];
        if (!uses.empty()) continue; // another layer of the same shadow
        const auto [begin, end] = byName.equal_range(e.name);
        for (auto it = begin; it != end; ++it)
            if (refersTo(it->second.ref, e.kind, e.name))
                uses.push_back({*it->second.file, it->second.ref.line, lineAt(*it->second.text, it->second.ref.at), it->second.module});
    }
}

void App::goTo(const std::string& file, u32 line) {
    if (file == kThemeFile) {
        for (const ThemeEntry& e : m_themeEntries)
            if (line >= e.line && line <= e.line + e.body.size()) {
                m_themeTab = tabOf(e.kind);
                m_themeSearch[0] = 0;
                if (e.kind == ThemeKind::Style) m_themeStyle = e.name, m_themeStyleText = isTextStyle(e);
            }
        return;
    }
    Path path;
    if (file != m_file) {
        m_goToLine = line; // openFile selects it, now or after the question about unsaved work
        requestFile(file);
    } else if (m_sourceError.empty() && nodeAtLine(m_text, line, path)) select(std::move(path));
    else notify(trf("Line %d is in a style of the file: see Source", static_cast<int>(line)));
}

// ---------------------------------------------------------------- Adding and renaming

void App::askThemeName(int dialog, ThemeKind kind, const std::string& from) {
    m_nameDialog = dialog;
    m_nameKind = kind;
    m_renameFrom = from;
}

namespace {

// A line that says how a node looks, not where it is or what it does (a state's and a transition's too)
bool isLookLine(const SourceItem& item) {
    if (!isPropertyItem(item)) return false;
    const std::vector<std::string> w = words(item.line);
    for (const char* key : {"fill", "radius", "stroke", "strokeAlign", "dash", "shadow", "innerShadow", "glow", "backdropBlur", "opacity", "color", "textFill", "font", "fontSize", "on", "transition"})
        if (!w.empty() && w[0] == key) return true;
    return false;
}

} // namespace

bool App::canMakeStyle() const {
    const SourceNode* n = canEditNode() && m_also.empty() ? findNode(m_source, m_selected) : nullptr;
    return n && n->kind != "use" && std::any_of(n->items.begin(), n->items.end(), isLookLine);
}

void App::makeStyleFromNode() {
    if (!canMakeStyle()) return;
    SourceNode* n = findNode(m_source, m_selected);
    const std::string base = validThemeName(n->name) ? n->name : n->kind;
    std::string name = base;
    const auto taken = [&] { // by the theme, or by a style of this file, which would hide the theme's
        return themeNameTaken(m_themeEntries, ThemeKind::Style, name) ||
               std::any_of(m_doc.styles.begin(), m_doc.styles.end(), [&](const Style& s) { return s.name == name; });
    };
    for (int i = 2; taken(); ++i) name = base + std::to_string(i);
    std::vector<std::string> body, used;
    std::string value;
    for (const SourceItem& item : n->items)
        if (isLookLine(item)) body.push_back(item.line);
    if (getProperty(*n, "style", value)) used = words(value);
    snapshot();
    std::erase_if(n->items, isLookLine);
    used.push_back(name); // the last one wins, as the node's own lines did
    std::string line;
    for (const std::string& s : used) line += (line.empty() ? "" : " ") + s;
    setProperty(*n, "style", line);
    if (m_themeText.empty()) m_themeText = uiFormatLine() + "\n";
    addThemeEntry(m_themeText, ThemeKind::Style, name, "", body);
    m_text = writeSource(m_source);
    themeEdited(); // reads the screen again with it
    m_themeStyle = name;
    notify(trf("Style %s is in the theme: give it to other nodes under Styles", name.c_str()));
}

void App::addTheme(ThemeKind kind, const std::string& name) {
    refreshAssets();
    std::string value;
    std::vector<std::string> body;
    switch (kind) {
    case ThemeKind::Color: value = "#FFFFFF"; break;
    case ThemeKind::Number: value = "8"; break;
    case ThemeKind::Paint: value = "linear 0 0 0 1 #FFFFFF #808080"; break;
    case ThemeKind::Shadow: value = "0 4 12 0 #00000066"; break;
    case ThemeKind::Font: value = m_fontFiles.empty() ? std::string() : m_fontFiles[0]; break;
    case ThemeKind::Image: value = m_imageFiles.empty() ? std::string() : m_imageFiles[0]; break;
    case ThemeKind::Style: body = {"radius 8"}; break;
    }
    if (kind == ThemeKind::Font && value.empty()) return notify(tr("No .ttf or .otf in assets/fonts"), true);
    if (kind == ThemeKind::Image && value.empty()) return notify(tr("No pictures in assets/ui or assets/textures yet"), true);
    m_history.push({m_text, m_themeText, {}});
    if (m_themeText.empty()) m_themeText = uiFormatLine() + "\n";
    addThemeEntry(m_themeText, kind, name, value, body);
    if (kind == ThemeKind::Style) m_themeStyle = name, m_themeStyleText = false;
    m_themeTab = tabOf(kind);
    m_themeSearch[0] = 0;
    themeEdited();
}

// Every file that names it, in one go. A step of the history like any other, which also takes the files back
bool App::renameTheme(ThemeKind kind, const std::string& from, const std::string& to) {
    if (unsaved() || !validThemeName(to) || themeNameTaken(m_themeEntries, kind, to)) return false;
    auto rename = std::make_shared<ThemeRename>();
    rename->kind = kind, rename->from = from, rename->to = to;
    std::string why;
    if (!renameInProject(pathOf(m_project), *rename, why)) {
        notify(why, true);
        return false;
    }
    m_history.push({m_text, m_themeText, rename});
    renamedOnDisk(*rename, true);
    themeEdited();
    return true;
}

// The names in the files changed (done: to the new one, else back): what is open is read from there
void App::renamedOnDisk(const ThemeRename& rename, bool done) {
    const std::string &from = done ? rename.from : rename.to, &to = done ? rename.to : rename.from;
    if (m_themeStyle == from && rename.kind == ThemeKind::Style) m_themeStyle = to;
    const bool external = m_themeExternal; // still not what is edited here
    loadThemeFile();
    m_themeExternal = external;
    std::error_code ec;
    for (const ThemeRename::File& f : rename.files)
        if (f.name == m_file) {
            m_savedText = done ? f.after : f.before;
            m_text = m_lastSnapshot = m_savedText;
            m_fileTime = std::filesystem::last_write_time(m_host.assetFile(m_file), ec);
        }
    scanFiles();
    notify(trf("Renamed in %d places in %d files", static_cast<int>(rename.places), static_cast<int>(rename.files.size())));
}

// ---------------------------------------------------------------- Panel

bool App::colorValue(const char* id, std::string& value) {
    if (ImGui::GetCurrentWindow()->SkipItems) return false; // a folded or filtered row
    bool changed = false;
    ImGui::PushID(id);
    const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float width = std::max(ImGui::CalcItemWidth() - button - gap, button);
    float rgba[4];
    const auto themeColor = [this](const std::string& name, float out[4]) {
        return std::any_of(m_themeEntries.begin(), m_themeEntries.end(),
                           [&](const ThemeEntry& e) { return e.kind == ThemeKind::Color && e.name == name && parseHex(e.value, out); });
    };
    if (parseHex(value, rgba)) {
        ImGui::SetNextItemWidth(width);
        if (colorEdit("##color", rgba, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
            value = hex(rgba, value.size() == 9 || rgba[3] < 1.0f);
            changed = true;
        }
    } else {
        const float x = ImGui::GetCursorPosX();
        if (value.size() > 1 && value[0] == '$' && themeColor(value.substr(1), rgba)) {
            ImGui::ColorButton("##swatch", ImVec4(rgba[0], rgba[1], rgba[2], rgba[3]), ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_NoTooltip, ImVec2(button, button));
            ImGui::SameLine(0, gap);
        }
        ImGui::AlignTextToFramePadding();
        const float room = x + width - ImGui::GetCursorPosX();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushClipRect(at, ImVec2(at.x + room, at.y + button), true);
        ImGui::TextDisabled("%s", value.c_str());
        ImGui::PopClipRect();
        ImGui::SetItemTooltip("%s", value.c_str());
        ImGui::SameLine(x + width);
        ImGui::Dummy(ImVec2(0, button));
    }
    ImGui::SameLine(0, gap);
    if (iconButton(kIconTheme, tr("Pick a theme color"))) ImGui::OpenPopup("##pick");
    if (ImGui::BeginPopup("##pick")) {
        bool any = false;
        if (value.size() > 1 && value[0] == '$' && themeColor(value.substr(1), rgba) && ImGui::Selectable(tr("Own color, not the theme's"))) {
            value = hex(rgba, rgba[3] < 1.0f);
            changed = true;
        }
        for (const ThemeEntry& e : m_themeEntries) {
            float c[4];
            if (e.kind != ThemeKind::Color || !parseHex(e.value, c)) continue;
            any = true;
            ImGui::PushID(e.name.c_str());
            ImGui::ColorButton("##c", ImVec4(c[0], c[1], c[2], c[3]), ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
            if (ImGui::Selectable(e.name.c_str(), value == "$" + e.name)) {
                value = "$" + e.name;
                changed = true;
            }
            ImGui::PopID();
        }
        if (!any) ImGui::TextDisabled("%s", tr("The theme has no colors yet: add one in the Theme panel"));
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool App::drawThemeUses(const ThemeEntry& e) {
    const std::vector<ThemeUse>& uses = m_uses[{e.kind, e.name}];
    const float width = ImGui::GetFrameHeight() * 1.5f;
    if (ImGui::Button((std::to_string(uses.size()) + "###uses").c_str(), ImVec2(width, 0))) ImGui::OpenPopup("##uses");
    ImGui::SetItemTooltip("%s", trf("Used in %d places: see them, rename or remove", static_cast<int>(uses.size())).c_str());
    if (!ImGui::BeginPopup("##uses")) return false;
    bool changed = false;
    const auto layers = std::count_if(m_themeEntries.begin(), m_themeEntries.end(), [&](const ThemeEntry& o) { return o.kind == e.kind && o.name == e.name; });
    if (ImGui::MenuItem(tr("Rename..."))) askThemeName(5, e.kind, e.name);
    if (e.kind == ThemeKind::Shadow && ImGui::MenuItem(tr("Add another layer"))) {
        m_history.push({m_text, m_themeText, {}});
        addThemeEntry(m_themeText, e.kind, e.name, "0 2 4 0 #00000040");
        changed = true;
    }
    if (ImGui::MenuItem(tr("Remove"), uses.empty() || layers > 1 ? nullptr : tr("used"), false, uses.empty() || layers > 1)) {
        m_history.push({m_text, m_themeText, {}});
        changed = removeThemeEntry(m_themeText, e.line);
    }
    ImGui::Separator();
    if (uses.empty()) ImGui::TextDisabled("%s", tr("Nothing uses it"));
    int id = 0;
    for (const ThemeUse& u : uses) {
        if (id == 100) {
            ImGui::TextDisabled("%s", trf("and %d more", static_cast<int>(uses.size()) - id).c_str());
            break;
        }
        ImGui::PushID(id++);
        const std::string where = (u.file.rfind("ui/", 0) == 0 ? u.file.substr(3) : u.file) + ":" + std::to_string(u.line);
        if (ImGui::Selectable((where + "   " + u.text).c_str(), false, u.module ? ImGuiSelectableFlags_Disabled : 0)) {
            const ThemeUse to = u; // goTo can change the list
            goTo(to.file, to.line);
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    ImGui::EndPopup();
    if (changed) themeEdited();
    return changed;
}

void App::drawThemeStyle(const ThemeEntry& e) {
    ImGui::Dummy(ImVec2(0, 0));
    form::beginSegments();
    if (form::segment(tr("Box"), !m_themeStyleText)) m_themeStyleText = false;
    if (form::segment(tr("Text"), m_themeStyleText)) m_themeStyleText = true;
    form::endSegments();
    const std::string before = m_themeText;
    SourceNode node; // a node with the style's lines: the rows of Properties edit it
    node.kind = m_themeStyleText ? "text" : "frame";
    for (const std::string& line : e.body) node.items.push_back({line, -1});
    const auto write = [&] {
        std::vector<std::string> body;
        for (const SourceItem& item : node.items) body.push_back(item.line);
        if (setThemeBody(m_themeText, e.line, body)) changeTheme(before);
    };
    if (drawInspector(node, &e)) return write();
    form::section(tr("All lines"));
    for (size_t i = 0; i < node.items.size(); ++i) {
        if (!isPropertyItem(node.items[i])) continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        bool changed = inputLine("##line", node.items[i].line);
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) {
            node.items.erase(node.items.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
        }
        ImGui::PopID();
        if (changed) return write();
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##add", tr("add a line: fill #FF8800FF, on hover fill ..."), m_newStyleLine, sizeof m_newStyleLine, ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string line = trim(m_newStyleLine);
        m_newStyleLine[0] = 0;
        ImGui::SetKeyboardFocusHere(-1);
        if (line.empty() || words(line)[0] == "end") return; // "end" would close the style
        node.items.push_back({line, -1});
        write();
    }
}

void App::drawTheme() {
    bool* open = m_shell.dock.panel("Theme"); // nullptr: closed
    if (!open) return;
    dockBeside("Properties");
    const bool visible = ImGui::Begin(panelTitle(kIconTheme, "Theme").c_str(), open);
    if (!visible || m_project.empty()) { // a tab behind another one: nothing to look up
        ImGui::End();
        return;
    }
    refreshUses();
    if (m_themeExternal) {
        ImGui::TextColored(mkkit::warning(), "%s", tr("Changed on disk."));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Put both together"))) mergeThemeFromDisk();
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Reload (drop my edits)"))) {
            loadThemeFile();
            m_history.clear();
            themeEdited();
        }
    }
    for (const std::string& e : m_themeErrors) ImGui::TextColored(mkkit::danger(), "%s", e.c_str());
    const char* tabs[] = {tr("Colors"), tr("Numbers"), tr("Shadows"), tr("Styles"), tr("Other")};
    form::beginSegments();
    for (int i = 0; i < 5; ++i)
        if (form::segment(tabs[i], m_themeTab == i)) m_themeTab = i;
    form::endSegments();
    ImGui::Spacing();
    mkkit::searchField("##search", tr("Search"), m_themeSearch, sizeof m_themeSearch,
                       {.width = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x});
    ImGui::SameLine();
    if (iconButton(kIconAdd, tr("Add to the theme"))) {
        if (m_themeTab == 4) ImGui::OpenPopup("##kind");
        else askThemeName(4, kTabKinds[m_themeTab]);
    }
    if (ImGui::BeginPopup("##kind")) {
        if (ImGui::MenuItem(tr("Gradient"))) askThemeName(4, ThemeKind::Paint);
        if (ImGui::MenuItem(tr("Font"))) askThemeName(4, ThemeKind::Font);
        if (ImGui::MenuItem(tr("Picture"))) askThemeName(4, ThemeKind::Image);
        ImGui::EndPopup();
    }
    const std::vector<ThemeEntry> entries = m_themeEntries; // an edit reads them again
    int shown = 0;
    const float usesWidth = ImGui::GetFrameHeight() * 1.5f + ImGui::GetStyle().ItemInnerSpacing.x;
    for (const ThemeEntry& e : entries) {
        if (tabOf(e.kind) != m_themeTab || (m_themeSearch[0] && mkkit::fuzzyScore(e.name, m_themeSearch) <= 0)) continue;
        ++shown;
        ImGui::PushID(static_cast<int>(e.line));
        const std::string before = m_themeText;
        std::string value = e.value;
        bool changed = false;
        if (e.kind == ThemeKind::Style) {
            const float width = ImGui::GetContentRegionAvail().x - usesWidth;
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
            if (ImGui::Selectable(e.name.c_str(), m_themeStyle == e.name, 0, ImVec2(width, ImGui::GetFrameHeight()))) {
                m_themeStyle = m_themeStyle == e.name ? std::string() : e.name; // clicked again: closed
                m_themeStyleText = isTextStyle(e);
            }
            ImGui::PopStyleVar();
        } else {
            const float width = form::label(e.name.c_str()) - usesWidth;
            ImGui::SetNextItemWidth(width);
            std::vector<std::string> w = words(value);
            float number = 0, rgba[4];
            if (e.kind == ThemeKind::Color && parseHex(value, rgba)) {
                if (colorEdit("##value", rgba, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) value = hex(rgba, value.size() == 9 || rgba[3] < 1.0f), changed = true;
            } else if (e.kind == ThemeKind::Number && isNumber(value, number)) {
                if (ImGui::DragFloat("##value", &number, 0.25f, 0.0f, 0.0f, "%g")) value = num(std::round(number * 100.0f) / 100.0f), changed = true;
            } else if (e.kind == ThemeKind::Shadow && w.size() == 5) { // x y blur spread, and the color under them
                std::vector<float> n = numbers(w[0] + " " + w[1] + " " + w[2] + " " + w[3]);
                if (n.size() == 4) {
                    if (ImGui::DragFloat4("##value", n.data(), 0.25f, 0.0f, 0.0f, "%g"))
                        value = num(n[0]) + " " + num(n[1]) + " " + num(std::max(n[2], 0.0f)) + " " + num(n[3]) + " " + w[4], changed = true;
                    ImGui::SetItemTooltip("%s", tr("right, down, blur, spread"));
                } else changed = inputLine("##value", value); // a $number among them
            } else changed = inputLine("##value", value);
        }
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        const bool listChanged = drawThemeUses(e);
        if (!listChanged && !changed && e.kind == ThemeKind::Shadow) {
            const size_t cut = value.rfind(' ');
            std::string color = cut == std::string::npos ? std::string() : value.substr(cut + 1);
            ImGui::SetNextItemWidth(form::label("") - usesWidth);
            if (!color.empty() && colorValue("##shadowColor", color)) value = value.substr(0, cut + 1) + color, changed = true;
        }
        if (!listChanged && changed && !trim(value).empty() && setThemeValue(m_themeText, e.line, value)) changeTheme(before);
        if (!listChanged && e.kind == ThemeKind::Style && m_themeStyle == e.name) { // its settings open under its row
            drawThemeStyle(e);
            ImGui::Dummy(ImVec2(0, ImGui::GetFrameHeight() * 0.5f));
        }
        ImGui::PopID();
        if (listChanged) break; // the lines moved
    }
    if (m_themeTab == 4 && !m_themeSearch[0]) drawThemeLines(), shown = 1;
    if (shown == 0) {
        if (m_themeSearch[0]) mkkit::noMatches();
        else ImGui::TextDisabled("%s", tr("None yet: add one with +"));
    }
    if (!ImGui::IsAnyItemActive()) m_inspectorActive = false;
    ImGui::End();
}

// ---------------------------------------------------------------- MkUI --theme-check

int themeCheck(const std::string& project) {
    const std::filesystem::path assets = pathOf(project) / "assets";
    std::string theme;
    if (!readUi(assets / pathOf(kThemeFile), theme)) {
        std::printf("THEME FAIL no assets/%s in %s\n", kThemeFile, project.c_str());
        return 1;
    }
    const std::vector<ThemeEntry> entries = themeEntries(theme);
    std::vector<int> uses(entries.size(), 0);
    int unknown = 0, files = 0;
    const auto check = [&](const std::string& name, const std::string& text, bool isTheme) {
        ++files;
        for (const ThemeRef& r : themeRefs(text, isTheme)) {
            if (r.name[0] == '@') continue; // a component's parameter
            bool found = false;
            for (size_t i = 0; i < entries.size(); ++i)
                if (refersTo(r, entries[i].kind, entries[i].name)) ++uses[i], found = true;
            if (found) continue;
            ++unknown;
            std::printf("  %s:%u: the theme has no %s %s\n", name.c_str(), r.line, r.any ? "entry" : kThemeKindNames[static_cast<size_t>(r.kind)], r.name.c_str());
        }
    };
    check(kThemeFile, theme, true);
    const auto folder = [&](const std::filesystem::path& ui, const std::string& prefix) {
        std::vector<std::string> names;
        listAssets(ui, "", {".ui"}, true, names);
        for (const std::string& n : names) {
            std::string text;
            if (n != "theme.ui" && readUi(ui / pathOf(n), text)) check(prefix + n, text, false);
        }
    };
    folder(assets / "ui", "ui/");
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(pathOf(project) / "modules", ec))
        folder(module.path() / "assets" / "ui", "modules/" + utf8Of(module.path().filename()) + "/ui/");
    for (const UnknownSound& u : unknownSounds(project)) ++unknown, std::printf("  %s:%u: no sound event %s\n", u.file.c_str(), u.line, u.event.c_str());
    std::vector<std::string> fonts; // without the ending, like the "font" lines
    listAssets(assets / "fonts", "", {".ttf", ".otf", ".ttc"}, false, fonts);
    if (DesignerHost host; host.assets = assets, host.quiet = true, true) {
        Theme read;
        loadTheme(read, host);
        for (const FontOrder& order : read.fonts)
            for (const std::string& file : order.files)
                if (std::find(fonts.begin(), fonts.end(), file) == fonts.end()) ++unknown, std::printf("  %s: fonts %s: there is no assets/fonts/%s\n", kThemeFile, order.language.c_str(), file.c_str());
    }
    int unused = 0;
    for (size_t i = 0; i < entries.size(); ++i)
        if (uses[i] == 0) {
            ++unused;
            std::printf("  unused %s %s (theme.ui:%u)\n", kThemeKindNames[static_cast<size_t>(entries[i].kind)], entries[i].name.c_str(), entries[i].line);
        }
    std::printf("THEME %s: %zu entries, %d unused, %d unknown name(s) in %d file(s)\n", unknown ? "FAIL" : "PASS", entries.size(), unused, unknown, files);
    std::fflush(stdout);
    return unknown ? 1 : 0;
}

} // namespace mkui::tool
