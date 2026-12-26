#pragma once

#include "mkui/Types.h"

#include <cstddef>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

// What stb_truetype doesn't read of a font file: color glyphs (COLR version 0 with CPAL, and the PNG pictures of CBDT and sbix) and the
// ligatures of GSUB, which make one emoji of several code points. Files are read with their bounds checked; what is broken is missing
namespace mkui {

class Host;

class FontTables {
public:
    void open(const std::vector<u8>& file, size_t offset); // the file must stay
    bool colored() const { return m_colr.size || m_cbdt.size || m_sbix.size; }
    // The box of a color glyph per em, y down from the baseline. false: the glyph has no colors
    bool box(const stbtt_fontinfo& info, u32 glyph, f32 out[4]);
    // Straight RGBA8 for a place of w x h pixels; w and h become the picture's own size when that is smaller
    bool draw(const stbtt_fontinfo& info, Host& host, u32 glyph, u32& w, u32& h, std::vector<u8>& rgba);
    // The glyph that replaces the first ones of a row, 0: none. used: how many it takes
    u32 ligature(const u32* glyphs, size_t count, size_t& used);

private:
    struct Table {
        size_t at = 0, size = 0;
    };
    struct Ligature {
        std::vector<u16> rest; // after the first glyph
        u16 glyph = 0;
    };
    struct Bitmap {
        size_t at = 0, size = 0; // the PNG
        f32 box[4] = {};
    };
    const std::vector<u8>* m_file = nullptr;
    Table m_colr, m_cpal, m_cblc, m_cbdt, m_sbix, m_gsub;
    u32 m_unitsPerEm = 1000, m_glyphs = 0;
    bool m_ligaturesRead = false;
    std::unordered_map<u16, std::vector<Ligature>> m_ligatures;

    u32 u8At(size_t at) const { return at < m_file->size() ? (*m_file)[at] : 0u; }
    u32 u16At(size_t at) const { return (u8At(at) << 8) | u8At(at + 1); }
    i32 i8At(size_t at) const { return static_cast<i8>(u8At(at)); }
    i32 i16At(size_t at) const { return static_cast<i16>(u16At(at)); }
    u32 u32At(size_t at) const { return (u16At(at) << 16) | u16At(at + 2); }
    bool layers(u32 glyph, size_t& first, u32& count) const;
    bool bitmap(u32 glyph, Bitmap& out) const;
    bool bitmapCbdt(u32 glyph, Bitmap& out) const;
    bool bitmapSbix(u32 glyph, Bitmap& out) const;
    void readLigatures();
    void readLigatureTable(size_t at);
};

} // namespace mkui
