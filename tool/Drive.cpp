// MkUI --drive <script>: the Designer driven by a script, without a window on the screen, so that a test can press what a person presses.
// It goes through the same mouse, keys and commands; "expect" lines say what has to be true then. The first miss ends the run with exit code 1.
//
//   open ui/menu.ui             select play title         command Duplicate         panel Find
//   key Ctrl+Shift+V            type Hello                click play                click 960 540 (board units)
//   doubleclick title           template menu (what "New screen..." starts from)
//   drag play 40 0              interact on|off           wait 10 (frames)          copy <rest of the line> (\n: a new line)
//   write ui/menu.ui from ui/other.ui                     another program saves the file     capture out.png
//   expect file ui/menu.ui      expect selected play      expect selected none      expect saved      expect unsaved
//   expect no problems          expect warning <part>       expect no warning <part>
//   expect text <part>          expect no text <part>     expect disk <file> <part> expect no disk <file> <part>
//   expect box play 100 40 200 60                         expect action start       expect hidden play
#include "AppShared.h"
#include "FileWork.h"

#include <mkcontract/Files.h>

#include <deque>

namespace mkui::tool {

struct App::Drive {
    std::vector<std::string> lines;
    size_t next = 0;
    std::deque<std::function<void()>> frames; // one each frame, before the window is built
    std::string error;
    float x = 0, y = 0; // the mouse, on the window
    bool done = false;
};

bool App::startDrive(const std::string& script) {
    std::string text;
    if (!readText(pathOf(script), text)) return false;
    m_drive = std::make_shared<Drive>();
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) m_drive->lines.push_back(trim(line));
    m_drive->frames.resize(10); // the panels find their places
    return true;
}

bool App::driveDone() const { return m_drive && m_drive->done; }
const std::string& App::driveError() const { return m_drive->error; }

namespace {

bool pressKey(const std::string& chord, std::vector<ImGuiKey>& keys) {
    std::string name = chord;
    for (bool more = true; more;) {
        more = false;
        for (const auto& [prefix, mod] : {std::pair{"Ctrl+", ImGuiMod_Ctrl}, {"Shift+", ImGuiMod_Shift}, {"Alt+", ImGuiMod_Alt}})
            if (name.rfind(prefix, 0) == 0) keys.push_back(static_cast<ImGuiKey>(mod)), name.erase(0, std::strlen(prefix)), more = true;
    }
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key)
        if (name == ImGui::GetKeyName(static_cast<ImGuiKey>(key))) {
            keys.push_back(static_cast<ImGuiKey>(key));
            return true;
        }
    return false;
}

} // namespace

