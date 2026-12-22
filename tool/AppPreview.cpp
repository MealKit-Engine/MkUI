// MkUI window: preview rendering, picking and dragging.
#include "AppShared.h"

namespace mkui::tool {
void App::uploadAtlases() {
    int* g = m_host.dirty[0];
    if (g[2] > g[0] && g[3] > g[1]) {
        for (int y = g[1]; y < g[3]; ++y)
            for (int x = g[0]; x < g[2]; ++x) {
                const size_t i = static_cast<size_t>(y) * kAtlasSize + static_cast<size_t>(x);
                const float s = m_host.glyphs[i] / 255.0f;
                const float a = std::clamp((s - 0.5f) * kGlyphRamp + 0.5f, 0.0f, 1.0f);
                m_glyphRgba[i * 4 + 3] = static_cast<u8>(a * 255.0f + 0.5f);
            }
        const SDL_Rect r{g[0], g[1], g[2] - g[0], g[3] - g[1]};
        SDL_UpdateTexture(m_glyphTexture, &r, &m_glyphRgba[(static_cast<size_t>(r.y) * kAtlasSize + r.x) * 4], kAtlasSize * 4);
    }
    int* m = m_host.dirty[1];
    if (m[2] > m[0] && m[3] > m[1]) {
        const SDL_Rect r{m[0], m[1], m[2] - m[0], m[3] - m[1]};
        SDL_UpdateTexture(m_imageTexture, &r, &m_host.images[(static_cast<size_t>(r.y) * kAtlasSize + r.x) * 4], kAtlasSize * 4);
    }
    for (int* d : {g, m}) d[0] = d[1] = 1 << 30, d[2] = d[3] = -1;
}

void App::renderPreview(int width, int height) {
    if (!m_target || m_targetW != width || m_targetH != height) {
        if (m_target) SDL_DestroyTexture(m_target);
        m_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, height);
        SDL_SetTextureScaleMode(m_target, SDL_SCALEMODE_LINEAR);
        m_targetW = width, m_targetH = height;
    }
    tessellate(m_ui->render(), m_list);
    uploadAtlases();

    static std::vector<SDL_Vertex> verts;
    verts.resize(m_list.vertices.size());
    for (size_t i = 0; i < verts.size(); ++i) {
        const DrawVertex& v = m_list.vertices[i];
        verts[i].position = SDL_FPoint{v.x, v.y};
        verts[i].tex_coord = SDL_FPoint{v.u, v.v};
        verts[i].color = SDL_FColor{(v.color & 0xFF) / 255.0f, ((v.color >> 8) & 0xFF) / 255.0f, ((v.color >> 16) & 0xFF) / 255.0f,
                                    (v.color >> 24) / 255.0f};
    }
    SDL_SetRenderTarget(m_renderer, m_target);
    SDL_SetRenderDrawColor(m_renderer, 38, 40, 46, 255); // stands in for the game behind the UI
    SDL_RenderClear(m_renderer);
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    for (const DrawCommand& c : m_list.commands) {
        const float x0 = std::max(c.clip[0], 0.0f), y0 = std::max(c.clip[1], 0.0f);
        const float x1 = std::min(c.clip[2], static_cast<float>(width)), y1 = std::min(c.clip[3], static_cast<float>(height));
        if (x1 <= x0 || y1 <= y0) continue;
        const SDL_Rect clip{static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(std::ceil(x1 - x0)), static_cast<int>(std::ceil(y1 - y0))};
        SDL_SetRenderClipRect(m_renderer, &clip);
        SDL_Texture* tex = c.texture == DrawTexture::Glyphs ? m_glyphTexture : c.texture == DrawTexture::Images ? m_imageTexture : nullptr;
        SDL_RenderGeometry(m_renderer, tex, verts.data(), static_cast<int>(verts.size()), reinterpret_cast<const int*>(&m_list.indices[c.firstIndex]),
                           static_cast<int>(c.indexCount));
    }
    SDL_SetRenderClipRect(m_renderer, nullptr);
    SDL_SetRenderTarget(m_renderer, nullptr);
}

int App::pickNode(float x, float y) const {
    if (m_screen == kNoScreen) return -1;
    int best = -1;
    u32 bestDepth = 0;
    for (const NodeBox& b : m_ui->boxes(m_screen))
        if (b.visible && x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h && (best < 0 || b.depth >= bestDepth))
            best = static_cast<int>(b.node), bestDepth = b.depth;
    return best;
}

