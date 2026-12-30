#include "mkui/Arrange.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace mkui {
namespace {

constexpr f32 kSame = 0.01f;

// A box seen along one axis: lo..hi on it, crossLo..crossHi on the other
struct Span {
    f32 lo, hi, crossLo, crossHi;
    f32 center() const { return (lo + hi) * 0.5f; }
};
Span spanOf(const Box& b, bool vertical) {
    return vertical ? Span{b.y, b.y + b.h, b.x, b.x + b.w} : Span{b.x, b.x + b.w, b.y, b.y + b.h};
}

struct Best {
    f32 d = 0;
    bool found = false;
    void take(f32 delta, f32 reach) {
        if (std::fabs(delta) > reach || (found && std::fabs(delta) >= std::fabs(d))) return;
        d = delta;
        found = true;
    }
};

// low, high, center: which parts of the box move and may meet a guide
Best nearestLine(const Span& box, const std::vector<Span>& targets, bool low, bool high, bool center, f32 reach) {
    Best best;
    for (const Span& t : targets) {
        for (const f32 edge : {t.lo, t.hi}) {
            if (low) best.take(edge - box.lo, reach);
            if (high) best.take(edge - box.hi, reach);
        }
        if (center) best.take(t.center() - box.center(), reach);
    }
    return best;
}

void addLine(std::vector<SnapLine>& lines, bool vertical, f32 at, const Span& a, const Span& b) {
    const f32 from = std::min(a.crossLo, b.crossLo), to = std::max(a.crossHi, b.crossHi);
    for (SnapLine& l : lines)
        if (l.vertical == vertical && std::fabs(l.at - at) < kSame) {
            l.from = std::min(l.from, from);
            l.to = std::max(l.to, to);
            return;
        }
    lines.push_back({vertical, at, from, to});
}

// Every guide the box is on now
void touchedLines(std::vector<SnapLine>& lines, bool vertical, const Span& box, const std::vector<Span>& targets, bool low, bool high, bool center) {
    for (const Span& t : targets) {
        for (const f32 edge : {t.lo, t.hi}) {
            if (low && std::fabs(edge - box.lo) < kSame) addLine(lines, !vertical, edge, box, t);
            if (high && std::fabs(edge - box.hi) < kSame) addLine(lines, !vertical, edge, box, t);
        }
        if (center && std::fabs(t.center() - box.center()) < kSame) addLine(lines, !vertical, t.center(), box, t);
    }
}

struct GapPlace {
    f32 lo;        // where the box starts
    f32 gap[2][2]; // the two equal gaps
};
// Places beside or between two neighbours of the box's row (or column) that make two equal gaps
std::vector<GapPlace> gapPlaces(const Span& box, const std::vector<Span>& others) {
    std::vector<Span> row;
    for (const Span& o : others)
        if (o.crossLo < box.crossHi && o.crossHi > box.crossLo) row.push_back(o);
    std::sort(row.begin(), row.end(), [](const Span& a, const Span& b) { return a.lo < b.lo; });
    std::vector<GapPlace> out;
    const f32 size = box.hi - box.lo;
    for (size_t i = 1; i < row.size(); ++i) {
        const Span &a = row[i - 1], &b = row[i];
        const f32 gap = b.lo - a.hi;
        if (gap <= kSame) continue;
        if (gap >= size) {
            const f32 lo = a.hi + (gap - size) * 0.5f;
            out.push_back({lo, {{a.hi, lo}, {lo + size, b.lo}}});
        }
        out.push_back({b.hi + gap, {{a.hi, b.lo}, {b.hi, b.hi + gap}}});
        out.push_back({a.lo - gap - size, {{a.lo - gap, a.lo}, {a.hi, b.lo}}});
    }
    return out;
}

std::vector<Span> spansOf(const std::vector<Box>& boxes, bool vertical) {
    std::vector<Span> out;
    out.reserve(boxes.size() + 1);
    for (const Box& b : boxes) out.push_back(spanOf(b, vertical));
    return out;
}

} // namespace

Box boundsOf(const std::vector<Box>& boxes) {
    if (boxes.empty()) return {};
    f32 x0 = boxes[0].x, y0 = boxes[0].y, x1 = x0 + boxes[0].w, y1 = y0 + boxes[0].h;
    for (const Box& b : boxes) {
        x0 = std::min(x0, b.x), y0 = std::min(y0, b.y);
        x1 = std::max(x1, b.x + b.w), y1 = std::max(y1, b.y + b.h);
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

void alignBoxes(std::vector<Box>& boxes, AlignTo to, const Box& within) {
    for (Box& b : boxes) switch (to) {
        case AlignTo::Left: b.x = within.x; break;
        case AlignTo::CenterX: b.x = within.x + (within.w - b.w) * 0.5f; break;
        case AlignTo::Right: b.x = within.x + within.w - b.w; break;
        case AlignTo::Top: b.y = within.y; break;
        case AlignTo::CenterY: b.y = within.y + (within.h - b.h) * 0.5f; break;
        case AlignTo::Bottom: b.y = within.y + within.h - b.h; break;
        }
}

void distributeBoxes(std::vector<Box>& boxes, bool vertical) {
    if (boxes.size() < 3) return;
    std::vector<size_t> order(boxes.size());
    std::iota(order.begin(), order.end(), size_t{0});
    const auto span = [&](size_t i) { return spanOf(boxes[i], vertical); };
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return span(a).center() < span(b).center(); });
    f32 used = 0;
    for (const Box& b : boxes) used += vertical ? b.h : b.w;
    const f32 gap = (span(order.back()).hi - span(order.front()).lo - used) / static_cast<f32>(boxes.size() - 1);
    f32 at = span(order.front()).lo;
    for (const size_t i : order) {
        (vertical ? boxes[i].y : boxes[i].x) = at;
        at += (vertical ? boxes[i].h : boxes[i].w) + gap;
    }
}

