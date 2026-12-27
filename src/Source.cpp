#include "mkui/Source.h"

#include "mkui/Document.h"
#include "mkui/Format.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace mkui {
namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

// The rest after the first words (text as is)
std::string rest(const std::string& line, size_t words) {
    size_t i = 0;
    for (size_t w = 0; w < words; ++w) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
    }
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    return line.substr(i);
}

bool isHead(const std::string& word) {
    return word == "board" || word == "frame" || word == "text" || word == "image" || word == "use";
}

bool isProperty(const SourceItem& item) {
    return item.child < 0 && !item.line.empty() && item.line[0] != '#';
}

// Line starts with the key's words (and nothing else may follow the key without a space)
bool matches(const std::string& line, const std::vector<std::string>& key) {
    if (line.empty() || line[0] == '#' || key.empty()) return false;
    const std::vector<std::string> words = split(line);
    if (words.size() < key.size()) return false;
    for (size_t i = 0; i < key.size(); ++i)
        if (words[i] != key[i]) return false;
    return true;
}

// Every style name on a "style" line (or "set <child> style") in the node and under it
void styleNames(const SourceNode& n, std::vector<std::string>& out) {
    for (const SourceItem& item : n.items) {
        const std::vector<std::string> words = split(item.line);
        const size_t from = !words.empty() && words[0] == "style" ? 1 : words.size() > 2 && words[0] == "set" && words[2] == "style" ? 3 : words.size();
        out.insert(out.end(), words.begin() + static_cast<std::ptrdiff_t>(from), words.end());
    }
    for (const SourceNode& c : n.children) styleNames(c, out);
}

// Every animation a "play" names in the node and under it (also in "on <state>" and "when" lines)
void playNames(const SourceNode& n, std::vector<std::string>& out) {
    for (const SourceItem& item : n.items) {
        const std::vector<std::string> words = split(item.line);
        if (words.size() >= 2 && words[words.size() - 2] == "play" && words[0] != "content") out.push_back(words.back());
    }
    for (const SourceNode& c : n.children) playNames(c, out);
}

// The file's own style blocks ("style" ... "end" root lines) that names (and what they build on) ask for, in file order. With
// plays also the "animate" blocks they name, and those the taken styles play
std::vector<SourceItem> styleBlocks(const SourceNode& root, std::vector<std::string> names, std::vector<std::string>* plays = nullptr) {
    struct Block {
        size_t first, last;
        std::string name;
        bool animation = false;
        bool taken = false;
    };
    std::vector<Block> blocks;
    bool open = false;
    for (size_t i = 0; i < root.items.size(); ++i) {
        if (root.items[i].child >= 0) continue;
        const std::vector<std::string> words = split(root.items[i].line);
        if (words.empty()) continue;
        if (!open && (words[0] == "style" || words[0] == "animate") && words.size() == 2) {
            blocks.push_back({i, i, words[1], words[0] == "animate"});
            open = true;
        } else if (open && words[0] == "end") {
            blocks.back().last = i;
            open = false;
        }
    }
    for (size_t i = 0; i < names.size(); ++i) // names grows with what the taken styles build on
        for (Block& b : blocks) {
            if (b.animation || b.taken || b.name != names[i]) continue;
            b.taken = true;
            for (size_t l = b.first + 1; l < b.last; ++l) {
                const std::vector<std::string> words = split(root.items[l].line);
                if (!words.empty() && words[0] == "style") names.insert(names.end(), words.begin() + 1, words.end());
                if (plays && words.size() >= 2 && words[words.size() - 2] == "play") plays->push_back(words.back());
            }
        }
    if (plays)
        for (Block& b : blocks) b.taken |= b.animation && std::find(plays->begin(), plays->end(), b.name) != plays->end();
    std::vector<SourceItem> out;
    for (const Block& b : blocks)
        if (b.taken) out.insert(out.end(), root.items.begin() + static_cast<std::ptrdiff_t>(b.first), root.items.begin() + static_cast<std::ptrdiff_t>(b.last + 1));
    return out;
}

std::string joinLine(const std::string& key, const std::string& value) {
    return value.empty() ? key : key + " " + value;
}

