// mkui tests without an engine: an in-memory host, no GPU (atlas uploads are dropped).
#include "mkui/Text.h"
#include "mkui/AnimationSource.h"
#include "mkui/Arrange.h"
#include "mkui/Check.h"
#include "mkui/Document.h"
#include "mkui/Draw.h"
#include "mkui/Find.h"
#include "mkui/Flow.h"
#include "mkui/Format.h"
#include "mkui/Host.h"
#include "mkui/Import.h"
#include "mkui/Look.h"
#include "mkui/Merge.h"
#include "mkui/PathEdit.h"
#include "mkui/Pseudo.h"
#include "mkui/Raster.h"
#include "mkui/Source.h"
#include "mkui/ThemeSource.h"
#include "mkui/Ui.h"
#include "mkui/UiTest.h"
#include "mkui/Values.h"
#include "mkui/Vector.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <tuple>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

namespace {

int failures = 0, checks = 0;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL %s\n", what);
    }
}

class MemoryHost : public mkui::Host {
public:
    std::map<std::string, std::string> files;
    int warnings = 0;

    bool readFile(const std::string& path, std::string& out) override {
        auto it = files.find(path);
        if (it == files.end()) return false;
        out = it->second;
        return true;
    }
    mkui::u64 fileTime(const std::string& path) override { return files.count(path) ? 1 : 0; }
    std::vector<std::string> listFiles(const std::string&, const char*) override { return {}; }
    void log(mkui::LogLevel level, const std::string& message) override {
        if (level == mkui::LogLevel::Warn) ++warnings;
        std::printf("  [%s] %s\n", level == mkui::LogLevel::Warn ? "warn" : "info", message.c_str());
    }
    const std::string& text(const std::string& key) override { return key; }
    bool decodeImage(const std::string&, mkui::u32&, mkui::u32&, std::vector<mkui::u8>&) override { return false; }
    void uploadAtlas(mkui::AtlasKind, mkui::u32, mkui::u32, mkui::u32, mkui::u32, const mkui::u8*) override {}
};

class NoBinder : public mkui::Binder {
public:
    bool resolve(const mkui::Model&, const std::string&, mkui::Value&) const override { return false; }
    const char* typeName(const mkui::Model&) const override { return "none"; }
    void format(const mkui::Value&, std::string& out) const override { out.clear(); }
};

const char* kScreen = "# test screen\n"
                      "@format ui 1\n"
                      "board test 1920 1080\n"
                      "  frame panel\n"
                      "    pos 100 100\n"
                      "    size 400 200\n"
                      "    fill #10141CCC\n"
                      "  end\n"
                      "  frame go\n"
                      "    pos 100 400\n"
                      "    size 300 80\n"
                      "    button test.go\n"
                      "    fill #2A3242E6\n"
                      "  end\n"
                      "end\n";

void testDocument() {
    MemoryHost host;
    mkui::Document doc;
    check(mkui::parseDocument(kScreen, "ui/test.ui", doc, host), "parseDocument reads the screen");
    check(doc.nodes.size() == 3, "board + two frames");
    mkui::Document outlined;
    const char* text = "@format ui 1\nboard t 100 100\n  text a\n    content hi\n    outline 2 #272727\n  end\n"
                       "  text b\n    content hi\n    outline 1.5\n    outlineField od\n    outlineColorField oc\n  end\nend\n";
    check(mkui::parseDocument(text, "ui/outline.ui", outlined, host) && outlined.nodes.size() == 3, "outline parses");
    if (outlined.nodes.size() == 3) {
        check(outlined.nodes[1].outline == 2.0f && outlined.nodes[1].hasOutlineColor, "outline width and colour");
        check(outlined.nodes[2].outline == 1.5f && !outlined.nodes[2].hasOutlineColor && outlined.nodes[2].outlineField == "od" &&
                  outlined.nodes[2].outlineColorField == "oc", "outline without colour, and its fields");
    }
}

void testSourceRoundTrip() {
    mkui::Source source;
    std::string error;
    check(mkui::parseSource(kScreen, source, &error), "parseSource reads the screen");
    check(mkui::writeSource(source) == kScreen, "writeSource gives the same text back");
    mkui::SourceNode* panel = mkui::findNode(source, {0});
    check(panel != nullptr, "first child found");
    if (panel) {
        mkui::setProperty(*panel, "size", "500 200");
        std::string value;
        check(mkui::getProperty(*panel, "size", value) && value == "500 200", "setProperty replaces the line");
    }
}

void testSystem() {
    MemoryHost host;
    host.files["ui/test.ui"] = kScreen;
    NoBinder binder;
    mkui::System ui(host, binder);
    mkui::ScreenId screen = ui.open("ui/test.ui");
    check(ui.isOpen(screen), "screen opens");
    mkui::Viewport viewport{0, 0, 960, 540};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const std::vector<mkui::Quad>& quads = ui.render();
    check(quads.size() >= 2, "two frames draw quads");
    bool scaled = false;
    for (const mkui::Quad& q : quads)
        if (q.rect[0] == 50.0f && q.rect[2] == 200.0f) scaled = true;
    check(scaled, "board scales to the viewport (half size)");
    check(ui.info(screen).errors.empty(), "no screen errors");

    check(ui.press(screen, "go"), "press finds the button"); // the action is there until the next update
    bool fired = false;
    for (const mkui::Action& a : ui.actions())
        if (a.name == "test.go") fired = true;
    check(fired, "pressed button fires its action");

    // A steady frame allocates nothing; here only check that it keeps the same output
    size_t count = ui.render().size();
    ui.update(input, viewport, 1.0 / 60.0);
    check(ui.render().size() == count, "steady frame draws the same quads");
}

bool near(float a, float b);

// A finger dragging a scroll area scrolls it and doesn't click the button it started on; a tap still clicks
void testTouchScroll() {
    MemoryHost host;
    host.files["ui/list.ui"] = "@format ui 1\n"
                               "board list 960 540\n"
                               "  frame area\n"
                               "    pos 0 0\n"
                               "    size 400 200\n"
                               "    layout column\n"
                               "    scroll\n"
                               "    frame b0\n"
                               "      size fill 100\n"
                               "      button list.b0\n"
                               "    end\n"
                               "    frame b1\n"
                               "      size fill 100\n"
                               "      button list.b1\n"
                               "    end\n"
                               "    frame b2\n"
                               "      size fill 100\n"
                               "      button list.b2\n"
                               "    end\n"
                               "    frame b3\n"
                               "      size fill 100\n"
                               "      button list.b3\n"
                               "    end\n"
                               "  end\n"
                               "end\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    const mkui::ScreenId screen = ui.open("ui/list.ui");
    const mkui::Viewport viewport{0, 0, 960, 540};
    const auto frame = [&](float y, bool down, bool pressed, bool touch = true) {
        mkui::FrameInput in;
        in.mouse = true;
        in.touch = touch;
        in.mouseX = 50.0f, in.mouseY = y;
        in.mouseDown = down, in.mousePressed = pressed;
        ui.update(in, viewport, 1.0 / 60.0);
        ui.render(); // layout follows the scroll
    };
    const auto fired = [&](const char* name) {
        for (const mkui::Action& a : ui.actions())
            if (a.name == name) return true;
        return false;
    };
    const auto top = [&](const char* node) {
        for (const mkui::NodeBox& b : ui.boxes(screen))
            if (b.name == node) return b.y;
        return 1e9f;
    };
    frame(-1, false, false);
    check(near(top("b0"), 0.0f), "scroll area starts at the top");
    bool any = false;
    frame(150, true, true);
    frame(120, true, false); // 30 up: scrolls
    any |= fired("list.b0");
    frame(60, true, false);
    any |= fired("list.b0");
    for (int i = 0; i < 10; ++i) frame(60, true, false); // rests, so letting go doesn't fling the list
    frame(60, false, false); // released
    any |= fired("list.b0");
    check(!any, "a drag over a button doesn't click it");
    check(near(top("b0"), -90.0f), "the finger moved 90 up, the list follows");
    frame(150, true, true); // a tap on the third button (the list is 90 up: y 150 is inside b2)
    frame(150, false, false);
    check(fired("list.b2"), "a tap still clicks");
    frame(40, true, true);
    frame(300, true, false); // dragging far past the top clamps
    frame(300, false, false);
    check(near(top("b0"), 0.0f), "scrolling clamps at the start");
    frame(190, true, true, false); // a mouse (no touch flag) doesn't drag-scroll
    frame(50, true, false, false);
    frame(50, false, false, false);
    check(near(top("b0"), 0.0f), "without touch a drag doesn't scroll");
}

mkui::Quad shapeQuad(float x, float y, float w, float h, float radius) {
    mkui::Quad q;
    q.rect[0] = x, q.rect[1] = y, q.rect[2] = w, q.rect[3] = h;
    for (float& r : q.radii) r = radius;
    q.color0 = 0xFF0000FFu;
    q.flags = mkui::kQuadShape;
    return q;
}

void bounds(const mkui::DrawList& list, float b[4]) {
    b[0] = b[1] = 1e9f, b[2] = b[3] = -1e9f;
    for (const mkui::DrawVertex& v : list.vertices) {
        b[0] = std::min(b[0], v.x), b[1] = std::min(b[1], v.y);
        b[2] = std::max(b[2], v.x), b[3] = std::max(b[3], v.y);
    }
}

bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

void testTessellate() {
    mkui::DrawList list;
    std::vector<mkui::Quad> quads{shapeQuad(10, 20, 100, 50, 8)};
    mkui::tessellate(quads, list);
    check(list.commands.size() == 1 && list.commands[0].texture == mkui::DrawTexture::None, "one untextured command");
    bool inRange = !list.indices.empty() && list.indices.size() % 3 == 0;
    for (mkui::u32 i : list.indices) inRange = inRange && i < list.vertices.size();
    check(inRange, "indices are triangles inside the vertex list");
    float b[4];
    bounds(list, b);
    check(near(b[0], 9.5f) && near(b[1], 19.5f) && near(b[2], 110.5f) && near(b[3], 70.5f), "shape covers its box plus half a pixel");

    quads[0].rotation = 3.14159265f * 0.5f; // a wide box turned a quarter is tall
    mkui::tessellate(quads, list);
    bounds(list, b);
    check(b[3] - b[1] > b[2] - b[0], "rotation turns the box about its center");

    // same clip and texture share one command; a glyph between them breaks it
    quads = {shapeQuad(0, 0, 10, 10, 0), shapeQuad(20, 0, 10, 10, 2)};
    mkui::tessellate(quads, list);
    check(list.commands.size() == 1, "consecutive shapes share a command");
    mkui::Quad glyph = shapeQuad(40, 0, 8, 12, 0);
    glyph.flags = mkui::kQuadGlyph;
    glyph.uv[2] = glyph.uv[3] = 0.5f;
    quads.insert(quads.begin() + 1, glyph);
    mkui::tessellate(quads, list);
    check(list.commands.size() == 3 && list.commands[1].texture == mkui::DrawTexture::Glyphs && list.commands[1].indexCount == 6,
          "a glyph is its own textured command (two triangles)");
    bool uvSet = false;
    for (const mkui::DrawVertex& v : list.vertices)
        if (v.u == 0.5f && v.v == 0.5f) uvSet = true;
    check(uvSet, "glyph corners carry its atlas rect");

    quads = {shapeQuad(0, 0, 10, 10, 0)};
    quads[0].strokeWidth = 2;
    quads[0].strokeColor = 0xFFFFFFFFu;
    mkui::tessellate(quads, list);
    bool white = false;
    for (const mkui::DrawVertex& v : list.vertices)
        if (v.color == 0xFFFFFFFFu) white = true;
    check(white, "border vertices take the stroke color");

    struct Counting : mkui::DrawBackend {
        size_t indices = 0;
        void drawList(const mkui::DrawList& l) override { indices = l.indices.size(); }
    } backend;
    backend.drawQuads(quads);
    check(backend.indices == list.indices.size(), "DrawBackend tessellates by default");
}

const char* kBoundScreen = "@format ui 1\n"
                           "board hud 1920 1080\n"
                           "  frame bar\n"
                           "    pos 0 0\n"
                           "    size 400 40\n"
                           "    fill #FFFFFFFF\n"
                           "    visible alive\n"
                           "  end\n"
                           "end\n";

void testValueModel() {
    mkui::ValueModel vm;
    vm.set("alive", true);
    vm.set("score", 12);
    vm.child("stats").set("hp", 0.5f);
    auto& rows = vm.list("players");
    rows.resize(2);
    rows[1].set("name", "B");
    const mkui::ValueBinder& binder = mkui::valueBinder();
    mkui::Value v;
    check(binder.resolve(vm.model(), "score", v) && v.kind == mkui::ValueKind::Int && *static_cast<int*>(v.data) == 12, "int value");
    check(binder.resolve(vm.model(), "stats.hp", v) && v.kind == mkui::ValueKind::Float, "nested value");
    check(binder.resolve(vm.model(), "players[1].name", v) && *static_cast<std::string*>(v.data) == "B", "list row value");
    check(binder.resolve(vm.model(), "players", v) && v.kind == mkui::ValueKind::Array && v.count == 2, "list");
    check(!binder.resolve(vm.model(), "missing", v) && !binder.resolve(vm.model(), "players[5].name", v), "missing paths fail");

    MemoryHost host;
    host.files["ui/hud.ui"] = kBoundScreen;
    mkui::System ui(host, binder);
    mkui::ScreenId screen = ui.open("ui/hud.ui");
    ui.bind(screen, vm.model());
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const size_t shown = ui.render().size();
    vm.set("alive", false);
    ui.update(input, viewport, 1.0 / 60.0);
    const size_t hidden = ui.render().size();
    check(shown > hidden, "a bound value hides a node");
    check(ui.info(screen).errors.empty(), "no binding errors");
}

// Images are "W H" text files decoded to blank pixels, so atlas packing can be driven without PNGs
class ImageHost : public MemoryHost {
public:
    int atlasFull = 0;
    bool decodeImage(const std::string& bytes, mkui::u32& w, mkui::u32& h, std::vector<mkui::u8>& pixels) override {
        if (std::sscanf(bytes.c_str(), "%u %u", &w, &h) != 2) return false;
        pixels.assign(static_cast<size_t>(w) * h * 4, 0);
        return true;
    }
    void log(mkui::LogLevel level, const std::string& message) override {
        if (message.find("image atlas full") != std::string::npos) ++atlasFull;
        MemoryHost::log(level, message);
    }
};

std::string imageScreen(const char* name, std::initializer_list<const char*> images) {
    std::string ui = std::string("@format ui 1\nboard ") + name + " 1920 1080\n";
    int i = 0;
    for (const char* path : images) {
        ui += "  image pic" + std::to_string(i) + "\n    pos " + std::to_string(i * 600) + " 0\n    size 500 500\n    src " + path + "\n  end\n";
        ++i;
    }
    return ui + "end\n";
}

std::vector<mkui::Quad> imageQuads(const std::vector<mkui::Quad>& quads) {
    std::vector<mkui::Quad> out;
    for (const mkui::Quad& q : quads)
        if ((q.flags & 0xF) == mkui::kQuadImage) out.push_back(q);
    return out;
}

bool overlap(const mkui::Quad& a, const mkui::Quad& b) { return a.uv[0] < b.uv[2] && b.uv[0] < a.uv[2] && a.uv[1] < b.uv[3] && b.uv[1] < a.uv[3]; }

// A full image atlas gives up the pictures that aren't drawn anymore; one frame that needs more than fits restarts it
void testAtlasRebuild() {
    ImageHost host;
    host.files["ui/big.ui"] = imageScreen("big", {"ui/b.png"});
    host.files["ui/pair.ui"] = imageScreen("pair", {"ui/a.png", "ui/c.png"});
    host.files["ui/b.png"] = "2000 1500";
    host.files["ui/a.png"] = "500 500";
    host.files["ui/c.png"] = "2000 1000";
    host.files["ui/x.png"] = "2000 1500";
    host.files["ui/y.png"] = "2000 1500";
    host.files["ui/huge.ui"] = imageScreen("huge", {"ui/x.png", "ui/y.png"});
    NoBinder binder;
    mkui::System ui(host, binder);
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;

    mkui::ScreenId big = ui.open("ui/big.ui");
    ui.update(input, viewport, 1.0 / 60.0);
    check(imageQuads(ui.render()).size() == 1, "big picture drawn");
    ui.close(big);
    // a.png still fits below b.png (row at 1503: 1500 + a texel of border each side + the 1 px gap), c.png doesn't: b.png, which
    // nothing draws now, makes room, and a.png stays where it is
    mkui::ScreenId pair = ui.open("ui/pair.ui");
    ui.update(input, viewport, 1.0 / 60.0);
    std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(host.atlasFull == 0, "a picture nothing draws makes room without a restart");
    check(quads.size() == 2 && quads[0].uv[1] == 1504.0f / mkui::kAtlasSize && quads[1].uv[1] == 1.0f / mkui::kAtlasSize && !overlap(quads[0], quads[1]),
          "the pictures of the frame keep regions of their own");
    ui.update(input, viewport, 1.0 / 60.0);
    check(imageQuads(ui.render()).size() == 2 && host.atlasFull == 0, "next frame is steady");
    ui.close(pair);

    // Two pictures that can never share the atlas: restart, redraw once, and stop (no endless loop)
    ui.open("ui/huge.ui");
    ui.update(input, viewport, 1.0 / 60.0);
    check(imageQuads(ui.render()).size() == 2 && host.atlasFull == 2, "a working set that can't fit is redrawn only once (one restart a pass)");
}

// Pictures that load beside the game: jobs run when the test says so
class LoadingHost : public ImageHost {
public:
    bool jobs = true;
    int decoded = 0;
    std::vector<std::function<void()>> waiting;
    bool runJob(std::function<void()> job) override { return jobs && (waiting.push_back(std::move(job)), true); }
    bool imageSize(const std::string& path, mkui::u32& w, mkui::u32& h) override { return files.count(path) && std::sscanf(files[path].c_str(), "%u %u", &w, &h) == 2; }
    bool decodeImage(const std::string& bytes, mkui::u32& w, mkui::u32& h, std::vector<mkui::u8>& pixels) override {
        ++decoded;
        return ImageHost::decodeImage(bytes, w, h, pixels);
    }
    void work() {
        for (auto& job : std::exchange(waiting, {})) job();
    }
};

void testImageStreaming() {
    NoBinder binder;
    const mkui::Viewport viewport{0, 0, 1920, 1080};
    const auto images = [&](mkui::System& ui) {
        ui.update({}, viewport, 1.0 / 60.0);
        return imageQuads(ui.render()).size();
    };
    LoadingHost host;
    host.files["ui/pair.ui"] = imageScreen("pair", {"ui/a.png", "ui/b.png"});
    host.files["ui/hug.ui"] = "@format ui 1\nboard hug 1920 1080\n  image pic\n    pos 0 0\n    size hug hug\n    src ui/a.png\n  end\nend\n";
    host.files["ui/big.ui"] = imageScreen("big", {"ui/big.png"});
    host.files["ui/other.ui"] = imageScreen("other", {"ui/big2.png"});
    host.files["ui/none.ui"] = imageScreen("none", {"ui/none.png"});
    host.files["ui/a.png"] = "300 200", host.files["ui/b.png"] = "100 100";
    host.files["ui/big.png"] = host.files["ui/big2.png"] = "2000 1500";
    {
        mkui::System ui(host, binder);
        ui.setImageStreaming(true, 0.0f);
        const mkui::ScreenId pair = ui.open("ui/pair.ui");
        check(host.waiting.size() == 2 && ui.imagesLoading() == 2, "opening a screen asks for its pictures");
        check(images(ui) == 0 && host.decoded == 0 && host.warnings == 0 && ui.info(pair).errors.empty(), "nothing waits for them, and it is no fault");
        host.work();
        check(images(ui) == 1 && images(ui) == 2 && ui.imagesLoading() == 0 && host.decoded == 2, "at least one a frame, no more without a budget");

        ui.close(pair);
        host.files["ui/a.png"] = "300 201";
        ui.open("ui/hug.ui");
        images(ui);
        check(host.decoded == 2, "a picture that is there isn't loaded again");
    }
    { // its place is there before the picture
        LoadingHost h;
        h.files = host.files;
        mkui::System ui(h, binder);
        ui.setImageStreaming(true);
        const mkui::ScreenId hug = ui.open("ui/hug.ui");
        check(images(ui) == 0 && ui.boxes(hug).size() == 2 && ui.boxes(hug)[1].w == 300.0f && ui.boxes(hug)[1].h == 201.0f, "the size of a picture that loads");
        h.work();
        check(images(ui) == 1 && ui.boxes(hug)[1].w == 300.0f, "and nothing moves when it comes");
    }
    { // what is on the screen never goes away for another one, a preload least of all
        LoadingHost h;
        h.files = host.files;
        mkui::System ui(h, binder);
        ui.setImageStreaming(true, 100.0f);
        const mkui::ScreenId big = ui.open("ui/big.ui");
        h.work();
        check(images(ui) == 1, "the first one");
        ui.preloadImage("ui/big2.png");
        h.work();
        for (int i = 0; i < 3; ++i) check(images(ui) == 1, "a preload without room takes nothing away");
        check(ui.imagesLoading() == 0, "and is given up");
        ui.close(big);
        ui.open("ui/other.ui");
        images(ui);
        h.work();
        images(ui);
        check(images(ui) == 1 && h.atlasFull == 0, "then it gets the place");
        ui.open("ui/big.ui");
        for (int i = 0; i < 4; ++i) h.work(), images(ui);
        check(images(ui) == 2 && images(ui) == 2, "more than fits: slow, but all of it is drawn");
    }
    { // several preloads don't push each other out while there is another page
        struct Pages : LoadingHost {
            mkui::u32 atlasPages(mkui::AtlasKind) override { return 2; }
        } h;
        h.files = host.files;
        mkui::System ui(h, binder);
        ui.setImageStreaming(true, 100.0f);
        ui.preloadImage("ui/big.png");
        ui.preloadImage("ui/big2.png");
        h.work();
        images(ui);
        check(ui.imagesLoading() == 1, "two large ones not in the same frame, whatever the budget");
        for (int i = 0; i < 2; ++i) images(ui);
        ui.open("ui/big.ui");
        ui.open("ui/other.ui");
        check(images(ui) == 2 && h.decoded == 2 && ui.imagesLoading() == 0, "both are there when they are drawn");
    }
    { // no threads: one a frame, in render()
        LoadingHost h;
        h.files = host.files;
        h.jobs = false;
        mkui::System ui(h, binder);
        ui.setImageStreaming(true, 0.0f);
        ui.open("ui/pair.ui");
        check(h.decoded == 0 && images(ui) == 1 && h.decoded == 1 && images(ui) == 2, "without jobs one a frame");
        const mkui::ScreenId none = ui.open("ui/none.ui");
        for (int i = 0; i < 3; ++i) images(ui);
        check(h.warnings == 2 && !ui.info(none).errors.empty() && ui.imagesLoading() == 0, "a missing one is told once");
    }
    { // preload without streaming, and a job that comes after the end
        LoadingHost h;
        h.files = host.files;
        {
            mkui::System ui(h, binder);
            ui.preload("ui/pair.ui");
            check(h.waiting.size() == 2, "all a screen names");
            h.waiting.front()();
            h.waiting.erase(h.waiting.begin());
            ui.open("ui/pair.ui");
            check(images(ui) == 2 && h.decoded == 2, "the first frame waits for the rest");
            ui.preloadImage("ui/big.png");
        }
        h.work();
        check(h.decoded == 2, "too late: nothing");
    }
    { // threads
        struct Threads : LoadingHost {
            std::vector<std::thread> threads;
            bool runJob(std::function<void()> job) override { return threads.emplace_back(std::move(job)), true; }
            bool loadImage(const std::string&, mkui::u32& w, mkui::u32& h, std::vector<mkui::u8>& pixels) override {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                return w = h = 64, pixels.assign(64 * 64 * 4, 255), true;
            }
        } h;
        for (int i = 0; i < 40; ++i) h.files["ui/t" + std::to_string(i) + ".png"] = "64 64";
        for (int round = 0; round < 10; ++round) {
            mkui::System ui(h, binder);
            for (int i = 0; i < 40; ++i) ui.preloadImage("ui/t" + std::to_string(i) + ".png");
            for (int i = 0; i < (round == 0 ? 2000 : round) && ui.imagesLoading() > 0; ++i) {
                images(ui);
                if (round == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (round == 0) check(ui.imagesLoading() == 0, "all forty come");
        }
        for (std::thread& t : h.threads) t.join();
    }
}

// A picture from a field: the one before it stays until the next one is there
void testImageFieldStreaming() {
    struct FieldBinder : NoBinder {
        std::string* value = nullptr;
        bool resolve(const mkui::Model&, const std::string&, mkui::Value& out) const override {
            out = {};
            out.kind = mkui::ValueKind::String, out.data = value;
            return true;
        }
    } binder;
    std::string path = "ui/a.png";
    binder.value = &path;
    LoadingHost host;
    host.files["ui/a.png"] = "300 200", host.files["ui/b.png"] = "100 100";
    host.files["ui/f.ui"] = "@format ui 1\nboard f 1920 1080\n  image pic\n    pos 0 0\n    size 100 100\n    src {portrait}\n  end\nend\n";
    mkui::System ui(host, binder);
    ui.setImageStreaming(true);
    const mkui::ScreenId screen = ui.open("ui/f.ui");
    int type = 0;
    ui.bind(screen, {&type, &type});
    const auto draw = [&] {
        ui.update({}, {0, 0, 1920, 1080}, 1.0 / 60.0);
        return imageQuads(ui.render());
    };
    check(draw().empty(), "nothing before the first one");
    host.work();
    const std::vector<mkui::Quad> a = draw();
    path = "ui/b.png";
    const std::vector<mkui::Quad> still = draw();
    host.work();
    const std::vector<mkui::Quad> b = draw();
    check(a.size() == 1 && still.size() == 1 && still[0].uv[0] == a[0].uv[0] && still[0].uv[2] == a[0].uv[2], "the old one stays");
    check(b.size() == 1 && (b[0].uv[0] != a[0].uv[0] || b[0].uv[1] != a[0].uv[1]), "until the new one is there");
}

// A host with a real font that keeps what is uploaded, to look at the drawn letters
class FontHost : public MemoryHost {
public:
    static constexpr size_t kPage = static_cast<size_t>(mkui::kAtlasSize) * mkui::kAtlasSize;
    mkui::AtlasPixels atlas;
    std::vector<mkui::u8> glyphs, images;
    bool layers = false;
    explicit FontHost(mkui::u32 pages = 1) : glyphs(kPage * pages), images(kPage * pages * 4) {
        atlas.glyphPages = atlas.imagePages = pages;
        std::ifstream file(MKUI_SOURCE_DIR "/third_party/pretendard/Pretendard-Regular.ttf", std::ios::binary);
        files["fonts/a.ttf"] = std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        atlas.glyphs = glyphs.data();
        atlas.images = images.data();
    }
    std::vector<std::string> listFiles(const std::string&, const char* extension) override {
        return std::string(extension) == ".ttf" ? fontFiles : std::vector<std::string>{};
    }
    std::vector<std::string> fontFiles{"a.ttf"};
    bool decodeImage(const std::string& bytes, mkui::u32& w, mkui::u32& h, std::vector<mkui::u8>& pixels) override { // "W H gray"
        unsigned gray = 255;
        if (std::sscanf(bytes.c_str(), "%u %u %u", &w, &h, &gray) < 2) return false;
        pixels.assign(static_cast<size_t>(w) * h * 4, static_cast<mkui::u8>(gray));
        for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
        return true;
    }
    mkui::u32 atlasPages(mkui::AtlasKind) override { return atlas.glyphPages; }
    bool drawsLayers() override { return layers; }
    void uploadAtlas(mkui::AtlasKind kind, mkui::u32 x, mkui::u32 y, mkui::u32 w, mkui::u32 h, const mkui::u8* pixels) override {
        const size_t page = x / mkui::kAtlasSize;
        x %= mkui::kAtlasSize;
        const size_t bytes = kind == mkui::AtlasKind::Glyphs ? 1 : 4;
        mkui::u8* to = kind == mkui::AtlasKind::Glyphs ? glyphs.data() : images.data();
        for (size_t row = 0; row < h; ++row)
            std::copy(pixels + row * w * bytes, pixels + (row + 1) * w * bytes, to + (page * kPage + (y + row) * mkui::kAtlasSize + x) * bytes);
    }
};

mkui::Canvas drawn(mkui::System& ui, const FontHost& host, mkui::u32 w, mkui::u32 h, mkui::u32 behind = 0) {
    ui.update({}, {0, 0, static_cast<mkui::f32>(w), static_cast<mkui::f32>(h)}, 1.0 / 60.0);
    mkui::Canvas canvas;
    canvas.clear(w, h, behind);
    mkui::drawQuads(ui.render(), host.atlas, canvas);
    return canvas;
}

// What one frame needs more than a page holds goes on another one where the host takes several
void testAtlasPages() {
    FontHost host(3);
    host.files["ui/a.png"] = "2000 1500 40", host.files["ui/b.png"] = "2000 1500 120", host.files["ui/c.png"] = "2000 1500 200", host.files["ui/d.png"] = "2000 1500 250";
    host.files["ui/three.ui"] = imageScreen("three", {"ui/a.png", "ui/b.png", "ui/c.png"});
    host.files["ui/four.ui"] = imageScreen("four", {"ui/a.png", "ui/b.png", "ui/c.png", "ui/d.png"});
    host.files["ui/last.ui"] = imageScreen("last", {"ui/d.png"});
    NoBinder binder;
    mkui::System ui(host, binder);
    mkui::ScreenId screen = ui.open("ui/three.ui");
    mkui::Canvas canvas = drawn(ui, host, 1920, 1080);
    check(ui.stats().imagePages == 3 && ui.stats().atlasRestarts == 1 && host.warnings == 0, "three pictures that fill a page each take three pages"); // 1: the host's own start
    check(canvas.at(250, 250)[0] == 40 && canvas.at(850, 250)[0] == 120 && canvas.at(1450, 250)[0] == 200, "each is drawn from its page");
    std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(quads.size() == 3 && mkui::atlasPage(quads[0]) == 0 && mkui::atlasPage(quads[1]) == 1 && mkui::atlasPage(quads[2]) == 2 && quads[2].uv[0] > 2.0f && quads[2].uv[2] < 3.0f,
          "the whole part of u is the page");
    mkui::DrawList list;
    mkui::tessellate(quads, list);
    check(list.commands.size() == 3 && list.commands[2].page == 2 && list.vertices.back().u < 1.0f, "a page has its own draw command, with plain coordinates");
    ui.close(screen);
    screen = ui.open("ui/last.ui");
    canvas = drawn(ui, host, 1920, 1080);
    check(canvas.at(250, 250)[0] == 250 && ui.stats().imagePages == 3 && host.warnings == 0, "a picture nothing draws makes room before there would be a fourth page");
    ui.close(screen);
    ui.open("ui/four.ui");
    drawn(ui, host, 1920, 1080);
    check(host.warnings == 2, "more than all the pages hold in one frame starts the atlas over, once a pass");
}

// Letters larger than they are baked for get a picture of their own size, with room for what is drawn around them
void testLargeText() {
    FontHost host(4);
    const auto screen = [](const std::string& lines) { return "@format ui 1\nboard t 1200 500\n  text a\n    pos 0 0\n    size 1200 500\n    fontSize 300\n    color #FFFFFF\n    content HE\n" + lines + "  end\nend\n"; };
    host.files["ui/plain.ui"] = screen("");
    host.files["ui/outline.ui"] = screen("    outline 12 #FF0000\n");
    host.files["ui/small.ui"] = "@format ui 1\nboard t 1200 500\n  text a\n    size 1200 500\n    fontSize 60\n    content HE\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    mkui::ScreenId open = ui.open("ui/plain.ui");
    mkui::Canvas canvas = drawn(ui, host, 1200, 500);
    const mkui::Quad h = ui.render()[0];
    check((h.uv[2] - h.uv[0]) * mkui::kAtlasSize > 150.0f && h.sdfScale < 20.0f, "a letter of 300 pixels is baked at about its size");
    // The left stem's top corner: square, where a picture of 40 pixels an em rounds it off
    int left = 1200, top = 500;
    for (int y = 0; y < 500; ++y)
        for (int x = 0; x < 150; ++x)
            if (canvas.at(static_cast<mkui::u32>(x), static_cast<mkui::u32>(y))[3] > 200) left = std::min(left, x), top = std::min(top, y);
    check(canvas.at(static_cast<mkui::u32>(left), static_cast<mkui::u32>(top))[3] > 128, "its corners are square");
    ui.close(open);
    open = ui.open("ui/outline.ui");
    canvas = drawn(ui, host, 1200, 500);
    const mkui::u8* p = canvas.at(static_cast<mkui::u32>(left - 9), static_cast<mkui::u32>(top + 60));
    const mkui::u8* out = canvas.at(static_cast<mkui::u32>(left - 15), static_cast<mkui::u32>(top + 60));
    check(p[0] == 255 && p[1] < 10 && p[3] == 255 && out[3] == 0, "an outline has all of its width around a large letter");
    ui.close(open);
    ui.open("ui/small.ui");
    drawn(ui, host, 1200, 500);
    check((ui.render()[0].uv[2] - ui.render()[0].uv[0]) * mkui::kAtlasSize < 60.0f, "smaller letters use the one picture for all sizes");

    // A page full of large letters: some are drawn from smaller pictures, nothing starts over
    FontHost one;
    std::string many;
    for (int i = 0; i < 60; ++i) many += static_cast<char>('A' + i % 58 + (i >= 26 && i < 32 ? 40 : 0));
    one.files["ui/many.ui"] = "@format ui 1\nboard t 4000 3000\n  text a\n    size 4000 3000\n    fontSize 400\n    wrap syllable\n    content " + many + "\n  end\nend\n";
    mkui::System crowded(one, binder);
    crowded.open("ui/many.ui");
    drawn(crowded, one, 4000, 3000);
    check(crowded.stats().quads > 40 && one.warnings == 0, "large letters never push the atlas over");
}

// "blur": the node and what is in it as one picture, cut by what cuts the node
void testLayerBlur() {
    FontHost host;
    host.files["ui/b.ui"] = "@format ui 1\nboard t 200 200\n  frame cut\n    pos 0 0\n    size 100 200\n    clip\n    frame soft\n      pos 60 60\n      size 80 80\n      fill #FF0000\n      blur 12\n"
                            "      on hover blur 0\n      frame in\n        pos 20 20\n        size 40 40\n        fill #00FF00\n      end\n    end\n  end\nend\n";
    NoBinder binder;
    {
        mkui::System sharp(host, binder);
        sharp.open("ui/b.ui");
        check(drawn(sharp, host, 200, 200).at(61, 61)[3] == 255, "a host that knows no layers gets the node sharp");
        for (const mkui::Quad& q : sharp.render()) check((q.flags & mkui::kQuadKinds) != mkui::kQuadLayer, "and no layer");
    }
    host.layers = true;
    mkui::System ui(host, binder);
    ui.open("ui/b.ui");
    const mkui::Canvas canvas = drawn(ui, host, 200, 200, mkui::rgba(0, 0, 255, 255));
    const std::vector<mkui::Quad>& quads = ui.render();
    check(quads.size() == 4 && (quads[0].flags & mkui::kQuadKinds) == mkui::kQuadLayer && !(quads[0].flags & mkui::kQuadLayerEnd) && (quads[3].flags & mkui::kQuadLayerEnd) && quads[3].softness == 12.0f,
          "its quads lie between a layer's start and end");
    check(quads.size() == 4 && quads[3].clip[2] == 100.0f && quads[1].clip[2] > 1000.0f && quads[3].rect[0] <= 48.0f && quads[3].rect[0] + quads[3].rect[2] >= 152.0f, "the end has the clip, and reaches as far as the blur");
    const mkui::u8 *edge = canvas.at(60, 100), *far = canvas.at(40, 100), *cut = canvas.at(101, 100), *inner = canvas.at(80, 90);
    check(edge[0] > 100 && edge[0] < 150 && edge[2] > 100 && edge[2] < 150, "half of it at the edge");
    check(far[0] == 0 && far[2] == 255 && cut[0] == 0 && cut[2] == 255, "nothing beyond the radius, nor outside the clip");
    check(inner[0] > 60 && inner[1] > 60 && inner[2] < 5, "what is in it is blurred with it");
    mkui::Document doc;
    check(!mkui::parseDocument("@format ui 1\nboard t 10 10\n  frame a\n    blur -1\n  end\nend\n", "ui/x.ui", doc, host) || !doc.errors.empty(), "a blur needs a radius");
}

// More letters than the glyph atlas holds, some at a time: the ones not drawn for long make room, and a text that comes back shows
// its own letters again though it isn't shaped again
void testGlyphEviction() {
    const auto letters = [](int page) {
        std::string out;
        for (int i = 0; i < 300; ++i) {
            const int cp = 0xAC00 + (page * 300 + i) % 11172;
            out += static_cast<char>(0xE0 | (cp >> 12)), out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)), out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        return out;
    };
    constexpr int kPages = 16; // 4800 letters
    std::string text = "@format ui 1\nboard t 640 640\n";
    mkui::ValueModel vm;
    for (int p = 0; p < kPages; ++p) {
        const std::string n = std::to_string(p);
        text += "  text p" + n + "\n    size 640 640\n    fontSize 28\n    visible show" + n + "\n    content " + letters(p) + "\n  end\n";
        vm.set("show" + n, false);
    }
    FontHost host;
    host.files["ui/t.ui"] = text + "end\n";
    const mkui::Viewport view{0, 0, 640, 640};
    const auto draw = [&](mkui::System& ui, const FontHost& from, int page) {
        for (int p = 0; p < kPages; ++p) vm.set("show" + std::to_string(p), p == page);
        ui.update({}, view, 1.0 / 60.0);
        mkui::Canvas canvas;
        canvas.clear(640, 640);
        mkui::drawQuads(ui.render(), from.atlas, canvas);
        return canvas;
    };
    mkui::System ui(host, mkui::valueBinder());
    ui.bind(ui.open("ui/t.ui"), vm.model());
    for (int p = 0; p < kPages; ++p) draw(ui, host, p);
    check(host.warnings == 0, "letters not drawn for long make room without a restart");
    for (const int page : {0, 7, kPages - 1}) {
        FontHost freshHost;
        freshHost.files["ui/t.ui"] = host.files["ui/t.ui"];
        mkui::System fresh(freshHost, mkui::valueBinder());
        fresh.bind(fresh.open("ui/t.ui"), vm.model());
        const mkui::Canvas want = draw(fresh, freshHost, page), got = draw(ui, host, page);
        size_t inked = 0;
        int most = 0; // the regions lie elsewhere in the atlas, so sampling rounds a little differently
        for (size_t i = 0; i < want.pixels.size(); ++i) {
            inked += want.pixels[i] != 0;
            most = std::max(most, std::abs(want.pixels[i] - got.pixels[i]));
        }
        check(inked > 10000 && most <= 2, "a page that comes back looks as in a new atlas");
    }
}

} // namespace

