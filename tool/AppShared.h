#pragma once

// Helpers every part of mkui::tool's App uses (App.cpp and App*.cpp: one file per area of the window).

#include <mkkit/AssetPicker.h>
#include "mkui/Pseudo.h"
#include "mkui/UiTest.h"
#include "App.h"
#include "Strings.h"
#include "mkui/Pseudo.h"
#include "mkui/Raster.h"

#include <mkkit/ColorPicker.h>
#include <mkkit/Controls.h>
#include <mkkit/Crash.h>
#include <mkkit/CrashNotice.h>
#include <mkkit/Dialogs.h>
#include <mkkit/List.h>
#include <mkkit/StatusBar.h>
#include <mkkit/Style.h>
#include <mkkit/Timeline.h>
#include <mkkit/FuzzyMatch.h>
#include <mkkit/Fonts.h>
#include <mkkit/Form.h>
#include <mkkit/Gradient.h>
#include <mkkit/HistoryPanel.h>
#include <mkkit/TextChange.h>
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
inline constexpr float kRuler = 18.0f; // thickness of the preview's rulers at 100 %
inline constexpr const char* kIconPictures = "\xEF\x92\x88";   // image Assets
inline constexpr const char* kIconFind = "\xEF\x9A\x8F";       // search Find
inline constexpr const char* kIconTests = "\xEF\x87\x97";      // beaker Tests
inline constexpr const char* kIconRecord = "\xEF\x99\xA1";     // record
inline constexpr const char* kIconShown = "\xEE\x97\xB1";      // eye
inline constexpr const char* kIconHidden = "\xEE\x97\xB4";     // eye_off
inline constexpr const char* kIconLocked = "\xEE\x9E\x8E";     // lock_closed
inline constexpr const char* kIconUnlocked = "\xEE\x9E\x94";   // lock_open
inline constexpr const char* kIconBack = "\xEF\x85\x9B";       // arrow_left
inline constexpr const char* kIconForward = "\xEF\x86\x81";    // arrow_right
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
inline constexpr const char* kIconScreens = kIconPreview;       // Screens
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

