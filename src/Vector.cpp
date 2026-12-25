#include "mkui/Vector.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace mkui {
namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kArc = 0.5522847498f; // control points of a quarter circle

struct Matrix {
    f32 a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

    static Matrix from(const f32 m[6]) { return {m[0], m[1], m[2], m[3], m[4], m[5]}; }
    void to(f32 m[6]) const { m[0] = a, m[1] = b, m[2] = c, m[3] = d, m[4] = e, m[5] = f; }
    void apply(f32& x, f32& y) const {
        const f32 px = x;
        x = a * px + c * y + e;
        y = b * px + d * y + f;
    }
    f32 determinant() const { return a * d - b * c; }
    Matrix operator*(const Matrix& o) const { // o first
        return {a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d, a * o.e + c * o.f + e, b * o.e + d * o.f + f};
    }
    Matrix inverse() const {
        const f32 det = determinant();
        if (std::fabs(det) < 1e-12f) return {0, 0, 0, 0, 0, 0};
        const f32 k = 1.0f / det;
        return {d * k, -b * k, -c * k, a * k, (c * f - d * e) * k, (b * e - a * f) * k};
    }
};

struct Point {
    f32 x = 0, y = 0;
};
struct Line { // a flattened sub-path
    std::vector<Point> points;
    bool closed = false;
};

// Curves to lines; scale: pixels per unit
void flatten(const VectorPath& path, f32 scale, std::vector<Line>& out) {
    for (const VectorPath::Sub& sub : path.subs) {
        if (sub.points.size() < 2) continue;
        Line line;
        line.closed = sub.closed;
        Point at{sub.points[0], sub.points[1]};
        line.points.push_back(at);
        for (size_t i = 2; i + 5 < sub.points.size(); i += 6) {
            const f32* p = &sub.points[i];
            // How far the control points lie from evenly spaced ones on the chord says how much it bends
            const f32 bendX = std::max(std::fabs(at.x - 2 * p[0] + p[2]), std::fabs(p[0] - 2 * p[2] + p[4]));
            const f32 bendY = std::max(std::fabs(at.y - 2 * p[1] + p[3]), std::fabs(p[1] - 2 * p[3] + p[5]));
            const f32 bend = (bendX + bendY) * scale;
            const f32 straight = std::fabs((p[0] - at.x) * (p[5] - at.y) - (p[1] - at.y) * (p[4] - at.x)) + std::fabs((p[2] - at.x) * (p[5] - at.y) - (p[3] - at.y) * (p[4] - at.x));
            const bool loop = std::fabs(p[4] - at.x) + std::fabs(p[5] - at.y) < 1e-6f && bend > 1e-4f; // ends where it starts
            const u32 steps = !loop && straight * scale * scale < 1e-4f ? 1u : static_cast<u32>(std::max(2.0f, std::min(64.0f, std::ceil(std::sqrt(bend * 3.0f)))));
            for (u32 k = 1; k <= steps; ++k) {
                const f32 t = static_cast<f32>(k) / static_cast<f32>(steps), u = 1.0f - t;
                const f32 c0 = u * u * u, c1 = 3 * u * u * t, c2 = 3 * u * t * t, c3 = t * t * t;
                const Point next{c0 * at.x + c1 * p[0] + c2 * p[2] + c3 * p[4], c0 * at.y + c1 * p[1] + c2 * p[3] + c3 * p[5]};
                if (std::fabs(next.x - line.points.back().x) + std::fabs(next.y - line.points.back().y) > 1e-6f) line.points.push_back(next);
            }
            at = {p[4], p[5]};
        }
        if (line.closed && line.points.size() > 2) {
            const Point &first = line.points.front(), &last = line.points.back();
            if (std::fabs(first.x - last.x) + std::fabs(first.y - last.y) < 1e-6f) line.points.pop_back();
        }
        out.push_back(std::move(line));
    }
}

// Fills polygons: sub-scanlines with exact ends across
class Filler {
public:
    void polygon(const std::vector<Point>& points) {
        for (size_t i = 0; i < points.size(); ++i) edge(points[i], points[(i + 1) % points.size()]);
    }
    void edge(Point a, Point b) {
        if (a.y == b.y || !std::isfinite(a.x + a.y + b.x + b.y)) return;
        i32 way = 1;
        if (a.y > b.y) std::swap(a, b), way = -1;
        edges.push_back({a.x, a.y, b.y, (b.x - a.x) / (b.y - a.y), way});
    }
    void fill(u32 w, u32 h, bool evenOdd, std::vector<f32>& out) {
        out.assign(static_cast<size_t>(w) * h, 0.0f);
        constexpr i32 kRows = 8; // per pixel
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.top < b.top; });
        std::vector<size_t> active;
        std::vector<std::pair<f32, i32>> cross;
        size_t next = 0;
        for (i32 row = 0; row < static_cast<i32>(h) * kRows; ++row) {
            const f32 y = (static_cast<f32>(row) + 0.5f) / static_cast<f32>(kRows);
            for (; next < edges.size() && edges[next].top <= y; ++next)
                if (edges[next].bottom > y) active.push_back(next);
            active.erase(std::remove_if(active.begin(), active.end(), [&](size_t i) { return edges[i].bottom <= y; }), active.end());
            cross.clear();
            for (const size_t i : active) cross.emplace_back(edges[i].x + (y - edges[i].top) * edges[i].slope, edges[i].way);
            std::sort(cross.begin(), cross.end());
            f32* line = &out[static_cast<size_t>(row / kRows) * w];
            i32 winding = 0;
            for (size_t i = 0; i + 1 < cross.size(); ++i) {
                winding += cross[i].second;
                if (evenOdd ? (i & 1) == 0 : winding != 0) span(line, w, cross[i].first, cross[i + 1].first, 1.0f / static_cast<f32>(kRows));
            }
        }
        for (f32& v : out) v = std::min(v, 1.0f);
    }

private:
    struct Edge {
        f32 x, top, bottom, slope;
        i32 way;
    };
    std::vector<Edge> edges;

    static void span(f32* line, u32 w, f32 x0, f32 x1, f32 share) {
        x0 = std::clamp(x0, 0.0f, static_cast<f32>(w)), x1 = std::clamp(x1, 0.0f, static_cast<f32>(w));
        if (x1 <= x0) return;
        const u32 first = static_cast<u32>(x0), last = std::min(static_cast<u32>(x1), w - 1);
        if (first == last) {
            line[first] += (x1 - x0) * share;
            return;
        }
        line[first] += (static_cast<f32>(first + 1) - x0) * share;
        for (u32 x = first + 1; x < last; ++x) line[x] += share;
        line[last] += (x1 - static_cast<f32>(last)) * share;
    }
};

// A line as pieces that together cover it: a box per part, and what joins and ends them. All wound the same way, so they add up to one shape
class Stroker {
public:
    Stroker(Filler& f, const VectorStroke& s, const Matrix& m) : filler(f), stroke(s), matrix(m), half(s.width * 0.5f) {
        const f32 scale = std::sqrt(std::fabs(m.determinant()));
        circle = static_cast<u32>(std::clamp(std::ceil(std::sqrt(std::max(half * scale, 0.1f)) * 6.0f), 8.0f, 64.0f));
    }
    void line(const Line& l) {
        if (stroke.dash.empty()) {
            run(l.points, l.closed);
            return;
        }
        f32 total = 0.0f;
        for (const f32 d : stroke.dash) total += std::max(d, 0.0f);
        if (total <= 1e-4f) return run(l.points, l.closed);
        size_t part = 0;
        f32 left = std::fmod(stroke.dashOffset, total);
        if (left < 0.0f) left += total;
        while (left > 0.0f && left >= stroke.dash[part % stroke.dash.size()]) { // a dash of length 0 at the start is a dot
            left -= std::max(stroke.dash[part % stroke.dash.size()], 0.0f);
            ++part;
        }
        left = stroke.dash[part % stroke.dash.size()] - left;
        std::vector<Point> points = l.points, piece;
        if (l.closed && !points.empty()) points.push_back(points.front());
        if (!points.empty()) piece.push_back(points.front());
        size_t cuts = 0;
        for (size_t i = 0; i + 1 < points.size(); ++i) {
            Point a = points[i];
            const Point b = points[i + 1];
            for (;;) {
                const f32 dx = b.x - a.x, dy = b.y - a.y, length = std::sqrt(dx * dx + dy * dy);
                if (length <= left || ++cuts > 20000) {
                    left -= length;
                    piece.push_back(b);
                    break;
                }
                a = {a.x + dx / length * left, a.y + dy / length * left};
                piece.push_back(a);
                if (part % 2 == 0) run(piece, false);
                piece.assign(1, a);
                ++part;
                left = std::max(stroke.dash[part % stroke.dash.size()], 0.0f);
                if (left <= 0.0f && part % 2 == 1) ++part, left = std::max(stroke.dash[part % stroke.dash.size()], 0.0f);
            }
        }
        if (part % 2 == 0) run(piece, false);
    }

private:
    Filler& filler;
    const VectorStroke& stroke;
    Matrix matrix;
    f32 half;
    u32 circle;
    std::vector<Point> shape;

