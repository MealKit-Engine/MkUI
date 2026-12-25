#include "mkui/AnimationSource.h"

#include "mkui/Document.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <utility>

namespace mkui {
namespace {

std::vector<std::string> linesOf(const std::string& text) { // without line breaks
    std::vector<std::string> out;
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        out.push_back(text.substr(pos, end - pos));
        if (!out.back().empty() && out.back().back() == '\r') out.back().pop_back();
        pos = end + 1;
    }
    return out;
}

std::string join(const std::string& text, const std::vector<std::string>& lines) {
    const char* br = text.find("\r\n") == std::string::npos ? "\n" : "\r\n";
    std::string out;
    for (const std::string& l : lines) out += l + br;
    return out;
}

std::vector<std::string> wordsOf(const std::string& line) {
    std::vector<std::string> out;
    for (size_t i = 0; i < line.size();) {
        i = line.find_first_not_of(" \t", i);
        if (i == std::string::npos) break;
        const size_t end = std::min(line.find_first_of(" \t", i), line.size());
        out.push_back(line.substr(i, end - i));
        if (out[0][0] == '#') return {};
        i = end;
    }
    return out;
}

bool number(const std::string& s, f32& out) {
    char* end = nullptr;
    out = std::strtof(s.c_str(), &end);
    return !s.empty() && *end == 0 && std::isfinite(out);
}

std::string written(f32 v) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%g", std::round(static_cast<f64>(v) * 1000.0) / 1000.0);
    return buffer;
}

bool isProperty(const std::string& s) {
    return std::any_of(std::begin(kAnimPropNames), std::end(kAnimPropNames), [&](const char* n) { return s == n; });
}
bool isEasing(const std::string& s) {
    Ease unused;
    return parseEase(s, unused);
}
// Lines the timeline doesn't show and keeps as they are
bool isKept(const std::string& word) { return word == "delay" || word == "event" || word == "onEnd" || word == "path"; }

// Index of the block's "end", lines.size() when there is none
size_t endOf(const std::vector<std::string>& lines, size_t head) {
    for (size_t i = head + 1; i < lines.size(); ++i)
        if (const std::vector<std::string> w = wordsOf(lines[i]); !w.empty() && w[0] == "end") return i;
    return lines.size();
}

f32 lastKey(const AnimationBlock& b) {
    f32 last = 0.0f;
    for (const AnimationKey& k : b.keys) last = std::max(last, k.time);
    return last;
}

std::string keyLine(const AnimationKey& k) {
    return "key " + written(k.time) + " " + k.property + " " + k.value + (k.easing.empty() ? "" : " " + k.easing);
}

} // namespace

std::vector<AnimationBlock> animationBlocks(const std::string& text) {
    const std::vector<std::string> lines = linesOf(text);
    std::vector<AnimationBlock> out;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string> head = wordsOf(lines[i]);
        if (head.empty()) continue;
        if (head[0] == "board") break;
        if (head[0] == "style") {
            i = endOf(lines, i);
            continue;
        }
        if (head[0] != "animate" || head.size() != 2) continue;
        const size_t end = endOf(lines, i);
        if (end >= lines.size()) break;
        AnimationBlock b;
        b.name = head[1];
        b.line = static_cast<u32>(i + 1);
        std::vector<size_t> ends; // the second keys of "opacity 0 1" lines: they stand at the duration
        for (size_t l = i + 1; l < end; ++l) {
            const std::vector<std::string> w = wordsOf(lines[l]);
            const u32 line = static_cast<u32>(l + 1);
            if (w.empty()) continue;
            f32 v = 0;
            if (w[0] == "duration" && w.size() == 2 && number(w[1], v) && v > 0.0f) b.duration = v, b.timed = true;
            else if (isKept(w[0])) continue;
            else if (w[0] == "loop" && (w.size() == 2 || w.size() == 3)) b.loop = w.size() == 2 ? w[1] : w[1] + " " + w[2];
            else if (w[0] == "easing" && w.size() == 2 && isEasing(w[1])) b.easing = w[1];
            else if (w[0] == "key" && (w.size() == 4 || (w.size() == 5 && isEasing(w[4]))) && number(w[1], v) && v >= 0.0f && isProperty(w[2]))
                b.keys.push_back({v, w[2], w[3], w.size() == 5 ? w[4] : std::string(), line});
            else if (isProperty(w[0]) && w.size() == 3) {
                b.keys.push_back({0.0f, w[0], w[1], {}, line});
                ends.push_back(b.keys.size());
                b.keys.push_back({0.0f, w[0], w[2], {}, line});
            } else b.plain = false;
        }
        if (!b.timed && lastKey(b) > 0.0f) b.duration = lastKey(b);
        for (const size_t k : ends) b.keys[k].time = b.duration;
        out.push_back(std::move(b));
        i = end;
    }
    return out;
}

