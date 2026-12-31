// The small pictures of widgets and nodes: drawn here instead of taken from the icon font, which has no glyph for most of them.
// Two tones: the ink is the thing itself, the accent the part that is used or shows a value.
#include "AppShared.h"

namespace mkui::tool::detail {
namespace {

// Every picture is drawn in a box of 24 x 24
struct Pen {
    ImDrawList* list;
    ImVec2 at;
    float unit, line;
    ImU32 ink, soft, accent, mark; // mark: on the accent

    ImVec2 p(float x, float y) const { return {at.x + x * unit, at.y + y * unit}; }
    void box(float x0, float y0, float x1, float y1, float round = 2.0f) const { list->AddRect(p(x0, y0), p(x1, y1), ink, round * unit, 0, line); }
    void fill(float x0, float y0, float x1, float y1, ImU32 color, float round = 1.0f) const { list->AddRectFilled(p(x0, y0), p(x1, y1), color, round * unit); }
    void stroke(float x0, float y0, float x1, float y1, ImU32 color) const { list->AddLine(p(x0, y0), p(x1, y1), color, line); }
    void ring(float x, float y, float r, ImU32 color, float thick = 1.0f) const { list->AddCircle(p(x, y), r * unit, color, 0, line * thick); }
    void dot(float x, float y, float r, ImU32 color) const { list->AddCircleFilled(p(x, y), r * unit, color); }
    void path(std::initializer_list<ImVec2> points, ImU32 color) const {
        for (const ImVec2& q : points) list->PathLineTo(p(q.x, q.y));
        list->PathStroke(color, 0, line);
    }
};

void draw(const Pen& d, WidgetIcon icon) {
    switch (icon) {
    case WidgetIcon::Board: // a screen
        d.box(2, 4, 22, 17);
        d.stroke(12, 17, 12, 20.5f, d.ink), d.stroke(7.5f, 20.5f, 16.5f, 20.5f, d.ink);
        break;
    case WidgetIcon::Frame: // the crop marks of a frame
        d.stroke(7, 3, 7, 21, d.ink), d.stroke(17, 3, 17, 21, d.ink), d.stroke(3, 7, 21, 7, d.ink), d.stroke(3, 17, 21, 17, d.ink);
        break;
    case WidgetIcon::Shape:
        d.box(10, 10, 21, 21);
        d.dot(8.5f, 8.5f, 5.5f, d.accent);
        break;
    case WidgetIcon::Component:
        for (const ImVec2 c : {ImVec2(12, 6), ImVec2(12, 18), ImVec2(6, 12), ImVec2(18, 12)})
            d.list->AddQuadFilled(d.p(c.x, c.y - 4), d.p(c.x + 4, c.y), d.p(c.x, c.y + 4), d.p(c.x - 4, c.y), d.accent);
        break;
    case WidgetIcon::Column:
        d.box(4, 2.5f, 20, 21.5f, 3);
        for (const float y : {6.0f, 10.5f, 15.0f}) d.fill(7, y, 17, y + 3, y < 7.0f ? d.accent : d.soft);
        break;
    case WidgetIcon::Row:
        d.box(2.5f, 4, 21.5f, 20, 3);
        for (const float x : {6.0f, 10.5f, 15.0f}) d.fill(x, 7, x + 3, 17, x < 7.0f ? d.accent : d.soft);
        break;
    case WidgetIcon::Grid:
        d.fill(3, 3, 11, 11, d.accent, 2);
        d.box(13.5f, 3.5f, 20.5f, 10.5f), d.box(3.5f, 13.5f, 10.5f, 20.5f), d.box(13.5f, 13.5f, 20.5f, 20.5f);
        break;
    case WidgetIcon::Text:
        d.path({{5, 8}, {5, 4.5f}, {19, 4.5f}, {19, 8}}, d.ink);
        d.stroke(12, 4.5f, 12, 19.5f, d.ink), d.stroke(9, 19.5f, 15, 19.5f, d.ink);
        break;
    case WidgetIcon::Dialogue: // a speech bubble still being typed
        d.box(2.5f, 3.5f, 21.5f, 16.5f, 3);
        d.path({{7, 16.5f}, {7, 21}, {12, 16.5f}}, d.ink);
        for (const float x : {7.5f, 12.0f, 16.5f}) d.dot(x, 10, 1.6f, d.accent);
        break;
    case WidgetIcon::Image:
        d.box(2.5f, 4, 21.5f, 20);
        d.dot(8, 9, 2, d.accent);
        d.path({{4.5f, 18}, {10, 12.5f}, {13.5f, 16}, {16.5f, 13}, {20, 16.5f}}, d.ink);
        break;
    case WidgetIcon::Button:
        d.fill(1.5f, 6.5f, 22.5f, 17.5f, d.accent, 3.5f);
        d.stroke(7, 12, 17, 12, d.mark);
        break;
    case WidgetIcon::Toggle:
        d.fill(1.5f, 6.5f, 22.5f, 17.5f, d.accent, 5.5f);
        d.dot(17, 12, 3.7f, d.mark);
        break;
    case WidgetIcon::Slider:
        d.stroke(2, 12, 22, 12, d.soft), d.stroke(2, 12, 13, 12, d.accent);
        d.dot(14, 12, 4.2f, d.ink);
        break;
    case WidgetIcon::Progress:
        d.box(1.5f, 7.5f, 22.5f, 16.5f, 3);
        d.fill(4, 10, 14, 14, d.accent);
        break;
    case WidgetIcon::Input: // a box with the caret in it
        d.box(1.5f, 6, 22.5f, 18);
        d.stroke(6.5f, 9, 6.5f, 15, d.accent);
        d.stroke(10, 12, 18, 12, d.soft);
        break;
    case WidgetIcon::List:
        for (const float y : {5.5f, 12.0f, 18.5f}) d.dot(4.5f, y, 1.8f, d.accent), d.stroke(9, y, 21, y, d.ink);
        break;
    case WidgetIcon::Ring:
        d.ring(12, 12, 8.5f, d.soft, 2.0f);
        d.list->PathArcTo(d.p(12, 12), 8.5f * d.unit, -1.5708f, 2.4f);
        d.list->PathStroke(d.accent, 0, d.line * 2.0f);
        break;
    case WidgetIcon::Portrait: // head and shoulders in a circle
        d.ring(12, 12, 9.5f, d.ink);
        d.dot(12, 9.5f, 3.2f, d.accent);
        d.list->PathArcTo(d.p(12, 20), 5.8f * d.unit, 3.35f, 6.07f);
        d.list->PathFillConvex(d.accent);
        break;
    case WidgetIcon::Slots:
        for (const float x : {1.5f, 9.0f, 16.5f}) d.box(x, 9, x + 6, 15, 1.5f);
        d.fill(3, 10.5f, 6, 13.5f, d.accent);
        d.path({{4.5f, 6.5f}, {4.5f, 3.5f}, {19.5f, 3.5f}, {19.5f, 6.5f}}, d.accent); // dragged to another one
        d.path({{17, 4.8f}, {19.5f, 7}, {22, 4.8f}}, d.accent);
        break;
    case WidgetIcon::Tooltip:
        d.box(2.5f, 4, 21.5f, 14);
        d.list->AddTriangleFilled(d.p(8.5f, 14), d.p(15.5f, 14), d.p(12, 19), d.ink);
        d.stroke(6.5f, 9, 17.5f, 9, d.accent);
        break;
    case WidgetIcon::Key: // a key cap with a letter
        d.box(3, 3, 21, 21, 3.5f);
        d.path({{14.5f, 7}, {9.5f, 7}, {9.5f, 15}, {14.5f, 15}}, d.accent), d.stroke(9.5f, 11, 13.5f, 11, d.accent);
        d.stroke(6, 18.3f, 18, 18.3f, d.soft);
        break;
    case WidgetIcon::Scroll:
        d.box(2.5f, 3, 21.5f, 21);
        for (const float y : {8.0f, 12.0f, 16.0f}) d.stroke(6, y, 14, y, d.soft);
        d.fill(16.8f, 6, 19, 13, d.accent);
        break;
    case WidgetIcon::Tabs:
        d.fill(2, 4, 10, 10, d.accent);
        d.box(11.5f, 4.5f, 18.5f, 10, 1), d.box(2, 9.5f, 22, 20.5f, 1);
        break;
    case WidgetIcon::DropDown:
        d.box(2, 3, 22, 10.5f);
        d.path({{14.5f, 5.5f}, {17, 8}, {19.5f, 5.5f}}, d.accent);
        for (const float y : {14.0f, 17.5f, 21.0f}) d.stroke(5, y, 19, y, d.soft);
        break;
    case WidgetIcon::Dialog:
        d.box(2, 4, 22, 20);
        d.stroke(6, 9, 18, 9, d.soft);
        d.fill(6, 13, 11, 17, d.soft), d.fill(13, 13, 18, 17, d.accent);
        break;
    case WidgetIcon::Stepper:
        d.box(8.5f, 6.5f, 15.5f, 17.5f);
        d.stroke(0.5f, 12, 6, 12, d.accent), d.stroke(18, 12, 23.5f, 12, d.accent), d.stroke(20.75f, 9.25f, 20.75f, 14.75f, d.accent);
        break;
    case WidgetIcon::Radial:
        for (int i = 0; i < 6; ++i) {
            const float a = static_cast<float>(i) * 1.0472f;
            d.dot(12 + std::sin(a) * 8, 12 - std::cos(a) * 8, 2.7f, i == 0 ? d.accent : d.ink);
        }
        d.stroke(12, 12, 12, 8, d.accent);
        break;
    case WidgetIcon::Color: { // the one that has to show colors
        const ImU32 alpha = d.ink & IM_COL32_A_MASK;
        const auto tone = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | alpha; };
        const ImU32 white = tone(IM_COL32_WHITE), black = tone(IM_COL32_BLACK), red = tone(IM_COL32(240, 60, 50, 255));
        const ImU32 hues[] = {red, tone(IM_COL32(240, 220, 60, 255)), tone(IM_COL32(60, 200, 90, 255)), tone(IM_COL32(70, 110, 250, 255)), red};
        d.list->AddRectFilledMultiColor(d.p(3, 2.5f), d.p(21, 15.5f), white, red, black, black);
        for (int i = 0; i < 4; ++i) {
            const float x = 3 + 4.5f * static_cast<float>(i);
            d.list->AddRectFilledMultiColor(d.p(x, 18), d.p(x + 4.5f, 21.5f), hues[i], hues[i + 1], hues[i + 1], hues[i]);
        }
        d.ring(15.5f, 7, 2.2f, white);
        break;
    }
    case WidgetIcon::Menu: // the pointer and what opens at it
        d.list->AddTriangleFilled(d.p(2, 2), d.p(2, 11), d.p(8.5f, 8.5f), d.ink);
        d.box(9.5f, 9.5f, 22, 22);
        d.stroke(12.5f, 13.5f, 19, 13.5f, d.accent), d.stroke(12.5f, 18, 19, 18, d.soft);
        break;
    case WidgetIcon::Pages:
        d.box(6, 3.5f, 18, 15.5f);
        d.stroke(2.5f, 6, 2.5f, 13, d.soft), d.stroke(21.5f, 6, 21.5f, 13, d.soft);
        for (const float x : {7.5f, 12.0f, 16.5f}) d.dot(x, 20, 1.7f, x == 12.0f ? d.accent : d.soft);
        break;
    case WidgetIcon::Keyboard:
        d.box(1.5f, 5, 22.5f, 19);
        for (const float y : {9.0f, 12.0f})
            for (const float x : {5.5f, 9.8f, 14.2f, 18.5f}) d.dot(x, y, 1.1f, d.ink);
        d.stroke(8, 15.7f, 16, 15.7f, d.accent);
        break;
    case WidgetIcon::Particles: // dots flying up from a point
        d.dot(12, 19, 2.6f, d.accent);
        for (const auto& [x, y] : {std::pair{5.0f, 10.0f}, {12.0f, 5.0f}, {19.0f, 10.0f}}) d.dot(x, y, 2.0f, d.ink);
        for (const auto& [x, y] : {std::pair{8.0f, 14.0f}, {16.0f, 14.0f}, {8.5f, 4.5f}, {17.0f, 4.0f}}) d.dot(x, y, 1.1f, d.soft);
        break;
    case WidgetIcon::Radio:
        d.ring(12, 12, 8.5f, d.ink);
        d.dot(12, 12, 4.2f, d.accent);
        break;
    }
}

} // namespace

