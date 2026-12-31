#include "mkui/Document.h"

#include "mkui/Format.h"
#include "mkui/Host.h"

#include "mkcontract/Text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

namespace mkui {
namespace {

constexpr f32 kLargestNumber = 1e9f;

// Format line: true if the line is one (warns about other kinds/newer versions/wrong shapes through the host)
bool formatLine(const std::string& line, const std::string& path, Host& host) {
    mkcontract::FormatLine f;
    switch (mkcontract::parseFormatLine(line, f)) {
    case mkcontract::FormatParse::NotFormat: return false;
    case mkcontract::FormatParse::Malformed:
        host.log(LogLevel::Warn, path + ": expected \"@format <kind> <version>\", got \"" + line + "\" (ignored)");
        return true;
    case mkcontract::FormatParse::Ok: break;
    }
    if (f.kind != "ui")
        host.log(LogLevel::Warn, path + ": this is a '" + f.kind + "' file, expected 'ui'");
    else if (f.version > kUiFormat)
        host.log(LogLevel::Warn, path + ": written in ui format " + std::to_string(f.version) + ", this engine reads up to " +
                                     std::to_string(kUiFormat) + " - unknown keys are ignored (update the engine)");
    return true;
}

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

// The rest after the first word (text as is)
std::string rest(const std::string& line, size_t words) {
    size_t i = 0;
    for (size_t w = 0; w < words; ++w) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
    }
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    return line.substr(i);
}

bool parseNumber(const std::string& s, const Theme* theme, f32& out) {
    if (!s.empty() && s[0] == '$') return theme && theme->number(s.substr(1), out);
    char* end = nullptr;
    const f32 v = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || *end || std::isnan(v)) return false;
    out = std::clamp(v, -kLargestNumber, kLargestNumber); // whole numbers made of it stay in range
    return true;
}

int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parseColor(const std::string& s, ColorValue& out) {
    out = {};
    if (s == "none") return true;
    if (!s.empty() && s[0] == '$') {
        out.token = s.substr(1);
        return !out.token.empty();
    }
    if (s.size() != 7 && s.size() != 9) return false;
    if (s[0] != '#') return false;
    u8 c[4] = {0, 0, 0, 255};
    for (size_t i = 0; i < (s.size() - 1) / 2; ++i) {
        const int hi = hex(s[1 + i * 2]), lo = hex(s[2 + i * 2]);
        if (hi < 0 || lo < 0) return false;
        c[i] = static_cast<u8>(hi * 16 + lo);
    }
    out.rgba = rgba(c[0], c[1], c[2], c[3]);
    return true;
}

// 1, 2, or 4 values (CSS order: top right bottom left)
bool parseBox(const std::vector<std::string>& t, const Theme* theme, f32 out[4]) {
    f32 v[4] = {};
    const size_t n = t.size() - 1;
    if (n != 1 && n != 2 && n != 4) return false;
    for (size_t i = 0; i < n; ++i)
        if (!parseNumber(t[i + 1], theme, v[i])) return false;
    if (n == 1) v[1] = v[2] = v[3] = v[0];
    if (n == 2) {
        v[2] = v[0];
        v[3] = v[1];
    }
    for (int i = 0; i < 4; ++i) out[i] = v[i];
    return true;
}

bool parseSize(const std::string& s, const Theme* theme, SizeMode& mode, f32& value) {
    if (s == "hug") mode = SizeMode::Hug;
    else if (s == "fill") mode = SizeMode::Fill;
    else {
        mode = SizeMode::Fixed;
        return parseNumber(s, theme, value);
    }
    return true;
}

bool parseJustify(const std::string& s, Justify& out) {
    static const char* names[] = {"start", "center", "end", "space-between", "space-around", "space-evenly"};
    for (int i = 0; i < 6; ++i)
        if (s == names[i]) {
            out = static_cast<Justify>(i);
            return true;
        }
    return false;
}

bool parseAlign(const std::string& s, Align& out) {
    static const char* names[] = {"auto", "start", "center", "end", "stretch"};
    for (int i = 0; i < 5; ++i)
        if (s == names[i]) {
            out = static_cast<Align>(i);
            return true;
        }
    return false;
}

bool parseConstraint(const std::string& s, Constraint& out) {
    if (s == "left" || s == "top") out = Constraint::Start;
    else if (s == "right" || s == "bottom") out = Constraint::End;
    else if (s == "leftright" || s == "topbottom") out = Constraint::Both;
    else if (s == "center") out = Constraint::Center;
    else if (s == "scale") out = Constraint::Scale;
    else return false;
    return true;
}

bool parsePaint(const std::vector<std::string>& t, const Theme* theme, Paint& out) {
    out = {};
    if (t.size() == 2) {
        if (!parseColor(t[1], out.c0)) return false;
        out.kind = t[1] == "none" ? PaintKind::None : PaintKind::Solid;
        return true;
    }
    if (t.size() < 2) return false;
    const size_t numbers = t[1] == "linear" || t[1] == "radial" ? 4 : t[1] == "conic" ? 3 : 0; // then colors, each with its place (0..1) or without
    if (!numbers || t.size() < 2 + numbers + 2) return false;
    out.kind = t[1] == "linear" ? PaintKind::Linear : t[1] == "radial" ? PaintKind::Radial : PaintKind::Conic;
    for (size_t i = 0; i < numbers; ++i)
        if (!parseNumber(t[2 + i], theme, out.p[i])) return false;
    std::vector<PaintStop> stops;
    bool placed = false;
    for (size_t i = 2 + numbers; i < t.size(); ++i) {
        PaintStop s;
        s.at = -1.0f;
        if (!parseColor(t[i], s.color)) return false;
        f32 at = 0;
        if (i + 1 < t.size() && t[i + 1][0] != '#' && parseNumber(t[i + 1], theme, at)) s.at = std::clamp(at, 0.0f, 1.0f), placed = true, ++i;
        stops.push_back(std::move(s));
    }
    if (stops.size() < 2) return false;
    out.c0 = stops.front().color, out.c1 = stops.back().color;
    if (stops.size() == 2 && !placed && out.kind != PaintKind::Conic) return true;
    // Those without a place lie evenly between the ones that have one
    if (stops.front().at < 0.0f) stops.front().at = 0.0f;
    if (stops.back().at < 0.0f) stops.back().at = 1.0f;
    for (size_t i = 1; i < stops.size(); ++i) {
        size_t next = i;
        while (stops[next].at < 0.0f) ++next;
        if (next > i) stops[i].at = stops[i - 1].at + (stops[next].at - stops[i - 1].at) / static_cast<f32>(next - i + 1);
        stops[i].at = std::max(stops[i].at, stops[i - 1].at);
    }
    out.stops = std::move(stops);
    return true;
}

bool parseShape(const std::vector<std::string>& t, const std::string& line, const Theme* theme, Shape& out) {
    const size_t args = t.size() - 1;
    if (args < 1) return false;
    const LineCap cap = out.cap; // lines of their own
    const LineJoin join = out.join;
    out = {};
    out.cap = cap, out.join = join;
    const auto numbers = [&](size_t least, size_t most) {
        if (args - 1 < least || args - 1 > most) return false;
        for (size_t i = 0; i + 1 < args; ++i)
            if (!parseNumber(t[2 + i], theme, out.p[i])) return false;
        return true;
    };
    using Kind = Shape::Kind;
    if (t[1] == "box") return args == 1;
    if (t[1] == "ellipse") return out.kind = Kind::Ellipse, args == 1;
    if (t[1] == "polygon") return out.kind = Kind::Polygon, numbers(1, 2) && out.p[0] >= 3.0f;
    if (t[1] == "star") return out.kind = Kind::Star, out.p[1] = 0.5f, numbers(1, 3) && out.p[0] >= 3.0f;
    if (t[1] == "ring") return out.kind = Kind::Ring, out.p[2] = 360.0f, numbers(1, 3);
    if (t[1] != "path" || args < 4) return false;
    out.kind = Kind::Path;
    return parseNumber(t[2], theme, out.w) && parseNumber(t[3], theme, out.h) && out.w > 0.0f && out.h > 0.0f && parsePathData(rest(line, 4), out.path);
}

template <size_t N, class E>
bool parseName(const std::string& s, const char* const (&names)[N], E& out) {
    for (size_t i = 0; i < N; ++i)
        if (s == names[i]) return out = static_cast<E>(i), true;
    return false;
}

bool parseState(const std::string& s, State& out) {
    static const char* names[] = {"normal", "hover", "pressed", "focus", "disabled", "checked", "show", "hide", "dragged", "drop"};
    for (int i = 0; i < 10; ++i) // the "when" slots have no name
        if (s == names[i]) {
            out = static_cast<State>(i);
            return true;
        }
    if (s == "invalid") return out = State::Invalid, true;
    return false;
}

bool isStyleLine(const std::string& line) {
    return line.compare(0, 5, "style") == 0 && (line.size() == 5 || line[5] == ' ' || line[5] == '\t');
}

bool parseCmp(const std::string& s, Cmp* out = nullptr) {
    static const struct { const char* name; Cmp cmp; } ops[] = {{"==", Cmp::Eq}, {"!=", Cmp::Ne}, {"<", Cmp::Lt}, {"<=", Cmp::Le}, {">", Cmp::Gt}, {">=", Cmp::Ge}};
    for (const auto& o : ops)
        if (s == o.name) {
            if (out) *out = o.cmp;
            return true;
        }
    return false;
}

// "at portrait ...", "at aspect >= 2 at device phone ...": gives how many words the conditions take (0: one isn't valid)
size_t parseAt(const std::vector<std::string>& t, AtRule& out) {
    static constexpr const char* kNumbers[] = {"aspect", "width", "height", "dpi"}; // AtTest::What
    size_t at = 0;
    out.tests.clear();
    while (at + 1 < t.size() && t[at] == "at") {
        AtTest test;
        const std::string& k = t[at + 1];
        size_t takes = 2;
        if (k == "portrait") test.cmp = Cmp::Lt;
        else if (k == "landscape") test.cmp = Cmp::Ge;
        else if (k == "ultrawide") test.cmp = Cmp::Ge, test.value = 2.3f;
        else if (k == "device") {
            const auto known = at + 2 < t.size() ? std::find(std::begin(kDeviceNames), std::end(kDeviceNames), t[at + 2]) : std::end(kDeviceNames);
            if (known == std::end(kDeviceNames)) return 0;
            test.what = AtTest::What::Device, test.cmp = Cmp::Eq, test.value = static_cast<f32>(known - std::begin(kDeviceNames)), takes = 3;
        } else {
            const auto known = std::find(std::begin(kNumbers), std::end(kNumbers), k);
            if (known == std::end(kNumbers) || at + 3 >= t.size() || !parseCmp(t[at + 2], &test.cmp) || !parseNumber(t[at + 3], nullptr, test.value) || test.value <= 0.0f) return 0;
            test.what = static_cast<AtTest::What>(known - std::begin(kNumbers)), takes = 4;
        }
        out.tests.push_back(test);
        at += takes;
    }
    return at;
}

// Lines of the same property replace each other from one style layer to the next
std::string mergeKey(const std::string& line);
} // namespace

std::string lineKey(const std::string& line) { return mergeKey(line); }

namespace {
std::string mergeKey(const std::string& line) {
    const std::vector<std::string> t = split(line);
    if (t.empty()) return {};
    const std::string& k = t[0];
    if (k == "on" && t.size() > 2) return "on " + t[1] + " " + mergeKey(rest(line, 2));
    if ((k == "span" || k == "gesture" || k == "setLocal" || k == "sound") && t.size() > 1) return k + " " + t[1];
    if (k == "at") {
        AtRule rule;
        if (const size_t at = parseAt(t, rule)) return line.substr(0, line.size() - rest(line, at).size()) + mergeKey(rest(line, at));
    }
    if (k == "when" && t.size() > 2) { // the same condition and property replace each other
        const size_t at = t.size() > 4 && parseCmp(t[2]) ? 4 : 2;
        std::string key = "when " + t[1] + " " + (at == 4 ? t[2] + " " + t[3] : std::string());
        return key + " " + mergeKey(rest(line, at));
    }
    if (k == "transition" && t.size() > 1)
        for (const char* name : kTransitionPropNames)
            if (t[1] == name) return "transition " + t[1];
    if (k == "key" || k == "content") return "text";
    for (const char* w : {"button", "toggle", "slider", "select", "scroll", "list", "textInput", "radio", "step", "pad", "typeKey", "resizes"})
        if (k == w) return "widget";
    return k;
}

void mergeLayer(std::vector<std::string>& out, const std::vector<std::string>& layer) {
    std::vector<std::string> keys;
    for (const std::string& line : layer) keys.push_back(mergeKey(line));
    out.erase(std::remove_if(out.begin(), out.end(),
                             [&](const std::string& line) { return std::find(keys.begin(), keys.end(), mergeKey(line)) != keys.end(); }),
              out.end());
    out.insert(out.end(), layer.begin(), layer.end());
}

struct StyleExpander {
    const std::vector<Style>& local;
    const Theme* theme;
    std::vector<std::string>* errors;
    std::vector<const Style*> open, applied;
    std::vector<std::string> out;

    static const Style* find(const std::vector<Style>& styles, const std::string& name) {
        for (const Style& s : styles)
            if (s.name == name) return &s;
        return nullptr;
    }
    void fail(const std::string& message) {
        if (errors) errors->push_back(message);
    }
    // fromTheme: a theme style's "style" lines name theme styles only
    void use(const std::string& line, bool fromTheme) {
        const std::vector<std::string> names = split(line);
        if (names.size() < 2) fail("expected \"style <name> [name...]\"");
        for (size_t i = 1; i < names.size(); ++i) {
            const Style* s = fromTheme ? nullptr : find(local, names[i]);
            const bool inTheme = !s;
            if (!s && theme) s = find(theme->styles, names[i]);
            if (!s) fail("no style named '" + names[i] + "'");
            else if (std::find(open.begin(), open.end(), s) != open.end()) fail("style '" + names[i] + "' builds on itself");
            else if (std::find(applied.begin(), applied.end(), s) == applied.end()) apply(*s, inTheme);
        }
    }
    void apply(const Style& s, bool fromTheme) {
        open.push_back(&s);
        std::vector<std::string> own;
        for (const std::string& line : s.lines)
            if (isStyleLine(line)) use(line, fromTheme);
            else own.push_back(line);
        mergeLayer(out, own);
        open.pop_back();
        applied.push_back(&s);
    }
};

constexpr const char* kEaseNames[] = {"linear", "easeIn", "easeOut", "easeInOut", "easeInSine", "easeOutSine", "easeInOutSine", "easeInQuad", "easeOutQuad",
                                      "easeInOutQuad", "easeInExpo", "easeOutExpo", "easeInOutExpo", "easeInBack", "easeOutBack", "easeInOutBack",
                                      "easeOutElastic", "easeInBounce", "easeOutBounce", "hold"};
static_assert(std::size(kEaseNames) == static_cast<size_t>(Ease::Named));
constexpr const char* kEaseUsage = "linear|easeIn|easeOut|easeInOut (also ...Sine, ...Quad, ...Expo, ...Back), easeOutElastic, easeInBounce, easeOutBounce, hold, bezier(x1,y1,x2,y2), spring(<swings>), steps(<count>)";

// The value of a "local" or "setLocal" line
void readLocal(const std::string& word, WhenValue& kind, f64& number, std::string& text) {
    char* end = nullptr;
    const f64 v = std::strtod(word.c_str(), &end);
    if (!word.empty() && *end == '\0' && std::isfinite(v)) kind = WhenValue::Number, number = v;
    else if (word == "true" || word == "false") kind = WhenValue::Bool, number = word == "true" ? 1.0 : 0.0;
    else kind = WhenValue::String, text = word.size() >= 2 && word.front() == '"' && word.back() == '"' ? word.substr(1, word.size() - 2) : word;
}

// Condition of a "when" line or of a machine's step from t[at] on: "{field}" or "{field} <op> <value>". Gives where it ends, 0: none
size_t parseCondition(const std::vector<std::string>& t, size_t at, WhenRule& w, const char** problem) {
    if (at >= t.size() || t[at].size() < 3 || t[at].front() != '{' || t[at].back() != '}') return 0;
    w.field = t[at].substr(1, t[at].size() - 2);
    if (at + 2 >= t.size() || !parseCmp(t[at + 1], &w.cmp)) return at + 1;
    const std::string& c = t[at + 2];
    char* end = nullptr;
    const f64 number = std::strtod(c.c_str(), &end);
    if (!c.empty() && end && *end == '\0' && std::isfinite(number)) {
        w.kind = WhenValue::Number;
        w.number = number;
    } else if (c == "true" || c == "false") {
        w.kind = WhenValue::Bool;
        w.number = c == "true" ? 1.0 : 0.0;
    } else {
        w.kind = WhenValue::String;
        w.text = c.size() >= 2 && c.front() == '"' && c.back() == '"' ? c.substr(1, c.size() - 2) : c;
        if (w.cmp != Cmp::Eq && w.cmp != Cmp::Ne) {
            if (problem) *problem = "a word compares with == and != only";
            return 0;
        }
    }
    return at + 3;
}

bool parseProp(const std::string& s, AnimProp& out) {
    for (size_t i = 0; i < std::size(kAnimPropNames); ++i)
        if (s == kAnimPropNames[i]) return out = static_cast<AnimProp>(i), true;
    return false;
}

// Collects the "animate <name>" ... "end" blocks of one file
struct AnimBlock {
    bool open = false, keep = false;
    u32 line = 0;
    std::string name;
    std::vector<std::pair<u32, std::string>> body;