Snap snapMove(const Box& box, const std::vector<Box>& others, const Box& parent, f32 reach) {
    Snap out;
    for (const bool vertical : {false, true}) {
        const Span s = spanOf(box, vertical);
        std::vector<Span> targets = spansOf(others, vertical);
        Best gap;
        for (const GapPlace& p : gapPlaces(s, targets)) gap.take(p.lo - s.lo, reach);
        targets.push_back(spanOf(parent, vertical));
        const Best line = nearestLine(s, targets, true, true, true, reach);
        const bool useGap = gap.found && (!line.found || std::fabs(gap.d) < std::fabs(line.d));
        (vertical ? out.dy : out.dx) = useGap ? gap.d : line.found ? line.d : 0.0f;
    }
    const Box moved{box.x + out.dx, box.y + out.dy, box.w, box.h};
    for (const bool vertical : {false, true}) {
        const Span s = spanOf(moved, vertical);
        std::vector<Span> targets = spansOf(others, vertical);
        for (const GapPlace& p : gapPlaces(s, targets))
            if (std::fabs(p.lo - s.lo) < kSame)
                for (const auto& g : p.gap) out.gaps.push_back({vertical, g[0], g[1], (s.crossLo + s.crossHi) * 0.5f});
        targets.push_back(spanOf(parent, vertical));
        touchedLines(out.lines, vertical, s, targets, true, true, true);
    }
    return out;
}

Snap snapResize(const Box& box, u32 edges, const std::vector<Box>& others, const Box& parent, f32 reach) {
    Snap out;
    const auto low = [&](bool vertical) { return (edges & (vertical ? 4u : 1u)) != 0; };
    const auto high = [&](bool vertical) { return (edges & (vertical ? 8u : 2u)) != 0; };
    for (const bool vertical : {false, true}) {
        std::vector<Span> targets = spansOf(others, vertical);
        targets.push_back(spanOf(parent, vertical));
        const Best line = nearestLine(spanOf(box, vertical), targets, low(vertical), high(vertical), false, reach);
        if (line.found) (vertical ? out.dy : out.dx) = line.d;
    }
    Box moved = box;
    if (edges & 1u) moved.x += out.dx, moved.w -= out.dx;
    if (edges & 2u) moved.w += out.dx;
    if (edges & 4u) moved.y += out.dy, moved.h -= out.dy;
    if (edges & 8u) moved.h += out.dy;
    for (const bool vertical : {false, true}) {
        std::vector<Span> targets = spansOf(others, vertical);
        targets.push_back(spanOf(parent, vertical));
        touchedLines(out.lines, vertical, spanOf(moved, vertical), targets, low(vertical), high(vertical), false);
    }
    return out;
}

void snapToGuides(Snap& snap, const Box& box, u32 edges, const std::vector<f32>& down, const std::vector<f32>& across, f32 reach) {
    for (const bool vertical : {true, false}) {
        const f32 from = vertical ? box.x : box.y, size = vertical ? box.w : box.h;
        const u32 lo = edges & (vertical ? 1u : 4u), hi = edges & (vertical ? 2u : 8u);
        std::vector<f32> parts; // of the box that can lie on a line
        if (!edges) parts = {from, from + size * 0.5f, from + size};
        else if (lo) parts = {from};
        else if (hi) parts = {from + size};
        f32 best = reach, at = 0.0f;
        bool found = false;
        for (const f32 line : vertical ? down : across)
            for (const f32 part : parts)
                if (const f32 d = line - part; (d < 0 ? -d : d) <= (best < 0 ? -best : best)) best = d, at = line, found = true;
        if (!found) continue;
        (vertical ? snap.dx : snap.dy) = best;
        std::erase_if(snap.lines, [&](const SnapLine& l) { return l.vertical == vertical; });
        std::erase_if(snap.gaps, [&](const SnapGap& g) { return g.vertical != vertical; }); // gaps across belong to moves across
        snap.lines.push_back({vertical, at, vertical ? box.y : box.x, vertical ? box.y + box.h : box.x + box.w});
    }
}

} // namespace mkui
