#pragma once

#include "mkui/Access.h"
#include "mkui/Bidi.h"
#include "mkui/Types.h"
#include "mkui/Vector.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

// .ui file (assets/ui/*.ui): one game screen. The same format the Penpot plugin will export later; for now written by hand (ROADMAP stage 1 "Game screen UI").
// Files exported by the plugin start with "# MealKit UI exported from Penpot ..." and aren't edited by hand.
//
//   board hud 1920 1080          ← root board (logical units of the reference resolution). Board lines: navigation (keyboard/gamepad focus), firstFocus, back
//     frame topBar
//       layout row               ← Flex: row|column [reverse] [wrap] / Grid: layout grid [row|column] + columns·rows
//       columns 200 1fr auto 25%  ← Grid tracks: fixed / fr (fraction of remaining space) / auto (content) / % (of inner size). Children use cell <row> <column> [row span column span]
//       size fill hug            ← number / hug (fit content) / fill
//       padding 24 32
//       gap 16
//       align center
//       fill #10141CCC
//       radius 12
//       text score
//         key hud.score          ← string table key (or content <text>), {field} is a view model value
//         font Pretendard-Medium
//         fontSize 36
//         color #FFFFFF
//                                  <action:confirm> in the text: the key or gamepad button bound to that action, on the device used last
//         span 1 color $accent   ← style of numbered tag <1>…</1>
//                                  <img:ui/icons/burn.png> in the text: that picture inline, one em tall (width by its aspect), wrapping like a syllable
//       end
//     end
//   end
//
// Styles are named groups of property lines, shared in theme.ui or written above a screen's board (that file only):
//   style button                 ← any node property lines (not id/set), closed with end
//     radius 12
//     on hover fill $buttonHover
//   end
//   style danger
//     style button               ← builds on other styles
//     fill #802020
//   end
//   ...  frame quit
//          style danger big      ← several apply left to right; the node's own lines beat all of them
// A later layer (base, then style, then later styles, then the node) replaces the earlier lines of the same property
// ("shadow" lines as a set, "span <n>" per tag, "on <state> <property>" per state, key/content together, one widget).
// Flags (hidden, clip, absolute, underline, strike) can be set by a style but not unset. A style used twice applies once.
// A screen's style hides the theme's style of the same name from that file; theme styles only see theme styles.
//
// One line = one property ("name value..."). Nodes open with board / frame / text / image / use (another .ui as a component) and close with end.
// Colors are #RRGGBB[AA] or theme tokens $name (assets/ui/theme.ui). The property list is parseProperty in Document.cpp.
namespace mkui {

class Host;

enum class NodeKind : u8 { Frame, Text, Image };
enum class SizeMode : u8 { Fixed, Hug, Fill };
enum class LayoutKind : u8 { None, Flex, Grid, Radial, Map };
enum class TrackKind : u8 { Fixed, Flex, Percent, Auto };
enum class Justify : u8 { Start, Center, End, SpaceBetween, SpaceAround, SpaceEvenly };
enum class Align : u8 { Auto, Start, Center, End, Stretch };
enum class Constraint : u8 { Start, End, Both, Center, Scale }; // horizontal: left/right/leftright/center/scale
enum class PaintKind : u8 { None, Solid, Linear, Radial, Conic };
enum class StrokeSide : u8 { Inside, Center, Outside };
enum class ImageFit : u8 { Fill, Contain, Cover };
enum class WidgetKind : u8 { None, Button, Toggle, Slider, Select, Scroll, List, TextInput, Radio, Step, Pad, Key, Sizer };
// Where a popup opens: beside the node that opened it (the other side when there is no room), at the pointer, or in the middle of the screen
enum class PopupSide : u8 { Below, Above, Left, Right, Pointer, Center };
enum class TextAlign : u8 { Left, Center, Right, Justify };
enum class VerticalAlign : u8 { Top, Center, Bottom };
enum class WrapMode : u8 { Word, Syllable, None };
enum class TextTransform : u8 { None, Upper, Lower };
// Show: a node's look when it appears (the screen opens, "visible" turns on), blending to the normal look. Hide: its look when it goes
// (the screen closes, "visible" turns off), which the node or screen keeps drawing until the blend is done
// When0..3: the conditions of the node's "when" lines, in the order they first appear (kMaxWhen of them)
// Dragged: a "drag" node while it is being carried. Drop: a "drop" node the carried one would go to
// Invalid: a text input whose text isn't allowed yet (minLength, inputRange, not a number)
enum class State : u8 { Normal, Hover, Pressed, Focus, Disabled, Checked, Show, Hide, Dragged, Drop, When0, When1, When2, When3, Invalid, Count };
inline constexpr u32 kMaxWhen = 4;

// "when {field} [== != < <= > >=] <value> <property line>": the line applies while the view model field holds. A field alone asks
// whether it is true (non-zero, non-empty); the value is a number, true/false, or a word (strings compare with == and != only)
enum class Cmp : u8 { Truthy, Eq, Ne, Lt, Le, Gt, Ge };
enum class WhenValue : u8 { Number, Bool, String };
struct WhenRule {
    std::string field;
    Cmp cmp = Cmp::Truthy;
    WhenValue kind = WhenValue::Number;
    f64 number = 0; // Number, and Bool as 0/1
    std::string text;
};

// What a list shows of its array. Fields are those of a row unless they say otherwise
struct ListView {
    struct Sort {
        std::string field;
        bool descending = false;
    };
    std::vector<Sort> sort;
    std::string sortField, sortDownField;  // "sortBy": view model fields: the name of the row field to sort by, and whether downwards
    std::vector<WhenRule> filters;         // all of them must hold
    std::string sameRow, sameField;        // "filterBy": rows whose field reads like this view model field (an empty one lets all pass)
    std::string searchField;               // "search": a view model string ...
    std::vector<std::string> searchIn;     // ... some of these row fields must contain
    std::string group;                     // rows with the same value go together, in the order the values first appear
    std::string rowKey;                    // what tells rows apart when the array changes (else their place in it)
    std::string foldField;                 // "foldBy": how deep a row is (a number); the deeper rows after it belong to it and can be folded away
    bool foldClosed = false;               // folded until opened
    bool any() const { return !foldField.empty() || !sort.empty() || !sortField.empty() || !filters.empty() || !sameRow.empty() || !searchField.empty() || !group.empty() || !rowKey.empty(); }
};
enum class RowFor : u8 { Row, When, Header, Empty }; // any row, rows its condition holds for, before each group, instead of no rows

// Color: sRGB RGBA8 (rgba()) or a theme token name
struct ColorValue {
    u32 rgba = 0;
    std::string token; // if not empty, looked up in the theme
};

struct PaintStop {
    f32 at = 0;
    ColorValue color;
};
struct Paint {
    PaintKind kind = PaintKind::None;
    ColorValue c0, c1;
    f32 p[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // linear: start xy, end xy / radial: center xy, radius xy (box 0..1) / conic: center xy, start (degrees clockwise from the top)
    // Gradients of more than two colors, with places of their own, or conic: every color. They are drawn into the image atlas once
    // (System fills a box with that picture); two evenly spread ones are the quad's own gradient (c0, c1)
    std::vector<PaintStop> stops;
};

struct Shadow {
    f32 dx = 0, dy = 0, blur = 0, spread = 0;
    ColorValue color;
};

// "shape <kind> ...": what a frame's fill, stroke and shadows follow instead of its box
struct Shape {
    enum class Kind : u8 { Box, Ellipse, Polygon, Star, Ring, Path };
    Kind kind = Kind::Box;
    f32 p[3] = {};             // polygon: corners, rounding / star: points, inner radius, rounding / ring: thickness, start, sweep
    f32 w = 0, h = 0;          // path: the size its coordinates are for, stretched to the node's box
    VectorPath path;
    LineCap cap = LineCap::Butt;     // "strokeCap", also of dashes
    LineJoin join = LineJoin::Miter; // "strokeJoin"
    void outline(f32 boxW, f32 boxH, const f32 radii[4], VectorPath& out) const; // in a box of that size
};

// Drawing values that can change per state (hover, pressed ...)
struct Visual {
    Paint fill;
    f32 strokeWidth = 0.0f;
    ColorValue strokeColor;
    f32 radii[4] = {};
    std::vector<Shadow> shadows;
    f32 opacity = 1.0f;
    f32 brightness = 0.0f; // image nodes: mixes the picture toward white (+) or black (-), -1..1 (Scratch's brightness effect / 100)
    ColorValue textColor; // text nodes: default color
    ColorValue tint;      // image nodes: color to multiply (default white)
    bool hasTextColor = false, hasTint = false;
    std::vector<Shadow> innerShadows; // "innerShadow <dx> <dy> <blur> <spread> <color>"
    StrokeSide strokeSide = StrokeSide::Inside; // "strokeAlign": on which side of the edge the stroke lies
    f32 dash[2] = {}, dashSpeed = 0.0f; // "dash <drawn> <left out> [<units a second>]"
    f32 backdropBlur = 0.0f;            // what is behind the node's box gets blurred (kQuadBackdrop, for renderers that know it)
    f32 layerBlur = 0.0f;               // "blur <radius>": the node and everything in it (kQuadLayer, Host::drawsLayers)
    // Move the node with everything in it, about its pivot. The layout doesn't change; a click lands where the node is
    // drawn, except for what the pointer itself does to it (hover, pressed, focus, dragged, drop: it would slip away from under it)
    f32 turn = 0.0f, zoom[2] = {1.0f, 1.0f}, shift[2] = {}, lean = 0.0f, tilt[2] = {}; // lean: "skew" of a frame or picture; tilt: around the x and y axis
};

// An easing is a kind (the low byte) and up to four numbers for it, packed in one value: compare and copy it like a number.
// In .ui: a name (easeName), "bezier(0.2,0,0,1)" (the control points as in CSS), "spring(<swings>)" or "steps(<count>)", without spaces
enum class Ease : u64 {
    Linear, EaseIn, EaseOut, EaseInOut, // the plain ones are cubic
    SineIn, SineOut, SineInOut, QuadIn, QuadOut, QuadInOut, ExpoIn, ExpoOut, ExpoInOut, BackIn, BackOut, BackInOut, ElasticOut, BounceIn, BounceOut,
    Hold, // stays, then jumps at the end
    Named, // how many have a plain name
    Bezier = 32, Spring, Steps
};
Ease easeWith(Ease kind, f32 a = 0, f32 b = 0, f32 c = 0, f32 d = 0); // each number within -4..4 (Steps: a / 100)
bool parseEase(const std::string& text, Ease& out);
std::string easeName(Ease ease); // as in a .ui file
f32 easeCurve(Ease ease, f32 t); // 0..1 in; Back, Elastic, Spring and Bezier may leave 0..1 on the way

// How a state change blends: "transition <seconds> [ease] [delay <seconds>]" for every property, "transition <property> <seconds> ..."
// for one (fill, stroke, radius, shadow, opacity, brightness, color, tint, transform: turn, zoom, shift, skew, tilt)
inline constexpr u32 kTransitionProps = 9;
inline constexpr const char* kTransitionPropNames[kTransitionProps] = {"fill", "stroke", "radius", "shadow", "opacity", "brightness", "color", "tint", "transform"};
struct TransitionRule {
    u32 prop = 0; // index into kTransitionPropNames
    f32 time = 0.1f, delay = 0.0f;
    Ease ease = Ease::Linear;
};
// The blend amount (0..1) of a state whose raw progress p (0..1, moved by dt / (delay + time)) is p: the delay holds it at 0 first,
// then the time runs through the curve
f32 easeProgress(f32 p, f32 time, f32 delay, Ease ease);

// "animate <name>" ... "end" (in theme.ui or above a file's board): properties that run between two values over time. A node plays
// one with "play <name>" (also in "on <state>" and "when" lines; "play none" stops it). A property has either a line "<property> <from> <to>"
// or keys, "key <seconds> <property> <value> [easing]": the easing is how the value gets to that key from the one before (the animation's
// when none is given), and it stays at the last key. x, y (logical units) and scale (about the centre) move the node with everything in it,
// turn, zoomX, zoomY, skew, tiltX and tiltY move it with everything in it about its pivot, rotation (degrees) turns only the node's own shape or picture; they don't change the layout; a click lands where the node is drawn
enum class AnimProp : u8 { Opacity, Brightness, Radius, Fill, Color, Tint, X, Y, Scale, Rotation, Sweep, Turn, ZoomX, ZoomY, Skew, TiltX, TiltY, Blur };
inline constexpr const char* kAnimPropNames[] = {"opacity", "brightness", "radius", "fill", "color", "tint", "x", "y", "scale", "rotation", "sweep", "turn", "zoomX", "zoomY", "skew", "tiltX", "tiltY", "blur"};
inline constexpr bool isColorProp(AnimProp p) { return p == AnimProp::Fill || p == AnimProp::Color || p == AnimProp::Tint; }
enum class AnimLoop : u8 { Once, Repeat, PingPong };
struct AnimKey {
    f32 time = 0, value = 0;
    ColorValue color;
    Ease ease = Ease::Linear; // from the key before to this one
};
struct AnimEvent { // "event <seconds> <action>": fired when the animation gets there (sounds, the next step)
    f32 time = 0;
    std::string action;
};
struct AnimTrack {
    AnimProp prop = AnimProp::Opacity;
    f32 from = 0, to = 0;     // numbers
    ColorValue c0, c1;        // colors (fill, color, tint)
    std::vector<AnimKey> keys; // by time; when there are any, from/to and c0/c1 don't count
};
struct Animation {
    std::string name;
    std::vector<AnimTrack> tracks; // the last line of a property wins
    f32 duration = 1.0f;           // seconds from one end to the other
    Ease ease = Ease::Linear;
    AnimLoop loop = AnimLoop::Repeat;
    u32 loops = 0;    // "loop loop 3": how many times, then it stays at its end (0: forever)
    f32 delay = 0.0f; // "delay <seconds>": it stands at its start that long
    std::vector<AnimEvent> events;
    std::string endAction; // "onEnd <action>": when a "loop once" or counted one is over
    // "path <x0> <y0> <x1> <y1> ... [turn]": moves the node along a smooth line through the points, at an even speed under the
    // animation's easing. turn: and turns it the way it goes
    std::vector<f32> path;
    bool pathTurns = false;
    bool ends() const { return loop == AnimLoop::Once || loops > 0; }
    f32 length() const { return duration * static_cast<f32>(loop == AnimLoop::Once ? 1u : loops); } // after the delay; 0: it doesn't end
};
// A point of the path at 0..1 of its length, and its direction in degrees
void animationPathPoint(const Animation& a, f32 at, f32& x, f32& y, f32& degrees);
// 0..1 along the animation after t seconds: the loop shape, then the easing
f32 animationPhase(const Animation& a, f32 t);
// A property after t seconds: the number, or the two colors and how far it is between them
struct AnimValue {
    f32 number = 0, mix = 0;
    const ColorValue* c0 = nullptr;
    const ColorValue* c1 = nullptr;
};
AnimValue animationValue(const Animation& a, const AnimTrack& track, f32 t);

// "widthRatio <field> range <min> <max>" and "opacityField <field> range <min> <max>": the field's value is mapped from that range
// to 0..1 (cut at both ends) before use
struct FieldRange {
    f32 min = 0.0f, max = 1.0f;
    bool set = false;
    f64 apply(f64 v) const { return set ? std::min(std::max((v - min) / (max - min), 0.0), 1.0) : v; }
};

// What a text input takes. Number and Integer also work on number fields (the field gets every value that is in range)
enum class InputType : u8 { Text, Integer, Number, Password };

// "gesture <kind> <action>": besides a press. Double: two presses; Long: held still; Alt: the right button; the swipes: a quick stroke
// over the node; Pinch: two fingers (Action::value is the change of their distance, 1 = none)
enum class Gesture : u8 { Double, Long, Alt, SwipeLeft, SwipeRight, SwipeUp, SwipeDown, Pinch };
inline constexpr const char* kGestureNames[] = {"double", "long", "alt", "swipeLeft", "swipeRight", "swipeUp", "swipeDown", "pinch"};

// "sound <when> <event|none>": a sound event of the game, for what happens to a widget, a popup or (on the board) the screen. Press: it is pressed,
// by whatever. Focus: the focus moves to it, or the pointer comes over it. Change: its value moves (sliders, pads, selects with left and right, typing).
// Open, Close: the screen or the popup shows and goes. Refuse: a click on it while it is disabled. The theme has the same lines, for all that
// have none of their own
enum class SoundOn : u8 { Press, Focus, Change, Open, Close, Refuse, Count };
inline constexpr const char* kSoundNames[] = {"press", "focus", "change", "open", "close", "refuse"};
struct Sound {
    SoundOn on = SoundOn::Press;
    std::string event; // empty: "none"
};
// Replaces the one for the same moment. false: not "sound <when> <event|none>" with these words after "sound"
bool readSound(const std::vector<std::string>& words, std::vector<Sound>& out);

// "scrollSnap items|pages|<size>": where a scroll area comes to rest
enum class ScrollSnap : u8 { None, Items, Pages, Size };

struct StateOverride {
    State state = State::Hover;
    std::vector<std::string> lines; // property lines to override in this state (fill, stroke, radius, shadow, opacity, brightness, color, tint)
    std::string play;               // "play <name>" among the lines ("none" is the empty name)
    bool hasPlay = false;
};

inline constexpr const char* kDeviceNames[] = {"desktop", "phone", "tablet", "handheld", "tv", "headset"};
// The display (or the part of it) a screen is laid out in, for "at" lines. width and height as at 96 dots an inch, so 1080 pixels of a
// phone with 432 of them count as 240
struct ScreenShape {
    f32 aspect = 16.0f / 9.0f, width = 1920.0f, height = 1080.0f, dpi = 96.0f;
    DeviceClass device = DeviceClass::Desktop;
    static ScreenShape of(f32 pixelsWide, f32 pixelsHigh, f32 dpi = 96.0f, DeviceClass device = DeviceClass::Desktop) {
        const f32 h = std::max(pixelsHigh, 1.0f), inches = dpi > 0.0f ? 96.0f / dpi : 1.0f;
        return {pixelsWide / h, pixelsWide * inches, h * inches, dpi > 0.0f ? dpi : 96.0f, device};
    }
};

// "at <condition> <property line>": the line applies while the display is so. A condition is portrait (width / height below 1), landscape
// (1 and up), ultrawide (from 2.3), aspect|width|height|dpi <op> <number>, or device <name>. Several one after the other ("at portrait at
// width < 500 size fill 80") must all hold
struct AtTest {
    enum class What : u8 { Aspect, Width, Height, Dpi, Device } what = What::Aspect;
    Cmp cmp = Cmp::Lt;
    f32 value = 1.0f; // Device: its number
    bool operator==(const AtTest&) const = default;
};
struct AtRule {
    std::vector<AtTest> tests;
    std::vector<std::string> lines;
    bool holds(const ScreenShape& shape) const;
};
// The conditions a line begins with: how many of its words they take, from the first "at" on (0: none that is valid)
size_t readAt(const std::string& line, AtRule& out);

struct TextStyle {
    std::string font;      // file name in assets/fonts (first font if empty)
    f32 size = 24.0f;      // em size (logical units)
    ColorValue color;      // Visual::textColor if empty
    bool hasColor = false;
    f32 letterSpacing = 0.0f;
    bool underline = false, strike = false;
    TextTransform transform = TextTransform::None;
};

// One Grid track (same as Penpot's Track)
struct Track {
    TrackKind kind = TrackKind::Auto;
    f32 value = 0.0f; // fixed: logical units, Flex: fr, Percent: %
};

// "effect <kind> [<amount> [<speed>]]": letters that move by themselves
enum class LetterEffect : u8 { None, Wave, Shake, Bounce, Swing, Pulse, Rainbow };
inline constexpr const char* kLetterEffectNames[] = {"none", "wave", "shake", "bounce", "swing", "pulse", "rainbow"};
struct LetterLook {
    LetterEffect kind = LetterEffect::None;
    f32 amount = 0.0f; // units (wave, shake, bounce), degrees (swing), share of the size (pulse), share of the color wheel from letter to letter (rainbow)
    f32 speed = 1.0f;  // times the usual one
};

struct SpanStyle {
    u32 tag = 0; // <tag>…</tag>
    LetterLook effect;
    bool hasEffect = false;
    ColorValue background; // "background <color>": behind its letters
    bool hasBackground = false;
    // Overrides only what's set
    std::string font;
    f32 size = 0.0f;
    ColorValue color;
    bool hasColor = false;
    i32 underline = -1, strike = -1;
    f32 letterSpacing = -1e9f;
};

// "setLocal tab 2", "setLocal open toggle", "setLocal page +=1": only values the screen declares with "local", so a press never
// writes the game's data
struct LocalSet {
    enum class Op : u8 { Set, Add, Toggle };
    std::string name;
    Op op = Op::Set;
    WhenValue kind = WhenValue::Number;
    f64 number = 0;
    std::string text;
};

// "particles": a small emitter on a node, in logical units. Its pictures are round dots, or the node's "src" on a frame
struct Particles {
    f32 rate = 0.0f, life[2] = {1.0f, 1.0f};        // a second; seconds (least, most)
    u32 burst = 0;                                  // at once, each time the node shows
    f32 speed[2] = {100.0f, 100.0f};                // units a second
    f32 direction = 0.0f, spread = 360.0f;          // degrees clockwise from up, and how wide about that
    f32 gravity[2] = {0.0f, 0.0f};                  // units a second a second
    f32 size[2] = {12.0f, 12.0f};                   // at birth and at death
    f32 spin[2] = {0.0f, 0.0f};                     // degrees a second (least, most)
    ColorValue color0, color1;                      // at birth and at death
    bool colored = false;                           // without "particleColor": white, fading out
    bool on() const { return rate > 0.0f || burst > 0; }
};

struct Node {
    std::string name;
    std::string id; // Penpot shape id (exported files; layout comparison finds nodes by it)
    NodeKind kind = NodeKind::Frame;
    i32 parent = -1;
    u32 depth = 0;
    u32 end = 0; // index after this node's last descendant (subtree = [i+1, end) in the depth-first array)

