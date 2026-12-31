// MkUI window: fake values and live values.
#include "AppShared.h"
#include "Checks.h"

#include <mkcontract/Files.h>

#include <utility>

namespace mkui::tool {
namespace {

void addField(std::vector<App::FakeField>& out, std::string path, const std::string& list, ValueKind kind, bool image = false) {
    if (!path.empty() && path[0] == '!') path.erase(0, 1);
    if (path.empty() || path == "option" || path == "tooltip" || path == "typeKey" || path == "row.folded" || path == "row.parent" || path.rfind("machine.", 0) == 0) return;
    for (App::FakeField& f : out)
        if (f.path == path && f.list == list) {
            if (f.kind == ValueKind::String && kind != ValueKind::String) f.kind = kind; // a widget or binding says more than a text
            f.image |= image;
            return;
        }
    out.push_back({path, list, kind, image});
}

void blankField(std::vector<App::FakeField>& out, const std::string& path, const std::string& list) { // starts empty: 0
    for (App::FakeField& f : out)
        if (f.path == path && f.list == list) f.blank = true;
}

void textFields(std::vector<App::FakeField>& out, const std::string& text, const std::string& list) {
    for (size_t i = 0; (i = text.find('{', i)) != std::string::npos; ++i) {
        const size_t close = text.find('}', i + 1);
        if (close == std::string::npos) break;
        std::string name = text.substr(i + 1, close - i - 1);
        name = name.substr(0, name.find(':'));
        if (!name.empty() && name.find(' ') == std::string::npos) addField(out, name, list, ValueKind::String);
        i = close;
    }
}

std::string leafOf(const std::string& path) {
    const size_t dot = path.rfind('.');
    return path.substr(dot == std::string::npos ? 0 : dot + 1);
}

std::string defaultValue(const App::FakeField& f) {
    if (f.image) return kPlaceholderImage;
    if (f.blank) return {};
    switch (f.kind) {
    case ValueKind::Bool: return "true";
    case ValueKind::Float: return "0.6";
    case ValueKind::Int: return "0";
    case ValueKind::Color: return "#3B6FE0FF";
    case ValueKind::Array: return "3";
    default: return leafOf(f.path); // the field's own name reads well in a layout
    }
}

ValueModel& childAt(ValueModel& m, const std::string& path, std::string& leaf) {
    ValueModel* cur = &m;
    size_t a = 0;
    for (size_t dot; (dot = path.find('.', a)) != std::string::npos; a = dot + 1) cur = &cur->child(path.substr(a, dot - a));
    leaf = path.substr(a);
    return *cur;
}

u32 parseColor(const std::string& s) {
    std::string hex = s[0] == '#' ? s.substr(1) : s;
    if (hex.size() == 6) hex += "FF";
    const u32 v = static_cast<u32>(std::strtoul(hex.c_str(), nullptr, 16)); // RRGGBBAA → rgba() order
    return rgba(static_cast<u8>(v >> 24), static_cast<u8>(v >> 16), static_cast<u8>(v >> 8), static_cast<u8>(v));
}

void setValue(ValueModel& m, const std::string& path, ValueKind kind, const std::string& value) {
    std::string leaf;
    ValueModel& at = childAt(m, path, leaf);
    switch (kind) {
    case ValueKind::Bool: at.set(leaf, value == "true" || value == "1"); break;
    case ValueKind::Float: at.set(leaf, static_cast<f32>(std::atof(value.c_str()))); break;
    case ValueKind::Int: at.set(leaf, static_cast<i32>(std::atoi(value.c_str()))); break;
    case ValueKind::Color: at.setColor(leaf, parseColor(value.empty() ? "#FFFFFFFF" : value)); break;
    default: at.set(leaf, value); break;
    }
}

constexpr int kMostRows = 1000; // of a list: a game may draw its pictures from parts

std::string rowKey(const std::string& list, int row) { return list + "[" + std::to_string(row) + "]."; }

// Stored or default
const std::string& valueOf(Values& values, const std::string& key, const App::FakeField& f) {
    auto it = values.find(key);
    if (it == values.end()) it = values.emplace(key, defaultValue(f)).first;
    if (f.image && it->second == leafOf(f.path)) it->second = kPlaceholderImage; // saved before 0.24, when pictures got their field's name too
    return it->second;
}

} // namespace

std::string listOf(const App::FakeField& array) { return array.list.empty() ? array.path : array.list + "[]." + array.path; }

std::string listAround(const Document& doc, i32 node) {
    std::string list;
    for (; node >= 0; node = doc.nodes[static_cast<size_t>(node)].parent)
        if (const Node& n = doc.nodes[static_cast<size_t>(node)]; n.widget == WidgetKind::List) list = list.empty() ? n.field : n.field + "[]." + list;
    return list;
}

std::vector<App::FakeField> fieldsOf(const Document& doc, Host& host) {
    std::vector<App::FakeField> fields;
    for (size_t i = 0; i < doc.nodes.size(); ++i) {
        const Node& n = doc.nodes[i];
        const std::string list = listAround(doc, n.parent); // its rows hold this node's fields
        for (const std::string* f : {&n.visibleField, &n.disabledField, &n.dragField}) addField(fields, *f, list, ValueKind::Bool);
        addField(fields, n.outlineColorField, list, ValueKind::Color);
        addField(fields, n.gradientField, list, ValueKind::String);
        for (const std::string* f : {&n.outlineField, &n.squeezeField, &n.skewField, &n.widthRatioField, &n.scaleField, &n.offsetXField, &n.offsetYField, &n.opacityField, &n.brightnessField,
                                     &n.fontSizeField, &n.sweepField, &n.turnField})
            addField(fields, *f, list, ValueKind::Float);
        addField(fields, n.colorField, list, ValueKind::Color);
        addField(fields, n.imageField, list, ValueKind::String, true);
        for (const WhenRule& w : n.whens) // "when {field} ...": a number, a word or a flag, as the condition asks
            if (std::none_of(doc.locals.begin(), doc.locals.end(), [&](const LocalValue& l) { return l.name == w.field; }) && w.field.rfind("machine.", 0) != 0) addField(fields, w.field, list, w.cmp == Cmp::Truthy || w.kind == WhenValue::Bool ? ValueKind::Bool : w.kind == WhenValue::String ? ValueKind::String : ValueKind::Float);
        const auto own = [&](const std::string& field) { // the screen's own values need none
            return std::any_of(doc.locals.begin(), doc.locals.end(), [&](const LocalValue& l) { return l.name == field; }) || field.rfind("machine.", 0) == 0;
        };
        const auto condition = [&](const WhenRule& w) {
            if (!own(w.field)) addField(fields, w.field, list, w.cmp == Cmp::Truthy || w.kind == WhenValue::Bool ? ValueKind::Bool : w.kind == WhenValue::String ? ValueKind::String : ValueKind::Float);
        };
        if (n.hasVisibleWhen) condition(n.visibleWhen);
        addField(fields, n.indentField, list, ValueKind::Float);
        if (!own(n.pageField)) addField(fields, n.pageField, list, ValueKind::Float);
        for (const std::string& part : n.hsv)
            if (float unused = 0; !isNumber(part, unused) && !own(part)) addField(fields, part, list, ValueKind::Float);
        for (const std::string* part : {&n.map[0], &n.map[1], &n.map[2], &n.map[3], &n.mapX, &n.mapY})
            if (float unused = 0; !isNumber(*part, unused) && !own(*part)) addField(fields, *part, list, ValueKind::Float);
        if (n.widget == WidgetKind::Sizer && !own(n.field)) addField(fields, n.field, list, ValueKind::Float), blankField(fields, n.field, list);
        switch (n.widget) {
        case WidgetKind::Radio:
            if (n.pickRow && !own(n.field)) addField(fields, n.field, list, ValueKind::Int);
            else if (!n.pickRow) condition(n.pick);
            break;
        case WidgetKind::Step:
            if (!own(n.field)) addField(fields, n.field, list, ValueKind::Float);
            break;
        case WidgetKind::Pad:
            if (!own(n.field)) addField(fields, n.field, list, ValueKind::Float);
            if (!own(n.fieldY)) addField(fields, n.fieldY, list, ValueKind::Float);
            break;
        case WidgetKind::Toggle: addField(fields, n.field, list, ValueKind::Bool); break;
        case WidgetKind::Slider: addField(fields, n.field, list, ValueKind::Float); break;
        case WidgetKind::Select: addField(fields, n.field, list, ValueKind::Int); break;
        case WidgetKind::TextInput: addField(fields, n.field, list, ValueKind::String); break;
        case WidgetKind::List: addField(fields, n.field, list, ValueKind::Array); break;
        default: break;
        }
        if (n.rowFor == RowFor::When) condition(n.rowWhen);
        if (n.widget == WidgetKind::List) { // what its view asks for, of the screen and of its rows
            const ListView& view = n.view;
            const std::string rows = list.empty() ? n.field : list + "[]." + n.field;
            for (const std::string* f : {&view.sortField, &view.sameField, &view.searchField}) {
                if (f->empty() || own(*f)) continue;
                addField(fields, *f, list, ValueKind::String);
                blankField(fields, *f, list);
            }
            if (!own(view.sortDownField)) addField(fields, view.sortDownField, list, ValueKind::Bool);
            for (const ListView::Sort& by : view.sort) addField(fields, by.field, rows, ValueKind::String);
            for (const std::string& f : view.searchIn) addField(fields, f, rows, ValueKind::String);
            for (const std::string* f : {&view.sameRow, &view.group, &view.rowKey}) addField(fields, *f, rows, ValueKind::String);
            addField(fields, view.foldField, rows, ValueKind::Int);
            for (const WhenRule& w : view.filters)
                if (!own(w.field)) addField(fields, w.field, rows, w.cmp == Cmp::Truthy || w.kind == WhenValue::Bool ? ValueKind::Bool : w.kind == WhenValue::String ? ValueKind::String : ValueKind::Float);
        }
        textFields(fields, !n.textKey.empty() ? host.text(n.textKey) : n.textContent, list);
        if (!n.tooltipKey.empty()) textFields(fields, host.text(n.tooltipKey), list);
    }
    std::erase_if(fields, [&](const App::FakeField& f) { // the screen keeps these itself
        return std::any_of(doc.locals.begin(), doc.locals.end(), [&](const LocalValue& l) { return l.name == f.path; });
    });
    return fields;
}

namespace {

void fillModel(ValueModel& model, const std::vector<App::FakeField>& fields, Values& values, const std::string& list, const std::string& at) {
    for (const App::FakeField& f : fields) {
        if (f.list != list) continue;
        const std::string key = at + f.path;
        if (f.kind != ValueKind::Array) {
            setValue(model, f.path, f.kind, valueOf(values, key, f));
            continue;
        }
        const int rows = std::clamp(std::atoi(valueOf(values, key, f).c_str()), 0, kMostRows);
        std::string leaf;
        std::vector<ValueModel>& items = childAt(model, f.path, leaf).list(leaf);
        items.resize(static_cast<size_t>(rows));
        for (int r = 0; r < rows; ++r) fillModel(items[static_cast<size_t>(r)], fields, values, listOf(f), rowKey(key, r));
    }
}

} // namespace

ValueModel modelOf(const std::vector<App::FakeField>& fields, Values& values) {
    ValueModel model;
    fillModel(model, fields, values, {}, {});
    return model;
}

std::string screenStem(const std::string& uiFile) {
    std::string stem = ownPath(uiFile).substr(3); // without "ui/"
    stem = stem.substr(0, stem.size() - 3);
    std::replace(stem.begin(), stem.end(), '/', '_');
    return stem;
}

std::filesystem::path valuesPath(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language) {
    if (uiFile.empty()) return {};
    return pathOf(project) / "art" / "ui" / "samples" / pathOf(screenStem(uiFile) + (set.empty() ? "" : "." + set) + (language.empty() ? "" : "@" + language) + ".values");
}

bool hasLanguageValues(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language) {
    std::error_code ec;
    return !uiFile.empty() && !language.empty() && std::filesystem::exists(valuesPath(project, uiFile, set, language), ec);
}

Values savedValues(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language) {
    Values values = readValues(valuesPath(project, uiFile, set));
    if (hasLanguageValues(project, uiFile, set, language))
        for (auto& [key, value] : readValues(valuesPath(project, uiFile, set, language))) values[key] = value;
    return values;
}

bool saveValuesOf(const std::string& project, const std::string& uiFile, const std::string& set, const std::string& language, const Values& values) {
    if (!hasLanguageValues(project, uiFile, set, language)) return writeValues(valuesPath(project, uiFile, set), uiFile, values);
    const Values base = readValues(valuesPath(project, uiFile, set));
    Values own;
    for (const auto& [key, value] : values)
        if (const auto at = base.find(key); at == base.end() || at->second != value) own[key] = value;
    return writeValues(valuesPath(project, uiFile, set, language), uiFile, own);
}

std::vector<std::filesystem::path> sampleFilesOf(const std::string& project, const std::string& uiFile) {
    std::vector<std::filesystem::path> files;
    if (uiFile.empty()) return files;
    const std::string stem = screenStem(uiFile);
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(pathOf(project) / "art" / "ui" / "samples", ec)) {
        const std::string name = utf8Of(e.path().filename());
        if (name.size() > stem.size() && name.rfind(stem, 0) == 0 && (name[stem.size()] == '.' || name[stem.size()] == '@')) files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::filesystem::path backdropPath(const std::string& project, const std::string& uiFile, const std::string& set) {
    if (uiFile.empty()) return {};
    std::error_code ec;
    const bool own = !set.empty() && set[0] != kPageMark;
    for (const std::string& name : {own ? set : std::string(), std::string()}) {
        std::filesystem::path p = valuesPath(project, uiFile, name);
        p.replace_extension(".png");
        if (std::filesystem::exists(p, ec)) return p;
    }
    return {};
}

std::vector<std::string> valueSetsOf(const std::string& project, const std::string& uiFile) {
    std::vector<std::string> sets;
    const std::filesystem::path base = valuesPath(project, uiFile, {});
    if (base.empty()) return sets;
    const std::string stem = utf8Of(base.stem()) + ".", extension = ".values";
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(base.parent_path(), ec)) {
        const std::string name = utf8Of(e.path().filename());
        if (name == stem + "values") sets.emplace_back();
        else if (name.size() > stem.size() + extension.size() && name.rfind(stem, 0) == 0 && name.ends_with(extension) && name.find('@') == std::string::npos) // "@en": a language of a set
            sets.push_back(name.substr(stem.size(), name.size() - stem.size() - extension.size()));
    }
    std::sort(sets.begin(), sets.end());
    return sets;
}

Values readValues(const std::filesystem::path& path) {
    Values values;
    std::string text;
    if (!readText(path, text)) return values;
    std::istringstream in(text);
    bool pairs = false; // "path value" lines, as MkEditor wrote them before MkUI
    for (std::string line; std::getline(in, line);) {
        line = trim(line);
        if (line.rfind("@format uivalues", 0) == 0) pairs = true;
        if (line.empty() || line[0] == '#' || line[0] == '@') continue;
        const std::string mark = pairs ? " " : " =";
        const size_t at = line.find(mark);
        if (at == std::string::npos) continue;
        std::string value = trim(line.substr(at + mark.size())); // nothing after it: an empty text
        for (size_t i = 0; (i = value.find("\\n", i)) != std::string::npos; ++i) value.replace(i, 2, "\n");
        values[line.substr(0, at)] = std::move(value);
    }
    return values;
}

// A line of its own for each value: line breaks inside one are written as \n
bool writeValues(const std::filesystem::path& path, const std::string& uiFile, const Values& values) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ostringstream out;
    out << "# Preview values for MkUI Designer (" << uiFile << "), not shipped\n";
    for (const auto& [key, v] : values) {
        out << key << " = ";
        for (const char c : v)
            if (c == '\n') out << "\\n";
            else if (c != '\r') out << c;
        out << "\n";
    }
    return mkcontract::writeFile(mkcontract::utf8Of(path), out.str());
}

