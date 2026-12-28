#include "mkui/Import.h"

#include "mkui/Format.h"

#include "mkcontract/Json.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <set>

namespace mkui {
namespace {

using mkcontract::Json;

std::string num(f64 v) {
    char text[32];
    f64 rounded = std::round(v * 100.0) / 100.0;
    if (rounded == 0.0) rounded = 0.0; // no "-0"
    std::snprintf(text, sizeof(text), "%.9g", rounded);
    return text;
}
std::string fraction(f64 v) { // of a box: finer
    char text[32];
    f64 rounded = std::round(v * 10000.0) / 10000.0;
    if (rounded == 0.0) rounded = 0.0;
    std::snprintf(text, sizeof(text), "%.9g", rounded);
    return text;
}
std::string hex(u32 c, f32 opacity) {
    const u32 a = static_cast<u32>(std::clamp(static_cast<f32>(c >> 24) * opacity, 0.0f, 255.0f) + 0.5f);
    char text[16];
    if (a == 255) std::snprintf(text, sizeof(text), "#%02X%02X%02X", c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
    else std::snprintf(text, sizeof(text), "#%02X%02X%02X%02X", c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, a);
    return text;
}
void line(SourceNode& node, std::string text) { node.items.push_back({std::move(text)}); }
void child(SourceNode& parent, SourceNode node) {
    parent.items.push_back({std::string(), static_cast<i32>(parent.children.size())});
    parent.children.push_back(std::move(node));
}

struct Names { // letters, digits, _ and -; each once
    std::set<std::string> used;
    std::string operator()(const std::string& wanted, const char* fallback) {
        std::string base;
        bool upper = false;
        for (const char c : wanted) {
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            if (letter) base += upper && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            upper = !letter && !base.empty();
        }
        if (base.empty()) base = fallback;
        if (base.size() > 40) base.resize(40);
        std::string name = base;
        for (int i = 2; !used.insert(name).second; ++i) name = base + std::to_string(i);
        return name;
    }
};

struct Notes {
    std::vector<std::string>* out;
    void operator()(const std::string& what) const {
        if (out && std::find(out->begin(), out->end(), what) == out->end()) out->push_back(what);
    }
};

// ---------------------------------------------------------------- SVG

void apply(const f32 m[6], f32& x, f32& y) {
    const f32 px = x;
    x = m[0] * px + m[2] * y + m[4];
    y = m[1] * px + m[3] * y + m[5];
}

// The corners of a rectangle that stands straight, in any order of its sides
bool isBox(const VectorPath& path) {
    if (path.subs.size() != 1 || !path.subs[0].closed) return false;
    const std::vector<f32>& p = path.subs[0].points;
    f32 b[4];
    path.bounds(b);
    const f32 slack = std::max(b[2] - b[0], b[3] - b[1]) * 1e-4f;
    if (b[2] - b[0] <= slack || b[3] - b[1] <= slack) return false;
    u32 corners = 0;
    for (size_t i = 0; i + 1 < p.size(); i += 2) {
        const f32 x = p[i], y = p[i + 1];
        const bool left = x - b[0] < slack, right = b[2] - x < slack, top = y - b[1] < slack, bottom = b[3] - y < slack;
        if (!left && !right && !top && !bottom) return false; // a point inside: a curve or a slanted side
        if ((left || right) && (top || bottom)) corners |= 1u << ((right ? 1 : 0) + (bottom ? 2 : 0));
    }
    if (corners != 15) return false;
    for (size_t i = 2; i + 5 < p.size(); i += 6) { // each piece runs along one side
        const bool across = std::fabs(p[i + 5] - p[i - 1]) < slack && std::fabs(p[i + 1] - p[i - 1]) < slack && std::fabs(p[i + 3] - p[i - 1]) < slack;
        const bool down = std::fabs(p[i + 4] - p[i - 2]) < slack && std::fabs(p[i] - p[i - 2]) < slack && std::fabs(p[i + 2] - p[i - 2]) < slack;
        if (!across && !down) return false;
    }
    return true;
}

// "linear ...", "radial ...", "conic ..." or a color. box: the shape's bounds, now: where it ended up
std::string paintText(const VectorPaint& paint, f32 opacity, const f32 matrix[6], const f32 box[4], const f32 now[4]) {
    if (paint.kind == VectorPaintKind::Solid) return hex(paint.color, opacity);
    const f32 w = std::max(now[2] - now[0], 1e-4f), h = std::max(now[3] - now[1], 1e-4f);
    const auto place = [&](f32 x, f32 y, f32 out[2]) {
        apply(paint.matrix, x, y);
        if (paint.ofBox) x = box[0] + x * (box[2] - box[0]), y = box[1] + y * (box[3] - box[1]);
        apply(matrix, x, y);
        out[0] = (x - now[0]) / w, out[1] = (y - now[1]) / h;
    };
    std::string text;
    f32 a[2], b[2], c[2];
    place(paint.p[0], paint.p[1], a);
    if (paint.kind == VectorPaintKind::Linear) {
        place(paint.p[2], paint.p[3], b);
        text = "linear " + fraction(a[0]) + " " + fraction(a[1]) + " " + fraction(b[0]) + " " + fraction(b[1]);
    } else if (paint.kind == VectorPaintKind::Radial) {
        place(paint.p[0] + paint.p[2], paint.p[1], b), place(paint.p[0], paint.p[1] + paint.p[3], c);
        text = "radial " + fraction(a[0]) + " " + fraction(a[1]) + " " + fraction(std::hypot(b[0] - a[0], (b[1] - a[1]) * h / w)) + " " + fraction(std::hypot(c[1] - a[1], (c[0] - a[0]) * w / h));
    } else text = "conic " + fraction(a[0]) + " " + fraction(a[1]) + " " + num(paint.p[2]);
    for (const VectorStop& s : paint.stops) text += " " + hex(s.color, opacity) + " " + fraction(s.at);
    return text;
}

} // namespace

bool importSvg(std::string_view svg, const std::string& name, ImportedNode& out, std::vector<std::string>* notes) {
    out = {};
    VectorImage image;
    if (!parseSvg(svg, image, notes)) return false;
    const Notes note{notes};
    Names names;
    const f32 viewW = image.view[2] > 0.0f ? image.view[2] : std::max(image.width, 1.0f), viewH = image.view[3] > 0.0f ? image.view[3] : std::max(image.height, 1.0f);
    out.width = image.width > 0.0f ? image.width : viewW, out.height = image.height > 0.0f ? image.height : viewH;
    const f32 sx = out.width / viewW, sy = out.height / viewH;
    out.node.kind = "frame";
    out.node.name = names(name, "drawing");
    line(out.node, "size " + num(out.width) + " " + num(out.height));
    for (const VectorShape& shape : image.shapes) {
        const f32* m = shape.matrix;
        const f32 toFrame[6] = {m[0] * sx, m[1] * sy, m[2] * sx, m[3] * sy, (m[4] - image.view[0]) * sx, (m[5] - image.view[1]) * sy};
        VectorPath path = shape.path;
        f32 before[4], now[4];
        tightBounds(path, before);
        for (VectorPath::Sub& s : path.subs)
            for (size_t i = 0; i + 1 < s.points.size(); i += 2) apply(toFrame, s.points[i], s.points[i + 1]);
        tightBounds(path, now);
        const bool box = isBox(path);
        for (int axis = 0; axis < 2; ++axis) // a line that stands straight still needs a box
            if (now[axis + 2] - now[axis] < 0.01f) now[axis] -= 0.5f, now[axis + 2] += 0.5f;
        SourceNode n;
        n.kind = "frame";
        n.name = names(box ? "box" : "shape", "shape");
        const f32 w = now[2] - now[0], h = now[3] - now[1];
        line(n, "pos " + num(now[0]) + " " + num(now[1]));
        line(n, "size " + num(w) + " " + num(h));
        if (!box) {
            for (VectorPath::Sub& s : path.subs)
                for (size_t i = 0; i + 1 < s.points.size(); i += 2) s.points[i] -= now[0], s.points[i + 1] -= now[1];
            const int places = std::max(w, h) < 40.0f ? 3 : 2;
            line(n, "shape path " + num(w) + " " + num(h) + " " + writePathData(path, places));
        }
        if (shape.fill.kind != VectorPaintKind::None) line(n, "fill " + paintText(shape.fill, shape.fillOpacity, toFrame, before, now));
        if (shape.evenOdd && path.subs.size() > 1) note("fill-rule evenodd: holes may be filled");
        if (shape.strokePaint.kind != VectorPaintKind::None && shape.stroke.width > 0.0f) {
            const f32 k = std::sqrt(std::fabs(toFrame[0] * toFrame[3] - toFrame[1] * toFrame[2]));
            const u32 color = shape.strokePaint.kind == VectorPaintKind::Solid ? shape.strokePaint.color : stopColor(shape.strokePaint.stops, 0.5f);
            if (shape.strokePaint.kind != VectorPaintKind::Solid) note("a gradient on a line: one color");
            line(n, "stroke " + num(shape.stroke.width * k) + " " + hex(color, shape.strokeOpacity));
            line(n, "strokeAlign center");
            static constexpr const char* kCaps[] = {"butt", "round", "square"};
            static constexpr const char* kJoins[] = {"miter", "round", "bevel"};
            if (shape.stroke.cap != LineCap::Butt) line(n, std::string("strokeCap ") + kCaps[static_cast<size_t>(shape.stroke.cap)]);
            if (shape.stroke.join != LineJoin::Miter) line(n, std::string("strokeJoin ") + kJoins[static_cast<size_t>(shape.stroke.join)]);
            if (const std::vector<f32>& dash = shape.stroke.dash; !dash.empty() && dash[dash.size() > 1 ? 1 : 0] * k >= 0.005f) line(n, "dash " + num(dash[0] * k) + " " + num(dash[dash.size() > 1 ? 1 : 0] * k));
        }
        child(out.node, std::move(n));
    }
    return !out.node.children.empty();
}

// ---------------------------------------------------------------- Figma

namespace {

struct Rect {
    f64 x = 0, y = 0, w = 0, h = 0;
};
Rect rectOf(const Json& j) { return {j["x"].num(), j["y"].num(), j["width"].num(), j["height"].num()}; }

struct FigmaReader {
    Names names;
    Notes note;

