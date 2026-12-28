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
                                              trn("Turn"), trn("Zoom across"), trn("Zoom down"), trn("Skew"), trn("Tilt around x"), trn("Tilt around y"), trn("Blur")};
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

bool App::timelineTracks(AnimationBlock& block, const mkkit::TimeArea& area, float& y) {
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const float d = form::dpi(), row = ImGui::GetFrameHeight(), pad = 10.0f * d;
    const float left = area.left(), width = area.right() - left, seconds = area.seconds();
    const float labels = ImGui::GetCursorScreenPos().x, buttons = labels + ImGui::GetContentRegionAvail().x - row;
    const auto xOf = [&](f32 t) { return area.xOf(t); };
    const auto mouseTime = [&](f32 most) { return std::min(area.mouseTime(kSnap), most); };
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(6)), text = ImGui::GetColorU32(mkkit::gray(11)), accent = ImGui::GetColorU32(form::accent());
    bool changed = false;
    const auto look = [&](f32 t) { m_timeline.time = m_timeline.offset + t, m_timeline.held = true, m_timeline.playing = false; };

    std::vector<std::string> properties;
    for (const AnimationKey& k : block.keys)
        if (std::find(properties.begin(), properties.end(), k.property) == properties.end()) properties.push_back(k.property);
    for (const std::string& property : properties) {
        ImGui::PushID(property.c_str());
        const float middle = y + row * 0.5f, half = 5.0f * d;
        ImGui::SetCursorScreenPos(ImVec2(labels, y));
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
            m_timeline.event = -1;
            if (near) m_timeline.property = property, m_timeline.keyTime = near->time, look(near->time);
        }
        if (hovered && !near && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const f32 t = mouseTime(seconds);
            if (std::none_of(block.keys.begin(), block.keys.end(), [&](const AnimationKey& k) { return isKey(k, property, t); })) {
                block.keys.push_back({t, property, valueAt(block, property, t), {}, 0});
                m_timeline.property = property, m_timeline.keyTime = t, look(t);
                m_timeline.picked = changed = true;
            }
        } else if (ImGui::IsItemActive() && m_timeline.dragging && m_timeline.property == property && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * d)) {
            // Without a duration line the last key is the end, so dragging it out makes the animation longer
            const f32 t = mouseTime(block.timed ? seconds : 600.0f);
            const bool taken = std::any_of(block.keys.begin(), block.keys.end(), [&](const AnimationKey& k) { return isKey(k, property, t); });
            for (AnimationKey& k : block.keys)
                if (!taken && isKey(k, property, m_timeline.keyTime)) {
                    k.time = m_timeline.keyTime = t, look(t);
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
            mkkit::keyMark(draw, ImVec2(x, middle), half, fill, on || (hovered && near == &k) ? accent : 0);
        }
        ImGui::SetCursorScreenPos(ImVec2(buttons, y));
        if (iconButton(kIconDelete, tr("Remove this track"))) {
            std::erase_if(block.keys, [&](const AnimationKey& k) { return k.property == property; });
            m_timeline.picked = false, changed = true;
        }
        ImGui::PopID();
        y += row + 2.0f * d;
        if (changed) break; // block.keys moved
    }
    if (!changed && (!block.events.empty() || block.isRaw("event"))) { // the actions it sends on the way
        ImGui::PushID("##actions");
        const float middle = y + row * 0.5f, half = 5.0f * d;
        ImGui::SetCursorScreenPos(ImVec2(labels, y));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Actions"));
        if (block.isRaw("event")) ImGui::SetItemTooltip("%s", tr("One more is written with a $number: change it in Source"));
        draw.AddLine(ImVec2(left, middle), ImVec2(left + width, middle), line, d);
        ImGui::SetCursorScreenPos(ImVec2(left - pad, y));
        ImGui::InvisibleButton("##track", ImVec2(width + pad * 2.0f, row));
        const bool hovered = ImGui::IsItemHovered();
        int near = -1;
        const auto placeOf = [&](const AnimationEvent& e) { return xOf(std::min(e.time, seconds)); }; // one behind the end is sent at the end
        const auto away = [&](int i) { return std::fabs(placeOf(block.events[static_cast<size_t>(i)]) - io.MousePos.x); };
        for (int i = 0; i < static_cast<int>(block.events.size()); ++i)
            if (away(i) <= half + 3.0f * d && (near < 0 || away(i) < away(near))) near = i;
        if (ImGui::IsItemActivated()) {
            m_timeline.event = near, m_timeline.picked = false, m_timeline.dragging = near >= 0;
            if (near >= 0) look(std::min(block.events[static_cast<size_t>(near)].time, seconds));
        }
        if (hovered && near < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const f32 t = mouseTime(seconds);
            m_timeline.event = static_cast<int>(block.events.size());
            block.events.push_back({t, "action", 0});
            look(t), changed = true;
        } else if (ImGui::IsItemActive() && m_timeline.dragging && m_timeline.event >= 0 && m_timeline.event < static_cast<int>(block.events.size()) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * d)) {
            AnimationEvent& e = block.events[static_cast<size_t>(m_timeline.event)];
            if (const f32 t = mouseTime(seconds); t != e.time) e.time = t, look(t), changed = true;
        } else if (hovered) ImGui::SetItemTooltip("%s", near < 0 ? tr("Double-click for a new action") : block.events[static_cast<size_t>(near)].action.c_str());
        if (ImGui::IsItemDeactivated()) m_timeline.dragging = false;
        for (int i = 0; i < static_cast<int>(block.events.size()); ++i) {
            const ImVec2 at(placeOf(block.events[static_cast<size_t>(i)]), middle);
            const bool on = m_timeline.event == i;
            draw.AddCircleFilled(at, half * 0.9f, on ? accent : text);
            if (on || (hovered && near == i)) draw.AddCircle(at, half + 2.0f * d, accent, 0, 1.5f * d);
        }
        if (!block.events.empty()) {
            ImGui::SetCursorScreenPos(ImVec2(buttons, y));
            if (iconButton(kIconDelete, tr("Remove all actions"))) block.events.clear(), m_timeline.event = -1, changed = true;
        }
        ImGui::PopID();
        y += row + 2.0f * d;
    }
    ImGui::SetCursorScreenPos(ImVec2(labels, y));
    ImGui::SetNextItemWidth(130.0f * d);
    if (ImGui::BeginCombo("##track", tr("Add a track"))) {
        for (const char* p : kAnimPropNames) {
            if (std::find(properties.begin(), properties.end(), p) != properties.end() || !ImGui::Selectable(propertyLabel(p))) continue;
            const auto [from, to] = startValues(p);
            block.keys.push_back({0.0f, p, from, {}, 0});
            block.keys.push_back({block.duration, p, to, {}, 0});
            changed = true;
        }
        if (block.events.empty()) {
            ImGui::Separator();
            if (ImGui::Selectable(tr("Actions"))) {
                block.events.push_back({m_timeline.held ? std::clamp(m_timeline.time - m_timeline.offset, 0.0f, seconds) : 0.0f, "action", 0});
                m_timeline.event = 0, m_timeline.picked = false, changed = true;
            }
            ImGui::SetItemTooltip("%s", tr("Sent when the animation gets there: a sound, the next step"));
        }
        ImGui::EndCombo();
    }
    y += row + 2.0f * d;
    return changed;
}