    void add() { // shape, in pixels, wound the same way as the others
        f32 area = 0.0f;
        for (Point& p : shape) matrix.apply(p.x, p.y);
        for (size_t i = 0; i < shape.size(); ++i) {
            const Point &a = shape[i], &b = shape[(i + 1) % shape.size()];
            area += a.x * b.y - b.x * a.y;
        }
        if (area < 0.0f) std::reverse(shape.begin(), shape.end());
        filler.polygon(shape);
    }
    void dot(Point c) {
        shape.clear();
        for (u32 i = 0; i < circle; ++i) {
            const f32 a = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(circle);
            shape.push_back({c.x + std::cos(a) * half, c.y + std::sin(a) * half});
        }
        add();
    }
    void joint(Point at, Point in, Point out) { // in, out: directions of length 1
        const f32 cross = in.x * out.y - in.y * out.x, dot2 = in.x * out.x + in.y * out.y;
        if (std::fabs(cross) < 1e-4f && dot2 > 0.0f) return;
        if (stroke.join == LineJoin::Round || dot2 > 0.95f) return dot(at); // parts of a curve too
        const f32 side = cross > 0.0f ? -1.0f : 1.0f; // the outer side
        const Point a{at.x - in.y * half * side, at.y + in.x * half * side}, b{at.x - out.y * half * side, at.y + out.x * half * side};
        shape.assign({at, a});
        const f32 cosHalf = std::sqrt(std::max((1.0f + dot2) * 0.5f, 0.0f)); // of half the turn: the tip is at half / cosHalf
        if (stroke.join == LineJoin::Miter && cosHalf > 1e-3f && 1.0f / cosHalf <= stroke.miterLimit) {
            const f32 mx = a.x + b.x - 2 * at.x, my = a.y + b.y - 2 * at.y, length = std::sqrt(mx * mx + my * my);
            if (length > 1e-6f) shape.push_back({at.x + mx / length * half / cosHalf, at.y + my / length * half / cosHalf});
        }
        shape.push_back(b);
        add();
    }
    void run(const std::vector<Point>& points, bool closed) {
        std::vector<Point> way; // directions
        std::vector<Point> at;
        for (const Point& p : points)
            if (at.empty() || std::fabs(p.x - at.back().x) + std::fabs(p.y - at.back().y) > 1e-5f) at.push_back(p);
        if (at.empty()) return;
        if (at.size() == 1) {
            if (stroke.cap == LineCap::Round) dot(at[0]);
            return;
        }
        const size_t count = closed && at.size() > 2 ? at.size() : at.size() - 1;
        for (size_t i = 0; i < count; ++i) {
            const Point &a = at[i], &b = at[(i + 1) % at.size()];
            const f32 dx = b.x - a.x, dy = b.y - a.y, length = std::max(std::sqrt(dx * dx + dy * dy), 1e-6f);
            way.push_back({dx / length, dy / length});
        }
        for (size_t i = 0; i < count; ++i) {
            Point a = at[i], b = at[(i + 1) % at.size()];
            const Point w = way[i];
            if (count < at.size() && stroke.cap == LineCap::Square) {
                if (i == 0) a = {a.x - w.x * half, a.y - w.y * half};
                if (i + 1 == count) b = {b.x + w.x * half, b.y + w.y * half};
            }
            const f32 nx = -w.y * half, ny = w.x * half;
            shape.assign({{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}});
            add();
            if (i + 1 < count) joint(at[i + 1], w, way[i + 1]);
            else if (count == at.size()) joint(at[0], w, way[0]);
        }
        if (count < at.size() && stroke.cap == LineCap::Round) dot(at.front()), dot(at.back());
    }
};

// A corner path with rounded corners: each corner is cut "rounding" of the way to the middle of its shorter side
void addRounded(VectorPath& out, const std::vector<Point>& points, f32 rounding) {
    const size_t n = points.size();
    if (n < 3) return;
    const f32 share = std::clamp(rounding, 0.0f, 1.0f) * 0.5f;
    for (size_t i = 0; i < n; ++i) {
        const Point &p = points[i], &a = points[(i + n - 1) % n], &b = points[(i + 1) % n];
        if (share <= 0.0f) {
            if (i == 0) out.moveTo(p.x, p.y);
            else out.lineTo(p.x, p.y);
            continue;
        }
        const Point from{p.x + (a.x - p.x) * share, p.y + (a.y - p.y) * share}, to{p.x + (b.x - p.x) * share, p.y + (b.y - p.y) * share};
        if (i == 0) out.moveTo(from.x, from.y);
        else out.lineTo(from.x, from.y);
        out.curveTo(from.x + (p.x - from.x) * kArc, from.y + (p.y - from.y) * kArc, to.x + (p.x - to.x) * kArc, to.y + (p.y - to.y) * kArc, to.x, to.y);
    }
    out.close();
}

// Part of an ellipse as curves of at most a quarter each; angles in radians, clockwise on screen from the right. The path is at its start
void arcTo(VectorPath& out, f32 cx, f32 cy, f32 rx, f32 ry, f32 turn, f32 from, f32 sweep) {
    if (!std::isfinite(sweep)) return;
    const u32 pieces = std::max(1u, static_cast<u32>(std::ceil(std::fabs(sweep) / (kPi * 0.5f) - 1e-4f)));
    const f32 step = sweep / static_cast<f32>(pieces), k = 4.0f / 3.0f * std::tan(step * 0.25f), co = std::cos(turn), si = std::sin(turn);
    const auto at = [&](f32 x, f32 y) { return Point{cx + x * rx * co - y * ry * si, cy + x * rx * si + y * ry * co}; };
    for (u32 i = 0; i < pieces; ++i) {
        const f32 a = from + step * static_cast<f32>(i), b = a + step;
        const Point c1 = at(std::cos(a) - k * std::sin(a), std::sin(a) + k * std::cos(a)), c2 = at(std::cos(b) + k * std::sin(b), std::sin(b) - k * std::cos(b)),
                    end = at(std::cos(b), std::sin(b));
        out.curveTo(c1.x, c1.y, c2.x, c2.y, end.x, end.y);
    }
}