int focusCheck(const std::string& project, const std::string& only) {
    ScreenChecker made(project);
    DesignerHost host;
    host.assets = pathOf(project) / "assets";
    host.quiet = true;
    std::vector<std::string> files;
    host.loadStrings(gameLanguage(project, gameLanguages(host)));
    host.loadBindings();
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) host.moduleAssets.push_back(module.path() / "assets");
    listAssets(host.assets / "ui", "ui/", {".ui"}, true, files);
    for (const std::filesystem::path& m : host.moduleAssets) listAssets(m / "ui", "ui/", {".ui"}, true, files);
    files.erase(std::unique(files.begin(), files.end()), files.end()); // listAssets sorts
    std::erase(files, std::string(kThemeFile));
    int failed = 0, checked = 0;
    for (const std::string& f : files) {
        if (only.empty() ? f.rfind("ui/components/", 0) == 0 : f != only) continue; // components are checked in the screens using them
        std::string text;
        Document doc;
        Theme theme;
        host.readFile(f, text);
        loadTheme(theme, host);
        parseDocument(text, f, doc, host, &theme);
        const std::vector<App::FakeField> fields = fieldsOf(doc, host);
        const std::vector<std::string> sets = made.sets(f);
        bool widgets = false, bad = false;
        for (const std::string& set : sets) {
            Values values = made.valuesOf(f, set, made.language);
            ValueModel model = modelOf(fields, values);
            System ui(host, valueBinder());
            const ScreenId screen = ui.open(f);
            ui.bind(screen, model.model());
            ui.update({}, Viewport{0, 0, static_cast<f32>(kResolutions[0].w), static_cast<f32>(kResolutions[0].h)}, 0.0);
            ui.render();
            const FocusMap map = ui.focusMap(screen);
            if (map.stops.empty()) continue;
            widgets = true;
            const std::string name = f + (set.empty() ? "" : " (" + set + ")");
            if (!map.navigation) {
                std::printf("FOCUS off %s: %zu widget(s), mouse only (no navigation line)\n", name.c_str(), map.stops.size());
                continue;
            }
            bad |= !map.problems.empty();
            std::printf("FOCUS %s %s: %zu widget(s)\n", map.problems.empty() ? "ok" : "FAIL", name.c_str(), map.stops.size());
            for (const std::string& p : map.problems) std::printf("  %s\n", p.c_str());
        }
        checked += widgets, failed += bad;
    }
    if (!only.empty() && std::find(files.begin(), files.end(), only) == files.end()) {
        std::printf("FOCUS FAIL no file %s\n", only.c_str());
        ++failed;
    }
    std::printf("FOCUS %s: %d screen(s) with widgets, %d failed\n", failed ? "FAIL" : "PASS", checked, failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

void App::collectFields() {
    std::vector<FakeField> fields = fieldsOf(m_doc, m_host);
    const bool changed = fields.size() != m_fields.size() ||
                         !std::equal(fields.begin(), fields.end(), m_fields.begin(), [](const FakeField& a, const FakeField& b) {
                             return a.path == b.path && a.list == b.list && a.kind == b.kind && a.image == b.image;
                         });
    if (fields.empty() && m_valueSets.empty()) m_everythingOn = true;
    if (!changed) return;
    m_fields = std::move(fields);
    pickMadeUp();
    buildModel();
}

// Without a value set of its own the screen shows one of its made-up pages
void App::pickMadeUp() {
    const std::string key = m_file + "\n" + m_language + "\n" + m_text;
    if (key != m_madeUpKey) {
        m_madeUpKey = key;
        ScreenChecker checker(m_project);
        checker.setDraft(m_file, m_text);
        if (!m_language.empty()) checker.language = m_language;
        m_madeUp = std::make_shared<MadeUp>(checker.madeUp(m_file));
    }
    const std::vector<std::string>& pages = m_madeUp->pages;
    const bool page = std::find(pages.begin(), pages.end(), m_valueSet) != pages.end();
    if (!m_everythingOn && !page && m_valueSets.empty()) {
        if (pages.empty()) m_everythingOn = true;
        else m_valueSet = pages.front();
    }
    if (!m_everythingOn && onMadeUpPage()) m_values = m_madeUp->of(m_valueSet);
}

bool App::onMadeUpPage() const { return !m_valueSet.empty() && m_valueSet[0] == kPageMark; }

void App::buildModel() {
    const ValueModel old = std::exchange(m_model, modelOf(m_fields, m_values)); // the screen's list rows point into it until they are made again
    if (m_screen == kNoScreen) return;
    m_ui->bind(m_screen, Model{}); // the new model has the old one's address: bind alone would keep the rows
    if (m_valuesOn) m_ui->bind(m_screen, m_model.model());
    m_ui->render(); // makes them now: the next update reads them before it would
}

void App::loadValues() {
    if (!m_madeUp) m_madeUp = std::make_shared<MadeUp>();
    m_valueSets = valueSetsOf(m_project, m_file);
    if (!m_everythingOn && !m_valueSets.empty() && !onMadeUpPage() && std::find(m_valueSets.begin(), m_valueSets.end(), m_valueSet) == m_valueSets.end()) m_valueSet = m_valueSets.front();
    m_values = m_everythingOn || m_valueSets.empty() || onMadeUpPage() ? Values{} : savedValues(m_project, m_file, m_valueSet, m_language); // a page's come with the fields
    m_fields.clear();
}

bool App::pickValueSet(const std::string& name) {
    if (!m_madeUp) return false; // no screen
    const std::vector<std::string>& pages = m_madeUp->pages;
    const bool everything = name.size() == 1 && name[0] == kPageMark;
    if (!everything && std::find(m_valueSets.begin(), m_valueSets.end(), name) == m_valueSets.end() && std::find(pages.begin(), pages.end(), name) == pages.end()) return false;
    m_valueSet = everything ? std::string() : name, m_everythingOn = everything;
    loadValues();
    collectFields();
    return true;
}

bool App::newValueSet(const std::string& name) {
    if (name.find('@') != std::string::npos || std::find(m_valueSets.begin(), m_valueSets.end(), name) != m_valueSets.end()) {
        notify(trf("%s exists already", name.c_str()), true);
        return false;
    }
    m_valueSet = name, m_everythingOn = false;
    saveValues();
    return true;
}

// The value sets of the screen, and the made-up values it starts with
void App::valueSetCombo(const char* id) {
    const auto label = [](const std::string& set) { return set.empty() ? std::string(tr("Default")) : set[0] == kPageMark ? set.substr(1) : set; };
    ImGui::BeginDisabled(!m_valuesOn || m_file.empty());
    if (ImGui::BeginCombo(id, m_everythingOn ? tr("Everything on") : label(m_valueSet).c_str())) {
        std::string picked;
        bool pick = false;
        for (const std::string& set : m_valueSets)
            if (ImGui::Selectable((label(set) + "##" + set).c_str(), !m_everythingOn && set == m_valueSet)) picked = set, pick = true;
        if (!m_valueSets.empty()) ImGui::Separator();
        ImGui::TextDisabled("%s", tr("Made up"));
        for (const std::string& page : m_madeUp->pages) {
            if (ImGui::Selectable((label(page) + "##" + page).c_str(), !m_everythingOn && page == m_valueSet)) picked = page, pick = true;
            ImGui::SetItemTooltip("%s", tr("Made-up values: one page of the screen, without what lies in the same place"));
        }
        if (ImGui::Selectable(tr("Everything on"), m_everythingOn)) picked = std::string(1, kPageMark), pick = true;
        ImGui::SetItemTooltip("%s", tr("Made-up values: every part of the screen shows at once, also parts the game never shows together"));
        ImGui::Separator();
        if (ImGui::Selectable(tr("New value set..."))) m_nameDialog = 3;
        if (!m_language.empty() && m_language != kPseudoLanguage && !m_valueSets.empty() && canSaveValues() && m_language != gameLanguage(m_project, m_languages)) {
            const bool own = hasLanguageValues(m_project, m_file, m_valueSet, m_language);
            if (ImGui::Selectable(trf("Own values in %s", m_language.c_str()).c_str(), own) && !own && !writeValues(valuesPath(m_project, m_file, m_valueSet, m_language), m_file, {}))
                notify(trf("Cannot write %s", utf8Of(valuesPath(m_project, m_file, m_valueSet, m_language)).c_str()), true);
            ImGui::SetItemTooltip("%s", tr("What you change while the preview shows this language is kept for it alone: names and texts the game itself translates"));
        }
        ImGui::EndCombo();
        if (pick) pickValueSet(picked);
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", tr("The values the screen is shown with: one set for each situation it is seen in"));
}

void App::saveValues() {
    if (m_file.empty() || !canSaveValues()) return;
    if (m_everythingOn || onMadeUpPage()) m_everythingOn = false, m_valueSet.clear(); // the first edit makes the default set
    if (!saveValuesOf(m_project, m_file, m_valueSet, m_language, m_values)) notify(trf("Cannot write %s", utf8Of(valuesPath(m_project, m_file, m_valueSet)).c_str()), true);
    m_valueSets = valueSetsOf(m_project, m_file);
}

void App::drawValues() {
    bool* open = m_shell.dock.panel("Values"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconData, "Values").c_str(), open);
    if (m_file.empty()) {
        ImGui::End();
        return;
    }
    if (checkbox(tr("Use these values"), &m_valuesOn)) buildModel();
    ImGui::SetItemTooltip("%s\n%s", tr("Off: the screen as the game shows it with no view model bound"), tr("Saved in art/ui/samples/ (not shipped)"));
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
    valueSetCombo("##set");
    ImGui::SameLine();
    if (iconButton(kIconAdd, tr("New value set"))) m_nameDialog = 3;
    if (m_fields.empty()) ImGui::TextDisabled(tr("This screen binds no fields"));
    if (!canSaveValues()) ImGui::TextWrapped("%s", tr("These are made up. Pick a value set to edit it, or add one"));
    ImGui::Separator();
    ImGui::BeginDisabled(!canSaveValues());
    bool changed = false, commit = false;
    auto edit = [&](const FakeField& f, const std::string& key, const char* label) {
        std::string& v = m_values[key];
        if (v.empty() && f.kind != ValueKind::String) v = defaultValue(f);
        ImGui::PushID(key.c_str());
        ImGui::SetNextItemWidth(-ImGui::GetContentRegionAvail().x * 0.45f);
        switch (f.kind) {
        case ValueKind::Bool: {
            bool b = v == "true";
            if (checkbox(label, &b)) v = b ? "true" : "false", changed = commit = true;
            break;
        }
        case ValueKind::Float: {
            float x = static_cast<float>(std::atof(v.c_str()));
            if (ImGui::DragFloat(label, &x, 0.01f)) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%g", x);
                v = buf, changed = true;
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            break;
        }
        case ValueKind::Int:
        case ValueKind::Array: {
            int x = std::atoi(v.c_str());
            if (f.kind == ValueKind::Array ? ImGui::SliderInt(label, &x, 0, 20, tr("%d rows")) : ImGui::InputInt(label, &x)) v = std::to_string(x), changed = true;
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            break;
        }
        case ValueKind::Color: {
            const u32 c = parseColor(v.empty() ? "#FFFFFFFF" : v);
            float rgba4[4] = {(c & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, ((c >> 16) & 0xFF) / 255.0f, (c >> 24) / 255.0f};
            bool finished = false;
            if (colorEdit(label, rgba4, ImGuiColorEditFlags_AlphaBar, &finished)) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "#%02X%02X%02X%02X", static_cast<int>(rgba4[0] * 255 + 0.5f), static_cast<int>(rgba4[1] * 255 + 0.5f),
                              static_cast<int>(rgba4[2] * 255 + 0.5f), static_cast<int>(rgba4[3] * 255 + 0.5f));
                v = buf, changed = true;
            }
            commit |= finished;
            break;
        }
        default:
            if (f.image) { // a picture of the project, the placeholder or none
                const char* shown = v == kPlaceholderImage ? tr("(placeholder)") : v.empty() ? tr("(none)") : v.c_str();
                if (ImGui::BeginCombo(label, shown, ImGuiComboFlags_HeightLarge)) {
                    if (ImGui::IsWindowAppearing()) {
                        m_imageFiles.clear();
                        for (const char* folder : {"ui", "textures"}) listAssets(m_host.assets / folder, std::string(folder) + "/", {".png", ".jpg", ".jpeg", ".svg"}, true, m_imageFiles);
                    }
                    const auto choice = [&](const char* text, const std::string& value) {
                        if (ImGui::Selectable(text, v == value)) v = value, changed = commit = true;
                    };
                    choice(tr("(placeholder)"), kPlaceholderImage);
                    choice(tr("(none)"), "");
                    for (const std::string& file : m_imageFiles) choice(file.c_str(), file);
                    ImGui::EndCombo();
                }
                break;
            }
            if (inputLine(label, v)) changed = true;
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            break;
        }
        ImGui::PopID();
    };
    const std::function<void(const std::string&, const std::string&)> editAll = [&](const std::string& list, const std::string& at) {
        for (const FakeField& f : m_fields) {
            if (f.list != list) continue;
            const std::string key = at + f.path;
            edit(f, key, f.path.c_str());
            if (f.kind != ValueKind::Array) continue;
            const int rows = std::clamp(std::atoi(m_values[key].c_str()), 0, kMostRows);
            ImGui::Indent();
            for (int r = 0; r < rows; ++r) {
                const std::string row = f.path + "[" + std::to_string(r) + "]";
                if (!ImGui::TreeNodeEx((row + "##" + key).c_str(), r == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0)) continue;
                editAll(listOf(f), rowKey(key, r));
                ImGui::TreePop();
            }
            ImGui::Unindent();
        }
    };
    editAll({}, {});
    ImGui::EndDisabled();
    if (changed) buildModel();
    if (commit) saveValues();
    drawLive();
    ImGui::End();
}

