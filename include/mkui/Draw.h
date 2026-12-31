#pragma once

#include "mkui/Types.h"
#include "mkui/Ui.h"

#include <cstddef>
#include <vector>

// Drawing what System::render() returns. Two ways (docs: README "Drawing"):
//   1. The quads as they are: one instanced draw of 6 vertices per Quad with shaders/mkui_quad.hlsl (per-pixel rounded corners,
//      borders, gradients, blurred shadows, SDF text). What MealKit does.
//   2. tessellate() into a plain triangle list for any 2D renderer: draw each DrawCommand with its texture and scissor rect,
//      blend SrcAlpha / OneMinusSrcAlpha (straight alpha). Edges are feathered over one pixel.
//      DrawTexture::Glyphs is the SDF glyph atlas (R8): alpha = smoothstep around 0.5, or an alpha test at 0.5, times the vertex color.
//      Approximations: shadows fall off in a few straight pieces, radial gradients are interpolated across a fan, an image is made darker
//      but not brighter (color1 white; Raster.h can draw those), backdrop blur isn't applied and a layer (kQuadLayer) is drawn as if it wasn't one.
namespace mkui {

enum class DrawTexture : u8 {
    None,   // vertex color only
    Glyphs, // glyph SDF atlas (AtlasKind::Glyphs, 1 byte per pixel, 0.5 = edge)
    Images, // image atlas (AtlasKind::Images, RGBA8), multiplied by the vertex color
};

struct DrawVertex {
    f32 x, y;  // back buffer pixels
    f32 u, v;  // atlas coordinates (0 when the command has no texture)
    u32 color; // RGBA8 like rgba(), straight alpha
};
static_assert(sizeof(DrawVertex) == 20, "DrawVertex is 20 bytes");

struct DrawCommand {
    DrawTexture texture = DrawTexture::None;
    u32 firstIndex = 0, indexCount = 0;
    BlendMode blend = BlendMode::Normal; // Ui.h, kQuadBlendShift: the factors are for premultiplied colors (or draw it like the others)
    bool invert = false;                 // blend is Invert
    f32 clip[4] = {}; // scissor x0, y0, x1, y1 in pixels (may be far outside the screen: clamp it)
    u32 page = 0;     // of the texture's atlas (0 unless Host::atlasPages gives more); the vertices' u is without it
};

struct DrawList {
    std::vector<DrawVertex> vertices;
    std::vector<u32> indices; // triangles, counter-clockwise or clockwise (draw without culling)
    std::vector<DrawCommand> commands;
    void clear() { vertices.clear(), indices.clear(), commands.clear(); } // keeps capacity: a steady frame allocates nothing
};

// Replaces out with the triangles of the quads (in order; consecutive quads with the same texture, blend and clip share a command).
// Rounded and sweep masks cut the triangles (a hard edge); a picture mask only cuts to its box
void tessellate(const Quad* quads, size_t count, DrawList& out);
inline void tessellate(const std::vector<Quad>& quads, DrawList& out) { tessellate(quads.data(), quads.size(), out); }

// How many draw calls the SDF way takes for a list, as MkRender draws it: one for every run of quads with the same blend, and for each blur on a
// display of that size (0: none is cut off) those of its passes
u32 drawCalls(const std::vector<Quad>& quads, f32 width = 0.0f, f32 height = 0.0f);

// Panels in the world (System::drawPanel). x to w are clip space: give them to the vertex shader as they are, with the depth test the panel
// asks for. No command has a clip rect: the triangles are cut to it
struct PanelVertex {
    f32 x, y, z, w;
    f32 u, v;
    u32 color;
};
struct PanelList {
    std::vector<PanelVertex> vertices;
    std::vector<u32> indices;
    std::vector<DrawCommand> commands;
    DrawList flat; // the same triangles in panel pixels: scratch
};
// grid > 0: no triangle is wider or taller than that many panel pixels, for a renderer that can't correct textures for perspective
void tessellatePanel(const PanelDraw& panel, PanelList& out, f32 grid = 0.0f);
// A point of the panel (panel pixels) in clip space, the bend included
void panelPoint(const PanelDraw& panel, f32 x, f32 y, f32 clip[4]);
// How many columns of 6 vertices shaders/mkui_quad.hlsl's VSPanel needs for each quad of it
u32 panelColumns(const PanelDraw& panel);

// What a host implements to draw. Override drawQuads to use the SDF shader, or only drawList to get triangles
class DrawBackend {
public:
    virtual ~DrawBackend() = default;
    virtual void drawQuads(const std::vector<Quad>& quads) {
        tessellate(quads, list_);
        drawList(list_);
    }
    virtual void drawList(const DrawList&) {}

private:
    DrawList list_;
};

// Lays out the frame and hands it to the backend (same as backend.drawQuads(ui.render()))
inline void draw(System& ui, DrawBackend& backend) { backend.drawQuads(ui.render()); }

} // namespace mkui
