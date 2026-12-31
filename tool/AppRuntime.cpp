// MkUI window: the Runtime panel (what the runtime knows about a node, and what a frame costs), the Machines panel and the curve editor.
#include "AppShared.h"

namespace mkui::tool {

// ---------------------------------------------------------------- Curve editor

bool detail::curveEditor(std::string& easing) {
    float v[4] = {0.33f, 0.0f, 0.67f, 1.0f};
    const bool own = std::sscanf(easing.c_str(), "bezier(%f,%f,%f,%f)", &v[0], &v[1], &v[2], &v[3]) == 4;
    Ease ease = Ease::Linear;
    parseEase(easing.empty() ? std::string("linear") : easing, ease);
    const float d = form::dpi(), side = 150.0f * d, over = side * 0.4f; // a curve may go below 0 and above 1
    const ImVec2 at = ImGui::GetCursorScreenPos(), box(at.x + 8.0f * d, at.y + over);
    ImGui::InvisibleButton("##curve", ImVec2(side + 16.0f * d, side + over * 2.0f));
    const auto place = [&](float x, float y) { return ImVec2(box.x + x * side, box.y + (1.0f - y) * side); };
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImU32 faint = ImGui::GetColorU32(mkkit::gray(5)), line = ImGui::GetColorU32(mkkit::gray(11)), accent = ImGui::GetColorU32(form::accent());
    draw.AddRect(place(0, 1), place(1, 0), faint);
    for (int i = 1; i < 4; ++i) {
        const float k = static_cast<float>(i) * 0.25f;
        draw.AddLine(place(k, 0), place(k, 1), faint);
        draw.AddLine(place(0, k), place(1, k), faint);
    }
    ImGuiStorage& kept = *ImGui::GetStateStorage();
    const ImGuiID held = ImGui::GetID("##held");
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    bool changed = false;
    if (ImGui::IsItemActivated()) { // the nearer handle
        const ImVec2 a = place(v[0], v[1]), b = place(v[2], v[3]);
        const float da = std::hypot(mouse.x - a.x, mouse.y - a.y), db = std::hypot(mouse.x - b.x, mouse.y - b.y);
        kept.SetInt(held, da <= db ? 0 : 1);
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
        const int h = kept.GetInt(held, 0) * 2;
        const auto rounded = [](float x) { return std::round(x * 100.0f) / 100.0f; };
        v[h] = rounded(std::clamp((mouse.x - box.x) / side, 0.0f, 1.0f));
        v[h + 1] = rounded(std::clamp(1.0f - (mouse.y - box.y) / side, -0.4f, 1.4f));
        easing = "bezier(" + num(v[0]) + "," + num(v[1]) + "," + num(v[2]) + "," + num(v[3]) + ")";
        parseEase(easing, ease);
        changed = true;
    }
    ImVec2 points[65];
    for (int i = 0; i < 65; ++i) {
        const float t = static_cast<float>(i) / 64.0f;
        points[i] = place(t, std::clamp(easeCurve(ease, t), -0.4f, 1.4f));
    }
    draw.AddPolyline(points, 65, line, 0, 2.0f * d);
    if (own || changed) {
        draw.AddLine(place(0, 0), place(v[0], v[1]), accent, d);
        draw.AddLine(place(1, 1), place(v[2], v[3]), accent, d);
        draw.AddCircleFilled(place(v[0], v[1]), 5.0f * d, accent);
        draw.AddCircleFilled(place(v[2], v[3]), 5.0f * d, accent);
    }
    // How it feels: a dot that runs along the bottom, a second there and a moment's rest
    const float t = std::min(static_cast<float>(std::fmod(ImGui::GetTime(), 1.5)), 1.0f);
    const float x = std::clamp(easeCurve(ease, t), -0.05f, 1.05f);
    draw.AddCircleFilled(ImVec2(box.x + x * side, box.y + side + over * 0.6f), 5.0f * d, line);
    ImGui::SetItemTooltip("%s", own ? tr("Drag the two handles") : tr("Drag to make a curve of your own"));
    ImGui::SetNextItemWidth(side + 16.0f * d);
    std::string typed = easing;
    if (inputLine("##easingtext", typed)) {
        Ease good;
        if (parseEase(trim(typed), good)) easing = trim(typed), changed = true;
    }
    ImGui::SetItemTooltip("%s", tr("As in the file: bezier(x1,y1,x2,y2), spring(swings), steps(count) or a name"));
    return changed;
}

// ---------------------------------------------------------------- Runtime panel

namespace {
// The rows of System::inspect, for the string table
[[maybe_unused]] constexpr const char* kRowNames[] = {trn("hidden"), trn("size"), trn("place"), trn("row"), trn("state"), trn("disabled"), trn("focus"), trn("animation"), trn("scroll"), trn("text"), trn("cut"), trn("letters")};
} // namespace

void App::noteFrame() { // after the preview's first render
    const FrameStats& s = m_ui->stats();
    m_costs.update[m_costs.next] = s.updateMs, m_costs.render[m_costs.next] = s.renderMs;
    m_costs.next = (m_costs.next + 1) % kCostFrames;
    m_costs.count = std::min(m_costs.count + 1, kCostFrames);
    m_costs.rebuildRun = s.rebuilds ? m_costs.rebuildRun + 1 : 0;
    m_costs.shapeRun = s.textsShaped ? m_costs.shapeRun + 1 : 0;
}

void App::drawRuntime() {
    bool* open = m_shell.dock.panel("Runtime"); // nullptr: closed
    if (!open) return;
    dockBeside("Problems");
    if (!ImGui::Begin(panelTitle(kIconData, "Runtime").c_str(), open) || m_screen == kNoScreen) {
        ImGui::End();
        return;
    }
    const float d = form::dpi();
    form::beginSegments();
    if (form::segment(tr("Node"), !m_costs.shown)) m_costs.shown = false;
    if (form::segment(tr("Speed"), m_costs.shown)) m_costs.shown = true;
    form::endSegments();
    if (m_costs.shown) drawCosts();
    else {
        // The selected node; a list's rows repeat it
        const int node = m_hasSelection ? docNode(m_selected) : -1;
        std::vector<u32> rows;
        const std::vector<NodeBox> boxes = m_ui->boxes(m_screen);
        for (size_t i = 0; i < boxes.size(); ++i)
            if (static_cast<int>(boxes[i].node) == node) rows.push_back(static_cast<u32>(i));
        if (rows.empty()) ImGui::TextDisabled("%s", tr("Select a node to see what the runtime makes of it"));
        else {
            m_costs.row = std::clamp(m_costs.row, 0, static_cast<int>(rows.size()) - 1);
            ImGui::TextUnformatted(boxes[rows[0]].name.c_str());
            if (rows.size() > 1) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160.0f * d);
                ImGui::SliderInt("##row", &m_costs.row, 0, static_cast<int>(rows.size()) - 1, tr("Row %d"));
            }
            if (ImGui::BeginTable("##rows", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
                for (const auto& [what, value] : m_ui->inspect(m_screen, rows[static_cast<size_t>(m_costs.row)])) {
                    const bool field = what.rfind("field ", 0) == 0, bad = what == "hidden" || what == "cut" || (field && value == "not there");
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", field ? ("{" + what.substr(6) + "}").c_str() : tr(what.c_str()));
                    ImGui::TableNextColumn();
                    if (bad) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
                    ImGui::TextWrapped("%s", value.c_str());
                    if (bad) ImGui::PopStyleColor();
                }
                ImGui::EndTable();
            }
        }
    }
    ImGui::End();
}