// SVG's "A": from the end points to the center
void svgArc(VectorPath& out, f32 x0, f32 y0, f32 rx, f32 ry, f32 degrees, bool large, bool clockwise, f32 x, f32 y) {
    rx = std::fabs(rx), ry = std::fabs(ry);
    if (rx < 1e-6f || ry < 1e-6f || (x0 == x && y0 == y)) return out.lineTo(x, y);
    const f32 turn = degrees * kPi / 180.0f, co = std::cos(turn), si = std::sin(turn);
    const f32 hx = (x0 - x) * 0.5f, hy = (y0 - y) * 0.5f, px = co * hx + si * hy, py = -si * hx + co * hy;
    if (const f32 over = px * px / (rx * rx) + py * py / (ry * ry); over > 1.0f) rx *= std::sqrt(over), ry *= std::sqrt(over);
    const f32 top = rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px, under = rx * rx * py * py + ry * ry * px * px;
    const f32 k = (large == clockwise ? -1.0f : 1.0f) * std::sqrt(std::max(top / std::max(under, 1e-12f), 0.0f));
    const f32 qx = k * rx * py / ry, qy = -k * ry * px / rx;
    const f32 cx = co * qx - si * qy + (x0 + x) * 0.5f, cy = si * qx + co * qy + (y0 + y) * 0.5f;
    const f32 from = std::atan2((py - qy) / ry, (px - qx) / rx), to = std::atan2((-py - qy) / ry, (-px - qx) / rx);
    f32 sweep = to - from;
    if (clockwise && sweep < 0.0f) sweep += 2 * kPi;
    if (!clockwise && sweep > 0.0f) sweep -= 2 * kPi;
    arcTo(out, cx, cy, rx, ry, turn, from, sweep);
}

// Reads numbers as SVG writes them: "1.5-2,.5e1"
struct Numbers {
    std::string_view text;
    size_t at = 0;

    void skip() {
        while (at < text.size() && (text[at] == ' ' || text[at] == ',' || text[at] == '\t' || text[at] == '\n' || text[at] == '\r')) ++at;
    }
    bool next(f32& out) {
        skip();
        size_t end = at;
        if (end < text.size() && (text[end] == '-' || text[end] == '+')) ++end;
        bool digits = false, dot = false;
        for (; end < text.size(); ++end) {
            if (text[end] >= '0' && text[end] <= '9') digits = true;
            else if (text[end] == '.' && !dot) dot = true;
            else break;
        }
        if (!digits) return false;
        if (end < text.size() && (text[end] == 'e' || text[end] == 'E')) {
            size_t e = end + 1;
            if (e < text.size() && (text[e] == '-' || text[e] == '+')) ++e;
            if (e < text.size() && text[e] >= '0' && text[e] <= '9') {
                while (e < text.size() && text[e] >= '0' && text[e] <= '9') ++e;
                end = e;
            }
        }
        out = std::strtof(std::string(text.substr(at, end - at)).c_str(), nullptr);
        at = end;
        return std::isfinite(out);
    }
    bool flag(bool& out) { // of an arc: may stand right before the next number
        skip();
        if (at >= text.size() || (text[at] != '0' && text[at] != '1')) return false;
        out = text[at++] == '1';
        return true;
    }
};

} // namespace

// ---------------------------------------------------------------- Paths

void VectorPath::moveTo(f32 x, f32 y) { subs.push_back({{x, y}, false}); }
void VectorPath::lineTo(f32 x, f32 y) {
    if (subs.empty()) return moveTo(x, y);
    const std::vector<f32>& p = subs.back().points;
    const size_t from = subs.back().closed ? 0 : p.size() - 2; // after a close: where that part started
    const f32 x0 = p[from], y0 = p[from + 1];
    curveTo(x0 + (x - x0) / 3.0f, y0 + (y - y0) / 3.0f, x0 + (x - x0) * 2.0f / 3.0f, y0 + (y - y0) * 2.0f / 3.0f, x, y);
}
void VectorPath::curveTo(f32 x1, f32 y1, f32 x2, f32 y2, f32 x, f32 y) {
    if (subs.empty()) moveTo(x1, y1);
    if (subs.back().closed) { // goes on from where the closed part started
        const f32 sx = subs.back().points[0], sy = subs.back().points[1];
        moveTo(sx, sy);
    }
    std::vector<f32>& p = subs.back().points;
    p.insert(p.end(), {x1, y1, x2, y2, x, y});
}
void VectorPath::close() {
    if (!subs.empty()) subs.back().closed = true;
}
void VectorPath::bounds(f32 out[4]) const {
    out[0] = out[1] = 1e9f, out[2] = out[3] = -1e9f;
    for (const Sub& s : subs)
        for (size_t i = 0; i + 1 < s.points.size(); i += 2) {
            out[0] = std::min(out[0], s.points[i]), out[1] = std::min(out[1], s.points[i + 1]);
            out[2] = std::max(out[2], s.points[i]), out[3] = std::max(out[3], s.points[i + 1]);
        }
    if (out[2] < out[0]) out[0] = out[1] = out[2] = out[3] = 0.0f;
}

void tightBounds(const VectorPath& path, f32 out[4]) {
    out[0] = out[1] = 1e9f, out[2] = out[3] = -1e9f;
    const auto take = [&](int axis, f32 v) { out[axis] = std::min(out[axis], v), out[axis + 2] = std::max(out[axis + 2], v); };
    for (const VectorPath::Sub& s : path.subs) {
        if (s.points.size() < 2) continue;
        take(0, s.points[0]), take(1, s.points[1]);
        for (size_t i = 2; i + 5 < s.points.size(); i += 6)
            for (int axis = 0; axis < 2; ++axis) {
                const size_t k = i + static_cast<size_t>(axis);
                const f32 p0 = s.points[k - 2], p1 = s.points[k], p2 = s.points[k + 2], p3 = s.points[k + 4];
                take(axis, p3);
                // Where the curve turns: the roots of its derivative
                const f32 a = -p0 + 3.0f * p1 - 3.0f * p2 + p3, b = 2.0f * (p0 - 2.0f * p1 + p2), c = p1 - p0;
                f32 roots[2] = {-1.0f, -1.0f};
                if (const f32 d = b * b - 4.0f * a * c; d >= 0.0f) { // in the form that stays exact when a is nearly 0 (quadratic curves)
                    const f32 q = -0.5f * (b + (b < 0.0f ? -1.0f : 1.0f) * std::sqrt(d));
                    if (a != 0.0f) roots[0] = q / a;
                    if (q != 0.0f) roots[1] = c / q;
                }
                for (const f32 t : roots)
                    if (t > 0.0f && t < 1.0f) {
                        const f32 u = 1.0f - t;
                        take(axis, u * u * u * p0 + 3.0f * u * u * t * p1 + 3.0f * u * t * t * p2 + t * t * t * p3);
                    }
            }
    }
    if (out[2] < out[0]) out[0] = out[1] = out[2] = out[3] = 0.0f;
}

std::string writePathData(const VectorPath& path, int places) {
    const f64 grain = std::pow(10.0, std::clamp(places, 0, 6));
    std::string out;
    bool after = false; // the last thing written was a number
    const auto number = [&](f32 v) {
        char text[32];
        f64 rounded = std::round(static_cast<f64>(v) * grain) / grain;
        if (rounded == 0.0) rounded = 0.0; // no "-0"
        std::snprintf(text, sizeof(text), "%.9g", rounded);
        if (after && text[0] != '-') out += ' ';
        out += text;
        after = true;
    };
    const auto command = [&](char c) { out += c, after = false; };
    const auto same = [&](f32 a, f32 b) { return std::round(static_cast<f64>(a) * grain) == std::round(static_cast<f64>(b) * grain); };
    for (const VectorPath::Sub& s : path.subs) {
        if (s.points.size() < 2) continue;
        f32 x = s.points[0], y = s.points[1];
        command('M'), number(x), number(y);
        for (size_t i = 2; i + 5 < s.points.size(); i += 6) {
            const f32* p = &s.points[i];
            const f32 dx = p[4] - x, dy = p[5] - y, length = std::sqrt(dx * dx + dy * dy);
            const auto off = [&](f32 px, f32 py) { return length > 1e-6f ? std::fabs((px - x) * dy - (py - y) * dx) / length : std::hypot(px - x, py - y); };
            const f32 slack = static_cast<f32>(0.25 / grain);
            if (off(p[0], p[1]) <= slack && off(p[2], p[3]) <= slack) { // a line
                const bool back = s.closed && i + 6 >= s.points.size() && same(p[4], s.points[0]) && same(p[5], s.points[1]);
                if (back) break; // Z draws it
                if (same(p[5], y) && !same(p[4], x)) command('H'), number(p[4]);
                else if (same(p[4], x) && !same(p[5], y)) command('V'), number(p[5]);
                else command('L'), number(p[4]), number(p[5]);
            } else {
                command('C');
                for (int k = 0; k < 6; ++k) number(p[k]);
            }
            x = p[4], y = p[5];
        }
        if (s.closed) command('Z');
    }
    return out;
}

