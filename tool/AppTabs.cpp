// MkUI window: several screens open at once. The one worked on is in the App's own members; the others keep their text, undo steps and
// selection here until they are picked again, saved or closed.
#include "AppShared.h"

#include <mkcontract/Files.h>

namespace mkui::tool {

namespace {
constexpr size_t kMostTabs = 10; // beyond it the oldest one without unsaved edits goes
}

bool App::tabUnsaved(const std::string& file) const {
    if (file == m_file) return m_text != m_savedText;
    const auto it = m_kept.find(file);
    return it != m_kept.end() && it->second.text != it->second.savedText;
}

std::vector<std::string> App::unsavedScreens() const {
    std::vector<std::string> out;
    for (const std::string& f : m_tabs)
        if (tabUnsaved(f)) out.push_back(f);
    return out;
}

// Before another screen takes the open one's place
void App::keepScreen() {
    if (m_file.empty()) return;
    Kept& k = m_kept[m_file];
    k.text = m_text, k.savedText = m_savedText, k.theme = m_themeText;
    k.history = m_history;
    k.selection = m_hasSelection ? selectedNodes() : std::vector<Path>{};
    k.panX = m_panX, k.panY = m_panY;
}

// The screen was read from disk again: what had not been saved, the steps back and the selection come back
void App::restoreScreen(Kept& kept) {
    const bool dirty = kept.text != kept.savedText;
    const bool changedOutside = kept.savedText != m_savedText;
    if (!dirty && changedOutside) return; // nothing of its own to lose: the file as it is now
    if (dirty) {
        m_text = m_lastSnapshot = kept.text;
        m_savedText = kept.savedText;
        m_externalChange = changedOutside;
    }
    // The steps hold the theme's text too: after it was edited elsewhere they would put the old one back
    if (kept.theme == m_themeText) m_history = std::move(kept.history);
    if (dirty) textChanged();
    if (!kept.selection.empty()) {
        std::erase_if(kept.selection, [this](const Path& p) { return !findNode(m_source, p); });
        if (!kept.selection.empty()) selectAll(std::move(kept.selection));
    }
    m_panX = kept.panX, m_panY = kept.panY;
}

void App::addTab(const std::string& file) {
    if (std::find(m_tabs.begin(), m_tabs.end(), file) != m_tabs.end()) return;
    m_tabs.push_back(file);
    for (size_t i = 0; m_tabs.size() > kMostTabs && i + 1 < m_tabs.size();) {
        if (tabUnsaved(m_tabs[i]) || m_tabs[i] == m_file) ++i;
        else m_kept.erase(m_tabs[i]), m_tabs.erase(m_tabs.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void App::forgetTabs() {
    m_tabs.clear();
    m_kept.clear();
}

// Saves every screen with edits, and the theme. Ends on the screen it started on. false: one couldn't be written, and it is the open one
bool App::saveAll() {
    const std::string was = m_file;
    for (const std::string& f : unsavedScreens()) {
        // The open one is not opened again: that reads the file over the edits
        if ((f != m_file && !openFile(f)) || !saveScreen()) return false;
    }
    if (m_file != was && !was.empty()) openFile(was);
    return !themeDirty() || saveTheme();
}

// Without asking: closeTab asks first
void App::dropTab(const std::string& file) {
    const auto at = std::find(m_tabs.begin(), m_tabs.end(), file);
    if (at == m_tabs.end()) return;
    const size_t index = static_cast<size_t>(at - m_tabs.begin());
    m_tabs.erase(at);
    if (file != m_file) {
        m_kept.erase(file);
        return;
    }
    if (m_tabs.empty()) { // the last one stays open
        m_tabs.push_back(file);
        return;
    }
    m_text = m_savedText; // dropped edits are not to be kept on the way out
    const std::string next = m_tabs[std::min(index, m_tabs.size() - 1)];
    openFile(next);
    m_kept.erase(file);
}

void App::closeTab(const std::string& file) {
    if (m_tabs.size() < 2) return;
    if (!tabUnsaved(file)) return dropTab(file);
    m_closing = file;
    m_pendingAction = 4; // drawUnsavedDialog
}

void App::nextTab(int step) {
    if (m_tabs.size() < 2) return;
    const auto at = std::find(m_tabs.begin(), m_tabs.end(), m_file);
    const int count = static_cast<int>(m_tabs.size()), index = at == m_tabs.end() ? 0 : static_cast<int>(at - m_tabs.begin());
    requestFile(m_tabs[static_cast<size_t>((index + step + count) % count)]);
}

// Above the preview, once a second screen is open
void App::drawTabs() {
    if (m_tabs.size() < 2) return;
    if (!ImGui::BeginTabBar("##screens", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) return;
    const bool follow = m_tabShown != m_file; // another screen was opened: its tab comes up
    std::string picked, closed;
    for (const std::string& f : m_tabs) {
        bool open = true;
        ImGuiTabItemFlags flags = tabUnsaved(f) ? ImGuiTabItemFlags_UnsavedDocument : ImGuiTabItemFlags_None;
        if (follow && f == m_file) flags |= ImGuiTabItemFlags_SetSelected;
        const std::string label = ownPath(f).substr(3) + "##" + f; // without "ui/"
        if (ImGui::BeginTabItem(label.c_str(), &open, flags)) {
            if (f != m_file && !follow) picked = f;
            ImGui::EndTabItem();
        }
        if (!open) closed = f;
    }
    ImGui::EndTabBar();
    m_tabShown = m_file;
    if (!closed.empty()) closeTab(closed);
    else if (!picked.empty()) requestFile(picked);
}

} // namespace mkui::tool