namespace {

bool toNumber(const std::string& s, float& out) {
    char* end = nullptr;
    out = std::strtof(s.c_str(), &end);
    return end && end != s.c_str() && *end == 0;
}

std::string whole(float v) { return std::to_string(static_cast<int>(std::lround(v))); }

constexpr int kHandles[] = {1 | 4, 2 | 4, 1 | 8, 2 | 8, 1, 2, 4, 8}; // 1 left 2 right 4 top 8 bottom

ImVec2 handlePoint(int h, ImVec2 a, ImVec2 b) {
    return ImVec2((h & 1) ? a.x : (h & 2) ? b.x : (a.x + b.x) * 0.5f, (h & 4) ? a.y : (h & 8) ? b.y : (a.y + b.y) * 0.5f);
}

} // namespace

bool App::selectedBox(NodeBox& out) const {
    if (!m_hasSelection || m_screen == kNoScreen || m_docPaths.empty()) return false;
    for (const NodeBox& b : m_ui->boxes(m_screen))
        if (b.visible && b.node < m_docPaths.size() && m_docPaths[b.node] == m_selected) {
            out = b;
            return true;
        }
    return false;
}

// Move needs a number "pos" (layout children and $tokens aren't dragged); resize changes only the dragged axes
void App::startDrag(int kind, int handle, float mx, float my) {
    m_drag = kind, m_handle = handle;
    m_dragArmed = kind != 1;
    m_dragStart[0] = mx, m_dragStart[1] = my;
    m_dragBefore = m_text;
    if (kind == 3) return;
    const SourceNode* n = findNode(m_source, m_selected);
    NodeBox b{};
    if (!n || m_selected.empty() || m_source.exported || !m_sourceError.empty() || !selectedBox(b)) {
        m_drag = 0;
        return;
    }
    std::string value;
    std::vector<std::string> w;
    m_startPos[0] = m_startPos[1] = 0.0f;
    const bool hasPos = getStyledProperty(*n, "pos", m_doc, m_theme, value) && (w = words(value)).size() == 2 && toNumber(w[0], m_startPos[0]) &&
                        toNumber(w[1], m_startPos[1]);
    if (kind == 1 && !hasPos) {
        m_drag = 0;
        return; // selected only; layout children move with their parent
    }
    if (kind == 2 && !hasPos) m_handle &= ~(1 | 4); // the left/top edges need a pos
    if (kind == 2 && m_handle == 0) {
        m_drag = 0;
        return;
    }
    m_startSize[0] = b.w, m_startSize[1] = b.h; // hug/fill/$token start from the drawn size
    if (getStyledProperty(*n, "size", m_doc, m_theme, value)) {
        w = words(value);
        for (size_t i = 0; i < 2 && i < w.size(); ++i) toNumber(w[i], m_startSize[i]);
    }
}

void App::applyDrag(float dx, float dy, bool snap) {
    SourceNode* n = findNode(m_source, m_selected);
    if (!n) return;
    auto grid = [&](float v) { return snap ? std::round(v / 10.0f) * 10.0f : v; }; // Shift: 10-unit grid
    if (m_drag == 1) setProperty(*n, "pos", whole(grid(m_startPos[0] + dx)) + " " + whole(grid(m_startPos[1] + dy)));
    else if (m_drag == 2) {
        float x = m_startPos[0], y = m_startPos[1], w = m_startSize[0], h = m_startSize[1];
        if (m_handle & 2) w = grid(x + w + dx) - x;
        if (m_handle & 8) h = grid(y + h + dy) - y;
        if (m_handle & 1) {
            const float right = x + w;
            x = grid(x + dx);
            w = right - x;
        }
        if (m_handle & 4) {
            const float bottom = y + h;
            y = grid(y + dy);
            h = bottom - y;
        }
        std::string value;
        std::vector<std::string> size = getStyledProperty(*n, "size", m_doc, m_theme, value) ? words(value) : std::vector<std::string>{};
        size.resize(2, "hug");
        if (m_handle & 3) size[0] = whole(std::max(w, 1.0f));
        if (m_handle & 12) size[1] = whole(std::max(h, 1.0f));
        setProperty(*n, "size", size[0] + " " + size[1]);
        if (m_handle & 5) setProperty(*n, "pos", whole(x) + " " + whole(y));
    }
    sourceEdited();
}