// ---------------------------------------------------------------- Live connection (real view-model values)

namespace {

// How many rows a list has in what was sent: "<list>Count", as its arrays are fixed slots, else all of them. -1: there is no such list
int rowsSent(const Values& sent, const std::string& list, const std::string& count) {
    const std::string first = list + "[";
    int rows = -1;
    for (auto it = sent.lower_bound(first); it != sent.end() && it->first.rfind(first, 0) == 0; ++it) rows = std::max(rows, std::atoi(it->first.c_str() + first.size()) + 1);
    if (const auto it = sent.find(count); it != sent.end()) return std::max(std::atoi(it->second.c_str()), 0);
    return rows;
}

// list, at: the rows the fields are in and the key of the one that is filled; from: where the game has that row
int takeRows(const Values& sent, const std::vector<App::FakeField>& fields, Values& values, const std::string& list, const std::string& at, const std::string& from) {
    int taken = 0; // only what the screen shows: the game sends every field and every free slot of its lists
    for (const App::FakeField& f : fields) {
        if (f.list != list) continue;
        const std::string key = at + f.path;
        if (f.kind != ValueKind::Array) { // the runtime looks in the row, then in the screen's view model
            auto it = sent.find(from + f.path);
            if (it == sent.end()) it = sent.find(f.path);
            if (it != sent.end()) values[key] = it->second, ++taken;
            continue;
        }
        std::string source = from + f.path;
        int rows = rowsSent(sent, source, source + "Count");
        if (rows < 0 && !from.empty()) source = f.path, rows = rowsSent(sent, source, source + "Count");
        rows = std::clamp(rows, 0, kMostRows);
        values[key] = std::to_string(rows), ++taken;
        for (int r = 0; r < rows; ++r) taken += takeRows(sent, fields, values, listOf(f), rowKey(key, r), rowKey(source, r));
    }
    return taken;
}

} // namespace

