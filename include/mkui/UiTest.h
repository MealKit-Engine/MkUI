#pragma once

#include "mkui/Types.h"
#include "mkui/Ui.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

// Clicks on a screen written down, done again and looked at (<project>/art/ui/tests/<name>.uitest, not shipped):
//
//   @format ui-test 1
//   screen ui/settings.ui
//   size 1280 720              the display, 1920 1080 without the line
//   language ko                the game's first language without it
//   values full                a value set of the screen (art/ui/samples); without it the saved or made-up ones
//   set volume 0.5             a field of the view model; below the first step it changes while the screen is open
//
//   press start                a click in the middle of a node ("row#2": the third of a list). What lies over it gets it
//   move start                 the pointer goes there
//   drag volume 0.8            from its middle to 80 % of its width;  drag item onto slot: drops it there
//   click 960 540              a place on the board
//   scroll list                until the node is in view
//   type Hello                 into the text input that is open
//   key down                   up down left right confirm back tab enter backspace
//   wait 0.5                   seconds
//
//   expect action start [name]   an action the last step fired (of this node)
//   expect no action
//   expect sound ui/click
//   expect text title Hello      everything after the node's name; nothing: an empty text
//   expect focus start           expect focus none
//   expect visible start         expect hidden start
//   expect value volume 0.8      a field of the view model
//
// Clicks go through the same input as in the game: a node that is covered, disabled or outside of the display doesn't get them.
namespace mkui {

inline constexpr u32 kUiTestFormat = 1;

struct UiTestStep {
    std::vector<std::string> words; // "press", "start"
    std::string rest;               // after the first two words of a "type" or "expect text" line, as written
    u32 line = 0;
};
struct UiTest {
    std::string screen, language, values;
    f32 width = 1920, height = 1080;
    std::vector<std::pair<std::string, std::string>> set; // before the screen opens
    std::vector<UiTestStep> steps;
};
bool parseUiTest(const std::string& text, UiTest& out, std::vector<std::string>* errors = nullptr); // "line 4: ..."
std::string writeUiTest(const UiTest& test);

// The view model behind the screen
struct UiTestValues {
    std::function<bool(const std::string& field, const std::string& value)> set; // false: there is no such field
    std::function<bool(const std::string& field, std::string& value)> get;
};
struct UiTestFailure {
    u32 line = 0;
    std::string text;
};
// The screen is open and bound; ui has no other one that takes input. Stops at the first step that can't be done; what isn't as expected is
// noted and goes on. frame: after each update and render, for a picture or a window that shows it
std::vector<UiTestFailure> runUiTest(const UiTest& test, System& ui, ScreenId screen, const UiTestValues& values, const std::function<void()>& frame = {});

// Writes down what someone does on a screen. Call it after each System::update with what went in; actions and moves of the focus become
// "expect" lines
class UiTestRecorder {
public:
    void start(const std::string& screen, f32 width, f32 height);
    void frame(const FrameInput& in, System& ui, ScreenId screen, f64 dt);
    const UiTest& test() const { return test_; }
    void expect(const std::string& line); // "text title Hello"

private:
    void add(const std::string& line);
    UiTest test_;
    f64 idle_ = 0.0;
    bool down_ = false;
    std::string pressed_, focus_;
    f32 downX_ = 0, downY_ = 0;
};

// The "name#2" of a box in System::boxes, "name" for the first of that name
std::string boxLabel(const std::vector<NodeBox>& boxes, size_t index);

} // namespace mkui
