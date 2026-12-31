// Checks of a project's screens without a window: cut texts, text size and contrast, approved pictures.
#include "Checks.h"

#include <mkcontract/Files.h>

#include "AppShared.h"

namespace mkui::tool {
namespace {

constexpr u32 kGameColor = rgba(38, 40, 46); // stands in for the game behind the UI, like in the preview
constexpr float kReferenceW = 1920.0f, kReferenceH = 1080.0f;

std::filesystem::path rulesPath(const std::string& project) { return pathOf(project) / "art" / "ui" / "checks.txt"; }
std::filesystem::path approvedFolder(const std::string& project) { return pathOf(project) / "art" / "ui" / "approved"; }

std::string sizeName(const CheckView& v) { return std::to_string(v.width) + "x" + std::to_string(v.height); }

} // namespace

// ---------------------------------------------------------------- Rules

bool CheckRules::allows(const std::string& file, const std::string& node, Issue issue) const {
    return std::find(allowed.begin(), allowed.end(), Allowed{file, node, issue}) != allowed.end();
}

CheckRules readRules(const std::string& project) {
    CheckRules rules;
    std::string text;
    if (!readText(rulesPath(project), text)) return rules;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        const std::vector<std::string> w = words(trim(line));
        float v = 0;
        if (w.size() == 2 && isNumber(w[1], v) && v >= 0) {
            if (w[0] == "minSize") rules.text.minSize = v;
            else if (w[0] == "contrast") rules.text.contrast = v;
            else if (w[0] == "largeSize") rules.text.largeSize = v;
            else if (w[0] == "largeContrast") rules.text.largeContrast = v;
        } else if (w.size() == 4 && w[0] == "allow") {
            for (size_t i = 0; i < std::size(kIssueNames); ++i)
                if (w[3] == kIssueNames[i]) rules.allowed.push_back({w[1], w[2], static_cast<Issue>(i)});
        }
    }
    return rules;
}

bool writeRules(const std::string& project, const CheckRules& rules) {
    const std::filesystem::path p = rulesPath(project);
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ostringstream out;
    out << "# What MkUI's checks ask of the screens (sizes in pixels on a 1920 x 1080 screen, contrast as WCAG counts it), not shipped\n";
    out << "minSize " << num(rules.text.minSize) << "\ncontrast " << num(rules.text.contrast) << "\nlargeSize " << num(rules.text.largeSize)
        << "\nlargeContrast " << num(rules.text.largeContrast) << "\n";
    for (const CheckRules::Allowed& a : rules.allowed) out << "allow " << a.file << " " << a.node << " " << kIssueNames[static_cast<size_t>(a.issue)] << "\n";
    return mkcontract::writeFile(mkcontract::utf8Of(p), out.str());
}

// ---------------------------------------------------------------- One view

ScreenChecker::ScreenChecker(const std::string& project) : m_project(project), m_ui(m_host, valueBinder()) {
    m_host.assets = pathOf(project) / "assets";
    m_host.quiet = true;
    m_host.loadBindings();
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) m_host.moduleAssets.push_back(module.path() / "assets");
    listAssets(m_host.assets / "ui", "ui/", {".ui"}, true, files);
    for (const std::filesystem::path& m : m_host.moduleAssets) listAssets(m / "ui", "ui/", {".ui"}, true, files);
    files.erase(std::unique(files.begin(), files.end()), files.end()); // listAssets sorts
    std::erase_if(files, [](const std::string& f) { return f == kThemeFile || f.rfind("ui/components/", 0) == 0; });
    languages = gameLanguages(m_host);
    language = gameLanguage(project, languages);
    if (languages.empty()) languages.emplace_back();
    rules = readRules(project);
}

const MadeUp& ScreenChecker::madeUp(const std::string& file) {
    if (const auto at = m_madeUp.find(file); at != m_madeUp.end()) return at->second;
    const CheckResult r = run({file, m_hasLanguage ? m_language : language, std::string(1, kPageMark), kResolutions[0].w, kResolutions[0].h}, false);
    return m_madeUp[file] = madeUpOf(r.doc, r.boxes);
}

std::vector<std::string> ScreenChecker::sets(const std::string& file) {
    std::vector<std::string> sets = valueSetsOf(m_project, file);
    if (sets.empty()) sets = madeUp(file).pages;
    if (sets.empty()) sets.emplace_back(); // everything on, and nothing in the way of anything else
    return sets;
}

Values ScreenChecker::valuesOf(const std::string& file, const std::string& set, const std::string& language) {
    if (set.empty() || set[0] != kPageMark) return savedValues(m_project, file, set, language);
    return set.size() == 1 ? Values{} : madeUp(file).of(set);
}

