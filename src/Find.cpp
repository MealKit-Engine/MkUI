#include "mkui/Find.h"

#include <algorithm>

namespace mkui {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

bool inWord(char c) { // letters of other scripts too
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'z');
}

// "fill" in "fill #FFF", "on hover fill #FFF", "when hp < 3 fill #FFF"
bool hasProperty(const std::string& line, const std::string& property) {
    std::vector<std::string> words;
    for (size_t i = 0; i < line.size();) {
        size_t j = line.find(' ', i);
        if (j == std::string::npos) j = line.size();
        if (j > i) words.push_back(line.substr(i, j - i));
        i = j + 1;
    }
    if (words.empty() || words[0][0] == '#') return false;
    if (words[0] == property) return true;
    const bool prefixed = words[0] == "on" || words[0] == "when" || words[0] == "at" || words[0] == "set";
    return prefixed && std::find(words.begin() + 1, words.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(words.size(), 6)), property) !=
                           words.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(words.size(), 6));
}

} // namespace

std::vector<FindHit> findText(const std::string& text, const FindOptions& options) {
    std::vector<FindHit> out;
    const std::string& what = options.text;
    if (what.empty()) return out;
    u32 line = 0;
    for (size_t begin = 0; begin < text.size();) {
        const size_t end = std::min(text.find('\n', begin), text.size());
        ++line;
        size_t a = begin, b = end;
        while (a < b && (text[a] == ' ' || text[a] == '\t')) ++a;
        while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r')) --b;
        if (options.property.empty() || hasProperty(text.substr(a, b - a), options.property))
            for (size_t i = a; i + what.size() <= b;) {
                bool same = true;
                for (size_t k = 0; same && k < what.size(); ++k)
                    same = options.matchCase ? text[i + k] == what[k] : lower(text[i + k]) == lower(what[k]);
                if (same && options.wholeWord)
                    same = !(i > a && inWord(text[i - 1]) && inWord(what.front())) && !(i + what.size() < b && inWord(text[i + what.size()]) && inWord(what.back()));
                if (!same) {
                    ++i;
                    continue;
                }
                out.push_back({line, i, what.size(), text.substr(a, b - a), i - a});
                i += what.size();
            }
        begin = end + 1;
    }
    return out;
}

std::string replaceText(const std::string& text, const FindOptions& options, const std::string& with, const std::vector<bool>& picked, u32* done) {
    std::string out;
    size_t from = 0;
    u32 count = 0;
    const std::vector<FindHit> hits = findText(text, options);
    for (size_t i = 0; i < hits.size(); ++i) {
        if (!picked.empty() && (i >= picked.size() || !picked[i])) continue;
        out.append(text, from, hits[i].at - from);
        out += with;
        from = hits[i].at + hits[i].length;
        ++count;
    }
    out.append(text, from, std::string::npos);
    if (done) *done = count;
    return out;
}

} // namespace mkui
