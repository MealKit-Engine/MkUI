// MkUI window: designer host, setup, files, undo, commands, menus, Files and Tree panels.
#include "AppShared.h"
#include "FileWork.h"
#include "Checks.h"

#include <mkcontract/Files.h>

namespace mkui::tool {

// ---------------------------------------------------------------- Host

DesignerHost::DesignerHost() : glyphs(static_cast<size_t>(kAtlasSize) * kAtlasSize), images(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4), dirty{std::vector<Region>(1), std::vector<Region>(1)} {}

// Like the engine's assetFilePath: "modules/<name>/ui/x.ui" is in that module's own assets folder
std::filesystem::path DesignerHost::assetFile(const std::string& path) const {
    const std::string modules = "modules/";
    const size_t slash = path.rfind(modules, 0) == 0 ? path.find('/', modules.size()) : std::string::npos;
    if (slash == std::string::npos) return assets / pathOf(path);
    return assets.parent_path() / pathOf(path.substr(0, slash)) / "assets" / pathOf(path.substr(slash + 1));
}

bool DesignerHost::readFile(const std::string& path, std::string& out) {
    if (path == kPlaceholderImage) { // decodeImage draws it
        out = path;
        return true;
    }
    if (hasThemeDraft && path == kThemeFile) {
        out = themeDraft;
        return true;
    }
    if (const auto draft = drafts.find(path); draft != drafts.end()) {
        out = draft->second;
        return true;
    }
    if (readText(assetFile(path), out)) return true;
    return std::any_of(moduleAssets.begin(), moduleAssets.end(), [&](const std::filesystem::path& m) { return readText(m / pathOf(path), out); });
}

u64 DesignerHost::fileTime(const std::string& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(assetFile(path), ec);
    if (ec) return 0;
    return static_cast<u64>(t.time_since_epoch().count()) | 1u;
}

std::vector<std::string> DesignerHost::listFiles(const std::string& folder, const char* extension) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(assets / pathOf(folder), ec))
        if (e.is_regular_file() && utf8Of(e.path().extension()) == extension) out.push_back(utf8Of(e.path().filename()));
    std::sort(out.begin(), out.end());
    return out;
}

void DesignerHost::log(LogLevel level, const std::string& message) {
    if (quiet) return;
    SDL_Log("%s%s", level == LogLevel::Warn ? "warn: " : "", message.c_str());
    if (level == LogLevel::Warn && std::find(warnings.begin(), warnings.end(), message) == warnings.end()) {
        if (warnings.size() >= 100) warnings.erase(warnings.begin());
        warnings.push_back(message);
    }
}

const std::string& DesignerHost::text(const std::string& key) {
    auto it = strings.find(key);
    return it == strings.end() ? key : it->second;
}

bool DesignerHost::decodeImage(const std::string& bytes, u32& width, u32& height, std::vector<u8>& rgba) {
    if (bytes == kPlaceholderImage) { // a faint box with a cross; white, so the node's tint colors it
        constexpr u32 kSide = 128, kLine = 2;
        width = height = kSide;
        rgba.assign(static_cast<size_t>(kSide) * kSide * 4, 255);
        for (u32 y = 0; y < kSide; ++y)
            for (u32 x = 0; x < kSide; ++x) {
                const bool edge = std::min(x, y) < kLine || std::max(x, y) >= kSide - kLine;
                const bool cross = std::max(x, y) - std::min(x, y) < kLine || (x + y + kLine > kSide - 1 && x + y < kSide - 1 + kLine);
                rgba[(static_cast<size_t>(y) * kSide + x) * 4 + 3] = edge ? 110 : cross ? 55 : 25;
            }
        return true;
    }
    return decodePicture(bytes, width, height, rgba);
}

// The game gives a "live:" picture while it runs: here it is the same box a picture without a value has
bool DesignerHost::standInPicture(const std::string&, u32& width, u32& height, std::vector<u8>& rgba) {
    return decodeImage(kPlaceholderImage, width, height, rgba);
}

void DesignerHost::uploadAtlas(AtlasKind atlas, u32 x, u32 y, u32 w, u32 h, const u8* pixels) {
    const size_t k = atlas == AtlasKind::Glyphs ? 0 : 1, page = x / kAtlasSize, pageBytes = static_cast<size_t>(kAtlasSize) * kAtlasSize * (k == 0 ? 1 : 4);
    x %= kAtlasSize;
    const u32 bpp = k == 0 ? 1 : 4;
    std::vector<u8>& dst = k == 0 ? glyphs : images;
    if (dirty[k].size() <= page) dirty[k].resize(page + 1), dst.resize((page + 1) * pageBytes);
    for (u32 row = 0; row < h && y + row < kAtlasSize; ++row)
        std::memcpy(&dst[page * pageBytes + (static_cast<size_t>(y + row) * kAtlasSize + x) * bpp], pixels + static_cast<size_t>(row) * w * bpp,
                    std::min(w, kAtlasSize - x) * bpp);
    Region& d = dirty[k][page];
    d.x0 = std::min(d.x0, static_cast<int>(x)), d.y0 = std::min(d.y0, static_cast<int>(y));
    d.x1 = std::max(d.x1, static_cast<int>(std::min(x + w, kAtlasSize))), d.y1 = std::max(d.y1, static_cast<int>(std::min(y + h, kAtlasSize)));
}

// "action <name> [kind]", then its fields (the engine's input/Actions.h)
void DesignerHost::loadBindings() {
    bindings.clear();
    std::string text;
    if (!readText(assets / "input.bindings", text)) return;
    std::istringstream in(text);
    Binding* at = nullptr;
    for (std::string line; std::getline(in, line);) {
        const std::vector<std::string> w = words(trim(line));
        if (w.empty() || w[0][0] == '#') continue;
        if (w[0] == "action" && w.size() >= 2) {
            at = &bindings[w[1]];
            *at = {};
            if (w.size() > 2) at->kind = w[2];
            continue;
        }
        if (!at) continue;
        std::string* field = w[0] == "keys" ? &at->keys : w[0] == "mouse" ? &at->mouse : w[0] == "pad" ? &at->pad : nullptr;
        if (field) *field = trim(trim(line).substr(w[0].size()));
    }
}

bool DesignerHost::actionInputs(const std::string& action, std::string& inputs) {
    const auto it = bindings.find(action);
    if (it == bindings.end()) return false;
    inputs = bindingInputs(it->second.kind, it->second.keys, it->second.mouse, it->second.pad, gamepad);
    return true;
}

bool DesignerHost::clipboard(std::string& text) {
    const char* held = ImGui::GetClipboardText();
    text = held ? held : "";
    return !text.empty();
}
void DesignerHost::setClipboard(const std::string& text) { ImGui::SetClipboardText(text.c_str()); }

bool DesignerHost::loadStrings(const std::string& language) {
    strings.clear();
    if (language.empty()) return false;
    if (language == kPseudoLanguage) { // made of the first language: what a translation might look like
        const std::vector<std::string> all = gameLanguages(*this);
        const std::string from = std::find(all.begin(), all.end(), "en") != all.end() ? "en" : gameLanguage(utf8Of(assets.parent_path()), all);
        if (from.empty() || !loadStrings(from)) return false;
        for (auto& [key, value] : strings) {
            std::string made;
            pseudoText(value, made);
            value = std::move(made);
        }
        return true;
    }
    std::error_code ec;
    const std::filesystem::path name = pathOf(language + ".txt");
    std::vector<std::filesystem::path> modules;
    for (const auto& m : std::filesystem::directory_iterator(assets.parent_path() / "modules", ec)) modules.push_back(m.path() / "assets");
    std::sort(modules.rbegin(), modules.rend()); // on a key in several modules, the first by name wins, like in the engine
    for (const std::filesystem::path& m : modules) readStrings(m / "strings" / name);
    return readStrings(assets / "strings" / name); // last: the project's own text replaces a module's
}

bool DesignerHost::readStrings(const std::filesystem::path& file) {
    std::string text;
    if (!readText(file, text)) return false;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == '@') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string value = trim(line.substr(eq + 1)), unescaped;
        for (size_t i = 0; i < value.size(); ++i) {
            if (value[i] == '\\' && i + 1 < value.size() && value[i + 1] == 'n') unescaped += '\n', ++i;
            else unescaped += value[i];
        }
        strings[trim(line.substr(0, eq))] = unescaped;
    }
    return true;
}

// ---------------------------------------------------------------- App