void App::drawCosts() {
    const FrameStats& s = m_ui->stats();
    const float d = form::dpi();
    float update = 0.0f, render = 0.0f, worst = 0.0f;
    for (int i = 0; i < m_costs.count; ++i) update += m_costs.update[i], render += m_costs.render[i], worst = std::max(worst, m_costs.update[i] + m_costs.render[i]);
    const float n = static_cast<float>(std::max(m_costs.count, 1));
    ImGui::Text(tr("%.2f ms a frame (worst %.2f): input and states %.2f, layout and drawing %.2f"), static_cast<double>((update + render) / n), static_cast<double>(worst),
                static_cast<double>(update / n), static_cast<double>(render / n));

    // Both parts of every frame, one on the other
    const ImVec2 at = ImGui::GetCursorScreenPos(), size(ImGui::GetContentRegionAvail().x, 70.0f * d);
    ImGui::InvisibleButton("##graph", ImVec2(std::max(size.x, 1.0f), size.y));
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const float top = std::max(worst * 1.15f, 0.2f), step = size.x / static_cast<float>(kCostFrames);
    const ImU32 first = ImGui::GetColorU32(mkkit::gray(9)), second = ImGui::GetColorU32(form::accent());
    draw.AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), ImGui::GetColorU32(mkkit::gray(2)));
    for (int i = 0; i < m_costs.count; ++i) {
        const int k = (m_costs.next - m_costs.count + i + kCostFrames) % kCostFrames;
        const float x = at.x + static_cast<float>(kCostFrames - m_costs.count + i) * step, a = m_costs.update[k] / top * size.y, b = m_costs.render[k] / top * size.y;
        draw.AddRectFilled(ImVec2(x, at.y + size.y - a), ImVec2(x + std::max(step, 1.0f), at.y + size.y), first);
        draw.AddRectFilled(ImVec2(x, at.y + size.y - a - b), ImVec2(x + std::max(step, 1.0f), at.y + size.y - a), second);
    }
    draw.AddText(ImVec2(at.x + 4.0f * d, at.y + 2.0f * d), ImGui::GetColorU32(mkkit::gray(11)), mkkit::format("%.2f ms", static_cast<double>(top)).c_str());

    if (ImGui::BeginTable("##counts", 4, ImGuiTableFlags_SizingStretchProp)) {
        const auto cell = [](const char* name, const std::string& value) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        const auto percent = [](float v) { return std::to_string(static_cast<int>(std::lround(v * 100.0f))) + "%"; };
        cell(tr("Nodes"), std::to_string(s.visibleNodes) + " / " + std::to_string(s.nodes));
        cell(tr("Quads"), std::to_string(s.quads));
        cell(tr("Draw calls in the game"), std::to_string(s.drawCalls));
        cell(tr("Layout"), mkkit::format("%.2f ms", static_cast<double>(s.layoutMs)));
        cell(tr("Draw calls as triangles"), std::to_string(m_list.commands.size()));
        cell(tr("Masks"), std::to_string(s.masks));
        cell(tr("Texts laid out"), std::to_string(s.textsShaped));
        cell(tr("Lists made again"), std::to_string(s.rebuilds));
        cell(tr("Glyph atlas"), percent(s.glyphAtlas));
        cell(tr("Picture atlas"), percent(s.imageAtlas));
        ImGui::EndTable();
    }
    if (checkbox(tr("Show overdraw"), &m_overdraw)) {}
    ImGui::SetItemTooltip("%s", tr("The brighter, the more is drawn over each other there"));
    // What costs without being seen
    const auto hint = [](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    };
    if (m_costs.rebuildRun > 60) hint(tr("Nodes are made again every frame: the length of a list keeps changing"));
    if (m_costs.shapeRun > 60) hint(tr("A text is laid out every frame: a number in it keeps changing, or its size does"));
    if (s.masks > 200) hint(tr("Many masks: \"clip round\", \"mask\" and \"sweep\" on the rows of a long list add up"));
    if (s.nodes > 400 && s.visibleNodes > s.nodes / 2) hint(tr("Many nodes: \"virtual\" on a long list makes only the rows in view"));
    if (s.atlasRestarts > 0) hint(tr("The atlas was full once: one frame needs more pictures or letters than fit"));
}

