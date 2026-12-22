#pragma once

// Helpers every part of mkui::tool's App uses (App.cpp and App*.cpp: one file per area of the window).

#include "App.h"
#include "Strings.h"

#include <mkkit/ColorPicker.h>
#include <mkkit/Controls.h>
#include <mkkit/Dialogs.h>
#include <mkkit/List.h>
#include <mkkit/StatusBar.h>
#include <mkkit/Style.h>
#include <mkkit/FuzzyMatch.h>
#include <mkkit/Fonts.h>
#include <mkkit/Form.h>
#include <mkkit/Language.h>

#include <mkcontract/User.h>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace mkui::tool {
namespace form = mktool::form;

using mkkit::checkbox;

namespace detail {

// Panel tabs (engine docs/TOOL_DESIGN.md section 2 "Panels")
inline constexpr const char* kIconFolder = "\xEF\x90\x98";    // folder Files
inline constexpr const char* kIconCancel = "\xEF\x8D\xA9"; // dismiss
inline constexpr const char* kIconLibrary = "\xEE\x9D\xA2";   // library
inline constexpr const char* kIconTree = "\xEF\x9E\xAE";      // text_bullet_list_tree
inline constexpr const char* kIconInspector = "\xEE\xA2\xBD"; // panel_right Properties
inline constexpr const char* kIconData = "\xEF\x9D\x9D";      // table Values
inline constexpr const char* kIconCode = "\xEF\x8B\xAF";      // code Source
inline constexpr const char* kIconWarning = "\xEF\xA1\xA9";   // warning Problems
inline constexpr const char* kIconPreview = "\xEF\x8D\x99";   // desktop
inline constexpr const char* kIconChecks = "\xEE\x8D\xA1";    // clipboard_task_list_ltr Checks
inline constexpr const char* kIconTimeline = "\xEE\xB6\x83";  // timeline Timeline

// Checkbox and radio colors (engine docs/TOOL_DESIGN.md 3.1, 3.2): a gray 4 box on a gray 2 panel is about 1.25:1, so an unchecked
// box gets a gray 9 outline (gray 11 hovered) and a checked one the accent fill with a gray 12 mark. Same as MkRender tool/App.cpp

inline std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
inline std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

inline bool readText(const std::filesystem::path& p, std::string& out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::stringstream s;
    s << in.rdbuf();
    out = s.str();
    return true;
}

inline std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

struct Resolution {
    const char* name;
    int w, h;
    float safe[4] = {};  // what the device covers at the top, right, bottom, left
    bool shape = false;  // checked only for screens that say something about the screen's shape ("at", "safeArea")
};
inline constexpr Resolution kResolutions[] = {
    {"1920 x 1080", 1920, 1080}, {"1280 x 720", 1280, 720}, {"2560 x 1440", 2560, 1440},
    {"1280 x 800 (16:10)", 1280, 800}, {"1080 x 1920 (portrait)", 1080, 1920},
    {"3440 x 1440 (ultrawide)", 3440, 1440, {}, true}, {"2400 x 1080 (phone)", 2400, 1080, {0, 100, 50, 100}, true},
    {"1080 x 2400 (phone, portrait)", 1080, 2400, {110, 0, 60, 0}, true},
};

// Glyph SDF value → alpha. The engine's shader sharpens by the drawn size (sdfScale); a fixed ramp around 0.5 is enough here
inline constexpr float kGlyphRamp = 5.0f;
// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
inline constexpr const char* kIconAdd = "\xEF\x84\x89";     // add
inline constexpr const char* kIconRemove = "\xEE\xAF\x90";  // subtract remove from a list
inline constexpr const char* kIconRefresh = "\xEF\x84\xBD"; // arrow_clockwise
inline constexpr const char* kIconCopy = "\xEF\x8C\xAB";    // copy
inline constexpr const char* kIconEdit = "\xEF\x8F\x9D";    // edit

inline constexpr const char* kIconAccept = "\xEF\x8A\x94";  // checkmark approve
inline constexpr const char* kIconCompare = "\xEE\xAD\xA0"; // split_vertical two pictures against each other
inline constexpr const char* kIconInteract = "\xEE\x91\x85"; // cursor_click the mouse plays the screen
inline constexpr const char* kIconPlay = "\xEF\x98\x85";    // play
inline constexpr const char* kIconStop = "\xEF\x9C\xAA";    // stop
inline constexpr const char* kIconDelete = "\xEF\x8D\x8C";  // delete
inline constexpr const char* kIconOptions = "\xEF\x96\x87"; // options
inline constexpr const char* kIconTheme = "\xEF\x96\x92";    // paint_brush Theme, pick a theme color
inline constexpr const char* kIconAlignLeft = "\xEE\x80\xB3";   // align_left
inline constexpr const char* kIconAlignCenter = "\xEE\x80\xA5"; // align_center_horizontal
inline constexpr const char* kIconAlignRight = "\xEE\x80\xB9";  // align_right
inline constexpr const char* kIconAlignTop = "\xEE\x81\x8A";    // align_top
inline constexpr const char* kIconAlignMiddle = "\xEE\x80\xAB"; // align_center_vertical
inline constexpr const char* kIconAlignBottom = "\xEE\x80\x9F"; // align_bottom
inline constexpr const char* kIconSpaceAcross = "\xEE\x81\x82"; // align_space_evenly_horizontal
inline constexpr const char* kIconSpaceDown = "\xEE\x81\x83";   // align_space_evenly_vertical

inline int stringCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(data->UserData);
        s->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = s->data();
    }
    return 0;
}

