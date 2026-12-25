#include "mkui/Atlas.h"

#include "FontTables.h"

#include "mkui/Host.h"
#include "mkui/Vector.h"

#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_map>

namespace mkui {
namespace {

constexpr u32 kSize = kAtlasSize;
constexpr f32 kOnEdge = 128.0f;
constexpr f32 kDistScale = kOnEdge / static_cast<f32>(kSdfPadding); // SDF value per baked pixel

// Images are sampled with straight alpha and filtered (bilinear), so a texel beside an edge mixes in the colour of its
// transparent neighbours, usually black (what most exporters and browser canvases write there): a dark fringe. Give each
// transparent texel, and each nearly transparent one (a canvas rounds their colour toward black), the alpha-weighted
// colour of its 3x3 neighbourhood. Alpha stays, so what is drawn only changes along edges.
constexpr u8 kBleedAlpha = 32; // below this a texel's own colour counts by its alpha only

void bleedEdges(std::vector<u8>& rgba, u32 w, u32 h) {
    if (rgba.size() < static_cast<size_t>(w) * h * 4) return;
    const std::vector<u8> src = rgba;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            if (src[i + 3] >= kBleedAlpha) continue;
            u32 sum[3] = {0, 0, 0}, weight = 0;
            for (u32 ny = y > 0 ? y - 1 : 0; ny <= y + 1 && ny < h; ++ny)
                for (u32 nx = x > 0 ? x - 1 : 0; nx <= x + 1 && nx < w; ++nx) {
                    const size_t j = (static_cast<size_t>(ny) * w + nx) * 4;
                    const u32 a = src[j + 3];
                    for (int c = 0; c < 3; ++c) sum[c] += src[j + c] * a;
                    weight += a;
                }
            if (weight == 0) continue;
            for (int c = 0; c < 3; ++c) rgba[i + c] = static_cast<u8>((sum[c] + weight / 2) / weight);
        }
}

// The image with one more texel on every side that repeats its nearest edge texel ((w + 2) × (h + 2))
std::vector<u8> extrudeEdges(const std::vector<u8>& rgba, u32 w, u32 h) {
    const u32 pw = w + 2, ph = h + 2;
    std::vector<u8> out(static_cast<size_t>(pw) * ph * 4);
    if (w == 0 || h == 0 || rgba.size() < static_cast<size_t>(w) * h * 4) return out;
    for (u32 y = 0; y < ph; ++y) {
        const u32 sy = y == 0 ? 0 : (y > h ? h - 1 : y - 1);
        for (u32 x = 0; x < pw; ++x) {
            const u32 sx = x == 0 ? 0 : (x > w ? w - 1 : x - 1);
            std::memcpy(&out[(static_cast<size_t>(y) * pw + x) * 4], &rgba[(static_cast<size_t>(sy) * w + sx) * 4], 4);
        }
    }
    return out;
}

// Row-based rectangle packing (UI glyphs/images are similar in size) that takes regions back: an evicted region leaves a gap in its
// row for the next one that fits, and rows that are empty join with the empty rows beside them
class Shelves {
public:
    f32 used() const {
        u64 pixels = 0;
        for (const Shelf& s : shelves)
            for (const Span& span : s.spans)
                if (span.used) pixels += static_cast<u64>(span.w) * s.height;
        return static_cast<f32>(static_cast<f64>(pixels) / (static_cast<f64>(kSize) * kSize));
    }
    void clear() {
        shelves.clear();
        top = 0;
    }
    bool place(u32 w, u32 h, u32& outX, u32& outY) {
        w += 1; // 1 pixel gap from neighbors (linear filtering)
        h += 1;
        if (w > kSize || h > kSize) return false;
        for (Shelf& s : shelves)
            if (!s.empty() && h <= s.height && h * 4 >= s.height * 3 && take(s, w, outX, outY)) return true;
        size_t best = shelves.size(); // the lowest empty row that is high enough: what it has too much becomes a row of its own
        for (size_t i = 0; i < shelves.size(); ++i)
            if (shelves[i].empty() && h <= shelves[i].height && (best == shelves.size() || shelves[i].height < shelves[best].height)) best = i;
        if (best < shelves.size()) {
            if (const u32 rest = shelves[best].height - h) {
                const Shelf below{shelves[best].y + h, rest, {{0, kSize, false}}};
                shelves[best].height = h;
                shelves.insert(shelves.begin() + static_cast<std::ptrdiff_t>(best) + 1, below);
            }
            return take(shelves[best], w, outX, outY);
        }
        if (top + h <= kSize) {
            shelves.push_back({top, h, {{0, kSize, false}}});
            top += h;
            return take(shelves.back(), w, outX, outY);
        }
        // No room for a new shelf: the lowest taller shelf with room left (images of many heights, such as sprites)
        Shelf* taller = nullptr;
        for (Shelf& s : shelves)
            if (h <= s.height && s.room(w) && (!taller || s.height < taller->height)) taller = &s;
        return taller && take(*taller, w, outX, outY);
    }
    void release(u32 x, u32 y) {
        for (size_t i = 0; i < shelves.size(); ++i) {
            if (shelves[i].y != y) continue;
            std::vector<Span>& spans = shelves[i].spans;
            for (size_t k = 0; k < spans.size(); ++k) {
                if (spans[k].x != x || !spans[k].used) continue;
                spans[k].used = false;
                if (k + 1 < spans.size() && !spans[k + 1].used) {
                    spans[k].w += spans[k + 1].w;
                    spans.erase(spans.begin() + static_cast<std::ptrdiff_t>(k) + 1);
                }
                if (k > 0 && !spans[k - 1].used) {
                    spans[k - 1].w += spans[k].w;
                    spans.erase(spans.begin() + static_cast<std::ptrdiff_t>(k));
                }
                break;
            }
            if (!shelves[i].empty()) return;
            if (i + 1 < shelves.size() && shelves[i + 1].empty()) join(i);
            if (i > 0 && shelves[i - 1].empty()) join(i - 1);
            if (shelves.back().empty()) {
                top = shelves.back().y;
                shelves.pop_back();
            }
            return;
        }
    }

private:
    struct Span {
        u32 x, w;
        bool used;
    };
    struct Shelf {
        u32 y, height;
        std::vector<Span> spans; // left to right over the whole width, never two free ones side by side
        bool empty() const { return spans.size() == 1 && !spans[0].used; }
        bool room(u32 w) const {
            for (const Span& s : spans)
                if (!s.used && s.w >= w) return true;
            return false;
        }
    };
    std::vector<Shelf> shelves; // top to bottom without gaps
    u32 top = 0;

