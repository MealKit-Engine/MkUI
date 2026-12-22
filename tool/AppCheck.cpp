// MkUI window: the Checks panel. The open screen in every resolution, language and value set, with the texts that are cut, small
// or hard to read, and what differs from its approved pictures. The work is done on another thread (tool/Checks.cpp).
#include "AppShared.h"
#include "Checks.h"

#include <atomic>
#include <thread>

namespace mkui::tool {
namespace {

constexpr u32 kThumbnail = 360; // pixels of a card's longer side
constexpr double kPause = 0.4;  // seconds without a change before the screen is checked again

enum class Approval : u8 { None, Missing, Same, Changed }; // Missing: a view that should have an approved picture
struct Card {
    CheckView view;
    bool done = false;
    std::vector<CheckIssue> issues, notes;
    int nodes = 0; // issues, a list's rows counted once
    Approval approval = Approval::None;
    std::string places; // where the picture changed
    Canvas thumbnail;
    SDL_Texture* texture = nullptr;
    int width = 0, height = 0;
};

SDL_Texture* textureOf(SDL_Renderer* renderer, const Canvas& picture) {
    SDL_Texture* t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, static_cast<int>(picture.width), static_cast<int>(picture.height));
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, picture.pixels.data(), static_cast<int>(picture.width * 4));
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}
ImTextureID imageOf(SDL_Texture* t) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(t)); }
ImVec4 colorOf(u32 c) { return ImGui::ColorConvertU32ToFloat4(c); } // the same byte order

bool isError(const CheckIssue& i) { return i.issue == Issue::Error; }

// Everything on disk a check reads besides the screen and the theme: changes when one of them does
u64 diskStamp(const std::string& project, const std::string& file) {
    u64 stamp = 1469598103934665603ull;
    std::error_code ec;
    const auto add = [&](const std::filesystem::path& p) {
        const auto t = std::filesystem::last_write_time(p, ec);
        stamp = (stamp ^ (ec ? 0ull : static_cast<u64>(t.time_since_epoch().count()))) * 1099511628211ull;
    };
    for (const std::string& set : valueSetsOf(project, file)) add(valuesPath(project, file, set));
    for (const CheckView& v : approvedViews(project, file)) add(approvedPath(project, v));
    std::vector<std::string> strings;
    listAssets(pathOf(project) / "assets" / "strings", "assets/strings/", {".txt"}, true, strings);
    for (const std::string& s : strings) add(pathOf(project) / pathOf(s));
    add(pathOf(project) / "art" / "ui" / "checks.txt");
    return stamp;
}

} // namespace

struct App::ChecksPanel {
    // The worker's side
    std::thread worker;
    std::atomic<bool> stop{false}, running{false};
    std::mutex mutex;
    std::vector<Card> ready; // with mutex
    bool listed = false;     // with mutex: views holds what this run checks
    std::vector<CheckView> views;

    // What was checked last, and when it changed
    std::string file, text, theme;
    u64 stamp = 0;
    double stampTime = -10.0, startTime = 0.0;
    bool dirty = false; // something changed: checked again at startTime

    std::vector<Card> cards;
    CheckRules rules;
    int filter = 0; // 0 all, 1 problems, 2 pictures
    int picked = -1;

    int compare = -1, compareShown = 1; // card; 0 approved, 1 now, 2 the difference
    bool compareAsked = false;
    SDL_Texture* compareTextures[3] = {};
    std::string compareWhat;

