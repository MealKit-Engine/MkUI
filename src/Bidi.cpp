#include "mkui/Bidi.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace mkui {
namespace {

enum class Kind : u8 { L, R, AL, EN, ES, ET, AN, CS, NSM, WS, ON };

Kind kindOf(u32 c) {
    if (c < 0x80) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return Kind::L;
        if (c >= '0' && c <= '9') return Kind::EN;
        if (c == '+' || c == '-') return Kind::ES;
        if (c == '#' || c == '$' || c == '%') return Kind::ET;
        if (c == ',' || c == '.' || c == '/' || c == ':') return Kind::CS;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') return Kind::WS;
        return Kind::ON;
    }
    if (isArabicMark(c) || (c >= 0x300 && c <= 0x36F) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0x200D) return Kind::NSM;
    if ((c >= 0x660 && c <= 0x669) || c == 0x66B || c == 0x66C) return Kind::AN;
    if (c >= 0x6F0 && c <= 0x6F9) return Kind::EN;
    if (c == 0x60C) return Kind::CS;
    if (c == 0x66A) return Kind::ET;
    if ((c >= 0x600 && c <= 0x7BF) || (c >= 0x8A0 && c <= 0x8FF) || (c >= 0xFB50 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFC)) return Kind::AL;
    if ((c >= 0x590 && c <= 0x5FF) || (c >= 0x7C0 && c <= 0x89F) || (c >= 0xFB1D && c <= 0xFB4F) || c == 0x200F) return Kind::R;
    if (c == 0xA0) return Kind::CS;
    if (c == 0xA2 || c == 0xA3 || c == 0xA4 || c == 0xA5 || c == 0xB0 || c == 0xB1 || (c >= 0x2030 && c <= 0x2034) || (c >= 0x20A0 && c <= 0x20CF)) return Kind::ET;
    if (c == 0x2212) return Kind::ES;
    if ((c >= 0x2000 && c <= 0x200A) || c == 0x3000 || c == 0x2028 || c == 0x202F || c == 0x205F) return Kind::WS;
    if ((c >= 0xA1 && c <= 0xBF && c != 0xAA && c != 0xB5 && c != 0xBA) || c == 0xD7 || c == 0xF7 || (c >= 0x2010 && c <= 0x2BFF) || (c >= 0x3001 && c <= 0x3020 && c != 0x3005 && c != 0x3007) ||
        (c >= 0x1F000 && c <= 0x1FAFF) || c == 0xFFFC || c >= 0x80000000u)
        return Kind::ON;
    return Kind::L;
}

} // namespace

bool isRightToLeft(u32 cp) {
    const Kind k = cp < 0x590 ? Kind::L : kindOf(cp);
    return k == Kind::R || k == Kind::AL || k == Kind::AN;
}

bool isArabicMark(u32 c) {
    return (c >= 0x64B && c <= 0x65F) || c == 0x670 || (c >= 0x610 && c <= 0x61A) || (c >= 0x6D6 && c <= 0x6DC) || (c >= 0x6DF && c <= 0x6E4) || c == 0x6E7 || c == 0x6E8 ||
           (c >= 0x6EA && c <= 0x6ED) || (c >= 0x591 && c <= 0x5BD) || c == 0x5BF || c == 0x5C1 || c == 0x5C2 || c == 0x5C4 || c == 0x5C5 || c == 0x5C7;
}

u8 bidiLevels(const u32* text, size_t count, TextDirection direction, u8* levels) {
    thread_local std::vector<Kind> kinds;
    kinds.resize(count);
    u8 base = direction == TextDirection::RightToLeft ? 1 : 0;
    bool found = direction != TextDirection::Auto;
    for (size_t i = 0; i < count; ++i) {
        kinds[i] = kindOf(text[i]);
        if (found || (kinds[i] != Kind::L && kinds[i] != Kind::R && kinds[i] != Kind::AL)) continue;
        base = kinds[i] == Kind::L ? 0 : 1;
        found = true;
    }
    const Kind edge = base ? Kind::R : Kind::L;
    // W1-W3: marks take the kind of their letter; digits after Arabic letters are Arabic digits
    Kind before = edge, strong = edge;
    for (size_t i = 0; i < count; ++i) {
        Kind& k = kinds[i];
        if (k == Kind::NSM) k = before;
        before = k;
        if (k == Kind::L || k == Kind::R || k == Kind::AL) strong = k;
        else if (k == Kind::EN && strong == Kind::AL) k = Kind::AN;
    }
    for (size_t i = 0; i < count; ++i)
        if (kinds[i] == Kind::AL) kinds[i] = Kind::R;
    // W4: one separator between two numbers of a kind
    for (size_t i = 1; i + 1 < count; ++i) {
        const Kind a = kinds[i - 1], b = kinds[i + 1];
        if (a != b) continue;
        if ((kinds[i] == Kind::ES && a == Kind::EN) || (kinds[i] == Kind::CS && (a == Kind::EN || a == Kind::AN))) kinds[i] = a;
    }
    // W5-W6: signs beside a number belong to it, others are neutral
    for (size_t i = 0; i < count;) {
        if (kinds[i] != Kind::ET) {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < count && kinds[end] == Kind::ET) ++end;
        const bool ofNumber = (i > 0 && kinds[i - 1] == Kind::EN) || (end < count && kinds[end] == Kind::EN);
        for (; i < end; ++i) kinds[i] = ofNumber ? Kind::EN : Kind::ON;
    }
    // W7: digits in left-to-right text are part of it
    strong = edge;
    for (size_t i = 0; i < count; ++i) {
        Kind& k = kinds[i];
        if (k == Kind::ES || k == Kind::CS || k == Kind::WS) k = Kind::ON;
        if (k == Kind::L || k == Kind::R) strong = k;
        else if (k == Kind::EN && strong == Kind::L) k = Kind::L;
    }
    // N1-N2: neutrals between two of one direction go along, others with the paragraph
    for (size_t i = 0; i < count;) {
        if (kinds[i] != Kind::ON) {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < count && kinds[end] == Kind::ON) ++end;
        const auto side = [](Kind k) { return k == Kind::L ? Kind::L : Kind::R; }; // numbers count as right-to-left here
        const Kind a = i > 0 ? side(kinds[i - 1]) : edge, b = end < count ? side(kinds[end]) : edge;
        for (; i < end; ++i) kinds[i] = a == b ? a : edge;
    }
    for (size_t i = 0; i < count; ++i) {
        const Kind k = kinds[i];
        levels[i] = base ? (k == Kind::R ? 1 : 2) : (k == Kind::L ? 0 : k == Kind::R ? 1 : 2);
    }
    return base;
}