    // Layout (logical units, reference board)
    f32 x = 0, y = 0, w = 100, h = 100; // design position/size (parent-relative)
    SizeMode wMode = SizeMode::Fixed, hMode = SizeMode::Fixed;
    f32 minW = 0, minH = 0, maxW = 1e9f, maxH = 1e9f;
    f32 margin[4] = {}; // top, right, bottom, left
    bool absolute = false;
    Constraint ch = Constraint::Start, cv = Constraint::Start;
    f32 rotation = 0.0f; // degrees; only the node's own shape or picture ("turn" takes what is in it along)
    std::string turnField;       // adds a number field (degrees) to "turn"
    f32 pivot[2] = {0.5f, 0.5f}; // "pivot <x> <y>": what turn, zoom, skew and tilt go around, as fractions of the box
    bool backHidden = false;     // "backHidden": not drawn while it is tilted so far that its back shows (the two sides of a card)
    Shape shape;
    bool hidden = false, clip = false;
    bool clipRound = false;  // "clip round": children are cut to the node's rounded corners too, not only to its box
    Particles particles;
    std::string mask;        // "mask ui/hexagon.png": the node and its children show through the picture's alpha, stretched over the box
    BlendMode blend = BlendMode::Normal; // "blend <mode>": the node's own shape, picture or text, not its shadow or children
    bool hasVisibleWhen = false; // "visible {field} [<op> <value>]"
    WhenRule visibleWhen;
    f32 radialRadius = 100.0f, radialStart = 0.0f, radialSweep = 360.0f; // "layout radial <radius> [<start> <sweep>]": degrees clockwise from the top
    std::string widthGroup;  // "sameWidth <group>": as wide as the widest of the group on the screen (the cells of a table's column)
    std::string indentField; // "indent <field> <units>": the left edge moves in by field times units (the rows of a tree)
    f32 indentUnits = 0.0f;
    std::string hsv[3];      // "fillHsv <h> <s> <v>": fields or numbers; h 0 to 360, s and v 0 to 1
    bool safeArea = false;   // children are laid out inside what the screen shows safely (notch, TV edge); the node itself still fills
    bool bleed = false;      // a child of a safeArea node (outside its layout) that goes to the edges all the same: a background
    std::vector<AtRule> ats; // see applyAtRules
    f32 ratio = 0.0f;        // "aspectRatio <w> <h>": width / height stays this. The width decides, with "size hug <h>" the height, and with
                             // "size fill fill" it is as large as fits, in the middle
    // "layout map <x> <y> <units> [turn <degrees>] [yUp]": children lie where their "mapAt" is in the world. Fields or numbers: the world
    // position in the middle, units on the screen for one in the world, and how far the map is turned (clockwise)
    std::string map[4];
    bool mapUp = false;      // y grows upwards in the world
    std::string mapX, mapY;  // "mapAt <x> <y> [edge|edgeCircle]", of a child: fields or numbers
    enum class MapEdge : u8 { None, Box, Circle } mapEdge = MapEdge::None; // stays at the edge of the map when it lies outside
    f32 mapSize[2] = {};     // "mapSize <w> <h>": the child is this large in the world and turns with the map (its ground, a zone)
    // How much of the node's own shape or picture is drawn, as a share of a turn: cooldowns, progress rings. Children stay whole
    f32 sweep = 1.0f;
    f32 sweepFrom = 0.0f;    // degrees clockwise from the top
    bool sweepBack = false;  // counterclockwise
    std::string sweepField;
    FieldRange sweepRange;

