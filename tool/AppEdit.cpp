// MkUI window: the selected nodes and what the Edit menu does with them (clipboard, duplicate, wrap, align, move in the tree).
#include "AppShared.h"

namespace mkui::tool {

// ---------------------------------------------------------------- Selection

void App::select(Path path) {
    m_selected = std::move(path);
    m_hasSelection = true;
    m_also.clear();
}

void App::selectAll(std::vector<Path> paths) {
    clearSelection();
    if (paths.empty()) return;
    m_selected = std::move(paths.back());
    paths.pop_back();
    m_also = std::move(paths);
    m_hasSelection = true;
}

bool App::isSelected(const Path& path) const {
    return m_hasSelection && (m_selected == path || std::find(m_also.begin(), m_also.end(), path) != m_also.end());
}

void App::toggleSelect(const Path& path) {
    if (path.empty()) return; // the board is only selected alone
    if (!m_hasSelection || m_selected.empty()) return select(path);
    std::vector<Path> all = m_also;
    all.push_back(m_selected);
    const auto at = std::find(all.begin(), all.end(), path);
    if (at != all.end()) all.erase(at);
    else all.push_back(path);
    selectAll(std::move(all));
}

std::vector<App::Path> App::selectedNodes() const {
    if (!m_hasSelection) return {};
    std::vector<Path> all = m_also;
    all.push_back(m_selected);
    return topPaths(std::move(all));
}

int App::docNode(const Path& path) const {
    const auto at = std::find(m_docPaths.begin(), m_docPaths.end(), path);
    return at == m_docPaths.end() ? -1 : static_cast<int>(at - m_docPaths.begin());
}

bool App::boxOf(const Path& path, NodeBox& out) const {
    if (m_screen == kNoScreen || m_docPaths.empty()) return false;
    for (const NodeBox& b : m_ui->boxes(m_screen))
        if (b.visible && b.node < m_docPaths.size() && m_docPaths[b.node] == path) {
            out = b;
            return true;
        }
    return false;
}

SourceItem* App::atLine(SourceNode& node, const char* key, std::string* value, std::string* head) const {
    const Resolution& res = kResolutions[m_resolution];
    const f32 aspect = static_cast<f32>(res.w) / static_cast<f32>(res.h);
    SourceItem* found = nullptr; // the last one wins
    for (SourceItem& item : node.items) {
        const std::vector<std::string> w = item.child < 0 ? words(item.line) : std::vector<std::string>{};
        if (w.size() < 3 || w[0] != "at") continue;
        size_t from = 2;
        bool holds = w[1] == "portrait" ? aspect < 1.0f : w[1] == "landscape" ? aspect >= 1.0f : w[1] == "ultrawide" ? aspect >= 2.3f : false;
        if (float v = 0; w[1] == "aspect" && w.size() > 4 && isNumber(w[3], v)) {
            from = 4;
            holds = w[2] == "<" ? aspect < v : w[2] == "<=" ? aspect <= v : w[2] == ">" ? aspect > v : w[2] == ">=" ? aspect >= v : false;
        }
        if (!holds || w[from] != key) continue;
        found = &item;
        std::string first, rest;
        for (size_t i = 0; i <= from; ++i) first += (i ? " " : "") + w[i];
        for (size_t i = from + 1; i < w.size(); ++i) rest += (rest.empty() ? "" : " ") + w[i];
        if (head) *head = first;
        if (value) *value = rest;
    }
    return found;
}

void App::setPlaced(SourceNode& node, const char* key, const std::string& value) {
    std::string head;
    if (SourceItem* item = atLine(node, key, nullptr, &head)) item->line = head + " " + value;
    else setProperty(node, key, value);
}

bool App::designPos(const Path& path, float pos[2]) const {
    const SourceNode* n = findNode(m_source, path);
    const int node = docNode(path);
    if (!n || path.empty() || node < 0) return false;
    const Node& d = m_doc.nodes[static_cast<size_t>(node)];
    if (d.parent < 0 || (m_doc.nodes[static_cast<size_t>(d.parent)].layout != LayoutKind::None && !d.absolute)) return false;
    pos[0] = pos[1] = 0.0f; // without a line
    std::string value;
    if (!atLine(const_cast<SourceNode&>(*n), "pos", &value) && !getStyledProperty(*n, "pos", m_doc, m_theme, value)) return true;
    const std::vector<float> v = numbers(value);
    if (v.size() != 2) return false;
    pos[0] = v[0], pos[1] = v[1];
    return true;
}

// ---------------------------------------------------------------- Clipboard

void App::copyNodes() {
    const std::vector<Path> nodes = selectedNodes();
    if (!nodes.empty()) ImGui::SetClipboardText(writeCopied(m_source, nodes).c_str());
}

void App::pasteNodes() {
    const char* text = ImGui::GetClipboardText();
    CopiedNodes copied;
    if (!text || !parseCopied(text, copied)) {
        notify(tr("The clipboard holds no nodes"));
        return;
    }
    insertNodes(std::move(copied.nodes), nullptr, nullptr, &copied.blocks);
}

void App::duplicateSelection() {
    const std::vector<Path> nodes = selectedNodes();
    if (nodes.empty()) return;
    struct Place {
        float at[2];
        bool own;
    };
    std::vector<Place> places;
    for (const Path& p : nodes) {
        Place place{};
        place.own = designPos(p, place.at);
        places.push_back(place);
    }
    snapshot();
    std::vector<Path> made;
    if (!duplicateNodes(m_source, nodes, &made)) return;
    for (size_t i = 0; i < made.size(); ++i) // a copy exactly on top of the original can't be seen
        if (SourceNode* n = findNode(m_source, made[i]); n && places[i].own) setPlaced(*n, "pos", wholePair(places[i].at[0] + 20.0f, places[i].at[1] + 20.0f));
    selectAll(std::move(made));
    sourceEdited();
}

// ---------------------------------------------------------------- Wrap in frame

// The frame takes the nodes' place and nothing moves: in a layout it lines them up the way the parent did, else it is as large as they are
void App::wrapSelection() {
    const std::vector<Path> nodes = selectedNodes();
    if (nodes.empty()) return;
    const Path parentPath(nodes[0].begin(), nodes[0].end() - 1);
    for (const Path& p : nodes)
        if (Path(p.begin(), p.end() - 1) != parentPath) {
            notify(tr("Only nodes with the same parent can be wrapped together"));
            return;
        }
    const SourceNode* parent = findNode(m_source, parentPath);
    std::vector<const Node*> docs;
    std::vector<Box> boxes; // in the parent's units
    bool free = true;
    for (const Path& p : nodes) {
        const int d = docNode(p);
        NodeBox drawn{};
        if (d < 0) return;
        docs.push_back(&m_doc.nodes[static_cast<size_t>(d)]);
        const bool visible = boxOf(p, drawn);
        float at[2] = {};
        const Node& n = *docs.back();
        free &= designPos(p, at);
        boxes.push_back({at[0], at[1], n.wMode == SizeMode::Fixed || !visible ? n.w : drawn.w, n.hMode == SizeMode::Fixed || !visible ? n.h : drawn.h});
    }
    const bool placed = docs[0]->parent >= 0 && m_doc.nodes[static_cast<size_t>(docs[0]->parent)].layout != LayoutKind::None;
    if (!free && (!placed || std::any_of(docs.begin(), docs.end(), [](const Node* n) { return n->absolute; }))) {
        notify(tr("A node placed by a $token can't be wrapped here: give it a number first"));
        return;
    }
    SourceNode frame;
    frame.kind = "frame";
    frame.name = uniqueName(m_source, "group");
    std::string value;
    if (free) {
        const Box all = boundsOf(boxes);
        setProperty(frame, "pos", wholePair(all.x, all.y));
        setProperty(frame, "size", wholePair(all.w, all.h));
        // Anchored alike: the frame takes that over, the nodes keep it inside the frame
        std::string common;
        bool same = true;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (!getStyledProperty(*findNode(m_source, nodes[i]), "constraints", m_doc, m_theme, value)) value.clear();
            if (i == 0) common = value;
            same &= value == common;
        }
        if (same && !common.empty()) setProperty(frame, "constraints", common);
        snapshot();
        for (size_t i = 0; i < nodes.size(); ++i) setProperty(*findNode(m_source, nodes[i]), "pos", wholePair(boxes[i].x - std::round(all.x), boxes[i].y - std::round(all.y)));
    } else {
        const auto any = [&](SizeMode Node::*mode) { return std::any_of(docs.begin(), docs.end(), [&](const Node* n) { return n->*mode == SizeMode::Fill; }); };
        setProperty(frame, "size", std::string(any(&Node::wMode) ? "fill" : "hug") + (any(&Node::hMode) ? " fill" : " hug"));
        std::string layout;
        getStyledProperty(*parent, "layout", m_doc, m_theme, layout);
        const std::vector<std::string> w = words(layout);
        const bool grid = w.empty() || w[0] == "grid";
        std::string line = grid ? "column" : w[0];
        for (size_t i = 1; !grid && i < w.size(); ++i)
            if (w[i] != "wrap") line += " " + w[i];
        setProperty(frame, "layout", line);
        for (const char* key : {"gap", "align"})
            if (!grid && getStyledProperty(*parent, key, m_doc, m_theme, value)) setProperty(frame, key, value);
        snapshot();
        if (nodes.size() == 1) // where it sits in the parent belongs to the frame now
            for (const char* key : {"cell", "margin", "alignSelf", "justifySelf"}) {
                SourceNode& n = *findNode(m_source, nodes[0]);
                if (!getProperty(n, key, value)) continue;
                setProperty(frame, key, value);
                removeProperty(n, key);
            }
    }
    Path wrapped;
    if (!wrapNodes(m_source, nodes, std::move(frame), &wrapped)) {
        textChanged(); // m_source back from the text
        return;
    }
    select(std::move(wrapped));
    sourceEdited();
}