bool parsePathData(std::string_view data, VectorPath& out) {
    Numbers in{data};
    char command = 0, last = 0;
    f32 x = 0, y = 0, startX = 0, startY = 0, controlX = 0, controlY = 0;
    for (;;) {
        in.skip();
        if (in.at >= data.size()) return !out.subs.empty();
        const char c = data[in.at];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) command = c, ++in.at;
        else if (command == 'Z' || command == 'z' || !command) return false;
        else if (command == 'M') command = 'L'; // more points after a move are lines
        else if (command == 'm') command = 'l';
        const bool relative = command >= 'a';
        const char kind = static_cast<char>(relative ? command - 32 : command);
        const f32 bx = relative ? x : 0.0f, by = relative ? y : 0.0f;
        f32 v[7] = {};
        const auto read = [&](int count) {
            for (int i = 0; i < count; ++i)
                if (!in.next(v[i])) return false;
            return true;
        };
        if (kind != 'M' && out.subs.empty()) return false;
        switch (kind) {
        case 'M':
            if (!read(2)) return false;
            x = startX = v[0] + bx, y = startY = v[1] + by;
            out.moveTo(x, y);
            break;
        case 'L':
            if (!read(2)) return false;
            x = v[0] + bx, y = v[1] + by;
            out.lineTo(x, y);
            break;
        case 'H':
            if (!read(1)) return false;
            x = v[0] + bx;
            out.lineTo(x, y);
            break;
        case 'V':
            if (!read(1)) return false;
            y = v[0] + by;
            out.lineTo(x, y);
            break;
        case 'C':
        case 'S': {
            if (!read(kind == 'C' ? 6 : 4)) return false;
            if (kind == 'S') { // the first control point mirrors the one before
                v[5] = v[3], v[4] = v[2], v[3] = v[1], v[2] = v[0];
                v[0] = (last == 'C' ? 2 * x - controlX : x) - bx, v[1] = (last == 'C' ? 2 * y - controlY : y) - by;
            }
            controlX = v[2] + bx, controlY = v[3] + by;
            out.curveTo(v[0] + bx, v[1] + by, controlX, controlY, v[4] + bx, v[5] + by);
            x = v[4] + bx, y = v[5] + by;
            break;
        }
        case 'Q':
        case 'T': {
            if (!read(kind == 'Q' ? 4 : 2)) return false;
            if (kind == 'T') {
                v[2] = v[0], v[3] = v[1];
                controlX = last == 'Q' ? 2 * x - controlX : x, controlY = last == 'Q' ? 2 * y - controlY : y;
            } else controlX = v[0] + bx, controlY = v[1] + by;
            const f32 ex = v[2] + bx, ey = v[3] + by;
            out.curveTo(x + (controlX - x) * 2 / 3, y + (controlY - y) * 2 / 3, ex + (controlX - ex) * 2 / 3, ey + (controlY - ey) * 2 / 3, ex, ey);
            x = ex, y = ey;
            break;
        }
        case 'A': {
            bool large = false, clockwise = false;
            if (!read(3) || !in.flag(large) || !in.flag(clockwise) || !in.next(v[3]) || !in.next(v[4])) return false;
            svgArc(out, x, y, v[0], v[1], v[2], large, clockwise, v[3] + bx, v[4] + by);
            x = v[3] + bx, y = v[4] + by;
            break;
        }
        case 'Z':
            out.close();
            x = startX, y = startY;
            break;
        default: return false;
        }
        last = kind == 'S' ? 'C' : kind == 'T' ? 'Q' : kind;
    }
}

void addRect(VectorPath& out, f32 x, f32 y, f32 w, f32 h, const f32 radii[4]) {
    const f32 limit = std::min(w, h) * 0.5f;
    f32 r[4];
    for (int i = 0; i < 4; ++i) r[i] = std::clamp(radii[i], 0.0f, std::max(limit, 0.0f));
    out.moveTo(x + r[0], y);
    out.lineTo(x + w - r[1], y);
    if (r[1] > 0) out.curveTo(x + w - r[1] * (1 - kArc), y, x + w, y + r[1] * (1 - kArc), x + w, y + r[1]);
    out.lineTo(x + w, y + h - r[2]);
    if (r[2] > 0) out.curveTo(x + w, y + h - r[2] * (1 - kArc), x + w - r[2] * (1 - kArc), y + h, x + w - r[2], y + h);
    out.lineTo(x + r[3], y + h);
    if (r[3] > 0) out.curveTo(x + r[3] * (1 - kArc), y + h, x, y + h - r[3] * (1 - kArc), x, y + h - r[3]);
    out.lineTo(x, y + r[0]);
    if (r[0] > 0) out.curveTo(x, y + r[0] * (1 - kArc), x + r[0] * (1 - kArc), y, x + r[0], y);
    out.close();
}

void addEllipse(VectorPath& out, f32 cx, f32 cy, f32 rx, f32 ry) {
    out.moveTo(cx + rx, cy);
    arcTo(out, cx, cy, rx, ry, 0.0f, 0.0f, 2 * kPi);
    out.close();
}

void addPolygon(VectorPath& out, f32 w, f32 h, u32 corners, f32 rounding) {
    std::vector<Point> points;
    corners = std::clamp(corners, 3u, 64u);
    for (u32 i = 0; i < corners; ++i) {
        const f32 a = 2 * kPi * static_cast<f32>(i) / static_cast<f32>(corners);
        points.push_back({w * 0.5f + std::sin(a) * w * 0.5f, h * 0.5f - std::cos(a) * h * 0.5f});
    }
    addRounded(out, points, rounding);
}

void addStar(VectorPath& out, f32 w, f32 h, u32 count, f32 inner, f32 rounding) {
    std::vector<Point> points;
    count = std::clamp(count, 3u, 64u);
    for (u32 i = 0; i < count * 2; ++i) {
        const f32 a = kPi * static_cast<f32>(i) / static_cast<f32>(count), r = (i & 1) ? std::clamp(inner, 0.01f, 1.0f) * 0.5f : 0.5f;
        points.push_back({w * (0.5f + std::sin(a) * r), h * (0.5f - std::cos(a) * r)});
    }
    addRounded(out, points, rounding);
}

void addRing(VectorPath& out, f32 w, f32 h, f32 thickness, f32 fromDegrees, f32 sweepDegrees) {
    const f32 cx = w * 0.5f, cy = h * 0.5f, inner = 1.0f - std::clamp(thickness, 0.0f, 1.0f);
    const f32 from = (fromDegrees - 90.0f) * kPi / 180.0f, sweep = std::clamp(sweepDegrees, -360.0f, 360.0f) * kPi / 180.0f;
    if (std::fabs(sweep) >= 2 * kPi - 1e-4f) {
        addEllipse(out, cx, cy, cx, cy);
        if (inner > 0.0f) { // the other way round: a hole
            out.moveTo(cx + cx * inner, cy);
            arcTo(out, cx, cy, cx * inner, cy * inner, 0.0f, 0.0f, -2 * kPi);
            out.close();
        }
        return;
    }
    out.moveTo(cx + std::cos(from) * cx, cy + std::sin(from) * cy);
    arcTo(out, cx, cy, cx, cy, 0.0f, from, sweep);
    out.lineTo(cx + std::cos(from + sweep) * cx * inner, cy + std::sin(from + sweep) * cy * inner);
    if (inner > 0.0f) arcTo(out, cx, cy, cx * inner, cy * inner, 0.0f, from + sweep, -sweep);
    out.close();
}