    static bool take(Shelf& s, u32 w, u32& outX, u32& outY) {
        for (size_t i = 0; i < s.spans.size(); ++i) {
            Span& span = s.spans[i];
            if (span.used || span.w < w) continue;
            outX = span.x;
            outY = s.y;
            const Span rest{span.x + w, span.w - w, false};
            span.w = w;
            span.used = true;
            if (rest.w) s.spans.insert(s.spans.begin() + static_cast<std::ptrdiff_t>(i) + 1, rest);
            return true;
        }
        return false;
    }
    void join(size_t i) {
        shelves[i].height += shelves[i + 1].height;
        shelves.erase(shelves.begin() + static_cast<std::ptrdiff_t>(i) + 1);
    }
};

struct FontFile {
    std::string name, path; // path: asset path
    u64 time = 0;
    std::vector<u8> data;
    stbtt_fontinfo info{};
    FontTables tables;
    bool onlyPictures = false; // no outlines to bake
    f32 scale = 0.0f; // font units → baked pixels
    FontMetrics metrics;
};

struct Image {
    u64 time = 0;
    ImageInfo info;
    bool placed = false; // has a region at x, y
    u32 x = 0, y = 0;
    u32 used = 0; // the last frame that drew it
};

struct VectorFile {
    u64 time = 0;
    bool valid = false;
    VectorImage image;
    u64 thing = 0; // for settle()
};

struct Size {
    u32 w = 0, h = 0;
    u32 asked = 0; // the last frame that wanted it
    bool drawn = false;
};

constexpr u32 kMostVectorPixels = 1024; // a side; larger ones are stretched

// Pictures that aren't files are in the same map: a byte no path starts with, then the key. Short enough to allocate nothing
std::string madeName(u64 key) {
    std::string out(9, '\x01');
    std::memcpy(&out[1], &key, sizeof(key));
    return out;
}
bool isSvg(const std::string& path) {
    if (path.size() < 4) return false;
    const char* end = path.c_str() + path.size() - 4;
    return end[0] == '.' && (end[1] | 32) == 's' && (end[2] | 32) == 'v' && (end[3] | 32) == 'g';
}

struct GlyphSlot { // the atlas region of a glyph
    u32 x = 0, y = 0;
    u32 used = 0;  // the last frame that drew it
    u32 stamp = 0; // Glyph::stamp of the one that has it now, 0: free
    u64 key = 0;
};

struct FoundGlyph { // what a font (or the first other one that has the letter) gives for a code point
    i32 font = 0;
    int index = 0;
};

} // namespace

