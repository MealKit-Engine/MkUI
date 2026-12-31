// Drawing: nodes to quads, texts, shapes and shadows, masks
#include "UiImpl.h"

namespace mkui {

// ---------------------------------------------------------------- Drawing
void System::Impl::emitText(Screen& s, RNode& n, const Node& d, const Look& v, f32 opacity, const f32 clip[4], bool caret) {
    Shaped& sh = n.shaped;
    const f32 k = s.scale;
    if (n.placeholder) opacity *= 0.45f;
    const bool edited = s.editing >= 0 && &n == &s.nodes[static_cast<size_t>(s.editing)];
    const f32 scrollX = edited && sh.plain ? edit.scrollX : 0.0f, scrollY = edited && sh.plain ? edit.scrollY : 0.0f;
    f32 y = textTop(n, d) - scrollY;
    f32 boxClip[4];
    if (sh.plain && (sh.width > n.rect.w || sh.height > n.rect.h)) { // a text input longer than its box scrolls in it
        const bool wide = sh.width > n.rect.w, tall = sh.height > n.rect.h && d.multiline;
        boxClip[0] = wide ? std::max(clip[0], s.originX + n.rect.x * k) : clip[0], boxClip[1] = tall ? std::max(clip[1], s.originY + n.rect.y * k) : clip[1];
        boxClip[2] = wide ? std::min(clip[2], s.originX + (n.rect.x + n.rect.w) * k) : clip[2];
        boxClip[3] = tall ? std::min(clip[3], s.originY + (n.rect.y + n.rect.h) * k) : clip[3];
        clip = boxClip;
    }
    // A box behind or under the glyphs from..to of an edited text
    const auto range = [&](u32 from, u32 to, u32 color, bool under) {
        f32 top = textTop(n, d) - scrollY;
        for (const ShapedLine& line : sh.lines) {
            if (from < line.end && to > line.begin) {
                f32 x0 = lineLeft(n, d, line.width) - lineLead(sh, line) - scrollX, x1 = x0;
                const auto put = [&] {
                Quad q;
                q.rect[0] = s.originX + x0 * k, q.rect[2] = (x1 - x0) * k;
                q.rect[1] = s.originY + (under ? top + line.height * 0.92f : top) * k, q.rect[3] = under ? std::max(1.0f, line.height * 0.05f * k) : line.height * k;
                std::memcpy(q.clip, clip, sizeof(q.clip));
                q.color0 = color;
                q.flags = kQuadShape;
                quads.push_back(q);
                };
                for (u32 k = line.begin; k < line.end; ++k) { // in right-to-left text what is selected can lie in several places
                    const u32 i = glyphInOrder(sh, k);
                    const f32 advance = sh.glyphs[i].cp == '\n' ? sh.runs[sh.glyphs[i].run].size * 0.3f : sh.glyphs[i].advance;
                    if (i >= from && i < to) x1 += advance;
                    else {
                        if (x1 > x0) put();
                        x0 = x1 += advance;
                    }
                }
                if (x1 > x0) put();
            }
            top += line.height;
        }
    };
    if (edited && sh.plain) {
        if (edit.selectTo > edit.selectFrom) range(edit.selectFrom, edit.selectTo, withAlpha(theme.color({0, "selection"}, rgba(70, 130, 255, 120)), opacity), false);
        if (edit.composeTo > edit.composeFrom) range(edit.composeFrom, edit.composeTo, withAlpha(v.textColor, opacity), true);
    }
    // Outline: width (logical units, capped by the atlas padding) and colour (none: each glyph's own colour)
    f32 outline = d.outline;
    if (!d.outlineField.empty()) {
        Value ov;
        if (resolve(s, n, d.outlineField, ov)) outline = static_cast<f32>(std::max(0.0, numberOf(ov)));
        else missingField(s, d.outlineField);
    }
    bool outlineColored = d.hasOutlineColor;
    u32 outlineColor = d.hasOutlineColor ? theme.color(d.outlineColor, d.outlineColor.rgba) : 0u;
    if (!d.outlineColorField.empty()) {
        Value cv;
        if (resolve(s, n, d.outlineColorField, cv) && cv.size == 4) {
            std::memcpy(&outlineColor, cv.data, 4);
            outlineColored = true;
        }
    }
    // squeezeField: every line narrowed sideways by a fixed ratio
    f32 narrow = 1.0f;
    if (!d.squeezeField.empty()) {
        Value nv;
        if (resolve(s, n, d.squeezeField, nv)) narrow = static_cast<f32>(std::clamp(numberOf(nv), 0.0, 1.0));
        else missingField(s, d.squeezeField);
    }
    // skew: glyphs slanted about the baseline. Each quad is sheared about its own centre (flags bits 16-31) and moved
    // by the shear of its centre's height above the baseline, so the whole line leans as one
    f32 skewDeg = v.lean; // "skew" with its states and animation
    if (!d.skewField.empty()) {
        Value kv;
        if (resolve(s, n, d.skewField, kv)) skewDeg = static_cast<f32>(std::clamp(numberOf(kv), -60.0, 60.0));
        else missingField(s, d.skewField);
    }
    const f32 shear = std::tan(skewDeg * 3.14159265f / 180.0f);
    const u32 shearBits = skewDeg != 0.0f ? quadShearBits(shear) : 0u;
    const bool column = isColumn(n, d);
    const Rect box = textBox(n, d);
    const f32 left = s.originX + box.x * k, topPx = s.originY + box.y * k; // pixels
    const bool types = d.typeSpeed > 0.0f && !n.typeDone && !sh.plain;
    if (types) typeTimes(n, d);
    // "textFill": where a point of the text lies in the gradient. A letter takes its two ends from it, exact for two colors
    const bool filled = d.textFill.kind != PaintKind::None && !n.placeholder;
    f32 area[4] = {}; // x y w h, pixels
    if (filled) {
        textStops.clear();
        const Paint& p = d.textFill;
        if (p.stops.empty()) textStops.push_back({0.0f, theme.color(p.c0, p.c0.rgba)}), textStops.push_back({1.0f, theme.color(p.c1, p.c1.rgba)});
        for (const PaintStop& stop : p.stops) textStops.push_back({stop.at, theme.color(stop.color, stop.color.rgba)});
        area[0] = s.originX + lineLeft(n, d, sh.width) * k, area[1] = s.originY + y * k, area[2] = std::max(sh.width * k, 1.0f), area[3] = std::max(sh.height * k, 1.0f);
    }
    // How far from a letter's edge something of it is drawn, for the picture of a large one
    const auto reachOf = [&](f32 size) {
        f32 most = 0.0f;
        for (const Shadow& sh : *v.shadows) most = std::max(most, std::max(sh.spread, 0.0f) + sh.blur);
        return std::min(std::max(outline, 0.0f), size * kMaxOutlineEm) / size + most / size;
    };
    const auto paintLetter = [&](Quad& q) {
        const Paint& p = d.textFill;
        const f32 u0 = (q.rect[0] - area[0]) / area[2], v0 = (q.rect[1] - area[1]) / area[3], uw = q.rect[2] / area[2], vh = q.rect[3] / area[3];
        if (p.kind == PaintKind::Linear) {
            const f32 bx = p.p[2] - p.p[0], by = p.p[3] - p.p[1], length = std::max(bx * bx + by * by, 1e-6f);
            const f32 across = uw * bx / length, down = vh * by / length, start = ((u0 - p.p[0]) * bx + (v0 - p.p[1]) * by) / length;
            const f32 low = std::clamp(start + std::min(across, 0.0f) + std::min(down, 0.0f), 0.0f, 1.0f), high = std::clamp(start + std::max(across, 0.0f) + std::max(down, 0.0f), 0.0f, 1.0f);
            q.color0 = withAlpha(stopColor(textStops, low), opacity);
            if (high - low < 1e-4f) return;
            const f32 gx = across / (high - low), gy = down / (high - low), from = (start - low) / (high - low), size = std::max(gx * gx + gy * gy, 1e-9f);
            q.color1 = withAlpha(stopColor(textStops, high), opacity);
            q.gradient[0] = -from * gx / size, q.gradient[1] = -from * gy / size;
            q.gradient[2] = q.gradient[0] + gx / size, q.gradient[3] = q.gradient[1] + gy / size;
            q.flags |= kQuadLinear;
            return;
        }
        const f32 mx = u0 + uw * 0.5f, my = v0 + vh * 0.5f;
        f32 at = 0.0f;
        if (p.kind == PaintKind::Radial) at = std::hypot((mx - p.p[0]) / std::max(p.p[2], 1e-4f), (my - p.p[1]) / std::max(p.p[3], 1e-4f));
        else if (p.kind == PaintKind::Conic) {
            at = (std::atan2((mx - p.p[0]) * area[2], -(my - p.p[1]) * area[3]) - p.p[2] * kDegToRad) / (360.0f * kDegToRad);
            at -= std::floor(at);
        }
        q.color0 = withAlpha(p.kind == PaintKind::Solid ? theme.color(p.c0, p.c0.rgba) : stopColor(textStops, std::min(at, 1.0f)), opacity);
    };
    const auto turnAbout = [](Quad& q, f32 px, f32 py, f32 radians) {
        const f32 co = std::cos(radians), si = std::sin(radians), dx = q.rect[0] + q.rect[2] * 0.5f - px, dy = q.rect[1] + q.rect[3] * 0.5f - py;
        q.rect[0] = px + dx * co - dy * si - q.rect[2] * 0.5f, q.rect[1] = py + dx * si + dy * co - q.rect[3] * 0.5f;
        q.rotation += radians;
    };
    for (const ShapedLine& line : sh.lines) {
        // squeeze: a line still wider than the box fills it; every x is taken toward the line's start by sx
        const f32 narrowed = line.width * narrow;
        const f32 sx = sh.plain ? 1.0f : d.squeeze && narrowed > box.w && line.width > 0.0f ? box.w / line.width : narrow;
        const f32 lineX = lineLeft(n, d, line.width * sx) - (sh.plain ? scrollX : 0.0f);
        f32 x = lineX - lineLead(sh, line);
        auto sq = [&](f32 v) { return lineX + (v - lineX) * sx; };
        const f32 baseline = y + (line.height - (line.ascent + line.descent)) * 0.5f + line.ascent;
        const f32 baselinePx = s.originY + baseline * k;
        const f32 bent = column ? 0.0f : d.curve * kDegToRad, middle = s.originX + (lineX + line.width * sx * 0.5f) * k; // "curve"
        const f32 arc = bent != 0.0f ? line.width * sx * k / bent : 0.0f;                                                   // its radius, pixels
        auto slant = [&](Quad& q) { // lean q about the baseline (no-op without skew)
            if (!shearBits) return;
            q.rect[0] -= shear * (q.rect[1] + q.rect[3] * 0.5f - baselinePx);
            q.flags |= shearBits;
        };
        // Everything a letter goes through after it has its place in the line. center: the middle of its cell; form: how it stands in a column
        const auto finish = [&](Quad& q, f32 center, f32 cellMiddle, ColumnForm form, const LetterLook* effect, u32 index, f32 size) {
            slant(q);
            if (effect) {
                const f32 t = static_cast<f32>(std::fmod(time, 3600.0)) * effect->speed, phase = static_cast<f32>(index) * 0.55f, amount = effect->amount;
                const f32 grip = baselinePx - size * 0.35f * k;
                if (effect->kind == LetterEffect::Wave) q.rect[1] += std::sin(t * 6.0f - phase) * amount * k;
                else if (effect->kind == LetterEffect::Bounce) q.rect[1] -= std::fabs(std::sin(t * 4.0f - phase)) * amount * k;
                else if (effect->kind == LetterEffect::Shake) { // another place 24 times a second
                    const u32 beat = static_cast<u32>(static_cast<i32>(t * 24.0f)), key[2] = {beat, index};
                    const u64 random = hashBytes(key, sizeof(key));
                    q.rect[0] += (static_cast<f32>(random & 0xFFFF) / 32767.5f - 1.0f) * amount * k, q.rect[1] += (static_cast<f32>((random >> 16) & 0xFFFF) / 32767.5f - 1.0f) * amount * k;
                } else if (effect->kind == LetterEffect::Swing) turnAbout(q, center, grip, std::sin(t * 5.0f - phase) * amount * kDegToRad);
                else if (effect->kind == LetterEffect::Pulse) {
                    const f32 by = 1.0f + std::sin(t * 6.0f - phase) * amount;
                    q.rect[0] = center + (q.rect[0] - center) * by, q.rect[1] = grip + (q.rect[1] - grip) * by;
                    q.rect[2] *= by, q.rect[3] *= by, q.sdfScale *= by;
                }
            }
            if (arc != 0.0f) {
                const f32 angle = (center - middle) / arc;
                turnAbout(q, center, baselinePx, angle);
                q.rect[0] += middle + arc * std::sin(angle) - center, q.rect[1] += arc * (1.0f - std::cos(angle));
            }
            if (!column) return;
            const f32 right = left + n.rect.w * k; // the box on its side, put upright
            const f32 qx = q.rect[0] + q.rect[2] * 0.5f, qy = q.rect[1] + q.rect[3] * 0.5f;
            if (form == ColumnForm::Sideways) {
                q.rect[0] = right - (qy - topPx) - q.rect[2] * 0.5f, q.rect[1] = topPx + (qx - left) - q.rect[3] * 0.5f;
                q.rotation += 90.0f * kDegToRad;
                return;
            }
            const f32 off = (form == ColumnForm::Corner ? 0.55f : form == ColumnForm::Small ? 0.1f : 0.0f) * size * k;
            q.rect[0] = right - (cellMiddle - topPx) + (qx - center) + off - q.rect[2] * 0.5f;
            q.rect[1] = topPx + (center - left) + (qy - cellMiddle) - off - q.rect[3] * 0.5f;
        };
        // One glyph with its pen at x (logical units); size: of its letters
        const auto draw = [&](ShapedGlyph& g, f32 penX, f32 base, f32 size, u32 color, bool ownColor, const LetterLook* effect, u32 index, f32 alpha) {
            if (g.hidden) return;
            if (!atlas.use(g.glyph)) g.glyph = atlas.glyph(g.font, g.code()); // not drawn for long: its region was given away
            const bool colored = g.glyph.color;
            if (!colored && !(g.glyph.u1 > g.glyph.u0)) return;
            const Glyph large = !colored && size * k > kLargeText ? atlas.sized(g.font, g.code(), size * k, reachOf(size)) : Glyph{};
            const Glyph& pic = large.valid ? large : g.glyph;
            Quad q;
            q.rect[0] = s.originX + sq(penX + g.shift + pic.x0 * size) * k;
            q.rect[1] = s.originY + (base - g.lift + pic.y0 * size) * k;
            q.rect[2] = (pic.x1 - pic.x0) * size * sx * k;
            q.rect[3] = (pic.y1 - pic.y0) * size * k;
            std::memcpy(q.clip, clip, sizeof(q.clip));
            if (colored) {
                const ImageInfo img = atlas.colorGlyph(g.font, g.code(), size * k);
                if (!img.valid) return;
                q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
                q.color0 = withAlpha(0xFFFFFFFFu, opacity * alpha);
                q.flags = kQuadImage;
            } else {
                q.uv[0] = pic.u0, q.uv[1] = pic.v0, q.uv[2] = pic.u1, q.uv[3] = pic.v1;
                q.color0 = color;
                q.flags = kQuadGlyph;
                q.sdfScale = pic.sdfPerEm * size * k;
                if (effect && effect->kind == LetterEffect::Rainbow) {
                    const f32 hue = static_cast<f32>(std::fmod(time * static_cast<f64>(effect->speed) * 0.3, 1.0)) - static_cast<f32>(index) * effect->amount;
                    q.color0 = hsvToRgba((hue - std::floor(hue)) * 360.0f, 0.75f, 1.0f, static_cast<f32>(color >> 24) / 255.0f);
                } else if (filled && !ownColor) paintLetter(q);
                if (alpha < 1.0f) q.color0 = withAlpha(q.color0, alpha), q.color1 = withAlpha(q.color1, alpha);
                if (outline > 0.0f) { // screen px outside the edge, within the glyph's padded box
                    q.strokeWidth = std::min(outline, size * kMaxOutlineEm) * k;
                    q.strokeColor = outlineColored ? withAlpha(outlineColor, opacity * alpha) : q.color0;
                }
            }
            const FontMetrics& fm = atlas.metrics(g.font);
            finish(q, s.originX + sq(penX + g.advance * 0.5f) * k, s.originY + (base + (fm.descent - fm.ascent) * size * 0.5f) * k, column ? columnForm(g.cp) : ColumnForm::Upright, effect, index, size);
            quads.push_back(q);
        };
        f32 rubyX = x;
        for (u32 place = line.begin; place < line.end; ++place) {
            const u32 i = glyphInOrder(sh, place);
            ShapedGlyph& g = sh.glyphs[i];
            const TextRun& run = sh.runs[g.run];
            const auto endReading = [&] { // the reading over the letters that end here
                if (!g.ruby || (place + 1 < line.end && sh.glyphs[glyphInOrder(sh, place + 1)].ruby == g.ruby)) return;
                const Ruby& ruby = sh.rubies[g.ruby - 1u];
                const f32 size = run.size * kRubySize, base = baseline - atlas.metrics(g.font).ascent * run.size * 0.92f;
                f32 at = (rubyX + x) * 0.5f - ruby.width * 0.5f;
                const bool shows = !types || (ruby.begin < typeAt.size() && n.typeTime >= typeAt[ruby.begin]);
                for (u32 r = ruby.smallBegin; shows && r < ruby.smallEnd; ++r) {
                    const u32 color = run.span >= 0 ? theme.color(d.spans[static_cast<size_t>(run.span)].color, v.textColor) : v.textColor;
                    draw(sh.small[r], at, base, size, withAlpha(color, opacity), run.span >= 0, nullptr, i, 1.0f);
                    at += sh.small[r].advance;
                }
            };
            if (g.ruby && (place == line.begin || sh.glyphs[glyphInOrder(sh, place - 1)].ruby != g.ruby)) rubyX = x;
            f32 alpha = 1.0f;
            if (types) {
                const f32 since = n.typeTime - typeAt[i];
                if (since < 0.0f) {
                    x += g.advance;
                    endReading();
                    continue;
                }
                if (d.typeFade > 0.0f) alpha = std::min(since / d.typeFade, 1.0f);
            }
            const LetterLook* effect = run.effect >= 0 ? &d.spans[static_cast<size_t>(run.effect)].effect : &d.effect;
            if (effect->kind == LetterEffect::None || calm) effect = nullptr;
            const FontMetrics& fm = atlas.metrics(g.font);
            const f32 cell = s.originX + sq(x + g.advance * 0.5f) * k, cellMiddle = s.originY + (baseline + (fm.descent - fm.ascent) * run.size * 0.5f) * k;
            const bool overIt = g.link && ((g.link == overLink && s.hover >= 0 && &n == &s.nodes[static_cast<size_t>(s.hover)]) ||
                                           (g.link == std::max<u16>(keyLink, 1) && focusVisible && s.focus >= 0 && &n == &s.nodes[static_cast<size_t>(s.focus)]));
            bool ownColor = run.span >= 0;
            u32 color = v.textColor;
            if (ownColor) color = theme.color(d.spans[static_cast<size_t>(run.span)].color, color);
            else if (g.link) color = theme.color({0, "link"}, rgba(90, 170, 255, 255)), ownColor = true;
            color = withAlpha(color, opacity);
            const auto strip = [&](f32 top, f32 height, u32 paint) { // across the glyph's cell
                Quad q;
                q.rect[0] = s.originX + sq(x) * k, q.rect[1] = s.originY + top * k, q.rect[2] = g.advance * sx * k, q.rect[3] = height * k;
                std::memcpy(q.clip, clip, sizeof(q.clip));
                q.color0 = paint;
                q.flags = kQuadShape;
                finish(q, cell, cellMiddle, ColumnForm::Sideways, nullptr, i, run.size);
                quads.push_back(q);
            };
            if (run.back >= 0 && g.cp != '\n') {
                const ColorValue& back = d.spans[static_cast<size_t>(run.back)].background;
                strip(y, line.height, withAlpha(theme.color(back, back.rgba), opacity * alpha));
            }
            if (g.image >= 0) { // inline picture: one em tall, centred on the em box around the baseline, untinted
                const std::string& path = sh.images[static_cast<size_t>(g.image)];
                const ImageInfo img = atlas.picture(path, (g.advance - run.letterSpacing) * k, run.size * k);
                if (!img.valid) bindingError(s, "image assets/" + path + " not found (inline <img:>)");
                else if (!img.loading && g.advance > 0.0f) {
                    const f32 h = run.size, w = g.advance - run.letterSpacing - g.shift * 2.0f;
                    const f32 top = baseline + (fm.descent - fm.ascent) * run.size * 0.5f - h * 0.5f;
                    Quad q;
                    q.rect[0] = s.originX + sq(x + g.shift) * k;
                    q.rect[1] = s.originY + top * k;
                    q.rect[2] = w * sx * k;
                    q.rect[3] = h * k;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    q.uv[0] = img.u0;
                    q.uv[1] = img.v0;
                    q.uv[2] = img.u1;
                    q.uv[3] = img.v1;
                    q.color0 = withAlpha(0xFFFFFFFFu, opacity * alpha);
                    q.color1 = 0;
                    q.flags = kQuadImage;
                    finish(q, cell, cellMiddle, ColumnForm::Upright, effect, i, run.size);
                    quads.push_back(q);
                }
                x += g.advance;
                endReading();
                continue;
            }
            if (g.cap && g.cap != kCapInside) { // the keycap behind the glyphs that follow
                f32 width = 0.0f;
                for (u32 c = i; c < line.end && c < i + g.cap; ++c) width += sh.glyphs[c].advance;
                const f32 margin = run.size * kCapMargin, top = baseline + (fm.descent - fm.ascent) * run.size * 0.5f - run.size * 0.5f;
                Quad q;
                q.rect[0] = s.originX + sq(x + margin) * k;
                q.rect[1] = s.originY + top * k;
                q.rect[2] = std::max(0.0f, width - run.letterSpacing - margin * 2.0f) * sx * k;
                q.rect[3] = run.size * k;
                std::memcpy(q.clip, clip, sizeof(q.clip));
                for (f32& radius : q.radii) radius = run.size * 0.2f * k;
                q.color0 = withAlpha(color, 0.14f * alpha);
                q.strokeColor = withAlpha(color, alpha);
                q.strokeWidth = std::max(1.0f, run.size * 0.055f * k);
                q.flags = kQuadShape;
                finish(q, q.rect[0] + q.rect[2] * 0.5f, cellMiddle, ColumnForm::Sideways, nullptr, i, run.size);
                quads.push_back(q);
            }
            f32 penX = x;
            if (g.mark && i > line.begin) { // over the middle of the letter it stands on
                u32 letter = i - 1;
                while (letter > line.begin && sh.glyphs[letter].mark) --letter;
                const f32 width = sh.glyphs[letter].advance, from = runsLeft(sh, i) ? x : x - width;
                penX = from + (width - (g.glyph.x0 + g.glyph.x1) * run.size) * 0.5f;
            }
            draw(g, penX, baseline - run.raise, run.size, color, ownColor, effect, i, alpha);
            for (u32 e = g.extraBegin; e < g.extraBegin + g.extraCount; ++e) draw(sh.extra[e], penX, baseline - run.raise, run.size, color, ownColor, effect, i, alpha);
            if ((run.underline || run.strike || overIt) && g.cp != '\n' && !g.cap) {
                const f32 thick = std::max(1.0f / k, run.size * 0.06f);
                if (run.underline || overIt) strip(baseline + run.size * 0.12f, thick, withAlpha(color, alpha));
                if (run.strike) strip(baseline - fm.ascent * run.size * 0.32f, thick, withAlpha(color, alpha));
            }
            x += g.advance;
            endReading();
        }
        y += line.height;
    }
    if (caret && !n.placeholder) { // typing in a text input: a blinking vertical bar
        f32 caretX = 0, caretY = 0, caretH = 0;
        caretPoint(n, d, edit.caretGlyph, caretX, caretY, caretH);
        caretX -= scrollX, caretY -= scrollY;
        Quad q;
        q.rect[0] = s.originX + caretX * k;
        q.rect[1] = s.originY + (caretY + caretH * 0.1f) * k;
        q.rect[2] = std::max(1.0f, 2.0f * k);
        q.rect[3] = caretH * 0.8f * k;
        std::memcpy(q.clip, clip, sizeof(q.clip));
        q.color0 = withAlpha(v.textColor, opacity);
        q.flags = kQuadShape;
        quads.push_back(q);
    }
}

// ---- Pictures the runtime draws itself: gradients of many colors, shapes, their strokes and shadows. Kept in the image atlas
// The picture of a thing (its key says all that is in it but the size) for a place of w x h pixels
template <class Draw>
ImageInfo System::Impl::baked(u64 thing, f32 w, f32 h, const Draw& draw) {
    if (!(w > 0.0f) || !(h > 0.0f)) return {};
    const f32 less = std::min(1.0f, bakeMost / std::max(w, h));
    u32 pw = std::max(1u, static_cast<u32>(std::ceil(w * less - 0.01f))), ph = std::max(1u, static_cast<u32>(std::ceil(h * less - 0.01f)));
    atlas.settle(thing, pw, ph);
    const u64 key = sizeKey(thing, pw, ph);
    ImageInfo out;
    if (atlas.made(key, out)) return out;
    baking = true;
    bakePixels.clear();
    draw(pw, ph, bakePixels);
    return atlas.add(key, pw, ph, bakePixels);
}

void System::Impl::whitened(const std::vector<f32>& cover, std::vector<u8>& rgba) { // white, so a quad's color paints it
    rgba.resize(cover.size() * 4);
    for (size_t i = 0; i < cover.size(); ++i) {
        rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = static_cast<u8>(std::clamp(cover[i], 0.0f, 1.0f) * 255.0f + 0.5f);
    }
}

ImageInfo System::Impl::paintPicture(const Paint& p, f32 w, f32 h) {
    // Smooth, so a small picture is enough and boxes of like sizes share one
    const auto side = [](f32 v) {
        f32 out = 16.0f;
        while (out < v && out < 256.0f) out *= 2.0f;
        return out;
    };
    f32 pw = side(w), ph = side(h);
    if (p.kind == PaintKind::Linear && p.p[0] == p.p[2]) pw = 1.0f, ph = 256.0f; // straight down or across: one line of it
    else if (p.kind == PaintKind::Linear && p.p[1] == p.p[3]) pw = 256.0f, ph = 1.0f;
    const u64 thing = paintKey(p, 1);
    return baked(sizeKey(thing, static_cast<u32>(pw), static_cast<u32>(ph)), pw, ph, [&](u32 bw, u32 bh, std::vector<u8>& out) { drawPaint(vectorPaint(p), bw, bh, out); });
}

u64 System::Impl::shapeKey(const Shape& shape, const f32 radii[4], u64 seed) {
    seed = hashBytes(shape.p, sizeof(shape.p), hashBytes(&shape.kind, sizeof(shape.kind), hashBytes(radii, sizeof(f32) * 4, seed)));
    const f32 size[2] = {shape.w, shape.h};
    seed = hashBytes(size, sizeof(size), seed);
    for (const VectorPath::Sub& sub : shape.path.subs) seed = hashBytes(sub.points.data(), sub.points.size() * sizeof(f32), hashBytes(&sub.closed, 1, seed));
    return seed;
}

template <class Base>
void System::Impl::pictureQuad(const Rect& at, const ImageInfo& img, u32 color, const Base& base) {
    if (!img.valid || (color >> 24) == 0) return;
    Quad q;
    base(q);
    q.rect[0] = at.x, q.rect[1] = at.y, q.rect[2] = at.w, q.rect[3] = at.h;
    q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
    q.color0 = color;
    q.flags = kQuadImage;
    quads.push_back(q);
}

template <class Base>
void System::Impl::shapeFill(const Node& d, PaintKind kind, u32 c0, u32 c1, const f32 gradient[4], const Paint* paint, const Rect& r, f32 opacity, const Base& base) {
    if (kind == PaintKind::None) return;
    const bool own = paint || kind == PaintKind::Radial; // colors in the picture; else it is white and the quad colors it
    static constexpr f32 kSharp[4] = {};
    u64 thing = shapeKey(d.shape, kSharp, 2);
    Paint radial;
    if (own && !paint) {
        radial.kind = kind, radial.c0.rgba = c0, radial.c1.rgba = c1;
        std::memcpy(radial.p, gradient, sizeof(radial.p));
        paint = &radial;
    }
    if (own) thing = paintKey(*paint, thing);
    const ImageInfo img = baked(thing, r.w, r.h, [&](u32 bw, u32 bh, std::vector<u8>& out) {
        const f32 w = r.w, h = r.h;
        VectorPath path;
        d.shape.outline(w, h, kSharp, path);
        f32 m[6];
        shapeMatrix(w, h, 0.0f, bw, bh, m);
        coverage(path, false, m, bw, bh, bakeCover);
        if (!own) return whitened(bakeCover, out);
        drawPaint(vectorPaint(*paint), bw, bh, out);
        for (size_t i = 0; i < bakeCover.size(); ++i) out[i * 4 + 3] = static_cast<u8>(static_cast<f32>(out[i * 4 + 3]) * bakeCover[i] + 0.5f);
    });
    const size_t before = quads.size();
    pictureQuad(r, img, own ? withAlpha(0xFFFFFFFFu, opacity) : (kind == PaintKind::Linear && !(c0 >> 24)) ? (withAlpha(c0, opacity) | 1u << 24) : withAlpha(c0, opacity), base);
    if (quads.size() > before && !own && kind == PaintKind::Linear) { // an image quad's tint can run from one color to another
        Quad& q = quads.back();
        q.flags |= kQuadLinear;
        std::memcpy(q.gradient, gradient, sizeof(q.gradient));
        q.strokeColor = withAlpha(c1, opacity);
    }
}

VectorStroke System::Impl::strokeOf(const Node& d, const Look& v, f32 width) {
    VectorStroke out;
    out.width = width;
    out.cap = d.shape.cap, out.join = d.shape.join;
    if (v.dash[1] > 0.0f) out.dash = {std::max(v.dash[0], d.shape.cap == LineCap::Butt ? 0.1f : 0.01f), v.dash[1]};
    return out;
}

// rect: logical units, r: the same in pixels (the stroke keeps its width when the shape is stretched)
template <class Base>
void System::Impl::shapeStroke(const Node& d, const Look& v, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base) {
    const f32 sides[8] = {v.strokeWidth, v.dash[0], v.dash[1], static_cast<f32>(v.side), static_cast<f32>(d.shape.cap), static_cast<f32>(d.shape.join), rect.w, rect.h};
    static constexpr f32 kSharp[4] = {};
    const f32 margin = v.strokeWidth * (v.side == StrokeSide::Inside ? 0.0f : 1.0f) * (d.shape.join == LineJoin::Miter ? 2.0f : 1.0f) + (d.shape.kind == Shape::Kind::Path ? v.strokeWidth : 0.0f) + 1.0f;
    const Rect at{r.x - margin * k, r.y - margin * k, r.w + margin * 2.0f * k, r.h + margin * 2.0f * k};
    const ImageInfo img = baked(hashBytes(sides, sizeof(sides), shapeKey(d.shape, kSharp, 3)), at.w, at.h, [&](u32 bw, u32 bh, std::vector<u8>& out) {
        VectorPath path;
        d.shape.outline(rect.w, rect.h, kSharp, path);
        f32 m[6];
        shapeMatrix(rect.w, rect.h, margin, bw, bh, m);
        const bool open = std::any_of(path.subs.begin(), path.subs.end(), [](const VectorPath::Sub& sub) { return !sub.closed; }); // a line has no inside
        const bool centered = v.side == StrokeSide::Center || open;
        strokeCoverage(path, strokeOf(d, v, centered ? v.strokeWidth : v.strokeWidth * 2.0f), m, bw, bh, bakeCover);
        if (!centered) {
            coverage(path, false, m, bw, bh, bakeOther);
            for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] *= v.side == StrokeSide::Inside ? bakeOther[i] : 1.0f - bakeOther[i];
        }
        whitened(bakeCover, out);
    });
    pictureQuad(at, img, withAlpha(v.strokeColor, opacity), base);
}