// ---------------------------------------------------------------- Drawing

u32 stopColor(const std::vector<VectorStop>& stops, f32 at) {
    if (stops.empty()) return 0;
    if (at <= stops.front().at) return stops.front().color;
    for (size_t i = 1; i < stops.size(); ++i) {
        if (at > stops[i].at) continue;
        const VectorStop &a = stops[i - 1], &b = stops[i];
        const f32 t = b.at > a.at ? (at - a.at) / (b.at - a.at) : 1.0f;
        u32 out = 0;
        for (int c = 0; c < 32; c += 8) {
            const f32 x = static_cast<f32>((a.color >> c) & 0xFF), y = static_cast<f32>((b.color >> c) & 0xFF);
            out |= static_cast<u32>(x + (y - x) * t + 0.5f) << c;
        }
        return out;
    }
    return stops.back().color;
}

namespace {

f32 paintAt(const VectorPaint& p, f32 x, f32 y) { // 0..1 along the gradient, in its own coordinates
    if (p.kind == VectorPaintKind::Linear) {
        const f32 dx = p.p[2] - p.p[0], dy = p.p[3] - p.p[1];
        return ((x - p.p[0]) * dx + (y - p.p[1]) * dy) / std::max(dx * dx + dy * dy, 1e-12f);
    }
    if (p.kind == VectorPaintKind::Radial) {
        const f32 dx = (x - p.p[0]) / std::max(p.p[2], 1e-6f), dy = (y - p.p[1]) / std::max(p.p[3], 1e-6f);
        return std::sqrt(dx * dx + dy * dy);
    }
    f32 turn = std::atan2(x - p.p[0], p.p[1] - y) / (2 * kPi) - p.p[2] / 360.0f; // clockwise from the top
    return turn - std::floor(turn);
}

void over(f32* to, u32 color, f32 share) { // premultiplied
    const f32 a = static_cast<f32>(color >> 24) / 255.0f * share;
    if (a <= 0.0f) return;
    for (int c = 0; c < 3; ++c) to[c] = static_cast<f32>((color >> (c * 8)) & 0xFF) / 255.0f * a + to[c] * (1.0f - a);
    to[3] = a + to[3] * (1.0f - a);
}

void straight(const std::vector<f32>& from, std::vector<u8>& rgba) {
    rgba.resize(from.size());
    for (size_t i = 0; i + 3 < from.size(); i += 4) {
        const f32 a = from[i + 3];
        for (size_t c = 0; c < 3; ++c) rgba[i + c] = a > 0.0f ? static_cast<u8>(std::clamp(from[i + c] / a, 0.0f, 1.0f) * 255.0f + 0.5f) : u8{0};
        rgba[i + 3] = static_cast<u8>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
}

} // namespace

void coverage(const VectorPath& path, bool evenOdd, const f32 m[6], u32 w, u32 h, std::vector<f32>& out) {
    const Matrix matrix = Matrix::from(m);
    std::vector<Line> lines;
    flatten(path, std::sqrt(std::fabs(matrix.determinant())), lines);
    Filler filler;
    for (Line& l : lines) {
        for (Point& p : l.points) matrix.apply(p.x, p.y);
        filler.polygon(l.points);
    }
    filler.fill(w, h, evenOdd, out);
}

void strokeCoverage(const VectorPath& path, const VectorStroke& stroke, const f32 m[6], u32 w, u32 h, std::vector<f32>& out) {
    const Matrix matrix = Matrix::from(m);
    std::vector<Line> lines;
    flatten(path, std::sqrt(std::fabs(matrix.determinant())), lines);
    Filler filler;
    Stroker stroker(filler, stroke, matrix);
    for (const Line& l : lines) stroker.line(l);
    filler.fill(w, h, false, out);
}

void blurCoverage(std::vector<f32>& values, u32 w, u32 h, f32 radius) {
    const i32 reach = static_cast<i32>(std::lround(radius / 3.0f));
    if (reach <= 0 || w == 0 || h == 0) return;
    std::vector<f32> line(std::max(w, h));
    const f32 share = 1.0f / static_cast<f32>(reach * 2 + 1);
    const auto pass = [&](size_t start, size_t step, u32 count) {
        const auto at = [&](i32 i) { return i < 0 || i >= static_cast<i32>(count) ? 0.0f : line[static_cast<size_t>(i)]; };
        for (u32 i = 0; i < count; ++i) line[i] = values[start + i * step];
        f32 sum = 0.0f;
        for (i32 i = 0; i <= reach && i < static_cast<i32>(count); ++i) sum += at(i); // before the line there is nothing
        for (u32 i = 0; i < count; ++i) {
            values[start + i * step] = std::max(sum * share, 0.0f);
            sum += at(static_cast<i32>(i) + reach + 1) - at(static_cast<i32>(i) - reach);
        }
    };
    for (int k = 0; k < 3; ++k) {
        for (u32 y = 0; y < h; ++y) pass(static_cast<size_t>(y) * w, 1, w);
        for (u32 x = 0; x < w; ++x) pass(x, w, h);
    }
}

void drawVector(const VectorImage& image, u32 w, u32 h, std::vector<u8>& rgba) {
    std::vector<f32> canvas(static_cast<size_t>(w) * h * 4, 0.0f), cover;
    const f32 sx = static_cast<f32>(w) / std::max(image.view[2], 1e-6f), sy = static_cast<f32>(h) / std::max(image.view[3], 1e-6f);
    const Matrix view{sx, 0, 0, sy, -image.view[0] * sx, -image.view[1] * sy};
    for (const VectorShape& s : image.shapes) {
        const Matrix all = view * Matrix::from(s.matrix);
        f32 m[6], box[4];
        all.to(m);
        s.path.bounds(box);
        const Matrix back = all.inverse();
        const auto paint = [&](const VectorPaint& p, f32 opacity) {
            const Matrix own = Matrix::from(p.matrix).inverse();
            const f32 bw = std::max(box[2] - box[0], 1e-6f), bh = std::max(box[3] - box[1], 1e-6f);
            for (u32 y = 0; y < h; ++y)
                for (u32 x = 0; x < w; ++x) {
                    const size_t i = static_cast<size_t>(y) * w + x;
                    if (cover[i] <= 0.0f) continue;
                    u32 color = p.color;
                    if (p.kind != VectorPaintKind::Solid) {
                        f32 px = static_cast<f32>(x) + 0.5f, py = static_cast<f32>(y) + 0.5f;
                        back.apply(px, py);
                        if (p.ofBox) px = (px - box[0]) / bw, py = (py - box[1]) / bh;
                        own.apply(px, py);
                        color = stopColor(p.stops, paintAt(p, px, py));
                    }
                    over(&canvas[i * 4], color, cover[i] * opacity);
                }
        };
        if (s.fill.kind != VectorPaintKind::None) {
            coverage(s.path, s.evenOdd, m, w, h, cover);
            paint(s.fill, s.fillOpacity);
        }
        if (s.strokePaint.kind != VectorPaintKind::None && s.stroke.width > 0.0f) {
            strokeCoverage(s.path, s.stroke, m, w, h, cover);
            paint(s.strokePaint, s.strokeOpacity);
        }
    }
    straight(canvas, rgba);
}

void drawPaint(const VectorPaint& paint, u32 w, u32 h, std::vector<u8>& rgba) {
    rgba.resize(static_cast<size_t>(w) * h * 4);
    // The seam of a conic one and the places of its colors can be hard edges: several samples for the pixels there
    const f32 reach = std::hypot(0.5f / static_cast<f32>(w), 0.5f / static_cast<f32>(h)) / (2 * kPi);
    const auto onEdge = [&](f32 px, f32 py) {
        const f32 at = paintAt(paint, px, py), slack = reach / std::max(std::hypot(px - paint.p[0], py - paint.p[1]), 1e-6f); // how much a pixel spans
        return at <= slack || at >= 1.0f - slack || std::any_of(paint.stops.begin(), paint.stops.end(), [&](const VectorStop& s) { return std::fabs(s.at - at) <= slack; });
    };
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const u32 across = paint.kind == VectorPaintKind::Conic && onEdge((static_cast<f32>(x) + 0.5f) / static_cast<f32>(w), (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h)) ? 3 : 1;
            f32 sum[4] = {};
            for (u32 k = 0; k < across * across; ++k) {
                const f32 px = (static_cast<f32>(x) + (static_cast<f32>(k % across) + 0.5f) / static_cast<f32>(across)) / static_cast<f32>(w);
                const f32 py = (static_cast<f32>(y) + (static_cast<f32>(k / across) + 0.5f) / static_cast<f32>(across)) / static_cast<f32>(h);
                const u32 c = paint.kind == VectorPaintKind::Solid ? paint.color : stopColor(paint.stops, paintAt(paint, px, py));
                const f32 a = static_cast<f32>(c >> 24);
                for (int i = 0; i < 3; ++i) sum[i] += static_cast<f32>((c >> (i * 8)) & 0xFF) * a;
                sum[3] += a;
            }
            u8* to = &rgba[(static_cast<size_t>(y) * w + x) * 4];
            for (int i = 0; i < 3; ++i) to[i] = sum[3] > 0.0f ? static_cast<u8>(std::clamp(sum[i] / sum[3] + 0.5f, 0.0f, 255.0f)) : u8{0};
            to[3] = static_cast<u8>(sum[3] / static_cast<f32>(across * across) + 0.5f);
        }
}