std::vector<CheckView> ScreenChecker::views(const std::string& file, bool everyResolution) {
    const std::vector<std::string> sets = this->sets(file);
    // The shapes few games have are asked of the screens that were made for them
    std::string text;
    bool shapes = false;
    DesignerHost host;
    host.assets = m_host.assets, host.moduleAssets = m_host.moduleAssets, host.quiet = true;
    if (everyResolution && (file == m_draftFile || host.readFile(file, text))) {
        host.themeDraft = m_host.themeDraft, host.hasThemeDraft = m_host.hasThemeDraft;
        Document doc;
        Theme theme;
        loadTheme(theme, host);
        parseDocument(file == m_draftFile ? m_draft : text, file, doc, host, &theme);
        shapes = std::any_of(doc.nodes.begin(), doc.nodes.end(), [](const Node& n) { return n.safeArea || !n.ats.empty(); });
    }
    std::vector<CheckView> out;
    for (const std::string& set : sets)
        for (const std::string& l : languages)
            for (const Resolution& r : kResolutions)
                if ((everyResolution && !r.look && (shapes || !r.shape)) || (r.w == kReferenceW && r.h == kReferenceH)) out.push_back({file, l, set, r.w, r.h});
    return out;
}

CheckResult ScreenChecker::run(const CheckView& view, bool measure) {
    CheckResult out;
    Values values = valuesOf(view.file, view.set, view.language); // first: may run the view with everything on
    if (!m_hasLanguage || m_language != view.language) {
        m_host.loadStrings(view.language);
        m_ui.setLocale(localeOf(view.language)); // its fonts and variants in the theme, numbers and dates
        m_language = view.language, m_hasLanguage = true;
    }
    m_ui.closeAll(); // nothing of the view before stays: transitions, scroll positions
    std::string text;
    if (view.file == m_draftFile) text = m_draft;
    else if (!m_host.readFile(view.file, text)) {
        out.issues.push_back({Issue::Error, {}, 0, "cannot read " + view.file, {}});
        return out;
    }
    Document doc;
    Theme theme;
    loadTheme(theme, m_host);
    parseDocument(text, view.file, doc, m_host, &theme);
    ValueModel model = modelOf(fieldsOf(doc, m_host), values);
    const ScreenId screen = m_ui.open(view.file);
    if (view.file == m_draftFile) m_ui.setDraft(screen, &m_draft);
    m_ui.bind(screen, model.model());
    m_viewport = {0, 0, static_cast<f32>(view.width), static_cast<f32>(view.height)};
    for (const Resolution& r : kResolutions)
        if (r.w == view.width && r.h == view.height) m_viewport = viewportOf(r);
    // A small board is a template the game draws in the world (a name tag): at its own size, not blown up to the screen, and what
    // hangs over its edge is still on the screen
    const bool inWorld = doc.boardW * 2.0f < kReferenceW && doc.boardH * 2.0f < kReferenceH;
    if (inWorld) {
        const f32 k = std::min(m_viewport.width / kReferenceW, m_viewport.height / kReferenceH);
        m_viewport.width = std::max(1.0f, std::round(doc.boardW * k)), m_viewport.height = std::max(1.0f, std::round(doc.boardH * k));
    }
    m_ui.update({}, m_viewport, 0.0);
    m_ui.render(); // makes the list rows
    m_ui.update({}, m_viewport, 10.0); // transitions and one-time animations are over
    m_quads = m_ui.render();
    out.boxes = m_ui.boxes(screen);
    out.info = m_ui.info(screen);
    for (const std::string& e : out.info.errors) out.issues.push_back({Issue::Error, {}, 0, e, {}});

    const AtlasPixels atlases = m_host.atlas();
    for (const TextFinding& f : checkTexts(out.boxes, m_quads, m_ui.quadBoxes(), out.info, m_viewport, rules.text, measure ? &atlases : nullptr, &m_picture)) {
        const NodeBox& b = out.boxes[f.box];
        const auto add = [&](std::vector<CheckIssue>& to, Issue issue) {
            if (!rules.allows(view.file, b.name, issue)) to.push_back({issue, b.name, b.node, {}, f});
        };
        if (f.cut) add(out.issues, Issue::Cut);
        if (f.offScreen && !inWorld) add(out.issues, Issue::Edge);
        if (!measure) continue;
        if (f.small) add(out.issues, Issue::Small);
        if (f.low) add(out.issues, Issue::Contrast);
        if (f.overGame) add(out.notes, Issue::Contrast);
    }
    if (measure)
        for (const AccessNode& a : m_ui.accessTree(screen)) {
            if (!a.focusable || !a.label.empty() || rules.allows(view.file, a.name, Issue::Label)) continue;
            const auto box = std::find_if(out.boxes.begin(), out.boxes.end(), [&](const NodeBox& b) { return b.name == a.name; });
            if (box != out.boxes.end() && std::none_of(out.notes.begin(), out.notes.end(), [&](const CheckIssue& i) { return i.issue == Issue::Label && i.docNode == box->node; }))
                out.notes.push_back({Issue::Label, a.name, box->node, {}, {}});
        }
    if (measure && !seeThrough) flatten(m_picture, kGameColor);
    m_ui.bind(screen, Model{}); // model goes away here
    out.doc = std::move(doc);
    return out;
}

