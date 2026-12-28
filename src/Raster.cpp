#include "mkui/Raster.h"

#include "mkui/Host.h"
#include "mkui/Vector.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mkui {
namespace {

struct Color {
    f32 r = 0, g = 0, b = 0, a = 0;
};

Color unpack(u32 c) {
    constexpr f32 k = 1.0f / 255.0f;
    return {static_cast<f32>(c & 0xFF) * k, static_cast<f32>((c >> 8) & 0xFF) * k, static_cast<f32>((c >> 16) & 0xFF) * k, static_cast<f32>(c >> 24) * k};
}
f32 saturate(f32 v) { return std::clamp(v, 0.0f, 1.0f); }
f32 mix(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
Color mix(const Color& a, const Color& b, f32 t) { return {mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t), mix(a.a, b.a, t)}; }
Color premultiplied(const Color& c, f32 coverage) {
    const f32 a = c.a * coverage;
    return {c.r * a, c.g * a, c.b * a, a};
}

// Linear filtering, clamped at the edge, like the shader's sampler
template <int Channels>
void sample(const u8* atlas, f32 u, f32 v, f32 out[Channels]) {
    const f32 x = u * static_cast<f32>(kAtlasSize) - 0.5f, y = v * static_cast<f32>(kAtlasSize) - 0.5f;
    const f32 fx = std::floor(x), fy = std::floor(y);
    const auto inside = [](f32 i) { return static_cast<size_t>(std::clamp(i, 0.0f, static_cast<f32>(kAtlasSize - 1))); };
    const size_t x0 = inside(fx), x1 = inside(fx + 1.0f), y0 = inside(fy) * kAtlasSize, y1 = inside(fy + 1.0f) * kAtlasSize;
    const f32 tx = x - fx, ty = y - fy;
    for (int c = 0; c < Channels; ++c) {
        const auto texel = [&](size_t column, size_t row) { return static_cast<f32>(atlas[(row + column) * Channels + static_cast<size_t>(c)]); };
        out[c] = mix(mix(texel(x0, y0), texel(x1, y0), tx), mix(texel(x0, y1), texel(x1, y1), tx), ty) / 255.0f;
    }
}

// A page of an atlas, and what its u coordinates have too much
template <int Channels>
struct Page {
    const u8* pixels = nullptr;
    f32 first = 0.0f;
    Page(const u8* atlas, u32 pages, const Quad& q) {
        const u32 page = atlasPage(q);
        if (!atlas || page >= pages) return;
        pixels = atlas + static_cast<size_t>(page) * kAtlasSize * kAtlasSize * Channels;
        first = static_cast<f32>(page);
    }
    void sample(f32 u, f32 v, f32 out[Channels]) const {
        if (pixels) mkui::sample<Channels>(pixels, u - first, v, out);
    }
};

// PSMain of mkui_quad.hlsl; x, y: pixels from the box center before rotation
struct Shader {
    const Quad& q;
    Page<1> glyphs;
    Page<4> images;
    u32 kind, paint;
    f32 hx, hy;
    Color c0, c1, stroke;

    Shader(const Quad& quad, const AtlasPixels& a)
        : q(quad), glyphs(a.glyphs, a.glyphPages, quad), images(a.images, a.imagePages, quad), kind(quad.flags & kQuadKinds), paint((quad.flags >> 4) & 3), hx(quad.rect[2] * 0.5f), hy(quad.rect[3] * 0.5f),
          c0(unpack(quad.color0)), c1(unpack(quad.color1)), stroke(unpack(quad.strokeColor)) {}