    void begin(const std::vector<std::string>& t, u32 lineNo) {
        body.clear();
        open = true;
        keep = t.size() == 2;
        line = lineNo;
        name = keep ? t[1] : std::string();
    }
    template <class Error>
    void finish(std::vector<Animation>& out, const Theme* theme, const Error& error) {
        if (!keep) return error(line, "expected \"animate <name>\""), void();
        for (const Animation& other : out)
            if (other.name == name) return error(line, "animation '" + name + "' is defined twice"), void();
        Animation a;
        a.name = name;
        bool timed = false;                          // has a duration line; without one it ends with its last key
        std::vector<std::pair<AnimProp, f32>> bare; // keys without an easing
        for (const auto& [lineNo, text] : body) {
            const std::vector<std::string> t = split(text);
            const std::string& k = t[0];
            const size_t args = t.size() - 1;
            AnimTrack track;
            f32 value = 0;
            if (k == "duration") {
                if (args != 1 || !parseNumber(t[1], theme, value) || value <= 0.0f) error(lineNo, "duration <seconds> above 0");
                else a.duration = value, timed = true;
            } else if (k == "easing") {
                if (args != 1 || !parseEase(t[1], a.ease)) error(lineNo, std::string("easing ") + kEaseUsage);
            } else if (k == "loop") {
                const bool counted = args == 2 && parseNumber(t[2], theme, value) && value >= 1.0f && t[1] != "once";
                a.loops = counted ? static_cast<u32>(value) : 0u;
                if (args != 1 && !counted) error(lineNo, "loop once|loop|pingpong [<times>]");
                else if (t[1] == "once") a.loop = AnimLoop::Once;
                else if (t[1] == "loop") a.loop = AnimLoop::Repeat;
                else if (t[1] == "pingpong") a.loop = AnimLoop::PingPong;
                else error(lineNo, "loop once|loop|pingpong [<times>]");
            } else if (k == "delay") {
                if (args != 1 || !parseNumber(t[1], theme, value) || value < 0.0f) error(lineNo, "delay <seconds>");
                else a.delay = value;
            } else if (k == "event") {
                if (args != 2 || !parseNumber(t[1], theme, value) || value < 0.0f) error(lineNo, "event <seconds> <action>");
                else a.events.push_back({value, t[2]});
            } else if (k == "onEnd") {
                if (args != 1) error(lineNo, "onEnd <action>");
                else a.endAction = t[1];
            } else if (k == "path") {
                const bool turns = args > 0 && t.back() == "turn";
                std::vector<f32> points;
                bool good = true;
                for (size_t i = 1; i <= args - (turns ? 1 : 0) && good; ++i) {
                    good = parseNumber(t[i], theme, value);
                    points.push_back(value);
                }
                if (!good || points.size() < 4 || points.size() % 2) error(lineNo, "path <x0> <y0> <x1> <y1> ... [turn]");
                else a.path = std::move(points), a.pathTurns = turns;
            } else if (k == "key") {
                AnimKey key;
                AnimProp prop;
                Ease ease = Ease::Linear;
                const bool eased = args == 4 && parseEase(t[4], ease);
                if ((args != 3 && !eased) || !parseNumber(t[1], theme, key.time) || key.time < 0.0f || !parseProp(t[2], prop) ||
                    !(isColorProp(prop) ? parseColor(t[3], key.color) : parseNumber(t[3], theme, key.value))) {
                    error(lineNo, std::string("key <seconds> <property> <value> [easing]: ") + kEaseUsage);
                    continue;
                }
                key.ease = ease;
                AnimTrack* to = nullptr;
                for (AnimTrack& old : a.tracks)
                    if (old.prop == prop) to = &old;
                if (to && to->keys.empty()) {
                    error(lineNo, "'" + t[2] + "' has keys and a line of its own: use one of them");
                    continue;
                }
                if (!to) {
                    track.prop = prop;
                    a.tracks.push_back(track);
                    to = &a.tracks.back();
                }
                // By time; of keys at the same time the later line is what the value goes on from (a jump)
                auto at = std::upper_bound(to->keys.begin(), to->keys.end(), key.time, [](f32 time, const AnimKey& other) { return time < other.time; });
                if (!eased) bare.emplace_back(prop, key.time);
                to->keys.insert(at, key);
            } else if (parseProp(k, track.prop)) {
                const bool color = isColorProp(track.prop);
                if (args != 2 || !(color ? parseColor(t[1], track.c0) && parseColor(t[2], track.c1)
                                         : parseNumber(t[1], theme, track.from) && parseNumber(t[2], theme, track.to))) {
                    error(lineNo, "bad '" + k + "': " + k + (color ? " <from color> <to color>" : " <from> <to>"));
                    continue;
                }
                bool keyed = false;
                for (const AnimTrack& old : a.tracks) keyed |= old.prop == track.prop && !old.keys.empty();
                if (keyed) error(lineNo, "'" + k + "' has keys and a line of its own: use one of them");
                else addTrack(a, track);
            } else {
                error(lineNo, "unknown animation line '" + k + "' (opacity, brightness, radius, fill, color, tint, x, y, scale, rotation, sweep, turn, zoomX, zoomY, skew, tiltX, tiltY, key, path, duration, delay, easing, loop, event, onEnd)");
            }
        }
        f32 last = 0.0f;
        for (AnimTrack& track : a.tracks)
            for (AnimKey& key : track.keys) {
                last = std::max(last, key.time);
                for (const auto& [prop, time] : bare)
                    if (prop == track.prop && time == key.time) key.ease = a.ease; // the animation's own
            }
        if (!timed && last > 0.0f) a.duration = last;
        else if (last > a.duration + 1e-4f) error(line, "animation '" + name + "' has a key after its duration");
        for (const AnimEvent& e : a.events)
            if (e.time > a.duration + 1e-4f) error(line, "animation '" + name + "' has an event after its duration");
        if (a.tracks.empty() && a.path.empty() && a.events.empty()) return error(line, "animation '" + name + "' animates nothing"), void();
        std::stable_sort(a.events.begin(), a.events.end(), [](const AnimEvent& x, const AnimEvent& y) { return x.time < y.time; });
        out.push_back(std::move(a));
    }
    static void addTrack(Animation& a, const AnimTrack& track) {
        for (AnimTrack& old : a.tracks)
            if (old.prop == track.prop) {
                old = track;
                return;
            }
        a.tracks.push_back(track);
    }
};

// Collects the "style <name>" ... "end" blocks of one file
struct StyleBlock {
    Style style;
    bool open = false, keep = false;
    u32 line = 0;
    std::vector<std::pair<u32, std::string>> body;

    void begin(const std::vector<std::string>& t, u32 lineNo) {
        style = {};
        body.clear();
        open = true;
        keep = t.size() == 2;
        line = lineNo;
        if (keep) style.name = t[1];
    }
    // After the block: checks its lines (the theme's numbers are all known by then) and adds it to styles
    template <class Error>
    void finish(std::vector<Style>& styles, const Theme* theme, const Error& error) {
        for (const auto& [lineNo, text] : body) {
            if (!isStyleLine(text)) {
                Node probe;
                probe.kind = NodeKind::Text; // takes every property, textInput too
                std::string message;
                const std::string word = split(text)[0];
                if (word == "id" || word == "set") {
                    error(lineNo, "'" + word + "' belongs to a node, not a style");
                    continue;
                }
                if (!applyProperty(probe, text, theme, &message)) {
                    error(lineNo, message);
                    continue;
                }
            }
            style.lines.push_back(text);
        }
        if (!keep) error(line, "expected \"style <name>\"");
        else if (StyleExpander::find(styles, style.name)) error(line, "style '" + style.name + "' is defined twice");
        else styles.push_back(std::move(style));
    }
};

} // namespace

std::vector<std::string> expandStyles(const std::vector<std::string>& lines, const std::vector<Style>& local, const Theme* theme,
                                      std::vector<std::string>* errors) {
    StyleExpander e{local, theme, errors, {}, {}, {}};
    std::vector<std::string> own;
    for (const std::string& line : lines)
        if (isStyleLine(line)) e.use(line, false);
        else own.push_back(line);
    mergeLayer(e.out, own);
    return e.out;
}

u32 Theme::color(const ColorValue& c, u32 fallback) const {
    if (c.token.empty()) return c.rgba;
    for (const auto& [name, value] : colors)
        if (name == c.token) return value;
    return fallback;
}

bool Theme::number(const std::string& name, f32& out) const {
    for (const auto& [n, v] : numbers)
        if (n == name) {
            out = v;
            return true;
        }
    return false;
}

bool readSound(const std::vector<std::string>& t, std::vector<Sound>& out) {
    if (t.size() != 3) return false;
    const auto name = std::find(std::begin(kSoundNames), std::end(kSoundNames), t[1]);
    if (name == std::end(kSoundNames)) return false;
    Sound sound{static_cast<SoundOn>(name - std::begin(kSoundNames)), t[2] == "none" ? std::string() : t[2]};
    for (Sound& s : out)
        if (s.on == sound.on) return s = std::move(sound), true;
    out.push_back(std::move(sound));
    return true;
}

const std::vector<std::string>* Theme::fontsOf(const std::string& language) const {
    const std::string plain = language.substr(0, language.find_first_of("-_"));
    for (const std::string& name : {language, plain})
        for (const FontOrder& f : fonts)
            if (f.language == name) return &f.files;
    return nullptr;
}

// The property line a resource stands for
std::string resourceLine(const Resource& r) {
    std::string line = r.kind == "paint" ? "fill" : r.kind == "image" ? "src" : r.kind;
    for (const std::string& a : r.args) line += " " + a;
    return line;
}

