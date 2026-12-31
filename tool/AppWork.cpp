// MkUI window: work across screens. Find and replace, click tests, back and forward, guides, hidden and locked nodes, unsaved edits in the
// running game, and taking in a file that changed on disk.
#include "AppShared.h"
#include "Checks.h"
#include "FileWork.h"
#include "mkui/Look.h"

#include <mkcontract/Files.h>

namespace mkui::tool {

struct App::Work {
    // Find
    FindOptions find;
    std::string with, error;
    std::vector<FoundFile> found;
    std::map<std::string, std::vector<bool>> picked;
    std::string key;     // what found was made from
    double time = -10.0; // when
    bool focus = false;
    // Assets
    mkkit::AssetPicker assets;
    mkkit::Thumbnails pictures;
    // Tests
    struct Result {
        bool ran = false;
        std::vector<UiTestFailure> failures;
    };
    std::vector<std::string> tests;
    std::map<std::string, Result> results;
    double testsTime = -10.0;
    std::string open, text, saved; // the test being edited
    bool recording = false, naming = false, focusName = false;
    UiTestRecorder recorder;
    std::string name; // of the recorded one
    std::vector<std::string> sounds; // events of the project
    double soundsTime = -10.0;
    // Guides, hidden and locked nodes
    ProjectNotes notes;
    std::map<std::string, std::vector<std::string>> hidden; // only until MkUI closes
    std::vector<bool> untouchable;                          // per document node: hidden or locked, itself or around it
    std::string shown;                                      // the text the preview shows instead, with the hidden nodes gone
    bool rulers = false; // on by itself in a project that has guides
    int guide = 0;     // being dragged: 1 vertical, 2 horizontal
    float guideAt = 0; // board units
    // Back and forward
    struct Visit {
        std::string file;
        Path selected;
        std::string name; // of the selected node: it may be somewhere else by then
        bool has = false;
    };
    std::vector<Visit> visits;
    size_t visit = 0;
    int going = 0; // to the one before or after, once it is open
    // The running game
    mkcontract::live::Preview preview;
    mkcontract::live::Preview::Texts sent;
    bool live = true;
};

App::Work& App::work() const {
    if (!m_work) m_work = std::make_shared<Work>();
    return *m_work;
}

void App::closeWork() {
    m_work.reset(); // the games go back to their files
    if (m_project.empty()) return;
    Work& w = work();
    w.notes = readNotes(m_project);
    for (const auto& [screen, n] : w.notes) w.rulers |= !n.across.empty() || !n.down.empty();
}

// ---------------------------------------------------------------- Find and replace

void App::openFind() {
    m_shell.dock.show("Find");
    work().focus = true;
}

void App::drawFind() {
    bool* open = m_shell.dock.panel("Find"); // nullptr: closed
    if (!open) return;
    dockBeside("Problems");
    if (!ImGui::Begin(panelTitle(kIconFind, "Find").c_str(), open) || m_project.empty()) {
        ImGui::End();
        return;
    }
    Work& w = work();
    const float d = form::dpi(), gap = ImGui::GetStyle().ItemSpacing.x;
    const float field = std::max(120.0f * d, (ImGui::GetContentRegionAvail().x - gap * 2.0f) * 0.4f);
    if (std::exchange(w.focus, false)) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(field);
    ImGui::InputTextWithHint("##find", tr("Find in every screen"), w.find.text.data(), w.find.text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, stringCallback, &w.find.text);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(field);
    ImGui::InputTextWithHint("##with", tr("Replace with"), w.with.data(), w.with.capacity() + 1, ImGuiInputTextFlags_CallbackResize, stringCallback, &w.with);
    checkbox(tr("Match case"), &w.find.matchCase);
    ImGui::SameLine();
    checkbox(tr("Whole word"), &w.find.wholeWord);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130.0f * d);
    ImGui::InputTextWithHint("##property", tr("Property (any)"), w.find.property.data(), w.find.property.capacity() + 1, ImGuiInputTextFlags_CallbackResize, stringCallback, &w.find.property);
    ImGui::SetItemTooltip("%s", tr("Only in lines of this property: fill, button, key. Lines of states (on hover fill) count too"));

