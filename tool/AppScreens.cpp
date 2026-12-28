// MkUI window: the Screens panel. Every screen and component as a picture (Gallery), and which action leads to which screen (Flow,
// art/ui/flow.txt). Also the preview's before/after line. The pictures are made on another thread with the checks' renderer.
#include "AppShared.h"
#include "Checks.h"

#include <mkcontract/Files.h>

#include <atomic>
#include <set>
#include <thread>

namespace mkui::tool {
namespace {

constexpr u32 kPictureSize = 360; // of the longer side
constexpr float kCardW = 176.0f, kCardH = 99.0f, kNameH = 22.0f, kStepX = 260.0f, kStepY = 170.0f; // on the flow map, before the zoom

bool isComponent(const std::string& file) { return file.rfind("ui/components/", 0) == 0; }
std::string shortName(const std::string& file) { // "ui/shop/item.ui" -> "shop/item"
    std::string s = file.rfind("ui/components/", 0) == 0 ? file.substr(14) : file.rfind("ui/", 0) == 0 ? file.substr(3) : file;
    if (s.size() > 3 && s.compare(s.size() - 3, 3, ".ui") == 0) s.resize(s.size() - 3);
    return s;
}
u64 timeOf(const std::filesystem::path& p) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(p, ec);
    return ec ? 0ull : static_cast<u64>(t.time_since_epoch().count());
}

} // namespace

struct App::ScreensPanel {
    struct Picture {
        u64 stamp = 0;       // of what it was made from
        u64 wanted = 0;      // of what is on disk now
        SDL_Texture* texture = nullptr;
        float width = 0, height = 0;
        u64 actionStamp = 0;
        bool hasActions = false;
        std::vector<std::string> actions;
    };
    struct Job {
        std::string file;
        u64 stamp = 0;
    };
    std::map<std::string, Picture> pictures;
    std::thread worker;
    std::atomic<bool> stop{false}, running{false};
    std::mutex mutex;
    std::vector<std::pair<Job, Canvas>> ready; // with mutex
    double lookTime = -10.0;
    std::string language;

    int tab = 0; // 0 gallery, 1 flow
    char search[64] = {};
    // Flow
    float zoom = 1.0f, panX = 20.0f, panY = 20.0f;
    std::string picked;                 // screen
    std::string dragging;               // card that moves
    float grabX = 0, grabY = 0;
    std::string linkFrom, linkTo;       // a line being drawn, and the choice of its action
    bool askAction = false;

    void finish() {
        stop = true;
        if (worker.joinable()) worker.join();
        stop = running = false;
        ready.clear();
    }
    ~ScreensPanel() {
        finish();
        for (auto& [file, p] : pictures)
            if (p.texture) SDL_DestroyTexture(p.texture);
    }
    void start(const std::string& project, std::vector<Job> jobs) {
        finish();
        running = true;
        worker = std::thread([this, project, jobs = std::move(jobs), language = language] {
            ScreenChecker checker(project);
            for (const Job& j : jobs) {
                if (stop) break;
                checker.run({j.file, language, checker.sets(j.file).front(), kResolutions[0].w, kResolutions[0].h}, false);
                Canvas c = checker.thumbnail(kPictureSize);
                std::lock_guard<std::mutex> lock(mutex);
                ready.emplace_back(j, std::move(c));
            }
            running = false;
        });
    }
};

void App::closeScreens() { m_screens.reset(); }

// ---------------------------------------------------------------- Flow file

void App::loadFlow() {
    const std::filesystem::path path = pathOf(m_project) / "art" / "ui" / "flow.txt";
    m_flowStamp = timeOf(path);
    std::string text;
    m_flow = readText(path, text) ? parseFlow(text) : Flow{};
}