template <class Base>
void System::Impl::shapeShadow(const Node& d, const Look& v, const Shadow& sh, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base) {
    const f32 margin = sh.blur * 0.5f + std::max(sh.spread, 0.0f) + 1.0f;
    const Rect at{r.x + (sh.dx - margin) * k, r.y + (sh.dy - margin) * k, r.w + margin * 2.0f * k, r.h + margin * 2.0f * k};
    const f32 parts[5] = {sh.blur, sh.spread, rect.w, rect.h, v.fill == PaintKind::None && !v.over ? v.strokeWidth : 0.0f}; // only a line: it throws the shadow
    static constexpr f32 kSharp[4] = {};
    const f32 less = std::min(1.0f, 12.0f / std::max(sh.blur * k, 1.0f)); // what is blurred needs few pixels
    const ImageInfo img = baked(hashBytes(parts, sizeof(parts), shapeKey(d.shape, kSharp, 4)), at.w * less, at.h * less, [&](u32 bw, u32 bh, std::vector<u8>& out) {
        VectorPath path;
        d.shape.outline(rect.w, rect.h, kSharp, path);
        f32 m[6];
        shapeMatrix(rect.w, rect.h, margin, bw, bh, m);
        if (parts[4] > 0.0f) strokeCoverage(path, strokeOf(d, v, parts[4] + std::max(sh.spread, 0.0f) * 2.0f), m, bw, bh, bakeCover);
        else {
            coverage(path, false, m, bw, bh, bakeCover);
            if (sh.spread != 0.0f) {
                VectorStroke grown;
                grown.width = std::fabs(sh.spread) * 2.0f, grown.join = LineJoin::Round;
                strokeCoverage(path, grown, m, bw, bh, bakeOther);
                for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] = sh.spread > 0.0f ? std::max(bakeCover[i], bakeOther[i]) : bakeCover[i] * (1.0f - bakeOther[i]);
            }
        }
        blurCoverage(bakeCover, bw, bh, sh.blur * 0.5f * m[0]);
        whitened(bakeCover, out);
    });
    pictureQuad(at, img, withAlpha(sh.color.rgba, opacity), base);
}