    LayoutKind layout = LayoutKind::None;
    bool column = false, reverse = false, wrap = false;
    f32 rowGap = 0, columnGap = 0;
    f32 padding[4] = {};
    Justify justify = Justify::Start;
    Align alignItems = Align::Start, alignContent = Align::Start, alignSelf = Align::Auto;
    Justify alignContentJustify = Justify::Start; // multi-line distribution (space-*)
    // Grid (layout grid): tracks, horizontal alignment inside cells, distribution of remaining space (justify: horizontal, alignContent: vertical; with stretch auto tracks grow)
    std::vector<Track> rows, columns;
    bool gridColumnFlow = false; // auto placement direction: false = fill rows first
    Align justifyItems = Align::Start, justifySelf = Align::Auto;
    bool justifyStretch = false;
    u16 cellRow = 0, cellColumn = 0, rowSpan = 1, columnSpan = 1; // cell (from 1, 0 = auto placement)

    Visual visual;
    std::vector<StateOverride> states;
    f32 transition = 0.1f; // blend time when the state changes (seconds)
    FieldRange widthRatioRange, opacityRange;
    f32 playDelay = 0.0f, playStagger = 0.0f; // "playDelay <seconds> [<more per row or sibling>]": before its animation and its show look start
    f32 moveTime = 0.0f; // "moveTransition <seconds> [easing]": glides when the layout puts it elsewhere in its parent
    Ease moveEase = Ease::EaseOut;
    f32 countTime = 0.0f; // text: "countUp <seconds>": numbers in it run to their new value
    std::string play; // "play <animation>": runs while the node is shown ("play none" and no line are the same)
    bool hasPlay = false, playInStates = false; // a play line of the node itself / in an "on" or "when" line
    std::vector<WhenRule> whens; // slot i is State::When0 + i in states
    bool hasHide = false; // an "on hide" line: the node stays until it has blended to it
    f32 transitionDelay = 0.0f;
    Ease transitionEase = Ease::Linear;
    std::vector<TransitionRule> transitions; // per property (the last rule of a property wins); empty: every property uses the three above

