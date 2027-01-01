#pragma once

#include "PenpotServer.h"
#include "ThemeRename.h"
#include "mkui/Merge.h"
#include "mkui/AnimationSource.h"
#include "mkui/Arrange.h"
#include "mkui/Document.h"
#include "mkui/Draw.h"
#include "mkui/Flow.h"
#include "mkui/Format.h"
#include "mkui/Host.h"
#include "mkui/Import.h"
#include "mkui/Raster.h"
#include "mkui/Source.h"
#include "mkui/ThemeSource.h"
#include "mkui/Ui.h"
#include "mkui/Values.h"

#include <mkkit/AssetRename.h>
#include <mkkit/ProjectIcons.h>
#include <mkkit/KeyPoints.h>
#include <mkkit/Projects.h>
#include <mkkit/Shell.h>
#include <mkkit/Status.h>
#include <mkkit/Recovery.h>
#include <mkkit/UndoStack.h>

#include <mkcontract/Client.h>
#include <mkcontract/Json.h>
#include <mkcontract/Preview.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;

// MkUI Designer: edits a project's assets/ui/*.ui (the files the game reads as they are) without the engine. Preview through
// mkui::System + mkui::tessellate on SDL_Renderer, edits through mkui/Source.h (comments and order stay).
namespace mkkit {
class TimeArea;
}
namespace mkui::tool {

// Files from <project>/assets, strings from assets/strings/<language>.txt, atlases kept on the CPU and uploaded to textures
class DesignerHost : public Host {
public:
    std::filesystem::path assets;
    std::vector<std::filesystem::path> moduleAssets; // where a file that isn't in assets is looked for (the project's source modules)
    std::map<std::string, std::string> strings; // key → text of the chosen language
    std::vector<std::string> warnings;          // log lines since the screen was opened (shown in Problems)
    std::string themeDraft;                     // the Theme panel's unsaved text, read instead of ui/theme.ui while hasThemeDraft
    bool hasThemeDraft = false;
    std::map<std::string, std::string> drafts;  // texts read instead of these files ("ui/components/button.ui")
    bool quiet = false;                         // drops log lines (the editor's own parse of the text on every edit)
    std::vector<u8> glyphs, images;             // the pages in use: kAtlasSize² (R8) and kAtlasSize² × 4 (RGBA8) each
    struct Region {
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
        bool any() const { return x1 > x0 && y1 > y0; }
    };
    std::vector<Region> dirty[2]; // changed, for each page of an atlas
    AtlasPixels atlas() const { return {glyphs.data(), images.data(), static_cast<u32>(dirty[0].size()), static_cast<u32>(dirty[1].size())}; }

    bool gamepad = false;                       // which device's inputs <action:name> shows
    struct Binding {
        std::string kind, keys, mouse, pad;
    };
    std::map<std::string, Binding> bindings;    // the actions of assets/input.bindings