// ---------------------------------------------------------------- Align and distribute

namespace {
struct ArrangeTool {
    const char* glyph;
    const char* name; // also the command's
};
constexpr ArrangeTool kArrange[] = {{kIconAlignLeft, trn("Align left")},     {kIconAlignCenter, trn("Align centers")},
                                    {kIconAlignRight, trn("Align right")},   {kIconAlignTop, trn("Align top")},
                                    {kIconAlignMiddle, trn("Align middles")}, {kIconAlignBottom, trn("Align bottom")},
                                    {kIconSpaceAcross, trn("Equal gaps across")}, {kIconSpaceDown, trn("Equal gaps down")}};
} // namespace

int App::movableCount() const {
    int count = 0;
    float at[2];
    for (const Path& p : selectedNodes()) count += designPos(p, at) ? 1 : 0;
    return count;
}

void App::arrange(int what) {
    std::vector<DragItem> items;
    std::vector<Box> boxes; // as drawn: nodes with different parents line up on the screen
    for (const Path& p : selectedNodes()) {
        float at[2];
        NodeBox b{};
        if (!designPos(p, at) || !boxOf(p, b)) continue;
        items.push_back({p, at[0], at[1]});
        boxes.push_back({b.x, b.y, b.w, b.h});
    }
    if (items.empty()) return;
    const std::vector<Box> before = boxes;
    if (what >= 6) distributeBoxes(boxes, what == 7);
    else {
        Box within = boundsOf(boxes);
        NodeBox parent{};
        if (items.size() == 1 && boxOf(Path(items[0].path.begin(), items[0].path.end() - 1), parent)) within = {parent.x, parent.y, parent.w, parent.h};
        alignBoxes(boxes, static_cast<AlignTo>(what), within);
    }
    snapshot();
    for (size_t i = 0; i < items.size(); ++i) {
        const float dx = boxes[i].x - before[i].x, dy = boxes[i].y - before[i].y;
        if (std::fabs(dx) < 0.01f && std::fabs(dy) < 0.01f) continue;
        setPlaced(*findNode(m_source, items[i].path), "pos", wholePair(items[i].x + dx, items[i].y + dy));
    }
    sourceEdited();
}