Canvas ScreenChecker::thumbnail(u32 width) {
    Canvas out;
    const f32 k = std::min(1.0f, static_cast<f32>(width) / std::max(m_viewport.width, m_viewport.height));
    out.clear(static_cast<u32>(std::max(1.0f, std::round(m_viewport.width * k))), static_cast<u32>(std::max(1.0f, std::round(m_viewport.height * k))), kGameColor);
    const AtlasPixels atlases = m_host.atlas();
    std::vector<Quad> small;
    small.reserve(m_quads.size());
    for (const Quad& q : m_quads) small.push_back(scaledQuad(q, k));
    drawQuads(small, atlases, out);
    return out;
}

// ---------------------------------------------------------------- Approved pictures

std::filesystem::path approvedPath(const std::string& project, const CheckView& v) {
    return approvedFolder(project) / pathOf(screenStem(v.file) + (v.set.empty() ? "" : "." + v.set) + "." + (v.language.empty() ? "-" : v.language) + "." + sizeName(v) + ".png");
}

std::vector<CheckView> approvedViews(const std::string& project, const std::string& file) {
    std::vector<CheckView> out;
    const std::string stem = screenStem(file) + ".";
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(approvedFolder(project), ec)) {
        std::string name = utf8Of(e.path().filename());
        if (name.rfind(stem, 0) != 0 || !name.ends_with(".png")) continue;
        name = name.substr(stem.size() - 1, name.size() - stem.size() - 3); // ".tagger.ko.1920x1080": the set may have dots
        CheckView v{file, {}, {}, 0, 0};
        const size_t size = name.rfind('.');
        if (size == 0 || size == std::string::npos || std::sscanf(name.c_str() + size, ".%dx%d", &v.width, &v.height) != 2) continue;
        const size_t language = name.rfind('.', size - 1);
        if (language == std::string::npos) continue;
        v.language = name.substr(language + 1, size - language - 1);
        if (v.language == "-") v.language.clear();
        if (language > 0) v.set = name.substr(1, language - 1);
        out.push_back(std::move(v));
    }
    std::sort(out.begin(), out.end(), [](const CheckView& a, const CheckView& b) {
        return std::tie(a.set, a.language, a.width, a.height) < std::tie(b.set, b.language, b.width, b.height);
    });
    return out;
}

bool readPicture(const std::filesystem::path& path, Canvas& out) {
    SDL_Surface* loaded = SDL_LoadPNG(utf8Of(path).c_str());
    SDL_Surface* s = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : nullptr;
    SDL_DestroySurface(loaded);
    if (!s) return false;
    out.clear(static_cast<u32>(s->w), static_cast<u32>(s->h));
    for (u32 y = 0; y < out.height; ++y)
        std::memcpy(&out.pixels[static_cast<size_t>(y) * out.width * 4], static_cast<const u8*>(s->pixels) + static_cast<size_t>(y) * static_cast<size_t>(s->pitch), out.width * 4);
    SDL_DestroySurface(s);
    return true;
}

bool writePicture(const std::filesystem::path& path, const Canvas& picture) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    SDL_Surface* s = SDL_CreateSurfaceFrom(static_cast<int>(picture.width), static_cast<int>(picture.height), SDL_PIXELFORMAT_RGBA32,
                                           const_cast<u8*>(picture.pixels.data()), static_cast<int>(picture.width * 4));
    const bool ok = s && SDL_SavePNG(s, utf8Of(path).c_str());
    SDL_DestroySurface(s);
    return ok;
}