    DesignerHost();
    void loadBindings();
    bool actionInputs(const std::string& action, std::string& inputs) override;
    bool standInPicture(const std::string& name, u32& width, u32& height, std::vector<u8>& rgba) override; // "live:" pictures
    bool clipboard(std::string& text) override;
    void setClipboard(const std::string& text) override;
    bool readFile(const std::string& path, std::string& out) override;
    u64 fileTime(const std::string& path) override;
    std::vector<std::string> listFiles(const std::string& folder, const char* extension) override;
    void log(LogLevel level, const std::string& message) override;
    const std::string& text(const std::string& key) override;
    bool decodeImage(const std::string& bytes, u32& width, u32& height, std::vector<u8>& rgba) override;
    u32 atlasPages(AtlasKind) override { return 4; }
    bool drawsLayers() override { return true; }
    void uploadAtlas(AtlasKind atlas, u32 x, u32 y, u32 w, u32 h, const u8* pixels) override;
    bool loadStrings(const std::string& language); // false if the file is missing (keys are shown)
    std::filesystem::path assetFile(const std::string& path) const;

private:
    bool readStrings(const std::filesystem::path& file);
};

// The picture an image bound to a field shows until its value is set (DesignerHost draws it): not a file, so nothing is reported missing
inline constexpr const char* kPlaceholderImage = "placeholder";

// MkUI --focus-check: every screen of the project (or the one in only) with its preview values, without a window (tool/AppValues.cpp).
// "FOCUS ok|FAIL|off <file>: ..." per screen with widgets and value set, exit code 1 when a gamepad can't get to a widget or back
int focusCheck(const std::string& project, const std::string& only);

// MkUI --theme-check: names the project's screens use that ui/theme.ui doesn't have (exit code 1), and theme entries nothing uses
int themeCheck(const std::string& project); // tool/AppTheme.cpp

struct FileEdits; // tool/FileWork.h

class App {
public:
    bool startDrive(const std::string& script); // false: can't be read
    bool driveDone() const;
    const std::string& driveError() const; // empty: all went well
    struct FakeField {   // a view-model field the open screen uses
        std::string path; // "score", "stats.hp"; relative to the row for fields under a list
        std::string list; // the list whose rows hold it (empty: the screen's model); for a list in the rows of another one "squads[].members"
        ValueKind kind;
        bool image = false; // the picture of an image node ("src {field}")
        bool blank = false; // starts empty: a search or filter text would hide every row
    };
    bool init(SDL_Renderer* renderer, const std::string& projectDir, const std::string& file, int resolution, const std::string& userDir);
    mkkit::Shell& shell() { return m_shell; } // command line --command, --palette
    void showCrash(const std::string& report); // of MkUI itself, the last time it ran (mkkit/CrashNotice.h)
    void shutdown();
    void frame(double dt); // between ImGui NewFrame and Render
    void requestQuit() { m_quitAsked = true; }
    bool canQuit() const { return m_quitConfirmed; }
    std::string title() const;
    void setPendingProject(const std::string& dir); // from the folder dialog thread
    void setPendingImport(const std::string& file); // from the file dialog thread
    bool selectByName(const std::string& name);     // first node with this name (command line --select)
    void setZoom(float zoom) { m_zoom = zoom; }
    bool pickValueSet(const std::string& name);
    void setGameLanguage(const std::string& language); // the string table the preview reads      // a value set of the open screen (command line --values)
    void showWindow(const std::string& name) { m_showWindow = name; } // brings a docked tab forward on the next frame
    void followFirstGame() { m_followFirst = true; }                 // follow the first running game found (--follow)
    void* window = nullptr;                          // SDL_Window* (dialog parent)
    bool iconFont = false; // the icon font merged into the UI font (mkkit/Fonts.h)
    std::string languageOverride; // --lang: used instead of the suite language, which isn't followed then

private:
    // Flat square icon button with its name in the tooltip (engine docs/TOOL_DESIGN.md section 1); the name as the label without the icon font
    bool iconButton(const char* glyph, const char* name, bool small = false, const char* about = nullptr, bool active = false); // about: what it does, or why it is off
    // Language icon at the right end of the menu bar: the languages by their own names (engine docs/TOOL_DESIGN.md section 4 "Language")
    void drawLanguageButton();
    // Panel tab title "glyph  Name###Name" (engine docs/TOOL_DESIGN.md section 1 "Panel tabs"): the id after ### stays the same in every
    // language and without the icon font, so the saved dock layout keeps working
    std::string panelTitle(const char* glyph, const char* name) const;
    using Path = SourcePath;

    bool openProject(const std::string& dir);
    bool lacksFonts() const;      // assets/fonts has none: text isn't drawn
    void addStarterFiles();       // the Designer's own font into assets/fonts, and a theme.ui if there is none
    void drawStartHereDialog();   // "this folder has no screens yet"
    void checkFonts();            // fonts added or removed while it runs are read
    std::string fontList() const; // what is in assets/fonts now
    std::string m_fontList;
    double m_fontCheck = 0.0;
    void startPenpot(); // Penpot plugin import server for the open project
    std::vector<std::string> screenFiles() const; // the .ui files of the project, sorted
    void scanFiles();
    bool openFile(const std::string& uiPath); // "ui/menu.ui"
    bool save();
    void reloadFromDisk();
    void checkExternalChange();
    void textChanged();  // m_text was edited: parse it again, give it to the preview
    void sourceEdited(); // m_source was edited: write it into m_text
    void snapshot();     // an undo step back to the screen and theme as they are now
    // The words of the screen (tool/AppWords.cpp)
    std::vector<std::string> wordLanguages() const;
    std::string typedLanguage() const;
    std::string wordsOf(const std::string& language, const std::string& key) const;
    bool writeWords(const std::vector<std::string>& languages, const std::string& key, const std::string& value, const std::string& screenBefore);
    void makeTranslatable(const Path& path);
    bool startTyping(const Path& path); // false: not a text node
    void endTyping(bool keep);
    void drawTyping(ImVec2 at, float width);
    void drawWords(const std::string& key);
    struct Typing {
        bool on = false, focus = false, select = false;
        int tries = 0;
        Path path;
        std::string key, language, text, was; // key empty: the node's own "content"
        int session = 0;                      // a box of its own each time: ImGui remembers what one of the same name held
    } m_type;
    bool m_makeStyle = false; // likewise
    bool m_translate = false; // the Properties button was pressed: done after the panel is drawn
    std::vector<std::pair<std::string, std::string>> m_words; // language, what the shown key says there
    std::string m_wordsKey;
    double m_wordsTime = 0;
    // Several screens open at once (tool/AppTabs.cpp)
    struct Kept; // one that isn't the open one
    bool tabUnsaved(const std::string& file) const;
    std::vector<std::string> unsavedScreens() const;
    void keepScreen();
    void restoreScreen(Kept& kept);
    void addTab(const std::string& file);
    void forgetTabs();
    bool saveAll();
    void dropTab(const std::string& file);
    void closeTab(const std::string& file);
    void nextTab(int step);
    void drawTabs();
    void pushUndo(std::string before) { m_history.push({std::move(before), m_themeText, {}}); } // before: the screen's text
    void undo(bool redo);
    void drawHistory();
    bool guardUnsaved(int next); // true if there's nothing to lose; otherwise asks and remembers what to do next

