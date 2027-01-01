// MkUI Designer executable: SDL3 window + SDL_Renderer + Dear ImGui (docking). The actual screen is App.
//   MkUI [--project <project folder>] [--file ui/menu.ui] [--select <node>] [--zoom 1.5] [--show Values] [--values <set>] [--follow] [--resolution N] [--lang <code>] [--game-lang <language>]
//         [--command <name>] [--palette <text>] [--frames N --capture <png>] [--drive <script>]
//   MkUI --write ui/menu.ui --from <text file> --project <project folder> [--base <text file>] [--dry-run]   the whole new text of a file, checked
//         first; --undo-write ui/menu.ui --project <project folder> [--dry-run] takes the last one back (mkcontract/Write.h)
//         --check-files --project <project folder> checks every .ui of the project, --check-file ui/menu.ui one, writing nothing
//   MkUI --find <text> [--replace <text>] [--match-case] [--whole-word] [--property <name>] [--dry-run] --project <project folder> [--file ui/menu.ui]
//   MkUI --diff <old .ui> <new .ui>
//   MkUI --merge <base> <ours> <theirs>    writes ours; git: [merge "mkui"] driver = MkUI --merge %O %A %B
//   MkUI --ui-test [<name>] --project <project folder>    the click tests in art/ui/tests
//   MkUI --focus-check|--theme-check --project <project folder>
//   MkUI --convert [--dry-run] --project <project folder>
//   MkUI --take [<set>] [--game-lang <language>] --project <project folder> [--file ui/menu.ui]
//   MkUI --take-backdrop [<set>] --project <project folder> --file ui/menu.ui
//   MkUI [--layout-check] [--text-check] [--image-check [--approve] [--out <folder>]] --project <project folder> [--file ui/menu.ui]
#include "App.h"
#include "Checks.h"
#include "FileWork.h"

#include <cstdio>
#include <mkcontract/References.h>
#include <mkkit/SdlApp.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include "kAppIconPng.h" // the app icon PNG (CMakeLists.txt mkkit_embed_file)

namespace {

} // namespace

namespace {

// --help. Windows: these are programs without a console, and SDL_Log reaches the one they were started from
const char* const kHelp = R"HELP(Usage: MkUI [options]

Window:
  --project <folder>      open this MealKit project
  --file <ui/menu.ui>     open that screen;  --select <node>
  --zoom <factor>, --resolution <n>, --show Values, --values <set>, --follow, --game-lang <language>
  --lang <code>           language of this run (en, ko, ...)
  --theme <name>          dark, light, contrast or system
  --ui-scale <percent>    size of text and controls;  --text-size <percent>
  --size <w>x<h>          window size
  --command <name>        run a command once the window is up (may repeat)
  --palette <text>        open the command palette with this text
  --frames <n>            quit after n frames;  --capture <png> saves the last one
  --click <x>,<y>, --press <key>   with --frames: input for screen checks
  --version               print the version
  --help, -h              print this
  --drive <script>        screen checks: play the input of a script

Without a window, in every tool:
  --uses <asset> --project <folder>                 where the project names it
  --rename-asset <asset> --to <new path> --project <folder> [--dry-run] [--anyway]
  --undo-rename --project <folder> [--dry-run]      takes the last rename back

Without a window:
  --write <ui/menu.ui> --from <text file> --project <folder> [--base <text file>] [--dry-run]
                          the whole new text of a file, checked first
  --undo-write <ui/menu.ui> --project <folder> [--dry-run]
  --check-files --project <folder>    the same check of every file, writing nothing
  --check-file <ui/menu.ui> --project <folder>
  --find <text> [--replace <text>] [--match-case] [--whole-word] [--property <name>] [--dry-run]
       --project <folder> [--file <ui/menu.ui>]
  --diff <old.ui> <new.ui>
  --merge <base> <ours> <theirs>      writes ours (git merge driver)
  --ui-test [<name>] --project <folder>               the click tests in art/ui/tests
  --focus-check | --theme-check --project <folder>
  --convert [--dry-run] --project <folder>
  --take [<set>] --project <folder> [--file <ui/menu.ui>] [--game-lang <language>]
  --take-backdrop [<set>] --project <folder> --file <ui/menu.ui>
  --layout-check, --text-check, --image-check [--approve] [--out <folder>]
       --project <folder> [--file <ui/menu.ui>]
)HELP";