void bidiOrder(const u8* levels, size_t count, u32 first, u32* order) {
    u8 high = 0, low = 255;
    for (size_t i = 0; i < count; ++i) {
        order[i] = first + static_cast<u32>(i);
        high = std::max(high, levels[i]);
        if (levels[i] & 1) low = std::min(low, levels[i]);
    }
    for (u8 level = high; level >= low && level > 0; --level) {
        for (size_t i = 0; i < count;) {
            if (levels[i] < level) {
                ++i;
                continue;
            }
            size_t end = i;
            while (end < count && levels[end] >= level) ++end;
            std::reverse(order + i, order + end);
            i = end;
        }
    }
}

u32 mirrored(u32 cp) {
    static constexpr std::pair<u32, u32> kPairs[] = {{'(', ')'}, {'<', '>'}, {'[', ']'}, {'{', '}'}, {0xAB, 0xBB}, {0x2039, 0x203A}, {0x2264, 0x2265}, {0x3008, 0x3009},
                                                     {0x300A, 0x300B}, {0x300C, 0x300D}, {0x300E, 0x300F}, {0x3010, 0x3011}, {0xFF08, 0xFF09}};
    for (const auto& [a, b] : kPairs) {
        if (cp == a) return b;
        if (cp == b) return a;
    }
    return cp;
}

namespace {

struct Letter {
    u16 cp, form; // its forms from here on: alone, at the end, and with four at the start and in the middle
    u8 forms;
};
constexpr Letter kLetters[] = {
    {0x621, 0xFE80, 1}, {0x622, 0xFE81, 2}, {0x623, 0xFE83, 2}, {0x624, 0xFE85, 2}, {0x625, 0xFE87, 2}, {0x626, 0xFE89, 4}, {0x627, 0xFE8D, 2}, {0x628, 0xFE8F, 4},
    {0x629, 0xFE93, 2}, {0x62A, 0xFE95, 4}, {0x62B, 0xFE99, 4}, {0x62C, 0xFE9D, 4}, {0x62D, 0xFEA1, 4}, {0x62E, 0xFEA5, 4}, {0x62F, 0xFEA9, 2}, {0x630, 0xFEAB, 2},
    {0x631, 0xFEAD, 2}, {0x632, 0xFEAF, 2}, {0x633, 0xFEB1, 4}, {0x634, 0xFEB5, 4}, {0x635, 0xFEB9, 4}, {0x636, 0xFEBD, 4}, {0x637, 0xFEC1, 4}, {0x638, 0xFEC5, 4},
    {0x639, 0xFEC9, 4}, {0x63A, 0xFECD, 4}, {0x641, 0xFED1, 4}, {0x642, 0xFED5, 4}, {0x643, 0xFED9, 4}, {0x644, 0xFEDD, 4}, {0x645, 0xFEE1, 4}, {0x646, 0xFEE5, 4},
    {0x647, 0xFEE9, 4}, {0x648, 0xFEED, 2}, {0x649, 0xFEEF, 2}, {0x64A, 0xFEF1, 4}, {0x67E, 0xFB56, 4}, {0x686, 0xFB7A, 4}, {0x698, 0xFB8A, 2}, {0x6A9, 0xFB8E, 4},
    {0x6AF, 0xFB92, 4}, {0x6CC, 0xFBFC, 4}};
constexpr u32 kTatweel = 0x640;

const Letter* letterOf(u32 cp) {
    if (cp < 0x621 || cp > 0x6CC) return nullptr;
    const Letter* const end = std::end(kLetters);
    const Letter* const at = std::lower_bound(std::begin(kLetters), end, cp, [](const Letter& l, u32 c) { return l.cp < c; });
    return at != end && at->cp == cp ? at : nullptr;
}
bool joinsBefore(u32 cp) {
    const Letter* l = letterOf(cp);
    return cp == kTatweel || (l && l->forms > 1);
}

} // namespace

bool joinsAfter(u32 cp) {
    const Letter* l = letterOf(cp);
    return cp == kTatweel || (l && l->forms == 4);
}

u32 joinedForm(u32 before, u32 cp, u32 after) {
    const Letter* l = letterOf(cp);
    if (!l) return cp;
    const bool a = l->forms > 1 && joinsAfter(before), b = l->forms == 4 && joinsBefore(after);
    return l->form + (a && b ? 3u : b ? 2u : a ? 1u : 0u);
}

u32 lamAlef(u32 lam, u32 alef, bool joined) {
    if (lam != 0x644) return 0;
    const u32 form = alef == 0x622 ? 0xFEF5u : alef == 0x623 ? 0xFEF7u : alef == 0x625 ? 0xFEF9u : alef == 0x627 ? 0xFEFBu : 0u;
    return form ? form + (joined ? 1u : 0u) : 0u;
}

} // namespace mkui