struct Atlas::Impl {
    Host* host = nullptr;
    bool fontsScanned = false;
    std::vector<FontFile> fonts;
    std::unordered_map<u64, Glyph> glyphs;
    std::vector<GlyphSlot> slots;
    std::vector<u32> freeSlots;
    std::unordered_map<u64, FoundGlyph> found; // font and code point -> where the glyph is (searching the fonts' tables is slow)
    std::unordered_map<u64, f32> kernings;     // font and two code points -> per em
    Shelves glyphShelves, imageShelves;
    std::unordered_map<std::string, Image> images; // by asset path, or madeName
    std::unordered_map<std::string, VectorFile> vectors;
    std::unordered_map<u64, std::vector<Size>> sizes; // settle()
    Glyph none;
    ImageInfo noImage;
    FontMetrics defaultMetrics;
    u32 rebuilds = 0; // image atlas clears + glyph rebakes (System::render redraws a frame that saw one)
    u32 frame = 1, lastStamp = 0;
    std::vector<std::pair<u32, u32>> oldest; // eviction: last used, slot

    void scanFonts() {
        fontsScanned = true;
        fonts.clear();
        found.clear();
        kernings.clear();
        if (!host) return;
        // In file name order whatever the extension: the first is the default font (text without `font`), so adding a
        // .ttf beside a project's .otf body font doesn't take its place, and the listing order of the host doesn't matter
        std::vector<std::string> files;
        for (const char* ext : {".ttf", ".otf", ".ttc"})
            for (const std::string& file : host->listFiles("fonts", ext)) files.push_back(file);
        std::sort(files.begin(), files.end());
        fonts.reserve(files.size()); // info points into data: growing must not copy a FontFile
        for (const std::string& file : files) {
            FontFile f;
            f.name = file.substr(0, file.size() - 4);
            f.path = "fonts/" + file;
            if (!loadFont(f)) continue;
            fonts.push_back(std::move(f));
        }
        for (FontFile& f : fonts) f.tables.open(f.data, static_cast<size_t>(std::max(stbtt_GetFontOffsetForIndex(f.data.data(), 0), 0))); // they stay where they are now
        if (fonts.empty()) host->log(LogLevel::Warn, "UI: no fonts in assets/fonts - text is not drawn");
    }

    // A font of pictures alone (CBDT, most color emoji fonts) has no outlines, without which stb_truetype doesn't open it: it is told that
    // the pictures are the outlines, and never asked for one
    static bool openPictures(FontFile& f, size_t offset) {
        const auto rename = [&](const char* from, const char* to) {
            for (size_t i = 0, count = offset + 6 <= f.data.size() ? static_cast<size_t>(f.data[offset + 4] << 8 | f.data[offset + 5]) : 0; i < count; ++i) {
                const size_t at = offset + 12 + i * 16;
                if (at + 16 > f.data.size()) return false;
                if (std::memcmp(&f.data[at], from, 4) == 0) return std::memcpy(&f.data[at], to, 4), true;
            }
            return false;
        };
        const bool pictures = rename("CBDT", "glyf"), places = rename("CBLC", "loca");
        f.onlyPictures = pictures && places && stbtt_InitFont(&f.info, f.data.data(), static_cast<int>(offset));
        if (pictures) rename("glyf", "CBDT");
        if (places) rename("loca", "CBLC");
        return f.onlyPictures;
    }

    bool loadFont(FontFile& f) {
        std::string bytes;
        if (!host->readFile(f.path, bytes)) return false;
        f.data.assign(bytes.begin(), bytes.end());
        f.time = host->fileTime(f.path);
        const int offset = stbtt_GetFontOffsetForIndex(f.data.data(), 0);
        if (offset < 0 || (!stbtt_InitFont(&f.info, f.data.data(), offset) && !openPictures(f, static_cast<size_t>(offset)))) {
            host->log(LogLevel::Warn, "UI: cannot read font assets/" + f.path);
            return false;
        }
        f.scale = stbtt_ScaleForMappingEmToPixels(&f.info, kBakePixels);
        int ascent = 0, descent = 0, lineGap = 0;
        stbtt_GetFontVMetrics(&f.info, &ascent, &descent, &lineGap);
        const f32 em = f.scale / kBakePixels;
        f.metrics = {static_cast<f32>(ascent) * em, static_cast<f32>(-descent) * em, static_cast<f32>(lineGap) * em};
        return true;
    }

    FoundGlyph find(i32 font, u32 codepoint) {
        const auto [seen, isNew] = found.try_emplace((static_cast<u64>(font) << 32) | codepoint);
        FoundGlyph& f = seen->second;
        if (!isNew) return f;
        f.font = font;
        if (codepoint & kGlyphCode) { // sequence(): already a glyph of this font
            f.index = static_cast<int>(codepoint & ~kGlyphCode);
            return f;
        }
        f.index = stbtt_FindGlyphIndex(&fonts[static_cast<size_t>(font)].info, static_cast<int>(codepoint));
        for (size_t i = 0; f.index == 0 && i < fonts.size(); ++i) { // in other fonts
            f.index = stbtt_FindGlyphIndex(&fonts[i].info, static_cast<int>(codepoint));
            if (f.index) f.font = static_cast<i32>(i);
        }
        return f;
    }

