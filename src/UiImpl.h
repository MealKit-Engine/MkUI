#pragma once

// Inside the runtime (not for users of mkui): what the files behind mkui/Ui.h share. src/Ui.cpp has System's functions and a frame's course;
// each part of System::Impl is in the file named above its declarations.

#include "mkui/Ui.h"

#include "mkui/Atlas.h"
#include "mkui/Document.h"
#include "mkui/Locale.h"
#include "mkui/Text.h"
#include "mkui/Vector.h"

#include <unordered_map>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <functional>
#include <sstream>
#include <string_view>
#include <utility>

namespace mkui {
namespace parts { // src/UiParts.cpp

inline constexpr f64 kReloadSeconds = 0.25;
inline constexpr f32 kScrollStep = 60.0f;   // one wheel notch (logical units)
inline constexpr f32 kDragStart = 10.0f;    // a finger moving this far (logical units) along a scroll area starts scrolling it
inline constexpr f32 kTouchHold = 0.35f;    // a finger resting this long (seconds) on a "drag" node inside a scroll area picks it up
inline constexpr f32 kLongPress = 0.5f;     // seconds a press is held still for "gesture long"
inline constexpr f32 kSwipe = 60.0f;        // logical units a quick stroke goes at least for a swipe
inline constexpr f64 kDoublePress = 0.35;   // seconds between the presses of a double one
inline constexpr f32 kRefreshPull = 70.0f;  // logical units past the start of an area a "refresh" needs
inline constexpr f32 kTipDelay = 0.4f;      // pointing at a node this long shows its tooltip
inline constexpr f32 kDegToRad = 0.01745329252f;

struct Rect {
    f32 x = 0, y = 0, w = 0, h = 0;
    bool contains(f32 px, f32 py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

// ---------------------------------------------------------------- Colors

u32 lerpColor(u32 a, u32 b, f32 t);

// The widest text outline the glyph atlas holds: its SDF padding (kSdfPadding baked px) less a margin, per em
inline constexpr f32 kMaxOutlineEm = static_cast<f32>(kSdfPadding) * 0.9f / kBakePixels;

inline u32 withAlpha(u32 c, f32 opacity) {
    const f32 a = static_cast<f32>(c >> 24) * std::clamp(opacity, 0.0f, 1.0f);
    return (c & 0x00FFFFFFu) | (static_cast<u32>(std::lround(a)) << 24);
}

// Component-wise product (colour by colour, alpha by alpha)
inline u32 mulColor(u32 a, u32 b) {
    u32 out = 0;
    for (int i = 0; i < 4; ++i) out |= ((((a >> (i * 8)) & 0xFF) * ((b >> (i * 8)) & 0xFF) + 127) / 255) << (i * 8);
    return out;
}

// An image's gradientField: "<position> <#rrggbb[aa]> ..." sorted by position (tokens that don't parse are skipped)
struct GradientStop {
    f32 pos = 0.0f;
    u32 color = 0xFFFFFFFFu;
};
std::vector<GradientStop> parseGradient(const std::string& text);
u32 gradientAt(const std::vector<GradientStop>& g, f32 p);

// ---------------------------------------------------------------- Text being edited (UTF-8, byte offsets)

inline bool continues(char c) { return (static_cast<u8>(c) & 0xC0) == 0x80; }
inline size_t onCharacter(const std::string& s, size_t at) {
    at = std::min(at, s.size());
    while (at > 0 && at < s.size() && continues(s[at])) --at;
    return at;
}
u32 characterAt(const std::string& s, size_t at);
// Belongs to the letter before it: combining marks, variation selectors, the emoji joiner
inline bool joins(u32 cp) { return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200D || (cp >= 0x3099 && cp <= 0x309A); }
inline size_t nextCharacter(const std::string& s, size_t at) {
    if (at >= s.size()) return s.size();
    do {
        ++at;
        while (at < s.size() && continues(s[at])) ++at;
    } while (at < s.size() && joins(characterAt(s, at)));
    return at;
}
inline size_t previousCharacter(const std::string& s, size_t at) {
    if (at == 0) return 0;
    do {
        --at;
        while (at > 0 && continues(s[at])) --at;
    } while (at > 0 && joins(characterAt(s, at)));
    return at;
}
inline int wordClass(u32 cp) { // 0 space, 1 punctuation, 2 letters
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == 0x3000) return 0;
    const bool letter = cp >= 0x80 || (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '_';
    return letter ? 2 : 1;
}
inline size_t wordStart(const std::string& s, size_t at, bool overSpaces) {
    while (overSpaces && at > 0 && wordClass(characterAt(s, previousCharacter(s, at))) == 0) at = previousCharacter(s, at);
    if (at == 0) return 0;
    const int kind = wordClass(characterAt(s, previousCharacter(s, at)));
    while (at > 0 && wordClass(characterAt(s, previousCharacter(s, at))) == kind) at = previousCharacter(s, at);
    return at;
}
inline size_t wordEnd(const std::string& s, size_t at, bool overSpaces) {
    while (overSpaces && at < s.size() && wordClass(characterAt(s, at)) == 0) at = nextCharacter(s, at);
    if (at >= s.size()) return s.size();
    const int kind = wordClass(characterAt(s, at));
    while (at < s.size() && wordClass(characterAt(s, at)) == kind) at = nextCharacter(s, at);
    return at;
}
inline u32 countCharacters(const char* text, size_t bytes) {
    u32 n = 0;
    for (size_t i = 0; i < bytes; ++i) n += continues(text[i]) ? 0u : 1u;
    return n;
}
inline size_t byteOf(const std::string& s, u32 character) {
    size_t at = 0;
    for (; character > 0 && at < s.size(); --character) {
        ++at;
        while (at < s.size() && continues(s[at])) ++at;
    }
    return at;
}

// A typed number that is whole and finite
inline bool readNumber(const std::string& text, f64& out) {
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && *end == '\0' && std::isfinite(out);
}
// The text may be submitted
inline bool allowedText(const std::string& text, const Node& d, InputType type) {
    if (utf8Length(text) < d.minLength) return false;
    if (text.empty() || (type != InputType::Integer && type != InputType::Number)) return true;
    f64 number = 0;
    return readNumber(text, number) && number >= d.inputMin && number <= d.inputMax;
}

// ---------------------------------------------------------------- Screens

struct Particle { // "particles": where it is from the node's corner, and how old
    f32 x = 0, y = 0, vx = 0, vy = 0, age = 0, life = 1, angle = 0, spin = 0;
};

struct RNode {
    u32 src = 0;
    i32 parent = -1;
    u32 end = 0;
    i32 listIndex = -1;
    Model item; // list item (bindings look here first)
    Rect rect;  // logical units (relative to the board)
    bool visible = true;
    bool disabled = false, checked = false;
    f32 mix[static_cast<int>(State::Count)] = {}; // raw progress of each state (moved by dt / (delay + time)); the curve is applied when drawing
    std::string playing; // the animation this node plays now (empty: none) and for how long
    f32 animTime = 0.0f;
    bool stateInit = false; // the show/hide progress has been set for this node
    bool wasWanted = true;  // "visible" asked for the node last frame
    f32 typeTime = 0.0f;    // "typewriter": since its text began, and whether all of it is there
    bool typeDone = false;
    std::vector<Particle> particles;
    f32 particleDue = 0.0f;  // not yet one more
    u32 particleSeed = 0;
    bool burstDone = false;  // "particleBurst", since it showed
    std::vector<f32> propMix; // [property * State::Count + state]: only for nodes with per-property transitions
    std::string text; // text with bindings resolved
    bool placeholder = false; // the text input is empty and shows placeholder text
    Shaped shaped;
    f32 shapedWidth = -2.0f; // lines were broken at this width
    f32 shapedHeight = -2.0f; // and, with "autoSize", fitted to this height
    std::string shapedText;
    f32 shapedSize = 0.0f; // font size from fontSizeField when shaped (0 = the node's)
    f32 scroll = 0.0f, contentExtent = 0.0f;
    f32 scrollTarget = 0.0f, scrollSpeed = 0.0f; // where it glides to (gliding); units per second after a finger let go
    bool gliding = false, settling = false;      // settling: still has to come to rest (scrollSnap)
    bool draggable = false; // "drag" and its field holds
    f32 mapTurn = 0.0f;     // a "mapSize" node turns with its map
    i32 page = -1;          // "pageField": the page the field and the scroll position last agreed on
    struct Motion { // what moves between frames besides animations
        f32 wait = 0.0f;                  // before the show look starts to go ("playDelay")
        f32 x = 0, y = 0;                 // place in the parent ("moveTransition")
        f32 shiftX = 0, shiftY = 0, age = 1.0f; // where it came from, and how much of the way is done
        bool placed = false;
        struct Count { // a number of a "countUp" text
            f64 from = 0, to = 0, shown = 0;
            f32 age = 1.0f;
        };
        std::vector<Count> counts;
    } motion;
    u64 rowKey = 0;            // of the row it is in ("rowKey")
    i32 place = -1;            // of the row it is in, among the shown ones
    u8 fold = 0;               // Fold of the row it is in
    u32 rowsAt = 0, rowsCount = 0; // a list with a view: its part of Screen::rows
    u32 virtualFirst = 0, virtualTotal = 0; // a "virtual" list: the item its first row shows, and how many items there are
    f32 turnBy = 0.0f;    // "turnField", as last drawn
    struct ShownAt { // how the node was last drawn about its pivot, for the pointer: its lines, its states and its animation, but not what
        bool known = false, moves = false; // the pointer itself does to it (movedByPointer): it would slip away from under it
        bool away = false;                 // "backHidden" and seen from behind: neither it nor what is in it was drawn
        f32 m[4] = {1.0f, 0.0f, 0.0f, 1.0f}, x = 0.0f, y = 0.0f;
    } shownAt;
    std::string shownImage; // "src {field}": the last picture that was drawn, shown while the next one loads
    bool pointerPlays = false; // "playing" comes from such a state
    bool flipped = false; // shows mirrored (setMirrored, and no "mirror off" on or around it)
    i32 thumbTarget = -2; // thumb nodes: the slider or scroll area it follows (-2 not looked up yet, -1 none)
};

// A node that stays the same one while list rows are made anew
struct NodeKey {
    ScreenId screen = kNoScreen;
    u32 src = 0xFFFFFFFFu;
    i32 listIndex = -1;
    explicit operator bool() const { return screen != kNoScreen; }
    bool operator==(const NodeKey&) const = default;
};

enum class Fold : u8 { None, Leaf, Open, Closed }; // a row of a "foldBy" list: whether rows below it are its own, and shown

struct RowView { // one row a list shows
    static constexpr u32 kNoItem = 0xFFFFFFFFu;
    u32 index = 0; // in the array (kNoItem: the "rowFor empty" node)
    u32 src = 0;   // the template's doc node
    u64 key = 0;   // "rowKey" (0: told by its index)
    Fold fold = Fold::None;
    bool operator==(const RowView&) const = default;
};

struct Leaving { // a row that went away, as it was last drawn
    u32 listSrc = 0;
    i32 listIndex = -1;
    u32 src = 0;
    f32 x = 0, y = 0, age = 0; // where its list was, pixels; seconds
    std::vector<Quad> quads, masks; // a mask number is one of these masks
    std::vector<u8> own;            // per mask: it is in the row, so it moves with it
};

struct RowWindow { // the rows a "virtual" list has now
    u32 src = 0;
    i32 listIndex = -1; // of the list node itself (a list in a list row)
    u32 first = 0, count = 0;
};

struct LocalState { // a "local" value
    std::string name;
    ValueKind kind = ValueKind::Float;
    f32 number = 0.0f;
    bool on = false;
    std::string text;
    Value value() {
        Value v;
        v.kind = kind;
        v.size = kind == ValueKind::Bool ? 1 : kind == ValueKind::Float ? 4 : static_cast<u32>(sizeof(text));
        v.data = kind == ValueKind::Bool ? static_cast<void*>(&on) : kind == ValueKind::Float ? static_cast<void*>(&number) : static_cast<void*>(&text);
        return v;
    }
};
struct MachineRun {
    std::string field, state; // "machine.<name>", the state's name
    u32 at = 0;
    f32 time = 0.0f; // in this state
};

struct Popup { // an open one
    NodeKey owner;    // the node it belongs to (none: opened by the game, in the middle)
    u32 src = 0;      // its frame's doc node
    PopupSide side = PopupSide::Below;
    f32 x = 0, y = 0; // the pointer when it opened, logical units
    bool fresh = true;   // not laid out yet
    bool focuses = false; // opened with the keyboard/gamepad: the focus goes into it
    bool leaving = false; // closed, its "on hide" look runs
    bool preview = false; // the editor's
    i32 node = -1;    // this layout
};
struct WidthGroup {
    std::string name;
    f32 used = 0, now = 0;
    f32 set = 0; // by a "resizes" handle (0: as wide as its widest)
};
// A "virtual" list whose rows have heights of their own: what was measured, and where each row starts
struct RowSizes {
    u32 src = 0;
    i32 listIndex = -1;
    f32 width = -1.0f;                 // they were measured for
    std::unordered_map<u64, f32> known; // by row, with its margins
    f64 sum = 0;                       // of known
    size_t guessedAt = 0;              // rows known when guess was made
    f32 guess = 0;                     // for the others
    u32 build = 0;                     // Screen::builds the starts are of
    std::vector<f32> starts;           // one more than there are rows
    std::vector<u64> rows;             // which row is where
    f32 lead = 0;                      // where the first starts in the scroll area, unscrolled
    bool placed = false;
};
struct FocusMemory { // of a "focusGroup"
    NodeKey group, last;
};

struct Screen {
    std::vector<Popup> popups;       // the last on top
    std::vector<WidthGroup> widths;  // "sameWidth"
    std::vector<RowSizes> rowSizes;
    std::vector<u8> ownHeights;      // doc nodes: a virtual list whose rows are measured
    bool again = false;              // the layout found out something that changes it
    struct Folded {
        u32 src = 0;
        i32 listIndex = -1;
        u64 row = 0;
        bool operator==(const Folded&) const = default;
    };
    std::vector<Folded> folded;      // rows that are not as "foldBy" starts them
    std::vector<FocusMemory> memories;
    std::vector<LocalState> locals;
    std::vector<MachineRun> machines;    // parallel to Document::machines
    std::vector<std::string> triggers;   // for the machines at the next update
    ScreenId id = kNoScreen;
    i32 layer = 0;
    bool worldTemplate = false;
    bool panel = false;     // drawn with drawPanel: the pointer comes from a ray
    bool pointed = false;   // it is on the panel: pointX, pointY, logical units as shown
    f32 pointX = 0, pointY = 0, density = 0;
    bool hasLeave = false;  // some row has a "leave" line
    bool closing = false; // closed while "on hide" looks run: drawn but takes no input, removed when they are done
    bool fresh = true; // hasn't gone through update since opening: ui.* actions are from the opening frame, so they aren't taken (so opening with Esc doesn't close with the same Esc)
    std::string path;
    u64 fileTime = 0;
    bool hasDraft = false; // editor: doc comes from draft, not the file
    i32 previewNode = -1;  // editor: this doc node shows previewState
    State previewState = State::Normal;
    std::string draft;
    Document doc;
    std::vector<Node> baseNodes; // doc.nodes before their "at" lines (empty without any)
    f32 baseW = 1920, baseH = 1080;
    std::vector<u8> atHeld;      // which "at" rules hold now, in node order
    std::vector<u8> isTip;       // doc nodes some "tooltip" line names: only shown as one
    std::vector<std::pair<u32, Model>> tipItems; // rebuild: the row an open popup or tooltip frame shows for
    std::vector<u8> isVirtual;   // doc nodes: a list whose rows out of view aren't made
    std::vector<RowWindow> windows;
    NodeKey lostFocus;           // the focused row scrolled out of a virtual list: the next move goes on from it
    i32 tip = -1, tipOwner = -1; // this frame: the tooltip frame shown and the node it is for
    f32 safe[4] = {};            // logical units covered at the top, right, bottom, left
    i32 previewAnimNode = -1;    // editor timeline
    std::string previewAnim;
    f32 previewAnimTime = 0.0f;
    f32 previewClock = -1.0f;    // editor timeline over the whole screen
    std::vector<std::array<Visual, static_cast<size_t>(State::Count)>> stateVisuals; // nodes with states: drawing values per state
    std::vector<i32> stateIndex; // doc node → stateVisuals index (-1 none)
    Model vm;
    std::vector<RNode> nodes;
    std::vector<u32> listCounts; // re-expanded when list counts change
    std::vector<u8> hasView;     // doc nodes: a list that sorts, filters, groups or has several row templates
    std::vector<RowView> rows;   // of those lists, one after the other (RNode::rowsAt)
    std::vector<Leaving> leaving;
    u32 builds = 0, drawnBuild = 0; // times nodes was made, and at the last render
    size_t quadFrom = 0, quadTo = 0; // its quads of the last render
    bool rebuild = true;
    bool mirrored = false; // at the last layout
    std::vector<std::pair<NodeKey, std::string>> said; // the last text of "live" nodes
    bool bends = false; // some node can be drawn away from its box: points go through toLocal
    std::vector<std::string> bindingErrors;
    i32 focus = -1, hover = -1, pressed = -1;
    i32 editing = -1; // text input node being typed into
    i32 player = -1;  // whose navigation it takes (-1: everyone's)
    bool hasPart = false;
    Viewport part;    // the part of the display it is laid out in
    f32 rootW = 1920, rootH = 1080, scale = 1, originX = 0, originY = 0;
};

using Clock = std::chrono::steady_clock;
inline f32 milliseconds(Clock::time_point from) { return std::chrono::duration<f32, std::milli>(Clock::now() - from).count(); }

struct WorldDraw {
    ScreenId screen;
    f32 x, y, z;
    Model vm;
    TagOptions options;
    f32 depth = 0; // clip w
    u32 view = 0;  // setTagView
};
struct PanelCall {
    ScreenId screen;
    Panel panel;
    Model vm;
    f32 depth = 0;
};

inline f32 dot3(const f32 a[3], const f32 b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void unit3(f32 v[3]) {
    const f32 length = std::sqrt(dot3(v, v));
    for (int i = 0; i < 3; ++i) v[i] = length > 1e-12f ? v[i] / length : 0.0f;
}
inline void cross3(const f32 a[3], const f32 b[3], f32 out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1], out[1] = a[2] * b[0] - a[0] * b[2], out[2] = a[0] * b[1] - a[1] * b[0];
}
bool invert4(const f32 in[4][4], f64 out[4][4]); // Gauss-Jordan

// Where a ray meets the plane (or the bend) of a panel, in logical units from its top left corner. bounds: only on the panel itself
bool meetPanel(const PanelDraw& p, const f32 origin[3], const f32 direction[3], bool bounds, f32& x, f32& y, f32& t);

bool truthy(const Value& v);

f64 numberOf(const Value& v);

// Screens by layer, the ones opened earlier first (they are nearly in order and few: no buffer as std::stable_sort takes)
inline void sortByLayer(std::vector<Screen*>& order, bool topFirst) {
    for (size_t i = 1; i < order.size(); ++i)
        for (size_t k = i; k > 0 && (topFirst ? order[k]->layer > order[k - 1]->layer : order[k]->layer < order[k - 1]->layer); --k) std::swap(order[k], order[k - 1]);
}

void writeNumber(const Value& v, f64 value);

// The order of two texts, not minding the case of Latin letters
inline int compareNoCase(const std::string& a, const std::string& b) {
    const auto lower = [](char c) { return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c); };
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        if (lower(a[i]) != lower(b[i])) return lower(a[i]) < lower(b[i]) ? -1 : 1;
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

// The digits at the end of a format name ("n2"), else none
int digitsAfter(std::string_view spec, size_t at, int none);

// Formats: none, n (thousands), n1/f1 (decimal places), +n (with its sign), short (1.2K), pad3 (007), pct/pct1 (0..1 → %), time (min:sec),
// hours (h:mm:ss), date, clock, datetime and "date <pattern>" (seconds since 1970), "plural one=..;other=..", "select word=..;other=..".
// Appends without temporary strings
void appendValue(std::string& out, const Value& v, std::string_view spec, const Binder& binder, const Locale& locale);

// Drawing values of one node this frame: a Visual with theme colors resolved, blended between states.
// Plain values plus a pointer to the shadow list, so drawing copies no strings or vectors
struct Look {
    PaintKind fill = PaintKind::None;
    u32 fill0 = 0, fill1 = 0;
    f32 gradient[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    f32 strokeWidth = 0.0f;
    u32 strokeColor = 0;
    f32 radii[4] = {};
    f32 opacity = 1.0f;
    f32 brightness = 0.0f;
    u32 textColor = 0xFFFFFFFFu, tint = 0xFFFFFFFFu;
    const std::vector<Shadow>* shadows = nullptr;
    // Animations only
    f32 moveX = 0.0f, moveY = 0.0f, scale = 1.0f, turn = 0.0f;
    f32 sweep = 1.0f;
    // A fill of more colors than a quad holds (else null), and the one it is turning into, drawn over it
    const Paint* paint = nullptr;
    const Paint* over = nullptr;
    f32 overMix = 0.0f;
    const std::vector<Shadow>* inner = nullptr;
    StrokeSide side = StrokeSide::Inside;
    f32 dash[2] = {}, dashSpeed = 0.0f, blur = 0.0f, layerBlur = 0.0f;
    f32 spin = 0.0f, zoom[2] = {1.0f, 1.0f}, shift[2] = {}, lean = 0.0f, tilt[2] = {}; // Visual: turn, zoom, shift, lean, tilt

    void solid(u32 color) { fill = PaintKind::Solid, fill0 = color, fill1 = 0, paint = over = nullptr; }
};

// x' = m[0] x + m[2] y, y' = m[1] x + m[3] y: zoomed, tilted, slanted, then turned. false: it changes nothing
inline bool linearOf(f32 turn, f32 lean, f32 tiltX, f32 tiltY, f32 zoomX, f32 zoomY, f32 m[4]) {
    const bool changes = turn != 0.0f || lean != 0.0f || tiltX != 0.0f || tiltY != 0.0f || zoomX != zoomY;
    constexpr f32 kRad = 3.14159265358979f / 180.0f;
    const f32 co = std::cos(turn * kRad), si = std::sin(turn * kRad), slant = std::tan(lean * kRad);
    const f32 sx = zoomX * std::cos(tiltY * kRad), sy = zoomY * std::cos(tiltX * kRad); // seen from far away: no perspective
    m[0] = co * sx, m[1] = si * sx, m[2] = (-co * slant - si) * sy, m[3] = (-si * slant + co) * sy;
    return changes;
}

// The box on the screen a quad can draw in, within its clip: x0 y0 x1 y1
void quadBounds(const Quad& q, f32 out[4]);
// Puts a quad through a linear map about (px, py). Any such map is a stretch, a shear and a turn, which a quad has
void bend(Quad& q, const f32 m[4], f32 px, f32 py);

inline bool samePaint(const Paint& a, const Paint& b) {
    if (a.kind != b.kind || a.stops.size() != b.stops.size() || std::memcmp(a.p, b.p, sizeof(a.p)) != 0) return false;
    for (size_t i = 0; i < a.stops.size(); ++i)
        if (a.stops[i].at != b.stops[i].at || a.stops[i].color.rgba != b.stops[i].color.rgba) return false;
    return a.c0.rgba == b.c0.rgba && a.c1.rgba == b.c1.rgba;
}

VectorPaint vectorPaint(const Paint& p); // colors are resolved
inline u64 paintKey(const Paint& p, u64 seed) {
    seed = hashBytes(&p.kind, sizeof(p.kind), hashBytes(p.p, sizeof(p.p), seed));
    seed = hashBytes(&p.c0.rgba, 4, hashBytes(&p.c1.rgba, 4, seed));
    for (const PaintStop& s : p.stops) seed = hashBytes(&s.at, 4, hashBytes(&s.color.rgba, 4, seed));
    return seed;
}

inline const Animation* findAnimation(const std::vector<Animation>& own, const std::vector<Animation>& theme, const std::string& name) {
    for (const Animation& a : own)
        if (a.name == name) return &a;
    for (const Animation& a : theme)
        if (a.name == name) return &a;
    return nullptr;
}

// An animation's values at its time, over the node's look
void applyAnimation(Look& v, const Animation& a, f32 t, const Theme& theme);

// The point is inside a box with these corner radii
inline bool insideRound(const Rect& r, const f32 radii[4], f32 x, f32 y) {
    if (!r.contains(x, y)) return false;
    const f32 px = x - r.x - r.w * 0.5f, py = y - r.y - r.h * 0.5f;
    const f32 corner = std::min(px > 0.0f ? (py > 0.0f ? radii[2] : radii[1]) : (py > 0.0f ? radii[3] : radii[0]), std::min(r.w, r.h) * 0.5f);
    const f32 dx = std::fabs(px) - r.w * 0.5f + corner, dy = std::fabs(py) - r.h * 0.5f + corner;
    return dx <= 0.0f || dy <= 0.0f || dx * dx + dy * dy <= corner * corner;
}

// What a keycap says for an input the theme has no picture or text for
std::string_view inputLabel(std::string_view input);

// The transition of one property of a node: its own rule, or the node's general one
TransitionRule ruleOf(const Node& d, u32 prop);

inline bool movesPoints(const Node& d) {
    const Visual& v = d.visual;
    return v.turn != 0.0f || !d.turnField.empty() || d.mapSize[0] > 0.0f || (v.lean != 0.0f && d.kind != NodeKind::Text) || v.tilt[0] != 0.0f || v.tilt[1] != 0.0f || v.zoom[0] != 1.0f || v.zoom[1] != 1.0f ||
           v.shift[0] != 0.0f || v.shift[1] != 0.0f;
}

// The pointer (or the focus it takes along) puts a node into these states, and takes it out by leaving
inline bool movedByPointer(State s) { return s == State::Hover || s == State::Pressed || s == State::Focus || s == State::Dragged || s == State::Drop; }
inline bool sameMove(const Visual& a, const Visual& b) {
    return a.turn == b.turn && a.lean == b.lean && std::equal(a.zoom, a.zoom + 2, b.zoom) && std::equal(a.shift, a.shift + 2, b.shift) && std::equal(a.tilt, a.tilt + 2, b.tilt);
}

Look lookOf(const Visual& v);

// mask: bit p blends the property kTransitionPropNames[p] (fill, stroke, radius, shadow, opacity, brightness, color, tint, transform)
void lerpLook(Look& a, const Visual& b, f32 t, u32 mask = (1u << kTransitionProps) - 1u);

// Theme tokens to real colors (before state blending)
void resolveVisual(Visual& v, const Theme& theme);

// Layout temporaries for one tree depth. Layout handles one depth at a time down the tree, so each depth reuses its own buffers
// (no allocations once warm)
struct FlexItem {
    i32 node;
    f32 main, cross;    // size (excluding margins)
    f32 m0, m1, c0, c1; // margins: start/end (main axis), start/end (cross axis)
    bool grow, stretch;
    bool late; // measured once its width is known
    f32 minMain, maxMain;
};
struct FlexLine {
    size_t begin, end;
    f32 cross = 0;
};
struct GridItem {
    i32 node;
    u32 row, col, rowSpan, colSpan; // from 0
};
struct Scratch {
    std::vector<i32> flow;
    std::vector<FlexItem> items;
    std::vector<FlexLine> lines;
    std::vector<GridItem> grid;
    std::vector<u8> used, fixed;
    std::vector<f32> cols, rows, colStart, rowStart, colContent, rowContent;
};

} // namespace parts
using namespace parts;

struct System::Impl {
    Host& host;
    const Binder& binder;
    Atlas atlas;
    Theme theme;
    u64 themeTime = 0;
    bool themeLoaded = false;
    std::vector<Screen> screens;
    ScreenId nextId = 1;
    f32 uiScale = 1.0f;
    std::vector<Action> actions;
    std::vector<SoundCue> sounds, nextSounds; // of the last update; asked for since it ended
    f64 lastChange = -1.0;                    // when a "change" sound was last asked for
    bool wantsMouse = false, wantsKeyboard = false;
    u32 keyboardOf = 0; // bits of the players wantsKeyboard is about
    u32 confirmOf = 0;  // ... and of those whose confirm a screen would use (takesConfirm)
    struct Drag { // a finger scrolling a scroll area (FrameInput::touch)
        ScreenId screen = kNoScreen;
        i32 node = -1;
        f32 start = 0.0f, startScroll = 0.0f;
        bool active = false;
        f32 last = 0.0f, speed = 0.0f; // of the finger; the speed of the scrolling
    } drag;
    struct BarDrag { // the thumb of a scroll bar
        NodeKey thumb;
        f32 grab = 0.0f; // from the thumb's start to the pointer
    } bar;
    struct Edit { // the text input being typed in (Screen::editing)
        struct Step {
            std::string text;
            size_t caret = 0, anchor = 0;
        };
        NodeKey at;
        size_t caret = 0, anchor = 0; // bytes; the selection is between them
        std::string buffer;           // of a number field: what is typed, also while it is no number
        std::string compose;          // what the input method is composing, at the caret
        u32 composeCaret = 0;
        std::vector<Step> undo, redo;
        bool typing = false;    // the last step was typing: the next letter belongs to it
        bool selecting = false; // the pointer drags the caret
        f64 touched = 0.0;      // the caret blinks from here
        f32 wantX = -1.0f;      // the column up and down keep to
        f32 scrollX = 0.0f, scrollY = 0.0f;
        // In glyphs of the shown text
        u32 caretGlyph = 0, selectFrom = 0, selectTo = 0, composeFrom = 0, composeTo = 0;
    } edit;
    struct Press { // for gestures
        NodeKey node;
        f32 x = 0, y = 0, held = 0;
        bool done = false;
    } gesture;
    NodeKey tapped; // the node pressed last and when: a double press
    f64 tappedAt = -1.0;
    f64 clickAt = -1.0; // for text inputs: a word at the second click, everything at the third
    f32 clickX = 0, clickY = 0;
    i32 clicks = 0;
    struct Finger { // FrameInput::fingers
        u32 id = 0;
        NodeKey on;     // none: on nothing of ours
        f32 x = 0, y = 0, held = 0, repeatAt = 0;
        bool here = false, over = false, again = false;
    };
    std::vector<Finger> fingers;
    f32 sizerFrom = 0.0f, sizerWidth = 0.0f; // a "resizes" handle being dragged: where it was taken, and the width then
    bool rowFacts[2] = {};                   // "row.folded", "row.parent"
    f32 pressHeld = 0.0f, repeatAt = 0.0f; // "repeat" buttons
    u32 repeats = 0;
    struct Hold { // a direction held by a player
        i32 dir = -1;
        f32 time = 0.0f;
    };
    std::vector<Hold> holds;
    i32 actingPlayer = 0;
    struct Carry { // drag and drop
        NodeKey from;           // the pressed or carried "drag" node (none: nothing)
        std::string group;
        bool active = false;    // being carried (before: pressed, not moved yet)
        bool pad = false;       // picked up with the keyboard/gamepad: it follows the focus
        f32 startX = 0, startY = 0, x = 0, y = 0; // pointer, pixels
        f32 grabX = 0, grabY = 0; // from the node's corner to the pointer, logical units
        f32 held = 0;
        NodeKey over;           // the "drop" node it would go to
    } carry;
    NodeKey padHeld;        // the "pad" the keyboard/gamepad moves the point of
    bool keyShift = false;  // the on-screen keyboard's
    f32 pointerNowX = 0, pointerNowY = 0; // pixels
    struct Toast {
        std::string path;
        f64 seconds = 0;
        Model vm;
        i32 layer = 0;
    };
    std::vector<Toast> toasts; // waiting
    ScreenId toastScreen = kNoScreen;
    f64 toastLeft = 0;
    NodeKey tipOwner; // pointed at or focused, with a tooltip
    f32 tipTime = 0.0f;
    bool tipByFocus = false, tipShown = false;
    f32 pointerX = 0, pointerY = 0; // pixels
    bool ghost = false; // drawing the copy that follows the pointer
    f32 viewDpi = 96.0f;
    DeviceClass viewDevice = DeviceClass::Desktop;
    f32 viewSafe[4] = {}, safeMargin = 0.0f; // Viewport::safe, setSafeMargin
    std::vector<Quad> letters; // a text's shadows
    std::vector<f32> typeAt;   // when each glyph of a "typewriter" text appears
    std::vector<VectorStop> textStops; // of the "textFill" drawn now
    u16 overLink = 0, keyLink = 0;     // Shaped::links index + 1: under the pointer (of the hovered node), chosen with the keyboard (of the focused one)
    bool calm = false; // System::setReducedMotion
    f32 textScale = 1.0f;  // System::setTextScale
    bool mirrored = false; // System::setMirrored
    bool highContrast = false;
    std::vector<std::string> variants, usedVariants; // System::setThemeVariants, and with "contrast" for setHighContrast
    ColorVision vision = ColorVision::Normal;
    bool assists = false;  // System::setColorVision
    bool reader = false;   // System::setScreenReader
    std::vector<Announcement> announcements;
    NodeKey saidAt;        // the focused node that was said last, and what for
    std::string saidValue;
    ScreenId saidScreen = kNoScreen;  // whose heading was said last
    std::vector<Announcement> told;   // System::say since the last update
    Locale locale;     // System::setLocale
    // Making a list's rows
    RNode probe;       // looks fields up in a row that has no node yet
    struct RowPick { u32 index, group; };
    struct SortCell { f64 number; const std::string* text; };
    std::vector<RowPick> picks;
    std::vector<SortCell> cells;
    std::vector<u64> groupsSeen;
    std::vector<RowView> rowsNow;
    std::string needle, hay;
    std::vector<u8> stays; // rebuild: old nodes that are still there
    bool quadsWhole = false; // quads are those of the last whole frame
    std::vector<u8> bakePixels;
    static constexpr f32 kMostBaked = 1020.0f, kLeastBaked = 128.0f; // two of the largest go side by side in the atlas
    f32 bakeMost = kMostBaked; // pixels a side of what is drawn here, larger ones are stretched; halved while a frame's don't fit the atlas
    bool baking = false;       // some were drawn in this pass
    std::vector<f32> bakeCover, bakeOther;
    u32 mapped = 0;     // how many of the nodes around what is drawn now are turned, slanted or stretched
    f32 facing = 1.0f;  // -1: they show their backs
    std::vector<Quad> masks; // of this frame; they go in front of quads when it is done
    std::vector<u32> maskBoxes;
    bool masksFull = false;
    bool focusVisible = false, focusAlways = false;
    ScreenId solo = kNoScreen; // setSolo
    f64 time = 0.0, nextReload = 0.0;
    f32 viewX = 0, viewY = 0, viewW = 1, viewH = 1;
    f32 viewProj[4][4] = {};
    struct TagCamera { // split screen: the views after the first, or the first one's part
        f32 viewProj[4][4] = {};
        bool set = false, hasPart = false;
        Viewport part;
    };
    std::vector<TagCamera> tagCameras; // by view, only with setCamera(view, ...)
    u32 tagView = 0;
    std::vector<WorldDraw> world;
    FrameStats stats;
    f32 layoutNow = 0.0f; // ms, as below
    u32 rebuildsNow = 0, shapedNow = 0; // counted since the last render ended
    std::vector<PanelCall> panelCalls;
    std::vector<PanelDraw> panels;
    ScreenId panelFocus = kNoScreen;
    std::vector<Quad> quads;
    std::vector<u32> quadBoxes; // per quad, the RNode that drew it
    struct LaterTip {
        u32 index = 0;   // its RNode
        size_t list = 0; // the number of its first list
    };
    std::vector<LaterTip> laterTips; // rebind: frames of open popups and the tooltip
    u32 lastQuadCount = 0;
    f32 imageBudget = 2.0f; // ms
    u32 atlasRebuilds = 0; // atlas.rebuilds() the shaped text was made with
    // Buffers kept between frames
    std::vector<Scratch> scratch; // per tree depth
    std::vector<Screen*> order;
    std::string textBuf, pathBuf, mapKey, promptBuf, inputsBuf, actionBuf, fieldBuf, clipBuf;

    // ---- src/Ui.cpp
    Impl(Host& h, const Binder& b) : host(h), binder(b) { atlas.setHost(&host); }
    Screen* find(ScreenId id) {
        for (Screen& s : screens)
            if (s.id == id) return &s;
        return nullptr;
    }
    Scratch& scratchAt(u32 depth) { return scratch[depth]; } // sized in loadScreen (deepest node + 1)
    void warn(const std::string& message) { host.log(LogLevel::Warn, message); }
    void ensureTheme();
    void orderFonts();
    void useVariants();
    void loadScreen(Screen& s);
    static i32 docNode(const Screen& s, const std::string& name) {
        for (size_t i = 1; i < s.doc.nodes.size(); ++i)
            if (s.doc.nodes[i].name == name) return static_cast<i32>(i);
        return -1;
    }
    static void startLocals(Screen& s);
    void prepareNodes(Screen& s);
    void applyShape(Screen& s, const ScreenShape& shape);

    // ---- src/UiBind.cpp
    bool resolve(Screen& s, const RNode& n, const std::string& path, Value& v);
    // Path given as a piece of another string: goes through a kept buffer
    bool resolve(Screen& s, const RNode& n, std::string_view path, Value& v) {
        pathBuf.assign(path);
        return resolve(s, n, pathBuf, v);
    }
    void bindingError(Screen& s, const std::string& message);
    void requestImages(const Document& doc); // all it names
    void missingField(Screen& s, std::string_view path, const char* where = nullptr);
    static void advanceAnimation(RNode& n, const std::string& name, f32 dt);
    static f32 waitOf(const Screen& s, i32 index);
    void playOn(Screen& s, i32 index, const std::string& name, f32 dt);
    void enterState(Screen& s, size_t machine, u32 state);
    void runMachines(Screen& s, f32 dt);
    void setLocals(Screen& s, const Node& d);
    static std::string writtenNumber(f64 v) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%g", v);
        return buffer;
    }
    bool whenHolds(Screen& s, const RNode& n, const WhenRule& w);
    // What "hidden" and "visible <field>" ask for (not the hide blend still running)
    bool wants(Screen& s, const RNode& n, const Node& d) {
        return !d.hidden && (d.hasVisibleWhen ? whenHolds(s, n, d.visibleWhen) : d.visibleField.empty() || flag(s, n, d.visibleField));
    }
    bool flag(Screen& s, const RNode& n, const std::string& field);
    void appendOptionLabel(Screen& s, i32 index, std::string& out);
    void appendMapped(Screen& s, std::string& out, const Value& v, std::string_view mapName);
    void resolveText(Screen& s, i32 index, std::string& out);

    // ---- src/UiEdit.cpp
    static bool isNumber(const Value& v) {
        return (v.kind == ValueKind::Int || v.kind == ValueKind::UInt || v.kind == ValueKind::Float) && (!v.enumNames || v.enumNames->empty());
    }
    std::string* inputText(Screen& s, const RNode& n, const Node& d, bool editing);
    InputType inputTypeOf(Screen& s, const RNode& n, const Node& d) {
        Value v;
        if (d.inputType != InputType::Text || !resolve(s, n, d.field, v) || !isNumber(v)) return d.inputType;
        return v.kind == ValueKind::Float ? InputType::Number : InputType::Integer;
    }
    void startEdit(Screen& s);
    void showInput(const Node& d, const std::string& text, bool editing, std::string& out);
    // The box a text is laid out in. Vertical writing is laid out like any other in a box on its side, which emitText turns upright: along the
    // box's x goes down the screen, and its lines go from right to left
    static bool isColumn(const RNode& n, const Node& d) { return d.vertical && !n.shaped.plain; }
    static Rect textBox(const RNode& n, const Node& d) {
        return isColumn(n, d) ? Rect{n.rect.x, n.rect.y, n.rect.h, n.rect.w} : n.rect;
    }
    static f32 textTop(const RNode& n, const Node& d);
    static f32 lineLeft(const RNode& n, const Node& d, f32 width);
    // The glyph at the i-th place of the line, from the left
    static u32 glyphInOrder(const Shaped& sh, u32 i) { return sh.order.empty() ? i : sh.order[i]; }
    static bool runsLeft(const Shaped& sh, u32 glyph) { return !sh.levels.empty() && (sh.levels[glyph] & 1); }
    u16 linkAt(const Screen& s, i32 index, f32 x, f32 y) const;
    void pressLink(Screen& s, i32 index);
    bool stepLink(const Screen& s, i32 step);
    f32 typeTimes(const RNode& n, const Node& d);
    void typeOn(Screen& s, i32 index, f32 dt);
    void stepParticles(RNode& n, const Node& d, f32 dt); // Particles.cpp
    void emitParticles(Screen& s, const RNode& n, const Node& d, const Rect& r, f32 k, f32 opacity, const f32 clip[4], u32 mask);
    static void caretPoint(const RNode& n, const Node& d, u32 glyph, f32& x, f32& y, f32& h);
    static u32 lineLast(const Shaped& sh, size_t line);
    static u32 glyphAt(const RNode& n, const Node& d, f32 x, f32 y);
    void followCaret(const RNode& n, const Node& d);
    void pointText(Screen& s, i32 index, f32 lx, f32 ly, bool extend, i32 times);

    // ---- src/UiBind.cpp
    void expandText(Screen& s, i32 index, const std::string& source, std::string& out, bool inTip = false);
    void appendCounting(std::string& out, RNode& n, size_t which, const Value& v, std::string_view spec);
    void expandPrompts(Screen& s, const Node& d, std::string& text);
    void appendInput(const Node& d, std::string_view input);
    u32 listCount(Screen& s, const RNode& n, const Node& d, Value& list);
    static Model itemOf(const Value& list, u32 k) { return Model{list.elementType, static_cast<u8*>(list.data) + static_cast<size_t>(k) * list.elementSize}; }
    static u64 keyWith(u64 key, u64 more) { // never 0
        key = (key ^ more) * 0x9E3779B97F4A7C15ull;
        key ^= key >> 29;
        return key ? key : 1;
    }
    // The key of row k of a list without a "rowKey": only needed when the list is itself in a row that has one
    static u64 rowKeyIn(const RNode& list, u32 k) { return list.rowKey ? keyWith(list.rowKey, k + 1ull) : 0; }
    void readLower(Screen& s, const RNode& n, const std::string& field, std::string& out);
    void makeRows(Screen& s, const RNode& n, const Node& d, const Value& list, u32 count, std::vector<RowView>& out);
    // The rows of a list with a view are still those its nodes were made for
    bool sameRows(Screen& s, const RNode& n, const Node& d, const Value& list, u32 count) {
        rowsNow.clear();
        makeRows(s, n, d, list, count, rowsNow);
        return rowsNow.size() == n.rowsCount && n.rowsAt + rowsNow.size() <= s.rows.size() && std::equal(rowsNow.begin(), rowsNow.end(), s.rows.begin() + n.rowsAt);
    }
    void buildSubtree(Screen& s, u32 docIndex, i32 parent, Model item, i32 listIndex, u64 rowKey = 0, i32 rowPlace = -1, u8 fold = 0);
    static i32 listOf(const Screen& s, i32 index); // the list the node is in a row of, -1: none
    static u64 foldKey(const RowView& row) { return row.key ? row.key : row.index + 1ull; }
    bool toggleFold(Screen& s, i32 index, int want = -1);
    // Rows a virtual list has: found out when it is laid out, some at first
    static RowWindow windowOf(const Screen& s, u32 src, i32 listIndex) {
        for (const RowWindow& w : s.windows)
            if (w.src == src && w.listIndex == listIndex) return w;
        return {src, listIndex, 0, 16};
    }
    static i32 indexOf(const Screen& s, u32 src, i32 listIndex) {
        for (size_t i = 0; i < s.nodes.size(); ++i)
            if (s.nodes[i].src == src && s.nodes[i].listIndex == listIndex) return static_cast<i32>(i);
        return -1;
    }
    static i32 indexOf(const Screen& s, const NodeKey& key) { return key.screen == s.id ? indexOf(s, key.src, key.listIndex) : -1; }
    static NodeKey keyOf(const Screen& s, i32 index) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        return {s.id, n.src, n.listIndex};
    }
    // The same node after the rows were made anew: by the key of its row, else by the row's index
    static bool sameNode(const RNode& a, const RNode& b) { return a.src == b.src && a.rowKey == b.rowKey && (a.rowKey || a.listIndex == b.listIndex); }
    void keepLeaving(Screen& s, const std::vector<RNode>& old, u32 index);
    void emitLeaving(Screen& s, i32 index, const f32 clip[4], f32 opacity);
    void rebuild(Screen& s, bool dataChanged = false);
    bool rebind(Screen& s);
    // The doc node of the tooltip shown on this screen, -1: none
    i32 tipFrame(const Screen& s) const {
        return tipShown && tipOwner.screen == s.id && tipOwner.src < s.doc.nodes.size() ? docNode(s, s.doc.nodes[tipOwner.src].tooltip) : -1;
    }
    bool rebindSubtree(Screen& s, u32 index, Model item, size_t& list);
    bool rebindNode(Screen& s, u32 index, Model item, size_t& list);

