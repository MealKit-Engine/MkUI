#include "mkui/Ui.h"

#include "mkui/Atlas.h"
#include "mkui/Document.h"
#include "mkui/Locale.h"
#include "mkui/Text.h"
#include "mkui/Vector.h"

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
namespace {

constexpr f64 kReloadSeconds = 0.25;
constexpr f32 kScrollStep = 60.0f;   // one wheel notch (logical units)
constexpr f32 kDragStart = 10.0f;    // a finger moving this far (logical units) along a scroll area starts scrolling it
constexpr f32 kTouchHold = 0.35f;    // a finger resting this long (seconds) on a "drag" node inside a scroll area picks it up
constexpr f32 kLongPress = 0.5f;     // seconds a press is held still for "gesture long"
constexpr f32 kSwipe = 60.0f;        // logical units a quick stroke goes at least for a swipe
constexpr f64 kDoublePress = 0.35;   // seconds between the presses of a double one
constexpr f32 kRefreshPull = 70.0f;  // logical units past the start of an area a "refresh" needs
constexpr f32 kTipDelay = 0.4f;      // pointing at a node this long shows its tooltip
constexpr f32 kDegToRad = 0.01745329252f;

struct Rect {
    f32 x = 0, y = 0, w = 0, h = 0;
    bool contains(f32 px, f32 py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

// ---------------------------------------------------------------- Colors

u32 lerpColor(u32 a, u32 b, f32 t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    u32 out = 0;
    for (int i = 0; i < 4; ++i) {
        const f32 ca = static_cast<f32>((a >> (i * 8)) & 0xFF), cb = static_cast<f32>((b >> (i * 8)) & 0xFF);
        out |= static_cast<u32>(std::lround(ca + (cb - ca) * t)) << (i * 8);
    }
    return out;
}

// The widest text outline the glyph atlas holds: its SDF padding (kSdfPadding baked px) less a margin, per em
constexpr f32 kMaxOutlineEm = static_cast<f32>(kSdfPadding) * 0.9f / kBakePixels;

u32 withAlpha(u32 c, f32 opacity) {
    const f32 a = static_cast<f32>(c >> 24) * std::clamp(opacity, 0.0f, 1.0f);
    return (c & 0x00FFFFFFu) | (static_cast<u32>(std::lround(a)) << 24);
}

// Component-wise product (colour by colour, alpha by alpha)
u32 mulColor(u32 a, u32 b) {
    u32 out = 0;
    for (int i = 0; i < 4; ++i) out |= ((((a >> (i * 8)) & 0xFF) * ((b >> (i * 8)) & 0xFF) + 127) / 255) << (i * 8);
    return out;
}

// An image's gradientField: "<position> <#rrggbb[aa]> ..." sorted by position (tokens that don't parse are skipped)
struct GradientStop {
    f32 pos = 0.0f;
    u32 color = 0xFFFFFFFFu;
};
std::vector<GradientStop> parseGradient(const std::string& text) {
    std::vector<GradientStop> out;
    std::istringstream in(text);
    for (std::string pos, colour; in >> pos >> colour;) {
        char* end = nullptr;
        const f32 p = std::strtof(pos.c_str(), &end);
        if (end == pos.c_str() || colour.size() < 7 || colour[0] != '#') continue;
        const u32 hex = static_cast<u32>(std::strtoul(colour.substr(1, 6).c_str(), nullptr, 16));
        const u32 alpha = colour.size() >= 9 ? static_cast<u32>(std::strtoul(colour.substr(7, 2).c_str(), nullptr, 16)) : 255u;
        out.push_back({p, ((hex >> 16) & 0xFF) | (hex & 0xFF00) | ((hex & 0xFF) << 16) | (alpha << 24)});
    }
    std::stable_sort(out.begin(), out.end(), [](const GradientStop& a, const GradientStop& b) { return a.pos < b.pos; });
    return out;
}
u32 gradientAt(const std::vector<GradientStop>& g, f32 p) {
    if (p <= g.front().pos) return g.front().color;
    for (size_t i = 1; i < g.size(); ++i)
        if (p <= g[i].pos) {
            const f32 span = g[i].pos - g[i - 1].pos;
            return lerpColor(g[i - 1].color, g[i].color, span > 0.0f ? (p - g[i - 1].pos) / span : 1.0f);
        }
    return g.back().color;
}

// ---------------------------------------------------------------- Text being edited (UTF-8, byte offsets)

bool continues(char c) { return (static_cast<u8>(c) & 0xC0) == 0x80; }
size_t onCharacter(const std::string& s, size_t at) {
    at = std::min(at, s.size());
    while (at > 0 && at < s.size() && continues(s[at])) --at;
    return at;
}
u32 characterAt(const std::string& s, size_t at) {
    const auto byte = [&](size_t i) { return i < s.size() ? static_cast<u32>(static_cast<u8>(s[i])) & 0x3Fu : 0u; };
    if (at >= s.size()) return 0;
    const u32 c = static_cast<u8>(s[at]);
    if (c < 0x80) return c;
    if ((c >> 5) == 0x6) return ((c & 0x1Fu) << 6) | byte(at + 1);
    if ((c >> 4) == 0xE) return ((c & 0x0Fu) << 12) | (byte(at + 1) << 6) | byte(at + 2);
    return ((c & 0x07u) << 18) | (byte(at + 1) << 12) | (byte(at + 2) << 6) | byte(at + 3);
}
// Belongs to the letter before it: combining marks, variation selectors, the emoji joiner
bool joins(u32 cp) { return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200D || (cp >= 0x3099 && cp <= 0x309A); }
size_t nextCharacter(const std::string& s, size_t at) {
    if (at >= s.size()) return s.size();
    do {
        ++at;
        while (at < s.size() && continues(s[at])) ++at;
    } while (at < s.size() && joins(characterAt(s, at)));
    return at;
}
size_t previousCharacter(const std::string& s, size_t at) {
    if (at == 0) return 0;
    do {
        --at;
        while (at > 0 && continues(s[at])) --at;
    } while (at > 0 && joins(characterAt(s, at)));
    return at;
}
int wordClass(u32 cp) { // 0 space, 1 punctuation, 2 letters
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == 0x3000) return 0;
    const bool letter = cp >= 0x80 || (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '_';
    return letter ? 2 : 1;
}
size_t wordStart(const std::string& s, size_t at, bool overSpaces) {
    while (overSpaces && at > 0 && wordClass(characterAt(s, previousCharacter(s, at))) == 0) at = previousCharacter(s, at);
    if (at == 0) return 0;
    const int kind = wordClass(characterAt(s, previousCharacter(s, at)));
    while (at > 0 && wordClass(characterAt(s, previousCharacter(s, at))) == kind) at = previousCharacter(s, at);
    return at;
}
size_t wordEnd(const std::string& s, size_t at, bool overSpaces) {
    while (overSpaces && at < s.size() && wordClass(characterAt(s, at)) == 0) at = nextCharacter(s, at);
    if (at >= s.size()) return s.size();
    const int kind = wordClass(characterAt(s, at));
    while (at < s.size() && wordClass(characterAt(s, at)) == kind) at = nextCharacter(s, at);
    return at;
}
u32 countCharacters(const char* text, size_t bytes) {
    u32 n = 0;
    for (size_t i = 0; i < bytes; ++i) n += continues(text[i]) ? 0u : 1u;
    return n;
}
size_t byteOf(const std::string& s, u32 character) {
    size_t at = 0;
    for (; character > 0 && at < s.size(); --character) {
        ++at;
        while (at < s.size() && continues(s[at])) ++at;
    }
    return at;
}

// A typed number that is whole and finite
bool readNumber(const std::string& text, f64& out) {
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && *end == '\0' && std::isfinite(out);
}
// The text may be submitted
bool allowedText(const std::string& text, const Node& d, InputType type) {
    if (utf8Length(text) < d.minLength) return false;
    if (text.empty() || (type != InputType::Integer && type != InputType::Number)) return true;
    f64 number = 0;
    return readNumber(text, number) && number >= d.inputMin && number <= d.inputMax;
}

// ---------------------------------------------------------------- Screens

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
    u32 rowsAt = 0, rowsCount = 0; // a list with a view: its part of Screen::rows
    u32 virtualFirst = 0, virtualTotal = 0; // a "virtual" list: the item its first row shows, and how many items there are
    f32 turnBy = 0.0f;    // "turnField", as last drawn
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

struct RowView { // one row a list shows
    static constexpr u32 kNoItem = 0xFFFFFFFFu;
    u32 index = 0; // in the array (kNoItem: the "rowFor empty" node)
    u32 src = 0;   // the template's doc node
    u64 key = 0;   // "rowKey" (0: told by its index)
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
};

struct Screen {
    std::vector<Popup> popups;       // the last on top
    std::vector<WidthGroup> widths;  // "sameWidth"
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
    bool bends = false; // some node is turned, slanted or zoomed by its own lines: points go through toLocal
    std::vector<std::string> bindingErrors;
    i32 focus = -1, hover = -1, pressed = -1;
    i32 editing = -1; // text input node being typed into
    i32 player = -1;  // whose navigation it takes (-1: everyone's)
    bool hasPart = false;
    Viewport part;    // the part of the display it is laid out in
    f32 rootW = 1920, rootH = 1080, scale = 1, originX = 0, originY = 0;
};

using Clock = std::chrono::steady_clock;
f32 milliseconds(Clock::time_point from) { return std::chrono::duration<f32, std::milli>(Clock::now() - from).count(); }

struct WorldDraw {
    ScreenId screen;
    f32 x, y, z;
    Model vm;
    TagOptions options;
    f32 depth = 0; // clip w
};
struct PanelCall {
    ScreenId screen;
    Panel panel;
    Model vm;
    f32 depth = 0;
};

f32 dot3(const f32 a[3], const f32 b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void unit3(f32 v[3]) {
    const f32 length = std::sqrt(dot3(v, v));
    for (int i = 0; i < 3; ++i) v[i] = length > 1e-12f ? v[i] / length : 0.0f;
}
void cross3(const f32 a[3], const f32 b[3], f32 out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1], out[1] = a[2] * b[0] - a[0] * b[2], out[2] = a[0] * b[1] - a[1] * b[0];
}
bool invert4(const f32 in[4][4], f64 out[4][4]) { // Gauss-Jordan
    f64 a[4][8] = {};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) a[r][c] = in[r][c];
        a[r][4 + r] = 1.0;
    }
    for (int c = 0; c < 4; ++c) {
        int best = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[best][c])) best = r;
        if (!(std::fabs(a[best][c]) > 1e-12)) return false;
        for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[best][k]);
        const f64 by = 1.0 / a[c][c];
        for (f64& v : a[c]) v *= by;
        for (int r = 0; r < 4; ++r) {
            const f64 f = a[r][c];
            for (int k = 0; r != c && k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r][c] = a[r][4 + c];
    return true;
}

// Where a ray meets the plane (or the bend) of a panel, in logical units from its top left corner. bounds: only on the panel itself
bool meetPanel(const PanelDraw& p, const f32 origin[3], const f32 direction[3], bool bounds, f32& x, f32& y, f32& t) {
    f32 right[3], up[3], n[3];
    std::copy(p.panel.right, p.panel.right + 3, right), std::copy(p.panel.up, p.panel.up + 3, up);
    unit3(right), unit3(up);
    std::copy(p.normal, p.normal + 3, n);
    const f32 from[3] = {origin[0] - p.panel.center[0], origin[1] - p.panel.center[1], origin[2] - p.panel.center[2]};
    const f32 ox = dot3(from, right), oy = dot3(from, up), oz = dot3(from, n);
    const f32 dx = dot3(direction, right), dy = dot3(direction, up), dz = dot3(direction, n);
    const f32 unit = std::max(p.panel.unit, 1e-9f);
    f32 across = 0.0f;
    if (p.panel.curve > 0.0f) {
        const f32 r = p.panel.curve, cz = oz - r; // around the axis through (0, r)
        const f32 a = dx * dx + dz * dz, b = ox * dx + cz * dz, c = ox * ox + cz * cz - r * r, root = b * b - a * c;
        if (a < 1e-12f || root < 0.0f) return false;
        const f32 s = std::sqrt(root);
        bool found = false;
        for (const f32 at : {(-b - s) / a, (-b + s) / a}) {
            const f32 hx = ox + dx * at, hz = cz + dz * at;
            if (found || at <= 0.0f || (!bounds && hz > 0.0f)) continue; // a slider's pointer stays on the half with the panel
            const bool front = dx * hx + dz * hz > 0.0f; // from the inside out
            if (!front && !p.panel.twoSided) continue;
            t = at, across = std::atan2(hx, -hz) * r;
            found = !bounds || std::fabs(across) <= p.boardW * unit * 0.5f;
        }
        if (!found) return false;
    } else {
        if (std::fabs(dz) < 1e-9f || (dz > 0.0f && !p.panel.twoSided)) return false;
        t = -oz / dz;
        if (t <= 0.0f) return false;
        across = ox + dx * t;
    }
    x = across / unit + p.boardW * 0.5f;
    y = p.boardH * 0.5f - (oy + dy * t) / unit;
    return !bounds || (x >= 0.0f && y >= 0.0f && x < p.boardW && y < p.boardH);
}

bool truthy(const Value& v) {
    switch (v.kind) {
    case ValueKind::Bool: return *static_cast<const bool*>(v.data);
    case ValueKind::Int:
    case ValueKind::UInt:
    case ValueKind::Ticks:
    case ValueKind::Color: {
        u64 value = 0;
        std::memcpy(&value, v.data, std::min<u32>(v.size, 8));
        return value != 0;
    }
    case ValueKind::Float: return *static_cast<const f32*>(v.data) != 0.0f;
    case ValueKind::String: return !static_cast<const std::string*>(v.data)->empty();
    default: return false;
    }
}

f64 numberOf(const Value& v) {
    switch (v.kind) {
    case ValueKind::Bool: return *static_cast<const bool*>(v.data) ? 1.0 : 0.0;
    case ValueKind::Float: return *static_cast<const f32*>(v.data);
    case ValueKind::Ticks: return static_cast<f64>(*static_cast<const u32*>(v.data)) / v.ticksPerSecond;
    case ValueKind::Int: {
        i64 value = 0;
        if (v.size == 1) value = *static_cast<const i8*>(v.data);
        else if (v.size == 2) value = *static_cast<const i16*>(v.data);
        else if (v.size == 4) value = *static_cast<const i32*>(v.data);
        else value = *static_cast<const i64*>(v.data);
        return static_cast<f64>(value);
    }
    case ValueKind::UInt: {
        u64 value = 0;
        std::memcpy(&value, v.data, std::min<u32>(v.size, 8));
        return static_cast<f64>(value);
    }
    default: return 0.0;
    }
}

// Screens by layer, the ones opened earlier first (they are nearly in order and few: no buffer as std::stable_sort takes)
void sortByLayer(std::vector<Screen*>& order, bool topFirst) {
    for (size_t i = 1; i < order.size(); ++i)
        for (size_t k = i; k > 0 && (topFirst ? order[k]->layer > order[k - 1]->layer : order[k]->layer < order[k - 1]->layer); --k) std::swap(order[k], order[k - 1]);
}

void writeNumber(const Value& v, f64 value) {
    switch (v.kind) {
    case ValueKind::Bool: *static_cast<bool*>(v.data) = value != 0.0; break;
    case ValueKind::Float: *static_cast<f32*>(v.data) = static_cast<f32>(value); break;
    case ValueKind::Int: {
        const i64 x = static_cast<i64>(std::llround(value));
        if (v.size == 1) *static_cast<i8*>(v.data) = static_cast<i8>(x);
        else if (v.size == 2) *static_cast<i16*>(v.data) = static_cast<i16>(x);
        else if (v.size == 4) *static_cast<i32*>(v.data) = static_cast<i32>(x);
        else *static_cast<i64*>(v.data) = x;
        break;
    }
    case ValueKind::UInt: {
        const u64 x = static_cast<u64>(std::max<i64>(0, std::llround(value)));
        if (v.size == 1) *static_cast<u8*>(v.data) = static_cast<u8>(x);
        else if (v.size == 2) *static_cast<u16*>(v.data) = static_cast<u16>(x);
        else if (v.size == 4) *static_cast<u32*>(v.data) = static_cast<u32>(x);
        else *static_cast<u64*>(v.data) = x;
        break;
    }
    default: break;
    }
}

// The order of two texts, not minding the case of Latin letters
int compareNoCase(const std::string& a, const std::string& b) {
    const auto lower = [](char c) { return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c); };
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        if (lower(a[i]) != lower(b[i])) return lower(a[i]) < lower(b[i]) ? -1 : 1;
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

// The digits at the end of a format name ("n2"), else none
int digitsAfter(std::string_view spec, size_t at, int none) {
    int out = 0;
    if (at >= spec.size()) return none;
    for (; at < spec.size(); ++at) {
        if (spec[at] < '0' || spec[at] > '9') return none;
        out = std::min(out * 10 + (spec[at] - '0'), 20);
    }
    return out;
}

// Formats: none, n (thousands), n1/f1 (decimal places), +n (with its sign), short (1.2K), pad3 (007), pct/pct1 (0..1 → %), time (min:sec),
// hours (h:mm:ss), date, clock, datetime and "date <pattern>" (seconds since 1970), "plural one=..;other=..", "select word=..;other=..".
// Appends without temporary strings
void appendValue(std::string& out, const Value& v, std::string_view spec, const Binder& binder, const Locale& locale) {
    if (v.kind == ValueKind::String) {
        if (spec.substr(0, 7) == "select ") appendChoice(out, *static_cast<const std::string*>(v.data), spec.substr(7));
        else out += *static_cast<const std::string*>(v.data);
        return;
    }
    char buf[64];
    auto put = [&](int n) { out.append(buf, static_cast<size_t>(std::clamp(n, 0, static_cast<int>(sizeof(buf)) - 1))); };
    if (spec.substr(0, 7) == "select " && (v.kind == ValueKind::Bool || !v.enumNames || v.enumNames->empty())) {
        std::snprintf(buf, sizeof(buf), "%g", numberOf(v));
        appendChoice(out, v.kind == ValueKind::Bool ? (truthy(v) ? "true" : "false") : buf, spec.substr(7));
        return;
    }
    if (v.enumNames && !v.enumNames->empty()) {
        const u64 index = static_cast<u64>(numberOf(v));
        if (spec.substr(0, 7) == "select ") appendChoice(out, index < v.enumNames->size() ? std::string_view((*v.enumNames)[index]) : std::string_view(), spec.substr(7));
        else if (index < v.enumNames->size()) out += (*v.enumNames)[index];
        else put(std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(index)));
        return;
    }
    if (v.kind == ValueKind::Bool || v.kind == ValueKind::Int || v.kind == ValueKind::UInt || v.kind == ValueKind::Float ||
        v.kind == ValueKind::Ticks) {
        const f64 x = numberOf(v);
        if (spec == "time") {
            const i64 total = static_cast<i64>(std::floor(std::isfinite(x) ? std::clamp(x, 0.0, 1e15) : 0.0));
            put(std::snprintf(buf, sizeof(buf), "%lld:%02lld", static_cast<long long>(total / 60), static_cast<long long>(total % 60)));
            return;
        }
        if (spec == "hours") {
            const i64 total = static_cast<i64>(std::floor(std::isfinite(x) ? std::clamp(x, 0.0, 1e15) : 0.0));
            put(std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", static_cast<long long>(total / 3600), static_cast<long long>(total / 60 % 60), static_cast<long long>(total % 60)));
            return;
        }
        if (spec.substr(0, 3) == "pct") {
            for (const char c : locale.percent) {
                if (c == '#') appendGrouped(out, locale, x * 100.0, digitsAfter(spec, 3, 0));
                else out += c;
            }
            return;
        }
        if (spec.substr(0, 5) == "short") return appendShort(out, locale, x, digitsAfter(spec, 5, 1));
        if (spec.substr(0, 7) == "plural ") return appendPlural(out, locale, x, spec.substr(7));
        if (spec.substr(0, 4) == "date" || spec == "clock") {
            if (!std::isfinite(x)) return;
            const std::string_view pattern = spec == "clock" ? std::string_view(locale.clock) : spec == "datetime" ? std::string_view(locale.dateTime)
                                           : spec.size() > 5 && spec[4] == ' ' ? spec.substr(5) : std::string_view(locale.date);
            return appendDate(out, locale, static_cast<i64>(std::clamp(x, -1e14, 1e14)), pattern);
        }
        if (spec.substr(0, 3) == "pad") {
            put(std::snprintf(buf, sizeof(buf), "%0*lld", std::min(digitsAfter(spec, 3, 2), 20), static_cast<long long>(std::llround(std::clamp(x, -1e15, 1e15)))));
            return;
        }
        if (spec.substr(0, 2) == "+n") {
            if (x > 0.0) out += '+';
            return appendGrouped(out, locale, x, digitsAfter(spec, 2, 0));
        }
        int decimals = -1;
        bool group = false;
        if (!spec.empty() && (spec[0] == 'n' || spec[0] == 'f')) {
            group = spec[0] == 'n';
            decimals = 0;
            for (size_t i = 1; i < spec.size() && spec[i] >= '0' && spec[i] <= '9'; ++i) decimals = decimals * 10 + (spec[i] - '0');
        }
        if (decimals < 0) {
            if (v.kind == ValueKind::Float || v.kind == ValueKind::Ticks) put(std::snprintf(buf, sizeof(buf), "%g", x));
            else put(std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(x)));
            return;
        }
        if (group) return appendGrouped(out, locale, x, decimals);
        put(std::snprintf(buf, sizeof(buf), "%.*f", decimals, x));
        return;
    }
    binder.format(v, out);
}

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
    f32 dash[2] = {}, dashSpeed = 0.0f, blur = 0.0f;
    f32 spin = 0.0f, zoom[2] = {1.0f, 1.0f}, shift[2] = {}, lean = 0.0f, tilt[2] = {}; // Visual: turn, zoom, shift, lean, tilt

    void solid(u32 color) { fill = PaintKind::Solid, fill0 = color, fill1 = 0, paint = over = nullptr; }
};

// x' = m[0] x + m[2] y, y' = m[1] x + m[3] y: zoomed, tilted, slanted, then turned. false: it changes nothing
bool linearOf(f32 turn, f32 lean, f32 tiltX, f32 tiltY, f32 zoomX, f32 zoomY, f32 m[4]) {
    const bool changes = turn != 0.0f || lean != 0.0f || tiltX != 0.0f || tiltY != 0.0f || zoomX != zoomY;
    constexpr f32 kRad = 3.14159265358979f / 180.0f;
    const f32 co = std::cos(turn * kRad), si = std::sin(turn * kRad), slant = std::tan(lean * kRad);
    const f32 sx = zoomX * std::cos(tiltY * kRad), sy = zoomY * std::cos(tiltX * kRad); // seen from far away: no perspective
    m[0] = co * sx, m[1] = si * sx, m[2] = (-co * slant - si) * sy, m[3] = (-si * slant + co) * sy;
    return changes;
}

// Puts a quad through a linear map about (px, py). Any such map is a stretch, a shear and a turn, which a quad has
void bend(Quad& q, const f32 m[4], f32 px, f32 py) {
    const f32 cx = q.rect[0] + q.rect[2] * 0.5f - px, cy = q.rect[1] + q.rect[3] * 0.5f - py;
    const f32 co = std::cos(q.rotation), si = std::sin(q.rotation), slant = quadShear(q.flags);
    const f32 ax = m[0] * co + m[2] * si, ay = m[1] * co + m[3] * si; // where its own x axis goes, and its y axis
    const f32 rx = -slant * co - si, ry = -slant * si + co, bx = m[0] * rx + m[2] * ry, by = m[1] * rx + m[3] * ry;
    const f32 sx = std::sqrt(ax * ax + ay * ay), ux = ax / std::max(sx, 1e-9f), uy = ay / std::max(sx, 1e-9f);
    f32 across = bx * ux + by * uy, down = by * ux - bx * uy;
    if (sx < 1e-5f || std::fabs(down) < 1e-5f) { // seen from the side
        q.clip[0] = q.clip[1] = q.clip[2] = q.clip[3] = 0.0f;
        q.rect[2] = q.rect[3] = 0.0f;
        return;
    }
    const u32 kind = q.flags & kQuadKinds;
    if (down < 0.0f) { // mirrored: upside down in its own box
        across = -across, down = -down;
        std::swap(q.uv[1], q.uv[3]);
        std::swap(q.radii[0], q.radii[3]);
        std::swap(q.radii[1], q.radii[2]);
        if (kind == kQuadMask) {
            if ((q.flags & (3u << 4)) == kMaskSweep) q.gradient[0] = 3.14159265358979f - q.gradient[0], q.gradient[1] = -q.gradient[1];
        } else {
            q.gradient[1] = 1.0f - q.gradient[1];
            if (((q.flags >> 4) & 3u) == 1u) q.gradient[3] = 1.0f - q.gradient[3];
        }
    }
    const f32 w = q.rect[2] * sx, h = q.rect[3] * down, scale = std::sqrt(sx * down);
    q.rect[0] = px + m[0] * cx + m[2] * cy - w * 0.5f, q.rect[1] = py + m[1] * cx + m[3] * cy - h * 0.5f;
    q.rect[2] = w, q.rect[3] = h;
    q.rotation = std::atan2(uy, ux);
    q.flags = (q.flags & ~kQuadShearMask) | quadShearBits(-across / down);
    for (f32& r : q.radii) r *= scale;
    q.strokeWidth *= scale, q.softness *= scale, q.sdfScale *= scale;
}

bool samePaint(const Paint& a, const Paint& b) {
    if (a.kind != b.kind || a.stops.size() != b.stops.size() || std::memcmp(a.p, b.p, sizeof(a.p)) != 0) return false;
    for (size_t i = 0; i < a.stops.size(); ++i)
        if (a.stops[i].at != b.stops[i].at || a.stops[i].color.rgba != b.stops[i].color.rgba) return false;
    return a.c0.rgba == b.c0.rgba && a.c1.rgba == b.c1.rgba;
}

VectorPaint vectorPaint(const Paint& p) { // colors are resolved
    VectorPaint out;
    out.kind = p.kind == PaintKind::Solid    ? VectorPaintKind::Solid
               : p.kind == PaintKind::Linear ? VectorPaintKind::Linear
               : p.kind == PaintKind::Radial ? VectorPaintKind::Radial
               : p.kind == PaintKind::Conic  ? VectorPaintKind::Conic
                                             : VectorPaintKind::None;
    out.color = p.c0.rgba;
    std::memcpy(out.p, p.p, sizeof(out.p));
    if (p.stops.empty()) out.stops = {{0.0f, p.c0.rgba}, {1.0f, p.c1.rgba}};
    for (const PaintStop& s : p.stops) out.stops.push_back({s.at, s.color.rgba});
    return out;
}
u64 paintKey(const Paint& p, u64 seed) {
    seed = hashBytes(&p.kind, sizeof(p.kind), hashBytes(p.p, sizeof(p.p), seed));
    seed = hashBytes(&p.c0.rgba, 4, hashBytes(&p.c1.rgba, 4, seed));
    for (const PaintStop& s : p.stops) seed = hashBytes(&s.at, 4, hashBytes(&s.color.rgba, 4, seed));
    return seed;
}

const Animation* findAnimation(const std::vector<Animation>& own, const std::vector<Animation>& theme, const std::string& name) {
    for (const Animation& a : own)
        if (a.name == name) return &a;
    for (const Animation& a : theme)
        if (a.name == name) return &a;
    return nullptr;
}

// An animation's values at its time, over the node's look
void applyAnimation(Look& v, const Animation& a, f32 t, const Theme& theme) {
    if (!a.path.empty()) {
        f32 degrees = 0.0f;
        animationPathPoint(a, animationPhase(a, t), v.moveX, v.moveY, degrees);
        if (a.pathTurns) v.turn = degrees;
    }
    for (const AnimTrack& track : a.tracks) {
        const AnimValue value = animationValue(a, track, t);
        const f32 number = value.number;
        const u32 color = isColorProp(track.prop) ? lerpColor(theme.color(*value.c0), theme.color(*value.c1), value.mix) : 0u;
        switch (track.prop) {
        case AnimProp::Opacity: v.opacity = number; break;
        case AnimProp::Brightness: v.brightness = number; break;
        case AnimProp::Radius:
            for (f32& r : v.radii) r = number;
            break;
        case AnimProp::Fill: v.solid(color); break;
        case AnimProp::Color: v.textColor = color; break;
        case AnimProp::Tint: v.tint = color; break;
        case AnimProp::X: v.moveX = number; break;
        case AnimProp::Y: v.moveY = number; break;
        case AnimProp::Scale: v.scale = std::max(0.0f, number); break;
        case AnimProp::Rotation: v.turn = number; break;
        case AnimProp::Sweep: v.sweep = number; break;
        case AnimProp::Turn: v.spin = number; break;
        case AnimProp::ZoomX: v.zoom[0] = number; break;
        case AnimProp::ZoomY: v.zoom[1] = number; break;
        case AnimProp::Skew: v.lean = std::clamp(number, -80.0f, 80.0f); break;
        case AnimProp::TiltX: v.tilt[0] = number; break;
        case AnimProp::TiltY: v.tilt[1] = number; break;
        }
    }
}

// The point is inside a box with these corner radii
bool insideRound(const Rect& r, const f32 radii[4], f32 x, f32 y) {
    if (!r.contains(x, y)) return false;
    const f32 px = x - r.x - r.w * 0.5f, py = y - r.y - r.h * 0.5f;
    const f32 corner = std::min(px > 0.0f ? (py > 0.0f ? radii[2] : radii[1]) : (py > 0.0f ? radii[3] : radii[0]), std::min(r.w, r.h) * 0.5f);
    const f32 dx = std::fabs(px) - r.w * 0.5f + corner, dy = std::fabs(py) - r.h * 0.5f + corner;
    return dx <= 0.0f || dy <= 0.0f || dx * dx + dy * dy <= corner * corner;
}

// What a keycap says for an input the theme has no picture or text for
std::string_view inputLabel(std::string_view input) {
    static constexpr std::pair<std::string_view, std::string_view> kShort[] = {
        {"mouse.Left", "LMB"}, {"mouse.Right", "RMB"}, {"mouse.Middle", "MMB"}, {"mouse.WheelUp", "Wheel \xE2\x86\x91"}, {"mouse.WheelDown", "Wheel \xE2\x86\x93"},
        {"key.Control", "Ctrl"}, {"key.Escape", "Esc"}, {"key.Up", "\xE2\x86\x91"}, {"key.Down", "\xE2\x86\x93"}, {"key.Left", "\xE2\x86\x90"},
        {"key.Right", "\xE2\x86\x92"}, {"pad.LeftTrigger", "LT"}, {"pad.RightTrigger", "RT"}, {"pad.LeftShoulder", "LB"}, {"pad.RightShoulder", "RB"},
        {"pad.LeftStick", "L"}, {"pad.RightStick", "R"}, {"pad.LeftThumb", "L3"}, {"pad.RightThumb", "R3"}, {"pad.DPadUp", "D-pad \xE2\x86\x91"},
        {"pad.DPadDown", "D-pad \xE2\x86\x93"}, {"pad.DPadLeft", "D-pad \xE2\x86\x90"}, {"pad.DPadRight", "D-pad \xE2\x86\x92"}, {"pad.DPad", "D-pad"}};
    for (const auto& [name, label] : kShort)
        if (name == input) return label;
    const size_t dot = input.find('.');
    return dot == std::string_view::npos || dot + 1 == input.size() ? input : input.substr(dot + 1);
}

// The transition of one property of a node: its own rule, or the node's general one
TransitionRule ruleOf(const Node& d, u32 prop) {
    for (const TransitionRule& r : d.transitions)
        if (r.prop == prop) return r;
    TransitionRule r;
    r.prop = prop;
    r.time = d.transition;
    r.delay = d.transitionDelay;
    r.ease = d.transitionEase;
    return r;
}

bool movesPoints(const Node& d) {
    const Visual& v = d.visual;
    return v.turn != 0.0f || !d.turnField.empty() || (v.lean != 0.0f && d.kind != NodeKind::Text) || v.tilt[0] != 0.0f || v.tilt[1] != 0.0f || v.zoom[0] != 1.0f || v.zoom[1] != 1.0f ||
           v.shift[0] != 0.0f || v.shift[1] != 0.0f;
}

Look lookOf(const Visual& v) {
    Look l;
    l.fill = v.fill.kind;
    l.fill0 = v.fill.c0.rgba;
    l.fill1 = v.fill.c1.rgba;
    std::memcpy(l.gradient, v.fill.p, sizeof(l.gradient));
    l.strokeWidth = v.strokeWidth;
    l.strokeColor = v.strokeColor.rgba;
    std::memcpy(l.radii, v.radii, sizeof(l.radii));
    l.opacity = v.opacity;
    l.brightness = v.brightness;
    l.textColor = v.textColor.rgba;
    l.tint = v.tint.rgba;
    l.shadows = &v.shadows;
    if (!v.fill.stops.empty()) l.paint = &v.fill;
    l.inner = &v.innerShadows;
    l.side = v.strokeSide;
    std::memcpy(l.dash, v.dash, sizeof(l.dash));
    l.dashSpeed = v.dashSpeed, l.blur = v.backdropBlur;
    l.spin = v.turn, l.lean = v.lean;
    std::memcpy(l.zoom, v.zoom, sizeof(l.zoom));
    std::memcpy(l.shift, v.shift, sizeof(l.shift));
    std::memcpy(l.tilt, v.tilt, sizeof(l.tilt));
    return l;
}

// mask: bit p blends the property kTransitionPropNames[p] (fill, stroke, radius, shadow, opacity, brightness, color, tint, transform)
void lerpLook(Look& a, const Visual& b, f32 t, u32 mask = (1u << kTransitionProps) - 1u) {
    if (t <= 0.0f) return;
    if ((mask & 1u) && (b.fill.kind != PaintKind::None || a.fill != PaintKind::None)) {
        if (a.paint || !b.fill.stops.empty()) { // colors of a picture can't blend: the new one appears over the old one
            if (const Paint* from = a.over ? a.over : a.paint; !from || !samePaint(*from, b.fill)) {
                if (t < 1.0f) a.over = &b.fill, a.overMix = t;
                else {
                    a.fill = b.fill.kind, a.fill0 = b.fill.c0.rgba, a.fill1 = b.fill.c1.rgba;
                    std::memcpy(a.gradient, b.fill.p, sizeof(a.gradient));
                    a.paint = b.fill.stops.empty() ? nullptr : &b.fill, a.over = nullptr;
                }
            }
        } else if (a.fill == b.fill.kind) {
            a.fill0 = lerpColor(a.fill0, b.fill.c0.rgba, t);
            a.fill1 = lerpColor(a.fill1, b.fill.c1.rgba, t);
        } else if (t >= 0.5f) {
            a.fill = b.fill.kind;
            a.fill0 = b.fill.c0.rgba;
            a.fill1 = b.fill.c1.rgba;
            std::memcpy(a.gradient, b.fill.p, sizeof(a.gradient));
        }
    }
    if (mask & 2u) {
        a.strokeWidth += (b.strokeWidth - a.strokeWidth) * t;
        a.strokeColor = lerpColor(a.strokeColor, b.strokeColor.rgba, t);
        if (t >= 0.5f) std::memcpy(a.dash, b.dash, sizeof(a.dash)), a.dashSpeed = b.dashSpeed, a.side = b.strokeSide;
    }
    if (mask & 4u)
        for (int i = 0; i < 4; ++i) a.radii[i] += (b.radii[i] - a.radii[i]) * t;
    if (mask & 16u) a.opacity += (b.opacity - a.opacity) * t;
    if (mask & 32u) a.brightness += (b.brightness - a.brightness) * t;
    if (mask & 64u) a.textColor = lerpColor(a.textColor, b.textColor.rgba, t);
    if (mask & 128u) a.tint = lerpColor(a.tint, b.tint.rgba, t);
    if ((mask & 8u) && t >= 0.5f) a.shadows = &b.shadows, a.inner = &b.innerShadows;
    if (mask & 8u) a.blur += (b.backdropBlur - a.blur) * t;
    if (mask & 256u) {
        a.spin += (b.turn - a.spin) * t, a.lean += (b.lean - a.lean) * t;
        for (int i = 0; i < 2; ++i) a.zoom[i] += (b.zoom[i] - a.zoom[i]) * t, a.shift[i] += (b.shift[i] - a.shift[i]) * t, a.tilt[i] += (b.tilt[i] - a.tilt[i]) * t;
    }
}

// Theme tokens to real colors (before state blending)
void resolveVisual(Visual& v, const Theme& theme) {
    v.fill.c0.rgba = theme.color(v.fill.c0, v.fill.c0.rgba);
    v.fill.c1.rgba = theme.color(v.fill.c1, v.fill.c1.rgba);
    v.strokeColor.rgba = theme.color(v.strokeColor, v.strokeColor.rgba);
    v.textColor.rgba = v.hasTextColor ? theme.color(v.textColor, v.textColor.rgba) : 0xFFFFFFFFu;
    v.tint.rgba = v.hasTint ? theme.color(v.tint, v.tint.rgba) : 0xFFFFFFFFu;
    for (Shadow& s : v.shadows) s.color.rgba = theme.color(s.color, s.color.rgba);
    for (Shadow& s : v.innerShadows) s.color.rgba = theme.color(s.color, s.color.rgba);
    for (PaintStop& s : v.fill.stops) s.color.rgba = theme.color(s.color, s.color.rgba);
}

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

} // namespace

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
    bool wantsMouse = false, wantsKeyboard = false;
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
    f64 time = 0.0, nextReload = 0.0;
    f32 viewX = 0, viewY = 0, viewW = 1, viewH = 1;
    f32 viewProj[4][4] = {};
    std::vector<WorldDraw> world;
    FrameStats stats;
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
    u32 atlasRebuilds = 0; // atlas.rebuilds() the shaped text was made with
    // Buffers kept between frames
    std::vector<Scratch> scratch; // per tree depth
    std::vector<Screen*> order;
    std::string textBuf, pathBuf, mapKey, promptBuf, inputsBuf, actionBuf, fieldBuf, clipBuf;

    Impl(Host& h, const Binder& b) : host(h), binder(b) { atlas.setHost(&host); }

    Screen* find(ScreenId id) {
        for (Screen& s : screens)
            if (s.id == id) return &s;
        return nullptr;
    }

    Scratch& scratchAt(u32 depth) { return scratch[depth]; } // sized in loadScreen (deepest node + 1)

    void warn(const std::string& message) { host.log(LogLevel::Warn, message); }

    void ensureTheme() {
        if (themeLoaded) return;
        themeLoaded = true;
        std::vector<std::string> errors;
        loadTheme(theme, host, &errors, usedVariants);
        for (const std::string& e : errors) warn("UI: " + e);
        themeTime = host.fileTime(kThemeFile);
    }

    void loadScreen(Screen& s) {
        ensureTheme(); // number tokens ($radius) are resolved when reading
        if (s.hasDraft) parseDocument(s.draft, s.path, s.doc, host, &theme);
        else loadDocument(s.path, s.doc, host, &theme);
        s.fileTime = host.fileTime(s.path);
        for (const std::string& e : s.doc.errors) warn("UI: " + e);
        s.baseNodes.clear();
        s.atHeld.clear();
        s.baseW = s.doc.boardW, s.baseH = s.doc.boardH;
        if (s.doc.hasAt) s.baseNodes = s.doc.nodes;
        startLocals(s);
        s.isTip.assign(s.doc.nodes.size(), 0);
        s.windows.clear();
        s.leaving.clear();
        s.lostFocus = {};
        s.tip = s.tipOwner = -1;
        s.popups.clear();
        s.widths.clear();
        for (size_t i = 1; i < s.doc.nodes.size(); ++i) {
            const Node& d = s.doc.nodes[i];
            if (d.popup) s.isTip[i] = 1;
            if (d.opens.empty()) continue;
            const i32 frame = docNode(s, d.opens);
            if (frame > 0) s.isTip[static_cast<size_t>(frame)] = 1;
            else s.doc.errors.push_back(s.path + ": " + d.name + ": no frame named '" + d.opens + "' to open");
        }
        for (const Node& d : s.doc.nodes) {
            if (d.tooltip.empty()) continue;
            size_t at = 1;
            while (at < s.doc.nodes.size() && s.doc.nodes[at].name != d.tooltip) ++at;
            if (at < s.doc.nodes.size()) s.isTip[at] = 1;
            else s.doc.errors.push_back(s.path + ": " + d.name + ": no frame named '" + d.tooltip + "' for its tooltip");
        }
        prepareNodes(s);
        s.rebuild = true;
        s.focus = s.hover = s.pressed = s.editing = -1;
        // The laid-out nodes index the old document (RNode::src): drop them, or queries before the next layout (boxes, info, press)
        // read past the new one. The editor rereads boxes right after an edit sets a draft (a crash on add + delete)
        s.nodes.clear();
    }

    static i32 docNode(const Screen& s, const std::string& name) {
        for (size_t i = 1; i < s.doc.nodes.size(); ++i)
            if (s.doc.nodes[i].name == name) return static_cast<i32>(i);
        return -1;
    }

    // The screen's own values and machines; one that was there before a reload keeps what it was
    static void startLocals(Screen& s) {
        std::vector<LocalState> old = std::move(s.locals);
        s.locals.clear();
        for (const LocalValue& d : s.doc.locals) {
            LocalState l;
            l.name = d.name;
            l.kind = d.kind == WhenValue::Bool ? ValueKind::Bool : d.kind == WhenValue::String ? ValueKind::String : ValueKind::Float;
            l.number = static_cast<f32>(d.number), l.on = d.number != 0.0, l.text = d.text;
            for (LocalState& o : old)
                if (o.name == l.name && o.kind == l.kind) l = std::move(o);
            s.locals.push_back(std::move(l));
        }
        std::vector<MachineRun> runs = std::move(s.machines);
        s.machines.clear();
        for (const Machine& m : s.doc.machines) {
            MachineRun run;
            run.field = "machine." + m.name;
            run.state = m.states[0];
            for (const MachineRun& o : runs)
                if (const auto at = std::find(m.states.begin(), m.states.end(), o.state); o.field == run.field && at != m.states.end())
                    run.state = o.state, run.time = o.time, run.at = static_cast<u32>(at - m.states.begin());
            s.machines.push_back(std::move(run));
        }
    }

    // What the runtime derives from the document's nodes: after reading them, and when the screen's shape changes their "at" lines
    void prepareNodes(Screen& s) {
        // A virtual list needs a scroll area around it and rows of one size
        s.isVirtual.assign(s.doc.nodes.size(), 0);
        s.hasView.assign(s.doc.nodes.size(), 0);
        for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
            const Node& d = s.doc.nodes[i];
            if (d.widget == WidgetKind::List && d.view.any()) s.hasView[i] = 1;
            if (d.rowFor != RowFor::Row && d.parent >= 0 && s.doc.nodes[static_cast<size_t>(d.parent)].widget == WidgetKind::List) s.hasView[static_cast<size_t>(d.parent)] = 2;
        }
        for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
            const Node& d = s.doc.nodes[i];
            if (!d.virtualRows) continue;
            i32 area = d.parent;
            while (area >= 0 && s.doc.nodes[static_cast<size_t>(area)].widget != WidgetKind::Scroll) area = s.doc.nodes[static_cast<size_t>(area)].parent;
            const Node* row = i + 1 < d.end ? &s.doc.nodes[i + 1] : nullptr;
            const char* problem = nullptr;
            if (d.widget != WidgetKind::List) problem = "is for lists";
            else if (area < 0) problem = "needs a scroll area around the list";
            else if (s.hasView[i] == 2) problem = "needs rows of one template (no \"rowFor\")";
            else if (d.layout != LayoutKind::Flex || d.reverse) problem = "needs \"layout column\", \"layout row\" or \"layout row wrap\"";
            else if (s.doc.nodes[static_cast<size_t>(area)].scrollHorizontal != (!d.column && !d.wrap) || (d.column && d.wrap)) problem = "needs a layout that grows the way its scroll area scrolls";
            else if (row && ((d.column || d.wrap) ? row->hMode : row->wMode) != SizeMode::Fixed) problem = "needs rows with a fixed size along the scrolling";
            else if (row && d.wrap && row->wMode != SizeMode::Fixed) problem = "needs cells with a fixed width to wrap them";
            if (!problem) {
                s.isVirtual[i] = row ? 1 : 0; // without a row there is nothing to measure
                continue;
            }
            const std::string message = s.path + ": " + d.name + ": virtual " + problem;
            if (std::find(s.doc.errors.begin(), s.doc.errors.end(), message) == s.doc.errors.end()) s.doc.errors.push_back(message);
        }
        // Build per-state drawing values in advance
        s.stateVisuals.clear();
        s.stateIndex.assign(s.doc.nodes.size(), -1);
        u32 maxDepth = 0;
        s.bends = s.hasLeave = false;
        for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
            Node& d = s.doc.nodes[i];
            s.hasLeave |= d.leaveTime > 0.0f;
            s.bends |= movesPoints(d) || d.mirror == Node::MirrorMode::Off;
            maxDepth = std::max(maxDepth, d.depth);
            resolveVisual(d.visual, theme);
            if (d.states.empty()) continue;
            std::array<Visual, static_cast<size_t>(State::Count)> visuals;
            for (int st = 0; st < static_cast<int>(State::Count); ++st) {
                Node copy = d;
                for (const StateOverride& o : d.states)
                    if (static_cast<int>(o.state) == st)
                        for (const std::string& line : o.lines) applyProperty(copy, line, &theme);
                resolveVisual(copy.visual, theme);
                visuals[static_cast<size_t>(st)] = copy.visual;
            }
            s.stateIndex[i] = static_cast<i32>(s.stateVisuals.size());
            s.stateVisuals.push_back(std::move(visuals));
        }
        if (scratch.size() < maxDepth + 1) scratch.resize(maxDepth + 1);
    }

    // The nodes as their "at" lines make them on a screen of this shape
    void applyShape(Screen& s, f32 aspect) {
        if (s.baseNodes.empty()) return;
        bool changed = s.atHeld.empty();
        size_t k = 0;
        for (const Node& d : s.baseNodes)
            for (const AtRule& rule : d.ats) {
                const u8 holds = rule.holds(aspect) ? 1 : 0;
                if (k == s.atHeld.size()) s.atHeld.push_back(holds);
                else changed |= std::exchange(s.atHeld[k], holds) != holds;
                ++k;
            }
        if (!changed) return;
        for (size_t i = 0; i < s.baseNodes.size(); ++i)
            if (!s.baseNodes[i].ats.empty()) s.doc.nodes[i] = applyAtRules(s.baseNodes[i], aspect, &theme);
        const Node& board = s.doc.nodes[0];
        const bool sized = board.w != s.baseNodes[0].w || board.h != s.baseNodes[0].h;
        s.doc.boardW = sized ? board.w : s.baseW, s.doc.boardH = sized ? board.h : s.baseH;
        prepareNodes(s);
        for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
        s.rebuild = true;
    }

    // ---------------------------------------------------------------- Bindings

    bool resolve(Screen& s, const RNode& n, const std::string& path, Value& v) {
        if (n.item && binder.resolve(n.item, path, v)) return true;
        if (s.vm && binder.resolve(s.vm, path, v)) return true;
        for (LocalState& l : s.locals)
            if (l.name == path) return v = l.value(), true;
        for (MachineRun& m : s.machines)
            if (m.field == path) {
                v = {};
                v.kind = ValueKind::String;
                v.size = static_cast<u32>(sizeof(m.state));
                v.data = &m.state;
                return true;
            }
        return false;
    }
    // Path given as a piece of another string: goes through a kept buffer
    bool resolve(Screen& s, const RNode& n, std::string_view path, Value& v) {
        pathBuf.assign(path);
        return resolve(s, n, pathBuf, v);
    }

    void bindingError(Screen& s, const std::string& message) {
        for (const std::string& e : s.bindingErrors)
            if (e == message) return;
        s.bindingErrors.push_back(message);
        warn("UI " + s.path + ": " + message);
    }
    void missingField(Screen& s, std::string_view path, const char* where = nullptr) {
        if (!s.vm) return;
        std::string message = "no field '" + std::string(path) + "' in " + binder.typeName(s.vm);
        if (where) message += where;
        bindingError(s, message);
    }

    // Moves a node's animation clock: a new name restarts it, no name stops it
    static void advanceAnimation(RNode& n, const std::string& name, f32 dt) {
        if (name.empty()) {
            n.playing.clear();
            n.animTime = 0.0f;
            return;
        }
        if (n.playing != name) {
            n.playing = name;
            n.animTime = 0.0f;
        }
        n.animTime += dt;
    }

    // Seconds a node waits before its animation and its show look begin: "playDelay", more for each row or sibling before it
    static f32 waitOf(const Screen& s, i32 index) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (d.playDelay <= 0.0f && d.playStagger <= 0.0f) return 0.0f;
        i32 before = 0;
        if (d.playStagger > 0.0f && n.parent >= 0) {
            const RNode& pn = s.nodes[static_cast<size_t>(n.parent)];
            for (i32 c = n.parent + 1; c < index; c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) before += s.nodes[static_cast<size_t>(c)].visible ? 1 : 0;
            if (n.listIndex >= 0 && s.doc.nodes[pn.src].widget != WidgetKind::List) { // inside a row
                before = n.place;
                i32 a = n.parent;
                while (a >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].widget != WidgetKind::List) a = s.nodes[static_cast<size_t>(a)].parent;
                if (a >= 0) before -= static_cast<i32>(s.nodes[static_cast<size_t>(a)].virtualFirst); // only the rows that were made count
            }
        }
        return d.playDelay + d.playStagger * static_cast<f32>(before);
    }

    // Plays an animation on (restarting it when it is another one) and fires the events it passes
    void playOn(Screen& s, i32 index, const std::string& name, f32 dt) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const bool starts = !name.empty() && n.playing != name;
        advanceAnimation(n, name, starts ? 0.0f : dt);
        if (starts) n.animTime = -waitOf(s, index);
        const f32 from = starts ? n.animTime - 1e-4f : n.animTime - dt;
        if (starts) n.animTime += dt;
        if (name.empty()) return;
        const Animation* a = findAnimation(s.doc.animations, theme.animations, name);
        if (!a || (a->events.empty() && a->endAction.empty())) return;
        const f32 t0 = from - a->delay, t1 = n.animTime - a->delay, d = std::max(a->duration, 1e-3f), length = a->length();
        const bool ends = a->ends();
        for (int round = std::max(0, static_cast<int>(std::floor(t0 / d))), tries = 0; static_cast<f32>(round) * d <= t1 && tries < 8; ++round, ++tries) {
            if (ends && static_cast<f32>(round) * d >= length) break;
            for (const AnimEvent& e : a->events)
                if (const f32 at = static_cast<f32>(round) * d + std::min(e.time, d); at > t0 && at <= t1) emit(s, index, e.action);
        }
        if (ends && !a->endAction.empty() && t0 < length && t1 >= length) emit(s, index, a->endAction);
    }

    // The screen's machines: which steps are due
    void enterState(Screen& s, size_t machine, u32 state) {
        const Machine& m = s.doc.machines[machine];
        MachineRun& run = s.machines[machine];
        run.at = state;
        run.state = m.states[state];
        run.time = 0.0f;
        if (m.enter[state].empty()) return;
        Action a;
        a.name = m.enter[state];
        a.screen = s.id;
        actions.push_back(std::move(a));
        s.triggers.push_back(m.enter[state]); // the other machines hear it at the next frame
    }
    void runMachines(Screen& s, f32 dt) {
        if (s.machines.empty()) return s.triggers.clear();
        if (s.nodes.empty()) return;
        const std::vector<std::string> heard = std::exchange(s.triggers, {});
        const size_t fired = actions.size();
        for (size_t i = 0; i < s.machines.size(); ++i) {
            MachineRun& run = s.machines[i];
            const Machine& m = s.doc.machines[i];
            run.time += dt;
            for (int pass = 0; pass < 8; ++pass) { // several steps in a frame, but not around in circles
                const MachineStep* due = nullptr;
                for (const MachineStep& step : m.steps) {
                    if (step.from >= 0 ? static_cast<u32>(step.from) != run.at : step.to == run.at) continue;
                    bool yes = false;
                    if (!step.action.empty() && pass == 0) {
                        yes = std::find(heard.begin(), heard.end(), step.action) != heard.end();
                        for (size_t a = 0; a < fired && !yes; ++a) yes = actions[a].screen == s.id && actions[a].name == step.action;
                    }
                    if (step.hasWhen) yes = whenHolds(s, s.nodes[0], step.when);
                    if (step.after >= 0.0f) yes = run.time >= step.after;
                    if (yes) {
                        due = &step;
                        break;
                    }
                }
                if (!due) break;
                enterState(s, i, due->to);
            }
        }
    }

    // A press on a node with "setLocal" lines
    void setLocals(Screen& s, const Node& d) {
        for (const LocalSet& set : d.localSets) {
            LocalState* l = nullptr;
            for (LocalState& one : s.locals)
                if (one.name == set.name) l = &one;
            if (!l) {
                bindingError(s, "setLocal " + set.name + ": the screen has no such \"local\"");
                continue;
            }
            if (set.op == LocalSet::Op::Toggle) l->on = !l->on, l->number = l->number != 0.0f ? 0.0f : 1.0f;
            else if (set.op == LocalSet::Op::Add) l->number += static_cast<f32>(set.number);
            else if (l->kind == ValueKind::String) l->text = set.kind == WhenValue::String ? set.text : set.kind == WhenValue::Bool ? (set.number != 0.0 ? "true" : "false") : writtenNumber(set.number);
            else l->number = static_cast<f32>(set.number), l->on = set.number != 0.0;
        }
    }
    static std::string writtenNumber(f64 v) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%g", v);
        return buffer;
    }

    // A "when" condition against the view model (a missing field does not hold)
    bool whenHolds(Screen& s, const RNode& n, const WhenRule& w) {
        Value v;
        if (!resolve(s, n, w.field, v)) {
            missingField(s, w.field);
            return false;
        }
        if (w.cmp == Cmp::Truthy) return truthy(v);
        if (w.kind == WhenValue::String) {
            const bool same = v.kind == ValueKind::String && *static_cast<const std::string*>(v.data) == w.text;
            return w.cmp == Cmp::Eq ? same : !same;
        }
        const f64 a = w.kind == WhenValue::Bool ? (truthy(v) ? 1.0 : 0.0) : numberOf(v), b = w.number;
        switch (w.cmp) {
        case Cmp::Eq: return a == b;
        case Cmp::Ne: return a != b;
        case Cmp::Lt: return a < b;
        case Cmp::Le: return a <= b;
        case Cmp::Gt: return a > b;
        default: return a >= b;
        }
    }

    // What "hidden" and "visible <field>" ask for (not the hide blend still running)
    bool wants(Screen& s, const RNode& n, const Node& d) {
        return !d.hidden && (d.hasVisibleWhen ? whenHolds(s, n, d.visibleWhen) : d.visibleField.empty() || flag(s, n, d.visibleField));
    }

    bool flag(Screen& s, const RNode& n, const std::string& field) {
        if (field.empty()) return false;
        const bool negate = field[0] == '!';
        Value v;
        const bool found = negate ? resolve(s, n, std::string_view(field).substr(1), v) : resolve(s, n, field, v);
        if (!found) {
            missingField(s, negate ? std::string_view(field).substr(1) : std::string_view(field));
            return negate;
        }
        return truthy(v) != negate;
    }

    void appendOptionLabel(Screen& s, i32 index, std::string& out) { // current selection of the nearest select box
        for (i32 a = index; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent) {
            const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(a)].src];
            if (d.widget != WidgetKind::Select || d.options.empty()) continue;
            Value v;
            u32 choice = 0;
            if (resolve(s, s.nodes[static_cast<size_t>(a)], d.field, v))
                choice = static_cast<u32>(std::clamp<f64>(numberOf(v), 0.0, static_cast<f64>(d.options.size() - 1)));
            out += host.text(d.options[choice]);
            return;
        }
    }

    // "{field:map name}": the theme's map entry for the value (its strings key or text); the value as it is when no entry holds it
    // and there is no "*" entry
    void appendMapped(Screen& s, std::string& out, const Value& v, std::string_view mapName) {
        mapKey.clear();
        appendValue(mapKey, v, {}, binder, locale);
        const MapEntry* star = nullptr;
        bool known = false;
        for (const MapEntry& e : theme.maps) {
            if (e.name != mapName) continue;
            known = true;
            if (e.value == mapKey) {
                out += host.text(e.result);
                return;
            }
            if (e.value == "*") star = &e;
        }
        if (!known) bindingError(s, "no map '" + std::string(mapName) + "' in the theme");
        if (star) out += host.text(star->result);
        else out += mapKey;
    }

    // Text of a text node with bindings resolved, written into out (kept capacity: no allocations once warm)
    void resolveText(Screen& s, i32 index, std::string& out) {
        out.clear();
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (d.widget == WidgetKind::TextInput) { // the field value as is (placeholder text if empty)
            n.placeholder = false;
            const bool editing = s.editing == index;
            if (editing) startEdit(s);
            const std::string* value = inputText(s, n, d, editing);
            if (value && (editing || !value->empty())) {
                showInput(d, *value, editing, out);
                return;
            }
            if (!value && s.vm) {
                bindingError(s, "text input '" + d.field + "' is not a string field in " + binder.typeName(s.vm));
            }
            n.placeholder = true;
            if (!d.placeholderKey.empty()) out += host.text(d.placeholderKey);
            return;
        }
        expandText(s, index, !d.textKey.empty() ? host.text(d.textKey) : d.textContent, out);
        if (out.find("<action:") != std::string::npos) expandPrompts(s, d, out);
    }

    // ---- Text inputs

    static bool isNumber(const Value& v) {
        return (v.kind == ValueKind::Int || v.kind == ValueKind::UInt || v.kind == ValueKind::Float) && (!v.enumNames || v.enumNames->empty());
    }

    // The text an input edits: its string field, or what is typed for a number field. nullptr: neither
    std::string* inputText(Screen& s, const RNode& n, const Node& d, bool editing) {
        Value v;
        if (!resolve(s, n, d.field, v)) return nullptr;
        if (v.kind == ValueKind::String) return static_cast<std::string*>(v.data);
        if (!isNumber(v)) return nullptr;
        if (editing) return &edit.buffer;
        fieldBuf.clear();
        appendValue(fieldBuf, v, {}, binder, locale);
        return &fieldBuf;
    }
    InputType inputTypeOf(Screen& s, const RNode& n, const Node& d) {
        Value v;
        if (d.inputType != InputType::Text || !resolve(s, n, d.field, v) || !isNumber(v)) return d.inputType;
        return v.kind == ValueKind::Float ? InputType::Number : InputType::Integer;
    }

    // Makes `edit` the state of the input the screen types in now (nothing when it is already)
    void startEdit(Screen& s) {
        const NodeKey key = keyOf(s, s.editing);
        if (edit.at == key) return;
        edit = {};
        edit.at = key;
        edit.touched = time;
        const RNode& n = s.nodes[static_cast<size_t>(s.editing)];
        const Node& d = s.doc.nodes[n.src];
        Value v;
        if (resolve(s, n, d.field, v) && isNumber(v)) appendValue(edit.buffer, v, {}, binder, locale);
        if (const std::string* text = inputText(s, n, d, true)) edit.caret = edit.anchor = text->size();
    }

    // What an input shows: dots for a password, and the letters being composed at the caret
    void showInput(const Node& d, const std::string& text, bool editing, std::string& out) {
        const auto add = [&](const char* from, size_t bytes) {
            if (d.inputType != InputType::Password) out.append(from, bytes);
            else
                for (u32 left = countCharacters(from, bytes); left > 0; --left) out += "\xE2\x80\xA2";
        };
        if (!editing) return add(text.data(), text.size());
        const size_t caret = onCharacter(text, edit.caret), anchor = onCharacter(text, edit.anchor);
        add(text.data(), caret);
        add(edit.compose.data(), edit.compose.size());
        add(text.data() + caret, text.size() - caret);
        const u32 at = countCharacters(text.data(), caret), other = countCharacters(text.data(), anchor);
        const u32 composed = countCharacters(edit.compose.data(), edit.compose.size());
        edit.composeFrom = at, edit.composeTo = at + composed;
        edit.caretGlyph = at + std::min(edit.composeCaret, composed);
        edit.selectFrom = composed ? 0 : std::min(at, other), edit.selectTo = composed ? 0 : std::max(at, other);
    }

    // The box a text is laid out in. Vertical writing is laid out like any other in a box on its side, which emitText turns upright: along the
    // box's x goes down the screen, and its lines go from right to left
    static bool isColumn(const RNode& n, const Node& d) { return d.vertical && !n.shaped.plain; }
    static Rect textBox(const RNode& n, const Node& d) {
        return isColumn(n, d) ? Rect{n.rect.x, n.rect.y, n.rect.h, n.rect.w} : n.rect;
    }
    // Top of the first line and left of a line, without the scrolling of a text input
    static f32 textTop(const RNode& n, const Node& d) {
        const Rect box = textBox(n, d);
        const f32 room = box.h - n.shaped.height;
        if ((isColumn(n, d) ? d.wMode : d.hMode) == SizeMode::Hug || (n.shaped.plain && room < 0.0f)) return box.y;
        return box.y + (d.verticalAlign == VerticalAlign::Center ? room * 0.5f : d.verticalAlign == VerticalAlign::Bottom ? room : 0.0f);
    }
    static f32 lineLeft(const RNode& n, const Node& d, f32 width) {
        const Rect box = textBox(n, d);
        const f32 room = box.w - width;
        if (n.shaped.plain && room < 0.0f) return box.x;
        const bool right = (d.textAlign == TextAlign::Right) != (n.flipped && !isColumn(n, d)); // the other side in a mirrored screen
        return box.x + (d.textAlign == TextAlign::Center ? room * 0.5f : right ? room : 0.0f);
    }
    // The glyph at the i-th place of the line, from the left
    static u32 glyphInOrder(const Shaped& sh, u32 i) { return sh.order.empty() ? i : sh.order[i]; }
    static bool runsLeft(const Shaped& sh, u32 glyph) { return !sh.levels.empty() && (sh.levels[glyph] & 1); }

    // The <link:...> of a text at a point of the board, 0: none
    u16 linkAt(const Screen& s, i32 index, f32 x, f32 y) const {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (d.kind != NodeKind::Text || n.shaped.links.empty()) return 0;
        toLocal(s, index, x, y);
        if (n.flipped) x = n.rect.x * 2.0f + n.rect.w - x; // letters don't stand in the mirror
        if (isColumn(n, d)) {
            const f32 along = n.rect.x + (y - n.rect.y);
            y = n.rect.y + (n.rect.x + n.rect.w - x), x = along;
        }
        f32 top = textTop(n, d);
        for (const ShapedLine& line : n.shaped.lines) {
            if (y >= top && y < top + line.height) {
                f32 left = lineLeft(n, d, line.width) - lineLead(n.shaped, line);
                for (u32 i = line.begin; i < line.end; ++i) {
                    const ShapedGlyph& g = n.shaped.glyphs[glyphInOrder(n.shaped, i)];
                    if (x >= left && x < left + g.advance) return g.link;
                    left += g.advance;
                }
                return 0;
            }
            top += line.height;
        }
        return 0;
    }
    void pressLink(Screen& s, i32 index) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const u16 link = s.pressed != index && focusVisible ? std::max<u16>(keyLink, 1) : overLink; // pressed: by the pointer
        if (d.kind != NodeKind::Text || !link || link > n.shaped.links.size()) return;
        const std::string name = n.shaped.links[link - 1u];
        emit(s, index, d.linkAction.empty() ? name : d.linkAction, name);
    }
    // Left and right go through the links of the focused text first
    bool stepLink(const Screen& s, i32 step) {
        if (s.focus < 0 || !focusVisible) return false;
        const RNode& n = s.nodes[static_cast<size_t>(s.focus)];
        const i32 to = static_cast<i32>(std::max<u16>(keyLink, 1)) + step;
        if (s.doc.nodes[n.src].kind != NodeKind::Text || to < 1 || to > static_cast<i32>(n.shaped.links.size())) return false;
        keyLink = static_cast<u16>(to);
        return true;
    }

    // "typewriter": when each glyph appears, and when all of them are there
    f32 typeTimes(const RNode& n, const Node& d) {
        const Shaped& sh = n.shaped;
        const f32 each = 1.0f / std::max(d.typeSpeed, 1e-3f);
        typeAt.resize(sh.glyphs.size());
        f32 at = 0.0f;
        for (size_t i = 0; i < sh.glyphs.size(); ++i) {
            const ShapedGlyph& g = sh.glyphs[i];
            at += g.wait;
            typeAt[i] = at;
            if (g.cp == '\n' || g.mark || (g.cap == kCapInside)) continue;
            at += each;
            const bool stop = g.cp == '.' || g.cp == ',' || g.cp == '!' || g.cp == '?' || g.cp == ':' || g.cp == ';' || g.cp == 0x2026 || g.cp == 0x3001 || g.cp == 0x3002 || g.cp == 0xFF01 || g.cp == 0xFF1F;
            const bool last = i + 1 >= sh.glyphs.size() || sh.glyphs[i + 1].cp == ' ' || sh.glyphs[i + 1].cp == '\n' || g.cp >= 0x3000; // not in "3.14"
            if (stop && last && i + 1 < sh.glyphs.size()) at += d.typePause;
        }
        return at + d.typeFade;
    }
    void typeOn(Screen& s, i32 index, f32 dt) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (!n.visible) {
            n.typeTime = 0.0f, n.typeDone = false;
            return;
        }
        if (n.typeDone || (n.shaped.glyphs.empty() && !n.text.empty())) return;
        n.typeTime += dt;
        if (!calm && n.typeTime < typeTimes(n, d)) return;
        n.typeDone = true;
        if (!d.typedAction.empty() && !n.text.empty()) emit(s, index, d.typedAction);
    }

    // Where the caret stands before a glyph
    static void caretPoint(const RNode& n, const Node& d, u32 glyph, f32& x, f32& y, f32& h) {
        x = n.rect.x, y = textTop(n, d), h = (n.shapedSize > 0.0f ? n.shapedSize : d.text.size) * d.lineHeight;
        const std::vector<ShapedLine>& lines = n.shaped.lines;
        if (lines.empty()) return;
        size_t at = 0;
        while (at + 1 < lines.size() && lines[at + 1].begin <= glyph) y += lines[at++].height;
        const ShapedLine& line = lines[at];
        const Shaped& sh = n.shaped;
        x = lineLeft(n, d, line.width) - lineLead(sh, line), h = line.height;
        if (sh.order.empty()) {
            for (u32 i = line.begin; i < std::min(glyph, line.end) && i < sh.glyphs.size(); ++i) x += sh.glyphs[i].advance;
            return;
        }
        if (line.end <= line.begin) return;
        // At the side of the glyph where reading reaches it, or where it leaves the last one
        const bool behind = glyph >= line.end;
        const u32 beside = behind ? line.end - 1 : glyph;
        for (u32 i = line.begin; i < line.end && sh.order[i] != beside; ++i) x += sh.glyphs[sh.order[i]].advance;
        if (runsLeft(sh, beside) != behind) x += sh.glyphs[beside].advance;
    }
    // The last place for the caret that still shows on the line
    static u32 lineLast(const Shaped& sh, size_t line) {
        const ShapedLine& l = sh.lines[line];
        const bool more = line + 1 < sh.lines.size();
        const u32 last = l.end > l.begin && l.end - 1 < sh.glyphs.size() ? sh.glyphs[l.end - 1].cp : 0u;
        return last == '\n' || (more && last == ' ') ? l.end - 1 : l.end;
    }
    static u32 glyphAt(const RNode& n, const Node& d, f32 x, f32 y) {
        const Shaped& sh = n.shaped;
        if (sh.lines.empty()) return 0;
        size_t at = 0;
        for (f32 bottom = textTop(n, d) + sh.lines[0].height; at + 1 < sh.lines.size() && y >= bottom;) bottom += sh.lines[++at].height;
        const ShapedLine& line = sh.lines[at];
        f32 left = lineLeft(n, d, line.width);
        const u32 last = lineLast(sh, at);
        if (!sh.order.empty()) {
            left -= lineLead(sh, line);
            u32 nearest = last;
            for (u32 k = line.begin; k < line.end; ++k) {
                const u32 i = sh.order[k];
                const f32 advance = sh.glyphs[i].advance;
                if (k == line.begin || x >= left) nearest = std::min((x >= left + advance * 0.5f) != runsLeft(sh, i) ? i + 1 : i, last);
                left += advance;
            }
            return nearest;
        }
        for (u32 i = line.begin; i < last; ++i) {
            const f32 advance = sh.glyphs[i].advance;
            if (x < left + advance * 0.5f) return i;
            left += advance;
        }
        return last;
    }

    // Keeps the caret of the edited input inside its box
    void followCaret(const RNode& n, const Node& d) {
        f32 x = 0, y = 0, h = 0;
        caretPoint(n, d, edit.caretGlyph, x, y, h);
        const auto follow = [](f32& scroll, f32 from, f32 to, f32 view, f32 content) {
            content = std::max(content, to);
            if (content <= view) scroll = 0.0f;
            else {
                if (to - scroll > view) scroll = to - view;
                if (from < scroll) scroll = from;
                scroll = std::clamp(scroll, 0.0f, content - view);
            }
        };
        follow(edit.scrollX, x - n.rect.x, x - n.rect.x + 2.0f, n.rect.w, n.shaped.width + 2.0f);
        follow(edit.scrollY, y - n.rect.y, y - n.rect.y + h, std::max(n.rect.h, h), n.shaped.height);
    }

    // The pointer puts the caret in an input. clicks: 2 selects the word there, 3 all
    void pointText(Screen& s, i32 index, f32 lx, f32 ly, bool extend, i32 times) {
        s.editing = s.focus = index;
        startEdit(s);
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const std::string* text = inputText(s, n, d, true);
        if (!text) return;
        if (n.flipped) lx = n.rect.x * 2.0f + n.rect.w - lx;
        u32 glyph = n.placeholder ? 0 : glyphAt(n, d, lx + edit.scrollX, ly + edit.scrollY);
        if (!edit.compose.empty() && glyph > edit.composeFrom) glyph = glyph <= edit.composeTo ? edit.composeFrom : glyph - (edit.composeTo - edit.composeFrom);
        const size_t at = byteOf(*text, glyph);
        if (times >= 3) edit.anchor = 0, edit.caret = text->size();
        else if (times == 2 && d.inputType == InputType::Password) edit.anchor = 0, edit.caret = text->size();
        else if (times == 2) {
            edit.caret = wordEnd(*text, at, false);
            edit.anchor = wordStart(*text, edit.caret, false);
        } else {
            edit.caret = at;
            if (!extend) edit.anchor = at;
        }
        edit.selecting = times == 1;
        edit.typing = false;
        edit.wantX = -1.0f;
        edit.touched = time;
    }

    // The {field}s of a text
    void expandText(Screen& s, i32 index, const std::string& source, std::string& out, bool inTip = false) {
        size_t counted = 0;
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const std::string_view src(source);
        for (size_t i = 0; i < src.size(); ++i) {
            if (src[i] == '{') {
                const size_t close = src.find('}', i + 1);
                if (close != std::string_view::npos) {
                    std::string_view name = src.substr(i + 1, close - i - 1), spec, fallback;
                    const size_t bar = name.find('|'); // {field|text}: text shows when the view model has no such field
                    const bool hasFallback = bar != std::string_view::npos;
                    if (hasFallback) {
                        fallback = name.substr(bar + 1);
                        name = name.substr(0, bar);
                    }
                    const size_t colon = name.find(':');
                    if (colon != std::string_view::npos) {
                        spec = name.substr(colon + 1);
                        name = name.substr(0, colon);
                    }
                    if (name == "option") {
                        appendOptionLabel(s, index, out);
                        i = close;
                        continue;
                    }
                    if (name == "typeKey") { // what the on-screen key around this text types now
                        for (i32 a = index; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent)
                            if (const Node& kd = s.doc.nodes[s.nodes[static_cast<size_t>(a)].src]; kd.widget == WidgetKind::Key) {
                                out += keyLetters(kd);
                                break;
                            }
                        i = close;
                        continue;
                    }
                    if (name == "tooltip" && !inTip) { // the text of the "tooltip" line this frame shows for
                        if (s.tipOwner >= 0) {
                            const std::string text = host.text(s.doc.nodes[s.nodes[static_cast<size_t>(s.tipOwner)].src].tooltipKey);
                            expandText(s, s.tipOwner, text, out, true);
                        }
                        i = close;
                        continue;
                    }
                    Value v;
                    if (resolve(s, n, name, v)) {
                        if (spec.size() > 4 && spec.compare(0, 4, "map ") == 0) appendMapped(s, out, v, spec.substr(4));
                        else if (d.countTime > 0.0f && !inTip && isNumber(v)) appendCounting(out, n, counted++, v, spec);
                        else appendValue(out, v, spec, binder, locale);
                        i = close;
                        continue;
                    }
                    if (hasFallback) {
                        out += fallback;
                        i = close;
                        continue;
                    }
                    missingField(s, name, (" (text " + d.name + ")").c_str());
                }
            }
            out += src[i];
        }
    }

    // A number on its way to its new value ("countUp")
    void appendCounting(std::string& out, RNode& n, size_t which, const Value& v, std::string_view spec) {
        const f64 now = numberOf(v);
        std::vector<RNode::Motion::Count>& counts = n.motion.counts;
        if (which >= counts.size()) counts.resize(which + 1, {now, now, now, 1.0f}); // the first value is simply there
        RNode::Motion::Count& c = counts[which];
        if (c.to != now) c.from = c.shown, c.to = now, c.age = 0.0f;
        c.shown = c.age >= 1.0f ? c.to : c.from + (c.to - c.from) * static_cast<f64>(easeCurve(Ease::EaseOut, c.age));
        Value shown = v;
        f32 real = static_cast<f32>(c.shown);
        i64 whole = static_cast<i64>(std::llround(c.shown));
        if (v.kind == ValueKind::Float) shown.data = &real;
        else shown.kind = ValueKind::Int, shown.size = 8, shown.data = &whole;
        appendValue(out, shown, spec, binder, locale);
    }

    // "<action:name>": the inputs bound to the action, each as the theme's picture or text for it, or its name on a keycap
    void expandPrompts(Screen& s, const Node& d, std::string& text) {
        promptBuf.clear();
        const std::string_view src(text);
        for (size_t i = 0; i < src.size(); ++i) {
            const size_t close = src.compare(i, 8, "<action:") == 0 ? src.find('>', i) : std::string_view::npos;
            if (close == std::string_view::npos) {
                promptBuf += src[i];
                continue;
            }
            actionBuf.assign(src.substr(i + 8, close - i - 8));
            i = close;
            inputsBuf.clear();
            if (!host.actionInputs(actionBuf, inputsBuf)) {
                bindingError(s, "no input action '" + actionBuf + "' (text " + d.name + ")");
                inputsBuf = "?";
            } else if (inputsBuf.empty()) {
                inputsBuf = "-"; // nothing bound on this device
            }
            const std::string_view inputs(inputsBuf);
            for (size_t a = 0; a < inputs.size();) {
                size_t b = inputs.find(' ', a);
                if (b == std::string_view::npos) b = inputs.size();
                if (b > a) appendInput(d, inputs.substr(a, b - a));
                a = b + 1;
            }
        }
        text.assign(promptBuf);
    }

    void appendInput(const Node& d, std::string_view input) {
        for (const Prompt& p : theme.prompts) {
            if (p.input != input) continue;
            const size_t dot = p.value.rfind('.');
            const bool picture = p.value.find('/') != std::string::npos && dot != std::string::npos && p.value.find(' ') == std::string::npos;
            promptBuf += picture ? "<img:" : "<cap:";
            promptBuf += picture ? p.value : host.text(p.value);
            promptBuf += '>';
            return;
        }
        std::string_view label = inputLabel(input);
        if (const size_t arrow = label.find('\xE2'); arrow != std::string_view::npos) { // no font has arrows: the input's plain name
            i32 font = atlas.font(d.text.font);
            if (!atlas.has(font, 0x2190u + (static_cast<u8>(label[arrow + 2]) & 0x3Fu) - 0x10u)) label = input.substr(input.find('.') + 1);
        }
        promptBuf += "<cap:";
        promptBuf += label;
        promptBuf += '>';
    }

    // ---------------------------------------------------------------- Expansion (list items)

    u32 listCount(Screen& s, const RNode& n, const Node& d, Value& list) {
        if (!resolve(s, n, d.field, list) || list.kind != ValueKind::Array) {
            if (s.vm) bindingError(s, "list '" + d.field + "' is not an array (MEALKIT_LIST) in " + binder.typeName(s.vm));
            list = {};
            return 0;
        }
        u32 count = list.count;
        pathBuf.assign(d.field);
        pathBuf += "Count";
        Value cv;
        if (resolve(s, n, pathBuf, cv)) count = std::min(count, static_cast<u32>(numberOf(cv)));
        return count;
    }

    // ---- The rows a list with a view shows ("sort", "filter", "group", "rowFor" ...)

    static Model itemOf(const Value& list, u32 k) { return Model{list.elementType, static_cast<u8*>(list.data) + static_cast<size_t>(k) * list.elementSize}; }
    static u64 keyWith(u64 key, u64 more) { // never 0
        key = (key ^ more) * 0x9E3779B97F4A7C15ull;
        key ^= key >> 29;
        return key ? key : 1;
    }
    // The key of row k of a list without a "rowKey": only needed when the list is itself in a row that has one
    static u64 rowKeyIn(const RNode& list, u32 k) { return list.rowKey ? keyWith(list.rowKey, k + 1ull) : 0; }

    // The value of a field as text, in lower case (Latin letters)
    void readLower(Screen& s, const RNode& n, const std::string& field, std::string& out) {
        out.clear();
        Value v;
        if (!resolve(s, n, field, v)) return missingField(s, field);
        appendValue(out, v, {}, binder, locale);
        for (char& c : out) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }

    void makeRows(Screen& s, const RNode& n, const Node& d, const Value& list, u32 count, std::vector<RowView>& out) {
        if (list.elementKind != ValueKind::Struct) count = 0;
        const ListView& w = d.view;
        picks.clear(), cells.clear(), groupsSeen.clear();
        // The templates
        u32 header = 0, empty = 0;
        for (u32 c = n.src + 1; c < d.end; c = s.doc.nodes[c].end) {
            if (s.doc.nodes[c].rowFor == RowFor::Header) header = c;
            else if (s.doc.nodes[c].rowFor == RowFor::Empty) empty = c;
        }
        // What passes
        Value same, sought, by;
        const bool sames = !w.sameRow.empty() && resolve(s, n, w.sameField, same);
        const bool searches = !w.searchField.empty() && resolve(s, n, w.searchField, sought);
        if (!w.sameRow.empty() && !sames) missingField(s, w.sameField);
        if (!w.searchField.empty() && !searches) missingField(s, w.searchField);
        std::string& wanted = mapKey;
        wanted.clear();
        if (sames) {
            appendValue(wanted, same, {}, binder, locale);
            for (char& c : wanted) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        }
        const std::string* sortField = nullptr;
        bool sortDown = false;
        if (!w.sortField.empty()) {
            if (resolve(s, n, w.sortField, by) && by.kind == ValueKind::String) sortField = static_cast<const std::string*>(by.data);
            else missingField(s, w.sortField);
            if (sortField && sortField->empty()) sortField = nullptr;
            sortDown = !w.sortDownField.empty() && flag(s, n, w.sortDownField);
        }
        const size_t perRow = w.sort.size() + (sortField ? 1 : 0);
        needle.clear();
        if (searches) readLower(s, n, w.searchField, needle);
        for (u32 k = 0; k < count; ++k) {
            probe.item = itemOf(list, k);
            bool passes = true;
            for (size_t i = 0; i < w.filters.size() && passes; ++i) passes = whenHolds(s, probe, w.filters[i]);
            if (passes && !wanted.empty()) readLower(s, probe, w.sameRow, hay), passes = hay == wanted;
            if (passes && !needle.empty()) {
                passes = false;
                for (size_t i = 0; i < w.searchIn.size() && !passes; ++i) readLower(s, probe, w.searchIn[i], hay), passes = hay.find(needle) != std::string::npos;
            }
            if (!passes) continue;
            RowPick pick{k, 0};
            if (!w.group.empty()) {
                readLower(s, probe, w.group, hay);
                const u64 group = std::hash<std::string>{}(hay);
                const auto at = std::find(groupsSeen.begin(), groupsSeen.end(), group);
                pick.group = static_cast<u32>(at - groupsSeen.begin());
                if (at == groupsSeen.end()) groupsSeen.push_back(group);
            }
            // cells: by the row's index, so sorting the picks leaves them where they are
            for (size_t i = 0; i < perRow; ++i) {
                const std::string& field = sortField ? (i == 0 ? *sortField : w.sort[i - 1].field) : w.sort[i].field;
                Value v;
                SortCell cell{0.0, nullptr};
                if (!resolve(s, probe, field, v)) missingField(s, field);
                else if (v.kind == ValueKind::String) cell.text = static_cast<const std::string*>(v.data);
                else if (cell.number = numberOf(v); std::isnan(cell.number)) cell.number = 0.0; // an order needs numbers that compare
                cells.resize(std::max(cells.size(), (static_cast<size_t>(k) + 1) * perRow), {0.0, nullptr});
                cells[static_cast<size_t>(k) * perRow + i] = cell;
            }
            picks.push_back(pick);
        }
        probe.item = {};
        const auto down = [&](size_t i) { return sortField ? (i == 0 ? sortDown : w.sort[i - 1].descending) : w.sort[i].descending; };
        if (perRow || !w.group.empty())
            std::sort(picks.begin(), picks.end(), [&](const RowPick& a, const RowPick& b) {
                if (a.group != b.group) return a.group < b.group;
                for (size_t i = 0; i < perRow; ++i) {
                    const SortCell &x = cells[static_cast<size_t>(a.index) * perRow + i], &y = cells[static_cast<size_t>(b.index) * perRow + i];
                    int order = 0;
                    if (x.text && y.text) order = compareNoCase(*x.text, *y.text);
                    else if (x.text || y.text) order = x.text ? 1 : -1; // numbers before words
                    else order = x.number < y.number ? -1 : x.number > y.number ? 1 : 0;
                    if (order) return down(i) ? order > 0 : order < 0;
                }
                return a.index < b.index;
            });
        // The rows, each with the first template that fits it
        u32 lastGroup = 0xFFFFFFFFu;
        for (const RowPick& pick : picks) {
            probe.item = itemOf(list, pick.index);
            if (header && !w.group.empty() && pick.group != lastGroup) out.push_back({pick.index, header, keyWith(keyWith(n.rowKey, 3), groupsSeen[pick.group])});
            lastGroup = pick.group;
            u32 fits = 0;
            for (u32 c = n.src + 1; c < d.end; c = s.doc.nodes[c].end) {
                const Node& t = s.doc.nodes[c];
                if (t.rowFor == RowFor::When && whenHolds(s, probe, t.rowWhen)) {
                    fits = c;
                    break;
                }
                if (t.rowFor == RowFor::Row && !fits) fits = c;
            }
            if (!fits) continue;
            u64 key = rowKeyIn(n, pick.index);
            if (!w.rowKey.empty()) {
                readLower(s, probe, w.rowKey, hay);
                key = keyWith(keyWith(n.rowKey, 5), std::hash<std::string>{}(hay));
            }
            out.push_back({pick.index, fits, key});
        }
        probe.item = {};
        if (picks.empty() && empty) out.push_back({RowView::kNoItem, empty, 0});
    }

    // The rows of a list with a view are still those its nodes were made for
    bool sameRows(Screen& s, const RNode& n, const Node& d, const Value& list, u32 count) {
        rowsNow.clear();
        makeRows(s, n, d, list, count, rowsNow);
        return rowsNow.size() == n.rowsCount && n.rowsAt + rowsNow.size() <= s.rows.size() && std::equal(rowsNow.begin(), rowsNow.end(), s.rows.begin() + n.rowsAt);
    }

    void buildSubtree(Screen& s, u32 docIndex, i32 parent, Model item, i32 listIndex, u64 rowKey = 0, i32 rowPlace = -1) {
        const u32 index = static_cast<u32>(s.nodes.size());
        RNode r;
        r.src = docIndex;
        r.parent = parent;
        r.item = item;
        r.listIndex = listIndex;
        r.rowKey = rowKey;
        r.place = rowPlace;
        s.nodes.push_back(r);
        const Node& d = s.doc.nodes[docIndex];
        if (s.isTip[docIndex]) {
            s.nodes[index].visible = false;
            for (const auto& [frame, row] : s.tipItems)
                if (frame == docIndex && !item) item = s.nodes[index].item = row;
        }
        if (s.stateIndex[docIndex] >= 0) { // appears from its "on show" look, or starts gone when "visible" is off
            RNode& made = s.nodes[index];
            made.stateInit = true;
            made.mix[static_cast<int>(State::Show)] = 1.0f;
            made.mix[static_cast<int>(State::Hide)] = wants(s, made, d) ? 0.0f : 1.0f;
            made.wasWanted = made.mix[static_cast<int>(State::Hide)] < 1.0f;
            made.motion.wait = waitOf(s, static_cast<i32>(index));
        }
        if (d.widget == WidgetKind::List) {
            Value list;
            u32 count = listCount(s, s.nodes[index], d, list);
            s.listCounts.push_back(count);
            const bool view = s.hasView[docIndex] != 0;
            const u32 rowsAt = static_cast<u32>(s.rows.size());
            if (view) {
                makeRows(s, s.nodes[index], d, list, count, s.rows);
                count = static_cast<u32>(s.rows.size()) - rowsAt;
                s.nodes[index].rowsAt = rowsAt, s.nodes[index].rowsCount = count;
            }
            const u32 templ = docIndex + 1;
            u32 first = 0, last = count;
            if (s.isVirtual[docIndex]) {
                const RowWindow w = windowOf(s, docIndex, listIndex);
                first = std::min(w.first, count), last = std::min(first + w.count, count);
                s.nodes[index].virtualFirst = first, s.nodes[index].virtualTotal = count;
            }
            if (view)
                for (u32 k = first; k < last; ++k) {
                    const RowView row = s.rows[rowsAt + k]; // a copy: lists inside it add theirs
                    const bool none = row.index == RowView::kNoItem;
                    buildSubtree(s, row.src, static_cast<i32>(index), none ? item : itemOf(list, row.index), none ? listIndex : static_cast<i32>(row.index), row.key, static_cast<i32>(k));
                }
            else if (templ < d.end && list.elementKind == ValueKind::Struct)
                for (u32 k = first; k < last; ++k)
                    buildSubtree(s, templ, static_cast<i32>(index), itemOf(list, k), static_cast<i32>(k), rowKeyIn(s.nodes[index], k), static_cast<i32>(k));
        } else {
            for (u32 c = docIndex + 1; c < d.end; c = s.doc.nodes[c].end) buildSubtree(s, c, static_cast<i32>(index), item, listIndex, rowKey, rowPlace);
        }
        s.nodes[index].end = static_cast<u32>(s.nodes.size());
    }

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

    // Keeps the quads of a row that went away: its data may be gone, so it can't be drawn again
    void keepLeaving(Screen& s, const std::vector<RNode>& old, u32 index) {
        const RNode& n = old[index];
        const RNode& list = old[static_cast<size_t>(n.parent)];
        Leaving out;
        out.listSrc = list.src, out.listIndex = list.listIndex, out.src = n.src;
        out.x = s.originX + shownX(s, old, n.parent) * s.scale, out.y = s.originY + list.rect.y * s.scale;
        const auto maskOf = [&](auto& self, u32 number) -> u32 { // the ones around it first
            if (!number || number > quads.size() || out.masks.size() >= 64) return 0;
            Quad mask = quads[number - 1];
            const u32 around = self(self, quadMask(mask.flags));
            mask.flags = (mask.flags & ~(kMaxMasks << kQuadMaskShift)) | (around << kQuadMaskShift);
            for (size_t i = 0; i < out.masks.size(); ++i)
                if (std::memcmp(&out.masks[i], &mask, sizeof(Quad)) == 0) return static_cast<u32>(i + 1);
            out.masks.push_back(mask);
            out.own.push_back(number <= quadBoxes.size() && quadBoxes[number - 1] >= index && quadBoxes[number - 1] < n.end ? 1 : 0);
            return static_cast<u32>(out.masks.size());
        };
        for (size_t i = s.quadFrom; i < std::min({s.quadTo, quads.size(), quadBoxes.size()}); ++i) {
            if (quadBoxes[i] < index || quadBoxes[i] >= n.end) continue;
            Quad q = quads[i];
            const u32 mask = maskOf(maskOf, quadMask(q.flags));
            q.flags = (q.flags & ~(kMaxMasks << kQuadMaskShift)) | (mask << kQuadMaskShift);
            out.quads.push_back(q);
        }
        if (!out.quads.empty() && s.leaving.size() < 32) s.leaving.push_back(std::move(out));
    }
    void emitLeaving(Screen& s, i32 index, const f32 clip[4], f32 opacity) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        for (const Leaving& l : s.leaving) {
            if (l.listSrc != n.src || l.listIndex != n.listIndex || l.src >= s.doc.nodes.size()) continue;
            const Node& row = s.doc.nodes[l.src];
            const f32 t = row.leaveTime > 0.0f ? std::min(1.0f, l.age / row.leaveTime) : 1.0f, gone = 1.0f - (1.0f - t) * (1.0f - t);
            const f32 x = s.originX + n.rect.x * s.scale - l.x, y = s.originY + n.rect.y * s.scale - l.y; // the list has moved this far
            const f32 dx = x + (n.flipped ? -row.leaveShift[0] : row.leaveShift[0]) * gone * s.scale, dy = y + row.leaveShift[1] * gone * s.scale;
            u32 numbers[65] = {};
            for (size_t i = 0; i < l.masks.size(); ++i) {
                Quad q = l.masks[i];
                q.rect[0] += l.own[i] ? dx : x, q.rect[1] += l.own[i] ? dy : y;
                const u32 around = numbers[quadMask(q.flags)];
                q.flags &= ~(kMaxMasks << kQuadMaskShift);
                numbers[i + 1] = addMask(q, around, index);
            }
            for (Quad q : l.quads) {
                q.rect[0] += dx, q.rect[1] += dy;
                for (int i = 0; i < 4; ++i) q.clip[i] = i < 2 ? std::max(q.clip[i] + (i ? y : x), clip[i]) : std::min(q.clip[i] + (i == 3 ? y : x), clip[i]);
                const f32 left = (1.0f - t) * opacity;
                q.color0 = withAlpha(q.color0, left), q.color1 = withAlpha(q.color1, left), q.strokeColor = withAlpha(q.strokeColor, left);
                q.flags = (q.flags & ~(kMaxMasks << kQuadMaskShift)) | (numbers[quadMask(q.flags)] << kQuadMaskShift);
                quads.push_back(q);
            }
        }
        quadBoxes.resize(quads.size(), static_cast<u32>(index));
    }

    // dataChanged: the lists are others now (the screen's file and view model are the same): rows that went away may "leave"
    void rebuild(Screen& s, bool dataChanged = false) {
        ++rebuildsNow;
        const RNode* focused = s.focus >= 0 ? &s.nodes[static_cast<size_t>(s.focus)] : nullptr;
        const NodeKey dragged = drag.screen == s.id && drag.node >= 0 && static_cast<size_t>(drag.node) < s.nodes.size() ? keyOf(s, drag.node) : NodeKey{};
        const NodeKey held = s.pressed >= 0 && static_cast<size_t>(s.pressed) < s.nodes.size() ? keyOf(s, s.pressed) : NodeKey{};
        const u32 keepFocus = focused ? focused->src : 0xFFFFFFFFu;
        const i32 keepList = focused ? focused->listIndex : -1;
        const NodeKey typedIn = s.editing >= 0 && static_cast<size_t>(s.editing) < s.nodes.size() ? keyOf(s, s.editing) : NodeKey{};
        const i32 oldFocus = s.focus, oldEditing = typedIn ? s.editing : -1, oldPressed = held ? s.pressed : -1, oldDrag = dragged ? drag.node : -1;
        std::vector<RNode> old = std::move(s.nodes);
        s.nodes.clear();
        s.listCounts.clear();
        s.rows.clear();
        s.tipItems.clear();
        if (!s.doc.nodes.empty()) buildSubtree(s, 0, -1, {}, -1);
        const auto rowFor = [&](const NodeKey& owner, i32 frame) {
            const i32 at = owner ? indexOf(s, owner) : -1;
            if (at >= 0 && frame > 0 && s.nodes[static_cast<size_t>(at)].item) s.tipItems.push_back({static_cast<u32>(frame), s.nodes[static_cast<size_t>(at)].item});
        };
        for (const Popup& p : s.popups) rowFor(p.owner, static_cast<i32>(p.src));
        if (const i32 tip = tipFrame(s); tip > 0) rowFor(tipOwner, tip);
        if (!s.tipItems.empty()) { // once more, now that the rows are known: a list in the popup may be one of the row's
            s.nodes.clear(), s.listCounts.clear(), s.rows.clear();
            buildSubtree(s, 0, -1, {}, -1);
        }
        s.focus = s.hover = s.pressed = s.editing = -1;
        if (dragged) drag.node = -1;
        const bool leaves = dataChanged && quadsWhole && !calm && !s.worldTemplate && !s.panel && s.drawnBuild == s.builds;
        stays.assign(old.size(), 0);
        ++s.builds;
        size_t hint = 0; // mostly the nodes come in the order they had
        for (size_t i = 0; i < s.nodes.size(); ++i) { // focus/scroll carry over to the same node
            for (size_t tries = 0; tries < old.size(); ++tries)
                if (const size_t from = (hint + tries) % old.size(); sameNode(old[from], s.nodes[i])) {
                    const RNode& o = old[from];
                    hint = from + 1;
                    stays[from] = 1;
                    const i32 was = static_cast<i32>(from), now = static_cast<i32>(i);
                    if (was == oldFocus) s.focus = now;
                    if (was == oldEditing) s.editing = now;
                    if (was == oldPressed) s.pressed = now;
                    if (was == oldDrag) drag.node = now;
                    s.nodes[i].scroll = o.scroll;
                    s.nodes[i].scrollTarget = o.scrollTarget;
                    s.nodes[i].scrollSpeed = o.scrollSpeed;
                    s.nodes[i].gliding = o.gliding;
                    s.nodes[i].settling = o.settling;
                    std::memcpy(s.nodes[i].mix, o.mix, sizeof(o.mix));
                    s.nodes[i].propMix = o.propMix;
                    s.nodes[i].playing = o.playing;
                    s.nodes[i].animTime = o.animTime;
                    s.nodes[i].motion = o.motion;
                    s.nodes[i].page = o.page;
                    s.nodes[i].stateInit = o.stateInit;
                    s.nodes[i].wasWanted = o.wasWanted;
                    s.nodes[i].typeTime = o.typeTime, s.nodes[i].typeDone = o.typeDone;
                    s.nodes[i].text = o.text; // or its typewriter would start over
                    break;
                }
        }
        if (s.editing >= 0 && edit.at == typedIn) edit.at = keyOf(s, s.editing); // its row may have another index now
        for (Popup& p : s.popups) p.node = -1;
        if (leaves)
            for (size_t i = 0; i < old.size(); ++i) {
                const RNode& o = old[i];
                if (stays[i] || !o.visible || o.parent < 0 || o.src >= s.doc.nodes.size() || s.doc.nodes[o.src].leaveTime <= 0.0f) continue;
                if (s.doc.nodes[old[static_cast<size_t>(o.parent)].src].widget == WidgetKind::List) keepLeaving(s, old, static_cast<u32>(i));
            }
        if (s.focus >= 0) s.lostFocus = {};
        else if (keepFocus != 0xFFFFFFFFu) s.lostFocus = {s.id, keepFocus, keepList};
        s.tip = s.tipOwner = -1;
        s.rebuild = false;
    }

    // Points the expanded nodes at the current view model without rebuilding the node array (world UI draws one template with a
    // different view model per name tag). false if the expansion would differ (list counts changed): rebuild instead
    bool rebind(Screen& s) {
        size_t list = 0;
        laterTips.clear();
        if (s.nodes.empty() || !rebindSubtree(s, 0, {}, list)) return false;
        // Popups and the tooltip show the row of the node that opened them, which has its new item only now
        const auto follow = [&](const NodeKey& owner, u32 src) {
            const i32 at = owner ? indexOf(s, owner) : -1;
            const Model row = at >= 0 ? s.nodes[static_cast<size_t>(at)].item : Model{};
            for (const LaterTip& t : laterTips) {
                size_t from = t.list;
                if (s.nodes[t.index].src == src && !rebindNode(s, t.index, row, from)) return false;
            }
            return true;
        };
        for (const Popup& p : s.popups)
            if (!follow(p.owner, p.src)) return false;
        const i32 tip = tipFrame(s);
        return tip < 0 || follow(tipOwner, static_cast<u32>(tip));
    }
    // The doc node of the tooltip shown on this screen, -1: none
    i32 tipFrame(const Screen& s) const {
        return tipShown && tipOwner.screen == s.id && tipOwner.src < s.doc.nodes.size() ? docNode(s, s.doc.nodes[tipOwner.src].tooltip) : -1;
    }

    bool rebindSubtree(Screen& s, u32 index, Model item, size_t& list) {
        const u32 src = s.nodes[index].src;
        if (s.isTip[src] && !item && (std::any_of(s.popups.begin(), s.popups.end(), [&](const Popup& p) { return p.src == src; }) || tipFrame(s) == static_cast<i32>(src))) {
            laterTips.push_back({index, list});
            for (u32 i = index; i < s.nodes[index].end; ++i) list += s.doc.nodes[s.nodes[i].src].widget == WidgetKind::List ? 1 : 0;
            return true;
        }
        return rebindNode(s, index, item, list);
    }
    bool rebindNode(Screen& s, u32 index, Model item, size_t& list) {
        s.nodes[index].item = item;
        const Node& d = s.doc.nodes[s.nodes[index].src];
        const u32 end = s.nodes[index].end;
        if (d.widget == WidgetKind::List) {
            Value v;
            const u32 count = listCount(s, s.nodes[index], d, v);
            if (list >= s.listCounts.size() || s.listCounts[list] != count) return false;
            ++list;
            const bool view = s.hasView[s.nodes[index].src] != 0;
            if (view && !sameRows(s, s.nodes[index], d, v, count)) return false;
            u32 k = s.nodes[index].virtualFirst;
            for (u32 c = index + 1; c < end; c = s.nodes[c].end, ++k) {
                const u32 at = view ? s.rows[s.nodes[index].rowsAt + k].index : k;
                if (!rebindSubtree(s, c, at == RowView::kNoItem ? item : itemOf(v, at), list)) return false;
            }
            return true;
        }
        for (u32 c = index + 1; c < end; c = s.nodes[c].end)
            if (!rebindSubtree(s, c, item, list)) return false;
        return true;
    }

    // ---------------------------------------------------------------- Layout

    // wrapWidth, maxHeight: along the lines and across them (vertical writing: height and width)
    void shapeText(Screen& s, i32 index, f32 wrapWidth, f32 maxHeight) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        f32 size = 0.0f;
        if (!d.fontSizeField.empty()) { // font size binding
            Value v;
            if (resolve(s, n, d.fontSizeField, v)) size = std::max(0.0f, static_cast<f32>(numberOf(v)));
            else missingField(s, d.fontSizeField);
        }
        const f32 zoom = d.ownTextSize ? 1.0f : textScale;
        if (zoom != 1.0f) size = (size > 0.0f ? size : d.text.size) * zoom;
        const bool plain = d.widget == WidgetKind::TextInput && !n.placeholder, fits = d.fitMin > 0.0f && !plain;
        if (n.shapedWidth == wrapWidth && n.shapedText == n.text && n.shapedSize == size && n.shaped.plain == plain && (!fits || n.shapedHeight == maxHeight)) return;
        ++shapedNow;
        const auto shape = [&](f32 at) {
            shapeGlyphs(d, n.text, atlas, n.shaped, at, plain, zoom);
            breakLines(d, n.shaped, plain && !d.multiline ? -1.0f : wrapWidth, maxHeight, atlas);
        };
        if (!fits) shape(size);
        else { // "autoSize": the largest size, in half units, that stays in the box
            const auto inside = [&](f32 at) {
                shape(at);
                const Shaped& sh = n.shaped;
                return !sh.truncated && (wrapWidth < 0.0f || sh.width <= wrapWidth + 0.01f) && (maxHeight < 0.0f || sh.height <= maxHeight + 0.01f);
            };
            const f32 most = std::max(d.fitMin, d.fitMax > 0.0f ? d.fitMax * zoom : size > 0.0f ? size : d.text.size);
            if (!inside(most)) {
                i32 low = 0, high = static_cast<i32>(std::ceil((most - d.fitMin) * 2.0f)); // fitMin + low / 2 is taken to fit
                while (high - low > 1) {
                    const i32 middle = (low + high) / 2;
                    (inside(d.fitMin + static_cast<f32>(middle) * 0.5f) ? low : high) = middle;
                }
                shape(d.fitMin + static_cast<f32>(low) * 0.5f);
            }
        }
        n.shapedWidth = wrapWidth;
        n.shapedHeight = maxHeight;
        n.shapedText = n.text;
        n.shapedSize = size;
    }

    // Size fitted to content (hug). availW: width used for text wrapping (<0 none)
    // An image node's PNG: its fixed src, or the view model string named by src {field} (null when none or empty)
    const std::string* imagePathOf(Screen& s, const RNode& n, const Node& d) {
        if (d.imageField.empty()) return d.image.empty() ? nullptr : &d.image;
        Value iv;
        if (!resolve(s, n, d.imageField, iv) || iv.kind != ValueKind::String) {
            missingField(s, d.imageField);
            return nullptr;
        }
        const auto* p = static_cast<const std::string*>(iv.data);
        return p->empty() ? nullptr : p;
    }

    void intrinsic(Screen& s, i32 index, f32 availW, f32& outW, f32& outH) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (d.kind == NodeKind::Image) { // hug = the image's own size (source pixels = logical units)
            const std::string* path = imagePathOf(s, n, d);
            const ImageInfo img = path ? atlas.picture(*path, 0.0f, 0.0f) : ImageInfo{};
            outW = d.wMode == SizeMode::Hug ? (img.valid ? static_cast<f32>(img.width) : 0.0f) : d.w;
            outH = d.hMode == SizeMode::Hug ? (img.valid ? static_cast<f32>(img.height) : 0.0f) : d.h;
            return;
        }
        if (d.kind == NodeKind::Text) {
            const bool column = d.vertical && d.widget != WidgetKind::TextInput;
            const f32 fixedH = d.hMode == SizeMode::Fixed ? d.h : -1.0f;
            const f32 wrap = column ? fixedH : d.wMode == SizeMode::Hug ? -1.0f : (d.wMode == SizeMode::Fixed ? d.w : availW);
            const f32 across = column ? (d.wMode == SizeMode::Fixed ? d.w : -1.0f) : fixedH;
            // A box whose size the layout gives fits its text when it is placed: what was found there last time does until then
            const bool later = d.fitMin > 0.0f && n.shapedText == n.text && n.shapedWidth > -2.0f && (column ? d.hMode : d.hMode == SizeMode::Fixed ? d.wMode : d.hMode) == SizeMode::Fill;
            if (!later) shapeText(s, index, wrap, d.fitMin > 0.0f ? across : -1.0f);
            const f32 tw = column ? n.shaped.height : n.shaped.width, th = column ? n.shaped.width : n.shaped.height;
            outW = d.wMode == SizeMode::Fixed ? d.w : tw;
            outH = d.hMode == SizeMode::Fixed ? d.h : th;
            return;
        }
        if (d.layout == LayoutKind::Grid) {
            Scratch& t = scratchAt(d.depth);
            t.flow.clear();
            for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end))
                if (s.nodes[static_cast<size_t>(c)].visible && !s.doc.nodes[s.nodes[static_cast<size_t>(c)].src].absolute) t.flow.push_back(c);
            const f32 innerW = d.wMode == SizeMode::Fixed ? d.w - d.padding[1] - d.padding[3] : -1.0f;
            const f32 innerH = d.hMode == SizeMode::Fixed ? d.h - d.padding[0] - d.padding[2] : -1.0f;
            gridItems(s, d, t.flow, t);
            gridSolve(s, d, t, innerW, innerH);
            outW = d.wMode == SizeMode::Fixed ? d.w : trackSum(t.cols, d.columnGap) + d.padding[1] + d.padding[3];
            outH = d.hMode == SizeMode::Fixed ? d.h : trackSum(t.rows, d.rowGap) + d.padding[0] + d.padding[2];
            return;
        }
        if (d.layout != LayoutKind::Flex) {
            outW = d.w;
            outH = d.h;
            return;
        }
        if (s.isVirtual[n.src]) {
            const f32 inner = d.wMode == SizeMode::Fixed ? d.w - d.padding[1] - d.padding[3] : (availW >= 0 ? availW - d.padding[1] - d.padding[3] : -1.0f);
            f32 contentW = 0, contentH = 0;
            virtualExtent(s, index, inner, contentW, contentH);
            outW = d.wMode == SizeMode::Fixed ? d.w : contentW + d.padding[1] + d.padding[3];
            outH = d.hMode == SizeMode::Fixed ? d.h : contentH + d.padding[0] + d.padding[2];
            return;
        }
        f32 main = 0.0f, cross = 0.0f;
        u32 count = 0;
        const f32 padMain = d.column ? d.padding[0] + d.padding[2] : d.padding[1] + d.padding[3];
        const f32 padCross = d.column ? d.padding[1] + d.padding[3] : d.padding[0] + d.padding[2];
        const f32 innerW = d.wMode == SizeMode::Fixed ? d.w - d.padding[1] - d.padding[3] : (availW >= 0 ? availW - d.padding[1] - d.padding[3] : -1.0f);
        if (!d.column && innerW >= 0.0f) { // a row in a known width: as flex() will lay it out
            Scratch& t = scratchAt(d.depth);
            t.flow.clear();
            for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end))
                if (s.nodes[static_cast<size_t>(c)].visible && !s.doc.nodes[s.nodes[static_cast<size_t>(c)].src].absolute) t.flow.push_back(c);
            if (!t.flow.empty()) {
                flowItems(s, d, t.flow, innerW, t);
                flowLines(s, d, innerW, d.wMode != SizeMode::Hug, t);
                for (const FlexLine& line : t.lines) {
                    f32 along = d.columnGap * static_cast<f32>(line.end - line.begin - 1);
                    for (size_t i = line.begin; i < line.end; ++i) along += t.items[i].main + t.items[i].m0 + t.items[i].m1;
                    main = std::max(main, along);
                    cross += line.cross;
                }
                cross += d.rowGap * static_cast<f32>(t.lines.size() - 1);
            }
            outW = d.wMode == SizeMode::Fixed ? d.w : main + padMain;
            outH = d.hMode == SizeMode::Fixed ? d.h : cross + padCross;
            return;
        }
        for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
            RNode& cn = s.nodes[static_cast<size_t>(c)];
            const Node& cd = s.doc.nodes[cn.src];
            if (!cn.visible || cd.absolute) continue;
            f32 cw = 0, ch = 0;
            childSize(s, c, d.column ? innerW : -1.0f, cw, ch);
            const f32 along = d.column ? ch + cd.margin[0] + cd.margin[2] : cw + cd.margin[1] + cd.margin[3];
            const f32 across = d.column ? cw + cd.margin[1] + cd.margin[3] : ch + cd.margin[0] + cd.margin[2];
            main += along;
            cross = std::max(cross, across);
            ++count;
        }
        if (count > 1) main += (d.column ? d.rowGap : d.columnGap) * static_cast<f32>(count - 1);
        const f32 w = d.column ? cross + padCross : main + padMain;
        const f32 h = d.column ? main + padMain : cross + padCross;
        outW = d.wMode == SizeMode::Fixed ? d.w : w;
        outH = d.hMode == SizeMode::Fixed ? d.h : h;
    }

    // ---- Virtual lists: every row is as large as the first, so where item k goes needs no rows before it

    struct Rows {
        f32 w = 0, h = 0;         // a cell with its margins (along the scrolling; w of rows below each other is their widest)
        f32 stepX = 0, stepY = 0; // from one to the next
        u32 perLine = 1;
    };
    static Rows rowsOf(const Screen& s, i32 index, f32 innerW) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const Node& row = s.doc.nodes[n.src + 1];
        Rows r;
        r.w = std::clamp(row.w, row.minW, row.maxW) + row.margin[1] + row.margin[3];
        r.h = std::clamp(row.h, row.minH, row.maxH) + row.margin[0] + row.margin[2];
        r.stepX = std::max(1.0f, r.w + d.columnGap), r.stepY = std::max(1.0f, r.h + d.rowGap);
        if (d.wrap && innerW > 0.0f) r.perLine = static_cast<u32>(std::max(1.0f, std::floor((innerW + d.columnGap + 0.01f) / r.stepX)));
        return r;
    }
    void virtualExtent(Screen& s, i32 index, f32 innerW, f32& w, f32& h) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        w = h = 0.0f;
        if (!n.virtualTotal || n.src + 1 >= d.end) return;
        const Rows r = rowsOf(s, index, innerW);
        const u32 lines = d.wrap ? (n.virtualTotal + r.perLine - 1) / r.perLine : n.virtualTotal;
        if (d.column || d.wrap) {
            h = static_cast<f32>(lines) * r.stepY - d.rowGap;
            if (d.wrap) w = static_cast<f32>(std::min(r.perLine, n.virtualTotal)) * r.stepX - d.columnGap;
        } else {
            w = static_cast<f32>(lines) * r.stepX - d.columnGap;
        }
        if (d.wrap) return;
        for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) { // across: the rows there are
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
            f32 cw = 0, ch = 0;
            childSize(s, c, d.column ? innerW : -1.0f, cw, ch);
            if (d.column) w = std::max(w, cw + cd.margin[1] + cd.margin[3]);
            else h = std::max(h, ch + cd.margin[0] + cd.margin[2]);
        }
    }
    void placeRows(Screen& s, i32 index, const Rect& inner) {
        const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(index)].src];
        const u32 first = s.nodes[static_cast<size_t>(index)].virtualFirst, total = s.nodes[static_cast<size_t>(index)].virtualTotal;
        const Rows r = rowsOf(s, index, inner.w);
        f32 startX = inner.x;
        if (d.wrap && d.justify != Justify::Start) {
            const f32 free = inner.w - (static_cast<f32>(std::min(r.perLine, total)) * r.stepX - d.columnGap);
            startX += std::max(0.0f, free) * (d.justify == Justify::End ? 1.0f : 0.5f);
        }
        u32 k = first;
        for (i32 c = index + 1; c < static_cast<i32>(s.nodes[static_cast<size_t>(index)].end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end), ++k) {
            RNode& cn = s.nodes[static_cast<size_t>(c)];
            const Node& cd = s.doc.nodes[cn.src];
            cn.visible = wants(s, cn, cd);
            if (!cn.visible) continue;
            f32 w = 0, h = 0;
            childSize(s, c, d.column ? inner.w - cd.margin[1] - cd.margin[3] : -1.0f, w, h);
            const Align self = cd.alignSelf != Align::Auto ? cd.alignSelf : d.alignItems;
            f32 x = startX, y = inner.y;
            if (d.column) {
                const f32 room = inner.w - cd.margin[1] - cd.margin[3];
                if (cd.wMode == SizeMode::Fill || (self == Align::Stretch && cd.wMode != SizeMode::Fixed)) w = std::clamp(room, cd.minW, cd.maxW);
                x += self == Align::Center ? (room - w) * 0.5f : self == Align::End ? room - w : 0.0f;
                y += static_cast<f32>(k) * r.stepY;
            } else if (d.wrap) {
                x += static_cast<f32>(k % r.perLine) * r.stepX;
                y += static_cast<f32>(k / r.perLine) * r.stepY;
            } else {
                const f32 room = inner.h - cd.margin[0] - cd.margin[2];
                if (cd.hMode == SizeMode::Fill || (self == Align::Stretch && cd.hMode != SizeMode::Fixed)) h = std::clamp(room, cd.minH, cd.maxH);
                y += self == Align::Center ? (room - h) * 0.5f : self == Align::End ? room - h : 0.0f;
                x += static_cast<f32>(k) * r.stepX;
            }
            place(s, c, {x + cd.margin[3], y + cd.margin[0], w, h});
        }
    }
    // The rows each virtual list needs for what its scroll area shows. false: some aren't there, make the rows again with s.windows
    bool rowsReach(Screen& s) {
        constexpr u32 kSpare = 3; // lines made before and after the ones in view
        bool all = true;
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            const RNode& n = s.nodes[i];
            if (!s.isVirtual[n.src] || !n.visible || !n.virtualTotal) continue;
            const Node& d = s.doc.nodes[n.src];
            i32 a = n.parent;
            while (a >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].widget != WidgetKind::Scroll) a = s.nodes[static_cast<size_t>(a)].parent;
            if (a < 0) continue;
            const Rect view = s.nodes[static_cast<size_t>(a)].rect;
            const Rows r = rowsOf(s, static_cast<i32>(i), n.rect.w - d.padding[1] - d.padding[3]);
            const bool vertical = d.column || d.wrap;
            const f32 step = vertical ? r.stepY : r.stepX;
            const f32 from = vertical ? view.y - n.rect.y - d.padding[0] : view.x - n.rect.x - d.padding[3];
            const u32 lines = (n.virtualTotal + r.perLine - 1) / r.perLine;
            const auto line = [&](f32 at) { return static_cast<u32>(std::clamp(std::floor(at / step), 0.0f, static_cast<f32>(lines - 1))); };
            const u32 top = line(from), bottom = line(from + (vertical ? view.h : view.w));
            const u32 have = static_cast<u32>(childCount(s, i));
            const u32 needFirst = top * r.perLine, needEnd = std::min(n.virtualTotal, (bottom + 1) * r.perLine);
            // One spare line must stay on each side: the next step of the focus goes there
            const u32 wantFirst = top > 0 ? (top - 1) * r.perLine : 0, wantEnd = std::min(n.virtualTotal, needEnd + r.perLine);
            if (n.virtualFirst <= std::min(wantFirst, needFirst) && n.virtualFirst + have >= wantEnd) continue;
            RowWindow w{n.src, n.listIndex, (top > kSpare ? top - kSpare : 0) * r.perLine, 0};
            w.count = std::min(n.virtualTotal, (bottom + 1 + kSpare) * r.perLine) - w.first;
            const auto old = std::find_if(s.windows.begin(), s.windows.end(), [&](const RowWindow& o) { return o.src == w.src && o.listIndex == w.listIndex; });
            if (old != s.windows.end()) *old = w;
            else s.windows.push_back(w);
            all = false;
        }
        return all;
    }
    static size_t childCount(const Screen& s, size_t index) {
        size_t n = 0;
        for (size_t c = index + 1; c < s.nodes[index].end; c = s.nodes[c].end) ++n;
        return n;
    }

    // Size a child wants (fill counts as minimum size)
    void childSize(Screen& s, i32 index, f32 availW, f32& w, f32& h) {
        const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(index)].src];
        f32 iw = d.w, ih = d.h;
        if (d.wMode == SizeMode::Hug || d.hMode == SizeMode::Hug || d.kind == NodeKind::Text) intrinsic(s, index, availW, iw, ih);
        w = d.wMode == SizeMode::Fixed ? d.w : d.wMode == SizeMode::Hug ? iw : d.minW;
        h = d.hMode == SizeMode::Fixed ? d.h : d.hMode == SizeMode::Hug ? ih : d.minH;
        w = std::clamp(w, d.minW, d.maxW);
        h = std::clamp(h, d.minH, d.maxH);
        if (!d.widthGroup.empty()) {
            size_t g = 0;
            while (g < s.widths.size() && s.widths[g].name != d.widthGroup) ++g;
            if (g == s.widths.size()) s.widths.push_back({d.widthGroup, 0.0f, 0.0f});
            s.widths[g].now = std::max(s.widths[g].now, w);
            w = std::max(w, s.widths[g].used);
        }
    }

    // After a layout: whether every "sameWidth" group was laid out with the width its widest node wants
    static bool widthsSettled(Screen& s) {
        bool settled = true;
        for (WidthGroup& g : s.widths) {
            settled &= std::fabs(g.now - g.used) < 0.01f;
            g.used = g.now, g.now = 0.0f;
        }
        return settled;
    }

    void place(Screen& s, i32 index, Rect r) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (!d.widthRatioField.empty()) { // width ratio binding (health bars)
            Value v;
            if (resolve(s, n, d.widthRatioField, v)) r.w *= static_cast<f32>(std::clamp(d.widthRatioRange.apply(numberOf(v)), 0.0, 1.0));
            else missingField(s, d.widthRatioField);
        }
        if (!d.scaleField.empty()) { // scale binding: about the box centre
            Value v;
            if (resolve(s, n, d.scaleField, v)) {
                const f32 k = static_cast<f32>(std::max(0.0, numberOf(v)));
                r.x += r.w * (1.0f - k) * 0.5f;
                r.y += r.h * (1.0f - k) * 0.5f;
                r.w *= k;
                r.h *= k;
            } else {
                missingField(s, d.scaleField);
            }
        }
        if (!d.offsetXField.empty()) { // offset binding: moves the box (children follow, laid out inside it)
            Value x, y;
            if (resolve(s, n, d.offsetXField, x) && resolve(s, n, d.offsetYField, y)) {
                r.x += static_cast<f32>(numberOf(x));
                r.y += static_cast<f32>(numberOf(y));
            } else {
                missingField(s, d.offsetXField + " / " + d.offsetYField);
            }
        }
        if (!d.indentField.empty()) {
            Value v;
            if (resolve(s, n, d.indentField, v)) {
                const f32 in = std::clamp(static_cast<f32>(numberOf(v)) * d.indentUnits, 0.0f, std::max(0.0f, r.w));
                r.x += in, r.w -= in;
            } else {
                missingField(s, d.indentField);
            }
        }
        n.rect = r;
        if (d.moveTime > 0.0f) trackMove(s, n, d);
        if (d.kind == NodeKind::Text) {
            const f32 alongX = d.wMode == SizeMode::Hug ? -1.0f : r.w, alongY = d.hMode == SizeMode::Hug ? -1.0f : r.h;
            const bool column = d.vertical && d.widget != WidgetKind::TextInput;
            shapeText(s, index, column ? alongY : alongX, column ? alongX : alongY);
            if (s.editing == index && n.shaped.plain) followCaret(n, d);
        }
        layoutChildren(s, index);
    }

    // "moveTransition": the layout put the node elsewhere in its parent (scrolling isn't that)
    static void trackMove(const Screen& s, RNode& n, const Node& d) {
        RNode::Motion& m = n.motion;
        f32 x = n.rect.x, y = n.rect.y;
        if (n.parent >= 0) {
            const RNode& p = s.nodes[static_cast<size_t>(n.parent)];
            const Node& pd = s.doc.nodes[p.src];
            const f32 scroll = pd.widget == WidgetKind::Scroll ? p.scroll : 0.0f;
            x += (pd.scrollHorizontal ? scroll : 0.0f) - p.rect.x, y += (pd.scrollHorizontal ? 0.0f : scroll) - p.rect.y;
        }
        if (m.placed && (std::fabs(x - m.x) > 0.01f || std::fabs(y - m.y) > 0.01f)) {
            const f32 left = 1.0f - easeCurve(d.moveEase, m.age);
            m.shiftX = m.shiftX * left + m.x - x, m.shiftY = m.shiftY * left + m.y - y;
            m.age = 0.0f;
        }
        m.x = x, m.y = y, m.placed = true;
    }

    void placeConstrained(Screen& s, i32 c, const Rect& parentRect, f32 designW, f32 designH, f32 scrollX, f32 scrollY) {
        const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
        f32 w = 0, h = 0;
        childSize(s, c, cd.wMode == SizeMode::Fill ? parentRect.w - cd.x : -1.0f, w, h);
        if (cd.wMode == SizeMode::Fill) w = std::clamp(parentRect.w - cd.x, cd.minW, cd.maxW);
        if (cd.hMode == SizeMode::Fill) h = std::clamp(parentRect.h - cd.y, cd.minH, cd.maxH);
        auto axis = [](Constraint k, f32 pos, f32 size, f32 design, f32 actual, f32& outPos, f32& outSize) {
            outSize = size;
            switch (k) {
            case Constraint::Start: outPos = pos; break;
            case Constraint::End: outPos = actual - (design - pos - size) - size; break;
            case Constraint::Both:
                outPos = pos;
                outSize = std::max(0.0f, actual - pos - (design - pos - size));
                break;
            case Constraint::Center: outPos = actual * 0.5f + (pos + size * 0.5f - design * 0.5f) - size * 0.5f; break;
            case Constraint::Scale: {
                const f32 k2 = design > 0 ? actual / design : 1.0f;
                outPos = pos * k2;
                outSize = size * k2;
                break;
            }
            }
        };
        f32 x = 0, y = 0, outW = w, outH = h;
        axis(cd.ch, cd.x, w, designW, parentRect.w, x, outW);
        axis(cd.cv, cd.y, h, designH, parentRect.h, y, outH);
        place(s, c, {parentRect.x + x - scrollX, parentRect.y + y - scrollY, outW, outH});
    }

    // What a safeArea node's children keep free at the top, right, bottom, left (logical units)
    static void coveredOf(const Screen& s, const Node& d, const Rect& r, f32 out[4]) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        if (!d.safeArea) return;
        out[0] = std::max(0.0f, s.safe[0] - r.y), out[1] = std::max(0.0f, r.x + r.w - (s.rootW - s.safe[1]));
        out[2] = std::max(0.0f, r.y + r.h - (s.rootH - s.safe[2])), out[3] = std::max(0.0f, s.safe[3] - r.x);
    }
    static Rect without(const Rect& r, const f32 edges[4]) {
        return {r.x + edges[3], r.y + edges[0], std::max(0.0f, r.w - edges[1] - edges[3]), std::max(0.0f, r.h - edges[0] - edges[2])};
    }

    // A node with an "on hide" look has blended to it, and its one-time "on hide play" is over
    bool gone(const Screen& s, const RNode& n, const Node& d) const {
        if (n.mix[static_cast<int>(State::Hide)] < 1.0f) return false;
        for (const StateOverride& o : d.states)
            if (o.state == State::Hide && o.hasPlay && n.playing == o.play)
                if (const Animation* a = findAnimation(s.doc.animations, theme.animations, o.play); a && a->ends()) return n.animTime - a->delay >= a->length();
        return true;
    }

    void layoutChildren(Screen& s, i32 index) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const bool scroll = d.widget == WidgetKind::Scroll;
        const f32 sx = scroll && d.scrollHorizontal ? n.scroll : 0.0f, sy = scroll && !d.scrollHorizontal ? n.scroll : 0.0f;
        const Rect r = n.rect;
        const f32 designW = d.w > 0 ? d.w : r.w, designH = d.h > 0 ? d.h : r.h;
        f32 covered[4];
        coveredOf(s, d, r, covered);
        const Rect safe = without(r, covered);
        if (s.isVirtual[n.src]) {
            placeRows(s, index, without(safe, d.padding));
            return;
        }
        std::vector<i32>& flow = scratchAt(d.depth).flow;
        flow.clear();
        for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
            RNode& cn = s.nodes[static_cast<size_t>(c)];
            const Node& cd = s.doc.nodes[cn.src];
            // A node with an "on hide" look stays (and takes its place) until it has blended to it
            cn.visible = !s.isTip[cn.src] && (wants(s, cn, cd) || (cd.hasHide && cn.stateInit && !gone(s, cn, cd)));
            if (!cn.visible) continue;
            if (d.layout == LayoutKind::None || cd.absolute) placeConstrained(s, c, cd.bleed ? r : safe, designW, designH, sx, sy);
            else flow.push_back(c);
        }
        if (d.layout == LayoutKind::Flex && !flow.empty()) flex(s, index, flow, sx, sy);
        if (d.layout == LayoutKind::Grid && !flow.empty()) grid(s, index, flow, sx, sy);
        if (d.layout == LayoutKind::Radial && !flow.empty()) { // around the middle, clockwise
            const Rect inner = without(safe, d.padding);
            const bool full = std::fabs(d.radialSweep) >= 359.9f;
            const f32 step = d.radialSweep / static_cast<f32>(std::max<size_t>(full ? flow.size() : flow.size() - 1, 1));
            for (size_t k = 0; k < flow.size(); ++k) {
                const f32 a = (d.radialStart + step * static_cast<f32>(k)) * kDegToRad;
                f32 w = 0, h = 0;
                childSize(s, flow[k], inner.w, w, h);
                place(s, flow[k], {inner.x + inner.w * 0.5f + std::sin(a) * d.radialRadius - w * 0.5f - sx, inner.y + inner.h * 0.5f - std::cos(a) * d.radialRadius - h * 0.5f - sy, w, h});
            }
        }
        // Scroll area: end of content
        if (scroll) {
            f32 extent = 0.0f;
            for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
                const RNode& cn = s.nodes[static_cast<size_t>(c)];
                if (!cn.visible) continue;
                extent = std::max(extent, d.scrollHorizontal ? cn.rect.x + cn.rect.w + sx - r.x : cn.rect.y + cn.rect.h + sy - r.y);
            }
            s.nodes[static_cast<size_t>(index)].contentExtent = extent + (d.scrollHorizontal ? d.padding[1] + covered[1] : d.padding[2] + covered[2]);
        }
    }

    // The children `flow` of a flex frame, measured, into t.items. innerW < 0: its width isn't known
    void flowItems(Screen& s, const Node& d, const std::vector<i32>& flow, f32 innerW, Scratch& t) {
        const bool col = d.column;
        std::vector<FlexItem>& items = t.items;
        items.clear();
        for (i32 c : flow) {
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
            FlexItem it;
            const SizeMode mainMode = col ? cd.hMode : cd.wMode, crossMode = col ? cd.wMode : cd.hMode;
            it.grow = mainMode == SizeMode::Fill;
            it.late = !col && it.grow && cd.hMode == SizeMode::Hug && cd.widthGroup.empty();
            f32 w = cd.minW, h = cd.minH;
            if (!it.late) childSize(s, c, col && innerW >= 0.0f ? innerW - cd.margin[1] - cd.margin[3] : -1.0f, w, h);
            it.node = c;
            it.main = col ? h : w;
            it.cross = col ? w : h;
            it.m0 = col ? cd.margin[0] : cd.margin[3];
            it.m1 = col ? cd.margin[2] : cd.margin[1];
            it.c0 = col ? cd.margin[3] : cd.margin[0];
            it.c1 = col ? cd.margin[1] : cd.margin[2];
            const Align self = cd.alignSelf != Align::Auto ? cd.alignSelf : d.alignItems;
            it.stretch = crossMode == SizeMode::Fill || (self == Align::Stretch && crossMode != SizeMode::Fixed);
            it.minMain = col ? cd.minH : cd.minW;
            it.maxMain = col ? cd.maxH : cd.maxW;
            items.push_back(it);
        }
        if (d.reverse) std::reverse(items.begin(), items.end());
    }
    // t.items into t.lines ("wrap"), the room left on a line to its fill children (share), then how far each line goes across.
    // A row's fill child with a hug height is measured here, at the width it got: its text or its own lines break there
    void flowLines(Screen& s, const Node& d, f32 mainSize, bool share, Scratch& t) {
        const f32 mainGap = d.column ? d.rowGap : d.columnGap;
        std::vector<FlexItem>& items = t.items;
        std::vector<FlexLine>& lines = t.lines;
        lines.clear();
        {
            size_t begin = 0;
            f32 used = 0.0f;
            for (size_t i = 0; i < items.size(); ++i) {
                const f32 size = items[i].main + items[i].m0 + items[i].m1;
                if (d.wrap && i > begin && used + mainGap + size > mainSize + 0.01f) {
                    lines.push_back({begin, i});
                    begin = i;
                    used = 0.0f;
                }
                used += (i > begin ? mainGap : 0.0f) + size;
            }
            lines.push_back({begin, items.size()});
        }
        for (FlexLine& line : lines) {
            f32 used = 0.0f;
            u32 grow = 0;
            for (size_t i = line.begin; i < line.end; ++i) {
                used += items[i].main + items[i].m0 + items[i].m1;
                if (items[i].grow) ++grow;
            }
            used += mainGap * static_cast<f32>(line.end - line.begin - 1);
            const f32 free = mainSize - used;
            for (size_t i = line.begin; i < line.end; ++i) {
                FlexItem& it = items[i];
                if (share && it.grow && free > 0.0f) it.main = std::clamp(it.main + free / static_cast<f32>(grow), it.minMain, it.maxMain);
                if (it.late) {
                    f32 w = 0;
                    childSize(s, it.node, it.main > 0.0f ? it.main : -1.0f, w, it.cross);
                }
                line.cross = std::max(line.cross, it.cross + it.c0 + it.c1);
            }
        }
    }

    void flex(Screen& s, i32 index, const std::vector<i32>& flow, f32 sx, f32 sy) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const bool col = d.column;
        f32 covered[4];
        coveredOf(s, d, n.rect, covered);
        const Rect inner = without(without(n.rect, covered), d.padding);
        const f32 innerX = inner.x - sx, innerY = inner.y - sy, innerW = inner.w, innerH = inner.h;
        const f32 mainSize = col ? innerH : innerW, crossSize = col ? innerW : innerH;
        const f32 mainGap = col ? d.rowGap : d.columnGap, crossGap = col ? d.columnGap : d.rowGap;

        Scratch& t = scratchAt(d.depth);
        std::vector<FlexItem>& items = t.items;
        flowItems(s, d, flow, innerW, t);
        std::vector<FlexLine>& lines = t.lines;
        flowLines(s, d, mainSize, true, t);
        if (lines.size() == 1 && !d.wrap) lines[0].cross = crossSize; // a single line takes the whole cross axis
        // Multi-line distribution
        f32 linesCross = 0.0f;
        for (const FlexLine& l : lines) linesCross += l.cross;
        linesCross += crossGap * static_cast<f32>(lines.size() - 1);
        f32 crossPos = 0.0f, crossBetween = crossGap;
        if (lines.size() > 1) {
            const f32 freeCross = crossSize - linesCross;
            if (d.alignContent == Align::Stretch && freeCross > 0) {
                for (FlexLine& l : lines) l.cross += freeCross / static_cast<f32>(lines.size());
            } else if (d.alignContent == Align::Center) {
                crossPos = freeCross * 0.5f;
            } else if (d.alignContent == Align::End) {
                crossPos = freeCross;
            } else if (d.alignContentJustify == Justify::SpaceBetween && lines.size() > 1) {
                crossBetween += std::max(0.0f, freeCross) / static_cast<f32>(lines.size() - 1);
            } else if (d.alignContentJustify == Justify::SpaceAround) {
                crossBetween += std::max(0.0f, freeCross) / static_cast<f32>(lines.size());
                crossPos = std::max(0.0f, freeCross) / static_cast<f32>(lines.size()) * 0.5f;
            } else if (d.alignContentJustify == Justify::SpaceEvenly) {
                crossBetween += std::max(0.0f, freeCross) / static_cast<f32>(lines.size() + 1);
                crossPos = std::max(0.0f, freeCross) / static_cast<f32>(lines.size() + 1);
            }
        }
        for (const FlexLine& line : lines) {
            f32 used = 0.0f;
            for (size_t i = line.begin; i < line.end; ++i) used += items[i].main + items[i].m0 + items[i].m1;
            const size_t count = line.end - line.begin;
            f32 free = mainSize - used - mainGap * static_cast<f32>(count - 1);
            f32 pos = 0.0f, between = mainGap;
            switch (d.justify) {
            case Justify::Start: break;
            case Justify::Center: pos = free * 0.5f; break;
            case Justify::End: pos = free; break;
            case Justify::SpaceBetween:
                if (count > 1 && free > 0) between += free / static_cast<f32>(count - 1);
                break;
            case Justify::SpaceAround:
                if (free > 0) {
                    between += free / static_cast<f32>(count);
                    pos = free / static_cast<f32>(count) * 0.5f;
                }
                break;
            case Justify::SpaceEvenly:
                if (free > 0) {
                    between += free / static_cast<f32>(count + 1);
                    pos = free / static_cast<f32>(count + 1);
                }
                break;
            }
            for (size_t i = line.begin; i < line.end; ++i) {
                FlexItem& it = items[i];
                const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(it.node)].src];
                const Align self = cd.alignSelf != Align::Auto ? cd.alignSelf : d.alignItems;
                const f32 lineCross = line.cross - it.c0 - it.c1;
                const f32 cross = it.stretch ? lineCross : it.cross;
                f32 offset = 0.0f;
                if (!it.stretch) {
                    if (self == Align::Center) offset = (lineCross - cross) * 0.5f;
                    else if (self == Align::End) offset = lineCross - cross;
                }
                pos += it.m0;
                const f32 mx = pos, cx = crossPos + it.c0 + offset;
                Rect cr = col ? Rect{innerX + cx, innerY + mx, cross, it.main} : Rect{innerX + mx, innerY + cx, it.main, cross};
                place(s, it.node, cr);
                pos += it.main + it.m1 + between;
            }
            crossPos += line.cross + crossBetween;
        }
    }

    // ---------------------------------------------------------------- Grid

    // Decides a cell per child: the given cell if any, otherwise empty cells in row (or column) order. Outside the tracks, clamped to the last track
    void gridItems(Screen& s, const Node& d, const std::vector<i32>& flow, Scratch& t) {
        const u32 rows = static_cast<u32>(std::max<size_t>(1, d.rows.size())), cols = static_cast<u32>(std::max<size_t>(1, d.columns.size()));
        std::vector<u8>& used = t.used;
        used.assign(static_cast<size_t>(rows) * cols, 0);
        auto mark = [&](const GridItem& it) {
            for (u32 r = it.row; r < it.row + it.rowSpan; ++r)
                for (u32 c = it.col; c < it.col + it.colSpan; ++c) used[static_cast<size_t>(r) * cols + c] = 1;
        };
        std::vector<GridItem>& items = t.grid;
        items.clear();
        for (i32 c : flow) { // explicitly placed cells first
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
            GridItem it{c, 0, 0, 1, 1};
            if (cd.cellRow > 0 && cd.cellColumn > 0) {
                it.row = std::min<u32>(cd.cellRow - 1u, rows - 1);
                it.col = std::min<u32>(cd.cellColumn - 1u, cols - 1);
                it.rowSpan = std::clamp<u32>(cd.rowSpan, 1, rows - it.row);
                it.colSpan = std::clamp<u32>(cd.columnSpan, 1, cols - it.col);
                mark(it);
            } else {
                it.row = it.col = ~0u;
            }
            items.push_back(it);
        }
        u32 cursor = 0;
        for (GridItem& it : items) {
            if (it.row != ~0u) continue;
            while (cursor < rows * cols) {
                const u32 r = d.gridColumnFlow ? cursor % rows : cursor / cols;
                const u32 c = d.gridColumnFlow ? cursor / rows : cursor % cols;
                ++cursor;
                if (!used[static_cast<size_t>(r) * cols + c]) {
                    it.row = r;
                    it.col = c;
                    break;
                }
            }
            if (it.row == ~0u) it.row = rows - 1, it.col = cols - 1; // if out of cells, overlaps the last cell
            mark(it);
        }
    }

    // Track sizes: fixed/% as is, auto is the largest size of single-cell children, fr shares the remaining space by ratio (minimum is content).
    // If inner < 0, sized to content (% and fr behave like auto). Without fr and with stretch, auto tracks share the remaining space
    static void gridTracks(const std::vector<Track>& tracks, f32 inner, f32 gap, const std::vector<f32>& content, bool stretch,
                           std::vector<f32>& out, std::vector<u8>& fixed) {
        const size_t n = std::max<size_t>(1, tracks.size());
        out.assign(n, 0.0f);
        f32 used = gap * static_cast<f32>(n - 1), fr = 0.0f;
        u32 autos = 0;
        for (size_t i = 0; i < n; ++i) {
            const Track t = i < tracks.size() ? tracks[i] : Track{};
            const f32 c = i < content.size() ? content[i] : 0.0f;
            switch (t.kind) {
            case TrackKind::Fixed: out[i] = t.value; break;
            case TrackKind::Percent: out[i] = inner >= 0.0f ? inner * t.value * 0.01f : c; break;
            case TrackKind::Auto: out[i] = c, ++autos; break;
            case TrackKind::Flex: out[i] = c, fr += t.value; break;
            }
            if (t.kind != TrackKind::Flex) used += out[i];
        }
        if (inner < 0.0f) return;
        if (fr > 0.0f) {
            // fr tracks that would shrink below content are fixed at content size and the rest is redistributed
            fixed.assign(n, 0);
            for (int pass = 0; pass < 4; ++pass) {
                f32 left = inner - used, frLeft = 0.0f;
                for (size_t i = 0; i < n; ++i)
                    if (i < tracks.size() && tracks[i].kind == TrackKind::Flex) {
                        if (fixed[i]) left -= out[i];
                        else frLeft += tracks[i].value;
                    }
                bool again = false;
                for (size_t i = 0; i < n; ++i) {
                    if (i >= tracks.size() || tracks[i].kind != TrackKind::Flex || fixed[i]) continue;
                    const f32 c = i < content.size() ? content[i] : 0.0f;
                    const f32 share = frLeft > 0.0f ? std::max(0.0f, left) * tracks[i].value / frLeft : 0.0f;
                    if (share < c) fixed[i] = 1, out[i] = c, again = true;
                    else out[i] = share;
                }
                if (!again) break;
            }
        } else if (stretch && autos > 0 && inner > used) {
            const f32 extra = (inner - used) / static_cast<f32>(autos);
            for (size_t i = 0; i < n; ++i)
                if (i >= tracks.size() || tracks[i].kind == TrackKind::Auto) out[i] += extra;
        }
    }

    // Columns are decided first (without text wrapping), then row heights with those widths (t.grid → t.cols, t.rows). If innerW/innerH < 0, sized to content
    void gridSolve(Screen& s, const Node& d, Scratch& t, f32 innerW, f32 innerH) {
        t.colContent.assign(std::max<size_t>(1, d.columns.size()), 0.0f);
        t.rowContent.assign(std::max<size_t>(1, d.rows.size()), 0.0f);
        for (const GridItem& it : t.grid) {
            if (it.colSpan != 1) continue;
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(it.node)].src];
            f32 w = 0, h = 0;
            childSize(s, it.node, -1.0f, w, h);
            t.colContent[it.col] = std::max(t.colContent[it.col], w + cd.margin[1] + cd.margin[3]);
        }
        gridTracks(d.columns, innerW, d.columnGap, t.colContent, d.justifyStretch, t.cols, t.fixed);
        for (const GridItem& it : t.grid) {
            if (it.rowSpan != 1) continue;
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(it.node)].src];
            f32 cellW = d.columnGap * static_cast<f32>(it.colSpan - 1);
            for (u32 c = it.col; c < it.col + it.colSpan; ++c) cellW += t.cols[c];
            f32 w = 0, h = 0;
            childSize(s, it.node, cellW - cd.margin[1] - cd.margin[3], w, h);
            t.rowContent[it.row] = std::max(t.rowContent[it.row], h + cd.margin[0] + cd.margin[2]);
        }
        gridTracks(d.rows, innerH, d.rowGap, t.rowContent, d.alignContent == Align::Stretch, t.rows, t.fixed);
    }

    static f32 trackSum(const std::vector<f32>& sizes, f32 gap) {
        f32 sum = gap * static_cast<f32>(sizes.size() - 1);
        for (f32 v : sizes) sum += v;
        return sum;
    }

    // Distribution of remaining space (justify: columns, alignContent: rows) → track start positions
    static void trackStarts(const std::vector<f32>& sizes, f32 gap, f32 inner, Justify j, Align a, std::vector<f32>& starts) {
        const size_t n = sizes.size();
        const f32 free = std::max(0.0f, inner - trackSum(sizes, gap));
        f32 pos = 0.0f, between = gap;
        if (a == Align::Center) pos = free * 0.5f;
        else if (a == Align::End) pos = free;
        else if (j == Justify::Center) pos = free * 0.5f;
        else if (j == Justify::End) pos = free;
        else if (j == Justify::SpaceBetween && n > 1) between += free / static_cast<f32>(n - 1);
        else if (j == Justify::SpaceAround) between += free / static_cast<f32>(n), pos = free / static_cast<f32>(n) * 0.5f;
        else if (j == Justify::SpaceEvenly) between += free / static_cast<f32>(n + 1), pos = free / static_cast<f32>(n + 1);
        starts.resize(n);
        for (size_t i = 0; i < n; ++i) {
            starts[i] = pos;
            pos += sizes[i] + between;
        }
    }

    void grid(Screen& s, i32 index, const std::vector<i32>& flow, f32 sx, f32 sy) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        f32 covered[4];
        coveredOf(s, d, n.rect, covered);
        const Rect inner = without(without(n.rect, covered), d.padding);
        const f32 innerX = inner.x - sx, innerY = inner.y - sy, innerW = inner.w, innerH = inner.h;
        Scratch& t = scratchAt(d.depth);
        gridItems(s, d, flow, t);
        gridSolve(s, d, t, innerW, innerH);
        const std::vector<f32>& cols = t.cols;
        const std::vector<f32>& rows = t.rows;
        std::vector<f32>& colStart = t.colStart;
        std::vector<f32>& rowStart = t.rowStart;
        // Column distribution uses justify, row distribution alignContent (if Align is start/center/end, that; otherwise space-*)
        trackStarts(cols, d.columnGap, innerW, d.justify, Align::Start, colStart);
        trackStarts(rows, d.rowGap, innerH, d.alignContentJustify, d.alignContent, rowStart);
        for (const GridItem& it : t.grid) {
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(it.node)].src];
            const u32 c1 = it.col + it.colSpan - 1, r1 = it.row + it.rowSpan - 1;
            const f32 cellX = colStart[it.col] + cd.margin[3], cellY = rowStart[it.row] + cd.margin[0];
            const f32 cellW = std::max(0.0f, colStart[c1] + cols[c1] - colStart[it.col] - cd.margin[1] - cd.margin[3]);
            const f32 cellH = std::max(0.0f, rowStart[r1] + rows[r1] - rowStart[it.row] - cd.margin[0] - cd.margin[2]);
            f32 w = 0, h = 0;
            childSize(s, it.node, cellW, w, h);
            const Align hAlign = cd.justifySelf != Align::Auto ? cd.justifySelf : d.justifyItems;
            const Align vAlign = cd.alignSelf != Align::Auto ? cd.alignSelf : d.alignItems;
            if (cd.wMode == SizeMode::Fill || (hAlign == Align::Stretch && cd.wMode != SizeMode::Fixed)) w = std::clamp(cellW, cd.minW, cd.maxW);
            if (cd.hMode == SizeMode::Fill || (vAlign == Align::Stretch && cd.hMode != SizeMode::Fixed)) h = std::clamp(cellH, cd.minH, cd.maxH);
            const f32 ox = hAlign == Align::Center ? (cellW - w) * 0.5f : hAlign == Align::End ? cellW - w : 0.0f;
            const f32 oy = vAlign == Align::Center ? (cellH - h) * 0.5f : vAlign == Align::End ? cellH - h : 0.0f;
            place(s, it.node, {innerX + cellX + ox, innerY + cellY + oy, w, h});
        }
    }

    // "thumb" nodes: a slider's thumb moves along its parent's inner box to the value; a scroll area's bar thumb takes the
    // view/content share of the parent's inner length at the scroll position and is hidden when everything fits
    void placeThumbs(Screen& s) {
        for (size_t i = 1; i < s.nodes.size(); ++i) {
            RNode& n = s.nodes[i];
            const Node& d = s.doc.nodes[n.src];
            if (!d.thumb || !n.visible || n.parent < 0) continue;
            if (n.thumbTarget == -2) {
                auto follows = [&](size_t j) {
                    const WidgetKind w = s.doc.nodes[s.nodes[j].src].widget;
                    return w == WidgetKind::Slider || w == WidgetKind::Scroll || w == WidgetKind::Pad;
                };
                i32 found = -1;
                if (d.thumbOf.empty()) {
                    for (i32 p = n.parent; p >= 0; p = s.nodes[static_cast<size_t>(p)].parent)
                        if (follows(static_cast<size_t>(p))) {
                            found = p;
                            break;
                        }
                } else {
                    for (size_t j = 0; j < s.nodes.size() && found < 0; ++j)
                        if (s.doc.nodes[s.nodes[j].src].name == d.thumbOf && follows(j)) found = static_cast<i32>(j);
                }
                if (found < 0) bindingError(s, "thumb " + d.thumbOf + ": no slider or scroll area " + (d.thumbOf.empty() ? "around it" : "of that name"));
                n.thumbTarget = found;
            }
            if (n.thumbTarget < 0) continue;
            const RNode& tn = s.nodes[static_cast<size_t>(n.thumbTarget)];
            const Node& td = s.doc.nodes[tn.src];
            const RNode& pn = s.nodes[static_cast<size_t>(n.parent)];
            const Node& pd = s.doc.nodes[pn.src];
            const f32 innerX = pn.rect.x + pd.padding[3], innerY = pn.rect.y + pd.padding[0];
            const f32 innerW = std::max(0.0f, pn.rect.w - pd.padding[1] - pd.padding[3]), innerH = std::max(0.0f, pn.rect.h - pd.padding[0] - pd.padding[2]);
            Rect r = n.rect;
            if (td.widget == WidgetKind::Slider) {
                Value v;
                f64 value = td.sliderMin;
                if (resolve(s, tn, td.field, v)) value = numberOf(v);
                else missingField(s, td.field);
                const f64 span = static_cast<f64>(td.sliderMax) - td.sliderMin;
                const f64 t = span > 0.0 ? std::clamp((value - td.sliderMin) / span, 0.0, 1.0) : 0.0;
                r.x = innerX + static_cast<f32>(t) * std::max(0.0f, innerW - r.w);
            } else if (td.widget == WidgetKind::Pad) {
                r.x = innerX + padShare(s, tn, td, 0) * std::max(0.0f, innerW - r.w);
                r.y = innerY + padShare(s, tn, td, 1) * std::max(0.0f, innerH - r.h);
            } else {
                const bool horizontal = td.scrollHorizontal;
                const f32 view = horizontal ? tn.rect.w : tn.rect.h;
                const f32 hidden = tn.contentExtent - view;
                if (hidden <= 0.5f || view <= 0.0f) { // everything fits: no bar
                    n.visible = false;
                    continue;
                }
                const f32 track = horizontal ? innerW : innerH;
                const f32 length = std::clamp(track * view / tn.contentExtent, std::min(track, 12.0f), track);
                const f32 along = (track - length) * std::clamp(tn.scroll / hidden, 0.0f, 1.0f);
                if (horizontal) {
                    r.x = innerX + along;
                    r.w = length;
                } else {
                    r.y = innerY + along;
                    r.h = length;
                }
            }
            const f32 dx = r.x - n.rect.x, dy = r.y - n.rect.y;
            if (dx == 0.0f && dy == 0.0f && r.w == n.rect.w && r.h == n.rect.h) continue;
            if (r.w != n.rect.w || r.h != n.rect.h) { // the bar changed its length: lay its own children out again
                n.rect = r;
                layoutChildren(s, static_cast<i32>(i));
                continue;
            }
            for (size_t c = i; c < n.end; ++c) { // the thumb and what is inside it move together
                s.nodes[c].rect.x += dx;
                s.nodes[c].rect.y += dy;
            }
        }
    }

    // How far along its box a pad's point is, across (0) or down (1)
    f32 padShare(Screen& s, const RNode& n, const Node& d, int axis) {
        Value v;
        const std::string& field = axis ? d.fieldY : d.field;
        if (!resolve(s, n, field, v)) return missingField(s, field), 0.0f;
        const f32 from = d.padRange[axis * 2], to = d.padRange[axis * 2 + 1];
        return to == from ? 0.0f : std::clamp((static_cast<f32>(numberOf(v)) - from) / (to - from), 0.0f, 1.0f);
    }

    // ---- Popups

    // A tooltip or popup frame that isn't shown now
    static bool apart(const Screen& s, i32 i) {
        if (!s.isTip[s.nodes[static_cast<size_t>(i)].src] || i == s.tip) return false;
        for (const Popup& p : s.popups)
            if (p.node == i) return false;
        return true;
    }
    static bool within(const Screen& s, const Popup& p, i32 i) {
        return p.node >= 0 && i >= p.node && i < static_cast<i32>(s.nodes[static_cast<size_t>(p.node)].end);
    }
    static const Popup* topPopup(const Screen& s) {
        for (size_t p = s.popups.size(); p-- > 0;)
            if (!s.popups[p].leaving) return &s.popups[p];
        return nullptr;
    }
    // While popups are open only they take the pointer; one that is closing takes nothing
    static bool reachable(const Screen& s, i32 i) {
        bool open = false, inside = false;
        for (const Popup& p : s.popups) {
            const bool in = within(s, p, i);
            if (in && p.leaving) return false;
            open |= !p.leaving;
            inside |= in;
        }
        return !open || inside;
    }

    void openPopup(Screen& s, i32 owner, u32 src, PopupSide side, f32 x, f32 y) {
        const NodeKey by = owner >= 0 ? keyOf(s, owner) : NodeKey{};
        for (size_t p = 0; p < s.popups.size(); ++p)
            if (s.popups[p].src == src) { // it is open: the same node closes it, another one moves it
                const bool same = s.popups[p].owner == by && !s.popups[p].leaving;
                closePopups(s, p);
                if (same) return;
                s.popups.erase(std::remove_if(s.popups.begin(), s.popups.end(), [&](const Popup& o) { return o.src == src; }), s.popups.end());
                break;
            }
        Popup p;
        p.owner = by;
        p.src = src;
        p.side = side;
        p.x = x, p.y = y;
        p.focuses = focusVisible;
        s.popups.push_back(p);
    }
    void openFrom(Screen& s, i32 owner) { // an "opens" line
        const RNode& n = s.nodes[static_cast<size_t>(owner)];
        const Node& d = s.doc.nodes[n.src];
        const i32 frame = docNode(s, d.opens);
        if (frame < 0) return;
        const bool pointer = d.opensAt == PopupSide::Pointer && !focusVisible;
        openPopup(s, owner, static_cast<u32>(frame), pointer || d.opensAt != PopupSide::Pointer ? d.opensAt : PopupSide::Below, boardX(s, pointerNowX),
                  boardY(s, pointerNowY));
    }
    // Closes the open popup number `from` and those over it
    void closePopups(Screen& s, size_t from) {
        for (size_t p = s.popups.size(); p-- > from;) {
            Popup& o = s.popups[p];
            if (o.leaving) continue;
            if (s.focus >= 0 && within(s, o, s.focus)) s.focus = o.owner ? indexOf(s, o.owner) : -1;
            if (s.editing >= 0 && within(s, o, s.editing)) s.editing = -1;
            if (s.doc.nodes[o.src].hasHide && o.node >= 0) {
                o.leaving = true;
                continue;
            }
            if (o.node >= 0)
                for (size_t i = static_cast<size_t>(o.node); i < s.nodes[static_cast<size_t>(o.node)].end; ++i) s.nodes[i].visible = false;
            s.popups.erase(s.popups.begin() + static_cast<std::ptrdiff_t>(p));
        }
    }
    void closeTop(Screen& s, bool all) {
        for (size_t p = s.popups.size(); p-- > 0;)
            if (!s.popups[p].leaving) return closePopups(s, all ? 0 : p);
    }
    // A press beside the popups closes them, down to one it is on or a modal one. true: there was something to close or to hold it
    bool pressOutside(Screen& s, f32 x, f32 y) {
        bool any = false;
        for (const Popup* p = topPopup(s); p; p = topPopup(s)) {
            any = true;
            if (s.doc.nodes[p->src].modal || (p->node >= 0 && s.nodes[static_cast<size_t>(p->node)].rect.contains(x, y))) break;
            closeTop(s, false);
        }
        return any;
    }

    void findPopups(Screen& s) {
        for (size_t p = 0; p < s.popups.size(); ++p) {
            Popup& o = s.popups[p];
            const i32 owner = o.owner ? indexOf(s, o.owner) : -1;
            o.node = owner >= 0 ? indexOf(s, o.src, o.owner.listIndex) : -1; // inside the same row, or one for all of them
            if (o.node < 0) o.node = indexOf(s, o.src, -1);
            const bool lost = (o.owner && owner < 0) || o.node < 0; // its row is gone
            if (lost || (o.leaving && gone(s, s.nodes[static_cast<size_t>(o.node)], s.doc.nodes[o.src]))) {
                s.popups.erase(s.popups.begin() + static_cast<std::ptrdiff_t>(p));
                --p;
                continue;
            }
            const RNode& root = s.nodes[static_cast<size_t>(o.node)];
            const i32 row = root.listIndex;
            for (size_t i = static_cast<size_t>(o.node); i < s.nodes[static_cast<size_t>(o.node)].end; ++i) {
                RNode& n = s.nodes[i];
                if (owner >= 0 && n.listIndex == row) n.item = s.nodes[static_cast<size_t>(owner)].item;
                if (!o.fresh) continue;
                n.mix[static_cast<int>(State::Show)] = 1.0f;
                n.mix[static_cast<int>(State::Hide)] = 0.0f;
                n.playing.clear();
            }
        }
    }

    void placePopups(Screen& s) {
        if (s.popups.empty()) return;
        const f32 left = s.safe[3], top = s.safe[0], right = s.rootW - s.safe[1], bottom = s.rootH - s.safe[2];
        for (Popup& o : s.popups) {
            if (o.node < 0) continue;
            const i32 owner = o.owner ? indexOf(s, o.owner) : -1;
            RNode& t = s.nodes[static_cast<size_t>(o.node)];
            const Node& d = s.doc.nodes[t.src];
            const Rect a = owner >= 0 ? s.nodes[static_cast<size_t>(owner)].rect : Rect{s.rootW * 0.5f, s.rootH * 0.5f, 0.0f, 0.0f};
            t.visible = true;
            for (size_t i = static_cast<size_t>(o.node) + 1; i < t.end; ++i) s.nodes[i].visible = wants(s, s.nodes[i], s.doc.nodes[s.nodes[i].src]);
            f32 w = 0, h = 0;
            childSize(s, o.node, right - left, w, h);
            const PopupSide side = owner >= 0 || o.side == PopupSide::Pointer ? o.side : PopupSide::Center;
            if (d.wMode == SizeMode::Fill && (side == PopupSide::Below || side == PopupSide::Above)) w = std::max(w, a.w); // a drop-down list as wide as its box
            constexpr f32 kGap = 4.0f;
            f32 x = a.x, y = a.y;
            const f32 below = a.y + a.h + kGap, above = a.y - kGap - h, after = a.x + a.w + kGap, before = a.x - kGap - w;
            switch (side) {
            case PopupSide::Below: y = below + h > bottom && above >= top ? above : below; break;
            case PopupSide::Above: y = above < top && below + h <= bottom ? below : above; break;
            case PopupSide::Right: x = after + w > right && before >= left ? before : after; break;
            case PopupSide::Left: x = before < left && after + w <= right ? after : before; break;
            case PopupSide::Pointer: x = o.x + w > right ? o.x - w : o.x, y = o.y + h > bottom ? o.y - h : o.y; break;
            case PopupSide::Center: x = (s.rootW - w) * 0.5f, y = (s.rootH - h) * 0.5f; break;
            }
            place(s, o.node, {std::max(left, std::min(x, right - w)), std::max(top, std::min(y, bottom - h)), w, h});
        }
        placeThumbs(s); // the ones in the popups
        for (Popup& o : s.popups) {
            if (o.node < 0) continue;
            const u32 end = s.nodes[static_cast<size_t>(o.node)].end;
            for (size_t i = static_cast<size_t>(o.node) + 1; i < end; ++i)
                if (!s.nodes[static_cast<size_t>(s.nodes[i].parent)].visible) s.nodes[i].visible = false;
            if (o.fresh && o.focuses) { // on what is chosen in it, else on its first widget
                i32 first = -1;
                for (i32 i = o.node; i < static_cast<i32>(end); ++i) {
                    if (!focusable(s, i)) continue;
                    if (first < 0) first = i;
                    if (s.nodes[static_cast<size_t>(i)].checked) {
                        first = i;
                        break;
                    }
                }
                if (first >= 0) s.focus = first, scrollIntoView(s, first);
            }
            o.fresh = false;
        }
    }

    // ---- On-screen keyboard

    std::string keyLetters(const Node& d) const {
        if (!keyShift || d.keyText == "space" || d.keyText == "backspace" || d.keyText == "enter" || d.keyText == "left" || d.keyText == "right" || d.keyText == "shift" || d.keyText == "close")
            return d.keyText;
        if (!d.keyShifted.empty()) return d.keyShifted;
        std::string out = d.keyText;
        for (char& c : out)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        return out;
    }
    void pressKey(const Node& d) {
        const std::string& word = d.keyText;
        if (word == "shift") return keyShift = !keyShift, void();
        Screen* typing = nullptr;
        for (Screen& s : screens)
            if (s.editing >= 0) typing = &s;
        if (!typing) return;
        if (word == "close") return typing->editing = -1, void();
        FrameInput in;
        in.typing = true;
        std::string typed;
        TextKey key;
        if (word == "enter") in.enter = true;
        else if (word == "backspace" || word == "left" || word == "right") {
            key.kind = word == "backspace" ? TextKey::Kind::Backspace : word == "left" ? TextKey::Kind::Left : TextKey::Kind::Right;
            in.textKeys = &key, in.textKeyCount = 1;
        } else {
            typed = word == "space" ? " " : keyLetters(d);
            in.text = &typed;
            keyShift = false;
        }
        editText(*typing, in);
    }
    bool keysShown() const {
        for (const Screen& s : screens)
            for (const RNode& n : s.nodes)
                if (n.visible && s.doc.nodes[n.src].widget == WidgetKind::Key) return true;
        return false;
    }

    void layout(Screen& s, f32 rootW, f32 rootH) {
        if (s.nodes.empty()) return;
        findPopups(s);
        findTip(s);
        if (s.mirrored)
            for (RNode& n : s.nodes) n.flipped = s.doc.nodes[n.src].mirror != Node::MirrorMode::Off && (n.parent < 0 || s.nodes[static_cast<size_t>(n.parent)].flipped);
        // Resolve text bindings first (only changed text is re-broken)
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            RNode& n = s.nodes[i];
            const Node& d = s.doc.nodes[n.src];
            if (apart(s, static_cast<i32>(i))) { // not shown: it has no row to take its fields from
                i = n.end - 1;
                continue;
            }
            if (d.kind == NodeKind::Text) {
                resolveText(s, static_cast<i32>(i), textBuf);
                if (textBuf != n.text) {
                    if (n.text.empty() || textBuf.compare(0, n.text.size(), n.text) != 0) n.typeTime = 0.0f; // what is added to a text goes on from there
                    n.typeDone = false;
                    n.text.assign(textBuf);
                }
            }
            n.disabled = !d.disabledField.empty() && flag(s, n, d.disabledField);
            n.draggable = !d.dragGroup.empty() && (d.dragField.empty() || flag(s, n, d.dragField));
            n.checked = false;
            if (d.widget == WidgetKind::Toggle) {
                Value v;
                if (resolve(s, n, d.field, v)) n.checked = truthy(v);
                else missingField(s, d.field);
            } else if (d.widget == WidgetKind::Radio) {
                Value v;
                if (!d.pickRow) n.checked = whenHolds(s, n, d.pick);
                else if (resolve(s, n, d.field, v)) n.checked = numberOf(v) == static_cast<f64>(n.listIndex);
                else missingField(s, d.field);
            } else if (d.widget == WidgetKind::Key) {
                n.checked = keyShift && d.keyText == "shift";
            }
            if (!d.opens.empty())
                for (const Popup& p : s.popups) n.checked |= !p.leaving && p.owner == keyOf(s, static_cast<i32>(i));
        }
        RNode& root = s.nodes[0];
        root.visible = !s.doc.nodes[0].hidden;
        place(s, 0, {0.0f, 0.0f, rootW, rootH});
        placeThumbs(s);
        // If the parent is hidden, descendants are hidden too
        for (size_t i = 1; i < s.nodes.size(); ++i)
            if (!s.nodes[static_cast<size_t>(s.nodes[i].parent)].visible) s.nodes[i].visible = false;
        placePopups(s);
        placeTip(s);
    }

    // The tooltip frame to show this frame, bound to the list row of the node it is for
    void findTip(Screen& s) {
        const i32 was = s.tip;
        s.tip = s.tipOwner = -1;
        if (!tipShown || tipOwner.screen != s.id) return;
        const i32 owner = indexOf(s, tipOwner);
        if (owner < 0) return;
        const std::string& name = s.doc.nodes[tipOwner.src].tooltip;
        for (size_t i = 1; i < s.nodes.size() && s.tip < 0; ++i)
            if (s.isTip[s.nodes[i].src] && s.doc.nodes[s.nodes[i].src].name == name) s.tip = static_cast<i32>(i);
        if (s.tip < 0) return;
        s.tipOwner = owner;
        const RNode& o = s.nodes[static_cast<size_t>(owner)];
        for (size_t i = static_cast<size_t>(s.tip); i < s.nodes[static_cast<size_t>(s.tip)].end; ++i) {
            RNode& n = s.nodes[i];
            if (n.listIndex == s.nodes[static_cast<size_t>(s.tip)].listIndex) n.item = o.item; // rows of a list in it have their own
            if (was == s.tip) continue;
            n.mix[static_cast<int>(State::Show)] = 1.0f; // appears from its "on show" look
            n.mix[static_cast<int>(State::Hide)] = 0.0f;
            n.playing.clear();
        }
    }

    // By the pointer, or under a focused node, where the screen has room
    void placeTip(Screen& s) {
        if (s.tip < 0) return;
        const RNode& o = s.nodes[static_cast<size_t>(s.tipOwner)];
        RNode& t = s.nodes[static_cast<size_t>(s.tip)];
        if (!o.visible) return;
        const f32 left = s.safe[3], top = s.safe[0], right = s.rootW - s.safe[1], bottom = s.rootH - s.safe[2];
        f32 w = 0, h = 0;
        t.visible = true;
        for (size_t i = static_cast<size_t>(s.tip) + 1; i < t.end; ++i) s.nodes[i].visible = wants(s, s.nodes[i], s.doc.nodes[s.nodes[i].src]); // hidden with it until now
        childSize(s, s.tip, right - left, w, h);
        f32 x, y;
        if (tipByFocus) {
            x = o.rect.x;
            y = o.rect.y + o.rect.h + 8.0f;
            if (y + h > bottom) y = o.rect.y - 8.0f - h;
        } else {
            const f32 px = boardX(s, pointerX), py = boardY(s, pointerY);
            x = px + 16.0f, y = py + 24.0f;
            if (x + w > right) x = px - 8.0f - w;
            if (y + h > bottom) y = py - 8.0f - h;
        }
        place(s, s.tip, {std::max(left, std::min(x, right - w)), std::max(top, std::min(y, bottom - h)), w, h});
        for (size_t i = static_cast<size_t>(s.tip) + 1; i < t.end; ++i)
            if (!s.nodes[static_cast<size_t>(s.nodes[i].parent)].visible) s.nodes[i].visible = false;
    }

    // ---------------------------------------------------------------- Drawing

    void emitText(Screen& s, RNode& n, const Node& d, const Look& v, f32 opacity, const f32 clip[4], bool caret) {
        Shaped& sh = n.shaped;
        const f32 k = s.scale;
        if (n.placeholder) opacity *= 0.45f;
        const bool edited = s.editing >= 0 && &n == &s.nodes[static_cast<size_t>(s.editing)];
        const f32 scrollX = edited && sh.plain ? edit.scrollX : 0.0f, scrollY = edited && sh.plain ? edit.scrollY : 0.0f;
        f32 y = textTop(n, d) - scrollY;
        f32 boxClip[4];
        if (sh.plain && (sh.width > n.rect.w || sh.height > n.rect.h)) { // a text input longer than its box scrolls in it
            const bool wide = sh.width > n.rect.w, tall = sh.height > n.rect.h && d.multiline;
            boxClip[0] = wide ? std::max(clip[0], s.originX + n.rect.x * k) : clip[0], boxClip[1] = tall ? std::max(clip[1], s.originY + n.rect.y * k) : clip[1];
            boxClip[2] = wide ? std::min(clip[2], s.originX + (n.rect.x + n.rect.w) * k) : clip[2];
            boxClip[3] = tall ? std::min(clip[3], s.originY + (n.rect.y + n.rect.h) * k) : clip[3];
            clip = boxClip;
        }
        // A box behind or under the glyphs from..to of an edited text
        const auto range = [&](u32 from, u32 to, u32 color, bool under) {
            f32 top = textTop(n, d) - scrollY;
            for (const ShapedLine& line : sh.lines) {
                if (from < line.end && to > line.begin) {
                    f32 x0 = lineLeft(n, d, line.width) - lineLead(sh, line) - scrollX, x1 = x0;
                    const auto put = [&] {
                    Quad q;
                    q.rect[0] = s.originX + x0 * k, q.rect[2] = (x1 - x0) * k;
                    q.rect[1] = s.originY + (under ? top + line.height * 0.92f : top) * k, q.rect[3] = under ? std::max(1.0f, line.height * 0.05f * k) : line.height * k;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    q.color0 = color;
                    q.flags = kQuadShape;
                    quads.push_back(q);
                    };
                    for (u32 k = line.begin; k < line.end; ++k) { // in right-to-left text what is selected can lie in several places
                        const u32 i = glyphInOrder(sh, k);
                        const f32 advance = sh.glyphs[i].cp == '\n' ? sh.runs[sh.glyphs[i].run].size * 0.3f : sh.glyphs[i].advance;
                        if (i >= from && i < to) x1 += advance;
                        else {
                            if (x1 > x0) put();
                            x0 = x1 += advance;
                        }
                    }
                    if (x1 > x0) put();
                }
                top += line.height;
            }
        };
        if (edited && sh.plain) {
            if (edit.selectTo > edit.selectFrom) range(edit.selectFrom, edit.selectTo, withAlpha(theme.color({0, "selection"}, rgba(70, 130, 255, 120)), opacity), false);
            if (edit.composeTo > edit.composeFrom) range(edit.composeFrom, edit.composeTo, withAlpha(v.textColor, opacity), true);
        }
        const f32 sdfUnits = atlas.sdfUnitsPerPixel();
        // Outline: width (logical units, capped by the atlas padding) and colour (none: each glyph's own colour)
        f32 outline = d.outline;
        if (!d.outlineField.empty()) {
            Value ov;
            if (resolve(s, n, d.outlineField, ov)) outline = static_cast<f32>(std::max(0.0, numberOf(ov)));
            else missingField(s, d.outlineField);
        }
        bool outlineColored = d.hasOutlineColor;
        u32 outlineColor = d.hasOutlineColor ? theme.color(d.outlineColor, d.outlineColor.rgba) : 0u;
        if (!d.outlineColorField.empty()) {
            Value cv;
            if (resolve(s, n, d.outlineColorField, cv) && cv.size == 4) {
                std::memcpy(&outlineColor, cv.data, 4);
                outlineColored = true;
            }
        }
        // squeezeField: every line narrowed sideways by a fixed ratio
        f32 narrow = 1.0f;
        if (!d.squeezeField.empty()) {
            Value nv;
            if (resolve(s, n, d.squeezeField, nv)) narrow = static_cast<f32>(std::clamp(numberOf(nv), 0.0, 1.0));
            else missingField(s, d.squeezeField);
        }
        // skew: glyphs slanted about the baseline. Each quad is sheared about its own centre (flags bits 16-31) and moved
        // by the shear of its centre's height above the baseline, so the whole line leans as one
        f32 skewDeg = v.lean; // "skew" with its states and animation
        if (!d.skewField.empty()) {
            Value kv;
            if (resolve(s, n, d.skewField, kv)) skewDeg = static_cast<f32>(std::clamp(numberOf(kv), -60.0, 60.0));
            else missingField(s, d.skewField);
        }
        const f32 shear = std::tan(skewDeg * 3.14159265f / 180.0f);
        const u32 shearBits = skewDeg != 0.0f ? quadShearBits(shear) : 0u;
        const bool column = isColumn(n, d);
        const Rect box = textBox(n, d);
        const f32 left = s.originX + box.x * k, topPx = s.originY + box.y * k; // pixels
        const bool types = d.typeSpeed > 0.0f && !n.typeDone && !sh.plain;
        if (types) typeTimes(n, d);
        // "textFill": where a point of the text lies in the gradient. A letter takes its two ends from it, exact for two colors
        const bool filled = d.textFill.kind != PaintKind::None && !n.placeholder;
        f32 area[4] = {}; // x y w h, pixels
        if (filled) {
            textStops.clear();
            const Paint& p = d.textFill;
            if (p.stops.empty()) textStops.push_back({0.0f, theme.color(p.c0, p.c0.rgba)}), textStops.push_back({1.0f, theme.color(p.c1, p.c1.rgba)});
            for (const PaintStop& stop : p.stops) textStops.push_back({stop.at, theme.color(stop.color, stop.color.rgba)});
            area[0] = s.originX + lineLeft(n, d, sh.width) * k, area[1] = s.originY + y * k, area[2] = std::max(sh.width * k, 1.0f), area[3] = std::max(sh.height * k, 1.0f);
        }
        const auto paintLetter = [&](Quad& q) {
            const Paint& p = d.textFill;
            const f32 u0 = (q.rect[0] - area[0]) / area[2], v0 = (q.rect[1] - area[1]) / area[3], uw = q.rect[2] / area[2], vh = q.rect[3] / area[3];
            if (p.kind == PaintKind::Linear) {
                const f32 bx = p.p[2] - p.p[0], by = p.p[3] - p.p[1], length = std::max(bx * bx + by * by, 1e-6f);
                const f32 across = uw * bx / length, down = vh * by / length, start = ((u0 - p.p[0]) * bx + (v0 - p.p[1]) * by) / length;
                const f32 low = std::clamp(start + std::min(across, 0.0f) + std::min(down, 0.0f), 0.0f, 1.0f), high = std::clamp(start + std::max(across, 0.0f) + std::max(down, 0.0f), 0.0f, 1.0f);
                q.color0 = withAlpha(stopColor(textStops, low), opacity);
                if (high - low < 1e-4f) return;
                const f32 gx = across / (high - low), gy = down / (high - low), from = (start - low) / (high - low), size = std::max(gx * gx + gy * gy, 1e-9f);
                q.color1 = withAlpha(stopColor(textStops, high), opacity);
                q.gradient[0] = -from * gx / size, q.gradient[1] = -from * gy / size;
                q.gradient[2] = q.gradient[0] + gx / size, q.gradient[3] = q.gradient[1] + gy / size;
                q.flags |= kQuadLinear;
                return;
            }
            const f32 mx = u0 + uw * 0.5f, my = v0 + vh * 0.5f;
            f32 at = 0.0f;
            if (p.kind == PaintKind::Radial) at = std::hypot((mx - p.p[0]) / std::max(p.p[2], 1e-4f), (my - p.p[1]) / std::max(p.p[3], 1e-4f));
            else if (p.kind == PaintKind::Conic) {
                at = (std::atan2((mx - p.p[0]) * area[2], -(my - p.p[1]) * area[3]) - p.p[2] * kDegToRad) / (360.0f * kDegToRad);
                at -= std::floor(at);
            }
            q.color0 = withAlpha(p.kind == PaintKind::Solid ? theme.color(p.c0, p.c0.rgba) : stopColor(textStops, std::min(at, 1.0f)), opacity);
        };
        const auto turnAbout = [](Quad& q, f32 px, f32 py, f32 radians) {
            const f32 co = std::cos(radians), si = std::sin(radians), dx = q.rect[0] + q.rect[2] * 0.5f - px, dy = q.rect[1] + q.rect[3] * 0.5f - py;
            q.rect[0] = px + dx * co - dy * si - q.rect[2] * 0.5f, q.rect[1] = py + dx * si + dy * co - q.rect[3] * 0.5f;
            q.rotation += radians;
        };
        for (const ShapedLine& line : sh.lines) {
            // squeeze: a line still wider than the box fills it; every x is taken toward the line's start by sx
            const f32 narrowed = line.width * narrow;
            const f32 sx = sh.plain ? 1.0f : d.squeeze && narrowed > box.w && line.width > 0.0f ? box.w / line.width : narrow;
            const f32 lineX = lineLeft(n, d, line.width * sx) - (sh.plain ? scrollX : 0.0f);
            f32 x = lineX - lineLead(sh, line);
            auto sq = [&](f32 v) { return lineX + (v - lineX) * sx; };
            const f32 baseline = y + (line.height - (line.ascent + line.descent)) * 0.5f + line.ascent;
            const f32 baselinePx = s.originY + baseline * k;
            const f32 bent = column ? 0.0f : d.curve * kDegToRad, middle = s.originX + (lineX + line.width * sx * 0.5f) * k; // "curve"
            const f32 arc = bent != 0.0f ? line.width * sx * k / bent : 0.0f;                                                   // its radius, pixels
            auto slant = [&](Quad& q) { // lean q about the baseline (no-op without skew)
                if (!shearBits) return;
                q.rect[0] -= shear * (q.rect[1] + q.rect[3] * 0.5f - baselinePx);
                q.flags |= shearBits;
            };
            // Everything a letter goes through after it has its place in the line. center: the middle of its cell; form: how it stands in a column
            const auto finish = [&](Quad& q, f32 center, f32 cellMiddle, ColumnForm form, const LetterLook* effect, u32 index, f32 size) {
                slant(q);
                if (effect) {
                    const f32 t = static_cast<f32>(std::fmod(time, 3600.0)) * effect->speed, phase = static_cast<f32>(index) * 0.55f, amount = effect->amount;
                    const f32 grip = baselinePx - size * 0.35f * k;
                    if (effect->kind == LetterEffect::Wave) q.rect[1] += std::sin(t * 6.0f - phase) * amount * k;
                    else if (effect->kind == LetterEffect::Bounce) q.rect[1] -= std::fabs(std::sin(t * 4.0f - phase)) * amount * k;
                    else if (effect->kind == LetterEffect::Shake) { // another place 24 times a second
                        const u32 beat = static_cast<u32>(static_cast<i32>(t * 24.0f)), key[2] = {beat, index};
                        const u64 random = hashBytes(key, sizeof(key));
                        q.rect[0] += (static_cast<f32>(random & 0xFFFF) / 32767.5f - 1.0f) * amount * k, q.rect[1] += (static_cast<f32>((random >> 16) & 0xFFFF) / 32767.5f - 1.0f) * amount * k;
                    } else if (effect->kind == LetterEffect::Swing) turnAbout(q, center, grip, std::sin(t * 5.0f - phase) * amount * kDegToRad);
                    else if (effect->kind == LetterEffect::Pulse) {
                        const f32 by = 1.0f + std::sin(t * 6.0f - phase) * amount;
                        q.rect[0] = center + (q.rect[0] - center) * by, q.rect[1] = grip + (q.rect[1] - grip) * by;
                        q.rect[2] *= by, q.rect[3] *= by, q.sdfScale *= by;
                    }
                }
                if (arc != 0.0f) {
                    const f32 angle = (center - middle) / arc;
                    turnAbout(q, center, baselinePx, angle);
                    q.rect[0] += middle + arc * std::sin(angle) - center, q.rect[1] += arc * (1.0f - std::cos(angle));
                }
                if (!column) return;
                const f32 right = left + n.rect.w * k; // the box on its side, put upright
                const f32 qx = q.rect[0] + q.rect[2] * 0.5f, qy = q.rect[1] + q.rect[3] * 0.5f;
                if (form == ColumnForm::Sideways) {
                    q.rect[0] = right - (qy - topPx) - q.rect[2] * 0.5f, q.rect[1] = topPx + (qx - left) - q.rect[3] * 0.5f;
                    q.rotation += 90.0f * kDegToRad;
                    return;
                }
                const f32 off = (form == ColumnForm::Corner ? 0.55f : form == ColumnForm::Small ? 0.1f : 0.0f) * size * k;
                q.rect[0] = right - (cellMiddle - topPx) + (qx - center) + off - q.rect[2] * 0.5f;
                q.rect[1] = topPx + (center - left) + (qy - cellMiddle) - off - q.rect[3] * 0.5f;
            };
            // One glyph with its pen at x (logical units); size: of its letters
            const auto draw = [&](ShapedGlyph& g, f32 penX, f32 base, f32 size, u32 color, bool ownColor, const LetterLook* effect, u32 index, f32 alpha) {
                if (!atlas.use(g.glyph)) g.glyph = atlas.glyph(g.font, g.cp); // not drawn for long: its region was given away
                const bool colored = g.glyph.color;
                if (!colored && !(g.glyph.u1 > g.glyph.u0)) return;
                Quad q;
                q.rect[0] = s.originX + sq(penX + g.shift + g.glyph.x0 * size) * k;
                q.rect[1] = s.originY + (base + g.glyph.y0 * size) * k;
                q.rect[2] = (g.glyph.x1 - g.glyph.x0) * size * sx * k;
                q.rect[3] = (g.glyph.y1 - g.glyph.y0) * size * k;
                std::memcpy(q.clip, clip, sizeof(q.clip));
                if (colored) {
                    const ImageInfo img = atlas.colorGlyph(g.font, g.cp, size * k);
                    if (!img.valid) return;
                    q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
                    q.color0 = withAlpha(0xFFFFFFFFu, opacity * alpha);
                    q.flags = kQuadImage;
                } else {
                    q.uv[0] = g.glyph.u0, q.uv[1] = g.glyph.v0, q.uv[2] = g.glyph.u1, q.uv[3] = g.glyph.v1;
                    q.color0 = color;
                    q.flags = kQuadGlyph;
                    q.sdfScale = sdfUnits * size * k / kBakePixels;
                    if (effect && effect->kind == LetterEffect::Rainbow) {
                        const f32 hue = static_cast<f32>(std::fmod(time * static_cast<f64>(effect->speed) * 0.3, 1.0)) - static_cast<f32>(index) * effect->amount;
                        q.color0 = hsvToRgba((hue - std::floor(hue)) * 360.0f, 0.75f, 1.0f, static_cast<f32>(color >> 24) / 255.0f);
                    } else if (filled && !ownColor) paintLetter(q);
                    if (alpha < 1.0f) q.color0 = withAlpha(q.color0, alpha), q.color1 = withAlpha(q.color1, alpha);
                    if (outline > 0.0f) { // screen px outside the edge, within the glyph's padded box
                        q.strokeWidth = std::min(outline, size * kMaxOutlineEm) * k;
                        q.strokeColor = outlineColored ? withAlpha(outlineColor, opacity * alpha) : q.color0;
                    }
                }
                const FontMetrics& fm = atlas.metrics(g.font);
                finish(q, s.originX + sq(penX + g.advance * 0.5f) * k, s.originY + (base + (fm.descent - fm.ascent) * size * 0.5f) * k, column ? columnForm(g.cp) : ColumnForm::Upright, effect, index, size);
                quads.push_back(q);
            };
            f32 rubyX = x;
            for (u32 place = line.begin; place < line.end; ++place) {
                const u32 i = glyphInOrder(sh, place);
                ShapedGlyph& g = sh.glyphs[i];
                const TextRun& run = sh.runs[g.run];
                const auto endReading = [&] { // the reading over the letters that end here
                    if (!g.ruby || (place + 1 < line.end && sh.glyphs[glyphInOrder(sh, place + 1)].ruby == g.ruby)) return;
                    const Ruby& ruby = sh.rubies[g.ruby - 1u];
                    const f32 size = run.size * kRubySize, base = baseline - atlas.metrics(g.font).ascent * run.size * 0.92f;
                    f32 at = (rubyX + x) * 0.5f - ruby.width * 0.5f;
                    const bool shows = !types || (ruby.begin < typeAt.size() && n.typeTime >= typeAt[ruby.begin]);
                    for (u32 r = ruby.smallBegin; shows && r < ruby.smallEnd; ++r) {
                        const u32 color = run.span >= 0 ? theme.color(d.spans[static_cast<size_t>(run.span)].color, v.textColor) : v.textColor;
                        draw(sh.small[r], at, base, size, withAlpha(color, opacity), run.span >= 0, nullptr, i, 1.0f);
                        at += sh.small[r].advance;
                    }
                };
                if (g.ruby && (place == line.begin || sh.glyphs[glyphInOrder(sh, place - 1)].ruby != g.ruby)) rubyX = x;
                f32 alpha = 1.0f;
                if (types) {
                    const f32 since = n.typeTime - typeAt[i];
                    if (since < 0.0f) {
                        x += g.advance;
                        endReading();
                        continue;
                    }
                    if (d.typeFade > 0.0f) alpha = std::min(since / d.typeFade, 1.0f);
                }
                const LetterLook* effect = run.effect >= 0 ? &d.spans[static_cast<size_t>(run.effect)].effect : &d.effect;
                if (effect->kind == LetterEffect::None || calm) effect = nullptr;
                const FontMetrics& fm = atlas.metrics(g.font);
                const f32 cell = s.originX + sq(x + g.advance * 0.5f) * k, cellMiddle = s.originY + (baseline + (fm.descent - fm.ascent) * run.size * 0.5f) * k;
                const bool overIt = g.link && ((g.link == overLink && s.hover >= 0 && &n == &s.nodes[static_cast<size_t>(s.hover)]) ||
                                               (g.link == std::max<u16>(keyLink, 1) && focusVisible && s.focus >= 0 && &n == &s.nodes[static_cast<size_t>(s.focus)]));
                bool ownColor = run.span >= 0;
                u32 color = v.textColor;
                if (ownColor) color = theme.color(d.spans[static_cast<size_t>(run.span)].color, color);
                else if (g.link) color = theme.color({0, "link"}, rgba(90, 170, 255, 255)), ownColor = true;
                color = withAlpha(color, opacity);
                const auto strip = [&](f32 top, f32 height, u32 paint) { // across the glyph's cell
                    Quad q;
                    q.rect[0] = s.originX + sq(x) * k, q.rect[1] = s.originY + top * k, q.rect[2] = g.advance * sx * k, q.rect[3] = height * k;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    q.color0 = paint;
                    q.flags = kQuadShape;
                    finish(q, cell, cellMiddle, ColumnForm::Sideways, nullptr, i, run.size);
                    quads.push_back(q);
                };
                if (run.back >= 0 && g.cp != '\n') {
                    const ColorValue& back = d.spans[static_cast<size_t>(run.back)].background;
                    strip(y, line.height, withAlpha(theme.color(back, back.rgba), opacity * alpha));
                }
                if (g.image >= 0) { // inline picture: one em tall, centred on the em box around the baseline, untinted
                    const std::string& path = sh.images[static_cast<size_t>(g.image)];
                    const ImageInfo img = atlas.picture(path, (g.advance - run.letterSpacing) * k, run.size * k);
                    if (!img.valid) bindingError(s, "image assets/" + path + " not found (inline <img:>)");
                    else if (g.advance > 0.0f) {
                        const f32 h = run.size, w = g.advance - run.letterSpacing - g.shift * 2.0f;
                        const f32 top = baseline + (fm.descent - fm.ascent) * run.size * 0.5f - h * 0.5f;
                        Quad q;
                        q.rect[0] = s.originX + sq(x + g.shift) * k;
                        q.rect[1] = s.originY + top * k;
                        q.rect[2] = w * sx * k;
                        q.rect[3] = h * k;
                        std::memcpy(q.clip, clip, sizeof(q.clip));
                        q.uv[0] = img.u0;
                        q.uv[1] = img.v0;
                        q.uv[2] = img.u1;
                        q.uv[3] = img.v1;
                        q.color0 = withAlpha(0xFFFFFFFFu, opacity * alpha);
                        q.color1 = 0;
                        q.flags = kQuadImage;
                        finish(q, cell, cellMiddle, ColumnForm::Upright, effect, i, run.size);
                        quads.push_back(q);
                    }
                    x += g.advance;
                    endReading();
                    continue;
                }
                if (g.cap && g.cap != kCapInside) { // the keycap behind the glyphs that follow
                    f32 width = 0.0f;
                    for (u32 c = i; c < line.end && c < i + g.cap; ++c) width += sh.glyphs[c].advance;
                    const f32 margin = run.size * kCapMargin, top = baseline + (fm.descent - fm.ascent) * run.size * 0.5f - run.size * 0.5f;
                    Quad q;
                    q.rect[0] = s.originX + sq(x + margin) * k;
                    q.rect[1] = s.originY + top * k;
                    q.rect[2] = std::max(0.0f, width - run.letterSpacing - margin * 2.0f) * sx * k;
                    q.rect[3] = run.size * k;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    for (f32& radius : q.radii) radius = run.size * 0.2f * k;
                    q.color0 = withAlpha(color, 0.14f * alpha);
                    q.strokeColor = withAlpha(color, alpha);
                    q.strokeWidth = std::max(1.0f, run.size * 0.055f * k);
                    q.flags = kQuadShape;
                    finish(q, q.rect[0] + q.rect[2] * 0.5f, cellMiddle, ColumnForm::Sideways, nullptr, i, run.size);
                    quads.push_back(q);
                }
                f32 penX = x;
                if (g.mark && i > line.begin) { // over the middle of the letter it stands on
                    u32 letter = i - 1;
                    while (letter > line.begin && sh.glyphs[letter].mark) --letter;
                    const f32 width = sh.glyphs[letter].advance, from = runsLeft(sh, i) ? x : x - width;
                    penX = from + (width - (g.glyph.x0 + g.glyph.x1) * run.size) * 0.5f;
                }
                draw(g, penX, baseline - run.raise, run.size, color, ownColor, effect, i, alpha);
                if ((run.underline || run.strike || overIt) && g.cp != '\n' && !g.cap) {
                    const f32 thick = std::max(1.0f / k, run.size * 0.06f);
                    if (run.underline || overIt) strip(baseline + run.size * 0.12f, thick, withAlpha(color, alpha));
                    if (run.strike) strip(baseline - fm.ascent * run.size * 0.32f, thick, withAlpha(color, alpha));
                }
                x += g.advance;
                endReading();
            }
            y += line.height;
        }
        if (caret && !n.placeholder) { // typing in a text input: a blinking vertical bar
            f32 caretX = 0, caretY = 0, caretH = 0;
            caretPoint(n, d, edit.caretGlyph, caretX, caretY, caretH);
            caretX -= scrollX, caretY -= scrollY;
            Quad q;
            q.rect[0] = s.originX + caretX * k;
            q.rect[1] = s.originY + (caretY + caretH * 0.1f) * k;
            q.rect[2] = std::max(1.0f, 2.0f * k);
            q.rect[3] = caretH * 0.8f * k;
            std::memcpy(q.clip, clip, sizeof(q.clip));
            q.color0 = withAlpha(v.textColor, opacity);
            q.flags = kQuadShape;
            quads.push_back(q);
        }
    }

    // ---- Pictures the runtime draws itself: gradients of many colors, shapes, their strokes and shadows. Kept in the image atlas

    // The picture of a thing (its key says all that is in it but the size) for a place of w x h pixels
    template <class Draw>
    ImageInfo baked(u64 thing, f32 w, f32 h, const Draw& draw) {
        if (!(w > 0.0f) || !(h > 0.0f)) return {};
        const f32 less = std::min(1.0f, bakeMost / std::max(w, h));
        u32 pw = std::max(1u, static_cast<u32>(std::ceil(w * less - 0.01f))), ph = std::max(1u, static_cast<u32>(std::ceil(h * less - 0.01f)));
        atlas.settle(thing, pw, ph);
        const u64 key = sizeKey(thing, pw, ph);
        ImageInfo out;
        if (atlas.made(key, out)) return out;
        baking = true;
        bakePixels.clear();
        draw(pw, ph, bakePixels);
        return atlas.add(key, pw, ph, bakePixels);
    }
    static void whitened(const std::vector<f32>& cover, std::vector<u8>& rgba) { // white, so a quad's color paints it
        rgba.resize(cover.size() * 4);
        for (size_t i = 0; i < cover.size(); ++i) {
            rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
            rgba[i * 4 + 3] = static_cast<u8>(std::clamp(cover[i], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }

    ImageInfo paintPicture(const Paint& p, f32 w, f32 h) {
        // Smooth, so a small picture is enough and boxes of like sizes share one
        const auto side = [](f32 v) {
            f32 out = 16.0f;
            while (out < v && out < 256.0f) out *= 2.0f;
            return out;
        };
        f32 pw = side(w), ph = side(h);
        if (p.kind == PaintKind::Linear && p.p[0] == p.p[2]) pw = 1.0f, ph = 256.0f; // straight down or across: one line of it
        else if (p.kind == PaintKind::Linear && p.p[1] == p.p[3]) pw = 256.0f, ph = 1.0f;
        const u64 thing = paintKey(p, 1);
        return baked(sizeKey(thing, static_cast<u32>(pw), static_cast<u32>(ph)), pw, ph, [&](u32 bw, u32 bh, std::vector<u8>& out) { drawPaint(vectorPaint(p), bw, bh, out); });
    }

    // A shape in a box of w x h units with margin around it, as pixels of a bw x bh picture
    static void shapeMatrix(f32 w, f32 h, f32 margin, u32 bw, u32 bh, f32 m[6]) {
        const f32 sx = static_cast<f32>(bw) / (w + margin * 2.0f), sy = static_cast<f32>(bh) / (h + margin * 2.0f);
        m[0] = sx, m[1] = 0.0f, m[2] = 0.0f, m[3] = sy, m[4] = margin * sx, m[5] = margin * sy;
    }
    static u64 shapeKey(const Shape& shape, const f32 radii[4], u64 seed) {
        seed = hashBytes(shape.p, sizeof(shape.p), hashBytes(&shape.kind, sizeof(shape.kind), hashBytes(radii, sizeof(f32) * 4, seed)));
        const f32 size[2] = {shape.w, shape.h};
        seed = hashBytes(size, sizeof(size), seed);
        for (const VectorPath::Sub& sub : shape.path.subs) seed = hashBytes(sub.points.data(), sub.points.size() * sizeof(f32), hashBytes(&sub.closed, 1, seed));
        return seed;
    }

    template <class Base>
    void pictureQuad(const Rect& at, const ImageInfo& img, u32 color, const Base& base) {
        if (!img.valid || (color >> 24) == 0) return;
        Quad q;
        base(q);
        q.rect[0] = at.x, q.rect[1] = at.y, q.rect[2] = at.w, q.rect[3] = at.h;
        q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
        q.color0 = color;
        q.flags = kQuadImage;
        quads.push_back(q);
    }

    template <class Base>
    void shapeFill(const Node& d, PaintKind kind, u32 c0, u32 c1, const f32 gradient[4], const Paint* paint, const Rect& r, f32 opacity, const Base& base) {
        if (kind == PaintKind::None) return;
        const bool own = paint || kind == PaintKind::Radial; // colors in the picture; else it is white and the quad colors it
        static constexpr f32 kSharp[4] = {};
        u64 thing = shapeKey(d.shape, kSharp, 2);
        Paint radial;
        if (own && !paint) {
            radial.kind = kind, radial.c0.rgba = c0, radial.c1.rgba = c1;
            std::memcpy(radial.p, gradient, sizeof(radial.p));
            paint = &radial;
        }
        if (own) thing = paintKey(*paint, thing);
        const ImageInfo img = baked(thing, r.w, r.h, [&](u32 bw, u32 bh, std::vector<u8>& out) {
            const f32 w = r.w, h = r.h;
            VectorPath path;
            d.shape.outline(w, h, kSharp, path);
            f32 m[6];
            shapeMatrix(w, h, 0.0f, bw, bh, m);
            coverage(path, false, m, bw, bh, bakeCover);
            if (!own) return whitened(bakeCover, out);
            drawPaint(vectorPaint(*paint), bw, bh, out);
            for (size_t i = 0; i < bakeCover.size(); ++i) out[i * 4 + 3] = static_cast<u8>(static_cast<f32>(out[i * 4 + 3]) * bakeCover[i] + 0.5f);
        });
        const size_t before = quads.size();
        pictureQuad(r, img, own ? withAlpha(0xFFFFFFFFu, opacity) : (kind == PaintKind::Linear && !(c0 >> 24)) ? (withAlpha(c0, opacity) | 1u << 24) : withAlpha(c0, opacity), base);
        if (quads.size() > before && !own && kind == PaintKind::Linear) { // an image quad's tint can run from one color to another
            Quad& q = quads.back();
            q.flags |= kQuadLinear;
            std::memcpy(q.gradient, gradient, sizeof(q.gradient));
            q.strokeColor = withAlpha(c1, opacity);
        }
    }

    static VectorStroke strokeOf(const Node& d, const Look& v, f32 width) {
        VectorStroke out;
        out.width = width;
        out.cap = d.shape.cap, out.join = d.shape.join;
        if (v.dash[1] > 0.0f) out.dash = {std::max(v.dash[0], d.shape.cap == LineCap::Butt ? 0.1f : 0.01f), v.dash[1]};
        return out;
    }

    // rect: logical units, r: the same in pixels (the stroke keeps its width when the shape is stretched)
    template <class Base>
    void shapeStroke(const Node& d, const Look& v, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base) {
        const f32 sides[8] = {v.strokeWidth, v.dash[0], v.dash[1], static_cast<f32>(v.side), static_cast<f32>(d.shape.cap), static_cast<f32>(d.shape.join), rect.w, rect.h};
        static constexpr f32 kSharp[4] = {};
        const f32 margin = v.strokeWidth * (v.side == StrokeSide::Inside ? 0.0f : 1.0f) * (d.shape.join == LineJoin::Miter ? 2.0f : 1.0f) + (d.shape.kind == Shape::Kind::Path ? v.strokeWidth : 0.0f) + 1.0f;
        const Rect at{r.x - margin * k, r.y - margin * k, r.w + margin * 2.0f * k, r.h + margin * 2.0f * k};
        const ImageInfo img = baked(hashBytes(sides, sizeof(sides), shapeKey(d.shape, kSharp, 3)), at.w, at.h, [&](u32 bw, u32 bh, std::vector<u8>& out) {
            VectorPath path;
            d.shape.outline(rect.w, rect.h, kSharp, path);
            f32 m[6];
            shapeMatrix(rect.w, rect.h, margin, bw, bh, m);
            const bool open = std::any_of(path.subs.begin(), path.subs.end(), [](const VectorPath::Sub& sub) { return !sub.closed; }); // a line has no inside
            const bool centered = v.side == StrokeSide::Center || open;
            strokeCoverage(path, strokeOf(d, v, centered ? v.strokeWidth : v.strokeWidth * 2.0f), m, bw, bh, bakeCover);
            if (!centered) {
                coverage(path, false, m, bw, bh, bakeOther);
                for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] *= v.side == StrokeSide::Inside ? bakeOther[i] : 1.0f - bakeOther[i];
            }
            whitened(bakeCover, out);
        });
        pictureQuad(at, img, withAlpha(v.strokeColor, opacity), base);
    }

    template <class Base>
    void shapeShadow(const Node& d, const Look& v, const Shadow& sh, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base) {
        const f32 margin = sh.blur * 0.5f + std::max(sh.spread, 0.0f) + 1.0f;
        const Rect at{r.x + (sh.dx - margin) * k, r.y + (sh.dy - margin) * k, r.w + margin * 2.0f * k, r.h + margin * 2.0f * k};
        const f32 parts[5] = {sh.blur, sh.spread, rect.w, rect.h, v.fill == PaintKind::None && !v.over ? v.strokeWidth : 0.0f}; // only a line: it throws the shadow
        static constexpr f32 kSharp[4] = {};
        const f32 less = std::min(1.0f, 12.0f / std::max(sh.blur * k, 1.0f)); // what is blurred needs few pixels
        const ImageInfo img = baked(hashBytes(parts, sizeof(parts), shapeKey(d.shape, kSharp, 4)), at.w * less, at.h * less, [&](u32 bw, u32 bh, std::vector<u8>& out) {
            VectorPath path;
            d.shape.outline(rect.w, rect.h, kSharp, path);
            f32 m[6];
            shapeMatrix(rect.w, rect.h, margin, bw, bh, m);
            if (parts[4] > 0.0f) strokeCoverage(path, strokeOf(d, v, parts[4] + std::max(sh.spread, 0.0f) * 2.0f), m, bw, bh, bakeCover);
            else {
                coverage(path, false, m, bw, bh, bakeCover);
                if (sh.spread != 0.0f) {
                    VectorStroke grown;
                    grown.width = std::fabs(sh.spread) * 2.0f, grown.join = LineJoin::Round;
                    strokeCoverage(path, grown, m, bw, bh, bakeOther);
                    for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] = sh.spread > 0.0f ? std::max(bakeCover[i], bakeOther[i]) : bakeCover[i] * (1.0f - bakeOther[i]);
                }
            }
            blurCoverage(bakeCover, bw, bh, sh.blur * 0.5f * m[0]);
            whitened(bakeCover, out);
        });
        pictureQuad(at, img, withAlpha(sh.color.rgba, opacity), base);
    }

    // Inside the edge of a box or shape: dark where the shape, moved and made smaller, doesn't reach
    template <class Base>
    void innerShadow(const Node& d, const Look& v, const Shadow& sh, const Rect& rect, const Rect& r, f32 k, f32 opacity, const Base& base) {
        const u32 color = withAlpha(sh.color.rgba, opacity);
        if (!(color >> 24) || rect.w <= 0.0f || rect.h <= 0.0f) return;
        const bool box = d.shape.kind == Shape::Kind::Box;
        // Of a large box only the corners and a slice of each side are drawn, the rest is stretched
        const f32 edge = std::ceil(std::max({v.radii[0], v.radii[1], v.radii[2], v.radii[3]}) + sh.blur * 0.5f + std::fabs(sh.dx) + std::fabs(sh.dy) + std::max(sh.spread, 0.0f)) + 2.0f;
        const bool sliced = box && rect.w > edge * 2.0f + 4.0f && rect.h > edge * 2.0f + 4.0f;
        const f32 w = sliced ? edge * 2.0f + 4.0f : rect.w, h = sliced ? edge * 2.0f + 4.0f : rect.h;
        const f32 parts[6] = {sh.dx, sh.dy, sh.blur, sh.spread, w, h};
        const ImageInfo img = baked(hashBytes(parts, sizeof(parts), shapeKey(d.shape, v.radii, 5)), w * k, h * k, [&](u32 bw, u32 bh, std::vector<u8>& out) {
            VectorPath path;
            d.shape.outline(w, h, v.radii, path);
            f32 m[6];
            shapeMatrix(w, h, 0.0f, bw, bh, m);
            f32 moved[6];
            std::memcpy(moved, m, sizeof(m));
            moved[4] += sh.dx * m[0], moved[5] += sh.dy * m[3];
            // A margin the blur can reach into: beyond the picture there is only shadow, which is what an empty value means here
            coverage(path, false, moved, bw, bh, bakeCover);
            if (sh.spread > 0.0f) {
                VectorStroke grown;
                grown.width = sh.spread * 2.0f, grown.join = LineJoin::Round;
                strokeCoverage(path, grown, moved, bw, bh, bakeOther);
                for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] *= 1.0f - bakeOther[i];
            }
            blurCoverage(bakeCover, bw, bh, sh.blur * 0.5f * m[0]);
            coverage(path, false, m, bw, bh, bakeOther);
            for (size_t i = 0; i < bakeCover.size(); ++i) bakeCover[i] = bakeOther[i] * (1.0f - bakeCover[i]);
            whitened(bakeCover, out);
        });
        if (!sliced || !img.valid) return pictureQuad(r, img, color, base);
        const f32 e = edge * k, share = edge / w;
        const f32 xs[4] = {r.x, r.x + e, r.x + r.w - e, r.x + r.w}, ys[4] = {r.y, r.y + e, r.y + r.h - e, r.y + r.h};
        const f32 us[4] = {img.u0, img.u0 + (img.u1 - img.u0) * share, img.u1 - (img.u1 - img.u0) * share, img.u1};
        const f32 vs[4] = {img.v0, img.v0 + (img.v1 - img.v0) * share, img.v1 - (img.v1 - img.v0) * share, img.v1};
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) {
                if (x == 1 && y == 1) continue; // the shadow doesn't reach the middle
                ImageInfo part = img;
                part.u0 = us[x], part.u1 = us[x + 1], part.v0 = vs[y], part.v1 = vs[y + 1];
                pictureQuad({xs[x], ys[y], xs[x + 1] - xs[x], ys[y + 1] - ys[y]}, part, color, base);
            }
    }

    // A dashed stroke of a box: a quad per dash, several on the way round a corner. The dashes are made to come out even
    template <class Base>
    void dashedBox(const Node& d, const Look& v, const Rect& r, f32 k, f32 rotation, f32 opacity, const Base& base) {
        const f32 width = v.strokeWidth * k, off = (v.side == StrokeSide::Inside ? -0.5f : v.side == StrokeSide::Center ? 0.0f : 0.5f) * width;
        const Rect b{r.x - off, r.y - off, r.w + off * 2.0f, r.h + off * 2.0f};
        if (b.w <= 0.0f || b.h <= 0.0f || width <= 0.0f) return;
        const u32 color = withAlpha(v.strokeColor, opacity);
        f32 radii[4];
        for (int i = 0; i < 4; ++i) radii[i] = v.radii[i] > 0.0f ? std::clamp(v.radii[i] * k + off, 0.0f, std::min(b.w, b.h) * 0.5f) : 0.0f;
        constexpr f32 kQuarter = 1.57079632679f;
        // Clockwise from the end of the top left corner: a side, then the corner after it
        const f32 lengths[4] = {b.w - radii[0] - radii[1], b.h - radii[1] - radii[2], b.w - radii[2] - radii[3], b.h - radii[3] - radii[0]};
        const f32 startX[4] = {b.x + radii[0], b.x + b.w, b.x + b.w - radii[2], b.x}, startY[4] = {b.y, b.y + radii[1], b.y + b.h, b.y + b.h - radii[3]};
        const f32 wayX[4] = {1, 0, -1, 0}, wayY[4] = {0, 1, 0, -1};
        const f32 centerX[4] = {b.x + b.w - radii[1], b.x + b.w - radii[2], b.x + radii[3], b.x + radii[0]}, centerY[4] = {b.y + radii[1], b.y + b.h - radii[2], b.y + b.h - radii[3], b.y + radii[0]};
        f32 total = 0.0f;
        for (int i = 0; i < 4; ++i) total += std::max(lengths[i], 0.0f) + radii[(i + 1) % 4] * kQuarter;
        const bool round = d.shape.cap == LineCap::Round;
        f32 on = std::max(v.dash[0] * k, round ? 0.0f : 0.5f), gap = std::max(v.dash[1] * k, 0.5f);
        const f32 count = std::clamp(std::round(total / (on + gap)), 1.0f, 512.0f), fit = total / (count * (on + gap));
        on *= fit, gap *= fit;
        const f32 co = std::cos(rotation), si = std::sin(rotation), midX = r.x + r.w * 0.5f, midY = r.y + r.h * 0.5f;
        const auto put = [&](f32 x, f32 y, f32 length, f32 angle, bool rounded) { // around its middle
            Quad q;
            base(q);
            const f32 dx = x - midX, dy = y - midY, cx = midX + dx * co - dy * si, cy = midY + dx * si + dy * co;
            q.rect[0] = cx - length * 0.5f, q.rect[1] = cy - width * 0.5f, q.rect[2] = length, q.rect[3] = width;
            q.rotation = rotation + angle;
            if (rounded)
                for (f32& radius : q.radii) radius = width * 0.5f;
            q.color0 = color;
            q.flags = kQuadShape;
            quads.push_back(q);
        };
        f32 moved = static_cast<f32>(std::fmod(time * static_cast<f64>(calm ? 0.0f : v.dashSpeed * k), static_cast<f64>(on + gap)));
        if (moved < 0.0f) moved += on + gap;
        for (f32 i = -1.0f; i < count; i += 1.0f) {
            const f32 from = std::max(i * (on + gap) + moved, 0.0f), to = std::min(i * (on + gap) + moved + on, total);
            if (to < from || (to == from && on > 0.0f)) continue;
            f32 at = 0.0f;
            for (int e = 0; e < 4; ++e) {
                const f32 side = std::max(lengths[e], 0.0f), corner = radii[(e + 1) % 4], arc = corner * kQuarter;
                const f32 a = std::max(from, at) - at, c1 = std::min(to, at + side) - at;
                if (c1 > a || (on <= 0.0f && a >= 0.0f && a < side && c1 >= a)) {
                    const f32 middle = (a + c1) * 0.5f;
                    put(startX[e] + wayX[e] * middle, startY[e] + wayY[e] * middle, c1 - a + (round ? width : 0.0f), static_cast<f32>(e) * kQuarter, round);
                }
                at += side;
                const f32 b0 = std::max(from, at) - at, b1 = std::min(to, at + arc) - at;
                if (corner > 0.0f && (b1 > b0 || (on <= 0.0f && b0 >= 0.0f && b0 < arc && b1 >= b0))) {
                    const int pieces = std::max(1, static_cast<int>(std::ceil((b1 - b0) / corner / 0.2f)));
                    for (int p = 0; p < pieces; ++p) {
                        const f32 step = (b1 - b0) / static_cast<f32>(pieces), middle = b0 + step * (static_cast<f32>(p) + 0.5f);
                        const f32 angle = static_cast<f32>(e) * kQuarter + middle / corner; // of the way it goes
                        put(centerX[e] + std::sin(angle) * corner, centerY[e] - std::cos(angle) * corner, step + (round ? width : 0.0f), angle, round);
                    }
                }
                at += arc;
            }
        }
    }

    // Adds a mask inside another one (0: none) and gives its number for the quads' flags
    u32 addMask(Quad mask, u32 inside, i32 index) {
        if (masks.size() >= kMaxMasks) {
            if (!std::exchange(masksFull, true)) warn("UI: more than " + std::to_string(kMaxMasks) + " masks in one frame, the rest is drawn whole");
            return inside;
        }
        mask.flags = kQuadMask | mask.flags | (inside << kQuadMaskShift);
        mask.clip[0] = mask.clip[1] = mask.clip[2] = mask.clip[3] = 0.0f; // draws nothing itself
        masks.push_back(mask);
        maskBoxes.push_back(static_cast<u32>(index));
        return static_cast<u32>(masks.size());
    }

    // mask: the one around the node (0: none)
    void emitNode(Screen& s, i32 index, f32 opacity, const f32 clip[4], u32 mask = 0) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        Look v = lookOf(d.visual);
        v.sweep = d.sweep;
        const i32 si = s.stateIndex[n.src];
        if (si >= 0)
            for (int st = 1; st < static_cast<int>(State::Count); ++st) {
                if (ghost && st == static_cast<int>(State::Dragged)) continue; // that look is for the place it came from
                const Visual& sv = s.stateVisuals[static_cast<size_t>(si)][static_cast<size_t>(st)];
                if (n.propMix.empty()) {
                    lerpLook(v, sv, easeProgress(n.mix[st], d.transition, d.transitionDelay, d.transitionEase));
                } else {
                    for (u32 p = 0; p < kTransitionProps; ++p) {
                        const TransitionRule r = ruleOf(d, p);
                        lerpLook(v, sv, easeProgress(n.propMix[p * static_cast<u32>(State::Count) + static_cast<u32>(st)], r.time, r.delay, r.ease), 1u << p);
                    }
                }
            }
        const bool shownAnim = s.previewAnimNode == static_cast<i32>(n.src);
        if (shownAnim || !n.playing.empty())
            if (const Animation* anim = findAnimation(s.doc.animations, theme.animations, shownAnim ? s.previewAnim : n.playing))
{
                const Look still = v;
                applyAnimation(v, *anim, shownAnim ? s.previewAnimTime : n.animTime, theme);
                if (calm && !d.keepMotion && !shownAnim) { // colors and fading stay
                    v.moveX = still.moveX, v.moveY = still.moveY, v.scale = still.scale, v.turn = still.turn;
                    v.spin = still.spin, v.lean = still.lean;
                    std::copy(std::begin(still.zoom), std::end(still.zoom), std::begin(v.zoom));
                    std::copy(std::begin(still.tilt), std::end(still.tilt), std::begin(v.tilt));
                }
            }
        if (n.motion.age < 1.0f) {
            const f32 left = 1.0f - easeCurve(d.moveEase, n.motion.age);
            v.moveX += n.motion.shiftX * left, v.moveY += n.motion.shiftY * left;
        }
        v.moveX += v.shift[0], v.moveY += v.shift[1];
        if (n.flipped) {
            v.moveX = -v.moveX;
            std::swap(v.radii[0], v.radii[1]), std::swap(v.radii[2], v.radii[3]);
        }
        const f32 pivotX = n.flipped ? 1.0f - d.pivot[0] : d.pivot[0];
        const bool evenZoom = v.zoom[0] == v.zoom[1];
        if (evenZoom) v.scale *= v.zoom[0];
        n.turnBy = 0.0f;
        if (!d.turnField.empty()) {
            Value tv;
            if (resolve(s, n, d.turnField, tv)) n.turnBy = static_cast<f32>(numberOf(tv));
            else missingField(s, d.turnField);
        }
        // An animation's x, y and scale: the node and what is in it are drawn on a moved and scaled board
        const f32 keepScale = s.scale, keepX = s.originX, keepY = s.originY;
        if (v.moveX != 0.0f || v.moveY != 0.0f || v.scale != 1.0f) {
            if (v.scale <= 0.001f) return;
            const f32 cx = n.rect.x + n.rect.w * pivotX, cy = n.rect.y + n.rect.h * d.pivot[1];
            s.originX += (cx + v.moveX) * keepScale - cx * keepScale * v.scale;
            s.originY += (cy + v.moveY) * keepScale - cy * keepScale * v.scale;
            s.scale *= v.scale;
        }
        if (!d.colorField.empty()) { // color binding (Color or u32 rgba)
            Value cv;
            if (resolve(s, n, d.colorField, cv) && cv.size == 4) {
                u32 c = 0;
                std::memcpy(&c, cv.data, 4);
                if (d.kind == NodeKind::Text) {
                    v.textColor = c;
                } else if (d.kind == NodeKind::Image) {
                    v.tint = c;
                } else {
                    v.solid(c);
                }
            }
        }
        if (!d.hsv[0].empty()) {
            f32 parts[3] = {};
            for (int i = 0; i < 3; ++i) {
                Value hv;
                char* end = nullptr;
                parts[i] = std::strtof(d.hsv[i].c_str(), &end); // a number, else a field
                if (*end == '\0') continue;
                if (resolve(s, n, d.hsv[i], hv)) parts[i] = static_cast<f32>(numberOf(hv));
                else missingField(s, d.hsv[i]);
            }
            const u32 c = hsvToRgba(parts[0], parts[1], parts[2]);
            if (d.kind == NodeKind::Text) v.textColor = c;
            else if (d.kind == NodeKind::Image) v.tint = c;
            else v.solid(c);
        }
        if (!d.opacityField.empty()) { // opacity binding (fades the subtree)
            Value ov;
            if (resolve(s, n, d.opacityField, ov)) v.opacity *= static_cast<f32>(std::clamp(d.opacityRange.apply(numberOf(ov)), 0.0, 1.0));
        }
        if (!d.brightnessField.empty()) { // brightness binding (images)
            Value bv;
            if (resolve(s, n, d.brightnessField, bv)) v.brightness += static_cast<f32>(numberOf(bv));
        }
        opacity *= v.opacity;
        const f32 k = s.scale;
        const Rect r{s.originX + n.rect.x * k, s.originY + n.rect.y * k, n.rect.w * k, n.rect.h * k};
        const f32 rotation = (d.rotation + v.turn) * kDegToRad;
        // Turned, slanted, tilted or stretched with everything in it: drawn straight first, then every quad and mask of it goes through the
        // map. What it is cut to is cut by masks until then, as a clip box can't turn
        f32 map[4];
        const f32 keepFacing = facing;
        const f32* outerClip = clip;
        const size_t mapQuads = quads.size(), mapMasks = masks.size();
        const bool maps = linearOf(v.spin + n.turnBy, d.kind == NodeKind::Text ? 0.0f : v.lean, v.tilt[0], v.tilt[1], evenZoom ? 1.0f : v.zoom[0], evenZoom ? 1.0f : v.zoom[1], map);
        if (maps) {
            static constexpr f32 kNoClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
            clip = kNoClip;
            ++mapped;
            if (map[0] * map[3] - map[1] * map[2] < 0.0f) facing = -facing;
        }
        const auto leave = [&] {
            if (maps) {
                const f32 px = r.x + r.w * pivotX, py = r.y + r.h * d.pivot[1];
                for (size_t i = mapQuads; i < quads.size(); ++i) {
                    bend(quads[i], map, px, py);
                    if (quads[i].rect[2] > 0.0f) std::memcpy(quads[i].clip, outerClip, sizeof(quads[i].clip));
                }
                for (size_t i = mapMasks; i < masks.size(); ++i) bend(masks[i], map, px, py);
                --mapped;
            }
            facing = keepFacing;
            s.scale = keepScale, s.originX = keepX, s.originY = keepY;
        };
        if (d.backHidden && facing < 0.0f) return leave();
        if (!d.sweepField.empty()) {
            Value sv;
            if (resolve(s, n, d.sweepField, sv)) v.sweep = static_cast<f32>(d.sweepRange.apply(numberOf(sv)));
            else missingField(s, d.sweepField);
        }
        const auto boxMask = [&](u32 kind) {
            Quad q;
            q.rect[0] = r.x, q.rect[1] = r.y, q.rect[2] = r.w, q.rect[3] = r.h;
            q.rotation = rotation;
            q.flags = kind;
            return q;
        };
        if (!d.mask.empty()) { // a picture's alpha: the node and everything in it
            const ImageInfo img = atlas.picture(d.mask, r.w, r.h);
            if (!img.valid) bindingError(s, "image assets/" + d.mask + " not found (mask)");
            else {
                Quad q = boxMask(kMaskPicture);
                q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
                mask = addMask(q, mask, index);
            }
        }
        const size_t firstQuad = quads.size();
        auto base = [&](Quad& q) {
            std::memcpy(q.clip, clip, sizeof(q.clip));
            q.rotation = rotation;
        };
        const bool flipX = d.flipX != (n.flipped && d.mirror == Node::MirrorMode::Picture);
        const bool shaped = d.kind == NodeKind::Frame && d.shape.kind != Shape::Kind::Box;
        if (v.blur > 0.0f) {
            Quad q;
            base(q);
            q.rect[0] = r.x, q.rect[1] = r.y, q.rect[2] = r.w, q.rect[3] = r.h;
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
            q.color1 = withAlpha(0xFFFFFFFFu, opacity);
            q.softness = v.blur * k;
            q.flags = kQuadBackdrop;
            quads.push_back(q);
        }
        if (d.kind != NodeKind::Text) {
            for (const Shadow& sh : *v.shadows) {
                if (shaped) {
                    shapeShadow(d, v, sh, n.rect, r, k, opacity, base);
                    continue;
                }
                Quad q;
                base(q);
                q.rect[0] = r.x + (sh.dx - sh.spread) * k;
                q.rect[1] = r.y + (sh.dy - sh.spread) * k;
                q.rect[2] = r.w + sh.spread * 2.0f * k;
                q.rect[3] = r.h + sh.spread * 2.0f * k;
                for (int i = 0; i < 4; ++i) q.radii[i] = std::max(0.0f, v.radii[i] + sh.spread) * k;
                q.color0 = withAlpha(sh.color.rgba, opacity);
                q.flags = kQuadShadow;
                q.softness = sh.blur * 0.5f * k;
                quads.push_back(q);
            }
        }
        if (shaped) {
            shapeFill(d, v.fill, v.fill0, v.fill1, v.gradient, v.paint, r, opacity, base);
            if (v.over) shapeFill(d, v.over->kind, v.over->c0.rgba, v.over->c1.rgba, v.over->p, v.over->stops.empty() ? nullptr : v.over, r, opacity * v.overMix, base);
            for (const Shadow& sh : *v.inner) innerShadow(d, v, sh, n.rect, r, k, opacity, base);
            if (v.strokeWidth > 0.0f) shapeStroke(d, v, n.rect, r, k, opacity, base);
        } else if (d.kind == NodeKind::Frame && (v.fill != PaintKind::None || v.strokeWidth > 0.0f || v.over || !v.inner->empty())) {
            // One quad where it can: a stroke inside the edge comes with the fill
            const bool dashed = v.dash[0] + v.dash[1] > 0.0f && v.dash[1] > 0.0f;
            const bool apartStroke = v.strokeWidth > 0.0f && (dashed || v.side != StrokeSide::Inside || v.paint || v.over || !v.inner->empty());
            const auto box = [&](PaintKind kind, u32 c0, u32 c1, const f32 gradient[4], const Paint* paint, f32 alpha, bool stroked) {
                Quad q;
                base(q);
                q.rect[0] = r.x, q.rect[1] = r.y, q.rect[2] = r.w, q.rect[3] = r.h;
                for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
                if (paint) {
                    const ImageInfo img = paintPicture(*paint, r.w, r.h);
                    if (!img.valid) return;
                    q.uv[0] = img.u0, q.uv[1] = img.v0, q.uv[2] = img.u1, q.uv[3] = img.v1;
                    q.color0 = withAlpha(0xFFFFFFFFu, alpha);
                    q.flags = kQuadImage;
                } else {
                    q.color0 = kind == PaintKind::None ? 0u : withAlpha(c0, alpha);
                    q.color1 = withAlpha(c1, alpha);
                    std::memcpy(q.gradient, gradient, sizeof(q.gradient));
                    q.flags = kQuadShape | (kind == PaintKind::Linear ? kQuadLinear : kind == PaintKind::Radial ? kQuadRadial : 0u);
                    if (stroked) {
                        q.strokeWidth = v.strokeWidth * k;
                        q.strokeColor = withAlpha(v.strokeColor, opacity);
                    }
                }
                quads.push_back(q);
            };
            if (v.fill != PaintKind::None || !apartStroke) box(v.fill, v.fill0, v.fill1, v.gradient, v.paint, opacity, v.strokeWidth > 0.0f && !apartStroke);
            if (v.over) box(v.over->kind, v.over->c0.rgba, v.over->c1.rgba, v.over->p, v.over->stops.empty() ? nullptr : v.over, opacity * v.overMix, false);
            for (const Shadow& sh : *v.inner) innerShadow(d, v, sh, n.rect, r, k, opacity, base);
            if (apartStroke && dashed) dashedBox(d, v, r, k, rotation, opacity, base);
            else if (apartStroke) {
                const f32 grow = (v.side == StrokeSide::Inside ? 0.0f : v.side == StrokeSide::Center ? 0.5f : 1.0f) * v.strokeWidth * k;
                Quad q;
                base(q);
                q.rect[0] = r.x - grow, q.rect[1] = r.y - grow, q.rect[2] = r.w + grow * 2.0f, q.rect[3] = r.h + grow * 2.0f;
                for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] > 0.0f ? v.radii[i] * k + grow : 0.0f;
                q.strokeWidth = v.strokeWidth * k;
                q.strokeColor = withAlpha(v.strokeColor, opacity);
                q.flags = kQuadShape;
                quads.push_back(q);
            }
        }
        const std::string* imagePath = d.kind == NodeKind::Image ? imagePathOf(s, n, d) : nullptr;
        u32 ownMask = mask;
        if (imagePath) {
            ImageInfo img = atlas.picture(*imagePath, 0.0f, 0.0f); // an .svg: only its size, the picture follows once it is known how large it is drawn
            if (!img.valid) bindingError(s, "image assets/" + *imagePath + " not found");
            Rect to = r; // where the picture goes: "fit" leaves room beside it or cuts it
            f32 cutX = 0.0f, cutY = 0.0f; // of the picture, on each side
            const bool sliced = d.slice[0] > 0 || d.slice[1] > 0 || d.slice[2] > 0 || d.slice[3] > 0;
            f32 tileW = 0.0f, tileH = 0.0f;
            if (img.valid) {
                const f32 iw = static_cast<f32>(img.width), ih = static_cast<f32>(img.height);
                if (d.tile) {
                    tileW = std::max((d.tileSize[0] > 0.0f ? d.tileSize[0] : iw) * k, 1.0f), tileH = std::max((d.tileSize[1] > 0.0f ? d.tileSize[1] : ih) * k, 1.0f);
                    img = atlas.picture(*imagePath, tileW, tileH);
                } else if (sliced) img = atlas.picture(*imagePath, iw * k, ih * k);
                else {
                    f32 fullW = r.w, fullH = r.h;
                    if (d.fit != ImageFit::Fill && iw > 0.0f && ih > 0.0f) {
                        const f32 across = r.w / iw, down = r.h / ih, times = d.fit == ImageFit::Contain ? std::min(across, down) : std::max(across, down);
                        fullW = iw * times, fullH = ih * times;
                        if (d.fit == ImageFit::Contain) to = {r.x + (r.w - fullW) * 0.5f, r.y + (r.h - fullH) * 0.5f, fullW, fullH};
                        else if (fullW > 0.0f && fullH > 0.0f) cutX = (1.0f - r.w / fullW) * 0.5f, cutY = (1.0f - r.h / fullH) * 0.5f;
                    }
                    img = atlas.picture(*imagePath, fullW, fullH);
                    const f32 du = (img.u1 - img.u0) * cutX, dv = (img.v1 - img.v0) * cutY;
                    img.u0 += du, img.u1 -= du, img.v0 += dv, img.v1 -= dv;
                }
            }
            if (img.valid) {
                const u32 tint = withAlpha(v.tint, opacity);
                // Brightness: the shader mixes the picture toward color1 by its alpha (white for +, black for -)
                const f32 bright = std::clamp(v.brightness, -1.0f, 1.0f);
                const u8 mixAmount = static_cast<u8>(std::lround(std::fabs(bright) * 255.0f));
                const u32 brightness = bright >= 0.0f ? rgba(255, 255, 255, mixAmount) : rgba(0, 0, 0, mixAmount);
                auto piece = [&](f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1) {
                    if (x1 <= x0 || y1 <= y0) return;
                    Quad q;
                    base(q);
                    q.rect[0] = x0;
                    q.rect[1] = y0;
                    q.rect[2] = x1 - x0;
                    q.rect[3] = y1 - y0;
                    q.uv[0] = u0;
                    q.uv[1] = v0;
                    q.uv[2] = u1;
                    q.uv[3] = v1;
                    q.color0 = tint;
                    q.color1 = brightness;
                    q.flags = kQuadImage;
                    if (!sliced && !d.tile)
                        for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
                    quads.push_back(q);
                };
                std::vector<GradientStop> gradient;
                if (!d.gradientField.empty()) {
                    Value gv;
                    if (resolve(s, n, d.gradientField, gv) && gv.kind == ValueKind::String)
                        gradient = parseGradient(*static_cast<const std::string*>(gv.data));
                    else
                        missingField(s, d.gradientField);
                }
                if (d.tile) {
                    const auto start = [&](f32 speed, f32 size) { // of the first one, at or before the box's edge
                        const f32 moved = static_cast<f32>(std::fmod(time * static_cast<f64>(calm ? 0.0f : speed * k), static_cast<f64>(size)));
                        return moved > 0.0f ? moved - size : moved;
                    };
                    if (v.radii[0] > 0.0f || v.radii[1] > 0.0f || v.radii[2] > 0.0f || v.radii[3] > 0.0f) {
                        Quad q = boxMask(0);
                        for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
                        ownMask = addMask(q, ownMask, index);
                    }
                    constexpr size_t kMostTiles = 4096;
                    const size_t before = quads.size();
                    for (f32 y = start(d.tileSpeed[1], tileH); y < r.h && quads.size() < before + kMostTiles; y += tileH)
                        for (f32 x = start(d.tileSpeed[0], tileW); x < r.w && quads.size() < before + kMostTiles; x += tileW) {
                            const f32 x0 = std::max(x, 0.0f), y0 = std::max(y, 0.0f), x1 = std::min(x + tileW, r.w), y1 = std::min(y + tileH, r.h);
                            const f32 ua = flipX ? img.u1 : img.u0, ub = flipX ? img.u0 : img.u1, va = d.flipY ? img.v1 : img.v0, vb = d.flipY ? img.v0 : img.v1;
                            piece(r.x + x0, r.y + y0, r.x + x1, r.y + y1, ua + (ub - ua) * (x0 - x) / tileW, va + (vb - va) * (y0 - y) / tileH, ua + (ub - ua) * (x1 - x) / tileW,
                                  va + (vb - va) * (y1 - y) / tileH);
                        }
                } else if (!gradient.empty() && !sliced) {
                    // One piece per stop interval inside the picture, each a linear tint from its left colour to its right one
                    // (the shader multiplies the texel by color0 → strokeColor for an image quad with kQuadLinear)
                    std::vector<f32> cuts{0.0f};
                    for (const GradientStop& g : gradient)
                        if (g.pos > cuts.back() && g.pos < 1.0f) cuts.push_back(g.pos);
                    cuts.push_back(1.0f);
                    const f32 ua = flipX ? img.u1 : img.u0, ub = flipX ? img.u0 : img.u1;
                    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
                        const size_t before = quads.size();
                        piece(to.x + to.w * cuts[i], to.y, to.x + to.w * cuts[i + 1], to.y + to.h, ua + (ub - ua) * cuts[i], d.flipY ? img.v1 : img.v0,
                              ua + (ub - ua) * cuts[i + 1], d.flipY ? img.v0 : img.v1);
                        if (quads.size() == before) continue;
                        Quad& q = quads.back();
                        q.flags |= kQuadLinear;
                        q.gradient[0] = 0.0f, q.gradient[1] = 0.5f, q.gradient[2] = 1.0f, q.gradient[3] = 0.5f;
                        q.color0 = mulColor(tint, gradientAt(gradient, cuts[i]));
                        q.strokeColor = mulColor(tint, gradientAt(gradient, cuts[i + 1]));
                        for (f32& radius : q.radii) radius = 0.0f;
                    }
                } else if (!sliced) {
                    piece(to.x, to.y, to.x + to.w, to.y + to.h, flipX ? img.u1 : img.u0, d.flipY ? img.v1 : img.v0, flipX ? img.u0 : img.u1,
                          d.flipY ? img.v0 : img.v1);
                } else { // 9-slice: margins are source pixels = logical units
                    const f32 du = (img.u1 - img.u0) / static_cast<f32>(img.width), dv = (img.v1 - img.v0) / static_cast<f32>(img.height);
                    const f32 xs[4] = {r.x, r.x + d.slice[0] * k, r.x + r.w - d.slice[2] * k, r.x + r.w};
                    const f32 ys[4] = {r.y, r.y + d.slice[1] * k, r.y + r.h - d.slice[3] * k, r.y + r.h};
                    const f32 us[4] = {img.u0, img.u0 + d.slice[0] * du, img.u1 - d.slice[2] * du, img.u1};
                    const f32 vs[4] = {img.v0, img.v0 + d.slice[1] * dv, img.v1 - d.slice[3] * dv, img.v1};
                    for (int yi = 0; yi < 3; ++yi)
                        for (int xi = 0; xi < 3; ++xi) piece(xs[xi], ys[yi], xs[xi + 1], ys[yi + 1], us[xi], vs[yi], us[xi + 1], vs[yi + 1]);
                }
            }
        }
        if (mapped && d.kind == NodeKind::Text && n.shaped.plain && (n.shaped.width > n.rect.w || (d.multiline && n.shaped.height > n.rect.h))) { // a clip box can't turn: a mask does
            Quad q = boxMask(0);
            q.rotation = 0.0f;
            ownMask = addMask(q, ownMask, index);
        }
        if (d.kind == NodeKind::Text) emitText(s, n, d, v, opacity, clip, index == s.editing && std::fmod(std::max(0.0, time - edit.touched), 1.0) < 0.6);
        if (d.kind == NodeKind::Text && !v.shadows->empty()) { // behind all of its letters, softer and moved
            letters.clear();
            for (const Shadow& sh : *v.shadows)
                for (size_t i = firstQuad; i < quads.size(); ++i) {
                    if ((quads[i].flags & kQuadKinds) != kQuadGlyph) continue;
                    Quad q = quads[i];
                    q.rect[0] += sh.dx * k, q.rect[1] += sh.dy * k;
                    q.color0 = withAlpha(sh.color.rgba, opacity * static_cast<f32>(q.color0 >> 24) / 255.0f);
                    q.flags &= ~(3u << 4); // one color
                    const f32 soft = std::max(1.0f, std::min(sh.blur * k, q.sdfScale)); // the letters' pictures know how far the edge is only near it
                    const f32 wide = (q.strokeWidth + sh.spread * k) / soft;
                    q.sdfScale /= soft;
                    q.strokeWidth = std::max(wide, 0.0f), q.strokeColor = q.color0;
                    letters.push_back(q);
                }
            quads.insert(quads.begin() + static_cast<std::ptrdiff_t>(firstQuad), letters.begin(), letters.end());
        }
        // Its own quads through the mask around it, and through a sweep that leaves part of a turn
        if (const f32 share = std::clamp(v.sweep, 0.0f, 1.0f); share <= 0.0f) quads.resize(firstQuad);
        else if (ownMask || share < 1.0f) {
            u32 own = ownMask;
            if (share < 1.0f && quads.size() > firstQuad) {
                Quad q = boxMask(kMaskSweep);
                if (v.side != StrokeSide::Inside) { // nor the stroke outside the edge
                    const f32 edge = v.strokeWidth * 2.0f * k;
                    q.rect[0] -= edge, q.rect[1] -= edge, q.rect[2] += edge * 2.0f, q.rect[3] += edge * 2.0f;
                }
                for (const Shadow& sh : *v.shadows) { // the box must not cut what reaches over the node
                    const f32 grow = std::max(0.0f, sh.spread + sh.blur + std::max(std::fabs(sh.dx), std::fabs(sh.dy))) * k + r.x - q.rect[0];
                    if (grow <= 0.0f) continue;
                    q.rect[0] = r.x - grow, q.rect[1] = r.y - grow, q.rect[2] = r.w + grow * 2.0f, q.rect[3] = r.h + grow * 2.0f;
                }
                q.gradient[0] = d.sweepFrom * kDegToRad;
                q.gradient[1] = share * 360.0f * kDegToRad * (d.sweepBack ? -1.0f : 1.0f);
                own = addMask(q, ownMask, index);
            }
            for (size_t i = firstQuad; i < quads.size(); ++i) quads[i].flags |= own << kQuadMaskShift;
        }
        if (d.blend != BlendMode::Normal)
            for (size_t i = firstQuad; i < quads.size(); ++i)
                if (const u32 kind = quads[i].flags & kQuadKinds; kind != kQuadShadow && kind != kQuadBackdrop) quads[i].flags |= quadBlendBits(d.blend);
        // Focus indicator (when moving with gamepad/keyboard)
        const bool previewFocus = s.previewNode == static_cast<i32>(n.src) && s.previewState == State::Focus;
        if (((index == s.focus && (focusVisible || focusAlways)) || previewFocus) && !ghost && (d.widget != WidgetKind::None || !d.dragGroup.empty() || !d.dropGroup.empty()) &&
            d.widget != WidgetKind::List) {
            Quad q;
            base(q);
            const f32 pad = 3.0f * k;
            q.rect[0] = r.x - pad;
            q.rect[1] = r.y - pad;
            q.rect[2] = r.w + pad * 2;
            q.rect[3] = r.h + pad * 2;
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k + pad;
            q.strokeWidth = 2.0f * k;
            q.strokeColor = theme.color({0, "focus"}, rgba(255, 210, 80, 255));
            q.flags = kQuadShape;
            quads.push_back(q);
        }
        quadBoxes.resize(quads.size(), static_cast<u32>(index)); // all quads since the last node's
        // Children
        f32 childClip[4] = {clip[0], clip[1], clip[2], clip[3]};
        if (d.clip && mapped) {
            Quad q = boxMask(0);
            q.rotation = 0.0f;
            if (d.clipRound)
                for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
            if (n.end > static_cast<u32>(index) + 1) mask = addMask(q, mask, index);
        } else if (d.clip) {
            childClip[0] = std::max(clip[0], r.x);
            childClip[1] = std::max(clip[1], r.y);
            childClip[2] = std::min(clip[2], r.x + r.w);
            childClip[3] = std::min(clip[3], r.y + r.h);
            if (d.clipRound && (v.radii[0] > 0.0f || v.radii[1] > 0.0f || v.radii[2] > 0.0f || v.radii[3] > 0.0f) && n.end > static_cast<u32>(index) + 1) {
                Quad q = boxMask(0);
                q.rotation = 0.0f; // children don't turn with the node
                for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
                mask = addMask(q, mask, index);
            }
        }
        for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end))
            if (s.nodes[static_cast<size_t>(c)].visible && !s.isTip[s.nodes[static_cast<size_t>(c)].src]) emitNode(s, c, opacity, childClip, mask);
        if (d.widget == WidgetKind::List && !s.leaving.empty() && !ghost && !mapped) emitLeaving(s, index, childClip, 1.0f);
        leave();
    }

    // The carried node once more: at the pointer, or over the place the focus is on
    void emitCarried() {
        Screen* s = carry.active ? find(carry.from.screen) : nullptr;
        if (!s || s->nodes.empty()) return;
        const i32 index = indexOf(*s, carry.from);
        if (index < 0) return; // its row scrolled out of a virtual list: what it is still goes with the action
        mirror(*s);
        const Rect r = s->nodes[static_cast<size_t>(index)].rect;
        const f32 grabX = s->nodes[static_cast<size_t>(index)].flipped ? r.w - carry.grabX : carry.grabX;
        f32 x = carry.x - (r.x + grabX) * s->scale - s->originX, y = carry.y - (r.y + carry.grabY) * s->scale - s->originY; // pixels
        if (carry.pad) {
            x = 0.0f, y = -10.0f * s->scale;
            if (const i32 to = s->focus; to >= 0 && to < static_cast<i32>(s->nodes.size())) {
                const Rect t = s->nodes[static_cast<size_t>(to)].rect;
                x += (t.x + (t.w - r.w) * 0.5f - r.x) * s->scale, y += (t.y + (t.h - r.h) * 0.5f - r.y) * s->scale;
            }
        }
        const f32 noClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f}, keepX = s->originX, keepY = s->originY;
        s->originX += x, s->originY += y;
        ghost = true;
        emitNode(*s, index, 0.9f, noClip);
        ghost = false;
        s->originX = keepX, s->originY = keepY;
        mirror(*s);
    }

    // Lays the screen out; again when a virtual list turns out to need other rows
    void arrange(Screen& s) {
        for (int pass = 0; pass < 3; ++pass) {
            layout(s, s.rootW, s.rootH);
            const bool settled = widthsSettled(s), reach = rowsReach(s);
            if (settled && reach) break;
            if (!reach && pass < 2) rebuild(s); // new rows need another layout
        }
    }

    // Where the screen's part of the display starts
    void placeOrigin(Screen& s) const {
        if (s.panel) {
            s.originX = s.originY = 0.0f;
            return;
        }
        s.originX = s.hasPart ? s.part.x : viewX;
        s.originY = s.hasPart ? s.part.y : viewY;
    }

    void prepare(Screen& s) {
        placeOrigin(s);
        const f32 viewportW = s.hasPart ? std::max(1.0f, s.part.width) : viewW, viewportH = s.hasPart ? std::max(1.0f, s.part.height) : viewH;
        const f32* covered = s.hasPart ? s.part.safe : viewSafe;
        applyShape(s, viewportW / std::max(1.0f, viewportH));
        if (s.rebuild) rebuild(s);
        else if (!s.listCounts.empty() && !rebind(s)) rebuild(s, true);
        const f32 bw = std::max(1.0f, s.doc.boardW), bh = std::max(1.0f, s.doc.boardH);
        if (s.panel) {
            s.scale = s.density > 0.0f ? s.density : 1.0f;
            s.rootW = bw, s.rootH = bh;
            std::fill(std::begin(s.safe), std::end(s.safe), 0.0f);
            s.mirrored = mirrored;
            return arrange(s);
        }
        s.scale = std::min(viewportW / bw, viewportH / bh) * uiScale;
        if (s.scale <= 0.0f) s.scale = 1.0f;
        s.rootW = viewportW / s.scale;
        s.rootH = viewportH / s.scale;
        for (int i = 0; i < 4; ++i) s.safe[i] = std::max(covered[i], safeMargin * (i % 2 ? viewportW : viewportH)) / s.scale;
        s.mirrored = mirrored;
        if (s.mirrored) std::swap(s.safe[1], s.safe[3]);
        arrange(s);
    }

    // Before input, a question or a command from outside: the game may have changed or moved its lists since the last frame, and the rows
    // still name the old items
    void refresh(Screen& s) {
        if (s.rebuild || (!s.listCounts.empty() && (!s.worldTemplate || s.panel) && !rebind(s))) prepare(s);
    }

    // ---------------------------------------------------------------- Input

    bool focusable(const Screen& s, i32 i) const {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        if (!n.visible || n.disabled || inTip(s, i)) return false;
        if (!s.popups.empty()) {
            if (!reachable(s, i)) return false;
            if (const Popup* top = topPopup(s); top && !within(s, *top, i)) return false;
        }
        if (carry.active && carry.pad) return accepts(s, i) || keyOf(s, i) == carry.from; // where it can go, and back
        const WidgetKind w = s.doc.nodes[n.src].widget;
        return n.draggable || (w == WidgetKind::None && !n.shaped.links.empty()) || (w != WidgetKind::None && w != WidgetKind::List && w != WidgetKind::Scroll);
    }

    static bool inTip(const Screen& s, i32 i) { return s.tip >= 0 && i >= s.tip && i < static_cast<i32>(s.nodes[static_cast<size_t>(s.tip)].end); }

    // The carried node can be dropped here
    bool accepts(const Screen& s, i32 i) const {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        const Node& d = s.doc.nodes[n.src];
        return n.visible && !n.disabled && !d.dropGroup.empty() && d.dropGroup == carry.group && !(keyOf(s, i) == carry.from);
    }

    // The point is on the node and no clipping parent hides it there
    // A point of the board as the node's own box sees it: back through what turns, slants, zooms or moves the nodes around it
    // ---- Mirrored screens ("setMirrored"): laid out and used as they are written, from left to right. Only the pointer's x is turned around on the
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
    static f32 shownX(const Screen& s, const std::vector<RNode>& nodes, i32 i) {
        const Rect& r = nodes[static_cast<size_t>(i)].rect;
        if (!s.mirrored) return r.x;
        if (nodes[static_cast<size_t>(i)].flipped) return s.rootW - r.x - r.w;
        while (nodes[static_cast<size_t>(i)].parent >= 0 && !nodes[static_cast<size_t>(nodes[static_cast<size_t>(i)].parent)].flipped) i = nodes[static_cast<size_t>(i)].parent;
        const Rect& block = nodes[static_cast<size_t>(i)].rect; // moves as a whole
        return r.x + s.rootW - block.x * 2.0f - block.w;
    }
    // Every box where it shows; the same again puts them back
    static void mirror(Screen& s) {
        if (!s.mirrored) return;
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            RNode& n = s.nodes[i];
            const f32 to = s.rootW - n.rect.x - n.rect.w, by = to - n.rect.x;
            if (n.flipped) {
                n.rect.x = to;
                continue;
            }
            const size_t end = n.end;
            for (size_t k = i; k < end; ++k) s.nodes[k].rect.x += by;
            i = end - 1;
        }
    }

    static void toLocal(const Screen& s, i32 i, f32& x, f32& y) {
        if (!s.bends || i < 0) return;
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        const Node& d = s.doc.nodes[n.src];
        toLocal(s, n.parent, x, y);
        if (keepsOrder(s, i)) x = n.rect.x * 2.0f + n.rect.w - x;
        if (!movesPoints(d)) return;
        const Visual& v = d.visual;
        f32 m[4];
        linearOf(v.turn + n.turnBy, d.kind == NodeKind::Text ? 0.0f : v.lean, v.tilt[0], v.tilt[1], v.zoom[0], v.zoom[1], m);
        if (n.flipped) m[1] = -m[1], m[2] = -m[2]; // turning goes the other way in a mirror
        const f32 det = m[0] * m[3] - m[1] * m[2], px = n.rect.x + n.rect.w * d.pivot[0], py = n.rect.y + n.rect.h * d.pivot[1];
        if (std::fabs(det) < 1e-6f) {
            x = y = -1e9f; // seen from the side
            return;
        }
        const f32 dx = x - px - v.shift[0], dy = y - py - v.shift[1];
        x = px + (m[3] * dx - m[2] * dy) / det, y = py + (m[0] * dy - m[1] * dx) / det;
    }

    static bool covers(const Screen& s, i32 i, f32 pointX, f32 pointY) {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        f32 x = pointX, y = pointY;
        toLocal(s, i, x, y);
        if (!n.visible || !n.rect.contains(x, y) || inTip(s, i) || (!s.popups.empty() && !reachable(s, i))) return false;
        if (s.isTip[n.src]) return true; // a popup isn't cut by the frames it is written in
        for (i32 a = n.parent; a >= 0; a = s.isTip[s.nodes[static_cast<size_t>(a)].src] ? -1 : s.nodes[static_cast<size_t>(a)].parent) {
            const RNode& an = s.nodes[static_cast<size_t>(a)];
            const Node& ad = s.doc.nodes[an.src];
            if (!ad.clip) continue;
            x = pointX, y = pointY;
            toLocal(s, a, x, y);
            if (!(ad.clipRound ? insideRound(an.rect, ad.visual.radii, x, y) : an.rect.contains(x, y))) return false;
        }
        return true;
    }
    static bool isPanel(const Node& d) {
        if (d.kind != NodeKind::Frame || d.visual.fill.kind == PaintKind::None) return false;
        for (const PaintStop& p : d.visual.fill.stops)
            if (p.color.rgba >> 24) return true;
        return (d.visual.fill.c0.rgba >> 24) > 0;
    }

    // The topmost node at a point that fits, looking through what isn't a widget or a filled panel. covered: something of the screen is there
    template <class Fits>
    i32 nodeAt(const Screen& s, f32 x, f32 y, bool& covered, const Fits& fits) const {
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
            if (!covers(s, i, x, y)) continue;
            if (fits(i)) return covered = true, i;
            const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(i)].src];
            if (i == 0 || (!isPanel(d) && (d.widget == WidgetKind::None || d.widget == WidgetKind::List))) continue;
            covered = true;
            for (i32 a = s.nodes[static_cast<size_t>(i)].parent; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent)
                if (fits(a)) return a;
            return -1;
        }
        return -1;
    }

    // The widget of a "radialPick" frame that lies in a direction from its middle, -1: none
    i32 radialAt(const Screen& s, i32 frame, f32 dx, f32 dy) const {
        const RNode& f = s.nodes[static_cast<size_t>(frame)];
        const f32 length = std::sqrt(dx * dx + dy * dy);
        i32 best = -1;
        f32 closest = -2.0f;
        for (i32 c = frame + 1; c < static_cast<i32>(f.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
            i32 widget = c;
            while (widget < static_cast<i32>(s.nodes[static_cast<size_t>(c)].end) && !focusable(s, widget)) ++widget;
            if (widget >= static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) continue;
            const Rect& r = s.nodes[static_cast<size_t>(c)].rect;
            const f32 cx = r.x + r.w * 0.5f - f.rect.x - f.rect.w * 0.5f, cy = r.y + r.h * 0.5f - f.rect.y - f.rect.h * 0.5f;
            const f32 away = std::sqrt(cx * cx + cy * cy);
            if (away < 1.0f || length <= 0.0f) continue;
            const f32 same = (cx * dx + cy * dy) / (away * length);
            if (same > closest) closest = same, best = widget;
        }
        return best;
    }

    i32 hit(Screen& s, f32 x, f32 y, bool& blocks) {
        blocks = false;
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
            const RNode& n = s.nodes[static_cast<size_t>(i)];
            const Node& d = s.doc.nodes[n.src];
            if (!d.radialPick || !covers(s, i, x, y)) continue;
            const f32 dx = x - n.rect.x - n.rect.w * 0.5f, dy = y - n.rect.y - n.rect.h * 0.5f, dead = (d.layout == LayoutKind::Radial ? d.radialRadius : n.rect.w * 0.5f) * 0.25f;
            if (dx * dx + dy * dy < dead * dead) continue; // in the middle nothing is chosen
            blocks = true;
            return radialAt(s, i, dx, dy);
        }
        for (size_t p = s.popups.size(); p-- > 0;) { // from the top one down; nothing under them is hit
            const Popup& o = s.popups[p];
            if (o.leaving || o.node < 0) continue;
            blocks = true;
            bool on = false;
            for (i32 i = static_cast<i32>(s.nodes[static_cast<size_t>(o.node)].end) - 1; i >= o.node; --i) {
                if (!covers(s, i, x, y)) continue;
                on = true;
                const RNode& n = s.nodes[static_cast<size_t>(i)];
                const WidgetKind w = s.doc.nodes[n.src].widget;
                if ((w != WidgetKind::None && w != WidgetKind::List && !n.disabled) || linkAt(s, i, x, y)) return i;
            }
            if (on || s.doc.nodes[o.src].modal) return -1;
        }
        if (blocks) return -1;
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
            const RNode& n = s.nodes[static_cast<size_t>(i)];
            if (!covers(s, i, x, y)) continue;
            const Node& d = s.doc.nodes[n.src];
            if ((d.widget != WidgetKind::None && d.widget != WidgetKind::List && !n.disabled) || linkAt(s, i, x, y)) {
                blocks = true;
                return i;
            }
            if ((i > 0 && isPanel(d)) || n.draggable)
                blocks = true; // over a filled panel (the game behind doesn't receive the click)
        }
        return -1;
    }

    void emit(Screen& s, i32 index, const std::string& name, const std::string& field = {}) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        Action a;
        a.name = name;
        a.screen = s.id;
        a.node = s.doc.nodes[n.src].name;
        a.field = field;
        a.listIndex = n.listIndex;
        a.player = actingPlayer;
        actions.push_back(std::move(a));
    }

    void activate(Screen& s, i32 index, i32 step = 1) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        Value v;
        switch (d.widget) {
        case WidgetKind::Button:
            setLocals(s, d);
            if (!d.action.empty()) emit(s, index, d.action);
            break;
        case WidgetKind::Toggle:
            if (resolve(s, n, d.field, v)) {
                writeNumber(v, truthy(v) ? 0.0 : 1.0);
                emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
            }
            break;
        case WidgetKind::Select:
            if (!d.options.empty() && resolve(s, n, d.field, v)) {
                const i32 count = static_cast<i32>(d.options.size());
                const i32 cur = static_cast<i32>(numberOf(v));
                writeNumber(v, static_cast<f64>(((cur + step) % count + count) % count));
                emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
            }
            break;
        case WidgetKind::TextInput: s.editing = index; break; // start typing (Enter: action, Esc: stop)
        case WidgetKind::Slider:
            if (resolve(s, n, d.field, v)) {
                const f64 stepSize = d.sliderStep > 0 ? d.sliderStep : (d.sliderMax - d.sliderMin) / 20.0;
                setSlider(s, index, numberOf(v) + stepSize * step);
            }
            break;
        case WidgetKind::Radio:
            if (resolve(s, n, d.field, v)) {
                const bool was = n.checked;
                if (d.pickRow) writeNumber(v, static_cast<f64>(n.listIndex));
                else if (v.kind == ValueKind::String) *static_cast<std::string*>(v.data) = d.pick.kind == WhenValue::String ? d.pick.text : d.pick.kind == WhenValue::Bool ? (d.pick.number != 0.0 ? "true" : "false") : writtenNumber(d.pick.number);
                else if (d.pick.kind != WhenValue::String) writeNumber(v, d.pick.number);
                if (!was) emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
            }
            break;
        case WidgetKind::Step:
            if (resolve(s, n, d.field, v)) {
                const f64 before = numberOf(v), low = d.stepMin, high = d.stepMax;
                f64 next = before + static_cast<f64>(d.stepBy);
                if (d.stepWraps) next = next > high + 1e-6 ? low : next < low - 1e-6 ? high : next;
                writeNumber(v, std::clamp(next, low, high));
                if (numberOf(v) != before) emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
            }
            break;
        case WidgetKind::Pad: padHeld = padHeld == keyOf(s, index) ? NodeKey{} : keyOf(s, index); break; // then the directions move its point
        case WidgetKind::Key: pressKey(d); break;
        case WidgetKind::None: pressLink(s, index); break;
        default: break;
        }
        if (d.widget != WidgetKind::Button && !d.localSets.empty()) setLocals(s, d);
        if (d.closes) closeTop(s, d.closesAll);
        if (!d.opens.empty() && !d.opensAlt) openFrom(s, index);
    }

    // Puts a pad's point at a share of its box. true if it moved
    bool setPad(Screen& s, i32 index, f32 x, f32 y) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        bool changed = false;
        for (int axis = 0; axis < 2; ++axis) {
            Value v;
            if (!resolve(s, n, axis ? d.fieldY : d.field, v)) continue;
            const f64 before = numberOf(v);
            writeNumber(v, d.padRange[axis * 2] + static_cast<f64>(std::clamp(axis ? y : x, 0.0f, 1.0f)) * (d.padRange[axis * 2 + 1] - d.padRange[axis * 2]));
            changed |= numberOf(v) != before;
        }
        if (changed) emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
        return changed;
    }

    bool setSlider(Screen& s, i32 index, f64 value) { // true if the value changed and an action was fired
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        Value v;
        if (!resolve(s, n, d.field, v)) return false;
        value = std::clamp(value, static_cast<f64>(d.sliderMin), static_cast<f64>(d.sliderMax));
        if (d.sliderStep > 0) value = d.sliderMin + std::round((value - d.sliderMin) / d.sliderStep) * d.sliderStep;
        // Compared as the field stores it: a float (or whole number) field can't hold most steps exactly, and a held slider
        // would fire every frame
        const f64 before = numberOf(v);
        writeNumber(v, value);
        if (numberOf(v) == before) return false;
        emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
        return true;
    }

    i32 findByName(const Screen& s, const std::string& name) const {
        for (size_t i = 0; i < s.nodes.size(); ++i)
            if (s.doc.nodes[s.nodes[i].src].name == name && focusable(s, static_cast<i32>(i))) return static_cast<i32>(i);
        return -1;
    }

    // Nearest widget in a direction (0 up, 1 down, 2 left, 3 right)
    // Scroll every scroll area holding the node so it's in view (keyboard/gamepad focus; the wheel scrolls directly)
    void scrollIntoView(Screen& s, i32 index, bool smooth = false) {
        if (index < 0) return;
        const Rect target = s.nodes[static_cast<size_t>(index)].rect;
        for (i32 p = s.nodes[static_cast<size_t>(index)].parent; p >= 0; p = s.nodes[static_cast<size_t>(p)].parent) {
            RNode& a = s.nodes[static_cast<size_t>(p)];
            const Node& d = s.doc.nodes[a.src];
            if (d.widget != WidgetKind::Scroll) continue;
            const f32 start = d.scrollHorizontal ? target.x - a.rect.x : target.y - a.rect.y;
            const f32 size = d.scrollHorizontal ? target.w : target.h, view = d.scrollHorizontal ? a.rect.w : a.rect.h;
            f32 next = a.scroll;
            if (start < 0.0f) next += start;
            else if (start + size > view) next += std::min(start + size - view, start);
            next = std::clamp(next, 0.0f, std::max(0.0f, a.contentExtent - view));
            a.scrollSpeed = 0.0f;
            a.gliding = !calm && (smooth || d.scrollSmooth > 0.0f);
            if (a.gliding) a.scrollTarget = next;
            else a.scroll = next;
        }
    }

    static f32 viewOf(const RNode& n, const Node& d) { return d.scrollHorizontal ? n.rect.w : n.rect.h; }
    static f32 mostScroll(const RNode& n, const Node& d) { return std::max(0.0f, n.contentExtent - viewOf(n, d)); }

    // Where a "scrollSnap" area rests near a scroll position (dir 0), or the next place before (-1) or after (1) it
    f32 snapPoint(const Screen& s, i32 index, f32 from, int dir) const {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        const f32 most = mostScroll(n, d);
        const auto every = [&](f32 step, f32 start) {
            const f32 at = (from - start) / std::max(step, 1.0f);
            const f32 line = dir == 0 ? std::round(at) : dir > 0 ? std::floor(at + 0.01f) + 1.0f : std::ceil(at - 0.01f) - 1.0f;
            return std::clamp(start + line * std::max(step, 1.0f), 0.0f, most);
        };
        if (d.scrollSnap == ScrollSnap::Pages) return every(viewOf(n, d), 0.0f);
        if (d.scrollSnap == ScrollSnap::Size) return every(d.snapSize, 0.0f);
        // Items: the children of the area, or of the one frame or list that holds them
        i32 holder = index;
        const auto only = [&](i32 at) {
            i32 found = -1;
            for (i32 c = at + 1; c < static_cast<i32>(s.nodes[static_cast<size_t>(at)].end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
                if (!s.nodes[static_cast<size_t>(c)].visible) continue;
                if (found >= 0) return -1;
                found = c;
            }
            return found;
        };
        if (const i32 inner = only(index); inner >= 0 && static_cast<i32>(s.nodes[static_cast<size_t>(inner)].end) > inner + 1) {
            const Node& id = s.doc.nodes[s.nodes[static_cast<size_t>(inner)].src];
            if (id.widget == WidgetKind::List || id.layout != LayoutKind::None) holder = inner;
        }
        const RNode& hn = s.nodes[static_cast<size_t>(holder)];
        const Node& hd = s.doc.nodes[hn.src];
        const f32 lead = d.scrollHorizontal ? d.padding[3] : d.padding[0];
        const f32 origin = d.scrollHorizontal ? n.rect.x : n.rect.y;
        if (s.isVirtual[hn.src]) {
            const Rows r = rowsOf(s, holder, hn.rect.w - hd.padding[1] - hd.padding[3]);
            const f32 start = d.scrollHorizontal ? hn.rect.x + hd.padding[3] - origin : hn.rect.y + hd.padding[0] - origin;
            return every(d.scrollHorizontal ? r.stepX : r.stepY, start + n.scroll - lead);
        }
        f32 best = dir > 0 ? most : 0.0f, bestAway = 1e30f;
        for (i32 c = holder + 1; c < static_cast<i32>(hn.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
            const RNode& cn = s.nodes[static_cast<size_t>(c)];
            if (!cn.visible) continue;
            const f32 at = std::clamp((d.scrollHorizontal ? cn.rect.x : cn.rect.y) - origin + n.scroll - lead, 0.0f, most);
            const f32 away = dir == 0 ? std::fabs(at - from) : (at - from) * static_cast<f32>(dir);
            if ((dir != 0 && away < 1.0f) || away >= bestAway) continue;
            best = at, bestAway = away;
        }
        return best;
    }

    // Moves the scroll areas that glide, were flung or were pulled past an end
    void glide(Screen& s, f32 dt) {
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            RNode& n = s.nodes[i];
            const Node& d = s.doc.nodes[n.src];
            if (d.widget != WidgetKind::Scroll || !n.visible) continue;
            if (!d.pageField.empty()) syncPage(s, n, d, drag.active && drag.screen == s.id && drag.node == static_cast<i32>(i));
            if (drag.active && drag.screen == s.id && drag.node == static_cast<i32>(i)) continue;
            const f32 most = mostScroll(n, d);
            if (n.gliding) {
                n.scrollTarget = std::clamp(n.scrollTarget, 0.0f, most);
                n.scroll += (n.scrollTarget - n.scroll) * (calm ? 1.0f : 1.0f - std::exp(-dt * 4.0f / std::max(d.scrollSmooth > 0.0f ? d.scrollSmooth : 0.25f, 0.01f)));
                if (std::fabs(n.scrollTarget - n.scroll) < 0.5f) n.scroll = n.scrollTarget, n.gliding = false;
                continue;
            }
            const bool outside = n.scroll < 0.0f || n.scroll > most;
            if (n.scrollSpeed != 0.0f) {
                n.scroll += n.scrollSpeed * dt;
                n.scrollSpeed *= std::exp(-dt * (outside ? 18.0f : 3.0f));
                if (std::fabs(n.scrollSpeed) < 30.0f) n.scrollSpeed = 0.0f;
                if (!d.scrollBounce && (n.scroll < 0.0f || n.scroll > most)) n.scroll = std::clamp(n.scroll, 0.0f, most), n.scrollSpeed = 0.0f;
            }
            if (d.scrollBounce && (n.scroll < 0.0f || n.scroll > most)) {
                const f32 end = std::clamp(n.scroll, 0.0f, most);
                n.scroll += (end - n.scroll) * (1.0f - std::exp(-dt * 14.0f));
                if (std::fabs(end - n.scroll) < 0.5f) n.scroll = end;
                continue;
            }
            if (n.settling && n.scrollSpeed == 0.0f) {
                n.settling = false;
                if (d.scrollSnap == ScrollSnap::None) continue;
                n.scrollTarget = snapPoint(s, static_cast<i32>(i), n.scroll, 0);
                n.gliding = n.scrollTarget != n.scroll;
            }
        }
    }

    // "pageField": the field follows the area once it rests, the area follows the field when someone else wrote it
    void syncPage(Screen& s, RNode& n, const Node& d, bool dragged) {
        const f32 view = viewOf(n, d);
        Value v;
        if (view <= 0.0f || n.contentExtent <= 0.0f) return;
        if (!resolve(s, n, d.pageField, v)) return missingField(s, d.pageField);
        const i32 wanted = static_cast<i32>(std::lround(numberOf(v)));
        const auto at = [&](i32 page) { return std::clamp(static_cast<f32>(page) * view, 0.0f, mostScroll(n, d)); };
        if (n.page < 0) {
            n.page = std::max(wanted, 0);
            n.scroll = at(n.page);
        } else if (wanted != n.page) {
            n.page = std::max(wanted, 0);
            n.scrollTarget = at(n.page), n.scrollSpeed = 0.0f;
            n.gliding = true;
        } else if (!n.gliding && !dragged && n.scrollSpeed == 0.0f) {
            const i32 now = static_cast<i32>(std::lround(n.scroll / view));
            if (now != n.page) writeNumber(v, static_cast<f64>(n.page = now));
        }
    }

    // The wheel over a point: the innermost scroll area there, or the one around it when it is at its end
    bool wheelScroll(Screen& s, f32 lx, f32 ly, f32 wheel) {
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
            const RNode& under = s.nodes[static_cast<size_t>(i)];
            if (s.doc.nodes[under.src].widget != WidgetKind::Scroll || !under.visible || !under.rect.contains(lx, ly) || !reachable(s, i)) continue;
            for (i32 a = i; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent) {
                RNode& n = s.nodes[static_cast<size_t>(a)];
                const Node& d = s.doc.nodes[n.src];
                if (d.widget != WidgetKind::Scroll) continue;
                const f32 from = n.gliding ? n.scrollTarget : n.scroll;
                const f32 to = d.scrollSnap != ScrollSnap::None ? snapPoint(s, a, from, wheel > 0.0f ? -1 : 1) : std::clamp(from - wheel * kScrollStep, 0.0f, mostScroll(n, d));
                if (to == from) continue;
                n.scrollSpeed = 0.0f;
                n.gliding = !calm && (d.scrollSmooth > 0.0f || d.scrollSnap != ScrollSnap::None);
                if (n.gliding) n.scrollTarget = to;
                else n.scroll = to;
                break;
            }
            return true;
        }
        return false;
    }

    // A press on the thumb of a scroll bar, or beside it on the bar (a page further). Gives the thumb it holds from now, -1: none
    i32 pressBar(Screen& s, f32 lx, f32 ly) {
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i > 0; --i) {
            const RNode& n = s.nodes[static_cast<size_t>(i)];
            if (!s.doc.nodes[n.src].thumb || !n.visible || n.thumbTarget < 0 || n.parent < 0 || !reachable(s, i)) continue;
            RNode& area = s.nodes[static_cast<size_t>(n.thumbTarget)];
            const Node& ad = s.doc.nodes[area.src];
            if (ad.widget != WidgetKind::Scroll) continue;
            constexpr f32 kReach = 4.0f; // thin bars are hard to hit
            const Rect grown{n.rect.x - kReach, n.rect.y - kReach, n.rect.w + kReach * 2.0f, n.rect.h + kReach * 2.0f};
            const f32 at = ad.scrollHorizontal ? lx : ly, start = ad.scrollHorizontal ? n.rect.x : n.rect.y;
            if (grown.contains(lx, ly)) {
                bar = {keyOf(s, i), at - start};
                area.gliding = false, area.scrollSpeed = 0.0f;
                return i;
            }
            bool around = false; // the thumb lies on the area itself: there is no bar to press
            for (i32 a = n.thumbTarget; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent) around |= a == n.parent;
            if (around || !s.nodes[static_cast<size_t>(n.parent)].rect.contains(lx, ly)) continue;
            const f32 from = area.gliding ? area.scrollTarget : area.scroll, page = viewOf(area, ad) * 0.9f;
            area.scrollTarget = std::clamp(from + (at < start ? -page : page), 0.0f, mostScroll(area, ad));
            area.gliding = true, area.scrollSpeed = 0.0f;
            return i;
        }
        return -1;
    }
    void dragBar(Screen& s, f32 lx, f32 ly) {
        const i32 i = indexOf(s, bar.thumb);
        if (i < 0) return;
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        if (n.thumbTarget < 0 || n.parent < 0) return;
        RNode& area = s.nodes[static_cast<size_t>(n.thumbTarget)];
        const Node& ad = s.doc.nodes[area.src];
        const RNode& pn = s.nodes[static_cast<size_t>(n.parent)];
        const Node& pd = s.doc.nodes[pn.src];
        const bool across = ad.scrollHorizontal;
        const f32 start = across ? pn.rect.x + pd.padding[3] : pn.rect.y + pd.padding[0];
        const f32 length = across ? pn.rect.w - pd.padding[1] - pd.padding[3] - n.rect.w : pn.rect.h - pd.padding[0] - pd.padding[2] - n.rect.h;
        area.scroll = std::clamp(((across ? lx : ly) - bar.grab - start) / std::max(length, 1.0f), 0.0f, 1.0f) * mostScroll(area, ad);
    }

    i32 neighbor(Screen& s, i32 from, int dir) {
        const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(from)].src];
        if (!d.focusNext[dir].empty()) {
            const i32 named = findByName(s, d.focusNext[dir]);
            if (named >= 0) return named;
        }
        const Rect a = s.nodes[static_cast<size_t>(from)].rect;
        const f32 ax = a.x + a.w * 0.5f, ay = a.y + a.h * 0.5f;
        i32 best = -1;
        f32 bestScore = 1e30f;
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            if (static_cast<i32>(i) == from || !focusable(s, static_cast<i32>(i))) continue;
            const Rect b = s.nodes[i].rect;
            const f32 bx = b.x + b.w * 0.5f, by = b.y + b.h * 0.5f;
            const f32 dx = bx - ax, dy = by - ay;
            const f32 primary = dir == 0 ? -dy : dir == 1 ? dy : dir == 2 ? -dx : dx;
            const f32 secondary = dir <= 1 ? std::fabs(dx) : std::fabs(dy);
            if (primary <= 1.0f) continue;
            const f32 score = primary + secondary * 2.0f;
            if (score < bestScore) {
                bestScore = score;
                best = static_cast<i32>(i);
            }
        }
        return best;
    }

    // A finger on a scroll area: past kDragStart it scrolls the area and the press it started (a button under the finger) is
    // dropped, so a drag never clicks. Sliders keep their drag
    void touchScroll(Screen& s, f32 lx, f32 ly, bool mouseHere, bool clicked, bool down, i32 hitNode, bool& mouseTaken, f32 dt) {
        if (clicked && mouseHere && hitNode >= 0)
            if (const WidgetKind w = s.doc.nodes[s.nodes[static_cast<size_t>(hitNode)].src].widget; w == WidgetKind::Slider || w == WidgetKind::Pad) return;
        if (clicked && mouseHere) {
            drag = {};
            for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) { // the innermost scroll area under the finger
                RNode& n = s.nodes[static_cast<size_t>(i)];
                const Node& d = s.doc.nodes[n.src];
                if (d.widget != WidgetKind::Scroll || !n.visible || !n.rect.contains(lx, ly) || !reachable(s, i)) continue;
                const f32 at = d.scrollHorizontal ? lx : ly;
                drag = {s.id, i, at, n.scroll, false, at, 0.0f};
                n.scrollSpeed = 0.0f; // a finger stops what it touches
                n.gliding = false;
                break;
            }
        }
        if (drag.screen != s.id) return;
        if (!down || drag.node < 0 || static_cast<size_t>(drag.node) >= s.nodes.size()) {
            if (drag.node >= 0 && static_cast<size_t>(drag.node) < s.nodes.size()) { // let go: it goes on by itself
                RNode& n = s.nodes[static_cast<size_t>(drag.node)];
                const Node& d = s.doc.nodes[n.src];
                if (drag.active && std::fabs(drag.speed) > 60.0f) n.scrollSpeed = std::clamp(drag.speed, -8000.0f, 8000.0f);
                n.settling = d.scrollSnap != ScrollSnap::None;
                if (drag.active && !d.refreshAction.empty() && n.scroll <= -kRefreshPull) emit(s, drag.node, d.refreshAction);
            }
            drag = {};
            return;
        }
        RNode& n = s.nodes[static_cast<size_t>(drag.node)];
        const Node& d = s.doc.nodes[n.src];
        if (d.widget != WidgetKind::Scroll) {
            drag = {};
            return;
        }
        const f32 at = d.scrollHorizontal ? lx : ly, moved = at - drag.start;
        if (dt > 0.0f) drag.speed += ((drag.last - at) / dt - drag.speed) * std::min(1.0f, dt / 0.05f);
        drag.last = at;
        if (!drag.active && std::fabs(moved) >= kDragStart) {
            drag.active = true;
            s.pressed = -1;
        }
        if (!drag.active) return;
        const f32 to = drag.startScroll - moved, end = std::clamp(to, 0.0f, mostScroll(n, d));
        n.scroll = d.scrollBounce ? end + (to - end) * 0.5f : end;
        mouseTaken = true;
    }

    bool editingValue(std::string& out, u32& maxLength) {
        for (Screen& s : screens) {
            if (s.editing < 0 || static_cast<size_t>(s.editing) >= s.nodes.size()) continue;
            RNode& n = s.nodes[static_cast<size_t>(s.editing)];
            const Node& d = s.doc.nodes[n.src];
            if (d.widget != WidgetKind::TextInput) continue;
            startEdit(s);
            const std::string* text = inputText(s, n, d, true);
            if (!text) continue;
            out = *text;
            maxLength = d.maxLength;
            return true;
        }
        return false;
    }

    // ---- Gestures

    static const std::string* gestureOf(const Node& d, Gesture kind) {
        for (const auto& [gesture, action] : d.gestures)
            if (gesture == kind) return &action;
        return nullptr;
    }
    // The node with a gesture line at the pointer
    NodeKey gestureAt(const FrameInput& in, const Gesture* kind) const {
        for (const Screen* sp : order) {
            const Screen& s = *sp;
            bool covered = false;
            const i32 i = nodeAt(s, boardX(s, in.mouseX), boardY(s, in.mouseY), covered, [&](i32 k) {
                const RNode& n = s.nodes[static_cast<size_t>(k)];
                const Node& d = s.doc.nodes[n.src];
                return !n.disabled && (kind ? gestureOf(d, *kind) != nullptr : !d.gestures.empty());
            });
            if (i >= 0) return keyOf(s, i);
            if (covered) break;
        }
        return {};
    }
    bool fire(const NodeKey& at, Gesture kind) {
        Screen* s = find(at.screen);
        const i32 i = s ? indexOf(*s, at) : -1;
        const std::string* action = i < 0 ? nullptr : gestureOf(s->doc.nodes[at.src], kind);
        if (!action) return false;
        emit(*s, i, *action);
        return true;
    }
    // The press became a gesture: it clicks nothing when it ends
    void dropPress() {
        for (Screen& s : screens) s.pressed = -1;
    }

    void gestures(const FrameInput& in, bool clicked, bool down, f32 dt) {
        if (!in.mouse) return gesture = {}, void();
        if (in.altPressed) {
            const Gesture alt = Gesture::Alt;
            fire(gestureAt(in, &alt), alt);
            openMenu(in);
        }
        if (in.pinch != 1.0f && in.pinch > 0.0f) {
            const Gesture pinch = Gesture::Pinch;
            if (fire(gestureAt(in, &pinch), pinch)) actions.back().value = in.pinch;
            gesture.done = true;
        }
        if (clicked) {
            gesture = {gestureAt(in, nullptr), in.mouseX, in.mouseY, 0.0f, false};
            if (gesture.node && gesture.node == tapped && time - tappedAt <= kDoublePress) {
                gesture.done = fire(gesture.node, Gesture::Double);
                tapped = {};
            } else {
                tapped = gesture.node;
                tappedAt = time;
            }
        }
        if (!gesture.node || gesture.done) return;
        const Screen* s = find(gesture.node.screen);
        if (!s) return gesture = {}, void();
        const f32 k = std::max(s->scale, 1e-4f), dx = (in.mouseX - gesture.x) / k, dy = (in.mouseY - gesture.y) / k;
        if (down) {
            gesture.held += dt;
            if (gesture.held < kLongPress || std::max(std::fabs(dx), std::fabs(dy)) >= kDragStart) return;
            gesture.done = true;
            if (!fire(gesture.node, Gesture::Long)) return;
            dropPress();
            tapped = {};
            return;
        }
        const f32 far = std::max(std::fabs(dx), std::fabs(dy)), near = std::min(std::fabs(dx), std::fabs(dy));
        if (far >= kSwipe && far >= near * 2.0f && gesture.held < kLongPress) {
            const Gesture kind = std::fabs(dx) > std::fabs(dy) ? (dx < 0.0f ? Gesture::SwipeLeft : Gesture::SwipeRight) : (dy < 0.0f ? Gesture::SwipeUp : Gesture::SwipeDown);
            if (fire(gesture.node, kind)) dropPress();
        }
        gesture = {};
    }

    // The right button on a node with "opens <frame> ... alt", or in one
    void openMenu(const FrameInput& in) {
        for (Screen* sp : order) {
            Screen& s = *sp;
            const f32 x = boardX(s, in.mouseX), y = boardY(s, in.mouseY);
            pressOutside(s, x, y);
            bool covered = false;
            const i32 i = nodeAt(s, x, y, covered, [&](i32 k) { return s.doc.nodes[s.nodes[static_cast<size_t>(k)].src].opensAlt; });
            if (i >= 0) return openFrom(s, i);
            if (covered) return;
        }
    }

    // ---- Drag and drop

    void dropHere(Screen& s, i32 index) {
        const Screen* source = find(carry.from.screen);
        emit(s, index, s.doc.nodes[s.nodes[static_cast<size_t>(index)].src].dropAction);
        Action& a = actions.back();
        if (source && carry.from.src < source->doc.nodes.size()) a.dragNode = source->doc.nodes[carry.from.src].name;
        a.dragIndex = carry.from.listIndex;
        a.dragScreen = carry.from.screen;
    }

    void pickUp(Screen& s, i32 index, bool pad) {
        carry = {};
        carry.from = keyOf(s, index);
        carry.group = s.doc.nodes[carry.from.src].dragGroup;
        carry.active = carry.pad = pad;
    }

    // The pointer's side of it, after the screens took their clicks. true: the pointer is busy with it
    bool carryPointer(const FrameInput& in, bool clicked, bool down, f32 dt) {
        if (carry.from && !find(carry.from.screen)) carry = {};
        if (carry.pad) { // the pointer takes over
            if (clicked) carry = {};
            return false;
        }
        if (clicked) {
            carry = {};
            for (Screen* sp : order) {
                Screen& s = *sp;
                const f32 lx = boardX(s, in.mouseX), ly = boardY(s, in.mouseY);
                bool covered = false;
                const i32 i = nodeAt(s, lx, ly, covered, [&](i32 k) { return s.nodes[static_cast<size_t>(k)].draggable && !s.nodes[static_cast<size_t>(k)].disabled; });
                if (i >= 0) {
                    // A slider or text input inside it keeps its own drag
                    const WidgetKind w = s.pressed >= 0 ? s.doc.nodes[s.nodes[static_cast<size_t>(s.pressed)].src].widget : WidgetKind::None;
                    if (w == WidgetKind::Slider || w == WidgetKind::TextInput || w == WidgetKind::Pad) break;
                    pickUp(s, i, false);
                    carry.startX = in.mouseX, carry.startY = in.mouseY;
                    carry.grabX = lx - s.nodes[static_cast<size_t>(i)].rect.x, carry.grabY = ly - s.nodes[static_cast<size_t>(i)].rect.y;
                }
                if (covered) break;
            }
        }
        if (!carry.from) return false;
        if (!in.mouse) return carry = {}, false;
        carry.x = in.mouseX, carry.y = in.mouseY;
        carry.held += dt;
        if (!carry.active) {
            if (!down) return carry = {}, false;
            const f32 k = std::max(find(carry.from.screen)->scale, 1e-4f);
            const bool moved = std::max(std::fabs(carry.x - carry.startX), std::fabs(carry.y - carry.startY)) / k >= kDragStart;
            if (in.touch && drag.screen != kNoScreen) { // in a scroll area a finger carries after holding still, else it scrolls
                if (drag.active || (moved && carry.held < kTouchHold)) return carry = {}, false;
                if (carry.held < kTouchHold) return true;
            } else if (!moved) {
                return true;
            }
            carry.active = true;
            drag = {};
            for (Screen& s : screens) s.pressed = -1;
        }
        carry.over = {};
        for (Screen* sp : order) {
            Screen& s = *sp;
            const f32 lx = boardX(s, carry.x), ly = boardY(s, carry.y);
            bool covered = false;
            const i32 i = nodeAt(s, lx, ly, covered, [&](i32 k) { return accepts(s, k); });
            if (i >= 0) carry.over = keyOf(s, i);
            if (down) scrollAtEdge(s, lx, ly, dt);
            if (i >= 0 && !down) dropHere(s, i);
            if (covered) break;
        }
        if (!down) carry = {};
        return true;
    }

    // Carrying something near the end of a scroll area scrolls it
    void scrollAtEdge(Screen& s, f32 lx, f32 ly, f32 dt) {
        constexpr f32 kEdge = 48.0f, kSpeed = 700.0f; // logical units
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
            RNode& n = s.nodes[static_cast<size_t>(i)];
            const Node& d = s.doc.nodes[n.src];
            if (d.widget != WidgetKind::Scroll || !covers(s, i, lx, ly)) continue;
            const f32 view = d.scrollHorizontal ? n.rect.w : n.rect.h, at = d.scrollHorizontal ? lx - n.rect.x : ly - n.rect.y;
            const f32 edge = std::min(kEdge, view * 0.25f);
            const f32 push = at < edge ? at - edge : at > view - edge ? at - (view - edge) : 0.0f;
            n.scroll = std::clamp(n.scroll + push / std::max(edge, 1.0f) * kSpeed * dt, 0.0f, std::max(0.0f, n.contentExtent - view));
            return;
        }
    }

    // ---- Tooltips: after pointing at a node, or focusing it, for a moment

    void updateTip(const FrameInput& in, bool clicked, f32 dt) {
        NodeKey now;
        const bool byFocus = focusVisible;
        const auto has = [](const Screen& s, i32 i) { return !s.doc.nodes[s.nodes[static_cast<size_t>(i)].src].tooltip.empty(); };
        if (!carry.active)
            for (Screen* sp : order) {
                Screen& s = *sp;
                bool covered = false;
                if (byFocus) {
                    if (s.focus < 0) continue;
                    for (i32 a = s.focus; a >= 0 && !now; a = s.nodes[static_cast<size_t>(a)].parent)
                        if (has(s, a)) now = keyOf(s, a);
                    break;
                }
                if (!in.mouse) break;
                const i32 i = nodeAt(s, boardX(s, in.mouseX), boardY(s, in.mouseY), covered, [&](i32 k) { return has(s, k); });
                if (i >= 0) now = keyOf(s, i);
                if (covered) break;
            }
        if (!(now == tipOwner) || byFocus != tipByFocus) {
            tipOwner = now;
            tipByFocus = byFocus;
            tipTime = 0.0f;
            tipShown = false;
        }
        if (clicked) tipTime = -1e9f, tipShown = false; // a click closes it until something else is pointed at
        if (!tipOwner) return;
        tipTime += dt;
        if (tipTime >= kTipDelay && !tipShown) {
            tipShown = true;
            pointerX = in.mouseX, pointerY = in.mouseY; // it stays where it appeared
        }
    }

    void navigate(const FrameInput& in, i32 player, f32 dt) {
        actingPlayer = player;
        // A held direction goes on after a moment
        bool dirs[4] = {in.up, in.down, in.left, in.right};
        const bool held[4] = {in.holdUp, in.holdDown, in.holdLeft, in.holdRight};
        Hold& hold = holds[static_cast<size_t>(player)];
        for (int dir = 0; dir < 4; ++dir)
            if (dirs[dir]) hold = {dir, 0.0f};
        if (hold.dir >= 0 && !dirs[hold.dir]) {
            constexpr f32 kFirst = 0.4f, kNext = 0.1f;
            if (!held[hold.dir]) hold = {};
            else if ((hold.time += dt) >= kFirst) dirs[hold.dir] = true, hold.time -= kNext;
        }
        for (Screen* sp : order) {
            Screen& s = *sp;
            if ((s.player >= 0 && s.player != player) || (s.panel && s.id != panelFocus)) continue;
            if (s.fresh) break; // if the top is a just-opened screen, don't pass to screens below this time either
            bool any = false;
            for (size_t i = 0; i < s.nodes.size() && !any && s.doc.navigation; ++i) any = focusable(s, static_cast<i32>(i));
            if (in.back && carry.active) { // puts it back
                carry = {};
                break;
            }
            if (in.back && padHeld.screen == s.id) {
                padHeld = {};
                break;
            }
            if (in.back && topPopup(s)) {
                closeTop(s, false);
                break;
            }
            if (in.back && !s.doc.backAction.empty()) {
                Action back;
                back.name = s.doc.backAction;
                back.screen = s.id;
                back.player = player;
                actions.push_back(back);
                break;
            }
            if (!any) continue;
            const bool turned = s.focus >= 0 && static_cast<size_t>(s.focus) < s.nodes.size() ? s.nodes[static_cast<size_t>(s.focus)].flipped : s.mirrored;
            for (int shown = 0; shown < 4; ++shown)
                if (const int dir = turned && shown >= 2 ? shown ^ 1 : shown; dirs[shown] && !(dir >= 2 && stepLink(s, dir == 3 ? 1 : -1))) {
                    const i32 was = s.focus;
                    stepFocus(s, dir);
                    if (s.focus != was) keyLink = 1;
                }
            if (in.stickX * in.stickX + in.stickY * in.stickY > 0.25f)
                for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
                    const RNode& n = s.nodes[static_cast<size_t>(i)];
                    if (!s.doc.nodes[n.src].radialPick || !n.visible || !reachable(s, i)) continue;
                    if (const i32 at = radialAt(s, i, n.flipped ? -in.stickX : in.stickX, in.stickY); at >= 0) s.focus = at, focusVisible = true;
                    break;
                }
            if (in.tab) tabFocus(s, in.tab);
            if (in.pick && s.focus >= 0 && focusable(s, s.focus) && !s.nodes[static_cast<size_t>(s.focus)].draggable &&
                s.doc.nodes[s.nodes[static_cast<size_t>(s.focus)].src].opensAlt) {
                focusVisible = true;
                openFrom(s, s.focus);
                break;
            }
            if ((in.confirm || in.pick) && s.focus >= 0 && focusable(s, s.focus)) {
                focusVisible = true;
                const RNode& n = s.nodes[static_cast<size_t>(s.focus)];
                if (carry.active && carry.pad) { // on a place it can go, or on where it came from
                    if (accepts(s, s.focus)) dropHere(s, s.focus);
                    carry = {};
                } else if (n.draggable && (in.pick || s.doc.nodes[n.src].widget == WidgetKind::None)) {
                    pickUp(s, s.focus, true);
                } else if (in.confirm) {
                    activate(s, s.focus);
                }
            }
            if (carry.active && carry.pad) carry.over = s.focus >= 0 && accepts(s, s.focus) ? keyOf(s, s.focus) : NodeKey{};
            wantsKeyboard |= s.focus >= 0 && focusVisible;
            break;
        }
    }

    // Tab: the next widget in the order of the file, around at the end. A text input is typed in at once, all of it selected
    void tabFocus(Screen& s, i32 dir) {
        const i32 count = static_cast<i32>(s.nodes.size());
        i32 at = s.focus;
        for (i32 tried = 0; tried < count; ++tried) {
            at = at < 0 ? (dir > 0 ? 0 : count - 1) : ((at + (dir > 0 ? 1 : -1)) % count + count) % count;
            if (!focusable(s, at)) continue;
            s.focus = at;
            focusVisible = true;
            scrollIntoView(s, at);
            const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(at)].src];
            s.editing = d.widget == WidgetKind::TextInput ? at : -1;
            if (s.editing >= 0) {
                startEdit(s);
                edit.anchor = 0;
            }
            return;
        }
    }

    // The panel the ray meets first is pointed at like a screen under all the others; one that is pressed keeps the pointer beyond its edges
    void pointPanels(const FrameInput& in) {
        for (Screen& s : screens) s.pointed = false;
        if (panels.empty()) return;
        f32 origin[3], direction[3];
        bool ray = in.ray;
        if (ray) std::copy(in.rayOrigin, in.rayOrigin + 3, origin), std::copy(in.rayDirection, in.rayDirection + 3, direction);
        else ray = in.mouse && rayThrough(in.mouseX, in.mouseY, origin, direction);
        const auto held = [&](const Screen& s) { return s.panel && !s.closing && s.pressed >= 0 && in.mouseDown; };
        const bool holding = std::any_of(screens.begin(), screens.end(), held);
        Screen* at = nullptr;
        f32 x = 0, y = 0, t = 0, nearest = 1e30f;
        for (const PanelDraw& p : panels) {
            Screen* s = ray && p.panel.input ? find(p.screen) : nullptr;
            if (!s || s->closing || held(*s) != holding || !meetPanel(p, origin, direction, !holding, x, y, t) || t >= nearest) continue;
            at = s, nearest = t;
            s->pointX = x, s->pointY = y;
        }
        for (Screen& s : screens) {
            s.pointed = &s == at || held(s); // where it left off when the ray misses its plane
            // A panel the pointer has left still has to end its hover and its press
            if (s.panel && !s.closing && (s.pointed || s.id == panelFocus || s.hover >= 0 || s.pressed >= 0 || s.editing >= 0)) order.push_back(&s);
        }
    }
    bool rayThrough(f32 px, f32 py, f32 origin[3], f32 direction[3]) const {
        f64 inverse[4][4];
        if (!invert4(viewProj, inverse)) return false;
        const f64 x = (static_cast<f64>(px - viewX) / viewW) * 2.0 - 1.0, y = 1.0 - (static_cast<f64>(py - viewY) / viewH) * 2.0;
        const auto back = [&](f64 cx, f64 cy, f64 cz, f64 cw, f64 out[4]) {
            for (int c = 0; c < 4; ++c) out[c] = cx * inverse[0][c] + cy * inverse[1][c] + cz * inverse[2][c] + cw * inverse[3][c];
        };
        f64 eye[4], point[4], other[4];
        back(0.0, 0.0, 1.0, 0.0, eye); // what every ray of a perspective goes through has x = y = w = 0
        back(x, y, 0.5, 1.0, point);
        if (std::fabs(point[3]) < 1e-12) return false;
        for (int c = 0; c < 3; ++c) point[c] /= point[3];
        f64 way[3];
        if (std::fabs(eye[3]) > 1e-9) {
            for (int c = 0; c < 3; ++c) eye[c] /= eye[3], way[c] = point[c] - eye[c];
            const f64 w = (eye[0] + way[0]) * viewProj[0][3] + (eye[1] + way[1]) * viewProj[1][3] + (eye[2] + way[2]) * viewProj[2][3] + viewProj[3][3];
            if (w < 0.0) for (f64& v : way) v = -v;
        } else { // parallel rays: from far behind
            back(x, y, 0.75, 1.0, other);
            for (int c = 0; c < 3; ++c) way[c] = other[c] / other[3] - point[c];
            for (int c = 0; c < 3; ++c) eye[c] = point[c] - way[c] * 1000.0;
        }
        const f64 length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
        if (!(length > 1e-12)) return false;
        for (int c = 0; c < 3; ++c) origin[c] = static_cast<f32>(eye[c]), direction[c] = static_cast<f32>(way[c] / length);
        return true;
    }

    void toClip(const f32 v[3], f32 w, f32 out[4]) const {
        for (int c = 0; c < 4; ++c) out[c] = v[0] * viewProj[0][c] + v[1] * viewProj[1][c] + v[2] * viewProj[2][c] + w * viewProj[3][c];
    }
    // Lays a panel's screen out and takes its quads. false: it can't be seen
    bool drawPanel(const PanelCall& call, PanelDraw& out) {
        Screen* s = find(call.screen);
        if (!s || s->doc.nodes.empty()) return false;
        const Panel& p = call.panel;
        f32 right[3], up[3], n[3];
        std::copy(p.right, p.right + 3, right), std::copy(p.up, p.up + 3, up);
        unit3(right), unit3(up);
        // The side from which "right" is on the right: which way that is depends on the camera's handedness
        cross3(right, up, n);
        const f32 (&vp)[4][4] = viewProj;
        const f32 hand = vp[0][0] * (vp[1][1] * vp[2][3] - vp[1][3] * vp[2][1]) - vp[0][1] * (vp[1][0] * vp[2][3] - vp[1][3] * vp[2][0]) + vp[0][3] * (vp[1][0] * vp[2][1] - vp[1][1] * vp[2][0]);
        if (hand > 0.0f)
            for (f32& v : n) v = -v;
        const f32 bw = std::max(1.0f, s->doc.boardW), bh = std::max(1.0f, s->doc.boardH);
        // Its axes and its middle in clip space, a logical unit long
        f32 ax[4], ay[4], az[4], middle[4];
        const f32 rx[3] = {right[0] * p.unit, right[1] * p.unit, right[2] * p.unit}, ry[3] = {-up[0] * p.unit, -up[1] * p.unit, -up[2] * p.unit}, rz[3] = {n[0] * p.unit, n[1] * p.unit, n[2] * p.unit};
        toClip(rx, 0.0f, ax), toClip(ry, 0.0f, ay), toClip(rz, 0.0f, az), toClip(p.center, 1.0f, middle);
        const f32 bend = p.curve > 0.0f && p.unit > 0.0f ? p.curve / p.unit : 0.0f;
        // Outside of one side of the view with all of it: a bent one as the box around it
        int outside[5] = {}, corners = 0;
        const f32 deep = bend > 0.0f ? bend * (1.0f - std::cos(std::min(bw * 0.5f / bend, 3.1415927f))) : 0.0f;
        for (const f32 cx : {-0.5f, 0.5f})
            for (const f32 cy : {-0.5f, 0.5f})
                for (const f32 cz : {0.0f, 1.0f}) {
                    f32 c[4];
                    for (int i = 0; i < 4; ++i) c[i] = middle[i] + ax[i] * bw * cx + ay[i] * bh * cy + az[i] * deep * cz;
                    ++corners;
                    outside[0] += c[0] < -c[3], outside[1] += c[0] > c[3], outside[2] += c[1] < -c[3], outside[3] += c[1] > c[3], outside[4] += c[3] <= 1e-4f;
                }
        for (const int o : outside)
            if (o == corners) return false;
        // Which side shows: the sign stays the same however near the panel is
        const f32 turn = ax[0] * (ay[1] * middle[3] - ay[3] * middle[1]) - ax[1] * (ay[0] * middle[3] - ay[3] * middle[0]) + ax[3] * (ay[0] * middle[1] - ay[1] * middle[0]);
        if (turn >= 0.0f && !p.twoSided && bend == 0.0f) return false;
        // Pixels of a logical unit on the screen, in steps, so shapes and pictures aren't made again at every movement
        if (middle[3] > 1e-3f) {
            const auto length = [&](const f32 a[4]) {
                const f32 dx = (a[0] * middle[3] - middle[0] * a[3]) / (middle[3] * middle[3]) * viewW * 0.5f, dy = (a[1] * middle[3] - middle[1] * a[3]) / (middle[3] * middle[3]) * viewH * 0.5f;
                return std::sqrt(dx * dx + dy * dy);
            };
            const f32 pixels = std::clamp(std::max(length(ax), length(ay)), 0.125f, 4.0f);
            if (!(s->density > 0.0f) || pixels > s->density * 1.4f || pixels < s->density * 0.6f) s->density = std::exp2(std::ceil(std::log2(pixels) * 2.0f) * 0.5f);
        } else if (!(s->density > 0.0f)) s->density = 1.0f;
        s->panel = true;
        if (call.vm) {
            s->vm = call.vm;
            if (s->rebuild || !rebind(*s)) rebuild(*s);
        }
        prepare(*s);
        out.screen = s->id, out.panel = p;
        std::copy(n, n + 3, out.normal);
        out.density = s->density, out.boardW = bw, out.boardH = bh;
        out.width = bw * s->density, out.height = bh * s->density;
        out.curve = bend * s->density;
        out.distance = middle[3];
        for (int i = 0; i < 4; ++i) {
            out.transform[i] = ax[i] / s->density, out.transform[4 + i] = ay[i] / s->density, out.transform[8 + i] = az[i] / s->density;
            out.transform[12 + i] = middle[i] - ax[i] * bw * 0.5f - ay[i] * bh * 0.5f;
        }
        const f32 edge[4] = {0.0f, 0.0f, out.width, out.height};
        std::swap(quads, out.quads);
        quads.clear(), quadBoxes.clear(), masks.clear(), maskBoxes.clear();
        mirror(*s);
        if (s->nodes[0].visible) emitNode(*s, 0, p.opacity, edge);
        for (const Popup& popup : s->popups)
            if (popup.node >= 0 && s->nodes[static_cast<size_t>(popup.node)].visible) emitNode(*s, popup.node, p.opacity, edge);
        if (s->tip >= 0 && s->nodes[static_cast<size_t>(s->tip)].visible) emitNode(*s, s->tip, p.opacity, edge);
        mirror(*s);
        quads.insert(quads.begin(), masks.begin(), masks.end());
        std::swap(quads, out.quads);
        quads.clear(), quadBoxes.clear(), masks.clear(), maskBoxes.clear();
        return true;
    }
    void setLocal(Screen& s, const char* name, f32 number) {
        for (LocalState& l : s.locals)
            if (l.name == name) l.number = number, l.on = number != 0.0f;
    }

    void update(const FrameInput* players, u32 count, f64 dt) {
        const FrameInput& in = players[0];
        const f32 step = static_cast<f32>(dt);
        actingPlayer = 0;
        actions.clear();
        wantsMouse = wantsKeyboard = false;
        time += dt;
        if (time >= nextReload) {
            nextReload = time + kReloadSeconds;
            reloadChanged();
        }
        for (Screen& s : screens)
            if (!s.nodes.empty() && (!s.worldTemplate || s.panel)) refresh(s);
        order.clear();
        for (Screen& s : screens)
            if (!s.worldTemplate && !s.panel && !s.closing) order.push_back(&s);
        sortByLayer(order, true);
        pointPanels(in);

        const bool mouse = in.mouse || (in.ray && !panels.empty());
        const f32 mx = in.mouse ? in.mouseX : -1e9f, my = in.mouse ? in.mouseY : -1e9f;
        const bool down = mouse && in.mouseDown;
        const bool clicked = mouse && in.mousePressed;
        if (mouse && in.mouseMoved) focusVisible = false;
        if (mouse) pointerNowX = mx, pointerNowY = my;
        if (clicked) padHeld = {};

        if (clicked) {
            const bool again = time - clickAt <= kDoublePress && std::fabs(mx - clickX) + std::fabs(my - clickY) < 8.0f;
            clicks = again && clicks < 3 ? clicks + 1 : 1;
            clickAt = time, clickX = mx, clickY = my;
        }
        if (!down) bar = {};
        bool anyEditing = false;
        for (const Screen& s : screens) anyEditing |= s.editing >= 0;
        if (!anyEditing) edit.at = {};
        gestures(in, clicked, down, step);
        bool onKey = false; // a press on an on-screen key leaves the text input as it is
        if (clicked && anyEditing)
            for (Screen* sp : order) {
                bool covered = false;
                const i32 h = hit(*sp, boardX(*sp, mx), boardY(*sp, my), covered);
                if (h >= 0) onKey = sp->doc.nodes[sp->nodes[static_cast<size_t>(h)].src].widget == WidgetKind::Key;
                if (h >= 0 || covered) break;
            }

        bool mouseTaken = false;
        overLink = 0;
        for (Screen* sp : order) {
            Screen& s = *sp;
            if (s.nodes.empty()) continue;
            const f32 lx = boardX(s, mx), ly = boardY(s, my);
            bool blocks = false;
            const bool mouseHere = !mouseTaken; // no screen above took the mouse (this screen's own panels set mouseTaken below)
            i32 h = mouseTaken ? -1 : hit(s, lx, ly, blocks);
            if (clicked && mouseHere)
                if (const i32 thumb = pressBar(s, lx, ly); thumb >= 0) h = thumb, blocks = true;
            if (bar.thumb.screen == s.id) {
                dragBar(s, lx, ly);
                blocks = true;
                h = indexOf(s, bar.thumb);
            }
            if (blocks) mouseTaken = true;
            s.hover = h;
            if (h >= 0) overLink = linkAt(s, h, lx, ly);
            if (clicked && mouseHere && pressOutside(s, lx, ly)) mouseTaken = true;
            if (clicked && !onKey && s.editing >= 0 && h != s.editing) s.editing = -1; // clicking elsewhere stops typing
            if (clicked && h >= 0) {
                s.pressed = h;
                if (!onKey && focusable(s, h)) s.focus = h;
                const Node& hd = s.doc.nodes[s.nodes[static_cast<size_t>(h)].src];
                pressHeld = 0.0f, repeatAt = hd.repeatDelay, repeats = 0;
                f32 hx = lx, hy = ly;
                toLocal(s, h, hx, hy);
                if (hd.widget == WidgetKind::TextInput && !in.touch) pointText(s, h, hx, hy, in.shift, clicks); // a finger may be scrolling: at its end
            }
            if (in.touch && mouse && !bar.thumb) touchScroll(s, lx, ly, mouseHere, clicked, down, h, mouseTaken, step);
            if (s.pressed >= 0) {
                f32 ox = lx, oy = ly; // in its own box
                toLocal(s, s.pressed, ox, oy);
                const Node& pd = s.doc.nodes[s.nodes[static_cast<size_t>(s.pressed)].src];
                if (pd.widget == WidgetKind::Slider && down) {
                    const Rect r = s.nodes[static_cast<size_t>(s.pressed)].rect;
                    const f64 t = std::clamp((ox - r.x) / std::max(r.w, 1.0f), 0.0f, 1.0f);
                    if (setSlider(s, s.pressed, pd.sliderMin + t * (pd.sliderMax - pd.sliderMin))) actions.back().dragging = true;
                }
                if (pd.widget == WidgetKind::Pad && down) {
                    const Rect r = s.nodes[static_cast<size_t>(s.pressed)].rect;
                    if (setPad(s, s.pressed, (ox - r.x) / std::max(r.w, 1.0f), (oy - r.y) / std::max(r.h, 1.0f))) actions.back().dragging = true;
                }
                if (pd.widget == WidgetKind::TextInput && down && edit.selecting && s.editing == s.pressed && !clicked) {
                    const f64 touched = edit.touched;
                    const size_t was = edit.caret;
                    pointText(s, s.pressed, ox, oy, true, 1);
                    if (edit.caret == was) edit.touched = touched;
                }
                if ((pd.widget == WidgetKind::Button || pd.widget == WidgetKind::Step || pd.widget == WidgetKind::Key) && pd.repeat && down && s.pressed == h) {
                    pressHeld += step;
                    for (; pressHeld >= repeatAt && repeats < 100000; ++repeats) {
                        activate(s, h);
                        repeatAt += std::max(pd.repeatEvery, 0.01f);
                        if (pressHeld >= repeatAt + 0.25f) repeatAt = pressHeld + pd.repeatEvery; // after a hitch: not all at once
                    }
                }
                if (!down) {
                    if (pd.widget == WidgetKind::Slider || pd.widget == WidgetKind::Pad) emit(s, s.pressed, pd.action.empty() ? "changed" : pd.action, pd.field); // released
                    else if (s.pressed == h && pd.widget == WidgetKind::TextInput && in.touch) pointText(s, h, ox, oy, false, clicks);
                    else if (s.pressed == h && !(pd.repeat && repeats > 0)) activate(s, h);
                    edit.selecting = false;
                    s.pressed = -1;
                }
            }
            if (mouse && in.wheel != 0.0f && mouseHere && wheelScroll(s, lx, ly, in.wheel)) mouseTaken = true;
            if (s.hover >= 0 || s.pressed >= 0) mouseTaken = true;
        }
        if (carryPointer(in, clicked, down, static_cast<f32>(dt))) mouseTaken = true;
        wantsMouse = mouseTaken;
        // The mouse meets a panel after the screens in front of it; keys go to the one with the focus first
        for (size_t i = 1; i < order.size(); ++i)
            if (order[i]->panel && order[i]->id == panelFocus) std::rotate(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(i), order.begin() + static_cast<std::ptrdiff_t>(i) + 1);

        // While typing in a text input, only that field receives the keyboard (ui.* move/confirm/back aren't used either)
        Screen* typing = nullptr;
        for (Screen* sp : order)
            if (sp->editing >= 0) {
                typing = sp;
                break;
            }
        if (typing) {
            if (in.typing) editText(*typing, in);
            wantsKeyboard = true;
        }
        // Keyboard/gamepad: the topmost screen with a focusable widget that listens to the player
        holds.resize(std::max<size_t>(holds.size(), count));
        for (u32 p = 0; p < count; ++p)
            if (players[p].navigation && !(p == 0 && typing && !keysShown())) {
                if (p > 0 || !typing || !players[p].typing) {
                    navigate(players[p], static_cast<i32>(p), step);
                    continue;
                }
                FrameInput nav = players[p]; // without the keys editText had
                nav.tab = 0, nav.confirm = nav.confirm && !nav.enter, nav.back = nav.back && !nav.escape;
                navigate(nav, static_cast<i32>(p), step);
            }
        actingPlayer = 0;
        for (Screen& s : screens) s.fresh = false;
        updateTip(in, clicked, step);
        for (Screen& s : screens) glide(s, step);
        for (Screen& s : screens) {
            for (Leaving& l : s.leaving) l.age += step;
            std::erase_if(s.leaving, [&](const Leaving& l) { return l.src >= s.doc.nodes.size() || l.age >= s.doc.nodes[l.src].leaveTime; });
        }

        // State blending (hover/pressed/focus/disabled/on)
        for (Screen& s : screens)
            for (size_t i = 0; i < s.nodes.size(); ++i) {
                RNode& n = s.nodes[i];
                const Node& d = s.doc.nodes[n.src];
                if (apart(s, static_cast<i32>(i))) {
                    i = n.end - 1;
                    continue;
                }
                bool leaving = s.closing; // with its screen or its popup
                for (const Popup& p : s.popups) leaving |= p.leaving && within(s, p, static_cast<i32>(i));
                if (!n.visible) {
                    if (!n.playing.empty()) advanceAnimation(n, {}, 0.0f); // starts over when it shows again
                    n.motion.placed = false;
                    n.motion.age = 1.0f;
                }
                if (n.motion.age < 1.0f) n.motion.age = d.moveTime > 0.0f && !calm ? std::min(1.0f, n.motion.age + step / d.moveTime) : 1.0f;
                for (RNode::Motion::Count& c : n.motion.counts) c.age = calm ? 1.0f : std::min(1.0f, c.age + step / std::max(d.countTime, 1e-3f));
                if (d.typeSpeed > 0.0f) typeOn(s, static_cast<i32>(i), step);
                if (s.stateIndex[n.src] < 0) {
                    if (d.hasPlay && n.visible) playOn(s, static_cast<i32>(i), d.play, static_cast<f32>(dt)); // a node without states: only its own play line
                    continue;
                }
                const bool want = wants(s, n, d);
                if (!n.stateInit) { // appears with the screen (or a list row): from its show look; starts gone when not wanted
                    n.stateInit = true;
                    n.mix[static_cast<int>(State::Show)] = 1.0f;
                    n.mix[static_cast<int>(State::Hide)] = want ? 0.0f : 1.0f;
                    n.motion.wait = waitOf(s, static_cast<i32>(i));
                } else if (want && !n.wasWanted && (!d.hasHide || gone(s, n, d))) {
                    n.mix[static_cast<int>(State::Show)] = 1.0f; // turned back on after it had gone
                    n.motion.wait = waitOf(s, static_cast<i32>(i));
                }
                n.wasWanted = want;
                bool target[static_cast<int>(State::Count)] = {
                    true, s.hover == static_cast<i32>(i), s.pressed == static_cast<i32>(i),
                    s.focus == static_cast<i32>(i) && (focusVisible || focusAlways), n.disabled, n.checked, false, !want || leaving,
                    carry.active && carry.from == keyOf(s, static_cast<i32>(i)), carry.active && carry.over == keyOf(s, static_cast<i32>(i))};
                for (size_t w = 0; w < d.whens.size(); ++w) target[static_cast<size_t>(State::When0) + w] = whenHolds(s, n, d.whens[w]);
                if (d.widget == WidgetKind::TextInput)
                    if (const std::string* typed = inputText(s, n, d, s.editing == static_cast<i32>(i) && edit.at == keyOf(s, s.editing)))
                        target[static_cast<int>(State::Invalid)] = !typed->empty() && !allowedText(*typed, d, inputTypeOf(s, n, d));
                if (n.motion.wait > 0.0f && want) n.motion.wait -= step, target[static_cast<int>(State::Show)] = true;
                if (s.previewNode == static_cast<i32>(n.src)) target[static_cast<int>(s.previewState)] = true;
                if (d.hasPlay || d.playInStates) { // the animation of the last state holding a play line, else the node's own
                    const std::string* name = d.hasPlay ? &d.play : nullptr;
                    for (const StateOverride& o : d.states)
                        if (o.hasPlay && target[static_cast<size_t>(o.state)]) name = &o.play;
                    static const std::string kNone;
                    if (n.visible) playOn(s, static_cast<i32>(i), name ? *name : kNone, static_cast<f32>(dt));
                }
                auto rateOf = [&](f32 time, f32 delay) { return time + delay > 0 && (!calm || d.keepMotion) ? static_cast<f32>(dt) / (time + delay) : 1.0f; };
                const f32 rate = rateOf(d.transition, d.transitionDelay);
                for (int st = 1; st < static_cast<int>(State::Count); ++st)
                    n.mix[st] = std::clamp(n.mix[st] + (target[st] ? rate : -rate), 0.0f, 1.0f);
                if (!d.transitions.empty()) {
                    constexpr u32 kStates = static_cast<u32>(State::Count);
                    n.propMix.resize(kTransitionProps * kStates, 0.0f);
                    for (u32 p = 0; p < kTransitionProps; ++p) {
                        const TransitionRule r = ruleOf(d, p);
                        const f32 pr = rateOf(r.time, r.delay);
                        for (u32 st = 1; st < kStates; ++st) {
                            f32& m = n.propMix[p * kStates + st];
                            m = std::clamp(m + (target[st] ? pr : -pr), 0.0f, 1.0f);
                        }
                    }
                }
            }
        for (Screen& s : screens)
            if (!s.closing && (!s.worldTemplate || s.panel)) runMachines(s, step);
        // A closed screen goes once every node with an "on hide" look has blended to it
        screens.erase(std::remove_if(screens.begin(), screens.end(),
                                     [this](const Screen& s) {
                                         if (!s.closing) return false;
                                         for (const RNode& n : s.nodes)
                                             if (n.visible && s.doc.nodes[n.src].hasHide && !gone(s, n, s.doc.nodes[n.src])) return false;
                                         return true;
                                     }),
                      screens.end());
    }

    // Scrolls a virtual list to a row that isn't made and makes it. Gives its node, -1 when the row is gone
    i32 bringBack(Screen& s, const NodeKey& key) {
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            const RNode& n = s.nodes[i];
            if (!s.isVirtual[n.src] || key.src <= n.src || key.src >= s.doc.nodes[n.src].end || key.listIndex < 0) continue;
            u32 place = static_cast<u32>(key.listIndex);
            if (s.hasView[n.src]) {
                const auto from = s.rows.begin() + n.rowsAt, to = from + n.rowsCount;
                const auto row = std::find_if(from, to, [&](const RowView& r) { return r.index == place; });
                if (row == to) continue; // it doesn't pass now
                place = static_cast<u32>(row - from);
            }
            if (place >= n.virtualTotal) continue;
            i32 a = n.parent;
            while (a >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].widget != WidgetKind::Scroll) a = s.nodes[static_cast<size_t>(a)].parent;
            if (a < 0) continue;
            RNode& area = s.nodes[static_cast<size_t>(a)];
            const Node& d = s.doc.nodes[n.src];
            const Rows r = rowsOf(s, static_cast<i32>(i), n.rect.w - d.padding[1] - d.padding[3]);
            const bool vertical = d.column || d.wrap;
            const f32 at = static_cast<f32>(place / r.perLine) * (vertical ? r.stepY : r.stepX);
            const f32 start = vertical ? n.rect.y + d.padding[0] - area.rect.y + area.scroll : n.rect.x + d.padding[3] - area.rect.x + area.scroll;
            const f32 view = vertical ? area.rect.h : area.rect.w;
            area.gliding = false, area.scrollSpeed = 0.0f;
            area.scroll = std::clamp(start + at - view * 0.5f, 0.0f, std::max(0.0f, area.contentExtent - view));
            arrange(s);
            return indexOf(s, key);
        }
        return -1;
    }

    // ---------------------------------------------------------------- Screen reader

    static AccessRole roleOf(const Node& d, const RNode& n) {
        if (d.role != AccessRole::None) return d.role;
        switch (d.widget) {
        case WidgetKind::Button: return AccessRole::Button;
        case WidgetKind::Toggle: return AccessRole::Toggle;
        case WidgetKind::Select: return AccessRole::Choice;
        case WidgetKind::Slider: return AccessRole::Slider;
        case WidgetKind::TextInput: return AccessRole::TextInput;
        case WidgetKind::Radio: return AccessRole::Radio;
        case WidgetKind::Step: return AccessRole::Stepper;
        case WidgetKind::Pad: return AccessRole::Pad;
        case WidgetKind::Key: return AccessRole::Key;
        case WidgetKind::List: return AccessRole::List;
        case WidgetKind::Scroll: return AccessRole::ScrollArea;
        default: break;
        }
        if (d.popup || d.modal) return AccessRole::Dialog;
        if (d.kind == NodeKind::Text) return n.shaped.links.empty() ? AccessRole::Text : AccessRole::Link;
        if (d.label.empty()) return AccessRole::None;
        if (d.kind == NodeKind::Image) return AccessRole::Image;
        return d.widthRatioField.empty() && d.sweepField.empty() ? AccessRole::Group : AccessRole::Progress;
    }
    // A widget says the texts in it as its own
    static bool speaksForAll(AccessRole r) {
        return r != AccessRole::None && r != AccessRole::Group && r != AccessRole::Dialog && r != AccessRole::List && r != AccessRole::ScrollArea;
    }
    void textsIn(const Screen& s, i32 index, std::string& out) const {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (!n.visible || d.unread) return;
        if (d.kind == NodeKind::Text && d.widget != WidgetKind::TextInput && !n.text.empty()) {
            if (!out.empty()) out += ' ';
            appendPlainText(out, n.text);
        }
        for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end))
            if (!s.isTip[s.nodes[static_cast<size_t>(c)].src]) textsIn(s, c, out);
    }
    AccessNode accessOf(Screen& s, i32 index) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        AccessNode a;
        a.id = static_cast<u32>(index);
        a.role = roleOf(d, n);
        a.name = d.name;
        a.x = s.originX + shownX(s, s.nodes, index) * s.scale, a.y = s.originY + n.rect.y * s.scale, a.w = n.rect.w * s.scale, a.h = n.rect.h * s.scale;
        a.focusable = focusable(s, index), a.focused = s.focus == index, a.disabled = n.disabled;
        if (!d.label.empty()) expandText(s, index, host.text(d.label), a.label);
        else if (speaksForAll(a.role)) textsIn(s, index, a.label);
        if (!d.hint.empty()) expandText(s, index, host.text(d.hint), a.hint);
        else if (!d.tooltipKey.empty()) {
            std::string tip;
            expandText(s, index, host.text(d.tooltipKey), tip, true);
            appendPlainText(a.hint, tip);
        }
        Value v;
        const auto share = [&](const std::string& field, const FieldRange& range) {
            if (!resolve(s, n, field, v)) return;
            const f32 part = static_cast<f32>(std::clamp(range.apply(numberOf(v)), 0.0, 1.0));
            for (const char c : locale.percent) {
                if (c == '#') appendGrouped(a.value, locale, static_cast<f64>(part) * 100.0, 0);
                else a.value += c;
            }
        };
        switch (d.widget) {
        case WidgetKind::Toggle: a.checkable = true, a.checked = n.checked; break;
        case WidgetKind::Radio: a.checkable = true, a.checked = n.checked; break;
        case WidgetKind::Select:
            a.adjustable = true;
            if (!d.options.empty()) appendOptionLabel(s, index, a.value);
            break;
        case WidgetKind::Slider:
            a.adjustable = true;
            if (!resolve(s, n, d.field, v)) break;
            if (d.sliderMin == 0.0f && d.sliderMax == 1.0f) appendGrouped(a.value, locale, numberOf(v) * 100.0, 0), a.value += '%';
            else appendGrouped(a.value, locale, numberOf(v), d.sliderStep > 0.0f && d.sliderStep == std::floor(d.sliderStep) ? 0 : 1);
            break;
        case WidgetKind::Step:
            if (resolve(s, n, d.field, v)) appendValue(a.value, v, {}, binder, locale);
            break;
        case WidgetKind::TextInput:
            a.secret = d.inputType == InputType::Password;
            if (a.label.empty() && !d.placeholderKey.empty()) a.label = host.text(d.placeholderKey);
            if (const std::string* typed = a.secret ? nullptr : inputText(s, n, d, s.editing == index && edit.at == keyOf(s, index))) a.value = *typed;
            break;
        default:
            if (!d.widthRatioField.empty()) share(d.widthRatioField, d.widthRatioRange);
            else if (!d.sweepField.empty()) share(d.sweepField, d.sweepRange);
        }
        if (n.place >= 0) { // the row, not what is in it
            const i32 list = n.parent;
            if (list >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(list)].src].widget == WidgetKind::List) {
                const RNode& ln = s.nodes[static_cast<size_t>(list)];
                a.row = n.place;
                a.rows = s.isVirtual[ln.src] ? static_cast<i32>(ln.virtualTotal) : static_cast<i32>(childCount(s, static_cast<size_t>(list)));
            }
        }
        return a;
    }
    void accessIn(Screen& s, i32 index, i32 parent, std::vector<AccessNode>& out) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        if (!n.visible || d.unread || (s.isTip[n.src] && !std::any_of(s.popups.begin(), s.popups.end(), [&](const Popup& p) { return p.node == index; }))) return;
        AccessNode a = accessOf(s, index);
        const bool says = a.role != AccessRole::None && !(a.role == AccessRole::Text && a.label.empty()) && (a.role != AccessRole::ScrollArea || a.focusable);
        const bool whole = says && speaksForAll(a.role);
        if (says || a.row >= 0) {
            if (!says) a.role = AccessRole::Group;
            a.parent = parent;
            parent = static_cast<i32>(out.size());
            out.push_back(std::move(a));
        }
        for (i32 c = index + 1; c < static_cast<i32>(n.end); c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end)) {
            // In a widget only other widgets are read apart
            if (whole && !hasWidget(s, c)) continue;
            accessIn(s, c, parent, out);
        }
    }
    static bool hasWidget(const Screen& s, i32 index) {
        for (u32 i = static_cast<u32>(index); i < s.nodes[static_cast<size_t>(index)].end; ++i)
            if (s.doc.nodes[s.nodes[i].src].widget != WidgetKind::None) return true;
        return false;
    }

    std::string spoken(const AccessNode& a) const {
        std::string out;
        const auto add = [&](const std::string& part) {
            if (part.empty()) return;
            if (!out.empty()) out += ", ";
            out += part;
        };
        add(a.label);
        add(locale.roles[static_cast<size_t>(a.role)]);
        if (a.checkable) add(a.role == AccessRole::Toggle ? (a.checked ? locale.on : locale.off) : a.checked ? locale.chosen : std::string());
        add(a.value.empty() && a.role == AccessRole::TextInput && !a.secret ? locale.empty : a.value);
        if (a.disabled) add(locale.dimmed);
        if (a.row >= 0 && a.rows > 1) {
            std::string place;
            for (size_t i = 0; i < locale.rowOf.size(); ++i) {
                if (locale.rowOf.compare(i, 5, "{row}") == 0) place += std::to_string(a.row + 1), i += 4;
                else if (locale.rowOf.compare(i, 6, "{rows}") == 0) place += std::to_string(a.rows), i += 5;
                else place += locale.rowOf[i];
            }
            add(place);
        }
        add(a.hint);
        return out;
    }

    // What to say this frame: where the focus went, the new value there, and "live" nodes that changed
    void announce() {
        order.clear();
        for (Screen& s : screens)
            if ((!s.worldTemplate || (s.panel && s.id == panelFocus)) && !s.closing) order.push_back(&s);
        sortByLayer(order, true);
        for (size_t i = 1; i < order.size(); ++i)
            if (order[i]->panel && order[i]->id == panelFocus) std::swap(order[0], order[i]);
        Screen* top = nullptr;
        for (Screen* s : order)
            if (!top && s->focus >= 0 && static_cast<size_t>(s->focus) < s->nodes.size()) top = s;
        if (top) {
            const i32 at = top->focus;
            AccessNode a = accessOf(*top, at);
            if (a.row < 0 && top->nodes[static_cast<size_t>(at)].place >= 0) // a widget in a row: the row's place
                for (i32 p = top->nodes[static_cast<size_t>(at)].parent; p >= 0 && a.row < 0; p = top->nodes[static_cast<size_t>(p)].parent)
                    if (const AccessNode row = accessOf(*top, p); row.row >= 0) a.row = row.row, a.rows = row.rows;
            const std::string now = a.value + (a.checked ? "1" : "0");
            if (!(saidAt == keyOf(*top, at))) announcements.push_back({spoken(a), true});
            else if (now != saidValue && !typesIn(*top, at)) {
                announcements.push_back({!a.value.empty() ? a.value : !a.checkable ? std::string() : a.role == AccessRole::Toggle ? (a.checked ? locale.on : locale.off) : a.checked ? locale.chosen : std::string(), true});
                if (announcements.back().text.empty()) announcements.pop_back();
            }
            saidAt = keyOf(*top, at), saidValue = now;
        } else saidAt = {};
        for (Screen* s : order)
            for (size_t i = 0; i < s->nodes.size(); ++i) {
                const Node& d = s->doc.nodes[s->nodes[i].src];
                if (!d.live) continue;
                std::string text;
                if (s->nodes[i].visible) {
                    if (!d.label.empty()) expandText(*s, static_cast<i32>(i), host.text(d.label), text);
                    else textsIn(*s, static_cast<i32>(i), text);
                }
                const NodeKey key = keyOf(*s, static_cast<i32>(i));
                const auto was = std::find_if(s->said.begin(), s->said.end(), [&](const auto& e) { return e.first == key; });
                if (was == s->said.end()) {
                    if (!text.empty() && s->said.size() < 256) s->said.emplace_back(key, text), announcements.push_back({text, d.liveNow});
                } else if (was->second != text) {
                    was->second = text;
                    if (!text.empty()) announcements.push_back({text, d.liveNow});
                }
            }
    }
    static bool typesIn(const Screen& s, i32 at) { return s.editing == at; } // the reader's own key echo says the letters

    void stepFocus(Screen& s, int dir) {
        focusVisible = true;
        if (s.focus < 0 && s.lostFocus) s.focus = bringBack(s, std::exchange(s.lostFocus, {})); // its row had been scrolled away
        if (s.focus < 0 || !focusable(s, s.focus)) {
            s.focus = s.doc.firstFocus.empty() ? -1 : findByName(s, s.doc.firstFocus);
            for (size_t i = 0; i < s.nodes.size() && s.focus < 0; ++i)
                if (focusable(s, static_cast<i32>(i))) s.focus = static_cast<i32>(i);
            return;
        }
        const WidgetKind w = s.doc.nodes[s.nodes[static_cast<size_t>(s.focus)].src].widget;
        if (dir >= 2 && (w == WidgetKind::Slider || w == WidgetKind::Select)) {
            activate(s, s.focus, dir == 2 ? -1 : 1);
            return;
        }
        if (padHeld && padHeld == keyOf(s, s.focus)) { // a pad taken hold of with confirm
            const RNode& n = s.nodes[static_cast<size_t>(s.focus)];
            const Node& d = s.doc.nodes[n.src];
            const f32 x = padShare(s, n, d, 0), y = padShare(s, n, d, 1);
            setPad(s, s.focus, x + (dir == 2 ? -0.05f : dir == 3 ? 0.05f : 0.0f), y + (dir == 0 ? -0.05f : dir == 1 ? 0.05f : 0.0f));
            return;
        }
        const i32 next = neighbor(s, s.focus, dir);
        if (next >= 0) {
            s.focus = next;
            scrollIntoView(s, next);
        }
    }

    // ---- Typing

    void remember(const std::string& text, bool typing) { // before a change: what undo goes back to
        constexpr size_t kMostSteps = 100;
        if (typing && edit.typing && !edit.undo.empty() && time - edit.touched < 1.0) return; // one step with the letters before it
        if (edit.undo.size() >= kMostSteps) edit.undo.erase(edit.undo.begin());
        edit.undo.push_back({text, edit.caret, edit.anchor});
        edit.redo.clear();
        edit.typing = typing;
    }
    bool stepBack(std::string& text, std::vector<Edit::Step>& from, std::vector<Edit::Step>& to) {
        if (from.empty()) return false;
        to.push_back({text, edit.caret, edit.anchor});
        text = std::move(from.back().text);
        edit.caret = from.back().caret, edit.anchor = from.back().anchor;
        from.pop_back();
        edit.typing = false;
        return true;
    }

    // Takes the selection out
    bool eraseSelection(std::string& text) {
        const size_t from = std::min(edit.caret, edit.anchor), to = std::max(edit.caret, edit.anchor);
        if (from == to) return false;
        text.erase(from, to - from);
        edit.caret = edit.anchor = from;
        return true;
    }

    // Puts what the input takes of `added` in at the caret
    bool insertText(std::string& text, const std::string& added, const Node& d, InputType type, bool typing) {
        bool changed = false;
        const auto step = [&] {
            if (!std::exchange(changed, true)) remember(text, typing && edit.caret == edit.anchor);
        };
        if (added.empty()) return false;
        u32 count = utf8Length(text);
        for (size_t at = 0; at < added.size();) {
            size_t len = 1;
            while (at + len < added.size() && continues(added[at + len])) ++len;
            const u32 cp = characterAt(added, at);
            const size_t from = at;
            at += len;
            bool takes = cp >= 0x20 && cp != 0x7F;
            bool space = false;
            if (cp == '\n' && d.multiline) takes = true;
            else if (cp == '\n' || cp == '\t') takes = space = true; // a pasted line break becomes a space
            if (type == InputType::Integer || type == InputType::Number) {
                const size_t start = std::min(edit.caret, edit.anchor), end = std::max(edit.caret, edit.anchor);
                const size_t dot = text.find('.');
                const bool hasDot = dot != std::string::npos && !(dot >= start && dot < end);
                takes = (cp >= '0' && cp <= '9') || (cp == '-' && start == 0 && d.inputMin < 0.0f && (text.empty() || text[0] != '-' || end > 0)) ||
                        (cp == '.' && type == InputType::Number && !hasDot);
                space = false;
            }
            if (!takes) continue;
            const u32 selected = countCharacters(text.data() + std::min(edit.caret, edit.anchor), edit.caret > edit.anchor ? edit.caret - edit.anchor : edit.anchor - edit.caret);
            if (count - selected >= d.maxLength) break;
            step();
            eraseSelection(text);
            count = count - selected + 1;
            if (space) text.insert(edit.caret, 1, ' ');
            else text.insert(edit.caret, added, from, len);
            edit.caret += space ? 1 : len;
            edit.anchor = edit.caret;
        }
        return changed;
    }

    // Up and down in a multiline input: the caret keeps its column
    size_t lineStep(const RNode& n, const Node& d, const std::string& text, int dir) {
        if (!d.multiline) return dir < 0 ? 0 : text.size();
        f32 x = 0, y = 0, h = 0;
        caretPoint(n, d, countCharacters(text.data(), edit.caret), x, y, h);
        if (edit.wantX < 0.0f) edit.wantX = x;
        const f32 top = textTop(n, d);
        if (dir < 0 && y <= top + 0.5f) return 0;
        if (dir > 0 && y + h >= top + n.shaped.height - 0.5f) return text.size();
        return byteOf(text, glyphAt(n, d, edit.wantX, dir < 0 ? y - h * 0.25f : y + h * 1.25f));
    }
    size_t lineEdge(const RNode& n, const Node& d, const std::string& text, bool end) {
        const Shaped& sh = n.shaped;
        if (!d.multiline || sh.lines.empty()) return end ? text.size() : 0;
        const u32 glyph = countCharacters(text.data(), edit.caret);
        size_t at = 0;
        while (at + 1 < sh.lines.size() && sh.lines[at + 1].begin <= glyph) ++at;
        return byteOf(text, end ? lineLast(sh, at) : sh.lines[at].begin);
    }

    bool pressTextKey(const RNode& n, const Node& d, InputType type, std::string& text, const TextKey& key) {
        using Kind = TextKey::Kind;
        const size_t from = std::min(edit.caret, edit.anchor), to = std::max(edit.caret, edit.anchor);
        const bool selected = from != to, secret = type == InputType::Password;
        const auto move = [&](size_t at, bool keepColumn = false) {
            edit.caret = at;
            if (!key.select) edit.anchor = at;
            edit.typing = false;
            if (!keepColumn) edit.wantX = -1.0f;
            return false;
        };
        const auto cut = [&](size_t a, size_t b) {
            if (a == b) return false;
            remember(text, false);
            edit.anchor = a, edit.caret = b;
            return eraseSelection(text);
        };
        switch (key.kind) {
        case Kind::Left: return move(selected && !key.select ? from : key.word && !secret ? wordStart(text, edit.caret, true) : key.word ? 0 : previousCharacter(text, edit.caret));
        case Kind::Right: return move(selected && !key.select ? to : key.word && !secret ? wordEnd(text, edit.caret, true) : key.word ? text.size() : nextCharacter(text, edit.caret));
        case Kind::Up: return move(lineStep(n, d, text, -1), true);
        case Kind::Down: return move(lineStep(n, d, text, 1), true);
        case Kind::Home: return move(key.word ? 0 : lineEdge(n, d, text, false));
        case Kind::End: return move(key.word ? text.size() : lineEdge(n, d, text, true));
        case Kind::Backspace: return selected ? cut(from, to) : cut(key.word ? (secret ? 0 : wordStart(text, edit.caret, true)) : previousCharacter(text, edit.caret), edit.caret);
        case Kind::Delete: return selected ? cut(from, to) : cut(edit.caret, key.word ? (secret ? text.size() : wordEnd(text, edit.caret, true)) : nextCharacter(text, edit.caret));
        case Kind::SelectAll:
            edit.anchor = 0, edit.caret = text.size();
            edit.typing = false;
            return false;
        case Kind::Copy:
        case Kind::Cut:
            if (!selected || secret) return false;
            clipBuf.assign(text, from, to - from);
            host.setClipboard(clipBuf);
            return key.kind == Kind::Cut && cut(from, to);
        case Kind::Paste:
            clipBuf.clear();
            if (!host.clipboard(clipBuf)) return false;
            clipBuf.erase(std::remove(clipBuf.begin(), clipBuf.end(), '\r'), clipBuf.end());
            return insertText(text, clipBuf, d, type, false);
        case Kind::Undo: return stepBack(text, edit.undo, edit.redo);
        case Kind::Redo: return stepBack(text, edit.redo, edit.undo);
        }
        return false;
    }

    void editText(Screen& s, const FrameInput& in) {
        const i32 index = s.editing;
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        std::string* value = nullptr;
        if (n.visible && !n.disabled && d.widget == WidgetKind::TextInput) {
            startEdit(s);
            value = inputText(s, n, d, true);
        }
        if (!value) {
            s.editing = -1;
            return;
        }
        std::string& text = *value;
        const InputType type = inputTypeOf(s, n, d);
        edit.caret = onCharacter(text, edit.caret), edit.anchor = onCharacter(text, edit.anchor); // the game may have changed it
        bool changed = false, touched = false;
        static const std::string kNoText;
        const std::string& compose = in.composition ? *in.composition : kNoText;
        if (!compose.empty() && edit.compose.empty() && edit.caret != edit.anchor) {
            remember(text, false);
            changed |= eraseSelection(text);
        }
        touched |= compose != edit.compose || (!compose.empty() && in.compositionCaret != edit.composeCaret);
        if (compose != edit.compose) edit.compose.assign(compose);
        edit.composeCaret = in.compositionCaret;
        for (u32 i = 0; i < in.backspaces; ++i) changed |= pressTextKey(n, d, type, text, {TextKey::Kind::Backspace, false, false});
        if (in.text && !in.text->empty()) {
            clipBuf.clear();
            for (const char c : *in.text) // Enter comes on its own
                if (c != '\n' && c != '\r' && c != '\t') clipBuf += c;
            changed |= insertText(text, clipBuf, d, type, true);
        }
        for (u32 i = 0; i < in.textKeyCount && in.textKeys; ++i) {
            changed |= pressTextKey(n, d, type, text, in.textKeys[i]);
            touched = true;
        }
        const bool breaks = in.enter && d.multiline && (!d.enterSubmits || in.shift);
        if (breaks) changed |= insertText(text, "\n", d, type, false);
        if (changed) edit.wantX = -1.0f;
        if (changed || touched) edit.touched = time;
        if (changed) {
            Value v;
            f64 number = 0;
            if (resolve(s, n, d.field, v) && isNumber(v) && readNumber(text, number) && allowedText(text, d, type)) writeNumber(v, number);
            if (!d.inputAction.empty()) emit(s, index, d.inputAction, d.field);
        }
        if (in.enter && !breaks) {
            if (!allowedText(text, d, type)) return; // "on invalid" shows why
            emit(s, index, d.action.empty() ? "submit" : d.action, d.field);
            s.editing = -1;
        } else if (in.escape) {
            s.editing = -1;
        } else if (in.tab) {
            s.focus = index;
            tabFocus(s, in.tab);
        }
    }

    // After an atlas restart, shaped text holds glyph atlas coordinates that now belong to other glyphs: shape it again
    void syncAtlas() {
        if (atlas.rebuilds() == atlasRebuilds) return;
        atlasRebuilds = atlas.rebuilds();
        for (Screen& s : screens) {
            for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
            s.leaving.clear(); // their pictures are elsewhere now
        }
    }

    void reloadChanged() {
        const u64 tt = host.fileTime(kThemeFile);
        const bool themeChanged = tt != themeTime;
        if (themeChanged) {
            themeTime = tt;
            std::vector<std::string> errors;
            loadTheme(theme, host, &errors, usedVariants);
            for (const std::string& e : errors) warn("UI: " + e);
        }
        for (Screen& s : screens) {
            if (themeChanged || host.fileTime(s.path) != s.fileTime) {
                loadScreen(s);
                host.log(LogLevel::Info, "UI: loaded " + s.path + " (" + std::to_string(s.doc.nodes.size()) + " nodes)");
            }
        }
        atlas.reloadChanged();
    }
};

std::string bindingInputs(std::string_view kind, std::string_view keys, std::string_view mouse, std::string_view pad, bool gamepad) {
    const auto take = [](std::string_view list, const char* device, size_t most) {
        std::vector<std::string_view> words;
        for (size_t i = 0; i < list.size() && words.size() < most;) {
            size_t end = list.find_first_of(" \t", i);
            if (end == std::string_view::npos) end = list.size();
            std::string_view w = list.substr(i, end - i);
            if (w.size() > 1 && w[0] == '-') w.remove_prefix(1); // "-DPadDown": the negative side
            if (!w.empty() && w != "-") words.push_back(w);
            i = end + 1;
            const bool whole = w.ends_with("Stick") || w.ends_with("X") || w.ends_with("Y") || w == "DPad"; // one input for every direction
            if (whole && w.size() > 1) break;
        }
        if (words.size() == 4) std::swap(words[1], words[2]); // up down left right -> up left down right, as the keys lie
        std::string out;
        for (const std::string_view w : words) {
            if (!out.empty()) out += ' ';
            out += device;
            out += w;
        }
        return out;
    };
    const size_t most = kind == "Axis2" || kind == "Delta2" ? 4 : kind == "Axis" || kind == "Delta" ? 2 : 1;
    if (gamepad) return take(pad, "pad.", most);
    const std::string fromKeys = take(keys, "key.", most);
    return fromKeys.empty() ? take(mouse, "mouse.", 1) : fromKeys;
}

System::System(Host& host, const Binder& binder) : m(new Impl(host, binder)) {}
System::~System() { delete m; }

void System::reload() {
    m->atlas.setHost(&m->host);
    m->themeLoaded = false;
    m->ensureTheme();
    for (Screen& s : m->screens) m->loadScreen(s); // screens opened before (strings/atlases/theme changed)
}

void System::reloadTheme() {
    m->themeLoaded = false;
    m->ensureTheme();
    for (Screen& s : m->screens) m->loadScreen(s);
}

ScreenId System::openWorld(const std::string& uiPath) {
    const ScreenId id = open(uiPath, 0);
    m->find(id)->worldTemplate = true;
    return id;
}

ScreenId System::open(const std::string& uiPath, i32 layer) {
    Screen s;
    s.id = m->nextId++;
    s.layer = layer;
    s.path = uiPath;
    m->screens.push_back(std::move(s));
    m->loadScreen(m->screens.back());
    return m->screens.back().id;
}

void System::close(ScreenId screen) {
    if (Screen* s = m->find(screen)) {
        bool hides = false;
        for (const Node& d : s->doc.nodes) hides |= d.hasHide;
        if (hides && !s->nodes.empty()) { // draws on while the "on hide" looks run; input is locked
            s->closing = true;
            s->hover = s->pressed = s->focus = -1;
            s->editing = -1;
            return;
        }
    }
    m->screens.erase(std::remove_if(m->screens.begin(), m->screens.end(), [&](const Screen& s) { return s.id == screen; }),
                     m->screens.end());
}

bool System::isOpen(ScreenId screen) const {
    const Screen* s = m->find(screen);
    return s && !s->closing;
}
void System::closeAll() { m->screens.clear(), m->bakeMost = Impl::kMostBaked; }

void System::bind(ScreenId screen, Model viewModel) {
    if (Screen* s = m->find(screen)) {
        if (s->vm.data != viewModel.data || s->vm.type != viewModel.type) s->rebuild = true;
        s->vm = viewModel;
        s->bindingErrors.clear();
    }
}

void System::setSafeMargin(f32 share) { m->safeMargin = std::clamp(share, 0.0f, 0.2f); }
void System::setScale(f32 uiScale) { m->uiScale = std::clamp(uiScale, 0.25f, 4.0f); }
f32 System::scale() const { return m->uiScale; }

void System::update(const FrameInput& in, const Viewport& viewport, f64 dt) { update(&in, 1, viewport, dt); }

void System::setPlayer(ScreenId screen, i32 player, const Viewport* part) {
    Screen* s = m->find(screen);
    if (!s) return;
    s->player = player;
    s->hasPart = part != nullptr;
    if (part) s->part = *part;
}

void System::update(const FrameInput* players, u32 count, const Viewport& viewport, f64 dt) {
    const Clock::time_point began = Clock::now();
    static const FrameInput kNothing;
    if (!players || !count) players = &kNothing, count = 1;
    m->viewX = viewport.x;
    m->viewY = viewport.y;
    m->viewW = std::max(1.0f, viewport.width);
    m->viewH = std::max(1.0f, viewport.height);
    std::copy(viewport.safe, viewport.safe + 4, m->viewSafe);
    for (Screen& s : m->screens) m->placeOrigin(s);
    m->update(players, count, dt);
    if (isOpen(m->toastScreen) && (m->toastLeft -= dt) <= 0.0) close(m->toastScreen);
    if (!m->toasts.empty() && !m->find(m->toastScreen)) { // the one before is gone, its "on hide" look too
        const Impl::Toast next = m->toasts.front();
        m->toasts.erase(m->toasts.begin());
        m->toastScreen = open(next.path, next.layer);
        m->toastLeft = next.seconds;
        if (next.vm.data) bind(m->toastScreen, next.vm);
    }
    m->world.clear();
    m->panelCalls.clear();
    for (Screen& s : m->screens) // a screen of open() is on a panel only in the frames that put it there
        if (!s.worldTemplate) s.panel = false;
    m->announcements.clear();
    if (m->reader) m->announce();
    m->stats.updateMs = milliseconds(began);
}

const std::vector<Action>& System::actions() const { return m->actions; }
bool System::wantsMouse() const { return m->wantsMouse; }
bool System::wantsKeyboard() const { return m->wantsKeyboard; }
bool System::editingText(std::string& value, u32& maxLength) const { return m->editingValue(value, maxLength); }

void System::setCamera(const f32 viewProj[16]) { std::memcpy(m->viewProj, viewProj, sizeof(m->viewProj)); }

void System::drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, bool clampToEdges) {
    TagOptions options;
    options.clampToEdges = clampToEdges;
    m->world.push_back({templateScreen, x, y, z, viewModel, options});
}
void System::drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, const TagOptions& options) {
    m->world.push_back({templateScreen, x, y, z, viewModel, options});
}
void System::drawPanel(ScreenId screen, const Panel& panel, Model viewModel) {
    if (Screen* s = m->find(screen)) s->panel = true;
    m->panelCalls.push_back({screen, panel, viewModel});
}
const std::vector<PanelDraw>& System::panels() const { return m->panels; }
bool System::castRay(const f32 origin[3], const f32 direction[3], PanelHit& hit) const {
    hit = {};
    f32 x = 0, y = 0, t = 0;
    for (const PanelDraw& p : m->panels)
        if (p.panel.input && meetPanel(p, origin, direction, true, x, y, t) && (hit.screen == kNoScreen || t < hit.distance)) hit = {p.screen, x, y, t};
    return hit.screen != kNoScreen;
}
bool System::pixelRay(f32 x, f32 y, f32 origin[3], f32 direction[3]) const { return m->rayThrough(x, y, origin, direction); }
void System::setPanelFocus(ScreenId screen) { m->panelFocus = screen; }

const std::vector<Quad>& System::render() {
    const Clock::time_point began = Clock::now();
    std::vector<Screen*>& order = m->order;
    order.clear();
    for (Screen& s : m->screens) order.push_back(&s);
    sortByLayer(order, false);
    const f32 noClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
    for (Screen* s : order) // while the last frame's quads are still there: rows that went away fade from them
        if (s->hasLeave && !s->rebuild && !s->worldTemplate && !s->panel && !s->nodes.empty() && !m->rebind(*s)) m->rebuild(*s, true);
    // Panels and tags from far to near
    const auto depthOf = [&](const f32 at[3]) {
        f32 c[4];
        m->toClip(at, 1.0f, c);
        return c[3];
    };
    for (PanelCall& p : m->panelCalls) p.depth = depthOf(p.panel.center);
    for (WorldDraw& w : m->world) {
        const f32 at[3] = {w.x, w.y, w.z};
        w.depth = depthOf(at);
    }
    const auto farFirst = [](auto& list) { // mostly in order already, and few
        for (size_t i = 1; i < list.size(); ++i)
            for (size_t k = i; k > 0 && list[k].depth > list[k - 1].depth; --k) std::swap(list[k], list[k - 1]);
    };
    farFirst(m->panelCalls), farFirst(m->world);
    // An atlas that can't hold one frame restarts while quads are emitted (Atlas::image, glyph rebake); quads emitted before that point
    // at regions that now hold other pictures, so the frame is drawn once more against the fresh atlas. A working set that can't fit
    // would restart on every pass: again only with smaller pictures of what the runtime draws itself.
    for (int pass = 0;; ++pass) {
        m->baking = false;
        m->atlas.beginFrame();
        m->syncAtlas();
        const u32 rebuildsBefore = m->atlas.rebuilds();
        m->quadsWhole = false;
        m->quads.clear();
        m->quadBoxes.clear();
        m->masks.clear();
        m->maskBoxes.clear();
        size_t shown = 0;
        m->panels.resize(std::max(m->panels.size(), m->panelCalls.size()));
        for (const PanelCall& p : m->panelCalls) shown += m->drawPanel(p, m->panels[shown]) ? 1 : 0;
        m->panels.resize(shown);
        // Name tags first (below screen UI)
        for (const WorldDraw& w : m->world) {
            Screen* s = m->find(w.screen);
            if (!s || s->doc.nodes.empty()) continue;
            const TagOptions& tag = w.options;
            f32 opacity = std::clamp(tag.opacity, 0.0f, 1.0f);
            if (tag.fadeTo > 0.0f) opacity *= 1.0f - std::clamp((w.depth - tag.fadeFrom) / std::max(tag.fadeTo - tag.fadeFrom, 1e-3f), 0.0f, 1.0f);
            if (opacity <= 0.0f) continue;
            s->panel = false;
            const f32(&vp)[4][4] = m->viewProj;
            const f32 cx = w.x * vp[0][0] + w.y * vp[1][0] + w.z * vp[2][0] + vp[3][0];
            const f32 cy = w.x * vp[0][1] + w.y * vp[1][1] + w.z * vp[2][1] + vp[3][1];
            const f32 cw = w.x * vp[0][3] + w.y * vp[1][3] + w.z * vp[2][3] + vp[3][3];
            if (cw <= 1e-4f && !tag.clampToEdges) continue; // behind the camera
            f32 nx = cx / std::max(cw, 1e-4f), ny = cy / std::max(cw, 1e-4f);
            if (!tag.clampToEdges && (nx < -1.2f || nx > 1.2f || ny < -1.2f || ny > 1.2f)) continue;
            const bool onEdge = tag.clampToEdges && (cw <= 1e-4f || std::fabs(nx) > 0.95f || std::fabs(ny) > 0.95f);
            if (!s->locals.empty()) {
                m->setLocal(*s, "distance", std::fabs(w.depth));
                m->setLocal(*s, "onEdge", onEdge ? 1.0f : 0.0f);
                m->setLocal(*s, "edgeAngle", onEdge ? std::atan2(nx * m->viewW, ny * m->viewH) / kDegToRad : 0.0f);
            }
            if (tag.clampToEdges) {
                if (cw <= 1e-4f) { // behind: at the edge the way it is
                    const f32 out = 0.95f / std::max({std::fabs(nx), std::fabs(ny), 1e-3f});
                    nx *= out, ny *= out;
                }
                nx = std::clamp(nx, -0.95f, 0.95f);
                ny = std::clamp(ny, -0.95f, 0.95f);
            }
            const f32 px = m->viewX + (nx * 0.5f + 0.5f) * m->viewW, py = m->viewY + (0.5f - ny * 0.5f) * m->viewH;
            const Model keep = s->vm;
            s->vm = w.vm;
            const f32 bw = std::max(1.0f, s->doc.boardW), bh = std::max(1.0f, s->doc.boardH);
            const f32 k = std::min(m->viewW / 1920.0f, m->viewH / 1080.0f) * m->uiScale // scale relative to the reference screen
                          * (tag.fullSizeAt > 0.0f && w.depth > 1e-4f ? std::clamp(tag.fullSizeAt / w.depth, tag.minScale, std::max(tag.minScale, tag.maxScale)) : 1.0f);
            if (s->rebuild || !m->rebind(*s)) m->rebuild(*s);
            s->scale = k;
            s->rootW = bw;
            s->rootH = bh;
            s->mirrored = m->mirrored;
            m->layout(*s, bw, bh);
            s->originX = px - bw * 0.5f * k;
            s->originY = py - bh * 0.5f * k;
            Impl::mirror(*s);
            m->emitNode(*s, 0, opacity, noClip);
            Impl::mirror(*s);
            s->vm = keep; // nodes keep pointing at this draw's view model until the next draw rebinds them
        }
        for (Screen* s : order) {
            if (s->worldTemplate || s->panel || s->doc.nodes.empty()) continue;
            m->prepare(*s);
            const f32 part[4] = {s->part.x, s->part.y, s->part.x + s->part.width, s->part.y + s->part.height};
            const f32* clip = s->hasPart ? part : noClip;
            s->quadFrom = m->quads.size(), s->drawnBuild = s->builds;
            Impl::mirror(*s);
            if (s->nodes[0].visible) m->emitNode(*s, 0, 1.0f, clip);
            for (const Popup& p : s->popups) {
                if (p.node < 0 || !s->nodes[static_cast<size_t>(p.node)].visible) continue;
                const Node& pd = s->doc.nodes[p.src];
                if (pd.modal) { // over what is behind it, fading with it
                    const RNode& pn = s->nodes[static_cast<size_t>(p.node)];
                    const bool states = s->stateIndex[pn.src] >= 0;
                    const f32 share = states ? (1.0f - pn.mix[static_cast<int>(State::Show)]) * (1.0f - pn.mix[static_cast<int>(State::Hide)]) : 1.0f;
                    Quad q;
                    q.rect[0] = s->originX, q.rect[1] = s->originY, q.rect[2] = s->rootW * s->scale, q.rect[3] = s->rootH * s->scale;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    q.color0 = withAlpha(m->theme.color(pd.shade, 0u), share);
                    if (q.color0 >> 24) m->quads.push_back(q), m->quadBoxes.push_back(static_cast<u32>(p.node));
                }
                m->emitNode(*s, p.node, 1.0f, clip);
            }
            if (s->tip >= 0 && s->nodes[static_cast<size_t>(s->tip)].visible) m->emitNode(*s, s->tip, 1.0f, clip);
            Impl::mirror(*s);
            s->quadTo = m->quads.size();
        }
        m->emitCarried();
        if (m->atlas.rebuilds() == rebuildsBefore) break;
        if (pass == 0) continue;
        if (!m->baking || m->bakeMost <= Impl::kLeastBaked) break;
        m->bakeMost = std::max(Impl::kLeastBaked, m->bakeMost * 0.5f);
    }
    if (!m->masks.empty()) { // the masks go first: number n is quads[n - 1]
        m->quads.insert(m->quads.begin(), m->masks.begin(), m->masks.end());
        m->quadBoxes.insert(m->quadBoxes.begin(), m->maskBoxes.begin(), m->maskBoxes.end());
        for (Screen* s : order) s->quadFrom += m->masks.size(), s->quadTo += m->masks.size();
    }
    if (m->vision != ColorVision::Normal) { // neighbors mostly share their colors
        u32 last[2] = {0, 0};
        const auto see = [&](u32& c) {
            if (c != last[0]) last[0] = c, last[1] = m->assists ? assistColorVision(c, m->vision) : simulateColorVision(c, m->vision);
            c = last[1];
        };
        for (Quad& q : m->quads) see(q.color0), see(q.color1), see(q.strokeColor);
        for (PanelDraw& p : m->panels)
            for (Quad& q : p.quads) see(q.color0), see(q.color1), see(q.strokeColor);
    }
    m->quadsWhole = m->vision == ColorVision::Normal; // a row that leaves is drawn from them
    m->lastQuadCount = static_cast<u32>(m->quads.size());
    FrameStats& t = m->stats;
    t.screens = t.nodes = t.visibleNodes = 0;
    for (const Screen* s : order) {
        if (s->worldTemplate && !s->panel) continue;
        ++t.screens, t.nodes += static_cast<u32>(s->nodes.size());
        for (const RNode& n : s->nodes) t.visibleNodes += n.visible;
    }
    t.quads = m->lastQuadCount, t.masks = static_cast<u32>(m->masks.size()), t.panels = static_cast<u32>(m->panels.size());
    for (const PanelDraw& p : m->panels) t.quads += static_cast<u32>(p.quads.size());
    t.rebuilds = std::exchange(m->rebuildsNow, 0u), t.textsShaped = std::exchange(m->shapedNow, 0u);
    t.atlasRestarts = m->atlas.rebuilds();
    t.glyphAtlas = m->atlas.used(AtlasKind::Glyphs), t.imageAtlas = m->atlas.used(AtlasKind::Images);
    t.renderMs = milliseconds(began);
    return m->quads;
}

void System::layout(const Viewport& viewport) {
    m->viewX = viewport.x;
    m->viewY = viewport.y;
    m->viewW = std::max(1.0f, viewport.width);
    m->viewH = std::max(1.0f, viewport.height);
    std::copy(viewport.safe, viewport.safe + 4, m->viewSafe);
    for (Screen& s : m->screens) {
        if (s.worldTemplate || s.doc.nodes.empty()) continue;
        m->prepare(s);
    }
}

std::vector<ScreenId> System::screens() const {
    std::vector<ScreenId> out;
    for (const Screen& s : m->screens) out.push_back(s.id);
    return out;
}

Model System::model(ScreenId screen) const {
    const Screen* s = m->find(screen);
    return s ? s->vm : Model{};
}

ScreenInfo System::info(ScreenId screen) const {
    ScreenInfo out;
    if (Screen* s = m->find(screen)) {
        out.path = s->path;
        out.nodes = static_cast<u32>(s->nodes.size());
        for (const RNode& n : s->nodes) out.visibleNodes += n.visible ? 1u : 0u;
        out.errors = s->doc.errors;
        out.errors.insert(out.errors.end(), s->bindingErrors.begin(), s->bindingErrors.end());
        out.exported = s->doc.exported;
        out.originX = s->originX;
        out.originY = s->originY;
        out.scale = s->scale;
        if (s->focus >= 0 && s->focus < static_cast<i32>(s->nodes.size())) out.focus = s->doc.nodes[s->nodes[static_cast<size_t>(s->focus)].src].name;
    }
    return out;
}

std::vector<NodeBox> System::boxes(ScreenId screen) const {
    std::vector<NodeBox> out;
    if (Screen* s = m->find(screen))
        for (const RNode& n : s->nodes) {
            const Node& d = s->doc.nodes[n.src];
            const bool text = d.kind == NodeKind::Text;
            const Rect in = Impl::textBox(n, d); // on its side for vertical writing
            const bool overflow = text && n.visible && (n.shaped.truncated || (n.shaped.width > in.w + 0.5f && !d.squeeze) || n.shaped.height > in.h + 0.5f);
            NodeBox b{d.name, d.id, Impl::shownX(*s, s->nodes, static_cast<i32>(out.size())), n.rect.y, n.rect.w, n.rect.h, d.depth, n.visible, text, n.src, overflow};
            if (text)
                for (const TextRun& r : n.shaped.runs) b.fontSize = b.fontSize > 0.0f ? std::min(b.fontSize, r.size) : r.size;
            b.disabled = n.disabled || (n.parent >= 0 && out[static_cast<size_t>(n.parent)].disabled); // parents come first
            out.push_back(std::move(b));
        }
    return out;
}

const FrameStats& System::stats() const { return m->stats; }

std::vector<std::pair<std::string, std::string>> System::inspect(ScreenId screen, u32 box) const {
    std::vector<std::pair<std::string, std::string>> out;
    Screen* s = m->find(screen);
    if (!s || box >= s->nodes.size()) return out;
    const RNode& n = s->nodes[box];
    const Node& d = s->doc.nodes[n.src];
    const auto written = [](f32 v) {
        char text[32];
        std::snprintf(text, sizeof(text), "%g", std::round(static_cast<f64>(v) * 100.0) / 100.0);
        return std::string(text);
    };
    const auto add = [&](std::string what, std::string value) { out.emplace_back(std::move(what), std::move(value)); };
    const auto nameOf = [&](i32 i) { return s->doc.nodes[s->nodes[static_cast<size_t>(i)].src].name; };

    if (!n.visible) { // the outermost one that isn't there takes the others along
        i32 top = static_cast<i32>(box);
        for (i32 p = n.parent; p >= 0; p = s->nodes[static_cast<size_t>(p)].parent)
            if (!s->nodes[static_cast<size_t>(p)].visible) top = p;
        const RNode& tn = s->nodes[static_cast<size_t>(top)];
        const Node& td = s->doc.nodes[tn.src];
        std::string why = td.hidden                            ? "hidden"
                          : s->isTip[tn.src]                   ? (td.popup ? "a popup that isn't open" : "only shown as a tooltip or popup")
                          : !td.visibleField.empty()           ? "visible " + td.visibleField
                          : td.hasVisibleWhen                  ? "visible {" + td.visibleWhen.field + "} ..."
                                                               : "nothing shows it";
        add("hidden", top == static_cast<i32>(box) ? why : nameOf(top) + ": " + why);
    }
    static constexpr const char* kModes[] = {"", "hug ", "fill "};
    add("size", kModes[static_cast<size_t>(d.wMode)] + written(n.rect.w) + " x " + kModes[static_cast<size_t>(d.hMode)] + written(n.rect.h));
    add("place", written(n.rect.x) + ", " + written(n.rect.y) + (n.parent >= 0 && s->doc.nodes[s->nodes[static_cast<size_t>(n.parent)].src].layout != LayoutKind::None && !d.absolute ? " by the layout of " + nameOf(n.parent) : std::string()));
    if (n.listIndex >= 0) add("row", std::to_string(n.listIndex));
    std::string states;
    static constexpr const char* kStates[] = {"", "hover", "pressed", "focus", "disabled", "checked", "show", "hide", "dragged", "drop", "when 1", "when 2", "when 3", "when 4", "invalid"};
    static_assert(std::size(kStates) == static_cast<size_t>(State::Count));
    if (s->stateIndex[n.src] >= 0)
        for (size_t i = 1; i < static_cast<size_t>(State::Count); ++i)
            if (n.mix[i] > 0.0f) states += (states.empty() ? "" : ", ") + std::string(kStates[i]) + (n.mix[i] < 1.0f ? " " + written(n.mix[i] * 100.0f) + "%" : "");
    if (!states.empty()) add("state", states);
    if (n.disabled) add("disabled", d.disabledField.empty() ? "yes" : d.disabledField);
    if (s->focus == static_cast<i32>(box)) add("focus", "yes");
    if (!n.playing.empty()) add("animation", n.playing + " at " + written(n.animTime) + " s");
    if (d.widget == WidgetKind::Scroll) add("scroll", written(n.scroll) + " of " + written(std::max(0.0f, n.contentExtent - (d.scrollHorizontal ? n.rect.w : n.rect.h))));
    if (d.kind == NodeKind::Text) {
        add("text", n.text);
        if (n.shaped.truncated) add("cut", "not all of the text fits");
        std::string sizes;
        for (const TextRun& r : n.shaped.runs)
            if (const std::string size = written(r.size); sizes.find(size) == std::string::npos) sizes += (sizes.empty() ? "" : ", ") + size;
        if (!sizes.empty()) add("letters", sizes);
    }
    // Every field it reads
    std::vector<std::string> fields;
    const auto field = [&](std::string path) {
        if (!path.empty() && path[0] == '!') path.erase(0, 1);
        if (!path.empty() && std::find(fields.begin(), fields.end(), path) == fields.end()) fields.push_back(std::move(path));
    };
    for (const std::string* f : {&d.visibleField, &d.disabledField, &d.widthRatioField, &d.colorField, &d.scaleField, &d.offsetXField, &d.offsetYField, &d.opacityField, &d.brightnessField,
                                 &d.gradientField, &d.fontSizeField, &d.outlineField, &d.outlineColorField, &d.squeezeField, &d.skewField, &d.turnField, &d.sweepField, &d.imageField,
                                 &d.field, &d.fieldY, &d.pageField, &d.indentField, &d.dragField, &d.view.sortField, &d.view.sortDownField, &d.view.sameField, &d.view.searchField})
        field(*f);
    if (d.hasVisibleWhen) field(d.visibleWhen.field);
    for (const WhenRule& w : d.whens) field(w.field);
    field(d.pick.field);
    const std::string& content = d.textKey.empty() ? d.textContent : m->host.text(d.textKey);
    for (size_t at = content.find('{'); at != std::string::npos; at = content.find('{', at + 1)) {
        const size_t end = content.find_first_of("}:|", at);
        if (end == std::string::npos) break;
        field(content.substr(at + 1, end - at - 1));
    }
    for (const std::string& path : fields) {
        Value v;
        std::string value = "not there";
        if (m->resolve(*s, n, path, v)) {
            value.clear();
            if (v.kind == ValueKind::Array) value = std::to_string(v.count) + " places";
            else appendValue(value, v, {}, m->binder, m->locale);
        }
        add("field " + path, value);
    }
    return out;
}

void System::setPreviewAnimation(ScreenId screen, i32 node, const std::string& animation, f32 seconds) {
    Screen* s = m->find(screen);
    if (!s) return;
    s->previewAnimNode = node;
    s->previewAnim = animation;
    s->previewAnimTime = seconds;
}

void System::setDraft(ScreenId screen, const std::string* text) {
    Screen* s = m->find(screen);
    if (!s) return;
    s->hasDraft = text != nullptr;
    s->draft = text ? *text : std::string();
    m->loadScreen(*s);
}

void System::setPreviewState(ScreenId screen, i32 node, State state) {
    if (Screen* s = m->find(screen)) {
        s->previewNode = node;
        s->previewState = state;
    }
}

void System::moveFocus(ScreenId screen, int direction) {
    Screen* s = m->find(screen);
    if (!s) return;
    m->refresh(*s);
    m->stepFocus(*s, direction);
}

FocusMap System::focusMap(ScreenId screen) {
    FocusMap map;
    Screen* s = m->find(screen);
    if (!s) return map;
    m->refresh(*s);
    map.navigation = s->doc.navigation;
    std::vector<i32> stopOf(s->nodes.size(), -1), nodeOf;
    for (size_t i = 0; i < s->nodes.size(); ++i) {
        if (!m->focusable(*s, static_cast<i32>(i))) continue;
        const RNode& n = s->nodes[i];
        const Node& d = s->doc.nodes[n.src];
        stopOf[i] = static_cast<i32>(map.stops.size());
        nodeOf.push_back(static_cast<i32>(i));
        FocusStop stop;
        stop.name = d.name;
        stop.node = n.src;
        stop.listIndex = n.listIndex;
        stop.x = Impl::shownX(*s, s->nodes, static_cast<i32>(i)), stop.y = n.rect.y, stop.w = n.rect.w, stop.h = n.rect.h;
        stop.adjusts = d.widget == WidgetKind::Slider || d.widget == WidgetKind::Select;
        map.stops.push_back(std::move(stop));
    }
    if (map.stops.empty()) return map;
    for (size_t i = 0; i < map.stops.size(); ++i)
        for (int dir = 0; dir < 4; ++dir) {
            if (dir >= 2 && map.stops[i].adjusts) continue;
            const i32 to = m->neighbor(*s, nodeOf[i], s->nodes[static_cast<size_t>(nodeOf[i])].flipped && dir >= 2 ? dir ^ 1 : dir);
            map.stops[i].next[dir] = to < 0 ? -1 : stopOf[static_cast<size_t>(to)];
        }
    const i32 named = s->doc.firstFocus.empty() ? -1 : m->findByName(*s, s->doc.firstFocus); // stepFocus starts the same way
    map.first = named < 0 ? 0 : stopOf[static_cast<size_t>(named)];

    std::vector<i32> open = {map.first};
    map.stops[static_cast<size_t>(map.first)].reached = map.stops[static_cast<size_t>(map.first)].returns = true;
    while (!open.empty()) {
        const FocusStop& at = map.stops[static_cast<size_t>(open.back())];
        open.pop_back();
        for (const i32 to : at.next)
            if (to >= 0 && !map.stops[static_cast<size_t>(to)].reached) {
                map.stops[static_cast<size_t>(to)].reached = true;
                open.push_back(to);
            }
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (FocusStop& stop : map.stops)
            for (const i32 to : stop.next)
                if (!stop.returns && to >= 0 && map.stops[static_cast<size_t>(to)].returns) stop.returns = changed = true;
    }

    if (!map.navigation) return map;
    const auto exists = [&](const std::string& name) {
        return std::any_of(s->doc.nodes.begin(), s->doc.nodes.end(), [&](const Node& n) { return n.name == name; });
    };
    if (!s->doc.firstFocus.empty() && !exists(s->doc.firstFocus)) map.problems.push_back("firstFocus " + s->doc.firstFocus + ": no node has this name");
    static const char* const kLines[4] = {"focusUp ", "focusDown ", "focusLeft ", "focusRight "};
    for (const Node& n : s->doc.nodes)
        for (int dir = 0; dir < 4; ++dir)
            if (!n.focusNext[dir].empty() && !exists(n.focusNext[dir])) map.problems.push_back(n.name + ": " + kLines[dir] + n.focusNext[dir] + ": no node has this name");
    for (const FocusStop& stop : map.stops) {
        const std::string label = stop.listIndex < 0 ? stop.name : stop.name + "[" + std::to_string(stop.listIndex) + "]";
        if (!stop.reached) map.problems.push_back(label + ": a gamepad can't reach it; lead to it with a focusUp, focusDown, focusLeft or focusRight line");
        else if (!stop.returns) map.problems.push_back(label + ": a gamepad can't leave it; add a focusUp, focusDown, focusLeft or focusRight line");
    }
    return map;
}

void System::setTextScale(f32 scale) {
    scale = std::clamp(scale, 0.5f, 3.0f);
    if (scale == m->textScale) return;
    m->textScale = scale;
    for (Screen& s : m->screens)
        for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
}
f32 System::textScale() const { return m->textScale; }
void System::setReducedMotion(bool on) { m->calm = on; }
bool System::reducedMotion() const { return m->calm; }
void System::setMirrored(bool on) {
    if (on == m->mirrored) return;
    m->mirrored = on;
    for (Screen& s : m->screens) s.rebuild = true;
}
bool System::mirrored() const { return m->mirrored; }
void System::setThemeVariants(const std::vector<std::string>& names) {
    m->variants = names;
    std::vector<std::string> used = names;
    if (m->highContrast) used.push_back("contrast");
    if (used == m->usedVariants) return;
    m->usedVariants = std::move(used);
    if (m->themeLoaded) reloadTheme();
}
void System::setHighContrast(bool on) {
    m->highContrast = on;
    setThemeVariants(std::vector<std::string>(m->variants));
}
bool System::highContrast() const { return m->highContrast; }
void System::setColorVision(ColorVision vision, bool assist) { m->vision = vision, m->assists = assist; }

void System::setScreenReader(bool on) {
    m->reader = on;
    m->saidAt = {};
    for (Screen& s : m->screens) s.said.clear();
    m->announcements.clear();
}
const std::vector<Announcement>& System::announcements() const { return m->announcements; }
std::vector<AccessNode> System::accessTree(ScreenId screen) {
    std::vector<AccessNode> out;
    Screen* s = m->find(screen);
    if (!s) return out;
    m->refresh(*s);
    if (s->nodes.empty()) return out;
    m->accessIn(*s, 0, -1, out);
    for (const Popup& p : s->popups)
        if (p.node > 0 && std::none_of(out.begin(), out.end(), [&](const AccessNode& a) { return a.id == static_cast<u32>(p.node); })) m->accessIn(*s, p.node, -1, out);
    return out;
}
std::string System::spoken(const AccessNode& node) const { return m->spoken(node); }
bool System::perform(ScreenId screen, u32 id, AccessAction action, const std::string& text) {
    Screen* s = m->find(screen);
    if (s) m->refresh(*s);
    const i32 i = static_cast<i32>(id);
    if (!s || id >= s->nodes.size() || !m->focusable(*s, i)) return false;
    const Node& d = s->doc.nodes[s->nodes[id].src];
    switch (action) {
    case AccessAction::Focus:
        s->focus = i;
        m->focusVisible = true;
        m->scrollIntoView(*s, i, true);
        return true;
    case AccessAction::Press: return m->activate(*s, i), true;
    case AccessAction::Increase:
    case AccessAction::Decrease:
        if (d.widget != WidgetKind::Slider && d.widget != WidgetKind::Select) return false;
        return m->activate(*s, i, action == AccessAction::Increase ? 1 : -1), true;
    case AccessAction::SetText: {
        Value v;
        if (d.widget != WidgetKind::TextInput || !m->resolve(*s, s->nodes[id], d.field, v) || (v.kind != ValueKind::String && !Impl::isNumber(v))) return false;
        if (!allowedText(text, d, m->inputTypeOf(*s, s->nodes[id], d)) || (d.maxLength > 0 && countCharacters(text.data(), text.size()) > static_cast<u32>(d.maxLength))) return false;
        f64 number = 0.0;
        if (v.kind == ValueKind::String) *static_cast<std::string*>(v.data) = text;
        else if (readNumber(text, number)) writeNumber(v, number);
        else return false;
        if (s->editing == i) m->edit.at = {};
        m->emit(*s, i, d.action.empty() ? "changed" : d.action, d.field);
        return true;
    }
    }
    return false;
}

void System::setLocale(const Locale& locale) { m->locale = locale; }
const Locale& System::locale() const { return m->locale; }

void System::setFocusVisible(bool always) { m->focusAlways = always; }
u32 System::quadCount() const { return m->lastQuadCount; }
const std::vector<u32>& System::quadBoxes() const { return m->quadBoxes; }

// "name#k": the k-th (from 0) node of that name, for list items that share their template's name
static std::string_view numbered(const std::string& name, size_t& k) {
    const size_t hash = name.rfind('#');
    if (hash == std::string::npos || hash + 1 >= name.size()) return name;
    k = static_cast<size_t>(std::strtoul(name.c_str() + hash + 1, nullptr, 10));
    return std::string_view(name).substr(0, hash);
}

std::string System::textOf(ScreenId screen, const std::string& nodeName) const {
    const Screen* s = m->find(screen);
    size_t k = 0;
    const std::string_view name = numbered(nodeName, k);
    for (size_t i = 0; s && i < s->nodes.size(); ++i)
        if (s->doc.nodes[s->nodes[i].src].name == name && k-- == 0) return s->nodes[i].text;
    return {};
}

bool System::scrollTo(ScreenId screen, const std::string& nodeName, bool smooth) {
    Screen* s = m->find(screen);
    if (!s) return false;
    m->refresh(*s);
    size_t k = 0;
    const std::string_view name = numbered(nodeName, k);
    i32 found = -1;
    size_t skip = k;
    for (size_t i = 0; i < s->nodes.size() && found < 0; ++i) {
        const RNode& n = s->nodes[i];
        if (s->doc.nodes[n.src].name != name) continue;
        i32 list = n.parent;
        while (list >= 0 && s->doc.nodes[s->nodes[static_cast<size_t>(list)].src].widget != WidgetKind::List) list = s->nodes[static_cast<size_t>(list)].parent;
        const bool row = list >= 0 && s->isVirtual[s->nodes[static_cast<size_t>(list)].src]; // its rows start at another number
        if (row ? n.listIndex == static_cast<i32>(k) : skip-- == 0) found = static_cast<i32>(i);
        else if (row) skip = k;
    }
    for (u32 i = 0; i < s->doc.nodes.size() && found < 0; ++i)
        if (s->doc.nodes[i].name == name) found = m->bringBack(*s, {s->id, i, static_cast<i32>(k)});
    if (found < 0) return false;
    m->scrollIntoView(*s, found, smooth);
    return true;
}

bool System::typing(ScreenId screen, const std::string& nodeName) const {
    const Screen* s = m->find(screen);
    for (size_t i = 0; s && i < s->nodes.size(); ++i)
        if (const Node& d = s->doc.nodes[s->nodes[i].src]; d.name == nodeName && d.typeSpeed > 0.0f) return s->nodes[i].visible && !s->nodes[i].typeDone;
    return false;
}
bool System::finishTyping(ScreenId screen, const std::string& nodeName) {
    Screen* s = m->find(screen);
    for (size_t i = 0; s && i < s->nodes.size(); ++i) {
        const Node& d = s->doc.nodes[s->nodes[i].src];
        if (d.name != nodeName || d.typeSpeed <= 0.0f) continue;
        if (s->nodes[i].typeDone || !s->nodes[i].visible) return false;
        s->nodes[i].typeTime = 1e9f; // the next update sees that it is over and fires its action
        return true;
    }
    return false;
}

bool System::openPopup(ScreenId screen, const std::string& frame, const std::string& byNode) {
    Screen* s = m->find(screen);
    if (!s) return false;
    m->refresh(*s);
    const i32 src = m->docNode(*s, frame);
    if (src < 0 || !s->isTip[static_cast<size_t>(src)]) return false;
    i32 owner = -1;
    if (!byNode.empty()) {
        size_t skip = 0;
        const std::string_view name = numbered(byNode, skip);
        for (size_t i = 0; i < s->nodes.size() && owner < 0; ++i)
            if (s->doc.nodes[s->nodes[i].src].name == name && skip-- == 0) owner = static_cast<i32>(i);
        if (owner < 0) return false;
    }
    const NodeKey by = owner >= 0 ? Impl::keyOf(*s, owner) : NodeKey{};
    for (const Popup& p : s->popups)
        if (p.src == static_cast<u32>(src) && p.owner == by && !p.leaving) return true; // shows already
    m->openPopup(*s, owner, static_cast<u32>(src), owner < 0 ? PopupSide::Center : PopupSide::Below, 0.0f, 0.0f);
    return true;
}
void System::closePopup(ScreenId screen, bool all) {
    if (Screen* s = m->find(screen)) m->closeTop(*s, all);
}
std::string System::openedPopup(ScreenId screen) const {
    const Screen* s = m->find(screen);
    const Popup* p = s ? m->topPopup(*s) : nullptr;
    return p ? s->doc.nodes[p->src].name : std::string();
}
void System::toast(const std::string& uiPath, f64 seconds, Model viewModel, i32 layer) { m->toasts.push_back({uiPath, seconds, viewModel, layer}); }

void System::setPreviewPopup(ScreenId screen, i32 node) {
    Screen* s = m->find(screen);
    if (!s) return;
    m->refresh(*s);
    while (node >= 0 && static_cast<size_t>(node) < s->doc.nodes.size() && !s->isTip[static_cast<size_t>(node)]) node = s->doc.nodes[static_cast<size_t>(node)].parent;
    if (node >= 0 && static_cast<size_t>(node) >= s->doc.nodes.size()) node = -1;
    bool there = false;
    for (size_t p = s->popups.size(); p-- > 0;) {
        if (!s->popups[p].preview) continue;
        if (static_cast<i32>(s->popups[p].src) == node) there = true;
        else s->popups.erase(s->popups.begin() + static_cast<std::ptrdiff_t>(p));
    }
    if (node < 0 || there) return;
    const Node& frame = s->doc.nodes[static_cast<size_t>(node)];
    i32 owner = -1;
    for (size_t i = 0; i < s->nodes.size() && owner < 0; ++i)
        if (s->doc.nodes[s->nodes[i].src].opens == frame.name && s->nodes[i].visible) owner = static_cast<i32>(i);
    PopupSide side = owner >= 0 ? s->doc.nodes[s->nodes[static_cast<size_t>(owner)].src].opensAt : PopupSide::Center;
    if (side == PopupSide::Pointer) side = PopupSide::Below;
    m->openPopup(*s, owner, static_cast<u32>(node), side, 0.0f, 0.0f);
    if (!s->popups.empty()) s->popups.back().preview = true, s->popups.back().focuses = false;
}

u32 hsvToRgba(f32 hue, f32 saturation, f32 value, f32 alpha) {
    const f32 h = std::fmod(std::fmod(hue, 360.0f) + 360.0f, 360.0f) / 60.0f, s = std::clamp(saturation, 0.0f, 1.0f), v = std::clamp(value, 0.0f, 1.0f);
    const auto part = [&](f32 n) {
        const f32 k = std::fmod(n + h, 6.0f);
        return static_cast<u8>(std::lround((v - v * s * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f)) * 255.0f));
    };
    return rgba(part(5.0f), part(3.0f), part(1.0f), static_cast<u8>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)));
}
void rgbaToHsv(u32 color, f32& hue, f32& saturation, f32& value) {
    const f32 r = static_cast<f32>(color & 0xFF) / 255.0f, g = static_cast<f32>((color >> 8) & 0xFF) / 255.0f, b = static_cast<f32>((color >> 16) & 0xFF) / 255.0f;
    const f32 most = std::max({r, g, b}), span = most - std::min({r, g, b});
    value = most;
    saturation = most > 0.0f ? span / most : 0.0f;
    if (span <= 0.0f) return; // grey: the hue stays what it was
    hue = 60.0f * (most == r ? std::fmod((g - b) / span + 6.0f, 6.0f) : most == g ? (b - r) / span + 2.0f : (r - g) / span + 4.0f);
}

bool System::local(ScreenId screen, const std::string& name, Value& out) {
    if (Screen* s = m->find(screen))
        for (LocalState& l : s->locals)
            if (l.name == name) return out = l.value(), true;
    return false;
}
void System::trigger(ScreenId screen, const std::string& action) {
    if (Screen* s = m->find(screen)) s->triggers.push_back(action);
}
std::string System::machineState(ScreenId screen, const std::string& machine) const {
    if (const Screen* s = m->find(screen))
        for (size_t i = 0; i < s->machines.size(); ++i)
            if (s->doc.machines[i].name == machine) return s->machines[i].state;
    return {};
}

bool System::textCaret(f32 rect[4]) const {
    for (Screen& s : m->screens) {
        if (s.editing < 0 || static_cast<size_t>(s.editing) >= s.nodes.size() || !(m->edit.at == Impl::keyOf(s, s.editing))) continue;
        const RNode& n = s.nodes[static_cast<size_t>(s.editing)];
        f32 x = 0, y = 0, h = 0;
        Impl::caretPoint(n, s.doc.nodes[n.src], m->edit.caretGlyph, x, y, h);
        x += Impl::shownX(s, s.nodes, s.editing) - n.rect.x;
        rect[0] = s.originX + (x - m->edit.scrollX) * s.scale, rect[1] = s.originY + (y - m->edit.scrollY) * s.scale;
        rect[2] = std::max(1.0f, 2.0f * s.scale), rect[3] = h * s.scale;
        return true;
    }
    return false;
}

bool System::press(ScreenId screen, const std::string& nodeName) {
    Screen* s = m->find(screen);
    if (!s) return false;
    m->refresh(*s);
    size_t skip = 0;
    const std::string_view name = numbered(nodeName, skip);
    for (size_t i = 0; i < s->nodes.size(); ++i)
        if (s->doc.nodes[s->nodes[i].src].name == name && m->focusable(*s, static_cast<i32>(i)) && skip-- == 0) {
            m->activate(*s, static_cast<i32>(i));
            return true;
        }
    return false;
}

bool System::pressAny(const std::string& nodeName) {
    std::vector<Screen*> order;
    for (Screen& s : m->screens)
        if (!s.worldTemplate) order.push_back(&s);
    sortByLayer(order, true);
    for (Screen* s : order)
        if (press(s->id, nodeName)) return true;
    return false;
}

bool System::focusText(ScreenId screen, const std::string& nodeName) {
    Screen* s = m->find(screen);
    if (!s) return false;
    m->refresh(*s);
    for (size_t i = 0; i < s->nodes.size(); ++i) {
        const Node& d = s->doc.nodes[s->nodes[i].src];
        if (d.name != nodeName || d.widget != WidgetKind::TextInput || !m->focusable(*s, static_cast<i32>(i))) continue;
        s->focus = s->editing = static_cast<i32>(i);
        return true;
    }
    return false;
}

bool System::editingText() const {
    for (const Screen& s : m->screens)
        if (s.editing >= 0) return true;
    return false;
}

} // namespace mkui