    void resetGlyphs() {
        ++rebuilds;
        glyphs.clear();
        slots.clear();
        freeSlots.clear();
        glyphShelves.clear();
    }

    // Room for a glyph: what hasn't been drawn for the longest time makes place, never something this frame has drawn (its quads are out).
    // false: this frame's glyphs alone fill the atlas
    bool placeGlyph(u32 w, u32 h, u32& x, u32& y) {
        if (glyphShelves.place(w, h, x, y)) return true;
        oldest.clear();
        for (u32 i = 0; i < slots.size(); ++i)
            if (slots[i].stamp && slots[i].used != frame) oldest.emplace_back(slots[i].used, i);
        std::sort(oldest.begin(), oldest.end());
        constexpr size_t kBatch = 16; // several at a time: a text of new letters would search again for each
        for (size_t i = 0; i < oldest.size(); ++i) {
            GlyphSlot& s = slots[oldest[i].second];
            glyphShelves.release(s.x, s.y);
            glyphs.erase(s.key);
            s.stamp = 0;
            freeSlots.push_back(oldest[i].second);
            if (((i + 1) % kBatch == 0 || i + 1 == oldest.size()) && glyphShelves.place(w, h, x, y)) return true;
        }
        return false;
    }
    bool placeImage(u32 w, u32 h, u32& x, u32& y) {
        for (;;) {
            if (imageShelves.place(w, h, x, y)) return true;
            auto old = images.end();
            for (auto it = images.begin(); it != images.end(); ++it)
                if (it->second.placed && it->second.used != frame && (old == images.end() || it->second.used < old->second.used)) old = it;
            if (old == images.end()) return false;
            imageShelves.release(old->second.x, old->second.y);
            images.erase(old);
        }
    }

    // Puts pixels into the image atlas for img. false: larger than the atlas
    bool upload(Image& img, u32 w, u32 h, std::vector<u8>& pixels) {
        // One texel of border around each image repeats its edge texels (as clamp-to-edge would): bilinear filtering at the
        // quad's edge then reads the image itself, not the transparent black gap between atlas neighbours (a dark line along
        // edges that end in solid colour, such as a picture cut into bands)
        const u32 pw = w + 2, ph = h + 2;
        u32 x = 0, y = 0;
        const bool fits = pw < kSize && ph < kSize;
        bool placed = fits && placeImage(pw, ph, x, y);
        if (fits && !placed) {
            // This frame's pictures alone fill it: start the image atlas over. Images still in use are read again on their next
            // draw; System::render sees rebuilds() change and draws the frame once more.
            host->log(LogLevel::Warn, "UI: image atlas full (" + std::to_string(images.size()) + " images in one frame) - rebuilding");
            ++rebuilds;
            imageShelves.clear();
            images.clear();
            placed = imageShelves.place(pw, ph, x, y);
        }
        if (!placed) return false;
        bleedEdges(pixels, w, h);
        const std::vector<u8> padded = extrudeEdges(pixels, w, h);
        host->uploadAtlas(AtlasKind::Images, x, y, pw, ph, padded.data());
        img.placed = true;
        img.x = x, img.y = y;
        img.info = {true, w, h, static_cast<f32>(x + 1) / kSize, static_cast<f32>(y + 1) / kSize, static_cast<f32>(x + 1 + w) / kSize,
                    static_cast<f32>(y + 1 + h) / kSize};
        return true;
    }

    const VectorFile& vectorFile(const std::string& path) {
        const auto [it, isNew] = vectors.try_emplace(path);
        VectorFile& f = it->second;
        if (!isNew) return f;
        f.time = host->fileTime(path);
        f.thing = hashBytes(&f.time, sizeof(f.time), hashBytes(path.data(), path.size()));
        std::string text;
        std::vector<std::string> notes;
        if (!host->readFile(path, text)) host->log(LogLevel::Warn, "UI: cannot load image assets/" + path);
        else if (!parseSvg(text, f.image, &notes)) host->log(LogLevel::Warn, "UI: nothing to draw in assets/" + path + " (paths and shapes with a fill or stroke)");
        else f.valid = true;
        std::string all;
        for (const std::string& n : notes) all += (all.empty() ? "" : ", ") + n;
        if (f.valid && !all.empty()) host->log(LogLevel::Warn, "UI: assets/" + path + " is drawn without: " + all);
        return f;
    }