bool loadTheme(Theme& out, Host& host, std::vector<std::string>* errors, const std::vector<std::string>& variants) {
    out = {};
    const std::string path = std::string("assets/") + kThemeFile;
    std::string text;
    if (!host.readFile(kThemeFile, text)) return false;
    readAsCurrent(text);
    u32 lineNo = 0;
    size_t pos = 0;
    auto report = [&](u32 at, const std::string& message) {
        if (errors) errors->push_back(std::string(kThemeFile) + "(" + std::to_string(at) + "): " + message);
    };
    std::vector<StyleBlock> blocks;
    std::vector<AnimBlock> anims;
    AnimBlock anim;
    std::vector<u32> resourceLines;
    StyleBlock block;
    std::vector<std::pair<u32, std::vector<std::string>>> varied; // "variant <name> <line>": after the plain lines, whose values they replace
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++lineNo;
        if (line.empty() || line[0] == '#') continue;
        if (formatLine(line, path, host)) continue;
        const std::vector<std::string> t = split(line);
        if (block.open) {
            if (t[0] == "end") {
                block.open = false;
                blocks.push_back(block);
            } else block.body.emplace_back(lineNo, line);
            continue;
        }
        if (anim.open) {
            if (t[0] == "end") {
                anim.open = false;
                anims.push_back(anim);
            } else anim.body.emplace_back(lineNo, line);
            continue;
        }
        if (t[0] == "animate") {
            anim.begin(t, lineNo);
            continue;
        }
        if (t[0] == "style") {
            block.begin(t, lineNo);
            continue;
        }
        if (t[0] == "variant") {
            static constexpr const char* kVaried[] = {"color", "number", "paint", "shadow", "font", "image"};
            if (t.size() < 5 || std::none_of(std::begin(kVaried), std::end(kVaried), [&](const char* k) { return t[2] == k; }))
                report(lineNo, "variant <name> color|number|paint|shadow|font|image <name> <value>");
            else {
                if (std::find(out.variants.begin(), out.variants.end(), t[1]) == out.variants.end()) out.variants.push_back(t[1]);
                varied.emplace_back(lineNo, t);
            }
            continue;
        }
        bool ok = t.size() == 3;
        if (ok && t[0] == "color") {
            ColorValue c;
            ok = parseColor(t[2], c) && c.token.empty();
            if (ok) out.colors.emplace_back(t[1], c.rgba);
        } else if (ok && t[0] == "number") {
            f32 v = 0;
            ok = parseNumber(t[2], nullptr, v);
            if (ok) out.numbers.emplace_back(t[1], v);
        } else if (t.size() >= 4 && t[0] == "map") {
            bool repeated = false;
            for (const MapEntry& e : out.maps) repeated |= e.name == t[1] && e.value == t[2];
            if (repeated) report(lineNo, "map '" + t[1] + "' lists " + t[2] + " twice");
            else out.maps.push_back({t[1], t[2], rest(line, 3)});
            continue;
        } else if (t[0] == "sound") {
            if (!readSound(t, out.sounds)) report(lineNo, "sound press|focus|change|open|close|refuse <event|none>");
            continue;
        } else if (t[0] == "fonts") {
            const bool repeated = t.size() > 1 && std::any_of(out.fonts.begin(), out.fonts.end(), [&](const FontOrder& f) { return f.language == t[1]; });
            if (t.size() < 3) report(lineNo, "fonts <language> <file> [<file> ...]");
            else if (repeated) report(lineNo, "fonts " + t[1] + " is listed twice");
            else {
                FontOrder order{t[1], {t.begin() + 2, t.end()}};
                for (std::string& file : order.files)
                    for (const char* ext : {".ttf", ".otf", ".ttc"})
                        if (file.size() > 4 && file.ends_with(ext)) file.resize(file.size() - 4);
                out.fonts.push_back(std::move(order));
            }
            continue;
        } else if (t.size() >= 3 && t[0] == "prompt") {
            bool repeated = false;
            for (const Prompt& p : out.prompts) repeated |= p.input == t[1];
            if (repeated) report(lineNo, "prompt " + t[1] + " is listed twice");
            else out.prompts.push_back({t[1], rest(line, 2)});
            continue;
        } else if (t.size() >= 3 && (t[0] == "paint" || t[0] == "shadow" || t[0] == "font" || t[0] == "image")) {
            Resource r{t[0], t[1], std::vector<std::string>(t.begin() + 2, t.end())};
            bool repeated = false;
            for (const Resource& other : out.resources) repeated |= other.kind == r.kind && other.name == r.name;
            for (const auto& c : out.colors) repeated |= r.kind == "paint" && c.first == r.name;
            if (repeated && r.kind != "shadow") report(lineNo, t[0] + " '" + t[1] + "' is defined twice (a paint also shares its names with colors)");
            else {
                out.resources.push_back(r);
                resourceLines.push_back(lineNo);
            }
            continue;
        } else {
            ok = false;
        }
        if (!ok) report(lineNo, "expected \"color <name> #RRGGBB\", \"number <name> <value>\", \"paint|shadow|font|image <name> ...\", \"map <name> <value> <result>\", \"prompt <input> <picture or text>\", \"sound <when> <event>\", \"fonts <language> <file>\" or \"style <name>\"");
    }
    if (block.open) report(block.line, "style without end");
    if (anim.open) report(anim.line, "animate without end");
    for (const std::string& variant : variants) {
        std::vector<std::string> begun; // a shadow's first line of a variant replaces the plain layers, its next ones add to it
        for (const auto& entry : varied) {
            const u32 at = entry.first; // names a lambda can take
            const std::vector<std::string>& t = entry.second;
            if (t[1] != variant) continue;
            const std::string &kind = t[2], &name = t[3];
            const auto put = [&](auto& list, const auto& value) {
                for (auto& [n, v] : list)
                    if (n == name) return void(v = value);
                report(at, "variant " + variant + ": the theme has no " + kind + " '" + name + "' to change");
            };
            ColorValue c;
            f32 v = 0;
            if (kind == "color") {
                if (t.size() == 5 && parseColor(t[4], c) && c.token.empty()) put(out.colors, c.rgba);
                else report(at, "variant <name> color <name> #RRGGBB");
            } else if (kind == "number") {
                if (t.size() == 5 && parseNumber(t[4], nullptr, v)) put(out.numbers, v);
                else report(at, "variant <name> number <name> <value>");
            } else {
                Resource made{kind, name, std::vector<std::string>(t.begin() + 4, t.end())};
                const auto same = [&](const Resource& r) { return r.kind == kind && r.name == name; };
                const auto first = std::find_if(out.resources.begin(), out.resources.end(), same);
                if (first == out.resources.end()) {
                    report(at, "variant " + variant + ": the theme has no " + kind + " '" + name + "' to change");
                    continue;
                }
                if (std::find(begun.begin(), begun.end(), kind + name) != begun.end()) {
                    out.resources.push_back(made), resourceLines.push_back(at);
                    continue;
                }
                begun.push_back(kind + name);
                const size_t keep = static_cast<size_t>(first - out.resources.begin());
                out.resources[keep] = made, resourceLines[keep] = at;
                for (size_t i = out.resources.size(); i-- > keep + 1;)
                    if (same(out.resources[i])) {
                        out.resources.erase(out.resources.begin() + static_cast<std::ptrdiff_t>(i));
                        resourceLines.erase(resourceLines.begin() + static_cast<std::ptrdiff_t>(i));
                    }
            }
        }
    }
    for (AnimBlock& b : anims) b.finish(out.animations, &out, report);
    // Resources are checked like style lines, once every number is known
    for (size_t i = out.resources.size(); i-- > 0;) {
        const Resource& r = out.resources[i];
        Node probe;
        probe.kind = NodeKind::Text;
        std::string message;
        if (!applyProperty(probe, resourceLine(r), r.args.size() == 1 ? nullptr : &out, &message)) {
            report(resourceLines[i], message);
            out.resources.erase(out.resources.begin() + static_cast<std::ptrdiff_t>(i));
            resourceLines.erase(resourceLines.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
    for (StyleBlock& b : blocks) b.finish(out.styles, &out, report);
    return true;
}

// Property keywords applyProperty reads (for the "did you mean" hint of an unknown one; a keyword missing here only loses its hint)
constexpr const char* kPropertyNames[] = {
    "aspectRatio", "focusGroup", "foldBy", "folds", "into", "mapAt", "mapSize", "resizes",
    "hint", "keepMotion", "label", "live", "mirror", "role", "textScale", "unread", "value",
    "filter", "filterBy", "group", "leave", "rowFor", "rowKey", "search", "sort", "sortBy",
    "autoSize", "backHidden", "backdropBlur", "blur", "curve", "dash", "direction", "effect", "linkAction", "textFill", "typedAction", "typewriter", "writing", "fit", "glow", "innerShadow", "pivot", "shape", "shift", "strokeAlign", "strokeCap", "strokeJoin", "tile", "tileSpeed", "tilt", "turn", "turnField", "zoom",
    "absolute", "align", "alignContent", "alignSelf", "at", "bleed", "blend", "brightness", "brightnessField", "button", "cell", "clip", "closes", "color", "colorField", "columns",
    "constraints", "content", "disabled", "drag", "drop", "fill", "fillHsv", "flip", "focusDown", "focusLeft", "focusRight", "focusUp", "font", "fontSize", "fontSizeField",
    "gap", "gesture", "gradientField", "hidden", "id", "indent", "inputAction", "inputRange", "inputType", "justify", "justifyItems", "justifySelf", "key", "layout", "letterSpacing", "lineHeight", "list",
    "margin", "mask", "max", "maxLength", "maxLines", "min", "minLength", "modal", "multiline", "offsetField", "on", "opacity", "opens", "opacityField", "outline", "outlineColorField", "outlineField",
    "overflow", "pad", "padding", "padRange", "pageField", "popup", "radialPick", "radio", "moveTransition", "countUp", "play", "playDelay", "placeholder", "particleBurst", "particleColor", "particleDirection", "particleGravity", "particleSize", "particleSpeed", "particleSpin", "particles", "pos", "radius", "refresh", "repeat", "rotation", "rows", "safeArea", "sameWidth", "scaleField", "scroll", "scrollBounce", "scrollSmooth", "scrollSnap", "select", "setLocal", "shadow", "size", "skew",
    "skewField", "slice", "slider", "slot", "sound", "span", "squeeze", "squeezeField", "src", "step", "strike", "stroke", "style", "sweep", "sweepField", "sweepFrom",
    "textAlign", "textInput", "thumb", "tint", "toggle", "tooltip", "typeKey",
    "transform", "transition", "underline", "verticalAlign", "virtual", "visible", "when", "widthRatio", "wrap"};

size_t editDistance(const std::string& a, const std::string& b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t above = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = above;
        }
    }
    return row[b.size()];
}

// The closest property keyword within 1 to 3 edits (at most a third of the word); empty when none is close
std::string closestProperty(const std::string& word) {
    std::string best;
    size_t bestDistance = std::max<size_t>(1, std::min<size_t>(3, word.size() / 3)) + 1;
    for (const char* name : kPropertyNames) {
        const size_t d = editDistance(word, name);
        if (d < bestDistance) {
            bestDistance = d;
            best = name;
        }
    }
    return best;
}

void Shape::outline(f32 boxW, f32 boxH, const f32 radii[4], VectorPath& out) const {
    switch (kind) {
    case Kind::Box: return addRect(out, 0.0f, 0.0f, boxW, boxH, radii);
    case Kind::Ellipse: return addEllipse(out, boxW * 0.5f, boxH * 0.5f, boxW * 0.5f, boxH * 0.5f);
    case Kind::Polygon: return addPolygon(out, boxW, boxH, static_cast<u32>(p[0]), p[1]);
    case Kind::Star: return addStar(out, boxW, boxH, static_cast<u32>(p[0]), p[1], p[2]);
    case Kind::Ring: return addRing(out, boxW, boxH, p[0], p[1], p[2]);
    case Kind::Path:
        out = path;
        for (VectorPath::Sub& s : out.subs)
            for (size_t i = 0; i + 1 < s.points.size(); i += 2) s.points[i] *= boxW / w, s.points[i + 1] *= boxH / this->h;
        return;
    }
}

namespace {
f32 loopPosition(const Animation& a, f32 t) { // 0..1 before the easing
    const f32 d = std::max(a.duration, 0.0001f);
    f32 p = 0.0f;
    t -= a.delay;
    if (a.loops && t >= a.length()) return a.loop == AnimLoop::PingPong && a.loops % 2 == 0 ? 0.0f : 1.0f; // rests at its end
    switch (a.loop) {
    case AnimLoop::Once: p = std::min(std::max(t, 0.0f) / d, 1.0f); break;
    case AnimLoop::Repeat: p = std::fmod(std::max(t, 0.0f), d) / d; break;
    case AnimLoop::PingPong: {
        const f32 q = std::fmod(std::max(t, 0.0f), 2.0f * d) / d;
        p = q <= 1.0f ? q : 2.0f - q;
        break;
    }
    }
    return p;
}
} // namespace

f32 animationPhase(const Animation& a, f32 t) { return easeProgress(loopPosition(a, t), 1.0f, 0.0f, a.ease); }

AnimValue animationValue(const Animation& a, const AnimTrack& track, f32 t) {
    AnimValue out;
    if (track.keys.empty()) {
        out.mix = animationPhase(a, t);
        out.number = track.from + (track.to - track.from) * out.mix;
        out.c0 = &track.c0, out.c1 = &track.c1;
        return out;
    }
    const f32 at = loopPosition(a, t) * a.duration;
    size_t next = 0;
    while (next < track.keys.size() && track.keys[next].time <= at) ++next;
    const AnimKey& to = track.keys[std::min(next, track.keys.size() - 1)];
    const AnimKey& from = next ? track.keys[next - 1] : to; // before the first key: its value
    if (next && next < track.keys.size()) out.mix = easeProgress((at - from.time) / std::max(to.time - from.time, 1e-6f), 1.0f, 0.0f, to.ease);
    out.number = from.value + (to.value - from.value) * out.mix;
    out.c0 = &from.color, out.c1 = &to.color;
    return out;
}

std::vector<PlayStep> playSteps(const Document& doc, const std::vector<Animation>& theme) {
    std::vector<PlayStep> out;
    for (size_t i = 0; i < doc.nodes.size(); ++i) {
        const Node& n = doc.nodes[i];
        if (!n.hasPlay || n.play.empty()) continue;
        const auto find = [&](const std::vector<Animation>& list) -> const Animation* {
            for (const Animation& a : list)
                if (a.name == n.play) return &a;
            return nullptr;
        };
        const Animation* a = find(doc.animations);
        PlayStep step;
        step.shared = !a;
        if (!a && !(a = find(theme))) continue;
        step.node = static_cast<u32>(i), step.animation = n.play;
        u32 before = 0;
        if (n.playStagger > 0.0f && n.parent >= 0 && doc.nodes[static_cast<size_t>(n.parent)].widget != WidgetKind::List)
            for (size_t o = static_cast<size_t>(n.parent) + 1; o < i; ++o) before += doc.nodes[o].parent == n.parent && !doc.nodes[o].hidden ? 1 : 0;
        step.wait = n.playDelay + n.playStagger * static_cast<f32>(before);
        step.begins = step.wait + a->delay;
        step.ends = a->ends();
        step.seconds = step.ends ? a->length() : a->duration * (a->loop == AnimLoop::PingPong ? 2.0f : 1.0f);
        out.push_back(std::move(step));
    }
    return out;
}

f32 playLength(const std::vector<PlayStep>& steps) {
    f32 length = 0.0f;
    for (const PlayStep& s : steps) length = std::max(length, s.begins + s.seconds);
    return length;
}

size_t readAt(const std::string& line, AtRule& out) { return parseAt(split(line), out); }

bool AtRule::holds(const ScreenShape& shape) const {
    for (const AtTest& t : tests) {
        const f32 values[] = {shape.aspect, shape.width, shape.height, shape.dpi, static_cast<f32>(shape.device)}, v = values[static_cast<size_t>(t.what)];
        const bool same = std::fabs(v - t.value) < (t.what == AtTest::What::Aspect ? 0.005f : 0.5f);
        const bool yes = t.cmp == Cmp::Eq ? same : t.cmp == Cmp::Ne ? !same : t.cmp == Cmp::Lt ? v < t.value : t.cmp == Cmp::Le ? v <= t.value : t.cmp == Cmp::Gt ? v > t.value : v >= t.value;
        if (!yes) return false;
    }
    return true;
}

Node applyAtRules(const Node& base, const ScreenShape& shape, const Theme* theme) {
    Node n = base;
    for (const AtRule& rule : base.ats) {
        if (!rule.holds(shape)) continue;
        bool shadows = false, inner = false;
        for (const std::string& line : rule.lines) {
            const std::string word = split(line)[0];
            if (word == "layout") n.reverse = n.wrap = false; // the whole line replaces the node's own
            if (word == "shadow" && !std::exchange(shadows, true)) n.visual.shadows.clear();
            if (word == "innerShadow" && !std::exchange(inner, true)) n.visual.innerShadows.clear();
            applyProperty(n, line, theme); // checked when it was read
        }
    }
    return n;
}

f32 easeProgress(f32 p, f32 time, f32 delay, Ease ease) {
    p = std::clamp(p, 0.0f, 1.0f);
    const f32 total = time + delay;
    f32 f = p;
    if (total > 0.0f) f = time > 0.0f ? std::clamp((p * total - delay) / time, 0.0f, 1.0f) : (p >= 1.0f ? 1.0f : 0.0f);
    return easeCurve(ease, f);
}

namespace {
constexpr f32 kEaseUnit = 2000.0f; // 14 bits a number: -4.09..4.09 in steps of 1/2000
constexpr f32 kPi = 3.14159265358979f;
f32 easeNumber(Ease ease, int index) {
    const u32 bits = static_cast<u32>(static_cast<u64>(ease) >> (8 + index * 14)) & 0x3FFFu;
    return static_cast<f32>(static_cast<i32>(bits) - (bits >= 0x2000u ? 0x4000 : 0)) / kEaseUnit;
}
f32 bounceOut(f32 t) {
    if (t < 1.0f / 2.75f) return 7.5625f * t * t;
    if (t < 2.0f / 2.75f) return t -= 1.5f / 2.75f, 7.5625f * t * t + 0.75f;
    if (t < 2.5f / 2.75f) return t -= 2.25f / 2.75f, 7.5625f * t * t + 0.9375f;
    return t -= 2.625f / 2.75f, 7.5625f * t * t + 0.984375f;
}
// "name(1,2,3)": its numbers. -1: not that function
int callNumbers(const std::string& s, const char* name, f32* out, int most) {
    const size_t length = std::strlen(name);
    if (s.compare(0, length, name) != 0 || s.size() < length + 2 || s[length] != '(' || s.back() != ')') return -1;
    int count = 0;
    for (size_t at = length + 1; at < s.size() - 1;) {
        const size_t end = std::min(s.find(',', at), s.size() - 1);
        if (count == most || !parseNumber(s.substr(at, end - at), nullptr, out[count])) return -1;
        ++count;
        at = end + 1;
    }
    return count;
}
} // namespace

Ease easeWith(Ease kind, f32 a, f32 b, f32 c, f32 d) {
    u64 out = static_cast<u64>(kind) & 0xFFu;
    const f32 numbers[4] = {a, b, c, d};
    for (int i = 0; i < 4; ++i)
        out |= static_cast<u64>(static_cast<u32>(static_cast<i32>(std::lround(std::clamp(numbers[i], -4.0f, 4.0f) * kEaseUnit))) & 0x3FFFu) << (8 + i * 14);
    return static_cast<Ease>(out);
}

bool parseEase(const std::string& s, Ease& out) {
    for (size_t i = 0; i < std::size(kEaseNames); ++i)
        if (s == kEaseNames[i]) return out = static_cast<Ease>(i), true;
    f32 v[4] = {};
    if (callNumbers(s, "bezier", v, 4) == 4) {
        if (v[0] < 0.0f || v[0] > 1.0f || v[2] < 0.0f || v[2] > 1.0f) return false; // time doesn't run back
        return out = easeWith(Ease::Bezier, v[0], v[1], v[2], v[3]), true;
    }
    if (s == "spring") return out = easeWith(Ease::Spring, 1.5f), true;
    if (callNumbers(s, "spring", v, 1) == 1 && v[0] >= 0.01f && v[0] <= 4.0f) return out = easeWith(Ease::Spring, v[0]), true;
    if (callNumbers(s, "steps", v, 1) == 1 && v[0] >= 1.0f && v[0] <= 400.0f) return out = easeWith(Ease::Steps, std::floor(v[0]) / 100.0f), true;
    return false;
}

std::string easeName(Ease ease) {
    const u64 kind = static_cast<u64>(ease) & 0xFFu;
    if (kind < std::size(kEaseNames)) return kEaseNames[kind];
    char out[64];
    const auto n = [&](int i) { return static_cast<f64>(easeNumber(ease, i)); };
    if (kind == static_cast<u64>(Ease::Bezier)) std::snprintf(out, sizeof(out), "bezier(%g,%g,%g,%g)", n(0), n(1), n(2), n(3));
    else if (kind == static_cast<u64>(Ease::Spring)) std::snprintf(out, sizeof(out), "spring(%g)", n(0));
    else std::snprintf(out, sizeof(out), "steps(%ld)", std::lround(n(0) * 100.0));
    return out;
}

