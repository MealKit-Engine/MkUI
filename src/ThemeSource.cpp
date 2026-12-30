#include "mkui/ThemeSource.h"

#include <sstream>
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace mkui {
namespace {

struct Word {
    std::string text;
    size_t at = 0; // in the whole text
};

struct Line {
    size_t begin = 0, end = 0; // without the line break
    std::vector<Word> words;   // none for a comment or a blank line
};

std::vector<Line> linesOf(const std::string& text) {
    std::vector<Line> out;
    for (size_t pos = 0; pos < text.size();) {
        Line l;
        l.begin = pos;
        l.end = std::min(text.find('\n', pos), text.size());
        pos = l.end + 1;
        if (l.end > l.begin && text[l.end - 1] == '\r') --l.end;
        for (size_t i = l.begin; i < l.end;) {
            while (i < l.end && (text[i] == ' ' || text[i] == '\t')) ++i;
            size_t j = i;
            while (j < l.end && text[j] != ' ' && text[j] != '\t') ++j;
            if (j > i) l.words.push_back({text.substr(i, j - i), i});
            i = j;
            if (l.words.size() == 1 && l.words[0].text[0] == '#') {
                l.words.clear();
                break;
            }
        }
        out.push_back(std::move(l));
    }
    return out;
}

bool isWord(const Line& l, size_t i, const char* text) { return i < l.words.size() && l.words[i].text == text; }

// The words from i to the end of the line, as written
std::string restOf(const std::string& text, const Line& l, size_t i) {
    if (i >= l.words.size()) return {};
    size_t end = l.end;
    while (end > l.words[i].at && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
    return text.substr(l.words[i].at, end - l.words[i].at);
}

const char* lineBreak(const std::string& text) { return text.find("\r\n") == std::string::npos ? "\n" : "\r\n"; }

// The "end" of the block that opens at line index i; lines.size() when it is missing
size_t blockEnd(const std::vector<Line>& lines, size_t i) {
    for (++i; i < lines.size() && !isWord(lines[i], 0, "end");) ++i;
    return i;
}

bool kindOf(const Line& l, ThemeKind& out) {
    for (size_t k = 0; k < std::size(kThemeKindNames); ++k)
        if (isWord(l, 0, kThemeKindNames[k])) {
            out = static_cast<ThemeKind>(k);
            return true;
        }
    return false;
}

struct Refs {
    std::vector<ThemeRef> out;
    std::vector<std::string> ownStyles; // of a screen's file

    void add(const Word& w, ThemeKind kind, u32 line, bool any = false, size_t cut = 0) {
        if (w.text.size() < 2 + cut || w.text[0] != '$') return;
        out.push_back({kind, any, w.text.substr(1, w.text.size() - 1 - cut), line, w.at + 1});
    }
    void styles(const Line& l, size_t from, u32 line) {
        for (size_t i = from; i < l.words.size(); ++i)
            if (std::find(ownStyles.begin(), ownStyles.end(), l.words[i].text) == ownStyles.end())
                out.push_back({ThemeKind::Style, false, l.words[i].text, line, l.words[i].at});
    }
    // The arguments of a property whose first one is word i; the kinds follow applyProperty in Document.cpp
    void arguments(const Line& l, const std::string& key, size_t i, u32 line) {
        for (const char* text : {"content", "key", "placeholder", "button", "tooltip", "typeKey", "shape"})
            if (key == text) return; // "$5" in a text is no token
        const size_t count = l.words.size() - std::min(i, l.words.size());
        if (count == 1 && (key == "shadow" || key == "font" || key == "src"))
            return add(l.words[i], key == "shadow" ? ThemeKind::Shadow : key == "font" ? ThemeKind::Font : ThemeKind::Image, line);
        const bool fill = key == "fill" || key == "textFill";
        const size_t numbers = !fill ? 0 : isWord(l, i, "linear") || isWord(l, i, "radial") ? 5 : isWord(l, i, "conic") ? 4 : 0; // words before the colors
        for (size_t n = 0; n < count; ++n) {
            const Word& w = l.words[i + n];
            bool color = key == "color" || key == "tint" || (fill && n >= numbers) || ((key == "stroke" || key == "glow") && n == 1) || key == "modal" ||
                         ((key == "shadow" || key == "innerShadow") && n == 4) || (key == "outline" && n == 1);
            if (key == "span") color = n > 0 && (l.words[i + n - 1].text == "color" || l.words[i + n - 1].text == "background");
            size_t cut = 0; // grid tracks: "$wide" and "$partfr"
            if (key == "rows" || key == "columns") {
                if (w.text.size() > 3 && w.text.compare(w.text.size() - 2, 2, "fr") == 0) cut = 2;
                else if (w.text.back() == '%') cut = 1;
            }
            add(w, color ? ThemeKind::Color : ThemeKind::Number, line, false, cut);
        }
    }
    // A line of a node or a style, from word i on
    void property(const Line& l, size_t i, u32 line) {
        if (i >= l.words.size()) return;
        const std::string& key = l.words[i].text;
        if (key == "style") styles(l, i + 1, line);
        else if (key == "on" || key == "set") property(l, i + 2, line);
        else if (key == "at") property(l, i + (isWord(l, i + 1, "portrait") || isWord(l, i + 1, "landscape") || isWord(l, i + 1, "ultrawide") ? 2 : isWord(l, i + 1, "device") ? 3 : 4), line);
        else if (key == "when") {
            const bool compares = i + 2 < l.words.size() && l.words[i + 2].text.find_first_of("=<>") != std::string::npos;
            property(l, i + (compares ? 4 : 2), line);
        } else if (key == "with") {
            for (size_t w = i + 2; w < l.words.size(); ++w) add(l.words[w], ThemeKind::Color, line, true);
        } else arguments(l, key, i + 1, line);
    }
};

} // namespace

std::vector<ThemeEntry> themeEntries(const std::string& text) {
    const std::vector<Line> lines = linesOf(text);
    std::vector<ThemeEntry> out;
    for (size_t i = 0; i < lines.size(); ++i) {
        const Line& l = lines[i];
        if (isWord(l, 0, "animate")) {
            i = blockEnd(lines, i);
            continue;
        }
        ThemeEntry e;
        if (!kindOf(l, e.kind)) continue;
        e.line = static_cast<u32>(i + 1);
        if (l.words.size() > 1) e.name = l.words[1].text;
        if (e.kind == ThemeKind::Style) {
            const size_t end = blockEnd(lines, i);
            for (size_t b = i + 1; b < end; ++b) {
                size_t from = lines[b].begin;
                while (from < lines[b].end && (text[from] == ' ' || text[from] == '\t')) ++from;
                e.body.push_back(text.substr(from, lines[b].end - from));
            }
            i = end;
            if (end >= lines.size()) continue; // never closed: the reader says so
        } else e.value = restOf(text, l, 2);
        if (!e.name.empty()) out.push_back(std::move(e));
    }
    return out;
}

bool validThemeName(const std::string& name) {
    if (name.empty() || name.size() > 48) return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    });
}