    static bool hidden(const Json& j) { return j["visible"].type == Json::Type::Bool && !j["visible"].flag(); }
    static u32 colorOf(const Json& c) {
        const auto byte = [](f64 v) { return static_cast<u32>(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5); };
        return byte(c["r"].num()) | byte(c["g"].num()) << 8 | byte(c["b"].num()) << 16 | byte(c["a"].num(1.0)) << 24;
    }
    // The top one that shows; the others are said to be missing
    const Json* topPaint(const Json& paints) const {
        const Json* top = nullptr;
        size_t count = 0;
        for (const Json& p : paints.array)
            if (!hidden(p) && p["opacity"].num(1.0) > 0.0) top = &p, ++count;
        if (count > 1) note("several fills on a layer: only the top one");
        return top;
    }
    std::string paint(const Json& p) const {
        const std::string type = p["type"].str();
        const f32 opacity = static_cast<f32>(p["opacity"].num(1.0));
        if (type == "SOLID") return hex(colorOf(p["color"]), opacity);
        if (type == "IMAGE") {
            note("pictures: export them from Figma and put them in with \"src\"");
            return "#808080";
        }
        const std::vector<Json>& handles = p["gradientHandlePositions"].array;
        if (type.rfind("GRADIENT_", 0) != 0 || handles.size() < 2) return {};
        const f64 x0 = handles[0]["x"].num(), y0 = handles[0]["y"].num(), x1 = handles[1]["x"].num(), y1 = handles[1]["y"].num();
        std::string text;
        if (type == "GRADIENT_LINEAR") text = "linear " + fraction(x0) + " " + fraction(y0) + " " + fraction(x1) + " " + fraction(y1);
        else if (type == "GRADIENT_ANGULAR") text = "conic " + fraction(x0) + " " + fraction(y0) + " " + num(std::atan2(x1 - x0, -(y1 - y0)) * 57.29577951308232);
        else {
            if (type == "GRADIENT_DIAMOND") note("a diamond gradient: drawn round");
            const Json& side = handles[handles.size() > 2 ? 2 : 1];
            const f64 rx = std::hypot(x1 - x0, y1 - y0), ry = std::hypot(side["x"].num() - x0, side["y"].num() - y0);
            const bool upright = std::fabs(y1 - y0) > std::fabs(x1 - x0); // the first handle points down
            text = "radial " + fraction(x0) + " " + fraction(y0) + " " + fraction(upright ? ry : rx) + " " + fraction(upright ? rx : ry);
        }
        for (const Json& s : p["gradientStops"].array) text += " " + hex(colorOf(s["color"]), opacity) + " " + fraction(s["position"].num());
        return text;
    }