    f32 distance(f32 x, f32 y) const {
        const f32 corner = x > 0.0f ? (y > 0.0f ? q.radii[2] : q.radii[1]) : (y > 0.0f ? q.radii[3] : q.radii[0]);
        const f32 r = std::min(corner, std::min(hx, hy));
        const f32 dx = std::fabs(x) - hx + r, dy = std::fabs(y) - hy + r;
        const f32 ox = std::max(dx, 0.0f), oy = std::max(dy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - r;
    }
    f32 along(f32 u, f32 v) const { // a linear gradient's 0..1
        const f32 bx = q.gradient[2] - q.gradient[0], by = q.gradient[3] - q.gradient[1];
        return saturate(((u - q.gradient[0]) * bx + (v - q.gradient[1]) * by) / std::max(bx * bx + by * by, 1e-6f));
    }
    // How far inside the glyph's edge, in screen pixels. Never past its box in the atlas: the next glyph is there
    f32 inside(f32 u, f32 v) const {
        f32 s = 0.0f;
        glyphs.sample(mix(q.uv[0], q.uv[2], saturate(u)), mix(q.uv[1], q.uv[3], saturate(v)), &s);
        return (s - 0.5f) * q.sdfScale;
    }
    Color at(f32 x, f32 y) const {
        const f32 u = (x + hx) / std::max(q.rect[2], 1e-3f), v = (y + hy) / std::max(q.rect[3], 1e-3f);
        if (kind == kQuadGlyph) {
            const f32 in = inside(u, v), a = saturate(in + 0.5f);
            Color out = premultiplied(paint == 1 ? mix(c0, c1, along(u, v)) : c0, a);
            if (q.strokeWidth > 0.0f) {
                const Color o = premultiplied(stroke, saturate(in + 0.5f + q.strokeWidth) - a);
                out = {out.r + o.r, out.g + o.g, out.b + o.b, out.a + o.a};
            }
            return out;
        }
        const f32 d = distance(x, y);
        if (kind == kQuadShadow) {
            const f32 blur = std::max(q.softness, 0.5f), t = saturate((d + blur) / (2.0f * blur));
            return premultiplied(c0, 1.0f - t * t * (3.0f - 2.0f * t));
        }
        Color fill = c0;
        if (kind == kQuadImage) {
            const Color tint = paint == 1 ? mix(c0, stroke, along(u, v)) : c0;
            f32 t[4] = {};
            images.sample(mix(q.uv[0], q.uv[2], saturate(u)), mix(q.uv[1], q.uv[3], saturate(v)), t);
            fill = {mix(t[0] * tint.r, c1.r, c1.a), mix(t[1] * tint.g, c1.g, c1.a), mix(t[2] * tint.b, c1.b, c1.a), t[3] * tint.a};
        } else if (paint == 1) fill = mix(c0, c1, along(u, v));
        else if (paint == 2) {
            const f32 rx = (u - q.gradient[0]) / std::max(q.gradient[2], 1e-4f), ry = (v - q.gradient[1]) / std::max(q.gradient[3], 1e-4f);
            fill = mix(c0, c1, saturate(std::sqrt(rx * rx + ry * ry)));
        }
        const f32 coverage = saturate(0.5f - d);
        const f32 inner = q.strokeWidth > 0.0f ? saturate(0.5f - (d + q.strokeWidth)) : coverage;
        const Color f = premultiplied(fill, inner), s = premultiplied(stroke, coverage - inner);
        return {f.r + s.r, f.g + s.g, f.b + s.b, f.a + s.a};
    }
};

// maskCoverage of mkui_quad.hlsl: how much of the pixel at x, y the quad's masks let through
struct Masks {
    struct One {
        const Quad* q;
        f32 hx, hy, cx, cy, co, si, shear;
        f32 dirX, dirY, edgeX, edgeY; // a sweep: its middle, and half its angle
    };
    One list[kMaxMaskDepth] = {};
    u32 count = 0;
    const AtlasPixels& atlases;

    Masks(const Quad& quad, const AtlasPixels& a, const std::vector<Quad>* quads) : atlases(a) {
        for (u32 index = quadMask(quad.flags); quads && index && index <= quads->size() && count < kMaxMaskDepth;) {
            const Quad& m = (*quads)[index - 1];
            One& o = list[count++];
            o.q = &m;
            o.hx = m.rect[2] * 0.5f, o.hy = m.rect[3] * 0.5f, o.cx = m.rect[0] + o.hx, o.cy = m.rect[1] + o.hy;
            o.co = std::cos(m.rotation), o.si = std::sin(m.rotation), o.shear = quadShear(m.flags);
            const f32 middle = m.gradient[0] + m.gradient[1] * 0.5f, half = std::fabs(m.gradient[1]) * 0.5f;
            o.dirX = std::sin(middle), o.dirY = -std::cos(middle), o.edgeX = std::sin(half), o.edgeY = std::cos(half);
            index = quadMask(m.flags);
        }
    }
    f32 at(f32 px, f32 py) const {
        f32 out = 1.0f;
        for (u32 i = 0; i < count; ++i) {
            const One& o = list[i];
            const f32 dx = px - o.cx, dy = py - o.cy, y = dy * o.co - dx * o.si, x = dx * o.co + dy * o.si + o.shear * y;
            out *= saturate(0.5f - Shader(*o.q, atlases).distance(x, y));
            const u32 kind = o.q->flags & (3u << 4);
            if (kind == kMaskSweep) {
                const f32 across = std::fabs(x * o.dirY - y * o.dirX), along = x * o.dirX + y * o.dirY;
                const f32 on = std::max(across * o.edgeX + along * o.edgeY, 0.0f);
                const f32 ex = across - o.edgeX * on, ey = along - o.edgeY * on, side = o.edgeY * across - o.edgeX * along;
                out *= saturate(0.5f - std::sqrt(ex * ex + ey * ey) * (side > 0.0f ? 1.0f : side < 0.0f ? -1.0f : 0.0f));
            } else if (kind == kMaskPicture) {
                f32 t[4] = {};
                const f32 u = saturate((x + o.hx) / std::max(o.q->rect[2], 1e-3f)), v = saturate((y + o.hy) / std::max(o.q->rect[3], 1e-3f));
                Page<4>(atlases.images, atlases.imagePages, *o.q).sample(mix(o.q->uv[0], o.q->uv[2], u), mix(o.q->uv[1], o.q->uv[3], v), t);
                out *= t[3];
            }
        }
        return out;
    }
};

// The canvas pixels a quad may touch, and where each lies in it
struct Area {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    f32 cx, cy, co = 1.0f, si = 0.0f, shear;
    bool plain; // neither rotated nor slanted

