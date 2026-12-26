#pragma once

#include "mkui/Document.h"

#include <string>
#include <string_view>
#include <vector>

// Which action of a screen leads to which screen: art/ui/flow.txt. A drawing for people and for trying the screens out in the Designer;
// in the game, code decides.
//
//   start ui/menu.ui
//   go ui/menu.ui play ui/hud.ui
//   go ui/pause.ui close back          back: the screen before
//   at ui/hud.ui 420 80                where its card is on the map; without a line it finds a place itself
namespace mkui {

inline constexpr const char* kFlowBack = "back";

struct FlowLink {
    std::string from, action, to;
    bool operator==(const FlowLink&) const = default;
};
struct Flow {
    struct Place {
        std::string screen;
        f32 x = 0, y = 0;
    };
    std::vector<std::string> comments; // the # lines above everything
    std::string start;
    std::vector<FlowLink> links;
    std::vector<Place> places;
};

Flow parseFlow(std::string_view text); // lines it doesn't know are left out
std::string writeFlow(const Flow& flow);
const FlowLink* findLink(const Flow& flow, std::string_view from, std::string_view action);
void setLink(Flow& flow, const std::string& from, const std::string& action, const std::string& to); // to empty: removes it
// A place for each of the screens: its own, or a column per step from the start and the ones nothing leads to below
std::vector<Flow::Place> flowPlaces(const Flow& flow, const std::vector<std::string>& screens, f32 stepX, f32 stepY);
// Screens that can't be reached from the start. Empty without a start
std::vector<std::string> unreachedScreens(const Flow& flow, const std::vector<std::string>& screens);
// The actions a screen can fire, sorted
std::vector<std::string> documentActions(const Document& doc);

} // namespace mkui