    void finish() {
        stop = true;
        if (worker.joinable()) worker.join();
        stop = running = false;
        ready.clear(), views.clear(), listed = false;
    }
    void dropCompare() {
        for (SDL_Texture*& t : compareTextures) {
            if (t) SDL_DestroyTexture(t);
            t = nullptr;
        }
        compare = -1;
    }
    ~ChecksPanel() {
        finish();
        dropCompare();
        for (Card& c : cards)
            if (c.texture) SDL_DestroyTexture(c.texture);
    }
    void start(const std::string& project, bool hasTheme) {
        finish();
        running = true;
        worker = std::thread([this, project, hasTheme, file = file, text = text, theme = theme] {
            ScreenChecker checker(project);
            checker.setDraft(file, text);
            if (hasTheme) checker.setTheme(theme);
            const std::vector<CheckView> all = checker.views(file, true), approved = approvedViews(project, file);
            {
                std::lock_guard<std::mutex> lock(mutex);
                views = all, listed = true;
            }
            for (const CheckView& v : all) {
                if (stop) break;
                const bool reference = v.width == kResolutions[0].w && v.height == kResolutions[0].h;
                const bool has = std::find(approved.begin(), approved.end(), v) != approved.end();
                const CheckResult r = checker.run(v, reference || has);
                Card c;
                c.view = v, c.done = true, c.notes = r.notes;
                for (const CheckIssue& i : r.issues) // sizes are asked of the reference resolution only
                    if (reference || (i.issue != Issue::Small && i.issue != Issue::Contrast)) c.issues.push_back(i);
                if (!reference) c.notes.clear();
                for (size_t i = 0; i < c.issues.size(); ++i)
                    c.nodes += std::none_of(c.issues.begin(), c.issues.begin() + static_cast<std::ptrdiff_t>(i), [&](const CheckIssue& o) {
                        return o.issue == c.issues[i].issue && o.docNode == c.issues[i].docNode && o.text == c.issues[i].text;
                    });
                c.thumbnail = checker.thumbnail(kThumbnail);
                if (has) {
                    Canvas before;
                    readPicture(approvedPath(project, v), before);
                    const PictureDiff d = comparePictures(before, checker.picture());
                    c.approval = d.same() ? Approval::Same : Approval::Changed;
                    if (!d.same()) c.places = d.size ? std::string() : changedPlaces(d, r);
                } else if (reference && v.language == checker.language && std::none_of(r.issues.begin(), r.issues.end(), isError)) c.approval = Approval::Missing;
                std::lock_guard<std::mutex> lock(mutex);
                ready.push_back(std::move(c));
            }
            running = false;
        });
    }
};

void App::closeChecks() { m_checks.reset(); }

void App::showCheckView(int card) {
    const CheckView v = m_checks->cards[static_cast<size_t>(card)].view;
    m_checks->picked = card;
    for (size_t i = 0; i < std::size(kResolutions); ++i)
        if (kResolutions[i].w == v.width && kResolutions[i].h == v.height) m_resolution = static_cast<int>(i);
    if (v.language != m_language && !v.language.empty()) setGameLanguage(v.language);
    if (v.set != m_valueSet || m_everythingOn) pickValueSet(v.set);
}

void App::approvePictures(std::vector<int> cards) {
    ScreenChecker checker(m_project);
    checker.setDraft(m_checks->file, m_checks->text);
    if (m_hasTheme) checker.setTheme(m_checks->theme);
    int written = 0;
    for (const int i : cards) {
        Card& c = m_checks->cards[static_cast<size_t>(i)];
        const CheckResult r = checker.run(c.view, true);
        if (std::any_of(r.issues.begin(), r.issues.end(), isError)) continue; // not what it should look like
        const std::filesystem::path path = approvedPath(m_project, c.view);
        if (!writePicture(path, checker.picture())) {
            notify(trf("Cannot write %s", utf8Of(path).c_str()), true);
            return;
        }
        c.approval = Approval::Same, c.places.clear(), ++written;
    }
    if (written) notify(trf("Approved %d pictures in art/ui/approved", written));
}

// ---------------------------------------------------------------- The panel