u32 setAnimation(std::string& text, const AnimationBlock& block) {
    std::vector<std::string> lines = linesOf(text);
    size_t head = block.line ? block.line - 1 : 0, end = 0;
    if (block.line) {
        const std::vector<std::string> w = head < lines.size() ? wordsOf(lines[head]) : std::vector<std::string>{};
        if (w.empty() || w[0] != "animate" || (end = endOf(lines, head)) >= lines.size()) return 0;
    }
    // A property still on its one line: its two keys at both ends, with the animation's easing
    const auto pair = [&](const AnimationKey& k) -> const AnimationKey* {
        const AnimationKey* other = nullptr;
        size_t count = 0;
        for (const AnimationKey& o : block.keys) {
            if (o.property != k.property) continue;
            ++count;
            if (&o != &k && o.line == k.line) other = &o;
        }
        return k.line && other && count == 2 && k.easing.empty() && other->easing.empty() && k.time == 0.0f && std::fabs(other->time - block.duration) < 1e-4f ? other : nullptr;
    };
    bool allPairs = !block.keys.empty(), anyKey = false;
    struct Out {
        std::string text;
        const AnimationKey* key = nullptr; // of a "key" line
    };
    std::vector<Out> body;
    std::vector<const AnimationKey*> placed;
    for (const AnimationKey& k : block.keys)
        if (const AnimationKey* o = pair(k); !o && !(std::any_of(block.keys.begin(), block.keys.end(), [&](const AnimationKey& f) { return pair(f) == &k; }))) allPairs = false, anyKey = true;
    const f32 natural = anyKey ? lastKey(block) : 1.0f; // what the reader takes without a duration line
    const bool writeDuration = block.timed || block.duration > natural + 1e-4f || (allPairs && std::fabs(block.duration - 1.0f) > 1e-4f);
    bool hasDuration = false, hasLoop = false, hasEasing = false;
    for (size_t l = head + 1; block.line && l < end; ++l) {
        const std::vector<std::string> w = wordsOf(lines[l]);
        const std::string indent = lines[l].substr(0, std::min(lines[l].find_first_not_of(" \t"), lines[l].size()));
        if (w.empty() || isKept(w[0])) body.push_back({lines[l]});
        else if (w[0] == "duration") {
            if (writeDuration && !std::exchange(hasDuration, true)) body.push_back({indent + "duration " + written(block.duration)});
        } else if (w[0] == "loop") {
            if (!block.loop.empty() && !std::exchange(hasLoop, true)) body.push_back({indent + "loop " + block.loop});
        } else if (w[0] == "easing") {
            if (!block.easing.empty() && !std::exchange(hasEasing, true)) body.push_back({indent + "easing " + block.easing});
        } else {
            for (const AnimationKey& k : block.keys) {
                if (k.line != l + 1 || std::find(placed.begin(), placed.end(), &k) != placed.end()) continue;
                if (const AnimationKey* o = pair(k)) {
                    body.push_back({indent + k.property + " " + k.value + " " + o->value});
                    placed.push_back(&k), placed.push_back(o);
                } else {
                    body.push_back({indent + keyLine(k), &k});
                    placed.push_back(&k);
                }
            }
        }
    }
    std::vector<std::string> settings;
    if (writeDuration && !hasDuration) settings.push_back("  duration " + written(block.duration));
    if (!block.loop.empty() && !hasLoop) settings.push_back("  loop " + block.loop);
    if (!block.easing.empty() && !hasEasing) settings.push_back("  easing " + block.easing);
    for (size_t i = 0; i < settings.size(); ++i) body.insert(body.begin() + static_cast<std::ptrdiff_t>(i), Out{settings[i]});
    std::vector<const AnimationKey*> fresh;
    for (const AnimationKey& k : block.keys)
        if (std::find(placed.begin(), placed.end(), &k) == placed.end()) fresh.push_back(&k);
    std::stable_sort(fresh.begin(), fresh.end(), [](const AnimationKey* a, const AnimationKey* b) { return a->time < b->time; });
    for (const AnimationKey* k : fresh) { // among the keys of its property, by time
        size_t at = body.size(), first = body.size();
        f32 best = -1.0f;
        for (size_t i = 0; i < body.size(); ++i) {
            if (!body[i].key || body[i].key->property != k->property) continue;
            first = std::min(first, i);
            if (body[i].key->time <= k->time && body[i].key->time >= best) best = body[i].key->time, at = i + 1;
        }
        if (best < 0.0f) at = first;
        body.insert(body.begin() + static_cast<std::ptrdiff_t>(at), Out{"  " + keyLine(*k), k});
    }
    std::vector<std::string> out{"animate " + block.name};
    for (Out& o : body) out.push_back(std::move(o.text));
    out.push_back("end");
    if (block.line) {
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(head), lines.begin() + static_cast<std::ptrdiff_t>(end) + 1);
    } else {
        head = lines.size();
        for (size_t i = 0; i < lines.size(); ++i) {
            const std::vector<std::string> w = wordsOf(lines[i]);
            if (!w.empty() && w[0] == "board") {
                head = i;
                while (head > 0 && !lines[head - 1].empty() && lines[head - 1][0] == '#') --head; // the board's own comment stays on it
                break;
            }
            if (!w.empty() && w[0] == "style") i = endOf(lines, i);
        }
        if (const std::vector<AnimationBlock> old = animationBlocks(text); !old.empty()) head = std::min(endOf(lines, old.back().line - 1) + 1, lines.size());
    }
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(head), out.begin(), out.end());
    text = join(text, lines);
    return static_cast<u32>(head + 1);
}

