#include "UiImpl.h"

#include <span>

#include "mkui/Draw.h"

namespace mkui {

void System::Impl::ensureTheme() {
    if (themeLoaded) return;
    themeLoaded = true;
    std::vector<std::string> errors;
    loadTheme(theme, host, &errors, usedVariants);
    for (const std::string& e : errors) warn("UI: " + e);
    themeTime = host.fileTime(kThemeFile);
    orderFonts();
}

// The fonts of the language, as the theme has them ("fonts ja ...")
void System::Impl::orderFonts() {
    const std::vector<std::string>* names = theme.fontsOf(locale.language);
    if (!atlas.setFontOrder(names ? *names : std::vector<std::string>{})) return;
    for (Screen& s : screens)
        for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
}

// Whose "variant" lines count: the language's ("pt", then "pt-BR"), those of setThemeVariants, and "contrast"
void System::Impl::useVariants() {
    std::vector<std::string> used;
    const std::string plain = locale.language.substr(0, locale.language.find_first_of("-_"));
    used.push_back(plain);
    if (plain != locale.language) used.push_back(locale.language);
    used.insert(used.end(), variants.begin(), variants.end());
    if (highContrast) used.push_back("contrast");
    if (used == usedVariants) return;
    const auto shown = [&](const std::vector<std::string>& names) { // those the theme has lines for
        std::vector<std::string> out;
        for (const std::string& n : names)
            if (std::find(theme.variants.begin(), theme.variants.end(), n) != theme.variants.end()) out.push_back(n);
        return out;
    };
    const bool same = shown(used) == shown(usedVariants);
    usedVariants = std::move(used);
    if (!themeLoaded || same) return;
    themeLoaded = false;
    ensureTheme();
    for (Screen& s : screens) loadScreen(s);
}

void System::Impl::loadScreen(Screen& s) {
    ensureTheme(); // number tokens ($radius) are resolved when reading
    if (s.hasDraft) parseDocument(s.draft, s.path, s.doc, host, &theme);
    else loadDocument(s.path, s.doc, host, &theme);
    s.fileTime = host.fileTime(s.path);
    if (atlas.streaming()) requestImages(s.doc);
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
    s.rowSizes.clear();
    s.folded.clear();
    s.memories.clear();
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

// The screen's own values and machines; one that was there before a reload keeps what it was
void System::Impl::startLocals(Screen& s) {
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
void System::Impl::prepareNodes(Screen& s) {
    // A virtual list needs a scroll area around it and rows of one size
    s.isVirtual.assign(s.doc.nodes.size(), 0);
    s.hasView.assign(s.doc.nodes.size(), 0);
    s.ownHeights.assign(s.doc.nodes.size(), 0);
    for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
        const Node& d = s.doc.nodes[i];
        if (d.widget == WidgetKind::List && d.view.any()) s.hasView[i] = 1;
        if (d.rowFor != RowFor::Row && d.parent >= 0 && s.doc.nodes[static_cast<size_t>(d.parent)].widget == WidgetKind::List) s.hasView[static_cast<size_t>(d.parent)] = 2;
    }
    for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
        const Node& d = s.doc.nodes[i];
        const auto mistake = [&](const std::string& what) {
            const std::string message = s.path + ": " + d.name + ": " + what;
            if (std::find(s.doc.errors.begin(), s.doc.errors.end(), message) == s.doc.errors.end()) s.doc.errors.push_back(message);
        };
        if (!d.view.foldField.empty() && (!d.view.sort.empty() || !d.view.sortField.empty() || !d.view.group.empty()))
            mistake("foldBy shows the rows in the order of the array: no \"sort\", \"sortBy\" or \"group\"");
        if (d.folds) {
            i32 list = d.parent;
            while (list >= 0 && s.doc.nodes[static_cast<size_t>(list)].view.foldField.empty()) list = s.doc.nodes[static_cast<size_t>(list)].parent;
            if (list < 0) mistake("folds is for the rows of a list with \"foldBy\"");
        }
        if (!d.mapX.empty() || d.mapSize[0] > 0.0f) {
            const i32 up = d.parent;
            if (up < 0 || s.doc.nodes[static_cast<size_t>(up)].layout != LayoutKind::Map) mistake("mapAt and mapSize are for the children of a \"layout map\" frame");
            else if (d.mapX.empty()) mistake("mapSize needs a \"mapAt\" line for its middle");
        }
        if (d.widget == WidgetKind::Sizer && std::none_of(s.doc.nodes.begin(), s.doc.nodes.end(), [&](const Node& o) { return o.widthGroup == d.sizes; }))
            mistake("no node has \"sameWidth " + d.sizes + "\" for it to resize");
        if (!d.virtualRows) continue;
        i32 area = d.parent;
        while (area >= 0 && s.doc.nodes[static_cast<size_t>(area)].widget != WidgetKind::Scroll) area = s.doc.nodes[static_cast<size_t>(area)].parent;
        const Node* row = i + 1 < d.end ? &s.doc.nodes[i + 1] : nullptr;
        const char* problem = nullptr;
        if (d.widget != WidgetKind::List) problem = "is for lists";
        else if (area < 0) problem = "needs a scroll area around the list";
        else if (s.hasView[i] == 2 && (!d.column || d.wrap)) problem = "needs rows of one template (no \"rowFor\"), except in a column";
        else if (d.layout != LayoutKind::Flex || d.reverse) problem = "needs \"layout column\", \"layout row\" or \"layout row wrap\"";
        else if (s.doc.nodes[static_cast<size_t>(area)].scrollHorizontal != (!d.column && !d.wrap) || (d.column && d.wrap)) problem = "needs a layout that grows the way its scroll area scrolls";
        else if (row && (d.wrap ? row->hMode : d.column ? SizeMode::Fixed : row->wMode) != SizeMode::Fixed) problem = "needs rows with a fixed size along the scrolling, except in a column";
        else if (row && d.wrap && row->wMode != SizeMode::Fixed) problem = "needs cells with a fixed width to wrap them";
        if (!problem) {
            s.isVirtual[i] = row ? 1 : 0; // without a row there is nothing to measure
            if (row && d.column && !d.wrap) s.ownHeights[i] = s.hasView[i] == 2 || row->hMode != SizeMode::Fixed || row->ratio > 0.0f;
            continue;
        }
        mistake(std::string("virtual ") + problem);
    }
    // Build per-state drawing values in advance
    s.stateVisuals.clear();
    s.stateIndex.assign(s.doc.nodes.size(), -1);
    u32 maxDepth = 0;
    s.bends = s.hasLeave = false;
    for (size_t i = 0; i < s.doc.nodes.size(); ++i) {
        Node& d = s.doc.nodes[i];
        s.hasLeave |= d.leaveTime > 0.0f;
        s.bends |= movesPoints(d) || d.mirror == Node::MirrorMode::Off || d.hasPlay || d.playInStates || d.moveTime > 0.0f;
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
            s.bends |= !movedByPointer(static_cast<State>(st)) && !sameMove(copy.visual, d.visual);
            visuals[static_cast<size_t>(st)] = copy.visual;
        }
        s.stateIndex[i] = static_cast<i32>(s.stateVisuals.size());
        s.stateVisuals.push_back(std::move(visuals));
    }
    if (scratch.size() < maxDepth + 1) scratch.resize(maxDepth + 1);
}

