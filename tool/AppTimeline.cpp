// MkUI window: Timeline panel, the "animate" blocks of the open screen and the theme as tracks of keys.
#include "AppShared.h"

namespace mkui::tool {
namespace {

constexpr const char* kLoops[] = {"loop", "once", "pingpong"};
struct EasingChoice {
    const char* name;
    const char* label;
};
constexpr EasingChoice kEasingChoices[] = {{"linear", trn("Even")}, {"easeIn", trn("Slow start")}, {"easeOut", trn("Slow end")}, {"easeInOut", trn("Slow start and end")},
                                           {"easeOutQuad", trn("Slow end, gentle")}, {"easeOutExpo", trn("Slow end, sharp")}, {"easeInBack", trn("Draws back first")},
                                           {"easeOutBack", trn("Goes past and back")}, {"easeOutElastic", trn("Elastic")}, {"easeOutBounce", trn("Bounces")},
                                           {"spring", trn("Spring")}, {"steps(6)", trn("In 6 steps")}, {"hold", trn("Stays, then jumps")}};
constexpr float kSnap = 0.05f; // seconds, Ctrl: free

const char* loopLabel(const std::string& loop) {
    return loop == "once" ? tr("Once") : loop.rfind("pingpong", 0) == 0 ? tr("Back and forth") : tr("Again and again");
}
const char* easingLabel(const std::string& e) {
    if (e.empty()) return tr("Even");
    for (const EasingChoice& c : kEasingChoices)
        if (e == c.name) return tr(c.label);
    return e.c_str(); // one with its own numbers: bezier(...), spring(...)
}
const char* propertyLabel(const std::string& p) {
    static constexpr const char* kLabels[] = {trn("Opacity"), trn("Brightness"), trn("Corner radius"), trn("Fill"), trn("Text color"), trn("Tint"),
                                              trn("Move across"), trn("Move down"), trn("Scale"), trn("Rotation"), trn("Sweep"),
                                              trn("Turn"), trn("Zoom across"), trn("Zoom down"), trn("Skew"), trn("Tilt around x"), trn("Tilt around y")};
    for (size_t i = 0; i < std::size(kAnimPropNames); ++i)
        if (p == kAnimPropNames[i]) return tr(kLabels[i]);
    return p.c_str();
}
bool isColor(const std::string& p) { return p == "fill" || p == "color" || p == "tint"; }

// The two values a new track starts with: from something to how the node is
std::pair<const char*, const char*> startValues(const std::string& p) {
    if (isColor(p)) return {"#FFFFFF", "#FFFFFF"};
    if (p == "x") return {"-40", "0"};
    if (p == "y") return {"20", "0"};
    if (p == "scale") return {"0.8", "1"};
    if (p == "rotation" || p == "turn") return {"0", "360"};
    if (p == "zoomX" || p == "zoomY") return {"0.8", "1"};
    if (p == "skew") return {"-10", "0"};
    if (p == "tiltX" || p == "tiltY") return {"180", "0"};
    if (p == "radius") return {"0", "12"};
    if (p == "brightness") return {"1", "1.3"};
    return {"0", "1"};
}

bool isKey(const AnimationKey& k, const std::string& property, f32 time) { return k.property == property && std::fabs(k.time - time) < 5e-4f; }

// Its value at a time by the keys around it, evenly (a start for a new key)
std::string valueAt(const AnimationBlock& b, const std::string& property, f32 time) {
    const AnimationKey *before = nullptr, *after = nullptr;
    for (const AnimationKey& k : b.keys) {
        if (k.property != property) continue;
        if (k.time <= time && (!before || k.time >= before->time)) before = &k;
        if (k.time >= time && (!after || k.time < after->time)) after = &k;
    }
    if (!before || !after) return before ? before->value : after ? after->value : "0";
    float a = 0, c = 0;
    if (isColor(property) || !isNumber(before->value, a) || !isNumber(after->value, c) || after->time <= before->time) return before->value;
    return num(std::round((a + (c - a) * (time - before->time) / (after->time - before->time)) * 100.0f) / 100.0f);
}

} // namespace

int App::timelineNode(const std::string& name) const {
    if (m_hasSelection && !m_selected.empty())
        if (const int node = docNode(m_selected); node >= 0) return node;
    for (size_t i = 0; i < m_doc.nodes.size(); ++i) {
        const Node& n = m_doc.nodes[i];
        if (n.hasPlay && n.play == name) return static_cast<int>(i);
        for (const StateOverride& s : n.states)
            if (s.hasPlay && s.play == name) return static_cast<int>(i);
    }
    return -1;
}

void App::timelinePlay(const std::string& name) {
    SourceNode* n = canEditNode() ? findNode(m_source, m_selected) : nullptr;
    if (!n) return;
    std::string old;
    snapshot();
    if (getProperty(*n, "play", old) && old == name) removeProperty(*n, "play");
    else setProperty(*n, "play", name);
    sourceEdited();
}

void App::timelineWrite(const AnimationBlock& block) {
    std::string& text = m_timeline.theme ? m_themeText : m_text;
    const std::string before = text;
    if (setAnimation(text, block) == 0 || text == before) return;
    if (m_timeline.theme) return changeTheme(before);
    if (!m_inspectorActive) pushUndo(before), m_inspectorActive = true;
    textChanged();
}

bool App::timelineTracks(AnimationBlock& block) {
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const float d = form::dpi(), row = ImGui::GetFrameHeight(), labels = 130.0f * d, pad = 10.0f * d;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(60.0f * d, ImGui::GetContentRegionAvail().x - labels - row - pad * 2.0f), left = origin.x + labels + pad;
    const float seconds = std::max(block.duration, 0.05f);
    const auto xOf = [&](f32 t) { return left + t / seconds * width; };
    const auto timeAt = [&](float x, f32 most) {
        f32 t = (x - left) / width * seconds;
        if (!io.KeyCtrl) t = std::round(t / kSnap) * kSnap;
        return std::clamp(std::round(t * 1000.0f) / 1000.0f, 0.0f, most);
    };
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(6)), text = ImGui::GetColorU32(mkkit::gray(11)), accent = ImGui::GetColorU32(form::accent());
    bool changed = false;