// The node whose states the preview can show: the selected one, or the nearest one around it that has some (a click on a
// button often picks its label). -1: none
int App::stateNode() const {
    if (!m_hasSelection || m_docPaths.empty()) return -1;
    int best = -1;
    for (size_t i = 0; i < m_docPaths.size() && i < m_doc.nodes.size(); ++i) {
        const Node& d = m_doc.nodes[i];
        const auto& path = m_docPaths[i];
        const bool stateful = !d.states.empty() || (d.widget != WidgetKind::None && d.widget != WidgetKind::List && d.widget != WidgetKind::Scroll);
        if (!stateful || path.size() > m_selected.size() || !std::equal(path.begin(), path.end(), m_selected.begin())) continue;
        if (best < 0 || path.size() > m_docPaths[static_cast<size_t>(best)].size()) best = static_cast<int>(i);
    }
    return best;
}

// The row above the picture: the state the selected button, toggle or slider is shown in
void App::drawStates() {
    struct Choice {
        State state;
        const char* name;
    };
    static constexpr Choice kChoices[] = {{State::Normal, trn("Normal")}, {State::Hover, trn("Hover")},       {State::Pressed, trn("Pressed")},
                                          {State::Focus, trn("Focus")},   {State::Disabled, trn("Disabled")}, {State::Checked, trn("On")}};
    const int node = stateNode();
    if (node != m_stateNode) m_state = State::Normal; // another node, or its place in the file changed
    m_stateNode = node;
    const float pad = ImGui::GetStyle().WindowPadding.x * 0.5f;
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + pad * 2.0f, ImGui::GetCursorPosY() + pad));
    ImGui::BeginDisabled(node < 0);
    form::beginSegments();
    const Node* d = node >= 0 ? &m_doc.nodes[static_cast<size_t>(node)] : nullptr;
    for (const Choice& c : kChoices) {
        if (c.state == State::Checked && d && d->widget != WidgetKind::Toggle) continue;
        if (form::segment(tr(c.name), m_state == c.state)) m_state = c.state;
        const bool looks = c.state == State::Normal || !d || std::any_of(d->states.begin(), d->states.end(), [&](const StateOverride& o) { return o.state == c.state; });
        if (!looks) ImGui::SetItemTooltip("%s", tr("Nothing changes in this state: it has no \"on\" line"));
    }
    form::endSegments();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    // At the right end the situation the screen is shown in; the text between is cut when the panel is narrow
    const float setWidth = 150.0f * ImGui::GetStyle().FontScaleDpi, setX = ImGui::GetWindowWidth() - setWidth - pad * 2.0f;
    const ImVec2 clip = ImGui::GetWindowPos();
    ImGui::PushClipRect(clip, ImVec2(clip.x + setX - ImGui::GetStyle().ItemSpacing.x, clip.y + ImGui::GetWindowHeight()), true);
    ImGui::TextDisabled("%s", d ? d->name.c_str() : tr("Select a button, toggle or slider to see its states"));
    ImGui::PopClipRect();
    ImGui::SameLine(setX);
    ImGui::SetNextItemWidth(setWidth);
    valueSetCombo("##previewset");
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad - ImGui::GetStyle().ItemSpacing.y);
    m_ui->setPreviewState(m_screen, node, m_state);
}