f32 easeCurve(Ease ease, f32 f) {
    if (f <= 0.0f) return 0.0f;
    if (f >= 1.0f) return 1.0f;
    const f32 b = 1.0f - f;
    constexpr f32 kBack = 1.70158f, kBackBoth = kBack * 1.525f;
    switch (static_cast<Ease>(static_cast<u64>(ease) & 0xFFu)) {
    case Ease::EaseIn: return f * f * f;
    case Ease::EaseOut: return 1.0f - b * b * b;
    case Ease::EaseInOut: return f < 0.5f ? 4.0f * f * f * f : 1.0f - 4.0f * b * b * b;
    case Ease::SineIn: return 1.0f - std::cos(f * kPi * 0.5f);
    case Ease::SineOut: return std::sin(f * kPi * 0.5f);
    case Ease::SineInOut: return 0.5f - std::cos(f * kPi) * 0.5f;
    case Ease::QuadIn: return f * f;
    case Ease::QuadOut: return 1.0f - b * b;
    case Ease::QuadInOut: return f < 0.5f ? 2.0f * f * f : 1.0f - 2.0f * b * b;
    case Ease::ExpoIn: return std::pow(2.0f, 10.0f * f - 10.0f);
    case Ease::ExpoOut: return 1.0f - std::pow(2.0f, -10.0f * f);
    case Ease::ExpoInOut: return f < 0.5f ? std::pow(2.0f, 20.0f * f - 10.0f) * 0.5f : 1.0f - std::pow(2.0f, 10.0f - 20.0f * f) * 0.5f;
    case Ease::BackIn: return f * f * ((kBack + 1.0f) * f - kBack);
    case Ease::BackOut: return 1.0f - b * b * ((kBack + 1.0f) * b - kBack);
    case Ease::BackInOut:
        return f < 0.5f ? 4.0f * f * f * ((kBackBoth + 1.0f) * 2.0f * f - kBackBoth) * 0.5f : 1.0f - 4.0f * b * b * ((kBackBoth + 1.0f) * 2.0f * b - kBackBoth) * 0.5f;
    case Ease::ElasticOut: return std::pow(2.0f, -10.0f * f) * std::sin((f * 10.0f - 0.75f) * kPi * 2.0f / 3.0f) + 1.0f;
    case Ease::BounceIn: return 1.0f - bounceOut(b);
    case Ease::BounceOut: return bounceOut(f);
    case Ease::Hold: return 0.0f;
    case Ease::Spring: { // swings around the end and dies out by it
        const f32 swing = easeNumber(ease, 0) * 2.0f * kPi, damping = 6.9f;
        return 1.0f - std::exp(-damping * f) * (std::cos(swing * f) + damping / swing * std::sin(swing * f));
    }
    case Ease::Steps: {
        const f32 count = std::max(1.0f, std::round(easeNumber(ease, 0) * 100.0f));
        return std::floor(f * count) / count;
    }
    case Ease::Bezier: { // the curve's parameter at time f, then its value
        const f32 x1 = easeNumber(ease, 0), y1 = easeNumber(ease, 1), x2 = easeNumber(ease, 2), y2 = easeNumber(ease, 3);
        const auto at = [](f32 p1, f32 p2, f32 s) { return ((1.0f + 3.0f * p1 - 3.0f * p2) * s + (3.0f * p2 - 6.0f * p1)) * s * s + 3.0f * p1 * s; };
        f32 low = 0.0f, high = 1.0f;
        for (int i = 0; i < 18; ++i) {
            const f32 middle = (low + high) * 0.5f;
            (at(x1, x2, middle) < f ? low : high) = middle;
        }
        return at(y1, y2, (low + high) * 0.5f);
    }
    default: return f;
    }
}

void animationPathPoint(const Animation& a, f32 at, f32& x, f32& y, f32& degrees) {
    x = y = degrees = 0.0f;
    const size_t points = a.path.size() / 2;
    if (points < 2) return;
    // Catmull-Rom through the points
    const auto point = [&](i64 i, int axis) { return a.path[static_cast<size_t>(std::clamp<i64>(i, 0, static_cast<i64>(points) - 1)) * 2 + static_cast<size_t>(axis)]; };
    const auto curve = [&](f32 t, int axis) {
        const i64 i = std::min(static_cast<i64>(t), static_cast<i64>(points) - 2);
        const f32 s = t - static_cast<f32>(i), p0 = point(i - 1, axis), p1 = point(i, axis), p2 = point(i + 1, axis), p3 = point(i + 2, axis);
        return 0.5f * (2.0f * p1 + (p2 - p0) * s + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * s * s + (3.0f * p1 - p0 - 3.0f * p2 + p3) * s * s * s);
    };
    // By length, so the speed doesn't depend on how far the points are apart
    constexpr int kPieces = 12;
    const int pieces = static_cast<int>(points - 1) * kPieces;
    const auto piece = [&](int i, f32& dx, f32& dy) {
        const f32 t0 = static_cast<f32>(i) / kPieces, t1 = static_cast<f32>(i + 1) / kPieces;
        dx = curve(t1, 0) - curve(t0, 0), dy = curve(t1, 1) - curve(t0, 1);
        return std::sqrt(dx * dx + dy * dy);
    };
    f32 total = 0.0f, dx = 0.0f, dy = 0.0f;
    for (int i = 0; i < pieces; ++i) total += piece(i, dx, dy);
    f32 left = total * at; // before the start or past the end (easings that overshoot) it goes on straight
    for (int i = 0; i < pieces; ++i) {
        const f32 length = piece(i, dx, dy);
        if (left > length && i + 1 < pieces) {
            left -= length;
            continue;
        }
        const f32 t = static_cast<f32>(i) / kPieces, share = length > 0.0f ? left / length : 0.0f;
        x = curve(t, 0) + dx * share, y = curve(t, 1) + dy * share;
        degrees = std::atan2(dy, dx) * 180.0f / kPi;
        return;
    }
}

