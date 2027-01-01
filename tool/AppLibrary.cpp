// MkUI window: widget Library, components and screens.
#include "AppShared.h"

#include <mkcontract/Files.h>

namespace mkui::tool {

namespace detail {
// Where a new node may go inside: the board, or a frame with a layout that isn't itself a widget (a button, a toggle row, a text
// box). Anything else gets the node beside it, so Button twice gives two buttons, not a button in a button
bool isContainer(const SourceNode& n, const Document& doc, const Theme& theme) {
    if (n.kind == "board") return true;
    std::string v;
    auto get = [&](const SourceNode& at, const char* key, std::string& out) { return getStyledProperty(at, key, doc, theme, out); };
    if (n.kind != "frame" || !get(n, "layout", v)) return false;
    for (const char* w : {"button", "toggle", "slider", "select", "list", "radio", "step", "pad", "typeKey"})
        if (get(n, w, v)) return false;
    for (const SourceNode& c : n.children)
        for (const char* w : {"toggle", "textInput", "widthRatio", "select"})
            if (get(c, w, v)) return false;
    return true;
}
} // namespace detail

namespace {

// What a new screen can start as. Plain colors, like the Library's widgets, so any theme takes them. $S stands for the screen's name
struct Start {
    const char* id;    // as --drive names it
    const char* label; // trn text
    std::string text;  // the board's lines
};

std::string indented(const std::string& lines, int by) {
    std::string out, line;
    for (std::istringstream in(lines); std::getline(in, line);) out += std::string(static_cast<size_t>(by), ' ') + line + "\n";
    return out;
}

std::string button(const char* name, const char* label) {
    return std::string("frame ") + name + "\n  size 360 72\n  layout row\n  justify center\n  align center\n  fill #3B6FE0\n  radius 10\n  button $S." + name +
           "\n  on hover fill #5585F0\n  on pressed fill #2C58B8\n  on focus stroke 3 #FFFFFF\n  text " + name + "Label\n    content " + label + "\n    fontSize 28\n    color #FFFFFF\n  end\nend\n";
}

std::string heading(const char* words) {
    return std::string("text heading\n  size hug hug\n  content ") + words + "\n  fontSize 56\n  color #FFFFFF\nend\n";
}

// A column in the middle of the screen
std::string column(const char* name, int w, int h, const std::string& inside) {
    return std::string("frame ") + name + "\n  pos " + std::to_string((1920 - w) / 2) + " " + std::to_string((1080 - h) / 2) + "\n  size " + std::to_string(w) + " " + std::to_string(h) +
           "\n  constraints center center\n  layout column\n  align center\n  justify center\n  gap 20\n" + indented(inside, 2) + "end\n";
}

std::vector<Start> starts() {
    const std::string menu = "fill #10141CFF\nnavigation\nfirstFocus play\n" +
                             column("menu", 480, 560, heading("Game title") + button("play", "Play") + button("settings", "Settings") + button("quit", "Quit"));
    const std::string hud =
        "safeArea\nframe healthBar\n  pos 48 48\n  size 420 28\n  radius 14\n  fill #FFFFFF26\n  clip\n  frame healthFill\n    size fill fill\n    widthRatio health\n    radius 14\n    fill #4CC38A\n  end\nend\n"
        "text score\n  pos 1572 48\n  size 300 48\n  constraints right top\n  content {score}\n  fontSize 40\n  textAlign right\n  color #FFFFFF\nend\n";
    const std::string slider = "frame volume\n  size 360 28\n  radius 14\n  fill #FFFFFF26\n  slider volume 0 1 0.05\n  label Volume\n  on focus stroke 3 #FFFFFF\n"
                               "  frame volumeFill\n    size fill fill\n    widthRatio volume\n    radius 14\n    fill #3B6FE0\n  end\n  frame volumeThumb\n    size 28 28\n    radius 14\n    fill #FFFFFF\n    thumb\n  end\nend\n";
    const std::string settings = "fill #10141CFF\nnavigation\nfirstFocus volume\nback $S.back\n" +
                                 column("settings", 520, 480, heading("Settings") + "text volumeName\n  size hug hug\n  content Volume\n  fontSize 26\n  color #FFFFFF\nend\n" + slider + button("back", "Back"));
    const std::string list = "fill #10141CFF\nnavigation\nback $S.back\n" +
                             column("page", 640, 800, heading("Items") +
                                    "frame scrollArea\n  size 640 560\n  scroll\n  frame rows\n    size fill hug\n    layout column\n    gap 8\n    list items\n"
                                    "    frame row\n      size fill 64\n      layout row\n      align center\n      padding 0 20\n      radius 8\n      fill #FFFFFF14\n      button $S.pick\n      on hover fill #FFFFFF26\n      on focus stroke 3 #FFFFFF\n"
                                    "      text rowName\n        content {name}\n        fontSize 26\n        color #FFFFFF\n      end\n    end\n  end\nend\n" +
                                    button("back", "Back"));
    return {{"blank", trn("Blank"), ""}, {"menu", trn("Main menu"), menu}, {"hud", trn("HUD (health and score)"), hud},
            {"settings", trn("Settings"), settings}, {"list", trn("List"), list}};
}

bool validName(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}

} // namespace

// A library item dropped on the preview: into the deepest container under the mouse (or the board), at the mouse in free layouts
void App::dropNode(SourceNode node, float lx, float ly) {
    if (m_screen == kNoScreen || m_docPaths.empty()) return;
    const std::vector<NodeBox> boxes = m_ui->boxes(m_screen);
    const NodeBox* best = nullptr;
    for (const NodeBox& b : boxes) {
        if (!b.visible || b.node >= m_docPaths.size() || lx < b.x || ly < b.y || lx >= b.x + b.w || ly >= b.y + b.h) continue;
        const SourceNode* n = findNode(m_source, m_docPaths[b.node]);
        if (!n || !isContainer(*n, m_doc, m_theme)) continue;
        if (!best || b.depth >= best->depth) best = &b;
    }
    const Path parent = best ? m_docPaths[best->node] : Path{};
    const float at[2] = {lx - (best ? best->x : 0.0f), ly - (best ? best->y : 0.0f)};
    insertNode(std::move(node), &parent, at);
}

void App::insertNode(SourceNode node, const Path* parent, const float* pos) {
    std::vector<SourceNode> one;
    one.push_back(std::move(node));
    insertNodes(std::move(one), parent, pos);
}

void App::insertNodes(std::vector<SourceNode> nodes, const Path* parent, const float* pos, const std::vector<SourceItem>* pasted) {
    if (nodes.empty() || m_source.root.children.empty() || !m_sourceError.empty() || m_source.exported) return;
    const SourceNode* selected = m_hasSelection ? findNode(m_source, m_selected) : nullptr;
    const bool beside = pasted && selected && writeNodeText(*selected) == writeNodeText(nodes.back()); // copy and paste without selecting another place
    makeNamesUnique(m_source, nodes);
    if (!pasted) { // a new button sends an action of its own, so that game code can tell them apart
        const std::string screen = utf8Of(pathOf(m_file).stem());
        const auto name = [&](const auto& self, SourceNode& n) -> void {
            std::string action;
            if (getProperty(n, "button", action) && action == "confirm") setProperty(n, "button", screen + "." + n.name);
            for (SourceNode& c : n.children) self(self, c);
        };
        for (SourceNode& n : nodes) name(name, n);
    }
    Path into;
    u32 at = 0xFFFFFFFFu;
    if (parent) {
        const SourceNode* p = findNode(m_source, *parent);
        if (!p) return;
        std::string layout;
        if (pos && !getStyledProperty(*p, "layout", m_doc, m_theme, layout)) // free layout: where it was dropped
            setProperty(nodes[0], "pos", wholePair(pos[0], pos[1]));
        into = *parent;
    } else if (selected) {
        if (m_also.empty() && !beside && isContainer(*selected, m_doc, m_theme)) into = m_selected;
        else if (!m_selected.empty()) {
            const std::vector<Path> all = selectedNodes();
            const Path& last = all.back();
            into.assign(last.begin(), last.end() - 1);
            at = last.back() + 1;
        }
    }
    std::string value;
    const SourceNode* target = findNode(m_source, into);
    if (pasted && target && !getStyledProperty(*target, "layout", m_doc, m_theme, value)) { // moved along until none covers a node that is there
        const auto place = [&](const SourceNode& n) {
            const std::vector<float> v = getStyledProperty(n, "pos", m_doc, m_theme, value) ? numbers(value) : std::vector<float>{0.0f, 0.0f};
            return v.size() == 2 ? v : std::vector<float>{};
        };
        std::vector<std::vector<float>> taken, own;
        for (const SourceNode& c : target->children) taken.push_back(place(c));
        for (const SourceNode& n : nodes) own.push_back(place(n));
        float shift = 0.0f;
        const auto covers = [&] {
            for (const std::vector<float>& o : own)
                for (const std::vector<float>& t : taken)
                    if (!o.empty() && !t.empty() && std::fabs(o[0] + shift - t[0]) < 1.0f && std::fabs(o[1] + shift - t[1]) < 1.0f) return true;
            return false;
        };
        while (covers()) shift += 20.0f;
        for (size_t i = 0; shift > 0.0f && i < nodes.size(); ++i)
            if (!own[i].empty()) setProperty(nodes[i], "pos", wholePair(own[i][0] + shift, own[i][1] + shift));
    }
    if (pasted && target && getStyledProperty(*target, "layout", m_doc, m_theme, value)) // the layout places them now
        for (SourceNode& n : nodes)
            if (!getStyledProperty(n, "absolute", m_doc, m_theme, value)) removeProperty(n, "pos");
    snapshot();
    if (pasted) addBlocks(m_source, *pasted, &m_theme);
    std::vector<Path> made;
    for (SourceNode& n : nodes) {
        made.push_back(addNode(m_source, into, at, std::move(n)));
        if (at != 0xFFFFFFFFu) ++at;
    }
    selectAll(std::move(made));
    sourceEdited();
}

bool App::makeComponent(const std::string& name) {
    const SourceNode* n = m_hasSelection ? findNode(m_source, m_selected) : nullptr;
    NodeBox b{};
    if (!n || n->kind != "frame" || m_selected.empty() || !selectedBox(b)) return false;
    const std::string asset = "ui/components/" + name + ".ui";
    const std::filesystem::path file = m_host.assets / pathOf(asset);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        notify(trf("%s exists already", asset.c_str()), true);
        return false;
    }
    const std::string before = m_text;
    Source component;
    if (!extractComponent(m_source, m_selected, name, asset, static_cast<i32>(b.w + 0.5f), static_cast<i32>(b.h + 0.5f), component)) {
        notify(tr("Only a frame can become a component"), true);
        textChanged(); // m_source back from the text
        return false;
    }
    std::filesystem::create_directories(file.parent_path(), ec);
    if (!mkcontract::writeFile(mkcontract::utf8Of(file), writeSource(component))) {
        notify(trf("Cannot write %s", asset.c_str()), true);
        m_text = before;
        textChanged();
        return false;
    }
    pushUndo(before);
    sourceEdited();
    scanFiles();
    notify(trf("Component %s (save the screen to keep the use)", asset.c_str()));
    return true;
}

