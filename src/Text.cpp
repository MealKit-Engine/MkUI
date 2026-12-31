#include "mkui/Text.h"

#include "mkui/Bidi.h"
#include "mkui/Document.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>

namespace mkui {
namespace {

constexpr u32 kEllipsis = 0x2026; // …

bool isWide(u32 cp) { // characters broken per syllable (Hangul, Han, Kana, fullwidth symbols)
    return (cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFF) || (cp & kGlyphCode);
}

// A line doesn't start with the first ones (closing marks, small kana), nor end with the second ones (opening marks)
constexpr u32 kNotFirst[] = {'!', '%', ')', ',', '.', ':', ';', '?', ']', '}', 0xA2, 0xB0, 0x2019, 0x201D, 0x2026, 0x3001, 0x3002, 0x3005, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015,
                             0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE,
                             0x30FB, 0x30FC, 0xFF01, 0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF3D, 0xFF5D, 0xFF5E};
constexpr u32 kNotLast[] = {'(', '[', '{', 0x2018, 0x201C, 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0x3014, 0xFF08, 0xFF3B, 0xFF5B};
bool notFirst(u32 cp) { return std::binary_search(std::begin(kNotFirst), std::end(kNotFirst), cp); }
bool notLast(u32 cp) { return std::binary_search(std::begin(kNotLast), std::end(kNotLast), cp); }

// Parts of an emoji that show nothing by themselves: joiners, "as text" and "as a picture", tags after a letter
bool isInvisible(u32 cp) { return (cp >= 0x200B && cp <= 0x200F) || cp == 0x2060 || cp == 0xFE0E || cp == 0xFE0F || (cp >= 0xE0020 && cp <= 0xE007F); }
bool joinsEmoji(u32 cp) { return cp == 0x200D || cp == 0xFE0F || cp == 0x20E3 || (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0x1F1E6 && cp <= 0x1F1FF) || (cp >= 0xE0020 && cp <= 0xE007F); }

// "<name:value>" at i: where the value starts and ends. false: something else
bool tagAt(const std::vector<u32>& cps, size_t i, const char* name, size_t& from, size_t& to) {
    size_t j = i + 1;
    for (; *name; ++name, ++j)
        if (j >= cps.size() || cps[j] != static_cast<u32>(*name)) return false;
    if (j >= cps.size() || cps[j] != ':') return false;
    from = ++j;
    while (j < cps.size() && cps[j] != '>' && cps[j] != '<' && cps[j] != '\n') ++j;
    to = j;
    return j < cps.size() && cps[j] == '>' && to > from;
}
bool closesAt(const std::vector<u32>& cps, size_t i, const char* name) {
    size_t j = i + 1;
    if (j >= cps.size() || cps[j++] != '/') return false;
    for (; *name; ++name, ++j)
        if (j >= cps.size() || cps[j] != static_cast<u32>(*name)) return false;
    return j < cps.size() && cps[j] == '>';
}
std::string utf8Of(const std::vector<u32>& cps, size_t from, size_t to) {
    std::string out;
    const auto tail = [&](u32 bits) { out += static_cast<char>(0x80 | (bits & 0x3F)); };
    for (size_t c = from; c < to; ++c) {
        const u32 p = cps[c];
        if (p < 0x80) out += static_cast<char>(p);
        else if (p < 0x800) out += static_cast<char>(0xC0 | (p >> 6)), tail(p);
        else if (p < 0x10000) out += static_cast<char>(0xE0 | (p >> 12)), tail(p >> 6), tail(p);
        else out += static_cast<char>(0xF0 | (p >> 18)), tail(p >> 12), tail(p >> 6), tail(p);
    }
    return out;
}

} // namespace

void decodeUtf8(const std::string& s, std::vector<u32>& out) {
    out.clear();
    for (size_t i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        u32 cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6 && i + 1 < s.size()) { cp = ((c & 0x1Fu) << 6) | (static_cast<u8>(s[i + 1]) & 0x3Fu); n = 2; }
        else if ((c >> 4) == 0xE && i + 2 < s.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<u8>(s[i + 2]) & 0x3Fu);
            n = 3;
        } else if ((c >> 3) == 0x1E && i + 3 < s.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 12) | ((static_cast<u8>(s[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<u8>(s[i + 3]) & 0x3Fu);
            n = 4;
        }
        out.push_back(cp);
        i += n;
    }
}

u32 utf8Length(const std::string& s) {
    u32 n = 0;
    for (const char c : s) n += (static_cast<u8>(c) & 0xC0) != 0x80 ? 1u : 0u;
    return n;
}

namespace {

u32 transformCp(u32 cp, TextTransform t) {
    if (t == TextTransform::Upper && cp >= 'a' && cp <= 'z') return cp - 32;
    if (t == TextTransform::Lower && cp >= 'A' && cp <= 'Z') return cp + 32;
    return cp;
}

} // namespace

namespace {

// A keycap: its text between two empty glyphs that hold the room at the sides, at least as wide as it is tall
void shapeCap(const u32* text, size_t count, u16 runIndex, Atlas& atlas, Shaped& out) {
    const TextRun around = out.runs[runIndex];
    TextRun inner = around;
    inner.size = around.size * kCapTextSize;
    inner.letterSpacing = 0.0f;
    inner.underline = inner.strike = false;
    const FontMetrics& fm = atlas.metrics(around.font);
    inner.raise = (fm.ascent - fm.descent) * (around.size - inner.size) * 0.5f; // centered in the em box, like an inline picture
    out.runs.push_back(inner);
    const u16 innerRun = static_cast<u16>(out.runs.size() - 1);
    const size_t first = out.glyphs.size();
    ShapedGlyph side;
    side.cp = kObjectReplacement;
    side.run = runIndex;
    side.font = around.font;
    out.glyphs.push_back(side);
    f32 width = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        ShapedGlyph g;
        g.cp = text[i];
        g.run = innerRun;
        g.font = inner.font;
        g.glyph = atlas.glyph(g.font, g.cp);
        g.advance = g.glyph.advance * inner.size;
        g.cap = kCapInside;
        width += g.advance;
        out.glyphs.push_back(g);
    }
    side.cap = kCapInside;
    out.glyphs.push_back(side);
    const f32 pad = std::max(around.size * 0.24f, (around.size - width) * 0.5f) + around.size * kCapMargin;
    out.glyphs[first].cap = static_cast<u16>(out.glyphs.size() - first);
    out.glyphs[first].advance = pad;
    out.glyphs.back().advance = pad + around.letterSpacing;
}

// The reading over the glyphs from begin on. What is wider than them spreads them
void shapeRuby(const std::vector<u32>& cps, size_t from, size_t to, u32 begin, Atlas& atlas, Shaped& out) {
    Ruby r;
    r.begin = begin, r.end = static_cast<u32>(out.glyphs.size());
    r.smallBegin = static_cast<u32>(out.small.size());
    if (r.end == r.begin) return;
    const TextRun& run = out.runs[out.glyphs[begin].run];
    for (size_t i = from; i < to; ++i) {
        ShapedGlyph g;
        g.cp = cps[i], g.run = out.glyphs[begin].run, g.font = run.font;
        g.glyph = atlas.glyph(g.font, g.cp);
        g.advance = g.glyph.advance * run.size * kRubySize;
        r.width += g.advance;
        out.small.push_back(g);
    }
    r.smallEnd = static_cast<u32>(out.small.size());
    f32 below = 0.0f;
    for (u32 i = r.begin; i < r.end; ++i) below += out.glyphs[i].advance;
    const f32 more = std::max(0.0f, r.width - below) / static_cast<f32>(r.end - r.begin);
    out.rubies.push_back(r);
    for (u32 i = r.begin; i < r.end; ++i) {
        ShapedGlyph& g = out.glyphs[i];
        g.advance += more, g.shift += more * 0.5f;
        g.ruby = static_cast<u16>(out.rubies.size());
    }
}

// Arabic letters take the form their neighbors ask for, and every glyph its level
void shapeRightToLeft(const Node& d, Atlas& atlas, Shaped& out) {
    std::vector<ShapedGlyph>& glyphs = out.glyphs;
    out.codepoints.resize(glyphs.size()); // as they were written: the forms are told from these
    for (size_t i = 0; i < glyphs.size(); ++i) out.codepoints[i] = glyphs[i].cap ? kObjectReplacement : glyphs[i].cp; // a keycap is one neutral thing
    const auto before = [&](size_t i) -> u32 { // marks don't come between
        while (i-- > 0)
            if (!isArabicMark(out.codepoints[i])) return out.codepoints[i];
        return 0;
    };
    const auto after = [&](size_t i) -> u32 {
        while (++i < glyphs.size())
            if (!isArabicMark(out.codepoints[i])) return out.codepoints[i];
        return 0;
    };
    std::vector<bool> gone(glyphs.size(), false);
    for (size_t i = 0; i < glyphs.size(); ++i) {
        ShapedGlyph& g = glyphs[i];
        if (g.cap || g.image >= 0 || gone[i]) continue;
        if (isArabicMark(g.cp)) {
            g.mark = true, g.advance = 0.0f;
            continue;
        }
        const u32 last = before(i);
        u32 form = joinedForm(last, g.cp, after(i));
        if (!out.plain && i + 1 < glyphs.size() && !glyphs[i + 1].cap)
            if (const u32 pair = lamAlef(g.cp, glyphs[i + 1].cp, joinsAfter(last)); pair && atlas.has(g.font, pair)) form = pair, gone[i + 1] = true;
        if (form == g.cp || !atlas.has(g.font, form)) continue;
        const TextRun& r = out.runs[g.run];
        g.font = r.font;
        g.cp = form;
        g.glyph = atlas.glyph(g.font, form);
        g.advance = g.glyph.advance * r.size + r.letterSpacing;
    }
    size_t kept = 0;
    std::vector<u32> at(glyphs.size() + 1); // where each glyph went, for the readings
    for (size_t i = 0; i < glyphs.size(); ++i) {
        at[i] = static_cast<u32>(kept);
        if (gone[i]) continue;
        out.codepoints[kept] = out.codepoints[i];
        glyphs[kept++] = glyphs[i];
    }
    at[glyphs.size()] = static_cast<u32>(kept);
    glyphs.resize(kept);
    out.codepoints.resize(kept);
    for (Ruby& r : out.rubies) r.begin = at[r.begin], r.end = at[r.end];
    out.levels.resize(kept);
    for (size_t from = 0; from < kept;) {
        size_t to = from;
        while (to < kept && glyphs[to].cp != '\n') ++to;
        const u8 base = bidiLevels(&out.codepoints[from], to - from, d.direction, &out.levels[from]);
        if (to < kept) out.levels[to++] = base;
        for (size_t i = from; i < to; ++i) {
            if ((out.levels[i] & 1) && glyphs[i].image < 0 && !glyphs[i].cap)
                if (const u32 m = mirrored(glyphs[i].cp); m != glyphs[i].cp) {
                    const TextRun& r = out.runs[glyphs[i].run];
                    glyphs[i].cp = m, glyphs[i].font = r.font;
                    glyphs[i].glyph = atlas.glyph(glyphs[i].font, m);
                    glyphs[i].advance = glyphs[i].glyph.advance * r.size + r.letterSpacing;
                }
            if (base) out.levels[i] = static_cast<u8>(out.levels[i] | 0x80);
        }
        from = to;
    }
}

} // namespace