int takeSent(const Values& sent, const std::vector<App::FakeField>& fields, Values& values) { return takeRows(sent, fields, values, {}, {}, {}); }

// A running game or editor of this project (MealKit tool contract) answers ui/screens and ui/values?screen=<path> with the
// view model bound to that screen as "path value" pairs. Its arrays are fixed slots; a "<list>Count" field says how many are used
static int liveValues(const mkcontract::live::Instance& from, const std::string& file, const std::vector<App::FakeField>& fields, Values& values, std::string& what, int wait) {
    const mkcontract::live::HttpResult r = mkcontract::live::request(from, "GET", "ui/values?screen=" + mkcontract::live::urlEncode(file), {}, wait);
    mkcontract::Json json;
    if (r.status != 200 || !mkcontract::Json::parse(r.body, json) || !json["ok"].flag()) {
        mkcontract::Json err;
        what = r.status == 0 ? std::string(tr("No answer")) : mkcontract::Json::parse(r.body, err) ? err["error"].str("error") : std::string(tr("Bad answer"));
        return -1;
    }
    what = json["model"].str("?");
    Values sent;
    for (const mkcontract::Json& pair : json["values"].array)
        if (pair.array.size() == 2) sent[pair.array[0].str()] = pair.array[1].str();
    return takeSent(sent, fields, values);
}

