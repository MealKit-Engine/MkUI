// Small parts of the runtime without a screen: colors, numbers as text, looks and animations, the math of panels (UiImpl.h)
#include "UiImpl.h"

namespace mkui::parts {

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

u32 characterAt(const std::string& s, size_t at) {
    const auto byte = [&](size_t i) { return i < s.size() ? static_cast<u32>(static_cast<u8>(s[i])) & 0x3Fu : 0u; };
    if (at >= s.size()) return 0;
    const u32 c = static_cast<u8>(s[at]);
    if (c < 0x80) return c;
    if ((c >> 5) == 0x6) return ((c & 0x1Fu) << 6) | byte(at + 1);
    if ((c >> 4) == 0xE) return ((c & 0x0Fu) << 12) | (byte(at + 1) << 6) | byte(at + 2);
    return ((c & 0x07u) << 18) | (byte(at + 1) << 12) | (byte(at + 2) << 6) | byte(at + 3);
}

bool invert4(const f32 in[4][4], f64 out[4][4]) {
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

int digitsAfter(std::string_view spec, size_t at, int none) {
    int out = 0;
    if (at >= spec.size()) return none;
    for (; at < spec.size(); ++at) {
        if (spec[at] < '0' || spec[at] > '9') return none;
        out = std::min(out * 10 + (spec[at] - '0'), 20);
    }
    return out;
}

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

void quadBounds(const Quad& q, f32 out[4]) {
    const f32 margin = (q.flags & kQuadKinds) == kQuadShadow ? q.softness * 2.0f + 1.0f : 1.0f;
    const f32 h = q.rect[3] * 0.5f + margin, w = q.rect[2] * 0.5f + margin + std::fabs(quadShear(q.flags)) * h;
    const f32 co = std::fabs(std::cos(q.rotation)), si = std::fabs(std::sin(q.rotation));
    const f32 reach[2] = {co * w + si * h, si * w + co * h};
    for (int i = 0; i < 2; ++i) {
        const f32 middle = q.rect[i] + q.rect[2 + i] * 0.5f;
        out[i] = std::max(middle - reach[i], q.clip[i]), out[2 + i] = std::min(middle + reach[i], q.clip[2 + i]);
    }
}

void bend(Quad& q, const f32 m[4], f32 px, f32 py) {
    if ((q.flags & kQuadKinds) == kQuadLayer) { // stays upright: the box around where it goes
        const f32 cx = q.rect[0] + q.rect[2] * 0.5f - px, cy = q.rect[1] + q.rect[3] * 0.5f - py;
        const f32 w = std::fabs(m[0]) * q.rect[2] + std::fabs(m[2]) * q.rect[3], h = std::fabs(m[1]) * q.rect[2] + std::fabs(m[3]) * q.rect[3];
        q.rect[0] = px + m[0] * cx + m[2] * cy - w * 0.5f, q.rect[1] = py + m[1] * cx + m[3] * cy - h * 0.5f;
        q.rect[2] = w, q.rect[3] = h;
        q.softness *= std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2]));
        return;
    }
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

VectorPaint vectorPaint(const Paint& p) {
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
        case AnimProp::Blur: v.layerBlur = std::max(number, 0.0f); break;
        }
    }
}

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
    if (!v.fill.stops.empty()) l.paint = &v.fill;
    l.inner = &v.innerShadows;
    l.side = v.strokeSide;
    std::memcpy(l.dash, v.dash, sizeof(l.dash));
    l.dashSpeed = v.dashSpeed, l.blur = v.backdropBlur, l.layerBlur = v.layerBlur;
    l.spin = v.turn, l.lean = v.lean;
    std::memcpy(l.zoom, v.zoom, sizeof(l.zoom));
    std::memcpy(l.shift, v.shift, sizeof(l.shift));
    std::memcpy(l.tilt, v.tilt, sizeof(l.tilt));
    return l;
}

void lerpLook(Look& a, const Visual& b, f32 t, u32 mask) {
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
    if (mask & 8u) a.blur += (b.backdropBlur - a.blur) * t, a.layerBlur += (b.layerBlur - a.layerBlur) * t;
    if (mask & 256u) {
        a.spin += (b.turn - a.spin) * t, a.lean += (b.lean - a.lean) * t;
        for (int i = 0; i < 2; ++i) a.zoom[i] += (b.zoom[i] - a.zoom[i]) * t, a.shift[i] += (b.shift[i] - a.shift[i]) * t, a.tilt[i] += (b.tilt[i] - a.tilt[i]) * t;
    }
}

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

} // namespace mkui::parts
