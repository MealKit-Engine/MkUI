// MkUI Designer executable: SDL3 window + SDL_Renderer + Dear ImGui (docking). The actual screen is App.
//   MkUI [--project <project folder>] [--file ui/menu.ui] [--select <node>] [--zoom 1.5] [--show Values] [--values <set>] [--follow] [--resolution N] [--lang ko|en]
//         [--command <name>] [--palette <text>] [--frames N --capture <png>]
#include "App.h"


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
    std::string project, file, show, values;
    bool follow = false, focusCheck = false;
    float zoom = 1.0f;
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    int resolution = 0;
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--file") == 0 && i + 1 < argc) file = argv[++i];
        else if (std::strcmp(argv[i], "--show") == 0 && i + 1 < argc) show = argv[++i];
        else if (std::strcmp(argv[i], "--values") == 0 && i + 1 < argc) values = argv[++i];
        else if (std::strcmp(argv[i], "--follow") == 0) follow = true;
        else if (std::strcmp(argv[i], "--focus-check") == 0) focusCheck = true;
        else if (std::strcmp(argv[i], "--zoom") == 0 && i + 1 < argc) zoom = std::strtof(argv[++i], nullptr);
        else if (std::strcmp(argv[i], "--resolution") == 0 && i + 1 < argc) resolution = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--version") == 0) {
            SDL_Log("MkUI %s", MKUI_VERSION);
            return 0;
        }
    }
    if (focusCheck) {
        if (project.empty()) {
            std::printf("--focus-check needs --project <folder>\n");
            return 1;
        }
        return mkui::tool::focusCheck(project, file);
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
        if (!values.empty() && !app.pickValueSet(values)) SDL_Log("No value set named %s", values.c_str());
        if (zoom > 0.0f) app.setZoom(zoom);
        if (!show.empty()) app.showWindow(show);
        if (follow) app.followFirstGame();
    };
    hooks.requestQuit = [&] { app.requestQuit(); };
    hooks.done = [&] { return app.canQuit(); };
    hooks.frame = [&](double dt) { app.frame(dt); }; // renders the preview into its own target before the window is drawn
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    return mkkit::runSdlApp({.title = "MkUI", .width = 1500, .height = 900, .docking = true, .layoutName = "MkUI", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng)}, common, hooks);
}