bool App::newScreen(const std::string& name) {
    const std::string asset = "ui/" + name + ".ui";
    const std::filesystem::path file = m_host.assets / pathOf(asset);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        notify(trf("%s exists already", asset.c_str()), true);
        return false;
    }
    if (lacksFonts()) addStarterFiles(); // or the labels of a new menu are blank until the warning is found
    const std::vector<Start> all = starts();
    std::string lines = all[static_cast<size_t>(std::clamp(m_startAs, 0, static_cast<int>(all.size()) - 1))].text;
    for (size_t at = 0; (at = lines.find("$S", at)) != std::string::npos;) lines.replace(at, 2, name);
    if (!mkcontract::writeFile(mkcontract::utf8Of(file), "# MkUI screen: " + name + "\n" + uiFormatLine() + "\nboard " + name + " 1920 1080\n" + indented(lines, 2) + "end\n")) {
        notify(trf("Cannot write %s", asset.c_str()), true);
        return false;
    }
    scanFiles();
    return openFile(asset);
}

void App::drawLibrary() {
    bool* open = m_shell.dock.panel("Library"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconLibrary, "Library").c_str(), open);
    const bool editable = !m_file.empty() && m_sourceError.empty() && !m_source.exported;
    ImGui::BeginDisabled(!editable);
    ImGui::TextDisabled(tr("Widgets"));
    // Tiles: the picture, the name under it (on two lines where the panel is narrow)
    const float width = ImGui::GetContentRegionAvail().x, scale = ImGui::GetStyle().FontScaleDpi, gap = 4.0f * scale;
    const int columns = std::max(1, static_cast<int>((width + gap) / (76.0f * scale + gap)));
    const float side = 34.0f * scale, pad = 6.0f * scale;
    int column = 0;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    ImGui::PushFont(nullptr, mkkit::tokens::kCaption);
    const float line = ImGui::GetTextLineHeight();
    const float across = std::floor((width - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns)), room = across - 4.0f * scale;
    ImVec2 tile(across, 0.0f);
    for (const Widget& w : kWidgets) {
        if (column++ % columns) ImGui::SameLine();
        else { // a row is as high as its names need
            const Widget* last = &w + std::min<std::ptrdiff_t>(columns, std::end(kWidgets) - &w);
            tile.y = pad * 2.5f + side + line * (std::any_of(&w, last, [&](const Widget& o) { return ImGui::CalcTextSize(tr(o.label)).x > room; }) ? 2.0f : 1.0f);
        }
        ImGui::PushID(w.label);
        const bool pressed = ImGui::Button("##tile", tile);
        ImGui::PopID();
        const ImVec2 min = ImGui::GetItemRectMin();
        drawWidgetIcon(ImGui::GetWindowDrawList(), w.icon, ImVec2(min.x + (tile.x - side) * 0.5f, min.y + pad), side);
        float y = min.y + pad * 1.5f + side;
        const char* text = tr(w.label);
        const char* end = text + std::strlen(text);
        for (int i = 0; i < 2 && text < end; ++i, y += line) {
            const char* stop = i ? end : ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize(), text, end, room);
            if (stop == text) stop = end;
            const float w0 = ImGui::CalcTextSize(text, stop).x;
            ImGui::RenderTextClipped(ImVec2(min.x + std::max(0.0f, (tile.x - w0) * 0.5f), y), ImVec2(min.x + tile.x, y + line), text, stop, nullptr);
            for (text = stop; text < end && *text == ' ';) ++text;
        }
        if (pressed) {
            SourceNode n;
            if (parseNodeText(w.text, n)) insertNode(std::move(n));
        }
        if (ImGui::BeginDragDropSource()) { // or drag it onto the preview
            const int index = static_cast<int>(&w - kWidgets);
            ImGui::SetDragDropPayload("MKUI_WIDGET", &index, sizeof index);
            ImGui::Text("%s%s", iconRoom().c_str(), tr(w.label));
            drawWidgetIcon(ImGui::GetWindowDrawList(), w.icon, ImGui::GetItemRectMin(), ImGui::GetFontSize());
            ImGui::EndDragDropSource();
        }
        ImGui::PushFont(nullptr, mkkit::tokens::kBody);
        ImGui::SetItemTooltip(tr("%s (click: add to the selection, drag: drop on the preview)"), tr(w.tooltip));
        ImGui::PopFont();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::Spacing();
    ImGui::TextDisabled(tr("Components (ui/components)"));
    bool any = false;
    for (const std::string& f : m_files) {
        if (f.rfind("ui/components/", 0) != 0 || f == m_file) continue;
        any = true;
        const std::string base = utf8Of(pathOf(f).stem());
        const bool picked = ImGui::Selectable((iconRoom() + base).c_str());
        drawWidgetIcon(ImGui::GetWindowDrawList(), WidgetIcon::Component, ImVec2(ImGui::GetItemRectMin().x + ImGui::GetStyle().ItemSpacing.x * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y - ImGui::GetFontSize()) * 0.5f), ImGui::GetFontSize());
        if (picked) {
            SourceNode n;
            n.kind = "use";
            n.name = base;
            n.args = f;
            insertNode(std::move(n));
        }
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("MKUI_COMPONENT", f.data(), f.size());
            ImGui::Text("%s", base.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::SetItemTooltip(tr("Adds \"use %s %s\": the component's look, placed here"), base.c_str(), f.c_str());
    }
    if (!any) ImGui::TextDisabled(tr("  none yet: select a frame, then Make component"));
    ImGui::EndDisabled();
    ImGui::End();
}

