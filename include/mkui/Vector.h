#pragma once

#include "mkui/Types.h"

#include <string>
#include <string_view>
#include <vector>

// Vector shapes: SVG path data, the drawing part of SVG files, and a CPU rasterizer that turns them into atlas pictures at the size
// they are drawn (Atlas::picture, "shape" lines). No text, filters, clip paths or scripts of SVG.
namespace mkui {

// Lines and curves. Every piece is a cubic curve: a line has its control points on it
struct VectorPath {
    struct Sub {
        std::vector<f32> points; // x y of the start, then per piece 6 numbers: control 1, control 2, end
        bool closed = false;
    };
    std::vector<Sub> subs;

    void moveTo(f32 x, f32 y);
    void lineTo(f32 x, f32 y);
    void curveTo(f32 x1, f32 y1, f32 x2, f32 y2, f32 x, f32 y);
    void close();
    void bounds(f32 out[4]) const; // x0 y0 x1 y1, of the control points
};

// SVG path data ("M0 0 L10 0 A5 5 0 0 1 20 10 Z"). false: broken; what came before the mistake is in out
bool parsePathData(std::string_view data, VectorPath& out);
// The same path as text, coordinates rounded to so many places: "M0 0H10C12 0 14 2 14 4Z"
std::string writePathData(const VectorPath& path, int places = 2);
void tightBounds(const VectorPath& path, f32 out[4]); // of the curves, not of their control points

// Shapes in a w x h box
void addRect(VectorPath& out, f32 x, f32 y, f32 w, f32 h, const f32 radii[4]); // radii: top left, top right, bottom right, bottom left
void addEllipse(VectorPath& out, f32 cx, f32 cy, f32 rx, f32 ry);
void addPolygon(VectorPath& out, f32 w, f32 h, u32 corners, f32 rounding);                // one corner at the top; rounding 0..1
void addStar(VectorPath& out, f32 w, f32 h, u32 points, f32 inner, f32 rounding);          // inner: the inner radius over the outer one
void addRing(VectorPath& out, f32 w, f32 h, f32 thickness, f32 fromDegrees, f32 sweepDegrees); // thickness: 0..1 of the radius; clockwise from the top

struct VectorStop {
    f32 at = 0;
    u32 color = 0; // rgba()
};

enum class VectorPaintKind : u8 { None, Solid, Linear, Radial, Conic };
struct VectorPaint {
    VectorPaintKind kind = VectorPaintKind::None;
    u32 color = 0xFF000000u;       // Solid
    std::vector<VectorStop> stops; // by position
    f32 p[4] = {0, 0, 1, 0};       // Linear: start xy, end xy. Radial: center xy, radius xy. Conic: center xy, start (degrees clockwise from the top)
    f32 matrix[6] = {1, 0, 0, 1, 0, 0}; // gradient -> shape (a b c d e f as in SVG)
    bool ofBox = true;             // p is in fractions of the shape's bounds
};
u32 stopColor(const std::vector<VectorStop>& stops, f32 at);

enum class LineCap : u8 { Butt, Round, Square };
enum class LineJoin : u8 { Miter, Round, Bevel };
struct VectorStroke {
    f32 width = 1.0f;
    LineCap cap = LineCap::Butt;
    LineJoin join = LineJoin::Miter;
    f32 miterLimit = 4.0f;
    std::vector<f32> dash; // drawn, left out, ...
    f32 dashOffset = 0.0f;
};

struct VectorShape {
    VectorPath path;
    VectorPaint fill, strokePaint;
    VectorStroke stroke; // drawn when strokePaint is there
    f32 fillOpacity = 1.0f, strokeOpacity = 1.0f;
    bool evenOdd = false;
    f32 matrix[6] = {1, 0, 0, 1, 0, 0};
};

struct VectorImage {
    f32 width = 0, height = 0;         // its own size
    f32 view[4] = {0, 0, 0, 0};        // viewBox: x y w h
    std::vector<VectorShape> shapes;   // back to front
};

// false: not an SVG file, or nothing in it that can be drawn. notes: what it uses that isn't drawn ("text", "filter")
bool parseSvg(std::string_view text, VectorImage& out, std::vector<std::string>* notes = nullptr);

// How much of each pixel a shape covers, 0..1, w * h values. matrix: shape -> pixels
void coverage(const VectorPath& path, bool evenOdd, const f32 matrix[6], u32 w, u32 h, std::vector<f32>& out);
void strokeCoverage(const VectorPath& path, const VectorStroke& stroke, const f32 matrix[6], u32 w, u32 h, std::vector<f32>& out);
void blurCoverage(std::vector<f32>& values, u32 w, u32 h, f32 radius); // three box blurs, close to a Gaussian of radius / 2

// RGBA8 with straight alpha, w * h pixels, the view stretched over it
void drawVector(const VectorImage& image, u32 w, u32 h, std::vector<u8>& rgba);
// A gradient over a w x h picture (box coordinates 0..1)
void drawPaint(const VectorPaint& paint, u32 w, u32 h, std::vector<u8>& rgba);

} // namespace mkui