    // ---- src/UiLayout.cpp
    void shapeText(Screen& s, i32 index, f32 wrapWidth, f32 maxHeight);
    const std::string* imagePathOf(Screen& s, const RNode& n, const Node& d);
    void intrinsic(Screen& s, i32 index, f32 availW, f32& outW, f32& outH);
    struct Rows {
        f32 w = 0, h = 0;         // a cell with its margins (along the scrolling; w of rows below each other is their widest)
        f32 stepX = 0, stepY = 0; // from one to the next
        u32 perLine = 1;
    };
    static Rows rowsOf(const Screen& s, i32 index, f32 innerW);
    void virtualExtent(Screen& s, i32 index, f32 innerW, f32& w, f32& h);
    void placeRows(Screen& s, i32 index, const Rect& inner);
    static RowSizes* sizesOf(Screen& s, i32 index);
    static const RowSizes* sizesOf(const Screen& s, i32 index) { return sizesOf(const_cast<Screen&>(s), index); }
    static i32 areaOf(const Screen& s, i32 index); // the scroll area around a node
    void measureRows(Screen& s, i32 index, f32 innerW);
    static f32 rowStart(const Screen& s, i32 index, const Rows& r, u32 row, bool vertical) { // from the first one
        if (const RowSizes* z = sizesOf(s, index); z && row < z->starts.size()) return z->starts[row];
        return static_cast<f32>(row / r.perLine) * (vertical ? r.stepY : r.stepX);
    }
    static WidthGroup& widthGroup(Screen& s, const std::string& name);
    static f32 setWidth(const Screen& s, const Node& d) {
        if (!d.widthGroup.empty())
            for (const WidthGroup& g : s.widths)
                if (g.name == d.widthGroup) return g.set;
        return 0.0f;
    }
    f32 mapNumber(Screen& s, const RNode& n, const std::string& fieldOrNumber);
    void placeOnMap(Screen& s, i32 index, const std::vector<i32>& flow, const Rect& inner, f32 sx, f32 sy);
    bool rowsReach(Screen& s);
    static size_t childCount(const Screen& s, size_t index) {
        size_t n = 0;
        for (size_t c = index + 1; c < s.nodes[index].end; c = s.nodes[c].end) ++n;
        return n;
    }
    void childSize(Screen& s, i32 index, f32 availW, f32& w, f32& h);
    static bool widthsSettled(Screen& s);
    void place(Screen& s, i32 index, Rect r);
    static void trackMove(const Screen& s, RNode& n, const Node& d);
    void placeConstrained(Screen& s, i32 c, const Rect& parentRect, f32 designW, f32 designH, f32 scrollX, f32 scrollY);
    static void coveredOf(const Screen& s, const Node& d, const Rect& r, f32 out[4]);
    static Rect without(const Rect& r, const f32 edges[4]) {
        return {r.x + edges[3], r.y + edges[0], std::max(0.0f, r.w - edges[1] - edges[3]), std::max(0.0f, r.h - edges[0] - edges[2])};
    }
    bool gone(const Screen& s, const RNode& n, const Node& d) const;
    void layoutChildren(Screen& s, i32 index);
    void flowItems(Screen& s, const Node& d, const std::vector<i32>& flow, f32 innerW, Scratch& t);
    void flowLines(Screen& s, const Node& d, f32 mainSize, bool share, Scratch& t);
    void flex(Screen& s, i32 index, const std::vector<i32>& flow, f32 sx, f32 sy);
    void gridItems(Screen& s, const Node& d, const std::vector<i32>& flow, Scratch& t);
    static void gridTracks(const std::vector<Track>& tracks, f32 inner, f32 gap, const std::vector<f32>& content, bool stretch,
                           std::vector<f32>& out, std::vector<u8>& fixed);
    void gridSolve(Screen& s, const Node& d, Scratch& t, f32 innerW, f32 innerH);
    static f32 trackSum(const std::vector<f32>& sizes, f32 gap) {
        f32 sum = gap * static_cast<f32>(sizes.size() - 1);
        for (f32 v : sizes) sum += v;
        return sum;
    }
    static void trackStarts(const std::vector<f32>& sizes, f32 gap, f32 inner, Justify j, Align a, std::vector<f32>& starts);
    void grid(Screen& s, i32 index, const std::vector<i32>& flow, f32 sx, f32 sy);
    void placeThumbs(Screen& s);
    f32 padShare(Screen& s, const RNode& n, const Node& d, int axis);
    static bool apart(const Screen& s, i32 i);
    static bool within(const Screen& s, const Popup& p, i32 i) {
        return p.node >= 0 && i >= p.node && i < static_cast<i32>(s.nodes[static_cast<size_t>(p.node)].end);
    }
    static const Popup* topPopup(const Screen& s) {
        for (size_t p = s.popups.size(); p-- > 0;)
            if (!s.popups[p].leaving) return &s.popups[p];
        return nullptr;
    }
    static bool reachable(const Screen& s, i32 i);
    void openPopup(Screen& s, i32 owner, u32 src, PopupSide side, f32 x, f32 y);
    void openFrom(Screen& s, i32 owner);
    void closePopups(Screen& s, size_t from);
    void closeTop(Screen& s, bool all) {
        for (size_t p = s.popups.size(); p-- > 0;)
            if (!s.popups[p].leaving) return closePopups(s, all ? 0 : p);
    }
    bool pressOutside(Screen& s, f32 x, f32 y);
    void findPopups(Screen& s);
    void placePopups(Screen& s);
    std::string keyLetters(const Node& d) const;
    void pressKey(const Node& d);
    bool keysShown() const;
    void layout(Screen& s, f32 rootW, f32 rootH);
    void findTip(Screen& s);
    void placeTip(Screen& s);