// ---------------------------------------------------------------- SVG

namespace {

using Attributes = std::vector<std::pair<std::string, std::string>>;

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\n' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

const std::string* valueOf(const Attributes& a, std::string_view name) {
    for (size_t i = a.size(); i-- > 0;) // the last one wins (a style after an attribute)
        if (a[i].first == name) return &a[i].second;
    return nullptr;
}

f32 numberOf(const Attributes& a, std::string_view name, f32 fallback, f32 whole = 0.0f) {
    const std::string* v = valueOf(a, name);
    if (!v) return fallback;
    Numbers in{*v};
    f32 out = fallback;
    if (!in.next(out)) return fallback;
    const std::string_view unit = trimmed(std::string_view(*v).substr(in.at));
    if (unit == "%") return out / 100.0f * (whole > 0.0f ? whole : 1.0f);
    if (unit == "mm") return out * 96.0f / 25.4f;
    if (unit == "cm") return out * 96.0f / 2.54f;
    if (unit == "in") return out * 96.0f;
    if (unit == "pt") return out * 96.0f / 72.0f;
    return out;
}

// "property: value; ..." as attributes
void readStyle(std::string_view text, Attributes& out) {
    while (!text.empty()) {
        const size_t end = std::min(text.find(';'), text.size());
        const std::string_view one = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const size_t colon = one.find(':');
        if (colon == std::string_view::npos) continue;
        out.emplace_back(std::string(trimmed(one.substr(0, colon))), std::string(trimmed(one.substr(colon + 1))));
    }
}

bool svgColor(std::string_view s, u32& out) {
    s = trimmed(s);
    if (s.empty()) return false;
    if (s[0] == '#') {
        u32 v[8] = {};
        size_t n = 0;
        for (const char c : s.substr(1)) {
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0 || n == 8) return false;
            v[n++] = static_cast<u32>(d);
        }
        if (n == 3 || n == 4) return out = (v[0] * 17) | (v[1] * 17) << 8 | (v[2] * 17) << 16 | (n == 4 ? v[3] * 17 : 255u) << 24, true;
        if (n == 6 || n == 8) return out = (v[0] * 16 + v[1]) | (v[2] * 16 + v[3]) << 8 | (v[4] * 16 + v[5]) << 16 | (n == 8 ? v[6] * 16 + v[7] : 255u) << 24, true;
        return false;
    }
    if (s.substr(0, 3) == "rgb") {
        const size_t open = s.find('(');
        if (open == std::string_view::npos) return false;
        Numbers in{s.substr(open + 1)};
        f32 v[4] = {0, 0, 0, 1};
        for (int i = 0; i < 4; ++i) {
            in.skip();
            if (in.at < in.text.size() && in.text[in.at] == '/') ++in.at;
            if (!in.next(v[i])) {
                if (i < 3) return false;
                break;
            }
            if (in.at < in.text.size() && in.text[in.at] == '%') ++in.at, v[i] *= i < 3 ? 2.55f : 0.01f;
        }
        const auto byte = [](f32 x) { return static_cast<u32>(std::clamp(x, 0.0f, 255.0f) + 0.5f); };
        return out = byte(v[0]) | byte(v[1]) << 8 | byte(v[2]) << 16 | byte(v[3] * 255.0f) << 24, true;
    }
    static constexpr std::pair<std::string_view, u32> kNames[] = { // RRGGBB
        {"black", 0x000000}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000}, {"blue", 0x0000FF}, {"yellow", 0xFFFF00}, {"cyan", 0x00FFFF}, {"aqua", 0x00FFFF},
        {"magenta", 0xFF00FF}, {"fuchsia", 0xFF00FF}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xC0C0C0}, {"maroon", 0x800000}, {"olive", 0x808000}, {"lime", 0x00FF00},
        {"teal", 0x008080}, {"navy", 0x000080}, {"purple", 0x800080}, {"orange", 0xFFA500}, {"pink", 0xFFC0CB}, {"brown", 0xA52A2A}, {"gold", 0xFFD700}, {"tomato", 0xFF6347},
        {"crimson", 0xDC143C}, {"indigo", 0x4B0082}, {"violet", 0xEE82EE}, {"coral", 0xFF7F50}, {"khaki", 0xF0E68C}, {"skyblue", 0x87CEEB}, {"lightgray", 0xD3D3D3},
        {"lightgrey", 0xD3D3D3}, {"darkgray", 0xA9A9A9}, {"darkgrey", 0xA9A9A9}, {"dimgray", 0x696969}, {"dimgrey", 0x696969}, {"whitesmoke", 0xF5F5F5}};
    for (const auto& [name, value] : kNames)
        if (s == name) return out = (value >> 16) | (value & 0xFF00) | (value & 0xFF) << 16 | 0xFF000000u, true;
    if (s == "currentColor" || s == "currentcolor") return out = 0xFFFFFFFFu, true; // white, so the node's tint colors it
    return false;
}

Matrix svgTransform(std::string_view s) {
    Matrix out;
    while (!s.empty()) {
        const size_t open = s.find('('), close = s.find(')');
        if (open == std::string_view::npos || close == std::string_view::npos || close < open) break;
        std::string_view name = trimmed(s.substr(0, open));
        while (!name.empty() && name.front() == ',') name = trimmed(name.substr(1));
        Numbers in{s.substr(open + 1, close - open - 1)};
        f32 v[6] = {};
        int n = 0;
        while (n < 6 && in.next(v[n])) ++n;
        Matrix m;
        if (name == "matrix" && n == 6) m = Matrix::from(v);
        else if (name == "translate") m.e = v[0], m.f = v[1];
        else if (name == "scale") m.a = v[0], m.d = n > 1 ? v[1] : v[0];
        else if (name == "rotate") {
            const f32 a = v[0] * kPi / 180.0f, co = std::cos(a), si = std::sin(a);
            m = Matrix{1, 0, 0, 1, v[1], v[2]} * Matrix{co, si, -si, co, 0, 0} * Matrix{1, 0, 0, 1, -v[1], -v[2]};
        } else if (name == "skewX") m.c = std::tan(v[0] * kPi / 180.0f);
        else if (name == "skewY") m.b = std::tan(v[0] * kPi / 180.0f);
        out = out * m;
        s.remove_prefix(close + 1);
    }
    return out;
}

struct Gradient {
    VectorPaint paint;
    std::string from; // href: its stops (and what it doesn't say itself)
    Attributes own;
    bool radial = false;
};

