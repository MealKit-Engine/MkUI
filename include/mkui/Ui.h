#pragma once

#include "mkui/Access.h"
#include "mkui/Host.h"
#include "mkui/Locale.h"
#include "mkui/Types.h"

#include <string>
#include <vector>

// Game screen UI runtime: screens (.ui, mkui/Document.h) laid out in retained mode, bound one way to view models, output as a list of
// 2D quads per frame. The host gives files/strings/images (Host), reads view model fields (Binder) and draws the quads.
//   Coordinates are logical units of the board (reference 1920×1080), scale = min(width/board width, height/board height) × UI scale.
//   Rereads when files (.ui, theme, fonts, images) change. Controls are the mouse plus ui.up/down/left/right/confirm/back (keyboard/gamepad).
//   Input widgets (toggles/sliders/selects/text inputs) write values to their own view model fields and fire actions.
// A steady frame allocates nothing (bound text is built into buffers that keep their capacity).
namespace mkui {

using ScreenId = u32;
inline constexpr ScreenId kNoScreen = 0;

struct Action {
    std::string name;   // button action in the .ui (input widgets: the given action or "changed")
    ScreenId screen = kNoScreen;
    std::string node;   // name of the node that fired it
    std::string field;  // input widgets: the changed view model field
    i32 listIndex = -1; // inside a list, which item it is
    bool dragging = false; // dragging a slider with the mouse (fires once more with dragging=false on release)
    // A "drop" node's action: what was dropped on it (node, listIndex and screen are the drop node's)
    std::string dragNode;
    i32 dragIndex = -1;
    ScreenId dragScreen = kNoScreen;
    f32 value = 0.0f; // "gesture pinch": how the fingers' distance changed (1 = not)
    i32 player = 0;   // whose input fired it (System::update with several players)
};

enum class State : u8; // mkui/Document.h
enum class SoundOn : u8;

// A "sound" line of a node or the theme whose moment came: the game plays this event of its sounds (without a place in the world)
struct SoundCue {
    std::string event;
    SoundOn on{};
    ScreenId screen = kNoScreen;
    std::string node;
    i32 player = 0; // whose input it was
};

// A key that edits text, in the order pressed
struct TextKey {
    enum class Kind : u8 { Left, Right, Up, Down, Home, End, Backspace, Delete, SelectAll, Copy, Cut, Paste, Undo, Redo };
    Kind kind = Kind::Left;
    bool select = false; // Shift: moves the caret and keeps the other end of the selection
    bool word = false;   // Ctrl (macOS: Option): a word at a time; Home and End: the whole text
};

struct FrameInput {
    bool mouse = false; // mouse values below are valid (the game may have taken the mouse)
    f32 mouseX = 0, mouseY = 0; // pixels
    bool mouseDown = false, mousePressed = false, mouseMoved = false;
    f32 wheel = 0.0f; // notches (+ = up)
    bool touch = false; // the mouse is a finger: dragging inside a scroll area scrolls it (a press that turns into a drag doesn't click)
    bool typing = false; // keyboard text below is valid (text inputs)
    const std::string* text = nullptr; // UTF-8 typed this frame
    u32 backspaces = 0;
    bool enter = false, escape = false;
    bool navigation = false; // ui.* actions below are valid (keyboard/gamepad)
    bool up = false, down = false, left = false, right = false, confirm = false, back = false;
    bool pick = false; // picks up the focused "drag" node when confirm already does something else on it (it is a button)
    bool holdUp = false, holdDown = false, holdLeft = false, holdRight = false; // still held: the focus goes on after a moment
    // Text inputs, with typing
    const TextKey* textKeys = nullptr; // besides `backspaces`; done after `text`
    u32 textKeyCount = 0;
    const std::string* composition = nullptr; // what an input method is still composing (Hangul, Kana, Pinyin): shown underlined at the caret
    u32 compositionCaret = 0xFFFFFFFFu;       // characters before the caret in it (more than it has: at its end)
    bool shift = false; // a click extends the selection, Enter starts a line in a "multiline submit" input
    i32 tab = 0;        // Tab: 1 goes to the next widget, -1 (Shift+Tab) to the one before. Also without typing
    bool altPressed = false; // right mouse button ("gesture alt")
    f32 stickX = 0.0f, stickY = 0.0f; // with navigation: a stick, -1 to 1 (right, down), for "radialPick" frames
    // A pointer in the world (a motion controller, the middle of the screen in first person) for panels drawn with drawPanel. mouseDown,
    // mousePressed and wheel are its button too. Without it the mouse points at panels where no screen is in front (setCamera)
    bool ray = false;
    f32 rayOrigin[3] = {}, rayDirection[3] = {0.0f, 0.0f, 1.0f};
    // Fingers besides the first (which is the mouse with `touch`): each presses a button of its own, drags a slider or a pad
    struct Finger {
        u32 id = 0;          // the same as long as it stays on the glass
        f32 x = 0, y = 0;    // pixels
    };
    const Finger* fingers = nullptr; // those that are down now
    u32 fingerCount = 0;
    f32 pinch = 1.0f;        // two fingers: their distance over the one of the last frame, about mouseX, mouseY
};

struct Viewport {
    f32 x = 0, y = 0, width = 1, height = 1; // pixels
    f32 safe[4] = {}; // pixels a notch, rounded corners or system bars cover at the top, right, bottom, left ("safeArea" nodes keep out)
    f32 dpi = 96.0f;  // dots an inch, and what kind of machine it is: only "at" lines look at them
    DeviceClass device = DeviceClass::Desktop;
};

// One 2D UI rectangle in back buffer pixels (112 bytes, the engine's render::UiQuad and HLSL UiQuad layout)
struct Quad {
    f32 rect[4] = {};                         // x, y, w, h (box before rotation)
    f32 clip[4] = {-1e9f, -1e9f, 1e9f, 1e9f}; // x0, y0, x1, y1 (nothing drawn outside)
    f32 radii[4] = {};                        // top left, top right, bottom right, bottom left
    f32 uv[4] = {};                           // atlas u0, v0, u1, v1 (images/text); the whole part of u is the page (atlasPage)
    f32 gradient[4] = {};                     // linear: start xy, end xy / radial: center xy, radius xy (box 0..1 coordinates)
    u32 color0 = 0;                           // sRGB RGBA8 (rgba()), straight alpha
    u32 color1 = 0;
    // shapes: border colour; glyphs: outline colour (with strokeWidth: screen px outside the edge); images with kQuadLinear:
    // the gradient's end colour (the texel is multiplied by color0 → strokeColor along `gradient`; color1 stays brightness).
    // Glyphs with kQuadLinear go from color0 to color1 along `gradient`, over their own box
    u32 strokeColor = 0;
    u32 flags = 0; // kQuadShape/Image/Glyph/Shadow | kQuadInvert | kQuadLinear/kQuadRadial | mask (kQuadMaskShift)
    f32 strokeWidth = 0.0f;
    f32 rotation = 0.0f; // radians, around the box center
    f32 softness = 0.0f; // shadow blur (pixels)
    f32 sdfScale = 0.0f; // text: screen pixels per SDF value unit
};
static_assert(sizeof(Quad) == 112, "Quad must match the HLSL layout");
// The page of its atlas an image, a glyph or a picture mask is on (Host::atlasPages). Take it from u before sampling
inline u32 atlasPage(const Quad& q) { return static_cast<u32>((q.uv[0] + q.uv[2]) * 0.5f); }
inline constexpr u32 kQuadShape = 0, kQuadImage = 1, kQuadGlyph = 2, kQuadShadow = 3;
inline constexpr u32 kQuadKinds = 0x7; // the bits of flags that say which
// "blend invert": the quad turns what is behind it to its negative instead of covering it. Same shader output, another blend:
// source factor 1 - destination color, destination factor 1 - source color (alpha as always). A renderer that doesn't know it covers
inline constexpr u32 kQuadInvert = 1u << 3;
// flags bits 16-17, the other "blend" modes, on the shader's output as it is (color times alpha). Color factors for source and destination,
// alpha as always; a renderer that doesn't know them covers:
//   add (one, one), multiply (destination color, 1 - source alpha), screen (1 - destination color, one)
inline constexpr u32 kQuadBlendShift = 16, kQuadAdd = 1u << 16, kQuadMultiply = 2u << 16, kQuadScreen = 3u << 16;
inline BlendMode quadBlend(u32 flags) {
    return flags & kQuadInvert ? BlendMode::Invert : static_cast<BlendMode>(((flags >> kQuadBlendShift) & 3u) ? ((flags >> kQuadBlendShift) & 3u) + 1u : 0u);
}
inline u32 quadBlendBits(BlendMode m) { return m == BlendMode::Normal ? 0u : m == BlendMode::Invert ? kQuadInvert : (static_cast<u32>(m) - 1u) << kQuadBlendShift; }
// "backdropBlur": what is drawn so far, blurred by softness (pixels), shows in the rounded box instead; color1's alpha says how much of it.
// The shader draws nothing for it (color0 is empty): a renderer that can read its target copies the area, blurs it and draws it here
inline constexpr u32 kQuadBackdrop = 5;
// "blur": the quads between one of this kind and its end (kQuadLayerEnd) are drawn into an empty layer of their own, which then is blurred by the
// end's softness (pixels) and drawn over what is there: in rect, clip and mask of the end, with its blend, color1's alpha says how much of it.
// rect holds all of it, blur included, and both have the same. Layers lie in each other, kMaxLayers deep at most. Only made for a host that
// says it draws them (Host::drawsLayers), and not on panels in the world
inline constexpr u32 kQuadLayer = 6, kQuadLayerEnd = 1u << 4, kMaxLayers = 3;
inline constexpr u32 kQuadLinear = 1u << 4, kQuadRadial = 2u << 4;
// flags bits 6-15: the quad is only drawn where this mask lets it, 0 = no mask, n = quads[n - 1] of the same list. A mask is an entry
// of kind kQuadMask that draws nothing itself (its clip is empty, so a renderer that doesn't know masks shows the quads whole):
//   rect, radii, rotation: a rounded box (every mask: nothing shows outside it)
//   | kMaskSweep: and a sector around the center; gradient[0] = where it starts, gradient[1] = how far it goes, in radians clockwise from the
//     top (negative: counterclockwise)
//   | kMaskPicture: and the alpha of the image atlas at uv, over the box
// Its own bits 6-15 name the mask around it. At most kMaxMaskDepth are followed
inline constexpr u32 kQuadMask = 4, kMaskSweep = 1u << 4, kMaskPicture = 2u << 4;
inline constexpr u32 kQuadMaskShift = 6, kMaxMasks = 1023, kMaxMaskDepth = 4;
inline u32 quadMask(u32 flags) { return (flags >> kQuadMaskShift) & kMaxMasks; }
// flags bits 18-31: horizontal shear as a signed 14-bit count of 1/2500 (italic text, "skew", "turn" of a stretched box): before rotation,
// a point at y pixels below the box centre moves x by -shear * y. 0 = none
inline constexpr f32 kQuadShearUnit = 2500.0f;
inline constexpr u32 kQuadShearShift = 18, kQuadShearMask = 0xFFFC0000u;
inline u32 quadShearBits(f32 shear) {
    const f32 v = shear * kQuadShearUnit;
    const i32 q = static_cast<i32>(v < -8191.0f ? -8191.0f : v > 8191.0f ? 8191.0f : v < 0.0f ? v - 0.5f : v + 0.5f);
    return static_cast<u32>(q) << kQuadShearShift;
}
inline f32 quadShear(u32 flags) { return static_cast<f32>(static_cast<i32>(flags) >> kQuadShearShift) / kQuadShearUnit; }

struct ScreenInfo {
    std::string path;
    u32 nodes = 0;         // expanded node count (including list items, budget 500)
    u32 visibleNodes = 0;
    std::vector<std::string> errors; // file errors, binding errors (missing fields), missing fonts/images
    bool exported = false;
    f32 originX = 0, originY = 0, scale = 1; // screen pixel = origin + logical × scale (last layout)
    std::string focus; // name of the focused node (empty if none)
};

struct NodeBox {
    std::string name;
    std::string id; // Penpot shape id (exported files only)
    f32 x, y, w, h; // logical units (relative to the board's top left)
    u32 depth;
    bool visible;
    bool text; // text node (layout comparison is looser by font differences)
    u32 node;  // index in the screen's Document::nodes (list rows repeat their template's index)
    bool overflow = false; // text node: the text is cut (maxLines, ellipsis) or larger than its box (editor warnings)
    f32 fontSize = 0.0f;   // text node: its smallest letters as shaped (logical units)
    bool disabled = false; // it or a node around it is a disabled widget
};

// What the last update and render did, for a profiler
struct FrameStats {
    f32 updateMs = 0, renderMs = 0; // render lays out too
    f32 layoutMs = 0;    // of renderMs: reading the bound fields, breaking texts, placing the nodes
    u32 drawCalls = 0;   // what a renderer needs for the quads (Draw.h drawCalls), panels included
    u32 screens = 0, nodes = 0, visibleNodes = 0;
    u32 quads = 0, masks = 0, panels = 0;
    u32 rebuilds = 0;     // screens whose nodes were made anew: a list got rows or lost some, a file changed
    u32 textsShaped = 0;  // texts that were broken into lines again
    u32 atlasRestarts = 0; // since the start: one frame needed more than an atlas holds
    f32 glyphAtlas = 0, imageAtlas = 0; // how full, 0 to 1 (of all the pages the host takes)
    u32 glyphPages = 1, imagePages = 1; // in use (Host::atlasPages)
};

// Where keyboard/gamepad focus can go on a screen, for an editor and tests
struct FocusStop {
    std::string name;
    u32 node = 0;       // index in the screen's Document::nodes
    i32 listIndex = -1; // inside a list, which item it is
    f32 x = 0, y = 0, w = 0, h = 0;  // logical units, like NodeBox
    i32 next[4] = {-1, -1, -1, -1};  // stop that up, down, left, right go to; -1: nowhere
    bool adjusts = false;  // left/right change its value (slider, select) instead of moving
    bool reached = false;  // from the first stop, by some row of moves
    bool returns = false;  // the first stop can be reached from it
};
struct FocusMap {
    bool navigation = false; // the board has a navigation line; without one the screen never takes the gamepad
    i32 first = -1;          // the stop the first press goes to
    std::vector<FocusStop> stops;
    std::vector<std::string> problems; // only with navigation: stops out of reach or without a way back, names that don't exist
};

// For "fillHsv" and pickers: hue 0 to 360, saturation and value 0 to 1
u32 hsvToRgba(f32 hue, f32 saturation, f32 value, f32 alpha = 1.0f);
void rgbaToHsv(u32 color, f32& hue, f32& saturation, f32& value);

// How a name tag stands out: all of it is optional
struct TagOptions {
    bool clampToEdges = false; // stays at the edge of the screen when its point is outside
    f32 fullSizeAt = 0.0f;     // > 0: as large as in the file at this distance, smaller behind it and larger before it ...
    f32 minScale = 0.5f, maxScale = 1.0f; // ... between these
    f32 fadeFrom = 0.0f, fadeTo = 0.0f; // fadeTo > 0: fades out between these distances
    f32 opacity = 1.0f; // the game's own (0 while a wall is in front)
};

// A screen on a plane in the world. right and up are directions, unit the world length of a logical unit
struct Panel {
    f32 center[3] = {};
    f32 right[3] = {1.0f, 0.0f, 0.0f}, up[3] = {0.0f, 1.0f, 0.0f};
    f32 unit = 0.001f;
    f32 curve = 0.0f;      // > 0: bent around someone standing this far in front of its middle (world length)
    f32 opacity = 1.0f;
    bool twoSided = false; // else nothing is drawn, and nothing can be pressed, from behind
    bool depthTest = true; // for the renderer: things in front of it hide it
    bool input = true;     // the ray or the mouse can point at it
};
// One panel of the last render(), for shaders/mkui_quad.hlsl's VSPanel or tessellatePanel (Draw.h). They come from far to near
struct PanelDraw {
    ScreenId screen = kNoScreen;
    Panel panel;
    std::vector<Quad> quads;  // in panel pixels: x to the right and y down from its top left corner; masks first, as in render()
    f32 transform[16] = {};   // row-major, for row vectors: (x, y, z, 1) in panel pixels to clip space. z is towards the viewer
    f32 width = 0, height = 0; // panel pixels
    f32 density = 1.0f;       // panel pixels in a logical unit: about as many as the panel covers on the screen
    f32 curve = 0.0f;         // Panel::curve in panel pixels
    f32 distance = 0.0f;      // clip w of its middle
    f32 boardW = 0, boardH = 0;
    f32 normal[3] = {};       // towards the viewer, length 1
};
struct PanelHit {
    ScreenId screen = kNoScreen;
    f32 x = 0, y = 0;     // logical units on it
    f32 distance = 0;     // along the ray, in lengths of its direction
};

class System {
public:
    // host and binder must outlive the system
    System(Host& host, const Binder& binder);
    ~System();
    System(const System&) = delete;
    System& operator=(const System&) = delete;