    // Commands: menus, shortcuts, palette and the shortcuts window (engine docs/TOOL_DESIGN.md section 4 "Commands")
    void buildCommands(const std::string& userDir);
    void paletteItems(const char* query, const mkkit::Palette::Add& add);
    void openProjectDialog();
    void takePick(mkkit::ProjectPick pick); // from the start screen or the project menu
    void requestFile(const std::string& uiPath); // asks about unsaved work first
    void drawStatusBar();
    bool canEditNode() const; // a node other than the board is selected and the source can be edited
    void deleteNode();

    // Selection (tool/AppEdit.cpp): m_selected, and m_also when there are several
    void select(Path path);
    void selectAll(std::vector<Path> paths); // the last one is the one Properties shows
    void toggleSelect(const Path& path);     // Shift or Ctrl + click
    void clearSelection() { m_hasSelection = false, m_also.clear(); }
    bool isSelected(const Path& path) const;
    std::vector<Path> selectedNodes() const; // in file order, without the board and without nodes inside another selected one
    void copyNodes();
    void pasteNodes();
    void duplicateSelection();
    void wrapSelection();
    void arrange(int what);        // 0-5 AlignTo, 6 distribute across, 7 distribute down
    int movableCount() const;      // selected nodes that have a place of their own (not put there by a layout)
    void drawArrange();            // the same as a row of buttons
    bool canMoveTo(const Path& parent) const;
    void moveSelection(const Path& parent, u32 at); // Tree drag: before the child that is number at now
    int docNode(const Path& path) const;            // index in m_doc.nodes (the component's root for a use), -1 if unknown
    bool boxOf(const Path& path, NodeBox& out) const; // where the preview draws it (the first one: list rows repeat)
    bool designPos(const Path& path, float pos[2]) const; // its own position; false when a layout or a $token places it