    static std::string sizeWord(const Json& n, bool across, const Json* parent, f64 length) {
        const std::string sizing = n[across ? "layoutSizingHorizontal" : "layoutSizingVertical"].str();
        if (sizing == "HUG") return "hug";
        if (sizing == "FILL") return "fill";
        if (!sizing.empty()) return num(length);
        const std::string parentLayout = parent ? (*parent)["layoutMode"].str("NONE") : "NONE"; // older files
        if (parentLayout == "HORIZONTAL" || parentLayout == "VERTICAL") {
            const bool along = (parentLayout == "HORIZONTAL") == across;
            if (along ? n["layoutGrow"].num() > 0.0 : n["layoutAlign"].str() == "STRETCH") return "fill";
        }
        const std::string own = n["layoutMode"].str("NONE");
        if (own == "HORIZONTAL" || own == "VERTICAL") {
            const bool primary = (own == "HORIZONTAL") == across;
            if (n[primary ? "primaryAxisSizingMode" : "counterAxisSizingMode"].str("AUTO") == "AUTO") return "hug";
        }
        return num(length);
    }

    void layout(const Json& n, SourceNode& out) const {
        const std::string mode = n["layoutMode"].str("NONE");
        if (mode == "GRID") note("a grid: its cells stay where they are");
        if (mode != "HORIZONTAL" && mode != "VERTICAL") return;
        const bool row = mode == "HORIZONTAL", wrap = n["layoutWrap"].str() == "WRAP";
        line(out, std::string("layout ") + (row ? "row" : "column") + (wrap ? " wrap" : ""));
        const f64 gap = n["itemSpacing"].num(), lines = wrap ? n["counterAxisSpacing"].num(gap) : gap;
        if (gap != 0.0 || lines != 0.0) line(out, gap == lines ? "gap " + num(gap) : "gap " + num(row ? lines : gap) + " " + num(row ? gap : lines));
        const f64 pad[4] = {n["paddingTop"].num(), n["paddingRight"].num(), n["paddingBottom"].num(), n["paddingLeft"].num()};
        if (pad[0] == pad[1] && pad[1] == pad[2] && pad[2] == pad[3]) {
            if (pad[0] != 0.0) line(out, "padding " + num(pad[0]));
        } else line(out, "padding " + num(pad[0]) + " " + num(pad[1]) + " " + num(pad[2]) + " " + num(pad[3]));
        const std::string along = n["primaryAxisAlignItems"].str("MIN"), across = n["counterAxisAlignItems"].str("MIN");
        if (along == "CENTER") line(out, "justify center");
        else if (along == "MAX") line(out, "justify end");
        else if (along == "SPACE_BETWEEN") line(out, "justify space-between");
        if (across == "CENTER" || across == "BASELINE") line(out, "align center");
        else if (across == "MAX") line(out, "align end");
        if (across == "BASELINE") note("aligned by baseline: aligned by the middle here");
    }