    // Rereads the theme, fonts and every open screen and clears the atlases (the host's strings/atlas target changed)
    void reload();
    // Rereads the theme alone and lays the open screens out with it; the atlases stay (an editor changing a color while it is dragged)
    void reloadTheme();

    // Pictures (PNG, JPEG) load beside the game: the host's jobs read and decode them (Host::runJob), and render() uploads what is finished
    // for budgetMs and 4 MB, at least one a frame. Until then the place of a picture stays empty, with its size already; a picture from a field shows
    // the one before it (not in list rows and tags). open() asks for all a screen names. Off (the default): the first frame that draws a
    // picture waits for it. Vector pictures, fonts and what the runtime draws itself are made when they are drawn, either way
    void setImageStreaming(bool on, f32 budgetMs = 2.0f);
    bool imageStreaming() const;
    // Ahead of their use, in either way: a picture, or all that a .ui file names (not those that only a view model knows)
    void preloadImage(const std::string& assetPath);
    // A picture the program makes, drawn where a screen says "src live:<name>" or a bound field holds that: a video's frame, a portrait, a
    // minimap. Straight alpha RGBA8 (copied). Give it again for each new frame; 0 x 0 takes it away. Before update or render
    void setPicture(const std::string& name, u32 width, u32 height, const u8* rgba);
    void preload(const std::string& uiPath);
    u32 imagesLoading() const; // asked for and not there yet: a loading screen waits until it is 0

