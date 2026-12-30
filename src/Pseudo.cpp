#include "mkui/Pseudo.h"

#include "mkui/Types.h"

namespace mkui {

void pseudoText(const std::string& in, std::string& out) {
    // UTF-8 escapes: a b c d e f g h i j k l m n o p q r s t u v w x y z look-alikes
    static const char* const kLower[26] = {"\xC3\xA5", "\xC6\x80", "\xC3\xA7", "\xC3\xB0", "\xC3\xA9", "\xC6\x92", "\xC4\x9D", "\xC4\xA5", "\xC3\xAE",
                                           "\xC4\xB5", "\xC4\xB7", "\xC4\xBC", "m",        "\xC3\xB1", "\xC3\xB6", "\xC3\xBE", "q",        "\xC5\x95",
                                           "\xC5\xA1", "\xC5\xA3", "\xC3\xBB", "v",        "\xC5\xB5", "x",        "\xC3\xBD", "\xC5\xBE"};
    static const char* const kUpper[26] = {"\xC3\x85", "B",        "\xC3\x87", "\xC3\x90", "\xC3\x89", "F",        "\xC4\x9C", "\xC4\xA4", "\xC3\x8E",
                                           "\xC4\xB4", "\xC4\xB6", "\xC4\xBB", "M",        "\xC3\x91", "\xC3\x96", "\xC3\x9E", "Q",        "\xC5\x94",
                                           "\xC5\xA0", "\xC5\xA2", "\xC3\x9B", "V",        "\xC5\xB4", "X",        "\xC3\x9D", "\xC5\xBD"};
    out.clear();
    if (in.empty()) return;
    out += '[';
    u32 letters = 0;
    int depth = 0; // inside {field} or <tag>
    for (const char c : in) {
        if (c == '{' || c == '<') ++depth;
        if (depth == 0 && c >= 'a' && c <= 'z') out += kLower[c - 'a'];
        else if (depth == 0 && c >= 'A' && c <= 'Z') out += kUpper[c - 'A'];
        else out += c;
        if (c == '}' || c == '>') depth = depth > 0 ? depth - 1 : 0;
        if (depth == 0 && (static_cast<unsigned char>(c) & 0xC0) != 0x80 && c != ' ') ++letters; // code points, not bytes
    }
    out += ' ';
    for (u32 i = 0, n = (letters * 2 + 4) / 5; i < n; ++i) out += '~';
    out += ']';
}

} // namespace mkui
