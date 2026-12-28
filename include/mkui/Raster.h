#pragma once

#include "mkui/Types.h"
#include "mkui/Ui.h"

#include <vector>

// Draws System::render()'s quads into memory, without a GPU: the math of shaders/mkui_quad.hlsl on the CPU, so the picture is the
// same on every PC. For tools (thumbnails, checks, comparing screens with approved pictures), not for games: a full HD screen
// takes some ten milliseconds.
namespace mkui {

// RGBA8, premultiplied alpha
struct Canvas {
    u32 width = 0, height = 0;
    std::vector<u8> pixels;
    void clear(u32 w, u32 h, u32 color = 0); // rgba(), straight alpha; 0 = transparent
    const u8* at(u32 x, u32 y) const { return &pixels[(static_cast<size_t>(y) * width + x) * 4]; }
};

// The two atlases as Host::uploadAtlas filled them: kAtlasSize² bytes a page, and kAtlasSize² × 4, the pages one after another
struct AtlasPixels {
    const u8* glyphs = nullptr;
    const u8* images = nullptr;
    u32 glyphPages = 1, imagePages = 1; // what is on a page after them isn't drawn
};

// quads: the whole list the quad is from, for its masks (nullptr: drawn without). Layers (kQuadLayer) need drawQuads
void drawQuad(const Quad& quad, const AtlasPixels& atlases, Canvas& canvas, const std::vector<Quad>* quads = nullptr);
void drawQuads(const std::vector<Quad>& quads, const AtlasPixels& atlases, Canvas& canvas);
Quad scaledQuad(Quad quad, f32 factor); // for a thumbnail: laid out for the real screen, drawn small
void blur(Canvas& canvas, f32 radius); // as "blur" and "backdropBlur" do; what would be beyond the canvas doesn't count
void flatten(Canvas& canvas, u32 behind); // puts an opaque color behind what is drawn

// What is drawn so far under a glyph's strokes, as premultiplied 0..1 RGBA. Gives how many pixels the strokes cover (0: none on the canvas)
f32 behindGlyph(const Quad& glyph, const AtlasPixels& atlases, const Canvas& canvas, f32 out[4], const std::vector<Quad>* quads = nullptr);

} // namespace mkui