    // Image
    std::string image;      // PNG relative to assets ("src ui/icon.png")
    std::string imageField; // "src {field}": the PNG path comes from a view model string field (empty value draws nothing)
                            // "size hug" on an image is the image's own size (source pixels = logical units)
    f32 slice[4] = {};  // 9-slice margins (source pixels: left, top, right, bottom)

    // Text
    std::string textKey, textContent; // string table key or literal text
    TextStyle text;
    std::vector<SpanStyle> spans;
    TextAlign textAlign = TextAlign::Left;
    VerticalAlign verticalAlign = VerticalAlign::Top;
    f32 lineHeight = 1.2f; // multiple of the font size
    WrapMode wrapMode = WrapMode::Syllable;
    bool ellipsis = false;
    u32 maxLines = 0;
    bool squeeze = false; // a line wider than the box is squeezed sideways to fit it (the font size stays; Scratch-like)
    // Outline outside the glyphs (logical units; at most 0.13 of the font size, the glyph atlas' padding). Without a colour
    // it takes each glyph's own colour, which makes the text bolder
    f32 outline = 0.0f;
    ColorValue outlineColor;
    bool hasOutlineColor = false;
    LetterLook effect;
    f32 typeSpeed = 0.0f, typePause = 0.0f, typeFade = 0.0f; // "typewriter <letters a second> [pause <seconds>] [fade <seconds>]"; pause: after . , ! ?
    std::string typedAction;                                 // "typedAction <action>": the last letter has appeared
    f32 fitMin = 0.0f, fitMax = 0.0f; // "autoSize <smallest> [<largest>]": the font size that fills the box (largest 0: fontSize)
    f32 curve = 0.0f;                 // "curve <degrees>": the line lies on an arc that turns this much (positive: its middle is up)
    bool vertical = false;            // "writing vertical": lines go down, the first one at the right
    TextDirection direction = TextDirection::Auto; // "direction auto|ltr|rtl"
    Paint textFill;                   // "textFill linear ...": over all of the text; it replaces the color (not that of a span)
    std::string linkAction;           // "linkAction <action>": <link:name> fires this with the name as its field; without it the name is the action