// Scripts whose letters join, stack or change places: they are drawn right only when HarfBuzz shapes them. Arabic is not among them:
// shapeRightToLeft gives it its forms, with or without HarfBuzz
bool complexScript(u32 cp) { return (cp >= 0x0900 && cp <= 0x109F) || (cp >= 0x1780 && cp <= 0x17FF); }
bool joiner(u32 cp) { return cp == 0x200C || cp == 0x200D; }
bool thaiLeadingVowel(u32 cp) { return (cp >= 0x0E40 && cp <= 0x0E44) || (cp >= 0x0EC0 && cp <= 0x0EC4); } // written before its consonant

// Replaces what the runs of such letters draw and how far each takes the pen
void shapeScripts(Atlas& atlas, Shaped& out) {
    std::vector<ShapedGlyph>& glyphs = out.glyphs;
    const auto takes = [&](const ShapedGlyph& g) { return g.image < 0 && !g.cap && !g.ruby && (complexScript(g.cp) || joiner(g.cp)); };
    std::vector<u32> cps;
    std::vector<ShapedPiece> pieces;
    for (size_t from = 0; from < glyphs.size();) {
        if (!takes(glyphs[from]) || joiner(glyphs[from].cp)) {
            ++from;
            continue;
        }
        const TextRun& run = out.runs[glyphs[from].run];
        const i32 font = atlas.fontWith(run.font, glyphs[from].cp);
        size_t to = from + 1;
        while (to < glyphs.size() && takes(glyphs[to]) && glyphs[to].run == glyphs[from].run &&
               (joiner(glyphs[to].cp) || atlas.fontWith(run.font, glyphs[to].cp) == font))
            ++to;
        cps.clear();
        for (size_t i = from; i < to; ++i) cps.push_back(glyphs[i].cp);
        if (!atlas.shape(font, cps.data(), cps.size(), pieces)) {
            from = to;
            continue;
        }
        for (size_t first = 0; first < cps.size();) { // cluster by cluster: its letters share its width evenly
            u32 end = static_cast<u32>(cps.size());
            for (const ShapedPiece& p : pieces)
                if (p.cluster > first) end = std::min(end, p.cluster);
            const size_t letters = end - first;
            f32 width = run.letterSpacing;
            for (const ShapedPiece& p : pieces)
                if (p.cluster == first) width += p.advance * run.size;
            const f32 each = width / static_cast<f32>(letters);
            for (size_t i = 0; i < letters; ++i) {
                ShapedGlyph& g = glyphs[from + first + i];
                g.font = font;
                g.advance = each;
                g.hidden = true;
                g.joined = i > 0 || (first > 0 && thaiLeadingVowel(cps[first - 1]));
            }
            size_t n = 0;
            f32 pen = 0.0f;
            const u32 extraBegin = static_cast<u32>(out.extra.size());
            for (const ShapedPiece& p : pieces) {
                if (p.cluster != first) continue;
                ShapedGlyph& letter = glyphs[from + first + (n < letters ? n : 0)];
                ShapedGlyph piece = letter;
                piece.drawn = kGlyphCode | p.glyph;
                piece.glyph = atlas.glyph(piece.font, piece.drawn);
                piece.shift = pen + p.x * run.size - each * static_cast<f32>(n < letters ? n : 0);
                piece.lift = p.y * run.size;
                piece.hidden = false;
                pen += p.advance * run.size;
                if (n < letters) letter = piece;
                else out.extra.push_back(piece);
                ++n;
            }
            ShapedGlyph& head = glyphs[from + first];
            head.extraBegin = extraBegin;
            head.extraCount = static_cast<u16>(out.extra.size() - extraBegin);
            first = end;
        }
        from = to;
    }
}