bool applyProperty(Node& n, const std::string& line, const Theme* theme, std::string* error) {
    const std::vector<std::string> t = split(line);
    if (t.empty()) return true;
    const std::string& k = t[0];
    const size_t args = t.size() - 1;
    auto num = [&](size_t i, f32& out) { return i < t.size() && parseNumber(t[i], theme, out); };
    auto fail = [&](const char* what) {
        if (error) *error = std::string("bad '") + k + "': " + what + " (got \"" + line + "\")";
        return false;
    };
    Visual& v = n.visual;
    if (theme && args == 1 && t[1].size() > 1 && t[1][0] == '$' && (k == "fill" || k == "shadow" || k == "font" || k == "src")) {
        const std::string kind = k == "fill" ? "paint" : k == "src" ? "image" : k;
        bool found = false;
        for (const Resource& r : theme->resources) {
            if (r.kind != kind || r.name != t[1].substr(1)) continue;
            found = true;
            // A resource of one argument takes no theme: it cannot name itself again
            if (!applyProperty(n, resourceLine(r), r.args.size() == 1 ? nullptr : theme, error)) return false;
        }
        if (found) return true;
    }

    if (k == "pos") return (num(1, n.x) && num(2, n.y)) || fail("pos <x> <y>");
    if (k == "size") {
        if (args != 2) return fail("size <w|hug|fill> <h|hug|fill>");
        return (parseSize(t[1], theme, n.wMode, n.w) && parseSize(t[2], theme, n.hMode, n.h)) || fail("number, hug or fill");
    }
    if (k == "min" || k == "max") {
        if (args != 2) return fail("min|max <w> <h> (- for none)");
        f32* w = k == "min" ? &n.minW : &n.maxW;
        f32* h = k == "min" ? &n.minH : &n.maxH;
        if (t[1] != "-" && !num(1, *w)) return fail("number");
        if (t[2] != "-" && !num(2, *h)) return fail("number");
        return true;
    }
    if (k == "margin") return parseBox(t, theme, n.margin) || fail("1, 2 or 4 numbers");
    if (k == "padding") return parseBox(t, theme, n.padding) || fail("1, 2 or 4 numbers");
    if (k == "absolute") return n.absolute = true;
    if (k == "constraints")
        return (args == 2 && parseConstraint(t[1], n.ch) && parseConstraint(t[2], n.cv)) ||
               fail("constraints <left|right|leftright|center|scale> <top|bottom|topbottom|center|scale>");
    if (k == "rotation") return num(1, n.rotation) || fail("degrees");
    if (k == "opacity") return num(1, v.opacity) || fail("0 to 1");
    if (k == "brightness") return num(1, v.brightness) || fail("-1 to 1");
    if (k == "hidden") return n.hidden = true;
    if (k == "clip") {
        if (args > 1 || (args == 1 && t[1] != "round")) return fail("clip [round]");
        n.clip = true;
        n.clipRound = args == 1;
        return true;
    }
    if (k == "mask") return args == 1 ? (n.mask = t[1] == "none" ? std::string() : t[1], true) : fail("mask <assets path of a picture> | mask none");
    if (k == "blend") return (args == 1 && parseName(t[1], kBlendNames, n.blend)) || fail("blend normal|invert|add|multiply|screen");
    if (k == "turn") return (args == 1 && num(1, v.turn)) || fail("turn <degrees>");
    if (k == "turnField") return args == 1 ? (n.turnField = t[1], true) : fail("turnField <field>");
    if (k == "zoom") {
        if (args < 1 || args > 2 || !num(1, v.zoom[0])) return fail("zoom <times> [<times down>]");
        v.zoom[1] = v.zoom[0];
        return args == 1 || num(2, v.zoom[1]) || fail("number");
    }
    if (k == "shift") return (args == 2 && num(1, v.shift[0]) && num(2, v.shift[1])) || fail("shift <x> <y>");
    if (k == "tilt") return (args == 2 && num(1, v.tilt[0]) && num(2, v.tilt[1])) || fail("tilt <degrees around the x axis> <degrees around the y axis>");
    if (k == "pivot") return (args == 2 && num(1, n.pivot[0]) && num(2, n.pivot[1])) || fail("pivot <x> <y> (0 to 1 over the box)");
    if (k == "backHidden") return args == 0 ? (n.backHidden = true) : fail("backHidden takes no arguments");
    if (k == "blur") return (args == 1 && num(1, v.layerBlur) && v.layerBlur >= 0.0f) || fail("blur <radius>");
    if (k == "backdropBlur") return (args == 1 && num(1, v.backdropBlur) && v.backdropBlur >= 0.0f) || fail("backdropBlur <radius>");
    if (k == "shape")
        return parseShape(t, line, theme, n.shape) ||
               fail("shape box|ellipse|polygon <corners> [rounding]|star <points> [inner] [rounding]|ring <thickness> [start] [sweep]|path <w> <h> <SVG path data>");
    if (k == "strokeCap") {
        static constexpr const char* kCaps[] = {"butt", "round", "square"};
        return (args == 1 && parseName(t[1], kCaps, n.shape.cap)) || fail("strokeCap butt|round|square");
    }
    if (k == "strokeJoin") {
        static constexpr const char* kJoins[] = {"miter", "round", "bevel"};
        return (args == 1 && parseName(t[1], kJoins, n.shape.join)) || fail("strokeJoin miter|round|bevel");
    }
    if (k == "strokeAlign") {
        static constexpr const char* kSides[] = {"inside", "center", "outside"};
        return (args == 1 && parseName(t[1], kSides, v.strokeSide)) || fail("strokeAlign inside|center|outside");
    }
    if (k == "dash") {
        if (args == 1 && t[1] == "none") return v.dash[0] = v.dash[1] = v.dashSpeed = 0.0f, true;
        v.dashSpeed = 0.0f;
        return (args >= 2 && args <= 3 && num(1, v.dash[0]) && num(2, v.dash[1]) && v.dash[0] >= 0.0f && v.dash[1] > 0.0f && (args == 2 || num(3, v.dashSpeed))) ||
               fail("dash <drawn> <left out> [<units a second>] | dash none");
    }
    if (k == "fit") {
        static constexpr const char* kFits[] = {"fill", "contain", "cover"};
        return (args == 1 && parseName(t[1], kFits, n.fit)) || fail("fit fill|contain|cover");
    }
    if (k == "tile") {
        n.tile = true;
        n.tileSize[0] = n.tileSize[1] = 0.0f;
        return args == 0 || (args == 2 && num(1, n.tileSize[0]) && num(2, n.tileSize[1]) && n.tileSize[0] > 0.0f && n.tileSize[1] > 0.0f) || fail("tile [<width> <height>]");
    }
    if (k == "tileSpeed") return (args == 2 && num(1, n.tileSpeed[0]) && num(2, n.tileSpeed[1])) || fail("tileSpeed <x> <y> (units a second)");
    if (k == "safeArea") return args == 0 ? (n.safeArea = true) : fail("safeArea takes no arguments");
    if (k == "bleed") return args == 0 ? (n.bleed = true) : fail("bleed takes no arguments");
    if (k == "sweep") return (args == 1 && num(1, n.sweep)) || fail("sweep <0 to 1>");
    if (k == "sweepFrom") {
        if (args < 1 || args > 2 || !num(1, n.sweepFrom) || (args == 2 && t[2] != "back")) return fail("sweepFrom <degrees from the top> [back]");
        n.sweepBack = args == 2;
        return true;
    }
    if (k == "at") {
        AtRule rule;
        const size_t at = parseAt(t, rule);
        if (!at || at >= t.size()) return fail("at <portrait|landscape|ultrawide|aspect|width|height|dpi <op> <number>|device desktop|phone|tablet|handheld|tv|headset> <property line>");
        const std::string inner = rest(line, at);
        const std::string& word = t[at];
        if (word == "at" || word == "style" || word == "id" || word == "set") return fail("an at line holds a property line, not a style or id, and all its conditions are known ones");
        Node probe;
        probe.kind = n.kind;
        std::string innerError;
        if (!applyProperty(probe, inner, theme, &innerError)) return fail(innerError.c_str());
        for (AtRule& other : n.ats)
            if (other.tests == rule.tests) return other.lines.push_back(inner), true;
        rule.lines.push_back(inner);
        n.ats.push_back(std::move(rule));
        return true;
    }
    if (k == "layout" && args >= 1 && t[1] == "grid") {
        n.layout = LayoutKind::Grid;
        if (args == 2 && (t[2] == "row" || t[2] == "column")) n.gridColumnFlow = t[2] == "column";
        else if (args != 1) return fail("layout grid [row|column]");
        return true;
    }
    if (k == "rows" || k == "columns") {
        std::vector<Track>& out = k == "rows" ? n.rows : n.columns;
        out.clear();
        for (size_t i = 1; i < t.size(); ++i) {
            Track tr;
            std::string word = t[i];
            if (word == "auto") tr.kind = TrackKind::Auto;
            else {
                if (word.size() > 2 && word.compare(word.size() - 2, 2, "fr") == 0) tr.kind = TrackKind::Flex, word.resize(word.size() - 2);
                else if (word.size() > 1 && word.back() == '%') tr.kind = TrackKind::Percent, word.pop_back();
                else tr.kind = TrackKind::Fixed;
                if (!parseNumber(word, theme, tr.value) || tr.value < 0.0f) return fail("tracks: <number> | <n>fr | <n>% | auto");
            }
            out.push_back(tr);
        }
        return !out.empty() || fail("at least one track");
    }
    if (k == "cell") {
        f32 cell[4] = {0, 0, 1, 1};
        if (args != 2 && args != 4) return fail("cell <row> <column> [<rowSpan> <columnSpan>]");
        for (size_t i = 0; i < args; ++i)
            if (!num(i + 1, cell[i]) || cell[i] < 1.0f) return fail("numbers from 1");
        for (f32& c : cell) c = std::min(c, 65535.0f);
        n.cellRow = static_cast<u16>(cell[0]);
        n.cellColumn = static_cast<u16>(cell[1]);
        n.rowSpan = static_cast<u16>(cell[2]);
        n.columnSpan = static_cast<u16>(cell[3]);
        return true;
    }
    if (k == "justifyItems") return (args == 1 && parseAlign(t[1], n.justifyItems)) || fail("start|center|end|stretch");
    if (k == "justifySelf") return (args == 1 && parseAlign(t[1], n.justifySelf)) || fail("auto|start|center|end|stretch");
    if (k == "id") return args == 1 ? (n.id = t[1], true) : fail("id <penpot shape id>");
    if (k == "aspectRatio") {
        f32 w = 0, h = 1;
        if (args < 1 || args > 2 || !num(1, w) || (args == 2 && !num(2, h)) || w <= 0.0f || h <= 0.0f || n.kind == NodeKind::Text) return fail("aspectRatio <width> [<height>], of a frame or picture");
        n.ratio = w / h;
        return true;
    }
    if (k == "layout" && args >= 1 && t[1] == "map") {
        static constexpr const char* kUse = "layout map <x> <y> <units> [turn <degrees>] [yUp] (fields or numbers)";
        if (args < 4) return fail(kUse);
        n.map[3].clear(), n.mapUp = false;
        for (size_t i = 0; i < 3; ++i) n.map[i] = t[i + 2];
        for (size_t i = 5; i < t.size(); ++i) {
            if (t[i] == "yUp") n.mapUp = true;
            else if (t[i] == "turn" && i + 1 < t.size()) n.map[3] = t[++i];
            else return fail(kUse);
        }
        n.layout = LayoutKind::Map;
        return true;
    }
    if (k == "mapAt") {
        n.mapEdge = Node::MapEdge::None;
        if (args < 2 || args > 3 || (args == 3 && t[3] != "edge" && t[3] != "edgeCircle")) return fail("mapAt <x> <y> [edge|edgeCircle] (fields or numbers)");
        n.mapX = t[1], n.mapY = t[2];
        if (args == 3) n.mapEdge = t[3] == "edge" ? Node::MapEdge::Box : Node::MapEdge::Circle;
        return true;
    }
    if (k == "mapSize") return (args == 2 && num(1, n.mapSize[0]) && num(2, n.mapSize[1]) && n.mapSize[0] >= 0.0f && n.mapSize[1] >= 0.0f) || fail("mapSize <width> <height> in the world");
    if (k == "focusGroup") return args == 0 ? (n.focusGroup = true) : fail("focusGroup takes no arguments");
    if (k == "resizes") {
        n.sizeMin = 20.0f, n.sizeMax = 1e9f;
        if ((args != 1 && args != 3 && args != 4) || (args >= 3 && (!num(2, n.sizeMin) || !num(3, n.sizeMax) || n.sizeMin < 0.0f || n.sizeMax < n.sizeMin)))
            return fail("resizes <sameWidth group> [<min> <max> [<field>]]");
        n.widget = WidgetKind::Sizer;
        n.sizes = t[1];
        n.field = args == 4 ? t[4] : std::string();
        return true;
    }
    if (k == "foldBy") {
        if (args < 1 || args > 2 || (args == 2 && t[2] != "closed")) return fail("foldBy <depth field> [closed]");
        n.view.foldField = t[1];
        n.view.foldClosed = args == 2;
        return true;
    }
    if (k == "folds") { // a node without a widget becomes a button for it
        if (args != 0) return fail("folds takes no arguments");
        if (n.widget == WidgetKind::None) n.widget = WidgetKind::Button;
        return n.folds = true;
    }
    if (k == "layout" && args >= 1 && t[1] == "radial") {
        n.radialStart = 0.0f, n.radialSweep = 360.0f;
        if ((args != 2 && args != 4) || !num(2, n.radialRadius) || (args == 4 && (!num(3, n.radialStart) || !num(4, n.radialSweep))))
            return fail("layout radial <radius> [<start degrees> <sweep degrees>]");
        n.layout = LayoutKind::Radial;
        return true;
    }
    if (k == "radialPick") return args == 0 ? (n.radialPick = true) : fail("radialPick takes no arguments");
    if (k == "sameWidth") return args == 1 ? (n.widthGroup = t[1], true) : fail("sameWidth <group>");
    if (k == "indent") {
        if (args != 2 || !num(2, n.indentUnits)) return fail("indent <field> <units>");
        n.indentField = t[1];
        return true;
    }
    if (k == "fillHsv") {
        if (args != 3) return fail("fillHsv <hue> <saturation> <value> (fields or numbers)");
        for (size_t i = 0; i < 3; ++i) n.hsv[i] = t[i + 1];
        return true;
    }
    if (k == "layout") {
        if (args < 1 || (t[1] != "row" && t[1] != "column")) return fail("layout row|column [reverse] [wrap] or layout grid [row|column]");
        n.layout = LayoutKind::Flex;
        n.column = t[1] == "column";
        for (size_t i = 2; i < t.size(); ++i) {
            if (t[i] == "reverse") n.reverse = true;
            else if (t[i] == "wrap") n.wrap = true;
            else return fail("reverse or wrap");
        }
        return true;
    }
    if (k == "gap") {
        if (!num(1, n.rowGap)) return fail("gap <row> [column]");
        n.columnGap = n.rowGap;
        return args < 2 || num(2, n.columnGap) || fail("number");
    }
    if (k == "justify") {
        n.justifyStretch = args == 1 && t[1] == "stretch"; // Grid: auto tracks share the remaining space
        return n.justifyStretch || (args == 1 && parseJustify(t[1], n.justify)) ||
               fail("start|center|end|space-between|space-around|space-evenly (grid: also stretch)");
    }
    if (k == "align") return (args == 1 && parseAlign(t[1], n.alignItems)) || fail("start|center|end|stretch");
    if (k == "alignSelf") return (args == 1 && parseAlign(t[1], n.alignSelf)) || fail("auto|start|center|end|stretch");
    if (k == "alignContent") {
        if (args == 1 && parseJustify(t[1], n.alignContentJustify)) return true;
        return (args == 1 && parseAlign(t[1], n.alignContent)) || fail("start|center|end|stretch|space-*");
    }
    if (k == "fill") return parsePaint(t, theme, v.fill) || fail("fill <#color|$token|none> or fill linear|radial a b c d <color> [place] <color> [place] ... or fill conic x y <start> <color> [place] ...");
    if (k == "stroke") return (args == 2 && num(1, v.strokeWidth) && parseColor(t[2], v.strokeColor)) || fail("stroke <width> <color>");
    if (k == "radius") {
        if (args == 1 && num(1, v.radii[0])) {
            v.radii[1] = v.radii[2] = v.radii[3] = v.radii[0];
            return true;
        }
        return (args == 4 && num(1, v.radii[0]) && num(2, v.radii[1]) && num(3, v.radii[2]) && num(4, v.radii[3])) ||
               fail("radius <r> or radius <tl> <tr> <br> <bl>");
    }
    if (k == "glow") {
        Shadow s;
        if (args != 2 || !num(1, s.blur) || !parseColor(t[2], s.color)) return fail("glow <size> <color>");
        s.spread = s.blur * 0.25f;
        v.shadows.push_back(s);
        return true;
    }
    if (k == "shadow" || k == "innerShadow") {
        Shadow s;
        std::vector<Shadow>& list = k == "shadow" ? v.shadows : v.innerShadows;
        if (args == 1 && t[1] == "none") {
            list.clear();
            return true;
        }
        if (args != 5 || !num(1, s.dx) || !num(2, s.dy) || !num(3, s.blur) || !num(4, s.spread) || !parseColor(t[5], s.color))
            return fail("<dx> <dy> <blur> <spread> <color>, or none");
        list.push_back(s);
        return true;
    }
    if (k.rfind("particle", 0) == 0) {
        Particles& p = n.particles;
        const auto range = [&](f32 (&out)[2]) { // one value, or least and most
            if (args < 1 || args > 2 || !num(1, out[0])) return false;
            out[1] = out[0];
            return args < 2 || num(2, out[1]);
        };
        if (k == "particles") {
            if (args < 2 || args > 3 || !num(1, p.rate) || !num(2, p.life[0]) || p.rate < 0.0f || p.life[0] <= 0.0f) return fail("particles <a second> <seconds> [<most seconds>]");
            p.life[1] = p.life[0];
            if (args == 3 && (!num(3, p.life[1]) || p.life[1] < p.life[0])) return fail("particles <a second> <seconds> [<most seconds>]");
            return true;
        }
        if (k == "particleBurst") {
            f32 count = 0.0f;
            if (args != 1 || !num(1, count) || count < 0.0f) return fail("particleBurst <count>");
            p.burst = static_cast<u32>(std::min(count, 500.0f));
            return true;
        }
        if (k == "particleSpeed") return range(p.speed) || fail("particleSpeed <units a second> [<most>]");
        if (k == "particleDirection") {
            if (args < 1 || args > 2 || !num(1, p.direction)) return fail("particleDirection <degrees from up> [<spread>]");
            p.spread = 0.0f;
            return args < 2 || num(2, p.spread) || fail("particleDirection <degrees from up> [<spread>]");
        }
        if (k == "particleGravity") return (args == 2 && num(1, p.gravity[0]) && num(2, p.gravity[1])) || fail("particleGravity <x> <y>");
        if (k == "particleSize") return range(p.size) || fail("particleSize <at birth> [<at death>]");
        if (k == "particleSpin") return range(p.spin) || fail("particleSpin <degrees a second> [<most>]");
        if (k == "particleColor") {
            if (args < 1 || args > 2 || !parseColor(t[1], p.color0)) return fail("particleColor <color> [<at death>]");
            p.color1 = p.color0;
            if (args == 2 && !parseColor(t[2], p.color1)) return fail("particleColor <color> [<at death>]");
            p.colored = true;
            return true;
        }
    }
    if (k == "src") {
        if (args != 1) return fail("src <assets path> | src {field}");
        const std::string& a = t[1];
        if (a.size() > 2 && a.front() == '{' && a.back() == '}') {
            n.imageField = a.substr(1, a.size() - 2);
            n.image.clear();
        } else {
            n.image = a;
            n.imageField.clear();
        }
        return true;
    }
    if (k == "slice") return (args == 4 && num(1, n.slice[0]) && num(2, n.slice[1]) && num(3, n.slice[2]) && num(4, n.slice[3])) || fail("slice <left> <top> <right> <bottom>");
    if (k == "tint") return (args == 1 && parseColor(t[1], v.tint) && (v.hasTint = true)) || fail("color");
    // Text
    if (k == "key") return args == 1 ? (n.textKey = t[1], true) : fail("key <strings key>");
    if (k == "content") { // "\n" is a line break, as in the strings files
        n.textContent = rest(line, 1);
        for (size_t i = 0; (i = n.textContent.find("\\n", i)) != std::string::npos; ++i) n.textContent.replace(i, 2, "\n");
        return true;
    }
    if (k == "font") return args == 1 ? (n.text.font = t[1], true) : fail("font <file name in assets/fonts>");
    if (k == "fontSize") return num(1, n.text.size) || fail("number");
    if (k == "color") return (args == 1 && parseColor(t[1], v.textColor) && (v.hasTextColor = true)) || fail("color");
    if (k == "letterSpacing") return num(1, n.text.letterSpacing) || fail("number");
    if (k == "lineHeight") return num(1, n.lineHeight) || fail("multiple of the font size");
    if (k == "skew") { // of a text: its letters (n.skew); of anything else: the box with what is in it. Only drawing looks at the kind
        if (args != 1 || !num(1, n.skew) || n.skew <= -60.0f || n.skew >= 60.0f) return fail("skew <degrees, -60..60>");
        v.lean = n.skew;
        return true;
    }
    if (k == "underline") return n.text.underline = true;
    if (k == "strike") return n.text.strike = true;
    if (k == "transform") {
        if (args == 1 && t[1] == "upper") n.text.transform = TextTransform::Upper;
        else if (args == 1 && t[1] == "lower") n.text.transform = TextTransform::Lower;
        else if (args == 1 && t[1] == "none") n.text.transform = TextTransform::None;
        else return fail("upper|lower|none");
        return true;
    }
    if (k == "textAlign") {
        if (args == 1 && t[1] == "left") n.textAlign = TextAlign::Left;
        else if (args == 1 && t[1] == "center") n.textAlign = TextAlign::Center;
        else if (args == 1 && t[1] == "right") n.textAlign = TextAlign::Right;
        else if (args == 1 && t[1] == "justify") n.textAlign = TextAlign::Justify;
        else return fail("left|center|right|justify");
        return true;
    }
    if (k == "verticalAlign") {
        if (args == 1 && t[1] == "top") n.verticalAlign = VerticalAlign::Top;
        else if (args == 1 && t[1] == "center") n.verticalAlign = VerticalAlign::Center;
        else if (args == 1 && t[1] == "bottom") n.verticalAlign = VerticalAlign::Bottom;
        else return fail("top|center|bottom");
        return true;
    }
    if (k == "wrap") {
        if (args == 1 && t[1] == "word") n.wrapMode = WrapMode::Word;
        else if (args == 1 && t[1] == "syllable") n.wrapMode = WrapMode::Syllable;
        else if (args == 1 && t[1] == "none") n.wrapMode = WrapMode::None;
        else return fail("word|syllable|none");
        return true;
    }
    if (k == "overflow") {
        if (args == 1 && (t[1] == "ellipsis" || t[1] == "clip")) return n.ellipsis = t[1] == "ellipsis", true;
        return fail("ellipsis|clip");
    }
    if (k == "outline") {
        if ((args == 1 || args == 2) && num(1, n.outline) && n.outline >= 0.0f) {
            if (args == 2) n.hasOutlineColor = parseColor(t[2], n.outlineColor);
            return args == 1 || n.hasOutlineColor || fail("outline <width> [color]");
        }
        return fail("outline <width> [color]");
    }
    if (k == "squeeze") return args == 0 ? (n.squeeze = true, true) : fail("squeeze (no arguments)");
    if (k == "maxLines") {
        f32 lines = 0;
        if (!num(1, lines) || lines < 0) return fail("number");
        n.maxLines = static_cast<u32>(lines);
        return true;
    }
    // effect <kind> [<amount> [<speed>]] from t[at] on; at moves behind it
    const auto letterEffect = [&](size_t& at, LetterLook& out) {
        const auto name = at < t.size() ? std::find(std::begin(kLetterEffectNames), std::end(kLetterEffectNames), t[at]) : std::end(kLetterEffectNames);
        if (name == std::end(kLetterEffectNames)) return false;
        out = {};
        out.kind = static_cast<LetterEffect>(name - std::begin(kLetterEffectNames));
        static constexpr f32 kUsual[] = {0.0f, 3.0f, 1.5f, 6.0f, 8.0f, 0.12f, 0.06f};
        out.amount = kUsual[static_cast<size_t>(out.kind)];
        ++at;
        if (num(at, out.amount) && ++at && num(at, out.speed)) ++at;
        return true;
    };
    if (k == "effect") {
        size_t at = 1;
        return (letterEffect(at, n.effect) && at == t.size()) || fail("effect none|wave|shake|bounce|swing|pulse|rainbow [<amount> [<speed>]]");
    }
    if (k == "typewriter") {
        const char* usage = "typewriter <letters a second> [pause <seconds>] [fade <seconds>]";
        n.typePause = n.typeFade = 0.0f;
        if (args < 1 || !num(1, n.typeSpeed) || n.typeSpeed < 0.0f) return fail(usage);
        for (size_t i = 2; i < t.size(); i += 2)
            if (!((t[i] == "pause" && num(i + 1, n.typePause)) || (t[i] == "fade" && num(i + 1, n.typeFade)))) return fail(usage);
        return true;
    }
    if (k == "typedAction") return args == 1 ? (n.typedAction = t[1], true) : fail("typedAction <action>");
    if (k == "linkAction") return args == 1 ? (n.linkAction = t[1], true) : fail("linkAction <action>");
    if (k == "autoSize") {
        n.fitMax = 0.0f;
        const bool ok = (args == 1 || args == 2) && num(1, n.fitMin) && n.fitMin > 0.0f && (args == 1 || (num(2, n.fitMax) && n.fitMax >= n.fitMin));
        return ok || fail("autoSize <smallest> [<largest>]");
    }
    if (k == "curve") return (args == 1 && num(1, n.curve) && std::fabs(n.curve) <= 360.0f) || fail("curve <degrees, -360 to 360>");
    if (k == "writing") return args == 1 && (t[1] == "vertical" || t[1] == "horizontal") ? (n.vertical = t[1] == "vertical", true) : fail("writing horizontal|vertical");
    if (k == "direction") {
        if (args != 1 || (t[1] != "auto" && t[1] != "ltr" && t[1] != "rtl")) return fail("direction auto|ltr|rtl");
        n.direction = t[1] == "ltr" ? TextDirection::LeftToRight : t[1] == "rtl" ? TextDirection::RightToLeft : TextDirection::Auto;
        return true;
    }
    if (k == "textFill" && theme && args == 1 && t[1].size() > 1 && t[1][0] == '$')
        for (const Resource& r : theme->resources)
            if (r.kind == "paint" && r.name == t[1].substr(1)) {
                Node probe;
                if (!applyProperty(probe, resourceLine(r), r.args.size() == 1 ? nullptr : theme, error)) return false;
                n.textFill = probe.visual.fill;
                return true;
            }
    if (k == "textFill") return parsePaint(t, theme, n.textFill) || fail("textFill linear <x0> <y0> <x1> <y1> <color> [place] <color> [place] ... | radial ... | conic ... | none");
    if (k == "span") {
        f32 tag = 0;
        if (!num(1, tag) || tag < 1) return fail("span <tag number> <property> <value> ...");
        SpanStyle s;
        s.tag = static_cast<u32>(tag);
        for (size_t i = 2; i < t.size(); ++i) {
            const std::string& p = t[i];
            if (p == "underline") s.underline = 1;
            else if (p == "strike") s.strike = 1;
            else if (p == "font" && i + 1 < t.size()) s.font = t[++i];
            else if ((p == "size" || p == "fontSize") && num(i + 1, s.size)) ++i;
            else if (p == "color" && i + 1 < t.size() && parseColor(t[i + 1], s.color)) s.hasColor = true, ++i;
            else if (p == "letterSpacing" && num(i + 1, s.letterSpacing)) ++i;
            else if (p == "background" && i + 1 < t.size() && parseColor(t[i + 1], s.background)) s.hasBackground = true, ++i;
            else if (size_t at = i + 1; p == "effect" && letterEffect(at, s.effect)) s.hasEffect = true, i = at - 1;
            else return fail("span properties: font, size, color, letterSpacing, underline, strike, background, effect");
        }
        n.spans.push_back(s);
        return true;
    }
    // Bindings
    if (k == "visible") {
        if (args >= 1 && t[1][0] == '{') {
            const char* usage = "visible <field> | visible {field} <op> <value>";
            WhenRule rule;
            if (parseCondition(t, 1, rule, &usage) != t.size()) return fail(usage);
            n.visibleWhen = std::move(rule);
            n.visibleField.clear();
            return n.hasVisibleWhen = true;
        }
        if (args != 1) return fail("visible <field> | visible {field} <op> <value>");
        n.visibleField = t[1];
        n.hasVisibleWhen = false;
        return true;
    }
    if (k == "disabled") return args == 1 ? (n.disabledField = t[1], true) : fail("disabled <field>");
    auto rangedField = [&](std::string& field, FieldRange& range, const char* usage) {
        if (args == 1) {
            field = t[1];
            range = {};
            return true;
        }
        if (args == 4 && t[2] == "range" && num(3, range.min) && num(4, range.max) && range.min != range.max) {
            field = t[1];
            range.set = true;
            return true;
        }
        return fail(usage);
    };
    if (k == "widthRatio") return rangedField(n.widthRatioField, n.widthRatioRange, "widthRatio <field> [range <min> <max>]");
    if (k == "sweepField") return rangedField(n.sweepField, n.sweepRange, "sweepField <field> [range <min> <max>]");
    if (k == "colorField") return args == 1 ? (n.colorField = t[1], true) : fail("colorField <field>");
    if (k == "scaleField") return args == 1 ? (n.scaleField = t[1], true) : fail("scaleField <field>");
    if (k == "offsetField") return args == 2 ? (n.offsetXField = t[1], n.offsetYField = t[2], true) : fail("offsetField <x field> <y field>");
    if (k == "opacityField") return rangedField(n.opacityField, n.opacityRange, "opacityField <field> [range <min> <max>]");
    if (k == "fontSizeField") return args == 1 ? (n.fontSizeField = t[1], true) : fail("fontSizeField <field>");
    if (k == "outlineField") return args == 1 ? (n.outlineField = t[1], true) : fail("outlineField <field>");
    if (k == "outlineColorField") return args == 1 ? (n.outlineColorField = t[1], true) : fail("outlineColorField <field>");
    if (k == "squeezeField") return args == 1 ? (n.squeezeField = t[1], true) : fail("squeezeField <field>");
    if (k == "skewField") return args == 1 ? (n.skewField = t[1], true) : fail("skewField <field>");
    if (k == "brightnessField") return args == 1 ? (n.brightnessField = t[1], true) : fail("brightnessField <field>");
    if (k == "gradientField") return args == 1 ? (n.gradientField = t[1], true) : fail("gradientField <field>");
    if (k == "flip") {
        bool ok = args >= 1;
        for (size_t i = 1; i < t.size(); ++i) {
            if (t[i] == "horizontal") n.flipX = true;
            else if (t[i] == "vertical") n.flipY = true;
            else ok = false;
        }
        return ok || fail("flip horizontal|vertical");
    }
    if (k == "setLocal") { // a node without a widget becomes a button for it
        if (args != 2) return fail("setLocal <name> <value>|toggle|+=<n>|-=<n>");
        LocalSet set;
        set.name = t[1];
        const std::string& word = t[2];
        f32 number = 0;
        if (word == "toggle") set.op = LocalSet::Op::Toggle;
        else if (word.size() > 2 && (word[0] == '+' || word[0] == '-') && word[1] == '=' && parseNumber(word.substr(2), theme, number)) {
            set.op = LocalSet::Op::Add;
            set.number = word[0] == '-' ? -number : number;
        } else readLocal(word, set.kind, set.number, set.text);
        if (n.widget == WidgetKind::None) n.widget = WidgetKind::Button;
        n.localSets.push_back(std::move(set));
        return true;
    }
    // Widgets
    if (k == "button") {
        if (args != 1) return fail("button <action>");
        n.widget = WidgetKind::Button;
        n.action = t[1];
        return true;
    }
    if (k == "toggle") {
        if (args < 1 || args > 2) return fail("toggle <field> [action]");
        n.widget = WidgetKind::Toggle;
        n.field = t[1];
        if (args == 2) n.action = t[2];
        return true;
    }
    if (k == "slider") {
        if ((args != 4 && args != 5) || !num(2, n.sliderMin) || !num(3, n.sliderMax) || !num(4, n.sliderStep))
            return fail("slider <field> <min> <max> <step> [action]");
        n.widget = WidgetKind::Slider;
        n.field = t[1];
        if (args == 5) n.action = t[5];
        return true;
    }
    if (k == "select") {
        if (args < 2 || args > 3) return fail("select <field> <key1,key2,...> [action]");
        n.widget = WidgetKind::Select;
        n.field = t[1];
        n.options.clear();
        size_t a = 0;
        while (a <= t[2].size()) {
            size_t b = t[2].find(',', a);
            if (b == std::string::npos) b = t[2].size();
            if (b > a) n.options.push_back(t[2].substr(a, b - a));
            a = b + 1;
        }
        if (args == 3) n.action = t[3];
        return true;
    }
    if (k == "radio") {
        if (args < 2 || args > 3) return fail("radio <field> <value|row> [action]");
        n.widget = WidgetKind::Radio;
        n.pick = {};
        n.pick.field = n.field = t[1];
        n.pick.cmp = Cmp::Eq;
        n.pickRow = t[2] == "row";
        readLocal(t[2], n.pick.kind, n.pick.number, n.pick.text);
        if (args == 3) n.action = t[3];
        return true;
    }
    if (k == "step") {
        const char* usage = "step <field> <amount> [<min> <max>] [wrap]";
        const bool wraps = args >= 1 && t.back() == "wrap";
        const size_t numbers = args - (wraps ? 1 : 0);
        n.stepMin = -1e9f, n.stepMax = 1e9f;
        if ((numbers != 2 && numbers != 4) || !num(2, n.stepBy) || (numbers == 4 && (!num(3, n.stepMin) || !num(4, n.stepMax) || n.stepMin > n.stepMax))) return fail(usage);
        if (wraps && numbers != 4) return fail("wrap needs a minimum and a maximum");
        n.widget = WidgetKind::Step;
        n.field = t[1];
        n.stepWraps = wraps;
        return true;
    }
    if (k == "pad") {
        if (args < 2 || args > 3) return fail("pad <field x> <field y> [action]");
        n.widget = WidgetKind::Pad;
        n.field = t[1], n.fieldY = t[2];
        if (args == 3) n.action = t[3];
        return true;
    }
    if (k == "padRange") {
        for (size_t i = 0; i < 4; ++i)
            if (args != 4 || !num(i + 1, n.padRange[i])) return fail("padRange <left> <right> <top> <bottom>");
        return true;
    }
    if (k == "typeKey") {
        if (args < 1 || args > 2) return fail("typeKey <text|space|backspace|enter|left|right|shift|close> [with shift]");
        n.widget = WidgetKind::Key;
        n.keyText = t[1];
        n.keyShifted = args == 2 ? t[2] : std::string();
        return true;
    }
    if (k == "opens") {
        static const char* sides[] = {"below", "above", "left", "right", "pointer", "center"};
        if (args < 1) return fail("opens <frame> [below|above|left|right|pointer|center] [alt]");
        n.opens = t[1];
        n.opensAt = PopupSide::Below;
        n.opensAlt = false;
        for (size_t i = 2; i < t.size(); ++i) {
            size_t side = 0;
            while (side < std::size(sides) && t[i] != sides[side]) ++side;
            if (side < std::size(sides)) n.opensAt = static_cast<PopupSide>(side);
            else if (t[i] == "alt") n.opensAlt = true;
            else return fail("opens <frame> [below|above|left|right|pointer|center] [alt]");
        }
        if (!n.opensAlt && n.widget == WidgetKind::None) n.widget = WidgetKind::Button;
        return true;
    }
    if (k == "closes") {
        if (args > 1 || (args == 1 && t[1] != "all")) return fail("closes [all]");
        n.closes = true;
        n.closesAll = args == 1;
        if (n.widget == WidgetKind::None) n.widget = WidgetKind::Button;
        return true;
    }
    if (k == "popup") return args == 0 ? (n.popup = true) : fail("popup takes no arguments");
    if (k == "modal") {
        if (args > 1 || (args == 1 && !parseColor(t[1], n.shade))) return fail("modal [color]");
        return n.popup = n.modal = true;
    }
    if (k == "pageField") return args == 1 ? (n.pageField = t[1], true) : fail("pageField <field>");
    if (k == "textInput") { // text node: edits a view model string field. Action on Enter ("submit" if empty)
        if (args < 1 || args > 2) return fail("textInput <field> [action]");
        if (n.kind != NodeKind::Text) return fail("textInput is for text nodes");
        n.widget = WidgetKind::TextInput;
        n.field = t[1];
        if (args == 2) n.action = t[2];
        return true;
    }
    if (k == "placeholder") return args == 1 ? (n.placeholderKey = t[1], true) : fail("placeholder <string key>");
    if (k == "maxLength") {
        f32 length = 0;
        if (args != 1 || !num(1, length) || length < 1) return fail("maxLength <characters>");
        n.maxLength = static_cast<u32>(length);
        return true;
    }
    if (k == "minLength") {
        f32 length = 0;
        if (args != 1 || !num(1, length) || length < 0) return fail("minLength <characters>");
        n.minLength = static_cast<u32>(length);
        return true;
    }
    if (k == "multiline") {
        if (args > 1 || (args == 1 && t[1] != "submit")) return fail("multiline [submit]");
        n.multiline = true;
        n.enterSubmits = args == 1;
        return true;
    }
    if (k == "inputType") {
        static const char* names[] = {"text", "integer", "number", "password"};
        for (int i = 0; i < 4; ++i)
            if (args == 1 && t[1] == names[i]) return n.inputType = static_cast<InputType>(i), true;
        return fail("inputType text|integer|number|password");
    }
    if (k == "inputRange") return (args == 2 && num(1, n.inputMin) && num(2, n.inputMax) && n.inputMin <= n.inputMax) || fail("inputRange <min> <max>");
    if (k == "inputAction") return args == 1 ? (n.inputAction = t[1], true) : fail("inputAction <action>");
    if (k == "gesture") {
        const char* usage = "gesture <double|long|alt|swipeLeft|swipeRight|swipeUp|swipeDown|pinch> <action>";
        if (args != 2) return fail(usage);
        for (size_t i = 0; i < std::size(kGestureNames); ++i) {
            if (t[1] != kGestureNames[i]) continue;
            const Gesture gesture = static_cast<Gesture>(i);
            for (auto& [kind, action] : n.gestures)
                if (kind == gesture) return action = t[2], true;
            n.gestures.emplace_back(gesture, t[2]);
            return true;
        }
        return fail(usage);
    }
    if (k == "sound") return readSound(t, n.sounds) || fail("sound press|focus|change|open|close|refuse <event|none>");
    if (k == "repeat") {
        if ((args != 0 && args != 2) || (args == 2 && (!num(1, n.repeatDelay) || !num(2, n.repeatEvery) || n.repeatDelay < 0 || n.repeatEvery < 0.01f)))
            return fail("repeat [<delay seconds> <interval seconds>]");
        return n.repeat = true;
    }
    if (k == "scrollSmooth") {
        n.scrollSmooth = 0.2f;
        return args == 0 || (args == 1 && num(1, n.scrollSmooth) && n.scrollSmooth >= 0) || fail("scrollSmooth [seconds]");
    }
    if (k == "scrollBounce") return args == 0 ? (n.scrollBounce = true) : fail("scrollBounce takes no arguments");
    if (k == "scrollSnap") {
        if (args == 1 && t[1] == "none") return n.scrollSnap = ScrollSnap::None, true;
        if (args == 1 && t[1] == "items") return n.scrollSnap = ScrollSnap::Items, true;
        if (args == 1 && t[1] == "pages") return n.scrollSnap = ScrollSnap::Pages, true;
        if (args != 1 || !num(1, n.snapSize) || n.snapSize < 1.0f) return fail("scrollSnap items|pages|<size>|none");
        n.scrollSnap = ScrollSnap::Size;
        return true;
    }
    if (k == "refresh") return args == 1 ? (n.refreshAction = t[1], n.scrollBounce = true) : fail("refresh <action>");
    if (k == "scroll") {
        if (n.widget == WidgetKind::List) return fail("scroll and list on one frame: put the list in a child frame of the scroll area");
        n.widget = WidgetKind::Scroll;
        n.clip = true;
        n.scrollHorizontal = args == 1 && t[1] == "horizontal";
        return true;
    }
    if (k == "list") {
        if (args != 1) return fail("list <field>");
        if (n.widget == WidgetKind::Scroll) return fail("scroll and list on one frame: put the list in a child frame of the scroll area");
        n.widget = WidgetKind::List;
        n.field = t[1];
        return true;
    }
    if (k == "label" || k == "hint" || k == "value") {
        if (args < 1) return fail((k + " <strings key or text>").c_str());
        (k == "label" ? n.label : k == "hint" ? n.hint : n.value) = rest(line, 1);
        return true;
    }
    if (k == "role") {
        for (size_t i = 0; args == 1 && i < std::size(kAccessRoleNames); ++i)
            if (t[1] == kAccessRoleNames[i]) return n.role = static_cast<AccessRole>(i), true;
        return fail("role group|text|heading|image|button|toggle|slider|choice|radio|textInput|list|scrollArea|stepper|pad|key|link|dialog|progress");
    }
    if (k == "unread") return args == 0 ? (n.unread = true) : fail("unread takes no arguments");
    if (k == "live") {
        if (args > 1 || (args == 1 && t[1] != "now")) return fail("live [now]");
        n.live = true, n.liveNow = args == 1;
        return true;
    }
    if (k == "mirror") {
        if (args != 1 || (t[1] != "off" && t[1] != "picture")) return fail("mirror off|picture");
        n.mirror = t[1] == "off" ? Node::MirrorMode::Off : Node::MirrorMode::Picture;
        return true;
    }
    if (k == "textScale") return args == 1 && t[1] == "off" ? (n.ownTextSize = true) : fail("textScale off");
    if (k == "keepMotion") return args == 0 ? (n.keepMotion = true) : fail("keepMotion takes no arguments");
    if (k == "sort") {
        if (args < 1) return fail("sort <row field> [descending] [<row field> [descending] ...]");
        n.view.sort.clear();
        for (size_t i = 1; i < t.size(); ++i) {
            if (t[i] == "ascending" || t[i] == "descending") {
                if (n.view.sort.empty()) return fail("sort <row field> [descending] [<row field> [descending] ...]");
                n.view.sort.back().descending = t[i] == "descending";
            } else n.view.sort.push_back({t[i], false});
        }
        return true;
    }
    if (k == "sortBy") {
        if (args < 1 || args > 2) return fail("sortBy <field with the name of a row field> [<field: descending>]");
        n.view.sortField = t[1];
        n.view.sortDownField = args == 2 ? t[2] : std::string();
        return true;
    }
    if (k == "filter") {
        const char* usage = "filter {row field} [<op> <value>] [and {row field} ...]";
        n.view.filters.clear();
        for (size_t i = 1; i < t.size();) {
            WhenRule w;
            const size_t next = parseCondition(t, i, w, &usage);
            if (!next || (next < t.size() && (t[next] != "and" || next + 1 == t.size()))) return fail(usage);
            n.view.filters.push_back(std::move(w));
            i = next + 1;
        }
        return !n.view.filters.empty() || fail(usage);
    }
    if (k == "filterBy") return args == 2 ? (n.view.sameRow = t[1], n.view.sameField = t[2], true) : fail("filterBy <row field> <field>");
    if (k == "search") {
        if (args < 2) return fail("search <field> <row field> [<row field> ...]");
        n.view.searchField = t[1];
        n.view.searchIn.assign(t.begin() + 2, t.end());
        return true;
    }
    if (k == "group") return args == 1 ? (n.view.group = t[1], true) : fail("group <row field>");
    if (k == "rowKey") return args == 1 ? (n.view.rowKey = t[1], true) : fail("rowKey <row field>");
    if (k == "rowFor") {
        const char* usage = "rowFor {row field} [<op> <value>] | header | empty";
        if (args == 1 && (t[1] == "header" || t[1] == "empty")) {
            n.rowFor = t[1] == "header" ? RowFor::Header : RowFor::Empty;
            return true;
        }
        WhenRule w;
        if (parseCondition(t, 1, w, &usage) != t.size()) return fail(usage);
        n.rowWhen = std::move(w);
        n.rowFor = RowFor::When;
        return true;
    }
    if (k == "leave") {
        f32 time = 0, x = 0, y = 0;
        if ((args != 1 && args != 3) || !num(1, time) || time < 0 || (args == 3 && (!num(2, x) || !num(3, y)))) return fail("leave <seconds> [<x> <y>]");
        n.leaveTime = time, n.leaveShift[0] = x, n.leaveShift[1] = y;
        return true;
    }
    if (k == "virtual") return args == 0 ? (n.virtualRows = true) : fail("virtual takes no arguments");
    if (k == "tooltip") {
        if (args < 1) return fail("tooltip <frame name> [strings key or text] | tooltip none");
        n.tooltip = t[1] == "none" ? std::string() : t[1];
        n.tooltipKey = rest(line, 2);
        return true;
    }
    if (k == "drag") {
        if (args < 1 || args > 2) return fail("drag <group> [field]");
        n.dragGroup = t[1];
        n.dragField = args == 2 ? t[2] : std::string();
        return true;
    }
    if (k == "drop") {
        if (args != 2) return fail("drop <group> <action>");
        n.dropGroup = t[1];
        n.dropAction = t[2];
        return true;
    }
    if (k == "slot") {
        if (args > 1) return fail("slot [name]");
        n.slot = true;
        n.slotName = args == 1 ? t[1] : std::string();
        return true;
    }
    if (k == "into") return args == 1 ? (n.into = t[1], true) : fail("into <slot of the component>");
    if (k == "thumb") {
        if (args > 1) return fail("thumb [slider or scroll node name]");
        n.thumb = true;
        n.thumbOf = args == 1 ? t[1] : std::string();
        return true;
    }
    if (k == "focusUp" || k == "focusDown" || k == "focusLeft" || k == "focusRight") {
        if (args != 1) return fail("<node name>");
        const int dir = k == "focusUp" ? 0 : k == "focusDown" ? 1 : k == "focusLeft" ? 2 : 3;
        n.focusNext[dir] = t[1];
        return true;
    }
    if (k == "playDelay") {
        return (args >= 1 && args <= 2 && num(1, n.playDelay) && n.playDelay >= 0 && (args == 1 || (num(2, n.playStagger) && n.playStagger >= 0))) ||
               fail("playDelay <seconds> [<more seconds per row>]");
    }
    if (k == "moveTransition") {
        return (args >= 1 && args <= 2 && num(1, n.moveTime) && n.moveTime >= 0 && (args == 1 || parseEase(t[2], n.moveEase))) || fail("moveTransition <seconds> [easing]");
    }
    if (k == "countUp") return (args == 1 && num(1, n.countTime) && n.countTime >= 0) || fail("countUp <seconds>");
    if (k == "play") {
        if (args != 1) return fail("play <animation name> | play none");
        n.play = t[1] == "none" ? std::string() : t[1];
        n.hasPlay = true;
        return true;
    }
    if (k == "when") {
        const char* usage = "when {field} [== != < <= > >=] <value> <property line>";
        WhenRule w;
        const size_t at = parseCondition(t, 1, w, &usage);
        if (!at) return fail(usage);
        if (at >= t.size()) return fail(usage);
        const std::string inner = rest(line, at);
        const std::string word = split(inner)[0];
        if (word == "on" || word == "when" || word == "style" || word == "id" || word == "set" || word == "at") return fail("a when line holds a property line, not a state, style or id");
        Node probe;
        std::string innerError;
        if (!applyProperty(probe, inner, theme, &innerError)) return fail(innerError.c_str());
        if (probe.hasPlay) n.playInStates = true;
        for (size_t i = 0; i < n.whens.size(); ++i) {
            const WhenRule& o = n.whens[i];
            if (o.field == w.field && o.cmp == w.cmp && o.kind == w.kind && o.number == w.number && o.text == w.text) {
                for (StateOverride& so : n.states)
                    if (static_cast<size_t>(so.state) == static_cast<size_t>(State::When0) + i) {
                        so.lines.push_back(inner);
                        if (probe.hasPlay) so.play = probe.play, so.hasPlay = true;
                    }
                return true;
            }
        }
        if (n.whens.size() >= kMaxWhen) return fail("a node holds at most 4 different when conditions");
        StateOverride o;
        o.state = static_cast<State>(static_cast<size_t>(State::When0) + n.whens.size());
        o.lines.push_back(inner);
        if (probe.hasPlay) o.play = probe.play, o.hasPlay = true;
        n.whens.push_back(w);
        n.states.push_back(o);
        return true;
    }
    if (k == "transition") {
        const char* usage = "transition [fill|stroke|radius|shadow|opacity|brightness|color|tint|transform] <seconds> [easing] [delay <seconds>]";
        if (args < 1) return fail(usage);
        TransitionRule r;
        size_t i = 1;
        bool all = true;
        for (u32 p = 0; p < kTransitionProps; ++p)
            if (t[1] == kTransitionPropNames[p]) {
                r.prop = p;
                all = false;
                ++i;
            }
        f32 time = 0, delay = 0;
        Ease ease = Ease::Linear;
        if (!num(i, time) || time < 0) return fail(usage);
        for (++i; i < t.size(); ++i) {
            if (t[i] == "delay") {
                if (!num(i + 1, delay) || delay < 0) return fail(usage);
                ++i;
            } else if (!parseEase(t[i], ease)) return fail(usage);
        }
        if (all) {
            n.transition = time;
            n.transitionDelay = delay;
            n.transitionEase = ease;
        } else {
            r.time = time;
            r.delay = delay;
            r.ease = ease;
            for (TransitionRule& old : n.transitions)
                if (old.prop == r.prop) {
                    old = r;
                    return true;
                }
            n.transitions.push_back(r);
        }
        return true;
    }
    if (k == "style") return fail("a style is named on a node's own line (or in another style), not in a state");
    if (k == "on") {
        StateOverride o;
        if (args < 2 || !parseState(t[1], o.state)) return fail("on <hover|pressed|focus|disabled|checked|invalid|show|hide|dragged|drop> <property> ...");
        const std::string inner = rest(line, 2);
        if (t[2] == "at") return fail("write it the other way round: at <shape> on <state> <property>");
        Node probe; // checks in advance whether this line is valid
        std::string innerError;
        if (!applyProperty(probe, inner, theme, &innerError)) return fail(innerError.c_str());
        if (o.state == State::Hide) n.hasHide = true;
        if (probe.hasPlay) n.playInStates = true;
        for (StateOverride& existing : n.states)
            if (existing.state == o.state) {
                existing.lines.push_back(inner);
                if (probe.hasPlay) existing.play = probe.play, existing.hasPlay = true;
                return true;
            }
        o.lines.push_back(inner);
        if (probe.hasPlay) o.play = probe.play, o.hasPlay = true;
        n.states.push_back(std::move(o));
        return true;
    }
    if (error) {
        *error = "unknown property '" + k + "'";
        const std::string close = closestProperty(k);
        if (!close.empty()) *error += "; did you mean '" + close + "'?";
    }
    return false;
}

