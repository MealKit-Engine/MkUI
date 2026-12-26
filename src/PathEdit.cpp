#include "mkui/PathEdit.h"

#include <algorithm>
#include <cmath>

namespace mkui {
namespace {

using Sub = VectorPath::Sub;

size_t pieces(const Sub& s) { return s.points.size() < 2 ? 0 : (s.points.size() - 2) / 6; }
bool joined(const Sub& s) { // the last point is the first one again
    const size_t n = s.points.size();
    return s.closed && pieces(s) > 0 && std::fabs(s.points[n - 2] - s.points[0]) < 1e-3f && std::fabs(s.points[n - 1] - s.points[1]) < 1e-3f;
}
size_t pointOf(size_t anchor) { return anchor * 6; } // index of its x in points
// Index of a handle's x, npos without a curve there
constexpr size_t kNone = static_cast<size_t>(-1);
size_t handleOf(const Sub& s, size_t anchor, PathHandle side) {
    const size_t n = pieces(s);
    if (side == PathHandle::Out) return anchor < n ? pointOf(anchor) + 2 : kNone;
    if (anchor == 0) return joined(s) ? pointOf(n) - 2 : kNone;
    return anchor <= n ? pointOf(anchor) - 2 : kNone;
}
void straighten(Sub& s, size_t piece) {
    f32* p = &s.points[pointOf(piece)];
    for (int axis = 0; axis < 2; ++axis) {
        const f32 a = p[axis], b = p[axis + 6];
        p[axis + 2] = a + (b - a) / 3.0f;
        p[axis + 4] = a + (b - a) * 2.0f / 3.0f;
    }
}
bool isLine(const Sub& s, size_t piece) { // its handles lie on the straight way
    const f32* p = &s.points[pointOf(piece)];
    const f32 dx = p[6] - p[0], dy = p[7] - p[1], slack = (dx * dx + dy * dy) * 1e-3f;
    return std::fabs((p[2] - p[0]) * dy - (p[3] - p[1]) * dx) <= slack && std::fabs((p[4] - p[0]) * dy - (p[5] - p[1]) * dx) <= slack;
}
void at(const f32* p, f32 t, f32& x, f32& y) {
    const f32 u = 1.0f - t, a = u * u * u, b = 3.0f * u * u * t, c = 3.0f * u * t * t, d = t * t * t;
    x = a * p[0] + b * p[2] + c * p[4] + d * p[6];
    y = a * p[1] + b * p[3] + c * p[5] + d * p[7];
}

} // namespace

size_t anchorCount(const Sub& s) { return s.points.size() < 2 ? 0 : pieces(s) + (joined(s) ? 0 : 1); }

void anchorAt(const Sub& s, size_t anchor, f32 out[2]) { out[0] = s.points[pointOf(anchor)], out[1] = s.points[pointOf(anchor) + 1]; }

bool handleAt(const Sub& s, size_t anchor, PathHandle side, f32 out[2]) {
    const size_t i = handleOf(s, anchor, side);
    if (i == kNone) return false;
    out[0] = s.points[i], out[1] = s.points[i + 1];
    return true;
}

void moveAnchor(Sub& s, size_t anchor, f32 x, f32 y) {
    const size_t p = pointOf(anchor);
    const f32 dx = x - s.points[p], dy = y - s.points[p + 1];
    const size_t in = handleOf(s, anchor, PathHandle::In), out = handleOf(s, anchor, PathHandle::Out);
    const size_t twin = anchor == 0 && joined(s) ? pointOf(pieces(s)) : kNone;
    for (const size_t i : {p, in, out, twin})
        if (i != kNone) s.points[i] += dx, s.points[i + 1] += dy;
}

void moveHandle(Sub& s, size_t anchor, PathHandle side, f32 x, f32 y, bool paired) {
    const size_t i = handleOf(s, anchor, side), other = handleOf(s, anchor, side == PathHandle::In ? PathHandle::Out : PathHandle::In);
    if (i == kNone) return;
    s.points[i] = x, s.points[i + 1] = y;
    if (!paired || other == kNone) return;
    const f32 cx = s.points[pointOf(anchor)], cy = s.points[pointOf(anchor) + 1], length = std::hypot(x - cx, y - cy);
    if (length < 1e-6f) return;
    const f32 keep = std::hypot(s.points[other] - cx, s.points[other + 1] - cy);
    s.points[other] = cx - (x - cx) / length * keep;
    s.points[other + 1] = cy - (y - cy) / length * keep;
}

bool isSmooth(const Sub& s, size_t anchor) {
    f32 c[2], a[2], b[2];
    if (!handleAt(s, anchor, PathHandle::In, a) || !handleAt(s, anchor, PathHandle::Out, b)) return false;
    anchorAt(s, anchor, c);
    const f32 ax = a[0] - c[0], ay = a[1] - c[1], bx = b[0] - c[0], by = b[1] - c[1], la = std::hypot(ax, ay), lb = std::hypot(bx, by);
    return la > 1e-3f && lb > 1e-3f && std::fabs(ax * by - ay * bx) <= la * lb * 0.02f && ax * bx + ay * by < 0.0f;
}

void makeSmooth(Sub& s, size_t anchor) {
    const size_t n = anchorCount(s);
    if (n < 2 || anchor >= n) return;
    if (s.closed && !joined(s)) { // the way back becomes a piece that can bend
        const f32 x = s.points[0], y = s.points[1];
        s.points.insert(s.points.end(), {0, 0, 0, 0, x, y});
        straighten(s, pieces(s) - 1);
    }
    const bool round = joined(s);
    if (!round && (anchor == 0 || anchor + 1 == n)) return; // an end
    f32 c[2], before[2], after[2];
    anchorAt(s, anchor, c);
    anchorAt(s, anchor == 0 ? n - 1 : anchor - 1, before);
    anchorAt(s, anchor + 1 == n ? 0 : anchor + 1, after);
    f32 dx = after[0] - before[0], dy = after[1] - before[1];
    const f32 length = std::hypot(dx, dy);
    if (length < 1e-6f) dx = 1.0f, dy = 0.0f;
    else dx /= length, dy /= length;
    const f32 in = std::hypot(c[0] - before[0], c[1] - before[1]) / 3.0f, out = std::hypot(after[0] - c[0], after[1] - c[1]) / 3.0f;
    moveHandle(s, anchor, PathHandle::In, c[0] - dx * in, c[1] - dy * in, false);
    moveHandle(s, anchor, PathHandle::Out, c[0] + dx * out, c[1] + dy * out, false);
}

void makeCorner(Sub& s, size_t anchor) {
    const size_t n = pieces(s);
    if (anchor < n) straighten(s, anchor);
    if (anchor > 0 && anchor <= n) straighten(s, anchor - 1);
    else if (anchor == 0 && joined(s)) straighten(s, n - 1);
}

void addAnchor(Sub& s, f32 x, f32 y) {
    if (s.points.size() < 2) {
        s.points = {x, y};
        return;
    }
    s.points.insert(s.points.end(), {0, 0, 0, 0, x, y});
    straighten(s, pieces(s) - 1);
}

void removeAnchor(VectorPath& path, size_t sub, size_t anchor) {
    if (sub >= path.subs.size()) return;
    Sub& s = path.subs[sub];
    const size_t count = anchorCount(s), n = pieces(s);
    if (anchor >= count) return;
    if (count <= 2) {
        path.subs.erase(path.subs.begin() + static_cast<std::ptrdiff_t>(sub));
        return;
    }
    std::vector<f32>& p = s.points;
    const auto erase = [&](size_t from, size_t to) { p.erase(p.begin() + static_cast<std::ptrdiff_t>(from), p.begin() + static_cast<std::ptrdiff_t>(to)); };
    if (anchor == 0) {
        const bool round = joined(s), lines = round && isLine(s, 0) && isLine(s, n - 1);
        const f32 inX = p[4], inY = p[5]; // how the first piece arrives at the second point
        erase(0, 6); // starts at the second point
        if (round) { // and ends there
            p[p.size() - 4] = inX, p[p.size() - 3] = inY, p[p.size() - 2] = p[0], p[p.size() - 1] = p[1];
            if (lines) straighten(s, pieces(s) - 1);
        }
    } else if (anchor == n) erase(pointOf(anchor) - 4, p.size()); // the last one
    else {
        const bool lines = isLine(s, anchor - 1) && isLine(s, anchor);
        erase(pointOf(anchor) - 2, pointOf(anchor) + 4); // the outer handles of both pieces stay
        if (lines) straighten(s, anchor - 1);
    }
}

bool nearestPlace(const VectorPath& path, f32 x, f32 y, PathPlace& out) {
    out = {};
    for (size_t k = 0; k < path.subs.size(); ++k) {
        const Sub& s = path.subs[k];
        const size_t n = pieces(s);
        const auto look = [&](const f32* p, size_t piece) {
            const auto away = [&](f32 t) {
                f32 px, py;
                at(p, t, px, py);
                return std::hypot(px - x, py - y);
            };
            f32 best = 0.0f, distance = away(0.0f);
            for (int i = 1; i <= 24; ++i)
                if (const f32 t = static_cast<f32>(i) / 24.0f, d = away(t); d < distance) best = t, distance = d;
            for (f32 step = 1.0f / 48.0f; step > 1e-4f; step *= 0.5f)
                for (const f32 t : {best - step, best + step})
                    if (t >= 0.0f && t <= 1.0f)
                        if (const f32 d = away(t); d < distance) best = t, distance = d;
            if (distance < out.distance) out = {k, piece, best, distance};
        };
        for (size_t i = 0; i < n; ++i) look(&s.points[pointOf(i)], i);
        if (s.closed && n > 0 && !joined(s)) {
            const f32 *a = &s.points[pointOf(n)], *b = &s.points[0];
            const f32 back[8] = {a[0], a[1], a[0] + (b[0] - a[0]) / 3.0f, a[1] + (b[1] - a[1]) / 3.0f, a[0] + (b[0] - a[0]) * 2.0f / 3.0f, a[1] + (b[1] - a[1]) * 2.0f / 3.0f, b[0], b[1]};
            look(back, n);
        }
    }
    return out.distance < 1e9f;
}

size_t splitPiece(Sub& s, size_t piece, f32 t) {
    const size_t n = pieces(s);
    if (piece >= n) { // the way back of a closed part: a point on that line
        const f32 *a = &s.points[pointOf(n)], *b = &s.points[0];
        addAnchor(s, a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t);
        return pieces(s);
    }
    f32* p = &s.points[pointOf(piece)];
    f32 first[6], second[4]; // de Casteljau
    for (int axis = 0; axis < 2; ++axis) {
        const auto mix = [&](f32 a, f32 b) { return a + (b - a) * t; };
        const f32 a = mix(p[axis], p[axis + 2]), b = mix(p[axis + 2], p[axis + 4]), c = mix(p[axis + 4], p[axis + 6]);
        const f32 d = mix(a, b), e = mix(b, c);
        first[axis] = a, first[axis + 2] = d, first[axis + 4] = mix(d, e);
        second[axis] = e, second[axis + 2] = c;
    }
    for (int i = 0; i < 4; ++i) p[2 + i] = second[i];
    s.points.insert(s.points.begin() + static_cast<std::ptrdiff_t>(pointOf(piece) + 2), first, first + 6);
    return piece + 1;
}

} // namespace mkui
