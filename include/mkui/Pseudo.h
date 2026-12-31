#pragma once

#include <string>

// Pseudo-localization: a text as a translation might turn out, to find what won't fit before there is one. ASCII letters become accented
// look-alikes, {fields} and <tags> stay, about 40% more characters stand at the end, and brackets show where the text was cut.
// For previews and checks: a host's text() gives it instead of the string table's (tools offer it as the language kPseudoLanguage).
namespace mkui {

inline constexpr const char* kPseudoLanguage = "pseudo";

void pseudoText(const std::string& in, std::string& out); // replaces out; not the same string as in

} // namespace mkui