struct Drawing { // what a group gives to what is in it
    std::string fill = "black", stroke = "none";
    f32 fillOpacity = 1, strokeOpacity = 1, opacity = 1;
    VectorStroke line;
    bool evenOdd = false, hidden = false;
    Matrix matrix;
};

struct SvgReader {
    VectorImage& out;
    std::vector<std::string>* notes;
    std::map<std::string, Attributes, std::less<>> classes;
    std::map<std::string, Gradient, std::less<>> gradients;
    std::vector<std::pair<VectorShape, std::pair<std::string, std::string>>> shapes; // and what they are painted with, once every gradient is known

    void note(const std::string& what) {
        if (notes && std::find(notes->begin(), notes->end(), what) == notes->end()) notes->push_back(what);
    }

    void css(std::string_view text) { // ".name { ... }" only
        while (!text.empty()) {
            const size_t open = text.find('{'), close = text.find('}');
            if (open == std::string_view::npos || close == std::string_view::npos || close < open) return;
            std::string_view names = text.substr(0, open);
            while (!names.empty()) {
                const size_t comma = std::min(names.find(','), names.size());
                const std::string_view name = trimmed(names.substr(0, comma));
                if (name.size() > 1 && name[0] == '.') readStyle(text.substr(open + 1, close - open - 1), classes[std::string(name.substr(1))]);
                names.remove_prefix(std::min(comma + 1, names.size()));
            }
            text.remove_prefix(close + 1);
        }
    }

    void styled(Attributes& a) const { // class and style after the attributes: they win
        if (const std::string* names = valueOf(a, "class")) {
            std::string_view rest = *names;
            Attributes found;
            while (!rest.empty()) {
                rest = trimmed(rest);
                const size_t space = std::min(rest.find(' '), rest.size());
                if (const auto it = classes.find(rest.substr(0, space)); it != classes.end()) found.insert(found.end(), it->second.begin(), it->second.end());
                rest.remove_prefix(space);
            }
            a.insert(a.end(), found.begin(), found.end());
        }
        if (const std::string* style = valueOf(a, "style")) {
            Attributes found;
            readStyle(*style, found);
            a.insert(a.end(), found.begin(), found.end());
        }
    }

    static void inherit(Drawing& d, const Attributes& a) {
        const auto word = [&](const char* name, std::string& to) {
            if (const std::string* v = valueOf(a, name); v && *v != "inherit") to = *v;
        };
        word("fill", d.fill), word("stroke", d.stroke);
        d.fillOpacity = numberOf(a, "fill-opacity", d.fillOpacity), d.strokeOpacity = numberOf(a, "stroke-opacity", d.strokeOpacity);
        d.opacity *= std::clamp(numberOf(a, "opacity", 1.0f), 0.0f, 1.0f);
        d.line.width = numberOf(a, "stroke-width", d.line.width), d.line.miterLimit = numberOf(a, "stroke-miterlimit", d.line.miterLimit);
        d.line.dashOffset = numberOf(a, "stroke-dashoffset", d.line.dashOffset);
        std::string s;
        if (word("stroke-linecap", s); !s.empty()) d.line.cap = s == "round" ? LineCap::Round : s == "square" ? LineCap::Square : LineCap::Butt;
        s.clear();
        if (word("stroke-linejoin", s); !s.empty()) d.line.join = s == "round" ? LineJoin::Round : s == "bevel" ? LineJoin::Bevel : LineJoin::Miter;
        s.clear();
        if (word("fill-rule", s); !s.empty()) d.evenOdd = s == "evenodd";
        s.clear();
        if (word("stroke-dasharray", s); !s.empty()) {
            d.line.dash.clear();
            Numbers in{s};
            for (f32 v = 0; d.line.dash.size() < 32 && in.next(v);) d.line.dash.push_back(std::max(v, 0.0f));
            if (d.line.dash.size() % 2) { // an odd list is gone through twice
                const std::vector<f32> once = d.line.dash;
                d.line.dash.insert(d.line.dash.end(), once.begin(), once.end());
            }
        }
        if (const std::string* v = valueOf(a, "display"); v && *v == "none") d.hidden = true;
        if (const std::string* v = valueOf(a, "visibility"); v && *v == "hidden") d.hidden = true;
        if (const std::string* v = valueOf(a, "transform")) d.matrix = d.matrix * svgTransform(*v);
    }

    void add(const Drawing& d, VectorPath path, bool line = false) {
        if (d.hidden || path.subs.empty() || shapes.size() >= 4096) return;
        VectorShape s;
        s.path = std::move(path);
        s.stroke = d.line;
        s.evenOdd = d.evenOdd;
        s.fillOpacity = d.fillOpacity * d.opacity, s.strokeOpacity = d.strokeOpacity * d.opacity;
        d.matrix.to(s.matrix);
        shapes.push_back({std::move(s), {line ? "none" : d.fill, d.stroke}});
    }

    const Gradient* gradientOf(std::string_view name) const {
        const auto it = gradients.find(name);
        return it == gradients.end() ? nullptr : &it->second;
    }
    VectorPaint paintOf(const std::string& text) {
        VectorPaint p;
        if (text == "none" || text == "transparent" || text.empty()) return p;
        if (text.rfind("url(", 0) == 0) {
            std::string name = text.substr(4, std::min(text.find(')'), text.size()) - 4);
            name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return c == '#' || c == '"' || c == '\''; }), name.end());
            const Gradient* g = gradientOf(name);
            if (!g) return note("pattern"), p;
            p = g->paint;
            Attributes all;
            const Gradient* from = g;
            for (int depth = 0; from && depth < 8; ++depth) {
                all.insert(all.begin(), from->own.begin(), from->own.end()); // nearer ones later: they win
                if (p.stops.empty()) p.stops = from->paint.stops;
                from = from->from.empty() ? nullptr : gradientOf(from->from);
            }
            p.kind = g->radial ? VectorPaintKind::Radial : VectorPaintKind::Linear;
            const std::string* units = valueOf(all, "gradientUnits");
            p.ofBox = !units || *units != "userSpaceOnUse";
            const f32 w = p.ofBox ? 1.0f : out.view[2], h = p.ofBox ? 1.0f : out.view[3];
            if (g->radial) {
                p.p[0] = numberOf(all, "cx", 0.5f * w, w), p.p[1] = numberOf(all, "cy", 0.5f * h, h);
                p.p[2] = p.p[3] = numberOf(all, "r", 0.5f * w, w);
            } else {
                p.p[0] = numberOf(all, "x1", 0.0f, w), p.p[1] = numberOf(all, "y1", 0.0f, h);
                p.p[2] = numberOf(all, "x2", w, w), p.p[3] = numberOf(all, "y2", 0.0f, h);
            }
            if (const std::string* t = valueOf(all, "gradientTransform")) svgTransform(*t).to(p.matrix);
            if (p.stops.size() == 1) p.kind = VectorPaintKind::Solid, p.color = p.stops[0].color;
            if (p.stops.empty()) p.kind = VectorPaintKind::None;
            return p;
        }
        p.kind = svgColor(text, p.color) ? VectorPaintKind::Solid : VectorPaintKind::None;
        return p;
    }
};

} // namespace

