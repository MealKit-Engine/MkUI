// MkUI window: Inspector, Properties, Source text, Problems, unsaved dialog.
#include "AppShared.h"
#include <mkkit/Style.h>

namespace mkui::tool {

// Returns true if node changed (the caller writes it back into the text once)
bool App::drawInspector(SourceNode& node) {
    bool changed = false;
    std::string value;
    auto set = [&](const char* key, const std::string& v) { setProperty(node, key, v), changed = true; };
    auto unset = [&](const char* key) { changed |= removeProperty(node, key); };
    // What the node ends up with (its styles under its own lines). set and unset only touch its own lines
    auto get = [&](const SourceNode& n, const char* key, std::string& v) { return getStyledProperty(n, key, m_doc, m_theme, v); };
    auto combo = [&](const char* label, const char* key, const char* const* options, size_t count) {
        std::string v;
        const bool has = get(node, key, v);
        form::label(label);
        if (ImGui::BeginCombo((std::string("##") + key).c_str(), has ? v.c_str() : tr("(default)"))) {
            if (ImGui::Selectable(tr("(default)"), !has) && has) unset(key);
            for (size_t i = 0; i < count; ++i)
                if (ImGui::Selectable(options[i], has && v == options[i])) set(key, options[i]);
            ImGui::EndCombo();
        }
    };
    auto number = [&](const char* label, const char* key, float fallback, float speed, float lo, float hi, const char* format) {
        std::string v;
        const bool has = get(node, key, v);
        std::vector<float> n = has ? numbers(v) : std::vector<float>{fallback};
        form::label(label);
        if (n.size() != 1) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s %s", key, v.c_str()); // a $token or a binding word
            return;
        }
        if (ImGui::DragFloat((std::string("##") + key).c_str(), &n[0], speed, lo, hi, format, ImGuiSliderFlags_AlwaysClamp)) set(key, num(n[0]));
    };
    NodeBox drawn{};
    const bool hasBox = selectedBox(drawn);
    std::string parentLayout;
    bool placedByLayout = false;
    if (!m_selected.empty()) {
        const Path up(m_selected.begin(), m_selected.end() - 1);
        if (const SourceNode* p = findNode(m_source, up)) placedByLayout = get(*p, "layout", parentLayout);
    }

