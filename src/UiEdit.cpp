// Text inputs, links and "typewriter" texts: caret, selection, undo, what keys do
#include "UiImpl.h"

namespace mkui {

// ---- Text inputs

// The text an input edits: its string field, or what is typed for a number field. nullptr: neither
std::string* System::Impl::inputText(Screen& s, const RNode& n, const Node& d, bool editing) {
    Value v;
    if (!resolve(s, n, d.field, v)) return nullptr;
    if (v.kind == ValueKind::String) return static_cast<std::string*>(v.data);
    if (!isNumber(v)) return nullptr;
    if (editing) return &edit.buffer;
    fieldBuf.clear();
    appendValue(fieldBuf, v, {}, binder, locale);
    return &fieldBuf;
}

// Makes `edit` the state of the input the screen types in now (nothing when it is already)
void System::Impl::startEdit(Screen& s) {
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
void System::Impl::showInput(const Node& d, const std::string& text, bool editing, std::string& out) {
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

// Top of the first line and left of a line, without the scrolling of a text input
f32 System::Impl::textTop(const RNode& n, const Node& d) {
    const Rect box = textBox(n, d);
    const f32 room = box.h - n.shaped.height;
    if ((isColumn(n, d) ? d.wMode : d.hMode) == SizeMode::Hug || (n.shaped.plain && room < 0.0f)) return box.y;
    return box.y + (d.verticalAlign == VerticalAlign::Center ? room * 0.5f : d.verticalAlign == VerticalAlign::Bottom ? room : 0.0f);
}

f32 System::Impl::lineLeft(const RNode& n, const Node& d, f32 width) {
    const Rect box = textBox(n, d);
    const f32 room = box.w - width;
    if (n.shaped.plain && room < 0.0f) return box.x;
    const bool right = (d.textAlign == TextAlign::Right) != (n.flipped && !isColumn(n, d)); // the other side in a mirrored screen
    return box.x + (d.textAlign == TextAlign::Center ? room * 0.5f : right ? room : 0.0f);
}

// The <link:...> of a text at a point of the board, 0: none
u16 System::Impl::linkAt(const Screen& s, i32 index, f32 x, f32 y) const {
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

void System::Impl::pressLink(Screen& s, i32 index) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    const u16 link = s.pressed != index && focusVisible ? std::max<u16>(keyLink, 1) : overLink; // pressed: by the pointer
    if (d.kind != NodeKind::Text || !link || link > n.shaped.links.size()) return;
    const std::string name = n.shaped.links[link - 1u];
    emit(s, index, d.linkAction.empty() ? name : d.linkAction, name);
}

// Left and right go through the links of the focused text first
bool System::Impl::stepLink(const Screen& s, i32 step) {
    if (s.focus < 0 || !focusVisible) return false;
    const RNode& n = s.nodes[static_cast<size_t>(s.focus)];
    const i32 to = static_cast<i32>(std::max<u16>(keyLink, 1)) + step;
    if (s.doc.nodes[n.src].kind != NodeKind::Text || to < 1 || to > static_cast<i32>(n.shaped.links.size())) return false;
    keyLink = static_cast<u16>(to);
    return true;
}

// "typewriter": when each glyph appears, and when all of them are there
f32 System::Impl::typeTimes(const RNode& n, const Node& d) {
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

void System::Impl::typeOn(Screen& s, i32 index, f32 dt) {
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
void System::Impl::caretPoint(const RNode& n, const Node& d, u32 glyph, f32& x, f32& y, f32& h) {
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
u32 System::Impl::lineLast(const Shaped& sh, size_t line) {
    const ShapedLine& l = sh.lines[line];
    const bool more = line + 1 < sh.lines.size();
    const u32 last = l.end > l.begin && l.end - 1 < sh.glyphs.size() ? sh.glyphs[l.end - 1].cp : 0u;
    return last == '\n' || (more && last == ' ') ? l.end - 1 : l.end;
}

u32 System::Impl::glyphAt(const RNode& n, const Node& d, f32 x, f32 y) {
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
void System::Impl::followCaret(const RNode& n, const Node& d) {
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
void System::Impl::pointText(Screen& s, i32 index, f32 lx, f32 ly, bool extend, i32 times) {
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

// ---- Typing
void System::Impl::remember(const std::string& text, bool typing) { // before a change: what undo goes back to
    constexpr size_t kMostSteps = 100;
    if (typing && edit.typing && !edit.undo.empty() && time - edit.touched < 1.0) return; // one step with the letters before it
    if (edit.undo.size() >= kMostSteps) edit.undo.erase(edit.undo.begin());
    edit.undo.push_back({text, edit.caret, edit.anchor});
    edit.redo.clear();
    edit.typing = typing;
}

bool System::Impl::stepBack(std::string& text, std::vector<Edit::Step>& from, std::vector<Edit::Step>& to) {
    if (from.empty()) return false;
    to.push_back({text, edit.caret, edit.anchor});
    text = std::move(from.back().text);
    edit.caret = from.back().caret, edit.anchor = from.back().anchor;
    from.pop_back();
    edit.typing = false;
    return true;
}

// Takes the selection out
bool System::Impl::eraseSelection(std::string& text) {
    const size_t from = std::min(edit.caret, edit.anchor), to = std::max(edit.caret, edit.anchor);
    if (from == to) return false;
    text.erase(from, to - from);
    edit.caret = edit.anchor = from;
    return true;
}

// Puts what the input takes of `added` in at the caret
bool System::Impl::insertText(std::string& text, const std::string& added, const Node& d, InputType type, bool typing) {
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
size_t System::Impl::lineStep(const RNode& n, const Node& d, const std::string& text, int dir) {
    if (!d.multiline) return dir < 0 ? 0 : text.size();
    f32 x = 0, y = 0, h = 0;
    caretPoint(n, d, countCharacters(text.data(), edit.caret), x, y, h);
    if (edit.wantX < 0.0f) edit.wantX = x;
    const f32 top = textTop(n, d);
    if (dir < 0 && y <= top + 0.5f) return 0;
    if (dir > 0 && y + h >= top + n.shaped.height - 0.5f) return text.size();
    return byteOf(text, glyphAt(n, d, edit.wantX, dir < 0 ? y - h * 0.25f : y + h * 1.25f));
}

size_t System::Impl::lineEdge(const RNode& n, const Node& d, const std::string& text, bool end) {
    const Shaped& sh = n.shaped;
    if (!d.multiline || sh.lines.empty()) return end ? text.size() : 0;
    const u32 glyph = countCharacters(text.data(), edit.caret);
    size_t at = 0;
    while (at + 1 < sh.lines.size() && sh.lines[at + 1].begin <= glyph) ++at;
    return byteOf(text, end ? lineLast(sh, at) : sh.lines[at].begin);
}

bool System::Impl::pressTextKey(const RNode& n, const Node& d, InputType type, std::string& text, const TextKey& key) {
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

void System::Impl::editText(Screen& s, const FrameInput& in) {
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
        soundOf(s, s.nodes[static_cast<size_t>(index)].src, SoundOn::Change);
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

} // namespace mkui
