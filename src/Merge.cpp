#include "mkui/Merge.h"

#include "mkui/Document.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace mkui {
namespace {

using Words = std::vector<std::string>;

Words split(const std::string& s) {
    Words out;
    for (size_t i = 0; i < s.size();) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s[j] != '\r') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

constexpr const char* kNode = "\x01"; // no line begins like that

struct Entry {
    std::string key;  // kNode + id for a node, "#..." for a comment, "~..." for a blank line, else what the line sets
    std::string line; // the head for a node
    bool node() const { return key[0] == kNode[0]; }
    bool quiet() const { return key[0] == '#' || key[0] == '~'; } // nothing the screen shows
};
struct Part { // the file itself, a node or a block (style, animate)
    std::string id, head, parent;
    std::vector<Entry> items;
    u32 line = 0;
};
using Parts = std::map<std::string, Part>; // by id; "" is the file

struct Tree {
    Parts parts;
    std::vector<std::string> order; // ids as they come in the file
};

bool isNode(const std::string& w) { return w == "board" || w == "frame" || w == "text" || w == "image" || w == "use"; }

// Lines of the theme: "color ink ..." and "variant dark color ink ..." set another thing each
std::string rootKey(const Words& w) {
    const size_t n = w[0] == "variant" ? 4 : w[0] == "map" ? 3 : w[0][0] == '@' ? 1 : 2;
    std::string key;
    for (size_t i = 0; i < std::min(n, w.size()); ++i) key += (i ? " " : "") + w[i];
    return key;
}

// "with label ..." and "set title color ..." of a use too
std::string innerKey(const Words& w, const std::string& line) {
    if (w[0] == "with" && w.size() > 1) return "with " + w[1];
    if (w[0] == "set" && w.size() > 2) return "set " + w[1] + " " + w[2];
    return lineKey(line);
}

bool read(const std::string& text, Tree& out) {
    out = {};
    out.parts[""] = {};
    std::vector<std::string> open = {""};
    std::map<std::string, u32> names; // how often an id came
    std::map<std::string, std::map<std::string, u32>> keys;
    std::vector<u32> blanks = {0};
    const auto add = [&](std::string key, const std::string& line) {
        const u32 k = keys[open.back()][key]++;
        if (k) key += "#" + std::to_string(k);
        // A blank line belongs to what follows it
        std::vector<Entry>& items = out.parts[open.back()].items;
        for (u32& b = blanks.back(); b; --b) items.push_back({"~" + std::to_string(b) + key, ""});
        items.push_back({std::move(key), line});
    };
    u32 number = 0;
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        const std::string raw = text.substr(pos, end - pos);
        pos = end + 1;
        ++number;
        const Words w = split(raw);
        if (w.empty()) {
            ++blanks.back();
            continue;
        }
        const size_t a = raw.find_first_not_of(" \t\r"), b = raw.find_last_not_of(" \t\r");
        const std::string line = raw.substr(a, b - a + 1);
        const bool root = open.size() == 1, block = root && (w[0] == "style" || w[0] == "animate" || w[0] == "machine");
        const std::string outer = open.back().substr(0, open.back().find(' ')) + " "; // "style " of "style title"; a node's id has no space
        const bool inBlock = !root && outer.size() <= open.back().size();
        if (line[0] == '#') add(line, line);
        else if (block || (!inBlock && isNode(w[0]))) {
            if (!block && w.size() < 2) return false;
            std::string id = w[0] == "board" ? "board" : block ? w[0] + " " + (w.size() > 1 ? w[1] : "") : w[1];
            const u32 k = names[id]++;
            if (k) id += "#" + std::to_string(k);
            add(kNode + id, line);
            out.parts[id] = {id, line, open.back(), {}, number};
            out.order.push_back(id);
            open.push_back(id);
            blanks.push_back(0);
        } else if (w[0] == "end" && !root) {
            open.pop_back();
            blanks.pop_back();
        } else if (w[0] == "end") return false;
        else add(root ? rootKey(w) : outer == "machine " && inBlock ? line : innerKey(w, line), line);
    }
    return open.size() == 1;
}

std::vector<std::string> childIds(const Part& p) {
    std::vector<std::string> out;
    for (const Entry& e : p.items)
        if (e.node()) out.push_back(e.key.substr(1));
    return out;
}