// Resolves tags (<1>…</1>) into styles and decides font/size/width per glyph
void shapeGlyphs(const Node& d, const std::string& text, Atlas& atlas, Shaped& out, f32 size, bool plain, f32 spanZoom) {
    out.plain = plain;
    out.runs.clear(); // clear keeps capacity: reshaping changed text allocates nothing once warm
    out.glyphs.clear();
    out.lines.clear();
    out.images.clear();
    out.small.clear();
    out.extra.clear();
    out.rubies.clear();
    out.links.clear();
    out.levels.clear();
    out.order.clear();
    out.waits = 0.0f;
    out.width = out.height = 0.0f;
    TextRun base;
    base.font = atlas.font(d.text.font);
    base.size = size > 0.0f ? size : d.text.size;
    base.letterSpacing = d.text.letterSpacing * spanZoom;
    base.underline = d.text.underline;
    base.strike = d.text.strike;
    out.runs.push_back(base);
    const f32 grow = d.fitMin > 0.0f && size > 0.0f && d.text.size > 0.0f ? size / d.text.size : spanZoom; // "autoSize", a text scale: its spans go along
    u16 link = 0;
    f32 wait = 0.0f;
    size_t rubyFrom = 0, rubyTo = 0;
    u32 rubyBegin = 0;
    bool rightToLeft = d.direction == TextDirection::RightToLeft;
    constexpr size_t kMaxNesting = 16; // deeper tags keep the outer style
    u16 stack[kMaxNesting] = {0};
    size_t depth = 1;
    decodeUtf8(text, out.codepoints);
    const std::vector<u32>& cps = out.codepoints;
    for (size_t i = 0; i < cps.size(); ++i) {
        const u32 cp = cps[i];
        if (!plain && cp == '<' && i + 5 < cps.size() && cps[i + 1] == 'i' && cps[i + 2] == 'm' && cps[i + 3] == 'g' && cps[i + 4] == ':') {
            size_t j = i + 5; // <img:path>: a picture one em tall, as wide as its aspect ratio makes it
            while (j < cps.size() && cps[j] != '>' && cps[j] != '<' && cps[j] != '\n') ++j;
            if (j < cps.size() && cps[j] == '>' && j > i + 5) {
                std::string path = utf8Of(cps, i + 5, j); // asset paths may hold any letters
                ShapedGlyph g;
                g.cp = kObjectReplacement;
                g.run = stack[depth - 1];
                const TextRun& r = out.runs[g.run];
                g.font = r.font;
                g.image = static_cast<i32>(out.images.size());
                const ImageInfo img = atlas.measured(path); // a missing picture takes no room (Ui reports it when drawing)
                if (img.valid && img.height > 0)
                    g.advance = r.size * static_cast<f32>(img.width) / static_cast<f32>(img.height) + r.letterSpacing;
                out.images.push_back(std::move(path));
                g.link = link, g.wait = wait, wait = 0.0f;
                out.glyphs.push_back(g);
                i = j;
                continue;
            }
        }
        if (!plain && cp == '<' && i + 5 < cps.size() && cps[i + 1] == 'c' && cps[i + 2] == 'a' && cps[i + 3] == 'p' && cps[i + 4] == ':') {
            size_t j = i + 5;
            while (j < cps.size() && cps[j] != '>' && cps[j] != '<' && cps[j] != '\n') ++j;
            if (j < cps.size() && cps[j] == '>' && j > i + 5 && j - i < 64) {
                const size_t first = out.glyphs.size();
                shapeCap(&cps[i + 5], j - i - 5, stack[depth - 1], atlas, out);
                out.glyphs[first].wait = wait, wait = 0.0f;
                for (size_t g = first; g < out.glyphs.size(); ++g) out.glyphs[g].link = link;
                i = j;
                continue;
            }
        }
        if (!plain && cp == '<') {
            size_t from = 0, to = 0;
            if (tagAt(cps, i, "link", from, to) && out.links.size() < 0xFFFF) {
                out.links.push_back(utf8Of(cps, from, to));
                link = static_cast<u16>(out.links.size());
                i = to;
                continue;
            }
            if (tagAt(cps, i, "wait", from, to)) {
                wait += std::clamp(static_cast<f32>(std::atof(utf8Of(cps, from, to).c_str())), 0.0f, 60.0f);
                i = to;
                continue;
            }
            if (tagAt(cps, i, "ruby", from, to)) {
                rubyFrom = from, rubyTo = to, rubyBegin = static_cast<u32>(out.glyphs.size());
                i = to;
                continue;
            }
            if (closesAt(cps, i, "link")) {
                link = 0;
                i += 6;
                continue;
            }
            if (closesAt(cps, i, "ruby")) {
                if (rubyTo > rubyFrom && out.rubies.size() < 0xFFFF) shapeRuby(cps, rubyFrom, rubyTo, rubyBegin, atlas, out);
                rubyFrom = rubyTo = 0;
                i += 6;
                continue;
            }
        }
        if (!plain && cp == '<') { // <n> or </n>
            size_t j = i + 1;
            const bool closing = j < cps.size() && cps[j] == '/';
            if (closing) ++j;
            u32 tag = 0;
            size_t digits = 0;
            while (j < cps.size() && cps[j] >= '0' && cps[j] <= '9' && digits < 4) tag = tag * 10 + (cps[j++] - '0'), ++digits;
            if (digits > 0 && j < cps.size() && cps[j] == '>') {
                if (closing) {
                    if (depth > 1) --depth;
                } else {
                    TextRun r = out.runs[stack[depth - 1]];
                    for (size_t s = 0; s < d.spans.size(); ++s) {
                        const SpanStyle& sp = d.spans[s];
                        if (sp.tag != tag) continue;
                        if (!sp.font.empty()) r.font = atlas.font(sp.font);
                        if (sp.size > 0.0f) r.size = sp.size * grow;
                        if (sp.letterSpacing > -1e8f) r.letterSpacing = sp.letterSpacing;
                        if (sp.underline >= 0) r.underline = sp.underline != 0;
                        if (sp.strike >= 0) r.strike = sp.strike != 0;
                        if (sp.hasColor) r.span = static_cast<i32>(s);
                        if (sp.hasBackground) r.back = static_cast<i32>(s);
                        if (sp.hasEffect) r.effect = static_cast<i32>(s);
                    }
                    out.runs.push_back(r);
                    if (depth < kMaxNesting) stack[depth++] = static_cast<u16>(out.runs.size() - 1);
                }
                i = j;
                continue;
            }
        }
        ShapedGlyph g;
        g.cp = transformCp(cp, d.text.transform);
        g.run = stack[depth - 1];
        const TextRun& r = out.runs[g.run];
        g.font = r.font;
        g.link = link;
        g.wait = wait, wait = 0.0f;
        rightToLeft |= cp >= 0x590 && isRightToLeft(cp);
        // A joiner between letters that HarfBuzz shapes tells it which form to take
        const bool shapedJoiner = joiner(cp) && Atlas::shapes() && !out.glyphs.empty() && complexScript(out.glyphs.back().cp);
        if (isInvisible(cp) && !shapedJoiner) { // nothing to draw; a glyph all the same in a text input, where each character has one
            if (!plain) wait = g.wait;
            else out.glyphs.push_back(g);
            continue;
        }
        if (!plain && i + 1 < cps.size() && joinsEmoji(cps[i + 1])) {
            size_t used = 0;
            if (const u32 whole = atlas.sequence(g.font, &cps[i], std::min<size_t>(cps.size() - i, 16), used)) g.cp = whole, i += used - 1;
        }
        if (g.cp != '\n') {
            g.glyph = atlas.glyph(g.font, g.cp);
            g.advance = g.glyph.advance * r.size + r.letterSpacing;
            if (!out.glyphs.empty()) {
                const ShapedGlyph& prev = out.glyphs.back();
                if (prev.font == g.font && prev.run == g.run && prev.cp != '\n' && prev.image < 0 && !prev.cap && !prev.ruby)
                    out.glyphs.back().advance += atlas.kerning(g.font, prev.cp, g.cp) * r.size;
            }
        }
        out.glyphs.push_back(g);
    }
    if (Atlas::shapes()) shapeScripts(atlas, out);
    if (rightToLeft && !out.glyphs.empty()) shapeRightToLeft(d, atlas, out);
    for (const ShapedGlyph& g : out.glyphs) out.waits += g.wait;
}