// ---------------------------------------------------------------- Machines panel

void App::machineWrite(const MachineBlock& block) {
    const std::string before = m_text;
    if (setMachine(m_text, block) == 0 || m_text == before) {
        m_text = before;
        return;
    }
    if (!m_inspectorActive) pushUndo(before), m_inspectorActive = true;
    textChanged();
}

void App::drawMachines() {
    bool* open = m_shell.dock.panel("Machines"); // nullptr: closed
    if (!open) return;
    dockBeside("Problems");
    const bool visible = ImGui::Begin(panelTitle(kIconTree, "Machines").c_str(), open);
    if (!visible || m_file.empty() || !m_sourceError.empty()) {
        if (visible) mkkit::emptyState(m_file.empty() ? tr("Pick a .ui file on the left") : tr("Fix the source first"));
        ImGui::End();
        return;
    }
    const float d = form::dpi();
    const std::vector<MachineBlock> all = machineBlocks(m_text);
    const auto named = [&](const std::string& name) { return std::find_if(all.begin(), all.end(), [&](const MachineBlock& b) { return b.name == name; }); };
    auto it = named(m_machine.name);
    if (it == all.end() && !all.empty()) it = all.begin(), m_machine.name = it->name, m_machine.state.clear();
    ImGui::SetNextItemWidth(180.0f * d);
    if (ImGui::BeginCombo("##machine", it == all.end() ? tr("(none)") : it->name.c_str())) {
        for (const MachineBlock& b : all)
            if (ImGui::Selectable(b.name.c_str(), b.name == m_machine.name)) m_machine.name = b.name, m_machine.state.clear(), it = named(b.name);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(m_source.exported);
    if (iconButton(kIconAdd, tr("New machine"))) {
        MachineBlock b;
        b.name = "machine";
        for (int i = 2; named(b.name) != all.end(); ++i) b.name = "machine" + std::to_string(i);
        b.states = {{"closed", ""}, {"open", ""}};
        b.steps = {{"closed", "open", "on", "open"}, {"open", "closed", "on", "close"}};
        m_machine.name = b.name, m_machine.state.clear();
        machineWrite(b);
        m_inspectorActive = false;
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    if (it == all.end()) {
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", tr("A machine keeps the screen in one of several named states: a door that is closed, opening or open. Nodes follow it with \"when {machine.door} == open ...\""));
        ImGui::End();
        return;
    }
    MachineBlock b = *it;
    ImGui::SameLine();
    if (iconButton(kIconDelete, tr("Delete this machine"))) {
        const std::string before = m_text;
        if (removeMachine(m_text, b.line)) pushUndo(before), textChanged();
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    if (!b.plain) {
        ImGui::TextDisabled("%s", tr("This one has a line with a mistake: change it in Source"));
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    bool changed = false;
    std::string name = b.name;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f * d);
    if (inputLine("##name", name, ImGuiInputTextFlags_EnterReturnsTrue) && validThemeName(name.c_str()) && named(name) == all.end()) b.name = m_machine.name = name, changed = true;
    ImGui::SetItemTooltip("%s", tr("Its name (Enter). Lines that read {machine.<name>} don't follow"));

    const std::string now = m_ui->machineState(m_screen, it->name);
    const float width = ImGui::GetContentRegionAvail().x;
    if (ImGui::BeginChild("##graph", ImVec2(width * 0.5f, 0.0f))) changed |= machineGraph(b, now);
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##lines")) changed |= machineLines(b);
    ImGui::EndChild();
    ImGui::EndDisabled();
    if (changed) machineWrite(b);
    if (!ImGui::IsAnyItemActive()) m_inspectorActive = false;
    ImGui::End();
}

// The states on a ring, an arrow for each step. Dragging from one state to another adds a step
bool App::machineGraph(MachineBlock& b, const std::string& now) {
    const float d = form::dpi();
    const ImVec2 at = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
    const ImVec2 middle(at.x + room.x * 0.5f, at.y + room.y * 0.5f), half(48.0f * d, 15.0f * d);
    const float rx = std::max(room.x * 0.5f - half.x - 8.0f * d, 0.0f), ry = std::max(room.y * 0.5f - half.y - 12.0f * d, 0.0f);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(8)), text = ImGui::GetColorU32(ImGuiCol_Text), accent = ImGui::GetColorU32(form::accent()), dim = ImGui::GetColorU32(mkkit::gray(11));
    const size_t count = b.states.size();
    const auto placeOf = [&](size_t i) {
        const float a = -1.5707963f + 6.2831853f * static_cast<float>(i) / static_cast<float>(std::max<size_t>(count, 1));
        return count == 1 ? middle : ImVec2(middle.x + std::cos(a) * rx, middle.y + std::sin(a) * ry);
    };
    const auto indexOf = [&](const std::string& name) {
        for (size_t i = 0; i < count; ++i)
            if (b.states[i].name == name) return static_cast<int>(i);
        return -1;
    };
    const auto arrow = [&](ImVec2 from, ImVec2 to, ImU32 color, const std::string& label, float bow) {
        const float dx = to.x - from.x, dy = to.y - from.y, length = std::max(std::hypot(dx, dy), 1.0f);
        const ImVec2 u(dx / length, dy / length), side(-u.y, u.x);
        const auto edge = [&](ImVec2 c, float sign) { // where the line leaves the box
            const float k = std::min(half.x / std::max(std::fabs(u.x), 1e-3f), half.y / std::max(std::fabs(u.y), 1e-3f)) + 3.0f * d;
            return ImVec2(c.x + u.x * k * sign + side.x * bow, c.y + u.y * k * sign + side.y * bow);
        };
        const ImVec2 a = edge(from, 1.0f), z = edge(to, -1.0f), mid((a.x + z.x) * 0.5f, (a.y + z.y) * 0.5f);
        const float head = 7.0f * d;
        draw.AddLine(a, ImVec2(z.x - u.x * head, z.y - u.y * head), color, 1.5f * d);
        draw.AddTriangleFilled(z, ImVec2(z.x - u.x * head + side.x * head * 0.5f, z.y - u.y * head + side.y * head * 0.5f),
                               ImVec2(z.x - u.x * head - side.x * head * 0.5f, z.y - u.y * head - side.y * head * 0.5f), color);
        const ImVec2 size = ImGui::CalcTextSize(label.c_str());
        draw.AddText(ImVec2(mid.x - size.x * 0.5f + side.x * 9.0f * d, mid.y - size.y * 0.5f + side.y * 9.0f * d), dim, label.c_str());
    };
    for (const MachineBlock::Go& g : b.steps) {
        const int from = indexOf(g.from), to = indexOf(g.to);
        if (to < 0 || from == to) continue;
        const std::string label = g.how == "after" ? g.what + " s" : g.what;
        const bool picked = g.from == m_machine.state || g.to == m_machine.state;
        if (from >= 0) arrow(placeOf(static_cast<size_t>(from)), placeOf(static_cast<size_t>(to)), picked ? accent : line, label, 5.0f * d);
        else if (count > 1) arrow(middle, placeOf(static_cast<size_t>(to)), picked ? accent : line, label, 0.0f); // from any state: from the middle
    }
    bool changed = false;
    for (size_t i = 0; i < count; ++i) {
        const ImVec2 c = placeOf(i), lo(c.x - half.x, c.y - half.y), hi(c.x + half.x, c.y + half.y);
        const std::string& name = b.states[i].name;
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetCursorScreenPos(lo);
        ImGui::InvisibleButton("##state", ImVec2(half.x * 2.0f, half.y * 2.0f));
        if (ImGui::IsItemActivated()) m_machine.state = name;
        if (ImGui::BeginDragDropSource()) {
            const int from = static_cast<int>(i);
            ImGui::SetDragDropPayload("MKUI_STATE", &from, sizeof from);
            ImGui::TextUnformatted(name.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("MKUI_STATE"))
                if (const int from = *static_cast<const int*>(p->Data); from >= 0 && from < static_cast<int>(count) && from != static_cast<int>(i))
                    b.steps.push_back({b.states[static_cast<size_t>(from)].name, name, "on", name}), changed = true;
            ImGui::EndDragDropTarget();
        }
        ImGui::SetItemTooltip("%s", tr("Drag to another state for a new step"));
        const bool on = name == now, picked = name == m_machine.state;
        draw.AddRectFilled(lo, hi, on ? accent : ImGui::GetColorU32(mkkit::gray(4)), 6.0f * d);
        draw.AddRect(lo, hi, picked ? accent : line, 6.0f * d, 0, (picked ? 2.0f : 1.0f) * d);
        const ImVec2 size = ImGui::CalcTextSize(name.c_str());
        draw.PushClipRect(lo, hi, true);
        draw.AddText(ImVec2(c.x - std::min(size.x * 0.5f, half.x - 4.0f * d), c.y - size.y * 0.5f), text, name.c_str());
        draw.PopClipRect();
        if (i == 0) draw.AddCircleFilled(ImVec2(lo.x, c.y), 4.0f * d, text); // where it starts
        ImGui::PopID();
    }
    return changed;
}

