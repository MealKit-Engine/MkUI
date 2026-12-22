// mkui tests without an engine: an in-memory host, no GPU (atlas uploads are dropped).
#include "mkui/Document.h"
#include "mkui/Draw.h"
#include "mkui/Host.h"
#include "mkui/Source.h"
#include "mkui/Ui.h"
#include "mkui/Values.h"

#include <algorithm>
#include <cmath>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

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

// The image atlas fills up in the middle of a frame: quads drawn before the restart must not keep the old atlas regions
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
    // a.png still fits below the stale b.png (shelf at row 1503: 1500 + a texel of border each side + the 1 px gap), c.png
    // doesn't: the atlas restarts after a.png's quad was emitted and c.png goes to the top (its texels from row 1). The
    // redraw reads a.png again, now below c.png (shelf at 1003, texels from 1004); without it a.png would point at row 1504.
    mkui::ScreenId pair = ui.open("ui/pair.ui");
    ui.update(input, viewport, 1.0 / 60.0);
    std::vector<mkui::Quad> quads = imageQuads(ui.render());
    check(host.atlasFull == 1, "image atlas restarted once");
    check(quads.size() == 2, "the redrawn frame has each picture once");
    check(quads.size() == 2 && quads[0].uv[1] == 1004.0f / mkui::kAtlasSize && quads[1].uv[1] == 1.0f / mkui::kAtlasSize,
          "pictures drawn before the restart use the fresh atlas");
    ui.update(input, viewport, 1.0 / 60.0);
    check(imageQuads(ui.render()).size() == 2 && host.atlasFull == 1, "next frame is steady");
    ui.close(pair);

    // Two pictures that can never share the atlas: restart, redraw once, and stop (no endless loop)
    host.atlasFull = 0;
    ui.open("ui/huge.ui");
    ui.update(input, viewport, 1.0 / 60.0);
    check(imageQuads(ui.render()).size() == 2 && host.atlasFull == 4, "a working set that can't fit is redrawn only once (two restarts a pass)");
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

int main() {
    testFocusMap();
    testPenpotExpected();
    testLoadWarnings();
    testImageGradient();
    testDocument();
    testSourceRoundTrip();
    testSystem();
    testTouchScroll();
    testTessellate();
    testValueModel();
    testAtlasRebuild();
    testInlineImage();
    testSqueeze();
    testSqueezeField();
    testSkew();
    testBindingConversions();
    testParams();
    testThumbs();
    testSlots();
    testAnimate();
    testWhen();
    testShowHide();
    testTransitions();
    testResources();
    testStyles();
    testPreviewState();
    std::printf("mkui %s: %d checks, %d failed\n", MKUI_VERSION, checks, failures);
    return failures == 0 ? 0 : 1;
}
