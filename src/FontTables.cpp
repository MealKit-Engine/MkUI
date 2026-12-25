#include "FontTables.h"

#include "mkui/Host.h"
#include "mkui/Vector.h"

#include "stb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace mkui {
namespace {

// Smaller by the average of the pixels each one covers, weighted by alpha
void shrink(const std::vector<u8>& from, u32 fw, u32 fh, u32 w, u32 h, std::vector<u8>& out) {
    out.assign(static_cast<size_t>(w) * h * 4, 0);
    const f32 sx = static_cast<f32>(fw) / static_cast<f32>(w), sy = static_cast<f32>(fh) / static_cast<f32>(h);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const f32 x0 = static_cast<f32>(x) * sx, x1 = x0 + sx, y0 = static_cast<f32>(y) * sy, y1 = y0 + sy;
            f32 sum[4] = {}, area = 0.0f;
            for (u32 py = static_cast<u32>(y0); py < fh && static_cast<f32>(py) < y1; ++py)
                for (u32 px = static_cast<u32>(x0); px < fw && static_cast<f32>(px) < x1; ++px) {
                    const f32 share = (std::min(x1, static_cast<f32>(px + 1)) - std::max(x0, static_cast<f32>(px))) *
                                      (std::min(y1, static_cast<f32>(py + 1)) - std::max(y0, static_cast<f32>(py)));
                    if (share <= 0.0f) continue;
                    const u8* p = &from[(static_cast<size_t>(py) * fw + px) * 4];
                    const f32 a = static_cast<f32>(p[3]) * share;
                    for (int c = 0; c < 3; ++c) sum[c] += static_cast<f32>(p[c]) * a;
                    sum[3] += a, area += share;
                }
            if (sum[3] <= 0.0f || area <= 0.0f) continue;
            u8* p = &out[(static_cast<size_t>(y) * w + x) * 4];
            for (int c = 0; c < 3; ++c) p[c] = static_cast<u8>(std::clamp(sum[c] / sum[3] + 0.5f, 0.0f, 255.0f));
            p[3] = static_cast<u8>(std::clamp(sum[3] / area + 0.5f, 0.0f, 255.0f));
        }
}

void outlineOf(const stbtt_fontinfo& info, int glyph, VectorPath& out) { // font units, y up
    stbtt_vertex* verts = nullptr;
    const int count = stbtt_GetGlyphShape(&info, glyph, &verts);
    f32 px = 0.0f, py = 0.0f;
    for (int i = 0; i < count; ++i) {
        const stbtt_vertex& v = verts[i];
        const f32 x = v.x, y = v.y, cx = v.cx, cy = v.cy;
        if (v.type == STBTT_vmove) {
            if (i) out.close();
            out.moveTo(x, y);
        } else if (v.type == STBTT_vline) out.lineTo(x, y);
        else if (v.type == STBTT_vcurve) out.curveTo(px + (cx - px) * 2.0f / 3.0f, py + (cy - py) * 2.0f / 3.0f, x + (cx - x) * 2.0f / 3.0f, y + (cy - y) * 2.0f / 3.0f, x, y);
        else if (v.type == STBTT_vcubic) out.curveTo(cx, cy, v.cx1, v.cy1, x, y);
        px = x, py = y;
    }
    if (count > 0) out.close();
    stbtt_FreeShape(&info, verts);
}

} // namespace

void FontTables::open(const std::vector<u8>& file, size_t offset) {
    *this = {};
    m_file = &file;
    const u32 tables = u16At(offset + 4);
    Table head, maxp;
    for (u32 i = 0; i < tables; ++i) {
        const size_t record = offset + 12 + static_cast<size_t>(i) * 16;
        if (record + 16 > file.size()) break;
        Table t{u32At(record + 8), u32At(record + 12)};
        if (t.at >= file.size()) continue;
        t.size = std::min(t.size, file.size() - t.at);
        const std::pair<const char*, Table*> wanted[] = {{"COLR", &m_colr}, {"CPAL", &m_cpal}, {"CBLC", &m_cblc}, {"CBDT", &m_cbdt}, {"sbix", &m_sbix}, {"GSUB", &m_gsub}, {"head", &head}, {"maxp", &maxp}};
        for (const auto& [tag, table] : wanted)
            if (std::memcmp(&file[record], tag, 4) == 0) *table = t;
    }
    if (head.size >= 20) m_unitsPerEm = std::max(u16At(head.at + 18), 1u);
    if (maxp.size >= 6) m_glyphs = u16At(maxp.at + 4);
    if (!m_cpal.size) m_colr = {};
    if (!m_cblc.size) m_cbdt = {};
}