void drawWidgetIcon(ImDrawList* list, WidgetIcon icon, ImVec2 at, float side) {
    const float unit = side / 24.0f;
    draw({list, {std::round(at.x), std::round(at.y)}, unit, std::max(1.0f, 1.6f * unit), ImGui::GetColorU32(ImGuiCol_Text), ImGui::GetColorU32(ImGuiCol_Text, 0.45f),
          ImGui::GetColorU32(mkkit::focus()), ImGui::GetColorU32(mkkit::textStrong())},
         icon);
}

std::string iconRoom() {
    const float space = ImGui::CalcTextSize(" ").x;
    return std::string(static_cast<size_t>(std::ceil(ImGui::GetFontSize() * 1.4f / std::max(space, 1.0f))), ' ');
}

// What a node does says more than its kind: the first of these its lines (styles included) have
WidgetIcon iconOf(const SourceNode& node, const Document& doc, const Theme& theme) {
    if (node.kind == "board") return WidgetIcon::Board;
    if (node.kind == "use") return WidgetIcon::Component;
    if (node.kind == "image") return WidgetIcon::Image;
    static constexpr struct {
        const char* key;
        WidgetIcon icon;
    } kText[] = {{"textInput", WidgetIcon::Input}, {"typewriter", WidgetIcon::Dialogue}},
      kFrame[] = {{"particles", WidgetIcon::Particles}, {"particleBurst", WidgetIcon::Particles}, {"toggle", WidgetIcon::Toggle},    {"radio", WidgetIcon::Radio},      {"slider", WidgetIcon::Slider},     {"select", WidgetIcon::DropDown},
                  {"step", WidgetIcon::Stepper},     {"typeKey", WidgetIcon::Keyboard}, {"pad", WidgetIcon::Color},         {"opens", WidgetIcon::DropDown},
                  {"button", WidgetIcon::Button},    {"closes", WidgetIcon::Button},    {"drag", WidgetIcon::Slots},        {"drop", WidgetIcon::Slots},
                  {"list", WidgetIcon::List},        {"scrollSnap", WidgetIcon::Pages}, {"scroll", WidgetIcon::Scroll},     {"modal", WidgetIcon::Dialog},
                  {"radialPick", WidgetIcon::Radial}, {"sweepField", WidgetIcon::Ring},  {"widthRatio", WidgetIcon::Progress}, {"shape", WidgetIcon::Shape},
                  {"layout grid", WidgetIcon::Grid}, {"layout radial", WidgetIcon::Radial}, {"layout map", WidgetIcon::Portrait}, {"layout row", WidgetIcon::Row}, {"layout column", WidgetIcon::Column}};
    const bool text = node.kind == "text";
    const std::vector<std::string> lines = styledLines(node, doc, theme);
    const auto has = [&](std::string_view key) {
        return std::any_of(lines.begin(), lines.end(), [&](std::string_view l) {
            const size_t start = l.find_first_not_of(' ');
            if (start == std::string_view::npos) return false;
            l.remove_prefix(start);
            return l.starts_with(key) && (l.size() == key.size() || l[key.size()] == ' ');
        });
    };
    if (text) {
        for (const auto& [key, icon] : kText)
            if (has(key)) return icon;
        return WidgetIcon::Text;
    }
    for (const auto& [key, icon] : kFrame)
        if (has(key)) return icon;
    return WidgetIcon::Frame;
}

} // namespace mkui::tool::detail