bool themeNameTaken(const std::vector<ThemeEntry>& entries, ThemeKind kind, const std::string& name) {
    return std::any_of(entries.begin(), entries.end(),
                       [&](const ThemeEntry& e) { return e.name == name && (e.kind == ThemeKind::Style) == (kind == ThemeKind::Style); });
}

bool setThemeValue(std::string& text, u32 line, const std::string& value) {
    const std::vector<Line> lines = linesOf(text);
    ThemeKind kind;
    if (line == 0 || line > lines.size() || value.empty()) return false;
    const Line& l = lines[line - 1];
    if (!kindOf(l, kind) || kind == ThemeKind::Style || l.words.size() < 2) return false;
    const size_t from = l.words[1].at + l.words[1].text.size();
    text.replace(from, l.end - from, " " + value);
    return true;
}

bool setThemeBody(std::string& text, u32 line, const std::vector<std::string>& body) {
    const std::vector<Line> lines = linesOf(text);
    if (line == 0 || line > lines.size() || !isWord(lines[line - 1], 0, "style")) return false;
    const size_t end = blockEnd(lines, line - 1);
    if (end >= lines.size()) return false;
    std::string out;
    for (const std::string& b : body) out += (b.empty() ? "" : "  " + b) + lineBreak(text);
    const size_t from = lines[line].begin; // the line after the head: the first one of the body, or "end"
    text.replace(from, lines[end].begin - from, out);
    return true;
}