namespace {

using ParamArgs = std::vector<std::pair<std::string, std::string>>; // "with" lines of a use
bool loadNested(const std::string& assetPath, Document& out, Host& host, const Theme* theme, u32 depth, const ParamArgs* args = nullptr);

// Parallel to the parser's stack: a "use" whose component has slots (node indices) and where the component's own nodes end.
// Outside Parser so its default member initializers are complete where Parser's own defaults use it (clang rejects them inside).
struct UseSlot {
    std::vector<i32> slots;
    i32 componentEnd = -1;
};

struct Parser {
    Document& doc;
    Host& host;
    const Theme* theme;
    std::string file;
    std::vector<i32> stack;
    u32 includeDepth = 0;
    const ParamArgs* args = nullptr; // what the "use" that loads this file gave (null: opened by itself)
    std::vector<Param> params{};     // declared so far: their @names are replaced in the lines after them
    // The property lines of each open node (parallel to stack): applied when it closes, as its styles go under all of them
    struct Pending {
        std::vector<std::pair<u32, std::string>> lines;
    };
    std::vector<Pending> pending{};
    std::vector<UseSlot> useSlots{};
    std::vector<u32> openedAt{}; // lines, for messages about a whole node
    u32 lineNow = 0;
    StyleBlock block{};
    AnimBlock anim{};
    Machine machine{};
    bool machineOpen = false;
    u32 machineLine = 0;
    std::vector<std::pair<u32, std::vector<std::string>>> machineSteps{}; // its "go" lines: read at the end, when every state is known