// The Penpot plugin converter's expected files (penpot-plugin/test/expected, made by node --test) parse without errors
void testPenpotExpected() {
    auto read = [](const char* name, std::string& out) {
        std::ifstream in(std::string(MKUI_SOURCE_DIR) + "/penpot-plugin/test/expected/" + name, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return static_cast<bool>(in);
    };
    std::string theme, pause;
    check(read("theme.ui", theme) && theme.rfind("# MealKit UI exported from Penpot", 0) == 0 && theme.find("color accent #FFC83D") != std::string::npos,
          "expected theme.ui is in theme format");
    check(read("pause.ui", pause), "expected pause.ui read");
    mkui::Theme t;
    t.colors.emplace_back("accent", 0xFF3DC8FFu);
    MemoryHost host;
    mkui::Document doc;
    const bool ok = mkui::parseDocument(pause, "ui/pause.ui", doc, host, &t);
    for (const std::string& e : doc.errors) std::printf("  %s\n", e.c_str());
    check(ok && doc.exported && doc.navigation && doc.firstFocus == "resume" && doc.nodes.size() == 12 && doc.nodes[0].id == "id-pause",
          "expected pause.ui parses as an exported screen");
}

// A bad line names the file and line, and says what to use instead
void testLoadWarnings() {
    MemoryHost host;
    mkui::Document doc;
    const std::string text = "@format ui 1\nboard Main 100 100\n  frame Box\n    pading 4\n    size 10\n  end\nend\n";
    check(!mkui::parseDocument(text, "ui/typo.ui", doc, host), "a typo is an error");
    bool hint = false, got = false;
    for (const std::string& e : doc.errors) {
        hint |= e.find("ui/typo.ui(4): unknown property 'pading'; did you mean 'padding'?") != std::string::npos;
        got |= e.find("ui/typo.ui(5): bad 'size'") != std::string::npos && e.find("(got \"size 10\")") != std::string::npos;
    }
    check(hint, "unknown property suggests the closest keyword");
    check(got, "a bad value shows the line it got");
}

// <img:path> inside text: one picture quad per tag, one em tall and as wide as its aspect ratio, wrapping with the words
void testInlineImage() {
    ImageHost host;
    host.files["ui/burn.png"] = "60 30"; // 2:1
    host.files["ui/inline.ui"] = "@format ui 1\nboard inline 1920 1080\n  text line\n    pos 0 0\n    size 1000 100\n"
                                 "    fontSize 20\n    content a<img:ui/burn.png>b <img:ui/burn.png>\n  end\n"
                                 "  text missing\n    pos 0 200\n    size 1000 100\n    content <img:ui/none.png>\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    mkui::ScreenId screen = ui.open("ui/inline.ui");
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(quads.size() == 2, "two inline pictures drawn (the missing one draws nothing)");
    check(quads.size() == 2 && near(quads[0].rect[3], 20.0f) && near(quads[0].rect[2], 40.0f), "inline picture is one em tall, 2:1 wide");
    // No fonts in these tests (letters take no room): the second picture starts where the first ends
    check(quads.size() == 2 && near(quads[1].rect[0], quads[0].rect[0] + 40.0f), "the second picture follows the first");
    bool reported = false;
    for (const std::string& e : ui.info(screen).errors) reported |= e.find("ui/none.png") != std::string::npos;
    check(reported, "a missing inline picture is reported");
}

void testSqueeze() {
    ImageHost host;
    host.files["ui/burn.png"] = "60 30"; // 2:1, one em tall = 40 wide at fontSize 20
    // Five pictures (200 wide) in a 100 wide box: squeezed to half; the same line unsqueezed overflows; a short line stays
    host.files["ui/squeeze.ui"] = "@format ui 1\nboard squeeze 1920 1080\n"
                                  "  text wide\n    pos 10 0\n    size 100 40\n    fontSize 20\n    wrap none\n    squeeze\n    textAlign center\n"
                                  "    content <img:ui/burn.png><img:ui/burn.png><img:ui/burn.png><img:ui/burn.png><img:ui/burn.png>\n  end\n"
                                  "  text plain\n    pos 10 100\n    size 100 40\n    fontSize 20\n    wrap none\n"
                                  "    content <img:ui/burn.png><img:ui/burn.png><img:ui/burn.png><img:ui/burn.png><img:ui/burn.png>\n  end\n"
                                  "  text short\n    pos 10 200\n    size 100 40\n    fontSize 20\n    squeeze\n    textAlign center\n"
                                  "    content <img:ui/burn.png>\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    ui.open("ui/squeeze.ui");
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(quads.size() == 11, "squeeze: all pictures drawn");
    if (quads.size() != 11) return;
    check(near(quads[0].rect[0], 10.0f) && near(quads[0].rect[2], 20.0f), "squeeze: a wide line starts at the box and is half as wide");
    check(near(quads[4].rect[0] + quads[4].rect[2], 110.0f), "squeeze: the squeezed line ends at the box's right edge");
    check(near(quads[5].rect[2], 40.0f) && near(quads[9].rect[0], 170.0f), "no squeeze: the same line runs past the box");
    check(near(quads[10].rect[2], 40.0f) && near(quads[10].rect[0], 40.0f), "squeeze: a line that fits keeps its size and alignment");
}

void testSqueezeField() {
    ImageHost host;
    host.files["ui/burn.png"] = "60 30"; // one em tall = 40 wide at fontSize 20
    // Two pictures (80 wide) at half width, centred in a 100 wide box; four (160) at half still overflow 60 wide and squeeze fits them
    host.files["ui/narrow.ui"] = "@format ui 1\nboard narrow 1920 1080\n"
                                 "  text centred\n    pos 10 0\n    size 100 40\n    fontSize 20\n    wrap none\n    squeezeField n\n    textAlign center\n"
                                 "    content <img:ui/burn.png><img:ui/burn.png>\n  end\n"
                                 "  text fitted\n    pos 10 100\n    size 60 40\n    fontSize 20\n    wrap none\n    squeeze\n    squeezeField n\n"
                                 "    content <img:ui/burn.png><img:ui/burn.png><img:ui/burn.png><img:ui/burn.png>\n  end\nend\n";
    mkui::ValueModel vm;
    vm.set("n", 0.5f);
    mkui::System ui(host, mkui::valueBinder());
    ui.bind(ui.open("ui/narrow.ui"), vm.model());
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(quads.size() == 6, "squeezeField: all pictures drawn");
    if (quads.size() != 6) return;
    check(near(quads[0].rect[2], 20.0f) && near(quads[0].rect[0], 40.0f), "squeezeField: half as wide, the narrowed line centred");
    check(near(quads[2].rect[0], 10.0f) && near(quads[5].rect[0] + quads[5].rect[2], 70.0f), "squeezeField + squeeze: still too wide, fills the box");
}

void testSkew() {
    ImageHost host;
    host.files["ui/burn.png"] = "60 30";
    // The same picture with and without skew: slanted, it carries the shear and moves right (its centre is above the baseline)
    host.files["ui/skew.ui"] = "@format ui 1\nboard skew 1920 1080\n"
                               "  text plain\n    pos 10 0\n    size 100 40\n    fontSize 20\n    wrap none\n    content <img:ui/burn.png>\n  end\n"
                               "  text slanted\n    pos 10 100\n    size 100 40\n    fontSize 20\n    wrap none\n    skew 10\n    content <img:ui/burn.png>\n  end\n"
                               "  text field\n    pos 10 200\n    size 100 40\n    fontSize 20\n    wrap none\n    skewField k\n    content <img:ui/burn.png>\n  end\nend\n";
    mkui::ValueModel vm;
    vm.set("k", -10.0f);
    mkui::System ui(host, mkui::valueBinder());
    ui.bind(ui.open("ui/skew.ui"), vm.model());
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(quads.size() == 3, "skew: all pictures drawn");
    if (quads.size() != 3) return;
    check(mkui::quadShear(quads[0].flags) == 0.0f, "skew: none by default");
    check(near(mkui::quadShear(quads[1].flags), 0.1763f) && quads[1].rect[0] > quads[0].rect[0], "skew 10: sheared, leaning right about the baseline");
    check(near(mkui::quadShear(quads[2].flags), -0.1763f) && quads[2].rect[0] < quads[0].rect[0], "skewField -10: leaning left");
    check((quads[1].flags & 0xF) == mkui::kQuadImage, "skew: the kind bits are kept");
    mkui::DrawList list;
    mkui::tessellate(&quads[1], 1, list);
    float topX = 1e9f, bottomX = 1e9f, topY = 1e9f, bottomY = -1e9f;
    for (const mkui::DrawVertex& v : list.vertices) topY = std::min(topY, v.y), bottomY = std::max(bottomY, v.y);
    for (const mkui::DrawVertex& v : list.vertices) {
        if (near(v.y, topY)) topX = std::min(topX, v.x);
        if (near(v.y, bottomY)) bottomX = std::min(bottomX, v.x);
    }
    check(topX > bottomX, "skew: tessellated tops lean right");
}

// gradientField: one piece per stop interval inside the picture, each tinted from its left stop colour to its right one
// (color0 → strokeColor with kQuadLinear), the tint multiplied in; stops outside 0..1 give the colour at the edge
void testImageGradient() {
    ImageHost host;
    host.files["ui/band.png"] = "100 10";
    host.files["ui/gradient.ui"] = "@format ui 1\nboard gradient 1920 1080\n"
                                   "  image band\n    pos 0 0\n    size hug hug\n    src ui/band.png\n    gradientField g\n  end\n"
                                   "  image tinted\n    pos 0 100\n    size hug hug\n    src ui/band.png\n    tint #808080\n    gradientField h\n  end\nend\n";
    mkui::ValueModel vm;
    vm.set("g", std::string("1 #0000ff 0 #ff0000 0.5 #00ff0080"));  // out of order: sorted by position
    vm.set("h", std::string("-1 #000000 1 #ffffff"));                // starts outside the picture: half grey at its left edge
    mkui::System ui(host, mkui::valueBinder());
    const mkui::ScreenId screen = ui.open("ui/gradient.ui");
    ui.bind(screen, vm.model());
    mkui::Viewport viewport{0, 0, 1920, 1080};
    mkui::FrameInput input;
    ui.update(input, viewport, 1.0 / 60.0);
    const std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(quads.size() == 3, "gradientField: one piece per stop interval (two for three stops, one for two)");
    if (quads.size() != 3) return;
    check(near(quads[0].rect[0], 0.0f) && near(quads[0].rect[2], 50.0f) && near(quads[1].rect[0], 50.0f) && near(quads[1].rect[2], 50.0f),
          "gradientField: pieces split at the stop positions");
    check(near(quads[1].uv[0], quads[0].uv[2]) && quads[0].uv[2] > quads[0].uv[0], "gradientField: the picture is split, not repeated");
    check((quads[0].flags & 0xF) == mkui::kQuadImage && (quads[0].flags & mkui::kQuadLinear) != 0, "gradientField: linear image quads");
    check(quads[0].color0 == mkui::rgba(255, 0, 0, 255) && quads[0].strokeColor == mkui::rgba(0, 255, 0, 128) &&
              quads[1].color0 == mkui::rgba(0, 255, 0, 128) && quads[1].strokeColor == mkui::rgba(0, 0, 255, 255),
          "gradientField: each piece runs between its stops' colours");
    check(quads[2].color0 == mkui::rgba(64, 64, 64, 255) && quads[2].strokeColor == mkui::rgba(128, 128, 128, 255),
          "gradientField: edge colours interpolated from stops outside the picture, times the tint");
    mkui::DrawList list;
    mkui::tessellate(&quads[0], 1, list);
    bool redLeft = false, greenRight = false;
    for (const mkui::DrawVertex& v : list.vertices) {
        redLeft |= near(v.x, 0.0f) && (v.color & 0xFF) == 255;
        greenRight |= near(v.x, 50.0f) && ((v.color >> 8) & 0xFF) == 255;
    }
    check(redLeft && greenRight, "gradientField: tessellated vertices carry the gradient");
    check(ui.info(screen).errors.empty(), "gradientField: no binding errors");
}

void testParams() {
    MemoryHost host;
    host.files["ui/components/slider.ui"] = "@format ui 1\nparam field value01\nparam min 0\nparam max 1\nparam color #3B6FE0\nparam label\n"
                                            "board slider 320 28\n  size 320 28\n  fill #FFFFFF26\n  slider @field @min @max 0.01\n"
                                            "  frame sliderFill\n    size fill fill\n    widthRatio @field\n    fill @color\n  end\n"
                                            "  text caption\n    content @label\n  end\nend\n";
    host.files["ui/p.ui"] = "@format ui 1\nboard t 400 100\n"
                            "  use vol ui/components/slider.ui\n    # a comment between\n    with field volume\n\n    with color #E0A23B\n    with label Sound level\n  end\n"
                            "  use other ui/components/slider.ui\n    with label Other\n    with max 10\n  end\nend\n";
    mkui::Document doc;
    check(mkui::loadDocument("ui/p.ui", doc, host, nullptr) && doc.errors.empty(), "param: a screen with two uses loads");
    if (doc.nodes.size() == 7) {
        const mkui::Node& vol = doc.nodes[1];
        check(vol.widget == mkui::WidgetKind::Slider && vol.field == "volume" && vol.sliderMin == 0 && vol.sliderMax == 1, "param: with gives the value, a default fills the rest");
        check(doc.nodes[2].widthRatioField == "volume" && doc.nodes[2].visual.fill.c0.rgba == mkui::rgba(0xE0, 0xA2, 0x3B, 255), "param: used in a child, a color too");
        check(doc.nodes[3].textContent == "Sound level", "param: a value of several words");
        const mkui::Node& other = doc.nodes[4];
        check(other.field == "value01" && other.sliderMax == 10 && doc.nodes[5].visual.fill.c0.rgba == mkui::rgba(0x3B, 0x6F, 0xE0, 255), "param: the second use is independent");
    } else {
        check(false, "param: seven nodes expected");
    }

    mkui::Document alone;
    check(mkui::loadDocument("ui/components/slider.ui", alone, host, nullptr) && alone.errors.empty() && alone.params.size() == 5 &&
              alone.nodes[0].field == "value01" && alone.nodes.size() == 3 && alone.nodes[2].textContent == "label",
          "param: a component opened by itself shows defaults and shows a required one by its name");
    check(alone.params[4].required && !alone.params[0].required && alone.params[0].value == "value01", "param: the document lists them");

    auto reports = [&](const char* source, const char* expected) {
        host.files["ui/bad.ui"] = source;
        mkui::Document bad;
        const bool ok = mkui::loadDocument("ui/bad.ui", bad, host, nullptr);
        for (const std::string& e : bad.errors)
            if (!ok && e.find(expected) != std::string::npos) return true;
        for (const std::string& e : bad.errors) std::printf("  got: %s\n", e.c_str());
        return false;
    };
    check(reports("board t 1 1\n  use a ui/components/slider.ui\n  end\nend\n", "param 'label' needs a value"), "param: a required one without with");
    check(reports("board t 1 1\n  use a ui/components/slider.ui\n    with label x\n    with nope 1\n  end\nend\n", "has no param 'nope'"), "param: a with that names no param");
    check(reports("board t 1 1\n  with label x\nend\n", "with goes right after"), "param: with outside a use");
    check(reports("board t 1 1\n  use a ui/components/slider.ui\n    with label\n  end\nend\n", "with <param> <value>"), "param: a with without a value");
    host.files["ui/components/typo.ui"] = "@format ui 1\nparam a 1\nboard x 1 1\n  size @b @a\nend\n";
    check(reports("board t 1 1\n  use a ui/components/typo.ui\n  end\nend\n", "unknown parameter @b"), "param: an @name that is not declared");
    check(reports("board t 1 1\nend\nparam late 1\n", "above the board"), "param: below the board");
    check(reports("param a 1\nparam a 2\nboard t 1 1\nend\n", "declared twice"), "param: declared twice");
}

void testBindingConversions() {
    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\nmap rank 1 Gold\nmap rank 2 Silver\nmap rank * Other\nmap mode ranked Ranked match\n";
    mkui::Theme theme;
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty() && theme.maps.size() == 4 && theme.maps[3].result == "Ranked match", "map: lines load");
    host.files["ui/theme.ui"] += "map rank 1 Again\nmap x\n";
    errors.clear();
    mkui::loadTheme(theme, host, &errors);
    check(errors.size() == 2, "map: a repeated value and a short line are reported");
    host.files["ui/theme.ui"] = "@format ui 1\nmap rank 1 Gold\nmap rank 2 Silver\nmap rank * Other\nmap mode ranked Ranked match\n";

    host.files["ui/b.ui"] = "@format ui 1\nboard t 400 400\n"
                            "  text a\n    pos 0 0\n    content Rank {rank:map rank}\n  end\n"
                            "  text b\n    pos 0 50\n    content {mode:map mode}\n  end\n"
                            "  text c\n    pos 0 100\n    content {nothing|none yet}/{score|0}\n  end\n"
                            "  text d\n    pos 0 150\n    content {rank:map nope}\n  end\n"
                            "  frame bar\n    pos 0 200\n    size 100 10\n    fill #FFFFFF\n    widthRatio hp range 50 150\n    opacityField fade range 0 4\n  end\n"
                            "end\n";
    mkui::ValueModel vm;
    vm.set("rank", 2);
    vm.set("mode", "ranked");
    vm.set("score", 7);
    vm.set("hp", 100.0f);
    vm.set("fade", 2.0f);
    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 400, 400};
    mkui::FrameInput input;
    const mkui::ScreenId screen = ui.open("ui/b.ui");
    ui.bind(screen, vm.model());
    ui.update(input, viewport, 0.0);
    const std::vector<mkui::Quad>& quads = ui.render();
    check(ui.textOf(screen, "a") == "Rank Silver", "map: an entry of the value");
    check(ui.textOf(screen, "b") == "Ranked match", "map: a word value");
    check(ui.textOf(screen, "c") == "none yet/7", "fallback: used for a missing field only");
    vm.set("rank", 9);
    ui.update(input, viewport, 0.0);
    ui.render();
    check(ui.textOf(screen, "a") == "Rank Other", "map: the * entry holds any other value");
    check(ui.textOf(screen, "d") == "9", "map: an unknown map shows the value");
    bool halfWidth = false, halfOpacity = false;
    for (const mkui::Quad& q : quads)
        if (near(q.rect[3], 10.0f)) {
            halfWidth = near(q.rect[2], 50.0f);
            halfOpacity = ((q.color0 >> 24) & 0xFF) >= 126 && ((q.color0 >> 24) & 0xFF) <= 129;
        }
    check(halfWidth && halfOpacity, "range: a field is mapped from its range to 0..1");
    const mkui::ScreenInfo info = ui.info(screen);
    bool unknownMapReported = false;
    for (const std::string& e : info.errors) unknownMapReported |= e.find("no map 'nope'") != std::string::npos;
    check(unknownMapReported, "map: an unknown map is reported");

    mkui::Document d;
    auto bad = [&](const char* line) {
        mkui::Document doc;
        return !mkui::parseDocument(std::string("board t 1 1\n  frame a\n    ") + line + "\n  end\nend\n", "ui/bad.ui", doc, host, &theme);
    };
    check(bad("widthRatio hp range 1") && bad("widthRatio hp range 5 5") && bad("opacityField hp scale 0 1") && bad("opacityField hp range a b"), "range: bad lines are reported");
}

// A held slider fires only when its value changes: most steps aren't exact in a float field
void testSliderHeld() {
    MemoryHost host;
    host.files["ui/s.ui"] = "@format ui 1\nboard s 400 300\n  frame vol\n    pos 0 0\n    size 200 20\n    slider volume 0 1 0.05 slide\n  end\nend\n";
    mkui::ValueModel vm;
    vm.set("volume", 1.0f);
    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 400, 300};
    const mkui::ScreenId screen = ui.open("ui/s.ui");
    ui.bind(screen, vm.model());
    mkui::FrameInput input;
    ui.update(input, viewport, 0.0);
    ui.render();
    input.mouse = true;
    input.mouseY = 10.0f;
    int moves = 0, held = 0, released = 0;
    for (int step = 0; step <= 20; ++step) {
        input.mouseX = static_cast<float>(step) * 10.0f;
        for (int frame = 0; frame < 5; ++frame) {
            input.mousePressed = step == 0 && frame == 0;
            input.mouseDown = input.mouseMoved = true;
            ui.update(input, viewport, 0.016);
            for (const mkui::Action& a : ui.actions()) (frame == 0 ? moves : held) += a.name == "slide" && a.dragging ? 1 : 0;
            ui.render();
        }
    }
    input.mouseDown = false;
    ui.update(input, viewport, 0.016);
    for (const mkui::Action& a : ui.actions()) released += a.name == "slide" && !a.dragging ? 1 : 0;
    check(moves >= 20 && moves <= 21, "slider: one action for each step it moves to");
    check(held == 0, "slider: nothing while it is held still");
    check(released == 1, "slider: one action when let go");
}

void testThumbs() {
    MemoryHost host;
    host.files["ui/t.ui"] = "@format ui 1\nboard t 400 300\n"
                            "  frame vol\n    pos 10 10\n    size 200 20\n    slider volume 0 10 1\n"
                            "    frame knob\n      pos 0 0\n      size 20 20\n      thumb\n    end\n"
                            "  end\n"
                            "  frame area\n    pos 10 50\n    size 100 100\n    layout column\n    scroll\n"
                            "    frame r0\n      size fill 100\n    end\n"
                            "    frame r1\n      size fill 100\n    end\n"
                            "  end\n"
                            "  frame bar\n    pos 120 50\n    size 10 100\n"
                            "    frame grip\n      pos 0 0\n      size 10 10\n      thumb area\n    end\n"
                            "  end\n"
                            "  frame short\n    pos 200 50\n    size 100 100\n    scroll\n    frame only\n      pos 0 0\n      size 50 50\n    end\n  end\n"
                            "  frame bar2\n    pos 310 50\n    size 10 100\n    frame grip2\n      size 10 10\n      thumb short\n    end\n  end\n"
                            "  frame lost\n    pos 0 200\n    size 10 10\n    frame x\n      size 5 5\n      thumb nothing\n    end\n  end\n"
                            "end\n";
    mkui::ValueModel vm;
    vm.set("volume", 5.0f);
    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 400, 300};
    mkui::FrameInput input;
    const mkui::ScreenId screen = ui.open("ui/t.ui");
    ui.bind(screen, vm.model());
    ui.update(input, viewport, 0.0);
    ui.render();
    auto box = [&](const char* name) {
        for (const mkui::NodeBox& b : ui.boxes(screen))
            if (b.name == name) return b;
        return mkui::NodeBox{};
    };
    check(near(box("knob").x, 10.0f + 0.5f * 180.0f), "thumb: a slider's thumb sits at the value, inside the track");
    vm.set("volume", 10.0f);
    ui.update(input, viewport, 0.0);
    ui.render();
    check(near(box("knob").x, 10.0f + 180.0f) && near(box("knob").y, 10.0f), "thumb: the end of the range is the track end");
    vm.set("volume", 0.0f);
    ui.update(input, viewport, 0.0);
    ui.render();
    check(near(box("knob").x, 10.0f), "thumb: the start of the range");

    check(near(box("grip").h, 50.0f) && near(box("grip").y, 50.0f) && box("grip").visible, "thumb: a scroll bar's thumb is the view share of the track");
    mkui::FrameInput wheel;
    wheel.mouse = true;
    wheel.mouseX = 50.0f, wheel.mouseY = 100.0f;
    wheel.wheel = -20.0f; // a lot: scrolls to the end
    ui.update(wheel, viewport, 0.0);
    ui.render();
    ui.update(input, viewport, 0.0);
    ui.render();
    check(near(box("grip").y, 100.0f), "thumb: scrolled to the end, the thumb is at the track end");
    check(!box("grip2").visible, "thumb: no bar while everything fits");
    bool lostReported = false;
    for (const std::string& e : ui.info(screen).errors) lostReported |= e.find("thumb nothing") != std::string::npos;
    check(lostReported, "thumb: a missing widget is reported");
}

void testSlots() {
    MemoryHost host;
    host.files["ui/components/card.ui"] = "@format ui 1\nparam title\nboard card 400 200\n  layout column\n"
                                          "  text head\n    content @title\n  end\n"
                                          "  frame body\n    slot\n    layout column\n    frame first\n      size 10 10\n    end\n  end\n"
                                          "  text foot\n    content end\n  end\nend\n";
    host.files["ui/s.ui"] = "@format ui 1\nboard t 600 400\n"
                            "  use one ui/components/card.ui\n    with title A\n    text note\n      content Hello\n    end\n"
                            "    frame deep\n      frame deeper\n      end\n    end\n  end\n"
                            "  use two ui/components/card.ui\n    with title B\n  end\n"
                            "  frame after\n  end\nend\n";
    mkui::Document doc;
    const bool ok = mkui::loadDocument("ui/s.ui", doc, host, nullptr);
    for (const std::string& e : doc.errors) std::printf("  got: %s\n", e.c_str());
    check(ok && doc.errors.empty(), "slot: a use with children loads");
    auto at = [&](const char* name) -> int {
        for (size_t i = 0; i < doc.nodes.size(); ++i)
            if (doc.nodes[i].name == name) return static_cast<int>(i);
        return -1;
    };
    const int body = at("body"), note = at("note"), deep = at("deep"), deeper = at("deeper"), foot = at("foot"), one = at("one"), two = at("two");
    check(body > 0 && note > 0 && doc.nodes[static_cast<size_t>(note)].parent == body && doc.nodes[static_cast<size_t>(deep)].parent == body &&
              doc.nodes[static_cast<size_t>(deeper)].parent == deep,
          "slot: the children of a use go under the slot node");
    check(doc.nodes[static_cast<size_t>(note)].depth == doc.nodes[static_cast<size_t>(body)].depth + 1 &&
              doc.nodes[static_cast<size_t>(deeper)].depth == doc.nodes[static_cast<size_t>(body)].depth + 2,
          "slot: depths follow");
    check(note > at("first") && note < foot && doc.nodes[static_cast<size_t>(foot)].parent == one && doc.nodes[static_cast<size_t>(body)].end > static_cast<unsigned>(deeper),
          "slot: after what the slot holds, before the nodes that followed it");
    check(doc.nodes[static_cast<size_t>(two)].parent == 0 && at("after") > two && doc.nodes[static_cast<size_t>(at("after"))].parent == 0, "slot: the next use and what follows are intact");
    bool sane = true;
    for (size_t i = 1; i < doc.nodes.size(); ++i) {
        const int p = doc.nodes[i].parent;
        sane &= p >= 0 && static_cast<size_t>(p) < i && doc.nodes[static_cast<size_t>(p)].depth + 1 == doc.nodes[i].depth && doc.nodes[i].end > i;
    }
    check(sane, "slot: parents come first and depths are one more than the parent's");

    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 600, 400};
    mkui::FrameInput input;
    const mkui::ScreenId screen = ui.open("ui/s.ui");
    ui.update(input, viewport, 0.0);
    ui.render();
    float bodyTop = -1, noteTop = -2;
    for (const mkui::NodeBox& b : ui.boxes(screen)) {
        if (b.name == "note") noteTop = b.y;
        if (b.name == "first") bodyTop = b.y;
    }
    check(noteTop > bodyTop, "slot: the moved node is laid out inside the slot's column");

    host.files["ui/components/two.ui"] = "@format ui 1\nboard x 1 1\n  frame a\n    slot\n  end\n  frame b\n    slot\n  end\nend\n";
    host.files["ui/bad.ui"] = "board t 1 1\n  use u ui/components/two.ui\n  end\nend\n";
    mkui::Document bad;
    bool twice = false;
    mkui::loadDocument("ui/bad.ui", bad, host, nullptr);
    for (const std::string& e : bad.errors) twice |= e.find("more than one slot") != std::string::npos;
    check(twice, "slot: two slots in a component are reported");
}

void testAnimate() {
    mkui::Animation a;
    a.duration = 1.0f;
    a.loop = mkui::AnimLoop::PingPong;
    check(near(mkui::animationPhase(a, 0.5f), 0.5f) && near(mkui::animationPhase(a, 1.0f), 1.0f) && near(mkui::animationPhase(a, 1.5f), 0.5f) &&
              near(mkui::animationPhase(a, 2.25f), 0.25f),
          "animate: pingpong goes there and back");
    a.loop = mkui::AnimLoop::Once;
    check(near(mkui::animationPhase(a, 0.25f), 0.25f) && near(mkui::animationPhase(a, 5.0f), 1.0f), "animate: once stops at the end");
    a.loop = mkui::AnimLoop::Repeat;
    check(near(mkui::animationPhase(a, 1.25f), 0.25f), "animate: loop starts again");
    a.ease = mkui::Ease::EaseIn;
    check(mkui::animationPhase(a, 0.5f) < 0.2f, "animate: the easing shapes the phase");

    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\nanimate pulse\n  opacity 0.2 1\n  duration 2\n  easing easeInOut\n  loop pingpong\nend\n";
    mkui::Theme theme;
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty() && theme.animations.size() == 1 && theme.animations[0].duration == 2.0f &&
              theme.animations[0].loop == mkui::AnimLoop::PingPong,
          "animate: a theme animation loads");

    host.files["ui/an.ui"] = "@format ui 1\n"
                             "animate blink\n  fill #FF0000 #0000FF\n  duration 1\n  loop once\nend\n"
                             "board t 100 100\n"
                             "  frame a\n    pos 0 0\n    size 50 50\n    fill #000000\n    play blink\n    when {stop} play none\n  end\n"
                             "  frame b\n    pos 50 0\n    size 40 40\n    fill #000000\n    play pulse\n  end\nend\n";
    mkui::ValueModel vm;
    vm.set("stop", false);
    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 100, 100};
    mkui::FrameInput input;
    const mkui::ScreenId screen = ui.open("ui/an.ui");
    ui.bind(screen, vm.model());
    auto quad = [&](float width) {
        for (const mkui::Quad& q : ui.render())
            if (q.rect[2] == width) return q;
        return mkui::Quad{};
    };
    auto run = [&](double seconds) { ui.update(input, viewport, seconds); };
    run(0.0);
    ui.render(); // builds the nodes
    run(0.0);
    check(quad(50.0f).color0 == mkui::rgba(255, 0, 0, 255) || quad(50.0f).color0 == mkui::rgba(0, 0, 0, 255), "animate: starts at the first value (or the plain look before the clock moves)");
    run(0.5);
    const uint32_t mid = quad(50.0f).color0;
    check((mid & 0xFF) > 100 && (mid & 0xFF) < 156 && ((mid >> 16) & 0xFF) > 100 && ((mid >> 16) & 0xFF) < 156, "animate: a color runs between its values");
    run(2.0);
    check(quad(50.0f).color0 == mkui::rgba(0, 0, 255, 255), "animate: once ends on the last value");
    vm.set("stop", true);
    run(0.1);
    check(quad(50.0f).color0 == mkui::rgba(0, 0, 0, 255), "animate: play none in a when line stops it");
    vm.set("stop", false);
    run(0.5);
    const uint32_t again = quad(50.0f).color0;
    check((again & 0xFF) > 100 && (again & 0xFF) < 156, "animate: playing again starts from the beginning");
    const mkui::Quad b = quad(40.0f);
    check((b.color0 >> 24) > 50 && (b.color0 >> 24) < 255, "animate: a theme animation plays on a node whose screen has none of that name");

    auto reports = [&](const char* source, const char* expected) {
        mkui::Document bad;
        const bool ok = mkui::parseDocument(source, "ui/bad.ui", bad, host, &theme);
        for (const std::string& e : bad.errors)
            if (!ok && e.find(expected) != std::string::npos) return true;
        for (const std::string& e : bad.errors) std::printf("  got: %s\n", e.c_str());
        return false;
    };
    check(reports("animate x\n  duration 1\nend\nboard t 1 1\nend\n", "animates nothing"), "animate: no tracks");
    check(reports("animate x\n  opacity 1\nend\nboard t 1 1\nend\n", "bad 'opacity'"), "animate: a track needs two values");
    check(reports("animate x\n  opacity 0 1\n  duration 0\nend\nboard t 1 1\nend\n", "duration"), "animate: duration above 0");
    check(reports("animate x\n  opacity 0 1\n  wobble 1\nend\nboard t 1 1\nend\n", "unknown animation line"), "animate: unknown line");
    check(reports("animate x\n  opacity 0 1\nend\nanimate x\n  opacity 0 1\nend\nboard t 1 1\nend\n", "defined twice"), "animate: defined twice");
    check(reports("board t 1 1\nend\nanimate x\n  opacity 0 1\nend\n", "above the board"), "animate: below the board");
    check(reports("animate x\n  opacity 0 1\n", "animate without end"), "animate: without end");
    check(reports("board t 1 1\n  frame a\n    play\n  end\nend\n", "bad 'play'"), "animate: play needs a name");

    const std::string source = "@format ui 1\nanimate blink\n  opacity 0 1\n  loop once\nend\nboard t 1 1\n  frame a\n    play blink\n  end\nend\n";
    mkui::Source parsed;
    std::string error;
    check(mkui::parseSource(source, parsed, &error) && mkui::writeSource(parsed) == source, "animate: blocks survive the source round trip");
    check(!mkui::parseSource("animate x\nboard t 1 1\n", parsed, &error), "animate: an unclosed block is a source error");
}

void testWhen() {
    MemoryHost host;
    host.files["ui/w.ui"] = "@format ui 1\nboard t 300 300\n"
                            "  frame a\n    pos 0 0\n    size 50 50\n    fill #FF0000\n    transition 0\n"
                            "    when {hp} < 0.25 fill #0000FF\n    when {hp} < 0.25 opacity 0.5\n    when {mode} == \"ranked\" fill #00FF00\n    when {on} radius 9\n  end\n"
                            "end\n";
    mkui::ValueModel vm;
    vm.set("hp", 1.0f);
    vm.set("mode", "casual");
    vm.set("on", false);
    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 300, 300};
    mkui::FrameInput input;
    const mkui::ScreenId screen = ui.open("ui/w.ui");
    ui.bind(screen, vm.model());
    auto first = [&]() {
        ui.update(input, viewport, 0.1);
        for (const mkui::Quad& q : ui.render())
            if (q.rect[2] == 50.0f) return q;
        return mkui::Quad{};
    };
    mkui::Quad q = first();
    check(q.color0 == mkui::rgba(255, 0, 0, 255), "when: no condition holds, the plain fill");
    vm.set("hp", 0.1f);
    q = first();
    check(q.color0 == mkui::rgba(0, 0, 255, 128), "when: a number comparison holds; both lines of the condition apply");
    vm.set("mode", "ranked");
    q = first();
    check(q.color0 == mkui::rgba(0, 255, 0, 255) || q.color0 == mkui::rgba(0, 255, 0, 128), "when: a later condition beats an earlier one, by slot order");
    vm.set("hp", 1.0f);
    q = first();
    check(q.color0 == mkui::rgba(0, 255, 0, 255), "when: a string comparison holds, the first condition is off again");
    vm.set("on", true);
    q = first();
    check(q.radii[0] == 9.0f, "when: a field alone asks whether it is true");
    check(ui.info(screen).errors.empty(), "when: no binding errors");

    MemoryHost styled;
    styled.files["ui/theme.ui"] = "@format ui 1\nstyle warn\n  when {hp} < 0.5 fill #111111\n  when {hp} < 0.5 opacity 0.2\nend\n";
    mkui::Theme theme;
    mkui::loadTheme(theme, styled, nullptr);
    mkui::Document merged;
    mkui::parseDocument("board t 1 1\n  frame a\n    style warn\n    when {hp} < 0.5 fill #222222\n  end\nend\n", "ui/m.ui", merged, styled, &theme);
    check(merged.errors.empty() && merged.nodes.size() == 2 && merged.nodes[1].whens.size() == 1 && merged.nodes[1].states.size() == 1 &&
              merged.nodes[1].states[0].lines == std::vector<std::string>{"opacity 0.2", "fill #222222"},
          "when: a style's condition lines merge with the node's by condition and property");
    mkui::Theme* none = nullptr;
    auto bad = [&](const char* line) {
        mkui::Document doc;
        return !mkui::parseDocument(std::string("board t 1 1\n  frame a\n    ") + line + "\n  end\nend\n", "ui/bad.ui", doc, host, none);
    };
    check(bad("when") && bad("when hp fill #fff") && bad("when {hp} <") && bad("when {hp} < 1") && bad("when {m} < word fill #fff") && bad("when {hp} on hover fill #fff") &&
              bad("when {hp} nope 1"),
          "when: bad lines are reported");
    mkui::Document many;
    mkui::parseDocument("board t 1 1\n  frame a\n    when {a} fill #fff\n    when {b} fill #fff\n    when {c} fill #fff\n    when {d} fill #fff\n    when {e} fill #fff\n  end\nend\n",
                        "ui/many.ui", many, host, none);
    check(!many.errors.empty(), "when: at most four conditions on a node");
}