    // The ruler: click or drag to look at a time
    ImGui::SetCursorScreenPos(ImVec2(left - pad, origin.y));
    ImGui::InvisibleButton("##ruler", ImVec2(width + pad * 2.0f, row));
    if (ImGui::IsItemActive()) m_timeline.time = timeAt(io.MousePos.x, seconds), m_timeline.held = true, m_timeline.playing = false;
    float step = 0.05f; // marks at least 50 px apart
    for (const float s : {0.05f, 0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f})
        if (step = s; s / seconds * width >= 50.0f * d) break;
    for (int i = 0; static_cast<float>(i) * step <= seconds + 1e-4f; ++i) {
        const float x = xOf(static_cast<float>(i) * step);
        draw.AddLine(ImVec2(x, origin.y + row * 0.7f), ImVec2(x, origin.y + row), text, d);
        draw.AddText(ImVec2(x + 3.0f * d, origin.y + 1.0f * d), text, num(static_cast<float>(i) * step).c_str());
    }

    std::vector<std::string> properties;
    for (const AnimationKey& k : block.keys)
        if (std::find(properties.begin(), properties.end(), k.property) == properties.end()) properties.push_back(k.property);
    float y = origin.y + row + 2.0f * d;
    for (const std::string& property : properties) {
        ImGui::PushID(property.c_str());
        const float middle = y + row * 0.5f, half = 5.0f * d;
        ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(propertyLabel(property));
        draw.AddLine(ImVec2(left, middle), ImVec2(left + width, middle), line, d);
        ImGui::SetCursorScreenPos(ImVec2(left - pad, y));
        ImGui::InvisibleButton("##track", ImVec2(width + pad * 2.0f, row));
        const bool hovered = ImGui::IsItemHovered();
        AnimationKey* near = nullptr;
        for (AnimationKey& k : block.keys)
            if (k.property == property && std::fabs(xOf(k.time) - io.MousePos.x) <= half + 3.0f * d && (!near || std::fabs(xOf(k.time) - io.MousePos.x) < std::fabs(xOf(near->time) - io.MousePos.x))) near = &k;
        if (ImGui::IsItemActivated()) {
            m_timeline.picked = m_timeline.dragging = near != nullptr;
            if (near) m_timeline.property = property, m_timeline.keyTime = m_timeline.time = near->time, m_timeline.held = true, m_timeline.playing = false;
        }
        if (hovered && !near && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const f32 t = timeAt(io.MousePos.x, seconds);
            if (std::none_of(block.keys.begin(), block.keys.end(), [&](const AnimationKey& k) { return isKey(k, property, t); })) {
                block.keys.push_back({t, property, valueAt(block, property, t), {}, 0});
                m_timeline.property = property, m_timeline.keyTime = m_timeline.time = t;
                m_timeline.picked = m_timeline.held = changed = true, m_timeline.playing = false;
            }
        } else if (ImGui::IsItemActive() && m_timeline.dragging && m_timeline.property == property && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * d)) {
            // Without a duration line the last key is the end, so dragging it out makes the animation longer
            const f32 t = timeAt(io.MousePos.x, block.timed ? seconds : 600.0f);
            const bool taken = std::any_of(block.keys.begin(), block.keys.end(), [&](const AnimationKey& k) { return isKey(k, property, t); });
            for (AnimationKey& k : block.keys)
                if (!taken && isKey(k, property, m_timeline.keyTime)) {
                    k.time = m_timeline.keyTime = m_timeline.time = t;
                    changed = true;
                    break;
                }
            if (changed && !block.timed) {
                block.duration = 0.05f;
                for (const AnimationKey& k : block.keys) block.duration = std::max(block.duration, k.time);
            }
        } else if (hovered && !near) ImGui::SetItemTooltip("%s", tr("Double-click for a new key"));
        if (ImGui::IsItemDeactivated()) m_timeline.dragging = false;
        for (const AnimationKey& k : block.keys) {
            if (k.property != property) continue;
            const float x = xOf(k.time);
            const bool on = m_timeline.picked && m_timeline.property == property && isKey(k, property, m_timeline.keyTime);
            float rgba[4];
            const ImU32 fill = isColor(property) && parseHex(k.value, rgba) ? ImGui::GetColorU32(ImVec4(rgba[0], rgba[1], rgba[2], 1.0f)) : on ? accent : text;
            draw.AddQuadFilled(ImVec2(x, middle - half), ImVec2(x + half, middle), ImVec2(x, middle + half), ImVec2(x - half, middle), fill);
            if (on || (hovered && near == &k)) draw.AddQuad(ImVec2(x, middle - half - 2 * d), ImVec2(x + half + 2 * d, middle), ImVec2(x, middle + half + 2 * d), ImVec2(x - half - 2 * d, middle), accent, 1.5f * d);
        }
        ImGui::SetCursorScreenPos(ImVec2(left + width + pad, y));
        if (iconButton(kIconDelete, tr("Remove this track"))) {
            std::erase_if(block.keys, [&](const AnimationKey& k) { return k.property == property; });
            m_timeline.picked = false, changed = true;
        }
        ImGui::PopID();
        y += row + 2.0f * d;
        if (changed) break; // block.keys moved
    }
    if (m_timeline.held || m_timeline.playing) {
        const float x = xOf(std::min(m_timeline.time, seconds));
        draw.AddLine(ImVec2(x, origin.y + row * 0.4f), ImVec2(x, y), accent, 1.5f * d);
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
    ImGui::SetNextItemWidth(labels);
    if (ImGui::BeginCombo("##track", tr("Add a track"))) {
        for (const char* p : kAnimPropNames) {
            if (std::find(properties.begin(), properties.end(), p) != properties.end() || !ImGui::Selectable(propertyLabel(p))) continue;
            const auto [from, to] = startValues(p);
            block.keys.push_back({0.0f, p, from, {}, 0});
            block.keys.push_back({block.duration, p, to, {}, 0});
            changed = true;
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool App::timelineKey(AnimationBlock& block) {
    const auto it = m_timeline.picked ? std::find_if(block.keys.begin(), block.keys.end(), [&](const AnimationKey& k) { return isKey(k, m_timeline.property, m_timeline.keyTime); })
                                      : block.keys.end();
    if (it == block.keys.end()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", tr("Click a key to change it, drag it to move it in time (Ctrl: freely)"));
        return false;
    }
    AnimationKey& k = *it;
    bool changed = false;
    const float field = 110.0f * form::dpi();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(propertyLabel(k.property));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(field);
    f32 t = k.time;
    if (ImGui::DragFloat("##time", &t, 0.005f, 0.0f, block.timed ? block.duration : 600.0f, tr("%.3f s"), ImGuiSliderFlags_AlwaysClamp) &&
        std::none_of(block.keys.begin(), block.keys.end(), [&](const AnimationKey& o) { return &o != &k && isKey(o, k.property, t); })) {
        k.time = m_timeline.keyTime = m_timeline.time = std::round(t * 1000.0f) / 1000.0f;
        if (!block.timed) {
            block.duration = 0.05f;
            for (const AnimationKey& o : block.keys) block.duration = std::max(block.duration, o.time);
        }
        changed = true;
    }
    ImGui::SameLine();
    float v = 0;
    ImGui::SetNextItemWidth(isColor(k.property) ? field * 1.8f : field);
    if (isColor(k.property)) changed |= colorValue("##value", k.value);
    else if (isNumber(k.value, v)) {
        const bool pixels = k.property == "x" || k.property == "y" || k.property == "rotation" || k.property == "radius" || k.property == "turn" || k.property == "skew" || k.property == "tiltX" || k.property == "tiltY";
        if (ImGui::DragFloat("##value", &v, pixels ? 0.5f : 0.01f, 0.0f, 0.0f, "%g")) k.value = num(std::round(v * 100.0f) / 100.0f), changed = true;
    } else changed |= inputLine("##value", k.value) && words(k.value).size() == 1; // a $number
    ImGui::SameLine();
    ImGui::SetNextItemWidth(field * 1.5f);
    if (ImGui::BeginCombo("##easing", k.easing.empty() ? tr("As the animation") : easingLabel(k.easing), ImGuiComboFlags_HeightLargest)) {
        if (ImGui::Selectable(tr("As the animation"), k.easing.empty())) k.easing.clear(), changed = true;
        for (const auto& [e, label] : kEasingChoices)
            if (ImGui::Selectable(tr(label), k.easing == e)) k.easing = e, changed = true;
        ImGui::SeparatorText(tr("Curve"));
        changed |= curveEditor(k.easing);
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tr("How the value gets to this key from the one before"));
    ImGui::SameLine();
    if (iconButton(kIconDelete, tr("Remove this key")) || (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))) {
        block.keys.erase(it);
        m_timeline.picked = false, changed = true;
    }
    return changed;
}

void App::drawTimeline(double dt) {
    const auto release = [this] {
        if (m_screen != kNoScreen) m_ui->setPreviewAnimation(m_screen, -1, {}, 0.0f);
    };
    bool* open = m_shell.dock.panel("Timeline"); // nullptr: closed
    if (!open) return release();
    dockBeside("Problems");
    const bool visible = ImGui::Begin(panelTitle(kIconTimeline, "Timeline").c_str(), open);
    if (!visible || m_file.empty() || !m_sourceError.empty()) {
        if (visible) mkkit::emptyState(m_file.empty() ? tr("Pick a .ui file on the left") : tr("Fix the source first"));
        release();
        ImGui::End();
        return;
    }
    const std::vector<AnimationBlock> own = animationBlocks(m_text), shared = animationBlocks(m_themeText);
    const auto find = [&](const std::string& name, bool theme) -> const AnimationBlock* {
        for (const AnimationBlock& b : theme ? shared : own)
            if (b.name == name) return &b;
        return nullptr;
    };
    const auto pick = [&](const std::string& name, bool theme) {
        m_timeline.name = name, m_timeline.theme = theme;
        m_timeline.time = 0.0f, m_timeline.playing = m_timeline.held = m_timeline.picked = m_timeline.dragging = false;
    };
    const AnimationBlock* shown = find(m_timeline.name, m_timeline.theme);
    if (!shown && !(own.empty() && shared.empty())) { // the first there is
        pick(own.empty() ? shared[0].name : own[0].name, own.empty());
        shown = find(m_timeline.name, m_timeline.theme);
    }

    const float d = form::dpi();
    const bool readOnly = !m_timeline.theme && m_source.exported;
    ImGui::SetNextItemWidth(180.0f * d);
    if (ImGui::BeginCombo("##animation", shown ? shown->name.c_str() : tr("(none)"))) {
        for (const bool theme : {false, true}) {
            const std::vector<AnimationBlock>& list = theme ? shared : own;
            if (!list.empty()) ImGui::SeparatorText(theme ? tr("In the theme") : tr("In this screen"));
            for (const AnimationBlock& b : list)
                if (ImGui::Selectable((b.name + (theme ? "##t" : "##s")).c_str(), shown == &b)) pick(b.name, theme);
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(m_source.exported);
    if (iconButton(kIconAdd, tr("New animation in this screen"))) m_timeline.fresh[0] = 0, ImGui::OpenPopup("##fresh");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##fresh")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(200.0f * d);
        const bool enter = ImGui::InputTextWithHint("##name", tr("Name"), m_timeline.fresh, sizeof m_timeline.fresh, ImGuiInputTextFlags_EnterReturnsTrue);
        if (enter && validThemeName(m_timeline.fresh) && !find(m_timeline.fresh, false)) {
            AnimationBlock b;
            b.name = m_timeline.fresh, b.loop = "once", b.easing = "easeOut", b.duration = 0.4f;
            b.keys = {{0.0f, "opacity", "0", {}, 0}, {0.4f, "opacity", "1", {}, 0}};
            const std::string before = m_text;
            if (setAnimation(m_text, b)) {
                pushUndo(before);
                textChanged();
                pick(b.name, false);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        ImGui::End(); // the lists above are of the text before
        return;
    }
    if (!shown) {
        ImGui::Spacing();
        ImGui::TextDisabled("%s", tr("No animations yet: add one with +"));
        release();
        ImGui::End();
        return;
    }
    AnimationBlock block = *shown;
    const int node = timelineNode(block.name);
    ImGui::SameLine();
    ImGui::BeginDisabled(node < 0);
    if (iconButton(m_timeline.playing || m_timeline.held ? kIconStop : kIconPlay, m_timeline.playing || m_timeline.held ? tr("Stop") : tr("Play"))) {
        const bool start = !m_timeline.playing && !m_timeline.held;
        m_timeline.playing = start, m_timeline.held = false, m_timeline.time = 0.0f;
    }
    ImGui::EndDisabled();
    if (node < 0) ImGui::SetItemTooltip("%s", tr("Select a node to see the animation on it"));
    ImGui::SameLine();
    ImGui::BeginDisabled(readOnly);
    bool changed = false;
    if (canEditNode() && m_also.empty()) {
        std::string plays;
        const SourceNode* n = findNode(m_source, m_selected);
        bool on = n && getProperty(*n, "play", plays) && plays == block.name;
        if (checkbox(trf("%s plays it", n ? n->name.c_str() : "").c_str(), &on)) {
            timelinePlay(block.name);
            ImGui::EndDisabled();
            ImGui::End(); // the text changed under the block
            return;
        }
        ImGui::SetItemTooltip("%s", tr("The node's \"play\" line. For a state, write \"on hover play <name>\" or \"on hide play <name>\" in its lines"));
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(!block.plain);
    ImGui::SetNextItemWidth(130.0f * d);
    if (ImGui::BeginCombo("##loop", loopLabel(block.loop))) {
        for (const char* l : kLoops)
            if (ImGui::Selectable(loopLabel(l), block.loop == l || (block.loop.empty() && l == kLoops[0]))) block.loop = l, changed = true;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f * d);
    if (ImGui::BeginCombo("##ease", easingLabel(block.easing), ImGuiComboFlags_HeightLargest)) {
        for (const auto& [e, label] : kEasingChoices)
            if (ImGui::Selectable(tr(label), block.easing == e || (block.easing.empty() && &label == &kEasingChoices[0].label))) block.easing = e, changed = true;
        ImGui::SeparatorText(tr("Curve"));
        changed |= curveEditor(block.easing);
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tr("For the keys that have none of their own"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f * d);
    f32 seconds = block.duration, last = 0.0f;
    if (ImGui::DragFloat("##duration", &seconds, 0.01f, 0.05f, 600.0f, tr("%.2f s"), ImGuiSliderFlags_AlwaysClamp) && seconds > 0.0f) {
        for (const AnimationKey& k : block.keys) last = std::max(last, k.time);
        seconds = std::round(seconds * 100.0f) / 100.0f;
        const f32 factor = seconds / block.duration;
        for (AnimationKey& k : block.keys) k.time = std::round(k.time * factor * 1000.0f) / 1000.0f; // the whole thing faster or slower
        m_timeline.keyTime = std::round(m_timeline.keyTime * factor * 1000.0f) / 1000.0f;
        block.duration = seconds, changed = true;
    }
    ImGui::SetItemTooltip("%s", tr("How long it takes; the keys move along"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (iconButton(kIconDelete, tr("Delete this animation"))) {
        std::string& text = m_timeline.theme ? m_themeText : m_text;
        const std::string before = text;
        if (removeAnimation(text, block.line)) {
            if (m_timeline.theme) changeTheme(before);
            else pushUndo(before), textChanged();
        }
        ImGui::EndDisabled();
        release();
        ImGui::End();
        return;
    }
    if (block.plain) {
        changed |= timelineKey(block);
        if (ImGui::BeginChild("##tracks")) changed |= timelineTracks(block);
        ImGui::EndChild();
    } else ImGui::TextDisabled("%s", tr("This one has a line the panel can't show (a $number for a time, or a mistake): change it in Source"));
    ImGui::EndDisabled();
    if (changed && block.keys.empty()) notify(tr("An animation needs a track: delete it instead"));
    else if (changed) timelineWrite(block);
    if (!ImGui::IsAnyItemActive()) m_inspectorActive = false;

    if (m_timeline.playing) {
        m_timeline.time += static_cast<f32>(dt);
        const f32 length = block.duration * (block.loop.rfind("pingpong", 0) == 0 ? 2.0f : 1.0f);
        if (m_timeline.time >= length) {
            if (block.loop == "once") m_timeline.playing = false, m_timeline.time = 0.0f;
            else m_timeline.time = std::fmod(m_timeline.time, length);
        }
    }
    if ((m_timeline.playing || m_timeline.held) && node >= 0) m_ui->setPreviewAnimation(m_screen, node, block.name, m_timeline.time);
    else release();
    ImGui::End();
}

} // namespace mkui::tool