// Inside the edge of a box or shape: dark where the shape, moved and made smaller, doesn't reach
template <class Base>
void System::Impl::innerShadow(const Node& d, const Look& v, const Shadow& sh, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base) {
    const u32 color = withAlpha(sh.color.rgba, opacity);
    if (!(color >> 24) || rect.w <= 0.0f || rect.h <= 0.0f) return;
    const bool box = d.shape.kind == Shape::Kind::Box;
    // Of a large box only the corners and a slice of each side are drawn, the rest is stretched
    const f32 edge = std::ceil(std::max({v.radii[0], v.radii[1], v.radii[2], v.radii[3]}) + sh.blur * 0.5f + std::fabs(sh.dx) + std::fabs(sh.dy) + std::max(sh.spread, 0.0f)) + 2.0f;
    const bool sliced = box && rect.w > edge * 2.0f + 4.0f && rect.h > edge * 2.0f + 4.0f;
    const f32 w = sliced ? edge * 2.0f + 4.0f : rect.w, h = sliced ? edge * 2.0f + 4.0f : rect.h;
    const f32 parts[6] = {sh.dx, sh.dy, sh.blur, sh.spread, w, h};
    const ImageInfo img = baked(hashBytes(parts, sizeof(parts), shapeKey(d.shape, v.radii, 5)), w * k, h * k, [&](u32 bw, u32 bh, std::vector<u8>& out) {
        VectorPath path;
        d.shape.outline(w, h, v.radii, path);
        f32 m[6];
        shapeMatrix(w, h, 0.0f, bw, bh, m);
        f32 moved[6];
        std::memcpy(moved, m, sizeof(m));
        moved[4] += sh.dx * m[0], moved[5] += sh.dy * m[3];
        // A margin the blur can reach into: beyond the picture there is only shadow, which is what an empty value means here
        coverage(path, false, moved, bw, bh, bakeCover);
        if (sh.spread > 0.0f) {
            VectorStroke grown;
            grown.width = sh.spread * 2.0f, grown.join = LineJoin::Round;
            strokeCoverage(path, grown, moved, bw, bh, bakeOther);
            for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] *= 1.0f - bakeOther[i];
        }
        blurCoverage(bakeCover, bw, bh, sh.blur * 0.5f * m[0]);
        coverage(path, false, m, bw, bh, bakeOther);
        for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] = bakeOther[i] * (1.0f - bakeCover[i]);
        whitened(bakeCover, out);
    });
    if (!sliced || !img.valid) return pictureQuad(r, img, color, base);
    const f32 e = edge * k, share = edge / w;
    const f32 xs[4] = {r.x, r.x + e, r.x + r.w - e, r.x + r.w}, ys[4] = {r.y, r.y + e, r.y + r.h - e, r.y + r.h};
    const f32 us[4] = {img.u0, img.u0 + (img.u1 - img.u0) * share, img.u1 - (img.u1 - img.u0) * share, img.u1};
    const f32 vs[4] = {img.v0, img.v0 + (img.v1 - img.v0) * share, img.v1 - (img.v1 - img.v0) * share, img.v1};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
            if (x == 1 && y == 1) continue; // the shadow doesn't reach the middle
            ImageInfo part = img;
            part.u0 = us[x], part.u1 = us[x + 1], part.v0 = vs[y], part.v1 = vs[y + 1];
            pictureQuad({xs[x], ys[y], xs[x + 1] - xs[x], ys[y + 1] - ys[y]}, part, color, base);
        }
}