bool App::startNewScreenAs(const std::string& id) {
    const std::vector<Start> all = starts();
    for (size_t i = 0; i < all.size(); ++i)
        if (id == all[i].id) return m_startAs = static_cast<int>(i), true;
    return false;
}

void App::drawNameDialog() {
    if (m_nameDialog) {
        ImGui::OpenPopup("###name");
        if (m_nameDialog == 2 && m_hasSelection)
            if (const SourceNode* n = findNode(m_source, m_selected)) std::snprintf(m_nameInput, sizeof m_nameInput, "%s", n->name.c_str());
        if (m_nameDialog != 2) m_nameInput[0] = 0;
        if (m_nameDialog == 5) std::snprintf(m_nameInput, sizeof m_nameInput, "%s", m_renameFrom.c_str());
    }
    static int kind = 0;
    if (m_nameDialog) kind = m_nameDialog, m_nameDialog = 0;
    if (!ImGui::BeginPopupModal((std::string(tr("Name")) + "###name").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(kind == 1   ? tr("New screen in assets/ui/ (letters, digits, _ and -)")
                           : kind == 2 ? tr("Component file in assets/ui/components/")
                           : kind == 4 ? tr("Name in the theme (letters, digits, _ - and .)")
                           : kind == 5 ? tr("The new name is written in the theme and in every screen that uses it, and those files are saved")
                                       : tr("A situation this screen is seen in, like tagger or paused: starts as a copy of the values shown now"));
    if (kind == 1) {
        const std::vector<Start> all = starts();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(1); // the name, not this
        ImGui::TextUnformatted(tr("Start from"));
        ImGui::SameLine();
        if (ImGui::BeginCombo("##start", tr(all[static_cast<size_t>(m_startAs)].label))) {
            for (size_t i = 0; i < all.size(); ++i)
                if (ImGui::Selectable(tr(all[i].label), static_cast<int>(i) == m_startAs)) m_startAs = static_cast<int>(i);
            ImGui::EndCombo();
        }
    } else if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText("##name", m_nameInput, sizeof m_nameInput, ImGuiInputTextFlags_EnterReturnsTrue);
    bool ok = kind >= 4 ? validThemeName(m_nameInput) : validName(m_nameInput);
    // a Korean name or a space only greyed Create out, with no word why
    if (!ok && m_nameInput[0]) ImGui::TextColored(mkkit::warning(), "%s", tr(kind >= 4 ? "Use English letters, digits, _ - and . only" : "Use English letters, digits, _ and - only"));
    if (kind >= 4 && ok && themeNameTaken(m_themeEntries, m_nameKind, m_nameInput)) {
        ok = false;
        if (kind == 4 || m_renameFrom != m_nameInput) ImGui::TextColored(mkkit::warning(), "%s", tr("The theme has this name already"));
    }
    if (kind == 5 && unsaved()) {
        ok = false;
        ImGui::TextColored(mkkit::warning(), "%s", tr("Save your edits first (Ctrl+S)"));
    }
    ImGui::BeginDisabled(!ok);
    if (mkkit::actionButton(kind == 5 ? kIconEdit : kIconAdd, kind == 5 ? tr("Rename") : tr("Create"), {.primary = true, .iconFont = iconFont}) || (enter && ok)) {
        if (kind == 1) newScreen(m_nameInput);
        else if (kind == 2) makeComponent(m_nameInput);
        else if (kind == 4) addTheme(m_nameKind, m_nameInput);
        else if (kind == 5) renameTheme(m_nameKind, m_renameFrom, m_nameInput);
        else newValueSet(m_nameInput);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- Fake view-model values

// The screen has no view model type here, so the fields come from the screen itself: every binding, {field} in texts and
// widget fields, with a kind guessed from where it's used. Fields under a list node belong to its rows (the runtime gives each
// row its own model). Values live in <project>/art/ui/samples/<screen>.values ("key = value" lines, not shipped)

} // namespace mkui::tool
