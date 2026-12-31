// Work on several files of a project: find and replace, click tests, diff and merge, guides (tool/FileWork.h).
#include "FileWork.h"

#include "AppShared.h"

#include "mkui/Pseudo.h"

#include <mkcontract/Files.h>

#include <set>

namespace mkui::tool {
namespace {

std::filesystem::path assetOf(const std::string& project, const std::string& name) { return pathOf(project) / "assets" / pathOf(name); }

struct ProjectFile {
    std::string name;
    std::filesystem::path path;
    bool module = false;
};
std::vector<ProjectFile> uiFilesOf(const std::string& project) { // the theme too
    std::vector<ProjectFile> out;
    const auto folder = [&](const std::filesystem::path& ui, const std::string& prefix, bool module) {
        std::vector<std::string> names;
        listAssets(ui, "", {".ui"}, true, names);
        for (const std::string& n : names) out.push_back({prefix + n, ui / pathOf(n), module});
    };
    folder(pathOf(project) / "assets" / "ui", "ui/", false);
    std::vector<std::filesystem::path> modules;
    std::error_code ec;
    for (const auto& m : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) modules.push_back(m.path());
    std::sort(modules.begin(), modules.end());
    for (const std::filesystem::path& m : modules) folder(m / "assets" / "ui", "modules/" + utf8Of(m.filename()) + "/ui/", true);
    return out;
}

bool readable(const std::string& name, const std::string& text) {
    if (name.ends_with("theme.ui")) return true; // no board
    Source s;
    return parseSource(text, s);
}

} // namespace

// ---------------------------------------------------------------- Several files in one step

bool writeEdits(const std::string& project, const FileEdits& edits, bool back, std::string& why) {
    for (const FileEdits::File& f : edits.files) {
        std::string now;
        if (!readText(assetOf(project, f.name), now)) {
            why = trf("Cannot read %s", f.name.c_str());
            return false;
        }
        if (now != (back ? f.after : f.before)) {
            why = trf("Nothing was changed: %s isn't what it was anymore", f.name.c_str());
            return false;
        }
    }
    const auto write = [&](const FileEdits::File& f, bool after) { return mkcontract::writeFile(mkcontract::utf8Of(assetOf(project, f.name)), after ? f.after : f.before); };
    for (size_t i = 0; i < edits.files.size(); ++i) {
        if (write(edits.files[i], !back)) continue;
        for (size_t k = 0; k <= i; ++k) write(edits.files[k], back);
        why = trf("Cannot write %s", edits.files[i].name.c_str());
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- Find and replace

std::vector<FoundFile> findInProject(const std::string& project, const FindOptions& options, const std::map<std::string, std::string>& drafts, const std::string& only) {
    std::vector<FoundFile> out;
    for (const ProjectFile& f : uiFilesOf(project)) {
        if (!only.empty() && f.name != only) continue;
        FoundFile found{f.name, f.module, {}, {}};
        if (const auto draft = drafts.find(f.name); draft != drafts.end()) found.text = draft->second;
        else if (!readText(f.path, found.text)) continue;
        found.hits = findText(found.text, options);
        if (!found.hits.empty()) out.push_back(std::move(found));
    }
    return out;
}

bool replaceFound(const std::vector<FoundFile>& found, const FindOptions& options, const std::string& with, const std::map<std::string, std::vector<bool>>& picked,
                  FileEdits& out, u32& places, std::string& why) {
    out.files.clear();
    places = 0;
    for (const FoundFile& f : found) {
        if (f.module) continue;
        const auto pick = picked.find(f.name);
        u32 done = 0;
        std::string text = replaceText(f.text, options, with, pick == picked.end() ? std::vector<bool>{} : pick->second, &done);
        if (!done || text == f.text) continue;
        if (readable(f.name, f.text) && !readable(f.name, text)) {
            why = trf("Nothing was changed: %s couldn't be read anymore", f.name.c_str());
            return false;
        }
        places += done;
        out.files.push_back({f.name, f.text, std::move(text)});
    }
    return true;
}

int findCommand(const std::string& project, const FindOptions& options, const std::string* with, const std::string& only, bool dryRun) {
    const std::vector<FoundFile> found = findInProject(project, options, {}, only);
    size_t hits = 0;
    for (const FoundFile& f : found)
        for (const FindHit& h : f.hits) ++hits, std::printf("%s:%u: %s\n", f.name.c_str(), h.line, h.shown.c_str());
    if (!with) {
        std::printf("FIND %zu place(s) in %zu file(s)\n", hits, found.size());
        std::fflush(stdout);
        return hits ? 0 : 1;
    }
    FileEdits edits;
    u32 places = 0;
    std::string why;
    const bool ok = replaceFound(found, options, *with, {}, edits, places, why) && (dryRun || writeEdits(project, edits, false, why));
    size_t modules = 0;
    for (const FoundFile& f : found) modules += f.module ? 1 : 0;
    if (ok) std::printf("REPLACE ok: %u place(s) in %zu file(s) %s%s\n", places, edits.files.size(), dryRun ? "would change" : "changed", modules ? ", modules' files stay as they are" : "");
    else std::printf("REPLACE FAIL: %s\n", why.c_str());
    std::fflush(stdout);
    return ok && places ? 0 : 1;
}

// ---------------------------------------------------------------- Two versions of a file

int diffCommand(const std::string& before, const std::string& after) {
    std::string a, b;
    for (const auto& [path, text] : {std::pair{&before, &a}, std::pair{&after, &b}})
        if (!readUi(pathOf(*path), *text)) {
            std::printf("DIFF FAIL: cannot read %s\n", path->c_str());
            return 2;
        }
    const std::vector<UiChange> changes = diffUi(a, b);
    for (const UiChange& c : changes) std::printf("%s\n", describe(c).c_str());
    if (changes.empty() && a != b) std::printf("only comments, blank lines or the order of properties differ\n");
    std::fflush(stdout);
    return changes.empty() ? 0 : 1;
}

int mergeCommand(const std::string& base, const std::string& ours, const std::string& theirs) {
    std::string b, o, t;
    if (!readUi(pathOf(ours), o) || !readUi(pathOf(theirs), t)) {
        std::printf("MERGE FAIL: cannot read %s\n", !readUi(pathOf(ours), o) ? ours.c_str() : theirs.c_str());
        return 2;
    }
    readUi(pathOf(base), b); // git gives an empty one when both sides added the file
    const UiMerge m = mergeUi(b, o, t, true);
    if (!m.readable) {
        std::printf("MERGE FAIL: one of the files can't be read as a .ui file; nothing was written\n");
        return 2;
    }
    if (!mkcontract::writeFile(mkcontract::utf8Of(pathOf(ours)), m.text)) {
        std::printf("MERGE FAIL: cannot write %s\n", ours.c_str());
        return 2;
    }
    for (const UiConflict& c : m.conflicts) {
        if (!c.note.empty()) std::printf("CONFLICT %s: %s\n", c.node.c_str(), c.note.c_str());
        else std::printf("CONFLICT %s: ours \"%s\", theirs \"%s\"\n", c.node.c_str(), c.ours.c_str(), c.theirs.c_str());
    }
    std::printf("MERGE %s: %zu conflict(s)%s\n", m.conflicts.empty() ? "ok" : "FAIL", m.conflicts.size(), m.conflicts.empty() ? "" : ", ours was kept (look for \"# merge:\" in the file)");
    std::fflush(stdout);
    return m.conflicts.empty() ? 0 : 1;
}

// ---------------------------------------------------------------- Click tests

std::filesystem::path uiTestPath(const std::string& project, const std::string& name) { return pathOf(project) / "art" / "ui" / "tests" / pathOf(name + ".uitest"); }

std::vector<std::string> uiTestNames(const std::string& project) {
    std::vector<std::string> out;
    listAssets(pathOf(project) / "art" / "ui" / "tests", "", {".uitest"}, false, out);
    std::sort(out.begin(), out.end());
    return out;
}

bool modelField(ValueModel& model, const std::string& path, std::string& value) {
    Value v;
    if (!valueBinder().resolve(model.model(), path, v) || !v.data) return false;
    switch (v.kind) {
    case ValueKind::Bool: value = *static_cast<const bool*>(v.data) ? "true" : "false"; return true;
    case ValueKind::Int: value = std::to_string(*static_cast<const i32*>(v.data)); return true;
    case ValueKind::Float: value = num(*static_cast<const f32*>(v.data)); return true;
    case ValueKind::String: value = *static_cast<const std::string*>(v.data); return true;
    default: break;
    }
    value.clear();
    valueBinder().format(v, value);
    return true;
}

bool setModelField(ValueModel& model, const std::string& path, const std::string& value) {
    Value v;
    if (!valueBinder().resolve(model.model(), path, v) || !v.data) return false;
    switch (v.kind) {
    case ValueKind::Bool: *static_cast<bool*>(v.data) = value == "true" || value == "1"; return true;
    case ValueKind::Int: *static_cast<i32*>(v.data) = std::atoi(value.c_str()); return true;
    case ValueKind::Float: *static_cast<f32*>(v.data) = std::strtof(value.c_str(), nullptr); return true;
    case ValueKind::String: *static_cast<std::string*>(v.data) = value; return true;
    default: return false;
    }
}

std::vector<UiTestFailure> runProjectTest(const std::string& project, const UiTest& test, const std::map<std::string, std::string>& drafts) {
    ScreenChecker checker(project); // its values and languages are the ones the checks see
    const std::string language = !test.language.empty() ? test.language : checker.language;
    DesignerHost host;
    host.assets = pathOf(project) / "assets", host.quiet = true, host.drafts = drafts;
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) host.moduleAssets.push_back(module.path() / "assets");
    host.loadBindings();
    host.loadStrings(language);
    std::string text;
    if (!host.readFile(test.screen, text)) return {{0, "cannot read " + test.screen}};
    const std::vector<std::string> sets = checker.sets(test.screen);
    if (!test.values.empty() && std::find(sets.begin(), sets.end(), test.values) == sets.end()) return {{0, "there is no value set " + test.values}};
    Values values = checker.valuesOf(test.screen, !test.values.empty() ? test.values : sets.front(), language);
    Document doc;
    Theme theme;
    loadTheme(theme, host);
    parseDocument(text, test.screen, doc, host, &theme);
    const std::vector<App::FakeField> fields = fieldsOf(doc, host);
    std::vector<UiTestFailure> out;
    for (const auto& [field, value] : test.set) values[field] = value;
    ValueModel model = modelOf(fields, values);
    for (const auto& [field, value] : test.set) {
        std::string now;
        if (!modelField(model, field, now)) out.push_back({0, "the screen shows no field " + field});
    }
    System ui(host, valueBinder());
    ui.setLocale(localeOf(language));
    const ScreenId screen = ui.open(test.screen);
    ui.bind(screen, model.model());
    UiTestValues access;
    access.set = [&](const std::string& field, const std::string& value) { return setModelField(model, field, value); };
    access.get = [&](const std::string& field, std::string& value) { return modelField(model, field, value); };
    for (UiTestFailure& f : runUiTest(test, ui, screen, access)) out.push_back(std::move(f));
    return out;
}

std::vector<UiTestFailure> runProjectTestFile(const std::string& project, const std::string& name, const std::map<std::string, std::string>& drafts) {
    std::string text;
    if (!readText(uiTestPath(project, name), text)) return {{0, "cannot read " + utf8Of(uiTestPath(project, name))}};
    UiTest test;
    std::vector<std::string> errors;
    if (parseUiTest(text, test, &errors)) return runProjectTest(project, test, drafts);
    std::vector<UiTestFailure> out;
    for (const std::string& e : errors) out.push_back({0, e});
    return out;
}

int uiTestCommand(const std::string& project, const std::string& only) {
    std::vector<std::string> names = uiTestNames(project);
    if (!only.empty()) std::erase_if(names, [&](const std::string& n) { return n != only; });
    if (names.empty()) {
        std::printf("UITEST FAIL no %s in %s\n", only.empty() ? "tests" : ("test " + only).c_str(), utf8Of(uiTestPath(project, "x").parent_path()).c_str());
        return 1;
    }
    size_t failed = 0;
    for (const std::string& name : names) {
        const std::vector<UiTestFailure> failures = runProjectTestFile(project, name);
        failed += failures.empty() ? 0 : 1;
        std::printf("UITEST %s %s\n", failures.empty() ? "ok" : "FAIL", name.c_str());
        for (const UiTestFailure& f : failures) std::printf("  %s%s\n", f.line ? ("line " + std::to_string(f.line) + ": ").c_str() : "", f.text.c_str());
    }
    std::printf("UITEST %s: %zu test(s), %zu failed\n", failed ? "FAIL" : "PASS", names.size(), failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

// ---------------------------------------------------------------- Guides and locked nodes

namespace {
std::filesystem::path notesPath(const std::string& project) { return pathOf(project) / "art" / "ui" / "guides.txt"; }
} // namespace

ProjectNotes readNotes(const std::string& project) {
    ProjectNotes out;
    std::string text;
    if (!readText(notesPath(project), text)) return out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        const std::vector<std::string> w = words(trim(line));
        float at = 0;
        if (w.size() == 4 && w[0] == "guide" && (w[2] == "x" || w[2] == "y") && isNumber(w[3], at)) (w[2] == "x" ? out[w[1]].down : out[w[1]].across).push_back(at);
        else if (w.size() == 3 && w[0] == "lock") out[w[1]].locked.push_back(w[2]);
    }
    return out;
}

bool writeNotes(const std::string& project, const ProjectNotes& notes) {
    std::string out = "# MkUI: guide lines (board units) and locked nodes of the screens, not shipped\n";
    bool any = false;
    for (const auto& [screen, n] : notes) {
        for (const float x : n.down) out += "guide " + screen + " x " + num(x) + "\n";
        for (const float y : n.across) out += "guide " + screen + " y " + num(y) + "\n";
        for (const std::string& l : n.locked) out += "lock " + screen + " " + l + "\n";
        any |= !n.empty();
    }
    std::error_code ec;
    if (!any) return std::filesystem::remove(notesPath(project), ec), !ec;
    std::filesystem::create_directories(notesPath(project).parent_path(), ec);
    return mkcontract::writeFile(mkcontract::utf8Of(notesPath(project)), out);
}

// ---------------------------------------------------------------- Sounds

std::vector<std::string> soundEvents(const std::string& project) {
    std::set<std::string> names;
    std::vector<std::filesystem::path> folders = {pathOf(project) / "assets"};
    std::error_code ec;
    for (const auto& m : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) folders.push_back(m.path() / "assets");
    for (const std::filesystem::path& folder : folders) {
        std::vector<std::string> files;
        listAssets(folder, "", {".events"}, true, files);
        for (const std::string& f : files) {
            std::string text;
            if (!readText(folder / pathOf(f), text)) continue;
            std::istringstream in(text);
            for (std::string line; std::getline(in, line);)
                if (const std::vector<std::string> w = words(trim(line)); w.size() >= 2 && w[0] == "event") names.insert(w[1]);
        }
    }
    return {names.begin(), names.end()};
}

std::vector<UnknownSound> unknownSounds(const std::string& project) {
    std::vector<UnknownSound> out;
    const std::vector<std::string> events = soundEvents(project);
    if (events.empty()) return out;
    for (const ProjectFile& f : uiFilesOf(project)) {
        std::string text;
        if (!readUi(f.path, text)) continue;
        std::istringstream in(text);
        u32 number = 0;
        for (std::string line; std::getline(in, line);) {
            ++number;
            const std::vector<std::string> w = words(trim(line));
            if (w.size() == 3 && w[0] == "sound" && w[2] != "none" && w[2][0] != '@' && !std::binary_search(events.begin(), events.end(), w[2])) out.push_back({f.name, w[2], number});
        }
    }
    return out;
}

} // namespace mkui::tool
