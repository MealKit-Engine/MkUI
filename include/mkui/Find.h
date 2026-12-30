#pragma once

#include "mkui/Types.h"

#include <cstddef>
#include <string>
#include <vector>

// Find and replace in the text of a .ui file, a line at a time.
namespace mkui {

struct FindOptions {
    std::string text;
    bool matchCase = false; // else A to Z counts as a to z
    bool wholeWord = false; // "ink" isn't in "inkwell", "ink2" or "$my_ink"
    std::string property;   // only in lines of this property ("fill", also "on hover fill"); a node's kind ("frame") is one too. Empty: everywhere
};

struct FindHit {
    u32 line = 0;             // from 1
    size_t at = 0, length = 0; // in the whole text
    std::string shown;        // the line, trimmed
    size_t shownAt = 0;       // where it is in shown
};

std::vector<FindHit> findText(const std::string& text, const FindOptions& options);
// Puts with in place of the hits of findText (picked: only those with true; empty: all). done: how many. with has no line breaks
std::string replaceText(const std::string& text, const FindOptions& options, const std::string& with, const std::vector<bool>& picked = {}, u32* done = nullptr);

} // namespace mkui
