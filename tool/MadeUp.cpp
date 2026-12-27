// The made-up values of a screen, one page at a time. With every flag on, what a game shows one after the other (tabs, windows,
// "found nothing") lies on top of each other. Where it lands says what never shows together.
#include "Checks.h"

#include <cctype>

namespace mkui::tool {
namespace {

constexpr int kRows = 3; // of a made-up list

// "nothing", "noRooms": says that a list is empty, and the made-up ones aren't
bool saysEmpty(const std::string& flag) {
    const std::string leaf = flag.substr(flag.rfind('.') + 1);
    return leaf == "nothing" || leaf == "empty" || leaf == "isEmpty" || (leaf.size() > 2 && leaf.rfind("no", 0) == 0 && std::isupper(static_cast<unsigned char>(leaf[2])));
}
// Only one row of a list has it
bool ofOneRow(const std::string& flag) {
    for (const char* name : {"active", "selected", "current", "picked", "you", "isYou", "focused"})
        if (flag == name) return true;
    return false;
}

struct Shown { // a visible box with a flag of its own
    std::string flag, list;
    std::string below; // the flags around it: only what stands beside each other is compared
    int row = 0;       // which row of the list, counted over the screen
    const NodeBox* box = nullptr;
};

enum class Meet : u8 { No, Same, Over }; // in the same place; the second lies over the first
Meet meet(const NodeBox& a, const NodeBox& b) {
    const float w = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x), h = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
    const float sizeA = a.w * a.h, sizeB = b.w * b.h;
    if (w <= 0.0f || h <= 0.0f || sizeA <= 0.0f || sizeB <= 0.0f) return Meet::No;
    if (w * h >= std::max(sizeA, sizeB) * 0.5f) return Meet::Same;
    return w * h >= std::min(sizeA, sizeB) * 0.35f ? Meet::Over : Meet::No;
}

} // namespace