inline bool inputMultiline(const char* label, std::string& s, ImVec2 size, ImGuiInputTextFlags flags = 0) {
    return ImGui::InputTextMultiline(label, s.data(), s.capacity() + 1, size, flags | ImGuiInputTextFlags_CallbackResize,
                                     stringCallback, &s);
}

inline bool inputLine(const char* label, std::string& s, ImGuiInputTextFlags flags = 0) {
    return ImGui::InputText(label, s.data(), s.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, stringCallback, &s);
}

inline void folderPicked(void* user, const char* const* list, int) {
    if (list && list[0]) static_cast<App*>(user)->setPendingProject(list[0]);
}

inline bool isPropertyItem(const SourceItem& item) { return item.child < 0 && !item.line.empty() && item.line[0] != '#'; }

inline std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> w;
    for (size_t a = 0; (a = s.find_first_not_of(' ', a)) != std::string::npos;) {
        const size_t b = s.find(' ', a);
        w.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        a = b;
    }
    return w;
}

struct Widget {
    const char* label;
    const char* tooltip;
    const char* text; // the node as .ui lines
};

// Same widgets as the MealKit editor's library. Plain colors (not $tokens) so any theme takes them; field and action names are
// placeholders (a missing field shows under Problems once a view model is bound)
inline const Widget kWidgets[] = {
    {trn("Panel"), trn("A box that lines its children up in a column (padding, gap, rounded corners)"),
     "frame panel\n  size 420 hug\n  layout column\n  gap 12\n  padding 24\n  fill #1B2130E6\n  radius 14\nend\n"},
    {trn("Text"), trn("A line of text. {field} in it shows a view model value"), "text label\n  content Text\n  fontSize 28\n  color #FFFFFF\nend\n"},
    {trn("Image"), trn("A picture from assets (set src to a PNG path)"), "image image\n  size 96 96\nend\n"},
    {trn("Button"), trn("A button that sends an action when pressed"),
     "frame button\n  size 280 60\n  layout row\n  justify center\n  align center\n  fill #3B6FE0\n  radius 10\n  button confirm\n"
     "  on hover fill #5585F0\n  on pressed fill #2C58B8\n  on focus stroke 3 #FFFFFF\n  text buttonLabel\n    content Button\n    fontSize 26\n"
     "    color #FFFFFF\n  end\nend\n"},
    {trn("Toggle"), trn("An on/off switch for a bool field"),
     "frame toggleRow\n  size hug hug\n  layout row\n  align center\n  gap 14\n  frame toggle\n    size 64 32\n    radius 16\n    fill #FFFFFF26\n"
     "    toggle enabled\n    on checked fill #3B6FE0\n    frame knobOff\n      pos 4 4\n      size 24 24\n      radius 12\n      fill #FFFFFF\n"
     "      visible !enabled\n    end\n    frame knobOn\n      pos 36 4\n      size 24 24\n      radius 12\n      fill #FFFFFF\n      visible enabled\n"
     "    end\n  end\n  text toggleLabel\n    content Option\n    fontSize 24\n    color #FFFFFF\n  end\nend\n"},
    {trn("Slider"), trn("Drag to set a float field between a minimum and a maximum"),
     "frame slider\n  size 320 28\n  radius 14\n  fill #FFFFFF26\n  clip\n  slider value01 0 1 0.01\n  on hover stroke 2 #FFFFFF40\n"
     "  frame sliderFill\n    size fill fill\n    widthRatio value01\n    radius 14\n    fill #3B6FE0\n  end\n"
     "  frame sliderThumb\n    size 28 28\n    radius 14\n    fill #FFFFFF\n    thumb\n  end\nend\n"},
    {trn("Progress bar"), trn("A bar filled by a float field from 0 to 1 (health, loading)"),
     "frame progress\n  size 320 20\n  radius 10\n  fill #FFFFFF1A\n  clip\n  frame progressFill\n    size fill fill\n    widthRatio progress\n"
     "    radius 10\n    fill #4CC38A\n  end\nend\n"},
    {trn("Text input"), trn("A box the player types into (a string field)"),
     "frame inputBox\n  size 360 52\n  layout row\n  align center\n  padding 0 16\n  fill #00000055\n  stroke 1 #FFFFFF33\n  radius 10\n"
     "  text input\n    size fill hug\n    textInput text\n    maxLength 32\n    fontSize 24\n    color #FFFFFF\n    maxLines 1\n  end\nend\n"},
    {trn("List"), trn("Repeats its first child for every element of a list field"),
     "frame list\n  size 420 hug\n  layout column\n  gap 6\n  list items\n  frame row\n    size fill 48\n    layout row\n    align center\n"
     "    padding 0 14\n    radius 8\n    fill #FFFFFF0A\n    text rowName\n      content {name}\n      fontSize 22\n      color #FFFFFF\n    end\n  end\nend\n"},
    {trn("Cooldown ring"), trn("A ring that closes with a float field from 0 to 1"),
     "frame cooldown\n  size 96 96\n  radius 48\n  fill #00000066\n  frame ring\n    size 96 96\n    radius 48\n    stroke 8 #FFFFFF\n    sweepField cooldown\n  end\nend\n"},
    {trn("Round picture"), trn("A picture cut to a circle (portrait, minimap)"),
     "frame portrait\n  size 128 128\n  radius 64\n  clip round\n  fill #00000055\n  image portraitImage\n    size fill fill\n  end\nend\n"},
    {trn("Item slots"), trn("A row of slots; what is in one can be dragged to another. Game code moves the item when the action arrives"),
     "frame slots\n  size hug hug\n  layout row\n  gap 10\n  list slots\n  frame slot\n    size 84 84\n    radius 10\n    fill #00000066\n    stroke 2 #FFFFFF33\n"
     "    drag item full\n    drop item moveItem\n    on dragged opacity 0.4\n    on drop stroke 3 #FFFFFF\n    image slotIcon\n      size fill fill\n      src {icon}\n"
     "      visible full\n    end\n  end\nend\n"},
    {trn("Tooltip"), trn("A box that shows by the mouse. Name it in a node's Tooltip setting"),
     "frame tooltip\n  size hug hug\n  layout column\n  padding 8 14\n  radius 6\n  fill #101114F2\n  text tooltipText\n    content {tooltip}\n    fontSize 20\n"
     "    color #FFFFFF\n  end\nend\n"},
    {trn("Key prompt"), trn("The key or button of an input action, for the device in use"),
     "text prompt\n  content <action:ui.confirm> Confirm\n  fontSize 26\n  color #FFFFFF\nend\n"},
    {trn("Scroll area"), trn("Clips its content and scrolls it with the wheel or the gamepad"),
     "frame scrollBox\n  size 420 300\n  frame scrollArea\n    size 420 300\n    scroll\n    frame content\n      size fill hug\n      layout column\n      gap 8\n    end\n  end\n"
     "  frame scrollBar\n    pos 412 0\n    size 8 300\n    radius 4\n    fill #FFFFFF14\n    frame scrollThumb\n      size 8 40\n      radius 4\n      fill #FFFFFF66\n      thumb scrollArea\n    end\n  end\nend\n"},
};