void App::saveFlow() {
    const std::filesystem::path path = pathOf(m_project) / "art" / "ui" / "flow.txt";
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (!mkcontract::writeFile(mkcontract::utf8Of(path), writeFlow(m_flow))) notify(trf("Cannot write %s", "art/ui/flow.txt"), true);
    m_flowStamp = timeOf(path);
}

// With Interact on, an action that has a line on the map opens its screen in the next frame
void App::followFlow(const std::string& action) {
    if (!m_followFlow || !m_interact || !m_flowNext.empty()) return;
    const FlowLink* link = findLink(m_flow, m_file, action);
    if (!link) return;
    if (link->to == kFlowBack) {
        if (m_flowTrail.empty()) return;
        m_flowNext = m_flowTrail.back();
        m_flowTrail.pop_back();
    } else if (std::find(m_files.begin(), m_files.end(), link->to) != m_files.end()) {
        m_flowTrail.push_back(m_file);
        m_flowNext = link->to;
    }
}

const std::vector<std::string>& App::actionsOfScreen(const std::string& file) {
    ScreensPanel::Picture& p = m_screens->pictures[file];
    if (file == m_file) { // as it is being edited
        p.actions = documentActions(m_doc);
        p.hasActions = false;
        return p.actions;
    }
    if (p.hasActions && p.actionStamp == p.wanted) return p.actions;
    p.hasActions = true, p.actionStamp = p.wanted, p.actions.clear();
    std::string text;
    if (!m_host.readFile(file, text)) return p.actions;
    Document doc;
    const bool quiet = std::exchange(m_host.quiet, true);
    parseDocument(text, file, doc, m_host, &m_theme);
    m_host.quiet = quiet;
    p.actions = documentActions(doc);
    return p.actions;
}

// ---------------------------------------------------------------- The panel

void App::drawScreens() {
    if (!m_flowNext.empty()) { // asked for by the preview in the frame before
        requestFile(m_flowNext);
        m_flowNext.clear();
    }
    bool* open = m_shell.dock.panel("Screens"); // nullptr: closed
    if (!open) return;
    dockBeside("Preview");
    const bool visible = ImGui::Begin(panelTitle(kIconScreens, "Screens").c_str(), open);
    if (!visible) {
        ImGui::End();
        return;
    }
    if (!m_screens) m_screens = std::make_shared<ScreensPanel>();
    ScreensPanel& p = *m_screens;

    // What changed on disk gets a new picture. A component or the theme changes them all
    if (m_time - p.lookTime > 1.0) {
        p.lookTime = m_time;
        if (timeOf(pathOf(m_project) / "art" / "ui" / "flow.txt") != m_flowStamp) loadFlow();
        u64 shared = timeOf(m_host.assets / pathOf(kThemeFile)) + 1;
        for (const std::string& f : m_files)
            if (isComponent(f)) shared = shared * 1099511628211ull ^ timeOf(m_host.assets / pathOf(f));
        for (const std::string& f : m_files) {
            const std::vector<std::string> sets = valueSetsOf(m_project, f); // the first is shown
            const u64 values = sets.empty() ? 0ull : timeOf(valuesPath(m_project, f, sets.front())) * 3ull ^ (m_language.empty() ? 0ull : timeOf(valuesPath(m_project, f, sets.front(), m_language)));
            p.pictures[f].wanted = (shared * 1099511628211ull ^ timeOf(m_host.assets / pathOf(f)) ^ values * 31ull) | 1ull;
        }
        std::erase_if(p.pictures, [&](const auto& entry) {
            const bool gone = std::find(m_files.begin(), m_files.end(), entry.first) == m_files.end();
            if (gone && entry.second.texture) SDL_DestroyTexture(entry.second.texture);
            return gone;
        });
        if (!p.running) {
            const bool all = p.language != m_language;
            std::vector<ScreensPanel::Job> jobs;
            for (const auto& [file, picture] : p.pictures)
                if (all || picture.stamp != picture.wanted) jobs.push_back({file, picture.wanted});
            bool waiting = false;
            {
                std::lock_guard<std::mutex> lock(p.mutex);
                waiting = !p.ready.empty(); // taken below: not made twice
            }
            if (!waiting) {
                p.language = m_language;
                if (!jobs.empty()) p.start(m_project, std::move(jobs));
            }
        }
    }
    std::vector<std::pair<ScreensPanel::Job, Canvas>> ready;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        ready.swap(p.ready);
    }
    for (const auto& [job, canvas] : ready) {
        const auto at = p.pictures.find(job.file);
        if (at == p.pictures.end()) continue;
        if (at->second.texture) SDL_DestroyTexture(at->second.texture);
        at->second.texture = textureOf(m_renderer, canvas);
        at->second.width = static_cast<float>(canvas.width), at->second.height = static_cast<float>(canvas.height);
        at->second.stamp = job.stamp;
    }

    form::beginSegments();
    if (form::segment(tr("Gallery"), p.tab == 0)) p.tab = 0;
    if (form::segment(tr("Flow"), p.tab == 1)) p.tab = 1;
    form::endSegments();
    ImGui::SameLine();
    if (p.tab == 0) drawGallery();
    else drawFlow();
    ImGui::End();
}