namespace {

// The glyph can't be parted from the one before it: the rest of a keycap, of the letters under one reading, a mark
bool sticks(const Shaped& s, u32 i) {
    const ShapedGlyph& g = s.glyphs[i];
    return g.cap == kCapInside || g.mark || g.joined || (g.ruby && i > 0 && s.glyphs[i - 1].ruby == g.ruby);
}

u32 withoutSpaces(const Shaped& s, const ShapedLine& line) { // the line's end before the spaces it ends with
    u32 end = line.end;
    while (end > line.begin && (s.glyphs[end - 1].cp == ' ' || s.glyphs[end - 1].cp == '\n')) --end;
    return end;
}

// Widens the gaps of a line to fill the width: between words, or between letters where there are none
void justifyLine(Shaped& s, ShapedLine& line, f32 width) {
    const u32 end = withoutSpaces(s, line);
    const f32 room = width - line.width;
    if (room <= 0.0f || end <= line.begin + 1) return;
    u32 spaces = 0, gaps = 0;
    for (u32 i = line.begin; i + 1 < end; ++i) spaces += s.glyphs[i].cp == ' ' && !s.glyphs[i].cap ? 1u : 0u, gaps += sticks(s, i + 1) ? 0u : 1u;
    if (!spaces && !gaps) return;
    const f32 more = room / static_cast<f32>(spaces ? spaces : gaps);
    for (u32 i = line.begin; i + 1 < end; ++i)
        if (spaces ? s.glyphs[i].cp == ' ' && !s.glyphs[i].cap : !sticks(s, i + 1)) s.glyphs[i].advance += more;
    line.width = width;
}

// The order of a line's glyphs from left to right
void orderLine(Shaped& s, const ShapedLine& line) {
    if (line.end <= line.begin) return;
    const u32 end = withoutSpaces(s, line);
    const u8 base = static_cast<u8>(s.levels[line.begin] >> 7);
    static thread_local std::vector<u8> levels;
    levels.resize(line.end - line.begin);
    for (u32 i = line.begin; i < line.end; ++i) levels[i - line.begin] = i < end ? static_cast<u8>(s.levels[i] & 0x7F) : base; // spaces at its end stay at its end
    bidiOrder(levels.data(), levels.size(), line.begin, &s.order[line.begin]);
    // A keycap is one thing: back in its own order
    for (u32 i = line.begin; i < line.end; ++i) {
        if (s.glyphs[s.order[i]].cap != kCapInside) continue;
        u32 to = i;
        while (to < line.end && s.glyphs[s.order[to]].cap == kCapInside) ++to;
        if (to < line.end && s.glyphs[s.order[to]].cap && s.order[to] < s.order[i]) std::reverse(s.order.begin() + i, s.order.begin() + to + 1), ++to;
        i = to - 1;
    }
}

void measureLine(const Node& d, Shaped& s, ShapedLine& line, Atlas& atlas) {
    u32 visibleEnd = line.end; // excluding trailing spaces
    while (visibleEnd > line.begin && (s.glyphs[visibleEnd - 1].cp == ' ' || s.glyphs[visibleEnd - 1].cp == '\n')) --visibleEnd;
    line.width = 0.0f;
    for (u32 i = line.begin; i < visibleEnd; ++i) line.width += s.glyphs[i].advance;
    if (visibleEnd > line.begin) line.width -= s.runs[s.glyphs[visibleEnd - 1].run].letterSpacing; // the last letter spacing is removed
    f32 asc = 0, desc = 0, height = 0;
    auto add = [&](const TextRun& r, i32 font) {
        const FontMetrics& fm = atlas.metrics(font);
        asc = std::max(asc, fm.ascent * r.size);
        desc = std::max(desc, fm.descent * r.size);
        height = std::max(height, r.size * d.lineHeight);
    };
    if (line.begin == line.end) add(s.runs[0], s.runs[0].font);
    for (u32 i = line.begin; i < line.end; ++i) add(s.runs[s.glyphs[i].run], s.glyphs[i].font);
    f32 above = 0.0f; // room for readings
    for (u32 i = line.begin; !s.rubies.empty() && i < line.end; ++i)
        if (s.glyphs[i].ruby) above = std::max(above, s.runs[s.glyphs[i].run].size * kRubySize);
    asc += above, height += above;
    line.ascent = asc;
    line.descent = desc;
    line.height = height; // line height as is, like CSS (glyphs may overflow)
}

} // namespace

