// Input: what is under the pointer, focus, scrolling, gestures, drag and drop, tooltips, panels in the world
#include "UiImpl.h"

namespace mkui {

// ---------------------------------------------------------------- Input
bool System::Impl::focusable(const Screen& s, i32 i) const {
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

// ---- Mirrored screens ("setMirrored"): laid out and used as they are written, from left to right. Only the pointer's x is turned around on the

f32 System::Impl::shownX(const Screen& s, const std::vector<RNode>& nodes, i32 i) {
    const Rect& r = nodes[static_cast<size_t>(i)].rect;
    if (!s.mirrored) return r.x;
    if (nodes[static_cast<size_t>(i)].flipped) return s.rootW - r.x - r.w;
    while (nodes[static_cast<size_t>(i)].parent >= 0 && !nodes[static_cast<size_t>(nodes[static_cast<size_t>(i)].parent)].flipped) i = nodes[static_cast<size_t>(i)].parent;
    const Rect& block = nodes[static_cast<size_t>(i)].rect; // moves as a whole
    return r.x + s.rootW - block.x * 2.0f - block.w;
}

// Every box where it shows; the same again puts them back
void System::Impl::mirror(Screen& s) {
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

void System::Impl::toLocal(const Screen& s, i32 i, f32& x, f32& y, bool moved) {
    if ((!s.bends && s.previewAnimNode < 0 && s.previewClock < 0.0f) || i < 0) return;
    const RNode& n = s.nodes[static_cast<size_t>(i)];
    const Node& d = s.doc.nodes[n.src];
    toLocal(s, n.parent, x, y, moved && !s.isTip[n.src]);
    if (keepsOrder(s, i)) x = n.rect.x * 2.0f + n.rect.w - x;
    if (!moved) return;
    RNode::ShownAt at = n.shownAt;
    if (!at.known) { // not drawn yet: where its own lines put it
        const Visual& v = d.visual;
        at.moves = movesPoints(d);
        linearOf(v.turn + n.turnBy, d.kind == NodeKind::Text ? 0.0f : v.lean, v.tilt[0], v.tilt[1], v.zoom[0], v.zoom[1], at.m);
        at.x = v.shift[0], at.y = v.shift[1];
    }
    if (!at.moves) return;
    f32* const m = at.m;
    if (n.flipped) m[1] = -m[1], m[2] = -m[2]; // turning goes the other way in a mirror
    const f32 det = m[0] * m[3] - m[1] * m[2], px = n.rect.x + n.rect.w * d.pivot[0], py = n.rect.y + n.rect.h * d.pivot[1];
    if (std::fabs(det) < 1e-6f) {
        x = y = -1e9f; // seen from the side
        return;
    }
    const f32 dx = x - px - at.x, dy = y - py - at.y;
    x = px + (m[3] * dx - m[2] * dy) / det, y = py + (m[0] * dy - m[1] * dx) / det;
}

bool System::Impl::covers(const Screen& s, i32 i, f32 pointX, f32 pointY) {
    const RNode& n = s.nodes[static_cast<size_t>(i)];
    f32 x = pointX, y = pointY;
    toLocal(s, i, x, y);
    if (!n.visible || n.shownAt.away || !n.rect.contains(x, y) || inTip(s, i) || (!s.popups.empty() && !reachable(s, i))) return false;
    if (s.isTip[n.src]) return true; // a popup isn't cut by the frames it is written in
    for (i32 a = n.parent; a >= 0; a = s.isTip[s.nodes[static_cast<size_t>(a)].src] ? -1 : s.nodes[static_cast<size_t>(a)].parent) {
        const RNode& an = s.nodes[static_cast<size_t>(a)];
        const Node& ad = s.doc.nodes[an.src];
        if (an.shownAt.away) return false;
        if (!ad.clip) continue;
        x = pointX, y = pointY;
        toLocal(s, a, x, y);
        if (!(ad.clipRound ? insideRound(an.rect, ad.visual.radii, x, y) : an.rect.contains(x, y))) return false;
    }
    return true;
}

bool System::Impl::isPanel(const Node& d) {
    if (d.kind != NodeKind::Frame || d.visual.fill.kind == PaintKind::None) return false;
    for (const PaintStop& p : d.visual.fill.stops)
        if (p.color.rgba >> 24) return true;
    return (d.visual.fill.c0.rgba >> 24) > 0;
}

// The topmost node at a point that fits, looking through what isn't a widget or a filled panel. covered: something of the screen is there
template <class Fits>
i32 System::Impl::nodeAt(const Screen& s, f32 x, f32 y, bool& covered, const Fits& fits) const {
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

i32 System::Impl::disabledAt(const Screen& s, f32 x, f32 y) const {
    bool covered = false;
    return nodeAt(s, x, y, covered, [&](i32 k) {
        const RNode& n = s.nodes[static_cast<size_t>(k)];
        const WidgetKind w = s.doc.nodes[n.src].widget;
        return n.disabled && w != WidgetKind::None && w != WidgetKind::Scroll && w != WidgetKind::List;
    });
}

// The widget of a "radialPick" frame that lies in a direction from its middle, -1: none
i32 System::Impl::radialAt(const Screen& s, i32 frame, f32 dx, f32 dy) const {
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

i32 System::Impl::hit(Screen& s, f32 x, f32 y, bool& blocks) {
    blocks = false;
    for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        const Node& d = s.doc.nodes[n.src];
        if (!d.radialPick || !covers(s, i, x, y)) continue;
        f32 ox = x, oy = y;
        toLocal(s, i, ox, oy);
        const f32 dx = ox - n.rect.x - n.rect.w * 0.5f, dy = oy - n.rect.y - n.rect.h * 0.5f, dead = (d.layout == LayoutKind::Radial ? d.radialRadius : n.rect.w * 0.5f) * 0.25f;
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

void System::Impl::emit(Screen& s, i32 index, const std::string& name, const std::string& field) {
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

// Asks for the sound the node, else the theme, has for this
void System::Impl::soundOf(Screen& s, u32 src, SoundOn on) {
    if (src >= s.doc.nodes.size()) return;
    const Node& d = s.doc.nodes[src];
    const auto same = [&](const Sound& x) { return x.on == on; };
    const std::string* event = nullptr;
    if (const auto own = std::find_if(d.sounds.begin(), d.sounds.end(), same); own != d.sounds.end()) event = &own->event;
    else if ((src > 0 || s.doc.navigation) && !(on == SoundOn::Change && d.widget == WidgetKind::TextInput)) // a HUD that shows makes none, and typing neither
        if (const auto usual = std::find_if(theme.sounds.begin(), theme.sounds.end(), same); usual != theme.sounds.end()) event = &usual->event;
    if (!event || event->empty()) return;
    if (on == SoundOn::Change) { // a slider that is dragged: not every frame
        constexpr f64 kChangeEvery = 0.05;
        if (time - lastChange < kChangeEvery && time >= lastChange) return;
        lastChange = time;
    }
    for (const SoundCue& c : nextSounds)
        if (c.event == *event && c.player == actingPlayer) return; // once is enough
    nextSounds.push_back({*event, on, s.id, d.name, actingPlayer});
}

void System::Impl::activate(Screen& s, i32 index, i32 step, bool adjusts) {
    RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    Value v;
    if (d.widget != WidgetKind::Slider && (d.widget != WidgetKind::None || keyLink || overLink)) soundOf(s, n.src, adjusts ? SoundOn::Change : SoundOn::Press);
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
    case WidgetKind::Sizer: // a click does nothing; confirm goes back to the width of the widest
        if (focusVisible) dragSizer(s, index, 0.0f);
        break;
    case WidgetKind::None: pressLink(s, index); break;
    default: break;
    }
    if (d.widget != WidgetKind::Button && !d.localSets.empty()) setLocals(s, d);
    if (d.folds) toggleFold(s, index);
    if (d.closes) closeTop(s, d.closesAll);
    if (!d.opens.empty() && !d.opensAlt) openFrom(s, index);
}

// Puts a pad's point at a share of its box. true if it moved
bool System::Impl::setPad(Screen& s, i32 index, f32 x, f32 y) {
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
    if (changed) emit(s, index, d.action.empty() ? "changed" : d.action, d.field), soundOf(s, n.src, SoundOn::Change);
    return changed;
}

bool System::Impl::setSlider(Screen& s, i32 index, f64 value) { // true if the value changed and an action was fired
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
    soundOf(s, n.src, SoundOn::Change);
    return true;
}

// Nearest widget in a direction (0 up, 1 down, 2 left, 3 right)
// Scroll every scroll area holding the node so it's in view (keyboard/gamepad focus; the wheel scrolls directly)
void System::Impl::scrollIntoView(Screen& s, i32 index, bool smooth) {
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

// Where a "scrollSnap" area rests near a scroll position (dir 0), or the next place before (-1) or after (1) it
f32 System::Impl::snapPoint(const Screen& s, i32 index, f32 from, int dir) const {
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
        if (const RowSizes* z = sizesOf(s, holder); z && !z->starts.empty()) {
            const f32 first = start + n.scroll - lead, at = from - first;
            const auto begin = z->starts.begin(), end = z->starts.end() - 1;
            const auto after = std::upper_bound(begin, end, at + (dir > 0 ? 1.0f : 0.0f)); // the first row that starts behind it
            const f32 next = after == end ? 1e30f : *after, here = after == begin ? 0.0f : *(after - 1);
            const f32 before = after - begin >= 2 && here > at - 1.0f ? *(after - 2) : here;
            return std::clamp(first + (dir > 0 ? next : dir < 0 ? before : at - here <= next - at ? here : next), 0.0f, most);
        }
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
void System::Impl::glide(Screen& s, f32 dt) {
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
void System::Impl::syncPage(Screen& s, RNode& n, const Node& d, bool dragged) {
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
bool System::Impl::wheelScroll(Screen& s, f32 lx, f32 ly, f32 wheel) {
    for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
        const RNode& under = s.nodes[static_cast<size_t>(i)];
        if (s.doc.nodes[under.src].widget != WidgetKind::Scroll || !under.visible || !inBox(s, i, lx, ly) || !reachable(s, i)) continue;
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
i32 System::Impl::pressBar(Screen& s, f32 lx, f32 ly) {
    for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i > 0; --i) {
        const RNode& n = s.nodes[static_cast<size_t>(i)];
        if (!s.doc.nodes[n.src].thumb || !n.visible || n.thumbTarget < 0 || n.parent < 0 || !reachable(s, i)) continue;
        RNode& area = s.nodes[static_cast<size_t>(n.thumbTarget)];
        const Node& ad = s.doc.nodes[area.src];
        if (ad.widget != WidgetKind::Scroll) continue;
        constexpr f32 kReach = 4.0f; // thin bars are hard to hit
        f32 x = lx, y = ly;
        toLocal(s, i, x, y);
        const Rect grown{n.rect.x - kReach, n.rect.y - kReach, n.rect.w + kReach * 2.0f, n.rect.h + kReach * 2.0f};
        const f32 at = ad.scrollHorizontal ? x : y, start = ad.scrollHorizontal ? n.rect.x : n.rect.y;
        if (grown.contains(x, y)) {
            bar = {keyOf(s, i), at - start};
            area.gliding = false, area.scrollSpeed = 0.0f;
            return i;
        }
        bool around = false; // the thumb lies on the area itself: there is no bar to press
        for (i32 a = n.thumbTarget; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent) around |= a == n.parent;
        if (around || !inBox(s, n.parent, lx, ly)) continue;
        const f32 from = area.gliding ? area.scrollTarget : area.scroll, page = viewOf(area, ad) * 0.9f;
        area.scrollTarget = std::clamp(from + (at < start ? -page : page), 0.0f, mostScroll(area, ad));
        area.gliding = true, area.scrollSpeed = 0.0f;
        return i;
    }
    return -1;
}

void System::Impl::dragBar(Screen& s, f32 lx, f32 ly) {
    const i32 i = indexOf(s, bar.thumb);
    if (i < 0) return;
    toLocal(s, i, lx, ly);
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

i32 System::Impl::neighbor(Screen& s, i32 from, int dir) {
    const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(from)].src];
    if (!d.focusNext[dir].empty()) {
        const i32 named = findByName(s, d.focusNext[dir]);
        if (named >= 0) return named;
    }
    const Rect a = s.nodes[static_cast<size_t>(from)].rect;
    const f32 ax = a.x + a.w * 0.5f, ay = a.y + a.h * 0.5f;
    i32 best = -1;
    f32 bestScore = 1e30f;
    for (i32 group = focusGroupOf(s, from);; group = focusGroupOf(s, group)) { // in the innermost "focusGroup", then further out
        const size_t begin = group < 0 ? 0 : static_cast<size_t>(group) + 1, end = group < 0 ? s.nodes.size() : s.nodes[static_cast<size_t>(group)].end;
        for (size_t i = begin; i < end; ++i) {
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
        if (best >= 0 || group < 0) break;
    }
    return best < 0 ? best : enterGroup(s, best, from);
}

i32 System::Impl::focusGroupOf(const Screen& s, i32 i) {
    for (i32 a = s.nodes[static_cast<size_t>(i)].parent; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent)
        if (s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].focusGroup) return a;
    return -1;
}

i32 System::Impl::groupWithout(const Screen& s, i32 i, i32 outside) {
    i32 found = -1;
    for (i32 g = focusGroupOf(s, i); g >= 0 && !(outside > g && outside < static_cast<i32>(s.nodes[static_cast<size_t>(g)].end)); g = focusGroupOf(s, g)) found = g;
    return found;
}

// Going from one node to another: into a "focusGroup" it goes to the node that had the focus there last
i32 System::Impl::enterGroup(Screen& s, i32 to, i32 from) {
    const i32 group = groupWithout(s, to, from);
    if (group < 0) return to;
    const NodeKey key = keyOf(s, group);
    for (const FocusMemory& m : s.memories) {
        if (!(m.group == key)) continue;
        const NodeKey last = m.last;
        i32 at = indexOf(s, last);
        if (at < 0) at = bringBack(s, last); // its row had been scrolled away
        return at >= 0 && focusable(s, at) ? at : indexOf(s, key) == group ? to : -1;
    }
    return to;
}

void System::Impl::rememberFocus(Screen& s) {
    if (s.focus < 0 || static_cast<size_t>(s.focus) >= s.nodes.size()) return;
    for (i32 g = focusGroupOf(s, s.focus); g >= 0; g = focusGroupOf(s, g)) {
        const NodeKey key = keyOf(s, g);
        const auto at = std::find_if(s.memories.begin(), s.memories.end(), [&](const FocusMemory& m) { return m.group == key; });
        if (at == s.memories.end()) s.memories.push_back({key, keyOf(s, s.focus)});
        else at->last = keyOf(s, s.focus);
    }
}

// The pointer or a finger holds a slider or a pad: its value goes to that point of its box
void System::Impl::dragValue(Screen& s, i32 index, f32 x, f32 y) {
    const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(index)].src];
    if (d.widget != WidgetKind::Slider && d.widget != WidgetKind::Pad) return;
    const Rect r = s.nodes[static_cast<size_t>(index)].rect;
    const f32 across = (x - r.x) / std::max(r.w, 1.0f);
    const bool changed = d.widget == WidgetKind::Slider ? setSlider(s, index, d.sliderMin + static_cast<f64>(std::clamp(across, 0.0f, 1.0f)) * (d.sliderMax - d.sliderMin))
                                                        : setPad(s, index, across, (y - r.y) / std::max(r.h, 1.0f));
    if (changed) actions.back().dragging = true;
}

// A "resizes" handle: gives its columns this width, 0 their own again. true if it changed
bool System::Impl::dragSizer(Screen& s, i32 index, f32 width) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    WidthGroup& g = widthGroup(s, d.sizes);
    const f32 to = width > 0.0f ? std::clamp(width, std::max(d.sizeMin, 1.0f), std::max(d.sizeMax, 1.0f)) : 0.0f;
    if (to == g.set) return false;
    g.set = to;
    if (d.field.empty()) return true;
    Value v;
    if (!resolve(s, n, d.field, v)) return missingField(s, d.field), true;
    writeNumber(v, static_cast<f64>(to));
    emit(s, index, d.action.empty() ? "changed" : d.action, d.field);
    actions.back().dragging = true;
    return true;
}

// The fingers besides the first: each holds the widget it came down on until it is lifted
void System::Impl::useFingers(const FrameInput& in, f32 dt) {
    if (fingers.empty() && !in.fingerCount) return;
    for (Finger& f : fingers) f.here = false;
    const auto under = [&](f32 x, f32 y) -> NodeKey { // the topmost screen's widget there
        for (Screen* sp : order) {
            if (sp->nodes.empty() || sp->panel) continue;
            bool blocks = false;
            if (const i32 h = hit(*sp, boardX(*sp, x), boardY(*sp, y), blocks); h >= 0) return keyOf(*sp, h);
            if (blocks) break;
        }
        return {};
    };
    for (u32 i = 0; i < in.fingerCount; ++i) {
        const FrameInput::Finger& now = in.fingers[i];
        auto f = std::find_if(fingers.begin(), fingers.end(), [&](const Finger& o) { return o.id == now.id; });
        if (f == fingers.end()) {
            Finger made;
            made.id = now.id, made.on = under(now.x, now.y);
            if (made.on) {
                const Node& d = find(made.on.screen)->doc.nodes[made.on.src];
                if (d.widget == WidgetKind::None || d.widget == WidgetKind::Scroll || d.widget == WidgetKind::TextInput || d.widget == WidgetKind::Sizer) made.on = {};
                else made.repeatAt = d.repeatDelay;
            }
            fingers.push_back(made);
            f = fingers.end() - 1;
        }
        f->x = now.x, f->y = now.y, f->here = true;
    }
    for (size_t i = 0; i < fingers.size(); ++i) {
        Finger f = fingers[i];
        Screen* s = f.on ? find(f.on.screen) : nullptr;
        const i32 index = s && !s->closing ? indexOf(*s, f.on) : -1;
        if (index < 0 || s->nodes[static_cast<size_t>(index)].disabled || !s->nodes[static_cast<size_t>(index)].visible) {
            fingers[i].on = {};
            continue;
        }
        const Node& d = s->doc.nodes[f.on.src];
        const bool drags = d.widget == WidgetKind::Slider || d.widget == WidgetKind::Pad;
        f.over = drags || under(f.x, f.y) == f.on;
        if (f.here && drags) {
            f32 x = boardX(*s, f.x), y = boardY(*s, f.y);
            toLocal(*s, index, x, y);
            dragValue(*s, index, x, y);
        } else if (f.here && f.over && d.repeat && (d.widget == WidgetKind::Button || d.widget == WidgetKind::Step || d.widget == WidgetKind::Key)) {
            f.held += dt;
            if (f.held >= f.repeatAt) {
                activate(*s, index);
                f.again = true, f.repeatAt = std::max(f.repeatAt + std::max(d.repeatEvery, 0.01f), f.held - 0.25f);
            }
        } else if (!f.here && drags) {
            emit(*s, index, d.action.empty() ? "changed" : d.action, d.field);
        } else if (!f.here && f.over && !f.again) {
            activate(*s, index);
        }
        fingers[i] = f;
    }
    std::erase_if(fingers, [](const Finger& f) { return !f.here; });
}

// A finger on a scroll area: past kDragStart it scrolls the area and the press it started (a button under the finger) is
// dropped, so a drag never clicks. Sliders keep their drag
void System::Impl::touchScroll(Screen& s, f32 lx, f32 ly, bool mouseHere, bool clicked, bool down, i32 hitNode, bool& mouseTaken, f32 dt) {
    if (clicked && mouseHere && hitNode >= 0)
        if (const WidgetKind w = s.doc.nodes[s.nodes[static_cast<size_t>(hitNode)].src].widget; w == WidgetKind::Slider || w == WidgetKind::Pad || w == WidgetKind::Sizer) return;
    if (clicked && mouseHere) {
        drag = {};
        for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) { // the innermost scroll area under the finger
            RNode& n = s.nodes[static_cast<size_t>(i)];
            const Node& d = s.doc.nodes[n.src];
            if (d.widget != WidgetKind::Scroll || !n.visible || !inBox(s, i, lx, ly) || !reachable(s, i)) continue;
            f32 x = lx, y = ly;
            toLocal(s, i, x, y);
            const f32 at = d.scrollHorizontal ? x : y;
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
    toLocal(s, drag.node, lx, ly);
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

bool System::Impl::editingValue(std::string& out, u32& maxLength) {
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

// The node with a gesture line at the pointer
NodeKey System::Impl::gestureAt(const FrameInput& in, const Gesture* kind) const {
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

bool System::Impl::fire(const NodeKey& at, Gesture kind) {
    Screen* s = find(at.screen);
    const i32 i = s ? indexOf(*s, at) : -1;
    const std::string* action = i < 0 ? nullptr : gestureOf(s->doc.nodes[at.src], kind);
    if (!action) return false;
    emit(*s, i, *action);
    return true;
}

void System::Impl::gestures(const FrameInput& in, bool clicked, bool down, f32 dt) {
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
void System::Impl::openMenu(const FrameInput& in) {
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
void System::Impl::dropHere(Screen& s, i32 index) {
    const Screen* source = find(carry.from.screen);
    emit(s, index, s.doc.nodes[s.nodes[static_cast<size_t>(index)].src].dropAction);
    Action& a = actions.back();
    if (source && carry.from.src < source->doc.nodes.size()) a.dragNode = source->doc.nodes[carry.from.src].name;
    a.dragIndex = carry.from.listIndex;
    a.dragScreen = carry.from.screen;
}

void System::Impl::pickUp(Screen& s, i32 index, bool pad) {
    carry = {};
    carry.from = keyOf(s, index);
    carry.group = s.doc.nodes[carry.from.src].dragGroup;
    carry.active = carry.pad = pad;
}

// The pointer's side of it, after the screens took their clicks. true: the pointer is busy with it
bool System::Impl::carryPointer(const FrameInput& in, bool clicked, bool down, f32 dt) {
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
void System::Impl::scrollAtEdge(Screen& s, f32 lx, f32 ly, f32 dt) {
    constexpr f32 kEdge = 48.0f, kSpeed = 700.0f; // logical units
    for (i32 i = static_cast<i32>(s.nodes.size()) - 1; i >= 0; --i) {
        RNode& n = s.nodes[static_cast<size_t>(i)];
        const Node& d = s.doc.nodes[n.src];
        if (d.widget != WidgetKind::Scroll || !covers(s, i, lx, ly)) continue;
        toLocal(s, i, lx, ly);
        const f32 view = d.scrollHorizontal ? n.rect.w : n.rect.h, at = d.scrollHorizontal ? lx - n.rect.x : ly - n.rect.y;
        const f32 edge = std::min(kEdge, view * 0.25f);
        const f32 push = at < edge ? at - edge : at > view - edge ? at - (view - edge) : 0.0f;
        n.scroll = std::clamp(n.scroll + push / std::max(edge, 1.0f) * kSpeed * dt, 0.0f, std::max(0.0f, n.contentExtent - view));
        return;
    }
}

// ---- Tooltips: after pointing at a node, or focusing it, for a moment
void System::Impl::updateTip(const FrameInput& in, bool clicked, f32 dt) {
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

void System::Impl::navigate(const FrameInput& in, i32 player, f32 dt) {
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
        const u32 bit = 1u << (static_cast<u32>(player) & 31u);
        if (s.fresh && s.doc.navigation) confirmOf |= bit; // a confirm pressed now reaches it with the next update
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
        confirmOf |= bit;
        const NodeKey before = s.focus >= 0 && static_cast<size_t>(s.focus) < s.nodes.size() && focusVisible ? keyOf(s, s.focus) : NodeKey{};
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
        if (focusVisible && s.focus >= 0 && !(keyOf(s, s.focus) == before) && (dirs[0] || dirs[1] || dirs[2] || dirs[3] || in.tab || in.stickX != 0.0f || in.stickY != 0.0f))
            soundOf(s, s.nodes[static_cast<size_t>(s.focus)].src, SoundOn::Focus);
        if (in.pick && s.focus >= 0 && focusable(s, s.focus) && !s.nodes[static_cast<size_t>(s.focus)].draggable &&
            s.doc.nodes[s.nodes[static_cast<size_t>(s.focus)].src].opensAlt) {
            focusVisible = true;
            openFrom(s, s.focus);
            break;
        }
        // Confirm before any arrow: it presses "firstFocus". Anything else only gets the focus shown, so no choice is made unseen
        if (in.confirm && !carry.active && !(s.focus >= 0 && static_cast<size_t>(s.focus) < s.nodes.size() && focusable(s, s.focus))) {
            const i32 named = s.doc.firstFocus.empty() ? -1 : findByName(s, s.doc.firstFocus);
            if (named >= 0 && focusable(s, named)) s.focus = named;
            else {
                stepFocus(s, 1);
                if (s.focus >= 0) wantsKeyboard = true, keyboardOf |= 1u << (static_cast<u32>(player) & 31u);
                break;
            }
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
        if (s.focus >= 0 && focusVisible) wantsKeyboard = true, keyboardOf |= 1u << (static_cast<u32>(player) & 31u);
        break;
    }
}

// Tab: the next widget in the order of the file, around at the end. A text input is typed in at once, all of it selected
void System::Impl::tabFocus(Screen& s, i32 dir) {
    const i32 count = static_cast<i32>(s.nodes.size()), from = s.focus < count ? s.focus : -1;
    i32 at = from;
    i32 group = from >= 0 ? groupWithout(s, from, -1) : -1; // a "focusGroup" is one stop: on to what comes after it
    for (i32 tried = 0; tried < count * 2; ++tried) {
        if (tried == count && group >= 0) group = -1, at = from; // there is nothing else
        else if (tried == count) return;
        at = at < 0 ? (dir > 0 ? 0 : count - 1) : ((at + (dir > 0 ? 1 : -1)) % count + count) % count;
        if (!focusable(s, at) || (group >= 0 && at > group && at < static_cast<i32>(s.nodes[static_cast<size_t>(group)].end))) continue;
        if (group >= 0 || from < 0 || groupWithout(s, at, from) >= 0) at = std::max(enterGroup(s, at, from), 0);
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
void System::Impl::pointPanels(const FrameInput& in) {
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

bool System::Impl::rayThrough(f32 px, f32 py, f32 origin[3], f32 direction[3]) const {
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

// Lays a panel's screen out and takes its quads. false: it can't be seen
bool System::Impl::drawPanel(const PanelCall& call, PanelDraw& out) {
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

} // namespace mkui
