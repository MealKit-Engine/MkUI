#pragma once

#include "mkui/Types.h"

#include <string>
#include <vector>

// UI fonts and images. Uploaded to the host's two UI atlases (AtlasKind).
//   Fonts: .ttf/.otf in assets/fonts found by file name ("Pretendard-Medium"). Only glyphs in use are baked to SDF at runtime with stb_truetype.
//         One font file per weight/italic. Baked at one size (kBakePixels) and used for all sizes up to kLargeText; larger letters are
//         baked again at two, four or eight times that size, so their corners stay sharp.
//   Images: PNGs relative to assets (decoded by the host). Read on first use and put into the image atlas.
//   Vector pictures (.svg) are drawn into the image atlas at the size they are shown in, so they stay sharp; what the runtime draws
//   itself (gradients of many colors, shapes, inner shadows) goes there too.
// When an atlas fills up, what hasn't been drawn for the longest time makes room. When one frame needs more than fits, the atlas gets
// another page if the host takes one (Host::atlasPages), as when only pictures loaded ahead could make room; only when all of them are full it's
// cleared and rebaked (warning); images are then read again as they're drawn, and System::render draws that frame once more so no
// quad keeps the old atlas regions. View-side only, so unrelated to determinism.
namespace mkui {

class Host;
enum class AtlasKind : u8; // Host.h

// For keys of pictures the runtime draws itself (Atlas::made)
inline u64 hashBytes(const void* data, size_t size, u64 seed = 14695981039346656037ull) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) seed = (seed ^ bytes[i]) * 1099511628211ull;
    return seed;
}
inline u64 sizeKey(u64 thing, u32 w, u32 h) {
    const u32 size[2] = {w, h};
    return hashBytes(size, sizeof(size), thing ^ 0x9E3779B97F4A7C15ull);
}

inline constexpr f32 kBakePixels = 40.0f; // glyph size for baking SDFs (em pixels)
inline constexpr i32 kSdfPadding = 6;     // padding around glyphs (baked pixels)
inline constexpr f32 kLargeText = 64.0f;  // letters of more pixels (em) than this are baked larger

struct Glyph {
    bool valid = false;  // whether it's in the font (otherwise looked up in other fonts)
    f32 advance = 0.0f;  // per em (multiplied by size)
    f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0; // box relative to the baseline, per em (y is + downward), including padding
    f32 u0 = 0, v0 = 0, u1 = 0, v1 = 0; // atlas coordinates (0 for empty glyphs)
    f32 sdfPerEm = 0.0f;                // how far a value of 1 (0..1) in the baked SDF is, per em: times the letters' pixels it is Quad::sdfScale
    bool color = false;                 // drawn by colorGlyph, not from the glyph atlas (x0..y1 without padding)
    u32 slot = 0, stamp = 0;            // Atlas::use: its region, and whether it is still this glyph's (stamp 0: has none)
};

inline constexpr u32 kGlyphCode = 0x80000000u; // a "code point" that is a glyph's number (Atlas::sequence)

// One glyph of shape(): which, the code point (index) its cluster starts at, and per em how far the pen goes and where it is drawn from
struct ShapedPiece {
    u32 glyph = 0, cluster = 0;
    f32 advance = 0.0f, x = 0.0f, y = 0.0f; // y: up
};

struct FontMetrics {
    f32 ascent = 0.8f, descent = 0.2f, lineGap = 0.0f; // per em (descent is positive)
};

struct ImageInfo {
    bool valid = false;
    u32 width = 0, height = 0; // source pixels
    f32 u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    bool loading = false; // valid, but nothing to draw yet (setStreaming): width and height are 0, sized() has them
};

class Atlas {
public:
    Atlas();
    ~Atlas();
    Atlas(const Atlas&) = delete;
    Atlas& operator=(const Atlas&) = delete;

    void setHost(Host* host); // where fonts/images are read from and atlases uploaded to (clears both atlases)

    // A frame's drawing starts: from here on nothing it draws gives up its region
    void beginFrame();
    // Kept text draws this glyph again. false: its region went to another glyph, ask for it with glyph()
    bool use(const Glyph& glyph);