bool App::init(SDL_Renderer* renderer, const std::string& projectDir, const std::string& file, int resolution, const std::string& userDir) {
    buildCommands(userDir);
    mkkit::loadLanguage();
    if (!languageOverride.empty()) setLanguage(languageOverride);
    m_renderer = renderer;
    m_remember = !userDir.empty();
    m_userDir = userDir;
    if (std::string folded; !userDir.empty() && readText(pathOf(userDir) / "folded.txt", folded)) {
        std::istringstream in(folded);
        for (std::string line; std::getline(in, line);)
            if (!trim(line).empty()) m_folded.push_back(trim(line));
    }
    m_icons.setRenderer(renderer);
    m_picker.icon = [this](const mkcontract::ProjectInfo& p) { return m_icons.get(p); };
    m_picker.iconFont = iconFont;
    m_picker.self = "MkUI";
    m_picker.launch = [this](const std::string& name, const std::vector<std::string>& args) {
        std::string error;
        if (!mkkit::launch(args, error)) notify(trf("Cannot start %s: %s", name.c_str(), error.c_str()), true);
    };
    SDL_InitSubSystem(SDL_INIT_GAMEPAD); // Interact moves the focus with one; without it the arrow keys do
    m_resolution = std::clamp(resolution, 0, static_cast<int>(std::size(kResolutions)) - 1);
    if (!projectDir.empty() && openProject(projectDir) && !file.empty()) openFile(file);
    return true;
}

void App::shutdown() {
    m_recovery.close();
    closeChecks();
    closeScreens();
    dropBefore();
    m_icons.clear();
    m_penpot.stop();
    if (m_ui) m_ui->closeAll();
    m_ui.reset();
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    for (const MaskedRun& r : m_maskedRuns)
        if (r.texture) SDL_DestroyTexture(r.texture);
    m_maskedRuns.clear();
    for (std::vector<SDL_Texture*>* list : {&m_atlasTextures[0], &m_atlasTextures[1], &m_layers, &m_shrunk, &m_blurred}) dropTextures(*list);
    for (SDL_Texture* t : {m_target, m_backdrop.texture})
        if (t) SDL_DestroyTexture(t);
}

std::string App::title() const {
    std::string t = "MkUI";
    if (!m_file.empty()) t += " - " + m_file + (unsaved() ? " *" : "");
    if (!m_project.empty()) t += " (" + utf8Of(pathOf(m_project).filename()) + ")";
    return t;
}

void App::setPendingProject(const std::string& dir) {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_dialogProject = dir;
}

bool App::selectByName(const std::string& name) {
    if (m_source.root.children.empty()) return false;
    Path path;
    // depth first through the board
    struct Walk {
        const std::string& name;
        Path& path;
        bool operator()(const SourceNode& n) {
            if (n.name == name) return true;
            for (u32 i = 0; i < n.children.size(); ++i) {
                path.push_back(i);
                if ((*this)(n.children[i])) return true;
                path.pop_back();
            }
            return false;
        }
    } walk{name, path};
    if (!walk(m_source.root.children[0])) return false;
    select(std::move(path));
    return true;
}

bool App::openProject(const std::string& dir) {
    std::error_code ec;
    const std::filesystem::path assets = pathOf(dir) / "assets";
    if (!std::filesystem::is_directory(assets / "ui", ec)) {
        if (std::filesystem::is_directory(pathOf(dir), ec)) m_startHere = dir; // a new folder: ask before writing in it
        else notify(trf("Cannot open %s: %s", dir.c_str(), tr("there is no such folder")), true);
        return false;
    }
    closeChecks();
    closeScreens();
    dropBefore();
    m_pen.path.subs.clear(), m_pen.drawing = false, m_pen.anchor = -1;
    m_flowTrail.clear(), m_flowNext.clear();
    if (m_ui) m_ui->closeAll();
    m_ui.reset();
    m_project = dir;
    mkkit::crashInfo("project", dir);
    loadFlow();
    mkcontract::readProject(dir, m_info); // without mealkit.project the folder's name is shown
    if (m_remember && m_info.valid) mkcontract::addRecentProject(dir);
    m_host.assets = assets;
    m_host.warnings.clear();
    forgetTabs();
    m_file.clear(), m_text.clear(), m_savedText.clear();
    m_screen = kNoScreen;
    m_focusMap = {};
    clearSelection();
    m_history.clear();
    m_themeStyle.clear();
    m_useFiles.clear();
    m_languages = gameLanguages(m_host);
    m_language = gameLanguage(m_project, m_languages);
    m_host.loadStrings(m_language);
    m_host.loadBindings();
    m_timeline = {};
    loadThemeFile();
    m_ui = std::make_unique<System>(m_host, valueBinder());
    m_ui->setLocale(localeOf(m_language));
    m_eyes.variants.clear();
    applyEyes();
    m_fontList = fontList();
    scanFiles();
    startPenpot();
    m_recovery.open(m_userDir, m_project);
    closeWork();
    return true;
}

std::string App::fontList() const {
    std::vector<std::string> found;
    std::error_code ec;
    for (const auto& f : std::filesystem::directory_iterator(m_host.assets / "fonts", ec)) {
        const std::string extension = utf8Of(f.path().extension());
        if (extension != ".ttf" && extension != ".otf") continue;
        const auto time = static_cast<long long>(f.last_write_time(ec).time_since_epoch().count()); // 128 bits with libc++
        found.push_back(utf8Of(f.path().filename()) + " " + std::to_string(time) + " " + std::to_string(f.file_size(ec)));
    }
    std::sort(found.begin(), found.end());
    std::string all;
    for (const std::string& f : found) all += f + "\n";
    return all;
}

bool App::lacksFonts() const { return !m_project.empty() && m_fontList.empty(); }

// The runtime reads the fonts once, so a change of them makes a new one
void App::checkFonts() {
    if (m_project.empty() || m_time - m_fontCheck < 1.0) return;
    m_fontCheck = m_time;
    std::string now = fontList();
    if (now == m_fontList) return;
    m_fontList = std::move(now);
    closeChecks();
    closeScreens();
    dropBefore();
    m_ui->closeAll();
    m_ui = std::make_unique<System>(m_host, valueBinder());
    m_ui->setLocale(localeOf(m_language));
    m_eyes.variants.clear();
    applyEyes();
    m_host.warnings.clear();
    m_screen = kNoScreen;
    refreshAssets();
    if (m_file.empty()) return;
    m_screen = m_ui->open(m_file);
    loadValues();
    textChanged();
}

void App::addStarterFiles() {
    if (m_project.empty()) return;
    const char* base = SDL_GetBasePath();
    const std::filesystem::path from = pathOf(base ? base : ""), fonts = m_host.assets / "fonts";
    std::error_code ec;
    std::filesystem::create_directories(fonts, ec);
    for (const char* name : {"Pretendard-Regular.ttf", "Pretendard-SemiBold.ttf", "Pretendard-LICENSE.txt"}) {
        if (std::filesystem::exists(fonts / name, ec)) continue;
        if (!std::filesystem::copy_file(from / name, fonts / name, ec)) {
            notify(trf("Cannot write %s", (std::string("assets/fonts/") + name).c_str()), true);
            return;
        }
    }
    const std::filesystem::path theme = m_host.assets / pathOf(kThemeFile);
    if (!std::filesystem::exists(theme, ec)) {
        const std::string text = uiFormatLine() + "\ncolor accent #3B6FE0\ncolor accentHover #5585F0\ncolor accentPressed #2C58B8\ncolor panel #1B2130E6\ncolor text #FFFFFF\nnumber gap 12\n";
        if (!mkcontract::writeFile(mkcontract::utf8Of(theme), text)) {
            notify(trf("Cannot write %s", kThemeFile), true);
            return;
        }
        loadThemeFile();
    }
    m_fontCheck = -10.0;
    checkFonts();
    notify(tr("Added the font Pretendard to assets/fonts"));
}