// The nodes as their "at" lines make them on a display like this
void System::Impl::applyShape(Screen& s, const ScreenShape& shape) {
    if (s.baseNodes.empty()) return;
    bool changed = s.atHeld.empty();
    size_t k = 0;
    for (const Node& d : s.baseNodes)
        for (const AtRule& rule : d.ats) {
            const u8 holds = rule.holds(shape) ? 1 : 0;
            if (k == s.atHeld.size()) s.atHeld.push_back(holds);
            else changed |= std::exchange(s.atHeld[k], holds) != holds;
            ++k;
        }
    if (!changed) return;
    for (size_t i = 0; i < s.baseNodes.size(); ++i)
        if (!s.baseNodes[i].ats.empty()) s.doc.nodes[i] = applyAtRules(s.baseNodes[i], shape, &theme);
    const Node& board = s.doc.nodes[0];
    const bool sized = board.w != s.baseNodes[0].w || board.h != s.baseNodes[0].h;
    s.doc.boardW = sized ? board.w : s.baseW, s.doc.boardH = sized ? board.h : s.baseH;
    prepareNodes(s);
    for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
    s.rebuild = true;
}

void System::Impl::update(const FrameInput* players, u32 count, f64 dt) {
    const FrameInput& in = players[0];
    const f32 step = static_cast<f32>(dt);
    actingPlayer = 0;
    actions.clear();
    wantsMouse = wantsKeyboard = false;
    keyboardOf = confirmOf = 0;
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
        if (h >= 0 && h != s.hover && in.mouseMoved && !in.touch && !down && s.nodes[static_cast<size_t>(h)].visible) soundOf(s, s.nodes[static_cast<size_t>(h)].src, SoundOn::Focus);
        if (h < 0 && clicked && mouseHere) { // on a disabled one?
            const i32 off = disabledAt(s, lx, ly);
            if (off >= 0) soundOf(s, s.nodes[static_cast<size_t>(off)].src, SoundOn::Refuse);
        }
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
            if (down) dragValue(s, s.pressed, ox, oy);
            if (pd.widget == WidgetKind::Sizer && down) { // by the board: the handle itself moves with the width
                const f32 to = s.mirrored && !s.nodes[static_cast<size_t>(s.pressed)].flipped ? -lx : lx;
                if (clicked) sizerFrom = to, sizerWidth = widthGroup(s, pd.sizes).used;
                if (clicked && clicks == 2) dragSizer(s, s.pressed, 0.0f);
                else if (!clicked && to != sizerFrom) dragSizer(s, s.pressed, std::max(sizerWidth + to - sizerFrom, 1.0f));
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
                if (pd.widget == WidgetKind::Slider || pd.widget == WidgetKind::Pad || (pd.widget == WidgetKind::Sizer && !pd.field.empty())) emit(s, s.pressed, pd.action.empty() ? "changed" : pd.action, pd.field); // released
                else if (s.pressed == h && pd.widget == WidgetKind::TextInput && in.touch) pointText(s, h, ox, oy, false, clicks);
                else if (s.pressed == h && !(pd.repeat && repeats > 0)) activate(s, h);
                edit.selecting = false;
                s.pressed = -1;
            }
        }
        if (mouse && in.wheel != 0.0f && mouseHere && wheelScroll(s, lx, ly, in.wheel)) mouseTaken = true;
        if (s.hover >= 0 || s.pressed >= 0) mouseTaken = true;
    }
    useFingers(in, step);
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
        keyboardOf |= 1u; // it is the first player's keyboard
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
    for (Screen& s : screens) {
        s.fresh = false;
        rememberFocus(s);
    }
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
            if (d.particles.on() || !n.particles.empty()) stepParticles(n, d, step);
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
            for (const Finger& f : fingers) target[static_cast<int>(State::Pressed)] |= f.over && f.on == keyOf(s, static_cast<i32>(i));
            for (size_t w = 0; w < d.whens.size(); ++w) target[static_cast<size_t>(State::When0) + w] = whenHolds(s, n, d.whens[w]);
            if (d.widget == WidgetKind::TextInput)
                if (const std::string* typed = inputText(s, n, d, s.editing == static_cast<i32>(i) && edit.at == keyOf(s, s.editing)))
                    target[static_cast<int>(State::Invalid)] = !typed->empty() && !allowedText(*typed, d, inputTypeOf(s, n, d));
            if (n.motion.wait > 0.0f && want) n.motion.wait -= step, target[static_cast<int>(State::Show)] = true;
            if (s.previewNode == static_cast<i32>(n.src)) target[static_cast<int>(s.previewState)] = true;
            if (d.hasPlay || d.playInStates) { // the animation of the last state holding a play line, else the node's own
                const std::string* name = d.hasPlay ? &d.play : nullptr;
                n.pointerPlays = false;
                for (const StateOverride& o : d.states)
                    if (o.hasPlay && target[static_cast<size_t>(o.state)]) name = &o.play, n.pointerPlays = movedByPointer(o.state);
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
i32 System::Impl::bringBack(Screen& s, const NodeKey& key) {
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
        const f32 at = rowStart(s, static_cast<i32>(i), r, place, vertical);
        const f32 start = vertical ? n.rect.y + d.padding[0] - area.rect.y + area.scroll : n.rect.x + d.padding[3] - area.rect.x + area.scroll;
        const f32 view = vertical ? area.rect.h : area.rect.w;
        area.gliding = false, area.scrollSpeed = 0.0f;
        area.scroll = std::clamp(start + at - view * 0.5f, 0.0f, std::max(0.0f, area.contentExtent - view));
        arrange(s);
        return indexOf(s, key);
    }
    return -1;
}