    // lineOnly: its shape is the line itself, filled with the line's paint
    void look(const Json& n, SourceNode& out, bool text, bool lineOnly) const {
        if (const Json* p = topPaint(n[lineOnly ? "strokes" : "fills"]))
            if (const std::string fill = paint(*p); !fill.empty()) {
                const bool plain = fill[0] == '#';
                line(out, (!text ? "fill " : plain ? "color " : "textFill ") + fill);
            }
        if (const Json* p = lineOnly ? nullptr : topPaint(n["strokes"]); p && n["strokeWeight"].num() > 0.0) {
            std::string color = paint(*p);
            if (color.empty() || color[0] != '#') {
                note("a gradient on a line: one color");
                const std::vector<Json>& stops = (*p)["gradientStops"].array;
                color = stops.empty() ? "#808080" : hex(colorOf(stops[0]["color"]), static_cast<f32>((*p)["opacity"].num(1.0)));
            }
            if (text) line(out, "outline " + num(n["strokeWeight"].num()) + " " + color);
            else {
                line(out, "stroke " + num(n["strokeWeight"].num()) + " " + color);
                const std::string side = n["strokeAlign"].str("INSIDE");
                if (side == "CENTER") line(out, "strokeAlign center");
                else if (side == "OUTSIDE") line(out, "strokeAlign outside");
                if (const std::vector<Json>& dash = n["strokeDashes"].array; !dash.empty() && dash[dash.size() > 1 ? 1 : 0].num() >= 0.005) line(out, "dash " + num(dash[0].num()) + " " + num(dash[dash.size() > 1 ? 1 : 0].num()));
            }
        }
        if (const std::vector<Json>& r = n["rectangleCornerRadii"].array; r.size() == 4)
            line(out, "radius " + num(r[0].num()) + " " + num(r[1].num()) + " " + num(r[2].num()) + " " + num(r[3].num()));
        else if (n["cornerRadius"].num() > 0.0) line(out, "radius " + num(n["cornerRadius"].num()));
        for (const Json& e : n["effects"].array) {
            if (hidden(e)) continue;
            const std::string type = e["type"].str();
            const std::string shadow = num(e["offset"]["x"].num()) + " " + num(e["offset"]["y"].num()) + " " + num(e["radius"].num()) + " " + num(e["spread"].num()) + " " + hex(colorOf(e["color"]), 1.0f);
            if (type == "DROP_SHADOW") line(out, "shadow " + shadow);
            else if (type == "INNER_SHADOW" && !text) line(out, "innerShadow " + shadow);
            else if (type == "BACKGROUND_BLUR" && !text) line(out, "backdropBlur " + num(e["radius"].num()));
            else if (type == "LAYER_BLUR") line(out, "blur " + num(e["radius"].num()));
        }
        if (const f64 o = n["opacity"].num(1.0); o < 1.0) line(out, "opacity " + fraction(o));
        const std::string blend = n["blendMode"].str("PASS_THROUGH");
        if (blend == "MULTIPLY") line(out, "blend multiply");
        else if (blend == "SCREEN") line(out, "blend screen");
        else if (blend == "LINEAR_DODGE") line(out, "blend add");
        else if (blend != "PASS_THROUGH" && blend != "NORMAL") note("the blend mode " + blend);
    }

