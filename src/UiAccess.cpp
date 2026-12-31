// Screen reader: what a node is and says
#include "UiImpl.h"

namespace mkui {

// ---------------------------------------------------------------- Screen reader
AccessRole System::Impl::roleOf(const Node& d, const RNode& n) {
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

void System::Impl::textsIn(const Screen& s, i32 index, std::string& out) const {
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

AccessNode System::Impl::accessOf(Screen& s, i32 index) {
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
    if (!d.value.empty() && !a.secret) {
        a.value.clear();
        std::string text;
        expandText(s, index, host.text(d.value), text);
        appendPlainText(a.value, text);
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

void System::Impl::accessIn(Screen& s, i32 index, i32 parent, std::vector<AccessNode>& out) {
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

std::string System::Impl::spoken(const AccessNode& a) const {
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

// The first heading that shows ("role heading"), else the label of the board
std::string System::Impl::headingOf(Screen& s) {
    std::string out;
    for (size_t i = 0; i < s.nodes.size(); ++i) {
        const Node& d = s.doc.nodes[s.nodes[i].src];
        if (d.role != AccessRole::Heading && !(i == 0 && !d.label.empty())) continue;
        if (!s.nodes[i].visible) continue;
        if (!d.label.empty()) expandText(s, static_cast<i32>(i), host.text(d.label), out);
        else textsIn(s, static_cast<i32>(i), out);
        if (!out.empty()) break;
    }
    return out;
}

// What to say this frame: the screen that came on top, where the focus went, the new value there, and "live" nodes that changed
void System::Impl::announce() {
    order.clear();
    for (Screen& s : screens)
        if ((!s.worldTemplate || (s.panel && s.id == panelFocus)) && !s.closing) order.push_back(&s);
    sortByLayer(order, true);
    for (size_t i = 1; i < order.size(); ++i)
        if (order[i]->panel && order[i]->id == panelFocus) std::swap(order[0], order[i]);
    Screen* top = nullptr;
    for (Screen* s : order)
        if (!top && s->focus >= 0 && static_cast<size_t>(s->focus) < s->nodes.size()) top = s;
    bool headed = false;
    ScreenId titled = kNoScreen;
    for (Screen* s : order) {
        const std::string heading = headingOf(*s);
        if (heading.empty()) continue;
        titled = s->id;
        if (titled != saidScreen) announcements.push_back({heading, true}), headed = true;
        break;
    }
    saidScreen = titled;
    if (top) {
        const i32 at = top->focus;
        AccessNode a = accessOf(*top, at);
        if (a.row < 0 && top->nodes[static_cast<size_t>(at)].place >= 0) // a widget in a row: the row's place
            for (i32 p = top->nodes[static_cast<size_t>(at)].parent; p >= 0 && a.row < 0; p = top->nodes[static_cast<size_t>(p)].parent)
                if (const AccessNode row = accessOf(*top, p); row.row >= 0) a.row = row.row, a.rows = row.rows;
        const std::string now = a.value + (a.checked ? "1" : "0");
        if (!(saidAt == keyOf(*top, at))) announcements.push_back({spoken(a), !headed}); // after the heading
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
    announcements.insert(announcements.end(), told.begin(), told.end());
    told.clear();
}

void System::Impl::stepFocus(Screen& s, int dir) {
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
        activate(s, s.focus, dir == 2 ? -1 : 1, true);
        return;
    }
    if (padHeld && padHeld == keyOf(s, s.focus)) { // a pad taken hold of with confirm
        const RNode& n = s.nodes[static_cast<size_t>(s.focus)];
        const Node& d = s.doc.nodes[n.src];
        const f32 x = padShare(s, n, d, 0), y = padShare(s, n, d, 1);
        setPad(s, s.focus, x + (dir == 2 ? -0.05f : dir == 3 ? 0.05f : 0.0f), y + (dir == 0 ? -0.05f : dir == 1 ? 0.05f : 0.0f));
        return;
    }
    if (w == WidgetKind::Sizer && dir >= 2) {
        dragSizer(s, s.focus, std::max(widthGroup(s, s.doc.nodes[s.nodes[static_cast<size_t>(s.focus)].src].sizes).used + (dir == 2 ? -10.0f : 10.0f), 1.0f));
        return;
    }
    if (dir >= 2 && s.nodes[static_cast<size_t>(s.focus)].fold) { // on a row of a tree, or on what folds it
        const RNode& n = s.nodes[static_cast<size_t>(s.focus)];
        if ((s.doc.nodes[n.src].folds || listOf(s, s.focus) == n.parent) && toggleFold(s, s.focus, dir == 2 ? 1 : 0)) return;
    }
    const i32 next = neighbor(s, s.focus, dir);
    if (next >= 0) {
        s.focus = next;
        scrollIntoView(s, next);
    }
}

} // namespace mkui