    // Bindings (view model field paths, ! in front inverts)
    std::string visibleField, disabledField, widthRatioField, colorField;
    std::string scaleField; // scales the node's box about its centre by a number field (after layout; children aren't moved)
    std::string offsetXField, offsetYField; // moves the node and its children by two number fields (logical units, after layout)
    std::string opacityField;    // multiplies the node's and its children's opacity by a number field (0..1)
    std::string brightnessField; // image nodes: adds a number field (-1..1) to the brightness
    // image nodes: a horizontal gradient multiplied into the picture (after tint), from a string field: "<position> <colour>
    // <position> <colour> ..." with positions as fractions of the drawn picture's width from its left edge (outside 0..1
    // allowed: the colour at the edge is interpolated) and .ui colours (#rrggbb, #rrggbbaa). Any number of stops; the
    // picture is drawn as one piece per stop interval. Empty: none. Not with slice
    std::string gradientField;
    std::string fontSizeField;   // text nodes: the font size comes from a number field (logical units, > 0)
    std::string outlineField, outlineColorField; // text nodes: outline width (logical units) and colour from fields
    // text nodes: every line drawn this much narrower sideways (a number field, 0..1; 1 = as shaped), before `squeeze`
    // fits what is still too wide. Scratch-like fixed narrowing, e.g. long numbers at 90%
    std::string squeezeField;
    // text nodes: glyphs slanted like italics by this many degrees (positive leans the tops right), sheared about each
    // line's baseline; skewField takes it from a number field instead. For fonts without an italic face
    f32 skew = 0.0f;
    std::string skewField;

