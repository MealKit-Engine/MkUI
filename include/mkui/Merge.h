#pragma once

#include "mkui/Types.h"

#include <string>
#include <vector>

// What differs between two versions of a .ui file (a screen, a component or the theme), and one file out of two people's versions. Both go by
// nodes and their properties, not by lines of text: a node is the same one by its name wherever it is in the tree, a renamed one by its
// content, and the order of two different properties doesn't matter.
namespace mkui {

struct UiChange {
    enum class Kind : u8 { Added, Removed, Moved, Renamed, Changed };
    Kind kind = Kind::Changed;
    std::string node;   // "frame go", "style title", "theme" for a line of the file itself
    std::string before; // the line, the parent (Moved) or the name (Renamed); empty: there was none
    std::string after;
    u32 line = 0;       // of the node, in the new text (Removed: in the old one)
};
std::vector<UiChange> diffUi(const std::string& before, const std::string& after);
std::string describe(const UiChange& change); // "~ frame go: fill #111111 -> #222222"

struct UiConflict {
    std::string node;
    std::string base, ours, theirs; // the lines; empty: not there. The merged text has ours
    std::string note;               // for a whole node: what happened on each side
};
struct UiMerge {
    std::string text;
    std::vector<UiConflict> conflicts;
    bool readable = true; // false: a text isn't a .ui file whose nodes open and close; text is ours then
};
// ours and theirs both began as base. notes: above the line of ours that stays, a comment with the other one ("# merge: theirs has ...")
UiMerge mergeUi(const std::string& base, const std::string& ours, const std::string& theirs, bool notes = false);

} // namespace mkui