bool App::timelineKey(AnimationBlock& block) {
    const bool removes = ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false);
    if (m_timeline.event >= 0 && m_timeline.event < static_cast<int>(block.events.size())) {
        AnimationEvent& e = block.events[static_cast<size_t>(m_timeline.event)];
        const float width = 110.0f * form::dpi();
        bool edited = false;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Action"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(width);
        if (ImGui::DragFloat("##time", &e.time, 0.005f, 0.0f, block.duration, tr("%.3f s"), ImGuiSliderFlags_AlwaysClamp)) {
            e.time = std::round(e.time * 1000.0f) / 1000.0f;
            m_timeline.time = m_timeline.offset + e.time, m_timeline.held = true, m_timeline.playing = false, edited = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(width * 1.8f);
        if (std::string action = e.action; inputLine("##action", action) && words(action).size() == 1) e.action = words(action)[0], edited = true;
        ImGui::SetItemTooltip("%s", tr("Sent when the animation gets there: a sound, the next step"));
        ImGui::SameLine();
        if (iconButton(kIconDelete, tr("Remove this action")) || removes) {
            block.events.erase(block.events.begin() + m_timeline.event);
            m_timeline.event = -1, edited = true;
        }
        return edited;
    }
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
        k.time = m_timeline.keyTime = std::round(t * 1000.0f) / 1000.0f;
        m_timeline.time = m_timeline.offset + k.time;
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
    if (iconButton(kIconDelete, tr("Remove this key")) || removes) {
        block.keys.erase(it);
        m_timeline.picked = false, changed = true;
    }
    return changed;
}

