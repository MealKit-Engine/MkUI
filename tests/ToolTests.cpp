// The Designer's work on files and values, without a window (tool/Checks.h, tool/ThemeRename.h).
#include "Checks.h"
#include "FileWork.h"
#include "ThemeRename.h"

#include <mkcontract/Files.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace mkui::tool;
namespace fs = std::filesystem;

namespace {

int failures = 0, checks = 0;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) ++failures, std::printf("FAIL %s\n", what);
}

struct Project { // in the temporary folder, gone afterwards
    fs::path dir;
    explicit Project(const char* name) : dir(fs::temp_directory_path() / (std::string("mkui_tool_tests_") + name)) {
        fs::remove_all(dir);
        fs::create_directories(dir / "assets" / "ui");
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void write(const std::string& file, const std::string& text) const {
        fs::create_directories((dir / file).parent_path());
        std::ofstream(dir / file, std::ios::binary) << text;
    }
    std::string read(const std::string& file) const {
        std::ifstream in(dir / file, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }
};

// 16 x 16, left half red, right half blue
constexpr unsigned char kJpeg[] = {
    0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43,
    0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03, 0x03, 0x03, 0x03, 0x04, 0x03, 0x03, 0x04, 0x05, 0x08, 0x05, 0x05, 0x04, 0x04, 0x05, 0x0A, 0x07,
    0x07, 0x06, 0x08, 0x0C, 0x0A, 0x0C, 0x0C, 0x0B, 0x0A, 0x0B, 0x0B, 0x0D, 0x0E, 0x12, 0x10, 0x0D, 0x0E, 0x11, 0x0E, 0x0B, 0x0B, 0x10, 0x16, 0x10,
    0x11, 0x13, 0x14, 0x15, 0x15, 0x15, 0x0C, 0x0F, 0x17, 0x18, 0x16, 0x14, 0x18, 0x12, 0x14, 0x15, 0x14, 0xFF, 0xDB, 0x00, 0x43, 0x01, 0x03, 0x04,
    0x04, 0x05, 0x04, 0x05, 0x09, 0x05, 0x05, 0x09, 0x14, 0x0D, 0x0B, 0x0D, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0xFF, 0xC0, 0x00, 0x11, 0x08, 0x00, 0x10, 0x00, 0x10, 0x03,
    0x01, 0x11, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xFF, 0xC4, 0x00, 0x1F, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x10, 0x00,
    0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
    0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24,
    0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A,
    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A,
    0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6,
    0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1,
    0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFF, 0xC4, 0x00, 0x1F, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x11, 0x00,
    0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31,
    0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15,
    0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39,
    0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4,
    0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA,
    0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00, 0xF2,
    0xAA, 0xFC, 0x70, 0xFF, 0x00, 0x40, 0x0F, 0x37, 0xAF, 0xF5, 0x18, 0xFF, 0x00, 0x2D, 0x0F, 0x48, 0xAF, 0xF2, 0xE4, 0xFF, 0x00, 0x52, 0xCF, 0x37,
    0xAF, 0xF5, 0x18, 0xFF, 0x00, 0x2D, 0x0F, 0xFF, 0xD9};

void testJpeg() {
    mkui::u32 w = 0, h = 0;
    std::vector<mkui::u8> rgba;
    DesignerHost host;
    const bool ok = host.decodeImage(std::string(reinterpret_cast<const char*>(kJpeg), sizeof kJpeg), w, h, rgba);
    check(ok && w == 16 && h == 16 && rgba.size() == 16 * 16 * 4, "a JPEG is read");
    if (!ok) return;
    const mkui::u8 *left = &rgba[(8 * 16 + 2) * 4], *right = &rgba[(8 * 16 + 13) * 4];
    check(left[0] > 200 && left[2] < 70 && left[3] == 255 && right[2] > 190 && right[0] < 70, "with its colors, opaque");
    check(!host.decodeImage("not a picture", w, h, rgba), "anything else isn't");
}

void testRename() {
    const Project p("rename");
    const std::string theme = "@format ui 1\ncolor ink #111111\ncolor paper #EEEEEE\n", hud = "@format ui 1\nboard hud 100 100\n  frame a\n    fill $ink\n  end\nend\n",
                      menu = "@format ui 1\nboard menu 100 100\n  frame a\n    fill $ink\n    stroke 1 $tint\n  end\nend\n", other = "@format ui 1\nboard other 1 1\nend\n";
    p.write("assets/ui/theme.ui", theme), p.write("assets/ui/hud.ui", hud), p.write("assets/ui/shop/menu.ui", menu), p.write("assets/ui/other.ui", other);
    std::string why;
    ThemeRename r;
    r.kind = mkui::ThemeKind::Color, r.from = "ink", r.to = "tint"; // menu.ui names a $tint that didn't exist: undoing must not make it $ink
    check(renameInProject(p.dir, r, why) && r.files.size() == 3 && r.places == 3, "a rename writes the theme and what uses it");
    check(p.read("assets/ui/hud.ui").find("fill $tint") != std::string::npos && p.read("assets/ui/theme.ui").find("color tint #111111") != std::string::npos, "the new name is in the files");
    const std::string renamedHud = p.read("assets/ui/hud.ui");
    check(undoRename(p.dir, r, why) && p.read("assets/ui/theme.ui") == theme && p.read("assets/ui/hud.ui") == hud && p.read("assets/ui/shop/menu.ui") == menu, "undone: every file as it was");
    check(redoRename(p.dir, r, why) && p.read("assets/ui/hud.ui") == renamedHud, "done again");
    // Work saved in between stays
    p.write("assets/ui/hud.ui", renamedHud + "# later\n"), p.write("assets/ui/new.ui", "@format ui 1\nboard new 1 1\n  frame a\n    fill $tint\n  end\nend\n");
    check(undoRename(p.dir, r, why) && p.read("assets/ui/hud.ui") == hud + "# later\n" && p.read("assets/ui/new.ui").find("fill $ink") != std::string::npos, "undone in files changed and added since");
    check(redoRename(p.dir, r, why) && p.read("assets/ui/hud.ui") == renamedHud + "# later\n", "and done again there");
    // What is in the way leaves every file alone
    p.write("assets/ui/theme.ui", p.read("assets/ui/theme.ui") + "color ink #222222\n");
    const std::string before = p.read("assets/ui/hud.ui");
    check(!undoRename(p.dir, r, why) && !why.empty() && p.read("assets/ui/hud.ui") == before, "not undone when the theme has the old name again");
    p.write("assets/ui/theme.ui", "@format ui 1\ncolor tint #111111\n"), p.write("modules/shop/assets/ui/shop.ui", "@format ui 1\nboard s 1 1\n  frame a\n    fill $tint\n  end\nend\n");
    why.clear();
    check(!undoRename(p.dir, r, why) && !why.empty() && p.read("assets/ui/hud.ui") == before, "nor when a module uses the new one");
    check(p.read("assets/ui/other.ui") == other, "a file without the name isn't touched");
}

mkui::FormatRead toTwo(std::string& text) {
    static constexpr mkui::FormatStep steps[] = {{1, [](std::string& t) {
                                                      if (const size_t at = t.find("fill"); at != std::string::npos) t.replace(at, 4, "paint");
                                                  }}};
    return mkui::upgradeUi(text, steps, 1, 2);
}

void testConvert() {
    const Project p("convert");
    const std::string old = "@format ui 1\nboard a 1 1\n  fill #000000\nend\n", now = "@format ui 2\nboard a 1 1\n  paint #000000\nend\n", newer = "@format ui 3\nboard a 1 1\nend\n";
    p.write("assets/ui/a.ui", old), p.write("assets/ui/deep/b.ui", now), p.write("modules/shop/assets/ui/c.ui", old);
    const std::string dir = p.dir.string();
    check(convertProject(dir, true, &toTwo) == 0 && p.read("assets/ui/a.ui") == old, "--convert --dry-run writes nothing");
    check(convertProject(dir, false, &toTwo) == 0 && p.read("assets/ui/a.ui") == now && p.read("assets/ui/deep/b.ui") == now && p.read("modules/shop/assets/ui/c.ui") == now, "--convert writes the older files, the modules' too");
    p.write("assets/ui/n.ui", newer);
    check(convertProject(dir, false, &toTwo) == 1 && p.read("assets/ui/n.ui") == newer, "a newer file fails and stays");
    p.write("assets/ui/n.ui", "@format ui 1\nboard a 1 1\nend\n"), p.write("assets/ui/a.ui", old), p.write("assets/ui/deep/b.ui", old), p.write("modules/shop/assets/ui/c.ui", old);
    check(convertProject(dir, false) == 0 && p.read("assets/ui/a.ui") == old, "today's files have nothing to convert");
}

void testNestedLists() {
    DesignerHost host;
    host.quiet = true;
    mkui::Document doc;
    mkui::parseDocument("@format ui 1\nboard t 400 400\n  text title\n    content {title}\n  end\n  frame teams\n    size 300 hug\n    layout column\n    list squads\n    frame squad\n      size fill hug\n      layout column\n"
                        "      text squadName\n        content {name}\n      end\n      frame people\n        size fill hug\n        layout column\n        list members\n        text member\n          content {name}: {hp}\n        end\n      end\n"
                        "    end\n  end\nend\n", "ui/t.ui", doc, host, nullptr);
    const std::vector<App::FakeField> fields = fieldsOf(doc, host);
    const auto has = [&](const char* list, const char* path) {
        for (const App::FakeField& f : fields)
            if (f.list == list && f.path == path) return true;
        return false;
    };
    check(has("", "squads") && has("squads", "name") && has("squads", "members") && has("squads[].members", "name") && has("squads[].members", "hp"), "the fields of a list inside a row belong to its rows");
    const Values sent = {{"title", "Match"}, {"squads[0].name", "Red"}, {"squads[0].members[0].name", "Ann"}, {"squads[0].members[0].hp", "7"}, {"squads[0].members[1].name", "Bo"}, {"squads[0].members[1].hp", "9"},
                         {"squads[0].members[2].name", "free slot"}, {"squads[0].membersCount", "2"}, {"squads[1].name", "Blue"}, {"squads[1].members[0].name", "Cy"}, {"squads[1].members[0].hp", "3"},
                         {"squads[1].membersCount", "1"}, {"squads[2].name", "free slot"}, {"squadsCount", "2"}, {"unused", "1"}};
    Values values;
    const int taken = takeSent(sent, fields, values);
    check(values["squads"] == "2" && values["squads[0].members"] == "2" && values["squads[1].members"] == "1", "a running game's lists: as many rows as it uses");
    check(values["squads[0].members[1].name"] == "Bo" && values["squads[1].members[0].hp"] == "3" && values["title"] == "Match", "and the values inside each row's own list");
    check(!values.contains("squads[2].name") && !values.contains("squads[0].members[2].name") && !values.contains("unused") && taken == 12, "without free slots and what the screen doesn't show");
    mkui::ValueModel model = modelOf(fields, values);
    std::vector<mkui::ValueModel>& squads = model.list("squads");
    check(squads.size() == 2 && squads[0].list("members").size() == 2 && squads[1].list("members").size() == 1, "the preview's rows have their own lists");
    // A game whose rows lack the inner list: the runtime then looks in the screen's view model
    Values shared;
    takeSent({{"squads[0].name", "Red"}, {"squadsCount", "1"}, {"members[0].name", "All"}, {"members[0].hp", "1"}, {"membersCount", "1"}}, fields, shared);
    check(shared["squads[0].members"] == "1" && shared["squads[0].members[0].name"] == "All", "a list the rows share comes from the screen");
}

// What --write says about a new text
void testWriteFindings() {
    const Project project("write");
    const std::string theme = "color accent #FF8000\nstyle big\n  fontSize 40\nend\n", hud = "board hud 1920 1080\nuse ok ui/components/button.ui\n  size 200 80\nend\ntext score\n  size 400 60\n  content 1234567\n  style big\nend\nend\n",
                      button = "board button 200 80\nframe back\n  size 200 80\n  fill $accent\nend\nend\n";
    project.write("assets/ui/theme.ui", theme), project.write("assets/ui/hud.ui", hud), project.write("assets/ui/components/button.ui", button);
    fs::create_directories(project.dir / "assets" / "fonts");
    fs::copy_file(TEST_FONT, project.dir / "assets" / "fonts" / "Pretendard-Regular.ttf");
    const std::string dir = mkcontract::utf8Of(project.dir);
    const auto findings = [&](const char* file, const std::string& text) {
        std::string out;
        for (const mkcontract::Finding& f : writeFindings(dir, file, text)) out += (f.error ? "error " : "warning ") + std::to_string(f.line) + " " + f.text + "\n";
        return out;
    };
    const auto with = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    const auto same = [&](const char* file, const std::string& text) {
        const std::string found = findings(file, text);
        if (!found.empty()) std::printf("%s: %s", file, found.c_str());
        return found.empty();
    };
    check(same("ui/hud.ui", hud) && same("ui/theme.ui", theme) && same("ui/components/button.ui", button), "nothing is wrong with the files as they are");
    check(same("ui/new.ui", hud), "a screen that isn't there yet");
    check(findings("ui/hud.ui", with(hud, "  content", "  cotnent")).find("error 7 ") != std::string::npos, "a line that can't be read, with its number");
    check(findings("ui/hud.ui", with(hud, "  style big", "  style bgi")).find("error 8 ") != std::string::npos, "a style nobody has");
    check(findings("ui/theme.ui", with(theme, "accent", "accnet")).find("ui/components/button.ui") != std::string::npos, "a color of the theme that a component still uses");
    check(findings("ui/hud.ui", with(hud, "button.ui", "botton.ui")).find("botton.ui") != std::string::npos, "a component that isn't there");
    check(findings("ui/hud.ui", with(hud, "size 400 60", "size 4 60")).find("warning 0 score") != std::string::npos, "a cut text is a warning");
    check(!findings("hud.ui", hud).empty(), "a screen outside of ui/");
}

void testReplace() {
    const Project p("replace");
    const std::string hud = "@format ui 1\nboard hud 100 100\n  frame go\n    button old.name\n  end\nend\n", menu = "@format ui 1\nboard menu 100 100\n  frame a\n    button old.name\n  end\n  frame b\n    button old.name\n  end\nend\n";
    p.write("assets/ui/hud.ui", hud), p.write("assets/ui/menu.ui", menu), p.write("modules/shop/assets/ui/shop.ui", hud);
    const std::string dir = mkcontract::utf8Of(p.dir);
    mkui::FindOptions o;
    o.text = "old.name", o.wholeWord = true;
    const std::vector<FoundFile> found = findInProject(dir, o);
    check(found.size() == 3 && found[2].module && found[1].hits.size() == 2, "a text is found in every screen, the modules' too");
    FileEdits edits;
    mkui::u32 places = 0;
    std::string why;
    check(replaceFound(found, o, "new.name", {{"ui/menu.ui", {false, true}}}, edits, places, why) && edits.files.size() == 2 && places == 2 && writeEdits(dir, edits, false, why), "what is picked is replaced");
    check(p.read("assets/ui/hud.ui").find("new.name") != std::string::npos && p.read("assets/ui/menu.ui").find("old.name") < p.read("assets/ui/menu.ui").find("new.name") && p.read("modules/shop/assets/ui/shop.ui") == hud, "in the project's files only");
    check(writeEdits(dir, edits, true, why) && p.read("assets/ui/hud.ui") == hud && p.read("assets/ui/menu.ui") == menu, "and taken back");
    p.write("assets/ui/menu.ui", menu + "# later\n");
    check(!writeEdits(dir, edits, false, why) && !why.empty() && p.read("assets/ui/hud.ui") == hud, "not over a file that changed in between, and then nowhere");
    o = {};
    o.text = "frame";
    why.clear();
    check(!replaceFound(findInProject(dir, o), o, "end", {}, edits, places, why) && !why.empty(), "nor when a screen couldn't be read anymore");
    o.text = "old.name";
    const std::string with = "x.y";
    check(findCommand(dir, o, &with, "ui/hud.ui", true) == 0 && p.read("assets/ui/hud.ui") == hud && findCommand(dir, o, &with, "ui/hud.ui", false) == 0 && p.read("assets/ui/hud.ui").find("x.y") != std::string::npos, "--replace, and --dry-run");
}

void testUiTestFiles() {
    const Project p("uitest");
    p.write("assets/ui/theme.ui", "@format ui 1\nsound press uiPress\nsound open uiOpen\nfonts en Missing\n");
    p.write("assets/strings/en.txt", "menu.go = Start the game\n");
    p.write("assets/sounds.events", "@format audio-events 2\nevent uiPress\n  clip a.wav\n");
    p.write("assets/ui/menu.ui", "@format ui 1\nboard menu 1920 1080\n  navigation\n  frame go\n    size 300 80\n    button start\n    text label\n      key menu.go\n    end\n  end\n  text who\n    pos 0 200\n    content {name}\n  end\nend\n");
    p.write("art/ui/tests/start.uitest", "@format ui-test 1\nscreen ui/menu.ui\nset name Ann\npress go\nexpect action start\nexpect sound uiPress\nexpect text who Ann\nexpect text label Start the game\n");
    p.write("art/ui/tests/shop/bad.uitest", "@format ui-test 1\nscreen ui/menu.ui\npress stop\n");
    const std::string dir = mkcontract::utf8Of(p.dir);
    const std::vector<std::string> names = uiTestNames(dir);
    check(names.size() == 2 && names[0] == "shop/bad" && names[1] == "start", "the tests of a project");
    check(runProjectTestFile(dir, "start").empty(), "one that passes");
    for (const mkui::UiTestFailure& f : runProjectTestFile(dir, "start")) std::printf("  %u %s\n", f.line, f.text.c_str());
    check(uiTestCommand(dir, "start") == 0 && uiTestCommand(dir, "") == 1 && uiTestCommand(dir, "none") == 1, "--ui-test");
    const std::vector<UnknownSound> unknown = unknownSounds(dir);
    check(unknown.size() == 1 && unknown[0].event == "uiOpen" && unknown[0].line == 3 && themeCheck(dir) == 1, "a sound nobody made is told, and a font that isn't there");
    DesignerHost host;
    host.quiet = true, host.assets = p.dir / "assets";
    check(host.loadStrings("pseudo") && host.text("menu.go") != "Start the game" && host.text("menu.go").size() > 20, "the stand-in language");
    ProjectNotes notes;
    notes["ui/menu.ui"].down = {960, 12.5f}, notes["ui/menu.ui"].locked = {"go"};
    check(writeNotes(dir, notes) && readNotes(dir) == notes, "guides and locked nodes are kept");
    check(writeNotes(dir, {}) && !fs::exists(p.dir / "art/ui/guides.txt"), "without any there is no file");
    p.write("a.ui", "board a 1 1\n  frame x\n    size 1 1\n    fill #000000\n  end\nend\n"), p.write("b.ui", "board a 1 1\n  frame x\n    size 2 2\n    fill #000000\n  end\nend\n");
    p.write("c.ui", "board a 1 1\n  frame x\n    size 1 1\n    fill #FFFFFF\n  end\nend\n");
    const auto path = [&](const char* name) { return mkcontract::utf8Of(p.dir / name); };
    check(diffCommand(path("a.ui"), path("a.ui")) == 0 && diffCommand(path("a.ui"), path("b.ui")) == 1, "--diff");
    check(mergeCommand(path("a.ui"), path("b.ui"), path("c.ui")) == 0 && p.read("b.ui") == "board a 1 1\n  frame x\n    size 2 2\n    fill #FFFFFF\n  end\nend\n", "--merge writes ours, as git asks");
}

} // namespace

int main() {
    testReplace();
    testUiTestFiles();
    testJpeg();
    testRename();
    testConvert();
    testNestedLists();
    testWriteFindings();
    std::printf("mkui tool: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