    // Flattens outlines into line segments and computes the SDF directly. stbtt_GetGlyphSDF misses cubic curves (CFF/.otf fonts), so round strokes vanish.
    static void flatten(const stbtt_vertex* v, int count, f32 scale, std::vector<f32>& seg) {
        seg.clear();
        f32 px = 0, py = 0;
        auto line = [&](f32 x, f32 y) {
            seg.insert(seg.end(), {px, py, x, y});
            px = x;
            py = y;
        };
        for (int i = 0; i < count; ++i) {
            const f32 x = static_cast<f32>(v[i].x) * scale, y = -static_cast<f32>(v[i].y) * scale; // y is + downward
            if (v[i].type == STBTT_vmove) {
                px = x;
                py = y;
            } else if (v[i].type == STBTT_vline) {
                line(x, y);
            } else if (v[i].type == STBTT_vcurve) {
                const f32 cx = static_cast<f32>(v[i].cx) * scale, cy = -static_cast<f32>(v[i].cy) * scale;
                const f32 sx = px, sy = py;
                constexpr int kSteps = 8;
                for (int k = 1; k <= kSteps; ++k) {
                    const f32 t = static_cast<f32>(k) / kSteps, u = 1.0f - t;
                    line(u * u * sx + 2 * u * t * cx + t * t * x, u * u * sy + 2 * u * t * cy + t * t * y);
                }
            } else if (v[i].type == STBTT_vcubic) {
                const f32 c0x = static_cast<f32>(v[i].cx) * scale, c0y = -static_cast<f32>(v[i].cy) * scale;
                const f32 c1x = static_cast<f32>(v[i].cx1) * scale, c1y = -static_cast<f32>(v[i].cy1) * scale;
                const f32 sx = px, sy = py;
                constexpr int kSteps = 10;
                for (int k = 1; k <= kSteps; ++k) {
                    const f32 t = static_cast<f32>(k) / kSteps, u = 1.0f - t;
                    line(u * u * u * sx + 3 * u * u * t * c0x + 3 * u * t * t * c1x + t * t * t * x,
                         u * u * u * sy + 3 * u * u * t * c0y + 3 * u * t * t * c1y + t * t * t * y);
                }
            }
        }
    }

    Glyph bake(FontFile& f, int glyphIndex, u64 key) {
        Glyph g;
        g.valid = true;
        const f32 em = 1.0f / kBakePixels;
        int advance = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&f.info, glyphIndex, &advance, &lsb);
        g.advance = static_cast<f32>(advance) * f.scale * em;
        if (f.onlyPictures) return g;
        stbtt_vertex* verts = nullptr;
        const int count = stbtt_GetGlyphShape(&f.info, glyphIndex, &verts);
        if (count <= 0) return g; // empty glyph (space)
        std::vector<f32> seg;
        flatten(verts, count, f.scale, seg);
        stbtt_FreeShape(&f.info, verts);
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        stbtt_GetGlyphBitmapBox(&f.info, glyphIndex, f.scale, f.scale, &ix0, &iy0, &ix1, &iy1);
        if (ix1 <= ix0 || iy1 <= iy0) return g;
        const int xoff = ix0 - kSdfPadding, yoff = iy0 - kSdfPadding;
        const int w = ix1 - ix0 + kSdfPadding * 2, h = iy1 - iy0 + kSdfPadding * 2;
        // One empty texel on every side: a region that is used again has another glyph's texels around it
        const u32 pw = static_cast<u32>(w) + 2, ph = static_cast<u32>(h) + 2;
        std::vector<u8> sdf(static_cast<size_t>(pw) * ph, 0);
        const f32 maxDist = static_cast<f32>(kSdfPadding) + 1.0f;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const f32 px = static_cast<f32>(x + xoff) + 0.5f, py = static_cast<f32>(y + yoff) + 0.5f;
                f32 best = maxDist * maxDist;
                int winding = 0;
                for (size_t i = 0; i + 3 < seg.size(); i += 4) {
                    const f32 ax = seg[i], ay = seg[i + 1], bx = seg[i + 2], by = seg[i + 3];
                    // Nearest distance
                    const f32 dx = bx - ax, dy = by - ay;
                    const f32 len2 = dx * dx + dy * dy;
                    f32 t = len2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
                    t = std::clamp(t, 0.0f, 1.0f);
                    const f32 qx = ax + dx * t - px, qy = ay + dy * t - py;
                    best = std::min(best, qx * qx + qy * qy);
                    // Winding number (nonzero inside)
                    if (ay <= py) {
                        if (by > py && (dx * (py - ay) - (px - ax) * dy) > 0) ++winding;
                    } else if (by <= py && (dx * (py - ay) - (px - ax) * dy) < 0) {
                        --winding;
                    }
                }
                const f32 dist = std::sqrt(best) * (winding != 0 ? 1.0f : -1.0f);
                sdf[(static_cast<size_t>(y) + 1) * pw + static_cast<size_t>(x) + 1] = static_cast<u8>(std::clamp(kOnEdge + dist * kDistScale, 0.0f, 255.0f));
            }
        u32 ax = 0, ay = 0;
        if (!placeGlyph(pw, ph, ax, ay)) {
            if (host) host->log(LogLevel::Warn, "UI: glyph atlas full (" + std::to_string(glyphs.size()) + " glyphs in one frame) - rebaking");
            resetGlyphs();
            if (!glyphShelves.place(pw, ph, ax, ay)) return g; // larger than the atlas
        }
        if (host) host->uploadAtlas(AtlasKind::Glyphs, ax, ay, pw, ph, sdf.data());
        if (freeSlots.empty()) {
            g.slot = static_cast<u32>(slots.size());
            slots.emplace_back();
        } else {
            g.slot = freeSlots.back();
            freeSlots.pop_back();
        }
        g.stamp = ++lastStamp;
        slots[g.slot] = {ax, ay, frame, g.stamp, key};
        ++ax, ++ay;
        g.x0 = static_cast<f32>(xoff) * em;
        g.y0 = static_cast<f32>(yoff) * em;
        g.x1 = static_cast<f32>(xoff + w) * em;
        g.y1 = static_cast<f32>(yoff + h) * em;
        g.u0 = static_cast<f32>(ax) / kSize;
        g.v0 = static_cast<f32>(ay) / kSize;
        g.u1 = static_cast<f32>(ax + static_cast<u32>(w)) / kSize;
        g.v1 = static_cast<f32>(ay + static_cast<u32>(h)) / kSize;
        return g;
    }
};