// Line breaking (across run boundaries in one pass). If wrapWidth < 0, only at newline characters
void breakLines(const Node& d, Shaped& s, f32 wrapWidth, f32 maxHeight, Atlas& atlas) {
    s.lines.clear();
    const u32 count = static_cast<u32>(s.glyphs.size());
    const bool wrap = wrapWidth >= 0.0f && d.wrapMode != WrapMode::None;
    u32 lineStart = 0, lastBreak = 0;
    f32 x = 0.0f;
    auto canBreakAfter = [&](u32 i) {
        if (i + 1 < count && sticks(s, i + 1)) return false;
        if (s.glyphs[i].cp == ' ') return true;
        if (d.wrapMode != WrapMode::Syllable) return false;
        // Inline pictures break like a syllable: on either side
        auto wide = [&](u32 k) { return s.glyphs[k].image >= 0 || s.glyphs[k].cap || isWide(s.glyphs[k].cp); };
        if (notLast(s.glyphs[i].cp) || (i + 1 < count && notFirst(s.glyphs[i + 1].cp))) return false;
        return wide(i) || (i + 1 < count && wide(i + 1));
    };
    auto pushLine = [&](u32 begin, u32 end) {
        ShapedLine l;
        l.begin = begin;
        l.end = end;
        measureLine(d, s, l, atlas);
        s.lines.push_back(l);
    };
    for (u32 i = 0; i < count; ++i) {
        const ShapedGlyph& g = s.glyphs[i];
        if (g.cp == '\n') {
            pushLine(lineStart, i + 1);
            lineStart = lastBreak = i + 1;
            x = 0.0f;
            continue;
        }
        if (wrap && x + g.advance > wrapWidth + 0.01f && i > lineStart && g.cp != ' ') {
            u32 cut = lastBreak > lineStart ? lastBreak : i;
            while (cut > lineStart && sticks(s, cut)) --cut;
            if (cut == lineStart) { // a keycap wider than the line runs over it
                x += g.advance;
                continue;
            }
            pushLine(lineStart, cut);
            while (cut < count && s.glyphs[cut].cp == ' ') ++cut; // leading spaces of the next line are dropped
            lineStart = lastBreak = cut;
            x = 0.0f;
            for (u32 j = cut; j < i; ++j) x += s.glyphs[j].advance;
        }
        x += g.advance;
        if (canBreakAfter(i)) lastBreak = i + 1;
    }
    if (lineStart < count || s.lines.empty() || (count > 0 && s.glyphs[count - 1].cp == '\n')) pushLine(lineStart, count);

    const auto finish = [&] {
        if (d.textAlign == TextAlign::Justify && wrap && !s.plain)
            for (size_t i = 0; i + 1 < s.lines.size(); ++i)
                if (const u32 end = s.lines[i].end; end > s.lines[i].begin && s.glyphs[end - 1].cp != '\n') justifyLine(s, s.lines[i], wrapWidth);
        if (s.levels.empty()) return;
        s.order.resize(s.glyphs.size());
        for (const ShapedLine& l : s.lines) orderLine(s, l);
    };
    if (s.plain) { // scrolls instead
        finish();
        s.truncated = false;
        s.width = s.height = 0.0f;
        for (const ShapedLine& l : s.lines) s.width = std::max(s.width, l.width), s.height += l.height;
        return;
    }
    // Line count limit (maxLines, fixed height) → ellipsis on the last line
    u32 keep = static_cast<u32>(s.lines.size());
    if (d.maxLines > 0) keep = std::min(keep, d.maxLines);
    if (maxHeight >= 0.0f) {
        f32 h = 0.0f;
        u32 fit = 0;
        for (const ShapedLine& l : s.lines) {
            if (fit > 0 && h + l.height > maxHeight + 0.01f) break;
            h += l.height;
            ++fit;
        }
        if (d.ellipsis) keep = std::min(keep, std::max(fit, 1u));
    }
    const bool truncated = keep < s.lines.size();
    s.truncated = truncated;
    s.lines.resize(keep);
    if (d.ellipsis && !s.lines.empty() && (truncated || (wrapWidth >= 0.0f && s.lines.back().width > wrapWidth + 0.01f))) {
        ShapedLine& last = s.lines.back();
        const u16 run = last.end > last.begin ? s.glyphs[last.end - 1].run : 0;
        ShapedGlyph dots;
        dots.cp = kEllipsis;
        dots.run = run;
        dots.font = s.runs[run].font;
        dots.glyph = atlas.glyph(dots.font, kEllipsis);
        dots.advance = dots.glyph.advance * s.runs[run].size;
        const f32 limit = wrapWidth >= 0.0f ? wrapWidth : 1e9f;
        u32 end = last.end;
        while (end > last.begin && (s.glyphs[end - 1].cp == '\n' || s.glyphs[end - 1].cp == ' ')) --end;
        f32 w = 0.0f;
        for (u32 i = last.begin; i < end; ++i) w += s.glyphs[i].advance;
        while (end > last.begin && w + dots.advance > limit) w -= s.glyphs[--end].advance;
        while (end > last.begin && end < s.glyphs.size() && sticks(s, end)) w -= s.glyphs[--end].advance; // no half keycap
        s.glyphs.resize(end); // later glyphs are dropped (the following lines were already cut)
        if (end > last.begin) dots.link = s.glyphs[end - 1].link;
        s.glyphs.push_back(dots);
        for (Ruby& r : s.rubies) r.begin = std::min(r.begin, end), r.end = std::min(r.end, end);
        if (!s.levels.empty()) {
            const u8 base = static_cast<u8>(s.levels[last.begin < end ? last.begin : 0] >> 7);
            s.levels.resize(end);
            s.levels.push_back(static_cast<u8>(base | (base << 7)));
        }
        last.end = static_cast<u32>(s.glyphs.size());
        measureLine(d, s, last, atlas);
        s.truncated = true;
    }
    finish();
    s.width = 0.0f;
    s.height = 0.0f;
    for (const ShapedLine& l : s.lines) {
        s.width = std::max(s.width, l.width);
        s.height += l.height;
    }
}