    // Theme panel (tool/AppTheme.cpp)
    struct ThemeUse {
        std::string file; // "ui/menu.ui"
        u32 line = 0;
        std::string text;
        bool module = false; // a source module's screen: listed, never changed
    };
    bool themeDirty() const { return m_themeText != m_themeSaved; }
    void loadThemeFile();
    void themeEdited(); // m_themeText changed: read it again and show the screen with it
    bool saveTheme();
    bool saveScreen();
    void refreshUses();
    void drawTheme();
    bool drawThemeUses(const ThemeEntry& e); // the count at the end of a row and its menu; true when it changed the theme
    void drawThemeStyle(const ThemeEntry& e); // the settings of the picked style
    void askThemeName(int dialog, ThemeKind kind, const std::string& from = {});
    void changeTheme(std::string before);    // one undo step per drag or typed value, then themeEdited
    void addTheme(ThemeKind kind, const std::string& name);
    bool canMakeStyle() const; // the selected node has lines of its own that say how it looks
    void makeStyleFromNode();  // they move into a style of theme.ui, which the node then names
    bool renameTheme(ThemeKind kind, const std::string& from, const std::string& to);
    void renamedOnDisk(const ThemeRename& rename, bool done);
    void goTo(const std::string& file, u32 line);
    void refreshAssets(); // m_imageFiles, m_fontFiles
    // A color as the file writes it: "#RRGGBB[AA]" in a color field, "$name" as the theme's color; the button at the end picks one
    bool colorValue(const char* id, std::string& value);
    struct GradientStop {
        std::string color, at; // as the file has them; at "": evenly between its neighbors
    };
    static std::vector<float> stopPlaces(const std::vector<GradientStop>& stops); // where the game puts them
    bool gradientStops(std::vector<GradientStop>& stops);                         // the bar (mkkit/Gradient.h)
    mkkit::PointPick m_stopPicked;
    // Checks panel (tool/AppCheck.cpp)
    struct ChecksPanel;
    void drawChecks();
    void drawCheckRules();
    void drawCheckCards();
    void drawCheckIssues();
    void drawCheckPictures();
    void drawCompare();
    void showCheckView(int card);              // the preview in that resolution and language with those values
    void approvePictures(std::vector<int> cards); // as the screens look now
    void closeChecks();                        // stops the work, frees the pictures
    bool dockBeside(const char* panel) const;  // before Begin of a panel a saved layout doesn't have yet
    std::shared_ptr<ChecksPanel> m_checks;
    // Work across screens (tool/AppWork.cpp)
    struct Work;
    mutable std::shared_ptr<Work> m_work;
    Work& work() const;
    void closeWork(); // another project
    void openFind();
    void drawFind();
    void drawAssets();
    void openAsset(const std::string& path);
    void replaceFoundTexts();
    void editedOnDisk(const FileEdits& edits, bool done);
    void pasteLookHere();
    bool saveOwnCopy();
    void mergeThemeFromDisk();
    void noteConflicts(const std::vector<UiConflict>& conflicts);
    void mergeFromDisk(); // the file changed while there are edits here: both
    bool canVisit(int step) const; // -1 back, 1 forward
    void visit(int step);
    void noteVisit();
    bool isHidden(const std::string& node) const;
    bool isLocked(const std::string& node) const;
    void toggleMark(const std::string& node, bool lock);
    void saveNotes();
    void showMarks();
    bool untouchable(u32 docNode) const;
    bool drawTreeMarks(const SourceNode& node, ImVec2 rowMin, ImVec2 rowMax, bool hovered, float& left);
    const std::vector<float>& ownGuides(bool vertical) const;
    bool& rulersShown();
    void clearGuides();
    bool drawRulers(ImDrawList& draw, ImVec2 lo, ImVec2 hi, const std::function<ImVec2(float, float)>& toPanel, float x, float y, float scale, bool hovered);
    void recordFrame(const FrameInput& input, double dt);
    void startRecording();
    void toggleRecording();
    void drawTests();
    const std::vector<std::string>& projectSounds() const;
    bool soundCombo(const char* id, bool has, std::string& value, const std::string& usual, const std::vector<std::string>& events) const;
    void drawThemeLines();
    bool& liveEdits();
    // MkUI --drive (tool/Drive.cpp)
    struct Drive;
    std::shared_ptr<Drive> m_drive;
    std::string driveStep(const std::string& line);
    void driveFrame();
    float m_onPanel[3] = {0, 0, 1}, m_panelAt[2] = {0, 0}; // the board's zero point and scale, the Preview panel's corner, on the window
    void sendEdits();
    void drawLiveEdits();
    // Timeline panel (tool/AppTimeline.cpp)
    void drawTimeline(double dt);
    bool timelineTracks(AnimationBlock& block, const mkkit::TimeArea& area, float& y); // the rows of keys and actions; true when it changed the block
    bool timelineKey(AnimationBlock& block);    // the settings of the picked key or action
    bool timelineMore(AnimationBlock& block);   // its waiting, the action at its end, its path
    void timelineShare(const AnimationBlock& block); // from the screen into the theme, or a copy of the theme's into the screen
    enum class StepDrag : u8 { None, Picked, Moved };
    StepDrag timelineStep(const PlayStep& step, const mkkit::TimeArea& area, float y); // a node's row of the whole screen; Moved: the text changed
    void drawAnimationPath(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel, float x, float y, float reach, bool hovered); // over the preview
    void timelineWrite(const AnimationBlock& block); // into the screen or the theme; one undo step per drag or typed value
    int timelineNode(const std::string& name) const; // index in m_doc.nodes: the selected node, else the first that plays it; -1
    void timelinePlay(const std::string& name);      // the "play" line of the selected node
    struct {
        std::string name; // the animation shown
        bool theme = false;
        f32 time = 0.0f;
        bool playing = false, held = false; // held: the preview shows this time instead of running
        std::string property; // of the picked key
        f32 keyTime = 0.0f;
        bool picked = false, dragging = false;
        int event = -1; // the picked action, in the block's events
        char fresh[48] = {};
        bool whole = false;  // every node that plays something when the screen opens; time is the screen's then
        f32 offset = 0.0f;   // when the shown animation begins in it
        f32 span = 0.0f;     // what the ruler shows; stays while a step is dragged
        f32 grabbed = 0.0f, grabbedAt = 0.0f; // a step's waiting and the mouse when it was taken
        bool hasPath = false;   // the shown animation has a path the preview can show, on pathNode
        int pathNode = -1, pathPoint = -1, pathHot = -1; // the dragged point, the one under the mouse
    } m_timeline;
    // Runtime and Machines panels (tool/AppRuntime.cpp)
    static constexpr int kCostFrames = 240;
    struct {
        float update[kCostFrames] = {}, render[kCostFrames] = {}; // milliseconds, a ring
        int next = 0, count = 0;
        int rebuildRun = 0, shapeRun = 0; // frames in a row
        int row = 0;                      // of the selected node, in a list
        bool shown = false;               // Speed instead of Node
    } m_costs;
    bool m_overdraw = false;
    void noteFrame();
    void drawRuntime();
    void drawCosts();
    struct {
        std::string name, state; // the one shown, the picked state
    } m_machine;
    void drawMachines();
    bool machineGraph(MachineBlock& block, const std::string& now); // now: the state the preview is in
    bool machineLines(MachineBlock& block);
    void machineWrite(const MachineBlock& block);
    mkkit::Shell m_shell;
    bool m_treeFocused = false, m_previewHovered = false; // where Delete and F act
    const char* m_treeCommand = nullptr; // picked in a tree row's right-click menu

