#include "mkui/Check.h"

#include "mkui/Atlas.h"

#include <algorithm>
#include <cmath>

namespace mkui {
namespace {

f32 luminance(const f32 rgb[3]) { // of sRGB values 0..1
    const auto linear = [](f32 v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * linear(rgb[0]) + 0.7152f * linear(rgb[1]) + 0.0722f * linear(rgb[2]);
}
f32 ratio(const f32 a[3], const f32 b[3]) {
    const f32 la = luminance(a), lb = luminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}
void colorOf(u32 c, f32 out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = static_cast<f32>((c >> (8 * i)) & 0xFF) / 255.0f;
}
u32 packed(const f32 rgb[3]) {
    const auto b = [](f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return rgba(b(rgb[0]), b(rgb[1]), b(rgb[2]), 255);
}

// One glyph against what is under it, for game pictures from black to white where the screen lets them through
void measure(const Quad& glyph, const f32 behind[4], TextFinding& out) {
    f32 text[4], outline[4];
    colorOf(glyph.color0, text);
    colorOf(glyph.strokeColor, outline);
    const bool outlined = glyph.strokeWidth >= 0.75f && outline[3] > 0.0f;
    const int steps = behind[3] < 0.995f ? 8 : 0;
    f32 worst = 1e9f, best = 0.0f, bestText[3] = {}, bestBack[3] = {};
    for (int i = 0; i <= steps; ++i) {
        const f32 game = steps ? static_cast<f32>(i) / static_cast<f32>(steps) : 0.0f;
        f32 back[3], front[3], around[3];
        for (int c = 0; c < 3; ++c) {
            back[c] = behind[c] + (1.0f - behind[3]) * game;
            front[c] = text[c] * text[3] + back[c] * (1.0f - text[3]);
            around[c] = outline[c] * outline[3] + back[c] * (1.0f - outline[3]);
        }
        f32 r = ratio(front, back);
        if (outlined) r = std::max(r, ratio(front, around)); // an outline sets the letters off on any picture
        worst = std::min(worst, r);
        if (r <= best) continue;
        best = r;
        std::copy(front, front + 3, bestText);
        std::copy(back, back + 3, bestBack);
    }
    // Of a text, the letter that reads worst
    if (out.contrast == 0.0f || worst < out.contrast) out.contrast = worst;
    if (out.best != 0.0f && best >= out.best) return;
    out.best = best, out.color = packed(bestText), out.behind = packed(bestBack);
}

} // namespace

f32 contrastRatio(u32 a, u32 b) {
    f32 ca[4], cb[4];
    colorOf(a, ca), colorOf(b, cb);
    return ratio(ca, cb);
}

std::vector<TextFinding> checkTexts(const std::vector<NodeBox>& boxes, const std::vector<Quad>& quads, const std::vector<u32>& quadBoxes,
                                    const ScreenInfo& info, const Viewport& viewport, const TextRules& rules, const AtlasPixels* atlases,
                                    Canvas* picture) {
    const bool draws = atlases && picture;
    if (draws) picture->clear(static_cast<u32>(viewport.width + 0.5f), static_cast<u32>(viewport.height + 0.5f));
    std::vector<TextFinding> found(boxes.size());
    std::vector<u8> drawn(boxes.size(), 0), over(boxes.size(), 0);
    const f32 right = viewport.x + viewport.width, bottom = viewport.y + viewport.height;
    for (size_t i = 0; i < quads.size(); ++i) {
        const Quad& q = quads[i];
        const size_t box = i < quadBoxes.size() ? quadBoxes[i] : boxes.size();
        if ((q.flags & kQuadKinds) == kQuadGlyph && box < boxes.size() && boxes[box].text && (q.color0 >> 24) > 4) {
            // The letter without the empty edge its atlas picture has, and what a clipping parent leaves of it
            const f32 pad = q.rect[3] > 0.0f ? static_cast<f32>(kSdfPadding) * boxes[box].fontSize * info.scale / kBakePixels : 0.0f;
            const f32 x0 = std::max(q.rect[0] + pad, q.clip[0]), y0 = std::max(q.rect[1] + pad, q.clip[1]);
            const f32 x1 = std::min(q.rect[0] + q.rect[2] - pad, q.clip[2]), y1 = std::min(q.rect[1] + q.rect[3] - pad, q.clip[3]);
            if (x1 > x0 && y1 > y0) {
                if (x1 > viewport.x && y1 > viewport.y && x0 < right && y0 < bottom) drawn[box] = 1;
                if (q.rotation == 0.0f && (x0 < viewport.x - 1.0f || y0 < viewport.y - 1.0f || x1 > right + 1.0f || y1 > bottom + 1.0f)) over[box] = 1;
                f32 behind[4];
                if (draws && !boxes[box].disabled && behindGlyph(q, *atlases, *picture, behind, &quads) >= 1.0f) measure(q, behind, found[box]);
            }
        }
        if (draws) drawQuad(q, *atlases, *picture, &quads);
    }
    std::vector<TextFinding> out;
    for (size_t i = 0; i < boxes.size(); ++i) {
        if (!drawn[i]) continue; // empty, faded out, or all of it outside (a panel waiting to slide in)
        TextFinding& f = found[i];
        f.box = static_cast<u32>(i);
        f.size = boxes[i].fontSize * info.scale;
        f.cut = boxes[i].overflow;
        f.offScreen = over[i] != 0;
        f.small = f.size + 0.05f < rules.minSize;
        f.disabled = boxes[i].disabled;
        f.needed = f.size + 0.05f >= rules.largeSize ? rules.largeContrast : rules.contrast;
        if (f.contrast > 0.0f) {
            f.low = f.best + 0.005f < f.needed;
            f.overGame = !f.low && f.contrast + 0.005f < f.needed;
        }
        out.push_back(f);
    }
    return out;
}

namespace {

bool differs(const u8* a, const u8* b, u32 tolerance) {
    for (int c = 0; c < 4; ++c)
        if (static_cast<u32>(std::abs(static_cast<int>(a[c]) - static_cast<int>(b[c]))) > tolerance) return true;
    return false;
}

} // namespace

PictureDiff comparePictures(const Canvas& before, const Canvas& now, u32 tolerance) {
    PictureDiff out;
    if (before.width != now.width || before.height != now.height) {
        out.size = true;
        return out;
    }
    constexpr u32 kTile = 16; // pixels closer than this belong to one change
    const u32 columns = (now.width + kTile - 1) / kTile, rows = (now.height + kTile - 1) / kTile;
    struct Tile {
        u32 x0 = 0xFFFFFFFFu, y0 = 0xFFFFFFFFu, x1 = 0, y1 = 0;
    };
    std::vector<Tile> tiles(static_cast<size_t>(columns) * rows);
    for (u32 y = 0; y < now.height; ++y)
        for (u32 x = 0; x < now.width; ++x) {
            if (!differs(before.at(x, y), now.at(x, y), tolerance)) continue;
            ++out.pixels;
            Tile& t = tiles[static_cast<size_t>(y / kTile) * columns + x / kTile];
            t.x0 = std::min(t.x0, x), t.y0 = std::min(t.y0, y), t.x1 = std::max(t.x1, x + 1), t.y1 = std::max(t.y1, y + 1);
        }
    std::vector<size_t> open;
    for (size_t start = 0; start < tiles.size(); ++start) {
        if (tiles[start].x1 == 0) continue;
        Tile all;
        open.assign(1, start);
        while (!open.empty()) {
            const size_t at = open.back();
            open.pop_back();
            const Tile t = tiles[at];
            if (t.x1 == 0) continue;
            tiles[at] = {};
            all.x0 = std::min(all.x0, t.x0), all.y0 = std::min(all.y0, t.y0), all.x1 = std::max(all.x1, t.x1), all.y1 = std::max(all.y1, t.y1);
            const u32 cx = static_cast<u32>(at % columns), cy = static_cast<u32>(at / columns);
            for (u32 ny = cy ? cy - 1 : 0; ny <= std::min(cy + 1, rows - 1); ++ny)
                for (u32 nx = cx ? cx - 1 : 0; nx <= std::min(cx + 1, columns - 1); ++nx)
                    if (tiles[static_cast<size_t>(ny) * columns + nx].x1 != 0) open.push_back(static_cast<size_t>(ny) * columns + nx);
        }
        out.regions.push_back({all.x0, all.y0, all.x1 - all.x0, all.y1 - all.y0});
    }
    std::stable_sort(out.regions.begin(), out.regions.end(), [](const PictureRegion& a, const PictureRegion& b) {
        return static_cast<u64>(a.w) * a.h > static_cast<u64>(b.w) * b.h;
    });
    return out;
}

Canvas differencePicture(const Canvas& before, const Canvas& now, u32 tolerance) {
    Canvas out = now;
    const bool comparable = before.width == now.width && before.height == now.height;
    for (u32 y = 0; y < now.height; ++y)
        for (u32 x = 0; x < now.width; ++x) {
            const u8* n = now.at(x, y);
            u8* p = &out.pixels[(static_cast<size_t>(y) * now.width + x) * 4];
            const u32 gray = (static_cast<u32>(n[0]) * 54 + static_cast<u32>(n[1]) * 183 + static_cast<u32>(n[2]) * 19) / 256;
            const bool changed = !comparable || differs(before.at(x, y), n, tolerance);
            p[0] = static_cast<u8>(changed ? 255 : 20 + gray / 3), p[1] = static_cast<u8>(changed ? gray / 3 : 20 + gray / 3);
            p[2] = static_cast<u8>(changed ? 60 + gray / 4 : 20 + gray / 3), p[3] = 255;
        }
    return out;
}

std::string nodeAround(const std::vector<NodeBox>& boxes, const ScreenInfo& info, const PictureRegion& region) {
    const f32 k = std::max(info.scale, 1e-4f), slack = 3.0f; // shadows and outlines reach a little over
    const f32 x0 = (static_cast<f32>(region.x) - info.originX) / k + slack, y0 = (static_cast<f32>(region.y) - info.originY) / k + slack;
    const f32 x1 = (static_cast<f32>(region.x + region.w) - info.originX) / k - slack, y1 = (static_cast<f32>(region.y + region.h) - info.originY) / k - slack;
    const NodeBox* best = nullptr;
    for (const NodeBox& b : boxes) {
        if (!b.visible || b.depth == 0 || b.x > x0 || b.y > y0 || b.x + b.w < x1 || b.y + b.h < y1) continue;
        if (!best || b.w * b.h <= best->w * best->h) best = &b;
    }
    return best ? best->name : std::string();
}

} // namespace mkui