// A folder without assets/ui (a new or a non-UI project): offer to start screens in it instead of only refusing
void App::drawStartHereDialog() {
    const std::string id = std::string(tr("Start screens here?")) + "###starthere";
    if (!m_startHere.empty() && !ImGui::IsPopupOpen(id.c_str())) ImGui::OpenPopup(id.c_str());
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(id.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text(tr("This folder has no screens yet: %s"), m_startHere.c_str());
    ImGui::TextUnformatted(tr("MkUI keeps screens in assets/ui. Make that folder to start."));
    if (mkkit::actionButton(kIconAdd, tr("Start screens here"), {.primary = true, .iconFont = iconFont})) {
        const std::string dir = std::exchange(m_startHere, {});
        std::error_code ec;
        std::filesystem::create_directories(pathOf(dir) / "assets" / "ui", ec);
        if (ec) notify(trf("Cannot write %s", "assets/ui"), true);
        else setPendingProject(dir);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) {
        m_startHere.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Penpot plugin import server for this project. The token is kept per project in the user's MkUI folder so the plugin's install
// address stays the same between runs (DECISIONS 2026-11-12 "The MkUI Designer serves the Penpot plugin")
void App::startPenpot() {
    m_penpot.stop();
    PenpotProject p;
    p.dir = pathOf(m_project);
    p.name = utf8Of(p.dir.filename());
    p.language = m_language;
    std::string settings;
    if (readText(p.dir / "mealkit.project", settings)) { // "language ko": the table new string keys go to
        std::istringstream in(settings);
        for (std::string line; std::getline(in, line);) {
            line = trim(line);
            if (line.rfind("language ", 0) == 0) p.language = trim(line.substr(9));
            if (line.rfind("name ", 0) == 0) p.name = trim(line.substr(5));
        }
    }
    const char* base = SDL_GetBasePath();
    p.pluginDir = pathOf(base ? base : "") / "penpot";
    std::filesystem::path tokens;
    if (char* pref = SDL_GetPrefPath("MealKit", "MkUI")) {
        tokens = pathOf(pref) / "penpot-tokens.txt";
        SDL_free(pref);
    }
    std::string text;
    std::vector<std::string> lines;
    if (!tokens.empty() && readText(tokens, text)) { // "<token> <project folder>"
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            line = trim(line);
            if (line.empty()) continue;
            lines.push_back(line);
            const size_t sp = line.find(' ');
            if (sp != std::string::npos && line.substr(sp + 1) == m_project) p.token = line.substr(0, sp);
        }
    }
    if (!m_penpot.start(p)) {
        m_host.warnings.push_back("Penpot plugin: no free local port (27240-27249)");
        return;
    }
    if (p.token.empty() && !tokens.empty()) { // remember the new one
        const std::string url = m_penpot.pluginUrl();
        const size_t a = url.find('/', 8) + 1;
        lines.push_back(url.substr(a, url.find('/', a) - a) + " " + m_project);
        std::string text;
        for (const std::string& l : lines) text += l + '\n';
        mkcontract::writeFile(mkcontract::utf8Of(tokens), text);
    }
}

std::vector<std::string> App::screenFiles() const {
    std::vector<std::string> found;
    std::error_code ec;
    const std::filesystem::path ui = m_host.assets / "ui";
    for (auto it = std::filesystem::recursive_directory_iterator(ui, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file() || it->path().extension() != ".ui") continue;
        std::string rel = utf8Of(std::filesystem::relative(it->path(), m_host.assets, ec));
        std::replace(rel.begin(), rel.end(), '\\', '/');
        if (rel != kThemeFile) found.push_back(rel);
    }
    std::sort(found.begin(), found.end());
    return found;
}

void App::scanFiles() {
    m_host.loadBindings();
    m_files = screenFiles();
    m_moduleFiles.clear(); // those the project has no copy of
    std::error_code ec;
    for (const auto& m : std::filesystem::directory_iterator(pathOf(m_project) / "modules", ec)) {
        std::vector<std::string> names;
        listAssets(m.path() / "assets" / "ui", "", {".ui"}, true, names);
        for (const std::string& n : names)
            if (!std::binary_search(m_files.begin(), m_files.end(), "ui/" + n)) m_moduleFiles.push_back("modules/" + utf8Of(m.path().filename()) + "/ui/" + n);
    }
    std::sort(m_moduleFiles.begin(), m_moduleFiles.end());
    m_filesTime = m_time;
    m_usesTime = -10.0; // look for uses in them again
}

bool App::openFile(const std::string& uiPath) {
    std::string text;
    if (!m_host.readFile(uiPath, text)) {
        // Deleted by another program: edits kept here are what is left of it, and saving writes the file again
        const auto it = m_kept.find(uiPath);
        if (it == m_kept.end() || it->second.text == it->second.savedText) {
            notify(trf("Cannot read %s", uiPath.c_str()), true);
            return false;
        }
        text = it->second.savedText;
    }
    Kept kept;
    bool hadKept = false;
    if (uiPath != m_file) {
        keepScreen();
        if (const auto it = m_kept.find(uiPath); it != m_kept.end()) kept = std::move(it->second), hadKept = true, m_kept.erase(it);
    }
    if (m_screen != kNoScreen) m_ui->close(m_screen);
    if (uiPath != m_file) m_valueSet.clear(), m_everythingOn = false; // a reload keeps the set shown
    m_host.warnings.clear();
    m_focusMap = {};
    m_file = uiPath;
    m_savedText = text;
    if (upgradeUi(text) == FormatRead::Upgraded) notify(trf("%s is in an older format: saving writes the new one", uiPath.c_str()));
    m_text = m_lastSnapshot = text;
    std::error_code ec;
    m_fileTime = std::filesystem::last_write_time(m_host.assetFile(uiPath), ec);
    m_externalChange = false;
    m_history.clear();
    clearSelection();
    m_pen.path.subs.clear(), m_pen.drawing = false, m_pen.drag = 0, m_pen.anchor = -1;
    m_actions.clear();
    m_screen = m_ui->open(uiPath);
    loadValues();
    textChanged();
    if (hadKept) restoreScreen(kept);
    addTab(uiPath);
    Path path;
    if (const u32 line = std::exchange(m_goToLine, 0); line && m_sourceError.empty() && nodeAtLine(m_text, line, path)) select(std::move(path));
    return true;
}

bool App::save() {
    const bool theme = themeDirty();
    if (theme && !saveTheme()) return false;
    return (theme && m_text == m_savedText) || saveScreen();
}

// A module's screen stays as it is, or "module.ps1 update" would find it changed: the first save makes the project's own copy, which the
// modules' screens look for before their own file (module screens: assets/ui/<name>.ui)
bool App::saveOwnCopy() {
    const std::string own = ownPath(m_file);
    const std::filesystem::path path = m_host.assets / pathOf(own);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (std::filesystem::exists(path, ec) || !mkcontract::writeFile(mkcontract::utf8Of(path), m_text)) {
        notify(trf("Cannot write %s", own.c_str()), true);
        return false;
    }
    std::replace(m_tabs.begin(), m_tabs.end(), m_file, own);
    m_file = own;
    m_savedText = m_text;
    m_fileTime = std::filesystem::last_write_time(path, ec);
    m_externalChange = false;
    m_ui->close(m_screen);
    m_screen = m_ui->open(m_file);
    scanFiles();
    textChanged();
    notify(trf("Saved as your own %s: the module's file stays as it is", m_file.c_str()));
    return true;
}

bool App::saveScreen() {
    if (m_file.empty()) return false;
    if (ownPath(m_file) != m_file) return m_text == m_savedText || saveOwnCopy();
    if (!mkcontract::writeFile(mkcontract::utf8Of(m_host.assetFile(m_file)), m_text)) {
        notify(trf("Cannot write %s", m_file.c_str()), true);
        return false;
    }
    m_savedText = m_text;
    std::error_code ec;
    m_fileTime = std::filesystem::last_write_time(m_host.assetFile(m_file), ec);
    m_externalChange = false;
    showMarks(); // the file is the text again
    notify(trf("Saved %s", m_file.c_str()));
    return true;
}

void App::reloadFromDisk() {
    const std::string file = m_file;
    openFile(file);
    notify(trf("Reloaded %s (changed on disk)", file.c_str()));
}

void App::checkExternalChange() {
    if (m_project.empty() || m_time - m_fileCheck < 0.5) return;
    m_fileCheck = m_time;
    std::error_code ec;
    if (const auto theme = std::filesystem::last_write_time(m_host.assets / pathOf(kThemeFile), ec); !ec && theme != m_themeTime) {
        if (themeDirty()) m_themeExternal = true;
        else {
            loadThemeFile();
            themeEdited();
        }
    }
    if (m_file.empty()) return;
    const auto t = std::filesystem::last_write_time(m_host.assetFile(m_file), ec);
    if (ec || t == m_fileTime) return;
    if (m_text == m_savedText) reloadFromDisk();
    else m_externalChange = true;
}

void App::textChanged() {
    Source parsed;
    std::string error;
    if (parseSource(m_text, parsed, &error)) {
        m_source = std::move(parsed);
        m_sourceError.clear();
    } else m_sourceError = error;
    m_host.quiet = true;
    m_doc = Document{};
    loadTheme(m_theme, m_host); // number tokens ($gap) and styles need it, as in the runtime
    parseDocument(m_text, m_file, m_doc, m_host, &m_theme); // keeps what it read even with errors
    m_host.quiet = false;
    m_docPaths = m_sourceError.empty() ? mapDocumentNodes(m_source, m_doc) : std::vector<Path>{};
    std::erase_if(m_also, [this](const Path& p) { return !findNode(m_source, p); });
    if (m_hasSelection && !findNode(m_source, m_selected)) selectAll(std::move(m_also));
    m_usesDirty = true;
    showMarks(); // gives the preview the text
    collectFields();
}

void App::snapshot() {
    pushUndo(m_text);
}

void App::sourceEdited() {
    m_text = writeSource(m_source);
    textChanged();
}

void App::undo(bool redo) {
    const Snapshot* next = m_history.peek(!redo);
    if (!next) return;
    Snapshot now{m_text, m_themeText, next->rename, next->edits};
    if (now.rename) { // the names in the files first: when that can't be, the step isn't taken
        std::string why;
        if (!(redo ? redoRename : undoRename)(pathOf(m_project), *now.rename, why)) return notify(why, true);
    }
    if (std::string why; now.edits && !writeEdits(m_project, *now.edits, !redo, why)) return notify(why, true);
    const std::shared_ptr<ThemeRename> rename = now.rename;
    const std::shared_ptr<FileEdits> edits = now.edits;
    m_history.step(!redo, now);
    const auto nameOf = [this](const Path& p) {
        const SourceNode* n = findNode(m_source, p);
        return n ? n->name : std::string();
    };
    std::vector<std::pair<Path, std::string>> selected; // stays on what is still the same node
    if (m_hasSelection) {
        for (const Path& p : m_also) selected.emplace_back(p, nameOf(p));
        selected.emplace_back(m_selected, nameOf(m_selected));
    }
    const bool theme = now.theme != m_themeText;
    if (edits) editedOnDisk(*edits, redo);
    if (rename) renamedOnDisk(*rename, redo); // the files' texts; what is edited is the snapshot's
    m_text = std::move(now.text);
    m_themeText = std::move(now.theme);
    if (theme || rename) themeEdited(); // reads the screen again too
    else textChanged();
    std::vector<Path> still;
    for (const auto& [path, name] : selected)
        if (findNode(m_source, path) && nameOf(path) == name) still.push_back(path);
    selectAll(std::move(still));
}

bool App::guardUnsaved(int next) {
    // Going to another screen keeps everything: the one left stays open in its tab
    if (next == 2 || !unsaved()) return true;
    m_pendingAction = next; // drawUnsavedDialog
    return false;
}

// ---------------------------------------------------------------- Frame

void App::frame(double dt) {
    m_time += dt;
    driveFrame();
    if (ImGui::IsMouseClicked(3)) visit(-1); // the thumb's buttons
    if (ImGui::IsMouseClicked(4)) visit(1);
    m_penpot.poll();
    for (const std::string& e : m_penpot.takeEvents()) { // an export finished: new screens show, the open one reloads if it changed
        notify(e);
        if (e.rfind("Penpot import: ", 0) == 0) m_host.warnings.push_back(e);
        else scanFiles();
    }
    {
        std::string picked, drawing;
        {
            std::lock_guard<std::mutex> lock(m_pendingMutex);
            picked.swap(m_dialogProject), drawing.swap(m_dialogImport);
        }
        if (!drawing.empty()) importFile(drawing);
        if (!picked.empty()) {
            m_pendingProject = picked;
            if (guardUnsaved(3)) openProject(picked);
        }
    }
    if (m_quitAsked) {
        m_quitAsked = false;
        if (guardUnsaved(1)) m_quitConfirmed = true;
    }
    checkExternalChange();
    checkFonts();
    if (!m_host.assets.empty() && m_time - m_filesTime > 2.0) { // screens other apps added or removed show by themselves
        m_filesTime = m_time;
        if (screenFiles() != m_files) scanFiles();
    }
    if (languageOverride.empty()) mkkit::followLanguage(); // MkManager or another Mk tool changed the suite language

    m_shell.frame([this](const char* query, const mkkit::Palette::Add& add) { paletteItems(query, add); });

    drawMenu();
    if (!m_project.empty()) drawStatusBar(); // before the dock space: it takes its height off the work area
    const ImGuiID dockspace = m_shell.dock.overViewport(0, ImGuiDockNodeFlags_PassthruCentralNode);
    if (!m_layoutDone || m_resetLayout) {
        layoutDocks(dockspace);
        m_layoutDone = true;
    }
    if (m_project.empty()) drawStart();
    else {
        drawFiles();
        drawLibrary();
        drawTree();
        drawProperties();
        drawTheme();
        drawText();
        drawProblems();
        drawValues();
        drawTimeline(dt);
        drawMachines();
        drawRuntime();
        drawScreens();
        drawAssets();
        drawFind();
        drawTests();
        drawHistory();
        drawChecks(); // before Preview: of two new tabs the later one is in front
        drawPreview(dt);
    }
    if (!m_project.empty()) keepUnsaved(), noteVisit(), sendEdits();
    drawUnsavedDialog();
    drawNameDialog();
    drawStartHereDialog();
    drawAssetRename();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float gap = 12.0f * ImGui::GetStyle().FontScaleDpi;
    m_notices.drawToast(ImVec2(vp->WorkPos.x + vp->WorkSize.x - gap, vp->WorkPos.y + vp->WorkSize.y - gap), iconFont);
    if (!m_showWindow.empty()) {
        m_shell.dock.show(m_showWindow.c_str());
        m_showWindow.clear();
    }
}

void App::drawHistory() {
    const auto describe = [](const Snapshot& before, const Snapshot& after) {
        if (before.rename) return "theme  " + before.rename->from + " → " + before.rename->to;
        if (before.edits) return before.edits->title;
        if (before.text != after.text) return mkkit::describeTextChange(before.text, after.text);
        const std::string change = mkkit::describeTextChange(before.theme, after.theme);
        return change.empty() ? change : "theme  " + change;
    };
    const auto names = [&] { return m_history.names({m_text, m_themeText, {}, {}}, describe); };
    for (int n = mkkit::historyPanel(m_shell.dock, "Files", m_history.steps(true), names); n != 0; n += n < 0 ? 1 : -1) undo(n > 0);
}

void App::showCrash(const std::string& report) { mkkit::crashNotice(m_notices, "MkUI", report); }

void App::layoutDocks(unsigned dockspace) {
    if (!std::exchange(m_resetLayout, false) && ImGui::DockBuilderGetNode(dockspace) && ImGui::DockBuilderGetNode(dockspace)->IsSplitNode() && ImGui::FindWindowSettingsByID(ImHashStr("###Files")))
        return; // saved layout (one saved before the ### panel ids is laid out again)
    m_shell.dock.reset(); // a maximized panel goes back into the new layout
    m_shell.dock.openAll();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID center = dockspace;
    ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.18f, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.32f, nullptr, &center);
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.2f, nullptr, &center);
    ImGuiID leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.6f, nullptr, &left);
    ImGui::DockBuilderDockWindow("###Files", left);
    ImGui::DockBuilderDockWindow("###Library", left);
    ImGui::DockBuilderDockWindow("###History", left);
    ImGui::DockBuilderDockWindow("###Tree", leftBottom);
    ImGui::DockBuilderDockWindow("###Properties", right);
    ImGui::DockBuilderDockWindow("###Values", right);
    ImGui::DockBuilderDockWindow("###Theme", right);
    ImGui::DockBuilderDockWindow("###Source", right); // a tab: Properties has the whole height
    ImGui::DockBuilderDockWindow("###Problems", bottom);
    ImGui::DockBuilderDockWindow("###Timeline", bottom);
    ImGui::DockBuilderDockWindow("###Machines", bottom);
    ImGui::DockBuilderDockWindow("###Runtime", bottom);
    ImGui::DockBuilderDockWindow("###Preview", center);
    ImGui::DockBuilderDockWindow("###Checks", center);
    ImGui::DockBuilderDockWindow("###Screens", center);
    ImGui::DockBuilderFinish(dockspace);
}

