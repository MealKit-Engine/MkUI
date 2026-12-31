#pragma once

#include "mkui/Types.h"
#include "mkui/Atlas.h"

#include <string>
#include <vector>

// UI text shaping (used only inside ui::System): UTF-8 → glyphs, style span tags (<1>…</1>), inline pictures (<img:ui/a.png>), keycaps
// (<cap:E>, what "<action:name>" becomes when the theme has no picture for the key), kerning, line breaking, ellipsis.
// <link:name>…</link>, <ruby:reading>…</ruby>, <wait:0.5> (a "typewriter" rests there), Arabic and Hebrew in their order, emoji made of
// several code points. Results are in logical units. Drawing is done by Ui.cpp.
namespace mkui {

struct Node;

struct TextRun { // style attached to a glyph
    i32 font = -1;
    f32 size = 24.0f;
    f32 letterSpacing = 0.0f;
    bool underline = false, strike = false;
    i32 span = -1; // Node::spans index (color), node color if none
    i32 back = -1, effect = -1; // Node::spans index of its background and its moving letters
    f32 raise = 0.0f; // logical units above the baseline (the text inside a keycap)
};

struct ShapedGlyph {
    u32 cp = 0;
    u16 run = 0;
    i32 font = -1;
    f32 advance = 0.0f; // logical units (including letter spacing)
    Glyph glyph;
    i32 image = -1; // inline picture: Shaped::images index (cp is kObjectReplacement, the picture is one em tall)
    u16 link = 0;   // Shaped::links index + 1
    u16 ruby = 0;   // Shaped::rubies index + 1
    f32 shift = 0.0f; // how far from the pen it is drawn (letters spread under a wide reading)
    f32 wait = 0.0f;  // seconds a typewriter rests before it
    bool mark = false; // stands on the letter before it
    u16 cap = 0;    // keycap (<cap:E>): on its first glyph how many it has (an empty one at each end), kCapInside on the others
    // Shaped by HarfBuzz (scripts that join and reorder letters): there is still one of these a code point, so carets and selections count
    // letters, but what is drawn is a glyph of the font that need not be this letter's, or none
    u32 drawn = 0;          // kGlyphCode | the glyph to draw instead of cp, 0: cp
    f32 lift = 0.0f;        // logical units above the baseline
    bool joined = false;    // no line break before it: the rest of a cluster
    bool hidden = false;    // nothing of its own to draw
    u32 extraBegin = 0;     // Shaped::extra: glyphs beyond one a letter (a vowel written on both sides)
    u16 extraCount = 0;
    u32 code() const { return drawn ? drawn : cp; }
};
inline constexpr u16 kCapInside = 0xFFFF;
inline constexpr f32 kCapMargin = 0.08f, kCapTextSize = 0.72f; // em: free on each side of a keycap; its text

inline constexpr u32 kObjectReplacement = 0xFFFC; // the code point an inline picture takes in the glyph list

struct ShapedLine {
    u32 begin = 0, end = 0; // glyph range (spaces before end aren't counted in the width)
    f32 width = 0.0f;
    f32 ascent = 0.0f, descent = 0.0f, height = 0.0f;
};

struct Ruby { // small letters over a few of the text's
    u32 begin = 0, end = 0;           // Shaped::glyphs
    u32 smallBegin = 0, smallEnd = 0; // Shaped::small
    f32 width = 0.0f;                 // of the small ones
};
inline constexpr f32 kRubySize = 0.5f; // of the letters below

struct Shaped {
    std::vector<ShapedGlyph> small;
    std::vector<ShapedGlyph> extra; // ShapedGlyph::extraBegin
    std::vector<Ruby> rubies;
    std::vector<std::string> links; // names of the <link:name> parts, in order
    // With right-to-left letters: the level of each glyph (Bidi.h; bit 7: its paragraph runs right to left), and the glyphs from left to
    // right within each line's range. Empty for other texts
    std::vector<u8> levels;
    std::vector<u32> order;
    f32 waits = 0.0f; // all <wait:> together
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
void shapeGlyphs(const Node& d, const std::string& text, Atlas& atlas, Shaped& out, f32 size = 0.0f, bool plain = false, f32 spanZoom = 1.0f);
// Line breaking (across run boundaries in one pass). If wrapWidth < 0, only at newline characters. If maxHeight < 0, no height limit
void breakLines(const Node& d, Shaped& s, f32 wrapWidth, f32 maxHeight, Atlas& atlas);
// How a character stands in a column ("writing vertical")
enum class ColumnForm : u8 { Sideways, Upright, Corner, Small }; // Corner: 、 and 。, in the upper right; Small: small kana, a little that way
ColumnForm columnForm(u32 cp);
// How far left of the line's own start its first drawn glyph begins: spaces at the end of a right-to-left line hang out there
f32 lineLead(const Shaped& s, const ShapedLine& line);

} // namespace mkui