// A dashed stroke of a box: a quad per dash, several on the way round a corner. The dashes are made to come out even
template <class Base>
void System::Impl::dashedBox(const Node& d, const Look& v, const Rect& r, f32 k, f32 rotation, f32 opacity, const Base& base) {
    const f32 width = v.strokeWidth * k, off = (v.side == StrokeSide::Inside ? -0.5f : v.side == StrokeSide::Center ? 0.0f : 0.5f) * width;
    const Rect b{r.x - off, r.y - off, r.w + off * 2.0f, r.h + off * 2.0f};
    if (b.w <= 0.0f || b.h <= 0.0f || width <= 0.0f) return;
    const u32 color = withAlpha(v.strokeColor, opacity);
    f32 radii[4];
    for (int i = 0; i < 4; ++i) radii[i] = v.radii[i] > 0.0f ? std::clamp(v.radii[i] * k + off, 0.0f, std::min(b.w, b.h) * 0.5f) : 0.0f;
    constexpr f32 kQuarter = 1.57079632679f;
    // Clockwise from the end of the top left corner: a side, then the corner after it
    const f32 lengths[4] = {b.w - radii[0] - radii[1], b.h - radii[1] - radii[2], b.w - radii[2] - radii[3], b.h - radii[3] - radii[0]};
    const f32 startX[4] = {b.x + radii[0], b.x + b.w, b.x + b.w - radii[2], b.x}, startY[4] = {b.y, b.y + radii[1], b.y + b.h, b.y + b.h - radii[3]};
    const f32 wayX[4] = {1, 0, -1, 0}, wayY[4] = {0, 1, 0, -1};
    const f32 centerX[4] = {b.x + b.w - radii[1], b.x + b.w - radii[2], b.x + radii[3], b.x + radii[0]}, centerY[4] = {b.y + radii[1], b.y + b.h - radii[2], b.y + b.h - radii[3], b.y + radii[0]};
    f32 total = 0.0f;
    for (int i = 0; i < 4; ++i) total += std::max(lengths[i], 0.0f) + radii[(i + 1) % 4] * kQuarter;
    const bool round = d.shape.cap == LineCap::Round;
    f32 on = std::max(v.dash[0] * k, round ? 0.0f : 0.5f), gap = std::max(v.dash[1] * k, 0.5f);
    const f32 count = std::clamp(std::round(total / (on + gap)), 1.0f, 512.0f), fit = total / (count * (on + gap));
    on *= fit, gap *= fit;
    const f32 co = std::cos(rotation), si = std::sin(rotation), midX = r.x + r.w * 0.5f, midY = r.y + r.h * 0.5f;
    const auto put = [&](f32 x, f32 y, f32 length, f32 angle, bool rounded) { // around its middle
        Quad q;
        base(q);
        const f32 dx = x - midX, dy = y - midY, cx = midX + dx * co - dy * si, cy = midY + dx * si + dy * co;
        q.rect[0] = cx - length * 0.5f, q.rect[1] = cy - width * 0.5f, q.rect[2] = length, q.rect[3] = width;
        q.rotation = rotation + angle;
        if (rounded)
            for (f32& radius : q.radii) radius = width * 0.5f;
        q.color0 = color;
        q.flags = kQuadShape;
        quads.push_back(q);
    };
    f32 moved = static_cast<f32>(std::fmod(time * static_cast<f64>(calm ? 0.0f : v.dashSpeed * k), static_cast<f64>(on + gap)));
    if (moved < 0.0f) moved += on + gap;
    for (f32 i = -1.0f; i < count; i += 1.0f) {
        const f32 from = std::max(i * (on + gap) + moved, 0.0f), to = std::min(i * (on + gap) + moved + on, total);
        if (to < from || (to == from && on > 0.0f)) continue;
        f32 at = 0.0f;
        for (int e = 0; e < 4; ++e) {
            const f32 side = std::max(lengths[e], 0.0f), corner = radii[(e + 1) % 4], arc = corner * kQuarter;
            const f32 a = std::max(from, at) - at, c1 = std::min(to, at + side) - at;
            if (c1 > a || (on <= 0.0f && a >= 0.0f && a < side && c1 >= a)) {
                const f32 middle = (a + c1) * 0.5f;
                put(startX[e] + wayX[e] * middle, startY[e] + wayY[e] * middle, c1 - a + (round ? width : 0.0f), static_cast<f32>(e) * kQuarter, round);
            }
            at += side;
            const f32 b0 = std::max(from, at) - at, b1 = std::min(to, at + arc) - at;
            if (corner > 0.0f && (b1 > b0 || (on <= 0.0f && b0 >= 0.0f && b0 < arc && b1 >= b0))) {
                const int pieces = std::max(1, static_cast<int>(std::ceil((b1 - b0) / corner / 0.2f)));
                for (int p = 0; p < pieces; ++p) {
                    const f32 step = (b1 - b0) / static_cast<f32>(pieces), middle = b0 + step * (static_cast<f32>(p) + 0.5f);
                    const f32 angle = static_cast<f32>(e) * kQuarter + middle / corner; // of the way it goes
                    put(centerX[e] + std::sin(angle) * corner, centerY[e] - std::cos(angle) * corner, step + (round ? width : 0.0f), angle, round);
                }
            }
            at += arc;
        }
    }
}