// "" or what is wrong
std::string App::driveStep(const std::string& line) {
    Drive& d = *m_drive;
    const std::vector<std::string> w = words(line);
    const auto after = [&](size_t count) { // the line without its first words
        size_t at = 0;
        for (size_t i = 0; i < count; ++i) {
            at = line.find_first_not_of(" \t", at);
            if (at != std::string::npos) at = line.find_first_of(" \t", at);
            if (at == std::string::npos) return std::string();
        }
        return trim(line.substr(at));
    };
    const auto onFrame = [&](std::function<void()> f) { d.frames.push_back(std::move(f)); };
    const auto rest = [&](size_t count) { d.frames.resize(d.frames.size() + count); };
    const auto boxOf = [&](const std::string& name, NodeBox& out) {
        if (m_screen == kNoScreen) return false;
        const std::vector<NodeBox> boxes = m_ui->boxes(m_screen);
        for (size_t i = 0; i < boxes.size(); ++i)
            if (boxLabel(boxes, i) == name) return out = boxes[i], true;
        return false;
    };
    const auto moveTo = [&](float x, float y) {
        onFrame([&d, x, y] { d.x = x, d.y = y; });
        rest(1);
    };
    const auto button = [&](bool down) {
        onFrame([down] { ImGui::GetIO().AddMouseButtonEvent(0, down); });
        rest(1);
    };
    const size_t n = w.size();
    if (w[0] == "open" && n == 2) requestFile(w[1]);
    else if (w[0] == "template" && n == 2) {
        if (!startNewScreenAs(w[1])) return "there is no template " + w[1];
    } else if (w[0] == "select" && n >= 2) {
        clearSelection();
        for (size_t i = 1; i < n; ++i) {
            const auto find = [&](const auto& self, const SourceNode& node, Path path) -> bool {
                if (node.name == w[i]) return toggleSelect(path), true;
                for (u32 c = 0; c < node.children.size(); ++c) {
                    Path deeper = path;
                    deeper.push_back(c);
                    if (self(self, node.children[c], std::move(deeper))) return true;
                }
                return false;
            };
            if (m_source.root.children.empty() || !find(find, m_source.root.children[0], {})) return "there is no node " + w[i];
        }
    } else if (w[0] == "command" && n >= 2) {
        const std::string name = after(1);
        if (!m_shell.commands.run(name.c_str())) return "the command " + name + " is unknown or not available now";
    } else if (w[0] == "panel" && n >= 2) showWindow(after(1));
    else if (w[0] == "key" && n == 2) {
        std::vector<ImGuiKey> keys;
        if (!pressKey(w[1], keys)) return "there is no key " + w[1];
        onFrame([keys] { for (const ImGuiKey k : keys) ImGui::GetIO().AddKeyEvent(k, true); });
        rest(1);
        onFrame([keys] { for (const ImGuiKey k : keys) ImGui::GetIO().AddKeyEvent(k, false); });
    } else if (w[0] == "type" && n >= 2) onFrame([text = after(1)] { ImGui::GetIO().AddInputCharactersUTF8(text.c_str()); });
    else if (w[0] == "copy" && n >= 2) {
        std::string text = after(1);
        for (size_t at = 0; (at = text.find("\\n", at)) != std::string::npos; ++at) text.replace(at, 2, "\n");
        ImGui::SetClipboardText(text.c_str());
    } else if (w[0] == "click" || w[0] == "drag" || w[0] == "doubleclick") {
        float x = 0, y = 0, ruler = 0;
        NodeBox box{};
        const bool dragging = w[0] == "drag", byPlace = !dragging && n == 3;
        if (byPlace) {
            if (!isNumber(w[1], x) || !isNumber(w[2], y)) return "click takes a node or a place";
        } else if (n != (dragging ? 4u : 2u)) return "click <node>, drag <node> <x> <y>";
        else if (w[1] == "rulerX" || w[1] == "rulerY") ruler = 6.0f * form::dpi(); // the middle of a ruler
        else if (!boxOf(w[1], box)) return "there is no node " + w[1];
        else x = box.x + box.w * 0.5f, y = box.y + box.h * 0.5f;
        float px = m_onPanel[0] + x * m_onPanel[2], py = m_onPanel[1] + y * m_onPanel[2];
        if (w[1] == "rulerX") px = m_onPanel[0] + 100.0f * m_onPanel[2], py = m_panelAt[1] + ruler;
        if (w[1] == "rulerY") px = m_panelAt[0] + ruler, py = m_onPanel[1] + 100.0f * m_onPanel[2];
        moveTo(px, py);
        // A busy machine's frames can be further apart than a double click allows
        if (w[0] == "doubleclick") onFrame([] { ImGui::GetIO().MouseDoubleClickTime = 60.0f; });
        button(true);
        if (dragging) {
            float dx = 0, dy = 0;
            if (!isNumber(w[2], dx) || !isNumber(w[3], dy)) return "drag <node> <x> <y>";
            for (int i = 1; i <= 4; ++i) { // from a ruler: to that place
                const float t = static_cast<float>(i) / 4.0f;
                const float tx = ruler > 0 ? m_onPanel[0] + dx * m_onPanel[2] : px + dx * m_onPanel[2], ty = ruler > 0 ? m_onPanel[1] + dy * m_onPanel[2] : py + dy * m_onPanel[2];
                moveTo(px + (tx - px) * t, py + (ty - py) * t);
            }
        }
        button(false);
        if (w[0] == "doubleclick") {
            button(true), button(false);
            onFrame([] { ImGui::GetIO().MouseDoubleClickTime = 0.3f; });
        }
    } else if (w[0] == "interact" && n == 2) m_interact = w[1] == "on";
    else if (w[0] == "wait" && n == 2) rest(static_cast<size_t>(std::clamp(std::atoi(w[1].c_str()), 0, 10000)));
    else if (w[0] == "write" && n == 4 && w[2] == "from") {
        std::string text;
        if (!readText(m_host.assets / pathOf(w[3]), text) || !mkcontract::writeFile(mkcontract::utf8Of(m_host.assets / pathOf(w[1])), text)) return "cannot write " + w[1];
        std::error_code ec; // within the clock's step of the file system the change would go unseen
        const auto file = m_host.assets / pathOf(w[1]);
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file, ec) + std::chrono::seconds(2), ec);
        rest(90); // the Designer looks now and then
    } else if (w[0] == "delete" && n == 2) { // as another program would
        std::error_code ec;
        if (!std::filesystem::remove(m_host.assets / pathOf(w[1]), ec)) return "cannot delete " + w[1];
        rest(90);
    } else if (w[0] == "capture" && n >= 2) { // the window as the last frame left it
        SDL_Surface* shot = SDL_RenderReadPixels(m_renderer, nullptr);
        const bool ok = shot && SDL_SavePNG(shot, after(1).c_str());
        SDL_DestroySurface(shot);
        if (!ok) return std::string("cannot save the picture: ") + SDL_GetError();
    } else if (w[0] == "expect" && n >= 2) {
        const bool no = w[1] == "no";
        const std::string what = no && n > 2 ? w[2] : w[1];
        const size_t at = no ? 3 : 2;
        const auto got = [&](const std::string& now) { return "expected " + after(1) + ", got " + now; };
        if (what == "file") return m_file == after(at) ? "" : got(m_file);
        if (what == "selected") {
            std::string now;
            if (m_hasSelection)
                for (const Path& p : selectedNodes())
                    if (const SourceNode* s = findNode(m_source, p)) now += (now.empty() ? "" : " ") + (s->name.empty() ? s->kind : s->name);
            return (now.empty() ? "none" : now) == after(at) ? "" : got(now);
        }
        if (what == "problems" && no) { // the file reads without an error
            std::string now = m_sourceError;
            if (m_screen != kNoScreen)
                for (const std::string& e : m_ui->info(m_screen).errors) now += (now.empty() ? "" : "; ") + e;
            return now.empty() ? "" : got(now);
        }
        if (what == "warning" && n > at) { // in Problems
            const std::vector<std::string> all = otherWarnings();
            const bool found = std::any_of(all.begin(), all.end(), [&](const std::string& s) { return s.find(after(at)) != std::string::npos; });
            return found != no ? "" : got(all.empty() ? "none" : all.front());
        }
        if (what == "saved" || what == "unsaved") return (m_text == m_savedText && !themeDirty()) == (what == "saved") ? "" : got(what == "saved" ? "unsaved edits" : "none");
        if (what == "text" && n > at) return (m_text.find(after(at)) == std::string::npos) == no ? "" : got("\n" + m_text);
        if (what == "disk" && n > at + 1) {
            std::string text;
            if (!readText(m_host.assets / pathOf(w[at]), text) && !readText(pathOf(m_project) / pathOf(w[at]), text)) return no ? "" : "cannot read " + w[at];
            return (text.find(after(at + 1)) == std::string::npos) == no ? "" : got("\n" + text);
        }
        if (what == "action" && n >= 3) {
            const auto found = std::any_of(m_actions.begin(), m_actions.end(), [&](const std::string& a) { return a.rfind(after(2), 0) == 0; });
            return found ? "" : got(m_actions.empty() ? "none" : m_actions.back());
        }
        if (what == "box" && n == 7) {
            NodeBox box{};
            if (!boxOf(w[2], box)) return "there is no node " + w[2];
            const float have[4] = {box.x, box.y, box.w, box.h};
            for (size_t i = 0; i < 4; ++i)
                if (float want = 0; !isNumber(w[3 + i], want) || std::fabs(want - have[i]) > 1.0f) return got(num(have[0]) + " " + num(have[1]) + " " + num(have[2]) + " " + num(have[3]));
            return "";
        }
        if (what == "hidden" && n == 3) return isHidden(w[2]) ? "" : got("a shown one");
        return "unknown step";
    } else return "unknown step";
    rest(4);
    return "";
}

void App::driveFrame() {
    if (!m_drive || m_drive->done) return;
    Drive& d = *m_drive;
    ImGui::GetIO().KeyRepeatDelay = 60.0f; // a busy machine's frames are long: a pressed key must not count as held
    while (d.frames.empty() && !d.done) {
        if (d.next == d.lines.size()) {
            d.done = true;
            return;
        }
        const std::string line = d.lines[d.next++];
        if (line.empty() || line[0] == '#' || line.rfind("@format", 0) == 0) continue;
        if (const std::string error = driveStep(line); !error.empty()) {
            d.error = "line " + std::to_string(d.next) + ": " + line + "\n  " + error;
            d.done = true;
        }
    }
    if (d.done) return;
    if (d.frames.front()) d.frames.front()();
    d.frames.pop_front();
    ImGui::GetIO().AddMousePosEvent(d.x, d.y);
}

} // namespace mkui::tool
