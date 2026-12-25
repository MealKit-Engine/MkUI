#include "AppShared.h"

#include "mkui/PathEdit.h"

#include <cmath>

// The pen: draws a new "shape path" frame on the preview, or changes the points of the selected one
namespace mkui::tool {

using namespace detail;

namespace {

constexpr ImU32 kLine = IM_COL32(80, 170, 255, 255), kDark = IM_COL32(30, 90, 170, 255), kWhite = IM_COL32(255, 255, 255, 255), kFaint = IM_COL32(80, 170, 255, 150);

} // namespace

// The selected node's path in its own units, w and h its box there
bool App::penShape(VectorPath& path, float size[2]) const {
    if (!m_hasSelection || m_selected.empty() || !m_also.empty() || m_source.exported || !m_sourceError.empty()) return false;
    const SourceNode* n = findNode(m_source, m_selected);
    std::string value;
    if (!n || !getStyledProperty(*n, "shape", m_doc, m_theme, value)) return false;
    const std::vector<std::string> w = words(value);
    if (w.size() < 4 || w[0] != "path") return false;
    size[0] = std::strtof(w[1].c_str(), nullptr), size[1] = std::strtof(w[2].c_str(), nullptr);
    std::string data;
    for (size_t i = 3; i < w.size(); ++i) data += (i > 3 ? " " : "") + w[i];
    return size[0] > 0.0f && size[1] > 0.0f && parsePathData(data, path);
}

void App::penWrite(const VectorPath& path, const float size[2]) {
    SourceNode* n = findNode(m_source, m_selected);
    if (!n) return;
    setProperty(*n, "shape", "path " + decimal(size[0]) + " " + decimal(size[1]) + " " + writePathData(path, std::max(size[0], size[1]) < 40.0f ? 3 : 2));
    sourceEdited();
}

// The box follows the outline once a drag is over, so that the handles of the box fit it. Only where the node is placed by hand
void App::penFit() {
    VectorPath path;
    float size[2], at[2];
    NodeBox box{};
    if (!penShape(path, size) || path.subs.empty() || !designPos(m_selected, at) || !selectedBox(box)) return;
    float b[4];
    tightBounds(path, b);
    const float w = b[2] - b[0], h = b[3] - b[1];
    if (w < 0.5f || h < 0.5f) return; // a straight line keeps its box
    if (std::fabs(b[0]) < 0.01f && std::fabs(b[1]) < 0.01f && std::fabs(w - size[0]) < 0.01f && std::fabs(h - size[1]) < 0.01f) return;
    SourceNode* n = findNode(m_source, m_selected);
    std::string value;
    if (atLine(*n, "constraints") || getStyledProperty(*n, "constraints", m_doc, m_theme, value)) return; // its edges mean something else
    const float sx = box.w / size[0], sy = box.h / size[1];
    for (VectorPath::Sub& s : path.subs)
        for (size_t i = 0; i + 1 < s.points.size(); i += 2) s.points[i] -= b[0], s.points[i + 1] -= b[1];
    setPlaced(*n, "pos", decimal(at[0] + b[0] * sx) + " " + decimal(at[1] + b[1] * sy));
    setPlaced(*n, "size", decimal(w * sx) + " " + decimal(h * sy));
    const float fitted[2] = {w, h};
    penWrite(path, fitted);
}

// What was drawn becomes a frame on the board
void App::penFinish(bool closed) {
    VectorPath path;
    std::swap(path, m_pen.path);
    m_pen.drawing = false, m_pen.drag = 0, m_pen.anchor = -1;
    if (path.subs.empty() || anchorCount(path.subs[0]) < 2) return;
    if (closed) {
        VectorPath::Sub& s = path.subs[0];
        const float x = s.points[0], y = s.points[1];
        if (m_pen.closing[0] != 0.0f || m_pen.closing[1] != 0.0f || m_pen.leaving[0] != 0.0f || m_pen.leaving[1] != 0.0f) { // the way back is a curve
            const float ex = s.points[s.points.size() - 2], ey = s.points[s.points.size() - 1];
            s.points.insert(s.points.end(), {ex + m_pen.leaving[0], ey + m_pen.leaving[1], x + m_pen.closing[0], y + m_pen.closing[1], x, y});
        }
        s.closed = true;
    }
    float b[4];
    tightBounds(path, b);
    if (b[2] - b[0] < 1.0f) b[0] -= 0.5f, b[2] += 0.5f;
    if (b[3] - b[1] < 1.0f) b[1] -= 0.5f, b[3] += 0.5f;
    for (VectorPath::Sub& s : path.subs)
        for (size_t i = 0; i + 1 < s.points.size(); i += 2) s.points[i] -= b[0], s.points[i + 1] -= b[1];
    const std::string size = decimal(b[2] - b[0]) + " " + decimal(b[3] - b[1]);
    SourceNode n;
    n.kind = "frame";
    n.name = "shape";
    n.items.push_back({"size " + size});
    n.items.push_back({"shape path " + size + " " + writePathData(path)});
    if (closed) n.items.push_back({"fill #FFFFFF"});
    else {
        n.items.push_back({"stroke 4 #FFFFFF"});
        n.items.push_back({"strokeAlign center"});
        n.items.push_back({"strokeCap round"});
        n.items.push_back({"strokeJoin round"});
    }
    const Path board;
    const float at[2] = {b[0], b[1]};
    insertNode(std::move(n), &board, at);
}

// Delete with a point picked takes the point, not the node
bool App::penDelete() {
    if (!m_pen.on || !m_previewHovered) return false; // in the tree Delete is about nodes
    if (m_pen.drawing) { // the last point
        VectorPath::Sub& s = m_pen.path.subs[0];
        if (anchorCount(s) < 2) m_pen.path.subs.clear(), m_pen.drawing = false;
        else if (anchorCount(s) == 2) s.points.resize(2); // removeAnchor takes a part this short away
        else removeAnchor(m_pen.path, 0, anchorCount(s) - 1), m_pen.drawing = !m_pen.path.subs.empty();
        m_pen.leaving[0] = m_pen.leaving[1] = 0.0f;
        return true;
    }
    VectorPath path;
    float size[2];
    if (m_pen.anchor < 0 || !penShape(path, size) || m_pen.sub >= path.subs.size() || static_cast<size_t>(m_pen.anchor) >= anchorCount(path.subs[m_pen.sub])) return false;
    removeAnchor(path, m_pen.sub, static_cast<size_t>(m_pen.anchor));
    m_pen.anchor = -1;
    if (path.subs.empty()) return false; // nothing left: the node goes
    snapshot();
    penWrite(path, size);
    return true;
}

// Takes the mouse while the pen is on. x, y: the mouse on the board; reach: board units that are a few pixels on the panel
void App::drawPen(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel, float x, float y, float reach, bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const bool clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsKeyDown(ImGuiKey_Space), down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const auto dot = [&](ImVec2 p, bool round, bool hot) {
        const float r = 4.0f * dpi;
        if (round) draw.AddCircleFilled(p, r, hot ? kLine : kWhite), draw.AddCircle(p, r, kDark);
        else draw.AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), hot ? kLine : kWhite), draw.AddRect(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), kDark);
    };
    const auto curve = [&](const VectorPath::Sub& s, const std::function<ImVec2(float, float)>& map) {
        for (size_t i = 2; i + 5 < s.points.size(); i += 6) {
            const f32* p = &s.points[i];
            draw.AddBezierCubic(map(p[-2], p[-1]), map(p[0], p[1]), map(p[2], p[3]), map(p[4], p[5]), kLine, 1.5f * dpi);
        }
    };
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool keys = !io.WantTextInput; // not while a name or value is typed elsewhere

    // Drawing a new one: click for a corner, drag for a curve
    if (m_pen.drawing) {
        VectorPath::Sub& s = m_pen.path.subs[0];
        const size_t count = anchorCount(s);
        const bool overFirst = count > 1 && std::hypot(x - s.points[0], y - s.points[1]) <= reach;
        if (io.KeyShift && !overFirst && m_pen.drag == 0) { // level, upright or at 45 degrees from the last point
            const float dx = x - s.points[s.points.size() - 2], dy = y - s.points[s.points.size() - 1];
            const float turn = std::round(std::atan2(dy, dx) / 0.78539816f) * 0.78539816f, length = dx * std::cos(turn) + dy * std::sin(turn);
            x += length * std::cos(turn) - dx, y += length * std::sin(turn) - dy;
        }
        if (keys && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            m_pen.path.subs.clear(), m_pen.drawing = false, m_pen.drag = 0;
            return;
        }
        if (keys && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) return penFinish(false);
        if (clicked && overFirst) m_pen.drag = 5, m_pen.closing[0] = m_pen.closing[1] = 0.0f;
        else if (clicked) {
            addAnchor(s, x, y);
            if (const size_t n = s.points.size(); n >= 8 && (m_pen.leaving[0] != 0.0f || m_pen.leaving[1] != 0.0f)) s.points[n - 6] = s.points[n - 8] + m_pen.leaving[0], s.points[n - 5] = s.points[n - 7] + m_pen.leaving[1];
            m_pen.leaving[0] = m_pen.leaving[1] = 0.0f;
            m_pen.drag = 4;
        }
        if (m_pen.drag == 4) { // the handle that leaves the new point follows the mouse, the one that comes in mirrors it
            const size_t n = s.points.size();
            const float dx = x - s.points[n - 2], dy = y - s.points[n - 1];
            if (std::hypot(dx, dy) > reach * 0.6f) {
                m_pen.leaving[0] = dx, m_pen.leaving[1] = dy;
                if (n >= 8 && !io.KeyAlt) s.points[n - 4] = s.points[n - 2] - dx, s.points[n - 3] = s.points[n - 1] - dy;
            }
            if (!down) m_pen.drag = 0;
        } else if (m_pen.drag == 5) {
            const float dx = x - s.points[0], dy = y - s.points[1];
            if (std::hypot(dx, dy) > reach * 0.6f) m_pen.closing[0] = -dx, m_pen.closing[1] = -dy;
            if (!down) return penFinish(true);
        }
        curve(s, toPanel);
        const size_t n = s.points.size();
        if (m_pen.drag == 0 && hovered) { // what the next click makes
            const float px = s.points[n - 2], py = s.points[n - 1], tx = overFirst ? s.points[0] : x, ty = overFirst ? s.points[1] : y;
            draw.AddBezierCubic(toPanel(px, py), toPanel(px + m_pen.leaving[0], py + m_pen.leaving[1]), toPanel(tx, ty), toPanel(tx, ty), kFaint, 1.5f * dpi);
        }
        if (m_pen.leaving[0] != 0.0f || m_pen.leaving[1] != 0.0f) {
            const ImVec2 c = toPanel(s.points[n - 2], s.points[n - 1]), h = toPanel(s.points[n - 2] + m_pen.leaving[0], s.points[n - 1] + m_pen.leaving[1]);
            draw.AddLine(c, h, kFaint, dpi);
            dot(h, true, false);
        }
        for (size_t i = 0; i < anchorCount(s); ++i) dot(toPanel(s.points[i * 6], s.points[i * 6 + 1]), false, i == 0 && overFirst);
        return;
    }

    // Changing the selected one
    if (keys && m_pen.drag == 0 && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        m_pen.on = false;
        return;
    }
    VectorPath path;
    float size[2];
    NodeBox box{};
    const bool shape = penShape(path, size) && selectedBox(box) && box.w > 0.0f && box.h > 0.0f;
    if (!shape) m_pen.anchor = -1, m_pen.drag = 0;
    const float sx = shape ? box.w / size[0] : 1.0f, sy = shape ? box.h / size[1] : 1.0f;
    const auto map = [&](float px, float py) { return toPanel(box.x + px * sx, box.y + py * sy); };
    const float px = shape ? (x - box.x) / sx : 0.0f, py = shape ? (y - box.y) / sy : 0.0f;
    const auto far2 = [&](const f32* p) { return std::hypot((p[0] - px) * sx, (p[1] - py) * sy); }; // in board units
    if (shape && m_pen.drag == 0) {
        size_t hotSub = 0;
        int hot = -1, part = 0; // part: 1 the point, 2 the handle that comes in, 3 the one that goes out
        float best = reach;
        if (m_pen.anchor >= 0 && m_pen.sub < path.subs.size() && static_cast<size_t>(m_pen.anchor) < anchorCount(path.subs[m_pen.sub]))
            for (const PathHandle side : {PathHandle::In, PathHandle::Out}) {
                f32 h[2];
                if (handleAt(path.subs[m_pen.sub], static_cast<size_t>(m_pen.anchor), side, h) && far2(h) < best) best = far2(h), hot = m_pen.anchor, hotSub = m_pen.sub, part = side == PathHandle::In ? 2 : 3;
            }
        for (size_t k = 0; k < path.subs.size(); ++k)
            for (size_t i = 0; i < anchorCount(path.subs[k]); ++i) {
                f32 p[2];
                anchorAt(path.subs[k], i, p);
                if (far2(p) < best) best = far2(p), hot = static_cast<int>(i), hotSub = k, part = 1;
            }
        PathPlace place;
        const bool onLine = hot < 0 && nearestPlace(path, px, py, place) && place.distance * std::min(sx, sy) <= reach;
        if (hot >= 0 && part == 1 && hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { // round <-> corner
            VectorPath::Sub& s = path.subs[hotSub];
            if (isSmooth(s, static_cast<size_t>(hot))) makeCorner(s, static_cast<size_t>(hot));
            else makeSmooth(s, static_cast<size_t>(hot));
            snapshot();
            penWrite(path, size);
            penFit();
            return;
        }
        if (clicked && (hot >= 0 || onLine)) {
            m_pen.before = m_text;
            if (hot >= 0) m_pen.sub = hotSub, m_pen.anchor = hot, m_pen.drag = part;
            else { // a new point on the outline
                m_pen.sub = place.sub, m_pen.drag = 1;
                m_pen.anchor = static_cast<int>(splitPiece(path.subs[place.sub], place.piece, place.t));
                penWrite(path, size);
            }
            m_pen.start[0] = x, m_pen.start[1] = y, m_pen.moved = false;
            m_pen.paired = isSmooth(path.subs[m_pen.sub], static_cast<size_t>(m_pen.anchor));
        } else if (clicked) { // away from it: a new shape begins
            clearSelection();
            m_pen.anchor = -1;
        }
        if (onLine && hovered) {
            f32 p[2] = {px, py};
            VectorPath split = path;
            anchorAt(split.subs[place.sub], splitPiece(split.subs[place.sub], place.piece, place.t), p);
            dot(map(p[0], p[1]), true, true);
        }
    } else if (shape && m_pen.sub < path.subs.size() && static_cast<size_t>(m_pen.anchor) < anchorCount(path.subs[m_pen.sub])) {
        VectorPath::Sub& s = path.subs[m_pen.sub];
        if (!m_pen.moved && std::hypot(x - m_pen.start[0], y - m_pen.start[1]) > reach * 0.4f) m_pen.moved = true;
        if (down && m_pen.moved) {
            const float grid = io.KeyShift ? 10.0f : 0.0f; // of the board, as when a node is moved
            const float tx = grid > 0.0f ? (std::round((box.x + px * sx) / grid) * grid - box.x) / sx : px, ty = grid > 0.0f ? (std::round((box.y + py * sy) / grid) * grid - box.y) / sy : py;
            const size_t anchor = static_cast<size_t>(m_pen.anchor);
            if (m_pen.drag == 1) moveAnchor(s, anchor, tx, ty);
            else moveHandle(s, anchor, m_pen.drag == 2 ? PathHandle::In : PathHandle::Out, tx, ty, m_pen.paired && !io.KeyAlt);
            penWrite(path, size);
        } else if (!down) {
            m_pen.drag = 0;
            penFit();
            if (m_text != m_pen.before) pushUndo(m_pen.before); // the whole drag is one undo step
            return;
        }
    }
    if (clicked && !shape) { // the first point of a new one
        clearSelection();
        m_pen.path.subs.clear();
        m_pen.path.moveTo(x, y);
        m_pen.leaving[0] = m_pen.leaving[1] = m_pen.closing[0] = m_pen.closing[1] = 0.0f;
        m_pen.drawing = true, m_pen.drag = 4;
        return;
    }
    if (!shape) return;
    for (size_t k = 0; k < path.subs.size(); ++k) {
        const VectorPath::Sub& s = path.subs[k];
        curve(s, map);
        if (s.closed && s.points.size() >= 2) draw.AddLine(map(s.points[s.points.size() - 2], s.points[s.points.size() - 1]), map(s.points[0], s.points[1]), kLine, 1.5f * dpi);
        for (size_t i = 0; i < anchorCount(s); ++i) {
            f32 p[2], h[2];
            anchorAt(s, i, p);
            const bool picked = k == m_pen.sub && static_cast<int>(i) == m_pen.anchor;
            if (picked)
                for (const PathHandle side : {PathHandle::In, PathHandle::Out})
                    if (handleAt(s, i, side, h)) {
                        draw.AddLine(map(p[0], p[1]), map(h[0], h[1]), kFaint, dpi);
                        dot(map(h[0], h[1]), true, false);
                    }
            dot(map(p[0], p[1]), false, picked);
        }
    }
}

} // namespace mkui::tool