bool printedHelp(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") != 0 && std::strcmp(argv[i], "-h") != 0) continue;
#ifdef _WIN32
        SDL_Log("%s", kHelp);
#else
        std::fputs(kHelp, stdout);
#endif
        return true;
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (printedHelp(argc, argv)) return 0;
    if (const int code = mkcontract::runReferences(argc, argv); code >= 0) return code; // --uses, --rename-asset, --undo-rename: no window
    std::string project, file, show, values, take, gameLang;
    bool follow = false, taking = false, backdrop = false, focusCheck = false, themeCheck = false, convert = false;
    mkui::tool::CheckOptions checks;
    mkui::FindOptions find;
    std::string replacement, uiTest, drive;
    bool replacing = false, uiTests = false;
    float zoom = 1.0f;
    mkcontract::WriteJob write;
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    int resolution = 0;
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv) || write.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--file") == 0 && i + 1 < argc) file = argv[++i];
        else if (std::strcmp(argv[i], "--show") == 0 && i + 1 < argc) show = argv[++i];
        else if (std::strcmp(argv[i], "--values") == 0 && i + 1 < argc) values = argv[++i];
        else if (std::strcmp(argv[i], "--drive") == 0 && i + 1 < argc) drive = argv[++i];
        else if (std::strcmp(argv[i], "--follow") == 0) follow = true;
        else if (std::strcmp(argv[i], "--game-lang") == 0 && i + 1 < argc) gameLang = argv[++i];
        else if (std::strcmp(argv[i], "--take") == 0 || std::strcmp(argv[i], "--take-backdrop") == 0) {
            (std::strcmp(argv[i], "--take") == 0 ? taking : backdrop) = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') take = argv[++i];
        }
        else if (std::strcmp(argv[i], "--focus-check") == 0) focusCheck = true;
        else if (std::strcmp(argv[i], "--theme-check") == 0) themeCheck = true;
        else if (std::strcmp(argv[i], "--convert") == 0) convert = true;
        else if (std::strcmp(argv[i], "--find") == 0 && i + 1 < argc) find.text = argv[++i];
        else if (std::strcmp(argv[i], "--replace") == 0 && i + 1 < argc) replacement = argv[++i], replacing = true;
        else if (std::strcmp(argv[i], "--match-case") == 0) find.matchCase = true;
        else if (std::strcmp(argv[i], "--whole-word") == 0) find.wholeWord = true;
        else if (std::strcmp(argv[i], "--property") == 0 && i + 1 < argc) find.property = argv[++i];
        else if (std::strcmp(argv[i], "--diff") == 0 && i + 2 < argc) return mkui::tool::diffCommand(argv[i + 1], argv[i + 2]);
        else if (std::strcmp(argv[i], "--merge") == 0 && i + 3 < argc) return mkui::tool::mergeCommand(argv[i + 1], argv[i + 2], argv[i + 3]);
        else if (std::strcmp(argv[i], "--ui-test") == 0) {
            uiTests = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') uiTest = argv[++i];
        }
        else if (std::strcmp(argv[i], "--layout-check") == 0) checks.layout = true;
        else if (std::strcmp(argv[i], "--text-check") == 0) checks.text = true;
        else if (std::strcmp(argv[i], "--image-check") == 0) checks.image = true;
        else if (std::strcmp(argv[i], "--approve") == 0) checks.image = checks.approve = true;
        else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) checks.out = argv[++i];
        else if (std::strcmp(argv[i], "--zoom") == 0 && i + 1 < argc) zoom = std::strtof(argv[++i], nullptr);
        else if (std::strcmp(argv[i], "--resolution") == 0 && i + 1 < argc) resolution = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--version") == 0) {
            SDL_Log("MkUI %s", MKUI_VERSION);
            return 0;
        }
    }
    if (write.asked()) {
        write.project = project;
        return mkcontract::runWrite(write, {{".ui"}, [&](const std::string& text) { return mkui::tool::writeFindings(project, write.file, text, write.check); }});
    }
    if (taking) {
        if (project.empty()) {
            std::printf("--take needs --project <folder>\n");
            return 1;
        }
        return mkui::tool::takeValues(project, file, take, gameLang);
    }
    if (backdrop) {
        if (project.empty() || file.empty()) {
            std::printf("--take-backdrop needs --project <folder> and --file ui/<screen>.ui\n");
            return 1;
        }
        return mkui::tool::takeBackdrop(project, file, take);
    }
    if (convert) {
        if (project.empty()) {
            std::printf("--convert needs --project <folder>\n");
            return 1;
        }
        return mkui::tool::convertProject(project, write.dryRun);
    }
    if (!find.text.empty() || replacing || uiTests) {
        if (project.empty() || (!uiTests && find.text.empty())) {
            std::printf(uiTests ? "--ui-test needs --project <folder>\n" : "--find and --replace need --find <text> and --project <folder>\n");
            return 1;
        }
        return uiTests ? mkui::tool::uiTestCommand(project, uiTest) : mkui::tool::findCommand(project, find, replacing ? &replacement : nullptr, file, write.dryRun);
    }
    if (focusCheck || themeCheck) {
        if (project.empty()) {
            std::printf("%s needs --project <folder>\n", focusCheck ? "--focus-check" : "--theme-check");
            return 1;
        }
        return focusCheck ? mkui::tool::focusCheck(project, file) : mkui::tool::themeCheck(project);
    }
    if (checks.layout || checks.text || checks.image) {
        if (project.empty()) {
            std::printf("--layout-check, --text-check and --image-check need --project <folder>\n");
            return 1;
        }
        checks.only = file;
        checks.language = gameLang;
        return mkui::tool::screenChecks(project, checks);
    }
    mkui::tool::App app;
    if (!drive.empty()) { // no window, nothing of the user's read or written, and the clock of a 60 Hz screen
        SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE); // over the one of runSdlApp
        SDL_SetHintWithPriority(SDL_HINT_RENDER_DRIVER, "software", SDL_HINT_OVERRIDE);
        common.frames = 1000000;
        if (common.lang.empty()) common.lang = "en";
        if (!app.startDrive(drive)) {
            std::printf("--drive can't read %s\n", drive.c_str());
            return 1;
        }
    }
    mkkit::SdlAppHooks hooks;
    hooks.start = [&](const mkkit::SdlAppHost& host) {
        app.window = host.window;
        app.iconFont = host.iconFont;
        app.languageOverride = common.lang;
        app.init(host.renderer, project, file, resolution, common.userDir("MkUI"));
        app.shell().commandLine(common.commands, common.palette ? common.palette->c_str() : nullptr);
        if (!common.select.empty() && !app.selectByName(common.select)) SDL_Log("No node named %s", common.select.c_str());
        if (!gameLang.empty()) app.setGameLanguage(gameLang);
        if (!values.empty() && !app.pickValueSet(values)) SDL_Log("No value set named %s", values.c_str());
        if (zoom > 0.0f) app.setZoom(zoom);
        if (!show.empty()) app.showWindow(show);
        if (follow) app.followFirstGame();
        app.showCrash(host.crashReport);
    };
    hooks.requestQuit = [&] { app.requestQuit(); };
    hooks.done = [&] { return app.canQuit() || app.driveDone(); };
    hooks.frame = [&](double dt) { app.frame(drive.empty() ? dt : 1.0 / 60.0); }; // renders the preview into its own target before the window is drawn
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    const int code = mkkit::runSdlApp({.title = "MkUI", .width = 1500, .height = 900, .docking = true, .layoutName = "MkUI", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng), .version = MKUI_VERSION}, common, hooks);
    if (drive.empty() || code != 0) return code;
    const std::string error = !app.driveDone() ? "the Designer closed before the script's end" : app.driveError();
    if (error.empty()) std::printf("DRIVE OK %s\n", drive.c_str());
    else std::printf("DRIVE FAIL %s\n%s\n", drive.c_str(), error.c_str());
    return error.empty() ? 0 : 1;
}
