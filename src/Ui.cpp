#include "mkui/Ui.h"

#include "mkui/Atlas.h"
#include "mkui/Document.h"
#include "mkui/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string_view>
#include <utility>

namespace mkui {
namespace {

constexpr f64 kReloadSeconds = 0.25;
constexpr f32 kScrollStep = 60.0f;   // one wheel notch (logical units)
constexpr f32 kDragStart = 10.0f;    // a finger moving this far (logical units) along a scroll area starts scrolling it
constexpr f32 kTouchHold = 0.35f;    // a finger resting this long (seconds) on a "drag" node inside a scroll area picks it up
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
    std::vector<f32> propMix; // [property * State::Count + state]: only for nodes with per-property transitions
    std::string text; // text with bindings resolved
    bool placeholder = false; // the text input is empty and shows placeholder text
    Shaped shaped;
    f32 shapedWidth = -2.0f; // lines were broken at this width
    std::string shapedText;
    f32 shapedSize = 0.0f; // font size from fontSizeField when shaped (0 = the node's)
    f32 scroll = 0.0f, contentExtent = 0.0f;
    bool draggable = false; // "drag" and its field holds
    u32 virtualFirst = 0, virtualTotal = 0; // a "virtual" list: the item its first row shows, and how many items there are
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

struct RowWindow { // the rows a "virtual" list has now
    u32 src = 0;
    i32 listIndex = -1; // of the list node itself (a list in a list row)
    u32 first = 0, count = 0;
};

struct Screen {
    ScreenId id = kNoScreen;
    i32 layer = 0;
    bool worldTemplate = false;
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
    bool rebuild = true;
    std::vector<std::string> bindingErrors;
    i32 focus = -1, hover = -1, pressed = -1;
    i32 editing = -1; // text input node being typed into
    f32 rootW = 1920, rootH = 1080, scale = 1, originX = 0, originY = 0;
};

struct WorldDraw {
    ScreenId screen;
    f32 x, y, z;
    Model vm;
    bool clamp;
};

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

// Appends v with thousands separators
void appendThousands(std::string& out, i64 v) {
    char digits[32];
    const int n = std::snprintf(digits, sizeof(digits), "%lld", static_cast<long long>(v < 0 ? -v : v));
    if (v < 0) out += '-';
    for (int i = 0; i < n; ++i) {
        if (i > 0 && (n - i) % 3 == 0) out += ',';
        out += digits[i];
    }
}

// Formats: none, n (thousands), n1/f1 (decimal places), time (min:sec), pct (0..1 → %). Appends without temporary strings
void appendValue(std::string& out, const Value& v, std::string_view spec, const Binder& binder) {
    if (v.kind == ValueKind::String) {
        out += *static_cast<const std::string*>(v.data);
        return;
    }
    char buf[64];
    auto put = [&](int n) { out.append(buf, static_cast<size_t>(std::clamp(n, 0, static_cast<int>(sizeof(buf)) - 1))); };
    if (v.enumNames && !v.enumNames->empty()) {
        const u64 index = static_cast<u64>(numberOf(v));
        if (index < v.enumNames->size()) out += (*v.enumNames)[index];
        else put(std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(index)));
        return;
    }
    if (v.kind == ValueKind::Bool || v.kind == ValueKind::Int || v.kind == ValueKind::UInt || v.kind == ValueKind::Float ||
        v.kind == ValueKind::Ticks) {
        const f64 x = numberOf(v);
        if (spec == "time") {
            const i64 total = static_cast<i64>(std::floor(std::max(0.0, x)));
            put(std::snprintf(buf, sizeof(buf), "%lld:%02lld", static_cast<long long>(total / 60), static_cast<long long>(total % 60)));
            return;
        }
        if (spec == "pct") {
            put(std::snprintf(buf, sizeof(buf), "%.0f%%", x * 100.0));
            return;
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
        if (group && decimals == 0) {
            appendThousands(out, static_cast<i64>(std::llround(x)));
            return;
        }
        const int n = std::snprintf(buf, sizeof(buf), "%.*f", decimals, x);
        if (!group) {
            put(n);
            return;
        }
        appendThousands(out, static_cast<i64>(std::trunc(x)));
        if (const char* dot = std::strchr(buf, '.')) out += dot;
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
};

const Animation* findAnimation(const std::vector<Animation>& own, const std::vector<Animation>& theme, const std::string& name) {
    for (const Animation& a : own)
        if (a.name == name) return &a;
    for (const Animation& a : theme)
        if (a.name == name) return &a;
    return nullptr;
}

// An animation's values at its time, over the node's look
void applyAnimation(Look& v, const Animation& a, f32 t, const Theme& theme) {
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
        case AnimProp::Fill:
            v.fill = PaintKind::Solid;
            v.fill0 = color;
            v.fill1 = 0;
            break;
        case AnimProp::Color: v.textColor = color; break;
        case AnimProp::Tint: v.tint = color; break;
        case AnimProp::X: v.moveX = number; break;
        case AnimProp::Y: v.moveY = number; break;
        case AnimProp::Scale: v.scale = std::max(0.0f, number); break;
        case AnimProp::Rotation: v.turn = number; break;
        case AnimProp::Sweep: v.sweep = number; break;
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
    return l;
}

// mask: bit p blends the property kTransitionPropNames[p] (fill, stroke, radius, shadow, opacity, brightness, color, tint)
void lerpLook(Look& a, const Visual& b, f32 t, u32 mask = 0xFFu) {
    if (t <= 0.0f) return;
    if ((mask & 1u) && (b.fill.kind != PaintKind::None || a.fill != PaintKind::None)) {
        if (a.fill == b.fill.kind) {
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
    }
    if (mask & 4u)
        for (int i = 0; i < 4; ++i) a.radii[i] += (b.radii[i] - a.radii[i]) * t;
    if (mask & 16u) a.opacity += (b.opacity - a.opacity) * t;
    if (mask & 32u) a.brightness += (b.brightness - a.brightness) * t;
    if (mask & 64u) a.textColor = lerpColor(a.textColor, b.textColor.rgba, t);
    if (mask & 128u) a.tint = lerpColor(a.tint, b.tint.rgba, t);
    if ((mask & 8u) && t >= 0.5f) a.shadows = &b.shadows;
}

// Theme tokens to real colors (before state blending)
void resolveVisual(Visual& v, const Theme& theme) {
    v.fill.c0.rgba = theme.color(v.fill.c0, v.fill.c0.rgba);
    v.fill.c1.rgba = theme.color(v.fill.c1, v.fill.c1.rgba);
    v.strokeColor.rgba = theme.color(v.strokeColor, v.strokeColor.rgba);
    v.textColor.rgba = v.hasTextColor ? theme.color(v.textColor, v.textColor.rgba) : 0xFFFFFFFFu;
    v.tint.rgba = v.hasTint ? theme.color(v.tint, v.tint.rgba) : 0xFFFFFFFFu;
    for (Shadow& s : v.shadows) s.color.rgba = theme.color(s.color, s.color.rgba);
}

// Layout temporaries for one tree depth. Layout handles one depth at a time down the tree, so each depth reuses its own buffers
// (no allocations once warm)
struct FlexItem {
    i32 node;
    f32 main, cross;    // size (excluding margins)
    f32 m0, m1, c0, c1; // margins: start/end (main axis), start/end (cross axis)
    bool grow, stretch;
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
    } drag;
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
    NodeKey tipOwner; // pointed at or focused, with a tooltip
    f32 tipTime = 0.0f;
    bool tipByFocus = false, tipShown = false;
    f32 pointerX = 0, pointerY = 0; // pixels
    bool ghost = false; // drawing the copy that follows the pointer
    f32 viewSafe[4] = {}, safeMargin = 0.0f; // Viewport::safe, setSafeMargin
    std::vector<Quad> masks; // of this frame; they go in front of quads when it is done
    std::vector<u32> maskBoxes;
    bool masksFull = false;
    bool focusVisible = false, focusAlways = false;
    f64 time = 0.0, nextReload = 0.0;
    f32 viewX = 0, viewY = 0, viewW = 1, viewH = 1;
    f32 viewProj[4][4] = {};
    std::vector<WorldDraw> world;
    std::vector<Quad> quads;
    std::vector<u32> quadBoxes; // per quad, the RNode that drew it
    u32 lastQuadCount = 0;
    u32 atlasRebuilds = 0; // atlas.rebuilds() the shaped text was made with
    // Buffers kept between frames
    std::vector<Scratch> scratch; // per tree depth
    std::vector<Screen*> order;
    std::string textBuf, pathBuf, mapKey, promptBuf, inputsBuf, actionBuf;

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
        loadTheme(theme, host, &errors);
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
        s.isTip.assign(s.doc.nodes.size(), 0);
        s.windows.clear();
        s.lostFocus = {};
        s.tip = s.tipOwner = -1;
        for (const Node& d : s.doc.nodes) {
            if (d.tooltip.empty()) continue;
            size_t at = 1;
            while (at < s.doc.nodes.size() && s.doc.nodes[at].name != d.tooltip) ++at;
            if (at < s.doc.nodes.size()) s.isTip[at] = 1;
            else s.doc.errors.push_back(s.path + ": " + d.name + ": no frame named '" + d.tooltip + "' for its tooltip");
        }
        prepareNodes(s);
        s.rebuild = true;
        s.focus = s.hover = s.pressed = -1;
        // The laid-out nodes index the old document (RNode::src): drop them, or queries before the next layout (boxes, info, press)
        // read past the new one. The editor rereads boxes right after an edit sets a draft (a crash on add + delete)
        s.nodes.clear();
    }

    // What the runtime derives from the document's nodes: after reading them, and when the screen's shape changes their "at" lines
    void prepareNodes(Screen& s) {
        // A virtual list needs a scroll area around it and rows of one size
        s.isVirtual.assign(s.doc.nodes.size(), 0);
        for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
            const Node& d = s.doc.nodes[i];
            if (!d.virtualRows) continue;
            i32 area = d.parent;
            while (area >= 0 && s.doc.nodes[static_cast<size_t>(area)].widget != WidgetKind::Scroll) area = s.doc.nodes[static_cast<size_t>(area)].parent;
            const Node* row = i + 1 < d.end ? &s.doc.nodes[i + 1] : nullptr;
            const char* problem = nullptr;
            if (d.widget != WidgetKind::List) problem = "is for lists";
            else if (area < 0) problem = "needs a scroll area around the list";
            else if (d.layout != LayoutKind::Flex || d.reverse) problem = "needs \"layout column\", \"layout row\" or \"layout row wrap\"";
            else if (s.doc.nodes[static_cast<size_t>(area)].scrollHorizontal != (!d.column && !d.wrap) || (d.column && d.wrap)) problem = "needs a layout that grows the way its scroll area scrolls";
            else if (row && ((d.column || d.wrap) ? row->hMode : row->wMode) != SizeMode::Fixed) problem = "needs rows with a fixed size along the scrolling";
            else if (row && d.wrap && row->wMode != SizeMode::Fixed) problem = "needs cells with a fixed width to wrap them";
            if (!problem) {
                s.isVirtual[i] = 1;
                continue;
            }
            const std::string message = s.path + ": " + d.name + ": virtual " + problem;
            if (std::find(s.doc.errors.begin(), s.doc.errors.end(), message) == s.doc.errors.end()) s.doc.errors.push_back(message);
        }
        // Build per-state drawing values in advance
        s.stateVisuals.clear();
        s.stateIndex.assign(s.doc.nodes.size(), -1);
        u32 maxDepth = 0;
        for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
            Node& d = s.doc.nodes[i];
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
    bool wants(Screen& s, const RNode& n, const Node& d) { return !d.hidden && (d.visibleField.empty() || flag(s, n, d.visibleField)); }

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
        appendValue(mapKey, v, {}, binder);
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
            Value v;
            if (resolve(s, n, d.field, v) && v.kind == ValueKind::String) {
                const std::string& value = *static_cast<const std::string*>(v.data);
                if (!value.empty() || s.editing == index) {
                    out += value;
                    return;
                }
            } else if (s.vm) {
                bindingError(s, "text input '" + d.field + "' is not a string field in " + binder.typeName(s.vm));
            }
            n.placeholder = true;
            if (!d.placeholderKey.empty()) out += host.text(d.placeholderKey);
            return;
        }
        expandText(s, index, !d.textKey.empty() ? host.text(d.textKey) : d.textContent, out);
        if (out.find("<action:") != std::string::npos) expandPrompts(s, d, out);
    }