// A picture in the middle of a box, as large as fits
void App::screenPicture(ImDrawList& draw, const std::string& file, ImVec2 lo, ImVec2 hi) {
    draw.AddRectFilled(lo, hi, ImGui::GetColorU32(mkkit::gray(3)));
    const auto at = m_screens->pictures.find(file);
    if (at == m_screens->pictures.end() || !at->second.texture) return;
    const ScreensPanel::Picture& p = at->second;
    const float k = std::min((hi.x - lo.x) / std::max(p.width, 1.0f), (hi.y - lo.y) / std::max(p.height, 1.0f));
    const ImVec2 size(p.width * k, p.height * k), from(std::floor((lo.x + hi.x - size.x) * 0.5f), std::floor((lo.y + hi.y - size.y) * 0.5f));
    draw.AddImage(imageOf(p.texture), from, ImVec2(from.x + size.x, from.y + size.y));
}

void App::drawGallery() {
    ScreensPanel& p = *m_screens;
    const float d = form::dpi();
    ImGui::SetNextItemWidth(200.0f * d);
    ImGui::InputTextWithHint("##find", tr("Search"), p.search, sizeof p.search);
    if (p.running) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Drawing..."));
    }
    if (!ImGui::BeginChild("##cards")) {
        ImGui::EndChild();
        return;
    }
    const ImVec2 card(kCardW * d, (kCardH + kNameH) * d);
    const float gap = ImGui::GetStyle().ItemSpacing.x + 4.0f * d;
    std::string wanted;
    for (const bool components : {false, true}) {
        std::vector<const std::string*> shown;
        for (const std::string& f : m_files)
            if (isComponent(f) == components && (!p.search[0] || mkkit::fuzzyScore(shortName(f), p.search) > 0)) shown.push_back(&f);
        if (shown.empty()) continue;
        form::section(components ? tr("Components") : tr("Screens"));
        const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (card.x + gap)));
        for (size_t i = 0; i < shown.size(); ++i) {
            const std::string& f = *shown[i];
            if (i % static_cast<size_t>(columns)) ImGui::SameLine(0.0f, gap);
            ImGui::PushID(f.c_str());
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##card", card)) wanted = f;
            const bool hovered = ImGui::IsItemHovered();
            if (components && ImGui::BeginDragDropSource()) { // onto the preview, as from the Library
                ImGui::SetDragDropPayload("MKUI_COMPONENT", f.data(), f.size());
                ImGui::TextUnformatted(shortName(f).c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginPopupContextItem("##menu")) {
                if (ImGui::MenuItem(tr("Open"))) wanted = f;
                if (components && ImGui::MenuItem(tr("Add to the open screen"), nullptr, false, !m_file.empty() && m_file != f && m_sourceError.empty() && !m_source.exported)) {
                    SourceNode n;
                    n.kind = "use", n.name = utf8Of(pathOf(f).stem()), n.args = f;
                    insertNode(std::move(n));
                }
                ImGui::Separator();
                m_assetRename.menuItems(m_project, f, iconFont);
                ImGui::EndPopup();
            }
            if (ImGui::IsRectVisible(at, ImVec2(at.x + card.x, at.y + card.y))) {
                ImDrawList& draw = *ImGui::GetWindowDrawList();
                const ImVec2 hi(at.x + card.x, at.y + kCardH * d);
                screenPicture(draw, f, at, hi);
                draw.AddRect(at, hi, f == m_file ? ImGui::GetColorU32(form::accent()) : ImGui::GetColorU32(mkkit::gray(hovered ? 9 : 5)), 0.0f, 0, (f == m_file ? 2.0f : 1.0f) * d);
                draw.PushClipRect(ImVec2(at.x, hi.y), ImVec2(hi.x, at.y + card.y), true);
                draw.AddText(ImVec2(at.x + 2.0f * d, hi.y + 3.0f * d), ImGui::GetColorU32(ImGuiCol_Text), shortName(f).c_str());
                draw.PopClipRect();
            }
            ImGui::SetItemTooltip("%s", f.c_str());
            ImGui::PopID();
        }
        ImGui::Spacing();
    }
    ImGui::EndChild();
    if (!wanted.empty()) requestFile(wanted);
}