void writeNode(const SourceNode& n, u32 depth, std::string& out) {
    const std::string indent(depth * 2, ' ');
    out += indent + n.kind + " " + n.name;
    if (!n.args.empty()) out += " " + n.args;
    out += "\n";
    const std::string inner((depth + 1) * 2, ' ');
    for (const SourceItem& item : n.items) {
        if (item.child >= 0) writeNode(n.children[static_cast<size_t>(item.child)], depth + 1, out);
        else if (item.line.empty()) out += "\n";
        else out += inner + item.line + "\n";
    }
    out += indent + "end\n";
}

// Inserts child at position at (clamped) among the parent's children, with its item before the child that was there
u32 insertChild(SourceNode& parent, u32 at, SourceNode child) {
    const u32 count = static_cast<u32>(parent.children.size());
    if (at > count) at = count;
    size_t itemPos = parent.items.size();
    for (size_t i = 0; i < parent.items.size(); ++i) {
        const i32 c = parent.items[i].child;
        if (at < count && c == static_cast<i32>(at)) {
            itemPos = i;
            break;
        }
        if (at == count && count > 0 && c == static_cast<i32>(count - 1)) itemPos = i + 1;
    }
    for (SourceItem& item : parent.items)
        if (item.child >= static_cast<i32>(at)) ++item.child;
    parent.children.insert(parent.children.begin() + at, std::move(child));
    parent.items.insert(parent.items.begin() + static_cast<std::ptrdiff_t>(itemPos), SourceItem{{}, static_cast<i32>(at)});
    return at;
}

SourceNode eraseChild(SourceNode& parent, u32 index) {
    SourceNode taken = std::move(parent.children[index]);
    parent.children.erase(parent.children.begin() + index);
    for (size_t i = 0; i < parent.items.size();) {
        SourceItem& item = parent.items[i];
        if (item.child == static_cast<i32>(index)) {
            parent.items.erase(parent.items.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (item.child > static_cast<i32>(index)) --item.child;
        ++i;
    }
    return taken;
}

bool mapNode(const SourceNode& n, SourcePath& path, const Document& doc, size_t& i, std::vector<SourcePath>& out) {
    if (i >= doc.nodes.size() || doc.nodes[i].name != n.name) return false;
    if (n.kind == "use") {
        const size_t end = doc.nodes[i].end;
        for (; i < end; ++i) out[i] = path;
        return true;
    }
    out[i++] = path;
    for (u32 c = 0; c < n.children.size(); ++c) {
        path.push_back(c);
        if (!mapNode(n.children[c], path, doc, i, out)) return false;
        path.pop_back();
    }
    return true;
}

} // namespace

bool parseSource(const std::string& text, Source& out, std::string* error) {
    out = {};
    std::vector<SourceNode*> stack{&out.root};
    u32 lineNo = 0;
    size_t pos = 0;
    auto fail = [&](const std::string& message) {
        if (error) *error = "line " + std::to_string(lineNo) + ": " + message;
        return false;
    };
    u32 styleLine = 0; // inside a "style" or "animate" block above or below the board: its lines stay root items, indented
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++lineNo;
        if (lineNo == 1 && line.rfind("# MealKit UI exported from Penpot", 0) == 0) out.exported = true;
        SourceNode& top = *stack.back();
        const std::vector<std::string> words = line.empty() || line[0] == '#' ? std::vector<std::string>{} : split(line);
        if (styleLine) {
            const bool closes = !words.empty() && words[0] == "end";
            top.items.push_back({closes || line.empty() ? line : "  " + line, -1});
            if (closes) styleLine = 0;
        } else if (!words.empty() && (words[0] == "style" || words[0] == "animate" || words[0] == "machine") && stack.size() == 1) {
            styleLine = lineNo;
            top.items.push_back({line, -1});
        } else if (!words.empty() && isHead(words[0])) {
            if (words.size() < 2) return fail("expected \"" + words[0] + " <name>\"");
            if ((words[0] == "board") != (stack.size() == 1)) return fail(words[0] == "board" ? "board inside a node" : "node outside the board");
            if (words[0] == "board" && !out.root.children.empty()) return fail("only one board per file");
            SourceNode n;
            n.kind = words[0];
            n.name = words[1];
            n.args = rest(line, 2);
            top.items.push_back({{}, static_cast<i32>(top.children.size())});
            top.children.push_back(std::move(n));
            stack.push_back(&top.children.back()); // children of top aren't added again until this node closes
        } else if (!words.empty() && words[0] == "end") {
            if (stack.size() == 1) return fail("end without a node");
            stack.pop_back();
        } else {
            top.items.push_back({line, -1});
        }
    }
    if (styleLine) return fail("style, animate or machine without end (opened on line " + std::to_string(styleLine) + ")");
    if (stack.size() != 1) return fail("missing end (" + std::to_string(stack.size() - 1) + " node(s) open)");
    if (out.root.children.empty()) return fail("no board");
    return true;
}