ColumnForm columnForm(u32 cp) {
    if (cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF0E) return ColumnForm::Corner;
    if ((cp >= 0x3008 && cp <= 0x3011) || (cp >= 0x3014 && cp <= 0x301F) || cp == 0x30FC || cp == 0xFF08 || cp == 0xFF09 || cp == 0xFF0D || cp == 0xFF1A || cp == 0xFF1D || cp == 0xFF3B ||
        cp == 0xFF3D || cp == 0xFF5B || cp == 0xFF5C || cp == 0xFF5D || cp == 0xFF5E || cp == 0x2026)
        return ColumnForm::Sideways; // brackets and long marks turn with the line
    static constexpr u32 kSmall[] = {0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE};
    if (std::binary_search(std::begin(kSmall), std::end(kSmall), cp)) return ColumnForm::Small;
    return isWide(cp) || cp == kObjectReplacement ? ColumnForm::Upright : ColumnForm::Sideways;
}

f32 lineLead(const Shaped& s, const ShapedLine& line) {
    if (s.order.empty()) return 0.0f;
    const u32 end = withoutSpaces(s, line);
    f32 lead = 0.0f;
    for (u32 i = line.begin; i < line.end && s.order[i] >= end; ++i) lead += s.glyphs[s.order[i]].advance;
    return lead;
}

} // namespace mkui