bool App::timelineMore(AnimationBlock& block) {
    const float d = form::dpi();
    const char* why = tr("Written with a $number: change it in Source");
    bool changed = false;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Waits"));
    ImGui::SameLine();
    ImGui::BeginDisabled(block.isRaw("delay"));
    ImGui::SetNextItemWidth(80.0f * d);
    if (ImGui::DragFloat("##delay", &block.delay, 0.01f, 0.0f, 600.0f, tr("%.2f s"), ImGuiSliderFlags_AlwaysClamp)) block.delay = std::round(block.delay * 100.0f) / 100.0f, changed = true;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", block.isRaw("delay") ? why : tr("It stands at its start that long, wherever it is played. A node waits by itself with \"playDelay\""));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("At its end"));
    ImGui::SameLine();
    ImGui::BeginDisabled(block.isRaw("onEnd"));
    ImGui::SetNextItemWidth(150.0f * d);
    std::string action = block.onEnd;
    if (ImGui::InputTextWithHint("##onEnd", tr("No action"), action.data(), action.capacity() + 1, ImGuiInputTextFlags_CallbackResize, stringCallback, &action))
        if (const std::vector<std::string> w = words(action); w.size() <= 1) block.onEnd = w.empty() ? std::string() : w[0], changed = true;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", block.isRaw("onEnd") ? why : tr("The action sent when it is over. One that goes on forever never sends it"));
    ImGui::SameLine();
    ImGui::BeginDisabled(block.isRaw("path"));
    if (ImGui::Button(block.path.empty() ? tr("Path") : trf("Path, %d points", static_cast<int>(block.path.size() / 2)).c_str())) ImGui::OpenPopup("##path");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", block.isRaw("path") ? why : tr("Moves the node along a smooth line; its points can be dragged in the preview"));
    if (ImGui::BeginPopup("##path")) {
        if (block.path.empty()) {
            if (ImGui::Button(tr("Move along a path"))) block.path = {0, 0, 100, -60, 200, 0}, changed = true;
        } else {
            for (size_t i = 0; i + 1 < block.path.size(); i += 2) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(170.0f * d);
                if (ImGui::DragFloat2("##point", &block.path[i], 1.0f, 0.0f, 0.0f, "%g")) changed = true;
                ImGui::SameLine();
                ImGui::BeginDisabled(block.path.size() <= 4);
                const bool gone = iconButton(kIconDelete, tr("Remove this point"));
                ImGui::EndDisabled();
                ImGui::PopID();
                if (!gone) continue;
                block.path.erase(block.path.begin() + static_cast<std::ptrdiff_t>(i), block.path.begin() + static_cast<std::ptrdiff_t>(i) + 2);
                changed = true;
                break;
            }
            if (iconButton(kIconAdd, tr("Add a point"))) {
                const size_t n = block.path.size();
                block.path.push_back(block.path[n - 2] * 2.0f - block.path[n - 4]); // on, the way it went
                block.path.push_back(block.path[n - 1] * 2.0f - block.path[n - 3]);
                changed = true;
            }
            ImGui::SameLine();
            if (iconButton(kIconRemove, tr("Remove the path"))) block.path.clear(), block.pathTurns = false, changed = true;
            changed |= checkbox(tr("Turns the way it goes"), &block.pathTurns);
        }
        ImGui::EndPopup();
    }
    return changed;
}

