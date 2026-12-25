#include "mkui/Atlas.h"

#include "mkui/Host.h"

#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstring>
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
    std::unordered_map<std::string, Image> images; // by asset path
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
        for (const std::string& file : files) {
            FontFile f;
            f.name = file.substr(0, file.size() - 4);
            f.path = "fonts/" + file;
            if (!loadFont(f)) continue;
            fonts.push_back(std::move(f));
        }
        if (fonts.empty()) host->log(LogLevel::Warn, "UI: no fonts in assets/fonts - text is not drawn");
    }

    bool loadFont(FontFile& f) {
        std::string bytes;
        if (!host->readFile(f.path, bytes)) return false;
        f.data.assign(bytes.begin(), bytes.end());
        f.time = host->fileTime(f.path);
        const int offset = stbtt_GetFontOffsetForIndex(f.data.data(), 0);
        if (offset < 0 || !stbtt_InitFont(&f.info, f.data.data(), offset)) {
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
    const auto [seen, isNew] = m->found.try_emplace((static_cast<u64>(font) << 32) | codepoint);
    FoundGlyph& f = seen->second;
    if (isNew) {
        f.font = font;
        f.index = stbtt_FindGlyphIndex(&m->fonts[static_cast<size_t>(font)].info, static_cast<int>(codepoint));
        for (size_t i = 0; f.index == 0 && i < m->fonts.size(); ++i) { // in other fonts
            f.index = stbtt_FindGlyphIndex(&m->fonts[i].info, static_cast<int>(codepoint));
            if (f.index) f.font = static_cast<i32>(i);
        }
    }
    font = f.font;
    const u64 key = (static_cast<u64>(f.font) << 32) | codepoint;
    if (const auto it = m->glyphs.find(key); it != m->glyphs.end()) {
        use(it->second);
        return it->second;
    }
    const Glyph baked = m->bake(m->fonts[static_cast<size_t>(f.font)], f.index, key); // .notdef if missing
    m->glyphs[key] = baked;
    return baked;
}

f32 Atlas::kerning(i32 font, u32 a, u32 b) {
    if (font < 0 || font >= static_cast<i32>(m->fonts.size())) return 0.0f;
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
    Image img;
    img.used = m->frame;
    Host& host = *m->host;
    img.time = host.fileTime(assetPath);
    std::string bytes;
    u32 w = 0, h = 0;
    std::vector<u8> pixels;
    if (!host.readFile(assetPath, bytes) || !host.decodeImage(bytes, w, h, pixels)) {
        host.log(LogLevel::Warn, "UI: cannot load image assets/" + assetPath);
    } else {
        // One texel of border around each image repeats its edge texels (as clamp-to-edge would): bilinear filtering at the
        // quad's edge then reads the image itself, not the transparent black gap between atlas neighbours (a dark line along
        // edges that end in solid colour, such as a picture cut into bands)
        const u32 pw = w + 2, ph = h + 2;
        u32 x = 0, y = 0;
        const bool fits = pw < kSize && ph < kSize;
        bool placed = fits && m->placeImage(pw, ph, x, y);
        if (fits && !placed) {
            // This frame's pictures alone fill it: start the image atlas over. Images still in use are read again on their next
            // draw; System::render sees rebuilds() change and draws the frame once more.
            host.log(LogLevel::Warn, "UI: image atlas full (" + std::to_string(m->images.size()) + " images in one frame) - rebuilding");
            ++m->rebuilds;
            m->imageShelves.clear();
            m->images.clear();
            placed = m->imageShelves.place(pw, ph, x, y);
        }
        if (placed) {
            bleedEdges(pixels, w, h);
            const std::vector<u8> padded = extrudeEdges(pixels, w, h);
            host.uploadAtlas(AtlasKind::Images, x, y, pw, ph, padded.data());
            img.placed = true;
            img.x = x, img.y = y;
            img.info = {true, w, h, static_cast<f32>(x + 1) / kSize, static_cast<f32>(y + 1) / kSize, static_cast<f32>(x + 1 + w) / kSize,
                        static_cast<f32>(y + 1 + h) / kSize};
        } else {
            host.log(LogLevel::Warn, "UI: image larger than the atlas - assets/" + assetPath + " is not shown");
        }
    }
    const ImageInfo info = img.info;
    m->images[assetPath] = std::move(img);
    return info;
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
        if (host.fileTime(it->first) == it->second.time) {
            ++it;
            continue;
        }
        if (it->second.placed) m->imageShelves.release(it->second.x, it->second.y); // reread on next use
        it = m->images.erase(it);
    }
}

u32 Atlas::glyphCount() const { return static_cast<u32>(m->glyphs.size()); }
u32 Atlas::rebuilds() const { return m->rebuilds; }

} // namespace mkui
