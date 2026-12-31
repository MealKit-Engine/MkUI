#pragma once

#include "mkui/Source.h"

#include <string>
#include <vector>

// The look of a node apart from its place, its texts and what it does: fills, borders, corners, shadows, letters, transitions, also those
// of its states ("on hover fill") and the styles that have such lines.
namespace mkui {

struct Document;
struct Theme;

bool isLookLine(const std::string& line);

// Gives the nodes at paths the look of `from` in place of theirs. blocks: the styles and animations of from's own file (parseCopied), added when
// this file and the theme don't have them. Between a text and another kind of node only what both have goes over (opacity, shadow ...).
// doc: what parseDocument read of source. Gives how many nodes changed
u32 pasteLook(Source& source, const std::vector<SourcePath>& paths, const SourceNode& from, const std::vector<SourceItem>& blocks, const Document& doc,
              const Theme* theme);

} // namespace mkui
