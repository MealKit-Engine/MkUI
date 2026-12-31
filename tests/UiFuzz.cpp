// Broken .ui files must not crash, hang or read out of bounds: changes valid screens at random and runs them through every reader and
// through a few frames with random input. The same seed gives the same files, so a failure can be run again.
//   mkui_fuzz [rounds] [first seed] [folder with .ui files to start from]
//   MKUI_FUZZ_TRACE=1            names each seed before it runs (to find the one that crashes) and prints its file with rounds 1
// Most useful built with -fsanitize=address,undefined.
#include "mkui/AnimationSource.h"
#include "mkui/Document.h"
#include "mkui/Find.h"
#include "mkui/Look.h"
#include "mkui/Merge.h"
#include "mkui/Source.h"
#include "mkui/ThemeSource.h"
#include "mkui/Ui.h"
#include "mkui/UiTest.h"
#include "mkui/Values.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {

using mkui::f32;
using mkui::i32;
using mkui::u32;
using mkui::u64;
using mkui::u8;

struct Random { // xorshift64*: the same numbers on every platform
    u64 state;
    explicit Random(u64 seed) : state(seed * 0x9E3779B97F4A7C15ull + 1) {
        for (int i = 0; i < 4; ++i) next();
    }
    u64 next() {
        state ^= state >> 12, state ^= state << 25, state ^= state >> 27;
        return state * 0x2545F4914F6CDD1Dull;
    }
    u32 below(size_t n) { return n ? static_cast<u32>((next() >> 32) % n) : 0u; }
    bool chance(u32 percent) { return below(100) < percent; }
};

class FuzzHost : public mkui::Host {
public:
    std::map<std::string, std::string> files;
    bool readFile(const std::string& path, std::string& out) override {
        const auto it = files.find(path);
        if (it == files.end()) return false;
        out = it->second;
        return true;
    }
    u64 fileTime(const std::string& path) override { return files.count(path) ? 1 : 0; }
    u32 atlasPages(mkui::AtlasKind) override { return 2; }
    bool drawsLayers() override { return true; }
    std::vector<std::string> listFiles(const std::string&, const char* extension) override {
        return std::string(extension) == ".ttf" && files.count("fonts/a.ttf") ? std::vector<std::string>{"a.ttf"} : std::vector<std::string>{};
    }
    void log(mkui::LogLevel, const std::string&) override {}
    const std::string& text(const std::string& key) override { return key; }
    bool actionInputs(const std::string&, std::string& inputs) override { return inputs = "key.E pad.A", true; }
    bool decodeImage(const std::string& bytes, u32& w, u32& h, std::vector<u8>& rgba) override {
        w = 8 + static_cast<u32>(bytes.size() % 60), h = 8;
        rgba.assign(static_cast<size_t>(w) * h * 4, 200);
        return true;
    }
    void uploadAtlas(mkui::AtlasKind, u32, u32, u32, u32, const u8*) override {}
};

const char* const kTheme = "sound focus a.tick\nsound change a.step\nfonts en a b\nvariant en color ink #202020\ncolor ink #101010\ncolor accent #FFAA00\npaint panel linear 0 0 0 1 $ink $accent\nshadow soft 0 2 8 0 #00000080\n"
                           "map rank 1 Gold\nmap rank * Other\nprompt pad.A ui/a.png\nstyle card\n  fill $panel\n  radius 8\n  on hover fill $accent\nend\n"
                           "animate pulse\n  key 0 opacity 0.5\n  key 1 opacity 1 easeOut\n  loop pingpong\nend\n";