Atlas::Atlas() : m(new Impl()) {}
Atlas::~Atlas() { delete m; }

void Atlas::setHost(Host* host) {
    m->host = host;
    m->fontsScanned = false;
    m->resetGlyphs(); // a new host's atlas is empty
    m->imageShelves.clear();
    m->images.clear();
    m->vectors.clear();
    m->sizes.clear();
}

void Atlas::beginFrame() { ++m->frame; }

bool Atlas::use(const Glyph& glyph) {
    if (!glyph.stamp) return true;
    if (glyph.slot >= m->slots.size() || m->slots[glyph.slot].stamp != glyph.stamp) return false;
    m->slots[glyph.slot].used = m->frame;
    return true;
}

i32 Atlas::font(const std::string& name) {
    if (!m->fontsScanned) m->scanFonts();
    if (m->fonts.empty()) return -1;
    for (size_t i = 0; i < m->fonts.size(); ++i)
        if (m->fonts[i].name == name) return static_cast<i32>(i);
    return 0;
}

const FontMetrics& Atlas::metrics(i32 font) {
    if (font < 0 || font >= static_cast<i32>(m->fonts.size())) return m->defaultMetrics;
    return m->fonts[static_cast<size_t>(font)].metrics;
}

Glyph Atlas::glyph(i32& font, u32 codepoint) {
    if (font < 0 || font >= static_cast<i32>(m->fonts.size())) return m->none;
    const FoundGlyph f = m->find(font, codepoint);
    font = f.font;
    const u64 key = (static_cast<u64>(f.font) << 32) | codepoint;
    if (const auto it = m->glyphs.find(key); it != m->glyphs.end()) {
        use(it->second);
        return it->second;
    }
    FontFile& file = m->fonts[static_cast<size_t>(f.font)];
    Glyph baked;
    f32 box[4];
    if (f.index && file.tables.colored() && file.tables.box(file.info, static_cast<u32>(f.index), box)) {
        int advance = 0, side = 0;
        stbtt_GetGlyphHMetrics(&file.info, f.index, &advance, &side);
        baked.valid = baked.color = true;
        baked.advance = static_cast<f32>(advance) * file.scale / kBakePixels;
        baked.x0 = box[0], baked.y0 = box[1], baked.x1 = box[2], baked.y1 = box[3];
    } else baked = m->bake(file, f.index, key); // .notdef if missing
    m->glyphs[key] = baked;
    return baked;
}

bool Atlas::has(i32 font, u32 codepoint) { return font >= 0 && font < static_cast<i32>(m->fonts.size()) && m->find(font, codepoint).index != 0; }