// Adds a mask inside another one (0: none) and gives its number for the quads' flags
u32 System::Impl::addMask(Quad mask, u32 inside, i32 index) {
    if (masks.size() >= kMaxMasks) {
        if (!std::exchange(masksFull, true)) warn("UI: more than " + std::to_string(kMaxMasks) + " masks in one frame, the rest is drawn whole");
        return inside;
    }
    mask.flags = kQuadMask | mask.flags | (inside << kQuadMaskShift);
    mask.clip[0] = mask.clip[1] = mask.clip[2] = mask.clip[3] = 0.0f; // draws nothing itself
    masks.push_back(mask);
    maskBoxes.push_back(static_cast<u32>(index));
    return static_cast<u32>(masks.size());
}

constexpr u32 kEverything = (1u << kTransitionProps) - 1u, kTransform = 1u << 8; // of lerpLook

// mask: the one around the node (0: none)
void System::Impl::emitNode(Screen& s, i32 index, f32 opacity, const f32 clip[4], u32 mask) {
    RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    Look v = lookOf(d.visual);
    v.sweep = d.sweep;
    const i32 si = s.stateIndex[n.src];
    Look held = v; // the same without what the pointer does to it, for where a click lands (only how it is moved)
    bool apart = n.pointerPlays;
    if (si >= 0)
        for (int st = 1; st < static_cast<int>(State::Count); ++st) {
            if (ghost && st == static_cast<int>(State::Dragged)) continue; // that look is for the place it came from
            const Visual& sv = s.stateVisuals[static_cast<size_t>(si)][static_cast<size_t>(st)];
            const bool pointer = movedByPointer(static_cast<State>(st));
            const auto both = [&](f32 share, u32 mask) {
                lerpLook(v, sv, share, mask);
                if (pointer) apart |= share > 0.0f && !sameMove(sv, d.visual);
                else lerpLook(held, sv, share, mask & kTransform);
            };
            if (n.propMix.empty()) {
                both(easeProgress(n.mix[st], d.transition, d.transitionDelay, d.transitionEase), kEverything);
            } else {
                for (u32 p = 0; p < kTransitionProps; ++p) {
                    const TransitionRule r = ruleOf(d, p);
                    both(easeProgress(n.propMix[p * static_cast<u32>(State::Count) + static_cast<u32>(st)], r.time, r.delay, r.ease), 1u << p);
                }
            }
        }
    const bool shownAnim = s.previewAnimNode == static_cast<i32>(n.src);
    if (shownAnim || !n.playing.empty())
        if (const Animation* anim = findAnimation(s.doc.animations, theme.animations, shownAnim ? s.previewAnim : n.playing)) {
            const bool clocked = !shownAnim && s.previewClock >= 0.0f;
            const f32 at = shownAnim ? s.previewAnimTime : clocked ? s.previewClock - waitOf(s, index) : n.animTime;
            const auto play = [&](Look& to) {
                const Look still = to;
                applyAnimation(to, *anim, at, theme);
                if (calm && !d.keepMotion && !shownAnim && !clocked) { // colors and fading stay
                    to.moveX = still.moveX, to.moveY = still.moveY, to.scale = still.scale, to.turn = still.turn;
                    to.spin = still.spin, to.lean = still.lean;
                    std::copy(std::begin(still.zoom), std::end(still.zoom), std::begin(to.zoom));
                    std::copy(std::begin(still.tilt), std::end(still.tilt), std::begin(to.tilt));
                }
            };
            play(v);
            if (apart && !n.pointerPlays) play(held);
        }
    if (!apart) held = v;
    if (n.motion.age < 1.0f) {
        const f32 left = 1.0f - easeCurve(d.moveEase, n.motion.age);
        for (Look* to : {&v, &held}) to->moveX += n.motion.shiftX * left, to->moveY += n.motion.shiftY * left;
    }
    for (Look* to : {&v, &held}) to->moveX += to->shift[0], to->moveY += to->shift[1];
    if (n.flipped) {
        v.moveX = -v.moveX;
        std::swap(v.radii[0], v.radii[1]), std::swap(v.radii[2], v.radii[3]);
    }
    const f32 pivotX = n.flipped ? 1.0f - d.pivot[0] : d.pivot[0];
    const bool evenZoom = v.zoom[0] == v.zoom[1];
    if (evenZoom) v.scale *= v.zoom[0];
    n.turnBy = n.mapTurn;
    if (!d.turnField.empty()) {
        Value tv;
        if (resolve(s, n, d.turnField, tv)) n.turnBy += static_cast<f32>(numberOf(tv));
        else missingField(s, d.turnField);
    }
    if (!ghost) {
        RNode::ShownAt& at = n.shownAt;
        at.known = true;
        at.moves = linearOf(held.spin + n.turnBy, d.kind == NodeKind::Text ? 0.0f : held.lean, held.tilt[0], held.tilt[1], held.zoom[0] * held.scale, held.zoom[1] * held.scale, at.m) ||
                   held.zoom[0] * held.scale != 1.0f || held.moveX != 0.0f || held.moveY != 0.0f;
        at.x = held.moveX, at.y = held.moveY;
    }
    // An animation's x, y and scale: the node and what is in it are drawn on a moved and scaled board
    const f32 keepScale = s.scale, keepX = s.originX, keepY = s.originY;
    if (v.moveX != 0.0f || v.moveY != 0.0f || v.scale != 1.0f) {
        if (v.scale <= 0.001f) return;
        const f32 cx = n.rect.x + n.rect.w * pivotX, cy = n.rect.y + n.rect.h * d.pivot[1];
        s.originX += (cx + v.moveX) * keepScale - cx * keepScale * v.scale;
        s.originY += (cy + v.moveY) * keepScale - cy * keepScale * v.scale;
        s.scale *= v.scale;
    }
    if (!d.colorField.empty()) { // color binding (Color or u32 rgba)
        Value cv;
        if (resolve(s, n, d.colorField, cv) && cv.size == 4) {
            u32 c = 0;
            std::memcpy(&c, cv.data, 4);
            if (d.kind == NodeKind::Text) {
                v.textColor = c;
            } else if (d.kind == NodeKind::Image) {
                v.tint = c;
            } else {
                v.solid(c);
            }
        }
    }
    if (!d.hsv[0].empty()) {
        f32 parts[3] = {};
        for (int i = 0; i < 3; ++i) {
            Value hv;
            char* end = nullptr;
            parts[i] = std::strtof(d.hsv[i].c_str(), &end); // a number, else a field
            if (*end == '\0') continue;
            if (resolve(s, n, d.hsv[i], hv)) parts[i] = static_cast<f32>(numberOf(hv));
            else missingField(s, d.hsv[i]);
        }
        const u32 c = hsvToRgba(parts[0], parts[1], parts[2]);
        if (d.kind == NodeKind::Text) v.textColor = c;
        else if (d.kind == NodeKind::Image) v.tint = c;
        else v.solid(c);
    }
    if (!d.opacityField.empty()) { // opacity binding (fades the subtree)
        Value ov;
        if (resolve(s, n, d.opacityField, ov)) v.opacity *= static_cast<f32>(std::clamp(d.opacityRange.apply(numberOf(ov)), 0.0, 1.0));
    }
    if (!d.brightnessField.empty()) { // brightness binding (images)
        Value bv;
        if (resolve(s, n, d.brightnessField, bv)) v.brightness += static_cast<f32>(numberOf(bv));
    }
    opacity *= v.opacity;
    const f32 k = s.scale;
    const Rect r{s.originX + n.rect.x * k, s.originY + n.rect.y * k, n.rect.w * k, n.rect.h * k};
    const f32 rotation = (d.rotation + v.turn) * kDegToRad;
    // Turned, slanted, tilted or stretched with everything in it: drawn straight first, then every quad and mask of it goes through the
    // map. What it is cut to is cut by masks until then, as a clip box can't turn
    f32 map[4];
    const f32 keepFacing = facing;
    const f32* outerClip = clip;
    const size_t mapQuads = quads.size(), mapMasks = masks.size();
    const bool maps = linearOf(v.spin + n.turnBy, d.kind == NodeKind::Text ? 0.0f : v.lean, v.tilt[0], v.tilt[1], evenZoom ? 1.0f : v.zoom[0], evenZoom ? 1.0f : v.zoom[1], map);
    if (maps) {
        static constexpr f32 kNoClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
        clip = kNoClip;
        ++mapped;
        if (map[0] * map[3] - map[1] * map[2] < 0.0f) facing = -facing;
    }
    const auto leave = [&] {
        if (maps) {
            const f32 px = r.x + r.w * pivotX, py = r.y + r.h * d.pivot[1];
            u32 inside = 0; // a layer's end is clipped, not what is in it
            for (size_t i = mapQuads; i < quads.size(); ++i) {
                bend(quads[i], map, px, py);
                const bool layer = (quads[i].flags & kQuadKinds) == kQuadLayer;
                if (layer && (quads[i].flags & kQuadLayerEnd)) --inside;
                if (quads[i].rect[2] > 0.0f && !inside) std::memcpy(quads[i].clip, outerClip, sizeof(quads[i].clip));
                if (layer && !(quads[i].flags & kQuadLayerEnd)) ++inside;
            }
            for (size_t i = mapMasks; i < masks.size(); ++i) bend(masks[i], map, px, py);
            --mapped;
        }
        facing = keepFacing;
        s.scale = keepScale, s.originX = keepX, s.originY = keepY;
    };
    const bool away = d.backHidden && facing < 0.0f;
    if (!ghost) n.shownAt.away = away;
    if (away) return leave();
    if (!d.mask.empty() && atlas.picture(d.mask, r.w, r.h).loading) return leave(); // whole it would be wrong
    if (!d.sweepField.empty()) {
        Value sv;
        if (resolve(s, n, d.sweepField, sv)) v.sweep = static_cast<f32>(d.sweepRange.apply(numberOf(sv)));
        else missingField(s, d.sweepField);
    }
    const auto boxMask = [&](u32 kind) {
        Quad q;
        q.rect[0] = r.x, q.rect[1] = r.y, q.rect[2] = r.w, q.rect[3] = r.h;
        q.rotation = rotation;
        q.flags = kind;
        return q;
    };
    if (v.blur > 0.0f) {
        Quad q = boxMask(kQuadBackdrop);
        std::memcpy(q.clip, clip, sizeof(q.clip));
        for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
        q.color1 = withAlpha(0xFFFFFFFFu, opacity);
        q.softness = v.blur * k;
        q.flags |= mask << kQuadMaskShift;
        quads.push_back(q);
    }
    // "blur": everything from here on goes into a layer. What cuts the node cuts the blurred layer
    const bool layered = v.layerBlur * k > 0.05f && layers < kMaxLayers && !s.panel && host.drawsLayers();
    const size_t layerAt = quads.size();
    Quad layerEnd;
    if (layered) {
        static constexpr f32 kNoClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
        std::memcpy(layerEnd.clip, clip, sizeof(layerEnd.clip));
        layerEnd.softness = v.layerBlur * k;
        layerEnd.color1 = 0xFFFFFFFFu;
        layerEnd.flags = kQuadLayer | kQuadLayerEnd | mask << kQuadMaskShift | quadBlendBits(d.blend);
        clip = kNoClip, mask = 0;
        quads.push_back(layerEnd);
        quads.back().flags = kQuadLayer;
        ++layers;
    }
    if (!d.mask.empty()) { // a picture's alpha: the node and everything in it
        const ImageInfo img = atlas.picture(d.mask, r.w, r.h);
        if (!img.valid) bindingError(s, "image assets/" + d.mask + " not found (mask)");
        else {
            Quad q = boxMask(kMaskPicture);
            q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
            mask = addMask(q, mask, index);
        }
    }
    const size_t firstQuad = quads.size();
    auto base = [&](Quad& q) {
        std::memcpy(q.clip, clip, sizeof(q.clip));
        q.rotation = rotation;
    };
    const bool flipX = d.flipX != (n.flipped && d.mirror == Node::MirrorMode::Picture);
    const bool shaped = d.kind == NodeKind::Frame && d.shape.kind != Shape::Kind::Box;
    if (d.kind != NodeKind::Text) {
        for (const Shadow& sh : *v.shadows) {
            if (shaped) {
                shapeShadow(d, v, sh, n.rect, r, k, opacity, base);
                continue;
            }
            Quad q;
            base(q);
            q.rect[0] = r.x + (sh.dx - sh.spread) * k;
            q.rect[1] = r.y + (sh.dy - sh.spread) * k;
            q.rect[2] = r.w + sh.spread * 2.0f * k;
            q.rect[3] = r.h + sh.spread * 2.0f * k;
            for (int i = 0; i < 4; ++i) q.radii[i] = std::max(0.0f, v.radii[i] + sh.spread) * k;
            q.color0 = withAlpha(sh.color.rgba, opacity);
            q.flags = kQuadShadow;
            q.softness = sh.blur * 0.5f * k;
            quads.push_back(q);
        }
    }
    if (shaped) {
        shapeFill(d, v.fill, v.fill0, v.fill1, v.gradient, v.paint, r, opacity, base);
        if (v.over) shapeFill(d, v.over->kind, v.over->c0.rgba, v.over->c1.rgba, v.over->p, v.over->stops.empty() ? nullptr : v.over, r, opacity * v.overMix, base);
        for (const Shadow& sh : *v.inner) innerShadow(d, v, sh, n.rect, r, k, opacity, base);
        if (v.strokeWidth > 0.0f) shapeStroke(d, v, n.rect, r, k, opacity, base);
    } else if (d.kind == NodeKind::Frame && (v.fill != PaintKind::None || v.strokeWidth > 0.0f || v.over || !v.inner->empty())) {
        // One quad where it can: a stroke inside the edge comes with the fill
        const bool dashed = v.dash[0] + v.dash[1] > 0.0f && v.dash[1] > 0.0f;
        const bool apartStroke = v.strokeWidth > 0.0f && (dashed || v.side != StrokeSide::Inside || v.paint || v.over || !v.inner->empty());
        const auto box = [&](PaintKind kind, u32 c0, u32 c1, const f32 gradient[4], const Paint* paint, f32 alpha, bool stroked) {
            Quad q;
            base(q);
            q.rect[0] = r.x, q.rect[1] = r.y, q.rect[2] = r.w, q.rect[3] = r.h;
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
            if (paint) {
                const ImageInfo img = paintPicture(*paint, r.w, r.h);
                if (!img.valid) return;
                q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
                q.color0 = withAlpha(0xFFFFFFFFu, alpha);
                q.flags = kQuadImage;
            } else {
                q.color0 = kind == PaintKind::None ? 0u : withAlpha(c0, alpha);
                q.color1 = withAlpha(c1, alpha);
                std::memcpy(q.gradient, gradient, sizeof(q.gradient));
                q.flags = kQuadShape | (kind == PaintKind::Linear ? kQuadLinear : kind == PaintKind::Radial ? kQuadRadial : 0u);
                if (stroked) {
                    q.strokeWidth = v.strokeWidth * k;
                    q.strokeColor = withAlpha(v.strokeColor, opacity);
                }
            }
            quads.push_back(q);
        };
        if (v.fill != PaintKind::None || !apartStroke) box(v.fill, v.fill0, v.fill1, v.gradient, v.paint, opacity, v.strokeWidth > 0.0f && !apartStroke);
        if (v.over) box(v.over->kind, v.over->c0.rgba, v.over->c1.rgba, v.over->p, v.over->stops.empty() ? nullptr : v.over, opacity * v.overMix, false);
        for (const Shadow& sh : *v.inner) innerShadow(d, v, sh, n.rect, r, k, opacity, base);
        if (apartStroke && dashed) dashedBox(d, v, r, k, rotation, opacity, base);
        else if (apartStroke) {
            const f32 grow = (v.side == StrokeSide::Inside ? 0.0f : v.side == StrokeSide::Center ? 0.5f : 1.0f) * v.strokeWidth * k;
            Quad q;
            base(q);
            q.rect[0] = r.x - grow, q.rect[1] = r.y - grow, q.rect[2] = r.w + grow * 2.0f, q.rect[3] = r.h + grow * 2.0f;
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] > 0.0f ? v.radii[i] * k + grow : 0.0f;
            q.strokeWidth = v.strokeWidth * k;
            q.strokeColor = withAlpha(v.strokeColor, opacity);
            q.flags = kQuadShape;
            quads.push_back(q);
        }
    }
    const std::string* imagePath = d.kind == NodeKind::Image ? imagePathOf(s, n, d) : nullptr;
    u32 ownMask = mask;
    if (imagePath) {
        ImageInfo img = atlas.picture(*imagePath, 0.0f, 0.0f); // an .svg: only its size, the picture follows once it is known how large it is drawn
        if (!img.valid) bindingError(s, "image assets/" + *imagePath + " not found");
        if (!d.imageField.empty() && n.listIndex < 0 && !s.worldTemplate && atlas.streaming()) {
            if (img.loading && !n.shownImage.empty()) {
                imagePath = &n.shownImage;
                img = atlas.picture(*imagePath, 0.0f, 0.0f);
            } else if (img.valid && !img.loading) n.shownImage = *imagePath;
        }
        if (img.loading) img.valid = false;
        Rect to = r; // where the picture goes: "fit" leaves room beside it or cuts it
        f32 cutX = 0.0f, cutY = 0.0f; // of the picture, on each side
        const bool sliced = d.slice[0] > 0 || d.slice[1] > 0 || d.slice[2] > 0 || d.slice[3] > 0;
        f32 tileW = 0.0f, tileH = 0.0f;
        if (img.valid) {
            const f32 iw = static_cast<f32>(img.width), ih = static_cast<f32>(img.height);
            if (d.tile) {
                tileW = std::max((d.tileSize[0] > 0.0f ? d.tileSize[0] : iw) * k, 1.0f), tileH = std::max((d.tileSize[1] > 0.0f ? d.tileSize[1] : ih) * k, 1.0f);
                img = atlas.picture(*imagePath, tileW, tileH);
            } else if (sliced) img = atlas.picture(*imagePath, iw * k, ih * k);
            else {
                f32 fullW = r.w, fullH = r.h;
                if (d.fit != ImageFit::Fill && iw > 0.0f && ih > 0.0f) {
                    const f32 across = r.w / iw, down = r.h / ih, times = d.fit == ImageFit::Contain ? std::min(across, down) : std::max(across, down);
                    fullW = iw * times, fullH = ih * times;
                    if (d.fit == ImageFit::Contain) to = {r.x + (r.w - fullW) * 0.5f, r.y + (r.h - fullH) * 0.5f, fullW, fullH};
                    else if (fullW > 0.0f && fullH > 0.0f) cutX = (1.0f - r.w / fullW) * 0.5f, cutY = (1.0f - r.h / fullH) * 0.5f;
                }
                img = atlas.picture(*imagePath, fullW, fullH);
                const f32 du = (img.u1 - img.u0) * cutX, dv = (img.v1 - img.v0) * cutY;
                img.u0 += du, img.u1 -= du, img.v0 += dv, img.v1 -= dv;
            }
        }
        if (img.valid) {
            const u32 tint = withAlpha(v.tint, opacity);
            // Brightness: the shader mixes the picture toward color1 by its alpha (white for +, black for -)
            const f32 bright = std::clamp(v.brightness, -1.0f, 1.0f);
            const u8 mixAmount = static_cast<u8>(std::lround(std::fabs(bright) * 255.0f));
            const u32 brightness = bright >= 0.0f ? rgba(255, 255, 255, mixAmount) : rgba(0, 0, 0, mixAmount);
            auto piece = [&](f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1) {
                if (x1 <= x0 || y1 <= y0) return;
                Quad q;
                base(q);
                q.rect[0] = x0;
                q.rect[1] = y0;
                q.rect[2] = x1 - x0;
                q.rect[3] = y1 - y0;
                q.uv[0] = u0;
                q.uv[1] = v0;
                q.uv[2] = u1;
                q.uv[3] = v1;
                q.color0 = tint;
                q.color1 = brightness;
                q.flags = kQuadImage;
                if (!sliced && !d.tile)
                    for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
                quads.push_back(q);
            };
            std::vector<GradientStop> gradient;
            if (!d.gradientField.empty()) {
                Value gv;
                if (resolve(s, n, d.gradientField, gv) && gv.kind == ValueKind::String)
                    gradient = parseGradient(*static_cast<const std::string*>(gv.data));
                else
                    missingField(s, d.gradientField);
            }
            if (d.tile) {
                const auto start = [&](f32 speed, f32 size) { // of the first one, at or before the box's edge
                    const f32 moved = static_cast<f32>(std::fmod(time * static_cast<f64>(calm ? 0.0f : speed * k), static_cast<f64>(size)));
                    return moved > 0.0f ? moved - size : moved;
                };
                if (v.radii[0] > 0.0f || v.radii[1] > 0.0f || v.radii[2] > 0.0f || v.radii[3] > 0.0f) {
                    Quad q = boxMask(0);
                    for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
                    ownMask = addMask(q, ownMask, index);
                }
                constexpr size_t kMostTiles = 4096;
                const size_t before = quads.size();
                for (f32 y = start(d.tileSpeed[1], tileH); y < r.h && quads.size() < before + kMostTiles; y += tileH)
                    for (f32 x = start(d.tileSpeed[0], tileW); x < r.w && quads.size() < before + kMostTiles; x += tileW) {
                        const f32 x0 = std::max(x, 0.0f), y0 = std::max(y, 0.0f), x1 = std::min(x + tileW, r.w), y1 = std::min(y + tileH, r.h);
                        const f32 ua = flipX ? img.u1 : img.u0, ub = flipX ? img.u0 : img.u1, va = d.flipY ? img.v1 : img.v0, vb = d.flipY ? img.v0 : img.v1;
                        piece(r.x + x0, r.y + y0, r.x + x1, r.y + y1, ua + (ub - ua) * (x0 - x) / tileW, va + (vb - va) * (y0 - y) / tileH, ua + (ub - ua) * (x1 - x) / tileW,
                              va + (vb - va) * (y1 - y) / tileH);
                    }
            } else if (!gradient.empty() && !sliced) {
                // One piece per stop interval inside the picture, each a linear tint from its left colour to its right one
                // (the shader multiplies the texel by color0 → strokeColor for an image quad with kQuadLinear)
                std::vector<f32> cuts{0.0f};
                for (const GradientStop& g : gradient)
                    if (g.pos > cuts.back() && g.pos < 1.0f) cuts.push_back(g.pos);
                cuts.push_back(1.0f);
                const f32 ua = flipX ? img.u1 : img.u0, ub = flipX ? img.u0 : img.u1;
                for (size_t i = 0; i + 1 < cuts.size(); ++i) {
                    const size_t before = quads.size();
                    piece(to.x + to.w * cuts[i], to.y, to.x + to.w * cuts[i + 1], to.y + to.h, ua + (ub - ua) * cuts[i], d.flipY ? img.v1 : img.v0,
                          ua + (ub - ua) * cuts[i + 1], d.flipY ? img.v0 : img.v1);
                    if (quads.size() == before) continue;
                    Quad& q = quads.back();
                    q.flags |= kQuadLinear;
                    q.gradient[0] = 0.0f, q.gradient[1] = 0.5f, q.gradient[2] = 1.0f, q.gradient[3] = 0.5f;
                    q.color0 = mulColor(tint, gradientAt(gradient, cuts[i]));
                    q.strokeColor = mulColor(tint, gradientAt(gradient, cuts[i + 1]));
                    for (f32& radius : q.radii) radius = 0.0f;
                }
            } else if (!sliced) {
                piece(to.x, to.y, to.x + to.w, to.y + to.h, flipX ? img.u1 : img.u0, d.flipY ? img.v1 : img.v0, flipX ? img.u0 : img.u1,
                      d.flipY ? img.v0 : img.v1);
            } else { // 9-slice: margins are source pixels = logical units
                const f32 du = (img.u1 - img.u0) / static_cast<f32>(img.width), dv = (img.v1 - img.v0) / static_cast<f32>(img.height);
                const f32 xs[4] = {r.x, r.x + d.slice[0] * k, r.x + r.w - d.slice[2] * k, r.x + r.w};
                const f32 ys[4] = {r.y, r.y + d.slice[1] * k, r.y + r.h - d.slice[3] * k, r.y + r.h};
                const f32 us[4] = {img.u0, img.u0 + d.slice[0] * du, img.u1 - d.slice[2] * du, img.u1};
                const f32 vs[4] = {img.v0, img.v0 + d.slice[1] * dv, img.v1 - d.slice[3] * dv, img.v1};
                for (int yi = 0; yi < 3; ++yi)
                    for (int xi = 0; xi < 3; ++xi) piece(xs[xi], ys[yi], xs[xi + 1], ys[yi + 1], us[xi], vs[yi], us[xi + 1], vs[yi + 1]);
            }
        }
    }
    if (mapped && d.kind == NodeKind::Text && n.shaped.plain && (n.shaped.width > n.rect.w || (d.multiline && n.shaped.height > n.rect.h))) { // a clip box can't turn: a mask does
        Quad q = boxMask(0);
        q.rotation = 0.0f;
        ownMask = addMask(q, ownMask, index);
    }
    if (d.kind == NodeKind::Text) emitText(s, n, d, v, opacity, clip, index == s.editing && std::fmod(std::max(0.0, time - edit.touched), 1.0) < 0.6);
    if (d.kind == NodeKind::Text && !v.shadows->empty()) { // behind all of its letters, softer and moved
        letters.clear();
        for (const Shadow& sh : *v.shadows)
            for (size_t i = firstQuad; i < quads.size(); ++i) {
                if ((quads[i].flags & kQuadKinds) != kQuadGlyph) continue;
                Quad q = quads[i];
                q.rect[0] += sh.dx * k, q.rect[1] += sh.dy * k;
                q.color0 = withAlpha(sh.color.rgba, opacity * static_cast<f32>(q.color0 >> 24) / 255.0f);
                q.flags &= ~(3u << 4); // one color
                const f32 soft = std::max(1.0f, std::min(sh.blur * k, q.sdfScale)); // the letters' pictures know how far the edge is only near it
                const f32 wide = (q.strokeWidth + sh.spread * k) / soft;
                q.sdfScale /= soft;
                q.strokeWidth = std::max(wide, 0.0f), q.strokeColor = q.color0;
                letters.push_back(q);
            }
        quads.insert(quads.begin() + static_cast<std::ptrdiff_t>(firstQuad), letters.begin(), letters.end());
    }
    // Its own quads through the mask around it, and through a sweep that leaves part of a turn
    if (const f32 share = std::clamp(v.sweep, 0.0f, 1.0f); share <= 0.0f) quads.resize(firstQuad);
    else if (ownMask || share < 1.0f) {
        u32 own = ownMask;
        if (share < 1.0f && quads.size() > firstQuad) {
            Quad q = boxMask(kMaskSweep);
            if (v.side != StrokeSide::Inside) { // nor the stroke outside the edge
                const f32 edge = v.strokeWidth * 2.0f * k;
                q.rect[0] -= edge, q.rect[1] -= edge, q.rect[2] += edge * 2.0f, q.rect[3] += edge * 2.0f;
            }
            for (const Shadow& sh : *v.shadows) { // the box must not cut what reaches over the node
                const f32 grow = std::max(0.0f, sh.spread + sh.blur + std::max(std::fabs(sh.dx), std::fabs(sh.dy))) * k + r.x - q.rect[0];
                if (grow <= 0.0f) continue;
                q.rect[0] = r.x - grow, q.rect[1] = r.y - grow, q.rect[2] = r.w + grow * 2.0f, q.rect[3] = r.h + grow * 2.0f;
            }
            q.gradient[0] = d.sweepFrom * kDegToRad;
            q.gradient[1] = share * 360.0f * kDegToRad * (d.sweepBack ? -1.0f : 1.0f);
            own = addMask(q, ownMask, index);
        }
        for (size_t i = firstQuad; i < quads.size(); ++i) quads[i].flags |= own << kQuadMaskShift;
    }
    if (d.blend != BlendMode::Normal && !layered)
        for (size_t i = firstQuad; i < quads.size(); ++i)
            if (const u32 kind = quads[i].flags & kQuadKinds; kind != kQuadShadow) quads[i].flags |= quadBlendBits(d.blend);
    // Focus indicator (when moving with gamepad/keyboard)
    const bool previewFocus = s.previewNode == static_cast<i32>(n.src) && s.previewState == State::Focus;
    if (((index == s.focus && (focusVisible || focusAlways)) || previewFocus) && !ghost && (d.widget != WidgetKind::None || !d.dragGroup.empty() || !d.dropGroup.empty()) &&
        d.widget != WidgetKind::List) {
        Quad q;
        base(q);
        const f32 pad = 3.0f * k;
        q.rect[0] = r.x - pad;
        q.rect[1] = r.y - pad;
        q.rect[2] = r.w + pad * 2;
        q.rect[3] = r.h + pad * 2;
        for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k + pad;
        q.strokeWidth = 2.0f * k;
        q.strokeColor = theme.color({0, "focus"}, rgba(255, 210, 80, 255));
        q.flags = kQuadShape;
        quads.push_back(q);
    }
    emitParticles(s, n, d, r, k, opacity, clip, ownMask);
    quadBoxes.resize(quads.size(), static_cast<u32>(index)); // all quads since the last node's
    // Children
    f32 childClip[4] = {clip[0], clip[1], clip[2], clip[3]};
    if (d.clip && mapped) {
        Quad q = boxMask(0);
        q.rotation = 0.0f;
        if (d.clipRound)
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
        if (n.end > static_cast<u32>(index) + 1) mask = addMask(q, mask, index);
    } else if (d.clip) {
        childClip[0] = std::max(clip[0], r.x);
        childClip[1] = std::max(clip[1], r.y);
        childClip[2] = std::min(clip[2], r.x + r.w);
        childClip[3] = std::min(clip[3], r.y + r.h);
        if (d.clipRound && (v.radii[0] > 0.0f || v.radii[1] > 0.0f || v.radii[2] > 0.0f || v.radii[3] > 0.0f) && n.end > static_cast<u32>(index) + 1) {
            Quad q = boxMask(0);
            q.rotation = 0.0f; // children don't turn with the node
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
            mask = addMask(q, mask, index);
        }
    }
    for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end))
        if (s.nodes[static_cast<size_t>(c)].visible && !s.isTip[s.nodes[static_cast<size_t>(c)].src]) emitNode(s, c, opacity, childClip, mask);
    if (d.widget == WidgetKind::List && !s.leaving.empty() && !ghost && !mapped) emitLeaving(s, index, childClip, 1.0f);
    if (layered) {
        --layers;
        f32 all[4] = {1e9f, 1e9f, -1e9f, -1e9f};
        for (size_t i = layerAt + 1; i < quads.size(); ++i) {
            f32 box[4];
            quadBounds(quads[i], box);
            if (box[0] >= box[2] || box[1] >= box[3]) continue;
            for (int side = 0; side < 4; ++side) all[side] = side < 2 ? std::min(all[side], box[side]) : std::max(all[side], box[side]);
        }
        if (all[0] < all[2]) {
            const f32 reach = layerEnd.softness + 1.0f;
            layerEnd.rect[0] = all[0] - reach, layerEnd.rect[1] = all[1] - reach;
            layerEnd.rect[2] = all[2] - all[0] + reach * 2.0f, layerEnd.rect[3] = all[3] - all[1] + reach * 2.0f;
            std::memcpy(quads[layerAt].rect, layerEnd.rect, sizeof(layerEnd.rect));
            quads.push_back(layerEnd);
        } else quads.resize(layerAt); // nothing in it
        quadBoxes.resize(quads.size(), static_cast<u32>(index));
    }
    leave();
}