bool App::takeLiveValues(const mkcontract::live::Instance& from, bool quiet) {
    std::string what;
    const int taken = liveValues(from, m_file, m_fields, m_values, what, 250);
    if (taken < 0) {
        if (!quiet) m_liveStatus = what;
        return false;
    }
    buildModel();
    if (!quiet) {
        saveValues();
        m_liveStatus = trf("Took %d values of %s", taken, what.c_str());
    }
    return true;
}

int takeValues(const std::string& project, const std::string& file, const std::string& set, const std::string& language) {
    DesignerHost host;
    host.assets = pathOf(project) / "assets";
    host.quiet = true;
    std::error_code ec;
    for (const auto& module : std::filesystem::directory_iterator(pathOf(project) / "modules", ec)) host.moduleAssets.push_back(module.path() / "assets");
    const std::string own = gameLanguage(project, gameLanguages(host));
    host.loadStrings(own);
    host.loadBindings();
    int saved = 0;
    bool failed = false;
    for (const mkcontract::live::Instance& in : mkcontract::live::findInstances(project)) {
        const mkcontract::live::HttpResult r = mkcontract::live::request(in, "GET", "ui/screens", {}, 2000);
        mkcontract::Json json;
        if (r.status != 200 || !mkcontract::Json::parse(r.body, json)) continue; // one that isn't running anymore
        for (const mkcontract::Json& screen : json["screens"].array) {
            const std::string path = screen["path"].str();
            if (screen["model"].str().empty() || (!file.empty() && path != file)) continue;
            std::string text, what;
            if (!host.readFile(path, text)) continue;
            Document doc;
            Theme theme;
            loadTheme(theme, host);
            parseDocument(text, path, doc, host, &theme);
            Values values;
            const int taken = liveValues(in, path, fieldsOf(doc, host), values, what, 5000);
            std::error_code none;
            bool ok = taken >= 0;
            if (ok && !language.empty() && language != own && std::filesystem::exists(valuesPath(project, path, set), none) && !hasLanguageValues(project, path, set, language))
                ok = writeValues(valuesPath(project, path, set, language), path, {}); // the next line fills it
            ok = ok && saveValuesOf(project, path, set, language, values);
            std::printf("TAKE %s %s%s%s: %s\n", ok ? "ok" : "FAIL", path.c_str(), set.empty() ? "" : (" (" + set + ")").c_str(), language.empty() ? "" : (" " + language).c_str(), taken < 0 ? what.c_str() : (std::to_string(taken) + " values of " + what).c_str());
            if (ok) ++saved;
            else failed = true;
        }
        if (saved || failed) break; // not from two games
    }
    if (!saved && !failed) std::printf("TAKE FAIL no running game has %s open\n", file.empty() ? "a screen" : file.c_str());
    std::fflush(stdout);
    return saved && !failed ? 0 : 1;
}