ImageInfo Atlas::colorGlyph(i32 font, u32 codepoint, f32 pixels) {
    if (!m->host || font < 0 || font >= static_cast<i32>(m->fonts.size()) || !(pixels > 0.0f)) return m->noImage;
    const Glyph g = glyph(font, codepoint);
    if (!g.color) return m->noImage;
    FontFile& file = m->fonts[static_cast<size_t>(font)];
    const int index = m->find(font, codepoint).index;
    const f32 less = std::min(1.0f, static_cast<f32>(kMostVectorPixels) / (std::max(g.x1 - g.x0, g.y1 - g.y0) * pixels));
    const auto whole = [&](f32 em) { return std::max(1u, static_cast<u32>(std::ceil(em * pixels * less - 0.01f))); };
    u32 w = whole(g.x1 - g.x0), h = whole(g.y1 - g.y0);
    const u64 name[2] = {file.time, static_cast<u64>(static_cast<u32>(index))};
    const u64 thing = hashBytes(name, sizeof(name), hashBytes(file.path.data(), file.path.size()));
    settle(thing, w, h);
    const u64 key = sizeKey(thing, w, h);
    ImageInfo out;
    if (made(key, out)) return out;
    std::vector<u8> rgba;
    if (!file.tables.draw(file.info, *m->host, static_cast<u32>(index), w, h, rgba)) {
        w = h = 1;
        rgba.assign(4, 0); // a broken picture: nothing, and not asked for again each frame
    }
    return add(key, w, h, rgba);
}

u32 Atlas::sequence(i32& font, const u32* codepoints, size_t count, size_t& used) {
    if (font < 0 || font >= static_cast<i32>(m->fonts.size()) || count < 2) return 0;
    const FoundGlyph first = m->find(font, codepoints[0]);
    if (!first.index) return 0;
    FontFile& file = m->fonts[static_cast<size_t>(first.font)];
    constexpr size_t kMost = 16;
    u32 glyphs[kMost];
    size_t from[kMost + 1]; // the code points before each glyph
    size_t n = 0;
    for (size_t i = 0; i < count && n < kMost; ++i) {
        const int index = i ? stbtt_FindGlyphIndex(&file.info, static_cast<int>(codepoints[i])) : first.index;
        if (!index && codepoints[i] == 0xFE0F) continue; // "as a picture": most fonts leave it out
        if (!index) break;
        from[n] = i, glyphs[n++] = static_cast<u32>(index);
    }
    from[n] = n ? from[n - 1] + 1 : 0;
    size_t glyphsUsed = 0;
    const u32 made = file.tables.ligature(glyphs, n, glyphsUsed);
    if (!made) return 0;
    used = from[glyphsUsed];
    font = first.font;
    return kGlyphCode | made;
}

f32 Atlas::kerning(i32 font, u32 a, u32 b) {
    if (font < 0 || font >= static_cast<i32>(m->fonts.size()) || ((a | b) & kGlyphCode)) return 0.0f;
    constexpr size_t kMostKept = 1u << 16;
    if (m->kernings.size() >= kMostKept) m->kernings.clear();
    const auto [it, isNew] = m->kernings.try_emplace((static_cast<u64>(font) << 42) | (static_cast<u64>(a & 0x1FFFFFu) << 21) | (b & 0x1FFFFFu));
    if (isNew) {
        FontFile& f = m->fonts[static_cast<size_t>(font)];
        it->second = static_cast<f32>(stbtt_GetCodepointKernAdvance(&f.info, static_cast<int>(a), static_cast<int>(b))) * f.scale / kBakePixels;
    }
    return it->second;
}

f32 Atlas::sdfUnitsPerPixel() const { return 255.0f / kDistScale; }

ImageInfo Atlas::image(const std::string& assetPath) {
    if (const auto it = m->images.find(assetPath); it != m->images.end()) {
        it->second.used = m->frame;
        return it->second.info;
    }
    if (!m->host) return m->noImage;
    if (isSvg(assetPath)) {
        const VectorFile& f = m->vectorFile(assetPath);
        return f.valid ? picture(assetPath, f.image.width, f.image.height) : m->noImage;
    }
    Image img;
    img.used = m->frame;
    Host& host = *m->host;
    img.time = host.fileTime(assetPath);
    std::string bytes;
    u32 w = 0, h = 0;
    std::vector<u8> pixels;
    if (!host.readFile(assetPath, bytes) || !host.decodeImage(bytes, w, h, pixels)) {
        host.log(LogLevel::Warn, "UI: cannot load image assets/" + assetPath);
    } else if (!m->upload(img, w, h, pixels)) {
        host.log(LogLevel::Warn, "UI: image larger than the atlas - assets/" + assetPath + " is not shown");
    }
    const ImageInfo info = img.info;
    m->images[assetPath] = std::move(img);
    return info;
}

bool Atlas::made(u64 key, ImageInfo& out) {
    const auto it = m->images.find(madeName(key));
    if (it == m->images.end()) return false;
    it->second.used = m->frame;
    out = it->second.info;
    return true;
}