std::string writeSource(const Source& source) {
    std::string out;
    for (const SourceItem& item : source.root.items) {
        if (item.child >= 0) writeNode(source.root.children[static_cast<size_t>(item.child)], 0, out);
        else out += item.line + "\n";
    }
    return out;
}

std::vector<SourcePath> mapDocumentNodes(const Source& source, const Document& doc) {
    if (source.root.children.empty()) return {};
    std::vector<SourcePath> out(doc.nodes.size());
    SourcePath path;
    size_t i = 0;
    if (!mapNode(source.root.children[0], path, doc, i, out) || i != doc.nodes.size()) return {};
    return out;
}

SourceNode* findNode(Source& source, const SourcePath& path) {
    return const_cast<SourceNode*>(findNode(static_cast<const Source&>(source), path));
}

const SourceNode* findNode(const Source& source, const SourcePath& path) {
    if (source.root.children.empty()) return nullptr;
    const SourceNode* n = &source.root.children[0];
    for (u32 c : path) {
        if (c >= n->children.size()) return nullptr;
        n = &n->children[c];
    }
    return n;
}

bool getProperty(const SourceNode& node, const std::string& key, std::string& value) {
    const std::vector<std::string> k = split(key);
    for (const SourceItem& item : node.items)
        if (item.child < 0 && matches(item.line, k)) {
            value = rest(item.line, k.size());
            return true;
        }
    return false;
}

std::vector<std::string> styledLines(const SourceNode& node, const Document& doc, const Theme& theme) {
    std::vector<std::string> lines;
    bool styled = false;
    for (const SourceItem& item : node.items)
        if (isProperty(item)) {
            lines.push_back(item.line);
            styled = styled || matches(item.line, {"style"});
        }
    return styled ? expandStyles(lines, doc.styles, &theme) : lines;
}

bool getStyledProperty(const SourceNode& node, const std::string& key, const Document& doc, const Theme& theme, std::string& value) {
    const bool styled = std::any_of(node.items.begin(), node.items.end(), [](const SourceItem& item) { return isProperty(item) && matches(item.line, {"style"}); });
    if (!styled || key == "style") return getProperty(node, key, value);
    const std::vector<std::string> k = split(key);
    for (const std::string& line : styledLines(node, doc, theme))
        if (matches(line, k)) {
            value = rest(line, k.size());
            return true;
        }
    return false;
}