    void endMachine() {
        machineOpen = false;
        const auto stateOf = [&](const std::string& name) {
            const auto it = std::find(machine.states.begin(), machine.states.end(), name);
            return it == machine.states.end() ? -1 : static_cast<i32>(it - machine.states.begin());
        };
        for (const auto& [lineNo, t] : machineSteps) {
            const char* usage = "go <from|any> <to> on <action> | when {field} [<op> <value>] | after <seconds>";
            MachineStep step;
            const i32 to = t.size() > 2 ? stateOf(t[2]) : -1;
            step.from = t.size() > 1 ? stateOf(t[1]) : -1;
            f32 seconds = 0;
            bool good = t.size() >= 5 && to >= 0 && (step.from >= 0 || t[1] == "any");
            if (t.size() > 2 && to < 0) usage = "no state of that name (state <name>)";
            if (good && t[3] == "on") good = t.size() == 5, step.action = t[4];
            else if (good && t[3] == "after") good = t.size() == 5 && parseNumber(t[4], theme, seconds) && seconds >= 0.0f, step.after = seconds;
            else if (good && t[3] == "when") good = parseCondition(t, 4, step.when, &usage) == t.size(), step.hasWhen = true;
            else good = false;
            if (!good) {
                error(lineNo, "machine " + machine.name + ": " + usage);
                continue;
            }
            step.to = static_cast<u32>(to);
            machine.steps.push_back(std::move(step));
        }
        if (machine.name.empty() || machine.states.empty()) return error(machineLine, "expected \"machine <name>\" with \"state <name>\" lines");
        for (const Machine& m : doc.machines)
            if (m.name == machine.name) return error(machineLine, "machine '" + machine.name + "' is defined twice");
        doc.machines.push_back(std::move(machine));
    }

    // Pops the innermost node and gives it its properties
    void close() {
        Node& n = doc.nodes[static_cast<size_t>(stack.back())];
        applyLines(n, pending.back().lines);
        if (!n.into.empty() && (stack.size() < 2 || useSlots[useSlots.size() - 2].componentEnd < 0)) error(openedAt.back(), n.name + ": \"into\" is for what is written right inside a \"use\" block");
        const i32 base = stack.back();
        const UseSlot use = std::move(useSlots.back());
        const u32 line = openedAt.back();
        openedAt.pop_back();
        stack.pop_back();
        pending.pop_back();
        useSlots.pop_back();
        if (use.slots.empty()) {
            if (use.componentEnd >= 0)
                for (size_t i = static_cast<size_t>(use.componentEnd); i < doc.nodes.size(); ++i)
                    if (doc.nodes[i].parent == base && !doc.nodes[i].into.empty()) error(line, "the component has no slot '" + doc.nodes[i].into + "'");
            return;
        }
        fillSlots(base, use, line);
    }

    // The nodes written inside a "use" block, each to the slot its "into" line names
    void fillSlots(i32 base, const UseSlot& use, u32 line) {
        std::vector<std::string> names;
        for (i32 slot : use.slots) {
            Node& n = doc.nodes[static_cast<size_t>(slot)];
            names.push_back(n.slotName);
            n.slot = false; // used up: a component that uses this one has its own slots
            n.slotName.clear();
        }
        const size_t first = static_cast<size_t>(use.componentEnd);
        std::vector<Node> written(std::make_move_iterator(doc.nodes.begin() + static_cast<std::ptrdiff_t>(first)), std::make_move_iterator(doc.nodes.end()));
        doc.nodes.resize(first);
        if (written.empty()) return;
        std::vector<std::vector<Node>> per(use.slots.size());
        for (size_t i = 0; i < written.size();) {
            size_t end = i + 1;
            while (end < written.size() && written[end].depth > written[i].depth) ++end;
            const std::string into = std::exchange(written[i].into, {});
            size_t slot = static_cast<size_t>(std::find(names.begin(), names.end(), into) - names.begin());
            if (slot == names.size()) {
                if (!into.empty()) error(line, "the component has no slot '" + into + "' for " + written[i].name);
                else if (names.size() > 1) error(line, written[i].name + " needs an \"into <slot>\" line: every slot of the component has a name");
                slot = 0;
            }
            std::vector<Node>& to = per[slot];
            const i32 shift = static_cast<i32>(to.size()) - static_cast<i32>(i);
            for (size_t k = i; k < end; ++k) {
                if (written[k].parent != base) written[k].parent += shift;
                to.push_back(std::move(written[k]));
            }
            i = end;
        }
        for (size_t k = use.slots.size(); k-- > 0;) { // from the last one: the numbers of those before it stay
            doc.nodes.insert(doc.nodes.end(), std::make_move_iterator(per[k].begin()), std::make_move_iterator(per[k].end()));
            moveIntoSlot(base, use.slots[k], doc.nodes.size() - per[k].size(), first);
        }
    }

