#pragma once

#include "Checks.h"

#include "mkui/Find.h"
#include "mkui/Merge.h"
#include "mkui/UiTest.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

// What the Designer and its command line do with several files of a project at once: find and replace, click tests, comparing and merging
// two versions, and the project's own notes for the preview (guides, locked nodes).
namespace mkui::tool {

// ---------------------------------------------------------------- Several files in one step

struct FileEdits {
    struct File {
        std::string name; // "ui/hud.ui"
        std::string before, after;
    };
    std::vector<File> files;
    std::string title; // "old → new", in History
};
// Writes every file or none (back: the texts from before). Refused when one isn't what this step expects anymore. why: translated
bool writeEdits(const std::string& project, const FileEdits& edits, bool back, std::string& why);

// ---------------------------------------------------------------- Find and replace

struct FoundFile {
    std::string name;    // "ui/hud.ui", "modules/shop/ui/shop.ui"
    bool module = false; // a source module's: listed, never changed
    std::string text;    // as it was searched
    std::vector<FindHit> hits;
};
// drafts: texts read instead of their files (what is open and not saved). only: this file alone, when not empty
std::vector<FoundFile> findInProject(const std::string& project, const FindOptions& options, const std::map<std::string, std::string>& drafts = {}, const std::string& only = {});
// The files as they are after replacing what is picked (per file, per hit; without an entry: all of it). false and why when a screen couldn't be
// read afterwards that can be read now
bool replaceFound(const std::vector<FoundFile>& found, const FindOptions& options, const std::string& with, const std::map<std::string, std::vector<bool>>& picked,
                  FileEdits& out, u32& places, std::string& why);
// MkUI --find <text> [--replace <text>] ...: "ui/hud.ui:12: fill $ink" per place. Exit code 1 when there is none or it can't be written
int findCommand(const std::string& project, const FindOptions& options, const std::string* with, const std::string& only, bool dryRun);

// ---------------------------------------------------------------- Two versions of a file

int diffCommand(const std::string& before, const std::string& after);                 // paths. Exit code 1 when they differ
int mergeCommand(const std::string& base, const std::string& ours, const std::string& theirs); // into ours, as git's merge driver asks. 1: conflicts

// ---------------------------------------------------------------- Click tests: art/ui/tests/<name>.uitest

std::filesystem::path uiTestPath(const std::string& project, const std::string& name);
std::vector<std::string> uiTestNames(const std::string& project); // "settings", "shop/buy"
// Without a window. drafts: texts read instead of their files
std::vector<UiTestFailure> runProjectTest(const std::string& project, const UiTest& test, const std::map<std::string, std::string>& drafts = {});
std::vector<UiTestFailure> runProjectTestFile(const std::string& project, const std::string& name, const std::map<std::string, std::string>& drafts = {}); // also what can't be read in it
// MkUI --ui-test [<name>]: "UITEST ok|FAIL <name>: ..." per test, exit code 1 when one fails
int uiTestCommand(const std::string& project, const std::string& only);
// A field of a view model as text, and back ("items[0].name")
bool setModelField(ValueModel& model, const std::string& path, const std::string& value);
bool modelField(ValueModel& model, const std::string& path, std::string& value);

// ---------------------------------------------------------------- art/ui/guides.txt: guide lines and locked nodes of each screen, not shipped

struct ScreenNotes {
    std::vector<float> across, down;  // horizontal guides at this y, vertical ones at this x (board units)
    std::vector<std::string> locked;  // nodes the preview doesn't pick or move
    bool empty() const { return across.empty() && down.empty() && locked.empty(); }
    bool operator==(const ScreenNotes&) const = default;
};
using ProjectNotes = std::map<std::string, ScreenNotes>; // by screen
ProjectNotes readNotes(const std::string& project);
bool writeNotes(const std::string& project, const ProjectNotes& notes);

// ---------------------------------------------------------------- Sounds: the events of assets/*.events and the modules'

std::vector<std::string> soundEvents(const std::string& project); // sorted
// "ui/hud.ui:12: no sound event uiClick" for each "sound" line of the project; nothing when the project has no events file
struct UnknownSound {
    std::string file, event;
    u32 line = 0;
};
std::vector<UnknownSound> unknownSounds(const std::string& project);

} // namespace mkui::tool