bool parseSvg(std::string_view text, VectorImage& out, std::vector<std::string>* notes) {
    out = {};
    SvgReader reader{out, notes, {}, {}, {}};
    struct Open {
        std::string name;
        Drawing drawing;
        bool skipped; // in <defs>, <clipPath> ...: not drawn where it stands
    };
    std::vector<Open> open;
    std::string gradient; // the one whose stops come
    bool isSvg = false;
    // Classes may be written after what uses them, so they are read first
    for (size_t at = 0; (at = text.find("<style", at)) != std::string_view::npos;) {
        const size_t from = text.find('>', at), to = text.find("</style", at);
        if (from == std::string_view::npos || to == std::string_view::npos || to < from) break;
        reader.css(text.substr(from + 1, to - from - 1));
        at = to;
    }
    for (size_t at = 0; (at = text.find('<', at)) != std::string_view::npos;) {
        if (text.substr(at, 4) == "<!--") {
            const size_t end = text.find("-->", at);
            if (end == std::string_view::npos) break;
            at = end + 3;
            continue;
        }
        if (text.substr(at, 9) == "<![CDATA[") {
            const size_t end = text.find("]]>", at);
            if (end == std::string_view::npos) break;
            at = end + 3;
            continue;
        }
        size_t end = at + 1; // the ">" outside quotes
        for (char quote = 0; end < text.size() && (quote || text[end] != '>'); ++end) {
            if (quote) quote = text[end] == quote ? '\0' : quote;
            else if (text[end] == '"' || text[end] == '\'') quote = text[end];
        }
        if (end >= text.size()) break;
        std::string_view tag = text.substr(at + 1, end - at - 1);
        at = end + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        if (tag[0] == '/') {
            std::string_view name = trimmed(tag.substr(1));
            if (const size_t colon = name.find(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1); // as the opening tags
            for (size_t i = open.size(); i-- > 0;)
                if (open[i].name == name) {
                    open.resize(i);
                    break;
                }
            if (name == "linearGradient" || name == "radialGradient") gradient.clear();
            continue;
        }
        const bool alone = tag.back() == '/';
        if (alone) tag.remove_suffix(1);
        size_t i = 0;
        while (i < tag.size() && !std::strchr(" \t\n\r", tag[i])) ++i;
        std::string name(tag.substr(0, i));
        if (const size_t colon = name.find(':'); colon != std::string::npos) name.erase(0, colon + 1); // svg:path
        Attributes a;
        while (i < tag.size()) {
            const size_t equals = tag.find('=', i);
            if (equals == std::string_view::npos) break;
            const std::string_view key = trimmed(tag.substr(i, equals - i));
            size_t q = equals + 1;
            while (q < tag.size() && tag[q] != '"' && tag[q] != '\'') ++q;
            if (q >= tag.size()) break;
            const size_t close = tag.find(tag[q], q + 1);
            if (close == std::string_view::npos) break;
            a.emplace_back(std::string(key), std::string(tag.substr(q + 1, close - q - 1)));
            i = close + 1;
        }
        reader.styled(a);
        Drawing d = open.empty() ? Drawing{} : open.back().drawing;
        bool skipped = !open.empty() && open.back().skipped;
        const bool isGradient = name == "linearGradient" || name == "radialGradient";
        if (!isGradient && name != "stop") SvgReader::inherit(d, a);

        if (name == "svg" && !isSvg) {
            isSvg = true;
            if (const std::string* v = valueOf(a, "viewBox")) {
                Numbers in{*v};
                for (f32& n : out.view)
                    if (!in.next(n)) break;
            }
            const auto side = [&](const char* key, f32 whole) { // 0: a share of nothing known, the shapes are measured
                const std::string* v = valueOf(a, key);
                return v && whole <= 0.0f && v->find('%') != std::string::npos ? 0.0f : numberOf(a, key, whole, whole);
            };
            out.width = side("width", out.view[2]), out.height = side("height", out.view[3]);
            if (out.view[2] <= 0.0f || out.view[3] <= 0.0f) out.view[2] = out.width, out.view[3] = out.height;
            if (out.width <= 0.0f || out.height <= 0.0f) out.width = out.view[2], out.height = out.view[3];
        } else if (isGradient) {
            if (const std::string* id = valueOf(a, "id")) {
                Gradient& g = reader.gradients[*id];
                g.radial = name == "radialGradient";
                g.own = a;
                for (const char* link : {"href", "xlink:href"})
                    if (const std::string* v = valueOf(a, link); v && v->size() > 1 && (*v)[0] == '#') g.from = v->substr(1);
                gradient = alone ? std::string() : *id;
            }
        } else if (name == "stop" && !gradient.empty()) {
            u32 color = 0xFF000000u;
            if (const std::string* v = valueOf(a, "stop-color")) svgColor(*v, color);
            const f32 alpha = std::clamp(numberOf(a, "stop-opacity", 1.0f), 0.0f, 1.0f) * static_cast<f32>(color >> 24);
            std::vector<VectorStop>& stops = reader.gradients[gradient].paint.stops;
            f32 where = std::clamp(numberOf(a, "offset", 0.0f), 0.0f, 1.0f);
            if (!stops.empty()) where = std::max(where, stops.back().at);
            stops.push_back({where, (color & 0xFFFFFFu) | static_cast<u32>(alpha + 0.5f) << 24});
        } else if (name == "defs" || name == "clipPath" || name == "mask" || name == "symbol" || name == "marker" || name == "pattern" || name == "filter") {
            skipped = true;
            if (name != "defs") reader.note(name);
        } else if (name == "text" || name == "image" || name == "use" || name == "foreignObject") {
            if (!skipped) reader.note(name);
        } else if (!skipped) {
            VectorPath p;
            if (name == "path") {
                if (const std::string* v = valueOf(a, "d"); v && !parsePathData(*v, p)) reader.note("broken path");
                reader.add(d, std::move(p));
            } else if (name == "rect") {
                const f32 w = numberOf(a, "width", 0, out.view[2]), h = numberOf(a, "height", 0, out.view[3]);
                const f32 rx = numberOf(a, "rx", numberOf(a, "ry", 0)), radii[4] = {rx, rx, rx, rx};
                if (w > 0 && h > 0) addRect(p, numberOf(a, "x", 0), numberOf(a, "y", 0), w, h, radii), reader.add(d, std::move(p));
            } else if (name == "circle" || name == "ellipse") {
                const f32 r = numberOf(a, "r", 0), rx = name == "circle" ? r : numberOf(a, "rx", 0), ry = name == "circle" ? r : numberOf(a, "ry", 0);
                if (rx > 0 && ry > 0) addEllipse(p, numberOf(a, "cx", 0), numberOf(a, "cy", 0), rx, ry), reader.add(d, std::move(p));
            } else if (name == "line") {
                p.moveTo(numberOf(a, "x1", 0), numberOf(a, "y1", 0));
                p.lineTo(numberOf(a, "x2", 0), numberOf(a, "y2", 0));
                reader.add(d, std::move(p), true);
            } else if (name == "polyline" || name == "polygon") {
                if (const std::string* v = valueOf(a, "points")) {
                    Numbers in{*v};
                    for (f32 x = 0, y = 0; in.next(x) && in.next(y);) {
                        if (p.subs.empty()) p.moveTo(x, y);
                        else p.lineTo(x, y);
                    }
                    if (name == "polygon") p.close();
                    reader.add(d, std::move(p));
                }
            }
        }
        if (!alone && open.size() < 256) open.push_back({name, d, skipped});
    }
    for (auto& [shape, painted] : reader.shapes) {
        shape.fill = reader.paintOf(painted.first);
        shape.strokePaint = reader.paintOf(painted.second);
        if (shape.fill.kind != VectorPaintKind::None || shape.strokePaint.kind != VectorPaintKind::None) out.shapes.push_back(std::move(shape));
    }
    if (out.view[2] <= 0.0f || out.view[3] <= 0.0f) { // no size written: what the shapes take
        f32 all[4] = {1e9f, 1e9f, -1e9f, -1e9f};
        for (const VectorShape& s : out.shapes) {
            f32 b[4];
            s.path.bounds(b);
            all[0] = std::min(all[0], b[0]), all[1] = std::min(all[1], b[1]), all[2] = std::max(all[2], b[2]), all[3] = std::max(all[3], b[3]);
        }
        if (all[2] > all[0] && all[3] > all[1]) out.view[0] = all[0], out.view[1] = all[1], out.width = out.view[2] = all[2] - all[0], out.height = out.view[3] = all[3] - all[1];
    }
    return isSvg && !out.shapes.empty() && out.width > 0.0f && out.height > 0.0f;
}

} // namespace mkui
