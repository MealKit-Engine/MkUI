// MkUI Designer executable: SDL3 window + SDL_Renderer + Dear ImGui (docking). The actual screen is App.
//   MkUI [--project <project folder>] [--file ui/menu.ui] [--select <node>] [--zoom 1.5] [--show Values] [--values <set>] [--follow] [--resolution N] [--lang <code>] [--game-lang <language>]
//         [--command <name>] [--palette <text>] [--frames N --capture <png>]
//   MkUI --write ui/menu.ui --from <text file> --project <project folder> [--base <text file>] [--dry-run]   the whole new text of a file, checked
//         first; --undo-write ui/menu.ui --project <project folder> [--dry-run] takes the last one back (mkcontract/Write.h)
//         --check-files --project <project folder> checks every .ui of the project, --check-file ui/menu.ui one, writing nothing
//   MkUI --focus-check|--theme-check --project <project folder>
//   MkUI --convert [--dry-run] --project <project folder>
//   MkUI --take [<set>] [--game-lang <language>] --project <project folder> [--file ui/menu.ui]
//   MkUI --take-backdrop [<set>] --project <project folder> --file ui/menu.ui
//   MkUI [--layout-check] [--text-check] [--image-check [--approve] [--out <folder>]] --project <project folder> [--file ui/menu.ui]
#include "App.h"
#include "Checks.h"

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

int main(int argc, char** argv) {
    if (const int code = mkcontract::runReferences(argc, argv); code >= 0) return code; // --uses, --rename-asset, --undo-rename: no window
    std::string project, file, show, values, take, gameLang;
    bool follow = false, taking = false, backdrop = false, focusCheck = false, themeCheck = false, convert = false;
    mkui::tool::CheckOptions checks;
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
        else if (std::strcmp(argv[i], "--follow") == 0) follow = true;
        else if (std::strcmp(argv[i], "--game-lang") == 0 && i + 1 < argc) gameLang = argv[++i];
        else if (std::strcmp(argv[i], "--take") == 0 || std::strcmp(argv[i], "--take-backdrop") == 0) {
            (std::strcmp(argv[i], "--take") == 0 ? taking : backdrop) = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') take = argv[++i];
        }
        else if (std::strcmp(argv[i], "--focus-check") == 0) focusCheck = true;
        else if (std::strcmp(argv[i], "--theme-check") == 0) themeCheck = true;
        else if (std::strcmp(argv[i], "--convert") == 0) convert = true;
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
        return mkui::tool::screenChecks(project, checks);
    }
    mkui::tool::App app;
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
    hooks.done = [&] { return app.canQuit(); };
    hooks.frame = [&](double dt) { app.frame(dt); }; // renders the preview into its own target before the window is drawn
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    return mkkit::runSdlApp({.title = "MkUI", .width = 1500, .height = 900, .docking = true, .layoutName = "MkUI", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng), .version = MKUI_VERSION}, common, hooks);
}