// ---------------------------------------------------------------- Flow

void App::drawFlow() {
    ScreensPanel& p = *m_screens;
    const float d = form::dpi();
    std::vector<std::string> screens;
    for (const std::string& f : m_files)
        if (!isComponent(f)) screens.push_back(f);
    if (iconButton(kIconPlay, tr("Try it"), false, tr("Opens the first screen with Interact on: its buttons lead to the screens on the map"), false)) {
        const std::string first = !m_flow.start.empty() ? m_flow.start : m_file;
        m_interact = m_followFlow = true, m_flowTrail.clear();
        if (!first.empty()) requestFile(first);
        m_shell.dock.show("Preview");
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Fit"))) p.zoom = 1.0f, p.panX = p.panY = 20.0f;
    ImGui::SameLine();
    if (ImGui::Button(tr("Tidy up"))) m_flow.places.clear(), saveFlow();
    ImGui::SetItemTooltip("%s", tr("Puts the cards in columns by their steps from the first screen"));
    const std::vector<std::string> lost = unreachedScreens(m_flow, screens);
    if (!lost.empty()) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(mkkit::warning(), "%s", trf("%d screens can't be reached", static_cast<int>(lost.size())).c_str());
        std::string names;
        for (const std::string& s : lost) names += (names.empty() ? "" : "\n") + shortName(s);
        ImGui::SetItemTooltip("%s", names.c_str());
    }

    const bool side = std::find(screens.begin(), screens.end(), p.picked) != screens.end();
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float sideWidth = side ? std::min(280.0f * d, room.x * 0.45f) : 0.0f;
    const bool drawn = ImGui::BeginChild("##map", ImVec2(room.x - sideWidth - (side ? ImGui::GetStyle().ItemSpacing.x : 0.0f), 0.0f), 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (drawn) drawFlowMap(screens, lost);
    ImGui::EndChild();
    if (side) {
        ImGui::SameLine();
        if (ImGui::BeginChild("##screen")) drawFlowScreen(p.picked, screens);
        ImGui::EndChild();
    }
}

void App::drawFlowMap(const std::vector<std::string>& screens, const std::vector<std::string>& lost) {
    ScreensPanel& p = *m_screens;
    const ImGuiIO& io = ImGui::GetIO();
    const float d = form::dpi();
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    ImGui::SetNextItemAllowOverlap(); // the cards are on it
    ImGui::InvisibleButton("##ground", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    if (ImGui::IsItemActive()) p.panX += io.MouseDelta.x, p.panY += io.MouseDelta.y;
    if (ImGui::IsItemClicked()) p.picked.clear();
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f) { // around the mouse
        const float old = p.zoom;
        p.zoom = std::clamp(p.zoom * std::pow(1.15f, io.MouseWheel), 0.25f, 3.0f);
        const float k = p.zoom / old, mx = io.MousePos.x - at.x, my = io.MousePos.y - at.y;
        p.panX = mx - (mx - p.panX) * k, p.panY = my - (my - p.panY) * k;
    }
    const float unit = p.zoom * d;
    const std::vector<Flow::Place> places = flowPlaces(m_flow, screens, kStepX, kStepY);
    const auto placeOf = [&](const std::string& s) -> const Flow::Place* {
        for (const Flow::Place& q : places)
            if (q.screen == s) return &q;
        return nullptr;
    };
    const ImVec2 half(kCardW * unit * 0.5f, (kCardH + kNameH) * unit * 0.5f);
    const auto middle = [&](const Flow::Place& q) { return ImVec2(at.x + p.panX + q.x * unit + half.x, at.y + p.panY + q.y * unit + half.y); };
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(8)), dim = ImGui::GetColorU32(mkkit::gray(11)), accent = ImGui::GetColorU32(form::accent()), text = ImGui::GetColorU32(ImGuiCol_Text);

    // Lines between the cards' edges, bowed a little so that there and back are apart; several between the same two share one line
    const auto arrow = [&](ImVec2 from, ImVec2 to, ImU32 color, const std::string& label) {
        const float dx = to.x - from.x, dy = to.y - from.y, length = std::max(std::hypot(dx, dy), 1.0f);
        const ImVec2 u(dx / length, dy / length), across(-u.y, u.x);
        const float reach = std::min(half.x / std::max(std::fabs(u.x), 1e-3f), half.y / std::max(std::fabs(u.y), 1e-3f)) + 3.0f * d, bow = 7.0f * d, head = 8.0f * d;
        const ImVec2 a(from.x + u.x * reach + across.x * bow, from.y + u.y * reach + across.y * bow), z(to.x - u.x * reach + across.x * bow, to.y - u.y * reach + across.y * bow);
        draw.AddLine(a, ImVec2(z.x - u.x * head, z.y - u.y * head), color, 1.5f * d);
        draw.AddTriangleFilled(z, ImVec2(z.x - u.x * head + across.x * head * 0.5f, z.y - u.y * head + across.y * head * 0.5f), ImVec2(z.x - u.x * head - across.x * head * 0.5f, z.y - u.y * head - across.y * head * 0.5f), color);
        if (label.empty() || p.zoom < 0.5f) return;
        const ImVec2 box = ImGui::CalcTextSize(label.c_str()), mid((a.x + z.x - box.x) * 0.5f, (a.y + z.y - box.y) * 0.5f);
        draw.AddRectFilled(ImVec2(mid.x - 3.0f * d, mid.y), ImVec2(mid.x + box.x + 3.0f * d, mid.y + box.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3.0f * d);
        draw.AddText(mid, dim, label.c_str());
    };
    draw.PushClipRect(at, ImVec2(at.x + size.x, at.y + size.y), true);
    std::map<std::pair<std::string, std::string>, std::string> joined;
    for (const FlowLink& l : m_flow.links)
        if (l.to != kFlowBack) {
            std::string& label = joined[{l.from, l.to}];
            label += (label.empty() ? "" : ", ") + l.action;
        }
    for (const auto& [ends, label] : joined) {
        const Flow::Place *a = placeOf(ends.first), *b = placeOf(ends.second);
        if (a && b && a != b) arrow(middle(*a), middle(*b), ends.first == p.picked || ends.second == p.picked ? accent : line, label);
    }

    std::string over;
    for (const Flow::Place& q : places) {
        const ImVec2 c = middle(q), lo(c.x - half.x, c.y - half.y), hi(c.x + half.x, c.y + half.y), under(hi.x, lo.y + kCardH * unit);
        ImGui::PushID(q.screen.c_str());
        // The knob on the right starts a line, the rest of the card moves it
        const float knob = 7.0f * d;
        const ImVec2 k(hi.x, (lo.y + under.y) * 0.5f);
        ImGui::SetCursorScreenPos(lo);
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##card", ImVec2(half.x * 2.0f, half.y * 2.0f));
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenOverlappedByItem);
        if (hovered) over = q.screen;
        if (ImGui::IsItemActivated()) p.picked = q.screen, p.dragging = q.screen, p.grabX = q.x - io.MousePos.x / unit, p.grabY = q.y - io.MousePos.y / unit;
        if (ImGui::IsItemActive() && p.dragging == q.screen && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            const float x = std::round((io.MousePos.x / unit + p.grabX) / 10.0f) * 10.0f, y = std::round((io.MousePos.y / unit + p.grabY) / 10.0f) * 10.0f;
            const auto own = std::find_if(m_flow.places.begin(), m_flow.places.end(), [&](const Flow::Place& w) { return w.screen == q.screen; });
            if (own == m_flow.places.end()) m_flow.places.push_back({q.screen, x, y});
            else own->x = x, own->y = y;
            m_flowMoved = true;
        }
        if (ImGui::IsItemDeactivated()) {
            p.dragging.clear();
            if (std::exchange(m_flowMoved, false)) saveFlow();
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) requestFile(q.screen);
        ImGui::SetCursorScreenPos(ImVec2(k.x - knob, k.y - knob));
        ImGui::InvisibleButton("##link", ImVec2(knob * 2.0f, knob * 2.0f));
        const bool knobHot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (ImGui::IsItemActivated()) p.linkFrom = q.screen, p.linkTo.clear();
        ImGui::SetItemTooltip("%s", tr("Drag to the screen it leads to"));

        screenPicture(draw, q.screen, lo, under);
        draw.AddRectFilled(ImVec2(lo.x, under.y), hi, ImGui::GetColorU32(mkkit::gray(4)));
        draw.PushClipRect(ImVec2(lo.x, under.y), hi, true);
        const bool start = q.screen == m_flow.start, alone = std::find(lost.begin(), lost.end(), q.screen) != lost.end();
        const float fontSize = ImGui::GetFontSize() * std::min(p.zoom, 1.0f), textY = under.y + (hi.y - under.y - fontSize) * 0.5f;
        if (start) draw.AddCircleFilled(ImVec2(lo.x + 9.0f * unit, (under.y + hi.y) * 0.5f), 3.5f * unit, accent);
        draw.AddText(ImGui::GetFont(), fontSize, ImVec2(lo.x + (start ? 18.0f : 5.0f) * unit, textY), alone ? ImGui::GetColorU32(mkkit::warning()) : text, shortName(q.screen).c_str());
        draw.PopClipRect();
        const bool picked = q.screen == p.picked;
        draw.AddRect(lo, hi, picked ? accent : ImGui::GetColorU32(mkkit::gray(hovered ? 9 : 6)), 0.0f, 0, (picked ? 2.0f : 1.0f) * d);
        if (hovered || knobHot || picked) draw.AddCircleFilled(k, knob * 0.7f, knobHot ? accent : line);
        ImGui::PopID();
    }
    if (!p.linkFrom.empty() && !p.askAction && !ImGui::IsPopupOpen("##action")) {
        if (const Flow::Place* from = placeOf(p.linkFrom); from && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const ImVec2 c = middle(*from);
            draw.AddLine(ImVec2(c.x + half.x, c.y - kNameH * unit * 0.5f), io.MousePos, accent, 2.0f * d);
        } else if (!over.empty() && over != p.linkFrom) p.linkTo = over, p.askAction = true;
        else p.linkFrom.clear();
    }
    draw.PopClipRect();
    if (std::exchange(p.askAction, false)) ImGui::OpenPopup("##action");
    if (ImGui::BeginPopup("##action")) { // which of its actions leads there
        ImGui::TextDisabled("%s", (shortName(p.linkFrom) + "  \xE2\x86\x92  " + shortName(p.linkTo)).c_str());
        const std::vector<std::string>& actions = actionsOfScreen(p.linkFrom);
        if (actions.empty()) ImGui::TextUnformatted(tr("This screen fires no actions yet"));
        for (const std::string& a : actions) {
            const FlowLink* now = findLink(m_flow, p.linkFrom, a);
            if (ImGui::MenuItem(a.c_str(), now ? shortName(now->to).c_str() : nullptr, now && now->to == p.linkTo)) {
                setLink(m_flow, p.linkFrom, a, p.linkTo);
                if (m_flow.start.empty()) m_flow.start = p.linkFrom;
                p.picked = p.linkFrom;
                saveFlow();
            }
        }
        ImGui::EndPopup();
    } else if (!p.linkTo.empty()) p.linkFrom.clear(), p.linkTo.clear();
}