std::string changedPlaces(const PictureDiff& diff, const CheckResult& result, size_t most) {
    std::vector<std::string> names;
    for (const PictureRegion& r : diff.regions) {
        std::string name = nodeAround(result.boxes, result.info, r);
        if (name.empty()) name = std::to_string(r.x) + "," + std::to_string(r.y);
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(std::move(name));
    }
    std::string out;
    for (size_t i = 0; i < names.size() && i < most; ++i) out += (i ? ", " : "") + names[i];
    if (names.size() > most) out += " +" + std::to_string(names.size() - most);
    return out;
}

// ---------------------------------------------------------------- Command line

namespace {

std::string viewName(const CheckView& v) {
    return (v.language.empty() ? "" : v.language + " ") + sizeName(v) + (v.set.empty() ? "" : " (" + v.set + ")");
}
std::string hexOf(u32 c) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "#%02X%02X%02X", c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
    return buf;
}

struct Seen { // the same issue of the same node in several views is one line
    CheckIssue worst;
    std::string first, last; // the views with it
    int views = 0;
};
void note(std::vector<Seen>& seen, const CheckIssue& i, const CheckView& v) {
    for (Seen& s : seen)
        if (s.worst.issue == i.issue && s.worst.node == i.node && s.worst.text == i.text) {
            s.views += std::exchange(s.last, viewName(v)) != viewName(v); // a list has the node once per row
            if (i.issue == Issue::Contrast && i.finding.contrast < s.worst.finding.contrast) s.worst = i;
            if (i.issue == Issue::Small && i.finding.size < s.worst.finding.size) s.worst = i;
            return;
        }
    seen.push_back({i, viewName(v), viewName(v), 1});
}
void print(const std::vector<Seen>& seen, const CheckRules& rules, bool notes) {
    for (const Seen& s : seen) {
        const TextFinding& f = s.worst.finding;
        std::printf("  %s%s: ", notes ? "note: " : "", s.worst.node.empty() ? "screen" : s.worst.node.c_str());
        switch (s.worst.issue) {
        case Issue::Error: std::printf("%s", s.worst.text.c_str()); break;
        case Issue::Cut: std::printf("the text is cut"); break;
        case Issue::Edge: std::printf("runs over the edge of the screen"); break;
        case Issue::Small: std::printf("%.1f px, under %g", static_cast<double>(f.size), static_cast<double>(rules.text.minSize)); break;
        case Issue::Contrast:
            if (notes) std::printf("contrast %.1f to %.1f depending on the game behind it, %g needed", static_cast<double>(f.contrast), static_cast<double>(f.best), static_cast<double>(f.needed));
            else std::printf("contrast %.1f, %g needed (%s on %s)", static_cast<double>(f.best), static_cast<double>(f.needed), hexOf(f.color).c_str(), hexOf(f.behind).c_str());
            break;
        case Issue::Label: std::printf("a screen reader has no name for it (\"label\")"); break;
        }
        std::printf(" [%s%s]\n", s.first.c_str(), s.views > 1 ? (" and " + std::to_string(s.views - 1) + " more").c_str() : "");
    }
}

struct Tally {
    int screens = 0, failed = 0;
    void screen(const char* check, const std::string& file, size_t views, const std::vector<Seen>& seen, const std::vector<Seen>& notes, const CheckRules& rules) {
        ++screens, failed += !seen.empty();
        std::printf("%s %s %s: %zu view(s)\n", check, seen.empty() ? "ok" : "FAIL", file.c_str(), views);
        print(seen, rules, false);
        print(notes, rules, true);
    }
};

} // namespace