// After an atlas restart, shaped text holds glyph atlas coordinates that now belong to other glyphs: shape it again
void System::Impl::syncAtlas() {
    if (atlas.rebuilds() == atlasRebuilds) return;
    atlasRebuilds = atlas.rebuilds();
    for (Screen& s : screens) {
        for (RNode& n : s.nodes) n.shapedWidth = -2.0f;
        s.leaving.clear(); // their pictures are elsewhere now
    }
}

void System::Impl::reloadChanged() {
    const u64 tt = host.fileTime(kThemeFile);
    const bool themeChanged = tt != themeTime;
    if (themeChanged) {
        themeTime = tt;
        std::vector<std::string> errors;
        loadTheme(theme, host, &errors, usedVariants);
        for (const std::string& e : errors) warn("UI: " + e);
        orderFonts();
    }
    for (Screen& s : screens) {
        if (themeChanged || host.fileTime(s.path) != s.fileTime) {
            loadScreen(s);
            host.log(LogLevel::Info, "UI: loaded " + s.path + " (" + std::to_string(s.doc.nodes.size()) + " nodes)");
        }
    }
    atlas.reloadChanged();
}

std::string bindingInputs(std::string_view kind, std::string_view keys, std::string_view mouse, std::string_view pad, bool gamepad) {
    const auto take = [](std::string_view list, const char* device, size_t most) {
        std::string_view words[4]; // not a vector: a prompt is asked for every frame (most is 4 at most)
        size_t count = 0;
        for (size_t i = 0; i < list.size() && count < most;) {
            size_t end = list.find_first_of(" \t", i);
            if (end == std::string_view::npos) end = list.size();
            std::string_view w = list.substr(i, end - i);
            if (w.size() > 1 && w[0] == '-') w.remove_prefix(1); // "-DPadDown": the negative side
            if (!w.empty() && w != "-") words[count++] = w;
            i = end + 1;
            const bool whole = w.ends_with("Stick") || w.ends_with("X") || w.ends_with("Y") || w == "DPad"; // one input for every direction
            if (whole && w.size() > 1) break;
        }
        if (count == 4) std::swap(words[1], words[2]); // up down left right -> up left down right, as the keys lie
        std::string out;
        for (const std::string_view w : std::span(words, count)) {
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

void System::Impl::requestImages(const Document& doc) {
    for (const Node& d : doc.nodes) {
        atlas.request(d.image);
        atlas.request(d.mask);
        for (size_t at = d.textContent.find("<img:"); at != std::string::npos; at = d.textContent.find("<img:", at + 5))
            if (const size_t end = d.textContent.find_first_of("><{\n", at + 5); end != std::string::npos && d.textContent[end] == '>') atlas.request(d.textContent.substr(at + 5, end - at - 5));
    }
}

void System::setImageStreaming(bool on, f32 budgetMs) {
    m->atlas.setStreaming(on);
    m->imageBudget = std::max(budgetMs, 0.0f);
}
bool System::imageStreaming() const { return m->atlas.streaming(); }
void System::setPicture(const std::string& name, u32 width, u32 height, const u8* rgba) { m->atlas.setLive(name, width, height, rgba); }
void System::preloadImage(const std::string& assetPath) { m->atlas.request(assetPath); }
void System::preload(const std::string& uiPath) {
    m->ensureTheme();
    Document doc;
    if (loadDocument(uiPath, doc, m->host, &m->theme)) m->requestImages(doc);
}
u32 System::imagesLoading() const { return m->atlas.loading(); }

ScreenId System::openWorld(const std::string& uiPath) {
    const size_t sounds = m->nextSounds.size();
    const ScreenId id = open(uiPath, 0);
    m->nextSounds.resize(sounds); // it isn't a screen that shows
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
    m->soundOf(m->screens.back(), 0, SoundOn::Open);
    return m->screens.back().id;
}

void System::close(ScreenId screen) {
    if (Screen* s = m->find(screen)) {
        if (!s->closing && !s->worldTemplate) m->soundOf(*s, 0, SoundOn::Close);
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
    m->viewDpi = viewport.dpi, m->viewDevice = viewport.device;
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
    m->tagView = 0;
    m->tagCameras.clear();
    m->panelCalls.clear();
    for (Screen& s : m->screens) // a screen of open() is on a panel only in the frames that put it there
        if (!s.worldTemplate) s.panel = false;
    m->announcements.clear();
    if (m->reader) m->announce();
    m->sounds.swap(m->nextSounds);
    m->nextSounds.clear();
    m->stats.updateMs = milliseconds(began);
}

const std::vector<Action>& System::actions() const { return m->actions; }
const std::vector<SoundCue>& System::sounds() const { return m->sounds; }
bool System::wantsMouse() const { return m->wantsMouse; }
bool System::wantsFinger(u32 id) const {
    return std::any_of(m->fingers.begin(), m->fingers.end(), [&](const Impl::Finger& f) { return f.id == id && f.on; });
}
bool System::coveredAt(ScreenId screen, f32 x, f32 y) const {
    const Screen* of = m->find(screen);
    for (Screen& s : m->screens) {
        if (!of || &s == of || s.nodes.empty() || s.worldTemplate || s.panel || s.closing) continue;
        if (s.layer < of->layer || (s.layer == of->layer && &s < of)) continue; // drawn before it
        bool blocks = false;
        if (m->hit(s, m->boardX(s, x), m->boardY(s, y), blocks) >= 0 || blocks) return true;
    }
    return false;
}
bool System::wantsKeyboard() const { return m->wantsKeyboard; }
bool System::takesConfirm(u32 player) const { return player < 32 && (m->confirmOf & (1u << player)) != 0; }
bool System::wantsKeyboard(u32 player) const { return player < 32 && (m->keyboardOf & (1u << player)) != 0; }
bool System::editingText(std::string& value, u32& maxLength) const { return m->editingValue(value, maxLength); }

void System::setCamera(const f32 viewProj[16]) { std::memcpy(m->viewProj, viewProj, sizeof(m->viewProj)); }
void System::setCamera(u32 view, const f32 viewProj[16], const Viewport* part) {
    if (view >= 64) return;
    if (view == 0) setCamera(viewProj);
    if (m->tagCameras.size() <= view) m->tagCameras.resize(view + 1);
    Impl::TagCamera& c = m->tagCameras[view];
    std::memcpy(c.viewProj, viewProj, sizeof(c.viewProj));
    c.set = true;
    c.hasPart = part != nullptr;
    if (part) c.part = *part;
}
void System::setTagView(u32 view) { m->tagView = view; }

void System::drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, bool clampToEdges) {
    TagOptions options;
    options.clampToEdges = clampToEdges;
    m->world.push_back({templateScreen, x, y, z, viewModel, options, 0.0f, m->tagView});
}
void System::drawAt(ScreenId templateScreen, f32 x, f32 y, f32 z, Model viewModel, const TagOptions& options) {
    m->world.push_back({templateScreen, x, y, z, viewModel, options, 0.0f, m->tagView});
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
        if (w.view < m->tagCameras.size() && m->tagCameras[w.view].set) {
            const f32(&vp)[4][4] = m->tagCameras[w.view].viewProj;
            w.depth = w.x * vp[0][3] + w.y * vp[1][3] + w.z * vp[2][3] + vp[3][3];
        }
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
        if (pass == 0) m->atlas.pump(m->imageBudget);
        m->syncAtlas();
        const u32 rebuildsBefore = m->atlas.rebuilds();
        m->quadsWhole = false;
        m->quads.clear();
        m->quadBoxes.clear();
        m->masks.clear();
        m->maskBoxes.clear();
        size_t shown = 0;
        m->panels.resize(std::max(m->panels.size(), m->panelCalls.size()));
        const bool alone = m->solo != kNoScreen && m->find(m->solo);
        for (const PanelCall& p : m->panelCalls) shown += alone ? 0 : m->drawPanel(p, m->panels[shown]) ? 1 : 0;
        m->panels.resize(shown);
        // Name tags first (below screen UI)
        for (const WorldDraw& w : m->world) {
            Screen* s = m->find(w.screen);
            if (alone || !s || s->doc.nodes.empty()) continue;
            const TagOptions& tag = w.options;
            f32 opacity = std::clamp(tag.opacity, 0.0f, 1.0f);
            if (tag.fadeTo > 0.0f) opacity *= 1.0f - std::clamp((w.depth - tag.fadeFrom) / std::max(tag.fadeTo - tag.fadeFrom, 1e-3f), 0.0f, 1.0f);
            if (opacity <= 0.0f) continue;
            s->panel = false;
            const Impl::TagCamera* camera = w.view < m->tagCameras.size() && m->tagCameras[w.view].set ? &m->tagCameras[w.view] : nullptr;
            if (!camera && w.view > 0) continue; // nobody draws that view this frame
            const f32(&vp)[4][4] = camera ? camera->viewProj : m->viewProj;
            const bool inPart = camera && camera->hasPart;
            const f32 viewX = inPart ? camera->part.x : m->viewX, viewY = inPart ? camera->part.y : m->viewY;
            const f32 viewW = inPart ? std::max(1.0f, camera->part.width) : m->viewW, viewH = inPart ? std::max(1.0f, camera->part.height) : m->viewH;
            const f32 cut[4] = {viewX, viewY, viewX + viewW, viewY + viewH};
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
                m->setLocal(*s, "edgeAngle", onEdge ? std::atan2(nx * viewW, ny * viewH) / kDegToRad : 0.0f);
            }
            if (tag.clampToEdges) {
                if (cw <= 1e-4f) { // behind: at the edge the way it is
                    const f32 out = 0.95f / std::max({std::fabs(nx), std::fabs(ny), 1e-3f});
                    nx *= out, ny *= out;
                }
                nx = std::clamp(nx, -0.95f, 0.95f);
                ny = std::clamp(ny, -0.95f, 0.95f);
            }
            const f32 px = viewX + (nx * 0.5f + 0.5f) * viewW, py = viewY + (0.5f - ny * 0.5f) * viewH;
            const Model keep = s->vm;
            s->vm = w.vm;
            const f32 bw = std::max(1.0f, s->doc.boardW), bh = std::max(1.0f, s->doc.boardH);
            const f32 k = std::min(viewW / (inPart ? 960.0f : 1920.0f), viewH / 1080.0f) * m->uiScale // (a part of the display shows the world as large as its height) scale relative to the reference screen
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
            m->emitNode(*s, 0, opacity, inPart ? cut : noClip);
            Impl::mirror(*s);
            s->vm = keep; // nodes keep pointing at this draw's view model until the next draw rebinds them
        }
        for (Screen* s : order) {
            if (s->worldTemplate || s->panel || s->doc.nodes.empty()) continue;
            if (alone && s->id != m->solo) {
                s->quadFrom = s->quadTo = m->quads.size(), s->drawnBuild = s->builds; // nothing of it for a leaving row to fade from
                continue;
            }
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
        if (!alone) m->emitCarried();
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
    t.glyphPages = m->atlas.pages(AtlasKind::Glyphs), t.imagePages = m->atlas.pages(AtlasKind::Images);
    t.drawCalls = mkui::drawCalls(m->quads, m->viewX + m->viewW, m->viewY + m->viewH);
    for (const PanelDraw& p : m->panels) t.drawCalls += drawCalls(p.quads);
    t.layoutMs = std::exchange(m->layoutNow, 0.0f);
    t.renderMs = milliseconds(began);
    return m->quads;
}

void System::layout(const Viewport& viewport) {
    m->viewX = viewport.x;
    m->viewY = viewport.y;
    m->viewW = std::max(1.0f, viewport.width);
    m->viewH = std::max(1.0f, viewport.height);
    std::copy(viewport.safe, viewport.safe + 4, m->viewSafe);
    m->viewDpi = viewport.dpi, m->viewDevice = viewport.device;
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

void System::setPreviewClock(ScreenId screen, f32 seconds) {
    if (Screen* s = m->find(screen)) s->previewClock = seconds;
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
    m->useVariants();
}
void System::setHighContrast(bool on) {
    m->highContrast = on;
    m->useVariants();
}
bool System::highContrast() const { return m->highContrast; }
void System::setColorVision(ColorVision vision, bool assist) { m->vision = vision, m->assists = assist; }

void System::setScreenReader(bool on) {
    m->reader = on;
    m->saidAt = {};
    for (Screen& s : m->screens) s.said.clear();
    m->saidScreen = kNoScreen;
    m->announcements.clear();
    m->told.clear();
}
void System::say(const std::string& text, bool now) {
    if (m->reader && !text.empty() && m->told.size() < 64) m->told.push_back({text, now});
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

void System::setLocale(const Locale& locale) {
    m->locale = locale;
    m->useVariants();
    m->orderFonts();
}
const Locale& System::locale() const { return m->locale; }

void System::setFocusVisible(bool always) { m->focusAlways = always; }
void System::setSolo(ScreenId screen) { m->solo = screen; }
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