bool removeAnimation(std::string& text, u32 line) {
    std::vector<std::string> lines = linesOf(text);
    if (line == 0 || line > lines.size()) return false;
    const std::vector<std::string> w = wordsOf(lines[line - 1]);
    const size_t end = endOf(lines, line - 1);
    if (w.empty() || w[0] != "animate" || end >= lines.size()) return false;
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(line - 1), lines.begin() + static_cast<std::ptrdiff_t>(end) + 1);
    text = join(text, lines);
    return true;
}

std::vector<MachineBlock> machineBlocks(const std::string& text) {
    const std::vector<std::string> lines = linesOf(text);
    std::vector<MachineBlock> out;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string> head = wordsOf(lines[i]);
        if (head.empty()) continue;
        if (head[0] == "board") break;
        if (head[0] == "style" || head[0] == "animate") i = endOf(lines, i);
        if (head[0] != "machine" || head.size() != 2) continue;
        const size_t end = endOf(lines, i);
        if (end >= lines.size()) break;
        MachineBlock b;
        b.name = head[1];
        b.line = static_cast<u32>(i + 1);
        for (size_t l = i + 1; l < end; ++l) {
            const std::vector<std::string> w = wordsOf(lines[l]);
            if (w.empty()) continue;
            if (w[0] == "state" && (w.size() == 2 || w.size() == 3)) b.states.push_back({w[1], w.size() == 3 ? w[2] : std::string()});
            else if (w[0] == "go" && w.size() >= 5 && (w[3] == "on" || w[3] == "when" || w[3] == "after")) {
                std::string what = w[4];
                for (size_t k = 5; k < w.size(); ++k) what += " " + w[k];
                b.steps.push_back({w[1], w[2], w[3], what});
            } else b.plain = false;
        }
        out.push_back(std::move(b));
        i = end;
    }
    return out;
}

u32 setMachine(std::string& text, const MachineBlock& block) {
    std::vector<std::string> lines = linesOf(text);
    size_t head = block.line ? block.line - 1 : 0;
    std::vector<std::string> out{"machine " + block.name};
    if (block.line) {
        const std::vector<std::string> w = head < lines.size() ? wordsOf(lines[head]) : std::vector<std::string>{};
        const size_t end = w.empty() || w[0] != "machine" ? lines.size() : endOf(lines, head);
        if (end >= lines.size()) return 0;
        for (size_t l = head + 1; l < end; ++l)
            if (const size_t at = lines[l].find_first_not_of(" \t"); at != std::string::npos && lines[l][at] == '#') out.push_back(lines[l]);
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(head), lines.begin() + static_cast<std::ptrdiff_t>(end) + 1);
    } else {
        head = lines.size();
        for (size_t i = 0; i < lines.size() && head == lines.size(); ++i) {
            const std::vector<std::string> w = wordsOf(lines[i]);
            if (!w.empty() && (w[0] == "style" || w[0] == "animate" || w[0] == "machine")) i = endOf(lines, i);
            else if (!w.empty() && w[0] == "board") {
                head = i;
                while (head > 0 && !lines[head - 1].empty() && lines[head - 1][0] == '#') --head;
            }
        }
    }
    for (const MachineBlock::State& s : block.states) out.push_back("  state " + s.name + (s.action.empty() ? "" : " " + s.action));
    for (const MachineBlock::Go& g : block.steps) out.push_back("  go " + g.from + " " + g.to + " " + g.how + " " + g.what);
    out.push_back("end");
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(head), out.begin(), out.end());
    text = join(text, lines);
    return static_cast<u32>(head + 1);
}

bool removeMachine(std::string& text, u32 line) {
    std::vector<std::string> lines = linesOf(text);
    if (line == 0 || line > lines.size()) return false;
    const std::vector<std::string> w = wordsOf(lines[line - 1]);
    const size_t end = endOf(lines, line - 1);
    if (w.empty() || w[0] != "machine" || end >= lines.size()) return false;
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(line - 1), lines.begin() + static_cast<std::ptrdiff_t>(end) + 1);
    text = join(text, lines);
    return true;
}

void renameState(MachineBlock& block, size_t state, const std::string& name) {
    if (state >= block.states.size()) return;
    const std::string was = std::exchange(block.states[state].name, name);
    for (MachineBlock::Go& g : block.steps) {
        if (g.from == was) g.from = name;
        if (g.to == was) g.to = name;
    }
}

} // namespace mkui