void App::drawArrange() {
    const int movable = canEditNode() ? movableCount() : 0;
    for (int i = 0; i < static_cast<int>(std::size(kArrange)); ++i) {
        if (i) ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::BeginDisabled(movable < (i >= 6 ? 3 : 1));
        if (iconButton(kArrange[i].glyph, tr(kArrange[i].name))) m_arrangePick = i;
        ImGui::EndDisabled();
    }
}

// ---------------------------------------------------------------- Moving in the tree

bool App::canMoveTo(const Path& parent) const {
    const SourceNode* p = findNode(m_source, parent);
    if (!canEditNode() || !p || p->kind == "text" || p->kind == "image") return false;
    for (const Path& n : selectedNodes())
        if (parent.size() >= n.size() && std::equal(n.begin(), n.end(), parent.begin())) return false; // into itself
    return true;
}

// A node that gets another parent stays where it is on the screen, unless that parent's layout places it
void App::moveSelection(const Path& parent, u32 at) {
    const std::vector<Path> nodes = selectedNodes();
    if (nodes.empty() || !canMoveTo(parent)) return;
    const bool intoUse = findNode(m_source, parent)->kind == "use"; // its children go to the component's slot: no place known here
    const int target = docNode(parent);
    const bool layout = target >= 0 && m_doc.nodes[static_cast<size_t>(target)].layout != LayoutKind::None;
    NodeBox into{};
    const bool intoDrawn = boxOf(parent, into);
    struct Place {
        bool other, absolute, drawn; // other: it changes its parent
        NodeBox box;
    };
    std::vector<Place> places;
    for (const Path& p : nodes) {
        Place place{};
        const int d = docNode(p);
        place.other = Path(p.begin(), p.end() - 1) != parent;
        place.absolute = d >= 0 && m_doc.nodes[static_cast<size_t>(d)].absolute;
        place.drawn = boxOf(p, place.box);
        places.push_back(place);
    }
    const std::string before = m_text;
    std::vector<Path> moved;
    if (!moveNodes(m_source, nodes, parent, at, &moved)) return;
    for (size_t i = 0; i < moved.size(); ++i) {
        SourceNode* n = findNode(m_source, moved[i]);
        if (!n || !places[i].other || intoUse) continue;
        if (layout && !places[i].absolute) removeProperty(*n, "pos");
        else if (places[i].drawn && intoDrawn) setProperty(*n, "pos", wholePair(places[i].box.x - into.x, places[i].box.y - into.y));
    }
    selectAll(std::move(moved));
    sourceEdited();
    if (m_text != before) pushUndo(before);
}

} // namespace mkui::tool