const char* const kPart = "@format ui 1\nparam field hp\nparam label Text\nboard part 200 60\n  layout row\n  gap 4\n  text label\n    content @label {@field:f1}\n  end\n  slot\nend\n";
const char* const kScreens[] = {
    "@format ui 1\nanimate in\n  x -40 0\n  duration 0.3\n  loop once\nend\nstyle title\n  fontSize 30\n  color $accent\nend\nboard a 1920 1080\n  navigation\n  sound open a.open\n  sound press a.press\n  firstFocus go\n  back a.back\n  safeArea\n"
    "  frame bar\n    pos 10 10\n    size 600 80\n    layout row wrap\n    padding 4 8\n    gap 6\n    align center\n    justify space-between\n    style card\n    clip round\n    play in\n"
    "    text t\n      style title\n      size fill hug\n      content Hello <1>big</1> {name|none} {rank:map rank} <action:confirm> <img:ui/a.png>\n      span 1 color #FF0000\n      span 1 size 40\n      outline 2 #000000\n      wrap word\n      maxLines 2\n      overflow ellipsis\n    end\n"
    "    frame go\n      size 100 40\n      button a.go\n      fill #203040\n      on hover fill #405060\n      on show opacity 0\n      on hide opacity 0\n      transition fill 0.2 easeOut delay 0.05\n      when {hp} < 0.25 fill #C03030\n      tooltip tip Some text\n      focusDown on\n    end\n"
    "    image pic\n      size 64 64\n      src ui/a.png\n      slice 2 2 2 2\n      tint #FFFFFF80\n      flip x\n      mask ui/b.png\n    end\n  end\n"
    "  frame tip\n    size hug hug\n    padding 4\n    text tipText\n      size hug hug\n      content {tooltip}\n    end\n  end\n"
    "  use ui/part.ui\n    with field hp\n    pos 700 10\n    frame inside\n      size 10 10\n    end\n  end\nend\n",
    "@format ui 1\nboard b 1280 720\n  navigation\n  at portrait size 1080 1920\n"
    "  frame area\n    pos 0 100\n    size 400 300\n    clip\n    scroll\n    frame rows\n      size fill hug\n      layout column\n      gap 2\n      list rows\n      virtual\n"
    "      frame row\n        size fill 30\n        button row.pick\n        drag items\n        drop items row.drop\n        on dragged opacity 0.3\n        text label\n          size fill fill\n          content {name} {score:n0}\n          ellipsis\n        end\n      end\n    end\n  end\n"
    "  frame track\n    pos 420 100\n    size 8 300\n    frame grip\n      size 8 20\n      thumb area\n      fill #FFFFFF\n    end\n  end\n"
    "  frame grid\n    pos 500 100\n    size 600 400\n    layout grid\n    columns 100 1fr auto 25%\n    rows 40 auto 1fr\n    gap 4 8\n    alignContent stretch\n"
    "    frame on\n      cell 1 1 2 2\n      size fill 30\n      toggle on\n      on checked fill #00FF00\n    end\n    frame vol\n      size 100 20\n      slider hp 0 1 0.1 vol.set\n      frame knob\n        size 10 20\n        thumb\n      end\n    end\n"
    "    frame pick\n      size 120 30\n      select choice One Two Three\n      text value\n        content {option}\n      end\n    end\n    text entry\n      size 200 30\n      textInput name entry.done\n      placeholder Type\n      maxLength 12\n    end\n  end\n"
    "  frame ring\n    pos 1100 600\n    size 80 80\n    constraints right bottom\n    fill radial 0.5 0.5 0.5 0.5 #FFFFFF #000000\n    radius 40\n    stroke 2 #FF00FF\n    sweepField hp\n    sweepFrom 90 back\n    widthRatio hp range 0 1\n    opacityField hp\n    offsetField hp hp\n    scaleField hp\n    rotation 20\n    blend invert\n    play pulse\n  end\nend\n",
    "@format ui 1\nlocal tab 0\nlocal page 0\nlocal find\nmachine door\n  state shut\n  state open door.opened\n  go shut open on door.knock\n  go open shut after 0.05\n  go any shut when {hp} < 0.1\nend\nanimate fly\n  path 0 0 40 20 80 0 turn\n  duration 0.1\n  event 0.05 fly.half\n  onEnd fly.done\n  loop loop 2\nend\nboard c 1280 720\n  navigation\n"
    "  frame tabs\n    pos 0 0\n    size 300 40\n    layout row\n    frame t0\n      size fill 40\n      radio tab 0\n      label First\n      gesture double door.knock\n    end\n    frame t1\n      size fill 40\n      radio tab 1 turned\n      live\n    end\n  end\n"
    "  frame one\n    pos 0 50\n    size 300 300\n    visible {tab} == 0\n    clip\n    scroll\n    scrollSmooth\n    scrollBounce\n    scrollSnap items\n    refresh c.more\n    pageField page\n    frame rows\n      size fill hug\n      layout column\n      list rows\n      sort score descending name\n      filter {score} > 2000\n      search find name\n      group rank\n      rowKey name\n"
    "      frame head\n        rowFor header\n        size fill 20\n      end\n      frame none\n        rowFor empty\n        size fill 20\n      end\n      frame row\n        size fill 30\n        moveTransition 0.1\n        leave 0.05 10 0\n        opens menu right\n        gesture swipeLeft row.gone\n        text what\n          content {name} {score:short} {score:date} {score:plural one=#;other=# s}\n          countUp 0.1\n        end\n      end\n    end\n  end\n"
    "  frame menu\n    size 100 60\n    modal #00000080\n    layout radial 40 0 180\n    radialPick\n    frame yes\n      size 20 20\n      closes\n    end\n    frame no\n      size 20 20\n      closes all\n    end\n  end\n"
    "  frame art\n    pos 320 50\n    size 100 100\n    shape path 10 10 M0 0C0 10 10 10 10 0A3 3 0 0 1 4 4Z\n    fill conic 0.5 0.5 90 #FF0000 #00FF00 0.3 #0000FF\n    stroke 3 #FFFFFF\n    strokeAlign center\n    strokeJoin round\n    dash 4 2 10\n    innerShadow 0 2 4 0 #000000\n    glow 6 #FFAA00\n    turn 20\n    zoom 1.2 0.8\n    tilt 10 30\n    skew 5\n    play fly\n  end\n"
    "  frame star\n    pos 440 50\n    size 60 60\n    shape star 5 0.4 0.1\n    backdropBlur 4\n    blur 2\n    blend add\n    mirror picture\n  end\n"
    "  frame pad\n    pos 520 50\n    size 80 80\n    pad hp vol\n    padRange 0 1 0 1\n    frame knob\n      size 10 10\n      thumb\n    end\n  end\n  frame more\n    pos 620 50\n    size 40 40\n    step hp 0.1 0 1 wrap\n    repeat\n    fillHsv hp 0.5 1\n  end\n"
    "  text story\n    pos 700 50\n    size 300 200\n    content <wave>Hello</wave> <link:more>more</link> <ruby:kan>\xE6\xBC\xA2</ruby> \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 123 \xF0\x9F\x98\x80\n    typewriter 60\n    typedAction story.done\n    linkAction story.link\n    textFill linear 0 0 1 0 #FF0000 #0000FF\n    textAlign justify\n    direction auto\n  end\n"
    "  text entry\n    pos 700 300\n    size 300 80\n    textInput name\n    multiline submit\n    inputAction c.typed\n    minLength 2\n  end\n  text secret\n    pos 700 400\n    size 300 30\n    textInput find\n    inputType password\n  end\n  text number\n    pos 700 440\n    size 300 30\n    textInput vol\n    inputType number\n    inputRange 0 5\n  end\n"
    "  frame tree\n    pos 0 350\n    size 300 200\n    scroll\n    frame nodes\n      size fill hug\n      layout column\n      list rows\n      foldBy score\n      rowKey name\n      virtual\n      frame node\n        size fill hug\n        layout row\n        focusGroup\n        frame fold\n          size 20 hug\n          aspectRatio 1\n          folds\n          when {row.folded} turn 90\n        end\n"
    "        frame cellA\n          size hug 20\n          sameWidth col\n        end\n        frame handle\n          size 4 20\n          resizes col 20 200 vol\n        end\n        frame extra\n          size 10 60\n          visible {row.parent}\n        end\n      end\n    end\n  end\n"
    "  frame world\n    pos 300 350\n    size 200 200\n    layout map hp vol 3 turn hp yUp\n    list rows\n    frame dot\n      mapAt score 4 edgeCircle\n      mapSize 3 4\n      at width < 900 at device phone hidden\n    end\n  end\n"
    "  frame keys\n    pos 0 600\n    size 200 40\n    layout row\n    frame ka\n      size 40 40\n      typeKey a A\n      text kt\n        content {typeKey}\n      end\n    end\n    frame kb\n      size 40 40\n      typeKey backspace\n    end\n  end\nend\n"};