// The picked screen: what each of its actions leads to
void App::drawFlowScreen(const std::string& screen, const std::vector<std::string>& screens) {
    form::section(shortName(screen).c_str());
    if (ImGui::Button(tr("Open"))) requestFile(screen);
    ImGui::SameLine();
    bool start = m_flow.start == screen;
    if (ImGui::Checkbox(tr("Starts here"), &start)) m_flow.start = start ? screen : std::string(), saveFlow();
    form::section(tr("Actions"));
    std::vector<std::string> actions = actionsOfScreen(screen);
    std::set<std::string> gone; // on the map, but the screen doesn't fire them
    for (const FlowLink& l : m_flow.links)
        if (l.from == screen && std::find(actions.begin(), actions.end(), l.action) == actions.end()) gone.insert(l.action);
    actions.insert(actions.end(), gone.begin(), gone.end());
    if (actions.empty()) ImGui::TextDisabled("%s", tr("This screen fires no actions yet"));
    std::string action, to;
    bool changed = false;
    for (const std::string& a : actions) {
        const FlowLink* link = findLink(m_flow, screen, a);
        ImGui::PushID(a.c_str());
        if (gone.contains(a)) {
            ImGui::TextColored(mkkit::warning(), "%s", a.c_str());
            ImGui::SetItemTooltip("%s", tr("Nothing in the screen fires this action any more"));
        } else ImGui::TextUnformatted(a.c_str());
        const bool missing = link && link->to != kFlowBack && std::find(screens.begin(), screens.end(), link->to) == screens.end();
        const std::string shown = !link ? tr("stays here") : link->to == kFlowBack ? tr("the screen before") : shortName(link->to) + (missing ? "  !" : "");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##to", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::Selectable(tr("stays here"), !link)) action = a, to.clear(), changed = true;
            if (ImGui::Selectable(tr("the screen before"), link && link->to == kFlowBack)) action = a, to = kFlowBack, changed = true;
            for (const std::string& s : screens)
                if (s != screen && ImGui::Selectable(shortName(s).c_str(), link && link->to == s)) action = a, to = s, changed = true;
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (changed) setLink(m_flow, screen, action, to), saveFlow();
}

// ---------------------------------------------------------------- Before | after in the preview

void App::dropBefore() {
    if (m_before.texture) SDL_DestroyTexture(m_before.texture);
    m_before = {};
}

// The kept look on the left of a line that can be dragged, the screen as it is now on the right. True: the line has the mouse
bool App::drawBefore(ImDrawList& draw, ImVec2 pos, ImVec2 size, bool hovered) {
    if (!m_before.on) return false;
    const Resolution& res = kResolutions[m_resolution];
    if (m_before.file != m_file) { // another screen: its saved file
        const float split = m_before.split;
        dropBefore();
        m_before.on = true, m_before.split = split, m_before.file = m_file;
    }
    const std::string& text = m_before.pinned.empty() ? m_savedText : m_before.pinned;
    const std::string set = m_everythingOn ? std::string(1, kPageMark) : m_valueSet;
    const std::string key = std::to_string(res.w) + "x" + std::to_string(res.h) + " " + m_language + " " + set + "\n" + m_themeSaved + "\n" + text;
    if (key != m_before.key) {
        m_before.key = key;
        ScreenChecker checker(m_project);
        checker.setDraft(m_file, text);
        if (m_hasTheme) checker.setTheme(m_themeSaved);
        checker.seeThrough = true;
        checker.run({m_file, m_language, set, res.w, res.h}, true);
        if (m_before.texture) SDL_DestroyTexture(m_before.texture);
        m_before.texture = textureOf(m_renderer, checker.picture());
        SDL_SetTextureBlendMode(m_before.texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        SDL_GetTextureSize(m_before.texture, &m_before.width, &m_before.height);
    }
    if (!m_before.texture) return false;
    const float d = form::dpi(), k = std::min(size.x / std::max(m_before.width, 1.0f), size.y / std::max(m_before.height, 1.0f));
    const ImVec2 shown(m_before.width * k, m_before.height * k); // a small template is drawn at its own size
    const float x = pos.x + size.x * m_before.split;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool hot = hovered && std::fabs(mouse.x - x) <= 6.0f * d && mouse.y >= pos.y && mouse.y <= pos.y + size.y;
    if (hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_before.drag = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_before.drag = false;
    if (m_before.drag) m_before.split = std::clamp((mouse.x - pos.x) / std::max(size.x, 1.0f), 0.0f, 1.0f);
    draw.PushClipRect(pos, ImVec2(x, pos.y + size.y), true);
    draw.AddRectFilled(pos, ImVec2(pos.x + shown.x, pos.y + shown.y), IM_COL32(38, 40, 46, 255)); // as in renderPreview
    if (SDL_FRect part; backdropPart(res.w, res.h, part)) {
        const float w = static_cast<float>(m_backdrop.texture->w), h = static_cast<float>(m_backdrop.texture->h);
        const ImVec2 from(part.x / w, part.y / h), to((part.x + part.w * shown.x / size.x) / w, (part.y + part.h * shown.y / size.y) / h);
        draw.AddImage(imageOf(m_backdrop.texture), pos, ImVec2(pos.x + shown.x, pos.y + shown.y), from, to);
    }
    draw.AddImage(imageOf(m_before.texture), pos, ImVec2(pos.x + shown.x, pos.y + shown.y));
    draw.PopClipRect();
    const ImU32 white = IM_COL32(255, 255, 255, 230), shade = IM_COL32(0, 0, 0, 140);
    draw.AddLine(ImVec2(x, pos.y), ImVec2(x, pos.y + size.y), white, (hot || m_before.drag ? 3.0f : 1.5f) * d);
    const auto tag = [&](const char* name, bool left) {
        const ImVec2 box = ImGui::CalcTextSize(name);
        const float from = left ? x - box.x - 14.0f * d : x + 6.0f * d;
        draw.AddRectFilled(ImVec2(from, pos.y + 6.0f * d), ImVec2(from + box.x + 8.0f * d, pos.y + 10.0f * d + box.y), shade, 3.0f * d);
        draw.AddText(ImVec2(from + 4.0f * d, pos.y + 8.0f * d), white, name);
    };
    tag(m_before.pinned.empty() ? tr("Saved") : tr("Kept"), true);
    tag(tr("Now"), false);
    if (hot || m_before.drag) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    return hot || m_before.drag;
}

} // namespace mkui::tool