std::string kindOf(const Part& p) { return p.head.substr(0, p.head.find(' ')); }

// A node of base that the other text doesn't have, and one there with the same parent and mostly the same content under a name base doesn't
// have: it was renamed, and gets base's id
void followRenames(const Tree& base, Tree& to) {
    for (const std::string& id : std::vector<std::string>(to.order)) {
        if (base.parts.count(id) || !to.parts.count(id)) continue;
        const Part& made = to.parts.at(id);
        std::string best;
        float bestShare = 0.5f;
        for (const std::string& old : base.order) {
            const Part& was = base.parts.at(old);
            if (to.parts.count(old) || was.parent != made.parent || kindOf(was) != kindOf(made)) continue;
            size_t same = 0, all = 0;
            for (const Entry& e : was.items) all += e.quiet() ? 0 : 1;
            for (const Entry& e : made.items) {
                if (e.quiet()) continue;
                const bool there = std::any_of(was.items.begin(), was.items.end(), [&](const Entry& o) { return o.key == e.key && (e.node() || o.line == e.line); });
                same += there ? 1 : 0, all += there ? 0 : 1;
            }
            const float share = all ? static_cast<float>(same) / static_cast<float>(all) : 0.0f;
            if (share > bestShare) best = old, bestShare = share;
        }
        if (best.empty()) continue;
        Part moved = std::move(to.parts.at(id));
        to.parts.erase(id);
        moved.id = best;
        for (const std::string& c : childIds(moved))
            if (const auto child = to.parts.find(c); child != to.parts.end()) child->second.parent = best;
        for (Entry& e : to.parts[moved.parent].items)
            if (e.key == kNode + id) e.key = kNode + best;
        to.parts[best] = std::move(moved);
        std::replace(to.order.begin(), to.order.end(), id, best);
    }
}

const Entry* find(const Part* p, const std::string& key) {
    if (p)
        for (const Entry& e : p->items)
            if (e.key == key) return &e;
    return nullptr;
}
const Part* find(const Tree& t, const std::string& id) {
    const auto at = t.parts.find(id);
    return at == t.parts.end() ? nullptr : &at->second;
}

std::string nameOf(const Part& p) { // "frame go"
    const Words w = split(p.head);
    return w.empty() ? "file" : w[0] + (w.size() > 1 ? " " + w[1] : "");
}

bool sameContent(const Part& a, const Part& b) {
    if (a.head != b.head || a.parent != b.parent) return false;
    std::vector<std::string> x, y;
    for (const Entry& e : a.items)
        if (!e.quiet()) x.push_back(e.key + "\n" + (e.node() ? std::string() : e.line));
    for (const Entry& e : b.items)
        if (!e.quiet()) y.push_back(e.key + "\n" + (e.node() ? std::string() : e.line));
    std::sort(x.begin(), x.end()), std::sort(y.begin(), y.end());
    return x == y;
}

// The entries of a that b has too, in a's order
std::vector<std::string> shared(const Part& a, const Part& b, bool nodes) {
    std::vector<std::string> out;
    for (const Entry& e : a.items)
        if (e.node() == nodes && !e.quiet() && find(&b, e.key)) out.push_back(e.key);
    return out;
}

struct Merger {
    Tree base, ours, theirs;
    bool notes = false;
    UiMerge out;
    std::map<std::string, std::string> parent; // of the nodes the merged file has

    // What both sides made of a value. conflict: they made different things of it (ours then)
    static std::optional<std::string> three(const std::optional<std::string>& b, const std::optional<std::string>& o, const std::optional<std::string>& t, bool& conflict) {
        conflict = false;
        if (o == t || t == b) return o;
        if (o == b) return t;
        conflict = true;
        return o;
    }

    void clash(const std::string& node, const std::string& note) { out.conflicts.push_back({node, {}, {}, {}, note}); }

