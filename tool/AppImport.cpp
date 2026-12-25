#include "AppShared.h"

#include "mkui/Import.h"

#include <SDL3/SDL.h>

#include <fstream>

// File > Import: SVG drawings and saved Figma files as nodes
namespace mkui::tool {

using namespace detail;

namespace {

void SDLCALL importPicked(void* user, const char* const* list, int) { // may be another thread
    if (list && list[0]) static_cast<App*>(user)->setPendingImport(list[0]);
}

std::string cleanName(const std::string& s) {
    std::string out;
    for (const char c : s)
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') out += c;
        else if (!out.empty() && out.back() != '_') out += '_';
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.size() > 40) out.resize(40);
    return out.empty() ? "imported" : out;
}

} // namespace

void App::setPendingImport(const std::string& file) {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_dialogImport = file;
}

void App::importDialog() {
    static constexpr SDL_DialogFileFilter kFilters[] = {{"SVG, Figma JSON", "svg;json"}, {"SVG", "svg"}, {"Figma JSON", "json"}};
    SDL_ShowOpenFileDialog(importPicked, this, static_cast<SDL_Window*>(window), kFilters, static_cast<int>(std::size(kFilters)), nullptr, false);
}

// assets/ui/<name>.ui, or <name>2.ui and so on: nothing is written over
std::string App::writeImported(const ImportedNode& frame, const std::string& wanted) {
    const std::string base = cleanName(wanted);
    std::error_code ec;
    std::string name = base;
    for (int i = 2; std::filesystem::exists(m_host.assets / pathOf("ui/" + name + ".ui"), ec); ++i) name = base + std::to_string(i);
    const std::string asset = "ui/" + name + ".ui";
    std::filesystem::create_directories(m_host.assets / "ui", ec);
    std::ofstream out(m_host.assets / pathOf(asset), std::ios::binary);
    out << screenText(frame, name);
    out.close();
    if (!out) {
        notify(trf("Cannot write %s", asset.c_str()), true);
        return {};
    }
    return asset;
}

void App::importFile(const std::string& file) {
    std::string text;
    if (m_project.empty()) return;
    if (!readText(pathOf(file), text)) {
        notify(trf("Cannot read %s", file.c_str()), true);
        return;
    }
    const std::string name = utf8Of(pathOf(file).stem());
    std::vector<std::string> notes;
    std::vector<ImportedNode> frames;
    const bool svg = text.find("<svg") != std::string::npos;
    if (svg) {
        ImportedNode one;
        if (importSvg(text, name, one, &notes)) frames.push_back(std::move(one));
    } else importFigma(text, frames, &notes);
    std::string missing; // what looks different
    for (const std::string& n : notes) missing += "\n- " + n;
    if (frames.empty()) {
        notify(trf("Nothing to import in %s", utf8Of(pathOf(file).filename()).c_str()) + missing, true);
        return;
    }
    // A drawing goes into the open screen, screens become files
    if (svg && !m_file.empty() && m_sourceError.empty() && !m_source.exported && !m_source.root.children.empty()) {
        insertNode(std::move(frames[0].node));
        notify(trf("Imported %s", name.c_str()) + (missing.empty() ? std::string() : std::string("\n") + tr("Drawn differently here:") + missing));
        return;
    }
    std::string first;
    int written = 0;
    for (const ImportedNode& f : frames)
        if (const std::string asset = writeImported(f, svg ? name : f.node.name); !asset.empty()) {
            if (first.empty()) first = asset;
            ++written;
        }
    if (!written) return;
    scanFiles();
    notify(trf("Imported %d screens into assets/ui", written) + (missing.empty() ? std::string() : std::string("\n") + tr("Drawn differently here:") + missing));
    requestFile(first);
}

} // namespace mkui::tool
