// Bindings: fields, "when" rules, machines, texts with fields and prompts, the rows of lists, and keeping nodes when data changes
#include "UiImpl.h"

namespace mkui {

// ---------------------------------------------------------------- Bindings
bool System::Impl::resolve(Screen& s, const RNode& n, const std::string& path, Value& v) {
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
    if (n.fold && (path == "row.folded" || path == "row.parent")) { // of a "foldBy" list
        const bool parent = path == "row.parent";
        rowFacts[parent] = parent ? n.fold != static_cast<u8>(Fold::Leaf) : n.fold == static_cast<u8>(Fold::Closed);
        v = {};
        v.kind = ValueKind::Bool, v.size = 1, v.data = &rowFacts[parent];
        return true;
    }
    return false;
}

void System::Impl::bindingError(Screen& s, const std::string& message) {
    for (const std::string& e : s.bindingErrors)
        if (e == message) return;
    s.bindingErrors.push_back(message);
    warn("UI " + s.path + ": " + message);
}

void System::Impl::missingField(Screen& s, std::string_view path, const char* where) {
    if (!s.vm) return;
    std::string message = "no field '" + std::string(path) + "' in " + binder.typeName(s.vm);
    if (where) message += where;
    bindingError(s, message);
}

// Moves a node's animation clock: a new name restarts it, no name stops it
void System::Impl::advanceAnimation(RNode& n, const std::string& name, f32 dt) {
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
f32 System::Impl::waitOf(const Screen& s, i32 index) {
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
void System::Impl::playOn(Screen& s, i32 index, const std::string& name, f32 dt) {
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
void System::Impl::enterState(Screen& s, size_t machine, u32 state) {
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

void System::Impl::runMachines(Screen& s, f32 dt) {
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
void System::Impl::setLocals(Screen& s, const Node& d) {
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

// A "when" condition against the view model (a missing field does not hold)
bool System::Impl::whenHolds(Screen& s, const RNode& n, const WhenRule& w) {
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

bool System::Impl::flag(Screen& s, const RNode& n, const std::string& field) {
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

void System::Impl::appendOptionLabel(Screen& s, i32 index, std::string& out) { // current selection of the nearest select box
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
void System::Impl::appendMapped(Screen& s, std::string& out, const Value& v, std::string_view mapName) {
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
void System::Impl::resolveText(Screen& s, i32 index, std::string& out) {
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

// The {field}s of a text
void System::Impl::expandText(Screen& s, i32 index, const std::string& source, std::string& out, bool inTip) {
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
void System::Impl::appendCounting(std::string& out, RNode& n, size_t which, const Value& v, std::string_view spec) {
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

namespace {
// "Settings (<action:menu.settings>)" where nothing is bound: just "Settings", without the empty brackets and the space before them.
// rest: what follows the prompt; i: the last character read, moved over the closing bracket
bool dropBrackets(std::string& before, std::string_view rest, size_t& i) {
    for (const auto& [open, close] : {std::pair<std::string_view, std::string_view>{"(", ")"}, {"\xEF\xBC\x88", "\xEF\xBC\x89"}}) { // also full width
        if (!before.ends_with(open) || !rest.starts_with(close)) continue;
        before.resize(before.size() - open.size());
        while (!before.empty() && before.back() == ' ') before.pop_back();
        i += close.size();
        return true;
    }
    return false;
}
} // namespace

// "<action:name>": the inputs bound to the action, each as the theme's picture or text for it, or its name on a keycap
void System::Impl::expandPrompts(Screen& s, const Node& d, std::string& text) {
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
        } else if (inputsBuf.empty() && dropBrackets(promptBuf, src.substr(close + 1), i)) {
            continue;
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

void System::Impl::appendInput(const Node& d, std::string_view input) {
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
u32 System::Impl::listCount(Screen& s, const RNode& n, const Node& d, Value& list) {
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

// The value of a field as text, in lower case (Latin letters)
void System::Impl::readLower(Screen& s, const RNode& n, const std::string& field, std::string& out) {
    out.clear();
    Value v;
    if (!resolve(s, n, field, v)) return missingField(s, field);
    appendValue(out, v, {}, binder, locale);
    for (char& c : out) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

void System::Impl::makeRows(Screen& s, const RNode& n, const Node& d, const Value& list, u32 count, std::vector<RowView>& out) {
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
    f64 away = 1e300, depth = 0; // rows deeper than this are folded away; how deep this one is
    bool last = false;           // the last row put out can still turn out to have rows of its own
    f64 lastDepth = 0;
    for (const RowPick& pick : picks) {
        probe.item = itemOf(list, pick.index);
        if (!w.foldField.empty()) {
            Value v;
            depth = resolve(s, probe, w.foldField, v) ? numberOf(v) : (missingField(s, w.foldField), 0.0);
            if (last && depth > lastDepth) {
                RowView& parent = out.back();
                const bool closed = w.foldClosed != (std::find(s.folded.begin(), s.folded.end(), Screen::Folded{n.src, n.listIndex, foldKey(parent)}) != s.folded.end());
                parent.fold = closed ? Fold::Closed : Fold::Open;
                if (closed) away = lastDepth;
            }
            last = false;
            if (depth > away) continue;
            away = 1e300;
        }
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
        out.push_back({pick.index, fits, key, w.foldField.empty() ? Fold::None : Fold::Leaf});
        last = !w.foldField.empty(), lastDepth = depth;
    }
    probe.item = {};
    if (picks.empty() && empty) out.push_back({RowView::kNoItem, empty, 0});
}

void System::Impl::buildSubtree(Screen& s, u32 docIndex, i32 parent, Model item, i32 listIndex, u64 rowKey, i32 rowPlace, u8 fold) {
    const u32 index = static_cast<u32>(s.nodes.size());
    RNode r;
    r.src = docIndex;
    r.parent = parent;
    r.item = item;
    r.listIndex = listIndex;
    r.rowKey = rowKey;
    r.place = rowPlace;
    r.fold = fold;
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
                buildSubtree(s, row.src, static_cast<i32>(index), none ? item : itemOf(list, row.index), none ? listIndex : static_cast<i32>(row.index), row.key, static_cast<i32>(k), static_cast<u8>(row.fold));
            }
        else if (templ < d.end && list.elementKind == ValueKind::Struct)
            for (u32 k = first; k < last; ++k)
                buildSubtree(s, templ, static_cast<i32>(index), itemOf(list, k), static_cast<i32>(k), rowKeyIn(s.nodes[index], k), static_cast<i32>(k));
    } else {
        for (u32 c = docIndex + 1; c < d.end; c = s.doc.nodes[c].end) buildSubtree(s, c, static_cast<i32>(index), item, listIndex, rowKey, rowPlace, fold);
    }
    s.nodes[index].end = static_cast<u32>(s.nodes.size());
}

i32 System::Impl::listOf(const Screen& s, i32 index) {
    for (i32 a = s.nodes[static_cast<size_t>(index)].parent; a >= 0; a = s.nodes[static_cast<size_t>(a)].parent)
        if (s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].widget == WidgetKind::List) return a;
    return -1;
}

// Folds the rows below a node's row away or shows them again. want: 0 shows, 1 folds, -1 the other of the two. false: it changes nothing
bool System::Impl::toggleFold(Screen& s, i32 index, int want) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    if (n.fold != static_cast<u8>(Fold::Open) && n.fold != static_cast<u8>(Fold::Closed)) return false;
    if (want >= 0 && (n.fold == static_cast<u8>(Fold::Closed)) == (want == 1)) return false;
    const i32 list = listOf(s, index);
    if (list < 0 || n.place < 0) return false;
    const RNode& ln = s.nodes[static_cast<size_t>(list)];
    if (static_cast<u32>(n.place) >= ln.rowsCount) return false;
    const Screen::Folded row{ln.src, ln.listIndex, foldKey(s.rows[ln.rowsAt + static_cast<u32>(n.place)])};
    if (const auto at = std::find(s.folded.begin(), s.folded.end(), row); at != s.folded.end()) s.folded.erase(at);
    else s.folded.push_back(row);
    return true; // the next look at the lists makes the rows anew
}

// Keeps the quads of a row that went away: its data may be gone, so it can't be drawn again
void System::Impl::keepLeaving(Screen& s, const std::vector<RNode>& old, u32 index) {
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

void System::Impl::emitLeaving(Screen& s, i32 index, const f32 clip[4], f32 opacity) {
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
        u32 inside = 0; // a layer fades as a whole
        for (Quad q : l.quads) {
            q.rect[0] += dx, q.rect[1] += dy;
            const bool layer = (q.flags & kQuadKinds) == kQuadLayer;
            if (layer && (q.flags & kQuadLayerEnd)) --inside;
            for (int i = 0; i < 4; ++i) q.clip[i] = i < 2 ? std::max(q.clip[i] + (i ? y : x), clip[i]) : std::min(q.clip[i] + (i == 3 ? y : x), clip[i]);
            const f32 left = inside ? 1.0f : (1.0f - t) * opacity;
            q.color0 = withAlpha(q.color0, left), q.color1 = withAlpha(q.color1, left), q.strokeColor = withAlpha(q.strokeColor, left);
            q.flags = (q.flags & ~(kMaxMasks << kQuadMaskShift)) | (numbers[quadMask(q.flags)] << kQuadMaskShift);
            quads.push_back(q);
            if (layer && !(q.flags & kQuadLayerEnd)) ++inside;
        }
    }
    quadBoxes.resize(quads.size(), static_cast<u32>(index));
}

// dataChanged: the lists are others now (the screen's file and view model are the same): rows that went away may "leave"
void System::Impl::rebuild(Screen& s, bool dataChanged) {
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
                s.nodes[i].shownAt = o.shownAt, s.nodes[i].pointerPlays = o.pointerPlays;
                s.nodes[i].page = o.page;
                s.nodes[i].shownImage = o.shownImage;
                s.nodes[i].stateInit = o.stateInit;
                s.nodes[i].wasWanted = o.wasWanted;
                s.nodes[i].typeTime = o.typeTime, s.nodes[i].typeDone = o.typeDone;
                s.nodes[i].particles = o.particles, s.nodes[i].particleDue = o.particleDue;
                s.nodes[i].particleSeed = o.particleSeed, s.nodes[i].burstDone = o.burstDone;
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
bool System::Impl::rebind(Screen& s) {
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

bool System::Impl::rebindSubtree(Screen& s, u32 index, Model item, size_t& list) {
    const u32 src = s.nodes[index].src;
    if (s.isTip[src] && !item && (std::any_of(s.popups.begin(), s.popups.end(), [&](const Popup& p) { return p.src == src; }) || tipFrame(s) == static_cast<i32>(src))) {
        laterTips.push_back({index, list});
        for (u32 i = index; i < s.nodes[index].end; ++i) list += s.doc.nodes[s.nodes[i].src].widget == WidgetKind::List ? 1 : 0;
        return true;
    }
    return rebindNode(s, index, item, list);
}

bool System::Impl::rebindNode(Screen& s, u32 index, Model item, size_t& list) {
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

} // namespace mkui