MadeUp madeUpOf(const Document& doc, const std::vector<NodeBox>& boxes) {
    // Each flag with where it shows and the flags around that
    std::vector<Shown> shown;
    std::vector<std::string> flags, lists; // of the screen in the order of the file; lists with flags in their rows
    std::map<std::string, std::vector<std::string>> rowFlags;
    std::map<std::string, std::vector<std::string>> around;
    std::vector<int> rowOf(doc.nodes.size(), 0);
    int rows = 0;
    const auto once = [](std::vector<std::string>& to, const std::string& s) {
        if (std::find(to.begin(), to.end(), s) == to.end()) to.push_back(s);
    };
    for (const NodeBox& b : boxes) {
        const Node& n = doc.nodes[b.node];
        const i32 parent = n.parent;
        const bool isRow = parent >= 0 && doc.nodes[static_cast<size_t>(parent)].widget == WidgetKind::List;
        rowOf[b.node] = isRow ? ++rows : parent >= 0 ? rowOf[static_cast<size_t>(parent)] : 0;
        if (!b.visible || n.visibleField.empty() || n.visibleField[0] == '!' || n.hasVisibleWhen) continue;
        if (std::any_of(doc.locals.begin(), doc.locals.end(), [&](const LocalValue& l) { return l.name == n.visibleField; })) continue;
        Shown s{n.visibleField, {}, {}, rowOf[b.node], &b};
        bool same = true; // still in the list of the node itself
        for (i32 p = parent; p >= 0; p = doc.nodes[static_cast<size_t>(p)].parent) {
            const Node& up = doc.nodes[static_cast<size_t>(p)];
            if (up.widget == WidgetKind::List) {
                if (s.list.empty()) s.list = listAround(doc, p);
                same = false;
            }
            if (same && !up.visibleField.empty() && up.visibleField[0] != '!') {
                s.below += up.visibleField + " ";
                once(around[s.flag], up.visibleField);
            }
        }
        if (s.list.empty()) once(flags, s.flag);
        else {
            once(lists, s.list);
            once(rowFlags[s.list], s.flag);
        }
        shown.push_back(std::move(s));
    }

    const auto between = [&](const std::string& list, const std::string& a, const std::string& b) {
        Meet found = Meet::No;
        for (const Shown& x : shown)
            for (const Shown& y : shown) {
                if (x.flag != a || y.flag != b || x.list != list || y.list != list || x.row != y.row || x.below != y.below) continue;
                const Meet m = meet(*x.box, *y.box);
                if (m == Meet::Same) return m;
                if (m == Meet::Over) found = m;
            }
        return found;
    };
    // Everywhere they meet, `large` is the larger one and drawn before
    const auto behind = [&](const std::string& list, const std::string& large, const std::string& small) {
        for (const Shown& x : shown)
            for (const Shown& y : shown)
                if (x.flag == large && y.flag == small && x.list == list && y.list == list && x.row == y.row && x.below == y.below && meet(*x.box, *y.box) != Meet::No &&
                    (x.box > y.box || x.box->w * x.box->h < y.box->w * y.box->h))
                    return false;
        return true;
    };
    // What shows with `first`: its surroundings, then the others in the order of the file as long as they have a place of their own.
    // Small things over large ones (a question over a window) wait for a page of their own, with the large one behind them
    const auto pageOf = [&](const std::string& list, const std::vector<std::string>& all, const std::string& first) {
        std::vector<std::string> on{first};
        if (const auto up = around.find(first); up != around.end() && list.empty())
            for (const std::string& f : up->second) once(on, f);
        for (const std::string& f : all) {
            if (std::find(on.begin(), on.end(), f) != on.end() || saysEmpty(f)) continue;
            const bool room = std::all_of(on.begin(), on.end(), [&](const std::string& o) {
                const Meet m = between(list, o, f);
                return m == Meet::No || (m == Meet::Over && o == first && behind(list, f, o));
            });
            if (room) on.push_back(f);
        }
        return on;
    };
    const auto pagesOf = [&](const std::string& list, const std::vector<std::string>& all) {
        std::vector<std::pair<std::string, std::vector<std::string>>> pages;
        std::vector<std::string> meeting; // in the order of what lies in the way: a title of the last tab may come first in the file
        for (const Shown& x : shown)
            if (x.list == list && !saysEmpty(x.flag) && std::any_of(shown.begin(), shown.end(), [&](const Shown& y) {
                    return y.flag != x.flag && y.list == list && y.row == x.row && y.below == x.below && !saysEmpty(y.flag) && meet(*x.box, *y.box) != Meet::No;
                }))
                once(meeting, x.flag);
        for (const std::string& f : meeting) {
            std::vector<std::string> on = pageOf(list, all, f);
            std::sort(on.begin(), on.end());
            if (std::none_of(pages.begin(), pages.end(), [&](const auto& p) { return p.second == on; })) pages.emplace_back(f, std::move(on));
        }
        return pages;
    };

    MadeUp out;
    Values base; // the same on every page
    for (const std::string& f : flags)
        if (saysEmpty(f)) base[f] = "false";
    for (const std::string& list : lists) { // each row shows another one of what never shows together
        const std::vector<std::string>& all = rowFlags[list];
        const auto pages = pagesOf(list, all);
        for (int r = 0; r < kRows; ++r)
            for (const std::string& f : all) {
                bool on = !ofOneRow(f) || r == 0;
                if (!pages.empty()) {
                    const std::vector<std::string>& page = pages[static_cast<size_t>(r) % pages.size()].second;
                    on = on && std::find(page.begin(), page.end(), f) != page.end();
                }
                if (on) continue;
                std::vector<std::string> keys{list}; // a list in the rows of another one: the same in each of those
                for (size_t open; (open = keys.front().find("[]")) != std::string::npos;) {
                    std::vector<std::string> each;
                    for (const std::string& k : keys)
                        for (int outer = 0; outer < kRows; ++outer) each.push_back(k.substr(0, open + 1) + std::to_string(outer) + k.substr(open + 1));
                    keys = std::move(each);
                }
                for (const std::string& k : keys) base[k + "[" + std::to_string(r) + "]." + f] = "false";
            }
    }
    for (const auto& [name, on] : pagesOf({}, flags)) {
        Values v = base;
        for (const std::string& f : flags)
            if (std::find(on.begin(), on.end(), f) == on.end()) v[f] = "false";
        out.pages.push_back(kPageMark + name);
        out.values.push_back(std::move(v));
    }
    if (out.pages.empty() && !base.empty()) { // one page, but not everything at once
        out.pages.push_back(std::string(1, kPageMark) + "page");
        out.values.push_back(std::move(base));
    }
    return out;
}

} // namespace mkui::tool