    // The nodes from `first` on (appended last, children of base; their parent numbers count from numbered) go under the slot, after what
    // it already holds; then depths and parent numbers are repaired
    void moveIntoSlot(i32 base, i32 slot, size_t first, size_t numbered) {
        if (doc.nodes.size() <= first) return;
        const size_t count = doc.nodes.size() - first;
        size_t at = static_cast<size_t>(slot) + 1; // the end of the slot's subtree
        while (at < first && doc.nodes[at].depth > doc.nodes[static_cast<size_t>(slot)].depth) ++at;
        const u32 slotDepth = doc.nodes[static_cast<size_t>(slot)].depth, baseDepth = doc.nodes[static_cast<size_t>(base)].depth;
        std::vector<Node> moved(std::make_move_iterator(doc.nodes.begin() + static_cast<std::ptrdiff_t>(first)), std::make_move_iterator(doc.nodes.end()));
        doc.nodes.resize(first);
        for (Node& n : moved) {
            n.depth = n.depth + slotDepth - baseDepth;
            n.parent = n.parent == base ? slot : n.parent - static_cast<i32>(numbered) + static_cast<i32>(at);
        }
        for (size_t i = at; i < first; ++i)
            if (doc.nodes[i].parent >= static_cast<i32>(at)) doc.nodes[i].parent += static_cast<i32>(count);
        doc.nodes.insert(doc.nodes.begin() + static_cast<std::ptrdiff_t>(at), std::make_move_iterator(moved.begin()), std::make_move_iterator(moved.end()));
    }

    void applyLines(Node& n, const std::vector<std::pair<u32, std::string>>& lines) {
        std::vector<std::string> texts;
        u32 styleLine = 0;
        for (const auto& [lineNo, text] : lines) {
            texts.push_back(text);
            if (!styleLine && isStyleLine(text)) styleLine = lineNo;
        }
        if (styleLine) {
            std::vector<std::string> errors;
            texts = expandStyles(texts, doc.styles, theme, &errors);
            for (const std::string& e : errors) error(styleLine, e);
        }
        for (size_t i = 0; i < texts.size(); ++i) {
            const std::string& text = texts[i];
            u32 at = styleLine ? styleLine : lines[i].first; // a line that came from a style is reported where the style is named
            if (styleLine)
                for (const auto& [lineNo, own] : lines)
                    if (own == text) at = lineNo;
            std::string message;
            if (!applyProperty(n, text, theme, &message)) error(at, message);
        }
    }

    void push(i32 node, UseSlot use = {}) {
        stack.push_back(node);
        pending.emplace_back();
        useSlots.push_back(std::move(use));
        openedAt.push_back(lineNow);
    }

    void error(u32 line, const std::string& message) {
        doc.errors.push_back(file + "(" + std::to_string(line) + "): " + message);
    }

    i32 open(NodeKind kind, const std::string& name, u32 line) {
        Node n;
        n.kind = kind;
        n.name = name;
        n.parent = stack.empty() ? -1 : stack.back();
        n.depth = static_cast<u32>(stack.size());
        if (kind == NodeKind::Text) {
            n.wMode = n.hMode = SizeMode::Hug;
        }
        if (stack.empty() && !doc.nodes.empty()) error(line, "only one board per file");
        doc.nodes.push_back(n);
        return static_cast<i32>(doc.nodes.size() - 1);
    }

    // Replaces every word "@name" of a declared parameter by its value (the whole word only; spacing stays). An "@name" that no
    // param declares is an error, so a typo does not slip into a property
    std::string substitute(const std::string& line, u32 lineNo) {
        std::string out;
        size_t i = 0;
        while (i < line.size()) {
            if (line[i] == ' ' || line[i] == '\t') {
                out += line[i++];
                continue;
            }
            size_t j = i;
            while (j < line.size() && line[j] != ' ' && line[j] != '\t') ++j;
            const std::string word = line.substr(i, j - i);
            bool plain = word.size() > 1 && word[0] == '@';
            for (size_t c = 1; plain && c < word.size(); ++c) plain = std::isalnum(static_cast<unsigned char>(word[c])) || word[c] == '_';
            const Param* found = nullptr;
            if (plain)
                for (const Param& p : params)
                    if (p.name == word.substr(1)) found = &p;
            if (found) out += found->value;
            else {
                if (plain && word != "@format") error(lineNo, "unknown parameter " + word + " (declare it with \"param " + word.substr(1) + "\" above the board)");
                out += word;
            }
            i = j;
        }
        return out;
    }

    // "param <name> [default]": its value is the use's "with", else the default; a file opened by itself shows a required one by its name
    void declare(const std::vector<std::string>& t, const std::string& line, u32 lineNo) {
        if (!stack.empty() || !doc.nodes.empty() || t.size() < 2) {
            error(lineNo, "expected \"param <name> [default]\" above the board");
            return;
        }
        Param p;
        p.name = t[1];
        p.required = t.size() == 2;
        p.value = t.size() > 2 ? rest(line, 2) : std::string();
        for (const Param& other : doc.params)
            if (other.name == p.name) return error(lineNo, "param '" + p.name + "' is declared twice");
        doc.params.push_back(p);
        std::string value = p.value;
        bool given = false;
        if (args)
            for (const auto& [name, v] : *args)
                if (name == p.name) {
                    value = v;
                    given = true;
                }
        if (p.required && !given) {
            if (args) error(lineNo, "param '" + p.name + "' needs a value: with " + p.name + " <value>");
            value = p.name;
        }
        Param use = p;
        use.value = value;
        params.push_back(use);
    }

    bool parse(const std::string& text) {
        u32 lineNo = 0;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            std::string line = trim(text.substr(pos, end - pos));
            pos = end + 1;
            lineNow = ++lineNo;
            if (lineNo == 1 && line.rfind("# MealKit UI exported from Penpot", 0) == 0) doc.exported = true;
            if (line.empty() || line[0] == '#') continue;
            if (formatLine(line, "assets/" + doc.path, host)) continue;
            if (line.compare(0, 5, "param") == 0 && (line.size() == 5 || line[5] == ' ' || line[5] == '\t')) {
                declare(split(line), line, lineNo);
                continue;
            }
            if (!params.empty()) line = substitute(line, lineNo);
            const std::vector<std::string> t = split(line);
            const std::string& k = t[0];
            if (block.open) {
                if (k == "end") endStyle();
                else block.body.emplace_back(lineNo, line);
            } else if (anim.open) {
                if (k == "end") {
                    anim.open = false;
                    anim.finish(doc.animations, theme, [&](u32 at, const std::string& message) { error(at, message); });
                } else anim.body.emplace_back(lineNo, line);
            } else if (machineOpen) {
                if (k == "end") endMachine();
                else if (k == "go") machineSteps.emplace_back(lineNo, t);
                else if (k == "state" && (t.size() == 2 || t.size() == 3)) {
                    machine.states.push_back(t[1]);
                    machine.enter.push_back(t.size() == 3 ? t[2] : std::string());
                } else error(lineNo, "machine lines: state <name> [<action>], go <from> <to> on|when|after ...");
            } else if (k == "machine" && stack.empty()) {
                machine = {};
                machine.name = t.size() == 2 ? t[1] : std::string();
                machineSteps.clear();
                machineOpen = true;
                machineLine = lineNo;
            } else if (k == "local" && stack.empty()) {
                if (t.size() < 3) {
                    error(lineNo, "local <name> <value>");
                    continue;
                }
                LocalValue value;
                value.name = t[1];
                readLocal(rest(line, 2), value.kind, value.number, value.text);
                bool repeated = false;
                for (const LocalValue& other : doc.locals) repeated |= other.name == value.name;
                if (repeated) error(lineNo, "local '" + value.name + "' is declared twice");
                else doc.locals.push_back(std::move(value));
            } else if (k == "animate" && stack.empty()) {
                anim.begin(t, lineNo);
                if (!doc.nodes.empty()) {
                    error(lineNo, "animations go above the board");
                    anim.keep = false;
                }
            } else if (k == "style" && stack.empty()) {
                block.begin(t, lineNo);
                if (!doc.nodes.empty()) {
                    error(lineNo, "styles go above the board");
                    block.keep = false;
                }
            } else if (k == "board") {
                f32 w = 0, h = 0;
                if (!stack.empty() || t.size() != 4 || !parseNumber(t[2], theme, w) || !parseNumber(t[3], theme, h)) {
                    error(lineNo, "expected \"board <name> <width> <height>\" at the top");
                    continue;
                }
                const i32 i = open(NodeKind::Frame, t[1], lineNo);
                doc.nodes[static_cast<size_t>(i)].w = w;
                doc.nodes[static_cast<size_t>(i)].h = h;
                doc.boardW = w;
                doc.boardH = h;
                push(i);
            } else if (k == "frame" || k == "text" || k == "image") {
                if (stack.empty() || t.size() != 2) {
                    error(lineNo, "expected \"" + k + " <name>\" inside the board");
                    continue;
                }
                push(open(k == "frame" ? NodeKind::Frame : k == "text" ? NodeKind::Text : NodeKind::Image, t[1], lineNo));
            } else if (k == "use") {
                if (stack.empty() || t.size() != 3) {
                    error(lineNo, "expected \"use <name> <component.ui>\" inside the board");
                    continue;
                }
                ParamArgs given; // "with <name> <value>" lines right after the use (blank lines and comments between are fine)
                while (pos < text.size()) {
                    size_t e = text.find('\n', pos);
                    if (e == std::string::npos) e = text.size();
                    const std::string next = trim(text.substr(pos, e - pos));
                    const std::vector<std::string> nt = next.empty() ? std::vector<std::string>{} : split(next);
                    if (!next.empty() && next[0] != '#' && nt[0] != "with") break;
                    pos = e + 1;
                    ++lineNo;
                    if (next.empty() || next[0] == '#') continue;
                    if (nt.size() < 3) {
                        error(lineNo, "expected \"with <param> <value>\"");
                        continue;
                    }
                    given.emplace_back(nt[1], rest(next, 2));
                }
                lastSlot = {};
                const i32 base = include(t[1], t[2], lineNo, &given);
                push(base, lastSlot);
            } else if (k == "end") {
                if (stack.empty()) error(lineNo, "end without a node");
                else close();
            } else if (k == "back" && stack.size() == 1) {
                doc.backAction = t.size() > 1 ? t[1] : "";
            } else if (k == "navigation" && stack.size() == 1) {
                doc.navigation = true;
            } else if (k == "firstFocus" && stack.size() == 1) {
                doc.firstFocus = t.size() > 1 ? t[1] : "";
            } else if (k == "with") {
                error(lineNo, "with goes right after its use line");
            } else if (k == "set") {
                // Overriding descendant properties inside use: set <descendant name> <property> <value...>
                if (stack.empty() || t.size() < 3) {
                    error(lineNo, "expected \"set <child name> <property> <value>\"");
                    continue;
                }
                const size_t from = static_cast<size_t>(stack.back());
                bool found = false;
                for (size_t i = from + 1; i < doc.nodes.size() && doc.nodes[i].depth > doc.nodes[from].depth; ++i)
                    if (doc.nodes[i].name == t[1]) {
                        applyLines(doc.nodes[i], {{lineNo, rest(line, 2)}});
                        found = true;
                        break;
                    }
                if (!found) error(lineNo, "no child named '" + t[1] + "'");
            } else {
                if (stack.empty()) {
                    error(lineNo, "property outside a node");
                    continue;
                }
                pending.back().lines.emplace_back(lineNo, line);
            }
        }
        if (block.open) error(block.line, "style without end");
        if (anim.open) error(anim.line, "animate without end");
        if (machineOpen) error(machineLine, "machine without end");
        if (!stack.empty()) {
            error(lineNo, "missing end (" + std::to_string(stack.size()) + " node(s) open)");
            while (!stack.empty()) close(); // keeps what was read
        }
        return doc.errors.empty();
    }

    void endStyle() {
        block.open = false;
        block.finish(doc.styles, theme, [&](u32 at, const std::string& message) { error(at, message); });
    }

    UseSlot lastSlot{}; // what the last include found

    // Component: puts that file's board here as a frame
    i32 include(const std::string& name, const std::string& path, u32 line, const ParamArgs* given) {
        Document sub;
        if (includeDepth >= 8 || !loadNested(path, sub, host, theme, includeDepth + 1, given)) { // stops at mutually referencing components
            error(line, "cannot use component " + path);
            for (const std::string& e : sub.errors) doc.errors.push_back(e); // why it couldn't be used (not found, syntax error)
            return open(NodeKind::Frame, name, line);
        }
        for (const std::string& e : sub.errors) doc.errors.push_back(e);
        if (given)
            for (const auto& [pname, value] : *given) {
                bool known = false;
                for (const Param& p : sub.params) known |= p.name == pname;
                if (!known) error(line, "component " + path + " has no param '" + pname + "'");
            }
        const i32 base = static_cast<i32>(doc.nodes.size());
        lastSlot.componentEnd = base + static_cast<i32>(sub.nodes.size());
        for (size_t i = 0; i < sub.nodes.size(); ++i) {
            if (!sub.nodes[i].slot) continue;
            for (const i32 other : lastSlot.slots)
                if (sub.nodes[static_cast<size_t>(other - base)].slotName == sub.nodes[i].slotName)
                    error(line, "component " + path + " has more than one slot " + (sub.nodes[i].slotName.empty() ? "without a name" : "'" + sub.nodes[i].slotName + "'"));
            lastSlot.slots.push_back(base + static_cast<i32>(i));
        }
        const u32 depth = static_cast<u32>(stack.size());
        const i32 parent = stack.back();
        for (size_t i = 0; i < sub.nodes.size(); ++i) {
            Node n = sub.nodes[i];
            n.parent = i == 0 ? parent : n.parent + base;
            n.depth += depth;
            if (i == 0) n.name = name;
            doc.nodes.push_back(std::move(n));
        }
        for (const Animation& a : sub.animations) { // the component's own animations, unless this file names the same
            bool named = false;
            for (const Animation& mine : doc.animations) named |= mine.name == a.name;
            if (!named) doc.animations.push_back(a);
        }
        const auto take = [](auto& mine, const auto& theirs) { // a name this file has already is the same one: they share it
            for (const auto& one : theirs)
                if (std::none_of(mine.begin(), mine.end(), [&](const auto& other) { return other.name == one.name; })) mine.push_back(one);
        };
        take(doc.locals, sub.locals);
        take(doc.machines, sub.machines);
        return base;
    }
};

void computeEnds(Document& doc) {
    std::vector<size_t> open;
    for (size_t i = 0; i < doc.nodes.size(); ++i) {
        while (!open.empty() && doc.nodes[open.back()].depth >= doc.nodes[i].depth) {
            doc.nodes[open.back()].end = static_cast<u32>(i);
            open.pop_back();
        }
        open.push_back(i);
    }
    for (size_t i : open) doc.nodes[i].end = static_cast<u32>(doc.nodes.size());
}

bool parseNested(const std::string& text, const std::string& assetPath, Document& out, Host& host, const Theme* theme, u32 depth,
                 const ParamArgs* args = nullptr) {
    out = {};
    out.path = assetPath;
    Parser p{out, host, theme, assetPath, {}, depth, args};
    std::string older; // of an older format, rewritten
    const u32 format = uiFormatOf(text);
    if (format != 0 && format < kUiFormat) older = text, readAsCurrent(older);
    const bool ok = p.parse(older.empty() ? text : older);
    if (out.nodes.empty()) out.errors.push_back(assetPath + ": no board");
    computeEnds(out);
    for (const Node& n : out.nodes) out.hasAt |= !n.ats.empty();
    return ok && !out.nodes.empty();
}

bool loadNested(const std::string& assetPath, Document& out, Host& host, const Theme* theme, u32 depth, const ParamArgs* args) {
    std::string text;
    if (!host.readFile(assetPath, text)) {
        out = {};
        out.path = assetPath;
        out.errors.push_back("assets/" + assetPath + " not found");
        return false;
    }
    return parseNested(text, assetPath, out, host, theme, depth, args);
}

} // namespace

bool parseDocument(const std::string& text, const std::string& assetPath, Document& out, Host& host, const Theme* theme) {
    return parseNested(text, assetPath, out, host, theme, 0);
}

bool loadDocument(const std::string& assetPath, Document& out, Host& host, const Theme* theme) {
    return loadNested(assetPath, out, host, theme, 0);
}

} // namespace mkui