std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> out;
    for (size_t i = 0; i < text.size();) {
        size_t end = text.find('\n', i);
        if (end == std::string::npos) end = text.size();
        out.push_back(text.substr(i, end - i));
        i = end + 1;
    }
    return out;
}

const char* const kValues[] = {"0", "-1", "1e30", "-1e30", "nan", "inf", "1e-30", "4294967296", "-2147483649", "99999999999999999999", "fill", "hug", "none", "{", "}", "{}", "{:}", "{|}",
                                          "$", "$ink", "@field", "#", "#12", "#GGGGGG", "", "<1>", "</1>", "<img:>", "<action:>", "ui/part.ui", "ui/self.ui", "\xFF\xFE", "\xE2\x80", "%", "1fr", "0fr", "100%"};

std::string mutate(const std::vector<std::string>& corpus, Random& random) {
    std::vector<std::string> lines = linesOf(corpus[random.below(corpus.size())]);
    const std::vector<std::string> other = linesOf(corpus[random.below(corpus.size())]);
    const u32 edits = 1 + random.below(8);
    for (u32 e = 0; e < edits && !lines.empty(); ++e) {
        const size_t at = random.below(lines.size());
        const auto here = lines.begin() + static_cast<std::ptrdiff_t>(at);
        switch (random.below(9)) {
        case 0: lines.erase(here); break;
        case 1: {
            const std::string copy = lines[random.below(lines.size())];
            lines.insert(here, copy);
            break;
        }
        case 2: std::swap(lines[at], lines[random.below(lines.size())]); break;
        case 3: if (!other.empty()) lines.insert(here, other[random.below(other.size())]); break;
        case 4: if (!lines[at].empty()) lines[at][random.below(lines[at].size())] = static_cast<char>(random.below(256)); break;
        case 5: lines[at].resize(random.below(lines[at].size() + 1)); break;
        case 6: lines[at] += std::string(" ") + kValues[random.below(std::size(kValues))]; break;
        default: { // one word becomes another value
            std::vector<std::pair<size_t, size_t>> words;
            for (size_t i = 0; i < lines[at].size();) {
                const size_t a = lines[at].find_first_not_of(' ', i);
                if (a == std::string::npos) break;
                size_t b = lines[at].find(' ', a);
                if (b == std::string::npos) b = lines[at].size();
                words.emplace_back(a, b - a);
                i = b;
            }
            if (words.size() < 2) break;
            const std::pair<size_t, size_t> word = words[1 + random.below(words.size() - 1)];
            lines[at].replace(word.first, word.second, kValues[random.below(std::size(kValues))]);
        }
        }
    }
    std::string out;
    for (const std::string& line : lines) out += line + "\n";
    if (random.chance(3)) out.resize(random.below(out.size() + 1));
    return out;
}

