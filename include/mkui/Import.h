#pragma once

#include "mkui/Source.h"
#include "mkui/Vector.h"

#include <string>
#include <string_view>
#include <vector>

// Drawings of other programs as nodes that can be edited: an SVG file, and what Figma's REST API gives for a file or some of its nodes
// (GET /v1/files/<key>?geometry=paths, saved as .json). Nothing is fetched here.
namespace mkui {

struct ImportedNode {
    SourceNode node; // a frame with everything in it
    f32 width = 0, height = 0;
};
// The whole drawing as one frame, a frame inside for each of its shapes. false: not an SVG file, or nothing in it can be drawn.
// notes: what looks different ("text", "filter")
bool importSvg(std::string_view svg, const std::string& name, ImportedNode& out, std::vector<std::string>* notes = nullptr);
// Every frame on the pages, or the node itself when the file is one. Auto layout, constraints, texts, gradients, shadows and shapes come along,
// pictures don't: their frames are gray
bool importFigma(std::string_view json, std::vector<ImportedNode>& out, std::vector<std::string>* notes = nullptr);
// The text of a screen (or component) whose board is that frame
std::string screenText(const ImportedNode& frame, const std::string& name);

} // namespace mkui