    // ---- src/UiDraw.cpp
    void emitText(Screen& s, RNode& n, const Node& d, const Look& v, f32 opacity, const f32 clip[4], bool caret);
    template <class Draw>
    ImageInfo baked(u64 thing, f32 w, f32 h, const Draw& draw);
    static void whitened(const std::vector<f32>& cover, std::vector<u8>& rgba);
    ImageInfo paintPicture(const Paint& p, f32 w, f32 h);
    // A shape in a box of w x h units with margin around it, as pixels of a bw x bh picture
    static void shapeMatrix(f32 w, f32 h, f32 margin, u32 bw, u32 bh, f32 m[6]) {
        const f32 sx = static_cast<f32>(bw) / (w + margin * 2.0f), sy = static_cast<f32>(bh) / (h + margin * 2.0f);
        m[0] = sx, m[1] = 0.0f, m[2] = 0.0f, m[3] = sy, m[4] = margin * sx, m[5] = margin * sy;
    }
    static u64 shapeKey(const Shape& shape, const f32 radii[4], u64 seed);
    template <class Base>
    void pictureQuad(const Rect& at, const ImageInfo& img, u32 color, const Base& base);
    template <class Base>
    void shapeFill(const Node& d, PaintKind kind, u32 c0, u32 c1, const f32 gradient[4], const Paint* paint, const Rect& r, f32 opacity, const Base& base);
    static VectorStroke strokeOf(const Node& d, const Look& v, f32 width);
    template <class Base>
    void shapeStroke(const Node& d, const Look& v, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base);
    template <class Base>
    void shapeShadow(const Node& d, const Look& v, const Shadow& sh, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base);
    template <class Base>
    void innerShadow(const Node& d, const Look& v, const Shadow& sh, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base);
    template <class Base>
    void dashedBox(const Node& d, const Look& v, const Rect& r, f32 k, f32 rotation, f32 opacity, const Base& base);
    u32 addMask(Quad mask, u32 inside, i32 index);
    void emitNode(Screen& s, i32 index, f32 opacity, const f32 clip[4], u32 mask = 0);
    u32 layers = 0; // open while emitting ("blur")
    void emitCarried();
    void arrange(Screen& s);
    void placeOrigin(Screen& s) const;
    void prepare(Screen& s);
    // Before input, a question or a command from outside: the game may have changed or moved its lists since the last frame, and the rows
    // still name the old items
    void refresh(Screen& s) {
        if (s.rebuild || (!s.listCounts.empty() && (!s.worldTemplate || s.panel) && !rebind(s))) prepare(s);
    }

