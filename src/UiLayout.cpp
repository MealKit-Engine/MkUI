// Layout: text sizes, rows, columns, wrapping, grids, virtual lists, popups, tooltips, the on-screen keyboard
#include "UiImpl.h"

namespace mkui {

// ---------------------------------------------------------------- Layout
// wrapWidth, maxHeight: along the lines and across them (vertical writing: height and width)
void System::Impl::shapeText(Screen& s, i32 index, f32 wrapWidth, f32 maxHeight) {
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
const std::string* System::Impl::imagePathOf(Screen& s, const RNode& n, const Node& d) {
    if (d.imageField.empty()) return d.image.empty() ? nullptr : &d.image;
    Value iv;
    if (!resolve(s, n, d.imageField, iv) || iv.kind != ValueKind::String) {
        missingField(s, d.imageField);
        return nullptr;
    }
    const auto* p = static_cast<const std::string*>(iv.data);
    return p->empty() ? nullptr : p;
}

void System::Impl::intrinsic(Screen& s, i32 index, f32 availW, f32& outW, f32& outH) {
    RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    if (d.kind == NodeKind::Image) { // hug = the image's own size (source pixels = logical units)
        const std::string* path = imagePathOf(s, n, d);
        const ImageInfo img = !path ? ImageInfo{} : d.wMode == SizeMode::Hug || d.hMode == SizeMode::Hug ? atlas.measured(*path) : atlas.picture(*path, 0.0f, 0.0f);
        outW = d.wMode == SizeMode::Hug ? (img.valid ? static_cast<f32>(img.width) : 0.0f) : d.w;
        outH = d.hMode == SizeMode::Hug ? (img.valid ? static_cast<f32>(img.height) : 0.0f) : d.h;
        return;
    }
    if (d.kind == NodeKind::Text) {
        const bool column = d.vertical && d.widget != WidgetKind::TextInput;
        const f32 fixedH = d.hMode == SizeMode::Fixed ? d.h : -1.0f;
        const f32 set = setWidth(s, d); // of a column that was resized
        const f32 wrap = column ? fixedH : set > 0.0f ? set : d.wMode == SizeMode::Hug ? -1.0f : (d.wMode == SizeMode::Fixed ? d.w : availW);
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

System::Impl::Rows System::Impl::rowsOf(const Screen& s, i32 index, f32 innerW) {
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

void System::Impl::virtualExtent(Screen& s, i32 index, f32 innerW, f32& w, f32& h) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    w = h = 0.0f;
    if (!n.virtualTotal || n.src + 1 >= d.end) return;
    const Rows r = rowsOf(s, index, innerW);
    const u32 lines = d.wrap ? (n.virtualTotal + r.perLine - 1) / r.perLine : n.virtualTotal;
    if (d.column || d.wrap) {
        h = static_cast<f32>(lines) * r.stepY - d.rowGap;
        if (const RowSizes* z = sizesOf(s, index); z && z->starts.size() == n.virtualTotal + 1ull) h = z->starts.back() - d.rowGap;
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

i32 System::Impl::areaOf(const Screen& s, i32 index) {
    i32 a = s.nodes[static_cast<size_t>(index)].parent;
    while (a >= 0 && s.doc.nodes[s.nodes[static_cast<size_t>(a)].src].widget != WidgetKind::Scroll) a = s.nodes[static_cast<size_t>(a)].parent;
    return a;
}

RowSizes* System::Impl::sizesOf(Screen& s, i32 index) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    if (!s.ownHeights[n.src]) return nullptr;
    for (RowSizes& z : s.rowSizes)
        if (z.src == n.src && z.listIndex == n.listIndex) return &z;
    return nullptr;
}

// A virtual list whose rows have heights of their own: measures those that are made. The others count as high as those are on average, so
// where a row starts can change when rows above it are made; what is in view then stays where it is and the scroll position moves
void System::Impl::measureRows(Screen& s, i32 index, f32 innerW) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    RowSizes* z = sizesOf(s, index);
    if (!z) {
        s.rowSizes.push_back({});
        z = &s.rowSizes.back();
        z->src = n.src, z->listIndex = n.listIndex;
    }
    if (std::fabs(z->width - innerW) > 0.5f) { // texts break elsewhere
        z->known.clear();
        z->sum = 0.0, z->guessedAt = 0;
        z->width = innerW;
    }
    const u32 total = n.virtualTotal;
    bool changed = z->starts.size() != total + 1ull;
    const i32 a = areaOf(s, index);
    const f32 top = a >= 0 ? s.nodes[static_cast<size_t>(a)].scroll - z->lead : 0.0f;
    u64 anchor = 0; // the row at the top of the view
    size_t anchorAt = 0;
    f32 anchorStart = 0.0f;
    if (top > 0.0f && !z->rows.empty()) {
        anchorAt = static_cast<size_t>(std::upper_bound(z->starts.begin(), z->starts.end() - 1, top) - z->starts.begin()) - 1;
        anchor = z->rows[anchorAt], anchorStart = z->starts[anchorAt];
    }
    if (z->build != s.builds || changed) {
        const auto rowId = [&](u32 k) -> u64 {
            if (n.rowsCount) {
                const RowView& row = s.rows[n.rowsAt + k];
                return row.key ? row.key : keyWith(row.src, row.index + 1ull);
            }
            return k + 1ull;
        };
        z->rows.resize(total);
        for (u32 k = 0; k < total; ++k) {
            const u64 id = rowId(k);
            changed |= z->rows[k] != id;
            z->rows[k] = id;
        }
        z->build = s.builds;
    }
    u32 k = n.virtualFirst;
    for (i32 c = index + 1; c < static_cast<i32>(n.end) && k < total; c = static_cast<i32>(s.nodes[static_cast<size_t>(c)].end), ++k) {
        const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
        f32 w = 0, h = 0;
        childSize(s, c, innerW - cd.margin[1] - cd.margin[3], w, h);
        h += cd.margin[0] + cd.margin[2];
        const auto [at, fresh] = z->known.try_emplace(z->rows[k], 0.0f);
        if (!fresh && std::fabs(at->second - h) < 0.01f) continue;
        z->sum += static_cast<f64>(h) - at->second;
        at->second = h;
        changed = true;
    }
    if (const f32 mean = static_cast<f32>(z->sum / static_cast<f64>(std::max<size_t>(z->known.size(), 1)));
        !z->known.empty() && (z->known.size() >= z->guessedAt * 2 || std::fabs(mean - z->guess) > z->guess * 0.1f)) { // seldom, or the bar would never rest
        z->guess = mean;
        z->guessedAt = z->known.size();
        changed = true;
    }
    if (!changed) return;
    z->starts.resize(total + 1ull);
    f32 at = 0.0f;
    for (u32 i = 0; i < total; ++i) {
        z->starts[i] = at;
        const auto known = z->known.find(z->rows[i]);
        at += (known != z->known.end() ? known->second : z->guess) + d.rowGap;
    }
    z->starts[total] = at;
    s.again = true; // the list is as long as they are together
    if (!anchor || a < 0) return;
    if (anchorAt >= total || z->rows[anchorAt] != anchor) anchorAt = static_cast<size_t>(std::find(z->rows.begin(), z->rows.end(), anchor) - z->rows.begin());
    if (anchorAt >= total) return; // it is gone
    const f32 by = z->starts[anchorAt] - anchorStart;
    s.nodes[static_cast<size_t>(a)].scroll += by;
    s.nodes[static_cast<size_t>(a)].scrollTarget += by;
    if (drag.screen == s.id && drag.node == a) drag.startScroll += by;
}

void System::Impl::placeRows(Screen& s, i32 index, const Rect& inner) {
    if (s.ownHeights[s.nodes[static_cast<size_t>(index)].src]) {
        const i32 a = areaOf(s, index);
        const f32 lead = a >= 0 ? inner.y - s.nodes[static_cast<size_t>(a)].rect.y + s.nodes[static_cast<size_t>(a)].scroll : 0.0f;
        measureRows(s, index, inner.w);
        sizesOf(s, index)->lead = lead;
    }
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
            y += rowStart(s, index, r, k, true);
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
bool System::Impl::rowsReach(Screen& s) {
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
        const RowSizes* sizes = sizesOf(s, static_cast<i32>(i));
        const auto line = [&](f32 at) {
            if (sizes && sizes->starts.size() == n.virtualTotal + 1ull) // the last one that starts before it
                return static_cast<u32>(std::max<std::ptrdiff_t>(std::upper_bound(sizes->starts.begin(), sizes->starts.end() - 1, at) - sizes->starts.begin(), 1) - 1);
            return static_cast<u32>(std::clamp(std::floor(at / step), 0.0f, static_cast<f32>(lines - 1)));
        };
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

// Size a child wants (fill counts as minimum size)
void System::Impl::childSize(Screen& s, i32 index, f32 availW, f32& w, f32& h) {
    const Node& d = s.doc.nodes[s.nodes[static_cast<size_t>(index)].src];
    f32 iw = d.w, ih = d.h;
    const f32 set = setWidth(s, d);
    if (set > 0.0f) availW = set;
    if (d.wMode == SizeMode::Hug || d.hMode == SizeMode::Hug || d.kind == NodeKind::Text) intrinsic(s, index, availW, iw, ih);
    w = d.wMode == SizeMode::Fixed ? d.w : d.wMode == SizeMode::Hug ? iw : d.minW;
    h = d.hMode == SizeMode::Fixed ? d.h : d.hMode == SizeMode::Hug ? ih : d.minH;
    w = std::clamp(w, d.minW, d.maxW);
    h = std::clamp(h, d.minH, d.maxH);
    if (!d.widthGroup.empty()) {
        WidthGroup& g = widthGroup(s, d.widthGroup);
        if (g.set > 0.0f) w = g.now = g.set;
        g.now = std::max(g.now, w);
        w = std::max(w, g.used);
        if (g.set > 0.0f) w = g.set;
    }
    if (d.ratio > 0.0f && !(d.wMode == SizeMode::Fill && d.hMode == SizeMode::Fill)) {
        if (d.wMode == SizeMode::Hug) w = std::clamp(h * d.ratio, d.minW, d.maxW);
        else h = std::clamp((d.wMode == SizeMode::Fill && availW >= 0.0f ? std::clamp(availW, d.minW, d.maxW) : w) / d.ratio, d.minH, d.maxH);
    }
}

WidthGroup& System::Impl::widthGroup(Screen& s, const std::string& name) {
    size_t g = 0;
    while (g < s.widths.size() && s.widths[g].name != name) ++g;
    if (g == s.widths.size()) s.widths.push_back({name});
    return s.widths[g];
}

// After a layout: whether every "sameWidth" group was laid out with the width its widest node wants
bool System::Impl::widthsSettled(Screen& s) {
    bool settled = true;
    for (WidthGroup& g : s.widths) {
        settled &= std::fabs(g.now - g.used) < 0.01f;
        g.used = g.now, g.now = 0.0f;
    }
    return settled;
}

void System::Impl::place(Screen& s, i32 index, Rect r) {
    RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    if (d.ratio > 0.0f) {
        const Rect given = r;
        if (d.wMode == SizeMode::Fill && d.hMode == SizeMode::Fill) { // as large as fits
            r.w = std::min(given.w, given.h * d.ratio), r.h = r.w / d.ratio;
            r.x += (given.w - r.w) * 0.5f, r.y += (given.h - r.h) * 0.5f;
        } else if (d.wMode == SizeMode::Hug) r.w = r.h * d.ratio;
        else r.h = r.w / d.ratio;
    }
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
        const f32 alongX = d.wMode == SizeMode::Hug && setWidth(s, d) <= 0.0f ? -1.0f : r.w, alongY = d.hMode == SizeMode::Hug ? -1.0f : r.h;
        const bool column = d.vertical && d.widget != WidgetKind::TextInput;
        shapeText(s, index, column ? alongY : alongX, column ? alongX : alongY);
        if (s.editing == index && n.shaped.plain) followCaret(n, d);
    }
    layoutChildren(s, index);
}

// "moveTransition": the layout put the node elsewhere in its parent (scrolling isn't that)
void System::Impl::trackMove(const Screen& s, RNode& n, const Node& d) {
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

void System::Impl::placeConstrained(Screen& s, i32 c, const Rect& parentRect, f32 designW, f32 designH, f32 scrollX, f32 scrollY) {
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
void System::Impl::coveredOf(const Screen& s, const Node& d, const Rect& r, f32 out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    if (!d.safeArea) return;
    out[0] = std::max(0.0f, s.safe[0] - r.y), out[1] = std::max(0.0f, r.x + r.w - (s.rootW - s.safe[1]));
    out[2] = std::max(0.0f, r.y + r.h - (s.rootH - s.safe[2])), out[3] = std::max(0.0f, s.safe[3] - r.x);
}

// A node with an "on hide" look has blended to it, and its one-time "on hide play" is over
bool System::Impl::gone(const Screen& s, const RNode& n, const Node& d) const {
    if (n.mix[static_cast<int>(State::Hide)] < 1.0f) return false;
    for (const StateOverride& o : d.states)
        if (o.state == State::Hide && o.hasPlay && n.playing == o.play)
            if (const Animation* a = findAnimation(s.doc.animations, theme.animations, o.play); a && a->ends()) return n.animTime - a->delay >= a->length();
    return true;
}

void System::Impl::layoutChildren(Screen& s, i32 index) {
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
        if (d.layout == LayoutKind::None || cd.absolute || (d.layout == LayoutKind::Map && cd.mapX.empty())) placeConstrained(s, c, cd.bleed ? r : safe, designW, designH, sx, sy);
        else flow.push_back(c);
    }
    if (d.layout == LayoutKind::Flex && !flow.empty()) flex(s, index, flow, sx, sy);
    if (d.layout == LayoutKind::Grid && !flow.empty()) grid(s, index, flow, sx, sy);
    if (d.layout == LayoutKind::Map && !flow.empty()) placeOnMap(s, index, flow, without(safe, d.padding), sx, sy);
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

// A number of a "layout map" frame or its children: written out, or a field
f32 System::Impl::mapNumber(Screen& s, const RNode& n, const std::string& fieldOrNumber) {
    if (fieldOrNumber.empty()) return 0.0f;
    char* end = nullptr;
    const f32 number = std::strtof(fieldOrNumber.c_str(), &end);
    if (!*end) return number;
    Value v;
    if (resolve(s, n, fieldOrNumber, v)) return static_cast<f32>(numberOf(v));
    missingField(s, fieldOrNumber);
    return 0.0f;
}

// Children where their "mapAt" is in the world, seen from above
void System::Impl::placeOnMap(Screen& s, i32 index, const std::vector<i32>& flow, const Rect& inner, f32 sx, f32 sy) {
    const RNode& n = s.nodes[static_cast<size_t>(index)];
    const Node& d = s.doc.nodes[n.src];
    const f32 middleX = mapNumber(s, n, d.map[0]), middleY = mapNumber(s, n, d.map[1]), units = std::max(mapNumber(s, n, d.map[2]), 0.0f), turn = mapNumber(s, n, d.map[3]);
    const f32 co = std::cos(turn * kDegToRad), si = std::sin(turn * kDegToRad);
    for (const i32 c : flow) {
        RNode& cn = s.nodes[static_cast<size_t>(c)];
        const Node& cd = s.doc.nodes[cn.src];
        f32 w = 0, h = 0;
        if (cd.mapSize[0] > 0.0f) w = cd.mapSize[0] * units, h = cd.mapSize[1] * units, cn.mapTurn = turn;
        else childSize(s, c, inner.w, w, h);
        const f32 awayX = (mapNumber(s, cn, cd.mapX) - middleX) * units, awayY = (mapNumber(s, cn, cd.mapY) - middleY) * (d.mapUp ? -units : units);
        f32 x = awayX * co - awayY * si, y = awayX * si + awayY * co;
        const f32 halfW = std::max((inner.w - w) * 0.5f, 0.0f), halfH = std::max((inner.h - h) * 0.5f, 0.0f);
        f32 over = 0.0f; // how many times too far out
        if (cd.mapEdge == Node::MapEdge::Box) over = std::max(std::fabs(x) / std::max(halfW, 1e-3f), std::fabs(y) / std::max(halfH, 1e-3f));
        if (cd.mapEdge == Node::MapEdge::Circle) over = std::sqrt(x * x + y * y) / std::max(std::min(halfW, halfH), 1e-3f);
        if (over > 1.0f) x /= over, y /= over;
        place(s, c, {inner.x + inner.w * 0.5f + x - w * 0.5f - sx, inner.y + inner.h * 0.5f + y - h * 0.5f - sy, w, h});
    }
}

// The children `flow` of a flex frame, measured, into t.items. innerW < 0: its width isn't known
void System::Impl::flowItems(Screen& s, const Node& d, const std::vector<i32>& flow, f32 innerW, Scratch& t) {
    const bool col = d.column;
    std::vector<FlexItem>& items = t.items;
    items.clear();
    for (i32 c : flow) {
        const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(c)].src];
        FlexItem it;
        const SizeMode mainMode = col ? cd.hMode : cd.wMode, crossMode = col ? cd.wMode : cd.hMode;
        it.grow = mainMode == SizeMode::Fill;
        it.late = !col && it.grow && (cd.hMode == SizeMode::Hug || (cd.ratio > 0.0f && cd.hMode != SizeMode::Fill)) && cd.widthGroup.empty();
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
void System::Impl::flowLines(Screen& s, const Node& d, f32 mainSize, bool share, Scratch& t) {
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

void System::Impl::flex(Screen& s, i32 index, const std::vector<i32>& flow, f32 sx, f32 sy) {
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
    for (FlexItem& it : items) // a height that fills gives the width
        if (const Node& cd = s.doc.nodes[s.nodes[static_cast<size_t>(it.node)].src]; cd.ratio > 0.0f && !col && !d.wrap && cd.wMode == SizeMode::Hug && it.stretch)
            it.main = std::clamp((innerH - it.c0 - it.c1) * cd.ratio, it.minMain, it.maxMain);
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
void System::Impl::gridItems(Screen& s, const Node& d, const std::vector<i32>& flow, Scratch& t) {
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
void System::Impl::gridTracks(const std::vector<Track>& tracks, f32 inner, f32 gap, const std::vector<f32>& content, bool stretch,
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
void System::Impl::gridSolve(Screen& s, const Node& d, Scratch& t, f32 innerW, f32 innerH) {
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

// Distribution of remaining space (justify: columns, alignContent: rows) → track start positions
void System::Impl::trackStarts(const std::vector<f32>& sizes, f32 gap, f32 inner, Justify j, Align a, std::vector<f32>& starts) {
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

void System::Impl::grid(Screen& s, i32 index, const std::vector<i32>& flow, f32 sx, f32 sy) {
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
void System::Impl::placeThumbs(Screen& s) {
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
f32 System::Impl::padShare(Screen& s, const RNode& n, const Node& d, int axis) {
    Value v;
    const std::string& field = axis ? d.fieldY : d.field;
    if (!resolve(s, n, field, v)) return missingField(s, field), 0.0f;
    const f32 from = d.padRange[axis * 2], to = d.padRange[axis * 2 + 1];
    return to == from ? 0.0f : std::clamp((static_cast<f32>(numberOf(v)) - from) / (to - from), 0.0f, 1.0f);
}

// ---- Popups
// A tooltip or popup frame that isn't shown now
bool System::Impl::apart(const Screen& s, i32 i) {
    if (!s.isTip[s.nodes[static_cast<size_t>(i)].src] || i == s.tip) return false;
    for (const Popup& p : s.popups)
        if (p.node == i) return false;
    return true;
}

// While popups are open only they take the pointer; one that is closing takes nothing
bool System::Impl::reachable(const Screen& s, i32 i) {
    bool open = false, inside = false;
    for (const Popup& p : s.popups) {
        const bool in = within(s, p, i);
        if (in && p.leaving) return false;
        open |= !p.leaving;
        inside |= in;
    }
    return !open || inside;
}

void System::Impl::openPopup(Screen& s, i32 owner, u32 src, PopupSide side, f32 x, f32 y) {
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
    soundOf(s, src, SoundOn::Open);
}

void System::Impl::openFrom(Screen& s, i32 owner) { // an "opens" line
    const RNode& n = s.nodes[static_cast<size_t>(owner)];
    const Node& d = s.doc.nodes[n.src];
    const i32 frame = docNode(s, d.opens);
    if (frame < 0) return;
    const bool pointer = d.opensAt == PopupSide::Pointer && !focusVisible;
    openPopup(s, owner, static_cast<u32>(frame), pointer || d.opensAt != PopupSide::Pointer ? d.opensAt : PopupSide::Below, boardX(s, pointerNowX),
              boardY(s, pointerNowY));
}

// Closes the open popup number `from` and those over it
void System::Impl::closePopups(Screen& s, size_t from) {
    for (size_t p = s.popups.size(); p-- > from;) {
        Popup& o = s.popups[p];
        if (o.leaving) continue;
        soundOf(s, o.src, SoundOn::Close);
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

// A press beside the popups closes them, down to one it is on or a modal one. true: there was something to close or to hold it
bool System::Impl::pressOutside(Screen& s, f32 x, f32 y) {
    bool any = false;
    for (const Popup* p = topPopup(s); p; p = topPopup(s)) {
        any = true;
        if (s.doc.nodes[p->src].modal || (p->node >= 0 && inBox(s, p->node, x, y))) break;
        closeTop(s, false);
    }
    return any;
}

void System::Impl::findPopups(Screen& s) {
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

void System::Impl::placePopups(Screen& s) {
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
std::string System::Impl::keyLetters(const Node& d) const {
    if (!keyShift || d.keyText == "space" || d.keyText == "backspace" || d.keyText == "enter" || d.keyText == "left" || d.keyText == "right" || d.keyText == "shift" || d.keyText == "close")
        return d.keyText;
    if (!d.keyShifted.empty()) return d.keyShifted;
    std::string out = d.keyText;
    for (char& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

void System::Impl::pressKey(const Node& d) {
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

bool System::Impl::keysShown() const {
    for (const Screen& s : screens)
        for (const RNode& n : s.nodes)
            if (n.visible && s.doc.nodes[n.src].widget == WidgetKind::Key) return true;
    return false;
}

void System::Impl::layout(Screen& s, f32 rootW, f32 rootH) {
    if (s.nodes.empty()) return;
    const struct Timer { // this function has several ways out
        f32& ms;
        Clock::time_point from = Clock::now();
        ~Timer() { ms += milliseconds(from); }
    } timer{layoutNow};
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
        if (d.widget == WidgetKind::Sizer && !d.field.empty()) {
            Value v;
            if (resolve(s, n, d.field, v)) widthGroup(s, d.sizes).set = std::max(0.0f, static_cast<f32>(numberOf(v)));
            else missingField(s, d.field);
        }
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
void System::Impl::findTip(Screen& s) {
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
void System::Impl::placeTip(Screen& s) {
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

} // namespace mkui