void App::timelineShare(const AnimationBlock& block) {
    m_history.push({m_text, m_themeText, {}}); // one step for both files
    if (m_timeline.theme) {
        if (copyAnimation(m_themeText, block.line, m_text)) m_timeline.theme = false;
        textChanged();
        return;
    }
    if (m_themeText.empty()) m_themeText = uiFormatLine() + "\n";
    if (copyAnimation(m_text, block.line, m_themeText) && removeAnimation(m_text, block.line)) m_timeline.theme = true;
    themeEdited();
}

App::StepDrag App::timelineStep(const PlayStep& step, const mkkit::TimeArea& area, float y) {
    const Node& n = m_doc.nodes[step.node];
    const float d = form::dpi(), row = ImGui::GetFrameHeight(), left = ImGui::GetCursorScreenPos().x;
    const Path path = step.node < m_docPaths.size() ? m_docPaths[step.node] : Path{};
    const bool on = m_hasSelection && m_selected == path && m_timeline.name == step.animation;
    ImGui::PushID(static_cast<int>(step.node));
    ImGui::SetCursorScreenPos(ImVec2(left, y));
    StepDrag out = StepDrag::None;
    if (ImGui::Selectable("##row", on, 0, ImVec2(area.left() - left - 10.0f * d, row))) out = StepDrag::Picked;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.PushClipRect(ImVec2(left, y), ImVec2(area.left() - 10.0f * d, y + row), true);
    draw.AddText(ImVec2(left + 4.0f * d, y + ImGui::GetStyle().FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), n.name.c_str());
    draw.PopClipRect();
    const float x0 = area.xOf(step.wait), x1 = area.xOf(step.begins), x2 = area.xOf(step.begins + step.seconds), top = y + row * 0.22f, low = y + row * 0.78f;
    const ImU32 bar = ImGui::GetColorU32(on ? form::accent() : mkkit::gray(8)), faint = ImGui::GetColorU32(mkkit::gray(6));
    draw.AddLine(ImVec2(area.left(), y + row * 0.5f), ImVec2(area.right(), y + row * 0.5f), faint, d);
    if (x1 > x0) draw.AddRect(ImVec2(x0, top), ImVec2(x1, low), bar, 2.0f * d, 0, d); // the animation's own waiting
    draw.AddRectFilled(ImVec2(x1, top), ImVec2(std::max(x2, x1 + 2.0f * d), low), bar, 3.0f * d);
    if (!step.ends) draw.AddRectFilled(ImVec2(x2, y + row * 0.42f), ImVec2(area.right(), y + row * 0.58f), bar, 2.0f * d); // goes on
    draw.PushClipRect(ImVec2(x1, top), ImVec2(std::max(x2, x1 + 1.0f), low), true);
    draw.AddText(ImVec2(x1 + 5.0f * d, y + ImGui::GetStyle().FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), step.animation.c_str());
    draw.PopClipRect();
    SourceNode* node = m_source.exported ? nullptr : findNode(m_source, path);
    const bool own = node && node->name == n.name; // not one inside a component
    const mkkit::TimeArea::Grip grip = area.grip("##bar", x0, std::max(x2, x0 + 8.0f * d), y, y + row,
                                                 own ? tr("Drag it to let the node wait (\"playDelay\")") : tr("It is part of a component or an exported screen: change it there"),
                                                 own ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Arrow);
    if (grip.taken) out = StepDrag::Picked, m_timeline.grabbed = n.playDelay, m_timeline.grabbedAt = area.timeAt(ImGui::GetIO().MousePos.x), m_timeline.dragging = true;
    if (own && grip.dragging) {
        f32 wait = m_timeline.grabbed + area.timeAt(ImGui::GetIO().MousePos.x) - m_timeline.grabbedAt;
        if (!ImGui::GetIO().KeyCtrl) wait = std::round(wait / kSnap) * kSnap;
        wait = std::max(std::round(wait * 1000.0f) / 1000.0f, 0.0f);
        if (std::fabs(wait - n.playDelay) > 5e-4f) {
            if (!m_inspectorActive) snapshot(), m_inspectorActive = true;
            if (wait > 0.0f || n.playStagger > 0.0f) setProperty(*node, "playDelay", num(wait) + (n.playStagger > 0.0f ? " " + num(n.playStagger) : ""));
            else removeProperty(*node, "playDelay");
            sourceEdited();
            out = StepDrag::Moved;
        }
    }
    if (ImGui::IsItemDeactivated()) m_timeline.dragging = false;
    ImGui::PopID();
    return out;
}