bool FontTables::layers(u32 glyph, size_t& first, u32& count) const {
    if (!m_colr.size) return false;
    const u32 records = u16At(m_colr.at + 2), layerCount = u16At(m_colr.at + 12);
    const size_t base = m_colr.at + u32At(m_colr.at + 4), layer = m_colr.at + u32At(m_colr.at + 8);
    u32 low = 0, high = records;
    while (low < high) {
        const u32 middle = (low + high) / 2, at = u16At(base + static_cast<size_t>(middle) * 6);
        if (at < glyph) low = middle + 1;
        else high = middle;
    }
    const size_t record = base + static_cast<size_t>(low) * 6;
    if (low >= records || u16At(record) != glyph) return false;
    const u32 from = u16At(record + 2);
    count = u16At(record + 4);
    if (from + count > layerCount) return false;
    first = layer + static_cast<size_t>(from) * 4;
    return count > 0;
}

bool FontTables::bitmapCbdt(u32 glyph, Bitmap& out) const {
    if (!m_cbdt.size) return false;
    const u32 strikes = u32At(m_cblc.at + 4);
    size_t best = 0;
    u32 bestPpem = 0;
    for (u32 i = 0; i < strikes && i < 64; ++i) {
        const size_t s = m_cblc.at + 8 + static_cast<size_t>(i) * 48;
        const u32 ppem = u8At(s + 45);
        if (glyph >= u16At(s + 40) && glyph <= u16At(s + 42) && ppem > bestPpem) best = s, bestPpem = ppem;
    }
    if (!bestPpem) return false;
    const size_t array = m_cblc.at + u32At(best);
    const u32 subtables = u32At(best + 8);
    for (u32 i = 0; i < subtables; ++i) {
        const size_t entry = array + static_cast<size_t>(i) * 8;
        if (entry + 8 > m_file->size()) return false;
        const u32 firstGlyph = u16At(entry), lastGlyph = u16At(entry + 2);
        if (glyph < firstGlyph || glyph > lastGlyph) continue;
        const size_t sub = array + u32At(entry + 4);
        const u32 indexFormat = u16At(sub), imageFormat = u16At(sub + 2), index = glyph - firstGlyph;
        size_t image = m_cbdt.at + u32At(sub + 4), metrics = 0;
        bool found = true;
        if (indexFormat == 1) {
            const u32 from = u32At(sub + 8 + static_cast<size_t>(index) * 4);
            found = u32At(sub + 12 + static_cast<size_t>(index) * 4) > from;
            image += from;
        } else if (indexFormat == 3) {
            const u32 from = u16At(sub + 8 + static_cast<size_t>(index) * 2);
            found = u16At(sub + 10 + static_cast<size_t>(index) * 2) > from;
            image += from;
        } else if (indexFormat == 2) {
            image += static_cast<size_t>(index) * u32At(sub + 8);
            metrics = sub + 12;
        } else if (indexFormat == 4) {
            const u32 count = u32At(sub + 8);
            found = false;
            for (u32 k = 0; k < count && !found && sub + 12 + static_cast<size_t>(k) * 4 < m_file->size(); ++k)
                if (const size_t pair = sub + 12 + static_cast<size_t>(k) * 4; pair < m_file->size() && u16At(pair) == glyph) found = true, image += u16At(pair + 2);
        } else if (indexFormat == 5) {
            const u32 count = u32At(sub + 20);
            found = false;
            for (u32 k = 0; k < count && sub + 24 + static_cast<size_t>(k) * 2 < m_file->size() && !found; ++k)
                if (u16At(sub + 24 + static_cast<size_t>(k) * 2) == glyph) found = true, image += static_cast<size_t>(k) * u32At(sub + 8);
            metrics = sub + 12;
        } else return false;
        if (!found) return false;
        if (imageFormat == 17) metrics = image, image += 5;
        else if (imageFormat == 18) metrics = image, image += 8;
        else if (imageFormat != 19 || !metrics) return false;
        const f32 em = 1.0f / static_cast<f32>(bestPpem);
        const f32 h = static_cast<f32>(u8At(metrics)), w = static_cast<f32>(u8At(metrics + 1));
        out.box[0] = static_cast<f32>(i8At(metrics + 2)) * em, out.box[1] = -static_cast<f32>(i8At(metrics + 3)) * em;
        out.box[2] = out.box[0] + w * em, out.box[3] = out.box[1] + h * em;
        out.at = image + 4, out.size = u32At(image);
        return w > 0.0f && h > 0.0f;
    }
    return false;
}