    // ---- src/UiInput.cpp
    bool focusable(const Screen& s, i32 i) const;
    static bool inTip(const Screen& s, i32 i) { return s.tip >= 0 && i >= s.tip && i < static_cast<i32>(s.nodes[static_cast<size_t>(s.tip)].end); }
    // The carried node can be dropped here
    bool accepts(const Screen& s, i32 i) const {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        const Node& d = s.doc.nodes[n.src];
        return n.visible && !n.disabled && !d.dropGroup.empty() && d.dropGroup == carry.group && !(keyOf(s, i) == carry.from);
    }
    // The point is on the node and no clipping parent hides it there
    // A point of the board as the node's own box sees it: back through what turns, slants, zooms or moves the nodes around it
    // way in, and every box on the way out
    static f32 boardX(const Screen& s, f32 pixel) {
        const f32 x = s.panel ? (s.pointed ? s.pointX : -1e9f) : (pixel - s.originX) / s.scale;
        return s.mirrored ? s.rootW - x : x;
    }
    static f32 boardY(const Screen& s, f32 pixel) { return s.panel ? (s.pointed ? s.pointY : -1e9f) : (pixel - s.originY) / s.scale; }
    static bool keepsOrder(const Screen& s, i32 i) { // the outermost "mirror off"
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        return s.mirrored && !n.flipped && (n.parent < 0 || s.nodes[static_cast<size_t>(n.parent)].flipped);
    }
    static f32 shownX(const Screen& s, const std::vector<RNode>& nodes, i32 i);
    static void mirror(Screen& s);
    static void toLocal(const Screen& s, i32 i, f32& x, f32& y, bool moved = true); // moved: false for what lies around a popup, which it doesn't go along with
    static bool inBox(const Screen& s, i32 i, f32 x, f32 y) {
        toLocal(s, i, x, y);
        return s.nodes[static_cast<size_t>(i)].rect.contains(x, y);
    }
    static bool covers(const Screen& s, i32 i, f32 pointX, f32 pointY);
    static bool isPanel(const Node& d);
    template <class Fits>
    i32 nodeAt(const Screen& s, f32 x, f32 y, bool& covered, const Fits& fits) const;
    i32 disabledAt(const Screen& s, f32 x, f32 y) const; // a widget that can't be used now
    i32 radialAt(const Screen& s, i32 frame, f32 dx, f32 dy) const;
    i32 hit(Screen& s, f32 x, f32 y, bool& blocks);
    void emit(Screen& s, i32 index, const std::string& name, const std::string& field = {});
    void soundOf(Screen& s, u32 src, SoundOn on); // src: in the document
    // adjusts: by left or right, which changes its value and doesn't press it
    void activate(Screen& s, i32 index, i32 step = 1, bool adjusts = false);
    bool setPad(Screen& s, i32 index, f32 x, f32 y);
    bool setSlider(Screen& s, i32 index, f64 value);
    i32 findByName(const Screen& s, const std::string& name) const {
        for (size_t i = 0; i < s.nodes.size(); ++i)
            if (s.doc.nodes[s.nodes[i].src].name == name && focusable(s, static_cast<i32>(i))) return static_cast<i32>(i);
        return -1;
    }
    void scrollIntoView(Screen& s, i32 index, bool smooth = false);
    static f32 viewOf(const RNode& n, const Node& d) { return d.scrollHorizontal ? n.rect.w : n.rect.h; }
    static f32 mostScroll(const RNode& n, const Node& d) { return std::max(0.0f, n.contentExtent - viewOf(n, d)); }
    f32 snapPoint(const Screen& s, i32 index, f32 from, int dir) const;
    void glide(Screen& s, f32 dt);
    void syncPage(Screen& s, RNode& n, const Node& d, bool dragged);
    bool wheelScroll(Screen& s, f32 lx, f32 ly, f32 wheel);
    i32 pressBar(Screen& s, f32 lx, f32 ly);
    void dragBar(Screen& s, f32 lx, f32 ly);
    i32 neighbor(Screen& s, i32 from, int dir);
    static i32 focusGroupOf(const Screen& s, i32 i); // the innermost around it, -1: none
    static i32 groupWithout(const Screen& s, i32 i, i32 outside); // the outermost around i that `outside` isn't in
    i32 enterGroup(Screen& s, i32 to, i32 from);
    void rememberFocus(Screen& s);
    void dragValue(Screen& s, i32 index, f32 x, f32 y);
    void useFingers(const FrameInput& in, f32 dt);
    bool dragSizer(Screen& s, i32 index, f32 width);
    void touchScroll(Screen& s, f32 lx, f32 ly, bool mouseHere, bool clicked, bool down, i32 hitNode, bool& mouseTaken, f32 dt);
    bool editingValue(std::string& out, u32& maxLength);
    static const std::string* gestureOf(const Node& d, Gesture kind) {
        for (const auto& [gesture, action] : d.gestures)
            if (gesture == kind) return &action;
        return nullptr;
    }
    NodeKey gestureAt(const FrameInput& in, const Gesture* kind) const;
    bool fire(const NodeKey& at, Gesture kind);
    // The press became a gesture: it clicks nothing when it ends
    void dropPress() {
        for (Screen& s : screens) s.pressed = -1;
    }
    void gestures(const FrameInput& in, bool clicked, bool down, f32 dt);
    void openMenu(const FrameInput& in);
    void dropHere(Screen& s, i32 index);
    void pickUp(Screen& s, i32 index, bool pad);
    bool carryPointer(const FrameInput& in, bool clicked, bool down, f32 dt);
    void scrollAtEdge(Screen& s, f32 lx, f32 ly, f32 dt);
    void updateTip(const FrameInput& in, bool clicked, f32 dt);
    void navigate(const FrameInput& in, i32 player, f32 dt);
    void tabFocus(Screen& s, i32 dir);
    void pointPanels(const FrameInput& in);
    bool rayThrough(f32 px, f32 py, f32 origin[3], f32 direction[3]) const;
    void toClip(const f32 v[3], f32 w, f32 out[4]) const {
        for (int c = 0; c < 4; ++c) out[c] = v[0] * viewProj[0][c] + v[1] * viewProj[1][c] + v[2] * viewProj[2][c] + w * viewProj[3][c];
    }
    bool drawPanel(const PanelCall& call, PanelDraw& out);

