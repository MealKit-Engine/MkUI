#pragma once

#include "mkui/Types.h"

#include <string>
#include <string_view>
#include <vector>

// Accessibility: what a screen says to a screen reader, and how colors look to color-blind eyes.
namespace mkui {

enum class AccessRole : u8 { None, Group, Text, Heading, Image, Button, Toggle, Slider, Choice, Radio, TextInput, List, ScrollArea, Stepper, Pad, Key, Link, Dialog, Progress, Count };
inline constexpr const char* kAccessRoleNames[] = {"none", "group", "text", "heading", "image", "button", "toggle", "slider", "choice", "radio", "textInput", "list", "scrollArea", "stepper", "pad", "key", "link", "dialog", "progress"};

struct AccessNode {
    u32 id = 0; // for System::perform; changes when lists change
    i32 parent = -1; // index in the same list
    AccessRole role = AccessRole::None;
    std::string name;  // of the node in the file
    std::string label; // "label", else the texts in it
    std::string hint;  // "hint", else its tooltip's text
    std::string value; // "value", else of a slider, an input, a choice, a bar
    f32 x = 0, y = 0, w = 0, h = 0; // pixels
    bool focusable = false, focused = false, disabled = false;
    bool checkable = false, checked = false;
    bool adjustable = false; // takes Increase and Decrease
    bool secret = false;     // a password: value is empty
    i32 row = -1, rows = 0;  // in a list: which of how many
};
enum class AccessAction : u8 { Focus, Press, Increase, Decrease, SetText };

struct Announcement {
    std::string text;
    bool now = false; // cuts off what is being said
};

// A text without its tags: "<1>Hi</1> <cap:E>" is "Hi E"
void appendPlainText(std::string& out, std::string_view text);

enum class ColorVision : u8 { Normal, Protanopia, Deuteranopia, Tritanopia, Grayscale };
inline constexpr const char* kColorVisionNames[] = {"normal", "protanopia", "deuteranopia", "tritanopia", "grayscale"};
u32 simulateColorVision(u32 color, ColorVision vision); // how such eyes see it (Machado and others, 2009)
u32 assistColorVision(u32 color, ColorVision vision);   // moves what such eyes can't tell into what they can

} // namespace mkui
