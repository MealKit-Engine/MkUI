#pragma once

#include "mkui/Types.h"

#include <vector>

// Lining boxes up: align, distribute, and the guides an editor snaps to while a box is dragged (what the Designer uses).
// Every box is in the same units with the same origin.
namespace mkui {

struct Box {
    f32 x = 0, y = 0, w = 0, h = 0;
};
Box boundsOf(const std::vector<Box>& boxes); // the box around all of them

enum class AlignTo : u8 { Left, CenterX, Right, Top, CenterY, Bottom };
// Moves every box to that edge or center of within (boundsOf(boxes) to line them up with each other)
void alignBoxes(std::vector<Box>& boxes, AlignTo to, const Box& within);
// The same gap between neighbours; the first and the last stay. Nothing with fewer than three
void distributeBoxes(std::vector<Box>& boxes, bool vertical);

// A guide: a vertical line at x = at from y = from to y = to, or a horizontal one with the axes swapped
struct SnapLine {
    bool vertical = true;
    f32 at = 0, from = 0, to = 0;
};
// One of the equal gaps, from one box's edge to the next one's: along x at y = at, or (vertical) along y at x = at
struct SnapGap {
    bool vertical = false;
    f32 from = 0, to = 0, at = 0;
};
struct Snap {
    f32 dx = 0, dy = 0; // what to add to the box
    std::vector<SnapLine> lines;
    std::vector<SnapGap> gaps;
};
// The nearest place within reach where an edge meets another box's (or the parent's) edge, a center its center, or the gaps
// to the neighbours are equal. Each axis on its own
Snap snapMove(const Box& box, const std::vector<Box>& others, const Box& parent, f32 reach);
// The same for the edges being dragged (1 left, 2 right, 4 top, 8 bottom, added up): dx and dy belong to those edges
Snap snapResize(const Box& box, u32 edges, const std::vector<Box>& others, const Box& parent, f32 reach);

// Guide lines someone put down (vertical ones at x = down[i], horizontal ones at y = across[i]): within reach they win over what snap found on
// that axis. box: as dragged, without snap. edges: as in snapResize, 0 when the box moves as a whole
void snapToGuides(Snap& snap, const Box& box, u32 edges, const std::vector<f32>& down, const std::vector<f32>& across, f32 reach);

} // namespace mkui
