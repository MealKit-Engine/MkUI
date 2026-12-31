// Broken drawings, Figma files, flow maps, copied nodes and old screens: nothing may crash or hang. UiFuzz.cpp does the screens and their runtime.
// Options in mkcontract/Fuzz.h
#include "mkui/Document.h"
#include "mkui/Flow.h"
#include "mkui/Format.h"
#include "mkui/Import.h"
#include "mkui/Vector.h"

#include <mkcontract/Fuzz.h>

#include <cstdio>
#include <cstdlib>

using namespace mkui;

namespace {

void must(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "wrong: %s\n", what);
    std::abort();
}

void svg(std::string_view in) {
    VectorImage image;
    std::vector<std::string> notes;
    if (parseSvg(in, image, &notes)) {
        std::vector<u8> pixels;
        drawVector(image, 24, 24, pixels);
    }
    ImportedNode node;
    if (importSvg(in, "a", node, &notes)) screenText(node, "a");
}

void path(std::string_view in) {
    VectorPath read, again;
    if (!parsePathData(in, read)) return;
    must(parsePathData(writePathData(read), again), "a written path can't be read");
    f32 box[4];
    tightBounds(read, box);
}

void figma(std::string_view in) {
    std::vector<ImportedNode> nodes;
    std::vector<std::string> notes;
    if (!importFigma(in, nodes, &notes)) return;
    for (const ImportedNode& node : nodes) screenText(node, "a");
}

void flow(std::string_view in) {
    const Flow read = parseFlow(in);
    const std::string text = writeFlow(read);
    must(writeFlow(parseFlow(text)) == text, "a written flow map reads as another one");
    const std::vector<std::string> screens = {"ui/title.ui", "ui/play.ui"};
    flowPlaces(read, screens, 100, 100), unreachedScreens(read, screens);
}

void old(std::string_view in) {
    std::string text(in);
    upgradeUi(text);
}

} // namespace

std::vector<mkcontract::fuzz::Target> mkcontract::fuzz::targets() {
    return {{"svg", svg, {R"svg(<?xml version="1.0"?><svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><defs><linearGradient id="g" x1="0" x2="1"><stop offset="0" stop-color="#f00"/><stop offset="100%" stop-color="rgb(0,0,255)" stop-opacity=".5"/></linearGradient><path id="p" d="M1 1h4v4z"/></defs><g transform="translate(2 3) rotate(30) scale(.5)" fill="url(#g)" stroke="black" stroke-width="2" stroke-dasharray="3 1"><path d="M0 0L10 0A5 5 0 0 1 20 10Q3 4 5 6T7 8C1 2 3 4 5 6S7 8 9 9Z"/><circle cx="5" cy="5" r="4"/><rect x="1" y="1" width="9" height="9" rx="2"/><polygon points="1,1 5,5 9,1"/><use href="#p" x="2"/><text>a</text></g></svg>)svg"}},
            {"path", path, {"M0 0 L10 0 A5 5 0 0 1 20 10 Z", "m1 1h4v4q1 2 3 4t5 6c1 2 3 4 5 6s1 2 3 4z"}},
            {"figma", figma, {R"json({"name":"f","document":{"type":"DOCUMENT","children":[{"type":"CANVAS","name":"Page","children":[{"type":"FRAME","name":"Title","absoluteBoundingBox":{"x":0,"y":0,"width":200,"height":100},"layoutMode":"VERTICAL","itemSpacing":4,"paddingLeft":2,"cornerRadius":3,"fills":[{"type":"GRADIENT_LINEAR","gradientHandlePositions":[{"x":0,"y":0},{"x":1,"y":0},{"x":0,"y":1}],"gradientStops":[{"position":0,"color":{"r":1,"g":0,"b":0,"a":1}},{"position":1,"color":{"r":0,"g":0,"b":1,"a":1}}]}],"effects":[{"type":"DROP_SHADOW","radius":4,"offset":{"x":1,"y":2},"color":{"r":0,"g":0,"b":0,"a":1}}],"children":[{"type":"TEXT","name":"t","characters":"Hello\u00e9","style":{"fontSize":12,"textAlignHorizontal":"CENTER"},"absoluteBoundingBox":{"x":5,"y":5,"width":50,"height":10},"constraints":{"vertical":"TOP","horizontal":"LEFT_RIGHT"}},{"type":"VECTOR","name":"v","fillGeometry":[{"path":"M0 0L5 5Z","windingRule":"NONZERO"}],"absoluteBoundingBox":{"x":5,"y":5,"width":5,"height":5}}]}]}]}})json"}},
            {"flow", flow, {"# map\n@format ui-flow 1\nstart ui/title.ui\ngo ui/title.ui play ui/play.ui\nat ui/title.ui 10 20\n"}},
            {"old", old, {"@format ui 1\nboard Title 100 100\n  text a\n    text Hi\n  end\nend\n", "@format ui 0\nboard Title 1 1\nend\n"}}};
}

MKCONTRACT_FUZZ_MAIN
