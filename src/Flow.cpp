#include "mkui/Flow.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>

namespace mkui {
namespace {

// Steps from the start over the links; "back" leads nowhere new
std::map<std::string, u32> depths(const Flow& flow) {
    std::map<std::string, u32> depth;
    if (flow.start.empty()) return depth;
    std::vector<std::string> queue{flow.start};
    depth[flow.start] = 0;
    for (size_t i = 0; i < queue.size(); ++i) {
        const std::string at = queue[i]; // the queue grows
        for (const FlowLink& l : flow.links)
            if (l.from == at && l.to != kFlowBack && depth.emplace(l.to, depth[at] + 1).second) queue.push_back(l.to);
    }
    return depth;
}

std::string number(f32 v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.0f", static_cast<f64>(v));
    return std::string(text) == "-0" ? "0" : text;
}

} // namespace

Flow parseFlow(std::string_view text) {
    Flow flow;
    std::istringstream in{std::string(text)};
    bool top = true;
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream words(line);
        std::string key, a, b, c, more;
        words >> key;
        if (key.empty()) continue;
        if (key[0] == '#') {
            if (top) flow.comments.push_back(line);
            continue;
        }
        top = false;
        words >> a >> b >> c;
        const bool exact = !(words >> more);
        if (key == "start" && !a.empty() && b.empty()) flow.start = a;
        else if (key == "go" && !c.empty() && exact) setLink(flow, a, b, c);
        else if (key == "at" && !c.empty() && exact) {
            char *endX = nullptr, *endY = nullptr;
            const f32 x = std::strtof(b.c_str(), &endX), y = std::strtof(c.c_str(), &endY);
            if (!*endX && !*endY && std::abs(x) <= 1e7f && std::abs(y) <= 1e7f) flow.places.push_back({a, x, y}); // also refuses nan
        }
    }
    return flow;
}

std::string writeFlow(const Flow& flow) {
    std::string out;
    for (const std::string& c : flow.comments) out += c + "\n";
    if (flow.comments.empty()) out += "# Which action leads to which screen (MkUI Designer, Screens > Flow)\n";
    if (!flow.start.empty()) out += "start " + flow.start + "\n";
    for (const FlowLink& l : flow.links) out += "go " + l.from + " " + l.action + " " + l.to + "\n";
    for (const Flow::Place& p : flow.places) out += "at " + p.screen + " " + number(p.x) + " " + number(p.y) + "\n";
    return out;
}

const FlowLink* findLink(const Flow& flow, std::string_view from, std::string_view action) {
    for (const FlowLink& l : flow.links)
        if (l.from == from && l.action == action) return &l;
    return nullptr;
}

void setLink(Flow& flow, const std::string& from, const std::string& action, const std::string& to) {
    const auto at = std::find_if(flow.links.begin(), flow.links.end(), [&](const FlowLink& l) { return l.from == from && l.action == action; });
    if (to.empty()) {
        if (at != flow.links.end()) flow.links.erase(at);
    } else if (at != flow.links.end()) at->to = to;
    else flow.links.push_back({from, action, to});
}

std::vector<Flow::Place> flowPlaces(const Flow& flow, const std::vector<std::string>& screens, f32 stepX, f32 stepY) {
    const std::map<std::string, u32> depth = depths(flow);
    std::vector<Flow::Place> out;
    std::map<u32, u32> rows; // column -> how many are in it
    const auto taken = [&](f32 x, f32 y) {
        const auto close = [&](const Flow::Place& p) { return p.x < x + stepX * 0.9f && p.x > x - stepX * 0.9f && p.y < y + stepY * 0.9f && p.y > y - stepY * 0.9f; };
        return std::any_of(flow.places.begin(), flow.places.end(), [&](const Flow::Place& p) { return close(p) && std::find(screens.begin(), screens.end(), p.screen) != screens.end(); });
    };
    u32 tallest = 0;
    const auto put = [&](const std::string& s, u32 column) {
        u32& row = rows[column];
        while (taken(static_cast<f32>(column) * stepX, static_cast<f32>(row) * stepY)) ++row;
        out.push_back({s, static_cast<f32>(column) * stepX, static_cast<f32>(row) * stepY});
        tallest = std::max(tallest, ++row);
    };
    std::vector<std::string> loose;
    for (const std::string& s : screens) {
        const auto own = std::find_if(flow.places.begin(), flow.places.end(), [&](const Flow::Place& p) { return p.screen == s; });
        if (own != flow.places.end()) out.push_back(*own);
        else if (const auto at = depth.find(s); at != depth.end()) put(s, at->second);
        else loose.push_back(s);
    }
    const u32 first = tallest; // rows of eight below the ones that are led to
    u32 i = 0;
    for (const std::string& s : loose) {
        while (taken(static_cast<f32>(i % 8) * stepX, static_cast<f32>(first + i / 8) * stepY)) ++i;
        out.push_back({s, static_cast<f32>(i % 8) * stepX, static_cast<f32>(first + i / 8) * stepY});
        ++i;
    }
    return out;
}

std::vector<std::string> unreachedScreens(const Flow& flow, const std::vector<std::string>& screens) {
    std::vector<std::string> out;
    const std::map<std::string, u32> depth = depths(flow);
    if (!depth.empty())
        for (const std::string& s : screens)
            if (!depth.contains(s)) out.push_back(s);
    return out;
}

std::vector<std::string> documentActions(const Document& doc) {
    std::set<std::string> found;
    const auto add = [&](const std::string& a) {
        if (!a.empty()) found.insert(a);
    };
    add(doc.backAction);
    for (const Node& n : doc.nodes) {
        for (const std::string* a : {&n.action, &n.typedAction, &n.linkAction, &n.inputAction, &n.refreshAction, &n.dropAction}) add(*a);
        for (const auto& [gesture, action] : n.gestures) add(action);
    }
    for (const Animation& a : doc.animations) {
        add(a.endAction);
        for (const AnimEvent& e : a.events) add(e.action);
    }
    for (const Machine& m : doc.machines)
        for (const std::string& a : m.enter) add(a);
    return {found.begin(), found.end()};
}

} // namespace mkui
