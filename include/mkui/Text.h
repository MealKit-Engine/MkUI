#pragma once

#include "mkui/Types.h"
#include "mkui/Atlas.h"

#include <string>
#include <vector>

// UI text shaping (used only inside ui::System): UTF-8 → glyphs, style span tags (<1>…</1>), inline pictures (<img:ui/a.png>), keycaps
// (<cap:E>, what "<action:name>" becomes when the theme has no picture for the key), kerning, line breaking, ellipsis.
// Results are in logical units. Drawing is done by Ui.cpp.
namespace mkui {

struct Node;

struct TextRun { // style attached to a glyph
    i32 font = -1;
    f32 size = 24.0f;
    f32 letterSpacing = 0.0f;
    bool underline = false, strike = false;
    i32 span = -1; // Node::spans index (color), node color if none
    f32 raise = 0.0f; // logical units above the baseline (the text inside a keycap)
};

struct ShapedGlyph {
    u32 cp = 0;
    u16 run = 0;
    i32 font = -1;
    f32 advance = 0.0f; // logical units (including letter spacing)
    Glyph glyph;
    i32 image = -1; // inline picture: Shaped::images index (cp is kObjectReplacement, the picture is one em tall)
    u16 cap = 0;    // keycap (<cap:E>): on its first glyph how many it has (an empty one at each end), kCapInside on the others
};
inline constexpr u16 kCapInside = 0xFFFF;
inline constexpr f32 kCapMargin = 0.08f, kCapTextSize = 0.72f; // em: free on each side of a keycap; its text

inline constexpr u32 kObjectReplacement = 0xFFFC; // the code point an inline picture takes in the glyph list

struct ShapedLine {
    u32 begin = 0, end = 0; // glyph range (spaces before end aren't counted in the width)
    f32 width = 0.0f;
    f32 ascent = 0.0f, descent = 0.0f, height = 0.0f;
};

struct Shaped {
    std::vector<TextRun> runs;
    std::vector<ShapedGlyph> glyphs;
    std::vector<ShapedLine> lines;
    f32 width = 0.0f, height = 0.0f;
    bool plain = false;          // a text input's text: a glyph per character, no tags, never cut
    bool truncated = false;      // lines were dropped or an ellipsis cut the text (editor overflow warnings)
    std::vector<u32> codepoints; // decoded text (kept so reshaping allocates nothing once warm)
    std::vector<std::string> images; // asset paths of the inline pictures (<img:path>), in order
};

void decodeUtf8(const std::string& s, std::vector<u32>& out); // replaces out
u32 utf8Length(const std::string& s);                          // code point count
// Resolves tags (<1>…</1>) into styles, <img:path> into inline pictures, and decides font/size/width per glyph
// size: the base font size (0 = the node's fontSize; fontSizeField passes its value)
// plain: the text as it is typed, without tags
void shapeGlyphs(const Node& d, const std::string& text, Atlas& atlas, Shaped& out, f32 size = 0.0f, bool plain = false);
// Line breaking (across run boundaries in one pass). If wrapWidth < 0, only at newline characters. If maxHeight < 0, no height limit
void breakLines(const Node& d, Shaped& s, f32 wrapWidth, f32 maxHeight, Atlas& atlas);

} // namespace mkui