void testShowHide() {
    MemoryHost host;
    host.files["ui/sh.ui"] = "@format ui 1\nboard t 200 200\n"
                             "  frame a\n    pos 0 0\n    size 100 100\n    fill #FF0000\n    visible on\n    transition 1\n    on show opacity 0\n    on hide opacity 0\n  end\n"
                             "end\n";
    host.files["ui/plain.ui"] = "@format ui 1\nboard t 200 200\n  frame a\n    size 100 100\n    fill #FF0000\n  end\nend\n";
    mkui::ValueModel vm;
    vm.set("on", true);
    mkui::System ui(host, mkui::valueBinder());
    mkui::Viewport viewport{0, 0, 200, 200};
    mkui::FrameInput input;
    const mkui::ScreenId screen = ui.open("ui/sh.ui");
    ui.bind(screen, vm.model());
    auto alpha = [&]() -> int { // alpha of the first drawn quad, -1 when nothing is drawn
        const std::vector<mkui::Quad>& q = ui.render();
        for (const mkui::Quad& x : q)
            if ((x.color0 & 0xFF) != 0 || x.rect[2] > 0) return static_cast<int>((x.color0 >> 24) & 0xFF);
        return -1;
    };
    auto run = [&](double seconds) { ui.update(input, viewport, seconds); };
    run(0.1);
    const int opening = alpha();
    check(opening >= 0 && opening < 60, "show: the node starts from its show look");
    run(0.5);
    const int middle = alpha();
    check(middle > opening && middle < 200, "show: it blends toward the normal look");
    run(1.0);
    check(alpha() == 255, "show: it ends in the normal look");

    vm.set("on", false);
    run(0.1);
    const int leaving = alpha();
    check(leaving > 0 && leaving < 255, "hide: the node is still drawn while it blends to its hide look");
    run(0.5);
    check(alpha() > 0 && alpha() < leaving, "hide: it fades");
    run(1.0);
    check(alpha() == -1, "hide: it is gone when the blend is done");
    vm.set("on", true);
    run(0.1);
    const int back = alpha();
    check(back >= 0 && back < 60, "show: it shows again when turned back on");
    run(1.5);

    ui.close(screen);
    check(!ui.isOpen(screen), "close: a screen with an on hide look is closed at once for the game");
    check(ui.screens().size() == 1, "close: but it stays while the look runs");
    run(0.5);
    check(ui.screens().size() == 1 && alpha() > 0 && alpha() < 255, "close: drawn, fading");
    run(1.0);
    check(ui.screens().empty(), "close: removed when the look is done");

    const mkui::ScreenId plain = ui.open("ui/plain.ui");
    ui.close(plain);
    check(ui.screens().empty(), "close: a screen without on hide closes at once");

    MemoryHost bad;
    bad.files["ui/bad.ui"] = "board t 1 1\n  frame a\n    on hide\n  end\nend\n";
    mkui::Document d;
    check(!mkui::parseDocument(bad.files["ui/bad.ui"], "ui/bad.ui", d, bad, nullptr), "on hide needs a property line");
}

void testTransitions() {
    check(mkui::easeProgress(0.5f, 1.0f, 0.0f, mkui::Ease::Linear) == 0.5f, "ease: linear passes through");
    check(mkui::easeProgress(0.5f, 1.0f, 0.0f, mkui::Ease::EaseIn) < 0.2f && mkui::easeProgress(0.5f, 1.0f, 0.0f, mkui::Ease::EaseOut) > 0.8f, "ease: in is slow first, out is fast first");
    check(mkui::easeProgress(0.5f, 1.0f, 0.0f, mkui::Ease::EaseInOut) == 0.5f, "ease: in-out meets in the middle");
    check(mkui::easeProgress(0.25f, 1.0f, 1.0f, mkui::Ease::Linear) == 0.0f && mkui::easeProgress(0.75f, 1.0f, 1.0f, mkui::Ease::Linear) == 0.5f &&
              mkui::easeProgress(1.0f, 1.0f, 1.0f, mkui::Ease::Linear) == 1.0f,
          "ease: the delay holds the start, then the time runs");
    check(mkui::easeProgress(0.9f, 0.0f, 0.0f, mkui::Ease::EaseIn) > 0.7f && mkui::easeProgress(0.5f, 0.0f, 1.0f, mkui::Ease::Linear) == 0.0f, "ease: no time and a delay jumps at the end");

    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\nstyle slow\n  transition 0.5 easeOut\n  transition fill 1 delay 0.25\nend\n";
    mkui::Theme theme;
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty(), "transition lines load in a theme style");
    mkui::Document doc;
    const std::string text = "@format ui 1\nboard t 100 100\n"
                             "  frame a\n    transition 0.3 easeInOut delay 0.1\n    transition opacity 0.2\n    transition fill 0.4 easeIn\n    transition fill 0.6 easeOut delay 0.05\n  end\n"
                             "  frame b\n    style slow\n    transition tint 2\n  end\n"
                             "  frame c\n    transition 0.15\n  end\n"
                             "end\n";
    check(mkui::parseDocument(text, "ui/tr.ui", doc, host, &theme) && doc.nodes.size() == 4, "transitions parse");
    if (doc.nodes.size() == 4) {
        const mkui::Node& a = doc.nodes[1];
        check(a.transition == 0.3f && a.transitionDelay == 0.1f && a.transitionEase == mkui::Ease::EaseInOut, "general transition with ease and delay");
        check(a.transitions.size() == 2, "per-property rules; the same property again replaces its rule");
        bool fillOk = false, opacityOk = false;
        for (const mkui::TransitionRule& r : a.transitions) {
            fillOk |= r.prop == 0 && r.time == 0.6f && r.delay == 0.05f && r.ease == mkui::Ease::EaseOut;
            opacityOk |= r.prop == 4 && r.time == 0.2f && r.ease == mkui::Ease::Linear;
        }
        check(fillOk && opacityOk, "per-property values");
        const mkui::Node& b = doc.nodes[2];
        check(b.transition == 0.5f && b.transitionEase == mkui::Ease::EaseOut && b.transitions.size() == 2, "a style gives transitions; a property line is merged by property");
        check(doc.nodes[3].transition == 0.15f && doc.nodes[3].transitions.empty() && doc.nodes[3].transitionEase == mkui::Ease::Linear, "the old one-line form is unchanged");
    }
    auto bad = [&](const char* line) {
        mkui::Document d;
        return !mkui::parseDocument(std::string("board t 1 1\n  frame a\n    ") + line + "\n  end\nend\n", "ui/bad.ui", d, host, &theme);
    };
    check(bad("transition") && bad("transition fill") && bad("transition 0.1 wobble") && bad("transition -1") && bad("transition 0.1 delay"), "bad transition lines are reported");
}

void testResources() {
    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\n"
                                "color accent #FFC83D\n"
                                "paint sky linear 0 0 0 1 $accent #000000\n"
                                "paint flat #112233\n"
                                "shadow glow 0 0 8 2 $accent\n"
                                "shadow glow 0 4 4 0 #000000\n"
                                "font body Main.ttf\n"
                                "image logo ui/logo.png\n";
    mkui::Theme theme;
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty() && theme.resources.size() == 6, "theme resources load");
    mkui::Document doc;
    const std::string text = "@format ui 1\nboard t 100 100\n"
                             "  frame a\n    fill $sky\n    shadow $glow\n  end\n"
                             "  frame b\n    fill $flat\n  end\n"
                             "  frame c\n    fill $accent\n  end\n"
                             "  text d\n    font $body\n  end\n"
                             "  image e\n    src $logo\n  end\n"
                             "end\n";
    check(mkui::parseDocument(text, "ui/res.ui", doc, host, &theme) && doc.nodes.size() == 6, "screen using resources parses");
    if (doc.nodes.size() == 6) {
        check(doc.nodes[1].visual.fill.kind == mkui::PaintKind::Linear && doc.nodes[1].visual.fill.c0.token == "accent", "paint resource");
        check(doc.nodes[1].visual.shadows.size() == 2 && doc.nodes[1].visual.shadows[1].dy == 4, "shadow resource adds each of its lines");
        check(doc.nodes[2].visual.fill.kind == mkui::PaintKind::Solid && doc.nodes[2].visual.fill.c0.rgba == mkui::rgba(0x11, 0x22, 0x33, 255), "solid paint");
        check(doc.nodes[3].visual.fill.c0.token == "accent", "a color token still works for fill");
        check(doc.nodes[4].text.font == "Main.ttf", "font resource");
        check(doc.nodes[5].image == "ui/logo.png", "image resource");
    }
    host.files["ui/theme.ui"] = "@format ui 1\ncolor a #000000\npaint a #111111\npaint x linear 0 0\npaint y #000000\npaint y #111111\n";
    errors.clear();
    mkui::loadTheme(theme, host, &errors);
    check(errors.size() == 3, "bad resources are reported (name shared with a color, bad fill, defined twice)");
}

void testStyles() {
    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\n"
                                "style button\n  size $w 40\n  fill #111111\n  radius $r\n  shadow 0 1 2 0 #000000\n  on hover fill #222222\n  button t.go\nend\n"
                                "style danger\n  style button\n  fill #800000\nend\n"
                                "style big\n  style button\n  size 300 80\nend\n"
                                "style shared\n  opacity 0.5\nend\n"
                                "number r 12\nnumber w 100\n"; // numbers after the styles that name them
    mkui::Theme theme;
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty() && theme.styles.size() == 4, "theme styles load");

    const std::string text = "@format ui 1\n"
                             "# local\n"
                             "style shared\n  # inside\n  opacity 0.25\nend\n"
                             "style label\n  style shared\n  content styled\n  fontSize 30\nend\n"
                             "board t 100 100\n"
                             "  frame a\n    radius 3\n    style danger big\n    shadow 0 9 9 0 #000000\n    on hover fill #333333\n  end\n"
                             "  text b\n    key own.key\n    style label\n  end\n"
                             "  use c ui/part.ui\n    set inner style shared\n  end\n"
                             "end\n";
    host.files["ui/part.ui"] = "@format ui 1\nstyle partOnly\n  clip\nend\nboard part 10 10\n  style partOnly\n  frame inner\n    opacity 1\n  end\nend\n";
    mkui::Document doc;
    check(mkui::parseDocument(text, "ui/styles.ui", doc, host, &theme) && doc.nodes.size() == 5, "styled screen parses");
    check(doc.styles.size() == 2, "the file's own styles are kept (not the component's)");
    if (doc.nodes.size() == 5) {
        const mkui::Node& a = doc.nodes[1];
        check(a.visual.fill.c0.rgba == mkui::rgba(0x80, 0, 0, 255), "a shared base applies once: danger beats it after big");
        check(a.w == 300 && a.h == 80, "a later style wins");
        check(a.visual.radii[0] == 3, "the node's own line wins, wherever it stands");
        check(a.visual.shadows.size() == 1 && a.visual.shadows[0].dy == 9, "own shadows replace the style's");
        check(a.widget == mkui::WidgetKind::Button && a.action == "t.go", "a style gives behaviour");
        check(a.states.size() == 1 && a.states[0].lines == std::vector<std::string>{"fill #333333"}, "own state line replaces the style's");
        const mkui::Node& b = doc.nodes[2];
        check(b.textKey == "own.key" && b.textContent.empty(), "own key replaces a style's content");
        check(b.text.size == 30 && b.visual.opacity == 0.25f, "a screen style hides the theme's of the same name");
        check(doc.nodes[3].clip, "a component's own style applies in it");
        check(doc.nodes[4].visual.opacity == 0.25f, "set child style uses the outer file's styles");
    }

    auto reports = [&](const char* source, const char* expected) {
        mkui::Document bad;
        const bool ok = mkui::parseDocument(source, "ui/bad.ui", bad, host, &theme);
        for (const std::string& e : bad.errors)
            if (!ok && e.find(expected) != std::string::npos) return true;
        for (const std::string& e : bad.errors) std::printf("  got: %s\n", e.c_str());
        return false;
    };
    check(reports("board t 1 1\n  frame a\n    style nope\n  end\nend\n", "ui/bad.ui(3): no style named 'nope'"), "unknown style");
    check(reports("style x\n  style y\nend\nstyle y\n  style x\nend\nboard t 1 1\n  style x\nend\n", "builds on itself"), "style cycle");
    check(reports("style x\n  pading 1\nend\nboard t 1 1\nend\n", "ui/bad.ui(2): unknown property 'pading'"), "bad line in a style");
    check(reports("style x\n  id 5\nend\nboard t 1 1\nend\n", "belongs to a node"), "id in a style");
    check(reports("style x\nend\nstyle x\nend\nboard t 1 1\nend\n", "defined twice"), "style defined twice");
    check(reports("board t 1 1\nend\nstyle x\nend\n", "styles go above the board"), "style below the board");
    check(reports("board t 1 1\n  on hover style button\nend\n", "not in a state"), "style in a state");
    check(reports("style x\n  opacity 1\n", "style without end"), "style without end");

    mkui::Source source;
    std::string error;
    check(mkui::parseSource(text, source, &error) && mkui::writeSource(source) == text, "styles survive the source round trip");
    check(!mkui::parseSource("style x\nboard t 1 1\n", source, &error), "unclosed style is a source error");
    check(mkui::parseSource(text, source, &error), "source again");
    const mkui::SourceNode* a = mkui::findNode(source, {0});
    std::string value;
    check(a && mkui::getStyledProperty(*a, "size", doc, theme, value) && value == "300 80", "styled property comes from the style");
    check(a && mkui::getStyledProperty(*a, "radius", doc, theme, value) && value == "3", "styled property prefers the own line");

    // A frame turned into a component takes the file's styles it names (and their bases) along
    const std::string screen = "@format ui 1\nstyle base\n  radius 4\nend\nstyle card\n  style base\n  fill #101010\nend\nstyle other\n  clip\nend\n"
                               "board s 100 100\n  frame box\n    style card\n    size 10 10\n  end\nend\n";
    mkui::Source component;
    check(mkui::parseSource(screen, source, &error) && mkui::extractComponent(source, {0}, "box", "ui/components/box.ui", 10, 10, component),
          "extract a styled frame");
    host.files["ui/components/box.ui"] = mkui::writeSource(component);
    mkui::Document used;
    check(mkui::parseDocument(mkui::writeSource(source), "ui/s.ui", used, host, &theme) && used.nodes.size() == 2 &&
              used.nodes[1].visual.radii[0] == 4 && used.nodes[1].visual.fill.c0.rgba == mkui::rgba(0x10, 0x10, 0x10, 255),
          "the component keeps its look");
    check(host.files["ui/components/box.ui"].find("style other") == std::string::npos, "unused styles stay behind");
}

// The editor's state preview shows each state's look, and the focus ring on a focused node
void testPreviewState() {
    MemoryHost host;
    host.files["ui/s.ui"] = "@format ui 1\nboard t 100 100\n  frame a\n    size 50 50\n    button go\n    fill #111111\n    transition 0\n"
                            "    on hover fill #222222\n    on pressed opacity 0.5\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    const mkui::ScreenId screen = ui.open("ui/s.ui");
    const auto show = [&](mkui::State state) {
        ui.setPreviewState(screen, 1, state);
        for (int i = 0; i < 3; ++i) ui.update({}, {0, 0, 100, 100}, 0.1);
        return ui.render();
    };
    const std::vector<mkui::Quad> normal = show(mkui::State::Normal), hover = show(mkui::State::Hover), pressed = show(mkui::State::Pressed),
                                  focus = show(mkui::State::Focus);
    check(normal.size() == 1 && hover.size() == 1 && pressed.size() == 1 && focus.size() == 2, "preview: only focus adds the ring");
    if (normal.empty() || hover.empty() || pressed.empty()) return;
    check((normal[0].color0 & 0xFF) == 0x11 && (hover[0].color0 & 0xFF) == 0x22, "preview: hover look");
    check(pressed[0].color0 >> 24 == 0x80, "preview: pressed look");
}

// Which widgets a gamepad gets to: geometry leads down a column, two buttons side by side can't be left out by it, a slider keeps
// left/right for its value, and focus lines are checked
void testFocusMap() {
    MemoryHost host;
    const auto button = [](const char* name, int x, int y, const char* extra = "") {
        return std::string("  frame ") + name + "\n    pos " + std::to_string(x) + " " + std::to_string(y) + "\n    size 100 40\n    button go\n" + extra + "  end\n";
    };
    const auto map = [&](const std::string& board, const std::string& nodes) {
        host.files["ui/f.ui"] = "@format ui 1\nboard t 1000 1000\n" + board + nodes + "end\n";
        mkui::System ui(host, mkui::valueBinder());
        const mkui::ScreenId screen = ui.open("ui/f.ui");
        ui.update({}, {0, 0, 1000, 1000}, 0.0);
        ui.render();
        return ui.focusMap(screen);
    };
    mkui::FocusMap m = map("  navigation\n", button("a", 0, 0) + button("b", 0, 100) + button("c", 200, 100));
    check(m.navigation && m.stops.size() == 3 && m.first == 0 && m.problems.empty(), "focus map: a plain menu has no problems");
    check(m.stops[0].next[1] == 1 && m.stops[1].next[0] == 0 && m.stops[1].next[3] == 2 && m.stops[0].next[0] == -1, "focus map: where the moves lead");
    check(m.stops[2].x == 200 && m.stops[2].w == 100 && m.stops[2].name == "c", "focus map: boxes in logical units");

    // Up and down lead past b (a loop between a and c), so nothing gets to it
    m = map("  navigation\n  firstFocus a\n",
            button("a", 0, 0, "    focusDown c\n    focusLeft c\n    focusRight c\n    focusUp c\n") + button("b", 0, 100) +
                button("c", 0, 200, "    focusUp a\n    focusLeft a\n    focusRight a\n    focusDown a\n"));
    check(m.stops[2].reached && !m.stops[1].reached && m.problems.size() == 1 && m.problems[0].rfind("b: a gamepad can't reach", 0) == 0,
          "focus map: a stop out of reach");
    m = map("  navigation\n", button("a", 0, 0) + button("b", 0, 100, "    focusUp b\n    focusDown b\n    focusLeft b\n    focusRight b\n"));
    check(m.problems.size() == 1 && m.problems[0].rfind("b: a gamepad can't leave", 0) == 0, "focus map: a stop without a way back");
    m = map("  navigation\n  firstFocus gone\n", button("a", 0, 0, "    focusDown lost\n") + button("b", 0, 100));
    check(m.first == 0 && m.problems.size() == 2, "focus map: names that don't exist");
    m = map("", button("a", 0, 0));
    check(!m.navigation && m.stops.size() == 1 && m.problems.empty(), "focus map: a HUD without navigation is fine");
    m = map("  navigation\n", "  frame s\n    size 100 40\n    slider v 0 1 0.1\n  end\n" + button("a", 200, 0));
    check(m.stops[0].adjusts && m.stops[0].next[3] == -1 && m.problems.size() == 1, "focus map: a slider keeps left and right");
}

// Enter before any arrow: it presses "firstFocus"; when that can't be pressed, it only shows the focus, so nothing is chosen unseen
void testConfirmFirst() {
    MemoryHost host;
    mkui::ValueModel vm;
    vm.set("off", true);
    const auto run = [&](const std::string& board, const std::string& firstExtra) {
        host.files["ui/c.ui"] = "@format ui 1\nboard t 1000 1000\n" + board + "  frame a\n    size 100 40\n    button t.a\n" + firstExtra +
                                "  end\n  frame b\n    pos 0 100\n    size 100 40\n    button t.b\n  end\nend\n";
        mkui::System ui(host, mkui::valueBinder());
        ui.bind(ui.open("ui/c.ui"), vm.model());
        mkui::FrameInput in;
        std::string fired;
        for (int frame = 0; frame < 6; ++frame) {
            in.navigation = true, in.confirm = frame == 2 || frame == 4;
            ui.update(in, {0, 0, 1000, 1000}, 1.0 / 60.0);
            for (const mkui::Action& act : ui.actions()) fired += std::to_string(frame) + act.name + " ";
            ui.render();
        }
        return fired;
    };
    check(run("  navigation\n  firstFocus a\n", "") == "2t.a 4t.a ", "confirm with no focus presses firstFocus");
    check(run("  navigation\n  firstFocus a\n", "    disabled off\n") == "4t.b ", "confirm only shows the focus when firstFocus is disabled");
    check(run("  navigation\n", "") == "4t.a ", "confirm only shows the focus on a screen without firstFocus");
}

// The names in file order, children in brackets: "a b(c d)"
std::string outline(const mkui::SourceNode& n) {
    std::string out;
    for (const mkui::SourceNode& c : n.children) {
        out += (out.empty() ? "" : " ") + c.name;
        if (!c.children.empty()) out += "(" + outline(c) + ")";
    }
    return out;
}

void testEditNodes() {
    using mkui::SourcePath;
    const auto tree = [] {
        mkui::Source s;
        mkui::parseSource("@format ui 1\nstyle card\n  style base\n  on hover play glow\nend\nstyle base\n  radius 4\nend\nstyle other\n  radius 9\nend\n"
                          "animate glow\n  opacity 0 1\nend\nanimate unused\n  opacity 0 1\nend\n"
                          "board t 100 100\n  # about a\n  frame a\n    style card\n    frame a1\n    end\n    frame a2\n    end\n  end\n"
                          "  frame b\n  end\n  frame c\n    thumb d\n  end\n  frame d\n  end\nend\n", s);
        return s;
    };
    const auto shape = [](const mkui::Source& s) { return outline(s.root.children[0]); };
    mkui::Source s = tree();
    check(shape(s) == "a(a1 a2) b c d", "edit nodes: the tree");
    check(mkui::topPaths({{2}, {0, 1}, {0}, {}, {2}}) == std::vector<SourcePath>({{0}, {2}}), "topPaths: file order, no board, nothing inside another");

    std::vector<SourcePath> moved;
    check(mkui::moveNodes(s, {{3}, {1}}, {}, 0, &moved) && shape(s) == "b d a(a1 a2) c" && moved == std::vector<SourcePath>({{0}, {1}}), "moveNodes: to the front, in file order");
    s = tree();
    check(mkui::moveNodes(s, {{0}, {1}}, {}, 4, &moved) && shape(s) == "c d a(a1 a2) b" && moved == std::vector<SourcePath>({{2}, {3}}), "moveNodes: to the end");
    s = tree();
    check(mkui::moveNodes(s, {{1}, {2}}, {}, 2, &moved) && shape(s) == "a(a1 a2) b c d", "moveNodes: onto its own place changes nothing");
    s = tree();
    check(mkui::moveNodes(s, {{1}, {3}}, {0}, 1, &moved) && shape(s) == "a(a1 b d a2) c" && moved == std::vector<SourcePath>({{0, 1}, {0, 2}}), "moveNodes: into a frame");
    s = tree();
    check(mkui::moveNodes(s, {{0, 0}, {1}}, {2}, 0, &moved) && shape(s) == "a(a2) c(a1 b) d" && moved == std::vector<SourcePath>({{1, 0}, {1, 1}}), "moveNodes: from two parents");
    s = tree();
    check(mkui::moveNodes(s, {{0, 1}}, {}, 0, &moved) && shape(s) == "a2 a(a1) b c d", "moveNodes: out of its frame");
    s = tree();
    check(!mkui::moveNodes(s, {{0}}, {0, 1}, 0) && !mkui::moveNodes(s, {{0}}, {0}, 0) && shape(s) == "a(a1 a2) b c d", "moveNodes: never into itself");

    check(mkui::removeNodes(s, {{1}, {0, 0}, {3}}) && shape(s) == "a(a2) c", "removeNodes");
    s = tree();
    std::vector<SourcePath> made;
    check(mkui::duplicateNodes(s, {{2}, {3}, {0, 0}}, &made) && shape(s) == "a(a1 a3 a2) b c d c2 d2", "duplicateNodes: after the last one of each parent");
    check(made == std::vector<SourcePath>({{0, 1}, {4}, {5}}), "duplicateNodes: the copies' paths");
    std::string value;
    check(mkui::getProperty(*mkui::findNode(s, {4}), "thumb", value) && value == "d2" && mkui::getProperty(*mkui::findNode(s, {2}), "thumb", value) && value == "d",
          "duplicateNodes: a line naming another copied node follows its new name");

    s = tree();
    mkui::SourceNode group;
    group.kind = "frame", group.name = "group";
    SourcePath wrapped;
    check(mkui::wrapNodes(s, {{3}, {1}}, group, &wrapped) && shape(s) == "a(a1 a2) group(b d) c" && wrapped == SourcePath{1}, "wrapNodes");
    s = tree();
    check(!mkui::wrapNodes(s, {{0, 0}, {1}}, group), "wrapNodes: one parent only");

    const std::string copied = mkui::writeCopied(s, {{0}, {0, 1}, {1}});
    mkui::CopiedNodes clip;
    check(mkui::parseCopied(copied, clip) && clip.nodes.size() == 2 && clip.nodes[0].name == "a" && clip.nodes[0].children.size() == 2, "clipboard: the nodes come back");
    check(copied.find("style card") == 0 && copied.find("style base\n  radius") != std::string::npos && copied.find("animate glow") != std::string::npos &&
              copied.find("other") == std::string::npos && copied.find("unused") == std::string::npos, "clipboard: with the styles and animations they use");
    mkui::Source target;
    mkui::parseSource("@format ui 1\nstyle base\n  radius 1\nend\nboard x 10 10\nend\n", target);
    mkui::Theme theme;
    theme.styles.push_back({"card", {}});
    mkui::addBlocks(target, clip.blocks, &theme);
    check(mkui::writeSource(target) == "@format ui 1\nstyle base\n  radius 1\nend\nanimate glow\n  opacity 0 1\nend\nboard x 10 10\nend\n",
          "clipboard: blocks the file or the theme has already stay out");
    for (const char* text : {"hello", "", "board x 1 1\nend\n", "frame a\n", "frame a\nend\nend\n", "style a\nend\n", "radius 4\nframe a\nend\n"})
        check(!mkui::parseCopied(text, clip), "clipboard: other text is refused");

    const std::string text = "# c\nstyle s\n  radius 1\nend\nboard t 1 1\n  frame a\n    frame b\n    end\n    radius 2\n  end\n  frame c\n    gap 1\n  end\nend\n";
    SourcePath at;
    check(!mkui::nodeAtLine(text, 3, at) && mkui::nodeAtLine(text, 5, at) && at.empty(), "nodeAtLine: a style, the board");
    check(mkui::nodeAtLine(text, 7, at) && at == SourcePath({0, 0}) && mkui::nodeAtLine(text, 9, at) && at == SourcePath{0} && mkui::nodeAtLine(text, 12, at) && at == SourcePath{1}, "nodeAtLine: nodes");
}

void testArrange() {
    using mkui::Box;
    const auto near = [](mkui::f32 a, mkui::f32 b) { return std::fabs(a - b) < 0.01f; };
    std::vector<Box> boxes = {{0, 0, 10, 10}, {50, 20, 20, 10}, {90, 5, 10, 30}};
    const Box all = mkui::boundsOf(boxes);
    check(near(all.x, 0) && near(all.w, 100) && near(all.h, 35), "boundsOf");
    std::vector<Box> b = boxes;
    mkui::alignBoxes(b, mkui::AlignTo::Right, all);
    check(near(b[0].x, 90) && near(b[1].x, 80) && near(b[2].x, 90) && near(b[1].y, 20), "alignBoxes: right edges");
    mkui::alignBoxes(b, mkui::AlignTo::CenterY, all);
    check(near(b[0].y, 12.5f) && near(b[2].y, 2.5f), "alignBoxes: middles");
    b = {{90, 0, 10, 10}, {0, 0, 10, 10}, {12, 0, 20, 10}};
    mkui::distributeBoxes(b, false);
    check(near(b[0].x, 90) && near(b[1].x, 0) && near(b[2].x, 40), "distributeBoxes: equal gaps, the ends stay");
    b = {{0, 0, 1, 1}, {5, 0, 1, 1}};
    mkui::distributeBoxes(b, false);
    check(near(b[1].x, 5), "distributeBoxes: two boxes stay");

    const Box parent{0, 0, 1000, 1000};
    mkui::Snap s = mkui::snapMove({103, 300, 50, 50}, {{100, 100, 80, 40}}, parent, 6);
    check(near(s.dx, -3) && near(s.dy, 0) && s.lines.size() == 1 && s.lines[0].vertical && near(s.lines[0].at, 100) && near(s.lines[0].from, 100) && near(s.lines[0].to, 350), "snapMove: left edges meet, with the guide");
    s = mkui::snapMove({472, 300, 50, 50}, {}, parent, 6);
    check(near(s.dx, 3), "snapMove: the parent's center");
    s = mkui::snapMove({122, 300, 50, 50}, {{100, 100, 80, 40}}, parent, 6);
    check(near(s.dx, 0) && s.lines.empty(), "snapMove: nothing in reach");
    s = mkui::snapMove({238, 100, 50, 40}, {{10, 100, 90, 40}, {120, 100, 93, 40}}, parent, 6);
    check(near(s.dx, -5) && s.gaps.size() == 2 && near(s.gaps[0].to - s.gaps[0].from, 20) && near(s.gaps[1].to - s.gaps[1].from, 20), "snapMove: the same gap as between the neighbours");
    s = mkui::snapMove({148, 100, 50, 40}, {{0, 100, 100, 40}, {240, 100, 100, 40}}, parent, 6);
    check(near(s.dx, -3) && s.gaps.size() == 2, "snapMove: in the middle between two");
    s = mkui::snapResize({200, 200, 97, 50}, 2, {{100, 100, 200, 40}}, parent, 6);
    check(near(s.dx, 3) && near(s.dy, 0) && s.lines.size() == 1 && near(s.lines[0].at, 300), "snapResize: only the dragged edge");
}

void testThemeSource() {
    using mkui::ThemeKind;
    const std::string start = "# theme\n@format ui 1\ncolor ink #101010\n  color line   #202020FF\nnumber gap 8\npaint sky linear 0 0 0 $gap $ink #FFFFFF\n"
                              "shadow lift 0 $gap 4 0 $ink\nshadow lift 0 1 1 0 #000000\nmap rank 1 One\nanimate pulse\n  fill $ink $line\nend\n"
                              "style base\n  # note\n  radius $gap\nend\nstyle card\n  style base\n  fill $ink\n  on hover stroke $gap $line\nend\n";
    std::string text = start;
    std::vector<mkui::ThemeEntry> e = mkui::themeEntries(text);
    check(e.size() == 8 && e[1].name == "line" && e[1].value == "#202020FF" && e[1].line == 4 && e[7].kind == ThemeKind::Style && e[7].body.size() == 3, "themeEntries");
    check(e.size() == 8 && e[6].body == std::vector<std::string>({"# note", "radius $gap"}), "themeEntries: a style keeps its comments");
    check(mkui::setThemeValue(text, e[1].line, "#FF0000") && text.find("  color line #FF0000\nnumber") != std::string::npos, "setThemeValue");
    check(mkui::setThemeBody(text, e[6].line, {"radius 3", "clip"}) && text.find("style base\n  radius 3\n  clip\nend\nstyle card") != std::string::npos, "setThemeBody");
    check(!mkui::setThemeValue(text, 1, "x") && !mkui::setThemeValue(text, e[6].line, "x") && !mkui::setThemeBody(text, 3, {}), "theme edits refuse other lines");
    text = start;
    mkui::u32 line = mkui::addThemeEntry(text, ThemeKind::Color, "accent", "#ABCDEF");
    e = mkui::themeEntries(text);
    check(line == 5 && e[2].name == "accent" && e[2].line == 5, "addThemeEntry: after the last of its kind");
    line = mkui::addThemeEntry(text, ThemeKind::Font, "title", "Russo");
    e = mkui::themeEntries(text);
    check(!e.empty() && e.back().name == "title" && e.back().line == line, "addThemeEntry: the first of its kind goes to the end");
    check(mkui::removeThemeEntry(text, line) && mkui::removeThemeEntry(text, 5), "removeThemeEntry");
    e = mkui::themeEntries(text);
    check(e.size() == 8 && mkui::removeThemeEntry(text, e[6].line) && text.find("radius") == std::string::npos && text.find("style card") != std::string::npos, "removeThemeEntry: a whole style");
    std::string empty;
    check(mkui::addThemeEntry(empty, ThemeKind::Style, "s", "", {"clip"}) == 1 && empty == "style s\n  clip\nend\n", "addThemeEntry: into an empty file");
    std::string crlf = "color a #000000\r\nstyle s\r\n  clip\r\nend\r\n";
    mkui::setThemeValue(crlf, 1, "#111111");
    mkui::setThemeBody(crlf, 2, {"radius 1"});
    check(crlf == "color a #111111\r\nstyle s\r\n  radius 1\r\nend\r\n", "theme edits keep Windows line ends");
    e = mkui::themeEntries(start);
    check(mkui::themeNameTaken(e, ThemeKind::Number, "ink") && !mkui::themeNameTaken(e, ThemeKind::Style, "ink") && mkui::themeNameTaken(e, ThemeKind::Style, "card"), "themeNameTaken");
    check(mkui::validThemeName("panel.dark-2") && !mkui::validThemeName("a b") && !mkui::validThemeName("") && !mkui::validThemeName("$a"), "validThemeName");

    const std::string screen = "param tone $ink\nstyle own\n  fill $ink\nend\nboard b $wide 100\n  text t\n    content pay $ink now\n    color $ink\n    span 1 color $ink size $gap\n"
                               "    when {hp} < 0.2 color $line\n    when {on} fill $ink\n    outline 1 $ink\n  end\n  frame f\n    style own card\n    columns $gapfr $gap 10%\n"
                               "    shadow $lift\n    fill radial 0 0 $gap 1 $ink $line\n  end\n  use u ui/components/c.ui\n    with tone $ink\n    set label style card\n    set label color $ink\n  end\nend\n";
    const std::vector<mkui::ThemeRef> refs = mkui::themeRefs(screen, false);
    const auto count = [&](ThemeKind kind, const char* name) {
        return std::count_if(refs.begin(), refs.end(), [&](const mkui::ThemeRef& r) { return mkui::refersTo(r, kind, name); });
    };
    check(count(ThemeKind::Color, "ink") == 9, "themeRefs: a color, but not in a text");
    check(count(ThemeKind::Color, "line") == 2 && count(ThemeKind::Number, "gap") == 4 && count(ThemeKind::Number, "wide") == 1, "themeRefs: gradient, when, grid tracks");
    check(count(ThemeKind::Shadow, "lift") == 1 && count(ThemeKind::Style, "card") == 2 && count(ThemeKind::Style, "own") == 0, "themeRefs: shadows and styles; the file's own style isn't the theme's");
    text = start;
    check(mkui::renameThemeName(text, true, ThemeKind::Color, "ink", "night") == 5 && text.find("$ink") == std::string::npos && text.find("color night #101010") != std::string::npos,
          "renameThemeName: in the theme");
    text = start;
    check(mkui::renameThemeName(text, true, ThemeKind::Shadow, "lift", "up") == 2 && mkui::renameThemeName(text, true, ThemeKind::Style, "base", "root") == 2 && text.find("  style root\n") != std::string::npos,
          "renameThemeName: every layer of a shadow, a style another builds on");
    text = screen;
    check(mkui::renameThemeName(text, false, ThemeKind::Number, "gap", "space") == 4 && text.find("columns $spacefr $space 10%") != std::string::npos, "renameThemeName: in a screen");
    text = screen;
    check(mkui::renameThemeName(text, false, ThemeKind::Color, "ink", "night") == 9 && text.find("pay $ink now") != std::string::npos, "renameThemeName: texts stay");
}

void testReloadTheme() {
    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\ncolor a #FF0000\n";
    host.files["ui/t.ui"] = "@format ui 1\nboard t 100 100\n  frame f\n    size 10 10\n    fill $a\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    ui.open("ui/t.ui");
    ui.update({}, {0, 0, 100, 100}, 0.016);
    const bool red = !ui.render().empty() && ui.render()[0].color0 == mkui::rgba(255, 0, 0);
    host.files["ui/theme.ui"] = "@format ui 1\ncolor a #00FF00\n"; // the same file time: only reloadTheme sees it
    ui.reloadTheme();
    ui.update({}, {0, 0, 100, 100}, 0.016);
    check(red && !ui.render().empty() && ui.render()[0].color0 == mkui::rgba(0, 255, 0), "reloadTheme: open screens take the new color");
}

void testRaster() {
    using mkui::Quad;
    mkui::Canvas c;
    const mkui::AtlasPixels none;
    const auto is = [&](mkui::u32 x, mkui::u32 y, int r, int g, int b, int a) {
        const mkui::u8* p = c.at(x, y);
        return std::abs(p[0] - r) <= 1 && std::abs(p[1] - g) <= 1 && std::abs(p[2] - b) <= 1 && std::abs(p[3] - a) <= 1;
    };
    Quad q;
    q.rect[0] = 10, q.rect[1] = 10, q.rect[2] = 40, q.rect[3] = 20;
    q.color0 = mkui::rgba(200, 100, 50, 128);
    c.clear(64, 64);
    mkui::drawQuad(q, none, c);
    check(is(10, 10, 100, 50, 25, 128) && is(49, 29, 100, 50, 25, 128) && is(30, 20, 100, 50, 25, 128), "raster: a box fills its pixels, premultiplied");
    check(is(9, 10, 0, 0, 0, 0) && is(50, 20, 0, 0, 0, 0) && is(30, 30, 0, 0, 0, 0), "raster: nothing outside the box");
    mkui::drawQuad(q, none, c);
    check(is(30, 20, 150, 75, 37, 192), "raster: over what is there");
    mkui::flatten(c, mkui::rgba(0, 0, 255));
    check(is(0, 0, 0, 0, 255, 255) && is(30, 20, 150, 75, 101, 255), "raster: flatten");
    q.color0 = mkui::rgba(255, 255, 255);
    for (mkui::f32& r : q.radii) r = 10;
    q.strokeWidth = 4, q.strokeColor = mkui::rgba(255, 0, 0);
    c.clear(64, 64);
    mkui::drawQuad(q, none, c);
    check(is(10, 10, 0, 0, 0, 0) && is(11, 20, 255, 0, 0, 255) && is(30, 20, 255, 255, 255, 255), "raster: round corners and an inner border");
    q = {};
    q.rect[2] = 64, q.rect[3] = 64;
    q.clip[0] = 8, q.clip[1] = 0, q.clip[2] = 64, q.clip[3] = 64;
    q.color0 = mkui::rgba(0, 0, 0), q.color1 = mkui::rgba(255, 255, 255);
    q.flags = mkui::kQuadShape | mkui::kQuadLinear;
    q.gradient[2] = 1;
    c.clear(64, 64);
    mkui::drawQuad(q, none, c);
    check(is(7, 5, 0, 0, 0, 0) && is(8, 5, 34, 34, 34, 255) && is(63, 5, 253, 253, 253, 255), "raster: a gradient and a clip");
    q = {};
    q.rect[0] = 12, q.rect[1] = 27, q.rect[2] = 40, q.rect[3] = 10;
    q.color0 = mkui::rgba(255, 255, 255);
    q.rotation = 3.14159265f / 2;
    c.clear(64, 64);
    mkui::drawQuad(q, none, c);
    check(is(32, 14, 255, 255, 255, 255) && is(14, 32, 0, 0, 0, 0), "raster: rotated about its center");
    std::vector<mkui::u8> glyphs(static_cast<size_t>(mkui::kAtlasSize) * mkui::kAtlasSize, 255); // an empty glyph of 50 x 50 texels, all ink around it
    for (size_t y = 0; y < 52; ++y) std::fill_n(glyphs.begin() + static_cast<std::ptrdiff_t>((y + 99) * mkui::kAtlasSize + 99), 52, mkui::u8{0});
    mkui::AtlasPixels atlas;
    atlas.glyphs = glyphs.data();
    Quad g;
    g.rect[0] = 20, g.rect[1] = 20, g.rect[2] = 5, g.rect[3] = 5;
    g.uv[0] = g.uv[1] = 100.0f / mkui::kAtlasSize, g.uv[2] = g.uv[3] = 150.0f / mkui::kAtlasSize;
    g.color0 = mkui::rgba(255, 255, 255), g.flags = mkui::kQuadGlyph, g.sdfScale = 1;
    c.clear(64, 64);
    mkui::drawQuad(g, atlas, c);
    check(is(19, 22, 0, 0, 0, 0) && is(25, 22, 0, 0, 0, 0) && is(22, 19, 0, 0, 0, 0) && is(22, 25, 0, 0, 0, 0), "raster: a small glyph shows nothing of its neighbours in the atlas");
    const Quad small = mkui::scaledQuad(q, 0.5f);
    check(small.rect[0] == 6 && small.rect[3] == 5 && small.rotation == q.rotation, "scaledQuad");
}