void App::buildCommands(const std::string& userDir) {
    const auto project = [this] { return !m_project.empty(); };
    const auto open = [this] { return !m_file.empty(); };
    const auto window = [this, project](const char* name) {
        return mkkit::Command{.name = name, .enabled = project, .run = [this, name] { m_shell.dock.show(name); }, .section = trn("View")};
    };
    using namespace mkkit::keys;
    const auto here = [this] { return !m_typing && (m_treeFocused || m_previewHovered); }; // the keys that act on nodes
    const auto selected = [this] { return canEditNode(); };
    const auto alignCommand = [this](const char* name, int what) {
        return mkkit::Command{.name = name, .enabled = [this, what] { return canEditNode() && movableCount() >= (what >= 6 ? 3 : 1); },
                              .run = [this, what] { arrange(what); }, .section = trn("Edit")};
    };
    m_shell.help.page = "manual/mkui.html";
    m_shell.help.about = std::string("MkUI ") + MKUI_VERSION;
    m_shell.setup(&tr, userDir, iconFont, {
        {.name = trn("Open project folder..."), .chord = kOpen, .run = [this] { openProjectDialog(); }, .section = trn("File")},
        {.name = trn("New screen..."), .chord = kNew, .enabled = project, .run = [this] { m_nameDialog = 1; }, .section = trn("File")},
        {.name = trn("Import SVG or Figma file..."), .enabled = project, .run = [this] { importDialog(); }, .section = trn("File")},
        {.name = trn("Save all"), .chord = ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_S, .enabled = [this] { return unsaved(); }, .run = [this] { saveAll(); }, .section = trn("File"), .flags = mkkit::kWhileTyping},
        {.name = trn("Close screen"), .chord = ImGuiMod_Ctrl | ImGuiKey_W, .enabled = [this] { return m_tabs.size() > 1; }, .run = [this] { closeTab(m_file); }, .section = trn("File")},
        {.name = trn("Next screen"), .chord = ImGuiMod_Ctrl | ImGuiKey_PageDown, .enabled = [this] { return m_tabs.size() > 1; }, .run = [this] { nextTab(1); }, .section = trn("View")},
        {.name = trn("Previous screen"), .chord = ImGuiMod_Ctrl | ImGuiKey_PageUp, .enabled = [this] { return m_tabs.size() > 1; }, .run = [this] { nextTab(-1); }, .section = trn("View")},
        {.name = trn("Save"), .chord = kSave, .enabled = [this] { return !m_file.empty() || themeDirty(); }, .run = [this] { save(); }, .section = trn("File"), .flags = mkkit::kWhileTyping},
        {.name = trn("Reload from disk"), .enabled = open, .run = [this] { reloadFromDisk(); }, .section = trn("File")},
        {.name = trn("Add a starter font and theme"), .enabled = [this] { return lacksFonts(); }, .run = [this] { addStarterFiles(); }, .section = trn("File")},
        {.name = trn("Refresh"), .enabled = project, .run = [this] { scanFiles(); }, .section = trn("File")},
        {.name = trn("Copy the Penpot plugin address"), .enabled = [this] { return m_penpot.running(); },
         .run = [this] {
             ImGui::SetClipboardText(m_penpot.pluginUrl().c_str());
             notify(tr("Copied the Penpot plugin address: in Penpot, Plugins > Install, paste it"));
         },
         .section = trn("File")},
        {.name = trn("Quit"), .run = [this] { requestQuit(); }, .section = trn("File")},
        {.name = trn("Undo"), .chord = kUndo, .enabled = [this] { return m_history.canStep(true); }, .run = [this] { undo(false); },
         .section = trn("Edit"), .flags = mkkit::kRepeat, .keysApply = [this] { return !m_typing; }},
        {.name = trn("Redo"), .chord = kRedo, .chord2 = kRedoAlt, .enabled = [this] { return m_history.canStep(false); }, .run = [this] { undo(true); },
         .section = trn("Edit"), .flags = mkkit::kRepeat, .keysApply = [this] { return !m_typing; }},
        {.name = trn("Search"), .chord = kFind, .enabled = project,
         .run = [this] {
             m_shell.dock.show("Files");
             m_focusFileSearch = true;
         },
         .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Delete node"), .chord = kDelete, .enabled = [this] { return canEditNode() || m_pen.drawing; }, .run = [this] { if (!penDelete()) deleteNode(); },
         .section = trn("Edit"), .keysApply = here},
        {.name = trn("Cut"), .chord = ImGuiMod_Ctrl | ImGuiKey_X, .enabled = selected,
         .run = [this] {
             copyNodes();
             deleteNode();
         },
         .section = trn("Edit"), .keysApply = here},
        {.name = trn("Copy"), .chord = ImGuiMod_Ctrl | ImGuiKey_C, .enabled = [this] { return m_sourceError.empty() && !selectedNodes().empty(); },
         .run = [this] { copyNodes(); }, .section = trn("Edit"), .keysApply = here},
        {.name = trn("Paste"), .chord = ImGuiMod_Ctrl | ImGuiKey_V, .enabled = [this] { return !m_file.empty() && m_sourceError.empty() && !m_source.exported; },
         .run = [this] { pasteNodes(); }, .section = trn("Edit"), .flags = mkkit::kRepeat, .keysApply = here},
        {.name = trn("Paste look"), .chord = ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V, .enabled = selected, .run = [this] { pasteLookHere(); }, .section = trn("Edit"), .keysApply = here},
        {.name = trn("Duplicate"), .chord = kDuplicate, .enabled = selected, .run = [this] { duplicateSelection(); }, .section = trn("Edit"),
         .flags = mkkit::kRepeat, .keysApply = here},
        {.name = trn("Edit text"), .chord = ImGuiKey_F2, .enabled = selected, .run = [this] { startTyping(m_selected); }, .section = trn("Edit"), .keysApply = here},
        {.name = trn("Make translatable"), .enabled = selected, .run = [this] { makeTranslatable(m_selected); }, .section = trn("Edit")},
        {.name = trn("Wrap in frame"), .chord = ImGuiMod_Ctrl | ImGuiKey_G, .enabled = selected, .run = [this] { wrapSelection(); }, .section = trn("Edit"),
         .keysApply = here},
        alignCommand(trn("Align left"), 0),
        alignCommand(trn("Align centers"), 1),
        alignCommand(trn("Align right"), 2),
        alignCommand(trn("Align top"), 3),
        alignCommand(trn("Align middles"), 4),
        alignCommand(trn("Align bottom"), 5),
        alignCommand(trn("Equal gaps across"), 6),
        alignCommand(trn("Equal gaps down"), 7),
        {.name = trn("Make style from this node"), .enabled = [this] { return canMakeStyle(); }, .run = [this] { makeStyleFromNode(); }, .section = trn("Edit")},
        {.name = trn("Make component"),
         .enabled = [this] {
             const SourceNode* sel = canEditNode() && m_also.empty() ? findNode(m_source, m_selected) : nullptr;
             return sel && sel->kind == "frame";
         },
         .run = [this] { m_nameDialog = 2; }, .section = trn("Edit")},
        {.name = trn("Undo asset rename"), .enabled = [this] { return !m_project.empty() && !unsaved(); }, .run = [this] { undoAssetRename(); }, .section = trn("Edit")},
        {.name = trn("Find and replace"), .chord = ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_F, .enabled = project, .run = [this] { openFind(); }, .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Back"), .chord = ImGuiMod_Alt | ImGuiKey_LeftArrow, .enabled = [this] { return canVisit(-1); }, .run = [this] { visit(-1); }, .section = trn("View")},
        {.name = trn("Forward"), .chord = ImGuiMod_Alt | ImGuiKey_RightArrow, .enabled = [this] { return canVisit(1); }, .run = [this] { visit(1); }, .section = trn("View")},
        {.name = trn("Hide in the preview"), .chord = ImGuiMod_Ctrl | ImGuiKey_H, .enabled = selected, .run = [this] { if (const SourceNode* n = findNode(m_source, m_selected)) toggleMark(n->name, false); }, .section = trn("Edit"), .keysApply = here},
        {.name = trn("Lock in the preview"), .chord = ImGuiMod_Ctrl | ImGuiKey_L, .enabled = selected, .run = [this] { if (const SourceNode* n = findNode(m_source, m_selected)) toggleMark(n->name, true); }, .section = trn("Edit"), .keysApply = here},
        {.name = trn("Rulers and guides"), .chord = ImGuiMod_Shift | ImGuiKey_R, .enabled = open, .run = [this] { rulersShown() = !rulersShown(); }, .section = trn("View")},
        {.name = trn("Record a test"), .enabled = open, .run = [this] { toggleRecording(); }, .section = trn("Edit")},
        {.name = trn("Remove the guides"), .enabled = [this] { return !ownGuides(true).empty() || !ownGuides(false).empty(); }, .run = [this] { clearGuides(); }, .section = trn("View")},
        {.name = trn("Show unsaved edits in the game"), .enabled = project, .run = [this] { liveEdits() = !liveEdits(); }, .section = trn("View")},
        {.name = trn("Put both together"), .enabled = [this] { return m_externalChange || m_themeExternal; }, .run = [this] { if (m_themeExternal) mergeThemeFromDisk(); if (m_externalChange) mergeFromDisk(); }, .section = trn("File")},
        {.name = trn("Fit preview"), .chord = ImGuiKey_F, .enabled = open, .run = [this] { m_zoom = 1.0f, m_panX = m_panY = 0.0f; },
         .section = trn("View"), .keysApply = [this] { return m_previewHovered && !m_typing; }},
        {.name = trn("Interact"), .enabled = open, .run = [this] { m_interact = !m_interact; }, .section = trn("View")},
        {.name = trn("Pen"), .chord = ImGuiKey_P, .enabled = open, .run = [this] { m_pen.on = !m_pen.on, m_pen.drawing = false, m_pen.drag = 0, m_pen.anchor = -1; m_pen.path.subs.clear(); },
         .section = trn("Edit"), .keysApply = [this] { return m_previewHovered && !m_interact; }},
        {.name = trn("Compare with the saved file"), .enabled = open,
         .run = [this] {
             const bool on = !(m_before.on && m_before.pinned.empty());
             dropBefore();
             m_before.on = on, m_before.file = m_file;
         },
         .section = trn("View")},
        {.name = trn("Compare with how it is now"), .enabled = open,
         .run = [this] {
             dropBefore();
             m_before.on = true, m_before.file = m_file, m_before.pinned = m_text;
         },
         .section = trn("View")},
        {.name = trn("Follow the flow map"), .enabled = open, .run = [this] { m_followFlow = !m_followFlow; }, .section = trn("View")},
        {.name = trn("Show gamepad focus"), .enabled = open, .run = [this] { m_showFocus = !m_showFocus; }, .section = trn("View")},
        {.name = trn("Gamepad prompts"), .enabled = open, .run = [this] { m_host.gamepad = !m_host.gamepad; }, .section = trn("View")},
        {.name = trn("Show covered edges"), .enabled = open, .run = [this] { m_showSafe = !m_showSafe; }, .section = trn("View")},
        {.name = trn("Show the game behind it"), .enabled = open, .run = [this] { m_backdrop.on = !m_backdrop.on; }, .section = trn("View")},
        {.name = trn("Smart guides"), .enabled = open, .run = [this] { m_guides = !m_guides; }, .section = trn("View")},
        window(trn("Files")),
        window(trn("Library")),
        window(trn("Tree")),
        window(trn("Properties")),
        window(trn("Values")),
        window(trn("Theme")),
        window(trn("Source")),
        window(trn("Problems")),
        window(trn("Preview")),
        window(trn("Checks")),
        window(trn("Timeline")),
        window(trn("Machines")),
        window(trn("Runtime")),
        window(trn("Screens")),
        window(trn("History")),
        window(trn("Assets")),
        window(trn("Find")),
        window(trn("Tests")),
        {.name = trn("Reset layout"), .enabled = project, .run = [this] { m_resetLayout = true; }, .section = trn("View")},
    });
    m_shell.shortcuts.fixedTitle = trn("Preview (fixed)");
    m_shell.shortcuts.fixed = {{trn("Zoom"), trn("Wheel")}, {trn("Pan"), trn("Middle drag, Space + left drag")}, {trn("Snap to 10"), trn("Shift")},
                               {trn("Move without guides"), trn("Ctrl")}, {trn("Go into a widget"), trn("Double click, Ctrl + click: the innermost node")}, {trn("Reorder in a layout"), trn("Drag it to where it goes")},
                               {trn("Nudge"), trn("Arrow keys (Shift: 10)")},
                               {trn("Select several"), trn("Shift + click, drag from an empty place")}};
}

void App::paletteItems(const char* query, const mkkit::Palette::Add& add) {
    for (const std::string& f : m_files)
        add(f.substr(3), tr("Screen"),
            [this, f] { requestFile(f); },
            mkkit::fuzzyScore(f, query));
}

void App::openProjectDialog() {
    SDL_ShowOpenFolderDialog(folderPicked, this, static_cast<SDL_Window*>(window), m_project.empty() ? nullptr : m_project.c_str(), false);
}

void App::takePick(mkkit::ProjectPick pick) {
    if (pick == mkkit::ProjectPick::Browse) openProjectDialog();
    if (pick == mkkit::ProjectPick::Open) setPendingProject(m_picker.directory()); // frame() asks about unsaved work, then opens it
}

void App::drawAssetRename() {
    using Kind = mkkit::AssetRename::Result::Kind;
    const auto result = m_assetRename.draw(unsaved(), iconFont);
    if (result.kind == Kind::Renamed) {
        notify(mkkit::AssetRename::sentence(result.done));
        assetsRenamed(result.done);
    } else if (result.kind == Kind::Open) {
        const std::string file = result.use.file.substr(std::min(result.use.file.find('/') + 1, result.use.file.size())); // without "assets/"
        std::string error;
        if (std::find(m_files.begin(), m_files.end(), file) != m_files.end()) {
            if (file != m_file) m_goToLine = static_cast<u32>(result.use.line);
            requestFile(file);
        } else if (!mkkit::openFile(m_project, result.use.file, error)) {
            notify(trf("Cannot open %s: %s", result.use.file.c_str(), error.c_str()), true);
        }
    }
}

void App::undoAssetRename() {
    mkcontract::AssetRename done;
    std::string notice;
    const bool ok = mkkit::AssetRename::undo(m_project, done, notice);
    notify(notice, !ok);
    if (ok) assetsRenamed(done);
}

void App::assetsRenamed(const mkcontract::AssetRename& done) {
    std::string open = m_file;
    for (const auto& m : done.moves)
        if (m.from == "assets/" + m_file) open = m.to.substr(std::string_view("assets/").size());
    std::vector<std::string> tabs = m_tabs; // all saved: asset renames wait for that
    for (std::string& t : tabs)
        for (const auto& m : done.moves)
            if (m.from == "assets/" + t) t = m.to.substr(std::string_view("assets/").size());
    forgetTabs();
    m_tabs = tabs;
    m_file.clear(); // nothing to keep of it
    m_history.clear(); // the steps before have the old name
    scanFiles();
    if (!open.empty()) openFile(open);
}

void App::requestFile(const std::string& uiPath) {
    if (uiPath == m_file) return;
    m_pendingFile = uiPath;
    if (guardUnsaved(2)) openFile(std::string(uiPath));
}

bool App::canEditNode() const {
    return !m_file.empty() && m_sourceError.empty() && !m_source.exported && m_hasSelection && !m_selected.empty();
}

void App::deleteNode() {
    if (!canEditNode()) return;
    snapshot();
    removeNodes(m_source, selectedNodes());
    clearSelection();
    sourceEdited();
}

void App::drawMenu() {
    if (!ImGui::BeginMainMenuBar()) return;
    mkkit::Commands& c = m_shell.commands;
    if (ImGui::BeginMenu(tr("File"))) {
        c.menuItem("Open project folder...");
        c.menuItem("New screen...");
        c.menuItem("Import SVG or Figma file...");
        c.menuItem("Save");
        c.menuItem("Save all");
        c.menuItem("Close screen");
        c.menuItem("Reload from disk");
        c.menuItem("Refresh");
        c.menuItem("Copy the Penpot plugin address"); // set up once per Penpot account: no button for it
        if (m_penpot.running())
            ImGui::SetItemTooltip(tr("Copies %s\nIn Penpot: Plugins > Install. Exports from the MealKit plugin are written into this project"), m_penpot.pluginUrl().c_str());
        ImGui::Separator();
        c.menuItem("Quit");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Edit"))) {
        c.menuItem("Undo");
        c.menuItem("Redo");
        c.menuItem("Search");
        c.menuItem("Find and replace");
        ImGui::Separator();
        c.menuItem("Cut");
        c.menuItem("Copy");
        c.menuItem("Paste");
        c.menuItem("Paste look");
        c.menuItem("Duplicate");
        c.menuItem("Delete node");
        ImGui::Separator();
        c.menuItem("Edit text");
        c.menuItem("Wrap in frame");
        c.menuItem("Make component");
        c.menuItem("Undo asset rename");
        if (ImGui::BeginMenu(tr("Align"), canEditNode())) {
            for (const char* name : {"Align left", "Align centers", "Align right", "Align top", "Align middles", "Align bottom", "Equal gaps across", "Equal gaps down"})
                c.menuItem(name);
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        c.menuItem("Previous screen");
        c.menuItem("Next screen");
        c.menuItem("Back");
        c.menuItem("Forward");
        c.menuItem("Fit preview");
        c.menuItem("Interact", m_interact);
        c.menuItem("Pen", m_pen.on);
        c.menuItem("Compare with the saved file", m_before.on && m_before.pinned.empty());
        c.menuItem("Compare with how it is now", m_before.on && !m_before.pinned.empty());
        c.menuItem("Follow the flow map", m_followFlow);
        c.menuItem("Show gamepad focus", m_showFocus);
        c.menuItem("Gamepad prompts", m_host.gamepad);
        c.menuItem("Show covered edges", m_showSafe);
        c.menuItem("Show the game behind it", m_backdrop.on && m_backdrop.texture);
        c.menuItem("Smart guides", m_guides);
        c.menuItem("Rulers and guides", rulersShown());
        c.menuItem("Remove the guides");
        c.menuItem("Show unsaved edits in the game", liveEdits());
        drawSpaceMenu();
        drawEyesMenu();
        ImGui::Separator();
        m_shell.panelItems({"Files", "Library", "Tree", "Properties", "Values", "Theme", "Source", "Problems", "Preview", "Checks", "Timeline", "Machines", "Runtime", "Screens", "History", "Assets", "Find", "Tests"});
        ImGui::Separator();
        c.menuItem("Maximize Panel", m_shell.dock.maximized());
        c.menuItem("Reset layout");
        m_shell.viewItems();
        ImGui::EndMenu();
    }
    m_shell.helpMenu();
    if (!m_project.empty()) takePick(m_picker.menu(m_info, ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x));
    drawLanguageButton();
    ImGui::EndMainMenuBar();
}

void App::drawSpaceMenu() {
    if (!ImGui::BeginMenu(tr("In 3D"), m_ui != nullptr)) return;
    ImGui::MenuItem(tr("On a panel in the world"), nullptr, &m_space.on);
    ImGui::SetItemTooltip("%s", tr("Shows the screen as System::drawPanel does. Drag to turn it; with Interact on, the mouse points at it"));
    ImGui::BeginDisabled(!m_space.on);
    const float wide = 180.0f * ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextItemWidth(wide);
    ImGui::SliderFloat(tr("Turned"), &m_space.yaw, -80.0f, 80.0f, "%.0f°");
    ImGui::SetNextItemWidth(wide);
    ImGui::SliderFloat(tr("Tipped"), &m_space.pitch, -80.0f, 80.0f, "%.0f°");
    ImGui::SetNextItemWidth(wide);
    ImGui::SliderFloat(tr("Bent"), &m_space.curve, 0.0f, 170.0f, "%.0f°");
    if (ImGui::Selectable(tr("Straight ahead"), false, ImGuiSelectableFlags_NoAutoClosePopups)) m_space.yaw = m_space.pitch = 0.0f;
    ImGui::EndDisabled();
    ImGui::EndMenu();
}

void App::applyEyes() {
    m_ui->setTextScale(m_eyes.textScale);
    m_ui->setReducedMotion(m_eyes.calm);
    m_ui->setMirrored(m_eyes.mirrored);
    m_ui->setThemeVariants(m_eyes.variants);
    m_ui->setHighContrast(m_eyes.contrast);
    m_ui->setColorVision(m_eyes.vision);
}

void App::drawEyesMenu() {
    if (!ImGui::BeginMenu(tr("Accessibility"), m_ui != nullptr)) return;
    bool changed = false;
    ImGui::TextDisabled("%s", tr("Text size"));
    for (const float scale : {1.0f, 1.25f, 1.5f, 2.0f})
        if (ImGui::MenuItem((std::to_string(static_cast<int>(scale * 100.0f)) + "%").c_str(), nullptr, m_eyes.textScale == scale)) m_eyes.textScale = scale, changed = true;
    ImGui::Separator();
    changed |= ImGui::MenuItem(tr("Reduced motion"), nullptr, &m_eyes.calm);
    changed |= ImGui::MenuItem(tr("Mirrored (right to left)"), nullptr, &m_eyes.mirrored);
    ImGui::SetItemTooltip("%s", tr("How the game shows for Arabic and Hebrew. Nodes can't be dragged while it is on"));
    changed |= ImGui::MenuItem(tr("High contrast"), nullptr, &m_eyes.contrast, std::find(m_theme.variants.begin(), m_theme.variants.end(), "contrast") != m_theme.variants.end());
    ImGui::SetItemTooltip("%s", tr("The theme's \"variant contrast ...\" lines"));
    for (const std::string& name : m_theme.variants) {
        if (name == "contrast") continue;
        const auto at = std::find(m_eyes.variants.begin(), m_eyes.variants.end(), name);
        const bool on = at != m_eyes.variants.end();
        if (!ImGui::MenuItem(trf("Theme variant: %s", name.c_str()).c_str(), nullptr, on)) continue;
        if (on) m_eyes.variants.erase(at);
        else m_eyes.variants.push_back(name);
        changed = true;
        break; // the list being walked may belong to a theme that is read again
    }
    ImGui::Separator();
    static constexpr const char* kEyes[] = {trn("Normal color vision"), trn("Red-blind (protanopia)"), trn("Green-blind (deuteranopia)"), trn("Blue-blind (tritanopia)"), trn("No colors")};
    for (size_t i = 0; i < std::size(kEyes); ++i)
        if (ImGui::MenuItem(tr(kEyes[i]), nullptr, static_cast<size_t>(m_eyes.vision) == i)) m_eyes.vision = static_cast<ColorVision>(i), changed = true;
    if (changed) applyEyes();
    ImGui::EndMenu();
}

void App::setGameLanguage(const std::string& language) {
    m_language = language;
    m_host.loadStrings(language);
    m_ui->setLocale(localeOf(language));
    m_ui->reload();
    loadValues();
    textChanged(); // {field} in the new language's texts
}

// A panel newer than the user's saved layout opens as a tab there instead of floating
bool App::dockBeside(const char* panel) const {
    const ImGuiWindow* window = ImGui::FindWindowByID(ImHashStr((std::string("###") + panel).c_str()));
    if (!window || !window->DockId) return false;
    ImGui::SetNextWindowDockID(window->DockId, ImGuiCond_FirstUseEver);
    return true;
}

void App::drawLanguageButton() {
    const mkkit::LanguagePick pick = mkkit::languageButton(iconFont, tr("Language"));
    if (pick == mkkit::LanguagePick::None) return;
    languageOverride.clear();
    if (pick == mkkit::LanguagePick::NotSaved) {
        notify(trf("Cannot save the language to %s", mkcontract::userPath(mkcontract::kEditorSettings).c_str()), true);
    }
}

std::string App::panelTitle(const char* glyph, const char* name) const {
    return mkkit::panelTitle(iconFont ? glyph : nullptr, tr(name), name);
}

void App::drawStart() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    if (ImGui::Begin("##startscreen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus))
        takePick(m_picker.startScreen("MkUI", tr("Lay out a game's screens and menus and see them the way the game draws them. Open a project to start.")));
    ImGui::End();
}

// The runtime logs every error it also keeps in info().errors. Problems shows those from there: they go away once fixed, log lines don't
std::vector<std::string> App::otherWarnings() const {
    std::vector<std::string> out;
    const std::vector<std::string> errors = m_screen != kNoScreen ? m_ui->info(m_screen).errors : std::vector<std::string>{};
    for (const std::string& w : m_host.warnings) {
        const auto starts = [&w](const std::string& prefix) { return w.rfind(prefix, 0) == 0; };
        if (!m_file.empty() && (starts("UI " + m_file + ": ") || starts("UI: " + m_file))) continue; // binding errors, errors in the file
        if (starts("UI: " + std::string(kThemeFile) + "(")) continue; // m_themeErrors, as the theme is now
        if (starts("UI: cannot load image ")) continue; // "image ... not found" where it is drawn
        if (starts("UI: ") && std::find(errors.begin(), errors.end(), w.substr(4)) != errors.end()) continue;
        out.push_back(w);
    }
    // "confirm" is what a button sends before anyone has named its action: two of them can't be told apart
    std::string same;
    int count = 0;
    for (const Node& n : m_doc.nodes)
        if (n.widget == WidgetKind::Button && n.action == "confirm") same += (count++ ? ", " : "") + n.name;
    if (count > 1 && m_screen != kNoScreen) out.push_back(trf("Buttons that all send \"confirm\": %s. Give each its own action", same.c_str()));
    return out;
}

void App::drawStatusBar() {
    int count = (m_sourceError.empty() ? 0 : 1) + static_cast<int>(otherWarnings().size() + m_focusMap.problems.size() + m_themeErrors.size()) + (lacksFonts() && m_screen == kNoScreen ? 1 : 0);
    if (m_screen != kNoScreen) count += static_cast<int>(m_ui->info(m_screen).errors.size());
    mkkit::StatusItem cost;
    if (m_screen != kNoScreen)
        cost = {.text = trf("%u nodes, %u quads, %.2f ms", m_ui->info(m_screen).nodes, m_ui->quadCount(), static_cast<double>(m_uiMs)),
                .tooltip = tr("What this screen costs each frame: nodes laid out (500 is a good limit), rectangles drawn, and the CPU time of both on this PC")};
    mkkit::StatusItem live;
    if (!m_live.empty())
        live = {.text = trf("%d connected", static_cast<int>(m_live.size())), .tooltip = tr("Running games and editors of this project"),
                .click = [this] { m_shell.dock.show("Values"); }};
    const SourceNode* node = m_hasSelection ? findNode(m_source, m_selected) : nullptr;
    const std::string selection = !m_also.empty() ? trf("%d nodes selected", static_cast<int>(m_also.size() + 1))
                                  : node          ? (node->name.empty() ? node->kind : node->name + " (" + node->kind + ")")
                                                  : std::string();
    mkkit::statusBar({mkkit::unsavedStatus(static_cast<int>(unsavedScreens().size()) + (themeDirty() ? 1 : 0), [this] { saveAll(); }),
                      mkkit::problemsStatus(count, [this] { m_shell.dock.show("Problems"); }),
                      {.text = m_file.empty() ? std::string() : shownPath(m_file)}},
                     {std::move(live), std::move(cost), {.text = selection}});
}

bool App::iconButton(const char* glyph, const char* name, bool small, const char* about, bool active) {
    const bool clicked = mkkit::iconButton(glyph, name, {.iconFont = iconFont, .small = small, .detail = about, .active = active});
    // Every icon action has a second way in: a right-click item with its name (TOOL_DESIGN section 1)
    bool picked = false;
    if (ImGui::BeginPopupContextItem()) {
        picked = ImGui::MenuItem(iconFont ? (std::string(glyph) + "  " + name).c_str() : name);
        ImGui::EndPopup();
    }
    return clicked || picked;
}

void App::drawFiles() {
    bool* open = m_shell.dock.panel("Files"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconFolder, "Files").c_str(), open);
    if (iconButton(kIconAdd, tr("New screen"), true)) m_nameDialog = 1;
    ImGui::SameLine();
    // Screens and components by name (fuzzy, like the other suite lists)
    const auto matches = [this](const std::string& f) { return !m_fileSearch[0] || mkkit::fuzzyScore(f.substr(3), m_fileSearch) > 0; };
    const int shown = static_cast<int>(std::count_if(m_files.begin(), m_files.end(), matches)) +
                      static_cast<int>(std::count_if(m_moduleFiles.begin(), m_moduleFiles.end(), [this](const std::string& f) { return !m_fileSearch[0] || mkkit::fuzzyScore(ownPath(f).substr(3), m_fileSearch) > 0; }));
    mkkit::searchField("##filesearch", trf("Search (%s)", m_shell.commands.shortcutOf("Search").c_str()).c_str(), m_fileSearch,
                       sizeof(m_fileSearch), {.shown = shown, .total = static_cast<int>(m_files.size() + m_moduleFiles.size()), .focus = std::exchange(m_focusFileSearch, false)});
    if (shown == 0 && !(m_files.empty() && m_moduleFiles.empty())) mkkit::noMatches();
    std::string opened; // after the loop: opening can rescan the list
    for (const std::string& f : m_files) {
        if (!matches(f)) continue;
        const std::string label = f.substr(3); // without "ui/"
        const bool component = label.rfind("components/", 0) == 0;
        if (mkkit::listRow({.id = f.c_str(),
                            .name = component ? label.substr(11) : label,
                            .detail = {},
                            .state = component ? std::string(tr("Component")) : std::string(),
                            .picture = {},
                            .selected = f == m_file,
                            .unsaved = tabUnsaved(f)}))
            opened = f;
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem(tr("Open"))) opened = f;
            ImGui::Separator();
            m_assetRename.menuItems(m_project, f, iconFont);
            ImGui::EndPopup();
        }
    }
    std::string module; // the screens that came with the modules, under their module's name
    for (const std::string& f : m_moduleFiles) {
        const std::string name = f.substr(8, f.find('/', 8) - 8), label = ownPath(f).substr(3);
        if (m_fileSearch[0] && mkkit::fuzzyScore(label, m_fileSearch) <= 0) continue;
        if (name != module) {
            module = name;
            form::section(trf("Module %s", name.c_str()).c_str());
        }
        if (mkkit::listRow({.id = f.c_str(),
                            .name = label,
                            .detail = {},
                            .picture = {},
                            .selected = f == m_file,
                            .unsaved = tabUnsaved(f),
                            .tooltip = tr("Comes with the module. Saving a change makes your own copy in assets/ui, and the module's file stays as it is")}))
            opened = f;
    }
    if (!opened.empty()) requestFile(opened);
    ImGui::End();
}

