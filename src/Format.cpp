#include "mkui/Format.h"

#include "mkcontract/Text.h"

#include <array>
#include <string_view>

namespace mkui {
namespace {

// One per version that isn't read any more, oldest first: {1, fromFormat1}, {2, fromFormat2} ... None yet
constexpr std::array<FormatStep, 0> kSteps{};

struct Header {
    size_t begin = 0, end = 0; // the "@format" line without its line end, or where one goes
    bool found = false;
    u32 version = 1; // 0: another kind
};

// The line stands after the comments a file begins with
Header headerOf(const std::string& text) {
    Header h;
    size_t pos = text.rfind("\xEF\xBB\xBF", 0) == 0 ? 3 : 0;
    h.begin = h.end = pos;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        const size_t next = end == std::string::npos ? text.size() : end + 1;
        if (end == std::string::npos) end = text.size();
        if (end > pos && text[end - 1] == '\r') --end;
        std::string_view line(text.data() + pos, end - pos);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        if (!line.empty() && line.front() != '#') {
            mkcontract::FormatLine f;
            if (mkcontract::parseFormatLine(line, f) == mkcontract::FormatParse::Ok) {
                h.found = true;
                h.begin = pos, h.end = end;
                h.version = f.kind == "ui" ? f.version : 0;
            }
            return h;
        }
        if (!line.empty()) h.begin = h.end = next; // a new line would go below the comments
        pos = next;
    }
    return h;
}

FormatRead runSteps(std::string& text, const FormatStep* steps, size_t count, u32 to) {
    const u32 from = headerOf(text).version;
    if (from == 0) return FormatRead::NotUi;
    if (from == to) return FormatRead::Current;
    if (from > to) return FormatRead::Newer;
    std::string out = text;
    for (u32 version = from; version < to; ++version) {
        const FormatStep* step = nullptr;
        for (size_t i = 0; i < count; ++i)
            if (steps[i].from == version) step = &steps[i];
        if (!step) return FormatRead::NoWay;
        step->change(out);
    }
    text = std::move(out);
    return FormatRead::Upgraded;
}

} // namespace

u32 uiFormatOf(const std::string& text) { return headerOf(text).version; }

std::string uiFormatLine() { return mkcontract::formatLine("ui", kUiFormat); }

FormatRead upgradeUi(std::string& text, const FormatStep* steps, size_t count, u32 to) {
    const FormatRead read = runSteps(text, steps, count, to);
    if (read != FormatRead::Upgraded) return read;
    const Header h = headerOf(text);
    std::string line = mkcontract::formatLine("ui", to);
    if (!h.found) {
        const std::string lineEnd = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        if (h.begin > 0 && h.begin == text.size() && text.back() != '\n') line.insert(0, lineEnd); // only a comment without a line end
        line += lineEnd;
    }
    text.replace(h.begin, h.end - h.begin, line);
    return read;
}

FormatRead upgradeUi(std::string& text) { return upgradeUi(text, kSteps.data(), kSteps.size(), kUiFormat); }

FormatRead readAsCurrent(std::string& text) { return runSteps(text, kSteps.data(), kSteps.size(), kUiFormat); }

} // namespace mkui