    void drawMenu();
    void drawStart();
    void drawFiles();
    void drawPreview(double dt);
    void drawFocusMap(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel) const;
    int stateNode() const;
    void drawPreviewBar();
    void drawStates();
    void drawTree();
    void drawLibrary();
    void drawNameDialog();
    void drawAssetRename();
    void assetsRenamed(const mkcontract::AssetRename& done); // reads what is open here again
    void undoAssetRename();
    bool unsaved() const { return m_text != m_savedText || themeDirty() || !unsavedScreens().empty(); }
    // parent null: into the selected container, else after the selection, else at the end of the board.
    // parent given: last child of it, at pos (logical, inside parent) when its children are free
    void insertNode(SourceNode node, const Path* parent = nullptr, const float* pos = nullptr);
    // pasted: the copied blocks; a copy of the selected node goes beside it, and nothing lands exactly on another node
    void insertNodes(std::vector<SourceNode> nodes, const Path* parent, const float* pos, const std::vector<SourceItem>* pasted = nullptr);
    void dropNode(SourceNode node, float lx, float ly); // library item dropped on the preview at board point lx, ly
    const char* editedState() const;     // "hover", "pressed" ... while Properties edits that state's lines; nullptr: the normal look
    const char* editedStateName() const; // as the preview's tab says it
    // true if it changed node. style: node stands for this theme style (no place, text or behaviour of its own)
    bool drawInspector(SourceNode& node, const ThemeEntry* style = nullptr);
    bool sectionOpen(const char* name); // its title, which folds it (trn text); remembered between runs
    std::vector<std::string> m_folded;  // sections that are closed
    char m_propertyFilter[64] = {};
    std::vector<std::string> knownFields() const; // view-model fields a binding of the selected node can name
    bool fieldInput(const char* id, std::string& name, float width);
    std::string m_insertField; // "Add a value" of a text
    void spreadEdits(const SourceNode& was); // what drawInspector just changed on the first node, on the other selected ones
    bool makeComponent(const std::string& name);
    bool newScreen(const std::string& name);
    bool startNewScreenAs(const std::string& id); // what the next one starts as: blank, menu, hud, settings, list
    int m_startAs = 0;
    void drawTreeNode(const SourceNode& node, Path& path);
    void drawProperties();
    void drawText();
    void drawProblems();
    void drawValues();
    void drawLive();
    bool takeLiveValues(const mkcontract::live::Instance& from, bool quiet); // the game's view model of this screen → m_values
    void collectFields(); // after each parse: the screen's bound fields; rebuilds the model when they change
    void buildModel();
    void loadValues();
    void saveValues();
    void pickMadeUp();
    bool onMadeUpPage() const;
    bool canSaveValues() const { return (!m_everythingOn && !onMadeUpPage()) || m_valueSets.empty(); }
    bool newValueSet(const std::string& name); // a copy of the values shown now
    void valueSetCombo(const char* id);
    std::vector<std::string> otherWarnings() const; // log lines Problems doesn't show in another form
    void drawUnsavedDialog();
    void keepUnsaved(); // for a crash, and the question about what one left (mkkit/Recovery.h)
    void layoutDocks(unsigned dockspace);