    const std::string key = w.find.text + "\n" + w.find.property + "\n" + (w.find.matchCase ? "c" : "") + (w.find.wholeWord ? "w" : "") + "\n" + m_file + "\n" + m_text + "\n" + m_themeText;
    if (key != w.key || m_time - w.time > 2.0) { // other programs change files too
        const bool other = key != w.key;
        w.key = key, w.time = m_time;
        std::map<std::string, std::string> drafts;
        if (!m_file.empty()) drafts[m_file] = m_text;
        if (m_hasTheme) drafts[kThemeFile] = m_themeText;
        std::vector<FoundFile> found = findInProject(m_project, w.find, drafts);
        const auto same = [](const FoundFile& a, const FoundFile& b) { return a.name == b.name && a.text == b.text; };
        if (other || !std::equal(found.begin(), found.end(), w.found.begin(), w.found.end(), same)) {
            w.found = std::move(found);
            w.picked.clear();
            for (const FoundFile& f : w.found) w.picked[f.name].assign(f.hits.size(), !f.module);
        }
        if (other) w.error.clear();
    }
    size_t hits = 0, picked = 0;
    for (const FoundFile& f : w.found) {
        hits += f.hits.size();
        for (const bool on : w.picked[f.name]) picked += on ? 1 : 0;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(picked == 0 || w.with.find('\n') != std::string::npos);
    if (ImGui::Button(trf("Replace %d", static_cast<int>(picked)).c_str())) replaceFoundTexts();
    ImGui::EndDisabled();
    if (!w.error.empty()) ImGui::TextColored(mkkit::warning(), "%s", w.error.c_str());
    if (w.find.text.empty()) ImGui::TextDisabled("%s", tr("Names, texts, actions, colors: whatever stands in the .ui files"));
    else if (hits == 0) mkkit::noMatches();
    else ImGui::TextDisabled("%s", trf("%d places in %d files", static_cast<int>(hits), static_cast<int>(w.found.size())).c_str());

    std::string goFile;
    u32 goLine = 0;
    ImGui::BeginChild("##results");
    for (const FoundFile& f : w.found) {
        ImGui::PushID(f.name.c_str());
        std::vector<bool>& on = w.picked[f.name];
        const std::string title = (f.name.rfind("ui/", 0) == 0 ? f.name.substr(3) : f.name) + "  (" + std::to_string(f.hits.size()) + ")";
        const bool shown = ImGui::TreeNodeEx("##file", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", title.c_str());
        if (f.module) ImGui::SetItemTooltip("%s", tr("A module's file: it isn't changed here"));
        if (shown) {
            for (size_t i = 0; i < f.hits.size(); ++i) {
                const FindHit& h = f.hits[i];
                ImGui::PushID(static_cast<int>(i));
                bool take = i < on.size() && on[i];
                ImGui::BeginDisabled(f.module);
                if (checkbox("##take", &take)) on[i] = take;
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImVec2 at = ImGui::GetCursorScreenPos();
                at.y += ImGui::GetStyle().FramePadding.y; // level with the box
                if (ImGui::Selectable("##hit", false, 0, ImVec2(0, ImGui::GetFrameHeight())) && (!f.module || f.name.rfind("modules/", 0) == 0)) goFile = f.name, goLine = h.line;
                ImDrawList& draw = *ImGui::GetWindowDrawList();
                const std::string number = std::to_string(h.line);
                draw.AddText(at, ImGui::GetColorU32(ImGuiCol_TextDisabled), number.c_str());
                float x = at.x + 44.0f * d;
                const std::string parts[] = {h.shown.substr(0, h.shownAt), h.shown.substr(h.shownAt, h.length), h.shown.substr(h.shownAt + h.length)};
                for (int p = 0; p < 3; ++p) {
                    const float wide = ImGui::CalcTextSize(parts[p].c_str()).x;
                    if (p == 1) draw.AddRectFilled(ImVec2(x, at.y), ImVec2(x + wide, at.y + ImGui::GetTextLineHeight()), ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
                    draw.AddText(ImVec2(x, at.y), ImGui::GetColorU32(ImGuiCol_Text), parts[p].c_str());
                    x += wide;
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
    if (!goFile.empty()) goTo(goFile, goLine);
}

// Files on disk are written; what is open and has unsaved edits is changed in the window alone
void App::replaceFoundTexts() {
    Work& w = work();
    FileEdits all;
    u32 places = 0;
    w.error.clear();
    if (!replaceFound(w.found, w.find, w.with, w.picked, all, places, w.error) || all.files.empty()) return;
    const bool screenDirty = m_text != m_savedText, dirty = themeDirty();
    auto edits = std::make_shared<FileEdits>();
    edits->title = w.find.text + " → " + w.with;
    std::string screen, theme;
    for (FileEdits::File& f : all.files) {
        const bool open = f.name == m_file, isTheme = f.name == kThemeFile;
        if (open) screen = f.after;
        if (isTheme) theme = f.after;
        if (!((open && screenDirty) || (isTheme && dirty))) edits->files.push_back(std::move(f));
    }
    if (!writeEdits(m_project, *edits, false, w.error)) return;
    m_history.push({m_text, m_themeText, {}, edits});
    editedOnDisk(*edits, true);
    if (!screen.empty()) m_text = m_lastSnapshot = screen;
    if (!theme.empty()) m_themeText = theme;
    themeEdited(); // reads the screen again too
    notify(trf("Replaced in %d places in %d files", static_cast<int>(places), static_cast<int>(all.files.size())));
}

// The files of a step were written (done: with the new texts, else back): what is open has another saved text now
void App::editedOnDisk(const FileEdits& edits, bool done) {
    std::error_code ec;
    for (const FileEdits::File& f : edits.files) {
        if (f.name == m_file) {
            m_savedText = done ? f.after : f.before;
            m_fileTime = std::filesystem::last_write_time(m_host.assetFile(m_file), ec);
            m_externalChange = false;
        } else if (f.name == kThemeFile) {
            m_themeSaved = done ? f.after : f.before;
            m_themeTime = std::filesystem::last_write_time(m_host.assets / pathOf(kThemeFile), ec);
            m_themeExternal = false;
        }
    }
    if (std::any_of(edits.files.begin(), edits.files.end(), [](const FileEdits::File& f) { return f.name.rfind("strings/", 0) == 0; })) m_host.loadStrings(m_language);
    scanFiles();
}

// ---------------------------------------------------------------- Assets

// The project's pictures, screens and fonts. Pictures and components are dragged onto the preview; a double click opens a screen or adds a picture
void App::drawAssets() {
    bool* open = m_shell.dock.panel("Assets"); // nullptr: closed
    if (!open) return;
    m_shell.dock.firstBeside("Problems");
    if (!ImGui::Begin(panelTitle(kIconPictures, "Assets").c_str(), open) || m_project.empty()) {
        ImGui::End();
        return;
    }
    Work& w = work();
    if (!w.pictures.decode)
        w.pictures.decode = [](const std::string& file, mkkit::Pixels& out) {
            std::string bytes;
            u32 width = 0, height = 0;
            if (!readText(pathOf(file), bytes) || !decodePicture(bytes, width, height, out.rgba)) return false;
            out.width = static_cast<int>(width), out.height = static_cast<int>(height);
            return true;
        };
    w.assets.project = m_project, w.assets.iconFont = iconFont;
    w.assets.extensions = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".ui", ".ttf", ".otf", ".svg"};
    w.assets.thumbnail = [&w](const std::string& file, ImVec2& size) { return mkkit::hasExtension(file, {".png", ".jpg", ".jpeg", ".tga", ".bmp"}) ? w.pictures.get(file, &size) : ImTextureRef(); };
    w.assets.menu = [this](const mkkit::AssetFile& f) { m_assetRename.menuItems(m_project, f.path, iconFont); };
    if (const mkkit::AssetPicker::Result r = w.assets.draw(); r.opened) openAsset(r.opened->path);
    ImGui::End();
}

void App::openAsset(const std::string& path) {
    if (mkkit::hasExtension(path, {".ui"})) {
        if (path == kThemeFile) m_shell.dock.show("Theme");
        else requestFile(path);
    } else if (mkkit::hasExtension(path, {".png", ".jpg", ".jpeg", ".tga", ".bmp"})) {
        SourceNode n;
        if (!m_file.empty() && !m_source.exported && m_sourceError.empty() && parseNodeText("image " + utf8Of(pathOf(path).stem()) + "\n  size 96 96\n  src " + path + "\nend\n", n)) insertNode(std::move(n));
    }
}

// ---------------------------------------------------------------- Look, and a file that changed on disk

void App::pasteLookHere() {
    const char* text = ImGui::GetClipboardText();
    CopiedNodes copied;
    if (!text || !parseCopied(text, copied)) {
        notify(tr("Copy a node first: its look goes onto the selected ones"));
        return;
    }
    const std::string before = m_text;
    if (pasteLook(m_source, selectedNodes(), copied.nodes[0], copied.blocks, m_doc, &m_theme) == 0) return;
    pushUndo(before);
    sourceEdited();
}

void App::mergeFromDisk() {
    std::string disk;
    if (!m_host.readFile(m_file, disk)) return notify(trf("Cannot read %s", m_file.c_str()), true);
    const std::string onDisk = disk;
    upgradeUi(disk);
    std::string base = m_savedText;
    upgradeUi(base);
    const UiMerge m = mergeUi(base, m_text, disk);
    if (!m.readable) return notify(tr("The two versions can't be put together: one of them can't be read"), true);
    pushUndo(m_text);
    m_savedText = onDisk;
    std::error_code ec;
    m_fileTime = std::filesystem::last_write_time(m_host.assetFile(m_file), ec);
    m_externalChange = false;
    m_text = m_lastSnapshot = m.text;
    textChanged();
    noteConflicts(m.conflicts);
}

void App::mergeThemeFromDisk() {
    std::string disk;
    if (!m_host.readFile(kThemeFile, disk)) return notify(trf("Cannot read %s", kThemeFile), true);
    std::string read = disk, base = m_themeSaved;
    upgradeUi(read), upgradeUi(base);
    const UiMerge m = mergeUi(base, m_themeText, read);
    if (!m.readable) return notify(tr("The two versions can't be put together: one of them can't be read"), true);
    pushUndo(m_text);
    m_themeSaved = disk;
    std::error_code ec;
    m_themeTime = std::filesystem::last_write_time(m_host.assets / pathOf(kThemeFile), ec);
    m_themeExternal = false;
    m_themeText = m.text;
    themeEdited();
    noteConflicts(m.conflicts);
}

void App::noteConflicts(const std::vector<UiConflict>& conflicts) {
    for (const UiConflict& c : conflicts)
        m_host.warnings.push_back(!c.note.empty() ? trf("Both changed %s: %s", c.node.c_str(), c.note.c_str())
                                                  : trf("Both changed %s: yours \"%s\" stayed, the file had \"%s\"", c.node.c_str(), c.ours.c_str(), c.theirs.c_str()));
    if (conflicts.empty()) return notify(tr("Your edits and the file's were put together"));
    notify(trf("Put together; %d places both changed keep yours (see Problems)", static_cast<int>(conflicts.size())), true);
    m_shell.dock.show("Problems");
}

// ---------------------------------------------------------------- Sounds, and the fonts of a language

const std::vector<std::string>& App::projectSounds() const {
    Work& w = work();
    if (m_time - w.soundsTime > 3.0) w.soundsTime = m_time, w.sounds = soundEvents(m_project);
    return w.sounds;
}

// usual: what counts without a line. value comes back empty for that
bool App::soundCombo(const char* id, bool has, std::string& value, const std::string& usual, const std::vector<std::string>& events) const {
    if (!ImGui::BeginCombo((std::string("##") + id).c_str(), has ? value.c_str() : usual.c_str())) return false;
    bool changed = false;
    if (ImGui::Selectable(usual.c_str(), !has) && has) value.clear(), changed = true;
    if (ImGui::Selectable(tr("none"), has && value == "none")) value = "none", changed = true;
    for (const std::string& e : events)
        if (ImGui::Selectable(e.c_str(), has && value == e)) value = e, changed = true;
    if (events.empty()) ImGui::TextDisabled("%s", tr("No events in the project's .events files"));
    ImGui::EndCombo();
    return changed;
}

// Theme > Other, under its entries: the sounds of every widget and the order of fonts for each language
void App::drawThemeLines() {
    const std::string before = m_themeText;
    form::section(tr("Sounds of every widget"));
    static constexpr std::pair<const char*, const char*> kMoments[] = {{"sound press", trn("Pressed##sound")}, {"sound focus", trn("Focused")}, {"sound change", trn("Changed")},
                                                                       {"sound refuse", trn("Refused")}, {"sound open", trn("Opens")}, {"sound close", trn("Closes")}};
    for (const auto& [key, name] : kMoments) {
        std::string value;
        const bool has = themeLine(m_themeText, key, value);
        ImGui::SetNextItemWidth(form::label(tr(name)));
        if (soundCombo(key, has, value, tr("(none)"), projectSounds())) setThemeLine(m_themeText, key, value);
    }
    if (m_languages.size() > 1 && !m_fontFiles.empty()) {
        form::section(tr("First font of a language"));
        for (const std::string& language : m_languages) {
            const std::string key = "fonts " + language;
            std::string value;
            const bool has = themeLine(m_themeText, key, value);
            ImGui::SetNextItemWidth(form::label(language.c_str()));
            if (ImGui::BeginCombo(("##" + key).c_str(), has ? value.c_str() : tr("(default)"))) {
                if (ImGui::Selectable(tr("(default)"), !has)) setThemeLine(m_themeText, key, "");
                for (const std::string& f : m_fontFiles)
                    if (ImGui::Selectable(f.c_str(), value == f)) setThemeLine(m_themeText, key, f);
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("%s", tr("Texts without a font of their own use it, and it is asked first for letters another font doesn't have (Chinese and Japanese draw the same letter differently)"));
        }
    }
    if (m_themeText != before) changeTheme(before);
}

// ---------------------------------------------------------------- Back and forward

bool App::canVisit(int step) const {
    const Work& w = work();
    return step < 0 ? w.visit > 0 : w.visit + 1 < w.visits.size();
}

void App::visit(int step) {
    if (!canVisit(step)) return;
    Work& w = work();
    w.going = step;
    requestFile(std::string(w.visits[w.visit + static_cast<size_t>(step)].file)); // step -1 wraps round to the one before
}

void App::noteVisit() {
    Work& w = work();
    if (m_file.empty()) return;
    if (w.visits.empty() || w.visits[w.visit].file != m_file) {
        const size_t target = w.visit + static_cast<size_t>(w.going);
        if (w.going && target < w.visits.size() && w.visits[target].file == m_file) {
            w.visit = target;
            const Work::Visit& v = w.visits[target];
            const SourceNode* n = v.has ? findNode(m_source, v.selected) : nullptr;
            if (n && n->name == v.name) select(v.selected);
            else if (v.has) selectByName(v.name);
        } else {
            if (!w.visits.empty()) w.visits.resize(w.visit + 1);
            w.visits.push_back({m_file, {}, {}, false});
            if (w.visits.size() > 100) w.visits.erase(w.visits.begin());
            w.visit = w.visits.size() - 1;
        }
        w.going = 0;
    } else if (w.going && m_pendingAction == 0) w.going = 0; // the question about unsaved edits was answered with no
    Work::Visit& now = w.visits[w.visit];
    const SourceNode* n = m_hasSelection ? findNode(m_source, m_selected) : nullptr;
    now.has = n != nullptr;
    if (n) now.selected = m_selected, now.name = n->name;
}

// ---------------------------------------------------------------- Hidden and locked nodes

bool App::isHidden(const std::string& name) const {
    const auto& all = work().hidden;
    const auto at = all.find(m_file);
    return at != all.end() && std::find(at->second.begin(), at->second.end(), name) != at->second.end();
}

bool App::isLocked(const std::string& name) const {
    const auto at = work().notes.find(m_file);
    return at != work().notes.end() && std::find(at->second.locked.begin(), at->second.locked.end(), name) != at->second.locked.end();
}

void App::toggleMark(const std::string& name, bool lock) {
    if (name.empty()) return;
    std::vector<std::string>& list = lock ? work().notes[m_file].locked : work().hidden[m_file];
    if (const auto at = std::find(list.begin(), list.end(), name); at != list.end()) list.erase(at);
    else list.push_back(name);
    if (lock) saveNotes();
    showMarks();
}

void App::saveNotes() {
    if (!writeNotes(m_project, work().notes)) notify(trf("Cannot write %s", "art/ui/guides.txt"), true);
}

// The text the preview shows (the hidden nodes see-through, their place stays), and which nodes the mouse passes by. After every edit
void App::showMarks() {
    Work& w = work();
    const auto marked = [&](const SourceNode& n) { return isHidden(n.name) || isLocked(n.name); };
    w.untouchable.assign(m_docPaths.size(), false);
    for (size_t i = 0; i < m_docPaths.size(); ++i) {
        const SourceNode* n = m_source.root.children.empty() ? nullptr : &m_source.root.children[0];
        for (const u32 c : m_docPaths[i]) {
            if (!n || c >= n->children.size()) break;
            n = &n->children[c];
            if (marked(*n)) w.untouchable[i] = true;
        }
    }
    if (m_screen == kNoScreen) return;
    const auto hidden = w.hidden.find(m_file);
    if (hidden == w.hidden.end() || hidden->second.empty() || !m_sourceError.empty()) {
        m_ui->setDraft(m_screen, m_text == m_savedText ? nullptr : &m_text);
        return;
    }
    Source shown = m_source;
    const auto hide = [&](const auto& self, SourceNode& n) -> void {
        if (isHidden(n.name)) setProperty(n, "opacity", "0");
        for (SourceNode& c : n.children) self(self, c);
    };
    if (!shown.root.children.empty())
        for (SourceNode& c : shown.root.children[0].children) hide(hide, c);
    w.shown = writeSource(shown);
    m_ui->setDraft(m_screen, &w.shown);
}

bool App::untouchable(u32 node) const {
    const std::vector<bool>& list = work().untouchable;
    return node < list.size() && list[node];
}

// At the right end of a row of the Tree: an eye and a lock, there while the mouse is on the row or they are on. true: the mouse is on them
bool App::drawTreeMarks(const SourceNode& node, ImVec2 rowMin, ImVec2 rowMax, bool hovered, float& left) {
    left = rowMax.x;
    if (node.kind == "board" || node.name.empty() || !m_sourceError.empty()) return false;
    const bool hidden = isHidden(node.name), locked = isLocked(node.name);
    if (!hovered && !hidden && !locked) return false;
    const float side = ImGui::GetFontSize() * 1.25f, y = (rowMin.y + rowMax.y - ImGui::GetFontSize()) * 0.5f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    left = rowMax.x - side * 2.0f;
    const bool on = hovered && mouse.x >= left;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const auto mark = [&](float x, bool active, const char* glyph, const char* letter) {
        if (!hovered && !active) return;
        const bool here = on && mouse.x >= x && mouse.x < x + side;
        draw.AddText(ImVec2(x, y), ImGui::GetColorU32(active || here ? ImGuiCol_Text : ImGuiCol_TextDisabled), iconFont ? glyph : letter);
    };
    mark(left, hidden, hidden ? kIconHidden : kIconShown, "H");
    mark(left + side, locked, locked ? kIconLocked : kIconUnlocked, "L");
    if (!on) return false;
    const bool lock = mouse.x >= left + side;
    ImGui::SetTooltip("%s", lock ? tr("Lock: the preview's mouse passes it by. Kept in art/ui/guides.txt") : tr("Hide in the preview, to get at what is behind it. The file and the game stay as they are"));
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) toggleMark(node.name, lock);
    return true;
}

// ---------------------------------------------------------------- Rulers and guides

const std::vector<float>& App::ownGuides(bool vertical) const {
    static const std::vector<float> none;
    const Work& w = work();
    const auto at = w.notes.find(m_file);
    return !w.rulers || at == w.notes.end() ? none : vertical ? at->second.down : at->second.across;
}

bool& App::rulersShown() { return work().rulers; }

void App::clearGuides() {
    ScreenNotes& n = work().notes[m_file];
    n.across.clear(), n.down.clear();
    saveNotes();
}

// Rulers along the panel's upper and left edge, in board units, and the guide lines. A drag out of a ruler makes a guide, one back onto it takes it
// away. true: the mouse is theirs
bool App::drawRulers(ImDrawList& draw, ImVec2 lo, ImVec2 hi, const std::function<ImVec2(float, float)>& toPanel, float x, float y, float scale, bool hovered) {
    Work& w = work();
    if (!w.rulers || m_interact) {
        w.guide = 0;
        return false;
    }
    const float d = form::dpi(), thick = std::floor(kRuler * d);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImU32 back = ImGui::GetColorU32(mkkit::gray(2)), line = ImGui::GetColorU32(mkkit::gray(8)), text = ImGui::GetColorU32(mkkit::gray(11)), own = IM_COL32(40, 190, 190, 255);
    ScreenNotes& notes = w.notes[m_file];
    const bool onTop = hovered && mouse.y < lo.y + thick, onLeft = hovered && mouse.x < lo.x + thick;
    const float reach = 3.0f * d;
    // The guide under the mouse
    int kind = 0;
    size_t index = 0;
    if (hovered && !w.guide && !onTop && !onLeft && m_drag == 0) {
        for (size_t i = 0; i < notes.down.size(); ++i)
            if (std::fabs(toPanel(notes.down[i], 0).x - mouse.x) <= reach) kind = 1, index = i;
        for (size_t i = 0; i < notes.across.size() && !kind; ++i)
            if (std::fabs(toPanel(0, notes.across[i]).y - mouse.y) <= reach) kind = 2, index = i;
    }
    bool mine = onTop || onLeft || kind || w.guide;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !(onTop && onLeft) && !w.guide) {
        if (onTop) w.guide = 2;
        else if (onLeft) w.guide = 1;
        else if (kind) { // taken off its place until it is let go
            std::vector<float>& list = kind == 1 ? notes.down : notes.across;
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
            w.guide = kind;
        }
    }
    if (w.guide) {
        const float step = ImGui::GetIO().KeyShift ? 10.0f : 1.0f;
        w.guideAt = std::round((w.guide == 1 ? x : y) / step) * step;
        const bool away = w.guide == 1 ? mouse.x < lo.x + thick : mouse.y < lo.y + thick;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!away) (w.guide == 1 ? notes.down : notes.across).push_back(w.guideAt);
            w.guide = 0;
            saveNotes();
        }
    }
    draw.PushClipRect(lo, hi, true);
    const auto guide = [&](bool vertical, float at, bool hot) {
        const ImVec2 p = toPanel(vertical ? at : 0.0f, vertical ? 0.0f : at);
        draw.AddLine(vertical ? ImVec2(p.x, lo.y) : ImVec2(lo.x, p.y), vertical ? ImVec2(p.x, hi.y) : ImVec2(hi.x, p.y), own, hot ? 2.0f * d : d);
        if (hot) draw.AddText(ImVec2(vertical ? p.x + 4.0f * d : lo.x + thick + 4.0f * d, vertical ? lo.y + thick + 2.0f * d : p.y + 2.0f * d), own, num(at).c_str());
    };
    for (size_t i = 0; i < notes.down.size(); ++i) guide(true, notes.down[i], kind == 1 && index == i);
    for (size_t i = 0; i < notes.across.size(); ++i) guide(false, notes.across[i], kind == 2 && index == i);
    if (w.guide) guide(w.guide == 1, w.guideAt, true);
    if (kind || w.guide) ImGui::SetMouseCursor((kind ? kind : w.guide) == 1 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    // The rulers over them: a number about every 70 pixels
    draw.AddRectFilled(lo, ImVec2(hi.x, lo.y + thick), back);
    draw.AddRectFilled(lo, ImVec2(lo.x + thick, hi.y), back);
    float step = 1.0f;
    for (const float s : {1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f})
        if (step = s; s * scale >= 70.0f * d) break;
    const ImVec2 zero = toPanel(0, 0);
    const float small = ImGui::GetFontSize() * 0.75f;
    ImFont* font = ImGui::GetFont();
    for (float v = std::floor((lo.x - zero.x) / scale / step) * step; zero.x + v * scale < hi.x; v += step) {
        const float px = std::floor(zero.x + v * scale);
        draw.AddLine(ImVec2(px, lo.y + thick * 0.4f), ImVec2(px, lo.y + thick), line);
        draw.AddText(font, small, ImVec2(px + 2.0f * d, lo.y + 1.0f * d), text, num(v).c_str());
        for (int i = 1; i < 5; ++i) draw.AddLine(ImVec2(px + step * scale * static_cast<float>(i) / 5.0f, lo.y + thick * 0.75f), ImVec2(px + step * scale * static_cast<float>(i) / 5.0f, lo.y + thick), line);
    }
    for (float v = std::floor((lo.y - zero.y) / scale / step) * step; zero.y + v * scale < hi.y; v += step) {
        const float py = std::floor(zero.y + v * scale);
        draw.AddLine(ImVec2(lo.x + thick * 0.4f, py), ImVec2(lo.x + thick, py), line);
        float ty = py + 1.0f * d;
        for (const char c : num(v)) { // one digit under the other
            const char one[2] = {c, 0};
            draw.AddText(font, small, ImVec2(lo.x + 2.0f * d, ty), text, one);
            ty += small * 0.8f;
        }
    }
    if (hovered) { // where the mouse is
        draw.AddLine(ImVec2(mouse.x, lo.y), ImVec2(mouse.x, lo.y + thick), ImGui::GetColorU32(form::accent()));
        draw.AddLine(ImVec2(lo.x, mouse.y), ImVec2(lo.x + thick, mouse.y), ImGui::GetColorU32(form::accent()));
    }
    draw.AddRectFilled(lo, ImVec2(lo.x + thick, lo.y + thick), back);
    draw.PopClipRect();
    if ((onTop || onLeft) && !w.guide && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) ImGui::SetTooltip("%s", tr("Drag a guide out of the ruler; back onto it takes it away"));
    return mine;
}

// ---------------------------------------------------------------- Click tests

void App::recordFrame(const FrameInput& input, double dt) {
    Work& w = work();
    if (w.recording) w.recorder.frame(input, *m_ui, m_screen, dt);
}

void App::startRecording() {
    if (m_screen == kNoScreen) return;
    Work& w = work();
    w.recording = true, w.naming = false;
    m_interact = true;
    m_ui->close(m_screen); // as it is when it opens
    m_screen = m_ui->open(m_file);
    textChanged();
    buildModel();
    w.recorder.start(m_file, static_cast<f32>(kResolutions[m_resolution].w), static_cast<f32>(kResolutions[m_resolution].h));
}

void App::toggleRecording() {
    Work& w = work();
    m_shell.dock.show("Tests");
    if (!w.recording) return startRecording();
    w.recording = false;
    w.naming = w.focusName = !w.recorder.test().steps.empty();
    w.name = screenStem(m_file);
}

void App::drawTests() {
    bool* open = m_shell.dock.panel("Tests"); // nullptr: closed
    if (!open) return;
    dockBeside("Problems");
    if (!ImGui::Begin(panelTitle(kIconTests, "Tests").c_str(), open) || m_project.empty()) {
        ImGui::End();
        return;
    }
    Work& w = work();
    if (m_time - w.testsTime > 2.0) w.testsTime = m_time, w.tests = uiTestNames(m_project);
    const float d = form::dpi();
    const auto run = [&](const std::string& name) {
        Work::Result& r = w.results[name];
        std::map<std::string, std::string> drafts;
        if (!m_file.empty()) drafts[m_file] = m_text;
        if (m_hasTheme) drafts[kThemeFile] = m_themeText;
        r.failures = runProjectTestFile(m_project, name, drafts);
        r.ran = true;
    };
    const auto openTest = [&](const std::string& name) {
        w.open = name;
        if (!readText(uiTestPath(m_project, name), w.text)) w.text.clear();
        w.saved = w.text;
    };
    const auto write = [&](const std::string& name, const std::string& text) {
        std::error_code ec;
        std::filesystem::create_directories(uiTestPath(m_project, name).parent_path(), ec);
        if (mkcontract::writeFile(mkcontract::utf8Of(uiTestPath(m_project, name)), text)) return true;
        notify(trf("Cannot write %s", utf8Of(uiTestPath(m_project, name)).c_str()), true);
        return false;
    };
    ImGui::BeginDisabled(w.tests.empty() || w.recording);
    if (iconButton(kIconPlay, tr("Run all tests")))
        for (const std::string& t : w.tests) run(t);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_screen == kNoScreen);
    if (iconButton(w.recording ? kIconStop : kIconRecord, w.recording ? tr("Stop recording") : tr("Record a test"), false, tr("Click through the screen in the preview: what you press and the actions it sends become a test"), w.recording)) toggleRecording();
    ImGui::EndDisabled();
    if (w.recording) {
        ImGui::SameLine();
        ImGui::TextColored(mkkit::warning(), "%s", trf("Recording: %d steps", static_cast<int>(w.recorder.test().steps.size())).c_str());
        const SourceNode* n = m_hasSelection ? findNode(m_source, m_selected) : nullptr;
        ImGui::SameLine();
        ImGui::BeginDisabled(!n || n->name.empty());
        if (ImGui::Button(tr("Expect the selected node"))) {
            const std::string text = m_ui->textOf(m_screen, n->name);
            w.recorder.expect(n->kind == "text" && text.find('\n') == std::string::npos ? "text " + n->name + " " + text : "visible " + n->name);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("Select it in the Tree. The test then fails when it is gone or says something else"));
    }
    if (w.naming) {
        ImGui::SetNextItemWidth(200.0f * d);
        if (std::exchange(w.focusName, false)) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##name", tr("Name of the test"), w.name.data(), w.name.capacity() + 1, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue, stringCallback, &w.name);
        const bool plain = !w.name.empty() && std::all_of(w.name.begin(), w.name.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '/'; }) && w.name.front() != '/' && w.name.back() != '/';
        const bool taken = std::find(w.tests.begin(), w.tests.end(), w.name) != w.tests.end();
        ImGui::SameLine();
        ImGui::BeginDisabled(!plain || taken);
        if ((ImGui::Button(tr("Save")) || enter) && plain && !taken) {
            UiTest t = w.recorder.test();
            t.values = m_everythingOn ? std::string() : m_valueSet;
            if (m_language != gameLanguage(m_project, m_languages)) t.language = m_language;
            if (write(w.name, writeUiTest(t))) {
                w.naming = false;
                w.tests = uiTestNames(m_project);
                openTest(w.name);
                run(w.name);
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Discard"))) w.naming = false;
        if (taken) ImGui::TextColored(mkkit::warning(), "%s", tr("There is a test of that name"));
    }
    if (w.tests.empty() && !w.recording && !w.naming) mkkit::emptyState(tr("No tests yet: press Record and click through a screen"));
    const float listWidth = std::max(160.0f * d, ImGui::GetContentRegionAvail().x * 0.35f);
    std::string gone;
    if (!w.tests.empty() && ImGui::BeginChild("##tests", ImVec2(listWidth, 0), ImGuiChildFlags_ResizeX)) {
        for (const std::string& t : w.tests) {
            const auto r = w.results.find(t);
            const bool ran = r != w.results.end() && r->second.ran, ok = ran && r->second.failures.empty();
            if (mkkit::listRow({.id = t.c_str(), .name = t, .detail = {}, .state = !ran ? std::string() : ok ? tr("ok") : tr("fails"), .stateColor = ran && !ok ? mkkit::danger() : ImVec4(0, 0, 0, 0),
                                .picture = {}, .selected = t == w.open, .unsaved = t == w.open && w.text != w.saved}))
                openTest(t);
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem(tr("Run"))) run(t);
                if (ImGui::MenuItem(tr("Delete"))) gone = t;
                ImGui::EndPopup();
            }
        }
    }
    if (!w.tests.empty()) ImGui::EndChild();
    if (!gone.empty()) {
        std::error_code ec;
        std::filesystem::remove(uiTestPath(m_project, gone), ec);
        w.results.erase(gone);
        if (w.open == gone) w.open.clear();
        w.testsTime = -10.0;
    }
    if (!w.open.empty() && !w.tests.empty()) {
        ImGui::SameLine();
        ImGui::BeginChild("##test");
        if (iconButton(kIconPlay, tr("Run"))) {
            if (w.text != w.saved && write(w.open, w.text)) w.saved = w.text;
            run(w.open);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(w.text == w.saved);
        if (ImGui::Button(tr("Save")) && write(w.open, w.text)) w.saved = w.text;
        ImGui::EndDisabled();
        if (const auto r = w.results.find(w.open); r != w.results.end() && r->second.ran) {
            if (r->second.failures.empty()) ImGui::SameLine(), ImGui::TextDisabled("%s", tr("ok"));
            for (const UiTestFailure& f : r->second.failures)
                ImGui::TextColored(mkkit::danger(), "%s", (f.line ? trf("line %d: %s", static_cast<int>(f.line), f.text.c_str()) : f.text).c_str());
        }
        inputMultiline("##steps", w.text, ImVec2(-1, -1));
        ImGui::EndChild();
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Unsaved edits in the running game

bool& App::liveEdits() { return work().live; }

void App::sendEdits() {
    if (m_userDir.empty()) return; // a run for a picture or a test talks to nobody
    Work& w = work();
    mkcontract::live::Preview::Texts texts;
    if (w.live && !m_project.empty()) {
        if (!m_file.empty() && m_text != m_savedText) { // a text with an open end isn't shown: the last whole one stays
            if (m_sourceError.empty()) texts[m_file] = m_text;
            else if (const auto last = w.sent.find(m_file); last != w.sent.end()) texts[m_file] = last->second;
        }
        if (themeDirty()) texts[kThemeFile] = m_themeText;
    }
    if (texts == w.sent) return;
    w.sent = texts;
    w.preview.want(m_project, std::move(texts));
}

void App::drawLiveEdits() {
    Work& w = work();
    checkbox(tr("Show unsaved edits in the game"), &w.live);
    ImGui::SetItemTooltip("%s", tr("The running game draws the screen and the theme as they are here, without saving. Closing MkUI or saving puts it back on its files"));
    if (!w.live || w.sent.empty()) return;
    const mkcontract::live::Preview::Report r = w.preview.report();
    if (!r.error.empty()) ImGui::TextColored(mkkit::warning(), "%s", trf("The game didn't take it: %s", r.error.c_str()).c_str());
    else if (r.games > r.taken) ImGui::TextDisabled("%s", trf("Your edits are shown in %d", r.games - r.taken).c_str());
    if (r.taken) ImGui::TextColored(mkkit::warning(), "%s", tr("Another tool shows its own version of this file there"));
    if (r.old) ImGui::TextColored(mkkit::warning(), "%s", tr("A running game's engine is too old to show them"));
}

} // namespace mkui::tool