    // SVG path data of the layer's outline, in its own box
    bool outline(const Json& n, const Rect& box, SourceNode& out) const {
        std::string data;
        for (const Json& g : n["fillGeometry"].array) data += (data.empty() ? "" : " ") + g["path"].str();
        VectorPath path;
        if (data.empty() || !parsePathData(data, path)) return false;
        line(out, "shape path " + num(std::max(box.w, 0.01)) + " " + num(std::max(box.h, 0.01)) + " " + writePathData(path, std::max(box.w, box.h) < 40.0 ? 3 : 2));
        return true;
    }

    void letters(const Json& n, SourceNode& out) const {
        const Json& style = n["style"];
        std::string content;
        for (const char c : n["characters"].str()) {
            if (c == '\n') content += "\\n";
            else if (c != '\r') content += c;
        }
        line(out, "content " + content);
        static constexpr const char* kWeights[] = {"Thin", "ExtraLight", "Light", "Regular", "Medium", "SemiBold", "Bold", "ExtraBold", "Black"};
        std::string font = style["fontPostScriptName"].str();
        if (font.empty() && !style["fontFamily"].str().empty()) {
            for (const char c : style["fontFamily"].str())
                if (c != ' ') font += c;
            font += std::string("-") + kWeights[static_cast<size_t>(std::clamp(static_cast<int>(style["fontWeight"].num(400.0) / 100.0 + 0.5) - 1, 0, 8))];
        }
        if (!font.empty() && font.find(' ') == std::string::npos) line(out, "font " + font);
        const f64 size = std::max(style["fontSize"].num(24.0), 1.0);
        line(out, "fontSize " + num(size));
        if (const f64 height = style["lineHeightPx"].num(); height > 0.0) line(out, "lineHeight " + num(height / size));
        if (const f64 spacing = style["letterSpacing"].num(); std::fabs(spacing) > 0.004) line(out, "letterSpacing " + num(spacing));
        const std::string across = style["textAlignHorizontal"].str("LEFT"), down = style["textAlignVertical"].str("TOP");
        if (across == "CENTER") line(out, "textAlign center");
        else if (across == "RIGHT") line(out, "textAlign right");
        else if (across == "JUSTIFIED") line(out, "textAlign justify");
        if (down == "CENTER") line(out, "verticalAlign center");
        else if (down == "BOTTOM") line(out, "verticalAlign bottom");
        if (style["textCase"].str() == "UPPER") line(out, "transform upper");
        else if (style["textCase"].str() == "LOWER") line(out, "transform lower");
        if (style["textDecoration"].str() == "UNDERLINE") line(out, "underline");
        else if (style["textDecoration"].str() == "STRIKETHROUGH") line(out, "strike");
        if (style["textTruncation"].str() == "ENDING" || style["textAutoResize"].str() == "TRUNCATE") line(out, "overflow ellipsis");
        if (const f64 most = style["maxLines"].num(); most > 0.0) line(out, "maxLines " + num(most));
        if (!n["characterStyleOverrides"].array.empty()) note("a text in several styles: one style");
    }

