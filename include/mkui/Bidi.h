#pragma once

#include "mkui/Types.h"

#include <vector>

// Right-to-left text (Arabic, Hebrew) among left-to-right text: the order of Unicode's bidirectional algorithm (UAX #9) without its
// explicit embedding characters, and the joined forms of Arabic letters
namespace mkui {

bool isRightToLeft(u32 cp); // a letter of a right-to-left script
bool isArabicMark(u32 cp);  // vowel signs and points that stand on the letter before them (Arabic, Hebrew)

enum class TextDirection : u8 { Auto, LeftToRight, RightToLeft }; // Auto: that of the first letter

// The level of each character of one paragraph: odd ones run right to left. Returns the paragraph's own level (0 or 1)
u8 bidiLevels(const u32* text, size_t count, TextDirection direction, u8* levels);
// The order in which a line's characters are drawn from left to right: order[i] = first + the character's index in the line
void bidiOrder(const u8* levels, size_t count, u32 first, u32* order);
u32 mirrored(u32 cp); // ( for ) in right-to-left text; itself when it has no mirror

// The form a letter takes between its neighbors (0: no letter beside it). Letters that aren't Arabic stay
u32 joinedForm(u32 before, u32 cp, u32 after);
// Lam and alef written as one letter. joined: the letter before joins to it. 0: not such a pair
u32 lamAlef(u32 lam, u32 alef, bool joined);
bool joinsAfter(u32 cp); // the letter joins to the one after it

} // namespace mkui
