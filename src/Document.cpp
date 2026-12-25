#include "mkui/Document.h"

#include "mkui/Host.h"

#include "mkcontract/Text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

namespace mkui {
namespace {

constexpr f32 kLargestNumber = 1e9f;
constexpr u32 kFormatVersion = 1; // "@format ui 1" (only version 1 for now, so no migrate)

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
    else if (f.version > kFormatVersion)
        host.log(LogLevel::Warn, path + ": written in ui format " + std::to_string(f.version) + ", this engine reads up to " +
                                     std::to_string(kFormatVersion) + " - unknown keys are ignored (update the engine)");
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
    if (t.size() == 8 && (t[1] == "linear" || t[1] == "radial")) {
        out.kind = t[1] == "linear" ? PaintKind::Linear : PaintKind::Radial;
        for (int i = 0; i < 4; ++i)
            if (!parseNumber(t[2 + static_cast<size_t>(i)], theme, out.p[i])) return false;
        return parseColor(t[6], out.c0) && parseColor(t[7], out.c1);
    }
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

// "at portrait ...", "at aspect >= 2 ...": gives how many words the condition takes with "at" (0: none that is valid)
size_t parseAt(const std::vector<std::string>& t, AtRule& out) {
    if (t.size() < 2) return 0;
    out.aspect = 1.0f;
    if (t[1] == "portrait") return out.cmp = Cmp::Lt, 2;
    if (t[1] == "landscape") return out.cmp = Cmp::Ge, 2;
    if (t[1] == "ultrawide") return out.cmp = Cmp::Ge, out.aspect = 2.3f, 2;
    if (t[1] != "aspect" || t.size() < 4 || !parseCmp(t[2], &out.cmp) || !parseNumber(t[3], nullptr, out.aspect) || out.aspect <= 0.0f) return 0;
    return 4;
}

// Lines of the same property replace each other from one style layer to the next
std::string mergeKey(const std::string& line) {
    const std::vector<std::string> t = split(line);
    if (t.empty()) return {};
    const std::string& k = t[0];
    if (k == "on" && t.size() > 2) return "on " + t[1] + " " + mergeKey(rest(line, 2));
    if ((k == "span" || k == "gesture") && t.size() > 1) return k + " " + t[1];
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
    for (const char* w : {"button", "toggle", "slider", "select", "scroll", "list", "textInput"})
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

bool parseEase(const std::string& s, Ease& out) {
    static const char* names[] = {"linear", "easeIn", "easeOut", "easeInOut"};
    for (int i = 0; i < 4; ++i)
        if (s == names[i]) return out = static_cast<Ease>(i), true;
    return false;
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
                if (args != 1 || !parseEase(t[1], a.ease)) error(lineNo, "easing linear|easeIn|easeOut|easeInOut");
            } else if (k == "loop") {
                if (args == 1 && t[1] == "once") a.loop = AnimLoop::Once;
                else if (args == 1 && t[1] == "loop") a.loop = AnimLoop::Repeat;
                else if (args == 1 && t[1] == "pingpong") a.loop = AnimLoop::PingPong;
                else error(lineNo, "loop once|loop|pingpong");
            } else if (k == "key") {
                AnimKey key;
                AnimProp prop;
                Ease ease = Ease::Linear;
                const bool eased = args == 4 && parseEase(t[4], ease);
                if ((args != 3 && !eased) || !parseNumber(t[1], theme, key.time) || key.time < 0.0f || !parseProp(t[2], prop) ||
                    !(isColorProp(prop) ? parseColor(t[3], key.color) : parseNumber(t[3], theme, key.value))) {
                    error(lineNo, "key <seconds> <property> <value> [linear|easeIn|easeOut|easeInOut]");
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
                error(lineNo, "unknown animation line '" + k + "' (opacity, brightness, radius, fill, color, tint, x, y, scale, rotation, sweep, key, duration, easing, loop)");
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
        if (a.tracks.empty()) return error(line, "animation '" + name + "' animates nothing"), void();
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

// The property line a resource stands for
std::string resourceLine(const Resource& r) {
    std::string line = r.kind == "paint" ? "fill" : r.kind == "image" ? "src" : r.kind;
    for (const std::string& a : r.args) line += " " + a;
    return line;
}

bool loadTheme(Theme& out, Host& host, std::vector<std::string>* errors) {
    out = {};
    const std::string path = std::string("assets/") + kThemeFile;
    std::string text;
    if (!host.readFile(kThemeFile, text)) return false;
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
        if (!ok) report(lineNo, "expected \"color <name> #RRGGBB\", \"number <name> <value>\", \"paint|shadow|font|image <name> ...\", \"map <name> <value> <result>\", \"prompt <input> <picture or text>\" or \"style <name>\"");
    }
    if (block.open) report(block.line, "style without end");
    if (anim.open) report(anim.line, "animate without end");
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
    "absolute", "align", "alignContent", "alignSelf", "at", "bleed", "blend", "brightness", "brightnessField", "button", "cell", "clip", "color", "colorField", "columns",
    "constraints", "content", "disabled", "drag", "drop", "fill", "flip", "focusDown", "focusLeft", "focusRight", "focusUp", "font", "fontSize", "fontSizeField",
    "gap", "gesture", "gradientField", "hidden", "id", "inputAction", "inputRange", "inputType", "justify", "justifyItems", "justifySelf", "key", "layout", "letterSpacing", "lineHeight", "list",
    "margin", "mask", "max", "maxLength", "maxLines", "min", "minLength", "multiline", "offsetField", "on", "opacity", "opacityField", "outline", "outlineColorField", "outlineField",
    "overflow", "padding", "play", "placeholder", "pos", "radius", "refresh", "repeat", "rotation", "rows", "safeArea", "scaleField", "scroll", "scrollBounce", "scrollSmooth", "scrollSnap", "select", "shadow", "size", "skew",
    "skewField", "slice", "slider", "slot", "span", "squeeze", "squeezeField", "src", "strike", "stroke", "style", "sweep", "sweepField", "sweepFrom",
    "textAlign", "textInput", "thumb", "tint", "toggle", "tooltip",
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

namespace {
f32 loopPosition(const Animation& a, f32 t) { // 0..1 before the easing
    const f32 d = std::max(a.duration, 0.0001f);
    f32 p = 0.0f;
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

bool AtRule::holds(f32 v) const {
    switch (cmp) {
    case Cmp::Eq: return std::fabs(v - aspect) < 0.005f;
    case Cmp::Ne: return std::fabs(v - aspect) >= 0.005f;
    case Cmp::Lt: return v < aspect;
    case Cmp::Le: return v <= aspect;
    case Cmp::Gt: return v > aspect;
    default: return v >= aspect;
    }
}

Node applyAtRules(const Node& base, f32 screenAspect, const Theme* theme) {
    Node n = base;
    for (const AtRule& rule : base.ats) {
        if (!rule.holds(screenAspect)) continue;
        bool shadows = false;
        for (const std::string& line : rule.lines) {
            const std::string word = split(line)[0];
            if (word == "layout") n.reverse = n.wrap = false; // the whole line replaces the node's own
            if (word == "shadow" && !std::exchange(shadows, true)) n.visual.shadows.clear();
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
    switch (ease) {
    case Ease::EaseIn: return f * f * f;
    case Ease::EaseOut: return 1.0f - (1.0f - f) * (1.0f - f) * (1.0f - f);
    case Ease::EaseInOut: return f < 0.5f ? 4.0f * f * f * f : 1.0f - std::pow(-2.0f * f + 2.0f, 3.0f) / 2.0f;
    default: return f;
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
    if (k == "blend") return args == 1 && (t[1] == "normal" || t[1] == "invert") ? (n.invert = t[1] == "invert", true) : fail("blend normal|invert");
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
        if (!at || at >= t.size()) return fail("at <portrait|landscape|ultrawide|aspect <op> <number>> <property line>");
        const std::string inner = rest(line, at);
        const std::string& word = t[at];
        if (word == "at" || word == "style" || word == "id" || word == "set") return fail("an at line holds a property line, not a style, id or another at");
        Node probe;
        probe.kind = n.kind;
        std::string innerError;
        if (!applyProperty(probe, inner, theme, &innerError)) return fail(innerError.c_str());
        for (AtRule& other : n.ats)
            if (other.cmp == rule.cmp && other.aspect == rule.aspect) return other.lines.push_back(inner), true;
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
    if (k == "fill") return parsePaint(t, theme, v.fill) || fail("fill <#color|$token|none> or fill linear|radial a b c d <color> <color>");
    if (k == "stroke") return (args == 2 && num(1, v.strokeWidth) && parseColor(t[2], v.strokeColor)) || fail("stroke <width> <color>");
    if (k == "radius") {
        if (args == 1 && num(1, v.radii[0])) {
            v.radii[1] = v.radii[2] = v.radii[3] = v.radii[0];
            return true;
        }
        return (args == 4 && num(1, v.radii[0]) && num(2, v.radii[1]) && num(3, v.radii[2]) && num(4, v.radii[3])) ||
               fail("radius <r> or radius <tl> <tr> <br> <bl>");
    }
    if (k == "shadow") {
        Shadow s;
        if (args == 1 && t[1] == "none") {
            v.shadows.clear();
            return true;
        }
        if (args != 5 || !num(1, s.dx) || !num(2, s.dy) || !num(3, s.blur) || !num(4, s.spread) || !parseColor(t[5], s.color))
            return fail("shadow <dx> <dy> <blur> <spread> <color>");
        v.shadows.push_back(s);
        return true;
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
    if (k == "content") return n.textContent = rest(line, 1), true;
    if (k == "font") return args == 1 ? (n.text.font = t[1], true) : fail("font <file name in assets/fonts>");
    if (k == "fontSize") return num(1, n.text.size) || fail("number");
    if (k == "color") return (args == 1 && parseColor(t[1], v.textColor) && (v.hasTextColor = true)) || fail("color");
    if (k == "letterSpacing") return num(1, n.text.letterSpacing) || fail("number");
    if (k == "lineHeight") return num(1, n.lineHeight) || fail("multiple of the font size");
    if (k == "skew") return (args == 1 && num(1, n.skew) && n.skew > -60.0f && n.skew < 60.0f) || fail("skew <degrees, -60..60>");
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
        else return fail("left|center|right");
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
            else return fail("span properties: font, size, color, letterSpacing, underline, strike");
        }
        n.spans.push_back(s);
        return true;
    }
    // Bindings
    if (k == "visible") return args == 1 ? (n.visibleField = t[1], true) : fail("visible <field>");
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
        if (args != 0) return fail("slot takes no arguments");
        n.slot = true;
        return true;
    }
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
    if (k == "play") {
        if (args != 1) return fail("play <animation name> | play none");
        n.play = t[1] == "none" ? std::string() : t[1];
        n.hasPlay = true;
        return true;
    }
    if (k == "when") {
        const char* usage = "when {field} [== != < <= > >=] <value> <property line>";
        if (args < 2 || t[1].size() < 3 || t[1].front() != '{' || t[1].back() != '}') return fail(usage);
        WhenRule w;
        w.field = t[1].substr(1, t[1].size() - 2);
        size_t at = 2;
        if (args >= 4 && parseCmp(t[2], &w.cmp)) {
            const std::string& c = t[3];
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
                if (w.cmp != Cmp::Eq && w.cmp != Cmp::Ne) return fail("a word compares with == and != only");
            }
            at = 4;
        }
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
        const char* usage = "transition [fill|stroke|radius|shadow|opacity|brightness|color|tint] <seconds> [linear|easeIn|easeOut|easeInOut] [delay <seconds>]";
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
            } else if (t[i] == "linear") ease = Ease::Linear;
            else if (t[i] == "easeIn") ease = Ease::EaseIn;
            else if (t[i] == "easeOut") ease = Ease::EaseOut;
            else if (t[i] == "easeInOut") ease = Ease::EaseInOut;
            else return fail(usage);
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

// Parallel to the parser's stack: a "use" whose component has a slot (node index) and where the component's own nodes end.
// Outside Parser so its default member initializers are complete where Parser's own defaults use it (clang rejects them inside).
struct UseSlot {
    i32 slot = -1, componentEnd = -1;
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
    StyleBlock block{};
    AnimBlock anim{};

    // Pops the innermost node and gives it its properties
    void close() {
        Node& n = doc.nodes[static_cast<size_t>(stack.back())];
        applyLines(n, pending.back().lines);
        const i32 base = stack.back();
        const UseSlot use = useSlots.back();
        stack.pop_back();
        pending.pop_back();
        useSlots.pop_back();
        if (use.slot >= 0) moveIntoSlot(base, use.slot, use.componentEnd);
    }

    // The nodes written inside a "use" block were appended after the component's own; put them under its slot node instead
    // (after what the slot already holds), then repair depths and parent numbers
    void moveIntoSlot(i32 base, i32 slot, i32 componentEnd) {
        doc.nodes[static_cast<size_t>(slot)].slot = false; // used up: a component that uses this one has its own slot
        const size_t first = static_cast<size_t>(componentEnd);
        if (doc.nodes.size() <= first) return;
        const size_t count = doc.nodes.size() - first;
        size_t at = static_cast<size_t>(slot) + 1; // the end of the slot's subtree
        while (at < first && doc.nodes[at].depth > doc.nodes[static_cast<size_t>(slot)].depth) ++at;
        const u32 slotDepth = doc.nodes[static_cast<size_t>(slot)].depth, baseDepth = doc.nodes[static_cast<size_t>(base)].depth;
        std::vector<Node> moved(std::make_move_iterator(doc.nodes.begin() + static_cast<std::ptrdiff_t>(first)), std::make_move_iterator(doc.nodes.end()));
        doc.nodes.resize(first);
        for (Node& n : moved) {
            n.depth = n.depth + slotDepth - baseDepth;
            n.parent = n.parent == base ? slot : n.parent - static_cast<i32>(first) + static_cast<i32>(at);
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
        useSlots.push_back(use);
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
            ++lineNo;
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
        i32 slots = 0;
        for (size_t i = 0; i < sub.nodes.size(); ++i)
            if (sub.nodes[i].slot && ++slots == 1) lastSlot = {base + static_cast<i32>(i), base + static_cast<i32>(sub.nodes.size())};
        if (slots > 1) error(line, "component " + path + " has more than one slot");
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
    const bool ok = p.parse(text);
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
