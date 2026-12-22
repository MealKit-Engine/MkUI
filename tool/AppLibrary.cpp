// MkUI window: widget Library, components and screens.
#include "AppShared.h"

namespace mkui::tool {
namespace {

// Where a new node may go inside: the board, or a frame with a layout that isn't itself a widget (a button, a toggle row, a text
// box). Anything else gets the node beside it, so Button twice gives two buttons, not a button in a button
bool isContainer(const SourceNode& n, const Document& doc, const Theme& theme) {
    if (n.kind == "board") return true;
    std::string v;
    auto get = [&](const SourceNode& at, const char* key, std::string& out) { return getStyledProperty(at, key, doc, theme, out); };
    if (n.kind != "frame" || !get(n, "layout", v)) return false;
    for (const char* w : {"button", "toggle", "slider", "select", "list"})
        if (get(n, w, v)) return false;
    for (const SourceNode& c : n.children)
        for (const char* w : {"toggle", "textInput", "widthRatio", "select"})
            if (get(c, w, v)) return false;
    return true;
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
    if (m_source.root.children.empty() || !m_sourceError.empty() || m_source.exported) return;
    // Names unique in the file, the subtree's own names included
    struct Rename {
        const Source& source;
        std::vector<std::string> taken;
        void run(SourceNode& n) {
            std::string name = uniqueName(source, n.name);
            for (int k = 2; std::find(taken.begin(), taken.end(), name) != taken.end(); ++k) name = uniqueName(source, n.name + std::to_string(k));
            taken.push_back(name);
            n.name = name;
            for (SourceNode& c : n.children) run(c);
        }
    } rename{m_source, {}};
    rename.run(node);
    Path into;
    u32 at = 0xFFFFFFFFu;
    if (parent) {
        const SourceNode* p = findNode(m_source, *parent);
        if (!p) return;
        std::string layout;
        if (pos && !getStyledProperty(*p, "layout", m_doc, m_theme, layout)) // free layout: where it was dropped
            setProperty(node, "pos", std::to_string(static_cast<int>(std::lround(pos[0]))) + " " + std::to_string(static_cast<int>(std::lround(pos[1]))));
        into = *parent;
    } else if (m_hasSelection) {
        const SourceNode* sel = findNode(m_source, m_selected);
        if (sel && isContainer(*sel, m_doc, m_theme)) into = m_selected;
        else if (!m_selected.empty()) {
            into.assign(m_selected.begin(), m_selected.end() - 1);
            at = m_selected.back() + 1;
        }
    }
    snapshot();
    m_selected = addNode(m_source, into, at, std::move(node));
    m_hasSelection = true;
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
    std::ofstream out(file, std::ios::binary);
    out << writeSource(component);
    if (!out) {
        notify(trf("Cannot write %s", asset.c_str()), true);
        m_text = before;
        textChanged();
        return false;
    }
    out.close();
    m_history.push(before);
    sourceEdited();
    scanFiles();
    notify(trf("Component %s (save the screen to keep the use)", asset.c_str()));
    return true;
}

bool App::newScreen(const std::string& name) {
    if (m_text != m_savedText) {
        notify(tr("Save the open screen first"), true);
        return false;
    }
    const std::string asset = "ui/" + name + ".ui";
    const std::filesystem::path file = m_host.assets / pathOf(asset);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        notify(trf("%s exists already", asset.c_str()), true);
        return false;
    }
    std::ofstream out(file, std::ios::binary);
    out << "# MkUI screen: " << name << "\n@format ui 1\nboard " << name << " 1920 1080\n";
    if (!out) {
        notify(trf("Cannot write %s", asset.c_str()), true);
        return false;
    }
    out.close();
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
    const float width = ImGui::GetContentRegionAvail().x;
    const float button = std::max(90.0f, (width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
    int column = 0;
    for (const Widget& w : kWidgets) {
        if (column++ % 2 && width >= button * 2) ImGui::SameLine();
        if (ImGui::Button(tr(w.label), ImVec2(button, 0))) {
            SourceNode n;
            if (parseNodeText(w.text, n)) insertNode(std::move(n));
        }
        if (ImGui::BeginDragDropSource()) { // or drag it onto the preview
            const int index = static_cast<int>(&w - kWidgets);
            ImGui::SetDragDropPayload("MKUI_WIDGET", &index, sizeof index);
            ImGui::Text("%s", tr(w.label));
            ImGui::EndDragDropSource();
        }
        ImGui::SetItemTooltip(tr("%s (click: add to the selection, drag: drop on the preview)"), tr(w.tooltip));
    }
    ImGui::Spacing();
    ImGui::TextDisabled(tr("Components (ui/components)"));
    bool any = false;
    for (const std::string& f : m_files) {
        if (f.rfind("ui/components/", 0) != 0 || f == m_file) continue;
        any = true;
        const std::string base = utf8Of(pathOf(f).stem());
        if (ImGui::Selectable(base.c_str())) {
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

void App::drawNameDialog() {
    if (m_nameDialog) {
        ImGui::OpenPopup("###name");
        if (m_nameDialog == 2 && m_hasSelection)
            if (const SourceNode* n = findNode(m_source, m_selected)) std::snprintf(m_nameInput, sizeof m_nameInput, "%s", n->name.c_str());
        if (m_nameDialog != 2) m_nameInput[0] = 0;
    }
    static int kind = 0;
    if (m_nameDialog) kind = m_nameDialog, m_nameDialog = 0;
    if (!ImGui::BeginPopupModal((std::string(tr("Name")) + "###name").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(kind == 1   ? tr("New screen in assets/ui/ (letters, digits, _ and -)")
                           : kind == 2 ? tr("Component file in assets/ui/components/")
                                       : tr("A situation this screen is seen in, like tagger or paused: starts as a copy of the values shown now"));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText("##name", m_nameInput, sizeof m_nameInput, ImGuiInputTextFlags_EnterReturnsTrue);
    const bool ok = validName(m_nameInput);
    ImGui::BeginDisabled(!ok);
    if (mkkit::actionButton(kIconAdd, tr("Create"), {.primary = true, .iconFont = iconFont}) || (enter && ok)) {
        if (kind == 1) newScreen(m_nameInput);
        else if (kind == 2) makeComponent(m_nameInput);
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