void testTextChecks() {
    const mkui::u32 white = mkui::rgba(255, 255, 255), black = mkui::rgba(0, 0, 0), gray = mkui::rgba(119, 119, 119);
    check(std::fabs(mkui::contrastRatio(white, black) - 21.0f) < 0.01f && std::fabs(mkui::contrastRatio(gray, white) - 4.48f) < 0.01f, "contrastRatio: WCAG's own numbers");

    std::vector<mkui::u8> glyphs(static_cast<size_t>(mkui::kAtlasSize) * mkui::kAtlasSize, 255); // every glyph is a full block
    const mkui::AtlasPixels atlases{glyphs.data(), nullptr};
    std::vector<mkui::NodeBox> boxes(2);
    boxes[0].name = "board", boxes[0].visible = true, boxes[0].text = false, boxes[0].w = boxes[0].h = 100, boxes[0].depth = 0;
    boxes[1] = boxes[0];
    boxes[1].name = "label", boxes[1].text = true, boxes[1].depth = 1, boxes[1].fontSize = 20;
    mkui::Quad panel, letter;
    panel.rect[2] = panel.rect[3] = 100;
    panel.color0 = white;
    letter.rect[0] = letter.rect[1] = 20, letter.rect[2] = letter.rect[3] = 20;
    letter.flags = mkui::kQuadGlyph, letter.sdfScale = 10, letter.uv[2] = letter.uv[3] = 0.1f;
    letter.color0 = gray;
    const std::vector<mkui::u32> owner = {0, 1};
    mkui::ScreenInfo info;
    mkui::Canvas picture;
    const mkui::Viewport view{0, 0, 100, 100};
    const auto run = [&]() {
        const std::vector<mkui::TextFinding> f = mkui::checkTexts(boxes, {panel, letter}, owner, info, view, {}, &atlases, &picture);
        return f.size() == 1 ? f[0] : mkui::TextFinding{};
    };
    mkui::TextFinding f = run();
    check(f.box == 1 && f.low && !f.overGame && std::fabs(f.contrast - 4.48f) < 0.05f && f.behind == white && f.color == gray, "checkTexts: too little contrast on a panel");
    boxes[1].fontSize = 24;
    check(!run().low, "checkTexts: large text needs less");
    boxes[1].fontSize = 12;
    check(run().small && run().bad(), "checkTexts: small text");
    boxes[1].fontSize = 20;
    panel.color0 = mkui::rgba(0, 0, 0, 0);
    letter.color0 = white;
    f = run();
    check(!f.low && f.overGame && !f.bad() && std::fabs(f.best - 21.0f) < 0.1f && f.contrast < 1.01f, "checkTexts: over the game it depends on the picture");
    letter.strokeWidth = 2, letter.strokeColor = black;
    check(!run().overGame, "checkTexts: an outline settles it");
    letter.strokeWidth = 0;
    panel.color0 = mkui::rgba(0, 0, 0, 230);
    check(!run().overGame && !run().low, "checkTexts: a nearly solid panel is enough");
    panel.color0 = white;
    boxes[1].disabled = true;
    check(!run().low && run().contrast == 0.0f, "checkTexts: a disabled widget's text isn't measured");
    boxes[1].disabled = false;
    letter.color0 = black;
    letter.rect[0] = 90;
    check(run().offScreen, "checkTexts: over the edge of the screen");
    letter.clip[2] = 100;
    check(!run().offScreen, "checkTexts: clipped at the edge (a scroll area)");
    letter.clip[2] = 1e9f;
    letter.rect[0] = 200;
    check(mkui::checkTexts(boxes, {panel, letter}, owner, info, view, {}).empty(), "checkTexts: wholly outside isn't a problem");
}

void testComparePictures() {
    mkui::Canvas a, b;
    a.clear(200, 100, mkui::rgba(10, 20, 30));
    b = a;
    check(mkui::comparePictures(a, b).same(), "comparePictures: the same");
    const auto set = [&](mkui::u32 x, mkui::u32 y, int by) { b.pixels[(static_cast<size_t>(y) * 200 + x) * 4] = static_cast<mkui::u8>(10 + by); };
    set(5, 5, 6);
    check(mkui::comparePictures(a, b).same(), "comparePictures: rounding is let through");
    set(5, 5, 60), set(20, 9, 60), set(150, 80, 60);
    const mkui::PictureDiff d = mkui::comparePictures(a, b);
    check(d.pixels == 3 && d.regions.size() == 2 && d.regions[0].x == 5 && d.regions[0].y == 5 && d.regions[0].w == 16 && d.regions[0].h == 5 && d.regions[1].x == 150 && d.regions[1].w == 1,
          "comparePictures: one region per change");
    const mkui::Canvas shown = mkui::differencePicture(a, b);
    check(shown.at(5, 5)[0] == 255 && shown.at(6, 5)[0] < 100, "differencePicture: changes in red");
    b.clear(100, 100);
    check(mkui::comparePictures(a, b).size && !mkui::comparePictures(a, b).same(), "comparePictures: another size");
    std::vector<mkui::NodeBox> boxes(3);
    const char* names[] = {"board", "panel", "button"};
    for (size_t i = 0; i < 3; ++i) boxes[i].name = names[i], boxes[i].visible = true, boxes[i].depth = static_cast<mkui::u32>(i), boxes[i].x = boxes[i].y = 10.0f * static_cast<float>(i), boxes[i].w = boxes[i].h = 100.0f - 30.0f * static_cast<float>(i);
    check(mkui::nodeAround(boxes, {}, {25, 25, 20, 10}) == "button" && mkui::nodeAround(boxes, {}, {12, 12, 30, 30}) == "panel" && mkui::nodeAround(boxes, {}, {0, 0, 90, 90}).empty(),
          "nodeAround: the smallest node around a change");
}

void testQuadBoxes() {
    MemoryHost host;
    host.files["ui/t.ui"] = "@format ui 1\nboard t 100 100\n  frame a\n    size 10 10\n    fill #FF0000\n    stroke 1 #00FF00\n    shadow 0 1 2 0 #000000\n    frame b\n      size 5 5\n      fill #0000FF\n    end\n  end\n"
                            "  frame hidden\n    hidden\n    fill #FFFFFF\n  end\n  frame c\n    size 5 5\n    fill #00FF00\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    const mkui::ScreenId screen = ui.open("ui/t.ui");
    ui.update({}, {0, 0, 100, 100}, 0.016);
    const size_t quads = ui.render().size();
    const std::vector<mkui::NodeBox> boxes = ui.boxes(screen);
    std::string names;
    for (const mkui::u32 b : ui.quadBoxes()) names += boxes[b].name + " ";
    check(quads == ui.quadBoxes().size() && names == "a a b c ", "quadBoxes: the node each quad belongs to");
}

// ---------------------------------------------------------------- Prompts, safe area, shapes, virtual lists, tooltips, drag and drop, sweeps, masks, keys

// One screen with a value model, a pointer and a gamepad
void testNumbers() {
    MemoryHost host;
    mkui::Document doc;
    check(!mkui::parseDocument("@format ui 1\nboard t 100 100\n  frame a\n    size nan 10\n  end\nend\n", "ui/t.ui", doc, host) && doc.errors.size() == 1, "nan isn't a number");
    check(mkui::parseDocument("@format ui 1\nboard t 100 100\n  text a\n    maxLines 1e30\n    cell 1e30 2\n  end\nend\n", "ui/t.ui", doc, host) && doc.nodes[1].maxLines == 1000000000u &&
              doc.nodes[1].cellRow == 65535, "huge numbers stay in range");
}

struct Bench;
std::string textsOf(Bench& b, const char* only = nullptr);

struct Bench {
    struct PromptHost : MemoryHost {
        bool pad = false;
        bool actionInputs(const std::string& action, std::string& inputs) override {
            if (action == "confirm") inputs = pad ? "pad.A" : "key.Enter";
            else if (action == "move") inputs = pad ? "pad.LeftStick" : "key.W key.A key.S key.D";
            else if (action == "free") inputs.clear();
            else return false;
            return true;
        }
        bool decodeImage(const std::string&, mkui::u32& w, mkui::u32& h, std::vector<mkui::u8>& rgba) override {
            w = h = 4;
            rgba.assign(64, 255);
            return true;
        }
    } host;
    mkui::ValueModel vm;
    mkui::System ui{host, mkui::valueBinder()};
    mkui::ScreenId screen = 0;
    mkui::Viewport view{0, 0, 1000, 500};
    mkui::FrameInput in;

    void open(const std::string& text, const std::string& theme = {}) {
        if (!theme.empty()) host.files["ui/theme.ui"] = theme;
        host.files["ui/t.ui"] = text;
        screen = ui.open("ui/t.ui");
        ui.bind(screen, vm.model());
        frame();
    }
    const std::vector<mkui::Quad>& frame(double dt = 0.016) {
        ui.update(in, view, dt);
        in.mousePressed = in.up = in.down = in.left = in.right = in.confirm = in.back = in.pick = false;
        return ui.render();
    }
    void mouse(float x, float y, bool down, bool pressed = false) {
        in.mouse = in.mouseMoved = true;
        in.mouseX = x, in.mouseY = y, in.mouseDown = down, in.mousePressed = pressed;
        frame();
    }
    mkui::NodeBox box(const std::string& name, int which = 0) {
        for (const mkui::NodeBox& b : ui.boxes(screen))
            if (b.name == name && which-- == 0) return b;
        return {};
    }
    int count(const std::string& name) {
        int n = 0;
        for (const mkui::NodeBox& b : ui.boxes(screen)) n += b.name == name;
        return n;
    }
    std::string errors() {
        std::string out;
        for (const std::string& e : ui.info(screen).errors) out += e + "\n";
        return out;
    }
};

void testPrompts() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  text a\n    content Press <action:confirm> now\n  end\n  text b\n    content <action:move>\n  end\n"
           "  text c\n    content <action:free> <action:nope>\n  end\nend\n",
           "@format ui 1\nprompt pad.A ui/prompts/a.png\nprompt key.Enter Return\n");
    check(b.ui.textOf(b.screen, "a") == "Press <cap:Return> now", "a prompt shows the theme's text for the key");
    check(b.ui.textOf(b.screen, "b") == "<cap:W><cap:A><cap:S><cap:D>", "an action on several keys shows them all");
    check(b.ui.textOf(b.screen, "c") == "<cap:-> <cap:?>" && b.errors().find("no input action 'nope'") != std::string::npos, "nothing bound, and an unknown action (reported)");
    Bench brackets;
    brackets.open("@format ui 1\nboard t 1000 500\n  text a\n    content Settings (<action:free>)!\n  end\n  text b\n    content \xE8\xA8\xAD\xE5\xAE\x9A\xEF\xBC\x88<action:free>\xEF\xBC\x89\n  end\n"
                  "  text c\n    content Go (<action:confirm>)\n  end\nend\n", "@format ui 1\n");
    check(brackets.ui.textOf(brackets.screen, "a") == "Settings!" && brackets.ui.textOf(brackets.screen, "b") == "\xE8\xA8\xAD\xE5\xAE\x9A",
          "empty brackets go with a prompt that has nothing to show");
    check(brackets.ui.textOf(brackets.screen, "c") == "Go (<cap:Enter>)", "brackets around a bound action stay");
    b.host.pad = true;
    b.frame();
    check(b.ui.textOf(b.screen, "a") == "Press <img:ui/prompts/a.png> now", "with a gamepad the same text shows its picture");
    check(b.ui.textOf(b.screen, "b") == "<cap:L>", "a stick without a picture has a short name");
    int caps = 0;
    for (const mkui::Quad& q : b.ui.render()) caps += (q.flags & 0xF) == mkui::kQuadShape && q.strokeWidth > 0.0f;
    check(caps == 3, "a keycap is drawn for each input without a picture");
}

void testSafeArea() {
    Bench b;
    b.view = {0, 0, 1000, 500, {20, 60, 10, 40}};
    b.open("@format ui 1\nboard t 1000 500\n  safeArea\n  frame back\n    size fill fill\n    bleed\n  end\n  frame corner\n    pos 900 450\n    size 100 50\n"
           "    constraints right bottom\n  end\n  frame bar\n    bleed\n    size fill 100\n    safeArea\n    layout row\n    padding 5\n    frame first\n      size 10 fill\n    end\n  end\nend\n");
    check(near(b.box("back").w, 1000) && near(b.box("back").x, 0), "bleed goes to the edges");
    check(near(b.box("corner").x, 1000 - 60 - 100) && near(b.box("corner").y, 500 - 10 - 50), "a corner keeps out of what is covered");
    check(near(b.box("first").x, 45) && near(b.box("first").y, 25) && near(b.box("first").h, 70), "a layout's padding starts at the safe area");
    b.view.safe[1] = 0;
    b.ui.setSafeMargin(0.05f);
    b.frame();
    check(near(b.box("corner").x, 1000 - 50 - 100) && near(b.box("corner").y, 500 - 25 - 50), "a TV margin on every side, the larger of the two counts");
}

// "aspectRatio", conditions on the display, slots with names
void testShapes() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  frame wide\n    size 320 10\n    aspectRatio 16 9\n  end\n"
           "  frame col\n    pos 0 200\n    size 160 hug\n    layout column\n    frame card\n      size fill hug\n      aspectRatio 2\n    end\n    frame after\n      size 10 10\n    end\n  end\n"
           "  frame row\n    pos 200 200\n    size 300 100\n    layout row\n    frame tall\n      size hug fill\n      aspectRatio 1 2\n    end\n    frame rest\n      size fill fill\n    end\n  end\n"
           "  frame box\n    pos 600 0\n    size 300 100\n    layout column\n    frame inside\n      size fill fill\n      aspectRatio 1\n    end\n  end\n"
           "  frame line\n    pos 600 200\n    size 210 hug\n    layout row\n    gap 10\n    frame half\n      size fill hug\n      aspectRatio 1\n    end\n    frame half\n      size fill hug\n      aspectRatio 1\n    end\n  end\nend\n");
    check(near(b.box("wide").h, 180), "aspectRatio: the width gives the height");
    check(near(b.box("card").h, 80) && near(b.box("after").y, 280) && near(b.box("col").h, 90), "in a column at its width, and what follows moves");
    check(near(b.box("tall").w, 50) && near(b.box("rest").w, 250), "a hug width comes from the height");
    check(near(b.box("inside").w, 100) && near(b.box("inside").x, 700), "both fill: as large as fits, in the middle");
    check(near(b.box("half", 1).h, 100) && near(b.box("line").h, 100), "children sharing a row");

    Bench d;
    d.open("@format ui 1\nboard t 1000 500\n  frame a\n    size 100 100\n    at width < 600 size 50 50\n    at device phone hidden\n    at dpi >= 200 at landscape radius 9\n    at dpi >= 200 at landscape size 70 70\n  end\nend\n");
    check(near(d.box("a").w, 100) && d.errors().empty(), "a desktop of 1000 pixels: the plain lines");
    d.view.width = 500, d.view.height = 250;
    d.frame();
    check(near(d.box("a").w, 50), "at width: a narrow window");
    d.view.width = 1000, d.view.height = 500, d.view.dpi = 192;
    d.frame();
    check(near(d.box("a").w, 50), "and as many pixels on a dense display");
    d.view.width = 2000, d.view.height = 1000, d.view.dpi = 240;
    d.frame();
    check(near(d.box("a").w, 70), "two conditions: both hold");
    d.view.width = 1000, d.view.height = 2000;
    d.frame();
    check(near(d.box("a").w, 50), "one of them doesn't");
    d.view.device = mkui::DeviceClass::Phone;
    d.frame();
    check(!d.box("a").visible, "at device");
    mkui::Document doc;
    MemoryHost host;
    mkui::parseDocument("board t 10 10\n  frame a\n    at device toaster hidden\n    at width hidden\n    at portrait at hidden\n    at height >= 5 hidden\n    aspectRatio 0\n  end\nend\n", "t", doc, host);
    check(doc.errors.size() == 4, "conditions that aren't known are reported");
}

void testNamedSlots() {
    MemoryHost host;
    host.files["ui/card.ui"] = "@format ui 1\nboard card 200 200\n  layout column\n  frame head\n    slot head\n    size fill hug\n    layout row\n    frame mark\n      size 10 10\n    end\n  end\n  frame body\n    slot\n    size fill hug\n    layout column\n  end\n"
                               "  frame foot\n    slot foot\n    size fill hug\n    layout row\n  end\n  frame last\n    size 5 5\n  end\nend\n";
    host.files["ui/outer.ui"] = "@format ui 1\nboard outer 200 200\n  use inner ui/card.ui\n    frame line\n      into head\n      size 7 7\n      slot\n    end\n  end\nend\n";
    host.files["ui/s.ui"] = "@format ui 1\nboard t 1000 500\n  use c ui/card.ui\n    frame ok\n      into foot\n      size 20 20\n      frame okText\n        size 4 4\n      end\n    end\n    frame words\n      size 30 30\n    end\n"
                            "    frame title\n      into head\n      size 40 40\n      frame titleText\n        size 4 4\n      end\n    end\n    frame cancel\n      into foot\n      size 20 20\n    end\n  end\n  use o ui/outer.ui\n    frame deep\n      size 3 3\n    end\n  end\nend\n";
    mkui::Document doc;
    check(mkui::loadDocument("ui/s.ui", doc, host, nullptr) && doc.errors.empty(), "named slots load");
    const auto parentOf = [&](const char* name) -> std::string {
        for (const mkui::Node& n : doc.nodes)
            if (n.name == name) return n.parent < 0 ? "" : doc.nodes[static_cast<size_t>(n.parent)].name;
        return "?";
    };
    check(parentOf("ok") == "foot" && parentOf("cancel") == "foot" && parentOf("words") == "body" && parentOf("title") == "head", "each goes to the slot it names");
    check(parentOf("okText") == "ok" && parentOf("titleText") == "title" && parentOf("mark") == "head" && parentOf("last") == "c", "what is in them comes along, the rest stays");
    check(parentOf("line") == "head" && parentOf("deep") == "line", "a component gives a slot of its own on");
    bool sane = true;
    for (size_t i = 1; i < doc.nodes.size(); ++i) {
        const mkui::Node& n = doc.nodes[i];
        sane &= n.parent >= 0 && n.parent < static_cast<int>(i) && n.depth == doc.nodes[static_cast<size_t>(n.parent)].depth + 1 && doc.nodes[static_cast<size_t>(n.parent)].end >= n.end;
    }
    check(sane, "the order and the depths fit");
    host.files["ui/b.ui"] = "@format ui 1\nboard t 10 10\n  use c ui/card.ui\n    frame a\n      into nowhere\n    end\n  end\n  frame d\n    into head\n  end\nend\n";
    mkui::Document bad;
    mkui::loadDocument("ui/b.ui", bad, host, nullptr);
    check(bad.errors.size() == 2 && bad.errors[0].find("no slot 'nowhere'") != std::string::npos, "an unknown slot, and \"into\" outside a use");
}

// A tree that folds, a column that is resized
void testFolding() {
    Bench b;
    auto& rows = b.vm.list("rows");
    const auto fill = [&](std::initializer_list<std::pair<const char*, int>> all) {
        rows.clear();
        rows.resize(all.size());
        size_t i = 0;
        for (const auto& [name, depth] : all) rows[i].set("name", name), rows[i++].set("depth", depth);
    };
    fill({{"a", 0}, {"a1", 1}, {"a11", 2}, {"a2", 1}, {"b", 0}, {"c", 0}, {"c1", 1}});
    const std::string head = "@format ui 1\nboard t 1000 500\n  navigation\n  frame tree\n    size 600 hug\n    layout column\n    list rows\n    rowKey name\n",
                      row = "    frame row\n      size fill 30\n      layout row\n      button pick\n      indent depth 20\n      frame arrow\n        size 30 30\n        folds\n        visible {row.parent}\n        when {row.folded} opacity 0.5\n      end\n"
                            "      text name\n        content {name}\n      end\n    end\n  end\nend\n";
    b.open(head + "    foldBy depth\n" + row);
    check(b.errors().empty() && textsOf(b, "name") == "a a1 a11 a2 b c c1 ", "foldBy: everything shows at first");
    check(b.box("arrow", 0).visible && b.box("arrow", 1).visible && !b.box("arrow", 2).visible && !b.box("arrow", 4).visible, "row.parent: only rows with rows of their own");
    b.mouse(10, 10, true, true);
    b.mouse(10, 10, false);
    b.frame();
    check(textsOf(b, "name") == "a b c c1 ", "a press folds what belongs to the row");
    fill({{"z", 0}, {"a", 0}, {"a1", 1}, {"c", 0}, {"c1", 1}});
    b.ui.bind(b.screen, b.vm.model());
    b.frame();
    check(textsOf(b, "name") == "z a c c1 ", "by its rowKey it stays folded when the array changes");
    b.in.mouse = false, b.in.navigation = true;
    b.in.right = true, b.frame(), b.frame(); // the focus is still on the arrow that was pressed
    check(textsOf(b, "name") == "z a a1 c c1 ", "right on a folded row shows its rows");
    b.in.left = true, b.frame(), b.frame();
    check(textsOf(b, "name") == "z a c c1 ", "left folds them");

    Bench closed;
    std::swap(closed.vm, b.vm);
    closed.open(head + "    foldBy depth closed\n" + row);
    check(textsOf(closed, "name") == "z a c ", "foldBy ... closed");
    Bench bad;
    std::swap(bad.vm, closed.vm);
    bad.open(head + "    foldBy depth\n    sort name\n" + row);
    check(bad.errors().find("no \"sort\"") != std::string::npos, "a sorted tree is reported");

    Bench t;
    auto& cells = t.vm.list("rows");
    cells.resize(3);
    t.vm.set("nameWidth", 0.0f);
    t.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame head\n    size hug 30\n    layout row\n    frame title\n      size hug 30\n      layout row\n      sameWidth name\n      frame inner\n        size 100 30\n      end\n    end\n    frame grip\n      size 10 30\n      resizes name 40 300 nameWidth\n    end\n  end\n"
           "  frame table\n    pos 0 40\n    size 600 hug\n    layout column\n    list rows\n    frame row\n      size fill 30\n      layout row\n      frame cell\n        size hug 30\n        layout row\n        sameWidth name\n        frame small\n          size 60 30\n        end\n      end\n      frame next\n        size 10 30\n      end\n    end\n  end\nend\n");
    check(t.errors().empty() && near(t.box("cell").w, 100), "a column as wide as its widest cell");
    t.mouse(105, 10, true, true);
    t.mouse(155, 10, true);
    check(near(t.box("cell", 2).w, 150) && near(t.box("next", 1).x, 150) && near(t.box("grip").x, 150) && near(t.vm.getFloat("nameWidth"), 150), "dragging the handle widens it, and the field knows");
    t.mouse(0, 10, true);
    check(near(t.box("cell").w, 40), "no narrower than it may be, though the text is wider");
    t.mouse(0, 10, false);
    check(!t.ui.actions().empty() && !t.ui.actions().back().dragging, "one more action when it is let go");
    t.vm.set("nameWidth", 220.0f);
    t.frame();
    check(near(t.box("cell").w, 220), "a width from the field");
    t.vm.set("nameWidth", 0.0f);
    t.frame();
    check(near(t.box("cell").w, 100), "0: its own again");
}

// Virtual rows with heights of their own
void testRowHeights() {
    Bench b;
    auto& items = b.vm.list("items");
    const auto tall = [](size_t i) { return i % 3 == 0; }; // 50 high, the others 20
    items.resize(900);
    for (size_t i = 0; i < items.size(); ++i) items[i].set("id", static_cast<int>(i)), items[i].set("big", tall(i));
    b.open("@format ui 1\nboard t 1000 500\n  frame area\n    size 400 200\n    scroll\n    frame rows\n      size fill hug\n      layout column\n      gap 10\n      list items\n      rowKey id\n      virtual\n      frame row\n        size fill hug\n        layout column\n"
           "        button pick\n        frame one\n          size 10 20\n        end\n        frame two\n          size 10 30\n          visible {big}\n        end\n      end\n    end\n  end\nend\n");
    check(b.errors().empty() && b.count("row") < 24, "rows of any height in a virtual column");
    check(near(b.box("row", 1).y, 60) && near(b.box("row", 3).y, 120) && near(b.box("row", 3).h, 50), "each is as high as it needs");
    const float all = 300 * 50 + 600 * 20 + 900 * 10 - 10;
    check(std::fabs(b.box("rows").h - all) < all * 0.1f, "the list is about as tall as all of them");
    b.in.mouse = true, b.in.mouseX = 100, b.in.mouseY = 100;
    bool whole = true;
    for (int i = 0; i < 120; ++i) {
        b.in.wheel = i < 60 ? -3.0f : 3.0f;
        b.frame();
        float lowest = 0;
        for (const mkui::NodeBox& n : b.ui.boxes(b.screen))
            if (n.name == "row") lowest = std::max(lowest, n.y + n.h);
        whole &= lowest >= 199.0f;
    }
    check(whole, "scrolled down and up: rows everywhere");
    b.in.wheel = 0;
    b.frame();
    check(near(b.box("row", 0).y, 0) || b.box("row", 0).y < 0, "and back at the start");
    b.in.wheel = -100;
    b.frame();
    b.in.wheel = 0;
    b.frame();
    // Five rows more at the front: what is in view stays there
    const auto clicked = [&] {
        b.mouse(100, 100, true, true);
        b.mouse(100, 100, false);
        return b.ui.actions().empty() ? -1 : b.ui.actions()[0].listIndex;
    };
    const int was = clicked();
    std::vector<mkui::ValueModel> more(905);
    for (size_t i = 0; i < more.size(); ++i) more[i].set("id", static_cast<int>(i) - 5), more[i].set("big", i >= 5 && tall(i - 5));
    items = std::move(more);
    b.ui.bind(b.screen, b.vm.model());
    b.frame();
    b.frame();
    check(was > 100 && clicked() == was + 5, "rows added in front don't move the view");
}

void testMap() {
    Bench b;
    auto& foes = b.vm.list("foes");
    foes.resize(3);
    const float at[3][2] = {{110, 200}, {100, 230}, {400, 200}};
    for (size_t i = 0; i < 3; ++i) foes[i].set("x", at[i][0]), foes[i].set("y", at[i][1]);
    b.vm.set("px", 100.0f), b.vm.set("py", 200.0f), b.vm.set("zoom", 2.0f), b.vm.set("heading", 0.0f);
    b.open("@format ui 1\nboard t 1000 500\n  frame map\n    size 200 200\n    clip\n    layout map px py zoom turn heading\n    frame ground\n      mapAt 100 200\n      mapSize 50 40\n      fill #00FF00\n    end\n    frame me\n      pos 95 95\n      size 10 10\n    end\n"
           "    frame flag\n      size 10 10\n      mapAt 100 1000 edgeCircle\n    end\n  end\n  frame foes\n    size 200 200\n    list foes\n    layout map px py zoom turn heading\n    frame foe\n      size 10 10\n      mapAt x y edge\n    end\n  end\nend\n");
    check(b.errors().empty() && near(b.box("foe", 0).x, 115) && near(b.box("foe", 0).y, 95), "10 to the east at 2 units each, around its middle");
    check(near(b.box("foe", 1).y, 155) && near(b.box("foe", 2).x, 190), "one far away stays at the edge");
    check(near(b.box("ground").w, 100) && near(b.box("ground").h, 80) && near(b.box("ground").x, 50), "mapSize: as large as in the world");
    check(near(b.box("me").x, 95) && near(b.box("flag").y, 190), "a child without mapAt lies where it lies");
    b.vm.set("heading", 90.0f);
    b.frame();
    check(near(b.box("foe", 0).x, 95) && near(b.box("foe", 0).y, 115), "a quarter turn: east is down");
    bool turned = false;
    for (const mkui::Quad& q : b.ui.render()) turned |= q.color0 == 0xFF00FF00u && near(q.rotation, 1.5707963f);
    check(turned, "the ground turns with it");
    Bench bad;
    bad.open("@format ui 1\nboard t 100 100\n  frame a\n    mapAt 1 2\n  end\nend\n");
    check(bad.errors().find("layout map") != std::string::npos, "mapAt outside a map is reported");
}

void testFocusGroups() {
    Bench b;
    const auto button = [](const char* name, int x, int y) {
        return std::string("    frame ") + name + "\n      pos " + std::to_string(x) + " " + std::to_string(y) + "\n      size 40 40\n      button " + name + "\n    end\n";
    };
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  firstFocus l1\n  frame left\n    size 100 300\n    focusGroup\n" + button("l1", 0, 0) + button("l2", 0, 100) + button("l3", 0, 200) +
           "  end\n  frame right\n    pos 300 0\n    size 100 300\n    focusGroup\n" + button("r1", 0, 0) + button("r2", 0, 100) + "  end\n  frame below\n    pos 0 400\n    size 500 100\n" + button("under", 100, 0) + "  end\nend\n");
    b.in.navigation = true;
    const auto focus = [&] { return b.ui.info(b.screen).focus; };
    b.in.down = true, b.frame();
    b.in.down = true, b.frame();
    b.in.down = true, b.frame();
    check(focus() == "l3", "down the first group");
    b.in.right = true, b.frame();
    b.in.up = true, b.frame();
    check(focus() == "r1", "over to the other one");
    b.in.left = true, b.frame();
    check(focus() == "l3", "back to where the focus was, not to the nearest");
    b.in.right = true, b.frame();
    check(focus() == "r1", "there too");
    b.in.tab = 1, b.frame(), b.in.tab = 0;
    check(focus() == "under", "Tab passes a group as one");
    b.in.tab = 1, b.frame(), b.in.tab = 0;
    check(focus() == "l3", "and comes back to its last one");
}

void testFingers() {
    Bench b;
    b.vm.set("a", 0.0f), b.vm.set("b", 0.0f);
    b.open("@format ui 1\nboard t 1000 500\n  frame a\n    size 200 40\n    slider a 0 100 0\n  end\n  frame b\n    pos 0 100\n    size 200 40\n    slider b 0 100 0\n  end\n  frame fire\n    pos 500 0\n    size 100 100\n    button fire\n    on pressed opacity 0.5\n    transition 0\n    fill #FF0000\n  end\nend\n");
    b.in.touch = true;
    b.mouse(50, 20, true, true);
    mkui::FrameInput::Finger fingers[2] = {{7, 100, 120}, {9, 550, 50}};
    b.in.fingers = fingers, b.in.fingerCount = 2;
    b.frame();
    fingers[0].x = 150;
    b.mouse(20, 20, true);
    check(near(b.vm.getFloat("a"), 10) && near(b.vm.getFloat("b"), 75), "two sliders at once");
    bool held = false;
    for (const mkui::Quad& q : b.ui.render()) held |= (q.color0 & 0xFFFFFF) == 0xFF && (q.color0 >> 24) < 200;
    check(held && b.ui.wantsFinger(9) && !b.ui.wantsFinger(3), "a third finger holds a button down");
    b.in.fingerCount = 1;
    b.frame();
    bool fired = false;
    for (const mkui::Action& a : b.ui.actions()) fired |= a.name == "fire";
    check(fired && b.ui.wantsFinger(7) && !b.ui.wantsFinger(9), "lifted: it is pressed");
    fingers[0] = {8, 550, 50};
    b.frame();
    fingers[0].x = 900;
    b.frame();
    b.in.fingerCount = 0;
    b.frame();
    fired = false;
    for (const mkui::Action& a : b.ui.actions()) fired |= a.name == "fire";
    check(!fired, "slid off it: nothing");
}

void testAtLines() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  at portrait size 500 1000\n  frame row\n    size 400 100\n    layout row wrap\n    at portrait layout column\n    at portrait size 100 400\n"
           "    shadow 0 0 4 0 #000000\n    at aspect >= 2.5 hidden\n    at portrait shadow 0 0 9 0 #000000\n    frame a\n      size 50 50\n    end\n    frame b\n      size 50 50\n    end\n  end\nend\n");
    check(near(b.box("b").x, 50) && near(b.box("row").w, 400), "landscape: the plain lines");
    b.view = {0, 0, 500, 1000};
    b.frame();
    check(near(b.box("b").x, 0) && near(b.box("b").y, 50) && near(b.box("row").h, 400), "portrait: a column of another size");
    check(near(b.ui.info(b.screen).scale, 1.0f), "portrait: the board's own size on that shape");
    int shadows = 0;
    for (const mkui::Quad& q : b.ui.render()) shadows += (q.flags & 0xF) == mkui::kQuadShadow;
    check(shadows == 1, "a shadow in an at line replaces the node's");
    b.view = {0, 0, 1500, 500};
    b.frame();
    check(!b.box("row").visible, "a condition on the aspect");
    b.view = {0, 0, 1000, 500};
    b.frame();
    check(b.box("row").visible && near(b.box("b").x, 50) && b.errors().empty(), "and back");
    MemoryHost host;
    mkui::Document doc;
    mkui::parseDocument("board t 10 10\n  frame a\n    at sideways pos 1 1\n    at portrait style x\n    at portrait nope 1\n    on hover at portrait fill #FFFFFF\n  end\nend\n", "t", doc, host);
    check(doc.errors.size() == 4, "bad at lines are reported");
}

const char* kLongList = "@format ui 1\nboard t 1000 500\n  navigation\n  frame area\n    size 400 200\n    scroll\n    frame rows\n      size fill hug\n      layout column\n      gap 10\n"
                        "      padding 5\n      list items\n      virtual\n      frame row\n        size fill 30\n        button pick\n        text label\n          content {name}\n        end\n      end\n    end\n  end\n"
                        "  frame other\n    pos 500 0\n    size 50 50\n    button other\n  end\nend\n";

void testVirtualList() {
    Bench b;
    auto& items = b.vm.list("items");
    items.resize(1000);
    for (size_t i = 0; i < items.size(); ++i) items[i].set("name", "row " + std::to_string(i));
    b.open(kLongList);
    check(b.count("row") <= 16 && b.count("row") >= 6, "only the rows in view and a few more are made");
    check(near(b.box("rows").h, 1000 * 40 - 10 + 10) && b.errors().empty(), "the list is as tall as all of them");
    b.in.mouse = true, b.in.mouseX = 100, b.in.mouseY = 100, b.in.wheel = -100; // 6000 down
    b.frame();
    b.in.wheel = 0;
    b.frame();
    bool there = false;
    for (const mkui::NodeBox& n : b.ui.boxes(b.screen)) there |= n.name == "row" && near(n.y, 5 + 150 * 40 - 6000);
    check(there && b.count("row") < 16, "scrolled: the rows there, at their place");
    check(b.ui.textOf(b.screen, "label") == "row 146" || b.ui.textOf(b.screen, "label") == "row 147", "rows show their own item");
    b.mouse(100, 20, true, true);
    b.mouse(100, 20, false);
    check(!b.ui.actions().empty() && b.ui.actions()[0].name == "pick" && b.ui.actions()[0].listIndex == 150, "a click gives the item's index");
    // The focus walks on through rows that aren't made yet, and comes back after the wheel took its row away
    b.in.mouse = false, b.in.navigation = true;
    for (int i = 0; i < 40; ++i) b.in.down = true, b.frame();
    b.in.confirm = true;
    b.frame();
    check(!b.ui.actions().empty() && b.ui.actions()[0].listIndex == 190, "40 steps down is 40 rows down");
    b.in.mouse = true, b.in.mouseX = 100, b.in.mouseY = 100, b.in.wheel = 1000;
    b.frame();
    b.in.wheel = 0;
    b.frame();
    check(b.ui.info(b.screen).focus.empty(), "its row is gone after scrolling away");
    b.in.mouse = false, b.in.down = true;
    b.frame();
    b.in.confirm = true;
    b.frame();
    check(!b.ui.actions().empty() && b.ui.actions()[0].listIndex == 191, "the next step goes on from where it was");
    items.resize(3);
    b.ui.bind(b.screen, b.vm.model());
    b.frame();
    b.frame();
    check(b.count("row") == 3, "a list that got short");

    Bench grid;
    grid.vm.list("items").resize(500);
    grid.open("@format ui 1\nboard t 1000 500\n  frame area\n    size 330 200\n    scroll\n    frame cells\n      size fill hug\n      layout row wrap\n      gap 10\n      list items\n      virtual\n"
              "      frame cell\n        size 100 50\n      end\n    end\n  end\nend\n");
    check(near(grid.box("cells").h, 167 * 60 - 10), "wrapped cells: 3 on a line, 167 lines");
    check(near(grid.box("cell", 4).x, 110) && near(grid.box("cell", 4).y, 60) && grid.count("cell") < 30, "cells go line by line");

    Bench bad;
    bad.vm.list("items").resize(40);
    bad.open("@format ui 1\nboard t 1000 500\n  frame rows\n    size 100 100\n    layout column\n    list items\n    virtual\n    frame row\n      size fill 30\n    end\n  end\nend\n");
    check(bad.errors().find("needs a scroll area") != std::string::npos && bad.count("row") == 40, "without a scroll area it is reported and every row is made");
}

