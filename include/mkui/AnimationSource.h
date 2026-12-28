#pragma once

#include "mkui/Types.h"

#include <string>
#include <vector>

// Editing the "animate" blocks of a screen or of the theme as text (the Designer's Timeline panel). Only the lines of the block
// that changed are written: comments, their place and the other lines stay.
namespace mkui {

struct AnimationKey {
    f32 time = 0; // seconds
    std::string property, value, easing; // easing empty: the animation's
    u32 line = 0; // in the text, from 1; 0: new. "opacity 0 1" is read as two keys of the same line, at 0 and at the duration
};
struct AnimationEvent { // "event <seconds> <action>"
    f32 time = 0;
    std::string action;
    u32 line = 0; // 0: new
};
struct AnimationBlock {
    std::string name;
    u32 line = 0;         // of "animate <name>"; 0: new
    f32 duration = 1.0f;  // written, or the last key's time
    bool timed = false;   // has a duration line
    std::string loop, easing; // empty: no line (loop, linear)
    std::vector<AnimationKey> keys;
    f32 delay = 0.0f;
    std::vector<AnimationEvent> events;
    std::string onEnd;        // empty: no line
    std::vector<f32> path;    // x, y, x, y ...; empty: no line
    bool pathTurns = false;
    bool plain = true;    // every line was understood; a $number or a mistake: leave the block to a text editor
    std::vector<std::string> raw; // of "delay", "event", "onEnd" and "path": those with a line like that. It stays as it is, the rest can be edited
    bool isRaw(const std::string& word) const;
};
std::vector<AnimationBlock> animationBlocks(const std::string& text);
// Writes the block over the one at its line; a new one goes behind the last animation, else above the board (a theme: at the end).
// Gives its line, 0 when there is no block to write over
u32 setAnimation(std::string& text, const AnimationBlock& block);
bool removeAnimation(std::string& text, u32 line);
// Puts the block at that line into another text as it is written, comments too: from a screen into the theme, where every screen can play it.
// Gives its line there, 0 when there is no such block or the other text has one of that name
u32 copyAnimation(const std::string& from, u32 line, std::string& to);

// The same for the "machine" blocks above a board
struct MachineBlock {
    struct State {
        std::string name, action; // action: fired on the way in
    };
    struct Go {
        std::string from, to;   // from: "any" for every state
        std::string how, what;  // "on" action, "when" condition, "after" seconds
    };
    std::string name;
    u32 line = 0; // of "machine <name>"; 0: new
    std::vector<State> states; // the first is where it starts
    std::vector<Go> steps;
    bool plain = true; // every line was understood
};
std::vector<MachineBlock> machineBlocks(const std::string& text);
// Writes the block over the one at its line (comments in it go to its top); a new one goes above the board. Gives its line, 0: there is none
u32 setMachine(std::string& text, const MachineBlock& block);
bool removeMachine(std::string& text, u32 line);
void renameState(MachineBlock& block, size_t state, const std::string& name); // in its steps too

} // namespace mkui