bool FontTables::bitmapSbix(u32 glyph, Bitmap& out) const {
    if (!m_sbix.size || glyph >= m_glyphs) return false;
    const u32 strikes = u32At(m_sbix.at + 4);
    size_t best = 0;
    u32 bestPpem = 0;
    for (u32 i = 0; i < strikes && i < 64; ++i) {
        const size_t s = m_sbix.at + u32At(m_sbix.at + 8 + static_cast<size_t>(i) * 4);
        if (const u32 ppem = u16At(s); ppem > bestPpem) best = s, bestPpem = ppem;
    }
    for (int follow = 0; bestPpem && follow < 4 && glyph < m_glyphs; ++follow) {
        const u32 from = u32At(best + 4 + static_cast<size_t>(glyph) * 4), to = u32At(best + 8 + static_cast<size_t>(glyph) * 4);
        const size_t at = best + from;
        if (to < from + 8 || at + 8 > m_file->size()) return false;
        if (std::memcmp(&(*m_file)[at + 4], "dupe", 4) == 0) { // the picture of another glyph
            glyph = u16At(at + 8);
            continue;
        }
        out.at = at + 8, out.size = to - from - 8;
        if (std::memcmp(&(*m_file)[at + 4], "png ", 4) != 0 || out.size < 24) return false;
        // The size is in the PNG's first chunk
        const f32 em = 1.0f / static_cast<f32>(bestPpem), w = static_cast<f32>(u32At(out.at + 16)), h = static_cast<f32>(u32At(out.at + 20));
        const f32 left = static_cast<f32>(i16At(at)), bottom = static_cast<f32>(i16At(at + 2));
        if (w <= 0.0f || h <= 0.0f || w > 4096.0f || h > 4096.0f) return false;
        out.box[0] = left * em, out.box[1] = -(bottom + h) * em, out.box[2] = (left + w) * em, out.box[3] = -bottom * em;
        return true;
    }
    return false;
}

bool FontTables::bitmap(u32 glyph, Bitmap& out) const {
    return (bitmapCbdt(glyph, out) || bitmapSbix(glyph, out)) && out.at < m_file->size() && out.size <= m_file->size() - out.at;
}

bool FontTables::box(const stbtt_fontinfo& info, u32 glyph, f32 out[4]) {
    if (!m_file || !colored()) return false;
    size_t first = 0;
    u32 count = 0;
    if (!layers(glyph, first, count)) {
        Bitmap b;
        if (!bitmap(glyph, b)) return false;
        std::memcpy(out, b.box, sizeof(b.box));
        return true;
    }
    int x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
    for (u32 i = 0; i < count; ++i) {
        int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        if (!stbtt_GetGlyphBox(&info, static_cast<int>(u16At(first + static_cast<size_t>(i) * 4)), &bx0, &by0, &bx1, &by1)) continue;
        x0 = std::min(x0, bx0), y0 = std::min(y0, by0), x1 = std::max(x1, bx1), y1 = std::max(y1, by1);
    }
    if (x1 <= x0 || y1 <= y0) return false;
    const f32 em = 1.0f / static_cast<f32>(m_unitsPerEm);
    out[0] = static_cast<f32>(x0) * em, out[1] = -static_cast<f32>(y1) * em, out[2] = static_cast<f32>(x1) * em, out[3] = -static_cast<f32>(y0) * em;
    return true;
}

bool FontTables::draw(const stbtt_fontinfo& info, Host& host, u32 glyph, u32& w, u32& h, std::vector<u8>& rgba) {
    f32 area[4];
    if (!box(info, glyph, area) || w == 0 || h == 0) return false;
    size_t first = 0;
    u32 count = 0;
    if (!layers(glyph, first, count)) {
        Bitmap b;
        if (!bitmap(glyph, b)) return false;
        const std::string png(reinterpret_cast<const char*>(m_file->data()) + b.at, b.size);
        std::vector<u8> pixels;
        u32 pw = 0, ph = 0;
        if (!host.decodeImage(png, pw, ph, pixels) || pw == 0 || ph == 0 || pixels.size() < static_cast<size_t>(pw) * ph * 4) return false;
        if (w >= pw || h >= ph) {
            w = pw, h = ph;
            rgba = std::move(pixels);
        } else shrink(pixels, pw, ph, w, h, rgba);
        return true;
    }
    const f32 em = static_cast<f32>(m_unitsPerEm);
    VectorImage image;
    image.view[0] = area[0] * em, image.view[1] = area[1] * em, image.view[2] = (area[2] - area[0]) * em, image.view[3] = (area[3] - area[1]) * em;
    image.width = image.view[2], image.height = image.view[3];
    const u32 entries = u16At(m_cpal.at + 2);
    const size_t colors = m_cpal.at + u32At(m_cpal.at + 8) + static_cast<size_t>(u16At(m_cpal.at + 12)) * 4; // the first palette
    for (u32 i = 0; i < count; ++i) {
        const size_t layer = first + static_cast<size_t>(i) * 4;
        const u32 entry = u16At(layer + 2);
        VectorShape s;
        outlineOf(info, static_cast<int>(u16At(layer)), s.path);
        s.matrix[3] = -1.0f; // y down
        s.fill.kind = VectorPaintKind::Solid;
        const size_t c = colors + static_cast<size_t>(entry) * 4;
        s.fill.color = entry < entries ? u8At(c + 2) | (u8At(c + 1) << 8) | (u8At(c) << 16) | (u8At(c + 3) << 24) : 0xFF000000u; // 0xFFFF: the text's color
        image.shapes.push_back(std::move(s));
    }
    drawVector(image, w, h, rgba);
    return true;
}