    // Font name → index (the default font if missing, -1 if there are no fonts at all)
    i32 font(const std::string& name);
    // Fonts to look in first for a letter that the text's own doesn't have, and whose first one is the default font. Names without the
    // extension; ones that aren't there are passed over. true: it was another order, so texts have to be shaped again
    bool setFontOrder(const std::vector<std::string>& names);
    const FontMetrics& metrics(i32 font);
    // If not in this font, looks in other fonts (fontOut changes)
    Glyph glyph(i32& fontInOut, u32 codepoint);
    // The same glyph for letters of so many pixels (em). reach: how far outside its edge something is drawn, per em (an outline, a shadow).
    // Gives glyph() for small letters, and a smaller one than asked for where large ones would crowd the atlas
    Glyph sized(i32 font, u32 codepoint, f32 pixels, f32 reach);
    f32 kerning(i32 font, u32 a, u32 b); // per em
    bool has(i32 font, u32 codepoint);   // it or another font has the letter
    // A glyph of its own colors (emoji), drawn into the image atlas for a font size of so many pixels
    ImageInfo colorGlyph(i32 font, u32 codepoint, f32 pixels);
    // Several code points that a font draws as one (an emoji family, a flag): the "code point" to ask glyph() for with this font, 0: none.
    // used: how many of them it takes
    u32 sequence(i32& fontInOut, const u32* codepoints, size_t count, size_t& used);

    // Built with HarfBuzz (MKUI_HARFBUZZ): Indic, Thai and other scripts that shape() joins and reorders are drawn right
    static bool shapes();
    i32 fontWith(i32 font, u32 codepoint); // the font glyph() takes this letter from
    // The glyphs that font draws these code points with, from left to right. false: built without HarfBuzz, or no such font
    bool shape(i32 font, const u32* codepoints, size_t count, std::vector<ShapedPiece>& out);

    ImageInfo image(const std::string& assetPath);
    // image() with its size known, also while it loads
    ImageInfo measured(const std::string& assetPath);
    // A picture of the program's own, drawn as "live:<name>" (a video's frame, a portrait, a minimap): straight alpha RGBA8, w * h * 4
    // bytes. Given again in the same size it keeps its place in the atlas. A width or height of 0 takes it away
    void setLive(const std::string& name, u32 w, u32 h, const u8* rgba);

    // The picture for a place of w x h pixels: an .svg is drawn at that size (0: only its own size is asked for), anything else is image()
    ImageInfo picture(const std::string& assetPath, f32 w, f32 h);

    // Loading beside the game: image() of a picture that isn't there starts it and says `loading`, and beginFrame-time pump() puts finished
    // ones into the atlas until budgetMs is spent (at least one). What was on the screen a frame ago never goes away for it: a picture
    // that lost its region or whose file changed is loaded on the spot, as all are without streaming
    void setStreaming(bool on);
    bool streaming() const;
    void request(const std::string& assetPath); // ahead of its first use, with or without streaming
    void pump(f32 budgetMs);
    u32 loading() const; // requested and not in the atlas

    // Pictures the caller draws, by a key that says all that is in them. false: not there (any more), draw it and give it to add()
    bool made(u64 key, ImageInfo& out);
    ImageInfo add(u64 key, u32 w, u32 h, std::vector<u8>& rgba); // straight alpha
    // The size to draw a thing in: what is asked for, or while that changes every frame (it grows, it swings) one that is there and near
    void settle(u64 thing, u32& w, u32& h);

    // Rereads if files changed (called every 0.25 s)
    void reloadChanged();
    u32 glyphCount() const;
    // Counts atlas restarts (image atlas cleared, glyphs rebaked). Atlas coordinates handed out before a change are stale.
    u32 rebuilds() const;
    f32 used(AtlasKind atlas) const; // the share of all its pages that holds something
    u32 pages(AtlasKind atlas) const; // how many are in use

private:
    struct Impl;
    Impl* m;
};

} // namespace mkui