    void renderPreview(int width, int height);
    void drawList(SDL_Texture* picture = nullptr); // m_list into the current target
    void drawPreviewQuads(const std::vector<Quad>& quads);
    SDL_Texture* blurredPart(SDL_Texture* from, float radius, SDL_FRect& area, size_t index);
    static void dropTextures(std::vector<SDL_Texture*>& list);
    void drawMaskedRun(const std::vector<Quad>& quads, size_t first, size_t last, size_t index); // quads under a picture mask and brightened images, drawn by the CPU
    // The "at" line that gives a node its value for this property on the preview's screen shape; nullptr without one
    SourceItem* atLine(SourceNode& node, const char* key, std::string* value = nullptr, std::string* head = nullptr) const;
    void setPlaced(SourceNode& node, const char* key, const std::string& value); // into that line, else the node's own
    void uploadAtlases();
    int pickNode(float x, float y) const; // Document node under a logical point, -1 if none
    // Picking on the preview (tool/AppPreview.cpp): a click takes the widget as a whole, a double click or Ctrl goes into it
    bool isWholeWidget(const Path& path) const; // a button, a slider, a component, a bar: one thing to who picks it
    Path pickedPath(const Path& hit) const;     // what a click on that node selects now
    // A drag of nodes a layout places: where they would go when let go (at: before the child that is number at now)
    struct Reorder {
        bool valid = false, free = false;
        Path parent;
        u32 at = 0;
        float pos[2] = {}, grab[2] = {}; // free: where the node goes; grab: from its corner to the pointer
        float line[4] = {};              // the insertion line (free: the box), board units
    } m_reorder;
    void findDrop(float lx, float ly);
    void nudge(int dx, int dy, float step); // an arrow key: moves what is selected, or its place in a layout
    double m_nudgeAt = -10.0;               // keys in quick succession are one undo step
    std::string m_nudgeText;
    void dropReorder();
    bool selectedBox(NodeBox& out) const;  // drawn box of the selected source node (the first one: list rows repeat)
    void startDrag(int kind, int handle, float mx, float my);
    void applyDrag(float dx, float dy, bool grid, float reach); // logical units since the drag started; reach: of the guides, 0 none
    void drawGuides(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel) const;
    // The Screens panel: pictures of every screen, and the flow between them (tool/AppScreens.cpp)
    struct ScreensPanel;
    std::shared_ptr<ScreensPanel> m_screens;
    void closeScreens();
    void drawScreens();
    void drawGallery();
    void drawFlow();
    void drawFlowMap(const std::vector<std::string>& screens, const std::vector<std::string>& lost);
    void drawFlowScreen(const std::string& screen, const std::vector<std::string>& screens);
    void screenPicture(ImDrawList& draw, const std::string& file, ImVec2 lo, ImVec2 hi);
    const std::vector<std::string>& actionsOfScreen(const std::string& file);
    Flow m_flow; // art/ui/flow.txt
    u64 m_flowStamp = 0;
    bool m_flowMoved = false, m_followFlow = true;
    std::vector<std::string> m_flowTrail; // the screens gone through, for "back"
    std::string m_flowNext;               // opened in the next frame
    void loadFlow();
    void saveFlow();
    void followFlow(const std::string& action);
    // Before | after: the saved file, or a look that was kept, beside the screen as it is now
    struct {
        bool on = false, drag = false;
        float split = 0.5f, width = 0, height = 0;
        std::string file, pinned, key; // pinned: the kept text, empty: the saved file
        SDL_Texture* texture = nullptr;
    } m_before;
    void dropBefore();
    bool drawBefore(ImDrawList& draw, ImVec2 pos, ImVec2 size, bool hovered);
    // The pen (tool/AppPen.cpp)
    struct {
        bool on = false, drawing = false;
        VectorPath path;                        // the one being drawn, in board units
        int drag = 0;                           // 1 a point, 2 the handle that comes in, 3 the one that goes out, 4 the handle of a new point, 5 of the closing one
        size_t sub = 0;                         // the point that is picked
        int anchor = -1;
        float leaving[2] = {}, closing[2] = {}; // handles of the last and the first point while drawing, from the point
        float start[2] = {};
        bool moved = false, paired = false;
        std::string before;                     // the text when the drag began
    } m_pen;
    bool penShape(VectorPath& path, float size[2]) const;
    void penWrite(const VectorPath& path, const float size[2]);
    void penFit();
    void penFinish(bool closed);
    bool penDelete();
    void drawPen(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel, float x, float y, float reach, bool hovered);
    // File > Import (tool/AppImport.cpp)
    void importDialog();
    void importFile(const std::string& file);
    std::string writeImported(const ImportedNode& frame, const std::string& wanted); // the new file, "" when it can't be written

    SDL_Renderer* m_renderer = nullptr;
    SDL_Texture* m_target = nullptr;
    std::vector<SDL_Texture*> m_atlasTextures[2]; // glyphs and images, a texture for each page
    int m_targetW = 0, m_targetH = 0;
    std::vector<SDL_Texture*> m_layers;  // of the preview's size: what "blur" is drawn into
    std::vector<SDL_Texture*> m_shrunk;  // of half its size, a quarter and so on
    std::vector<SDL_Texture*> m_blurred; // the blurred pictures of the last frame, in the order they were drawn