    ScreenId open(const std::string& uiPath, i32 layer = 0);
    ScreenId openWorld(const std::string& uiPath);
    void close(ScreenId screen);
    bool isOpen(ScreenId screen) const;
    void closeAll();
    void bind(ScreenId screen, Model viewModel); // must live while the screen is open
    void setSafeMargin(f32 share); // a TV cuts the edges: "safeArea" nodes keep this share of the width and height free on each side (0 to 0.2)
    void setScale(f32 uiScale);
    // How numbers, dates and plurals are written: setLocale(localeOf("ko")). English until then. The theme's lines for the language count too:
    // "fonts ko ..." and "variant ko ..."
    void setLocale(const Locale& locale);
    // Letters this much larger (0.5 to 3). Boxes that hug their text grow, "autoSize" keeps inside its box; "textScale off" on a text keeps it
    void setTextScale(f32 scale);
    f32 textScale() const;
    // Looks and places change at once and animations only fade and color; "keepMotion" on a node lets it move
    void setReducedMotion(bool on);
    bool reducedMotion() const;
    // For languages from right to left: every screen shows as in a mirror. Letters, pictures ("mirror picture" turns one) and what has "mirror off" stay
    void setMirrored(bool on);
    bool mirrored() const;
    // The "variant <name> ..." lines of the theme that count ("dark"), and "contrast" with setHighContrast
    void setThemeVariants(const std::vector<std::string>& names);
    void setHighContrast(bool on);
    bool highContrast() const;
    // How color-blind eyes see the screens (to try them), or with assist colors such eyes can tell apart. Pictures keep their own colors
    void setColorVision(ColorVision vision, bool assist = false);