    // outer: the box of the parent before it was turned; outerTurn: the turns around it, degrees
    SourceNode read(const Json& n, const Json* parent, const Rect& outer, f64 outerTurn) {
        const std::string type = n["type"].str();
        const bool text = type == "TEXT";
        SourceNode out;
        out.kind = text ? "text" : "frame";
        out.name = names(n["name"].str(), text ? "text" : "frame");
        // The box before it was turned: the bounds are around the turned one
        const Rect bounds = rectOf(n["absoluteBoundingBox"]);
        Rect box = bounds;
        f64 turned = 0.0;
        if (const std::vector<Json>& t = n["relativeTransform"].array; t.size() == 2 && t[0].array.size() == 3 && t[1].array.size() == 3) turned = std::atan2(t[1].array[0].num(), t[0].array[0].num()) * 57.29577951308232;
        if ((std::fabs(turned) > 0.05 || outerTurn != 0.0) && n["size"]["x"].num() > 0.0) {
            box.w = n["size"]["x"].num(), box.h = n["size"]["y"].num();
            box.x = bounds.x + (bounds.w - box.w) * 0.5, box.y = bounds.y + (bounds.h - box.h) * 0.5;
        } else turned = 0.0;

        // Only a line, as icons are: Figma gives its outline as strokeGeometry, which reaches past the box
        VectorPath lineShape;
        if (type == "VECTOR" && n["fillGeometry"].array.empty()) {
            std::string data;
            for (const Json& g : n["strokeGeometry"].array) data += (data.empty() ? "" : " ") + g["path"].str();
            if (data.empty() || !parsePathData(data, lineShape)) lineShape.subs.clear();
        }
        if (!lineShape.subs.empty()) {
            f32 b[4];
            tightBounds(lineShape, b);
            for (VectorPath::Sub& s : lineShape.subs)
                for (size_t i = 0; i + 1 < s.points.size(); i += 2) s.points[i] -= b[0], s.points[i + 1] -= b[1];
            const f64 all = (outerTurn + turned) / 57.29577951308232, co = std::cos(all), si = std::sin(all);
            const f64 ox = (static_cast<f64>(b[0]) + b[2] - box.w) * 0.5, oy = (static_cast<f64>(b[1]) + b[3] - box.h) * 0.5; // between the middles
            const f64 midX = box.x + box.w * 0.5 + ox * co - oy * si, midY = box.y + box.h * 0.5 + ox * si + oy * co;
            box.w = std::max(static_cast<f64>(b[2]) - b[0], 0.01), box.h = std::max(static_cast<f64>(b[3]) - b[1], 0.01);
            box.x = midX - box.w * 0.5, box.y = midY - box.h * 0.5;
        }

        const std::string around = parent ? (*parent)["layoutMode"].str("NONE") : "NONE";
        const bool placed = (around == "HORIZONTAL" || around == "VERTICAL") && n["layoutPositioning"].str() != "ABSOLUTE";
        if (parent && !placed) {
            if (around == "HORIZONTAL" || around == "VERTICAL") line(out, "absolute");
            const f64 back = -outerTurn / 57.29577951308232, co = std::cos(back), si = std::sin(back);
            const f64 dx = box.x + box.w * 0.5 - outer.x - outer.w * 0.5, dy = box.y + box.h * 0.5 - outer.y - outer.h * 0.5;
            line(out, "pos " + num(outer.w * 0.5 + dx * co - dy * si - box.w * 0.5) + " " + num(outer.h * 0.5 + dx * si + dy * co - box.h * 0.5));
        }
        if (type == "LINE") box.h = std::max(n["strokeWeight"].num(1.0), 0.5);
        const std::string resize = text ? n["style"]["textAutoResize"].str("NONE") : std::string();
        const std::string w = resize == "WIDTH_AND_HEIGHT" ? "hug" : sizeWord(n, true, parent, box.w), h = resize == "WIDTH_AND_HEIGHT" || resize == "HEIGHT" ? "hug" : sizeWord(n, false, parent, box.h);
        line(out, "size " + w + " " + h);
        if (parent && !placed) {
            const std::string across = n["constraints"]["horizontal"].str("LEFT"), down = n["constraints"]["vertical"].str("TOP");
            const auto word = [](const std::string& c, const char* start, const char* end, const char* both) {
                return std::string(c == "RIGHT" || c == "BOTTOM" ? end : c == "LEFT_RIGHT" || c == "TOP_BOTTOM" ? both : c == "CENTER" ? "center" : c == "SCALE" ? "scale" : start);
            };
            const std::string a = word(across, "left", "right", "leftright"), d = word(down, "top", "bottom", "topbottom");
            if (a != "left" || d != "top") line(out, "constraints " + a + " " + d);
        }
        if (turned != 0.0) line(out, "turn " + num(turned));
        if (text) letters(n, out);
        if (type == "LINE") {
            if (const Json* p = topPaint(n["strokes"]))
                if (const std::string color = paint(*p); !color.empty()) line(out, "fill " + color);
            return out;
        }
        if (type == "ELLIPSE") {
            const Json& arc = n["arcData"];
            const f64 from = arc["startingAngle"].num(), to = arc["endingAngle"].num(6.283185307179586), hole = arc["innerRadius"].num();
            if (hole > 0.001 || std::fabs(to - from) < 6.28) line(out, "shape ring " + fraction(1.0 - hole) + " " + num(from * 57.29577951308232 + 90.0) + " " + num((to - from) * 57.29577951308232));
            else line(out, "shape ellipse");
        } else if (type == "VECTOR" || type == "STAR" || type == "REGULAR_POLYGON" || type == "BOOLEAN_OPERATION") {
            if (!lineShape.subs.empty()) line(out, "shape path " + num(box.w) + " " + num(box.h) + " " + writePathData(lineShape, std::max(box.w, box.h) < 40.0 ? 3 : 2));
            else if (!outline(n, box, out)) {
                if (type == "REGULAR_POLYGON") line(out, "shape polygon 3");
                else if (type == "STAR") line(out, "shape star 5 0.38");
                else note("shapes without their outline: save the file with geometry=paths");
            }
        }
        look(n, out, text, !lineShape.subs.empty());
        if (n["clipsContent"].flag() && !n["children"].array.empty()) line(out, n["cornerRadius"].num() > 0.0 ? "clip round" : "clip");
        if (type == "BOOLEAN_OPERATION" || text) return out; // its parts are in the outline
        layout(n, out);
        for (const Json& c : n["children"].array) {
            if (hidden(c)) continue;
            if (c["isMask"].flag()) note("a mask layer: left out");
            else if (c["type"].str() != "SLICE") child(out, read(c, &n, box, outerTurn + turned));
        }
        return out;
    }