void App::drawChecks() {
    bool* open = m_shell.dock.panel("Checks"); // nullptr: closed
    if (!open) return;
    dockBeside("Preview");
    const bool visible = ImGui::Begin(panelTitle(kIconChecks, "Checks").c_str(), open);
    if (!visible) { // a tab behind another one: nothing is checked
        ImGui::End();
        return;
    }
    if (m_file.empty()) {
        mkkit::emptyState(tr("Pick a .ui file on the left"));
        ImGui::End();
        return;
    }
    if (!m_checks) m_checks = std::make_shared<ChecksPanel>();
    ChecksPanel& p = *m_checks;

    // Check again a moment after something changed. Text that doesn't parse waits until it does
    if (m_time - p.stampTime > 0.5) {
        p.stampTime = m_time;
        if (const u64 stamp = diskStamp(m_project, m_file); stamp != p.stamp) p.stamp = stamp, p.dirty = true, p.startTime = m_time + kPause;
    }
    if (p.file != m_file) {
        p.finish();
        p.dropCompare();
        for (Card& c : p.cards)
            if (c.texture) SDL_DestroyTexture(c.texture);
        p.cards.clear(), p.picked = -1;
        p.file = m_file, p.text = m_text, p.theme = m_themeText;
        p.dirty = true, p.startTime = m_time;
    } else if (m_sourceError.empty() && (p.text != m_text || p.theme != m_themeText)) {
        p.text = m_text, p.theme = m_themeText;
        p.dirty = true, p.startTime = m_time + kPause;
    }
    if (p.dirty && m_time >= p.startTime && m_drag == 0) {
        p.dirty = false;
        p.rules = readRules(m_project);
        p.start(m_project, m_hasTheme);
    }
    {
        std::vector<Card> ready;
        std::vector<CheckView> views;
        {
            std::lock_guard<std::mutex> lock(p.mutex);
            ready.swap(p.ready);
            if (std::exchange(p.listed, false)) views = p.views;
        }
        if (!views.empty()) { // the views of this run, keeping what the last one found until each is checked again
            std::vector<Card> next;
            const CheckView picked = p.picked >= 0 ? p.cards[static_cast<size_t>(p.picked)].view : CheckView{};
            const bool same = std::equal(views.begin(), views.end(), p.cards.begin(), p.cards.end(), [](const CheckView& v, const Card& c) { return v == c.view; });
            p.picked = -1;
            for (const CheckView& v : views) {
                Card c;
                c.view = v;
                for (Card& old : p.cards)
                    if (old.view == v) c = std::move(old), old.texture = nullptr;
                c.done = false;
                if (v == picked) p.picked = static_cast<int>(next.size());
                next.push_back(std::move(c));
            }
            for (Card& old : p.cards)
                if (old.texture) SDL_DestroyTexture(old.texture);
            if (!same) p.dropCompare();
            p.cards = std::move(next);
        }
        for (Card& r : ready)
            for (Card& c : p.cards) {
                if (!(c.view == r.view)) continue;
                if (c.texture) SDL_DestroyTexture(c.texture);
                r.texture = textureOf(m_renderer, r.thumbnail);
                r.width = static_cast<int>(r.thumbnail.width), r.height = static_cast<int>(r.thumbnail.height);
                r.thumbnail = {};
                c = std::move(r);
                break;
            }
    }

    int problems = 0, changed = 0, done = 0;
    std::vector<int> toApprove;
    for (size_t i = 0; i < p.cards.size(); ++i) {
        const Card& c = p.cards[i];
        problems += !c.issues.empty(), done += c.done;
        changed += c.approval == Approval::Changed;
        if (c.approval == Approval::Changed || c.approval == Approval::Missing) toApprove.push_back(static_cast<int>(i));
    }
    const std::string all = trf("All %d", static_cast<int>(p.cards.size())), bad = trf("Problems %d", problems), pictures = trf("Changed pictures %d", changed);
    form::beginSegments();
    if (form::segment((all + "###all").c_str(), p.filter == 0)) p.filter = 0;
    if (form::segment((bad + "###problems").c_str(), p.filter == 1)) p.filter = 1;
    if (form::segment((pictures + "###pictures").c_str(), p.filter == 2)) p.filter = 2;
    form::endSegments();
    ImGui::SameLine();
    if (iconButton(kIconOptions, tr("What the checks ask for"))) ImGui::OpenPopup("##rules");
    drawCheckRules();
    if (p.running || p.dirty) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", trf("Checking %d of %d", done, static_cast<int>(p.cards.size())).c_str());
    }
    if (p.filter == 2 && !toApprove.empty()) {
        ImGui::SameLine();
        ImGui::BeginDisabled(p.running);
        if (ImGui::Button(tr("Approve all"))) approvePictures(toApprove);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("The screen looks as it should: later changes are compared with these pictures"));
    }
    const float list = std::floor(ImGui::GetContentRegionAvail().y * 0.36f);
    if (ImGui::BeginChild("##cards", ImVec2(0, -list), 0)) drawCheckCards();
    ImGui::EndChild();
    if (ImGui::BeginChild("##list", ImVec2(0, 0), 0)) {
        if (p.filter == 2) drawCheckPictures();
        else drawCheckIssues();
    }
    ImGui::EndChild();
    drawCompare();
    ImGui::End();
}