// The carried node once more: at the pointer, or over the place the focus is on
void System::Impl::emitCarried() {
    Screen* s = carry.active ? find(carry.from.screen) : nullptr;
    if (!s || s->nodes.empty()) return;
    const i32 index = indexOf(*s, carry.from);
    if (index < 0) return; // its row scrolled out of a virtual list: what it is still goes with the action
    mirror(*s);
    const Rect r = s->nodes[static_cast<size_t>(index)].rect;
    const f32 grabX = s->nodes[static_cast<size_t>(index)].flipped ? r.w - carry.grabX : carry.grabX;
    f32 x = carry.x - (r.x + grabX) * s->scale - s->originX, y = carry.y - (r.y + carry.grabY) * s->scale - s->originY; // pixels
    if (carry.pad) {
        x = 0.0f, y = -10.0f * s->scale;
        if (const i32 to = s->focus; to >= 0 && to < static_cast<i32>(s->nodes.size())) {
            const Rect t = s->nodes[static_cast<size_t>(to)].rect;
            x += (t.x + (t.w - r.w) * 0.5f - r.x) * s->scale, y += (t.y + (t.h - r.h) * 0.5f - r.y) * s->scale;
        }
    }
    const f32 noClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f}, keepX = s->originX, keepY = s->originY;
    s->originX += x, s->originY += y;
    ghost = true;
    emitNode(*s, index, 0.9f, noClip);
    ghost = false;
    s->originX = keepX, s->originY = keepY;
    mirror(*s);
}