bool round(u64 seed, const std::vector<std::string>& corpus, const std::string& font, bool show) {
    Random random(seed);
    FuzzHost host;
    if (!font.empty()) host.files["fonts/a.ttf"] = font;
    host.files["ui/a.png"] = "a", host.files["ui/b.png"] = "bb";
    host.files["ui/part.ui"] = random.chance(20) ? mutate({kPart}, random) : kPart;
    host.files["ui/theme.ui"] = random.chance(20) ? mutate({kTheme}, random) : kTheme;
    host.files["ui/self.ui"] = mutate(corpus, random);
    if (show)
        for (const char* name : {"ui/theme.ui", "ui/part.ui", "ui/self.ui"}) std::fprintf(stderr, "---- %s\n%s", name, host.files[name].c_str());
    const std::string text = host.files["ui/self.ui"];

    mkui::Document doc;
    mkui::parseDocument(text, "ui/self.ui", doc, host);
    mkui::Source source;
    if (mkui::parseSource(text, source)) { // what the editor writes back reads the same
        const std::string once = mkui::writeSource(source);
        mkui::Source again;
        if (!mkui::parseSource(once, again) || mkui::writeSource(again) != once) {
            std::printf("seed %llu: a written screen doesn't read back the same\n", static_cast<unsigned long long>(seed));
            return false;
        }
    }
    std::string moved = text, shared = "color a #000000\n";
    for (const mkui::AnimationBlock& b : mkui::animationBlocks(text)) mkui::copyAnimation(text, b.line, shared);
    if (const std::vector<mkui::AnimationBlock> blocks = mkui::animationBlocks(text); !blocks.empty() && blocks[0].plain) mkui::setAnimation(moved, blocks[0]);
    mkui::playLength(mkui::playSteps(doc, doc.animations));
    mkui::themeRefs(text, false);

    { // two broken versions of one file: a merge of readable ones is readable
        const std::string other = mutate({text}, random), third = mutate({text}, random);
        const mkui::UiMerge merged = mkui::mergeUi(text, other, third, random.chance(50));
        mkui::Source a, b;
        if (merged.readable && mkui::parseSource(other, a) && mkui::parseSource(third, b) && mkui::parseSource(text, a) && !mkui::parseSource(merged.text, a)) {
            std::printf("seed %llu: a merged screen can't be read\n", static_cast<unsigned long long>(seed));
            return false;
        }
        mkui::diffUi(text, other);
        mkui::FindOptions find;
        find.text = kValues[random.below(std::size(kValues))], find.wholeWord = random.chance(50);
        mkui::replaceText(text, find, "x");
        mkui::UiTest test;
        mkui::parseUiTest(text, test);
        mkui::CopiedNodes copied;
        if (mkui::parseSource(text, a) && mkui::parseSource(other, b) && mkui::parseCopied(mkui::writeCopied(b, {{0}}), copied))
            mkui::pasteLook(a, {{0}, {1}}, copied.nodes[0], copied.blocks, doc, nullptr);
    }

    mkui::ValueModel vm;
    vm.set("name", "Some name"), vm.set("hp", 0.2f), vm.set("rank", 1), vm.set("on", true), vm.set("choice", 1), vm.set("vol", 0.5f);
    auto& rows = vm.list("rows");
    rows.resize(random.below(60));
    for (size_t i = 0; i < rows.size(); ++i) rows[i].set("name", "Row " + std::to_string(i)), rows[i].set("score", static_cast<i32>(i) * 1000);
    mkui::System ui(host, mkui::valueBinder());
    const mkui::ScreenId screen = ui.open("ui/self.ui");
    ui.bind(screen, vm.model());
    std::string typed, composed;
    if (random.chance(30)) ui.setMirrored(true);
    if (random.chance(30)) ui.setTextScale(0.5f + static_cast<f32>(random.below(30)) * 0.1f);
    if (random.chance(30)) ui.setScreenReader(true);
    if (random.chance(20)) ui.setReducedMotion(true);
    if (random.chance(20)) ui.setColorVision(static_cast<mkui::ColorVision>(random.below(4)), random.chance(50));
    if (random.chance(20)) ui.setHighContrast(true);
    if (random.chance(20)) ui.setPreviewClock(screen, static_cast<f32>(random.below(30)) * 0.1f);
    const bool onPanel = random.chance(20);
    for (int f = 0; f < 8; ++f) {
        const mkui::Viewport view{0, 0, random.chance(20) ? 500.0f : 1280.0f, 720.0f};
        mkui::FrameInput in;
        in.mouse = random.chance(70), in.mouseMoved = in.mouse;
        in.mouseX = static_cast<f32>(random.below(1280)), in.mouseY = static_cast<f32>(random.below(720));
        in.mousePressed = random.chance(40), in.mouseDown = in.mousePressed || random.chance(30);
        in.wheel = static_cast<f32>(static_cast<i32>(random.below(5)) - 2);
        in.touch = random.chance(30);
        in.navigation = random.chance(60);
        in.up = random.chance(20), in.down = random.chance(30), in.left = random.chance(20), in.right = random.chance(20);
        in.confirm = random.chance(30), in.back = random.chance(5), in.pick = random.chance(10);
        in.typing = random.chance(50);
        typed = random.chance(50) ? "a가" : "";
        in.text = &typed;
        in.backspaces = random.below(3), in.enter = random.chance(10), in.escape = random.chance(5);
        composed = random.chance(20) ? "\xED\x95" : random.chance(20) ? "\xED\x95\x9C" : "";
        if (!composed.empty()) in.composition = &composed, in.compositionCaret = random.below(4);
        in.shift = random.chance(30), in.tab = static_cast<i32>(random.below(3)) - 1, in.altPressed = random.chance(10);
        in.stickX = static_cast<f32>(random.below(21)) * 0.1f - 1.0f, in.stickY = static_cast<f32>(random.below(21)) * 0.1f - 1.0f;
        in.holdDown = random.chance(20), in.pinch = random.chance(10) ? 0.0f : 1.0f;
        if (onPanel) {
            const f32 camera[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0}; // looks along z
            ui.setCamera(camera);
            mkui::Panel panel;
            panel.center[2] = static_cast<f32>(random.below(5)) - 1.0f; // also behind the eye
            panel.curve = static_cast<f32>(random.below(200));
            ui.drawPanel(screen, panel);
            in.ray = random.chance(50);
        }
        ui.update(in, view, random.chance(10) ? 1.0 : 1.0 / 60.0);
        for (const mkui::Quad& q : ui.render()) {
            if (mkui::quadMask(q.flags) <= ui.quadCount()) continue;
            std::printf("seed %llu: a quad names a mask that isn't there\n", static_cast<unsigned long long>(seed));
            return false;
        }
        if (random.chance(10)) rows.resize(random.below(60)), ui.bind(screen, vm.model());
        if (random.chance(10)) { // as many rows, somewhere else in memory
            std::vector<mkui::ValueModel> moved;
            for (mkui::ValueModel& row : rows) moved.push_back(std::move(row));
            rows.swap(moved);
        }
    }
    ui.boxes(screen);
    ui.info(screen);
    ui.focusMap(screen);
    for (const mkui::AccessNode& a : ui.accessTree(screen)) ui.perform(screen, a.id, static_cast<mkui::AccessAction>(random.below(4)));
    ui.inspect(screen, 0);
    ui.stats();
    return true;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> corpus(std::begin(kScreens), std::end(kScreens));
    const u64 rounds = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2000, first = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    if (argc > 3)
        for (const auto& entry : std::filesystem::directory_iterator(argv[3]))
            if (entry.path().extension() == ".ui") {
                std::ifstream file(entry.path(), std::ios::binary);
                corpus.emplace_back(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }
    std::ifstream file(MKUI_SOURCE_DIR "/third_party/pretendard/Pretendard-Regular.ttf", std::ios::binary);
    const std::string font{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const bool trace = std::getenv("MKUI_FUZZ_TRACE") != nullptr;
    for (u64 seed = first; seed < first + rounds; ++seed) {
        if (trace) std::fprintf(stderr, "seed %llu\n", static_cast<unsigned long long>(seed));
        if (!round(seed, corpus, seed % 8 == 0 ? font : std::string(), trace && rounds == 1)) return 1;
    }
    std::printf("mkui fuzz: %llu rounds from seed %llu, no problem\n", static_cast<unsigned long long>(rounds), static_cast<unsigned long long>(first));
    return 0;
}