// checks.txt: what is asked, and what was allowed
void App::drawCheckRules() {
    ChecksPanel& p = *m_checks;
    const float d = form::dpi();
    ImGui::SetNextWindowSizeConstraints(ImVec2(360 * d, 0), ImVec2(520 * d, 480 * d));
    if (!ImGui::BeginPopup("##rules")) return;
    bool save = false;
    const auto row = [&](const char* name, const char* id, float& v, const char* format, float speed, float hi) {
        form::label(name);
        ImGui::DragFloat(id, &v, speed, 0.0f, hi, format, ImGuiSliderFlags_AlwaysClamp);
        save |= ImGui::IsItemDeactivatedAfterEdit();
    };
    row(tr("Smallest text"), "##small", p.rules.text.minSize, "%.0f px", 0.1f, 100.0f);
    row(tr("Contrast"), "##contrast", p.rules.text.contrast, "%.1f", 0.02f, 21.0f);
    row(tr("Large text from"), "##large", p.rules.text.largeSize, "%.0f px", 0.1f, 200.0f);
    row(tr("Its contrast"), "##largeContrast", p.rules.text.largeContrast, "%.1f", 0.02f, 21.0f);
    ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x);
    ImGui::TextDisabled("%s", tr("Pixels on a 1920 x 1080 screen. Start values: 18 px (Xbox guideline for PC, 26 for a TV) and WCAG AA contrast"));
    ImGui::PopTextWrapPos();
    if (!p.rules.allowed.empty()) form::section(tr("Allowed"));
    for (size_t i = 0; i < p.rules.allowed.size(); ++i) {
        const CheckRules::Allowed& a = p.rules.allowed[i];
        ImGui::PushID(static_cast<int>(i));
        const bool remove = iconButton(kIconRemove, tr("Ask for it again"), true);
        ImGui::SameLine();
        ImGui::Text("%s  %s  (%s)", a.node.c_str(), kIssueNames[static_cast<size_t>(a.issue)], a.file.c_str());
        ImGui::PopID();
        if (remove) {
            p.rules.allowed.erase(p.rules.allowed.begin() + static_cast<std::ptrdiff_t>(i));
            save = true;
            break;
        }
    }
    if (save && !writeRules(m_project, p.rules)) notify(trf("Cannot write %s", "art/ui/checks.txt"), true);
    ImGui::EndPopup();
}