namespace {

// The game draws a few frames without its UI meanwhile. "" when the picture is written
std::string takeBackdropFrom(const mkcontract::live::Instance& in, const std::string& project, const std::string& file, const std::string& set) {
    using mkcontract::live::request;
    if (in.kind != "game") return tr("Only a game that runs in a window of its own can give its picture");
    if (request(in, "POST", "ui/hide", "frames=60", 1000).status != 200) return tr("This game's engine is too old to give its picture");
    const std::string name = "mkui_" + std::to_string(static_cast<long long>(std::filesystem::file_time_type::clock::now().time_since_epoch().count()));
    const mkcontract::live::HttpResult r = request(in, "POST", "agent/capture", "name=" + name, 1000);
    mkcontract::Json json;
    if (r.status != 200 || !mkcontract::Json::parse(r.body, json)) return tr("The game gave no picture");
    std::filesystem::path from = pathOf(json["path"].str());
    if (from.is_relative()) from = pathOf(project) / from;
    if (utf8Of(from.filename()) != name + ".png") return tr("The game gave no picture");
    Canvas picture;
    bool got = false;
    for (int i = 0; i < 60 && !got; ++i) { // half written ones don't load
        SDL_Delay(50);
        got = readPicture(from, picture);
    }
    std::error_code ec;
    std::filesystem::remove(from, ec);
    if (!got) return tr("The game gave no picture");
    for (size_t i = 3; i < picture.pixels.size(); i += 4) picture.pixels[i] = 255;
    std::filesystem::path to = valuesPath(project, file, set.empty() || set[0] == kPageMark ? std::string() : set);
    to.replace_extension(".png");
    return writePicture(to, picture) ? std::string() : trf("Cannot write %s", utf8Of(to).c_str());
}

} // namespace