void App::drawTreeNode(const SourceNode& node, Path& path) {
    const bool selected = isSelected(path);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (node.children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;
    ImGui::PushID(static_cast<int>(path.empty() ? -1 : static_cast<int>(path.back())));
    const std::string label = iconRoom() + (node.name.empty() ? node.kind : node.name);
    const bool open = ImGui::TreeNodeEx("##n", flags, "%s", label.c_str());
    const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
    if (ImGui::IsItemVisible())
        drawWidgetIcon(ImGui::GetWindowDrawList(), iconOf(node, m_doc, m_theme),
                       ImVec2(rowMin.x + ImGui::GetTreeNodeToLabelSpacing(), (rowMin.y + rowMax.y - ImGui::GetFontSize()) * 0.5f), ImGui::GetFontSize());
    float marksLeft = rowMax.x;
    const bool onMarks = drawTreeMarks(node, rowMin, rowMax, ImGui::IsItemHovered(), marksLeft);
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && !onMarks) {
        if (ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl) toggleSelect(path);
        else if (selected && !m_also.empty()) m_pressed = path, m_hasPressed = true; // maybe the start of a drag of them all
        else select(path);
    }
    if (m_hasPressed && m_pressed == path && ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !ImGui::GetDragDropPayload()) select(path);
    const float halfGap = ImGui::GetStyle().ItemSpacing.y * 0.5f; // rows meet: no dead strip between two of them
    if (ImGui::BeginDragDropTargetCustom(ImRect(rowMin.x, rowMin.y - halfGap, rowMax.x, rowMax.y + halfGap), ImGui::GetItemID())) {
        // The upper and lower edge of a row: before and after it (after an open one: its first child); the middle: inside
        const bool holds = path.empty() || node.kind == "frame" || node.kind == "use";
        const float t = (ImGui::GetIO().MousePos.y - rowMin.y + halfGap) / std::max(rowMax.y - rowMin.y + 2.0f * halfGap, 1.0f);
        const bool inside = path.empty() || (holds && t > 0.25f && t < 0.75f);
        const bool first = !inside && t >= 0.5f && open && !node.children.empty();
        Path parent = path;
        u32 at = first ? 0u : static_cast<u32>(node.children.size());
        if (!inside && !first) {
            at = parent.back() + (t >= 0.5f ? 1u : 0u);
            parent.pop_back();
        }
        if (canMoveTo(parent))
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("MKUI_NODES", ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
                const ImU32 color = ImGui::GetColorU32(form::accent());
                const float line = 2.0f * ImGui::GetStyle().FontScaleDpi, y = t >= 0.5f ? rowMax.y + halfGap : rowMin.y - halfGap;
                const float x = rowMin.x + (first ? 2.0f : 1.0f) * ImGui::GetStyle().IndentSpacing;
                if (inside) ImGui::GetWindowDrawList()->AddRect(rowMin, rowMax, color, 0.0f, 0, line);
                else ImGui::GetWindowDrawList()->AddLine(ImVec2(x, y), ImVec2(rowMax.x, y), color, line);
                if (p->IsDelivery()) m_treeDrop = {parent, at, true}; // after the tree is drawn: it changes the nodes being walked
            }
        ImGui::EndDragDropTarget();
    }
    if (!path.empty() && canEditNode() && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("MKUI_NODES", nullptr, 0);
        if (m_also.empty()) ImGui::TextUnformatted(node.name.c_str());
        else ImGui::TextUnformatted(trf("%d nodes selected", static_cast<int>(m_also.size() + 1)).c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginPopupContextItem("##menu")) {
        if (!isSelected(path)) select(path);
        // Run after the tree is drawn: these commands change the nodes being walked
        for (const char* name : {"Cut", "Copy", "Paste", "Paste look", "Duplicate", "Delete node", "Wrap in frame", "Make component", "Make style from this node", "Hide in the preview", "Lock in the preview"}) {
            const mkkit::Command* c = m_shell.commands.find(name);
            if (ImGui::MenuItem(m_shell.commands.label(name), m_shell.commands.shortcutOf(name).c_str(), false, c && mkkit::Commands::enabled(*c))) m_treeCommand = name;
        }
        ImGui::EndPopup();
    }
    if (!node.name.empty()) { // the kind (frame, text, ...) in secondary gray at the right end of the row, where the name leaves room
        const float x = marksLeft - ImGui::CalcTextSize(node.kind.c_str()).x - ImGui::GetStyle().FramePadding.x;
        const float nameEnd = rowMin.x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(label.c_str()).x;
        if (x > nameEnd + ImGui::GetStyle().ItemSpacing.x) ImGui::GetWindowDrawList()->AddText(ImVec2(x, rowMin.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), node.kind.c_str());
    }
    if (open) {
        for (u32 i = 0; i < node.children.size(); ++i) {
            path.push_back(i);
            drawTreeNode(node.children[i], path);
            path.pop_back();
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void App::drawTree() {
    std::string editComponent;
    m_treeFocused = false;
    bool* open = m_shell.dock.panel("Tree"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconTree, "Tree").c_str(), open);
    m_treeFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (m_file.empty()) {} // the preview says what to do, once
    else if (m_source.root.children.empty()) ImGui::TextDisabled(tr("No board"));
    else {
        const bool editable = m_sourceError.empty() && !m_source.exported;
        ImGui::BeginDisabled(!editable);
        const SourceNode* sel = m_hasSelection ? findNode(m_source, m_selected) : nullptr;
        const bool one = m_also.empty();
        ImGui::BeginDisabled(!sel || m_selected.empty());
        if (iconButton(kIconRemove, tr("Delete node"), true)) deleteNode();
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (sel && one && sel->kind == "use" && sel->args.rfind("ui/", 0) == 0) {
            ImGui::SameLine();
            if (iconButton(kIconEdit, tr("Edit component"), true)) {
                editComponent = sel->args; // after the tree: opening replaces the nodes being walked
            }
        }
        if (m_source.exported) ImGui::TextDisabled(tr("Penpot export: read-only"));
        ImGui::Separator();
        ImGui::BeginChild("tree");
        Path path;
        drawTreeNode(m_source.root.children[0], path);
        ImGui::EndChild();
        if (const char* command = std::exchange(m_treeCommand, nullptr)) m_shell.commands.run(command); // only if it is enabled
        if (std::exchange(m_treeDrop.set, false)) moveSelection(Path(m_treeDrop.parent), m_treeDrop.at);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_drag == 0) m_hasPressed = false;
    }
    ImGui::End();
    if (!editComponent.empty()) requestFile(editComponent);
}

// ---------------------------------------------------------------- Inspector rows (common properties with their own widgets)

} // namespace mkui::tool
