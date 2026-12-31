#include "mkui/UiTest.h"

#include "mkui/Document.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <sstream>

namespace mkui {
namespace {

constexpr f64 kFrame = 1.0 / 60.0;
constexpr const char* kKeys[] = {"up", "down", "left", "right", "confirm", "back", "tab", "enter", "backspace"};

std::vector<std::string> split(const std::string& s) {
    std::istringstream in(s);
    return {std::istream_iterator<std::string>(in), {}};
}
std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
std::string after(const std::string& line, size_t words) {
    size_t i = 0;
    for (size_t w = 0; w < words; ++w) {
        i = line.find_first_not_of(" \t", i);
        if (i == std::string::npos) return {};
        i = std::min(line.find_first_of(" \t", i), line.size());
    }
    return trim(line.substr(i));
}
bool number(const std::string& s, f64& out) {
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str() && *end == 0 && std::isfinite(out);
}
std::string shortNumber(f64 v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", std::round(v * 100.0) / 100.0);
    return text;
}
bool sameValue(const std::string& a, const std::string& b) {
    f64 x = 0, y = 0;
    if (number(a, x) && number(b, y)) return std::fabs(x - y) <= 0.0051 * std::max(1.0, std::fabs(y));
    return a == b;
}
std::string bare(const std::string& name) { return name.substr(0, name.rfind('#') == 0 ? name.size() : name.rfind('#')); }

// What is wrong with a step's words; empty: nothing
std::string wrong(const std::vector<std::string>& w) {
    f64 v = 0;
    const std::string& k = w[0];
    const size_t n = w.size();
    if (k == "set") return n >= 2 ? "" : "set <field> <value>";
    if (k == "press" || k == "move" || k == "scroll") return n == 2 ? "" : k + " <node>";
    if (k == "drag") return (n == 3 && number(w[2], v)) || (n == 4 && w[2] == "onto") ? "" : "drag <node> <0 to 1>, or drag <node> onto <node>";
    if (k == "click") return n == 3 && number(w[1], v) && number(w[2], v) ? "" : "click <x> <y>";
    if (k == "type") return n >= 2 ? "" : "type <text>";
    if (k == "key") return n == 2 && std::find(std::begin(kKeys), std::end(kKeys), w[1]) != std::end(kKeys) ? "" : "key up|down|left|right|confirm|back|tab|enter|backspace";
    if (k == "wait") return n == 2 && number(w[1], v) && v >= 0 && v <= 600 ? "" : "wait <seconds>";
    if (k != "expect") return "there is no step \"" + k + "\"";
    const std::string what = n > 1 ? w[1] : "";
    if (what == "action") return n == 3 || n == 4 ? "" : "expect action <name> [node]";
    if (what == "no") return n == 3 && w[2] == "action" ? "" : "expect no action";
    if (what == "sound" || what == "focus" || what == "visible" || what == "hidden") return n == 3 ? "" : "expect " + what + " <name>";
    if (what == "text" || what == "value") return n >= 3 ? "" : "expect " + what + " <name> <what it is>";
    return "expect action|no action|sound|text|focus|visible|hidden|value";
}

UiTestStep stepOf(const std::string& line, u32 number) {
    UiTestStep s{split(line), {}, number};
    const std::string& k = s.words[0];
    s.rest = after(line, k == "type" ? 1 : k == "expect" ? 3 : 2);
    return s;
}

} // namespace

std::string boxLabel(const std::vector<NodeBox>& boxes, size_t index) {
    if (index >= boxes.size()) return {};
    size_t k = 0;
    for (size_t i = 0; i < index; ++i) k += boxes[i].name == boxes[index].name ? 1 : 0;
    return k ? boxes[index].name + "#" + std::to_string(k) : boxes[index].name;
}

bool parseUiTest(const std::string& text, UiTest& out, std::vector<std::string>* errors) {
    out = {};
    u32 number = 0, failures = 0;
    const auto fail = [&](const std::string& what) {
        ++failures;
        if (errors) errors->push_back("line " + std::to_string(number) + ": " + what);
    };
    std::istringstream in(text);
    for (std::string raw; std::getline(in, raw);) {
        ++number;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> w = split(line);
        f64 a = 0, b = 0;
        if (w[0] == "@format") {
            if (w.size() != 3 || w[1] != "ui-test" || !mkui::number(w[2], a)) fail("expected \"@format ui-test " + std::to_string(kUiTestFormat) + "\"");
            else if (a > kUiTestFormat) fail("written by a newer MkUI");
        } else if (w[0] == "screen" && w.size() == 2) out.screen = w[1];
        else if (w[0] == "language" && w.size() == 2) out.language = w[1];
        else if (w[0] == "values" && w.size() == 2) out.values = w[1];
        else if (w[0] == "size") {
            if (w.size() == 3 && mkui::number(w[1], a) && mkui::number(w[2], b) && a >= 1 && b >= 1 && a <= 16384 && b <= 16384) out.width = static_cast<f32>(a), out.height = static_cast<f32>(b);
            else fail("size <width> <height>");
        } else if (const std::string message = wrong(w); !message.empty()) fail(message);
        else if (w[0] == "set" && out.steps.empty()) out.set.emplace_back(w[1], after(line, 2));
        else out.steps.push_back(stepOf(line, number));
    }
    if (out.screen.empty()) fail("no \"screen ui/<name>.ui\" line");
    return failures == 0;
}

std::string writeUiTest(const UiTest& test) {
    std::string out = "@format ui-test " + std::to_string(kUiTestFormat) + "\nscreen " + test.screen + "\nsize " + shortNumber(test.width) + " " + shortNumber(test.height) + "\n";
    if (!test.language.empty()) out += "language " + test.language + "\n";
    if (!test.values.empty()) out += "values " + test.values + "\n";
    for (const auto& [field, value] : test.set) out += "set " + field + " " + value + "\n";
    out += "\n";
    for (const UiTestStep& s : test.steps) {
        const size_t own = s.words[0] == "type" ? 1 : s.words[0] == "expect" ? 3 : 2;
        std::string line;
        for (size_t i = 0; i < std::min(own, s.words.size()); ++i) line += (i ? " " : "") + s.words[i];
        out += line + (s.rest.empty() ? "" : " " + s.rest) + "\n";
    }
    return out;
}

std::vector<UiTestFailure> runUiTest(const UiTest& test, System& ui, ScreenId screen, const UiTestValues& values, const std::function<void()>& frame) {
    std::vector<UiTestFailure> out;
    const Viewport viewport{0, 0, test.width, test.height};
    std::vector<Action> actions;
    std::vector<SoundCue> sounds;
    f32 x = -10000.0f, y = -10000.0f;
    bool down = false;
    const auto step = [&](FrameInput in, f64 dt = kFrame) {
        in.mouse = true, in.mouseX = x, in.mouseY = y, in.mouseDown = down;
        in.typing = true, in.navigation = true;
        ui.update(in, viewport, dt);
        ui.render();
        actions.insert(actions.end(), ui.actions().begin(), ui.actions().end());
        sounds.insert(sounds.end(), ui.sounds().begin(), ui.sounds().end());
        if (frame) frame();
    };
    const auto find = [&](const std::string& name, NodeBox& box) {
        const std::vector<NodeBox> boxes = ui.boxes(screen);
        for (size_t i = 0; i < boxes.size(); ++i)
            if (boxLabel(boxes, i) == name || boxLabel(boxes, i) + "#0" == name) {
                box = boxes[i];
                return true;
            }
        return false;
    };
    const auto moveTo = [&](f32 boardX, f32 boardY) {
        const ScreenInfo info = ui.info(screen);
        x = info.originX + boardX * info.scale, y = info.originY + boardY * info.scale;
        FrameInput in;
        in.mouseMoved = true;
        step(in);
    };
    const auto press = [&] {
        down = true;
        FrameInput in;
        in.mousePressed = true;
        step(in);
    };
    const auto release = [&] {
        down = false;
        step({});
        step({});
    };
    step({}, 0.0), step({});
    for (const UiTestStep& s : test.steps) {
        const std::vector<std::string>& w = s.words;
        const std::string& k = w[0];
        const auto fail = [&](const std::string& what) { out.push_back({s.line, what}); };
        NodeBox box{};
        // The middle of a node, on the display
        const auto reach = [&](const std::string& name) {
            if (!find(name, box) || !box.visible) {
                fail(box.name.empty() ? "there is no node " + name : name + " isn't shown");
                return false;
            }
            moveTo(box.x + box.w * 0.5f, box.y + box.h * 0.5f);
            if (x >= 0 && y >= 0 && x < test.width && y < test.height) return true;
            fail(name + " is outside of the display (\"scroll " + name + "\" brings it into view)");
            return false;
        };
        if (k != "expect") actions.clear(), sounds.clear();
        if (k == "set") {
            if (!values.set || !values.set(w[1], s.rest)) {
                fail("the view model has no field " + w[1]);
                break;
            }
            step({});
        } else if (k == "press" || k == "move") {
            if (!reach(w[1])) break;
            if (k == "press") press(), release();
        } else if (k == "drag") {
            if (!reach(w[1])) break;
            press();
            if (w.size() == 4) {
                const f32 fromX = x, fromY = y;
                if (!find(w[3], box) || !box.visible) {
                    fail("there is no node " + w[3]);
                    break;
                }
                const ScreenInfo info = ui.info(screen);
                const f32 toX = info.originX + (box.x + box.w * 0.5f) * info.scale, toY = info.originY + (box.y + box.h * 0.5f) * info.scale;
                for (int i = 1; i <= 8; ++i) {
                    x = fromX + (toX - fromX) * static_cast<f32>(i) / 8.0f, y = fromY + (toY - fromY) * static_cast<f32>(i) / 8.0f;
                    FrameInput in;
                    in.mouseMoved = true;
                    step(in);
                }
            } else {
                f64 share = 0;
                number(w[2], share);
                const NodeBox on = box;
                for (int i = 1; i <= 4; ++i) moveTo(on.x + on.w * (0.5f + (static_cast<f32>(share) - 0.5f) * static_cast<f32>(i) / 4.0f), on.y + on.h * 0.5f);
            }
            release();
        } else if (k == "click") {
            f64 a = 0, b = 0;
            number(w[1], a), number(w[2], b);
            moveTo(static_cast<f32>(a), static_cast<f32>(b));
            press(), release();
        } else if (k == "scroll") {
            if (!ui.scrollTo(screen, w[1], false)) {
                fail("there is no node " + w[1] + " to scroll to");
                break;
            }
            step({}), step({});
        } else if (k == "type") {
            if (!ui.editingText()) {
                fail("no text input is open to type into");
                break;
            }
            FrameInput in;
            in.text = &s.rest;
            step(in);
            step({});
        } else if (k == "key") {
            FrameInput in;
            const std::string& key = w[1];
            in.up = key == "up", in.down = key == "down", in.left = key == "left", in.right = key == "right";
            in.back = key == "back", in.tab = key == "tab" ? 1 : 0;
            // As the engine and the Designer send Enter: to the open text input, and as the key that presses a widget
            in.enter = key == "enter" || key == "confirm", in.confirm = in.enter;
            in.backspaces = key == "backspace" ? 1u : 0u;
            step(in), step({});
        } else if (k == "wait") {
            f64 seconds = 0;
            number(w[1], seconds);
            for (; seconds > 1e-6; seconds -= kFrame) step({}, std::min(seconds, kFrame));
        } else if (w[1] == "action") {
            std::string fired;
            bool found = false;
            for (const Action& a : actions) {
                found |= a.name == w[2] && (w.size() < 4 || a.node == bare(w[3]));
                fired += (fired.empty() ? "" : ", ") + a.name + " (" + a.node + ")";
            }
            if (!found) fail("expected the action " + w[2] + (w.size() > 3 ? " of " + w[3] : "") + ", " + (fired.empty() ? "there was none" : "got " + fired));
        } else if (w[1] == "no") {
            if (!actions.empty()) fail("expected no action, got " + actions[0].name + " (" + actions[0].node + ")");
        } else if (w[1] == "sound") {
            std::string played;
            bool found = false;
            for (const SoundCue& c : sounds) found |= c.event == w[2], played += (played.empty() ? "" : ", ") + c.event;
            if (!found) fail("expected the sound " + w[2] + ", " + (played.empty() ? "there was none" : "got " + played));
        } else if (w[1] == "focus") {
            const std::string focus = ui.info(screen).focus;
            if (focus != (w[2] == "none" ? "" : bare(w[2]))) fail("expected the focus on " + w[2] + ", it is on " + (focus.empty() ? "nothing" : focus));
        } else if (w[1] == "visible" || w[1] == "hidden") {
            const bool there = find(w[2], box);
            if (!there && w[1] == "visible") fail("there is no node " + w[2]);
            else if ((there && box.visible) != (w[1] == "visible")) fail(w[2] + (there && box.visible ? " is shown" : " isn't shown"));
        } else if (w[1] == "text") {
            if (!find(w[2], box)) fail("there is no node " + w[2]);
            else if (const std::string shown = ui.textOf(screen, w[2]); trim(shown) != s.rest) fail(w[2] + " shows \"" + shown + "\" and not \"" + s.rest + "\"");
        } else if (w[1] == "value") {
            std::string now;
            if (!values.get || !values.get(w[2], now)) fail("the view model has no field " + w[2]);
            else if (!sameValue(now, s.rest)) fail(w[2] + " is " + now + " and not " + s.rest);
        }
    }
    return out;
}

void UiTestRecorder::start(const std::string& screen, f32 width, f32 height) {
    *this = {};
    test_.screen = screen, test_.width = width, test_.height = height;
}

void UiTestRecorder::add(const std::string& line) {
    if (idle_ > 0.4 && !test_.steps.empty()) // what fades in has to be there before it can be pressed
        test_.steps.push_back(stepOf("wait " + shortNumber(std::min(idle_, 3.0)), 0));
    idle_ = 0.0;
    test_.steps.push_back(stepOf(line, 0));
}

void UiTestRecorder::expect(const std::string& line) { test_.steps.push_back(stepOf("expect " + line, 0)); }

void UiTestRecorder::frame(const FrameInput& in, System& ui, ScreenId screen, f64 dt) {
    idle_ += dt;
    const ScreenInfo info = ui.info(screen);
    if (info.scale <= 0.0f) return;
    const f32 x = (in.mouseX - info.originX) / info.scale, y = (in.mouseY - info.originY) / info.scale;
    // The widget under the pointer, else what is drawn there with a name
    const auto under = [&]() -> std::string {
        const std::vector<NodeBox> boxes = ui.boxes(screen);
        const auto inside = [&](f32 bx, f32 by, f32 w, f32 h) { return x >= bx && y >= by && x < bx + w && y < by + h; };
        const FocusMap map = ui.focusMap(screen);
        for (size_t i = map.stops.size(); i-- > 0;) {
            const FocusStop& stop = map.stops[i];
            if (!inside(stop.x, stop.y, stop.w, stop.h)) continue;
            for (size_t b = 0; b < boxes.size(); ++b)
                if (boxes[b].node == stop.node && std::fabs(boxes[b].x - stop.x) < 0.5f && std::fabs(boxes[b].y - stop.y) < 0.5f) return boxLabel(boxes, b);
        }
        return {};
    };
    const std::string was = focus_;
    focus_ = info.focus;
    bool key = false;
    if (in.mouse && in.mousePressed) pressed_ = under(), down_ = true, downX_ = x, downY_ = y;
    if (down_ && !in.mouseDown) {
        down_ = false;
        const bool moved = std::fabs(x - downX_) + std::fabs(y - downY_) > 8.0f;
        const std::string to = moved ? under() : pressed_;
        if (pressed_.empty()) add("click " + shortNumber(downX_) + " " + shortNumber(downY_));
        else if (!moved || to.empty()) add("press " + pressed_);
        else if (to != pressed_) add("drag " + pressed_ + " onto " + to);
        else {
            const std::vector<NodeBox> boxes = ui.boxes(screen);
            for (size_t i = 0; i < boxes.size(); ++i)
                if (boxLabel(boxes, i) == pressed_ && boxes[i].w > 0.0f) add("drag " + pressed_ + " " + shortNumber((x - boxes[i].x) / boxes[i].w));
        }
    }
    if (in.navigation) {
        const std::pair<bool, const char*> keys[] = {{in.up, "up"}, {in.down, "down"}, {in.left, "left"}, {in.right, "right"}, {in.confirm, "confirm"}, {in.back, "back"}};
        for (const auto& [on, name] : keys)
            if (on) add(std::string("key ") + name), key = true;
    }
    if (in.tab > 0) add("key tab"), key = true;
    if (in.typing) {
        if (in.text && !in.text->empty() && in.text->find('\n') == std::string::npos) {
            UiTestStep* last = test_.steps.empty() ? nullptr : &test_.steps.back();
            if (last && last->words[0] == "type") last->rest += *in.text, idle_ = 0.0; // one line for one word
            else {
                add("type _");
                test_.steps.back().rest = *in.text;
            }
        }
        u32 backspaces = in.backspaces; // a host may send the key itself instead
        for (u32 i = 0; i < in.textKeyCount; ++i) backspaces += in.textKeys[i].kind == TextKey::Kind::Backspace ? 1u : 0u;
        for (u32 i = 0; i < backspaces; ++i) add("key backspace");
        if (in.enter && !in.confirm) add("key enter");
    }
    for (const Action& a : ui.actions())
        if (a.screen == screen && !a.dragging && !a.name.empty()) {
            const std::string line = "action " + a.name + " " + a.node;
            const UiTestStep* last = test_.steps.empty() ? nullptr : &test_.steps.back();
            if (!last || last->words != split("expect " + line)) expect(line);
        }
    if (key && !focus_.empty() && focus_ != was) expect("focus " + focus_);
}

} // namespace mkui