void FontTables::readLigatureTable(size_t at) {
    if (u16At(at) != 1) return;
    const size_t cover = at + u16At(at + 2);
    const u32 sets = u16At(at + 4);
    std::vector<u16> firsts;
    if (u16At(cover) == 1) {
        for (u32 i = 0; i < u16At(cover + 2); ++i) firsts.push_back(static_cast<u16>(u16At(cover + 4 + static_cast<size_t>(i) * 2)));
    } else {
        for (u32 i = 0; i < u16At(cover + 2); ++i) {
            const size_t range = cover + 4 + static_cast<size_t>(i) * 6;
            for (u32 g = u16At(range); g <= u16At(range + 2) && firsts.size() < sets; ++g) firsts.push_back(static_cast<u16>(g));
        }
    }
    for (u32 i = 0; i < sets && i < firsts.size(); ++i) {
        const size_t set = at + u16At(at + 6 + static_cast<size_t>(i) * 2);
        std::vector<Ligature>& list = m_ligatures[firsts[i]];
        for (u32 k = 0; k < u16At(set); ++k) {
            const size_t one = set + u16At(set + 2 + static_cast<size_t>(k) * 2);
            const u32 parts = u16At(one + 2);
            if (parts < 2 || parts > 16 || one + 4 >= m_file->size()) continue;
            Ligature l;
            l.glyph = static_cast<u16>(u16At(one));
            for (u32 p = 1; p < parts; ++p) l.rest.push_back(static_cast<u16>(u16At(one + 4 + static_cast<size_t>(p - 1) * 2)));
            list.push_back(std::move(l));
        }
    }
}

void FontTables::readLigatures() {
    m_ligaturesRead = true;
    if (!m_file || !m_gsub.size) return;
    // Those of every script and language, but only of features that are on by themselves
    const size_t features = m_gsub.at + u16At(m_gsub.at + 6), lookups = m_gsub.at + u16At(m_gsub.at + 8);
    std::vector<u32> wanted;
    for (u32 i = 0; i < u16At(features); ++i) {
        const size_t record = features + 2 + static_cast<size_t>(i) * 6;
        if (record + 6 > m_file->size()) break;
        const char* tag = reinterpret_cast<const char*>(&(*m_file)[record]);
        if (std::memcmp(tag, "ccmp", 4) != 0 && std::memcmp(tag, "liga", 4) != 0 && std::memcmp(tag, "rlig", 4) != 0 && std::memcmp(tag, "clig", 4) != 0) continue;
        const size_t feature = features + u16At(record + 4);
        for (u32 k = 0; k < u16At(feature + 2); ++k) wanted.push_back(u16At(feature + 4 + static_cast<size_t>(k) * 2));
    }
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    for (const u32 index : wanted) {
        if (index >= u16At(lookups)) continue;
        const size_t lookup = lookups + u16At(lookups + 2 + static_cast<size_t>(index) * 2);
        for (u32 k = 0; k < u16At(lookup + 4); ++k) {
            size_t table = lookup + u16At(lookup + 6 + static_cast<size_t>(k) * 2);
            u32 type = u16At(lookup);
            if (type == 7) type = u16At(table + 2), table += u32At(table + 4); // far away in the file
            if (type == 4) readLigatureTable(table);
        }
    }
    for (auto& [first, list] : m_ligatures) // the longest one wins
        std::stable_sort(list.begin(), list.end(), [](const Ligature& a, const Ligature& b) { return a.rest.size() > b.rest.size(); });
}

u32 FontTables::ligature(const u32* glyphs, size_t count, size_t& used) {
    if (!m_ligaturesRead) readLigatures();
    if (count < 2) return 0;
    const auto it = m_ligatures.find(static_cast<u16>(glyphs[0]));
    if (it == m_ligatures.end()) return 0;
    for (const Ligature& l : it->second) {
        if (l.rest.size() + 1 > count) continue;
        bool same = true;
        for (size_t i = 0; same && i < l.rest.size(); ++i) same = l.rest[i] == glyphs[i + 1];
        if (!same) continue;
        used = l.rest.size() + 1;
        return l.glyph;
    }
    return 0;
}

} // namespace mkui