u32 addThemeEntry(std::string& text, ThemeKind kind, const std::string& name, const std::string& value, const std::vector<std::string>& body) {
    const char* br = lineBreak(text);
    if (!text.empty() && text.back() != '\n') text += br;
    const std::vector<Line> lines = linesOf(text);
    size_t after = lines.size(); // the new entry goes in front of this line
    bool found = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        ThemeKind k;
        const bool block = isWord(lines[i], 0, "animate") || isWord(lines[i], 0, "style");
        const bool same = kindOf(lines[i], k) && k == kind;
        if (block) i = blockEnd(lines, i);
        if (same && i < lines.size()) after = i + 1, found = true;
    }
    std::string out = std::string(kThemeKindNames[static_cast<size_t>(kind)]) + " " + name;
    u32 line = static_cast<u32>(after + 1);
    if (kind == ThemeKind::Style) {
        out += br;
        for (const std::string& b : body) out += "  " + b + br;
        out += std::string("end") + br;
    } else out += " " + value + br;
    if (!found && !lines.empty() && !lines.back().words.empty()) out.insert(0, br), ++line; // the first of its kind: a blank line before it
    text.insert(after < lines.size() ? lines[after].begin : text.size(), out);
    return line;
}

bool removeThemeEntry(std::string& text, u32 line) {
    const std::vector<Line> lines = linesOf(text);
    ThemeKind kind;
    if (line == 0 || line > lines.size() || !kindOf(lines[line - 1], kind)) return false;
    const size_t last = kind == ThemeKind::Style ? blockEnd(lines, line - 1) : line - 1;
    if (last >= lines.size()) return false;
    const size_t from = lines[line - 1].begin, to = last + 1 < lines.size() ? lines[last + 1].begin : text.size();
    text.erase(from, to - from);
    return true;
}

std::vector<ThemeRef> themeRefs(const std::string& text, bool theme) {
    const std::vector<Line> lines = linesOf(text);
    Refs refs;
    const auto isBlock = [&](size_t i) { return isWord(lines[i], 0, "style") || isWord(lines[i], 0, "animate"); };
    if (!theme) // the file's own styles stand above its board
        for (size_t i = 0; i < lines.size() && !isWord(lines[i], 0, "board"); ++i)
            if (isBlock(i)) {
                if (isWord(lines[i], 0, "style") && lines[i].words.size() == 2) refs.ownStyles.push_back(lines[i].words[1].text);
                i = blockEnd(lines, i);
            }
    bool board = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const Line& l = lines[i];
        const u32 number = static_cast<u32>(i + 1);
        if (l.words.empty()) continue;
        if (!board && isBlock(i)) {
            const size_t end = blockEnd(lines, i);
            for (size_t b = i + 1; b < end; ++b) {
                if (isWord(l, 0, "animate") && isWord(lines[b], 0, "key")) { // "key <seconds> <property> <value>"
                    const std::string property = lines[b].words.size() > 2 ? lines[b].words[2].text : std::string();
                    if (lines[b].words.size() > 1) refs.add(lines[b].words[1], ThemeKind::Number, static_cast<u32>(b + 1));
                    if (lines[b].words.size() > 3)
                        refs.add(lines[b].words[3], property == "fill" || property == "color" || property == "tint" ? ThemeKind::Color : ThemeKind::Number, static_cast<u32>(b + 1));
                } else refs.property(lines[b], 0, static_cast<u32>(b + 1));
            }
            i = end;
            continue;
        }
        const std::string& first = l.words[0].text;
        if (theme) { // "paint <name> <fill arguments>", "shadow <name> <shadow arguments>"; the other lines hold plain values
            if (first == "paint" || first == "shadow") refs.arguments(l, first == "paint" ? "fill" : first, 2, number);
            else if (first == "variant" && l.words.size() > 4 && (l.words[2].text == "paint" || l.words[2].text == "shadow"))
                refs.arguments(l, l.words[2].text == "paint" ? "fill" : "shadow", 4, number);
            continue;
        }
        if (first == "param") {
            for (size_t w = 2; w < l.words.size(); ++w) refs.add(l.words[w], ThemeKind::Color, number, true);
        } else if (first == "board") {
            board = true;
            refs.arguments(l, first, 2, number);
        } else if (first != "frame" && first != "text" && first != "image" && first != "use") refs.property(l, 0, number);
    }
    return std::move(refs.out);
}