    // The {field}s of a text
    void expandText(Screen& s, i32 index, const std::string& source, std::string& out, bool inTip = false) {
        const RNode& n = s.nodes[static_cast<size_t>(index)];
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
                        else appendValue(out, v, spec, binder);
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
            if (!atlas.glyph(font, 0x2190u + (static_cast<u8>(label[arrow + 2]) & 0x3Fu) - 0x10u).valid) label = input.substr(input.find('.') + 1);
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

    void buildSubtree(Screen& s, u32 docIndex, i32 parent, Model item, i32 listIndex) {
        const u32 index = static_cast<u32>(s.nodes.size());
        RNode r;
        r.src = docIndex;
        r.parent = parent;
        r.item = item;
        r.listIndex = listIndex;
        s.nodes.push_back(r);
        const Node& d = s.doc.nodes[docIndex];
        if (s.isTip[docIndex]) s.nodes[index].visible = false;
        if (s.stateIndex[docIndex] >= 0) { // appears from its "on show" look, or starts gone when "visible" is off
            RNode& made = s.nodes[index];
            made.stateInit = true;
            made.mix[static_cast<int>(State::Show)] = 1.0f;
            made.mix[static_cast<int>(State::Hide)] = wants(s, made, d) ? 0.0f : 1.0f;
            made.wasWanted = made.mix[static_cast<int>(State::Hide)] < 1.0f;
        }
        if (d.widget == WidgetKind::List) {
            Value list;
            const u32 count = listCount(s, s.nodes[index], d, list);
            s.listCounts.push_back(count);
            const u32 templ = docIndex + 1;
            u32 first = 0, last = count;
            if (s.isVirtual[docIndex]) {
                const RowWindow w = windowOf(s, docIndex, listIndex);
                first = std::min(w.first, count), last = std::min(first + w.count, count);
                s.nodes[index].virtualFirst = first, s.nodes[index].virtualTotal = count;
            }
            if (templ < d.end && list.elementKind == ValueKind::Struct)
                for (u32 k = first; k < last; ++k)
                    buildSubtree(s, templ, static_cast<i32>(index),
                                 Model{list.elementType, static_cast<u8*>(list.data) + static_cast<size_t>(k) * list.elementSize},
                                 static_cast<i32>(k));
        } else {
            for (u32 c = docIndex + 1; c < d.end; c = s.doc.nodes[c].end) buildSubtree(s, c, static_cast<i32>(index), item, listIndex);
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

    void rebuild(Screen& s) {
        const NodeKey dragged = drag.screen == s.id && drag.node >= 0 && static_cast<size_t>(drag.node) < s.nodes.size() ? keyOf(s, drag.node) : NodeKey{};
        const NodeKey held = s.pressed >= 0 && static_cast<size_t>(s.pressed) < s.nodes.size() ? keyOf(s, s.pressed) : NodeKey{};
        const u32 keepFocus = s.focus >= 0 ? s.nodes[static_cast<size_t>(s.focus)].src : 0xFFFFFFFFu;
        const i32 keepList = s.focus >= 0 ? s.nodes[static_cast<size_t>(s.focus)].listIndex : -1;
        const bool keepEditing = s.editing >= 0 && s.editing == s.focus;
        std::vector<RNode> old = std::move(s.nodes);
        s.nodes.clear();
        s.listCounts.clear();
        if (!s.doc.nodes.empty()) buildSubtree(s, 0, -1, {}, -1);
        s.focus = s.hover = s.pressed = -1;
        for (size_t i = 0; i < s.nodes.size(); ++i) { // focus/scroll carry over to the same node
            if (s.nodes[i].src == keepFocus && s.nodes[i].listIndex == keepList) s.focus = static_cast<i32>(i);
            for (const RNode& o : old)
                if (o.src == s.nodes[i].src && o.listIndex == s.nodes[i].listIndex) {
                    s.nodes[i].scroll = o.scroll;
                    std::memcpy(s.nodes[i].mix, o.mix, sizeof(o.mix));
                    s.nodes[i].propMix = o.propMix;
                    s.nodes[i].playing = o.playing;
                    s.nodes[i].animTime = o.animTime;
                    s.nodes[i].stateInit = o.stateInit;
                    s.nodes[i].wasWanted = o.wasWanted;
                    break;
                }
        }
        s.editing = keepEditing ? s.focus : -1;
        if (held) s.pressed = indexOf(s, held);
        if (dragged) drag.node = indexOf(s, dragged);
        if (s.focus >= 0) s.lostFocus = {};
        else if (keepFocus != 0xFFFFFFFFu) s.lostFocus = {s.id, keepFocus, keepList};
        s.tip = s.tipOwner = -1;
        s.rebuild = false;
    }

    // Points the expanded nodes at the current view model without rebuilding the node array (world UI draws one template with a
    // different view model per name tag). false if the expansion would differ (list counts changed): rebuild instead
    bool rebind(Screen& s) {
        size_t list = 0;
        return !s.nodes.empty() && rebindSubtree(s, 0, {}, list);
    }

    bool rebindSubtree(Screen& s, u32 index, Model item, size_t& list) {
        s.nodes[index].item = item;
        const Node& d = s.doc.nodes[s.nodes[index].src];
        const u32 end = s.nodes[index].end;
        if (d.widget == WidgetKind::List) {
            Value v;
            const u32 count = listCount(s, s.nodes[index], d, v);
            if (list >= s.listCounts.size() || s.listCounts[list] != count) return false;
            ++list;
            u32 k = s.nodes[index].virtualFirst;
            for (u32 c = index + 1; c < end; c = s.nodes[c].end, ++k)
                if (!rebindSubtree(s, c, Model{v.elementType, static_cast<u8*>(v.data) + static_cast<size_t>(k) * v.elementSize}, list))
                    return false;
            return true;
        }
        for (u32 c = index + 1; c < end; c = s.nodes[c].end)
            if (!rebindSubtree(s, c, item, list)) return false;
        return true;
    }

    bool listsChanged(Screen& s) {
        size_t k = 0;
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            const Node& d = s.doc.nodes[s.nodes[i].src];
            if (d.widget != WidgetKind::List) continue;
            Value list;
            const u32 count = listCount(s, s.nodes[i], d, list);
            if (k >= s.listCounts.size() || s.listCounts[k] != count) return true;
            ++k;
        }
        return false;
    }

    // ---------------------------------------------------------------- Layout

    void shapeText(Screen& s, i32 index, f32 wrapWidth, f32 maxHeight) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        f32 size = 0.0f;
        if (!d.fontSizeField.empty()) { // font size binding
            Value v;
            if (resolve(s, n, d.fontSizeField, v)) size = std::max(0.0f, static_cast<f32>(numberOf(v)));
            else missingField(s, d.fontSizeField);
        }
        if (n.shapedWidth == wrapWidth && n.shapedText == n.text && n.shapedSize == size) return;
        shapeGlyphs(d, n.text, atlas, n.shaped, size);
        breakLines(d, n.shaped, wrapWidth, maxHeight, atlas);
        n.shapedWidth = wrapWidth;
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
            const ImageInfo img = path ? atlas.image(*path) : ImageInfo{};
            outW = d.wMode == SizeMode::Hug ? (img.valid ? static_cast<f32>(img.width) : 0.0f) : d.w;
            outH = d.hMode == SizeMode::Hug ? (img.valid ? static_cast<f32>(img.height) : 0.0f) : d.h;
            return;
        }
        if (d.kind == NodeKind::Text) {
            const f32 wrap = d.wMode == SizeMode::Hug ? -1.0f : (d.wMode == SizeMode::Fixed ? d.w : availW);
            shapeText(s, index, wrap, -1.0f);
            outW = d.wMode == SizeMode::Fixed ? d.w : n.shaped.width;
            outH = d.hMode == SizeMode::Fixed ? d.h : n.shaped.height;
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
        n.rect = r;
        if (d.kind == NodeKind::Text) {
            const f32 wrap = d.wMode == SizeMode::Hug ? -1.0f : r.w;
            shapeText(s, index, wrap, d.hMode == SizeMode::Fixed || d.hMode == SizeMode::Fill ? r.h : -1.0f);
        }
        layoutChildren(s, index);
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
                if (const Animation* a = findAnimation(s.doc.animations, theme.animations, o.play); a && a->loop == AnimLoop::Once) return n.animTime >= a->duration;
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
        items.clear();
        for (i32 c : flow) {
            const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
            f32 w = 0, h = 0;
            childSize(s, c, col ? innerW - cd.margin[1] - cd.margin[3] : -1.0f, w, h);
            FlexItem it;
            it.node = c;
            it.main = col ? h : w;
            it.cross = col ? w : h;
            it.m0 = col ? cd.margin[0] : cd.margin[3];
            it.m1 = col ? cd.margin[2] : cd.margin[1];
            it.c0 = col ? cd.margin[3] : cd.margin[0];
            it.c1 = col ? cd.margin[1] : cd.margin[2];
            const SizeMode mainMode = col ? cd.hMode : cd.wMode, crossMode = col ? cd.wMode : cd.hMode;
            it.grow = mainMode == SizeMode::Fill;
            const Align self = cd.alignSelf != Align::Auto ? cd.alignSelf : d.alignItems;
            it.stretch = crossMode == SizeMode::Fill || (self == Align::Stretch && crossMode != SizeMode::Fixed);
            it.minMain = col ? cd.minH : cd.minW;
            it.maxMain = col ? cd.maxH : cd.maxW;
            items.push_back(it);
        }
        if (d.reverse) std::reverse(items.begin(), items.end());

        // Line wrapping (wrap)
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
        // Distribute remaining space to fill children, line heights
        for (FlexLine& line : lines) {
            f32 used = 0.0f;
            u32 grow = 0;
            for (size_t i = line.begin; i < line.end; ++i) {
                used += items[i].main + items[i].m0 + items[i].m1;
                if (items[i].grow) ++grow;
            }
            used += mainGap * static_cast<f32>(line.end - line.begin - 1);
            const f32 free = mainSize - used;
            if (grow > 0 && free > 0.0f)
                for (size_t i = line.begin; i < line.end; ++i)
                    if (items[i].grow)
                        items[i].main = std::clamp(items[i].main + free / static_cast<f32>(grow), items[i].minMain, items[i].maxMain);
            for (size_t i = line.begin; i < line.end; ++i) line.cross = std::max(line.cross, items[i].cross + items[i].c0 + items[i].c1);
        }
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
                    return w == WidgetKind::Slider || w == WidgetKind::Scroll;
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

    void layout(Screen& s, f32 rootW, f32 rootH) {
        if (s.nodes.empty()) return;
        findTip(s);
        // Resolve text bindings first (only changed text is re-broken)
        for (size_t i = 0; i < s.nodes.size(); ++i) {
            RNode& n = s.nodes[i];
            const Node& d = s.doc.nodes[n.src];
            if (s.isTip[n.src] && static_cast<i32>(i) != s.tip) { // not shown: it has no row to take its fields from
                i = n.end - 1;
                continue;
            }
            if (d.kind == NodeKind::Text) {
                resolveText(s, static_cast<i32>(i), textBuf);
                if (textBuf != n.text) n.text.assign(textBuf);
            }
            n.disabled = !d.disabledField.empty() && flag(s, n, d.disabledField);
            n.draggable = !d.dragGroup.empty() && (d.dragField.empty() || flag(s, n, d.dragField));
            n.checked = false;
            if (d.widget == WidgetKind::Toggle) {
                Value v;
                if (resolve(s, n, d.field, v)) n.checked = truthy(v);
                else missingField(s, d.field);
            }
        }
        RNode& root = s.nodes[0];
        root.visible = !s.doc.nodes[0].hidden;
        place(s, 0, {0.0f, 0.0f, rootW, rootH});
        placeThumbs(s);
        // If the parent is hidden, descendants are hidden too
        for (size_t i = 1; i < s.nodes.size(); ++i)
            if (!s.nodes[static_cast<size_t>(s.nodes[i].parent)].visible) s.nodes[i].visible = false;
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
            n.item = o.item;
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
            const f32 px = (pointerX - s.originX) / s.scale, py = (pointerY - s.originY) / s.scale;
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
        f32 y = n.rect.y;
        f32 caretX = d.textAlign == TextAlign::Center ? n.rect.x + n.rect.w * 0.5f
                     : d.textAlign == TextAlign::Right ? n.rect.x + n.rect.w
                                                        : n.rect.x;
        f32 caretY = y, caretH = d.text.size * d.lineHeight;
        if (d.hMode != SizeMode::Hug) {
            if (d.verticalAlign == VerticalAlign::Center) y += (n.rect.h - sh.height) * 0.5f;
            else if (d.verticalAlign == VerticalAlign::Bottom) y += n.rect.h - sh.height;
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
        f32 skewDeg = d.skew;
        if (!d.skewField.empty()) {
            Value kv;
            if (resolve(s, n, d.skewField, kv)) skewDeg = static_cast<f32>(std::clamp(numberOf(kv), -60.0, 60.0));
            else missingField(s, d.skewField);
        }
        const f32 shear = std::tan(skewDeg * 3.14159265f / 180.0f);
        const u32 shearBits = skewDeg != 0.0f ? quadShearBits(shear) : 0u;
        for (const ShapedLine& line : sh.lines) {
            f32 x = n.rect.x;
            // squeeze: a line still wider than the box fills it; every x is taken toward the line's start by sx
            const f32 narrowed = line.width * narrow;
            const f32 sx = d.squeeze && narrowed > n.rect.w && line.width > 0.0f ? n.rect.w / line.width : narrow;
            if (d.textAlign == TextAlign::Center) x += (n.rect.w - line.width * sx) * 0.5f;
            else if (d.textAlign == TextAlign::Right) x += n.rect.w - line.width * sx;
            const f32 lineX = x;
            auto sq = [&](f32 at) { return lineX + (at - lineX) * sx; };
            const f32 baseline = y + (line.height - (line.ascent + line.descent)) * 0.5f + line.ascent;
            const f32 baselinePx = s.originY + baseline * k;
            auto slant = [&](Quad& q) { // lean q about the baseline (no-op without skew)
                if (!shearBits) return;
                q.rect[0] -= shear * (q.rect[1] + q.rect[3] * 0.5f - baselinePx);
                q.flags |= shearBits;
            };
            caretX = x + line.width * sx;
            caretY = y;
            caretH = line.height;
            for (u32 i = line.begin; i < line.end; ++i) {
                ShapedGlyph& g = sh.glyphs[i];
                if (!atlas.use(g.glyph)) g.glyph = atlas.glyph(g.font, g.cp); // not drawn for long: its region was given away
                const TextRun& run = sh.runs[g.run];
                u32 color = v.textColor;
                if (run.span >= 0) color = theme.color(d.spans[static_cast<size_t>(run.span)].color, color);
                color = withAlpha(color, opacity);
                if (g.image >= 0) { // inline picture: one em tall, centred on the em box around the baseline, untinted
                    const std::string& path = sh.images[static_cast<size_t>(g.image)];
                    const ImageInfo img = atlas.image(path);
                    if (!img.valid) bindingError(s, "image assets/" + path + " not found (inline <img:>)");
                    else if (g.advance > 0.0f) {
                        const FontMetrics& fm = atlas.metrics(g.font);
                        const f32 h = run.size, w = g.advance - run.letterSpacing;
                        const f32 top = baseline + (fm.descent - fm.ascent) * run.size * 0.5f - h * 0.5f;
                        Quad q;
                        q.rect[0] = s.originX + sq(x) * k;
                        q.rect[1] = s.originY + top * k;
                        q.rect[2] = w * sx * k;
                        q.rect[3] = h * k;
                        std::memcpy(q.clip, clip, sizeof(q.clip));
                        q.uv[0] = img.u0;
                        q.uv[1] = img.v0;
                        q.uv[2] = img.u1;
                        q.uv[3] = img.v1;
                        q.color0 = withAlpha(0xFFFFFFFFu, opacity);
                        q.color1 = 0;
                        q.flags = kQuadImage;
                        slant(q);
                        quads.push_back(q);
                    }
                    x += g.advance;
                    continue;
                }
                if (g.cap && g.cap != kCapInside) { // the keycap behind the glyphs that follow
                    f32 width = 0.0f;
                    for (u32 c = i; c < line.end && c < i + g.cap; ++c) width += sh.glyphs[c].advance;
                    const FontMetrics& fm = atlas.metrics(g.font);
                    const f32 margin = run.size * kCapMargin, top = baseline + (fm.descent - fm.ascent) * run.size * 0.5f - run.size * 0.5f;
                    Quad q;
                    q.rect[0] = s.originX + sq(x + margin) * k;
                    q.rect[1] = s.originY + top * k;
                    q.rect[2] = std::max(0.0f, width - run.letterSpacing - margin * 2.0f) * sx * k;
                    q.rect[3] = run.size * k;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    for (f32& radius : q.radii) radius = run.size * 0.2f * k;
                    q.color0 = withAlpha(color, 0.14f);
                    q.strokeColor = color;
                    q.strokeWidth = std::max(1.0f, run.size * 0.055f * k);
                    q.flags = kQuadShape;
                    slant(q);
                    quads.push_back(q);
                }
                if (g.glyph.u1 > g.glyph.u0) {
                    Quad q;
                    q.rect[0] = s.originX + sq(x + g.glyph.x0 * run.size) * k;
                    q.rect[1] = s.originY + (baseline - run.raise + g.glyph.y0 * run.size) * k;
                    q.rect[2] = (g.glyph.x1 - g.glyph.x0) * run.size * sx * k;
                    q.rect[3] = (g.glyph.y1 - g.glyph.y0) * run.size * k;
                    std::memcpy(q.clip, clip, sizeof(q.clip));
                    q.uv[0] = g.glyph.u0;
                    q.uv[1] = g.glyph.v0;
                    q.uv[2] = g.glyph.u1;
                    q.uv[3] = g.glyph.v1;
                    q.color0 = color;
                    q.flags = kQuadGlyph;
                    q.sdfScale = sdfUnits * run.size * k / kBakePixels;
                    if (outline > 0.0f) { // screen px outside the edge, within the glyph's padded box
                        q.strokeWidth = std::min(outline, run.size * kMaxOutlineEm) * k;
                        q.strokeColor = outlineColored ? withAlpha(outlineColor, opacity) : color;
                    }
                    slant(q);
                    quads.push_back(q);
                }
                if ((run.underline || run.strike) && g.cp != '\n' && !g.cap) {
                    const FontMetrics& fm = atlas.metrics(g.font);
                    const f32 thick = std::max(1.0f / k, run.size * 0.06f);
                    auto deco = [&](f32 dy) {
                        Quad q;
                        q.rect[0] = s.originX + sq(x) * k;
                        q.rect[1] = s.originY + (baseline + dy) * k;
                        q.rect[2] = g.advance * sx * k;
                        q.rect[3] = thick * k;
                        std::memcpy(q.clip, clip, sizeof(q.clip));
                        q.color0 = color;
                        q.flags = kQuadShape;
                        slant(q);
                        quads.push_back(q);
                    };
                    if (run.underline) deco(run.size * 0.12f);
                    if (run.strike) deco(-fm.ascent * run.size * 0.32f);
                }
                x += g.advance;
            }
            y += line.height;
        }
        if (caret && !n.placeholder) { // typing in a text input: a blinking vertical bar at the end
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
                applyAnimation(v, *anim, shownAnim ? s.previewAnimTime : n.animTime, theme);
        // An animation's x, y and scale: the node and what is in it are drawn on a moved and scaled board
        const f32 keepScale = s.scale, keepX = s.originX, keepY = s.originY;
        if (v.moveX != 0.0f || v.moveY != 0.0f || v.scale != 1.0f) {
            if (v.scale <= 0.001f) return;
            const f32 cx = n.rect.x + n.rect.w * 0.5f, cy = n.rect.y + n.rect.h * 0.5f;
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
                    v.fill = PaintKind::Solid;
                    v.fill0 = c;
                    v.fill1 = 0;
                }
            }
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
            const ImageInfo img = atlas.image(d.mask);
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
        if (d.kind != NodeKind::Text) {
            for (const Shadow& sh : *v.shadows) {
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
        if (d.kind == NodeKind::Frame && (v.fill != PaintKind::None || v.strokeWidth > 0.0f)) {
            Quad q;
            base(q);
            q.rect[0] = r.x;
            q.rect[1] = r.y;
            q.rect[2] = r.w;
            q.rect[3] = r.h;
            for (int i = 0; i < 4; ++i) q.radii[i] = v.radii[i] * k;
            q.color0 = v.fill == PaintKind::None ? 0u : withAlpha(v.fill0, opacity);
            q.color1 = withAlpha(v.fill1, opacity);
            std::memcpy(q.gradient, v.gradient, sizeof(q.gradient));
            q.flags = kQuadShape | (v.fill == PaintKind::Linear ? kQuadLinear : v.fill == PaintKind::Radial ? kQuadRadial : 0u);
            q.strokeWidth = v.strokeWidth * k;
            q.strokeColor = withAlpha(v.strokeColor, opacity);
            quads.push_back(q);
        }
        const std::string* imagePath = d.kind == NodeKind::Image ? imagePathOf(s, n, d) : nullptr;
        if (imagePath) {
            const ImageInfo img = atlas.image(*imagePath);
            if (!img.valid) bindingError(s, "image assets/" + *imagePath + " not found");
            if (img.valid) {
                const u32 tint = withAlpha(v.tint, opacity);
                // Brightness: the shader mixes the picture toward color1 by its alpha (white for +, black for -)
                const f32 bright = std::clamp(v.brightness, -1.0f, 1.0f);
                const u8 mixAmount = static_cast<u8>(std::lround(std::fabs(bright) * 255.0f));
                const u32 brightness = bright >= 0.0f ? rgba(255, 255, 255, mixAmount) : rgba(0, 0, 0, mixAmount);
                const bool sliced = d.slice[0] > 0 || d.slice[1] > 0 || d.slice[2] > 0 || d.slice[3] > 0;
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
                    if (!sliced)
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
                if (!gradient.empty() && !sliced) {
                    // One piece per stop interval inside the picture, each a linear tint from its left colour to its right one
                    // (the shader multiplies the texel by color0 → strokeColor for an image quad with kQuadLinear)
                    std::vector<f32> cuts{0.0f};
                    for (const GradientStop& g : gradient)
                        if (g.pos > cuts.back() && g.pos < 1.0f) cuts.push_back(g.pos);
                    cuts.push_back(1.0f);
                    const f32 ua = d.flipX ? img.u1 : img.u0, ub = d.flipX ? img.u0 : img.u1;
                    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
                        const size_t before = quads.size();
                        piece(r.x + r.w * cuts[i], r.y, r.x + r.w * cuts[i + 1], r.y + r.h, ua + (ub - ua) * cuts[i], d.flipY ? img.v1 : img.v0,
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
                    piece(r.x, r.y, r.x + r.w, r.y + r.h, d.flipX ? img.u1 : img.u0, d.flipY ? img.v1 : img.v0, d.flipX ? img.u0 : img.u1,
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
        if (d.kind == NodeKind::Text) emitText(s, n, d, v, opacity, clip, index == s.editing && std::fmod(time, 1.0) < 0.6);
        // Its own quads through the mask around it, and through a sweep that leaves part of a turn
        if (const f32 share = std::clamp(v.sweep, 0.0f, 1.0f); share <= 0.0f) quads.resize(firstQuad);
        else if (mask || share < 1.0f) {
            u32 own = mask;
            if (share < 1.0f && quads.size() > firstQuad) {
                Quad q = boxMask(kMaskSweep);
                for (const Shadow& sh : *v.shadows) { // the box must not cut what reaches over the node
                    const f32 grow = std::max(0.0f, sh.spread + sh.blur + std::max(std::fabs(sh.dx), std::fabs(sh.dy))) * k + r.x - q.rect[0];
                    if (grow <= 0.0f) continue;
                    q.rect[0] = r.x - grow, q.rect[1] = r.y - grow, q.rect[2] = r.w + grow * 2.0f, q.rect[3] = r.h + grow * 2.0f;
                }
                q.gradient[0] = d.sweepFrom * kDegToRad;
                q.gradient[1] = share * 360.0f * kDegToRad * (d.sweepBack ? -1.0f : 1.0f);
                own = addMask(q, mask, index);
            }
            for (size_t i = firstQuad; i < quads.size(); ++i) quads[i].flags |= own << kQuadMaskShift;
        }
        if (d.invert)
            for (size_t i = firstQuad; i < quads.size(); ++i)
                if ((quads[i].flags & kQuadKinds) != kQuadShadow) quads[i].flags |= kQuadInvert;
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
        if (d.clip) {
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
        s.scale = keepScale, s.originX = keepX, s.originY = keepY;
    }

    // The carried node once more: at the pointer, or over the place the focus is on
    void emitCarried() {
        Screen* s = carry.active ? find(carry.from.screen) : nullptr;
        if (!s || s->nodes.empty()) return;
        const i32 index = indexOf(*s, carry.from);
        if (index < 0) return; // its row scrolled out of a virtual list: what it is still goes with the action
        const Rect r = s->nodes[static_cast<size_t>(index)].rect;
        f32 x = carry.x - (r.x + carry.grabX) * s->scale - s->originX, y = carry.y - (r.y + carry.grabY) * s->scale - s->originY; // pixels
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
    }

    // Lays the screen out; again when a virtual list turns out to need other rows
    void arrange(Screen& s) {
        for (int pass = 0; pass < 3; ++pass) {
            layout(s, s.rootW, s.rootH);
            if (rowsReach(s)) break;
            rebuild(s);
        }
    }

    void prepare(Screen& s, f32 viewportW, f32 viewportH) {
        applyShape(s, viewportW / std::max(1.0f, viewportH));
        if (s.rebuild || listsChanged(s)) rebuild(s);
        const f32 bw = std::max(1.0f, s.doc.boardW), bh = std::max(1.0f, s.doc.boardH);
        s.scale = std::min(viewportW / bw, viewportH / bh) * uiScale;
        if (s.scale <= 0.0f) s.scale = 1.0f;
        s.rootW = viewportW / s.scale;
        s.rootH = viewportH / s.scale;
        for (int i = 0; i < 4; ++i) s.safe[i] = std::max(viewSafe[i], safeMargin * (i % 2 ? viewportW : viewportH)) / s.scale;
        arrange(s);
    }

    // ---------------------------------------------------------------- Input

    bool focusable(const Screen& s, i32 i) const {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        if (!n.visible || n.disabled || inTip(s, i)) return false;
        if (carry.active && carry.pad) return accepts(s, i) || keyOf(s, i) == carry.from; // where it can go, and back
        const WidgetKind w = s.doc.nodes[n.src].widget;
        return n.draggable || (w != WidgetKind::None && w != WidgetKind::List && w != WidgetKind::Scroll);
    }

    static bool inTip(const Screen& s, i32 i) { return s.tip >= 0 && i >= s.tip && i < static_cast<i32>(s.nodes[static_cast<size_t>(s.tip)].end); }

    // The carried node can be dropped here
    bool accepts(const Screen& s, i32 i) const {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        const Node& d = s.doc.nodes[n.src];
        return n.visible && !n.disabled && !d.dropGroup.empty() && d.dropGroup == carry.group && !(keyOf(s, i) == carry.from);
    }

    // The point is on the node and no clipping parent hides it there
    static bool covers(const Screen& s, i32 i, f32 x, f32 y) {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        if (!n.visible || !n.rect.contains(x, y) || inTip(s, i)) return false;
        for (i32 a = n.parent; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent) {
            const RNode& an = s.nodes[static_cast<size_t>(a)];
            const Node& ad = s.doc.nodes[an.src];
            if (ad.clip && !(ad.clipRound ? insideRound(an.rect, ad.visual.radii, x, y) : an.rect.contains(x, y))) return false;
        }
        return true;
    }
    static bool isPanel(const Node& d) { return d.kind == NodeKind::Frame && d.visual.fill.kind != PaintKind::None && (d.visual.fill.c0.rgba >> 24) > 0; }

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

    i32 hit(Screen& s, f32 x, f32 y, bool& blocks) {
        blocks = false;
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
            const RNode& n = s.nodes[static_cast<size_t>(i)];
            if (!covers(s, i, x, y)) continue;
            const Node& d = s.doc.nodes[n.src];
            if (d.widget != WidgetKind::None && d.widget != WidgetKind::List && !n.disabled) {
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
        actions.push_back(std::move(a));
    }

    void activate(Screen& s, i32 index, i32 step = 1) {
        RNode& n = s.nodes[static_cast<size_t>(index)];
        const Node& d = s.doc.nodes[n.src];
        Value v;
        switch (d.widget) {
        case WidgetKind::Button: emit(s, index, d.action); break;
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
        default: break;
        }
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
    void scrollIntoView(Screen& s, i32 index) {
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
            a.scroll = std::clamp(next, 0.0f, std::max(0.0f, a.contentExtent - view));
        }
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
    void touchScroll(Screen& s, f32 lx, f32 ly, bool mouseHere, bool clicked, bool down, i32 hitNode, bool& mouseTaken) {
        if (clicked && mouseHere && hitNode >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(hitNode)].src].widget == WidgetKind::Slider) return;
        if (clicked && mouseHere) {
            drag = {};
            for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) { // the innermost scroll area under the finger
                const RNode& n = s.nodes[static_cast<size_t>(i)];
                const Node& d = s.doc.nodes[n.src];
                if (d.widget != WidgetKind::Scroll || !n.visible || !n.rect.contains(lx, ly)) continue;
                drag = {s.id, i, d.scrollHorizontal ? lx : ly, n.scroll, false};
                break;
            }
        }
        if (drag.screen != s.id) return;
        if (!down || drag.node < 0 || static_cast<size_t>(drag.node) >= s.nodes.size()) {
            drag = {};
            return;
        }
        RNode& n = s.nodes[static_cast<size_t>(drag.node)];
        const Node& d = s.doc.nodes[n.src];
        if (d.widget != WidgetKind::Scroll) {
            drag = {};
            return;
        }
        const f32 moved = (d.scrollHorizontal ? lx : ly) - drag.start;
        if (!drag.active && std::fabs(moved) >= kDragStart) {
            drag.active = true;
            s.pressed = -1;
        }
        if (!drag.active) return;
        const f32 view = d.scrollHorizontal ? n.rect.w : n.rect.h;
        n.scroll = std::clamp(drag.startScroll - moved, 0.0f, std::max(0.0f, n.contentExtent - view));
        mouseTaken = true;
    }

    bool editingValue(std::string& out, u32& maxLength) {
        for (Screen& s : screens) {
            if (s.editing < 0 || static_cast<size_t>(s.editing) >= s.nodes.size()) continue;
            RNode& n = s.nodes[static_cast<size_t>(s.editing)];
            const Node& d = s.doc.nodes[n.src];
            Value v;
            if (d.widget != WidgetKind::TextInput || !resolve(s, n, d.field, v) || v.kind != ValueKind::String) continue;
            out = *static_cast<std::string*>(v.data);
            maxLength = d.maxLength;
            return true;
        }
        return false;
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
                const f32 lx = (in.mouseX - s.originX) / s.scale, ly = (in.mouseY - s.originY) / s.scale;
                bool covered = false;
                const i32 i = nodeAt(s, lx, ly, covered, [&](i32 k) { return s.nodes[static_cast<size_t>(k)].draggable && !s.nodes[static_cast<size_t>(k)].disabled; });
                if (i >= 0) {
                    // A slider or text input inside it keeps its own drag
                    const WidgetKind w = s.pressed >= 0 ? s.doc.nodes[s.nodes[static_cast<size_t>(s.pressed)].src].widget : WidgetKind::None;
                    if (w == WidgetKind::Slider || w == WidgetKind::TextInput) break;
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
            const f32 lx = (carry.x - s.originX) / s.scale, ly = (carry.y - s.originY) / s.scale;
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
                const i32 i = nodeAt(s, (in.mouseX - s.originX) / s.scale, (in.mouseY - s.originY) / s.scale, covered, [&](i32 k) { return has(s, k); });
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

    void update(const FrameInput& in, f64 dt) {
        actions.clear();
        wantsMouse = wantsKeyboard = false;
        time += dt;
        if (time >= nextReload) {
            nextReload = time + kReloadSeconds;
            reloadChanged();
        }
        order.clear();
        for (Screen& s : screens)
            if (!s.worldTemplate && !s.closing) order.push_back(&s);
        sortByLayer(order, true);

        const bool mouse = in.mouse;
        const f32 mx = mouse ? in.mouseX : -1e9f, my = mouse ? in.mouseY : -1e9f;
        const bool down = mouse && in.mouseDown;
        const bool clicked = mouse && in.mousePressed;
        if (mouse && in.mouseMoved) focusVisible = false;

        bool mouseTaken = false;
        for (Screen* sp : order) {
            Screen& s = *sp;
            if (s.nodes.empty()) continue;
            const f32 lx = (mx - s.originX) / s.scale, ly = (my - s.originY) / s.scale;
            bool blocks = false;
            const bool mouseHere = !mouseTaken; // no screen above took the mouse (this screen's own panels set mouseTaken below)
            const i32 h = mouseTaken ? -1 : hit(s, lx, ly, blocks);
            if (blocks) mouseTaken = true;
            s.hover = h;
            if (clicked && s.editing >= 0 && h != s.editing) s.editing = -1; // clicking elsewhere stops typing
            if (clicked && h >= 0) {
                s.pressed = h;
                if (focusable(s, h)) s.focus = h;
            }
            if (in.touch && mouse) touchScroll(s, lx, ly, mouseHere, clicked, down, h, mouseTaken);
            if (s.pressed >= 0) {
                const Node& pd = s.doc.nodes[s.nodes[static_cast<size_t>(s.pressed)].src];
                if (pd.widget == WidgetKind::Slider && down) {
                    const Rect r = s.nodes[static_cast<size_t>(s.pressed)].rect;
                    const f64 t = std::clamp((lx - r.x) / std::max(r.w, 1.0f), 0.0f, 1.0f);
                    if (setSlider(s, s.pressed, pd.sliderMin + t * (pd.sliderMax - pd.sliderMin))) actions.back().dragging = true;
                }
                if (!down) {
                    if (pd.widget == WidgetKind::Slider) emit(s, s.pressed, pd.action.empty() ? "changed" : pd.action, pd.field); // released
                    else if (s.pressed == h) activate(s, h);
                    s.pressed = -1;
                }
            }
            if (mouse && in.wheel != 0.0f && mouseHere) {
                // Scrolling: the innermost scroll area under the mouse
                for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
                    RNode& n = s.nodes[static_cast<size_t>(i)];
                    const Node& d = s.doc.nodes[n.src];
                    if (d.widget != WidgetKind::Scroll || !n.visible || !n.rect.contains(lx, ly)) continue;
                    const f32 view = d.scrollHorizontal ? n.rect.w : n.rect.h;
                    n.scroll = std::clamp(n.scroll - in.wheel * kScrollStep, 0.0f, std::max(0.0f, n.contentExtent - view));
                    mouseTaken = true;
                    break;
                }
            }
            if (s.hover >= 0 || s.pressed >= 0) mouseTaken = true;
        }
        if (carryPointer(in, clicked, down, static_cast<f32>(dt))) mouseTaken = true;
        wantsMouse = mouseTaken;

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
        // Keyboard/gamepad: the topmost screen with a focusable widget
        else if (in.navigation) {
            for (Screen* sp : order) {
                Screen& s = *sp;
                if (s.fresh) break; // if the top is a just-opened screen, don't pass to screens below this time either
                bool any = false;
                for (size_t i = 0; i < s.nodes.size() && !any && s.doc.navigation; ++i) any = focusable(s, static_cast<i32>(i));
                if (in.back && carry.active) { // puts it back
                    carry = {};
                    break;
                }
                if (in.back && !s.doc.backAction.empty()) {
                    Action back;
                    back.name = s.doc.backAction;
                    back.screen = s.id;
                    actions.push_back(back);
                    break;
                }
                if (!any) continue;
                const bool dirs[4] = {in.up, in.down, in.left, in.right};
                for (int dir = 0; dir < 4; ++dir)
                    if (dirs[dir]) stepFocus(s, dir);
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
                wantsKeyboard = s.focus >= 0 && focusVisible;
                break;
            }
        }
        for (Screen& s : screens) s.fresh = false;
        updateTip(in, clicked, static_cast<f32>(dt));

        // State blending (hover/pressed/focus/disabled/on)
        for (Screen& s : screens)
            for (size_t i = 0; i < s.nodes.size(); ++i) {
                RNode& n = s.nodes[i];
                const Node& d = s.doc.nodes[n.src];
                if (s.isTip[n.src] && static_cast<i32>(i) != s.tip) {
                    i = n.end - 1;
                    continue;
                }
                if (!n.visible && !n.playing.empty()) advanceAnimation(n, {}, 0.0f); // starts over when it shows again
                if (s.stateIndex[n.src] < 0) {
                    if (d.hasPlay && n.visible) advanceAnimation(n, d.play, static_cast<f32>(dt)); // a node without states: only its own play line
                    continue;
                }
                const bool want = wants(s, n, d);
                if (!n.stateInit) { // appears with the screen (or a list row): from its show look; starts gone when not wanted
                    n.stateInit = true;
                    n.mix[static_cast<int>(State::Show)] = 1.0f;
                    n.mix[static_cast<int>(State::Hide)] = want ? 0.0f : 1.0f;
                } else if (want && !n.wasWanted && (!d.hasHide || gone(s, n, d))) {
                    n.mix[static_cast<int>(State::Show)] = 1.0f; // turned back on after it had gone
                }
                n.wasWanted = want;
                bool target[static_cast<int>(State::Count)] = {
                    true, s.hover == static_cast<i32>(i), s.pressed == static_cast<i32>(i),
                    s.focus == static_cast<i32>(i) && (focusVisible || focusAlways), n.disabled, n.checked, false, !want || s.closing,
                    carry.active && carry.from == keyOf(s, static_cast<i32>(i)), carry.active && carry.over == keyOf(s, static_cast<i32>(i))};
                for (size_t w = 0; w < d.whens.size(); ++w) target[static_cast<size_t>(State::When0) + w] = whenHolds(s, n, d.whens[w]);
                if (s.previewNode == static_cast<i32>(n.src)) target[static_cast<int>(s.previewState)] = true;
                if (d.hasPlay || d.playInStates) { // the animation of the last state holding a play line, else the node's own
                    const std::string* name = d.hasPlay ? &d.play : nullptr;
                    for (const StateOverride& o : d.states)
                        if (o.hasPlay && target[static_cast<size_t>(o.state)]) name = &o.play;
                    if (n.visible) advanceAnimation(n, name ? *name : std::string(), static_cast<f32>(dt));
                }
                auto rateOf = [&](f32 time, f32 delay) { return time + delay > 0 ? static_cast<f32>(dt) / (time + delay) : 1.0f; };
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
            if (!s.isVirtual[n.src] || key.src <= n.src || key.src >= s.doc.nodes[n.src].end || key.listIndex < 0 || static_cast<u32>(key.listIndex) >= n.virtualTotal) continue;
            i32 a = n.parent;
            while (a >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].widget != WidgetKind::Scroll) a = s.nodes[static_cast<size_t>(a)].parent;
            if (a < 0) continue;
            RNode& area = s.nodes[static_cast<size_t>(a)];
            const Node& d = s.doc.nodes[n.src];
            const Rows r = rowsOf(s, static_cast<i32>(i), n.rect.w - d.padding[1] - d.padding[3]);
            const bool vertical = d.column || d.wrap;
            const f32 at = static_cast<f32>(static_cast<u32>(key.listIndex) / r.perLine) * (vertical ? r.stepY : r.stepX);
            const f32 start = vertical ? n.rect.y + d.padding[0] - area.rect.y + area.scroll : n.rect.x + d.padding[3] - area.rect.x + area.scroll;
            const f32 view = vertical ? area.rect.h : area.rect.w;
            area.scroll = std::clamp(start + at - view * 0.5f, 0.0f, std::max(0.0f, area.contentExtent - view));
            arrange(s);
            return indexOf(s, key);
        }
        return -1;
    }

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
        const i32 next = neighbor(s, s.focus, dir);
        if (next >= 0) {
            s.focus = next;
            scrollIntoView(s, next);
        }
    }

    void editText(Screen& s, const FrameInput& in) {
        RNode& n = s.nodes[static_cast<size_t>(s.editing)];
        const Node& d = s.doc.nodes[n.src];
        Value v;
        if (!n.visible || n.disabled || d.widget != WidgetKind::TextInput || !resolve(s, n, d.field, v) ||
            v.kind != ValueKind::String) {
            s.editing = -1;
            return;
        }
        std::string& value = *static_cast<std::string*>(v.data);
        for (u32 i = 0; i < in.backspaces && !value.empty(); ++i) { // the last character (including UTF-8 continuation bytes)
            size_t end = value.size() - 1;
            while (end > 0 && (static_cast<u8>(value[end]) & 0xC0) == 0x80) --end;
            value.resize(end);
        }
        u32 count = utf8Length(value);
        static const std::string kNoText;
        const std::string& text = in.text ? *in.text : kNoText;
        for (size_t at = 0; at < text.size();) { // appends UTF-8 as is up to the max character count
            size_t len = 1;
            while (at + len < text.size() && (static_cast<u8>(text[at + len]) & 0xC0) == 0x80) ++len;
            if (count < d.maxLength) {
                value.append(text, at, len);
                ++count;
            }
            at += len;
        }
        if (in.enter) {
            emit(s, s.editing, d.action.empty() ? "submit" : d.action, d.field);
            s.editing = -1;
        } else if (in.escape) {
            s.editing = -1;
        }
    }

    // After an atlas restart, shaped text holds glyph atlas coordinates that now belong to other glyphs: shape it again
    void syncAtlas() {
        if (atlas.rebuilds() == atlasRebuilds) return;
        atlasRebuilds = atlas.rebuilds();
        for (Screen& s : screens)
            for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
    }

    void reloadChanged() {
        const u64 tt = host.fileTime(kThemeFile);
        const bool themeChanged = tt != themeTime;
        if (themeChanged) {
            themeTime = tt;
            std::vector<std::string> errors;
            loadTheme(theme, host, &errors);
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
void System::closeAll() { m->screens.clear(); }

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

void System::update(const FrameInput& in, const Viewport& viewport, f64 dt) {
    m->viewX = viewport.x;
    m->viewY = viewport.y;
    m->viewW = std::max(1.0f, viewport.width);
    m->viewH = std::max(1.0f, viewport.height);
    std::copy(viewport.safe, viewport.safe + 4, m->viewSafe);
    for (Screen& s : m->screens) {
        s.originX = m->viewX;
        s.originY = m->viewY;
    }
    m->update(in, dt);
    m->world.clear();
}

const std::vector<Action>& System::actions() const { return m->actions; }
bool System::wantsMouse() const { return m->wantsMouse; }
bool System::wantsKeyboard() const { return m->wantsKeyboard; }
bool System::editingText(std::string& value, u32& maxLength) const { return m->editingValue(value, maxLength); }

void System::setCamera(const f32 viewProj[16]) { std::memcpy(m->viewProj, viewProj, sizeof(m->viewProj)); }

void System::drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, bool clampToEdges) {
    m->world.push_back({templateScreen, x, y, z, viewModel, clampToEdges});
}

const std::vector<Quad>& System::render() {
    std::vector<Screen*>& order = m->order;
    order.clear();
    for (Screen& s : m->screens) order.push_back(&s);
    sortByLayer(order, false);
    const f32 noClip[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
    // An atlas that can't hold one frame restarts while quads are emitted (Atlas::image, glyph rebake); quads emitted before that point
    // at regions that now hold other pictures, so the frame is drawn once more against the fresh atlas. Only once: a working set that
    // can't fit would restart on every pass.
    for (int pass = 0; pass < 2; ++pass) {
        m->atlas.beginFrame();
        m->syncAtlas();
        const u32 rebuildsBefore = m->atlas.rebuilds();
        m->quads.clear();
        m->quadBoxes.clear();
        m->masks.clear();
        m->maskBoxes.clear();
        // World-space UI first (below screen UI)
        for (const WorldDraw& w : m->world) {
            Screen* s = m->find(w.screen);
            if (!s || s->doc.nodes.empty()) continue;
            const f32(&vp)[4][4] = m->viewProj;
            const f32 cx = w.x * vp[0][0] + w.y * vp[1][0] + w.z * vp[2][0] + vp[3][0];
            const f32 cy = w.x * vp[0][1] + w.y * vp[1][1] + w.z * vp[2][1] + vp[3][1];
            const f32 cw = w.x * vp[0][3] + w.y * vp[1][3] + w.z * vp[2][3] + vp[3][3];
            if (cw <= 1e-4f && !w.clamp) continue; // behind the camera
            f32 nx = cx / std::max(cw, 1e-4f), ny = cy / std::max(cw, 1e-4f);
            if (cw <= 1e-4f) {
                nx = -nx;
                ny = -ny;
            }
            if (!w.clamp && (nx < -1.2f || nx > 1.2f || ny < -1.2f || ny > 1.2f)) continue;
            if (w.clamp) {
                nx = std::clamp(nx, -0.95f, 0.95f);
                ny = std::clamp(ny, -0.95f, 0.95f);
            }
            const f32 px = m->viewX + (nx * 0.5f + 0.5f) * m->viewW, py = m->viewY + (0.5f - ny * 0.5f) * m->viewH;
            const Model keep = s->vm;
            s->vm = w.vm;
            const f32 bw = std::max(1.0f, s->doc.boardW), bh = std::max(1.0f, s->doc.boardH);
            const f32 k = std::min(m->viewW / 1920.0f, m->viewH / 1080.0f) * m->uiScale; // scale relative to the reference screen
            if (s->rebuild || !m->rebind(*s)) m->rebuild(*s);
            s->scale = k;
            s->rootW = bw;
            s->rootH = bh;
            m->layout(*s, bw, bh);
            s->originX = px - bw * 0.5f * k;
            s->originY = py - bh * 0.5f * k;
            m->emitNode(*s, 0, 1.0f, noClip);
            s->vm = keep; // nodes keep pointing at this draw's view model until the next draw rebinds them
        }
        for (Screen* s : order) {
            if (s->worldTemplate || s->doc.nodes.empty()) continue;
            s->originX = m->viewX;
            s->originY = m->viewY;
            m->prepare(*s, m->viewW, m->viewH);
            if (s->nodes[0].visible) m->emitNode(*s, 0, 1.0f, noClip);
            if (s->tip >= 0 && s->nodes[static_cast<size_t>(s->tip)].visible) m->emitNode(*s, s->tip, 1.0f, noClip);
        }
        m->emitCarried();
        if (m->atlas.rebuilds() == rebuildsBefore) break;
    }
    if (!m->masks.empty()) { // the masks go first: number n is quads[n - 1]
        m->quads.insert(m->quads.begin(), m->masks.begin(), m->masks.end());
        m->quadBoxes.insert(m->quadBoxes.begin(), m->maskBoxes.begin(), m->maskBoxes.end());
    }
    m->lastQuadCount = static_cast<u32>(m->quads.size());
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
        s.originX = m->viewX;
        s.originY = m->viewY;
        m->prepare(s, m->viewW, m->viewH);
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
            const bool overflow = text && n.visible && (n.shaped.truncated || (n.shaped.width > n.rect.w + 0.5f && !d.squeeze) || n.shaped.height > n.rect.h + 0.5f);
            NodeBox b{d.name, d.id, n.rect.x, n.rect.y, n.rect.w, n.rect.h, d.depth, n.visible, text, n.src, overflow};
            if (text)
                for (const TextRun& r : n.shaped.runs) b.fontSize = b.fontSize > 0.0f ? std::min(b.fontSize, r.size) : r.size;
            b.disabled = n.disabled || (n.parent >= 0 && out[static_cast<size_t>(n.parent)].disabled); // parents come first
            out.push_back(std::move(b));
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
    if (s->rebuild) m->prepare(*s, m->viewW, m->viewH);
    m->stepFocus(*s, direction);
}

FocusMap System::focusMap(ScreenId screen) {
    FocusMap map;
    Screen* s = m->find(screen);
    if (!s) return map;
    if (s->rebuild) m->prepare(*s, m->viewW, m->viewH);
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
        stop.x = n.rect.x, stop.y = n.rect.y, stop.w = n.rect.w, stop.h = n.rect.h;
        stop.adjusts = d.widget == WidgetKind::Slider || d.widget == WidgetKind::Select;
        map.stops.push_back(std::move(stop));
    }
    if (map.stops.empty()) return map;
    for (size_t i = 0; i < map.stops.size(); ++i)
        for (int dir = 0; dir < 4; ++dir) {
            if (dir >= 2 && map.stops[i].adjusts) continue;
            const i32 to = m->neighbor(*s, nodeOf[i], dir);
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

void System::setFocusVisible(bool always) { m->focusAlways = always; }
u32 System::quadCount() const { return m->lastQuadCount; }
const std::vector<u32>& System::quadBoxes() const { return m->quadBoxes; }

std::string System::textOf(ScreenId screen, const std::string& nodeName) const {
    const Screen* s = m->find(screen);
    if (!s) return {};
    for (const RNode& n : s->nodes)
        if (s->doc.nodes[n.src].name == nodeName) return n.text;
    return {};
}

bool System::press(ScreenId screen, const std::string& nodeName) {
    Screen* s = m->find(screen);
    if (!s) return false;
    if (s->rebuild) m->prepare(*s, m->viewW, m->viewH);
    // "name#k": the k-th (from 0) widget of that name, for list items that share their template's name
    std::string_view name = nodeName;
    size_t skip = 0;
    if (const size_t hash = nodeName.rfind('#'); hash != std::string::npos && hash + 1 < nodeName.size()) {
        name = std::string_view(nodeName).substr(0, hash);
        skip = static_cast<size_t>(std::strtoul(nodeName.c_str() + hash + 1, nullptr, 10));
    }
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
    if (s->rebuild) m->prepare(*s, m->viewW, m->viewH);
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