    // A screen reader: with setScreenReader update() fills announcements() with what to say (the heading of the screen on top when that is another
    // one, the focus, new values, "live" nodes, what say() was given), for a speech
    // engine. accessTree is the whole screen, for a platform's accessibility interface; perform does what it asks for
    void setScreenReader(bool on);
    const std::vector<Announcement>& announcements() const;
    // Something no node shows, or not for long ("Mina joined"): in the next update's announcements. now: cuts off what is being said
    void say(const std::string& text, bool now = false);
    std::vector<AccessNode> accessTree(ScreenId screen);
    std::string spoken(const AccessNode& node) const; // "Sound, switch, on"
    bool perform(ScreenId screen, u32 accessId, AccessAction action, const std::string& text = {});
    const Locale& locale() const;
    f32 scale() const;

    void update(const FrameInput& in, const Viewport& viewport, f64 dt);
    // Several players on one display: each has a focus on the screens given to them (setPlayer). The first one's input also has the
    // pointer and the keyboard's text
    void update(const FrameInput* players, u32 count, const Viewport& viewport, f64 dt);
    // This screen only listens to that player's navigation (-1: everyone's) and is laid out in a part of the display (nullptr: all of it)
    void setPlayer(ScreenId screen, i32 player, const Viewport* part = nullptr);
    const std::vector<Action>& actions() const;
    // What the last update asks to play, with what open(), close() and press() asked for before it. An event is in it once
    const std::vector<SoundCue>& sounds() const;
    bool wantsMouse() const;
    bool wantsFinger(u32 id) const; // one of FrameInput::fingers is on a widget: the game leaves it alone
    // A widget or a filled panel of a screen in front of this one is at that pixel (on-screen controls that the game reads by itself: a menu over
    // them takes the finger). As of the last update
    bool coveredAt(ScreenId screen, f32 x, f32 y) const;
    bool wantsKeyboard() const;
    bool wantsKeyboard(u32 player) const; // several players: this one moves the focus of a screen, the others play on
    // A screen would use this player's confirm, even before it shows a focus (a dialogue line): the game leaves the key that
    // confirms alone, while its other keys play on. Of the last update, for keys pressed after it
    bool takesConfirm(u32 player = 0) const;
    // The text input being typed in (wantsKeyboard with a field): its value and character limit, for a platform that edits
    // it elsewhere (Android's text dialog). false when no text input is being edited
    bool editingText(std::string& value, u32& maxLength) const;
    // Where the caret of that text input is, in pixels (x, y, width, height): an input method opens its candidates there
    bool textCaret(f32 rect[4]) const;