// Property values (Inspector, Values, Preview)
inline constexpr const char* kJustify[] = {"start", "center", "end", "space-between", "space-around", "space-evenly"};
inline constexpr const char* kAlign[] = {"start", "center", "end", "stretch"};
inline constexpr const char* kTextAlign[] = {"left", "center", "right"};

inline std::string num(float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", std::fabs(v) < 1e-4f ? 0.0f : v);
    return buf;
}

inline bool isNumber(const std::string& s, float& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtof(s.c_str(), &end);
    return end && *end == 0;
}

inline std::vector<float> numbers(const std::string& s) {
    std::vector<float> out;
    for (const std::string& w : words(s)) {
        float v = 0;
        if (!isNumber(w, v)) return {};
        out.push_back(v);
    }
    return out;
}

// "#RRGGBB" / "#RRGGBBAA" ↔ 0..1 floats
inline bool parseHex(const std::string& s, float rgba[4]) {
    if (s.size() != 7 && s.size() != 9) return false;
    if (s[0] != '#') return false;
    for (size_t i = 1; i < s.size(); ++i)
        if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
    for (int i = 0; i < 4; ++i) rgba[i] = i < 3 || s.size() == 9 ? std::strtoul(s.substr(1 + i * 2, 2).c_str(), nullptr, 16) / 255.0f : 1.0f;
    return true;
}

