#include "mkui/Draw.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mkui {
namespace {

struct Color {
    f32 r, g, b, a;
};

Color unpack(u32 c) {
    return {static_cast<f32>(c & 0xFF) / 255.0f, static_cast<f32>((c >> 8) & 0xFF) / 255.0f, static_cast<f32>((c >> 16) & 0xFF) / 255.0f,
            static_cast<f32>(c >> 24) / 255.0f};
}

u32 pack(const Color& c, f32 alphaScale) {
    auto byte = [](f32 v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return byte(c.r) | (byte(c.g) << 8) | (byte(c.b) << 16) | (byte(c.a * alphaScale) << 24);
}

Color lerp(const Color& a, const Color& b, f32 t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

constexpr f32 kPi = 3.14159265358979f;

// Builds one quad's triangles into a DrawList (local coordinates = pixels from the box center, before rotation)
struct Builder {
    const Quad& q;
    DrawList& out;
    f32 halfW, halfH, sinR, cosR, shear;
    u32 segments; // points per corner arc minus one
    bool textured;
    f32 page; // of its atlas
    f32 ringX[4 * 13], ringY[4 * 13];
    u32 ringCount = 0;

    Builder(const Quad& quad, DrawList& list, bool tex) : q(quad), out(list), textured(tex), page(tex ? static_cast<f32>(atlasPage(quad)) : 0.0f) {
        halfW = q.rect[2] * 0.5f;
        halfH = q.rect[3] * 0.5f;
        sinR = std::sin(q.rotation);
        cosR = std::cos(q.rotation);
        shear = quadShear(q.flags);
        f32 maxRadius = 0.0f;
        for (f32 r : q.radii) maxRadius = std::max(maxRadius, r);
        maxRadius = std::min(maxRadius, std::min(halfW, halfH));
        if ((q.flags & kQuadKinds) == kQuadShadow) maxRadius += std::max(q.softness, 0.5f); // its outer rings are round at any corner
        segments = maxRadius <= 0.0f ? 0u : std::clamp(static_cast<u32>(std::ceil(std::sqrt(maxRadius) * 1.5f)), 1u, 12u);
    }

    // Points of the rounded box grown by delta pixels (negative = inset), clockwise on screen from the top left corner
    void ring(f32 delta) {
        const f32 hx = std::max(halfW + delta, 0.0f), hy = std::max(halfH + delta, 0.0f);
        const f32 baseLimit = std::min(halfW, halfH);
        static const f32 cx[4] = {-1, 1, 1, -1}, cy[4] = {-1, -1, 1, 1};
        static const f32 start[4] = {kPi, kPi * 1.5f, 0.0f, kPi * 0.5f};
        ringCount = 0;
        for (int c = 0; c < 4; ++c) {
            f32 r = std::max(std::min(q.radii[c], baseLimit) + delta, 0.0f);
            r = std::min(r, std::min(hx, hy));
            const f32 ox = cx[c] * (hx - r), oy = cy[c] * (hy - r);
            for (u32 i = 0; i <= segments; ++i) {
                const f32 a = start[c] + (segments ? kPi * 0.5f * static_cast<f32>(i) / static_cast<f32>(segments) : 0.0f);
                ringX[ringCount] = ox + std::cos(a) * r;
                ringY[ringCount] = oy + std::sin(a) * r;
                ++ringCount;
            }
        }
    }

    Color fillAt(f32 lx, f32 ly) const {
        Color c = tintAt(lx, ly);
        if ((q.flags & kQuadKinds) != kQuadImage || (q.color1 & 0xFFFFFFu)) return c;
        const f32 light = 1.0f - static_cast<f32>(q.color1 >> 24) / 255.0f; // darker is a factor; brighter isn't one, so it isn't applied
        c.r *= light, c.g *= light, c.b *= light;
        return c;
    }

    Color tintAt(f32 lx, f32 ly) const {
        const Color c0 = unpack(q.color0);
        const u32 kind = q.flags & kQuadKinds;
        const u32 paint = (q.flags >> 4) & 0x3;
        const bool imageGradient = kind == kQuadImage && paint == 1; // tint from color0 to strokeColor (gradientField)
        const bool glyphGradient = kind == kQuadGlyph && paint == 1; // "textFill"
        if ((kind != kQuadShape && !imageGradient && !glyphGradient) || paint == 0) return c0;
        const f32 bx = (lx + halfW) / std::max(q.rect[2], 1e-3f), by = (ly + halfH) / std::max(q.rect[3], 1e-3f);
        f32 t;
        if (paint == 1) {
            const f32 ax = q.gradient[0], ay = q.gradient[1], dx = q.gradient[2] - ax, dy = q.gradient[3] - ay;
            t = ((bx - ax) * dx + (by - ay) * dy) / std::max(dx * dx + dy * dy, 1e-6f);
        } else {
            const f32 dx = (bx - q.gradient[0]) / std::max(q.gradient[2], 1e-4f), dy = (by - q.gradient[1]) / std::max(q.gradient[3], 1e-4f);
            t = std::sqrt(dx * dx + dy * dy);
        }
        return lerp(c0, unpack(imageGradient ? q.strokeColor : q.color1), std::clamp(t, 0.0f, 1.0f));
    }

    u32 vertex(f32 lx, f32 ly, u32 color) {
        DrawVertex v;
        const f32 px = lx - shear * ly; // italic shear (flags bits 16-31), before rotation; UVs stay unsheared
        v.x = q.rect[0] + halfW + px * cosR - ly * sinR;
        v.y = q.rect[1] + halfH + px * sinR + ly * cosR;
        if (textured) {
            const f32 bx = (lx + halfW) / std::max(q.rect[2], 1e-3f), by = (ly + halfH) / std::max(q.rect[3], 1e-3f);
            v.u = q.uv[0] - page + (q.uv[2] - q.uv[0]) * bx;
            v.v = q.uv[1] + (q.uv[3] - q.uv[1]) * by;
        } else {
            v.u = v.v = 0.0f;
        }
        v.color = color;
        out.vertices.push_back(v);
        return static_cast<u32>(out.vertices.size() - 1);
    }

    void tri(u32 a, u32 b, u32 c) {
        out.indices.push_back(a);
        out.indices.push_back(b);
        out.indices.push_back(c);
    }

    // Fan from the center to the ring at delta
    void fan(f32 delta, bool stroke, f32 alpha) {
        ring(delta);
        const Color s = unpack(q.strokeColor);
        const u32 center = vertex(0.0f, 0.0f, pack(stroke ? s : fillAt(0.0f, 0.0f), alpha));
        const u32 first = static_cast<u32>(out.vertices.size());
        for (u32 i = 0; i < ringCount; ++i) vertex(ringX[i], ringY[i], pack(stroke ? s : fillAt(ringX[i], ringY[i]), alpha));
        for (u32 i = 0; i < ringCount; ++i) tri(center, first + i, first + (i + 1) % ringCount);
    }

    // Band between the rings at deltaA and deltaB (same point count, so point i matches point i)
    void band(f32 deltaA, f32 alphaA, f32 deltaB, f32 alphaB, bool stroke) {
        const Color s = unpack(q.strokeColor);
        ring(deltaA);
        const u32 a = static_cast<u32>(out.vertices.size());
        for (u32 i = 0; i < ringCount; ++i) vertex(ringX[i], ringY[i], pack(stroke ? s : fillAt(ringX[i], ringY[i]), alphaA));
        ring(deltaB);
        const u32 b = static_cast<u32>(out.vertices.size());
        for (u32 i = 0; i < ringCount; ++i) vertex(ringX[i], ringY[i], pack(stroke ? s : fillAt(ringX[i], ringY[i]), alphaB));
        for (u32 i = 0; i < ringCount; ++i) {
            const u32 j = (i + 1) % ringCount;
            tri(a + i, b + i, b + j);
            tri(a + i, b + j, a + j);
        }
    }

    void build() {
        const u32 kind = q.flags & kQuadKinds;
        if (kind == kQuadGlyph) {
            const auto corner = [&](f32 x, f32 y) { return vertex(x, y, (q.flags >> 4) & 0x3 ? pack(fillAt(x, y), 1.0f) : q.color0); };
            const u32 v0 = corner(-halfW, -halfH), v1 = corner(halfW, -halfH), v2 = corner(halfW, halfH), v3 = corner(-halfW, halfH);
            tri(v0, v1, v2);
            tri(v0, v2, v3);
        } else if (kind == kQuadShadow) {
            // The shader's falloff, 1 - smoothstep(-blur, blur, distance), in straight pieces. A box smaller than its blur has no full middle
            const f32 blur = std::max(q.softness, 0.5f), inner = -std::min({blur, halfW, halfH});
            const auto shade = [blur](f32 d) {
                const f32 t = std::clamp((d + blur) / (2.0f * blur), 0.0f, 1.0f);
                return 1.0f - t * t * (3.0f - 2.0f * t);
            };
            const int steps = std::clamp(static_cast<int>(std::ceil(std::sqrt(blur) * 2.0f)), 4, 12);
            fan(inner, false, shade(inner));
            f32 from = inner;
            for (int i = 1; i <= steps; ++i) {
                const f32 to = inner + (blur - inner) * static_cast<f32>(i) / static_cast<f32>(steps);
                band(from, shade(from), to, shade(to), false);
                from = to;
            }
        } else if (q.strokeWidth > 0.0f && kind == kQuadShape) {
            const f32 sw = std::max(q.strokeWidth, 0.5f);
            fan(-sw, false, 1.0f);
            if (sw > 0.5f) band(-sw, 1.0f, -0.5f, 1.0f, true);
            band(-0.5f, 1.0f, 0.5f, 0.0f, true);
        } else {
            fan(-0.5f, false, 1.0f);
            band(-0.5f, 1.0f, 0.5f, 0.0f, false);
        }
    }
};

// ---------------------------------------------------------------- Masks

struct Plane { // inside: nx * x + ny * y <= d
    f32 nx, ny, d;
};
constexpr size_t kMaxPlanes = 4 * 13 + 2;

// Adds what is inside all the planes of the triangles in indices
void cut(const Plane* planes, size_t count, const std::vector<u32>& indices, DrawList& out) {
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        DrawVertex now[kMaxPlanes + 4], next[kMaxPlanes + 4];
        size_t n = 3;
        bool changed = false;
        for (size_t i = 0; i < 3; ++i) now[i] = out.vertices[indices[t + i]];
        for (size_t p = 0; p < count && n; ++p) {
            const Plane& plane = planes[p];
            const auto over = [&](const DrawVertex& v) { return plane.nx * v.x + plane.ny * v.y - plane.d; };
            size_t m = 0;
            for (size_t i = 0; i < n; ++i) {
                const DrawVertex &a = now[i], &b = now[(i + 1) % n];
                const f32 da = over(a), db = over(b);
                if (da <= 0.0f) next[m++] = a;
                if ((da <= 0.0f) == (db <= 0.0f)) continue;
                const f32 k = da / (da - db);
                next[m++] = {a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.u + (b.u - a.u) * k, a.v + (b.v - a.v) * k,
                             pack(lerp(unpack(a.color), unpack(b.color), k), 1.0f)};
                changed = true;
            }
            n = m;
            std::copy(next, next + n, now);
        }
        if (n < 3) continue;
        if (!changed) {
            out.indices.insert(out.indices.end(), indices.begin() + static_cast<std::ptrdiff_t>(t), indices.begin() + static_cast<std::ptrdiff_t>(t) + 3);
            continue;
        }
        const u32 first = static_cast<u32>(out.vertices.size());
        out.vertices.insert(out.vertices.end(), now, now + n);
        for (u32 i = 1; i + 1 < n; ++i) {
            out.indices.push_back(first);
            out.indices.push_back(first + i);
            out.indices.push_back(first + i + 1);
        }
    }
}

// Cuts the triangles from firstIndex on to what one mask leaves: its rounded box, and for a sweep one or two wedges of it
void clipToMask(const Quad& mask, DrawList& out, size_t firstIndex) {
    const f32 cx = mask.rect[0] + mask.rect[2] * 0.5f, cy = mask.rect[1] + mask.rect[3] * 0.5f;
    Plane planes[kMaxPlanes];
    size_t box = 0;
    {
        DrawList unused;
        Builder b(mask, unused, false);
        b.ring(0.0f);
        const auto at = [&](u32 i, f32& x, f32& y) {
            const f32 lx = b.ringX[i % b.ringCount], ly = b.ringY[i % b.ringCount];
            const f32 px = lx - b.shear * ly;
            x = cx + px * b.cosR - ly * b.sinR, y = cy + px * b.sinR + ly * b.cosR;
        };
        for (u32 i = 0; i < b.ringCount; ++i) {
            f32 ax, ay, bx, by;
            at(i, ax, ay), at(i + 1, bx, by);
            const f32 dx = bx - ax, dy = by - ay, length = std::sqrt(dx * dx + dy * dy);
            if (length < 1e-4f) continue;
            planes[box++] = {dy / length, -dx / length, (dy * ax - dx * ay) / length}; // clockwise: outside is to the left
        }
    }
    const bool sweep = (mask.flags & (3u << 4)) == kMaskSweep;
    const f32 from = mask.rotation + std::min(mask.gradient[0], mask.gradient[0] + mask.gradient[1]), length = std::fabs(mask.gradient[1]);
    const int wedges = !sweep || length <= kPi ? 1 : 2;

    const std::vector<u32> indices(out.indices.begin() + static_cast<std::ptrdiff_t>(firstIndex), out.indices.end());
    out.indices.resize(firstIndex);
    for (int w = 0; w < wedges; ++w) {
        size_t count = box;
        if (sweep) {
            const f32 a = from + length * static_cast<f32>(w) / static_cast<f32>(wedges), b = a + length / static_cast<f32>(wedges);
            // The clockwise side of the ray at angle t (from the top) is (cos t, sin t)
            planes[count++] = {-std::cos(a), -std::sin(a), -std::cos(a) * cx - std::sin(a) * cy};
            planes[count++] = {std::cos(b), std::sin(b), std::cos(b) * cx + std::sin(b) * cy};
        }
        cut(planes, count, indices, out);
    }
}

} // namespace

void tessellate(const Quad* quads, size_t count, DrawList& out) {
    out.clear();
    for (size_t i = 0; i < count; ++i) {
        const Quad& q = quads[i];
        if (q.rect[2] <= 0.0f || q.rect[3] <= 0.0f) continue;
        const u32 kind = q.flags & kQuadKinds;
        if (kind == kQuadMask || kind == kQuadBackdrop || kind == kQuadLayer) continue;
        const DrawTexture texture = kind == kQuadGlyph ? DrawTexture::Glyphs : kind == kQuadImage ? DrawTexture::Images : DrawTexture::None;
        const BlendMode blend = quadBlend(q.flags);
        const u32 page = texture == DrawTexture::None ? 0u : atlasPage(q);
        const u32 firstIndex = static_cast<u32>(out.indices.size());
        Builder(q, out, texture != DrawTexture::None).build();
        u32 mask = quadMask(q.flags);
        for (u32 depth = 0; depth < kMaxMaskDepth && mask && mask <= count; ++depth) {
            clipToMask(quads[mask - 1], out, firstIndex);
            mask = quadMask(quads[mask - 1].flags);
        }
        const u32 added = static_cast<u32>(out.indices.size()) - firstIndex;
        if (added == 0) continue;
        if (!out.commands.empty()) {
            DrawCommand& last = out.commands.back();
            if (last.texture == texture && last.page == page && last.blend == blend && std::memcmp(last.clip, q.clip, sizeof(last.clip)) == 0) {
                last.indexCount += added;
                continue;
            }
        }
        DrawCommand cmd;
        cmd.texture = texture;
        cmd.page = page;
        cmd.blend = blend;
        cmd.invert = blend == BlendMode::Invert;
        cmd.firstIndex = firstIndex;
        cmd.indexCount = added;
        std::memcpy(cmd.clip, q.clip, sizeof(cmd.clip));
        out.commands.push_back(cmd);
    }
}

u32 panelColumns(const PanelDraw& panel) { // about four degrees each
    return panel.curve > 0.0f ? std::clamp(static_cast<u32>(std::ceil(panel.width / panel.curve * 14.0f)), 1u, 64u) : 1u;
}

void panelPoint(const PanelDraw& panel, f32 x, f32 y, f32 clip[4]) {
    f32 z = 0.0f;
    if (panel.curve > 0.0f) {
        const f32 a = (x - panel.width * 0.5f) / panel.curve;
        x = panel.width * 0.5f + std::sin(a) * panel.curve, z = (1.0f - std::cos(a)) * panel.curve;
    }
    const f32* t = panel.transform;
    for (int c = 0; c < 4; ++c) clip[c] = x * t[c] + y * t[4 + c] + z * t[8 + c] + t[12 + c];
}

void tessellatePanel(const PanelDraw& panel, PanelList& out, f32 grid) {
    out.vertices.clear(), out.indices.clear(), out.commands.clear();
    DrawList& flat = out.flat;
    tessellate(panel.quads, flat);
    const u32 columns = panelColumns(panel);
    f32 cellW = columns > 1 ? panel.width / static_cast<f32>(columns) : 0.0f, cellH = 0.0f;
    if (grid > 0.0f) cellW = cellW > 0.0f ? std::min(cellW, grid) : grid, cellH = grid;
    std::vector<u32> some;
    const size_t drawn = flat.indices.size();
    for (const DrawCommand& c : flat.commands) {
        DrawCommand made = c;
        made.firstIndex = static_cast<u32>(flat.indices.size() - drawn);
        made.clip[0] = made.clip[1] = -1e9f, made.clip[2] = made.clip[3] = 1e9f;
        for (u32 i = c.firstIndex; i + 2 < c.firstIndex + c.indexCount; i += 3) {
            f32 lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
            some.clear();
            for (u32 k = 0; k < 3; ++k) {
                const DrawVertex& v = flat.vertices[flat.indices[i + k]];
                some.push_back(flat.indices[i + k]);
                lo[0] = std::min(lo[0], v.x), lo[1] = std::min(lo[1], v.y), hi[0] = std::max(hi[0], v.x), hi[1] = std::max(hi[1], v.y);
            }
            for (int axis = 0; axis < 2; ++axis) lo[axis] = std::max(lo[axis], c.clip[axis]), hi[axis] = std::min(hi[axis], c.clip[axis + 2]);
            if (lo[0] >= hi[0] || lo[1] >= hi[1]) continue;
            const auto first = [](f32 v, f32 cell) { return cell > 0.0f ? static_cast<int>(std::floor(v / cell)) : 0; };
            const auto last = [](f32 v, f32 cell) { return cell > 0.0f ? static_cast<int>(std::ceil(v / cell)) - 1 : 0; };
            for (int row = first(lo[1], cellH); row <= last(hi[1], cellH); ++row)
                for (int column = first(lo[0], cellW); column <= last(hi[0], cellW); ++column) {
                    f32 box[4] = {c.clip[0], c.clip[1], c.clip[2], c.clip[3]};
                    if (cellW > 0.0f) box[0] = std::max(box[0], static_cast<f32>(column) * cellW), box[2] = std::min(box[2], static_cast<f32>(column + 1) * cellW);
                    if (cellH > 0.0f) box[1] = std::max(box[1], static_cast<f32>(row) * cellH), box[3] = std::min(box[3], static_cast<f32>(row + 1) * cellH);
                    const Plane sides[4] = {{-1.0f, 0.0f, -box[0]}, {0.0f, -1.0f, -box[1]}, {1.0f, 0.0f, box[2]}, {0.0f, 1.0f, box[3]}};
                    cut(sides, 4, some, flat);
                }
        }
        made.indexCount = static_cast<u32>(flat.indices.size() - drawn) - made.firstIndex;
        if (made.indexCount == 0) continue;
        if (!out.commands.empty() && out.commands.back().texture == made.texture && out.commands.back().page == made.page && out.commands.back().blend == made.blend) out.commands.back().indexCount += made.indexCount;
        else out.commands.push_back(made);
    }
    out.indices.assign(flat.indices.begin() + static_cast<std::ptrdiff_t>(drawn), flat.indices.end());
    out.vertices.resize(flat.vertices.size());
    for (size_t i = 0; i < flat.vertices.size(); ++i) {
        const DrawVertex& v = flat.vertices[i];
        f32 clip[4];
        panelPoint(panel, v.x, v.y, clip);
        out.vertices[i] = {clip[0], clip[1], clip[2], clip[3], v.u, v.v, v.color};
    }
}

u32 drawCalls(const std::vector<Quad>& quads, f32 width, f32 height) {
    constexpr u32 kHalves = 6; // sizes a blur is made at, the whole one among them (MkRender kUiHalves)
    constexpr u32 kBlend = kQuadInvert | (3u << kQuadBlendShift);
    u32 calls = 0, depth = 0;
    const Quad* run = nullptr; // what the open run began with
    for (const Quad& q : quads) {
        const u32 kind = q.flags & kQuadKinds;
        if (kind != kQuadBackdrop && kind != kQuadLayer) {
            if (!run || (run->flags & kBlend) != (q.flags & kBlend)) ++calls;
            run = &q;
            continue;
        }
        run = nullptr;
        const bool layer = kind == kQuadLayer;
        if (layer && !(q.flags & kQuadLayerEnd)) {
            if (depth < kMaxLayers) ++depth;
            continue;
        }
        if (layer && !depth) continue;
        depth -= layer;
        const f32 right = std::min(q.rect[0] + q.rect[2], q.clip[2]), bottom = std::min(q.rect[1] + q.rect[3], q.clip[3]);
        const f32 x0 = std::max({q.rect[0], q.clip[0], 0.0f}), y0 = std::max({q.rect[1], q.clip[1], 0.0f});
        if (x0 >= (width > 0.0f ? std::min(right, width) : right) || y0 >= (height > 0.0f ? std::min(bottom, height) : bottom)) continue;
        const f32 third = std::max(q.softness, 0.0f) / 3.0f, sigma = std::sqrt(third * (third + 1.0f));
        u32 halves = 0;
        while (halves + 1 < kHalves && sigma / static_cast<f32>(1u << halves) > 4.0f) ++halves;
        calls += halves + 3; // each half, across, down, and the result
    }
    return calls;
}

} // namespace mkui