bool App::machineLines(MachineBlock& b) {
    const float spacing = ImGui::GetStyle().ItemSpacing.x, button = ImGui::GetFrameHeight();
    bool changed = false;
    form::section(tr("States"));
    for (size_t i = 0; i < b.states.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const float room = ImGui::GetContentRegionAvail().x - button * 2.0f - spacing * 3.0f;
        std::string name = b.states[i].name, action = b.states[i].action;
        ImGui::SetNextItemWidth(room * 0.5f);
        if (inputLine("##state", name) && validThemeName(name.c_str()) && std::none_of(b.states.begin(), b.states.end(), [&](const MachineBlock::State& s) { return s.name == name; })) {
            if (m_machine.state == b.states[i].name) m_machine.state = name;
            renameState(b, i, name), changed = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(room * 0.5f);
        if (ImGui::InputTextWithHint("##action", tr("Action on the way in"), action.data(), action.capacity() + 1, ImGuiInputTextFlags_CallbackResize, stringCallback, &action) && words(action).size() <= 1)
            b.states[i].action = trim(action), changed = true;
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (iconButton(kIconPlay, tr("Starts here"), true)) std::rotate(b.states.begin(), b.states.begin() + static_cast<std::ptrdiff_t>(i), b.states.begin() + static_cast<std::ptrdiff_t>(i) + 1), changed = true;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(b.states.size() < 2);
        const bool gone = iconButton(kIconRemove, tr("Remove"), true);
        ImGui::EndDisabled();
        ImGui::PopID();
        if (gone) { // with its steps
            const std::string was = b.states[i].name;
            std::erase_if(b.steps, [&](const MachineBlock::Go& g) { return g.from == was || g.to == was; });
            b.states.erase(b.states.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
    }
    if (ImGui::SmallButton(tr("New state"))) {
        std::string name = "state";
        for (int k = 2; std::any_of(b.states.begin(), b.states.end(), [&](const MachineBlock::State& s) { return s.name == name; }); ++k) name = "state" + std::to_string(k);
        b.states.push_back({name, ""}), changed = true;
    }
    form::section(tr("Steps"));
    static constexpr const char* kHow[] = {"on", "when", "after"};
    static constexpr const char* kHowNames[] = {trn("Action"), trn("Condition"), trn("Seconds")};
    for (size_t i = 0; i < b.steps.size(); ++i) {
        MachineBlock::Go& g = b.steps[i];
        ImGui::PushID(static_cast<int>(1000 + i));
        const float room = ImGui::GetContentRegionAvail().x - button * 2.0f - spacing * 5.0f;
        const auto pick = [&](const char* id, std::string& state, bool any) {
            ImGui::SetNextItemWidth(room * 0.22f);
            if (!ImGui::BeginCombo(id, state == "any" ? tr("Any") : state.c_str())) return;
            if (any && ImGui::Selectable(tr("Any"), state == "any")) state = "any", changed = true;
            for (const MachineBlock::State& s : b.states)
                if (ImGui::Selectable(s.name.c_str(), s.name == state)) state = s.name, changed = true;
            ImGui::EndCombo();
        };
        pick("##from", g.from, true);
        ImGui::SameLine();
        pick("##to", g.to, false);
        ImGui::SameLine();
        const size_t how = g.how == "after" ? 2 : g.how == "when" ? 1 : 0;
        ImGui::SetNextItemWidth(room * 0.22f);
        if (ImGui::BeginCombo("##how", tr(kHowNames[how]))) {
            for (size_t k = 0; k < std::size(kHow); ++k)
                if (ImGui::Selectable(tr(kHowNames[k]), k == how) && k != how) g.how = kHow[k], g.what = k == 0 ? g.to : k == 1 ? "{field}" : "1", changed = true;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(room * 0.34f);
        std::string what = g.what;
        float seconds = 0.0f;
        if (inputLine("##what", what)) {
            what = trim(what);
            if (how == 0 ? words(what).size() == 1 : how == 1 ? !what.empty() && what[0] == '{' && what.find('}') != std::string::npos : isNumber(what, seconds) && seconds >= 0.0f) g.what = what, changed = true;
        }
        ImGui::SetItemTooltip("%s", how == 0 ? tr("An action of the screen's nodes, or one the game triggers") : how == 1 ? "{hp} < 20" : tr("This long after it came into the state"));
        ImGui::SameLine();
        ImGui::BeginDisabled(how != 0);
        if (iconButton(kIconPlay, tr("Try it: sends the action"), true)) m_ui->trigger(m_screen, g.what);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool gone = iconButton(kIconRemove, tr("Remove"), true);
        ImGui::PopID();
        if (gone) {
            b.steps.erase(b.steps.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
    }
    if (b.states.size() > 1 && ImGui::SmallButton(tr("New step"))) b.steps.push_back({b.states[0].name, b.states[1].name, "on", b.states[1].name}), changed = true;
    return changed;
}

} // namespace mkui::tool