    void place() {
        std::set<std::string> ids;
        for (const Tree* t : {&base, &ours, &theirs}) ids.insert(t->order.begin(), t->order.end());
        std::vector<std::string> back; // kept though one side removed it: what is around it has to stay too
        for (const std::string& id : ids) {
            const Part *b = find(base, id), *o = find(ours, id), *t = find(theirs, id);
            if (o && t) {
                bool conflict = false;
                const std::optional<std::string> p = three(b ? std::optional(b->parent) : std::nullopt, o->parent, t->parent, conflict);
                if (conflict) clash(nameOf(*o), "moved to '" + o->parent + "' here and to '" + t->parent + "' there");
                parent[id] = *p;
            } else if (const Part* one = o ? o : t) {
                if (b && sameContent(*b, *one)) continue; // removed on the other side
                if (b) clash(nameOf(*one), o ? "changed here, removed there" : "removed here, changed there"), back.push_back(id);
                parent[id] = one->parent;
            }
        }
        for (std::string id : back)
            while (!(id = parent[id]).empty() && !parent.count(id)) {
                const Part* p = find(theirs, id) ? find(theirs, id) : find(ours, id) ? find(ours, id) : find(base, id);
                parent[id] = p ? p->parent : std::string();
            }
        // A parent that is gone (its node went elsewhere on one side only), or two nodes that each went into the other
        for (auto& [id, p] : parent) {
            std::string at = p;
            for (size_t steps = 0; !at.empty(); ++steps) {
                if (!parent.count(at) || steps > parent.size()) {
                    const Part* o = find(ours, id);
                    clash(id, "its place here and there don't fit together");
                    p = o && parent.count(o->parent) && o->parent != at && steps <= parent.size() ? o->parent : parent.count("board") && id != "board" ? "board" : "";
                    break;
                }
                at = parent[at];
            }
        }
    }

    // One node's lines, in ours' order (theirs' when only that changed) with what the other added after what it came after there
    void write(const std::string& id, size_t depth) {
        const Part *b = find(base, id), *o = find(ours, id), *t = find(theirs, id);
        if (!o) o = b ? b : t;  // removed here, but it stays: as if nothing had been done to it here
        if (!t) t = b ? b : o;
        const std::string indent(depth * 2, ' ');
        const auto line = [&](const std::string& l) { out.text += l.empty() ? "\n" : indent + l + "\n"; };
        const std::string name = id.empty() ? "file" : nameOf(*o);

        const Part *lead = o, *other = t;
        for (const bool nodes : {true, false})
            if (b && shared(*o, *t, nodes) != shared(*t, *o, nodes)) {
                if (shared(*o, *b, nodes) == shared(*b, *o, nodes)) lead = t, other = o;
                else if (nodes && shared(*t, *b, nodes) != shared(*b, *t, nodes)) clash(name, "its nodes are in another order here and there");
                break;
            }
        std::vector<Entry> items = lead->items;
        for (size_t i = 0; i < other->items.size(); ++i) {
            if (find(lead, other->items[i].key)) continue;
            size_t at = 0;
            for (size_t k = i; k-- > 0 && !at;)
                for (size_t j = 0; j < items.size() && !at; ++j)
                    if (items[j].key == other->items[k].key) at = j + 1;
            items.insert(items.begin() + static_cast<std::ptrdiff_t>(at), other->items[i]);
        }
        for (const Entry& e : items) {
            if (e.node()) {
                const std::string child = e.key.substr(1);
                const auto p = parent.find(child);
                if (p == parent.end() || p->second != id || !written.insert(child).second) continue;
                head(child, depth);
                write(child, depth + 1);
                line("end");
                continue;
            }
            const auto lineOf = [&](const Part* p) {
                const Entry* found = find(p, e.key);
                return found ? std::optional(found->line) : std::nullopt;
            };
            bool conflict = false;
            const std::optional<std::string> was = lineOf(b), here = lineOf(o), there = lineOf(t), made = three(was, here, there, conflict);
            if (conflict && !e.quiet()) {
                out.conflicts.push_back({name, was.value_or(""), here.value_or(""), there.value_or(""), {}});
                if (notes) line("# merge: theirs " + (there ? "has \"" + *there + "\"" : std::string("has no such line")));
            }
            if (made) line(*made);
        }
        for (const auto& [child, p] : parent) // whose place is in neither list
            if (p == id && written.insert(child).second) {
                head(child, depth);
                write(child, depth + 1);
                line("end");
            }
    }
    std::set<std::string> written;

    void head(const std::string& id, size_t depth) {
        const Part *b = find(base, id), *o = find(ours, id), *t = find(theirs, id);
        const auto text = [](const Part* p) { return p ? std::optional(p->head) : std::nullopt; };
        bool conflict = false;
        const std::optional<std::string> made = !o ? text(t) : !t ? text(o) : three(text(b), text(o), text(t), conflict);
        const std::string indent(depth * 2, ' ');
        if (conflict) {
            out.conflicts.push_back({nameOf(*o), b ? b->head : "", o->head, t->head, {}});
            if (notes) out.text += indent + "# merge: theirs has \"" + t->head + "\"\n";
        }
        out.text += indent + made.value_or(b ? b->head : id) + "\n";
    }
};

} // namespace