    DesignerHost m_host;
    std::unique_ptr<System> m_ui;
    ScreenId m_screen{};
    FocusMap m_focusMap; // of the open screen, this frame
    bool m_showFocus = false, m_showSafe = true;
    struct MaskedRun { // cached: a picture is only drawn again when its quads changed
        SDL_Texture* texture = nullptr;
        u64 stamp = 0;
        int x = 0, y = 0, w = 0, h = 0;
    };
    std::vector<MaskedRun> m_maskedRuns;
    u64 m_atlasStamp = 0; // counts atlas uploads
    float m_uiMs = 0.0f; // smoothed time of the runtime's update and render
    DrawList m_list;
    ValueModel m_model; // fake view model built from m_fields and m_values
    std::vector<FakeField> m_fields;
    std::map<std::string, std::string> m_values; // "score" = "12", "items" = "3", "items[0].name" = "Ann"
    bool m_valuesOn = true;
    std::vector<std::string> m_valueSets; // of the open screen: "" is <screen>.values, "tagger" <screen>.tagger.values
    std::string m_valueSet;               // the one shown
    bool m_everythingOn = false;          // made-up values with every flag on
    std::shared_ptr<struct MadeUp> m_madeUp; // the pages of the open screen: sets called "@<flag>"
    std::string m_madeUpKey;              // what they were made from
    std::vector<mkcontract::live::Instance> m_live; // running games/editors of this project
    std::vector<std::string> m_liveScreens;         // per instance: its open screens ("ui/hud.ui (HudVm)")
    double m_liveCheck = -10.0, m_followTime = 0.0;
    int m_follow = -1; // instance whose values are taken every half second
    std::string m_liveStatus;
    PenpotServer m_penpot;
    std::string m_showWindow;
    bool m_followFirst = false;

    std::string m_project; // UTF-8
    mkcontract::ProjectInfo m_info; // of m_project
    mkkit::ProjectPicker m_picker;
    mkkit::AssetRename m_assetRename;
    mkkit::ProjectIcons m_icons;
    mkkit::Recovery m_recovery;
    std::string m_userDir;
    bool m_remember = false; // opened projects join the suite's recent list (not in a --frames run)
    std::vector<std::string> m_files; // "ui/menu.ui", "ui/components/x.ui"
    std::vector<std::string> m_moduleFiles; // "modules/screens/ui/title.ui": of the installed modules, without those the project has a copy of
    std::vector<std::string> m_languages;
    std::string m_language;
    std::string m_file;       // open file (asset path), empty if none
    std::string m_text;       // what the editor holds
    std::string m_savedText;  // contents last read or written
    std::filesystem::file_time_type m_fileTime{};
    double m_fileCheck = 0.0;
    bool m_externalChange = false;

    Source m_source;          // last text that parsed
    std::string m_sourceError;
    Document m_doc;           // m_text as the runtime reads it (for node boxes ↔ source paths)
    Theme m_theme;            // the project's, as read with m_doc (its styles show in the properties)
    std::vector<Path> m_docPaths;
    Path m_selected;
    std::vector<Path> m_also; // the other selected nodes; empty without a selection
    struct Edit { // one change drawInspector made
        std::string key, value;
        bool removed = false;
    };
    std::vector<Edit> m_edits;
    int m_arrangePick = -1; // the button of drawArrange pressed this frame
    struct { // a row of the Tree the dragged nodes were let go on
        Path parent;
        u32 at = 0;
        bool set = false;
    } m_treeDrop;
    Path m_pressed;            // pressed inside a selection of several: a click without a drag selects it alone
    bool m_hasPressed = false;
    bool m_hasSelection = false;
    char m_newProperty[128] = {};
    bool m_inspectorActive = false;                      // an inspector edit is under way (its undo step is pushed)
    std::vector<std::string> m_imageFiles, m_fontFiles; // pickers: assets/ui + assets/textures pictures, assets/fonts
    double m_assetListTime = -10.0;
    int m_nameDialog = 0; // 1 new screen, 2 make component, 3 new value set, 4 new theme entry, 5 rename a theme entry (popup asking for a name)
    char m_nameInput[64] = {};
    char m_fileSearch[128] = {}; // Files panel filter (Ctrl+F)
    bool m_focusFileSearch = false;

    struct Snapshot {
        std::string text, theme;
        std::shared_ptr<ThemeRename> rename = {}; // the step between this and the next state renamed a theme entry in the project's files
        std::shared_ptr<FileEdits> edits = {}; // ... wrote these files too
        bool operator==(const Snapshot&) const = default;
    };
    struct Kept {
        std::string text, savedText, theme; // theme: as it was when the screen was left
        mkkit::History<Snapshot> history;
        std::vector<Path> selection;
        float panX = 0, panY = 0;
    };
    std::vector<std::string> m_tabs; // open screens, in the order they were opened
    std::map<std::string, Kept> m_kept;
    std::string m_closing, m_tabShown; // the tab asked about; whose tab the bar showed last
    mkkit::History<Snapshot> m_history; // of the open screen and the theme together

