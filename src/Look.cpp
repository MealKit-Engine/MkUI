#include "mkui/Look.h"

#include "mkui/Document.h"

#include <algorithm>
#include <iterator>
#include <sstream>

namespace mkui {
namespace {

constexpr const char* kShared[] = {"opacity", "blend", "blur", "shadow", "glow", "effect", "transition"};
constexpr const char* kBox[] = {"fill", "stroke", "strokeAlign", "strokeCap", "strokeJoin", "dash", "radius", "innerShadow", "backdropBlur", "tint", "brightness"};
constexpr const char* kLetters[] = {"color", "font", "fontSize", "letterSpacing", "lineHeight", "outline", "underline", "strike", "textFill", "textAlign", "verticalAlign"};

std::vector<std::string> split(const std::string& s) {
    std::istringstream in(s);
    return {std::istream_iterator<std::string>(in), {}};
}

template <size_t N>
bool any(const char* const (&list)[N], const std::string& word) {
    return std::any_of(std::begin(list), std::end(list), [&](const char* k) { return word == k; });
}

// "fill" of "on hover fill #FFF"; empty for a comment and lines that hang on the game ("when")
std::string property(const std::string& line) {
    const std::vector<std::string> w = split(line);
    if (w.empty() || w[0][0] == '#') return {};
    if (w[0] == "on") return w.size() > 2 ? w[2] : std::string();
    return w[0];
}

} // namespace

bool isLookLine(const std::string& line) {
    const std::string p = property(line);
    return any(kShared, p) || any(kBox, p) || any(kLetters, p);
}

u32 pasteLook(Source& source, const std::vector<SourcePath>& paths, const SourceNode& from, const std::vector<SourceItem>& blocks, const Document& doc,
              const Theme* theme) {
    std::vector<Style> brought; // the styles in blocks
    for (size_t i = 0; i < blocks.size(); ++i) {
        const std::vector<std::string> head = split(blocks[i].line);
        if (head.size() != 2 || (head[0] != "style" && head[0] != "animate")) continue;
        Style s;
        s.name = head[1];
        while (++i < blocks.size() && split(blocks[i].line) != std::vector<std::string>{"end"}) s.lines.push_back(blocks[i].line);
        if (head[0] == "style") brought.push_back(std::move(s));
    }
    // A style that only says how things are laid out isn't look: it stays, and doesn't come along
    const auto looks = [&](const std::string& name) {
        const auto has = [&](const std::vector<Style>& styles) {
            std::vector<std::string> open = {name}; // and what it builds on
            for (size_t i = 0; i < open.size() && i < 64; ++i)
                for (const Style& s : styles)
                    if (s.name == open[i])
                        for (const std::string& l : s.lines) {
                            if (isLookLine(l)) return true;
                            const std::vector<std::string> w = split(l);
                            if (!w.empty() && w[0] == "style") open.insert(open.end(), w.begin() + 1, w.end());
                        }
            return false;
        };
        return has(brought) || has(doc.styles) || (theme && has(theme->styles));
    };
    const auto styles = [&](const std::string& line, bool look) {
        std::vector<std::string> out;
        const std::vector<std::string> w = split(line);
        for (size_t i = 1; i < w.size(); ++i)
            if (looks(w[i]) == look) out.push_back(w[i]);
        return out;
    };

    u32 changed = 0;
    bool tookStyles = false;
    for (const SourcePath& path : paths) {
        SourceNode* to = findNode(source, path);
        if (!to || to->kind == "use") continue; // a use line only takes lines about its place and "set"
        const bool same = (to->kind == "text") == (from.kind == "text");
        const auto goes = [&](const std::string& line) {
            const std::string p = property(line);
            return any(kShared, p) || (same && (any(kBox, p) || any(kLetters, p)));
        };
        std::vector<std::string> names, lines;
        for (const SourceItem& item : to->items)
            if (same && item.child < 0 && property(item.line) == "style" && split(item.line)[0] == "style") {
                const std::vector<std::string> keep = styles(item.line, false);
                names.insert(names.end(), keep.begin(), keep.end());
            }
        for (const SourceItem& item : from.items) {
            if (item.child >= 0 || item.line.empty()) continue;
            if (goes(item.line)) lines.push_back(item.line);
            else if (same && split(item.line)[0] == "style") {
                const std::vector<std::string> take = styles(item.line, true);
                names.insert(names.end(), take.begin(), take.end());
                tookStyles |= !take.empty();
            }
        }
        const std::string before = writeNodeText(*to);
        size_t at = to->items.size(); // where the old look began, else after the last line of its own
        for (size_t i = 0; i < to->items.size();) {
            const std::string& l = to->items[i].line;
            const bool old = to->items[i].child < 0 && !l.empty() && (goes(l) || (same && split(l)[0] == "style"));
            if (!old) {
                ++i;
                continue;
            }
            at = std::min(at, i);
            to->items.erase(to->items.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (at >= to->items.size()) {
            at = 0;
            for (size_t i = 0; i < to->items.size(); ++i)
                if (to->items[i].child < 0 && !to->items[i].line.empty()) at = i + 1;
        }
        if (!names.empty()) {
            std::string line = "style";
            for (size_t i = 0; i < names.size(); ++i)
                if (std::find(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(i), names[i]) == names.begin() + static_cast<std::ptrdiff_t>(i)) line += " " + names[i];
            lines.insert(lines.begin(), line);
        }
        for (std::string& l : lines) to->items.insert(to->items.begin() + static_cast<std::ptrdiff_t>(at++), SourceItem{std::move(l), -1});
        changed += writeNodeText(*to) != before ? 1 : 0;
    }
    if (tookStyles && changed) addBlocks(source, blocks, theme);
    return changed;
}

} // namespace mkui
