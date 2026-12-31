#include "mkui/Atlas.h"

#include "Shaping.h"

#include "FontTables.h"

#include "mkui/Host.h"
#include "mkui/Vector.h"

#include "stb_truetype.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace mkui {
namespace {

constexpr u32 kSize = kAtlasSize;
constexpr f32 kOnEdge = 128.0f;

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
class ShelfPage {
public:
    u64 used() const { // pixels
        u64 pixels = 0;
        for (const Shelf& s : shelves)
            for (const Span& span : s.spans)
                if (span.used) pixels += static_cast<u64>(span.w) * s.height;
        return pixels;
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

// The pages of an atlas. x counts on over the pages: page p starts at p * kSize
struct Shelves {
    std::vector<ShelfPage> pages = std::vector<ShelfPage>(1);

    void clear() { pages.assign(1, {}); }
    bool place(u32 w, u32 h, u32& x, u32& y) {
        for (size_t p = 0; p < pages.size(); ++p)
            if (pages[p].place(w, h, x, y)) return x += static_cast<u32>(p) * kSize, true;
        return false;
    }
    bool grow(u32 most) { return pages.size() < most ? (pages.emplace_back(), true) : false; }
    void release(u32 x, u32 y) { pages[x / kSize].release(x % kSize, y); }
    f32 used(u32 most) const {
        u64 pixels = 0;
        for (const ShelfPage& p : pages) pixels += p.used();
        return static_cast<f32>(static_cast<f64>(pixels) / (static_cast<f64>(kSize) * kSize * std::max<size_t>(most, pages.size())));
    }
};
// Atlas coordinates of a region: the page is the whole part of u
struct Region {
    f32 u0, v0, u1, v1;
    Region(u32 x, u32 y, u32 w, u32 h) {
        const f32 page = static_cast<f32>(x / kSize), left = static_cast<f32>(x % kSize);
        u0 = page + left / kSize, v0 = static_cast<f32>(y) / kSize;
        u1 = page + (left + static_cast<f32>(w)) / kSize, v1 = static_cast<f32>(y + h) / kSize;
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
    std::shared_ptr<void> shaper; // HarfBuzz's view of data, made when first needed
};

struct Image {
    u64 time = 0;
    ImageInfo info;
    bool placed = false; // has a region at x, y
    u32 x = 0, y = 0;
    u32 used = 0; // the last frame that drew it
    bool ahead = false; // loaded before anything drew it: it keeps its place while the host has another page
};

constexpr size_t kMostUploaded = 4u << 20; // bytes a frame, more only for a single picture: a host has a few MB a frame for all it sends to the GPU
constexpr size_t kMostLoads = 8; // decoded or being decoded at a time: they wait in memory for their upload

struct ImageLoad { // of a picture, shared with its job
    enum State : int { Waiting, Running, Done };
    std::string path;
    u64 time = 0;
    u32 w = 0, h = 0;
    std::vector<u8> padded; // what goes into the atlas
    bool decoded = false;
    u32 wanted = 0;         // the last frame that would have drawn it, 0: only asked for ahead
    bool sent = false;      // a job has it, or it was refused one (here)
    bool here = false;      // no job took it
    bool whenDrawn = false; // no room for it without what is on the screen: its first use makes some
    u32 sizeW = 0, sizeH = 0; // Host::imageSize
    std::atomic<int> state{Waiting};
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

constexpr std::string_view kLive = "live:"; // pictures of setLive: no files
bool isLive(const std::string& path) { return path.compare(0, kLive.size(), kLive) == 0; }

struct LivePicture {
    u32 w = 0, h = 0;
    std::vector<u8> padded; // kept: the atlas may give its place to another
};

constexpr u32 kMostVectorPixels = 1020; // a side; larger ones are stretched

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
    u32 large = 0; // sized(): the pixels it takes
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
    std::vector<std::string> order; // setFontOrder
    std::vector<size_t> search;     // every font: those of `order`, then the others by name
    std::unordered_map<u64, Glyph> glyphs;
    std::vector<GlyphSlot> slots;
    std::vector<u32> freeSlots;
    std::unordered_map<u64, FoundGlyph> found; // font and code point -> where the glyph is (searching the fonts' tables is slow)
    std::unordered_map<u64, f32> kernings;     // font and two code points -> per em
    Shelves glyphShelves, imageShelves;
    std::unordered_map<std::string, Image> images; // by asset path, or madeName
    std::unordered_map<std::string, VectorFile> vectors;
    std::unordered_map<std::string, LivePicture> live; // by "live:<name>"
    bool streaming = false;
    std::vector<std::shared_ptr<ImageLoad>> loads; // in the order asked for
    std::unordered_set<std::string> atOnce; // pictures that lost their region while they were shown: not to be missing for a frame
    std::unordered_map<u64, std::vector<Size>> sizes; // settle()
    Glyph none;
    ImageInfo noImage;
    FontMetrics defaultMetrics;
    u32 rebuilds = 0; // image atlas clears + glyph rebakes (System::render redraws a frame that saw one)
    u32 frame = 1, lastStamp = 0;
    u64 largeNow = 0; // pixels of the large letters this frame has drawn (sized)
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
        sortSearch();
    }

    void sortSearch() {
        search.clear();
        const auto add = [&](size_t i) {
            if (std::find(search.begin(), search.end(), i) == search.end()) search.push_back(i);
        };
        for (const std::string& name : order)
            for (size_t i = 0; i < fonts.size(); ++i)
                if (fonts[i].name == name) add(i);
        for (size_t i = 0; i < fonts.size(); ++i) add(i);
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
        for (size_t k = 0; f.index == 0 && k < search.size(); ++k) { // in other fonts
            const size_t i = search[k];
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
        largeNow = 0;
    }
    u32 pagesOf(AtlasKind kind) const { return host ? std::clamp(host->atlasPages(kind), 1u, kMaxAtlasPages) : 1u; }

    // Room for a glyph: what hasn't been drawn for the longest time makes place, never something this frame has drawn (its quads are out).
    // Then a page more. false: this frame's glyphs alone fill the atlas
    bool placeGlyph(u32 w, u32 h, u32& x, u32& y) {
        if (w >= kSize || h >= kSize) return false;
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
        return glyphShelves.grow(pagesOf(AtlasKind::Glyphs)) && glyphShelves.place(w, h, x, y);
    }
    bool onScreen(const Image& i) const { return i.used + 1 >= frame; }
    // ahead: for a picture nothing draws yet, which takes no place from what is on the screen
    bool placeImage(u32 w, u32 h, u32& x, u32& y, bool ahead = false) {
        for (;;) {
            if (imageShelves.place(w, h, x, y)) return true;
            const auto oldest = [&](bool loadedAhead) {
                auto old = images.end();
                for (auto it = images.begin(); it != images.end(); ++it)
                    if (it->second.placed && it->second.ahead == loadedAhead && it->second.used != frame && !(ahead && onScreen(it->second)) &&
                        (old == images.end() || it->second.used < old->second.used))
                        old = it;
                return old;
            };
            auto old = oldest(false);
            if (old == images.end()) {
                if (imageShelves.grow(pagesOf(AtlasKind::Images))) return imageShelves.place(w, h, x, y);
                if (old = oldest(true); old == images.end()) return false;
            }
            imageShelves.release(old->second.x, old->second.y);
            if (streaming && onScreen(old->second)) atOnce.insert(old->first);
            images.erase(old);
        }
    }

    // One texel of border around each image repeats its edge texels (as clamp-to-edge would): bilinear filtering at the
    // quad's edge then reads the image itself, not the transparent black gap between atlas neighbours (a dark line along
    // edges that end in solid colour, such as a picture cut into bands)
    static std::vector<u8> paddedOf(std::vector<u8>& pixels, u32 w, u32 h) {
        bleedEdges(pixels, w, h);
        return extrudeEdges(pixels, w, h);
    }

    // Puts pixels into the image atlas for img. false: larger than the atlas
    bool upload(Image& img, u32 w, u32 h, std::vector<u8>& pixels) { return w + 2 < kSize && h + 2 < kSize && uploadPadded(img, w, h, paddedOf(pixels, w, h)); }

    void show(Image& img, u32 w, u32 h, u32 x, u32 y, const std::vector<u8>& padded) {
        host->uploadAtlas(AtlasKind::Images, x, y, w + 2, h + 2, padded.data());
        img.placed = true;
        img.x = x, img.y = y;
        const Region at(x + 1, y + 1, w, h);
        img.info = {true, w, h, at.u0, at.v0, at.u1, at.v1};
    }

    bool uploadPadded(Image& img, u32 w, u32 h, const std::vector<u8>& padded) {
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
            if (streaming)
                for (const auto& [path, i] : images)
                    if (path[0] != '\x01') atOnce.insert(path);
            images.clear();
            placed = imageShelves.place(pw, ph, x, y);
        }
        if (!placed) return false;
        show(img, w, h, x, y, padded);
        return true;
    }

    // ---- Pictures that load beside the game

    static void decode(Host& host, ImageLoad& l) { // any thread
        std::vector<u8> pixels;
        l.decoded = host.loadImage(l.path, l.w, l.h, pixels);
        if (l.decoded && l.w + 2 < kSize && l.h + 2 < kSize) l.padded = paddedOf(pixels, l.w, l.h);
    }

    // Here and now, or when its job is done with it
    void finish(ImageLoad& l) const {
        int state = ImageLoad::Waiting;
        if (l.state.compare_exchange_strong(state, ImageLoad::Running)) { // a job that comes later finds nothing to do
            decode(*host, l);
            l.state = ImageLoad::Done;
            return;
        }
        while (l.state.load(std::memory_order_acquire) != ImageLoad::Done) std::this_thread::sleep_for(std::chrono::microseconds(100));
    }

    void dropLoads() {
        for (const auto& l : loads) {
            int state = ImageLoad::Waiting;
            if (!l->state.compare_exchange_strong(state, ImageLoad::Done)) finish(*l); // the host may be gone after this
        }
        loads.clear();
        atOnce.clear();
    }

    std::vector<std::shared_ptr<ImageLoad>>::iterator loadOf(const std::string& path) {
        return std::find_if(loads.begin(), loads.end(), [&](const auto& l) { return l->path == path; });
    }

    void start(const std::string& path, bool draws) {
        loads.push_back(std::make_shared<ImageLoad>());
        loads.back()->path = path;
        loads.back()->wanted = draws ? frame : 0;
        loads.back()->time = host->fileTime(path);
        sendLoads();
    }

    void sendLoads() {
        size_t busy = 0;
        for (const auto& l : loads) busy += l->sent && !l->whenDrawn;
        for (const bool ahead : {false, true}) // what is to be seen comes first
            for (size_t i = 0; i < loads.size() && busy < kMostLoads; ++i) {
                const std::shared_ptr<ImageLoad> l = loads[i];
                if (l->sent || (l->wanted == 0) != ahead) continue;
                l->sent = true;
                ++busy;
                l->here = !host->runJob([l, h = host] {
                    int state = ImageLoad::Waiting;
                    if (!l->state.compare_exchange_strong(state, ImageLoad::Running)) return; // the host may be gone
                    decode(*h, *l);
                    l->state.store(ImageLoad::Done, std::memory_order_release);
                });
            }
    }

    // A finished one takes its place among the images. ahead: only if there is room beside what is on the screen. Without room it waits for
    // its next use, and one that nothing draws is given up
    bool publish(size_t at, bool ahead) {
        const std::shared_ptr<ImageLoad> l = loads[at];
        Image img;
        img.time = l->time;
        img.used = frame;
        img.ahead = ahead && l->wanted == 0;
        if (!l->decoded) host->log(LogLevel::Warn, "UI: cannot load image assets/" + l->path);
        else if (l->padded.empty()) host->log(LogLevel::Warn, "UI: image larger than the atlas - assets/" + l->path + " is not shown");
        else if (u32 x = 0, y = 0; !ahead) uploadPadded(img, l->w, l->h, l->padded);
        else if (placeImage(l->w + 2, l->h + 2, x, y, true)) show(img, l->w, l->h, x, y, l->padded);
        else if (l->wanted + 2 >= frame && l->wanted > 0) return !(l->whenDrawn = true);
        else return loads.erase(loads.begin() + static_cast<std::ptrdiff_t>(at)), true;
        images[l->path] = std::move(img);
        loads.erase(loads.begin() + static_cast<std::ptrdiff_t>(at));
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
    static void flatten(const stbtt_vertex* v, int count, f32 scale, int finer, std::vector<f32>& seg) {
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
                const int steps = 8 * finer;
                for (int k = 1; k <= steps; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(steps), u = 1.0f - t;
                    line(u * u * sx + 2 * u * t * cx + t * t * x, u * u * sy + 2 * u * t * cy + t * t * y);
                }
            } else if (v[i].type == STBTT_vcubic) {
                const f32 c0x = static_cast<f32>(v[i].cx) * scale, c0y = -static_cast<f32>(v[i].cy) * scale;
                const f32 c1x = static_cast<f32>(v[i].cx1) * scale, c1y = -static_cast<f32>(v[i].cy1) * scale;
                const f32 sx = px, sy = py;
                const int steps = 10 * finer;
                for (int k = 1; k <= steps; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(steps), u = 1.0f - t;
                    line(u * u * u * sx + 3 * u * u * t * c0x + 3 * u * t * t * c1x + t * t * t * x,
                         u * u * u * sy + 3 * u * u * t * c0y + 3 * u * t * t * c1y + t * t * t * y);
                }
            }
        }
    }

    // level: baked at kBakePixels times 2 to the level; wide: the padding is kSdfPadding times 2 to that. false: no room without clearing the
    // atlas, which only level 0 does
    bool bake(FontFile& f, int glyphIndex, u64 key, u32 level, u32 wide, Glyph& g) {
        g.valid = true;
        const f32 pixels = kBakePixels * static_cast<f32>(1u << level), em = 1.0f / pixels, scale = f.scale * static_cast<f32>(1u << level);
        const int padding = kSdfPadding << wide;
        const f32 perPixel = kOnEdge / static_cast<f32>(padding); // SDF value per baked pixel
        int advance = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&f.info, glyphIndex, &advance, &lsb);
        g.advance = static_cast<f32>(advance) * scale * em;
        if (f.onlyPictures) return true;
        stbtt_vertex* verts = nullptr;
        const int count = stbtt_GetGlyphShape(&f.info, glyphIndex, &verts);
        if (count <= 0) return true; // empty glyph (space)
        std::vector<f32> seg;
        flatten(verts, count, scale, level > 0 ? 2 : 1, seg);
        stbtt_FreeShape(&f.info, verts);
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        stbtt_GetGlyphBitmapBox(&f.info, glyphIndex, scale, scale, &ix0, &iy0, &ix1, &iy1);
        if (ix1 <= ix0 || iy1 <= iy0) return true;
        const int xoff = ix0 - padding, yoff = iy0 - padding;
        const int w = ix1 - ix0 + padding * 2, h = iy1 - iy0 + padding * 2;
        // One empty texel on every side: a region that is used again has another glyph's texels around it
        const u32 pw = static_cast<u32>(w) + 2, ph = static_cast<u32>(h) + 2;
        u32 ax = 0, ay = 0;
        if (level > 0) { // drawn smaller when there is no room: it must not cost the letters of ordinary size theirs
            const u64 area = static_cast<u64>(pw + 1) * (ph + 1);
            if ((largeNow + area) * 2 > static_cast<u64>(kSize) * kSize * pagesOf(AtlasKind::Glyphs) || !placeGlyph(pw, ph, ax, ay)) return false;
            largeNow += area;
        }
        const size_t columns = static_cast<size_t>(w), rows = static_cast<size_t>(h);
        const f32 maxDist = static_cast<f32>(padding) + 1.0f;
        std::vector<f32> best(columns * rows, maxDist * maxDist); // squared distance to the nearest edge
        std::vector<int> turns((columns + 1) * rows, 0);          // where the winding number changes along a row
        const auto rowOf = [&](f32 y) { return static_cast<int>(std::floor(y - 0.5f)) - yoff; };
        for (size_t i = 0; i + 3 < seg.size(); i += 4) {
            const f32 ax0 = seg[i], ay0 = seg[i + 1], bx0 = seg[i + 2], by0 = seg[i + 3];
            const f32 dx = bx0 - ax0, dy = by0 - ay0, len2 = dx * dx + dy * dy;
            // Nearest distance, for the pixels it can be the nearest of
            const int left = std::max(static_cast<int>(std::floor(std::min(ax0, bx0) - maxDist - 0.5f)) - xoff, 0);
            const int right = std::min(static_cast<int>(std::ceil(std::max(ax0, bx0) + maxDist - 0.5f)) - xoff, w - 1);
            const int above = std::max(rowOf(std::min(ay0, by0) - maxDist), 0), below = std::min(rowOf(std::max(ay0, by0) + maxDist) + 1, h - 1);
            for (int y = above; y <= below; ++y) {
                const f32 py = static_cast<f32>(y + yoff) + 0.5f;
                f32* row = &best[static_cast<size_t>(y) * columns];
                for (int x = left; x <= right; ++x) {
                    const f32 px = static_cast<f32>(x + xoff) + 0.5f;
                    const f32 t = len2 > 0 ? std::clamp(((px - ax0) * dx + (py - ay0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
                    const f32 qx = ax0 + dx * t - px, qy = ay0 + dy * t - py;
                    row[x] = std::min(row[x], qx * qx + qy * qy);
                }
            }
            // Winding number (nonzero inside): an edge counts for every pixel on its left
            for (int y = std::max(rowOf(std::min(ay0, by0)), 0); y <= std::min(rowOf(std::max(ay0, by0)) + 1, h - 1); ++y) {
                const f32 py = static_cast<f32>(y + yoff) + 0.5f;
                const bool down = ay0 <= py && by0 > py, up = ay0 > py && by0 <= py;
                if (!down && !up) continue;
                const auto counts = [&](int x) {
                    const f32 side = dx * (py - ay0) - (static_cast<f32>(x + xoff) + 0.5f - ax0) * dy;
                    return down ? side > 0 : side < 0;
                };
                int from = 0, to = w; // the first pixel it doesn't count for
                while (from < to) {
                    const int middle = (from + to) / 2;
                    if (counts(middle)) from = middle + 1;
                    else to = middle;
                }
                int* row = &turns[static_cast<size_t>(y) * (columns + 1)];
                const int by = down ? 1 : -1;
                row[0] += by, row[from] -= by;
            }
        }
        std::vector<u8> sdf(static_cast<size_t>(pw) * ph, 0);
        for (size_t y = 0; y < rows; ++y) {
            int winding = 0;
            for (size_t x = 0; x < columns; ++x) {
                winding += turns[y * (columns + 1) + x];
                const f32 dist = std::sqrt(best[y * columns + x]) * (winding != 0 ? 1.0f : -1.0f);
                sdf[(y + 1) * pw + x + 1] = static_cast<u8>(std::clamp(kOnEdge + dist * perPixel, 0.0f, 255.0f));
            }
        }
        if (level == 0 && !placeGlyph(pw, ph, ax, ay)) {
            if (host) host->log(LogLevel::Warn, "UI: glyph atlas full (" + std::to_string(glyphs.size()) + " glyphs in one frame) - rebaking");
            resetGlyphs();
            if (!glyphShelves.place(pw, ph, ax, ay)) return true; // larger than the atlas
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
        slots[g.slot] = {ax, ay, frame, g.stamp, key, level > 0 ? (pw + 1) * (ph + 1) : 0u};
        g.x0 = static_cast<f32>(xoff) * em;
        g.y0 = static_cast<f32>(yoff) * em;
        g.x1 = static_cast<f32>(xoff + w) * em;
        g.y1 = static_cast<f32>(yoff + h) * em;
        g.sdfPerEm = 255.0f / perPixel * em;
        const Region at(ax + 1, ay + 1, static_cast<u32>(w), static_cast<u32>(h));
        g.u0 = at.u0, g.v0 = at.v0, g.u1 = at.u1, g.v1 = at.v1;
        return true;
    }
};

Atlas::Atlas() : m(new Impl()) {}
Atlas::~Atlas() {
    m->dropLoads();
    delete m;
}

void Atlas::setHost(Host* host) {
    m->dropLoads(); // with the old host
    m->host = host;
    m->fontsScanned = false;
    m->resetGlyphs(); // a new host's atlas is empty
    m->imageShelves.clear();
    m->images.clear();
    m->vectors.clear();
    m->sizes.clear();
}

void Atlas::beginFrame() { ++m->frame, m->largeNow = 0; }

bool Atlas::use(const Glyph& glyph) {
    if (!glyph.stamp) return true;
    if (glyph.slot >= m->slots.size() || m->slots[glyph.slot].stamp != glyph.stamp) return false;
    GlyphSlot& slot = m->slots[glyph.slot];
    if (slot.used != m->frame) m->largeNow += slot.large;
    slot.used = m->frame;
    return true;
}

i32 Atlas::font(const std::string& name) {
    if (!m->fontsScanned) m->scanFonts();
    if (m->fonts.empty()) return -1;
    for (size_t i = 0; i < m->fonts.size(); ++i)
        if (m->fonts[i].name == name) return static_cast<i32>(i);
    return static_cast<i32>(m->search[0]);
}

bool Atlas::setFontOrder(const std::vector<std::string>& names) {
    if (names == m->order) return false;
    m->order = names;
    if (!m->fontsScanned) return true;
    m->sortSearch();
    m->found.clear(); // the glyphs themselves are kept by the font they are from
    return true;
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
    } else m->bake(file, f.index, key, 0, 0, baked); // .notdef if missing
    m->glyphs[key] = baked;
    return baked;
}

Glyph Atlas::sized(i32 font, u32 codepoint, f32 pixels, f32 reach) {
    constexpr u32 kLevels = 3;
    u32 level = 0;
    while (level < kLevels && pixels > kLargeText * static_cast<f32>(1u << level)) ++level;
    if (font >= 0 && font < static_cast<i32>(m->fonts.size()) && !m->fonts[static_cast<size_t>(font)].onlyPictures)
        for (; level > 0; --level) {
            u32 wide = 0; // the narrowest padding that holds it: the distances in it are finer
            while (wide < level && reach * kBakePixels * static_cast<f32>(1u << level) > static_cast<f32>(kSdfPadding << wide) * 0.9f) ++wide;
            const FoundGlyph f = m->find(font, codepoint);
            const u64 key = (static_cast<u64>(level) << 62) | (static_cast<u64>(wide) << 60) | (static_cast<u64>(f.font) << 32) | codepoint;
            if (const auto it = m->glyphs.find(key); it != m->glyphs.end()) {
                use(it->second);
                return it->second;
            }
            Glyph baked;
            if (!m->bake(m->fonts[static_cast<size_t>(f.font)], f.index, key, level, wide, baked)) continue;
            m->glyphs[key] = baked;
            return baked;
        }
    return glyph(font, codepoint);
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

bool Atlas::shapes() { return shapingBuilt(); }

i32 Atlas::fontWith(i32 font, u32 codepoint) {
    if (font < 0 || font >= static_cast<i32>(m->fonts.size())) return font;
    return m->find(font, codepoint).font;
}

bool Atlas::shape(i32 font, const u32* codepoints, size_t count, std::vector<ShapedPiece>& out) {
    out.clear();
    if (!shapingBuilt() || font < 0 || font >= static_cast<i32>(m->fonts.size())) return false;
    FontFile& file = m->fonts[static_cast<size_t>(font)];
    if (!file.shaper) file.shaper = openShaper(file.data.data(), file.data.size(), stbtt_GetFontOffsetForIndex(file.data.data(), 0));
    if (!file.shaper) return false;
    shapeWith(file.shaper.get(), codepoints, count, out);
    return !out.empty();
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

ImageInfo Atlas::image(const std::string& assetPath) {
    if (const auto it = m->images.find(assetPath); it != m->images.end()) {
        it->second.used = m->frame;
        it->second.ahead = false;
        return it->second.info;
    }
    if (!m->host) return m->noImage;
    if (isLive(assetPath)) {
        auto it = m->live.find(assetPath);
        if (it == m->live.end()) {
            u32 w = 0, h = 0;
            std::vector<u8> pixels;
            if (m->host->standInPicture(assetPath.substr(kLive.size()), w, h, pixels)) {
                setLive(assetPath.substr(kLive.size()), w, h, pixels.data());
                it = m->live.find(assetPath);
            }
        }
        ImageInfo waiting; // nothing to draw yet, and nothing wrong
        waiting.valid = waiting.loading = true;
        if (it == m->live.end()) return waiting;
        Image img;
        img.used = m->frame;
        if (!m->uploadPadded(img, it->second.w, it->second.h, it->second.padded)) return waiting;
        const ImageInfo info = img.info;
        m->images[assetPath] = std::move(img);
        return info;
    }
    if (isSvg(assetPath)) {
        const VectorFile& f = m->vectorFile(assetPath);
        return f.valid ? picture(assetPath, f.image.width, f.image.height) : m->noImage;
    }
    auto load = m->loadOf(assetPath);
    const bool atOnce = m->atOnce.erase(assetPath) > 0 || !m->streaming;
    if (load == m->loads.end() && !atOnce) m->start(assetPath, true), load = m->loadOf(assetPath);
    if (load != m->loads.end()) {
        ImageLoad& l = **load;
        l.wanted = m->frame;
        if (!atOnce && !(l.whenDrawn && l.state.load(std::memory_order_acquire) == ImageLoad::Done)) {
            ImageInfo out;
            out.valid = out.loading = true;
            return out;
        }
        m->finish(l);
        m->publish(static_cast<size_t>(load - m->loads.begin()), false);
        return m->images[assetPath].info;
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

void Atlas::setLive(const std::string& name, u32 w, u32 h, const u8* rgba) {
    const std::string path = std::string(kLive) + name;
    const auto shown = m->images.find(path);
    if (w == 0 || h == 0 || !rgba || w + 2 >= kSize || h + 2 >= kSize) {
        if (w && h && m->host) m->host->log(LogLevel::Warn, "UI: live picture larger than the atlas - " + name);
        m->live.erase(path);
        if (shown != m->images.end()) {
            if (shown->second.placed) m->imageShelves.release(shown->second.x, shown->second.y);
            m->images.erase(shown);
        }
        return;
    }
    std::vector<u8> pixels(rgba, rgba + static_cast<size_t>(w) * h * 4);
    LivePicture& p = m->live[path];
    p.w = w, p.h = h, p.padded = Impl::paddedOf(pixels, w, h);
    if (shown == m->images.end() || !shown->second.placed) return; // placed when something draws it
    if (shown->second.info.width == w && shown->second.info.height == h && m->host) {
        m->show(shown->second, w, h, shown->second.x, shown->second.y, p.padded);
    } else {
        m->imageShelves.release(shown->second.x, shown->second.y);
        m->images.erase(shown);
    }
}

ImageInfo Atlas::measured(const std::string& assetPath) {
    ImageInfo out = picture(assetPath, 0.0f, 0.0f);
    if (!out.loading || isLive(assetPath)) return out;
    ImageLoad& l = **m->loadOf(assetPath);
    if (l.sizeW == 0 && !m->host->imageSize(assetPath, l.sizeW, l.sizeH)) {
        m->atOnce.insert(assetPath);
        return image(assetPath);
    }
    out.width = l.sizeW, out.height = l.sizeH;
    return out;
}

void Atlas::setStreaming(bool on) {
    m->streaming = on;
    if (!on) m->atOnce.clear();
}
bool Atlas::streaming() const { return m->streaming; }

void Atlas::request(const std::string& assetPath) {
    if (!m->host || assetPath.empty() || isSvg(assetPath) || isLive(assetPath) || m->images.count(assetPath) || m->loadOf(assetPath) != m->loads.end()) return;
    m->start(assetPath, false);
}

void Atlas::pump(f32 budgetMs) {
    if (m->loads.empty()) return;
    const auto start = std::chrono::steady_clock::now();
    size_t uploaded = 0;
    for (size_t i = 0; i < m->loads.size();) {
        ImageLoad& l = *m->loads[i];
        if (l.here && l.state == ImageLoad::Waiting) m->finish(l); // the budget ends the frame's loads after this one
        const bool done = !l.whenDrawn && l.state.load(std::memory_order_acquire) == ImageLoad::Done;
        const size_t bytes = done ? l.padded.size() : 0;
        if (done && uploaded && uploaded + bytes > kMostUploaded) break;
        if (!done || !m->publish(i, true)) {
            ++i;
            continue;
        }
        uploaded += bytes;
        m->sendLoads();
        if (std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - start).count() >= budgetMs) break;
    }
}

u32 Atlas::loading() const { return static_cast<u32>(m->loads.size()); }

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
        if (it->first[0] == '\x01' || isLive(it->first) || host.fileTime(it->first) == it->second.time) {
            ++it;
            continue;
        }
        if (it->second.placed) m->imageShelves.release(it->second.x, it->second.y); // reread on next use
        if (m->streaming && m->onScreen(it->second)) m->atOnce.insert(it->first);
        it = m->images.erase(it);
    }
    for (auto it = m->vectors.begin(); it != m->vectors.end();) it = host.fileTime(it->first) == it->second.time ? std::next(it) : m->vectors.erase(it);
}

u32 Atlas::glyphCount() const { return static_cast<u32>(m->glyphs.size()); }
u32 Atlas::rebuilds() const { return m->rebuilds; }
f32 Atlas::used(AtlasKind atlas) const { return (atlas == AtlasKind::Glyphs ? m->glyphShelves : m->imageShelves).used(m->pagesOf(atlas)); }
u32 Atlas::pages(AtlasKind atlas) const { return static_cast<u32>((atlas == AtlasKind::Glyphs ? m->glyphShelves : m->imageShelves).pages.size()); }

} // namespace mkui