int takeBackdrop(const std::string& project, const std::string& file, const std::string& set) {
    std::string why = "no running game";
    for (const mkcontract::live::Instance& in : mkcontract::live::findInstances(project))
        if (why = takeBackdropFrom(in, project, file, set); why.empty()) break;
    std::printf("BACKDROP %s %s%s%s\n", why.empty() ? "ok" : "FAIL", file.c_str(), set.empty() ? "" : (" (" + set + ")").c_str(), why.empty() ? "" : (": " + why).c_str());
    std::fflush(stdout);
    return why.empty() ? 0 : 1;
}

void App::drawLive() {
    if (m_project.empty()) return;
    // The list of running games/editors, and what each has open, every two seconds
    if (m_time - m_liveCheck > 2.0) {
        m_liveCheck = m_time;
        std::vector<mkcontract::live::Instance> found = mkcontract::live::findInstances(m_project);
        const int followPid = m_follow >= 0 && m_follow < static_cast<int>(m_live.size()) ? static_cast<int>(m_live[m_follow].pid) : -1;
        m_live = std::move(found);
        m_follow = -1;
        m_liveScreens.assign(m_live.size(), std::string());
        for (size_t i = 0; i < m_live.size(); ++i) {
            if (static_cast<int>(m_live[i].pid) == followPid) m_follow = static_cast<int>(i);
            const mkcontract::live::HttpResult r = mkcontract::live::request(m_live[i], "GET", "ui/screens", {}, 150);
            mkcontract::Json json;
            if (r.status == 503) m_liveScreens[i] = "not playing";
            else if (r.status != 200 || !mkcontract::Json::parse(r.body, json)) m_liveScreens[i] = "no ui/ service (older engine?)";
            else
                for (const mkcontract::Json& sc : json["screens"].array) {
                    const std::string model = sc["model"].str();
                    m_liveScreens[i] += (m_liveScreens[i].empty() ? "" : ", ") + sc["path"].str() + (model.empty() ? "" : " (" + model + ")");
                }
        }
    }
    if (m_followFirst && !m_live.empty() && !m_file.empty()) {
        m_followFirst = false;
        m_follow = 0;
        m_liveStatus = tr("Following (values update twice a second)");
    }
    if (m_follow >= 0 && m_follow < static_cast<int>(m_live.size()) && m_time - m_followTime > 0.5) {
        m_followTime = m_time;
        if (!takeLiveValues(m_live[m_follow], true)) m_follow = -1, m_liveStatus = tr("Follow stopped: the screen isn't open there");
    }

    form::section(tr("From a running game"));
    if (m_live.empty()) {
        mkkit::emptyState(tr("None running for this project."));
        ImGui::SetItemTooltip(tr("Start the game or press Play in the editor; saved .ui files reload there by themselves."));
        return;
    }
    drawLiveEdits();
    for (size_t i = 0; i < m_live.size(); ++i) {
        const mkcontract::live::Instance& in = m_live[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("%s %u", in.kind.c_str(), in.pid);
        ImGui::SameLine();
        ImGui::BeginDisabled(!canSaveValues());
        if (ImGui::SmallButton(tr("Take values"))) takeLiveValues(in, false);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip(tr("Copies the view model this game has bound to %s into these values"), m_file.c_str());
        ImGui::SameLine();
        bool follow = m_follow == static_cast<int>(i);
        if (checkbox(tr("Follow"), &follow)) {
            m_follow = follow ? static_cast<int>(i) : -1;
            m_liveStatus = follow ? tr("Following (values update twice a second)") : "";
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Take picture"))) {
            const std::string why = takeBackdropFrom(in, m_project, m_file, m_everythingOn ? std::string() : m_valueSet);
            m_liveStatus = why.empty() ? tr("The preview shows the game's picture behind the screen") : why;
            m_backdrop.on = true, m_backdrop.look = -1.0;
        }
        ImGui::SetItemTooltip("%s", tr("The game as it is now, without its UI, goes behind this screen in the preview"));
        ImGui::TextDisabled(tr("  open: %s"), m_liveScreens[i].empty() ? tr("no screens") : m_liveScreens[i].c_str());
        ImGui::PopID();
    }
    if (!m_liveStatus.empty()) ImGui::TextWrapped("%s", m_liveStatus.c_str());
}

// ---------------------------------------------------------------- Preview

} // namespace mkui::tool