int screenChecks(const std::string& project, const CheckOptions& options) {
    ScreenChecker checker(project);
    std::vector<std::string> files = checker.files;
    if (!options.only.empty()) {
        std::string text;
        if (!readText(pathOf(project) / "assets" / pathOf(options.only), text) && std::find(files.begin(), files.end(), options.only) == files.end()) {
            std::printf("FAIL no file %s\n", options.only.c_str());
            return 1;
        }
        files = {options.only};
    }
    if (!options.language.empty()) {
        if (options.language != kPseudoLanguage && std::find(checker.languages.begin(), checker.languages.end(), options.language) == checker.languages.end()) {
            std::printf("FAIL no language %s\n", options.language.c_str());
            return 1;
        }
        checker.languages = {options.language};
    }
    if (files.empty()) {
        std::printf("FAIL no screens in %s\n", utf8Of(pathOf(project) / "assets" / "ui").c_str());
        return 1;
    }
    bool failed = false;
    if (options.layout || options.text) {
        Tally layout, text;
        for (const std::string& file : files) {
            const std::vector<CheckView> views = checker.views(file, options.layout);
            std::vector<Seen> cut, read, notes;
            size_t measured = 0;
            for (const CheckView& v : views) {
                const bool measure = options.text && v.width == kReferenceW && v.height == kReferenceH;
                measured += measure;
                const CheckResult r = checker.run(v, measure);
                for (const CheckIssue& i : r.issues) {
                    const bool reading = i.issue == Issue::Small || i.issue == Issue::Contrast;
                    if (reading || (i.issue == Issue::Error && !options.layout)) note(read, i, v);
                    else if (options.layout) note(cut, i, v);
                }
                for (const CheckIssue& i : r.notes) note(notes, i, v);
            }
            if (options.layout) layout.screen("LAYOUT", file, views.size(), cut, {}, checker.rules);
            if (options.text) text.screen("TEXT", file, measured, read, notes, checker.rules);
        }
        if (options.layout) std::printf("LAYOUT %s: %d screen(s), %d failed\n", layout.failed ? "FAIL" : "PASS", layout.screens, layout.failed);
        if (options.text) std::printf("TEXT %s: %d screen(s), %d failed\n", text.failed ? "FAIL" : "PASS", text.screens, text.failed);
        failed = layout.failed || text.failed;
    }
    if (options.image) {
        const std::filesystem::path out = options.out.empty() ? pathOf(project) / "build" / "ui-check" : pathOf(options.out);
        int same = 0, changed = 0, fresh = 0, gone = 0, errors = 0;
        for (const std::string& file : files) {
            // What is approved, and the views every screen should have: each value set in the game's language on a full HD screen
            const std::vector<CheckView> possible = checker.views(file, true), approved = approvedViews(project, file);
            std::vector<CheckView> views;
            for (const CheckView& v : possible)
                if ((v.language == checker.language || v.language == options.language) && v.width == kReferenceW && v.height == kReferenceH) views.push_back(v);
            for (const CheckView& v : approved) {
                const bool made = std::any_of(possible.begin(), possible.end(), [&](const CheckView& p) { return p.set == v.set && p.language == v.language; });
                if (!made) {
                    ++gone;
                    std::printf("IMAGE old %s %s: the screen has no such view anymore, delete %s\n", file.c_str(), viewName(v).c_str(), utf8Of(approvedPath(project, v)).c_str());
                } else if (std::find(views.begin(), views.end(), v) == views.end()) views.push_back(v);
            }
            for (const CheckView& v : views) {
                const std::filesystem::path path = approvedPath(project, v);
                const std::string name = file + " " + viewName(v);
                const CheckResult r = checker.run(v, true);
                if (const auto e = std::find_if(r.issues.begin(), r.issues.end(), [](const CheckIssue& i) { return i.issue == Issue::Error; }); e != r.issues.end()) {
                    ++errors;
                    std::printf("IMAGE FAIL %s: %s\n", name.c_str(), e->text.c_str());
                    continue;
                }
                Canvas before;
                const bool has = std::find(approved.begin(), approved.end(), v) != approved.end();
                if (has && !readPicture(path, before)) before = {}; // damaged: another size
                const PictureDiff d = has ? comparePictures(before, checker.picture()) : PictureDiff{};
                if (has && d.same()) {
                    ++same;
                    continue;
                }
                ++(has ? changed : fresh);
                std::string what = !has ? "no approved picture" : d.size ? "another size" : std::to_string(d.pixels) + " pixel(s) differ: " + changedPlaces(d, r);
                if (options.approve) {
                    if (writePicture(path, checker.picture())) what += ", approved now";
                    else ++errors, what += ", cannot write " + utf8Of(path);
                } else if (has) {
                    std::filesystem::path base = out / path.stem();
                    const std::filesystem::path now = pathOf(utf8Of(base) + ".png"), diff = pathOf(utf8Of(base) + ".diff.png");
                    const bool ok = writePicture(now, checker.picture()) && writePicture(diff, differencePicture(before, checker.picture()));
                    what += (ok ? " -> " : ", cannot write ") + utf8Of(diff);
                }
                std::printf("IMAGE %s %s: %s\n", !has ? "new" : options.approve ? "ok" : "FAIL", name.c_str(), what.c_str());
            }
        }
        const bool bad = errors > 0 || (changed > 0 && !options.approve);
        std::printf("IMAGE %s: %d the same, %d changed, %d without an approved picture, %d old, %d error(s)%s\n", bad ? "FAIL" : "PASS", same, changed, fresh, gone, errors,
                    options.approve ? "" : changed || fresh ? " (--approve accepts what the screens look like now)" : "");
        failed |= bad;
    }
    std::fflush(stdout);
    return failed ? 1 : 0;
}

} // namespace mkui::tool