    Area(const Quad& q, const Canvas& canvas) : cx(q.rect[0] + q.rect[2] * 0.5f), cy(q.rect[1] + q.rect[3] * 0.5f), shear(quadShear(q.flags)) {
        plain = q.rotation == 0.0f && shear == 0.0f;
        const f32 margin = q.softness * 2.0f + 1.0f;
        f32 w = q.rect[2] * 0.5f + margin, h = q.rect[3] * 0.5f + margin;
        if (!plain) {
            co = std::cos(q.rotation), si = std::sin(q.rotation);
            w += std::fabs(shear) * h;
            const f32 rw = std::fabs(co) * w + std::fabs(si) * h;
            h = std::fabs(si) * w + std::fabs(co) * h, w = rw;
        }
        // A pixel counts when its center is inside
        const auto first = [](f32 v, u32 size) { return static_cast<int>(std::ceil(std::clamp(v, 0.0f, static_cast<f32>(size)) - 0.5f)); };
        x0 = first(std::max(cx - w, q.clip[0]), canvas.width), x1 = first(std::min(cx + w, q.clip[2]), canvas.width);
        y0 = first(std::max(cy - h, q.clip[1]), canvas.height), y1 = first(std::min(cy + h, q.clip[3]), canvas.height);
    }
    void local(int px, int py, f32& x, f32& y) const {
        x = static_cast<f32>(px) + 0.5f - cx, y = static_cast<f32>(py) + 0.5f - cy;
        if (plain) return;
        const f32 rx = x * co + y * si;
        y = y * co - x * si;
        x = rx + shear * y;
    }
};

u8 toByte(f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

void blend(u8* p, const Color& c, BlendMode mode) {
    if (c.a <= 0.0f) return;
    const f32 keep = 1.0f - c.a;
    if (mode != BlendMode::Normal) {
        const f32 from[3] = {c.r, c.g, c.b};
        for (int i = 0; i < 3; ++i) {
            const f32 behind = static_cast<f32>(p[i]);
            p[i] = toByte(mode == BlendMode::Invert     ? from[i] * (255.0f - behind) + behind * (1.0f - from[i])
                          : mode == BlendMode::Add      ? from[i] * 255.0f + behind
                          : mode == BlendMode::Multiply ? from[i] * behind + behind * keep
                                                        : from[i] * (255.0f - behind) + behind);
        }
        p[3] = toByte(c.a * 255.0f + static_cast<f32>(p[3]) * keep);
        return;
    }
    p[0] = toByte(c.r * 255.0f + static_cast<f32>(p[0]) * keep);
    p[1] = toByte(c.g * 255.0f + static_cast<f32>(p[1]) * keep);
    p[2] = toByte(c.b * 255.0f + static_cast<f32>(p[2]) * keep);
    p[3] = toByte(c.a * 255.0f + static_cast<f32>(p[3]) * keep);
}

} // namespace

void Canvas::clear(u32 w, u32 h, u32 color) {
    width = w, height = h;
    pixels.assign(static_cast<size_t>(w) * h * 4, 0);
    if (color) flatten(*this, color);
}

void flatten(Canvas& canvas, u32 behind) {
    const Color c = premultiplied(unpack(behind), 1.0f);
    for (size_t i = 0; i < canvas.pixels.size(); i += 4) {
        u8* p = &canvas.pixels[i];
        const f32 room = 1.0f - static_cast<f32>(p[3]) / 255.0f;
        if (room <= 0.0f) continue;
        p[0] = toByte(static_cast<f32>(p[0]) + c.r * 255.0f * room);
        p[1] = toByte(static_cast<f32>(p[1]) + c.g * 255.0f * room);
        p[2] = toByte(static_cast<f32>(p[2]) + c.b * 255.0f * room);
        p[3] = toByte(static_cast<f32>(p[3]) + c.a * 255.0f * room);
    }
}

namespace {

// A part of a canvas, blurred. The canvas ends somewhere: what is beyond doesn't count
struct Blurred {
    int x0, y0;
    u32 w, h;
    std::vector<f32> parts[4], weight;