// Lays the screen out; again when a virtual list turns out to need other rows
void System::Impl::arrange(Screen& s) {
    for (int pass = 0; pass < 3; ++pass) {
        layout(s, s.rootW, s.rootH);
        const bool settled = widthsSettled(s) && !std::exchange(s.again, false), reach = rowsReach(s);
        if (settled && reach) break;
        if (!reach && pass < 2) rebuild(s); // new rows need another layout
    }
}

// Where the screen's part of the display starts
void System::Impl::placeOrigin(Screen& s) const {
    if (s.panel) {
        s.originX = s.originY = 0.0f;
        return;
    }
    s.originX = s.hasPart ? s.part.x : viewX;
    s.originY = s.hasPart ? s.part.y : viewY;
}

void System::Impl::prepare(Screen& s) {
    placeOrigin(s);
    const f32 viewportW = s.hasPart ? std::max(1.0f, s.part.width) : viewW, viewportH = s.hasPart ? std::max(1.0f, s.part.height) : viewH;
    const f32* covered = s.hasPart ? s.part.safe : viewSafe;
    applyShape(s, s.hasPart ? ScreenShape::of(viewportW, viewportH, s.part.dpi, s.part.device) : ScreenShape::of(viewportW, viewportH, viewDpi, viewDevice));
    if (s.rebuild) rebuild(s);
    else if (!s.listCounts.empty() && !rebind(s)) rebuild(s, true);
    const f32 bw = std::max(1.0f, s.doc.boardW), bh = std::max(1.0f, s.doc.boardH);
    if (s.panel) {
        s.scale = s.density > 0.0f ? s.density : 1.0f;
        s.rootW = bw, s.rootH = bh;
        std::fill(std::begin(s.safe), std::end(s.safe), 0.0f);
        s.mirrored = mirrored;
        return arrange(s);
    }
    s.scale = std::min(viewportW / bw, viewportH / bh) * uiScale;
    if (s.scale <= 0.0f) s.scale = 1.0f;
    s.rootW = viewportW / s.scale;
    s.rootH = viewportH / s.scale;
    for (int i = 0; i < 4; ++i) s.safe[i] = std::max(covered[i], safeMargin * (i % 2 ? viewportW : viewportH)) / s.scale;
    s.mirrored = mirrored;
    if (s.mirrored) std::swap(s.safe[1], s.safe[3]);
    arrange(s);
}

} // namespace mkui