// A .ui file as the current version of the format: an older one is rewritten in memory
inline bool readUi(const std::filesystem::path& p, std::string& out) {
    if (!readText(p, out)) return false;
    upgradeUi(out);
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
    float dpi = 96.0f;
    DeviceClass device = DeviceClass::Desktop;
    bool look = false;   // only to look at in the preview, no approved pictures
};
inline Viewport viewportOf(const Resolution& r) {
    return {0, 0, static_cast<f32>(r.w), static_cast<f32>(r.h), {r.safe[0], r.safe[1], r.safe[2], r.safe[3]}, r.dpi, r.device};
}
inline ScreenShape shapeOf(const Resolution& r) { return ScreenShape::of(static_cast<f32>(r.w), static_cast<f32>(r.h), r.dpi, r.device); }
inline constexpr Resolution kResolutions[] = {
    {"1920 x 1080", 1920, 1080}, {"1280 x 720", 1280, 720}, {"2560 x 1440", 2560, 1440},
    {"1280 x 800 (16:10)", 1280, 800}, {"1080 x 1920 (portrait)", 1080, 1920},
    {"3440 x 1440 (ultrawide)", 3440, 1440, {}, true}, {"2400 x 1080 (phone)", 2400, 1080, {0, 100, 50, 100}, true, 432.0f, DeviceClass::Phone},
    {"1080 x 2400 (phone, portrait)", 1080, 2400, {110, 0, 60, 0}, true, 432.0f, DeviceClass::Phone},
    {"2360 x 1640 (tablet)", 2360, 1640, {40, 0, 40, 0}, true, 264.0f, DeviceClass::Tablet, true}, {"3840 x 2160 (TV)", 3840, 2160, {}, true, 96.0f, DeviceClass::Tv, true},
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

// A curve to drag, a dot that shows it and the easing as text (tool/AppRuntime.cpp). true when it changed the easing
bool curveEditor(std::string& easing);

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

// The picture of a widget in the Library and of a node in the Tree (AppIcons.cpp)
enum class WidgetIcon : u8 { Board, Frame, Shape, Component, Column, Row, Grid, Text, Dialogue, Image, Button, Toggle, Slider, Progress, Input, List, Ring, Portrait, Slots, Tooltip, Key, Scroll, Tabs, DropDown, Dialog, Stepper, Radial, Color, Menu, Pages, Keyboard, Radio, Particles };
// A node new ones may go into: the board, or a frame with a layout that isn't itself a widget (tool/AppLibrary.cpp)
bool isContainer(const SourceNode& n, const Document& doc, const Theme& theme);
void drawWidgetIcon(ImDrawList* list, WidgetIcon icon, ImVec2 at, float side); // in the text color, dimmed when disabled
WidgetIcon iconOf(const SourceNode& node, const Document& doc, const Theme& theme);
std::string iconRoom(); // spaces in front of a row's name, where its picture goes

struct Widget {
    WidgetIcon icon;
    const char* label;
    const char* tooltip;
    const char* text; // the node as .ui lines
};

// Same widgets as MkEditor's library. Plain colors (not $tokens) so any theme takes them; field and action names are
// placeholders (a missing field shows under Problems once a view model is bound)
inline const Widget kWidgets[] = {
    {WidgetIcon::Column, trn("Panel"), trn("A box that lines its children up in a column (padding, gap, rounded corners)"),
     "frame panel\n  size 420 hug\n  layout column\n  gap 12\n  padding 24\n  fill #1B2130E6\n  radius 14\nend\n"},
    {WidgetIcon::Text, trn("Text"), trn("A line of text. {field} in it shows a view model value"), "text label\n  content Text\n  fontSize 28\n  color #FFFFFF\nend\n"},
    {WidgetIcon::Dialogue, trn("Dialogue text"), trn("Text that appears letter by letter, with a part that shakes"),
     "text line\n  size 720 hug\n  content I heard something. <wait:0.4><1>Behind you!</1>\n  fontSize 28\n  color #FFFFFF\n  typewriter 30 pause 0.25\n"
     "  typedAction lineShown\n  span 1 color #FF6A5A effect shake\nend\n"},
    {WidgetIcon::Image, trn("Image"), trn("A picture from assets (set src to a PNG path)"), "image image\n  size 96 96\nend\n"},
    {WidgetIcon::Button, trn("Button"), trn("A button that sends an action when pressed"),
     "frame button\n  size 280 60\n  layout row\n  justify center\n  align center\n  fill #3B6FE0\n  radius 10\n  button confirm\n"
     "  on hover fill #5585F0\n  on pressed fill #2C58B8\n  on focus stroke 3 #FFFFFF\n  text buttonLabel\n    content Button\n    fontSize 26\n"
     "    color #FFFFFF\n  end\nend\n"},
    {WidgetIcon::Toggle, trn("Toggle"), trn("An on/off switch for a bool field"),
     "frame toggleRow\n  size hug hug\n  layout row\n  align center\n  gap 14\n  frame toggle\n    size 64 32\n    radius 16\n    fill #FFFFFF26\n"
     "    toggle enabled\n    on checked fill #3B6FE0\n    frame knobOff\n      pos 4 4\n      size 24 24\n      radius 12\n      fill #FFFFFF\n"
     "      visible !enabled\n    end\n    frame knobOn\n      pos 36 4\n      size 24 24\n      radius 12\n      fill #FFFFFF\n      visible enabled\n"
     "    end\n  end\n  text toggleLabel\n    content Option\n    fontSize 24\n    color #FFFFFF\n  end\nend\n"},
    {WidgetIcon::Slider, trn("Slider"), trn("Drag to set a float field between a minimum and a maximum"),
     "frame slider\n  size 320 28\n  radius 14\n  fill #FFFFFF26\n  clip\n  slider value01 0 1 0.01\n  on hover stroke 2 #FFFFFF40\n"
     "  frame sliderFill\n    size fill fill\n    widthRatio value01\n    radius 14\n    fill #3B6FE0\n  end\n"
     "  frame sliderThumb\n    size 28 28\n    radius 14\n    fill #FFFFFF\n    thumb\n  end\nend\n"},
    {WidgetIcon::Progress, trn("Progress bar"), trn("A bar filled by a float field from 0 to 1 (health, loading)"),
     "frame progress\n  size 320 20\n  radius 10\n  fill #FFFFFF1A\n  clip\n  frame progressFill\n    size fill fill\n    widthRatio progress\n"
     "    radius 10\n    fill #4CC38A\n  end\nend\n"},
    {WidgetIcon::Input, trn("Text input"), trn("A box the player types into (a string field)"),
     "frame inputBox\n  size 360 52\n  layout row\n  align center\n  padding 0 16\n  fill #00000055\n  stroke 1 #FFFFFF33\n  radius 10\n"
     "  text input\n    size fill hug\n    textInput text\n    maxLength 32\n    fontSize 24\n    color #FFFFFF\n    maxLines 1\n  end\nend\n"},
    {WidgetIcon::List, trn("List"), trn("Repeats its first child for every element of a list field"),
     "frame list\n  size 420 hug\n  layout column\n  gap 6\n  list items\n  frame row\n    size fill 48\n    layout row\n    align center\n"
     "    padding 0 14\n    radius 8\n    fill #FFFFFF0A\n    text rowName\n      content {name}\n      fontSize 22\n      color #FFFFFF\n    end\n  end\nend\n"},
    {WidgetIcon::Ring, trn("Cooldown ring"), trn("A ring that closes with a float field from 0 to 1"),
     "frame cooldown\n  size 96 96\n  radius 48\n  fill #00000066\n  frame ring\n    size 96 96\n    radius 48\n    stroke 8 #FFFFFF\n    sweepField cooldown\n  end\nend\n"},
    {WidgetIcon::Portrait, trn("Round picture"), trn("A picture cut to a circle (portrait, minimap)"),
     "frame portrait\n  size 128 128\n  radius 64\n  clip round\n  fill #00000055\n  image portraitImage\n    size fill fill\n  end\nend\n"},
    {WidgetIcon::Slots, trn("Item slots"), trn("A row of slots; what is in one can be dragged to another. Game code moves the item when the action arrives"),
     "frame slots\n  size hug hug\n  layout row\n  gap 10\n  list slots\n  frame slot\n    size 84 84\n    radius 10\n    fill #00000066\n    stroke 2 #FFFFFF33\n"
     "    drag item full\n    drop item moveItem\n    on dragged opacity 0.4\n    on drop stroke 3 #FFFFFF\n    image slotIcon\n      size fill fill\n      src {icon}\n"
     "      visible full\n    end\n  end\nend\n"},
    {WidgetIcon::Tooltip, trn("Tooltip"), trn("A box that shows by the mouse. Name it in a node's Tooltip setting"),
     "frame tooltip\n  size hug hug\n  layout column\n  padding 8 14\n  radius 6\n  fill #101114F2\n  text tooltipText\n    content {tooltip}\n    fontSize 20\n"
     "    color #FFFFFF\n  end\nend\n"},
    {WidgetIcon::Particles, trn("Confetti"), trn("Pieces that shoot up and fall when the screen shows"),
     "frame confetti\n  size 320 24\n  particleBurst 120\n  particles 0 2.5\n  particleSpeed 200 560\n  particleDirection 0 90\n  particleGravity 0 520\n"
     "  particleSize 18 10\n  particleSpin -360 360\n  particleColor #FFD24D #FF4D6D00\nend\n"},
    {WidgetIcon::Particles, trn("Sparkles"), trn("Small lights that drift and fade over a box, such as a rare item"),
     "frame sparkles\n  size 240 240\n  particles 14 1.2 2\n  particleSpeed 10 30\n  particleSize 10 0\n  particleColor #FFF4C2 #FFD24D00\nend\n"},
    {WidgetIcon::Key, trn("Key prompt"), trn("The key or button of an input action, for the device in use"),
     "text prompt\n  content <action:ui.confirm> Confirm\n  fontSize 26\n  color #FFFFFF\nend\n"},
    {WidgetIcon::Scroll, trn("Scroll area"), trn("Clips its content and scrolls it with the wheel or the gamepad"),
     "frame scrollBox\n  size 420 300\n  frame scrollArea\n    size 420 300\n    scroll\n    frame content\n      size fill hug\n      layout column\n      gap 8\n    end\n  end\n"
     "  frame scrollBar\n    pos 412 0\n    size 8 300\n    radius 4\n    fill #FFFFFF14\n    frame scrollThumb\n      size 8 40\n      radius 4\n      fill #FFFFFF66\n      thumb scrollArea\n    end\n  end\nend\n"},
    {WidgetIcon::Tabs, trn("Tabs"), trn("Buttons of which one is chosen, and a page for each"),
     "frame tabs\n  size 640 hug\n  layout column\n  gap 12\n  frame tabBar\n    size fill hug\n    layout row\n    gap 8\n"
     "    frame tab0\n      size 140 48\n      layout row\n      justify center\n      align center\n      radius 8\n"
     "      fill #FFFFFF1F\n      radio tab 0\n      on checked fill #3B6FE0\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text tab0Label\n        content Tab 1\n        fontSize 24\n        color #FFFFFF\n"
     "      end\n    end\n    frame tab1\n      size 140 48\n      layout row\n      justify center\n      align center\n"
     "      radius 8\n      fill #FFFFFF1F\n      radio tab 1\n      on checked fill #3B6FE0\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text tab1Label\n        content Tab 2\n        fontSize 24\n        color #FFFFFF\n"
     "      end\n    end\n  end\n  frame page0\n    size fill 240\n    visible {tab} == 0\n    radius 10\n    fill #00000055\n"
     "    text page0Label\n      pos 20 20\n      content Page 1\n      fontSize 24\n      color #FFFFFF\n    end\n  end\n"
     "  frame page1\n    size fill 240\n    visible {tab} == 1\n    radius 10\n    fill #00000055\n    text page1Label\n"
     "      pos 20 20\n      content Page 2\n      fontSize 24\n      color #FFFFFF\n    end\n  end\nend\n"},
    {WidgetIcon::DropDown, trn("Drop-down list"), trn("Opens a list of a field's elements under it; the row pressed is written to an int field"),
     "frame dropDown\n  size 320 52\n  frame dropDownBox\n    size fill fill\n    layout row\n    align center\n"
     "    justify space-between\n    padding 0 16\n    radius 8\n    fill #FFFFFF1F\n    opens dropDownList\n"
     "    on hover fill #FFFFFF33\n    on checked fill #3B6FE0\n    on focus stroke 3 #FFFFFF\n    text dropDownText\n"
     "      content {choiceName}\n      fontSize 24\n      color #FFFFFF\n    end\n  end\n  frame dropDownList\n    size fill 240\n"
     "    radius 8\n    fill #1B2130F7\n    scroll\n    frame dropDownRows\n      size fill hug\n      layout column\n"
     "      padding 6\n      list choices\n      frame dropDownRow\n        size fill 44\n        layout row\n"
     "        align center\n        padding 0 12\n        radius 6\n        radio choice row\n        closes\n"
     "        on hover fill #FFFFFF26\n        on checked fill #3B6FE0\n        text dropDownRowText\n          content {name}\n"
     "          fontSize 22\n          color #FFFFFF\n        end\n      end\n    end\n  end\nend\n"},
    {WidgetIcon::Dialog, trn("Dialog"), trn("A box in the middle that holds everything else back until it is answered"),
     "frame askBox\n  size 280 60\n  layout row\n  justify center\n  align center\n  radius 10\n  fill #3B6FE0\n"
     "  opens dialog center\n  text askLabel\n    content Quit\n    fontSize 26\n    color #FFFFFF\n  end\n  frame dialog\n"
     "    absolute\n    size 520 hug\n    layout column\n    gap 24\n    padding 32\n    radius 14\n    fill #1B2130\n"
     "    modal #000000A0\n    transition 0.15 easeOut\n    on show opacity 0\n    on hide opacity 0\n    text dialogText\n"
     "      size fill hug\n      content Are you sure?\n      fontSize 28\n      color #FFFFFF\n    end\n    frame dialogButtons\n"
     "      size fill hug\n      layout row\n      justify end\n      gap 12\n      frame no\n        size 140 52\n"
     "        layout row\n        justify center\n        align center\n        radius 8\n        fill #FFFFFF1F\n        closes\n"
     "        on hover fill #FFFFFF33\n        on focus stroke 3 #FFFFFF\n        text noLabel\n          content No\n"
     "          fontSize 24\n          color #FFFFFF\n        end\n      end\n      frame yes\n        size 140 52\n"
     "        layout row\n        justify center\n        align center\n        radius 8\n        fill #FFFFFF1F\n"
     "        button confirm\n        closes\n        on hover fill #FFFFFF33\n        on focus stroke 3 #FFFFFF\n"
     "        text yesLabel\n          content Yes\n          fontSize 24\n          color #FFFFFF\n        end\n      end\n"
     "    end\n  end\nend\n"},
    {WidgetIcon::Stepper, trn("Stepper"), trn("A number with a button on each side"),
     "frame stepper\n  size hug hug\n  layout row\n  align center\n  gap 12\n  frame less\n    size 52 52\n    layout row\n"
     "    justify center\n    align center\n    radius 8\n    fill #FFFFFF1F\n    step count -1 0 10\n    repeat\n"
     "    on hover fill #FFFFFF33\n    on focus stroke 3 #FFFFFF\n    text lessLabel\n      content -\n      fontSize 24\n"
     "      color #FFFFFF\n    end\n  end\n  text stepperValue\n    size 72 hug\n    content {count}\n    fontSize 28\n"
     "    textAlign center\n    color #FFFFFF\n  end\n  frame more\n    size 52 52\n    layout row\n    justify center\n"
     "    align center\n    radius 8\n    fill #FFFFFF1F\n    step count 1 0 10\n    repeat\n    on hover fill #FFFFFF33\n"
     "    on focus stroke 3 #FFFFFF\n    text moreLabel\n      content +\n      fontSize 24\n      color #FFFFFF\n    end\n  end\n"
     "end\n"},
    {WidgetIcon::Radial, trn("Radial menu"), trn("Choices in a circle: the pointer or the stick picks by direction"),
     "frame radialMenu\n  size 480 480\n  layout radial 180\n  radialPick\n  frame choice1\n    size 96 96\n    layout row\n"
     "    justify center\n    align center\n    radius 8\n    fill #FFFFFF1F\n    button choose1\n    radius 48\n"
     "    on hover fill #FFFFFF33\n    on focus stroke 3 #FFFFFF\n    text choice1Label\n      content 1\n      fontSize 24\n"
     "      color #FFFFFF\n    end\n  end\n  frame choice2\n    size 96 96\n    layout row\n    justify center\n    align center\n"
     "    radius 8\n    fill #FFFFFF1F\n    button choose2\n    radius 48\n    on hover fill #FFFFFF33\n"
     "    on focus stroke 3 #FFFFFF\n    text choice2Label\n      content 2\n      fontSize 24\n      color #FFFFFF\n    end\n"
     "  end\n  frame choice3\n    size 96 96\n    layout row\n    justify center\n    align center\n    radius 8\n"
     "    fill #FFFFFF1F\n    button choose3\n    radius 48\n    on hover fill #FFFFFF33\n    on focus stroke 3 #FFFFFF\n"
     "    text choice3Label\n      content 3\n      fontSize 24\n      color #FFFFFF\n    end\n  end\n  frame choice4\n"
     "    size 96 96\n    layout row\n    justify center\n    align center\n    radius 8\n    fill #FFFFFF1F\n    button choose4\n"
     "    radius 48\n    on hover fill #FFFFFF33\n    on focus stroke 3 #FFFFFF\n    text choice4Label\n      content 4\n"
     "      fontSize 24\n      color #FFFFFF\n    end\n  end\n  frame choice5\n    size 96 96\n    layout row\n    justify center\n"
     "    align center\n    radius 8\n    fill #FFFFFF1F\n    button choose5\n    radius 48\n    on hover fill #FFFFFF33\n"
     "    on focus stroke 3 #FFFFFF\n    text choice5Label\n      content 5\n      fontSize 24\n      color #FFFFFF\n    end\n"
     "  end\n  frame choice6\n    size 96 96\n    layout row\n    justify center\n    align center\n    radius 8\n"
     "    fill #FFFFFF1F\n    button choose6\n    radius 48\n    on hover fill #FFFFFF33\n    on focus stroke 3 #FFFFFF\n"
     "    text choice6Label\n      content 6\n      fontSize 24\n      color #FFFFFF\n    end\n  end\nend\n"},
    {WidgetIcon::Portrait, trn("Minimap"), trn("A round map around the player that turns with them; every marker lies where it is in the world"),
     "frame minimap\n  size 240 240\n  radius 120\n  clip round\n  fill #101820CC\n  layout map playerX playerY mapUnits turn mapTurn\n  image ground\n    mapAt 0 0\n    mapSize 1000 1000\n    opacity 0.6\n  end\n"
     "  frame markers\n    size 240 240\n    layout map playerX playerY mapUnits turn mapTurn\n    list markers\n    frame marker\n      size 12 12\n      radius 6\n      fill #E05050\n      mapAt x y edgeCircle\n    end\n  end\n"
     "  frame me\n    pos 113 113\n    size 14 14\n    radius 7\n    fill #FFFFFF\n  end\nend\n"},
    {WidgetIcon::List, trn("Tree"), trn("Rows with their depth in a field; a row with deeper rows after it folds them away"),
     "frame tree\n  size 420 hug\n  layout column\n  gap 2\n  list nodes\n  foldBy depth\n  rowKey id\n  frame treeRow\n    size fill 40\n    layout row\n    gap 6\n    align center\n    indent depth 24\n    padding 0 8\n    radius 6\n    button node.select\n    on hover fill #FFFFFF1A\n"
     "    frame treeArrow\n      size 24 24\n      folds\n      frame treeMark\n        size 24 24\n        shape path 24 24 M8 6L16 12L8 18Z\n        fill #FFFFFFCC\n        turn 90\n        visible {row.parent}\n        when {row.folded} turn 0\n        transition transform 0.12 easeOut\n      end\n    end\n"
     "    text treeName\n      content {name}\n      fontSize 22\n      color #FFFFFF\n    end\n  end\nend\n"},
    {WidgetIcon::Grid, trn("Table"), trn("Columns that are as wide as their widest cell, until the player drags the line beside a heading"),
     "frame table\n  size hug hug\n  layout column\n  frame tableHead\n    size hug 40\n    layout row\n    align center\n    text headName\n      size hug 28\n      sameWidth tableName\n      wrap none\n      overflow ellipsis\n      content Name\n      fontSize 20\n      color #FFFFFF99\n    end\n"
     "    frame gripName\n      size 16 40\n      resizes tableName 60 600\n      frame gripLine\n        pos 7 8\n        size 2 24\n        fill #FFFFFF33\n      end\n    end\n    text headScore\n      size hug 28\n      sameWidth tableScore\n      content Score\n      fontSize 20\n      color #FFFFFF99\n    end\n  end\n"
     "  frame tableRows\n    size hug hug\n    layout column\n    list rows\n    frame tableRow\n      size hug 36\n      layout row\n      gap 16\n      align center\n      text cellName\n        size hug 28\n        sameWidth tableName\n        wrap none\n        overflow ellipsis\n        content {name}\n        fontSize 22\n        color #FFFFFF\n      end\n"
     "      text cellScore\n        size hug 28\n        sameWidth tableScore\n        content {score:n0}\n        fontSize 22\n        color #FFFFFF\n      end\n    end\n  end\nend\n"},
    {WidgetIcon::Color, trn("Color picker"), trn("Saturation and brightness in a box, the hue on a slider (float fields)"),
     "frame picker\n  size hug hug\n  layout column\n  gap 14\n  frame shadeBox\n    size 320 240\n"
     "    pad saturation brightness01\n    padRange 0 1 1 0\n    fillHsv hue 1 1\n    frame toWhite\n      size fill fill\n"
     "      fill linear 0 0 1 0 #FFFFFFFF #FFFFFF00\n    end\n    frame toBlack\n      size fill fill\n"
     "      fill linear 0 0 0 1 #00000000 #000000FF\n    end\n    frame shadeThumb\n      size 20 20\n      radius 10\n"
     "      stroke 3 #FFFFFF\n      fillHsv hue saturation brightness01\n      thumb\n    end\n  end\n  frame hueBar\n"
     "    size 320 24\n    slider hue 0 360 1\n    layout row\n    frame hue0\n      size 53.4 fill\n"
     "      fill linear 0 0 1 0 #FF0000 #FFFF00\n    end\n    frame hue1\n      size 53.4 fill\n"
     "      fill linear 0 0 1 0 #FFFF00 #00FF00\n    end\n    frame hue2\n      size 53.4 fill\n"
     "      fill linear 0 0 1 0 #00FF00 #00FFFF\n    end\n    frame hue3\n      size 53.4 fill\n"
     "      fill linear 0 0 1 0 #00FFFF #0000FF\n    end\n    frame hue4\n      size 53.4 fill\n"
     "      fill linear 0 0 1 0 #0000FF #FF00FF\n    end\n    frame hue5\n      size 53.4 fill\n"
     "      fill linear 0 0 1 0 #FF00FF #FF0000\n    end\n    frame hueThumb\n      absolute\n      size 10 24\n"
     "      stroke 3 #FFFFFF\n      thumb\n    end\n  end\nend\n"},
    {WidgetIcon::Menu, trn("Context menu"), trn("A box whose right button opens a menu at the pointer"),
     "frame menuArea\n  size 420 240\n  radius 10\n  fill #00000055\n  opens contextMenu pointer alt\n  frame contextMenu\n"
     "    size 240 hug\n    layout column\n    padding 6\n    radius 8\n    fill #1B2130F7\n    frame menuUse\n      size 228 44\n"
     "      layout row\n      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      button useItem\n"
     "      closes all\n      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text menuUseLabel\n"
     "        content Use\n        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame menuDrop\n      size 228 44\n"
     "      layout row\n      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      button dropItem\n"
     "      closes all\n      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text menuDropLabel\n"
     "        content Drop\n        fontSize 24\n        color #FFFFFF\n      end\n    end\n  end\nend\n"},
    {WidgetIcon::Pages, trn("Pages"), trn("Pages that are swiped sideways, with a dot for each"),
     "frame pages\n  size 640 hug\n  layout column\n  align center\n  gap 12\n  frame pagesArea\n    size 640 300\n"
     "    scroll horizontal\n    scrollSnap pages\n    pageField page\n    frame pagesRow\n      size hug fill\n      layout row\n"
     "      frame sheet0\n        size 640 300\n        radius 12\n        fill #FFFFFF14\n      end\n      frame sheet1\n"
     "        size 640 300\n        radius 12\n        fill #FFFFFF1F\n      end\n      frame sheet2\n        size 640 300\n"
     "        radius 12\n        fill #FFFFFF2A\n      end\n    end\n  end\n  frame dots\n    size hug hug\n    layout row\n"
     "    gap 10\n    frame dot0\n      size 14 14\n      radius 7\n      fill #FFFFFF55\n      radio page 0\n"
     "      on checked fill #FFFFFF\n    end\n    frame dot1\n      size 14 14\n      radius 7\n      fill #FFFFFF55\n"
     "      radio page 1\n      on checked fill #FFFFFF\n    end\n    frame dot2\n      size 14 14\n      radius 7\n"
     "      fill #FFFFFF55\n      radio page 2\n      on checked fill #FFFFFF\n    end\n  end\nend\n"},
    {WidgetIcon::Keyboard, trn("On-screen keyboard"), trn("Types into the text input in use, for a gamepad or a touch screen"),
     "frame keyboard\n  size hug hug\n  layout column\n  align center\n  gap 6\n  padding 12\n  radius 12\n  fill #101114F2\n"
     "  frame keys0\n    size hug hug\n    layout row\n    gap 6\n    frame key1\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 1\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key1Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key2\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 2\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key2Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key3\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 3\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key3Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key4\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 4\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key4Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key5\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 5\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key5Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key6\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 6\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key6Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key7\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 7\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key7Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key8\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 8\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key8Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key9\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 9\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key9Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame key0\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey 0\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text key0Label\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n  end\n  frame keys1\n    size hug hug\n    layout row\n"
     "    gap 6\n    frame keyQ\n      size 52 52\n      layout row\n      justify center\n      align center\n      radius 8\n"
     "      fill #FFFFFF1F\n      typeKey q\n      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyQLabel\n"
     "        content {typeKey}\n        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyW\n      size 52 52\n"
     "      layout row\n      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey w\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyWLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyE\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey e\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyELabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyR\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey r\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyRLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyT\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey t\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyTLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyY\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey y\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyYLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyU\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey u\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyULabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyI\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey i\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyILabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyO\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey o\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyOLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyP\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey p\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyPLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n  end\n  frame keys2\n    size hug hug\n    layout row\n"
     "    gap 6\n    frame keyA\n      size 52 52\n      layout row\n      justify center\n      align center\n      radius 8\n"
     "      fill #FFFFFF1F\n      typeKey a\n      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyALabel\n"
     "        content {typeKey}\n        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyS\n      size 52 52\n"
     "      layout row\n      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey s\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keySLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyD\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey d\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyDLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyF\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey f\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyFLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyG\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey g\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyGLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyH\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey h\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyHLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyJ\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey j\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyJLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyK\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey k\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyKLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n    frame keyL\n      size 52 52\n      layout row\n"
     "      justify center\n      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey l\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyLLabel\n        content {typeKey}\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n  end\n  frame keys3\n    size hug hug\n    layout row\n"
     "    gap 6\n    frame keyShift\n      size 92 52\n      layout row\n      justify center\n      align center\n      radius 8\n"
     "      fill #FFFFFF1F\n      typeKey shift\n      on checked fill #3B6FE0\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyShiftLabel\n        content Shift\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyZ\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey z\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyZLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyX\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey x\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyXLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyC\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey c\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyCLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyV\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey v\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyVLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyB\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey b\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyBLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyN\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey n\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyNLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyM\n      size 52 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey m\n      on hover fill #FFFFFF33\n"
     "      on focus stroke 3 #FFFFFF\n      text keyMLabel\n        content {typeKey}\n        fontSize 24\n"
     "        color #FFFFFF\n      end\n    end\n    frame keyBack\n      size 92 52\n      layout row\n      justify center\n"
     "      align center\n      radius 8\n      fill #FFFFFF1F\n      typeKey backspace\n      repeat\n"
     "      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n      text keyBackLabel\n        content Del\n"
     "        fontSize 24\n        color #FFFFFF\n      end\n    end\n  end\n  frame keys4\n    size hug hug\n    layout row\n"
     "    gap 6\n    frame keySpace\n      size 320 52\n      layout row\n      justify center\n      align center\n"
     "      radius 8\n      fill #FFFFFF1F\n      typeKey space\n      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n"
     "      text keySpaceLabel\n        content Space\n        fontSize 24\n        color #FFFFFF\n      end\n    end\n"
     "    frame keyEnter\n      size 140 52\n      layout row\n      justify center\n      align center\n      radius 8\n"
     "      fill #FFFFFF1F\n      typeKey enter\n      on hover fill #FFFFFF33\n      on focus stroke 3 #FFFFFF\n"
     "      text keyEnterLabel\n        content Enter\n        fontSize 24\n        color #FFFFFF\n      end\n    end\n  end\nend\n"},
};


// Property values (Inspector, Values, Preview)
inline constexpr const char* kJustify[] = {"start", "center", "end", "space-between", "space-around", "space-evenly"};
inline constexpr const char* kAlign[] = {"start", "center", "end", "stretch"};
inline constexpr const char* kTextAlign[] = {"left", "center", "right", "justify"};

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

// A picture as a texture (the caller destroys it)
inline SDL_Texture* textureOf(SDL_Renderer* renderer, const Canvas& picture) {
    SDL_Texture* t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, static_cast<int>(picture.width), static_cast<int>(picture.height));
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, picture.pixels.data(), static_cast<int>(picture.width * 4));
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}
inline ImTextureID imageOf(SDL_Texture* t) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(t)); }

inline std::string decimal(float v) { // at most two places, "12.5"
    std::string s = mkkit::format("%.2f", v);
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}
inline std::string wholePair(float x, float y) { return std::to_string(std::lround(x)) + " " + std::to_string(std::lround(y)); }

// The game's languages: assets/strings/<language>.txt without editor.<language>.txt (the names of the game's fields in the editor)
// "modules/screens/ui/title.ui" gives "ui/title.ui", where the project's own copy of it goes; any other path is itself
inline std::string ownPath(const std::string& file) {
    const size_t slash = file.rfind("modules/", 0) == 0 ? file.find('/', 8) : std::string::npos;
    return slash == std::string::npos ? file : file.substr(slash + 1);
}
inline std::string shownPath(const std::string& file) { return ownPath(file) == file ? "assets/" + file : file.substr(0, file.find('/', 8)) + "/assets/" + ownPath(file); }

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