    // ---- Layout: position, size modes, anchors
    form::section(tr("Layout"));
    if (placedByLayout) ImGui::TextDisabled(tr("Placed by the parent's layout (%s)"), words(parentLayout).empty() ? "" : words(parentLayout)[0].c_str());
    else if (node.kind != "board") {
        std::vector<float> pos = get(node, "pos", value) ? numbers(value) : std::vector<float>{0.0f, 0.0f};
        if (pos.size() == 2) {
            form::label(tr("Position"));
            if (ImGui::DragFloat2("##pos", pos.data(), 1.0f, 0.0f, 0.0f, "%.0f")) set("pos", num(std::round(pos[0])) + " " + num(std::round(pos[1])));
        }
    }
    if (node.kind != "board" && (node.kind != "use" || get(node, "size", value))) {
        std::vector<std::string> parts = get(node, "size", value) ? words(value) : std::vector<std::string>{};
        const bool text = node.kind == "text";
        if (parts.size() != 2)
            parts = {text ? "hug" : num(hasBox ? std::round(drawn.w) : 100.0f), text ? "hug" : num(hasBox ? std::round(drawn.h) : 100.0f)};
        const char* modes[] = {tr("Fixed"), tr("Fit content"), tr("Fill")};
        const char* tips[] = {tr("A set number of units"), tr("As large as its children or text (hug)"), tr("Takes the room left in the parent's layout (fill)")};
        bool sizeChanged = false;
        for (int axis = 0; axis < 2; ++axis) {
            ImGui::PushID(axis);
            std::string& p = parts[static_cast<size_t>(axis)];
            const int mode = p == "hug" ? 1 : p == "fill" ? 2 : 0;
            const float full = form::label(axis == 0 ? tr("Width") : tr("Height"));
            ImGui::SetNextItemWidth(mode == 0 ? full * 0.5f : full);
            if (ImGui::BeginCombo("##mode", modes[mode])) {
                for (int m = 0; m < 3; ++m) {
                    if (ImGui::Selectable(modes[m], m == mode) && m != mode) {
                        p = m == 1 ? "hug" : m == 2 ? "fill" : num(std::round(hasBox ? (axis == 0 ? drawn.w : drawn.h) : 100.0f));
                        sizeChanged = true;
                    }
                    ImGui::SetItemTooltip("%s", tips[m]);
                }
                ImGui::EndCombo();
            }
            if (mode == 0) {
                ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::SetNextItemWidth(full * 0.5f - ImGui::GetStyle().ItemInnerSpacing.x);
                float v = 0;
                if (!isNumber(p, v)) {
                    ImGui::TextDisabled("%s", p.c_str());
                } else if (ImGui::DragFloat("##size", &v, 1.0f, 0.0f, 100000.0f, "%.0f")) {
                    p = num(std::round(v));
                    sizeChanged = true;
                }
            }
            ImGui::PopID();
        }
        if (sizeChanged) set("size", parts[0] + " " + parts[1]);
    }
    if (!placedByLayout && node.kind != "board") {
        // Anchor: 3x3 grid (which edge or center it stays attached to), with stretch/scale per axis beside it
        std::vector<std::string> c = get(node, "constraints", value) ? words(value) : std::vector<std::string>{};
        if (c.size() != 2) c = {"left", "top"};
        auto write = [&] {
            if (c[0] == "left" && c[1] == "top") unset("constraints");
            else set("constraints", c[0] + " " + c[1]);
        };
        const char* hs[] = {"left", "center", "right"};
        const char* vs[] = {"top", "center", "bottom"};
        const float s = ImGui::GetFrameHeight() * 0.8f;
        form::label(tr("Anchor"));
        const ImVec2 start = ImGui::GetCursorScreenPos();
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) {
                ImGui::SetCursorScreenPos(ImVec2(start.x + col * (s + 2.0f), start.y + row * (s + 2.0f)));
                ImGui::PushID(row * 3 + col);
                const bool on = c[0] == hs[col] && c[1] == vs[row];
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(on ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
                if (ImGui::Button("##a", ImVec2(s, s))) c = {hs[col], vs[row]}, write();
                ImGui::PopStyleColor();
                ImGui::SetItemTooltip("%s %s", hs[col], vs[row]);
                ImGui::PopID();
            }
        const char* hAll[] = {"left", "center", "right", "leftright", "scale"};
        const char* vAll[] = {"top", "center", "bottom", "topbottom", "scale"};
        const float x = start.x + 3.0f * (s + 2.0f) + 8.0f;
        for (int axis = 0; axis < 2; ++axis) {
            ImGui::SetCursorScreenPos(ImVec2(x, start.y + axis * (ImGui::GetFrameHeight() + 4.0f)));
            ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - x));
            ImGui::PushID(10 + axis);
            if (ImGui::BeginCombo("##anchor", c[static_cast<size_t>(axis)].c_str())) {
                for (const char* o : axis == 0 ? hAll : vAll)
                    if (ImGui::Selectable(o, c[static_cast<size_t>(axis)] == o)) c[static_cast<size_t>(axis)] = o, write();
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("%s", axis == 0 ? tr("Which edge it keeps its distance to when the screen is wider. leftright stretches, scale grows with the screen")
                                                  : tr("Which edge it keeps its distance to when the screen is taller. topbottom stretches, scale grows with the screen"));
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + std::max(3.0f * (s + 2.0f), 2.0f * (ImGui::GetFrameHeight() + 4.0f)) + 2.0f));
        ImGui::Dummy(ImVec2(1, 1));
    }
    if (hasBox) {
        form::label("");
        ImGui::TextDisabled(tr("Drawn at %.0f, %.0f  size %.0f x %.0f"), drawn.x, drawn.y, drawn.w, drawn.h);
    }

    // ---- Children's layout (frames and the board)
    if (node.kind == "frame" || node.kind == "board") {
        std::string layout;
        const bool hasLayout = get(node, "layout", layout);
        const std::vector<std::string> parts = words(layout);
        const std::string kind = parts.empty() ? std::string() : parts[0];
        form::label(tr("Children"));
        if (ImGui::BeginCombo("##children", hasLayout ? kind.c_str() : tr("free (pos)"))) {
            if (ImGui::Selectable(tr("free (pos)"), !hasLayout) && hasLayout) unset("layout");
            for (const char* k : {"row", "column", "grid"})
                if (ImGui::Selectable(k, kind == k) && kind != k) {
                    std::string line = k; // row <-> column keeps reverse/wrap; grid starts plain
                    if (std::string(k) != "grid" && kind != "grid")
                        for (size_t i = 1; i < parts.size(); ++i) line += " " + parts[i];
                    set("layout", line);
                }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip(tr("How the children are placed. Free: each by its own pos"));
        if (hasLayout && kind != "grid") {
            bool wrap = std::find(parts.begin(), parts.end(), "wrap") != parts.end();
            form::label("");
            if (checkbox(tr("Wrap"), &wrap)) {
                std::string line = kind;
                for (size_t i = 1; i < parts.size(); ++i)
                    if (parts[i] != "wrap") line += " " + parts[i];
                set("layout", wrap ? line + " wrap" : line);
            }
        }
        if (hasLayout) {
            combo(tr("Justify"), "justify", kJustify, std::size(kJustify));
            combo(tr("Align"), "align", kAlign, std::size(kAlign));
            number(tr("Gap"), "gap", 0.0f, 0.5f, 0.0f, 10000.0f, "%.0f");
        }
        std::string pad;
        std::vector<float> p = get(node, "padding", pad) ? numbers(pad) : std::vector<float>{0.0f};
        if (p.size() == 2) p = {p[0], p[1], p[0], p[1]};
        if (p.size() == 1) p = {p[0], p[0], p[0], p[0]};
        form::label(tr("Padding"));
        if (p.size() == 4) {
            if (ImGui::DragFloat4("##padding", p.data(), 0.5f, 0.0f, 10000.0f, "%.0f")) {
                const bool same = p[0] == p[1] && p[1] == p[2] && p[2] == p[3];
                set("padding", same ? num(p[0]) : num(p[0]) + " " + num(p[1]) + " " + num(p[2]) + " " + num(p[3]));
            }
            ImGui::SetItemTooltip(tr("top, right, bottom, left"));
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", pad.c_str());
        }
    }

    // ---- Style
    std::vector<std::string> styleNames; // what the node can name: the file's, then the theme's others
    for (const std::vector<Style>* list : {&m_doc.styles, &m_theme.styles})
        for (const Style& s : *list)
            if (std::find(styleNames.begin(), styleNames.end(), s.name) == styleNames.end()) styleNames.push_back(s.name);
    std::vector<std::string> used; // from every "style" line of the node
    for (const SourceItem& item : node.items) {
        const std::vector<std::string> w = words(item.line);
        if (item.child < 0 && !w.empty() && w[0] == "style") used.insert(used.end(), w.begin() + 1, w.end());
    }
    for (const std::string& n : used) // unknown ones too, so they can be taken off
        if (std::find(styleNames.begin(), styleNames.end(), n) == styleNames.end()) styleNames.push_back(n);
    if (node.kind != "board" || !styleNames.empty() || get(node, "fill", value)) form::section(tr("Style"));
    if (!styleNames.empty()) {
        std::string joined;
        for (const std::string& n : used) joined += (joined.empty() ? "" : " ") + n;
        form::label(tr("Styles"));
        if (ImGui::BeginCombo("##styles", used.empty() ? tr("(none)") : joined.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (const std::string& n : styleNames) {
                const auto at = std::find(used.begin(), used.end(), n);
                if (!ImGui::Selectable(n.c_str(), at != used.end(), ImGuiSelectableFlags_NoAutoClosePopups)) continue;
                std::vector<std::string> next = used;
                if (at != used.end()) next.erase(next.begin() + (at - used.begin()));
                else next.push_back(n);
                std::string line;
                for (const std::string& name : next) line += (line.empty() ? "" : " ") + name;
                if (next.empty()) unset("style");
                else set("style", line);
                break; // the list changed
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", tr("Named property groups from the theme or above the board. Later ones win; the node's own settings win over all"));
    }
    for (const char* key : {"fill", "color"}) {
        if (!get(node, key, value)) continue;
        const char* label = key == std::string("fill") ? tr("Fill") : tr("Text color");
        float rgba[4];
        form::label(label);
        if (parseHex(value, rgba)) {
            if (colorEdit((std::string("##") + key).c_str(), rgba, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf))
                set(key, hex(rgba, value.size() == 9 || rgba[3] < 1.0f));
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", value.c_str()); // $token
        }
    }
    if (node.kind != "board" && node.kind != "use") {
        if (!get(node, "fill", value) && node.kind == "frame") {
            form::label(tr("Fill"));
            if (ImGui::Button(tr("Add fill"))) set("fill", "#FFFFFF33");
        }
        if (node.kind == "frame" || node.kind == "image") number(tr("Corner radius"), "radius", 0.0f, 0.5f, 0.0f, 10000.0f, "%.0f");
        number(tr("Opacity"), "opacity", 1.0f, 0.01f, 0.0f, 1.0f, "%.2f");
    }

    // ---- Pickers: the project's fonts and pictures, read again every few seconds
    if ((node.kind == "text" || node.kind == "image") && m_time - m_assetListTime > 5.0) {
        m_assetListTime = m_time;
        m_imageFiles.clear();
        m_fontFiles.clear();
        for (const char* folder : {"ui", "textures"}) listAssets(m_host.assets / folder, std::string(folder) + "/", {".png", ".jpg", ".jpeg"}, true, m_imageFiles);
        listAssets(m_host.assets / "fonts", "", {".ttf", ".otf"}, false, m_fontFiles);
    }
    if (node.kind == "text") {
        form::section(tr("Text"));
        std::string content;
        if (get(node, "content", content)) {
            ImGui::SetNextItemWidth(-1);
            if (inputLine("##content", content)) set("content", content);
            ImGui::SetItemTooltip(tr("{field} inserts a view model value"));
        } else if (get(node, "key", content)) ImGui::TextDisabled(tr("Translated text: key %s"), content.c_str());
        number(tr("Font size"), "fontSize", 24.0f, 0.25f, 1.0f, 1000.0f, "%.0f");
        std::string font;
        const bool hasFont = get(node, "font", font);
        form::label(tr("Font"));
        if (ImGui::BeginCombo("##font", hasFont ? font.c_str() : tr("(default)"))) {
            if (ImGui::Selectable(tr("(default)"), !hasFont) && hasFont) unset("font");
            if (m_fontFiles.empty()) ImGui::TextDisabled(tr("No .ttf or .otf in assets/fonts"));
            for (const std::string& f : m_fontFiles)
                if (ImGui::Selectable(f.c_str(), hasFont && f == font)) set("font", f);
            ImGui::EndCombo();
        }
        combo(tr("Text align"), "textAlign", kTextAlign, std::size(kTextAlign));
        if (!get(node, "color", value)) {
            form::label(tr("Text color"));
            if (ImGui::Button(tr("Set text color"))) set("color", "#FFFFFF");
        }
    }
    if (node.kind == "image") {
        form::section(tr("Image"));
        std::string src;
        const bool has = get(node, "src", src);
        form::label(tr("Image file"));
        if (ImGui::BeginCombo("##src", has ? src.c_str() : tr("(none)"), ImGuiComboFlags_HeightLarge)) {
            if (m_imageFiles.empty()) ImGui::TextDisabled(tr("No pictures in assets/ui or assets/textures yet"));
            for (const std::string& f : m_imageFiles)
                if (ImGui::Selectable(f.c_str(), has && f == src)) set("src", f);
            ImGui::EndCombo();
        }
        if (!has) ImGui::TextDisabled(tr("Copy a PNG into assets/ui and pick it here"));
    }

    // ---- Behaviour: what the node does when the player uses it
    if (node.kind != "board" && node.kind != "use") {
        struct Kind {
            const char* key;
            const char* label;
            const char* fresh; // the words a new choice writes
            bool text;         // text nodes only
        };
        const Kind kinds[] = {{"button", tr("Button (sends an action)"), "confirm", false},
                              {"toggle", tr("Toggle (bool field)"), "enabled", false},
                              {"slider", tr("Slider (float field)"), "value01 0 1 0.01", false},
                              {"list", tr("List (repeats the first child)"), "items", false},
                              {"scroll", tr("Scroll area"), "", false},
                              {"textInput", tr("Text input (string field)"), "text", true}};
        int current = -1;
        std::string line;
        for (int i = 0; i < static_cast<int>(std::size(kinds)); ++i)
            if (get(node, kinds[i].key, line)) {
                current = i;
                break;
            }
        form::section(tr("Behaviour"));
        form::label(tr("Kind"));
        if (ImGui::BeginCombo("##kind", current < 0 ? tr("None (just drawn)") : kinds[current].label)) {
            if (ImGui::Selectable(tr("None (just drawn)"), current < 0) && current >= 0) unset(kinds[current].key);
            for (int i = 0; i < static_cast<int>(std::size(kinds)); ++i) {
                if (kinds[i].text != (node.kind == "text")) continue;
                if (ImGui::Selectable(kinds[i].label, i == current) && i != current) {
                    if (current >= 0) unset(kinds[current].key);
                    set(kinds[i].key, kinds[i].fresh);
                }
            }
            ImGui::EndCombo();
        }
        if (current >= 0) {
            const std::string key = kinds[current].key;
            std::vector<std::string> w = words(line);
            std::vector<const char*> names;
            if (key == "button") names = {"Action"};
            else if (key == "toggle" || key == "textInput") names = {"Field", "Action (optional)"};
            else if (key == "slider") names = {"Field", "Minimum", "Maximum", "Step", "Action (optional)"};
            else if (key == "list") names = {"Field"};
            else if (key == "scroll") names = {"Direction (horizontal or empty)"};
            if (w.size() < names.size()) w.resize(names.size());
            bool edited = false;
            for (size_t i = 0; i < names.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                form::label(names[i]);
                if (inputLine((std::string("##") + names[i]).c_str(), w[i])) edited = true;
                ImGui::PopID();
            }
            if (key == "button") ImGui::SetItemTooltip(tr("Game code reads the action from ctx.ui.actions()"));
            else if (key != "scroll") ImGui::SetItemTooltip(tr("The field is a member of the screen's view model"));
            if (edited) {
                while (!w.empty() && w.back().empty()) w.pop_back();
                std::string out;
                for (const std::string& s : w) out += (out.empty() ? "" : " ") + (s.empty() ? std::string("-") : s);
                set(kinds[current].key, out);
            }
        }
    }
    return changed;
}

void App::drawProperties() {
    bool* open = m_shell.dock.panel("Properties"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconInspector, "Properties").c_str(), open);
    SourceNode* n = m_hasSelection && m_sourceError.empty() ? findNode(m_source, m_selected) : nullptr;
    if (!n) {
        mkkit::emptyState(m_sourceError.empty() ? tr("Select a node in the tree or the preview") : tr("Fix the source first"));
        ImGui::End();
        return;
    }
    ImGui::BeginDisabled(m_source.exported);
    // Edits apply on every key (the preview follows); one undo step per field edit
    auto field = [&](const char* label, std::string& value) {
        const std::string before = m_text;
        const bool changed = inputLine(label, value);
        if (ImGui::IsItemActivated()) m_lastSnapshot = before;
        if (changed) sourceEdited();
        if (ImGui::IsItemDeactivatedAfterEdit() && m_lastSnapshot != m_text) {
            m_history.push(m_lastSnapshot);
        }
        return changed;
    };
    form::label(n->kind.c_str());
    field("##name", n->name);
    n = findNode(m_source, m_selected);
    if (n) {
        const std::string before = m_text;
        if (drawInspector(*n)) {
            if (!m_inspectorActive) { // one undo step per drag or pick
                m_history.push(before);
                m_inspectorActive = true;
            }
            sourceEdited();
            n = findNode(m_source, m_selected);
        }
        if (!ImGui::IsAnyItemActive()) m_inspectorActive = false;
    }
    form::section(tr("All lines"));
    if (!n) {
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    int remove = -1;
    for (size_t i = 0; i < n->items.size(); ++i) {
        SourceItem& item = n->items[i];
        if (!isPropertyItem(item)) continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        field("##line", item.line);
        // n may move when sourceEdited re-reads the text: the next lines use the fresh node
        n = findNode(m_source, m_selected);
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) remove = static_cast<int>(i);
        ImGui::PopID();
        if (!n || i >= n->items.size()) break;
    }
    if (n && remove >= 0 && remove < static_cast<int>(n->items.size())) {
        snapshot();
        n->items.erase(n->items.begin() + remove);
        sourceEdited();
        n = findNode(m_source, m_selected);
    }
    ImGui::SetNextItemWidth(-1);
    if (n && ImGui::InputTextWithHint("##add", tr("add a line: fill #FF8800FF, on hover fill ..."), m_newProperty, sizeof m_newProperty,
                                      ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string line = trim(m_newProperty);
        if (!line.empty()) {
            // after the last property line (before the children, like setProperty)
            size_t at = 0;
            for (size_t i = 0; i < n->items.size(); ++i)
                if (isPropertyItem(n->items[i])) at = i + 1;
            snapshot();
            n->items.insert(n->items.begin() + static_cast<std::ptrdiff_t>(at), SourceItem{line, -1});
            sourceEdited();
        }
        m_newProperty[0] = 0;
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImGui::EndDisabled();
    ImGui::End();
}

void App::drawText() {
    bool* open = m_shell.dock.panel("Source"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconCode, "Source").c_str(), open);
    if (m_file.empty()) {
        mkkit::emptyState(tr("Open a file"));
        ImGui::End();
        return;
    }
    if (m_externalChange) {
        ImGui::TextColored(ImVec4(1, 0.7f, 0.3f, 1), tr("Changed on disk."));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Reload (drop my edits)"))) reloadFromDisk();
    }
    const std::string before = m_text;
    if (inputMultiline("##text", m_text, ImVec2(-1, -1), ImGuiInputTextFlags_AllowTabInput)) textChanged();
    if (ImGui::IsItemActivated()) m_lastSnapshot = before;
    if (ImGui::IsItemDeactivatedAfterEdit() && m_lastSnapshot != m_text) {
        m_history.push(m_lastSnapshot);
    }
    ImGui::End();
}

void App::drawProblems() {
    bool* open = m_shell.dock.panel("Problems"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconWarning, "Problems").c_str(), open);
    if (!m_sourceError.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", m_sourceError.c_str());
    if (m_screen != kNoScreen)
        for (const std::string& e : m_ui->info(m_screen).errors) ImGui::TextColored(ImVec4(1, 0.6f, 0.4f, 1), "%s", e.c_str());
    for (const std::string& p : m_focusMap.problems) ImGui::TextColored(mkkit::warning(), "%s", p.c_str());
    for (const std::string& w : otherWarnings()) ImGui::TextColored(mkkit::warning(), "%s", w.c_str());
    if (!m_actions.empty()) {
        ImGui::Separator();
        for (auto it = m_actions.rbegin(); it != m_actions.rend(); ++it) ImGui::TextDisabled(tr("action %s"), it->c_str());
    }
    ImGui::End();
}

// Before a quit, another file or another project: nothing is saved or dropped without the answer
void App::drawUnsavedDialog() {
    if (m_pendingAction == 0) return;
    const auto proceed = [this] {
        const int action = std::exchange(m_pendingAction, 0);
        if (action == 1) m_quitConfirmed = true;
        else if (action == 2) openFile(std::string(m_pendingFile));
        else if (action == 3) openProject(std::string(m_pendingProject));
    };
    switch (mkkit::unsavedDialog({"assets/" + m_file}, iconFont)) {
    case mkkit::UnsavedAnswer::Save:
        if (save()) proceed(); // else the notice says why, and the question stays
        break;
    case mkkit::UnsavedAnswer::Discard:
        m_savedText = m_text; // drop the edits
        proceed();
        break;
    case mkkit::UnsavedAnswer::Cancel: m_pendingAction = 0; break;
    case mkkit::UnsavedAnswer::None: break;
    }
}

// ---------------------------------------------------------------- Library, components, new screens

} // namespace mkui::tool
