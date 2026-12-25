// CPU cost of the runtime on made-up screens, without a GPU. Not a test (numbers differ per PC): run it before and after a change.
//   mkui_bench [frames]
// One line per screen: microseconds per frame for update() and render() (median), quads, and heap allocations in a steady frame.
#include "mkui/Ui.h"
#include "mkui/Values.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <string>
#include <vector>

namespace {
size_t allocations = 0;
}
void* operator new(size_t size) {
    ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete" // it is matched: both are the ones above and below
#endif
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

class BenchHost : public mkui::Host {
public:
    std::map<std::string, std::string> files;

    bool readFile(const std::string& path, std::string& out) override {
        const auto it = files.find(path);
        if (it == files.end()) return false;
        out = it->second;
        return true;
    }
    mkui::u64 fileTime(const std::string& path) override { return files.count(path) ? 1 : 0; }
    std::vector<std::string> listFiles(const std::string&, const char* extension) override {
        return std::string(extension) == ".ttf" ? std::vector<std::string>{"Pretendard-Regular.ttf"} : std::vector<std::string>{};
    }
    void log(mkui::LogLevel level, const std::string& message) override {
        if (level != mkui::LogLevel::Info) std::printf("  [log] %s\n", message.c_str());
    }
    const std::string& text(const std::string& key) override { return key; }
    bool decodeImage(const std::string&, mkui::u32& w, mkui::u32& h, std::vector<mkui::u8>& rgba) override {
        w = h = 64;
        rgba.assign(64 * 64 * 4, 255);
        return true;
    }
    void uploadAtlas(mkui::AtlasKind, mkui::u32, mkui::u32, mkui::u32, mkui::u32, const mkui::u8*) override {}
};

using Clock = std::chrono::steady_clock;

double median(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0.0 : v[v.size() / 2];
}

void run(const char* name, const std::string& screen, mkui::ValueModel& vm, int frames, const std::string& font,
         const std::function<void(int)>& change = {}) {
    BenchHost host;
    host.files["fonts/Pretendard-Regular.ttf"] = font;
    host.files["ui/bench.ui"] = screen;
    for (int i = 0; i < 64; ++i) host.files["ui/icon" + std::to_string(i) + ".png"] = "x";
    mkui::System ui(host, mkui::valueBinder());
    const mkui::ScreenId id = ui.open("ui/bench.ui");
    ui.bind(id, vm.model());
    const mkui::Viewport view{0, 0, 1920, 1080};
    mkui::FrameInput in;
    in.mouse = true;
    in.mouseX = 400, in.mouseY = 300;
    for (int i = 0; i < 30; ++i) { // glyphs, buffers and show looks settle
        if (change) change(i);
        ui.update(in, view, 1.0 / 60.0);
        ui.render();
    }
    std::vector<double> update, render;
    size_t steady = 0;
    for (int i = 0; i < frames; ++i) {
        if (change) change(i);
        const size_t before = allocations;
        const auto a = Clock::now();
        ui.update(in, view, 1.0 / 60.0);
        const auto b = Clock::now();
        ui.render();
        const auto c = Clock::now();
        steady = i == 0 ? allocations - before : std::min(steady, allocations - before); // the least: some frames reread file times
        update.push_back(std::chrono::duration<double, std::micro>(b - a).count());
        render.push_back(std::chrono::duration<double, std::micro>(c - b).count());
    }
    const mkui::ScreenInfo info = ui.info(id);
    std::printf("%-22s nodes %6u  update %8.1f us  render %8.1f us  quads %6u  allocations %zu\n", name, info.nodes, median(update), median(render), ui.quadCount(), steady);
    for (const std::string& e : info.errors) std::printf("  [error] %s\n", e.c_str());
}

} // namespace

int main(int argc, char** argv) {
    const int frames = argc > 1 ? std::max(1, std::atoi(argv[1])) : 300;
    std::ifstream file(MKUI_SOURCE_DIR "/third_party/pretendard/Pretendard-Regular.ttf", std::ios::binary);
    const std::string font{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const std::string head = "@format ui 1\n";

    { // a HUD: panels, icons, bars and bound texts, nothing changes
        mkui::ValueModel vm;
        std::string ui = head + "board hud 1920 1080\n";
        for (int i = 0; i < 40; ++i) {
            const std::string n = std::to_string(i);
            vm.set("hp" + n, 0.02f * static_cast<float>(i));
            vm.set("name" + n, "Player " + n);
            ui += "  frame card" + n + "\n    pos " + std::to_string((i % 8) * 230) + " " + std::to_string(i / 8 * 200) +
                  "\n    size 220 180\n    layout column\n    padding 8\n    gap 6\n    fill #10141CCC\n    radius 12\n    shadow 0 4 12 0 #00000080\n"
                  "    button card.open\n    on hover fill #203040FF\n"
                  "    image icon" + n + "\n      size 48 48\n      src ui/icon" + n + ".png\n    end\n"
                  "    text name" + n + "\n      size fill hug\n      content {name" + n + "}\n      fontSize 22\n    end\n"
                  "    frame bar" + n + "\n      size fill 10\n      fill #333333\n      frame value" + n + "\n        size fill 10\n        widthRatio hp" + n +
                  "\n        fill #40C060\n      end\n    end\n  end\n";
        }
        run("hud, steady", ui + "end\n", vm, frames, font);
        run("hud, values change", ui + "end\n", vm, frames, font, [&](int f) {
            for (int i = 0; i < 40; ++i) vm.set("hp" + std::to_string(i), static_cast<float>((f + i) % 100) * 0.01f);
        });
    }
    { // much text that wraps
        mkui::ValueModel vm;
        std::string ui = head + "board text 1920 1080\n  frame page\n    size 1920 1080\n    layout column\n    gap 4\n";
        for (int i = 0; i < 40; ++i)
            ui += "    text line" + std::to_string(i) + "\n      size fill hug\n      fontSize 20\n      content The quick brown fox jumps over the lazy dog, again and again, "
                  "until the text is long enough to wrap in its box. 다람쥐 헌 쳇바퀴에 타고파 {tick}\n    end\n";
        ui += "  end\nend\n";
        vm.set("tick", 0);
        run("text, steady", ui, vm, frames, font);
        run("text, all change", ui, vm, frames, font, [&](int f) { vm.set("tick", f); });
    }
    for (const bool isVirtual : {false, true}) { // a long list in a scroll area
        mkui::ValueModel vm;
        auto& rows = vm.list("rows");
        rows.resize(isVirtual ? 10000 : 1000);
        for (size_t i = 0; i < rows.size(); ++i) rows[i].set("name", "Row " + std::to_string(i));
        const std::string ui = head + "board list 1920 1080\n  frame area\n    pos 100 100\n    size 600 800\n    clip\n    scroll\n    frame rows\n      size fill hug\n      layout column\n      gap 4\n      list rows\n" +
                               (isVirtual ? "      virtual\n" : "") +
                               "      frame row\n        size fill 40\n        fill #222222\n        button row.pick\n        text label\n          size 400 40\n          content {name}\n        end\n      end\n    end\n  end\nend\n";
        run(isVirtual ? "virtual list of 10000" : "list of 1000", ui, vm, frames, font);
    }
    return 0;
}
