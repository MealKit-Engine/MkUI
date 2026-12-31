// HarfBuzz behind two calls, so that only Shaping.cpp sees it. Built without it (MKUI_HARFBUZZ off) nothing is shaped.
#pragma once

#include "mkui/Atlas.h"

#include <memory>
#include <vector>

namespace mkui {

bool shapingBuilt();
// data stays where it is as long as the shaper lives. offset: of the face in a collection
std::shared_ptr<void> openShaper(const u8* data, size_t size, int offset);
void shapeWith(void* shaper, const u32* codepoints, size_t count, std::vector<ShapedPiece>& out);

} // namespace mkui
