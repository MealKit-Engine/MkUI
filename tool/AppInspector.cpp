// MkUI window: Inspector, Properties, Source text, Problems, unsaved dialog.
#include "AppShared.h"
#include "Checks.h"
#include <mkcontract/Files.h>
#include <mkkit/Style.h>

namespace mkui::tool {

bool App::sectionOpen(const char* name) {
    const auto at = std::find(m_folded.begin(), m_folded.end(), name);
    const bool was = at == m_folded.end();
    const char* title = tr(name);
    ImGui::PushID("fold"); // where form::foldSection keeps it
    ImGui::GetStateStorage()->SetBool(ImGui::GetID(title), was);
    ImGui::PopID();
    const bool open = form::foldSection(title, nullptr, true);
    if (open != was) {
        if (open) m_folded.erase(at);
        else m_folded.push_back(name);
        if (!m_userDir.empty()) {
            std::string text;
            for (const std::string& f : m_folded) text += f + '\n';
            mkcontract::writeFile(mkcontract::utf8Of(pathOf(m_userDir) / "folded.txt"), text);
        }
    }
    return open;
}

// What a binding row can offer: what the screen already reads, and what the values (typed here or taken from a running game) hold
std::vector<std::string> App::knownFields() const {
    const int node = m_hasSelection ? docNode(m_selected) : -1;
    const std::string list = node >= 0 ? listAround(m_doc, m_doc.nodes[static_cast<size_t>(node)].parent) : std::string();
    std::vector<std::string> out;
    const auto add = [&](const std::string& name) {
        if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    };
    for (const FakeField& f : m_fields)
        if (f.list == list) add(f.path);
    for (const auto& [key, value] : m_values) { // "score", "items[0].name": the part after the rows it is in
        const size_t row = key.rfind("].");
        std::string around;
        if (row != std::string::npos) {
            for (size_t i = 0; i < row + 1; ++i) {
                if (key[i] == '[') {
                    i = key.find(']', i);
                    around += "[]";
                } else around += key[i];
            }
            if (around.size() >= 2) around.resize(around.size() - 2); // "items", "squads[].members"
        }
        if (around == list) add(row == std::string::npos ? key : key.substr(row + 2));
    }
    std::sort(out.begin(), out.end());
    return out;
}

// A field name: typed, or picked from the known ones. true when it changed
bool App::fieldInput(const char* id, std::string& name, float width) {
    const float button = ImGui::GetFrameHeight();
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(width - button);
    bool changed = inputLine("##field", name);
    ImGui::SameLine(0, 0);
    if (ImGui::ArrowButton("##pick", ImGuiDir_Down)) ImGui::OpenPopup("##fields");
    ImGui::SetItemTooltip("%s", tr("Pick a value the game gives this screen"));
    if (ImGui::BeginPopup("##fields")) {
        const std::vector<std::string> fields = knownFields();
        if (fields.empty()) ImGui::TextDisabled("%s", tr("No values yet: type a name, or take values from a running game (Values)"));
        for (const std::string& f : fields)
            if (ImGui::Selectable(f.c_str(), f == name)) name = f, changed = true;
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

std::vector<float> App::stopPlaces(const std::vector<GradientStop>& stops) {
    std::vector<float> places(stops.size(), 0.0f);
    if (stops.empty()) return places;
    const size_t last = stops.size() - 1;
    const auto given = [&](size_t i) { return !stops[i].at.empty() || i == 0 || i == last; };
    for (size_t i = 0; i <= last; ++i) {
        if (given(i)) {
            places[i] = !stops[i].at.empty() ? static_cast<float>(std::atof(stops[i].at.c_str())) : i == 0 ? 0.0f : 1.0f;
        } else {
            size_t next = i;
            while (!given(next)) ++next;
            const float to = stops[next].at.empty() ? 1.0f : static_cast<float>(std::atof(stops[next].at.c_str()));
            places[i] = places[i - 1] + (to - places[i - 1]) / static_cast<float>(next - i + 1);
        }
        if (i > 0) places[i] = std::max(places[i], places[i - 1]);
    }
    return places;
}

bool App::gradientStops(std::vector<GradientStop>& stops) {
    if (stops.size() < 2 || ImGui::GetCurrentWindow()->SkipItems) return false;
    struct Shown {
        float at = 0.0f;
        std::string color;
        ImVec4 rgba;
    };
    std::vector<Shown> shown;
    const std::vector<float> places = stopPlaces(stops);
    for (size_t i = 0; i < stops.size(); ++i) {
        float c[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        std::string value = stops[i].color;
        if (value.size() > 1 && value[0] == '$')
            for (const ThemeEntry& e : m_themeEntries)
                if (e.kind == ThemeKind::Color && e.name == value.substr(1)) value = e.value;
        parseHex(value, c);
        shown.push_back({places[i], stops[i].color, ImVec4(c[0], c[1], c[2], c[3])});
    }
    const auto sample = [&](float at) {
        size_t i = 0;
        while (i + 1 < shown.size() && shown[i + 1].at < at) ++i;
        if (i + 1 >= shown.size() || at <= shown[i].at) return shown[at <= shown[i].at ? i : shown.size() - 1].rgba;
        const float t = (at - shown[i].at) / std::max(shown[i + 1].at - shown[i].at, 1e-5f);
        return ImLerp(shown[i].rgba, shown[i + 1].rgba, t);
    };
    std::vector<mkkit::GradientStop> handles;
    for (const Shown& s : shown) handles.push_back({s.at, ImGui::ColorConvertFloat4ToU32(s.rgba)});
    form::label("");
    ImGui::BeginChild("##stops", ImVec2(ImGui::CalcItemWidth(), 0.0f), ImGuiChildFlags_AutoResizeY);
    const mkkit::PointEdit edit = mkkit::gradientBar("##bar", handles, [&](float at) { return ImGui::ColorConvertFloat4ToU32(sample(at)); }, m_stopPicked, {.least = 2});
    ImGui::EndChild();
    if (!edit) return false;
    using Action = mkkit::PointEdit::Action;
    if (edit.action == Action::Add) {
        const ImVec4 c = sample(edit.at);
        const int added = mkkit::insertPoint(shown, Shown{edit.at, hex(&c.x, c.w < 1.0f), c});
        if (added < 0) return false;
        m_stopPicked = {0, added};
    } else if (edit.action == Action::Remove) {
        shown.erase(shown.begin() + edit.point);
    } else {
        const float old = shown[static_cast<size_t>(edit.point)].at;
        mkkit::movePoint(shown, edit.point, edit.at);
        if (shown[static_cast<size_t>(edit.point)].at == old) return false;
    }
    // Written without places where the game finds the same ones by itself
    stops.clear();
    for (const Shown& s : shown) stops.push_back({s.color, ""});
    const std::vector<float> even = stopPlaces(stops);
    for (size_t i = 0; i < shown.size(); ++i)
        if (std::fabs(even[i] - shown[i].at) > 5e-4f) {
            for (size_t k = 0; k < shown.size(); ++k) stops[k].at = num(shown[k].at);
            break;
        }
    return true;
}

// Returns true if node changed (the caller writes it back into the text once)
bool App::drawInspector(SourceNode& node, const ThemeEntry* style) {
    bool changed = false;
    std::string value;
    m_edits.clear();
    auto set = [&](const char* key, const std::string& v) { setProperty(node, key, v), m_edits.push_back({key, v, false}), changed = true; };
    auto unset = [&](const char* key) {
        if (!removeProperty(node, key)) return;
        m_edits.push_back({key, "", true});
        changed = true;
    };
    // With several nodes selected the rows show the first one's values; a row the others differ in is marked
    std::vector<const SourceNode*> others;
    if (!style)
        for (const Path& p : m_also)
            if (const SourceNode* o = findNode(m_source, p)) others.push_back(o);
    // Rows are left out while their section is folded or the filter box asks for others: ImGui skips what is drawn then
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const bool skipWas = window->SkipItems, filtering = !style && m_propertyFilter[0];
    const char* pending = nullptr; // the title of a section whose first matching row isn't drawn yet
    bool wholeSection = false;
    // Neither draws nor answers for a row that is left out (their own drawing and tooltips would land on the row before it)
    const auto checkbox = [&](const char* text, bool* on) { return !window->SkipItems && mkkit::checkbox(text, on); };
    const auto iconButton = [&](const char* glyph, const char* name) { return !window->SkipItems && this->iconButton(glyph, name); };
    const auto itemTip = [&](const char* format, const auto... args) {
        if (!window->SkipItems) ImGui::SetItemTooltip(format, args...);
    };
    const auto found = [&](const char* text) { return ImStristr(text, nullptr, m_propertyFilter, nullptr) != nullptr; };
    const auto section = [&](const char* name) {
        window->SkipItems = skipWas;
        if (filtering) {
            wholeSection = found(tr(name)), pending = tr(name);
            window->SkipItems = true;
        } else window->SkipItems = !sectionOpen(name);
    };
    const auto filterBy = [&](const char* name) { // the row called name: shown or not
        if (!filtering || !name[0]) return;
        window->SkipItems = skipWas || !(wholeSection || found(name));
        if (!window->SkipItems && pending) form::section(std::exchange(pending, nullptr));
    };
    const auto row = [&](const char* name, const char* tip = nullptr) {
        filterBy(name);
        return window->SkipItems ? ImGui::CalcItemWidth() : form::label(name, tip);
    };
    const auto check = [&](const char* name) {
        filterBy(name);
        if (!window->SkipItems) form::label("");
    };
    auto label = [&](const char* text, const char* key) {
        std::string own, other;
        const bool has = getStyledProperty(node, key, m_doc, m_theme, own);
        const bool differs = std::any_of(others.begin(), others.end(), [&](const SourceNode* o) {
            return getStyledProperty(*o, key, m_doc, m_theme, other) != has || (has && other != own);
        });
        return row(differs ? (std::string("* ") + text).c_str() : text, differs ? tr("The selected nodes differ here. A new value goes to all of them") : nullptr);
    };
    // What the node ends up with (its styles under its own lines). set and unset only touch its own lines
    auto get = [&](const SourceNode& n, const char* key, std::string& v) { return getStyledProperty(n, key, m_doc, m_theme, v); };
    auto combo = [&](const char* name, const char* key, const char* const* options, size_t count) {
        std::string v;
        const bool has = get(node, key, v);
        label(name, key);
        if (ImGui::BeginCombo((std::string("##") + key).c_str(), has ? v.c_str() : tr("(default)"))) {
            if (ImGui::Selectable(tr("(default)"), !has) && has) unset(key);
            for (size_t i = 0; i < count; ++i)
                if (ImGui::Selectable(options[i], has && v == options[i])) set(key, options[i]);
            ImGui::EndCombo();
        }
    };
    auto number = [&](const char* name, const char* key, float fallback, float speed, float lo, float hi, const char* format) {
        std::string v;
        const bool has = get(node, key, v);
        std::vector<float> n = has ? numbers(v) : std::vector<float>{fallback};
        label(name, key);
        if (n.size() != 1) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s %s", key, v.c_str()); // a $token or a binding word
            return;
        }
        if (ImGui::DragFloat((std::string("##") + key).c_str(), &n[0], speed, lo, hi, format, ImGuiSliderFlags_AlwaysClamp)) set(key, num(n[0]));
    };
    const auto wordsRow = [&](const char* name, const char* key, std::initializer_list<const char*> hints, const char* tip) {
        std::string line;
        std::vector<std::string> w = get(node, key, line) ? words(line) : std::vector<std::string>{};
        while (w.size() > hints.size()) { // the last one takes the rest of the line (a tooltip's text)
            w[w.size() - 2] += " " + w.back();
            w.pop_back();
        }
        w.resize(hints.size());
        const float full = label(name, key), gap = ImGui::GetStyle().ItemInnerSpacing.x;
        bool edited = false;
        size_t i = 0;
        for (const char* hint : hints) {
            if (i) ImGui::SameLine(0, gap);
            ImGui::PushID(static_cast<int>(i));
            ImGui::SetNextItemWidth((full - gap * static_cast<float>(hints.size() - 1)) / static_cast<float>(hints.size()));
            edited |= ImGui::InputTextWithHint((std::string("##") + key).c_str(), hint, w[i].data(), w[i].capacity() + 1, ImGuiInputTextFlags_CallbackResize, stringCallback, &w[i]);
            itemTip("%s", tip);
            ImGui::PopID();
            ++i;
        }
        if (!edited) return;
        std::string out;
        for (size_t n = 0; n < w.size(); ++n) // the last one keeps a space typed at its end, or the next word could never start
            if (const std::string s = n + 1 == w.size() ? w[n] : trim(w[n]); !trim(s).empty()) out += (out.empty() ? "" : " ") + s;
        if (trim(w[0]).empty()) unset(key);
        else set(key, out);
    };
    // How the looks blend from one state to another: the node's "transition <seconds> [easing]" line, not those of one property
    const auto transitionRow = [&] {
        SourceItem* line = nullptr;
        float seconds = 0.0f;
        for (SourceItem& item : node.items)
            if (const std::vector<std::string> w = words(item.line); item.child < 0 && w.size() >= 2 && w[0] == "transition" && isNumber(w[1], seconds)) line = &item;
        std::vector<std::string> w = line ? words(line->line) : std::vector<std::string>{"transition", "0"};
        seconds = line ? static_cast<float>(std::atof(w[1].c_str())) : 0.0f;
        const std::string ease = w.size() > 2 && w[2] != "delay" ? w[2] : "linear";
        const auto write = [&](float s, const std::string& e) {
            std::string out = "transition " + num(s) + (e == "linear" ? "" : " " + e);
            for (size_t i = 2; i + 1 < w.size(); ++i)
                if (w[i] == "delay") out += " delay " + w[i + 1];
            if (line) {
                if (s <= 0.0f) {
                    node.items.erase(node.items.begin() + (line - node.items.data()));
                    line = nullptr;
                } else line->line = out;
            } else if (s > 0.0f) {
                size_t at = 0;
                for (size_t i = 0; i < node.items.size(); ++i)
                    if (isPropertyItem(node.items[i])) at = i + 1;
                node.items.insert(node.items.begin() + static_cast<std::ptrdiff_t>(at), SourceItem{out, -1});
            }
            changed = true;
        };
        const float full = row(tr("Transition"), tr("How long a change of state takes to blend, and how it eases. 0: at once"));
        ImGui::SetNextItemWidth(full * 0.4f);
        float t = seconds;
        if (ImGui::DragFloat("##transition", &t, 0.01f, 0.0f, 10.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp)) write(t, ease);
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(full * 0.6f - ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::BeginDisabled(seconds <= 0.0f);
        if (ImGui::BeginCombo("##ease", ease.c_str())) {
            for (int i = 0; i < static_cast<int>(Ease::Named); ++i) {
                const std::string name = easeName(static_cast<Ease>(i));
                if (ImGui::Selectable(name.c_str(), name == ease)) write(seconds, name);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    };

    // ---- A state tab of the preview is on: these rows edit that state's "on" lines, shown over the normal look
    if (const char* state = style ? nullptr : editedState()) {
        form::section(trf("%s look", tr(editedStateName())).c_str());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("Only what differs from Normal is written. The x takes a difference away"));
        ImGui::PopTextWrapPos();
        if (mkkit::actionButton(kIconBack, tr("Back to Normal"), {.iconFont = iconFont})) m_state = State::Normal;
        const auto stateRow = [&](const char* name, const char* property, const char* fallback, const auto& edit) {
            const std::string key = std::string("on ") + state + " " + property;
            std::string now, own;
            const bool has = get(node, key.c_str(), now);
            if (!has && !get(node, property, now)) now = fallback;
            const bool removable = getProperty(node, key, own);
            ImGui::PushID(property);
            const float full = row(has ? (std::string("\xE2\x97\x8F ") + name).c_str() : name, has ? tr("Set for this state") : tr("Same as Normal"));
            const float button = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
            if (!has) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::SetNextItemWidth(full - button);
            edit(key, now, full - button);
            if (!has) ImGui::PopStyleColor();
            if (removable) {
                ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
                if (iconButton(kIconCancel, tr("Use the Normal value"))) unset(key.c_str());
            }
            ImGui::PopID();
        };
        const auto color = [&](const std::string& key, std::string& now, float) {
            if (words(now).size() > 1) { // a gradient: as the line has it
                if (inputLine("##v", now) && !trim(now).empty()) set(key.c_str(), now);
            } else if (colorValue("##v", now)) set(key.c_str(), now);
        };
        const auto amount = [&](float speed, float lo, float hi, const char* format) {
            return [&, speed, lo, hi, format](const std::string& key, std::string& now, float) {
                float v = static_cast<float>(std::atof(now.c_str()));
                if (ImGui::DragFloat("##v", &v, speed, lo, hi, format, ImGuiSliderFlags_AlwaysClamp)) set(key.c_str(), num(v));
            };
        };
        const auto line = [&](const std::string& key, std::string& now, float) {
            if (inputLine("##v", now) && !trim(now).empty()) set(key.c_str(), now);
        };
        if (node.kind == "text") stateRow(tr("Text color"), "color", "#FFFFFF", color);
        else stateRow(tr("Fill"), "fill", "#FFFFFF00", color);
        if (node.kind == "frame") stateRow(tr("Stroke"), "stroke", "0 #FFFFFF", line);
        if (node.kind != "text") stateRow(tr("Corner radius"), "radius", "0", amount(0.5f, 0.0f, 10000.0f, "%.0f"));
        stateRow(tr("Opacity"), "opacity", "1", amount(0.01f, 0.0f, 1.0f, "%.2f"));
        stateRow(tr("Shadow"), "shadow", "0 0 0 0 #00000000", line);
        stateRow(tr("Zoom"), "zoom", "1", amount(0.005f, 0.0f, 10.0f, "%.2f"));
        if (node.kind == "image") {
            stateRow(tr("Tint"), "tint", "#FFFFFF", color);
            stateRow(tr("Brightness"), "brightness", "0", amount(0.01f, -1.0f, 1.0f, "%.2f"));
        }
        transitionRow();
        window->SkipItems = skipWas;
        return changed;
    }

    NodeBox drawn{};
    const bool hasBox = !style && selectedBox(drawn);
    std::string parentLayout;
    bool placedByLayout = false, inList = false, inTree = false, inUse = false;
    if (!style && !m_selected.empty()) {
        for (size_t depth = 1; depth < m_selected.size() && !inTree; ++depth) {
            std::string field;
            if (const SourceNode* p = findNode(m_source, Path(m_selected.begin(), m_selected.begin() + static_cast<std::ptrdiff_t>(depth)))) inTree = get(*p, "foldBy", field);
        }
        const Path up(m_selected.begin(), m_selected.end() - 1);
        if (const SourceNode* p = findNode(m_source, up)) {
            std::string field;
            placedByLayout = get(*p, "layout", parentLayout);
            inList = get(*p, "list", field);
            inUse = p->kind == "use";
        }
    }

    const auto behaviour = [&] {
    if (!style && others.empty() && node.kind != "board" && node.kind != "use") {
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
                              {"radio", tr("Radio or tab (one of several values)"), "tab 0", false},
                              {"step", tr("Stepper (adds to a number field)"), "count 1 0 10", false},
                              {"pad", tr("Pad (a point dragged in a box)"), "x01 y01", false},
                              {"typeKey", tr("Key of an on-screen keyboard"), "a", false},
                              {"resizes", tr("Handle of a column (resizes it)"), "column", false},
                              {"textInput", tr("Text input (string field)"), "text", true}};
        int current = -1;
        std::string line;
        for (int i = 0; i < static_cast<int>(std::size(kinds)); ++i)
            if (get(node, kinds[i].key, line)) {
                current = i;
                break;
            }
        section(trn("Behaviour"));
        row(tr("Kind"));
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
            if (key == "button") // the words on it are a text inside: edited here too
                for (SourceNode& child : node.children) {
                    if (child.kind != "text") continue;
                    std::string words;
                    if (getProperty(child, "content", words)) {
                        const float full = row(tr("Label"));
                        ImGui::SetNextItemWidth(full);
                        if (inputLine("##label", words)) setProperty(child, "content", words), changed = true;
                    } else if (getProperty(child, "key", words) && !window->SkipItems) drawWords(words);
                    break;
                }
            std::vector<std::string> w = words(line);
            std::vector<const char*> names;
            if (key == "button") names = {trn("Action")};
            else if (key == "toggle" || key == "textInput") names = {trn("Field"), trn("Action (optional)")};
            else if (key == "slider") names = {trn("Field"), trn("Minimum"), trn("Maximum"), trn("Step"), trn("Action (optional)")};
            else if (key == "list") names = {trn("Field")};
            else if (key == "radio") names = {trn("Field"), trn("Value (or row)"), trn("Action (optional)")};
            else if (key == "step") names = {trn("Field"), trn("Amount"), trn("Minimum"), trn("Maximum"), trn("wrap or empty")};
            else if (key == "pad") names = {trn("Field across"), trn("Field down"), trn("Action (optional)")};
            else if (key == "typeKey") names = {trn("Types"), trn("With Shift (optional)")};
            else if (key == "resizes") names = {trn("Same width group"), trn("Minimum"), trn("Maximum"), trn("Field (optional)")};
            else if (key == "scroll") names = {trn("Direction (horizontal or empty)")};
            if (w.size() < names.size()) w.resize(names.size());
            bool edited = false;
            for (size_t i = 0; i < names.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const float full = row(tr(names[i]));
                if (std::strstr(names[i], "Field") && !std::strstr(names[i], "Same")) edited |= fieldInput(names[i], w[i], full);
                else if (inputLine((std::string("##") + names[i]).c_str(), w[i])) edited = true;
                ImGui::PopID();
            }
            if (key == "button") itemTip(tr("Game code reads the action from ctx.ui.actions()"));
            else if (key != "scroll") itemTip(tr("The field is a member of the screen's view model"));
            if (edited) {
                while (!w.empty() && w.back().empty()) w.pop_back();
                std::string out;
                for (const std::string& s : w) out += (out.empty() ? "" : " ") + (s.empty() ? std::string("-") : s);
                set(kinds[current].key, out);
            }
            const auto flag = [&](const char* label, const char* name, const char* tip) {
                bool on = get(node, name, line);
                check(label);
                if (checkbox(label, &on)) {
                    if (on) set(name, "");
                    else unset(name);
                }
                itemTip("%s", tip);
            };
            if (key == "textInput") {
                static constexpr const char* kTypes[] = {"text", "integer", "number", "password"};
                static constexpr const char* kTypeLabels[] = {trn("Any text"), trn("Whole number"), trn("Number"), trn("Password")};
                std::string type;
                int chosen = 0;
                if (get(node, "inputType", type))
                    for (int i = 0; i < 4; ++i)
                        if (type == kTypes[i]) chosen = i;
                row(tr("Takes"));
                if (ImGui::BeginCombo("##inputtype", tr(kTypeLabels[chosen]))) {
                    for (int i = 0; i < 4; ++i)
                        if (ImGui::Selectable(tr(kTypeLabels[i]), i == chosen)) {
                            if (i == 0) unset("inputType");
                            else set("inputType", kTypes[i]);
                        }
                    ImGui::EndCombo();
                }
                flag(tr("Several lines"), "multiline", tr("Enter starts a new line. \"multiline submit\" sends on Enter and starts a line on Shift+Enter"));
                wordsRow(tr("Allowed range"), "inputRange", {tr("Minimum"), tr("Maximum")}, tr("A number outside shows the \"on invalid\" look and Enter does nothing"));
            }
            if (key == "button" || key == "step" || key == "typeKey") flag(tr("Repeats while held"), "repeat", tr("Sends the action again and again while the button is held down"));
            if (key == "scroll") {
                flag(tr("Smooth wheel"), "scrollSmooth", tr("The wheel glides instead of jumping"));
                flag(tr("Bounces at the ends"), "scrollBounce", tr("A finger can pull past the ends; it springs back"));
                std::string snap;
                row(tr("Rests at"));
                const bool has = get(node, "scrollSnap", snap);
                if (ImGui::BeginCombo("##snap", !has ? tr("Anywhere") : snap == "items" ? tr("Items") : snap == "pages" ? tr("Pages") : snap.c_str())) {
                    if (ImGui::Selectable(tr("Anywhere"), !has) && has) unset("scrollSnap");
                    if (ImGui::Selectable(tr("Items"), snap == "items")) set("scrollSnap", "items");
                    if (ImGui::Selectable(tr("Pages"), snap == "pages")) set("scrollSnap", "pages");
                    ImGui::EndCombo();
                }
            }
            if (key == "button" || key == "toggle" || key == "radio") {
                wordsRow(tr("Opens"), "opens", {tr("Frame"), tr("Side")}, tr("Shows that frame as a popup: below, above, left, right, pointer or center. Add alt for the right button"));
                flag(tr("Closes its popup"), "closes", tr("A press closes the popup this is in"));
            }
            if (key == "list") {
                bool lazy = get(node, "virtual", line);
                check(tr("Long list (makes only the rows in view)"));
                if (checkbox(tr("Long list (makes only the rows in view)"), &lazy)) {
                    if (lazy) set("virtual", "");
                    else unset("virtual");
                }
                itemTip("%s", tr("Inside a scroll area: hundreds of rows cost as much as the ones on the screen. In a column every row may have a height of its own"));
                wordsRow(tr("Sort by"), "sort", {tr("Row field"), "descending"}, tr("Several fields: rank descending name"));
                wordsRow(tr("Sort by a field"), "sortBy", {tr("Field"), tr("Field: descending")}, tr("View model fields: the name of the row field to sort by, and whether downwards. For the headers of a table"));
                wordsRow(tr("Filter"), "filter", {tr("{field} == value and ...")}, tr("Only the rows all these hold for: {price} < 30 and {owned}"));
                wordsRow(tr("Filter by a field"), "filterBy", {tr("Row field"), tr("Field")}, tr("Only the rows whose field reads like that field of the view model (a tab). An empty one shows all"));
                wordsRow(tr("Search"), "search", {tr("Field"), tr("Row fields")}, tr("Only the rows with that text in one of these fields"));
                wordsRow(tr("Group by"), "group", {tr("Row field")}, tr("Rows with the same value go together, under a child with \"rowFor header\""));
                wordsRow(tr("Fold by"), "foldBy", {tr("Depth field"), "closed"}, tr("A tree: a number in the row says how deep it is, and a node with \"folds\" hides the deeper rows after it. closed: folded at first"));
                wordsRow(tr("Row key"), "rowKey", {tr("Row field")}, tr("What tells rows apart (an id): they keep their state and glide when the list changes"));
            }
        }
        if (current <= 0 && inTree) {
            bool folds = get(node, "folds", line);
            check(tr("Folds the rows below"));
            if (checkbox(tr("Folds the rows below"), &folds)) {
                if (folds) set("folds", "");
                else unset("folds");
            }
            itemTip("%s", tr("In a list with \"foldBy\". {row.parent} tells whether the row has rows of its own, {row.folded} whether they are hidden"));
        }
        if (inUse) wordsRow(tr("Goes into"), "into", {tr("Slot")}, tr("Which slot of the component it goes to, when that has several"));
        if (m_file.find("components/") != std::string::npos && node.kind == "frame") wordsRow(tr("Slot"), "slot", {tr("Name (optional)")}, tr("What is written inside a \"use\" of this component goes here. Several slots need names"));
        if (inList) {
            wordsRow(tr("Row for"), "rowFor", {"{kind} == shop"}, tr("A condition: this child is the template of the rows it holds for. header: before each group. empty: when there are no rows"));
            wordsRow(tr("Leaves"), "leave", {tr("Seconds"), "x", "y"}, tr("A row that goes away fades this long, moving by x and y. Needs a row key on the list"));
        }
        wordsRow(tr("Tooltip"), "tooltip", {tr("Frame"), tr("Text or key")},
                 tr("The frame that shows after pointing at this node for a moment, and what {tooltip} in it says"));
        wordsRow(tr("Drag"), "drag", {tr("Group"), tr("Field (optional)")}, tr("The player can carry this node to nodes that take its group, while the bool field is on"));
        wordsRow(tr("Drop"), "drop", {tr("Group"), tr("Action")}, tr("Takes nodes of this group and sends the action, with what was dropped (dragNode, dragIndex)"));
        bool bleed = get(node, "bleed", line);
        if (!placedByLayout) {
            check(tr("Goes under covered edges"));
            if (checkbox(tr("Goes under covered edges"), &bleed)) {
                if (bleed) set("bleed", "");
                else unset("bleed");
            }
            itemTip("%s", tr("For a background inside a frame that keeps out of covered edges"));
        }
    }
    };
    const auto gameData = [&] {
    // ---- Values of the game this node shows, without typing the lines
    if (!style && others.empty() && (node.kind == "frame" || node.kind == "text" || node.kind == "image")) {
        section(trn("Game data"));
        const auto bound = [&](const char* name, const char* key, const char* tip) { // "<key> <field> [...]"
            std::string line;
            std::vector<std::string> w = get(node, key, line) ? words(line) : std::vector<std::string>{};
            std::string field = w.empty() ? std::string() : w[0];
            const float full = label(name, key);
            if (fieldInput(key, field, full)) {
                if (trim(field).empty()) unset(key);
                else {
                    if (w.empty()) w.resize(1);
                    w[0] = trim(field);
                    std::string out;
                    for (const std::string& part : w) out += (out.empty() ? "" : " ") + part;
                    set(key, out);
                }
            }
            itemTip("%s", tip);
        };
        { // Shows when: "visible <field>", "visible !<field>" or "visible {field} <op> <value>"
            std::string line;
            const std::vector<std::string> w = get(node, "visible", line) ? words(line) : std::vector<std::string>{};
            static constexpr const char* kOps[] = {"==", "!=", "<", "<=", ">", ">="};
            static constexpr const char* kLabels[] = {trn("is on"), trn("is off")};
            std::string field, op = "on", value = "0";
            if (!w.empty() && w[0].size() > 2 && w[0].front() == '{' && w[0].back() == '}') {
                field = w[0].substr(1, w[0].size() - 2);
                if (w.size() >= 3) op = w[1], value = line.substr(line.find(w[2], line.find(w[1]) + w[1].size()));
            } else if (!w.empty()) {
                field = w[0];
                if (field.size() > 1 && field[0] == '!') field.erase(0, 1), op = "off";
            }
            const float full = label(tr("Shows when"), "visible");
            bool edited = fieldInput("visible", field, full);
            if (!field.empty()) {
                const bool compares = op != "on" && op != "off";
                row("");
                ImGui::SetNextItemWidth(compares ? full * 0.4f : full);
                if (ImGui::BeginCombo("##op", op == "on" ? tr(kLabels[0]) : op == "off" ? tr(kLabels[1]) : op.c_str())) {
                    for (int i = 0; i < 2; ++i)
                        if (ImGui::Selectable(tr(kLabels[i]), op == (i ? "off" : "on"))) op = i ? "off" : "on", edited = true;
                    for (const char* o : kOps)
                        if (ImGui::Selectable(o, op == o)) op = o, edited = true;
                    ImGui::EndCombo();
                }
                if (compares) {
                    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
                    ImGui::SetNextItemWidth(full * 0.6f - ImGui::GetStyle().ItemInnerSpacing.x);
                    edited |= inputLine("##value", value);
                }
            }
            if (edited) {
                const std::string f = trim(field);
                if (f.empty()) unset("visible");
                else if (op == "on") set("visible", f);
                else if (op == "off") set("visible", "!" + f);
                else set("visible", "{" + f + "} " + op + " " + (trim(value).empty() ? std::string("0") : value));
            }
        }
        if (node.kind == "frame") bound(tr("Disabled when"), "disabled", tr("A bool field: while it is on, the node and what is in it can't be used"));
        if (node.kind != "text") {
            bound(tr("Width from"), "widthRatio", tr("A number from 0 to 1 sets how much of the width is filled (a health or loading bar)"));
            bound(tr("Sweep from"), "sweepField", tr("A number from 0 to 1 sets how much of the shape is drawn around its center (a cooldown ring)"));
        }
        if (node.kind == "image") {
            std::string src;
            std::string field = get(node, "src", src) && src.size() > 2 && src.front() == '{' ? src.substr(1, src.size() - 2) : std::string();
            const float full = label(tr("Picture from"), "src");
            if (fieldInput("src", field, full)) {
                if (!trim(field).empty()) set("src", "{" + trim(field) + "}");
                else unset("src");
            }
            itemTip("%s", tr("A text field that names the picture to show"));
        }
        if (std::string content; node.kind == "text" && get(node, "content", content)) {
            std::string field;
            const float full = label(tr("Add a value"), "content");
            if (fieldInput("content", m_insertField, full - ImGui::CalcTextSize(tr("Add")).x - ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::GetStyle().ItemInnerSpacing.x)) {}
            ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::BeginDisabled(trim(m_insertField).empty());
            if (ImGui::Button(tr("Add"))) set("content", content + (content.empty() || content.back() == ' ' ? "" : " ") + "{" + trim(m_insertField) + "}"), m_insertField.clear();
            ImGui::EndDisabled();
            itemTip("%s", tr("Puts the value into the text: it shows what the game has there"));
        }
        bound(tr("Color from"), "colorField", tr("A color field that tints the node"));
    }
    };
    bool doesSomething = !style && node.kind == "use";
    for (const char* key : {"button", "toggle", "slider", "list", "scroll", "radio", "step", "pad", "typeKey", "resizes", "textInput"})
        doesSomething |= !style && get(node, key, value);
    if (doesSomething) behaviour(), gameData();

    // ---- The screen as a whole (the board)
    if (!style && node.kind == "board") {
        section(trn("Screen"));
        std::vector<float> size = numbers(node.args);
        if (size.size() == 2) {
            row(tr("Size"), tr("The size the screen is designed at; \"at\" lines give other shapes their own"));
            if (ImGui::DragFloat2("##boardsize", size.data(), 2.0f, 64.0f, 16384.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp))
                node.args = num(std::round(size[0])) + " " + num(std::round(size[1])), changed = true;
        }
        std::string fill;
        const bool filled = get(node, "fill", fill);
        row(tr("Background"));
        if (!filled) {
            if (iconButton(kIconAdd, tr("Add a background"))) set("fill", "#10141CFF");
        } else {
            ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
            if (words(fill).size() > 1) {
                if (inputLine("##background", fill) && !trim(fill).empty()) set("fill", fill);
            } else if (colorValue("##background", fill)) set("fill", fill);
            if (!window->SkipItems) ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
            if (iconButton(kIconRemove, tr("Remove"))) unset("fill");
        }
        bool navigation = get(node, "navigation", value);
        check(tr("Gamepad and keyboard navigation"));
        if (checkbox(tr("Gamepad and keyboard navigation"), &navigation)) navigation ? set("navigation", "") : unset("navigation");
        itemTip("%s", tr("Without it the screen is for the mouse and touch only (a HUD)"));
        std::string first;
        const bool hasFirst = get(node, "firstFocus", first);
        row(tr("First focus"), tr("What the gamepad starts on"));
        if (ImGui::BeginCombo("##firstfocus", hasFirst ? first.c_str() : tr("(the first one)"))) {
            if (ImGui::Selectable(tr("(the first one)"), !hasFirst) && hasFirst) unset("firstFocus");
            for (const Node& d : m_doc.nodes)
                if (d.widget != WidgetKind::None && d.widget != WidgetKind::List && d.widget != WidgetKind::Scroll && !d.name.empty() && ImGui::Selectable(d.name.c_str(), first == d.name)) set("firstFocus", d.name);
            ImGui::EndCombo();
        }
        std::string back;
        get(node, "back", back);
        row(tr("Back action"), tr("Sent when the player presses Back (Escape, the gamepad's B)"));
        const float full = ImGui::CalcItemWidth(), button = ImGui::GetFrameHeight();
        ImGui::SetNextItemWidth(full - button);
        bool edited = inputLine("##back", back);
        if (!window->SkipItems) ImGui::SameLine(0, 0);
        if (ImGui::ArrowButton("##backpick", ImGuiDir_Down)) ImGui::OpenPopup("##backs");
        if (ImGui::BeginPopup("##backs")) {
            std::vector<std::string> actions = {"back", "ui.close", "menu.back"};
            for (const Node& d : m_doc.nodes)
                if (!d.action.empty() && std::find(actions.begin(), actions.end(), d.action) == actions.end()) actions.push_back(d.action);
            for (const std::string& a : actions)
                if (ImGui::Selectable(a.c_str(), a == back)) back = a, edited = true;
            ImGui::EndPopup();
        }
        if (edited) trim(back).empty() ? unset("back") : set("back", trim(back));
    }

    // ---- Layout: position, size modes, anchors
    if (!style || node.kind == "frame" || get(node, "size", value)) section(trn("Layout"));
    if (!style && node.kind != "board") if (!window->SkipItems) drawArrange();
    if (style) {
    } else if (placedByLayout) ImGui::TextDisabled(tr("Placed by the parent's layout (%s)"), words(parentLayout).empty() ? "" : words(parentLayout)[0].c_str());
    else if (node.kind != "board") {
        std::vector<float> pos = get(node, "pos", value) ? numbers(value) : std::vector<float>{0.0f, 0.0f};
        if (pos.size() == 2) {
            label(tr("Position"), "pos");
            if (ImGui::DragFloat2("##pos", pos.data(), 1.0f, 0.0f, 0.0f, "%.0f")) set("pos", num(std::round(pos[0])) + " " + num(std::round(pos[1])));
        }
    }
    if (node.kind != "board" && ((node.kind != "use" && !style) || get(node, "size", value))) {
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
            const float full = label(axis == 0 ? tr("Width") : tr("Height"), "size");
            ImGui::SetNextItemWidth(mode == 0 ? full * 0.5f : full);
            if (ImGui::BeginCombo("##mode", modes[mode])) {
                for (int m = 0; m < 3; ++m) {
                    if (ImGui::Selectable(modes[m], m == mode) && m != mode) {
                        p = m == 1 ? "hug" : m == 2 ? "fill" : num(std::round(hasBox ? (axis == 0 ? drawn.w : drawn.h) : 100.0f));
                        sizeChanged = true;
                    }
                    itemTip("%s", tips[m]);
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
        if (node.kind == "frame" || node.kind == "image" || style)
            wordsRow(tr("Aspect ratio"), "aspectRatio", {"16", "9"}, tr("Width and height stay in this ratio. The width decides, or the height when the width fits its content; with fill on both it is as large as fits"));
        if (words(parentLayout).size() && words(parentLayout)[0] == "map") {
            wordsRow(tr("Place on the map"), "mapAt", {"x", "y", tr("edge or empty")}, tr("Fields or numbers in the world. edge: stays at the edge of the map when it is outside; edgeCircle: of a round one"));
            wordsRow(tr("Size in the world"), "mapSize", {tr("Width"), tr("Height")}, tr("For the ground and zones: as large as this in the world, and it turns with the map"));
        }
    }
    if (!style && !placedByLayout && node.kind != "board") {
        do {
        // Anchor: 3x3 grid (which edge or center it stays attached to), with stretch/scale per axis beside it
        // With Alt the node also goes to that spot of its parent (stretch: fills it)
        const auto place = [&] {
            if (!hasBox || m_selected.empty()) return;
            const Path up(m_selected.begin(), m_selected.end() - 1);
            const SourceNode* parent = findNode(m_source, up);
            NodeBox around{};
            if (!parent || !boxOf(up, around)) return;
            float room[2] = {around.w, around.h};
            if (const std::vector<float> args = up.empty() ? numbers(parent->args) : std::vector<float>{}; args.size() == 2) room[0] = args[0], room[1] = args[1];
            float size[2] = {drawn.w, drawn.h}, at[2] = {0.0f, 0.0f};
            std::vector<float> pos = get(node, "pos", value) ? numbers(value) : std::vector<float>{0.0f, 0.0f};
            if (pos.size() != 2) return;
            bool stretched = false;
            const std::vector<std::string> now = get(node, "constraints", value) ? words(value) : std::vector<std::string>{"left", "top"};
            for (size_t axis = 0; axis < 2 && axis < now.size(); ++axis) {
                const std::string& side = now[axis];
                if (side == "leftright" || side == "topbottom") at[axis] = 0.0f, size[axis] = room[axis], stretched = true;
                else if (side == "right" || side == "bottom") at[axis] = room[axis] - size[axis];
                else if (side == "center") at[axis] = (room[axis] - size[axis]) * 0.5f;
                else if (side == "scale") at[axis] = pos[axis];
            }
            set("pos", num(std::round(at[0])) + " " + num(std::round(at[1])));
            if (stretched) set("size", num(std::round(size[0])) + " " + num(std::round(size[1])));
        };
        std::vector<std::string> c = get(node, "constraints", value) ? words(value) : std::vector<std::string>{};
        if (c.size() != 2) c = {"left", "top"};
        auto write = [&] {
            if (c[0] == "left" && c[1] == "top") unset("constraints");
            else set("constraints", c[0] + " " + c[1]);
            if (ImGui::GetIO().KeyAlt) place();
        };
        const char* hs[] = {"left", "center", "right"};
        const char* vs[] = {"top", "center", "bottom"};
        const float s = ImGui::GetFrameHeight() * 0.8f;
        label(tr("Anchor"), "constraints");
        if (window->SkipItems) break;
        const ImVec2 start = ImGui::GetCursorScreenPos();
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) {
                ImGui::SetCursorScreenPos(ImVec2(start.x + col * (s + 2.0f), start.y + row * (s + 2.0f)));
                ImGui::PushID(row * 3 + col);
                const bool on = c[0] == hs[col] && c[1] == vs[row];
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(on ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
                if (ImGui::Button("##a", ImVec2(s, s))) c = {hs[col], vs[row]}, write();
                ImGui::PopStyleColor();
                itemTip("%s %s\n%s", hs[col], vs[row], tr("Alt + click: also move it there"));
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
            itemTip("%s", axis == 0 ? tr("Which edge it keeps its distance to when the screen is wider. leftright stretches, scale grows with the screen")
                                                  : tr("Which edge it keeps its distance to when the screen is taller. topbottom stretches, scale grows with the screen"));
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + std::max(3.0f * (s + 2.0f), 2.0f * (ImGui::GetFrameHeight() + 4.0f)) + 2.0f));
        ImGui::Dummy(ImVec2(1, 1));
        } while (false);
    }
    if (hasBox) {
        row("");
        ImGui::TextDisabled(tr("Drawn at %.0f, %.0f  size %.0f x %.0f"), drawn.x, drawn.y, drawn.w, drawn.h);
    }

    // ---- Children's layout (frames and the board)
    if (node.kind == "frame" || node.kind == "board") {
        std::string layout;
        const bool hasLayout = get(node, "layout", layout);
        const std::vector<std::string> parts = words(layout);
        const std::string kind = parts.empty() ? std::string() : parts[0];
        label(tr("Children"), "layout");
        if (ImGui::BeginCombo("##children", hasLayout ? kind.c_str() : tr("free (pos)"))) {
            if (ImGui::Selectable(tr("free (pos)"), !hasLayout) && hasLayout) unset("layout");
            if (ImGui::Selectable("map", kind == "map") && kind != "map") set("layout", "map playerX playerY 1");
            for (const char* k : {"row", "column", "grid"})
                if (ImGui::Selectable(k, kind == k) && kind != k) {
                    std::string line = k; // row <-> column keeps reverse/wrap; grid starts plain
                    if (std::string(k) != "grid" && kind != "grid" && kind != "radial" && kind != "map")
                        for (size_t i = 1; i < parts.size(); ++i) line += " " + parts[i];
                    set("layout", line);
                }
            ImGui::EndCombo();
        }
        itemTip(tr("How the children are placed. Free: each by its own pos"));
        if (kind == "map") {
            std::string places = layout.size() > 4 ? layout.substr(4) : std::string();
            label(tr("Map"), "layout");
            if (inputLine("##map", places)) set("layout", "map " + places);
            itemTip("%s", tr("What of the world is in the middle (x y), how large a unit of it is drawn, and \"turn\" with how far it is turned: fields or numbers. yUp at the end when y grows upwards"));
        }
        if (hasLayout && kind != "grid" && kind != "radial" && kind != "map") {
            bool wrap = std::find(parts.begin(), parts.end(), "wrap") != parts.end();
            check(tr("Wrap"));
            if (checkbox(tr("Wrap"), &wrap)) {
                std::string line = kind;
                for (size_t i = 1; i < parts.size(); ++i)
                    if (parts[i] != "wrap") line += " " + parts[i];
                set("layout", wrap ? line + " wrap" : line);
            }
        }
        if (hasLayout && kind != "map") {
            combo(tr("Justify"), "justify", kJustify, std::size(kJustify));
            combo(tr("Align"), "align", kAlign, std::size(kAlign));
            number(tr("Gap"), "gap", 0.0f, 0.5f, 0.0f, 10000.0f, "%.0f");
        }
        bool group = get(node, "focusGroup", value);
        check(tr("Focus group"));
        if (checkbox(tr("Focus group"), &group)) {
            if (group) set("focusGroup", "");
            else unset("focusGroup");
        }
        itemTip("%s", tr("With a gamepad or keyboard: directions stay in it while they can, coming back goes to where the focus was, and Tab passes it as one stop"));
        bool safe = get(node, "safeArea", value);
        check(tr("Keep out of covered edges"));
        if (checkbox(tr("Keep out of covered edges"), &safe)) {
            if (safe) set("safeArea", "");
            else unset("safeArea");
        }
        itemTip("%s", tr("The children stay inside the part of the screen a notch, system bars or a TV's edge doesn't cover"));
        std::string pad;
        std::vector<float> p = get(node, "padding", pad) ? numbers(pad) : std::vector<float>{0.0f};
        if (p.size() == 2) p = {p[0], p[1], p[0], p[1]};
        if (p.size() == 1) p = {p[0], p[0], p[0], p[0]};
        label(tr("Padding"), "padding");
        if (p.size() == 4) {
            if (ImGui::DragFloat4("##padding", p.data(), 0.5f, 0.0f, 10000.0f, "%.0f")) {
                const bool same = p[0] == p[1] && p[1] == p[2] && p[2] == p[3];
                set("padding", same ? num(p[0]) : num(p[0]) + " " + num(p[1]) + " " + num(p[2]) + " " + num(p[3]));
            }
            itemTip(tr("top, right, bottom, left"));
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", pad.c_str());
        }
    }

    // ---- Style
    std::vector<std::string> styleNames; // what the node can name: the file's, then the theme's others
    for (const std::vector<Style>* list : {&m_doc.styles, &m_theme.styles})
        for (const Style& s : *list)
            if (!(style && (list == &m_doc.styles || s.name == style->name)) && std::find(styleNames.begin(), styleNames.end(), s.name) == styleNames.end()) styleNames.push_back(s.name);
    std::vector<std::string> used; // from every "style" line of the node
    for (const SourceItem& item : node.items) {
        const std::vector<std::string> w = words(item.line);
        if (item.child < 0 && !w.empty() && w[0] == "style") used.insert(used.end(), w.begin() + 1, w.end());
    }
    for (const std::string& n : used) // unknown ones too, so they can be taken off
        if (std::find(styleNames.begin(), styleNames.end(), n) == styleNames.end()) styleNames.push_back(n);
    if (node.kind != "board" || !styleNames.empty()) section(trn("Style"));
    if (!styleNames.empty()) {
        std::string joined;
        for (const std::string& n : used) joined += (joined.empty() ? "" : " ") + n;
        label(tr("Styles"), "style");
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
        itemTip("%s", tr("Named property groups from the theme or above the board. Later ones win; the node's own settings win over all"));
    }
    if (!style && canMakeStyle()) {
        row(tr("Reuse this look"));
        if (!window->SkipItems && ImGui::Button(tr("Make style from this node"))) m_makeStyle = true;
        itemTip("%s", tr("Moves its colors, corners, shadows and state looks into a style of the theme, to give to other nodes too"));
    }
    for (const char* key : {"fill", "color"}) {
        if (!get(node, key, value) || (node.kind == "board" && !style && key == std::string("fill"))) continue; // under Screen
        label(key == std::string("fill") ? tr("Fill") : tr("Text color"), key);
        if (std::string(key) == "color") {
            if (colorValue((std::string("##") + key).c_str(), value)) set(key, value);
            continue;
        }
        // One color, or a gradient: its kind, where it runs, and its colors with their places
        std::vector<std::string> w = words(value);
        const std::string kind = w.size() > 1 ? w[0] : std::string();
        const size_t places = kind == "linear" || kind == "radial" ? 4 : kind == "conic" ? 3 : 0;
        if (!places) {
            const float full = ImGui::CalcItemWidth(), more = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
            ImGui::SetNextItemWidth(full - more);
            if (colorValue("##fill", value)) set(key, value);
            const bool named = std::any_of(m_theme.resources.begin(), m_theme.resources.end(), [&](const Resource& r) { return r.kind == "paint" && "$" + r.name == value; }); // a gradient already
            if (!named) ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
            if (!named && iconButton(kIconAdd, tr("Make it a gradient"))) set(key, "linear 0 0 0 1 " + (value == "none" || value.empty() ? std::string("#FFFFFF") : value) + " #00000000");
            continue;
        }
        static constexpr const char* kKinds[] = {"linear", "radial", "conic"};
        static constexpr const char* kKindLabels[] = {trn("Along a line"), trn("From the middle"), trn("Around the middle")};
        std::vector<std::string> numbersOf(w.begin() + 1, w.begin() + static_cast<std::ptrdiff_t>(std::min(1 + places, w.size())));
        std::vector<GradientStop> stops;
        for (size_t i = 1 + places; i < w.size(); ++i) {
            float at = 0;
            if (!stops.empty() && stops.back().at.empty() && isNumber(w[i], at)) stops.back().at = w[i];
            else stops.push_back({w[i], ""});
        }
        std::string nextKind = kind;
        bool edited = false;
        const std::string own = kind == "linear" ? tr(kKindLabels[0]) : kind == "radial" ? tr(kKindLabels[1]) : tr(kKindLabels[2]);
        if (ImGui::BeginCombo("##fillkind", own.c_str())) {
            if (ImGui::Selectable(tr("One color")) && !stops.empty()) set(key, stops[0].color), nextKind.clear();
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(tr(kKindLabels[i]), kind == kKinds[i]) && kind != kKinds[i]) {
                    nextKind = kKinds[i], edited = true;
                    numbersOf = i == 0 ? std::vector<std::string>{"0", "0", "0", "1"} : i == 1 ? std::vector<std::string>{"0.5", "0.5", "0.5", "0.5"} : std::vector<std::string>{"0.5", "0.5", "0"};
                }
            ImGui::EndCombo();
        }
        if (nextKind.empty()) continue;
        for (size_t i = 0; i < numbersOf.size(); i += 2) {
            static constexpr const char* kPlaces[3][2] = {{trn("Start"), trn("End")}, {trn("Middle"), trn("Radius")}, {trn("Middle"), trn("Start angle")}};
            const bool angle = nextKind == "conic" && i == 2;
            float v[2] = {static_cast<float>(std::atof(numbersOf[i].c_str())), i + 1 < numbersOf.size() ? static_cast<float>(std::atof(numbersOf[i + 1].c_str())) : 0.0f};
            row(tr(kPlaces[nextKind == "linear" ? 0 : nextKind == "radial" ? 1 : 2][i / 2]));
            ImGui::PushID(static_cast<int>(i));
            const bool moved = angle ? ImGui::DragFloat("##place", v, 1.0f, -360.0f, 360.0f, "%.0f") : ImGui::DragFloat2("##place", v, 0.005f, -2.0f, 3.0f, "%.2f");
            ImGui::PopID();
            if (!moved) continue;
            numbersOf[i] = num(v[0]);
            if (i + 1 < numbersOf.size()) numbersOf[i + 1] = num(v[1]);
            edited = true;
        }
        edited |= gradientStops(stops);
        for (size_t i = 0; i < stops.size(); ++i) {
            ImGui::PushID(static_cast<int>(100 + i));
            const float full = row(i == 0 ? tr("Colors") : ""), gap = ImGui::GetStyle().ItemInnerSpacing.x, button = ImGui::GetFrameHeight();
            float at = stopPlaces(stops)[i];
            ImGui::SetNextItemWidth(full * 0.6f);
            edited |= colorValue("##stop", stops[i].color);
            ImGui::SameLine(0, gap);
            ImGui::SetNextItemWidth(std::max(full * 0.4f - gap * 2.0f - button, button));
            if (ImGui::DragFloat("##at", &at, 0.005f, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) stops[i].at = num(at), edited = true;
            ImGui::SameLine(0, gap);
            const bool isLast = i + 1 == stops.size();
            if (stops.size() > 2 && ImGui::Button("-", ImVec2(button, 0))) {
                stops.erase(stops.begin() + static_cast<std::ptrdiff_t>(i));
                edited = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
            if (isLast) {
                row("");
                if (iconButton(kIconAdd, tr("Add a color"))) stops.push_back(stops.back()), stops[stops.size() - 2].at.clear(), edited = true;
                break;
            }
        }
        if (!edited) continue;
        std::string line = nextKind;
        for (const std::string& n : numbersOf) line += " " + n;
        for (const GradientStop& s : stops) line += " " + s.color + (s.at.empty() ? "" : " " + s.at);
        set(key, line);
    }
    if (node.kind != "board" && node.kind != "use") {
        if (!get(node, "fill", value) && node.kind == "frame") {
            label(tr("Fill"), "fill");
            if (iconButton(kIconAdd, tr("Add fill"))) set("fill", "#FFFFFF33");
        }
        if (node.kind == "frame" || node.kind == "image") number(tr("Corner radius"), "radius", 0.0f, 0.5f, 0.0f, 10000.0f, "%.0f");
        number(tr("Opacity"), "opacity", 1.0f, 0.01f, 0.0f, 1.0f, "%.2f");
        if (others.empty()) transitionRow();
        if (node.kind == "frame" || node.kind == "image") {
            number(tr("Sweep"), "sweep", 1.0f, 0.005f, 0.0f, 1.0f, "%.2f");
            itemTip("%s", tr("How much of the shape or picture is drawn, clockwise from the top (cooldown rings). \"sweepField <field>\" takes it from the view model"));
        }
        if (node.kind != "slot") {
            combo(tr("Blend"), "blend", kBlendNames, std::size(kBlendNames));
            itemTip("%s", tr("How it goes over what is behind it. invert: white turns that to its negative, black changes nothing"));
        }
        if (node.kind == "frame" && (get(node, "clip", value) || get(node, "radius", value))) {
            bool round = get(node, "clip", value) && value == "round";
            check(tr("Cut the children to the corners"));
            if (checkbox(tr("Cut the children to the corners"), &round)) {
                if (round) set("clip", "round");
                else unset("clip");
            }
        }
    }

    // ---- Pickers: the project's fonts and pictures, read again every few seconds
    if ((node.kind == "text" || node.kind == "image") && m_time - m_assetListTime > 5.0) {
        refreshAssets();
    }
    if (node.kind == "text") {
        section(trn("Text"));
        std::string content;
        if (style || !others.empty()) { // the words are each node's own
        } else if (get(node, "content", content)) {
            ImGui::SetNextItemWidth(-1);
            if (inputLine("##content", content)) set("content", content);
            itemTip(tr("{field} inserts a view model value"));
            if (content.find('{') != 0 && ImGui::Button(tr("Make translatable"))) m_translate = true;
            itemTip(tr("Gives the text a strings key, so each language can say it its own way"));
        } else if (get(node, "key", content) && !window->SkipItems) drawWords(content);
        number(tr("Font size"), "fontSize", 24.0f, 0.25f, 1.0f, 1000.0f, "%.0f");
        std::string font;
        const bool hasFont = get(node, "font", font);
        label(tr("Font"), "font");
        if (ImGui::BeginCombo("##font", hasFont ? font.c_str() : tr("(default)"))) {
            if (ImGui::Selectable(tr("(default)"), !hasFont) && hasFont) unset("font");
            if (m_fontFiles.empty()) ImGui::TextDisabled(tr("No .ttf or .otf in assets/fonts"));
            for (const std::string& f : m_fontFiles)
                if (ImGui::Selectable(f.c_str(), hasFont && f == font)) set("font", f);
            ImGui::EndCombo();
        }
        combo(tr("Text align"), "textAlign", kTextAlign, std::size(kTextAlign));
        if (!get(node, "color", value)) {
            label(tr("Text color"), "color");
            if (ImGui::Button(tr("Set text color"))) set("color", "#FFFFFF");
        }
    }
    if (node.kind == "image") {
        section(trn("Image"));
        std::string src;
        const bool has = get(node, "src", src);
        label(tr("Image file"), "src");
        if (ImGui::BeginCombo("##src", has ? src.c_str() : tr("(none)"), ImGuiComboFlags_HeightLarge)) {
            if (m_imageFiles.empty()) ImGui::TextDisabled(tr("No pictures in assets/ui or assets/textures yet"));
            for (const std::string& f : m_imageFiles)
                if (ImGui::Selectable(f.c_str(), has && f == src)) set("src", f);
            ImGui::EndCombo();
        }
        if (!has) ImGui::TextDisabled(tr("Copy a PNG into assets/ui and pick it here"));
    }

    // ---- Behaviour: what the node does when the player uses it
    if (node.kind == "frame" || node.kind == "text" || node.kind == "image") {
        section(trn("Effects"));
        if (node.kind == "frame") {
            static constexpr std::pair<const char*, const char*> kShapes[] = {{"ellipse", trn("Ellipse")}, {"polygon 6", trn("Polygon")}, {"star 5 0.5", trn("Star")}, {"ring 0.2 0 270", trn("Ring")},
                                                                             {"path 100 100 M0 100 L50 0 L100 100 Z", trn("Path (SVG path data)")}};
            std::string shape;
            const bool has = get(node, "shape", shape);
            const std::string kind = has && !words(shape).empty() ? words(shape)[0] : std::string("box");
            const char* now = tr("Box");
            for (const auto& [line, name] : kShapes)
                if (std::string(line).rfind(kind, 0) == 0) now = tr(name);
            label(tr("Shape"), "shape");
            if (ImGui::BeginCombo("##shape", now)) {
                if (ImGui::Selectable(tr("Box"), kind == "box") && has) unset("shape");
                for (const auto& [line, name] : kShapes)
                    if (ImGui::Selectable(tr(name), std::string(line).rfind(kind, 0) == 0)) set("shape", line);
                ImGui::EndCombo();
            }
            if (has && kind != "box" && kind != "ellipse") {
                std::string rest = trim(shape.substr(kind.size()));
                row("");
                if (inputLine("##shapeline", rest)) set("shape", kind + " " + rest);
                itemTip("%s", tr("polygon: corners, rounding. star: points, inner radius, rounding. ring: thickness, start, sweep. path: width, height, SVG path data"));
            }
            wordsRow(tr("Stroke"), "stroke", {tr("Width"), "#FFFFFF"}, tr("Width and color"));
            if (get(node, "stroke", value)) {
                static constexpr const char* kSides[] = {"inside", "center", "outside"};
                static constexpr const char* kCaps[] = {"butt", "round", "square"};
                combo(tr("Stroke side"), "strokeAlign", kSides, std::size(kSides));
                wordsRow(tr("Dashes"), "dash", {tr("Drawn"), tr("Left out"), tr("Speed")}, tr("Lengths in units. A speed makes them run around the edge"));
                combo(tr("Line ends"), "strokeCap", kCaps, std::size(kCaps));
            }
            wordsRow(tr("Inner shadow"), "innerShadow", {"0", "4", "12", "0", "#00000080"}, tr("Across, down, blur, spread, color"));
            number(tr("Backdrop blur"), "backdropBlur", 0.0f, 0.25f, 0.0f, 200.0f, "%.0f");
            itemTip("%s", tr("Blurs what is behind the box"));
        }
        number(tr("Blur"), "blur", 0.0f, 0.25f, 0.0f, 200.0f, "%.0f");
        itemTip("%s", tr("Blurs this node and everything in it. \"on hide blur 12\" with a transition makes a screen go out of focus"));
        if (node.kind == "text") {
            static constexpr const char* kWriting[] = {"horizontal", "vertical"};
            static constexpr const char* kDirections[] = {"auto", "ltr", "rtl"};
            wordsRow(tr("Moving letters"), "effect", {"wave", tr("Amount"), tr("Speed")}, tr("wave, shake, bounce, swing, pulse or rainbow. For a part of the text: span 1 effect wave"));
            wordsRow(tr("Typewriter"), "typewriter", {"30", "pause", "0.2"}, tr("Letters a second; pause: rest after a sentence; fade: seconds each letter takes to appear"));
            if (get(node, "typewriter", value)) wordsRow(tr("When typed"), "typedAction", {tr("Action (optional)")}, tr("Fired when the last letter has appeared"));
            wordsRow(tr("Text gradient"), "textFill", {"linear", "0", "0", "0", "1", "#FFFFFF #FFC040"}, tr("Like the fill of a frame, over the whole text"));
            wordsRow(tr("Fit to the box"), "autoSize", {tr("Smallest"), tr("Largest")}, tr("The font size that fills the box, between these"));
            number(tr("Curve"), "curve", 0.0f, 0.5f, -360.0f, 360.0f, "%.0f");
            itemTip("%s", tr("Degrees: the line lies on an arc, its middle up"));
            combo(tr("Writing"), "writing", kWriting, std::size(kWriting));
            combo(tr("Direction"), "direction", kDirections, std::size(kDirections));
        }
        wordsRow(tr("Shadow"), "shadow", {"0", "4", "12", "0", "#00000080"}, tr("Across, down, blur, spread, color"));
        wordsRow(tr("Glow"), "glow", {tr("Size"), "#FFFFFF80"}, tr("Size and color"));
        if (node.kind == "image") {
            static constexpr const char* kFits[] = {"fill", "contain", "cover"};
            combo(tr("Fit"), "fit", kFits, std::size(kFits));
            itemTip("%s", tr("fill stretches the picture, contain shows all of it, cover fills the box and cuts the rest"));
            bool tile = get(node, "tile", value);
            check(tr("Repeat the picture"));
            if (checkbox(tr("Repeat the picture"), &tile)) {
                if (tile) set("tile", "");
                else unset("tile");
            }
            if (tile) wordsRow(tr("Moves"), "tileSpeed", {tr("Across"), tr("Down")}, tr("Units a second: a background that scrolls by itself"));
        }
        section(trn("Transform"));
        number(tr("Turn"), "turn", 0.0f, 0.5f, -3600.0f, 3600.0f, "%.0f");
        itemTip("%s", tr("Degrees, with everything in it"));
        wordsRow(tr("Zoom"), "zoom", {tr("Times"), tr("Times down")}, tr("1 is as it is. \"on hover zoom 1.05\" with a transition makes a button grow"));
        wordsRow(tr("Shift"), "shift", {tr("Across"), tr("Down")}, tr("Moves the drawing, not the layout"));
        number(node.kind == "text" ? tr("Slant") : tr("Skew"), "skew", 0.0f, 0.25f, -59.0f, 59.0f, "%.0f");
        wordsRow(tr("Tilt"), "tilt", {tr("Around x"), tr("Around y")}, tr("Degrees; 180 shows the back (a card that turns over)"));
        wordsRow(tr("Pivot"), "pivot", {"0.5", "0.5"}, tr("What it turns and zooms about: 0 0 is the top left corner, 1 1 the bottom right one"));
        bool back = get(node, "backHidden", value);
        check(tr("Hidden from behind"));
        if (checkbox(tr("Hidden from behind"), &back)) {
            if (back) set("backHidden", "");
            else unset("backHidden");
        }
        itemTip("%s", tr("Not drawn while its back shows: one side of a card"));
    }
    if (!doesSomething) behaviour(), gameData();
    if (!style && others.empty() && node.kind != "board" && node.kind != "use") {
        std::string line;
        if (!style || !style->name.empty()) {
            section(trn("Sound"));
            const std::vector<std::string>& events = projectSounds();
            struct Moment {
                const char *key, *name, *tip;
            };
            static constexpr Moment kMoments[] = {
                {"sound press", trn("Pressed##sound"), trn("A click, Enter or a gamepad's button on it")},
                {"sound focus", trn("Focused"), trn("The keys or a gamepad come to it, or the mouse points at it")},
                {"sound change", trn("Changed"), trn("A slider's step, a choice, a letter in a text input")},
                {"sound refuse", trn("Refused"), trn("Pressed while it is disabled")},
                {"sound open", trn("Opens"), trn("A screen, a popup or a frame that shows")},
                {"sound close", trn("Closes"), trn("A screen, a popup or a frame that goes")},
            };
            for (const Moment& m : kMoments) {
                std::string v, usual;
                const bool has = get(node, m.key, v);
                themeLine(m_themeText, m.key, usual);
                label(tr(m.name), m.key);
                if (soundCombo(m.key, has, v, usual.empty() ? tr("(none)") : trf("(theme) %s", usual.c_str()), events)) v.empty() ? unset(m.key) : set(m.key, v);
                itemTip("%s", tr(m.tip));
            }
        }
        section(trn("Accessibility"));
        static constexpr const char* kReads[] = {"button", "heading", "image", "text", "group", "dialog", "progress", "toggle", "choice", "none"};
        static constexpr const char* kMirror[] = {"off", "picture"};
        wordsRow(tr("Spoken name"), "label", {tr("Text or key")}, tr("What a screen reader says for this. A button without texts needs one"));
        wordsRow(tr("Spoken hint"), "hint", {tr("Text or key")}, tr("Said after the name: what it does"));
        wordsRow(tr("Spoken value"), "value", {tr("Text or key")}, tr("Said as its value, and again when it changes: a slider's 85 cm, what two arrows choose"));
        combo(tr("Spoken as"), "role", kReads, std::size(kReads));
        bool live = get(node, "live", line), quiet = get(node, "unread", line), still = get(node, "keepMotion", line);
        check(tr("Said when it changes"));
        if (checkbox(tr("Said when it changes"), &live)) live ? set("live", "") : unset("live");
        check(tr("Not read"));
        if (checkbox(tr("Not read"), &quiet)) quiet ? set("unread", "") : unset("unread");
        itemTip("%s", tr("For decoration: a screen reader passes over it and what is in it"));
        check(tr("Moves with reduced motion too"));
        if (checkbox(tr("Moves with reduced motion too"), &still)) still ? set("keepMotion", "") : unset("keepMotion");
        combo(tr("In a mirrored screen"), "mirror", kMirror, std::size(kMirror));
        itemTip("%s", tr("off: keeps its order from left to right (a map, media keys). picture: turns the picture around too (an arrow)"));
        if (node.kind == "text") {
            bool own = get(node, "textScale", line);
            check(tr("Keeps its text size"));
            if (checkbox(tr("Keeps its text size"), &own)) own ? set("textScale", "off") : unset("textScale");
            itemTip("%s", tr("Not larger with the player's text size: for icon fonts and logos"));
        }
    }
    window->SkipItems = skipWas;
    return changed;
}

void App::refreshAssets() {
    m_assetListTime = m_time;
    m_imageFiles.clear();
    m_fontFiles.clear();
    for (const char* folder : {"ui", "textures"}) listAssets(m_host.assets / folder, std::string(folder) + "/", {".png", ".jpg", ".jpeg", ".svg"}, true, m_imageFiles);
    listAssets(m_host.assets / "fonts", "", {".ttf", ".otf"}, false, m_fontFiles);
}

// Only what was changed goes over: of a pair like "pos 10 20" the one number that is new, of the styles the one that was put on
// or taken off. A node the property means nothing to (a font size on a frame) is left alone
void App::spreadEdits(const SourceNode& was) {
    const auto valueOf = [this](const SourceNode& n, const std::string& key) {
        std::string v;
        getStyledProperty(n, key, m_doc, m_theme, v);
        return words(v);
    };
    const auto isOneOf = [](const std::string& key, std::initializer_list<const char*> keys) {
        return std::any_of(keys.begin(), keys.end(), [&](const char* k) { return key == k; });
    };
    for (const Path& p : m_also) {
        SourceNode* n = findNode(m_source, p);
        if (!n) continue;
        const int d = docNode(p);
        const bool placed = d > 0 && !m_doc.nodes[static_cast<size_t>(d)].absolute &&
                            m_doc.nodes[static_cast<size_t>(m_doc.nodes[static_cast<size_t>(d)].parent)].layout != LayoutKind::None;
        for (const Edit& e : m_edits) {
            const bool sameKind = n->kind == was.kind;
            bool takes = sameKind || isOneOf(e.key, {"pos", "size", "constraints"}) || (n->kind != "use" && isOneOf(e.key, {"opacity", "style"})) ||
                         (isOneOf(e.key, {"fill", "radius"}) && isOneOf(n->kind, {"frame", "image"}));
            if (placed && isOneOf(e.key, {"pos", "constraints"})) takes = false;
            if (!takes) continue;
            if (e.removed && e.key != "style") {
                removeProperty(*n, e.key);
                continue;
            }
            const std::vector<std::string> before = valueOf(was, e.key), now = words(e.value);
            std::vector<std::string> own = valueOf(*n, e.key);
            if (e.key == "style") {
                std::erase_if(own, [&](const std::string& s) {
                    return std::find(before.begin(), before.end(), s) != before.end() && std::find(now.begin(), now.end(), s) == now.end();
                });
                for (const std::string& s : now)
                    if (std::find(before.begin(), before.end(), s) == before.end() && std::find(own.begin(), own.end(), s) == own.end()) own.push_back(s);
            } else if (isOneOf(e.key, {"pos", "size", "constraints"}) && now.size() == 2) {
                if (own.size() != 2) { // no line: what it stands for
                    NodeBox b{};
                    if (e.key == "pos") own = {"0", "0"};
                    else if (e.key == "constraints") own = {"left", "top"};
                    else if (n->kind == "text") own = {"hug", "hug"};
                    else own = boxOf(p, b) ? words(wholePair(b.w, b.h)) : now;
                }
                std::vector<std::string> old = before; // the first node's row showed the same defaults
                if (NodeBox b{}; old.size() != 2) {
                    if (e.key == "pos") old = {"0", "0"};
                    else if (e.key == "constraints") old = {"left", "top"};
                    else old = was.kind == "text" ? words("hug hug") : selectedBox(b) ? words(wholePair(b.w, b.h)) : words("- -");
                }
                for (size_t i = 0; i < 2; ++i)
                    if (now[i] != old[i]) own[i] = now[i];
            } else own = now;
            std::string line;
            for (const std::string& w : own) line += (line.empty() ? "" : " ") + w;
            if (line.empty()) removeProperty(*n, e.key);
            else setProperty(*n, e.key, line);
        }
    }
}

void App::drawProperties() {
    bool* open = m_shell.dock.panel("Properties"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconInspector, "Properties").c_str(), open);
    SourceNode* n = m_hasSelection && m_sourceError.empty() ? findNode(m_source, m_selected) : nullptr;
    if (!n) {
        if (!m_file.empty()) mkkit::emptyState(m_sourceError.empty() ? tr("Select a node in the tree or the preview") : tr("Fix the source first"));
        ImGui::End();
        return;
    }
    mkkit::searchField("##propertyfilter", tr("Find a setting"), m_propertyFilter, sizeof m_propertyFilter);
    ImGui::BeginDisabled(m_source.exported);
    // Edits apply on every key (the preview follows); one undo step per field edit
    auto field = [&](const char* label, std::string& value) {
        const std::string before = m_text;
        const bool changed = inputLine(label, value);
        if (ImGui::IsItemActivated()) m_lastSnapshot = before;
        if (changed) sourceEdited();
        if (ImGui::IsItemDeactivatedAfterEdit() && m_lastSnapshot != m_text) pushUndo(m_lastSnapshot);
        return changed;
    };
    if (m_also.empty()) {
        form::label(n->kind.c_str());
        field("##name", n->name);
        n = findNode(m_source, m_selected);
    } else {
        ImGui::TextUnformatted(trf("%d nodes selected", static_cast<int>(m_also.size() + 1)).c_str());
        ImGui::TextDisabled("%s", trf("Showing the values of %s", n->name.c_str()).c_str());
    }
    if (n) {
        const std::string before = m_text;
        const SourceNode was = m_also.empty() ? SourceNode{} : *n;
        if (drawInspector(*n)) {
            if (!m_also.empty()) spreadEdits(was);
            if (!m_inspectorActive) { // one undo step per drag or pick
                pushUndo(before);
                m_inspectorActive = true;
            }
            sourceEdited();
            n = findNode(m_source, m_selected);
        }
        if (const int what = std::exchange(m_arrangePick, -1); what >= 0) { // not inside drawInspector: it holds the node
            arrange(what);
            n = findNode(m_source, m_selected);
        }
        if (std::exchange(m_makeStyle, false)) { // not inside drawInspector: it holds the node
            makeStyleFromNode();
            n = findNode(m_source, m_selected);
        }
        if (std::exchange(m_translate, false)) {
            makeTranslatable(m_selected);
            n = findNode(m_source, m_selected);
        }
        if (!ImGui::IsAnyItemActive()) m_inspectorActive = false;
    }
    const bool linesShown = n && m_also.empty() && (m_propertyFilter[0] || sectionOpen(trn("All lines")));
    if (!linesShown) {
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    int remove = -1;
    for (size_t i = 0; i < n->items.size(); ++i) {
        SourceItem& item = n->items[i];
        if (!isPropertyItem(item)) continue;
        if (m_propertyFilter[0] && !ImStristr(item.line.c_str(), nullptr, m_propertyFilter, nullptr)) continue;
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
        ImGui::End();
        return;
    }
    if (m_externalChange) {
        ImGui::TextColored(mkkit::warning(), tr("Changed on disk."));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Put both together"))) mergeFromDisk();
        ImGui::SetItemTooltip("%s", tr("Goes by nodes and their properties. Where both changed the same one, yours stays and Problems lists it"));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Reload (drop my edits)"))) reloadFromDisk();
    }
    const std::string before = m_text;
    if (inputMultiline("##text", m_text, ImVec2(-1, -1), ImGuiInputTextFlags_AllowTabInput)) textChanged();
    if (ImGui::IsItemActivated()) m_lastSnapshot = before;
    if (ImGui::IsItemDeactivatedAfterEdit() && m_lastSnapshot != m_text) pushUndo(m_lastSnapshot);
    ImGui::End();
}

void App::drawProblems() {
    bool* open = m_shell.dock.panel("Problems"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconWarning, "Problems").c_str(), open);
    if (!m_sourceError.empty()) ImGui::TextColored(mkkit::danger(), "%s", m_sourceError.c_str());
    if (m_screen != kNoScreen)
        for (const std::string& e : m_ui->info(m_screen).errors) ImGui::TextColored(mkkit::danger(), "%s", e.c_str());
    for (const std::string& e : m_themeErrors) ImGui::TextColored(mkkit::danger(), "%s", e.c_str());
    for (const std::string& p : m_focusMap.problems) ImGui::TextColored(mkkit::warning(), "%s", p.c_str());
    bool noFont = m_screen == kNoScreen; // with a screen open, only when it has text the runtime couldn't draw
    for (const std::string& w : otherWarnings())
        if (lacksFonts() && w.rfind("UI: no fonts in ", 0) == 0) noFont = true; // said below, in the user's language
        else ImGui::TextColored(mkkit::warning(), "%s", w.c_str());
    if (lacksFonts() && noFont) ImGui::TextColored(mkkit::warning(), "%s", tr("This project has no font, so text doesn't show"));
    if (lacksFonts() && mkkit::actionButton(kIconAdd, tr("Add a starter font and theme"), {.iconFont = iconFont})) addStarterFiles();
    if (!m_actions.empty()) {
        ImGui::Separator();
        for (auto it = m_actions.rbegin(); it != m_actions.rend(); ++it) ImGui::TextDisabled(tr("action %s"), it->c_str());
    }
    ImGui::End();
}

// Before a quit, another file or another project: nothing is saved or dropped without the answer
void App::keepUnsaved() {
    const bool ok = m_recovery.update(m_time, [this] {
        std::vector<mkkit::RecoveryFile> files;
        for (const std::string& f : unsavedScreens()) files.push_back({"assets/" + ownPath(f), f == m_file ? m_text : m_kept.at(f).text});
        if (themeDirty()) files.push_back({std::string("assets/") + kThemeFile, m_themeText});
        return files;
    });
    if (!ok) m_notices.warn(mkkit::recoveryWriteProblem());
    if (mkkit::recoveryDialog(m_recovery, iconFont) != mkkit::RecoveryAnswer::Recover) return;
    const std::string assets = "assets/", theme = assets + kThemeFile;
    const std::vector<mkkit::RecoveryFile> files = m_recovery.take();
    for (const mkkit::RecoveryFile& f : files) { // the screen first: opening it starts a new undo history
        if (f.path == theme || f.path.rfind(assets, 0) != 0) continue;
        const std::string file = f.path.substr(assets.size());
        std::string onDisk;
        if (!m_host.readFile(file, onDisk)) { // the screen is gone: the recovered text is all there is
            if (!mkcontract::writeFile(mkcontract::utf8Of(m_host.assets / pathOf(file)), f.text)) {
                notify(trf("Cannot write %s", file.c_str()), true);
                continue;
            }
            scanFiles();
        }
        if (!openFile(file)) continue;
        snapshot();
        m_text = m_lastSnapshot = f.text;
        textChanged();
    }
    for (const mkkit::RecoveryFile& f : files) {
        if (f.path != theme) continue;
        snapshot();
        m_themeText = f.text;
        themeEdited();
    }
}

void App::drawUnsavedDialog() {
    if (m_pendingAction == 0) return;
    const auto proceed = [this] {
        const int action = std::exchange(m_pendingAction, 0);
        if (action == 1) m_quitConfirmed = true;
        else if (action == 2) openFile(std::string(m_pendingFile));
        else if (action == 3) openProject(std::string(m_pendingProject));
        else if (action == 4) dropTab(std::string(m_closing));
    };
    const bool closing = m_pendingAction == 4; // one screen: the theme's edits stay open
    std::vector<std::string> files;
    if (closing) files.push_back("assets/" + ownPath(m_closing));
    else
        for (const std::string& f : unsavedScreens()) files.push_back("assets/" + ownPath(f));
    if (!closing && themeDirty()) files.push_back(std::string("assets/") + kThemeFile);
    switch (mkkit::unsavedDialog(files, iconFont)) {
    case mkkit::UnsavedAnswer::Save:
        if (closing ? (m_closing == m_file || openFile(std::string(m_closing))) && saveScreen() : saveAll()) proceed(); // else the notice says why, and the question stays
        break;
    case mkkit::UnsavedAnswer::Discard:
        if (!closing) { // drop the edits
            m_savedText = m_text;
            for (auto& [file, kept] : m_kept) kept.savedText = kept.text;
            m_themeSaved = m_themeText;
        }
        proceed();
        break;
    case mkkit::UnsavedAnswer::Cancel: m_pendingAction = 0, m_goToLine = 0; break;
    case mkkit::UnsavedAnswer::None: break;
    }
}

// ---------------------------------------------------------------- Library, components, new screens

} // namespace mkui::tool
