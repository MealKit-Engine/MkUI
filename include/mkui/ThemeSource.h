#pragma once

#include "mkui/Types.h"

#include <string>
#include <vector>

// Editing assets/ui/theme.ui and finding where its names are used (what the Designer's Theme panel and --theme-check use).
// The functions change the text itself and only the lines they are about: comments, order and spacing stay. A line is given
// by its number (from 1), as themeEntries gives it; reading the entries again after a change gives the new numbers.
namespace mkui {

enum class ThemeKind : u8 { Color, Number, Paint, Shadow, Font, Image, Style };
inline constexpr const char* kThemeKindNames[] = {"color", "number", "paint", "shadow", "font", "image", "style"}; // the word in the file

struct ThemeEntry {
    ThemeKind kind = ThemeKind::Color;
    std::string name;
    std::string value;             // what follows the name ("#10141CCC", "0 4 12 0 $ink"); empty for a style
    u32 line = 0;                  // of "color <name> ..." or "style <name>"
    std::vector<std::string> body; // a style's lines, comments and blank ones too
};
// In file order. "map" lines and "animate" blocks aren't entries. A shadow with several layers is several entries of one name
std::vector<ThemeEntry> themeEntries(const std::string& text);
bool validThemeName(const std::string& name); // letters, digits, _ - .
// The name can't be given to a new entry of that kind: styles have names of their own, everything written $name shares one set
bool themeNameTaken(const std::vector<ThemeEntry>& entries, ThemeKind kind, const std::string& name);

bool setThemeValue(std::string& text, u32 line, const std::string& value);
bool setThemeBody(std::string& text, u32 line, const std::vector<std::string>& body);
// After the last entry of its kind, else at the end of the file. Gives its line
u32 addThemeEntry(std::string& text, ThemeKind kind, const std::string& name, const std::string& value, const std::vector<std::string>& body = {});
bool removeThemeEntry(std::string& text, u32 line);

// One place a screen, a component or the theme itself names a theme entry: "$name", or a style's name on a "style" line
struct ThemeRef {
    ThemeKind kind = ThemeKind::Color; // Color also stands for a paint ("fill $name" can be either)
    bool any = false;                  // a component's "with"/"param" value: any kind written $name
    std::string name;
    u32 line = 0;
    size_t at = 0; // of the name in the text
};
// theme: the text is theme.ui itself. In other files a style of the file hides the theme's of the same name, so naming that one is no reference
std::vector<ThemeRef> themeRefs(const std::string& text, bool theme);
bool refersTo(const ThemeRef& ref, ThemeKind kind, const std::string& name);
// Writes the new name at every reference, in the theme's own text also where it is defined. Gives how many places changed
u32 renameThemeName(std::string& text, bool theme, ThemeKind kind, const std::string& name, const std::string& newName);

// A line of the theme itself that starts with these words ("sound press", "fonts zh-TW"): what follows them, and writing it. An empty value
// takes the line away; a new one goes after the last line with the same first word, else to the end
bool themeLine(const std::string& text, const std::string& key, std::string& value);
void setThemeLine(std::string& text, const std::string& key, const std::string& value);

} // namespace mkui