// A row measures what it holds at the widths it will have there
void testRowMeasuring() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  frame row\n    size 330 hug\n    layout row\n    align center\n    frame side\n      size 100 20\n    end\n    frame cells\n      size fill hug\n      layout row wrap\n      gap 10\n"
           "      frame c\n        size 100 50\n      end\n      frame c\n        size 100 50\n      end\n      frame c\n        size 100 50\n      end\n    end\n  end\nend\n");
    check(near(b.box("cells").h, 110) && near(b.box("row").h, 110), "a fill child of a row is as high as its lines at its width");
    check(near(b.box("side").y, 45) && near(b.box("c", 2).y, 60), "and the row lines up with that height");

    Bench area;
    area.vm.list("items").resize(9);
    area.open("@format ui 1\nboard t 1000 500\n  frame area\n    size 330 100\n    layout column\n    scroll\n    frame cells\n      size fill hug\n      layout row wrap\n      gap 10\n      list items\n"
              "      frame cell\n        size 100 50\n      end\n    end\n    frame after\n      size 10 10\n    end\n  end\nend\n");
    check(near(area.box("cells").h, 170) && near(area.box("after").y, 170), "wrapped cells: as high as their lines, without \"virtual\" too");
}

void testTooltip() {
    Bench b;
    auto& items = b.vm.list("items");
    items.resize(3);
    for (size_t i = 0; i < 3; ++i) items[i].set("name", "item " + std::to_string(i));
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame rows\n    size 100 90\n    layout column\n    list items\n    frame row\n      size fill 30\n      button go\n      tooltip tip About {name}\n    end\n  end\n"
           "  frame tip\n    size 200 40\n    fill #000000\n    text words\n      content {tooltip}\n    end\n    text direct\n      content {name}\n    end\n    frame bubble\n      size hug hug\n      layout row\n      padding 5\n      frame in\n        size 50 20\n      end\n    end\n  end\nend\n");
    check(!b.box("tip").visible && b.errors().empty(), "a tooltip isn't there by itself");
    b.mouse(50, 45, false);
    check(!b.box("tip").visible, "not at once");
    b.frame(0.5);
    b.frame();
    check(b.box("tip").visible && near(b.box("tip").x, 66) && near(b.box("tip").y, 69), "after a moment, by the pointer");
    check(b.ui.textOf(b.screen, "words") == "About item 1" && b.ui.textOf(b.screen, "direct") == "item 1", "about the row pointed at");
    check(near(b.box("tip").w, 200) && near(b.box("bubble").w, 60) && near(b.box("bubble").h, 30), "a frame that fits its content does so when it shows");
    b.mouse(50, 45, true, true);
    check(!b.box("tip").visible, "a click closes it");
    b.mouse(500, 400, false);
    b.in.mouse = b.in.mouseMoved = false, b.in.navigation = true;
    b.in.down = true;
    b.frame();
    b.in.down = true;
    b.frame();
    b.frame(0.5);
    b.frame();
    check(b.box("tip").visible && near(b.box("tip").x, 0) && b.box("tip").y > 30, "under the focused node with a gamepad");
}

void testDragDrop() {
    Bench b;
    auto& items = b.vm.list("slots");
    items.resize(4);
    for (size_t i = 0; i < 4; ++i) items[i].set("full", i != 2);
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame slots\n    layout row\n    gap 10\n    list slots\n    frame slot\n      size 50 50\n      fill #202020\n      drag item full\n      drop item swap\n"
           "      on dragged opacity 0.2\n      on drop fill #FFFFFF\n    end\n  end\n  frame bin\n    pos 500 0\n    size 100 100\n    drop item throw\n  end\n  frame other\n    pos 700 0\n    size 100 100\n    drop tool nope\n  end\nend\n");
    const size_t before = b.ui.render().size();
    b.mouse(20, 20, true, true);
    b.mouse(25, 20, true);
    check(b.ui.render().size() == before, "a small move carries nothing");
    b.mouse(140, 20, true); // over slot 2
    check(b.ui.render().size() == before + 1 && near(b.ui.render().back().rect[0], 120), "a copy follows the pointer");
    b.mouse(140, 20, false);
    check(b.ui.actions().size() == 1 && b.ui.actions()[0].name == "swap" && b.ui.actions()[0].listIndex == 2 && b.ui.actions()[0].dragIndex == 0 &&
              b.ui.actions()[0].dragNode == "slot" && b.ui.actions()[0].dragScreen == b.screen,
          "dropping tells what went where");
    b.mouse(140, 20, true, true); // empty: its field is off
    b.mouse(520, 20, true);
    b.mouse(520, 20, false);
    check(b.ui.actions().empty(), "a slot whose field is off can't be carried");
    b.mouse(20, 20, true, true);
    b.mouse(720, 20, true);
    b.mouse(720, 20, false);
    check(b.ui.actions().empty() && b.ui.render().size() == before, "another group doesn't take it");
    // With a gamepad: confirm picks up, moves go between places it can go, confirm drops, back puts it back
    b.in.mouse = b.in.mouseMoved = false, b.in.navigation = true;
    b.in.right = true;
    b.frame();
    const auto press = [&](bool mkui::FrameInput::*key) { b.in.*key = true, b.frame(); };
    press(&mkui::FrameInput::confirm);
    press(&mkui::FrameInput::right);
    press(&mkui::FrameInput::back);
    check(b.ui.actions().empty() && b.ui.info(b.screen).focus == "slot", "back puts it back");
    press(&mkui::FrameInput::left);
    press(&mkui::FrameInput::left);
    press(&mkui::FrameInput::left);
    press(&mkui::FrameInput::confirm);
    for (int i = 0; i < 4; ++i) press(&mkui::FrameInput::right); // slots 1 to 3, the bin
    press(&mkui::FrameInput::confirm);
    check(b.ui.actions().size() == 1 && b.ui.actions()[0].name == "throw" && b.ui.actions()[0].node == "bin" && b.ui.actions()[0].dragIndex == 0, "a gamepad carries it too");
}

// Devanagari and Thai (MKUI_HARFBUZZ): tests/fonts holds those blocks of Noto Sans
void testShaping() {
    if (!mkui::Atlas::shapes()) return;
    FontHost host;
    for (const char* name : {"Devanagari", "Thai"}) {
        std::ifstream file(std::string(MKUI_SOURCE_DIR "/tests/fonts/") + name + ".ttf", std::ios::binary);
        host.files[std::string("fonts/") + name + ".ttf"] = std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    host.fontFiles = {"a.ttf", "Devanagari.ttf", "Thai.ttf"};
    mkui::Atlas atlas;
    atlas.setHost(&host);
    mkui::Node node;
    node.text.size = 40.0f;
    mkui::Shaped s;
    const auto shape = [&](const char* text, bool plain = false) { mkui::shapeGlyphs(node, text, atlas, s, 0.0f, plain); };
    const auto visible = [&](size_t i) { return !s.glyphs[i].hidden; };

    shape("\u0915\u093F"); // ka, vowel i: the vowel is drawn before the letter it follows
    check(s.glyphs.size() == 2 && visible(0) && visible(1) && s.glyphs[1].joined && s.glyphs[0].font != atlas.font("a"), "a Devanagari syllable is one cluster");
    const mkui::u32 first = s.glyphs[0].drawn;
    const mkui::u32 ka = mkui::kGlyphCode;
    check(first != 0 && first != ka && s.glyphs[0].shift < s.glyphs[1].shift + s.glyphs[0].advance, "the letters draw the font's glyphs");
    shape("\u093F");
    const mkui::u32 vowel = s.glyphs.empty() ? 0 : s.glyphs.back().drawn;
    shape("\u0915");
    const mkui::u32 letter = s.glyphs[0].drawn;
    shape("\u0915\u093F");
    check(s.glyphs[0].drawn != letter && s.glyphs[1].drawn == letter && vowel != 0, "the vowel sign moves in front");

    shape("\u0915\u094D\u0937"); // k, virama, ssa: one conjunct
    check(s.glyphs.size() == 3 && visible(0) && !visible(1) && !visible(2) && s.glyphs[1].joined && s.glyphs[2].joined, "a conjunct is one glyph for three letters");
    check(std::abs(s.glyphs[0].advance - s.glyphs[2].advance) < 0.01f && s.glyphs[2].advance > 0.0f, "its letters share the width, for the caret");

    shape("\u0915\u094D\u0937", true);
    check(s.glyphs.size() == 3, "a text input keeps a glyph a letter");

    shape("\u0E19\u0E49\u0E33"); // Thai "water": sara am is two marks
    check(s.glyphs.size() == 3, "Thai keeps a glyph a letter");
    size_t glyphs = 0;
    for (const mkui::ShapedGlyph& g : s.glyphs) glyphs += g.hidden ? 0u : 1u;
    check(glyphs + s.extra.size() == 4, "glyphs beyond one a letter are drawn too");

    shape("\u0E01\u0E34\u0E19 \u0E40\u0E01"); // lines don't part a mark from its letter, nor a vowel written first
    check(s.glyphs.size() == 6 && s.glyphs[1].joined && s.glyphs[5].joined && !s.glyphs[4].joined, "Thai breaks between clusters only");
    mkui::breakLines(node, s, 1.0f, -1.0f, atlas);
    bool whole = true;
    for (const mkui::ShapedLine& line : s.lines) whole &= line.begin >= s.glyphs.size() || !s.glyphs[line.begin].joined;
    check(whole && s.lines.size() > 1, "no line starts inside a cluster");

    shape("abc \u0915\u093F <b>");
    check(s.glyphs[0].drawn == 0 && !s.glyphs[0].hidden, "other letters are as before");

    host.files["ui/t.ui"] = "@format ui 1\nboard t 600 200\n  text a\n    pos 10 10\n    size 500 80\n    content \u0915\u094D\u0937\u093F \u0E19\u0E49\u0E33\n    fontSize 40\n    color #FFFFFF\n  end\nend\n";
    NoBinder binder;
    mkui::System ui(host, binder);
    ui.open("ui/t.ui");
    const mkui::Canvas canvas = drawn(ui, host, 600, 200);
    int lit = 0;
    for (mkui::u32 y = 0; y < 100; ++y)
        for (mkui::u32 x = 0; x < 300; ++x) lit += canvas.at(x, y)[0] > 128 ? 1 : 0;
    check(lit > 100 && host.warnings == 0, "shaped text is drawn");
    size_t letters = 0;
    for (const mkui::Quad& q : ui.render()) letters += (q.flags & 0xFFFFu) == mkui::kQuadGlyph ? 1u : 0u;
    check(letters == 6, "with all their glyphs: two of the conjunct and its vowel, four of the Thai word");
    if (const char* out = std::getenv("MKUI_SHAPING_PICTURE")) {
        std::ofstream raw(out, std::ios::binary);
        raw << "P5 600 200 255\n";
        for (mkui::u32 y = 0; y < 200; ++y)
            for (mkui::u32 x = 0; x < 600; ++x) raw.put(static_cast<char>(canvas.at(x, y)[0]));
    }
}

void testLiveAndParticles() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  image portrait\n    pos 0 0\n    size 100 100\n    src live:face\n  end\n"
           "  frame confetti\n    pos 500 250\n    size 0 0\n    particles 10 1\n    particleBurst 20\n    particleColor #FF0000 #FF000000\n"
           "    particleSpeed 100\n    particleSize 8\n  end\nend\n");
    const auto count = [&](mkui::u32 kind) {
        int n = 0;
        for (const mkui::Quad& q : b.ui.render()) n += (q.flags & mkui::kQuadKinds) == kind;
        return n;
    };
    b.frame();
    check(count(mkui::kQuadImage) == 0, "a live picture not given yet draws nothing");
    check(count(mkui::kQuadShape) >= 20, "a burst at once");
    std::vector<mkui::u8> red(4 * 4 * 4, 255);
    b.ui.setPicture("face", 4, 4, red.data());
    check(count(mkui::kQuadImage) == 1, "given, it is drawn");
    const float u = [&] {
        for (const mkui::Quad& q : b.ui.render())
            if ((q.flags & mkui::kQuadKinds) == mkui::kQuadImage) return q.uv[0];
        return -1.0f;
    }();
    b.ui.setPicture("face", 4, 4, red.data());
    bool same = false;
    for (const mkui::Quad& q : b.ui.render())
        if ((q.flags & mkui::kQuadKinds) == mkui::kQuadImage) same = q.uv[0] == u;
    check(same, "a new frame of the same size keeps its place");
    b.ui.setPicture("face", 0, 0, nullptr);
    check(count(mkui::kQuadImage) == 0, "taken away");
    for (int i = 0; i < 180; ++i) b.frame();
    const int steady = count(mkui::kQuadShape);
    check(steady >= 8 && steady <= 12, "then ten a second that live a second");
    b.ui.setReducedMotion(true);
    b.frame();
    check(count(mkui::kQuadShape) == 0, "none with reduced motion");
}

void testMasks() {
    Bench b;
    b.host.files["ui/hex.png"] = "png";
    b.vm.set("ready", 0.25f);
    b.open("@format ui 1\nboard t 1000 500\n  frame ring\n    size 100 100\n    fill #FF0000\n    sweepField ready\n    frame inside\n      pos 60 60\n      size 10 10\n      fill #00FF00\n    end\n  end\n"
           "  frame round\n    pos 200 0\n    size 100 100\n    radius 50\n    clip round\n    frame full\n      size 100 100\n      fill #0000FF\n      button hit\n    end\n  end\n"
           "  frame hex\n    pos 400 0\n    size 100 100\n    fill #FFFFFF\n    mask ui/hex.png\n  end\n  frame none\n    pos 600 0\n    size 50 50\n    fill #FFFFFF\n    sweep 0\n  end\nend\n");
    const std::vector<mkui::Quad> quads = b.ui.render();
    check(quads.size() == 7 && (quads[0].flags & 0xF) == mkui::kQuadMask && (quads[2].flags & 0xF) == mkui::kQuadMask, "three masks in front of four quads");
    mkui::Canvas c;
    c.clear(1000, 500);
    std::vector<mkui::u8> white(static_cast<size_t>(mkui::kAtlasSize) * mkui::kAtlasSize * 4, 255);
    mkui::drawQuads(quads, {nullptr, white.data()}, c);
    const auto alpha = [&](unsigned x, unsigned y) { return static_cast<int>(c.at(x, y)[3]); };
    check(alpha(75, 25) == 255 && alpha(25, 25) == 0 && alpha(75, 75) == 0 && alpha(25, 75) == 0, "a quarter from the top, clockwise");
    check(c.at(65, 65)[1] == 255, "what is inside a swept node stays whole");
    check(alpha(205, 5) == 0 && alpha(250, 50) == 255 && alpha(250, 1) == 255, "clip round cuts the children to the corners");
    check(alpha(450, 50) == 255 && alpha(620, 20) == 0, "a picture mask, and a sweep of nothing");
    mkui::DrawList list;
    mkui::tessellate(quads, list);
    float area = 0, wrong = 0;
    for (size_t i = 0; i + 2 < list.indices.size(); i += 3) {
        const mkui::DrawVertex &p = list.vertices[list.indices[i]], &q = list.vertices[list.indices[i + 1]], &r = list.vertices[list.indices[i + 2]];
        if (p.x > 101 || (p.color & 0xFF) != 0xFF) continue; // the red ring's
        area += std::fabs((q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y)) * 0.5f;
        for (const mkui::DrawVertex* v : {&p, &q, &r}) wrong = std::max(wrong, std::max(50.0f - v->x, v->y - 50.0f));
    }
    check(std::fabs(area - 2500) < 5 && wrong < 0.01f, "triangles are cut to the sweep");
    b.mouse(203, 3, true, true);
    b.mouse(203, 3, false);
    check(b.ui.actions().empty(), "a click on a cut corner goes through");
    b.vm.set("ready", 0.75f);
    const std::vector<mkui::Quad> more = b.frame();
    c.clear(1000, 500);
    mkui::drawQuads(more, {nullptr, white.data()}, c);
    check(alpha(75, 25) == 255 && alpha(75, 75) == 255 && alpha(25, 75) == 255 && alpha(25, 25) == 0, "three quarters");
    list.clear();
    mkui::tessellate(more, list);
    area = 0;
    for (size_t i = 0; i + 2 < list.indices.size(); i += 3) {
        const mkui::DrawVertex &p = list.vertices[list.indices[i]], &q = list.vertices[list.indices[i + 1]], &r = list.vertices[list.indices[i + 2]];
        if (p.x < 101 && (p.color & 0xFF) == 0xFF) area += std::fabs((q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y)) * 0.5f;
    }
    check(std::fabs(area - 7500) < 10, "and in triangles");
}

void testBlendInvert() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  frame back\n    size 200 100\n    fill #FF4000\n  end\n  frame flash\n    size 100 100\n    fill #FFFFFF\n    blend invert\n    shadow 500 0 4 0 #000000\n"
           "    frame child\n      size 10 10\n      fill #00FF00\n    end\n  end\n  frame half\n    pos 100 0\n    size 50 100\n    fill #FFFFFF\n    opacity 0.5\n    radius 4\n    blend invert\n  end\nend\n");
    const std::vector<mkui::Quad> quads = b.ui.render();
    int inverted = 0;
    for (const mkui::Quad& q : quads) inverted += (q.flags & mkui::kQuadInvert) != 0;
    check(quads.size() == 5 && inverted == 2, "blend invert: the node's own shape, not its shadow or children");
    mkui::Canvas c;
    c.clear(1000, 500);
    mkui::drawQuads(quads, {nullptr, nullptr}, c);
    const auto is = [&](unsigned x, unsigned y, int r, int g, int bl) {
        const mkui::u8* p = c.at(x, y);
        return std::abs(p[0] - r) <= 1 && std::abs(p[1] - g) <= 1 && std::abs(p[2] - bl) <= 1 && p[3] == 255;
    };
    check(is(50, 50, 0, 191, 255) && is(5, 5, 0, 255, 0) && is(125, 50, 128, 128, 128) && is(180, 50, 255, 64, 0), "blend invert: the negative, by the opacity");
    mkui::DrawList list;
    mkui::tessellate(quads, list);
    int commands = 0;
    for (const mkui::DrawCommand& command : list.commands) commands += command.invert;
    check(commands == 2, "blend invert: commands of its own");
    Bench bad;
    bad.open("@format ui 1\nboard t 10 10\n  frame a\n    blend lighten\n  end\nend\n");
    check(!bad.ui.info(bad.screen).errors.empty(), "blend: an unknown mode is reported");
}

void testKeyframes() {
    MemoryHost host;
    mkui::Document doc;
    mkui::parseDocument("animate pop\n  loop once\n  easing easeOut\n  key 0 scale 0 linear\n  key 0.2 scale 1.2 linear\n  key 0.4 scale 1\n  key 0 y -20 linear\n  key 0.4 y 0 linear\n  key 0.1 fill #000000\n  key 0.3 fill #FFFFFF linear\nend\n"
                        "animate bad\n  opacity 0 1\n  key 0.5 opacity 1\n  key 0.5 nope 1\n  key 2 x 5\n  duration 1\nend\nboard t 10 10\nend\n",
                        "t", doc, host);
    check(doc.errors.size() == 3 && doc.animations.size() == 2, "mixed lines, an unknown property and a key after the end are reported");
    const mkui::Animation& pop = doc.animations[0];
    const auto at = [&](int track, float t) { return mkui::animationValue(pop, pop.tracks[static_cast<size_t>(track)], t).number; };
    check(near(pop.duration, 0.4f) && near(at(0, 0.1f), 0.6f) && near(at(0, 0.2f), 1.2f) && near(at(0, 9), 1.0f), "keys: between, on and after them");
    check(at(0, 0.3f) < 1.1f - 0.01f && near(at(1, 0.2f), -10), "each key has its easing, the animation's when it has none");
    const mkui::AnimValue c = mkui::animationValue(pop, pop.tracks[2], 0.2f);
    check(near(c.mix, 0.5f) && c.c1->rgba == 0xFFFFFFFFu, "color keys");

    Bench b;
    b.vm.set("shown", true);
    b.open("@format ui 1\nanimate in\n  loop once\n  key 0 x -100\n  key 1 x 0\n  key 0 scale 0.5\n  key 1 scale 1\nend\nanimate out\n  loop once\n  key 0 y 0\n  key 0.5 y 100\nend\n"
           "board t 1000 500\n  frame a\n    pos 200 200\n    size 100 100\n    fill #FFFFFF\n    visible shown\n    transition 0\n    play in\n    on hide play out\n    frame b\n      size 10 10\n      fill #FF0000\n    end\n  end\nend\n");
    b.frame(0.5);
    const std::vector<mkui::Quad> half = b.ui.render();
    check(half.size() == 2 && near(half[0].rect[0], 200 - 50 + 12.5f) && near(half[0].rect[2], 75) && near(half[1].rect[0], half[0].rect[0]) && near(half[1].rect[2], 7.5f),
          "x and scale move the node with what is in it");
    check(near(b.box("a").x, 200) && near(b.box("a").w, 100), "but not the layout");
    b.vm.set("shown", false);
    b.frame(0.25);
    check(b.ui.render().size() == 2 && near(b.ui.render()[0].rect[1], 250), "on hide play: it stays until that is over");
    b.frame(0.3);
    b.frame();
    check(b.ui.render().empty(), "then it is gone");
    b.vm.set("shown", true);
    b.frame();
    b.frame(0.5);
    check(!b.ui.render().empty() && near(b.ui.render()[0].rect[2], 75), "shown again it plays from the start");
    b.ui.setPreviewAnimation(b.screen, 1, "in", 0.0f);
    check(near(b.ui.render()[0].rect[2], 50), "the timeline holds it at a time");
}

// A timeline over several nodes
void testPlaySteps() {
    Bench b;
    const std::string shared = "animate rise\n  loop once\n  duration 0.5\n  y 100 0\nend\n";
    b.open("@format ui 1\nanimate come\n  loop once\n  delay 0.2\n  duration 1\n  x -100 0\nend\nanimate glow\n  loop pingpong\n  opacity 0.5 1\nend\n"
           "board t 1000 500\n  layout row\n  frame a\n    size 100 100\n    fill #FFFFFF\n    play come\n    playDelay 0.3\n  end\n  frame b\n    size 100 100\n    fill #FFFFFF\n    play rise\n    playDelay 0.1 0.4\n  end\n"
           "  frame c\n    size 100 100\n    fill #FFFFFF\n    play glow\n  end\n  frame d\n    size 100 100\n    fill #FFFFFF\n    play nothing\n  end\nend\n", shared);
    mkui::Document doc;
    mkui::Theme theme;
    mkui::loadTheme(theme, b.host);
    mkui::parseDocument(b.host.files["ui/t.ui"], "ui/t.ui", doc, b.host, &theme);
    const std::vector<mkui::PlayStep> steps = mkui::playSteps(doc, theme.animations);
    check(steps.size() == 3 && !steps[0].shared && near(steps[0].wait, 0.3f) && near(steps[0].begins, 0.5f) && near(steps[0].seconds, 1.0f) && steps[0].ends, "a step begins after the node's and the animation's waiting");
    check(steps.size() == 3 && steps[1].shared && near(steps[1].begins, 0.5f) && !steps[2].ends && near(steps[2].seconds, 2.0f) && near(mkui::playLength(steps), 2.0f), "one that waits longer behind others, one that goes on forever");
    b.frame(0.1);
    b.ui.setPreviewClock(b.screen, 0.75f);
    b.frame(0.3);
    std::vector<mkui::Quad> q = b.ui.render();
    check(q.size() == 4 && near(q[0].rect[0], b.box("a").x - 75.0f) && near(q[1].rect[1], b.box("b").y + 50.0f) && near(q[1].rect[0], b.box("b").x), "the clock holds all of them at one moment");
    b.ui.setPreviewClock(b.screen, 0.0f);
    q = b.ui.render();
    check(near(q[0].rect[0], b.box("a").x - 100.0f) && near(q[1].rect[1], b.box("b").y + 100.0f) && (q[2].color0 >> 24) == 128, "at the start those that wait stand at their start");
    b.ui.setPreviewClock(b.screen, -1.0f);
    q = b.ui.render();
    check((q[2].color0 >> 24) > 153 && (q[2].color0 >> 24) < 204, "let go they run on");
}

void testAnimationSource() {
    std::string text = "@format ui 1\nanimate pulse\n  # breathes\n  opacity 0.4 1\n  duration 2\n  loop pingpong\nend\n\nanimate pop\n  loop once\n  key 0 scale 0\n  # lands\n  key 0.4 scale 1 easeOut\nend\n\n# the board\nboard t 10 10\nend\n";
    const std::string original = text;
    std::vector<mkui::AnimationBlock> blocks = mkui::animationBlocks(text);
    check(blocks.size() == 2 && blocks[0].keys.size() == 2 && near(blocks[0].keys[1].time, 2) && near(blocks[1].duration, 0.4f) && !blocks[1].timed && blocks[1].plain, "animation blocks are read as keys");
    check(mkui::setAnimation(text, blocks[0]) == 2 && mkui::setAnimation(text, blocks[1]) == 9 && text == original, "written back unchanged they are the same text");
    blocks[0].keys[1].value = "0.9";
    mkui::setAnimation(text, blocks[0]);
    check(text.find("  opacity 0.4 0.9\n  duration 2\n") != std::string::npos, "a value of a from and to line stays on its line");
    blocks[1].keys.push_back({0.2f, "scale", "1.2", "", 0});
    blocks[1].keys.push_back({0.0f, "x", "-40", "", 0});
    blocks[1].keys[1].time = 0.5f;
    mkui::setAnimation(text, blocks[1]);
    check(text.find("  loop once\n  key 0 scale 0\n  key 0.2 scale 1.2\n  # lands\n  key 0.5 scale 1 easeOut\n  key 0 x -40\nend\n") != std::string::npos, "new keys go in by time, comments stay");
    blocks = mkui::animationBlocks(text);
    blocks[0].keys.push_back({1.0f, "opacity", "0", "linear", 0});
    mkui::setAnimation(text, blocks[0]);
    check(text.find("  # breathes\n  key 0 opacity 0.4\n  key 1 opacity 0 linear\n  key 2 opacity 0.9\n  duration 2\n") != std::string::npos, "a key between turns the line into keys");
    mkui::AnimationBlock fresh;
    fresh.name = "spin", fresh.loop = "once", fresh.duration = 0.5f, fresh.timed = true;
    fresh.keys = {{0, "rotation", "0", "", 0}, {0.5f, "rotation", "360", "", 0}};
    const mkui::u32 line = mkui::setAnimation(text, fresh);
    blocks = mkui::animationBlocks(text);
    check(blocks.size() == 3 && blocks[2].line == line && blocks[2].name == "spin" && text.find("end\n\n# the board\nboard t") != std::string::npos, "a new one goes behind the others");
    check(mkui::removeAnimation(text, line) && mkui::animationBlocks(text).size() == 2, "and out again");
    MemoryHost host;
    mkui::Document doc;
    check(mkui::parseDocument(text, "t", doc, host) && doc.animations.size() == 2 && doc.errors.empty(), "the reader takes what was written");
    for (const std::string& e : doc.errors) std::printf("  %s\n", e.c_str());
    std::string theme = "color ink #000000\n";
    mkui::setAnimation(theme, fresh);
    check(theme.rfind("color ink #000000\nanimate spin\n", 0) == 0, "in a theme at the end");
    check(mkui::animationBlocks("animate a\n  key $fast x 0\nend\n")[0].plain == false, "a block with a token is left alone");

    // Waiting, events, the end and a path
    std::string way = "@format ui 1\nanimate fly\n  delay 0.50\n  path 0 0  100.0 0 100 50 turn\n  duration 0.4\n  # clang\n  event 0.2 hit\n  event $late miss\n  onEnd landed\n  loop once\nend\nboard t 10 10\nend\n";
    const std::string wayBefore = way;
    blocks = mkui::animationBlocks(way);
    check(blocks.size() == 1 && blocks[0].plain && near(blocks[0].delay, 0.5f) && blocks[0].path.size() == 6 && blocks[0].pathTurns && blocks[0].events.size() == 1 && blocks[0].onEnd == "landed" &&
              blocks[0].isRaw("event") && !blocks[0].isRaw("path"),
          "delay, path, event and onEnd are read, a line with a token is only marked");
    check(mkui::setAnimation(way, blocks[0]) == 2 && way == wayBefore, "unchanged they stay as they are written");
    blocks[0].delay = 0.25f, blocks[0].path[4] = 80.0f, blocks[0].pathTurns = false, blocks[0].events[0].time = 0.3f, blocks[0].onEnd.clear();
    blocks[0].events.push_back({0.1f, "start", 0});
    mkui::setAnimation(way, blocks[0]);
    check(way == "@format ui 1\nanimate fly\n  delay 0.25\n  path 0 0 100 0 80 50\n  duration 0.4\n  # clang\n  event 0.3 hit\n  event $late miss\n  loop once\n  event 0.1 start\nend\nboard t 10 10\nend\n",
          "changed, only their lines are written; what is not understood stays");
    mkui::AnimationBlock slide;
    slide.name = "slide", slide.duration = 0.5f, slide.delay = 1.0f, slide.path = {0, 0, 10, 0}, slide.onEnd = "there", slide.loop = "once";
    std::string made;
    mkui::setAnimation(made, slide);
    check(made == "animate slide\n  duration 0.5\n  loop once\n  delay 1\n  path 0 0 10 0\n  onEnd there\nend\n", "one with a path alone keeps its duration");

    // Into the theme, as it is written
    theme = "color ink #000000\nanimate spin\n  rotation 0 360\nend\nnumber gap 4\n";
    const mkui::u32 there = mkui::copyAnimation(original, 2, theme);
    check(there == 5 && theme.find("end\nanimate pulse\n  # breathes\n  opacity 0.4 1\n  duration 2\n  loop pingpong\nend\nnumber gap 4\n") != std::string::npos, "an animation goes into the theme with its comments");
    check(mkui::copyAnimation(original, 2, theme) == 0 && mkui::copyAnimation(original, 3, theme) == 0, "not twice, and only from its first line");
    check(mkui::bindingInputs("Axis2", "W S A D Up Down Left Right", "", "LeftStick", false) == "key.W key.A key.S key.D" &&
              mkui::bindingInputs("Axis2", "", "", "LeftStick", true) == "pad.LeftStick" && mkui::bindingInputs("", "E F", "Left", "X", false) == "key.E" &&
              mkui::bindingInputs("", "", "Left", "X", false) == "mouse.Left" && mkui::bindingInputs("", "E", "", "X", true) == "pad.X" &&
              mkui::bindingInputs("Delta", "", "Wheel", "DPadUp -DPadDown", true) == "pad.DPadUp pad.DPadDown" && mkui::bindingInputs("Button", "-", "", "", false).empty(),
          "what a prompt shows of a binding");
    check(mkui::themeRefs("animate a\n  key 0 fill $ink\nend\nboard t 10 10\n  at aspect >= 2 gap $wide\nend\n", false).size() == 2, "theme names in keys and at lines");
    mkui::Source source;
    mkui::parseSource("@format ui 1\nboard t 10 10\n  frame a\n    tooltip tip Some tip\n  end\n  frame tip\n  end\nend\n", source);
    std::vector<mkui::SourceNode> copies = {*mkui::findNode(source, {0}), *mkui::findNode(source, {1})};
    mkui::makeNamesUnique(source, copies);
    std::string value;
    check(mkui::getProperty(copies[0], "tooltip", value) && value == "tip2 Some tip", "a copied tooltip goes with its copy");
}

// Types in one text input of a screen
struct Typist : Bench {
    struct ClipHost : FontHost {
        std::string held;
        bool clipboard(std::string& text) override { return text = held, !held.empty(); }
        void setClipboard(const std::string& text) override { held = text; }
    } fonts;
    mkui::System typed{fonts, mkui::valueBinder()};
    std::vector<mkui::TextKey> keys;

    void start(const std::string& lines) {
        fonts.files["ui/t.ui"] = "@format ui 1\nboard t 1000 500\n  text in\n    pos 0 0\n    size 300 40\n    fontSize 20\n    textInput value send\n" + lines + "  end\nend\n";
        screen = typed.open("ui/t.ui");
        typed.bind(screen, vm.model());
        step();
        typed.focusText(screen, "in");
        step();
    }
    void step() {
        in.typing = true;
        typed.update(in, view, 0.016);
        typed.render();
        in.text = nullptr, in.textKeys = nullptr, in.textKeyCount = 0, in.composition = nullptr;
        in.enter = in.mousePressed = false;
        in.backspaces = 0;
    }
    void type(const std::string& text) {
        in.text = &text;
        step();
    }
    void key(mkui::TextKey::Kind kind, bool select = false, bool word = false) {
        const mkui::TextKey one{kind, select, word};
        in.textKeys = &one, in.textKeyCount = 1;
        step();
    }
    std::string shown() { return typed.textOf(screen, "in"); }
    bool fired(const std::string& name) {
        for (const mkui::Action& a : typed.actions())
            if (a.name == name) return true;
        return false;
    }
};

void testTyping() {
    using Kind = mkui::TextKey::Kind;
    {
        Typist t;
        t.vm.set("value", "");
        t.start("    inputAction typed\n");
        t.type("hello wrld");
        check(t.shown() == "hello wrld" && t.fired("typed"), "typing goes into the field");
        for (int i = 0; i < 3; ++i) t.key(Kind::Left);
        t.type("o");
        check(t.shown() == "hello world", "letters go in at the caret");
        t.key(Kind::Left, true, true);
        t.key(Kind::Copy);
        check(t.fonts.held == "wo", "a word is selected up to its start and copied");
        t.type("W");
        check(t.shown() == "hello Wrld", "typing replaces the selection");
        t.key(Kind::Undo);
        check(t.shown() == "hello world", "undo brings it back");
        t.key(Kind::Redo);
        check(t.shown() == "hello Wrld", "redo");
        t.key(Kind::End);
        t.key(Kind::Backspace, false, true);
        check(t.shown() == "hello ", "Ctrl+Backspace takes the word");
        t.key(Kind::Paste);
        check(t.shown() == "hello wo", "paste");
        t.key(Kind::Home);
        t.key(Kind::Delete);
        check(t.shown() == "ello wo", "delete goes forward");
        const std::string compose = "한";
        t.in.composition = &compose;
        t.step();
        check(t.shown() == "한ello wo", "what the input method composes shows at the caret");
        float caret[4] = {};
        check(t.typed.textCaret(caret) && caret[0] > 1.0f, "and the caret stands behind it");
        t.type("한");
        check(t.shown() == "한ello wo", "then it is typed");
        t.type("<1>");
        check(t.shown() == "한<1>ello wo", "tags are plain letters in an input");
        t.in.enter = true;
        t.step();
        check(t.fired("send") && !t.typed.editingText(), "Enter sends");
    }
    {
        Typist t;
        t.vm.set("value", 5);
        t.start("    inputRange 1 20\n    on invalid color #FF0000\n");
        t.type("0x");
        check(t.shown() == "50", "a number field takes digits only");
        t.in.enter = true;
        t.step();
        check(!t.fired("send") && t.typed.editingText(), "a number out of range isn't sent");
        t.key(Kind::Backspace);
        t.key(Kind::Backspace);
        t.type("12");
        t.in.enter = true;
        t.step();
        check(t.fired("send") && t.shown() == "12", "one in range is, and the field has it");
    }
    {
        Typist t;
        t.vm.set("value", "abc");
        t.start("    inputType password\n");
        t.key(Kind::SelectAll);
        t.key(Kind::Copy);
        check(t.shown() == "•••" && t.fonts.held.empty(), "a password shows dots and isn't copied");
    }
    {
        Typist t;
        t.vm.set("value", "");
        t.start("    multiline submit\n");
        t.type("one");
        t.in.enter = t.in.shift = true;
        t.step();
        t.in.shift = false;
        t.type("two");
        check(t.shown() == "one\ntwo", "Shift+Enter starts a line");
        t.key(Kind::Up);
        t.type("!");
        check(t.shown() == "one!\ntwo", "up keeps the column");
        t.in.enter = true;
        t.step();
        check(t.fired("send"), "Enter sends");
    }
}

void testScrolling() {
    std::string rows;
    for (int i = 0; i < 10; ++i) rows += "      frame r" + std::to_string(i) + "\n        size 200 100\n      end\n";
    const auto open = [&](Bench& b, const std::string& lines) {
        b.open("@format ui 1\nboard t 1000 500\n  frame area\n    pos 0 0\n    size 200 250\n    scroll\n" + lines + "    frame content\n      size fill hug\n      layout column\n" + rows +
               "    end\n  end\n  frame track\n    pos 210 0\n    size 10 250\n    frame thumb\n      size 10 20\n      thumb area\n    end\n  end\nend\n");
    };
    const auto top = [](Bench& b) { return -b.box("r0").y; };
    const auto settle = [](Bench& b) {
        for (int i = 0; i < 200; ++i) b.frame();
    };
    {
        Bench b;
        open(b, "    scrollSmooth 0.2\n");
        b.mouse(50, 50, false);
        b.in.wheel = -2;
        b.frame();
        b.in.wheel = 0;
        check(top(b) > 0 && top(b) < 120, "a smooth wheel is on its way");
        settle(b);
        check(near(top(b), 120), "and arrives");
    }
    {
        Bench b;
        open(b, "    scrollSnap items\n");
        b.mouse(50, 50, false);
        b.in.wheel = -1;
        b.frame();
        b.in.wheel = 0;
        settle(b);
        check(near(top(b), 100), "a snapping area goes an item at a time");
        check(b.ui.scrollTo(b.screen, "r6", false), "scrollTo finds the node");
        b.frame();
        check(b.box("r6").y >= 0 && b.box("r6").y + 100 <= 250.5f, "and brings it into view");
    }
    {
        Bench b;
        open(b, "");
        b.mouse(215, 20, true, true);
        b.mouse(215, 20 + 93.75f, true);
        b.mouse(215, 20 + 93.75f, false);
        check(near(top(b), 375), "the thumb of a scroll bar is dragged");
        b.mouse(215, 240, true, true);
        b.mouse(215, 240, false);
        settle(b);
        check(top(b) > 500, "pressing the bar goes a page further");
    }
    {
        Bench b;
        open(b, "    refresh reload\n");
        b.in.touch = true;
        b.mouse(50, 20, true, true);
        for (int i = 1; i <= 10; ++i) b.mouse(50, 20 + i * 20.0f, true);
        check(b.box("r0").y > 70, "a finger pulls past the start");
        b.mouse(50, 220, false);
        bool fired = false;
        for (const mkui::Action& a : b.ui.actions()) fired |= a.name == "reload";
        check(fired, "far enough it refreshes");
        settle(b);
        check(near(top(b), 0), "and springs back");
        b.mouse(50, 200, true, true);
        for (int i = 1; i <= 5; ++i) b.mouse(50, 200 - i * 20.0f, true);
        const float let = top(b);
        b.mouse(50, 100, false);
        settle(b);
        check(top(b) > let + 20, "let go, it goes on");
    }
}