inline std::string hex(const float rgba[4], bool alpha) {
    char buf[16];
    auto b = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    if (alpha) std::snprintf(buf, sizeof buf, "#%02X%02X%02X%02X", b(rgba[0]), b(rgba[1]), b(rgba[2]), b(rgba[3]));
    else std::snprintf(buf, sizeof buf, "#%02X%02X%02X", b(rgba[0]), b(rgba[1]), b(rgba[2]));
    return buf;
}

// Every color field: the picker has OKLab and OKLCH rows (mkkit/ColorPicker.h)
inline bool colorEdit(const char* label, float* rgba, ImGuiColorEditFlags flags, bool* finished = nullptr) {
    return mktool::color::edit(label, rgba, flags, false, tr("Outside the RGB range: shown with less chroma"), finished);
}

inline std::string wholePair(float x, float y) { return std::to_string(std::lround(x)) + " " + std::to_string(std::lround(y)); }

// The game's languages: assets/strings/<language>.txt without editor.<language>.txt (the names of the game's fields in the editor)
inline std::vector<std::string> gameLanguages(DesignerHost& host) {
    std::vector<std::string> out;
    for (const std::string& f : host.listFiles("strings", ".txt"))
        if (f.rfind("editor.", 0) != 0) out.push_back(f.substr(0, f.size() - 4));
    return out;
}

// The one the game starts in: the "language" line of mealkit.project, "ko" without one (the engine's default)
inline std::string gameLanguage(const std::string& project, const std::vector<std::string>& languages) {
    std::string text, language = "ko";
    readText(pathOf(project) / "mealkit.project", text);
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);)
        if (line = trim(line); line.rfind("language ", 0) == 0) language = trim(line.substr(9));
    if (languages.empty() || std::find(languages.begin(), languages.end(), language) != languages.end()) return languages.empty() ? std::string() : language;
    return languages.front();
}

inline void listAssets(const std::filesystem::path& dir, const std::string& prefix, const std::vector<std::string>& exts, bool keepExt,
                std::vector<std::string>& out, int depth = 0) {
    std::error_code ec;
    if (depth > 6 || !std::filesystem::is_directory(dir, ec)) return;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        const std::string name = utf8Of(e.path().filename());
        if (e.is_directory(ec)) {
            listAssets(e.path(), prefix + name + "/", exts, keepExt, out, depth + 1);
            continue;
        }
        std::string ext = utf8Of(e.path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (std::find(exts.begin(), exts.end(), ext) == exts.end()) continue;
        out.push_back(prefix + (keepExt ? name : utf8Of(e.path().stem())));
    }
    std::sort(out.begin(), out.end());
}

} // namespace detail
using namespace detail;

} // namespace mkui::tool
