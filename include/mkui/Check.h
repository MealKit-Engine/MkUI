#pragma once

#include "mkui/Raster.h"
#include "mkui/Types.h"
#include "mkui/Ui.h"

#include <string>
#include <vector>

// Checks on a laid out screen: can its texts be read, and what differs from an earlier picture of it (MkUI --layout-check,
// --text-check and --image-check, and the Designer's Checks panel).
namespace mkui {

f32 contrastRatio(u32 a, u32 b); // WCAG 2: 1 (the same) to 21 (black and white); rgba(), alpha ignored

struct TextRules {
    f32 minSize = 18.0f;      // px on the checked screen
    f32 contrast = 4.5f;      // WCAG AA
    f32 largeSize = 24.0f;    // from this size on
    f32 largeContrast = 3.0f; // this is enough
};

struct TextFinding {
    u32 box = 0;    // index in System::boxes
    f32 size = 0;   // px
    bool cut = false;       // maxLines, an ellipsis, or larger than its box
    bool offScreen = false; // runs over the edge of the screen
    bool small = false;     // under TextRules::minSize
    // Contrast with what is drawn under the text. Where the screen is see-through the game shows there and the contrast depends on
    // it: contrast is for the worst game picture, best for the best one. 0: not measured
    f32 contrast = 0, best = 0, needed = 0;
    u32 color = 0, behind = 0; // of the letter that reads worst, with the game picture that suits it best
    bool low = false;       // too little contrast whatever the game shows
    bool overGame = false;  // enough only with some game pictures: a panel or an outline would settle it
    bool disabled = false;  // of a disabled widget: contrast isn't asked of it
    bool bad() const { return cut || offScreen || small || low; }
};

// Every text node that is drawn, in the order of boxes. quads and quadBoxes: from System::render and System::quadBoxes for this one screen.
// atlases and picture: also measures contrast, and leaves the drawn screen in picture (transparent where the game shows)
std::vector<TextFinding> checkTexts(const std::vector<NodeBox>& boxes, const std::vector<Quad>& quads, const std::vector<u32>& quadBoxes,
                                    const ScreenInfo& info, const Viewport& viewport, const TextRules& rules,
                                    const AtlasPixels* atlases = nullptr, Canvas* picture = nullptr);

struct PictureRegion {
    u32 x = 0, y = 0, w = 0, h = 0;
};
struct PictureDiff {
    bool size = false;      // not the same width and height: nothing else was compared
    u32 pixels = 0;         // that differ
    std::vector<PictureRegion> regions; // around them, largest first
    bool same() const { return !size && pixels == 0; }
};
// tolerance: how far a color channel may be off (0..255). A few steps, since compilers round differently
PictureDiff comparePictures(const Canvas& before, const Canvas& now, u32 tolerance = 6);
// The picture in dim gray with the changed pixels in red
Canvas differencePicture(const Canvas& before, const Canvas& now, u32 tolerance = 6);
// The smallest visible node around a region of a picture as large as the viewport (empty: only the board)
std::string nodeAround(const std::vector<NodeBox>& boxes, const ScreenInfo& info, const PictureRegion& region);

} // namespace mkui