    Blurred(const Canvas& canvas, int left, int top, int right, int bottom, f32 radius) {
        const int reach = static_cast<int>(std::ceil(std::min(radius, 1e6f)));
        x0 = std::max(left - reach, 0), y0 = std::max(top - reach, 0);
        w = static_cast<u32>(std::min(right + reach, static_cast<int>(canvas.width)) - x0), h = static_cast<u32>(std::min(bottom + reach, static_cast<int>(canvas.height)) - y0);
        weight.assign(static_cast<size_t>(w) * h, 1.0f);
        for (size_t c = 0; c < 4; ++c) {
            parts[c].resize(weight.size());
            for (u32 y = 0; y < h; ++y)
                for (u32 x = 0; x < w; ++x) parts[c][static_cast<size_t>(y) * w + x] = static_cast<f32>(canvas.at(static_cast<u32>(x0) + x, static_cast<u32>(y0) + y)[c]);
            blurCoverage(parts[c], w, h, radius);
        }
        blurCoverage(weight, w, h, radius);
    }
    f32 at(int x, int y, size_t c) const {
        const size_t i = static_cast<size_t>(y - y0) * w + static_cast<size_t>(x - x0);
        return parts[c][i] / std::max(weight[i], 1e-4f);
    }
};

// kQuadBackdrop: the canvas so far, blurred, in the quad's box
void drawBackdrop(const Quad& q, const AtlasPixels& atlases, Canvas& canvas, const Area& area, const std::vector<Quad>* quads) {
    const Blurred blurred(canvas, area.x0, area.y0, area.x1, area.y1, q.softness);
    const Shader shader(q, atlases);
    const Masks masks(q, atlases, quads);
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            f32 lx, ly;
            area.local(x, y, lx, ly);
            f32 share = saturate(0.5f - shader.distance(lx, ly)) * shader.c1.a;
            if (masks.count) share *= masks.at(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
            if (share <= 0.0f) continue;
            u8* p = &canvas.pixels[(static_cast<size_t>(y) * canvas.width + static_cast<size_t>(x)) * 4];
            for (size_t c = 0; c < 4; ++c) p[c] = toByte(mix(static_cast<f32>(p[c]), blurred.at(x, y, c), share));
        }
}

// The end of a kQuadLayer: the layer, blurred, over the canvas around it
void drawLayer(const Quad& q, const AtlasPixels& atlases, const Canvas& layer, Canvas& canvas, const std::vector<Quad>& quads) {
    Quad box = q;
    box.softness = 0.0f, box.flags &= ~kQuadShearMask;
    const Area area(box, canvas);
    if (area.x0 >= area.x1 || area.y0 >= area.y1) return;
    const Blurred blurred(layer, area.x0, area.y0, area.x1, area.y1, q.softness);
    const Masks masks(q, atlases, &quads);
    const f32 share = unpack(q.color1).a / 255.0f; // the blurred parts are bytes
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const f32 k = share * (masks.count ? masks.at(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f) : 1.0f);
            blend(&canvas.pixels[(static_cast<size_t>(y) * canvas.width + static_cast<size_t>(x)) * 4],
                  {blurred.at(x, y, 0) * k, blurred.at(x, y, 1) * k, blurred.at(x, y, 2) * k, blurred.at(x, y, 3) * k}, quadBlend(q.flags));
        }
}

} // namespace

void drawQuad(const Quad& q, const AtlasPixels& atlases, Canvas& canvas, const std::vector<Quad>* quads) {
    if (const u32 kind = q.flags & kQuadKinds; kind == kQuadMask || kind == kQuadLayer) return;
    const Area area(q, canvas);
    if (area.x0 >= area.x1 || area.y0 >= area.y1) return;
    if ((q.flags & kQuadKinds) == kQuadBackdrop) return drawBackdrop(q, atlases, canvas, area, quads);
    const Shader shader(q, atlases);
    const BlendMode mode = quadBlend(q.flags);
    const Masks masks(q, atlases, quads);
    // The even inside of a plain filled box is one color: most of a screen's pixels
    int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
    const Color solid = premultiplied(shader.c0, 1.0f);
    if (area.plain && shader.kind == kQuadShape && shader.paint == 0 && !masks.count) {
        const f32 inset = std::max({q.radii[0], q.radii[1], q.radii[2], q.radii[3], q.strokeWidth}) + 1.0f;
        const auto pixel = [](f32 v) { return static_cast<int>(std::clamp(v, -1e6f, 1e6f)); };
        ix0 = std::max(area.x0, pixel(std::ceil(q.rect[0] + inset))), ix1 = std::min(area.x1, pixel(std::floor(q.rect[0] + q.rect[2] - inset)));
        iy0 = std::max(area.y0, pixel(std::ceil(q.rect[1] + inset))), iy1 = std::min(area.y1, pixel(std::floor(q.rect[1] + q.rect[3] - inset)));
    }
    for (int y = area.y0; y < area.y1; ++y) {
        u8* row = &canvas.pixels[static_cast<size_t>(y) * canvas.width * 4];
        const bool even = y >= iy0 && y < iy1 && ix0 < ix1;
        for (int x = area.x0; x < area.x1; ++x) {
            if (even && x == ix0) {
                if (solid.a > 0.0f)
                    for (; x < ix1; ++x) blend(row + static_cast<size_t>(x) * 4, solid, mode);
                x = ix1;
                if (x >= area.x1) break;
            }
            f32 lx, ly;
            area.local(x, y, lx, ly);
            if (shader.kind == kQuadGlyph && (std::fabs(lx) > shader.hx || std::fabs(ly) > shader.hy)) continue; // the atlas has the next glyph there
            Color c = shader.at(lx, ly);
            if (masks.count) {
                const f32 m = masks.at(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
                c = {c.r * m, c.g * m, c.b * m, c.a * m};
            }
            blend(row + static_cast<size_t>(x) * 4, c, mode);
        }
    }
}

void blur(Canvas& canvas, f32 radius) {
    if (!canvas.width || !canvas.height) return;
    const int w = static_cast<int>(canvas.width), h = static_cast<int>(canvas.height);
    const Blurred blurred(canvas, 0, 0, w, h, radius);
    u8* p = canvas.pixels.data();
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (size_t c = 0; c < 4; ++c) *p++ = toByte(blurred.at(x, y, c));
}

void drawQuads(const std::vector<Quad>& quads, const AtlasPixels& atlases, Canvas& canvas) {
    std::vector<Canvas> layers;
    size_t depth = 0;
    for (const Quad& q : quads) {
        if ((q.flags & kQuadKinds) != kQuadLayer) {
            drawQuad(q, atlases, depth ? layers[depth - 1] : canvas, &quads);
        } else if (!(q.flags & kQuadLayerEnd)) {
            if (layers.size() <= depth) layers.emplace_back();
            layers[depth++].clear(canvas.width, canvas.height);
        } else if (depth) {
            --depth;
            drawLayer(q, atlases, layers[depth], depth ? layers[depth - 1] : canvas, quads);
        }
    }
}

Quad scaledQuad(Quad q, f32 factor) {
    for (f32& v : q.rect) v *= factor;
    for (f32& v : q.clip) v *= factor;
    for (f32& v : q.radii) v *= factor;
    q.strokeWidth *= factor;
    q.softness *= factor;
    q.sdfScale *= factor;
    return q;
}

f32 behindGlyph(const Quad& glyph, const AtlasPixels& atlases, const Canvas& canvas, f32 out[4], const std::vector<Quad>* quads) {
    const Area area(glyph, canvas);
    const Shader shader(glyph, atlases);
    const Masks masks(glyph, atlases, quads);
    f32 weight = 0.0f, sum[4] = {};
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            f32 lx, ly;
            area.local(x, y, lx, ly);
            if (std::fabs(lx) > shader.hx || std::fabs(ly) > shader.hy) continue;
            const f32 a = saturate(shader.inside((lx + shader.hx) / std::max(glyph.rect[2], 1e-3f), (ly + shader.hy) / std::max(glyph.rect[3], 1e-3f)) + 0.5f) *
                          (masks.count ? masks.at(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f) : 1.0f);
            if (a <= 0.0f) continue;
            const u8* p = canvas.at(static_cast<u32>(x), static_cast<u32>(y));
            for (int c = 0; c < 4; ++c) sum[c] += static_cast<f32>(p[c]) * a;
            weight += a;
        }
    for (int c = 0; c < 4; ++c) out[c] = weight > 0.0f ? sum[c] / (weight * 255.0f) : 0.0f;
    return weight;
}

} // namespace mkui
