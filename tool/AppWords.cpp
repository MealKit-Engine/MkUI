// MkUI window: the words of a screen. A double click on a text in the preview types it in place; a text with a strings key is
// edited in every language of the project, and a fixed text can be made into one.
#include "AppShared.h"
#include "FileWork.h"

#include <mkcontract/Files.h>

namespace mkui::tool {

namespace {

// As a strings file and a "content" line write it: a line break is "\n"
std::string written(const std::string& text) {
    std::string out;
    for (const char c : text)
        if (c == '\n') out += "\\n";
        else if (c != '\r') out += c;
    return out;
}

std::string read(std::string text) {
    for (size_t i = 0; (i = text.find("\\n", i)) != std::string::npos; ++i) text.replace(i, 2, "\n");
    return text;
}

// The line of a key in a strings file: where it starts and ends (without the line break). false when there is none
bool findKey(const std::string& file, const std::string& key, size_t& from, size_t& to, std::string& value) {
    for (size_t at = 0; at < file.size();) {
        size_t end = file.find('\n', at);
        if (end == std::string::npos) end = file.size();
        const std::string line = trim(file.substr(at, end - at));
        const size_t eq = line.find('=');
        if (eq != std::string::npos && line[0] != '#' && line[0] != '@' && trim(line.substr(0, eq)) == key) {
            from = at, to = end > at && file[end - 1] == '\r' ? end - 1 : end;
            value = read(trim(line.substr(eq + 1)));
            return true;
        }
        at = end + 1;
    }
    return false;
}

// The file with the key saying this: its line replaced, or a new one at the end. Comments and order stay
std::string withString(std::string file, const std::string& key, const std::string& value) {
    const std::string line = key + " = " + written(value);
    size_t from = 0, to = 0;
    std::string old;
    if (findKey(file, key, from, to, old)) return old == value ? file : file.replace(from, to - from, line);
    const std::string eol = file.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    if (file.empty()) file = "@format strings 1" + eol;
    else if (file.back() != '\n') file += eol;
    return file + line + eol;
}

std::string stringsFile(const std::string& language) { return "strings/" + language + ".txt"; }

// The box of startTyping: it grows with the text, and what it held is selected when it opens (ImGui only does that by itself for one line)
struct Box {
    std::string* text;
    bool* select;
};

int boxCallback(ImGuiInputTextCallbackData* data) {
    Box& box = *static_cast<Box*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        box.text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = box.text->data();
    } else if (std::exchange(*box.select, false)) data->SelectAll();
    return 0;
}

} // namespace

// The languages the project has a strings file of; without any, the one the game starts in
std::vector<std::string> App::wordLanguages() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (const std::string& l : m_languages)
        if (std::filesystem::exists(m_host.assets / pathOf(stringsFile(l)), ec)) out.push_back(l);
    if (out.empty()) out.push_back(typedLanguage());
    return out;
}

std::string App::typedLanguage() const {
    if (!m_language.empty() && m_language != kPseudoLanguage) return m_language;
    const std::string start = gameLanguage(m_project, m_languages);
    return start.empty() ? std::string("ko") : start;
}

// What a key says in a language: the project's own file, else what the preview reads (a module's)
std::string App::wordsOf(const std::string& language, const std::string& key) const {
    std::string file, value;
    size_t from = 0, to = 0;
    if (readText(m_host.assets / pathOf(stringsFile(language)), file) && findKey(file, key, from, to, value)) return value;
    if (language != m_language) return {};
    const auto it = m_host.strings.find(key);
    return it == m_host.strings.end() ? std::string() : it->second;
}

// Writes the key into the strings files of these languages, as one step with the screen's text as it was before
bool App::writeWords(const std::vector<std::string>& languages, const std::string& key, const std::string& value, const std::string& screenBefore) {
    auto edits = std::make_shared<FileEdits>();
    edits->title = key;
    for (const std::string& l : languages) {
        const std::string name = stringsFile(l);
        const std::filesystem::path path = m_host.assets / pathOf(name);
        std::string before;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            std::filesystem::create_directories(path.parent_path(), ec);
            before = "@format strings 1\n";
            if (!mkcontract::writeFile(mkcontract::utf8Of(path), before)) return notify(trf("Cannot write %s", name.c_str()), true), false;
        } else if (!readText(path, before)) return notify(trf("Cannot read %s", name.c_str()), true), false;
        std::string after = withString(before, key, value);
        if (after != before) edits->files.push_back({name, std::move(before), std::move(after)});
    }
    if (edits->files.empty() && screenBefore == m_text) return true;
    std::string why;
    if (!writeEdits(m_project, *edits, false, why)) return notify(why, true), false;
    m_history.push({screenBefore, m_themeText, {}, edits});
    editedOnDisk(*edits, true);
    return true;
}