void setProperty(SourceNode& node, const std::string& key, const std::string& value) {
    const std::vector<std::string> k = split(key);
    const std::string line = joinLine(key, value);
    bool done = false;
    for (size_t i = 0; i < node.items.size();) {
        SourceItem& item = node.items[i];
        if (item.child < 0 && matches(item.line, k)) {
            if (done) {
                node.items.erase(node.items.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            item.line = line;
            done = true;
        }
        ++i;
    }
    if (done) return;
    // After the last property line; without one, before the first child
    size_t at = node.items.size();
    bool hasProperty = false;
    for (size_t i = 0; i < node.items.size(); ++i)
        if (isProperty(node.items[i])) {
            at = i + 1;
            hasProperty = true;
        }
    if (!hasProperty)
        for (size_t i = 0; i < node.items.size(); ++i)
            if (node.items[i].child >= 0) {
                at = i;
                break;
            }
    node.items.insert(node.items.begin() + static_cast<std::ptrdiff_t>(at), SourceItem{line, -1});
}

bool removeProperty(SourceNode& node, const std::string& key) {
    const std::vector<std::string> k = split(key);
    bool removed = false;
    for (size_t i = 0; i < node.items.size();) {
        if (node.items[i].child < 0 && matches(node.items[i].line, k)) {
            node.items.erase(node.items.begin() + static_cast<std::ptrdiff_t>(i));
            removed = true;
            continue;
        }
        ++i;
    }
    return removed;
}

std::string writeNodeText(const SourceNode& node) {
    std::string out;
    writeNode(node, 0, out);
    return out;
}

bool parseNodeText(const std::string& text, SourceNode& out) {
    Source s;
    if (!parseSource("board clip 1 1\n" + text + "\nend\n", s)) return false;
    const SourceNode& board = s.root.children[0];
    if (board.children.size() != 1) return false;
    for (const SourceItem& item : board.items)
        if (item.child < 0 && !item.line.empty()) return false; // anything beside the node
    out = board.children[0];
    return true;
}

namespace {
bool hasName(const SourceNode& n, const std::string& name) {
    if (n.name == name) return true;
    for (const SourceNode& c : n.children)
        if (hasName(c, name)) return true;
    return false;
}
} // namespace

std::string uniqueName(const Source& source, const std::string& base) {
    if (!hasName(source.root, base)) return base;
    for (u32 i = 2;; ++i) {
        const std::string name = base + std::to_string(i);
        if (!hasName(source.root, name)) return name;
    }
}

bool wrapNode(Source& source, const SourcePath& path, SourceNode frame, SourcePath* wrapped) {
    if (path.empty() || !findNode(source, path)) return false;
    const SourcePath parent(path.begin(), path.end() - 1);
    const SourcePath frameAt = addNode(source, parent, path.back(), std::move(frame));
    SourcePath node = path;
    ++node.back(); // the frame went in front of it
    if (!moveNode(source, node, frameAt, 0)) return false;
    if (wrapped) *wrapped = frameAt;
    return true;
}

SourcePath addNode(Source& source, const SourcePath& parent, u32 at, SourceNode node) {
    SourceNode* p = findNode(source, parent);
    if (!p) return {};
    SourcePath path = parent;
    path.push_back(insertChild(*p, at, std::move(node)));
    return path;
}

bool removeNode(Source& source, const SourcePath& path) {
    if (path.empty()) return false; // the board
    SourceNode* p = findNode(source, SourcePath(path.begin(), path.end() - 1));
    if (!p || path.back() >= p->children.size()) return false;
    eraseChild(*p, path.back());
    return true;
}

bool moveNode(Source& source, const SourcePath& path, const SourcePath& newParent, u32 at, SourcePath* moved) {
    if (path.empty() || !findNode(source, path) || !findNode(source, newParent)) return false;
    if (newParent.size() >= path.size() && std::equal(path.begin(), path.end(), newParent.begin())) return false; // into itself
    const SourcePath oldParent(path.begin(), path.end() - 1);
    SourceNode taken = eraseChild(*findNode(source, oldParent), path.back());
    // Removing shifts later siblings (and paths through them) down by one
    SourcePath target = newParent;
    const size_t level = oldParent.size();
    if (target.size() > level && std::equal(oldParent.begin(), oldParent.end(), target.begin()) && target[level] > path.back())
        --target[level];
    SourceNode* p = findNode(source, target);
    target.push_back(insertChild(*p, at, std::move(taken)));
    if (moved) *moved = target;
    return true;
}

namespace {

// Where a path points after the node at removed was taken out (path isn't it or inside it) / after one was put in at inserted
void afterRemove(SourcePath& path, const SourcePath& removed) {
    const size_t level = removed.size() - 1;
    if (path.size() > level && std::equal(removed.begin(), removed.end() - 1, path.begin()) && path[level] > removed[level]) --path[level];
}
void afterInsert(SourcePath& path, const SourcePath& inserted) {
    const size_t level = inserted.size() - 1;
    if (path.size() > level && std::equal(inserted.begin(), inserted.end() - 1, path.begin()) && path[level] >= inserted[level]) ++path[level];
}

bool startsWith(const SourcePath& path, const SourcePath& with) {
    return path.size() >= with.size() && std::equal(with.begin(), with.end(), path.begin());
}

SourcePath parentOf(const SourcePath& path) { return SourcePath(path.begin(), path.end() - 1); }

} // namespace

std::vector<SourcePath> topPaths(std::vector<SourcePath> paths) {
    std::sort(paths.begin(), paths.end()); // a parent comes right before what is inside it
    std::vector<SourcePath> out;
    for (SourcePath& p : paths)
        if (!p.empty() && (out.empty() || !startsWith(p, out.back()))) out.push_back(std::move(p));
    return out;
}

bool removeNodes(Source& source, const std::vector<SourcePath>& paths) {
    const std::vector<SourcePath> top = topPaths(paths);
    bool any = false;
    for (size_t i = top.size(); i-- > 0;) any |= removeNode(source, top[i]); // last first: the others keep their paths
    return any;
}

bool moveNodes(Source& source, const std::vector<SourcePath>& paths, const SourcePath& newParent, u32 at, std::vector<SourcePath>* moved) {
    std::vector<SourcePath> nodes = topPaths(paths);
    const SourceNode* p = findNode(source, newParent);
    if (nodes.empty() || !p) return false;
    for (const SourcePath& n : nodes)
        if (!findNode(source, n) || startsWith(newParent, n)) return false;
    SourcePath parent = newParent, place = newParent; // place: the child the nodes go before
    place.push_back(std::min(at, static_cast<u32>(p->children.size())));
    for (size_t i = 0; i < nodes.size(); ++i) {
        const SourcePath from = nodes[i];
        // The place is counted without the node itself; the child it goes before may be that node
        afterRemove(place, from);
        SourcePath to;
        if (!moveNode(source, from, parent, place.back(), &to)) return false;
        for (size_t k = 0; k < nodes.size(); ++k) {
            if (k == i) continue;
            afterRemove(nodes[k], from);
            afterInsert(nodes[k], to);
        }
        nodes[i] = to;
        afterRemove(parent, from);
        place = to;
        ++place.back();
    }
    if (moved) *moved = std::move(nodes);
    return true;
}

bool duplicateNodes(Source& source, const std::vector<SourcePath>& paths, std::vector<SourcePath>* made) {
    const std::vector<SourcePath> top = topPaths(paths);
    std::vector<SourceNode> copies;
    std::vector<SourcePath> after; // per copy: the last picked node with its parent
    for (const SourcePath& p : top) {
        const SourceNode* n = findNode(source, p);
        if (!n) return false;
        copies.push_back(*n);
        SourcePath last = p;
        for (const SourcePath& other : top)
            if (parentOf(other) == parentOf(p)) last = other; // top is in file order
        after.push_back(std::move(last));
    }
    if (copies.empty()) return false;
    makeNamesUnique(source, copies);
    std::vector<SourcePath> out;
    for (size_t i = 0; i < copies.size(); ++i) {
        const SourcePath to = addNode(source, parentOf(after[i]), after[i].back() + 1, std::move(copies[i]));
        for (SourcePath& p : out) afterInsert(p, to);
        for (size_t k = i + 1; k < after.size(); ++k) {
            if (after[k] == after[i]) after[k] = to; // the next copy of this group goes after this one
            else afterInsert(after[k], to);
        }
        out.push_back(to);
    }
    if (made) *made = std::move(out);
    return true;
}

bool wrapNodes(Source& source, const std::vector<SourcePath>& paths, SourceNode frame, SourcePath* wrapped) {
    std::vector<SourcePath> nodes = topPaths(paths);
    if (nodes.empty()) return false;
    for (const SourcePath& n : nodes)
        if (!findNode(source, n) || parentOf(n) != parentOf(nodes[0])) return false;
    const SourcePath at = addNode(source, parentOf(nodes[0]), nodes[0].back(), std::move(frame));
    for (SourcePath& n : nodes) afterInsert(n, at);
    if (!moveNodes(source, nodes, at, 0)) return false;
    if (wrapped) *wrapped = at; // the nodes were after it: its path stays
    return true;
}

void makeNamesUnique(const Source& source, std::vector<SourceNode>& nodes) {
    struct Renamer {
        const Source& source;
        std::vector<std::string> taken;
        std::vector<std::pair<std::string, std::string>> renamed; // old, new

        bool isFree(const std::string& name) const {
            return !hasName(source.root, name) && std::find(taken.begin(), taken.end(), name) == taken.end();
        }
        void name(SourceNode& n) {
            if (!isFree(n.name)) {
                std::string stem = n.name;
                while (stem.size() > 1 && stem.back() >= '0' && stem.back() <= '9') stem.pop_back(); // button2 → button3, not button22
                u32 k = 2;
                while (!isFree(stem + std::to_string(k))) ++k;
                renamed.emplace_back(n.name, stem + std::to_string(k));
                n.name = renamed.back().second;
            }
            taken.push_back(n.name);
            for (SourceNode& c : n.children) name(c);
        }
        void references(SourceNode& n) const {
            for (SourceItem& item : n.items) {
                const std::vector<std::string> words = split(item.line);
                if (words.size() >= 2 && (words[0] == "tooltip" || words[0] == "opens")) { // a text may follow the frame's name
                    for (const auto& [from, to] : renamed)
                        if (words[1] == from) {
                            item.line.replace(item.line.find(from, words[0].size()), from.size(), to);
                            break;
                        }
                    continue;
                }
                if (words.size() != 2) continue;
                bool names = false;
                for (const char* key : {"thumb", "focusUp", "focusDown", "focusLeft", "focusRight"}) names |= words[0] == key;
                if (!names) continue;
                for (const auto& [from, to] : renamed)
                    if (words[1] == from) {
                        item.line = words[0] + " " + to;
                        break;
                    }
            }
            for (SourceNode& c : n.children) references(c);
        }
    } renamer{source, {}, {}};
    for (SourceNode& n : nodes) renamer.name(n);
    for (SourceNode& n : nodes) renamer.references(n);
}

std::string writeCopied(const Source& source, const std::vector<SourcePath>& paths) {
    std::string nodes;
    std::vector<std::string> styles, plays;
    for (const SourcePath& p : topPaths(paths)) {
        const SourceNode* n = findNode(source, p);
        if (!n) continue;
        nodes += writeNodeText(*n);
        styleNames(*n, styles);
        playNames(*n, plays);
    }
    std::string out;
    for (const SourceItem& item : styleBlocks(source.root, std::move(styles), &plays)) out += item.line + "\n";
    return out + nodes;
}

bool parseCopied(const std::string& text, CopiedNodes& out) {
    out = {};
    std::string blocks, nodes;
    size_t depth = 0;
    bool inBlock = false;
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        const std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        const std::vector<std::string> words = split(line);
        const std::string first = words.empty() || line[0] == '#' ? std::string() : words[0];
        if (!inBlock && depth == 0 && (first == "style" || first == "animate")) inBlock = true;
        if (inBlock) {
            blocks += line + "\n";
            inBlock = first != "end";
            continue;
        }
        if (first == "board") return false;
        if (depth == 0 && !first.empty() && !isHead(first)) return false; // not a node: some other text
        if (isHead(first)) ++depth;
        else if (first == "end") --depth;
        nodes += line + "\n";
    }
    Source s;
    if (!parseSource(blocks + "board clip 1 1\n" + nodes + "end\n", s)) return false;
    out.nodes = std::move(s.root.children[0].children);
    for (SourceItem& item : s.root.items)
        if (item.child < 0 && !item.line.empty()) out.blocks.push_back(std::move(item));
    return !out.nodes.empty();
}

void addBlocks(Source& source, const std::vector<SourceItem>& blocks, const Theme* theme) {
    size_t board = 0;
    while (board < source.root.items.size() && source.root.items[board].child < 0) ++board;
    const auto known = [&](const std::string& kind, const std::string& name) {
        if (theme && kind == "style")
            for (const Style& s : theme->styles)
                if (s.name == name) return true;
        if (theme && kind == "animate")
            for (const Animation& a : theme->animations)
                if (a.name == name) return true;
        bool open = false;
        for (const SourceItem& item : source.root.items) {
            const std::vector<std::string> words = split(item.line);
            if (item.child >= 0 || words.empty()) continue;
            if (!open && words.size() == 2 && words[0] == kind && words[1] == name) return true;
            if (words[0] == "style" || words[0] == "animate") open = true; // "style" inside a style is a line of it
            if (words[0] == "end") open = false;
        }
        return false;
    };
    for (size_t i = 0; i < blocks.size();) {
        size_t last = i + 1;
        while (last < blocks.size() && split(blocks[last].line) != std::vector<std::string>{"end"}) ++last;
        last = std::min(last + 1, blocks.size());
        const std::vector<std::string> head = split(blocks[i].line);
        if (head.size() == 2 && !known(head[0], head[1])) {
            source.root.items.insert(source.root.items.begin() + static_cast<std::ptrdiff_t>(board), blocks.begin() + static_cast<std::ptrdiff_t>(i),
                                     blocks.begin() + static_cast<std::ptrdiff_t>(last));
            board += last - i;
        }
        i = last;
    }
}

bool nodeAtLine(const std::string& text, u32 line, SourcePath& out) {
    out.clear();
    std::vector<u32> children; // per open node: how many children it has so far
    bool inBlock = false;
    u32 at = 0;
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        const std::string l = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++at;
        const std::vector<std::string> words = l.empty() || l[0] == '#' ? std::vector<std::string>{} : split(l);
        const std::string first = words.empty() ? std::string() : words[0];
        if (inBlock) {
            if (at == line) return false;
            inBlock = first != "end";
            continue;
        }
        if (children.empty() && (first == "style" || first == "animate")) inBlock = true;
        else if (isHead(first)) {
            if (!children.empty()) out.push_back(children.back()++);
            children.push_back(0);
        }
        if (at == line) return !children.empty();
        if (first == "end" && !children.empty()) {
            children.pop_back();
            if (!out.empty()) out.pop_back();
        }
    }
    return false;
}

