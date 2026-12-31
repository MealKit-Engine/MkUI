#pragma once

// Checks of a project's screens without a window (tool/Checks.cpp): the command line's --layout-check, --text-check and
// --image-check, and the Checks panel (tool/AppCheck.cpp), which runs the same on another thread.

#include "App.h"

#include "mkui/Check.h"

#include <mkcontract/Write.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace mkui::tool {

// ---------------------------------------------------------------- Values a screen is shown with (tool/AppValues.cpp)

using Values = std::map<std::string, std::string>;
std::vector<App::FakeField> fieldsOf(const Document& doc, Host& host); // the view-model fields a screen uses
Values readValues(const std::filesystem::path& path);
ValueModel modelOf(const std::vector<App::FakeField>& fields, Values& values); // adds the made-up value of what values doesn't have
std::string listAround(const Document& doc, i32 node); // of the lists a node is in, itself too; empty: none
std::string listOf(const App::FakeField& array); // what FakeField::list is for the fields of its rows
// What a running game sent ("squads[0].members[1].name" = "Ann") for the fields a screen shows. Gives how many values were taken
int takeSent(const Values& sent, const std::vector<App::FakeField>& fields, Values& values);
// set: "" for <screen>.values, else <screen>.<set>.values
// language: "" for the set itself, else <screen>[.<set>]@<language>.values with only what that language shows differently
std::filesystem::path valuesPath(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language = {});
bool hasLanguageValues(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language);
Values savedValues(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language); // with that language's over them
// Into the language's file when it has one, else into the set itself. false: cannot write
bool saveValuesOf(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language, const Values& values);
std::vector<std::filesystem::path> sampleFilesOf(const std::string& project, const std::string& uiFile); // every file of the screen in art/ui/samples
// The game behind the screen: <screen>.<set>.png beside the values, else <screen>.png, else ""
std::filesystem::path backdropPath(const std::string& project, const std::string& uiFile, const std::string& set);
std::vector<std::string> valueSetsOf(const std::string& project, const std::string& uiFile); // "" first
bool writeValues(const std::filesystem::path& path, const std::string& uiFile, const Values& values);

// Without a file the values are made up: a page for each group of things that never show together (tool/MadeUp.cpp). Their sets
// are called "@" and the flag that shows them; "@" alone is everything at once
inline constexpr char kPageMark = '@';
struct MadeUp {
    std::vector<std::string> pages; // "@settings"; empty: nothing on the screen gets in the way of anything else
    std::vector<Values> values;     // per page: what differs from everything on
    Values of(const std::string& set) const {
        for (size_t i = 0; i < pages.size(); ++i)
            if (pages[i] == set) return values[i];
        return {};
    }
};
MadeUp madeUpOf(const Document& doc, const std::vector<NodeBox>& boxes); // boxes: of the screen with everything on

// --take: the values of the screens a running game has open, saved as value sets. Exit code 1 when there are none
// language: only what differs from the saved set goes into that language's file
int takeValues(const std::string& project, const std::string& file, const std::string& set, const std::string& language);
// --take-backdrop: the running game without its UI, as the picture behind file
int takeBackdrop(const std::string& project, const std::string& file, const std::string& set);
std::string screenStem(const std::string& uiFile); // "ui/hud.ui" -> "hud", "ui/shop/item.ui" -> "shop_item": its files in art/ui

// ---------------------------------------------------------------- Rules: art/ui/checks.txt

enum class Issue : u8 { Error, Cut, Edge, Small, Contrast, Label };
inline constexpr const char* kIssueNames[] = {"error", "cut", "edge", "small", "contrast", "label"}; // in checks.txt

struct CheckRules {
    struct Allowed { // "allow ui/hud.ui score small": meant to be like that
        std::string file, node;
        Issue issue = Issue::Cut;
        bool operator==(const Allowed&) const = default;
    };
    TextRules text; // for a 1920 x 1080 screen
    std::vector<Allowed> allowed;
    bool allows(const std::string& file, const std::string& node, Issue issue) const;
};
CheckRules readRules(const std::string& project);
bool writeRules(const std::string& project, const CheckRules& rules);

// ---------------------------------------------------------------- One view of a screen

