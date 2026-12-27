// MkUI --convert: the .ui files of a project written in the version of the format this program writes (include/mkui/Format.h).
#include "AppShared.h"
#include "Checks.h"

#include <mkcontract/Files.h>

namespace mkui::tool {

int convertProject(const std::string& project, bool dryRun, FormatRead (*upgrade)(std::string& text)) {
    int converted = 0, same = 0, failed = 0;
    const auto folder = [&](const std::filesystem::path& ui, const std::string& prefix) {
        std::vector<std::string> names;
        listAssets(ui, "", {".ui"}, true, names);
        for (const std::string& n : names) {
            const std::string name = prefix + n;
            std::string text;
            const char* why = nullptr;
            FormatRead read = FormatRead::NotUi;
            if (!readText(ui / pathOf(n), text)) why = "cannot read it";
            else read = upgrade(text);
            if (!why && read == FormatRead::Current) {
                ++same;
                continue;
            }
            if (!why && read == FormatRead::Newer) why = "written by a newer MkUI";
            else if (!why && read == FormatRead::NotUi) why = "not a .ui file";
            else if (!why && read == FormatRead::NoWay) why = "this MkUI can't read its version";
            else if (!why && !dryRun && !mkcontract::writeFile(mkcontract::utf8Of(ui / pathOf(n)), text)) why = "cannot write it";
            if (why) ++failed, std::printf("CONVERT FAIL %s: %s\n", name.c_str(), why);
            else ++converted, std::printf("CONVERT ok %s%s\n", name.c_str(), dryRun ? " (not written)" : "");
        }
    };
    const std::filesystem::path root = pathOf(project);
    std::error_code ec;
    if (!std::filesystem::is_directory(root / "assets" / "ui", ec)) {
        std::printf("CONVERT FAIL no assets/ui folder in %s\n", project.c_str());
        return 1;
    }
    folder(root / "assets" / "ui", "ui/");
    for (const auto& module : std::filesystem::directory_iterator(root / "modules", ec))
        folder(module.path() / "assets" / "ui", "modules/" + utf8Of(module.path().filename()) + "/ui/");
    std::printf("CONVERT %s: %d file(s) %s, %d already in version %u, %d failed\n", failed ? "FAIL" : "PASS", converted, dryRun ? "to convert" : "converted", same, static_cast<unsigned>(kUiFormat), failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

} // namespace mkui::tool