// One line per value set and language, one picture per resolution
void App::drawCheckCards() {
    ChecksPanel& p = *m_checks;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float d = form::dpi(), room = ImGui::GetContentRegionAvail().x;
    const int across = std::clamp(static_cast<int>((room + style.ItemSpacing.x) / (150.0f * d)), 1, static_cast<int>(std::size(kResolutions)));
    const float width = std::floor(std::min((room - style.ItemSpacing.x * static_cast<float>(across - 1)) / static_cast<float>(across), 260.0f * d));
    const float height = std::floor(width * 9.0f / 16.0f), line = ImGui::GetTextLineHeight();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    int column = 0, shown = 0, show = -1;
    const CheckView* row = nullptr;
    for (size_t i = 0; i < p.cards.size(); ++i) {
        const Card& c = p.cards[i];
        if (p.filter == 1 && c.issues.empty()) continue;
        if (p.filter == 2 && c.approval != Approval::Changed) continue;
        ++shown;
        if (!row || row->set != c.view.set || row->language != c.view.language) {
            row = &c.view, column = 0;
            const std::string set = c.view.set.empty() ? tr("Default") : c.view.set;
            ImGui::TextUnformatted((c.view.language.empty() ? set : set + "  \xC2\xB7  " + c.view.language).c_str());
        }
        if (column > 0 && column < across) ImGui::SameLine();
        if (column++ == across) column = 1;
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + width, at.y + height);
        if (ImGui::InvisibleButton("##card", ImVec2(width, height + line + 4.0f * d))) show = static_cast<int>(i);
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_shell.dock.show("Preview");
        if (ImGui::BeginPopupContextItem("##menu")) {
            const bool approved = c.approval == Approval::Same || c.approval == Approval::Changed;
            if (ImGui::MenuItem(tr("Compare with the approved picture"), nullptr, false, approved)) p.compare = static_cast<int>(i), p.compareAsked = true;
            if (ImGui::MenuItem(tr("Approve this picture"), nullptr, false, c.done && c.approval != Approval::Same)) {
                approvePictures({static_cast<int>(i)});
            }
            ImGui::EndPopup();
        }
        draw->AddRectFilled(at, end, ImGui::GetColorU32(mkkit::gray(1)), 4.0f * d);
        if (c.texture) {
            const float k = std::min(width / static_cast<float>(c.width), height / static_cast<float>(c.height));
            const ImVec2 size(static_cast<float>(c.width) * k, static_cast<float>(c.height) * k);
            const ImVec2 from(std::floor(at.x + (width - size.x) * 0.5f), std::floor(at.y + (height - size.y) * 0.5f));
            draw->AddImage(imageOf(c.texture), from, ImVec2(from.x + size.x, from.y + size.y), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, c.done ? 255 : 130));
        }
        const bool changed = c.approval == Approval::Changed;
        const bool showChange = changed && (p.filter == 2 || c.issues.empty());
        const ImVec4 mark = showChange ? mkkit::danger() : !c.issues.empty() ? mkkit::warning() : mkkit::gray(hovered ? 9 : 6);
        const bool picked = p.picked == static_cast<int>(i);
        draw->AddRect(at, end, ImGui::GetColorU32(picked ? mkkit::accent() : mark), 4.0f * d, 0, picked ? 2.0f * d : d);
        const std::string name = std::to_string(c.view.width) + " x " + std::to_string(c.view.height);
        draw->AddText(ImVec2(at.x, end.y + 2.0f * d), ImGui::GetColorU32(mkkit::gray(11)), name.c_str());
        std::string state = showChange ? tr("changed") : "";
        if (!showChange && !c.issues.empty()) state = trf("%d problems", c.nodes);
        const float stateWidth = ImGui::CalcTextSize(state.c_str()).x;
        if (stateWidth + ImGui::CalcTextSize(name.c_str()).x + 6.0f * d < width)
            draw->AddText(ImVec2(end.x - stateWidth, end.y + 2.0f * d), ImGui::GetColorU32(mark), state.c_str());
        ImGui::PopID();
    }
    if (show >= 0) showCheckView(show);
    if (shown == 0 && !p.running && !p.dirty)
        ImGui::TextDisabled("%s", p.filter == 2 ? tr("No picture differs from its approved one") : tr("Nothing is cut, too small or hard to read"));
}

namespace {

struct IssueRow { // the same issue of the same node, in one or several views
    const CheckIssue* worst;
    std::vector<int> cards;
    bool note;
};

std::string issueText(const CheckIssue& i, const TextRules& rules, bool note) {
    const TextFinding& f = i.finding;
    const double contrast = static_cast<double>(f.contrast), best = static_cast<double>(f.best), needed = static_cast<double>(f.needed);
    switch (i.issue) {
    case Issue::Cut: return tr("the text is cut");
    case Issue::Edge: return tr("runs over the edge of the screen");
    case Issue::Small: return trf("%.0f px, under %.0f", static_cast<double>(f.size), static_cast<double>(rules.minSize));
    case Issue::Contrast: return note ? trf("contrast %.1f to %.1f depending on the game behind it, %.1f needed", contrast, best, needed) : trf("contrast %.1f, %.1f needed", best, needed);
    default: return i.text;
    }
}

} // namespace