struct CheckView { // a screen in one resolution and language with one value set
    std::string file, language, set;
    int width = 0, height = 0;
    bool operator==(const CheckView&) const = default;
};
struct CheckIssue {
    Issue issue = Issue::Error;
    std::string node; // empty for an error
    u32 docNode = 0;  // index in Document::nodes
    std::string text; // the error
    TextFinding finding;
};
struct CheckResult {
    Document doc;
    std::vector<CheckIssue> issues; // without the allowed ones
    std::vector<CheckIssue> notes;  // texts whose contrast depends on the game behind them, widgets a screen reader has no name for
    std::vector<NodeBox> boxes;
    ScreenInfo info;
};

class ScreenChecker {
public:
    explicit ScreenChecker(const std::string& project);
    // Unsaved text shown instead of the file
    void setDraft(const std::string& file, const std::string& text) { m_draftFile = file, m_draft = text, m_madeUp.clear(); }
    void setTheme(const std::string& text) { m_host.themeDraft = text, m_host.hasThemeDraft = true; }

    std::vector<std::string> files;     // screens, without the theme and the components (they are checked in the screens using them)
    std::vector<std::string> languages; // never empty ("" for a project without texts)
    std::string language;               // the one the game starts in
    CheckRules rules;

    // Every value set and language, in every resolution the preview has (or only 1920 x 1080)
    std::vector<CheckView> views(const std::string& file, bool everyResolution);
    // The value sets of a screen, or its made-up pages when it has none. Never empty
    std::vector<std::string> sets(const std::string& file);
    Values valuesOf(const std::string& file, const std::string& set, const std::string& language);
    const MadeUp& madeUp(const std::string& file);
    // Lays the view out and looks for cut texts; measure: also text size and contrast, and draws picture (opaque, over the preview's gray)
    CheckResult run(const CheckView& view, bool measure);
    bool seeThrough = false; // picture() keeps what the screen leaves open, premultiplied, instead of the gray
    const Canvas& picture() const { return m_picture; } // of the last run with measure
    Canvas thumbnail(u32 width); // of the last run, laid out as the view is and drawn small

private:
    std::string m_project, m_draftFile, m_draft;
    std::map<std::string, MadeUp> m_madeUp; // per file
    DesignerHost m_host;
    System m_ui;
    std::string m_language;
    bool m_hasLanguage = false;
    Canvas m_picture;
    std::vector<Quad> m_quads;
    Viewport m_viewport;
};

// ---------------------------------------------------------------- Approved pictures: art/ui/approved/<screen>[.<set>].<language>.<w>x<h>.png

std::filesystem::path approvedPath(const std::string& project, const CheckView& view);
std::vector<CheckView> approvedViews(const std::string& project, const std::string& file); // the views that have one
bool decodePicture(const std::string& bytes, u32& width, u32& height, std::vector<u8>& rgba); // PNG or JPEG, straight alpha (tool/Picture.cpp)
bool readPicture(const std::filesystem::path& path, Canvas& out);
bool writePicture(const std::filesystem::path& path, const Canvas& picture);
std::string changedPlaces(const PictureDiff& diff, const CheckResult& result, size_t most = 3); // "score, minimap and 2 more"

// ---------------------------------------------------------------- Command line

struct CheckOptions {
    bool layout = false, text = false, image = false;
    bool approve = false;  // --approve: today's pictures become the approved ones
    std::string only;      // --file
    std::string language;  // --game-lang: this one alone, also "pseudo" (mkui/Pseudo.h)
    std::string out;       // --out: where changed pictures go (default <project>/build/ui-check)
};
// "LAYOUT|TEXT|IMAGE ok|FAIL <file>: ..." per screen, exit code 1 when one of them fails
int screenChecks(const std::string& project, const CheckOptions& options);

// What is wrong with a text of a .ui file before --write puts it at assets/<file> (mkcontract/Write.h): lines that can't be read and names
// the theme doesn't have, for the theme or a component also in the files that use it; cut texts of a screen as warnings (tool/WriteCheck.cpp)
// alone (--check-files): only what is in the file itself, not in the screens that use it
std::vector<mkcontract::Finding> writeFindings(const std::string& project, const std::string& file, const std::string& text, bool alone = false);

// --convert: older .ui files of the project and its modules in today's version of the format. "CONVERT ok|FAIL <file>" for each that
// isn't yet, exit code 1 when one couldn't be. upgrade: another one for the tests (tool/Convert.cpp)
int convertProject(const std::string& project, bool dryRun, FormatRead (*upgrade)(std::string& text) = &upgradeUi);

} // namespace mkui::tool