    // Image: how the picture fills the box ("fit"), and repeated instead ("tile [<w> <h>]", logical units, 0: its own size)
    ImageFit fit = ImageFit::Fill;
    bool tile = false;
    f32 tileSize[2] = {}, tileSpeed[2] = {}; // "tileSpeed <x> <y>": units a second

    // Image: mirror the picture (flip horizontal / vertical)
    bool flipX = false, flipY = false;

    // Widgets
    WidgetKind widget = WidgetKind::None;
    std::vector<LocalSet> localSets; // "setLocal <name> <value>": what a press does to the screen's "local" values
    std::string action; // buttons: action to fire, input widgets: action fired on change ("changed" if empty)
    std::string field;  // toggles/sliders/selects/lists: view model field
    f32 sliderMin = 0, sliderMax = 1, sliderStep = 0;
    std::vector<std::string> options; // select boxes: string table keys
    std::string placeholderKey;       // text input: string table key shown dimmed when empty
    u32 maxLength = 64;               // text input: max character count
    InputType inputType = InputType::Text; // "inputType text|integer|number|password"
    bool multiline = false, enterSubmits = false; // "multiline [submit]": Enter starts a line (submit: Shift+Enter does, Enter submits)
    u32 minLength = 0;                // text input: fewer characters are "on invalid", and Enter does nothing
    f32 inputMin = -1e9f, inputMax = 1e9f; // "inputRange <min> <max>": the same for a number outside
    std::string inputAction;          // "inputAction <action>": fired each time typing changes the text
    std::vector<std::pair<Gesture, std::string>> gestures; // gesture -> action
    std::vector<Sound> sounds;        // "sound <press|focus|change|open|close|refuse> <event|none>"
    bool repeat = false;              // "repeat [<delay> <interval>]": a held button fires again and again
    f32 repeatDelay = 0.4f, repeatEvery = 0.1f;
    f32 scrollSmooth = 0.0f;          // "scrollSmooth [seconds]": the wheel glides to where it scrolls
    bool scrollBounce = false;        // "scrollBounce": a finger can pull past the ends, it springs back
    ScrollSnap scrollSnap = ScrollSnap::None;
    f32 snapSize = 0.0f;
    std::string refreshAction;        // "refresh <action>": pulling the start of a scrollBounce area far and letting go
    std::string pageField;            // "pageField <field>": the page (from 0) a scroll area is on, both ways: writing it scrolls there
    WhenRule pick;                    // "radio <field> <value|row>": what a press writes; checked while the field has it
    bool pickRow = false;             // the value is the row's number in its list
    f32 stepBy = 1.0f, stepMin = -1e9f, stepMax = 1e9f; // "step <field> <amount> [<min> <max>] [wrap]"
    bool stepWraps = false;
    std::string fieldY;               // "pad <field x> <field y>": a point dragged in a box
    f32 padRange[4] = {0, 1, 0, 1};   // "padRange <left> <right> <top> <bottom>"
    std::string keyText, keyShifted;  // "typeKey <text> [with shift]": a key of an on-screen keyboard, for the text input being typed in
    std::string opens;                // "opens <frame> [side] [alt]": a press (alt: the right button) shows that frame as a popup
    PopupSide opensAt = PopupSide::Below;
    bool opensAlt = false;
    bool closes = false, closesAll = false; // "closes [all]": a press closes the popup it is in
    bool popup = false;               // "popup": only shows when opened (System::openPopup; a frame some "opens" names is one anyway)
    bool modal = false;               // "modal [color]": a popup that a press outside doesn't close; the color covers what is behind it
    ColorValue shade;
    bool radialPick = false;          // "radialPick": the pointer or stick chooses among the children by its direction from the middle
    bool scrollHorizontal = false;
    std::string label, hint;  // "label", "hint" (strings key or text): what a screen reader says for it
    std::string value;        // "value" (the same): said as its value instead of the widget's own ("85 cm", what two arrows choose), again when it changes
    AccessRole role = AccessRole::None; // "role": other than its widget's
    bool unread = false;      // "unread": a screen reader passes over it and what is in it
    bool live = false, liveNow = false; // "live [now]": said when it changes
    enum class MirrorMode : u8 { Follow, Off, Picture } mirror = MirrorMode::Follow; // "mirror off|picture"
    bool ownTextSize = false; // "textScale off"
    bool keepMotion = false;  // "keepMotion": moves with reduced motion too
    ListView view;            // on a list: which rows show, and in what order
    RowFor rowFor = RowFor::Row; // on a child of a list: the rows it is the template of
    WhenRule rowWhen;            // RowFor::When
    f32 leaveTime = 0.0f, leaveShift[2] = {}; // "leave": a row that went away fades this long, moving by this much
    bool virtualRows = false; // "virtual" on a list in a scroll area: only the rows in view are made. Rows of a column may have any height
    bool folds = false;       // "folds": a press folds the rows below its row away, or shows them again ("foldBy")
    std::string sizes;        // "resizes <group> [<min> <max> [<field>]]": dragged sideways it sets the width of a "sameWidth" group
    f32 sizeMin = 20.0f, sizeMax = 1e9f;
    bool focusGroup = false;  // "focusGroup": directions stay in it while they can, coming back goes to where the focus was, Tab passes it as one
    std::string tooltip, tooltipKey; // "tooltip <frame> [strings key or text]": that frame shows by the node while it is pointed at or focused
    std::string dragGroup, dragField; // "drag <group> [field]": can be carried to a "drop" node of the group (while the field holds)
    std::string dropGroup, dropAction; // "drop <group> <action>"
    bool slot = false;        // "slot [name]": in a component, where the children written inside a "use" block go
    std::string slotName;
    std::string into;         // "into <slot>": which of the component's slots a child of a "use" block goes to (none: the one without a name)
    bool thumb = false;       // "thumb [widget name]": this node is the thumb of a slider or of a scroll area's bar
    std::string thumbOf;      // that widget's node name (empty: the nearest ancestor that is a slider or scroll area)
    std::string focusNext[4]; // node names to go to for up, down, left, right (nearest if empty)
};

// "style <name>" ... "end" (above): the property lines in file order, "style a b" among them naming the styles it builds on
struct Style {
    std::string name;
    std::vector<std::string> lines;
};

// "param <name> [default]" above a component's board; the body writes @name where the value goes and the user of the component gives it
// with "with <name> <value>" lines right after its "use" line
struct Param {
    std::string name, value; // value: the default
    bool required = false;   // no default
};

// "local <name> <value>" above the board: a value of the screen itself (an open tab, a fold), kept by the runtime. Bindings and
// widgets use it like a view model field; the view model's own field of that name comes first
struct LocalValue {
    std::string name;
    WhenValue kind = WhenValue::Number;
    f64 number = 0; // Bool: 0 or 1
    std::string text;
};

// "machine <name>" ... "end" above the board: named states a screen is in, one at a time. Lines:
//   state <name> [<action>]                       the first one is where it starts; the action is fired on the way in
//   go <from|any> <to> on <action>                when a node of the screen or System::trigger fires the action
//   go <from|any> <to> when {field} [<op> <value>]
//   go <from|any> <to> after <seconds>
// {machine.<name>} is the state's name: "when {machine.door} == open play swing"
struct MachineStep {
    i32 from = -1; // -1: any other state
    u32 to = 0;
    std::string action;
    bool hasWhen = false;
    WhenRule when;
    f32 after = -1.0f;
};
struct Machine {
    std::string name;
    std::vector<std::string> states, enter; // enter: the action fired on the way in (empty: none)
    std::vector<MachineStep> steps;
};

struct Document {
    std::vector<LocalValue> locals;
    std::vector<Machine> machines; // this file's own, then those of the components it uses
    std::string path;     // relative to assets
    bool exported = false; // exported by the Penpot plugin (not edited by hand)
    f32 boardW = 1920, boardH = 1080;
    std::string backAction; // action fired by back (ui.back) input
    std::string firstFocus; // name of the node to focus first
    bool navigation = false; // keyboard/gamepad move between widgets (menus). Off for HUDs (so they don't take movement keys)
    std::vector<Node> nodes; // depth first, [0] = board
    std::vector<Style> styles; // this file's own (not a component's, not the theme's)
    std::vector<Param> params; // this file's own "param" lines
    std::vector<Animation> animations; // this file's own, then those of the components it uses that it does not name itself
    bool hasAt = false; // some node has "at" lines
    std::vector<std::string> errors;
};

// What starts to move when a screen opens, for a timeline over several nodes: every node with a "play" line of its own, in the order of the file
struct PlayStep {
    u32 node = 0;     // in Document::nodes
    std::string animation;
    bool shared = false;  // it is the theme's
    f32 wait = 0.0f;      // "playDelay", with what a node behind others waits longer (of a list: the first row's)
    f32 begins = 0.0f;    // and the animation's own "delay"
    f32 seconds = 0.0f;   // until it is over; of one that goes on forever: one time there (and back)
    bool ends = false;
};
std::vector<PlayStep> playSteps(const Document& doc, const std::vector<Animation>& theme);
f32 playLength(const std::vector<PlayStep>& steps); // when the last one is over, or has been there once

// A named resource of the theme: "paint name <fill arguments>", "shadow name <dx dy blur spread color>" (the same name again adds
// another shadow), "font name <file>", "image name <assets path>". A node writes "fill $name", "shadow $name", "font $name" or
// "src $name"; they are replaced by their lines when reading
struct Resource {
    std::string kind; // paint, shadow, font, image
    std::string name;
    std::vector<std::string> args;
};

// Theme (assets/ui/theme.ui): "color name #RRGGBBAA", "number name value", resources, "style name" ... "end". Color tokens are
// resolved when drawing, number tokens ($name), resources and styles when reading
struct MapEntry {
    std::string name, value, result; // "map <name> <value> <result>": a text "{field:map <name>}" shows the strings key (or text) of the value
};

// "prompt <input> <picture or text>": how "<action:name>" in a text shows an input (Host::actionInputs), "prompt pad.A ui/prompts/a.png".
// Without a line the input's name is drawn as a keycap
struct Prompt {
    std::string input, value;
};

// "fonts <language> <file> [<file> ...]": which fonts a language looks in, in this order, for letters the text's own font doesn't have; the first one
// is also the font of texts without a "font" line. The files without a line of the language come after them. "fonts zh-TW" goes before "fonts zh"
struct FontOrder {
    std::string language;
    std::vector<std::string> files; // names in assets/fonts, without the extension
};

struct Theme {
    std::vector<Prompt> prompts;
    std::vector<Sound> sounds; // of every widget and popup without a line of its own; open and close also of screens with "navigation"
    std::vector<FontOrder> fonts;
    const std::vector<std::string>* fontsOf(const std::string& language) const; // nullptr: it has no line
    std::vector<std::pair<std::string, u32>> colors;
    std::vector<MapEntry> maps;
    std::vector<std::pair<std::string, f32>> numbers;
    std::vector<Resource> resources;
    std::vector<Animation> animations;
    std::vector<Style> styles;
    std::vector<std::string> variants; // the names its "variant" lines have
    u32 color(const ColorValue& c, u32 fallback = 0xFFFFFFFFu) const;
    bool number(const std::string& name, f32& out) const;
};
inline constexpr const char* kThemeFile = "ui/theme.ui"; // relative to assets
// variants: whose "variant <name> ..." lines count, a later one over an earlier one. System also gives the language's ("variant ja font title ...")
bool loadTheme(Theme& out, Host& host, std::vector<std::string>* errors = nullptr, const std::vector<std::string>& variants = {});

// Reads a .ui at a path relative to assets (use rereads that file and inserts it as a subtree). Even on failure uses what was read and puts line numbers in errors.
bool loadDocument(const std::string& assetPath, Document& out, Host& host, const Theme* theme = nullptr);
bool parseDocument(const std::string& text, const std::string& assetPath, Document& out, Host& host, const Theme* theme = nullptr);

// The property lines a node ends up with from its own lines ("style a b" among them): the styles' lines, then its own, a later
// layer replacing the earlier ones. local: the file's own styles. Unknown names and styles that build on themselves are
// reported in errors and skipped
std::vector<std::string> expandStyles(const std::vector<std::string>& lines, const std::vector<Style>& local, const Theme* theme,
                                      std::vector<std::string>* errors = nullptr);

// What a property line sets: of two lines with the same key the later one counts ("fill", "on hover fill", "text" for key and content)
std::string lineKey(const std::string& line);

// Applies one property line to a node (state overrides use this function too). false for unknown properties
bool applyProperty(Node& node, const std::string& line, const Theme* theme, std::string* error = nullptr);

// The node as its "at" lines make it on a display like this
Node applyAtRules(const Node& base, const ScreenShape& shape, const Theme* theme);

} // namespace mkui