    // ---- src/Ui.cpp
    void setLocal(Screen& s, const char* name, f32 number) {
        for (LocalState& l : s.locals)
            if (l.name == name) l.number = number, l.on = number != 0.0f;
    }
    void update(const FrameInput* players, u32 count, f64 dt);
    i32 bringBack(Screen& s, const NodeKey& key);

    // ---- src/UiAccess.cpp
    static AccessRole roleOf(const Node& d, const RNode& n);
    // A widget says the texts in it as its own
    static bool speaksForAll(AccessRole r) {
        return r != AccessRole::None && r != AccessRole::Group && r != AccessRole::Dialog && r != AccessRole::List && r != AccessRole::ScrollArea;
    }
    void textsIn(const Screen& s, i32 index, std::string& out) const;
    AccessNode accessOf(Screen& s, i32 index);
    void accessIn(Screen& s, i32 index, i32 parent, std::vector<AccessNode>& out);
    static bool hasWidget(const Screen& s, i32 index) {
        for (u32 i = static_cast<u32>(index); i < s.nodes[static_cast<size_t>(index)].end; ++i)
            if (s.doc.nodes[s.nodes[i].src].widget != WidgetKind::None) return true;
        return false;
    }
    std::string spoken(const AccessNode& a) const;
    void announce();
    std::string headingOf(Screen& s);
    static bool typesIn(const Screen& s, i32 at) { return s.editing == at; } // the reader's own key echo says the letters
    void stepFocus(Screen& s, int dir);

    // ---- src/UiEdit.cpp
    void remember(const std::string& text, bool typing);
    bool stepBack(std::string& text, std::vector<Edit::Step>& from, std::vector<Edit::Step>& to);
    bool eraseSelection(std::string& text);
    bool insertText(std::string& text, const std::string& added, const Node& d, InputType type, bool typing);
    size_t lineStep(const RNode& n, const Node& d, const std::string& text, int dir);
    size_t lineEdge(const RNode& n, const Node& d, const std::string& text, bool end);
    bool pressTextKey(const RNode& n, const Node& d, InputType type, std::string& text, const TextKey& key);
    void editText(Screen& s, const FrameInput& in);

    // ---- src/Ui.cpp
    void syncAtlas();
    void reloadChanged();
};

} // namespace mkui