void App::drawAnimationPath(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel, float x, float y, float reach, bool hovered) {
    m_timeline.pathHot = -1;
    if (!m_timeline.hasPath || m_timeline.pathNode < 0 || static_cast<size_t>(m_timeline.pathNode) >= m_docPaths.size()) return;
    NodeBox box{};
    if (!boxOf(m_docPaths[static_cast<size_t>(m_timeline.pathNode)], box)) return;
    AnimationBlock block;
    for (AnimationBlock& b : animationBlocks(m_timeline.theme ? m_themeText : m_text))
        if (b.name == m_timeline.name) block = std::move(b);
    if (block.path.size() < 4) return;
    const float cx = box.x + box.w * 0.5f, cy = box.y + box.h * 0.5f, d = ImGui::GetStyle().FontScaleDpi; // where the layout puts it is 0, 0
    Animation line;
    line.path = block.path;
    constexpr int kPieces = 64;
    ImVec2 points[kPieces + 1];
    float nearest = reach, places[kPieces + 1][2];
    int over = -1;
    for (int i = 0; i <= kPieces; ++i) {
        f32 px = 0, py = 0, degrees = 0;
        animationPathPoint(line, static_cast<f32>(i) / kPieces, px, py, degrees);
        points[i] = toPanel(cx + px, cy + py), places[i][0] = px, places[i][1] = py;
        if (const float away = std::hypot(cx + px - x, cy + py - y); away < nearest) nearest = away, over = i;
    }
    draw.AddPolyline(points, kPieces + 1, IM_COL32(255, 180, 60, 230), 0, 1.5f * d);
    const bool editable = m_timeline.theme || !m_source.exported;
    const int count = static_cast<int>(block.path.size() / 2);
    if (hovered && editable)
        for (int i = 0; i < count; ++i)
            if (std::hypot(cx + block.path[static_cast<size_t>(i) * 2] - x, cy + block.path[static_cast<size_t>(i) * 2 + 1] - y) <= reach) m_timeline.pathHot = i;
    bool changed = false;
    if (m_timeline.pathHot >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_timeline.pathPoint = m_timeline.pathHot;
    else if (hovered && editable && m_timeline.pathHot < 0 && over > 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { // a new point on the line
        // Behind the last point the line has passed there: the one whose place along it is just before
        int behind = 0, from = 0;
        for (int p = 1; p < count - 1; ++p) {
            int best = from;
            float least = 1e30f;
            for (int i = from; i <= kPieces; ++i)
                if (const float away = std::hypot(places[i][0] - block.path[static_cast<size_t>(p) * 2], places[i][1] - block.path[static_cast<size_t>(p) * 2 + 1]); away < least) least = away, best = i;
            if (best >= over) break;
            behind = p, from = best;
        }
        const f32 made[2] = {std::round(places[over][0]), std::round(places[over][1])};
        block.path.insert(block.path.begin() + (behind + 1) * 2, made, made + 2);
        changed = true;
    }
    if (m_timeline.pathPoint >= count || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_timeline.pathPoint = -1;
    if (m_timeline.pathPoint >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        const bool free = ImGui::GetIO().KeyCtrl;
        f32* p = &block.path[static_cast<size_t>(m_timeline.pathPoint) * 2];
        const f32 to[2] = {free ? x - cx : std::round(x - cx), free ? y - cy : std::round(y - cy)};
        if (p[0] != to[0] || p[1] != to[1]) p[0] = to[0], p[1] = to[1], changed = true;
    }
    for (int i = 0; i < count; ++i) {
        const ImVec2 at = toPanel(cx + block.path[static_cast<size_t>(i) * 2], cy + block.path[static_cast<size_t>(i) * 2 + 1]);
        const bool hot = i == m_timeline.pathHot || i == m_timeline.pathPoint;
        draw.AddCircleFilled(at, (hot ? 6.0f : 4.5f) * d, hot ? IM_COL32(255, 180, 60, 255) : IM_COL32(255, 255, 255, 255));
        draw.AddCircle(at, (hot ? 6.0f : 4.5f) * d, IM_COL32(120, 70, 0, 255));
    }
    if (changed) timelineWrite(block);
}

void App::drawTimeline(double dt) {
    m_timeline.hasPath = false;
    const auto release = [this] {
        if (m_screen == kNoScreen) return;
        m_ui->setPreviewAnimation(m_screen, -1, {}, 0.0f);
        m_ui->setPreviewClock(m_screen, -1.0f);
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
        m_timeline.event = -1;
    };
    const AnimationBlock* shown = find(m_timeline.name, m_timeline.theme);
    if (!shown && !(own.empty() && shared.empty())) { // the first there is
        pick(own.empty() ? shared[0].name : own[0].name, own.empty());
        shown = find(m_timeline.name, m_timeline.theme);
    }

    const std::vector<PlayStep> steps = m_timeline.whole ? playSteps(m_doc, m_theme.animations) : std::vector<PlayStep>{};
    const float d = form::dpi();
    if (iconButton(kIconPreview, tr("Whole screen"), false, tr("Every node that plays something when the screen opens, one under the other"), m_timeline.whole)) {
        m_timeline.whole = !m_timeline.whole;
        m_timeline.time = m_timeline.span = m_timeline.offset = 0.0f, m_timeline.playing = m_timeline.held = false;
        ImGui::End();
        return release();
    }
    ImGui::SameLine();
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
    if (shown && m_timeline.theme && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) { // who else would change with it
        refreshUses();
        std::string names;
        const std::string line = "play " + shown->name;
        for (const auto& [name, file] : m_useFiles)
            for (size_t at = 0; (at = file.text.find(line, at)) != std::string::npos; at += line.size())
                if (const size_t end = at + line.size(); end >= file.text.size() || file.text[end] == '\n' || file.text[end] == '\r') {
                    names += (names.empty() ? "" : "\n") + name;
                    break;
                }
        ImGui::SetTooltip("%s\n%s", tr("Shared: every screen can play it"), names.empty() ? tr("No screen plays it yet") : names.c_str());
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
    const bool runs = m_timeline.whole ? !steps.empty() : node >= 0;
    m_timeline.offset = 0.0f;
    for (const PlayStep& s : steps)
        if (static_cast<int>(s.node) == node && s.animation == block.name) m_timeline.offset = s.begins;
    ImGui::SameLine();
    ImGui::BeginDisabled(!runs);
    if (iconButton(m_timeline.playing || m_timeline.held ? kIconStop : kIconPlay, m_timeline.playing || m_timeline.held ? tr("Stop") : tr("Play"))) {
        const bool start = !m_timeline.playing && !m_timeline.held;
        m_timeline.playing = start, m_timeline.held = false, m_timeline.time = 0.0f;
    }
    ImGui::EndDisabled();
    if (!runs) ImGui::SetItemTooltip("%s", m_timeline.whole ? tr("No node of this screen plays an animation when it opens") : tr("Select a node to see the animation on it"));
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
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool taken = find(block.name, !m_timeline.theme) != nullptr;
    ImGui::BeginDisabled(taken || m_source.exported);
    if (m_timeline.theme ? iconButton(kIconCopy, tr("Copy into this screen"), false, taken ? tr("This screen has one of that name, which it plays instead") : tr("To change it here alone: a screen plays its own first"))
                         : iconButton(kIconTheme, tr("Move to the theme"), false, taken ? tr("The theme has one of that name already") : tr("Every screen can play it then"))) {
        timelineShare(block);
        m_timeline.picked = false, m_timeline.event = -1;
        ImGui::EndDisabled();
        release();
        ImGui::End(); // the text changed under the block
        return;
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(readOnly);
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
        changed |= timelineMore(block);
        changed |= timelineKey(block);
    } else ImGui::TextDisabled("%s", tr("This one has a line the panel can't show (a $number for a time, or a mistake): change it in Source"));
    ImGui::EndDisabled();
    if (!m_timeline.dragging) m_timeline.span = std::max(m_timeline.whole ? playLength(steps) : block.duration, 0.05f); // the ruler stands still under a drag
    if (!m_timeline.whole && m_timeline.dragging) m_timeline.span = std::max(block.duration, 0.05f);
    bool moved = false; // the text changed under the block
    if ((block.plain || m_timeline.whole) && ImGui::BeginChild("##tracks")) {
        const float row = ImGui::GetFrameHeight(), labels = 130.0f * d, pad = 10.0f * d;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const mkkit::TimeArea area(origin.x + labels + pad, std::max(60.0f * d, ImGui::GetContentRegionAvail().x - labels - row - pad * 2.0f), m_timeline.span);
        // The ruler: click or drag to look at a time
        if (area.ruler("##ruler", origin.y, row)) m_timeline.time = std::min(area.mouseTime(kSnap), area.seconds()), m_timeline.held = true, m_timeline.playing = false;
        float y = origin.y + row + 2.0f * d;
        const auto tracks = [&](const mkkit::TimeArea& in) {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
            ImGui::BeginDisabled(readOnly);
            changed |= timelineTracks(block, in, y);
            ImGui::EndDisabled();
        };
        if (!m_timeline.whole) tracks(area);
        else if (steps.empty()) {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
            ImGui::TextDisabled("%s", tr("No node of this screen plays an animation when it opens"));
        }
        for (const PlayStep& s : steps) {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
            const StepDrag did = timelineStep(s, area, y);
            y += row + 2.0f * d;
            if (did == StepDrag::Moved) moved = true;
            if (did == StepDrag::Picked) {
                const bool held = m_timeline.held, drags = m_timeline.dragging;
                const f32 time = m_timeline.time;
                if (s.node < m_docPaths.size()) select(m_docPaths[s.node]);
                pick(s.animation, s.shared);
                m_timeline.held = held, m_timeline.time = time, m_timeline.dragging = drags;
                moved = true; // the settings above are the other one's
            }
            if (moved) break;
            if (static_cast<int>(s.node) != node || s.animation != block.name || !block.plain) continue;
            const float from = area.xOf(s.begins); // its keys, where they come in the whole
            tracks(mkkit::TimeArea(from, std::max(area.xOf(s.begins + block.duration) - from, 1.0f), std::max(block.duration, 0.05f)));
            y += 4.0f * d;
            if (changed) break;
        }
        if (m_timeline.held || m_timeline.playing) area.playhead(m_timeline.time, origin.y + row * 0.4f, y, ImGui::GetColorU32(form::accent()));
        ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    }
    if (block.plain || m_timeline.whole) ImGui::EndChild();
    if (moved) {}
    else if (changed && block.keys.empty() && block.path.empty() && !block.isRaw("path")) notify(tr("An animation needs a track: delete it instead"));
    else if (changed) timelineWrite(block);
    if (!ImGui::IsAnyItemActive()) m_inspectorActive = false;

    if (m_timeline.playing) {
        m_timeline.time += static_cast<f32>(dt);
        const f32 length = m_timeline.whole ? playLength(steps) : block.duration * (block.loop.rfind("pingpong", 0) == 0 ? 2.0f : 1.0f);
        const bool ends = m_timeline.whole ? std::all_of(steps.begin(), steps.end(), [](const PlayStep& s) { return s.ends; }) : block.loop == "once";
        if (m_timeline.time >= length) {
            if (ends || length <= 0.0f) m_timeline.playing = false, m_timeline.time = 0.0f;
            else m_timeline.time = std::fmod(m_timeline.time, length);
        }
    }
    m_timeline.hasPath = !block.path.empty(), m_timeline.pathNode = node;
    release();
    if (m_timeline.playing || m_timeline.held) {
        if (m_timeline.whole) m_ui->setPreviewClock(m_screen, m_timeline.time);
        else if (node >= 0) m_ui->setPreviewAnimation(m_screen, node, block.name, block.delay + m_timeline.time);
    }
    ImGui::End();
}

} // namespace mkui::tool