void testGestures() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  frame card\n    pos 0 0\n    size 400 200\n    fill #FFFFFF\n    gesture double twice\n    gesture long hold\n    gesture swipeLeft away\n    gesture alt menu\n  end\n"
           "  frame more\n    pos 0 300\n    size 100 50\n    button add\n    repeat 0.3 0.1\n  end\nend\n");
    const auto fired = [&](const char* name) {
        int n = 0;
        for (const mkui::Action& a : b.ui.actions()) n += a.name == name;
        return n;
    };
    b.mouse(100, 100, true, true);
    b.mouse(100, 100, false);
    b.mouse(100, 100, true, true);
    check(fired("twice") == 1, "a double press");
    b.mouse(100, 100, false);
    b.frame(1.0);
    b.mouse(300, 100, true, true);
    b.frame(0.3);
    check(fired("hold") == 0, "not held long enough");
    b.frame(0.3);
    check(fired("hold") == 1, "a long press");
    b.mouse(300, 100, false);
    b.frame(1.0);
    b.mouse(300, 100, true, true);
    b.mouse(200, 105, true);
    b.mouse(200, 105, false);
    check(fired("away") == 1, "a swipe");
    b.in.altPressed = true;
    b.frame();
    b.in.altPressed = false;
    check(fired("menu") == 1, "the right button");
    b.mouse(50, 320, true, true);
    b.frame(0.25);
    check(fired("add") == 0, "a repeating button waits");
    b.frame(0.1);
    check(fired("add") == 1, "then fires");
    b.frame(0.1);
    check(fired("add") == 1, "again and again");
    b.mouse(50, 320, false);
    check(fired("add") == 0, "and not once more when let go");
}

void testPlayers() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame a\n    pos 0 0\n    size 100 100\n    button one\n  end\n  frame c\n    pos 0 200\n    size 100 100\n    button two\n  end\nend\n");
    const mkui::ScreenId second = b.ui.open("ui/t.ui");
    const mkui::Viewport left{0, 0, 500, 500}, right{500, 0, 500, 500};
    b.ui.setPlayer(b.screen, 0, &left);
    b.ui.setPlayer(second, 1, &right);
    mkui::FrameInput players[2];
    players[0].navigation = players[1].navigation = true;
    const auto step = [&] {
        b.ui.update(players, 2, b.view, 0.016);
        b.ui.render();
        for (mkui::FrameInput& p : players) p.down = p.confirm = false;
    };
    step();
    players[1].down = true;
    step();
    players[1].down = true;
    step();
    check(b.ui.info(second).focus == "c" && b.ui.info(b.screen).focus.empty(), "each player moves the focus of their own screen");
    check(b.ui.wantsKeyboard(1) && !b.ui.wantsKeyboard(0), "only that player's keys are taken from the game");
    players[1].confirm = true;
    b.ui.update(players, 2, b.view, 0.016);
    check(b.ui.actions().size() == 1 && b.ui.actions()[0].name == "two" && b.ui.actions()[0].player == 1, "the action says whose it is");
    check(near(b.ui.info(second).originX, 500) && near(b.ui.info(second).scale, 0.5f), "a screen is laid out in its part of the display");
}

// Split screen: a tag is placed by its own view's camera, in that view's part of the display, and cut off there
void testTagViews() {
    Bench b;
    b.open("@format ui 1\nboard t 100 100\nend\n");
    b.host.files["ui/tag.ui"] = "@format ui 1\nboard tag 100 100\n  frame a\n    size fill fill\n    fill #FF0000\n  end\nend\n";
    const mkui::ScreenId tag = b.ui.openWorld("ui/tag.ui");
    const mkui::Viewport left{0, 0, 500, 500}, right{500, 0, 500, 500};
    const auto camera = [](float shift) { // orthographic: x and y as they are, moved to the right
        std::array<float, 16> m{};
        m[0] = m[5] = m[10] = m[15] = 1.0f;
        m[12] = shift;
        return m;
    };
    b.ui.update(b.in, b.view, 0.016);
    b.ui.setCamera(0, camera(0.0f).data(), &left);
    b.ui.setCamera(1, camera(1.0f).data(), &right);
    b.ui.drawAt(tag, 0.0f, 0.0f, 0.0f, {});
    b.ui.setTagView(1);
    b.ui.drawAt(tag, 0.0f, 0.0f, 0.0f, {});
    b.ui.setTagView(2); // no such view this frame
    b.ui.drawAt(tag, 0.0f, 0.0f, 0.0f, {});
    std::vector<mkui::Quad> red;
    for (const mkui::Quad& q : b.ui.render())
        if (q.color0 == 0xFF0000FFu) red.push_back(q);
    check(red.size() == 2, "a tag shows in its view only");
    if (red.size() != 2) return;
    if (red[0].rect[0] > red[1].rect[0]) std::swap(red[0], red[1]);
    const auto middle = [](const mkui::Quad& q) { return q.rect[0] + q.rect[2] * 0.5f; };
    check(near(middle(red[0]), 250) && near(middle(red[1]), 1000), "each view's camera places it in the view's part");
    check(near(red[1].clip[2], 1000) && near(red[0].clip[2], 500), "and it ends at the part's edge");
    b.ui.update(b.in, b.view, 0.016); // the next frame starts with one view again
    b.ui.setCamera(camera(0.0f).data());
    b.ui.drawAt(tag, 0.0f, 0.0f, 0.0f, {});
    red.clear();
    for (const mkui::Quad& q : b.ui.render())
        if (q.color0 == 0xFF0000FFu) red.push_back(q);
    check(red.size() == 1 && near(middle(red[0]), 500), "without views, a tag is in the middle of the whole display");
}

void testEasings() {
    const auto ease = [](const char* text) {
        mkui::Ease e = mkui::Ease::Linear;
        check(mkui::parseEase(text, e), text);
        return e;
    };
    for (const char* name : {"linear", "easeOutBack", "easeOutElastic", "easeInOutExpo", "bezier(0.2,0,0,1)", "spring(2)", "steps(4)"}) {
        const mkui::Ease e = ease(name);
        check(mkui::easeName(e) == name && mkui::easeCurve(e, 0.0f) == 0.0f && mkui::easeCurve(e, 1.0f) == 1.0f, "an easing keeps its name and its ends");
    }
    check(near(mkui::easeCurve(ease("bezier(0,0,1,1)"), 0.3f), 0.3f), "a straight curve is linear");
    check(near(mkui::easeCurve(ease("steps(4)"), 0.6f), 0.5f), "steps");
    check(mkui::easeCurve(ease("easeOutBack"), 0.6f) > 1.0f && mkui::easeCurve(ease("spring"), 0.35f) > 1.0f, "back and spring go past the end");
    mkui::Ease bad = mkui::Ease::Linear;
    check(!mkui::parseEase("bezier(2,0,0,1)", bad) && !mkui::parseEase("bezier(0,0,1)", bad) && !mkui::parseEase("spring(x)", bad), "wrong numbers are refused");
}

void testMotion() {
    const auto fired = [](Bench& b, const char* name) {
        int n = 0;
        for (const mkui::Action& a : b.ui.actions()) n += a.name == name;
        return n;
    };
    {
        Bench b;
        b.open("@format ui 1\nanimate go\n  duration 1\n  loop once\n  path 0 0 100 0\n  event 0 first\n  event 0.5 half\n  onEnd over\nend\n"
               "board t 1000 500\n  frame a\n    pos 0 0\n    size 100 100\n    fill #FFFFFF\n    play go\n  end\nend\n");
        b.frame(); // the nodes are made by the first render
        check(b.errors().empty() && fired(b, "first") == 1, "an event at 0 fires at the start");
        b.frame(0.484);
        check(fired(b, "half") == 0 || near(b.ui.render()[0].rect[0], 50), "halfway along the path");
        b.frame(0.1);
        b.frame(0.5);
        check(fired(b, "over") == 1 && near(b.ui.render()[0].rect[0], 100), "the end is told, and it rests there");
        b.frame(1.0);
        check(fired(b, "over") == 0 && fired(b, "half") == 0, "once");
    }
    {
        Bench b;
        b.vm.set("big", false);
        b.vm.set("gold", 0);
        b.open("@format ui 1\nboard t 1000 500\n  frame col\n    pos 0 0\n    size 100 400\n    layout column\n    frame a\n      size 100 50\n      fill #FFFFFF\n    end\n    frame more\n      size 100 50\n      visible big\n    end\n"
               "    frame b\n      size 100 50\n      fill #FF0000\n      moveTransition 1 linear\n    end\n  end\n  text n\n    pos 300 0\n    content {gold}\n    countUp 1\n  end\nend\n");
        const auto y = [&] {
            for (const mkui::Quad& q : b.ui.render())
                if (q.color0 == 0xFF0000FFu) return q.rect[1];
            return -1.0f;
        };
        check(near(y(), 50), "it starts in its place");
        b.vm.set("big", true);
        b.vm.set("gold", 100);
        b.frame();
        check(y() < 55, "moved by the layout it is still where it was");
        b.frame(0.5);
        const std::string on = b.ui.textOf(b.screen, "n");
        check(y() > 70 && y() < 80 && on != "0" && on != "100", "then on its way, and so is the number");
        b.frame(0.6);
        b.frame();
        check(near(y(), 100) && b.ui.textOf(b.screen, "n") == "100", "and both arrive");
    }
}

void testScreenState() {
    Bench b;
    b.open("@format ui 1\nlocal tab 0\nlocal open false\nmachine door\n  state shut\n  state open opened\n  go shut open on knock\n  go open shut after 1\nend\n"
           "board t 1000 500\n  frame two\n    pos 0 0\n    size 100 100\n    setLocal tab 2\n    setLocal open toggle\n  end\n  text now\n    pos 200 0\n    content {machine.door}\n  end\nend\n");
    check(b.errors().empty() && b.ui.textOf(b.screen, "now") == "shut", "a machine starts in its first state");
    b.ui.press(b.screen, "two");
    mkui::Value v;
    check(b.ui.local(b.screen, "tab", v) && *static_cast<float*>(v.data) == 2.0f && b.ui.local(b.screen, "open", v) && *static_cast<bool*>(v.data), "a press sets the screen's own values");
    b.ui.trigger(b.screen, "knock");
    b.frame();
    bool opened = false;
    for (const mkui::Action& a : b.ui.actions()) opened |= a.name == "opened";
    check(opened && b.ui.machineState(b.screen, "door") == "open", "an action takes it on, and the state's action is fired");
    b.frame(1.1);
    b.frame();
    check(b.ui.machineState(b.screen, "door") == "shut" && b.ui.textOf(b.screen, "now") == "shut", "and time takes it back");
}

void testChoices() {
    Bench b;
    b.vm.set("name", "a");
    b.vm.set("count", 9);
    b.open("@format ui 1\nlocal tab 0\nboard t 1000 500\n  frame t0\n    pos 0 0\n    size 100 50\n    radio tab 0\n  end\n  frame t1\n    pos 100 0\n    size 100 50\n    radio tab 1 turned\n  end\n"
           "  frame page\n    pos 0 100\n    size 100 100\n    visible {tab} == 1\n  end\n  frame word\n    pos 200 0\n    size 50 50\n    radio name b\n  end\n"
           "  frame more\n    pos 300 0\n    size 50 50\n    step count 1 0 10 wrap\n  end\nend\n");
    check(b.errors().empty() && !b.box("page").visible, "a page of another tab is hidden");
    b.ui.press(b.screen, "t1");
    bool turned = false;
    for (const mkui::Action& a : b.ui.actions()) turned |= a.name == "turned";
    b.frame();
    check(turned && b.box("page").visible, "a tab shows its page");
    b.ui.press(b.screen, "word");
    mkui::Value v;
    check(mkui::valueBinder().resolve(b.vm.model(), "name", v) && *static_cast<std::string*>(v.data) == "b", "a radio writes a word");
    const auto count = [&] { return mkui::valueBinder().resolve(b.vm.model(), "count", v) ? *static_cast<const mkui::i32*>(v.data) : -1; };
    b.ui.press(b.screen, "more");
    check(count() == 10, "a stepper adds");
    b.ui.press(b.screen, "more");
    check(count() == 0, "and starts again after the last value");
    b.frame();
    check(b.ui.actions().empty(), "actions are of one frame");
}

void testPopups() {
    const std::string text = "@format ui 1\nboard t 1000 500\n  navigation\n  back leave\n  frame box\n    pos 100 100\n    size 200 40\n    opens menu\n  end\n"
                             "  frame under\n    pos 100 160\n    size 200 40\n    button under\n  end\n"
                             "  frame menu\n    size fill 100\n    layout column\n    fill #222222\n    frame first\n      size fill 50\n      button first\n      closes\n    end\n    frame second\n      size fill 50\n      button second\n    end\n  end\n"
                             "  frame ask\n    size 300 100\n    modal #00000080\n    frame yes\n      size 100 50\n      closes\n    end\n  end\nend\n";
    const auto fired = [](Bench& b, const char* name) {
        for (const mkui::Action& a : b.ui.actions())
            if (a.name == name) return true;
        return false;
    };
    Bench b;
    b.open(text);
    check(b.errors().empty() && b.ui.openedPopup(b.screen).empty() && !b.box("menu").visible, "a popup isn't there at first");
    b.mouse(150, 120, true, true);
    b.mouse(150, 120, false);
    b.frame();
    const mkui::NodeBox menu = b.box("menu");
    check(b.ui.openedPopup(b.screen) == "menu" && menu.visible && near(menu.x, 100) && near(menu.y, 144) && near(menu.w, 200), "it opens under its box and is as wide");
    b.mouse(150, 170, true, true);
    b.mouse(150, 170, false);
    check(fired(b, "first") && !fired(b, "under") && b.ui.openedPopup(b.screen).empty(), "a press goes to it, not to what is under it, and closes it");
    b.ui.openPopup(b.screen, "menu", "box");
    b.frame();
    b.mouse(700, 400, true, true);
    check(b.ui.openedPopup(b.screen).empty(), "a press outside closes it");
    b.mouse(700, 400, false);
    b.in.mouse = false, b.in.navigation = true;
    const size_t plain = b.frame().size();
    b.ui.openPopup(b.screen, "ask");
    check(b.frame().size() > plain && near(b.box("ask").x, 350) && near(b.box("ask").y, 200), "a dialog is in the middle");
    b.mouse(10, 10, true, true);
    b.mouse(10, 10, false);
    check(b.ui.openedPopup(b.screen) == "ask", "it stays open for a press outside");
    b.in.mouse = false, b.in.down = true;
    b.frame();
    check(b.ui.info(b.screen).focus == "yes", "the focus stays in it");
    b.in.back = true;
    b.frame();
    check(b.ui.openedPopup(b.screen).empty() && !fired(b, "leave"), "back closes it, not the screen");
    b.in.back = true;
    b.frame();
    check(fired(b, "leave"), "the next one is the screen's");
}

void testPadAndRadial() {
    Bench b;
    b.vm.set("x", 0.0f);
    b.vm.set("y", 0.0f);
    b.vm.set("page", 0);
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame area\n    pos 0 0\n    size 100 100\n    pad x y\n    padRange 0 10 1 0\n    frame dot\n      size 10 10\n      thumb\n    end\n  end\n"
           "  frame wheel\n    pos 200 0\n    size 300 300\n    layout radial 100\n    radialPick\n    frame n\n      size 40 40\n      button north\n    end\n    frame e\n      size 40 40\n      button east\n    end\n"
           "    frame s\n      size 40 40\n      button south\n    end\n    frame w\n      size 40 40\n      button west\n    end\n  end\n"
           "  frame pages\n    pos 600 0\n    size 200 100\n    scroll horizontal\n    pageField page\n    frame row\n      size hug fill\n      layout row\n      frame p0\n        size 200 100\n      end\n      frame p1\n        size 200 100\n      end\n    end\n  end\nend\n");
    check(b.errors().empty() && near(b.box("e").x, 430) && near(b.box("e").y, 130) && near(b.box("n").y, 30), "children in a circle, clockwise from the top");
    b.mouse(50, 25, true, true);
    b.mouse(50, 25, false);
    mkui::Value v;
    check(mkui::valueBinder().resolve(b.vm.model(), "x", v) && near(*static_cast<float*>(v.data), 5) && mkui::valueBinder().resolve(b.vm.model(), "y", v) &&
              near(*static_cast<float*>(v.data), 0.75f), "a pad writes both fields, in its range");
    b.frame();
    check(near(b.box("dot").x, 45) && near(b.box("dot").y, 22.5f), "its thumb follows");
    b.mouse(490, 160, true, true);
    b.mouse(490, 160, false);
    check(b.ui.actions().size() == 1 && b.ui.actions()[0].name == "east", "a direction is enough to choose");
    b.in.mouse = false, b.in.navigation = true, b.in.stickX = 0.1f, b.in.stickY = 0.9f, b.in.confirm = true;
    b.frame();
    check(b.ui.actions().size() == 1 && b.ui.actions()[0].name == "south", "also with the stick");
    b.in.stickX = b.in.stickY = 0;
    b.vm.set("page", 1);
    for (int i = 0; i < 100; ++i) b.frame();
    check(near(b.box("p1").x, 600), "the page field scrolls the area");
}

void testTableAndTree() {
    Bench b;
    auto& rows = b.vm.list("rows");
    rows.resize(2);
    rows[0].set("w", "short"), rows[0].set("depth", 0);
    rows[1].set("w", "a much longer name"), rows[1].set("depth", 2);
    b.open("@format ui 1\nboard t 1000 500\n  frame table\n    size 600 hug\n    layout column\n    list rows\n    frame row\n      size fill 30\n      layout row\n      indent depth 20\n      frame cell\n        size hug 30\n        layout row\n        sameWidth name\n"
           "        frame inner\n          size 40 30\n          when {depth} == 2 opacity 0.5\n        end\n      end\n      frame next\n        size 10 30\n      end\n    end\n  end\nend\n");
    check(b.errors().empty() && near(b.box("cell", 0).w, b.box("cell", 1).w), "cells of a column are equally wide");
    check(near(b.box("row", 0).x, 0) && near(b.box("row", 1).x, 40) && near(b.box("row", 1).w, 560), "a tree row moves in by its depth");
}

void testScreenKeyboard() {
    Typist t;
    t.vm.set("value", "");
    t.start("  end\n  frame a\n    pos 0 100\n    size 50 50\n    typeKey a\n  end\n  frame up\n    pos 100 100\n    size 50 50\n    typeKey shift\n  end\n  frame back\n    pos 200 100\n    size 50 50\n    typeKey backspace\n");
    const auto tap = [&](float x) {
        t.in.mouse = true, t.in.mouseX = x, t.in.mouseY = 125, t.in.mouseDown = t.in.mousePressed = true;
        t.step();
        t.in.mouseDown = false;
        t.step();
    };
    tap(25);
    tap(125);
    tap(25);
    tap(25);
    check(t.typed.editingText() && t.shown() == "aAa", "keys type into the input, Shift for one letter");
    tap(225);
    check(t.shown() == "aA", "and take back");
    float h = 0, s = 0, v = 0;
    mkui::rgbaToHsv(mkui::hsvToRgba(210, 0.5f, 0.8f), h, s, v);
    check(std::fabs(h - 210) < 2 && std::fabs(s - 0.5f) < 0.02f && std::fabs(v - 0.8f) < 0.02f && mkui::hsvToRgba(120, 1, 1) == 0xFF00FF00u, "HSV there and back");
}

void testToast() {
    Bench b;
    b.host.files["ui/toast.ui"] = "@format ui 1\nboard toast 1000 500\n  frame box\n    size 100 100\n    fill #FFFFFF\n  end\nend\n";
    b.open("@format ui 1\nboard t 1000 500\nend\n");
    b.ui.toast("ui/toast.ui", 1.0);
    b.ui.toast("ui/toast.ui", 1.0);
    b.frame();
    b.frame();
    check(b.ui.screens().size() == 2, "one toast at a time");
    b.frame(1.1);
    check(b.ui.screens().size() == 2, "then the next");
    b.frame(1.1);
    b.frame();
    check(b.ui.screens().size() == 1, "until none is left");
}

// A screen of 400 x 400 pixels that can be looked at
struct Painter {
    FontHost host;
    mkui::ValueModel vm;
    mkui::System ui{host, mkui::valueBinder()};
    mkui::ScreenId screen = 0;
    mkui::FrameInput in;
    mkui::Canvas canvas;
    std::vector<mkui::Quad> quads;

    void open(const std::string& body) {
        host.files["ui/t.ui"] = "@format ui 1\nboard t 400 400\n" + body + "end\n";
        screen = ui.open("ui/t.ui");
        ui.bind(screen, vm.model());
        frame();
    }
    void frame(double dt = 0.016) {
        ui.update(in, {0, 0, 400, 400}, dt);
        quads = ui.render();
        canvas.clear(400, 400, mkui::rgba(0, 0, 0, 255));
        mkui::drawQuads(quads, host.atlas, canvas);
    }
    bool is(unsigned x, unsigned y, int r, int g, int b, int off = 8) const {
        const mkui::u8* p = canvas.at(x, y);
        return std::abs(p[0] - r) <= off && std::abs(p[1] - g) <= off && std::abs(p[2] - b) <= off;
    }
};

// More large pictures than the atlas holds at full size: drawn smaller, then kept
void testLargeShapes() {
    Bench b;
    b.view = {0, 0, 1000, 1000};
    b.open("@format ui 1\nboard t 1000 1000\n  shape star 5 0.4\n  fill conic 0.5 0.5 90 #FF0000 #00FF00 0.3 #0000FF\n  stroke 3 #FFFFFF\n  innerShadow 0 2 4 0 #000000\n  glow 6 #FFAA00\n"
           "  frame other\n    size 1000 1000\n    shape star 6 0.4\n    fill #FF0000\n    stroke 5 #00FF00\n  end\nend\n");
    b.frame();
    const mkui::u32 restarts = b.ui.stats().atlasRestarts;
    b.frame();
    check(b.errors().empty() && restarts > 0 && b.ui.stats().atlasRestarts == restarts, "large shapes aren't drawn again in every frame");
}

void testVectorShapes() {
    mkui::VectorPath path;
    check(mkui::parsePathData("M0 0h10v10H0z", path) && path.subs.size() == 1 && path.subs[0].closed, "path data: relative and short lines");
    mkui::VectorPath arc;
    check(mkui::parsePathData("M10 0A10 10 0 0110 20 10 10 0 01 10 0", arc) && arc.subs.size() == 1, "path data: arc flags written together");
    mkui::VectorPath bad, none; // each its own: what was read before a mistake stays
    check(!mkui::parsePathData("M0 0 L5", bad) && !mkui::parsePathData("L5 5", none), "path data: a missing number and a missing start");
    const mkui::f32 same[6] = {1, 0, 0, 1, 0, 0};
    std::vector<mkui::f32> cover;
    mkui::coverage(path, false, same, 20, 20, cover);
    float area = 0;
    for (const float v : cover) area += v;
    check(std::fabs(area - 100) < 0.5f, "a filled square covers its area");
    cover.clear(), area = 0;
    mkui::coverage(arc, false, same, 20, 20, cover);
    for (const float v : cover) area += v;
    check(std::fabs(area - 314.16f) < 4.0f, "a circle of two arcs");
    mkui::VectorStroke stroke;
    stroke.width = 2;
    mkui::VectorPath line;
    line.moveTo(2, 10), line.lineTo(18, 10);
    mkui::strokeCoverage(line, stroke, same, 20, 20, cover);
    area = 0;
    for (const float v : cover) area += v;
    check(std::fabs(area - 32) < 0.5f, "a stroke covers its length times its width");
    stroke.dash = {2, 2};
    mkui::strokeCoverage(line, stroke, same, 20, 20, cover);
    area = 0;
    for (const float v : cover) area += v;
    check(std::fabs(area - 16) < 1.0f, "dashes cover half of it");

    mkui::VectorImage image;
    std::vector<std::string> notes;
    check(mkui::parseSvg("<?xml version='1.0'?><svg viewBox='0 0 10 10' width='20'><style>.a{fill:#f00}</style><defs><linearGradient id='g'><stop offset='0' stop-color='white'/>"
                         "<stop offset='100%' stop-color='#000'/></linearGradient></defs><g transform='translate(5 0)'><rect class='a' width='5' height='10'/></g>"
                         "<rect width='5' height='10' fill='url(#g)'/><text>no</text></svg>",
                         image, &notes) &&
              image.shapes.size() == 2 && image.width == 20 && image.height == 10,
          "svg: shapes, a class, a gradient, a group's transform");
    check(notes.size() == 1 && notes[0] == "text", "svg: says what isn't drawn");
    std::vector<mkui::u8> rgba;
    mkui::drawVector(image, 20, 20, rgba);
    const auto at = [&](size_t x, size_t y) { return &rgba[(y * 20 + x) * 4]; };
    check(at(15, 10)[0] == 255 && at(15, 10)[1] == 0 && at(0, 10)[0] > 230 && at(8, 10)[0] < 60, "svg: drawn");
    check(!mkui::parseSvg("<html></html>", image) && !mkui::parseSvg("", image), "svg: something else");
}

void testDrawing() {
    Painter p;
    p.host.files["ui/dot.svg"] = "<svg viewBox='0 0 10 10'><circle cx='5' cy='5' r='5' fill='#00ff00'/></svg>";
    p.open("  frame three\n    size 100 100\n    fill linear 0 0 1 0 #FF0000 #00FF00 #0000FF\n  end\n"
           "  frame conic\n    pos 100 0\n    size 100 100\n    fill conic 0.5 0.5 0 #FF0000 0 #FF0000 0.5 #0000FF 0.5 #0000FF 1\n  end\n"
           "  frame round\n    pos 200 0\n    size 100 100\n    shape ellipse\n    fill #FFFFFF\n  end\n"
           "  frame path\n    pos 300 0\n    size 100 100\n    shape path 10 10 M0 0L10 0L0 10Z\n    fill linear 0 0 0 1 #FF0000 #0000FF\n  end\n"
           "  image dot\n    pos 0 100\n    size 100 100\n    src ui/dot.svg\n  end\n"
           "  image tiled\n    pos 100 100\n    size 100 100\n    src ui/dot.svg\n    tile 50 50\n  end\n"
           "  frame inner\n    pos 200 100\n    size 100 100\n    fill #FFFFFF\n    innerShadow 0 0 20 0 #000000\n  end\n"
           "  frame dashed\n    pos 300 100\n    size 100 100\n    stroke 4 #FFFFFF\n    dash 10 10\n  end\n"
           "  frame base\n    pos 0 200\n    size 200 100\n    fill #808080\n  end\n"
           "  frame add\n    pos 0 200\n    size 50 100\n    fill #404040\n    blend add\n  end\n"
           "  frame multiply\n    pos 50 200\n    size 50 100\n    fill #808080\n    blend multiply\n  end\n"
           "  frame screen\n    pos 100 200\n    size 50 100\n    fill #808080\n    blend screen\n  end\n");
    check(p.ui.info(p.screen).errors.empty(), "drawing: the lines are read");
    check(p.is(2, 50, 250, 5, 0, 16) && p.is(50, 50, 0, 255, 0, 16) && p.is(97, 50, 0, 8, 248, 16), "a gradient of three colors");
    check(p.is(175, 50, 255, 0, 0) && p.is(125, 50, 0, 0, 255), "a conic gradient goes clockwise from the top");
    check(p.is(250, 50, 255, 255, 255) && p.is(205, 5, 0, 0, 0), "an ellipse");
    check(p.canvas.at(310, 10)[0] > 150 && p.is(390, 90, 0, 0, 0), "a path with a gradient");
    check(p.is(50, 150, 0, 255, 0) && p.is(3, 103, 0, 0, 0), "an svg picture");
    check(p.is(125, 125, 0, 255, 0) && p.is(175, 175, 0, 255, 0) && p.is(150, 150, 0, 0, 0), "a repeated picture");
    check(p.is(250, 150, 255, 255, 255) && p.canvas.at(201, 150)[0] < 160, "an inner shadow is dark at the edge only");
    int on = 0;
    for (unsigned x = 300; x < 400; ++x) on += p.canvas.at(x, 102)[0] > 128;
    check(on > 35 && on < 65, "half of a dashed edge is drawn");
    check(p.is(25, 250, 192, 192, 192) && p.is(75, 250, 64, 64, 64) && p.is(125, 250, 192, 192, 192) && p.is(175, 250, 128, 128, 128), "add, multiply, screen");
    const size_t made = p.quads.size();
    p.frame();
    check(p.quads.size() == made && p.host.warnings == 0, "the pictures stay in the atlas");
}

void testTransforms() {
    Painter p;
    p.open("  frame a\n    pos 100 100\n    size 100 20\n    fill #FFFFFF\n    turn 90\n    button a\n    frame child\n      size 20 20\n      fill #FF0000\n    end\n  end\n"
           "  frame card\n    pos 300 100\n    size 50 50\n    tilt 0 180\n    frame front\n      size 50 50\n      fill #00FF00\n      backHidden\n    end\n"
           "    frame back\n      size 50 50\n      fill #0000FF\n      tilt 0 180\n      backHidden\n    end\n  end\n"
           "  frame cut\n    pos 100 300\n    size 60 60\n    clip\n    turn 45\n    frame wide\n      size 400 60\n      fill #FFFF00\n    end\n  end\n");
    check(p.is(150, 70, 255, 0, 0) && p.is(150, 150, 255, 255, 255) && p.is(110, 110, 0, 0, 0), "turn takes the children along");
    check(p.is(325, 125, 0, 0, 255), "a card from behind shows its back");
    check(p.is(130, 330, 255, 255, 0) && p.is(200, 330, 0, 0, 0) && p.is(104, 304, 0, 0, 0), "what a turned frame cuts is cut turned");
    const auto press = [&](float x, float y) {
        p.in.mouse = true, p.in.mouseX = x, p.in.mouseY = y, p.in.mouseDown = p.in.mousePressed = true;
        p.frame();
        p.in.mouseDown = p.in.mousePressed = false;
        p.frame();
        bool fired = false;
        for (const mkui::Action& a : p.ui.actions()) fired |= a.name == "a";
        return fired;
    };
    check(press(150, 150) && !press(110, 110), "a click lands where it is drawn");

    mkui::Quad q;
    q.rect[0] = -10, q.rect[1] = -5, q.rect[2] = 20, q.rect[3] = 10;
    q.flags = mkui::quadShearBits(0.25f);
    check(near(mkui::quadShear(q.flags | mkui::kQuadScreen), 0.25f) && mkui::quadBlend(q.flags | mkui::kQuadScreen) == mkui::BlendMode::Screen, "shear and blend share the flags");

    Painter hover;
    hover.open("  frame b\n    pos 100 100\n    size 100 100\n    fill #FFFFFF\n    button b\n    transition transform 0.1\n    on hover zoom 1.5\n  end\n");
    check(hover.is(90, 150, 0, 0, 0), "not zoomed yet");
    hover.in.mouse = hover.in.mouseMoved = true, hover.in.mouseX = hover.in.mouseY = 150;
    for (int i = 0; i < 20; ++i) hover.frame();
    check(hover.is(80, 150, 255, 255, 255) && hover.is(70, 150, 0, 0, 0), "on hover zoom");
}

// A click lands where the node is drawn, whatever moved it there, except what the pointer itself does to it
void testMovedClicks() {
    const auto press = [](Painter& p, float x, float y, const char* action) {
        p.in.mouse = true, p.in.mouseX = x, p.in.mouseY = y, p.in.mouseDown = p.in.mousePressed = true;
        p.frame(0.0);
        p.in.mouseDown = p.in.mousePressed = false;
        p.frame(0.0);
        for (const mkui::Action& a : p.ui.actions())
            if (a.name == action) return true;
        return false;
    };
    const std::string button = "  frame b\n    pos 100 100\n    size 40 40\n    fill #FFFFFF\n    button b\n";
    const auto animated = [&](Painter& p, const std::string& lines, const std::string& more = {}) {
        p.host.files["ui/t.ui"] = "@format ui 1\nanimate go\n  duration 1\n  " + lines + "\n  loop once\nend\nboard t 400 400\n" + button + "    play go\n" + more + "  end\nend\n";
        p.screen = p.ui.open("ui/t.ui");
        p.ui.bind(p.screen, p.vm.model());
        p.frame(0.0);
        for (int i = 0; i < 80; ++i) p.frame();
    };
    {
        Painter p;
        animated(p, "x 0 200");
        check(p.is(320, 120, 255, 255, 255) && press(p, 320, 120, "b") && !press(p, 120, 120, "b"), "a click follows an animation's x");
    }
    {
        Painter p;
        animated(p, "scale 1 3", "    frame inner\n      size 40 40\n      button inner\n    end\n");
        check(press(p, 65, 65, "inner") && !press(p, 55, 55, "inner"), "a click follows an animation's scale, in the children too");
    }
    {
        Painter p;
        animated(p, "turn 0 90", "    frame inner\n      pos 100 0\n      size 40 40\n      button inner\n    end\n");
        check(press(p, 120, 220, "inner") && !press(p, 220, 120, "inner"), "a click follows an animation's turn");
    }
    {
        Painter p;
        p.ui.setMirrored(true);
        animated(p, "x 0 100");
        check(p.is(180, 120, 255, 255, 255) && press(p, 180, 120, "b") && !press(p, 280, 120, "b"), "a click follows an animation on a mirrored screen");
    }
    {
        Painter p;
        p.ui.setReducedMotion(true);
        animated(p, "x 0 200");
        check(press(p, 120, 120, "b") && !press(p, 320, 120, "b"), "with reduced motion the click stays with the node");
    }
    {
        Painter p; // a card that turned over: only the side that is seen takes the click
        p.host.files["ui/t.ui"] = "@format ui 1\nanimate go\n  duration 1\n  tiltY 0 180\n  loop once\nend\nboard t 400 400\n  frame card\n    pos 100 100\n    size 100 100\n    play go\n"
                                  "    frame back\n      size 100 100\n      fill #0000FF\n      tilt 0 180\n      backHidden\n      button back\n    end\n"
                                  "    frame front\n      size 100 100\n      fill #00FF00\n      backHidden\n      button front\n    end\n  end\nend\n";
        p.screen = p.ui.open("ui/t.ui");
        p.frame(0.0);
        const bool before = press(p, 150, 150, "front");
        for (int i = 0; i < 80; ++i) p.frame();
        check(before && p.is(150, 150, 0, 0, 255) && press(p, 150, 150, "back") && !press(p, 150, 150, "front"), "a card's hidden side takes no clicks");
    }
    {
        Painter p; // a value of the game moves it
        p.vm.set("open", true);
        p.open(button + "    when {open} shift 200 0\n  end\n");
        for (int i = 0; i < 20; ++i) p.frame();
        check(press(p, 320, 120, "b") && !press(p, 120, 120, "b"), "a click follows a state of the game's values");
    }
    for (const char* lines : {"    on hover shift 100 0\n", "    on hover play away\n"}) { // or it would jump back and forth under the pointer
        Painter p;
        p.host.files["ui/t.ui"] = std::string("@format ui 1\nanimate away\n  duration 0.1\n  x 0 100\n  loop once\nend\nboard t 400 400\n") + button + lines + "  end\nend\n";
        p.screen = p.ui.open("ui/t.ui");
        p.in.mouse = p.in.mouseMoved = true, p.in.mouseX = p.in.mouseY = 120;
        for (int i = 0; i < 40; ++i) p.frame();
        check(p.is(220, 120, 255, 255, 255) && p.is(120, 120, 0, 0, 0) && press(p, 120, 120, "b"), "what hovering does to a node leaves its click area");
    }
    {
        Painter p; // a popup isn't drawn with the frame it is written in, a scroll area is
        p.host.files["ui/t.ui"] = "@format ui 1\nanimate go\n  duration 1\n  x 0 200\n  loop once\nend\nboard t 400 400\n  frame panel\n    pos 0 100\n    size 100 100\n    play go\n"
                                  "    frame area\n      size 100 100\n      clip\n      scroll\n      layout column\n      frame long\n        size 100 400\n        fill #FF0000\n      end\n    end\n"
                                  "    frame menu\n      pos 0 250\n      size 50 50\n      popup\n      frame item\n        size 50 50\n        button item\n      end\n    end\n  end\nend\n";
        p.screen = p.ui.open("ui/t.ui");
        p.frame(0.0);
        for (int i = 0; i < 80; ++i) p.frame();
        const auto top = [&] { for (const mkui::NodeBox& b : p.ui.boxes(p.screen)) if (std::fabs(b.h - 400.0f) < 1.0f && b.w < 101.0f) return b.y; return 0.0f; };
        const float before = top();
        p.in.mouse = true, p.in.mouseX = 250, p.in.mouseY = 150, p.in.wheel = -1.0f;
        p.frame(0.0);
        const float after = top();
        p.in.mouseX = 50;
        p.frame(0.0);
        p.in.wheel = 0.0f;
        check(after < before && top() == after, "the wheel finds a scroll area where it is drawn");
    }
}