// A fixed text gets a strings key named after the screen and the node, saying what it said, in every language of the project
void App::makeTranslatable(const Path& path) {
    SourceNode* node = findNode(m_source, path);
    std::string content;
    if (!node || !getProperty(*node, "content", content) || content.find('{') == 0) return;
    const std::vector<std::string> languages = wordLanguages();
    const std::string base = utf8Of(pathOf(m_file).stem()) + "." + node->name;
    const auto taken = [&](const std::string& key) {
        if (m_host.strings.count(key)) return true;
        for (const std::string& l : languages) {
            std::string file, value;
            size_t from = 0, to = 0;
            if (readText(m_host.assets / pathOf(stringsFile(l)), file) && findKey(file, key, from, to, value)) return true;
        }
        return false;
    };
    std::string key = base;
    for (int i = 2; taken(key); ++i) key = base + std::to_string(i);
    const std::string before = m_text;
    removeProperty(*node, "content");
    setProperty(*node, "key", key);
    m_text = writeSource(m_source);
    if (!writeWords(languages, key, read(content), before)) m_text = before;
    textChanged();
    m_wordsKey.clear();
}

// ---------------------------------------------------------------- Typing on the preview

bool App::startTyping(const Path& path) {
    const SourceNode* node = findNode(m_source, path);
    if (!node || node->kind != "text" || m_source.exported) return false;
    std::string value;
    m_type = Typing{.session = m_type.session + 1};
    m_type.path = path;
    if (getProperty(*node, "key", value)) {
        m_type.key = value;
        m_type.language = typedLanguage();
        m_type.text = wordsOf(m_type.language, value);
    } else {
        getStyledProperty(*node, "content", m_doc, m_theme, value);
        m_type.text = read(value);
    }
    m_type.was = m_type.text;
    m_type.on = m_type.focus = m_type.select = true;
    return true;
}

void App::endTyping(bool keep) {
    if (!std::exchange(m_type.on, false) || !keep || m_type.text == m_type.was) return;
    SourceNode* node = findNode(m_source, m_type.path);
    if (!node) return;
    if (!m_type.key.empty()) {
        if (writeWords({m_type.language}, m_type.key, m_type.text, m_text)) textChanged();
        m_wordsKey.clear();
        return;
    }
    snapshot();
    setProperty(*node, "content", written(m_type.text));
    sourceEdited();
}

// The box over the node: Enter keeps, Ctrl+Enter starts a line, Esc leaves it as it was
void App::drawTyping(ImVec2 at, float width) {
    if (!m_type.on) return;
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(at);
    if (m_type.focus) ImGui::SetNextWindowFocus();
    const int lines = 1 + static_cast<int>(std::count(m_type.text.begin(), m_type.text.end(), '\n'));
    if (ImGui::Begin("##typing", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) {
        if (!m_type.key.empty()) ImGui::TextDisabled("%s  \xC2\xB7  %s", m_type.key.c_str(), m_type.language.c_str());
        if (m_type.focus) ImGui::SetKeyboardFocusHere();
        Box box{&m_type.text, &m_type.select};
        const ImVec2 size(std::max(width, 240.0f * scale), ImGui::GetTextLineHeight() * static_cast<float>(std::min(lines + 1, 8)) + ImGui::GetStyle().FramePadding.y * 2);
        ImGui::PushID(m_type.session);
        const bool entered = ImGui::InputTextMultiline("##words", m_type.text.data(), m_type.text.capacity() + 1, size,
                                                       ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_EnterReturnsTrue |
                                                           ImGuiInputTextFlags_CtrlEnterForNewLine,
                                                       boxCallback, &box);
        ImGui::PopID();
        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const bool left = !m_type.focus && ImGui::IsItemDeactivated();
        // A window shows its items from its second frame on
        if (ImGui::IsItemActive() || ++m_type.tries > 5) m_type.focus = false;
        if (escape) endTyping(false);
        else if (entered || left) endTyping(true);
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Properties: a key's words in every language

void App::drawWords(const std::string& key) {
    const std::vector<std::string> languages = wordLanguages();
    ImGui::TextDisabled(tr("Translated text: key %s"), key.c_str());
    const bool stale = m_wordsKey != key || m_words.size() != languages.size() || m_time - m_wordsTime > 1.0;
    if (stale && !ImGui::IsAnyItemActive()) {
        m_words.clear();
        for (const std::string& l : languages) m_words.push_back({l, written(wordsOf(l, key))});
        m_wordsKey = key, m_wordsTime = m_time;
    }
    for (auto& [language, value] : m_words) {
        form::label(language.c_str());
        ImGui::SetNextItemWidth(-1);
        inputLine(("##words." + language).c_str(), value);
        if (value.empty()) ImGui::SetItemTooltip(tr("Nothing yet in this language"));
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            if (writeWords({language}, key, read(value), m_text)) textChanged();
            m_wordsTime = m_time;
        }
    }
}

} // namespace mkui::tool