UiMerge mergeUi(const std::string& base, const std::string& ours, const std::string& theirs, bool notes) {
    UiMerge same;
    same.text = ours;
    if (ours == theirs || theirs == base) return same;
    Merger m;
    m.notes = notes;
    if (!read(base, m.base) || !read(ours, m.ours) || !read(theirs, m.theirs)) {
        same.readable = false;
        return same;
    }
    if (ours == base) {
        same.text = theirs;
        return same;
    }
    followRenames(m.base, m.ours);
    followRenames(m.base, m.theirs);
    m.place();
    m.write("", 0);
    return std::move(m.out);
}

std::vector<UiChange> diffUi(const std::string& before, const std::string& after) {
    Tree a, b;
    std::vector<UiChange> out;
    if (!read(before, a) || !read(after, b)) return out;
    followRenames(a, b);
    const auto lines = [&](const Part& was, const Part& now, const std::string& name) {
        for (const Entry& e : was.items)
            if (const Entry* n = find(&now, e.key); !e.node() && !e.quiet() && (!n || n->line != e.line))
                out.push_back({UiChange::Kind::Changed, name, e.line, n ? n->line : std::string(), now.line});
        for (const Entry& e : now.items)
            if (!e.node() && !e.quiet() && !find(&was, e.key)) out.push_back({UiChange::Kind::Changed, name, {}, e.line, now.line});
    };
    lines(a.parts.at(""), b.parts.at(""), "file");
    const auto parentName = [](const Tree& t, const Part& p) { return p.parent.empty() ? std::string("file") : nameOf(t.parts.at(p.parent)); };
    for (const std::string& id : b.order) {
        const Part& now = b.parts.at(id);
        const Part* was = find(a, id);
        const std::string name = nameOf(now);
        if (!was) {
            if (now.parent.empty() || a.parts.count(now.parent)) out.push_back({UiChange::Kind::Added, name, {}, parentName(b, now), now.line});
            continue; // what is inside a new node is new too
        }
        if (nameOf(*was) != name) out.push_back({UiChange::Kind::Renamed, name, nameOf(*was), name, now.line});
        else if (was->head != now.head) out.push_back({UiChange::Kind::Changed, name, was->head, now.head, now.line});
        if (was->parent != now.parent) out.push_back({UiChange::Kind::Moved, name, parentName(a, *was), parentName(b, now), now.line});
        else if (const Part *p = find(a, was->parent), *q = find(b, now.parent); p && q) {
            // Out of its row: the first of those whose place among the others is another one
            const std::vector<std::string> x = shared(*p, *q, true), y = shared(*q, *p, true);
            const auto first = std::mismatch(x.begin(), x.end(), y.begin(), y.end());
            if (first.first != x.end() && *first.second == kNode + id) out.push_back({UiChange::Kind::Moved, name, {}, {}, now.line});
        }
        lines(*was, now, name);
    }
    for (const std::string& id : a.order) {
        const Part& was = a.parts.at(id);
        if (!b.parts.count(id) && (was.parent.empty() || b.parts.count(was.parent))) out.push_back({UiChange::Kind::Removed, nameOf(was), parentName(a, was), {}, was.line});
    }
    return out;
}

std::string describe(const UiChange& c) {
    switch (c.kind) {
    case UiChange::Kind::Added: return "+ " + c.node + " in " + c.after;
    case UiChange::Kind::Removed: return "- " + c.node + " from " + c.before;
    case UiChange::Kind::Moved: return "> " + c.node + (c.before.empty() ? ": another place in the order" : ": from " + c.before + " to " + c.after);
    case UiChange::Kind::Renamed: return "> " + c.before + " is now " + c.after;
    case UiChange::Kind::Changed: break;
    }
    if (c.before.empty()) return "~ " + c.node + ": + " + c.after;
    if (c.after.empty()) return "~ " + c.node + ": - " + c.before;
    return "~ " + c.node + ": " + c.before + " -> " + c.after;
}

} // namespace mkui