    void collect(const Json& n, std::vector<ImportedNode>& out) {
        const std::string type = n["type"].str();
        if (type == "DOCUMENT" || type == "CANVAS" || type == "SECTION") {
            for (const Json& c : n["children"].array)
                if (!hidden(c)) collect(c, out);
            return;
        }
        if (type.empty() || type == "TEXT" || type == "SLICE") return;
        names.used.clear(); // each becomes a file of its own
        ImportedNode made;
        const Rect box = rectOf(n["absoluteBoundingBox"]);
        made.width = static_cast<f32>(box.w), made.height = static_cast<f32>(box.h);
        made.node = read(n, nullptr, box, 0.0);
        out.push_back(std::move(made));
    }
};

} // namespace

bool importFigma(std::string_view json, std::vector<ImportedNode>& out, std::vector<std::string>* notes) {
    out.clear();
    Json root;
    if (!Json::parse(json, root)) {
        if (notes) notes->push_back("not a JSON file, or its layers are nested too deeply (more than about 14)");
        return false;
    }
    FigmaReader reader{{}, {notes}};
    if (root["nodes"].type == Json::Type::Object) { // GET /v1/files/<key>/nodes
        for (const auto& [id, n] : root["nodes"].object) reader.collect(n["document"], out);
    } else reader.collect(root["document"].type == Json::Type::Object ? root["document"] : root, out);
    return !out.empty();
}

std::string screenText(const ImportedNode& frame, const std::string& name) {
    Source source;
    SourceNode board = frame.node;
    board.kind = "board";
    board.name = name;
    board.args = std::to_string(std::max(1l, std::lround(frame.width))) + " " + std::to_string(std::max(1l, std::lround(frame.height)));
    std::erase_if(board.items, [](const SourceItem& i) { return i.child < 0 && (i.line.rfind("size ", 0) == 0 || i.line.rfind("pos ", 0) == 0); });
    source.root.items.push_back({uiFormatLine()});
    child(source.root, std::move(board));
    return writeSource(source);
}

} // namespace mkui