ImageInfo Atlas::add(u64 key, u32 w, u32 h, std::vector<u8>& rgba) {
    if (!m->host || w == 0 || h == 0 || rgba.size() < static_cast<size_t>(w) * h * 4) return m->noImage;
    Image img;
    img.used = m->frame;
    if (!m->upload(img, w, h, rgba)) return m->noImage;
    const ImageInfo info = img.info;
    m->images[madeName(key)] = std::move(img);
    return info;
}

void Atlas::settle(u64 thing, u32& w, u32& h) {
    constexpr size_t kMostThings = 4096; // a stroke of a box that grows is a new thing each frame
    if (m->sizes.size() >= kMostThings) m->sizes.clear();
    std::vector<Size>& sizes = m->sizes[thing];
    Size* wanted = nullptr;
    const Size* near = nullptr;
    f32 nearest = 2.0f; // times larger or smaller at most
    ImageInfo info;
    for (Size& s : sizes) {
        if (s.w == w && s.h == h) {
            wanted = &s;
            continue;
        }
        if (!s.drawn) continue;
        const f32 a = static_cast<f32>(s.w) / static_cast<f32>(w), b = static_cast<f32>(s.h) / static_cast<f32>(h);
        const f32 off = std::max({a, b, 1.0f / a, 1.0f / b});
        if (off < nearest && made(sizeKey(thing, s.w, s.h), info)) nearest = off, near = &s;
    }
    if (wanted && (wanted->drawn || wanted->asked + 1 >= m->frame)) near = nullptr; // it stays this size
    const u32 useW = near ? near->w : w, useH = near ? near->h : h;
    if (!wanted) {
        constexpr size_t kMostSizes = 16; // the one asked for least lately goes
        if (sizes.size() >= kMostSizes)
            sizes.erase(std::min_element(sizes.begin(), sizes.end(), [](const Size& a, const Size& b) { return a.asked < b.asked; }));
        sizes.push_back({w, h, 0, false});
        wanted = &sizes.back();
    }
    wanted->asked = m->frame;
    if (!near) wanted->drawn = true;
    w = useW, h = useH;
}

ImageInfo Atlas::picture(const std::string& assetPath, f32 w, f32 h) {
    if (!isSvg(assetPath) || !m->host) return image(assetPath);
    const VectorFile& f = m->vectorFile(assetPath);
    if (!f.valid) return m->noImage;
    const auto whole = [](f32 v) { return std::max(1u, static_cast<u32>(std::lround(std::min(v, 1e6f)))); };
    ImageInfo out;
    out.valid = true, out.width = whole(f.image.width), out.height = whole(f.image.height);
    if (w <= 0.0f || h <= 0.0f) return out;
    const f32 less = std::min(1.0f, static_cast<f32>(kMostVectorPixels) / std::max(w, h));
    u32 pw = whole(w * less), ph = whole(h * less);
    settle(f.thing, pw, ph);
    const u64 key = sizeKey(f.thing, pw, ph);
    ImageInfo drawn;
    if (!made(key, drawn)) {
        std::vector<u8> pixels;
        drawVector(f.image, pw, ph, pixels);
        drawn = add(key, pw, ph, pixels);
        if (!drawn.valid) return drawn;
    }
    drawn.width = out.width, drawn.height = out.height; // slices and "size hug" count in its own units
    return drawn;
}

void Atlas::reloadChanged() {
    if (!m->host) return;
    Host& host = *m->host;
    bool fontsChanged = false;
    for (FontFile& f : m->fonts)
        if (host.fileTime(f.path) != f.time) fontsChanged = true;
    if (fontsChanged) {
        host.log(LogLevel::Info, "UI: fonts changed - reloading");
        m->scanFonts();
        m->resetGlyphs();
    }
    for (auto it = m->images.begin(); it != m->images.end();) {
        if (it->first[0] == '\x01' || host.fileTime(it->first) == it->second.time) {
            ++it;
            continue;
        }
        if (it->second.placed) m->imageShelves.release(it->second.x, it->second.y); // reread on next use
        it = m->images.erase(it);
    }
    for (auto it = m->vectors.begin(); it != m->vectors.end();) it = host.fileTime(it->first) == it->second.time ? std::next(it) : m->vectors.erase(it);
}

u32 Atlas::glyphCount() const { return static_cast<u32>(m->glyphs.size()); }
u32 Atlas::rebuilds() const { return m->rebuilds; }
f32 Atlas::used(AtlasKind atlas) const { return (atlas == AtlasKind::Glyphs ? m->glyphShelves : m->imageShelves).used(); }

} // namespace mkui