void App::drawCheckIssues() {
    ChecksPanel& p = *m_checks;
    std::vector<IssueRow> rows;
    const auto collect = [&](bool notes) {
        for (size_t c = 0; c < p.cards.size(); ++c)
            for (const CheckIssue& i : notes ? p.cards[c].notes : p.cards[c].issues) {
                const auto same = std::find_if(rows.begin(), rows.end(), [&](const IssueRow& r) {
                    return r.note == notes && r.worst->issue == i.issue && r.worst->node == i.node && r.worst->docNode == i.docNode && r.worst->text == i.text;
                });
                if (same == rows.end()) {
                    rows.push_back({&i, {static_cast<int>(c)}, notes});
                    continue;
                }
                if (same->cards.back() != static_cast<int>(c)) same->cards.push_back(static_cast<int>(c)); // a list has the node once per row
                if (i.issue == Issue::Contrast && i.finding.best < same->worst->finding.best) same->worst = &i;
            }
    };
    collect(false);
    collect(true);
    // Of the views with an issue, the one most like what the preview shows
    const auto nearest = [&](const std::vector<int>& cards) {
        const auto likeness = [&](int card) {
            const CheckView& v = p.cards[static_cast<size_t>(card)].view;
            return (v.language == m_language ? 4 : 0) + (v.set == m_valueSet ? 2 : 0) + (v.width == kResolutions[m_resolution].w && v.height == kResolutions[m_resolution].h ? 1 : 0);
        };
        return *std::max_element(cards.begin(), cards.end(), [&](int a, int b) { return likeness(a) < likeness(b); });
    };
    const float d = form::dpi();
    int show = -1;
    u32 node = 0;
    for (size_t r = 0; r < rows.size(); ++r) {
        const IssueRow& row = rows[r];
        const CheckIssue& i = *row.worst;
        ImGui::PushID(static_cast<int>(r));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x, height = ImGui::GetTextLineHeight();
        const bool selected = m_hasSelection && i.docNode < m_docPaths.size() && i.issue != Issue::Error && m_selected == m_docPaths[i.docNode];
        if (ImGui::Selectable("##issue", selected)) show = nearest(row.cards), node = i.issue == Issue::Error ? ~0u : i.docNode;
        if (i.issue != Issue::Error && ImGui::BeginPopupContextItem("##menu")) {
            if (ImGui::MenuItem(tr("Allow this"))) {
                p.rules.allowed.push_back({p.file, i.node, i.issue});
                if (!writeRules(m_project, p.rules)) notify(trf("Cannot write %s", "art/ui/checks.txt"), true);
            }
            ImGui::SetItemTooltip("%s", tr("It is meant to be like that: written to art/ui/checks.txt, so the command line allows it too"));
            ImGui::EndPopup();
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const std::string views = row.cards.size() > 1 ? trf("in %d views", static_cast<int>(row.cards.size())) : std::string();
        const float right = at.x + width - ImGui::CalcTextSize(views.c_str()).x;
        draw->PushClipRect(at, ImVec2(right - 8.0f * d, at.y + height), true);
        float x = at.x;
        if (!i.node.empty()) {
            draw->AddText(ImVec2(x, at.y), ImGui::GetColorU32(ImGuiCol_Text), i.node.c_str());
            x += std::max(ImGui::CalcTextSize(i.node.c_str()).x + 12.0f * d, 130.0f * d);
        }
        if (i.issue == Issue::Contrast && !row.note) { // how it looks
            const ImVec2 size = ImGui::CalcTextSize("Aa");
            draw->AddRectFilled(ImVec2(x, at.y), ImVec2(x + size.x + 8.0f * d, at.y + height), ImGui::GetColorU32(colorOf(i.finding.behind)), 3.0f * d);
            draw->AddText(ImVec2(x + 4.0f * d, at.y), ImGui::GetColorU32(colorOf(i.finding.color)), "Aa");
            x += size.x + 16.0f * d;
        }
        const ImVec4 color = row.note ? mkkit::gray(11) : i.issue == Issue::Error ? mkkit::danger() : mkkit::warning();
        draw->AddText(ImVec2(x, at.y), ImGui::GetColorU32(color), issueText(i, p.rules.text, row.note).c_str());
        draw->PopClipRect();
        draw->AddText(ImVec2(right, at.y), ImGui::GetColorU32(mkkit::gray(11)), views.c_str());
        ImGui::PopID();
    }
    if (show < 0) return;
    showCheckView(show);
    if (node < m_docPaths.size()) select(m_docPaths[node]);
}

void App::drawCheckPictures() {
    ChecksPanel& p = *m_checks;
    int approve = -1, show = -1;
    for (size_t i = 0; i < p.cards.size(); ++i) {
        const Card& c = p.cards[i];
        if (c.approval != Approval::Changed && c.approval != Approval::Missing) continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::BeginDisabled(p.running);
        if (iconButton(kIconAccept, tr("Approve"), false, p.running ? tr("Wait for the checks to end") : tr("The screen looks as it should: later changes are compared with this picture"))) approve = static_cast<int>(i);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(c.approval != Approval::Changed);
        if (iconButton(kIconCompare, tr("Compare"), false, c.approval == Approval::Changed ? tr("The approved picture, the one now and what differs") : tr("There is no approved picture to compare with"))) p.compare = static_cast<int>(i), p.compareAsked = true;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        std::string name = c.view.set.empty() ? tr("Default") : c.view.set;
        if (!c.view.language.empty()) name += "  \xC2\xB7  " + c.view.language;
        name += "  \xC2\xB7  " + std::to_string(c.view.width) + " x " + std::to_string(c.view.height);
        if (ImGui::Selectable(name.c_str(), p.picked == static_cast<int>(i), 0, ImVec2(ImGui::CalcTextSize(name.c_str()).x, 0))) show = static_cast<int>(i);
        ImGui::SameLine();
        if (c.approval == Approval::Missing) ImGui::TextDisabled("%s", tr("no approved picture yet"));
        else ImGui::TextColored(mkkit::danger(), "%s", c.places.empty() ? tr("another size") : trf("changed: %s", c.places.c_str()).c_str());
        ImGui::PopID();
    }
    if (approve >= 0) approvePictures({approve});
    if (show >= 0) showCheckView(show);
}

// ---------------------------------------------------------------- Approved picture | now | difference

void App::drawCompare() {
    ChecksPanel& p = *m_checks;
    if (std::exchange(p.compareAsked, false) && p.compare >= 0) {
        const int card = p.compare;
        p.dropCompare(); // closed since at least a frame
        p.compare = card, p.compareShown = 1;
        const Card& c = p.cards[static_cast<size_t>(card)];
        ScreenChecker checker(m_project);
        checker.setDraft(p.file, p.text);
        if (m_hasTheme) checker.setTheme(p.theme);
        checker.run(c.view, true);
        Canvas before;
        if (!readPicture(approvedPath(m_project, c.view), before)) {
            notify(trf("Cannot read %s", utf8Of(approvedPath(m_project, c.view)).c_str()), true);
            return;
        }
        p.compareTextures[0] = textureOf(m_renderer, before);
        p.compareTextures[1] = textureOf(m_renderer, checker.picture());
        p.compareTextures[2] = textureOf(m_renderer, differencePicture(before, checker.picture()));
        p.compareWhat = c.places;
        ImGui::OpenPopup("###compare");
    }
    const ImVec2 screen = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize(ImVec2(screen.x * 0.86f, screen.y * 0.9f), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal((std::string(tr("Compare")) + "###compare").c_str(), &open, ImGuiWindowFlags_NoSavedSettings)) return;
    if (p.compare < 0 || !open || mkkit::cancelPressed()) { // < 0: the views changed under it
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const char* names[] = {tr("Approved"), tr("Now"), tr("Difference")};
    form::beginSegments();
    for (int i = 0; i < 3; ++i)
        if (form::segment(names[i], p.compareShown == i)) p.compareShown = i;
    form::endSegments();
    ImGui::SameLine();
    bool approve = ImGui::Button(tr("Approve"));
    if (!p.compareWhat.empty()) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", trf("changed: %s", p.compareWhat.c_str()).c_str());
    }
    if (SDL_Texture* t = p.compareTextures[p.compareShown]) {
        float w = 1, h = 1;
        SDL_GetTextureSize(t, &w, &h);
        const ImVec2 room = ImGui::GetContentRegionAvail(), at = ImGui::GetCursorScreenPos();
        const float k = std::min({room.x / w, room.y / h, 1.0f});
        const ImVec2 from(std::floor(at.x + (room.x - w * k) * 0.5f), std::floor(at.y + (room.y - h * k) * 0.5f));
        ImGui::GetWindowDrawList()->AddImage(imageOf(t), from, ImVec2(from.x + w * k, from.y + h * k));
    }
    if (approve) {
        approvePictures({p.compare});
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace mkui::tool
