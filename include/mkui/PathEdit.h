#pragma once

#include "mkui/Vector.h"

// Changing a path by its points (the Designer's pen). A point ("anchor") has up to two handles: the control points of the curves that come
// in and go out. In a closed part whose last point lies on its first one the two are one.
namespace mkui {

size_t anchorCount(const VectorPath::Sub& sub);
void anchorAt(const VectorPath::Sub& sub, size_t anchor, f32 out[2]);
enum class PathHandle : u8 { In, Out };
bool handleAt(const VectorPath::Sub& sub, size_t anchor, PathHandle side, f32 out[2]); // false: no curve on that side
// Moves the point with its handles
void moveAnchor(VectorPath::Sub& sub, size_t anchor, f32 x, f32 y);
// Moves a handle; paired: the other one turns with it and keeps its length, so the curve stays smooth
void moveHandle(VectorPath::Sub& sub, size_t anchor, PathHandle side, f32 x, f32 y, bool paired);
bool isSmooth(const VectorPath::Sub& sub, size_t anchor); // its handles lie on one line through it, and are out
void makeSmooth(VectorPath::Sub& sub, size_t anchor);     // handles along the line between its neighbors
void makeCorner(VectorPath::Sub& sub, size_t anchor);     // straight pieces on both sides
void addAnchor(VectorPath::Sub& sub, f32 x, f32 y);       // at the end, by a line
void removeAnchor(VectorPath& path, size_t sub, size_t anchor); // a part with fewer than two points goes
struct PathPlace {
    size_t sub = 0, piece = 0; // a piece past the last one: the straight way back of a closed part
    f32 t = 0, distance = 1e9f;
};
bool nearestPlace(const VectorPath& path, f32 x, f32 y, PathPlace& out);
size_t splitPiece(VectorPath::Sub& sub, size_t piece, f32 t); // a new point there, the look stays. Gives the point's number

} // namespace mkui