bool refersTo(const ThemeRef& ref, ThemeKind kind, const std::string& name) {
    if (ref.name != name) return false;
    if (ref.any) return kind != ThemeKind::Style;
    return ref.kind == kind || (ref.kind == ThemeKind::Color && kind == ThemeKind::Paint);
}

u32 renameThemeName(std::string& text, bool theme, ThemeKind kind, const std::string& name, const std::string& newName) {
    std::vector<size_t> places;
    for (const ThemeRef& r : themeRefs(text, theme))
        if (refersTo(r, kind, name)) places.push_back(r.at);
    if (theme) {
        const std::vector<Line> lines = linesOf(text);
        for (const ThemeEntry& e : themeEntries(text))
            if (e.kind == kind && e.name == name) places.push_back(lines[e.line - 1].words[1].at);
        for (const Line& l : lines) // "variant <variant> <kind> <name> ..."
            if (isWord(l, 0, "variant") && isWord(l, 2, kThemeKindNames[static_cast<size_t>(kind)]) && isWord(l, 3, name.c_str())) places.push_back(l.words[3].at);
    }
    std::sort(places.begin(), places.end());
    for (size_t i = places.size(); i-- > 0;) text.replace(places[i], name.size(), newName);
    return static_cast<u32>(places.size());
}

namespace {

// The lines outside of blocks: f(line) until it gives true
template <class F>
void topLines(const std::vector<Line>& lines, F&& f) {
    for (size_t i = 0; i < lines.size(); ++i) {
        ThemeKind kind;
        const bool block = isWord(lines[i], 0, "animate") || (kindOf(lines[i], kind) && kind == ThemeKind::Style);
        if (f(lines[i])) return;
        if (block) i = blockEnd(lines, i);
    }
}
std::vector<std::string> keyWords(const std::string& key) {
    std::vector<std::string> out;
    std::istringstream in(key);
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}
bool startsWith(const Line& l, const std::vector<std::string>& key) {
    for (size_t i = 0; i < key.size(); ++i)
        if (!isWord(l, i, key[i].c_str())) return false;
    return !key.empty();
}

} // namespace

bool themeLine(const std::string& text, const std::string& key, std::string& value) {
    const std::vector<std::string> k = keyWords(key);
    bool found = false;
    topLines(linesOf(text), [&](const Line& l) {
        if (startsWith(l, k)) value = restOf(text, l, k.size()), found = true; // the last one counts
        return false;
    });
    return found;
}

void setThemeLine(std::string& text, const std::string& key, const std::string& value) {
    const std::vector<std::string> k = keyWords(key);
    if (k.empty()) return;
    const std::vector<Line> lines = linesOf(text);
    std::vector<std::pair<size_t, size_t>> same;
    size_t after = std::string::npos;
    topLines(lines, [&](const Line& l) {
        if (startsWith(l, k)) same.push_back({l.begin, l.end});
        if (isWord(l, 0, k[0].c_str())) after = l.end;
        return false;
    });
    const std::string line = key + " " + value;
    if (!same.empty()) {
        for (size_t i = same.size(); i-- > 0;) {
            if (i == 0 && !value.empty()) text.replace(same[0].first, same[0].second - same[0].first, line);
            else {
                size_t end = same[i].second; // with its line break
                if (end < text.size() && text[end] == '\r') ++end;
                if (end < text.size() && text[end] == '\n') ++end;
                text.erase(same[i].first, end - same[i].first);
            }
        }
    } else if (!value.empty()) {
        const std::string br = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        if (after != std::string::npos) text.insert(after, br + line);
        else text += (text.empty() || text.back() == '\n' ? "" : br) + line + br;
    }
}

} // namespace mkui