// Where a gamepad's focus goes: an arrow for each move, from the side it leaves to the side it arrives at. Out of reach: red
void App::drawFocusMap(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel) const {
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const ImU32 line = ImGui::GetColorU32(form::accent()), bad = ImGui::GetColorU32(mkkit::danger());
    const auto side = [&](const FocusStop& s, int dir, float shift) { // the middle of one side, moved along it
        const ImVec2 a = toPanel(s.x, s.y), b = toPanel(s.x + s.w, s.y + s.h);
        const ImVec2 mid((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        return dir == 0 ? ImVec2(mid.x + shift, a.y) : dir == 1 ? ImVec2(mid.x + shift, b.y) : dir == 2 ? ImVec2(a.x, mid.y + shift) : ImVec2(b.x, mid.y + shift);
    };
    int only = -1; // under the mouse: its own moves alone, since a full menu is a web of arrows
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    for (size_t i = 0; m_previewHovered && i < m_focusMap.stops.size(); ++i) {
        const FocusStop& s = m_focusMap.stops[i];
        const ImVec2 a = toPanel(s.x, s.y), b = toPanel(s.x + s.w, s.y + s.h);
        if (mouse.x >= a.x && mouse.y >= a.y && mouse.x < b.x && mouse.y < b.y) only = static_cast<int>(i);
    }
    for (size_t i = 0; i < m_focusMap.stops.size(); ++i) {
        const FocusStop& s = m_focusMap.stops[i];
        const bool first = static_cast<int>(i) == m_focusMap.first;
        const ImU32 color = s.reached && s.returns ? line : bad;
        draw.AddRect(toPanel(s.x, s.y), toPanel(s.x + s.w, s.y + s.h), color, 3.0f * dpi, 0, (first ? 3.0f : 1.5f) * dpi);
        for (int dir = 0; dir < 4; ++dir) {
            if (s.next[dir] < 0 || s.next[dir] == static_cast<int>(i) || (only >= 0 && only != static_cast<int>(i))) continue;
            const float shift = (dir == 0 || dir == 2 ? -5.0f : 5.0f) * dpi; // there and back side by side
            const ImVec2 from = side(s, dir, shift), to = side(m_focusMap.stops[static_cast<size_t>(s.next[dir])], dir ^ 1, shift);
            const ImVec2 d(to.x - from.x, to.y - from.y);
            const float length = std::sqrt(d.x * d.x + d.y * d.y);
            if (length < 1.0f) continue;
            const ImVec2 u(d.x / length, d.y / length);
            const float head = std::min(7.0f * dpi, length);
            draw.AddLine(from, ImVec2(to.x - u.x * head, to.y - u.y * head), color, 1.5f * dpi);
            draw.AddTriangleFilled(to, ImVec2(to.x - u.x * head - u.y * head * 0.5f, to.y - u.y * head + u.x * head * 0.5f),
                                   ImVec2(to.x - u.x * head + u.y * head * 0.5f, to.y - u.y * head - u.x * head * 0.5f), color);
        }
    }
    const ImVec2 at(toPanel(0, 0).x + 8.0f * dpi, toPanel(0, 0).y + 8.0f * dpi);
    if (!m_focusMap.stops.empty() && !m_focusMap.navigation)
        draw.AddText(at, ImGui::GetColorU32(mkkit::warning()), tr("Mouse only: the board has no navigation line, so a gamepad can't move here"));
    else if (m_focusMap.stops.empty()) draw.AddText(at, ImGui::GetColorU32(mkkit::gray(11)), tr("This screen has nothing to focus"));
}

void App::drawPreview(double dt) {
    m_previewHovered = false;
    bool* open = m_shell.dock.panel("Preview"); // nullptr: closed
    if (!open) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin(panelTitle(kIconPreview, "Preview").c_str(), open, m_interact ? ImGuiWindowFlags_NoNavInputs : 0); // the arrow keys are the screen's then
    ImGui::PopStyleVar();
    if (m_screen == kNoScreen) {
        mkkit::emptyState(tr("Pick a .ui file on the left"));
        ImGui::End();
        return;
    }
    drawStates();
    const Resolution& res = kResolutions[m_resolution];
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float fit = std::max(0.05f, std::min(avail.x / res.w, avail.y / res.h)) * m_zoom;
    const ImVec2 size(res.w * fit, res.h * fit);
    const ImVec2 pos(std::floor(cursor.x + (avail.x - size.x) * 0.5f + m_panX), std::floor(cursor.y + (avail.y - size.y) * 0.5f + m_panY));

    // The whole panel takes the mouse (zoom and pan work outside the picture too)
    ImGui::SetCursorScreenPos(cursor);
    ImGui::InvisibleButton("##preview", ImVec2(std::max(avail.x, 1.0f), std::max(avail.y, 1.0f)),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    m_previewHovered = hovered;
    SourceNode dropped; // a library item let go over the preview
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("MKUI_WIDGET")) {
            const int index = *static_cast<const int*>(p->Data);
            if (index >= 0 && index < static_cast<int>(std::size(kWidgets))) parseNodeText(kWidgets[index].text, dropped);
        } else if (const ImGuiPayload* c = ImGui::AcceptDragDropPayload("MKUI_COMPONENT")) {
            dropped.kind = "use";
            dropped.args.assign(static_cast<const char*>(c->Data), static_cast<size_t>(c->DataSize));
            dropped.name = utf8Of(pathOf(dropped.args).stem());
        }
        ImGui::EndDragDropTarget();
    }
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const float mx = (mouse.x - pos.x) / fit, my = (mouse.y - pos.y) / fit; // preview pixels
    const bool overPicture = hovered && mx >= 0 && my >= 0 && mx < res.w && my < res.h;

    FrameInput input;
    static float lastX = 0, lastY = 0;
    if (m_interact && overPicture) {
        input.mouse = true;
        input.mouseX = mx, input.mouseY = my;
        input.mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        input.mousePressed = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        input.mouseMoved = mx != lastX || my != lastY;
        input.wheel = io.MouseWheel;
    }
    lastX = mx, lastY = my;
    if (m_interact && (hovered || ImGui::IsWindowFocused()) && !io.WantTextInput) {
        const auto pressed = [](ImGuiKey key, ImGuiKey pad, bool repeat) { return ImGui::IsKeyPressed(key, repeat) || ImGui::IsKeyPressed(pad, repeat); };
        input.navigation = true;
        input.up = pressed(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp);
        input.down = pressed(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown);
        input.left = pressed(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft);
        input.right = pressed(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight);
        input.confirm = pressed(ImGuiKey_Enter, ImGuiKey_GamepadFaceDown, false);
        input.back = pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight, false);
    }
    const Uint64 begin = SDL_GetTicksNS();
    m_ui->update(input, Viewport{0, 0, static_cast<f32>(res.w), static_cast<f32>(res.h)}, dt);
    for (const Action& a : m_ui->actions()) {
        m_actions.push_back(a.name + (a.node.empty() ? "" : "  (" + a.node + ")"));
        if (m_actions.size() > 50) m_actions.erase(m_actions.begin());
    }
    m_ui->render(); // timed here; renderPreview takes the same quads again
    m_uiMs += (static_cast<float>(SDL_GetTicksNS() - begin) * 1e-6f - m_uiMs) * (m_uiMs == 0.0f ? 1.0f : 0.05f);
    renderPreview(res.w, res.h);
    m_focusMap = m_ui->focusMap(m_screen);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddImage(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(m_target)), pos, ImVec2(pos.x + size.x, pos.y + size.y));

    // Logical (board) units ↔ panel: screen pixel = origin + logical × scale
    const ScreenInfo info = m_ui->info(m_screen);
    const float unit = std::max(info.scale, 1e-4f);
    auto toPanel = [&](float x, float y) { return ImVec2(pos.x + (info.originX + x * unit) * fit, pos.y + (info.originY + y * unit) * fit); };
    const float lx = (mx - info.originX) / unit, ly = (my - info.originY) / unit;
    if (!dropped.kind.empty() && !m_source.exported && m_sourceError.empty()) dropNode(std::move(dropped), lx, ly);

    // Zoom at the mouse (wheel), pan with the middle button or Space + left, F fits again
    if (hovered && !m_interact && io.MouseWheel != 0.0f) {
        const float old = m_zoom;
        m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.1f, 16.0f);
        const float k = m_zoom / old;
        const ImVec2 c(cursor.x + avail.x * 0.5f + m_panX, cursor.y + avail.y * 0.5f + m_panY); // picture center
        m_panX += (mouse.x - c.x) * (1.0f - k);
        m_panY += (mouse.y - c.y) * (1.0f - k);
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) startDrag(3, 0, mouse.x, mouse.y);

    // Selected box and its handles
    NodeBox sel{};
    const bool hasBox = selectedBox(sel);
    const bool handles = hasBox && !m_interact && !m_selected.empty() && !m_source.exported;
    ImVec2 a, b;
    int hoverHandle = 0;
    if (hasBox) {
        a = toPanel(sel.x, sel.y), b = toPanel(sel.x + sel.w, sel.y + sel.h);
        if (handles && hovered)
            for (int h : kHandles) {
                const ImVec2 p = handlePoint(h, a, b);
                if (std::fabs(mouse.x - p.x) <= 6 && std::fabs(mouse.y - p.y) <= 6) {
                    hoverHandle = h;
                    break;
                }
            }
    }
    const int hoverNode = !m_interact && overPicture && !hoverHandle && m_drag == 0 ? pickNode(lx, ly) : -1;
    const bool mapped = !m_docPaths.empty();

    if (!m_interact && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (ImGui::IsKeyDown(ImGuiKey_Space)) startDrag(3, 0, mouse.x, mouse.y);
        else if (hoverHandle) startDrag(2, hoverHandle, mouse.x, mouse.y);
        else if (hoverNode >= 0 && mapped && static_cast<size_t>(hoverNode) < m_docPaths.size()) {
            m_selected = m_docPaths[hoverNode], m_hasSelection = true;
            startDrag(1, 0, mouse.x, mouse.y);
        } else m_hasSelection = false;
    }
    if (m_drag) {
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        const float dx = mouse.x - m_dragStart[0], dy = mouse.y - m_dragStart[1];
        if (m_drag == 3) m_panX += io.MouseDelta.x, m_panY += io.MouseDelta.y;
        else {
            if (!m_dragArmed && (std::fabs(dx) > 3 || std::fabs(dy) > 3)) m_dragArmed = true;
            if (m_dragArmed && down) applyDrag(dx / (fit * unit), dy / (fit * unit), io.KeyShift);
        }
        if (!down) {
            if (m_drag != 3 && m_dragBefore != m_text) { // the whole drag is one undo step
                m_history.push(m_dragBefore);
            }
            m_drag = 0;
        }
    }

    for (const NodeBox& nb : m_ui->boxes(m_screen)) {
        if (!nb.visible) continue;
        if (static_cast<int>(nb.node) == hoverNode && !(hasBox && nb.node == sel.node))
            draw->AddRect(toPanel(nb.x, nb.y), toPanel(nb.x + nb.w, nb.y + nb.h), IM_COL32(255, 255, 255, 110));
        if (nb.overflow) draw->AddRect(toPanel(nb.x, nb.y), toPanel(nb.x + nb.w, nb.y + nb.h), IM_COL32(255, 120, 60, 200));
    }
    if (hasBox) {
        draw->AddRect(a, b, IM_COL32(80, 170, 255, 255), 0, 0, 2.0f);
        if (handles)
            for (int h : kHandles) {
                const ImVec2 p = handlePoint(h, a, b);
                const bool hot = h == hoverHandle || (m_drag == 2 && h == m_handle);
                draw->AddRectFilled(ImVec2(p.x - 4, p.y - 4), ImVec2(p.x + 4, p.y + 4), hot ? IM_COL32(80, 170, 255, 255) : IM_COL32(255, 255, 255, 255));
                draw->AddRect(ImVec2(p.x - 4, p.y - 4), ImVec2(p.x + 4, p.y + 4), IM_COL32(30, 90, 170, 255));
            }
        if (const SourceNode* n = findNode(m_source, m_selected)) {
            const std::string label = n->name + "  " + whole(sel.w) + " x " + whole(sel.h);
            draw->AddText(ImVec2(a.x, b.y + 4), IM_COL32(80, 170, 255, 255), label.c_str());
        }
    }
    if (m_showFocus) drawFocusMap(*draw, toPanel);
    if (hoverHandle)
        ImGui::SetMouseCursor(hoverHandle == 1 || hoverHandle == 2   ? ImGuiMouseCursor_ResizeEW
                              : hoverHandle == 4 || hoverHandle == 8 ? ImGuiMouseCursor_ResizeNS
                              : hoverHandle == (1 | 4) || hoverHandle == (2 | 8) ? ImGuiMouseCursor_ResizeNWSE
                                                                                 : ImGuiMouseCursor_ResizeNESW);
    const std::string zoom = trf("%d%%   wheel zoom, middle drag pan, F fit, Shift snaps to 10", static_cast<int>(std::lround(fit * 100.0f)));
    draw->AddText(ImVec2(cursor.x + 8, cursor.y + avail.y - ImGui::GetTextLineHeight() - 6), IM_COL32(200, 200, 200, 150), zoom.c_str());
    ImGui::End();
}

} // namespace mkui::tool
