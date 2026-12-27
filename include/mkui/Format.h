#pragma once

#include "mkui/Types.h"

#include <cstddef>
#include <string>

// The version of the .ui format ("@format ui <N>" after a file's comment header; a file without the line is version 1), and how older
// files are read. Adding lines to the format doesn't change the number. A change that gives an old line another meaning does:
//   1. raise kUiFormat and add a FormatStep to kSteps in src/Format.cpp that rewrites the text of the version before
//   2. keep a file of the old version in the tests with what it must read as
// The runtime then reads files of every older version (they are rewritten in memory), the Designer opens them as the new version and
// "MkUI --convert" rewrites the files of a project.
namespace mkui {

inline constexpr u32 kUiFormat = 1;

// Rewrites the text of a file (a screen, a component or the theme) of version `from` as version from + 1. The "@format" line isn't its
// business. It should keep a line a line where it can: messages about an old file count the lines after the change
struct FormatStep {
    u32 from;
    void (*change)(std::string& text);
};

enum class FormatRead : u8 {
    Current,  // nothing to do
    Upgraded, // text is of the version asked for now
    Newer,    // from a newer program: left as it is, unknown lines are skipped
    NotUi,    // a file of another kind: left as it is
    NoWay,    // a step is missing: left as it is
};

u32 uiFormatOf(const std::string& text); // 0: a file of another kind
std::string uiFormatLine();              // "@format ui <kUiFormat>"

// For tools that write the file again: the text and its "@format" line. Comments, line ends and everything the steps don't touch stay
FormatRead upgradeUi(std::string& text);
FormatRead upgradeUi(std::string& text, const FormatStep* steps, size_t count, u32 to);

// For reading: only the steps, so the line numbers stay
FormatRead readAsCurrent(std::string& text);

} // namespace mkui