    std::string m_themeText, m_themeSaved; // ui/theme.ui as edited, as on disk
    bool m_hasTheme = false;               // the file exists (or was just made here)
    std::filesystem::file_time_type m_themeTime{};
    bool m_themeExternal = false;          // changed on disk while there are edits
    std::vector<ThemeEntry> m_themeEntries;
    std::vector<std::string> m_themeErrors;
    int m_themeTab = 0;                    // Colors, Numbers, Shadows, Styles, Other
    char m_themeSearch[64] = {};
    std::string m_themeStyle;              // the style being edited
    bool m_themeStyleText = false;         // shown with the text settings
    char m_newStyleLine[128] = {};
    ThemeKind m_nameKind = ThemeKind::Color; // name dialogs 4 (new entry) and 5 (rename)
    std::string m_renameFrom;
    struct UseFile {
        std::filesystem::file_time_type time{};
        std::string text;
        std::vector<ThemeRef> refs;
        bool module = false;
    };
    std::map<std::string, UseFile> m_useFiles;
    std::map<std::pair<ThemeKind, std::string>, std::vector<ThemeUse>> m_uses;
    bool m_usesDirty = true;
    double m_usesTime = -10.0;
    double m_filesTime = 0.0; // when the project's folder was last looked through
    u32 m_goToLine = 0; // select what is on this line once the file asked for is open
    std::string m_lastSnapshot;
    bool m_textActive = false;

    int m_resolution = 0;     // index into the presets in App.cpp
    // View > Accessibility: how the preview shows the screen
    struct {
        float textScale = 1.0f;
        bool calm = false, mirrored = false, contrast = false;
        ColorVision vision = ColorVision::Normal;
        std::vector<std::string> variants;
    } m_eyes;
    struct { // View > In 3D: the preview draws the screen on a panel
        bool on = false;
        float yaw = 25.0f, pitch = -10.0f, curve = 0.0f; // degrees; curve: degrees the panel bends over
    } m_space;
    struct { // View > Show the game behind it: art/ui/samples/<screen>[.<set>].png
        bool on = true;
        SDL_Texture* texture = nullptr;
        std::string key;     // the file and its time
        double look = -1.0;  // when it was looked for
    } m_backdrop;
    void loadBackdrop();
    bool backdropPart(int width, int height, SDL_FRect& part) const; // of the picture that covers the preview; false: none is shown
    void drawSpaceMenu();
    void placeInSpace(int width, int height);
    void drawPanels();
    void applyEyes();
    void drawEyesMenu();
    bool m_interact = false;
    bool m_typing = false; // the preview has SDL's text input on (a text input of the screen is typed in)
    State m_state = State::Normal; // the state m_stateNode is shown in
    int m_stateNode = -1;          // index in m_doc.nodes
    float m_zoom = 1.0f, m_panX = 0.0f, m_panY = 0.0f; // 1 = the resolution fits the panel; pan in panel pixels
    int m_drag = 0;          // 0 none, 1 move, 2 resize, 3 pan, 4 select what is inside a rectangle, 5 reorder in a layout
    struct DragItem {
        Path path;
        float x, y; // its position when the drag began
    };
    std::vector<DragItem> m_dragItems;
    Box m_dragBox, m_dragParent;   // drawn, when the drag began: around the dragged nodes, and their parent
    std::vector<Box> m_dragOthers; // the nodes beside them
    bool m_guides = true;
    Snap m_snap;                   // the guides the drag is on now
    int m_handle = 0;        // resize: 1 left 2 right 4 top 8 bottom
    bool m_dragArmed = false; // a move starts only after the mouse went a few pixels
    float m_dragStart[2] = {}, m_startPos[2] = {}, m_startSize[2] = {};
    std::string m_dragBefore; // text before the drag (one undo step)  // preview gets the mouse (buttons, sliders) instead of selecting nodes
    std::vector<std::string> m_actions; // actions fired in the preview (newest last)
    mkkit::Notices m_notices; // what just happened, bottom right (a failure stays until closed)
    void notify(std::string text, bool failed = false) { m_notices.add(std::move(text), failed); }
    double m_time = 0.0;

    bool m_layoutDone = false, m_resetLayout = false;
    bool m_quitAsked = false, m_quitConfirmed = false;
    int m_pendingAction = 0; // after the unsaved dialog: 1 quit, 2 open m_pendingFile, 3 open m_pendingProject
    std::string m_pendingFile;
    std::string m_pendingProject;
    std::string m_dialogProject, m_dialogImport;
    std::string m_startHere; // an opened folder without assets/ui, being asked about
    std::mutex m_pendingMutex;
};

} // namespace mkui::tool