void testBidi() {
    using namespace mkui;
    const u32 text[] = {'a', 'b', ' ', 0x5D0, 0x5D1, ' ', '1', '2', ' ', 0x5D2, '!'}; // ab ALEF BET 12 GIMEL !
    constexpr size_t n = std::size(text);
    u8 levels[n];
    u32 order[n];
    check(bidiLevels(text, n, TextDirection::Auto, levels) == 0, "a paragraph runs like its first letter");
    check(levels[0] == 0 && levels[3] == 1 && levels[6] == 2 && levels[9] == 1 && levels[10] == 0, "levels");
    bidiOrder(levels, n, 0, order);
    const u32 shown[] = {0, 1, 2, 9, 8, 6, 7, 5, 4, 3, 10};
    check(std::equal(std::begin(shown), std::end(shown), order), "digits keep their order inside right-to-left text");
    check(bidiLevels(text, n, TextDirection::RightToLeft, levels) == 1 && levels[0] == 2 && levels[10] == 1, "the direction can be set");
    check(joinedForm(0, 0x628, 0) == 0xFE8F && joinedForm(0, 0x628, 0x628) == 0xFE91 && joinedForm(0x628, 0x628, 0x628) == 0xFE92 && joinedForm(0x628, 0x628, 0) == 0xFE90,
          "Arabic letters take their form from their neighbors");
    check(joinedForm(0x627, 0x628, 0) == 0xFE8F && joinedForm(0x628, 0x627, 0x628) == 0xFE8E, "alef joins only to the letter before it");
    check(lamAlef(0x644, 0x627, false) == 0xFEFB && lamAlef(0x644, 0x627, true) == 0xFEFC && lamAlef(0x628, 0x627, false) == 0, "lam and alef");
}

void testTextFeatures() {
    struct TextBench {
        FontHost host;
        mkui::ValueModel vm;
        mkui::System ui{host, mkui::valueBinder()};
        mkui::ScreenId screen = 0;
        mkui::FrameInput in;
        void open(const std::string& text) {
            host.files["ui/t.ui"] = text;
            screen = ui.open("ui/t.ui");
            ui.bind(screen, vm.model());
            frame();
        }
        void frame(double dt = 0.016) {
            ui.update(in, {0, 0, 1000, 700}, dt);
            ui.render();
        }
    } b;
    b.open("@format ui 1\nboard t 1000 700\n  text spoken\n    size 600 hug\n    content One. Two\n    typewriter 10 pause 1\n    typedAction shown\n  end\n"
           "  text link\n    pos 0 100\n    size hug hug\n    content Go to <link:shop>the shop</link>\n  end\n"
           "  text fitted\n    pos 0 200\n    size 200 40\n    content A long line that is much wider than its box\n    fontSize 80\n    wrap none\n    autoSize 6\n  end\n"
           "  text column\n    pos 700 0\n    size hug hug\n    writing vertical\n    content \xEA\xB0\x80\xEB\x82\x98\xEB\x8B\xA4\n    fontSize 40\n  end\n"
           "  text wide\n    pos 0 300\n    size 300 hug\n    textAlign justify\n    content some words that need more than one line to be shown\n  end\n"
           "  text filled\n    pos 0 500\n    size hug hug\n    content HHHH\n    textFill linear 0 0 1 0 #FF0000 #0000FF\n  end\n"
           "  text reading\n    pos 0 600\n    size hug hug\n    content <ruby:abc>X</ruby>\n  end\nend\n");
    check(b.ui.info(b.screen).errors.empty(), "text lines are read");
    const auto count = [&](const char* name) {
        const std::vector<mkui::NodeBox> boxes = b.ui.boxes(b.screen);
        const std::vector<mkui::Quad>& quads = b.ui.render();
        size_t out = 0;
        for (size_t i = 0; i < quads.size(); ++i)
            out += (quads[i].flags & mkui::kQuadKinds) == mkui::kQuadGlyph && boxes[b.ui.quadBoxes()[i]].name == name;
        return out;
    };
    check(count("spoken") < 3 && b.ui.typing(b.screen, "spoken"), "a typewriter starts with little");
    for (int i = 0; i < 40; ++i) b.frame(0.016f);
    check(count("spoken") == 4, "it rests after a sentence");
    check(b.ui.finishTyping(b.screen, "spoken"), "it can be finished");
    b.frame();
    bool shown = false;
    for (const mkui::Action& a : b.ui.actions()) shown |= a.name == "shown";
    check(shown && count("spoken") == 7 && !b.ui.finishTyping(b.screen, "spoken"), "then all of it is there, and its action fires once");

    const auto boxOf = [&](const char* name) {
        for (const mkui::NodeBox& n : b.ui.boxes(b.screen))
            if (n.name == name) return n;
        return mkui::NodeBox{};
    };
    const mkui::NodeBox fitted = boxOf("fitted"), column = boxOf("column"), reading = boxOf("reading"), link = boxOf("link");
    check(!fitted.overflow && fitted.fontSize < 80 && fitted.fontSize >= 6, "autoSize fits the box");
    check(column.h > column.w * 1.5f, "vertical writing goes down");
    check(reading.h > 24 * 1.2f + 8, "a reading takes room above its letters");
    check(count("reading") == 4, "and is drawn");

    const std::vector<mkui::Quad> filled = [&] {
        std::vector<mkui::Quad> out;
        const std::vector<mkui::NodeBox> boxes = b.ui.boxes(b.screen);
        const std::vector<mkui::Quad>& quads = b.ui.render();
        for (size_t i = 0; i < quads.size(); ++i)
            if (boxes[b.ui.quadBoxes()[i]].name == "filled") out.push_back(quads[i]);
        return out;
    }();
    check(filled.size() == 4 && (filled[0].flags & mkui::kQuadLinear) && (filled[0].color0 & 0xFF) > 200 && ((filled[3].color1 >> 16) & 0xFF) > 200, "textFill runs over the whole text");

    const float scale = b.ui.info(b.screen).scale;
    const auto press = [&](float x, float y) {
        b.in.mouse = true, b.in.mouseX = x * scale + b.ui.info(b.screen).originX, b.in.mouseY = y * scale + b.ui.info(b.screen).originY;
        b.in.mouseDown = b.in.mousePressed = true;
        b.frame();
        b.in.mousePressed = b.in.mouseDown = false;
        b.frame();
        std::string fired;
        for (const mkui::Action& a : b.ui.actions()) fired = a.name + ":" + a.field;
        return fired;
    };
    check(press(link.x + link.w - 10, link.y + link.h * 0.5f) == "shop:shop", "a link fires its name");
    check(press(link.x + 4, link.y + link.h * 0.5f).empty(), "the words around it don't");
}


void testLocale() {
    using namespace mkui;
    const auto grouped = [](const Locale& l, f64 x, int decimals) { std::string out; appendGrouped(out, l, x, decimals); return out; };
    const auto brief = [](const Locale& l, f64 x) { std::string out; appendShort(out, l, x, 1); return out; };
    const auto date = [](const Locale& l, i64 at, const char* pattern) { std::string out; appendDate(out, l, at, pattern); return out; };
    const auto plural = [](const Locale& l, f64 n, const char* choices) { std::string out; appendPlural(out, l, n, choices); return out; };
    const Locale en = localeOf("en"), ko = localeOf("ko-KR"), de = localeOf("de"), hi = localeOf("hi"), ru = localeOf("ru"), ar = localeOf("ar");
    check(grouped(en, 1234567.891, 2) == "1,234,567.89" && grouped(en, -0.001, 1) == "0.0" && grouped(en, 999.0, 0) == "999", "numbers in English");
    check(grouped(de, 1234567.5, 1) == "1.234.567,5" && grouped(hi, 1234567, 0) == "12,34,567", "other separators and groups");
    check(brief(en, 1234) == "1.2K" && brief(en, 999999) == "999.9K" && brief(en, 2000000) == "2M" && brief(en, 12) == "12", "short numbers");
    check(brief(ko, 12345) == "1.2\xEB\xA7\x8C" && brief(ko, 9999) == "9,999", "short numbers by ten thousands");
    check(date(en, 0, "YYYY-MM-DD ddd HH:mm:ss") == "1970-01-01 Thu 00:00:00", "the first second");
    check(date(en, 1709208000, "D MMMM YY, h:mm A") == "29 February 24, 12:00 PM", "a leap day");
    check(date(en, -1, "YYYY/M/D HH:mm") == "1969/12/31 23:59" && date(en, 0, "'at' H") == "at 0", "before 1970, and letters that stay");
    Locale seoul = ko;
    seoul.offsetMinutes = 540;
    check(date(seoul, 1709208000, "M/D HH") == "2/29 21", "the player's clock");
    check(plural(en, 1, "one=# item;other=# items") == "1 item" && plural(en, 1500, "one=# item;other=# items") == "1,500 items", "plural in English");
    check(plural(en, 0, "0=nothing;one=# item;other=# items") == "nothing" && plural(ko, 1, "one=a;other=b") == "b", "a number's own words; no plural forms");
    check(std::string(pluralForm(ru.plural, 21)) == "one" && std::string(pluralForm(ru.plural, 3)) == "few" && std::string(pluralForm(ru.plural, 12)) == "many", "plural in Russian");
    check(std::string(pluralForm(ar.plural, 2)) == "two" && std::string(pluralForm(ar.plural, 103)) == "few" && ar.rightToLeft, "plural in Arabic");

    Bench b;
    b.vm.set("gold", 12345), b.vm.set("rate", 0.256f), b.vm.set("items", 1), b.vm.set("who", "female"), b.vm.set("up", 5), b.vm.set("left", 3725);
    b.open("@format ui 1\nboard t 1000 500\n  text a\n    content {gold:n} {gold:short} {rate:pct1} {items:plural one=# item;other=# items} {who:select male=he;female=she} {up:+n} {up:pad3} {left:hours}\n  end\nend\n");
    check(b.ui.textOf(b.screen, "a") == "12,345 12.3K 25.6% 1 item she +5 005 1:02:05", "formats in a text");
    b.ui.setLocale(de);
    b.frame();
    check(b.ui.textOf(b.screen, "a").rfind("12.345 ", 0) == 0, "the language can change while the screen is open");
}

// "name:text name:text ...": what the texts of the open screen show, from the first to the last
std::string textsOf(Bench& b, const char* only) {
    std::map<std::string, int> seen;
    std::string out;
    for (const mkui::NodeBox& n : b.ui.boxes(b.screen)) {
        if (!n.text) continue;
        const std::string text = b.ui.textOf(b.screen, n.name + "#" + std::to_string(seen[n.name]++));
        if (!n.visible || (only && n.name != only)) continue;
        out += only ? text + " " : n.name + ":" + text + " ";
    }
    return out;
}

void testListViews() {
    Bench b;
    const auto fill = [&](std::initializer_list<std::tuple<const char*, const char*, int>> rows) {
        std::vector<mkui::ValueModel>& list = b.vm.list("items");
        list.clear();
        list.resize(rows.size());
        size_t i = 0;
        for (const auto& [name, kind, price] : rows) list[i].set("name", name), list[i].set("kind", kind), list[i++].set("price", price);
    };
    const auto shown = [&](const char* node) { return textsOf(b, node); };
    fill({{"Sword", "weapon", 30}, {"apple", "food", 5}, {"Bow", "weapon", 20}, {"Bread", "food", 5}});
    b.vm.set("tab", ""), b.vm.set("find", ""), b.vm.set("by", "name"), b.vm.set("down", false);
    const std::string head = "@format ui 1\nboard t 1000 500\n  frame list\n    size 300 hug\n    layout column\n    list items\n",
                      row = "    text row\n      content {name}\n      size hug 20\n", tail = "  end\nend\n";
    b.open(head + "    sort price descending name\n    filterBy kind tab\n    search find name\n" + row + "    end\n    text none\n      rowFor empty\n      content nothing\n    end\n" + tail);
    check(b.ui.info(b.screen).errors.empty(), "list lines are read");
    check(shown("row") == "Sword Bow apple Bread ", "sorted by two fields, one downwards");
    b.vm.set("tab", "Food");
    b.frame();
    check(shown("row") == "apple Bread ", "filterBy a field of the view model");
    b.vm.set("find", "BRE");
    b.frame();
    check(shown("row") == "Bread " && shown("none").empty(), "search doesn't mind the case");
    b.vm.set("find", "xyz");
    b.frame();
    check(shown("row").empty() && shown("none") == "nothing ", "no rows: the empty template");

    Bench g;
    std::swap(b.vm, g.vm);
    g.open(head + "    group kind\n    sortBy by down\n    filter {price} < 30\n    text title\n      rowFor header\n      content {kind}\n    end\n    text cheap\n      rowFor {price} <= 5\n      content {name}\n    end\n" + row + "    end\n" + tail);
    check(textsOf(g) == "title:food cheap:apple cheap:Bread title:weapon row:Bow ", "groups with headers, a template by a condition, a filter");
    g.vm.set("down", true);
    g.frame();
    check(textsOf(g, "cheap") == "Bread apple ", "sorted by the field the view model names, downwards");
}

void testRowKeys() {
    Bench b;
    std::vector<mkui::ValueModel>& list = b.vm.list("items");
    const auto fill = [&](std::initializer_list<const char*> ids) {
        list.clear();
        list.resize(ids.size());
        size_t i = 0;
        for (const char* id : ids) list[i++].set("id", id);
    };
    fill({"a", "b", "c"});
    b.open("@format ui 1\nboard t 1000 500\n  frame list\n    size 300 hug\n    layout column\n    list items\n    rowKey id\n"
           "    frame row\n      size 200 40\n      button pick\n      fill #FF0000\n      leave 0.2 40 0\n    end\n  end\nend\n");
    const auto solid = [&] {
        size_t k = 0;
        for (const mkui::Quad& q : b.ui.render())
            if (q.rect[3] == 40.0f && (q.color0 >> 24) == 255) ++k;
        return k;
    };
    check(solid() == 3, "three rows");
    fill({"b", "c"});
    b.frame(); // sees that it is gone
    b.frame();
    const std::vector<mkui::Quad>& quads = b.ui.render();
    size_t fading = 0;
    for (const mkui::Quad& q : quads) fading += (q.color0 >> 24) > 0 && (q.color0 >> 24) < 255;
    check(solid() == 2 && fading == 1, "the row that went away fades");
    for (int i = 0; i < 20; ++i) b.frame();
    check(b.ui.render().size() == 2, "and is gone after that");
}


void testAccessTree() {
    using mkui::AccessRole;
    Bench b;
    b.vm.set("sound", true), b.vm.set("volume", 0.5f), b.vm.set("hp", 0.25f), b.vm.set("news", "one"), b.vm.set("secret", "abc");
    std::vector<mkui::ValueModel>& list = b.vm.list("items");
    list.resize(3);
    for (size_t i = 0; i < 3; ++i) list[i].set("name", std::string(1, static_cast<char>('a' + i)));
    b.host.files["ui/a.png"] = "a";
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame sound\n    size 200 40\n    toggle sound\n    hint Turns the music off\n    text caption\n      content <1>Sound</1>\n    end\n  end\n"
           "  frame volume\n    pos 0 50\n    size 200 20\n    slider volume 0 1 0.1\n    label Volume\n  end\n  frame hp\n    pos 0 80\n    size 200 20\n    label Health\n    widthRatio hp\n  end\n"
           "  image art\n    pos 0 110\n    size 20 20\n    src ui/a.png\n  end\n  text news\n    pos 0 140\n    content {news}\n    live now\n  end\n  text dots\n    pos 0 170\n    content ...\n    unread\n  end\n"
           "  frame list\n    pos 0 200\n    size 200 hug\n    layout column\n    list items\n    frame row\n      size 200 20\n      button pick\n      text what\n        content {name}\n      end\n    end\n  end\n"
           "  text code\n    pos 0 300\n    size 200 30\n    textInput secret\n    inputType password\n    label Code\n  end\nend\n");
    check(b.ui.info(b.screen).errors.empty(), "accessibility lines are read");
    const std::vector<mkui::AccessNode> tree = b.ui.accessTree(b.screen);
    const auto of = [&](const char* name, int which = 0) {
        for (const mkui::AccessNode& a : tree)
            if (a.name == name && which-- == 0) return a;
        return mkui::AccessNode{};
    };
    const mkui::AccessNode sound = of("sound"), row = of("row", 1);
    check(sound.role == AccessRole::Toggle && sound.label == "Sound" && sound.checked && b.ui.spoken(sound) == "Sound, switch, on, Turns the music off", "a toggle is named by the text in it");
    check(of("caption").name.empty(), "which isn't read again");
    check(of("volume").adjustable && b.ui.spoken(of("volume")) == "Volume, slider, 50%", "a slider");
    check(of("hp").role == AccessRole::Progress && of("hp").value == "25%", "a bar");
    check(of("art").name.empty() && of("dots").name.empty(), "a picture without a name and what is unread are left out");
    check(row.role == AccessRole::Button && row.row == 1 && row.rows == 3 && b.ui.spoken(row) == "b, button, 2 of 3" && tree[static_cast<size_t>(row.parent)].role == AccessRole::List, "a row knows its place");
    check(of("code").secret && of("code").value.empty(), "a password isn't said");
    check(b.ui.perform(b.screen, of("volume").id, mkui::AccessAction::Increase) && std::fabs(b.vm.getFloat("volume") - 0.6f) < 1e-4f, "a reader can turn a slider");
    check(!b.ui.perform(b.screen, sound.id, mkui::AccessAction::Decrease) && b.ui.perform(b.screen, sound.id, mkui::AccessAction::Press) && !b.vm.getBool("sound"), "and press a toggle");

    b.ui.setScreenReader(true);
    b.frame();
    const auto says = [&](const char* text) {
        return std::any_of(b.ui.announcements().begin(), b.ui.announcements().end(), [&](const mkui::Announcement& a) { return a.text == text; });
    };
    check(says("one"), "a live text is said");
    b.frame();
    check(b.ui.announcements().empty(), "once");
    b.vm.set("news", "two");
    b.frame(); // laid out with it, said in the next one
    b.frame();
    check(says("two"), "and again when it changes");
    b.in.navigation = b.in.down = true;
    b.frame();
    check(says("Sound, switch, off, Turns the music off"), "the focus is said");
    b.in.confirm = true;
    b.frame();
    b.frame();
    check(says("on"), "a new value there alone");
    b.ui.say("Mina joined");
    b.frame();
    check(says("Mina joined"), "what the game says itself");
    b.frame();
    check(b.ui.announcements().empty(), "once too");

    b.vm.set("quality", "High");
    b.host.files["ui/options.ui"] = "@format ui 1\nboard t 1000 500\n  navigation\n  text title\n    content Options\n    role heading\n  end\n  frame next\n    pos 0 50\n    size 40 40\n    button next\n"
                                    "    label Quality\n    value {quality}\n    text arrow\n      content >\n    end\n  end\nend\n";
    const mkui::ScreenId options = b.ui.open("ui/options.ui", 5);
    b.ui.bind(options, b.vm.model());
    b.in.confirm = b.in.down = false;
    b.frame();
    b.in.down = true;
    b.frame();
    b.in.down = false;
    const std::vector<mkui::Announcement> first = b.ui.announcements();
    b.frame();
    const std::vector<mkui::Announcement> both[2] = {first, b.ui.announcements()};
    check(b.ui.info(options).errors.empty() && std::any_of(std::begin(both), std::end(both), [](const auto& l) { return !l.empty() && l.back().text == "Quality, button, High"; }), "\"value\" is said as the value");
    b.vm.set("quality", "Low");
    b.frame();
    check(says("Low"), "and when it changes");
    b.ui.close(options);
    b.frame();
    b.frame();
    check(!says("Options"), "a screen that closed has no heading");
    const mkui::ScreenId again = b.ui.open("ui/options.ui", 5);
    b.ui.bind(again, b.vm.model());
    for (int i = 0; i < 4 && !says("Options"); ++i) b.frame();
    check(says("Options") && b.ui.announcements()[0].now, "a screen that opens says its heading");

    check(mkui::simulateColorVision(0xFF0000FFu, mkui::ColorVision::Normal) == 0xFF0000FFu, "no change without a deficiency");
    const mkui::u32 red = mkui::simulateColorVision(mkui::rgba(255, 0, 0, 255), mkui::ColorVision::Deuteranopia), white = mkui::simulateColorVision(0xFFFFFFFFu, mkui::ColorVision::Protanopia);
    check((red & 0xFF) < 200 && ((red >> 8) & 0xFF) > 100 && (white & 0xFF) >= 253, "red turns brownish, white stays");
    std::string plain;
    mkui::appendPlainText(plain, "<2>1 < 2</2> <cap:E><img:ui/a.png> <link:x>go</link>");
    check(plain == "1 < 2 E go", "tags aren't read");
}

void testMirrored() {
    Bench b;
    b.vm.set("v", 0.0f);
    b.open("@format ui 1\nboard t 1000 500\n  navigation\n  frame a\n    pos 100 0\n    size 200 50\n    button left\n    fill #FF0000\n    radius 10 0 0 0\n  end\n"
           "  frame b\n    pos 400 0\n    size 200 50\n    button right\n  end\n  frame bar\n    pos 0 100\n    size 400 20\n    slider v 0 1 0.01\n  end\n"
           "  frame map\n    pos 0 200\n    size 300 50\n    mirror off\n    frame pin\n      pos 10 0\n      size 40 40\n      button pin\n    end\n  end\nend\n");
    b.ui.setMirrored(true);
    b.frame();
    check(b.box("a").x == 700 && b.box("b").x == 400 && b.box("bar").x == 600, "boxes stand on the other side");
    check(b.box("map").x == 700 && b.box("pin").x == 710, "what keeps its order moves as a whole");
    const mkui::Quad q = b.ui.render()[0];
    check(q.rect[0] == 700.0f && q.radii[1] == 10.0f && q.radii[0] == 0.0f, "drawn there, its corners too");
    const auto click = [&](float x, float y) {
        b.mouse(x, y, true, true);
        std::string fired = b.ui.actions().empty() ? "" : b.ui.actions()[0].name;
        b.mouse(x, y, false);
        for (const mkui::Action& a : b.ui.actions()) fired = a.name;
        return fired;
    };
    check(click(720, 10) == "left" && click(420, 10) == "right" && click(715, 210) == "pin" && click(100, 10).empty(), "and pressed there");
    click(700, 110);
    check(std::fabs(b.vm.getFloat("v") - 0.75f) < 0.02f, "a slider grows to the left");
    b.ui.setMirrored(false);
    b.frame();
    check(b.box("a").x == 100, "and back");
}

void testTextScale() {
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  text a\n    size hug hug\n    fontSize 20\n    content Hello\n  end\n  text b\n    size hug hug\n    fontSize 20\n    textScale off\n    content Hello\n  end\nend\n");
    const float before = b.box("a").h;
    b.ui.setTextScale(1.5f);
    b.frame();
    check(std::fabs(b.box("a").h - before * 1.5f) < 0.6f && b.box("a").fontSize == 30.0f && b.box("b").h == before, "text grows, but not where it is off");

    mkui::Theme theme;
    MemoryHost host;
    host.files["ui/theme.ui"] = "color ink #111111\nnumber gap 4\nshadow card 0 4 8 0 #000000\nshadow card 0 8 8 0 #000000\n"
                                "variant contrast color ink #000000\nvariant contrast number gap 8\nvariant contrast shadow card 0 0 2 0 #FFFFFF\nvariant dark color ink #EEEEEE\n";
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty() && theme.variants.size() == 2 && theme.colors[0].second == mkui::rgba(0x11, 0x11, 0x11, 255) && theme.resources.size() == 2, "variants wait");
    mkui::loadTheme(theme, host, &errors, {"dark", "contrast"});
    check(errors.empty() && theme.colors[0].second == mkui::rgba(0, 0, 0, 255) && theme.numbers[0].second == 8.0f && theme.resources.size() == 1, "the later variant wins, and a shadow's layers go together");
    host.files["ui/theme.ui"] = "variant dark color ink #EEEEEE\n";
    mkui::loadTheme(theme, host, &errors, {"dark"});
    check(errors.size() == 1, "a variant changes what is there");
}


// A left-handed camera at the origin that looks along +z: 90 degrees across, square pixels in a 2:1 view
void lookAhead(mkui::System& ui, float x = 0.0f) {
    const float n = 0.1f, f = 100.0f, d = f / (f - n);
    const float camera[16] = {1, 0, 0, 0, 0, 2, 0, 0, 0, 0, d, 1, -x, 0, -n * d, 0};
    ui.setCamera(camera);
}

void testPanels() {
    Bench b;
    b.vm.set("v", 0.0f);
    b.host.files["ui/flat.ui"] = "@format ui 1\nboard flat 1000 500\nend\n";
    b.host.files["ui/p.ui"] = "@format ui 1\nboard p 200 100\n  navigation\n  frame go\n    pos 0 0\n    size 100 100\n    button go\n    fill #FF0000\n  end\n"
                              "  frame bar\n    pos 100 40\n    size 100 20\n    slider v 0 1 0.01\n    fill #00FF00\n  end\nend\n";
    const mkui::ScreenId id = b.ui.openWorld("ui/p.ui");
    b.ui.bind(id, b.vm.model());
    mkui::Panel p;
    p.center[2] = 2.0f, p.unit = 0.01f; // 2 x 1 of the world, 2 in front: from x 250 to 750 and y 0 to 500 / 2
    const auto step = [&] {
        b.ui.update(b.in, b.view, 0.016);
        b.in.mousePressed = b.in.confirm = b.in.right = false;
        lookAhead(b.ui);
        b.ui.drawPanel(id, p);
        b.ui.render();
    };
    step();
    check(b.ui.panels().size() == 1, "a panel in front of the camera is drawn");
    const mkui::PanelDraw d = b.ui.panels()[0];
    check(d.quads.size() == 2 && std::fabs(d.width - 200.0f * d.density) < 0.01f && d.density >= 2.0f && d.density < 4.0f, "with about as many pixels as it covers");
    float c[4];
    mkui::panelPoint(d, 0.0f, 0.0f, c);
    check(std::fabs(c[0] / c[3] + 0.5f) < 1e-3f && std::fabs(c[1] / c[3] - 0.5f) < 1e-3f && std::fabs(c[3] - 2.0f) < 1e-3f, "its top left corner in clip space");
    check(d.normal[2] < -0.99f, "it faces the camera");
    check(b.ui.render().empty(), "and isn't a part of the screen");

    const float eye[3] = {0, 0, 0}, ahead[3] = {0, 0, 1};
    mkui::PanelHit hit;
    check(b.ui.castRay(eye, ahead, hit) && hit.screen == id && std::fabs(hit.x - 100.0f) < 0.1f && std::fabs(hit.y - 50.0f) < 0.1f && std::fabs(hit.distance - 2.0f) < 1e-3f, "a ray meets its middle");
    const float aside[3] = {1, 0, 0};
    check(!b.ui.castRay(eye, aside, hit) && hit.screen == mkui::kNoScreen, "or misses it");
    float from[3], way[3];
    check(b.ui.pixelRay(375, 250, from, way) && std::fabs(way[0] / way[2] + 0.25f) < 1e-3f && std::fabs(from[2]) < 1e-3f, "the ray through a pixel");

    // The mouse at it: "go" is on the left half
    b.in.mouse = true, b.in.mouseX = 375, b.in.mouseY = 250, b.in.mouseDown = b.in.mousePressed = true;
    step();
    check(b.ui.wantsMouse(), "a panel takes the mouse");
    b.in.mouseDown = false;
    step();
    check(b.ui.actions().size() == 1 && b.ui.actions()[0].name == "go" && b.ui.actions()[0].screen == id, "a button on a panel");
    b.in = {};
    b.in.ray = true, b.in.mouseDown = b.in.mousePressed = true;
    b.in.rayDirection[0] = 0.25f; // logical x 150: the middle of the slider
    step();
    check(std::fabs(b.vm.getFloat("v") - 0.5f) < 0.02f, "a slider by a ray");
    b.in.rayDirection[0] = 2.0f;
    step();
    check(b.vm.getFloat("v") == 1.0f, "a drag goes on beside the panel");
    b.in.rayDirection[2] = -1.0f;
    step();
    check(b.vm.getFloat("v") == 1.0f, "and stays when the ray points away");
    b.in = {};
    step();

    b.in.navigation = b.in.right = true;
    step();
    b.in.confirm = true;
    step();
    check(b.ui.actions().empty(), "keys don't reach a panel by themselves");
    b.ui.setPanelFocus(id);
    b.vm.set("v", 0.0f);
    b.in.right = true;
    step();
    b.in.confirm = true;
    step();
    check(b.ui.actions().size() == 1, "the panel with the focus takes them");

    // Turned round, bent, far
    p.right[0] = -1.0f;
    step();
    check(b.ui.panels().empty(), "nothing from behind");
    p.twoSided = true;
    step();
    check(b.ui.panels().size() == 1, "unless it has two sides");
    p.right[0] = 1.0f, p.twoSided = false, p.curve = 2.0f; // around the camera
    step();
    const float left[3] = {std::sin(-0.4f), 0, std::cos(-0.4f)};
    check(b.ui.castRay(eye, left, hit) && std::fabs(hit.distance - 2.0f) < 1e-3f && std::fabs(hit.x - 20.0f) < 0.2f, "every point of a bent panel is as far away");
    check(mkui::panelColumns(b.ui.panels()[0]) > 8, "drawn in columns");
    p.curve = 0.0f, p.center[2] = -2.0f;
    step();
    check(b.ui.panels().empty(), "nothing behind the camera");
    p.center[2] = 20.0f;
    step();
    check(b.ui.panels()[0].density < 0.6f, "fewer pixels far away");

    mkui::PanelList list;
    mkui::PanelDraw one;
    one.width = 100, one.height = 100;
    one.transform[0] = one.transform[5] = one.transform[10] = one.transform[15] = 1.0f;
    one.quads.push_back(shapeQuad(-10, 10, 80, 50, 0));
    one.quads[0].clip[0] = 0, one.quads[0].clip[2] = 60;
    mkui::tessellatePanel(one, list, 25.0f);
    float lo = 1e9f, hi = -1e9f, widest = 0.0f;
    for (size_t i = 0; i + 2 < list.indices.size(); i += 3) {
        float a = 1e9f, z = -1e9f;
        for (size_t k = 0; k < 3; ++k) a = std::min(a, list.vertices[list.indices[i + k]].x), z = std::max(z, list.vertices[list.indices[i + k]].x);
        lo = std::min(lo, a), hi = std::max(hi, z), widest = std::max(widest, z - a);
    }
    check(list.commands.size() == 1 && std::fabs(lo) < 1e-3f && std::fabs(hi - 60.0f) < 1e-3f && widest < 25.01f, "triangles are cut to the clip box and the grid");
}

void testTags() {
    Bench b;
    b.host.files["ui/tag.ui"] = "@format ui 1\nlocal distance 0\nlocal onEdge false\nlocal edgeAngle 0\nboard tag 100 20\n  frame back\n    size 100 20\n    fill #FFFFFF\n  end\n"
                                "  frame arrow\n    pos 0 0\n    size 10 10\n    fill #FF0000\n    visible onEdge\n  end\nend\n";
    b.open("@format ui 1\nboard t 1000 500\nend\n");
    const mkui::ScreenId tag = b.ui.openWorld("ui/tag.ui");
    const auto draw = [&](std::initializer_list<std::array<float, 3>> at, const mkui::TagOptions& o) {
        b.ui.update(b.in, b.view, 0.016);
        lookAhead(b.ui);
        for (const auto& p : at) b.ui.drawAt(tag, p[0], p[1], p[2], {}, o);
        return b.ui.render();
    };
    mkui::TagOptions o;
    o.fullSizeAt = 10.0f, o.minScale = 0.25f, o.maxScale = 1.0f;
    const float full = draw({{0, 0, 10}}, o).at(0).rect[2];
    check(std::fabs(draw({{0, 0, 20}}, o).at(0).rect[2] - full * 0.5f) < 0.01f && std::fabs(draw({{0, 0, 90}}, o).at(0).rect[2] - full * 0.25f) < 0.01f && draw({{0, 0, 2}}, o).at(0).rect[2] == full, "smaller far away, within its limits");
    const std::vector<mkui::Quad> two = draw({{0, 0, 10}, {0, 0, 20}}, o);
    check(two.size() == 2 && two[0].rect[2] < two[1].rect[2], "the near one is on top");
    o = {};
    o.fadeFrom = 10.0f, o.fadeTo = 20.0f;
    check((draw({{0, 0, 15}}, o).at(0).color0 >> 24) == 128 && draw({{0, 0, 25}}, o).empty(), "fades with the distance");
    o = {};
    o.clampToEdges = true;
    const std::vector<mkui::Quad> right = draw({{50, 0, 10}}, o);
    check(right.size() == 2 && right[0].rect[0] > 850.0f && b.ui.textOf(tag, "back").empty(), "clamped to the edge, where its arrow shows");
    const std::vector<mkui::Quad> behind = draw({{-5, 0, -10}}, o);
    check(behind.size() == 2 && behind[0].rect[0] < 100.0f, "what is behind on the left is at the left edge");
}


void testMachineSource() {
    std::string text = "@format ui 1\nmachine door\n  # how it opens\n  state closed\n  state open opened\n  go closed open on use\n  go open closed after 2\nend\n# the hall\nboard t 100 100\nend\n";
    std::vector<mkui::MachineBlock> all = mkui::machineBlocks(text);
    check(all.size() == 1 && all[0].name == "door" && all[0].line == 2 && all[0].plain, "a machine is read");
    check(all[0].states.size() == 2 && all[0].states[1].action == "opened" && all[0].steps.size() == 2 && all[0].steps[1].how == "after" && all[0].steps[1].what == "2", "with its states and steps");
    mkui::renameState(all[0], 1, "wide");
    all[0].steps.push_back({"any", "closed", "when", "{hp} < 1"});
    check(mkui::setMachine(text, all[0]) == 2 && text.find("  # how it opens\n") != std::string::npos && text.find("  go closed wide on use\n  go wide closed after 2\n  go any closed when {hp} < 1\nend\n") != std::string::npos, "written back, its comment kept");
    mkui::MachineBlock fresh;
    fresh.name = "lamp";
    fresh.states = {{"off", ""}, {"on", ""}};
    check(mkui::setMachine(text, fresh) == 10 && text.find("end\nmachine lamp\n  state off\n  state on\nend\n# the hall\nboard") != std::string::npos, "a new one goes above the board and its comment");
    check(mkui::machineBlocks(text).size() == 2 && mkui::removeMachine(text, 2) && mkui::machineBlocks(text).size() == 1 && !mkui::removeMachine(text, 1), "removed");
    MemoryHost host;
    mkui::Document doc;
    mkui::parseDocument(text, "ui/t.ui", doc, host, nullptr);
    check(doc.errors.empty() && doc.machines.size() == 1, "what is written can be read");
    mkui::Source source;
    std::string error;
    check(mkui::parseSource(text, source, &error) && mkui::writeSource(source) == text, "the editor keeps a machine as it is");
}

void testInspect() {
    Bench b;
    b.vm.set("hp", 7), b.vm.set("shown", false);
    b.open("@format ui 1\nboard t 1000 500\n  frame side\n    size 100 100\n    visible shown\n    text inside\n      content x\n    end\n  end\n  frame row\n    layout row\n    size hug 40\n    text life\n      content {hp} of {most}\n      fontSize 20\n    end\n  end\nend\n");
    b.frame();
    const std::vector<mkui::NodeBox> boxes = b.ui.boxes(b.screen);
    const auto of = [&](const char* node, const char* what) {
        for (size_t i = 0; i < boxes.size(); ++i)
            if (boxes[i].name == node)
                for (const auto& [name, value] : b.ui.inspect(b.screen, static_cast<mkui::u32>(i)))
                    if (name == what) return value;
        return std::string("-");
    };
    check(of("side", "hidden") == "visible shown" && of("inside", "hidden") == "side: visible shown", "why a node isn't there");
    check(of("life", "field hp") == "7" && of("life", "field most") == "not there", "what it reads");
    check(of("life", "place").find("by the layout of row") != std::string::npos && of("row", "size").rfind("hug ", 0) == 0, "who places it");
    check(b.ui.inspect(b.screen, 999).empty(), "no such box");
    const mkui::FrameStats& s = b.ui.stats();
    check(s.screens == 1 && s.nodes == 5 && s.visibleNodes == 3 && s.rebuilds == 0 && s.textsShaped == 0, "a steady frame makes nothing");
    b.vm.set("hp", 8);
    b.frame();
    check(s.textsShaped == 1, "a changed text is laid out once");
}


void testPathEdit() {
    mkui::VectorPath path;
    check(mkui::parsePathData("M0 0H10V10H0Z", path) && mkui::writePathData(path) == "M0 0H10V10H0Z", "a path is written as it was read");
    mkui::VectorPath curve;
    check(mkui::parsePathData("M0 0C0 10 10 10 10 0", curve) && mkui::writePathData(curve) == "M0 0C0 10 10 10 10 0", "curves too");
    mkui::f32 b[4];
    mkui::tightBounds(curve, b);
    check(near(b[3], 7.5f) && near(b[2], 10.0f) && near(b[1], 0.0f), "bounds of the curve, not of its handles");
    mkui::PathPlace place;
    check(mkui::nearestPlace(curve, 5.0f, 9.0f, place) && near(place.t, 0.5f) && near(place.distance, 1.5f), "the nearest place on it");
    check(mkui::splitPiece(curve.subs[0], 0, 0.5f) == 1 && mkui::anchorCount(curve.subs[0]) == 3, "a point in between");
    mkui::f32 p[2], h[2];
    mkui::anchorAt(curve.subs[0], 1, p);
    check(near(p[0], 5.0f) && near(p[1], 7.5f) && mkui::isSmooth(curve.subs[0], 1), "lies on the curve, which stays round");
    mkui::moveHandle(curve.subs[0], 1, mkui::PathHandle::Out, 5.0f, 12.5f, true);
    check(mkui::handleAt(curve.subs[0], 1, mkui::PathHandle::In, h) && near(h[0], 5.0f) && near(h[1], 5.0f), "the other handle turns along and keeps its length");
    mkui::makeCorner(curve.subs[0], 1);
    check(!mkui::isSmooth(curve.subs[0], 1) || mkui::writePathData(curve) == "M0 0L5 7.5L10 0", "a corner has straight sides");
    mkui::removeAnchor(curve, 0, 1);
    check(curve.subs.size() == 1 && mkui::anchorCount(curve.subs[0]) == 2, "a point goes");
    mkui::removeAnchor(curve, 0, 0);
    check(curve.subs.empty(), "one point alone is no path");
    mkui::VectorPath round;
    mkui::parsePathData("M0 0L10 0L10 10L0 0Z", round); // ends where it began
    check(mkui::anchorCount(round.subs[0]) == 3, "the last point of a closed part is its first one");
    mkui::moveAnchor(round.subs[0], 0, -5.0f, 0.0f);
    check(near(round.subs[0].points[0], -5.0f) && near(round.subs[0].points[round.subs[0].points.size() - 2], -5.0f), "and moves with it");
}