    // viewProj: row-major m[row][column], points are row vectors (p × M)
    void setCamera(const f32 viewProj[16]);
    // Split screen, every frame between update and render: this view's camera and its part of the display (nullptr: all of it). Tags of drawAt belong to
    // the view of the last setTagView (0 after update), are placed and sized in its part and end at its edge. Panels are the first view's
    void setCamera(u32 view, const f32 viewProj[16], const Viewport* part);
    void setTagView(u32 view);
    void drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, bool clampToEdges = false);
    // Tags are drawn from far to near. One that has "local distance 0", "local onEdge false" or "local edgeAngle 0" above its board gets the
    // distance, whether it was clamped, and the way to its point then (degrees clockwise from up) in them
    void drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, const TagOptions& options);
    // A screen on a panel, this frame (between update and render). One of openWorld shows nowhere else, one of open is an ordinary screen again
    // in the frames without this call. Each panel needs a screen of its own. An empty model: the bound one
    void drawPanel(ScreenId screen, const Panel& panel, Model viewModel = {});
    const std::vector<PanelDraw>& panels() const; // of the last render(): draw them before its quads
    bool castRay(const f32 origin[3], const f32 direction[3], PanelHit& hit) const; // the nearest panel it meets
    // The ray through a pixel, by setCamera's matrix. false when that can't be inverted
    bool pixelRay(f32 x, f32 y, f32 origin[3], f32 direction[3]) const;
    void setPanelFocus(ScreenId screen); // this panel takes the keyboard and gamepad, before the screens (kNoScreen: none does)

    // Lays out and returns this frame's quads (valid until the next call)
    const std::vector<Quad>& render();
    void layout(const Viewport& viewport);

    ScreenInfo info(ScreenId screen) const;
    std::vector<ScreenId> screens() const; // open screens (editor: the game's screens while playing), world templates included
    Model model(ScreenId screen) const;    // the bound view model (empty if none)
    std::vector<NodeBox> boxes(ScreenId screen) const;
    // Tools: what the runtime knows about a box (index in boxes()), as rows of a name and a value: "hidden" why, "state" what is blended in,
    // "size", "field hp" and what it reads now, "animation" ...
    std::vector<std::pair<std::string, std::string>> inspect(ScreenId screen, u32 box) const;
    const FrameStats& stats() const;
    // Editor: show this .ui text instead of the screen's file (unsaved edits); nullptr goes back to the file
    void setDraft(ScreenId screen, const std::string* text);
    // Editor preview: this Document node shows this state as if it were real (node < 0: none)
    void setPreviewState(ScreenId screen, i32 node, State state);
    // Editor preview: holds the popup around this Document node open, as its "opens" line would show it (node < 0: none)
    void setPreviewPopup(ScreenId screen, i32 node);
    // Editor timeline: this Document node plays the named animation, stopped at this time (node < 0: none)
    void setPreviewAnimation(ScreenId screen, i32 node, const std::string& animation, f32 seconds);
    // Editor timeline: every animation that plays stands where it is this long after the screen opened, waiting ("playDelay") counted (below 0: they run)
    void setPreviewClock(ScreenId screen, f32 seconds);
    // Editor preview: one keyboard/gamepad move (0 up, 1 down, 2 left, 3 right), same as the ui.* actions
    void moveFocus(ScreenId screen, int direction);
    void setFocusVisible(bool always);
    // Draws this screen alone: a photo mode's panel without the rest of the game's UI. The others keep running unseen (kNoScreen: all again,
    // a closed screen counts as that)
    void setSolo(ScreenId screen);
    // Editor, tests: every widget focus can stop on now (visible, enabled) and where each direction leads from it
    FocusMap focusMap(ScreenId screen);
    u32 quadCount() const;
    // Tools: for each quad of the last render, which node drew it, as an index in boxes() of its screen (one screen open)
    const std::vector<u32>& quadBoxes() const;
    // The text the first node of that name ("name#2": the third) shows after the last layout, bindings resolved (empty when there is none)
    std::string textOf(ScreenId screen, const std::string& nodeName) const;
    bool press(ScreenId screen, const std::string& nodeName);
    bool pressAny(const std::string& nodeName);
    bool focusText(ScreenId screen, const std::string& nodeName);
    // A "typewriter" text: whether letters are still to come, and showing all of them at once (a press while someone speaks). false: it was
    // all there already
    bool typing(ScreenId screen, const std::string& nodeName) const;
    bool finishTyping(ScreenId screen, const std::string& nodeName);
    // Shows a "popup" frame of the screen, by a node ("name#k") or in the middle. false when there is no such frame
    bool openPopup(ScreenId screen, const std::string& frame, const std::string& byNode = {});
    void closePopup(ScreenId screen, bool all = false); // the top one, or all of them
    std::string openedPopup(ScreenId screen) const;     // name of the top one (empty: none)
    // Shows a screen for some seconds, one after the other when several are asked for. It takes no clicks unless it has widgets
    void toast(const std::string& uiPath, f64 seconds, Model viewModel = {}, i32 layer = 1000);
    // A "local" value of the screen; out points at it, to read and to write. false when the screen has none of that name
    bool local(ScreenId screen, const std::string& name, Value& out);
    // Tells the screen's machines ("go a b on <action>") that something happened, as if one of its nodes had fired the action
    void trigger(ScreenId screen, const std::string& action);
    std::string machineState(ScreenId screen, const std::string& machine) const; // empty: no such machine
    // Scrolls the areas around a node until it is in view ("name#k": the k-th of a list, also one a virtual list hasn't made)
    bool scrollTo(ScreenId screen, const std::string& nodeName, bool smooth = true);
    bool editingText() const;

private:
    struct Impl;
    Impl* m;
};

} // namespace mkui