bool isPlacementLine(const std::string& line) {
    const size_t space = line.find(' ');
    const std::string k = line.substr(0, space);
    for (const char* p : {"pos", "size", "min", "max", "margin", "absolute", "constraints", "rotation", "alignSelf", "justifySelf", "cell"})
        if (k == p) return true;
    return false;
}

bool extractComponent(Source& source, const SourcePath& path, const std::string& name, const std::string& componentPath, i32 w, i32 h,
                      Source& component) {
    if (path.empty() || name.empty() || componentPath.empty()) return false;
    SourceNode* n = findNode(source, path);
    if (!n || n->kind != "frame") return false;
    Source out;
    if (!parseSource("# MealKit UI (hand-written): component " + name + "\n" + uiFormatLine() + "\nboard " + name + " " + std::to_string(w) + " " +
                         std::to_string(h) + "\nend\n",
                     out))
        return false;
    SourceNode& board = out.root.children[0];
    SourceNode use;
    use.kind = "use";
    use.name = n->name;
    use.args = componentPath;
    for (SourceItem& item : n->items) {
        if (item.child < 0 && isPlacementLine(item.line)) use.items.push_back(std::move(item));
        else board.items.push_back(std::move(item)); // look, behaviour, comments, children (indices unchanged)
    }
    board.children = std::move(n->children);
    *n = std::move(use);
    // The screen's own styles the moved nodes name go along (the screen keeps them: other nodes may use them)
    std::vector<std::string> names;
    styleNames(board, names);
    const std::vector<SourceItem> styles = styleBlocks(source.root, std::move(names));
    for (size_t i = 0; i < out.root.items.size(); ++i)
        if (out.root.items[i].child >= 0) {
            out.root.items.insert(out.root.items.begin() + static_cast<std::ptrdiff_t>(i), styles.begin(), styles.end());
            break;
        }
    component = std::move(out);
    return true;
}

} // namespace mkui