void testImport() {
    mkui::ImportedNode one;
    std::vector<std::string> notes;
    check(mkui::importSvg("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200\" height=\"100\" viewBox=\"0 0 100 50\"><rect x=\"10\" y=\"5\" width=\"20\" height=\"10\" fill=\"#ff0000\"/><path d=\"M50 10L60 30L40 30Z\" fill=\"none\" stroke=\"#00ff00\" stroke-width=\"2\"/></svg>", "my icon", one, &notes), "an svg file comes in");
    check(one.node.name == "myIcon" && one.node.children.size() == 2 && near(one.width, 200.0f), "as a frame with its shapes");
    std::string value;
    check(mkui::getProperty(one.node.children[0], "pos", value) && value == "20 10" && mkui::getProperty(one.node.children[0], "size", value) && value == "40 20", "scaled from its view box");
    check(!mkui::getProperty(one.node.children[0], "shape", value) && mkui::getProperty(one.node.children[0], "fill", value) && value == "#FF0000", "a rectangle is a plain box");
    check(mkui::getProperty(one.node.children[1], "shape", value) && value.rfind("path 40 40 M20 0", 0) == 0 && mkui::getProperty(one.node.children[1], "stroke", value) && value == "4 #00FF00", "anything else a path");
    check(!mkui::importSvg("hello", "x", one), "other files don't");

    const char* figma = "{\"document\":{\"type\":\"DOCUMENT\",\"children\":[{\"type\":\"CANVAS\",\"children\":[{\"type\":\"FRAME\",\"name\":\"Main Menu\",\"clipsContent\":true,"
                        "\"absoluteBoundingBox\":{\"x\":100,\"y\":100,\"width\":400,\"height\":300},\"fills\":[{\"type\":\"SOLID\",\"color\":{\"r\":0,\"g\":0,\"b\":0,\"a\":1}}],\"children\":["
                        "{\"type\":\"FRAME\",\"name\":\"Row\",\"absoluteBoundingBox\":{\"x\":120,\"y\":130,\"width\":200,\"height\":40},\"layoutMode\":\"HORIZONTAL\",\"itemSpacing\":8,\"paddingLeft\":4,\"paddingRight\":4,"
                        "\"primaryAxisAlignItems\":\"SPACE_BETWEEN\",\"counterAxisAlignItems\":\"CENTER\",\"layoutSizingHorizontal\":\"FIXED\",\"layoutSizingVertical\":\"HUG\",\"constraints\":{\"horizontal\":\"RIGHT\",\"vertical\":\"TOP\"},\"children\":["
                        "{\"type\":\"TEXT\",\"name\":\"Label\",\"characters\":\"one\\ntwo\",\"absoluteBoundingBox\":{\"x\":124,\"y\":130,\"width\":50,\"height\":40},\"style\":{\"fontPostScriptName\":\"Inter-Bold\",\"fontSize\":20,\"lineHeightPx\":24,\"textAutoResize\":\"WIDTH_AND_HEIGHT\"},"
                        "\"fills\":[{\"type\":\"SOLID\",\"opacity\":0.5,\"color\":{\"r\":1,\"g\":1,\"b\":1,\"a\":1}}]},"
                        "{\"type\":\"RECTANGLE\",\"name\":\"gone\",\"visible\":false}]}]}]}]}}";
    std::vector<mkui::ImportedNode> frames;
    notes.clear();
    check(mkui::importFigma(figma, frames, &notes) && frames.size() == 1 && frames[0].node.children.size() == 1, "a Figma file gives its frames");
    const std::string text = mkui::screenText(frames[0], "menu");
    for (const char* line : {"board menu 400 300\n", "fill #000000\n", "clip\n", "frame Row\n", "pos 20 30\n", "size 200 hug\n", "constraints right top\n", "layout row\n", "gap 8\n", "padding 0 4 0 4\n", "justify space-between\n", "align center\n",
                             "text Label\n", "size hug hug\n", "content one\\ntwo\n", "font Inter-Bold\n", "fontSize 20\n", "lineHeight 1.2\n", "color #FFFFFF80\n"})
        check(text.find(line) != std::string::npos, line);
    MemoryHost host;
    mkui::Document doc;
    mkui::parseDocument(text, "ui/menu.ui", doc, host, nullptr);
    check(doc.errors.empty() && doc.nodes.size() == 3, "and a screen that can be read");
    for (const mkui::Node& n : doc.nodes)
        if (n.name == "Label") check(n.textContent == "one\ntwo", "\\n in a content line breaks it");
    check(!mkui::importFigma("[1, 2]", frames) && !mkui::importFigma("{", frames), "other JSON doesn't");
}

void testFlow() {
    const std::string text = "# the way through the menus\nstart ui/menu.ui\ngo ui/menu.ui play ui/hud.ui\ngo ui/hud.ui pause ui/pause.ui\ngo ui/pause.ui close back\nat ui/hud.ui 300 -20\n";
    mkui::Flow flow = mkui::parseFlow(text);
    check(flow.start == "ui/menu.ui" && flow.links.size() == 3 && flow.places.size() == 1, "a flow file is read");
    check(mkui::writeFlow(flow) == text, "and written as it was");
    check(mkui::findLink(flow, "ui/pause.ui", "close") && mkui::findLink(flow, "ui/pause.ui", "close")->to == mkui::kFlowBack && !mkui::findLink(flow, "ui/menu.ui", "quit"), "an action's screen");
    const std::vector<std::string> screens = {"ui/hud.ui", "ui/lost.ui", "ui/menu.ui", "ui/pause.ui"};
    const std::vector<std::string> lost = mkui::unreachedScreens(flow, screens);
    check(lost.size() == 1 && lost[0] == "ui/lost.ui", "what nothing leads to");
    const std::vector<mkui::Flow::Place> places = mkui::flowPlaces(flow, screens, 100.0f, 50.0f);
    const auto of = [&](const char* s) {
        for (const mkui::Flow::Place& p : places)
            if (p.screen == s) return p;
        return mkui::Flow::Place{"", -1.0f, -1.0f};
    };
    check(places.size() == 4 && near(of("ui/menu.ui").x, 0.0f) && near(of("ui/pause.ui").x, 200.0f) && near(of("ui/hud.ui").x, 300.0f) && near(of("ui/hud.ui").y, -20.0f), "a column a step, its own place first");
    check(of("ui/lost.ui").y >= 50.0f, "the others below");
    mkui::setLink(flow, "ui/hud.ui", "pause", "ui/lost.ui"), mkui::setLink(flow, "ui/pause.ui", "close", "");
    check(flow.links.size() == 2 && flow.links[1].to == "ui/lost.ui", "changed and removed");
    MemoryHost host;
    mkui::Document doc;
    mkui::parseDocument("@format ui 1\nboard t 100 100\n  back close\n  frame a\n    size 10 10\n    button play\n    gesture long more\n  end\nend\n", "ui/t.ui", doc, host, nullptr);
    const std::vector<std::string> actions = mkui::documentActions(doc);
    check(actions == std::vector<std::string>{"close", "more", "play"}, "the actions a screen can fire");
}

// What a renderer without per-pixel shadows shows, against the shader's math (Raster.h)
static void testShadowTriangles() {
    struct Case {
        mkui::f32 w, h, radius, blur;
        const char* name;
    };
    for (const Case& c : {Case{200, 100, 12, 16, "a shadow's triangles follow the shader's falloff"}, Case{200, 100, 0, 30, "around a sharp corner too"},
                          Case{40, 30, 8, 40, "and where the box is smaller than its blur"}}) {
        mkui::Quad q;
        q.rect[0] = 100, q.rect[1] = 100, q.rect[2] = c.w, q.rect[3] = c.h;
        for (mkui::f32& r : q.radii) r = c.radius;
        q.softness = c.blur;
        q.flags = mkui::kQuadShadow;
        q.color0 = mkui::rgba(0, 0, 0, 255);
        mkui::Canvas exact;
        exact.clear(400, 300);
        mkui::drawQuad(q, {}, exact);
        mkui::DrawList list;
        mkui::tessellate(&q, 1, list);
        float worst = 0.0f;
        for (mkui::u32 y = 40; y < 260; y += 3)
            for (mkui::u32 x = 40; x < 360; x += 3) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                float alpha = 0.0f;
                for (size_t t = 0; t + 2 < list.indices.size(); t += 3) {
                    const mkui::DrawVertex &a = list.vertices[list.indices[t]], &b = list.vertices[list.indices[t + 1]], &d = list.vertices[list.indices[t + 2]];
                    const float area = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
                    if (std::fabs(area) < 1e-6f) continue;
                    const float u = ((px - a.x) * (d.y - a.y) - (py - a.y) * (d.x - a.x)) / area, v = ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x)) / area;
                    if (u < -1e-4f || v < -1e-4f || u + v > 1.0001f) continue; // a point on an edge shared by two triangles is in one of them however it is rounded
                    alpha = static_cast<float>(a.color >> 24) * (1.0f - u - v) + static_cast<float>(b.color >> 24) * u + static_cast<float>(d.color >> 24) * v;
                    break;
                }
                worst = std::max(worst, std::fabs(alpha - static_cast<float>(exact.at(x, y)[3])));
            }
        if (worst > 13.0f) std::printf("  off by %.1f of 255\n", static_cast<double>(worst));
        check(worst <= 13.0f, c.name); // 5 %
    }
    mkui::Quad image;
    image.rect[2] = image.rect[3] = 10, image.flags = mkui::kQuadImage, image.color0 = 0xFFFFFFFFu;
    image.color1 = mkui::rgba(0, 0, 0, 102); // brightness -0.4
    mkui::DrawList list;
    mkui::tessellate(&image, 1, list);
    check(!list.vertices.empty() && (list.vertices[0].color & 0xFF) == 153 && list.vertices[0].color >> 24 == 255, "a darkened image: its vertices are darker");
    image.color1 = mkui::rgba(255, 255, 255, 102);
    mkui::tessellate(&image, 1, list);
    check((list.vertices[0].color & 0xFF) == 255, "a brightened one keeps its color");
}

// Made-up next versions: 1 -> 2 renames "fill" to "paint", 2 -> 3 renames that to "paint2"
static void testFormatSteps() {
    using mkui::FormatRead;
    static constexpr mkui::FormatStep kSteps[] = {
        {1, [](std::string& text) {
             for (size_t at = 0; (at = text.find("  fill ", at)) != std::string::npos;) text.replace(at + 2, 4, "paint");
         }},
        {2, [](std::string& text) {
             for (size_t at = 0; (at = text.find("  paint ", at)) != std::string::npos;) text.replace(at + 2, 5, "paint2");
         }},
    };
    const auto upgrade = [](std::string text, mkui::u32 to, FormatRead& read, size_t count = 2) {
        read = mkui::upgradeUi(text, kSteps, count, to);
        return text;
    };
    FormatRead read{};
    check(upgrade("# note\n@format ui 1\nboard a 10 10\n  fill #000000\nend\n", 2, read) == "# note\n@format ui 2\nboard a 10 10\n  paint #000000\nend\n" && read == FormatRead::Upgraded,
          "an older .ui file is written as the next version");
    check(upgrade("@format ui 1\n  fill a\n", 3, read) == "@format ui 3\n  paint2 a\n" && read == FormatRead::Upgraded, "over several versions, one after the other");
    check(upgrade("@format ui 2\n  fill a\n  paint b\n", 3, read) == "@format ui 3\n  fill a\n  paint2 b\n", "only the steps from its own version on");
    check(upgrade("# a\n# b\n\nboard a 1 1\n  fill x\n", 2, read) == "# a\n# b\n@format ui 2\n\nboard a 1 1\n  paint x\n", "a file without the line is version 1 and gets one below its comments");
    check(upgrade("# a\r\nboard a 1 1\r\n  fill x\r\n", 2, read) == "# a\r\n@format ui 2\r\nboard a 1 1\r\n  paint x\r\n", "line ends stay");
    const std::string newer = "@format ui 9\n  fill a\n", other = "@format fx 1\n  fill a\n", current = "@format ui 2\n  fill a\n", old = "@format ui 1\n  fill a\n";
    check(upgrade(newer, 2, read) == newer && read == FormatRead::Newer, "a newer file is left alone");
    check(upgrade(other, 2, read) == other && read == FormatRead::NotUi, "a file of another kind too");
    check(upgrade(current, 2, read) == current && read == FormatRead::Current, "a current one has nothing to do");
    check(upgrade(old, 3, read, 1) == old && read == FormatRead::NoWay, "without a step the text isn't touched");
    // Raising kUiFormat without a step would leave every project's screens unreadable
    for (mkui::u32 v = 1; v < mkui::kUiFormat; ++v) {
        std::string text = "@format ui " + std::to_string(v) + "\nboard a 1 1\nend\n";
        check(mkui::upgradeUi(text) == FormatRead::Upgraded && mkui::uiFormatOf(text) == mkui::kUiFormat, "every older version has its step");
    }
    std::string now = mkui::uiFormatLine() + "\nboard a 1 1\nend\n";
    check(mkui::upgradeUi(now) == FormatRead::Current && mkui::uiFormatOf(now) == mkui::kUiFormat, "the line that is written is the version that is read");
}

// One screen alone: the others and the tags in the world aren't drawn, and come back
void testSolo() {
    Bench b;
    b.host.files["ui/hud.ui"] = "@format ui 1\nboard t 100 100\n  frame a\n    size 50 50\n    fill #111111\n  end\nend\n";
    b.host.files["ui/tag.ui"] = "@format ui 1\nboard t 100 100\n  frame a\n    size 30 30\n    fill #FF0000\n  end\nend\n";
    b.open("@format ui 1\nboard t 100 100\n  frame a\n    size 20 20\n    fill #EEEEEE\n  end\nend\n");
    b.ui.open("ui/hud.ui", 5);
    const mkui::ScreenId panel = b.screen, tag = b.ui.openWorld("ui/tag.ui");
    const auto draw = [&] {
        b.ui.update(b.in, b.view, 0.016);
        lookAhead(b.ui);
        b.ui.drawAt(tag, 0.0f, 0.0f, 10.0f, {});
        return b.ui.render().size();
    };
    const size_t all = draw();
    b.ui.setSolo(panel);
    check(all == 3 && draw() == 1 && draw() == 1, "one screen is drawn alone");
    b.ui.setSolo(mkui::kNoScreen);
    check(draw() == all, "all screens are back");
    b.ui.setSolo(panel);
    b.ui.close(panel);
    check(draw() == all - 1, "a closed screen hides nobody");
}

namespace {

// "sound" lines: which event is asked for, when and once
void testSounds() {
    using mkui::SoundOn;
    const std::string theme = "@format ui 1\nsound press ui/click\nsound focus ui/tick\nsound refuse ui/no\nsound open ui/open\nstyle quiet\n  sound press none\nend\n";
    const std::string text = "@format ui 1\nboard t 1000 500\n  navigation\n  sound close ui/shut\n  frame a\n    pos 0 0\n    size 100 100\n    button a\n  end\n  frame b\n    pos 0 100\n    size 100 100\n    button b\n    sound press ui/start\n  end\n"
                             "  frame c\n    pos 0 200\n    size 100 100\n    button c\n    style quiet\n  end\n  frame d\n    pos 0 300\n    size 100 100\n    button d\n    disabled locked\n  end\n"
                             "  frame e\n    pos 200 0\n    size 100 20\n    slider vol 0 1 0.1\n    sound change ui/step\n  end\nend\n";
    Bench b;
    b.vm.set("vol", 0.5f), b.vm.set("locked", true);
    const auto heard = [&] {
        std::string out;
        for (const mkui::SoundCue& c : b.ui.sounds()) out += (out.empty() ? "" : " ") + c.event;
        return out;
    };
    const auto click = [&](float x, float y) {
        b.mouse(x, y, true, true);
        std::string out = heard();
        b.mouse(x, y, false);
        return out + heard();
    };
    b.open(text, theme);
    check(b.errors().empty() && heard() == "ui/open", "opening a screen that takes the focus plays the theme's sound");
    b.mouse(50, 50, false);
    check(heard() == "ui/tick" && b.ui.sounds()[0].node == "a" && b.ui.sounds()[0].on == SoundOn::Focus, "the pointer comes to a button");
    b.mouse(52, 50, false);
    check(heard().empty(), "and stays there");
    check(click(50, 50) == "ui/click", "a press");
    b.mouse(50, 150, false);
    check(click(50, 150) == "ui/start", "a node's own sound comes before the theme's");
    b.mouse(50, 250, false);
    check(click(50, 250).empty(), "none keeps it quiet, from a style too");
    b.mouse(50, 350, false);
    check(heard().empty() && click(50, 350) == "ui/no", "a disabled button refuses");
    b.mouse(210, 10, false);
    b.mouse(210, 10, true, true);
    b.frame(0.1);
    b.mouse(280, 10, true);
    check(heard() == "ui/step", "a slider being dragged");
    b.mouse(281, 10, true);
    b.mouse(282, 10, true);
    check(heard().empty(), "but not every frame of it");
    b.mouse(282, 10, false);
    b.in.mouse = false, b.in.navigation = true, b.in.down = true;
    b.frame();
    check(heard() == "ui/tick", "the gamepad moves the focus");
    b.ui.close(b.screen);
    b.frame();
    check(heard() == "ui/shut", "a screen closes");
    Bench plain;
    plain.open(text.substr(0, text.find("  sound close")) + "  frame a\n    size 100 100\n    button a\n  end\nend\n");
    plain.mouse(50, 50, true, true);
    check(plain.ui.sounds().empty(), "without lines nothing plays");
    Bench hud;
    hud.open("@format ui 1\nboard t 1000 500\n  frame a\n    size 100 100\n  end\nend\n", theme);
    check(hud.ui.sounds().empty(), "the theme's open is for menus, not for what the game shows all the time");
    MemoryHost host;
    mkui::Document doc;
    std::vector<std::string> errors;
    check(!mkui::parseDocument("board t 10 10\n  sound pres ui/a\nend\n", "ui/x.ui", doc, host) && !doc.errors.empty(), "an unknown moment is a mistake");
}

void testLanguageTheme() {
    MemoryHost host;
    host.files["ui/theme.ui"] = "@format ui 1\nfonts ja NotoJP.ttf Pretendard\nfonts pt-BR B\nfonts pt A\ncolor ink #111111\nnumber big 20\nvariant ar number big 24\nvariant dark color ink #EEEEEE\n";
    host.files["ui/t.ui"] = "@format ui 1\nboard t 1000 500\n  frame a\n    size $big 10\n    fill $ink\n  end\nend\n";
    mkui::Theme theme;
    std::vector<std::string> errors;
    check(mkui::loadTheme(theme, host, &errors) && errors.empty() && theme.fonts.size() == 3, "fonts lines are read");
    const auto first = [&](const char* language) {
        const std::vector<std::string>* files = theme.fontsOf(language);
        return files && !files->empty() ? files->front() : std::string();
    };
    check(first("ja") == "NotoJP" && first("ja-JP") == "NotoJP" && first("pt-BR") == "B" && first("pt-PT") == "A" && first("ko").empty(), "the whole tag first, then its language");
    mkui::System ui(host, mkui::valueBinder());
    const mkui::ScreenId s = ui.open("ui/t.ui");
    const auto width = [&] {
        ui.update({}, {0, 0, 1000, 500}, 1.0);
        ui.render();
        return ui.boxes(s)[1].w;
    };
    check(near(width(), 20), "the theme as it is");
    ui.setLocale(mkui::localeOf("ar"));
    check(near(width(), 24), "a variant with the language's name counts in that language");
    ui.setLocale(mkui::localeOf("en"));
    check(near(width(), 20), "and not in another");
    std::string out;
    mkui::pseudoText("Hi {name} <1>all</1>", out);
    check(out.find("{name}") != std::string::npos && out.find("<1>") != std::string::npos && out.find("Hi") == std::string::npos && out.size() > 24, "stand-in text keeps fields and tags");
}

void testDrawCalls() {
    std::vector<mkui::Quad> quads(5);
    for (mkui::Quad& q : quads) q.rect[2] = q.rect[3] = 10, q.color0 = 0xFFFFFFFFu;
    check(mkui::drawCalls({}, 100, 100) == 0 && mkui::drawCalls(quads, 100, 100) == 1, "quads of one kind are one draw call");
    quads[2].flags |= mkui::kQuadAdd;
    check(mkui::drawCalls(quads, 100, 100) == 3, "another blend in between makes three");
    Bench b;
    b.open("@format ui 1\nboard t 1000 500\n  frame a\n    size 100 100\n    fill #FFFFFF\n  end\nend\n");
    b.frame();
    check(b.ui.stats().drawCalls == 1 && b.ui.stats().layoutMs >= 0.0f && b.ui.stats().layoutMs <= b.ui.stats().renderMs + 0.01f, "and the system counts them");
}

void testFind() {
    const std::string text = "board menu 100 100\n  text ink\n    content Ink and inkwell\n    fill $ink\n    on hover fill $ink2\n  end\nend\n";
    mkui::FindOptions o;
    o.text = "ink";
    check(mkui::findText(text, o).size() == 5, "found whatever the case");
    o.matchCase = true;
    check(mkui::findText(text, o).size() == 4, "or as written");
    o.wholeWord = true;
    const std::vector<mkui::FindHit> hits = mkui::findText(text, o);
    check(hits.size() == 2 && hits[0].line == 2 && hits[1].line == 4 && hits[1].shown == "fill $ink" && hits[1].shownAt == 6, "whole words, with their line");
    o.property = "fill", o.wholeWord = false;
    check(mkui::findText(text, o).size() == 2, "only in fill lines, those of states too");
    mkui::u32 done = 0;
    check(mkui::replaceText(text, o, "tint", {false, true}, &done).find("on hover fill $tint2") != std::string::npos && done == 1, "only the picked one is replaced");
    o = {};
    o.text = "in", o.matchCase = true;
    check(mkui::replaceText("in in\n", o, "inin") == "inin inin\n", "what was put in isn't searched again");
}

void testLook() {
    const std::string text = "@format ui 1\nstyle card\n  fill #111111\n  radius 4\nend\nstyle row\n  layout row\nend\nboard t 100 100\n  frame a\n    pos 5 5\n    size 20 20\n    style card\n    stroke 1 #FFFFFF\n    on hover fill #222222\n    button go\n  end\n"
                             "  frame b\n    pos 50 5\n    style row\n    fill #ABCDEF\n    shadow 0 1 2 0 #000000\n    frame in\n    end\n  end\n  text c\n    opacity 0.5\n    color #333333\n    content Hi\n  end\nend\n";
    MemoryHost host;
    mkui::Document doc;
    mkui::parseDocument(text, "ui/a.ui", doc, host);
    mkui::Source s;
    mkui::parseSource(text, s);
    mkui::CopiedNodes copied;
    check(mkui::parseCopied(mkui::writeCopied(s, {{0}}), copied) && mkui::pasteLook(s, {{1}, {2}}, copied.nodes[0], copied.blocks, doc, nullptr) == 2, "a copied node gives its look");
    const std::string out = mkui::writeSource(s);
    const std::string b = out.substr(out.find("  frame b"), out.find("  text c") - out.find("  frame b"));
    check(b.find("style row card\n") != std::string::npos && b.find("stroke 1 #FFFFFF") != std::string::npos && b.find("on hover fill #222222") != std::string::npos, "fills, borders, states and styles");
    check(b.find("#ABCDEF") == std::string::npos && b.find("shadow") == std::string::npos && b.find("pos 50 5") != std::string::npos && b.find("button") == std::string::npos && b.find("size") == std::string::npos,
          "in place of its own; its place and what it does stay");
    const std::string c = out.substr(out.find("  text c"));
    check(c.find("#333333") != std::string::npos && c.find("Hi") != std::string::npos && c.find("fill") == std::string::npos && c.find("opacity") == std::string::npos, "a text only takes what both have");
    mkui::Source other;
    mkui::parseSource("@format ui 1\nboard o 10 10\n  frame x\n  end\nend\n", other);
    mkui::Document otherDoc;
    mkui::parseDocument(mkui::writeSource(other), "ui/o.ui", otherDoc, host);
    mkui::pasteLook(other, {{0}}, copied.nodes[0], copied.blocks, otherDoc, nullptr);
    check(mkui::writeSource(other).find("style card\n  fill #111111") != std::string::npos, "its style comes along to another file");
}

void testMerge() {
    const std::string base = "@format ui 1\nstyle card\n  fill #111111\nend\n\nboard t 100 100\n  # the menu\n  frame a\n    pos 0 0\n    size 10 10\n    fill #000000\n  end\n\n  frame b\n    pos 0 20\n    text label\n      content Hi\n      fontSize 20\n    end\n  end\n  frame c\n    size 5 5\n    radius 3\n    fill #0A0A0A\n  end\nend\n";
    const auto with = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    const auto merged = [&](const std::string& ours, const std::string& theirs) { return mkui::mergeUi(base, ours, theirs); };
    check(merged(base, with(base, "Hi", "Yo")).text == with(base, "Hi", "Yo") && merged(with(base, "Hi", "Yo"), base).text == with(base, "Hi", "Yo"), "only one side changed something");
    // Lines next to each other: a text merge would stop here
    mkui::UiMerge m = merged(with(base, "pos 0 0", "pos 1 1"), with(base, "size 10 10", "size 20 20"));
    check(m.conflicts.empty() && m.text == with(with(base, "pos 0 0", "pos 1 1"), "size 10 10", "size 20 20"), "two properties of one node");
    m = merged(with(base, "#000000", "#FF0000"), with(base, "#000000", "#00FF00"));
    check(m.conflicts.size() == 1 && m.conflicts[0].node == "frame a" && m.conflicts[0].theirs == "fill #00FF00" && m.text.find("fill #FF0000") != std::string::npos, "the same property both ways is a conflict, ours stays");
    m = mkui::mergeUi(base, with(base, "#000000", "#FF0000"), with(base, "#000000", "#00FF00"), true);
    check(m.text.find("    # merge: theirs has \"fill #00FF00\"\n    fill #FF0000\n") != std::string::npos, "and is noted in the file when asked for");
    // Moved here, changed there
    const std::string bBlock = "  frame b\n    pos 0 20\n    text label\n      content Hi\n      fontSize 20\n    end\n  end\n";
    std::string moved = with(base, bBlock, "");
    moved = with(moved, "    fill #000000\n  end\n", "    fill #000000\n    frame b\n      pos 0 20\n      text label\n        content Hi\n        fontSize 20\n      end\n    end\n  end\n");
    m = merged(moved, with(base, "Hi", "Yo"));
    check(m.conflicts.empty() && m.text == with(moved, "Hi", "Yo"), "a node moved here and changed there");
    m = merged(with(base, "Hi", "Yo"), moved);
    check(m.conflicts.empty() && m.text == with(moved, "Hi", "Yo"), "and the other way around");
    // Removed and changed
    m = merged(with(base, bBlock, ""), with(base, "Hi", "Yo"));
    check(m.conflicts.size() == 1 && m.text.find("frame b") != std::string::npos && m.text.find("content Yo") != std::string::npos, "removed here, changed inside there: it stays, with what is around it");
    m = merged(with(base, bBlock, ""), with(base, "pos 0 0", "pos 3 3"));
    check(m.conflicts.empty() && m.text.find("frame b") == std::string::npos && m.text.find("pos 3 3") != std::string::npos, "removed here, untouched there: gone");
    // Added on both sides at one place, and renamed
    m = merged(with(base, "  frame b\n", "  frame x\n  end\n  frame b\n"), with(base, "  frame b\n", "  frame y\n  end\n  frame b\n"));
    check(m.conflicts.empty() && m.text.find("frame x") != std::string::npos && m.text.find("frame y") != std::string::npos && m.text.find("frame y") < m.text.find("frame b"), "both added a node at one place");
    m = merged(with(base, "frame c", "frame corner"), with(base, "radius 3", "radius 9"));
    check(m.conflicts.empty() && m.text == with(with(base, "frame c", "frame corner"), "radius 3", "radius 9"), "renamed here, changed there");
    // Each into the other
    const std::string flat = "board t 1 1\n  frame a\n  end\n  frame b\n  end\nend\n";
    m = mkui::mergeUi(flat, "board t 1 1\n  frame a\n    frame b\n    end\n  end\nend\n", "board t 1 1\n  frame b\n    frame a\n    end\n  end\nend\n");
    mkui::Source s;
    check(!m.conflicts.empty() && mkui::parseSource(m.text, s) && m.text.find("frame a") != std::string::npos && m.text.find("frame b") != std::string::npos, "two nodes that each went into the other: both are kept");
    const std::string theme = "@format ui 1\ncolor ink #111111\ncolor paper #EEEEEE\nstyle big\n  fontSize 40\nend\n";
    m = mkui::mergeUi(theme, with(theme, "#111111", "#222222"), with(with(theme, "#EEEEEE", "#FFFFFF"), "40", "50"));
    check(m.conflicts.empty() && m.text == with(with(with(theme, "#EEEEEE", "#FFFFFF"), "40", "50"), "#111111", "#222222"), "the theme too");
    check(!mkui::mergeUi(base, "board t 1 1\n", base + "x").readable, "a broken file isn't merged");

    std::string all;
    for (const mkui::UiChange& c : mkui::diffUi(base, with(with(with(moved, "Hi", "Yo"), "frame c", "frame corner"), "  frame a\n", "  frame new\n  end\n  frame a\n"))) all += mkui::describe(c) + "\n";
    check(all == "+ frame new in board t\n> frame b: from board t to frame a\n~ text label: content Hi -> content Yo\n> frame c is now frame corner\n", "a diff in words");
    if (all.find("+ frame new in board t\n") != 0) std::printf("%s", all.c_str());
    check(mkui::diffUi(base, base).empty(), "nothing differs");
}

void testUiTests() {
    const std::string text = "@format ui 1\nlocal page 0\nboard t 1000 500\n  navigation\n  frame go\n    pos 0 0\n    size 100 40\n    button go\n    setLocal page 1\n    sound press ui/click\n  end\n  frame off\n    pos 0 50\n    size 100 40\n    button off\n    disabled locked\n  end\n"
                             "  frame vol\n    pos 200 0\n    size 200 20\n    slider vol 0 1 0.1\n  end\n  text name\n    pos 200 100\n    size 200 40\n    textInput who\n  end\n  text say\n    pos 0 200\n    size 300 40\n    content Hello {who}\n  end\n  frame two\n    pos 0 300\n    size 10 10\n    visible {page} == 1\n  end\nend\n";
    const auto run = [&](const std::string& steps, bool parses = true) {
        Bench b;
        b.vm.set("vol", 0.5f), b.vm.set("who", "Ann"), b.vm.set("locked", true);
        b.host.files["ui/t.ui"] = text;
        b.screen = b.ui.open("ui/t.ui");
        b.ui.bind(b.screen, b.vm.model());
        mkui::UiTest test;
        std::vector<std::string> errors;
        std::string out;
        if (mkui::parseUiTest("@format ui-test 1\nscreen ui/t.ui\nsize 500 250\n" + steps, test, &errors) != parses) out = "parse ";
        for (const std::string& e : errors) out += e + "\n";
        mkui::UiTestValues values;
        values.set = [&](const std::string& f, const std::string& v) { return b.vm.has(f) && (f == "vol" ? b.vm.set(f, std::stof(v)) : b.vm.set(f, v), true); };
        values.get = [&](const std::string& f, std::string& v) {
            if (!b.vm.has(f)) return false;
            v = f == "vol" ? std::to_string(b.vm.getFloat(f)) : b.vm.getString(f);
            return true;
        };
        if (errors.empty())
            for (const mkui::UiTestFailure& f : mkui::runUiTest(test, b.ui, b.screen, values)) out += std::to_string(f.line) + ": " + f.text + "\n";
        mkui::UiTest again;
        if (errors.empty() && (!mkui::parseUiTest(mkui::writeUiTest(test), again) || mkui::writeUiTest(again) != mkui::writeUiTest(test))) out += "doesn't read back the same";
        return out;
    };
    const std::string good = run("expect hidden two\npress go\nexpect action go go\nexpect sound ui/click\nexpect visible two\nset who Bo Lee\nexpect text say Hello Bo Lee\ndrag vol 0.8\nexpect value vol 0.8\n"
                                 "press off\nexpect no action\npress name\ntype !\nexpect value who Bo Lee!\nkey enter\nkey down\nwait 0.5\n");
    check(good.empty(), "a written down test runs");
    if (!good.empty()) std::printf("%s\n", good.c_str());
    check(run("press go\nexpect action stop\nexpect text say Bye\npress nobody\npress go\nexpect action x\n") ==
              "5: expected the action stop, got go (go)\n6: say shows \"Hello Ann\" and not \"Bye\"\n7: there is no node nobody\n", "what isn't as expected goes on, what can't be done ends it");
    check(run("pres go\nexpect\nwait -1\n", false).find("line 4: ") == 0, "mistakes with their line");
    Bench b;
    b.vm.set("vol", 0.5f), b.vm.set("who", "Ann"), b.vm.set("locked", true);
    b.open(text);
    mkui::UiTestRecorder recorder;
    recorder.start("ui/t.ui", 1000, 500);
    const auto mouse = [&](float x, float y, bool down, bool pressed = false) {
        b.in.mouse = b.in.mouseMoved = true, b.in.mouseX = x, b.in.mouseY = y, b.in.mouseDown = down, b.in.mousePressed = pressed;
        const mkui::FrameInput in = b.in;
        b.frame();
        recorder.frame(in, b.ui, b.screen, 0.016);
    };
    mouse(50, 20, false), mouse(50, 20, true, true), mouse(50, 20, false);
    mouse(300, 10, true, true), mouse(360, 10, true), mouse(360, 10, false);
    mouse(900, 400, true, true), mouse(900, 400, false);
    std::string written = mkui::writeUiTest(recorder.test());
    check(written == "@format ui-test 1\nscreen ui/t.ui\nsize 1000 500\n\npress go\nexpect action go go\ndrag vol 0.8\nexpect action changed vol\nclick 900 400\n", "what someone does is written down");
    if (written.find("click 900") == std::string::npos) std::printf("%s", written.c_str());
}

void testGuidesAndThemeLines() {
    std::printf("[guides, theme lines]\n");
    mkui::Box box;
    box.x = 100, box.y = 50, box.w = 40, box.h = 20;
    mkui::Snap snap;
    snap.dx = 3.0f;
    snap.lines.push_back({true, 103, 0, 10});
    mkui::snapToGuides(snap, box, 0, {122.0f, 300.0f}, {}, 6.0f);
    check(snap.dx == 2.0f && snap.dy == 0.0f && snap.lines.size() == 1 && snap.lines[0].at == 122.0f, "a guide wins over another node's edge: the middle goes to it");
    snap = {};
    mkui::snapToGuides(snap, box, 2, {138.0f, 101.0f}, {74.0f}, 6.0f);
    check(snap.dx == -2.0f, "a pulled right edge ignores a guide at the left one");
    snap = {};
    mkui::snapToGuides(snap, box, 0, {110.0f}, {}, 6.0f);
    check(snap.dx == 0.0f && snap.lines.empty(), "out of reach: nothing");
    std::string text = "@format ui 1\nsound press ui/a\nstyle s\n  sound press ui/b\nend\nfonts ko A B\n", value;
    check(mkui::themeLine(text, "sound press", value) && value == "ui/a" && !mkui::themeLine(text, "sound focus", value), "a line of the theme, not one in a style");
    mkui::setThemeLine(text, "sound focus", "ui/f");
    mkui::setThemeLine(text, "sound press", "");
    mkui::setThemeLine(text, "fonts ko", "C");
    mkui::setThemeLine(text, "fonts ja", "J");
    check(text == "@format ui 1\nsound focus ui/f\nstyle s\n  sound press ui/b\nend\nfonts ko C\nfonts ja J\n", "lines of the theme set, taken away and added beside their like");
}

} // namespace

int main() {
    testSounds();
    testLanguageTheme();
    testDrawCalls();
    testFind();
    testLook();
    testMerge();
    testUiTests();
    testGuidesAndThemeLines();
    testShadowTriangles();
    testFormatSteps();
    testFlow();
    testPathEdit();
    testImport();
    testMachineSource();
    testInspect();
    testPanels();
    testTags();
    testShapes();
    testNamedSlots();
    testFolding();
    testRowHeights();
    testMap();
    testFocusGroups();
    testFingers();
    testAccessTree();
    testMirrored();
    testTextScale();
    testLocale();
    testListViews();
    testRowKeys();
    testBidi();
    testTextFeatures();
    testVectorShapes();
    testLargeShapes();
    testDrawing();
    testTransforms();
    testMovedClicks();
    testChoices();
    testPopups();
    testPadAndRadial();
    testTableAndTree();
    testScreenKeyboard();
    testToast();
    testTagViews();
    testEasings();
    testMotion();
    testScreenState();
    testTyping();
    testScrolling();
    testGestures();
    testPlayers();
    testPrompts();
    testSafeArea();
    testAtLines();
    testVirtualList();
    testRowMeasuring();
    testTooltip();
    testDragDrop();
    testMasks();
    testBlendInvert();
    testKeyframes();
    testPlaySteps();
    testAnimationSource();
    testRaster();
    testTextChecks();
    testComparePictures();
    testQuadBoxes();
    testEditNodes();
    testArrange();
    testThemeSource();
    testReloadTheme();
    testFocusMap();
    testConfirmFirst();
    testPenpotExpected();
    testLoadWarnings();
    testImageGradient();
    testDocument();
    testSourceRoundTrip();
    testSystem();
    testLiveAndParticles();
    testShaping();
    testTouchScroll();
    testTessellate();
    testValueModel();
    testAtlasRebuild();
    testImageStreaming();
    testImageFieldStreaming();
    testGlyphEviction();
    testAtlasPages();
    testLargeText();
    testLayerBlur();
    testNumbers();
    testInlineImage();
    testSqueeze();
    testSqueezeField();
    testSkew();
    testBindingConversions();
    testParams();
    testSliderHeld();
    testThumbs();
    testSlots();
    testAnimate();
    testWhen();
    testShowHide();
    testTransitions();
    testResources();
    testStyles();
    testPreviewState();
    testSolo();
    std::printf("mkui %s: %d checks, %d failed\n", MKUI_VERSION, checks, failures);
    return failures == 0 ? 0 : 1;
}
